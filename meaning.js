// Tiny wrapper over meaning.wasm plus the versioned, compressed store. Shared by index.html and tests.
const enc = new TextEncoder(), dec = new TextDecoder();

export async function loadMeaning(source) {
  const bytes = source instanceof ArrayBuffer || ArrayBuffer.isView(source) ? source : await (await fetchOk(source)).arrayBuffer();
  const { instance } = await WebAssembly.instantiate(bytes, {
    wasi_snapshot_preview1: new Proxy({}, { get: () => () => 0 }),
    env: new Proxy({}, { get: () => () => 0 }),
  });
  const w = instance.exports;
  if (w._initialize) w._initialize();
  const put = s => {
    const b = enc.encode(s), p = w.malloc(b.length + 1);
    const m = new Uint8Array(w.memory.buffer, p, b.length + 1);
    m.set(b); m[b.length] = 0; return p;
  };
  return function analyze(text, ref = '') {
    const a = put(text), b = put(ref), p = w.meaning_analyze(a, b);
    const m = new Uint8Array(w.memory.buffer);
    let e = p; while (m[e]) e++;
    const out = dec.decode(m.subarray(p, e));
    w.free(a); w.free(b);
    return JSON.parse(out);
  };
}
async function fetchOk(u) {
  const r = await fetch(u);
  if (!r.ok) throw new Error(u + ' not found; run ./build.sh (needs Emscripten) or docker build');
  return r;
}

// Store: { [source_ref]: { versions: [...] } }. A changed source hash appends a version and lists retired claims.
export function addVersion(store, r, now = new Date().toISOString()) {
  const k = r.source.ref, e = store[k] || { versions: [] };
  const prev = e.versions[e.versions.length - 1];
  if (prev && prev.source.hash === r.source.hash) return { store, message: 'Unchanged; already stored.' };
  const v = { ...r, stored_at: now };
  if (prev) {
    const cur = new Set(r.claims.map(c => c.id));
    v.superseded_claims = prev.claims.map(c => c.id).filter(i => !cur.has(i));
  }
  e.versions.push(v);
  return { store: { ...store, [k]: e }, message: 'Stored version ' + e.versions.length + '.' };
}

// Compression: gzip (CompressionStream) of the JSON, base64 with "gz:" prefix. Falls back to plain JSON.
// Compact form: older versions keep only claim ids/text + provenance (full detail only for the latest version).
export function compact(store) {
  const out = {};
  for (const [k, e] of Object.entries(store)) {
    out[k] = { versions: e.versions.map((v, i) => i === e.versions.length - 1 ? v :
      { source: v.source, claims: v.claims.map(({ id, claim, provenance }) => ({ id, claim, provenance })),
        decisions: [], caveats: [], entities: v.entities, relationships: [], warnings: [], summary: v.summary,
        stored_at: v.stored_at, superseded_claims: v.superseded_claims }) };
  }
  return out;
}
const b64 = u8 => { let s = ''; for (let i = 0; i < u8.length; i += 0x8000) s += String.fromCharCode(...u8.subarray(i, i + 0x8000)); return btoa(s); };
const unb64 = s => Uint8Array.from(atob(s), c => c.charCodeAt(0));
async function pipe(data, stream) {
  return new Uint8Array(await new Response(new Blob([data]).stream().pipeThrough(stream)).arrayBuffer());
}
export async function pack(store) {
  const json = JSON.stringify(compact(store));
  if (typeof CompressionStream === 'undefined') return json;
  return 'gz:' + b64(await pipe(enc.encode(json), new CompressionStream('gzip')));
}
export async function unpack(s) {
  if (!s) return {};
  if (!s.startsWith('gz:')) return JSON.parse(s);
  return JSON.parse(dec.decode(await pipe(unb64(s.slice(3)), new DecompressionStream('gzip'))));
}
