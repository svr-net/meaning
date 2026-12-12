// The engine mode: Classical, QPU Space or Parity, for the reasoning the page and the CLI run (ops engine, engine.begin,
// engine.status, engine.end).
//
// A session wraps ordinary reasoner calls. engine.begin sets the mode and builds the batch's pipeline plan (src/qpipe.cpp)
// from the ops it is told about. Its options come from those ops: a select's reachable_from and effective_confidence_below
// become the plan's reach walk and threshold, impact.invalidate its what-if entity, counterfactuals its branches (main and
// every branch in one plan) and fork ops the store's fork. The plan is uploaded once and read back once. On the CPU fallback
// that is one run of the plan's bytes. With WebGPU the page runs the same bytes and hands the readback in (qpu_pipe_check);
// the session reads its masks from whichever ran.
// Every reasoning op until engine.end then runs in the session's mode:
// - classical: the reasoner as it always runs;
// - qpu: in the QPU space (src/qreason.cpp): every decision from the kernels' decoded tables, every guardrail and
//   path product off an amplitude, and select's reach and below-threshold filters read off the plan's masks (the device's
//   breadth-first levels and guardrail products), so the selection is the device's; the JSON plan, the answer's shape and
//   its provenance (source, commit, span, register) stay the classical records', exact, never floats;
// - parity: both, compared byte for byte; the classical answer is returned, and every difference is kept: the JSON paths
//   that differ, whether the citations are the same, the products' error against f64.
// The plan's own checks (its masks against the classical reasoner's, the decision rows, the conflict lifecycle, each
// branch's merge gate, the GPU against the CPU fallback) are part of the status, with the upload, readback and fusion counts.
//
// Switching modes swaps the reasoner's derived caches (scan, guardrails, edge judgment, graphs) instead of rebuilding them:
// each mode keeps its own while the knowledge is unchanged.

namespace {
namespace eng {
enum Mode { CLASSICAL, QPU, PARITY };
const char* mode_name(Mode m) { return m == QPU ? "qpu" : m == PARITY ? "parity" : "classical"; }

// The ops a session runs in its mode: those that read the knowledge (on main, or under fork. on the fork).
bool routable(const std::string& op) {
  static actor::Lazy<const std::set<std::string>> ops_;
  const std::set<std::string>& ops = ops_([] { return std::set<std::string>{"stats", "contexts", "query", "entity", "history", "diff", "supersessions", "caveats", "qualify", "conflicts",
                                            "conflicts.history", "rule_violations", "rule.build", "rule_check", "impact.invalidate", "traverse", "impact",
                                            "traverse.compact", "impact.compact", "impact.report", "budgets", "tradeoffs", "caches", "graph", "loops", "ask",
                                            "explain", "select", "audit", "violations", "violations.resolved", "counterfactual"}; });
  return ops.count(op.rfind("fork.", 0) == 0 ? op.substr(5) : op) > 0;
}

uint64_t fingerprint() { return qpipe::kb_fingerprint(); }

// One mode's derived caches, kept aside while the other mode's are in the store. Every member of Derived and the graphs
// (graph() walks only walkable edges, which the edge decisions decide).
struct Caches {
  std::map<std::string, Graph> graphs;
  std::shared_ptr<const Guards> guards;
  std::shared_ptr<const Scan> scan;
  std::shared_ptr<ScanState> scan_state;
  std::shared_ptr<const std::unordered_map<std::string, size_t>> current_ids;
  std::shared_ptr<const EdgeJudgment> edges;
  std::shared_ptr<const std::unordered_map<std::string, int>> mentions;
  void swap_with(KB& kb) {
    std::swap(graphs, kb.graphs); std::swap(guards, kb.d.guards); std::swap(scan, kb.d.scan); std::swap(scan_state, kb.d.scan_state);
    std::swap(current_ids, kb.d.current_ids); std::swap(edges, kb.d.edges); std::swap(mentions, kb.d.mentions);
  }
  void clear() { Caches empty; std::swap(*this, empty); }
};

// The rounding boundary of "effective confidence below t": the reasoner rounds a product c to max(0.05, round(1000 c) / 1000),
// so the rounded value is below t (t > 0.05) exactly when c < (ceil(1000 t) - 0.5) / 1000; nothing is when t <= 0.05.
double below_boundary(double t) {
  if (!(t > 0.05)) return 0;
  const double T = t * 1000, r = std::round(T);
  return ((std::fabs(T - r) < 1e-6 ? r : std::ceil(T)) - 0.5) / 1000;
}

// A plan the session ran, with what came back.
struct PlanRun {
  std::shared_ptr<qpipe::Built> B;
  std::string spec;
  qpipe::Run cpu;
  qpipe::GpuRun gpu;
  bool on_gpu = false, reused = false;
  std::vector<int> gmain;  // statement -> its main guard lane (-1: none)
  std::string report;      // the plan's report (its own checks), made once
  J rep;
  const uint32_t* words() const { return on_gpu ? gpu.words.data() : cpu.work.data(); }
};

struct Session;
struct SessionMasks : qr::Masks {
  Session* s = nullptr;
  bool reach(const KB& kb, const std::string& start, const std::string& preds, const std::string& dir, int hops, std::set<std::string>& out) override;
  int below(const KB& kb, const Fact& f, double t) override;
};

struct OpRecord { std::string op, arg; int identical = -1; bool masked = false; double ms_c = 0, ms_q = 0; };
struct Mismatch { std::string op, arg, paths; bool citations = true; size_t cc = 0, cq = 0; };

struct Session {
  bool active = false, inside = false, timings = true, want_gpu = true, adaptive = false;
  Mode mode = CLASSICAL, cur = CLASSICAL;
  qr::Mode caller{};
  uint64_t fp = 0;
  Caches other;  // the mode not installed now
  qpipe::Options base;
  std::string base_spec;
  std::vector<std::shared_ptr<PlanRun>> plans;  // this session's, in order; the last is the current one
  size_t built = 0, reused = 0;
  std::vector<OpRecord> ops;
  std::vector<Mismatch> mismatches;
  size_t identical = 0, compared = 0, cites_c = 0, cites_q = 0, cite_diff = 0;
  std::atomic<uint64_t> reach_walks{0}, below_device{0}, below_host{0};
  const char* backend = "classical";
  SessionMasks masks;
  std::string label;
};
Session S;
std::string g_begin_arg;  // the last engine.begin, so a pause can open the same session again

// Plans by spec and knowledge, across sessions: re-rendering a panel reuses its plan and its readback.
std::map<std::string, std::shared_ptr<PlanRun>> g_runs;

void install(Mode m) {
  if (m == CLASSICAL) { for (auto& t : qr::table) t = nullptr; qr::amp = false; return; }
  const bool gpu = S.want_gpu && qr::gpu_all();
  for (auto& d : qr::defs()) qr::table[d.id] = gpu ? qr::g_tab[d.id].gpu.data() : qr::cpu_table(d).data();
  qr::amp = true;
  S.backend = gpu ? "webgpu" : "cpu-fallback";
}
// Put a mode's tables and caches in place (classical or the QPU space; parity alternates).
void to(Mode m) {
  if (m == PARITY) m = QPU;
  const uint64_t f = fingerprint();
  if (f != S.fp) { S.other.clear(); S.fp = f; }  // the knowledge changed: the aside caches are stale
  if (m == S.cur) { install(m); return; }
  install(m);
  S.other.swap_with(g_kb);
  if (g_has_fork) changed(g_fork, true);
  S.cur = m;
}

std::string spec_json(const qpipe::Options& o) {
  std::string s = "{\"timings\":" + std::string(S.timings ? "true" : "false") + ",\"citations\":0,\"history\":true";
  if (S.adaptive) s += ",\"adaptive\":true";
  if (!o.whatif.empty()) s += ",\"whatif\":" + jquote(o.whatif);
  if (o.threshold != 0.5) s += ",\"threshold\":" + jnum(o.threshold);
  if (!o.counterfactuals.empty()) { s += ",\"counterfactuals\":["; for (size_t i = 0; i < o.counterfactuals.size(); i++) s += (i ? "," : "") + jquote(o.counterfactuals[i]); s += "]"; }
  if (o.fork) s += ",\"fork\":true";
  if (!o.reach_entity.empty())
    s += ",\"reach\":{\"entity\":" + jquote(o.reach_entity) + ",\"predicates\":" + jquote(o.reach_preds) + ",\"direction\":" + jquote(o.reach_dir) + ",\"max_hops\":" + std::to_string(o.reach_hops) + "}";
  return s + "}";
}

// What the plan of a batch holds, from its ops.
void derive(qpipe::Options& o, const std::string& op, const std::string& arg) {
  const bool fork = op.rfind("fork.", 0) == 0;
  const std::string b = fork ? op.substr(5) : op;
  if (fork || b == "violations" || b == "violations.resolved") o.fork = true;
  if (fork) return;
  if (b == "impact.invalidate" && o.whatif.empty()) {
    auto v = split(arg, 2);
    if (!v.empty() && !v[0].empty() && (v.size() < 2 || v[1] != "relation")) o.whatif = v[0];
  }
  if (b == "counterfactual" && !arg.empty() && o.counterfactuals.size() + 1 < qpipe::kMaxBranches &&
      std::find(o.counterfactuals.begin(), o.counterfactuals.end(), arg) == o.counterfactuals.end())
    o.counterfactuals.push_back(arg);
  if (b == "select") {
    const std::string in = arg.empty() ? "{}" : arg;
    Parser p(in);
    J j = p.all();
    if (!p.ok || j.t != 'o') return;
    const J& rf = j.at("reachable_from");
    if (rf.t == 'o' && rf.at("entity").t == 's' && o.reach_entity.empty()) {
      const int h = rf.at("max_hops").t == 'd' ? (int)rf.at("max_hops").d : 3;
      if (h <= 15) {
        o.reach_entity = rf.at("entity").s;
        o.reach_preds = rf.at("predicates").s;
        o.reach_dir = rf.at("direction").s.empty() ? "out" : rf.at("direction").s;
        o.reach_hops = h > 0 ? h : 3;
      }
    }
    if (j.at("effective_confidence_below").t == 'd' && o.threshold == 0.5) o.threshold = below_boundary(j.at("effective_confidence_below").d);
  }
}

// The plan for options: one already run for this knowledge, else built (classically) and run once on the CPU fallback.
std::shared_ptr<PlanRun> plan(const qpipe::Options& o, std::string& why) {
  const std::string spec = spec_json(o);
  const uint64_t f = fingerprint();
  const std::string key = spec + "|" + std::to_string(f);
  auto it = g_runs.find(key);
  std::shared_ptr<PlanRun> r;
  if (it != g_runs.end()) { r = it->second; S.reused++; r->reused = true; }
  else {
    const Mode was = S.cur;
    to(CLASSICAL);  // a plan's expected masks are the classical reasoner's
    auto B = qpipe::plan_for(spec, why);
    to(was);
    if (!B) return nullptr;
    r = std::make_shared<PlanRun>();
    r->B = B; r->spec = spec;
    r->cpu = qpipe::execute(B->bytes);
    r->gmain.assign(B->caps.size(), -1);
    for (size_t g = 0; g < B->guards.size(); g++) if (B->guards[g].branch == 0) r->gmain[B->guards[g].cap] = (int)g;
    if (g_runs.size() >= 6) g_runs.erase(g_runs.begin());
    g_runs[key] = r;
    S.built++;
  }
  S.plans.push_back(r);
  return r;
}
// The GPU's readback of the plan, when the page ran it there (the CPU fallback's otherwise).
void pick_backend(PlanRun& r) {
  if (!r.on_gpu && qpipe::gpu_run_of(r.B->hash, r.B->fp, r.gpu)) { r.on_gpu = true; r.report.clear(); }
}
const J& plan_report(PlanRun& r) {
  pick_backend(r);
  if (r.report.empty()) {
    r.report = qpipe::report(*r.B, r.cpu, r.on_gpu ? r.gpu.words.data() : nullptr, r.on_gpu ? r.gpu.telemetry : std::string(), nullptr, 0);
    Parser p(r.report);
    r.rep = p.all();
  }
  return r.rep;
}

// The plan among this session's that walks from `start` as asked (the latest first).
std::shared_ptr<PlanRun> walk_plan(const std::string& start, const std::string& preds, const std::string& dir, int hops) {
  for (auto it = S.plans.rbegin(); it != S.plans.rend(); ++it) {
    const qpipe::Options& o = (*it)->B->opt;
    if (!o.reach_entity.empty() && (*it)->B->reach_root == start && o.reach_preds == preds && o.reach_dir == dir && o.reach_hops == hops) return *it;
  }
  return nullptr;
}
bool SessionMasks::reach(const KB& kb, const std::string& start, const std::string& preds, const std::string& dir, int hops, std::set<std::string>& out) {
  if (&kb != &g_kb) return false;
  auto r = walk_plan(start, preds, dir, hops);
  if (!r) return false;
  const uint32_t* w = r->words();
  out.insert(start);
  for (uint32_t v = 0; v < r->B->nodes; v++) {
    const uint32_t d = w[r->B->dist_final + v];
    if (d != qpipe::kInf && d <= (uint32_t)hops) out.insert(r->B->node_names[v]);
  }
  s->reach_walks++;
  return true;
}
int SessionMasks::below(const KB& kb, const Fact& f, double t) {
  if (&kb != &g_kb || s->plans.empty()) return -1;
  // The plan whose threshold is this t's boundary (the select's own, or the batch's).
  const double thr = below_boundary(t);
  std::shared_ptr<PlanRun> r;
  for (auto it = s->plans.rbegin(); it != s->plans.rend(); ++it) if ((*it)->B->opt.threshold == thr) { r = *it; break; }
  if (!r) { s->below_host++; return -1; }
  auto c = r->B->cap_of.find(&f);
  if (c == r->B->cap_of.end() || r->gmain[c->second] < 0) { s->below_host++; return -1; }
  const uint32_t* w = r->words();
  const int g = r->gmain[c->second];
  const double v = std::ldexp((double)qpu::bitsf(w[r->B->obs_off + 2 * g]), (int)w[r->B->obs_off + 2 * g + 1]);
  // Within the device's error of the boundary (relative 1e-5, checked by the plan): decided on the host.
  if (std::fabs(v - thr) <= 2e-5 * std::max(thr, v)) { s->below_host++; return -1; }
  s->below_device++;
  return (w[r->B->mask_off + c->second] & qpipe::M_BELOW) ? 1 : 0;
}

// A select's reach walk and threshold on the device: a plan of the session holds them, or one is built for them first (its
// own upload and readback), before the select runs.
void prepare(const std::string& op, const std::string& arg) {
  if (op != "select" || S.plans.empty()) return;
  qpipe::Options need;  // only what the select reads (no branches, no fork)
  derive(need, op, arg);
  need.fork = false;
  if (need.reach_entity.empty() && need.threshold == 0.5) return;  // nothing for the device to decide
  const std::string start = need.reach_entity.empty() ? "" : lookup(g_kb, need.reach_entity);
  for (auto& r : S.plans) {
    const qpipe::Options& o = r->B->opt;
    const bool walk = need.reach_entity.empty() || (!o.reach_entity.empty() && r->B->reach_root == start && o.reach_preds == need.reach_preds && o.reach_dir == need.reach_dir && o.reach_hops == need.reach_hops);
    if (walk && (need.threshold == 0.5 || o.threshold == need.threshold)) {  // already run: it moves last (the latest reads first)
      auto keep = r;
      S.plans.erase(std::find(S.plans.begin(), S.plans.end(), keep));
      S.plans.push_back(keep);
      return;
    }
  }
  std::string why;
  plan(need, why);
}

// ---------------------------------------------------------------- parity details
void diff_paths(const J& a, const J& b, const std::string& path, std::vector<std::string>& out, size_t limit) {
  if (out.size() >= limit) return;
  if (a.t != b.t) { out.push_back("{\"path\":" + jquote(path.empty() ? "$" : path) + ",\"classical\":" + jquote(jstr(a).substr(0, 120)) + ",\"qpu\":" + jquote(jstr(b).substr(0, 120)) + "}"); return; }
  if (a.t == 'o') {
    std::map<std::string, const J*> bm;
    for (auto& [k, v] : b.o) bm.emplace(k, &v);
    static actor::Lazy<const J> none_;
    const J& none = none_([] { return J(); });
    for (auto& [k, v] : a.o) { auto it = bm.find(k); diff_paths(v, it == bm.end() ? none : *it->second, path + "." + k, out, limit); }
    for (auto& [k, v] : b.o) if (a.at(k.c_str()).t == 'n' && v.t != 'n') { bool has = false; for (auto& x : a.o) has = has || x.first == k; if (!has) diff_paths(none, v, path + "." + k, out, limit); }
    return;
  }
  if (a.t == 'a') {
    if (a.a.size() != b.a.size()) out.push_back("{\"path\":" + jquote(path + ".length") + ",\"classical\":\"" + std::to_string(a.a.size()) + "\",\"qpu\":\"" + std::to_string(b.a.size()) + "\"}");
    for (size_t i = 0; i < std::min(a.a.size(), b.a.size()); i++) diff_paths(a.a[i], b.a[i], path + "[" + std::to_string(i) + "]", out, limit);
    return;
  }
  if (jstr(a) != jstr(b)) out.push_back("{\"path\":" + jquote(path.empty() ? "$" : path) + ",\"classical\":" + jquote(jstr(a).substr(0, 120)) + ",\"qpu\":" + jquote(jstr(b).substr(0, 120)) + "}");
}
// Citations: every source, commit, span and register an answer names, as a sorted list.
void citations(const J& j, std::vector<std::string>& out) {
  static actor::Lazy<const std::set<std::string>> keys_;
  const std::set<std::string>& keys = keys_([] { return std::set<std::string>{"source_ref", "source", "source_id", "commit", "commit_sha", "span", "provenance", "register_id", "record_id"}; });
  if (j.t == 'a') for (auto& x : j.a) citations(x, out);
  if (j.t == 'o')
    for (auto& [k, v] : j.o) {
      if (keys.count(k) && v.t != 'n') out.push_back(k + "=" + jstr(v));
      citations(v, out);
    }
}

// ---------------------------------------------------------------- running an op in the session's mode
std::string run(const std::string& op, const std::string& arg) {
  S.inside = true;
  OpRecord rec{op, arg.size() > 160 ? arg.substr(0, 160) : arg};
  std::string out;
  auto timed = [&](double& ms) { const auto t0 = std::chrono::steady_clock::now(); std::string a = reason_impl(op, arg); ms = qpu::ms_since(t0); return a; };
  const uint64_t r0 = S.reach_walks, d0 = S.below_device;
  if (S.mode == CLASSICAL) {
    to(CLASSICAL);
    out = timed(rec.ms_c);
  } else {
    std::string c;
    if (S.mode == PARITY) { to(CLASSICAL); c = timed(rec.ms_c); }
    prepare(op, arg);
    to(QPU);
    qr::masks = &S.masks;
    qr::recording = true;
    const std::string q = timed(rec.ms_q);
    qr::recording = false;
    qr::masks = nullptr;
    rec.masked = S.reach_walks != r0 || S.below_device != d0;
    if (S.mode == QPU) out = q;
    else {
      out = c;
      S.compared++;
      rec.identical = c == q;
      Parser pc(c), pq(q);
      const J jc = pc.all(), jq = pq.all();
      std::vector<std::string> cc, cq;
      citations(jc, cc); citations(jq, cq);
      std::sort(cc.begin(), cc.end()); std::sort(cq.begin(), cq.end());
      S.cites_c += cc.size(); S.cites_q += cq.size();
      const bool same_cites = cc == cq;
      S.cite_diff += !same_cites;
      if (rec.identical) S.identical++;
      else if (S.mismatches.size() < 20) {
        std::vector<std::string> paths;
        diff_paths(jc, jq, "", paths, 8);
        std::string pj = "[";
        for (size_t i = 0; i < paths.size(); i++) pj += (i ? "," : "") + paths[i];
        S.mismatches.push_back({op, rec.arg, pj + "]", same_cites, cc.size(), cq.size()});
      }
    }
  }
  if (S.ops.size() < 200) S.ops.push_back(rec);
  S.inside = false;
  return out;
}

std::string err(double x, double tol) {
  if (S.timings) return qpu::enum_(x);
  return std::string("\"") + (x <= tol ? "<=" : ">") + (tol == 1e-5 ? "1e-5" : "1e-11") + "\"";
}

// The status of the session so far.
std::string status() {
  std::string o = "{\"mode\":\"" + std::string(mode_name(S.mode)) + "\",\"label\":" + jquote(S.label) + ",\"ops\":" + std::to_string(S.ops.size());
  if (S.mode == CLASSICAL) return o + ",\"backend\":\"classical\",\"match\":null,\"pipeline\":null}";
  // The plans this session ran: their checks and counts.
  size_t dispatches = 0, passes = 0, caps = 0, raw = 0, state = 0, branches = 0;
  bool masks = true, decisions = true, lifecycle = true, all = true, gpu_cpu = true, any_gpu = false;
  double prec = 0;
  std::string hash = "null", bj = "[";
  size_t a_lanes = 0, a_coarse = 0, a_full = 0, a_hits = 0, a_misses = 0, a_traces = 0;
  uint64_t a_fixed = 0, a_amps = 0;
  std::string a_digest;
  for (size_t i = 0; i < S.plans.size(); i++) {
    PlanRun& r = *S.plans[i];
    const J& rep = plan_report(r);
    const J &pl = rep.at("plan"), &fu = rep.at("fusion"), &pa = rep.at("parity");
    dispatches += (size_t)pl.at("dispatches").d; passes = std::max(passes, (size_t)pl.at("compute_passes").d); caps += (size_t)pl.at("statements").d;
    raw += (size_t)fu.at("raw_gates").d; state += (size_t)fu.at("state_passes").d;
    masks = masks && pa.at("classical").at("identical").t == 'b' && pa.at("classical").at("identical").d;
    decisions = decisions && rep.at("decisions").at("exact").d;
    lifecycle = lifecycle && (pa.at("lifecycle").t != 'b' || pa.at("lifecycle").d);
    all = all && pa.at("all").d;
    if (r.on_gpu) { any_gpu = true; gpu_cpu = gpu_cpu && pa.at("cpu_fallback").at("identical").d && pa.at("work_words_differ").d == 0; }
    if (rep.at("precision").at("max_rel_err_vs_f64").t == 'd') prec = std::max(prec, rep.at("precision").at("max_rel_err_vs_f64").d);
    else if (!rep.at("precision").at("within_1e-5").d) prec = std::max(prec, 1.0);
    if (i + 1 == S.plans.size()) hash = S.timings ? "\"" + qpipe::hex64(r.B->hash) + "\"" : "null";
    if (r.B->opt.adaptive) {
      const qpipe::Adapt& A = r.B->ad;
      a_lanes += A.lanes; a_coarse += A.coarse; a_full += A.full; a_fixed += A.amps_fixed; a_amps += A.amps; a_hits += A.hits; a_misses += A.misses;
      for (auto& kv : A.by_rule) a_traces += kv.second;
      a_digest = qpipe::hex64(A.digest);
    }
    for (auto& b : rep.at("branches").a) {
      bj += std::string(branches ? "," : "") + jstr(b);
      branches++;
    }
  }
  bj += "]";
  const size_t nplans = S.plans.size();
  const bool gate_ok = [&] { Parser p(bj); J j = p.all(); for (auto& b : j.a) if (!b.at("agree").d) return false; return true; }();
  const bool pipeline_ok = nplans && all && masks && decisions && lifecycle && gate_ok && (!any_gpu || gpu_cpu);
  o += ",\"backend\":\"" + std::string(any_gpu ? "webgpu" : "cpu-fallback") + "\",\"tables\":\"" + S.backend + "\"";
  const bool answers_ok = S.mode != PARITY || (S.identical == S.compared && !S.cite_diff);
  o += ",\"match\":" + std::string(pipeline_ok && answers_ok ? "true" : "false");
  if (S.mode == PARITY)
    o += ",\"compared\":" + std::to_string(S.compared) + ",\"identical\":" + std::to_string(S.identical) + ",\"byte_for_byte\":" + (S.identical == S.compared ? "true" : "false");
  else o += ",\"compared\":0,\"identical\":null,\"byte_for_byte\":null";
  o += ",\"pipeline\":{\"plans\":" + std::to_string(nplans) + ",\"built\":" + std::to_string(S.built) + ",\"reused\":" + std::to_string(S.reused) +
       ",\"uploads\":" + std::to_string(nplans) + ",\"readbacks\":" + std::to_string(nplans) + ",\"uploads_per_plan\":1,\"readbacks_per_plan\":1,\"per_pass_readbacks\":0,\"mid_pipeline_host_syncs\":0" +
       ",\"hash\":" + hash + ",\"dispatches\":" + std::to_string(dispatches) + ",\"compute_passes\":" + std::to_string(passes) + ",\"statements\":" + std::to_string(caps) +
       ",\"branches\":" + std::to_string(branches) + ",\"raw_gates\":" + std::to_string(raw) + ",\"state_passes\":" + std::to_string(state) +
       ",\"fusion_ratio\":" + qpu::fnum(state ? (double)raw / state : 0, 2) + ",\"masks_identical\":" + (masks ? "true" : "false") + ",\"decisions_exact\":" + (decisions ? "true" : "false") +
       ",\"lifecycle_identical\":" + (lifecycle ? "true" : "false") + ",\"gates_agree\":" + (gate_ok ? "true" : "false") + ",\"gpu_vs_cpu\":" + (any_gpu ? (gpu_cpu ? "true" : "false") : "null") +
       ",\"all\":" + (pipeline_ok ? "true" : "false") + ",\"spec\":" + (nplans ? S.plans.back()->spec : std::string("null")) + "}";
  o += ",\"branches\":" + bj;
  // Adaptive parameters (engine.begin's "adaptive"): what they decided across the session's plans.
  if (S.adaptive)
    o += ",\"adaptive\":{\"lanes\":" + std::to_string(a_lanes) + ",\"coarse\":" + std::to_string(a_coarse) + ",\"full\":" + std::to_string(a_full) +
         ",\"amplitudes\":{\"fixed\":" + std::to_string(a_fixed) + ",\"adaptive\":" + std::to_string(a_amps) + "},\"memo\":" +
         (S.timings ? "{\"hits\":" + std::to_string(a_hits) + ",\"misses\":" + std::to_string(a_misses) + "}" : std::string("null")) +
         ",\"traces\":" + std::to_string(a_traces) + ",\"trace_digest\":\"" + a_digest + "\"}";
  else o += ",\"adaptive\":null";
  o += ",\"masked\":{\"reach_walks\":" + std::to_string(S.reach_walks.load()) + ",\"below_device\":" + std::to_string(S.below_device.load()) + ",\"below_host\":" + std::to_string(S.below_host.load()) + "}";
  std::string kc = "{";
  for (auto& d : qr::defs()) if (qr::calls[d.id].load()) kc += std::string(kc.size() > 1 ? "," : "") + jquote(d.name) + ":" + std::to_string(qr::calls[d.id].load());
  o += ",\"decisions\":" + kc + "},\"products\":{\"guard\":" + std::to_string(qr::g_stats.guard.load()) + ",\"path\":" + std::to_string(qr::g_stats.path.load()) +
       ",\"rounded_differ\":" + std::to_string(qr::g_stats.guard_round_diff.load()) + "}";
  o += ",\"max_abs_err\":{\"guard\":" + err(qr::g_stats.guard_err.load(), 1e-11) + ",\"path\":" + err(qr::g_stats.path_err.load(), 1e-11) + ",\"pipeline_rel\":" + err(prec, 1e-5) + "}";
  if (S.mode == PARITY) {
    o += ",\"citations\":{\"classical\":" + std::to_string(S.cites_c) + ",\"qpu\":" + std::to_string(S.cites_q) + ",\"identical\":" + (S.cite_diff ? "false" : "true") + "}";
    std::string mj = "[";
    for (size_t i = 0; i < S.mismatches.size(); i++) {
      const Mismatch& m = S.mismatches[i];
      mj += std::string(i ? "," : "") + "{\"op\":" + jquote(m.op) + ",\"arg\":" + jquote(m.arg) + ",\"paths\":" + m.paths + ",\"citations_identical\":" + (m.citations ? "true" : "false") +
            ",\"citations\":{\"classical\":" + std::to_string(m.cc) + ",\"qpu\":" + std::to_string(m.cq) + "}}";
    }
    o += ",\"mismatches\":" + mj + "]";
  }
  std::string per = "[";
  for (size_t i = 0; i < S.ops.size(); i++) {
    const OpRecord& r = S.ops[i];
    per += std::string(i ? "," : "") + "{\"op\":" + jquote(r.op) + ",\"identical\":" + (r.identical < 0 ? "null" : r.identical ? "true" : "false") + ",\"masked\":" + (r.masked ? "true" : "false") +
           (S.timings ? ",\"ms_classical\":" + qpu::fnum(r.ms_c) + ",\"ms_qpu\":" + qpu::fnum(r.ms_q) : std::string()) + "}";
  }
  return o + ",\"per_op\":" + per + "]}";
}

void end_session() {
  if (!S.active) return;
  to(CLASSICAL);
  qr::masks = nullptr;
  qr::recording = false;
  if (S.caller.amp) qr::restore(S.caller);
  S.other.clear();
  S.active = false;
}

// engine.begin: {"mode", "ops": [{"op","arg"} | [op, arg]], "backend": "auto" | "cpu", "timings": true, "label"}.
std::string begin(const J& a) {
  end_session();
  const std::string m = a.at("mode").t == 's' ? a.at("mode").s : "classical";
  if (m != "classical" && m != "qpu" && m != "parity") return "{\"error\":\"mode is classical, qpu or parity\"}";
  S.active = true; S.inside = false;
  S.mode = m == "qpu" ? QPU : m == "parity" ? PARITY : CLASSICAL;
  S.timings = a.at("timings").t != 'b' || a.at("timings").d != 0;
  S.want_gpu = !(a.at("backend").t == 's' && a.at("backend").s == "cpu");
  S.label = a.at("label").t == 's' ? a.at("label").s : "";
  S.adaptive = a.at("adaptive").t == 'b' && a.at("adaptive").d != 0;
  S.caller = qr::mode_now();
  S.cur = S.caller.amp ? QPU : CLASSICAL;
  S.fp = fingerprint();
  S.other.clear();
  S.plans.clear(); S.ops.clear(); S.mismatches.clear();
  S.built = S.reused = S.identical = S.compared = S.cites_c = S.cites_q = S.cite_diff = 0;
  S.reach_walks = 0; S.below_device = 0; S.below_host = 0;
  S.backend = "classical";
  S.masks.s = &S;
  qr::clear_seen();
  qr::reset_stats();
  if (S.mode == CLASSICAL) return "{\"mode\":\"classical\",\"spec\":null}";
  S.base = qpipe::Options();
  for (auto& x : a.at("ops").a) {
    if (x.t == 'o') derive(S.base, x.at("op").s, x.at("arg").s);
    else if (x.t == 'a' && !x.a.empty()) derive(S.base, x.a[0].s, x.a.size() > 1 ? x.a[1].s : "");
  }
  if (!g_has_fork) S.base.fork = false;
  std::string why;
  auto r = plan(S.base, why);
  if (!r) { end_session(); return "{\"error\":" + jquote(why) + "}"; }
  install(QPU);  // the backend the tables come from
  install(S.cur);
  return "{\"mode\":\"" + std::string(mode_name(S.mode)) + "\",\"spec\":" + jquote(r->spec) + ",\"hash\":\"" + qpipe::hex64(r->B->hash) + "\",\"reused\":" + (r->reused ? "true" : "false") + "}";
}
}  // namespace eng

bool engine_routes(const std::string& op) { return eng::S.active && !eng::S.inside && eng::routable(op); }
std::string engine_route(const std::string& op, const std::string& arg, bool& routed) {
  routed = eng::S.active && !eng::S.inside && eng::routable(op);
  return routed ? eng::run(op, arg) : std::string();
}

// engine.begin / engine.status / engine.end (a session around ordinary reasoner calls); engine: a batch in one call,
// {"mode", "ops": [...], "backend", "timings"} -> {"mode", "answers": [...], "status": {...}}.
std::string engine_op(const std::string& op, const std::string& arg) {
  if (eng::S.inside) return "{\"error\":\"engine ops do not nest\"}";
  if (op == "engine.status") return eng::S.active ? eng::status() : "{\"mode\":null}";
  if (op == "engine.end") {
    if (!eng::S.active) return "{\"mode\":null}";
    const std::string s = eng::status();
    eng::end_session();
    return s;
  }
  const std::string in = arg.empty() ? "{}" : arg;
  Parser p(in);
  J a = p.all();
  if (!p.ok || a.t != 'o') return "{\"error\":\"engine takes a JSON object\"}";
  if (op == "engine.begin") { eng::g_begin_arg = in; return eng::begin(a); }
  if (op != "engine") return "{\"error\":\"unknown op\"}";
  const std::string b = eng::begin(a);
  if (b.rfind("{\"error\"", 0) == 0) return b;
  std::string answers = "[";
  size_t i = 0;
  for (auto& x : a.at("ops").a) {
    std::string o, g;
    if (x.t == 'o') { o = x.at("op").s; g = x.at("arg").s; }
    else if (x.t == 'a' && !x.a.empty()) { o = x.a[0].s; g = x.a.size() > 1 ? x.a[1].s : ""; }
    std::string ans;
    if (!eng::routable(o)) ans = "{\"error\":\"not a reasoning op\",\"op\":" + jquote(o) + "}";
    else { bool routed = false; ans = engine_route(o, g, routed); }
    answers += (i++ ? "," : "") + ans;
  }
  const std::string s = eng::status();
  eng::end_session();
  return "{\"mode\":\"" + std::string(eng::mode_name(eng::S.mode)) + "\",\"answers\":" + answers + "],\"status\":" + s + "}";
}
}  // namespace
