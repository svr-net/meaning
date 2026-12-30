// The quality gate: the meaning executable measured against the gold sets and the checks of tests/quality, as a report in
// Markdown on the standard output. It fails (exit 1) when a number falls below its baseline or a check fails, and every
// release waits for it (.github/workflows/pages.yml).
//   node tests/quality/score.mjs MEANING [DIR] [DOCUMENTS] [WORDNET]          DIR is tests/quality by default
//   node tests/quality/score.mjs MEANING DIR DOCUMENTS WORDNET --baseline     prints the measured numbers in baseline.txt's form, and fails nothing
//   node tests/quality/score.mjs MEANING DIR --checks                         the constructed checks alone
//
// DOCUMENTS is the whole documents that documents.txt's sentences stand in, as the datasets server answers (larger.json of
// `make fineweb-cache`). Each is read whole, and a sentence is given the facts read at a place in it. Without the file that
// set is not measured, and the report says so; a release needs it (.github/workflows/pages.yml).
//
// WORDNET is the directory of WordNet's database files, whose nouns and verbs the backtest puts into sentences that state facts by how
// they are made (backtest.mjs), and of the forms of the nouns (forms.txt), by which "vertices" and "vertex" are one name. Without it the
// backtest is not run, and the report says so; the Dockerfile's `quality` target gives it.
//
// Each sentence of a gold set is put alone into a store of its own (`meaning put`), and the facts it gave (`meaning facts
// --fields`) are compared with the block's by the two names a fact joins and whether it is denied, not by its kind: the
// reader's kinds are the grammar's words, and the gold sets were annotated in the relations of the reader of releases before
// 5.0 (GOLD_RELATIONS), or in the grammar's form "NAME -- WORDS -- NAME" ("not" before the words when denied). A fact read is right when it joins the two names of a fact the block lists (+ or ~), in either order,
// denied as that one is; wrong otherwise (precision). A + line is found when a fact read joins the names of one of its forms
// (recall). Each check puts its text the same way and runs its commands: every + line must be in the command's output and no
// - line may be.
import { execFile, execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdtempSync, writeFileSync, readFileSync, rmSync } from 'node:fs';
import { availableParallelism, tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { readPart } from '../part.mjs';
import { backtest } from './backtest.mjs';

const args = process.argv.slice(2);
const writeBaseline = args.includes('--baseline');
const checksAlone = args.includes('--checks');
const [meaning, dirArg, documentsFile, wordnet] = args.filter((a) => !a.startsWith('--'));
if (!meaning) {
  console.error('usage: node tests/quality/score.mjs MEANING [DIR] [DOCUMENTS] [WORDNET] [--baseline|--checks]');
  process.exit(2);
}
const dir = dirArg || 'tests/quality';
const work = mkdtempSync(join(tmpdir(), 'quality-'));
let stores = 0;

function run(args) {
  return execFileSync(meaning, args, { encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'], maxBuffer: 64 << 20 });
}

// A text alone in a store of its own, or several, the rows of one file, where a line "&" stands between them: the store's directory.
async function storeOf(text) {
  const d = join(work, 's' + stores++);
  const texts = text.split('\n&\n');
  const f = d + (texts.length > 1 ? '.jsonl' : '.txt');
  writeFileSync(f, texts.length > 1 ? texts.map((t) => JSON.stringify({ text: t }) + '\n').join('') : text + '\n');
  const how = texts.length > 1 ? ['ingest', '--rows'] : ['put'];
  await new Promise((done, failed) => execFile(meaning, ['--threads', '1', '--repo', d, ...how, f], (e) => (e ? failed(e) : done())));
  return d;
}

// What `use` gives of each block's store, in the order of the blocks, as many at a time as the machine has processors. A store
// is removed once it is used: each holds the grammar, and hundreds of them would hold gigabytes.
async function ofStores(set, use) {
  const out = [];
  let next = 0;
  const worker = async () => {
    while (next < set.length) {
      const i = next++;
      const store = await storeOf(set[i].text);
      out[i] = use(store, set[i]);
      rmSync(store, { recursive: true, force: true });
    }
  };
  await Promise.all(Array.from({ length: availableParallelism() }, worker));
  return out;
}

// Blocks of a gold or checks file: "== ID [PLACE]", the text's lines, then lines that start with a mark and a space.
function blocks(file, marks) {
  const out = [];
  let b = null;
  for (const raw of readFileSync(join(dir, file), 'utf8').split('\n')) {
    const line = raw.replace(/\r$/, '');
    if (line.startsWith('#')) continue;
    if (line.startsWith('== ')) {
      const [id, at] = line.slice(3).trim().split(/\s+/);
      b = { id, at, text: [], lines: [] };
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

// The relations the gold sets are written in ("Marie Curie born_in Warsaw", "whale not is_a fish", "Homer died 1910"): those
// of the reader of releases before 5.0, and their inverses. A gold fact is its subject, "not" when denied, the relation and
// its object.
const GOLD_RELATIONS = new Set(('is_a same_as part_of has_part member_of made_of located_in capital_of seat_of borders flows_into ' +
  'lives_in found_in born_in died_in born died child_of parent_of spouse_of leader_of founded wrote created invented discovered ' +
  'built designed developed works_for studied_at won defeated causes prevents increases decreases affects requires uses produces ' +
  'converts absorbs releases eats protects controls transports stores used_for connects treats infects orbits named_after ' +
  'occurred supports opposes influenced quantity count owns has_kind material_of location_of has_capital has_seat receives home_of ' +
  'has_in_it birthplace_of deathplace_of birth_of death_of led_by founded_by written_by created_by invented_by discovered_by ' +
  'built_by designed_by developed_by employs alma_mater_of won_by defeated_by caused_by prevented_by increased_by decreased_by ' +
  'affected_by required_by used_by produced_by converted_by absorbed_by released_by eaten_by protected_by controlled_by ' +
  'transported_by stored_by done_with treated_by infected_by orbited_by namesake_of time_of supported_by opposed_by ' +
  'influenced_by quantity_of count_of owned_by').split(' '));

// The one of a plural that is not formed by "-s" ("vertices": "vertex"), by the words the engine reads by (en.words beside it): the gold
// sets were annotated when some of them were names of their own.
const one = new Map();
for (const { name, links } of wordnet ? readPart(readFileSync(join(dirname(meaning), 'en.words'))) : []) {
  for (const [label, end] of links) {
    const f = name.slice(2), base = end.slice(2);  // "s:vertices" -[n4 many]-> "s:vertex"
    if (label.endsWith(' many') && ![base + 's', base + 'es', base.slice(0, -1) + 'ies'].includes(f) && !one.has(f)) one.set(f, base);
  }
}
const nameOf = (s) => s.toLowerCase().split(' ').map((w) => one.get(w) || w).join(' ');

// What a fact joins: its two names, in lower case and in the order of their bytes, and whether it is denied.
const joins = (a, b, neg) => [nameOf(a), nameOf(b)].sort().join('\t') + (neg ? '\tnot' : '');

function goldJoins(fact) {
  const parts = fact.split(' -- ');
  if (parts.length === 3) {
    const neg = /^not( |$)/.test(parts[1].trim());
    return joins(parts[0].trim(), parts[2].trim(), neg);
  }
  if (parts.length !== 1) throw new Error(`a gold fact of ${parts.length} parts: "${fact}"`);
  const w = fact.split(/\s+/);
  const k = w.findIndex((x, i) => i > 0 && (x === 'not' || GOLD_RELATIONS.has(x)));
  if (k < 0) throw new Error(`a gold fact with no relation: "${fact}"`);
  const neg = w[k] === 'not';
  const o = w.slice(k + (neg ? 2 : 1)).join(' ');
  // "dystonia may causes pain": what is only possible is said by a "may" before the relation, no part of the name
  const n = k > 1 && w[k - 1] === 'may' ? k - 1 : k;
  return joins(w.slice(0, n).join(' '), o, neg);
}

// The words between the two names of a fact, without "not" and without the verb that says it is only possible, which a gold
// fact leaves out.
const plainWords = (words) => words.trim().replace(/^not /, '').replace(/^(may|might|can|could|will|would|shall|should|must) /, '');

// The facts read: each as a line, and as what it joins.
function facts(store) {
  return run(['--repo', store, 'facts', '--fields'])
    .split('\n')
    .filter((l) => l.trim() !== '')
    .map((l) => {
      const [s, not, may, , words, o, where] = l.split('\t');
      return {
        line: [s, not, may, words, o].filter((x) => x).join(' '),
        joins: joins(s, o, not === 'not'),
        words,
        source: where.slice(0, where.lastIndexOf(':')),
        at: Number(where.slice(where.lastIndexOf(':') + 1)),
      };
    });
}

// The rows of a datasets-server answer; none when the file is not there or is a build's empty answer.
function rowsOf(file) {
  return file !== undefined && existsSync(file) ? JSON.parse(readFileSync(file, 'utf8')).rows || [] : [];
}

// What is read of each sentence of documents.txt, whose documents are read whole. A block's place is its document, the first
// 12 digits of its text's SHA-1, and the byte the sentence starts at in it. A fact is the sentence's when it was read there:
// only these count as read from it (`here`). A fact is kept once for each text that says it, at the first place that does, so a
// required fact is also found when the document said it before (`before`), there in the same words too.
async function factsOfDocuments(set) {
  const texts = new Map();
  for (const r of rowsOf(documentsFile)) {
    const text = Buffer.from(r.row.text, 'utf8');
    texts.set(createHash('sha1').update(text).digest('hex').slice(0, 12), text);
  }
  const ids = [...new Set(set.map((b) => b.at.split(':')[0]))];
  for (const b of set) {
    const [id, at] = b.at.split(':');
    const text = texts.get(id);
    if (!text) throw new Error(`${documentsFile} has no document ${id}, where ${b.id} stands`);
    b.from = Number(at);
    b.to = b.from + Buffer.byteLength(b.text, 'utf8');
    if (text.toString('utf8', b.from, b.to) !== b.text) throw new Error(`${b.id} does not stand at ${b.at}`);
  }
  // all of them into one store, each a source of its own, their parts read on every thread
  const store = join(work, 'documents');
  const files = ids.map((id) => store + '-' + id + '.txt');
  for (const [i, id] of ids.entries()) writeFileSync(files[i], texts.get(id));
  run(['--repo', store, 'ingest', ...files]);
  const ofDocument = new Map(ids.map((id) => [id, []]));
  for (const g of facts(store)) ofDocument.get(g.source).push(g);
  return set.map((b) => {
    const all = ofDocument.get(b.at.split(':')[0]);
    return { here: all.filter((g) => g.at >= b.from && g.at < b.to), before: all.filter((g) => g.at < b.from) };
  });
}

// A gold set scored: its numbers, the wrong facts and the required facts missed.
async function score(name) {
  const set = blocks(name + '.txt', ['+', '~']);
  const given = name === 'documents' ? await factsOfDocuments(set)
    : (await ofStores(set, facts)).map((here) => ({ here, before: [] }));
  let read = 0, right = 0, required = 0, found = 0;
  const wrong = [], missed = [];
  for (const [i, b] of set.entries()) {
    const got = given[i].here;
    const joined = new Set(got.map((g) => g.joins));
    const before = new Set(given[i].before.map((g) => g.joins + '\t' + plainWords(g.words)));
    const forms = new Set();
    const req = [];
    for (const l of b.lines) {
      const alts = l.rest.split(' | ').map((s) => s.trim()).filter((s) => s);
      for (const a of alts) forms.add(goldJoins(a));
      if (l.mark === '+') req.push(alts);
    }
    read += got.length;
    for (const g of got) {
      if (forms.has(g.joins)) right++;
      else wrong.push({ id: b.id, fact: g.line, text: b.text });
    }
    required += req.length;
    for (const alts of req) {
      if (alts.some((a) => joined.has(goldJoins(a)) || (before.size > 0 && before.has(goldJoins(a) + '\t' + plainWords(a.split(' -- ')[1]))))) found++;
      else missed.push({ id: b.id, fact: alts[0], text: b.text });
    }
  }
  const precision = read ? right / read : 1;
  const recall = required ? found / required : 1;
  return { name, sentences: set.length, read, right, required, found, precision, recall, wrong, missed };
}

// The checks: each one's text in a store, its commands run, every expectation met.
async function checks(file) {
  return ofStores(blocks(file, ['$', '+', '-']), (store, b) => {
    const fails = [];
    let cmd = null, output = '';
    for (const l of b.lines) {
      if (l.mark === '$') {
        cmd = l.rest;
        try {
          output = run(['--repo', store, ...cmd.split(/\s+/).map((w) => w.replace(/_/g, ' '))]);
        } catch (e) {
          output = String(e.stdout || '') + String(e.stderr || '');
          fails.push(`\`${cmd}\` failed (${e.signal || e.status || e.code}): ${output.trim().split('\n')[0]}`);
        }
        continue;
      }
      const has = l.rest.startsWith('^') ? output.split('\n').some((x) => x.startsWith(l.rest.slice(1))) : output.includes(l.rest);
      if (l.mark === '+' && !has) fails.push(`\`${cmd}\` lacks "${l.rest}"`);
      if (l.mark === '-' && has) fails.push(`\`${cmd}\` has "${l.rest}"`);
    }
    return { id: b.id, fails };
  });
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
if (checksAlone) {
  const all = await checks('checks.txt');
  const failing = all.filter((c) => c.fails.length > 0);
  for (const c of failing) console.log(`FAIL ${c.id}: ${c.fails.join('; ')}`);
  console.log(`${all.length - failing.length} of ${all.length} checks pass`);
  rmSync(work, { recursive: true, force: true });
  process.exit(failing.length > 0 ? 1 : 0);
}
const version = run(['version']).trim();
const documents = rowsOf(documentsFile).length > 0;
const sets = [await score('fineweb'), await score('heldout'), ...(documents ? [await score('documents')] : [])];
const checked = await checks('checks.txt');
const back = wordnet ? backtest(meaning, wordnet) : null;
const slug = (name) => name.toLowerCase().replace(/[^a-z]+/g, '-').replace(/^-|-$/g, '');
const precisionOf = (rows) => rows.reduce((n, r) => n + r.right, 0) / rows.reduce((n, r) => n + r.read, 0);
rmSync(work, { recursive: true, force: true });

if (writeBaseline) {
  for (const s of sets) {
    console.log(`${s.name} precision ${floor3(s.precision).toFixed(3)}`);
    console.log(`${s.name} recall ${floor3(s.recall).toFixed(3)}`);
  }
  if (back) {
    console.log(`backtest precision ${floor3(precisionOf(back.rows)).toFixed(3)}`);
    for (const r of back.rows) console.log(`backtest ${slug(r.name)} ${floor3(r.found / r.required).toFixed(3)}`);
  }
  process.exit(0);
}

const want = baseline();
const gate = [];
for (const s of sets) {
  for (const what of ['precision', 'recall']) {
    const key = `${s.name} ${what}`;
    if (!want.has(key)) throw new Error(`baseline.txt has no "${key}"`);
    gate.push({ key, value: floor3(s[what]), floor: want.get(key) });
  }
}
if (back) {
  const numbers = [['precision', precisionOf(back.rows)], ...back.rows.map((r) => [slug(r.name), r.found / r.required])];
  for (const [what, value] of numbers) {
    if (!want.has(`backtest ${what}`)) throw new Error(`baseline.txt has no "backtest ${what}"`);
    gate.push({ key: `backtest ${what}`, value: floor3(value), floor: want.get(`backtest ${what}`) });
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
  out.push(`| ${s.name} | ${s.sentences} | ${s.read} | ${s.right} | ${pct(s.precision)} | ${s.required} | ${s.found} | ${pct(s.recall)} |`);
}
if (!documents) out.push('', 'documents: not measured, as this run was not given the documents (`make fineweb-cache`).');
out.push('', `Checks: ${checked.length - failedChecks.length} of ${checked.length} pass.`, '');
out.push('| Baseline | Measured | At least | |', '|---|---:|---:|---|');
for (const g of gate) out.push(`| ${g.key} | ${g.value.toFixed(3)} | ${g.floor.toFixed(3)} | ${g.value >= g.floor ? 'ok' : '**below**'} |`);
if (failedChecks.length) {
  out.push('', '## Checks that fail', '');
  for (const c of failedChecks) for (const f of c.fails) out.push(`- ${c.id}: ${f}`);
}
if (back) {
  out.push('', '## Backtest: sentences written from facts, read back', '');
  out.push(`${back.nouns} nouns and ${back.verbs} verbs of WordNet, each in every pattern it fits.`, '');
  out.push('| Pattern | Sentence | Facts stated | Found | | Facts read | Stated | |', '|---|---|---:|---:|---:|---:|---:|---:|');
  for (const r of back.rows) out.push(`| ${r.name} | ${r.shape} | ${r.required} | ${r.found} | ${pct(r.found / r.required)} | ${r.read} | ${r.right} | ${pct(r.right / (r.read || 1))} |`);
  out.push('', `Words missed in most of the patterns they stand in, which the grammar does not know as they are used there (${back.words.length}): ${back.words.map((w) => w.word).join(', ')}.`);
  out.push('', 'Sentences missed, some of each pattern:', '');
  for (const r of back.rows) {
    const step = Math.max(1, Math.floor(r.missed.length / 3));
    for (const m of r.missed.filter((_, i) => i % step === 0).slice(0, 3)) out.push(`- ${r.name}: ${m.text} (not read: ${m.lost.join('; ')})`);
  }
} else {
  out.push('', 'Backtest: not run, as this run was not given WordNet.');
}
const quote = (t) => t.replace(/\s+/g, ' ').slice(0, 160) + (t.length > 160 ? '…' : '');
for (const s of sets) {
  out.push('', `## ${s.name}: facts read that the gold set does not list (${s.wrong.length})`, '');
  for (const w of s.wrong) out.push(`- ${w.id}: \`${w.fact}\` (${quote(w.text)})`);
  out.push('', `## ${s.name}: required facts not read (${s.missed.length})`, '');
  for (const m of s.missed) out.push(`- ${m.id}: \`${m.fact}\``);
}
// not process.exit: it would end before a pipe has taken the whole report
console.log(out.join('\n'));
process.exitCode = pass ? 0 : 1;
