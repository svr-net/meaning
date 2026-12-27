// The backtest: sentences written from facts, read back. Each pattern (PATTERNS) is a sentence with places for words and the facts
// it states by how it is made; every common noun and transitive verb of WordNet goes into the places in turn. Nothing is annotated
// by hand and no text is drawn from, so it says by itself, on every change, which word or which pattern the reader does not know.
//   node tests/quality/backtest.mjs MEANING WORDNET [--every N] [--missed N]
// WORDNET holds index.noun, index.verb and data.verb. --every N takes every Nth word; --missed N lists N of the sentences missed for each
// pattern.
//
// A pattern's facts are right by construction, not by a reader's judgment: "Farmers need X, Y, and Z." says that farmers need each. A
// fact is found when a fact read joins its two names, denied as it is; any other fact read from the sentence is wrong, but those the
// pattern allows ("~"). As each word stands in several patterns, what fails is told apart: a word missed wherever it stands is one the
// grammar does not know as it is used, and a pattern that many words miss is one the reader does not read.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

// {a} is a noun, {A} the same at the start, {as} its plural, {v} a verb that takes an object. Facts: "+" required, "~" allowed, each two
// names with "/" between, "!" before a denied one. Every fact has a word of its own, as a fact said twice is kept once.
export const PATTERNS = [
  ['a place', 'The {a} is in Rome.', '+{a}/Rome'],
  ['a list as subject', 'The {a}, the {b}, and the {c} are in Rome.', '+{a}/Rome +{b}/Rome +{c}/Rome'],
  ['a list as object', 'Farmers need {as}, {bs}, and {cs}.', '+farmer/{a} +farmer/{b} +farmer/{c}'],
  ['a list of one each', 'Farmers need the {a}, the {b} and the {c}.', '+farmer/{a} +farmer/{b} +farmer/{c}'],
  ['such as', 'Farmers need foods such as {as}, {bs}, and {cs}.', '+food/{a} +food/{b} +food/{c} ~farmer/food'],
  ['such as, of a subject', 'Foods such as {as}, {bs}, and {cs} are red.', '+food/{a} +food/{b} +food/{c}'],
  ['including', 'Farmers need many foods, including {as} and {bs}.', '+food/{a} +food/{b} ~farmer/food'],
  ['for example', 'Farmers need foods, for example {as} and {bs}.', '+food/{a} +food/{b} ~farmer/food'],
  ['e.g. in brackets', 'Farmers need foods (e.g. {as} and {bs}).', '+food/{a} +food/{b} ~farmer/food'],
  ['for example, in brackets', 'Farmers need foods (for example, {as} and {bs}).', '+food/{a} +food/{b} ~farmer/food'],
  ['like, of a subject', 'Foods like {as}, {bs}, and {cs} are red.', '+food/{a} +food/{b} +food/{c}'],
  ['especially', 'Farmers need foods, especially {as}.', '+food/{a} ~farmer/food ~farmer/{a}'],
  ['and other', '{As}, {bs}, and other foods are red.', '+{a}/food +{b}/food'],
  ['a colon', 'Farmers need three foods: {as}, {bs}, and {cs}.', '+food/{a} +food/{b} +food/{c} ~farmer/food'],
  ['not', 'Farmers need {as}, not {bs}.', '+farmer/{a} +!farmer/{b}'],
  ['an item with a phrase', 'Farmers need {as}, {bs} from Rome, and {cs}.', '+farmer/{a} +farmer/{b} +farmer/{c} +{b}/Rome'],
  ['an item with a participle', 'Farmers need {as}, {bs} made in Rome, and {cs}.', '+farmer/{a} +farmer/{b} +farmer/{c} +{b}/Rome'],
  ['of', 'The {a} of the {b} is in Rome.', '+{a}/{b} +{a}/Rome'],
  ['a noun before a noun', 'Farmers make glass {as}.', '+farmer/glass {a}'],
  ['an adverb and a participle', 'Farmers need newly made {as}.', '+farmer/newly made {a}'],
  ['a verb', 'Farmers {v} the {a}.', '+farmer/{a}'],
  ['a verb and a list', 'Farmers {v} {as}, {bs}, and {cs}.', '+farmer/{a} +farmer/{b} +farmer/{c}'],
  ['a list of verbs', 'Farmers buy {as}, {v} {bs}, and sell {cs}.', '+farmer/{a} +farmer/{b} +farmer/{c}'],
  ['two verbs', 'Farmers {v} {as} and sell {bs}.', '+farmer/{a} +farmer/{b}'],
  ['two verbs of one object', 'Farmers buy and {v} {as}.', '+farmer/{a}'],
  ['but not', 'The rule applies to {as} but not to {bs}.', '+rule/{a} +!rule/{b}'],
  ['not but', 'The rule does not apply to {as} but to {bs}.', '+!rule/{a} +rule/{b}'],
  ['a list and a relative clause', 'Farmers need {as} and {bs} that come from Rome.', '+farmer/{a} +farmer/{b} +{a}/Rome +{b}/Rome'],
  ['a list and a participle', 'Farmers need {as} and {bs} made in Rome.', '+farmer/{a} +farmer/{b} +{a}/Rome +{b}/Rome'],
  ['a role without an article', 'John Brown was director of the {a}.', '+director/{a} +John Brown/{a} ~John Brown/director'],
  ['a role after a name', 'Farmers met John Brown, director of the {a}.', '+director/{a} ~farmer/John Brown ~John Brown/director'],
  ['they', 'The {as} were old, but they had {bs}.', '+{a}/{b}'],
  ['in honor of', 'The king built the {a} in honor of the {b}.', '+king/{a} +king/{b}'],
  ['regarding', 'The king read a report regarding the {a}.', '+report/{a} ~king/report'],
  ['according to', 'The {a} is in Rome, according to the king.', '+{a}/Rome'],
];

const lines = (f) => readFileSync(f, 'utf8').split('\n').filter((l) => l && l[0] !== ' ');

// The words of an index whose senses are marked in WordNet's own texts, in lower case, two letters or more, each with those senses.
function used(index) {
  const out = [];
  for (const l of lines(index)) {
    const p = l.trim().split(' ');
    const senses = +p[2];
    const marked = +p[p.length - senses - 1];
    if (/^[a-z]{2,}$/.test(p[0]) && marked > 0) out.push([p[0], p.slice(p.length - senses).slice(0, marked)]);
  }
  return out;
}

// The nouns: not those written with a capital ("English").
function common(dir) {
  const written = new Set();
  for (const l of lines(join(dir, 'data.noun'))) {
    const p = l.split(' | ')[0].split(' ');
    for (let j = 0; j < parseInt(p[3], 16); j++) written.add(p[0] + p[4 + 2 * j]);
  }
  return used(join(dir, 'index.noun')).filter(([w, ss]) => regular(w) && ss.every((s) => written.has(s + w))).map(([w]) => w);
}

// The verbs that take an object in a marked sense: "Somebody ----s something" and "Something ----s something" are WordNet's frames 8 and 11.
function transitive(dir) {
  const frames = new Map();
  for (const l of lines(join(dir, 'data.verb'))) {
    const p = l.split(' | ')[0].trim().split(' ');
    const words = parseInt(p[3], 16);
    const at = 5 + 2 * words + 4 * +p[4 + 2 * words];
    for (let i = 0; i < +p[at]; i++) {
      const [f, w] = [+p[at + 2 + 3 * i], parseInt(p[at + 3 + 3 * i], 16)];
      for (let j = 0; j < words; j++) if ((f === 8 || f === 11) && (w === 0 || w === j + 1)) frames.set(p[0] + p[4 + 2 * j], true);
    }
  }
  return used(join(dir, 'index.verb')).filter(([w, ss]) => ss.some((s) => frames.has(s + w))).map(([w]) => w);
}

// The plural of a noun by its ending; nouns whose ending does not tell (regular) are left out.
const plural = (w) => (/([sxz]|[cs]h)$/.test(w) ? w + 'es' : /[^aeiou]y$/.test(w) ? w.slice(0, -1) + 'ies' : w + 's');
const regular = (w) => !/([^s]s|[^f]f|fe|o|man|[^f]foot|tooth|goose|mouse|louse|child|ox|z)$/.test(w) && !/^(foot|people|person|sheep|deer|fish|cattle|police|swine|dice)$/.test(w);

// The same words in a fixed order that has nothing to do with the alphabet: by their SHA-1.
const mixed = (ws, salt) => ws.map((w) => [createHash('sha1').update(salt + w).digest('hex'), w]).sort((a, b) => (a[0] < b[0] ? -1 : 1)).map(([, w]) => w);

function sentences(name, shape, facts, nouns, verbs) {
  const places = new Set([...shape.toLowerCase().matchAll(/\{([a-c])s?\}/g)].map((m) => m[1])).size;
  const things = mixed(nouns, name);
  const acts = shape.includes('{v}') ? mixed(verbs, name) : null;
  const out = [];
  for (let i = 0; acts ? i < acts.length : (i + 1) * places <= things.length; i++) {
    const now = Object.fromEntries([...'abc'].slice(0, places).map((p, k) => [p, things[(i * places + k) % things.length]]));
    if (acts) now.v = acts[i];
    const text = shape.replace(/\{([a-cv])(s?)\}/gi, (_, l, s) => {
      const w = s ? plural(now[l.toLowerCase()]) : now[l.toLowerCase()];
      return l < 'a' ? w[0].toUpperCase() + w.slice(1) : w;
    });
    const says = facts.split(/ (?=[+~])/).map((f) => {
      const [x, y] = f.slice(f[1] === '!' ? 2 : 1).split('/').map((n) => n.replace(/\{([a-c])\}/g, (_, p) => now[p]));
      return { required: f[0] === '+', denied: f[1] === '!', x, y, words: [...f.matchAll(/\{([a-c])\}/g)].map((m) => now[m[1]]) };
    });
    out.push({ text, says, words: Object.values(now) });
  }
  return out;
}

// Two names, as they are and as plurals of one word give them, in either order.
const key = (x, y, denied) => [x.toLowerCase(), y.toLowerCase()].sort().join('\t') + (denied ? '\tnot' : '');
const forms = (n) => { const i = n.lastIndexOf(' ') + 1; return [n, n.slice(0, i) + plural(n.slice(i))]; };
const keys = (f) => forms(f.x).flatMap((x) => forms(f.y).map((y) => key(x, y, f.denied)));

// Each pattern's required facts, how many are found, the facts read and how many of them are stated; and the words of what is missed.
export function backtest(meaning, dir, every = 1) {
  const some = (ws) => mixed(ws, '').filter((_, i) => i % every === 0);
  const verbs = some(transitive(dir));
  const nouns = some(common(dir));
  const work = mkdtempSync(join(tmpdir(), 'backtest-'));
  const asked = new Map();
  const files = PATTERNS.map(([name, shape, facts], i) => {
    const all = sentences(name, shape, facts, nouns, verbs);
    let at = 0;
    for (const s of all) { s.at = at; at += Buffer.byteLength(s.text) + 2; }
    const text = all.map((s) => s.text + '\n\n').join('');
    const file = join(work, i + '.txt');
    writeFileSync(file, text);
    asked.set(createHash('sha1').update(text).digest('hex').slice(0, 12), all);
    return { file, all };
  });
  const run = (...args) => execFileSync(meaning, ['--repo', join(work, 'store'), ...args], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'], maxBuffer: 1 << 30 });
  run('ingest', ...files.map((f) => f.file));
  for (const { all } of files) for (const s of all) s.read = [];
  for (const l of run('facts', '--fields').split('\n')) {
    if (!l) continue;
    const [x, not, , , , y, where] = l.split('\t');
    const [sha, at] = where.split(':');
    const all = asked.get(sha);
    let [lo, hi] = [0, all.length];
    while (hi - lo > 1) {
      const m = (lo + hi) >> 1;
      if (all[m].at <= +at) lo = m; else hi = m;
    }
    all[lo].read.push(key(x, y, not === 'not'));
  }
  rmSync(work, { recursive: true, force: true });
  const missedBy = new Map();
  const heard = new Map();
  const rows = files.map(({ all }, i) => {
    const row = { name: PATTERNS[i][0], shape: PATTERNS[i][1], sentences: all.length, required: 0, found: 0, read: 0, right: 0, missed: [] };
    for (const s of all) {
      const read = new Set(s.read);
      const allowed = new Set(s.says.flatMap(keys));
      row.read += read.size;
      for (const k of read) row.right += allowed.has(k);
      const lost = s.says.filter((f) => f.required && !keys(f).some((k) => read.has(k)));
      const need = s.says.filter((f) => f.required);
      row.required += need.length;
      row.found += need.length - lost.length;
      if (lost.length) row.missed.push({ text: s.text, lost: lost.map((f) => (f.denied ? 'not ' : '') + f.x + ' / ' + f.y), read: s.read });
      for (const w of s.words) {
        heard.set(w, (heard.get(w) || 0) + 1);
        if (lost.some((f) => f.words.includes(w)) || lost.length === need.length) missedBy.set(w, (missedBy.get(w) || 0) + 1);
      }
    }
    return row;
  });
  // the words missed in most of the patterns they stand in
  const words = [...missedBy].map(([w, n]) => ({ word: w, missed: n, of: heard.get(w) })).filter((w) => w.missed >= 0.8 * w.of && w.of > 1);
  words.sort((a, b) => b.missed / b.of - a.missed / a.of || (a.word < b.word ? -1 : 1));
  return { rows, words, nouns: nouns.length, verbs: verbs.length };
}

if (import.meta.url === pathToFileURL(process.argv[1]).href) {
  const args = process.argv.slice(2);
  const option = (n, d) => { const i = args.indexOf(n); return i < 0 ? d : +args.splice(i, 2)[1]; };
  const every = option('--every', 1);
  const show = option('--missed', 0);
  if (args.length !== 2) { console.error('usage: node tests/quality/backtest.mjs MEANING WORDNET [--every N] [--missed N]'); process.exit(2); }
  const r = backtest(args[0], args[1], every);
  console.log(`${r.nouns} nouns, ${r.verbs} verbs`);
  for (const w of r.rows) {
    console.log(`${(100 * w.found / w.required).toFixed(1).padStart(5)} % found  ${(100 * w.right / (w.read || 1)).toFixed(1).padStart(5)} % right  ${w.name}: ${w.shape} (${w.found}/${w.required}, ${w.right}/${w.read})`);
    const step = Math.max(1, Math.floor(w.missed.length / Math.max(1, show)));
    for (let i = 0; i < show && i * step < w.missed.length; i++) { const m = w.missed[i * step]; console.log(`          ${m.text}  lost: ${m.lost.join('; ')}  read: ${m.read.map((k) => k.replace(/\t/g, '/')).join('; ')}`); }
  }
  console.log(`missed wherever they stand: ${r.words.length}: ${r.words.map((w) => w.word).join(' ')}`);
}
