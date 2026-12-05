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
  await page.fill('#src', 'We decided to use Postgres. However, this is unverified. Billing App depends on Ledger DB.');
  if (!(await page.isDisabled('#save'))) throw new Error('Store stayed enabled after the source was edited');
  await page.click('#run');
  await page.click('#save');
  await page.waitForFunction(() => /^Committed/.test(document.getElementById('status').textContent), null, { timeout: 30000 });
  const text = async sel => (await page.textContent(sel)).replace(/\s+/g, ' ');
  const expect = async (sel, ...want) => {
    const t = await text(sel);
    for (const w of want) if (!(w instanceof RegExp ? w.test(t) : t.includes(w))) throw new Error(`${sel} lacks ${w}: ${t.slice(0, 400)}`);
  };
  // The analysis: entities with canonical ids and types, typed relations with strength, statements with modality.
  await expect('#out', 'Analyzer:', 'Schema: 2', 'billing-app', 'ledger-database', 'datastore', 'depends_on', 'decided', 'caveat');
  const span = await page.getAttribute('#out td small[title]', 'title');
  if (!/Postgres|unverified|Billing/.test(span)) throw new Error('provenance hover is not the source span: ' + span);

  // The demo: six commits over five sources, then every reasoning panel.
  await page.click('#demo');
  await page.waitForFunction(() => document.getElementById('status').textContent === 'Demo sources stored.', null, { timeout: 60000 });
  await expect('#changes', 'demo/arch', 'source edit', '200 → 250', '+ relation Ledger DB depends_on Checkout Service', 'weight 1 → 0.6');
  if (/@(old|new)\b/.test(await text('#changes'))) throw new Error('#changes cites the synthetic commits of a record diff');
  await expect('#sup', 'explicit', 'Payment Gateway supersedes Legacy Billing', 'update', '450 → 250', 'owner change', 'Team Alpha → Team Beta', 'superseding commit');
  await expect('#conf', 'Unresolved', 'scope overlap', 'Context differences', 'scope conditional', 'region EU vs US');
  await expect('#guard', 'Latency of Checkout Service is now 250 ms.', 'inherited via Metrics Pipeline measures Checkout Service', 'rule', /0\.\d+ → 0\.\d+/);
  await expect('#impact', 'Ledger DB', 'Blast radius', 'Payment Gateway depends_on Ledger DB (0.6)', 'Retention Policy constrains Ledger DB', /Ledger DB → \S.* → Ledger DB/);
  await expect('#evo', 'Sources changed: demo/org', '+ claim', 'Team Beta owns Checkout Service.');
  await page.selectOption('#evofrom', '');  // everything since the empty store
  await expect('#evo', 'Sources changed: demo/arch, demo/ops, demo/org, demo/plan, demo/sre, e2e-note');
  await page.selectOption('#evofrom', { index: 3 });  // since demo/ops: the latency conflict it opened is resolved by the update
  await expect('#evo', 'resolved conflict', 'Checkout Service', 'value 200 → 250');
  // Store audit: the demo leaves an open conflict, a stale dependency, a superseded decision and an expired window.
  await expect('#audit', 'Needs attention', 'Open conflicts', 'Stale dependencies', 'Superseded decisions', 'Expired time windows', 'Orphaned entities');
  for (const [check, n] of [['Open conflicts', 1], ['Stale dependencies', 1], ['Superseded decisions', 1], ['Expired time windows', 1]]) {
    const count = await page.locator('#audit tr', { hasText: check }).first().locator('td').last().textContent();
    if (+count !== n) throw new Error(`#audit ${check}: ${count}, expected ${n}`);
  }
  // Query: the form composes a select filter; Explain shows the proof of one statement.
  await page.selectOption('#f-conflict', 'true');
  if (JSON.parse(await page.inputValue('#selq')).has_conflict !== true) throw new Error('form did not compose the filter: ' + await page.inputValue('#selq'));
  await page.click('#selrun');
  await expect('#selout', '2 statement(s)', 'Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 3%.');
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
  await page.fill('#selq', '{"kind":"nonsense"}');
  await page.click('#selrun');
  await expect('#selout', 'unknown kind');
  await page.fill('#q', 'What depends on Ledger DB?');
  await page.click('#ask');
  await expect('#ans', 'impact', 'Payment Gateway', 'Checkout Service', 'Proof', 'transitive');
  if (errors.length) throw new Error('page errors: ' + errors.join('; '));
  console.log('page e2e passed');
} finally {
  await browser.close();
  server?.close();
}
