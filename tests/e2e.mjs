// E2E for the libgit2 git store inside the wasm module: stream documents in, read them back, and cross-check the
// repository with the real `git` CLI. Uses FineWeb-Edu docs from tests/data/fineweb-edu (node tests/fetch-fineweb.mjs)
// plus built-in documents so it also runs offline.
import assert from 'node:assert/strict';
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { dirname } from 'node:path';
import { tmpdir } from 'node:os';
import { spawnSync } from 'node:child_process';
import { loadMeaning } from '../meaning.js';

if (!existsSync('meaning-core.wasm')) { console.log('skip e2e: meaning-core.wasm missing (run ./build.sh)'); process.exit(0); }
const module = new URL('../meaning-core.mjs', import.meta.url).href;
const dir = new URL('./data/fineweb-edu/', import.meta.url);
const docs = existsSync(dir) ? readdirSync(dir).filter(f => f.endsWith('.txt')).sort().map(f => [f, readFileSync(new URL(f, dir), 'utf8')]) : [];
console.log(`e2e: ${docs.length} fineweb-edu documents`);
docs.push(['builtin-a', 'Author: Ana Ray\nDate: 2025-03-01\nService Alpha depends on Service Beta. We decided to use Postgres because it is reliable.']);
docs.push(['builtin-utf8', 'Café Münster decided to use Zürich-Server — naïve “quotes” and 日本語 テキスト. 😀 Emoji here too.']);
const A = docs.length - 2;   // index of builtin-a
let n = 0;
const t = async (name, fn) => { await fn(); n++; console.log('ok', name); };

const repo = mkdtempSync(`${tmpdir()}/meaning-e2e-`);
const open = async files => (await loadMeaning({ module })).openStore({ files });
const toDisk = files => { for (const f of files) { mkdirSync(dirname(`${repo}/${f.path}`), { recursive: true }); writeFileSync(`${repo}/${f.path}`, f.data); } };
const fromDisk = (d = repo, rel = '') => readdirSync(d, { withFileTypes: true }).flatMap(e => e.isDirectory() ? fromDisk(`${d}/${e.name}`, `${rel}${e.name}/`) : [{ path: rel + e.name, data: readFileSync(`${d}/${e.name}`) }]);
const collect = async it => { const o = []; for await (const x of it) o.push(x); return o; };
const gitIn = (dir, ...a) => { const r = spawnSync('git', ['-C', dir, '-c', 'user.name=e2e', '-c', 'user.email=e2e@localhost', ...a]); assert.equal(r.status, 0, r.stderr.toString()); return r.stdout.toString().trim(); };
const git = (...a) => gitIn(repo, ...a);
// The store names a ref's files by hash(ref) from src/meaning.cpp: FNV-1a 64 with its offset basis 1469598103934665603.
const fnv = s => { let h = 1469598103934665603n; for (const b of new TextEncoder().encode(s)) h = ((h ^ BigInt(b)) * 0x100000001b3n) & 0xffffffffffffffffn; return h.toString(16).padStart(16, '0'); };
try {
  let store = await open(fromDisk());
  await t('put every document, then identical re-put is unchanged', async () => {
    for (const [ref, text] of docs) assert.match(await store.put(ref, text), /^[0-9a-f]{40}$/, ref);
    for (const [ref, text] of docs) assert.equal(await store.put(ref, text), 'unchanged', ref);
  });
  await t('streaming put (ReadableStream, split multi-byte chars) equals string put', async () => {
    const text = docs[docs.length - 1][1], bytes = new TextEncoder().encode(text);
    const stream = new ReadableStream({ start(c) { for (let i = 0; i < bytes.length; i += 7) c.enqueue(bytes.subarray(i, i + 7)); c.close(); } });
    assert.equal(await store.put('builtin-utf8', stream), 'unchanged');
    async function* gen() { for (let i = 0; i < text.length; i += 5) yield text.slice(i, i + 5); }
    assert.equal(await store.put('builtin-utf8', gen()), 'unchanged');
  });
  await t('second version of a source is a new commit and shows in log', async () => {
    const revised = docs[A][1] + ' Policy X supersedes Policy Y.';
    assert.match(await store.put('builtin-a', revised), /^[0-9a-f]{40}$/);
    const versions = await collect(store.log('builtin-a'));
    assert.equal(versions.length, 2);
    assert.ok((await store.get('builtin-a')).relationships.some(x => x.predicate === 'supersedes'));
    assert.equal(await store.get('missing'), null);
  });
  await t('list is an async stream of the latest record per source', async () => {
    const items = await collect(store.list());
    assert.equal(items.length, docs.length);
    assert.deepEqual(items.map(i => i.source.ref).sort(), docs.map(d => d[0]).sort());
  });
  await t('concurrent puts are serialized safely', async () => {
    const refs = ['c1', 'c2', 'c3', 'c4'];
    const out = await Promise.all(refs.map(r => store.put(r, `Service ${r} depends on Service Z.`)));
    assert.ok(out.every(o => /^[0-9a-f]{40}$/.test(o)));
    assert.equal((await collect(store.list())).length, docs.length + refs.length);
  });
  await t('iterator abandoned early releases the store', async () => {
    for await (const _ of store.list()) break;
    assert.ok(await store.get('builtin-a'));
  });
  const files = await store.exportFiles();
  await store.close();
  toDisk(files);
  await t('real git CLI reads the repository written by the wasm libgit2', async () => {
    git('fsck', '--strict');
    const commits = +git('rev-list', '--count', 'HEAD');
    assert.equal(commits, docs.length + 1 + 4);
    assert.match(git('log', '--format=%s', '-1', '--grep', '^meaning: builtin-a$'), /^meaning: builtin-a$/);
    assert.equal(git('ls-tree', '--name-only', 'HEAD').split('\n').length, 2 * (docs.length + 4)); // <h>.json + <h>.src per source
    assert.equal(git('show', `HEAD:${fnv('builtin-a')}.src`), docs[A][1] + ' Policy X supersedes Policy Y.'); // the raw source, readable with git
  });
  await t('a fresh wasm instance reopens a repository restored from files', async () => {
    store = await open(fromDisk());
    assert.equal((await collect(store.log('builtin-a'))).length, 2);
    assert.equal(await store.put('builtin-a', docs[A][1] + ' Policy X supersedes Policy Y.'), 'unchanged');
    await store.close();
  });
  await t('log lists versions of refs with trailing whitespace or newlines', async () => {
    const s = await open([]);
    for (const ref of ['note ', 'two\nlines', 'tab\t']) {
      await s.put(ref, 'Alpha Service depends on Beta Service.'); await s.put(ref, 'Alpha Service depends on Gamma Service.');
      assert.equal((await collect(s.log(ref))).length, 2, JSON.stringify(ref));
    }
    assert.equal((await collect(s.log('note'))).length, 0); // a different ref
    await s.close();
  });
  await t('large strings and binary sources keep every character', async () => {
    const s = await open([]), m = await loadMeaning({ module });
    const big = 'a'.repeat(65535) + '😀 Zed Service is ready.'; // surrogate pair straddles the 64K chunk boundary
    await s.put('big', big);
    assert.equal((await s.get('big')).source.hash, m.analyze(big, 'big').source.hash);
    const bytes = new TextEncoder().encode('Café Service uses Zürich DB.');
    await s.put('ab', bytes.buffer);
    assert.equal(await s.put('ab', new DataView(bytes.buffer)), 'unchanged');
    assert.equal((await s.get('ab')).source.hash, m.analyze('Café Service uses Zürich DB.', 'ab').source.hash);
    await s.close();
  });
  await t('store and reasoner share one module: reasonLoad after store calls (as the page does)', async () => {
    const m = await loadMeaning({ module }), s = await m.openStore();
    await s.put('a', 'Checkout Service depends on Payment Gateway.'); await s.put('b', 'Payment Gateway depends on Ledger DB.');
    await s.reanalyze(); await s.source('a');
    assert.equal((await m.reasonLoad(s)).sources, 2);
    assert.deepEqual(m.reason('impact', 'Ledger DB', '5').map(r => r.entity), ['Payment Gateway', 'Checkout Service']);
    await s.close();
  });
  await t('reasonLoad replays version history: a reload reasons exactly like the session that stored the sources', async () => {
    const m = await loadMeaning({ module }), s = await m.openStore();
    // What the page does on Store: put, then add the stored record with the version's commit and time.
    const commit = async (r, text) => {
      const c = await s.put(r, text);
      if (c !== 'unchanged') { let time = 0; for await (const v of s.log(r)) { time = v.time; break; } m.reason('add', c, time, JSON.stringify(await s.get(r))); }
    };
    const refs = ['arch', 'ops', 'plan'];
    await commit('arch', 'Checkout Svc depends on Payment Gateway. Latency of Checkout Svc is 200 ms.');
    await commit('ops', 'Latency of Checkout Service is 450 ms. Ledger DB blocks Archive Job.');
    await commit('arch', 'Checkout Service depends on Payment Gateway. Payment Gateway depends on Ledger DB. Latency of Checkout Service is 200 ms.');
    await commit('plan', 'Payment Gateway supersedes Legacy Billing. We decided to use Ledger DB because it is reliable.');
    await commit('ops', 'Latency of Checkout Service is 450 ms. Ledger DB blocks Archive Job.');  // unchanged: no version
    await commit('ops', 'Latency of Checkout Service is 300 ms.');
    await commit('arch', 'Checkout Service depends on Payment Gateway. Payment Gateway depends on Ledger DB.');
    const snapshot = mm => ({
      stats: mm.reason('stats'), conflicts: mm.reason('conflicts'), supersessions: mm.reason('supersessions'),
      history: refs.map(r => mm.reason('history', r)), everything: mm.reason('query', '', '', '', '', '', '', '1'),
      changed: mm.reason('ask', 'What changed in Checkout Service?'), impact: mm.reason('impact', 'Ledger DB', '5'),
    });
    const session = snapshot(m);
    assert.equal(session.history[0].length, 3); assert.match(session.changed.answer, /removed \[Latency of Checkout Service is 200 ms\.\]/);
    assert.equal((await m.reasonLoad(s)).sources, 3);
    assert.deepEqual(snapshot(m), session);                                        // reload in the same module
    for (const [i, r] of refs.entries())                                           // versions are the store's versions
      assert.deepEqual(session.history[i].map(v => v.commit), (await collect(s.log(r))).map(v => v.commit).reverse());
    const files = await s.exportFiles(); await s.close();
    const m2 = await loadMeaning({ module }), s2 = await m2.openStore({ files });
    await m2.reasonLoad(s2);
    assert.deepEqual(snapshot(m2), session);                                       // and in a fresh module, as after a page reload
    await assert.rejects(m.reasonLoad(s2), /not opened by this module/);
    await s2.close();
    const m3 = await loadMeaning({ module }), empty = await m3.openStore();
    assert.equal((await m3.reasonLoad(empty)).facts, 0);
    await empty.close();
  });
  await t('raw sources are kept: unchanged source is unchanged, reanalyze makes no versions', async () => {
    const s = await open([]);
    const v1 = 'Alpha Service depends on Beta Service.', v2 = 'Alpha Service depends on Gamma Service.', nul = 'A uses B.\0C uses D.';
    await s.put('doc', v1); await s.put('doc', v2); await s.put('nul', nul);
    assert.equal(await s.source('doc'), v2); assert.equal(await s.source('nul'), nul); assert.equal(await s.source('missing'), null);
    assert.equal(await s.reanalyze(), 'unchanged'); assert.equal(await s.reanalyze('doc'), 'unchanged');
    await assert.rejects(s.reanalyze('missing'), /no stored source/);
    assert.equal((await collect(s.log('doc'))).length, 2);
    assert.equal((await collect(s.list())).length, 2); // .src files are not records
    await s.close();
  });
  await t('a repository from before sources were kept: same source backfills, reanalyze upgrades, versions unchanged', async () => {
    const old = mkdtempSync(`${tmpdir()}/meaning-old-`), m = await loadMeaning({ module });
    try {
      // What an older analyzer stored: a record only (no .src), without source.analyzer and with different entities.
      const text = 'Ledger DB blocks Archive Job.', rec = m.analyze(text, 'old');
      delete rec.source.analyzer; rec.entities.unshift('The Ledger'); rec.claims[0].claim = 'Claim worded by the old analyzer.';
      gitIn(old, 'init', '-q'); writeFileSync(`${old}/${fnv('old')}.json`, JSON.stringify(rec));
      gitIn(old, 'add', '-A'); gitIn(old, 'commit', '-q', '-m', 'meaning: old');
      const s = await m.openStore({ files: fromDisk(old) });
      assert.equal((await collect(s.log('old'))).length, 1); assert.equal(await s.source('old'), null);
      assert.equal(await s.put('old', text), 'unchanged');                       // same source: no new version...
      assert.equal(await s.source('old'), text);                                  // ...but the source is now kept
      assert.deepEqual(await s.get('old'), rec);                                  // and the old analysis is untouched
      assert.match(await s.reanalyze(), /^[0-9a-f]{40}$/);
      assert.deepEqual(await s.get('old'), m.analyze(text, 'old'));               // now from this analyzer
      assert.equal((await collect(s.log('old'))).length, 1);                      // re-analysis is not a version
      assert.match(await s.put('old', text + ' Archive Job uses Ledger DB.'), /^[0-9a-f]{40}$/);
      assert.equal((await collect(s.log('old'))).length, 2);
      // Replayed history: two versions; the first as last analyzed (re-analysis included), the current one as stored now.
      await m.reasonLoad(s);
      const h = m.reason('history', 'old'), cur = m.reason('query', '', '', '', '', '', '', '');
      assert.equal(h.length, 2);
      assert.ok(!JSON.stringify(h).includes('old analyzer'));
      assert.deepEqual(cur.facts.map(f => f.id).sort(), (await s.get('old')).claims.map(c => c.id).sort());
      const files = await s.exportFiles(); await s.close();
      rmSync(old, { recursive: true, force: true }); mkdirSync(old);
      for (const f of files) { mkdirSync(dirname(`${old}/${f.path}`), { recursive: true }); writeFileSync(`${old}/${f.path}`, f.data); }
      gitIn(old, 'fsck', '--strict');
      assert.deepEqual(gitIn(old, 'log', '--format=%s').split('\n'), ['meaning: old', 'meaning: reanalyze all sources', 'meaning: old (stored source)', 'meaning: old']);
    } finally { rmSync(old, { recursive: true, force: true }); }
  });
  console.log(`${n} e2e tests passed`);
} finally { rmSync(repo, { recursive: true, force: true }); }
