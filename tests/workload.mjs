// Run: node tests/workload.mjs [docs] [build/meaning]
// Deterministic engineering-notes workload through the native CLI: ingests synthetic sources (dependency chains, caveats,
// rules, figures, conflicting values) with ingest_batch, then times the heavy ops. Prints per-op ms from the reasoner's perf op.
import { spawnSync } from 'node:child_process';
const n = +(process.argv[2] || 400), bin = process.argv[3] || 'build/meaning';
const S = i => `Svc${i} Service`;
const docs = [];
for (let i = 0; i < n; i++) {
  const day = String(1 + (i % 28)).padStart(2, '0'), mon = String(1 + (i % 12)).padStart(2, '0');
  const L = [`Date: 2024-${mon}-${day}`,
    `${S(i)} depends on ${S((i * 7 + 1) % n)}.`, `${S(i)} depends on ${S((i * 13 + 5) % n)}.`, `${S(i)} uses Store${i % 50} DB.`,
    `Latency of ${S(i)} is ${100 + (i * 37) % 400} ms.`, `Error rate of ${S(i % 60)} is ${(i % 9) + 1}%.`,
    `Latency of ${S(i)} must not exceed 300 ms.`];
  if (i % 3 === 0) L.push(`However, the Store${i % 50} DB figures are estimated.`);
  if (i % 5 === 0) L.push(`${S(i)} should not be cached.`); else L.push(`${S(i)} is cached.`);
  if (i % 11 === 0) L.push(`Queue${i % 7} Queue blocks ${S(i)}.`);
  docs.push([`doc${i}`, `c${i}`, String(1700000000 + i * 3600), L.join('\n') + '\n']);
}
const esc = s => String(s).replace(/\\/g, '\\\\').replace(/\n/g, '\\n');
const batch = docs.map(d => d.map(esc).join('\\t')).join('\x1e');
const steps = [['reset'], ['ingest_batch', batch], ['audit'], ['conflicts'], ['rule_violations'], ['select', '{"qualified":true}'],
  ['impact', S(0), '5'], ['impact.report', S(0), '5'], ['supersessions'], ['ask', `What does a change to ${S(1)} affect?`], ['perf']];
const t0 = Date.now();
const r = spawnSync(bin, ['--reason'], { input: steps.map(s => s.join('\t')).join('\n') + '\n', maxBuffer: 1 << 30 });
const out = r.stdout.toString().trim().split('\n');
const perf = JSON.parse(out[out.length - 1]);
console.log(`docs ${n} workers ${perf.workers} wall ${Date.now() - t0} ms`);
for (const o of perf.ops) console.log(`${o.op.padEnd(22)} ${String(o.calls).padStart(4)} ${o.ms.toFixed(1).padStart(9)} ms  msgs ${o.messages}`);
const audit = JSON.parse(out[2]);
console.log('audit summary', JSON.stringify(audit.summary));
