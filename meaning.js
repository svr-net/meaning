// Thin async wrapper over meaning-core (analyzer, reasoner and the store, all C++ in one WebAssembly module): it only moves
// strings and bytes across and keeps store calls in order. Used by index.html.
// The threaded build (meaning-core.mjs) runs the engine's actor kernels on Web Workers over shared memory; where
// SharedArrayBuffer is unavailable (a page that is not cross-origin isolated) the single-threaded build (meaning-core-st.mjs)
// runs the same kernels on the calling thread. Results are identical either way.

// Loads meaning-core. Returns { analyze, openStore, reason, qpu }.
//   analyze(text, ref) -> record (sync)
//   openStore({ persist: 'auto' | null, files }) -> the async store (src/store.cpp): a directory holding only .synprog files,
//     one per branch, each a meaning sketch (src/sketch.cpp): the meaning of everything read into the branch in a thousandth of
//     its bytes, as QPU circuits compiled ahead. put(ref, source) and ingest(docs, opts) stream text in part by part (nothing
//     of it is kept); info(), ask(name), path(a, b), impact(name), findings(), entities(), disasm() load the branch's program
//     and run it; exportProgram() -> its bytes, importProgram(source) adds one; verify() checks it whole. Branches are
//     files: store.on(name) is the same API acting on one, store.branch(name, from), store.merge(name), store.branches(),
//     store.deleteBranch(name).
//   `files` ([{ path, data }] from exportFiles) seeds the store's directory.
//   persist 'auto' keeps it in this browser: on disk in OPFS (the threaded build), else in IndexedDB; see openStore.
//   forgetStorage(path) deletes what persist kept (both places); the page calls it before loading the engine.
//   reason(op, ...args): the session reasoner (src/reason.cpp) over what this page added to it, in memory; the store keeps
//     none of it.
// Async and streamable: put and ingest accept a string, bytes, ReadableStream, or (async) iterable of chunks.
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

  // Where the store lives. persist 'auto' (or 'opfs' / 'idb'): kept in this browser across visits, by what the build has.
  // The threaded build mounts the origin private file system (OPFS) at /opfs: the store is files on disk and nothing of it
  // is held in memory. The single-threaded build keeps it in memory and saves it to IndexedDB after each write. persist null:
  // in memory only. store.saved says which ('opfs', 'idb' or null); store.note says why, when persistence was asked for and
  // OPFS could not be mounted (the store then lives in memory and is lost on reload).
  const isDir = mode => (mode & 0o170000) === 0o040000;
  const exists = p => { try { M.FS.stat(p); return true; } catch { return false; } };
  // A file written whole. Not FS.writeFile: under WasmFS it appends to a file that exists, and leaves an OPFS file locked, so
  // it could not be replaced or removed.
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
  async function openStore({ persist = null, files = null, path = '/repo' } = {}) {
    let saved = null, note = '', dir = path;
    if (persist && M._store_opfs_begin) {
      try {
        await mountOpfs();
        dir = '/opfs' + path; mkdirp(dir); saved = 'opfs';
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

    // The wasm store has one current branch and one feed, so operations are serialized.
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

    // Runs fn with the store acting on `branch` ("" = main), under the lock.
    const on = async (branch, fn) => {
      const release = await lock();
      try { withStr(branch, p => check(M._store_use(p))); return await fn(); } finally { M._store_use(0); release(); }
    };
    const json = out => { if (out === null) throw new Error(text(M._store_error())); return JSON.parse(out); };
    const view = branch => ({
      name: branch || null,  // the branch a view acts on (null: main)
      // One source streamed into the branch's meaning -> { ref, documents, parts, bytes, peak_held, commits, tracked, written,
      // trust, program: its summary (bytes, text_bytes, ratio, facts, entities, sources, digest, ...) }.
      put: (ref, source, { signal } = {}) => on(branch, async () => {
        withStr(ref, p => check(M._store_put_begin(p)));
        let failure = null;
        try { await pump(source, M._store_put_chunk, signal); } catch (e) { failure = e; }
        const out = text(M._store_put_end());  // what came before a failure is added and written
        await sync();
        if (failure) throw failure;
        return json(out);
      }),
      // Documents streamed into the branch's meaning part by part (src/stream.cpp cuts each at most maxSegment bytes, at the
      // best boundary): each part is analysed, added to the branch's sketch and let go; the branch's program is written every
      // commitBytes of text (64 MiB) or a quarter more, and at the end. docs: { ref, source, meta } or an (async) iterable of
      // them. Returns what put returns, for all of them. A source that fails part way leaves what came before it written,
      // then throws; so does an aborted signal (opts.signal), with "stopped".
      ingest: (docs, { maxSegment, batch, commitBytes, ratio, trackMax, onProgress, signal } = {}) => on(branch, async () => {
        withStr(JSON.stringify({ max_segment: maxSegment, batch, commit_bytes: commitBytes, ratio, track_max: trackMax }), p => check(M._store_ingest_begin(p)));
        let documents = 0, bytes = 0, failure = null;
        try {
          for await (const d of typeof docs.ref === 'string' ? [docs] : docs) {
            withStr(d.ref, p => check(M._store_ingest_doc(p)));
            await pump(d.source, (p, n) => { const rc = M._store_ingest_chunk(p, n); bytes += n; if (onProgress) onProgress({ documents, bytes, ref: d.ref }); return rc; }, signal);
            withStr(d.meta === undefined ? '' : typeof d.meta === 'string' ? d.meta : JSON.stringify(d.meta), p => check(M._store_ingest_doc_end(p)));
            if (onProgress) onProgress({ documents: ++documents, bytes, ref: d.ref });
          }
        } catch (e) { failure = e; }
        if (onProgress) { onProgress({ documents, bytes, ref: '', finishing: true }); await new Promise(r => setTimeout(r, 30)); }
        const out = text(M._store_ingest_end());
        await sync();
        if (failure) throw failure;
        return json(out);
      }),
      // The branch's program: { branch, exists, old_store, trust, program }.
      info: () => on(branch, () => json(text(M._store_info()))),
      // Reading it: each loads the program (once per version) and runs it.
      ask: (name, { limit = 20 } = {}) => on(branch, () => withStr(name, p => json(text(M._store_ask(p, limit))))),
      path: (a, b) => on(branch, () => withStr(a, p => withStr(b, q => json(text(M._store_path(p, q)))))),
      // A Conforma source run on the program (src/conforma.cpp): { ok, text }.
      conforma: src => on(branch, () => withStr(src, p => { const o = text(M._store_conforma(p)); if (o === null) throw new Error(text(M._store_error())); return { ok: !!M._store_conforma_ok(), text: o }; })),
      // The reasoner run on the program's knowledge (expanded from its typed statements): run(op, arg, refs) for an op that
      // reads (conflicts, supersessions, impact.report, audit, select, ask, ...); refs: document names it may show.
      run: (op, arg = '', { refs = [] } = {}) => on(branch, () => withStr(op, o => withStr(arg, a => withStr(refs.join('\n'), r => json(text(M._store_run(o, a, r))))))),
      impact: (name, { hops = 5 } = {}) => on(branch, () => withStr(name, p => json(text(M._store_impact(p, hops))))),
      findings: () => on(branch, () => json(text(M._store_findings()))),
      entities: ({ limit = 50 } = {}) => on(branch, () => json(text(M._store_entities(limit)))),
      disasm: () => on(branch, () => { const o = text(M._store_disasm()); if (o === null) throw new Error(text(M._store_error())); return o; }),
      verify: () => on(branch, () => json(text(M._store_verify()))),
      // The branch's .synprog as stored (bytes); importProgram(source) adds one to the branch (or makes it the branch's).
      exportProgram: () => on(branch, () => {
        const p = M._store_export();
        if (!p) throw new Error(text(M._store_error()));
        return heap().slice(p, p + M._store_ret_len());
      }),
      importProgram: source => on(branch, async () => { await feed(source); const r = json(text(M._store_import_end())); await sync(); return r; }),
      // A program read without storing it: op 'inspect' or 'verify' (JSON), 'disasm' (text).
      program: (op, source) => on(branch, async () => {
        await feed(source);
        const o = withStr(op, p => text(M._store_synprog_read(p)));
        if (o === null) throw new Error(text(M._store_error()));
        return op === 'disasm' ? o : JSON.parse(o);
      }),
    });
    const store = {
      ...view(''),
      saved, note,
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
      on: name => view(name),
      branches: () => on('', () => json(text(M._store_branches()))),
      branch: (name, from = '') => on('', async () => { const r = withStr(name, a => withStr(from, b => json(text(M._store_branch_create(a, b))))); await sync(); return r; }),
      deleteBranch: name => on('', async () => { withStr(name, p => check(M._store_branch_delete(p))); await sync(); }),
      // Adds what branch `name` read since this one last took it -> { into, from, since_fork, program }.
      merge: name => on('', async () => { const r = withStr(name, p => json(text(M._store_merge(p)))); await sync(); return r; }),
      // Signing: keygen() -> { seed, public } (the seed is secret); signWith(seed) signs the versions written from now on ('' stops);
      // trust(keys) names the public keys (an array or a comma-separated string) whose signatures info() and verify() call trusted.
      keygen: () => json(text(M._store_keygen())),
      signWith: (seed = '') => withStr(seed, p => check(M._store_sign_with(p))),
      trust: (keys = []) => withStr(Array.isArray(keys) ? keys.join(',') : keys, p => check(M._store_trust(p))),
      async exportFiles() {
        const release = await lock();
        try {
          const out = [], walk = (d, rel) => {
            for (const name of M.FS.readdir(d)) {
              if (name === '.' || name === '..') continue;
              const full = d + '/' + name, r = rel ? rel + '/' + name : name;
              if (isDir(M.FS.stat(full).mode)) walk(full, r); else out.push({ path: r, data: M.FS.readFile(full) });
            }
          };
          walk(dir, ''); return out;
        } finally { release(); }
      },
      async close() { const release = await lock(); try { M._store_close(); await sync(); } finally { release(); } },
    };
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
  return { analyze, openStore, reason, qpu };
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
