#!/bin/sh
# Compile the C++ core plus the libgit2-backed git store to WebAssembly (requires Emscripten).
# LIBGIT2 points at an Emscripten-built libgit2 install prefix (see Dockerfile); default /opt/libgit2-wasm.
# Output: meaning-core.mjs (ES module glue, in-memory FS with IDBFS support) + meaning-core.wasm.
# Stack: libgit2's repository init needs more than Emscripten's 64 KB default (overflowing it silently overwrote static data),
# so the stack is 1 MB, and STACK_OVERFLOW_CHECK=2 turns any future overflow into an abort that names STACK_SIZE (~6% slower).
set -e
cd "$(dirname "$0")"
LIBGIT2=${LIBGIT2:-/opt/libgit2-wasm}
emcc src/store.cpp -O3 -std=c++17 -fno-exceptions -fno-rtti -I"$LIBGIT2/include" "$LIBGIT2/lib/libgit2.a" \
  -lidbfs.js \
  -s MODULARIZE=1 -s EXPORT_ES6=1 -s EXPORT_NAME=createMeaning -s ENVIRONMENT=web,node \
  -s ALLOW_MEMORY_GROWTH=1 -s FORCE_FILESYSTEM=1 -s INITIAL_MEMORY=33554432 -s STACK_SIZE=1048576 -s STACK_OVERFLOW_CHECK=2 \
  -s EXPORTED_FUNCTIONS='["_meaning_analyze","_meaning_reason","_store_error","_store_open","_store_close","_store_put_begin","_store_put_chunk","_store_put_end","_store_get","_store_source","_store_ret_len","_store_reanalyze","_store_reason_load","_store_list_begin","_store_log_begin","_store_next","_store_use","_store_branches","_store_branch_create","_store_branch_delete","_store_whatif","_store_merge","_malloc","_free"]' \
  -s EXPORTED_RUNTIME_METHODS='["FS","IDBFS","UTF8ToString","stringToUTF8","lengthBytesUTF8","HEAPU8"]' \
  -o meaning-core.mjs
echo "built meaning-core.mjs and meaning-core.wasm"
