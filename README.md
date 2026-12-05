# meaning

Turn raw data into reusable meaning: inspect and normalize a source, extract claims, decisions, caveats, entities and relationships, and store them with provenance.

- `src/meaning.cpp` – C++ core exposing `meaning_analyze(text, source_ref)` returning JSON.
- `index.html` – page with a tiny JS wrapper around the WebAssembly module; stores versioned records in `localStorage`.
- `build.sh` – compiles the core to `meaning.wasm` with Emscripten (`emcc`). Serve the directory (e.g. `python3 -m http.server`) and open `index.html`.

Native check: `g++ -std=c++17 -DMEANING_MAIN src/meaning.cpp -o meaning && echo "A depends on B." | ./meaning ref`

## Interactive page (GitHub Pages)
`.github/workflows/pages.yml` builds via Docker, runs the tests, and deploys `index.html`, `meaning.js` and `meaning.wasm` to GitHub Pages. Enable it under Settings > Pages > Source: GitHub Actions.

## Git repo store (libgit2)
`src/store.cpp` builds `build/meaning-store` (`make store`, needs libgit2-dev). It stores each source's analysis as a file in a git repository; every changed analysis is a commit, so git history is the version history:
`meaning-store <repo> put <ref> < text` (prints commit id or `unchanged`), `get <ref>`, `log <ref>`. The Docker build installs libgit2, builds and tests it; `docker build --target store-cli -o out .` exports the binary (dynamically linked against libgit2 in the build image).

### Page uses the git store
`make store && node server.mjs [port] [repo-dir]` serves the site plus an API (`/api/put?ref=`, `/api/store`) backed by `meaning-store`; the page detects it via `/api/health` and commits/lists versions in the git repo. On static GitHub Pages there is no server, so the page falls back to `localStorage`.

## Tests
`tests/e2e.mjs` (run by `make test`) drives the HTTP API against a temporary git repo. `node tests/fetch-fineweb.mjs [count]` downloads FineWeb-Edu documents into `tests/data/fineweb-edu/` (git-ignored); the e2e test uses them when present.

`make test` builds the core natively and runs `tests/test.mjs` (Node 18+). If `meaning.wasm` exists (after `./build.sh`) the same tests also run against the wasm build.

## Docker (cached layers)
`docker build --target site -o _site .` builds the wasm, runs tests and exports the site. Layers are ordered toolchain -> wasm (src only) -> test -> site, so editing the page or tests does not rebuild the wasm. CI uses the GitHub Actions layer cache.

## Store compression
Records are stored in `localStorage` as `gz:` + base64(gzip(JSON)) using the browser `CompressionStream` (plain JSON fallback). Older versions of a source are compacted to claim ids, text and provenance, so history stays traceable while only the latest version keeps full detail (decisions, caveats, relationships). The page shows the stored size. Further option: dedupe repeated claim text across versions via id references.
