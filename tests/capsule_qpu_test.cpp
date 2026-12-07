// Capsules (src/capsule.cpp) and the QPU (src/qpu.cpp). Capsules: the codec's parts (SHA-1, exact decimals, the elliptic
// multivector), byte-exact round trips, tamper detection and rehydration into the reasoner (main, fork, counterfactual).
// The QPU: circuits on 2^n = exp(n ln 2) with exact angles, fused plans equal to the gate-by-gate reference, the GPU plan and
// its f32 emulation, and runs that never touch the exact parameters. Included by tests/run.cpp.
namespace capsule_qpu_test {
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
cap::Term term(uint64_t mask, const std::string& c) { cap::Term t; t.mask = mask; cap::dec_parse(c, t.c); return t; }
std::vector<cap::Term> random_mv(Rng& r) {
  const char* cs[] = {"1", "-1", "0.5", "-0.25", "2", "0.8", "-1.6", "3"};
  std::map<uint64_t, cap::Dec> m;
  for (int i = 0, n = 1 + r.below(5); i < n; i++) { cap::Dec d; cap::dec_parse(cs[r.below(8)], d); m[(uint64_t)r.below(32)] = d; }
  return cap::collect(m);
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
std::string ingest_demo() {
  reason_impl("reset", "");
  for (auto& s : demo_ingest()) reason_impl(s[0], s[1] + "\t" + s[2] + "\t" + s[3] + "\t" + s[4]);
  return "";
}

// ---------------------------------------------------------------- capsules
TEST("capsule: SHA-1 and git blob ids: the standard vectors, every padding boundary, and git's own ids") {
  EQS(cap::sha1_hex(""), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
  EQS(cap::sha1_hex("abc"), "a9993e364706816aba3e25717850c26c9cd0d89d");
  EQS(cap::sha1_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
  const std::pair<int, const char*> pads[] = {{55, "c1c8bbdc22796e28c0e15163d20899b65621d65a"}, {56, "c2db330f6083854c99d4b5bfb6e8f29f201be699"},
      {63, "03f09f5b158a7a8cdad920bddc29b81c18a551f5"}, {64, "0098ba824b5c16427bd7a1122a5a442a25ec644d"}, {65, "11655326c708d70319be2610e8a57d9a5b959d3b"},
      {119, "ee971065aaa017e0632a8ca6c77bb3bf8b1dfc56"}, {120, "f34c1488385346a55709ba056ddd08280dd4c6d6"}, {1000000, "34aa973cd4c4daa4f61eeb2bdbad27316534016f"}};
  for (auto& p : pads) EQS(cap::sha1_hex(std::string((size_t)p.first, 'a')), p.second, std::to_string(p.first) + " bytes");
  // `git hash-object`: sha1("blob <size>\0" + bytes).
  EQS(cap::git_blob_id(""), "e69de29bb2d1d6434b8b29ae775ad8c2e48c5391");
  EQS(cap::git_blob_id("hello\n"), "ce013625030ba8dba906f756967f9e9ca394464a");
}

TEST("capsule: exact decimals: lexemes in and out, exact sums and products, overflow reported rather than rounded") {
  auto d = [](const std::string& s) { cap::Dec x; OK(cap::dec_parse(s, x), s); return x; };
  for (auto s : {"0", "300", "0.3", "-0.5", "1.25", "0.001", "123456789012345678", "-7e-30"}) EQS(cap::dec_str(d(s)), s);
  EQS(cap::dec_str(d("3e2")), "300"); EQS(cap::dec_str(d("1.50")), "1.5"); EQS(cap::dec_str(d("-0")), "0"); EQS(cap::dec_str(d("0.0300")), "0.03");
  cap::Dec s;
  OK(cap::dec_add(d("0.1"), d("0.2"), s)); EQS(cap::dec_str(s), "0.3");  // not 0.30000000000000004
  OK(cap::dec_mul(d("0.3"), d("0.3"), s)); EQS(cap::dec_str(s), "0.09");
  OK(cap::dec_add(d("300"), cap::dec_neg(d("300")), s)); EQS(cap::dec_str(s), "0");
  OK(cap::dec_add(d("1e10"), d("1e-8"), s)); EQS(cap::dec_str(s), "10000000000.00000001");  // 19 digits: fits
  OK(!cap::dec_add(d("1e20"), d("1e-20"), s));  // 41 digits do not fit 64 bits: reported, and the larger kept
  OK(!cap::dec_mul(d("123456789012345678"), d("123456789012345678"), s));  // 35 digits: reported as inexact
  cap::Dec bad;
  for (auto s : {"", "abc", "1.2.3", "1e", "--1"}) OK(!cap::dec_parse(s, bad), s);
}

TEST("capsule: the multivector: elliptic (e_i e_i = +1), reordering signs, an exact associative product, norms as sums of squares") {
  int inexact = 0;
  auto prod = [&](std::vector<cap::Term> a, std::vector<cap::Term> b, bool outer = false) { return cap::mv_text(cap::product(a, b, inexact, outer)); };
  EQS(prod({term(2, "1")}, {term(2, "1")}), "1");             // e1 e1 = +1: no null vector, no point at infinity
  EQS(prod({term(2, "1")}, {term(4, "1")}), "e1^e2");
  EQS(prod({term(4, "1")}, {term(2, "1")}), "-e1^e2");        // e2 e1 = −e1 e2
  EQS(prod({term(6, "1")}, {term(6, "1")}), "-1");            // (e1^e2)² = −1
  EQS(prod({term(1, "1")}, {term(3, "1")}), "e1");            // e0 (e0^e1) = e1
  EQS(prod({term(2, "1")}, {term(2, "1")}, true), "0");       // e1 ∧ e1 = 0
  EQS(prod({term(2, "0.5")}, {term(4, "0.3")}, true), "0.15*e1^e2");
  Rng r(11);
  for (int i = 0; i < 200; i++) {
    auto A = random_mv(r), B = random_mv(r), C = random_mv(r);
    EQS(cap::mv_text(cap::product(cap::product(A, B, inexact), C, inexact)), cap::mv_text(cap::product(A, cap::product(B, C, inexact), inexact)));
    // <A ~A>_0 = Σ c²: the scalar part of A times its reverse is the norm, never negative.
    const auto sq = cap::product(A, cap::reverse(A), inexact);
    const cap::Dec n2 = cap::norm2(A, inexact);
    EQS(sq.empty() || sq[0].mask ? std::string("0") : cap::dec_str(sq[0].c), cap::dec_str(n2));
    OK(n2.m >= 0);
  }
  EQN(inexact, 0);
}

TEST("capsule: a record's capsule: ids from the bytes, provenance with the bounds' own lexemes, signed blades for denials and relations") {
  const std::string rec = analyze_impl(kRecordText, "demo/x");
  const cap::Capsule c = cap::build("c1", 100, rec);
  OK(c.structured); EQS(c.source, "demo/x"); EQS(c.workspace, "main"); EQS(c.commit, "c1");
  EQS(c.record_id, cap::git_blob_id(rec));
  EQS(c.id, cap::sha1_hex("capsule\nc1\n100\nmain\ndemo/x\n" + c.record_id).substr(0, 16));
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
  // also on e0^e2); Ledger DB: the denial (−0.8) and the claim (+0.8) cancel; the denied relation ledger → billing is
  // −(e3^e1) = +e1^e3; checkout → ledger is e2^e3.
  EQ(jstrs(c.mv.basis), "['e0', 'billing-app', 'checkout-service', 'ledger-database']");
  EQS(cap::mv_text(c.mv.terms), "1 - 0.8*e1 + 2.4*e2 + 1.6*e0^e2 + e1^e3 + e2^e3");
  J mv = parse(reason_impl("capsule.mv", rec));
  EQS(S(mv, "multivector.signature"), "elliptic"); EQS(S(mv, "multivector.norm2"), "11.96"); EQN(D(mv, "inexact"), 0);
}

TEST("capsule: JSON and wire round trips are byte-exact for every demo version and any bytes; tampering is caught") {
  auto vs = cap::demo_versions();
  EQN(vs.size(), 16);
  vs.push_back({"c-spaced", 5, "{ \"spaced\": [1, 2] }"});      // JSON, not compact: travels as raw bytes
  vs.push_back({"c-raw", 6, std::string("not json\nat all\x01\xff", 17)});
  vs.push_back({"c-empty", 7, ""});
  size_t record = 0, wire = 0;
  for (auto& v : vs) {
    const cap::Capsule c = cap::build(v.commit, v.time, v.record);
    const std::string js = cap::to_json(c), w = cap::to_wire(c);
    cap::Capsule a, b;
    std::string why;
    OK(cap::verify_json(js, a, why), v.commit + ": " + why);
    OK(cap::verify_wire(w, b, why), v.commit + ": " + why);
    EQS(a.record, v.record); EQS(b.record, v.record);
    EQS(cap::to_json(a), js); EQS(cap::to_json(b), js); EQS(cap::to_wire(b), w);  // provenance and multivector come back too
    EQS(b.record_id, cap::git_blob_id(v.record)); EQS(b.id, c.id); EQS(b.commit, v.commit); EQN(b.time, v.time);
    OK(js.find('\n') == std::string::npos);  // one line: JSON Lines
    if (c.structured) { record += v.record.size(); wire += w.size(); }
  }
  OK(wire < record * 0.7, std::to_string(wire) + " wire bytes for " + std::to_string(record));
  // Tampering: any changed wire byte fails the checksum or the record id; in JSON, a changed record byte or header field
  // fails the record id or the capsule id.
  const cap::Capsule c = cap::build(vs[0].commit, vs[0].time, vs[0].record);
  const std::string w = cap::to_wire(c), js = cap::to_json(c);
  cap::Capsule x;
  std::string why;
  for (size_t i : {(size_t)0, (size_t)4, (size_t)9, w.size() / 3, w.size() / 2, w.size() - 9, w.size() - 1}) {
    std::string t = w;
    t[i] ^= 0x04;
    OK(!cap::verify_wire(t, x, why), "wire byte " + std::to_string(i));
  }
  OK(!cap::verify_wire(w.substr(0, w.size() - 1), x, why)); OK(!cap::verify_wire(w + "x", x, why));
  const size_t rec_at = js.find("\"record\":");
  OK(rec_at != std::string::npos);
  std::string t = js;
  const size_t digit = t.find_first_of("123456789", rec_at);
  t[digit] = t[digit] == '9' ? '8' : (char)(t[digit] + 1);
  OK(!cap::verify_json(t, x, why), "a record digit");
  t = js;
  t.replace(t.find("\"base_commit_sha\":\"c1\""), 22, "\"base_commit_sha\":\"c2\"");
  OK(!cap::verify_json(t, x, why), "the commit");
  OK(!cap::verify_json("{\"capsule\":\"meaning-capsule\"}", x, why)); OK(!cap::verify_json("not json", x, why));
  // capsule.decode gives the record back verbatim from either form.
  J dj = parse(reason_impl("capsule.decode", js)), dw = parse(reason_impl("capsule.decode", cap::b64(w)));
  EQS(S(dj, "record_text"), vs[0].record); EQS(S(dw, "record_text"), vs[0].record); EQJ(at(dw, "verified"), boolean(true));
  EQS(S(dj, "base_commit_sha"), "c1"); EQS(S(dj, "source_id"), c.source); EQS(S(dj, "record_id"), c.record_id);
}

TEST("capsule: the demo rehydrates to a reasoner that answers every probe as the original; the probe sees a missing version") {
  J r = parse(reason_impl("capsule.demo", ""));
  EQJ(at(r, "lossless"), boolean(true)); EQJ(at(r, "reasoning_identical"), boolean(true)); EQ(at(r, "mismatches"), "[]");
  EQN(D(r, "versions"), 16); EQN(D(r, "json_roundtrip"), 16); EQN(D(r, "wire_roundtrip"), 16); EQN(D(r, "record_ids"), 16);
  OK(D(r, "probes") > 200); OK(D(r, "wire_bytes") < D(r, "record_bytes"));
  // The comparison is not vacuous: one version fewer, and the probes differ.
  KB a, b;
  auto vs = cap::demo_versions();
  for (size_t i = 0; i < vs.size(); i++) {
    Parser p(vs[i].record);
    J j = p.all();
    add_record(a, j, vs[i].commit, (long)vs[i].time);
    if (i + 1 < vs.size()) add_record(b, j, vs[i].commit, (long)vs[i].time);
  }
  OK(!cap::compare(a, b).mismatches.empty());
  OK(cap::compare(a, a).mismatches.empty());
}

TEST("capsule: load main rehydrates the knowledge ingest built; load fork is the fork plus the capsules, as fork.add makes it") {
  ingest_demo();
  const std::string stats = reason_impl("stats", ""), conflicts = reason_impl("conflicts", ""), audit = reason_impl("audit", "");
  std::string lines = "{\"meaning-capsules\":1,\"format\":\"json\"}\n";  // a header line is skipped
  for (auto& v : cap::demo_versions()) lines += cap::to_json(cap::build(v.commit, v.time, v.record)) + "\n";
  reason_impl("reset", "");
  J l = parse(reason_impl("capsule.load", "main\t" + lines));
  EQN(D(l, "loaded"), 16); EQS(S(l, "into"), "main");
  EQS(reason_impl("stats", ""), stats); EQS(reason_impl("conflicts", ""), conflicts); EQS(reason_impl("audit", ""), audit);
  // A hypothesis as one base64 wire capsule, loaded into a fork: the same violations as fork.add of its record.
  std::string ref, text;
  OK(preset_source("cache-ttl-30m", ref, text));
  const std::string hyp = analyze_impl(text, ref);
  const cap::Capsule h = cap::build("hypothesis", 2000000000, hyp);
  J f = parse(reason_impl("capsule.load", "fork\t" + cap::b64(cap::to_wire(h))));
  EQN(D(f, "loaded"), 1); EQS(S(f, "into"), "fork");
  const std::string via_capsule = reason_impl("violations", "");
  OK(contains(via_capsule, "Do not cache past 15 minutes."), via_capsule);
  reason_impl("fork", "");
  reason_impl("fork.add", "hypothesis\t2000000000\t" + hyp);
  EQS(reason_impl("violations", ""), via_capsule);
  // A packed list of wire capsules (the store's binary file) loads the same as lines.
  std::vector<std::string> wires;
  for (auto& v : cap::demo_versions()) wires.push_back(cap::to_wire(cap::build(v.commit, v.time, v.record)));
  reason_impl("reset", "");
  EQN(D(parse(reason_impl("capsule.load", "main\t" + cap::b64(cap::pack(wires)))), "loaded"), 16);
  EQS(reason_impl("stats", ""), stats);
  // Bad input is an error and loads nothing.
  OK(has(parse(reason_impl("capsule.load", "main\t!!")), "error")); EQS(reason_impl("stats", ""), stats);
  OK(has(parse(reason_impl("capsule.load", "elsewhere\t" + lines)), "error"));
  reason_impl("reset", "");
}

TEST("capsule: counterfactuals from capsules alone agree with the counterfactual op, for every preset and for free text") {
  ingest_demo();
  const std::string stats = reason_impl("stats", "");
  for (auto id : {"cache-ttl-30m", "cache-ttl-10m", "retract-skew", "billing-cycle", "ttft-breach", "router-loop", "scope-error-rate"}) {
    J r = parse(reason_impl("capsule.counterfactual", std::string("preset:") + id));
    EQJ(at(r, "matches_counterfactual"), boolean(true), id); EQN(D(r, "verified"), D(r, "capsules"), id); EQN(D(r, "capsules"), 17, id);
    J direct = parse(reason_impl("counterfactual", std::string("preset:") + id));
    EQJ(at(r, "introduced"), at(direct, "introduced"), id); EQJ(at(r, "resolved"), at(direct, "resolved"), id);
    EQJ(at(r, "mergeable"), boolean(at(direct, "introduced").a.empty()), id);
  }
  J breach = parse(reason_impl("capsule.counterfactual", "preset:cache-ttl-30m"));
  EQJ(at(breach, "mergeable"), boolean(false)); EQS(S(breach, "introduced.0.type"), "rule_violation");
  J fix = parse(reason_impl("capsule.counterfactual", "preset:cache-ttl-10m"));
  EQJ(at(fix, "mergeable"), boolean(true)); OK(!at(fix, "resolved").a.empty());
  std::string ref, text;
  OK(preset_source("cache-ttl-30m", ref, text));
  J free_text = parse(reason_impl("capsule.counterfactual", ref + "\t" + text));
  EQJ(at(free_text, "introduced"), at(breach, "introduced")); EQS(S(free_text, "source_ref"), "demo/cache");
  OK(has(parse(reason_impl("capsule.counterfactual", "preset:nope")), "error"));
  EQS(reason_impl("stats", ""), stats);  // the store's knowledge is untouched
  reason_impl("reset", "");
}

TEST("capsule: semantic diff: blades whose coefficients changed and statements added or removed; nothing against itself") {
  auto vs = cap::demo_versions();
  std::vector<const cap::Version*> arch;
  for (auto& v : vs) if (cap::build(v.commit, v.time, v.record).source == "demo/arch") arch.push_back(&v);
  EQN(arch.size(), 2);
  const cap::Capsule a = cap::build(arch[0]->commit, arch[0]->time, arch[0]->record), b = cap::build(arch[1]->commit, arch[1]->time, arch[1]->record);
  J d = parse(reason_impl("capsule.diff", cap::to_json(a) + "\t" + cap::to_json(b)));
  OK(!at(d, "blades").a.empty()); OK(!at(d, "statements_added").a.empty() || !at(d, "statements_removed").a.empty());
  EQS(S(d, "from"), a.id); EQS(S(d, "to"), b.id);
  for (auto& x : at(d, "blades").a) {  // to − from = delta, exactly
    cap::Dec f, t, dl, s;
    cap::dec_parse(S(x, "from"), f); cap::dec_parse(S(x, "to"), t); cap::dec_parse(S(x, "delta"), dl);
    OK(cap::dec_add(f, dl, s)); EQS(cap::dec_str(s), cap::dec_str(t));
  }
  J same_ = parse(reason_impl("capsule.diff", cap::to_json(a) + "\t" + cap::to_json(a)));
  EQ(at(same_, "blades"), "[]"); EQ(at(same_, "statements_added"), "[]"); EQ(at(same_, "statements_removed"), "[]");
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
  // π·(1/3)·10^-1 (a capsule coefficient 0.1/3 as written) and an acos angle.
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
  // A capsule's circuit: its parameters carry the capsule's ids and its bounds as written; runs change neither them nor the capsule.
  const cap::Capsule cp = cap::build("c1", 100, analyze_impl(kRecordText, "demo/x"));
  const std::string before = cap::to_json(cp);
  const qpu::Circuit cc = qpu::capsule_circuit(10, cp);
  const std::string ex = qpu::exact_json(cc);
  for (auto s : {cp.id, cp.record_id, std::string("\"base_commit_sha\":\"c1\""), std::string("\"value\":300"), std::string("\"value\":0.3"), std::string("\"pi*-8*1e-1\"")})
    OK(contains(ex, s), s + " in " + ex);
  qpu::run_ref(cc);
  qpu::run_fused(qpu::compile(cc, true));
  std::vector<float> f;
  qpu::emulate(qpu::encode({qpu::compile(cc, true)}), f);
  EQS(qpu::exact_json(cc), ex); EQS(cap::to_json(cp), before);
  OK(qpu::max_err(qpu::run_ref(cc), qpu::analytic_capsule(cc)) <= 1e-11);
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

}  // namespace capsule_qpu_test
