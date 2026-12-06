// Browser smoke test of the page: node tests/page-e2e.mjs <url | site directory>
// Given a directory (a local build such as the Docker "site" output), it serves that directory
// on a loopback port first, so a PR can test its own build before anything is deployed.
import { chromium } from 'playwright';
import { createServer } from 'node:http';
import { readFile, stat } from 'node:fs/promises';
import { extname, join, resolve, sep } from 'node:path';

const target = process.argv[2] || process.env.PAGE_URL;
if (!target) { console.error('usage: page-e2e.mjs <url | site directory>'); process.exit(2); }

// Explicit types: module scripts and streaming wasm compilation refuse a wrong Content-Type.
const TYPES = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.mjs': 'text/javascript',
  '.wasm': 'application/wasm', '.json': 'application/json', '.css': 'text/css', '.txt': 'text/plain; charset=utf-8' };

async function serve(dir) {
  const root = resolve(dir);
  const server = createServer(async (req, res) => {
    try {
      let file = join(root, decodeURIComponent(new URL(req.url, 'http://localhost').pathname));
      if (file !== root && !file.startsWith(root + sep)) throw new Error('outside the site');
      if ((await stat(file)).isDirectory()) file = join(file, 'index.html');
      const body = await readFile(file);
      res.writeHead(200, { 'content-type': TYPES[extname(file)] || 'application/octet-stream' });
      res.end(body);
    } catch {
      res.writeHead(404);
      res.end();
    }
  });
  await new Promise(done => server.listen(0, '127.0.0.1', done));
  return server;
}

const isDir = !/^https?:\/\//.test(target) && (await stat(target).catch(() => null))?.isDirectory();
const server = isDir ? await serve(target) : null;
const url = server ? `http://127.0.0.1:${server.address().port}/` : target;

const browser = await chromium.launch();
const page = await browser.newPage();
const errors = [];
page.on('pageerror', e => errors.push(e.message));
try {
  await page.goto(url, { waitUntil: 'load' });
  await page.waitForFunction(() => /^(WebAssembly ready|Error)/.test(document.getElementById('status').textContent), null, { timeout: 60000 });
  const status = await page.textContent('#status');
  if (status !== 'WebAssembly ready.') throw new Error('page status: ' + status);

  await page.fill('#ref', 'e2e-note');
  await page.fill('#src', 'We decided to use Postgres. However, this is unverified.');
  await page.click('#run');
  await page.waitForFunction(() => document.getElementById('out').textContent.trim().length > 0, null, { timeout: 30000 });
  // Editing after Extract must not store text whose analysis was never shown (or reason over the old analysis).
  await page.fill('#src', 'We decided to use Postgres. However, this is unverified. Billing App depends on Ledger DB. Billing App must not exceed 200 ms. ' +
    'Priya approved the PCI DSS scope for Billing App. Billing App does not use Redis on iOS clients.');
  if (!(await page.isDisabled('#save'))) throw new Error('Store stayed enabled after the source was edited');
  await page.click('#run');
  await page.click('#save');
  await page.waitForFunction(() => /^Committed/.test(document.getElementById('status').textContent), null, { timeout: 30000 });
  const text = async sel => (await page.textContent(sel)).replace(/\s+/g, ' ');
  const expect = async (sel, ...want) => {
    const t = await text(sel);
    for (const w of want) if (!(w instanceof RegExp ? w.test(t) : t.includes(w))) throw new Error(`${sel} lacks ${w}: ${t.slice(0, 400)}`);
  };
  // The analysis: entities with canonical ids and types, typed relations with strength and polarity, statements with modality,
  // quantities, actors, standards and client scope.
  await expect('#out', 'Analyzer:', 'Schema: 3', 'billing-app', 'ledger-database', 'datastore', 'depends_on', 'decided', 'caveat', 'Details', '≤ 200 ms',
    'Priya (approver)', 'PCI DSS', 'client: iOS', 'person', 'standard', /not\s*uses/);
  const span = await page.getAttribute('#out td small[title]', 'title');
  if (!/Postgres|unverified|Billing/.test(span)) throw new Error('provenance hover is not the source span: ' + span);

  // The demo (the golden set's sources): nine commits over eight sources, then every reasoning panel.
  await page.click('#demo');
  await page.waitForFunction(() => document.getElementById('status').textContent === 'Demo sources stored.', null, { timeout: 60000 });
  await expect('#changes', 'demo/arch', 'source edit', '200 → 250', '+ relation Ledger DB depends_on Checkout Service', 'weight 1 → 0.6');
  if (/@(old|new)\b/.test(await text('#changes'))) throw new Error('#changes cites the synthetic commits of a record diff');
  await expect('#sup', 'explicit', 'Payment Gateway supersedes Legacy Billing', 'update', '450 → 250', 'owner change', 'Team Alpha → Team Beta', 'superseding commit',
    'retraction', 'Ledger DB blocks Archive Job', 'no longer holds: “Ledger DB no longer blocks Archive Job.”');
  await expect('#conf', 'Unresolved', 'scope overlap', 'Context differences', 'scope conditional', 'region EU vs US',
    'relation Archive Job depends_on Payment Gateway stated and denied', 'Resolved by a later statement', 'asserted on Load Test Report, Metrics Pipeline');
  await expect('#guard', 'Latency of Checkout Service is now 250 ms.', 'inherited via Metrics Pipeline measures Checkout Service', 'rule', /0\.\d+ → 0\.\d+/);
  // Changing Ledger DB affects what depends on it; changing Retention Policy affects Ledger DB, so the constraint is on its paths.
  await expect('#impact', 'Ledger DB', 'Blast radius', 'Payment Gateway depends_on Ledger DB (0.6)', 'Retention Policy constrains Ledger DB', /Ledger DB → \S.* → Ledger DB/);
  const policy = await page.locator('#impact tr', { hasText: 'Retention Policy' }).first().textContent();
  if (!policy.includes('Ledger DB (1 hop, strength 1)') || !policy.includes('Checkout Service (3 hops, strength 0.6)') || !policy.includes('Retention Policy constrains Ledger DB'))
    throw new Error('#impact Retention Policy row: ' + policy);
  // Rule bounds: the 30-minute TTL breaks the 15-minute rule; the bare 300 ms bound only may apply to cache TTLs.
  await expect('#rules', 'definite', '“We will set the cache TTL to 30 minutes for Checkout Service.”', 'breaks “Do not cache past 15 minutes.”', 'possible',
    'not said to measure the same thing', '“Availability of Ledger DB was 99.5% in H1 2025.”', 'breaks “Availability of Ledger DB must be at least 99.9%.”');
  // Conflict lifecycle: the latency conflict closed when arch stopped saying 200 ms; the relation clash is open.
  await expect('#life', 'closed', 'no longer stated “Latency of Checkout Service is 200 ms.”', 'open', 'relation Archive Job depends_on Payment Gateway', 'context difference');
  await page.selectOption('#whatif-ent', 'Ledger DB');
  await expect('#whatif', 'lose confidence if Ledger DB is wrong', 'Retention Policy constrains Ledger DB.', /0\.8 → 0\.64/, 'Payment Gateway');
  await expect('#evo', 'Sources changed: demo/slo', '+ claim', 'Availability of Ledger DB must be at least 99.9%.', 'new conflict', 'asserted on Load Test Report, Metrics Pipeline');
  await page.selectOption('#evofrom', '');  // everything since the empty store
  await expect('#evo', 'Sources changed: demo/arch, demo/cache, demo/ops, demo/org, demo/plan, demo/review, demo/slo, demo/sre, e2e-note');
  await page.selectOption('#evofrom', { index: 3 });  // since demo/ops: the latency conflict it opened is resolved by the update
  await expect('#evo', 'resolved conflict', 'Checkout Service', 'value 200 → 250');
  // Store audit: the demo leaves three open conflicts (one asserted), a stale dependency, a superseded decision and four rule violations. The
  // undated e2e note was committed today, so the audit is as of today: Q3 2024 and H1 2025 have both ended.
  await expect('#audit', 'Needs attention', 'Open conflicts', 'Stale dependencies', 'Superseded decisions', 'Expired time windows', 'Orphaned entities', 'Rule violations', 'Resolved conflicts');
  const row = check => page.locator('#audit tr', { hasText: check }).first();
  for (const [check, n] of [['Open conflicts', 3], ['Stale dependencies', 1], ['Superseded decisions', 1], ['Expired time windows', 2], ['Rule violations', 4]]) {
    const count = await row(check).locator('td').nth(1).textContent();
    if (+count !== n) throw new Error(`#audit ${check}: ${count}, expected ${n}`);
  }
  // Each check opens its query: exactly its records, each saying why it matched.
  await row('Rule violations').locator('button.auditq').click();
  if (JSON.parse(await page.inputValue('#selq')).violates_rule !== true) throw new Error('audit Query did not open its filter: ' + await page.inputValue('#selq'));
  await expect('#selout', '3 statement(s)', 'We will set the cache TTL to 30 minutes for Checkout Service.', 'Marcus is shipping a 10-minute Redis cache',
    'matched: breaks "Checkout Service must not exceed 300 ms." (possible: 10-minute', 'breaks "Do not cache past 15 minutes." (definite: 30 minutes',
    'breaks "Availability of Ledger DB must be at least 99.9%." (definite: 99.5%');
  await row('Stale dependencies').locator('button.auditq').click();
  await expect('#selout', '0 statement(s), 1 relation(s)', 'Report Tool', 'matched: depends on Legacy Billing, which is superseded');
  await page.fill('#f-client', 'iOS');
  if (JSON.parse(await page.inputValue('#selq')).scope?.client !== 'iOS') throw new Error('form did not compose the client scope: ' + await page.inputValue('#selq'));
  await page.click('#selrun');
  await expect('#selout', '2 statement(s)', 'Checkout Service does not use Redis on iOS clients.', 'Billing App does not use Redis on iOS clients.', 'matched: client iOS');
  await page.fill('#f-client', '');
  await page.selectOption('#f-polarity', 'negative');
  await page.click('#selrun');
  await expect('#selout', 'Ledger DB no longer blocks Archive Job.', 'no longer', 'Archive Job does not depend on Payment Gateway.');
  await page.selectOption('#f-polarity', '');
  // Query: the form composes a select filter; Explain shows the proof of one statement.
  await page.selectOption('#f-conflict', 'true');
  if (JSON.parse(await page.inputValue('#selq')).has_conflict !== true) throw new Error('form did not compose the filter: ' + await page.inputValue('#selq'));
  await page.click('#selrun');
  await expect('#selout', '5 statement(s)', 'Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 3%.', 'Archive Job does not depend on Payment Gateway.',
    'conflicts with “Error rate of Payment Gateway is 5% in US.” demo/sre (scope conditional, context difference); “Error rate of Payment Gateway is 3%.” demo/sre (scope overlap, open)',
    'Load Test Report contradicts Metrics Pipeline.', 'conflicts with “Load Test Report contradicts Metrics Pipeline” demo/slo (asserted, open)', 'matched: in open conflict');
  await page.click('#selout button.explain');
  await expect('#explain', 'Why', 'Proof', 'conflict', 'Error rate of Payment Gateway');
  await page.selectOption('#f-conflict', '');
  await page.fill('#f-entity', 'Checkout Service');
  await page.fill('#f-text', 'latency');
  await page.click('#selrun');
  await expect('#selout', 'Latency of Checkout Service is now 250 ms.', /0\.\d+ → 0\.\d+/, 'Latency of Checkout Svc is 450 ms.', 'superseded (update: 450 → 250) by “Latency of Checkout Service is now 250 ms.”');
  await page.selectOption('#f-superseded', 'false');
  await page.click('#selrun');
  await expect('#selout', '1 statement(s)', 'Latency of Checkout Service is now 250 ms.');
  await page.click('#selout button.explain');
  await expect('#explain', 'Proof', 'stated', 'guardrail', 'inherited');
  // A source in its own context: shown in the analysis, and listed apart in the audit with its own query.
  await page.fill('#ref', 'roman');
  await page.fill('#src', 'Context: Roman history\nLedger DB capacity is 40 TB. Ledger DB depends on Mint.');
  await page.click('#run');
  await expect('#out', 'Context: roman history (reference, declared)');
  await page.click('#save');
  await page.waitForFunction(() => /^Committed/.test(document.getElementById('status').textContent), null, { timeout: 30000 });
  await expect('#audit', 'Contexts', 'roman history', 'reference', 'Ledger DB / Ledger DB (roman history)');
  await page.click('#audit button.ctxq[data-ctx="roman history"]');
  await page.click('#selrun');
  await expect('#selout', 'Ledger DB capacity is 40 TB.', 'matched: context roman history');
  await page.fill('#selq', '{"kind":"nonsense"}');
  await page.click('#selrun');
  await expect('#selout', 'unknown kind');
  await page.fill('#q', 'What depends on Ledger DB?');
  await page.click('#ask');
  await expect('#ans', 'impact', 'Payment Gateway', 'Checkout Service', 'Proof', 'transitive', 'reproduced by impact.report');
  // A structured answer: its items, the query that reproduces it, opened in Query.
  await page.fill('#q', 'Who approved the proposal?');
  await page.click('#ask');
  await expect('#ans', 'actors', 'Priya (approver)', '2 item(s)', 'reproduced by select {"actor_role":"approver"}');
  await page.click('#askopen');
  if (JSON.parse(await page.inputValue('#selq')).actor_role !== 'approver') throw new Error('Open in Query did not open the answer\'s filter: ' + await page.inputValue('#selq'));
  await expect('#selout', '2 statement(s)', 'The proposal was approved by Priya.', 'Priya approved the PCI DSS scope for Billing App.', 'matched: actor Priya (approver)');
  // The golden set: run in a reasoner of its own, every answer agrees with its hand-checked golden answer.
  await page.click('#goldrun');
  await page.waitForFunction(() => /answers agree/.test(document.getElementById('golden').textContent), null, { timeout: 60000 });
  const cases = await page.locator('#golden details.gcase').count();
  await expect('#golden', `${cases}/${cases} answers agree with the golden set`, 'Extraction', 'Impact', 'Ask', 'What does a change to Ledger DB affect?', 'Why this answer:',
    'exactly', 'Payment Gateway 0.6');
  if (cases < 50 || await page.locator('#golden details.gcase[data-ok="false"]').count()) throw new Error('golden set: ' + (await text('#golden')).slice(0, 300));
  await page.check('#goldfail');
  await expect('#golden', 'No failures.');
  await page.uncheck('#goldfail');
  // A case's question asked of the store above, and a select case opened in Query.
  const askCase = page.locator('#golden details.gcase', { hasText: 'Who approved the proposal?' }).first();
  await askCase.locator('summary').first().click();
  await askCase.locator('button.goldask').click();
  if (await page.inputValue('#q') !== 'Who approved the proposal?') throw new Error('Ask your store did not ask the case: ' + await page.inputValue('#q'));
  await expect('#ans', 'actors', 'Priya (approver)');
  const selCase = page.locator('#golden details.gcase', { has: page.locator('button.goldsel') }).first();
  await selCase.locator('summary').first().click();
  await selCase.locator('button.goldsel').click();
  await page.waitForFunction(() => document.getElementById('selq').value !== '{}');
  if (/error|unknown/.test(await text('#selout'))) throw new Error('Open in Query: ' + await text('#selout'));
  if (errors.length) throw new Error('page errors: ' + errors.join('; '));

  // A wrong golden answer is shown as a disagreement: what the golden answer wanted that is missing, and what is extra.
  const bad = await browser.newPage();
  bad.on('pageerror', e => errors.push(e.message));
  await bad.route(/\/golden\.js(\?|$)/, async route => {
    const body = await (await route.fetch()).text();
    const wrong = body.replace("same: ['Payment Gateway', 'Checkout Service', 'Archive Job'] }", "same: ['Payment Gateway', 'Checkout Service', 'Retention Policy'] }");
    if (wrong === body) throw new Error('golden.js no longer has the impact case this test edits');
    await route.fulfill({ contentType: 'text/javascript', body: wrong });
  });
  await bad.goto(url, { waitUntil: 'load' });
  await bad.waitForFunction(() => document.getElementById('status').textContent === 'WebAssembly ready.', null, { timeout: 60000 });
  await bad.click('#goldrun');
  await bad.waitForFunction(() => /answers agree/.test(document.getElementById('golden').textContent), null, { timeout: 60000 });
  await bad.check('#goldfail');
  const failed = (await bad.textContent('#golden')).replace(/\s+/g, ' ');
  for (const w of [`${cases - 1}/${cases} answers agree with the golden set`, 'What does a change to Ledger DB affect?', 'missing: Retention Policy', 'extra: Archive Job', '✗'])
    if (!failed.includes(w)) throw new Error(`golden mismatch lacks ${w}: ${failed.slice(0, 600)}`);
  if (await bad.locator('#golden details.gcase').count() !== 1) throw new Error('failures only shows more than the failing case');
  await bad.close();
  if (errors.length) throw new Error('page errors: ' + errors.join('; '));
  console.log('page e2e passed');
} finally {
  await browser.close();
  server?.close();
}
