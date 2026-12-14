#!/bin/sh
# Compile the C++ core plus the store (a directory of .synprog meaning programs, src/store.cpp) to WebAssembly (requires
# Emscripten). LIBGIT2 points at an Emscripten-built libgit2 install prefix (see Dockerfile; default /opt/libgit2-wasm): still on
# the link line, the store no longer calls it.
# Output, two builds of the same core (meaning.js loads the first where shared memory is available):
#   meaning-core.mjs/.wasm     threaded: the actor runtime's workers are pthreads (Web Workers / worker_threads) over shared
#                              memory, with wasm SIMD; needs SharedArrayBuffer (cross-origin isolation in browsers, see coi.js)
#   meaning-core-st.mjs/.wasm  single-threaded fallback: the same kernels run on the caller
# Storage: the threaded build links WasmFS, so the page keeps the store in the browser's on-disk storage (OPFS, mounted by
# store_opfs_begin, see src/store.cpp); the single-threaded build keeps Emscripten's in-memory FS, saved to IndexedDB (IDBFS).
# Stack: libgit2's repository init needs more than Emscripten's 64 KB default (overflowing it silently overwrote static data),
# so the stack is 1 MB, and STACK_OVERFLOW_CHECK=2 turns any future overflow into an abort that names STACK_SIZE (~6% slower).
set -e
cd "$(dirname "$0")"
LIBGIT2=${LIBGIT2:-/opt/libgit2-wasm}
EXPORTS='"_meaning_analyze","_meaning_reason","_store_error","_store_open","_store_close","_store_put_begin","_store_put_chunk","_store_put_end","_store_ingest_begin","_store_ingest_doc","_store_ingest_chunk","_store_ingest_doc_end","_store_ingest_end","_store_ret_len","_store_use","_store_info","_store_ask","_store_path","_store_impact","_store_findings","_store_entities","_store_disasm","_store_export","_store_verify","_store_branches","_store_branch_create","_store_branch_delete","_store_merge","_store_import_begin","_store_import_end","_store_synprog_read","_store_sign_with","_store_trust","_store_keygen","_qpu_wgsl","_qpu_plan","_qpu_len","_qpu_check","_qpu_pipe_wgsl","_qpu_pipe_plan","_qpu_pipe_check","_malloc","_free"'
core() {  # $1 output, $2 file system ("opfs": WasmFS with OPFS; "idb": the in-memory FS with IDBFS), then extra flags
  out=$1; fs=$2; shift 2
  if [ "$fs" = opfs ]; then fsflags="-sWASMFS -DMEANING_OPFS=1"; ex=',"_store_opfs_begin","_store_opfs_state"'; rt=''
  else fsflags="-lidbfs.js"; ex=''; rt=',"IDBFS"'; fi
  em++ src/store.cpp -O3 -std=c++17 -fno-exceptions -fno-rtti -msimd128 -I"$LIBGIT2/include" "$LIBGIT2/lib/libgit2.a" \
    -Wl,--wrap=rename $fsflags \
    -s MODULARIZE=1 -s EXPORT_ES6=1 -s EXPORT_NAME=createMeaning \
    -s ALLOW_MEMORY_GROWTH=1 -s FORCE_FILESYSTEM=1 -s INITIAL_MEMORY=33554432 -s STACK_SIZE=1048576 -s STACK_OVERFLOW_CHECK=2 \
    -s EXPORTED_FUNCTIONS="[$EXPORTS$ex]" \
    -s EXPORTED_RUNTIME_METHODS="[\"FS\"$rt,\"UTF8ToString\",\"stringToUTF8\",\"lengthBytesUTF8\",\"HEAPU8\",\"wasmMemory\"]" \
    "$@" -o "$out"
}
if [ "$1" != tests ]; then
# Workers: one per core beside the caller's, at most 15 (MEANING_MAX_WORKERS), prestarted as the pthread pool, plus one for
# WasmFS's OPFS proxy thread.
POOL='Math.min(15,Math.max(1,((typeof navigator!="undefined"&&navigator.hardwareConcurrency)||4)-1))+1'
core meaning-core.mjs opfs -pthread -DMEANING_MAX_WORKERS=15 -s ENVIRONMENT=web,worker -s PTHREAD_POOL_SIZE="$POOL" -s MALLOC=mimalloc & P1=$!
core meaning-core-st.mjs idb -s ENVIRONMENT=web & P2=$!
# One wait per line: under set -e a failure inside an && list does not stop the script.
wait $P1
wait $P2
echo "built meaning-core.mjs/.wasm (threaded) and meaning-core-st.mjs/.wasm (single-threaded)"
exit 0
fi

# `build.sh tests` instead builds the C++ suites (tests/run.cpp) and the workload (tests/bench.cpp) as wasm programs, threaded and
# single-threaded, in build/wasm with tests/run.html; tests/driver runs them in Chromium (make browser-test). main runs on a
# worker (PROXY_TO_PTHREAD) so the page stays free; the FineWeb samples (the long documents too) and index.html are embedded
# where the suites read them.
mkdir -p build/wasm
cp tests/run.html build/wasm/
DATA="--embed-file index.html@/index.html"
[ -d tests/data/fineweb-edu ] && DATA="$DATA --embed-file tests/data/fineweb-edu@/tests/data/fineweb-edu"
[ -d tests/data/fineweb-edu-large ] && DATA="$DATA --embed-file tests/data/fineweb-edu-large@/tests/data/fineweb-edu-large"
# Each suite is compiled to an object in build/wasm-obj, then linked with the files above embedded. STEP=compile or STEP=link
# runs one half (the Dockerfile compiles before it copies in index.html and the samples, so editing them only relinks);
# the default runs both.
STEP=${STEP:-all}
mkdir -p build/wasm-obj
prog() {  # $1 suite, $2 source, $3 compile flags, $4 link flags
  if [ "$STEP" != link ]; then
    em++ -c "$2" -O3 -std=c++17 -msimd128 $3 -o "build/wasm-obj/$1.o"
  fi
  if [ "$STEP" != compile ]; then
    em++ "build/wasm-obj/$1.o" -O3 -msimd128 $DATA -s MODULARIZE=1 -s EXPORT_ES6=1 -s EXIT_RUNTIME=1 -s ALLOW_MEMORY_GROWTH=1 \
      -s INITIAL_MEMORY=67108864 -s STACK_SIZE=1048576 $4 -o "build/wasm/$1.mjs"
  fi
}
THREADS_CC="-pthread -DMEANING_MAX_WORKERS=15"
THREADS_LD="-pthread -s ENVIRONMENT=web,worker -s PROXY_TO_PTHREAD=1 -s PTHREAD_POOL_SIZE=Math.min(16,Math.max(2,(navigator.hardwareConcurrency||4)))"
# `build.sh tests run bench` builds only those (CI builds each in a job of its own); all four by default, side by side.
shift
SUITES=${*:-run run-st bench bench-st}
PIDS=
for s in $SUITES; do
  case $s in
    run) prog run tests/run.cpp "$THREADS_CC" "$THREADS_LD" & ;;
    run-st) prog run-st tests/run.cpp "" "-s ENVIRONMENT=web" & ;;
    bench) prog bench tests/bench.cpp "$THREADS_CC" "$THREADS_LD" & ;;
    bench-st) prog bench-st tests/bench.cpp "" "-s ENVIRONMENT=web" & ;;
    *) echo "build.sh tests: no suite $s (run, run-st, bench, bench-st)"; exit 2 ;;
  esac
  PIDS="$PIDS $!"
done
# One wait per line (see above): a failed build stops the script.
for p in $PIDS; do
  wait $p
done
[ "$STEP" = compile ] && echo "compiled build/wasm-obj: $SUITES" || echo "built build/wasm: $SUITES (.mjs/.wasm) and run.html"
