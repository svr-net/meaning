// Performance benchmark of the page's workload on a deterministic synthetic corpus (not part of `make test`).
// Run: node tests/perf.mjs [docs=400]   (needs meaning-core.wasm; also times the native reasoner if build/meaning exists)
// Prints per-phase timings, plus a digest of every result so optimizations can be checked to change nothing.
import { existsSync, writeFileSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { loadMeaning } from '../meaning.js';

const N = +(process.argv[2] || 400);
if (!existsSync('meaning-core.wasm')) { console.log('perf: meaning-core.wasm missing (run ./build.sh)'); process.exit(1); }

// ---- corpus: services that depend on, use, block and supersede each other, with numbers and polarity that disagree ----
let seed = 42;
const rnd = () => { seed = (seed + 0x6d2b79f5) | 0; let t = Math.imul(seed ^ (seed >>> 15), 1 | seed); t ^= t + Math.imul(t ^ (t >>> 7), 61 | t); return ((t ^ (t >>> 14)) >>> 0) / 4294967296; };
const pick = a => a[Math.floor(rnd() * a.length)];
const A = ['Payment', 'Ledger', 'Checkout', 'Search', 'Billing', 'Auth', 'Report', 'Archive', 'Inventory', 'Pricing', 'Shipping', 'Notify', 'Audit', 'Catalog', 'Session', 'Media', 'Routing', 'Fraud', 'Loyalty', 'Tax'];
const B = ['Service', 'Gateway', 'DB', 'Cache', 'Queue', 'Worker', 'API', 'Index', 'Job', 'Store', 'Cluster', 'Proxy', 'Engine', 'Bus', 'Hub'];
const ENT = A.flatMap(a => B.map(b => `${a} ${b}`));  // 300 entities
const sentence = () => {
  const x = pick(ENT), y = pick(ENT), n = 10 * (1 + Math.floor(rnd() * 50)), r = rnd();
  if (r < 0.22) return `${x} depends on ${y}.`;
  if (r < 0.32) return `${x} uses ${y}.`;
  if (r < 0.35) return `${x} supersedes ${y}.`;
  if (r < 0.40) return `${x} blocks ${y}.`;
  if (r < 0.55) return `Latency of ${x} is ${n} ms.`;
  if (r < 0.65) return rnd() < 0.5 ? `${x} is cached.` : `${x} is not cached.`;
  if (r < 0.72) return `However, ${x} is estimated to handle ${n} requests.`;
  if (r < 0.80) return `We decided to use ${x} because it is reliable.`;
  if (r < 0.83) return `${x} is deprecated.`;
  if (r < 0.90) return `${x} may fail under load unless ${y} is ready.`;
  return `The ${x} team reviewed ${y} in ${pick(['May', 'June', 'March'])} with ${n} engineers.`;
};
const doc = i => `Date: 2025-${String(1 + (i % 12)).padStart(2, '0')}-${String(1 + (i % 28)).padStart(2, '0')}\n` +
  Array.from({ length: 12 + Math.floor(rnd() * 10) }, sentence).join(' ') + '\n';
const docs = Array.from({ length: N }, (_, i) => [`doc/${i}`, doc(i)]);
const revised = docs.filter((_, i) => i % 5 === 0).map(([r, t]) => [r, t + sentence() + '\n']);

// ---- run ----
const m = await loadMeaning({ module: new URL('../meaning-core.mjs', import.meta.url).href });
const digest = createHash('sha256'), rows = [];
const dump = process.env.PERF_DUMP ? [] : null;  // PERF_DUMP=file writes every result, one per line, to diff two builds
// Commit ids and times depend on the clock, so results name commits by creation order (#n) and drop times: the digest
// then compares across runs and builds.
const ids = new Map(), short = new Map();
const created = c => { if (/^[0-9a-f]{40}$/.test(c)) { short.set(c.slice(0, 8), ids.size); ids.set(c, ids.size); } return c; };
const stable = j => j.replace(/\b[0-9a-f]{40}\b/g, c => ids.has(c) ? '#' + ids.get(c) : c)
  .replace(/@([0-9a-f]{8})\b/g, (m, c) => short.has(c) ? '@#' + short.get(c) : m).replace(/"time":\d+/g, '"time":0');
const keep = v => { const j = stable(JSON.stringify(v)); digest.update(j); dump?.push(j); return v; };
const time = async (name, f) => { const t = performance.now(); const v = await f(); rows.push([name, performance.now() - t]); return v; };

await time('analyze every doc', () => docs.forEach(([r, t]) => keep(m.analyze(t, r))));
const store = await m.openStore();
await time('store: put every doc', async () => { for (const [r, t] of docs) created(await store.put(r, t)); });
await time('store: put revisions (1 in 5)', async () => { for (const [r, t] of revised) created(await store.put(r, t)); });
await time('store: re-put originals (1 in 5 changed back)', async () => { for (const [r, t] of docs.slice(1, 60)) keep(created(await store.put(r, t))); });
// The page's store table: every record, plus each source's versions.
await time('page: store table (list + versions)', async () => {
  const recs = []; for await (const rec of store.list()) recs.push(rec);
  const out = []; for (const rec of recs) { const v = []; for await (const x of store.log(rec.source.ref)) v.push(x); out.push([rec.source.ref, v.length]); }
  keep(out.sort());
});
await time('reasonLoad (store -> reasoner)', async () => keep(await m.reasonLoad(store)));
const ents = m.reason('stats').entities;
await time('reason: supersessions + conflicts', () => { keep(m.reason('supersessions')); keep(m.reason('conflicts')); });
await time(`reason: impact of every entity (${ents.length})`, () => ents.forEach(e => keep(m.reason('impact', e, 5))));
// Asked entity by entity (the digest depends on the order); each question's total time gets its own row.
const QS = ['What depends on', 'Can I trust', 'What changed in', 'Any conflicts about'], qms = QS.map(() => 0);
await time('reason: ask (4 questions x 25 entities)', () => ents.slice(0, 25).forEach(e => QS.forEach((q, i) => {
  const t = performance.now(); keep(m.reason('ask', `${q} ${e}?`)); qms[i] += performance.now() - t;
})));
QS.forEach((q, i) => rows.push([`  ask "${q} ...?" x 25`, qms[i]]));
// The page's other reasoning panels: guardrails (qualify every statement), impact reports, audit, evolution, query and explain.
const facts = m.reason('query', '', '', '', '', '', '', '').facts;
await time(`reason: qualify every statement (${facts.length})`, () => facts.forEach(f => keep(m.reason('qualify', f.id))));
await time(`reason: impact.report of every entity (${ents.length})`, () => ents.forEach(e => keep(m.reason('impact.report', e, 5))));
await time('reason: audit', () => keep(m.reason('audit')));
const commits = m.reason('commits');
await time('reason: commits + diff (last two, all)', () => { keep(commits); keep(m.reason('diff', commits.at(-2).commit, commits.at(-1).commit)); keep(m.reason('diff', '', 'now')); });
const SEL = [{}, { has_conflict: true }, { kind: 'claim', min_effective_confidence: 0.6 }, { qualified: true }, { superseded: true }, { text: 'latency', limit: 50 },
  { as_of: commits[Math.floor(commits.length / 2)].commit }, { entity: ents[0] }, { reachable_from: { entity: ents[0], max_hops: 3 } }];
await time(`reason: select (${SEL.length} filters)`, () => SEL.forEach(f => keep(m.reason('select', JSON.stringify(f)))));
await time('reason: explain 100 statements', () => facts.slice(0, 100).forEach(f => keep(m.reason('explain', f.id))));
// The page's rule-violation, conflict-lifecycle and what-if panels, and each audit category's query.
await time('reason: rule_violations + conflicts.history', () => { keep(m.reason('rule_violations')); keep(m.reason('conflicts.history')); });
await time('reason: impact.invalidate of 25 entities', () => ents.slice(0, 25).forEach(e => keep(m.reason('impact.invalidate', e))));
const AQ = Object.values(m.reason('audit').queries).filter(Boolean);
await time(`reason: audit queries (${AQ.length} selects)`, () => AQ.forEach(f => keep(m.reason('select', JSON.stringify(f)))));
if (store.reanalyze) await time('store: reanalyze (nothing to do)', async () => keep(created(await store.reanalyze())));
m.reason('reset');
await time('reason: ingest_batch every doc', () => keep(m.reason('ingest_batch', docs.map(([r, t], i) => [r, 'c' + i, i, t].join('\t')).join('\x1e'))));
await store.close();

if (existsSync('build/meaning')) {
  // Native: the same reasoning in one process; per-op times come from the reasoner's own counters.
  const esc = s => String(s).replace(/\\/g, '\\\\').replace(/\n/g, '\\n');
  const nfacts = JSON.parse(spawnSync('build/meaning', ['--reason'], { input: ['ingest_batch', docs.map(([r, t], i) => [r, 'c' + i, i, t].join('\t')).join('\x1e')].map(esc).join('\t') +
    '\nquery\t\t\t\t\t\t\t\n', maxBuffer: 1 << 30 }).stdout.toString().trim().split('\n').at(-1)).facts;
  const script = [['ingest_batch', docs.map(([r, t], i) => [r, 'c' + i, i, t].join('\t')).join('\x1e')], ['conflicts'],
    ...ents.map(e => ['impact', e, '5']), ...ents.map(e => ['impact.report', e, '5']), ...nfacts.map(f => ['qualify', f.id]), ['audit'], ['perf']].map(s => s.map(esc).join('\t')).join('\n') + '\n';
  // The output can be larger than a string may be: hash it line by line from the buffer.
  const t = performance.now(), res = spawnSync('build/meaning', ['--reason'], { input: script, maxBuffer: 2 ** 32 }), buf = res.stdout;
  if (res.error || res.status) throw new Error(`native reasoner: ${res.error || res.status} ${res.stderr}`);
  const total = performance.now() - t, out = [];
  for (let i = 0, j; i < buf.length; i = j + 1) { j = buf.indexOf(10, i); if (j < 0) j = buf.length; if (j > i) out.push(buf.subarray(i, j)); }
  const perf = JSON.parse(out.at(-1).toString());
  if (!perf.ops) throw new Error(`native: ${out.length} lines, last: ${out.at(-1).toString().slice(0, 300)}`);
  for (const o of perf.ops) rows.push([`native: ${o.op} (${o.calls} calls)`, o.ms]);
  rows.push([`native: whole script (${perf.workers} worker threads)`, total]);
  for (const line of out.slice(0, -1)) { digest.update(line); dump?.push(line.toString()); }
  rows.push([`native: output`, out.reduce((n, l) => n + l.length, 0) / 1048576]);
}
const w = Math.max(...rows.map(r => r[0].length));
console.log(`perf: ${N} docs, ${docs.reduce((s, d) => s + d[1].length, 0)} bytes`);
for (const [name, ms] of rows) console.log(`  ${name.padEnd(w)}  ${ms.toFixed(1).padStart(9)} ${name === 'native: output' ? 'MB' : 'ms'}`);
console.log('  results digest:', digest.digest('hex').slice(0, 16));
if (dump) writeFileSync(process.env.PERF_DUMP, dump.join('\n') + '\n');
