// Thin async wrapper over meaning-core (analyzer, reasoner and libgit2 git store, all C++ in one WebAssembly module): it only
// moves strings and bytes across and keeps store calls in order. Used by index.html.
// The threaded build (meaning-core.mjs) runs the engine's actor kernels on Web Workers over shared memory; where
// SharedArrayBuffer is unavailable (a page that is not cross-origin isolated) the single-threaded build (meaning-core-st.mjs)
// runs the same kernels on the calling thread. Results are identical either way.

// Loads meaning-core (analyzer + libgit2 git store, one WebAssembly module). Returns { analyze, openStore, reason, reasonLoad, qpu }.
//   analyze(text, ref) -> record (sync)
//   openStore({ persist: 'auto' | null, files }) -> async git store, one synaptic program per branch (src/store.cpp): put(ref,
//     source), ingest(docs, opts), get(ref), list(), log(ref), exportProgram(spec), importProgram(source), program(op,
//     source), migrate(), exportFiles(), space(), keep(), close(). put analyses the source, compiles it into the branch's program and drops the
//     text: it returns the version's id, or 'unchanged' when the source's SHA-1 is its latest version's; log lists a
//     source's versions; get and list give each source's register (where it is, its SHA-1, what read it, its statement table; list without
//     the table, with its number of versions).
//   `files` ([{ path, data }] from exportFiles) seeds the repository, so it can be saved, restored or inspected with plain git.
//   persist 'auto' keeps it in this browser: on disk in OPFS (the threaded build), else in IndexedDB; see openStore.
//   forgetStorage(path) deletes what persist kept (both places); the page calls it before loading the engine.
//   reasonLoad(store) -> the reasoner's knowledge from the branch's program (see below).
// Counterfactuals are git branches: store.branch(name, from?) creates one (from HEAD, another branch, a version or a commit)
//   and store.on(name) is the same store API acting on that branch (reasonLoad(view) loads its knowledge).
//   store.whatIf(name) previews merging it into HEAD: the semantic diff, the violations it would add, the impact on what it
//   touches and the sources both sides changed; the reasoner is left holding HEAD's knowledge with the counterfactual as its
//   fork, so reason('fork.ask', ...) and the other fork ops explore it. store.merge(name, { force }) merges only when that
//   preview is clean (or forced), compiling the branch's sources onto HEAD's program from their registers. store.branches()
//   lists them, store.deleteBranch(name) removes one.
// Async and streamable: put accepts a string, bytes, ReadableStream, or (async) iterable of chunks; list() and log() are async generators.
export async function loadMeaning(opts = {}) {
  const threads = typeof SharedArrayBuffer === 'function' && globalThis.crossOriginIsolated !== false;
  // opts.suffix (e.g. '?v=<build>') is added to the module and wasm URLs; opts.module / opts.moduleSt replace the two builds.
  const sfx = opts.suffix || '', moduleOptions = { ...(sfx ? { locateFile: f => f + sfx } : {}), ...(opts.moduleOptions || {}) };
  const url = threads ? (opts.module || './meaning-core.mjs' + sfx) : (opts.moduleSt || './meaning-core-st.mjs' + sfx);
  const createMeaning = opts.factory || (await import(url)).default;
  const M = await createMeaning(moduleOptions);
  const heap = () => new Uint8Array(M.wasmMemory.buffer);  // a fresh view: another thread may have grown the memory
  const cstr = s => { const n = M.lengthBytesUTF8(s) + 1, p = M._malloc(n); M.stringToUTF8(s, p, n); return p; };
  const withStr = (s, fn) => { const p = cstr(s); try { return fn(p); } finally { M._free(p); } };
  const text = p => p ? M.UTF8ToString(p) : null;
  const check = rc => { if (rc < 0) throw new Error(text(M._store_error())); return rc; };

  function analyze(src, ref = '') {
    const a = cstr(src), b = cstr(ref);
    try { return JSON.parse(text(M._meaning_analyze(a, b))); } finally { M._free(a); M._free(b); }
  }

  // Where the repository lives. persist 'auto' (or 'opfs' / 'idb'): kept in this browser across visits, by what the build has.
  // The threaded build mounts the origin private file system (OPFS) at /opfs: the repository is files on disk and nothing of it
  // is held in memory. The single-threaded build keeps it in memory and saves it to IndexedDB after each write. persist null:
  // in memory only. store.saved says which ('opfs', 'idb' or null); store.note says why, when persistence was asked for and
  // OPFS could not be mounted (the store then lives in memory and is lost on reload).
  const isDir = mode => (mode & 0o170000) === 0o040000;
  const exists = p => { try { M.FS.stat(p); return true; } catch { return false; } };
  // A file written whole. Not FS.writeFile: under WasmFS it appends to a file that exists, and leaves an OPFS file locked, so
  // git could not replace or remove it.
  const writeAll = (p, data) => { const f = M.FS.open(p, 'w'); try { M.FS.write(f, data, 0, data.length, 0); } finally { M.FS.close(f); } };
  const mkdirp = p => { let at = ''; for (const part of p.split('/').filter(Boolean)) { at += '/' + part; if (!exists(at)) M.FS.mkdir(at); } };
  async function mountOpfs() {
    if (!M._store_opfs_begin) throw new Error('this build has no OPFS');
    if (!globalThis.navigator?.storage?.getDirectory) throw new Error('this browser has no origin private file system');
    await navigator.storage.getDirectory();  // refused in some private windows
    if (M._store_opfs_state() === 0) withStr('/opfs', p => M._store_opfs_begin(p));
    for (const t0 = Date.now(); ;) {
      const s = M._store_opfs_state();
      if (s === 2) return;
      if (s < 0) throw new Error('OPFS could not be mounted');
      if (Date.now() - t0 > 20000) throw new Error('OPFS did not answer within 20 s');
      await new Promise(r => setTimeout(r, 20));
    }
  }
  // A repository an earlier version of the page kept in IndexedDB (Emscripten's IDBFS: the database named after the mount
  // point, object store FILE_DATA, one entry per file and directory keyed by its full path, a file's bytes in `contents`) is
  // copied into OPFS once, one entry at a time, its .git/HEAD last (a copy cut short is made again next time). The IndexedDB
  // copy is left as it was. Returns the number of files copied.
  async function fromIdb(name, dir) {
    if (typeof indexedDB === 'undefined') return 0;
    const db = await new Promise(res => {
      const r = indexedDB.open(name);
      r.onupgradeneeded = () => r.transaction.abort();  // no such database: make none
      r.onsuccess = () => res(r.result); r.onerror = () => res(null);
      setTimeout(() => { res(null); r.onsuccess = () => r.result.close(); }, 5000);  // held up (another tab deleting it)
    });
    if (!db) return 0;
    try {
      if (!db.objectStoreNames.contains('FILE_DATA')) return 0;
      const ask = fn => new Promise((res, rej) => { const r = fn(db.transaction('FILE_DATA', 'readonly').objectStore('FILE_DATA')); r.onsuccess = () => res(r.result); r.onerror = () => rej(r.error); });
      const head = name + '/.git/HEAD', keys = (await ask(o => o.getAllKeys())).filter(k => typeof k === 'string' && k.startsWith(name + '/'));
      if (!keys.includes(head)) return 0;
      keys.sort((a, b) => (a === head) - (b === head) || (a < b ? -1 : a > b ? 1 : 0));
      let n = 0;
      for (const k of keys) {
        const e = await ask(o => o.get(k)), full = dir + k.slice(name.length);
        if (!e) continue;
        if (isDir(e.mode)) { mkdirp(full); continue; }
        mkdirp(full.slice(0, full.lastIndexOf('/')));
        writeAll(full, e.contents instanceof Uint8Array ? e.contents : new Uint8Array(e.contents || [])); n++;
      }
      return n;
    } finally { db.close(); }
  }

  const loaders = new WeakMap();  // store -> its reasonLoad (a store can only load the reasoner of its own module)
  async function openStore({ persist = null, files = null, path = '/repo' } = {}) {
    let saved = null, note = '', dir = path, migrated = 0;
    if (persist && M._store_opfs_begin) {
      try {
        await mountOpfs();
        dir = '/opfs' + path; mkdirp(dir); saved = 'opfs';
        if (!exists(dir + '/.git/HEAD')) migrated = await fromIdb(path, dir);
      } catch (e) { note = 'not saved: ' + (e && e.message || e); dir = path; }
    }
    if (saved !== 'opfs') {
      M.FS.mkdir(dir);
      if (persist && M.IDBFS) {
        M.FS.mount(M.IDBFS, {}, dir); saved = 'idb';
        await new Promise((res, rej) => M.FS.syncfs(true, e => e ? rej(e) : res()));
      }
    }
    for (const f of files || []) {
      const full = dir + '/' + f.path;
      mkdirp(full.slice(0, full.lastIndexOf('/'))); writeAll(full, typeof f.data === 'string' ? new TextEncoder().encode(f.data) : f.data);
    }
    withStr(dir, p => check(M._store_open(p)));
    const sync = () => saved === 'idb' ? new Promise((res, rej) => M.FS.syncfs(false, e => e ? rej(e) : res())) : undefined;

    // The wasm store has one global cursor, so operations are serialized.
    let tail = Promise.resolve();
    const lock = () => { let release; const prev = tail; tail = new Promise(r => (release = r)); return prev.then(() => release); };

    // A source as bytes, a piece at a time: a string in pieces of at most 64 Ki UTF-16 units, never between the two halves of
    // a surrogate pair (each piece encodes whole); bytes, a stream or an (async) iterable as they come. Bytes are sent as
    // they are: the engine joins them, and its stream cuts only between UTF-8 characters.
    const encoder = new TextEncoder();
    async function* bytesOf(source) {
      if (typeof source === 'string') {
        for (let i = 0; i < source.length;) {
          let j = Math.min(source.length, i + 65536);
          if (j < source.length && (source.charCodeAt(j - 1) & 0xfc00) === 0xd800) j--;
          yield encoder.encode(source.slice(i, j)); i = j;
        }
        return;
      }
      if (source instanceof ArrayBuffer) { yield new Uint8Array(source); return; }
      if (ArrayBuffer.isView(source)) { yield new Uint8Array(source.buffer, source.byteOffset, source.byteLength); return; }
      if (typeof source.getReader === 'function') {
        const r = source.getReader();
        try { for (;;) { const { done, value } = await r.read(); if (done) return; yield value; } } finally { r.releaseLock(); }
      }
      let carry = '';  // pieces given as strings: a high surrogate that ends one waits for its low half in the next
      for await (const c of source) {
        if (typeof c !== 'string') { if (carry) yield encoder.encode(carry); carry = ''; yield* bytesOf(c); continue; }
        let t = carry + c; carry = '';
        if ((t.charCodeAt(t.length - 1) & 0xfc00) === 0xd800) { carry = t.slice(-1); t = t.slice(0, -1); }
        yield* bytesOf(t);
      }
      if (carry) yield encoder.encode(carry);
    }
    // Long work gives the page a turn every 50 ms: a file's pieces can all be ready at once, and a loop that only awaits
    // resolved promises never lets the page paint or answer until it ends.
    let turn = 0;
    // A turn to the page every 50 ms. A message on a channel, not a timer: a hidden tab runs timers at most once a second
    // (once a minute after five minutes hidden), which would stretch a long ingest in a background tab many times over.
    const yieldTurn = (() => {
      if (typeof MessageChannel === 'undefined' || typeof document === 'undefined') return () => new Promise(r => setTimeout(r, 0));  // (not a page: no throttling, and an open port would keep Node running)
      const ch = new MessageChannel(), waiting = [];
      ch.port1.onmessage = () => { const r = waiting.shift(); if (r) r(); };
      return () => new Promise(r => { waiting.push(r); ch.port2.postMessage(0); });
    })();
    const breathe = async () => { if (performance.now() - turn > 50) { await yieldTurn(); turn = performance.now(); } };
    // Copies each piece of `source` into the module's memory and hands it to send(ptr, len) (a store_*_chunk call). An aborted
    // signal stops it between pieces.
    const pump = async (source, send, signal) => {
      let n = 0;
      for await (const whole of bytesOf(source)) {
        // at most 256 KiB a call (a file's stream gives pieces of megabytes): the page gets its turn and Stop is taken soon
        for (let o = 0; o < whole.length; o += 262144) {
          if (signal && signal.aborted) throw new Error('stopped');
          const b = whole.subarray(o, Math.min(whole.length, o + 262144));
          const p = M._malloc(b.length + 1); heap().set(b, p);
          try { check(send(p, b.length)); } finally { M._free(p); }
          n += b.length;
          await breathe();
        }
      }
      return n;
    };
    // Feeds a program's bytes to the engine (store_import_begin, then store_put_chunk per piece).
    const feed = async source => { check(M._store_import_begin()); await pump(source, M._store_put_chunk); };

    // Runs fn with the store acting on `branch` ("" = HEAD), under the lock.
    const on = async (branch, fn) => {
      const release = await lock();
      try { withStr(branch, p => check(M._store_use(p))); return await fn(); } finally { M._store_use(0); release(); }
    };
    const json = out => { if (out === null) throw new Error(text(M._store_error())); return JSON.parse(out); };
    const view = branch => ({
      name: branch || null,  // the branch a view acts on (null: HEAD)
      put: (ref, source) => on(branch, async () => {
        withStr(ref, p => check(M._store_put_begin(p)));
        await pump(source, M._store_put_chunk);
        const out = text(M._store_put_end());
        if (out === null) throw new Error(text(M._store_error()));
        await sync();
        return out;
      }),
      // Streams documents into the branch part by part (src/stream.cpp cuts each at most maxSegment bytes, at the best
      // boundary; src/store.cpp's StoreIngest compiles them): each part is a version of its own ref (the document's, or
      // ref#pNNNNN when it was cut), compiled as a put of that part would be and then dropped, and the parts are committed
      // together every commitBytes of text (64 MiB) and at the end, so a large file never sits whole in memory or makes a
      // commit per part.
      // docs: { ref, source, meta } or an (async) iterable of them; source as put takes it. Returns { documents, parts,
      // stored, unchanged, bytes, commits (version ids), head, peak_held, max_segment, commit_bytes, parts_list: [{ part, ref,
      // doc, index, base_offset, base_line, bytes, sha1, commit }] (the first 1000; listed) }. A source that fails part way
      // leaves what came before it stored and committed, then throws; so does an aborted signal (opts.signal), with "stopped".
      ingest: (docs, { maxSegment, batch, commitBytes, onProgress, signal } = {}) => on(branch, async () => {
        withStr(JSON.stringify({ max_segment: maxSegment, batch, commit_bytes: commitBytes }), p => check(M._store_ingest_begin(p)));
        let documents = 0, bytes = 0, failure = null;
        try {
          for await (const d of typeof docs.ref === 'string' ? [docs] : docs) {
            withStr(d.ref, p => check(M._store_ingest_doc(p)));
            await pump(d.source, (p, n) => { const rc = M._store_ingest_chunk(p, n); bytes += n; if (onProgress) onProgress({ documents, bytes, ref: d.ref }); return rc; }, signal);
            withStr(d.meta === undefined ? '' : typeof d.meta === 'string' ? d.meta : JSON.stringify(d.meta), p => check(M._store_ingest_doc_end(p)));
            if (onProgress) onProgress({ documents: ++documents, bytes, ref: d.ref });
          }
        } catch (e) { failure = e; }
        // closing the last commit runs its reasoning in one call: say so, and let the page paint first
        if (onProgress) { onProgress({ documents, bytes, ref: '', finishing: true }); await new Promise(r => setTimeout(r, 30)); }
        const out = text(M._store_ingest_end());  // what came before a failure is stored and committed
        await sync();
        if (failure) throw failure;
        return json(out);
      }),
      // A source's latest register (with its statement table), or null.
      get: ref => on(branch, () => { const o = withStr(ref, p => text(M._store_get(p))); return o === null ? null : JSON.parse(o); }),
      // The branch's program (src/synaptic.cpp) as git holds it: exportProgram({ at, shard }) -> its envelope (at: a version or
      // commit the branch reaches; its head by default; shard: which of its shard programs, needed when it has several). importProgram(source) takes a program (.synprog bytes, base64 or an
      // envelope; string, bytes, stream or iterable, as put) onto the branch: an empty one, or one whose program it extends,
      // each segment it lacks a commit -> { imported, unchanged, segments, commit, from }. program(op, source) reads one
      // without storing it: 'inspect', 'run:<mode>', 'verify' (against the branch) or 'load' (the reasoner's resident program,
      // for synprog.reason, .query, .cite and .fork).
      exportProgram: (spec = {}) => on(branch, () => withStr(JSON.stringify(spec), p => json(text(M._store_synprog_export(p))))),
      importProgram: source => on(branch, async () => { await feed(source); const r = json(text(M._store_import_end())); await sync(); return r; }),
      program: (op, source) => on(branch, async () => { await feed(source); return withStr(op, p => json(text(M._store_synprog_read(p)))); }),
      // A 1.x branch (its sources and records as files) compiled into a program, one commit per 1.x commit, whose versions
      // keep the 1.x commits' ids -> { versions, commits, head, bytes, from }.
      migrate: () => on(branch, async () => { const r = json(text(M._store_migrate())); await sync(); return r; }),
      // The branch's chain checked whole (every run's link and signature, every shard's blobs against what the runs recorded):
      // chain({ require_signed }) -> { ok, root, runs, chain_from, signed, unsigned, signers, shards, segments, problems }.
      chain: (opts = {}) => on(branch, () => withStr(JSON.stringify(opts), p => json(text(M._store_chain_verify(p))))),
      // Iterators hold the lock (and the branch) until they finish or are abandoned.
      // list({ limit, onTotal }): the first `limit` sources by ref (0: all; only the shards holding them are read), and
      // onTotal(n) is told how many the branch has.
      async *list({ limit = 0, onTotal } = {}) {
        const release = await lock();
        try {
          withStr(branch, p => check(M._store_use(p)));
          const total = check(M._store_list_first(limit));
          if (onTotal) onTotal(total);
          for (let o; (o = text(M._store_next())) !== null;) { yield JSON.parse(o); await Promise.resolve(); }
        } finally { M._store_use(0); release(); }
      },
      async *log(ref) {
        const release = await lock();
        try {
          withStr(branch, p => check(M._store_use(p)));
          withStr(ref, p => check(M._store_log_begin(p)));
          for (let o; (o = text(M._store_next())) !== null;) { const [commit, time] = o.split(' '); yield { commit, time: +time }; await Promise.resolve(); }
        } finally { M._store_use(0); release(); }
      },
    });
    const store = {
      ...view(''),
      saved, note, migrated,
      // This page's storage as the browser counts it (OPFS and IndexedDB together): space() -> { usage, quota, persisted } in
      // bytes (quota: what the browser lets the page use, usage included), or null where the browser does not say. keep() asks
      // the browser to keep it (navigator.storage.persist: not deleted when the disk runs low) -> whether it will.
      space: async () => {
        const s = globalThis.navigator && navigator.storage;
        if (!s || !s.estimate) return null;
        const e = await s.estimate();
        return { usage: e.usage || 0, quota: e.quota || 0, persisted: s.persisted ? await s.persisted() : false };
      },
      keep: async () => {
        const s = globalThis.navigator && navigator.storage;
        if (!saved || !s || !s.persist) return false;
        try { return (s.persisted && await s.persisted()) || await s.persist(); } catch (e) { return false; }
      },
      on: name => { const v = view(name); loaders.set(v, () => on(name, () => json(text(M._store_reason_load())))); return v; },
      branches: () => on('', () => json(text(M._store_branches()))),
      branch: (name, from = '') => on('', async () => {
        const a = cstr(name), b = cstr(from);
        try { const o = text(M._store_branch_create(a, b)); if (o === null) throw new Error(text(M._store_error())); await sync(); return o; }
        finally { M._free(a); M._free(b); }
      }),
      deleteBranch: name => on('', async () => { withStr(name, p => check(M._store_branch_delete(p))); await sync(); }),
      whatIf: name => on('', () => withStr(name, p => json(text(M._store_whatif(p))))),
      // Signing: keygen() -> { seed, public } (the seed is secret); signWith(seed) signs the runs written from now on ('' stops);
      // trust(keys) names the public keys (an array or a comma-separated string) whose signatures chain() and native images accept.
      // The reasoner's window: reasonLoad holds the statement tables of the newest `bytes` of sources (0: all; 4 MiB in a tab);
      // past it an entity question also reads the shards that name its entity, up to `statements` statements and `shards` shards.
      window: (bytes, { statements = 0, shards = 0 } = {}) => M._store_window(bytes, statements, shards),
      keygen: () => json(text(M._store_keygen())),
      signWith: (seed = '') => withStr(seed, p => check(M._store_sign_with(p))),
      trust: (keys = []) => withStr(Array.isArray(keys) ? keys.join(',') : keys, p => check(M._store_trust(p))),
      merge: (name, { force = false } = {}) => on('', async () => {
        const r = withStr(name, p => json(text(M._store_merge(p, force ? 1 : 0))));
        if (r.merged) await sync();
        return r;
      }),
      async exportFiles() {
        const release = await lock();
        try {
          const out = [], walk = (dir, rel) => {
            for (const name of M.FS.readdir(dir)) {
              if (name === '.' || name === '..') continue;
              const full = dir + '/' + name, r = rel ? rel + '/' + name : name;
              if (isDir(M.FS.stat(full).mode)) walk(full, r); else out.push({ path: r, data: M.FS.readFile(full) });
            }
          };
          walk(dir, ''); return out;
        } finally { release(); }
      },
      // closing writes the held compiler's image (src/store.cpp, tip_save), so IndexedDB is saved after it
      async close() { const release = await lock(); try { M._store_close(); await sync(); } finally { release(); } },
    };
    loaders.set(store, () => on('', () => json(text(M._store_reason_load()))));
    return store;
  }
  // Reasoning lives in C++ (src/reason.cpp); this forwards op + tab-separated args and parses the JSON that comes back.
  // ops: reset alias add ingest stats query select entity history introduced supersessions caveats qualify explain conflicts conflicts.history
  // rule_violations traverse impact impact.report impact.invalidate audit ask diff semdiff commits fork violations merge contexts
  // (fork.<op> runs <op> on the fork; reset, fork, violations and merge are main-store only)
  const call = (op, args) => { const a = cstr(op), b = cstr(args.join('\t')); try { return JSON.parse(text(M._meaning_reason(a, b))); } finally { M._free(a); M._free(b); } };
  // traverse/impact results mostly repeat hops (a node's path is its parent's path plus one hop), so they come over as
  // "<op>.compact": each hop once, and per node [entity, depth, parent node, hop, path strength]. This rebuilds exactly what the plain op's
  // JSON would parse to, with every path holding its own copies of the hops.
  const copy = v => {
    if (v === null || typeof v !== 'object') return v;
    if (Array.isArray(v)) return v.map(copy);
    const o = {}; for (const k in v) o[k] = copy(v[k]); return o;
  };
  const expand = ({ hops, nodes }) => {
    const via = new Array(nodes.length);  // per node: its path's hops, shared templates
    return nodes.map(([entity, depth, parent, hop, strength], i) => {
      via[i] = parent < 0 ? [hops[hop]] : [...via[parent], hops[hop]];
      return { entity, depth, strength, path: via[i].map(copy) };
    });
  };
  const reason = (op, ...args) => {
    if (!/^(fork\.)?(traverse|impact)$/.test(op)) return call(op, args);
    const r = call(op + '.compact', args);
    return r.hops ? expand(r) : r;  // an error object passes through as it is
  };
  // Replace the reasoner's knowledge with a git store's: every version's statement table in the branch's program, oldest
  // first, each with its version and time (as the session that stored them would have added them), current knowledge being
  // each source's latest. So history, introduced and "what changed" survive a reload. Returns stats. The store must come
  // from this module.
  async function reasonLoad(store) {
    const load = loaders.get(store);
    if (!load) throw new Error('reasonLoad: the store was not opened by this module');
    return load();
  }
  // The QPU simulator's WebGPU side (src/qpu.cpp makes the kernel, the plan and the checks; qpu.js runs them on a device):
  //   qpu.wgsl() -> the kernel source; qpu.plan(spec) -> the encoded plan (bytes) for a spec, or null when it is not valid;
  //   qpu.check(spec, amplitudes, ms) -> the GPU's result checked against the f64 reference, the analytic result and the
  //   plan's f32 emulation.
  const qpu = {
    wgsl: () => text(M._qpu_wgsl()),
    plan: spec => { const p = withStr(spec, s => M._qpu_plan(s)); return p ? heap().slice(p, p + M._qpu_len()) : null; },
    check: (spec, amps, ms) => {
      const n = amps.length * 4, p = M._malloc(n);
      try { heap().set(new Uint8Array(amps.buffer, amps.byteOffset, n), p); return JSON.parse(withStr(spec, s => text(M._qpu_check(s, p, amps.length, ms)))); }
      finally { M._free(p); }
    },
    // The reasoning pipeline (src/qpipe.cpp): pipe.plan(options) -> plan bytes; pipe.check(options, readback, telemetry) -> the
    // GPU's masks and decisions against the CPU fallback's run of the same plan and the classical reasoner.
    pipe: {
      wgsl: () => text(M._qpu_pipe_wgsl()),
      plan: spec => { const p = withStr(spec, s => M._qpu_pipe_plan(s)); return p ? heap().slice(p, p + M._qpu_len()) : null; },
      check: (spec, bytes, tel) => {
        const p = M._malloc(bytes.length);
        try { heap().set(bytes, p); return JSON.parse(withStr(spec, s => withStr(JSON.stringify(tel || {}), t => text(M._qpu_pipe_check(s, p, bytes.length, t))))); }
        finally { M._free(p); }
      },
    },
  };
  return { analyze, openStore, reason, reasonLoad, qpu };
}

// Deletes what openStore({ persist, path }) kept in this browser: the OPFS directory and the IndexedDB database. Call it before
// a store is opened (an open store's OPFS files cannot be removed), e.g. at page load; a removal refused because the last page's
// files are still closing is tried again for a few seconds.
export async function forgetStorage(path = '/repo') {
  const name = path.replace(/^\/+/, '');
  if (globalThis.navigator?.storage?.getDirectory)
    for (let i = 0; i < 20; i++) {
      try { await (await navigator.storage.getDirectory()).removeEntry(name, { recursive: true }); break; }
      catch (e) { if (e && e.name === 'NotFoundError') break; if (i === 19) console.warn('forgetStorage: OPFS', e); await new Promise(r => setTimeout(r, 250)); }
    }
  if (typeof indexedDB !== 'undefined')
    await new Promise(res => { const r = indexedDB.deleteDatabase(path); r.onsuccess = r.onerror = r.onblocked = res; setTimeout(res, 3000); });
}
