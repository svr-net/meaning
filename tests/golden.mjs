// Golden set: hand-checked answers over the demo sources (golden.js), checked against the wasm and the native reasoner.
// Run: node tests/golden.mjs   (needs meaning-core.wasm or build/meaning; with both, their answers must also be identical)
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
import { loadMeaning } from '../meaning.js';
import { SOURCES, INGEST, CASES, MATCHES, judge, runGolden, summarize, statementId } from '../golden.js';

let n = 0;
const t = (name, fn) => { fn(); n++; console.log('ok', name); };
const canon = v => JSON.stringify(v, (k, x) => x && typeof x === 'object' && !Array.isArray(x) ? Object.fromEntries(Object.entries(x).sort(([a], [b]) => a < b ? -1 : 1)) : x);
const report = results => results.filter(r => !r.ok).map(r => `${r.id} (${r.q}): ` + r.checks.filter(c => !c.ok)
  .map(c => `${c.what} ${MATCHES[c.kind]} ${JSON.stringify(c.want)}, got ${JSON.stringify(c.got)}`).join('; ')).join('\n');

// ---- the set itself ----
t('every case has an id, a group, a question, what its golden answer rests on, an op and checks with one known match each', () => {
  assert.equal(new Set(CASES.map(c => c.id)).size, CASES.length, 'duplicate case id');
  for (const c of CASES) {
    assert.ok(c.id && c.group && c.q && c.why && Array.isArray(c.run) && c.run.length, c.id);
    assert.ok(c.checks.length > 0, c.id);
    for (const ch of c.checks) {
      const kinds = Object.keys(MATCHES).filter(k => k in ch);
      assert.equal(kinds.length, 1, `${c.id}: ${ch.what} has ${kinds.length} match kinds`);
      assert.ok(ch.what && typeof ch.get === 'function', c.id);
      if (['has', 'none', 'same'].includes(kinds[0])) assert.ok(Array.isArray(ch[kinds[0]]), `${c.id}: ${ch.what} needs a list`);
    }
  }
  // Every group of the panel is represented, and every reasoning op the page offers is asked at least once.
  const ops = new Set(CASES.map(c => c.run[0]));
  for (const op of ['analyze', 'ask', 'select', 'audit', 'conflicts', 'conflicts.history', 'supersessions', 'rule_violations', 'impact.report', 'impact.invalidate', 'diff', 'commits'])
    assert.ok(ops.has(op), 'no case runs ' + op);
});

t('the demo sources: each dated, committed in order, demo/arch twice; statement ids are the reasoner\'s hash of ref and text', () => {
  assert.equal(INGEST.length, SOURCES.length);
  assert.deepEqual(INGEST.map(s => s[2]), SOURCES.map((_, i) => `c${i + 1}`));
  assert.equal(SOURCES.filter(([ref]) => ref === 'demo/arch').length, 2);
  for (const [, , , time, text] of INGEST) assert.ok(/^Date: \d{4}-\d\d-\d\d\n/.test(text) && +time > 0);
  assert.equal(statementId('demo/arch', 'Latency of Checkout Service is now 250 ms.'), statementId('demo/arch', 'Latency of Checkout Service is now 250 ms.'));
  assert.match(statementId('a', 'b'), /^[0-9a-f]{16}$/);
});

// ---- the checker ----
t('checker: each match kind passes the right answer and fails a wrong one, saying what is missing or extra', () => {
  const c = (check, answer) => judge({ id: 'k', group: 'g', q: 'q', run: ['x'], why: 'w', checks: [{ what: 'v', get: a => a.v, ...check }] }, { v: answer });
  assert.ok(c({ same: ['a', 'b'] }, ['b', 'a']).ok);
  const s = c({ same: ['a', 'b'] }, ['a', 'c']);
  assert.equal(s.ok, false); assert.deepEqual([s.checks[0].missing, s.checks[0].extra], [['b'], ['c']]);
  assert.equal(c({ same: ['a', 'a'] }, ['a']).ok, false);  // counts members: one 'a' is not two
  assert.equal(c({ same: ['a'] }, 'a').ok, false);         // not a list
  assert.ok(c({ has: ['a'] }, ['a', 'b']).ok); assert.deepEqual(c({ has: ['a', 'z'] }, ['a']).checks[0].missing, ['z']);
  assert.ok(c({ has: ['250 ms'] }, 'is now 250 ms.').ok);  // words of a text
  assert.ok(c({ none: ['z'] }, ['a']).ok); assert.deepEqual(c({ none: ['a', 'z'] }, ['a']).checks[0].extra, ['a']);
  assert.ok(c({ eq: { b: 1, a: [2] } }, { a: [2], b: 1 }).ok);  // key order does not matter, list order does
  assert.equal(c({ eq: [1, 2] }, [2, 1]).ok, false);
  assert.ok(c({ near: 0.559 }, 0.5594).ok); assert.equal(c({ near: 0.559 }, 0.561).ok, false); assert.equal(c({ near: 1 }, '1').ok, false);
  assert.ok(c({ lt: 0.8 }, 0.79).ok); assert.equal(c({ lt: 0.8 }, 0.8).ok, false);
  // Objects compare by value as list members too.
  assert.ok(c({ same: [{ x: 1, y: [2] }] }, [{ y: [2], x: 1 }]).ok);
});

t('checker: an answer the getter cannot read fails its check instead of throwing', () => {
  const r = judge({ id: 'k', group: 'g', q: 'q', run: ['x'], why: 'w', checks: [{ what: 'first item', get: a => a.items[0].name, eq: 'x' }] }, { error: 'unknown op' });
  assert.equal(r.ok, false); assert.match(r.checks[0].got, /^\(no answer: /);
});

t('summary: cases and checks passed, in total and by group, in the order the groups first appear', () => {
  const r = [{ group: 'A', ok: true, checks: [{ ok: true }] }, { group: 'B', ok: false, checks: [{ ok: true }, { ok: false }] }, { group: 'A', ok: false, checks: [{ ok: false }] }];
  assert.deepEqual(summarize(r), { cases: 3, passed: 1, checks: 4, checks_passed: 2, groups: [{ group: 'A', cases: 2, passed: 1 }, { group: 'B', cases: 1, passed: 0 }] });
});

// ---- the reasoners against the set ----
const answers = {};
if (existsSync('meaning-core.wasm')) {
  const m = await loadMeaning({ module: new URL('../meaning-core.mjs', import.meta.url).href });
  t('wasm: every golden case passes', () => {
    const results = runGolden(m);
    answers.wasm = results.map(r => r.answer);
    const s = summarize(results);
    assert.equal(s.passed, s.cases, `${s.cases - s.passed} golden case(s) fail in wasm:\n${report(results)}`);
    assert.equal(s.checks_passed, s.checks);
  });
  t('wasm: a wrong golden answer is caught, with what is missing and what is extra', () => {
    // Swap a golden answer for a plausible wrong one: Retention Policy reached from Ledger DB, as walking constraints backwards would.
    const i = CASES.findIndex(c => c.id === 'i-ledger');
    const bad = { ...CASES[i], checks: [{ what: 'reached', get: r => r.nodes.map(x => x.entity), same: ['Payment Gateway', 'Retention Policy'] }] };
    const r = judge(bad, answers.wasm[i]);
    assert.equal(r.ok, false);
    assert.deepEqual(r.checks[0].missing, ['Retention Policy']);
    assert.ok(r.checks[0].extra.includes('Checkout Service'), JSON.stringify(r.checks[0].extra));
  });
  t('wasm: running the set twice on one module gives the same answers (it resets the store first)', () => {
    m.reason('ingest', 'noise', 'n1', '1', 'Ledger DB depends on Noise Service.');
    assert.equal(canon(runGolden(m).map(r => r.answer)), canon(answers.wasm));
  });
}

if (existsSync('build/meaning')) {
  // The native CLI: analyzer calls one process each; the reasoning steps one --reason session (state persists within it).
  const esc = s => String(s).replace(/\\/g, '\\\\').replace(/\n/g, '\\n').replace(/\t/g, '\\t');
  const analyze = (text, ref) => JSON.parse(spawnSync('build/meaning', [ref], { input: text }).stdout.toString());
  const reasonAll = steps => spawnSync('build/meaning', ['--reason'], { input: steps.map(s => s.map(esc).join('\t')).join('\n') + '\n', maxBuffer: 1 << 28 })
    .stdout.toString().trim().split('\n').map(l => JSON.parse(l));
  t('native: every golden case passes', () => {
    const asked = CASES.filter(c => c.run[0] !== 'analyze');
    const out = reasonAll([['reset'], ...INGEST, ...asked.map(c => c.run)]).slice(1 + INGEST.length);
    assert.equal(out.length, asked.length);
    const byId = new Map(asked.map((c, i) => [c.id, out[i]]));
    const results = CASES.map(c => judge(c, c.run[0] === 'analyze' ? analyze(c.run[1], 'golden') : byId.get(c.id)));
    answers.native = results.map(r => r.answer);
    const s = summarize(results);
    assert.equal(s.passed, s.cases, `${s.cases - s.passed} golden case(s) fail natively:\n${report(results)}`);
  });
}

if (answers.wasm && answers.native) t('wasm and native give identical answers to every golden case', () => {
  CASES.forEach((c, i) => assert.equal(canon(answers.native[i]), canon(answers.wasm[i]), `${c.id}: native and wasm answers differ`));
});

// The page offers the set: it loads the same sources and runs the same checker. (The Docker test stage has no page; there the
// page e2e test checks the panel.)
if (existsSync('index.html')) t('the page stores the golden sources as its demo and offers the golden panel', () => {
  const html = readFileSync('index.html', 'utf8');
  assert.match(html, /import \{[^}]*\bSOURCES\b[^}]*\} from '\.\/golden\.js'/);
  assert.match(html, /import \{[^}]*\brunGolden\b[^}]*\} from '\.\/golden\.js'/);
  assert.match(html, /id="golden"/);
});

assert.ok(answers.wasm || answers.native, 'no backend: build meaning-core.wasm (./build.sh) or build/meaning (make native)');
console.log(`${n} golden tests passed (${CASES.length} cases)`);
