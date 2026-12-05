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
  await t('every stored record follows schema 2: canonical entities, modality, scope, typed relations, exact provenance', async () => {
    const analyzer = (await loadMeaning({ module })).analyze('x').source.analyzer;
    const ID = /^[\p{L}\p{N}]+(?:\.[\p{L}\p{N}]+)*(?:-[\p{L}\p{N}]+(?:\.[\p{L}\p{N}]+)*)*$/u;
    const TYPES = new Set(['service', 'api', 'datastore', 'cache', 'queue', 'job', 'application', 'team', 'policy', 'infrastructure', 'system', 'model', 'process', 'library', 'unknown']);
    const MODALITY = new Set(['observed', 'decided', 'proposal', 'hypothetical', 'rule', 'caveat']);
    const SCOPE = new Set(['time_window', 'region', 'environment', 'population', 'condition']);
    const PREDS = new Set(['depends_on', 'blocks', 'mitigates', 'supersedes', 'constrains', 'contradicts', 'measures', 'part_of', 'uses', 'owns', 'calls']);
    let statements = 0;
    for (const r of await collect(store.list())) {  // (the iterator holds the store: read sources after it is done)
      const ref = r.source.ref, src = Buffer.from(await store.source(ref));
      assert.equal(r.source.analyzer, analyzer, ref); assert.equal(r.source.schema_version, '2', ref);
      const ids = r.entities.map(e => e.id);
      assert.deepEqual(ids, [...new Set(ids)].sort(), `${ref}: entity ids unique and sorted`);
      for (const e of r.entities) {
        assert.match(e.id, ID, ref); assert.ok(TYPES.has(e.type), `${ref}: type ${e.type}`);
        assert.ok(e.name && e.aliases.length >= 1, ref);
      }
      const span = p => src.subarray(p.offset, p.offset + p.length).toString().replace(/\s+/g, ' ');
      for (const c of [...r.claims, ...r.decisions, ...r.caveats]) {
        statements++;
        assert.ok(MODALITY.has(c.modality), `${ref}: modality ${c.modality}`);
        assert.ok(Object.keys(c.scope).every(k => SCOPE.has(k) && c.scope[k]), `${ref}: scope ${JSON.stringify(c.scope)}`);
        assert.ok(c.entity_ids.every(i => ids.includes(i)), `${ref}: ${c.entity_ids}`);
        assert.equal(c.tags.length, c.entity_ids.length, ref);
        assert.equal(span(c.provenance), c.claim, `${ref}: provenance of ${c.claim}`);
      }
      for (const x of r.relationships) {
        assert.ok(PREDS.has(x.predicate), `${ref}: ${x.predicate}`); assert.ok([1, 0.6, 0.5].includes(x.weight), ref);
        assert.ok(['forward', 'reverse'].includes(x.direction), ref); assert.ok(MODALITY.has(x.modality), ref);
        assert.ok(ids.includes(x.subject_id) && ids.includes(x.object_id), `${ref}: ${x.subject_id} -> ${x.object_id}`);
        assert.ok(span(x.provenance).length > 0, ref);
      }
    }
    assert.ok(statements > docs.length, `${statements} statements`);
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
    const stored = [];  // every version as the session added it: [ref, commit, record]
    const commit = async (r, text) => {
      const c = await s.put(r, text);
      if (c !== 'unchanged') {
        let time = 0; for await (const v of s.log(r)) { time = v.time; break; }
        const rec = await s.get(r);
        m.reason('add', c, time, JSON.stringify(rec)); stored.push([r, c, rec]);
      }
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
      report: mm.reason('impact.report', 'Ledger DB', '5'), diffs: stored.map(([, c], i) => mm.reason('diff', i ? stored[i - 1][1] : '', c)),
      qualified: mm.reason('query', '', '', '', '', '', '', '').facts.map(f => mm.reason('qualify', f.id)),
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
    // Each commit changed one source, so the knowledge diff across it is that source's record diff (semdiff of its versions).
    const brief = d => ({ added: d.added_claims.map(c => c.text), removed: d.removed_claims.map(c => c.text),
      modified: d.modified_claims.map(x => [x.before.text, x.after.text, x.changes.map(c => c.field)]),
      relations: [...d.added_relations.map(r => `+${r.subject} ${r.predicate} ${r.object}`), ...d.removed_relations.map(r => `-${r.subject} ${r.predicate} ${r.object}`)] });
    stored.forEach(([r, c, rec], i) => {
      const prev = stored.slice(0, i).findLast(x => x[0] === r);
      const sem = m2.reason('semdiff', prev ? JSON.stringify(prev[2]) : JSON.stringify({ ...rec, source: { ...rec.source, hash: '' }, claims: [], decisions: [], caveats: [], relationships: [], entities: [] }), JSON.stringify(rec));
      assert.equal(sem.cause, 'source_edit', `${r}@${c}`);
      assert.deepEqual(session.diffs[i].sources_changed, [r]);
      assert.deepEqual(brief(session.diffs[i]), brief(sem), `${r}@${c}`);
    });
    const latency = session.diffs.find(d => d.modified_claims.length)?.modified_claims[0];
    assert.ok(latency, 'a figure changed between versions');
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
      // What re-analysis changed is told apart from a source edit: same source hash, another analyzer.
      const re = m.reason('semdiff', JSON.stringify(rec), JSON.stringify(await s.get('old')));
      assert.equal(re.cause, 'reanalysis'); assert.deepEqual(re.analyzer, { from: '', to: rec.source.schema_version && m.analyze('x').source.analyzer });
      assert.deepEqual(re.removed_claims.map(c => c.text), ['Claim worded by the old analyzer.']);
      assert.deepEqual(re.added_claims.map(c => c.text), [text]);
      assert.deepEqual(re.removed_entities, ['the-ledger']); assert.equal(re.added_relations.length + re.removed_relations.length, 0);
      const before = await s.get('old');
      assert.equal((await collect(s.log('old'))).length, 1);                      // re-analysis is not a version
      assert.match(await s.put('old', text + ' Archive Job uses Ledger DB.'), /^[0-9a-f]{40}$/);
      assert.equal((await collect(s.log('old'))).length, 2);
      const edit = m.reason('semdiff', JSON.stringify(before), JSON.stringify(await s.get('old')));
      assert.equal(edit.cause, 'source_edit'); assert.deepEqual(edit.added_relations.map(r => `${r.subject} ${r.predicate} ${r.object}`), ['Archive Job uses Ledger DB']);
      assert.equal(edit.removed_claims.length, 0);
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
  // Reasoning over a real corpus: a small versioned engineering knowledge base (dependencies, a measurement, a caveat, a rule,
  // scoped and updated figures, an owner change, a cycle) plus every FineWeb-Edu document. One script of ops is run in the
  // wasm module and, when built, in the native CLI: both must answer every op identically, and the answers must hold the
  // invariants each op promises.
  const ENG = [
    ['arch', 'c1', 1736500000, 'Date: 2025-01-10\nCheckout Service depends on Payment Gateway. Payment Gateway depends on Ledger DB. Reporting Job depends on Ledger DB. ' +
      'Latency of Checkout Service is 200 ms. Retention Policy constrains Ledger DB. Metrics Pipeline measures Checkout Service.'],
    ['ops', 'c2', 1739200000, 'Date: 2025-02-10\nLatency of Checkout Service is 450 ms. However, the Metrics Pipeline baseline is skewed. Ledger DB blocks Archive Job. ' +
      'Error rate of Payment Gateway is 2% in EU. Error rate of Payment Gateway is 5% in US.'],
    ['plan', 'c3', 1740800000, 'Date: 2025-03-01\nPayment Gateway supersedes Legacy Billing. We will migrate Ledger DB in Q3. Checkout Service must not exceed 300 ms. Team Alpha owns Checkout Service.'],
    ['arch', 'c4', 1743500000, 'Date: 2025-04-01\nCheckout Service depends on Payment Gateway. Payment Gateway reportedly depends on Ledger DB. Ledger DB depends on Checkout Service. ' +
      'Latency of Checkout Service is now 250 ms. Metrics Pipeline measures Checkout Service.'],
    ['org', 'c5', 1746100000, 'Date: 2025-05-01\nTeam Beta owns Checkout Service.'],
  ];
  const ingests = [...ENG, ...docs.slice(0, A).map(([ref, text], i) => [ref, `f${i}`, 1750000000 + i, text])].map(d => ['ingest', ...d]);
  const native = existsSync('build/meaning');
  const runNative = steps => {
    const esc = x => String(x).replace(/\\/g, '\\\\').replace(/\n/g, '\\n');
    const r = spawnSync('build/meaning', ['--reason'], { input: [['reset'], ...steps].map(x => x.map(esc).join('\t')).join('\n') + '\n', maxBuffer: 1 << 28 });
    return r.stdout.toString().trim().split('\n').slice(1).map(l => JSON.parse(l));
  };
  const mr = await loadMeaning({ module });
  const runWasm = steps => (mr.reason('reset'), steps.map(([op, ...a]) => mr.reason(op, ...a)));
  const base = runWasm([...ingests, ['stats'], ['query', '', '', '', '', '', '', '']]);
  const { entities } = base.at(-2), current = base.at(-1).facts;
  const queries = [['stats'], ['conflicts'], ['supersessions'], ['supersessions', '30', '2025-06-01'], ['history', 'arch'],
    ['diff', '', 'c1'], ['diff', 'c1', 'c4'], ['diff', 'c3', 'now'], ['diff', '', 'now'], ['diff', 'c2', 'c2'],
    ...entities.flatMap(e => [['impact', e, '5'], ['impact.report', e, '5'], ['entity', e]]),
    ['impact.report', 'Ledger DB', '5', 'depends_on'], ['impact.report', 'Ledger DB', '5', '', '', '0.7'], ['traverse', 'Checkout Service', '', 'both', '4'],
    ...current.map(f => ['qualify', f.id]), ...current.map(f => ['explain', f.id]),
    ['select', '{}'], ['select', '{"has_conflict":true}'], ['select', '{"min_effective_confidence":0.6}'], ['select', '{"qualified":true,"kind":"claim"}'],
    ['select', '{"added_between":["c1","c4"]}'], ['select', '{"as_of":"c3"}'], ['select', '{"superseded":true}'], ['select', '{"superseded":false}'], ['select', '{"reachable_from":{"entity":"Checkout Service","max_hops":3,"direction":"both"}}'],
    ...entities.map(e => ['select', JSON.stringify({ entity: e })]), ...entities.map(e => ['query', e, '', '', '', '', '', '']),
    ['audit'], ['audit', '2026-12-01', '0.6', '200'], ['conflicts'],
    ...['what depends on Ledger DB?', 'what conflicts?', 'what is stale?', 'what changed in arch?', 'how confident is the latency of Checkout Service?'].map(q => ['ask', q])];
  const wasmOut = runWasm([...ingests, ...queries]).slice(ingests.length);
  const at = (op, ...a) => wasmOut[queries.findIndex(q => q[0] === op && a.every((x, i) => q[i + 1] === x))];
  if (native) await t('native and wasm reasoners answer every op identically over the corpus', async () => {
    const nativeOut = runNative([...ingests, ...queries]).slice(ingests.length);
    assert.equal(nativeOut.length, queries.length);
    queries.forEach((q, i) => assert.deepEqual(wasmOut[i], nativeOut[i], q.join(' ')));
  });
  await t('corpus conflicts are typed: scope-conditional, overlap, direct, modality; only unresolved ones are contradictions', async () => {
    const cs = at('conflicts');
    for (const c of cs) {
      assert.ok(['direct', 'scope_overlap', 'scope_conditional', 'modality', 'asserted'].includes(c.type), c.type);
      assert.equal(c.unresolved, ['direct', 'scope_overlap', 'asserted'].includes(c.type), JSON.stringify(c));
      if (c.type === 'scope_conditional') assert.ok(c.scope_diff.some(d => d.a && d.b && d.a !== d.b));
      if (c.b) assert.notEqual(c.a.source_ref, c.b.source_ref);
    }
    const eu = cs.find(c => c.a.text?.startsWith('Error rate of Payment Gateway'));
    assert.equal(eu, undefined, 'EU vs US figures of one source are not a conflict');
    assert.ok(!cs.some(c => c.unresolved && c.entities.includes('Checkout Service') && /Latency/.test(c.a.text ?? '')), 'the latency update overrides, it does not conflict');
  });
  await t('corpus supersession: explicit, update (with delta and superseding commit) and owner change are hard; aging is soft', async () => {
    const s = at('supersessions'), commits = new Set(ingests.map(d => d[2]));
    for (const h of s.hard) { assert.ok(['explicit', 'update', 'owner_change'].includes(h.kind)); assert.ok(commits.has(h.superseding_commit), h.superseding_commit); }
    const kinds = s.hard.map(h => h.kind);
    for (const k of ['explicit', 'update', 'owner_change']) assert.ok(kinds.includes(k), `${k} in ${kinds}`);
    const upd = s.hard.find(h => h.kind === 'update' && h.entities.includes('Checkout Service'));
    assert.deepEqual([upd.delta.from, upd.delta.to, upd.superseding_commit], ['450', '250', 'c4']);
    assert.deepEqual(s.hard.find(h => h.kind === 'owner_change').delta, { reason: 'owner', from: 'Team Alpha', to: 'Team Beta' });
    const s30 = at('supersessions', '30', '2025-06-01');
    assert.equal(s30.as_of, '2025-06-01'); assert.equal(s30.stale_after_days, 30);
    for (const x of s30.soft) { assert.equal(x.kind, 'aging'); assert.ok(x.age_days > 30); }
    assert.ok(s30.soft.length >= s.soft.length);
  });
  await t('corpus guardrails: effective confidence is base times every factor, never above base; inherited reasons name their path', async () => {
    let inherited = 0;
    for (const f of current) {
      const q = at('qualify', f.id);
      assert.ok(q.effective_confidence <= q.base_confidence + 1e-9, f.text);
      const product = q.reasons.reduce((p, r) => p * r.factor, q.base_confidence);
      assert.ok(Math.abs(product - q.effective_confidence) < 0.002, `${f.text}: ${product} vs ${q.effective_confidence}`);
      assert.equal(q.qualified, q.reasons.length > 0);
      // At most three inherited guardrails count; any omitted ones are no stronger than the weakest that counts.
      const inh = q.reasons.filter(r => r.inherited);
      assert.ok(inh.length <= 3 && Number.isInteger(q.inherited_omitted) && q.inherited_omitted >= 0, f.text);
      if (q.inherited_omitted) assert.equal(inh.length, 3, f.text);
      for (const r of q.reasons) {
        assert.ok(r.factor > 0 && r.factor <= 1);
        if (r.inherited) { inherited++; assert.ok(r.hops >= 1 && r.via.length >= 1 && r.applies_to); }
      }
    }
    assert.ok(inherited > 0, 'some guardrail is inherited along an edge');
    const latency = current.find(f => f.text === 'Latency of Checkout Service is now 250 ms.');
    const types = at('qualify', latency.id).reasons.map(r => `${r.type}${r.inherited ? '<-' + r.entity : ''}`);
    assert.ok(types.includes('caveat<-Metrics Pipeline'), types.join()); assert.ok(types.some(x => x.startsWith('rule')), types.join());
  });
  await t('corpus impact reports: blast radius, depth counts, critical path, weakest hops and cycles agree with the walk', async () => {
    const close = (a, b) => Math.abs(a - b) < 1e-3;
    let cycles = 0;
    for (const e of entities) {
      const walk = at('impact', e, '5'), rep = at('impact.report', e, '5');
      assert.equal(rep.reached, walk.length, e); assert.equal(rep.nodes.length, walk.length, e);
      assert.deepEqual(rep.nodes.map(x => x.entity), walk.map(x => x.entity), e);
      assert.equal(rep.by_depth.reduce((n, d) => n + d.count, 0), rep.reached, e);
      assert.ok(close(rep.blast_radius, walk.reduce((n, x) => n + x.strength, 0)), e);
      walk.forEach((x, i) => {
        const weights = x.path.map(h => h.weight);
        assert.ok(x.strength > 0 && x.strength <= 1 && close(x.strength, weights.reduce((p, w) => p * w, 1)), `${e} -> ${x.entity}`);
        assert.equal(rep.nodes[i].weakest_hop.weight, Math.min(...weights));
        assert.deepEqual(rep.nodes[i].constraints.map(h => h.predicate), x.path.filter(h => ['constrains', 'blocks'].includes(h.predicate)).map(h => h.predicate));
      });
      if (walk.length) assert.equal(rep.critical_path.depth, Math.max(...walk.map(x => x.depth)), e); else assert.equal(rep.critical_path, null);
      for (const c of rep.cycles) { cycles++; assert.equal(c[0], c.at(-1)); assert.ok(c.length >= 3); }
    }
    assert.ok(cycles > 0, 'the Ledger DB / Checkout Service cycle is found');
    const led = at('impact.report', 'Ledger DB', '5');
    assert.ok(led.nodes.find(x => x.entity === 'Payment Gateway').strength < 1, 'the hedged dependency weakens the path');
    assert.ok(at('impact.report', 'Ledger DB', '5', '', '', '0.7').nodes.every(x => x.strength >= 0.7));
    assert.ok(at('impact.report', 'Ledger DB', '5', 'depends_on').nodes.every(x => x.constraints.length === 0));
  });
  await t('corpus proofs: conclusion is the answer, confidence the weakest scored step, every support record exists', async () => {
    const ids = new Set([...current.map(f => `${f.id}|${f.source_ref}|${f.commit}`), ...at('select', '{}').edges.map(e => `${e.id}|${e.source_ref}|${e.commit}`)]);
    const check = (p, answer) => {
      if (answer !== undefined) assert.equal(p.conclusion, answer);
      const scored = p.steps.filter(s => s.confidence !== null).map(s => s.confidence);
      if (p.confidence !== null) assert.equal(p.confidence, Math.min(...scored));
      const walk = s => { for (const e of s.support) if (e.id) assert.ok(ids.has(`${e.id}|${e.source_ref}|${e.commit}`), JSON.stringify(e)); s.steps.forEach(walk); };
      p.steps.forEach(walk);
      for (const c of p.conflicts) assert.equal(c.unresolved, true);
    };
    for (const [i, q] of queries.entries()) if (q[0] === 'ask') check(wasmOut[i].proof, wasmOut[i].answer);
    for (const f of current) {
      const x = at('explain', f.id), qf = at('qualify', f.id);
      assert.equal(x.effective_confidence, qf.effective_confidence); assert.equal(x.proof.confidence, qf.effective_confidence);
      assert.equal(x.proof.penalties.length, qf.reasons.length); check(x.proof);
    }
  });
  await t('corpus select agrees with query, qualify and conflicts; audit counts what the other ops report', async () => {
    const all = at('select', '{}');
    assert.equal(all.count.facts, current.length); assert.deepEqual(all.facts.map(f => f.id), current.map(f => f.id).slice(0, 200));
    for (const e of entities) {
      const sel = at('select', JSON.stringify({ entity: e })), qe = at('query', e, '', '', '', '', '', '');
      assert.deepEqual(sel.facts.map(f => f.id), qe.facts.map(f => f.id).slice(0, 200), e); assert.deepEqual(sel.edges.map(x => x.id), qe.edges.map(x => x.id).slice(0, 200), e);
    }
    const eff = Object.fromEntries(current.map(f => [f.id, at('qualify', f.id)]));
    assert.deepEqual(at('select', '{"min_effective_confidence":0.6}').facts.map(f => f.id), current.filter(f => eff[f.id].effective_confidence >= 0.6).map(f => f.id).slice(0, 200));
    assert.deepEqual(at('select', '{"qualified":true,"kind":"claim"}').facts.map(f => f.id), current.filter(f => f.kind === 'claim' && eff[f.id].qualified).map(f => f.id).slice(0, 200));
    const open = at('conflicts').filter(c => c.unresolved && c.b), sides = new Set(open.flatMap(c => [c.a.id, c.b.id]));
    assert.deepEqual(at('select', '{"has_conflict":true}').facts.map(f => f.id), current.filter(f => sides.has(f.id)).map(f => f.id));
    assert.ok(at('select', '{"added_between":["c1","c4"]}').facts.every(f => ['arch', 'ops', 'plan'].includes(f.source_ref)));
    assert.ok(at('select', '{"as_of":"c3"}').facts.every(f => ['c1', 'c2', 'c3'].includes(f.commit)));
    // Superseded: exactly the older side of each update and owner change that supersessions reports, and the rest are not.
    const hard = at('supersessions').hard.filter(h => h.kind !== 'explicit'), older = new Set(hard.map(h => h.older.id));
    const sup = at('select', '{"superseded":true}'), rest = at('select', '{"superseded":false}');
    assert.ok(sup.count.facts > 0);
    assert.deepEqual(sup.facts.map(f => f.id), current.filter(f => older.has(f.id)).map(f => f.id).slice(0, 200));
    assert.equal(sup.count.facts + rest.count.facts, current.length); assert.ok(rest.facts.every(f => f.superseded_by === null));
    for (const f of sup.facts) assert.ok(hard.some(h => h.kind === f.superseded_by.kind && h.older.id === f.id && h.newer.id === f.superseded_by.by.id), f.text);
    const a = at('audit');
    assert.equal(a.summary.statements, current.length); assert.equal(a.summary.open_conflicts, at('conflicts').filter(c => c.unresolved).length);
    assert.equal(a.summary.low_confidence, current.filter(f => eff[f.id].effective_confidence < 0.5).length);
    assert.equal(a.summary.ungrounded, current.filter(f => !f.entities.length && f.kind !== 'caveat').length);
    for (const k of Object.keys(a.summary).filter(k => Array.isArray(a[k]))) assert.equal(a.summary[k], a[k].length, k);
    assert.equal(a.ok, !a.open_conflicts.length && !a.stale_dependencies.length && !a.superseded_decisions.length && !a.expired.length);
    const b = at('audit', '2026-12-01', '0.6', '200');
    assert.equal(b.as_of, '2026-12-01'); assert.ok(b.summary.aging >= a.summary.aging && b.summary.low_confidence >= a.summary.low_confidence);
  });
  await t('corpus diffs: everything is added from nothing, a commit diffs to nothing with itself, changes name their sources', async () => {
    const all = at('diff', '', 'now');
    assert.equal(all.added_claims.length, current.length); assert.equal(all.removed_claims.length + all.modified_claims.length, 0);
    const same = at('diff', 'c2', 'c2');
    for (const k of ['added_claims', 'removed_claims', 'modified_claims', 'added_relations', 'removed_relations', 'new_conflicts', 'resolved_conflicts']) assert.equal(same[k].length, 0, k);
    const d = at('diff', 'c1', 'c4');
    assert.deepEqual(d.sources_changed, ['arch', 'ops', 'plan']);
    assert.ok(d.modified_relations.some(m => m.changes.some(c => c.field === 'weight' && c.from === 1 && c.to === 0.6)), 'Payment Gateway -> Ledger DB became hedged');
    assert.ok(d.modified_claims.some(m => m.changes.some(c => c.field === 'value' && c.from === '200' && c.to === '250')));
    assert.ok(d.added_relations.some(r => r.subject === 'Ledger DB' && r.object === 'Checkout Service'));
    assert.equal(at('diff', '', 'c1').sources_changed.join(), 'arch');
    assert.equal(at('history', 'arch').length, 2);
  });
  console.log(`${n} e2e tests passed`);
} finally { rmSync(repo, { recursive: true, force: true }); }
