// Run: node tests/reason.mjs   (reasoning is C++: runs against meaning-core.wasm if present and the native CLI build/meaning if present)
import assert from 'node:assert/strict';
import { existsSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
import { loadMeaning } from '../meaning.js';
import { INGEST as GOLDEN_SOURCES } from '../golden.js';

// A backend turns a script of [op, ...args] steps into one parsed JSON result per step (state persists within a script).
const backends = {};
if (existsSync('meaning-core.wasm')) {
  const m = await loadMeaning({ module: new URL('../meaning-core.mjs', import.meta.url).href });
  backends.wasm = { analyze: m.analyze, run: steps => (m.reason('reset'), steps.map(([op, ...a]) => m.reason(op, ...a))) };
}
if (existsSync('build/meaning')) {
  const esc = s => String(s).replace(/\\/g, '\\\\').replace(/\n/g, '\\n');
  backends.native = {
    analyze: (t, ref = '') => JSON.parse(spawnSync('build/meaning', [ref], { input: t }).stdout.toString()),
    run: steps => spawnSync('build/meaning', ['--reason'], { input: [['reset'], ...steps].map(s => s.map(esc).join('\t')).join('\n') + '\n' })
      .stdout.toString().trim().split('\n').slice(1).map(l => JSON.parse(l)),
  };
}
assert.ok(Object.keys(backends).length, 'no backend: build meaning-core.wasm (./build.sh) or build/meaning (make test)');

const doc = (date, ...lines) => `Date: ${date}\n${lines.join(' ')}\n`;
const ing = (ref, commit, time, text) => ['ingest', ref, commit, time, text];
const ARCH1 = doc('2025-01-10', 'Checkout Service depends on Payment Gateway.', 'Payment Gateway depends on Ledger DB.', 'Latency of Checkout Service is 200 ms.');
const ARCH2 = doc('2025-01-10', 'Checkout Service depends on Payment Gateway.', 'Payment Gateway depends on Ledger DB.', 'Latency of Checkout Service is 200 ms.', 'Payment Gateway supersedes Legacy Billing.');
const OPS = doc('2025-02-10', 'Latency of Checkout Svc is 450 ms.', 'However, the Ledger DB baseline is skewed.', 'Ledger DB blocks Archive Job.', 'Checkout Service is cached.');
let n = 0;
const t = (name, fn) => { fn(); n++; console.log('ok', name); };

for (const [bn, B] of Object.entries(backends)) {
  const T = (name, fn) => t(`${bn}: ${name}`, fn);

  T('structured sources reason with prose: a CSV figure breaks a JSON rule; a diff retracts a prose relation', () => {
    const csv = 'service,latency_ms\nCheckout Service,450\n';
    const json = '{"name":"Checkout Service","limits":{"latency_ms":300}}';
    const prose = 'Date: 2025-01-01\nCheckout Service depends on Ledger DB.\n';
    const diff = '--- a/n.md\n+++ b/n.md\n@@ -1 +1 @@\n-Checkout Service depends on Ledger DB.\n+Checkout Service no longer depends on Ledger DB.\n';
    const [, , , v, , , imp] = B.run([ing('metrics.csv', 'c1', 1, csv), ing('limits.json', 'c2', 2, json), ing('arch', 'c3', 3, prose),
      ['rule_violations'], ing('arch.diff', 'c4', 4, diff), ['supersessions'], ['impact', 'Ledger DB']]);
    assert.equal(v.violations.length, 1, JSON.stringify(v));
    assert.equal(v.violations[0].certainty, 'definite');
    assert.match(v.violations[0].statement.text, /450 ms/); assert.match(v.violations[0].rule.text, /must not exceed 300 ms/);
    assert.ok(!JSON.stringify(imp).includes('Checkout Service'), JSON.stringify(imp));  // retracted: no longer walked
  });
  T('context isolation: a historical article and engineering notes share names, not entities, conflicts, rules, guardrails or aging', () => {
    const eng = doc('2025-03-01', 'Checkout Service depends on Ledger.', 'Ledger capacity is 2 TB.', 'Latency must not exceed 300 ms.', 'Checkout Service is cached.');
    const hist = 'Context: Roman history\nLedger capacity is 40 TB. Latency of Mint is 900 ms. However, the Ledger figures are unreliable. Ledger depends on Mint.\n';
    const inferred = 'The Mint was founded in 1820 by the Senate. The Mint was closed in 1902. The Senate funded the Ledger.\n';
    const lat = id => ['qualify', id];
    const r = B.run([ing('eng', 'c1', 1, eng), ing('hist', 'c2', 2, hist), ing('mint', 'c3', 3, inferred),
      ['contexts'], ['conflicts'], ['rule_violations'], ['audit'], ['entity', 'Ledger'], ['entity', 'Ledger (roman history)'],
      ['select', JSON.stringify({ context: 'roman history' })], ['impact', 'Ledger'], ['query', '', '', '', '', '', '', ''], ['supersessions']]);
    const [cx, conf, viol, audit, led, hled, sel, imp, all, sup] = r.slice(3);
    assert.equal(sup.hard.length, 0, JSON.stringify(sup.hard));
    assert.deepEqual(cx.contexts.map(c => [c.name, c.kind, c.sources]),
      [['default', 'operational', ['eng']], ['history', 'reference', ['mint']], ['roman history', 'reference', ['hist']]], JSON.stringify(cx));
    assert.equal(cx.contexts[0].as_of, '2025-03-01'); assert.equal(cx.contexts[2].as_of, null);
    const ledger = cx.homonyms.find(h => h.name === 'ledger');
    assert.deepEqual(ledger.entities.map(e => e.entity), ['Ledger', 'Ledger (history)', 'Ledger (roman history)']);
    // Two capacities of two Ledgers, and a 900 ms that no engineering rule bounds.
    assert.equal(conf.length, 0, JSON.stringify(conf)); assert.equal(viol.count, 0, JSON.stringify(viol));
    assert.deepEqual(led.sources, ['eng']); assert.deepEqual(hled.sources, ['hist']);
    // The history's caveat qualifies its own Ledger, not the engineering one or what depends on it.
    const f = all.facts.find(x => x.text === 'Checkout Service is cached.');
    assert.equal(f.context, 'default');
    const q = B.run([ing('eng', 'c1', 1, eng), ing('hist', 'c2', 2, hist), lat(f.id)])[2];
    assert.equal(q.reasons.length, 0, JSON.stringify(q.reasons));
    assert.ok(!JSON.stringify(imp).includes('Mint'), JSON.stringify(imp));
    // History is not "now": its 1871 statements and the inferred account's do not age against the 2025 notes.
    assert.equal(audit.summary.aging, 0, JSON.stringify(audit.aging));
    assert.ok(sel.facts.length >= 3 && sel.facts.every(x => x.context === 'roman history'));
    assert.ok(sel.edges.every(x => x.context === 'roman history') && sel.edges.some(x => x.subject === 'Ledger (roman history)' && x.object === 'Mint'), JSON.stringify(sel.edges));
    // Without the declaration the same text collides: one Ledger with two capacities, and a 900 ms the engineering latency rule bounds.
    const [c2, v2] = B.run([ing('eng', 'c1', 1, eng), ing('hist', 'c2', 2, hist.replace('Context: Roman history\n', '')), ['conflicts'], ['rule_violations']]).slice(2);
    assert.ok(c2.some(c => c.entities.includes('Ledger')), JSON.stringify(c2));
    assert.equal(v2.count, 1, JSON.stringify(v2));
  });
  T('context isolation: an operational context ages against its own newest day, and records without a context share the default', () => {
    const a = doc('2023-01-01', 'Latency of Batch Job is 900 ms.');
    const b = 'Context: Payments\nDate: 2025-06-01\nLatency of Checkout Service is 200 ms.\n';
    const [audit, sel] = B.run([ing('a', 'c1', 1, a), ing('b', 'c2', 2, b), ['audit'], ['select', JSON.stringify({ aging: true })]]).slice(2);
    assert.equal(audit.summary.aging, 0, JSON.stringify(audit.aging)); assert.equal(sel.facts.length, 0);
    const given = B.run([ing('a', 'c1', 1, a), ing('b', 'c2', 2, b), ['audit', '2025-06-01']])[2];
    assert.equal(given.summary.aging, 1);  // a date asked for is "now" for every operational context
  });
  T('entity resolution: aliases and abbreviations merge into one profile', () => {
    const e = B.run([['alias', 'Checkout Service', 'Payment Checkout'], ing('a', 'c1', 1, 'Payment Checkout is owned by Pay Team.'), ing('b', 'c2', 2, 'Checkout Svc is cached.'), ['entity', 'checkout-svc']])[3];
    assert.equal(e.entity, 'Checkout Service'); assert.deepEqual(e.sources.sort(), ['a', 'b']); assert.ok(e.aliases.includes('payment checkout'));
    assert.equal(e.claims.length, 2);
  });

  T('schema 2 entities: canonical ids link variants across records; a bare base name joins its typed entity in either order', () => {
    const o = B.run([ing('a', 'c1', 1, 'Checkout Service depends on Ledger DB.'), ing('b', 'c2', 2, 'v2.4 checkout is slow. checkout-service calls Auth API.'),
      ing('c', 'c3', 3, 'The edge cache fronts Checkout.'), ['entity', 'checkout'], ['entity', 'Checkout Service v2.4'], ['stats']]);
    const e = o[3];
    assert.equal(e.entity, 'Checkout Service'); assert.equal(e.id, 'checkout-service'); assert.equal(e.type, 'service');
    assert.deepEqual(e.versions, ['v2.4']); assert.deepEqual(e.sources, ['a', 'b', 'c']);
    assert.deepEqual(o[4], e); // a version in the name does not make another entity
    assert.ok(!o[5].entities.includes('Checkout'));
    const r = B.run([ing('c', 'c3', 3, 'The edge cache fronts Checkout.'), ing('a', 'c1', 1, 'Checkout Service depends on Ledger DB.'), ['entity', 'Checkout'], ['stats']]);
    assert.equal(r[2].entity, 'Checkout Service'); assert.deepEqual(r[2].sources, ['a', 'c']); assert.ok(!r[3].entities.includes('Checkout'));
  });

  T('schema 2 statements keep modality and scope; edges keep strength and modality', () => {
    const o = B.run([ing('a', 'c1', 1, 'Checkout Service is slow in EU production. Checkout Service should recover in Q3 2025. Report Tool reportedly uses Data Lake.'),
      ['query', 'Checkout Service', '', '', '', '', '', ''], ['query', '', '', 'uses', '', '', '', '']]);
    assert.deepEqual(o[1].facts.map(f => [f.modality, f.scope]), [['observed', { region: 'EU', environment: 'production' }], ['hypothetical', { time_window: '2025-Q3' }]]);
    assert.deepEqual(o[2].edges.map(x => [x.predicate, x.weight, x.modality]), [['uses', 0.6, 'observed']]);
  });

  T('schema 1 records still load: entity names, observed and unscoped statements, full-strength edges', () => {
    const prov = { source_ref: 'old', line: 1, offset: 0, length: 10 };
    const rec = { source: { ref: 'old', format: 'text', hash: 'h', applies: '2024' }, claims: [{ id: 'k1', kind: 'claim', claim: 'Ledger DB is slow.', confidence: 0.8, valid_from: '', status: 'active', tags: ['Ledger DB'], provenance: prov }],
      decisions: [{ id: 'k2', kind: 'decision', claim: 'We decided to keep Ledger DB.', confidence: 0.8, valid_from: '', status: 'active', tags: ['Ledger DB'], provenance: prov }],
      caveats: [], entities: ['Ledger DB'], relationships: [{ id: 'k3', subject: 'Fraud Check', predicate: 'blocks', object: 'Billing App', provenance: prov }], warnings: [] };
    const o = B.run([['add', 'c1', 1, JSON.stringify(rec)], ['query', 'Ledger DB', '', '', '', '', '', ''], ['query', '', '', 'blocks', '', '', '', ''], ['entity', 'Ledger DB']]);
    assert.deepEqual(o[1].facts.map(f => [f.modality, f.scope]), [['observed', {}], ['decided', {}]]);
    assert.deepEqual(o[2].edges.map(x => [x.subject, x.predicate, x.object, x.weight]), [['Fraud Check', 'blocks', 'Billing App', 1]]);
    assert.equal(o[3].type, 'unknown');
  });

  T('state evolution: history, introduced_in, current vs history queries', () => {
    const o = B.run([ing('arch', 'c1', 100, ARCH1), ing('arch', 'c2', 200, ARCH2), ['history', 'arch'], ['introduced', 'arch', 'x'],
      ['query', 'Legacy Billing', '', '', '', '', '', ''], ['query', 'Legacy Billing', '', '', 'c1', '', '', '1'], ['query', 'Ledger DB', '', '', '', '', '', ''], ['query', 'Ledger DB', '', '', '', '', '', '1']]);
    const h = o[2];
    assert.equal(h.length, 2); assert.equal(h[0].removed.length, 0);
    assert.deepEqual(h[1].added.map(i => i.text).sort(), ['Payment Gateway supersedes Legacy Billing', 'Payment Gateway supersedes Legacy Billing.']);
    assert.equal(h[1].removed.length, 0);
    const added = h[1].added.find(i => i.kind === 'claim');
    assert.equal(B.run([ing('arch', 'c1', 100, ARCH1), ing('arch', 'c2', 200, ARCH2), ['introduced', 'arch', added.id]])[2].commit, 'c2');
    assert.equal(o[3], null);
    assert.equal(o[4].facts.length, 1); assert.equal(o[5].facts.length, 0); // commit filter with history
    assert.equal(o[6].facts.length, 1); assert.equal(o[7].facts.length, 2); // current only vs full history
  });

  T('query by predicate, kind and time window', () => {
    const o = B.run([ing('arch', 'c1', 100, ARCH1), ing('ops', 'c2', 200, OPS), ['query', '', '', 'depends_on', '', '', '', ''], ['query', '', 'caveat', '', '', '', '', ''],
      ['query', '', '', '', '', '150', '300', ''], ['query', '', '', '', '', '', '150', '']]);
    assert.equal(o[2].edges.length, 2); assert.equal(o[2].facts.length, 0);
    assert.ok(o[3].facts.length >= 1 && o[3].facts.every(f => f.kind === 'caveat') && o[3].edges.length === 0);
    assert.ok(o[4].facts.every(f => f.source_ref === 'ops')); assert.ok(o[5].facts.every(f => f.source_ref === 'arch'));
  });

  T('supersession: stale entities, with evidence', () => {
    const [, s] = B.run([ing('arch', 'c2', 200, ARCH2), ['supersessions']]);
    assert.deepEqual(s.stale, ['Legacy Billing']); assert.equal(s.supersedes[0].newer, 'Payment Gateway'); assert.equal(s.supersedes[0].evidence.commit, 'c2');
  });

  T('guardrails: caveats and constraints discount confidence; a constraint limits what it constrains or blocks, not the constrainer', () => {
    const POL = ing('pol', 'c2', 2, 'Retention Policy constrains Ledger DB.');
    const [, , cv, ca, cp, q] = B.run([ing('ops', 'c1', 1, OPS), POL, ['caveats', 'Ledger DB'], ['caveats', 'Archive Job'], ['caveats', 'Retention Policy'], ['qualify', 'x']]);
    assert.equal(cv.caveats.length, 1); assert.deepEqual(cv.constraints.map(c => c.subject), ['Retention Policy']);
    assert.deepEqual(ca.constraints.map(c => `${c.subject} ${c.predicate}`), ['Ledger DB blocks']); assert.equal(cp.constraints.length, 0); assert.equal(q, null);
    const facts = B.run([ing('ops', 'c1', 1, OPS), POL, ['query', '', 'claim', '', '', '', '', '']])[2].facts, id = t => facts.find(f => f.text === t).id;
    const [r, own] = B.run([ing('ops', 'c1', 1, OPS), POL, ['qualify', id('Ledger DB blocks Archive Job.')], ['qualify', id('Retention Policy constrains Ledger DB.')]]).slice(2);
    assert.ok(r.qualified && r.confidence < r.base_confidence); assert.deepEqual(r.reasons.map(x => [x.type, x.entity]), [['caveat', 'Ledger DB'], ['constraint', 'Ledger DB']]);
    assert.equal(r.reasons[0].evidence.source_ref, 'ops'); assert.equal(r.reasons[1].text, 'Retention Policy constrains Ledger DB');
    assert.deepEqual(own.reasons.map(x => x.type), ['caveat']);  // the statement of a constraint is not discounted by itself
  });

  T('guardrails: a rule qualifies claims about what it limits, a measurement caveat only figures', () => {
    const SRC = ing('s', 'c1', 1, 'Checkout Service must not exceed 300 ms. Latency of Checkout Service is 250 ms. Team Beta owns Checkout Service. ' +
      'Metrics Pipeline measures Checkout Service. However, Metrics Pipeline data is skewed.');
    const facts = B.run([SRC, ['query', '', '', '', '', '', '', '']])[1].facts, id = t => facts.find(f => f.text === t).id;
    const [lat, own] = B.run([SRC, ['qualify', id('Latency of Checkout Service is 250 ms.')], ['qualify', id('Team Beta owns Checkout Service.')]]).slice(1);
    assert.deepEqual(lat.reasons.map(x => [x.type, x.entity, x.hops || 0]), [['rule', 'Checkout Service', 0], ['caveat', 'Metrics Pipeline', 1]]);
    assert.equal(own.qualified, false);
  });

  T('guardrails propagate along typed edges: measured-by, depends-on (two hops), hedged edges count less, cycles end', () => {
    const facts = B.run([ing('m', 'c1', 1, 'Metrics Pipeline measures Checkout Service. However, Metrics Pipeline data is skewed. Checkout Service latency is 200 ms.'),
      ing('d', 'c2', 2, 'Checkout Service depends on Ledger DB. Ledger DB latency must not exceed 50 ms. Storefront App depends on Checkout Service. Storefront App latency is 900 ms.'),
      ing('h', 'c3', 3, 'Report Tool reportedly uses Data Lake. However, Data Lake has gaps. Report Tool is accurate.'),
      ing('y', 'c4', 4, 'Alpha Service depends on Beta Service. Beta Service depends on Alpha Service. However, Alpha Service is flaky. Beta Service is stable.'),
      ['query', '', 'claim', '', '', '', '', '']])[4].facts;
    const id = t => facts.find(f => f.text === t).id;
    const q = B.run([ing('m', 'c1', 1, 'Metrics Pipeline measures Checkout Service. However, Metrics Pipeline data is skewed. Checkout Service latency is 200 ms.'),
      ing('d', 'c2', 2, 'Checkout Service depends on Ledger DB. Ledger DB latency must not exceed 50 ms. Storefront App depends on Checkout Service. Storefront App latency is 900 ms.'),
      ing('h', 'c3', 3, 'Report Tool reportedly uses Data Lake. However, Data Lake has gaps. Report Tool is accurate.'),
      ing('y', 'c4', 4, 'Alpha Service depends on Beta Service. Beta Service depends on Alpha Service. However, Alpha Service is flaky. Beta Service is stable.'),
      ['qualify', id('Checkout Service latency is 200 ms.')], ['qualify', id('Storefront App latency is 900 ms.')], ['qualify', id('Report Tool is accurate.')], ['qualify', id('Beta Service is stable.')]]).slice(4);
    const brief = r => r.reasons.map(x => [x.type, x.entity, x.hops || 0, x.factor]);
    assert.deepEqual(brief(q[0]), [['caveat', 'Metrics Pipeline', 1, 0.9], ['rule', 'Ledger DB', 1, 0.9]]);
    assert.equal(q[0].base_confidence, 0.8); assert.equal(q[0].effective_confidence, 0.648); assert.equal(q[0].confidence, 0.648);
    assert.deepEqual(q[0].reasons[0].via.map(v => v.edge), ['Metrics Pipeline measures Checkout Service']); assert.equal(q[0].reasons[0].applies_to, 'Checkout Service');
    assert.deepEqual(brief(q[1]), [['caveat', 'Metrics Pipeline', 2, 0.95], ['rule', 'Ledger DB', 2, 0.95]]);
    assert.deepEqual(q[1].reasons[1].via.map(v => v.edge), ['Checkout Service depends_on Ledger DB', 'Storefront App depends_on Checkout Service']);
    assert.deepEqual(brief(q[2]), [['caveat', 'Data Lake', 1, 0.94]]); // the hedged edge (strength 0.6) passes less on
    assert.deepEqual(brief(q[3]), [['caveat', 'Alpha Service', 1, 0.9]]); // the cycle back to Beta Service is not walked again
    const a = B.run([ing('m', 'c1', 1, 'Metrics Pipeline measures Checkout Service. However, Metrics Pipeline data is skewed. Checkout Service latency is 200 ms.'), ['ask', 'Can I trust Checkout Service?']])[1];
    assert.match(a.answer, /confidence 0\.8 -> 0\.72 because caveat \(However, Metrics Pipeline data is skewed\.\) inherited from Metrics Pipeline via Metrics Pipeline measures Checkout Service;/);
  });

  T('conflicts: value and polarity within a window; none across windows or sources', () => {
    const a = doc('2025-01-10', 'Latency of Checkout Service is 200 ms.', 'Checkout Service is cached.'), b = doc('2025-06-10', 'Latency of Checkout Service is 450 ms.', 'Checkout Service is not cached.');
    const c = doc('2024-06-10', 'Latency of Checkout Service is 450 ms.');
    const o = B.run([ing('a', 'c1', 1, a), ing('b', 'c2', 2, b), ['conflicts'], ['reset'], ing('a', 'c1', 1, a), ing('c', 'c3', 3, c), ['conflicts'], ['reset'], ing('a', 'c1', 1, a), ing('a', 'c2', 2, a), ['conflicts']]);
    assert.deepEqual(o[2].map(x => x.reason).sort(), ['polarity', 'value']);
    assert.equal(o[2][0].a.source_ref !== o[2][0].b.source_ref, true); assert.ok(o[2][0].a.provenance.line >= 1);
    assert.equal(o[6].length, 0); assert.equal(o[10].length, 0);
  });

  T('supersession: hard overrides (explicit, attribute update with delta and commit, owner change) and soft aging', () => {
    const o = B.run([ing('arch', 'c1', 1, ARCH2),
      ing('old', 'c2', 2, doc('2024-03-01', 'Latency of Checkout Service is 200 ms.', 'Ledger DB holds 4 TB.')),
      ing('new', 'c3', 3, doc('2025-05-01', 'Latency of Checkout Service is 450 ms.')),
      ing('e1', 'c4', 4, doc('2025-01-10', 'Error rate of Checkout Service is 2%.')), ing('e2', 'c5', 5, doc('2025-02-10', 'Error rate of Checkout Service is now 5%.')),
      ing('t1', 'c6', 6, 'Team Alpha owns Billing App.'), ing('t2', 'c7', 7, 'Team Beta owns Billing App.'),
      ['supersessions'], ['supersessions', '30', '2025-06-01']]);
    const s = o[7];
    assert.deepEqual(s.hard.map(h => h.kind), ['explicit', 'update', 'update', 'owner_change']);
    const [explicit, latency, errors, owner] = s.hard;
    assert.equal(explicit.older, 'Legacy Billing'); assert.equal(explicit.superseding_commit, 'c1'); assert.deepEqual(s.stale, ['Legacy Billing']);
    assert.deepEqual(latency.delta, { reason: 'value', from: '200', to: '450' }); assert.equal(latency.superseding_commit, 'c3');
    assert.equal(latency.older.source_ref, 'old'); assert.equal(latency.newer.source_ref, 'new'); assert.equal(latency.attribute, 'latency of checkout service is # ms');
    assert.deepEqual(errors.delta, { reason: 'value', from: '2', to: '5' }); assert.equal(errors.superseding_commit, 'c5'); // same year, but "is now"
    assert.deepEqual(owner.delta, { reason: 'owner', from: 'Team Alpha', to: 'Team Beta' }); assert.equal(owner.superseding_commit, 'c7');
    assert.equal(s.as_of, '2025-05-01'); assert.equal(s.stale_after_days, 365);
    assert.deepEqual(s.soft.map(x => [x.fact.text, x.age_days]), [['Ledger DB holds 4 TB.', 426]]); // the replaced latency is not aging, it is overridden
    assert.equal(o[8].as_of, '2025-06-01'); assert.ok(o[8].soft.length > s.soft.length);
    assert.equal(B.run([ing('old', 'c2', 2, doc('2024-03-01', 'Latency of Checkout Service is 200 ms.')), ing('new', 'c3', 3, doc('2025-05-01', 'Latency of Checkout Service is 450 ms.')), ['conflicts']])[2].length, 0);
  });

  T('conflicts: direct, scope overlap, scope-conditional and modality are told apart; only unresolved ones block a merge', () => {
    const o = B.run([ing('eu', 'c1', 1, doc('2025-01-10', 'Checkout Service latency is 200 ms in EU production.')),
      ing('us', 'c2', 2, doc('2025-03-01', 'Checkout Service latency is 900 ms in US production.')),
      ing('all', 'c3', 3, doc('2025-04-01', 'Checkout Service latency is 500 ms.')),
      ing('eu2', 'c4', 4, doc('2025-05-01', 'Checkout Service latency is 300 ms in EU production.')), ['conflicts']]);
    const c = Object.fromEntries(o[4].map(x => [`${x.a.source_ref}-${x.b.source_ref}`, x]));
    assert.deepEqual(Object.keys(c).sort(), ['all-eu2', 'eu-all', 'eu-eu2', 'eu-us', 'us-all', 'us-eu2'].sort());
    assert.equal(c['eu-us'].type, 'scope_conditional'); assert.equal(c['eu-us'].unresolved, false);
    assert.deepEqual(c['eu-us'].scope_diff, [{ dimension: 'region', a: 'EU', b: 'US' }]);
    assert.equal(c['eu-all'].type, 'scope_overlap'); assert.equal(c['eu-all'].unresolved, true);
    assert.deepEqual(c['eu-all'].scope_diff, [{ dimension: 'region', a: 'EU', b: null }, { dimension: 'environment', a: 'production', b: null }]);
    assert.equal(c['eu-eu2'].type, 'direct'); assert.equal(c['eu-eu2'].unresolved, true); assert.deepEqual(c['eu-eu2'].scope_diff, []);
    const m = B.run([ing('a', 'c1', 1, doc('2025-01-10', 'Checkout Service is cached.')), ing('b', 'c2', 2, doc('2025-01-11', 'Checkout Service should not be cached.')), ['conflicts']])[2];
    assert.equal(m.length, 0); // different wording ("should"): not compared
    const g = B.run([ing('eu', 'c1', 1, doc('2025-01-10', 'Checkout Service latency is 200 ms in EU production.')), ['fork'],
      ['fork.ingest', 'us', 'c2', 2, doc('2025-03-01', 'Checkout Service latency is 900 ms in US production.')], ['violations'],
      ['fork.ingest', 'all', 'c3', 3, doc('2025-04-01', 'Checkout Service latency is 500 ms.')], ['violations']]);
    assert.deepEqual(g[3], []); // a context difference does not block a merge
    assert.deepEqual(g[5].map(v => [v.type, v.conflict_type]), [['conflict', 'scope_overlap'], ['conflict', 'scope_overlap']]);
    const a = B.run([ing('eu', 'c1', 1, doc('2025-01-10', 'Checkout Service latency is 200 ms in EU production.')), ing('us', 'c2', 2, doc('2025-03-01', 'Checkout Service latency is 900 ms in US production.')),
      ['ask', 'Any conflicts about Checkout Service?']])[2];
    assert.match(a.answer, /No conflicting claims found about Checkout Service\. .* differ by context \(region EU vs US\), not a contradiction\./);
  });

  T('multi-hop traversal and impact with evidence chain', () => {
    const o = B.run([ing('d1', 'c1', 1, 'Alpha Service depends on Beta Service.'), ing('d2', 'c2', 2, 'Beta Service depends on Gamma Service.'),
      ['traverse', 'Alpha Service', 'depends_on', 'out', '3'], ['traverse', 'Alpha Service', 'depends_on', 'out', '1'], ['impact', 'Gamma Service', '5'], ['traverse', 'Alpha Service', 'uses', 'out', '3']]);
    assert.deepEqual(o[2].map(x => x.entity), ['Beta Service', 'Gamma Service']); assert.deepEqual(o[2][1].path.map(h => h.evidence.source_ref), ['d1', 'd2']);
    assert.equal(o[3].length, 1); assert.deepEqual(o[4].map(x => x.entity), ['Beta Service', 'Alpha Service']); assert.equal(o[4][1].path[1].evidence.commit, 'c1');
    assert.equal(o[5].length, 0);
  });

  T('impact: what a change reaches (dependents, and what it constrains or blocks), path strength, predicate filter, max_hops, and a report with blast radius, critical path and cycles', () => {
    const o = B.run([ing('d1', 'c1', 1, doc('2025-01-10', 'Checkout Service depends on Payment Gateway.', 'Payment Gateway reportedly depends on Ledger DB.',
      'Reporting Job depends on Ledger DB.', 'Retention Policy constrains Ledger DB.', 'Ledger DB depends on Checkout Service.')),
      ['impact', 'Ledger DB', '5'], ['impact', 'Ledger DB', '5', 'constrains'], ['impact', 'Ledger DB', '1'],
      ['impact.report', 'Ledger DB', '5'], ['impact.report', 'Ledger DB', '5', '', '', '0.7'], ['impact.report', 'Nobody Here', '3'],
      ['impact', 'Retention Policy', '5'], ['impact.report', 'Retention Policy', '5'], ['impact.report', 'Ledger DB', '5', '', 'in']]);
    const by = Object.fromEntries(o[1].map(r => [r.entity, r]));
    // Retention Policy constrains Ledger DB: a change to Ledger DB does not reach the policy; a change to the policy reaches Ledger DB.
    assert.deepEqual(Object.keys(by).sort(), ['Checkout Service', 'Payment Gateway', 'Reporting Job']);
    assert.equal(by['Payment Gateway'].strength, 0.6); assert.equal(by['Payment Gateway'].path[0].weight, 0.6);  // hedged: "reportedly"
    assert.equal(by['Payment Gateway'].path[0].edge, 'Payment Gateway depends_on Ledger DB');  // each hop names its edge as written
    assert.equal(by['Checkout Service'].strength, 0.6); assert.equal(by['Reporting Job'].strength, 1);
    assert.deepEqual(o[2], []);  // Ledger DB constrains nothing
    assert.equal(o[3].length, 2); assert.ok(o[3].every(r => r.depth === 1));
    const rep = o[4];
    assert.equal(rep.entity, 'Ledger DB'); assert.equal(rep.direction, 'affected'); assert.equal(rep.reached, 3); assert.equal(rep.blast_radius, 2.2);
    assert.deepEqual(rep.by_depth, [{ depth: 1, count: 2 }, { depth: 2, count: 1 }]);
    assert.equal(rep.critical_path.entity, 'Checkout Service'); assert.equal(rep.critical_path.strength, 0.6);
    assert.deepEqual(rep.critical_path.path.map(h => h.predicate), ['depends_on', 'depends_on']);
    const cs = rep.nodes.find(x => x.entity === 'Checkout Service');
    assert.equal(cs.weakest_hop.from, 'Ledger DB'); assert.equal(cs.weakest_hop.to, 'Payment Gateway'); assert.equal(cs.weakest_hop.weight, 0.6);
    assert.deepEqual(rep.cycles, [['Ledger DB', 'Payment Gateway', 'Checkout Service', 'Ledger DB']]);
    assert.deepEqual(o[5].nodes.map(x => x.entity).sort(), ['Reporting Job']);  // min_strength 0.7 drops the hedged branch
    assert.equal(o[6].reached, 0); assert.equal(o[6].critical_path, null);
    assert.deepEqual(o[7].map(r => [r.entity, r.depth]), [['Ledger DB', 1], ['Payment Gateway', 2], ['Reporting Job', 2], ['Checkout Service', 3]]);
    const pol = o[8];  // every path from the policy passes its constraint
    assert.ok(pol.nodes.every(n => n.constraints.length === 1 && n.constraints[0].edge === 'Retention Policy constrains Ledger DB'));
    assert.deepEqual(pol.nodes.find(n => n.entity === 'Ledger DB').constraints.map(h => h.predicate), ['constrains']);
    // An explicit direction walks every predicate that way: "in" reaches whatever points at Ledger DB, the policy included.
    assert.deepEqual(o[9].nodes.map(n => n.entity).sort(), ['Checkout Service', 'Payment Gateway', 'Reporting Job', 'Retention Policy']);
  });

  T('diff: knowledge between commits as added, removed and modified claims and relations, new and resolved conflicts', () => {
    const o = B.run([ing('a', 'c1', 1, doc('2025-01-10', 'Checkout Service depends on Payment Gateway.', 'Latency of Checkout Service is 200 ms.', 'Ledger DB holds 4 TB.')),
      ing('b', 'c2', 2, doc('2025-01-20', 'Latency of Checkout Service is 450 ms.')),
      ing('a', 'c3', 3, doc('2025-01-10', 'Checkout Service depends on Payment Gateway.', 'Checkout Service depends on Ledger DB.', 'Latency of Checkout Service is 450 ms.')),
      ['diff', 'c1', 'c2'], ['diff', 'c2', 'c3'], ['diff', '', 'c1'], ['diff', 'c9', ''], ['diff', 'c1', '']]);
    const [d12, d23, d01, bad, d1n] = o.slice(3);
    assert.deepEqual(d12.sources_changed, ['b']); assert.deepEqual(d12.added_claims.map(c => c.text), ['Latency of Checkout Service is 450 ms.']);
    assert.equal(d12.new_conflicts.length, 1); assert.equal(d12.new_conflicts[0].type, 'direct'); assert.equal(d12.resolved_conflicts.length, 0);
    assert.deepEqual(d23.sources_changed, ['a']);
    assert.deepEqual(d23.removed_claims.map(c => c.text), ['Ledger DB holds 4 TB.']);
    assert.deepEqual(d23.added_relations.map(r => `${r.subject} ${r.predicate} ${r.object}`), ['Checkout Service depends_on Ledger DB']);
    assert.equal(d23.modified_claims.length, 1);
    assert.deepEqual(d23.modified_claims[0].changes.map(c => c.field), ['text', 'value']);
    assert.deepEqual(d23.modified_claims[0].changes[1], { field: 'value', from: '200', to: '450' });
    assert.equal(d23.modified_claims[0].after.commit, 'c3');
    assert.equal(d23.new_conflicts.length, 0); assert.equal(d23.resolved_conflicts.length, 1);
    assert.equal(d01.added_claims.length, 3); assert.equal(d01.removed_claims.length, 0); assert.equal(d01.added_relations.length, 1);
    assert.deepEqual(bad, { error: 'unknown commit', commit: 'c9' });
    assert.equal(d1n.to, 'now'); assert.deepEqual(d1n.sources_changed, ['a', 'b']); assert.equal(d1n.new_conflicts.length, 0);
    assert.deepEqual(B.run([ing('z', 'c1', 5, 'Alpha Service depends on Beta Service.'), ing('a', 'c2', 5, 'Beta Service depends on Gamma Service.'),
      ['add', 'c3', 5, JSON.stringify(B.analyze('Gamma Service uses Delta DB.', 'y'))], ing('z', 'c3', 5, 'Alpha Service depends on Delta DB.'), ['commits']])[4],
      [{ commit: 'c1', time: 5, sources: ['z'] }, { commit: 'c2', time: 5, sources: ['a'] }, { commit: 'c3', time: 5, sources: ['y', 'z'] }]);  // in the order added, not by name or time
  });

  T('semdiff: two records of one source, with the cause told apart (source edit, reanalysis, both, none)', () => {
    const v1 = B.analyze(doc('2025-01-10', 'Checkout Service depends on Payment Gateway.', 'Latency of Checkout Service is 200 ms.', 'Ledger DB holds 4 TB.'), 'arch.md');
    const v2 = B.analyze(doc('2025-01-10', 'Checkout Service depends on Payment Gateway.', 'Latency of Checkout Service is 450 ms in EU.', 'Retention Policy constrains Ledger DB.'), 'arch.md');
    const old = JSON.parse(JSON.stringify(v1));  // as an older analyzer might have extracted it: lower confidence, a weaker relation
    const cur = v1.source.analyzer;
    old.source.analyzer = String(cur - 1); old.claims[1].confidence = 0.6; old.relationships[0].weight = 0.6;
    const o = B.run([['semdiff', JSON.stringify(v1), JSON.stringify(v2)], ['semdiff', JSON.stringify(old), JSON.stringify(v1)],
      ['semdiff', JSON.stringify(v1), JSON.stringify(v1)], ['semdiff', JSON.stringify(old), JSON.stringify(v2)], ['semdiff', 'nope', '{}']]);
    const [edit, re, none, both, bad] = o;
    assert.equal(edit.cause, 'source_edit'); assert.deepEqual(edit.analyzer, { from: cur, to: cur });
    assert.equal(edit.modified_claims.length, 1);
    assert.deepEqual(edit.modified_claims[0].changes.map(c => c.field), ['text', 'value', 'scope']);
    assert.deepEqual(edit.modified_claims[0].changes[2].to, { region: 'EU' });
    assert.deepEqual(edit.removed_claims.map(c => c.text), ['Ledger DB holds 4 TB.']);
    assert.deepEqual(edit.added_relations.map(r => r.predicate), ['constrains']);
    assert.ok(edit.added_entities.includes('retention-policy'));
    assert.equal(re.cause, 'reanalysis'); assert.deepEqual(re.analyzer, { from: String(cur - 1), to: cur });
    assert.deepEqual(re.modified_claims.map(m => m.changes), [[{ field: 'confidence', from: 0.6, to: 0.8 }]]);
    assert.deepEqual(re.modified_relations.map(m => m.changes), [[{ field: 'weight', from: 0.6, to: 1 }]]);
    assert.equal(re.added_claims.length + re.removed_claims.length, 0);
    assert.equal(none.cause, 'none'); assert.equal(none.modified_claims.length + none.added_claims.length + none.removed_claims.length, 0);
    assert.equal(both.cause, 'both');
    assert.deepEqual(bad, { error: 'bad record' });
  });

  T('traversal results own their hops, and an alias renames the ends of cached hops', () => {
    const o = B.run([ing('d1', 'c1', 1, 'Alpha Service depends on Beta Service. Beta Service depends on Gamma Service.'),
      ['impact', 'Gamma Service', '5'], ['alias', 'Beta Platform', 'Beta Service'], ['impact', 'Gamma Service', '5'], ['traverse', 'Alpha Service', 'depends_on', 'out', '3']]);
    const [beta, alpha] = o[1];
    assert.deepEqual(alpha.path[0], beta.path[0]); assert.notEqual(alpha.path[0], beta.path[0]); // equal, not the same object
    beta.path[0].evidence.provenance.line = -1; assert.ok(alpha.path[0].evidence.provenance.line >= 1);
    assert.deepEqual(o[3].map(x => x.entity), ['Beta Platform', 'Alpha Service']);
    assert.deepEqual(o[3][1].path.map(h => `${h.from}>${h.to}`), ['Gamma Service>Beta Platform', 'Beta Platform>Alpha Service']);
    assert.deepEqual(o[4][1].path.map(h => `${h.from}>${h.to}`), ['Alpha Service>Beta Platform', 'Beta Platform>Gamma Service']);
  });

  T('what-if: fork, violations, merge only when clean', () => {
    const base = [ing('arch', 'c1', 1, ARCH2)];
    const o = B.run([...base, ['fork'], ['fork.ingest', 'h', 'x', 2, doc('2025-01-10', 'Latency of Checkout Service is 900 ms.')], ['violations'], ['merge'], ['query', 'Checkout Service', 'claim', '', '', '', '', ''],
      ['fork'], ['fork.ingest', 'h2', 'x', 2, 'Billing App depends on Legacy Billing.'], ['violations'],
      ['fork'], ['fork.ingest', 'h3', 'x', 2, 'Region Map is eu.'], ['violations'], ['merge'], ['stats']]);
    assert.equal(o[3][0].type, 'conflict'); assert.equal(o[4].merged, false); assert.equal(o[5].facts.length, 2); // fork discarded from main
    assert.equal(o[8][0].type, 'depends_on_stale'); assert.equal(o[8][0].edge, 'Billing App depends_on Legacy Billing');
    assert.deepEqual(o[11], []); assert.equal(o[12].merged, true); assert.equal(o[13].sources, 2);
    assert.equal(B.run([['merge']])[0].error, 'no fork');
  });

  T('add ingests analyzer JSON identically to ingest (git-store path)', () => {
    const rec = B.analyze(OPS, 'ops');
    const viaAdd = B.run([['add', 'c1', 5, JSON.stringify(rec)], ['entity', 'Ledger DB']])[1], viaIngest = B.run([ing('ops', 'c1', 5, OPS), ['entity', 'Ledger DB']])[1];
    assert.deepEqual(viaAdd, viaIngest); assert.ok(viaAdd.claims.length >= 1);
    assert.equal(B.run([['add', 'c', 1, 'not json']])[0].error, 'bad record');
  });

  T('ask: deterministic QA routes to reasoning with cited evidence', () => {
    const ask = qs => B.run([ing('arch', 'c1', 100, ARCH1), ing('arch', 'c2', 200, ARCH2), ing('ops', 'c3', 300, OPS), ...qs.map(x => ['ask', x])]).slice(3);
    const [dep, dependsOn, hist, conf, trust, stale, prof, none] = ask(['What depends on Ledger DB?', 'What does Checkout Service depend on?', 'What changed in arch?', 'Any conflicts?',
      'Can I trust Ledger DB?', 'What is stale?', 'What do we know about checkout-svc?', 'Tell me about Unicorns']);
    assert.equal(dep.intent, 'impact'); assert.match(dep.answer, /Payment Gateway/); assert.match(dep.answer, /Checkout Service/); assert.ok(dep.evidence.length >= 2);
    assert.equal(dependsOn.intent, 'dependencies'); assert.match(dependsOn.answer, /Ledger DB/);
    assert.equal(hist.intent, 'history'); assert.match(hist.answer, /Legacy Billing/);
    assert.equal(conf.intent, 'conflicts'); assert.match(conf.answer, /Unresolved conflict \(value\)/); assert.equal(conf.evidence.length, 2);
    assert.equal(trust.intent, 'guardrails'); assert.match(trust.answer, /skewed/); assert.match(trust.answer, /->/);
    assert.equal(stale.intent, 'supersession'); assert.match(stale.answer, /Legacy Billing is stale/);
    assert.equal(prof.intent, 'profile'); assert.equal(prof.entity, 'Checkout Service'); assert.ok(prof.evidence.every(e => e.commit && e.provenance.line >= 1));
    assert.equal(none.intent, 'unknown'); assert.match(none.answer, /Known entities/);
  });

  T('guardrails: a statement counts at most the three strongest inherited guardrails and says how many more it reached', () => {
    const hub = [ing('arch', 'c1', 1, doc('2025-01-10', 'Checkout Service reportedly depends on Alpha Store.', 'Checkout Service depends on Beta Store.',
      'Checkout Service depends on Gamma Store.', 'Checkout Service depends on Delta Store.', 'Delta Store depends on Epsilon Store.', 'Latency of Checkout Service is 200 ms.')),
      ing('ops', 'c2', 2, doc('2025-01-11', ...['Alpha', 'Beta', 'Gamma', 'Delta', 'Epsilon'].map(x => `However, the ${x} Store figures are estimated.`)))];
    const id = B.run([...hub, ['query', '', '', '', '', '', '', '']])[2].facts.find(f => f.text === 'Latency of Checkout Service is 200 ms.').id;
    const [q, ex] = B.run([...hub, ['qualify', id], ['explain', id]]).slice(-2);
    // Alpha is reached over a hedged edge (0.94) and Epsilon over two hops (0.95): the three direct dependencies (0.9) count.
    assert.deepEqual(q.reasons.map(r => [r.entity, r.factor, r.hops]), [['Beta Store', 0.9, 1], ['Gamma Store', 0.9, 1], ['Delta Store', 0.9, 1]]);
    assert.equal(q.inherited_omitted, 2); assert.equal(q.effective_confidence, 0.583);
    assert.equal(ex.inherited_omitted, 2); assert.equal(ex.proof.penalties.length, 3); assert.equal(ex.effective_confidence, q.effective_confidence);
  });

  T('the conflict scan kept between calls (only changed buckets re-scanned) equals a full scan, through versions, aliases and forks', () => {
    let seed = 7;
    const rnd = () => (seed = (seed * 1103515245 + 12345) % 2147483648) / 2147483648, pick = a => a[Math.floor(rnd() * a.length)];
    const E = ['Checkout Service', 'Payment Gateway', 'Ledger DB', 'Search API', 'Billing App', 'Auth Proxy'];
    const line = () => { const x = pick(E), n = 10 * (1 + Math.floor(rnd() * 5)), r = rnd();
      return r < 0.35 ? `Latency of ${x} is ${n} ms.` : r < 0.55 ? (rnd() < 0.5 ? `${x} is cached.` : `${x} is not cached.`) : r < 0.7 ? `Latency of ${x} is now ${n} ms.` :
        r < 0.85 ? `${x} depends on ${pick(E)}.` : `Error rate of ${x} is ${n / 10}% in ${pick(['EU', 'US'])}.`; };
    const steps = [];
    for (let i = 0; i < 40; i++) {
      steps.push(ing(`s${i % 9}`, `c${i}`, i + 1, doc(`2025-0${1 + (i % 9)}-1${i % 10}`, ...Array.from({ length: 4 }, line))));
      if (i === 17) steps.push(['alias', 'Checkout Service', 'Checkout Svc', 'Search API']);
      if (i === 25) steps.push(['fork'], ing('s3', 'f1', 99, doc('2025-09-09', 'Latency of Ledger DB is 999 ms.')), ['merge']);
    }
    const end = [['conflicts'], ['supersessions'], ['audit']];
    const fresh = B.run([...steps, ...end]).slice(-3);
    const kept = B.run(steps.flatMap(s => [s, ['conflicts']]).concat(end)).slice(-3);
    assert.ok(fresh[0].length > 5 && fresh[1].hard.length > 2);  // the corpus exercises it
    assert.deepEqual(kept, fresh);
  });

  T('actors: parallel ingest_batch equals serial ingest; bench is deterministic; perf counters add up', () => {
    const docs = [['arch', 'c1', 100, ARCH1], ['ops', 'c2', 200, OPS], ['arch', 'c3', 300, ARCH2]];
    const serial = B.run([...docs.map(d => ing(...d)), ['conflicts'], ['impact', 'Ledger DB', '5'], ['stats']]).slice(3);
    const batch = B.run([['ingest_batch', docs.map(d => d.join('\t')).join('\x1e')], ['conflicts'], ['impact', 'Ledger DB', '5'], ['stats']]);
    assert.equal(batch[0].docs, 3); assert.equal(batch[0].bad, 0); assert.deepEqual(batch.slice(1), serial);
    const [b, p] = B.run([['bench', '2000'], ['perf']]);
    assert.equal(b.identical, true); assert.equal(b.runs.length, 2); assert.ok(b.runs[0].messages > 0 && b.runs[0].messages === b.runs[1].messages);
    assert.equal(p.sent, p.handled); assert.ok(p.activations >= 1 && p.activations <= 256); assert.ok(p.ops.some(o => o.op === 'traverse' && o.messages > 0));
  });

  T('unix times and large offsets survive exactly (no %g rounding)', () => {
    const now = 1733400123, pad = 'Filler line here. '.repeat(60001) + '\n'; // deduped to one claim; next line's offset 1080018 > 1e6
    const [, h, q, i] = B.run([ing('big', 'c1', now, pad + 'Alpha Service depends on Beta Service.'), ['history', 'big'], ['query', '', '', 'depends_on', '', '', '', ''], ['introduced', 'big', 'nope']]);
    assert.equal(h[0].time, now); assert.equal(q.edges[0].time, now);
    assert.ok(q.edges[0].provenance.offset > 1e6); assert.equal(q.edges[0].provenance.offset, B.analyze(pad + 'Alpha Service depends on Beta Service.', 'big').relationships[0].provenance.offset);
    assert.equal(i, null);
  });

  T('read-only ops do not register the names they look up', () => {
    const o = B.run([ing('a', 'c1', 1, 'Alpha Service depends on Beta Service.'), ['entity', 'Nobody Here'], ['caveats', 'Ghost'], ['traverse', 'Phantom Thing', '', '', ''],
      ['query', 'Unseen', '', '', '', '', '', ''], ['stats'], ['ask', 'Tell me about unicorns']]);
    assert.deepEqual(o[5].entities, ['Alpha Service', 'Beta Service']);
    assert.doesNotMatch(o[6].answer, /Nobody|Ghost|Phantom|Unseen/);
  });

  T('what-if: a fork that supersedes an existing dependency is a violation; fork.<main-only op> is refused', () => {
    const o = B.run([ing('a', 'c1', 1, 'Billing App depends on Legacy Billing.'), ['fork'], ['fork.ingest', 'b', 'c2', 2, 'New Billing supersedes Legacy Billing.'], ['violations'], ['merge'], ['stats'],
      ['fork'], ['fork.reset'], ['fork.merge'], ['fork.violations'], ['fork.fork'], ['stats']]);
    assert.equal(o[3].length, 1); assert.equal(o[3][0].type, 'depends_on_stale'); assert.equal(o[3][0].edge, 'Billing App depends_on Legacy Billing');
    assert.equal(o[4].merged, false); assert.equal(o[5].sources, 1);
    for (const r of o.slice(7, 11)) assert.equal(r.error, 'not a fork op');
    assert.equal(o[11].facts, 1); // main store untouched
    // a violation already present in the main store is not blamed on the fork
    const p = B.run([ing('a', 'c1', 1, 'Billing App depends on Legacy Billing. New Billing supersedes Legacy Billing.'), ['fork'], ['fork.ingest', 'h', 'x', 2, 'Region Map is eu.'], ['violations']]);
    assert.deepEqual(p[3], []);
  });

  T('dates in statements: a month and day, a year and month numbers, are time words, not the wording that is compared', () => {
    const o = B.run([ing('a', 'c1', 1, 'Latency of Checkout Service was 200 ms on February 12.'), ing('b', 'c2', 2, 'Latency of Checkout Service was 300 ms on February 12.'),
      ing('c', 'c3', 3, 'Uptime of Ledger DB was 99 percent on 2025-03-01.'), ing('d', 'c4', 4, 'Uptime of Ledger DB was 97 percent on 2025-03-01.'), ['conflicts']]);
    assert.deepEqual(o[4].map(c => [c.entities[0], c.reason, c.type]), [['Checkout Service', 'value', 'direct'], ['Ledger DB', 'value', 'direct']]);
  });

  // A small knowledge base for proofs, select and audit.
  const KB4 = [
    ing('arch', 'c1', 1, doc('2025-01-10', 'Checkout Service depends on Payment Gateway.', 'Payment Gateway reportedly depends on Ledger DB.', 'Latency of Checkout Service is 200 ms.',
      'Retention Policy constrains Ledger DB.', 'Metrics Pipeline measures Checkout Service.', 'We decided to use Legacy Billing for refunds.')),
    ing('ops', 'c2', 2, doc('2025-02-10', 'Latency of Checkout Svc is 450 ms.', 'However, the Metrics Pipeline baseline is skewed.', 'Error rate of Payment Gateway is 2% in EU.',
      'Uptime of Ledger DB was 99% in Q3 2024.')),
    ing('sre', 'c3', 3, doc('2025-02-12', 'Error rate of Payment Gateway is 5% in US.', 'Error rate of Payment Gateway is 3%.', 'Report Tool depends on Legacy Billing.')),
    ing('plan', 'c4', 4, doc('2025-03-01', 'Payment Gateway supersedes Legacy Billing.', 'Checkout Service must not exceed 300 ms.', 'Something happened today.'))];
  const run4 = (...steps) => B.run([...KB4, ...steps]).slice(KB4.length);

  T('proofs: every answer carries a tree of steps with rules, confidence, supporting records, penalties and open conflicts', () => {
    const [imp, trust, conf, stale, prof, pol] = run4(['ask', 'What depends on Ledger DB?'], ['ask', 'Can I trust Checkout Service?'], ['ask', 'Any conflicts?'],
      ['ask', 'What is stale?'], ['ask', 'Tell me about Ledger DB'], ['ask', 'What is affected by Retention Policy?']);
    const p = imp.proof;
    assert.equal(p.conclusion, imp.answer); assert.deepEqual(p.rules, ['edge', 'transitive_dependency']);
    // Changing Ledger DB affects what depends on it; the policy that constrains it is not affected by it.
    assert.deepEqual(p.steps.map(s => [s.claim, s.rule, s.confidence]), [['Changing Ledger DB affects Payment Gateway', 'edge', 0.6],
      ['Changing Ledger DB affects Checkout Service', 'transitive_dependency', 0.6]]);
    assert.deepEqual(p.steps[1].steps.map(s => s.claim), ['Payment Gateway depends_on Ledger DB', 'Checkout Service depends_on Payment Gateway']);
    assert.equal(p.confidence, 0.6);  // the weakest thing it asserts
    assert.deepEqual(p.penalties.map(x => [x.type, x.edge]), [['weak_edge', 'Payment Gateway depends_on Ledger DB']]);
    // Changing the policy reaches Ledger DB and everything that depends on it, each path through the constraint.
    assert.deepEqual(pol.proof.steps.map(s => [s.claim, s.confidence]), [['Changing Retention Policy affects Ledger DB', 1],
      ['Changing Retention Policy affects Payment Gateway', 0.6], ['Changing Retention Policy affects Checkout Service', 0.6]]);
    assert.deepEqual(pol.proof.penalties.map(x => [x.type, x.edge]), [['constraint_on_path', 'Retention Policy constrains Ledger DB'], ['weak_edge', 'Payment Gateway depends_on Ledger DB']]);
    assert.ok(p.support.every(e => e.source_ref && e.commit && e.provenance.length > 0));
    assert.equal(trust.proof.steps.length, 5);  // one per claim about Checkout Service
    const lat = trust.proof.steps.find(s => s.claim === 'Latency of Checkout Service is 200 ms.');
    assert.equal(lat.rule, 'guardrail.discount'); assert.deepEqual(lat.steps.map(s => s.rule), ['stated', 'guardrail.rule', 'guardrail.caveat.inherited', 'guardrail.constraint.inherited']);
    assert.deepEqual(lat.steps[2].steps.map(s => s.claim), ['Metrics Pipeline measures Checkout Service']);
    assert.equal(trust.proof.confidence, Math.min(...trust.proof.steps.map(s => s.confidence)));
    assert.equal(trust.proof.conflicts.length, 1);  // the latency figures disagree
    assert.ok(trust.proof.penalties.every(x => x.factor > 0 && x.factor < 1));
    assert.deepEqual(conf.proof.steps.map(s => s.rule).sort(), ['conflict.value_mismatch', 'conflict.value_mismatch', 'context_difference.scope']);
    assert.equal(conf.proof.conflicts.length, 2); assert.equal(conf.proof.steps.find(s => s.rule.startsWith('context')).confidence, null);
    assert.equal(conf.proof.confidence, 0.8);  // context differences are not part of the conclusion's strength
    assert.deepEqual(conf.proof.steps[0].steps.map(s => s.rule), ['stated', 'stated']);
    assert.ok(stale.proof.rules.includes('supersession.explicit'));
    assert.equal(prof.proof.confidence, null); assert.deepEqual([...new Set(prof.proof.steps.map(s => s.rule))].sort(), ['edge', 'stated']);
  });

  T('explain: a statement\'s effective confidence proved, with the conflicts and overrides it is part of', () => {
    const facts = run4(['query', '', '', '', '', '', '', ''])[0].facts, id = t => facts.find(f => f.text === t).id;
    const [lat, plain, none] = run4(['explain', id('Latency of Checkout Service is 200 ms.')], ['explain', id('Report Tool depends on Legacy Billing.')], ['explain', 'nope']);
    assert.equal(lat.fact.text, 'Latency of Checkout Service is 200 ms.'); assert.equal(lat.base_confidence, 0.8);
    assert.equal(lat.proof.confidence, lat.effective_confidence); assert.ok(lat.effective_confidence < 0.8);
    assert.deepEqual(lat.proof.steps[0].steps.map(s => s.rule), ['stated', 'guardrail.rule', 'guardrail.caveat.inherited', 'guardrail.constraint.inherited', 'conflict.value_mismatch']);
    assert.equal(lat.proof.conflicts.length, 1); assert.equal(lat.proof.penalties.length, 3);
    assert.equal(plain.proof.steps[0].rule, 'guardrail.discount');  // Legacy Billing is superseded: stale
    assert.deepEqual(plain.proof.penalties.map(x => x.type), ['stale']);
    assert.equal(none, null);
  });

  T('select: filters compose; statements and relations; as of a commit, added between commits, reachable from an entity', () => {
    const o = run4(
      ['select', '{"entity":"checkout-service","kind":"claim"}'], ['select', '{"kind":"claim","min_effective_confidence":0.7}'], ['select', '{"has_conflict":true}'],
      ['select', '{"conflict_type":"scope_conditional"}'], ['select', '{"scope":{"region":"eu"}}'], ['select', '{"scope":{"time_window":"2024"}}'],
      ['select', '{"predicate":"depends_on","reachable_from":{"entity":"Checkout Service","max_hops":1}}'], ['select', '{"added_between":["c2","c4"],"kind":"relationship"}'],
      ['select', '{"as_of":"c2","entity":"Payment Gateway"}'], ['select', '{"modality":"rule"}'], ['select', '{"text":"ERROR RATE","unscoped":true}'],
      ['select', '{"kind":"claim","limit":2}'], ['select', '{"qualified":false,"kind":"claim"}'], ['select', ''],
      ['select', '{"bogus":1}'], ['select', '{"as_of":"c9"}'], ['select', '{"scope":{"planet":"mars"}}'], ['select', '{"kind":"rumour"}'], ['select', '[1]'],
      ['query', '', '', '', '', '', '', '']);
    const texts = r => r.facts.map(f => f.text), rels = r => r.edges.map(e => `${e.subject} ${e.predicate} ${e.object}`);
    assert.deepEqual(texts(o[0]), ['Checkout Service depends on Payment Gateway.', 'Latency of Checkout Service is 200 ms.', 'Metrics Pipeline measures Checkout Service.',
      'Latency of Checkout Svc is 450 ms.', 'Checkout Service must not exceed 300 ms.']);
    assert.equal(o[0].edges.length, 0);
    assert.ok(o[1].facts.length > 0 && o[1].facts.every(f => f.effective_confidence >= 0.7));
    assert.deepEqual(texts(o[2]), ['Latency of Checkout Service is 200 ms.', 'Latency of Checkout Svc is 450 ms.', 'Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 3%.']);
    assert.deepEqual(texts(o[3]), ['Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 5% in US.']);
    assert.deepEqual(texts(o[4]), ['Error rate of Payment Gateway is 2% in EU.']); assert.deepEqual(texts(o[5]), ['Uptime of Ledger DB was 99% in Q3 2024.']);
    assert.deepEqual(rels(o[6]), ['Checkout Service depends_on Payment Gateway', 'Payment Gateway depends_on Ledger DB']); assert.equal(o[6].facts.length, 0);
    assert.deepEqual(rels(o[7]), ['Report Tool depends_on Legacy Billing', 'Payment Gateway supersedes Legacy Billing']); assert.equal(o[7].facts.length, 0);
    assert.deepEqual(texts(o[8]), ['Checkout Service depends on Payment Gateway.', 'Payment Gateway reportedly depends on Ledger DB.', 'Error rate of Payment Gateway is 2% in EU.']);
    assert.deepEqual(texts(o[9]), ['Checkout Service must not exceed 300 ms.']);
    assert.deepEqual(texts(o[10]), ['Error rate of Payment Gateway is 3%.']);
    assert.equal(o[11].facts.length, 2); assert.equal(o[11].truncated, true); assert.ok(o[11].count.facts > 2);
    assert.ok(o[12].facts.every(f => texts(o[1]).length >= 0 && f.effective_confidence === f.confidence));
    assert.equal(o[13].count.facts, o.at(-1).facts.length); assert.equal(o[13].count.edges, o.at(-1).edges.length);  // no filter: everything current
    assert.deepEqual(o.slice(14, 19), [{ error: 'unknown filter', key: 'bogus' }, { error: 'unknown commit', commit: 'c9' }, { error: 'unknown scope dimension', dimension: 'planet' },
      { error: 'unknown kind', kind: 'rumour' }, { error: 'bad filter' }]);
  });

  T('select: superseded statements say what supersedes them (an update or a new owner), as of the selected state', () => {
    const [sup, cur, then] = run4(['ingest', 'arch2', 'c5', 5, doc('2025-03-05', 'Latency of Checkout Service is now 250 ms.', 'Team Alpha owns Checkout Service.')],
      ['ingest', 'org', 'c6', 6, doc('2025-03-06', 'Team Beta owns Checkout Service.')],
      ['select', '{"superseded":true}'], ['select', '{"superseded":false,"text":"checkout service"}'], ['select', '{"superseded":true,"as_of":"c5"}']).slice(2);
    assert.deepEqual(sup.facts.map(f => [f.text, f.superseded_by.kind]), [['Latency of Checkout Service is 200 ms.', 'update'], ['Latency of Checkout Svc is 450 ms.', 'update'],
      ['Team Alpha owns Checkout Service.', 'owner_change']]);
    assert.deepEqual(sup.facts[0].superseded_by.delta, { reason: 'value', from: '200', to: '250' });
    assert.equal(sup.facts[0].superseded_by.by.text, 'Latency of Checkout Service is now 250 ms.'); assert.equal(sup.facts[0].superseded_by.by.commit, 'c5');
    assert.deepEqual(sup.facts[2].superseded_by.delta, { reason: 'owner', from: 'Team Alpha', to: 'Team Beta' }); assert.equal(sup.facts[2].superseded_by.by.commit, 'c6');
    assert.equal(sup.edges.length, 0);  // a statement filter
    assert.ok(cur.facts.some(f => f.text === 'Latency of Checkout Service is now 250 ms.') && cur.facts.every(f => f.superseded_by === null && !/200 ms|450 ms|Team Alpha/.test(f.text)));
    assert.deepEqual(then.facts.map(f => f.text), ['Latency of Checkout Service is 200 ms.', 'Latency of Checkout Svc is 450 ms.']);  // before Team Beta
  });

  T('audit: open conflicts, low confidence, ungrounded statements, superseded decisions, expired windows, stale dependencies, orphans, aging', () => {
    const [a, later, strict, empty] = [...run4(['audit'], ['audit', '2027-01-01', '', '365'], ['audit', '', '0.7']), B.run([['audit']])[0]];
    assert.equal(a.as_of, '2025-03-01'); assert.equal(a.ok, false);
    assert.deepEqual(a.summary, { statements: 16, relations: 6, sources: 4, entities: 7, open_conflicts: 2, resolved_conflicts: 0, context_differences: 1, low_confidence: 1,
      ungrounded: 1, superseded_decisions: 1, expired: 1, stale_dependencies: 1, rule_violations: 1, orphaned_entities: 0, aging: 0 });
    // The rule does not say what must stay under 300 ms, so a latency of 450 ms only may break it.
    assert.deepEqual(a.rule_violations.map(v => [v.certainty, v.attribute, v.statement.text, v.rule.text]), [['possible', 'unstated', 'Latency of Checkout Svc is 450 ms.', 'Checkout Service must not exceed 300 ms.']]);
    assert.match(a.rule_violations[0].explanation, /may break .*; the rule does not say what it bounds$/);
    assert.deepEqual(a.ungrounded.map(f => f.text), ['Something happened today.']);
    assert.deepEqual(a.low_confidence.map(x => [x.fact.text, x.effective_confidence]), [['Payment Gateway reportedly depends on Ledger DB.', 0.44]]);
    assert.deepEqual(a.superseded_decisions.map(x => [x.fact.text, x.why]), [['We decided to use Legacy Billing for refunds.', 'Legacy Billing is superseded']]);
    assert.deepEqual(a.expired.map(x => [x.window, x.ended]), [['2024-Q3', '2024-10-01']]);
    assert.deepEqual(a.stale_dependencies.map(x => x.edge), ['Report Tool depends_on Legacy Billing']);
    assert.equal(a.summary.open_conflicts, a.open_conflicts.length); assert.ok(a.open_conflicts.every(c => c.unresolved));
    assert.ok(later.summary.aging > 0 && later.aging.every(x => x.age_days > 365));
    assert.ok(strict.summary.low_confidence > 0 && strict.low_confidence.every(x => x.effective_confidence < 0.7));
    assert.equal(empty.ok, true); assert.equal(empty.as_of, null); assert.equal(empty.summary.statements, 0);
    const [orph] = run4(['alias', 'Ghost Service', 'Phantom Svc'], ['ingest', 'sre', 'c5', 5, doc('2025-02-12', 'Error rate of Payment Gateway is 5% in US.')], ['audit']).slice(2);
    assert.deepEqual(orph.orphaned_entities, ['Ghost Service', 'Report Tool']);  // only an alias; no longer mentioned after the new version
    assert.equal(orph.summary.stale_dependencies, 0);
    // A bare quarter has no year: the statement is dated by its source, not by when it was committed.
    const [q3] = run4(['ingest', 'plan2', 'c5', 1767225600, doc('2025-03-02', 'We will migrate Ledger DB in Q3.')], ['audit']).slice(1);
    assert.equal(q3.as_of, '2025-03-02');
  });

  T('denied relations are never walked; a later "no longer" retracts a relation, a plain denial clashes with it', () => {
    const NEG = [ing('a', 'c1', 100, doc('2025-01-10', 'Report Tool depends on Legacy API.', 'Legacy API depends on Ledger DB.', 'Checkout Service uses Redis.')),
      ing('b', 'c2', 200, doc('2025-03-10', 'Legacy API no longer depends on Ledger DB.', 'Checkout Service does not use Redis.', 'Billing App does not depend on Ledger DB.'))];
    const ids = B.run([...NEG, ['select', '{"text":"Legacy API depends on Ledger DB"}']]).at(-1);
    const o = B.run([...NEG, ['traverse', 'Report Tool', 'depends_on', 'out', '3'], ['impact', 'Ledger DB', '5'], ['supersessions'], ['conflicts'],
      ['select', '{"polarity":"negative","kind":"claim"}'], ['select', '{"superseded":true}'], ['explain', ids.facts[0].id], ['ask', 'What no longer holds?'],
      ['query', '', '', 'depends_on', '', '', '', '']]).slice(2);
    assert.deepEqual(o[0].map(r => r.entity), ['Legacy API']);  // not Ledger DB: the relation was retracted
    assert.deepEqual(o[1], []);  // nothing depends on Ledger DB any more: retracted, or denied
    assert.deepEqual(o[2].hard.map(h => [h.kind, h.relation, h.superseding_commit]), [['retraction', 'Legacy API depends_on Ledger DB', 'c2']]);
    assert.deepEqual(o[3].map(c => [c.reason, c.type, c.status, c.basis, c.relation, c.a.text, c.b.text]),
      [['polarity', 'direct', 'open', 'relation', 'Checkout Service uses Redis', 'Checkout Service uses Redis.', 'Checkout Service does not use Redis.']]);
    assert.deepEqual(o[4].facts.map(f => [f.text, f.negation]), [['Legacy API no longer depends on Ledger DB.', 'no_longer'],
      ['Checkout Service does not use Redis.', 'not'], ['Billing App does not depend on Ledger DB.', 'not']]);
    assert.deepEqual(o[5].facts.map(f => [f.text, f.superseded_by.kind, f.superseded_by.by.commit]), [['Legacy API depends on Ledger DB.', 'retraction', 'c2']]);
    assert.match(o[5].facts[0].why[0], /^retracted by "Legacy API no longer depends on Ledger DB\." @c2$/);
    assert.ok(o[6].proof.rules.includes('supersession.retraction'));
    assert.equal(o[7].intent, 'supersession'); assert.match(o[7].answer, /Retracted: Legacy API depends_on Ledger DB \[a\] no longer holds/);
    assert.deepEqual(o[8].edges.map(e => [e.subject, e.object, e.polarity, e.negation]), [['Report Tool', 'Legacy API', 'positive', undefined],
      ['Legacy API', 'Ledger DB', 'positive', undefined], ['Legacy API', 'Ledger DB', 'negative', 'no_longer'], ['Billing App', 'Ledger DB', 'negative', 'not']]);
    // An older "no longer" does not retract a relation taken up again later, and nothing conflicts.
    const r = B.run([ing('b', 'c1', 100, doc('2025-01-10', 'Legacy API no longer depends on Ledger DB.')), ing('a', 'c2', 200, doc('2025-03-10', 'Legacy API depends on Ledger DB.')),
      ['traverse', 'Legacy API', 'depends_on', 'out', '2'], ['conflicts'], ['supersessions']]).slice(2);
    assert.deepEqual(r[0].map(x => x.entity), ['Ledger DB']); assert.deepEqual(r[1], []); assert.deepEqual(r[2].hard, []);
  });

  T('conflicts: a later statement that overrides a side resolves a conflict; the lifecycle says when each opened and closed', () => {
    const E1 = ing('eu', 'c1', 100, doc('2025-02-10', 'Error rate of Payment Gateway is 2% in EU.')), E2 = ing('eu2', 'c2', 200, doc('2025-02-12', 'Error rate of Payment Gateway is 3% in EU.'));
    const o = B.run([E1, E2, ['conflicts.history'], ing('eu3', 'c3', 300, doc('2025-02-20', 'Error rate of Payment Gateway is now 1% in EU.')),
      ['conflicts'], ['audit'], ['select', '{"conflict_status":"resolved"}'], ['select', '{"has_conflict":true}'], ['conflicts.history'], ['conflicts.history', 'Ledger DB']]).slice(2);
    assert.deepEqual(o[0].summary, { total: 1, open: 1, resolved: 0, closed: 0, context_differences: 0 });
    assert.deepEqual([o[0].conflicts[0].status, o[0].conflicts[0].opened.commit, o[0].conflicts[0].closed, o[0].conflicts[0].current], ['open', 'c2', null, true]);
    assert.deepEqual(o[2].map(c => [c.status, c.unresolved, c.resolved_by.kind, c.resolved_by.statement.commit]), [['resolved', false, 'update', 'c3']]);
    assert.deepEqual([o[3].summary.open_conflicts, o[3].summary.resolved_conflicts], [0, 1]);
    assert.deepEqual(o[4].facts.map(f => f.text), ['Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 3% in EU.']);
    assert.deepEqual(o[4].facts[0].conflicts_with.map(c => [c.source_ref, c.status]), [['eu2', 'resolved']]);
    assert.equal(o[5].count.facts, 0);
    const h = o[6].conflicts[0];
    assert.deepEqual([h.status, h.opened.commit, h.introduced_by.a.commit, h.introduced_by.b.commit, h.closed.commit, h.closed_by.kind, h.closed_by.statement.text],
      ['resolved', 'c2', 'c1', 'c2', 'c3', 'update', 'Error rate of Payment Gateway is now 1% in EU.']);
    assert.equal(o[7].summary.total, 0);  // filtered by an entity it does not involve
    // A side retired by a later version of its source closes the conflict; the current scan no longer has it.
    const r = B.run([E1, E2, ing('eu2', 'c3', 300, doc('2025-02-12', 'Error rate of Payment Gateway is 2% in EU.')), ['conflicts.history'], ['conflicts']]).slice(3);
    const c = r[0].conflicts[0];
    assert.deepEqual([c.status, c.opened.commit, c.closed.commit, c.closed_by.kind, c.closed_by.statements.map(s => s.text), c.current],
      ['closed', 'c2', 'c3', 'retired', ['Error rate of Payment Gateway is 3% in EU.'], false]);
    assert.deepEqual(r[1], []);
  });

  T('rule violations: quantities outside a rule\'s bound, by attribute or entity, with certainty; in audit, select, ask and merge', () => {
    const RV = [ing('policy', 'c1', 100, doc('2025-01-10', 'Do not cache past 15 minutes.', 'Latency of Checkout Service must not exceed 300 ms.', 'Latency of Checkout Service is 250 ms.')),
      ing('plan', 'c2', 200, doc('2025-03-01', 'Decision: Marcus is shipping a 10-minute Redis cache.', 'We will set the cache TTL to 30 minutes for Checkout Service.',
        'Latency of Checkout Service is 450 ms.', 'Latency of Payment Gateway is 900 ms.', 'Keep the cache TTL under 20 minutes in EU staging.', 'Caching should cut latency by ~60%.'))];
    const o = B.run([...RV, ['rule_violations'], ['select', '{"violates_rule":true}'], ['ask', 'Which statements violate a rule?'], ['audit'], ['rule_violations', 'Payment Gateway'],
      ['fork'], ['fork.ingest', 'x', 'c3', 300, doc('2025-03-02', 'We will set the cache TTL to 45 minutes for Search Service.')], ['merge']]).slice(2);
    // Statements in record order: a record's claims, then its decisions.
    assert.deepEqual(o[0].violations.map(v => [v.certainty, v.about, v.quantity.text, v.allowed.comparator, v.allowed.base_value, v.allowed.base_unit, v.rule.text]), [
      ['possible', 'ttl', '20 minutes', '<=', 900, 's', 'Do not cache past 15 minutes.'], ['definite', 'ttl', '30 minutes', '<=', 900, 's', 'Do not cache past 15 minutes.'],
      ['definite', 'latency', '450 ms', '<=', 0.3, 's', 'Latency of Checkout Service must not exceed 300 ms.']]);
    assert.deepEqual([o[0].count, o[0].definite], [3, 2]);
    assert.match(o[0].violations[1].explanation, /^30 minutes \(1800 s\) breaks "Do not cache past 15 minutes\." \(allowed <= 900 s\)$/);
    assert.deepEqual(o[1].facts.map(f => f.text), ['Latency of Checkout Service is 450 ms.', 'Keep the cache TTL under 20 minutes in EU staging.',
      'We will set the cache TTL to 30 minutes for Checkout Service.']);
    assert.match(o[1].facts[0].why[0], /^breaks "Latency of Checkout Service must not exceed 300 ms\." \(definite: 450 ms, allowed <= 0\.3 s\)$/);
    assert.equal(o[2].intent, 'rule_violations'); assert.deepEqual(o[2].query, { op: 'select', args: { violates_rule: true } }); assert.equal(o[2].items.length, 3);
    assert.ok(o[2].proof.rules.includes('rule_violation.definite') && o[2].proof.rules.includes('rule_violation.possible'));
    assert.deepEqual([o[3].summary.rule_violations, o[3].ok], [3, false]);
    assert.equal(o[4].count, 0);  // the latency rule names Checkout Service, not Payment Gateway
    assert.equal(o[7].merged, false);
    assert.deepEqual(o[7].violations.map(v => [v.type, v.certainty, v.statement.text]), [['rule_violation', 'definite', 'We will set the cache TTL to 45 minutes for Search Service.']]);
    assert.deepEqual(o[0].violations.map(v => v.attribute), ['same', 'same', 'same']);
    // A bare bound on a service and a cache TTL may measure different things: at most possible, and said so.
    const bare = B.run([ing('p', 'c1', 1, doc('2025-01-10', 'Checkout Service must not exceed 300 ms.', 'Marcus is shipping a 10-minute Redis cache for Checkout Service.')), ['rule_violations']])[1];
    assert.deepEqual(bare.violations.map(v => [v.certainty, v.attribute, v.quantity.text]), [['possible', 'unstated', '10-minute']]);
    assert.equal(bare.definite, 0);
    // A figure an update replaced no longer breaks the rule; the new figure is held to every rule in force.
    const up = B.run([ing('ops', 'c1', 100, doc('2025-01-10', 'Latency of Checkout Service must not exceed 300 ms.', 'Latency of Checkout Service is 450 ms.')), ['rule_violations'],
      ing('ops2', 'c2', 200, doc('2025-02-10', 'Latency of Checkout Service is now 280 ms.')), ['rule_violations'], ['select', '{"violates_rule":true}'],
      ing('pol', 'c3', 300, doc('2025-03-10', 'Latency of Checkout Service must now not exceed 200 ms.')), ['rule_violations']]);
    assert.deepEqual([up[1].count, up[3].count, up[4].count.facts], [1, 0, 0]);
    assert.deepEqual(up[6].violations.map(v => [v.certainty, v.statement.text, v.rule.text]), [['definite', 'Latency of Checkout Service is now 280 ms.', 'Latency of Checkout Service must now not exceed 200 ms.']]);
  });

  T('impact.invalidate: what loses effective confidence if an entity is invalid, along which edges; a dropped relation', () => {
    const IV = [ing('arch', 'c1', 100, doc('2025-01-10', 'Checkout Service depends on Payment Gateway.', 'Payment Gateway depends on Ledger DB.', 'Latency of Checkout Service is 200 ms.',
      'Error rate of Payment Gateway is 2%.', 'However, Ledger DB backups are untested.'))];
    const id = B.run([...IV, ['select', '{"text":"Payment Gateway depends on Ledger DB"}']]).at(-1).facts[0].id;
    const o = B.run([...IV, ['impact.invalidate', 'Ledger DB'], ['impact.invalidate', id, 'relation'], ['impact.invalidate', 'nope', 'relation']]).slice(1);
    // Largest drop first: stale on the entity itself (x0.8), then inherited over one hop (x0.9) and two (x0.95).
    assert.deepEqual(o[0].affected.map(a => [a.fact.text, a.hops, a.before, a.after]), [
      ['However, Ledger DB backups are untested.', 0, 0.8, 0.64], ['Payment Gateway depends on Ledger DB.', 0, 0.64, 0.512],
      ['Error rate of Payment Gateway is 2%.', 1, 0.72, 0.648], ['Checkout Service depends on Payment Gateway.', 1, 0.76, 0.722],
      ['Latency of Checkout Service is 200 ms.', 2, 0.76, 0.722]]);
    assert.deepEqual(o[0].affected[4].via.map(v => v.edge), ['Payment Gateway depends_on Ledger DB', 'Checkout Service depends_on Payment Gateway']);
    assert.deepEqual(o[0].by_entity, [{ entity: 'Checkout Service', hops: 2, statements: 1 }, { entity: 'Ledger DB', hops: 0, statements: 2 }, { entity: 'Payment Gateway', hops: 1, statements: 2 }]);
    assert.equal(o[0].already_stale, false);
    // Without the edge, the caveat on Ledger DB no longer reaches what relies on Payment Gateway: confidence rises.
    assert.equal(o[1].kind, 'relation'); assert.equal(o[1].target, 'Payment Gateway depends_on Ledger DB');
    assert.deepEqual(o[1].disconnected, ['Checkout Service', 'Payment Gateway']);
    assert.ok(o[1].affected.length === 3 && o[1].affected.every(a => a.after > a.before), JSON.stringify(o[1].affected.map(a => [a.fact.text, a.before, a.after])));
    assert.equal(o[2].error, 'no current relation with that id');
  });

  T('select: polarity, actor, standard, grounded, confidence below, expiry, aging, outdated, stale dependencies, client; every result says why; audit queries list exactly its records', () => {
    const X = ing('a5', 'c5', 5, doc('2025-03-02', 'Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.', 'Security (Priya) flagged a PCI-DSS rule.',
      'The proposal was approved by Priya.', 'Checkout Service does not use Redis on iOS clients.', 'Load Test Report contradicts Metrics Pipeline.'));
    const o = run4(X, ['select', '{"polarity":"negative"}'], ['select', '{"actor":"priya"}'], ['select', '{"actor_role":"owner"}'], ['select', '{"standard":"pci"}'],
      ['select', '{"grounded":false}'], ['select', '{"scope":{"client":"ios"}}'], ['select', '{"stale_dependency":true}'], ['select', '{"kind":["decision","caveat"],"outdated":true}'],
      ['select', '{"polarity":"sideways"}'], ['select', '{"date":"someday","expired":true}'], ['audit'], ['audit', '2027-01-01']).slice(1);
    const texts = r => r.facts.map(f => f.text);
    assert.deepEqual(texts(o[0]), ['Checkout Service does not use Redis on iOS clients.']);
    assert.deepEqual(o[0].facts[0].why, ['polarity negative (not)']); assert.equal(o[0].edges[0].negation, 'not');
    assert.deepEqual(texts(o[1]), ['Security (Priya) flagged a PCI-DSS rule.', 'The proposal was approved by Priya.']);
    assert.deepEqual(o[1].facts.map(f => f.why[0]), ['actor Priya (flagged_by)', 'actor Priya (approver)']);
    assert.deepEqual(texts(o[2]), ['Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.']);
    assert.deepEqual(o[3].facts.map(f => [f.text, f.why[0]]), [['Security (Priya) flagged a PCI-DSS rule.', 'invokes PCI DSS']]);
    assert.deepEqual(texts(o[4]), ['However, the Metrics Pipeline baseline is skewed.', 'Something happened today.'].filter(t => texts(o[4]).includes(t)));
    assert.ok(texts(o[4]).includes('Something happened today.') && o[4].facts.every(f => f.entities.length === 0 && f.why[0] === 'mentions no entity'));
    assert.deepEqual(texts(o[5]), ['Checkout Service does not use Redis on iOS clients.']);
    assert.deepEqual(o[6].edges.map(e => [`${e.subject} ${e.predicate} ${e.object}`, e.why[0]]), [['Report Tool depends_on Legacy Billing', 'depends on Legacy Billing, which is superseded']]);
    assert.equal(o[6].facts.length, 0);
    assert.deepEqual(o[7].facts.map(f => [f.text, f.why[1]]), [['We decided to use Legacy Billing for refunds.', 'about Legacy Billing, which is superseded']]);
    assert.deepEqual([o[8].error, o[9].error], ['polarity is positive or negative', 'bad date']);
    // Every statement carries its effective confidence, what supersedes it and what it conflicts with.
    for (const r of o.slice(0, 8)) for (const f of r.facts) assert.ok('effective_confidence' in f && 'superseded_by' in f && Array.isArray(f.conflicts_with) && Array.isArray(f.why), f.text);
    // A contradiction stated outright is an open conflict, and its query selects the statement that says it.
    assert.deepEqual(o[10].open_conflicts.filter(c => c.type === 'asserted').map(c => [c.entities, c.b]), [[['Load Test Report', 'Metrics Pipeline'], null]]);
    // Each audit category's query selects exactly the records the category lists.
    for (const a of o.slice(10)) {
      const cats = Object.entries(a.queries).filter(([, q]) => q);
      const sel = run4(X, ...cats.map(([, q]) => ['select', JSON.stringify({ ...q, limit: 1000 })])).slice(1);
      cats.forEach(([cat, q], i) => {
        const got = [...sel[i].facts.map(f => f.id), ...sel[i].edges.map(e => e.id)].sort();
        const listed = a[cat].flatMap(x => cat.endsWith('conflicts') || cat === 'context_differences' ? [x.a ? x.a.id : null, x.b ? x.b.id : null]
          : cat === 'stale_dependencies' ? [x.evidence.id] : cat === 'rule_violations' ? [x.statement.id] : [(x.fact || x).id]).filter(Boolean);
        assert.deepEqual(got, [...new Set(listed)].sort(), `${cat}: ${JSON.stringify(q)}`);
      });
    }
  });

  T('ask: every answer carries the query that reproduces it and its items; who-questions name actors', () => {
    const X = ing('a5', 'c5', 5, doc('2025-03-02', 'Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.', 'The proposal was approved by Priya.', 'Team Beta owns Checkout Service.'));
    const o = run4(X, ['ask', 'What conflicts exist about Checkout Service?'], ['ask', 'What depends on Ledger DB?'], ['ask', 'What does Checkout Service depend on?'],
      ['ask', 'Can I trust Checkout Service?'], ['ask', 'Tell me about Payment Gateway'], ['ask', 'Who approved the proposal?'], ['ask', 'Who owns Checkout Service?'],
      ['ask', 'What did Marcus do? Who is Marcus?'], ['ask', 'What is stale?']).slice(1);
    assert.deepEqual(o.map(a => [a.intent, a.query && a.query.op]), [['conflicts', 'select'], ['impact', 'impact.report'], ['dependencies', 'traverse'], ['guardrails', 'select'],
      ['profile', 'select'], ['actors', 'select'], ['actors', 'select'], ['actors', 'select'], ['supersession', 'select']]);
    assert.deepEqual(o[0].query.args, { entity: 'Checkout Service', conflict_status: 'open' });
    assert.equal(o[0].items.length, 1); assert.deepEqual(o[0].items[0].status, 'open');
    assert.deepEqual(o[1].items.map(i => [i.entity, i.depth]), [['Payment Gateway', 1], ['Checkout Service', 2]]);
    assert.deepEqual(o[1].query.args, { entity: 'Ledger DB', predicates: 'depends_on,constrains,blocks', direction: 'affected', max_hops: 5 });
    assert.ok(o[3].items.every(i => i.effective_confidence <= i.base_confidence));
    assert.deepEqual(o[5].items.map(i => [i.name, i.role]), [['Priya', 'approver']]); assert.deepEqual(o[5].query.args, { actor_role: 'approver' });
    assert.deepEqual(o[6].items.map(i => [i.name, i.role]), [['Marcus', 'owner'], ['Team Beta', 'owner']]);
    assert.deepEqual(o[7].query.args, { actor: 'Marcus' }); assert.deepEqual(o[7].items.map(i => i.role), ['owner']);
    assert.deepEqual(o[8].query.args, { outdated: true });
    // The query reproduces the answer's records.
    const sel = run4(X, ['select', JSON.stringify(o[0].query.args)]).at(-1);
    assert.deepEqual(sel.facts.map(f => f.id).sort(), [o[0].items[0].a.id, o[0].items[0].b.id].sort());
    // An owns relation names an owner, until a later owner replaces it: in ask and in the select it hands over.
    const ow = B.run([ing('a', 'c1', 1, 'Team Alpha owns Billing API.'), ing('b', 'c2', 2, 'Team Beta owns Billing API. Marcus approved the Billing API budget.'),
      ['ask', 'Who owns Billing API?'], ['ask', 'What does Team Beta own? Who is Team Beta?'], ['select', '{"actor":"Team Alpha"}'], ['select', '{"actor_role":"owner"}'], ['select', '{"actor_role":"approver"}']]).slice(2);
    assert.deepEqual(ow[0].items.map(i => [i.name, i.role]), [['Team Beta', 'owner']]); assert.doesNotMatch(ow[0].answer, /Team Alpha/);
    assert.deepEqual(ow[0].query, { op: 'select', args: { entity: 'Billing API', actor_role: 'owner' } });
    assert.deepEqual([ow[1].query, ow[1].items.map(i => i.relation.source_ref)], [{ op: 'select', args: { actor: 'Team Beta', actor_role: 'owner' } }, ['b']]);
    assert.deepEqual([ow[2].facts.length, ow[2].edges.length], [0, 0]);
    assert.deepEqual(ow[3].edges.map(e => [`${e.subject} ${e.predicate} ${e.object}`, e.why]), [['Team Beta owns Billing API', ['actor Team Beta (owner)']]]);
    assert.deepEqual([ow[4].facts.map(f => f.why[0]), ow[4].edges.length], [['actor Marcus (approver)'], 0]);
  });

  T('records and filters must be well-formed JSON: a malformed one is refused whole; escapes decode, a surrogate pair to one character', () => {
    // \u escapes (two- and three-byte UTF-8), a surrogate pair (four bytes), lone surrogates (U+FFFD; a high one before a plain \u
    // stands alone), quotes, backslash, slash and the control escapes.
    const rec = JSON.stringify({ source: { ref: 'esc' }, claims: [{ claim: 'X', tags: ['Payment Gateway'], scope: {} }] })
      .replace('"X"', '"Caf\\u00e9 \\u65e5 \\ud83d\\ude00 \\ud83d \\ud83d\\u0041 \\"q\\" \\\\ \\/ \\t\\n\\r\\b\\f end"');
    const bad = ['{"claims":[{"claim":"A "q" end"}]}', '{"claims":[{"claim":"ok"', '{"claims":[{"claim":"x\\u00"}]}', '{"claims":[]} trailing', '{"claims":[1,]}',
      '{"claims" []}', '{"claims":[{"claim":"a\\qb"}]}', '[]', 'nope', ''];
    const filters = ['{"entity":', '{"entity" "x"}', '{"entity":"A"} x', '{"entity":"A",}', '{"kind":["claim" "decision"]}', '{"min_confidence":.}'];
    const o = B.run([...bad.map(r => ['add', 'c0', 1, r]), ['stats'], ['add', 'c1', 1, rec], ['select', ' {"entity":"Payment Gateway"} '], ...filters.map(f => ['select', f]),
      ['semdiff', rec, '{"claims":['], ['semdiff', rec, rec + ',']]);
    assert.deepEqual(o.slice(0, bad.length), bad.map(() => ({ error: 'bad record' })));
    assert.equal(o[bad.length].facts, 0);  // nothing of a refused record is kept
    const sel = o[bad.length + 2];
    assert.deepEqual(sel.facts.map(f => f.text), ['Café 日 😀 � �A "q" \\ / \t\n\r\b\f end']);
    assert.deepEqual(o.slice(bad.length + 3, bad.length + 3 + filters.length), filters.map(() => ({ error: 'bad filter' })));
    assert.deepEqual(o.slice(-2), [{ error: 'bad record' }, { error: 'bad record' }]);
  });

  T('time windows end the day after their last day; an observation is dated by the end of its window, no later than its source', () => {
    const at = String(Date.parse('2025-02-01T00:00:00Z') / 1000);
    const S = ['Uptime of Svc One was 99% in H1 2024.', 'Uptime of Svc Two was 98% in H2 2024.', 'Uptime of Svc Three was 97% in December 2024.',
      'Uptime of Svc Four was 96% in November 2024.', 'Uptime of Svc Five was 95% on 2024-12-31.', 'Uptime of Svc Six was 94% in 2023.',
      'Uptime of Svc Seven was 93% in Q4 2024.', 'Uptime of Svc Eight was 92% from January 2024 to March 2024.', 'Uptime of Svc Nine was 91% since March 2024.',
      'Uptime of Svc Ten was 90% in Q1 2025.'];
    const o = B.run([...S.map((x, i) => ing('w' + i, 'c' + i, at, 'Date: 2025-02-01\n' + x)),
      ...['2024-07-01', '2024-12-31', '2025-01-01'].map(d => ['select', JSON.stringify({ expired: true, date: d })]), ['supersessions', '0', '2025-03-03']]).slice(S.length);
    const expired = r => r.facts.map(f => `${f.text.match(/\d+%/)[0]} ${f.why[0]}`);
    assert.deepEqual(expired(o[0]), ['99% window 2024-H1 ended 2024-07-01', '94% window 2023 ended 2024-01-01', '92% window 2024-01..2024-03 ended 2024-04-01']);
    assert.deepEqual(expired(o[1]), ['99% window 2024-H1 ended 2024-07-01', '96% window 2024-11 ended 2024-12-01', '94% window 2023 ended 2024-01-01',
      '92% window 2024-01..2024-03 ended 2024-04-01']);
    assert.deepEqual(expired(o[2]).map(x => x.split(' ')[0]), ['99%', '98%', '97%', '96%', '95%', '94%', '93%', '92%']);  // "since" has no end; Q1 2025 is not over
    assert.ok(expired(o[2]).includes('98% window 2024-H2 ended 2025-01-01') && expired(o[2]).includes('95% window 2024-12-31 ended 2025-01-01'));
    // Ages on 2025-03-03: H2 2024, December 2024 and the day 2024-12-31 all date from 2024-12-31 (62 days), H1 2024 from 2024-06-30 (246);
    // an open window and one not over yet date from their source (2025-02-01: 30).
    const age = Object.fromEntries(o[3].soft.filter(x => x.kind === 'aging').map(x => [x.entities[0], x.age_days]));
    assert.deepEqual([age['Svc Two'], age['Svc Three'], age['Svc Five'], age['Svc One'], age['Svc Nine'], age['Svc Ten']], [62, 62, 62, 246, 30, 30]);
  });

  T('semdiff: a relation that becomes denied or retracted is modified (its polarity), not removed and added', () => {
    const v1 = B.analyze('Archive Job depends on Payment Gateway. Ledger DB blocks Archive Job.', 'a');
    const v2 = B.analyze('Archive Job does not depend on Payment Gateway. Ledger DB no longer blocks Archive Job.', 'a');
    const [d] = B.run([['semdiff', JSON.stringify(v1), JSON.stringify(v2)]]);
    assert.deepEqual([d.added_relations.length, d.removed_relations.length], [0, 0]);
    assert.deepEqual(d.modified_relations.map(m => [`${m.after.subject} ${m.after.predicate} ${m.after.object}`, m.after.negation, m.changes]),
      [['Archive Job depends_on Payment Gateway', 'not', [{ field: 'polarity', from: 'positive', to: 'negative' }]],
        ['Ledger DB blocks Archive Job', 'no_longer', [{ field: 'polarity', from: 'positive', to: 'negative' }]]]);
  });

  T('over the golden sources: reachable_from selects statements about what a change reaches; explain names the update that overrides; old observations age in ask; history of an entity', () => {
    const G = GOLDEN_SOURCES;
    const id450 = B.run([...G, ['select', '{"text":"450 ms"}']]).at(-1).facts[0].id;
    const o = B.run([...G, ['select', JSON.stringify({ reachable_from: { entity: 'Retention Policy', direction: 'affected' }, kind: 'claim', text: 'latency' })],
      ['explain', id450], ['ask', 'What changed about Checkout Service?'],
      ing('old', 'c10', String(Date.parse('2025-06-06T00:00:00Z') / 1000), 'Date: 2025-06-06\nUptime of Batch Job was 90% in 2023.'), ['ask', 'What is stale?']]).slice(G.length);
    // A change to the policy reaches Ledger DB, Payment Gateway and Checkout Service: Checkout Service's latency statements.
    assert.deepEqual(o[0].facts.map(f => [f.text, f.why.at(-1)]), [['Latency of Checkout Svc is 450 ms.', 'about Checkout Service, reachable from Retention Policy'],
      ['Latency of Checkout Service is now 250 ms.', 'about Checkout Service, reachable from Retention Policy']]);
    assert.equal(o[1].proof.steps[0].steps.at(-1).rule, 'supersession.update');
    assert.match(o[1].proof.steps[0].steps.at(-1).claim, /^Overridden by "Latency of Checkout Service is now 250 ms\." @c5/);
    // Every source that says something about Checkout Service; only demo/arch has two versions.
    assert.deepEqual(o[2].query, { op: 'history', args: { sources: ['demo/arch', 'demo/cache', 'demo/ops', 'demo/org', 'demo/plan', 'demo/review'] } });
    assert.deepEqual(o[2].items.map(i => [i.source_ref, i.commit, i.modified]), [['demo/arch', 'c5', 2]]);
    assert.match(o[2].answer, /demo\/ops has a single version\./);
    // "in 2023" dates from 2023-12-31; the newest dated statement is demo/slo's (2025-06-05): 522 days, past the 365-day threshold.
    assert.deepEqual(o[4].proof.steps.filter(s => s.rule === 'aging').map(s => s.claim), ['"Uptime of Batch Job was 90% in 2023." is 522 days old']);
    assert.match(o[4].answer, /Aging: "Uptime of Batch Job was 90% in 2023\." \[old\] is 522 days old\./);
  });

  T('rule bounds: "over" is a strict lower bound, so the bound itself breaks it', () => {
    const [r] = B.run([ing('r', 'c1', 1, 'Uptime of Ledger DB must be over 99%. Uptime of Ledger DB was 99% in May. Uptime of Ledger DB was 99.5% in June.'), ['rule_violations']]).slice(1);
    assert.deepEqual(r.violations.map(v => [v.certainty, v.statement.text, v.allowed.comparator, v.allowed.base_value]), [['definite', 'Uptime of Ledger DB was 99% in May.', '>', 99]]);
  });

  T('unknown op and empty store are safe', () => {
    const o = B.run([['bogus'], ['stats'], ['conflicts'], ['impact', 'Nobody Here', '3'], ['ask', 'what is stale?'], ['history', 'nope']]);
    assert.equal(o[0].error, 'unknown op'); assert.equal(o[1].facts, 0); assert.deepEqual(o[2], []); assert.deepEqual(o[3], []); assert.match(o[4].answer, /Nothing/); assert.deepEqual(o[5], []);
  });
}

// The wasm wrapper rebuilds traverse/impact results from a compact form (each hop once, each node's parent); native prints
// the plain JSON. On a graph with branches, diamonds, cycles, both directions and a fork they must be identical.
if (backends.wasm && backends.native) t('traverse/impact rebuilt from the compact form equal the plain JSON', () => {
  const g = 'Edge Proxy depends on Auth API. Edge Proxy depends on Cart API. Auth API depends on User DB. Cart API depends on User DB. ' +
    'User DB depends on Disk Pool. Disk Pool depends on Edge Proxy. Cart API uses Price Cache. Batch Job blocks User DB. Audit Log governs Cart API.';
  const steps = [ing('g', 'c1', 1, g), ing('h', 'c2', 2, 'Price Cache depends on User DB. Report Job depends on Cart API.'),
    ...['User DB', 'Disk Pool', 'Edge Proxy', 'Price Cache', 'Nobody'].map(e => ['impact', e, '5']), ['impact', 'User DB', '1'],
    ['traverse', 'Edge Proxy', 'depends_on', 'out', '6'], ['traverse', 'User DB', '', 'both', '4'], ['traverse', 'Cart API', 'uses,depends_on', 'in', '3'],
    ['fork'], ['fork.ingest', 'f', 'x', 3, 'Search API depends on Disk Pool.'], ['fork.impact', 'Disk Pool', '5'], ['impact', 'Disk Pool', '5']];
  const w = backends.wasm.run(steps), nat = backends.native.run(steps);
  assert.deepEqual(w, nat);
  assert.ok(w[2].length > 3 && w[2].some(r => r.depth >= 3));
});

// The native CLI prints the compact form too: rebuilt the way the wasm wrapper does it, it is the plain JSON.
if (backends.native) t('native: traverse.compact and impact.compact rebuild to the plain traverse and impact', () => {
  const g = 'Edge Proxy depends on Auth API. Edge Proxy depends on Cart API. Auth API depends on User DB. Cart API depends on User DB. User DB depends on Edge Proxy.';
  const q = [['impact', 'User DB', '5'], ['traverse', 'Edge Proxy', 'depends_on', 'out', '4'], ['impact', 'Nobody', '3']];
  const o = backends.native.run([ing('g', 'c1', 1, g), ...q, ...q.map(([op, ...a]) => [op + '.compact', ...a])]).slice(1);
  const expand = ({ hops, nodes }) => { const via = []; return nodes.map(([entity, depth, parent, hop, strength], i) => {
    via[i] = parent < 0 ? [hops[hop]] : [...via[parent], hops[hop]]; return { entity, depth, strength, path: via[i] }; }); };
  q.forEach((_, i) => assert.deepEqual(expand(o[q.length + i]), o[i]));
  assert.ok(o[0].length >= 3 && o[q.length].hops.length < o[0].reduce((n, r) => n + r.path.length, 0));  // each hop once
});

console.log(n, 'tests passed');
