// The engine mode (src/engine.cpp): Classical leaves the reasoner as it is; QPU Space answers from the kernels' decoded tables,
// the amplitudes' products and the pipeline's masks, with the classical JSON and citations; Parity runs both and compares them
// byte for byte. Across reasoning, filtered queries (reach walks and confidence thresholds off the masks) and counterfactuals
// (several branches in one plan, main uploaded once), with one upload and one readback per plan; a corrupted readback is caught.
// Included by tests/run.cpp.
namespace engine_test {
using namespace check;

using Ops = std::vector<std::pair<std::string, std::string>>;

void ingest() { record_qpu_test::ingest_demo(); }
std::string spec(const std::string& mode, const Ops& ops, const std::string& extra = "") {
  std::string s = "{\"mode\":" + quote(mode) + ",\"timings\":false" + extra + ",\"ops\":[";
  for (size_t i = 0; i < ops.size(); i++) s += (i ? "," : "") + std::string("[") + quote(ops[i].first) + "," + quote(ops[i].second) + "]";
  return s + "]}";
}
J engine(const std::string& mode, const Ops& ops) { return parse(reason_impl("engine", spec(mode, ops))); }
// The answers outside any session (the classical reasoner as it always was).
std::vector<std::string> classical(const Ops& ops) {
  std::vector<std::string> v;
  for (auto& [op, arg] : ops) v.push_back(js(parse(reason_impl(op, arg))));
  return v;
}
void same_answers(const J& r, const std::vector<std::string>& want, const Ops& ops) {
  EQN(at(r, "answers").a.size(), want.size());
  for (size_t i = 0; i < want.size() && i < at(r, "answers").a.size(); i++) EQS(js(at(r, "answers").a[i]), want[i], ops[i].first + " " + ops[i].second);
}
std::string sel(const std::string& entity, const std::string& dir, int hops, double below) {
  return "{\"reachable_from\":{\"entity\":" + quote(entity) + ",\"direction\":" + quote(dir) + ",\"max_hops\":" + std::to_string(hops) +
         "},\"effective_confidence_below\":" + jnum(below) + "}";
}

const Ops kReasoning = {{"supersessions", ""}, {"conflicts", ""}, {"rule_violations", ""}, {"conflicts.history", ""}, {"budgets", ""},
                        {"impact.report", "Ledger DB"}, {"audit", ""}, {"caveats", ""}, {"tradeoffs", ""}, {"caches", ""}, {"loops", ""},
                        {"impact.invalidate", "Ledger DB"}, {"ask", "What depends on Ledger DB?"}, {"ask", "Which statements violate a rule?"}};

TEST("engine: Classical leaves the reasoner as it is: the bytes of a call outside a session, no plan, nothing compared") {
  ingest();
  const auto want = classical(kReasoning);
  const J r = engine("classical", kReasoning);
  same_answers(r, want, kReasoning);
  EQS(S(r, "status.mode"), "classical");
  EQS(S(r, "status.backend"), "classical");
  OK(at(r, "status.pipeline").t == 'n' && at(r, "status.match").t == 'n');
  EQN(D(r, "status.ops"), kReasoning.size());
}

TEST("engine: Parity across reasoning: every op byte for byte, the same citations, one plan uploaded once and read back once") {
  ingest();
  const auto want = classical(kReasoning);
  const J r = engine("parity", kReasoning);
  same_answers(r, want, kReasoning);  // parity answers with the classical bytes
  OK(at(r, "status.match").d, js(at(r, "status.mismatches")));
  EQN(D(r, "status.compared"), kReasoning.size());
  EQN(D(r, "status.identical"), kReasoning.size());
  OK(at(r, "status.byte_for_byte").d);
  OK(at(r, "status.citations.identical").d);
  OK(D(r, "status.citations.classical") > 100);
  EQN(D(r, "status.citations.qpu"), D(r, "status.citations.classical"));
  EQN(at(r, "status.mismatches").a.size(), 0);
  EQN(D(r, "status.pipeline.plans"), 1);
  EQN(D(r, "status.pipeline.uploads"), 1);
  EQN(D(r, "status.pipeline.readbacks"), 1);
  EQN(D(r, "status.pipeline.per_pass_readbacks"), 0);
  EQN(D(r, "status.pipeline.mid_pipeline_host_syncs"), 0);
  OK(at(r, "status.pipeline.masks_identical").d && at(r, "status.pipeline.decisions_exact").d && at(r, "status.pipeline.lifecycle_identical").d);
  OK(D(r, "status.pipeline.raw_gates") > D(r, "status.pipeline.state_passes"));  // gates fused into fewer passes
  EQS(S(r, "status.backend"), "cpu-fallback");
  EQS(S(r, "status.max_abs_err.guard"), "<=1e-11");
  EQS(S(r, "status.max_abs_err.pipeline_rel"), "<=1e-5");
  EQN(D(r, "status.products.rounded_differ"), 0);
  OK(D(r, "status.products.guard") > 0);  // the QPU run took its products off amplitudes
}

TEST("engine: QPU Space answers with the classical JSON: decisions off the kernels' tables, products off amplitudes") {
  ingest();
  const auto want = classical(kReasoning);
  const J r = engine("qpu", kReasoning);
  same_answers(r, want, kReasoning);
  EQS(S(r, "status.mode"), "qpu");
  OK(at(r, "status.match").d);
  EQN(D(r, "status.compared"), 0);
  OK(!at(r, "status.decisions").o.empty());  // the kernels decided
  OK(!has(r, "status.mismatches"));
  for (auto& p : at(r, "status.per_op").a) OK(p.at("identical").t == 'n');
}

TEST("engine: filtered queries: reach walks and confidence thresholds off the masks give the classical select on a grid") {
  ingest();
  Ops ops;
  for (const char* e : {"Ledger DB", "Payment Gateway"})
    for (const char* d : {"in", "out", "both"})
      for (int h : {1, 3})
        for (double t : {0.6, 0.9, 0.95}) ops.push_back({"select", sel(e, d, h, t)});
  const auto want = classical(ops);
  const J r = engine("parity", ops);
  same_answers(r, want, ops);
  OK(at(r, "status.match").d, js(at(r, "status.mismatches")));
  EQN(D(r, "status.identical"), ops.size());
  for (auto& p : at(r, "status.per_op").a) OK(p.at("masked").d && p.at("identical").d);
  EQN(D(r, "status.masked.reach_walks"), ops.size());
  OK(D(r, "status.masked.below_device") > 10 * D(r, "status.masked.below_host"));
  // Each distinct walk or threshold is a plan of its own (one upload, one readback); the same select again reuses it.
  OK(D(r, "status.pipeline.plans") >= 2 && D(r, "status.pipeline.plans") <= (double)ops.size());
  bool some = false;
  for (auto& a : at(r, "answers").a) some = some || D(a, "count.facts") > 0;
  OK(some);
  // In QPU Space alone, the answers are the same.
  const J q = engine("qpu", ops);
  same_answers(q, want, ops);
  EQN(D(q, "status.masked.reach_walks"), ops.size());
}

TEST("engine: filtered queries: an entity that is not there and a threshold of 0.05 give the classical answers") {
  ingest();
  const Ops ops = {{"select", sel("No Such Service", "in", 3, 0.9)}, {"select", "{\"effective_confidence_below\":0.05}"},
                   {"select", "{\"effective_confidence_below\":0.999}"}, {"select", "{}"}};
  const auto want = classical(ops);
  const J r = engine("parity", ops);
  same_answers(r, want, ops);
  OK(at(r, "status.byte_for_byte").d, js(at(r, "status.mismatches")));
}

TEST("engine: counterfactuals: three hypotheses in one plan (main uploaded once); each branch's gate agrees with the classical lanes") {
  ingest();
  const Ops ops = {{"counterfactual", "preset:cache-ttl-30m"}, {"counterfactual", "preset:cache-ttl-10m"}, {"counterfactual", "preset:scope-error-rate"}};
  const auto want = classical(ops);
  const J r = engine("parity", ops);
  same_answers(r, want, ops);
  OK(at(r, "status.match").d, js(at(r, "status.mismatches")));
  EQN(D(r, "status.pipeline.plans"), 1);
  EQN(D(r, "status.pipeline.uploads"), 1);
  EQN(D(r, "status.pipeline.branches"), 3);
  OK(at(r, "status.pipeline.gates_agree").d);
  const J& b = at(r, "status.branches");
  EQN(b.a.size(), 3);
  for (size_t i = 0; i < b.a.size() && i < ops.size(); i++) {
    EQS(S(b.a[i], "branch"), ops[i].second);
    OK(b.a[i].at("agree").d);
    // The device's gate is the reasoner's: closed exactly when the hypothesis introduces a violation.
    EQN(D(b.a[i], "introduced") > 0 ? 0 : 1, at(r, "answers").a[i].at("mergeable").d);
  }
  EQN(D(b.a[0], "introduced"), 1);
  EQN(D(b.a[1], "resolved"), 1);
}

TEST("engine: adaptive parameters: Parity byte for byte over reasoning, filtered selects and branches, on fewer amplitudes") {
  ingest();
  Ops ops = kReasoning;
  ops.push_back({"select", sel("Ledger DB", "in", 3, 0.9)});
  ops.push_back({"counterfactual", "preset:cache-ttl-30m"});
  const auto want = classical(ops);
  const J r = parse(reason_impl("engine", spec("parity", ops, ",\"adaptive\":true")));
  same_answers(r, want, ops);
  OK(at(r, "status.match").d, js(at(r, "status.mismatches")) + js(at(r, "status.pipeline")));
  OK(at(r, "status.byte_for_byte").d);
  OK(D(r, "status.adaptive.lanes") > 0);
  OK(D(r, "status.adaptive.amplitudes.adaptive") <= D(r, "status.adaptive.amplitudes.fixed"));
  OK(D(r, "status.adaptive.traces") >= 2 * D(r, "status.adaptive.lanes"));
  OK(contains(S(r, "status.pipeline.spec"), "\"adaptive\":true") || at(r, "status.pipeline.spec").t == 'o');
  const J off = engine("parity", {{"conflicts", ""}});
  OK(at(off, "status.adaptive").t == 'n');
}

TEST("engine: a session around ordinary calls: engine.begin routes reasoning ops, engine.end gives the status and restores the mode") {
  ingest();
  const std::string conflicts = reason_impl("conflicts", ""), impact = reason_impl("impact.report", "Ledger DB");
  const bool amp = qr::mode_now().amp;
  const J b = parse(reason_impl("engine.begin", spec("parity", {{"conflicts", ""}}, ",\"label\":\"Reasoning\"")));
  EQS(S(b, "mode"), "parity");
  OK(contains(S(b, "spec"), "\"citations\":0"));
  EQS(reason_impl("conflicts", ""), conflicts);
  EQS(reason_impl("impact.report", "Ledger DB"), impact);
  reason_impl("stats", "");
  const J s = parse(reason_impl("engine.status", ""));
  EQS(S(s, "label"), "Reasoning");
  EQN(D(s, "ops"), 3);
  EQN(D(s, "compared"), 3);
  OK(at(s, "byte_for_byte").d);
  const J e = parse(reason_impl("engine.end", ""));
  EQN(D(e, "compared"), 3);
  OK(at(e, "match").d, js(at(e, "pipeline")) + " " + js(at(e, "mismatches")));
  OK(at(parse(reason_impl("engine.status", "")), "mode").t == 'n');
  EQN(qr::mode_now().amp, amp);
  OK(qr::masks == nullptr && !eng::S.active);
  EQS(reason_impl("conflicts", ""), conflicts);  // not routed any more
}

TEST("engine: re-running a panel reuses its plan; new knowledge builds a new one") {
  ingest();
  const Ops ops = {{"conflicts", ""}, {"rule_violations", ""}};
  const J a = engine("parity", ops), b = engine("parity", ops);
  EQN(D(a, "status.pipeline.built") + D(a, "status.pipeline.reused"), 1);
  EQN(D(b, "status.pipeline.built"), 0);
  EQN(D(b, "status.pipeline.reused"), 1);
  EQS(S(a, "status.pipeline.spec"), S(b, "status.pipeline.spec"));
  reason_impl("ingest", "notes/extra.md\tc99\t1767225600\tThe Archive Job depends on the Ledger DB. Ledger DB p99 latency must stay below 200 ms.");
  const J c = engine("parity", ops);
  EQN(D(c, "status.pipeline.built"), 1);
  OK(at(c, "status.match").d, js(at(c, "status.mismatches")));
  ingest();
}

TEST("engine: the GPU's readback of the plan is the one read when the page ran it there (backend webgpu)") {
  ingest();
  const Ops ops = {{"conflicts", ""}, {"select", sel("Ledger DB", "in", 3, 0.9)}};
  const J b = parse(reason_impl("engine.begin", spec("parity", ops)));
  const std::string ps = S(b, "spec");
  std::string why;
  auto B = qpipe::plan_for(ps, why);
  OK(B != nullptr, why);
  if (!B) { reason_impl("engine.end", ""); return; }
  EQS(qpipe::hex64(B->hash), S(b, "hash"));  // the page builds the very plan the session holds
  const qpipe::Run R = qpipe::execute(B->bytes);
  const std::string rb((const char*)R.work.data(), R.work.size() * 4);
  const J ck = parse(qpu_pipe_check(ps.c_str(), (const unsigned char*)rb.data(), (int)rb.size(), "{\"ms\":2,\"uploads\":1}"));
  OK(at(ck, "parity.all").d);
  for (auto& [op, arg] : ops) reason_impl(op, arg);
  const J s = parse(reason_impl("engine.end", ""));
  EQS(S(s, "backend"), "webgpu");
  OK(at(s, "pipeline.gpu_vs_cpu").d);
  OK(at(s, "match").d, js(at(s, "mismatches")));
  qpipe::g_gpu_runs.clear();
  eng::g_runs.clear();
}

TEST("engine: a corrupted readback is caught: Parity names the paths that differ, and neither the answers nor the masks match") {
  ingest();
  const std::string q = sel("Ledger DB", "in", 3, 0.9);
  const std::string want = js(parse(reason_impl("select", q)));
  reason_impl("engine.begin", spec("parity", {{"select", q}}));
  OK(!eng::S.plans.empty());
  if (eng::S.plans.empty()) { reason_impl("engine.end", ""); return; }
  eng::PlanRun& run = *eng::S.plans.back();
  size_t flipped = 0;
  for (size_t c = 0; c < run.gmain.size(); c++)
    if (run.gmain[c] >= 0) { run.cpu.work[run.B->mask_off + c] ^= qpipe::M_BELOW; flipped++; }
  OK(flipped > 10);
  EQS(js(parse(reason_impl("select", q))), want);  // parity still answers classically
  const J s = parse(reason_impl("engine.end", ""));
  OK(!at(s, "match").d);
  OK(!at(s, "byte_for_byte").d);
  EQN(D(s, "identical"), 0);
  OK(!at(s, "pipeline.masks_identical").d);
  EQN(at(s, "mismatches").a.size(), 1);
  EQS(S(s, "mismatches.0.op"), "select");
  const J& paths = at(s, "mismatches.0.paths");
  OK(!paths.a.empty() && paths.a.size() <= 8);
  OK(starts(S(paths, "0.path"), ".count") || starts(S(paths, "0.path"), ".facts"), js(paths));
  OK(has(s, "mismatches.0.citations.classical") && has(s, "mismatches.0.citations_identical"));
  eng::g_runs.clear();  // the corrupted run is not reused
}

TEST("engine: parity details: the JSON paths that differ (at most the limit) and the citations as sorted key=value lists") {
  const std::string sa = "{\"x\":1,\"y\":[1,2,{\"z\":\"a\"}],\"w\":true}", sb = "{\"x\":1,\"y\":[1,3,{\"z\":\"b\"}],\"v\":2}";
  Parser pa(sa), pb(sb);
  const J a = pa.all(), b = pb.all();
  std::vector<std::string> out;
  eng::diff_paths(a, b, "", out, 8);
  std::vector<std::string> got;
  for (auto& o : out) got.push_back(S(parse(o), "path"));
  EQS(join(got, " "), ".y[1] .y[2].z .w .v");
  out.clear();
  eng::diff_paths(a, b, "", out, 2);
  EQN(out.size(), 2);
  const std::string la = "[1,2]", lb = "[1]";
  Parser pl(la), pm(lb);
  out.clear();
  eng::diff_paths(pl.all(), pm.all(), "", out, 8);
  EQN(out.size(), 1);
  EQS(S(parse(out[0]), "path"), ".length");
  EQS(S(parse(out[0]), "classical"), "2");
  out.clear();
  eng::diff_paths(a, a, "", out, 8);
  EQN(out.size(), 0);
  const std::string sc = "{\"source\":\"a.md\",\"items\":[{\"commit\":\"c1\",\"span\":[1,2]},{\"other\":1,\"record_id\":null}]}";
  Parser pc(sc);
  std::vector<std::string> cites;
  eng::citations(pc.all(), cites);
  std::sort(cites.begin(), cites.end());
  EQS(join(cites, " "), "commit=\"c1\" source=\"a.md\" span=[1,2]");
}

TEST("engine: the threshold boundary: a confidence rounds under t exactly when its product is below below_boundary(t)") {
  EQN(eng::below_boundary(0.9), 0.8995);
  EQN(eng::below_boundary(0.05), 0);
  EQN(eng::below_boundary(0.01), 0);
  EQN(eng::below_boundary(0.9004), 0.9005);
  size_t checked = 0;
  for (double t : {0.06, 0.1, 0.25, 0.5, 0.7, 0.8, 0.9, 0.95, 0.99, 0.9004, 0.9996}) {
    const double b = eng::below_boundary(t);
    for (int k = 0; k < 10000; k += 3) {
      const double c = (k + 0.25) / 10000;  // never on a half-thousandth
      const double rounded = std::max(0.05, std::round(c * 1000) / 1000);
      if ((rounded < t) != (c < b)) { OK(false, "t " + jnum(t) + " c " + jnum(c)); break; }
      checked++;
    }
  }
  OK(checked > 30000);
}

TEST("engine: errors: a mode it does not know, a spec that is not JSON, an op that is not a reasoning op, a plan of too many branches") {
  ingest();
  OK(contains(S(parse(reason_impl("engine", "{\"mode\":\"fast\"}")), "error"), "classical, qpu or parity"));
  OK(has(parse(reason_impl("engine", "not json")), "error"));
  const J r = engine("classical", {{"reset", ""}, {"stats", ""}});
  EQS(S(r, "answers.0.error"), "not a reasoning op");
  OK(!has(r, "answers.1.error"));
  OK(!eng::S.active);
  Ops many;
  for (int i = 0; i < 20; i++) many.push_back({"counterfactual", "preset:cache-ttl-30m#" + std::to_string(i)});
  qpipe::Options o;
  for (auto& [op, arg] : many) eng::derive(o, op, arg);
  EQN(o.counterfactuals.size(), qpipe::kMaxBranches - 1);  // the batch's plan holds what fits; the rest run on the tables
  OK(at(parse(reason_impl("engine.end", "")), "mode").t == 'n');
}
// The actor runtime's shared state takes no lock: Once and the lane log publish by compare-exchange, a pipeline's caller
// spins for the chunk it reads next, and Latest's writer spins until its readers are done.
TEST("actors: Once runs its init exactly once and Lazy makes its value once while every lane races for them; Log keeps every entry pushed from every lane") {
  const size_t n = 200000;
  actor::Once once;
  std::atomic<int> inits{0}, makes{0};
  actor::Lazy<const std::vector<int>> lazy;
  std::atomic<const std::vector<int>*> seen{nullptr};
  std::atomic<int> others{0};
  actor::Log<uint32_t> log;
  actor::parallel_for(n, 64, [&](size_t b, size_t e) {
    for (size_t i = b; i < e; i++) {
      once.run([&] { inits++; });
      const auto& v = lazy([&] { makes++; return std::vector<int>(1000, 7); });
      const std::vector<int>* none = nullptr;
      if (!seen.compare_exchange_strong(none, &v) && none != &v) others++;
      if (v.size() != 1000 || v[999] != 7) others++;
      log.push((uint32_t)i);
    }
  });
  EQN(inits.load(), 1);
  EQN(makes.load(), 1);
  EQN(others.load(), 0);
  std::vector<uint32_t> got;
  log.into(got);
  EQN(got.size(), n);
  std::sort(got.begin(), got.end());
  bool all = true;
  for (size_t i = 0; i < n; i++) all = all && got[i] == i;
  OK(all, "every index once");
}

TEST("actors: an ordered pipeline takes every index in order while its chunks run in parallel; a background kernel runs while the caller works") {
  const size_t n = 5000;
  std::vector<uint64_t> made(n, 0);
  std::vector<size_t> order;
  bool ready = true;
  actor::ordered_for(n, 1, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) made[i] = i * i + 1; }, [&](size_t i) {
    ready = ready && made[i] == i * i + 1;
    order.push_back(i);
  });
  OK(ready, "each index made before it is taken");
  EQN(order.size(), n);
  bool in_order = true;
  for (size_t i = 0; i < order.size(); i++) in_order = in_order && order[i] == i;
  OK(in_order, "taken in index order");
  std::vector<uint32_t> bg(n, 0);
  uint64_t mine = 0;
  {
    actor::Background job(n, 16, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) bg[i] = (uint32_t)(3 * i + 1); });
    for (size_t i = 0; i < 100000; i++) mine += i;  // the caller's own work meanwhile
    job.join();
    bool all = true;
    for (size_t i = 0; i < n; i++) all = all && bg[i] == 3 * i + 1;
    OK(all, "every chunk ran by join");
  }
  EQN(mine, 4999950000ULL);
}

TEST("actors: a long job runs beside the caller's kernels: an idle worker starts it, or its owner at join; no thread starts one in the middle of its wait on a kernel") {
  static thread_local char lane;  // its address: the thread
  const void* const caller = &lane;
  std::atomic<bool> joining{false};
  std::atomic<int> in_wait{0}, ran{0};
  std::vector<uint64_t> out(2, 0);
  auto job = [&](size_t b, size_t e) {
    for (size_t k = b; k < e; k++) {
      if (&lane == caller && !joining.load()) in_wait++;  // the caller ran it before its join: from inside a kernel's wait
      uint64_t s = 0;
      for (uint64_t i = 0; i < 3000000; i++) s += i * (k + 1);
      out[k] = s;
      ran++;
    }
  };
  uint64_t sum = 0;
  {
    actor::Background<decltype(job)> beside(2, 1, job, true);
    for (int round = 0; round < 50; round++) {  // the caller's line of kernels meanwhile, each waited on
      std::vector<uint64_t> v(2000, 0);
      actor::parallel_for(v.size(), 8, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) v[i] = i * i; });
      for (uint64_t x : v) sum += x;
    }
    joining = true;
    beside.join();
  }
  EQN(in_wait.load(), 0);
  EQN(ran.load(), 2);
  EQN(out[0], 4499998500000ULL);
  EQN(out[1], 8999997000000ULL);
  EQN(sum, 133233350000ULL);
}

TEST("actors: atoms interned from every lane are one value per string; Latest hands readers whole values while it is replaced") {
  const size_t n = 100000, distinct = 3000;
  std::vector<const std::string*> at(n);
  actor::parallel_for(n, 32, [&](size_t b, size_t e) {
    for (size_t i = b; i < e; i++) { const Atom a(std::string("actors-test-") + std::to_string(i % distinct)); at[i] = &a.str(); }
  });
  bool same = true;
  for (size_t i = distinct; i < n; i++) same = same && at[i] == at[i % distinct];
  OK(same, "one value per string");
  std::set<const std::string*> values(at.begin(), at.end());
  EQN(values.size(), distinct);
  actor::Latest<std::vector<int>> latest;
  latest.publish(new std::vector<int>(64, 0));
  std::atomic<size_t> torn{0}, reads{0};
  {
    actor::Background readers((size_t)20000, 64, [&](size_t b, size_t e) {
      for (size_t i = b; i < e; i++)
        latest.read([&](const std::vector<int>* v) {
          reads++;
          for (int x : *v) if (x != (*v)[0]) { torn++; break; }
          return 0;
        });
    });
    for (int k = 1; k <= 200; k++) latest.publish(new std::vector<int>(64, k));
    readers.join();
  }
  EQN(reads.load(), 20000);
  EQN(torn.load(), 0);
  EQN(latest.read([](const std::vector<int>* v) { return (*v)[0]; }), 200);
}
}  // namespace engine_test
