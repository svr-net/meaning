#!/bin/sh
# Compile the C++ core to a tiny standalone WebAssembly module (requires Emscripten).
set -e
cd "$(dirname "$0")"
emcc src/meaning.cpp -O3 -std=c++17 -fno-exceptions -fno-rtti \
  -s STANDALONE_WASM=1 -s ERROR_ON_UNDEFINED_SYMBOLS=0 \
  -s EXPORTED_FUNCTIONS='["_meaning_analyze","_malloc","_free"]' \
  --no-entry -o meaning.wasm
echo "built meaning.wasm"
