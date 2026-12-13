// The reasoning passes in the QPU space (src/qreason.cpp): each decision kernel's circuit computes its truth function
// (one table run decodes every pattern; basis states one each, from the plan's INIT start), the reasoner answers every probe
// the same in the QPU space as classically and the golden set passes there, the tables it reads are load-bearing, products
// read off amplitudes match the classical products with exact angles, findings cite the registers that state them, and the GPU
// path (plans emulated as the GPU runs them, checked and installed) gives the same answers. Included by tests/run.cpp.
namespace qreason_test {
using namespace check;

std::string ingest() { return record_qpu_test::ingest_demo(); }

// ---------------------------------------------------------------- reasoning equivalence
// What the reasoner answers from a knowledge base: every reasoning mode, in every workspace, plus each statement's proof
// chain (explain) and qualification and each entity's impact report. Two knowledge bases reason identically when these
// texts are equal. kb is probed in place of g_kb and put back.
std::vector<std::pair<std::string, std::string>> probe(KB& kb) {
  std::vector<std::pair<std::string, std::string>> out;
  std::swap(g_kb, kb);
  const std::string active = g_kb.active_ws;
  auto run = [&](const std::string& op, const std::string& arg = "") { out.push_back({op + " " + arg, reason_impl(op, arg)}); };
  std::vector<std::string> wss;
  {
    const std::string w = reason_impl("workspace", "");
    Parser p(w);
    J j = p.all();
    for (auto& x : j.at("workspaces").a) wss.push_back(x.at("name").s);
  }
  run("commits");
  run("contexts");
  for (auto& ws : wss) {
    reason_impl("workspace", ws);
    run("stats");
    run("supersessions"); run("conflicts"); run("conflicts.history"); run("rule_violations"); run("audit"); run("caveats");
    run("budgets"); run("tradeoffs"); run("caches"); run("loops");
    run("select", "{\"qualified\":true}");
    run("ask", "What changed?"); run("ask", "What conflicts?"); run("ask", "What breaks a rule?");
    const std::string st = reason_impl("stats", "");
    Parser ps(st);
    J sj = ps.all();
    size_t k = 0;
    for (auto& e : sj.at("entities").a) {
      if (k++ == 40) break;
      run("impact.report", e.s + "\t5");
      run("graph", e.s + "\t2");
    }
  }
  for (auto& kv : g_kb.vers) run("history", kv.first);  // each source's versions: what each one changed
  reason_impl("workspace", "*");
  const std::string all = reason_impl("query", "\t\t\t\t\t\t");
  Parser pq(all);
  J qj = pq.all();
  size_t k = 0;
  for (auto& f : qj.at("facts").a) {
    if (k++ == 400) break;
    run("explain", f.at("id").s);
    run("qualify", f.at("id").s);
  }
  reason_impl("workspace", active);
  std::swap(g_kb, kb);
  return out;
}
struct ProbeDiff { size_t compared = 0; std::vector<std::string> mismatches; };
ProbeDiff compare(KB& a, KB& b) {
  ProbeDiff d;
  const auto pa = probe(a), pb = probe(b);
  d.compared = pa.size();
  if (pa.size() != pb.size()) d.mismatches.push_back("different probe counts: " + std::to_string(pa.size()) + " vs " + std::to_string(pb.size()));
  for (size_t i = 0; i < pa.size() && i < pb.size(); i++)
    if (pa[i] != pb[i] && d.mismatches.size() < 5) d.mismatches.push_back(pa[i].first);
  return d;
}


TEST("qreason: every kernel's circuit computes its truth function: one table run decodes every pattern (f64 fused and gate by gate, f32 plan); basis states one each") {
  for (auto& d : qr::defs()) {
    const qr::Synth& s = qr::synth(d);
    qpu::Item it;
    it.c = qr::circuit(d, true);
    const qpu::Plan p = qpu::plan_of(it, true);
    const qpu::State fused = qpu::run_fused(p), ref = qpu::run_ref(it.c), an = qr::table_state(d);
    OK(qpu::max_err(fused, an) <= qpu::kTolF64, d.name);
    OK(qpu::max_err(ref, an) <= qpu::kTolF64, d.name);
    EQN(qr::mismatches(d, qr::decode_table(d, fused)), 0, d.name);
    std::vector<float> f32;
    OK(qpu::emulate(qpu::encode({p}), f32), d.name);
    OK(qpu::max_err32(f32.data(), an) <= qpu::kTolF32, d.name);
    EQN(qr::mismatches(d, qr::decode_table32(d, f32.data())), 0, d.name);
    OK(s.terms <= s.positive_terms, d.name);         // the chosen polarity never needs more monomials than none complemented
    OK(p.steps.size() * 4 < it.c.g.size(), d.name);  // H · one diagonal pass · H: a few passes for many gates
    // Basis states: the plan's INIT step starts each item at its pattern.
    const qpu::Circuit bc = qr::circuit(d, false);
    std::vector<uint32_t> xs;
    for (uint32_t x = 0; x < s.truth.size(); x += std::max<uint32_t>(1, (uint32_t)s.truth.size() / 48)) xs.push_back(x);
    xs.push_back((uint32_t)s.truth.size() - 1);
    std::vector<qpu::Plan> plans;
    for (uint32_t x : xs) { qpu::Item b; b.c = bc; b.start = x; plans.push_back(qpu::plan_of(b, true)); }
    std::vector<float> bf;
    OK(qpu::emulate(qpu::encode(plans), bf), d.name);
    const size_t N = (size_t)1 << (d.k + d.m);
    for (size_t i = 0; i < xs.size(); i++) {
      const qpu::State want = qr::basis_state(d, xs[i]);
      OK(qpu::max_err(qpu::run_fused(plans[i]), want) <= qpu::kTolF64, d.name);
      OK(qpu::max_err(qpu::run_ref(bc, xs[i]), want) <= qpu::kTolF64, d.name);
      OK(qpu::max_err32(&bf[i * N * 2], want) <= qpu::kTolF32, d.name);
    }
  }
  // Reed-Muller forms: "modified" is an OR of seven bits, 127 monomials as written and 2 with every input complemented.
  const qr::Synth& delta = qr::synth(qr::defs()[qr::DELTA]);
  EQN(delta.positive_terms, 127); EQN(delta.terms, 2); EQN(delta.pol, 0x7f);
  OK(contains(qpu::wgsl(), "t0 + k == st.a"));  // the kernel's INIT starts at the step's basis state
}

// ---------------------------------------------------------------- the decisions, written in .syn
TEST("qreason: the decisions are written in .syn: src/reason.syn compiles, each kernel's fields are the register's, and its table is the C++ reference's on every input pattern") {
  const qr::Library& L = qr::library();
  for (auto& p : L.problems) OK(false, p.name + ": " + p.msg);
  EQN(L.problems.size(), 0);
  size_t patterns = 0;
  for (auto& d : qr::defs()) {
    OK(L.t[d.id] != nullptr, d.name);
    if (!L.t[d.id]) continue;
    const code::Fn& f = L.m->fns[L.fn[d.id]];
    EQN(code::inputs(*L.m, f), d.k, d.name);
    EQN(L.m->width(f.ret), d.m, d.name);
    std::vector<code::Bits> in;
    for (size_t i = 0; i < f.ptypes.size(); i++) code::flatten(*L.m, f.ptypes[i], f.pnames[i], in);
    EQN(in.size(), d.in.size(), d.name);
    for (size_t i = 0; i < in.size() && i < d.in.size(); i++) {
      std::string n = in[i].name;
      for (auto& ch : n) if (ch == '.') ch = '_';
      EQS(n, d.in[i].name, d.name);
      EQN(in[i].bits, d.in[i].bits, d.in[i].name);
    }
    size_t bad = 0;
    for (uint32_t x = 0; x < (1u << d.k); x++) bad += L.t[d.id][x] != d.truth(x);
    EQN(bad, 0, d.name);
    patterns += (size_t)1 << d.k;
  }
  EQN(patterns, 6888);
  for (auto& d : qr::defs()) EQN(L.outside[d.id], d.id == qr::CF ? 96 : 0, d.name);  // cf's kind has 5 values in 3 bits; Cmp and Order read spare codes by else
  // decide reads the .syn table, not the function it is handed (which is the reference); native runs the reference
  EQN(qr::decide(qr::DELTA, 0, [](uint32_t) { return 7u; }), 0);
  qr::native = true;
  EQN(qr::decide(qr::DELTA, 0, [](uint32_t) { return 7u; }), 7);
  qr::native = false;
  // the build's copy (src/reason_syn.h) is the source's, where the source is at hand (not in the browser)
  if (FILE* fh = fopen("src/reason.syn", "rb")) {
    std::string src;
    char buf[4096];
    for (size_t n; (n = fread(buf, 1, sizeof buf, fh)) > 0;) src.append(buf, n);
    fclose(fh);
    OK(src == qr::kReasonSyn, "src/reason_syn.h is stale: make src/reason_syn.h");
  }
  printf("  src/reason.syn: %zu kernels, %zu patterns, compiled and tabled in %.2f ms\n", (size_t)qr::NK, patterns, L.ms);
}

TEST("qreason: the reasoner answers every probe (every mode, workspace and proof chain) alike with the .syn kernels and with the C++ reference") {
  KB kb;
  for (auto& v : mm::demo_versions()) { Parser p(v.record); J j = p.all(); add_record(kb, j, v.commit, (long)v.time); }
  qr::native = true;
  changed(kb, true);
  const auto reference = probe(kb);
  qr::native = false;
  changed(kb, true);
  const auto syn = probe(kb);
  EQN(syn.size(), reference.size());
  OK(reference.size() > 200);
  for (size_t i = 0; i < reference.size() && i < syn.size(); i++) EQS(syn[i].second, reference[i].second, reference[i].first);
  qr::native = true;
  J g = parse(golden_json(""));
  qr::native = false;
  J h = parse(golden_json(""));
  EQN(D(g, "summary.passed"), D(g, "summary.cases"));
  EQN(D(h, "summary.passed"), D(h, "summary.cases"));
  EQN(D(h, "summary.checks_passed"), D(g, "summary.checks_passed"));
}

TEST("qreason: in the QPU space the reasoner answers every probe (every mode, workspace and proof chain) as it does classically") {
  KB kb;
  for (auto& v : mm::demo_versions()) { Parser p(v.record); J j = p.all(); add_record(kb, j, v.commit, (long)v.time); }
  const auto classical = probe(kb);
  qr::enter(false);
  qr::clear_seen();
  qr::recording = true;
  qr::reset_stats();
  changed(kb, true);
  const auto quantum = probe(kb);
  qr::recording = false;
  for (auto k : {qr::PAIR, qr::CLASSIFY, qr::STATUS, qr::EDGE, qr::OWNER, qr::GATE, qr::BOUND}) OK(qr::calls[k].load() > 0, qr::defs()[k].name);
  OK(qr::g_stats.guard.load() > 0);
  qr::leave();
  changed(kb, true);
  EQN(quantum.size(), classical.size());
  OK(classical.size() > 200);
  for (size_t i = 0; i < classical.size() && i < quantum.size(); i++) EQS(quantum[i].second, classical[i].second, classical[i].first);
}

TEST("qreason: the golden set passes in the QPU space, and the tables it reads are load-bearing") {
  qr::enter(false);
  J g = parse(golden_json(""));
  qr::leave();
  OK(D(g, "summary.cases") >= 100);
  EQN(D(g, "summary.passed"), D(g, "summary.cases"));
  EQN(D(g, "summary.checks_passed"), D(g, "summary.checks"));
  // Not vacuous: a table that calls every contradiction a context difference changes the answers.
  ingest();
  const std::string conflicts = reason_impl("conflicts", "");
  std::vector<uint32_t> wrong = qr::cpu_table(qr::defs()[qr::CLASSIFY]);
  for (auto& x : wrong) x = 2;  // scope_conditional, resolved
  qr::enter(false);
  qr::table[qr::CLASSIFY] = wrong.data();
  changed(g_kb, true);
  const std::string bent = reason_impl("conflicts", "");
  qr::leave();
  OK(bent != conflicts);
  EQS(reason_impl("conflicts", ""), conflicts);
  reason_impl("reset", "");
}

TEST("qreason: products as amplitudes: confidences and path strengths match the classical products, with exact angles") {
  ingest();
  const std::string sel = reason_impl("select", "{\"qualified\":true}"), imp = reason_impl("impact.report", "Ledger DB");
  qr::reset_stats();
  qr::enter(false);
  EQS(reason_impl("select", "{\"qualified\":true}"), sel);
  EQS(reason_impl("impact.report", "Ledger DB"), imp);
  qr::leave();
  OK(qr::g_stats.guard.load() > 20); OK(qr::g_stats.guard_factors.load() > 20);
  OK(qr::g_stats.guard_err.load() <= 1e-12); EQN(qr::g_stats.guard_round_diff.load(), 0);
  OK(qr::g_stats.path.load() > 0); OK(qr::g_stats.path_err.load() <= 1e-12);
  OK(contains(qr::g_stats.inherited(), "2*asin(sqrt(1/5*exp(-"), qr::g_stats.inherited());
  // Exact angles: decimals as ratios, the inherited discount 0.2·2^-h·s with h in the exponent.
  EQS(qr::sine_angle(1 - 0.85).exact(), "2*asin(sqrt(3/20))");
  EQS(qr::sine_angle(0.9).exact(), "2*asin(sqrt(9/10))");
  Reason inh; inh.hops = 2; inh.strength = 0.5; inh.factor = 1 - 0.2 * 0.25 * 0.5;
  EQS(qr::discount_angle(inh).exact(), "2*asin(sqrt(1/5*exp(-2*ln2)*0.5))");
  OK(std::fabs(qr::discount_angle(inh).sin2() - (1 - inh.factor)) < 1e-16);
  // One wire per factor: a confidence of 0.9 with two direct guardrails reads 0.9·0.8·0.8 off |001⟩.
  Reason d1, d2;
  OK(std::fabs(qr_guard_product(0.9, {d1, d2}) - 0.9 * 0.8 * 0.8) < 1e-15);
  // Long lists run in chunks of 8 factors: 20 direct guardrails.
  OK(std::fabs(qr_guard_product(1, std::vector<Reason>(20)) - std::pow(0.8, 20)) < 1e-14);
  reason_impl("reset", "");
}

TEST("qreason: qpu.reason: ten passes agree with the classical reasoner, exact tables and batches, findings cited to the registers that state them") {
  ingest();
  J r = parse(reason_impl("qpu.reason", "{\"timings\":false}"));
  EQS(S(r, "backend"), "cpu-fallback");
  EQJ(at(r, "parity.all"), boolean(true), js(at(r, "passes")));
  EQN(D(r, "parity.passes"), 10); EQN(D(r, "parity.passes_agree"), 10); OK(D(r, "parity.ops") >= 20);
  EQJ(at(r, "tables_exact"), boolean(true)); EQJ(at(r, "batches_exact"), boolean(true)); EQJ(at(r, "kernels_within_tolerance"), boolean(true));
  EQJ(at(r, "guard.within_tolerance"), boolean(true)); EQN(D(r, "guard.rounded_differ"), 0); EQJ(at(r, "paths.within_tolerance"), boolean(true));
  EQN(at(r, "kernels").a.size(), 9);
  std::vector<std::string> names;
  for (auto& p : at(r, "passes").a) names.push_back(S(p, "pass"));
  EQS(join(names, ","), "supersession,conflicts,guardrails,impact,polarity,rule_bounds,lifecycle,what_if_wrong,evolution,counterfactuals");
  OK(D(r, "passes.1.decisions.classify") > 0); OK(D(r, "passes.5.decisions.bound") > 0); OK(D(r, "passes.9.decisions.cf") > 0);
  OK(D(r, "passes.2.products.guard") > 0); OK(D(r, "passes.3.products.path") > 0);
  OK(!at(r, "batches").a.empty());
  for (auto& b : at(r, "batches").a) EQN(D(b, "mismatches"), 0, S(b, "kernel"));
  // Citations: every cited statement is linked to the register of its source at its version (the demo's program, with no
  // store open), whose statement table states it.
  OK(D(r, "provenance.cited") >= 6); EQN(D(r, "provenance.linked"), D(r, "provenance.cited")); EQJ(at(r, "provenance.all_verified"), boolean(true));
  bool bound = false;
  for (auto& c : at(r, "citations").a) {
    for (auto& x : at(c, "cites").a) {
      EQN(S(x, "register.register_id").size(), 16); EQN(S(x, "register.source_sha1").size(), 40); EQJ(at(x, "register.verified"), boolean(true));
      OK(has(x, "register.line") && has(x, "register.offset") && has(x, "register.length"));
      for (auto& b : at(x, "register.bounds").a) bound = bound || (S(b, "comparator") == "<=" && js(at(b, "value")) == "300" && S(b, "unit") == "ms");
    }
  }
  OK(bound, "the rule's bound travels as its exact lexemes");
  // Deterministic without timings.
  EQS(reason_impl("qpu.reason", "{\"timings\":false}"), reason_impl("qpu.reason", "{\"timings\":false}"));
  OK(has(parse(reason_impl("qpu.reason", "[1]")), "error"));
  reason_impl("reset", "");
}

TEST("qreason: the GPU path: every reason spec's plan, run as the GPU runs it and checked, installs tables the passes then agree on") {
  ingest();
  J r = parse(reason_impl("qpu.reason", "{\"timings\":false,\"passes\":\"conflicts,rule_bounds,counterfactuals\"}"));
  OK(at(r, "gpu_specs").a.size() >= 10);
  for (auto& s : at(r, "gpu_specs").a) {
    const unsigned char* p = qpu_plan(s.s.c_str());
    OK(p != nullptr, s.s);
    if (!p) continue;
    const std::string plan((const char*)p, (size_t)qpu_len());
    std::vector<float> amps;
    OK(qpu::emulate(plan, amps), s.s);
    J c = parse(qpu_check(s.s.c_str(), amps.data(), (int)amps.size(), 1.0));
    EQJ(at(c, "pass"), boolean(true), s.s);
    if (has(c, "reason.mismatches")) EQN(D(c, "reason.mismatches"), 0, s.s);
    if (has(c, "reason.installed")) EQJ(at(c, "reason.installed"), boolean(true), s.s);
  }
  J g = parse(reason_impl("qpu.reason", "{\"timings\":false,\"backend\":\"webgpu\"}"));
  EQS(S(g, "backend"), "webgpu");
  EQJ(at(g, "parity.all"), boolean(true));
  OK(has(g, "guard.gpu.products"));
  J c = parse(reason_impl("qpu.reason", "{\"timings\":false,\"backend\":\"cpu\",\"passes\":\"conflicts\"}"));
  EQS(S(c, "backend"), "cpu-fallback");
  qr::forget_gpu();
  reason_impl("reset", "");
}

TEST("qreason: counterfactuals judged in one space: every preset's merge gate and findings as the classical reasoner's") {
  ingest();
  for (auto id : {"cache-ttl-30m", "cache-ttl-10m", "retract-skew", "billing-cycle", "ttft-breach", "router-loop", "scope-error-rate"}) {
    const std::string a = reason_impl("counterfactual", std::string("preset:") + id);
    qr::enter(false);
    const std::string b = reason_impl("counterfactual", std::string("preset:") + id);
    qr::leave();
    EQS(b, a, id);
  }
  // The kernel itself: a branch's open conflict that main lacks is introduced; main's that the branch settles is resolved;
  // a cycle that grew into a larger one is not resolved.
  using qr::bit;
  EQN(cf_rule(0 | bit(true, 5) | bit(true, 6)), 1);
  EQN(cf_rule(0 | bit(true, 3) | bit(true, 4) | bit(true, 5)), 2);
  EQN(cf_rule(3 | bit(true, 3) | bit(true, 7)), 0);
  EQN(cf_rule(3 | bit(true, 3)), 2);
  reason_impl("reset", "");
}

TEST("qreason: record words pack a statement's fields; the register layout names each kernel's qubits") {
  ingest();
  const Fact* rule = nullptr;
  for (auto& f : g_kb.facts) if (f.text == "Checkout Service must not exceed 300 ms.") rule = &f;
  OK(rule != nullptr);
  if (rule) {
    const uint32_t w = qr::record_word(*rule);
    EQN(w >> 1 & 7, 3);             // modality: rule
    EQN(w >> 15 & 1, 1);            // has a bound
    EQN(w >> 12 & 7, cmp_code("<="));
    EQN(w & 1, 0);                  // "must not exceed" is a bound, not a denial
    EQN(w >> 16 & 1, 1);            // current
  }
  J r = parse(reason_impl("qpu.reason", "{\"timings\":false,\"passes\":\"supersession\"}"));
  EQS(S(r, "kernels.7.kernel"), "bound");
  EQS(S(r, "kernels.7.inputs.0.qubits"), "0-2"); EQS(S(r, "kernels.7.inputs.4.qubits"), "8-9"); EQS(S(r, "kernels.7.outputs.2.field"), "definite");
  EQN(D(r, "kernels.7.qubits"), 14);
  OK(at(r, "register.record_word").a.size() >= 8);
  reason_impl("reset", "");
}
}  // namespace qreason_test
