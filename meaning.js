// The page's wrapper over the meaning engine's WebAssembly library (meaning-core.js and meaning-core.wasm, built by
// `conforma build --target wasm --lib src/engine/lib.conforma`). It only moves strings and bytes across, in order: every
// question is answered by the engine, a Conforma program. Used by index.html and tests/wasm_test.mjs.
//
// loadMeaning({ base, persist, grammar }) -> the engine. The engine reads text with a grammar of English (en.grammar beside
// meaning-core.js, grammar/README.md), or given as bytes (grammar); each source it reads names the grammar's SHA-256. In a
// browser the grammar is kept in IndexedDB under its SHA-256 (en.grammar.sha256 beside it names the one the site has), so it
// is downloaded once per grammar, not once a visit.
//   put(branch, source, { rows, progress }) streams a source in (a string, Uint8Array, Blob, ReadableStream or (async)
//     iterable of pieces), a mebibyte at a time: the engine keeps what it read between pieces, never the text, and a piece
//     takes as long however much came before it. With rows, the source is JSON whose "text" values are the text (a
//     datasets-server answer, or JSON lines). progress(bytes) is called after each piece. fold (a test's): the bytes of
//     facts the engine logs before it brings its program up to date (0: its own). Gives the line the engine wrote.
//   info, verify, sources, facts, entities, findings, ask, path, impact: the engine's answers, as text (each a Promise).
//   find(branch, subject, kind, object): the facts that say it, '?' or '' for any of the three; object may be a figure, a
//     year, or a stretch of either ('1800..1900').
//   space(branch, name, most): the space a question about name runs in (every name, when name is ''), as lines.
//   branches(), merge(branch, other), deleteBranch(branch), exportProgram(branch) -> bytes, importProgram(branch, bytes).
//   persist 'idb' (the default in a browser) keeps each branch's program file in IndexedDB after every write, and hands a
//   file back to the engine when its branch is first used after a reload, and keeps the grammar that read their sources;
//   null keeps them in memory only.
//   math names the backend the engine's kernels run on ('cpu', 'shared', 'gpu' or 'qpu'; Conforma's chains fall back to the
//   levels that are there); version() ends with the level that took them. In a browser with WebGPU, 'gpu' and 'qpu' run them
//   on the browser's GPU, and the engine's functions give Promises: so every method here gives a Promise, whatever runs.
const PIECE = 1 << 20;

async function* pieces(source) {
  if (typeof source === 'string') source = new TextEncoder().encode(source);
  if (source instanceof Uint8Array) {
    for (let at = 0; at < source.length; at += PIECE) yield source.subarray(at, at + PIECE);
    return;
  }
  if (typeof Blob !== 'undefined' && source instanceof Blob) source = source.stream();
  if (source && typeof source.getReader === 'function') {
    const reader = source.getReader();
    for (;;) {
      const { done, value } = await reader.read();
      if (done) return;
      yield* pieces(value);
    }
  }
  for await (const piece of source) yield* pieces(piece);
}

async function loader(base, suffix) {
  if (typeof window === 'undefined') {
    const { createRequire } = await import('node:module');
    return createRequire(import.meta.url)(base + 'meaning-core.js');
  }
  if (!globalThis.conformaLoad) {
    await new Promise((ok, no) => {
      const s = document.createElement('script');
      s.src = base + 'meaning-core.js' + suffix;
      s.onload = ok;
      s.onerror = () => no(new Error('cannot load ' + s.src));
      document.head.append(s);
    });
  }
  return globalThis.conformaLoad;
}

// The grammar's bytes: en.grammar beside the library, from the file under Node.js; in a browser the one kept in IndexedDB
// under the SHA-256 en.grammar.sha256 names, else fetched. Gives the bytes, the SHA-256 they should have (hexadecimal; null
// when not known) and whether they came from IndexedDB.
async function grammarBytes(base, suffix, db) {
  if (typeof window === 'undefined') {
    const { readFile } = await import('node:fs/promises');
    return { bytes: new Uint8Array(await readFile(base + 'en.grammar')), want: null, kept: false };
  }
  let want = null;
  const named = await fetch(base + 'en.grammar.sha256' + suffix).catch(() => null);
  if (named && named.ok) want = (await named.text()).trim();
  if (want && db) {
    const kept = await db.get(want, 'grammars');
    if (kept) return { bytes: kept, want, kept: true };
  }
  const r = await fetch(base + 'en.grammar' + suffix);
  if (!r.ok) throw new Error('cannot load ' + base + 'en.grammar: ' + r.status);
  return { bytes: new Uint8Array(await r.arrayBuffer()), want, kept: false };
}

// IndexedDB: the program files, keyed by branch ('programs'), and the grammars, keyed by their SHA-256 ('grammars').
function idb() {
  const open = () => new Promise((ok, no) => {
    const r = indexedDB.open('meaning', 2);
    r.onupgradeneeded = () => {
      for (const s of ['programs', 'grammars']) if (!r.result.objectStoreNames.contains(s)) r.result.createObjectStore(s);
    };
    r.onsuccess = () => ok(r.result);
    r.onerror = () => no(r.error);
  });
  const run = async (store, mode, fn) => {
    const db = await open();
    try {
      return await new Promise((ok, no) => {
        const t = db.transaction(store, mode), q = fn(t.objectStore(store));
        t.oncomplete = () => ok(q && q.result);
        t.onerror = () => no(t.error);
      });
    } finally { db.close(); }
  };
  return {
    keys: () => run('programs', 'readonly', s => s.getAllKeys()),
    get: (k, store = 'programs') => run(store, 'readonly', s => s.get(k)),
    put: (k, v, store = 'programs') => run(store, 'readwrite', s => s.put(v, k)),
    del: k => run('programs', 'readwrite', s => s.delete(k)),
  };
}

// The engine, its errors in its own words: what an assertion says, without the line of the engine that says it.
const plainly = m => {
  const plain = e => { const t = /assertion failed: (.*)/.exec(e && e.message || e); return t ? new Error(t[1]) : e; };
  return new Proxy(m, { get: (t, k) => typeof t[k] !== 'function' ? t[k] : (...a) => {
    try { const r = t[k](...a); return r && r.catch ? r.catch(e => { throw plain(e); }) : r; } catch (e) { throw plain(e); }
  } });
};

export async function loadMeaning(opts = {}) {
  const base = opts.base || './';
  const load = opts.loader || await loader(base, opts.suffix || '');
  const m = plainly(await load(opts.math ? { ...(opts.moduleOptions || {}), math: opts.math } : (opts.moduleOptions || {})));
  const persist = opts.persist === undefined ? (typeof indexedDB !== 'undefined' ? 'idb' : null) : opts.persist;
  const db = persist === 'idb' ? idb() : null;
  // The branches saved in IndexedDB are handed to the engine when each is first used, not when the engine loads: loading
  // stays as quick however large they are, and a branch never used is never read.
  const saved = new Set(db ? await db.keys() : []), handing = new Map();
  const ready = async (...branches) => {
    for (const b of branches) {
      if (saved.has(b) && !handing.has(b)) {
        handing.set(b, (async () => { const data = await db.get(b); if (data) await m.put_back(b, data); saved.delete(b); })());
      }
      if (handing.has(b)) await handing.get(b);
    }
  };
  const on = fn => async (branch, ...rest) => { await ready(branch); return fn(branch, ...rest); };
  const keep = async branch => { if (db) await db.put(branch, await m.export_program(branch)); };
  let grammar = null;  // loaded into the engine once, before the first source is read, and kept in IndexedDB
  const withGrammar = async () => {
    if (!grammar) {
      grammar = (async () => {
        if (opts.grammar) return m.grammar(opts.grammar);
        const g = await grammarBytes(base, opts.suffix || '', db);
        const digest = await m.grammar(g.bytes);
        if (g.want && digest !== g.want) throw new Error('en.grammar is not the grammar en.grammar.sha256 names: its SHA-256 is ' + digest);
        if (db && !g.kept) await db.put(digest, g.bytes, 'grammars');
        return digest;
      })();
    }
    try { return await grammar; } catch (e) { grammar = null; throw e; }
  };
  let queue = Promise.resolve();
  const inOrder = fn => (queue = queue.then(fn, fn));  // one write at a time, in the order asked

  return {
    gpu: !!m.async,  // the kernels run on the browser's GPU (WebGPU)
    version: async () => m.version(),
    put: (branch, source, { rows = false, progress = null, fold = 0 } = {}) => inOrder(async () => {
      await ready(branch);
      await withGrammar();
      await m.reading_start(branch, rows, fold);
      let fed = 0;
      for await (const piece of pieces(source)) {
        await m.reading_feed(piece);
        fed += piece.length;
        if (progress) progress(fed);
      }
      const line = await m.reading_end();
      await keep(branch);
      return line;
    }),
    info: on(branch => m.info(branch)),
    verify: on(branch => m.verify(branch)),
    sources: on(branch => m.sources(branch)),
    facts: on((branch, limit = 1000) => m.facts(branch, limit)),
    entities: on((branch, most = 20) => m.entities(branch, most)),
    findings: on((branch, limit = 50) => m.findings(branch, limit)),
    ask: on((branch, name, limit = 20) => m.ask(branch, name, limit)),
    path: on((branch, a, b) => m.path(branch, a, b)),
    impact: on((branch, name, hops = 2, limit = 50) => m.impact(branch, name, hops, limit)),
    find: on((branch, subject, kind, object, limit = 50) => m.find_facts(branch, subject, kind, object, limit)),
    space: on((branch, name = '', most = 200) => m.space_lines(branch, name, most)),
    branches: async () => [...new Set([...(await m.list_branches()).split('\n').filter(Boolean), ...saved])].sort(),
    merge: (branch, other) => inOrder(async () => {
      await ready(branch, other);
      const line = await m.merge_branch(branch, other);
      await keep(branch);
      return line;
    }),
    deleteBranch: branch => inOrder(async () => {
      if (handing.has(branch)) await handing.get(branch);
      saved.delete(branch);
      await m.delete_branch(branch);
      if (db) await db.del(branch);
    }),
    exportProgram: on(branch => m.export_program(branch)),
    importProgram: (branch, data) => inOrder(async () => {
      if (handing.has(branch)) await handing.get(branch);
      saved.delete(branch);
      await m.restore(branch, data);
      await keep(branch);
    }),
  };
}
