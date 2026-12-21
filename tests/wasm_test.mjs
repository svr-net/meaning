// The engine's WebAssembly library under Node.js, through meaning.js as the page calls it: a source streamed in pieces,
// every answer, branches, a file exported and put back, and a damaged one refused.
//   node tests/wasm_test.mjs DIR      (DIR holds meaning-core.js and meaning-core.wasm)
import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { resolve } from 'node:path';
import { loadMeaning } from '../meaning.js';

const dir = resolve(process.argv[2] || 'build/wasm') + '/';
let failed = 0;
const check = (what, ok, why = '') => { console.log((ok ? 'ok ' : 'FAIL ') + what + (ok ? '' : ': ' + why)); if (!ok) failed = 1; };
const has = (what, text, part) => check(what, text.includes(part), JSON.stringify(text));

const meaning = await loadMeaning({ base: dir, persist: null });
has('version', meaning.version(), 'meaning 4.8.0');
const world = readFileSync('tests/texts/world.txt');
const sha = createHash('sha1').update(world).digest('hex');
// in pieces of 100 bytes, as a stream would come
async function* chunks() { for (let at = 0; at < world.length; at += 100) yield world.subarray(at, at + 100); }
has('put', await meaning.put('main', chunks()), 'sha1 ' + sha);
has('sources: the SHA-1 of the text', meaning.sources('main'), sha);
let fed = 0;
await meaning.put('progress', world, { progress: n => { fed = n; } });
check('put reports the bytes it fed', fed === world.length, String(fed));
// a text of several parts, put after a first source, its program brought up to date after every part read or only at the
// end: the same file
const long = Buffer.concat(Array.from({ length: Math.ceil(300000 / world.length) }, (_, i) => Buffer.from(i + '. ' + world)));
await meaning.put('folded', readFileSync('tests/texts/second.txt'));
await meaning.put('unfolded', readFileSync('tests/texts/second.txt'));
await meaning.put('folded', long, { fold: 1 });
await meaning.put('unfolded', long);
check('a reading brought up to date as it goes gives the same program', meaning.verify('folded') === meaning.verify('unfolded'),
      meaning.verify('folded') + ' against ' + meaning.verify('unfolded'));
for (const b of ['progress', 'folded', 'unfolded']) await meaning.deleteBranch(b);
has('facts', meaning.facts('main'), 'poodle is_a dog');
check('facts: no text', !meaning.facts('main').includes('Remarkably'));
has('ask: follows', meaning.ask('main', 'Marie Curie'), 'Marie Curie born_in Poland');
has('ask: is', meaning.ask('main', 'poodle'), 'is         dog');
has('space: the spheres of a question', meaning.space('main', 'Poland'), '\tPoland\t');
has('space: every name, and the layers', meaning.space('main'), '\nlayers\t');
has('path', meaning.path('main', 'Marie Curie', 'Europe'), 'Poland located_in Europe');
has('impact', meaning.impact('main', 'Poland'), 'Warsaw');
has('findings', meaning.findings('main'), 'placed apart');
has('info', meaning.info('main'), 'facts      ');
has('verify', meaning.verify('main'), 'ok: ');
let threw = '';
try { meaning.ask('main', 'Atlantis'); } catch (e) { threw = e.message; }
has('an unknown name throws', threw, 'no name Atlantis');

// the program read once and kept between questions: the same answer again, after another branch's, and a merge seen
const curie = meaning.ask('main', 'Marie Curie');
check('kept: the same question answers the same again', meaning.ask('main', 'Marie Curie') === curie);
await meaning.put('second', readFileSync('tests/texts/second.txt', 'utf8'));
has('kept: another branch answers from its own program', meaning.ask('second', 'Albert Einstein'), 'Albert Einstein born_in Germany');
check('kept: and the first again from its own', meaning.ask('main', 'Marie Curie') === curie);
threw = '';
try { meaning.ask('main', 'Albert Einstein'); } catch (e) { threw = e.message; }
has('kept: a name of the other branch is not in this one', threw, 'no name Albert Einstein');
has('merge', await meaning.merge('main', 'second'), 'wrote');
has('kept: a merge is seen by the next question', meaning.ask('main', 'Albert Einstein'), 'Albert Einstein born_in Germany');
check('branches', meaning.branches().join(',') === 'main,second', meaning.branches().join(','));
const file = meaning.exportProgram('main');
await meaning.importProgram('copy', file);
check('export and restore', meaning.facts('copy') === meaning.facts('main'));
const bad = file.slice();
bad[bad.length >> 1] ^= 0x40;
threw = '';
try { await meaning.importProgram('bad', bad); } catch (e) { threw = e.message; }
check('a damaged file is refused', /damaged|digest/.test(threw), threw);
await meaning.deleteBranch('copy');
check('delete a branch', !meaning.branches().includes('copy'), meaning.branches().join(','));

// a datasets-server answer, streamed as rows
const answer = JSON.stringify({ rows: [{ row_idx: 0, row: { text: 'A poodle is a dog.' } }, { row_idx: 1, row: { text: 'Warsaw is located in Poland.' } }] });
has('rows', await meaning.put('rows', answer, { rows: true }), 'sha1 ' + createHash('sha1').update('A poodle is a dog.\n\nWarsaw is located in Poland.').digest('hex'));
process.exit(failed);
