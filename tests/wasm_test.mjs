// The engine's WebAssembly library under Node.js, through meaning.js as the page calls it: a source streamed in pieces,
// every answer, branches, a file exported and put back, and a damaged one refused.
//   node tests/wasm_test.mjs DIR      (DIR holds meaning-core.js, meaning-core.wasm, en.grammar.gz, en.words.gz and en.words.sha256)
import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { resolve } from 'node:path';
import { gunzipSync } from 'node:zlib';
import { loadMeaning } from '../meaning.js';

const dir = resolve(process.argv[2] || 'build/wasm') + '/';
let failed = 0;
const check = (what, ok, why = '') => { console.log((ok ? 'ok ' : 'FAIL ') + what + (ok ? '' : ': ' + why)); if (!ok) failed = 1; };
const has = (what, text, part) => check(what, text.includes(part), JSON.stringify(text));
let threw = '';

const meaning = await loadMeaning({ base: dir, persist: null });
has('version', (await meaning.version()), 'meaning 10.7.0, program format 7, reading by the English link grammar');
const world = readFileSync('tests/texts/world.txt');
const sha = createHash('sha1').update(world).digest('hex');
// in pieces of 100 bytes, as a stream would come
async function* chunks() { for (let at = 0; at < world.length; at += 100) yield world.subarray(at, at + 100); }
has('put', await meaning.put('main', chunks()), 'sha1 ' + sha);
has('sources: the SHA-1 of the text', (await meaning.sources('main')), sha);
const wordsSha = readFileSync(dir + 'en.words.sha256', 'utf8').trim();
check('the words are what their name says', wordsSha === createHash('sha256').update(gunzipSync(readFileSync(dir + 'en.words.gz'))).digest('hex'), wordsSha);
has('sources: the SHA-256 of the words that read it', (await meaning.sources('main')), sha + '\t' + world.length + '\t' + wordsSha);
has('info: the words that read the sources', (await meaning.info('main')), 'read by    ' + wordsSha + ' (1 source)');
has('index: every part of it is found', (await meaning.index('main')), 'every one is found through the index');
has('index: a link is kept in Conforma', (await meaning.index('main', 'MV')), 'u:MV\n  is         a link of the grammar\n  kept in    Conforma\n');
has('index: a stem is kept in the store', (await meaning.index('main', 'poodle')), 's:poodle\n  is         a stem, a form of one or a name\n  kept in    the store\n');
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
check('a reading brought up to date as it goes gives the same program', (await meaning.verify('folded')) === (await meaning.verify('unfolded')),
      (await meaning.verify('folded')) + ' against ' + (await meaning.verify('unfolded')));
// in sections: the same facts and answers as in one file, and the branch as one file and back
const lines = async b => (await meaning.facts(b, 1e6)).split('\n').sort().join('\n');
const regions = Buffer.from(Array.from({ length: 600 }, (_, i) => JSON.stringify({ text: `Region${i + 1} is part of Region${Math.floor((i + 1) / 7)}. Region${i + 1} exports wheat.` })).join('\n'));
await meaning.put('one', regions, { rows: true });
has('sections: told what was written', await meaning.put('cut', regions, { rows: true, section: 100 }), ' sections of ');
check('sections: the same facts as in one file', (await lines('cut')) === (await lines('one')));
for (const name of ['Region7', 'wheat']) check('sections: ask ' + name + ' as of one file', (await meaning.ask('cut', name, 50)) === (await meaning.ask('one', name, 50)));
// no question waits for the links between near neighbours, and an answer is the same before and after they are made
const early = await meaning.like('one', 'Region7');
has('like: before the links are made', early, 'both: ');
await new Promise(ok => setTimeout(ok, 1000));
check('like: the same after', (await meaning.like('one', 'Region7')) === early);
await meaning.importProgram('again', await meaning.exportProgram('cut'));
check('sections: exported and imported', (await meaning.verify('again')) === (await meaning.verify('cut')));
for (const b of ['progress', 'folded', 'unfolded', 'one', 'cut', 'again']) await meaning.deleteBranch(b);
has('facts', (await meaning.facts('main')), 'poodle be dog');
check('facts: no text', !(await meaning.facts('main')).includes('Remarkably'));
has('ask: follows', (await meaning.ask('main', 'poodle')), 'poodle be animal');
has('ask: is', (await meaning.ask('main', 'poodle')), 'is         dog');
has('space: the spheres of a question', (await meaning.space('main', 'mammal')), '\tmammal\t');
has('space: every name, and how many entries and edges the space holds', (await meaning.space('main')), '\nentries\t');
has('path', (await meaning.path('main', 'Marie Curie', 'Europe')), 'Poland be located in Europe');
has('like', (await meaning.like('main', 'dog')), 'both: be mammal');
has('impact', (await meaning.impact('main', 'Poland')), 'Warsaw');
has('find: who', (await meaning.find('main', '?', 'is born in', 'Warsaw')), 'Marie Curie be born in Warsaw');
has('find: a stretch of years', (await meaning.find('main', '', 'born in', '1860..1870')), 'Marie Curie be born in 1867');
has('space: the kinds of link', (await meaning.space('main', 'mammal')), '\tkind of link\t');
has('findings', (await meaning.findings('main')), 'denied, yet follows\tshark not be mammal');
has('info', (await meaning.info('main')), 'facts      ');
has('verify', (await meaning.verify('main')), 'ok: ');
threw = '';
try { await meaning.ask('nothing', 'poodle'); } catch (e) { threw = e.message; }
check('a branch nothing was put into says so, in plain words', threw === 'no program at /store/nothing.meaning yet: put a text or a file into its branch first', JSON.stringify(threw));

// The engine's kernels on the math backend the host chose (Conforma's chains, each taking the first of its levels that is
// there): the level is named, and the program file and the answers are the CPU's. The QPU's circuit gives a dot product
// digits of its own, so the space it stores differs in its last digits: its facts and its answers are the CPU's.
const levels = { shared: 'shared', gpu: 'gpu simulated on the CPU', qpu: 'qpu simulated on the gpu simulated on the CPU' };
has('math: the CPU when the host chose none', (await meaning.version()), 'math cpu');
for (const [math, level] of Object.entries(levels)) {
  const on = await loadMeaning({ base: dir, persist: null, math });
  has('math ' + math + ': the level that ran', (await on.version()), 'math ' + level);
  await on.put('main', world);
  if (math === 'qpu') check('math qpu: the facts are the CPU\'s', (await on.facts('main', 100000)) === (await meaning.facts('main', 100000)));
  else check('math ' + math + ': the same program file', Buffer.compare(Buffer.from((await on.exportProgram('main'))), Buffer.from((await meaning.exportProgram('main')))) === 0);
  for (const name of ['Marie Curie', 'poodle', 'mammal', 'dog']) {
    const answer = (await on.ask('main', name, 100));
    check('math ' + math + ': ask ' + name + ' as on the CPU', answer === (await meaning.ask('main', name, 100)), answer);
  }
  check('math ' + math + ': findings as on the CPU', (await on.findings('main', 1000)) === (await meaning.findings('main', 1000)), (await on.findings('main', 1000)));
}
threw = '';
try { await loadMeaning({ base: dir, persist: null, math: 'nowhere' }); } catch (e) { threw = e.message; }
has('math: a backend that is not there is refused', threw, 'no math backend named `nowhere`');
threw = '';
try { (await meaning.ask('main', 'Atlantis')); } catch (e) { threw = e.message; }
has('an unknown name throws', threw, 'no name Atlantis');

// the program read once and kept between questions: the same answer again, after another branch's, and a merge seen
const curie = (await meaning.ask('main', 'Marie Curie'));
check('kept: the same question answers the same again', (await meaning.ask('main', 'Marie Curie')) === curie);
await meaning.put('second', readFileSync('tests/texts/second.txt', 'utf8'));
has('kept: another branch answers from its own program', (await meaning.ask('second', 'Albert Einstein')), 'Albert Einstein be born in Ulm');
check('kept: and the first again from its own', (await meaning.ask('main', 'Marie Curie')) === curie);
threw = '';
try { (await meaning.ask('main', 'Albert Einstein')); } catch (e) { threw = e.message; }
has('kept: a name of the other branch is not in this one', threw, 'no name Albert Einstein');
has('merge', await meaning.merge('main', 'second'), 'wrote');
has('kept: a merge is seen by the next question', (await meaning.ask('main', 'Albert Einstein')), 'Albert Einstein be born in Ulm');
check('branches', (await meaning.branches()).join(',') === 'main,second', (await meaning.branches()).join(','));
const file = (await meaning.exportProgram('main'));
await meaning.importProgram('copy', file);
check('export and restore', (await meaning.facts('copy')) === (await meaning.facts('main')));
const bad = file.slice();
bad[bad.length >> 1] ^= 0x40;
threw = '';
try { await meaning.importProgram('bad', bad); } catch (e) { threw = e.message; }
check('a damaged file is refused', /damaged|digest/.test(threw), threw);
await meaning.deleteBranch('copy');
check('delete a branch', !(await meaning.branches()).includes('copy'), (await meaning.branches()).join(','));

// a datasets-server answer, streamed as rows
const answer = JSON.stringify({ rows: [{ row_idx: 0, row: { text: 'A poodle is a dog.' } }, { row_idx: 1, row: { text: 'Warsaw is located in Poland.' } }] });
// texts that are rows, each telling what it means by a word: the same program, and the same answers, however the rows are fed
const rows = [['A neuron is a cell. A cell sends signals.'], ['A cell is a phone. A phone is a device.'], ['A phone is a machine. ' + 'The house has a wall. '.repeat(8000) + 'A dog is a pet.']]
  .map(([text]) => JSON.stringify({ text }) + '\n').join('');
await meaning.put('texts', rows, { rows: true });
await meaning.put('texts-folded', rows, { rows: true, fold: 1 });
check('rows: the same program however it is brought up to date', (await meaning.verify('texts')) === (await meaning.verify('texts-folded')),
      (await meaning.verify('texts')) + ' against ' + (await meaning.verify('texts-folded')));
const neuron = await meaning.ask('texts', 'neuron');
has('rows: what takes two texts is told apart', neuron, 'across texts, if the name in brackets means the same in both\n    neuron be phone, by way of [cell]\n    neuron be device, by way of [cell], phone\n    ... 1 more, if several names do');
check('rows: and does not follow', !neuron.includes('\n  follows\n'), neuron);
has('rows', await meaning.put('rows', answer, { rows: true }), 'sha1 ' + createHash('sha1').update('A poodle is a dog.\n\nWarsaw is located in Poland.').digest('hex'));
process.exit(failed);
