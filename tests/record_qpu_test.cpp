// A record's analysis and its codec pieces (src/record.cpp), and the QPU (src/qpu.cpp). Records: SHA-1 and git blob ids,
// exact decimals, and a record's analysis (provenance with the bounds' own lexemes, the signed multivector). The QPU:
// circuits on 2^n = exp(n ln 2) with exact angles, fused plans equal to the gate-by-gate reference, the GPU plan and its f32
// emulation, and runs that never touch the exact parameters. Included by tests/run.cpp.
namespace record_qpu_test {
using namespace check;

// A record with two rule bounds ("300" ms and "0.3" %), a denial and two relations, one of them denied.
const char* kRecordText =
    "Date: 2025-01-10\nLatency of Checkout Service must stay under 300 ms.\nError rate of Checkout Service must not exceed 0.3%.\n"
    "Ledger DB does not depend on Billing App.\nCheckout Service depends on Ledger DB.\n";

// xorshift64: the same circuits in every build.
struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ULL + 1) {}
  uint64_t next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
  int below(int n) { return (int)(next() % (uint64_t)n); }
};
// The demo's versions ingested into the reasoner (as the page's demo does).
std::string ingest_demo() {
  reason_impl("reset", "");
  for (auto& s : demo_ingest()) reason_impl(s[0], s[1] + "\t" + s[2] + "\t" + s[3] + "\t" + s[4]);
  return "";
}
// A multivector's terms as text: each coefficient and its blade (e0^e2), in mask order.
std::string terms_text(const std::vector<rec::Term>& terms) {
  std::string o;
  for (auto& t : terms) {
    std::string c = rec::dec_str(t.c), blade;
    const bool neg = c[0] == '-';
    if (neg) c = c.substr(1);
    for (int i = 0; i < 64; i++) if (t.mask >> i & 1) blade += (blade.empty() ? "e" : "^e") + std::to_string(i);
    o += o.empty() ? (neg ? "-" : "") : (neg ? " - " : " + ");
    o += t.mask ? (c == "1" ? "" : c + "*") + blade : c;
  }
  return o.empty() ? "0" : o;
}
// Every gate kind, with exact angles π·(p/q)·exp(k ln 2) (and Ry's 2·acos(exp(−α ln 2))), on n wires.
qpu::Circuit random_circuit(int n, int gates, uint64_t seed) {
  Rng r(seed);
  qpu::Circuit c;
  c.name = "random"; c.n = n; c.params = "{\"seed\":" + std::to_string(seed) + "}";
  for (int i = 0; i < gates; i++) {
    qpu::Gate g;
    g.k = (qpu::GK)r.below(16);
    if (n == 1 && (g.k == qpu::CP || g.k == qpu::CZ || g.k == qpu::CX || g.k == qpu::SWAP)) g.k = qpu::H;  // two wires needed
    g.q = r.below(n);
    g.a = qpu::pi_pow2({(int64_t)r.below(41) - 20, 1 + r.below(7)}, r.below(11) - 5);
    if (g.k == qpu::RY && r.below(2)) { g.a = qpu::Angle(); g.a.kind = 'a'; g.a.p = 1 + r.below(6); g.a.q = 1 + r.below(4); }
    if (g.k == qpu::CP || g.k == qpu::CZ || g.k == qpu::CX || g.k == qpu::SWAP) do g.r = r.below(n); while (g.r == g.q);
    if (g.k == qpu::MCP) { g.mask = 0; for (int k = 0, m = 1 + r.below(3); k < m; k++) g.mask |= 1ULL << r.below(n); }
    c.g.push_back(g);
  }
  return c;
}
bool same_m2(const qpu::M2& a, const qpu::M2& b, double sign) {
  return std::abs(a.a - sign * b.a) < 1e-12 && std::abs(a.b - sign * b.b) < 1e-12 && std::abs(a.c - sign * b.c) < 1e-12 && std::abs(a.d - sign * b.d) < 1e-12;
}

// ---------------------------------------------------------------- records
TEST("record: SHA-1 and git blob ids: the standard vectors, every padding boundary, and git's own ids") {
  EQS(rec::sha1_hex(""), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
  EQS(rec::sha1_hex("abc"), "a9993e364706816aba3e25717850c26c9cd0d89d");
  EQS(rec::sha1_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
  const std::pair<int, const char*> pads[] = {{55, "c1c8bbdc22796e28c0e15163d20899b65621d65a"}, {56, "c2db330f6083854c99d4b5bfb6e8f29f201be699"},
      {63, "03f09f5b158a7a8cdad920bddc29b81c18a551f5"}, {64, "0098ba824b5c16427bd7a1122a5a442a25ec644d"}, {65, "11655326c708d70319be2610e8a57d9a5b959d3b"},
      {119, "ee971065aaa017e0632a8ca6c77bb3bf8b1dfc56"}, {120, "f34c1488385346a55709ba056ddd08280dd4c6d6"}, {1000000, "34aa973cd4c4daa4f61eeb2bdbad27316534016f"}};
  for (auto& p : pads) EQS(rec::sha1_hex(std::string((size_t)p.first, 'a')), p.second, std::to_string(p.first) + " bytes");
  // `git hash-object`: sha1("blob <size>\0" + bytes).
  EQS(rec::git_blob_id(""), "e69de29bb2d1d6434b8b29ae775ad8c2e48c5391");
  EQS(rec::git_blob_id("hello\n"), "ce013625030ba8dba906f756967f9e9ca394464a");
}

TEST("record: exact decimals: lexemes in and out, exact sums, overflow reported rather than rounded") {
  auto d = [](const std::string& s) { rec::Dec x; OK(rec::dec_parse(s, x), s); return x; };
  for (auto s : {"0", "300", "0.3", "-0.5", "1.25", "0.001", "123456789012345678", "-7e-30"}) EQS(rec::dec_str(d(s)), s);
  EQS(rec::dec_str(d("3e2")), "300"); EQS(rec::dec_str(d("1.50")), "1.5"); EQS(rec::dec_str(d("-0")), "0"); EQS(rec::dec_str(d("0.0300")), "0.03");
  rec::Dec s;
  OK(rec::dec_add(d("0.1"), d("0.2"), s)); EQS(rec::dec_str(s), "0.3");  // not 0.30000000000000004
  OK(rec::dec_add(d("300"), rec::dec_neg(d("300")), s)); EQS(rec::dec_str(s), "0");
  OK(rec::dec_add(d("1e10"), d("1e-8"), s)); EQS(rec::dec_str(s), "10000000000.00000001");  // 19 digits: fits
  OK(!rec::dec_add(d("1e20"), d("1e-20"), s));  // 41 digits do not fit 64 bits: reported, and the larger kept
  rec::Dec bad;
  for (auto s : {"", "abc", "1.2.3", "1e", "--1"}) OK(!rec::dec_parse(s, bad), s);
}

TEST("record: a record's analysis: provenance with the bounds' own lexemes, signed blades for denials and relations") {
  const std::string rec = analyze_impl(kRecordText, "demo/x");
  const rec::Analysis c = rec::analysis_of(rec);
  OK(c.structured); EQS(c.source, "demo/x"); EQS(c.workspace, "main");
  std::vector<std::string> bounds, polarity;
  for (auto& p : c.prov) {
    for (auto& b : p.bounds) bounds.push_back(b.cmp + " " + b.value + " " + b.unit + " = " + b.base + " " + b.base_unit);
    polarity.push_back(p.section + " " + p.polarity + " " + p.modality);
    OK(!p.line.empty() && !p.offset.empty() && !p.length.empty(), p.id);
  }
  EQ(jstrs(bounds), "['< 300 ms = 0.3 s', '<= 0.3 % = 0.3 %']");  // "300" and "0.3" as written, never 300.0 or 0.299999...
  EQ(jstrs(polarity), "['claims positive rule', 'claims positive rule', 'claims negative observed', 'claims positive observed', "
                      "'relationships negative observed', 'relationships positive observed']");
  // Basis e0, billing-app, checkout-service, ledger-database. Checkout Service: two rules and a claim (0.8 each; the rules
  // also on e0^e2); the denied relation ledger → billing is −(e3^e1) = +e1^e3; checkout → ledger is e2^e3.
  EQ(jstrs(c.mv.basis), "['e0', 'billing-app', 'checkout-service', 'ledger-database']");
  EQS(terms_text(c.mv.terms), "1 - 0.8*e1 + 2.4*e2 + 1.6*e0^e2 + e1^e3 + e2^e3");
  EQN(c.mv.inexact, 0); EQN(c.mv.truncated, 0);
}

// ---------------------------------------------------------------- the QPU
TEST("qpu: exp(k ln 2) is 2^k to rounding; exact angles reduce exactly; rotations have period 4 pi, phases 2 pi") {
  for (int k = -60; k <= 60; k++) OK(std::fabs(std::exp(k * qpu::kLn2) / std::ldexp(1.0, k) - 1) <= 2e-14, std::to_string(k));
  const double pi = qpu::kPi;
  EQN(qpu::pi_pow2({3, 1}, 0).reduced(1), pi); EQN(qpu::pi_pow2({3, 1}, 0).reduced(2), -pi);
  EQN(qpu::pi_pow2({45, 1}, -3).reduced(1), -0.375 * pi);  // 45π/8 = 5.625π → −0.375π
  EQS(qpu::pi_pow2({45, 1}, -3).exact(), "pi*45*exp(-3*ln2)");
  // π·2^60 is 0 mod 2π exactly; the float π·2^60 is not (its ulp is 512).
  const qpu::Angle big = qpu::pi_pow2({1, 1}, 60);
  EQN(big.reduced(1), 0); OK(std::fabs(std::remainder(big.value(), 2 * pi)) > 1e-3);
  // π·(1/3)·10^-1 (a blade coefficient 0.1/3 as written) and an acos angle.
  qpu::Angle dec; dec.p = 1; dec.q = 3; dec.k10 = -1;
  EQS(dec.exact(), "pi*1/3*1e-1"); OK(std::fabs(dec.reduced() - pi / 30) < 1e-15);
  qpu::Angle ac; ac.kind = 'a'; ac.p = 3; ac.q = 2;
  EQS(ac.exact(), "2*acos(exp(-(3/2)*ln2))"); OK(std::fabs(std::cos(ac.value() / 2) - std::pow(2.0, -1.5)) < 1e-15);
  for (auto k : {qpu::RX, qpu::RY, qpu::RZ, qpu::P}) {
    const qpu::M2 m0 = qpu::matrix(qpu::GA(k, 0, qpu::pi_pow2({1, 3}, 0))), m2 = qpu::matrix(qpu::GA(k, 0, qpu::pi_pow2({7, 3}, 0))),
                  m4 = qpu::matrix(qpu::GA(k, 0, qpu::pi_pow2({13, 3}, 0)));
    OK(same_m2(m4, m0, 1), qpu::kGateNames[k]);
    OK(same_m2(m2, m0, k == qpu::P ? 1 : -1), qpu::kGateNames[k]);  // R(θ + 2π) = −R(θ); P(θ + 2π) = P(θ)
  }
}

TEST("qpu: random circuits of every gate: fused and unfused plans equal the gate-by-gate reference (f64), the GPU plan's f32 emulation within 1e-5") {
  for (int n : {1, 3, 5, 8, 9, 11}) {
    std::vector<qpu::Plan> batch;
    std::vector<qpu::State> refs;
    for (uint64_t seed = 1; seed <= 4; seed++) {
      const qpu::Circuit c = random_circuit(n, 80, seed * 1009 + n);
      const std::string why = "n " + std::to_string(n) + " seed " + std::to_string(seed);
      const qpu::State ref = qpu::run_ref(c);
      double norm = 0;
      for (auto& v : ref) norm += std::norm(v);
      OK(std::fabs(norm - 1) < 1e-12, why);
      const qpu::Plan fused = qpu::compile(c, true), unfused = qpu::compile(c, false);
      OK(fused.steps.size() <= unfused.steps.size(), why);
      OK(qpu::max_err(qpu::run_fused(fused), ref) <= 1e-11, why + ": fused");
      OK(qpu::max_err(qpu::run_fused(unfused), ref) <= 1e-11, why + ": unfused");
      for (int tb : {1, 3}) OK(qpu::max_err(qpu::run_fused(qpu::compile(c, true, tb)), ref) <= 1e-11, why + ": tile bits " + std::to_string(tb));
      std::vector<float> f;
      OK(qpu::emulate(qpu::encode({fused}), f), why);
      OK(qpu::max_err32(f.data(), ref) <= 1e-5, why + ": f32 " + std::to_string(qpu::max_err32(f.data(), ref)));
      batch.push_back(fused);
      refs.push_back(ref);
    }
    // One batched plan: every item comes out as its own circuit.
    std::vector<float> f;
    OK(qpu::emulate(qpu::encode(batch), f));
    const size_t N = (size_t)1 << n;
    EQN(f.size(), batch.size() * N * 2);
    for (size_t i = 0; i < batch.size(); i++) OK(qpu::max_err32(&f[i * N * 2], refs[i]) <= 1e-5, "batch item " + std::to_string(i));
  }
}

TEST("qpu: fusion: a wire's 2x2 gates make one pass, commuting phases one diagonal pass, low wires one shared-memory tile") {
  qpu::Circuit u;
  u.n = 10; u.params = "{}";
  for (auto k : {qpu::H, qpu::T, qpu::H, qpu::S, qpu::RX}) u.g.push_back(qpu::GA(k, 9, qpu::pi_pow2({1, 1}, -2)));
  qpu::Plan p = qpu::compile(u, true);
  EQN(p.raw_gates, 5); EQN(p.steps.size(), 1); EQN(p.steps[0].kind, 1);
  EQN(qpu::compile(u, false).steps.size(), 5);
  OK(qpu::max_err(qpu::run_fused(p), qpu::run_ref(u)) <= 1e-12);
  // Diagonal gates commute: phases, controlled phases, CZ, T, Z, multi-controlled phases and Rz on any wires, one pass.
  qpu::Circuit d;
  d.n = 10; d.params = "{}";
  auto two = [](qpu::GK k, int q, int r, qpu::Angle a) { qpu::Gate g = qpu::GA(k, q, a); g.r = r; return g; };
  qpu::Gate mcp = qpu::GA(qpu::MCP, 0, qpu::pi_pow2({5, 1}, -4));
  mcp.mask = (1 << 1) | (1 << 4) | (1 << 9);
  d.g = {qpu::GA(qpu::P, 9, qpu::pi_pow2({45, 1}, -3)), two(qpu::CP, 9, 3, qpu::pi_pow2({-1, 1}, -6)), mcp, two(qpu::CZ, 1, 2, {}), qpu::G1(qpu::T, 2),
         qpu::G1(qpu::Z, 5), qpu::GA(qpu::RZ, 8, qpu::pi_pow2({683, 2}, -7)), qpu::GA(qpu::P, 9, qpu::pi_pow2({3, 1}, -3))};
  p = qpu::compile(d, true);
  EQN(p.raw_gates, 8); EQN(p.steps.size(), 1); EQN(p.steps[0].kind, 2);
  EQN(p.steps[0].terms.size(), 6);  // the two phases on wire 9 add up: π·(45 + 3)/8 = 6π ≡ 0, so wire 9 drops out
  OK(qpu::max_err(qpu::run_fused(p), qpu::run_ref(d)) <= 1e-12);
  // The 2^n = exp(n ln 2) phase circuit on 6 qubits: 33 gates, every wire below the tile size: one tile.
  p = qpu::compile(qpu::pow2_phase(6, {45, 1}, false), true);
  EQN(p.raw_gates, 33); EQN(p.steps.size(), 1); EQN(p.steps[0].kind, 3); EQN(p.tiled, p.steps[0].sub.size());
  // On 12 qubits the high wires stay their own passes and the rest tile.
  p = qpu::compile(qpu::pow2_phase(12, {1365, 1}, false), true);
  OK(p.tiles >= 1 && p.steps.size() * 4 < p.raw_gates, std::to_string(p.steps.size()) + " steps for " + std::to_string(p.raw_gates));
  for (auto& s : p.steps) if (s.kind == 1) OK(s.q >= 8);
}

TEST("qpu: the GPU plan's header and records, the WGSL kernel, and exact parameters no run can change") {
  const qpu::Plan p = qpu::compile(qpu::pow2_phase(6, {45, 1}, false), true);
  const std::string enc = qpu::encode({p, p});
  std::vector<uint32_t> w(enc.size() / 4);
  memcpy(w.data(), enc.data(), w.size() * 4);
  EQN(w[0], 0x4E4C5051u); EQN(w[1], 1); EQN(w[2], 6); EQN(w[3], 2); EQN(w[4], p.steps.size() + 1); EQN(w[8], 6); EQN(w[9], 128);
  EQN(w[10], 64); EQN(w[11] - w[10], 2 * (p.steps.size() + 1) * 16); EQN(w[15], enc.size());
  EQN(w[w[10] / 4], 4); EQN(w[w[10] / 4 + 4], 3);  // INIT, then the tile
  // The kernel's uniform block is in the plan: a 256-byte slot per step index, {step, n, S, batch}.
  const size_t slots = p.steps.size() + 1;
  EQN(w[15] - w[14], slots * 256);
  for (size_t st = 0; st < slots; st++) {
    const uint32_t* slot = &w[w[14] / 4 + st * 64];
    EQ(arr({number(slot[0]), number(slot[1]), number(slot[2]), number(slot[3]), number(slot[4])}), "[" + std::to_string(st) + ", 6, " + std::to_string(slots) + ", 2, 0]");
  }
  const std::string k = qpu::wgsl();
  for (auto s : {"@compute @workgroup_size(128)", "var<workgroup> tile: array<vec2<f32>, 256>", "workgroupUniformLoad(&cur)", "workgroupBarrier()",
                 "fn sincos(", "var<uniform> P: Params"})
    OK(contains(k, s), s);
  EQS(S(parse(reason_impl("qpu.wgsl", "")), "wgsl"), k);
  // A program's source circuit: its parameters carry the register's id, its source's SHA-1 and its blades' coefficients as
  // written; runs change neither them nor the program.
  J env = parse(reason_impl("synprog.compile", std::string("{\"source\":\"text\",\"ref\":\"demo/x\",\"text\":") + jquote(kRecordText) + ",\"branches\":false}"));
  OK(!has(env, "error"));
  const std::string wire = syn::resident().wire;
  qpu::Circuit cc;
  std::string reg_id;
  for (auto& kv : syn::resident().head) {
    syn::ItemCircuit ic;
    if (!syn::circuit_of(kv.first, kv.second, 10, ic) || ic.kind != "source") continue;
    cc = ic.c[0];
    const auto& h = kv.second.ops[0];
    reg_id = syn::register_id(h.s[1], h.n[1], h.s[2], h.s[0], h.s[3]);
  }
  OK(!reg_id.empty());
  const std::string ex = qpu::exact_json(cc);
  for (auto s : {reg_id, rec::sha1_hex(kRecordText), std::string("\"source_id\":\"demo/x\""), std::string("\"pi*-8*1e-1\"")})
    OK(contains(ex, s), s + " in " + ex);
  qpu::run_ref(cc);
  qpu::run_fused(qpu::compile(cc, true));
  std::vector<float> f;
  qpu::emulate(qpu::encode({qpu::compile(cc, true)}), f);
  EQS(qpu::exact_json(cc), ex); OK(syn::resident().wire == wire);
  OK(qpu::max_err(qpu::run_ref(cc), qpu::analytic_walsh(cc)) <= 1e-11);
}

TEST("qpu: runs are deterministic: parallel, serial and caller-only gives the same bits; the exact report repeats") {
  const qpu::Plan p = qpu::compile(random_circuit(12, 120, 7), true);
  const qpu::State a = qpu::run_fused(p, true), b = qpu::run_fused(p, false);
  actor::inline_only() = true;
  const qpu::State c = qpu::run_fused(p, true);
  actor::inline_only() = false;
  OK(a == b); OK(a == c);
  // The f32 emulation runs as actor kernels too (items, then pairs, amplitudes or tiles): the same bits however it is split.
  const std::string batch = qpu::encode({p, qpu::compile(random_circuit(12, 120, 8), true), p});
  std::vector<float> f1, f2;
  qpu::emulate(batch, f1);
  actor::inline_only() = true;
  qpu::emulate(batch, f2);
  actor::inline_only() = false;
  OK(f1 == f2);
  const size_t N = (size_t)1 << 12;
  OK(std::equal(f1.begin(), f1.begin() + 2 * N, f1.begin() + 4 * N));  // items 0 and 2 are the same circuit
  const std::string spec = "{\"circuit\":\"pow2_phase\",\"n\":10,\"alpha\":\"341/2\",\"batch\":4,\"timings\":false}";
  const std::string r = reason_impl("qpu.run", spec);
  EQS(reason_impl("qpu.run", spec), r);
  J j = parse(r);
  OK(!has(j, "ms") && !has(j, "max_abs_err")); EQJ(at(j, "exact_params_intact"), boolean(true)); EQN(D(j, "batch"), 4);
  J t = parse(reason_impl("qpu.run", "{\"circuit\":\"pow2_phase\",\"n\":6,\"alpha\":\"5\"}"));
  OK(has(t, "ms.fused") && has(t, "max_abs_err.f32_vs_reference") && has(t, "circuits_per_s.fused"));
}

TEST("qpu: the circuits agree with their analytic results; the suite passes in f64 and f32; bad specs are refused") {
  // An integer α reads out as the basis state α mod 2^n, with probability 1.
  for (int a : {0, 1, 45, 63, 64, 100}) {
    J r = parse(reason_impl("qpu.run", "{\"circuit\":\"pow2_phase\",\"n\":6,\"alpha\":\"" + std::to_string(a) + "\",\"timings\":false}"));
    EQN(D(r, "peak"), a % 64, std::to_string(a)); EQN(D(r, "peak_probability"), 1, std::to_string(a));
    EQ(arr({at(r, "pass.f64"), at(r, "pass.f32")}), "[true, true]", std::to_string(a));
  }
  // Rz carries the same probabilities with a global phase the analytic result predicts.
  J rz = parse(reason_impl("qpu.run", "{\"circuit\":\"pow2_phase_rz\",\"n\":6,\"alpha\":\"45\",\"timings\":false}"));
  EQN(D(rz, "peak"), 45); EQ(arr({at(rz, "pass.f64"), at(rz, "pass.f32")}), "[true, true]");
  // The ancilla's P(0) is exp(−2α ln 2) = 2^(−2α).
  for (auto a : {"1/2", "3/2", "3", "5/4"}) {
    J r = parse(reason_impl("qpu.run", std::string("{\"circuit\":\"pow2_scale\",\"n\":6,\"alpha\":\"") + a + "\"}"));
    qpu::Rat q;
    qpu::rparse(a, q);
    OK(std::fabs(D(r, "p_ancilla0") - std::pow(2.0, -2.0 * q.p / q.q)) < 1e-3 * std::pow(2.0, -2.0 * q.p / q.q), a);
    EQ(arr({at(r, "pass.f64"), at(r, "pass.f32")}), "[true, true]", a);
  }
  // The benchmark suite: every run within tolerance, fused below unfused, analytic errors within the spec's bounds.
  J b = parse(reason_impl("qpu.bench", ""));
  EQN(at(b, "runs").a.size(), qpu::suite().size());
  for (auto& r : at(b, "runs").a) {
    const std::string c = S(r, "circuit");
    EQ(arr({at(r, "pass.f64"), at(r, "pass.f32")}), "[true, true]", c);
    OK(D(r, "fused_steps") < D(r, "unfused_steps"), c);
    OK(D(r, "max_abs_err.fused_vs_analytic") <= 1e-11 && D(r, "max_abs_err.f32_vs_analytic") <= 1e-5, c);
    EQJ(at(r, "exact_params_intact"), boolean(true), c);
  }
  for (auto bad : {"{\"circuit\":\"nope\"}", "{\"n\":21}", "{\"n\":0}", "{\"alpha\":\"x\"}", "not json"}) OK(has(parse(reason_impl("qpu.run", bad)), "error"), bad);
  J g = parse(reason_impl("qpu.gates", "{\"circuit\":\"pow2_phase\",\"n\":3,\"alpha\":\"5\"}"));
  EQS(S(g, "gates.3.gate"), "p"); EQS(S(g, "gates.4.angle"), "pi*5*exp(-1*ln2)"); EQS(S(g, "gates.7.angle"), "pi*-1*exp(-1*ln2)");
}

}  // namespace record_qpu_test
