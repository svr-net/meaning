// Run: node tests/test.mjs   (uses meaning-core.wasm if present, and the native CLI build/meaning if present)
import assert from 'node:assert/strict';
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { loadMeaning } from '../meaning.js';

const backends = {};
if (existsSync('meaning-core.wasm')) backends.wasm = (await loadMeaning({ module: new URL('../meaning-core.mjs', import.meta.url).href })).analyze;
if (existsSync('build/meaning')) backends.native = (t, ref = '') => JSON.parse(spawnSync('build/meaning', [ref], { input: t }).stdout.toString());
assert.ok(Object.keys(backends).length, 'no backend: build meaning-core.wasm (./build.sh) or build/meaning (make test)');

const DOC = `Skip to content
Author: Ana Ray
Date: 2025-03-01
Service Alpha depends on Service Beta. We decided to use Postgres because it is reliable. Latency is 250 under load. However, the figure is estimated.
Policy X supersedes Policy Y.
`;
let n = 0;
const t = (name, fn) => { fn(); n++; console.log('ok', name); };

// Analyzer output is pinned to source.analyzer: a record says which analyzer made it, so stores can re-analyze older records
// from their stored sources. If this test fails because you changed the analyzer on purpose, bump kAnalyzerVersion in
// src/meaning.cpp and update both values below (the new fingerprint is in the failure message). The corpus exercises every
// current rule, but a rule for text it does not contain (a new keyword) changes nothing here: add such text when you add one.
const PINNED = { analyzer: '8', fingerprint: '01750e41225d236d' };
// One of each structured format the analyzer lowers (formats.cpp), plus questions and parentheses in prose.
const STRUCTURED = [
  ['service,owner,latency_ms,region,depends_on,status,deprecated\nCheckout Service,Team Alpha,250,EU,"Ledger DB; Redis Cache",Degraded,false\n' +
   'Ledger DB,Team Beta,40,US,,Healthy,true\nPayments,,,,n/a,,\n', 'csv'],
  ['| Service | max_latency_ms | blocked_by | notes |\n|---|---|---|---|\n| Checkout Service | 300 | Fraud Check | Must not exceed 300 ms during peak. |\n', 'md'],
  ['date\tp99_latency_ms\terror_rate_pct\n2025-03-01\t250\t0.4\n2025-03-02\t410\t1.2\n', 'tsv'],
  ['{"services":[{"name":"Checkout Service","depends_on":["Ledger DB"],"latency_ms":250,"env":"prod","limits":{"latency_ms":300},' +
   '"is_public":true,"has_cache":false,"database":"Postgres","note":"Checkout Service must not exceed 300 ms."},' +
   '{"name":"Ledger DB","owner":"Team Beta","desc":"Ledger DB is the \\u201csystem of record\\u201d."}],"owner":"Team Alpha","region":"EU"}', 'json'],
  ['{"ts":"2025-03-01T10:00:00Z","service":"checkout-service","level":"error","msg":"timeout calling ledger-db after 5000 ms"}\n' +
   '{"ts":"2025-03-02T10:00:00Z","service":"checkout-service","level":"info","msg":"recovered"}\n', 'jsonl'],
  ['2025-03-01T10:00:00Z ERROR checkout-service: timeout calling ledger-db after 5000 ms\n[2025-03-01 10:00:02] [WARN] [ledger] slow query took 2 s\n' +
   '    at Foo.bar(Foo.java:10)\n2025-03-01 10:00:05 INFO Payment Gateway recovered\n', 'log'],
  ['diff --git a/notes.md b/notes.md\nindex 1a2b..3c4d 100644\n--- a/notes.md\n+++ b/notes.md\n@@ -1,3 +1,3 @@\n-Checkout Service depends on Ledger DB.\n' +
   '+Checkout Service no longer depends on Ledger DB.\n Payment Gateway uses Redis Cache.\n+Is Redis Cache the bottleneck?\n\\ No newline at end of file\n', 'diff'],
  ['Checkout Service (which depends on Ledger DB, e.g. for balances) is slow. Why would anyone use Redis Cache? Is the Ledger DB really the bottleneck? ' +
   'Ledger DB is slow (see the March report. It was bad.) today. Report Tool is not deprecated.', 'questions'],
  ['{"broken": [1, 2', 'badjson']];
const CORPUS = [[DOC, 'doc1'], ['{"a":1}', ''], ['a,b\n1,2\n3,4', 't'], ['2025-01-01 INFO start\n2025-01-02 WARN x', 'l'],
  ['By Ana Ray\nThe API uses Redis. It calls Ledger. Latency is about 200 ms in May 2025. Rollout may fail unless Billing App is ready.', 'b'],
  ['Café Münster decided to use Zürich-Server — naïve “quotes” and 日本語 テキスト. 😀 Emoji here too.\nPayment Gateway supersedes Legacy Billing.', 'u8'],
  ['Skip to content\nCookie settings\nDate: 2024-02-01\nCheckout Svc is cached. Checkout Service is not cached. 3 of 7 nodes are down.', 'c'],
  ['From: Ops Desk\nValid from 2023-04-01\nEffective 2023-05-01 for EU Region.\nSubscribe | Privacy policy | Back to top\n' +
   'We chose Kafka instead of Rabbit MQ; the rationale is throughput. We rejected Mongo. We will migrate in Q3. ' +
   'Assuming no outage, Payments App is part of Core Platform. Search Index owns Query Cache unless overloaded, except Fridays. ' +
   'Login Flow calls Auth API. It may not scale. Cost is approximately $5 per run. Uptime is estimated at 99.9%. Caveat: Cache Tier might lag. ' +
   'Reportedly Batch Job uses 4 GB and 2 nodes. Possibly 12 retries. Report Tool is deprecated. Old API is superseded. ' +
   'Fax Gateway is obsolete; Wiki Page is outdated. New Router replaces Old Router. Build Bot deprecated Legacy CI. ' +
   'If Queue Worker blocks Ingest Svc, about 30 jobs stall. Latency was 120ms, 3.5 s and 1,200 requests. Version 2.1 shipped 7.\n' +
   // every unit the missing-unit check knows, and every boilerplate key on its own line
   'Limits: 5 %, 6 ms, 7 s then, 8 sec, 9 min, 10 hour, 11 day, 12 week, 13 month, 14 year, 15 kb, 16 mb, 17 gb, 18 tb, 19 usd, 20 eur, ' +
   '21 users, 22 requests, 23 percent, 24 x faster, 25 items, 26 rows, 27 nodes, 28 ms. 29 s. 30 s, $31 and 32 apples.\n' +
   ['Skip to content', 'Cookie notice', 'All rights reserved', 'Privacy policy', 'Terms of use', 'Subscribe now', 'Sign in', 'Log in',
    'Menu', 'Share this', 'Back to top', 'Click here'].join('\n'), 'rules'],
  ['Effective 2022-09-01 for all teams.\nThis note is about Search Index tuning. Released in May 2025. However Batch Job failed twice.', 'effective'],
  ['By Ana Maria Del Rio Garcia Lopez\nRoute Map uses Geo DB.', 'long-byline'],
  // offsets of later sentences on a line, possessives, typographic quotes, dashes, dotted initials, contractions, prepositions
  // polarity, quantities, actors, standards and client scope (analyzer 5)
  ['Author: Ana Ray\nDecision: Marcus is shipping a 10-minute Redis cache for Checkout Service. Caching should cut latency by ~60%. ' +
   'Security (Priya) flagged a PCI-DSS rule. Do not cache past 15 minutes. Checkout Service does not use Redis. Legacy API no longer depends on Ledger DB. ' +
   'Billing App never calls Fraud Check. Ledger DB isn\'t owned by Payments Team. Latency of Checkout Service must not exceed 300 ms. ' +
   'Uptime must be at least 99.9% on iOS and Android clients. The proposal was approved by Priya. Owner: Dana Lee. Researchers noted 3 GB, 2 hours, ' +
   '$40 and 1,200 requests. In the 1970s, 8-year-olds kept data under 20 KB for GDPR, HIPAA, SOC 2, ISO 27001 and the SLA. ' +
   'Colleagues at Johns Hopkins University reported it. Retention is no more than 30 days. Errors stay below 2 percent. Please do not use the "Refresh" button.', 'a5'],
  ['Readers of Austen’s novels mention “Emma”. For more, see the U.S. report by Mr. Darcy — Ph.D. holders at Frösön Lab. I’ll ask Microsoft\'s System Centre team. ' +
   'In 2020 Checkout Service, Auth API, Ledger DB and Search Index used Amazon.com via USB 2.0 Hub.', 'typography'],
  // units and measured attributes in capitals, team words and honorifics that start a name, dotted region codes (analyzer 6)
  ['Team Beta owns Checkout Service. Squad Nine runs Fraud Check. Dr. Lee approved it. We will set the cache TTL to 30 minutes for Checkout Service. ' +
   'Ledger DB holds 4 TB and 512 GB of indexes; p99 latency is 80 ms and MTTR is 2 hours. CPU of Batch Job is 80%. Errors rose in the U.K. and E.U. markets.', 'a6'],
  // structured sources lowered to statements, questions, parentheses (analyzer 7)
  ...STRUCTURED];

for (const [bn, analyze] of Object.entries(backends)) {
  const r = analyze(DOC, 'doc1');
  t(`${bn}: format and context`, () => {
    assert.equal(r.source.format, 'text'); assert.equal(r.source.author, 'Ana Ray');
    assert.equal(r.source.applies, '2025-03-01'); assert.equal(r.source.boilerplate_removed, 1);
  });
  t(`${bn}: relationships`, () => {
    const p = r.relationships.map(x => `${x.subject}|${x.predicate}|${x.object}`);
    assert.ok(p.includes('Service Alpha|depends_on|Service Beta')); assert.ok(p.includes('Policy X|supersedes|Policy Y'));
  });
  t(`${bn}: decision, caveat, warning`, () => {
    assert.match(r.decisions[0].claim, /Postgres/); assert.match(r.caveats[0].claim, /estimated/);
    assert.deepEqual(r.warnings[0].values, ['250']);
  });
  t(`${bn}: provenance`, () => {
    for (const c of [...r.claims, ...r.decisions, ...r.caveats]) { assert.equal(c.provenance.source_ref, 'doc1'); assert.ok(c.provenance.line >= 1); }
  });
  t(`${bn}: formats`, () => {
    assert.equal(analyze('{"a":1}').source.format, 'json');
    assert.equal(analyze('a,b\n1,2\n3,4').source.format, 'table');
    assert.equal(analyze('2025-01-01 INFO start\n2025-01-02 WARN x').source.format, 'log');
    assert.equal(analyze('   ').source.format, 'empty');
  });
  t(`${bn}: source context: declared by a Context line (not a claim), inferred for historical accounts, else the default`, () => {
    const d = analyze('Context: Roman history\nThe Ledger holds 40 tonnes.\n');
    assert.deepEqual(d.source.context, { name: 'roman history', kind: 'reference', basis: 'declared' });
    assert.deepEqual(d.claims.map(c => c.claim), ['The Ledger holds 40 tonnes.']);
    assert.deepEqual(analyze('Domain: Payments (operational)\nCheckout Service uses Ledger DB.\n').source.context, { name: 'payments', kind: 'operational', basis: 'declared' });
    assert.equal(analyze('Context: Field notes (archive)\nThe dam is full.\n').source.context.kind, 'reference');
    const h = analyze('The Mint was founded in 1820 by the Senate. The Mint was closed in 1902.\n');
    assert.deepEqual(h.source.context, { name: 'history', kind: 'reference', basis: 'inferred' });
    // Past tense alone is not history: incident notes date by ISO dates and clock times, and name engineering entities.
    assert.equal(analyze('On 2024-05-01 the cache failed at 03:00. We rolled back in 2024.\n').source.context.name, 'default');
    assert.equal(analyze('Checkout Service was down in 2019. It was restored in 2019.\n').source.context.name, 'default');
    assert.deepEqual(analyze('Checkout Service uses Redis.\n').source.context, { name: 'default', kind: 'operational', basis: 'inferred' });
  });
  t(`${bn}: quotes escaped / valid JSON`, () => assert.equal(analyze('He said "hi" \\ there.\n').claims[0].claim, 'He said "hi" \\ there.'));
  t(`${bn}: analyzer output is pinned to its version`, () => {
    const outs = CORPUS.map(([text, ref]) => analyze(text, ref));
    assert.ok(outs.every(o => o.source.analyzer === PINNED.analyzer), `records say analyzer ${outs[0].source.analyzer}, PINNED says ${PINNED.analyzer}`);
    const fingerprint = createHash('sha256').update(outs.map(o => JSON.stringify(o)).join('\n')).digest('hex').slice(0, 16);
    assert.equal(fingerprint, PINNED.fingerprint, `analyzer output changed (fingerprint ${fingerprint}): bump kAnalyzerVersion in src/meaning.cpp, then update PINNED`);
  });
  t(`${bn}: tables: one statement per cell, keyed by the row; relation columns are edges, scope columns scope, flags polarity`, () => {
    const r = analyze(STRUCTURED.find(([, ref]) => ref === 'csv')[0], 'csv');
    assert.equal(r.source.format, 'table');
    assert.deepEqual(r.entities.map(e => `${e.id}:${e.type}`), ['checkout-service:service', 'ledger-database:datastore', 'redis-cache:cache', 'team-alpha:team', 'team-beta:team']);
    assert.deepEqual(r.relationships.map(x => `${x.subject_id}|${x.predicate}|${x.object_id}|${x.direction}`),
      ['team-alpha|owns|checkout-service|reverse', 'checkout-service|depends_on|ledger-database|forward', 'checkout-service|depends_on|redis-cache|forward', 'team-beta|owns|ledger-database|reverse']);
    const lat = r.claims.find(c => c.origin.column === 'latency_ms' && c.origin.key === 'Checkout Service');
    assert.equal(lat.claim, 'Checkout Service latency is 250 ms (in EU).'); assert.deepEqual(lat.scope, { region: 'EU' });
    assert.deepEqual(lat.quantities.map(q => [q.base_value, q.base_unit, q.about]), [[0.25, 's', 'latency']]); assert.deepEqual(lat.entity_ids, ['checkout-service']);
    assert.equal(lat.origin.row, 1);
    // "Degraded" is a value, not a name; "false" denies the flag (not deprecated); "true" sets it
    assert.ok(!r.entities.some(e => ['degraded', 'healthy', 'false', 'true'].includes(e.id)));
    const dep = r.claims.filter(c => c.origin.column === 'deprecated');
    assert.deepEqual(dep.map(c => [c.origin.key, c.polarity, c.status]), [['Checkout Service', 'negative', 'active'], ['Ledger DB', 'positive', 'deprecated']]);
    // a row whose cells are empty or n/a states nothing
    assert.ok(!r.claims.some(c => c.origin.key === 'Payments'));
    const md = analyze(STRUCTURED.find(([, ref]) => ref === 'md')[0], 'md');
    assert.equal(md.source.format, 'table');
    assert.deepEqual(md.claims.map(c => [c.claim, c.modality]), [['Checkout Service latency must not exceed 300 ms.', 'rule'],
      ['Checkout Service is blocked by Fraud Check.', 'observed'], ['Checkout Service: Must not exceed 300 ms during peak.', 'rule']]);
    assert.deepEqual(md.claims[0].quantities.map(q => q.comparator), ['<=']);
    assert.deepEqual(md.relationships.map(x => `${x.subject_id}|${x.predicate}|${x.object_id}`), ['fraud-check|blocks|checkout-service']);
    assert.deepEqual(md.entities.map(e => e.id), ['checkout-service', 'fraud-check']);  // "Must" after the subject prefix is not a name
    const tsv = analyze(STRUCTURED.find(([, ref]) => ref === 'tsv')[0], 'tsv');  // no key column: the row is the statement, dated by its date column
    assert.equal(tsv.source.format, 'table');
    assert.deepEqual(tsv.claims.map(c => [c.claim, c.scope.time_window]), [['p99 latency is 250 ms, error rate is 0.4% (as of 2025-03-01).', '2025-03-01'],
      ['p99 latency is 410 ms, error rate is 1.2% (as of 2025-03-02).', '2025-03-02']]);
    assert.deepEqual(tsv.entities, []); assert.deepEqual(tsv.warnings, []);
    assert.equal(analyze('name,notes\n"Ledger, DB","He said ""no"" twice."\n').claims[0].claim, 'Ledger, DB: He said "no" twice.');  // quoted cells
  });
  t(`${bn}: JSON: values by path; names from name members and containers; limits are bounds; prose members are read as prose`, () => {
    const r = analyze(STRUCTURED.find(([, ref]) => ref === 'json')[0], 'json');
    assert.equal(r.source.format, 'json');
    const by = Object.fromEntries(r.claims.map(c => [c.origin.path, c]));
    assert.equal(by['/services/0/latency_ms'].claim, 'Checkout Service latency is 250 ms (in EU, in production).');
    assert.deepEqual(by['/services/0/latency_ms'].scope, { region: 'EU', environment: 'production' });
    assert.equal(by['/services/0/limits/latency_ms'].modality, 'rule'); assert.equal(by['/services/0/limits/latency_ms'].quantities[0].comparator, '<=');
    assert.equal(by['/services/0/is_public'].claim, 'Checkout Service is public (in EU, in production).');
    assert.equal(by['/services/0/has_cache'].polarity, 'negative');
    assert.deepEqual(by['/services/0/database'].entity_ids, ['checkout-service', 'postgres']);
    assert.equal(by['/services/0/note'].claim, 'Checkout Service must not exceed 300 ms.'); assert.equal(by['/services/0/note'].modality, 'rule');
    assert.equal(by['/services/1/desc'].claim, 'Ledger DB is the “system of record”.');  // escapes decoded; cited as the string token
    assert.deepEqual(r.entities.map(e => `${e.id}:${e.type}`), ['checkout-service:service', 'ledger-database:datastore', 'postgres:datastore', 'team-beta:team']);
    assert.deepEqual(r.relationships.map(x => `${x.subject_id}|${x.predicate}|${x.object_id}`), ['checkout-service|depends_on|ledger-database', 'team-beta|owns|ledger-database']);
    const l = analyze(STRUCTURED.find(([, ref]) => ref === 'jsonl')[0], 'jsonl');
    assert.equal(l.source.format, 'jsonl');
    assert.deepEqual(l.claims.map(c => [c.origin.path, c.scope.time_window]), [['/0/level', '2025-03-01'], ['/0/msg', '2025-03-01'], ['/1/level', '2025-03-02'], ['/1/msg', '2025-03-02']]);
    assert.deepEqual(l.claims[1].entity_ids, ['checkout-service', 'ledger-database']);
    const bad = analyze('{"broken": [1, 2', 'bad');
    assert.equal(bad.source.format, 'text'); assert.equal(bad.warnings[0].type, 'malformed_json');
    assert.equal(analyze('{"a":1}').source.format, 'json');
  });
  t(`${bn}: logs: time, level and component read off; the level is never an entity; stack frames state nothing`, () => {
    const r = analyze(STRUCTURED.find(([, ref]) => ref === 'log')[0], 'log');
    assert.equal(r.source.format, 'log');
    assert.deepEqual(r.claims.map(c => [c.claim, c.origin.level, c.origin.component ?? null, c.scope.time_window]), [
      ['checkout-service: timeout calling ledger-db after 5000 ms (2025-03-01)', 'ERROR', 'checkout-service', '2025-03-01'],
      ['ledger: slow query took 2 s (2025-03-01)', 'WARN', 'ledger', '2025-03-01'],
      ['Payment Gateway recovered (2025-03-01)', 'INFO', null, '2025-03-01']]);
    assert.equal(r.claims[0].origin.time, '2025-03-01T10:00:00Z');
    assert.ok(!r.entities.some(e => ['error', 'warn', 'info', 'foo.bar-foo.java-10'].includes(e.id)), r.entities.map(e => e.id).join());
    assert.deepEqual(r.warnings, []);
  });
  t(`${bn}: diffs: added and context lines are current, removed lines are kept apart; markers and headers are not text`, () => {
    const r = analyze(STRUCTURED.find(([, ref]) => ref === 'diff')[0], 'diff');
    assert.equal(r.source.format, 'diff');
    assert.deepEqual(r.claims.map(c => [c.claim, c.origin.change, c.origin.file]), [['Checkout Service no longer depends on Ledger DB.', 'added', 'notes.md'],
      ['Payment Gateway uses Redis Cache.', 'context', 'notes.md']]);
    assert.deepEqual(r.removed.map(c => [c.claim, c.origin.change]), [['Checkout Service depends on Ledger DB.', 'removed']]);
    assert.notEqual(r.removed[0].id, r.claims[0].id);
    assert.deepEqual(r.relationships.map(x => `${x.subject_id}|${x.polarity}|${x.predicate}|${x.object_id}`),
      ['checkout-service|negative|depends_on|ledger-database', 'payment-gateway|positive|uses|redis-cache']);  // a removed line's relation is not stated
    assert.deepEqual(r.questions.map(q => [q.question, q.entity_ids]), [['Is Redis Cache the bottleneck?', ['redis-cache']]]);
  });
  t(`${bn}: questions are asked, not stated; a sentence does not end inside parentheses; "not deprecated" is not deprecated`, () => {
    const r = analyze(STRUCTURED.find(([, ref]) => ref === 'questions')[0], 'q');
    assert.deepEqual(r.questions.map(q => q.question), ['Why would anyone use Redis Cache?', 'Is the Ledger DB really the bottleneck?']);
    assert.deepEqual(r.claims.map(c => c.claim), ['Checkout Service (which depends on Ledger DB, e.g. for balances) is slow.',
      'Ledger DB is slow (see the March report. It was bad.) today.', 'Report Tool is not deprecated.']);
    assert.equal(r.claims[2].status, 'active');
    assert.deepEqual(analyze('Does Checkout Service depend on Ledger DB?').relationships, []);
    assert.deepEqual(analyze('A (b. C) d. E f.').claims.map(c => c.claim), ['A (b. C) d.', 'E f.']);
    assert.deepEqual(analyze('Unclosed (paren. Next one.').claims.map(c => c.claim), ['Unclosed (paren.', 'Next one.']);
  });
  t(`${bn}: dedupe`, () => assert.equal(analyze('Same thing here. Same thing here.').claims.length, 1));
  t(`${bn}: sentence-initial pronouns and articles are not entities`, () => {
    const s = analyze('We decided to use Postgres. The API uses Redis. It calls Ledger. However, Billing may fail.');
    assert.deepEqual(s.entities.map(e => e.name), ['API', 'Billing', 'Ledger', 'Postgres', 'Redis']);
    assert.deepEqual(s.relationships.map(x => `${x.subject}|${x.predicate}|${x.object}`), ['API|uses|Redis']); // "It" has no referent
    assert.deepEqual(s.decisions[0].tags, ['Postgres']);
  });
  t(`${bn}: byline author only for a short line of names`, () => {
    const a = analyze('By Ana Ray\nBilling depends on Ledger.\n');
    assert.equal(a.source.author, 'Ana Ray'); assert.equal(a.claims.length, 1); // the byline is context, not a claim
    assert.equal(analyze('By 2026, we will migrate Billing.\n').source.author, '');
    assert.equal(analyze('By default, Billing retries.\n').source.author, '');
  });
  t(`${bn}: "about" hedges only before a number, "May" before a number is a date`, () => {
    const c = Object.fromEntries(analyze('This guide is about Kubernetes networking. Latency is about 200 ms. Released in May 2025. Rollout may fail.').claims.map(x => [x.claim, x]));
    assert.equal(c['This guide is about Kubernetes networking.'].review_needed, false);
    assert.equal(c['Latency is about 200 ms.'].review_needed, true);
    assert.equal(c['Released in May 2025.'].review_needed, false);
    assert.equal(c['Rollout may fail.'].review_needed, true);
  });
  t(`${bn}: canonical entities: one id for case, separator, abbreviation and version variants`, () => {
    const r = analyze('Checkout Service depends on ledger_db. checkout-service calls Auth API. v2.4 checkout is slow. Checkout Svc v2.5 shipped. Ledger is fine.');
    const ids = Object.fromEntries(r.entities.map(e => [e.id, e]));
    assert.deepEqual(Object.keys(ids).sort(), ['auth-api', 'checkout-service', 'ledger-database']);
    const c = ids['checkout-service'];
    assert.equal(c.name, 'Checkout Service'); assert.equal(c.type, 'service');
    assert.deepEqual(c.aliases.sort(), ['Checkout Service', 'Checkout Svc v2.5', 'checkout-service', 'v2.4 checkout'].sort());
    assert.deepEqual(c.versions, ['v2.4', 'v2.5']);
    assert.equal(ids['ledger-database'].type, 'datastore'); assert.ok(ids['ledger-database'].aliases.includes('Ledger')); // linked by its base name
    assert.deepEqual(r.claims.map(x => x.entity_ids), [['checkout-service', 'ledger-database'], ['checkout-service', 'auth-api'], ['checkout-service'], ['checkout-service'], ['ledger-database']]);
    assert.deepEqual(r.relationships.map(x => `${x.subject_id}|${x.predicate}|${x.object_id}`), ['checkout-service|depends_on|ledger-database', 'checkout-service|calls|auth-api']);
  });
  t(`${bn}: words that only start sentences, dates, regions and platforms are not entities`, () => {
    const r = analyze('Latency was 1.8s in May 2025. Do not cache in EU for Safari users. Rollout is done. Billing depends on Ledger.');
    assert.deepEqual(r.entities.map(e => e.name), ['Billing', 'Ledger']); // relation ends are names even at the start of a sentence
  });
  t(`${bn}: modality: observed, decided, proposal, hypothetical, rule, caveat`, () => {
    const r = analyze('Latency was 1.8s. We decided to use Postgres. We will migrate in Q3. Caching should cut latency by about 60%. ' +
      'Do not cache past 15 minutes. Checkout Service must not exceed 500 ms. However, the baseline is skewed.');
    const m = Object.fromEntries([...r.claims, ...r.decisions, ...r.caveats].map(x => [x.claim, x.modality]));
    assert.deepEqual(m, { 'Latency was 1.8s.': 'observed', 'We decided to use Postgres.': 'decided', 'We will migrate in Q3.': 'proposal',
      'Caching should cut latency by about 60%.': 'hypothetical', 'Do not cache past 15 minutes.': 'rule',
      'Checkout Service must not exceed 500 ms.': 'rule', 'However, the baseline is skewed.': 'caveat' });
  });
  t(`${bn}: scope envelope: time window, region, environment, client, population, condition`, () => {
    const s = Object.fromEntries(analyze('Checkout Service is slow in EU production for mobile Safari users under load. Latency was 200 ms in Q3 2025. ' +
      'Error rate rose since March 2024. Uptime was 99% between 2023-01 and 2023-06 in eu-west-1 staging. Guest checkout fails on iOS when the cache is cold. ' +
      'Billing App depends on Ledger DB.').claims.map(x => [x.claim, x.scope]));
    assert.deepEqual(Object.values(s), [
      { region: 'EU', environment: 'production', client: 'mobile Safari', condition: 'under load' },
      { time_window: '2025-Q3' }, { time_window: '2024-03..' },
      { time_window: '2023-01..2023-06', region: 'eu-west-1', environment: 'staging' },
      { population: 'guest', client: 'iOS', condition: 'when the cache is cold' }, {}]);
    const c = analyze('Checkout fails for returning users on iOS and Android clients. Enterprise customers use Chrome. New users churn.').claims.map(x => x.scope);
    assert.deepEqual(c, [{ client: 'iOS, Android', population: 'returning users' }, { client: 'Chrome', population: 'enterprise customers' }, { population: 'new users' }]);
  });
  t(`${bn}: relations: standard predicates, passive voice reversed, negation kept as polarity, strength from hedging`, () => {
    const r = analyze('Billing App is blocked by Fraud Check. Rate Limiter limits Checkout API. Circuit Breaker mitigates Ledger Outage. ' +
      'Latency Probe monitors Checkout API. Search Index conflicts with Query Cache. Legacy API no longer depends on Ledger DB. ' +
      'Report Tool reportedly uses Data Lake. We will make Billing App rely on New Ledger.');
    assert.deepEqual(r.relationships.map(x => [`${x.subject}|${x.predicate}|${x.object}`, x.direction, x.weight, x.polarity]), [
      ['Fraud Check|blocks|Billing App', 'reverse', 1, 'positive'], ['Rate Limiter|constrains|Checkout API', 'forward', 1, 'positive'],
      ['Circuit Breaker|mitigates|Ledger Outage', 'forward', 1, 'positive'], ['Latency Probe|measures|Checkout API', 'forward', 1, 'positive'],
      ['Search Index|contradicts|Query Cache', 'forward', 1, 'positive'], ['Legacy API|depends_on|Ledger DB', 'forward', 1, 'negative'],
      ['Report Tool|uses|Data Lake', 'forward', 0.6, 'positive'], ['Billing App|depends_on|New Ledger', 'forward', 0.5, 'positive']]);
    assert.equal(r.relationships[5].negation, 'no_longer');
  });
  t(`${bn}: provenance: source bytes [offset, offset + length) are the statement as written (boilerplate removed before it, whitespace runs)`, () => {
    const spaced = 'Skip to content\r\n\tAlpha   Service depends on\tBeta Service.  Gamma  Job uses Alpha Service.\r\nCafé — Ledger DB is   slow.';
    for (const [text, ref] of [...CORPUS, [spaced, 'spaced']]) {
      const buf = Buffer.from(text), o = analyze(text, ref);
      // Prose (and a diff's lines): the span is the statement. Structured sources: the span is the value the statement reads
      // (a cell, a JSON value, a log message), quoted in the reading unless it is a flag, or a JSON string with escapes.
      const structured = !['text', 'diff'].includes(o.source.format);
      for (const c of [...o.claims, ...o.decisions, ...o.caveats, ...o.relationships, ...o.questions, ...(o.removed ?? [])]) {
        const span = buf.subarray(c.provenance.offset, c.provenance.offset + c.provenance.length).toString(), text = c.claim ?? c.question;
        assert.ok(span.length > 0, `${ref}: span not empty`);
        assert.equal(span.trim(), span, `${ref}: span has no outer whitespace`);
        if (!text) continue;
        if (!structured) assert.equal(span.replace(/\s+/g, ' '), text, `${ref}: ${text}`);
        else if (!span.includes('\\')) for (const v of span.split(/[,;|\t]/).map(x => x.trim().replace(/^"|"$/g, '')).filter(Boolean))
          assert.ok(text.includes(v.replace(/\s+/g, ' ')) || /^(true|false|yes|no)$/i.test(v), `${ref}: ${JSON.stringify(v)} in ${text}`);
      }
    }
    const s = analyze(spaced, 'spaced');
    assert.deepEqual(s.claims.map(c => [c.claim, c.provenance.line]), [['Alpha Service depends on Beta Service.', 2], ['Gamma Job uses Alpha Service.', 2], ['Café — Ledger DB is slow.', 3]]);
  });
  t(`${bn}: canonical ids drop possessives, quotes, dashes and the dots of initials; tags name every entity_id`, () => {
    const r = analyze(CORPUS.find(([, ref]) => ref === 'typography')[0], 'typography');
    const ids = r.entities.map(e => e.id);
    for (const id of ['austen', 'emma', 'mr-darcy', 'ph.d', 'frösön-lab', 'microsoft', 'system-centre', 'amazon.com', 'checkout-service', 'auth-api', 'ledger-database', 'search-index'])
      assert.ok(ids.includes(id), `${id} in ${ids}`);
    for (const id of ids) assert.match(id, /^[\p{L}\p{N}]+(?:\.[\p{L}\p{N}]+)*(?:-[\p{L}\p{N}]+(?:\.[\p{L}\p{N}]+)*)*$/u, id);
    assert.ok(!ids.some(id => ['for', 'in', 'i’ll', 'ill', 'i', 'readers', 'us', 'u.s'].includes(id)), ids.join());  // "U.S." is a region
    assert.deepEqual(r.claims.find(c => c.claim.startsWith('For more')).scope, { region: 'US' });
    assert.deepEqual(r.claims.map(c => c.claim.split(' ').slice(0, 2).join(' ')).slice(0, 3), ['Readers of', 'For more,', 'I’ll ask']);  // no split after U.S., Mr. or Ph.D.
    const many = r.claims.find(c => c.claim.startsWith('In 2020'));
    assert.deepEqual(many.entity_ids.slice(0, 4), ['checkout-service', 'auth-api', 'ledger-database', 'search-index']);
    for (const c of [...r.claims, ...r.decisions, ...r.caveats]) {
      assert.equal(c.tags.length, c.entity_ids.length);
      c.tags.forEach((name, i) => assert.equal(r.entities.find(e => e.id === c.entity_ids[i]).name, name));
    }
  });
  t(`${bn}: records say which schema they follow`, () => assert.equal(analyze('Billing App depends on Ledger DB.').source.schema_version, '3'));
  const a5 = analyze(CORPUS.find(([, ref]) => ref === 'a5')[0], 'a5');
  const st = Object.fromEntries([...a5.claims, ...a5.decisions, ...a5.caveats].map(x => [x.claim, x]));
  t(`${bn}: polarity: not, never and no_longer deny; a comparator's negation is its bound`, () => {
    const pol = c => [st[c].polarity, st[c].negation];
    assert.deepEqual(pol('Checkout Service does not use Redis.'), ['negative', 'not']);
    assert.deepEqual(pol('Legacy API no longer depends on Ledger DB.'), ['negative', 'no_longer']);
    assert.deepEqual(pol('Billing App never calls Fraud Check.'), ['negative', 'never']);
    assert.deepEqual(pol('Do not cache past 15 minutes.'), ['negative', 'not']);
    assert.deepEqual(pol('Latency of Checkout Service must not exceed 300 ms.'), ['positive', undefined]);
    assert.deepEqual(pol('Retention is no more than 30 days.'), ['positive', undefined]);
    const rel = Object.fromEntries(a5.relationships.map(x => [`${x.subject_id}|${x.predicate}|${x.object_id}`, x.negation || x.polarity]));
    assert.deepEqual(rel, { 'checkout-service|uses|redis': 'not', 'legacy-api|depends_on|ledger-database': 'no_longer',
      'billing-app|calls|fraud-check': 'never', 'payments-team|owns|ledger-database': 'not' });  // "isn't owned by": passive, reversed
  });
  t(`${bn}: quantities: value, unit, base unit, comparator, approximation, change and the attribute measured`, () => {
    const q = c => (st[c].quantities || []).map(x => [x.text, x.value, x.unit, x.comparator, x.base_value, x.base_unit, x.about || '', !!x.approx, !!x.delta]);
    assert.deepEqual(q('Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.'), [['10-minute', 10, 'min', '=', 600, 's', 'ttl', false, false]]);
    assert.deepEqual(q('Caching should cut latency by ~60%.'), [['60%', 60, '%', '=', 60, '%', 'latency', true, true]]);
    assert.deepEqual(q('Do not cache past 15 minutes.'), [['15 minutes', 15, 'min', '>', 900, 's', 'ttl', false, false]]);
    assert.deepEqual(q('Latency of Checkout Service must not exceed 300 ms.'), [['300 ms', 300, 'ms', '<=', 0.3, 's', 'latency', false, false]]);
    assert.deepEqual(q('Uptime must be at least 99.9% on iOS and Android clients.'), [['99.9%', 99.9, '%', '>=', 99.9, '%', 'availability', false, false]]);
    assert.deepEqual(q('Researchers noted 3 GB, 2 hours, $40 and 1,200 requests.'), [['3 GB', 3, 'GB', '=', 3e9, 'B', '', false, false],
      ['2 hours', 2, 'h', '=', 7200, 's', '', false, false], ['$40', 40, 'USD', '=', 40, 'USD', '', false, false], ['1,200 requests', 1200, 'requests', '=', 1200, 'requests', '', false, false]]);
    assert.deepEqual(q('Retention is no more than 30 days.'), [['30 days', 30, 'd', '<=', 2592000, 's', 'retention', false, false]]);
    assert.deepEqual(q('Errors stay below 2 percent.'), [['2 percent', 2, '%', '<', 2, '%', 'error_rate', false, false]]);
    const decade = Object.keys(st).find(c => c.startsWith('In the 1970s'));
    assert.deepEqual(q(decade).map(x => x[0]), ['20 KB']);  // not the decade, not the age
  });
  t(`${bn}: actors: owner, flagged_by with team, approver, key lines, the record's author on decisions and proposals`, () => {
    const a = c => (st[c].actors || []).map(x => [x.name, x.id, x.role, x.team || '']);
    assert.deepEqual(a('Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.'), [['Marcus', 'marcus', 'owner', ''], ['Ana Ray', 'ana-ray', 'author', '']]);
    assert.deepEqual(a('Security (Priya) flagged a PCI-DSS rule.'), [['Priya', 'priya', 'flagged_by', 'Security']]);
    assert.deepEqual(a('The proposal was approved by Priya.'), [['Priya', 'priya', 'approver', ''], ['Ana Ray', 'ana-ray', 'author', '']]);
    assert.deepEqual(a('Owner: Dana Lee.'), [['Dana Lee', 'dana-lee', 'owner', '']]);
    assert.deepEqual(a('Researchers noted 3 GB, 2 hours, $40 and 1,200 requests.'), []);  // a plural opening the sentence names no one
    assert.deepEqual(a('Colleagues at Johns Hopkins University reported it.'), []);  // nor does a name after a preposition
    assert.deepEqual(st['Security (Priya) flagged a PCI-DSS rule.'].entity_ids, ['security', 'priya', 'pci-dss']);
  });
  t(`${bn}: standards, and person, team, standard and organization entities`, () => {
    const decade = Object.keys(st).find(c => c.startsWith('In the 1970s'));
    assert.deepEqual(st[decade].standards, ['GDPR', 'HIPAA', 'SOC 2', 'ISO 27001', 'SLA']);
    assert.deepEqual(st['Security (Priya) flagged a PCI-DSS rule.'].standards, ['PCI DSS']);
    const type = Object.fromEntries(a5.entities.map(e => [e.id, e.type]));
    for (const [id, t] of [['marcus', 'person'], ['priya', 'person'], ['dana-lee', 'person'], ['security', 'team'], ['pci-dss', 'standard'],
      ['gdpr', 'standard'], ['hipaa', 'standard'], ['sla', 'standard'], ['johns-hopkins-university', 'organization'], ['payments-team', 'team']])
      assert.equal(type[id], t, id);
    assert.ok(!('researchers' in type) && !('please' in type) && !('do' in type) && !('release' in type), Object.keys(type).join());
    assert.equal(analyze('We will roll out the v2 release in Q3.').entities.length, 0);
  });
  t(`${bn}: units and measured attributes in capitals are not entities; team words and honorifics type a name; dotted region codes are regions`, () => {
    const a6 = analyze(CORPUS.find(([, ref]) => ref === 'a6')[0], 'a6');
    assert.deepEqual(a6.entities.map(e => [e.id, e.type]), [['batch-job', 'job'], ['checkout-service', 'service'], ['dr-lee', 'person'], ['fraud-check', 'unknown'],
      ['ledger-database', 'datastore'], ['squad-nine', 'team'], ['team-beta', 'team']]);  // no TTL, TB, GB, MTTR or CPU
    const s6 = Object.fromEntries([...a6.claims, ...a6.decisions].map(x => [x.claim, x]));
    assert.deepEqual(s6['We will set the cache TTL to 30 minutes for Checkout Service.'].entity_ids, ['checkout-service']);
    assert.deepEqual(s6['We will set the cache TTL to 30 minutes for Checkout Service.'].quantities.map(q => [q.base_value, q.about]), [[1800, 'ttl']]);
    assert.deepEqual(s6['Errors rose in the U.K. and E.U. markets.'].scope, { region: 'UK, EU' });
    assert.deepEqual(s6['Team Beta owns Checkout Service.'].entity_ids, ['team-beta', 'checkout-service']);
    assert.equal(analyze('The e.g. case stays as written.').claims[0].scope.region, undefined);  // dotted lower-case words are not codes
  });

  t(`${bn}: a ref with tabs, newlines, quotes and control characters comes back as given; apostrophes join a name; a region named twice is one`, () => {
    const ref = 'notes\tv2\n\r"draft" \\ é \u0001';
    assert.equal(analyze('Latency of Checkout Service is 20 ms.', ref).source.ref, ref);
    const ob = analyze("Sean O'Brien approved the Billing API budget.");
    assert.deepEqual(ob.entities.map(e => [e.id, e.name, e.type]), [['billing-api', 'Billing API', 'api'], ['sean-obrien', "Sean O'Brien", 'person']]);
    assert.deepEqual(ob.claims[0].actors, [{ name: "Sean O'Brien", id: 'sean-obrien', role: 'approver' }]);
    assert.deepEqual(analyze('Errors rose in EU and EU markets in EU.').claims[0].scope, { region: 'EU' });
    assert.deepEqual(analyze('Errors rose in the EU and the U.S. and in the US.').claims[0].scope, { region: 'EU, US' });  // U.S. is US
  });
}

// The page runs the wasm build and CI the native one too: both must extract exactly the same records, here over the pinned
// corpus and, when fetched (node tests/fetch-fineweb.mjs), the FineWeb-Edu documents.
if (backends.wasm && backends.native) t('native and wasm analyzers give identical records', () => {
  const dir = new URL('./data/fineweb-edu/', import.meta.url);
  const docs = existsSync(dir) ? readdirSync(dir).filter(f => f.endsWith('.txt')).sort().map(f => [readFileSync(new URL(f, dir), 'utf8'), f]) : [];
  for (const [text, ref] of [...CORPUS, ...docs]) assert.deepEqual(backends.wasm(text, ref), backends.native(text, ref), ref);
});

console.log(n, 'tests passed');
