# meaning

Turn raw data into reusable meaning: inspect and normalize a source, extract claims, decisions, caveats, entities and relationships, and store them with provenance.

- `src/meaning.cpp` – C++ core exposing `meaning_analyze(text, source_ref)` returning JSON.
- `index.html` – page with a tiny JS wrapper around the WebAssembly module; stores versioned records in a git repo (IndexedDB-persisted).
- `src/store.cpp` – git repo store: libgit2 compiled to WebAssembly into the same module, with an incremental C API (put begin/chunk/end, list and log iterators).
- `meaning.js` – async JS wrapper: `const { analyze, openStore, reason, reasonLoad } = await loadMeaning()`; `store.put(ref, stringOrStream)`, `store.get(ref)`, `async for` over `store.list()` / `store.log(ref)`.
- `build.sh` – compiles both to `meaning-core.mjs` + `meaning-core.wasm` with Emscripten, linking an Emscripten build of libgit2 (`LIBGIT2` prefix; the Dockerfile builds it). Serve the directory (e.g. `python3 -m http.server`) and open `index.html`.

Native check: `g++ -std=c++17 -DMEANING_MAIN src/meaning.cpp -o meaning && echo "A depends on B." | ./meaning ref`
- `src/reason.cpp` – deterministic reasoning in C++ (same wasm module; no LLM): entity/alias resolution, current-vs-history queries, per-source version diffs, supersession, caveat/constraint-aware confidence, conflict detection, multi-hop `traverse`/`impact`, what-if `fork`/`violations`/`merge`, and rule-based `ask`. Results cite source, commit and provenance. JS only forwards: `reason(op, ...args)` and `reasonLoad(store)`.
- `src/actor.cpp` – lock-free virtual-actor runtime used by every reasoning walk/pipeline (conflict scan, level-synchronous `traverse`/`impact`, `ingest_batch`): Treiber-stack mailboxes of malloc'd messages (compare-exchange push, exchange-all drain), lazily CAS-activated actor cells, CAS-claimed scheduling, spin-wait barriers where waiters help-drain. Native builds add up to 3 worker threads (`-pthread`); wasm runs actors inline. Output is deterministic. `perf` and `bench` ops expose counters and an inline-vs-pool benchmark (shown on the page).

## Interactive page (GitHub Pages)
`.github/workflows/pages.yml` builds via Docker, runs the tests, and deploys `index.html`, `meaning.js`, `meaning-core.mjs` and `meaning-core.wasm` to GitHub Pages. Enable it under Settings > Pages > Source: GitHub Actions.

## Git repo store (libgit2 in WebAssembly)
The page talks to libgit2 through the wasm wrapper; there is no separate CLI or server. The repository lives in the module's in-memory filesystem and is persisted to IndexedDB (`openStore({ persist: 'idb' })`). Each source ref maps to one file `<hash>.json`; every changed analysis is a commit, so git history is the version history (`put` returns the commit id or `unchanged`). Everything is async and streamable: `put` accepts a string, bytes, `ReadableStream` or (async) iterable of chunks, and `list()` / `log()` are async generators that pull one record at a time. `exportFiles()` returns the repository as `{ path, data }` files that plain `git` can read (and `openStore({ files })` restores them).

## Tests
`make test` builds the analyzer natively and runs `tests/test.mjs` (Node 18+), then `tests/reason.mjs` (reasoning, against native and wasm when available), then `tests/e2e.mjs`. If `meaning-core.wasm` exists (after `./build.sh`) the same analyzer tests also run against the wasm build, and the e2e test drives the wasm git store: streaming puts, versions, async list/log, concurrency, and a cross-check of the repository with the real `git` CLI (`git fsck`). `node tests/fetch-fineweb.mjs [count]` downloads FineWeb-Edu documents into `tests/data/fineweb-edu/` (git-ignored); the e2e test uses them when present.

## Docker (cached layers)
`docker build --target site -o _site .` builds libgit2 for wasm, the module, runs tests and exports the site. Layers are ordered toolchain -> libgit2 -> wasm (src only) -> test -> site, so editing the page or tests does not rebuild libgit2 or the wasm. CI uses the GitHub Actions layer cache.
