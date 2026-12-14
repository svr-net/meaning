// The reasoning passes in the QPU space: every decision the reasoner takes (src/reason.cpp, the *_rule functions it
// calls through qr::decide) is a kernel, a reversible circuit on the QPU simulator (src/qpu.cpp), and every product of
// factors in [0, 1] (guardrail discounts, path strengths) is one amplitude of a product state. Included by meaning.cpp after
// qpu.cpp; not compiled alone.
//
// Register. A kernel reads k bits off a pair of statements (or one statement and a rule, or a finding of main and of a
// branch) and writes m bits: wires 0..k−1 hold the inputs in the order the kernel lists its fields, wires k..k+m−1 the
// outputs. What each input bit is read from (entities, polarity, modality, scope, rule bounds, commit order, the
// counterfactual masks) is listed with the kernel (qpu.reason's "register"); each record also has a 32-bit word (record_word)
// that packs its own fields, shown with every citation.
//
// Circuit. Output j is a fixed-polarity Reed–Muller form of the truth function: an XOR of monomials over the inputs, some
// inputs complemented (one polarity for all outputs, chosen greedily to need the fewest monomials). Each monomial S is a
// Toffoli onto output j, H·MCP(π; S ∪ {j})·H, and since the H's are shared and the phases commute, a whole kernel is
// X(complemented inputs) · H(outputs) · one diagonal pass of all the monomials' phases · H(outputs) · X: the fuser makes it
// a handful of passes (one shared-memory tile when it fits in 8 qubits). Two ways to run it:
//   table  H on every input first: one run evaluates every input pattern at once, Σx 2^(−k/2)|x⟩|f(x)⟩ (the amplitude is
//          exp(−(k/2) ln 2)); decoding the amplitudes gives the whole truth table. This is the table the reasoner reads.
//   batch  the live candidates' distinct patterns, one basis state each (the plan's INIT step starts the item at |x⟩):
//          each decodes to |x⟩|f(x)⟩ with amplitude 1.
// Both run on the fused CPU executor (f64) and the GPU (WGSL, f32; checked in C++ against the f64 reference and the
// analytic state, then decoded and kept as the GPU's tables). In both every decoded output is checked against the truth
// function, exhaustively for tables.
//
// Products. A statement's qualified confidence is its confidence times its guardrail factors: one qubit for the confidence
// (Ry with sin²(θ/2) = c) and one per factor (sin²(θ/2) = its discount, so cos² = the factor); the amplitude of
// |0…01⟩ is √c·∏√factor. Angles are exact: an inherited guardrail's discount is (1/5)·exp(−h ln 2)·s (h hops, s the
// strengths on the way), a direct one's 1/5, an evidence or fidelity discount its decimal. A path's strength is the
// amplitude of |1…1⟩ with one qubit per hop (sin² = the edge's weight).
//
// Parity. qpu.reason runs each pass's ops classically and in the QPU space on the same knowledge (caches dropped in between)
// and compares the answers byte for byte; it reports the kernels' sizes, fusion, timings, batch sizes and errors, the
// products' error against the classical products, and cites the findings back to their registers (register id, commit,
// source, its SHA-1, line, offset, length, the bounds' exact lexemes), each checked against the register's statement table.
namespace {
namespace qr {

// ---------------------------------------------------------------- kernels
struct Field { const char* name; int bits; const char* from; };
struct Def { Kernel id; const char* name; const char* pass; const char* what; uint32_t (*truth)(uint32_t); std::vector<Field> in, out; int k = 0, m = 0; };
const std::vector<Def>& defs() {
  static actor::Lazy<const std::vector<Def>> d;
  return d([] {
    std::vector<Def> v = {
      {PAIR, "pair", "supersession", "two statements with the same wording skeleton: an update (the newer overrides), a conflict, or nothing", pair_rule,
       {{"shared_entity", 1, "entities"}, {"polarity_differs", 1, "polarity"}, {"figure_differs", 1, "bounds.value"}, {"both_assert", 1, "modality"},
        {"same_regime", 1, "scope.phase, scope.regime"}, {"same_slice", 1, "scope.time, valid_from"}, {"newer_updates", 1, "text, commit time"}, {"same_source", 1, "source_id"}},
       {{"override", 1, ""}, {"conflict", 1, ""}}},
      {CLASSIFY, "classify", "conflicts", "a conflict's type: direct, scope overlap, scope conditional or modality, and whether it is a contradiction", classify_rule,
       {{"both_assert", 1, "modality"}, {"same_regime", 1, "scope.phase, scope.regime"}, {"region_differs", 1, "scope.region"}, {"region_both_set", 1, "scope.region"},
        {"environment_differs", 1, "scope.env"}, {"environment_both_set", 1, "scope.env"}, {"client_differs", 1, "scope.client"}, {"client_both_set", 1, "scope.client"},
        {"population_differs", 1, "scope.pop"}, {"population_both_set", 1, "scope.pop"}, {"condition_differs", 1, "scope.cond"}, {"condition_both_set", 1, "scope.cond"}},
       {{"type", 2, "direct | scope_overlap | scope_conditional | modality"}, {"unresolved", 1, ""}}},
      {STATUS, "status", "lifecycle", "a conflict's status: open, resolved, context difference or closed", status_rule,
       {{"unresolved", 1, "classify"}, {"settled", 1, "a later statement's commit"}, {"retired", 1, "version span"}, {"lifecycle_view", 1, ""}},
       {{"status", 2, "open | resolved | context_difference | closed"}}},
      {EDGE, "edge", "polarity", "a relation and its denial: a retraction (no longer, later), a clash, or nothing", edge_rule,
       {{"same_source", 1, "source_id"}, {"no_longer", 1, "polarity (negation)"}, {"denial_later", 1, "commit time, version"}, {"never_together", 1, "version spans"}},
       {{"retraction", 1, ""}, {"clash", 1, ""}}},
      {OWNER, "owner", "evolution", "two owners of one thing: a change of owner, and which is newer", owner_rule,
       {{"owners_differ", 1, "entities"}, {"sources_differ", 1, "source_id"}, {"second_not_older", 1, "commit time"}},
       {{"change", 1, ""}, {"second_newer", 1, ""}}},
      {DELTA, "delta", "evolution", "a claim or relation across two commits: modified or not", delta_rule,
       {{"text", 1, "text"}, {"value", 1, "bounds.value"}, {"polarity", 1, "polarity"}, {"scope", 1, "scope"}, {"confidence", 1, "confidence, weight"},
        {"modality", 1, "modality"}, {"status", 1, "status"}},
       {{"modified", 1, ""}}},
      {GATE, "gate", "rule_bounds", "whether a rule binds a statement", gate_rule,
       {{"same_statement", 1, "record_id, statement id"}, {"both_name_attribute", 1, "bounds.about"}, {"same_attribute", 1, "bounds.about"},
        {"rule_names_entities", 1, "entities"}, {"shares_entity", 1, "entities"}, {"scopes_meet", 1, "scope, context, slice"}},
       {{"binds", 1, ""}}},
      {BOUND, "bound", "rule_bounds", "a statement's figure against a rule's bound: holds, a definite or a possible violation", bound_rule,
       {{"rule_comparator", 3, "bounds.cmp (none = < <= > >= other)"}, {"rule_denial", 1, "polarity"}, {"statement_comparator", 3, "bounds.cmp"},
        {"statement_denial", 1, "polarity"}, {"order", 2, "bounds.base: equal, below, above"}, {"unstated", 1, "bounds.about"}},
       {{"bounded", 1, ""}, {"holds", 1, ""}, {"definite", 1, ""}}},
      {CF, "cf", "counterfactuals", "a finding of main or a branch, judged in one space: introduced or resolved by the branch", cf_rule,
       {{"kind", 3, "conflict | stale dependency | rule violation | cycle | loop"}, {"in_main", 1, "main statements"}, {"blocks_in_main", 1, "open, definite"},
        {"in_branch", 1, "branch statements"}, {"blocks_in_branch", 1, "open, definite"}, {"grown", 1, "branch cycles"}},
       {{"introduced", 1, ""}, {"resolved", 1, ""}}},
    };
    for (auto& x : v) { for (auto& f : x.in) x.k += f.bits; for (auto& f : x.out) x.m += f.bits; }
    return v;
  });
}
const Def* def_named(const std::string& n) { for (auto& d : defs()) if (n == d.name) return &d; return nullptr; }

// ---------------------------------------------------------------- synthesis: fixed-polarity Reed–Muller forms
struct Synth {
  std::vector<uint32_t> truth;               // by input pattern
  uint32_t pol = 0;                          // complemented inputs
  std::vector<std::vector<uint32_t>> mono;   // per output: monomials over the (complemented) inputs
  size_t terms = 0, positive_terms = 0;      // monomials with this polarity, and with none complemented
  double ms = 0;
};
Synth g_synth[NK];  // each kernel's, made once (actor::Once) on first use
size_t anf(const std::vector<uint32_t>& T, int k, int j, uint32_t pol, std::vector<uint32_t>* out) {
  const size_t N = (size_t)1 << k;
  std::vector<uint8_t> a(N);
  for (size_t y = 0; y < N; y++) a[y] = T[y ^ pol] >> j & 1;
  for (int i = 0; i < k; i++) for (size_t y = 0; y < N; y++) if (y >> i & 1) a[y] ^= a[y ^ ((size_t)1 << i)];  // Möbius transform
  size_t n = 0;
  for (size_t y = 0; y < N; y++) if (a[y]) { n++; if (out) out->push_back((uint32_t)y); }
  return n;
}
// The polarity that needs the fewest monomials, chosen greedily: complement one input at a time while it saves monomials.
uint32_t polarity(const std::vector<uint32_t>& T, int k, int m, size_t& positive, size_t& best) {
  auto cost = [&](uint32_t pol) { size_t c = 0; for (int j = 0; j < m; j++) c += anf(T, k, j, pol, nullptr); return c; };
  uint32_t pol = 0;
  best = positive = cost(0);
  for (bool better = true; better;) {
    better = false;
    for (int i = 0; i < k; i++) {
      const size_t c = cost(pol ^ (1u << i));
      if (c < best) { best = c; pol ^= 1u << i; better = true; }
    }
  }
  return pol;
}
// A kernel's synthesis from its table (null: its C++ reference).
Synth make_synth(const Def& d, const uint32_t* tab) {
  const auto t0 = std::chrono::steady_clock::now();
  Synth s;
  s.truth.resize((size_t)1 << d.k);
  for (uint32_t x = 0; x < s.truth.size(); x++) s.truth[x] = tab ? tab[x] : d.truth(x);
  s.pol = polarity(s.truth, d.k, d.m, s.positive_terms, s.terms);
  s.mono.assign(d.m, {});
  for (int j = 0; j < d.m; j++) anf(s.truth, d.k, j, s.pol, &s.mono[j]);
  s.ms = qpu::ms_since(t0);
  return s;
}
// src/reason.syn's kernel (its C++ reference under native), not a program's: made once.
const Synth& synth(const Def& d) {
  static actor::Once once[NK];
  Synth* cache = g_synth;
  once[d.id].run([&] { cache[d.id] = make_synth(d, native ? nullptr : builtin().t[d.id]); });
  return cache[d.id];
}
qpu::Angle pi_angle() { qpu::Angle a; a.p = 1; a.q = 1; return a; }
// The kernel as gates: (table: H on every input), X on the complemented inputs, H on the outputs, each monomial's phase π on
// its inputs and its output, H on the outputs, X again.
qpu::Circuit circuit_of(const Def& d, const Synth& s, bool table) {
  qpu::Circuit c;
  c.name = std::string("reason.") + d.name + (table ? "" : ".batch");
  c.n = d.k + d.m;
  char pol[16];
  snprintf(pol, sizeof pol, "0x%x", s.pol);
  c.params = "{\"kernel\":" + jquote(d.name) + ",\"inputs\":" + std::to_string(d.k) + ",\"outputs\":" + std::to_string(d.m) + ",\"polarity\":\"" + pol +
             "\",\"monomials\":" + std::to_string(s.terms) + ",\"mode\":" + jquote(table ? "table" : "batch") + "}";
  if (table) for (int i = 0; i < d.k; i++) c.g.push_back(qpu::G1(qpu::H, i));
  for (int i = 0; i < d.k; i++) if (s.pol >> i & 1) c.g.push_back(qpu::G1(qpu::X, i));
  for (int j = 0; j < d.m; j++) c.g.push_back(qpu::G1(qpu::H, d.k + j));
  for (int j = 0; j < d.m; j++)
    for (uint32_t y : s.mono[j]) { qpu::Gate g; g.k = qpu::MCP; g.q = d.k + j; g.mask = (uint64_t)y | (1ULL << (d.k + j)); g.a = pi_angle(); c.g.push_back(g); }
  for (int j = 0; j < d.m; j++) c.g.push_back(qpu::G1(qpu::H, d.k + j));
  for (int i = 0; i < d.k; i++) if (s.pol >> i & 1) c.g.push_back(qpu::G1(qpu::X, i));
  return c;
}
qpu::Circuit circuit(const Def& d, bool table) { return circuit_of(d, synth(d), table); }
qpu::State table_state(const Def& d) {  // Σx 2^(−k/2)|x⟩|f(x)⟩
  const Synth& s = synth(d);
  qpu::State st((size_t)1 << (d.k + d.m));
  const double a = std::exp(-0.5 * d.k * qpu::kLn2);
  for (uint32_t x = 0; x < s.truth.size(); x++) st[x | (size_t)s.truth[x] << d.k] = a;
  return st;
}
qpu::State basis_state(const Def& d, uint32_t x) { qpu::State st((size_t)1 << (d.k + d.m)); st[x | (size_t)synth(d).truth[x] << d.k] = 1; return st; }
// Decoding: per input pattern x, the output y whose |x, y⟩ carries the amplitude.
template <class Mag> uint32_t decode_one(const Def& d, uint32_t x, Mag mag) {
  uint32_t best = 0;
  double bm = -1;
  for (uint32_t y = 0; y < (1u << d.m); y++) { const double v = mag(x | (size_t)y << d.k); if (v > bm) { bm = v; best = y; } }
  return best;
}
std::vector<uint32_t> decode_table(const Def& d, const qpu::State& s) {
  std::vector<uint32_t> t((size_t)1 << d.k);
  for (uint32_t x = 0; x < t.size(); x++) t[x] = decode_one(d, x, [&](size_t i) { return std::abs(s[i]); });
  return t;
}
std::vector<uint32_t> decode_table32(const Def& d, const float* f) {
  std::vector<uint32_t> t((size_t)1 << d.k);
  for (uint32_t x = 0; x < t.size(); x++) t[x] = decode_one(d, x, [&](size_t i) { return std::hypot((double)f[2 * i], (double)f[2 * i + 1]); });
  return t;
}
size_t mismatches(const Def& d, const std::vector<uint32_t>& t) { size_t n = 0; for (uint32_t x = 0; x < t.size(); x++) n += t[x] != synth(d).truth[x]; return n; }

// The tables the reasoner reads in the QPU space: decoded from the fused CPU run (once), or from the GPU's run, checked.
struct Tables { std::vector<uint32_t> cpu, gpu; bool cpu_ok = false, gpu_ok = false; size_t gpu_mismatch = 0; double gpu_ms = 0, gpu_err = 0; };
// The CPU's tables are built once each (actor::Once, no lock). The GPU's are installed, read and dropped only by the
// engine's calls (the page's thread: kernels never touch them).
Tables g_tab[NK];
actor::Once g_cpu_once[NK];
const std::vector<uint32_t>& cpu_table(const Def& d) {
  Tables& t = g_tab[d.id];
  g_cpu_once[d.id].run([&] {
    qpu::Item it; it.c = circuit(d, true);
    t.cpu = decode_table(d, qpu::run_fused(qpu::plan_of(it, true)));
    t.cpu_ok = true;
  });
  return t.cpu;
}
bool gpu_all() { for (auto& d : defs()) if (!g_tab[d.id].gpu_ok) return false; return true; }
struct GuardGpu { size_t items = 0; double err = -1, ms = 0; bool checked = false; };
GuardGpu g_guard_gpu;
[[maybe_unused]] void forget_gpu() {  // back to the CPU's tables only (a new page load, or a test that installed GPU tables)
  for (auto& t : g_tab) { t.gpu.clear(); t.gpu_ok = false; t.gpu_mismatch = 0; t.gpu_ms = 0; t.gpu_err = 0; }
  g_guard_gpu = GuardGpu();
}

// Entering and leaving the QPU space. Caches built under one mode are dropped before the other runs.
struct Stats {
  std::atomic<uint64_t> guard{0}, guard_factors{0}, guard_round_diff{0}, path{0}, path_hops{0};
  std::atomic<double> guard_err{0}, path_err{0};
  std::atomic<int> max_wires{0};
  std::atomic<const std::string*> inherited_example{nullptr};  // an inherited guardrail's exact angle: the first set wins (compare-exchange)
  std::string inherited() const { const std::string* s = inherited_example.load(std::memory_order_acquire); return s ? *s : std::string(); }
};
Stats g_stats;
void reset_stats() {
  g_stats.guard = 0; g_stats.guard_factors = 0; g_stats.guard_round_diff = 0; g_stats.path = 0; g_stats.path_hops = 0;
  g_stats.guard_err = 0; g_stats.path_err = 0; g_stats.max_wires = 0;
  delete g_stats.inherited_example.exchange(nullptr, std::memory_order_acq_rel);  // between runs: no kernel reads it
}
void fresh() { changed(g_kb, true); if (g_has_fork) changed(g_fork, true); }
const char* enter(bool want_gpu) {
  const bool gpu = want_gpu && gpu_all();
  for (auto& d : defs()) table[d.id] = gpu ? g_tab[d.id].gpu.data() : cpu_table(d).data();
  amp = true;
  fresh();
  return gpu ? "webgpu" : "cpu-fallback";
}
void leave() { for (auto& t : table) t = nullptr; amp = false; recording = false; fresh(); }
// The mode a caller had (the golden set run in the QPU space calls qpu.reason, which switches back and forth): put back after.
struct Mode { const uint32_t* t[NK]; bool amp; };
Mode mode_now() { Mode m; for (int k = 0; k < NK; k++) m.t[k] = table[k]; m.amp = amp; return m; }
void restore(const Mode& m) { for (int k = 0; k < NK; k++) table[k] = m.t[k]; amp = m.amp; recording = false; fresh(); }
void clear_seen() { for (int k = 0; k < NK; k++) { calls[k] = 0; for (auto& w : seen[k]) w = 0; } }
std::vector<uint32_t> seen_patterns(Kernel k) {
  std::vector<uint32_t> v;
  for (uint32_t w = 0; w < 64; w++) { const uint64_t b = seen[k][w].load(); for (uint32_t i = 0; i < 64; i++) if (b >> i & 1) v.push_back(w * 64 + i); }
  return v;
}
std::vector<uint32_t> g_live[NK];  // the patterns the last QPU run presented, per kernel (the batch the GPU checks)

// ---------------------------------------------------------------- products as amplitudes
void atomic_max(std::atomic<double>& a, double v) { double cur = a.load(); while (v > cur && !a.compare_exchange_weak(cur, v)) {} }
// Ry with P(1) = x, exactly: a short decimal as p/q (0.15 = 3/20), else the double as given.
qpu::Angle sine_angle(double x) {
  qpu::Angle a;
  a.kind = 's';
  char b[40];
  snprintf(b, sizeof b, "%.12g", x);
  qpu::Rat r;
  if (b[0] != '-' && !strchr(b, 'e') && qpu::rparse(b, r) && r.q > 0 && std::fabs((double)r.p / (double)r.q - x) <= 1e-15) { a.p = r.p; a.q = r.q; }
  else { a.p = 1; a.q = 1; a.w = x; }
  return a;
}
qpu::Angle discount_angle(const Reason& x) {
  if (x.hops > 0) { qpu::Angle a; a.kind = 's'; a.p = 1; a.q = 5; a.k2 = -x.hops; a.w = x.strength; return a; }  // 0.2·exp(−h ln 2)·s
  return sine_angle(1 - x.factor);
}
// One product state: wire i rotated by angles[i]; the amplitude of basis state `read`. Up to 9 wires (512 amplitudes).
double amplitude(const std::vector<qpu::Angle>& angles, uint32_t read, bool x0 = false) {
  qpu::Circuit c;
  c.name = "reason.product";
  c.n = (int)angles.size() + (x0 ? 1 : 0);
  if (x0) c.g.push_back(qpu::G1(qpu::X, 0));
  for (size_t i = 0; i < angles.size(); i++) c.g.push_back(qpu::GA(qpu::RY, (int)i + (x0 ? 1 : 0), angles[i]));
  const qpu::State s = qpu::run_fused(qpu::compile(c, true), false);
  int w = g_stats.max_wires.load();
  while (c.n > w && !g_stats.max_wires.compare_exchange_weak(w, c.n)) {}
  return s[read].real();
}
const size_t kChunk = 8;  // factors per product state beside the confidence wire
double guard_amp(double base, const std::vector<Reason>& rs) {
  double out = 1;
  size_t i = 0;
  bool first = true;
  do {
    std::vector<qpu::Angle> a;
    if (first) a.push_back(sine_angle(base));
    for (size_t t = 0; t < kChunk && i < rs.size(); t++, i++) a.push_back(discount_angle(rs[i]));
    // First chunk: the confidence wire reads 1 and every discount wire 0. Later chunks start with the confidence wire set.
    const double v = first ? amplitude(a, 1) : amplitude(a, 1, true);
    out *= v * v;
    first = false;
  } while (i < rs.size());
  return out;
}
double round3(double c) { return std::max(0.05, std::round(c * 1000) / 1000); }
}  // namespace qr

double qr_guard_product(double base, const std::vector<Reason>& rs) {
  using namespace qr;
  const double v = guard_amp(base, rs);
  double c = base;
  for (auto& x : rs) c *= x.factor;
  g_stats.guard++;
  g_stats.guard_factors += rs.size();
  atomic_max(g_stats.guard_err, std::fabs(v - c));
  if (round3(v) != round3(c)) g_stats.guard_round_diff++;
  for (auto& x : rs)
    if (x.hops > 0) {
      if (!g_stats.inherited_example.load(std::memory_order_acquire)) {
        const std::string* mine = new std::string(discount_angle(x).exact() + " (" + x.type + " on " + x.entity + ", " + std::to_string(x.hops) + " hop(s))");
        const std::string* none = nullptr;
        if (!g_stats.inherited_example.compare_exchange_strong(none, mine, std::memory_order_acq_rel, std::memory_order_acquire)) delete mine;
      }
      break;
    }
  return v;
}
double qr_path_product(const std::vector<Hop>& path) {
  using namespace qr;
  double out = 1, c = 1;
  for (size_t i = 0; i < path.size(); i += kChunk) {
    std::vector<qpu::Angle> a;
    for (size_t t = i; t < path.size() && t < i + kChunk; t++) a.push_back(sine_angle(path[t].edge->weight));
    const double v = amplitude(a, (1u << a.size()) - 1);
    out *= v * v;
  }
  for (auto& h : path) c *= h.edge->weight;
  g_stats.path++;
  g_stats.path_hops += path.size();
  atomic_max(g_stats.path_err, std::fabs(out - c));
  return out;
}

namespace qr {
// ---------------------------------------------------------------- provenance: registers and citations
const char* const kModalities[] = {"observed", "decided", "proposal", "rule", "caveat", "hypothesis"};
uint32_t record_word(const Fact& f) {
  uint32_t mod = 6;
  for (uint32_t i = 0; i < 6; i++) if (f.modality == kModalities[i]) mod = i;
  uint32_t w = bit(!f.negation.empty(), 0) | mod << 1 | bit(assertive(f), 4);
  const std::string Scope::*dims[] = {&Scope::region, &Scope::env, &Scope::client, &Scope::pop, &Scope::cond, &Scope::phase, &Scope::regime};
  for (int i = 0; i < 7; i++) w |= bit(!(f.scope->*dims[i]).empty(), 5 + i);
  if (!f.qty.empty()) w |= cmp_code(f.qty[0].cmp) << 12 | bit(true, 15);
  return w | bit(f.current, 16) | (uint32_t)(f.seq & 0xfff) << 20;
}
std::string word_layout() {
  return "[{\"bits\":\"0\",\"field\":\"polarity (1: a denial)\"},{\"bits\":\"1-3\",\"field\":\"modality (observed, decided, proposal, rule, caveat, hypothesis, other)\"},"
         "{\"bits\":\"4\",\"field\":\"assertive\"},{\"bits\":\"5-11\",\"field\":\"scope set: region, environment, client, population, condition, phase, regime\"},"
         "{\"bits\":\"12-14\",\"field\":\"first bound's comparator (none = < <= > >= other)\"},{\"bits\":\"15\",\"field\":\"has a bound\"},"
         "{\"bits\":\"16\",\"field\":\"current (0: retired or invalidated)\"},{\"bits\":\"20-31\",\"field\":\"record version (mod 4096)\"}]";
}
struct Cited { std::string json; bool linked = false, verified = false, no_entity = false; };
// The registers of the demo's program (src/synaptic.cpp), compiled from the versions the demo's knowledge holds: what a citation
// falls back to when no store is open or the store's program holds no circuit for it (the golden set's reasoner cites the
// demo's versions).
bool demo_register_cite(const std::string& ref, const std::string& version, const std::string& id, const std::string& token, std::string& json, bool& verified);
bool cite_register(const std::string& ref, const std::string& version, const std::string& id, const std::string& token, std::string& json, bool& verified) {
  return demo_register_cite(ref, version, id, token, json, verified);
}
// A statement's citation: the store program's circuit that states it, else the demo's register for its source and version.
// False: neither; unheld (when given) is then why the store's program holds no circuit for it ("" with no store open).
const char* const kNoEntity = "names no entity";
bool cite_fact(const Fact& f, std::string& json, bool& verified, std::string* unheld = nullptr) {
  std::string why;
  if (program_citer) {
    if (program_citer(f, json)) { verified = true; return true; }
    why.swap(json);
  }
  if (cite_register(f.source, f.commit, f.id, f.feat ? f.text : "#" + word_hash(f.text), json, verified)) return true;
  if (unheld) *unheld = why;
  return false;
}
Cited cite(const Fact& f) {
  Cited out;
  char word[16];
  snprintf(word, sizeof word, "0x%08x", record_word(f));
  const std::string o = "{\"statement_id\":" + q(f.id) + ",\"source_id\":" + q(f.source) + ",\"commit_sha\":" + q(f.commit) + ",\"text\":" + q(f.text) +
                        ",\"record_word\":\"" + word + "\",\"span\":" + (f.prov.set ? f.prov.json() : std::string("null"));
  std::string rj, why;
  bool verified = false;
  if (cite_fact(f, rj, verified, &why)) {
    out.linked = true;
    out.verified = verified;  // the circuit (or register) states the statement as the knowledge holds it
    out.json = o + ",\"register\":" + rj + "}";
  } else {
    out.no_entity = why.compare(0, strlen(kNoEntity), kNoEntity) == 0;
    out.json = o + ",\"register\":null" + (why.empty() ? std::string() : ",\"unheld\":" + jquote(why)) + "}";
  }
  return out;
}

// ---------------------------------------------------------------- passes
struct Pass { const char* name; const char* title; std::vector<std::string> ops; };
std::vector<std::string> sample_entities(KB& kb, size_t n) {
  std::map<std::string, int> cnt;
  for (auto& f : kb.facts) if (f.current && in_ws(kb, f.ctx)) for (auto& e : f.ents) cnt[e]++;
  std::vector<std::pair<int, std::string>> v;
  for (auto& [e, c] : cnt) v.push_back({-c, e});
  std::sort(v.begin(), v.end());
  std::vector<std::string> out;
  for (size_t i = 0; i < v.size() && out.size() < n; i++) out.push_back(v[i].second);
  return out;
}
std::vector<Pass> passes(KB& kb, size_t nent) {
  const auto ents = sample_entities(kb, nent);
  std::vector<std::string> impact, invalid, presets, evolution = {"diff\t\tnow", "supersessions"};
  for (auto& e : ents) { impact.push_back("impact.report\t" + e); invalid.push_back("impact.invalidate\t" + e); }
  {
    const std::string pj = presets_json();
    Parser p(pj);
    J j = p.all();
    for (auto& x : j.a) presets.push_back("counterfactual\tpreset:" + x.at("id").s);
  }
  if (g_has_fork) { presets.push_back("violations"); presets.push_back("violations.resolved"); }
  std::vector<std::string> commits;
  for (auto& [ref, vs] : kb.vers) for (auto& v : vs) commits.push_back(v.commit);
  if (commits.size() >= 2) { std::sort(commits.begin(), commits.end()); evolution.push_back("diff\t" + commits[commits.size() / 2] + "\tnow"); }
  return {{"supersession", "Supersession", {"supersessions"}},
          {"conflicts", "Conflicts", {"conflicts"}},
          {"guardrails", "Guardrails", {"caveats", "select\t{\"qualified\":true}", "audit"}},
          {"impact", "Impact", impact},
          {"polarity", "Polarity", {"conflicts", "supersessions"}},
          {"rule_bounds", "Rule bounds", {"rule_violations", "budgets"}},
          {"lifecycle", "Conflict lifecycle", {"conflicts.history"}},
          {"what_if_wrong", "What if it is wrong", invalid},
          {"evolution", "Evolution", evolution},
          {"counterfactuals", "Counterfactuals", presets}};
}
struct PassRun { std::vector<std::string> classical, qpu; double ms_c = 0, ms_q = 0; uint64_t calls[NK] = {}; uint64_t guard = 0, path = 0; };
PassRun run_pass(const Pass& p, bool want_gpu, const char** backend) {
  PassRun r;
  auto t0 = std::chrono::steady_clock::now();
  leave();
  for (auto& op : p.ops) { const size_t t = op.find('\t'); r.classical.push_back(reason_impl(op.substr(0, t), t == std::string::npos ? "" : op.substr(t + 1))); }
  r.ms_c = qpu::ms_since(t0);
  *backend = enter(want_gpu);
  clear_seen();
  recording = true;
  const uint64_t g0 = g_stats.guard, p0 = g_stats.path;
  t0 = std::chrono::steady_clock::now();
  for (auto& op : p.ops) { const size_t t = op.find('\t'); r.qpu.push_back(reason_impl(op.substr(0, t), t == std::string::npos ? "" : op.substr(t + 1))); }
  r.ms_q = qpu::ms_since(t0);
  recording = false;
  for (int k = 0; k < NK; k++) {
    r.calls[k] = calls[k].load();
    for (uint32_t x : seen_patterns((Kernel)k)) if (std::find(g_live[k].begin(), g_live[k].end(), x) == g_live[k].end()) g_live[k].push_back(x);
  }
  r.guard = g_stats.guard - g0; r.path = g_stats.path - p0;
  leave();
  return r;
}
std::string op_label(const std::string& op) { std::string o = op; std::replace(o.begin(), o.end(), '\t', ' '); return o; }

// ---------------------------------------------------------------- batch items (the GPU's and the CPU's)
std::vector<qpu::Item> batch_items(const Def& d) {
  std::vector<qpu::Item> v;
  auto pats = g_live[d.id];
  std::sort(pats.begin(), pats.end());
  if (pats.size() > 4096) pats.resize(4096);
  const qpu::Circuit c = circuit(d, false);
  for (uint32_t x : pats) { qpu::Item it; it.c = c; it.start = x; it.analytic = basis_state(d, x); v.push_back(std::move(it)); }
  return v;
}
// Guardrail products as one GPU batch: each current statement whose confidence and factors fit in 8 wires, as a product
// state (the analytic state: products of √(1 − p) and √p for each wire's P(1) = p).
struct GuardItem { const Fact* f; double base; std::vector<Reason> rs; };
std::vector<GuardItem> guard_facts(size_t* beyond = nullptr) {
  std::vector<GuardItem> v;
  const bool was = amp;
  if (was) { amp = false; fresh(); }  // the classical qualification gives the reasons and the products to compare with
  const Guards& g = qualified(g_kb);
  size_t far = 0;
  for (auto& f : g_kb.facts) {
    if (!f.current || !in_ws(g_kb, f.ctx) || f.kind == "caveat") continue;
    const Qual& r = qualify(g, f);
    if (r.reasons.size() + 1 > 8) { far++; continue; }
    v.push_back({&f, f.conf, r.reasons});
    if (v.size() == 4096) break;
  }
  if (was) { amp = true; fresh(); }
  if (beyond) *beyond = far;
  return v;
}
std::vector<qpu::Item> guard_items(const std::vector<GuardItem>& fs) {
  std::vector<qpu::Item> v;
  size_t w = 1;
  for (auto& x : fs) w = std::max(w, x.rs.size() + 1);
  for (auto& x : fs) {
    std::vector<qpu::Angle> a{sine_angle(x.base)};
    for (auto& r : x.rs) a.push_back(discount_angle(r));
    qpu::Item it;
    it.c.name = "reason.guard";
    it.c.n = (int)w;
    for (size_t i = 0; i < a.size(); i++) it.c.g.push_back(qpu::GA(qpu::RY, (int)i, a[i]));
    std::vector<double> p(w, 0);
    for (size_t i = 0; i < a.size(); i++) p[i] = a[i].sin2();
    it.analytic.assign((size_t)1 << w, 0);
    for (size_t s = 0; s < it.analytic.size(); s++) {
      double amp_ = 1;
      for (size_t i = 0; i < w; i++) amp_ *= s >> i & 1 ? std::sqrt(p[i]) : std::sqrt(1 - p[i]);
      it.analytic[s] = amp_;
    }
    v.push_back(std::move(it));
  }
  return v;
}
}  // namespace qr

// The hooks qpu.cpp's specs call (qpu.plan, qpu.check, qpu.run).
namespace qpu {
std::vector<Item> reason_items(const Spec& sp) {
  const std::string name = sp.circuit.substr(7);
  if (name == "guard") return qr::guard_items(qr::guard_facts());
  const bool batch = name.size() > 6 && name.compare(name.size() - 6, 6, ".batch") == 0;
  const qr::Def* d = qr::def_named(batch ? name.substr(0, name.size() - 6) : name);
  if (!d) return {};
  if (batch) return qr::batch_items(*d);
  Item it;
  it.c = qr::circuit(*d, true);
  it.analytic = qr::table_state(*d);
  return {it};
}
std::string reason_checked(const Spec& sp, const float* out, size_t nfloats, double ms, bool pass) {
  using namespace qr;
  const std::string name = sp.circuit.substr(7);
  if (name == "guard") {
    const auto fs = guard_facts();
    if (fs.empty()) return ",\"reason\":{\"products\":0}";
    size_t w = 1;
    for (auto& x : fs) w = std::max(w, x.rs.size() + 1);
    const size_t N = (size_t)1 << w;
    double err = 0;
    for (size_t i = 0; i < fs.size() && (i + 1) * N * 2 <= nfloats; i++) {
      double c = fs[i].base;
      for (auto& r : fs[i].rs) c *= r.factor;
      const double a = out[i * N * 2 + 2];  // |0…01⟩: the confidence wire 1, every discount wire 0
      err = std::max(err, std::fabs(a * a - c));
    }
    g_guard_gpu = {fs.size(), err, ms, true};
    return ",\"reason\":{\"products\":" + std::to_string(fs.size()) + ",\"max_abs_err_vs_classical\":" + enum_(err) + "}";
  }
  const bool batch = name.size() > 6 && name.compare(name.size() - 6, 6, ".batch") == 0;
  const Def* d = def_named(batch ? name.substr(0, name.size() - 6) : name);
  if (!d) return "";
  const size_t N = (size_t)1 << (d->k + d->m);
  if (batch) {
    auto its = batch_items(*d);
    size_t bad = 0;
    for (size_t i = 0; i < its.size() && (i + 1) * N * 2 <= nfloats; i++) {
      const float* f = out + i * N * 2;
      bad += decode_one(*d, its[i].start, [&](size_t j) { return std::hypot((double)f[2 * j], (double)f[2 * j + 1]); }) != synth(*d).truth[its[i].start];
    }
    return ",\"reason\":{\"kernel\":" + jquote(d->name) + ",\"mode\":\"batch\",\"items\":" + std::to_string(its.size()) + ",\"mismatches\":" + std::to_string(bad) + "}";
  }
  if (nfloats < N * 2) return ",\"reason\":{\"kernel\":" + jquote(d->name) + ",\"installed\":false}";
  std::vector<uint32_t> t = decode_table32(*d, out);
  const size_t bad = mismatches(*d, t);
  double err = 0;
  const State an = table_state(*d);
  err = max_err32(out, an);
  Tables& tb = g_tab[d->id];
  tb.gpu_mismatch = bad; tb.gpu_ms = ms; tb.gpu_err = err;
  tb.gpu_ok = pass && bad == 0;
  if (tb.gpu_ok) tb.gpu = std::move(t);
  return ",\"reason\":{\"kernel\":" + jquote(d->name) + ",\"mode\":\"table\",\"patterns\":" + std::to_string((size_t)1 << d->k) + ",\"mismatches\":" + std::to_string(bad) +
         ",\"installed\":" + (tb.gpu_ok ? "true" : "false") + "}";
}
}  // namespace qpu

namespace qr {
// ---------------------------------------------------------------- the report (op qpu.reason)
// arg (JSON, all optional): {"timings": true, "backend": "auto" | "cpu" | "webgpu", "passes": "all" | "conflicts,rule_bounds,...",
// "entities": 3 (the impact and what-if sample), "citations": 6, "golden": false (also run the golden set in the QPU space)}.
std::string report(const std::string& arg) {
  const std::string in = arg.empty() ? "{}" : arg;  // Parser keeps a reference: the text must outlive it
  Parser ap(in);
  J a = ap.all();
  if (!ap.ok || a.t != 'o') return "{\"error\":\"qpu.reason takes a JSON object\"}";
  const Mode caller = mode_now();
  const bool timings = a.at("timings").t != 'b' || a.at("timings").d != 0;
  const std::string want = a.at("backend").t == 's' ? a.at("backend").s : "auto";
  const bool want_gpu = want != "cpu";
  // One op, in the QPU space: its answer, whether the classical reasoner gives the same bytes, and what the QPU decided.
  if (a.at("op").t == 's') {
    const std::string op = a.at("op").s, oarg = a.at("arg").t == 's' ? a.at("arg").s : "";
    if (op.rfind("qpu.", 0) == 0) return "{\"error\":\"qpu.reason runs a reasoner op\"}";
    leave();
    const std::string c = reason_impl(op, oarg);
    const char* backend = enter(want_gpu);
    clear_seen();
    reset_stats();
    recording = true;
    const std::string qa = reason_impl(op, oarg);
    recording = false;
    std::string kc = "{";
    for (auto& d : defs()) if (calls[d.id].load()) kc += std::string(kc.size() > 1 ? "," : "") + jquote(d.name) + ":" + std::to_string(calls[d.id].load());
    const std::string guard = std::to_string(g_stats.guard.load()), path = std::to_string(g_stats.path.load());
    restore(caller);
    return "{\"op\":" + jquote(op) + ",\"arg\":" + jquote(oarg) + ",\"backend\":" + jquote(backend) + ",\"parity\":" + (c == qa ? "true" : "false") + ",\"decisions\":" + kc +
           "},\"products\":{\"guard\":" + guard + ",\"path\":" + path + "},\"answer\":" + qa + "}";
  }
  const size_t nent = a.at("entities").t == 'd' ? (size_t)std::max(0.0, a.at("entities").d) : 3, ncite = a.at("citations").t == 'd' ? (size_t)std::max(0.0, a.at("citations").d) : 6;
  const std::string only = a.at("passes").t == 's' ? a.at("passes").s : "all";
  auto ms = [&](double x) { return timings ? qpu::fnum(x) : std::string("null"); };
  auto err = [&](double x) { return timings ? qpu::enum_(x) : std::string(x <= qpu::kTolF64 ? "\"<=1e-11\"" : "\">1e-11\""); };

  // Kernels: synthesis, the table run (CPU f64 reference, fused, the GPU plan emulated in f32), decoded and checked.
  std::vector<std::string> kj;
  bool tables_exact = true, kernels_pass = true;
  for (auto& d : defs()) {
    const Synth& s = synth(d);
    qpu::Spec sp;
    sp.circuit = std::string("reason.") + d.name;
    sp.timings = timings;
    const std::string run = qpu::run_json(sp);
    qpu::Item it; it.c = circuit(d, true);
    const qpu::Plan plan = qpu::plan_of(it, true);
    const auto t0 = std::chrono::steady_clock::now();
    const qpu::State st = qpu::run_fused(plan);
    const double run_ms = qpu::ms_since(t0);
    std::vector<float> f32;
    qpu::emulate(qpu::encode({plan}), f32);
    const size_t bad64 = mismatches(d, decode_table(d, st)), bad32 = mismatches(d, decode_table32(d, f32.data()));
    tables_exact = tables_exact && !bad64 && !bad32;
    kernels_pass = kernels_pass && run.find("\"pass\":{\"f64\":true,\"f32\":true}") != std::string::npos;
    std::string in = "[", out = "[";
    int w = 0;
    for (size_t i = 0; i < d.in.size(); i++, w += d.in[i - 1].bits)
      in += std::string(i ? "," : "") + "{\"field\":" + jquote(d.in[i].name) + ",\"qubits\":" + (d.in[i].bits == 1 ? std::to_string(w) : "\"" + std::to_string(w) + "-" + std::to_string(w + d.in[i].bits - 1) + "\"") +
            ",\"from\":" + jquote(d.in[i].from) + "}";
    for (size_t i = 0; i < d.out.size(); i++, w += d.out[i - 1].bits)
      out += std::string(i ? "," : "") + "{\"field\":" + jquote(d.out[i].name) + ",\"qubits\":" + (d.out[i].bits == 1 ? std::to_string(w) : "\"" + std::to_string(w) + "-" + std::to_string(w + d.out[i].bits - 1) + "\"") +
             (d.out[i].from[0] ? ",\"values\":" + jquote(d.out[i].from) : std::string()) + "}";
    char pol[16];
    snprintf(pol, sizeof pol, "0x%x", s.pol);
    kj.push_back("{\"kernel\":" + jquote(d.name) + ",\"pass\":" + jquote(d.pass) + ",\"what\":" + jquote(d.what) + ",\"inputs\":" + in + "],\"outputs\":" + out +
                 "],\"qubits\":" + std::to_string(d.k + d.m) + ",\"monomials\":" + std::to_string(s.terms) + ",\"monomials_uncomplemented\":" + std::to_string(s.positive_terms) +
                 ",\"polarity\":\"" + pol + "\",\"table\":{\"patterns\":" + std::to_string((size_t)1 << d.k) + ",\"mismatches_f64\":" + std::to_string(bad64) +
                 ",\"mismatches_f32\":" + std::to_string(bad32) + ",\"run\":" + run + (timings ? ",\"ms\":{\"synthesis\":" + qpu::fnum(s.ms) + ",\"fused_run\":" + qpu::fnum(run_ms) + "}" : std::string()) +
                 "},\"gpu\":" + (g_tab[d.id].gpu_ok || g_tab[d.id].gpu_mismatch ? "{\"installed\":" + std::string(g_tab[d.id].gpu_ok ? "true" : "false") + ",\"mismatches\":" +
                 std::to_string(g_tab[d.id].gpu_mismatch) + ",\"ms\":" + ms(g_tab[d.id].gpu_ms) + ",\"max_abs_err\":" + (timings ? qpu::enum_(g_tab[d.id].gpu_err) : std::string("null")) + "}" : std::string("null")) + "}");
  }

  // Passes: classical and QPU answers, byte for byte.
  for (auto& l : g_live) l.clear();
  reset_stats();
  const char* backend = "cpu-fallback";
  std::vector<std::string> pj;
  size_t nops = 0, nagree = 0, npass = 0, npass_ok = 0;
  for (auto& p : passes(g_kb, nent)) {
    if (only != "all" && ("," + only + ",").find("," + std::string(p.name) + ",") == std::string::npos) continue;
    const PassRun r = run_pass(p, want_gpu, &backend);
    std::vector<std::string> diffs;
    size_t agree = 0;
    for (size_t i = 0; i < p.ops.size(); i++) { if (r.classical[i] == r.qpu[i]) agree++; else diffs.push_back(jquote(op_label(p.ops[i]))); }
    nops += p.ops.size(); nagree += agree; npass++; npass_ok += agree == p.ops.size();
    std::string kc = "{";
    bool first = true;
    for (auto& d : defs()) if (r.calls[d.id]) { kc += std::string(first ? "" : ",") + jquote(d.name) + ":" + std::to_string(r.calls[d.id]); first = false; }
    std::string ops = "[";
    for (size_t i = 0; i < p.ops.size(); i++) ops += std::string(i ? "," : "") + jquote(op_label(p.ops[i]));
    pj.push_back("{\"pass\":" + jquote(p.name) + ",\"title\":" + jquote(p.title) + ",\"ops\":" + ops + "],\"agree\":" + std::to_string(agree) + ",\"parity\":" +
                 (agree == p.ops.size() ? "true" : "false") + ",\"differ\":[" + join(diffs, ",") + "],\"decisions\":" + kc + "},\"products\":{\"guard\":" + std::to_string(r.guard) +
                 ",\"path\":" + std::to_string(r.path) + "},\"ms\":{\"classical\":" + ms(r.ms_c) + ",\"qpu\":" + ms(r.ms_q) + "}}");
  }

  // Batches: the live candidates' distinct patterns, one basis state each, on the fused CPU executor and the f32 plan.
  std::vector<std::string> bj;
  size_t bad_batch = 0;
  for (auto& d : defs()) {
    if (g_live[d.id].empty()) continue;
    auto its = batch_items(d);
    std::vector<qpu::Plan> plans;
    for (auto& it : its) plans.push_back(qpu::plan_of(it, true));
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<qpu::State> st;
    for (auto& pl : plans) st.push_back(qpu::run_fused(pl, false));
    const double run_ms = qpu::ms_since(t0);
    std::vector<float> f32;
    qpu::emulate(qpu::encode(plans), f32);
    const size_t N = (size_t)1 << (d.k + d.m);
    size_t bad = 0;
    double e64 = 0, e32 = 0;
    for (size_t i = 0; i < its.size(); i++) {
      bad += decode_one(d, its[i].start, [&](size_t j) { return std::abs(st[i][j]); }) != synth(d).truth[its[i].start];
      e64 = std::max(e64, qpu::max_err(st[i], its[i].analytic));
      e32 = std::max(e32, qpu::max_err32(&f32[i * N * 2], its[i].analytic));
    }
    bad_batch += bad;
    bj.push_back("{\"kernel\":" + jquote(d.name) + ",\"items\":" + std::to_string(its.size()) + ",\"qubits\":" + std::to_string(d.k + d.m) + ",\"mismatches\":" + std::to_string(bad) +
                 ",\"max_abs_err\":{\"f64\":" + err(e64) + ",\"f32\":" + (timings ? qpu::enum_(e32) : std::string(e32 <= qpu::kTolF32 ? "\"<=1e-5\"" : "\">1e-5\"")) + "},\"ms\":" + ms(run_ms) + "}");
  }

  // Findings in the QPU space, cited to their registers.
  enter(want_gpu);
  // (enter keeps the backend label of the passes' runs)
  std::vector<std::string> cj;
  size_t ncited = 0, nlinked = 0, nverified = 0, nnoent = 0;
  auto add = [&](const char* kind, const std::string& what, std::vector<const Fact*> sides, const std::string& extra) {
    std::string o = "{\"finding\":" + jquote(kind) + ",\"what\":" + q(what) + extra + ",\"cites\":[";
    for (size_t i = 0; i < sides.size(); i++) {
      Cited c = cite(*sides[i]);
      ncited++; nlinked += c.linked; nverified += c.verified; nnoent += c.no_entity;
      o += (i ? "," : "") + c.json;
    }
    cj.push_back(o + "]}");
  };
  const Scan& sc = scan(g_kb);
  size_t nc = 0;
  for (auto& c : sc.conflicts) {
    if (nc >= ncite / 2 + ncite % 2) break;
    if (!c.a || !c.b || !in_ws(g_kb, c.a->ctx)) continue;
    add("conflict", c.reason + ", " + c.type + ", " + conf_status(c), {c.a, c.b}, ",\"type\":" + q(c.type) + ",\"status\":" + q(conf_status(c)));
    nc++;
  }
  size_t nv = 0;
  for (auto& v : rule_violations(g_kb)) {
    if (nv >= ncite / 2) break;
    if (!in_ws(g_kb, v.rule->ctx)) continue;
    add("rule_violation", v.sq->text + " against \"" + v.rule->text + "\"", {v.rule, v.stmt}, ",\"certainty\":" + q(v.certainty) + ",\"allowed\":" + q(v.allowed + " " + num(v.rq->base) + " " + v.rq->base_unit));
    nv++;
  }
  leave();

  restore(caller);
  // Golden set in the QPU space (optional: it reloads the demo in a reasoner of its own).
  std::string golden = "null";
  if (a.at("golden").t == 'b' && a.at("golden").d != 0) {
    enter(want_gpu);
    const std::string gj = golden_json("");
    restore(caller);
    Parser gp(gj);
    J g = gp.all();
    golden = "{\"cases\":" + num(g.at("summary").at("cases").d) + ",\"passed\":" + num(g.at("summary").at("passed").d) + ",\"checks\":" + num(g.at("summary").at("checks").d) +
             ",\"checks_passed\":" + num(g.at("summary").at("checks_passed").d) + "}";
  }

  size_t beyond = 0;
  const auto gf = guard_facts(&beyond);
  std::string specs = "[";
  for (auto& d : defs()) specs += "\"{\\\"circuit\\\":\\\"reason." + std::string(d.name) + "\\\"}\",";
  for (auto& d : defs()) if (!g_live[d.id].empty()) specs += "\"{\\\"circuit\\\":\\\"reason." + std::string(d.name) + ".batch\\\"}\",";
  specs += gf.empty() ? std::string() : "\"{\\\"circuit\\\":\\\"reason.guard\\\"}\",";
  if (specs.size() > 1) specs.pop_back();
  specs += "]";
  std::string reasons;
  if (want == "webgpu" && !gpu_all()) {
    std::vector<std::string> miss;
    for (auto& d : defs()) if (!g_tab[d.id].gpu_ok) miss.push_back(d.name);
    reasons = ",\"backend_reason\":" + jquote("no checked GPU tables for " + join(miss, ", ") + ": the CPU's decoded tables are used");
  }
  const bool parity = nagree == nops;
  const double gerr = g_stats.guard_err.load(), perr = g_stats.path_err.load();
  return "{\"backend\":" + jquote(backend) + reasons + ",\"tables\":" + jquote(std::string(backend) == "webgpu" ? "decoded from the GPU's runs" : "decoded from the fused CPU executor's runs") +
         ",\"products\":\"amplitudes on the fused CPU executor (f64)\",\"workspace\":" + q(g_kb.active_ws) +
         ",\"parity\":{\"all\":" + (parity ? "true" : "false") + ",\"passes\":" + std::to_string(npass) + ",\"passes_agree\":" + std::to_string(npass_ok) + ",\"ops\":" + std::to_string(nops) +
         ",\"ops_agree\":" + std::to_string(nagree) + "},\"tables_exact\":" + (tables_exact ? "true" : "false") + ",\"kernels_within_tolerance\":" + (kernels_pass ? "true" : "false") +
         ",\"batches_exact\":" + (bad_batch ? "false" : "true") + ",\"passes\":[" + join(pj, ",") + "],\"kernels\":[" + join(kj, ",") + "],\"batches\":[" + join(bj, ",") + "]" +
         ",\"guard\":{\"products\":" + std::to_string(g_stats.guard.load()) + ",\"factors\":" + std::to_string(g_stats.guard_factors.load()) +
         ",\"max_qubits\":" + std::to_string(g_stats.max_wires.load()) + ",\"max_abs_err\":" + err(gerr) + ",\"within_tolerance\":" + (gerr <= qpu::kTolF64 ? "true" : "false") +
         ",\"rounded_differ\":" + std::to_string(g_stats.guard_round_diff.load()) + ",\"inherited_angle\":" + jquote(g_stats.inherited()) +
         ",\"gpu\":" + (g_guard_gpu.checked ? "{\"products\":" + std::to_string(g_guard_gpu.items) + ",\"max_abs_err\":" + (timings ? qpu::enum_(g_guard_gpu.err) : std::string(g_guard_gpu.err <= qpu::kTolF32 ? "\"<=1e-5\"" : "\">1e-5\"")) + ",\"ms\":" + ms(g_guard_gpu.ms) + "}" : std::string("null")) +
         ",\"gpu_batch\":" + std::to_string(gf.size()) + ",\"beyond_8_qubits\":" + std::to_string(beyond) + "}" +
         ",\"paths\":{\"products\":" + std::to_string(g_stats.path.load()) + ",\"hops\":" + std::to_string(g_stats.path_hops.load()) + ",\"max_abs_err\":" + err(perr) +
         ",\"within_tolerance\":" + (perr <= qpu::kTolF64 ? "true" : "false") + "}" +
         ",\"register\":{\"record_word\":" + word_layout() + ",\"kernel_inputs\":\"wires 0..k-1 the inputs in the order each kernel lists them, k..k+m-1 its outputs\"}" +
         ",\"provenance\":{\"cited\":" + std::to_string(ncited) + ",\"linked\":" + std::to_string(nlinked) + ",\"verified\":" + std::to_string(nverified) +
         ",\"all_verified\":" + (ncited && nverified == ncited ? "true" : "false") + ",\"no_entity\":" + std::to_string(nnoent) +
         ",\"held_verified\":" + (ncited && nverified + nnoent == ncited ? "true" : "false") + "},\"citations\":[" + join(cj, ",") + "],\"golden\":" + golden + ",\"gpu_specs\":" + specs + "}";
}
}  // namespace qr

// A .syn kernel's table as a circuit (syn.table): its fixed-polarity Reed–Muller form, chosen as the reasoner's kernels' are.
std::string syn_rm_json(const std::vector<uint32_t>& t, int k, int m) {
  size_t positive = 0, best = 0;
  const uint32_t pol = qr::polarity(t, k, m, positive, best);
  char p[16];
  snprintf(p, sizeof p, "0x%x", pol);
  return "{\"qubits\":" + std::to_string(k + m) + ",\"polarity\":\"" + p + "\",\"monomials\":" + std::to_string(best) + ",\"positive_monomials\":" + std::to_string(positive) + "}";
}

// syn.check's strategies (src/synlang.cpp): the tables one run reads, put in place and put back after. Each strategy's run is
// on a copy of the knowledge with no derived caches, so the main knowledge's own (and an engine session's) are left as they are.
qr::Mode g_syn_was;
// A program's own kernels (use reason, override): where its library's table is not src/reason.syn's, the qpu strategy reads
// the table decoded from the program kernel's own circuit (synthesized from its table), run on the fused CPU executor; made
// on first use in a check, dropped with the program's library (syn_strategy_forget).
std::vector<uint32_t> g_own[qr::NK];
bool own_kernel(const qr::Def& d) {
  if (!qr::active || !qr::active->t[d.id] || !qr::builtin().t[d.id]) return false;
  return qr::active->tab[d.id] != qr::builtin().tab[d.id];
}
const std::vector<uint32_t>& own_table(const qr::Def& d) {
  if (g_own[d.id].empty()) {
    qpu::Item it;
    it.c = qr::circuit_of(d, qr::make_synth(d, qr::active->t[d.id]), true);
    it.c.name += ".program";
    g_own[d.id] = qr::decode_table(d, qpu::run_fused(qpu::plan_of(it, true)));
  }
  return g_own[d.id];
}
void syn_strategy_forget() { for (auto& t : g_own) t.clear(); }
std::string syn_strategy(const std::string& s) {
  g_syn_was = qr::mode_now();
  if (s == "classical") { for (auto& t : qr::table) t = nullptr; qr::amp = false; return ""; }
  if (s != "qpu" && s != "webgpu") return "unknown strategy " + s + " (classical, qpu or webgpu)";
  for (auto& d : qr::defs())
    if (s == "webgpu" && own_kernel(d)) return std::string("the program overrides kernel ") + d.name + ", and the GPU's tables are src/reason.syn's: qpu runs the program's circuit";
  if (s == "webgpu" && !qr::gpu_all()) return "the GPU's decision tables are not installed: run Reasoning in the QPU space with WebGPU first";
  for (auto& d : qr::defs()) qr::table[d.id] = s == "webgpu" ? qr::g_tab[d.id].gpu.data() : own_kernel(d) ? own_table(d).data() : qr::cpu_table(d).data();
  qr::amp = true;
  return "";
}
void syn_strategy_end() { for (int k = 0; k < qr::NK; k++) qr::table[k] = g_syn_was.t[k]; qr::amp = g_syn_was.amp; }
// The kernels' table specs the page runs on the GPU to install the webgpu strategy's tables (as qpu.reason's gpu_specs).
std::string syn_gpu_specs() {
  std::vector<std::string> v;
  for (auto& d : qr::defs()) v.push_back(jquote("{\"circuit\":\"reason." + std::string(d.name) + "\"}"));
  return "[" + join(v, ",") + "]";
}
}  // namespace
