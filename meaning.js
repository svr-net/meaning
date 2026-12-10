// Thin async wrapper over meaning-core (analyzer, reasoner and libgit2 git store, all C++ in one WebAssembly module): it only
// moves strings and bytes across and keeps store calls in order. Used by index.html.
// The threaded build (meaning-core.mjs) runs the engine's actor kernels on Web Workers over shared memory; where
// SharedArrayBuffer is unavailable (a page that is not cross-origin isolated) the single-threaded build (meaning-core-st.mjs)
// runs the same kernels on the calling thread. Results are identical either way.

// Loads meaning-core (analyzer + libgit2 git store, one WebAssembly module). Returns { analyze, openStore, reason, reasonLoad, qpu }.
//   analyze(text, ref) -> record (sync)
//   openStore({ persist: 'idb' | null, files }) -> async git store: put(ref, source), ingest(docs, opts), get(ref), source(ref), reanalyze(ref?), list(), log(ref),
//     exportSnapshot(), importSnapshot(source), exportProgram(spec), importProgram(source, base), program(op, source, base),
//     exportSynaptic(spec, base), synaptic(op, source), synapticCodecs(spec),
//     exportFiles(), close(). The raw source is stored next to its analysis: put returns 'unchanged' when the source is unchanged
//     (even if the analyzer has changed since), log lists versions of the source, and reanalyze() re-runs the current analyzer
//     over stored sources in one commit that is not a version.
//   `files` ([{ path, data }] from exportFiles) seeds the in-memory repository, so it can be saved, restored or inspected with plain git.
//   reasonLoad(store) -> replays the store's version history into the reasoner (see below).
// Counterfactuals are git branches: store.branch(name, from?) creates one (from HEAD, another branch or a commit) and
//   store.on(name) is the same store API acting on that branch (put, get, source, reanalyze, list, log; reasonLoad(view)
//   loads its history). store.whatIf(name) previews merging it into HEAD: the semantic diff, the violations it would add,
//   the impact on what it touches and the sources both sides changed; the reasoner is left holding HEAD's knowledge with the
//   counterfactual as its fork, so reason('fork.ask', ...) and the other fork ops explore it. store.merge(name, { force })
//   merges only when that preview is clean (or forced). store.branches() lists them, store.deleteBranch(name) removes one.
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

  const loaders = new WeakMap();  // store -> its reasonLoad (a store can only load the reasoner of its own module)
  async function openStore({ persist = null, files = null, path = '/repo' } = {}) {
    M.FS.mkdir(path);
    if (persist === 'idb') {
      M.FS.mount(M.IDBFS, {}, path);
      await new Promise((res, rej) => M.FS.syncfs(true, e => e ? rej(e) : res()));
    }
    for (const f of files || []) {
      const full = path + '/' + f.path, dir = full.slice(0, full.lastIndexOf('/'));
      M.FS.mkdirTree(dir); M.FS.writeFile(full, f.data);
    }
    withStr(path, p => check(M._store_open(p)));
    const sync = () => persist === 'idb' ? new Promise((res, rej) => M.FS.syncfs(false, e => e ? rej(e) : res())) : undefined;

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
    // Copies each piece of `source` into the module's memory and hands it to send(ptr, len) (a store_*_chunk call).
    const pump = async (source, send) => {
      let n = 0;
      for await (const b of bytesOf(source)) {
        const p = M._malloc(b.length + 1); heap().set(b, p);
        try { check(send(p, b.length)); } finally { M._free(p); }
        n += b.length;
      }
      return n;
    };
    // Feeds bytes to the engine (store_import_begin, then store_put_chunk per piece): a snapshot, or a program.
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
      // boundary; src/store.cpp's StoreIngest commits them): each part is a version of its own ref (the document's, or
      // ref#pNNNNN when it was cut), stored as a put of that part would store it, and the parts are committed together every
      // commitBytes of text (64 MiB) and at the end, so a large file never sits whole in memory or makes a commit per part.
      // docs: { ref, source, meta } or an (async) iterable of them; source as put takes it. Returns { documents, parts,
      // stored, unchanged, bytes, commits, head, peak_held, max_segment, commit_bytes, capsules: [{ part, ref, doc, index,
      // base_offset, base_line, bytes, commit, capsule_id, record_id }] (the first 1000; listed), each part's capsule as
      // capsules() gives it }. A source that fails part way leaves what came before it stored and committed, then throws.
      ingest: (docs, { maxSegment, batch, commitBytes, onProgress } = {}) => on(branch, async () => {
        withStr(JSON.stringify({ max_segment: maxSegment, batch, commit_bytes: commitBytes }), p => check(M._store_ingest_begin(p)));
        let documents = 0, bytes = 0, failure = null;
        try {
          for await (const d of typeof docs.ref === 'string' ? [docs] : docs) {
            withStr(d.ref, p => check(M._store_ingest_doc(p)));
            await pump(d.source, (p, n) => { const rc = M._store_ingest_chunk(p, n); bytes += n; if (onProgress) onProgress({ documents, bytes, ref: d.ref }); return rc; });
            withStr(d.meta === undefined ? '' : typeof d.meta === 'string' ? d.meta : JSON.stringify(d.meta), p => check(M._store_ingest_doc_end(p)));
            if (onProgress) onProgress({ documents: ++documents, bytes, ref: d.ref });
          }
        } catch (e) { failure = e; }
        const out = text(M._store_ingest_end());  // what came before a failure is stored and committed
        await sync();
        if (failure) throw failure;
        return json(out);
      }),
      get: ref => on(branch, () => { const o = withStr(ref, p => text(M._store_get(p))); return o === null ? null : JSON.parse(o); }),
      // The raw source exactly as put, or null (also for records stored before sources were kept, until put again).
      source: ref => on(branch, () => {
        const p = withStr(ref, r => M._store_source(r));
        return p ? new TextDecoder().decode(heap().slice(p, p + M._store_ret_len())) : null;
      }),
      // Re-analyzes stored sources (one ref, or all) with this analyzer; returns the commit id or 'unchanged'.
      reanalyze: (ref = '') => on(branch, async () => {
        const out = withStr(ref, p => text(M._store_reanalyze(p)));
        if (out === null) throw new Error(text(M._store_error()));
        await sync();
        return out;
      }),
      // The branch as a snapshot: JSON Lines (a header, then every version of every source with its time), the format the
      // native CLI (meaning-cli export / import) reads and writes. importSnapshot replays one onto the branch (string, bytes,
      // stream or iterable, as put): {imported, unchanged, versions, commit, from}; a snapshot that does not parse is refused whole.
      exportSnapshot: () => on(branch, () => { const o = text(M._store_export()); if (o === null) throw new Error(text(M._store_error())); return o; }),
      // Every version on the branch as capsules (src/capsule.cpp): 'json' gives JSON Lines (a header, then one capsule per
      // line), 'wire' the binary wire format (a packed list) as bytes. capsuleCheck() round-trips every version through both
      // encodings and checks that a reasoner rehydrated from them answers exactly as one loaded from the store.
      capsules: (format = 'json') => on(branch, () => {
        const p = M._store_capsules(format === 'wire' ? 1 : 0);
        if (!p) throw new Error(text(M._store_error()));
        const bytes = heap().slice(p, p + M._store_ret_len());
        return format === 'wire' ? bytes : new TextDecoder().decode(bytes);
      }),
      capsuleCheck: () => on(branch, () => json(text(M._store_capsule_check()))),
      // Also takes a micro-program (src/mmprog.cpp: .mmprog bytes, base64 or its JSON envelope), recognised by the engine.
      importSnapshot: source => on(branch, async () => { await feed(source); const r = json(text(M._store_import_end())); await sync(); return r; }),
      // Micro-programs: exportProgram(spec) -> the envelope (telemetry; the program as base64) for the branch, spec as
      // store_mmprog_export takes it; importProgram(source, base?) imports one (base: a delta's base program); program(op,
      // source, base?) reads one without storing it: 'inspect', or 'run:classical' | 'run:qpu' | 'run:parity' | 'run:all'.
      exportProgram: (spec = {}) => on(branch, () => withStr(JSON.stringify(spec), p => json(text(M._store_mmprog_export(p))))),
      importProgram: (source, base) => on(branch, async () => {
        if (base) { await feed(base); check(M._store_mmprog_base()); }
        await feed(source); const r = json(text(M._store_import_end())); await sync(); return r;
      }),
      program: (op, source, base) => on(branch, async () => {
        if (base) { await feed(base); check(M._store_mmprog_base()); }
        await feed(source); return withStr(op, p => json(text(M._store_mmprog_read(p))));
      }),
      // Synaptic programs (src/synaptic.cpp): exportSynaptic(spec, base?) -> the envelope for the branch, spec as
      // store_synprog_export takes it (base: a program the branch's new commits are appended to); importProgram takes one
      // too; synaptic(op, source) reads one without storing it: 'inspect', 'run:<mode>', 'verify' (against the branch) or
      // 'load' (the reasoner's resident program, for synprog.reason, .query, .cite and .fork).
      exportSynaptic: (spec = {}, base) => on(branch, async () => {
        if (base) { await feed(base); check(M._store_synprog_base()); }
        return withStr(JSON.stringify(spec), p => json(text(M._store_synprog_export(p))));
      }),
      synaptic: (op, source) => on(branch, async () => { await feed(source); return withStr(op, p => json(text(M._store_synprog_read(p)))); }),
      // synapticCodecs(spec) compiles the branch with every codec variant (spec as store_synprog_codecs takes it: variants,
      // runs, at, ...) -> bytes, ratios against the raw text, .mmprog and micro-compact, records, round trip and parity.
      synapticCodecs: (spec = {}) => on(branch, () => withStr(JSON.stringify(spec), p => json(text(M._store_synprog_codecs(p))))),
      // Iterators hold the lock (and the branch) until they finish or are abandoned.
      async *list() {
        const release = await lock();
        try {
          withStr(branch, p => check(M._store_use(p)));
          check(M._store_list_begin());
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
      on: name => { const v = view(name); loaders.set(v, () => on(name, () => json(text(M._store_reason_load())))); return v; },
      branches: () => on('', () => json(text(M._store_branches()))),
      branch: (name, from = '') => on('', async () => {
        const a = cstr(name), b = cstr(from);
        try { const o = text(M._store_branch_create(a, b)); if (o === null) throw new Error(text(M._store_error())); await sync(); return o; }
        finally { M._free(a); M._free(b); }
      }),
      deleteBranch: name => on('', async () => { withStr(name, p => check(M._store_branch_delete(p))); await sync(); }),
      whatIf: name => on('', () => withStr(name, p => json(text(M._store_whatif(p))))),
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
              if (M.FS.isDir(M.FS.stat(full).mode)) walk(full, r); else out.push({ path: r, data: M.FS.readFile(full) });
            }
          };
          walk(path, ''); return out;
        } finally { release(); }
      },
      async close() { const release = await lock(); try { await sync(); M._store_close(); } finally { release(); } },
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
  // Replace the reasoner's knowledge with a git store's history: every version of every source, oldest first, each with its
  // commit and time (as the session that stored them would have added them), current knowledge being each source's latest
  // record. So history, introduced and "what changed" survive a reload. Returns stats. The store must come from this module.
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
