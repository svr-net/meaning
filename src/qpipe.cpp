// The QPU pipeline plan: the reasoning passes as one buffer-resident program. Included by meaning.cpp after qreason.cpp; not
// compiled alone.
//
// One plan per batch. It holds every circuit the passes need (the reasoning kernels' fused circuits, in batches folded by
// kernel; the guardrail products as parameterized circuits, one item per statement chunk) and the classical passes that combine
// their outputs, as a list of dispatches over five buffers:
//   state_a, state_b  the statevector, ping-pong: every state pass reads one and writes the other (the polarity is tracked
//                     here, per segment, and each pass's parameter slot says which way it goes)
//   prog              read-only words: fused ops, matrices, phase terms, basis starts, decision rows, lanes, the impact
//                     graph (CSR), each statement's entities
//   work              atomic words: decisions, reasoning_mask (one word per capsule), observables (confidence products as
//                     mantissa and exponent), BFS levels (ping-pong), per-lane outcomes, summary counters
//   params            one 256-byte uniform slot per dispatch {pass_kind, n_qubits, capsule_count, state_stride, op_offset,
//                     op_count, threshold_u32, flags, ...}, picked by a dynamic offset
// The page uploads it once (one staging buffer, copied into prog, work and params on the GPU), records every dispatch in one
// command encoder (one compute pass per stage: circuit, guardrails, rule bounds, impact and conflicts), and reads back the
// work buffer once: no host sync between passes. A plan run again (same hash) uploads nothing.
//
// Stages, in order:
//   circuit      per kernel (pair, classify, gate, bound: the live patterns, one basis start each, folded into one segment;
//                status and cf: the whole truth table in one run, since their inputs are computed on the GPU), INIT, the
//                fused passes, READ: per decision row the output y whose |x, y> carries the amplitude
//   guardrails   per statement: Ry(confidence) and one Ry per guardrail factor (8 per chunk), a parameterized circuit with
//                per-item matrices; C_GUARD multiplies the chunks' |amplitude|^2 with exponent tracking (frexp: mantissa in
//                [0.5, 1) and an integer exponent, so a product of hundreds of factors does not underflow f32) and flags
//                discounted and below-threshold statements; the what-if branch (an entity treated as wrong) is a second
//                set of lanes in the same segment
//   rule bounds  C_RULE: gate decision and bound decision per (rule, statement, figure): definite or possible breach
//   impact and   C_PAIR (updates: supersedes, superseded), C_CONF (classify output, resolution read off the masks, the
//   conflicts    status table: open, resolved, context difference), REACH (BFS levels over the impact graph, a fixed number
//                of levels, ping-pong), C_STMT (reached, hops, invalidated: the what-if product below the main one),
//                C_CF (a branch's findings against main's through the cf table: introduced, resolved; the merge gate),
//                C_SUM (counts per mask bit)
//
// Fusion: a kernel's circuit is lowered and fused as in qpu.cpp (one 2x2 per wire run, one diagonal pass per commuting block),
// then scheduled as a DAG: two steps depend only when they do not commute (2x2s on one wire; a 2x2 and a diagonal pass that
// touches its wire; diagonal passes always commute), and a greedy list scheduler packs ready steps into tiles of up to 10 wires
// (any wires: the tile gathers its 2^T amplitudes into workgroup memory by bit deposit, runs its steps there, and scatters them
// back). Items smaller than a tile share a workgroup (1024 amplitudes each).
//
// Exactness: the classical side stays exact and in C++: the kernels' truth functions, the rule bounds' lexemes and base values,
// the angles (exp(k ln 2) forms), each capsule's provenance (capsule id, commit, source, record id, line, offset, length).
// The GPU returns compact indices and flags; findings are rehydrated from them here and cited back to their capsules.
// Memory: amplitudes are capped (a budget, 2^22 by default); a segment larger than what is left reuses the region from the
// start (its predecessors have been read by then) and a segment larger than the budget runs in chunks of items.
//
// The CPU/Wasm fallback executes the same bytes with the kernel's f32 arithmetic (the emulator below), so WebGPU and the
// fallback agree on every flag; the f64 reference, the unfused plan and the analytic amplitudes (exp(-(k/2) ln 2) for a
// table run) check the fused circuits.
#include <deque>

namespace {
namespace qpipe {

using qpu::cd;
using qpu::M2;
using qpu::DTerm;
using qpu::State;
using qpu::fbits;
using qpu::bitsf;
using qpu::insert0;
using qpu::popcount64;

const uint32_t kMagic = 0x4C505051u;  // "QPPL"
const uint32_t kVersion = 2;
const int kWG = 256;                  // threads per workgroup
const int kTileMax = 10;              // tile: up to 2^10 amplitudes in workgroup memory (8 KB)
const uint32_t kTS = 1u << kTileMax;  // amplitudes per tile workgroup
const uint32_t kInf = 0xffffffffu;
const int kMaxHops = 5;               // impact levels (the impact op's default)
const uint32_t kDefaultBudget = 1u << 22;

enum Pass : uint32_t { P_INIT = 1, P_U1, P_DIAG, P_TILE, P_READ, C_GUARD, C_RULE, C_PAIR, C_CONF, P_REACH, C_STMT, C_CF, C_SUM, NPASS };
const char* const kPassNames[] = {"", "init", "u1", "diag", "tile", "read", "guard", "rule", "pair", "conflict", "reach", "statement", "cf", "summary"};
enum Stage : uint32_t { S_CIRCUIT, S_GUARD, S_RULE, S_IMPACT, NSTAGE };
const char* const kStageNames[] = {"circuit", "guardrails", "rule_bounds", "impact_conflicts"};

// reasoning_mask: one word per capsule (a current statement of main, or of the branch).
enum : uint32_t {
  M_ACTIVE = 1u << 0, M_SUPERSEDES = 1u << 1, M_SUPERSEDED = 1u << 2, M_CONFLICT = 1u << 3, M_OPEN = 1u << 4, M_CONTEXT = 1u << 5,
  M_RESOLVED = 1u << 6, M_DISCOUNTED = 1u << 7, M_BELOW = 1u << 8, M_DEFINITE = 1u << 9, M_POSSIBLE = 1u << 10, M_RULE_BREACHED = 1u << 11,
  M_REACHED = 1u << 12, M_INVALIDATED = 1u << 13, M_RETRACTED = 1u << 14, M_INTRODUCED = 1u << 15, M_HOPS = 0xfu << 16, M_FORK = 1u << 20,
  M_RESOLVES = 1u << 21
};
const char* const kMaskNames[] = {"active", "supersedes", "superseded", "conflict", "conflict_open", "context_difference", "resolved",
                                  "discounted", "below_threshold", "breach_definite", "breach_possible", "rule_breached", "reached",
                                  "invalidated", "retracted", "introduced", "", "", "", "", "fork", "resolved_by_branch"};
const int kMaskBits = 22;
const int kBranchShift = 24;          // bits 24-27: a branch capsule's branch (1-15; 0 on main)
const uint32_t M_BRANCH = 0xfu << kBranchShift;
const uint32_t kInputs = M_ACTIVE | M_RETRACTED | M_FORK | M_BRANCH;  // set by the plan; the passes set the rest
// Work words.
const uint32_t W_HASH = 0, W_CAPS = 2, W_SUM = 4, W_INTRODUCED = W_SUM + 24, W_RESOLVED = W_SUM + 25, W_HEAD = W_SUM + 32;

// ---------------------------------------------------------------- circuits as template steps, DAG-scheduled into tiles
struct TStep { int kind = 1; int q = 0; std::vector<M2> m; std::vector<DTerm> terms; double g = 0; };  // m: one, or one per item
// The fused (or unfused) steps of a compiled circuit, without qpu.cpp's low-wire tiles.
std::vector<TStep> flat_steps(const qpu::Plan& p) {
  std::vector<TStep> out;
  std::function<void(const qpu::Step&)> add = [&](const qpu::Step& s) {
    if (s.kind == 3) { for (auto& x : s.sub) add(x); return; }
    TStep t;
    t.kind = s.kind; t.q = s.q; t.terms = s.terms; t.g = s.g;
    if (s.kind == 1) t.m = {s.m};
    out.push_back(std::move(t));
  };
  for (auto& s : p.steps) add(s);
  return out;
}
uint64_t wires_of(const TStep& s) {
  if (s.kind == 1) return 1ULL << s.q;
  uint64_t m = 0;
  for (auto& t : s.terms) m |= t.mask;
  return m;
}
struct Group { std::vector<int> idx; uint64_t wires = 0; int u1 = 0; };
// Greedy list scheduling over the dependency DAG (see the header): each group is one pass over the state.
std::vector<Group> schedule(const std::vector<TStep>& st, int T, bool fuse) {
  std::vector<Group> out;
  const size_t S = st.size();
  if (!fuse) {
    for (size_t i = 0; i < S; i++) { Group g; g.idx = {(int)i}; g.u1 = st[i].kind == 1; out.push_back(g); }
    return out;
  }
  std::vector<std::vector<int>> succ(S);
  std::vector<int> indeg(S, 0);
  for (size_t j = 0; j < S; j++)
    for (size_t i = 0; i < j; i++)
      if ((st[i].kind == 1 || st[j].kind == 1) && (wires_of(st[i]) & wires_of(st[j]))) { succ[i].push_back((int)j); indeg[j]++; }
  std::vector<char> done(S, 0);
  size_t left = S;
  while (left) {
    Group g;
    for (bool progress = true; progress;) {
      progress = false;
      for (size_t i = 0; i < S; i++) {
        if (done[i] || indeg[i]) continue;
        if (st[i].kind == 1 && !(g.wires >> st[i].q & 1) && popcount64(g.wires) >= T) continue;
        done[i] = 1; left--;
        g.idx.push_back((int)i);
        if (st[i].kind == 1) { g.wires |= 1ULL << st[i].q; g.u1++; }
        for (int j : succ[i]) indeg[j]--;
        progress = true;
        break;  // the lowest ready index first: program order where the DAG allows it
      }
    }
    out.push_back(std::move(g));
  }
  return out;
}

// ---------------------------------------------------------------- the program
struct Op { uint32_t kind = 0, q = 0, mat = 0, mstride = 0, term = 0, nterms = 0; float g = 0; };  // 1 U1, 2 DIAG
struct Disp { uint32_t slot, x, y, stage; };
struct SegInfo {  // a statevector segment, for verify mode (fusion checks and the GPU's amplitudes)
  std::string name;
  int n = 0;
  uint32_t base = 0, items = 0, pol = 0;  // pol: the buffer that holds the result (0 state_a, 1 state_b)
  const qpu::Circuit* circuit = nullptr;   // decision kernels: the circuit (run per start); guard: null
  std::vector<uint32_t> starts;
  std::vector<std::vector<M2>> wire_m;     // guard: per wire, per item
  int k = 0;                               // decision kernels: inputs (table runs: amplitude exp(-(k/2) ln 2))
  bool table = false;
  const qr::Def* def = nullptr;
};
struct Builder {
  std::vector<uint32_t> prog, work;
  std::vector<std::array<uint32_t, 64>> slots;
  std::vector<Disp> disp;
  bool verify = false, fuse = true;
  uint32_t budget = kDefaultBudget, amp_off = 0, amp_top = 0, chunks = 0;
  size_t raw_gates = 0, lowered = 0, state_passes = 0, tiles = 0, tiled_ops = 0, packed_items = 0, segments = 0;
  size_t per_pass[NPASS] = {};
  std::vector<SegInfo> segs;
  uint32_t put(const std::vector<uint32_t>& v) { const uint32_t o = (uint32_t)prog.size(); prog.insert(prog.end(), v.begin(), v.end()); return o; }
  uint32_t put_mats(const std::vector<M2>& ms) {
    const uint32_t o = (uint32_t)prog.size();
    for (auto& m : ms) for (cd v : {m.a, m.b, m.c, m.d}) { prog.push_back(fbits((float)v.real())); prog.push_back(fbits((float)v.imag())); }
    return o;
  }
  uint32_t put_terms(const std::vector<DTerm>& ts) {
    const uint32_t o = (uint32_t)prog.size();
    for (auto& t : ts) { prog.push_back((uint32_t)t.mask); prog.push_back(fbits((float)qpu::wrap(t.ang))); }
    return o;
  }
  uint32_t walloc(size_t n, uint32_t fill = 0) { const uint32_t o = (uint32_t)work.size(); work.resize(work.size() + n, fill); return o; }
  uint32_t aalloc(uint32_t size) {
    if (verify) { const uint32_t b = amp_top; amp_top += size; return b; }
    if (amp_off + size > budget) amp_off = 0;
    const uint32_t b = amp_off;
    amp_off += size;
    amp_top = std::max(amp_top, amp_off);
    return b;
  }
  // One dispatch: its parameter slot and its grid (threads, or workgroups for a tile pass).
  void emit(Stage stage, Pass kind, uint32_t n, uint32_t count, uint32_t op, uint32_t nops, uint32_t flags, std::array<uint32_t, 7> a, uint64_t threads,
            uint32_t thr = 0, bool groups = false) {
    const uint64_t wgs = std::max<uint64_t>(1, groups ? threads : (threads + kWG - 1) / kWG);
    const uint32_t x = (uint32_t)std::min<uint64_t>(wgs, 65535), y = (uint32_t)((wgs + x - 1) / x);
    std::array<uint32_t, 64> s{};
    s[0] = kind; s[1] = n; s[2] = count; s[3] = n < 32 ? 1u << n : 0; s[4] = op; s[5] = nops; s[6] = thr; s[7] = flags;
    for (int i = 0; i < 7; i++) s[8 + i] = a[i];
    s[15] = x;
    slots.push_back(s);
    disp.push_back({(uint32_t)slots.size() - 1, x, y, stage});
    per_pass[kind]++;
  }
  // A segment's state passes. ops: the steps, already grouped; returns the polarity of the result.
  struct PStep { uint32_t kind; Op op; uint32_t wires = 0, tbits = 0; std::vector<Op> sub; };
  uint32_t op_words(const Op& o) {
    return put({o.kind, o.q, o.mat, o.mstride, o.term, o.nterms, 0u, fbits(o.g)});
  }
  uint32_t run_state(Stage stage, int n, const std::vector<PStep>& ps, uint32_t starts_off, uint32_t first, uint32_t items, uint32_t base) {
    const uint64_t N = 1ULL << n;
    emit(stage, P_INIT, n, items, starts_off + first, 0, 1, {base, 0, 0, 0, 0, 0, first}, items * N);
    uint32_t pol = 0;  // INIT wrote state_a
    for (auto& s : ps) {
      if (s.kind == 3) {
        const uint32_t first_op = (uint32_t)prog.size();
        for (auto& o : s.sub) op_words(o);
        const uint64_t slots_n = (uint64_t)items << (n - s.tbits), spw = kTS >> s.tbits;
        emit(stage, P_TILE, n, items, first_op, (uint32_t)s.sub.size(), pol, {base, s.tbits, s.wires, 0, 0, 0, first}, (slots_n + spw - 1) / spw, 0, true);
      } else {
        const uint32_t o = op_words(s.op);
        if (s.kind == 1) emit(stage, P_U1, n, items, o, 1, pol, {base, 0, 0, 0, 0, 0, first}, items * N / 2);
        else emit(stage, P_DIAG, n, items, o, 1, pol, {base, 0, 0, 0, 0, 0, first}, items * N);
      }
      pol ^= 1;
    }
    return pol;
  }
  // Template steps to passes: groups of one U1 or one diagonal block stay plain, groups of only diagonal steps merge into one
  // diagonal pass, the rest become tiles (wires padded to T with the lowest free ones; 2x2s on local wires).
  std::vector<PStep> lower_steps(const std::vector<TStep>& st, int n, size_t items_for_stride) {
    const int T = std::min(n, kTileMax);
    std::vector<PStep> out;
    auto mk = [&](const TStep& s, int localq) {
      Op o;
      o.kind = (uint32_t)s.kind;
      if (s.kind == 1) {
        o.q = (uint32_t)localq;
        o.mat = put_mats(s.m);
        o.mstride = s.m.size() > 1 ? 8 : 0;
        (void)items_for_stride;
      } else { o.term = put_terms(s.terms); o.nterms = (uint32_t)s.terms.size(); o.g = (float)qpu::wrap(s.g); }
      return o;
    };
    for (auto& g : schedule(st, T, fuse)) {
      if (!g.u1) {  // diagonal steps only: one pass
        TStep d; d.kind = 2;
        for (int i : g.idx) { d.terms.insert(d.terms.end(), st[i].terms.begin(), st[i].terms.end()); d.g += st[i].g; }
        PStep p; p.kind = 2; p.op = mk(d, 0);
        out.push_back(p);
        continue;
      }
      if (g.idx.size() == 1) { PStep p; p.kind = 1; p.op = mk(st[g.idx[0]], st[g.idx[0]].q); out.push_back(p); continue; }
      uint64_t W = g.wires;
      for (int q = 0; q < n && popcount64(W) < T; q++) W |= 1ULL << q;
      PStep p; p.kind = 3; p.wires = (uint32_t)W; p.tbits = (uint32_t)T;
      for (int i : g.idx) {
        int local = 0;
        if (st[i].kind == 1) for (int q = 0; q < st[i].q; q++) local += W >> q & 1;
        p.sub.push_back(mk(st[i], local));
      }
      tiles++; tiled_ops += g.idx.size();
      out.push_back(std::move(p));
    }
    state_passes += out.size() + 1;  // and INIT
    return out;
  }
};

// ---------------------------------------------------------------- the kernel (WGSL)
std::string wgsl() {
  return R"WGSL(// Generated by src/qpipe.cpp: the QPU pipeline kernel. One module, one bind group: the statevector as two ping-pong
// buffers, the program (read-only words), the work buffer (atomic words) and the dispatch's parameter slot.
struct Params { kind: u32, n: u32, count: u32, stride: u32, op: u32, nops: u32, thr: u32, flags: u32,
                a0: u32, a1: u32, a2: u32, a3: u32, a4: u32, a5: u32, a6: u32, nwx: u32 }
@group(0) @binding(0) var<storage, read_write> sa: array<vec2<f32>>;
@group(0) @binding(1) var<storage, read_write> sb: array<vec2<f32>>;
@group(0) @binding(2) var<storage, read> prog: array<u32>;
@group(0) @binding(3) var<storage, read_write> work: array<atomic<u32>>;
@group(0) @binding(4) var<uniform> P: Params;
const WG: u32 = 256u;
const TS: u32 = 1024u;
const PI: f32 = 3.14159265358979;
const TAU: f32 = 6.28318530717959;
const INF: u32 = 0xffffffffu;
var<workgroup> tile: array<vec2<f32>, 1024>;

// flags bit 0: 0 reads state_a and writes state_b, 1 the other way
fn ld(i: u32) -> vec2<f32> { if ((P.flags & 1u) == 0u) { return sa[i]; } return sb[i]; }
fn st(i: u32, v: vec2<f32>) { if ((P.flags & 1u) == 0u) { sb[i] = v; } else { sa[i] = v; } }
fn cmul(a: vec2<f32>, b: vec2<f32>) -> vec2<f32> { return vec2<f32>(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }
fn insert0(p: u32, q: u32) -> u32 { let lo = p & ((1u << q) - 1u); return ((p ^ lo) << 1u) | lo; }
// Bit deposit: the low bits of v into the set bits of m, lowest first.
fn pdep(v: u32, m: u32) -> u32 {
  var r = 0u; var mm = m; var b = 0u;
  loop {
    if (mm == 0u) { break; }
    let low = mm & (0u - mm);
    if (((v >> b) & 1u) != 0u) { r = r | low; }
    mm = mm ^ low; b = b + 1u;
  }
  return r;
}
fn sincos(x: f32) -> vec2<f32> {
  let k = round(x * 0.636619772367581);
  let r = ((x - k * 1.5703125) - k * 4.837512969970703125e-4) - k * 7.54978995489188216e-8;
  let z = r * r;
  let s = r + r * z * (-1.6666654611e-1 + z * (8.3321608736e-3 + z * -1.9515295891e-4));
  let c = 1.0 - 0.5 * z + z * z * (4.166664568298827e-2 + z * (-1.388731625493765e-3 + z * 2.443315711809948e-5));
  let q = i32(k) & 3;
  if (q == 1) { return vec2<f32>(-s, c); }
  if (q == 2) { return vec2<f32>(-c, -s); }
  if (q == 3) { return vec2<f32>(s, -c); }
  return vec2<f32>(c, s);
}
fn rot(x: u32, first: u32, count: u32, g: f32) -> vec2<f32> {
  var ph = g;
  for (var t = 0u; t < count; t = t + 1u) {
    let m = prog[first + 2u * t];
    if ((x & m) == m) {
      ph = ph + bitcast<f32>(prog[first + 2u * t + 1u]);
      if (ph > PI) { ph = ph - TAU; } else if (ph < -PI) { ph = ph + TAU; }
    }
  }
  return sincos(ph);
}
fn m2(i: u32) -> array<vec2<f32>, 4> {
  return array<vec2<f32>, 4>(vec2<f32>(bitcast<f32>(prog[i]), bitcast<f32>(prog[i + 1u])), vec2<f32>(bitcast<f32>(prog[i + 2u]), bitcast<f32>(prog[i + 3u])),
                             vec2<f32>(bitcast<f32>(prog[i + 4u]), bitcast<f32>(prog[i + 5u])), vec2<f32>(bitcast<f32>(prog[i + 6u]), bitcast<f32>(prog[i + 7u])));
}
// a < b for (mantissa, exponent) pairs of non-negative values (mantissa 0 or in [0.5, 1))
fn less(m1: f32, e1: i32, m2_: f32, e2: i32) -> bool {
  if (m1 == 0.0) { return m2_ > 0.0; }
  if (m2_ == 0.0) { return false; }
  if (e1 != e2) { return e1 < e2; }
  return m1 < m2_;
}
fn wload(i: u32) -> u32 { return atomicLoad(&work[i]); }

fn init(gid: u32) {
  let N = 1u << P.n;
  if (gid >= P.count * N) { return; }
  let s = prog[P.op + (gid >> P.n)];
  st(P.a0 + gid, select(vec2<f32>(0.0, 0.0), vec2<f32>(1.0, 0.0), (gid & (N - 1u)) == s));
}
fn u1(gid: u32) {
  let half = 1u << (P.n - 1u);
  if (gid >= P.count * half) { return; }
  let item = gid >> (P.n - 1u);
  let q = prog[P.op + 1u];
  let i0 = P.a0 + (item << P.n) + insert0(gid & (half - 1u), q);
  let i1 = i0 + (1u << q);
  let m = m2(prog[P.op + 2u] + (item + P.a6) * prog[P.op + 3u]);
  let x0 = ld(i0);
  let x1 = ld(i1);
  st(i0, cmul(m[0], x0) + cmul(m[1], x1));
  st(i1, cmul(m[2], x0) + cmul(m[3], x1));
}
fn diag(gid: u32) {
  let N = 1u << P.n;
  if (gid >= P.count * N) { return; }
  st(P.a0 + gid, cmul(rot(gid & (N - 1u), prog[P.op + 4u], prog[P.op + 5u], bitcast<f32>(prog[P.op + 7u])), ld(P.a0 + gid)));
}
fn tiled(w: u32, li: u32) {
  let T = P.a1;
  let W = P.a2;
  let tsz = 1u << T;
  let spw = TS >> T;
  let per = P.n - T;
  let total = P.count << per;
  let rest = ((1u << P.n) - 1u) & ~W;
  for (var k = li; k < TS; k = k + WG) {
    let s = w * spw + (k >> T);
    if (s < total) {
      tile[k] = ld(P.a0 + ((s >> per) << P.n) + pdep(s & ((1u << per) - 1u), rest) + pdep(k & (tsz - 1u), W));
    }
  }
  workgroupBarrier();
  for (var o = 0u; o < P.nops; o = o + 1u) {
    let r = P.op + 8u * o;
    if (prog[r] == 1u) {
      let q = prog[r + 1u];
      for (var pr = li; pr < TS / 2u; pr = pr + WG) {
        let sl = pr >> (T - 1u);
        let s = w * spw + sl;
        if (s < total) {
          let i0 = (sl << T) | insert0(pr & ((tsz >> 1u) - 1u), q);
          let i1 = i0 | (1u << q);
          let m = m2(prog[r + 2u] + ((s >> per) + P.a6) * prog[r + 3u]);
          let x0 = tile[i0];
          let x1 = tile[i1];
          tile[i0] = cmul(m[0], x0) + cmul(m[1], x1);
          tile[i1] = cmul(m[2], x0) + cmul(m[3], x1);
        }
      }
    } else {
      for (var k = li; k < TS; k = k + WG) {
        let s = w * spw + (k >> T);
        if (s < total) {
          let x = pdep(s & ((1u << per) - 1u), rest) + pdep(k & (tsz - 1u), W);
          tile[k] = cmul(rot(x, prog[r + 4u], prog[r + 5u], bitcast<f32>(prog[r + 7u])), tile[k]);
        }
      }
    }
    workgroupBarrier();
  }
  for (var k = li; k < TS; k = k + WG) {
    let s = w * spw + (k >> T);
    if (s < total) {
      st(P.a0 + ((s >> per) << P.n) + pdep(s & ((1u << per) - 1u), rest) + pdep(k & (tsz - 1u), W), tile[k]);
    }
  }
}
fn readrows(gid: u32) {
  if (gid >= P.count) { return; }
  let x = prog[P.op + 2u * gid];
  let item = prog[P.op + 2u * gid + 1u];
  var best = 0u;
  var bp = -1.0;
  for (var y = 0u; y < (1u << P.a2); y = y + 1u) {
    let a = ld(P.a0 + (item << P.n) + (x | (y << P.a1)));
    let p = a.x * a.x + a.y * a.y;
    if (p > bp) { bp = p; best = y; }
  }
  atomicStore(&work[P.a3 + gid], best);
}
fn guard(gid: u32) {
  if (gid >= P.count) { return; }
  let r = P.op + 8u * gid;
  var m = 1.0;
  var e = 0;
  for (var c = 0u; c < prog[r + 1u]; c = c + 1u) {
    let a = ld(P.a0 + ((prog[r] + c) << P.n) + prog[r + 2u]);
    let f = frexp(m * (a.x * a.x + a.y * a.y));
    m = f.fract;
    e = e + f.exp;
  }
  let o = prog[r + 6u];
  atomicStore(&work[P.a1 + 2u * o], bitcast<u32>(m));
  atomicStore(&work[P.a1 + 2u * o + 1u], bitcast<u32>(e));
  if (prog[r + 7u] == 0u) {
    let cap = prog[r + 3u];
    if (less(m, e, bitcast<f32>(prog[r + 4u]), bitcast<i32>(prog[r + 5u]))) { atomicOr(&work[P.a2 + cap], 128u); }
    let t = frexp(bitcast<f32>(P.thr));
    if (less(m, e, t.fract, t.exp)) { atomicOr(&work[P.a2 + cap], 256u); }
  }
}
fn rule(gid: u32) {
  if (gid >= P.count) { return; }
  let r = P.op + 4u * gid;
  let gate = wload(prog[r]) & 1u;
  let b = prog[r + 1u];
  var o = b & 7u;
  if ((b >> 31u) == 0u) { o = wload(b); }
  let breach = gate != 0u && (o & 1u) != 0u && (o & 2u) == 0u;
  let definite = (o & 4u) != 0u;
  atomicStore(&work[P.a1 + gid], select(0u, select(1u, 3u, definite), breach));
  if (breach) {
    atomicOr(&work[P.a0 + prog[r + 2u]], select(1024u, 512u, definite));
    atomicOr(&work[P.a0 + prog[r + 3u]], 2048u);
  }
}
fn pair(gid: u32) {
  if (gid >= P.count) { return; }
  let r = P.op + 4u * gid;
  if ((wload(prog[r]) & 1u) != 0u) {
    let a = prog[r + 1u];
    let b = prog[r + 2u];
    let bn = prog[r + 3u] != 0u;
    atomicOr(&work[P.a0 + select(a, b, bn)], 2u);
    atomicOr(&work[P.a0 + select(b, a, bn)], 4u);
  }
}
fn conflict(gid: u32) {
  if (gid >= P.count) { return; }
  let r = P.op + 4u * gid;
  let unr = (wload(prog[r]) >> 2u) & 1u;
  let a = prog[r + 1u];
  let b = prog[r + 2u];
  let res = unr != 0u && ((wload(P.a0 + a) | wload(P.a0 + b)) & (4u | 16384u)) != 0u;
  let pat = select(0u, 1u, unr != 0u && !res) | select(0u, 2u, res);
  let s = wload(prog[r + 3u] + pat) & 3u;
  atomicStore(&work[P.a1 + gid], s | 4u);
  var f = 8u;
  if (s == 0u) { f = f | 16u; } else if (s == 1u) { f = f | 64u; } else if (s == 2u) { f = f | 32u; }
  atomicOr(&work[P.a0 + a], f);
  atomicOr(&work[P.a0 + b], f);
}
fn reach(gid: u32) {
  if (gid >= P.count) { return; }
  let d = wload(P.a0 + gid);
  var nd = d;
  if (d == INF) {
    for (var k = prog[P.a2 + gid]; k < prog[P.a2 + gid + 1u]; k = k + 1u) {
      if (wload(P.a0 + prog[P.a3 + k]) == P.a4 - 1u) { nd = P.a4; break; }
    }
  }
  atomicStore(&work[P.a1 + gid], nd);
}
fn stmt(gid: u32) {
  if (gid >= P.count) { return; }
  let r = P.op + 6u * gid;
  let cap = prog[r];
  var h = INF;
  for (var i = 0u; i < prog[r + 2u]; i = i + 1u) {
    let node = prog[prog[r + 1u] + i];
    if (node != INF) { h = min(h, wload(P.a1 + node)); }
  }
  if (h <= P.a3) { atomicOr(&work[P.a0 + cap], 4096u | (min(h, 15u) << 16u)); }
  let g0 = prog[r + 3u];
  let g1 = prog[r + 4u];
  if (g0 != INF && g1 != INF) {
    let m0 = bitcast<f32>(wload(P.a2 + 2u * g0));
    let e0 = bitcast<i32>(wload(P.a2 + 2u * g0 + 1u));
    let m1 = bitcast<f32>(wload(P.a2 + 2u * g1));
    let e1 = bitcast<i32>(wload(P.a2 + 2u * g1 + 1u));
    let f = frexp(m0 * 0.999999);
    if (less(m1, e1, f.fract, e0 + f.exp)) { atomicOr(&work[P.a0 + cap], 8192u); }
  }
}
fn anyof(first: u32, count: u32, bit: u32) -> bool {
  for (var i = 0u; i < count; i = i + 1u) { if ((wload(prog[first + i]) & bit) != 0u) { return true; } }
  return false;
}
fn cf(gid: u32) {
  if (gid >= P.count) { return; }
  let r = P.op + 10u * gid;
  let kind = prog[r] & 7u;
  let intro = (prog[r] >> 8u) == 0u;
  // rule lanes: bit 0 a breach, bit 1 definite; conflict lanes: bit 2 present, low bits the status (0 open)
  var mh = false; var mb = false; var fh = false; var fb = false;
  if (kind == 2u) {
    mh = anyof(prog[r + 1u], prog[r + 2u], 1u); mb = anyof(prog[r + 1u], prog[r + 2u], 2u);
    fh = anyof(prog[r + 3u], prog[r + 4u], 1u); fb = anyof(prog[r + 3u], prog[r + 4u], 2u);
  } else {
    mh = anyof(prog[r + 1u], prog[r + 2u], 4u); fh = anyof(prog[r + 3u], prog[r + 4u], 4u);
    for (var i = 0u; i < prog[r + 2u]; i = i + 1u) { if (wload(prog[prog[r + 1u] + i]) == 4u) { mb = true; } }
    for (var i = 0u; i < prog[r + 4u]; i = i + 1u) { if (wload(prog[prog[r + 3u] + i]) == 4u) { fb = true; } }
  }
  var x = kind;
  if (intro) {
    if (!fh) { return; }
    if (kind == 2u) { x = x | select(0u, 8u, mh) | 32u | select(0u, 64u, fb); }
    else { x = x | select(0u, 8u, mh) | select(0u, 16u, mb) | 32u | select(0u, 64u, fb); }
  } else {
    if (!mh) { return; }
    if (kind == 2u) { x = x | 8u | select(0u, 16u, mb) | select(0u, 32u, fb) | select(0u, 64u, fb); }
    else { x = x | 8u | select(0u, 16u, mb) | select(0u, 32u, fh) | select(0u, 64u, fb); }
  }
  let y = wload(prog[r + 5u] + x);
  if (intro && (y & 1u) != 0u) {
    atomicAdd(&work[P.a1], 1u);
    for (var i = 8u; i < 10u; i = i + 1u) { if (prog[r + i] != INF) { atomicOr(&work[P.a0 + prog[r + i]], 32768u); } }
  }
  if (!intro && (y & 2u) != 0u) {
    atomicAdd(&work[P.a1 + 1u], 1u);
    for (var i = 6u; i < 8u; i = i + 1u) { if (prog[r + i] != INF) { atomicOr(&work[P.a0 + prog[r + i]], 2097152u); } }
  }
}
fn summary(gid: u32) {
  if (gid >= P.count) { return; }
  let m = wload(P.a0 + gid);
  for (var b = 0u; b < 22u; b = b + 1u) {
    if (b >= 16u && b < 20u) { continue; }
    if (((m >> b) & 1u) != 0u) { atomicAdd(&work[P.a1 + b], 1u); }
  }
}

@compute @workgroup_size(256)
fn main(@builtin(workgroup_id) wg: vec3<u32>, @builtin(local_invocation_index) li: u32) {
  let w = wg.y * P.nwx + wg.x;
  let gid = w * WG + li;
  switch P.kind {
    case 1u: { init(gid); }
    case 2u: { u1(gid); }
    case 3u: { diag(gid); }
    case 4u: { tiled(w, li); }
    case 5u: { readrows(gid); }
    case 6u: { guard(gid); }
    case 7u: { rule(gid); }
    case 8u: { pair(gid); }
    case 9u: { conflict(gid); }
    case 10u: { reach(gid); }
    case 11u: { stmt(gid); }
    case 12u: { cf(gid); }
    case 13u: { summary(gid); }
    default: {}
  }
}
)WGSL";
}

// ---------------------------------------------------------------- the CPU/Wasm fallback: the same bytes, the kernel's f32 arithmetic
struct Run {
  std::vector<uint32_t> work;
  std::vector<float> A, B;          // the state buffers (re, im per amplitude)
  double stage_ms[NSTAGE] = {}, pass_ms[NPASS] = {}, total_ms = 0;
  size_t dispatches = 0, workgroups = 0;
};
struct Header {
  uint32_t w[32];
  const uint32_t* words = nullptr;
  bool ok = false;
  uint32_t ndisp() const { return w[5]; }
  const uint32_t* disp() const { return words + w[15] / 4; }
  const uint32_t* prog() const { return words + w[17] / 4; }
  const uint32_t* work() const { return words + w[18] / 4; }
  const uint32_t* slot(uint32_t i) const { return words + w[19] / 4 + 64 * i; }
};
Header header(const std::string& b) {
  Header h{};
  if (b.size() < 128 || b.size() % 4) return h;
  h.words = (const uint32_t*)b.data();
  memcpy(h.w, h.words, 128);
  h.ok = h.w[0] == kMagic && h.w[1] == kVersion && h.w[20] == b.size();
  return h;
}
inline uint32_t pdep32(uint32_t v, uint32_t m) {
  uint32_t r = 0, b = 0;
  while (m) { const uint32_t low = m & (0u - m); if (v >> b & 1) r |= low; m ^= low; b++; }
  return r;
}
inline void cmulf(float ar, float ai, float br, float bi, float& r, float& i) { r = ar * br - ai * bi; i = ar * bi + ai * br; }
bool less_me(float m1, int e1, float m2, int e2) {
  if (m1 == 0.0f) return m2 > 0.0f;
  if (m2 == 0.0f) return false;
  if (e1 != e2) return e1 < e2;
  return m1 < m2;
}
Run execute(const std::string& bytes) {
  Run R;
  const Header h = header(bytes);
  if (!h.ok) return R;
  const auto t_all = std::chrono::steady_clock::now();
  const uint32_t* prog = h.prog();
  R.work.assign(h.work(), h.work() + h.w[8]);
  R.A.assign((size_t)h.w[9] * 2, 0.f);
  R.B.assign((size_t)h.w[9] * 2, 0.f);
  uint32_t* W = R.work.data();
  auto wl = [W](uint32_t i) { return __atomic_load_n(&W[i], __ATOMIC_RELAXED); };
  auto wor = [W](uint32_t i, uint32_t v) { __atomic_fetch_or(&W[i], v, __ATOMIC_RELAXED); };
  auto wadd = [W](uint32_t i, uint32_t v) { __atomic_fetch_add(&W[i], v, __ATOMIC_RELAXED); };
  auto wst = [W](uint32_t i, uint32_t v) { __atomic_store_n(&W[i], v, __ATOMIC_RELAXED); };
  const float PI = 3.14159265358979f, TAU = 6.28318530717959f;
  auto rot = [&](uint32_t x, uint32_t first, uint32_t count, float g, float& c, float& s) {
    float ph = g;
    for (uint32_t t = 0; t < count; t++) {
      const uint32_t m = prog[first + 2 * t];
      if ((x & m) == m) { ph = ph + bitsf(prog[first + 2 * t + 1]); if (ph > PI) ph = ph - TAU; else if (ph < -PI) ph = ph + TAU; }
    }
    qpu::sincos32(ph, c, s);
  };
  for (uint32_t d = 0; d < h.ndisp(); d++) {
    const uint32_t* dr = h.disp() + 4 * d;
    const uint32_t* P = h.slot(dr[0]);
    const uint32_t kind = P[0], n = P[1], count = P[2], op = P[4], nops = P[5], flags = P[7], a0 = P[8], a1 = P[9], a2 = P[10], a3 = P[11], a4 = P[12], a6 = P[14];
    const uint64_t wgs = (uint64_t)dr[1] * dr[2], threads = wgs * kWG;
    float* src = (flags & 1) ? R.B.data() : R.A.data();
    float* dst = (flags & 1) ? R.A.data() : R.B.data();
    const auto t0 = std::chrono::steady_clock::now();
    auto each = [&](const std::function<void(uint32_t)>& f) {
      actor::parallel_for(threads, 2048, [&](size_t b, size_t e) { for (size_t g = b; g < e; g++) f((uint32_t)g); });
    };
    auto mat = [&](uint32_t i) { return (const float*)&prog[i]; };
    switch (kind) {
      case P_INIT: each([&](uint32_t g) {
        const uint32_t N = 1u << n;
        if (g >= count * N) return;
        const uint32_t s = prog[op + (g >> n)];
        dst[2 * (size_t)(a0 + g)] = (g & (N - 1)) == s ? 1.f : 0.f;
        dst[2 * (size_t)(a0 + g) + 1] = 0.f;
      }); break;
      case P_U1: each([&](uint32_t g) {
        const uint32_t half = 1u << (n - 1);
        if (g >= count * half) return;
        const uint32_t item = g >> (n - 1), q = prog[op + 1];
        const size_t i0 = a0 + ((size_t)item << n) + insert0(g & (half - 1), q), i1 = i0 + ((size_t)1 << q);
        const float* m = mat(prog[op + 2] + (item + a6) * prog[op + 3]);
        const float x0r = src[2 * i0], x0i = src[2 * i0 + 1], x1r = src[2 * i1], x1i = src[2 * i1 + 1];
        float r1, j1, r2, j2;
        cmulf(m[0], m[1], x0r, x0i, r1, j1); cmulf(m[2], m[3], x1r, x1i, r2, j2);
        dst[2 * i0] = r1 + r2; dst[2 * i0 + 1] = j1 + j2;
        cmulf(m[4], m[5], x0r, x0i, r1, j1); cmulf(m[6], m[7], x1r, x1i, r2, j2);
        dst[2 * i1] = r1 + r2; dst[2 * i1 + 1] = j1 + j2;
      }); break;
      case P_DIAG: each([&](uint32_t g) {
        const uint32_t N = 1u << n;
        if (g >= count * N) return;
        float c, s, r, i;
        rot(g & (N - 1), prog[op + 4], prog[op + 5], bitsf(prog[op + 7]), c, s);
        cmulf(c, s, src[2 * (size_t)(a0 + g)], src[2 * (size_t)(a0 + g) + 1], r, i);
        dst[2 * (size_t)(a0 + g)] = r; dst[2 * (size_t)(a0 + g) + 1] = i;
      }); break;
      case P_TILE: actor::parallel_for(wgs, 1, [&](size_t wb, size_t we) {
        std::vector<float> tile(2 * kTS);
        const uint32_t T = a1, Wm = a2, tsz = 1u << T, spw = kTS >> T, per = n - T, total = count << per, rest = ((1u << n) - 1) & ~Wm;
        for (size_t w = wb; w < we; w++) {
          auto gidx = [&](uint32_t k, uint32_t s) { return (size_t)a0 + ((size_t)(s >> per) << n) + pdep32(s & ((1u << per) - 1), rest) + pdep32(k & (tsz - 1), Wm); };
          for (uint32_t k = 0; k < kTS; k++) { const uint32_t s = (uint32_t)w * spw + (k >> T); if (s < total) { const size_t i = gidx(k, s); tile[2 * k] = src[2 * i]; tile[2 * k + 1] = src[2 * i + 1]; } }
          for (uint32_t o = 0; o < nops; o++) {
            const uint32_t* r = &prog[op + 8 * o];
            if (r[0] == 1) {
              const uint32_t q = r[1];
              for (uint32_t pr = 0; pr < kTS / 2; pr++) {
                const uint32_t sl = pr >> (T - 1), s = (uint32_t)w * spw + sl;
                if (s >= total) continue;
                const uint32_t i0 = (sl << T) | insert0(pr & ((tsz >> 1) - 1), q), i1 = i0 | (1u << q);
                const float* m = mat(r[2] + ((s >> per) + a6) * r[3]);
                const float x0r = tile[2 * i0], x0i = tile[2 * i0 + 1], x1r = tile[2 * i1], x1i = tile[2 * i1 + 1];
                float r1, j1, r2, j2;
                cmulf(m[0], m[1], x0r, x0i, r1, j1); cmulf(m[2], m[3], x1r, x1i, r2, j2);
                tile[2 * i0] = r1 + r2; tile[2 * i0 + 1] = j1 + j2;
                cmulf(m[4], m[5], x0r, x0i, r1, j1); cmulf(m[6], m[7], x1r, x1i, r2, j2);
                tile[2 * i1] = r1 + r2; tile[2 * i1 + 1] = j1 + j2;
              }
            } else {
              for (uint32_t k = 0; k < kTS; k++) {
                const uint32_t s = (uint32_t)w * spw + (k >> T);
                if (s >= total) continue;
                const uint32_t x = pdep32(s & ((1u << per) - 1), rest) + pdep32(k & (tsz - 1), Wm);
                float c, sn, nr, ni;
                rot(x, r[4], r[5], bitsf(r[7]), c, sn);
                cmulf(c, sn, tile[2 * k], tile[2 * k + 1], nr, ni);
                tile[2 * k] = nr; tile[2 * k + 1] = ni;
              }
            }
          }
          for (uint32_t k = 0; k < kTS; k++) { const uint32_t s = (uint32_t)w * spw + (k >> T); if (s < total) { const size_t i = gidx(k, s); dst[2 * i] = tile[2 * k]; dst[2 * i + 1] = tile[2 * k + 1]; } }
        }
      }); break;
      case P_READ: each([&](uint32_t g) {
        if (g >= count) return;
        const uint32_t x = prog[op + 2 * g], item = prog[op + 2 * g + 1];
        uint32_t best = 0;
        float bp = -1.f;
        for (uint32_t y = 0; y < (1u << a2); y++) {
          const size_t i = a0 + ((size_t)item << n) + (x | (y << a1));
          const float p = src[2 * i] * src[2 * i] + src[2 * i + 1] * src[2 * i + 1];
          if (p > bp) { bp = p; best = y; }
        }
        wst(a3 + g, best);
      }); break;
      case C_GUARD: each([&](uint32_t g) {
        if (g >= count) return;
        const uint32_t* r = &prog[op + 8 * g];
        float m = 1.f;
        int e = 0;
        for (uint32_t c = 0; c < r[1]; c++) {
          const size_t i = a0 + ((size_t)(r[0] + c) << n) + r[2];
          int fe;
          m = std::frexp(m * (src[2 * i] * src[2 * i] + src[2 * i + 1] * src[2 * i + 1]), &fe);
          e += fe;
        }
        wst(a1 + 2 * r[6], fbits(m));
        wst(a1 + 2 * r[6] + 1, (uint32_t)e);
        if (r[7] == 0) {
          if (less_me(m, e, bitsf(r[4]), (int)r[5])) wor(a2 + r[3], M_DISCOUNTED);
          int te;
          const float tm = std::frexp(bitsf(P[6]), &te);
          if (less_me(m, e, tm, te)) wor(a2 + r[3], M_BELOW);
        }
      }); break;
      case C_RULE: each([&](uint32_t g) {
        if (g >= count) return;
        const uint32_t* r = &prog[op + 4 * g];
        const uint32_t gate = wl(r[0]) & 1, b = r[1], o = b >> 31 ? b & 7 : wl(b);
        const bool breach = gate && (o & 1) && !(o & 2), definite = o & 4;
        wst(a1 + g, breach ? (definite ? 3u : 1u) : 0u);
        if (breach) { wor(a0 + r[2], definite ? M_DEFINITE : M_POSSIBLE); wor(a0 + r[3], M_RULE_BREACHED); }
      }); break;
      case C_PAIR: each([&](uint32_t g) {
        if (g >= count) return;
        const uint32_t* r = &prog[op + 4 * g];
        if (!(wl(r[0]) & 1)) return;
        const bool bn = r[3] != 0;
        wor(a0 + (bn ? r[2] : r[1]), M_SUPERSEDES);
        wor(a0 + (bn ? r[1] : r[2]), M_SUPERSEDED);
      }); break;
      case C_CONF: each([&](uint32_t g) {
        if (g >= count) return;
        const uint32_t* r = &prog[op + 4 * g];
        const uint32_t unr = wl(r[0]) >> 2 & 1;
        const bool res = unr && ((wl(a0 + r[1]) | wl(a0 + r[2])) & (M_SUPERSEDED | M_RETRACTED));
        const uint32_t pat = (unr && !res ? 1u : 0u) | (res ? 2u : 0u), s = wl(r[3] + pat) & 3;
        wst(a1 + g, s | 4);
        const uint32_t f = M_CONFLICT | (s == 0 ? M_OPEN : s == 1 ? M_RESOLVED : s == 2 ? M_CONTEXT : 0u);
        wor(a0 + r[1], f);
        wor(a0 + r[2], f);
      }); break;
      case P_REACH: each([&](uint32_t g) {
        if (g >= count) return;
        const uint32_t d0 = wl(a0 + g);
        uint32_t nd = d0;
        if (d0 == kInf)
          for (uint32_t k = prog[a2 + g]; k < prog[a2 + g + 1]; k++) if (wl(a0 + prog[a3 + k]) == a4 - 1) { nd = a4; break; }
        wst(a1 + g, nd);
      }); break;
      case C_STMT: each([&](uint32_t g) {
        if (g >= count) return;
        const uint32_t* r = &prog[op + 6 * g];
        uint32_t hmin = kInf;
        for (uint32_t i = 0; i < r[2]; i++) { const uint32_t node = prog[r[1] + i]; if (node != kInf) hmin = std::min(hmin, wl(a1 + node)); }
        if (hmin <= a3) wor(a0 + r[0], M_REACHED | (std::min(hmin, 15u) << 16));
        if (r[3] != kInf && r[4] != kInf) {
          int fe;
          const float f = std::frexp(bitsf(wl(a2 + 2 * r[3])) * 0.999999f, &fe);
          if (less_me(bitsf(wl(a2 + 2 * r[4])), (int)wl(a2 + 2 * r[4] + 1), f, (int)wl(a2 + 2 * r[3] + 1) + fe)) wor(a0 + r[0], M_INVALIDATED);
        }
      }); break;
      case C_CF: each([&](uint32_t g) {
        if (g >= count) return;
        const uint32_t* r = &prog[op + 10 * g];
        const uint32_t kind = r[0] & 7;
        const bool intro = (r[0] >> 8) == 0;
        auto any = [&](uint32_t first, uint32_t cnt, uint32_t bit) { for (uint32_t i = 0; i < cnt; i++) if (wl(prog[first + i]) & bit) return true; return false; };
        auto open = [&](uint32_t first, uint32_t cnt) { for (uint32_t i = 0; i < cnt; i++) if (wl(prog[first + i]) == 4) return true; return false; };
        bool mh, mb, fh, fb;
        if (kind == 2) { mh = any(r[1], r[2], 1); mb = any(r[1], r[2], 2); fh = any(r[3], r[4], 1); fb = any(r[3], r[4], 2); }
        else { mh = any(r[1], r[2], 4); fh = any(r[3], r[4], 4); mb = open(r[1], r[2]); fb = open(r[3], r[4]); }
        uint32_t x = kind;
        if (intro) {
          if (!fh) return;
          x |= (mh ? 8u : 0u) | (kind == 2 ? 0u : mb ? 16u : 0u) | 32u | (fb ? 64u : 0u);
        } else {
          if (!mh) return;
          x |= 8u | (mb ? 16u : 0u) | ((kind == 2 ? fb : fh) ? 32u : 0u) | (fb ? 64u : 0u);
        }
        const uint32_t y = wl(r[5] + x);
        if (intro && (y & 1)) { wadd(a1, 1); for (int i = 8; i < 10; i++) if (r[i] != kInf) wor(a0 + r[i], M_INTRODUCED); }
        if (!intro && (y & 2)) { wadd(a1 + 1, 1); for (int i = 6; i < 8; i++) if (r[i] != kInf) wor(a0 + r[i], M_RESOLVES); }
      }); break;
      case C_SUM: each([&](uint32_t g) {
        if (g >= count) return;
        const uint32_t m = wl(a0 + g);
        for (uint32_t b = 0; b < (uint32_t)kMaskBits; b++) if ((b < 16 || b >= 20) && (m >> b & 1)) wadd(a1 + b, 1);
      }); break;
    }
    const double ms = qpu::ms_since(t0);
    R.stage_ms[dr[3] < NSTAGE ? dr[3] : 0] += ms;
    R.pass_ms[kind < NPASS ? kind : 0] += ms;
    R.dispatches++;
    R.workgroups += wgs;
  }
  R.total_ms = qpu::ms_since(t_all);
  return R;
}

// ---------------------------------------------------------------- building a plan from the knowledge
struct Options {
  std::string whatif, counterfactual;
  std::vector<std::string> counterfactuals;  // branches of main in the one plan (counterfactual is the first), then the fork
  bool fork = false, fuse = true, verify = false, timings = true, history = true;
  double threshold = 0.5;
  uint32_t budget = kDefaultBudget;
  int citations = 6, sweep = 0;
  // The reach walk (select's reachable_from): from this entity (else the what-if entity), over these predicates and direction.
  std::string reach_entity, reach_preds = kImpactPreds, reach_dir = "affected";
  int reach_hops = kMaxHops;
  // Adaptive parametrisation of the guardrail products (off: the fixed layout, 8 factors per chunk on one register width).
  // Its configured thresholds: the relative margin from every amplitude boundary beyond which a lane's factors may fuse, and
  // the least binary exponent a chunk's product may reach in f32 before the chunk is split (no underflow).
  bool adaptive = false;
  double ad_margin = 1e-3;
  int ad_min_log2 = -60;
  int ad_traces = 12;  // the traces a report shows (all are counted and digested)
  uint32_t ad_merge = 1024;  // a register width whose lanes would save fewer amplitudes than this runs at the next wider one
};
const size_t kMaxBranches = 15;  // a capsule's branch index is 4 bits of its mask
bool parse_options(const std::string& s, Options& o, std::string& why) {
  const std::string in = s.empty() ? "{}" : s;
  Parser p(in);
  J j = p.all();
  if (!p.ok || j.t != 'o') { why = "options are not a JSON object"; return false; }
  if (j.at("whatif").t == 's') o.whatif = j.at("whatif").s;
  if (j.at("counterfactual").t == 's') o.counterfactual = j.at("counterfactual").s;
  if (!o.counterfactual.empty()) o.counterfactuals.push_back(o.counterfactual);
  if (j.at("counterfactuals").t == 'a')
    for (auto& x : j.at("counterfactuals").a) {
      if (x.t != 's' || x.s.empty()) { why = "counterfactuals is a list of preset:<id> or <ref>\\t<text>"; return false; }
      o.counterfactuals.push_back(x.s);
    }
  if (j.at("fork").t == 'b') o.fork = j.at("fork").d != 0;
  if (o.counterfactuals.size() + o.fork > kMaxBranches) { why = "at most 15 branches in one plan"; return false; }
  const J& r = j.at("reach");
  if (r.t == 'o') {
    if (r.at("entity").t == 's') o.reach_entity = r.at("entity").s;
    if (r.at("predicates").t == 's') o.reach_preds = r.at("predicates").s;
    if (r.at("direction").t == 's') o.reach_dir = r.at("direction").s;
    if (r.at("max_hops").t == 'd') o.reach_hops = (int)r.at("max_hops").d;
    if (o.reach_dir != "out" && o.reach_dir != "in" && o.reach_dir != "both" && o.reach_dir != "affected") { why = "reach direction is out, in, both or affected"; return false; }
    if (o.reach_hops < 1 || o.reach_hops > 15) { why = "reach max_hops must be 1 to 15"; return false; }
  }
  if (j.at("fuse").t == 'b') o.fuse = j.at("fuse").d != 0;
  const J& ad = j.at("adaptive");
  if (ad.t == 'b') o.adaptive = ad.d != 0;
  else if (ad.t == 'o') {
    o.adaptive = ad.at("enabled").t != 'b' || ad.at("enabled").d != 0;
    if (ad.at("margin").t == 'd') o.ad_margin = ad.at("margin").d;
    if (ad.at("min_log2").t == 'd') o.ad_min_log2 = (int)ad.at("min_log2").d;
    if (ad.at("merge_below").t == 'd') o.ad_merge = (uint32_t)std::max(0.0, std::min(1048576.0, ad.at("merge_below").d));
    if (ad.at("traces").t == 'd') o.ad_traces = std::max(0, std::min(4096, (int)ad.at("traces").d));
    if (!(o.ad_margin >= 1e-6 && o.ad_margin <= 0.5)) { why = "adaptive margin must be 1e-6 to 0.5"; return false; }
    if (o.ad_min_log2 < -120 || o.ad_min_log2 > -8) { why = "adaptive min_log2 must be -120 to -8"; return false; }
  } else if (ad.t != 'n') { why = "adaptive is true, false or {margin, min_log2}"; return false; }
  if (j.at("verify").t == 'b') o.verify = j.at("verify").d != 0;
  if (j.at("timings").t == 'b') o.timings = j.at("timings").d != 0;
  if (j.at("history").t == 'b') o.history = j.at("history").d != 0;
  if (j.at("threshold").t == 'd') o.threshold = j.at("threshold").d;
  if (j.at("citations").t == 'd') o.citations = (int)j.at("citations").d;
  if (j.at("sweep").t == 'd') o.sweep = (int)j.at("sweep").d;
  if (j.at("amp_budget").t == 'd') {
    const double b = j.at("amp_budget").d;
    if (b < 1024 || b > (double)(1u << 24)) { why = "amp_budget must be 1024 to 2^24 amplitudes"; return false; }
    o.budget = (uint32_t)b;
  }
  if (o.sweep < 0 || o.sweep > 4096) { why = "sweep must be 0 to 4096 items"; return false; }
  return true;
}
struct Cap { const Fact* f; int branch; };
struct GuardLane { uint32_t cap; int branch; double base, raw; size_t factors, chunks; };
// What the adaptive parametrisation decided for a plan: per rule counts, the register widths, what the fixed layout would have
// run, the memo's use, and the traces (each decision with the inputs it read and the capsule it is about).
struct Adapt {
  size_t lanes = 0, coarse = 0, full = 0, none = 0, pruned = 0, splits = 0, chunks_fixed = 0, chunks = 0, segments = 0, hits = 0, misses = 0;
  uint64_t amps_fixed = 0, amps = 0;
  int alpha_min = 0, n_fixed = 0;
  std::map<int, size_t> neff;
  std::map<std::string, size_t> by_rule;
  std::vector<std::string> traces;
  uint64_t digest = 1469598103934665603ULL;
};
struct RuleLane { const Fact *r, *s; const Qty* sq; uint32_t out_word; int branch; uint32_t expect; };
struct ConfLane { const Fact *a, *b; uint32_t out_word; int branch; std::string key; uint32_t expect_status; };
struct Built {
  std::string bytes, error;
  uint64_t hash = 0;
  Options opt;
  std::string spec;   // the options as given, and the knowledge they were built on (kb_fingerprint)
  uint64_t fp = 0;
  std::shared_ptr<KB> forkkb;           // the first branch (a copy, kept alive with the plan)
  std::vector<std::shared_ptr<KB>> branches;  // every branch, in order: counterfactuals, then the fork
  std::vector<std::string> branch_labels;
  // Per branch (index 1 on): its gate counters (introduced, resolved) in the work buffer, and what the classical preview says.
  std::vector<uint32_t> gate_word;
  std::vector<size_t> branch_intro, branch_resolved, branch_cintro, branch_cres;
  KB* main = nullptr;
  std::vector<Cap> caps;
  std::unordered_map<const Fact*, uint32_t> cap_of;
  uint32_t mask_off = 0, obs_off = 0, dist_final = 0, dec_off = 0, nodes = 0, rows = 0;
  std::vector<uint32_t> expect;         // the masks the classical reasoner implies
  std::vector<std::pair<int, uint32_t>> row_key;  // per decision row: kernel, input pattern
  std::vector<GuardLane> guards;
  Adapt ad;
  std::vector<RuleLane> rules;
  std::vector<ConfLane> confs;
  struct PairLane { const Fact *a, *b; uint32_t dec_word; bool b_newer; int branch; };
  std::vector<PairLane> pairs;
  // The conflict lifecycle across commits (main): the pair, relation and classify decisions over every version, rows on the
  // device; the version spans (the commits a pair was current together) stay classical anchors.
  struct HistLane { int k; const Fact *a, *b; uint32_t word, aux, out; long lo, hi; };
  std::vector<HistLane> hist;
  std::string hist_classical;  // conflicts.history, classical
  uint32_t status0 = 0;        // the STATUS table's first row word
  size_t pair_lanes = 0, cf_lanes = 0, skipped_lanes = 0, lanes_recorded = 0;
  std::string root;                     // the what-if entity
  std::string reach_root;               // where the reach walk starts (the what-if entity unless the options name another)
  int root_node = -1;
  size_t whatif_candidates = 0, whatif_listed = 0;  // statements whose product may change; those impact.invalidate lists (rounded)
  std::vector<std::string> node_names;
  std::map<std::string, int> classical_depth;
  size_t intro_classical = 0, resolved_classical = 0, preview_intro = 0, preview_resolved = 0;
  Builder b;
  std::deque<qpu::Circuit> circuits;
  double record_ms = 0, build_ms = 0;
  size_t amps = 0;
};
uint64_t fnv(const void* p, size_t n, uint64_t h = 1469598103934665603ULL) {
  const unsigned char* c = (const unsigned char*)p;
  for (size_t i = 0; i < n; i++) { h ^= c[i]; h *= 1099511628211ULL; }
  return h;
}
// Header (32 words): magic, version, hash (2), flags (bit 0 verify), dispatches, slots, prog words, work words, amplitudes per
// state buffer, readback copies, readback bytes, stages, workgroup size, tile bits, then the byte offsets of the dispatch table
// {slot, x, y, stage}, the copy table {source (0 work, 1 state_a, 2 state_b), source byte offset, staging byte offset, bytes},
// prog, work (initial) and params, and the total size; capsules. prog, work and params are contiguous: one staging upload.
void finish(Built& B) {
  Builder& b = B.b;
  if (b.prog.empty()) b.prog.push_back(0);
  std::vector<uint32_t> copies;
  uint32_t rb = (uint32_t)b.work.size() * 4;
  copies.insert(copies.end(), {0u, 0u, 0u, rb});
  if (b.verify)
    for (auto& s : b.segs) {
      const uint32_t bytes = (s.items << s.n) * 8;
      copies.insert(copies.end(), {s.pol ? 2u : 1u, s.base * 8, rb, bytes});
      rb += bytes;
    }
  std::vector<uint32_t> w(32, 0);
  w[0] = kMagic; w[1] = kVersion; w[4] = b.verify ? 1 : 0; w[5] = (uint32_t)b.disp.size(); w[6] = (uint32_t)b.slots.size();
  w[7] = (uint32_t)b.prog.size(); w[8] = (uint32_t)b.work.size(); w[9] = std::max<uint32_t>(b.amp_top, 2); w[10] = (uint32_t)copies.size() / 4; w[11] = rb;
  w[12] = NSTAGE; w[13] = kWG; w[14] = kTileMax;
  w[15] = 128; w[16] = w[15] + (uint32_t)b.disp.size() * 16; w[17] = w[16] + (uint32_t)copies.size() * 4; w[18] = w[17] + (uint32_t)b.prog.size() * 4;
  w[19] = w[18] + (uint32_t)b.work.size() * 4; w[20] = w[19] + (uint32_t)b.slots.size() * 256; w[21] = (uint32_t)B.caps.size();
  std::vector<uint32_t> dt;
  for (auto& d : b.disp) dt.insert(dt.end(), {d.slot, d.x, d.y, d.stage});
  // The hash covers everything the GPU receives; the work buffer carries it back.
  uint64_t h = fnv(dt.data(), dt.size() * 4);
  h = fnv(b.prog.data(), b.prog.size() * 4, h);
  h = fnv(b.work.data() + W_HEAD, (b.work.size() - W_HEAD) * 4, h);
  for (auto& s : b.slots) h = fnv(s.data(), 256, h);
  h = fnv(w.data() + 4, 18 * 4, h);
  B.hash = h;
  w[2] = (uint32_t)h; w[3] = (uint32_t)(h >> 32);
  b.work[W_HASH] = w[2]; b.work[W_HASH + 1] = w[3]; b.work[W_CAPS] = (uint32_t)B.caps.size(); b.work[W_CAPS + 1] = kVersion;
  std::string out((const char*)w.data(), 128);
  out.append((const char*)dt.data(), dt.size() * 4);
  out.append((const char*)copies.data(), copies.size() * 4);
  out.append((const char*)b.prog.data(), b.prog.size() * 4);
  out.append((const char*)b.work.data(), b.work.size() * 4);
  for (auto& s : b.slots) out.append((const char*)s.data(), 256);
  B.bytes = std::move(out);
  B.amps = b.amp_top;
}
double raw_product(double base, const std::vector<Reason>& rs) { double c = base; for (auto& x : rs) c *= x.factor; return c; }
std::vector<qr::Lane> record(KB& kb) {
  std::vector<qr::Lane> v;
  qr::lanes = &v;
  changed(kb, true);
  (void)scan(kb);
  (void)rule_violations(kb);
  qr::lanes = nullptr;
  return v;
}
std::string vkey(const Fact* r, const Fact* s, const Qty* sq) { return r->source + "|" + r->id + "|" + s->source + "|" + s->id + "|" + sq->text; }
// The decision segments: one per kernel; batch kernels start each live pattern at its basis state, table kernels run the whole
// truth table from |0> (H on the inputs). Rows: (pattern, item); a decision's word is dec_off + its row.
struct KernelSeg { int kernel; bool table; std::vector<uint32_t> patterns; uint32_t first_row = 0; };
void circuit_stage(Built& B, std::vector<KernelSeg>& ks) {
  Builder& b = B.b;
  for (auto& kseg : ks) {
    const qr::Def& d = qr::defs()[kseg.kernel];
    B.circuits.push_back(qr::circuit(d, kseg.table));
    const qpu::Circuit& c = B.circuits.back();
    const qpu::Plan plan = qpu::compile(c, b.fuse);
    b.raw_gates += c.g.size();
    b.lowered += plan.lowered;
    b.segments++;
    const int n = c.n;
    const auto ps = b.lower_steps(flat_steps(plan), n, 0);
    std::vector<uint32_t> starts = kseg.table ? std::vector<uint32_t>{0u} : kseg.patterns;
    const uint32_t starts_off = b.put(starts);
    const uint32_t items = (uint32_t)starts.size(), per_chunk = std::max<uint32_t>(1, b.budget >> n);
    if (items > 1 && (1u << n) < kTS) b.packed_items += items;
    for (uint32_t first = 0; first < items; first += per_chunk) {
      const uint32_t cnt = std::min(per_chunk, items - first);
      const uint32_t base = b.aalloc(cnt << n);
      b.chunks++;
      const uint32_t pol = b.run_state(S_CIRCUIT, n, ps, starts_off, first, cnt, base);
      std::vector<uint32_t> rows;
      uint32_t row0;
      if (kseg.table) { for (uint32_t x = 0; x < (1u << d.k); x++) rows.insert(rows.end(), {x, 0u}); row0 = kseg.first_row; }
      else { for (uint32_t i = 0; i < cnt; i++) rows.insert(rows.end(), {starts[first + i], i}); row0 = kseg.first_row + first; }
      const uint32_t rows_off = b.put(rows);
      b.emit(S_CIRCUIT, P_READ, n, (uint32_t)rows.size() / 2, rows_off, 0, pol, {base, (uint32_t)d.k, (uint32_t)d.m, B.dec_off + row0, 0, 0, 0}, rows.size() / 2);
      SegInfo si;
      si.name = c.name; si.n = n; si.base = base; si.items = cnt; si.pol = pol; si.circuit = &c; si.k = d.k; si.table = kseg.table; si.def = &d;
      si.starts.assign(starts.begin() + first, starts.begin() + first + cnt);
      b.segs.push_back(std::move(si));
    }
  }
}
// Guard lanes: each a statement's confidence and guardrail factors, one item per chunk. Fixed layout: 8 factors per chunk, every
// lane on one register width. Adaptive (Options::adaptive): see adapt_lane.
struct GuardSpec {
  uint32_t cap; int branch; double base; std::vector<Reason> rs; uint32_t obs;
  bool coarse = false;   // adaptive: far from every boundary (resolution)
  std::string why;       // adaptive: the rule that set the resolution
  const Fact* f = nullptr;
};
// A lane's circuit: per chunk, one matrix per wire (wire 0 the confidence on the first chunk, |1> on the others), and the gates
// the logical circuit has (the confidence and one rotation per factor, fused or not).
struct LaneCircuit { std::vector<std::vector<M2>> chunks; size_t gates = 0; };

// Adaptive parameters: pure functions of the lane's factors, the capsule's classical flags, the pass context and the configured
// thresholds. No state is read but the arguments; the memo only saves recomputing what the same key gives.
//  - n_eff: a factor of exactly 1 (no discount) is pruned; the register is 1 + the widest chunk, so lanes run on the width they need.
//  - alpha_eff: a chunk is split before its product (the first with the confidence) would fall below 2^min_log2, so no chunk's
//    |amplitude|^2 leaves f32's normal range; the product's binary exponent (frexp) is carried across chunks.
//  - resolution: far from every boundary, each chunk's factors fuse into one rotation (cos^2 = their product); at or near one
//    (the threshold, the discount boundary, a conflict, a rule breach, a what-if lane) every factor keeps its own exact angle.
struct LaneParams {
  struct Wire { int reason = -1; double factor = 1; };  // reason >= 0: rs[reason]'s exact angle; else a fused factor
  std::vector<std::vector<Wire>> chunks;
  int n_eff = 1, alpha_eff = 0;
  size_t pruned = 0, splits = 0;
};
LaneParams adapt_lane(double base, const std::vector<Reason>& rs, bool coarse, int min_log2) {
  LaneParams L;
  const double floor = std::ldexp(1.0, min_log2);
  std::vector<LaneParams::Wire> cur;
  double p = base, l2 = std::log2(std::max(base, 1e-300));
  for (size_t i = 0; i < rs.size(); i++) {
    if (qr::discount_angle(rs[i]).sin2() == 0) { L.pruned++; continue; }
    const double f = rs[i].factor;
    l2 += std::log2(std::max(f, 1e-300));
    const bool wide = !coarse && cur.size() >= qr::kChunk, under = !cur.empty() && p * f < floor;
    if (wide || under) { L.splits += under; L.chunks.push_back(cur); cur.clear(); p = 1; }
    cur.push_back({(int)i, f});
    p *= f;
  }
  L.chunks.push_back(cur);
  if (coarse)
    for (auto& c : L.chunks)
      if (c.size() > 1) { double q = 1; for (auto& w : c) q *= w.factor; c = {{-1, q}}; }
  for (auto& c : L.chunks) L.n_eff = std::max(L.n_eff, 1 + (int)c.size());
  L.alpha_eff = (int)std::floor(l2) + 1;  // frexp's exponent of base * every factor
  return L;
}
uint64_t fnv(uint64_t h, const void* p, size_t n) { const unsigned char* c = (const unsigned char*)p; for (size_t i = 0; i < n; i++) h = (h ^ c[i]) * 1099511628211ULL; return h; }
uint64_t fnv(uint64_t h, const std::string& s) { h = fnv(h, s.data(), s.size()); return fnv(h, "\x1f", 1); }
uint64_t fnv(uint64_t h, double d) { return fnv(h, &d, sizeof d); }

// Memoized parameter sets: (capsule hash, n_eff, alpha_eff, pass mask) and the digest of the parameters themselves (a guardrail
// depends on more than its capsule: the statements around it), so a key always gives the same circuit. Reused across plans,
// commits and branches: a capsule unchanged since the last plan reuses its compiled rotations.
struct MemoKey {
  uint64_t capsule, params; int n_eff, alpha_eff; uint32_t pass_mask;
  bool operator<(const MemoKey& o) const { return std::tie(capsule, params, n_eff, alpha_eff, pass_mask) < std::tie(o.capsule, o.params, o.n_eff, o.alpha_eff, o.pass_mask); }
};
std::mutex g_memo_mu;
std::map<MemoKey, std::shared_ptr<const LaneCircuit>> g_memo;
const size_t kMemoMax = 8192;
void memo_clear() { std::lock_guard<std::mutex> lock(g_memo_mu); g_memo.clear(); }
size_t memo_size() { std::lock_guard<std::mutex> lock(g_memo_mu); return g_memo.size(); }

// The register (2.0) or capsule a statement belongs to: its id (and a capsule's record id), and a hash of what identifies the statement.
uint64_t capsule_hash(const Fact* f) {
  if (!f) return 0;
  uint64_t h = 1469598103934665603ULL;
  for (const std::string* x : {&f->source.str(), &f->commit.str(), &f->id, &f->text}) h = fnv(h, *x);
  return h;
}
std::string prov_link(const Fact* f) {
  if (!f) return "null";
  std::string o = "{\"statement_id\":" + jquote(f->id) + ",\"source_id\":" + jquote(f->source) + ",\"commit_sha\":" + jquote(f->commit);
  std::string rj;
  bool verified = false;
  if (qr::register_citer && qr::register_citer(f->source, f->commit, f->id, f->feat ? f->text : "#" + word_hash(f->text), rj, verified)) {
    Parser p(rj);
    return o + ",\"register_id\":" + jquote(p.all().at("register_id").s) + ",\"capsule_id\":null,\"record_id\":null}";
  }
  const auto& idx = qr::capsule_index();
  auto it = idx.find(f->source + "\x1f" + f->commit);
  if (it != idx.end()) o += ",\"capsule_id\":" + jquote(it->second.id) + ",\"record_id\":" + jquote(it->second.record_id);
  else o += ",\"capsule_id\":null,\"record_id\":null";
  return o + "}";
}
void trace(Adapt& A, const std::string& rule, const std::string& json) {
  A.by_rule[rule]++;
  A.digest = fnv(A.digest, json);
  if (A.traces.size() < 4096) A.traces.push_back(json);
}

// Lanes `ids` of gs on registers of n wires, as many lanes per run as the amplitude budget holds.
void guard_runs(Built& B, std::vector<GuardSpec>& gs, const std::vector<size_t>& ids, int n, const std::vector<std::shared_ptr<const LaneCircuit>>& circ) {
  Builder& b = B.b;
  const uint32_t per_chunk = std::max<uint32_t>(1, b.budget >> n);
  size_t at = 0;
  b.segments++;
  while (at < ids.size()) {
    std::vector<std::vector<M2>> wm(n);
    std::vector<uint32_t> lane_words;
    uint32_t items = 0;
    const size_t first_lane = at;
    while (at < ids.size()) {
      const auto& g = gs[ids[at]];
      const LaneCircuit& lc = *circ[ids[at]];
      const uint32_t nch = (uint32_t)lc.chunks.size();
      if (items && items + nch > per_chunk) break;
      int te;
      const float tm = std::frexp((float)(g.base * (1 - 1e-4)), &te);
      lane_words.insert(lane_words.end(), {items, nch, 1u, g.cap, fbits(tm), (uint32_t)te, g.obs, (uint32_t)g.branch});
      for (auto& ch : lc.chunks) for (int w = 0; w < n; w++) wm[w].push_back(w < (int)ch.size() ? ch[w] : M2{1, 0, 0, 1});
      b.raw_gates += lc.gates;
      items += nch;
      at++;
    }
    std::vector<TStep> st(n);
    for (int w = 0; w < n; w++) { st[w].kind = 1; st[w].q = w; st[w].m = wm[w]; }
    b.lowered += n;
    const auto ps = b.lower_steps(st, n, items);
    const uint32_t starts_off = b.put(std::vector<uint32_t>(items, 0u));
    const uint32_t base = b.aalloc(items << n);
    b.chunks++;
    if ((1u << n) < kTS) b.packed_items += items;
    const uint32_t pol = b.run_state(S_GUARD, n, ps, starts_off, 0, items, base);
    const uint32_t lanes_off = b.put(lane_words);
    b.emit(S_GUARD, C_GUARD, n, (uint32_t)(at - first_lane), lanes_off, 0, pol, {base, B.obs_off, B.mask_off, 0, 0, 0, 0}, at - first_lane, fbits((float)B.opt.threshold));
    SegInfo si;
    si.name = "reason.guard"; si.n = n; si.base = base; si.items = items; si.pol = pol; si.wire_m = wm;
    b.segs.push_back(std::move(si));
  }
}

void guard_stage(Built& B, std::vector<GuardSpec>& gs) {
  if (gs.empty()) return;
  size_t maxr = 1;
  for (auto& g : gs) maxr = std::max(maxr, std::min<size_t>(g.rs.size(), qr::kChunk));
  const int nfix = 1 + (int)maxr;
  const M2 I{1, 0, 0, 1}, X = qpu::matrix(qpu::G1(qpu::X, 0));
  std::vector<std::shared_ptr<const LaneCircuit>> circ(gs.size());
  if (!B.opt.adaptive) {
    // The fixed layout: 8 factors per chunk, every lane padded to the widest.
    for (size_t l = 0; l < gs.size(); l++) {
      const auto& g = gs[l];
      auto lc = std::make_shared<LaneCircuit>();
      const uint32_t nch = (uint32_t)std::max<size_t>(1, (g.rs.size() + qr::kChunk - 1) / qr::kChunk);
      size_t i = 0;
      for (uint32_t c = 0; c < nch; c++) {
        std::vector<M2> ch(nfix);
        ch[0] = c == 0 ? qpu::matrix(qpu::GA(qpu::RY, 0, qr::sine_angle(g.base))) : X;
        for (int w = 1; w < nfix; w++) ch[w] = i < g.rs.size() && (size_t)(w - 1) < qr::kChunk ? qpu::matrix(qpu::GA(qpu::RY, 0, qr::discount_angle(g.rs[i++]))) : I;
        lc->gates += 1 + std::min(qr::kChunk, g.rs.size() - std::min(g.rs.size(), (size_t)c * qr::kChunk));
        lc->chunks.push_back(std::move(ch));
      }
      circ[l] = lc;
    }
    std::vector<size_t> ids(gs.size());
    for (size_t l = 0; l < gs.size(); l++) ids[l] = l;
    guard_runs(B, gs, ids, nfix, circ);
    return;
  }
  // Adaptive: each lane's parameters (pure), its circuit from the memo or compiled once, lanes grouped by register width.
  Adapt& A = B.ad;
  A.n_fixed = nfix;
  std::map<int, std::vector<size_t>> by_width;
  std::vector<int> neffs;
  std::vector<size_t> nchunks;
  std::vector<std::string> heads;
  for (size_t l = 0; l < gs.size(); l++) {
    const auto& g = gs[l];
    const LaneParams L = adapt_lane(g.base, g.rs, g.coarse, B.opt.ad_min_log2);
    const size_t fixed_chunks = std::max<size_t>(1, (g.rs.size() + qr::kChunk - 1) / qr::kChunk);
    A.lanes++; A.pruned += L.pruned; A.splits += L.splits;
    A.chunks_fixed += fixed_chunks; A.chunks += L.chunks.size();
    A.amps_fixed += (uint64_t)fixed_chunks << nfix;
    A.neff[L.n_eff]++;
    A.alpha_min = std::min(A.alpha_min, L.alpha_eff);
    const bool fused = g.coarse && L.n_eff < 1 + (int)(g.rs.size() - L.pruned);
    const char* res = L.n_eff == 1 ? "none" : g.coarse ? "coarse" : "full";
    (L.n_eff == 1 ? A.none : g.coarse ? A.coarse : A.full)++;
    // The key: the capsule, the parameters (confidence, each wire's angle or fused factor), n_eff, alpha_eff and the pass mask
    // (bit 0: main's guardrail pass, bit 1: the what-if pass, bit 2: fused).
    uint64_t ph = fnv(1469598103934665603ULL, g.base);
    for (auto& c : L.chunks) {
      ph = fnv(ph, std::string("|"));
      for (auto& w : c) {
        if (w.reason >= 0) { const qpu::Angle a = qr::discount_angle(g.rs[w.reason]); ph = fnv(ph, &a.kind, 1); ph = fnv(ph, (double)a.p); ph = fnv(ph, (double)a.q); ph = fnv(ph, (double)a.k2); ph = fnv(ph, (double)a.k10); ph = fnv(ph, a.w); }
        else ph = fnv(ph, w.factor);
      }
    }
    const uint32_t pass_mask = (g.branch == 0 ? 1u : 2u) | (fused ? 4u : 0u);
    const MemoKey key{capsule_hash(g.f), ph, L.n_eff, L.alpha_eff, pass_mask};
    std::shared_ptr<const LaneCircuit> lc;
    {
      std::lock_guard<std::mutex> lock(g_memo_mu);
      auto it = g_memo.find(key);
      if (it != g_memo.end()) lc = it->second;
    }
    if (lc) A.hits++;
    else {
      A.misses++;
      auto c = std::make_shared<LaneCircuit>();
      c->gates = 1 + g.rs.size();
      for (size_t k = 0; k < L.chunks.size(); k++) {
        std::vector<M2> ch(L.n_eff, I);
        ch[0] = k == 0 ? qpu::matrix(qpu::GA(qpu::RY, 0, qr::sine_angle(g.base))) : X;
        for (size_t w = 0; w < L.chunks[k].size(); w++) {
          const auto& x = L.chunks[k][w];
          qpu::Angle fused;
          fused.kind = 'c'; fused.p = 1; fused.q = 1; fused.w = x.factor;
          ch[w + 1] = qpu::matrix(qpu::GA(qpu::RY, 0, x.reason >= 0 ? qr::discount_angle(g.rs[x.reason]) : fused));
        }
        c->chunks.push_back(std::move(ch));
      }
      lc = c;
      std::lock_guard<std::mutex> lock(g_memo_mu);
      if (g_memo.size() >= kMemoMax) g_memo.clear();
      g_memo[key] = lc;
    }
    circ[l] = lc;
    by_width[L.n_eff].push_back(l);
    // The traces: every decision, the inputs it read, the capsule it is about.
    const std::string head = "{\"lane\":" + std::to_string(l) + ",\"capsule\":" + std::to_string(g.cap) + ",\"pass\":\"" + (g.branch == 0 ? "guardrails" : "what-if") + "\",\"provenance\":" + prov_link(g.f);
    trace(A, "resolution", head + ",\"rule\":\"resolution\",\"chosen\":\"" + res + "\",\"why\":" + jquote(g.why) + ",\"inputs\":{\"factors\":" + std::to_string(g.rs.size()) +
                               ",\"margin\":" + jnum(B.opt.ad_margin) + ",\"threshold\":" + jnum(B.opt.threshold) + "}}");
    neffs.push_back(L.n_eff);
    nchunks.push_back(L.chunks.size());
    heads.push_back(head);
    trace(A, "n_eff", head + ",\"rule\":\"n_eff\",\"chosen\":" + std::to_string(L.n_eff) + ",\"inputs\":{\"factors\":" + std::to_string(g.rs.size()) + ",\"pruned\":" + std::to_string(L.pruned) +
                          ",\"fused\":" + (fused ? "true" : "false") + ",\"fixed_width\":" + std::to_string(nfix) + ",\"chunks\":" + std::to_string(L.chunks.size()) + ",\"fixed_chunks\":" + std::to_string(fixed_chunks) + "}}");
    if (L.splits || L.alpha_eff < B.opt.ad_min_log2)
      trace(A, "alpha_eff", head + ",\"rule\":\"alpha_eff\",\"chosen\":" + std::to_string(L.alpha_eff) + ",\"inputs\":{\"min_log2\":" + std::to_string(B.opt.ad_min_log2) +
                                ",\"splits\":" + std::to_string(L.splits) + ",\"chunks\":" + std::to_string(L.chunks.size()) + "}}");
  }
  // Register widths: a group whose lanes would save fewer amplitudes than ad_merge (a dispatch costs more) runs at the next
  // wider width, its rotations padded with identities.
  std::vector<std::pair<int, std::vector<size_t>>> groups(by_width.begin(), by_width.end());
  for (size_t i = 0; i + 1 < groups.size();) {
    uint64_t items = 0;
    for (size_t l : groups[i].second) items += nchunks[l];
    const uint64_t saved = items * ((1ull << groups[i + 1].first) - (1ull << groups[i].first));
    if (saved < B.opt.ad_merge) {
      auto& to = groups[i + 1].second;
      to.insert(to.end(), groups[i].second.begin(), groups[i].second.end());
      std::sort(to.begin(), to.end());
      trace(A, "register", "{\"rule\":\"register\",\"width\":" + std::to_string(groups[i].first) + ",\"runs_at\":" + std::to_string(groups[i + 1].first) +
                               ",\"inputs\":{\"lanes\":" + std::to_string(groups[i].second.size()) + ",\"chunks\":" + std::to_string(items) + ",\"amplitudes_saved\":" + std::to_string(saved) +
                               ",\"merge_below\":" + std::to_string(B.opt.ad_merge) + "}}");
      groups.erase(groups.begin() + i);
    } else i++;
  }
  for (auto& [n, ids] : groups) {
    for (size_t l : ids) A.amps += (uint64_t)nchunks[l] << n;
    guard_runs(B, gs, ids, n, circ);
    A.segments++;
  }
}

// A guard lane's resolution (adaptive), from the capsule's classical flags, the pass context and the configured margin: coarse
// only far from every boundary an amplitude decides (the threshold, the discount boundary) and outside every boundary the
// classical reasoner decides (a conflict, a rule breach, a what-if lane, whose invalidation compares two lanes bit for bit).
bool far_from_boundaries(const GuardSpec& g, uint32_t expect, bool whatif, const Options& o, std::string& why) {
  if (whatif) { why = "what-if boundary: the capsule's main and what-if products are compared bit for bit"; return false; }
  if (expect & (M_CONFLICT | M_DEFINITE | M_POSSIBLE | M_RULE_BREACHED)) { why = "conflict or rule boundary: the capsule is in a conflict or a rule breach"; return false; }
  double prod = 1;
  for (auto& r : g.rs) prod *= r.factor;
  const double raw = g.base * prod, thr = o.threshold;
  if (thr > 0 && std::fabs(raw - thr) <= o.ad_margin * thr) { why = "threshold boundary: the product is within the margin of the threshold"; return false; }
  if (prod < 1 && std::fabs(prod - (1 - 1e-4)) <= o.ad_margin) { why = "discount boundary: the factors' product is within the margin of 1 - 1e-4"; return false; }
  why = "far from every boundary: |product - threshold| > margin * threshold, no conflict, rule breach or what-if lane";
  return true;
}

std::shared_ptr<Built> build(const Options& opt) {
  auto Bp = std::make_shared<Built>();
  Built& B = *Bp;
  B.opt = opt;
  const auto t0 = std::chrono::steady_clock::now();
  Builder& b = B.b;
  b.verify = opt.verify; b.fuse = opt.fuse; b.budget = opt.budget;
  B.main = &g_kb;
  // The branches: hypotheses, each on a copy of main (as capsule.counterfactual does), then the store's fork. One plan holds
  // main and every branch: main's capsules are uploaded once, whatever the number of branches.
  long tmax = 0;
  for (auto& kv : g_kb.vers) for (auto& ver : kv.second) tmax = std::max(tmax, ver.time);
  for (const std::string& cf : opt.counterfactuals) {
    std::string ref = cf, text;
    if (ref.rfind("preset:", 0) == 0) { if (!preset_source(ref.substr(7), ref, text)) { B.error = "unknown preset"; return Bp; } }
    else { const size_t tab = ref.find('\t'); if (tab == std::string::npos) { B.error = "counterfactual is preset:<id> or <ref>\\t<text>"; return Bp; } text = ref.substr(tab + 1); ref = ref.substr(0, tab); }
    auto kb = std::make_shared<KB>(g_kb);
    const std::string raw = analyze_impl(text, ref);
    Parser p(raw);
    J rec = p.all();
    if (rec.t != 'o' || !p.ok) { B.error = "bad record"; return Bp; }
    add_record(*kb, rec, "hypothesis", tmax + 86400);
    B.branches.push_back(kb);
    B.branch_labels.push_back(cf.rfind("preset:", 0) == 0 ? cf : ref);
  }
  if (opt.fork && g_has_fork) { B.branches.push_back(std::make_shared<KB>(g_fork)); B.branch_labels.push_back("fork"); }
  if (!B.branches.empty()) B.forkkb = B.branches[0];
  const int nbr = 1 + (int)B.branches.size();
  std::vector<KB*> kbs{B.main};
  for (auto& k : B.branches) kbs.push_back(k.get());

  // Lanes: the decisions of one scan and one rule check per branch, in a fixed order.
  const auto tr = std::chrono::steady_clock::now();
  std::vector<std::vector<qr::Lane>> lanes(nbr);
  for (int br = 0; br < nbr; br++) lanes[br] = record(*kbs[br]);
  std::vector<qr::Lane> hl;
  if (opt.history) {
    qr::lanes = &hl;
    B.hist_classical = conflict_history(*B.main, "");
    qr::lanes = nullptr;
  }
  B.record_ms = qpu::ms_since(tr);
  for (int br = 0; br < nbr; br++)
    for (auto& f : kbs[br]->facts)
      if (f.current && f.kind != "caveat") { B.cap_of[&f] = (uint32_t)B.caps.size(); B.caps.push_back({&f, br}); }
  const uint32_t ncaps = (uint32_t)B.caps.size();
  auto capi = [&](const void* p) -> uint32_t { auto it = B.cap_of.find((const Fact*)p); return it == B.cap_of.end() ? kInf : it->second; };
  auto qidx = [](const qr::Lane& l) -> long { return l.c ? (long)((const Qty*)l.c - ((const Fact*)l.b)->qty.data()) : 0; };
  for (int br = 0; br < nbr; br++) {
    B.lanes_recorded += lanes[br].size();
    std::stable_sort(lanes[br].begin(), lanes[br].end(), [&](const qr::Lane& x, const qr::Lane& y) {
      return std::make_tuple((int)x.k, capi(x.a), capi(x.b), qidx(x), x.bits, x.aux) < std::make_tuple((int)y.k, capi(y.a), capi(y.b), qidx(y), y.bits, y.aux);
    });
  }
  // Decision rows.
  std::set<uint32_t> pats[qr::NK];
  for (int br = 0; br < nbr; br++)
    for (auto& l : lanes[br]) {
      if (capi(l.a) == kInf || capi(l.b) == kInf) continue;
      pats[l.k].insert(l.bits);
      if (l.k == qr::GATE && l.aux >> 31) pats[qr::BOUND].insert(l.aux & 0x7ff);
    }
  for (auto& l : hl) pats[l.k].insert(l.bits);
  std::vector<KernelSeg> ks;
  for (int k : {qr::PAIR, qr::CLASSIFY, qr::EDGE, qr::GATE, qr::BOUND})
    if (!pats[k].empty()) ks.push_back({k, false, std::vector<uint32_t>(pats[k].begin(), pats[k].end())});
  ks.push_back({qr::STATUS, true, {}});
  if (nbr >= 2) ks.push_back({qr::CF, true, {}});
  std::map<std::pair<int, uint32_t>, uint32_t> row_of;
  for (auto& s : ks) {
    s.first_row = (uint32_t)B.row_key.size();
    if (s.table) for (uint32_t x = 0; x < (1u << qr::defs()[s.kernel].k); x++) { row_of[{s.kernel, x}] = (uint32_t)B.row_key.size(); B.row_key.push_back({s.kernel, x}); }
    else for (uint32_t x : s.patterns) { row_of[{s.kernel, x}] = (uint32_t)B.row_key.size(); B.row_key.push_back({s.kernel, x}); }
  }
  B.rows = (uint32_t)B.row_key.size();

  // Classical results, and the masks they imply.
  B.expect.assign(ncaps, 0);
  for (uint32_t i = 0; i < ncaps; i++) B.expect[i] = M_ACTIVE | (B.caps[i].branch ? M_FORK | (uint32_t)B.caps[i].branch << kBranchShift : 0);
  std::vector<std::map<std::string, std::string>> vio(nbr);  // violation key -> certainty
  std::vector<std::set<std::string>> c_all(nbr), c_open(nbr);
  for (int br = 0; br < nbr; br++) {
    KB& kb = *kbs[br];
    const Scan& sc = scan(kb);
    for (auto& r : sc.retractions) if (r.older_fact && r.newer_fact && capi(r.older_fact) != kInf) B.expect[capi(r.older_fact)] |= M_RETRACTED;
    for (auto& o : sc.overrides) { if (capi(o.newer) != kInf) B.expect[capi(o.newer)] |= M_SUPERSEDES; if (capi(o.older) != kInf) B.expect[capi(o.older)] |= M_SUPERSEDED; }
    for (auto& c : sc.conflicts) {
      if (!c.a || !c.b) continue;
      const std::string st = conf_status(c);
      const uint32_t f = M_CONFLICT | (st == "open" ? M_OPEN : st == "resolved" ? M_RESOLVED : st == "context_difference" ? M_CONTEXT : 0u);
      for (const Fact* x : {c.a, c.b}) if (capi(x) != kInf) B.expect[capi(x)] |= f;
      c_all[br].insert(conf_key(c));
      if (c.unresolved) c_open[br].insert(conf_key(c));
    }
    for (auto& v : rule_violations(kb)) {
      vio[br][vkey(v.rule, v.stmt, v.sq)] = v.certainty;
      if (capi(v.stmt) != kInf) B.expect[capi(v.stmt)] |= v.certainty == "definite" ? M_DEFINITE : M_POSSIBLE;
      if (capi(v.rule) != kInf) B.expect[capi(v.rule)] |= M_RULE_BREACHED;
    }
  }

  // Guard lanes: every main statement; the what-if branch: the statements whose product may change.
  KB& kb = *B.main;
  std::vector<GuardSpec> gs;
  std::vector<uint32_t> gmain(ncaps, kInf), gwhat(ncaps, kInf);
  {
    const Guards& g0 = qualified(kb);
    for (uint32_t i = 0; i < ncaps; i++) {
      if (B.caps[i].branch) continue;
      const Qual& q = qualify(g0, *B.caps[i].f);
      gmain[i] = (uint32_t)gs.size();
      gs.push_back({i, 0, q.base, q.reasons, gmain[i]});
      gs.back().f = B.caps[i].f;
      const double raw = raw_product(q.base, q.reasons);
      B.guards.push_back({i, 0, q.base, raw, q.reasons.size(), std::max<size_t>(1, (q.reasons.size() + qr::kChunk - 1) / qr::kChunk)});
      if (raw < q.base * (1 - 1e-4)) B.expect[i] |= M_DISCOUNTED;
      if (raw < opt.threshold) B.expect[i] |= M_BELOW;
    }
    // The what-if entity: the one asked for, else the one most statements mention (ties: by name).
    std::string ent = opt.whatif;
    if (ent.empty()) {
      std::map<std::string, int> cnt;
      for (auto& c : B.caps) if (!c.branch) for (auto& e : c.f->ents) cnt[e]++;
      int best = 0;
      for (auto& [e, n] : cnt) if (n > best) { best = n; ent = e; }
    }
    if (!ent.empty()) {
      B.root = lookup(kb, ent);
      auto g1p = build_guards(kb, B.root, nullptr);
      const Guards& g1 = *g1p;
      std::unordered_map<std::string, int> hops;
      hops[B.root] = 0;
      const int x = g1.of(B.root);
      const bool already = g0.of(B.root) >= 0 && g0.stale[g0.of(B.root)];
      if (x >= 0) for (auto& [y, h] : downstream_of(g1, x)) hops.emplace(g1.names[y], h);
      for (uint32_t i = 0; i < ncaps && !already; i++) {
        if (B.caps[i].branch) continue;
        const Fact& f = *B.caps[i].f;
        bool near = false;
        for (auto& e : f.ents) near = near || hops.count(e);
        if (!near) continue;
        const Qual q1 = qualify_now(g1, f);
        gwhat[i] = (uint32_t)gs.size();
        gs.push_back({i, 1, q1.base, q1.reasons, gwhat[i]});
        gs.back().f = &f;
        const double r1 = raw_product(q1.base, q1.reasons), r0 = B.guards[gmain[i]].raw;
        B.guards.push_back({i, 1, q1.base, r1, q1.reasons.size(), std::max<size_t>(1, (q1.reasons.size() + qr::kChunk - 1) / qr::kChunk)});
        B.whatif_candidates++;
        if (r1 < r0 * (1 - 1e-6)) B.expect[i] |= M_INVALIDATED;
        if (std::fabs(qualify(g0, f).conf - q1.conf) >= 1e-9) B.whatif_listed++;
      }
    }
  }

  // Work layout.
  b.walloc(W_HEAD);
  B.mask_off = b.walloc(ncaps);
  for (uint32_t i = 0; i < ncaps; i++) b.work[B.mask_off + i] = B.expect[i] & kInputs;
  B.obs_off = b.walloc(2 * gs.size());
  size_t nrule = 0, nconf = 0;
  for (int br = 0; br < nbr; br++) for (auto& l : lanes[br]) { nrule += l.k == qr::GATE; nconf += l.k == qr::CLASSIFY; }
  const uint32_t rule_off = b.walloc(nrule), conf_off = b.walloc(nconf);
  const Graph* G = nullptr;
  {
    std::set<std::string> want;
    const std::string& preds = opt.reach_preds;  // as traverse reads its predicates
    for (size_t p = 0, e; p <= preds.size(); p = e + 1) { e = preds.find(',', p); if (e == std::string::npos) e = preds.size(); if (e > p) want.insert(predicate_of(preds.substr(p, e - p))); }
    G = &graph(kb, want, opt.reach_dir);
    B.nodes = (uint32_t)G->names.size();
    B.node_names = G->names;
  }
  const uint32_t dist_a = b.walloc(B.nodes, kInf), dist_b = b.walloc(B.nodes, kInf);
  B.dec_off = b.walloc(B.rows);
  B.reach_root = opt.reach_entity.empty() ? B.root : lookup(kb, opt.reach_entity);
  if (!B.reach_root.empty()) { auto it = G->id.find(B.reach_root); if (it != G->id.end()) { B.root_node = it->second; b.work[dist_a + it->second] = 0; } }

  // Stage 1: the kernels' circuits; stage 2: the guardrail products.
  circuit_stage(B, ks);
  if (opt.adaptive) {
    std::vector<char> whatif(ncaps, 0);
    for (auto& g : gs) if (g.branch) whatif[g.cap] = 1;
    for (auto& g : gs) g.coarse = far_from_boundaries(g, B.expect[g.cap], whatif[g.cap], opt, g.why);
  }
  guard_stage(B, gs);
  auto dec = [&](int k, uint32_t x) { return B.dec_off + row_of.at({k, x}); };
  B.status0 = dec(qr::STATUS, 0);
  for (auto& l : hl) B.hist.push_back({(int)l.k, (const Fact*)l.a, (const Fact*)l.b, dec(l.k, l.bits), l.aux, l.out, l.lo, l.hi});

  // Stage 3: rule bounds.
  std::vector<uint32_t> rec;
  std::vector<std::map<std::string, std::vector<uint32_t>>> rkeys(nbr), ckeys(nbr);
  std::vector<std::map<std::string, std::pair<uint32_t, uint32_t>>> rcap(nbr), ccap(nbr);
  for (int br = 0; br < nbr; br++)
    for (auto& l : lanes[br]) {
      if (l.k != qr::GATE) continue;
      const Fact *r = (const Fact*)l.a, *s = (const Fact*)l.b;
      if (capi(r) == kInf || capi(s) == kInf) { B.skipped_lanes++; continue; }
      const uint32_t word = rule_off + (uint32_t)B.rules.size();
      const std::string key = vkey(r, s, (const Qty*)l.c);
      auto it = vio[br].find(key);
      const uint32_t expect = l.out && it != vio[br].end() ? (it->second == "definite" ? 3u : 1u) : 0u;
      B.rules.push_back({r, s, (const Qty*)l.c, word, br, expect});
      rec.insert(rec.end(), {dec(qr::GATE, l.bits), l.aux >> 31 ? dec(qr::BOUND, l.aux & 0x7ff) : (1u << 31 | (l.aux & 7)), capi(s), capi(r)});
      rkeys[br][key].push_back(word);
      rcap[br][key] = {capi(s), kInf};
    }
  if (!B.rules.empty()) b.emit(S_RULE, C_RULE, 0, (uint32_t)B.rules.size(), b.put(rec), 0, 0, {B.mask_off, rule_off, 0, 0, 0, 0, 0}, B.rules.size());

  // Stage 4: supersession, conflicts, impact, the merge gate, counts.
  rec.clear();
  for (int br = 0; br < nbr; br++)
    for (auto& l : lanes[br]) {
      if (l.k != qr::PAIR) continue;
      if (capi(l.a) == kInf || capi(l.b) == kInf) { B.skipped_lanes++; continue; }
      rec.insert(rec.end(), {dec(qr::PAIR, l.bits), capi(l.a), capi(l.b), l.aux});
      B.pairs.push_back({(const Fact*)l.a, (const Fact*)l.b, dec(qr::PAIR, l.bits), l.aux != 0, br});
      B.pair_lanes++;
    }
  if (B.pair_lanes) b.emit(S_IMPACT, C_PAIR, 0, (uint32_t)B.pair_lanes, b.put(rec), 0, 0, {B.mask_off, 0, 0, 0, 0, 0, 0}, B.pair_lanes);
  rec.clear();
  for (int br = 0; br < nbr; br++) {
    std::map<std::pair<const Fact*, const Fact*>, const Conf*> by;
    for (auto& c : scan(*kbs[br]).conflicts) by[{c.a, c.b}] = &c;
    for (auto& l : lanes[br]) {
      if (l.k != qr::CLASSIFY) continue;
      auto it = by.find({(const Fact*)l.a, (const Fact*)l.b});
      if (capi(l.a) == kInf || capi(l.b) == kInf || it == by.end()) { B.skipped_lanes++; continue; }
      const std::string st = conf_status(*it->second), key = conf_key(*it->second);
      const uint32_t word = conf_off + (uint32_t)B.confs.size();
      B.confs.push_back({(const Fact*)l.a, (const Fact*)l.b, word, br, key, (uint32_t)(st == "open" ? 0 : st == "resolved" ? 1 : st == "context_difference" ? 2 : 3)});
      rec.insert(rec.end(), {dec(qr::CLASSIFY, l.bits), capi(l.a), capi(l.b), dec(qr::STATUS, 0)});
      ckeys[br][key].push_back(word);
      ccap[br][key] = {capi(l.a), capi(l.b)};
    }
  }
  if (!B.confs.empty()) b.emit(S_IMPACT, C_CONF, 0, (uint32_t)B.confs.size(), b.put(rec), 0, 0, {B.mask_off, conf_off, 0, 0, 0, 0, 0}, B.confs.size());
  // Reachability: a fixed number of BFS levels (no host check of the frontier), ping-pong between two level arrays.
  uint32_t src = dist_a, dst = dist_b;
  if (B.root_node >= 0) {
    std::vector<std::vector<uint32_t>> in(B.nodes);
    for (uint32_t u = 0; u < B.nodes; u++) for (auto* p = G->begin(u); p != G->end(u); ++p) in[p->second].push_back(u);
    std::vector<uint32_t> off{0}, idx;
    for (auto& v : in) { std::sort(v.begin(), v.end()); idx.insert(idx.end(), v.begin(), v.end()); off.push_back((uint32_t)idx.size()); }
    if (idx.empty()) idx.push_back(0);
    const uint32_t off_w = b.put(off), idx_w = b.put(idx);
    for (uint32_t L = 1; L <= (uint32_t)opt.reach_hops; L++) {
      b.emit(S_IMPACT, P_REACH, 0, B.nodes, 0, 0, 0, {src, dst, off_w, idx_w, L, 0, 0}, B.nodes);
      std::swap(src, dst);
    }
    for (auto& r : traverse(kb, B.reach_root, opt.reach_preds, opt.reach_dir, opt.reach_hops)) B.classical_depth[r.entity] = r.depth;
    B.classical_depth[B.reach_root] = 0;
  }
  B.dist_final = src;
  rec.clear();
  std::vector<uint32_t> ents;
  for (uint32_t i = 0; i < ncaps; i++) {
    if (B.caps[i].branch) continue;
    std::vector<uint32_t> nodes;
    int h = 99;
    for (auto& e : B.caps[i].f->ents) {
      auto it = G->id.find(e);
      nodes.push_back(it == G->id.end() ? kInf : (uint32_t)it->second);
      auto d = B.classical_depth.find(e);
      if (d != B.classical_depth.end()) h = std::min(h, d->second);
    }
    if (h <= opt.reach_hops) B.expect[i] |= M_REACHED | ((uint32_t)std::min(h, 15) << 16);
    rec.insert(rec.end(), {i, b.put(nodes.empty() ? std::vector<uint32_t>{kInf} : nodes), (uint32_t)nodes.size(), gmain[i], gwhat[i], 0u});
  }
  const size_t nstmt = rec.size() / 6;
  if (nstmt) b.emit(S_IMPACT, C_STMT, 0, (uint32_t)nstmt, b.put(rec), 0, 0, {B.mask_off, B.dist_final, B.obs_off, (uint32_t)opt.reach_hops, 0, 0, 0}, nstmt);
  // The merge gate: each finding key of main and of a branch through the cf table, one dispatch per branch, each with its
  // own counters (the first branch's at W_INTRODUCED and W_RESOLVED).
  if (nbr >= 2) {
    auto put_list = [&](const std::map<std::string, std::vector<uint32_t>>& m, const std::string& k, uint32_t& off, uint32_t& cnt) {
      auto it = m.find(k);
      if (it == m.end()) { off = 0; cnt = 0; return; }
      off = b.put(it->second); cnt = (uint32_t)it->second.size();
    };
    const uint32_t cft = dec(qr::CF, 0);
    // What each lane's word will hold, by key and branch: a rule key's breach bits (1 any, 2 definite); a conflict key's
    // presence and whether one of its lanes is open. The classical side of the gate counters.
    std::vector<std::map<std::string, uint32_t>> rbits(nbr), cbits(nbr);
    for (auto& r : B.rules) rbits[r.branch][vkey(r.r, r.s, r.sq)] |= r.expect;
    for (auto& c : B.confs) cbits[c.branch][c.key] |= 4u | (c.expect_status == 0 ? 8u : 0u);
    B.gate_word.assign(nbr, 0);
    B.branch_intro.assign(nbr, 0); B.branch_resolved.assign(nbr, 0); B.branch_cintro.assign(nbr, 0); B.branch_cres.assign(nbr, 0);
    for (int br = 1; br < nbr; br++) {
      B.gate_word[br] = br == 1 ? W_INTRODUCED : b.walloc(2);
      rec.clear();
      size_t lanes_br = 0;
      for (int kind : {0, 2})
        for (int side = 0; side < 2; side++) {  // 0: the branch's keys (introduced), 1: main's (resolved)
          auto& keys = kind == 2 ? rkeys : ckeys;
          auto& caps2 = kind == 2 ? rcap : ccap;
          auto& bits = kind == 2 ? rbits : cbits;
          for (auto& [key, words] : keys[side == 0 ? br : 0]) {
            (void)words;
            uint32_t mo, mc, fo, fc;
            put_list(keys[0], key, mo, mc);
            put_list(keys[br], key, fo, fc);
            auto cm = caps2[0].count(key) ? caps2[0][key] : std::make_pair(kInf, kInf);
            auto cfk = caps2[br].count(key) ? caps2[br][key] : std::make_pair(kInf, kInf);
            rec.insert(rec.end(), {(uint32_t)kind | (uint32_t)side << 8, mo, mc, fo, fc, cft, cm.first, cm.second, cfk.first, cfk.second});
            lanes_br++;
            // The kernel's input pattern, from the classical words.
            const uint32_t m = bits[0].count(key) ? bits[0][key] : 0, f = bits[br].count(key) ? bits[br][key] : 0;
            const bool mh = kind == 2 ? (m & 1) : (m & 4), mb = kind == 2 ? (m & 2) : (m & 8), fh = kind == 2 ? (f & 1) : (f & 4), fb = kind == 2 ? (f & 2) : (f & 8);
            if (side == 0 && fh) {
              const uint32_t x = (uint32_t)kind | (mh ? 8u : 0u) | (kind == 2 ? 0u : (mb ? 16u : 0u)) | 32u | (fb ? 64u : 0u);
              B.branch_cintro[br] += cf_rule(x) & 1;
            }
            if (side == 1 && mh) {
              const uint32_t x = (uint32_t)kind | 8u | (mb ? 16u : 0u) | ((kind == 2 ? fb : fh) ? 32u : 0u) | (fb ? 64u : 0u);
              B.branch_cres[br] += (cf_rule(x) >> 1) & 1;
            }
          }
        }
      B.cf_lanes += lanes_br;
      if (lanes_br) b.emit(S_IMPACT, C_CF, 0, (uint32_t)lanes_br, b.put(rec), 0, 0, {B.mask_off, B.gate_word[br], 0, 0, 0, 0, 0}, lanes_br);
      // What the classical preview says, by the same keys (conflicts and rule violations; the gate also weighs stale
      // dependencies, cycles and loops, which stay classical).
      std::set<std::string> fdef;
      for (auto& [k, c] : vio[br]) if (c == "definite") fdef.insert(k);
      for (auto& r : B.rules) {
        if (!r.expect) continue;
        const std::string key = vkey(r.r, r.s, r.sq);
        const uint32_t ci = capi(r.s);
        if (r.branch == br && (cf_rule(2 | (vio[0].count(key) ? 8u : 0u) | 32u | (r.expect == 3 ? 64u : 0u)) & 1)) { B.expect[ci] |= M_INTRODUCED; }
        if (r.branch == 0 && (cf_rule(2 | 8u | (r.expect == 3 ? 16u : 0u) | (fdef.count(key) ? 96u : 0u)) & 2)) { B.expect[ci] |= M_RESOLVES; }
      }
      for (auto& c : B.confs) {
        const bool open = c.expect_status == 0;
        if (c.branch == br && (cf_rule(0 | (c_all[0].count(c.key) ? 8u : 0u) | (c_open[0].count(c.key) ? 16u : 0u) | 32u | (open ? 64u : 0u)) & 1))
          for (const Fact* x : {c.a, c.b}) B.expect[capi(x)] |= M_INTRODUCED;
        if (c.branch == 0 && (cf_rule(0 | 8u | (open ? 16u : 0u) | (c_all[br].count(c.key) ? 32u : 0u) | (c_open[br].count(c.key) ? 64u : 0u)) & 2))
          for (const Fact* x : {c.a, c.b}) B.expect[capi(x)] |= M_RESOLVES;
      }
      const Preview pv = preview(*B.main, *kbs[br]);
      auto blocking = [](const std::string& j) { return j.rfind("{\"type\":\"conflict\"", 0) == 0 || j.rfind("{\"type\":\"rule_violation\"", 0) == 0; };
      for (auto& j : pv.introduced) B.branch_intro[br] += blocking(j);
      for (auto& j : pv.resolved) B.branch_resolved[br] += blocking(j);
      if (br == 1) { B.preview_intro = B.branch_intro[1]; B.preview_resolved = B.branch_resolved[1]; }
    }
  }
  if (ncaps) b.emit(S_IMPACT, C_SUM, 0, ncaps, 0, 0, 0, {B.mask_off, W_SUM, 0, 0, 0, 0, 0}, ncaps);
  finish(B);
  B.build_ms = qpu::ms_since(t0);
  return Bp;
}

// ---------------------------------------------------------------- checks
std::string hex64(uint64_t h) { char b[20]; snprintf(b, sizeof b, "%016llx", (unsigned long long)h); return b; }
std::string flag_list(uint32_t m) {
  std::string o = "[";
  bool first = true;
  for (int b = 0; b < kMaskBits; b++) if ((m >> b & 1) && kMaskNames[b][0]) { o += std::string(first ? "" : ",") + "\"" + kMaskNames[b] + "\""; first = false; }
  return o + "]";
}
struct Cmp { size_t n = 0, mism = 0; size_t by_bit[32] = {}; std::vector<std::string> ex; };
Cmp compare_masks(const Built& B, const uint32_t* got, const uint32_t* want) {
  Cmp c;
  c.n = B.caps.size();
  for (size_t i = 0; i < B.caps.size(); i++) {
    const uint32_t d = got[i] ^ want[i];
    if (!d) continue;
    c.mism++;
    for (int b = 0; b < 32; b++) if (d >> b & 1) c.by_bit[b]++;
    if (c.ex.size() < 4)
      c.ex.push_back("{\"capsule\":" + std::to_string(i) + ",\"text\":" + jquote(B.caps[i].f->text) + ",\"got\":" + flag_list(got[i]) + ",\"want\":" + flag_list(want[i]) +
                     ",\"hops\":[" + std::to_string(got[i] >> 16 & 15) + "," + std::to_string(want[i] >> 16 & 15) + "]}");
  }
  return c;
}
std::string cmp_json(const Cmp& c) {
  std::string by = "{";
  bool first = true;
  for (int b = 0; b < 32; b++) if (c.by_bit[b]) { by += std::string(first ? "" : ",") + "\"" + (b >= 16 && b < 20 ? "hops" : kMaskNames[b]) + "\":" + std::to_string(c.by_bit[b]); first = false; }
  std::string ex = "[";
  for (size_t i = 0; i < c.ex.size(); i++) ex += (i ? "," : "") + c.ex[i];
  return "{\"capsules\":" + std::to_string(c.n) + ",\"identical\":" + (c.mism ? "false" : "true") + ",\"mismatches\":" + std::to_string(c.mism) + ",\"by_flag\":" + by + "},\"examples\":" + ex + "]}";
}
size_t decision_mismatches(const Built& B, const uint32_t* work) {
  size_t m = 0;
  for (uint32_t r = 0; r < B.rows; r++) m += work[B.dec_off + r] != qr::synth(qr::defs()[B.row_key[r].first]).truth[B.row_key[r].second];
  return m;
}
// Sparse statevector (f64): a batch kernel's item from its basis start, the nonzero amplitudes in a hash map (pruned below
// 1e-14), dense once more than N/8 are nonzero.
struct Sparse { size_t items = 0, nnz_peak = 0, dense = 0, mismatches = 0; };
uint32_t sparse_decide(const std::vector<TStep>& st, int n, int k, int m, uint32_t start, Sparse& ss) {
  std::unordered_map<uint32_t, cd> v{{start, cd(1, 0)}};
  State d;
  bool dense = false;
  const size_t N = (size_t)1 << n;
  for (auto& s : st) {
    if (!dense && v.size() > N / 8) { d.assign(N, 0); for (auto& [x, a] : v) d[x] = a; dense = true; ss.dense++; }
    if (dense) {
      if (s.kind == 1) qpu::u1_range(d.data(), s.q, s.m[0], 0, N / 2);
      else for (size_t x = 0; x < N; x++) d[x] *= qpu::phase_of(x, s.terms, s.g);
      continue;
    }
    if (s.kind == 1) {
      const uint32_t t = 1u << s.q;
      const M2& M = s.m[0];
      std::unordered_map<uint32_t, cd> nv;
      for (auto& [x, a] : v) {
        if (x & t) { nv[x & ~t] += M.b * a; nv[x | t] += M.d * a; }
        else { nv[x] += M.a * a; nv[x | t] += M.c * a; }
      }
      v.clear();
      for (auto& [x, a] : nv) if (std::abs(a) > 1e-14) v.emplace(x, a);
    } else for (auto& [x, a] : v) a *= qpu::phase_of(x, s.terms, s.g);
    ss.nnz_peak = std::max(ss.nnz_peak, v.size());
  }
  uint32_t best = 0;
  double bp = -1;
  const uint32_t x0 = start & ((1u << k) - 1);
  for (uint32_t y = 0; y < (1u << m); y++) {
    const uint32_t i = x0 | y << k;
    double p;
    if (dense) p = std::norm(d[i]);
    else { auto it = v.find(i); p = it == v.end() ? 0 : std::norm(it->second); }
    if (p > bp) { bp = p; best = y; }
  }
  return best;
}
Sparse sparse_check(const Built& B, const uint32_t* work) {
  Sparse ss;
  uint32_t row = 0;
  for (auto& s : B.b.segs) {
    if (!s.def) continue;
    if (s.table) { row += 1u << s.k; continue; }
    const auto st = flat_steps(qpu::compile(*s.circuit, true));
    for (uint32_t i = 0; i < s.items; i++, row++) {
      ss.items++;
      ss.mismatches += sparse_decide(st, s.n, s.k, s.def->m, s.starts[i], ss) != work[B.dec_off + row];
    }
  }
  return ss;
}
// The f64 reference and the analytic amplitudes of a segment's item.
State reference(const SegInfo& s, uint32_t i, bool analytic) {
  const size_t N = (size_t)1 << s.n;
  if (s.def) {
    if (!analytic) return qpu::run_ref(*s.circuit, s.starts[i]);
    State st(N);
    const auto& truth = qr::synth(*s.def).truth;
    if (s.table) { const double a = std::exp(-0.5 * s.k * qpu::kLn2); for (uint32_t x = 0; x < (1u << s.k); x++) st[x | (size_t)truth[x] << s.k] = a; }
    else st[s.starts[i] | (size_t)truth[s.starts[i]] << s.k] = 1;
    return st;
  }
  State st(N);
  for (size_t x = 0; x < N; x++) {
    cd a = 1;
    for (int w = 0; w < s.n; w++) a *= x >> w & 1 ? s.wire_m[w][i].c : s.wire_m[w][i].a;
    st[x] = a;
  }
  return st;
}
struct Fusion { size_t segs = 0, items = 0; double fu = 0, ref = 0, an = 0; bool ok = false; };
Fusion fusion_check(const Options& opt) {
  Options of = opt, ou = opt;
  of.verify = ou.verify = true; of.fuse = true; ou.fuse = false;
  auto F = build(of), U = build(ou);
  Fusion f;
  if (!F->error.empty() || !U->error.empty()) return f;
  const Run rf = execute(F->bytes), ru = execute(U->bytes);
  for (size_t si = 0; si < F->b.segs.size() && si < U->b.segs.size(); si++) {
    const SegInfo &s = F->b.segs[si], &u = U->b.segs[si];
    const float* a = (s.pol ? rf.B : rf.A).data() + 2 * (size_t)s.base;
    const float* c = (u.pol ? ru.B : ru.A).data() + 2 * (size_t)u.base;
    const size_t N = (size_t)1 << s.n;
    for (size_t k = 0; k < 2 * N * s.items; k++) f.fu = std::max(f.fu, (double)std::fabs(a[k] - c[k]));
    const uint32_t lim = std::min<uint32_t>(s.items, 64);
    for (uint32_t i = 0; i < lim; i++) {
      f.ref = std::max(f.ref, qpu::max_err32(a + 2 * N * i, reference(s, i, false)));
      f.an = std::max(f.an, qpu::max_err32(a + 2 * N * i, reference(s, i, true)));
      f.items++;
    }
    f.segs++;
  }
  f.ok = f.segs > 0 && f.fu <= qpu::kTolF32 && f.ref <= qpu::kTolF32 && f.an <= qpu::kTolF32;
  return f;
}

// ---------------------------------------------------------------- telemetry: CPU and GPU timings by plan size, the crossover
struct Point { uint64_t amps; double cpu_ms = -1, gpu_ms = -1; };
std::map<uint64_t, Point> g_points;
std::mutex g_tel_mu;
const uint64_t kDefaultCrossover = 1u << 18;
int64_t crossover() {  // the smallest measured size from which the GPU is faster at every measured size (-1: none measured)
  std::lock_guard<std::mutex> lock(g_tel_mu);
  int64_t x = -1;
  bool any = false;
  for (auto it = g_points.rbegin(); it != g_points.rend(); ++it) {
    if (it->second.cpu_ms < 0 || it->second.gpu_ms < 0) continue;
    any = true;
    if (it->second.gpu_ms < it->second.cpu_ms) x = (int64_t)it->first; else break;
  }
  return any ? x : -2;
}
std::string policy_json(uint64_t amps, bool gpu_available) {
  const int64_t x = crossover();
  const uint64_t at = x >= 0 ? (uint64_t)x : kDefaultCrossover;
  const bool gpu = gpu_available && x != -1 && amps >= at;
  return "{\"amplitudes\":" + std::to_string(amps) + ",\"crossover\":" + (x >= 0 ? std::to_string(x) : "null") + ",\"measured\":" + (x == -2 ? "false" : "true") +
         ",\"default_crossover\":" + std::to_string(kDefaultCrossover) + ",\"recommended\":\"" + (gpu ? "webgpu" : "cpu") + "\",\"why\":" +
         jquote(x == -1 ? "the GPU was not faster at any measured size" : x == -2 ? "not measured on this device: the default crossover" : "measured crossover") + "}";
}
// A sweep plan: the pair kernel's truth table, folded B times (B x 1024 amplitudes), circuit stage only.
std::shared_ptr<Built> build_sweep(int items) {
  auto Bp = std::make_shared<Built>();
  Built& B = *Bp;
  B.opt.sweep = items;
  B.b.budget = 1u << 24;
  B.b.walloc(W_HEAD);
  const qr::Def& d = qr::defs()[qr::PAIR];
  B.circuits.push_back(qr::circuit(d, true));
  const qpu::Circuit& c = B.circuits.back();
  const qpu::Plan plan = qpu::compile(c, true);
  B.b.raw_gates = c.g.size() * items;
  B.b.lowered = plan.lowered * items;
  const auto ps = B.b.lower_steps(flat_steps(plan), c.n, 0);
  const uint32_t starts_off = B.b.put(std::vector<uint32_t>(items, 0u));
  B.dec_off = B.b.walloc(1u << d.k);
  for (uint32_t x = 0; x < (1u << d.k); x++) B.row_key.push_back({qr::PAIR, x});
  B.rows = 1u << d.k;
  const uint32_t base = B.b.aalloc((uint32_t)items << c.n);
  const uint32_t pol = B.b.run_state(S_CIRCUIT, c.n, ps, starts_off, 0, items, base);
  std::vector<uint32_t> rows;
  for (uint32_t x = 0; x < (1u << d.k); x++) rows.insert(rows.end(), {x, (uint32_t)items - 1});
  B.b.emit(S_CIRCUIT, P_READ, c.n, 1u << d.k, B.b.put(rows), 0, pol, {base, (uint32_t)d.k, (uint32_t)d.m, B.dec_off, 0, 0, 0}, 1u << d.k);
  finish(B);
  return Bp;
}
// Scaled products: one statement with many guardrail factors, as chunks of 8; the product's exponent is tracked (frexp)
// across chunks, so 0.5^300 comes back as mantissa 0.5 and exponent -299 where a plain f32 product is 0.
std::shared_ptr<Built> build_scaled(int factors, double factor, double base, bool adaptive = false) {
  auto Bp = std::make_shared<Built>();
  Built& B = *Bp;
  B.opt.adaptive = adaptive;
  B.b.walloc(W_HEAD);
  B.mask_off = B.b.walloc(1);
  B.obs_off = B.b.walloc(2);
  std::vector<Reason> rs(factors);
  for (auto& r : rs) { r.type = "caveat"; r.factor = factor; }
  std::vector<GuardSpec> gs{{0, 1, base, rs, 0}};
  B.guards.push_back({0, 1, base, raw_product(base, rs), rs.size(), (rs.size() + qr::kChunk - 1) / qr::kChunk});
  if (adaptive) gs[0].coarse = far_from_boundaries(gs[0], 0, false, B.opt, gs[0].why);
  guard_stage(B, gs);
  finish(B);
  return Bp;
}

// ---------------------------------------------------------------- the report
std::string ms(double x, bool on) { return on ? qpu::fnum(x) : std::string("null"); }
// The adaptive parametrisation: what it decided, against what the fixed layout runs, and its traces (all digested; `show` listed).
std::string adapt_json(const Built& B, bool on) {
  if (!B.opt.adaptive) return "{\"enabled\":false}";
  const Adapt& A = B.ad;
  std::string nj = "{", rj = "{", tj = "[";
  for (auto& [n, c] : A.neff) nj += std::string(nj.size() > 1 ? "," : "") + "\"" + std::to_string(n) + "\":" + std::to_string(c);
  for (auto& [r, c] : A.by_rule) rj += std::string(rj.size() > 1 ? "," : "") + "\"" + r + "\":" + std::to_string(c);
  for (size_t i = 0; i < A.traces.size() && (int)i < B.opt.ad_traces; i++) tj += (i ? "," : "") + A.traces[i];
  size_t total = 0;
  for (auto& [r, c] : A.by_rule) total += c;
  const double saved = A.amps_fixed ? 100.0 * (1.0 - (double)A.amps / (double)A.amps_fixed) : 0;
  return "{\"enabled\":true,\"margin\":" + jnum(B.opt.ad_margin) + ",\"min_log2\":" + std::to_string(B.opt.ad_min_log2) + ",\"lanes\":" + std::to_string(A.lanes) +
         ",\"resolution\":{\"coarse\":" + std::to_string(A.coarse) + ",\"full\":" + std::to_string(A.full) + ",\"none\":" + std::to_string(A.none) + "}" +
         ",\"pruned_factors\":" + std::to_string(A.pruned) + ",\"alpha_splits\":" + std::to_string(A.splits) + ",\"alpha_eff_min\":" + std::to_string(A.alpha_min) +
         ",\"n_eff\":" + nj + "},\"fixed_width\":" + std::to_string(A.n_fixed) + ",\"segments\":" + std::to_string(A.segments) +
         ",\"chunks\":{\"fixed\":" + std::to_string(A.chunks_fixed) + ",\"adaptive\":" + std::to_string(A.chunks) + "}" +
         ",\"amplitudes\":{\"fixed\":" + std::to_string(A.amps_fixed) + ",\"adaptive\":" + std::to_string(A.amps) + ",\"saved_pct\":" + qpu::fnum(saved, 1) + "}" +
         ",\"memo\":" + (on ? "{\"hits\":" + std::to_string(A.hits) + ",\"misses\":" + std::to_string(A.misses) + ",\"entries\":" + std::to_string(memo_size()) + "}" : std::string("null")) +
         ",\"by_rule\":" + rj + "},\"trace_count\":" + std::to_string(total) + ",\"trace_digest\":\"" + hex64(A.digest) + "\",\"traces\":" + tj + "]}";
}
std::string sum_json(const uint32_t* work) {
  std::string o = "{";
  bool first = true;
  for (int b = 0; b < kMaskBits; b++) if (kMaskNames[b][0]) { o += std::string(first ? "" : ",") + "\"" + kMaskNames[b] + "\":" + std::to_string(work[W_SUM + b]); first = false; }
  return o + "}";
}
std::string stage_json(const double* v, bool on) {
  std::string o = "{";
  for (int s = 0; s < (int)NSTAGE; s++) o += std::string(s ? "," : "") + "\"" + kStageNames[s] + "\":" + ms(v[s], on);
  return o + "}";
}
// The conflict lifecycle from the device's decision rows: updates and retractions (the overrides), conflicts typed by the classify
// rows, settled by the first override of a side that lived while they did, the status off the STATUS table (lifecycle view);
// opened and closed are the commits of the pair's version span. Compared with conflicts.history, entry by entry.
struct Lifecycle { std::string json; size_t total = 0, mismatched_rows = 0; bool identical = true; };
Lifecycle lifecycle(const Built& B, const uint32_t* w) {
  Lifecycle L;
  if (!B.opt.history) { L.json = "null"; return L; }
  const KB& kb = *B.main;
  std::unordered_map<long, std::string> ver;
  for (auto& kv : kb.vers) for (auto& v : kv.second) ver[v.seq] = v.commit;
  auto commit = [&](long seq) { auto it = ver.find(seq); return it == ver.end() ? std::string("?") : it->second; };
  struct Ovr { const Fact *older, *newer; long from, to; const char* kind; };
  struct Life { const Fact *a, *b; long opened, closed; uint32_t cls; const Fact* by = nullptr; const char* how = ""; long settled = kForever; };
  std::vector<Ovr> ovrs;
  std::vector<Life> lives;
  std::set<std::pair<const Fact*, const Fact*>> met;
  std::map<std::pair<const Fact*, const Fact*>, uint32_t> cls;
  auto key = [](const Fact* x, const Fact* y) { return x < y ? std::make_pair(x, y) : std::make_pair(y, x); };
  for (auto& h : B.hist) {
    L.mismatched_rows += w[h.word] != h.out;
    if (h.k == qr::CLASSIFY) cls.emplace(std::make_pair(h.a, h.b), w[h.word]);
  }
  for (auto& h : B.hist) {
    const uint32_t o = w[h.word];
    if (h.k == qr::PAIR) {
      if (!o) continue;
      met.insert(key(h.a, h.b));
      if (o & 1) { ovrs.push_back({h.aux ? h.a : h.b, h.aux ? h.b : h.a, h.lo, h.hi, "update"}); continue; }
    } else if (h.k == qr::EDGE) {
      if (!o) continue;
      if (o == 1) { ovrs.push_back({h.a, h.b, h.lo, h.hi, "retraction"}); continue; }
      if (!met.insert(key(h.a, h.b)).second) continue;
    } else continue;
    auto it = cls.find({h.a, h.b});
    if (it == cls.end()) { L.identical = false; continue; }
    Life l;
    l.a = h.a; l.b = h.b; l.opened = h.lo; l.closed = h.hi; l.cls = it->second;
    lives.push_back(l);
  }
  std::unordered_map<const Fact*, std::vector<const Ovr*>> ov_of;
  for (auto& o : ovrs) ov_of[o.older].push_back(&o);
  for (auto& l : lives) {
    if (!(l.cls >> 2 & 1)) continue;
    for (const Fact* side_f : {l.a, l.b}) {
      auto it = ov_of.find(side_f);
      if (it == ov_of.end()) continue;
      for (const Ovr* o : it->second) {
        const long s0 = std::max(o->from, l.opened);
        if (s0 >= l.closed || s0 >= o->to) continue;
        if (l.closed == kForever && o->to != kForever) continue;
        if (s0 < l.settled) { l.settled = s0; l.by = o->newer; l.how = o->kind; }
      }
    }
  }
  std::stable_sort(lives.begin(), lives.end(), [](const Life& x, const Life& y) { return x.opened < y.opened; });
  const char* const kStatus[] = {"open", "resolved", "context_difference", "closed"};
  const char* const kTypes[] = {"direct", "scope_overlap", "scope_conditional", "modality"};
  std::vector<std::string> mine, theirs;
  std::string items = "[";
  size_t n[4] = {0, 0, 0, 0};
  auto retired = [](const Life& l) {
    std::string r = "{\"kind\":\"retired\",\"statements\":[";
    bool first = true;
    for (const Fact* f : {l.a, l.b}) if (f->until == l.closed) { r += std::string(first ? "" : ",") + jquote(f->text); first = false; }
    return r + "]}";
  };
  for (auto& l : lives) {
    if (!in_ws(kb, l.a->ctx)) continue;
    const uint32_t st = w[B.status0 + ((l.cls >> 2 & 1) | (l.by ? 2u : 0u) | (l.closed != kForever ? 4u : 0u) | 8u)] & 3;
    n[st]++;
    const std::string closed = l.by ? commit(l.settled) : l.closed != kForever ? commit(l.closed) : "";
    mine.push_back(std::string(kStatus[st]) + " " + commit(l.opened) + (closed.empty() ? "" : ".." + closed) + ": " + l.a->text + " | " + l.b->text);
    items += std::string(L.total++ ? "," : "") + "{\"status\":\"" + kStatus[st] + "\",\"type\":\"" + kTypes[l.cls & 3] + "\",\"opened\":" + jquote(commit(l.opened)) +
             ",\"closed\":" + (closed.empty() ? "null" : jquote(closed)) + ",\"closed_by\":" +
             (l.by ? "{\"kind\":\"" + std::string(l.how) + "\",\"statement\":" + jquote(l.by->text) + "}" : l.closed != kForever ? retired(l) : std::string("null")) +
             ",\"a\":" + jquote(l.a->text) + ",\"b\":" + jquote(l.b->text) + "}";
  }
  {
    const std::string hj = B.hist_classical;
    Parser p(hj);
    J j = p.all();
    for (auto& c : j.at("conflicts").a) {
      const J& cl = c.at("closed");
      theirs.push_back(c.at("status").s + " " + c.at("opened").at("commit").s + (cl.t == 'o' ? ".." + cl.at("commit").s : "") + ": " + c.at("a").at("text").s + " | " + c.at("b").at("text").s);
    }
  }
  L.identical = L.identical && !L.mismatched_rows && mine == theirs;
  L.json = "{\"conflicts\":" + items + "],\"summary\":{\"total\":" + std::to_string(L.total) + ",\"open\":" + std::to_string(n[0]) + ",\"resolved\":" + std::to_string(n[1]) +
           ",\"closed\":" + std::to_string(n[3]) + ",\"context_differences\":" + std::to_string(n[2]) + "},\"lanes\":" + std::to_string(B.hist.size()) +
           ",\"rows_differ_from_classical\":" + std::to_string(L.mismatched_rows) + ",\"classical\":" + std::to_string(theirs.size()) + ",\"identical\":" + (L.identical ? "true" : "false") + "}";
  return L;
}
std::string report(const Built& B, const Run& cpu, const uint32_t* gpu_work, const std::string& gpu_tel, const float* gpu_amps, size_t gpu_amp_floats) {
  const Options& o = B.opt;
  const Builder& b = B.b;
  const uint32_t* cw = cpu.work.data();
  const uint32_t* w = gpu_work ? gpu_work : cw;
  const bool on = o.timings;
  std::string out = "{\"backend\":\"" + std::string(gpu_work ? "webgpu" : "cpu-fallback") + "\"";
  // The plan.
  size_t nstages = 0;
  {
    std::set<uint32_t> st;
    for (auto& d : b.disp) st.insert(d.stage);
    nstages = st.size();
  }
  std::string pp = "{";
  bool first = true;
  for (int k = 1; k < (int)NPASS; k++) if (b.per_pass[k]) { pp += std::string(first ? "" : ",") + "\"" + kPassNames[k] + "\":" + std::to_string(b.per_pass[k]); first = false; }
  pp += "}";
  const size_t state_passes = b.state_passes;
  // With timings off the answer is the same in every build: no plan hash, environment or policy, errors as within tolerance.
  out += ",\"plan\":{\"version\":2,\"hash\":" + (on ? "\"" + hex64(B.hash) + "\"" : std::string("null")) + ",\"bytes\":" + std::to_string(B.bytes.size()) + ",\"dispatches\":" + std::to_string(b.disp.size()) +
         ",\"compute_passes\":" + std::to_string(nstages) + ",\"command_encoders\":1,\"submits\":1,\"uploads\":1,\"readbacks\":1,\"mid_pipeline_host_syncs\":0" +
         ",\"prog_bytes\":" + std::to_string(b.prog.size() * 4) + ",\"work_bytes\":" + std::to_string(b.work.size() * 4) + ",\"state_bytes\":" + std::to_string((size_t)B.amps * 16) +
         ",\"amp_budget\":" + std::to_string(b.budget) + ",\"amp_peak\":" + std::to_string(B.amps) + ",\"chunks\":" + std::to_string(b.chunks) + ",\"segments\":" + std::to_string(b.segments) +
         ",\"capsules\":" + std::to_string(B.caps.size()) + ",\"decision_rows\":" + std::to_string(B.rows) +
         ",\"lanes\":{\"recorded\":" + std::to_string(B.lanes_recorded) + ",\"pair\":" + std::to_string(B.pair_lanes) + ",\"conflict\":" + std::to_string(B.confs.size()) +
         ",\"rule\":" + std::to_string(B.rules.size()) + ",\"guard\":" + std::to_string(B.guards.size()) + ",\"cf\":" + std::to_string(B.cf_lanes) + ",\"history\":" + std::to_string(B.hist.size()) + ",\"skipped\":" + std::to_string(B.skipped_lanes) + "}" +
         ",\"per_pass\":" + pp + "}";
  out += ",\"fusion\":{\"raw_gates\":" + std::to_string(b.raw_gates) + ",\"lowered_ops\":" + std::to_string(b.lowered) + ",\"state_passes\":" + std::to_string(state_passes) +
         ",\"fusion_ratio\":" + qpu::fnum(state_passes ? (double)b.raw_gates / state_passes : 0, 2) + ",\"tiles\":" + std::to_string(b.tiles) + ",\"tiled_ops\":" + std::to_string(b.tiled_ops) +
         ",\"packed_items\":" + std::to_string(b.packed_items) + "}";
  out += ",\"adaptive\":" + adapt_json(B, on);
  // What came back.
  const bool hash_ok = w[W_HASH] == (uint32_t)B.hash && w[W_HASH + 1] == (uint32_t)(B.hash >> 32);
  const Cmp classical = compare_masks(B, w + B.mask_off, B.expect.data());
  const size_t dm = decision_mismatches(B, w);
  out += ",\"hash_match\":" + std::string(hash_ok ? "true" : "false") + ",\"masks\":" + sum_json(w);
  out += ",\"decisions\":{\"rows\":" + std::to_string(B.rows) + ",\"exact\":" + (dm ? "false" : "true") + ",\"mismatches\":" + std::to_string(dm) + "}";
  std::string parity = "{\"classical\":" + cmp_json(classical);
  bool gpu_cpu = true;
  if (gpu_work) {
    const Cmp gc = compare_masks(B, w + B.mask_off, cw + B.mask_off);
    size_t words = 0;
    for (size_t i = 0; i < cpu.work.size(); i++) words += w[i] != cw[i];
    gpu_cpu = !gc.mism && !words;
    parity += ",\"cpu_fallback\":" + cmp_json(gc) + ",\"work_words_differ\":" + std::to_string(words);
  }
  // Precision: the guardrail products against the classical f64 products.
  double rel = 0;
  int min_e = 0;
  size_t maxch = 0, rdiff = 0;
  for (size_t g = 0; g < B.guards.size(); g++) {
    const double m = bitsf(w[B.obs_off + 2 * g]);
    const int e = (int)w[B.obs_off + 2 * g + 1];
    const double v = std::ldexp(m, e), want = B.guards[g].raw;
    rel = std::max(rel, std::fabs(v - want) / std::max(want, 1e-300));
    min_e = std::min(min_e, e);
    maxch = std::max(maxch, B.guards[g].chunks);
    rdiff += qr::round3(v) != qr::round3(want);
  }
  out += ",\"precision\":{\"guard_lanes\":" + std::to_string(B.guards.size()) + ",\"max_rel_err_vs_f64\":" + (on ? qpu::enum_(rel) : "null") + ",\"within_1e-5\":" + (rel <= 1e-5 ? "true" : "false") +
         ",\"min_exponent\":" + std::to_string(min_e) + ",\"max_chunks\":" + std::to_string(maxch) + ",\"rounded_differ\":" + std::to_string(rdiff) + "}";
  // What-if: reach and invalidation.
  size_t reached = 0, creached = 0, inval = 0, cinval = 0;
  for (size_t i = 0; i < B.caps.size(); i++) {
    reached += (w[B.mask_off + i] & M_REACHED) != 0; creached += (B.expect[i] & M_REACHED) != 0;
    inval += (w[B.mask_off + i] & M_INVALIDATED) != 0; cinval += (B.expect[i] & M_INVALIDATED) != 0;
  }
  size_t nodes_reached = 0, node_mism = 0;
  for (uint32_t v = 0; v < B.nodes; v++) {
    const uint32_t d = w[B.dist_final + v];
    nodes_reached += d != kInf;
    auto it = B.classical_depth.find(B.node_names[v]);
    node_mism += (it == B.classical_depth.end()) != (d == kInf) || (it != B.classical_depth.end() && (uint32_t)it->second != d);
  }
  out += ",\"whatif\":{\"entity\":" + jquote(B.root) + (B.reach_root != B.root || !o.reach_entity.empty() ? ",\"reach\":{\"entity\":" + jquote(B.reach_root) + ",\"predicates\":" + jquote(o.reach_preds) +
         ",\"direction\":" + jquote(o.reach_dir) + ",\"max_hops\":" + std::to_string(o.reach_hops) + "}" : std::string()) + ",\"impact\":{\"nodes\":" + std::to_string(B.nodes) + ",\"reached\":" + std::to_string(nodes_reached) +
         ",\"classical_reached\":" + std::to_string(B.classical_depth.size()) + ",\"levels_agree\":" + (node_mism ? "false" : "true") + ",\"statements_reached\":" + std::to_string(reached) +
         ",\"classical_statements\":" + std::to_string(creached) + "},\"invalidation\":{\"candidates\":" + std::to_string(B.whatif_candidates) + ",\"invalidated\":" + std::to_string(inval) +
         ",\"classical\":" + std::to_string(cinval) + ",\"listed_by_impact_invalidate\":" + std::to_string(B.whatif_listed) + "}}";
  if (B.forkkb) {
    const uint32_t intro = w[W_INTRODUCED], res = w[W_RESOLVED];
    size_t cintro = 0;
    for (size_t i = 0; i < B.caps.size(); i++) cintro += B.caps[i].branch == 1 && (B.expect[i] & M_INTRODUCED) != 0;
    // Every branch of the plan: its gate counters off the device, the same counts worked out classically from the lanes'
    // words, and the classical preview's (conflicts and rule violations).
    std::string bj = "[";
    for (size_t br = 1; br <= B.branches.size(); br++) {
      const uint32_t di = w[B.gate_word[br]], dr = w[B.gate_word[br] + 1];
      size_t caps_br = 0;
      for (auto& c : B.caps) caps_br += c.branch == (int)br;
      bj += std::string(br > 1 ? "," : "") + "{\"branch\":" + jquote(B.branch_labels[br - 1]) + ",\"index\":" + std::to_string(br) + ",\"capsules\":" + std::to_string(caps_br) +
            ",\"introduced\":" + std::to_string(di) + ",\"resolved\":" + std::to_string(dr) + ",\"classical_introduced\":" + std::to_string(B.branch_cintro[br]) +
            ",\"classical_resolved\":" + std::to_string(B.branch_cres[br]) + ",\"agree\":" + (di == B.branch_cintro[br] && dr == B.branch_cres[br] ? "true" : "false") +
            ",\"mergeable\":" + (di ? "false" : "true") + ",\"preview\":{\"introduced\":" + std::to_string(B.branch_intro[br]) + ",\"resolved\":" + std::to_string(B.branch_resolved[br]) +
            ",\"mergeable\":" + (B.branch_intro[br] ? "false" : "true") + "}}";
    }
    out += ",\"branches\":" + bj + "]";
    out += ",\"gate\":{\"branch\":" + jquote(B.branch_labels[0]) + ",\"introduced\":" + std::to_string(intro) + ",\"resolved\":" + std::to_string(res) +
           ",\"mergeable\":" + (intro ? "false" : "true") + ",\"classical_mergeable\":" + (cintro ? "false" : "true") + ",\"preview\":{\"introduced\":" + std::to_string(B.preview_intro) +
           ",\"resolved\":" + std::to_string(B.preview_resolved) + ",\"mergeable\":" + (B.preview_intro ? "false" : "true") + "},\"kinds\":[\"conflict\",\"rule_violation\"]}";
  }
  // The CPU fallback against itself unfused, and the sparse executor's decisions.
  const Sparse sp = sparse_check(B, w);
  parity += ",\"sparse\":{\"items\":" + std::to_string(sp.items) + ",\"decisions_identical\":" + (sp.mismatches ? "false" : "true") + ",\"mismatches\":" + std::to_string(sp.mismatches) +
            ",\"nnz_peak\":" + std::to_string(sp.nnz_peak) + ",\"dense_switches\":" + std::to_string(sp.dense) + "}";
  if (o.verify) {
    const Fusion f = fusion_check(o);
    auto err = [on](double x) { return on ? qpu::enum_(x) : std::string(x <= 1e-5 ? "\"<=1e-5\"" : "\">1e-5\""); };
    parity += ",\"fusion\":{\"segments\":" + std::to_string(f.segs) + ",\"items_checked\":" + std::to_string(f.items) + ",\"max_abs_err\":{\"fused_vs_unfused\":" + err(f.fu) +
              ",\"fused_vs_reference\":" + err(f.ref) + ",\"fused_vs_analytic\":" + err(f.an) + "},\"tolerance\":1e-5,\"pass\":" + (f.ok ? "true" : "false") + "}";
    if (gpu_amps) {  // the GPU's amplitudes against the fallback's
      double e = 0;
      size_t at = 0;
      for (auto& s : b.segs) {
        const float* c = (s.pol ? cpu.B : cpu.A).data() + 2 * (size_t)s.base;
        const size_t nf = 2 * ((size_t)s.items << s.n);
        for (size_t k = 0; k < nf && at + k < gpu_amp_floats; k++) e = std::max(e, (double)std::fabs(gpu_amps[at + k] - c[k]));
        at += nf;
      }
      parity += ",\"gpu_amplitudes_vs_cpu\":" + err(e);
    }
  }
  const Lifecycle life = lifecycle(B, w);
  out += ",\"lifecycle\":" + life.json;
  parity += ",\"lifecycle\":" + std::string(!B.opt.history ? "null" : life.identical ? "true" : "false");
  const bool all = hash_ok && !classical.mism && !dm && gpu_cpu && !sp.mismatches && life.identical;
  parity += ",\"all\":" + std::string(all ? "true" : "false") + "}";
  out += ",\"parity\":" + parity;
  // Telemetry.
  std::string passes = "{";
  first = true;
  for (int k = 1; k < (int)NPASS; k++) if (b.per_pass[k]) { passes += std::string(first ? "" : ",") + "\"" + kPassNames[k] + "\":" + ms(cpu.pass_ms[k], on); first = false; }
  passes += "}";
  out += ",\"telemetry\":{\"environment\":" + (on ? "{\"build\":" + jquote(build_mode()) + ",\"simd\":" + jquote(simd_mode()) + ",\"workers\":" + std::to_string(actor::workers()) + "}" : std::string("null")) +
         ",\"record_ms\":" + ms(B.record_ms, on) + ",\"build_ms\":" + ms(B.build_ms, on) + ",\"cpu\":{\"total_ms\":" + ms(cpu.total_ms, on) + ",\"stages_ms\":" + stage_json(cpu.stage_ms, on) +
         ",\"passes_ms\":" + passes + ",\"dispatches\":" + std::to_string(cpu.dispatches) + ",\"workgroups\":" + std::to_string(cpu.workgroups) + "}";
  if (!gpu_tel.empty()) out += ",\"gpu\":" + gpu_tel;
  out += ",\"policy\":" + (on ? policy_json(B.amps, !gpu_tel.empty()) : std::string("null")) + "}";
  // The lanes' outcomes as the reasoner states them: updates, conflicts and their status, breaches, what the what-if lowers.
  {
    const char* const kStatus[] = {"open", "resolved", "context_difference", "closed"};
    const size_t lim = 40;
    std::string u = "[", c = "[", br = "[", iv = "[";
    size_t nu = 0, nc = 0, nb = 0;
    for (auto& p : B.pairs)
      if ((w[p.dec_word] & 1) && nu++ < lim)
        u += std::string(nu > 1 ? "," : "") + "{\"newer\":" + jquote((p.b_newer ? p.b : p.a)->text) + ",\"older\":" + jquote((p.b_newer ? p.a : p.b)->text) + ",\"branch\":\"" + (p.branch ? "branch" : "main") + "\"}";
    for (auto& x : B.confs)
      if (nc++ < lim)
        c += std::string(nc > 1 ? "," : "") + "{\"status\":\"" + kStatus[w[x.out_word] & 3] + "\",\"classical\":\"" + kStatus[x.expect_status & 3] + "\",\"a\":" + jquote(x.a->text) +
             ",\"b\":" + jquote(x.b->text) + ",\"branch\":\"" + (x.branch ? "branch" : "main") + "\"}";
    for (auto& x : B.rules)
      if (w[x.out_word] && nb++ < lim)
        br += std::string(nb > 1 ? "," : "") + "{\"certainty\":\"" + ((w[x.out_word] & 2) ? "definite" : "possible") + "\",\"statement\":" + jquote(x.s->text) + ",\"rule\":" + jquote(x.r->text) +
              ",\"figure\":" + jquote(x.sq->text) + ",\"branch\":\"" + (x.branch ? "branch" : "main") + "\"}";
    struct Drop { uint32_t cap; double before, after; };
    std::vector<Drop> drops;
    std::vector<double> conf0(B.caps.size(), -1), conf1(B.caps.size(), -1);
    for (size_t g = 0; g < B.guards.size(); g++) {
      const double v = qr::round3(std::ldexp((double)bitsf(w[B.obs_off + 2 * g]), (int)w[B.obs_off + 2 * g + 1]));
      (B.guards[g].branch ? conf1 : conf0)[B.guards[g].cap] = v;
    }
    for (uint32_t i = 0; i < B.caps.size(); i++) if (w[B.mask_off + i] & M_INVALIDATED) drops.push_back({i, conf0[i], conf1[i]});
    std::stable_sort(drops.begin(), drops.end(), [](const Drop& a, const Drop& b) { return a.after - a.before < b.after - b.before; });
    for (size_t j = 0; j < drops.size() && j < lim; j++)
      iv += std::string(j ? "," : "") + "{\"statement\":" + jquote(B.caps[drops[j].cap].f->text) + ",\"before\":" + qpu::fnum(drops[j].before, 3) + ",\"after\":" + qpu::fnum(drops[j].after, 3) +
            ",\"hops\":" + ((w[B.mask_off + drops[j].cap] & M_REACHED) ? std::to_string(w[B.mask_off + drops[j].cap] >> 16 & 15) : "null") + "}";
    out += ",\"lanes\":{\"updates\":" + u + "],\"conflicts\":" + c + "],\"breaches\":" + br + "],\"invalidated\":" + iv + "]}";
  }
  // Findings, rehydrated from the masks and cited back to their capsules.
  const uint32_t order[] = {M_INTRODUCED, M_DEFINITE, M_OPEN, M_INVALIDATED, M_SUPERSEDED, M_POSSIBLE, M_RULE_BREACHED, M_CONTEXT, M_RESOLVES, M_DISCOUNTED, M_REACHED};
  std::vector<uint32_t> pick;
  std::set<uint32_t> seen;
  for (uint32_t bit : order)
    for (uint32_t i = 0; i < B.caps.size() && (int)pick.size() < o.citations; i++)
      if ((w[B.mask_off + i] & bit) && seen.insert(i).second) pick.push_back(i);
  std::string fs = "[";
  size_t linked = 0, rehyd = 0;
  for (size_t j = 0; j < pick.size(); j++) {
    const uint32_t i = pick[j], m = w[B.mask_off + i];
    const auto c = qr::cite(*B.caps[i].f);
    linked += c.linked; rehyd += c.rehydrated;
    std::string conf = "null";
    for (size_t g = 0; g < B.guards.size(); g++)
      if (B.guards[g].cap == i && B.guards[g].branch == 0) conf = qpu::fnum(qr::round3(std::ldexp((double)bitsf(w[B.obs_off + 2 * g]), (int)w[B.obs_off + 2 * g + 1])), 3);
    fs += std::string(j ? "," : "") + "{\"capsule\":" + std::to_string(i) + ",\"branch\":\"" + (B.caps[i].branch ? "branch" : "main") + "\",\"flags\":" + flag_list(m) +
          ",\"hops\":" + ((m & M_REACHED) ? std::to_string(m >> 16 & 15) : "null") + ",\"confidence\":" + conf + ",\"cite\":" + c.json + "}";
  }
  out += ",\"findings\":" + fs + "],\"provenance\":{\"cited\":" + std::to_string(pick.size()) + ",\"linked\":" + std::to_string(linked) + ",\"rehydrated\":" + std::to_string(rehyd) +
         ",\"all_rehydrated\":" + (linked == rehyd ? "true" : "false") + "}";
  out += ",\"acceptance\":{\"zero_mid_pipeline_host_syncs\":true,\"single_upload_single_readback\":true,\"classical_parity\":" + std::string(!classical.mism && !dm ? "true" : "false") +
         (gpu_work ? ",\"webgpu_cpu_parity\":" + std::string(gpu_cpu ? "true" : "false") : std::string()) + "}";
  return out + "}";
}

// ---------------------------------------------------------------- ops and the WebGPU side's C API
std::map<uint64_t, std::shared_ptr<Built>> g_built;  // recent plans by hash (the page checks the GPU's result against them)
std::mutex g_built_mu;
// What the knowledge is: a plan holds pointers into it, so any change (a new version, a reset, a merge, an alias, a reload)
// makes a plan stale. The vectors' addresses, sizes and current flags, the record count, names and contexts, of main and fork.
uint64_t kb_fingerprint() {
  auto mix = [](uint64_t h, uint64_t v) { return (h ^ v) * 1099511628211ULL; };
  uint64_t h = 1469598103934665603ULL;
  for (const KB* kb : {&g_kb, g_has_fork ? &g_fork : nullptr}) {
    if (!kb) { h = mix(h, 0x9e37); continue; }
    h = mix(h, kb->instance.id); h = mix(h, (uint64_t)kb->seq); h = mix(h, kb->facts.size()); h = mix(h, kb->edges.size());
    h = mix(h, (uint64_t)(uintptr_t)kb->facts.data()); h = mix(h, (uint64_t)(uintptr_t)kb->edges.data());
    h = mix(h, kb->canon.size()); h = mix(h, kb->vers.size()); h = mix(h, kb->ctx_kind.size());
    uint64_t c = 0;
    for (size_t i = 0; i < kb->facts.size(); i++) c = mix(c, kb->facts[i].current ? i + 1 : 0);
    for (size_t i = 0; i < kb->edges.size(); i++) c = mix(c, kb->edges[i].current ? i + 1 : 0);
    h = mix(h, c);
  }
  return h;
}
// The GPU's readbacks of recent plans, by plan hash and the knowledge it was run on (its work words and the runner's
// telemetry): an engine session whose plan the page ran on WebGPU reads its masks from these instead of the CPU fallback's run.
// A readback serves only the knowledge it was run on: the same plan bytes over a knowledge base rebuilt since are run again.
struct GpuRun { std::vector<uint32_t> words; std::string telemetry; };
std::map<std::pair<uint64_t, uint64_t>, GpuRun> g_gpu_runs;
void stash_gpu(uint64_t hash, uint64_t fp, const std::vector<uint32_t>& words, const std::string& tel) {
  std::lock_guard<std::mutex> lock(g_built_mu);
  const std::pair<uint64_t, uint64_t> key{hash, fp};
  if (g_gpu_runs.size() >= 8 && !g_gpu_runs.count(key)) g_gpu_runs.erase(g_gpu_runs.begin());
  g_gpu_runs[key] = {words, tel};
}
bool gpu_run_of(uint64_t hash, uint64_t fp, GpuRun& out) {
  std::lock_guard<std::mutex> lock(g_built_mu);
  auto it = g_gpu_runs.find({hash, fp});
  if (it == g_gpu_runs.end()) return false;
  out = it->second;
  return true;
}
std::shared_ptr<Built> plan_for(const std::string& spec, std::string& why) {
  Options o;
  if (!parse_options(spec, o, why)) return nullptr;
  const uint64_t fp = kb_fingerprint();
  if (!o.sweep) {  // the same options on the same knowledge: the plan already built (an engine session's, run again on the GPU)
    std::lock_guard<std::mutex> lock(g_built_mu);
    for (auto& [h, b] : g_built) if (b->spec == spec && b->fp == fp) return b;
  }
  auto B = o.sweep ? build_sweep(o.sweep) : build(o);
  if (!B->error.empty()) { why = B->error; return nullptr; }
  B->spec = spec; B->fp = fp;
  std::lock_guard<std::mutex> lock(g_built_mu);
  if (g_built.size() >= 8) g_built.erase(g_built.begin());
  g_built[B->hash] = B;
  return B;
}
std::string sweep_json() {
  std::string o = "{\"specs\":[";
  const int sizes[] = {1, 4, 16, 64, 256, 1024};
  for (int i = 0; i < 6; i++) o += std::string(i ? "," : "") + "{\"sweep\":" + std::to_string(sizes[i]) + "}";
  return o + "],\"kernel\":\"pair\",\"amplitudes_per_item\":1024}";
}
std::string sweep_report(const Built& B, const Run& cpu, const uint32_t* gpu_work, double gpu_ms) {
  if (gpu_ms >= 0) {
    std::lock_guard<std::mutex> lock(g_tel_mu);
    Point& p = g_points[B.amps];
    p.amps = B.amps; p.cpu_ms = cpu.total_ms; p.gpu_ms = gpu_ms;
  }
  const size_t dm = decision_mismatches(B, gpu_work ? gpu_work : cpu.work.data());
  return "{\"sweep\":" + std::to_string(B.opt.sweep) + ",\"amplitudes\":" + std::to_string(B.amps) + ",\"dispatches\":" + std::to_string(B.b.disp.size()) +
         ",\"cpu_ms\":" + qpu::fnum(cpu.total_ms) + ",\"gpu_ms\":" + (gpu_ms >= 0 ? qpu::fnum(gpu_ms) : "null") + ",\"decisions_exact\":" + (dm ? "false" : "true") + "}";
}
std::string telemetry_json() {
  std::string pts = "[";
  {
    std::lock_guard<std::mutex> lock(g_tel_mu);
    bool first = true;
    for (auto& [a, p] : g_points) {
      pts += std::string(first ? "" : ",") + "{\"amplitudes\":" + std::to_string(a) + ",\"cpu_ms\":" + qpu::fnum(p.cpu_ms) + ",\"gpu_ms\":" + (p.gpu_ms >= 0 ? qpu::fnum(p.gpu_ms) : "null") + "}";
      first = false;
    }
  }
  const int64_t x = crossover();
  return "{\"points\":" + pts + "],\"crossover\":" + (x >= 0 ? std::to_string(x) : "null") + ",\"measured\":" + (x == -2 ? "false" : "true") + ",\"default_crossover\":" + std::to_string(kDefaultCrossover) + "}";
}
std::string op(const std::string& name, const std::string& arg) {
  if (name == "qpu.pipeline.wgsl") return "{\"wgsl\":" + jquote(wgsl()) + ",\"workgroup_size\":256,\"tile_max_bits\":10}";
  if (name == "qpu.pipeline.sweep") return sweep_json();
  if (name == "qpu.telemetry") return telemetry_json();
  if (name == "qpu.pipeline.scaled") {
    const std::string in = arg.empty() ? "{}" : arg;
    Parser p(in);
    J j = p.all();
    const int n = j.at("factors").t == 'd' ? (int)j.at("factors").d : 300;
    const double f = j.at("factor").t == 'd' ? j.at("factor").d : 0.5, base = j.at("base").t == 'd' ? j.at("base").d : 0.5;
    const bool on = j.at("timings").t != 'b' || j.at("timings").d != 0;  // off: the same answer in every build
    if (n < 1 || n > 4096 || !(f > 0 && f <= 1) || !(base > 0 && base <= 1)) return "{\"error\":\"factors 1-4096, factor and base in (0, 1]\"}";
    const bool adaptive = j.at("adaptive").t == 'b' && j.at("adaptive").d != 0;
    auto B = build_scaled(n, f, base, adaptive);
    const Run r = execute(B->bytes);
    const float m = bitsf(r.work[B->obs_off]);
    const int e = (int)r.work[B->obs_off + 1];
    float naive = (float)base;
    for (int i = 0; i < n; i++) naive *= (float)f;
    const double le = std::log2(base) + n * std::log2(f), lv = std::log2((double)m) + e;  // log2 of the exact product and of what came back
    return "{\"factors\":" + std::to_string(n) + ",\"factor\":" + jnum(f) + ",\"base\":" + jnum(base) + ",\"chunks\":" + std::to_string(adaptive ? B->ad.chunks : B->guards[0].chunks) +
           ",\"mantissa\":" + (on ? jnum(m) : std::string("null")) + ",\"exponent\":" + std::to_string(e) + ",\"log2\":" + qpu::fnum(lv, on ? 6 : 3) + ",\"log2_exact\":" + qpu::fnum(le, on ? 6 : 3) +
           ",\"rel_err\":" + (on ? qpu::enum_(std::fabs(std::exp2(lv - le) - 1)) : std::string(std::fabs(std::exp2(lv - le) - 1) <= 1e-5 ? "\"<=1e-5\"" : "\">1e-5\"")) + ",\"f32_plain_product\":" + jnum(naive) + ",\"underflows_without_exponent\":" + (naive == 0 ? "true" : "false") +
           ",\"adaptive\":" + (adaptive ? adapt_json(*B, false) : std::string("{\"enabled\":false}")) + "}";
  }
  std::string why;
  auto B = plan_for(arg, why);
  if (!B) return "{\"error\":" + jquote(why) + "}";
  const Run cpu = execute(B->bytes);
  if (B->opt.sweep) return sweep_report(*B, cpu, nullptr, -1);
  return report(*B, cpu, nullptr, "", nullptr, 0);
}
}  // namespace qpipe
std::string qpipe_op(const std::string& op, const std::string& arg) { return qpipe::op(op, arg); }
}  // namespace

extern "C" {
// The pipeline kernel's WGSL source.
const char* qpu_pipe_wgsl() { qpu::g_out = qpipe::wgsl(); return qpu::g_out.c_str(); }
// The plan for options (bytes; length: qpu_len()), or NULL with qpu_len() 0 when the options are not valid.
const unsigned char* qpu_pipe_plan(const char* spec) {
  std::string why;
  auto B = qpipe::plan_for(spec ? spec : "{}", why);
  qpu::g_out = B ? B->bytes : std::string();
  return B ? (const unsigned char*)qpu::g_out.data() : nullptr;
}
// The GPU's readback (the work buffer, then in verify mode the segments' amplitudes) checked against the CPU fallback's run of
// the same plan and the classical reasoner; telemetry: the runner's counters and timings (JSON object). JSON.
const char* qpu_pipe_check(const char* spec, const unsigned char* bytes, int len, const char* telemetry) {
  using namespace qpipe;
  std::string why;
  Options o;
  if (!parse_options(spec ? spec : "{}", o, why)) { qpu::g_out = "{\"error\":" + jquote(why) + "}"; return qpu::g_out.c_str(); }
  std::shared_ptr<Built> B;
  if (bytes && len >= 16) {
    uint32_t h[2];
    memcpy(h, bytes, 8);
    std::lock_guard<std::mutex> lock(g_built_mu);
    auto it = g_built.find((uint64_t)h[0] | (uint64_t)h[1] << 32);
    if (it != g_built.end()) B = it->second;
  }
  if (!B) B = plan_for(spec ? spec : "{}", why);  // not one of the recent plans: rebuilt (its hash must then match)
  if (!B) { qpu::g_out = "{\"error\":" + jquote(why) + "}"; return qpu::g_out.c_str(); }
  const size_t words = B->b.work.size();
  if (!bytes || len < 0 || (size_t)len < words * 4) { qpu::g_out = "{\"error\":\"readback has " + std::to_string(len) + " bytes, want at least " + std::to_string(words * 4) + "\"}"; return qpu::g_out.c_str(); }
  std::vector<uint32_t> gw(words);
  memcpy(gw.data(), bytes, words * 4);
  std::vector<float> amps(((size_t)len - words * 4) / 4);
  if (!amps.empty()) memcpy(amps.data(), bytes + words * 4, amps.size() * 4);
  std::string tel = telemetry && *telemetry ? telemetry : "";
  double gpu_ms = -1;
  if (!tel.empty()) { Parser p(tel); J j = p.all(); if (!p.ok || j.t != 'o') tel.clear(); else if (j.at("ms").t == 'd') gpu_ms = j.at("ms").d; }
  const Run cpu = execute(B->bytes);
  if (!B->opt.sweep && gw[W_HASH] == (uint32_t)B->hash && gw[W_HASH + 1] == (uint32_t)(B->hash >> 32)) stash_gpu(B->hash, B->fp, gw, tel.empty() ? "{}" : tel);
  qpu::g_out = B->opt.sweep ? sweep_report(*B, cpu, gw.data(), gpu_ms) : report(*B, cpu, gw.data(), tel.empty() ? "{}" : tel, amps.empty() ? nullptr : amps.data(), amps.size());
  return qpu::g_out.c_str();
}
}
