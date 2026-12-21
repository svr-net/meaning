// The quality gate: the meaning executable measured against the gold sets and the checks of tests/quality, as a report in
// Markdown on the standard output. It fails (exit 1) when a number falls below its baseline or a check fails, and every
// release waits for it (.github/workflows/pages.yml).
//   node tests/quality/score.mjs MEANING [DIR]          DIR is tests/quality by default
//   node tests/quality/score.mjs MEANING DIR --baseline  prints the measured numbers in baseline.txt's form, and fails nothing
//
// Each sentence of a gold set is put alone into a store of its own (`meaning put`), and the facts it gave (`meaning facts`)
// are compared with the block's: a fact is right when the block lists it (+ or ~), wrong otherwise (precision); a + line is
// found when one of its forms was read (recall). Each check puts its text the same way and runs its commands: every + line
// must be in the command's output and no - line may be.
import { execFileSync } from 'node:child_process';
import { mkdtempSync, writeFileSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const [meaning, dirArg, flag] = process.argv.slice(2);
if (!meaning) {
  console.error('usage: node tests/quality/score.mjs MEANING [DIR] [--baseline]');
  process.exit(2);
}
const dir = dirArg || 'tests/quality';
const writeBaseline = flag === '--baseline';
const work = mkdtempSync(join(tmpdir(), 'quality-'));
let stores = 0;

function run(args) {
  return execFileSync(meaning, args, { encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'], maxBuffer: 64 << 20 });
}

// A text alone in a store of its own: the store's directory.
function storeOf(text) {
  const d = join(work, 's' + stores++);
  const f = d + '.txt';
  writeFileSync(f, text + '\n');
  run(['--repo', d, 'put', f]);
  return d;
}

// Blocks of a gold or checks file: "== ID [NUMBER]", the text's lines, then lines that start with a mark and a space.
function blocks(file, marks) {
  const out = [];
  let b = null;
  for (const raw of readFileSync(join(dir, file), 'utf8').split('\n')) {
    const line = raw.replace(/\r$/, '');
    if (line.startsWith('#')) continue;
    if (line.startsWith('== ')) {
      const [id, at] = line.slice(3).trim().split(/\s+/);
      b = { id, at: at ? Number(at) : null, text: [], lines: [] };
      out.push(b);
      continue;
    }
    if (!b) continue;
    if (line.trim() === '') continue;
    const mark = line.slice(0, 2);
    if (marks.some((m) => mark === m + ' ')) b.lines.push({ mark: line[0], rest: line.slice(2).trim() });
    else if (b.lines.length === 0) b.text.push(line);
    else throw new Error(`${file}: block ${b.id}: "${line}" after its marked lines`);
  }
  for (const x of out) x.text = x.text.join('\n');
  return out;
}

function facts(store) {
  return run(['--repo', store, 'facts'])
    .split('\n')
    .filter((l) => l.trim() !== '')
    .map((l) => l.split('\t')[0].trim());
}

// A gold set scored: its numbers, the wrong facts and the required facts missed.
function score(file) {
  const set = blocks(file, ['+', '~']);
  let read = 0, right = 0, required = 0, found = 0;
  const wrong = [], missed = [];
  for (const b of set) {
    const got = [...new Set(facts(storeOf(b.text)))];
    const forms = new Set();
    const req = [];
    for (const l of b.lines) {
      const alts = l.rest.split('|').map((s) => s.trim()).filter((s) => s);
      for (const a of alts) forms.add(a);
      if (l.mark === '+') req.push(alts);
    }
    read += got.length;
    for (const g of got) {
      if (forms.has(g)) right++;
      else wrong.push({ id: b.id, fact: g, text: b.text });
    }
    required += req.length;
    for (const alts of req) {
      if (alts.some((a) => got.includes(a))) found++;
      else missed.push({ id: b.id, fact: alts[0], text: b.text });
    }
  }
  const precision = read ? right / read : 1;
  const recall = required ? found / required : 1;
  return { file, sentences: set.length, read, right, required, found, precision, recall, wrong, missed };
}

// The checks: each one's text in a store, its commands run, every expectation met.
function checks(file) {
  const out = [];
  for (const b of blocks(file, ['$', '+', '-'])) {
    const store = storeOf(b.text);
    const fails = [];
    let cmd = null, output = '';
    for (const l of b.lines) {
      if (l.mark === '$') {
        cmd = l.rest;
        try {
          output = run(['--repo', store, ...cmd.split(/\s+/).map((w) => w.replace(/_/g, ' '))]);
        } catch (e) {
          output = String(e.stdout || '') + String(e.stderr || '');
          fails.push(`\`${cmd}\` failed: ${output.trim().split('\n')[0]}`);
        }
        continue;
      }
      const has = l.rest.startsWith('^') ? output.split('\n').some((x) => x.startsWith(l.rest.slice(1))) : output.includes(l.rest);
      if (l.mark === '+' && !has) fails.push(`\`${cmd}\` lacks "${l.rest}"`);
      if (l.mark === '-' && has) fails.push(`\`${cmd}\` has "${l.rest}"`);
    }
    out.push({ id: b.id, fails });
  }
  return out;
}

function baseline() {
  const want = new Map();
  for (const line of readFileSync(join(dir, 'baseline.txt'), 'utf8').split('\n')) {
    const t = line.trim();
    if (!t || t.startsWith('#')) continue;
    const [set, what, value] = t.split(/\s+/);
    want.set(`${set} ${what}`, Number(value));
  }
  return want;
}

const floor3 = (x) => Math.floor(x * 1000 + 1e-9) / 1000;
const pct = (x) => (100 * x).toFixed(1) + '%';
const version = run(['version']).trim();
const sets = [score('fineweb.txt'), score('heldout.txt')];
const named = { 'fineweb.txt': 'fineweb', 'heldout.txt': 'heldout' };
const checked = checks('checks.txt');
rmSync(work, { recursive: true, force: true });

if (writeBaseline) {
  for (const s of sets) {
    console.log(`${named[s.file]} precision ${floor3(s.precision).toFixed(3)}`);
    console.log(`${named[s.file]} recall ${floor3(s.recall).toFixed(3)}`);
  }
  process.exit(0);
}

const want = baseline();
const gate = [];
for (const s of sets) {
  for (const what of ['precision', 'recall']) {
    const key = `${named[s.file]} ${what}`;
    if (!want.has(key)) throw new Error(`baseline.txt has no "${key}"`);
    gate.push({ key, value: floor3(s[what]), floor: want.get(key) });
  }
}
const failedChecks = checked.filter((c) => c.fails.length > 0);
const pass = gate.every((g) => g.value >= g.floor) && failedChecks.length === 0;

const out = [];
out.push(`# Quality of ${version}`, '');
out.push(pass ? '**Gate: passed.** Every number is at or above its baseline, and every check passes.'
  : '**Gate: failed.** A number fell below its baseline or a check failed (below).', '');
out.push('| Set | Sentences | Facts read | Right | Precision | Facts required | Found | Recall |');
out.push('|---|---:|---:|---:|---:|---:|---:|---:|');
for (const s of sets) {
  out.push(`| ${named[s.file]} | ${s.sentences} | ${s.read} | ${s.right} | ${pct(s.precision)} | ${s.required} | ${s.found} | ${pct(s.recall)} |`);
}
out.push('', `Checks: ${checked.length - failedChecks.length} of ${checked.length} pass.`, '');
out.push('| Baseline | Measured | At least | |', '|---|---:|---:|---|');
for (const g of gate) out.push(`| ${g.key} | ${g.value.toFixed(3)} | ${g.floor.toFixed(3)} | ${g.value >= g.floor ? 'ok' : '**below**'} |`);
if (failedChecks.length) {
  out.push('', '## Checks that fail', '');
  for (const c of failedChecks) for (const f of c.fails) out.push(`- ${c.id}: ${f}`);
}
const quote = (t) => t.replace(/\s+/g, ' ').slice(0, 160) + (t.length > 160 ? '…' : '');
for (const s of sets) {
  out.push('', `## ${named[s.file]}: facts read that the gold set does not list (${s.wrong.length})`, '');
  for (const w of s.wrong) out.push(`- ${w.id}: \`${w.fact}\` (${quote(w.text)})`);
  out.push('', `## ${named[s.file]}: required facts not read (${s.missed.length})`, '');
  for (const m of s.missed) out.push(`- ${m.id}: \`${m.fact}\``);
}
console.log(out.join('\n'));
process.exit(pass ? 0 : 1);
