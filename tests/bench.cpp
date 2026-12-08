// Performance benchmark of the engine on deterministic synthetic corpora (not part of `make test`). Built natively by
// `make bench` and to WebAssembly by build.sh (tests/bench.html, run in Chromium by tests/driver).
//   bench [docs=400]
// Two workloads, then the QPU and capsules:
//   notes: engineering notes (dependency chains, caveats, rules, figures, conflicting values) through ingest_batch, then the
//          heavy ops once each; per-op times come from the reasoner's own perf counters.
//   page:  the page's reasoning panels over a random corpus: analyze every document, ingest it, then ask every panel's question
//          of every entity or statement. Prints a digest of every result, so an optimization can be checked to change nothing.
#include "../src/meaning.cpp"
#include <chrono>

namespace {
double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
std::string two(int n) { char b[8]; snprintf(b, sizeof b, "%02d", n); return b; }
std::string R(const std::string& op, const std::string& arg = "") { return reason_impl(op, arg); }

void notes(int n) {
  auto S = [](int i) { return "Svc" + std::to_string(i) + " Service"; };
  std::string batch;
  for (int i = 0; i < n; i++) {
    std::string L = "Date: 2024-" + two(1 + i % 12) + "-" + two(1 + i % 28) + "\n" +
      S(i) + " depends on " + S((i * 7 + 1) % n) + ".\n" + S(i) + " depends on " + S((i * 13 + 5) % n) + ".\n" + S(i) + " uses Store" + std::to_string(i % 50) + " DB.\n" +
      "Latency of " + S(i) + " is " + std::to_string(100 + (i * 37) % 400) + " ms.\nError rate of " + S(i % 60) + " is " + std::to_string(i % 9 + 1) + "%.\n" +
      "Latency of " + S(i) + " must not exceed 300 ms.\n";
    if (i % 3 == 0) L += "However, the Store" + std::to_string(i % 50) + " DB figures are estimated.\n";
    L += i % 5 == 0 ? S(i) + " should not be cached.\n" : S(i) + " is cached.\n";
    if (i % 11 == 0) L += "Queue" + std::to_string(i % 7) + " Queue blocks " + S(i) + ".\n";
    batch += (i ? "\x1e" : "") + ("doc" + std::to_string(i)) + "\tc" + std::to_string(i) + "\t" + std::to_string(1700000000L + i * 3600L) + "\t" + L;
  }
  double t0 = now_ms();
  R("reset");
  R("ingest_batch", batch);
  std::string audit = R("audit");
  R("conflicts"); R("rule_violations"); R("select", "{\"qualified\":true}");
  R("impact", S(0) + "\t5"); R("impact.report", S(0) + "\t5"); R("supersessions"); R("ask", "What does a change to " + S(1) + " affect?");
  J perf = Parser(R("perf")).all();
  printf("notes: %d docs, %s workers, wall %.0f ms\n", n, jnum(perf.at("workers").d).c_str(), now_ms() - t0);
  for (auto& o : perf.at("ops").a) printf("  %-22s %4s %9.1f ms  msgs %s\n", o.at("op").s.c_str(), jnum(o.at("calls").d).c_str(), o.at("ms").d, jnum(o.at("messages").d).c_str());
  Parser ap(audit);
  printf("  audit summary %s\n", jstr(ap.all().at("summary")).c_str());
}

// The page's workload. The generator is JavaScript's mulberry32 (32-bit integer arithmetic), so corpora match earlier runs.
uint32_t g_seed = 42;
double rnd() {
  g_seed += 0x6d2b79f5u;
  uint32_t t = (g_seed ^ (g_seed >> 15)) * (1u | g_seed);
  t ^= t + (t ^ (t >> 7)) * (61u | t);
  return (double)(t ^ (t >> 14)) / 4294967296.0;
}
template <size_t N> std::string pick(const char* const (&a)[N]) { return a[(size_t)(rnd() * N)]; }
std::vector<std::string> g_ent;
std::string sentence() {
  std::string x = g_ent[(size_t)(rnd() * g_ent.size())], y = g_ent[(size_t)(rnd() * g_ent.size())];
  std::string n = std::to_string(10 * (1 + (int)(rnd() * 50)));
  double r = rnd();
  if (r < 0.22) return x + " depends on " + y + ".";
  if (r < 0.32) return x + " uses " + y + ".";
  if (r < 0.35) return x + " supersedes " + y + ".";
  if (r < 0.40) return x + " blocks " + y + ".";
  if (r < 0.55) return "Latency of " + x + " is " + n + " ms.";
  if (r < 0.65) return rnd() < 0.5 ? x + " is cached." : x + " is not cached.";
  if (r < 0.72) return "However, " + x + " is estimated to handle " + n + " requests.";
  if (r < 0.80) return "We decided to use " + x + " because it is reliable.";
  if (r < 0.83) return x + " is deprecated.";
  if (r < 0.90) return x + " may fail under load unless " + y + " is ready.";
  static const char* const M[] = {"May", "June", "March"};
  std::string m = pick(M);
  return "The " + x + " team reviewed " + y + " in " + m + " with " + n + " engineers.";
}

void page(int n) {
  static const char* const A[] = {"Payment", "Ledger", "Checkout", "Search", "Billing", "Auth", "Report", "Archive", "Inventory", "Pricing", "Shipping", "Notify", "Audit",
                                  "Catalog", "Session", "Media", "Routing", "Fraud", "Loyalty", "Tax"};
  static const char* const B[] = {"Service", "Gateway", "DB", "Cache", "Queue", "Worker", "API", "Index", "Job", "Store", "Cluster", "Proxy", "Engine", "Bus", "Hub"};
  for (auto a : A) for (auto b : B) g_ent.push_back(std::string(a) + " " + b);  // 300 entities
  std::vector<std::pair<std::string, std::string>> docs;
  size_t bytes = 0;
  for (int i = 0; i < n; i++) {
    std::string t = "Date: 2025-" + two(1 + i % 12) + "-" + two(1 + i % 28) + "\n";
    int k = 12 + (int)(rnd() * 10);
    for (int s = 0; s < k; s++) t += (s ? " " : "") + sentence();
    docs.push_back({"doc/" + std::to_string(i), t + "\n"});
    bytes += docs.back().second.size();
  }
  std::vector<std::pair<std::string, double>> rows;
  std::string all;  // every result, one per line, for the digest
  auto keep = [&](const std::string& s) { all += s; all += '\n'; };
  auto time = [&](const std::string& name, std::function<void()> f) { double t = now_ms(); f(); rows.push_back({name, now_ms() - t}); };
  time("analyze every doc", [&] { for (auto& d : docs) keep(analyze_impl(d.second, d.first)); });
  std::string batch;
  for (size_t i = 0; i < docs.size(); i++) batch += (i ? "\x1e" : "") + docs[i].first + "\tc" + std::to_string(i) + "\t" + std::to_string(i) + "\t" + docs[i].second;
  R("reset");
  time("ingest_batch every doc", [&] { keep(R("ingest_batch", batch)); });
  std::vector<std::string> ents;
  J stats = Parser(R("stats")).all();
  for (auto& e : stats.at("entities").a) ents.push_back(e.s);
  time("supersessions + conflicts", [&] { keep(R("supersessions")); keep(R("conflicts")); });
  time("impact of every entity (" + std::to_string(ents.size()) + ")", [&] { for (auto& e : ents) keep(R("impact", e + "\t5")); });
  const char* QS[] = {"What depends on", "Can I trust", "What changed in", "Any conflicts about"};
  double qms[4] = {0, 0, 0, 0};
  time("ask (4 questions x 25 entities)", [&] {
    for (size_t e = 0; e < ents.size() && e < 25; e++)
      for (int q = 0; q < 4; q++) { double t = now_ms(); keep(R("ask", std::string(QS[q]) + " " + ents[e] + "?")); qms[q] += now_ms() - t; }
  });
  for (int q = 0; q < 4; q++) rows.push_back({std::string("  ask \"") + QS[q] + " ...?\" x 25", qms[q]});
  J facts = Parser(R("query", "\t\t\t\t\t\t")).all().at("facts");
  time("qualify every statement (" + std::to_string(facts.a.size()) + ")", [&] { for (auto& f : facts.a) keep(R("qualify", f.at("id").s)); });
  time("impact.report of every entity (" + std::to_string(ents.size()) + ")", [&] { for (auto& e : ents) keep(R("impact.report", e + "\t5")); });
  time("audit", [&] { keep(R("audit")); });
  std::string cs = R("commits");
  J commits = Parser(cs).all();
  time("commits + diff (last two, all)", [&] {
    keep(cs);
    size_t m = commits.a.size();
    if (m >= 2) keep(R("diff", commits.a[m - 2].at("commit").s + "\t" + commits.a[m - 1].at("commit").s));
    keep(R("diff", "\tnow"));
  });
  std::vector<std::string> SEL = {"{}", "{\"has_conflict\":true}", "{\"kind\":\"claim\",\"min_effective_confidence\":0.6}", "{\"qualified\":true}", "{\"superseded\":true}",
    "{\"text\":\"latency\",\"limit\":50}", "{\"as_of\":" + jquote(commits.a[commits.a.size() / 2].at("commit").s) + "}", "{\"entity\":" + jquote(ents[0]) + "}",
    "{\"reachable_from\":{\"entity\":" + jquote(ents[0]) + ",\"max_hops\":3}}"};
  time("select (" + std::to_string(SEL.size()) + " filters)", [&] { for (auto& f : SEL) keep(R("select", f)); });
  time("explain 100 statements", [&] { for (size_t i = 0; i < facts.a.size() && i < 100; i++) keep(R("explain", facts.a[i].at("id").s)); });
  time("rule_violations + conflicts.history", [&] { keep(R("rule_violations")); keep(R("conflicts.history")); });
  time("impact.invalidate of 25 entities", [&] { for (size_t e = 0; e < ents.size() && e < 25; e++) keep(R("impact.invalidate", ents[e])); });
  std::vector<std::string> AQ;
  J audit = Parser(R("audit")).all();
  for (auto& m : audit.at("queries").o) if (m.second.t != 'n') AQ.push_back(jstr(m.second));
  time("audit queries (" + std::to_string(AQ.size()) + " selects)", [&] { for (auto& f : AQ) keep(R("select", f)); });
  time("golden set", [&] { keep(R("golden")); });
  J perf = Parser(R("perf")).all();
  printf("page: %d docs, %zu bytes, %s workers\n", n, bytes, jnum(perf.at("workers").d).c_str());
  size_t w = 0;
  for (auto& r : rows) w = std::max(w, r.first.size());
  for (auto& r : rows) printf("  %-*s  %9.1f ms\n", (int)w, r.first.c_str(), r.second);
  printf("  output %.1f MB\n", all.size() / 1048576.0);
  printf("# bench digest: %d docs %s\n", n, hash(all).c_str());  // the same in every build and with any number of workers
}
// The QPU (src/qpu.cpp): the suite's circuits on 2^n = exp(n ln 2), unfused and fused/batched on the CPU: gates and passes,
// times, throughput, and errors against the f64 reference and the analytic result (f64 and the GPU plan's f32 emulation).
// Then the capsule codec (src/capsule.cpp) over the demo's versions. The digest covers only what every build must agree on
// (counts, sizes, peaks and pass flags), not timings or error magnitudes.
void qpu_capsules() {
  std::string det;
  J b = Parser(R("qpu.bench")).all();
  printf("qpu: backend %s, %s, simd %s, %s workers\n", b.at("backend").s.c_str(), b.at("build").s.c_str(), b.at("simd").s.c_str(), jnum(b.at("workers").d).c_str());
  printf("  %-14s %6s %5s %6s %8s %6s %6s %11s %9s %9s %10s %9s %9s %5s\n", "circuit", "qubits", "batch", "gates", "unfused", "fused", "ratio", "unfused ms",
         "fused ms", "f32 ms", "fused c/s", "err f64", "err f32", "pass");
  for (auto& r : b.at("runs").a) {
    const J& ms = r.at("ms");
    const J& e = r.at("max_abs_err");
    printf("  %-14s %6s %5s %6s %8s %6s %6s %11.2f %9.2f %9.2f %10.1f %9.1e %9.1e %5s\n", r.at("circuit").s.c_str(), jnum(r.at("qubits").d).c_str(),
           jnum(r.at("batch").d).c_str(), jnum(r.at("raw_gates").d).c_str(), jnum(r.at("unfused_steps").d).c_str(), jnum(r.at("fused_steps").d).c_str(),
           jnum(r.at("fusion_ratio").d).c_str(), ms.at("unfused").d, ms.at("fused").d, ms.at("f32_emulation").d, r.at("circuits_per_s").at("fused").d,
           std::max(e.at("fused_vs_reference").d, e.at("fused_vs_analytic").d), std::max(e.at("f32_vs_reference").d, e.at("f32_vs_analytic").d),
           r.at("pass").at("f64").d && r.at("pass").at("f32").d ? "yes" : "NO");
    for (const char* k : {"circuit", "qubits", "batch", "raw_gates", "lowered_ops", "unfused_steps", "fused_steps", "step_kinds", "plan_bytes", "peak", "pass", "exact"})
      det += jstr(r.at(k)) + " ";
    det += "\n";
  }
  // The capsule codec: every demo version encoded and decoded (verified) both ways, repeated.
  const auto vs = cap::demo_versions();
  const int reps = 20;
  size_t rec = 0, jb = 0, wb = 0;
  std::vector<std::string> js, ws;
  double t = now_ms();
  for (int k = 0; k < reps; k++) { js.clear(); for (auto& v : vs) js.push_back(cap::to_json(cap::build(v.commit, v.time, v.record))); }
  const double enc_json = (now_ms() - t) / reps;
  t = now_ms();
  for (int k = 0; k < reps; k++) { ws.clear(); for (auto& v : vs) ws.push_back(cap::to_wire(cap::build(v.commit, v.time, v.record))); }
  const double enc_wire = (now_ms() - t) / reps;
  size_t ok = 0;
  t = now_ms();
  for (int k = 0; k < reps; k++) for (auto& x : js) { cap::Capsule c; std::string why; ok += cap::verify_json(x, c, why); }
  const double dec_json = (now_ms() - t) / reps;
  t = now_ms();
  for (int k = 0; k < reps; k++) for (auto& x : ws) { cap::Capsule c; std::string why; ok += cap::verify_wire(x, c, why); }
  const double dec_wire = (now_ms() - t) / reps;
  for (size_t i = 0; i < vs.size(); i++) { rec += vs[i].record.size(); jb += js[i].size(); wb += ws[i].size(); det += js[i].substr(0, 64) + " " + std::to_string(ws[i].size()) + "\n"; }
  printf("capsules: %zu versions, %zu record bytes; JSON %zu bytes, wire %zu (%.0f%%); verified %zu/%zu\n", vs.size(), rec, jb, wb, 100.0 * wb / rec, ok, 2 * reps * vs.size());
  printf("  encode  JSON %7.2f ms  wire %7.2f ms   (all versions)\n  decode  JSON %7.2f ms  wire %7.2f ms   (verified: rebuilt from the record and compared)\n",
         enc_json, enc_wire, dec_json, dec_wire);
  printf("# qpu digest: %s\n", hash(det).c_str());
}
// Reasoning in the QPU space (src/qreason.cpp) over the bench corpus: each pass classically and with its decisions read off
// the kernels' decoded tables and its products off amplitudes, byte for byte. The digest covers parity, the kernels' sizes and
// the decoding (not timings, nor decision counts, which lazily shared caches can vary with workers).
void qreason() {
  const std::string out = R("qpu.reason", "{\"citations\":4}");
  Parser p(out);
  J r = p.all();
  std::string det;
  printf("qpu reasoning: backend %s; parity %s/%s passes, %s/%s ops; tables %s, batches %s; guardrail products %s (max_abs_err %.1e), paths %s (%.1e); cited %s, linked to capsules %s, rehydrated %s\n",
         r.at("backend").s.c_str(), jnum(r.at("parity").at("passes_agree").d).c_str(), jnum(r.at("parity").at("passes").d).c_str(), jnum(r.at("parity").at("ops_agree").d).c_str(),
         jnum(r.at("parity").at("ops").d).c_str(), r.at("tables_exact").d ? "exact" : "MISMATCH", r.at("batches_exact").d ? "exact" : "MISMATCH", jnum(r.at("guard").at("products").d).c_str(),
         r.at("guard").at("max_abs_err").d, jnum(r.at("paths").at("products").d).c_str(), r.at("paths").at("max_abs_err").d, jnum(r.at("provenance").at("cited").d).c_str(),
         jnum(r.at("provenance").at("linked").d).c_str(), jnum(r.at("provenance").at("rehydrated").d).c_str());
  printf("  %-16s %4s %6s %12s %9s\n", "pass", "ops", "agree", "classical ms", "qpu ms");
  for (auto& x : r.at("passes").a) {
    printf("  %-16s %4zu %6s %12.2f %9.2f\n", x.at("pass").s.c_str(), x.at("ops").a.size(), jnum(x.at("agree").d).c_str(), x.at("ms").at("classical").d, x.at("ms").at("qpu").d);
    det += x.at("pass").s + " " + jstr(x.at("parity")) + " " + jnum(x.at("agree").d) + "\n";
  }
  printf("  %-9s %6s %9s %6s %6s %6s %8s %8s\n", "kernel", "qubits", "monomials", "gates", "fused", "ratio", "patterns", "decoded");
  for (auto& k : r.at("kernels").a) {
    const J& t = k.at("table");
    printf("  %-9s %6s %9s %6s %6s %6s %8s %8s\n", k.at("kernel").s.c_str(), jnum(k.at("qubits").d).c_str(), jnum(k.at("monomials").d).c_str(), jnum(t.at("run").at("raw_gates").d).c_str(),
           jnum(t.at("run").at("fused_steps").d).c_str(), jnum(t.at("run").at("fusion_ratio").d).c_str(), jnum(t.at("patterns").d).c_str(),
           t.at("mismatches_f64").d || t.at("mismatches_f32").d ? "NO" : "exact");
    det += k.at("kernel").s + " " + jnum(k.at("qubits").d) + " " + jnum(k.at("monomials").d) + " " + jnum(t.at("run").at("raw_gates").d) + " " + jnum(t.at("run").at("fused_steps").d) + " " +
           jnum(t.at("mismatches_f64").d) + " " + jnum(t.at("mismatches_f32").d) + "\n";
  }
  for (auto& b : r.at("batches").a) printf("  batch %-9s %5s items, %s mismatches, %.2f ms\n", b.at("kernel").s.c_str(), jnum(b.at("items").d).c_str(), jnum(b.at("mismatches").d).c_str(), b.at("ms").d);
  det += jstr(r.at("tables_exact")) + jstr(r.at("batches_exact")) + jstr(r.at("parity").at("all")) + jstr(r.at("guard").at("within_tolerance")) + jstr(r.at("paths").at("within_tolerance"));
  printf("# qreason digest: %s\n", hash(det).c_str());
}
// The single-plan pipeline (src/qpipe.cpp) over the bench corpus: every pass in one upload and one readback, run on the CPU
// fallback (the same plan bytes the WebGPU kernel runs), then plans of growing size for the backend crossover. The digest covers
// what every build must agree on: parity, the plan's shape and the masks' counts (not timings, nor the plan hash: its matrices
// come from libm, which may differ in the last place between builds).
void pipeline() {
  const std::string out = R("qpu.pipeline", "{\"citations\":0,\"verify\":true}");
  Parser p(out);
  J r = p.all();
  if (r.at("error").t == 's') { printf("qpu pipeline: %s\n", r.at("error").s.c_str()); return; }
  const J &pl = r.at("plan"), &fu = r.at("fusion"), &pa = r.at("parity"), &cpu = r.at("telemetry").at("cpu"), &lc = r.at("lifecycle");
  printf("qpu pipeline: %s capsules, %s decision rows, %s dispatches in %s compute passes, %s upload, %s readback; %s gates -> %s state passes (%sx, %s tiles)\n",
         jnum(pl.at("capsules").d).c_str(), jnum(pl.at("decision_rows").d).c_str(), jnum(pl.at("dispatches").d).c_str(), jnum(pl.at("compute_passes").d).c_str(),
         jnum(pl.at("uploads").d).c_str(), jnum(pl.at("readbacks").d).c_str(), jnum(fu.at("raw_gates").d).c_str(), jnum(fu.at("state_passes").d).c_str(),
         jnum(fu.at("fusion_ratio").d).c_str(), jnum(fu.at("tiles").d).c_str());
  printf("  parity: classical %s, decisions %s, sparse %s, lifecycle %s, fusion %s (fused vs unfused %.1e, vs analytic %.1e); all %s\n",
         pa.at("classical").at("identical").d ? "identical" : "MISMATCH", r.at("decisions").at("exact").d ? "exact" : "MISMATCH",
         pa.at("sparse").at("decisions_identical").d ? "identical" : "MISMATCH", pa.at("lifecycle").t == 'b' ? (pa.at("lifecycle").d ? "identical" : "MISMATCH") : "off",
         pa.at("fusion").at("pass").d ? "pass" : "FAIL", pa.at("fusion").at("max_abs_err").at("fused_vs_unfused").d, pa.at("fusion").at("max_abs_err").at("fused_vs_analytic").d,
         pa.at("all").d ? "true" : "FALSE");
  printf("  cpu fallback %.2f ms:", cpu.at("total_ms").d);
  for (auto& kv : cpu.at("stages_ms").o) printf(" %s %.2f", kv.first.c_str(), kv.second.d);
  printf("; record %.2f ms, build %.2f ms; amplitudes %s\n", r.at("telemetry").at("record_ms").d, r.at("telemetry").at("build_ms").d, jnum(pl.at("amp_peak").d).c_str());
  std::string det = jstr(pa.at("all")) + jstr(pa.at("classical").at("identical")) + jstr(r.at("decisions").at("exact")) + jstr(pa.at("fusion").at("pass")) + " " +
                    jnum(pl.at("capsules").d) + " " + jnum(pl.at("decision_rows").d) + " " + jnum(pl.at("compute_passes").d) + " " + jstr(r.at("masks")) + " " +
                    (lc.t == 'o' ? jstr(lc.at("summary")) + jstr(lc.at("identical")) : std::string("null")) + "\n";
  printf("  %-6s %11s %10s %10s\n", "items", "amplitudes", "dispatches", "cpu ms");
  for (int items : {1, 16, 256, 1024}) {
    const std::string so = R("qpu.pipeline", "{\"sweep\":" + std::to_string(items) + "}");
    Parser q(so);
    J s = q.all();
    printf("  %-6d %11s %10s %10.2f%s\n", items, jnum(s.at("amplitudes").d).c_str(), jnum(s.at("dispatches").d).c_str(), s.at("cpu_ms").d, s.at("decisions_exact").d ? "" : "  MISMATCH");
    det += std::to_string(items) + " " + jnum(s.at("amplitudes").d) + " " + jstr(s.at("decisions_exact")) + "\n";
  }
  // The same plan with adaptive parameters: register widths from the data, underflow-safe chunks, fused rotations far from every
  // boundary; the masks must be the same and the traces deterministic.
  {
    const std::string ao = R("qpu.pipeline", "{\"citations\":0,\"adaptive\":true}");
    Parser q(ao);
    J a = q.all();
    const J& ad = a.at("adaptive");
    printf("  adaptive: %s lanes (%s coarse, %s full, %s none), widths %s, amplitudes %s -> %s (%s%% fewer), %s dispatches, guardrails %.2f ms, parity %s, %s traces %s\n",
           jnum(ad.at("lanes").d).c_str(), jnum(ad.at("resolution").at("coarse").d).c_str(), jnum(ad.at("resolution").at("full").d).c_str(), jnum(ad.at("resolution").at("none").d).c_str(),
           jstr(ad.at("n_eff")).c_str(), jnum(ad.at("amplitudes").at("fixed").d).c_str(), jnum(ad.at("amplitudes").at("adaptive").d).c_str(), jnum(ad.at("amplitudes").at("saved_pct").d).c_str(),
           jnum(a.at("plan").at("dispatches").d).c_str(), a.at("telemetry").at("cpu").at("stages_ms").at("guardrails").d, a.at("parity").at("all").d ? "all" : "MISMATCH", jnum(ad.at("trace_count").d).c_str(), ad.at("trace_digest").s.c_str());
    det += jstr(a.at("parity").at("all")) + jstr(a.at("masks")) + jstr(ad.at("amplitudes")) + ad.at("trace_digest").s + "\n";
  }
  const std::string to = R("qpu.telemetry", "");
  Parser t(to);
  J tj = t.all();
  printf("  crossover: %s (default %s amplitudes)\n", tj.at("crossover").t == 'd' ? jnum(tj.at("crossover").d).c_str() : "not measured on a GPU here", jnum(tj.at("default_crossover").d).c_str());
  printf("# qpipe digest: %s\n", hash(det).c_str());
}
}  // namespace

int main(int argc, char** argv) {
  int n = argc > 1 ? atoi(argv[1]) : 400;
  if (n < 2) n = 2;
  notes(n);
  page(n);
  qpu_capsules();
  qreason();
  pipeline();
  return 0;
}
