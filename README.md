# meaning

Turn raw data into reusable meaning: inspect and normalize a source, extract claims, decisions, caveats, entities and relationships, and store them with provenance.

- `src/meaning.cpp` – C++ core exposing `meaning_analyze(text, source_ref)` returning JSON.
- `index.html` – page with a tiny JS wrapper around the WebAssembly module; stores versioned records in `localStorage`.
- `build.sh` – compiles the core to `meaning.wasm` with Emscripten (`emcc`). Serve the directory (e.g. `python3 -m http.server`) and open `index.html`.

Native check: `g++ -std=c++17 -DMEANING_MAIN src/meaning.cpp -o meaning && echo "A depends on B." | ./meaning ref`
