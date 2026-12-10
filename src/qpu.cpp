// A state-vector QPU simulator for circuits built on 2^k = exp(k ln 2), with gate fusion, a CPU (f64, actor kernels) backend
// and a WebGPU (WGSL, f32) backend whose plan, kernel source and checks all come from here; the page's JavaScript only
// moves buffers (qpu.js).
//
// Exact and float stay apart. A circuit's classical parameters are exact: every angle is π·(p/q)·exp(k·ln 2)·10^d with
// integers p, q, k, d (or 2·acos(exp(−(p/q)·ln 2)) for a block-encoded scaling), the circuit keeps them with its spec and,
// for capsule circuits, the capsules' ids and rule bounds. Simulation derives floats from them (reduced into (−π, π] in
// exact rational arithmetic where it fits) and never writes back: a run checks that the exact parameters it started from
// are unchanged.
//
// Circuits:
//   pow2_phase(n, α)   H on every qubit, then a phase π·α·exp(−j·ln 2) on qubit j (P, or Rz up to a global phase), then
//                      the inverse QFT, whose controlled phases are −π·exp(−(j−m)·ln 2). The result is |α⟩ for an integer
//                      α, else the Fejér/Dirichlet kernel (1/N)·Σ_z e^{2πi(α−y)z/N} with N = exp(n·ln 2): the analytic check.
//   pow2_scale(n, α)   H on n data qubits and Ry(2·acos(exp(−α·ln 2))) on an ancilla: block-encodes 2^−α, so with the
//                      ancilla at 0 every amplitude is exp(−(n/2 + α)·ln 2), and P(ancilla = 0) = exp(−2α·ln 2).
//   capsules(n)        per capsule: H on every qubit, a multi-controlled phase π·c for each multivector term (blade mask
//                      folded onto n qubits; the scalar is a global phase), H again; checked against a fast
//                      Walsh–Hadamard transform. A batch is every capsule of the store (or of the demo) in one dispatch.
//
// Fusion (compile step): gates are lowered to single-qubit unitaries and diagonal phase terms (mask, angle); consecutive
// single-qubit gates on a wire multiply into one 2×2; diagonal terms (P, Rz, Z, S, T, CP, CZ, MCP, the exp(k ln 2) phases)
// commute, so they gather into one phase pass, flushed only when a non-diagonal gate meets a wire they touch; runs of
// steps on the low T wires then become one TILE step that works in workgroup shared memory (var<workgroup>) on the GPU
// and in a cache-sized block on the CPU. Counts: raw_gates, fused_steps (passes over the state), fusion_ratio.
//
// Backends: the unfused reference (f64, gate by gate, one thread) checks everything; the fused CPU executor (f64, actor
// parallel_for kernels over amplitude ranges and tiles: every amplitude written by one task, so results never depend on
// the number of workers); the encoded plan's f32 emulation, which executes the exact bytes and arithmetic the WGSL kernel
// does; and WebGPU itself. Tolerances: max_abs_err ≤ 1e-11 in f64, ≤ 1e-5 in f32.
#include <chrono>
#include <cmath>
#include <complex>
#include <cstring>
#include <string>
#include <vector>

namespace {
namespace qpu {

typedef std::complex<double> cd;
const double kPi = 3.14159265358979323846;
const double kLn2 = 0.693147180559945309417;
const double kTolF64 = 1e-11, kTolF32 = 1e-5;
const int kMaxQubits = 20;  // per circuit: 2^20 amplitudes (8 MB in f32, 16 MB in f64)

int popcount64(uint64_t x) { int n = 0; while (x) { x &= x - 1; n++; } return n; }
int ctz64(uint64_t x) { int n = 0; while (x && !(x & 1)) { x >>= 1; n++; } return n; }
int64_t gcd64(int64_t a, int64_t b) { a = a < 0 ? -a : a; b = b < 0 ? -b : b; while (b) { int64_t t = a % b; a = b; b = t; } return a ? a : 1; }
struct Rat { int64_t p = 0, q = 1; };
Rat rnorm(Rat r) { if (r.q < 0) { r.p = -r.p; r.q = -r.q; } const int64_t g = gcd64(r.p, r.q); r.p /= g; r.q /= g; return r; }
std::string rstr(const Rat& r) { return r.q == 1 ? std::to_string(r.p) : std::to_string(r.p) + "/" + std::to_string(r.q); }
// "p/q", an integer or a decimal, exactly.
bool rparse(const std::string& s, Rat& r) {
  const size_t sl = s.find('/');
  if (sl != std::string::npos) {
    char* e1; char* e2;
    const long long p = strtoll(s.c_str(), &e1, 10), q = strtoll(s.c_str() + sl + 1, &e2, 10);
    if (e1 != s.c_str() + sl || *e2 || q == 0) return false;
    r = rnorm({p, q});
    return true;
  }
  cap::Dec d;
  if (!cap::dec_parse(s, d) || d.e > 12 || d.e < -12) return false;
  int64_t q = 1;
  for (int i = d.e; i < 0; i++) q *= 10;
  int64_t p = d.m;
  for (int i = 0; i < d.e; i++) p *= 10;
  r = rnorm({p, q});
  return true;
}

// ---------------------------------------------------------------- exact angles
struct Angle {
  char kind = 'p';  // 'p': π·(p/q)·exp(k2·ln 2)·10^k10      'a': 2·acos(exp(−(p/q)·ln 2))
                    // 's': 2·asin(√((p/q)·exp(k2·ln 2)·w)), so Ry(θ)|0⟩ has P(1) = sin²(θ/2) = (p/q)·2^k2·w and
                    //      P(0) = 1 − that: a probability (a confidence, an edge strength) or a discount, exactly
                    // 'c': 2·acos(√((p/q)·exp(k2·ln 2)·w)), so P(0) = cos²(θ/2) is that value: a product of factors fused
                    //      into one rotation, however small (its matrix is √x and √(1 − x), never through 1 − x)
  int64_t p = 0, q = 1;
  int32_t k2 = 0, k10 = 0;
  double w = 1;  // kind 's': a measured weight (an edge strength, a confidence) as the reasoner holds it
  double mag() const { return std::min(1.0, std::max(0.0, (double)p / (double)q * std::exp(k2 * kLn2) * w)); }
  double sin2() const { return kind == 'c' ? 1 - mag() : mag(); }
  // The float, as written: products of exp(k·ln 2) and powers of ten.
  double value() const {
    if (kind == 'a') return 2 * std::acos(std::exp(-(double)p / (double)q * kLn2));
    if (kind == 's') return 2 * std::asin(std::sqrt(sin2()));
    if (kind == 'c') return 2 * std::acos(std::sqrt(mag()));
    return kPi * ((double)p / (double)q) * std::exp(k2 * kLn2) * std::pow(10.0, k10);
  }
  // Into (−kπ, kπ] (period 2kπ): exactly, in rational arithmetic (θ/π = P/Q reduced mod 2k), where P and Q fit 100 bits;
  // else by remainder. Phases (P, CP, MCP) have period 2π (k = 1); rotations (Rx, Ry, Rz: functions of θ/2) have 4π, so
  // reducing them mod 2π would flip their sign: they use k = 2.
  double reduced(int k = 1) const {
    if (kind != 'p') return std::remainder(value(), 2 * k * kPi);
    __int128 P = p, Q = q;
    const __int128 lim = (__int128)1 << 100;
    bool ok = true;
    for (int i = 0; i < std::abs(k2) && ok; i++) { if (k2 > 0) P *= 2; else Q *= 2; ok = P < lim && P > -lim && Q < lim; }
    for (int i = 0; i < std::abs(k10) && ok; i++) { if (k10 > 0) P *= 10; else Q *= 10; ok = P < lim && P > -lim && Q < lim; }
    if (!ok) return std::remainder(value(), 2 * k * kPi);
    __int128 r = P % (2 * k * Q);
    if (r < 0) r += 2 * k * Q;
    if (r > k * Q) r -= 2 * k * Q;
    return kPi * ((double)r / (double)Q);
  }
  std::string exact() const {
    if (kind == 'a') return "2*acos(exp(-(" + rstr({p, q}) + ")*ln2))";
    if (kind == 's' || kind == 'c') {
      char b[40];
      snprintf(b, sizeof b, "%.17g", w);
      return std::string(kind == 's' ? "2*asin" : "2*acos") + "(sqrt(" + rstr({p, q}) + (k2 ? "*exp(" + std::to_string(k2) + "*ln2)" : std::string()) + (w != 1 ? std::string("*") + b : std::string()) + "))";
    }
    std::string o = "pi*" + rstr({p, q});
    if (k2) o += "*exp(" + std::to_string(k2) + "*ln2)";
    if (k10) o += "*1e" + std::to_string(k10);
    return o;
  }
};
Angle pi_pow2(Rat r, int k2) { Angle a; a.p = r.p; a.q = r.q; a.k2 = k2; return a; }

// ---------------------------------------------------------------- circuits
enum GK { H, X, Y, Z, S, T, RX, RY, RZ, P, CP, CZ, CX, SWAP, MCP, GPH };
const char* kGateNames[] = {"h", "x", "y", "z", "s", "t", "rx", "ry", "rz", "p", "cp", "cz", "cx", "swap", "mcp", "gphase"};
struct Gate { GK k; int q = 0, r = -1; uint64_t mask = 0; Angle a; };
struct Circuit {
  std::string name;
  int n = 0;
  std::vector<Gate> g;
  std::string params;  // the exact classical parameters (JSON), never written by a run
};
std::string exact_json(const Circuit& c) {  // what must survive a run unchanged
  std::string o = "{\"circuit\":" + jquote(c.name) + ",\"qubits\":" + std::to_string(c.n) + ",\"params\":" + c.params + ",\"angles\":[";
  bool first = true;
  for (auto& g : c.g) {
    if (g.k != RX && g.k != RY && g.k != RZ && g.k != P && g.k != CP && g.k != MCP && g.k != GPH) continue;
    o += std::string(first ? "" : ",") + jquote(g.a.exact());
    first = false;
  }
  return o + "]}";
}
Gate G1(GK k, int q) { Gate g; g.k = k; g.q = q; return g; }
Gate GA(GK k, int q, Angle a) { Gate g; g.k = k; g.q = q; g.a = a; return g; }

Circuit pow2_phase(int n, Rat alpha, bool rz) {
  Circuit c;
  c.name = rz ? "pow2_phase_rz" : "pow2_phase";
  c.n = n;
  for (int j = 0; j < n; j++) c.g.push_back(G1(H, j));
  for (int j = 0; j < n; j++) c.g.push_back(GA(rz ? RZ : P, j, pi_pow2(alpha, -j)));  // π·α·exp(−j ln 2)
  // Inverse QFT, qubit 0 first: the controlled phases −π·exp(−(j−m) ln 2) remove the lower bits, then H reads bit j.
  for (int j = 0; j < n; j++) {
    for (int m = 0; m < j; m++) { Gate g = GA(CP, j, pi_pow2({-1, 1}, -(j - m))); g.r = m; c.g.push_back(g); }
    c.g.push_back(G1(H, j));
  }
  c.params = "{\"n\":" + std::to_string(n) + ",\"alpha\":\"" + rstr(alpha) + "\",\"N\":\"exp(" + std::to_string(n) + "*ln2)\",\"phase_j\":\"pi*alpha*exp(-j*ln2)\"," +
             "\"iqft\":\"-pi*exp(-(j-m)*ln2)\",\"gate\":\"" + (rz ? "rz" : "p") + "\"}";
  return c;
}
Circuit pow2_scale(int n, Rat alpha) {
  Circuit c;
  c.name = "pow2_scale";
  c.n = n + 1;  // qubit n is the ancilla
  for (int j = 0; j < n; j++) c.g.push_back(G1(H, j));
  Angle a;
  a.kind = 'a'; a.p = alpha.p; a.q = alpha.q;
  c.g.push_back(GA(RY, n, a));
  c.params = "{\"n\":" + std::to_string(n) + ",\"ancilla\":" + std::to_string(n) + ",\"alpha\":\"" + rstr(alpha) + "\",\"scale\":\"exp(-alpha*ln2)\",\"ry\":\"2*acos(exp(-alpha*ln2))\"}";
  return c;
}
// A capsule's multivector as a circuit on n qubits: basis vector b is qubit b mod n.
Circuit capsule_circuit(int n, const cap::Capsule& cp) {
  Circuit c;
  c.name = "capsule";
  c.n = n;
  for (int j = 0; j < n; j++) c.g.push_back(G1(H, j));
  for (auto& t : cp.mv.terms) {
    uint64_t m = 0;
    for (int b = 0; b < 64; b++) if (t.mask >> b & 1) m |= 1ULL << (b % n);
    Gate g;
    g.k = t.mask ? MCP : GPH;
    g.mask = m;
    g.a.p = t.c.m; g.a.k10 = t.c.e;  // π·c, c exact
    c.g.push_back(g);
  }
  for (int j = 0; j < n; j++) c.g.push_back(G1(H, j));
  std::string bounds = "[";
  int nb = 0;
  for (auto& p : cp.prov)
    for (auto& b : p.bounds)
      bounds += std::string(nb++ ? "," : "") + "{\"about\":\"" + b.about + "\",\"comparator\":\"" + b.cmp + "\",\"value\":" + (b.value.empty() ? "null" : b.value) + ",\"unit\":\"" + b.unit + "\"}";
  c.params = "{\"capsule_id\":\"" + cp.id + "\",\"base_commit_sha\":" + jquote(cp.commit) + ",\"record_id\":\"" + cp.record_id + "\",\"terms\":" + std::to_string(cp.mv.terms.size()) +
             ",\"angle\":\"pi*coefficient\",\"bounds\":" + bounds + "]}";
  return c;
}

// ---------------------------------------------------------------- reference executor (f64, gate by gate)
typedef std::vector<cd> State;
struct M2 { cd a, b, c, d; };  // [[a b] [c d]]
M2 mul(const M2& x, const M2& y) { return {x.a * y.a + x.b * y.c, x.a * y.b + x.b * y.d, x.c * y.a + x.d * y.c, x.c * y.b + x.d * y.d}; }
M2 matrix(const Gate& g) {
  const double r = 1 / std::sqrt(2.0), th = g.a.reduced(g.k == RX || g.k == RY || g.k == RZ ? 2 : 1);
  const cd I(0, 1);
  switch (g.k) {
    case H: return {r, r, r, -r};
    case X: return {0, 1, 1, 0};
    case Y: return {0, -I, I, 0};
    case Z: return {1, 0, 0, -1};
    case S: return {1, 0, 0, I};
    case T: return {1, 0, 0, std::polar(1.0, kPi / 4)};
    case RX: return {std::cos(th / 2), -I * std::sin(th / 2), -I * std::sin(th / 2), std::cos(th / 2)};
    case RY: {
      if (g.a.kind == 'c') { const double c = std::sqrt(g.a.mag()), s = std::sqrt(1 - g.a.mag()); return {c, -s, s, c}; }
      const double v = g.a.kind != 'p' ? g.a.value() : th;
      return {std::cos(v / 2), -std::sin(v / 2), std::sin(v / 2), std::cos(v / 2)};
    }
    case RZ: return {std::polar(1.0, -th / 2), 0, 0, std::polar(1.0, th / 2)};
    case P: return {1, 0, 0, std::polar(1.0, th)};
    default: return {1, 0, 0, 1};
  }
}
void apply_ref(State& s, const Gate& g) {
  const size_t N = s.size();
  switch (g.k) {
    case CP: case CZ: {
      const size_t m = (1ULL << g.q) | (1ULL << g.r);
      const cd ph = g.k == CZ ? cd(-1, 0) : std::polar(1.0, g.a.reduced());
      for (size_t x = 0; x < N; x++) if ((x & m) == m) s[x] *= ph;
      return;
    }
    case MCP: {
      const cd ph = std::polar(1.0, g.a.reduced());
      for (size_t x = 0; x < N; x++) if ((x & g.mask) == g.mask) s[x] *= ph;
      return;
    }
    case GPH: { const cd ph = std::polar(1.0, g.a.reduced()); for (auto& v : s) v *= ph; return; }
    case CX: { const size_t c = 1ULL << g.r, t = 1ULL << g.q; for (size_t x = 0; x < N; x++) if ((x & c) && !(x & t)) std::swap(s[x], s[x | t]); return; }
    case SWAP: { const size_t a = 1ULL << g.q, b = 1ULL << g.r; for (size_t x = 0; x < N; x++) if ((x & a) && !(x & b)) std::swap(s[x], s[(x ^ a) | b]); return; }
    default: {
      const M2 m = matrix(g);
      const size_t t = 1ULL << g.q;
      for (size_t x = 0; x < N; x++)
        if (!(x & t)) { const cd a = s[x], b = s[x | t]; s[x] = m.a * a + m.b * b; s[x | t] = m.c * a + m.d * b; }
    }
  }
}
State run_ref(const Circuit& c, size_t start = 0) {  // from basis state |start⟩
  State s((size_t)1 << c.n);
  s[start] = 1;
  for (auto& g : c.g) apply_ref(s, g);
  return s;
}

// ---------------------------------------------------------------- lowering and fusion
struct DTerm { uint64_t mask = 0; double ang = 0; };
struct Step {
  int kind = 0;  // 1 U1 (wire q, matrix m), 2 DIAG (terms, global phase g), 3 TILE (sub steps on wires < T)
  int q = 0;
  M2 m{1, 0, 0, 1};
  std::vector<DTerm> terms;
  double g = 0;
  std::vector<Step> sub;
};
struct Plan {
  int n = 0, tile_bits = 0;
  uint32_t start = 0;  // the basis state the run starts from (the INIT step's)
  bool fused = true;
  size_t raw_gates = 0, lowered = 0, u1 = 0, diag = 0, tiles = 0, tiled = 0;
  std::vector<Step> steps;
};
struct Op { bool u1; int q; M2 m; uint64_t mask; double ang; };  // a lowered gate: a 2×2 on q, or a phase term (mask 0: global)
void lower(const Gate& g, std::vector<Op>& out) {
  auto U = [&](int q, const M2& m) { out.push_back({true, q, m, 0, 0}); };
  auto D = [&](uint64_t mask, double ang) { out.push_back({false, 0, {}, mask, ang}); };
  const double r = 1 / std::sqrt(2.0);
  const M2 h{r, r, r, -r};
  switch (g.k) {
    case Z: D(1ULL << g.q, kPi); return;
    case S: D(1ULL << g.q, kPi / 2); return;
    case T: D(1ULL << g.q, kPi / 4); return;
    case P: D(1ULL << g.q, g.a.reduced()); return;
    case RZ: { const double th = g.a.reduced(2); D(1ULL << g.q, th); D(0, -th / 2); return; }  // Rz = e^{−iθ/2}·P(θ), θ mod 4π
    case CP: D((1ULL << g.q) | (1ULL << g.r), g.a.reduced()); return;
    case CZ: D((1ULL << g.q) | (1ULL << g.r), kPi); return;
    case MCP: D(g.mask, g.a.reduced()); return;
    case GPH: D(0, g.a.reduced()); return;
    case CX: U(g.q, h); D((1ULL << g.q) | (1ULL << g.r), kPi); U(g.q, h); return;  // H·CZ·H
    case SWAP: { Gate a; a.k = CX; a.q = g.r; a.r = g.q; Gate b = a; b.q = g.q; b.r = g.r; lower(a, out); lower(b, out); lower(a, out); return; }
    default: U(g.q, matrix(g));
  }
}
bool near(cd a, cd b, double eps = 1e-14) { return std::abs(a - b) <= eps; }
double wrap(double x) { return std::remainder(x, 2 * kPi); }
Plan compile(const Circuit& c, bool fuse, int tile_bits = 8) {
  Plan p;
  p.n = c.n;
  p.fused = fuse;
  p.tile_bits = std::min(tile_bits, c.n);
  p.raw_gates = c.g.size();
  std::vector<Op> ops;
  for (auto& g : c.g) lower(g, ops);
  p.lowered = ops.size();
  double G = 0;  // global phase: commutes with everything, applied once at the end
  if (!fuse) {
    for (auto& o : ops) {
      Step s;
      if (o.u1) { s.kind = 1; s.q = o.q; s.m = o.m; }
      else if (!o.mask) { G += o.ang; continue; }
      else { s.kind = 2; s.terms.push_back({o.mask, o.ang}); }
      p.steps.push_back(s);
    }
  } else {
    // Pending work, in order: one 2×2 per wire (pend1), then the diagonal block (pendD); see the header comment.
    std::vector<M2> pend1(c.n);
    std::vector<bool> has1(c.n, false);
    std::map<uint64_t, double> pendD;
    uint64_t touched = 0;  // wires pendD touches
    auto emit_u1 = [&](int q) {
      if (!has1[q]) return;
      has1[q] = false;
      const M2& m = pend1[q];
      if (near(m.b, 0) && near(m.c, 0) && std::abs(std::abs(m.a) - 1) < 1e-14 && std::abs(std::abs(m.d) - 1) < 1e-14) {
        // Diagonal: a phase term (and a global phase) instead of a pass.
        G += std::arg(m.a);
        const double t = wrap(std::arg(m.d) - std::arg(m.a));
        if (std::abs(t) > 1e-15) { pendD[1ULL << q] += t; touched |= 1ULL << q; }
        return;
      }
      Step s; s.kind = 1; s.q = q; s.m = m;
      p.steps.push_back(s);
    };
    auto flush_diag = [&]() {
      for (int q = 0; q < c.n; q++) if (touched >> q & 1) emit_u1(q);  // these come before the block
      Step s; s.kind = 2;
      for (auto& kv : pendD) { const double a = wrap(kv.second); if (std::abs(a) > 1e-15) s.terms.push_back({kv.first, a}); }
      if (!s.terms.empty()) p.steps.push_back(s);
      pendD.clear();
      touched = 0;
    };
    for (auto& o : ops) {
      if (o.u1) {
        if (touched >> o.q & 1) flush_diag();  // the block does not commute with a 2×2 on a wire it touches
        pend1[o.q] = has1[o.q] ? mul(o.m, pend1[o.q]) : o.m;
        has1[o.q] = true;
      } else if (!o.mask) G += o.ang;
      else if (popcount64(o.mask) == 1 && has1[ctz64(o.mask)] && !(touched & o.mask)) {
        const int q = ctz64(o.mask);  // a one-wire phase right after that wire's 2×2: multiply it in
        pend1[q] = mul(M2{1, 0, 0, std::polar(1.0, o.ang)}, pend1[q]);
      } else { pendD[o.mask] += o.ang; touched |= o.mask; }
    }
    for (int q = 0; q < c.n; q++) emit_u1(q);
    flush_diag();
    for (int q = 0; q < c.n; q++) emit_u1(q);  // (emit_u1 of a diagonal 2×2 may have added to the block)
    flush_diag();
  }
  // The global phase rides on the last step.
  G = wrap(G);
  if (std::abs(G) > 1e-15) {
    if (!p.steps.empty() && p.steps.back().kind == 2) p.steps.back().g = wrap(p.steps.back().g + G);
    else if (!p.steps.empty()) { Step& s = p.steps.back(); const cd e = std::polar(1.0, G); s.m = {s.m.a * e, s.m.b * e, s.m.c * e, s.m.d * e}; }
    else { Step s; s.kind = 2; s.g = G; p.steps.push_back(s); }
  }
  if (fuse) {  // tiles: runs of two or more steps that stay on the low tile_bits wires
    std::vector<Step> out;
    const int Tb = p.tile_bits;
    for (size_t i = 0; i < p.steps.size();) {
      size_t j = i;
      while (j < p.steps.size() && (p.steps[j].kind == 2 || p.steps[j].q < Tb)) j++;
      if (j - i >= 2) {
        Step t; t.kind = 3;
        t.sub.assign(p.steps.begin() + i, p.steps.begin() + j);
        out.push_back(t);
        p.tiles++; p.tiled += j - i;
        i = j;
      } else if (j > i) { out.push_back(p.steps[i]); i++; }
      else { out.push_back(p.steps[i]); i++; }
    }
    p.steps.swap(out);
  }
  for (auto& s : p.steps) { if (s.kind == 1) p.u1++; else if (s.kind == 2) p.diag++; }
  return p;
}

// ---------------------------------------------------------------- fused CPU executor (f64, parallel)
size_t insert0(size_t p, int q) { const size_t lo = p & ((1ULL << q) - 1); return ((p ^ lo) << 1) | lo; }
cd phase_of(size_t x, const std::vector<DTerm>& terms, double g) {
  double ph = g;
  for (auto& t : terms) if ((x & t.mask) == t.mask) ph += t.ang;
  return std::polar(1.0, ph);
}
void u1_range(cd* s, int q, const M2& m, size_t b, size_t e) {
  const size_t t = 1ULL << q;
  for (size_t p = b; p < e; p++) { const size_t i = insert0(p, q); const cd a = s[i], c = s[i | t]; s[i] = m.a * a + m.b * c; s[i | t] = m.c * a + m.d * c; }
}
void run_steps(State& s, const Plan& p, bool parallel) {
  const size_t N = s.size();
  cd* d = s.data();
  auto pf = [&](size_t n, size_t grain, const std::function<void(size_t, size_t)>& f) { if (parallel) actor::parallel_for(n, grain, f); else f(0, n); };
  for (auto& st : p.steps) {
    if (st.kind == 1) pf(N / 2, 4096, [&](size_t b, size_t e) { u1_range(d, st.q, st.m, b, e); });
    else if (st.kind == 2) pf(N, 4096, [&](size_t b, size_t e) { for (size_t x = b; x < e; x++) d[x] *= phase_of(x, st.terms, st.g); });
    else {
      const size_t ts = (size_t)1 << p.tile_bits;
      pf(N / ts, 1, [&](size_t b, size_t e) {
        for (size_t tile = b; tile < e; tile++) {
          cd* blk = d + tile * ts;
          for (auto& sub : st.sub) {
            if (sub.kind == 1) u1_range(blk, sub.q, sub.m, 0, ts / 2);
            else for (size_t k = 0; k < ts; k++) blk[k] *= phase_of(tile * ts + k, sub.terms, sub.g);
          }
        }
      });
    }
  }
}
State run_fused(const Plan& p, bool parallel = true) {
  State s((size_t)1 << p.n);
  s[p.start] = 1;
  run_steps(s, p, parallel);
  return s;
}

// ---------------------------------------------------------------- the encoded plan (what the GPU runs) and its f32 emulation
// Little-endian 32-bit words. Header (16 words): magic "QPLN", version, n, batch, steps per item S (step 0 is INIT), ops,
// terms, matrices, tile bits, workgroup size, then the byte offsets of steps, ops, terms, matrices and params, and the total
// size. params: the kernel's uniform block, one 256-byte slot per step index ({step, n, S, batch}, then zeros: a dynamic
// uniform offset selects the slot), so the page only uploads sections and issues one dispatch per step.
// steps: batch·S records {kind, a, b, c}: 0 NOP, 1 U1 {wire, matrix}, 2 DIAG {first term, count, f32 global phase},
//        3 TILE {first op, count}, 4 INIT {start: the basis state the item starts in, 0 unless set}. ops: TILE sub-steps (U1 or DIAG records). terms: {mask, f32 angle}.
// matrices: 8 f32 each (a, b, c, d as re, im). Angles are reduced into (−π, π] in f64 before they become f32.
const uint32_t kPlanMagic = 0x4E4C5051u;  // "QPLN"
const int kWG = 128, kTile = 8;
uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
float bitsf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
std::string encode(const std::vector<Plan>& items) {
  std::vector<uint32_t> steps, ops, terms, mats;
  size_t S = 1;
  for (auto& p : items) S = std::max(S, p.steps.size() + 1);
  auto rec = [&](std::vector<uint32_t>& to, const Step& s) {
    if (s.kind == 1) {
      to.insert(to.end(), {1u, (uint32_t)s.q, (uint32_t)(mats.size() / 8), 0u});
      for (cd v : {s.m.a, s.m.b, s.m.c, s.m.d}) { mats.push_back(fbits((float)v.real())); mats.push_back(fbits((float)v.imag())); }
    } else {
      to.insert(to.end(), {2u, (uint32_t)(terms.size() / 2), (uint32_t)s.terms.size(), fbits((float)wrap(s.g))});
      for (auto& t : s.terms) { terms.push_back((uint32_t)t.mask); terms.push_back(fbits((float)wrap(t.ang))); }
    }
  };
  for (auto& p : items) {
    steps.insert(steps.end(), {4u, p.start, 0u, 0u});
    for (auto& s : p.steps) {
      if (s.kind == 3) {
        steps.insert(steps.end(), {3u, (uint32_t)(ops.size() / 4), (uint32_t)s.sub.size(), 0u});
        for (auto& sub : s.sub) rec(ops, sub);
      } else rec(steps, s);
    }
    for (size_t k = p.steps.size() + 1; k < S; k++) steps.insert(steps.end(), {0u, 0u, 0u, 0u});
  }
  // WebGPU bindings may not be empty.
  if (ops.empty()) ops = {0u, 0u, 0u, 0u};
  if (terms.empty()) terms = {0u, 0u};
  if (mats.empty()) mats.assign(8, 0u);
  std::vector<uint32_t> w(16, 0);
  w[0] = kPlanMagic; w[1] = 1; w[2] = (uint32_t)(items.empty() ? 0 : items[0].n); w[3] = (uint32_t)items.size(); w[4] = (uint32_t)S;
  w[5] = (uint32_t)(ops.size() / 4); w[6] = (uint32_t)(terms.size() / 2); w[7] = (uint32_t)(mats.size() / 8);
  w[8] = (uint32_t)(items.empty() ? 0 : items[0].tile_bits); w[9] = kWG;
  std::vector<uint32_t> params(S * 64, 0u);
  for (size_t st = 0; st < S; st++) { params[st * 64] = (uint32_t)st; params[st * 64 + 1] = w[2]; params[st * 64 + 2] = (uint32_t)S; params[st * 64 + 3] = w[3]; }
  w[10] = 64; w[11] = w[10] + (uint32_t)steps.size() * 4; w[12] = w[11] + (uint32_t)ops.size() * 4; w[13] = w[12] + (uint32_t)terms.size() * 4;
  w[14] = w[13] + (uint32_t)mats.size() * 4; w[15] = w[14] + (uint32_t)params.size() * 4;
  for (auto* v : {&steps, &ops, &terms, &mats, &params}) w.insert(w.end(), v->begin(), v->end());
  return std::string((const char*)w.data(), w.size() * 4);
}
// cos and sin in f32 as the kernel computes them (WGSL's built-ins only promise 2^-11 absolute error): Cody–Waite reduction
// by π/2 in three parts, then minimax polynomials on [−π/4, π/4] (Cephes' sinf/cosf), about 1e-7.
void sincos32(float x, float& c, float& s) {
  const float k = std::nearbyint(x * 0.636619772367581f);
  const float r = ((x - k * 1.5703125f) - k * 4.837512969970703125e-4f) - k * 7.54978995489188216e-8f;
  const float z = r * r;
  const float sp = r + r * z * (-1.6666654611e-1f + z * (8.3321608736e-3f + z * -1.9515295891e-4f));
  const float cp = 1.0f - 0.5f * z + z * z * (4.166664568298827e-2f + z * (-1.388731625493765e-3f + z * 2.443315711809948e-5f));
  switch ((int)k & 3) {
    case 0: c = cp; s = sp; break;
    case 1: c = -sp; s = cp; break;
    case 2: c = -cp; s = -sp; break;
    default: c = sp; s = -cp;
  }
}
// Executes the bytes as the WGSL kernel does: f32 state and arithmetic, phases summed with the same wrapping.
bool emulate(const std::string& plan, std::vector<float>& amp) {
  if (plan.size() < 64) return false;
  std::vector<uint32_t> w(plan.size() / 4);
  memcpy(w.data(), plan.data(), w.size() * 4);
  if (w[0] != kPlanMagic || w[1] != 1) return false;
  const uint32_t n = w[2], B = w[3], S = w[4], Tb = w[8];
  const uint32_t* steps = &w[w[10] / 4];
  const uint32_t* ops = &w[w[11] / 4];
  const uint32_t* terms = &w[w[12] / 4];
  const uint32_t* mats = &w[w[13] / 4];
  const size_t N = (size_t)1 << n, ts = std::min<size_t>((size_t)1 << kTile, N);
  (void)Tb;
  amp.assign(B * N * 2, 0.f);
  const float PI = 3.14159265358979f, TAU = 6.28318530717959f;
  auto rot = [&](uint32_t x, uint32_t first, uint32_t count, float g, float& c, float& s) {
    float ph = g;
    for (uint32_t t = 0; t < count; t++) {
      const uint32_t m = terms[2 * (first + t)];
      if ((x & m) == m) { ph = ph + bitsf(terms[2 * (first + t) + 1]); if (ph > PI) ph = ph - TAU; else if (ph < -PI) ph = ph + TAU; }
    }
    sincos32(ph, c, s);
  };
  auto cmul = [](float ar, float ai, float br, float bi, float& r, float& i) { r = ar * br - ai * bi; i = ar * bi + ai * br; };
  auto apply_u1 = [&](float* a, uint32_t q, uint32_t mi, size_t pb, size_t pe) {  // pairs [pb, pe) of wire q
    const float* m = (const float*)&mats[8 * mi];
    for (size_t p = pb; p < pe; p++) {
      const size_t i0 = insert0(p, (int)q), i1 = i0 + ((size_t)1 << q);
      const float x0r = a[2 * i0], x0i = a[2 * i0 + 1], x1r = a[2 * i1], x1i = a[2 * i1 + 1];
      float r1, i1v, r2, i2v;
      cmul(m[0], m[1], x0r, x0i, r1, i1v); cmul(m[2], m[3], x1r, x1i, r2, i2v);
      a[2 * i0] = r1 + r2; a[2 * i0 + 1] = i1v + i2v;
      cmul(m[4], m[5], x0r, x0i, r1, i1v); cmul(m[6], m[7], x1r, x1i, r2, i2v);
      a[2 * i1] = r1 + r2; a[2 * i1 + 1] = i1v + i2v;
    }
  };
  auto apply_diag = [&](float* a, size_t x0, size_t count, const uint32_t* r) {
    for (size_t k = 0; k < count; k++) {
      float c, s, nr, ni;
      rot((uint32_t)(x0 + k), r[1], r[2], bitsf(r[3]), c, s);
      cmul(c, s, a[2 * k], a[2 * k + 1], nr, ni);
      a[2 * k] = nr; a[2 * k + 1] = ni;
    }
  };
  // As the GPU runs it: batch items are independent, and within one, each pass splits over amplitude pairs, amplitudes
  // or tiles (a workgroup's 256 amplitudes). Every float is computed by one task in the same order, so the result does not
  // depend on how the actor kernels split the work.
  actor::parallel_for(B, 1, [&](size_t ib, size_t ie) {
    for (size_t item = ib; item < ie; item++) {
      float* a = &amp[item * N * 2];
      for (uint32_t st = 0; st < S; st++) {
        const uint32_t* r = &steps[4 * (item * S + st)];
        switch (r[0]) {
          case 4: a[2 * (size_t)r[1]] = 1; break;  // INIT: basis state r[1] (0 in plans without a start)
          case 1: actor::parallel_for(N / 2, 4096, [&](size_t b, size_t e) { apply_u1(a, r[1], r[2], b, e); }); break;
          case 2: actor::parallel_for(N, 4096, [&](size_t b, size_t e) { apply_diag(a + 2 * b, b, e - b, r); }); break;
          case 3:
            actor::parallel_for(N / ts, 4, [&](size_t b, size_t e) {
              for (size_t t0 = b * ts; t0 < e * ts; t0 += ts)
                for (uint32_t o = 0; o < r[2]; o++) {
                  const uint32_t* op = &ops[4 * (r[1] + o)];
                  if (op[0] == 1) apply_u1(a + 2 * t0, op[1], op[2], 0, ts / 2);
                  else apply_diag(a + 2 * t0, t0, ts, op);
                }
            });
            break;
        }
      }
    }
  });
  return true;
}

// The kernel: one dispatch per step index, workgroup_id.y = the batch item, 128 threads over 256 amplitudes; a TILE step
// loads its 256 amplitudes (the low 8 qubits) into workgroup memory and runs its sub-steps there between barriers.
std::string wgsl() {
  return R"WGSL(// Generated by src/qpu.cpp: the QPU simulator's WebGPU kernel (one dispatch per plan step).
struct Step { kind: u32, a: u32, b: u32, c: u32 }
struct Params { s: u32, n: u32, S: u32, B: u32 }
@group(0) @binding(0) var<storage, read_write> amp: array<vec2<f32>>;
@group(0) @binding(1) var<storage, read> steps: array<Step>;
@group(0) @binding(2) var<storage, read> ops: array<Step>;
@group(0) @binding(3) var<storage, read> terms: array<vec2<u32>>;
@group(0) @binding(4) var<storage, read> mats: array<vec4<f32>>;
@group(0) @binding(5) var<uniform> P: Params;
const TS: u32 = 256u;
const WG: u32 = 128u;
const PI: f32 = 3.14159265358979;
const TAU: f32 = 6.28318530717959;
var<workgroup> tile: array<vec2<f32>, 256>;
var<workgroup> cur: Step;

fn cmul(a: vec2<f32>, b: vec2<f32>) -> vec2<f32> { return vec2<f32>(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x); }
fn insert0(p: u32, q: u32) -> u32 { let lo = p & ((1u << q) - 1u); return ((p ^ lo) << 1u) | lo; }
// (cos x, sin x) to about 1e-7 (the built-ins only promise 2^-11): Cody-Waite reduction by pi/2, minimax polynomials.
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
    let tm = terms[first + t];
    if ((x & tm.x) == tm.x) {
      ph = ph + bitcast<f32>(tm.y);
      if (ph > PI) { ph = ph - TAU; } else if (ph < -PI) { ph = ph + TAU; }
    }
  }
  return sincos(ph);
}

@compute @workgroup_size(128)
fn main(@builtin(workgroup_id) wg: vec3<u32>, @builtin(local_invocation_index) li: u32) {
  if (li == 0u) { cur = steps[wg.y * P.S + P.s]; }
  let st = workgroupUniformLoad(&cur);
  let N = 1u << P.n;
  let base = wg.y * N;
  let t0 = wg.x * TS;
  let tsize = min(TS, N);
  if (st.kind == 4u) {
    for (var k = li; k < tsize; k = k + WG) { amp[base + t0 + k] = select(vec2<f32>(0.0, 0.0), vec2<f32>(1.0, 0.0), t0 + k == st.a); }
    return;
  }
  if (st.kind == 1u) {
    let p = wg.x * WG + li;
    if (p < N / 2u) {
      let i0 = base + insert0(p, st.a);
      let i1 = i0 + (1u << st.a);
      let m0 = mats[2u * st.b];
      let m1 = mats[2u * st.b + 1u];
      let x0 = amp[i0];
      let x1 = amp[i1];
      amp[i0] = cmul(m0.xy, x0) + cmul(m0.zw, x1);
      amp[i1] = cmul(m1.xy, x0) + cmul(m1.zw, x1);
    }
    return;
  }
  if (st.kind == 2u) {
    for (var k = li; k < tsize; k = k + WG) { amp[base + t0 + k] = cmul(rot(t0 + k, st.a, st.b, bitcast<f32>(st.c)), amp[base + t0 + k]); }
    return;
  }
  if (st.kind == 3u) {
    for (var k = li; k < tsize; k = k + WG) { tile[k] = amp[base + t0 + k]; }
    workgroupBarrier();
    for (var o = 0u; o < st.b; o = o + 1u) {
      if (li == 0u) { cur = ops[st.a + o]; }
      let op = workgroupUniformLoad(&cur);
      if (op.kind == 1u) {
        if (li < tsize / 2u) {
          let i0 = insert0(li, op.a);
          let i1 = i0 + (1u << op.a);
          let m0 = mats[2u * op.b];
          let m1 = mats[2u * op.b + 1u];
          let x0 = tile[i0];
          let x1 = tile[i1];
          tile[i0] = cmul(m0.xy, x0) + cmul(m0.zw, x1);
          tile[i1] = cmul(m1.xy, x0) + cmul(m1.zw, x1);
        }
      } else {
        for (var k = li; k < tsize; k = k + WG) { tile[k] = cmul(rot(t0 + k, op.a, op.b, bitcast<f32>(op.c)), tile[k]); }
      }
      workgroupBarrier();
    }
    for (var k = li; k < tsize; k = k + WG) { amp[base + t0 + k] = tile[k]; }
  }
}
)WGSL";
}

// ---------------------------------------------------------------- analytic results
// pow2_phase: (1/N)·Σ_z e^{2πi(α−y)z/N}, N = exp(n·ln 2); exactly 1 where α − y is a multiple of N (decided in integers).
State analytic_phase(int n, Rat a, bool rz) {
  const double N = std::exp(n * kLn2);
  const size_t M = (size_t)1 << n;
  State s(M);
  const cd I(0, 1);
  for (size_t y = 0; y < M; y++) {
    const __int128 num = (__int128)a.p - (__int128)y * a.q;  // (α − y)·q
    const __int128 per = (__int128)a.q * (__int128)M;
    if (num % per == 0) { s[y] = 1; continue; }
    const double d = (double)a.p / (double)a.q - (double)y;
    s[y] = (1.0 - std::exp(2 * kPi * I * d)) / (N * (1.0 - std::exp(2 * kPi * I * d / N)));
  }
  if (rz) {  // Rz(θ) = e^{−iθ/2}·P(θ): the phases' half-sum, πα·(1 − exp(−n·ln 2)), comes out as a global phase
    const cd g = std::exp(-I * (kPi * (double)a.p / (double)a.q * (1 - std::exp(-n * kLn2))));
    for (auto& v : s) v *= g;
  }
  return s;
}
State analytic_scale(int n, Rat a) {
  const size_t M = (size_t)1 << n;
  State s(2 * M);
  const double al = (double)a.p / (double)a.q;
  const double on = std::exp(-(n / 2.0 + al) * kLn2);                             // ancilla 0: exp(−(n/2 + α)·ln 2)
  const double off = std::exp(-(n / 2.0) * kLn2) * std::sqrt(1 - std::exp(-2 * al * kLn2));  // ancilla 1
  for (size_t x = 0; x < M; x++) { s[x] = on; s[x + M] = off; }
  return s;
}
// capsules: H^n · diag(e^{iΦ(x)}) · H^n |0⟩ by a fast Walsh–Hadamard transform of e^{iΦ(x)}/√N.
State analytic_capsule(const Circuit& c) {
  const size_t N = (size_t)1 << c.n;
  State v(N);
  for (size_t x = 0; x < N; x++) {
    double ph = 0;
    for (auto& g : c.g) if (g.k == MCP ? (x & g.mask) == g.mask : g.k == GPH) ph += g.a.reduced();
    v[x] = std::polar(1.0 / std::sqrt((double)N), ph);
  }
  for (size_t h = 1; h < N; h <<= 1)
    for (size_t i = 0; i < N; i += h << 1)
      for (size_t j = i; j < i + h; j++) { const cd a = v[j], b = v[j + h]; v[j] = a + b; v[j + h] = a - b; }
  const double r = 1 / std::sqrt((double)N);
  for (auto& x : v) x *= r;
  return v;
}

double max_err(const State& a, const State& b) {
  double m = 0;
  for (size_t i = 0; i < a.size() && i < b.size(); i++) m = std::max(m, std::abs(a[i] - b[i]));
  return a.size() == b.size() ? m : INFINITY;
}
double max_err32(const float* f, const State& b) {
  double m = 0;
  for (size_t i = 0; i < b.size(); i++) m = std::max(m, std::abs(cd(f[2 * i], f[2 * i + 1]) - b[i]));
  return m;
}

// ---------------------------------------------------------------- specs and runs
// A spec (JSON): {"circuit": "pow2_phase" | "pow2_phase_rz" | "pow2_scale" | "capsules" | "program", "n": qubits, "alpha":
// "p/q" (or a decimal), "batch": items (pow2 circuits: α, α + 1, ...; capsules and program: the first that many, 0 = all),
// "fuse": true, "capsules": "store" (the set the store last packaged, else the demo's) or "demo", "items": the resident
// synaptic program's circuits to run ("source", "meaning", "lane", "kernel"; n folds a source's or meaning's blade onto
// that many wires), "timings": true (false leaves out the timings and error magnitudes, which differ between runs and
// builds, and keeps the counts, the peak and the pass flags)}.
struct Spec { std::string circuit = "pow2_phase", capsules = "store", items = "source"; int n = 8, batch = 1; Rat alpha{5, 1}; bool fuse = true, timings = true; };
bool parse_spec(const std::string& s, Spec& sp, std::string& why) {
  Parser p(s);
  J j = p.all();
  if (!p.ok || j.t != 'o') { why = "spec is not a JSON object"; return false; }
  if (j.at("circuit").t == 's') sp.circuit = j.at("circuit").s;
  if (j.at("n").t == 'd') sp.n = (int)j.at("n").d;
  if (j.at("batch").t == 'd') sp.batch = (int)j.at("batch").d;
  if (j.at("fuse").t == 'b') sp.fuse = j.at("fuse").d != 0;
  if (j.at("timings").t == 'b') sp.timings = j.at("timings").d != 0;  // false: no timings or error magnitudes, only what every build agrees on
  if (j.at("capsules").t == 's') sp.capsules = j.at("capsules").s;  // "store": the last set the store packaged (else the demo's); "demo"
  if (j.at("items").t == 's') sp.items = j.at("items").s;
  if (sp.circuit == "program" && sp.items != "source" && sp.items != "meaning" && sp.items != "lane" && sp.items != "kernel") { why = "items is source, meaning, lane or kernel"; return false; }
  if (j.at("alpha").t == 's' && !rparse(j.at("alpha").s, sp.alpha)) { why = "alpha is not p/q or a decimal"; return false; }
  if (j.at("alpha").t == 'd') sp.alpha = rnorm({(int64_t)j.at("alpha").d, 1});
  if (sp.circuit.rfind("reason.", 0) == 0) return true;  // its qubits and batch come from the kernel and the knowledge (qreason.cpp)
  if (sp.circuit != "pow2_phase" && sp.circuit != "pow2_phase_rz" && sp.circuit != "pow2_scale" && sp.circuit != "capsules" && sp.circuit != "program") { why = "unknown circuit"; return false; }
  const int qubits = sp.n + (sp.circuit == "pow2_scale" ? 1 : 0);
  if (sp.n < 1 || qubits > kMaxQubits) { why = "n must be 1 to " + std::to_string(kMaxQubits) + " qubits in all"; return false; }
  if (sp.batch < 0 || sp.batch > 4096) { why = "batch must be 0 to 4096"; return false; }
  if (sp.circuit != "capsules" && sp.circuit != "program" && sp.batch < 1) sp.batch = 1;
  return true;
}
struct Item { Circuit c; State analytic; uint32_t start = 0; };
Plan plan_of(const Item& it, bool fuse) { Plan p = compile(it.c, fuse); p.start = it.start; return p; }
// The reasoning kernels' circuits (src/qreason.cpp): "reason.<kernel>" (the kernel's whole truth table in one run),
// "reason.<kernel>.batch" (the live candidates' distinct patterns, one basis state each) and "reason.guard" (guardrail
// discounts as amplitude products, one item per statement). reason_checked decodes a GPU result and keeps its tables.
std::vector<Item> reason_items(const Spec& sp);
// The resident synaptic program's circuits of one kind (src/synaptic.cpp), each with its analytic state, every one on the
// widest one's wires (the rest idle at |0⟩).
std::vector<Item> program_items(const Spec& sp);
std::string reason_checked(const Spec& sp, const float* out, size_t nfloats, double ms, bool pass);
std::vector<Item> items(const Spec& sp) {
  std::vector<Item> v;
  if (sp.circuit.rfind("reason.", 0) == 0) return reason_items(sp);
  if (sp.circuit == "program") return program_items(sp);
  if (sp.circuit == "capsules") {
    std::vector<cap::Capsule> set;
    if (sp.capsules == "demo") for (auto& x : cap::demo_versions()) set.push_back(cap::build(x.commit, x.time, x.record));
    else set = cap::working_set();
    const size_t k = sp.batch ? std::min<size_t>(sp.batch, set.size()) : set.size();
    for (size_t i = 0; i < k; i++) { Item it; it.c = capsule_circuit(sp.n, set[i]); it.analytic = analytic_capsule(it.c); v.push_back(std::move(it)); }
    return v;
  }
  for (int b = 0; b < sp.batch; b++) {
    Rat a = rnorm({sp.alpha.p + (int64_t)b * sp.alpha.q, sp.alpha.q});
    Item it;
    if (sp.circuit == "pow2_scale") { it.c = pow2_scale(sp.n, a); it.analytic = analytic_scale(sp.n, a); }
    else { const bool rz = sp.circuit == "pow2_phase_rz"; it.c = pow2_phase(sp.n, a, rz); it.analytic = analytic_phase(sp.n, a, rz); }
    v.push_back(std::move(it));
  }
  return v;
}
double ms_since(std::chrono::steady_clock::time_point t0) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); }
std::string fnum(double x, int digits = 3) { char b[40]; snprintf(b, sizeof b, "%.*f", digits, x); return b; }
std::string enum_(double x) { if (!std::isfinite(x)) return "null"; char b[40]; snprintf(b, sizeof b, "%.3e", x); return b; }

// Everything about one spec on the CPU: the reference (unfused, f64), the fused f64 run and the f32 emulation of the GPU
// plan, their timings and errors (against each other and the analytic result), the fusion counts and the exact
// parameters, which must come out as they went in.
std::string run_json(const Spec& sp) {
  auto its = items(sp);
  if (its.empty()) return std::string("{\"error\":\"") + (sp.circuit == "program" ? "no circuits (no synaptic program is resident?)" : "no circuits (no capsules?)") + "\"}";
  std::vector<std::string> exact_before;
  for (auto& it : its) exact_before.push_back(exact_json(it.c));
  std::vector<Plan> fused, unfused;
  auto t0 = std::chrono::steady_clock::now();
  for (auto& it : its) fused.push_back(plan_of(it, true));
  const double compile_ms = ms_since(t0);
  for (auto& it : its) unfused.push_back(plan_of(it, false));
  double e_ref_an = 0, e_fused_ref = 0, e_fused_an = 0, e_unf_ref = 0, e_f32_ref = 0, e_f32_an = 0;
  std::vector<State> refs;
  t0 = std::chrono::steady_clock::now();
  refs = actor::parallel_map<State>(its.size(), 1, [&](size_t i) { return run_ref(its[i].c, its[i].start); });  // each one gate by gate
  const double ref_ms = ms_since(t0);
  t0 = std::chrono::steady_clock::now();
  std::vector<State> outs;
  for (auto& p : fused) outs.push_back(run_fused(p));
  const double fused_ms = ms_since(t0);
  t0 = std::chrono::steady_clock::now();
  std::vector<State> outs_u;
  for (auto& p : unfused) outs_u.push_back(run_fused(p));
  const double unfused_ms = ms_since(t0);
  // The batch as one GPU plan, emulated in f32.
  const std::string enc = encode(fused);
  std::vector<float> f32;
  t0 = std::chrono::steady_clock::now();
  const bool emu_ok = emulate(enc, f32);
  const double f32_ms = ms_since(t0);
  const size_t N = (size_t)1 << its[0].c.n;
  for (size_t i = 0; i < its.size(); i++) {
    e_ref_an = std::max(e_ref_an, max_err(refs[i], its[i].analytic));
    e_fused_ref = std::max(e_fused_ref, max_err(outs[i], refs[i]));
    e_fused_an = std::max(e_fused_an, max_err(outs[i], its[i].analytic));
    e_unf_ref = std::max(e_unf_ref, max_err(outs_u[i], refs[i]));
    if (emu_ok) { e_f32_ref = std::max(e_f32_ref, max_err32(&f32[i * N * 2], refs[i])); e_f32_an = std::max(e_f32_an, max_err32(&f32[i * N * 2], its[i].analytic)); }
  }
  bool intact = true;
  for (size_t i = 0; i < its.size(); i++) intact = intact && exact_json(its[i].c) == exact_before[i];
  size_t raw = 0, steps = 0, ust = 0, low = 0, u1 = 0, dg = 0, tl = 0, tld = 0;
  for (size_t i = 0; i < its.size(); i++) { raw += fused[i].raw_gates; steps += fused[i].steps.size(); ust += unfused[i].steps.size(); low += fused[i].lowered; u1 += fused[i].u1; dg += fused[i].diag; tl += fused[i].tiles; tld += fused[i].tiled; }
  const bool pass64 = e_ref_an <= kTolF64 && e_fused_ref <= kTolF64 && e_fused_an <= kTolF64 && e_unf_ref <= kTolF64;
  const bool pass32 = emu_ok && e_f32_ref <= kTolF32 && e_f32_an <= kTolF32;
  // For an integer α the answer is one basis state: report where it is (checked against α mod N).
  std::string peak;
  if (sp.circuit.rfind("pow2_phase", 0) == 0) {
    size_t arg = 0;
    for (size_t y = 0; y < N; y++) if (std::abs(outs[0][y]) > std::abs(outs[0][arg])) arg = y;
    peak = ",\"peak\":" + std::to_string(arg) + ",\"peak_probability\":" + fnum(std::norm(outs[0][arg]), 6);
  } else if (sp.circuit == "pow2_scale") {
    double p0 = 0;
    for (size_t x = 0; x < N / 2; x++) p0 += std::norm(outs[0][x]);
    peak = ",\"p_ancilla0\":" + enum_(p0) + ",\"p_ancilla0_analytic\":" + enum_(std::exp(-2.0 * sp.alpha.p / sp.alpha.q * kLn2));
  }
  const double items_n = (double)its.size();
  return "{\"circuit\":" + jquote(sp.circuit) + ",\"qubits\":" + std::to_string(its[0].c.n) + ",\"batch\":" + std::to_string(its.size()) +
         ",\"exact\":" + exact_before[0] + ",\"exact_params_intact\":" + (intact ? "true" : "false") +
         ",\"raw_gates\":" + std::to_string(raw) + ",\"lowered_ops\":" + std::to_string(low) + ",\"unfused_steps\":" + std::to_string(ust) +
         ",\"fused_steps\":" + std::to_string(steps) + ",\"fusion_ratio\":" + fnum(steps ? (double)raw / steps : 0, 2) +
         ",\"step_kinds\":{\"u1\":" + std::to_string(u1) + ",\"diag\":" + std::to_string(dg) + ",\"tile\":" + std::to_string(tl) + ",\"tiled_steps\":" + std::to_string(tld) + "}" +
         ",\"plan_bytes\":" + std::to_string(enc.size()) + peak + (!sp.timings ? std::string() :
         ",\"ms\":{\"compile\":" + fnum(compile_ms) + ",\"reference\":" + fnum(ref_ms) + ",\"unfused\":" + fnum(unfused_ms) + ",\"fused\":" + fnum(fused_ms) + ",\"f32_emulation\":" + fnum(f32_ms) + "}" +
         ",\"per_circuit_ms\":{\"unfused\":" + fnum(unfused_ms / items_n, 4) + ",\"fused\":" + fnum(fused_ms / items_n, 4) + "}" +
         ",\"circuits_per_s\":{\"unfused\":" + fnum(unfused_ms > 0 ? 1000 * items_n / unfused_ms : 0, 1) + ",\"fused\":" + fnum(fused_ms > 0 ? 1000 * items_n / fused_ms : 0, 1) + "}" +
         ",\"max_abs_err\":{\"reference_vs_analytic\":" + enum_(e_ref_an) + ",\"fused_vs_reference\":" + enum_(e_fused_ref) + ",\"fused_vs_analytic\":" + enum_(e_fused_an) +
         ",\"unfused_vs_reference\":" + enum_(e_unf_ref) + ",\"f32_vs_reference\":" + enum_(e_f32_ref) + ",\"f32_vs_analytic\":" + enum_(e_f32_an) + "}") +
         ",\"tolerance\":{\"f64\":1e-11,\"f32\":1e-5},\"pass\":{\"f64\":" + (pass64 ? "true" : "false") + ",\"f32\":" + (pass32 ? "true" : "false") + "}}";
}

// The benchmark suite: the page's QPU panel and tests/bench.cpp run these, unfused and fused/batched.
std::vector<std::string> suite() {
  return {"{\"circuit\":\"pow2_phase\",\"n\":12,\"alpha\":\"1365\"}", "{\"circuit\":\"pow2_phase\",\"n\":12,\"alpha\":\"5461/4\",\"batch\":8}",
          "{\"circuit\":\"pow2_phase_rz\",\"n\":10,\"alpha\":\"683/2\"}", "{\"circuit\":\"pow2_scale\",\"n\":12,\"alpha\":\"3/2\"}",
          "{\"circuit\":\"capsules\",\"n\":10,\"batch\":0}"};
}

// The GPU's result for a spec, checked here: against the f64 reference (and the analytic result) and the f32 emulation.
std::string check_json(const Spec& sp, const float* out, size_t nfloats, double gpu_ms) {
  auto its = items(sp);
  if (its.empty()) return "{\"error\":\"no circuits\"}";
  std::vector<Plan> plans;
  for (auto& it : its) plans.push_back(plan_of(it, sp.fuse));
  const size_t N = (size_t)1 << its[0].c.n;
  if (nfloats != its.size() * N * 2) return "{\"error\":\"result has " + std::to_string(nfloats) + " floats, want " + std::to_string(its.size() * N * 2) + "\"}";
  std::vector<float> emu;
  emulate(encode(plans), emu);
  double e_ref = 0, e_an = 0, e_emu = 0;
  size_t raw = 0, steps = 0;
  for (size_t i = 0; i < its.size(); i++) {
    const State ref = run_ref(its[i].c, its[i].start);
    e_ref = std::max(e_ref, max_err32(out + i * N * 2, ref));
    e_an = std::max(e_an, max_err32(out + i * N * 2, its[i].analytic));
    for (size_t k = 0; k < N * 2; k++) e_emu = std::max(e_emu, (double)std::fabs(out[i * N * 2 + k] - emu[i * N * 2 + k]));
    raw += plans[i].raw_gates;
    steps += plans[i].steps.size();
  }
  const double items_n = (double)its.size();
  return "{\"circuit\":" + jquote(sp.circuit) + ",\"batch\":" + std::to_string(its.size()) + ",\"fused\":" + (sp.fuse ? "true" : "false") +
         ",\"raw_gates\":" + std::to_string(raw) + ",\"steps\":" + std::to_string(steps) + ",\"fusion_ratio\":" + fnum(steps ? (double)raw / steps : 0, 2) +
         ",\"ms\":" + fnum(gpu_ms) + ",\"per_circuit_ms\":" + fnum(gpu_ms / items_n, 4) + ",\"circuits_per_s\":" + fnum(gpu_ms > 0 ? 1000 * items_n / gpu_ms : 0, 1) +
         ",\"max_abs_err\":{\"vs_reference\":" + enum_(e_ref) + ",\"vs_analytic\":" + enum_(e_an) + ",\"vs_f32_emulation\":" + enum_(e_emu) + "}" +
         ",\"pass\":" + (e_ref <= kTolF32 && e_an <= kTolF32 ? "true" : "false") +
         (sp.circuit.rfind("reason.", 0) == 0 ? reason_checked(sp, out, nfloats, gpu_ms, e_ref <= kTolF32 && e_an <= kTolF32) : std::string()) + "}";
}

std::string g_out;  // backs the exported functions' results
}  // namespace qpu

// ---------------------------------------------------------------- reasoner ops (qpu.*)
//   qpu.run    spec     -> counts, timings and errors on the CPU (reference, fused, f32 emulation of the GPU plan)
//   qpu.suite  ""       -> the benchmark's specs
//   qpu.bench  ""       -> qpu.run of every spec in the suite, with the build's runtime
//   qpu.gates  spec     -> the first circuit, gate by gate, with each angle's exact form and its reduced float
//   qpu.wgsl   ""       -> {"wgsl": the kernel source}
//   qpu.reason options  -> the reasoning passes in the QPU capsule space: parity with the classical reasoner, the kernels'
//                          circuits (synthesis, fusion, tables, batches, errors), products, citations (src/qreason.cpp)
namespace qr { std::string report(const std::string& arg); }  // src/qreason.cpp
std::string qpipe_op(const std::string& op, const std::string& arg);  // src/qpipe.cpp: qpu.pipeline*, qpu.telemetry
std::string qpu_op(const std::string& op, const std::string& arg) {
  using namespace qpu;
  if (op == "qpu.reason") return qr::report(arg);
  if (op.rfind("qpu.pipeline", 0) == 0 || op == "qpu.telemetry") return qpipe_op(op, arg);
  if (op == "qpu.wgsl") return "{\"wgsl\":" + jquote(wgsl()) + ",\"workgroup_size\":128,\"tile_bits\":8}";
  if (op == "qpu.suite") { std::string o = "["; auto s = suite(); for (size_t i = 0; i < s.size(); i++) o += (i ? "," : "") + s[i]; return o + "]"; }
  if (op == "qpu.bench") {
    std::string o = "{\"backend\":\"cpu\",\"build\":" + jquote(build_mode()) + ",\"simd\":" + jquote(simd_mode()) + ",\"workers\":" + std::to_string(actor::workers()) + ",\"runs\":[";
    auto s = suite();
    for (size_t i = 0; i < s.size(); i++) { Spec sp; std::string why; parse_spec(s[i], sp, why); o += (i ? "," : "") + run_json(sp); }
    return o + "]}";
  }
  Spec sp;
  std::string why;
  if (!parse_spec(arg.empty() ? "{}" : arg, sp, why)) return "{\"error\":" + jquote(why) + "}";
  if (op == "qpu.run") return run_json(sp);
  if (op == "qpu.gates") {
    auto its = items(sp);
    if (its.empty()) return "{\"error\":\"no circuits\"}";
    std::string o = "{\"exact\":" + exact_json(its[0].c) + ",\"gates\":[";
    for (size_t i = 0; i < its[0].c.g.size(); i++) {
      const Gate& g = its[0].c.g[i];
      o += std::string(i ? "," : "") + "{\"gate\":\"" + kGateNames[g.k] + "\",\"q\":" + std::to_string(g.q) + (g.r >= 0 ? ",\"control\":" + std::to_string(g.r) : "") +
           (g.k == MCP ? ",\"mask\":\"" + cap::hex64(g.mask) + "\"" : "");
      if (g.k == RX || g.k == RY || g.k == RZ || g.k == P || g.k == CP || g.k == MCP || g.k == GPH)
        o += ",\"angle\":" + jquote(g.a.exact()) + ",\"value\":" + jnum(g.a.value()) + ",\"reduced\":" + jnum(g.a.reduced(g.k == RX || g.k == RY || g.k == RZ ? 2 : 1));
      o += "}";
    }
    return o + "]}";
  }
  return "{\"error\":\"unknown op\"}";
}

}  // namespace

// ---------------------------------------------------------------- the WebGPU backend's C API (meaning.js, qpu.js)
extern "C" {
// The kernel's WGSL source.
const char* qpu_wgsl() { qpu::g_out = qpu::wgsl(); return qpu::g_out.c_str(); }
// The encoded plan for a spec (bytes; length: qpu_len()), or NULL when the spec is not valid (qpu_len() is then 0).
const unsigned char* qpu_plan(const char* spec) {
  qpu::Spec sp;
  std::string why;
  qpu::g_out.clear();
  if (!qpu::parse_spec(spec ? spec : "{}", sp, why)) return nullptr;
  std::vector<qpu::Plan> plans;
  for (auto& it : qpu::items(sp)) plans.push_back(qpu::plan_of(it, sp.fuse));
  if (plans.empty()) return nullptr;
  qpu::g_out = qpu::encode(plans);
  return (const unsigned char*)qpu::g_out.data();
}
int qpu_len() { return (int)qpu::g_out.size(); }
// Checks the GPU's amplitudes (nfloats f32: re, im per amplitude, item after item) for a spec; JSON.
const char* qpu_check(const char* spec, const float* out, int nfloats, double ms) {
  qpu::Spec sp;
  std::string why;
  qpu::g_out = qpu::parse_spec(spec ? spec : "{}", sp, why) ? qpu::check_json(sp, out, nfloats < 0 ? 0 : (size_t)nfloats, ms) : "{\"error\":" + jquote(why) + "}";
  return qpu::g_out.c_str();
}
}
