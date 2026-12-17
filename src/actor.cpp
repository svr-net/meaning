// Lock-free virtual-actor runtime for the whole engine (analyzer, reasoner, store). Included once by meaning.cpp (one
// translation unit / wasm module).
#pragma once
// - Every parallel pass is a kernel, and every kernel is one fused launch (parallel_for): its index range cut into chunks,
//   claimed one at a time from the launch's counter (fetch_add) by the calling thread and by at most one helper actor per
//   worker, until none is left. A helper is a vector actor: one cell, scheduled once, that runs every chunk (a vector of
//   indices) it claims. So a launch costs at most `workers` schedules whatever its size, its chunks can be fine enough (16
//   per lane) to balance uneven work, and a lane that is free takes the next chunk instead of waiting for work of its own.
//   Stages over the same range run in the same launch (fused_for): each chunk runs them all in turn.
// - A launch lives on the heap, its helpers' cells inside it, until the caller and every helper are done with it: the caller
//   waits only for chunks still running, never for a helper that finds none left, and nothing is allocated per helper.
// - Ready helpers sit on one lock-free list (a Treiber stack: compare-exchange push, take-all by exchange, so no ABA). A
//   caller runs ready helpers while it waits, so progress never depends on another thread. Worker threads do the same:
//   native builds, and wasm built with pthreads (SharedArrayBuffer; Emscripten's pthread pool runs them as Web Workers). A
//   build without workers runs every kernel on the caller, as one chunk.
// - A kernel writes only the slots of its own indices (or orders what it finds by index, as the walk's claims do), so results
//   come out in index order whatever ran where: every pass is deterministic. Kernels nest: a chunk may launch its own kernel,
//   and its waiting helps too.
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

// A ready actor. run(cell) does its work and may free the cell (a helper's launch owns it): nothing touches a cell once run.
struct Cell {
  Cell* next_ready = nullptr;
  void (*run)(Cell*) = nullptr;
};

// Diagnostics only (nothing orders by them): counted relaxed, and the counters every thread bumps in its loops (claims, ready
// list traffic, waiting) each on a cache line of its own, so counting does not make the threads share a line.
struct alignas(64) Counter {
  std::atomic<uint64_t> v{0};
  uint64_t load() const { return v.load(std::memory_order_relaxed); }
  operator uint64_t() const { return load(); }
  uint64_t operator++(int) { return v.fetch_add(1, std::memory_order_relaxed); }
  uint64_t operator++() { return v.fetch_add(1, std::memory_order_relaxed) + 1; }
  Counter& operator+=(uint64_t d) { v.fetch_add(d, std::memory_order_relaxed); return *this; }
};
struct Stats {
  Counter launches, chunks, caller_chunks;  // fused launches; chunks run, and of those by the launching thread
  Counter sent, handled, cas_retries, spins, helped;  // helpers scheduled and run; ready-list traffic
};

inline Stats& stats() { static Stats s; return s; }
inline std::atomic<Cell*>& ready() { static std::atomic<Cell*> r{nullptr}; return r; }
inline std::atomic<bool>& inline_only() { static std::atomic<bool> f{false}; return f; }  // diagnostics: the caller runs everything itself

inline void relax() {
#if defined(__x86_64__) || defined(__i386__)
  __builtin_ia32_pause();
#elif defined(__aarch64__)
  __asm__ __volatile__("yield");
#endif
}

// Long jobs (a Background made so: a whole stage that runs beside the caller's own) wait on a list of their own, which only
// a worker between two pieces of work takes from (and before the ready list: a stage is waited for as a whole). A thread
// waiting on a kernel takes from the ready list alone, so it never starts a long job in the middle of its wait and holds up,
// for as long as that job runs, what waits on its kernel. A long job no worker has started is run by its owner at join().
inline std::atomic<Cell*>& ready_long() { static std::atomic<Cell*> r{nullptr}; return r; }

inline void schedule(Cell* c, std::atomic<Cell*>& list = ready()) {
  stats().sent++;
  Cell* head = list.load(std::memory_order_relaxed);
  do { c->next_ready = head; } while (!list.compare_exchange_weak(head, c, std::memory_order_release, std::memory_order_relaxed) && ++stats().cas_retries);
}

// Takes the whole ready list (exchange, so no ABA), runs one actor and pushes the rest back so other threads can share them.
// An empty list is only read (test, then exchange): idle and waiting threads poll it without writing its cache line, so they
// do not take it from the thread scheduling or completing work.
inline bool help(std::atomic<Cell*>& list = ready()) {
  if (!list.load(std::memory_order_relaxed)) return false;
  Cell* h = list.exchange(nullptr, std::memory_order_acquire);
  if (!h) return false;
  Cell* rest = h->next_ready;
  if (rest) {
    Cell* tail = rest;
    while (tail->next_ready) tail = tail->next_ready;
    Cell* head = list.load(std::memory_order_relaxed);
    do { tail->next_ready = head; } while (!list.compare_exchange_weak(head, rest, std::memory_order_release, std::memory_order_relaxed) && ++stats().cas_retries);
  }
  stats().helped++;
  h->run(h);
  return true;
}

#ifndef MEANING_MAX_WORKERS
#define MEANING_MAX_WORKERS 15
#endif
constexpr size_t kMaxLanes = MEANING_MAX_WORKERS + 1;  // workers + the caller
#ifdef ACTOR_THREADS
// Workers: one per hardware thread beside the caller's, at most kMaxWorkers (the wasm build's pthread pool holds that many),
// or MEANING_WORKERS when set (natively; 0 runs everything on the caller).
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
      // a long job first: a whole stage somebody will wait for, where a kernel has its caller and the other workers
      if (!inline_only().load(std::memory_order_relaxed) && (help(ready_long()) || help())) { idle = 0; idle_since = std::chrono::steady_clock::now(); continue; }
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
// Made on first use: the Pool a compare-exchange installs is the pool, and a thread that loses frees its own (a Pool holds no
// threads until ensure()). Never destroyed: detached threads may still be retiring.
inline Pool& pool() {
  static std::atomic<Pool*> p{nullptr};
  Pool* x = p.load(std::memory_order_acquire);
  if (x) return *x;
  Pool* mine = new Pool();
  if (p.compare_exchange_strong(x, mine, std::memory_order_acq_rel, std::memory_order_acquire)) return *mine;
  delete mine;
  return *x;
}
inline int workers() { return (int)pool().target; }
inline void wake() { if (!pool_thread()) pool().ensure(); }  // only callers start workers (a worker never spawns threads)
#else
inline int workers() { return 0; }
inline void wake() {}
#endif

// ---- kernels ----
inline int& in_kernel() { thread_local int depth = 0; return depth; }  // > 0 while this thread runs a kernel chunk
// Chunks per lane: claiming a chunk is one fetch_add, so fine chunks balance uneven work for almost nothing (natively,
// MEANING_CHUNKS sets it, for tuning).
inline size_t chunks_per_lane() {
  static std::atomic<size_t> k{0};  // 0 until read: every thread that reads it first stores the same value
  size_t v = k.load(std::memory_order_relaxed);
  if (v) return v;
  v = 16;
#ifndef __EMSCRIPTEN__
  if (const char* e = getenv("MEANING_CHUNKS")) v = (size_t)atoi(e);
#endif
  if (!v) v = 1;
  k.store(v, std::memory_order_relaxed);
  return v;
}
// One launch of a kernel: `chunks` chunks of `chunk` indices over [0, n), claimed by index from `next`; `completed` counts the
// chunks run. Its helper actors are cells inside it (no allocation per helper). It lives on the heap until the caller and
// every helper are done with it (`refs`): the caller waits only for the chunks, never for a helper that finds none left.
template <class F> struct Launch {
  struct Helper : Cell { Launch* L; };
  F* f;
  size_t n, chunk, chunks;
  // Claimed (fetch_add by every lane) and completed (by every lane, polled by the caller): each on a line of its own, apart
  // from the fields every claim reads, so claiming does not invalidate them.
  alignas(64) std::atomic<size_t> next{0};
  alignas(64) std::atomic<size_t> completed{0};
  alignas(64) std::atomic<int> refs{1};
  std::atomic<uint8_t>* done = nullptr;  // each chunk's, when the caller reads the chunks in order (ordered_for)
  Helper helpers[kMaxLanes];
  ~Launch() { delete[] done; }
  void release() { if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this; }
  // Claims and runs the next chunk, if one is left. f is touched only for a claimed chunk, and the caller waits for every
  // claimed chunk, so f (on the caller's stack) outlives every use.
  bool claim_one() {
    const size_t c = next.fetch_add(1, std::memory_order_relaxed);
    if (c >= chunks) return false;
    struct Depth { Depth() { in_kernel()++; } ~Depth() { in_kernel()--; } } depth;
    const size_t b = c * chunk, e = b + chunk < n ? b + chunk : n;
    (*f)(b, e);
    if (done) done[c].store(1, std::memory_order_release);
    completed.fetch_add(1, std::memory_order_release);
    return true;
  }
  // Claims and runs chunks until none is left; returns how many this thread ran.
  size_t claim() {
    size_t ran = 0;
    while (claim_one()) ran++;
    return ran;
  }
  static void run_helper(Cell* c) {
    Launch* L = static_cast<Helper*>(c)->L;
    stats().handled++;
    stats().chunks += L->claim();
    L->release();  // the last thing: the launch (and this cell) may be freed here
  }
};
// Runs f(begin, end) over [0, n) in chunks of at least `grain` indices, as one fused launch (see the top of this file), and
// returns when every chunk is done. Small ranges, and a build without workers, run inline as one chunk.
template <class F> void parallel_for(size_t n, size_t grain, F&& f) {
  if (n == 0) return;
  const size_t lanes = (size_t)workers() + 1;
  if (grain == 0) grain = 1;
  if (lanes == 1 || n <= grain) { f((size_t)0, n); return; }
  using FF = typename std::remove_reference<F>::type;
  size_t chunks = (n + grain - 1) / grain;
  if (chunks > lanes * chunks_per_lane()) chunks = lanes * chunks_per_lane();
  Launch<FF>* L = new Launch<FF>();
  L->f = &f; L->n = n; L->chunk = (n + chunks - 1) / chunks; L->chunks = (n + L->chunk - 1) / L->chunk;
  // Never more helpers than there are chunks for; none in caller-only mode (diagnostics: the caller runs everything).
  const size_t helpers = inline_only().load(std::memory_order_relaxed) ? 0 : L->chunks - 1 < lanes - 1 ? L->chunks - 1 : lanes - 1;
  stats().launches++;
  if (helpers) {
    L->refs.store(1 + (int)helpers, std::memory_order_relaxed);
    for (size_t h = 0; h < helpers; h++) {
      auto& c = L->helpers[h];
      c.L = L; c.run = &Launch<FF>::run_helper;
      schedule(&c);
    }
    wake();
  }
  const size_t mine = L->claim();
  stats().chunks += mine;
  stats().caller_chunks += mine;
  uint64_t spins = 0;  // counted here, added once: waiting writes no shared line
  while (L->completed.load(std::memory_order_acquire) != L->chunks) {  // chunks still running on helpers: help meanwhile
    if (!help()) { spins++; relax(); }
  }
  if (spins) stats().spins += spins;
  L->release();
}
// A kernel the helper actors start on now, while the caller goes on with other work; join() (or the destructor) has the
// caller run the chunks still left and wait for those running, helping meanwhile. The kernel is f(begin, end) over [0, n)
// in chunks, as in parallel_for. Neither copied nor moved: its launch holds the address of its f. long_job: each chunk is a
// whole stage (see ready_long()): an idle worker starts it, never a thread in the middle of a wait.
template <class F> class Background {
  F f_;
  Launch<F>* L_ = nullptr;
  size_t n_ = 0;
 public:
  Background(size_t n, size_t grain, F f, bool long_job = false) : f_(std::move(f)), n_(n) {
    const size_t lanes = (size_t)workers() + 1;
    if (grain == 0) grain = 1;
    if (n == 0 || lanes == 1 || inline_only().load(std::memory_order_relaxed)) return;  // run by join, on the caller
    size_t chunks = (n + grain - 1) / grain;
    if (chunks > lanes * chunks_per_lane()) chunks = lanes * chunks_per_lane();
    L_ = new Launch<F>();
    L_->f = &f_; L_->n = n; L_->chunk = (n + chunks - 1) / chunks; L_->chunks = (n + L_->chunk - 1) / L_->chunk;
    const size_t helpers = L_->chunks < lanes - 1 ? L_->chunks : lanes - 1;
    stats().launches++;
    L_->refs.store(1 + (int)helpers, std::memory_order_relaxed);
    for (size_t h = 0; h < helpers; h++) {
      auto& c = L_->helpers[h];
      c.L = L_; c.run = &Launch<F>::run_helper;
      schedule(&c, long_job ? ready_long() : ready());
    }
    wake();
  }
  Background(const Background&) = delete;
  Background& operator=(const Background&) = delete;
  void join() {
    if (!L_) { if (n_) { const size_t n = n_; n_ = 0; f_((size_t)0, n); } return; }
    const size_t mine = L_->claim();
    stats().chunks += mine;
    stats().caller_chunks += mine;
    uint64_t spins = 0;
    while (L_->completed.load(std::memory_order_acquire) != L_->chunks)
      if (!help()) { spins++; relax(); }
    if (spins) stats().spins += spins;
    L_->release();
    L_ = nullptr;
    n_ = 0;
  }
  ~Background() { join(); }
};
// A pipeline over [0, n): produce(begin, end) runs in chunks as parallel_for runs them, while the caller takes every index in
// order: consume(i) runs on the caller once i's chunk is done, and whenever the next chunk is not done yet the caller runs
// one itself. So a sequential stage (consume) overlaps the parallel one (produce) instead of following it. consume runs
// outside any kernel, in index order, whatever ran where: as deterministic as a parallel_for and then a loop.
template <class P, class C> void ordered_for(size_t n, size_t grain, P&& produce, C&& consume) {
  if (n == 0) return;
  const size_t lanes = (size_t)workers() + 1;
  if (grain == 0) grain = 1;
  if (lanes == 1 || n <= grain || inline_only().load(std::memory_order_relaxed)) {
    for (size_t b = 0; b < n; b += grain) {
      const size_t e = b + grain < n ? b + grain : n;
      produce(b, e);
      for (size_t i = b; i < e; i++) consume(i);
    }
    return;
  }
  using PP = typename std::remove_reference<P>::type;
  size_t chunks = (n + grain - 1) / grain;
  if (chunks > lanes * chunks_per_lane()) chunks = lanes * chunks_per_lane();
  Launch<PP>* L = new Launch<PP>();
  L->f = &produce; L->n = n; L->chunk = (n + chunks - 1) / chunks; L->chunks = (n + L->chunk - 1) / L->chunk;
  L->done = new std::atomic<uint8_t>[L->chunks];
  for (size_t c = 0; c < L->chunks; c++) L->done[c].store(0, std::memory_order_relaxed);
  const size_t helpers = L->chunks - 1 < lanes - 1 ? L->chunks - 1 : lanes - 1;
  stats().launches++;
  if (helpers) {
    L->refs.store(1 + (int)helpers, std::memory_order_relaxed);
    for (size_t h = 0; h < helpers; h++) {
      auto& c = L->helpers[h];
      c.L = L; c.run = &Launch<PP>::run_helper;
      schedule(&c);
    }
    wake();
  }
  uint64_t spins = 0, ran = 0;
  for (size_t c = 0; c < L->chunks; c++) {
    while (!L->done[c].load(std::memory_order_acquire)) {  // not done: run the next chunk here, or help, meanwhile
      if (L->claim_one()) { ran++; continue; }
      if (!help()) { spins++; relax(); }
    }
    const size_t b = c * L->chunk, e = b + L->chunk < n ? b + L->chunk : n;
    for (size_t i = b; i < e; i++) consume(i);
  }
  if (ran) { stats().chunks += ran; stats().caller_chunks += ran; }
  if (spins) stats().spins += spins;
  L->release();
}
// Fused stages over one range: each chunk runs every stage over its indices in turn, in one launch (one claim per chunk,
// not one launch per stage). Only for stages whose index i reads nothing another index writes in an earlier stage.
template <class... Fs> void fused_for(size_t n, size_t grain, Fs&&... stages) {
  parallel_for(n, grain, [&](size_t b, size_t e) { (stages(b, e), ...); });
}
// Maps every index to a result (out[i] = f(i)), in parallel; out keeps index order.
template <class T, class F> std::vector<T> parallel_map(size_t n, size_t grain, F&& f) {
  std::vector<T> out(n);
  parallel_for(n, grain, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) out[i] = f(i); });
  return out;
}

// ---- lock-free shared state: no mutex and no lock anywhere in the engine ----
// What threads share is published by compare-exchange and waited for by spinning (while running ready actors), never
// guarded by a mutex.
// Once: the first caller runs init (its compare-exchange takes the state from 0 to 1); any other caller spins until it is
// done (2), running ready actors meanwhile. For tables built on first use.
class Once {
  std::atomic<int> s_{0};
 public:
  template <class F> void run(F&& init) {
    if (s_.load(std::memory_order_acquire) == 2) return;
    int idle = 0;
    if (s_.compare_exchange_strong(idle, 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
      init();
      s_.store(2, std::memory_order_release);
      return;
    }
    uint64_t spins = 0;
    while (s_.load(std::memory_order_acquire) != 2)
      if (!help()) { spins++; relax(); }
    if (spins) stats().spins += spins;
  }
};
// A value made on first use, in place of a function-local static (which the compiler guards with a lock): the thread that wins
// Once's compare-exchange makes it, the others spin until it is published. A Lazy is constant-initialized and trivially
// destructible, so it takes no guard itself; its value lives as long as the program.
template <class T> class Lazy {
  Once once_;
  T* v_ = nullptr;
 public:
  template <class F> T& operator()(F&& make) {
    once_.run([&] { v_ = new T(make()); });
    return *v_;
  }
};
// An append-only log that any thread adds to: fetch_add claims the next index, and its segment (4096 entries) is
// installed by compare-exchange the first time an index needs it (a thread that loses the race frees its own). Read once
// every thread adding to it is done (after the kernels that add to it return).
template <class T> class Log {
  static constexpr size_t kSeg = 4096, kSegs = (size_t)1 << 14;
  std::atomic<size_t> n_{0};
  std::atomic<T*>* segs_ = new std::atomic<T*>[kSegs];
 public:
  Log() { for (size_t i = 0; i < kSegs; i++) segs_[i].store(nullptr, std::memory_order_relaxed); }
  Log(const Log&) = delete;
  Log& operator=(const Log&) = delete;
  ~Log() {
    for (size_t i = 0; i < kSegs; i++) delete[] segs_[i].load(std::memory_order_relaxed);
    delete[] segs_;
  }
  void push(const T& x) {
    const size_t i = n_.fetch_add(1, std::memory_order_relaxed);
    if (i >= kSeg * kSegs) std::abort();  // past 67M entries
    std::atomic<T*>& seg = segs_[i / kSeg];
    T* p = seg.load(std::memory_order_acquire);
    if (!p) {
      T* fresh = new T[kSeg];
      if (seg.compare_exchange_strong(p, fresh, std::memory_order_acq_rel, std::memory_order_acquire)) p = fresh;
      else delete[] fresh;
    }
    p[i % kSeg] = x;
  }
  size_t size() const { return n_.load(std::memory_order_acquire); }
  // Every entry in index order, into v (the log is left as it is).
  void into(std::vector<T>& v) const {
    const size_t n = size();
    v.reserve(v.size() + n);
    for (size_t i = 0; i < n; i++) v.push_back(segs_[i / kSeg].load(std::memory_order_acquire)[i % kSeg]);
  }
};

// The latest of a value that threads publish and read whole: a reader reads it while a count says it does, and a writer
// installs a new one by exchange, then spins until no reader is left before it frees the one it replaced. No lock.
template <class T> class Latest {
  std::atomic<const T*> cur_{nullptr};
  mutable std::atomic<int> readers_{0};
 public:
  ~Latest() { delete cur_.load(std::memory_order_acquire); }
  // f(the latest, or null) while it is read.
  template <class F> auto read(F&& f) const -> decltype(f((const T*)nullptr)) {
    readers_.fetch_add(1, std::memory_order_seq_cst);
    struct Done { std::atomic<int>& r; ~Done() { r.fetch_sub(1, std::memory_order_release); } } done{readers_};
    return f(cur_.load(std::memory_order_seq_cst));
  }
  void publish(const T* x) {
    const T* old = cur_.exchange(x, std::memory_order_seq_cst);
    uint64_t spins = 0;
    while (readers_.load(std::memory_order_seq_cst) != 0)
      if (!help()) { spins++; relax(); }
    if (spins) stats().spins += spins;
    delete old;
  }
};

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
  static actor::Once once;
  once.run([] { mallopt(M_MMAP_THRESHOLD, 256 << 10); mallopt(M_TRIM_THRESHOLD, 1 << 20); });
#endif
}
