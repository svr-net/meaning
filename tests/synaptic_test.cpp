// Synaptic micro-programs (src/synaptic.cpp): DEFLATE with a dictionary, the container and every way a damaged or forged
// program is refused, both profiles over the demo (round trips, sources and records back, the same blades and statements),
// growth one segment per commit (append-only, resumable, idempotent), Hebbian fusion (due fuses only, the same masks without
// them), adaptive parameters, Classical / QPU Space / Parity at every commit and branch, bounded dispatch (sparse routing,
// chunks under a cap) and the reasoner ops. Included by tests/run.cpp.
namespace synaptic_test {
using namespace check;

const std::vector<mm::Version>& demo() { static const std::vector<mm::Version> vs = mm::demo_versions(); return vs; }
const syn::Grower& grown(int profile) {
  static std::map<int, syn::Grower> g;
  auto it = g.find(profile);
  if (it != g.end()) return it->second;
  syn::Opt o;
  o.profile = profile;
  return g.emplace(profile, syn::compile(demo(), o)).first->second;
}
std::string refusal(const std::string& wire) {
  syn::Replay R;
  std::string why;
  return syn::replay(wire, R, why, [](const syn::Seg&, const syn::State&, const syn::View&, bool) { return true; }) ? "" : why;
}
const J& demo_check() { static const J r = parse(reason_impl("synprog.demo", "norun")); return r; }

TEST("synaptic: DEFLATE with a dictionary round-trips and reaches back into the dictionary; a wrong dictionary is not the same text") {
  std::string text;
  for (auto& v : demo()) text += v.source;
  const std::string dict = text.substr(0, text.size() / 2), body = text.substr(text.size() / 4);
  const std::string with = mm::z::deflate_dict(dict, body), without = mm::z::deflate(body);
  std::string out, why;
  OK(mm::z::inflate_dict(with, dict, out, body.size(), why), why);
  OK(out == body, "the body comes back byte for byte");
  OK(with.size() * 4 < without.size() * 3, "the half it shares with the dictionary is back-references: " + std::to_string(with.size()) + " vs " + std::to_string(without.size()));
  OK(mm::z::deflate_dict("", body) == without, "an empty dictionary is plain DEFLATE");
  std::string other;
  OK(!mm::z::inflate_dict(with, std::string(dict.size(), 'x'), other, body.size(), why) || other != body, "another dictionary does not give the body");
  OK(!mm::z::inflate_dict(with, dict.substr(0, 10), other, body.size(), why), "a distance past a short dictionary is refused");
}

TEST("synaptic: the container says what it is; every truncation and every damaged byte is refused with its reason") {
  const std::string& w = grown(syn::LOSSLESS).wire;
  EQS(w.substr(0, 4), "SYNP");
  EQN((unsigned char)w[4], kSynprogVersion); EQN((unsigned char)w[5], 0); EQN((unsigned char)w[6], 1); EQN((unsigned char)w[7], 0);  // version, lossless-full, deflate
  EQN((unsigned char)w[12], 0x53);  // the first segment
  EQS(refusal(w), "");
  size_t cut_ok = 0, flip_ok = 0, cuts = 0, flips = 0;
  for (size_t n = 13; n < w.size(); n += 1 + w.size() / 97, cuts++) cut_ok += contains(refusal(w.substr(0, n)), "truncated");
  for (size_t i = 4; i < w.size(); i += 1 + w.size() / 89, flips++) { std::string d = w; d[i] ^= 0x10; flip_ok += !refusal(d).empty(); }
  EQN(cut_ok, cuts);
  EQN(flip_ok, flips);
  const J& r = demo_check();
  for (auto& e : at(r, "errors").a) OK(at(e, "ok").t == 'b' && at(e, "ok").d, js(e));
  EQN(at(r, "errors").a.size(), 18);
}

TEST("synaptic: both profiles round-trip byte for byte; lossless-full gives back every source and record, synaptic-compact no text; the same blades and statements") {
  const J& r = demo_check();
  EQ(at(r, "round_trip"), R"({"lossless-full": true, "synaptic-compact": true})");
  EQN(D(r, "sources_identical"), 16); EQN(D(r, "records_identical"), 16); EQN(D(r, "bodies_identical"), 16);
  EQ(at(r, "lossless-full.verbatim_text"), "true"); EQ(at(r, "synaptic-compact.verbatim_text"), "false");
  EQN(D(r, "synaptic-compact.sources"), 0); EQN(D(r, "synaptic-compact.source_bytes"), 0);
  EQS(S(r, "synaptic-compact.mode_label"), "compact semantic mode: no verbatim text");
  OK(D(r, "lossless-full.savings_vs_json_pct") >= 80 && D(r, "synaptic-compact.savings_vs_json_pct") >= 80, js(at(r, "lossless-full")));
  OK(D(r, "history_bytes.lossless-full") < D(r, "history_bytes.lossless_without_deflate"), "DEFLATE helps");
  // Every statement and relation of every version is a witness; the meanings are fewer than the statements.
  EQN(D(r, "lossless-full.witness_count"), D(r, "lossless-full.grouping.statements"));
  OK(D(r, "lossless-full.meaning_group_count") < D(r, "lossless-full.grouping.statement_witnesses") && D(r, "lossless-full.meaning_group_count") > 40, js(at(r, "lossless-full.grouping")));
  EQN(D(r, "lossless-full.meaning_group_count"), D(r, "synaptic-compact.meaning_group_count"));
  EQN(D(r, "lossless-full.witness_count"), D(r, "synaptic-compact.witness_count"));
  OK(D(r, "lossless-full.soma_count") > 90 && D(r, "lossless-full.synapse_count") > 30, js(at(r, "lossless-full")));
  EQ(at(r, "params"), "true");
}

// A program's stored segments changed by f and framed again as they are (a derived segment stays derived).
template <class F>
std::string reframed(const std::string& wire, F f) {
  syn::Container c;
  std::string why;
  if (!syn::unframe(wire, c, why, false)) return "";
  f(c.segs);
  syn::Grower g;
  g.opt.profile = c.profile;
  g.opt.deflate = c.flags & syn::F_DEFLATE;
  g.wire = syn::header(c.profile, c.flags, c.version);
  g.prev = syn::fnv(g.wire);
  for (auto& x : c.segs) g.emit(x.kind, x.ops);
  return g.wire;
}
syn::Ins* last_op(std::vector<syn::Seg>& ss, size_t k, uint8_t op) {
  for (auto it = ss[k].ops.rbegin(); it != ss[k].ops.rend(); ++it) if (it->op == op) return &*it;
  return nullptr;
}

TEST("synaptic: lossless-full stores each commit's sources and rebuilds every other op from them, in fewer bytes than the micro-program; a changed digest, count, option or source is refused") {
  const std::vector<mm::Version> phrasing = syn::phrasing_versions();
  for (auto* vs : {&demo(), &phrasing}) {
    const std::string w = syn::compile(*vs, syn::Opt()).wire;
    mm::Options mo;
    const std::string mw = mm::compile(*vs, mo).wire;
    OK(w.size() <= mw.size(), std::to_string(w.size()) + " synaptic bytes, " + std::to_string(mw.size()) + " micro-program bytes");
    syn::Container c;
    std::string why;
    OK(syn::unframe(w, c, why, false), why);
    EQN(c.derived_segments, c.segs.size());
    EQN(c.version, kSynprogVersion);
    for (auto& x : c.segs) {  // as stored: the head, the sources it adds, SYN_DERIVED; no meaning, lane or answer
      EQN(x.ops.back().op, syn::SYN_DERIVED);
      for (auto& y : x.ops) OK(!syn::is_meaning(y) && y.op != syn::LANE && y.op != syn::ANSWER && y.op != syn::WITNESS_APPEND, syn::def_of(y.op)->name);
    }
  }
  const std::string& w = grown(syn::LOSSLESS).wire;
  EQS(refusal(w), "");
  syn::Shape sh;
  std::string why;
  OK(syn::shape_of(w, sh, why), why);
  EQN(sh.c.derived_segments, 16);
  // The rebuilt ops are the program's: re-encoded as stored, the same bytes; every source and record back.
  std::string back;
  OK(syn::reencode(w, back, why) && back == w, why);
  std::vector<mm::Version> vs;
  OK(syn::versions_of(sh.st, vs, why), why);
  EQN(vs.size(), demo().size());
  for (size_t i = 0; i < vs.size() && i < demo().size(); i++) OK(vs[i].source == demo()[i].source && vs[i].record == demo()[i].record, demo()[i].ref);
  // Forged: what a derived segment stores is checked against what its sources rebuild.
  const std::string digest = reframed(w, [](std::vector<syn::Seg>& ss) { if (auto* x = last_op(ss, 3, syn::SYN_DERIVED)) x->s[1] = "0123456789abcdef"; });
  const std::string count = reframed(w, [](std::vector<syn::Seg>& ss) { if (auto* x = last_op(ss, 3, syn::SYN_DERIVED)) x->n[0] += 1; });
  const std::string option = reframed(w, [](std::vector<syn::Seg>& ss) {
    for (auto& x : ss) { auto& o = x.ops.back().s[0]; const size_t at = o.find("whatif=1"); if (at != std::string::npos) o[at + 7] = '0'; }
  });
  const std::string source = reframed(w, [](std::vector<syn::Seg>& ss) { if (auto* x = last_op(ss, 3, syn::SRC)) x->b += "\nArchive Store latency is 9 ms.\n"; });
  const std::string early = reframed(w, [](std::vector<syn::Seg>& ss) { auto& o = ss[2].ops; std::swap(o[o.size() - 1], o[o.size() - 2]); });
  for (auto& f : {std::make_pair(&digest, "not the ones its digest names"), std::make_pair(&count, "not the ones its digest names"), std::make_pair(&option, ""),
                  std::make_pair(&source, ""), std::make_pair(&early, "SYN_DERIVED does not end its segment")}) {
    OK(!f.first->empty(), "forged");
    const std::string r = refusal(*f.first);
    OK(!r.empty() && r.find(f.second) != std::string::npos, "refused: " + r);
  }
  // Only lossless-full rebuilds: SYN_DERIVED in a synaptic-compact program is refused.
  const std::string compact = reframed(grown(syn::COMPACT).wire, [](std::vector<syn::Seg>& ss) { ss[1].ops.push_back(syn::mk(syn::SYN_DERIVED, {"x", "0000000000000000"}, {1})); });
  OK(contains(refusal(compact), "a derived segment in a synaptic-compact program"), refusal(compact));
}

TEST("synaptic: synaptic-compact writes each lane circuit once and no meaning's own blade; the reader puts them back; a lane naming a circuit not yet written is refused") {
  const std::string& w = grown(syn::COMPACT).wire;
  syn::Container c;
  std::string why;
  OK(syn::unframe(w, c, why), why);
  OK(c.circuit_refs > 0, "lanes that name an earlier circuit: " + std::to_string(c.circuit_refs));
  OK(c.implied_blades > 0, "meanings whose blade is implied: " + std::to_string(c.implied_blades));
  size_t lanes = 0, meanings = 0;
  for (auto& x : c.segs)
    for (auto& sp : syn::item_spans(x.ops)) {
      const syn::Ins& h = x.ops[sp.first];
      if (h.op == syn::LANE) { lanes++; EQS(syn::lane_circuit(x.ops, sp.first, sp.second), h.s[1]); OK(x.ops[sp.second - 1].op == syn::WITNESS_REF && x.ops[sp.first + 1].op == syn::FUSE_ROT, "a lane's body"); }
      if (syn::is_meaning(h)) { meanings++; const size_t j = syn::blade_at(x.ops, sp.first, sp.second); OK(j < sp.second && x.ops[j].op == syn::BLADE_ADD, "a meaning's blade"); }
    }
  OK(lanes > c.circuit_refs && meanings >= c.implied_blades, std::to_string(lanes) + " lanes, " + std::to_string(meanings) + " meanings");
  // A frame token is eight bytes in the pool (3, then the bytes), and comes back as itself.
  for (auto& t : c.pool) if (t.size() == 17 && t[0] == '#') OK(syn::is_frame_token(t), t);
  // Hand-made: a group register, then a lane naming circuit 7 of a program with none.
  std::string b;
  b += (char)1; b += (char)2; b += 'g';  // the pool: one string, "g"
  b += (char)syn::SET_GROUP; b += (char)0;
  b += (char)syn::LANE; b += (char)2; b += (char)7; b += (char)0;  // D: 2 and the circuit's index; the base: slot 0
  syn::Reader rd;
  std::vector<syn::Ins> out;
  OK(!rd.body(b, out), "refused");
  EQS(rd.why, "a lane names a circuit the program has not defined");
}

TEST("synaptic: growth: one segment per commit, earlier bytes never rewritten; resuming gives the program compiled whole; re-importing is a no-op") {
  const J& r = demo_check();
  EQN(D(r, "commits"), 16);
  EQN(at(r, "growth.commits").a.size(), 16);
  EQ(at(r, "growth.prefix_compiled_alone"), "true");
  EQ(at(r, "growth.resumed_from_half"), "true");
  EQN(D(r, "growth.appended"), 8);
  EQ(at(r, "growth.reimport_noop"), "true");
  EQ(at(r, "growth.branch_keeps_history"), "true");
  // The segments are deltas: after the first commits, each is a fraction of the program so far.
  double last_full = 0, sum = 0;
  for (auto& c : at(r, "growth.commits").a) { sum += D(c, "segment_bytes"); last_full = D(c, "program_bytes"); }
  EQN(sum + 12, last_full);
  const J& tail = at(r, "growth.commits").a.back();
  OK(D(tail, "segment_bytes") * 4 < D(tail, "program_bytes"), js(tail));
  // Appending through the reasoner op: the same bytes for nothing new.
  const std::string& w = grown(syn::LOSSLESS).wire;
  const J a = parse(reason_impl("synprog.append", cap::b64(w)));
  EQN(D(a, "added_commits"), 0); EQN(D(a, "appended_bytes"), 0); EQ(at(a, "prefix_kept"), "true");
}

TEST("synaptic: Hebbian consolidation: SYN_FUSE only where due, pointing at its atomic ops; the masks are the same without the fuses") {
  syn::Shape sh;
  std::string why;
  OK(syn::shape_of(grown(syn::LOSSLESS).wire, sh, why), why);
  OK(sh.lane_fuses > 0 && sh.path_fuses > 0, "lane fuses " + std::to_string(sh.lane_fuses) + ", path fuses " + std::to_string(sh.path_fuses));
  const syn::View v = syn::view_of(sh.st);
  for (auto& kv : v.fuses) {
    const syn::Ins& f = kv.second->ops[0];
    if (f.n[0] == syn::F_LANE) {
      bool found = false;
      for (auto& l : v.lanes) if (l.mid == f.s[0] && l.circuit == f.s[1]) { found = true; EQN((size_t)f.n[2], l.rs.size(), "a lane fuse's members are its factors"); OK(!l.ids.empty(), "a fused lane keeps its witnesses"); }
      OK(found, "a lane fuse names a lane: " + f.s[0] + " " + f.s[1]);
    } else OK(f.s.size() >= 2 && f.n[1] >= 2, "a path fuse spans at least two hops");
  }
  for (bool q : {false, true}) {
    const syn::Run with = syn::run(grown(syn::LOSSLESS).wire, q, true, syn::Caps(), why), without = syn::run(grown(syn::LOSSLESS).wire, q, false, syn::Caps(), why);
    OK(with.ok() && without.ok(), why);
    OK(with.evolution == without.evolution && with.head.fam == without.head.fam, std::string(q ? "qpu" : "classical") + ": the same masks at every commit");
    EQN(with.fuse_checks, 16);
  }
}

TEST("synaptic: adaptive parameters: n_eff, alpha_eff, precision tiers and routing") {
  EQN(syn::n_eff_of(0), 2); EQN(syn::n_eff_of(3), 2); EQN(syn::n_eff_of(5), 3); EQN(syn::n_eff_of(1024), 10); EQN(syn::n_eff_of(1025), 11); EQN(syn::n_eff_of(1 << 20), 14);
  EQN(syn::alpha_of(0.5), 0); EQN(syn::alpha_of(0.25), 1); EQN(syn::alpha_of(0.001), 9); EQN(syn::alpha_of(1e-12), 20); EQN(syn::alpha_of(0), 0); EQN(syn::alpha_of(3), 0);
  syn::Caps c;
  EQN(syn::routing_of(10, 1, c), syn::R_DENSE);                // ten wires: dense however sparse
  EQN(syn::routing_of(12, 204, c), syn::R_SPARSE);             // 204 / 4096 < 5%
  EQN(syn::routing_of(12, 205, c), syn::R_DENSE);              // 205 / 4096 >= 5%
  EQN(syn::routing_of(15, 30000, c), syn::R_FORCED);           // past max_dense_qubits, dense enough: sparse anyway
  c.max_dense_qubits = 16;
  EQN(syn::routing_of(15, 30000, c), syn::R_DENSE);
  std::string why;
  const syn::Run r = syn::run(grown(syn::LOSSLESS).wire, true, true, syn::Caps(), why);
  OK(r.ok(), why);
  size_t lanes = 0;
  for (auto& kv : r.tiers) lanes += kv.second;
  EQN(lanes, r.head_view.lanes.size());
  OK(r.tiers.count(1) && r.tiers.count(2), "coarse and high-sensitivity lanes in the demo");
  for (auto& l : r.head_view.lanes) {
    EQN(l.n_eff, syn::n_eff_of(1 + l.rs.size()), l.key);
    if (l.tier == 0) for (auto& x : l.rs) OK(x.factor == 0 || x.factor == 1, l.key + ": a tier-0 lane is categorical");
  }
}

TEST("synaptic: Classical, QPU Space and Parity give the same reasoning masks at every commit and branch, in both profiles") {
  std::string lw = grown(syn::LOSSLESS).wire, cw = grown(syn::COMPACT).wire;
  syn::Grower L = grown(syn::LOSSLESS), C = grown(syn::COMPACT);
  OK(syn::add_preset_branches(L) > 0 && syn::add_preset_branches(C) > 0);
  for (auto* g : {&L, &C}) {
    const J r = parse(syn::run_json("all", g->wire, syn::Caps()));
    const std::string name = S(r, "program.profile");
    EQ(at(r, "match"), "true", name + ": " + js(at(r, "modes.2.mismatches")) + js(at(r, "modes.2.problems")));
    EQN(at(r, "modes").a.size(), 3, name);
    EQ(at(r, "modes.2.parity.identical"), "true", name);
    EQN(D(r, "modes.2.parity.commits_diff"), 0); EQN(D(r, "modes.2.parity.lane_mask_diff"), 0); EQN(D(r, "modes.2.parity.soma_mask_diff"), 0);
    EQ(at(r, "modes.2.parity.branches_identical"), "true");
    OK(D(r, "modes.2.parity.max_abs_err.lanes") < 2e-4 && D(r, "modes.2.parity.max_abs_err.capsule_energies") < 1e-6, js(at(r, "modes.2.parity")));  // 12-bit tables far from the boundary; f32 near it
    EQS(S(r, "modes.0.evolution_digest"), S(r, "modes.1.evolution_digest"));
    EQ(at(r, "fusion.same_without"), "true");
    if (name == "lossless-full") EQN(D(r, "modes.2.reasoner.identical"), D(r, "modes.2.reasoner.answers"));
    else EQ(at(r, "modes.2.reasoner"), "null");
  }
  std::string why;
  const syn::Run a = syn::run(L.wire, true, true, syn::Caps(), why), b = syn::run(C.wire, true, true, syn::Caps(), why);
  OK(a.evolution == b.evolution && a.branch_masks == b.branch_masks && a.dispatch.digest == b.dispatch.digest, "both profiles reason alike");
}

TEST("synaptic: bounded dispatch: dense, sparse and forced routing, chunks under the cap, the same masks as Classical") {
  std::vector<syn::CapTask> ts;
  for (int i = 0; i < 40; i++) {
    syn::CapTask t;
    t.workspace = i % 2 ? "main" : "fineweb"; t.capsule_id = "c" + std::to_string(i); t.order = 40 - i;
    t.n_raw = i % 4 == 0 ? 20 : i % 4 == 1 ? 12 : i % 4 == 2 ? 8 : 15;
    const int terms = t.n_raw == 15 ? 3000 : 30;
    for (int k = 0; k < terms; k++) t.terms.push_back({((uint64_t)k * 2654435761u) & (((uint64_t)1 << t.n_raw) - 1), (k % 7 ? 1.0 : -0.5) * std::ldexp(1.0, -(k % 30))});
    if (i == 3) t.terms.push_back({1, 1e-50});  // an amplitude f32 cannot hold
    t.alpha = syn::alpha_of(1.0);
    ts.push_back(std::move(t));
  }
  syn::Caps big, small;
  small.max_pipeline_bytes = 64 * 1024;
  std::vector<syn::CapTask> t1 = ts, t2 = ts, t3 = ts;
  const syn::Dispatch c = syn::dispatch(t1, big, false), q = syn::dispatch(t2, big, true), s = syn::dispatch(t3, small, true);
  EQN(c.dense, 10); EQN(c.sparse, 20); EQN(c.forced, 10);  // 8 wires; 12 and 20 wires at 30 blades; 15 wires at 3000
  EQN(q.mask_diff, 0); EQN(s.mask_diff, 0);
  OK(c.digest == q.digest && q.digest == s.digest, "chunking and the QPU space change no mask");
  EQN(q.chunks, 1);
  OK(s.chunks > 4 && s.peak_bytes <= small.max_pipeline_bytes, std::to_string(s.chunks) + " chunks, peak " + std::to_string(s.peak_bytes));
  OK(q.max_abs_err < 1e-5, std::to_string(q.max_abs_err));
  OK(q.f64 > 0, "an amplitude f32 cannot hold escalates to f64");
  // A cap smaller than some somata alone: those run on the CPU fallback, the rest in chunks under the cap; the same masks.
  syn::Caps tiny;
  tiny.max_pipeline_bytes = 4096;
  std::vector<syn::CapTask> t4 = ts;
  const syn::Dispatch f = syn::dispatch(t4, tiny, true);
  OK(f.fallback > 0 && f.peak_bytes <= tiny.max_pipeline_bytes && f.mask_diff == 0 && f.digest == c.digest, std::to_string(f.fallback) + " on the CPU, peak " + std::to_string(f.peak_bytes));
  // Sorted by workspace, commit order, capsule id.
  for (size_t i = 1; i < t1.size(); i++) OK(std::tie(t1[i - 1].workspace, t1[i - 1].order) <= std::tie(t1[i].workspace, t1[i].order));
}

TEST("synaptic: stress: 1,000 entities, ~5,000 claims and high-n capsules stay under max_pipeline_bytes, in chunks under a small cap; Classical equals QPU Space") {
  const J r = parse(reason_impl("synprog.stress", R"({"entities":1000,"commits":4})"));
  EQ(at(r, "ok"), "true", js(r).substr(0, 1500));
  OK(D(r, "entities") >= 1000 && D(r, "statements") >= 5000, js(r).substr(0, 400));
  OK(D(r, "dispatch.sparse") + D(r, "dispatch.forced") > 0 && D(r, "dispatch.max_n_raw") > 10, js(at(r, "dispatch")));
  OK(D(r, "dispatch.peak_bytes") <= D(r, "dispatch.max_pipeline_bytes"));
  OK(D(r, "tight.chunks") > 1 && D(r, "tight.peak_bytes") <= D(r, "tight.max_pipeline_bytes"), js(at(r, "tight")));
  EQS(S(r, "tight.mask_digest"), S(r, "dispatch.mask_digest"));
  EQ(at(r, "classical_qpu_identical"), "true");
  printf("# synaptic stress: %.0f entities, %.0f statements, %.0f commits: %.0f B (%.0f B of source), dispatch %.0f chunk(s) peak %.0f B; under 64 KiB %.0f chunks peak %.0f B; compile %.0f ms, run %.0f ms\n",
         D(r, "entities"), D(r, "statements"), D(r, "commits"), D(r, "telemetry.synaptic_bytes"), D(r, "telemetry.raw_source_bytes"), D(r, "dispatch.chunks"), D(r, "dispatch.peak_bytes"),
         D(r, "tight.chunks"), D(r, "tight.peak_bytes"), D(r, "compile_ms"), D(r, "run_ms"));
}

TEST("synaptic: reasoner ops: compile, inspect, load, reason, query with citations, a what-if branch; synaptic-compact cites spans and cannot branch") {
  const J env = parse(reason_impl("synprog.compile", R"({"source":"demo"})"));
  EQS(S(env, "format"), "meaning-synprog");
  OK(D(env, "telemetry.branches") > 0, "the demo's hypothesis presets as branches");
  const std::string text = js(env);
  const J ins = parse(reason_impl("synprog.inspect", text));
  EQS(S(ins, "header.magic"), "SYNP");
  OK(at(ins, "segments").a.size() >= 17, "commits and branches");
  OK(starts(S(ins, "ops.0"), "DIFF_BASE"), S(ins, "ops.0"));
  const J st = parse(reason_impl("synprog.status", ""));
  EQ(at(st, "resident"), "true");
  for (const char* mode : {"classical", "qpu", "parity"}) {
    const J r = parse(reason_impl("synprog.reason", mode));
    EQ(at(r, "ok"), "true", std::string(mode) + ": " + js(r));
    OK(D(r, "families.conflicts") > 0 && D(r, "families.guardrails") > 0 && D(r, "families.supersessions") > 0, js(at(r, "families")));
  }
  const J q = parse(reason_impl("synprog.query", R"({"family":"conflicts","mode":"parity","limit":3})"));
  OK(D(q, "count") > 0, js(q));
  EQ(at(q, "parity"), "true");
  const J& cite = at(q, "findings.0.somata.0.citations.0");
  OK(S(cite, "text").size() > 0 && at(cite, "text_verified").t == 'b' && at(cite, "text_verified").d, js(cite));
  OK(!S(cite, "commit_sha").empty() && S(cite, "capsule_id").size() == 16 && S(cite, "record_id").size() == 40, js(cite));
  const J one = parse(reason_impl("synprog.cite", S(q, "findings.0.somata.0.statement")));
  EQ(at(one, "citations.0"), js(cite));
  const J f = parse(reason_impl("synprog.fork", R"({"preset":"cache-ttl-30m","mode":"parity"})"));
  OK(f.at("error").t != 's', js(f));
  EQ(at(f, "parity"), "true");
  OK(D(f, "introduced_count") + D(f, "resolved_count") > 0, js(f).substr(0, 600));
  OK(D(f, "telemetry.branches") > D(env, "telemetry.branches"), "the branch is appended");
  // synaptic-compact: citations are spans and hashes; no branch without records.
  parse(reason_impl("synprog.compile", R"({"source":"demo","profile":"synaptic-compact","branches":false})"));
  const J qc = parse(reason_impl("synprog.query", R"({"family":"conflicts","limit":1})"));
  EQ(at(qc, "findings.0.somata.0.citations.0.text"), "null");
  OK(contains(S(parse(reason_impl("synprog.fork", R"({"preset":"cache-ttl-30m"})")), "error"), "lossless-full"));
  OK(contains(S(parse(reason_impl("synprog.reason", "")), "mode"), "classical"));
  OK(contains(S(parse(reason_impl("synprog.query", R"({"family":"sideways"})")), "error"), "family"));
}

TEST("synaptic: meaning first: equivalent phrasings across sources and commits share one meaning_id; another value, unit scale, scope, polarity, approximation, entity or modality never does") {
  const std::vector<mm::Version> vs = syn::phrasing_versions();
  KB kb;
  for (auto& v : vs) { Parser p(v.record); const J j = p.all(); add_record(kb, j, v.commit, (long)v.time); }
  mm::own_workspace(kb);
  changed(kb);
  std::map<std::string, std::string> mid;  // text -> meaning_id (the latest occurrence)
  for (auto& f : kb.facts) mid[f.text] = syn::meaning_ir(kb, f).id;
  const std::string base = mid.at("Checkout Service latency is 250 ms.");
  EQS(base.size() == 40 ? "40 hex" : base, "40 hex");
  for (const char* same : {"The latency of Checkout Service is 250 ms.", "Checkout Service latency is 0.25 s.", "Checkout Service latencies are 250 ms.", "The latency of the Checkout Service is 0.25 s."})
    EQS(mid.at(same), base, same);
  std::set<std::string> apart = {base};
  for (const char* other : {"Checkout Service latency is 300 ms.", "Checkout Service latency in EU is 250 ms.", "Checkout Service latency is not 250 ms.", "Checkout Service latency is about 250 ms.",
                            "Payment Gateway latency is 250 ms.", "The Checkout Service must not exceed 300 ms p99 latency."})
    OK(apart.insert(mid.at(other)).second, std::string(other) + ": a meaning of its own");
  // The id is the SHA-1 of the canonical invariants, and the program's group holds exactly them.
  for (auto& f : kb.facts) {
    const syn::MeaningIR m = syn::meaning_ir(kb, f);
    EQS(m.id, cap::sha1_hex(syn::ir_text(m)));
  }
  syn::Shape sh;
  std::string why;
  OK(syn::shape_of(syn::compile(vs, syn::Opt()).wire, sh, why), why);
  size_t groups = 0;
  for (auto it = sh.st.lower_bound("3G\t"); it != sh.st.end() && it->first.compare(0, 3, "3G\t") == 0; ++it, groups++) {
    const syn::MeaningIR m = syn::ir_of(it->second);
    EQS(cap::sha1_hex(syn::ir_text(m)), m.id, "a group's meaning_id is the hash of what it holds");
  }
  EQN(groups, 8);
  // lossless-full writes no meaning layer at all: each segment is rebuilt from its sources and checked against its digest.
  EQN(sh.c.derived, 0);
  EQN(sh.c.derived_segments, sh.c.segs.size());
  // synaptic-compact writes the groups, but no meaning_id: each is derived on load (8 groups, 1 relation).
  syn::Opt co;
  co.profile = syn::COMPACT;
  syn::Shape sc;
  OK(syn::shape_of(syn::compile(vs, co).wire, sc, why), why);
  EQN(sc.c.derived, 9);
  EQN(sc.c.derived_segments, 0);
}

TEST("synaptic: witness ledgers: every occurrence kept with its source, commit, line, span and hash; a restated version attenuates and appends, never re-emits the group") {
  const J g = parse(reason_impl("synprog.grouping", ""));
  const J top = [&] { for (auto& x : at(g, "groups").a) if (D(x, "witnesses") == 5) return x; return J(); }();
  EQS(S(top, "frame"), "@0 latency");
  EQN(D(top, "sources"), 3); EQN(D(top, "current"), 4);
  EQS(S(top, "ledger.0.source"), "notes/perf-a.md"); EQ(at(top, "ledger.0.current"), "false");  // the old occurrence, attenuated
  EQS(S(top, "ledger.4.source"), "notes/perf-a.md"); EQN(D(top, "ledger.4.commit"), 4);            // its restatement
  OK(at(g, "last_segment.GROUP_INIT:2").t == 'n', "no meaning group emitted again: " + js(at(g, "last_segment")));
  OK(D(g, "last_segment.WITNESS_APPEND:ref") >= 4 && D(g, "last_segment.SYN_ATTENUATE") >= 4, js(at(g, "last_segment")));
  EQN(at(g, "related_to").a.size(), 4);
  for (auto& x : at(g, "related_to").a) { EQS(S(x, "anchor"), S(top, "meaning_id")); OK(D(x, "shared") > 0 && D(x, "shared") < D(x, "total"), js(x)); }
  // Both profiles keep the same ledgers; lossless-full's spans quote the source, and their hashes match.
  const std::vector<mm::Version> vs = syn::phrasing_versions();
  syn::Opt co;
  co.profile = syn::COMPACT;
  syn::Shape a, b;
  std::string why;
  OK(syn::shape_of(syn::compile(vs, syn::Opt()).wire, a, why) && syn::shape_of(syn::compile(vs, co).wire, b, why), why);
  auto ledgers = [](const syn::State& st) {
    std::vector<syn::Ins> w;
    for (auto& kv : st) if (syn::has_ledger(kv.second.ops[0])) for (auto& x : kv.second.ops) if (x.op == syn::WITNESS_APPEND) w.push_back(x);
    return w;
  };
  OK(ledgers(a.st) == ledgers(b.st), "the same witnesses in both profiles");
  EQN(ledgers(a.st).size(), 18);
  std::string w2;
  const std::vector<syn::CapsuleX> xs = syn::expand(a.st, true, w2);
  EQS(w2, "");
  OK(syn::check_ledgers(a.st, xs, w2), w2);
  // A witness that is not a statement of its source is refused in lossless-full.
  syn::State bad = a.st;
  for (auto& kv : bad) if (syn::is_meaning(kv.second.ops[0])) { for (auto& x : kv.second.ops) if (x.op == syn::WITNESS_APPEND) { x.n[5] += 1; break; } break; }
  std::string w3;
  OK(!syn::check_ledgers(bad, xs, w3) && contains(w3, "ledger and the raw bytes disagree"), w3);
  parse(reason_impl("synprog.compile", R"({"source":"demo","branches":false})"));
}

// ---------------------------------------------------------------- compaction options (header byte 7)
struct Cfg { int frames; bool single, fuses; };
syn::Opt compact_opt(const Cfg& c) {
  syn::Opt o;
  o.profile = syn::COMPACT;
  o.frames = c.frames; o.single = c.single; o.fuses = c.fuses;
  return o;
}
std::string cfg_name(const Cfg& c) { return std::string(syn::frames_name(c.frames)) + (c.single ? "+single" : "") + (c.fuses ? "+derived_fuses" : ""); }
std::vector<Cfg> all_cfgs() {
  std::vector<Cfg> v;
  for (int f : {syn::FR_KEEP, syn::FR_INTERN, syn::FR_DROP}) for (bool s : {false, true}) for (bool u : {false, true}) v.push_back({f, s, u});
  return v;
}
// Every option set over `vs` against the default synaptic-compact: valid, canonical, the same reasoning in Classical and QPU
// Space (with the preset branches), the same witnesses and fuses, growth append-only and resumable; the header's options
// cannot be changed, and a program that does not match them is refused. Prints each program's size.
void matrix(const std::string& label, const std::vector<mm::Version>& vs, const std::vector<Cfg>& cfgs) {
  std::string why;
  const std::string base_wire = syn::compile(vs, compact_opt({syn::FR_KEEP, false, false})).wire;
  syn::Shape bs;
  OK(syn::shape_of(base_wire, bs, why), why);
  syn::Grower bg = syn::compile(vs, compact_opt({syn::FR_KEEP, false, false}));
  syn::add_preset_branches(bg);
  const syn::Run bc = syn::run(bg.wire, false, true, syn::Caps(), why);
  OK(bc.ok(), why);
  size_t half = 0;
  { const auto groups = syn::by_commit(vs); for (size_t i = 0; i < groups.size() / 2; i++) half += groups[i].size(); }
  for (const Cfg& cf : cfgs) {
    const std::string n = label + " " + cfg_name(cf);
    const syn::Opt o = compact_opt(cf);
    const std::string w = syn::compile(vs, o).wire;
    EQN((unsigned char)w[7], (cf.frames & syn::M_FRAMES) | (cf.single ? syn::M_SINGLE : 0) | (cf.fuses ? syn::M_FUSES : 0), n);
    EQS(refusal(w), "", n);
    std::string again;
    OK(syn::reencode(w, again, why) && again == w, n + ": canonical (re-encoding gives the same bytes) " + why);
    syn::Shape sh;
    OK(syn::shape_of(w, sh, why), n + ": " + why);
    EQN(sh.meanings, bs.meanings, n);
    EQN(sh.witnesses, bs.witnesses, n + ": every witness kept");
    EQN(sh.statement_witnesses, bs.statement_witnesses, n);
    EQN(sh.lane_fuses + sh.path_fuses, bs.lane_fuses + bs.path_fuses, n + ": the fuses are rebuilt or kept, the same");
    EQN(sh.c.singles > 0, cf.single, n + ": single-witness groups are stored inline only when asked");
    if (cf.fuses) for (auto& sg : sh.c.segs) for (auto& x : sg.ops) OK(x.op != syn::SYN_FUSE, n + ": no SYN_FUSE is stored");
    // Classical and QPU Space re-execute it as the default does, at every commit and branch.
    syn::Grower g = syn::compile(vs, o);
    syn::add_preset_branches(g);
    for (bool q : {false, true}) {
      const syn::Run r = syn::run(g.wire, q, true, syn::Caps(), why);
      OK(r.ok(), n + ": " + why);
      OK(r.evolution == bc.evolution && r.branch_masks == bc.branch_masks && r.head.mask_digest() == bc.head.mask_digest(), n + ": " + (q ? "qpu" : "classical") + ": the same masks");
      EQN(r.fuse_checks, bc.fuse_checks, n);
    }
    // Growth: a program's bytes are never rewritten; resuming from half the history gives the whole.
    if (half && half < vs.size()) {
      const std::vector<mm::Version> head(vs.begin(), vs.begin() + (long)half);
      const std::string hw = syn::compile(head, o).wire;
      OK(w.compare(0, hw.size(), hw) == 0, n + ": the prefix program's bytes are the first of the whole's");
      syn::Grower rg;
      size_t added = 0;
      OK(syn::resume(rg, hw, vs, o, added, why), n + ": " + why);
      OK(rg.wire == w, n + ": resumed from half equals compiled whole");
    }
    // Damage: every cut, and a changed option bit in the header (its checksum made right), are refused.
    size_t cuts = 0, cut_ok = 0;
    for (size_t k = 13; k < w.size(); k += 1 + w.size() / 41, cuts++) cut_ok += contains(refusal(w.substr(0, k)), "truncated");
    EQN(cut_ok, cuts, n);
    for (int bit = 0; bit < 8; bit++) {
      std::string d = w;
      d[7] = (char)((unsigned char)d[7] ^ (1 << bit));
      OK(!refusal(syn::with_crc(d)).empty(), n + ": header bit " + std::to_string(bit) + " changed");
    }
    // A forged program that is chained and checksummed right but is not what its header says.
    const int m = syn::mode_of(o);
    const bool fused = bs.lane_fuses + bs.path_fuses > 0;
    std::vector<std::pair<int, std::string>> forgeries;
    if (cf.frames != syn::FR_DROP) forgeries.push_back({(m & ~syn::M_FRAMES) | syn::FR_DROP, "frames kept, header says drop"});
    else forgeries.push_back({m & ~syn::M_FRAMES, "frames dropped, header says keep"});
    if (fused && !cf.fuses) forgeries.push_back({m | syn::M_FUSES, "fuses stored, header says rebuilt"});
    if (fused && cf.fuses) forgeries.push_back({m & ~syn::M_FUSES, "fuses rebuilt, header says stored"});
    for (auto& fg : forgeries) {
      syn::Container c;
      OK(syn::unframe(w, c, why), why);
      syn::Grower f;
      f.opt = o; syn::mode_to(f.opt, fg.first);
      f.wire = syn::header(syn::COMPACT, c.flags, c.version, fg.first);
      f.prev = syn::fnv(f.wire);
      for (auto& sg : c.segs) f.emit(sg.kind, sg.ops, sg.has_meta ? &sg.meta : nullptr);
      OK(!refusal(f.wire).empty(), n + ": " + fg.second);
    }
    if (cf.fuses && bs.lane_fuses + bs.path_fuses > 0) {  // a wrong digest or count of the rebuilt fuses
      syn::Container c;
      OK(syn::unframe(w, c, why), why);
      syn::Grower f;
      f.opt = o;
      f.wire = syn::header(syn::COMPACT, c.flags, c.version, syn::mode_of(o));
      f.prev = syn::fnv(f.wire);
      size_t at = c.segs.size();
      for (size_t k = 0; k < c.segs.size(); k++) if (c.segs[k].meta.n[0] > 0) at = k;
      for (size_t k = 0; k < c.segs.size(); k++) {
        syn::Ins meta = c.segs[k].meta;
        if (k == at) meta.n[0]++;
        f.emit(c.segs[k].kind, c.segs[k].ops, &meta);
      }
      OK(contains(refusal(f.wire), "rebuilt fuses"), n + ": a changed fuse count is refused: " + refusal(f.wire));
    }
    printf("  synprog %s: %zu B (%.3f of default), %zu inline single-witness records, %zu groups\n", n.c_str(), w.size(), (double)w.size() / base_wire.size(), sh.c.singles, sh.meanings);
  }
}

TEST("synaptic: compaction options: every frame, single-witness and derived-fuse mode is canonical, the same reasoning in Classical and QPU Space, append-only, and refused when its header is not what it holds") {
  matrix("demo", demo(), all_cfgs());
}

TEST("synaptic: compaction options: the stress preset (many entities, high-n capsules) under the same modes, chunked dispatch under a tight cap") {
  const std::vector<mm::Version> vs = syn::stress_versions(150, 3);
  matrix("stress", vs, {{syn::FR_KEEP, true, true}, {syn::FR_INTERN, true, false}, {syn::FR_DROP, false, true}});
  syn::Caps tight;
  tight.max_pipeline_bytes = 64 << 10;
  std::string why;
  const syn::Opt o = compact_opt({syn::FR_INTERN, true, true});
  const std::string w = syn::compile(vs, o).wire, d = syn::compile(vs, compact_opt({syn::FR_KEEP, false, false})).wire;
  const syn::Run a = syn::run(w, true, true, tight, why), b = syn::run(d, true, true, syn::Caps(), why);
  OK(a.ok() && b.ok(), why);
  OK(a.dispatch.peak_bytes <= a.dispatch.cap_bytes, "peak " + std::to_string(a.dispatch.peak_bytes));
  OK(a.evolution == b.evolution && a.head.mask_digest() == b.head.mask_digest(), "the same masks in chunks under a tight cap");
}

TEST("synaptic: compaction options: a lossless-full program takes none (its derived segments are its rebuild), a mismatched or forged header is refused") {
  const syn::Opt lo = [] { syn::Opt o; o.frames = syn::FR_DROP; o.single = o.fuses = true; return o; }();
  const std::string w = syn::compile(demo(), lo).wire;
  EQN((unsigned char)w[7], 0);  // the options belong to synaptic-compact: lossless-full writes none
  EQS(refusal(w), "");
  std::string d = w;
  d[7] = 4;  // a lossless-full program claiming single witnesses
  const std::string r = refusal(syn::with_crc(d));
  OK(contains(r, "compaction options"), r);
  std::string e = grown(syn::COMPACT).wire;
  e[7] = 3;  // both frame bits
  OK(contains(refusal(syn::with_crc(e)), "unknown flags"), refusal(syn::with_crc(e)));
  e[7] = 16;
  OK(contains(refusal(syn::with_crc(e)), "unknown flags"), refusal(syn::with_crc(e)));
}
}  // namespace synaptic_test
