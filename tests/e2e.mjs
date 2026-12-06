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
// structured sources (analyzer 7): each is lowered to statements cited by the value they read
docs.push(['builtin-csv', 'service,owner,latency_ms,region,depends_on\nInvoice Service,Team Alpha,250,EU,"Ledger DB; Redis Cache"\n']);
docs.push(['builtin-json', '{"services":[{"name":"Ledger DB","limits":{"latency_ms":50},"note":"Ledger DB is not deprecated. Is it the bottleneck?"}]}']);
docs.push(['builtin-log', '2025-03-01T10:00:00Z ERROR checkout-service: timeout calling ledger-db after 5000 ms\n']);
docs.push(['builtin-diff', '--- a/n.md\n+++ b/n.md\n@@ -1 +1 @@\n-Archive Job depends on Ledger DB.\n+Archive Job no longer depends on Ledger DB.\n']);
docs.push(['builtin-a', 'Author: Ana Ray\nDate: 2025-03-01\nService Alpha depends on Service Beta. We decided to use Postgres because it is reliable.']);
docs.push(['builtin-utf8', 'Café Münster decided to use Zürich-Server — naïve “quotes” and 日本語 テキスト. 😀 Emoji here too.']);
docs.push(['builtin-b', 'Date: 2025-04-01\nCheckout Service does not use Redis on iOS clients. Latency of Checkout Service must not exceed 300 ms. ' +
  'The SOC 2 audit was approved by Priya.']);  // schema 3 fields without the FineWeb documents: a denial, a bound, an actor, a standard
const A = docs.length - 3;   // index of builtin-a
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
    const text = docs[A + 1][1], bytes = new TextEncoder().encode(text);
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
  await t('every stored record follows schema 3: canonical entities, modality, polarity, scope, quantities, actors, standards, typed relations, exact provenance', async () => {
    const analyzer = (await loadMeaning({ module })).analyze('x').source.analyzer;
    const ID = /^[\p{L}\p{N}]+(?:\.[\p{L}\p{N}]+)*(?:-[\p{L}\p{N}]+(?:\.[\p{L}\p{N}]+)*)*$/u;
    const TYPES = new Set(['service', 'api', 'datastore', 'cache', 'queue', 'job', 'application', 'team', 'policy', 'infrastructure', 'system', 'model', 'process', 'library', 'person', 'standard', 'organization', 'unknown']);
    const MODALITY = new Set(['observed', 'decided', 'proposal', 'hypothetical', 'rule', 'caveat']);
    const SCOPE = new Set(['time_window', 'region', 'environment', 'client', 'population', 'condition']);
    const ROLES = new Set(['owner', 'approver', 'author', 'flagged_by', 'decided_by', 'proposed_by']), CMP = new Set(['=', '<', '<=', '>', '>=']);
    const STANDARDS = new Set(['PCI DSS', 'GDPR', 'HIPAA', 'SOC 2', 'ISO 27001', 'CCPA', 'SOX', 'FedRAMP', 'NIST', 'WCAG', 'PSD2', 'SLA', 'SLO']);
    const polar = (x, ref) => {  // a negative statement or relation names its negation word; a positive one has none
      assert.ok(['positive', 'negative'].includes(x.polarity), `${ref}: polarity ${x.polarity}`);
      assert.equal(x.polarity === 'negative', typeof x.negation === 'string' && x.negation.length > 0, `${ref}: negation of ${JSON.stringify(x)}`);
    };
    let negative = 0, quantities = 0, actors = 0;
    const PREDS = new Set(['depends_on', 'blocks', 'mitigates', 'supersedes', 'constrains', 'contradicts', 'measures', 'part_of', 'uses', 'owns', 'calls']);
    let statements = 0;
    for (const r of await collect(store.list())) {  // (the iterator holds the store: read sources after it is done)
      const ref = r.source.ref, src = Buffer.from(await store.source(ref));
      assert.equal(r.source.analyzer, analyzer, ref); assert.equal(r.source.schema_version, '3', ref);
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
        if (['text', 'diff'].includes(r.source.format)) assert.equal(span(c.provenance), c.claim, `${ref}: provenance of ${c.claim}`);
        else assert.ok(span(c.provenance).length > 0 && c.origin, `${ref}: structured provenance of ${c.claim}`);
        polar(c, ref); if (c.polarity === 'negative') negative++;
        for (const q of c.quantities ?? []) {  // each figure is quoted from the statement, in a known unit, with its value in the base unit
          quantities++;
          assert.ok(c.claim.includes(q.text), `${ref}: ${q.text} in ${c.claim}`); assert.ok(CMP.has(q.comparator), ref);
          assert.ok(Number.isFinite(q.value) && Number.isFinite(q.base_value) && q.unit && q.base_unit, `${ref}: ${JSON.stringify(q)}`);
          if (q.unit === q.base_unit) assert.equal(q.base_value, q.value, ref);
        }
        assert.ok(!c.quantities || c.quantities.length, ref);
        for (const a of c.actors ?? []) { actors++; assert.ok(ROLES.has(a.role), `${ref}: role ${a.role}`); assert.ok(a.name && (ids.includes(a.id) || (a.role === 'author' && a.name === r.source.author)), `${ref}: actor ${a.id}`); }
        assert.ok(!c.actors || c.actors.length, ref);
        for (const st of c.standards ?? []) assert.ok(STANDARDS.has(st), `${ref}: standard ${st}`);
        assert.ok(!c.standards || c.standards.length, ref);
      }
      for (const x of r.relationships) {
        assert.ok(PREDS.has(x.predicate), `${ref}: ${x.predicate}`); assert.ok([1, 0.6, 0.5].includes(x.weight), ref);
        assert.ok(['forward', 'reverse'].includes(x.direction), ref); assert.ok(MODALITY.has(x.modality), ref);
        assert.ok(ids.includes(x.subject_id) && ids.includes(x.object_id), `${ref}: ${x.subject_id} -> ${x.object_id}`);
        assert.ok(span(x.provenance).length > 0, ref);
        polar(x, ref);
      }
      for (const x of r.questions ?? []) {  // questions: asked, cited exactly, about known entities
        if (['text', 'diff'].includes(r.source.format)) assert.equal(span(x.provenance), x.question, ref);
        else assert.ok(x.question.endsWith(span(x.provenance)), `${ref}: ${x.question}`);  // led by its subject in a structured source
        assert.ok(x.question.endsWith('?'), ref);
        assert.ok(x.entity_ids.every(i => ids.includes(i)), ref);
      }
    }
    assert.ok(statements > docs.length, `${statements} statements`);
    assert.ok(negative > 0 && quantities > 0 && actors > 0, `negative ${negative}, quantities ${quantities}, actors ${actors}`);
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
  await t('contexts survive the store: a historical article and engineering notes stay apart after a reload', async () => {
    const m = await loadMeaning({ module }), s = await m.openStore();
    await s.put('eng', 'Checkout Service depends on Ledger.\nLedger capacity is 2 TB.\n');
    await s.put('hist', 'Context: Roman history\nLedger capacity is 40 TB. Ledger depends on Mint.\n');
    await m.reasonLoad(s);
    const cx = m.reason('contexts');
    assert.deepEqual(cx.contexts.map(c => [c.name, c.kind, c.sources]), [['default', 'operational', ['eng']], ['roman history', 'reference', ['hist']]]);
    assert.equal(m.reason('conflicts').length, 0);
    assert.deepEqual(m.reason('impact', 'Mint', '5').map(r => r.entity), ['Ledger (roman history)']);
    assert.equal((await s.get('hist')).source.context.basis, 'declared');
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
    ['deps', 'c6', 1748800000, 'Date: 2025-06-01\nLedger DB no longer blocks Archive Job. Archive Job depends on Payment Gateway. Do not cache past 15 minutes. ' +
      'Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service. Security (Priya) flagged a PCI-DSS rule. Availability of Ledger DB is 99.9%.'],
    ['review', 'c7', 1749600000, 'Date: 2025-06-10\nArchive Job does not depend on Payment Gateway. We will set the cache TTL to 30 minutes for Checkout Service. ' +
      'Checkout Service does not use Redis on iOS clients. The proposal was approved by Priya. Availability of Ledger DB is 99.5%.'],
    ['sre', 'c8', 1749900000, 'Date: 2025-06-15\nAvailability of Ledger DB is now 99.95%.'],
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
    ['conflicts.history'], ...entities.map(e => ['conflicts.history', e]), ['rule_violations'], ...entities.map(e => ['rule_violations', e]),
    ...entities.map(e => ['impact.invalidate', e]), ...current.filter(f => f.kind !== 'caveat').slice(0, 60).map(f => ['impact.invalidate', f.id, 'relation']),
    ...['{"polarity":"negative"}', '{"violates_rule":true}', '{"conflict_status":"open"}', '{"conflict_status":"resolved"}', '{"conflict_status":"context_difference"}',
      '{"actor_role":"owner"}', '{"actor":"Priya"}', '{"standard":"PCI DSS"}', '{"grounded":false}', '{"scope":{"client":"ios"}}', '{"outdated":true}', '{"stale_dependency":true}',
      '{"effective_confidence_below":0.5}', '{"expired":true,"date":"2026-12-01"}', '{"aging":true,"date":"2026-12-01","stale_after_days":200}'].map(j => ['select', j]),
    ...['what depends on Ledger DB?', 'what conflicts?', 'what is stale?', 'what changed in arch?', 'how confident is the latency of Checkout Service?',
      'Which statements violate a rule?', 'Who owns Checkout Service?', 'Who approved the proposal?', 'What conflicts exist about Payment Gateway?'].map(q => ['ask', q])];
  const wasmOut = runWasm([...ingests, ...queries]).slice(ingests.length);
  const at = (op, ...a) => wasmOut[queries.findIndex(q => q[0] === op && a.every((x, i) => q[i + 1] === x))];
  if (native) await t('native and wasm reasoners answer every op identically over the corpus', async () => {
    const nativeOut = runNative([...ingests, ...queries]).slice(ingests.length);
    assert.equal(nativeOut.length, queries.length);
    queries.forEach((q, i) => assert.deepEqual(wasmOut[i], nativeOut[i], q.join(' ')));
  });
  await t('corpus conflicts are typed: scope-conditional, overlap, direct, modality; only open ones are contradictions, a later update resolves one', async () => {
    const cs = at('conflicts');
    for (const c of cs) {
      assert.ok(['direct', 'scope_overlap', 'scope_conditional', 'modality', 'asserted'].includes(c.type), c.type);
      assert.ok(['open', 'resolved', 'context_difference'].includes(c.status), c.status);
      assert.equal(c.status === 'resolved', !!c.resolved_by, JSON.stringify(c));
      assert.equal(c.status === 'context_difference', ['scope_conditional', 'modality'].includes(c.type), JSON.stringify(c));
      assert.equal(c.unresolved, c.status === 'open', JSON.stringify(c));
      if (c.resolved_by) assert.ok(['update', 'retraction'].includes(c.resolved_by.kind));
      if (c.type === 'scope_conditional') assert.ok(c.scope_diff.some(d => d.a && d.b && d.a !== d.b));
      if (c.b) assert.notEqual(c.a.source_ref, c.b.source_ref);
    }
    const eu = cs.find(c => c.a.text?.startsWith('Error rate of Payment Gateway'));
    assert.equal(eu, undefined, 'EU vs US figures of one source are not a conflict');
    assert.ok(!cs.some(c => c.unresolved && c.entities.includes('Checkout Service') && /Latency/.test(c.a.text ?? '')), 'the latency update overrides, it does not conflict');
  });
  await t('corpus supersession: explicit, update (with delta and superseding commit), retraction and owner change are hard; aging is soft', async () => {
    const s = at('supersessions'), commits = new Set(ingests.map(d => d[2]));
    for (const h of s.hard) { assert.ok(['explicit', 'update', 'retraction', 'owner_change'].includes(h.kind)); assert.ok(commits.has(h.superseding_commit), h.superseding_commit); }
    const kinds = s.hard.map(h => h.kind);
    for (const k of ['explicit', 'update', 'retraction', 'owner_change']) assert.ok(kinds.includes(k), `${k} in ${kinds}`);
    assert.deepEqual(s.hard.find(h => h.kind === 'retraction').delta, { reason: 'polarity', from: 'positive', to: 'negative' });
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
    assert.equal(a.ok, !a.open_conflicts.length && !a.stale_dependencies.length && !a.superseded_decisions.length && !a.expired.length && !a.rule_violations.some(v => v.certainty === 'definite'));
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
  await t('corpus polarity: denied relations are never walked; a later "no longer" retracts; any other denial clashes and is tracked across commits', async () => {
    const all = at('select', '{}'), neg = at('select', '{"polarity":"negative"}');
    const denied = all.edges.filter(e => e.polarity === 'negative'), retracted = all.edges.filter(e => e.retracted_by);
    assert.ok(denied.length >= 2 && retracted.length >= 1, `${denied.length} denied, ${retracted.length} retracted`);
    assert.deepEqual(neg.edges.map(e => e.id).sort(), denied.map(e => e.id).sort());
    assert.ok(neg.facts.length >= 2 && neg.facts.every(f => f.polarity === 'negative' && f.why[0].startsWith('polarity negative')));
    for (const r of retracted) assert.ok(denied.some(d => d.id === r.retracted_by.by.id && d.source_ref === r.retracted_by.by.source_ref && d.negation === 'no_longer' && `${d.subject} ${d.predicate} ${d.object}` === `${r.subject} ${r.predicate} ${r.object}`), JSON.stringify(r));
    // No walk crosses a denied or retracted relation: impact, impact reports and traversal hops are all positive, live edges.
    const dead = new Set([...denied, ...retracted].map(e => `${e.subject}|${e.predicate}|${e.object}|${e.source_ref}`));
    const live = new Set(all.edges.filter(e => e.polarity === 'positive' && !e.retracted_by).map(e => `${e.subject}|${e.predicate}|${e.object}`));
    const hop = h => `${h.from}|${h.predicate}|${h.to}`;
    let hops = 0;
    for (const e of entities) for (const x of at('impact', e, '5')) for (const h of x.path) {
      hops++;
      const [s, p, o] = h.direction === 'reverse' ? [h.to, h.predicate, h.from] : [h.from, h.predicate, h.to];
      assert.ok(live.has(`${s}|${p}|${o}`) || live.has(`${o}|${p}|${s}`), `${e}: hop ${hop(h)} is not a live relation`);
      assert.ok(!dead.has(`${s}|${p}|${o}|${h.evidence?.source_ref}`), `${e}: walked a dead relation ${hop(h)}`);
    }
    assert.ok(hops > 0);
    assert.ok(!at('impact', 'Ledger DB', '5').some(x => x.path.some(h => h.predicate === 'blocks')), 'Ledger DB no longer blocks Archive Job');
    assert.ok(retracted.some(r => `${r.subject} ${r.predicate} ${r.object}` === 'Ledger DB blocks Archive Job' && r.retracted_by.by.commit === 'c6'));
    // The clash is a conflict on the relation; the retraction is a supersession, not a conflict.
    const cs = at('conflicts'), clash = cs.find(c => c.basis === 'relation');
    assert.ok(clash && clash.relation === 'Archive Job depends_on Payment Gateway' && clash.status === 'open', JSON.stringify(clash));
    assert.ok(!cs.some(c => c.relation === 'Ledger DB blocks Archive Job'));
    assert.ok(at('supersessions').hard.some(h => h.kind === 'retraction'), 'retraction among hard supersessions');
  });
  await t('corpus conflict lifecycle agrees with the current scan: open and resolved now are open and resolved in history; past ones say how they closed', async () => {
    const h = at('conflicts.history'), cs = at('conflicts');
    const key = (a, b) => [a.source_ref + a.id, b.source_ref + b.id].sort().join('~');
    const pairs = st => new Set(cs.filter(c => c.a && c.b && c.status === st).map(c => key(c.a, c.b)));
    const hist = st => new Set(h.conflicts.filter(c => c.current && c.status === st).map(c => key(c.a, c.b)));
    for (const st of ['open', 'resolved']) assert.deepEqual([...hist(st)].sort(), [...pairs(st)].sort(), st);
    assert.ok(pairs('open').size > 0 && pairs('resolved').size > 0, 'the corpus has open and resolved conflicts');
    const { summary } = h;
    assert.equal(summary.total, h.conflicts.length);
    assert.equal(summary.open + summary.resolved + summary.closed + summary.context_differences, summary.total);
    const commits = ingests.map(d => d[2]), order = c => commits.indexOf(c);
    for (const c of h.conflicts) {
      assert.ok(['open', 'resolved', 'closed', 'context_difference'].includes(c.status), c.status);
      assert.equal(c.opened.commit, [c.introduced_by.a.commit, c.introduced_by.b.commit].sort((x, y) => order(x) - order(y)).at(-1), 'opened by the later side');
      if (c.status === 'open') assert.ok(c.current && c.closed === null && c.closed_by === null);
      if (c.status === 'closed') assert.ok(!c.current && c.closed_by.kind === 'retired' && c.closed_by.statements.length >= 1 && order(c.closed.commit) > order(c.opened.commit));
      if (c.status === 'resolved') assert.ok(['update', 'retraction'].includes(c.closed_by.kind) && order(c.closed.commit) >= order(c.opened.commit), JSON.stringify(c));
    }
    // The latency figures of arch and ops conflicted until arch's next version stopped saying 200 ms; the availability figures of
    // deps and review conflict from c7 until sre's update settles them at c8.
    const lat = h.conflicts.find(c => c.entities.includes('Checkout Service') && /Latency/.test(c.a.text));
    assert.deepEqual([lat.status, lat.opened.commit, lat.closed.commit, lat.closed_by.statements.map(x => x.text)], ['closed', 'c2', 'c4', ['Latency of Checkout Service is 200 ms.']]);
    const av = h.conflicts.find(c => /Availability/.test(c.a.text));
    assert.deepEqual([av.status, av.opened.commit, av.closed.commit, av.closed_by.kind, av.closed_by.statement.text], ['resolved', 'c7', 'c8', 'update', 'Availability of Ledger DB is now 99.95%.']);
    for (const e of entities) {
      const he = at('conflicts.history', e);
      assert.deepEqual(he.conflicts, h.conflicts.filter(c => c.entities.includes(e)), e);
    }
  });
  await t('corpus rule violations: each names its bound in one base unit; definite lies outside it, possible straddles it; in audit, select, ask and per entity', async () => {
    const rv = at('rule_violations'), sup = new Set(at('select', '{"superseded":true}').facts.map(f => f.id));
    assert.equal(rv.count, rv.violations.length); assert.equal(rv.definite, rv.violations.filter(v => v.certainty === 'definite').length);
    assert.ok(rv.definite >= 1, 'the 30-minute TTL breaks the 15-minute rule');
    const holds = (cmp, a, b) => ({ '<=': a <= b, '<': a < b, '>=': a >= b, '>': a > b, '=': a === b })[cmp];
    for (const v of rv.violations) {
      assert.equal(v.quantity.base_unit, v.allowed.base_unit); assert.equal(v.rule.modality, 'rule'); assert.notEqual(v.statement.modality, 'rule');
      assert.ok(!sup.has(v.statement.id), `${v.statement.text}: a replaced figure breaks nothing`);
      if (v.certainty === 'definite' && v.quantity.comparator === '=' && v.statement.polarity !== 'negative')
        assert.ok(!holds(v.allowed.comparator, v.quantity.base_value, v.allowed.base_value), v.explanation);
      if (v.certainty === 'possible') assert.ok(v.quantity.comparator !== '=' || v.attribute === 'unstated' || v.statement.polarity === 'negative', v.explanation);
      assert.ok(['same', 'none', 'unstated'].includes(v.attribute)); if (v.attribute === 'unstated') assert.equal(v.certainty, 'possible', v.explanation);
      if (v.entities.length) assert.ok(v.entities.every(e => entities.includes(e)));
    }
    assert.ok(rv.violations.some(v => v.certainty === 'definite' && v.quantity.text === '30 minutes' && v.rule.text === 'Do not cache past 15 minutes.'));
    const sel = at('select', '{"violates_rule":true}'), a = at('audit'), ask = at('ask', 'Which statements violate a rule?');
    assert.deepEqual(sel.facts.map(f => f.id).sort(), [...new Set(rv.violations.map(v => v.statement.id))].sort());
    assert.deepEqual(a.rule_violations, rv.violations); assert.equal(a.summary.rule_violations, rv.count);
    assert.deepEqual(ask.items.map(i => i.statement.id), rv.violations.map(v => v.statement.id)); assert.deepEqual(ask.query, { op: 'select', args: { violates_rule: true } });
    for (const e of entities) {
      const re = at('rule_violations', e);
      assert.deepEqual(re.violations, rv.violations.filter(v => v.rule.entities?.includes(e) || v.statement.entities?.includes(e) || at('select', JSON.stringify({ entity: e })).facts.some(f => f.id === v.rule.id || f.id === v.statement.id)), e);
    }
  });
  await t('corpus invalidation: an invalid entity only lowers confidence, nearest first along real edges; a dropped relation only raises it', async () => {
    let ents = 0, rels = 0;
    const byId = new Map(current.map(f => [f.id, f]));
    for (const e of entities) {
      const x = at('impact.invalidate', e);
      assert.equal(x.kind, 'entity'); assert.equal(x.target, e);
      assert.equal(x.count, x.by_entity.reduce((n, b) => n + b.statements, 0), e);
      assert.equal(x.affected.length, Math.min(x.count, 200));
      for (const a of x.affected) {
        ents++;
        assert.ok(a.after < a.before, `${e}: ${a.fact.text} ${a.before} -> ${a.after}`);
        assert.ok(byId.has(a.fact.id) && a.before === at('qualify', a.fact.id).effective_confidence, a.fact.text);
        assert.ok(a.hops === 0 ? a.entity === e : a.via.length >= 1 && a.via.length <= a.hops, `${e}: ${a.fact.text}`);
        assert.ok(a.fact.entities.includes(a.entity));
      }
      for (let i = 1; i < x.affected.length; i++) assert.ok(x.affected[i - 1].delta <= x.affected[i].delta, `${e}: largest drop first`);
    }
    for (const q of queries.filter(q => q[0] === 'impact.invalidate' && q[2] === 'relation')) {
      const x = at(...q);
      if (x.error) { assert.equal(x.error, 'no current relation with that id'); continue; }
      rels++;
      assert.equal(x.kind, 'relation'); assert.equal(x.relation.id, q[1]);
      for (const a of x.affected) assert.ok(a.after > a.before, `${x.target}: ${a.fact.text}`);
      assert.ok(x.disconnected.every(n => entities.includes(n)));
    }
    assert.ok(ents > 0 && rels > 0, `${ents} statement drops, ${rels} relations`);
  });
  await t('corpus audit actions: every category\'s query selects exactly its records; ask answers carry a query that reproduces them; select says why', async () => {
    for (const a of [at('audit'), at('audit', '2026-12-01', '0.6', '200')]) {
      const cats = Object.entries(a.queries).filter(([, q]) => q);
      assert.ok(cats.length >= 9, Object.keys(a.queries).join());
      const sel = runWasm([...ingests, ...cats.map(([, q]) => ['select', JSON.stringify({ ...q, limit: 100000 })])]).slice(ingests.length);
      cats.forEach(([cat, q], i) => {
        assert.equal(sel[i].error, undefined, cat);
        const got = [...sel[i].facts.map(f => f.id), ...sel[i].edges.map(e => e.id)].sort();
        const listed = a[cat].flatMap(x => cat.endsWith('conflicts') || cat === 'context_differences' ? [x.a ? x.a.id : null, x.b ? x.b.id : null]
          : cat === 'stale_dependencies' ? [x.evidence.id] : cat === 'rule_violations' ? [x.statement.id] : [(x.fact || x).id]).filter(Boolean);
        assert.deepEqual(got, [...new Set(listed)].sort(), `${cat}: ${JSON.stringify(q)}`);
      });
      assert.equal(a.queries.orphaned_entities, null);
    }
    // Every answer names the op that reproduces it; a select one returns the answer's records.
    const asks = queries.map((q, i) => [q, wasmOut[i]]).filter(([q]) => q[0] === 'ask');
    const selects = asks.filter(([, r]) => r.query?.op === 'select');
    assert.ok(asks.every(([, r]) => r.query === null || ['select', 'impact.report', 'traverse', 'history', 'diff'].includes(r.query.op)), asks.map(([, r]) => r.query?.op).join());
    assert.ok(asks.every(([, r]) => Array.isArray(r.items)));
    const re = runWasm([...ingests, ...selects.map(([, r]) => ['select', JSON.stringify({ ...r.query.args, limit: 100000 })])]).slice(ingests.length);
    selects.forEach(([q, r], i) => {
      const ids = new Set([...re[i].facts.map(f => f.id), ...re[i].edges.map(e => e.id)]);
      const cited = r.items.flatMap(it => [it.a?.id, it.b?.id, it.statement?.id, it.relation?.id, it.older?.id].filter(Boolean));
      for (const id of cited) assert.ok(ids.has(id), `${q[1]}: ${id} not in ${JSON.stringify(r.query)}`);
      assert.equal(re[i].error, undefined, q[1]);
    });
    const owners = at('ask', 'Who owns Checkout Service?');
    assert.equal(owners.intent, 'actors'); assert.ok(owners.items.some(i => i.name === 'Marcus' && i.role === 'owner') && owners.items.some(i => i.name === 'Team Beta'));
    assert.deepEqual(at('ask', 'Who approved the proposal?').items.map(i => [i.name, i.role]), [['Priya', 'approver']]);
    // Each filtered select says why each record matched, and carries provenance-first fields.
    for (const q of queries.filter(q => q[0] === 'select' && q[1] !== '{}')) {
      const r = at(...q);
      for (const f of r.facts) assert.ok(f.why.length >= 1 && 'effective_confidence' in f && 'superseded_by' in f && Array.isArray(f.conflicts_with), `${q[1]}: ${f.text}`);
      for (const e of r.edges) assert.ok(Array.isArray(e.why) && e.why.length >= 1, `${q[1]}: ${e.subject} ${e.predicate} ${e.object}`);
    }
    assert.deepEqual(at('select', '{"scope":{"client":"ios"}}').facts.map(f => f.text), ['Checkout Service does not use Redis on iOS clients.']);
    assert.deepEqual(at('select', '{"standard":"PCI DSS"}').facts.map(f => f.text), ['Security (Priya) flagged a PCI-DSS rule.']);
    assert.deepEqual(at('select', '{"actor":"Priya"}').facts.map(f => f.why[0]), ['actor Priya (flagged_by)', 'actor Priya (approver)']);
  });
  // Counterfactual branches: a fresh module and repository, so the store above is untouched.
  await t('branches: a counterfactual is a git branch; puts on it leave main truth alone', async () => {
    const m = await loadMeaning({ module }), s = await m.openStore({ path: '/cf' });
    await assert.rejects(s.branch('what-if'), /empty store/);
    const c1 = await s.put('arch', 'Date: 2025-01-01\nCheckout Service depends on Ledger DB. Latency of Checkout Service must not exceed 300 ms.');
    assert.equal(await s.branch('what-if'), c1);
    await assert.rejects(s.branch('what-if'), /branch exists/);
    await assert.rejects(s.branch('bad..name'), /bad branch name/);
    const b = s.on('what-if');
    assert.equal(b.name, 'what-if');
    const c2 = await b.put('metrics', 'service,latency_ms\nCheckout Service,450\n');
    assert.match(c2, /^[0-9a-f]{40}$/);
    assert.equal(await s.get('metrics'), null);  // main does not see the branch's source
    assert.equal((await b.get('metrics')).source.format, 'table');
    assert.equal(await b.source('metrics'), 'service,latency_ms\nCheckout Service,450\n');
    assert.deepEqual((await collect(b.list())).map(r => r.source.ref).sort(), ['arch', 'metrics']);
    assert.deepEqual((await collect(s.list())).map(r => r.source.ref), ['arch']);
    assert.deepEqual((await collect(b.log('metrics'))).map(v => v.commit), [c2]);
    assert.deepEqual((await collect(s.log('metrics'))), []);
    const names = (await s.branches()).map(x => [x.name, x.head, x.ahead, x.behind]);
    assert.deepEqual(names, [['master', true, 0, 0], ['what-if', false, 1, 0]]);
    await assert.rejects(s.on('missing').put('x', 'X uses Y.'), /no such branch: missing/);
    // reasonLoad of a view loads the branch's history; of the store, main's
    await m.reasonLoad(b);
    const onBranch = m.reason('rule_violations');
    assert.equal(onBranch.violations.length, 1);
    await m.reasonLoad(s);
    assert.equal(m.reason('rule_violations').violations.length, 0);
  });
  await t('what-if: the preview diffs meaning, finds the violations a merge would add, measures impact, and keeps the fork to explore', async () => {
    const m = await loadMeaning({ module }), s = await m.openStore({ path: '/cf' });
    await s.put('arch', 'Date: 2025-01-01\nCheckout Service depends on Ledger DB. Latency of Checkout Service must not exceed 300 ms.');
    await s.branch('slow');
    const tip = await s.on('slow').put('metrics', 'service,latency_ms\nCheckout Service,450\n');
    const w = await s.whatIf('slow');
    assert.equal(w.branch, 'slow'); assert.equal(w.into, 'master'); assert.equal(w.tip, tip); assert.equal(w.ahead, 1); assert.equal(w.behind, 0);
    assert.deepEqual(w.sources, ['metrics']); assert.deepEqual(w.conflicts, []);
    assert.deepEqual(w.diff.added_claims.map(c => c.text), ['Checkout Service latency is 450 ms.']);
    assert.equal(w.diff.added_claims[0].commit, tip);
    assert.equal(w.violations.length, 1); assert.equal(w.violations[0].type, 'rule_violation'); assert.equal(w.violations[0].certainty, 'definite');
    assert.ok(w.touched.includes('Checkout Service'), w.touched.join());
    assert.ok(w.impact.some(i => i.entity === 'Checkout Service' && typeof i.blast_radius === 'number' && typeof i.main_blast_radius === 'number'));
    assert.equal(w.mergeable, false);
    // The reasoner holds main truth and the counterfactual as its fork.
    assert.equal(m.reason('rule_violations').violations.length, 0);
    assert.equal(m.reason('fork.rule_violations').violations.length, 1);
    assert.match(m.reason('fork.ask', 'What violates a rule?').answer, /450 ms/);
    // A clean branch: a new dependency, nothing broken.
    await s.branch('cache');
    await s.on('cache').put('cache', 'Checkout Service uses Redis Cache.');
    const ok = await s.whatIf('cache');
    assert.deepEqual(ok.violations, []); assert.equal(ok.mergeable, true);
    assert.deepEqual(ok.diff.added_relations.map(r => `${r.subject} ${r.predicate} ${r.object}`), ['Checkout Service uses Redis Cache']);
  });
  await t('merge: gated by the preview; a merge commit with two parents; history reads it as one version per source', async () => {
    const m = await loadMeaning({ module }), s = await m.openStore({ path: '/cf' });
    const c1 = await s.put('arch', 'Date: 2025-01-01\nCheckout Service depends on Ledger DB. Latency of Checkout Service must not exceed 300 ms.');
    await s.branch('slow'); await s.branch('cache'); await s.branch('edit');
    const t1 = await s.on('slow').put('metrics', 'service,latency_ms\nCheckout Service,450\n');
    await s.on('slow').put('metrics', 'service,latency_ms\nCheckout Service,460\n');  // two commits on the branch
    await s.on('cache').put('cache', 'Checkout Service uses Redis Cache.');
    // refused: violations (unless forced), nothing to merge, a source both sides changed
    const no = await s.merge('slow');
    assert.equal(no.merged, false); assert.equal(no.reason, 'violations'); assert.equal(no.preview.violations.length, 1);
    assert.equal(await s.get('metrics'), null);
    await s.branch('empty');
    assert.equal((await s.merge('empty')).reason, 'nothing to merge');
    const clean = await s.merge('cache');
    assert.equal(clean.merged, true); assert.equal(clean.forced, false); assert.deepEqual(clean.sources, ['cache']);
    assert.equal((await s.get('cache')).source.ref, 'cache');
    const forced = await s.merge('slow', { force: true });
    assert.equal(forced.merged, true); assert.equal(forced.forced, true); assert.equal(forced.violations.length, 1);
    assert.match((await s.get('metrics')).claims[0].claim, /460 ms/);
    // the merge is one version of each source, at the merge commit, on main's first-parent history
    assert.deepEqual((await collect(s.log('metrics'))).map(v => v.commit), [forced.commit]);
    assert.deepEqual((await collect(s.log('arch'))).map(v => v.commit), [c1]);
    assert.deepEqual((await collect(s.on('slow').log('metrics'))).length, 2);
    assert.notEqual(forced.commit, t1);
    // the reasoner was reloaded from main: the merged violation is now main truth
    assert.equal(m.reason('rule_violations').violations.length, 1);
    assert.deepEqual(m.reason('commits').map(c => c.commit), [c1, clean.commit, forced.commit]);
    // a source edited differently on both sides is a conflict
    await s.on('edit').put('arch', 'Checkout Service depends on Billing DB.');
    await s.put('arch', 'Checkout Service depends on Audit DB.');
    const cf = await s.merge('edit', { force: true });
    assert.equal(cf.merged, false); assert.equal(cf.reason, 'conflict'); assert.deepEqual(cf.preview.conflicts, ['arch']);
    // branches can be deleted, except the one HEAD is on; plain git reads the result
    await s.deleteBranch('cache');
    await assert.rejects(s.deleteBranch('master'), /HEAD/);
    await assert.rejects(s.deleteBranch('cache'), /no such branch/);
    // a deleted name is free again (the ref file a commit replaced by rename must not linger in the wasm FS)
    assert.equal(await s.branch('cache'), (await s.branches()).find(b => b.head).commit);
    await s.deleteBranch('cache');
    assert.deepEqual((await s.branches()).map(x => x.name), ['edit', 'empty', 'master', 'slow']);
    const dir = mkdtempSync(`${tmpdir()}/meaning-cf-`);
    try {
      for (const f of await s.exportFiles()) { mkdirSync(dirname(`${dir}/${f.path}`), { recursive: true }); writeFileSync(`${dir}/${f.path}`, f.data); }
      gitIn(dir, 'fsck', '--strict');
      assert.equal(gitIn(dir, 'rev-list', '--parents', '-n', '1', forced.commit).split(' ').length, 3);  // commit + two parents
      assert.match(gitIn(dir, 'log', '-1', '--format=%B', forced.commit), /merge slow[\s\S]*violations: 1\nforced: yes/);
      assert.equal(gitIn(dir, 'branch', '--format=%(refname:short)').split('\n').sort().join(), 'edit,empty,master,slow');
    } finally { rmSync(dir, { recursive: true, force: true }); }
  });
  console.log(`${n} e2e tests passed`);
} finally { rmSync(repo, { recursive: true, force: true }); }
