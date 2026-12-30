// What the page calls: the engine's functions by the names the page uses, and a text cut into the pieces they take. All else is
// Conforma's: the engine (meaning-core.js and meaning-core.wasm, built by `conforma build --target wasm --lib
// src/engine/lib.conforma`) comes with its workers, its calls as Promises and its store kept in the browser, and every question is
// answered by it. Used by index.html and tests/wasm_test.mjs.
//
// Nothing waits for the engine: it runs in a worker of its own, and the parts of a text are read by engines in more workers (as many as
// the machine has processors to spare, at most READERS), several parts at once, while the first adds what they read and answers
// questions. Where no worker starts, one engine does it all.
//
// loadMeaning({ base, persist, language, math }) -> the engine. It reads text by Conforma's grammar of English and the words that fill it
// (en.grammar.gz and en.words.gz beside meaning-core.js, grammar/README.md), or given as bytes (language: [grammar, words]). In a browser
// its store is kept from one visit to the next (persist: null keeps it in memory only), each file once: the branches, their sections, and
// the words under their SHA-256 (en.words.sha256 names those the site has), so that they are downloaded once.
//   put(branch, source, { rows, progress }) streams a source in (a string, Uint8Array, Blob, ReadableStream or (async)
//     iterable of pieces), 64 KiB at a time: the engine keeps what it read between pieces, never the text, and a piece
//     takes as long however much came before it. Questions are answered meanwhile, from the branch as it was. With rows, the
//     source is JSON whose "text" values are the text (a datasets-server answer, or JSON lines). progress(bytes) says how much of it
//     has been read. A test's: section, the facts a section holds, and fold, the bytes of facts the engine logs before it brings its
//     program up to date (0: its own). Gives the line the engine wrote.
//   info, verify, sources, facts, entities, findings, ask, path, impact, like: the engine's answers, as text (each a Promise).
//   find(branch, subject, kind, object): the facts that say it, '?' or '' for any of the three; object may be a figure, a
//     year, or a stretch of either ('1800..1900').
//   index(branch, name): what the space's index holds under a word, an ending, a link or a name, and where that is kept; of no name, every
//     part of it counted.
//   space(branch, name, most): the space a question about name runs in (every name, when name is ''), as lines.
//   ready(branch): the branch is about to be asked, and is made ready for it.
//   branches(), merge(branch, other), deleteBranch(branch), exportProgram(branch) -> bytes, importProgram(branch, bytes).
//   math names the backend the engine's kernels run on ('cpu', 'shared', 'gpu' or 'qpu'; Conforma's chains fall back to the
//   levels that are there); version() ends with the level that took them.
const PIECE = 1 << 16;
const READERS = 4;
const STORE = '/store';
const inNode = typeof window === 'undefined';

async function* pieces(source) {
  if (typeof source === 'string') source = new TextEncoder().encode(source);
  if (source instanceof Uint8Array) {
    for (let at = 0; at < source.length; at += PIECE) yield source.subarray(at, at + PIECE);
    return;
  }
  if (source instanceof Blob) source = source.stream();
  if (typeof source.getReader === 'function') {
    const reader = source.getReader();
    for (let got; !(got = await reader.read()).done;) yield* pieces(got.value);
    return;
  }
  for await (const piece of source) yield* pieces(piece);
}

// The engine's library: conformaLoad, which starts it.
async function library(base, suffix) {
  if (inNode) return (await import('node:module')).createRequire(import.meta.url)(base + 'meaning-core.js');
  if (!globalThis.conformaLoad) await new Promise((ok, no) => {
    const s = document.createElement('script');
    s.src = base + 'meaning-core.js' + suffix;
    s.onload = ok;
    s.onerror = () => no(new Error('cannot load ' + s.src));
    document.head.append(s);
  });
  return globalThis.conformaLoad;
}

// A file beside the library, unpacked where it is packed.
async function beside(name, base, suffix) {
  const r = inNode ? new Response(await (await import('node:fs/promises')).readFile(base + name)) : await fetch(base + name + suffix);
  if (!r.ok) throw new Error('cannot load ' + base + name);
  const its = new Uint8Array(await r.arrayBuffer()), packed = its[0] === 0x1f && its[1] === 0x8b;   // or unpacked on the way here
  return packed ? new Uint8Array(await new Response(new Blob([its]).stream().pipeThrough(new DecompressionStream('gzip'))).arrayBuffer()) : its;
}

// The branches a release up to 10.0.0 kept in the browser, in a database of its own, put into the engine's store. The database is emptied,
// and goes once no page of such a release has it open.
async function carryOver(files) {
  const asked = r => new Promise((ok, no) => { r.onsuccess = () => ok(r.result); r.onerror = () => no(r.error); });
  const opening = indexedDB.open('meaning');
  opening.onupgradeneeded = () => opening.transaction.abort();  // there is none
  const db = await asked(opening).catch(() => null);
  if (!db) return;
  for (const [kind, path] of [['sections', k => k.slice(k.indexOf('/') + 1)], ['programs', k => k + '.meaning']]) {
    if (!db.objectStoreNames.contains(kind)) continue;
    const all = () => db.transaction(kind).objectStore(kind);
    for (const k of await asked(all().getAllKeys())) await files.put(STORE + '/' + path(k), await asked(all().get(k)));
  }
  await new Promise((ok, no) => {
    const names = [...db.objectStoreNames], emptied = db.transaction(names, 'readwrite');
    for (const name of names) emptied.objectStore(name).clear();
    emptied.oncomplete = ok;
    emptied.onabort = () => no(emptied.error);
  });
  db.close();
  indexedDB.deleteDatabase('meaning');
}

// An engine's errors in its own words: what an assertion says, without the line of the engine that says it.
const plainly = m => new Proxy(m, { get: (t, k) => typeof t[k] !== 'function' ? t[k] : (...a) => t[k](...a).catch(e => {
  const said = /assertion failed: (.*)/.exec(e.message);
  throw said ? new Error(said[1]) : e;
}) });

export async function loadMeaning({ base = './', suffix = '', persist = 'idb', language = null, math } = {}) {
  const load = await library(base, suffix);
  const m = plainly(await load({ workers: 1, keep: persist && STORE, math }));
  if (m.kept) await carryOver(m.files);
  // The language, the grammar and the words that fill it, given to the engine when a question or a text first needs it.
  const once = fn => { let its = null; return () => its = its || fn().catch(e => { its = null; throw e; }); };
  const known = once(async () => {
    const file = name => beside(name, base, suffix);
    const words = async () => {
      const sha = m.kept && new TextDecoder().decode(await file('en.words.sha256')).trim();
      return sha && await m.files.get(STORE + '/' + sha + '.words') || file('en.words.gz');
    };
    const files = language || await Promise.all([file('en.grammar.gz'), words()]);
    await m.language(...files);
    return files;
  });
  // The engines that read parts of a text, each with the language: more workers, or the one engine itself.
  const most = Math.max(1, Math.min(READERS, ((globalThis.navigator || {}).hardwareConcurrency || 2) - 1));
  const readers = once(async () => {
    const files = await known();
    if (m.workers) return plainly(await load({ workers: most, start: its => its.reader(...files) }));
    await m.reader(...files);
    return m;
  });
  let queue = Promise.resolve();
  const inOrder = fn => (queue = queue.then(fn, fn));  // one write at a time, in the order asked
  // The branch last written or asked made ready for the next question while none waits: put in the engine's space, and its links between
  // near neighbours made a little at a time, so that a question waits for no more than the piece in hand.
  let turn = 0;
  const getReady = async branch => {
    const own = ++turn;
    do await new Promise(rest => setTimeout(rest)); while (own === turn && !await m.get_ready(branch, 20).catch(() => true));  // the next question tells what fails
  };
  // A question, or what writes a branch: the engine knows the forms of words before it, and gets ready after it.
  const asked = fn => async (branch, ...of) => {
    await known();
    try { return await fn(branch, ...of); } finally { getReady(branch); }
  };

  return {
    version: () => m.version(),
    put: asked((branch, source, { rows = false, progress = null, section = 0, fold = 0 } = {}) => inOrder(async () => {
      const its = await readers();
      await m.reading_start(branch, rows, section, fold);
      let fed = 0;
      const reading = [];  // the parts being read, in the order of the text, each with the bytes up to its end
      const add = async () => { const [facts, to] = reading.shift(); await m.reading_add(await facts); if (progress) progress(to); };
      const hand = async parts => {
        if (parts.length) { const facts = its.read_parts(parts); facts.catch(() => {}); reading.push([facts, fed]); }
        while (reading.length > 2 * its.workers) await add();
      };
      for await (const piece of pieces(source)) { fed += piece.length; await hand(await m.reading_cut(piece)); }
      await hand(await m.reading_last());
      while (reading.length) await add();
      if (progress) progress(fed);
      return m.reading_end();
    })),
    info: branch => m.info(branch),
    verify: branch => m.verify(branch),
    sources: branch => m.sources(branch),
    facts: (branch, limit = 1000) => m.facts(branch, limit),
    entities: (branch, most = 20) => m.entities(branch, most),
    findings: asked((branch, limit = 50) => m.findings(branch, limit)),
    ask: asked((branch, name, limit = 20) => m.ask(branch, name, limit)),
    path: asked((branch, a, b) => m.path(branch, a, b)),
    like: asked((branch, name, limit = 10) => m.like(branch, name, limit)),
    impact: asked((branch, name, hops = 2, limit = 50) => m.impact(branch, name, hops, limit)),
    find: asked((branch, subject, kind, object, limit = 50) => m.find_facts(branch, subject, kind, object, limit)),
    index: asked((branch, name = '') => m.index_text(branch, name)),
    space: asked((branch, name = '', most = 200) => m.space_lines(branch, name, most)),
    ready: asked(async () => {}),
    branches: async () => (await m.list_branches()).split('\n').filter(Boolean),
    merge: asked((branch, other) => inOrder(() => m.merge_branch(branch, other))),
    deleteBranch: branch => inOrder(() => m.delete_branch(branch)),
    exportProgram: branch => m.export_program(branch),
    importProgram: asked((branch, data) => inOrder(() => m.restore(branch, data))),
  };
}
