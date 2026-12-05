// Lock-free virtual-actor runtime for the reasoning layer. Included by reason.cpp (same translation unit / wasm module).
// - Mailboxes are intrusive Treiber stacks of malloc'd messages (unmanaged memory) pushed with compare-exchange; the owner drains
//   with one exchange(nullptr) and reverses to get FIFO, so there is no ABA hazard and no lock anywhere.
// - A virtual actor is addressed by an id, hashed to a shard cell that is activated lazily (CAS nullptr -> cell, loser frees).
//   A cell runs on whichever thread wins state CAS 0 -> 1, so one actor never runs on two threads and needs no locking for its state.
// - Waiters spin on an atomic counter and help-drain ready cells while they wait, so progress never depends on another thread.
//   Native builds add worker threads that do the same; wasm (no threads) simply runs everything inline in the caller's spin loop.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#ifndef __EMSCRIPTEN__
#include <thread>
#include <vector>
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
};

struct Stats {
  std::atomic<uint64_t> sent{0}, handled{0}, activations{0}, schedules{0}, cas_retries{0}, spins{0}, helped{0};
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
  int idle = 0;
  if (c->state.compare_exchange_strong(idle, 1, std::memory_order_acq_rel)) schedule(c);
}

// Runs a cell the caller owns (state == 1) until its mailbox is empty, then releases it.
inline void run(Cell* c) {
  for (;;) {
    Msg* m = c->mailbox.exchange(nullptr, std::memory_order_acquire);
    if (!m) {
      c->state.store(0, std::memory_order_release);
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
  return true;
}

#ifndef __EMSCRIPTEN__
struct Pool {
  std::vector<std::thread> threads;
  std::atomic<bool> stop{false};
  Pool() {
    unsigned hw = std::thread::hardware_concurrency();
    unsigned n = hw > 1 ? (hw - 1 > 3 ? 3 : hw - 1) : 0;
    for (unsigned i = 0; i < n; i++)
      threads.emplace_back([this] {
        int idle = 0;
        while (!stop.load(std::memory_order_relaxed)) {
          if (!inline_only().load(std::memory_order_relaxed) && help()) { idle = 0; continue; }
          if (++idle < 2000) relax();
          else std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
      });
  }
  ~Pool() { stop = true; for (auto& t : threads) t.join(); }
};
inline int workers() { static Pool p; return (int)p.threads.size(); }
#else
inline int workers() { return 0; }
#endif

// Spin until every message counted in `done` has been handled; the waiter itself drains ready actors while it spins.
inline void wait(std::atomic<long>& done) {
  workers();
  while (done.load(std::memory_order_acquire) != 0) {
    if (!help()) { stats().spins++; relax(); }
  }
}

}  // namespace actor
