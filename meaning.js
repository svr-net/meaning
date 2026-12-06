// Tiny async wrapper over meaning-core.wasm (analyzer + libgit2 git store). Shared by index.html and tests.

// Loads meaning-core (analyzer + libgit2 git store, one WebAssembly module). Returns { analyze, openStore, reason, reasonLoad }.
//   analyze(text, ref) -> record (sync)
//   openStore({ persist: 'idb' | null, files }) -> async git store: put(ref, source), get(ref), source(ref), reanalyze(ref?), list(), log(ref),
//     exportFiles(), close(). The raw source is stored next to its analysis: put returns 'unchanged' when the source is unchanged
//     (even if the analyzer has changed since), log lists versions of the source, and reanalyze() re-runs the current analyzer
//     over stored sources in one commit that is not a version.
//   `files` ([{ path, data }] from exportFiles) seeds the in-memory repository, so it can be saved, restored or inspected with plain git.
//   reasonLoad(store) -> replays the store's version history into the reasoner (see below).
// Async and streamable: put accepts a string, bytes, ReadableStream, or (async) iterable of chunks; list() and log() are async generators.
export async function loadMeaning(opts = {}) {
  const createMeaning = opts.factory || (await import(opts.module || './meaning-core.mjs')).default;
  const M = await createMeaning(opts.moduleOptions || {});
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

    async function* chunks(source) {
      if (typeof source === 'string') { for (let i = 0; i < source.length; i += 65536) yield source.slice(i, i + 65536); return; }
      if (source instanceof ArrayBuffer) { yield new Uint8Array(source); return; }
      if (ArrayBuffer.isView(source)) { yield new Uint8Array(source.buffer, source.byteOffset, source.byteLength); return; }
      if (typeof source.getReader === 'function') {
        const r = source.getReader();
        try { for (;;) { const { done, value } = await r.read(); if (done) return; yield value; } } finally { r.releaseLock(); }
      }
      yield* source;
    }
    const encoder = new TextEncoder();

    const store = {
      async put(ref, source) {
        const release = await lock();
        try {
          withStr(ref, p => check(M._store_put_begin(p)));
          // A chunk may split a character: bytes mid-sequence (decoded as a stream) or a string between the two halves of a
          // surrogate pair (the high half is carried to the next piece), so every piece is re-encoded whole.
          const decoder = new TextDecoder();
          let carry = '';
          const push = (str, final = false) => {
            str = carry + str; carry = '';
            if (!final && str && (str.charCodeAt(str.length - 1) & 0xfc00) === 0xd800) { carry = str.slice(-1); str = str.slice(0, -1); }
            const b = encoder.encode(str), p = M._malloc(b.length + 1); M.HEAPU8.set(b, p);
            try { check(M._store_put_chunk(p, b.length)); } finally { M._free(p); }
          };
          for await (const c of chunks(source)) push(typeof c === 'string' ? c : decoder.decode(c, { stream: true }));
          push(decoder.decode(), true);
          const out = text(M._store_put_end());
          if (out === null) throw new Error(text(M._store_error()));
          await sync();
          return out;
        } finally { release(); }
      },
      async get(ref) {
        const release = await lock();
        try { const o = withStr(ref, p => text(M._store_get(p))); return o === null ? null : JSON.parse(o); } finally { release(); }
      },
      // The raw source exactly as put, or null (also for records stored before sources were kept, until put again).
      async source(ref) {
        const release = await lock();
        try {
          const p = withStr(ref, r => M._store_source(r));
          return p ? new TextDecoder().decode(M.HEAPU8.subarray(p, p + M._store_ret_len())) : null;
        } finally { release(); }
      },
      // Re-analyzes stored sources (one ref, or all) with this analyzer; returns the commit id or 'unchanged'.
      async reanalyze(ref = '') {
        const release = await lock();
        try {
          const out = withStr(ref, p => text(M._store_reanalyze(p)));
          if (out === null) throw new Error(text(M._store_error()));
          await sync();
          return out;
        } finally { release(); }
      },
      async *list() {
        const release = await lock();
        try {
          check(M._store_list_begin());
          for (let o; (o = text(M._store_next())) !== null;) { yield JSON.parse(o); await Promise.resolve(); }
        } finally { release(); }
      },
      async *log(ref) {
        const release = await lock();
        try {
          withStr(ref, p => check(M._store_log_begin(p)));
          for (let o; (o = text(M._store_next())) !== null;) { const [commit, time] = o.split(' '); yield { commit, time: +time }; await Promise.resolve(); }
        } finally { release(); }
      },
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
    loaders.set(store, async () => {
      const release = await lock();
      try { const o = text(M._store_reason_load()); if (o === null) throw new Error(text(M._store_error())); return JSON.parse(o); } finally { release(); }
    });
    return store;
  }
  // Reasoning lives in C++ (src/reason.cpp); this forwards op + tab-separated args and parses the JSON that comes back.
  // ops: reset alias add ingest stats query select entity history introduced supersessions caveats qualify explain conflicts conflicts.history
  // rule_violations traverse impact impact.report impact.invalidate audit ask diff semdiff commits fork violations merge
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
  return { analyze, openStore, reason, reasonLoad };
}
