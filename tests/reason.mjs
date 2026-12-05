// Run: node tests/reason.mjs   (reasoning is C++: runs against meaning-core.wasm if present and the native CLI build/meaning if present)
import assert from 'node:assert/strict';
import { existsSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
import { loadMeaning } from '../meaning.js';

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

  T('guardrails: caveats and constraints discount confidence', () => {
    const [, cv, , q] = B.run([ing('ops', 'c1', 1, OPS), ['caveats', 'Ledger DB'], ['query', 'Ledger DB', 'claim', '', '', '', '', ''], ['qualify', 'x']]);
    assert.equal(cv.caveats.length, 1); assert.equal(cv.constraints[0].predicate, 'blocks'); assert.equal(q, null);
    const claim = B.run([ing('ops', 'c1', 1, OPS), ['query', 'Ledger DB', 'claim', '', '', '', '', '']])[1].facts[0];
    const r = B.run([ing('ops', 'c1', 1, OPS), ['qualify', claim.id]])[1];
    assert.ok(r.qualified && r.confidence < claim.confidence); assert.deepEqual(r.reasons.map(x => x.type).sort(), ['caveat', 'constraint']);
    assert.equal(r.reasons[0].evidence.source_ref, 'ops');
  });

  T('conflicts: value and polarity within a window; none across windows or sources', () => {
    const a = doc('2025-01-10', 'Latency of Checkout Service is 200 ms.', 'Checkout Service is cached.'), b = doc('2025-06-10', 'Latency of Checkout Service is 450 ms.', 'Checkout Service is not cached.');
    const c = doc('2024-06-10', 'Latency of Checkout Service is 450 ms.');
    const o = B.run([ing('a', 'c1', 1, a), ing('b', 'c2', 2, b), ['conflicts'], ['reset'], ing('a', 'c1', 1, a), ing('c', 'c3', 3, c), ['conflicts'], ['reset'], ing('a', 'c1', 1, a), ing('a', 'c2', 2, a), ['conflicts']]);
    assert.deepEqual(o[2].map(x => x.reason).sort(), ['polarity', 'value']);
    assert.equal(o[2][0].a.source_ref !== o[2][0].b.source_ref, true); assert.ok(o[2][0].a.provenance.line >= 1);
    assert.equal(o[6].length, 0); assert.equal(o[10].length, 0);
  });

  T('multi-hop traversal and impact with evidence chain', () => {
    const o = B.run([ing('d1', 'c1', 1, 'Alpha Service depends on Beta Service.'), ing('d2', 'c2', 2, 'Beta Service depends on Gamma Service.'),
      ['traverse', 'Alpha Service', 'depends_on', 'out', '3'], ['traverse', 'Alpha Service', 'depends_on', 'out', '1'], ['impact', 'Gamma Service', '5'], ['traverse', 'Alpha Service', 'uses', 'out', '3']]);
    assert.deepEqual(o[2].map(x => x.entity), ['Beta Service', 'Gamma Service']); assert.deepEqual(o[2][1].path.map(h => h.evidence.source_ref), ['d1', 'd2']);
    assert.equal(o[3].length, 1); assert.deepEqual(o[4].map(x => x.entity), ['Beta Service', 'Alpha Service']); assert.equal(o[4][1].path[1].evidence.commit, 'c1');
    assert.equal(o[5].length, 0);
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
    assert.equal(conf.intent, 'conflicts'); assert.match(conf.answer, /Conflict \(value\)/); assert.equal(conf.evidence.length, 2);
    assert.equal(trust.intent, 'guardrails'); assert.match(trust.answer, /skewed/); assert.match(trust.answer, /->/);
    assert.equal(stale.intent, 'supersession'); assert.match(stale.answer, /Legacy Billing is stale/);
    assert.equal(prof.intent, 'profile'); assert.equal(prof.entity, 'Checkout Service'); assert.ok(prof.evidence.every(e => e.commit && e.provenance.line >= 1));
    assert.equal(none.intent, 'unknown'); assert.match(none.answer, /Known entities/);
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

console.log(n, 'tests passed');
