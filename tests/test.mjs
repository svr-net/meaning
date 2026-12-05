// Run: node tests/test.mjs   (uses meaning-core.wasm if present, and the native CLI build/meaning if present)
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
import { loadMeaning } from '../meaning.js';

const backends = {};
if (existsSync('meaning-core.wasm')) backends.wasm = (await loadMeaning({ module: new URL('../meaning-core.mjs', import.meta.url).href })).analyze;
if (existsSync('build/meaning')) backends.native = (t, ref = '') => JSON.parse(spawnSync('build/meaning', [ref], { input: t }).stdout.toString());
assert.ok(Object.keys(backends).length, 'no backend: build meaning-core.wasm (./build.sh) or build/meaning (make test)');

const DOC = `Skip to content
Author: Ana Ray
Date: 2025-03-01
Service Alpha depends on Service Beta. We decided to use Postgres because it is reliable. Latency is 250 under load. However, the figure is estimated.
Policy X supersedes Policy Y.
`;
let n = 0;
const t = (name, fn) => { fn(); n++; console.log('ok', name); };

for (const [bn, analyze] of Object.entries(backends)) {
  const r = analyze(DOC, 'doc1');
  t(`${bn}: format and context`, () => {
    assert.equal(r.source.format, 'text'); assert.equal(r.source.author, 'Ana Ray');
    assert.equal(r.source.applies, '2025-03-01'); assert.equal(r.source.boilerplate_removed, 1);
  });
  t(`${bn}: relationships`, () => {
    const p = r.relationships.map(x => `${x.subject}|${x.predicate}|${x.object}`);
    assert.ok(p.includes('Service Alpha|depends_on|Service Beta')); assert.ok(p.includes('Policy X|supersedes|Policy Y'));
  });
  t(`${bn}: decision, caveat, warning`, () => {
    assert.match(r.decisions[0].claim, /Postgres/); assert.match(r.caveats[0].claim, /estimated/);
    assert.deepEqual(r.warnings[0].values, ['250']);
  });
  t(`${bn}: provenance`, () => {
    for (const c of [...r.claims, ...r.decisions, ...r.caveats]) { assert.equal(c.provenance.source_ref, 'doc1'); assert.ok(c.provenance.line >= 1); }
  });
  t(`${bn}: formats`, () => {
    assert.equal(analyze('{"a":1}').source.format, 'json');
    assert.equal(analyze('a,b\n1,2\n3,4').source.format, 'table');
    assert.equal(analyze('2025-01-01 INFO start\n2025-01-02 WARN x').source.format, 'log');
    assert.equal(analyze('   ').source.format, 'empty');
  });
  t(`${bn}: quotes escaped / valid JSON`, () => assert.equal(analyze('He said "hi" \\ there.\n').claims[0].claim, 'He said "hi" \\ there.'));
  t(`${bn}: dedupe`, () => assert.equal(analyze('Same thing here. Same thing here.').claims.length, 1));
}

console.log(n, 'tests passed');
