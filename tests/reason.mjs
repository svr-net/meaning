// Run: node tests/reason.mjs   (pure JS, no wasm needed)
import assert from 'node:assert/strict';
import { createReasoner } from '../reason.js';

const P = ref => ({ source_ref: ref, line: 1, offset: 0, length: 1 });
const rec = (ref, applies, { claims = [], caveats = [], decisions = [], rels = [] }) => ({
  source: { ref, applies },
  claims: claims.map(([id, claim, tags, status = 'active']) => ({ id, claim, tags, status, confidence: 0.8, provenance: P(ref) })),
  caveats: caveats.map(([id, claim, tags]) => ({ id, claim, tags, status: 'active', confidence: 0.6, provenance: P(ref) })),
  decisions: decisions.map(([id, claim, tags]) => ({ id, claim, tags, status: 'active', confidence: 0.8, provenance: P(ref) })),
  relationships: rels.map(([id, subject, predicate, object]) => ({ id, subject, predicate, object, provenance: P(ref) })),
});
let n = 0;
const t = (name, fn) => { fn(); n++; console.log('ok', name); };
const aliases = { 'Checkout Service': ['checkout-svc', 'payment-checkout'] };

t('entity resolution merges aliases across sources', () => {
  const r = createReasoner({ aliases });
  r.add(rec('a', '2025-01-01', { claims: [['c1', 'Checkout Service handles 100 rps.', ['Checkout Service']]] }));
  r.add(rec('b', '2025-01-01', { claims: [['c2', 'It is owned by Pay.', ['checkout-svc']]] }));
  const e = r.entity('payment-checkout');
  assert.equal(e.entity, 'Checkout Service'); assert.deepEqual(e.sources.sort(), ['a', 'b']); assert.equal(e.claims.length, 2);
});

t('diff and history show state evolution', () => {
  const v1 = rec('log', '2025-01-01', { claims: [['c1', 'Load is 10 rps.', ['Api']]] });
  const v2 = rec('log', '2025-01-05', { claims: [['c1', 'Load is 10 rps.', ['Api']], ['c2', 'Load is assumed stable.', ['Api']]] });
  const d = createReasoner().diff(v1, v2);
  assert.deepEqual(d.added.map(x => x.id), ['c2']); assert.equal(d.removed.length, 0);
  const r = createReasoner(); r.add(v1, { commit: 'aaa' }); r.add(v2, { commit: 'bbb' });
  assert.equal(r.introducedIn('log', 'c2').commit, 'bbb'); assert.equal(r.history('log')[1].changes.added.length, 1);
  assert.equal(r.query({ entity: 'Api' }).facts.length, 2); // only current version
  assert.equal(r.query({ entity: 'Api', history: true }).facts.length, 3);
});

t('supersession marks stale entities', () => {
  const r = createReasoner();
  r.add(rec('x', null, { rels: [['r1', 'Policy X', 'supersedes', 'Policy Y']] }));
  const s = r.supersessions();
  assert.deepEqual(s.stale, ['Policy Y']); assert.equal(s.supersedes[0].evidence.id, 'r1');
});

t('caveats discount confidence with evidence', () => {
  const r = createReasoner();
  r.add(rec('m', null, { claims: [['c1', 'Conversion is up.', ['Metric']]], caveats: [['k1', 'Baseline data is skewed.', ['Metric']]] }));
  const q = r.qualify('c1');
  assert.ok(q.qualified && q.confidence < 0.8); assert.equal(q.reasons[0].evidence.id, 'k1');
});

t('conflict detection on value and polarity', () => {
  const r = createReasoner();
  r.add(rec('a', '2025-02-01', { claims: [['c1', 'Latency is 200 ms.', ['Api']], ['c3', 'Cache is enabled.', ['Api']]] }));
  r.add(rec('b', '2025-06-01', { claims: [['c2', 'Latency is 450 ms.', ['Api']], ['c4', 'Cache is not enabled.', ['Api']]] }));
  assert.deepEqual(r.conflicts().map(c => c.reason).sort(), ['polarity', 'value']);
  const r2 = createReasoner();
  r2.add(rec('a', '2024-02-01', { claims: [['c1', 'Latency is 200 ms.', ['Api']]] }));
  r2.add(rec('b', '2025-02-01', { claims: [['c2', 'Latency is 450 ms.', ['Api']]] }));
  assert.equal(r2.conflicts().length, 0); // non-overlapping windows
});

t('multi-hop traversal and impact with evidence chain', () => {
  const r = createReasoner();
  r.add(rec('d1', null, { rels: [['r1', 'A', 'depends_on', 'B']] }));
  r.add(rec('d2', null, { rels: [['r2', 'B', 'depends_on', 'C']] }));
  const out = r.traverse('A', { predicates: ['depends_on'] });
  assert.deepEqual(out.map(x => x.entity), ['B', 'C']); assert.deepEqual(out[1].path.map(h => h.evidence.source_ref), ['d1', 'd2']);
  assert.deepEqual(r.impact('C').map(x => x.entity), ['B', 'A']);
});

t('what-if fork merges only without violations', () => {
  const r = createReasoner();
  r.add(rec('a', '2025-01-01', { claims: [['c1', 'Latency is 200 ms.', ['Api']]], rels: [['r0', 'Old', 'supersedes', 'Legacy']] }));
  const bad = r.fork(); bad.add(rec('h', '2025-01-01', { claims: [['c2', 'Latency is 900 ms.', ['Api']]] }));
  assert.equal(r.merge(bad).merged, false); assert.equal(r.query({ entity: 'Api' }).facts.length, 1);
  const dep = r.fork(); dep.add(rec('h2', null, { rels: [['r9', 'New', 'depends_on', 'Legacy']] }));
  assert.equal(r.violations(dep)[0].type, 'depends_on_stale');
  const ok = r.fork(); ok.add(rec('h3', null, { claims: [['c5', 'Region is eu.', ['Api']]] }));
  assert.equal(r.merge(ok).merged, true); assert.equal(r.query({ entity: 'Api' }).facts.length, 2);
});

console.log(n, 'tests passed');
