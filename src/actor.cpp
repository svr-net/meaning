// Lock-free virtual-actor runtime for the whole engine (analyzer, reasoner, store). Included once by meaning.cpp (one
// translation unit / wasm module).
#pragma once
// - Mailboxes are intrusive Treiber stacks of malloc'd messages (unmanaged memory) pushed with compare-exchange; the owner drains
//   with one exchange(nullptr) and reverses to get FIFO, so there is no ABA hazard and no lock anywhere.
// - A virtual actor is addressed by an id, hashed to a shard cell that is activated lazily (CAS nullptr -> cell, loser frees).
//   A cell runs on whichever thread wins state CAS 0 -> 1, so one actor never runs on two threads and needs no locking for its state.
// - Waiters spin on an atomic counter and help-drain ready cells while they wait, so progress never depends on another thread.
//   Worker threads do the same: native builds, and wasm built with pthreads (SharedArrayBuffer; Emscripten's pthread pool runs
//   them as Web Workers). A wasm build without threads runs everything inline in the caller's spin loop.
// - Kernels: parallel_for splits an index range into chunks, one message per chunk to its own virtual actor, and the caller
//   waits (helping). A kernel writes only the slots of its own chunk, so results come out in index order whatever ran where:
//   every parallel pass is deterministic. Kernels nest: a chunk may launch its own parallel_for, and its waiting helps too.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <type_traits>
#include <vector>
#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
#define ACTOR_THREADS 1
#include <thread>
#endif
#if defined(__GLIBC__)
#include <malloc.h>
#endif

namespace actor {

struct Msg {
  Msg* next;
  void (*fn)(void* ctx, uintptr_t a, uintptr_t b);
  void* ctx;
  uintptr_t a, b;
  std::atomic<long>* done;
};

struct Cell {
  std::atomic<Msg*> mailbox{nullptr};
  std::atomic<int> state{0};  // 0 idle, 1 scheduled or running
  Cell* next_ready = nullptr;
  bool ephemeral = false;     // a kernel chunk's own actor: one message, freed once it has run
};

struct Stats {
  std::atomic<uint64_t> sent{0}, handled{0}, activations{0}, spawned{0}, schedules{0}, cas_retries{0}, spins{0}, helped{0};
};

constexpr int kShards = 256;
inline Stats& stats() { static Stats s; return s; }
inline std::atomic<Cell*>* shards() { static std::atomic<Cell*> t[kShards]; return t; }
inline std::atomic<Cell*>& ready() { static std::atomic<Cell*> r{nullptr}; return r; }
inline std::atomic<bool>& inline_only() { static std::atomic<bool> f{false}; return f; }  // diagnostics: caller runs everything itself

inline void relax() {
#if defined(__x86_64__) || defined(__i386__)
  __builtin_ia32_pause();
#elif defined(__aarch64__)
  __asm__ __volatile__("yield");
#endif
}

// Virtual actor lookup: the actor "exists" for every id; its cell is created on first use.
inline Cell* activate(uint64_t id) {
  uint64_t h = id * 0x9E3779B97F4A7C15ULL;
  std::atomic<Cell*>& slot = shards()[(h >> 40) % kShards];
  Cell* c = slot.load(std::memory_order_acquire);
  if (c) return c;
  Cell* fresh = new Cell();
  if (slot.compare_exchange_strong(c, fresh, std::memory_order_acq_rel)) { stats().activations++; return fresh; }
  delete fresh;
  return c;
}

inline void schedule(Cell* c) {
  stats().schedules++;
  Cell* head = ready().load(std::memory_order_relaxed);
  do { c->next_ready = head; } while (!ready().compare_exchange_weak(head, c, std::memory_order_release, std::memory_order_relaxed) && ++stats().cas_retries);
}

inline void send(uint64_t id, void (*fn)(void*, uintptr_t, uintptr_t), void* ctx, uintptr_t a, uintptr_t b, std::atomic<long>* done) {
  Cell* c = activate(id);
  Msg* m = (Msg*)malloc(sizeof(Msg));
  m->fn = fn; m->ctx = ctx; m->a = a; m->b = b; m->done = done;
  done->fetch_add(1, std::memory_order_relaxed);
  stats().sent++;
  Msg* head = c->mailbox.load(std::memory_order_relaxed);
  do { m->next = head; } while (!c->mailbox.compare_exchange_weak(head, m, std::memory_order_release, std::memory_order_relaxed) && ++stats().cas_retries);
  // Pairs with the fence in run(): either the runner sees this message or this sender sees the cell idle (see there).
  std::atomic_thread_fence(std::memory_order_seq_cst);
  int idle = 0;
  if (c->state.compare_exchange_strong(idle, 1, std::memory_order_acq_rel)) schedule(c);
}

// Runs a cell the caller owns (state == 1) until its mailbox is empty, then releases it.
inline void run(Cell* c) {
  for (;;) {
    Msg* m = c->mailbox.exchange(nullptr, std::memory_order_acquire);
    if (!m) {
      c->state.store(0, std::memory_order_release);
      // Store (state) then load (mailbox) on this side, store (mailbox) then load (state) on the sender's: without a full
      // fence on both, each may miss the other's store (store-load reordering, allowed even on x86), the runner leaves a
      // message in the mailbox, the sender sees the cell busy, nobody schedules it, and its waiter spins forever.
      std::atomic_thread_fence(std::memory_order_seq_cst);
      int idle = 0;
      if (c->mailbox.load(std::memory_order_acquire) && c->state.compare_exchange_strong(idle, 1, std::memory_order_acq_rel)) continue;
      return;
    }
    Msg* rev = nullptr;  // stack order -> arrival order
    while (m) { Msg* n = m->next; m->next = rev; rev = m; m = n; }
    while (rev) {
      Msg* n = rev->next;
      rev->fn(rev->ctx, rev->a, rev->b);
      stats().handled++;
      rev->done->fetch_sub(1, std::memory_order_release);
      free(rev);
      rev = n;
    }
  }
}

// Takes the whole ready list (exchange, so no ABA), runs one cell and pushes the rest back so other threads can share them.
inline bool help() {
  Cell* h = ready().exchange(nullptr, std::memory_order_acquire);
  if (!h) return false;
  Cell* rest = h->next_ready;
  if (rest) {
    Cell* tail = rest;
    while (tail->next_ready) tail = tail->next_ready;
    Cell* head = ready().load(std::memory_order_relaxed);
    do { tail->next_ready = head; } while (!ready().compare_exchange_weak(head, rest, std::memory_order_release, std::memory_order_relaxed) && ++stats().cas_retries);
  }
  stats().helped++;
  run(h);
  if (h->ephemeral) delete h;  // nothing else holds it: its one message is handled
  return true;
}

#ifdef ACTOR_THREADS
// Workers: one per hardware thread beside the caller's, at most kMaxWorkers (the wasm build's pthread pool holds that many),
// or MEANING_WORKERS when set (natively; 0 runs everything on the caller).
#ifndef MEANING_MAX_WORKERS
#define MEANING_MAX_WORKERS 15
#endif
constexpr unsigned kMaxWorkers = MEANING_MAX_WORKERS;
inline unsigned pool_size() {
  unsigned hw = std::thread::hardware_concurrency();
  unsigned n = hw > 1 ? hw - 1 : 0;
#ifndef __EMSCRIPTEN__
  if (const char* e = getenv("MEANING_WORKERS")) n = (unsigned)atoi(e);
#endif
  return n > kMaxWorkers ? kMaxWorkers : n;
}
inline bool& pool_thread() { thread_local bool w = false; return w; }
// Worker threads start when work is waited on and retire after ~200 ms without any, so an idle engine holds no threads (the
// browser's Web Workers go back to Emscripten's pool) and the next kernel starts them again.
struct Pool {
  const unsigned target = pool_size();
  std::atomic<int> live{0};
  void loop() {
    pool_thread() = true;
    auto idle_since = std::chrono::steady_clock::now();
    int idle = 0;
    for (;;) {
      if (!inline_only().load(std::memory_order_relaxed) && help()) { idle = 0; idle_since = std::chrono::steady_clock::now(); continue; }
      if (++idle < 2000) { relax(); continue; }
      if (std::chrono::steady_clock::now() - idle_since > std::chrono::milliseconds(200)) break;
      std::this_thread::sleep_for(std::chrono::microseconds(idle < 20000 ? 50 : 1000));
    }
    live.fetch_sub(1, std::memory_order_acq_rel);
  }
  void ensure() {
    int n = live.load(std::memory_order_acquire);
    while (n < (int)target)
      if (live.compare_exchange_weak(n, n + 1, std::memory_order_acq_rel)) { std::thread([this] { loop(); }).detach(); n++; }
  }
};
inline Pool& pool() { static Pool* p = new Pool(); return *p; }  // never destroyed: detached threads may still be retiring
inline int workers() { return (int)pool().target; }
inline void wake() { if (!pool_thread()) pool().ensure(); }  // only callers start workers (a worker never spawns threads)
#else
inline int workers() { return 0; }
inline void wake() {}
#endif

// Spin until every message counted in `done` has been handled; the waiter itself drains ready actors while it spins.
inline void wait(std::atomic<long>& done) {
  wake();
  while (done.load(std::memory_order_acquire) != 0) {
    if (!help()) { stats().spins++; relax(); }
  }
}

// A message to a new single-use actor (a kernel chunk). Kernels never share a mailbox, so a chunk that launches and waits on a
// nested kernel cannot end up queued behind itself.
inline void spawn(void (*fn)(void*, uintptr_t, uintptr_t), void* ctx, uintptr_t a, uintptr_t b, std::atomic<long>* done) {
  Cell* c = new Cell();
  c->ephemeral = true;
  c->state.store(1, std::memory_order_relaxed);
  Msg* m = (Msg*)malloc(sizeof(Msg));
  m->next = nullptr; m->fn = fn; m->ctx = ctx; m->a = a; m->b = b; m->done = done;
  done->fetch_add(1, std::memory_order_relaxed);
  stats().sent++; stats().spawned++;
  c->mailbox.store(m, std::memory_order_relaxed);
  schedule(c);
}
// ---- kernels ----
template <class F> struct Kernel { F* f; size_t n, chunk; };
inline int& in_kernel() { thread_local int depth = 0; return depth; }  // > 0 while this thread runs a kernel chunk
template <class F> void kernel_chunk(void* ctx, uintptr_t c, uintptr_t) {
  auto& k = *(Kernel<F>*)ctx;
  struct Depth { Depth() { in_kernel()++; } ~Depth() { in_kernel()--; } } depth;
  const size_t b = (size_t)c * k.chunk, e = b + k.chunk < k.n ? b + k.chunk : k.n;
  (*k.f)(b, e);
}
// Runs f(begin, end) over [0, n) in chunks of at least `grain` indices, each chunk a message to its own actor (spawn), and
// returns when every chunk is done. Small ranges, and a build without workers, run inline as one chunk.
template <class F> void parallel_for(size_t n, size_t grain, F&& f) {
  if (n == 0) return;
  const size_t lanes = (size_t)workers() + 1;
  if (lanes == 1 || n <= grain) { f((size_t)0, n); return; }  // (caller-only mode still sends: it differs only in who runs)
  size_t chunks = (n + grain - 1) / grain;
  if (chunks > lanes * 4) chunks = lanes * 4;  // a few chunks per lane: balance without flooding mailboxes
  Kernel<typename std::remove_reference<F>::type> k{&f, n, (n + chunks - 1) / chunks};
  chunks = (n + k.chunk - 1) / k.chunk;
  std::atomic<long> done{0};
  for (size_t c = 0; c < chunks; c++) spawn(kernel_chunk<typename std::remove_reference<F>::type>, &k, c, 0, &done);
  wait(done);
}
// Maps every index to a result (out[i] = f(i)), in parallel; out keeps index order.
template <class T, class F> std::vector<T> parallel_map(size_t n, size_t grain, F&& f) {
  std::vector<T> out(n);
  parallel_for(n, grain, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) out[i] = f(i); });
  return out;
}

}  // namespace actor

// Hands freed heap pages back to the system. A compiler that streams a branch calls it after each commit: what the commit
// needed is freed by then, and glibc otherwise keeps it in its per-thread arenas (the actor kernels allocate on every
// worker), so the resident size would follow the sum of every commit's peak instead of the largest. A no-op elsewhere.
inline void release_memory() {
#if defined(__GLIBC__)
  malloc_trim(0);
#endif
}
// Fixed heap thresholds for a compiler that streams: glibc raises its mmap and trim thresholds to the largest block freed so
// far (up to 32 MB), so once a commit frees a large table the next ones are carved from the heap, and their pages stay
// resident after they are freed. Fixed, a large block is mapped and unmapped on its own, and the heap's top is handed back
// once 1 MB of it is free: the resident size follows what is live. Set once, before the first commit. A no-op elsewhere.
inline void bounded_heap() {
#if defined(__GLIBC__)
  static const bool once = [] { mallopt(M_MMAP_THRESHOLD, 256 << 10); mallopt(M_TRIM_THRESHOLD, 1 << 20); return true; }();
  (void)once;
#endif
}
