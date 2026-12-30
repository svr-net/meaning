// Everything the engine goes by is an entry of the one index: each link, template, pattern, ending, suffix, list, rule of phrases, stem and
// first name of the two files it loads, and each name, kind of link, figure, date and fact of a branch. What is there is read from the
// files' own bytes by part.mjs, not by the engine, and the index has to find all of it (`meaning index`).
//   node tests/index_test.mjs MEANING LANGUAGE TEXT...        LANGUAGE holds en.grammar and en.words
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { readPart } from './part.mjs';

const [meaning, language, ...texts] = process.argv.slice(2);
const store = mkdtempSync(join(tmpdir(), 'index-'));
const env = { ...process.env, MEANING_GRAMMAR: join(language, 'en.grammar') };
const run = (args, input = '') => execFileSync(meaning, ['--repo', store, ...args], { env, input, encoding: 'utf8', maxBuffer: 1 << 30, stdio: ['pipe', 'pipe', 'inherit'] });
let failed = 0;
const check = (what, ok, why = '') => { console.log((ok ? 'ok ' : 'FAIL ') + what + (ok ? '' : ': ' + why)); if (!ok) failed = 1; };

const grammar = readPart(readFileSync(join(language, 'en.grammar'))), words = readPart(readFileSync(join(language, 'en.words')));
const own = new Set(['grammar', 'words', 'suffixes']);  // the spheres that hold them
const files = [...grammar.map(e => [e.name, 'Conforma']), ...words.map(e => [e.name, 'the store'])].filter(([name]) => !own.has(name));
const parts = { 'links of the grammar': 'u:', 'right ends of links': 'r:', 'left ends of links': 'l:', 'templates': 'd:', 'lanes of templates': 't:',
                'tables of templates': 'o:', 'patterns that words fill': 'p:', 'endings': 'e:', 'suffixes': '-', 'rules of sentences': 'q:',
                'rules of spelling': 'x:', 'cuts of words': 'c:', 'lists and rules of phrases': '=', 'types of things': 'y:',
                'words of the grammar': 'w:', 'stems, their forms and names': 's:' };

run(['ingest', ...texts]);
const table = run(['index']).trim().split('\n');
const rows = new Map(table.slice(1, -1).map(l => l.split(/\s{2,}/)).map(([what, there, found, kept]) => [what, { there: +there, found: +found, kept }]));
console.log(table.join('\n'));
let told = 0;
for (const [what, begins] of Object.entries(parts)) {
  const its = files.filter(([name]) => name.startsWith(begins)), row = rows.get(what);
  told += its.length;
  check(`${what}: all ${its.length} of the file are found`, row && row.found === its.length && row.there === its.length, JSON.stringify(row));
  check(`${what}: kept in ${its[0][1]} alone`, its.every(([, kept]) => kept === row.kept), row.kept);
}
check('every entry of the two files is of one of these', told === files.length, `${told} of ${files.length}`);

const info = run(['info']), count = what => +new RegExp('^' + what + ' +(\\d+)', 'm').exec(info)[1];
const named = rows.get('names of the texts'), said = rows.get('facts');
check(`names: all ${count('names')} of the branch are found`, named.found === count('names'), JSON.stringify(named));
check(`facts: all ${count('facts')} of the branch are found`, said.found === count('facts'), JSON.stringify(said));
const uses = rows.get('those as one text uses them');
check('names as one text uses them: all are found', uses.found === uses.there, JSON.stringify(uses));
for (const what of ['kinds of link the texts say', 'their wordings', 'figures and dates']) {
  check(`${what}: all are found`, rows.get(what).there > 0 && rows.get(what).found === rows.get(what).there, JSON.stringify(rows.get(what)));
}
check('nothing is left', table.at(-1).endsWith('every one is found through the index'), table.at(-1));

// asked by name, one by one: every entry of the grammar a person could type, and every 20th word
const asked = files.filter(([name], i) => !/^[dto]:/.test(name) && (name[0] !== 's' || i % 20 === 0));
const answers = run(['serve'], asked.map(([name]) => 'index\t' + name + '\n').join('')).split('\n.\n');
const lost = asked.filter(([name, kept], i) => !answers[i].startsWith(name + '\n  is ') || !answers[i].includes('\n  kept in    ' + kept + '\n'));
check(`asked by its name, each of ${asked.length} entries says what it is and where it is kept`, lost.length === 0, `${lost.length} do not: ${lost.slice(0, 5)}`);
rmSync(store, { recursive: true });
process.exit(failed);
