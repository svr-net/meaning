// Run: node tests/test.mjs   (uses meaning-core.wasm if present, and the native CLI build/meaning if present)
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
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
const PINNED = { analyzer: '3', fingerprint: '55004941d8be0e00' };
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
  ['By Ana Maria Del Rio Garcia Lopez\nRoute Map uses Geo DB.', 'long-byline']];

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
  t(`${bn}: quotes escaped / valid JSON`, () => assert.equal(analyze('He said "hi" \\ there.\n').claims[0].claim, 'He said "hi" \\ there.'));
  t(`${bn}: analyzer output is pinned to its version`, () => {
    const outs = CORPUS.map(([text, ref]) => analyze(text, ref));
    assert.ok(outs.every(o => o.source.analyzer === PINNED.analyzer), `records say analyzer ${outs[0].source.analyzer}, PINNED says ${PINNED.analyzer}`);
    const fingerprint = createHash('sha256').update(outs.map(o => JSON.stringify(o)).join('\n')).digest('hex').slice(0, 16);
    assert.equal(fingerprint, PINNED.fingerprint, `analyzer output changed (fingerprint ${fingerprint}): bump kAnalyzerVersion in src/meaning.cpp, then update PINNED`);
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
  t(`${bn}: scope envelope: time window, region, environment, population, condition`, () => {
    const s = Object.fromEntries(analyze('Checkout Service is slow in EU production for mobile Safari users under load. Latency was 200 ms in Q3 2025. ' +
      'Error rate rose since March 2024. Uptime was 99% between 2023-01 and 2023-06 in eu-west-1 staging. Guest checkout fails on iOS when the cache is cold. ' +
      'Billing App depends on Ledger DB.').claims.map(x => [x.claim, x.scope]));
    assert.deepEqual(Object.values(s), [
      { region: 'EU', environment: 'production', population: 'mobile Safari users', condition: 'under load' },
      { time_window: '2025-Q3' }, { time_window: '2024-03..' },
      { time_window: '2023-01..2023-06', region: 'eu-west-1', environment: 'staging' },
      { population: 'guest, iOS', condition: 'when the cache is cold' }, {}]);
  });
  t(`${bn}: relations: standard predicates, passive voice reversed, negation dropped, strength from hedging`, () => {
    const r = analyze('Billing App is blocked by Fraud Check. Rate Limiter limits Checkout API. Circuit Breaker mitigates Ledger Outage. ' +
      'Latency Probe monitors Checkout API. Search Index conflicts with Query Cache. Legacy API no longer depends on Ledger DB. ' +
      'Report Tool reportedly uses Data Lake. We will make Billing App rely on New Ledger.');
    assert.deepEqual(r.relationships.map(x => [`${x.subject}|${x.predicate}|${x.object}`, x.direction, x.weight]), [
      ['Fraud Check|blocks|Billing App', 'reverse', 1], ['Rate Limiter|constrains|Checkout API', 'forward', 1],
      ['Circuit Breaker|mitigates|Ledger Outage', 'forward', 1], ['Latency Probe|measures|Checkout API', 'forward', 1],
      ['Search Index|contradicts|Query Cache', 'forward', 1], ['Report Tool|uses|Data Lake', 'forward', 0.6],
      ['Billing App|depends_on|New Ledger', 'forward', 0.5]]);
  });
  t(`${bn}: records say which schema they follow`, () => assert.equal(analyze('Billing App depends on Ledger DB.').source.schema_version, '2'));
}

console.log(n, 'tests passed');
