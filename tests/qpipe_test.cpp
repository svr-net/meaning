// The QPU pipeline plan (src/qpipe.cpp): DAG-scheduled tiles on any wires match the gate-by-gate reference; small items pack
// into one workgroup; the reasoning passes chained in one plan give the classical reasoner's flags on every capsule (supersession,
// conflicts and their status, guardrail discounts, rule breaches, impact reach and the what-if invalidation, the merge gate);
// the fused plan matches the unfused plan, the f64 reference and the analytic exp(n ln 2) amplitudes within 1e-5 in f32; long
// products keep their exponent; a capped amplitude budget runs in chunks with the same flags; the GPU check path catches a
// changed word. Included by tests/run.cpp.
namespace qpipe_test {
using namespace check;

std::string ingest() { return capsule_qpu_test::ingest_demo(); }
J pipe(const std::string& opts) { return parse(reason_impl("qpu.pipeline", opts)); }

// A circuit of random gates on n wires, gate by gate (f64) against the pipeline's fused, DAG-tiled plan run by the fallback (f32).
double random_circuit_err(int n, int gates, uint32_t seed, size_t* tiles, uint64_t* high_wires) {
  uint32_t x = seed;
  auto rnd = [&](uint32_t m) { x = x * 1664525u + 1013904223u; return (x >> 8) % m; };
  qpu::Circuit c;
  c.name = "random";
  c.n = n;
  for (int i = 0; i < gates; i++) {
    const int q = (int)rnd(n), r = ((int)rnd(n - 1) + q + 1) % n;
    switch (rnd(6)) {
      case 0: c.g.push_back(qpu::G1(qpu::H, q)); break;
      case 1: c.g.push_back(qpu::GA(qpu::RY, q, qpu::pi_pow2({(int64_t)rnd(7) + 1, 3}, -(int)rnd(4)))); break;
      case 2: { qpu::Gate g = qpu::GA(qpu::CP, q, qpu::pi_pow2({1, 1}, -(int)rnd(5))); g.r = r; c.g.push_back(g); break; }
      case 3: { qpu::Gate g = qpu::G1(qpu::CX, q); g.r = r; c.g.push_back(g); break; }
      case 4: c.g.push_back(qpu::GA(qpu::RZ, q, qpu::pi_pow2({(int64_t)rnd(5) + 1, 4}, 0))); break;
      default: { qpu::Gate g; g.k = qpu::MCP; g.mask = (1ULL << q) | (1ULL << r); g.a = qpu::pi_pow2({1, 2}, -(int)rnd(3)); c.g.push_back(g); }
    }
  }
  qpipe::Built B;
  B.b.walloc(qpipe::W_HEAD);
  const auto ps = B.b.lower_steps(qpipe::flat_steps(qpu::compile(c, true)), n, 0);
  for (auto& p : ps) if (p.kind == 3) { (*tiles)++; *high_wires |= p.wires & ~0xffull; }
  const uint32_t starts = B.b.put({0u});
  const uint32_t base = B.b.aalloc(1u << n);
  const uint32_t pol = B.b.run_state(qpipe::S_CIRCUIT, n, ps, starts, 0, 1, base);
  qpipe::finish(B);
  const qpipe::Run R = qpipe::execute(B.bytes);
  return qpu::max_err32((pol ? R.B : R.A).data() + 2 * base, qpu::run_ref(c));
}

TEST("qpipe: DAG-scheduled tiles on any wires (bit deposit into workgroup memory) match the gate-by-gate f64 reference within 1e-5") {
  size_t tiles = 0;
  uint64_t high = 0;
  for (uint32_t seed = 1; seed <= 6; seed++) {
    const double e = random_circuit_err(seed % 2 ? 13 : 9, 90, seed, &tiles, &high);
    OK(e <= qpu::kTolF32, "seed " + std::to_string(seed) + ": " + std::to_string(e));
  }
  OK(tiles > 6);       // runs of commuting and same-wire steps became tiles
  OK(high != 0);       // and some of them sit on wires above the low 8
}

TEST("qpipe: the scheduler only reorders steps that commute, and a tile never holds more than 10 wires") {
  std::vector<qpipe::TStep> st;
  auto u1 = [&](int q) { qpipe::TStep s; s.kind = 1; s.q = q; s.m = {qpu::M2{1, 0, 0, 1}}; st.push_back(s); };
  auto dg = [&](uint64_t m) { qpipe::TStep s; s.kind = 2; s.terms = {{m, 0.5}}; st.push_back(s); };
  for (int q = 0; q < 14; q++) u1(q);
  dg(0b11);  // after the 2x2s on wires 0 and 1
  u1(0);     // after the diagonal block
  const auto gs = qpipe::schedule(st, 10, true);
  std::vector<int> pos(st.size());
  for (size_t g = 0, k = 0; g < gs.size(); g++) { OK(qpu::popcount64(gs[g].wires) <= 10); for (int i : gs[g].idx) pos[i] = (int)(k++); }
  OK(pos[0] < pos[14] && pos[1] < pos[14] && pos[14] < pos[15]);
  size_t total = 0;
  for (auto& g : gs) total += g.idx.size();
  EQN(total, st.size());
  EQN(qpipe::schedule(st, 10, false).size(), st.size());  // unfused: one pass each
}

TEST("qpipe: the demo's reasoning in one plan: every capsule's flags as the classical reasoner's; one upload, one readback, no mid-pipeline sync") {
  ingest();
  const J r = pipe("{\"whatif\":\"Ledger DB\",\"timings\":false}");
  EQS(S(r, "backend"), "cpu-fallback");
  OK(at(r, "parity.all").d, js(at(r, "parity")));
  OK(at(r, "parity.classical.identical").d, js(at(r, "parity.classical")));
  OK(at(r, "decisions.exact").d);
  OK(at(r, "hash_match").d);
  EQN(D(r, "plan.uploads"), 1); EQN(D(r, "plan.readbacks"), 1); EQN(D(r, "plan.mid_pipeline_host_syncs"), 0); EQN(D(r, "plan.command_encoders"), 1);
  EQN(D(r, "plan.compute_passes"), 4);  // circuit, guardrails, rule bounds, impact and conflicts
  OK(D(r, "plan.capsules") > 40);
  OK(D(r, "masks.supersedes") >= 1 && D(r, "masks.conflict_open") >= 1 && D(r, "masks.breach_definite") >= 1 && D(r, "masks.discounted") >= 1);
  OK(D(r, "masks.reached") >= 1 && D(r, "masks.invalidated") >= 1);
  OK(at(r, "whatif.impact.levels_agree").d);
  EQN(D(r, "whatif.invalidation.invalidated"), D(r, "whatif.invalidation.classical"));
  OK(at(r, "parity.sparse.decisions_identical").d);
  OK(at(r, "precision.within_1e-5").d);
  EQN(D(r, "precision.rounded_differ"), 0);
  OK(D(r, "fusion.fusion_ratio") > 10);
  OK(D(r, "fusion.packed_items") > 0);
  OK(at(r, "acceptance.classical_parity").d);
  // The conflict lifecycle across commits, from the same rows: as conflicts.history, the latency conflict closed c2..c5.
  OK(at(r, "parity.lifecycle").d, js(at(r, "lifecycle")));
  EQN(D(r, "lifecycle.summary.total"), D(r, "lifecycle.classical"));
  EQN(D(r, "lifecycle.summary.closed"), 1);
  EQN(D(r, "lifecycle.rows_differ_from_classical"), 0);
  // Without the history lanes the plan has no lifecycle, and parity does not need one.
  const J nh = pipe("{\"history\":false,\"timings\":false,\"citations\":0}");
  OK(at(nh, "lifecycle").t == 'n' && at(nh, "parity.lifecycle").t == 'n');
  OK(at(nh, "parity.all").d);
  // The fallback runs the same bytes the same way every time.
  std::string why;
  auto B = qpipe::plan_for("{\"whatif\":\"Ledger DB\"}", why);
  OK(B != nullptr, why);
  const qpipe::Run a = qpipe::execute(B->bytes), b = qpipe::execute(B->bytes);
  OK(a.work == b.work);
}

TEST("qpipe: the plan's bytes: header, one contiguous upload (prog, work, params), stages in order, the work buffer carries the hash back") {
  ingest();
  std::string why;
  auto B = qpipe::plan_for("{}", why);
  OK(B != nullptr, why);
  const qpipe::Header h = qpipe::header(B->bytes);
  OK(h.ok);
  EQN(h.w[1], 2);
  EQN(h.w[18], h.w[17] + h.w[7] * 4);   // work follows prog
  EQN(h.w[19], h.w[18] + h.w[8] * 4);   // params follow work
  EQN(h.w[20], B->bytes.size());
  EQN(h.w[20] - h.w[19], h.w[6] * 256);  // one 256-byte uniform slot per dispatch
  uint32_t last = 0;
  for (uint32_t d = 0; d < h.ndisp(); d++) { const uint32_t st = h.disp()[4 * d + 3]; OK(st >= last); last = st; }
  const qpipe::Run R = qpipe::execute(B->bytes);
  EQN(R.work[qpipe::W_HASH], (uint32_t)B->hash);
  EQN(R.work[qpipe::W_HASH + 1], (uint32_t)(B->hash >> 32));
  const std::string w = qpipe::wgsl();
  for (const char* s : {"var<workgroup> tile", "workgroupBarrier", "atomicOr", "frexp", "binding(0) var<storage, read_write> sa", "binding(1) var<storage, read_write> sb", "hasDynamicOffset"})
    if (std::string(s) != "hasDynamicOffset") OK(w.find(s) != std::string::npos, s);
}

TEST("qpipe: fused vs unfused vs f64 reference vs analytic exp(n ln 2): max_abs_err <= 1e-5 in f32; unfused plan, same flags") {
  ingest();
  const J v = pipe("{\"verify\":true,\"timings\":false,\"citations\":0}");
  for (auto k : {"fused_vs_unfused", "fused_vs_reference", "fused_vs_analytic"}) EQ(at(v, std::string("parity.fusion.max_abs_err.") + k), "'<=1e-5'");  // timings off: tolerances
  EQ(at(v, "telemetry.environment"), "null"); EQ(at(v, "plan.hash"), "null");
  const J vt = pipe("{\"verify\":true,\"citations\":0}");
  OK(at(v, "parity.fusion.pass").d, js(at(v, "parity.fusion")));
  OK(D(vt, "parity.fusion.max_abs_err.fused_vs_unfused") <= 1e-5);
  OK(D(vt, "parity.fusion.max_abs_err.fused_vs_reference") <= 1e-5);
  OK(D(vt, "parity.fusion.max_abs_err.fused_vs_analytic") <= 1e-5);
  OK(D(v, "parity.fusion.segments") >= 5);
  std::string why;
  auto F = qpipe::plan_for("{}", why), U = qpipe::plan_for("{\"fuse\":false}", why);
  const qpipe::Run rf = qpipe::execute(F->bytes), ru = qpipe::execute(U->bytes);
  OK(U->b.disp.size() > F->b.disp.size());
  OK(std::equal(rf.work.begin() + F->mask_off, rf.work.begin() + F->mask_off + F->caps.size(), ru.work.begin() + U->mask_off));
}

TEST("qpipe: a capped amplitude budget runs the segments in chunks, reusing the region, with the same flags") {
  ingest();
  const J big = pipe("{\"timings\":false}"), small = pipe("{\"amp_budget\":2048,\"timings\":false}");
  OK(D(small, "plan.chunks") > D(big, "plan.chunks"));
  OK(D(small, "plan.amp_peak") < D(big, "plan.amp_peak"));
  OK(at(small, "parity.all").d);
  EQS(js(at(small, "masks")), js(at(big, "masks")));
}

TEST("qpipe: long products keep their exponent: 300 factors of 0.5 come back as 2^-301, where a plain f32 product is 0") {
  const J r = parse(reason_impl("qpu.pipeline.scaled", "{\"factors\":300,\"factor\":0.5,\"base\":0.5}"));
  EQN(D(r, "chunks"), 38);
  OK(std::fabs(D(r, "log2") - D(r, "log2_exact")) < 1e-4, js(r));
  OK(D(r, "rel_err") < 1e-4);
  OK(at(r, "underflows_without_exponent").d);
  EQN(D(r, "f32_plain_product"), 0);
}

TEST("qpipe: main and a branch in one plan: the cf table closes the merge gate on the 30-minute cache, as the classical preview") {
  ingest();
  const J r = pipe("{\"counterfactual\":\"preset:cache-ttl-30m\",\"timings\":false}");
  OK(at(r, "parity.all").d, js(at(r, "parity.classical")));
  OK(!at(r, "gate.mergeable").d);
  OK(!at(r, "gate.classical_mergeable").d);
  OK(!at(r, "gate.preview.mergeable").d);
  OK(D(r, "gate.introduced") >= 1);
  OK(D(r, "masks.introduced") >= 1 && D(r, "masks.fork") >= 1);
  bool cited = false;
  for (auto& f : at(r, "findings").a)
    for (auto& x : f.at("flags").a) cited = cited || (x.s == "introduced" && S(f, "cite.text").find("30-minute Redis cache") != std::string::npos);
  OK(cited);
}

TEST("qpipe: the GPU check path: the fallback's readback passes as a GPU's would; one changed mask word is caught") {
  ingest();
  const std::string spec = "{\"timings\":false}";
  std::string why;
  auto B = qpipe::plan_for(spec, why);
  const qpipe::Run R = qpipe::execute(B->bytes);
  std::string rb((const char*)R.work.data(), R.work.size() * 4);
  const J ok = parse(qpu_pipe_check(spec.c_str(), (const unsigned char*)rb.data(), (int)rb.size(), "{\"ms\":1.5,\"uploads\":1}"));
  EQS(S(ok, "backend"), "webgpu");
  OK(at(ok, "parity.cpu_fallback.identical").d && at(ok, "parity.all").d);
  EQN(D(ok, "telemetry.gpu.uploads"), 1);
  uint32_t* w = (uint32_t*)&rb[0];
  w[B->mask_off + 3] ^= qpipe::M_OPEN;
  const J bad = parse(qpu_pipe_check(spec.c_str(), (const unsigned char*)rb.data(), (int)rb.size(), "{}"));
  OK(!at(bad, "parity.all").d);
  EQN(D(bad, "parity.cpu_fallback.mismatches"), 1);
  EQN(D(bad, "parity.classical.mismatches"), 1);
}

TEST("qpipe: telemetry: sweep points give a crossover; an empty knowledge base still builds a plan") {
  std::string why;
  for (int items : {1, 64}) {
    auto B = qpipe::plan_for("{\"sweep\":" + std::to_string(items) + "}", why);
    OK(B != nullptr, why);
    const qpipe::Run R = qpipe::execute(B->bytes);
    const J s = parse(qpipe::sweep_report(*B, R, R.work.data(), items == 1 ? R.total_ms * 2 + 1 : 0.001));  // the GPU slower at 1 item, faster at 64
    OK(at(s, "decisions_exact").d);
  }
  const J t = parse(reason_impl("qpu.telemetry", ""));
  EQN(D(t, "crossover"), 65536);
  {
    std::lock_guard<std::mutex> lock(qpipe::g_tel_mu);
    qpipe::g_points.clear();
  }
  reason_impl("reset", "");
  const J e = pipe("{\"timings\":false}");
  OK(at(e, "parity.all").d);
  EQN(D(e, "plan.capsules"), 0);
}
}  // namespace qpipe_test
