// The page's wrapper over the meaning engine's WebAssembly library (meaning-core.js and meaning-core.wasm, built by
// `conforma build --target wasm --lib src/engine/lib.conforma`). It only moves strings and bytes across, in order: every
// question is answered by the engine, a Conforma program. Used by index.html and tests/wasm_test.mjs.
//
// In a browser nothing waits for the engine: it runs in a worker of its own, and the parts of a text are read by engines in more
// workers (as many as the machine has processors to spare, at most READERS), several parts at once, while the first engine adds
// what they read and answers questions. Workers send each other bytes and share nothing. Under Node.js, and where a page may
// start no worker, one engine does it all, on the caller's thread.
//
// loadMeaning({ base, persist, grammar }) -> the engine. The engine reads text with a grammar of English (en.grammar beside
// meaning-core.js, grammar/README.md), or given as bytes (grammar); each source it reads names the grammar's SHA-256. In a
// browser the grammar is kept in IndexedDB under its SHA-256 (en.grammar.sha256 beside it names the one the site has), so it
// is downloaded once per grammar, not once a visit.
//   put(branch, source, { rows, progress }) streams a source in (a string, Uint8Array, Blob, ReadableStream or (async)
//     iterable of pieces), 64 KiB at a time: the engine keeps what it read between pieces, never the text, and a piece
//     takes as long however much came before it. Questions are answered meanwhile, from the branch as it was. With rows, the source is JSON whose "text" values are the text (a
//     datasets-server answer, or JSON lines). progress(bytes) says how much of it has been read. fold (a test's): the bytes of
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
const PIECE = 1 << 16;
const READERS = 4;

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

// An engine in a worker of its own: each of its functions a message, and each answer a Promise.
function worker(base, suffix, options) {
  const at = new URL(base, location.href).href, text = JSON.stringify;
  const w = new Worker(URL.createObjectURL(new Blob([`importScripts(${text(at + 'meaning-core.js' + suffix)});
    const engine = conformaLoad({ ...${text(options)}, locateFile: f => ${text(at)} + f });
    onmessage = async ({ data: [id, name, args] }) => {
      try { const m = await engine; postMessage([id, args ? await m[name](...args) : m[name]]); } catch (e) { postMessage([id, null, String(e && e.message || e)]); }
    };`], { type: 'text/javascript' })));
  const asked = new Map();
  let last = 0, dead = '';
  const end = (id, how, value) => { const its = asked.get(id); asked.delete(id); its[how](value); };
  w.onmessage = ({ data: [id, value, wrong] }) => wrong === undefined ? end(id, 'ok', value) : end(id, 'no', new Error(wrong));
  w.onerror = e => { dead = e.message || 'the engine did not start'; for (const id of [...asked.keys()]) end(id, 'no', new Error(dead)); };
  const ask = (name, args) => new Promise((ok, no) => {
    if (dead) return no(new Error(dead));
    asked.set(++last, { ok, no });
    w.postMessage([last, name, args]);
  });
  // "async" is no function: whether the engine's kernels run on the browser's GPU
  return new Proxy({}, { get: (t, name) => name === 'then' ? undefined : name === 'async' ? ask(name) : (...args) => ask(name, args) });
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
  const suffix = opts.suffix || '', math = opts.math ? { math: opts.math } : {};
  let m = null, gpu = false;
  const apart = typeof window !== 'undefined' && typeof Worker !== 'undefined' && opts.worker !== false;
  if (apart) {
    m = worker(base, suffix, math);
    gpu = await m.async.catch(e => { if (/no math backend/.test(e.message)) throw e; m = null; });
  }
  const own = !m;
  if (own) {
    m = await (await loader(base, suffix))(math);
    gpu = m.async;
  }
  m = plainly(m);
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
  // The engines that read parts of a text, each with the grammar: the one engine itself, or one more started, up to `most`, when
  // a part comes and the others are at work.
  const readers = [], most = own ? 1 : Math.max(1, Math.min(READERS, (navigator.hardwareConcurrency || 2) - 1));
  let bytes = null, digest = null;
  const grammar = async () => {  // its bytes, loaded once, and kept in IndexedDB
    if (bytes) return;
    const g = opts.grammar ? { bytes: opts.grammar, kept: true } : await grammarBytes(base, suffix, db);
    digest = await start(g.bytes);
    if (g.want && digest !== g.want) throw new Error('en.grammar is not the grammar en.grammar.sha256 names: its SHA-256 is ' + digest);
    if (!own) await m.read_by(digest);
    if (db && !g.kept) await db.put(digest, g.bytes, 'grammars');
    bytes = g.bytes;
  };
  const start = async data => {
    const its = own ? m : plainly(worker(base, suffix, {}));
    const loaded = Promise.resolve(its.grammar(data));
    const one = { its, loaded, at_work: 0 };
    readers.push(one);
    try { return await loaded; } catch (e) { readers.splice(readers.indexOf(one), 1); throw e; }
  };
  const read = async parts => {
    let r = readers.reduce((a, b) => b.at_work < a.at_work ? b : a);
    if (r.at_work && readers.length < most) { start(bytes).catch(() => {}); r = readers[readers.length - 1]; }
    r.at_work++;
    try {
      const fits = await r.loaded.then(() => true, () => false);  // no room for one more: the first reads it too
      return await (fits ? r : readers[0]).its.read_parts(parts);
    } finally { r.at_work--; }
  };
  let queue = Promise.resolve();
  const inOrder = fn => (queue = queue.then(fn, fn));  // one write at a time, in the order asked

  return {
    gpu: !!gpu,  // the kernels run on the browser's GPU (WebGPU)
    version: async () => m.version(),
    put: (branch, source, { rows = false, progress = null, fold = 0 } = {}) => inOrder(async () => {
      await ready(branch);
      await grammar();
      await m.reading_start(branch, rows, fold);
      let fed = 0;
      const reading = [];  // the parts being read, in the order of the text, each with the bytes up to its end
      const add = async () => { const [facts, to] = reading.shift(); await m.reading_add(await facts); if (progress) progress(to); };
      const hand = async parts => {
        if (parts.length) { const facts = read(parts); facts.catch(() => {}); reading.push([facts, fed]); }
        while (reading.length > 2 * most) await add();
      };
      for await (const piece of pieces(source)) { fed += piece.length; await hand(await m.reading_cut(piece)); }
      await hand(await m.reading_last());
      while (reading.length) await add();
      if (progress) progress(fed);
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
