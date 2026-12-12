// Synaptic micro-programs (src/synaptic.cpp): DEFLATE with a dictionary, the container and every way a damaged or forged
// program is refused, the demo's program (round trips, no text: registers, blades and statement tables),
// growth one segment per commit (append-only, resumable, idempotent), Hebbian fusion (due fuses only, the same masks without
// them), adaptive parameters, Classical / QPU Space / Parity at every commit and branch, bounded dispatch (sparse routing,
// chunks under a cap), the reasoner ops, and the codec (format 3: single-witness records, wording frames, rebuilt derived ops,
// interned tables; every variant alike, promotion append-only, the fuse lifecycle rebuilt, format 1 and 2 still read).
// Included by tests/run.cpp.
namespace synaptic_test {
using namespace check;

const std::vector<mm::Version>& demo() { static const std::vector<mm::Version> vs = mm::demo_versions(); return vs; }
const syn::Grower& grown() {
  static actor::Lazy<const syn::Grower> g;
  return g([] { return syn::compile(demo(), syn::Opt()); });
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
  const std::string& w = grown().wire;
  EQS(w.substr(0, 4), "SYNP");
  EQN((unsigned char)w[4], kSynprogVersion); EQN((unsigned char)w[5], syn::COMPACT); EQN((unsigned char)w[6], 1);  // version, synaptic-compact, deflate
  EQN((unsigned char)w[7], syn::C_SINGLE | (syn::FR_INTERN << 1) | syn::C_REBUILD | syn::C_TABLES);           // the codec: every option on
  EQN((unsigned char)w[12], 0x53);  // the first segment
  EQS(refusal(w), "");
  size_t cut_ok = 0, flip_ok = 0, cuts = 0, flips = 0;
  syn::Container whole;
  std::string why;
  OK(syn::unframe(w, whole, why), why);
  std::set<size_t> ends;  // a cut where a segment ends is the program of the commits before it (it is append-only)
  for (auto& sg : whole.segs) ends.insert(sg.at + sg.bytes);
  // Format 5: cut after the first segment's frame, before its tables frame, the program is that segment's circuits.
  std::set<size_t> circuits;
  if (!whole.segs.empty()) { size_t se = 0, te = 0; OK(syn::frame_ends(w, 12, kSynprogVersion, se, te, why), why); circuits.insert(se); }
  for (size_t n = 13; n < w.size(); n += 1 + w.size() / 97, cuts++) {
    const std::string r = refusal(w.substr(0, n));
    const bool ok = ends.count(n) || circuits.count(n) ? r.empty() : contains(r, "truncated");
    cut_ok += ok;
    OK(ok, "cut at " + std::to_string(n) + " of " + std::to_string(w.size()) + (ends.count(n) ? " (a segment's end)" : "") + ": " + r);
  }
  for (size_t i = 4; i < w.size(); i += 1 + w.size() / 89, flips++) { std::string d = w; d[i] ^= 0x10; flip_ok += !refusal(d).empty(); }
  EQN(cut_ok, cuts);
  EQN(flip_ok, flips);
  const J& r = demo_check();
  for (auto& e : at(r, "errors").a) OK(at(e, "ok").t == 'b' && at(e, "ok").d, js(e));
  EQN(at(r, "errors").a.size(), 28);
  // A lossless-full program (profile 0, removed in 2.x: it kept its sources' text) is refused, whatever its format.
  for (int v : {1, 2, 3, 4}) {
    std::string l = syn::rechained(w, syn::header(syn::COMPACT, syn::F_DEFLATE, v, v >= 3 ? (uint8_t)w[7] : 0));
    l[5] = 0;
    l = syn::with_crc(l);
    OK(contains(refusal(l), "a lossless-full program"), "format " + std::to_string(v) + ": " + refusal(l));
  }
  OK(contains(parse(reason_impl("synprog.compile", "{\"profile\":\"lossless-full\"}")).at("error").s, "lossless-full profile was removed"), "lossless-full is not written");
}

TEST("synaptic: the program round-trips byte for byte and keeps no text: each source is its register, its blades and its statement table") {
  const J& r = demo_check();
  EQ(at(r, "round_trip"), "true");
  EQN(D(r, "statement_tables"), 16); EQN(D(r, "sources_with_blades"), 16);
  EQS(S(r, "telemetry.profile"), "synaptic-compact");
  OK(at(r, "telemetry.verbatim_text").t == 'n' && at(r, "telemetry.sources").t == 'n', "no text fields: " + js(at(r, "telemetry")));
  printf("# savings vs records: %.1f%% (%.0f B of %.0f B of records)\n", D(r, "telemetry.savings_vs_records_pct"), D(r, "telemetry.synaptic_bytes"), D(r, "telemetry.record_bytes"));
  OK(D(r, "telemetry.savings_vs_records_pct") >= 55, js(at(r, "telemetry")));
  OK(D(r, "history_bytes.deflated") < D(r, "history_bytes.without_deflate"), "DEFLATE helps");
  // Every statement and relation of every version is a witness; the meanings are fewer than the statements.
  EQN(D(r, "telemetry.witness_count"), D(r, "telemetry.grouping.statements"));
  OK(D(r, "telemetry.meaning_group_count") < D(r, "telemetry.grouping.statement_witnesses") && D(r, "telemetry.meaning_group_count") > 40, js(at(r, "telemetry.grouping")));
  OK(D(r, "telemetry.soma_count") > 90 && D(r, "telemetry.synapse_count") > 30, js(at(r, "telemetry")));
  EQ(at(r, "params"), "true");
  // Its sources as the program holds them: a register, BASIS and BLADE_ADD, a statement table; no text.
  syn::Shape sh;
  std::string why;
  OK(syn::shape_of(grown().wire, sh, why), why);
  const std::vector<syn::SourceX> xs = syn::expand(sh.st);
  EQN(xs.size(), demo().size());
  for (auto& x : xs) {
    OK(x.r.reg && !x.r.table.empty() && x.body.size() > 1 && x.body[0].op == syn::BASIS, x.r.ref);
    for (auto& y : x.body) OK(y.op == syn::BASIS || y.op == syn::BLADE_ADD, x.r.ref + ": " + syn::def_of(y.op)->name);
  }
}

// A program's stored segments changed by f and framed again as they are (a derived segment stays derived).
template <class F>
std::string reframed(const std::string& wire, F f) {
  syn::Container c;
  std::string why;
  if (!syn::unframe(wire, c, why, false)) return "";
  f(c.segs);
  syn::Grower g = syn::framer(c, c.flags, c.codec);
  for (auto& x : c.segs) g.emit(x.kind, x.ops);
  return g.wire;
}
syn::Ins* last_op(std::vector<syn::Seg>& ss, size_t k, uint8_t op) {
  for (auto it = ss[k].ops.rbegin(); it != ss[k].ops.rend(); ++it) if (it->op == op) return &*it;
  return nullptr;
}

TEST("synaptic: rebuild stores each commit's ops but its fused hot paths and kernels, and the digest of them all; a changed digest, count or option is refused") {
  const std::vector<mm::Version> phrasing = syn::phrasing_versions();
  for (auto* vs : {&demo(), &phrasing}) {
    const std::string w = syn::compile(*vs, syn::Opt()).wire;
    syn::Container c;
    std::string why;
    OK(syn::unframe(w, c, why, false), why);
    EQN(c.derived_segments, c.segs.size());
    EQN(c.version, kSynprogVersion);
    for (auto& x : c.segs) {  // as stored: every op but the fuses and kernels, then SYN_DERIVED
      EQN(x.ops.back().op, syn::SYN_DERIVED);
      for (auto& y : x.ops) OK(y.op != syn::SYN_FUSE && y.op != syn::RM_KERNEL, syn::def_of(y.op)->name);
    }
  }
  const std::string& w = grown().wire;
  EQS(refusal(w), "");
  syn::Shape sh;
  std::string why;
  OK(syn::shape_of(w, sh, why), why);
  EQN(sh.c.derived_segments, 16);
  OK(sh.c.rebuilt_fuses > 0 && sh.c.rebuilt_kernels > 0, "fuses and kernels rebuilt");
  // The rebuilt ops are the program's: re-encoded as stored, the same bytes.
  std::string back;
  OK(syn::reencode(w, back, why) && back == w, why);
  // Forged: what a derived segment stores is checked against what its stored ops rebuild.
  const std::string digest = reframed(w, [](std::vector<syn::Seg>& ss) { if (auto* x = last_op(ss, 3, syn::SYN_DERIVED)) x->s[1] = "0123456789abcdef"; });
  const std::string count = reframed(w, [](std::vector<syn::Seg>& ss) { if (auto* x = last_op(ss, 3, syn::SYN_DERIVED)) x->n[0] += 1; });
  const std::string option = reframed(w, [](std::vector<syn::Seg>& ss) {  // the kernels are rebuilt from the options
    for (auto& x : ss) { auto& o = x.ops.back().s[0]; const size_t at = o.find("kernels=1"); if (at != std::string::npos) o[at + 8] = '0'; }
  });
  const std::string early = reframed(w, [](std::vector<syn::Seg>& ss) { auto& o = ss[2].ops; std::swap(o[o.size() - 1], o[o.size() - 2]); });
  for (auto& f : {std::make_pair(&digest, "not the ones its digest names"), std::make_pair(&count, "not the ones its digest names"), std::make_pair(&option, ""),
                  std::make_pair(&early, "SYN_DERIVED does not end its segment")}) {
    OK(!f.first->empty(), "forged");
    const std::string r = refusal(*f.first);
    OK(!r.empty() && r.find(f.second) != std::string::npos, "refused: " + r);
  }
  // SYN_DERIVED where the header says the ops are written in full is refused: a program that materializes its ops, and any
  // format 2 program.
  syn::Opt mo;
  mo.codec.rebuild = 0;
  const std::string full = reframed(syn::compile(demo(), mo).wire, [](std::vector<syn::Seg>& ss) { ss[1].ops.push_back(syn::mk(syn::SYN_DERIVED, {"x", "0000000000000000"}, {1})); });
  OK(contains(refusal(full), "a derived segment in a program that writes its ops in full"), refusal(full));
  syn::Opt f2 = mo;
  f2.codec = {0, syn::FR_INTERN, 0, 0};
  f2.version = 2;  // 1.x source heads, as format 2 wrote them
  const std::string v2 = syn::rechained(syn::compile(demo(), f2).wire, syn::header(syn::COMPACT, syn::F_DEFLATE, 2));
  EQS(refusal(v2), "");
  const std::string v2d = reframed(v2, [](std::vector<syn::Seg>& ss) { ss[1].ops.push_back(syn::mk(syn::SYN_DERIVED, {"x", "0000000000000000"}, {1})); });
  OK(contains(refusal(v2d), "a derived segment in a version 2 program"), refusal(v2d));
}

TEST("synaptic: formats 4 and 5 head every source with its register (its SHA-1, bytes and lines; no record id); a 1.x source head in format 4 or 5, or a register in format 3, is refused") {
  std::map<std::string, const mm::Version*> by;
  for (auto& v : demo()) by[v.ref + "\t" + v.commit] = &v;
  {
    const std::string& w = grown().wire;
    syn::Container c;
    std::string why;
    OK(syn::unframe(w, c, why), why);
    EQN(c.version, kSynprogVersion);
    size_t regs = 0;
    for (auto& sg : c.segs)
      for (auto& x : sg.ops) {
        OK(!(x.op == syn::GROUP_INIT && x.n[0] == syn::G_SOURCE), "no 1.x source head in format 5");
        if (!syn::is_register(x)) continue;
        regs++;
        auto v = by.find(mm::unlex(x.s[0]) + "\t" + x.s[1]);
        if (v == by.end()) { OK(false, "a register for a version the demo does not have: " + x.s[0]); continue; }
        const std::string& src = v->second->source;
        EQS(x.s[3], rec::sha1_hex(src), v->second->ref + ": the source's SHA-1");
        EQN(x.n[6], src.size(), v->second->ref + ": bytes");
        EQN(x.n[7], std::count(src.begin(), src.end(), '\n') + 1, v->second->ref + ": lines");
      }
    EQN(regs, demo().size());
  }
  // The head the format does not have.
  syn::Opt f3;
  f3.version = 3;
  const syn::Grower g3 = syn::compile(demo(), f3);
  OK(contains(refusal(syn::rechained(g3.wire, syn::header(syn::COMPACT, syn::F_DEFLATE, 4, (uint8_t)g3.wire[7]))), "a 1.x source head in a format 4 program"), "format 4 with 1.x source heads");
  OK(contains(refusal(syn::rechained(g3.wire, syn::header(syn::COMPACT, syn::F_DEFLATE, 5, (uint8_t)g3.wire[7]))), "a 1.x source head in a format 5 program"), "format 5 with 1.x source heads");
  OK(contains(refusal(syn::rechained(grown().wire, syn::header(syn::COMPACT, syn::F_DEFLATE, 3, (uint8_t)grown().wire[7]))), "a source register in a format 3 program"),
     "format 3 with registers");
}

// A record's multivector as the circuit a source register's is: H on every wire, a multi-controlled phase π·c for each term
// (its blade folded onto n wires; the scalar a global phase), H again.
qpu::Circuit analysis_circuit(int n, const rec::MV& mv) {
  qpu::Circuit c;
  c.n = n;
  for (int j = 0; j < n; j++) { qpu::Gate g; g.k = qpu::H; g.q = j; c.g.push_back(g); }
  for (auto& t : mv.terms) {
    qpu::Gate g;
    for (int b = 0; b < 64; b++) if (t.mask >> b & 1) g.mask |= 1ULL << (b % n);
    g.k = t.mask ? qpu::MCP : qpu::GPH;
    g.a.p = t.c.m; g.a.k10 = t.c.e;
    c.g.push_back(g);
  }
  for (int j = 0; j < n; j++) { qpu::Gate g; g.k = qpu::H; g.q = j; c.g.push_back(g); }
  return c;
}

TEST("synaptic: the program as QPU circuits: every source, meaning, lane, kernel and the threshold is a gate list with exact angles; each runs to its analytic state, a lane's chunks to its classical product, a kernel to the analyzer's table; a source's circuit is its record's multivector, a kernel's the reasoner's") {
  auto same_gates = [](const qpu::Circuit& a, const qpu::Circuit& b) {
    if (a.n != b.n || a.g.size() != b.g.size()) return false;
    for (size_t i = 0; i < a.g.size(); i++) {
      const qpu::Gate &x = a.g[i], &y = b.g[i];
      if (x.k != y.k || x.mask != y.mask || x.a.exact() != y.a.exact() || x.r != y.r) return false;
      if (x.k != qpu::MCP && x.k != qpu::GPH && x.q != y.q) return false;
    }
    return true;
  };
  std::map<std::string, const mm::Version*> by;
  for (auto& v : demo()) by[v.ref + "\t" + v.commit] = &v;
  {
    const std::string pn = "the demo's program";
    syn::Shape sh;
    std::string why;
    OK(syn::shape_of(grown().wire, sh, why), why);
    syn::CircuitsOpt co;
    co.list = 3;
    const J r = parse(syn::circuits_json(sh.st, co));
    OK(r.at("pass").t == 'b' && r.at("pass").d != 0, pn + ": every check passes: " + syn::circuits_json(sh.st, co).substr(0, 600));
    EQN((size_t)r.at("items").at("source").d, demo().size(), pn + ": a circuit per source");
    OK(r.at("items").at("meaning").d > 0 && r.at("items").at("lane").d > 0, pn + ": meanings and lanes");
    EQN((size_t)r.at("items").at("kernel").d, qr::defs().size(), pn + ": a circuit per decision kernel");
    EQN(r.at("items").at("threshold").d, 1, pn + ": the threshold");
    OK(r.at("exact_items").d > 0, pn + ": bounds, relations, findings and answers carry no gates");
    for (const char* k : {"source", "meaning", "lane", "kernel", "threshold"}) OK(r.at("checks").at(k).at("runs").d > 0, pn + ": " + k + " circuits ran");
    EQN(r.at("checks").at("kernel").at("mismatches").d, 0, pn + ": every kernel decodes to the analyzer's table");
    EQN(r.at("checks").at("lane").at("rounding_differs").d, 0, pn + ": every lane rounds as its classical product");
    EQN(r.at("list").a.size(), 3, pn + ": listed gate by gate");
    OK(r.at("list").a[0].at("circuits").a[0].at("gates").a.size() > 0, pn + ": a listed circuit's gates");
    size_t sources = 0, kernels = 0, lanes = 0;
    for (auto& kv : sh.st) {
      syn::ItemCircuit ic;
      if (!syn::circuit_of(kv.first, kv.second, 10, ic)) continue;
      const syn::Ins& h = kv.second.ops[0];
      if (ic.kind == "source") {
        auto v = by.find(mm::unlex(h.s[0]) + "\t" + h.s[1]);
        if (v == by.end()) { OK(false, "a source the demo does not have"); continue; }
        OK(same_gates(ic.c[0], analysis_circuit(ic.c[0].n, rec::analysis_of(v->second->record).mv)), pn + ": " + v->second->ref + "'s circuit is its record's multivector, gate for gate");
        OK(contains(ic.c[0].params, "\"register_id\""), pn + ": cited by its register");
        sources++;
      } else if (ic.kind == "kernel") {
        const qr::Def* d = qr::def_named(h.s[0]);
        OK(d && same_gates(ic.c[0], qr::circuit(*d, true)), pn + ": kernel " + h.s[0] + " is the reasoner's circuit");
        kernels++;
      } else if (ic.kind == "lane") {
        for (auto& c : ic.c) for (auto& g : c.g) OK(g.k == qpu::RY || (g.k == qpu::X && g.q == 0), pn + ": a lane is Ry rotations (and X on its confidence wire after the first chunk)");
        lanes++;
      }
    }
    EQN(sources, demo().size(), pn);
    EQN(kernels, qr::defs().size(), pn);
    OK(lanes > 0, pn);
  }
  // On the QPU's pipeline: the resident program's circuits, fused and as the GPU plan (f32), against their analytic states.
  std::string why;
  OK(!syn::set_resident(grown().wire, why).empty(), why);
  for (const char* k : {"source", "meaning", "lane", "kernel"}) {
    const J q = parse(reason_impl("qpu.run", std::string("{\"circuit\":\"program\",\"items\":\"") + k + "\",\"n\":10,\"batch\":" + (std::string(k) == "kernel" ? "0" : "32") + ",\"timings\":false}"));
    OK(q.at("error").t != 's', std::string(k) + ": " + q.at("error").s);
    OK(q.at("batch").d > 0, std::string(k) + ": circuits ran");
    OK(q.at("pass").at("f64").d != 0 && q.at("pass").at("f32").d != 0, std::string(k) + ": fused f64 and the GPU plan (f32) match the analytic states");
    OK(q.at("exact_params_intact").d != 0, std::string(k) + ": exact parameters intact");
  }
  const J bad = parse(reason_impl("qpu.run", "{\"circuit\":\"program\",\"items\":\"bound\"}"));
  OK(contains(bad.at("error").s, "items is source, meaning, lane or kernel"), bad.at("error").s);
  // The op: the resident program, or one given after a tab.
  const J a = parse(reason_impl("synprog.circuits", "{\"kind\":\"kernel\",\"list\":1}"));
  EQN(a.at("items").at("kernel").d, qr::defs().size(), "synprog.circuits over the resident program");
  OK(a.at("pass").d != 0, "its checks pass");
  const J b = parse(reason_impl("synprog.circuits", "{\"kind\":\"source\",\"check\":false}\t" + syn::envelope(grown().wire, "{}", syn::COMPACT)));
  EQN((size_t)b.at("items").at("source").d, demo().size(), "synprog.circuits over a program given");
  EQN(b.at("format").d, kSynprogVersion, "its format");
  OK(contains(parse(reason_impl("synprog.circuits", "{\"kind\":\"bound\"}")).at("error").s, "kind is all"), "an unknown kind is refused");
}
TEST("synaptic: format 4 and later state the reasoner's knowledge without text: each register's statement table is its record with every statement's text a wording token and its features (its hashes 48 bits wide from format 6); the knowledge rebuilt from the program answers as the records made text-free do, and as the text does with each text its token") {
  std::map<std::string, const mm::Version*> by;
  const size_t hex = syn::hash_hex(syn::kVersion);
  for (auto& v : demo()) by[v.ref + "\t" + v.commit] = &v;
  {
    const std::string pn = "the demo's program";
    syn::Shape sh;
    std::string why;
    OK(syn::shape_of(grown().wire, sh, why), why);
    syn::Recs recs;
    OK(syn::knowledge_records(sh.st, recs, why), pn + ": " + why);
    EQN(recs.size(), demo().size(), pn + ": a table per source version");
    syn::Recs text, made;
    for (auto& r : recs) {
      Parser p(r.first);
      const J t = p.all();
      auto v = by.find(t.at("source").at("ref").s + "\t" + r.second.first);
      if (v == by.end()) { OK(false, pn + ": a table for a version the demo does not have"); continue; }
      EQS(r.first, syn::statement_table(v->second->record, hex, syn::kVersion >= 7), pn + ": " + v->second->ref + "'s table is its analysis made text-free");
      Parser pa(v->second->record);
      const J a = pa.all();
      for (auto sec : {"claims", "decisions", "caveats"})
        for (auto& c : a.at(sec).a) {
          const std::string& x = c.at("claim").s;
          if (x.size() > 12) OK(r.first.find(x) == std::string::npos, pn + ": no statement's text in the table: " + x);
        }
      for (auto sec : {"claims", "decisions", "caveats"})
        for (auto& c : t.at(sec).a) OK(c.at("claim").s.size() == 1 + hex && c.at("claim").s[0] == '#' && c.at("features").t == 'o', pn + ": a wording token and features");
      text.push_back({v->second->record, r.second});
      made.push_back({syn::statement_table(v->second->record, hex), r.second});
    }
    // The program's knowledge and the analysed records made text-free answer alike; the text's answers are the same once each
    // statement's text is its token, but for the answers that search the text itself.
    KB kp = mm::kb_of(recs), km = mm::kb_of(made), kt = mm::kb_of(text);
    std::vector<std::pair<std::string, std::string>> ops;
    for (auto& kv : sh.st) if (kv.second.ops[0].op == syn::ANSWER) ops.push_back({kv.second.ops[0].s[1], kv.second.ops[0].s[2]});
    OK(ops.size() > 5, pn + ": the ops the program recorded");
    // Each statement's text (the demo's, and the what-if presets' hypotheses), escaped as answers write it, and its token; and
    // a conflict's attribute, which is the statement's wording skeleton (its words, the numbers masked), and its hash.
    std::vector<std::pair<std::string, std::string>> masks;
    auto mask_record = [&](const std::string& record) {
      Parser pa(record);
      const J a = pa.all();
      for (auto sec : {"claims", "decisions", "caveats", "removed"})
        for (auto& c : a.at(sec).a) {
          const std::string& x = c.at("claim").s;
          masks.push_back({esc(x), "#" + word_hash(x).substr(0, hex)});
          const J& sc = c.at("scope");
          const Skel k = skeleton(x, Scope{sc.at("time_window").s, sc.at("region").s, sc.at("environment").s, sc.at("population").s, sc.at("condition").s,
                                          sc.at("client").s, sc.at("phase").s, sc.at("regime").s, sc.at("bottleneck").s});
          masks.push_back({"\"attribute\":\"" + esc(k.key) + "\"", "\"attribute\":\"" + word_hash(k.key).substr(0, hex) + "\""});
        }
    };
    for (auto& v : demo()) mask_record(v.record);
    for (auto& pr : kPresets) { std::string ref, text; if (preset_source(pr.id, ref, text)) mask_record(analyze_impl(text, ref)); }
    std::sort(masks.begin(), masks.end(), [](auto& x, auto& y) { return x.first.size() > y.first.size(); });
    auto masked = [&](std::string s) {
      for (auto& m : masks) for (size_t at = 0; !m.first.empty() && (at = s.find(m.first, at)) != std::string::npos; at += m.second.size()) s.replace(at, m.first.size(), m.second);
      return s;
    };
    std::vector<std::string> ap(ops.size()), am(ops.size()), at(ops.size());
    mm::Classical classical;
    mm::with_kb(kp, [&] { for (size_t i = 0; i < ops.size(); i++) ap[i] = reason_impl(ops[i].first, ops[i].second); });
    mm::with_kb(km, [&] { for (size_t i = 0; i < ops.size(); i++) am[i] = reason_impl(ops[i].first, ops[i].second); });
    mm::with_kb(kt, [&] { for (size_t i = 0; i < ops.size(); i++) at[i] = masked(reason_impl(ops[i].first, ops[i].second)); });
    size_t same_text = 0;
    std::vector<std::string> differ;
    for (size_t i = 0; i < ops.size(); i++) {
      EQS(ap[i], am[i], pn + ": " + ops[i].first + " " + ops[i].second + " over the program's knowledge");
      if (ap[i] == at[i]) same_text++;
      else if (differ.size() < 8) {
        differ.push_back(ops[i].first + " " + ops[i].second);
        size_t d = 0;
        while (d < ap[i].size() && d < at[i].size() && ap[i][d] == at[i][d]) d++;
        const size_t from = d > 160 ? d - 160 : 0;
        printf("# DIFF %s %s\n#  program: %s\n#  text:    %s\n", ops[i].first.c_str(), ops[i].second.c_str(), ap[i].substr(from, 400).c_str(), at[i].substr(from, 400).c_str());
      }
    }
    printf("# %s: %zu ops over the program's knowledge; %zu answer as the text does (masked); differ: %s\n", pn.c_str(), ops.size(), same_text, syn::join_with(differ, "; ").c_str());
    EQN(same_text, ops.size(), pn + ": every answer is the text's, its statements' text and skeletons masked");
  }
  // The op, over the resident program and over a program given.
  std::string why;
  OK(!syn::set_resident(grown().wire, why).empty(), why);
  const J k = parse(reason_impl("synprog.knowledge", "{\"show\":1}"));
  EQN((size_t)k.at("sources").d, demo().size(), "synprog.knowledge over the resident program");
  EQN(k.at("text_free").d, k.at("statements").d, "every statement read without its text");
  OK(k.at("answers").a.size() > 5 && k.at("answers").a[0].at("answer").t != 'n', "its answers");
  const J l = parse(reason_impl("synprog.knowledge", "{\"ops\":[[\"conflicts\",\"\"]]}\t" + syn::envelope(grown().wire, "{}", syn::COMPACT)));
  EQN(l.at("answers").a.size(), 1, "the ops asked for");
  OK(contains(parse(reason_impl("synprog.knowledge", "{}\t" + syn::envelope(syn::compile(demo(), [] { syn::Opt o; o.version = 3; return o; }()).wire, "{}", syn::COMPACT))).at("error").s,
              "no statement tables"), "a format 3 program has none");
}
TEST("synaptic: synaptic-compact writes each lane circuit once and no meaning's own blade; the reader puts them back; a lane naming a circuit not yet written is refused") {
  syn::Opt f2;  // the lanes written as format 2 wrote them (no record implies one)
  f2.codec = {0, syn::FR_INTERN, 0, 0};
  const std::string w = syn::compile(demo(), f2).wire;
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
  const std::string& w = grown().wire;
  const J a = parse(reason_impl("synprog.append", rec::b64(w)));
  EQN(D(a, "added_commits"), 0); EQN(D(a, "appended_bytes"), 0); EQ(at(a, "prefix_kept"), "true");
}

TEST("synaptic: Hebbian consolidation: SYN_FUSE only where due, pointing at its atomic ops; the masks are the same without the fuses") {
  syn::Shape sh;
  std::string why;
  OK(syn::shape_of(grown().wire, sh, why), why);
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
    const syn::Run with = syn::run(grown().wire, q, true, syn::Caps(), why), without = syn::run(grown().wire, q, false, syn::Caps(), why);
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
  const syn::Run r = syn::run(grown().wire, true, true, syn::Caps(), why);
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

TEST("synaptic: Classical, QPU Space and Parity give the same reasoning masks at every commit and branch, with the codec's options or without") {
  syn::Opt full;
  full.codec = {0, syn::FR_KEEP, 0, 0};
  syn::Grower L = syn::compile(demo(), full), C = grown();
  OK(syn::add_preset_branches(L) > 0 && syn::add_preset_branches(C) > 0);
  for (auto* g : {&L, &C}) {
    const J r = parse(syn::run_json("all", g->wire, syn::Caps()));
    const std::string name = g == &L ? "written in full" : "the default codec";
    EQ(at(r, "match"), "true", name + ": " + js(at(r, "modes.2.mismatches")) + js(at(r, "modes.2.problems")));
    EQN(at(r, "modes").a.size(), 3, name);
    EQ(at(r, "modes.2.parity.identical"), "true", name);
    EQN(D(r, "modes.2.parity.commits_diff"), 0); EQN(D(r, "modes.2.parity.lane_mask_diff"), 0); EQN(D(r, "modes.2.parity.soma_mask_diff"), 0);
    EQ(at(r, "modes.2.parity.branches_identical"), "true");
    OK(D(r, "modes.2.parity.max_abs_err.lanes") < 2e-4 && D(r, "modes.2.parity.max_abs_err.source_energies") < 1e-6, js(at(r, "modes.2.parity")));  // 12-bit tables far from the boundary; f32 near it
    EQS(S(r, "modes.0.evolution_digest"), S(r, "modes.1.evolution_digest"));
    EQ(at(r, "fusion.same_without"), "true");
    OK(!has(at(r, "modes.2"), "reasoner"), "no re-run over records: the program has none");
  }
  std::string why;
  const syn::Run a = syn::run(L.wire, true, true, syn::Caps(), why), b = syn::run(C.wire, true, true, syn::Caps(), why);
  OK(a.evolution == b.evolution && a.branch_masks == b.branch_masks && a.dispatch.digest == b.dispatch.digest, "both codecs reason alike");
}

TEST("synaptic: bounded dispatch: dense, sparse and forced routing, chunks under the cap, the same masks as Classical") {
  std::vector<syn::SomaTask> ts;
  for (int i = 0; i < 40; i++) {
    syn::SomaTask t;
    t.workspace = i % 2 ? "main" : "fineweb"; t.reg_id = "c" + std::to_string(i); t.order = 40 - i;
    t.n_raw = i % 4 == 0 ? 20 : i % 4 == 1 ? 12 : i % 4 == 2 ? 8 : 15;
    const int terms = t.n_raw == 15 ? 3000 : 30;
    for (int k = 0; k < terms; k++) t.terms.push_back({((uint64_t)k * 2654435761u) & (((uint64_t)1 << t.n_raw) - 1), (k % 7 ? 1.0 : -0.5) * std::ldexp(1.0, -(k % 30))});
    if (i == 3) t.terms.push_back({1, 1e-50});  // an amplitude f32 cannot hold
    t.alpha = syn::alpha_of(1.0);
    ts.push_back(std::move(t));
  }
  syn::Caps big, small;
  small.max_pipeline_bytes = 64 * 1024;
  std::vector<syn::SomaTask> t1 = ts, t2 = ts, t3 = ts;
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
  std::vector<syn::SomaTask> t4 = ts;
  const syn::Dispatch f = syn::dispatch(t4, tiny, true);
  OK(f.fallback > 0 && f.peak_bytes <= tiny.max_pipeline_bytes && f.mask_diff == 0 && f.digest == c.digest, std::to_string(f.fallback) + " on the CPU, peak " + std::to_string(f.peak_bytes));
  // Sorted by workspace, commit order, register id.
  for (size_t i = 1; i < t1.size(); i++) OK(std::tie(t1[i - 1].workspace, t1[i - 1].order) <= std::tie(t1[i].workspace, t1[i].order));
}

TEST("synaptic: stress: 1,000 entities, ~5,000 claims and high-n sources stay under max_pipeline_bytes, in chunks under a small cap; Classical equals QPU Space") {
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

TEST("synaptic: reasoner ops: compile, inspect, load, reason, query with citations (spans and hashes, no text), a what-if branch from the statement tables") {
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
  OK(!has(cite, "text") && !has(cite, "text_verified") && S(cite, "text_hash").size() == 8 && D(cite, "byte_length") > 0, js(cite));
  OK(!S(cite, "commit_sha").empty() && S(cite, "register_id").size() == 16 && S(cite, "source_sha1").size() == 40 && !has(cite, "capsule_id") && !has(cite, "record_id"), js(cite));
  const J one = parse(reason_impl("synprog.cite", S(q, "findings.0.somata.0.statement")));
  EQ(at(one, "citations.0"), js(cite));
  const J f = parse(reason_impl("synprog.fork", R"({"preset":"cache-ttl-30m","mode":"parity"})"));
  OK(f.at("error").t != 's', js(f));
  EQ(at(f, "parity"), "true");
  OK(D(f, "introduced_count") + D(f, "resolved_count") > 0, js(f).substr(0, 600));
  OK(D(f, "telemetry.branches") > D(env, "telemetry.branches"), "the branch is appended");
  // The branch is reasoned against the knowledge the statement tables give, without text: the same on a program compiled
  // without the presets' branches.
  const J envc = parse(reason_impl("synprog.compile", R"({"source":"demo","profile":"synaptic-compact","branches":false})"));
  const J fc = parse(reason_impl("synprog.fork", R"({"preset":"cache-ttl-30m","mode":"parity"})"));
  OK(fc.at("error").t != 's', js(fc));
  EQ(at(fc, "parity"), "true");
  EQN(D(fc, "introduced_count"), D(f, "introduced_count")); EQN(D(fc, "resolved_count"), D(f, "resolved_count"));
  EQJ(at(fc, "mergeable"), at(f, "mergeable"));
  OK(D(fc, "telemetry.branches") > D(envc, "telemetry.branches"), "the branch is appended");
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
    EQS(m.id, rec::sha1_hex(syn::ir_text(m)));
  }
  syn::Shape sh;
  std::string why;
  OK(syn::shape_of(syn::compile(vs, syn::Opt()).wire, sh, why), why);
  size_t groups = 0;
  for (auto it = sh.st.lower_bound("3G\t"); it != sh.st.end() && it->first.compare(0, 3, "3G\t") == 0; ++it, groups++) {
    const syn::MeaningIR m = syn::ir_of(it->second);
    EQS(rec::sha1_hex(syn::ir_text(m)), m.id, "a group's meaning_id is the hash of what it holds");
  }
  EQN(groups, 8);
  // The program writes the groups, but no meaning_id: each is derived on load (8 groups, 1 relation); its segments rebuild
  // their fuses and kernels.
  EQN(sh.c.derived, 9);
  EQN(sh.c.derived_segments, sh.c.segs.size());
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
  // Every codec keeps the same ledgers: written in full, or with its options.
  const std::vector<mm::Version> vs = syn::phrasing_versions();
  syn::Opt full;
  full.codec = {0, syn::FR_KEEP, 0, 0};
  syn::Shape a, b;
  std::string why;
  OK(syn::shape_of(syn::compile(vs, syn::Opt()).wire, a, why) && syn::shape_of(syn::compile(vs, full).wire, b, why), why);
  auto ledgers = [](const syn::State& st) {
    std::vector<syn::Ins> w;
    for (auto& kv : st) if (syn::has_ledger(kv.second.ops[0])) for (auto& x : kv.second.ops) if (x.op == syn::WITNESS_APPEND) w.push_back(x);
    return w;
  };
  OK(ledgers(a.st) == ledgers(b.st), "the same witnesses whatever the codec");
  EQN(ledgers(a.st).size(), 18);
  // Each witness's span and hash are the source's: the hash of the bytes it spans.
  std::map<std::string, const mm::Version*> src;
  for (auto& v : vs) src[v.commit] = &v;
  size_t hashed = 0;
  for (auto& x : syn::expand(a.st)) {
    auto v = src.find(x.r.commit);
    if (v == src.end()) continue;
    for (auto& kv : a.st)
      if (syn::has_ledger(kv.second.ops[0]))
        for (auto& op : kv.second.ops) {
          if (op.op != syn::WITNESS_APPEND) continue;
          const syn::Wit w = syn::wit_of(op);
          if (syn::source_key(w.ordinal, w.index) != x.key || w.off < 0 || w.len <= 0) continue;
          EQN(w.hash, syn::span_hash(v->second->source, true, w.off, w.len), w.id);
          hashed++;
        }
  }
  OK(hashed > 0, "witness spans hashed");
  parse(reason_impl("synprog.compile", R"({"source":"demo","branches":false})"));
}
// ---- the codec (format 3)
const J& codecs_check() { static const J r = parse(reason_impl("synprog.codecs", R"({"source":"demo"})")); return r; }
const J& variant(const std::string& name) {
  static const J none;
  for (auto& v : at(codecs_check(), "variants").a) if (S(v, "variant") == name) return v;
  return none;
}
syn::Opt codec_opt(syn::CodecReq req) { syn::Opt o; o.codec = req; return o; }
std::set<std::string> meaning_ids(const syn::State& st) {
  std::set<std::string> ids;
  for (auto it = st.lower_bound("3G\t"); it != st.end() && it->first.compare(0, 3, "3G\t") == 0; ++it) ids.insert(it->second.ops[0].s[0]);
  return ids;
}

TEST("synaptic codec: the header names every option; each variant round-trips and keeps the same meaning_ids, citations and bounds, reasoning alike in Classical, QPU Space and under a tight cap") {
  const J& r = codecs_check();
  EQ(at(r, "ok"), "true", js(r).substr(0, 1500));
  EQN(at(r, "variants").a.size(), syn::variants().size());
  for (auto& v : at(r, "variants").a) {
    const std::string n = S(v, "variant");
    EQ(at(v, "round_trip"), "true", n);
    EQ(at(v, "meaning_ids_identical"), "true", n);
    for (const char* k : {"classical_qpu_identical", "masks_identical", "families_identical", "dispatch_identical", "citations_identical", "bounds_identical", "ok"})
      EQ(at(v, std::string("parity.") + k), "true", n + ": " + k);
    EQN(D(v, "parity.answers_identical"), D(v, "parity.answers"), n);
    OK(D(v, "parity.max_abs_err.lanes") < 2e-4 && D(v, "parity.max_abs_err.source_energies") < 1e-6, n + ": " + js(at(v, "parity.max_abs_err")));
  }
  // The header's codec byte: the defaults, and each option as it was asked for.
  const std::string& c = grown().wire;
  EQN((unsigned char)c[7], syn::C_SINGLE | syn::C_REBUILD | syn::C_TABLES);  // intern_templates: 0
  EQS(S(variant("synaptic-compact"), "codec.frames"), "intern_templates");
  EQS(S(variant("synaptic-compact drop_frames"), "codec.frames"), "drop_frames");
  EQS(S(variant("synaptic-compact keep_frames"), "codec.frames"), "keep_frames");
  EQS(S(variant("synaptic-compact format-2"), "codec.single_witness"), "group_all");
  EQS(S(variant("synaptic-compact format-2"), "codec.derived"), "materialize");
  for (auto& v : syn::variants()) {
    syn::Codec back;
    const syn::Codec want = syn::effective_codec(v.req);
    OK(syn::Codec::of(want.bits(), back) && back == want, v.name);
    EQN(D(variant(v.name), "codec.bits"), want.bits(), v.name);
  }
  // Smaller with each option (the demo is tiny: every step still counts), drop_frames the largest of the three frame modes in
  // synaptic-compact (its meaning_ids are stored, 20 bytes each, where a template is 8).
  const double f2 = D(variant("synaptic-compact format-2"), "program_bytes"), def = D(variant("synaptic-compact"), "program_bytes");
  OK(D(variant("synaptic-compact single interned"), "program_bytes") < f2, js(variant("synaptic-compact single interned")));
  OK(def < D(variant("synaptic-compact single interned"), "program_bytes") && def < D(variant("synaptic-compact group_all rebuild interned"), "program_bytes"), js(at(r, "variants")).substr(0, 600));
  OK(def <= D(variant("synaptic-compact keep_frames"), "program_bytes") && def < D(variant("synaptic-compact drop_frames"), "program_bytes"));
  OK(D(variant("synaptic-compact"), "records.single_witness") > 40 && D(variant("synaptic-compact format-2"), "records.single_witness") == 0, js(variant("synaptic-compact")));
  OK(D(variant("synaptic-compact"), "implied_lanes") > 0 && D(variant("synaptic-compact"), "rebuilt.fuses") > 0 && D(variant("synaptic-compact"), "rebuilt.kernels") > 0);
  // Written in full with single-witness records and interned tables: no derived segment, single-witness records.
  syn::Shape sh;
  std::string why;
  OK(syn::shape_of(syn::compile(demo(), codec_opt({1, -1, 0, 1})).wire, sh, why), why);
  EQN(sh.c.derived_segments, 0);
  OK(sh.c.singles > 0, "single-witness records");
  // A profile or an option this build does not take is refused before compiling; unknown names too.
  OK(contains(S(parse(reason_impl("synprog.compile", R"({"source":"demo","profile":"lossless-full"})")), "error"), "lossless-full profile was removed"));
  OK(contains(S(parse(reason_impl("synprog.compile", R"({"source":"demo","profile":"synaptic-compact","tables":"sometimes"})")), "error"), "tables is one of"));
  OK(contains(S(parse(reason_impl("synprog.codecs", R"({"variants":["nonsense"]})")), "error"), "unknown codec variant"));
  // With compare, the telemetry puts the program's bytes against the raw text of its versions.
  const J cmp = parse(reason_impl("synprog.compile", R"({"source":"demo","profile":"synaptic-compact","branches":false,"compare":true})"));
  EQN(D(cmp, "telemetry.compare.program_bytes"), D(cmp, "telemetry.program_bytes"));
  OK(D(cmp, "telemetry.compare.raw_bytes") == D(cmp, "telemetry.raw_bytes") && D(cmp, "telemetry.compare.raw_bytes") > 0, js(at(cmp, "telemetry.compare")));
  EQN(std::round(1000 * D(cmp, "telemetry.compare.program_bytes") / D(cmp, "telemetry.compare.raw_bytes")) / 1000, D(cmp, "telemetry.compare.ratio_vs_raw"));
}

TEST("synaptic codec: compact_single_witness writes a single-witness meaning as one record; a later witness promotes it to a group with an append-only delta, its record never rewritten") {
  const J& r = demo_check();
  EQ(at(r, "growth.prefix_compiled_alone"), "true");
  EQ(at(r, "growth.resumed_from_half"), "true");
  EQN(D(r, "growth.appended"), 8);
  OK(D(r, "growth.promoted") > 0, js(at(r, "growth")));
  EQN(D(r, "growth.records_rewritten"), 0);
  OK(D(r, "growth.witnesses_appended") >= D(r, "growth.promoted"), js(at(r, "growth")));
  OK(D(r, "telemetry.records.single_witness") > 0 && D(r, "telemetry.records.meaning_groups") > 0, js(at(r, "telemetry.records")));
  // The phrasings: "Checkout Service latency is 250 ms." is one witness at the first commit, five by the last. Every prefix of
  // commits compiled alone is the first bytes of the whole program; the commit that witnesses it again appends witnesses
  // onto it (WITNESS_APPEND by reference) and writes no meaning record for it.
  const std::vector<mm::Version> vs = syn::phrasing_versions();
  const syn::Opt co = codec_opt({});
  const syn::Grower whole = syn::compile(vs, co);
  for (size_t k = 1; k < vs.size(); k++) {
    const syn::Grower part = syn::compile(std::vector<mm::Version>(vs.begin(), vs.begin() + (long)k), co);
    OK(part.wire == whole.wire.substr(0, whole.ends[k - 1]), "the first " + std::to_string(k) + " commit(s) are the program's first bytes");
  }
  syn::Container c;
  std::string why;
  OK(syn::unframe(whole.wire, c, why), why);
  syn::Replay R;
  std::map<std::string, size_t> last_single;  // meaning_id -> the last commit where it had one witness
  size_t promoted = 0, k = 0;
  OK(syn::replay(whole.wire, R, why, [&](const syn::Seg& s, const syn::State& st, const syn::View&, bool) {
    for (auto it = st.lower_bound("3G\t"); it != st.end() && it->first.compare(0, 3, "3G\t") == 0; ++it) {
      size_t w = 0;
      for (auto& x : it->second.ops) w += x.op == syn::WITNESS_APPEND;
      const std::string& mid = it->second.ops[0].s[0];
      if (w == 1) { last_single[mid] = k; continue; }
      auto f = last_single.find(mid);
      if (f == last_single.end() || f->second + 1 != k) continue;
      promoted++;
      bool record = false, appended = false;
      for (auto& x : syn::stored_ops(s)) { record = record || (syn::is_meaning(x) && x.s[0] == mid); appended = appended || (x.op == syn::WITNESS_APPEND && x.n[0] == syn::W_REF); }
      OK(!record && appended, "promoted at commit " + std::to_string(k + 1) + " by appended witnesses alone: " + mid);
    }
    k++;
    return true;
  }), why);
  OK(promoted > 0, "a single-witness meaning promoted");
  OK(c.singles > c.groups, std::to_string(c.singles) + " single-witness records, " + std::to_string(c.groups) + " groups written");
  // group_all writes every meaning as a group; the same state.
  syn::Shape a, b;
  OK(syn::shape_of(whole.wire, a, why) && syn::shape_of(syn::compile(vs, codec_opt({0, -1, -1, -1})).wire, b, why), why);
  EQN(b.c.singles, 0);
  OK(a.st.size() == b.st.size() && meaning_ids(a.st) == meaning_ids(b.st), "the same state under group_all");
  for (auto& kv : a.st) { auto it = b.st.find(kv.first); OK(it != b.st.end() && it->second.ops == kv.second.ops, kv.first); }
}

TEST("synaptic codec: SYN_FUSE rebuilt on load: fused after 3 unchanged commits, unfused when its lane changes; the same ops as a program that stores them") {
  const std::string wd = syn::compile(demo(), codec_opt({})).wire, wm = syn::compile(demo(), codec_opt({-1, -1, 0, -1})).wire;
  syn::Container cd, cm;
  std::string why;
  OK(syn::unframe(wd, cd, why) && syn::unframe(wm, cm, why), why);
  EQN(cd.segs.size(), cm.segs.size());
  size_t stored = 0, fuses = 0;
  for (size_t k = 0; k < cd.segs.size() && k < cm.segs.size(); k++) {
    for (auto& x : syn::stored_ops(cd.segs[k])) stored += x.op == syn::SYN_FUSE || x.op == syn::RM_KERNEL;
    for (auto& x : cm.segs[k].ops) fuses += x.op == syn::SYN_FUSE;
    OK(cd.segs[k].ops == cm.segs[k].ops, "segment " + std::to_string(k + 1) + ": rebuilt, the ops the materialized program stores");
  }
  EQN(stored, 0);
  EQN(cd.rebuilt_fuses, fuses);
  OK(fuses > 0 && cd.rebuilt_kernels > 0, std::to_string(fuses) + " fuses, " + std::to_string(cd.rebuilt_kernels) + " kernels");
  // The lifecycle, commit by commit: a lane fuse appears where its lane has been the same for three commits (and may fuse),
  // and goes where its lane changed, went, or may no longer fuse.
  syn::Replay R;
  std::vector<std::map<std::string, std::vector<syn::Ins>>> lanes;  // per commit: lane key -> its ops
  std::vector<std::set<std::string>> fused, fusable;
  OK(syn::replay(wd, R, why, [&](const syn::Seg&, const syn::State& st, const syn::View& v, bool branch) {
    if (branch) return true;
    lanes.push_back({}); fused.push_back({}); fusable.push_back({});
    for (auto& l : v.lanes) { lanes.back()[l.key] = st.at(l.key).ops; if (syn::lane_fusable(l)) fusable.back().insert(l.key); }
    for (auto& kv : v.fuses) if (kv.second->ops[0].n[0] == syn::F_LANE) fused.back().insert("9L\t" + kv.second->ops[0].s[0] + "\t" + kv.second->ops[0].s[1]);
    return true;
  }), why);
  auto same = [&](size_t a, size_t b, const std::string& key) {
    auto x = lanes[a].find(key), y = lanes[b].find(key);
    if (x == lanes[a].end() || y == lanes[b].end()) return false;
    auto sig = [](std::vector<syn::Ins> o) { o.erase(std::remove_if(o.begin(), o.end(), [](const syn::Ins& i) { return i.op == syn::WITNESS_REF; }), o.end()); return o; };
    return sig(x->second) == sig(y->second);
  };
  size_t on = 0, off = 0;
  for (size_t k = 0; k < fused.size(); k++) {
    for (auto& key : fused[k]) {
      if (k && fused[k - 1].count(key)) continue;
      on++;
      OK(k >= 2 && same(k, k - 1, key) && same(k - 1, k - 2, key) && fusable[k].count(key), "fused at commit " + std::to_string(k + 1) + " after three unchanged commits: " + key);
    }
    if (k)
      for (auto& key : fused[k - 1])
        if (!fused[k].count(key)) { off++; OK(!same(k, k - 1, key) || !fusable[k].count(key), "unfused at commit " + std::to_string(k + 1) + " where its lane changed: " + key); }
  }
  OK(on > 0 && off > 0, std::to_string(on) + " fused, " + std::to_string(off) + " unfused");
}

TEST("synaptic codec: tamper, truncation and option mismatches are refused in every codec; drop_frames verifies its stored meaning_ids directly") {
  const std::string drop = syn::compile(demo(), codec_opt({-1, syn::FR_DROP, -1, -1})).wire;
  for (const std::string* w : {&grown().wire, &drop}) {
    EQS(refusal(*w), "");
    size_t cut_ok = 0, flip_ok = 0, cuts = 0, flips = 0;
    syn::Container whole;
    std::string why;
    OK(syn::unframe(*w, whole, why), why);
    std::set<size_t> ends;  // a cut where a segment ends is the program of the commits before it (it is append-only)
    for (auto& sg : whole.segs) ends.insert(sg.at + sg.bytes);
    for (size_t n = 13; n < w->size(); n += 1 + w->size() / 97, cuts++) {
      const std::string r = refusal(w->substr(0, n));
      const bool ok = ends.count(n) ? r.empty() : contains(r, "truncated");
      cut_ok += ok;
      OK(ok, "cut at " + std::to_string(n) + " of " + std::to_string(w->size()) + (ends.count(n) ? " (a segment's end)" : "") + ": " + r);
    }
    for (size_t i = 4; i < w->size(); i += 1 + w->size() / 89, flips++) { std::string d = *w; d[i] ^= 0x10; flip_ok += !refusal(d).empty(); }
    EQN(cut_ok, cuts);
    EQN(flip_ok, flips);
  }
  // drop_frames: no frame, the meaning_ids as compiled (the same as with templates); a frame or a malformed id is refused.
  syn::Shape a, b;
  std::string why;
  OK(syn::shape_of(drop, a, why) && syn::shape_of(grown().wire, b, why), why);
  OK(meaning_ids(a.st) == meaning_ids(b.st) && !meaning_ids(a.st).empty(), "the same meaning_ids");
  for (auto it = a.st.lower_bound("3G\t"); it != a.st.end() && it->first.compare(0, 3, "3G\t") == 0; ++it) EQS(it->second.ops[0].s[3], "");
  // A relation has no frame: its id is still derived. A meaning's is stored, so the program derives fewer ids.
  OK(a.c.derived < b.c.derived, std::to_string(a.c.derived) + " derived ids under drop_frames, " + std::to_string(b.c.derived) + " under intern_templates");
  const std::string framed = syn::forge(drop, [](std::vector<syn::Seg>& ss) { for (auto& x : ss[0].ops) if (syn::is_meaning(x)) { x.s[3] = "#0123456789abcdef"; return; } });
  OK(contains(refusal(framed), "a wording frame in a program that drops its frames"), refusal(framed));
  const std::string short_id = syn::forge(drop, [](std::vector<syn::Seg>& ss) { for (auto& x : ss[0].ops) if (syn::is_meaning(x)) { x.s[0] = "abc"; return; } });
  OK(contains(refusal(short_id), "not 40 hex digits"), refusal(short_id));
  // intern_templates: a meaning_id that is not its invariants' hash (another template under it).
  const std::string templ = syn::forge(grown().wire, [](std::vector<syn::Seg>& ss) { for (auto& x : ss[0].ops) if (syn::is_meaning(x)) { x.s[3] = "#0123456789abcdef"; return; } });
  OK(contains(refusal(templ), "not the hash of its invariants"), refusal(templ));
  // A program grows only with the options it was written with.
  syn::Grower g;
  size_t added = 0;
  OK(!syn::resume(g, grown().wire, demo(), codec_opt({-1, syn::FR_DROP, -1, -1}), added, why) && contains(why, "grows only with the options it was written with"), why);
  OK(syn::resume(g, grown().wire, demo(), codec_opt({1, syn::FR_INTERN, -1, -1}), added, why) && added == 0, why);
  // A header with codec bits this build does not know; a frame mode past drop_frames.
  std::string bits = grown().wire;
  bits[7] = (char)(syn::C_FRAMES | syn::C_REBUILD);
  OK(contains(refusal(syn::with_crc(bits)), "unknown codec bits"), refusal(syn::with_crc(bits)));
  // Bodies under a header naming other options: interned tables read as inline ones, single-witness records as groups.
  const std::string wire = grown().wire;
  const uint8_t cb = (uint8_t)wire[7];
  for (uint8_t other : {(uint8_t)(cb & ~syn::C_TABLES), (uint8_t)(cb & ~syn::C_SINGLE), (uint8_t)(cb & ~syn::C_REBUILD), (uint8_t)(cb | (syn::FR_DROP << 1))})
    OK(!refusal(syn::rechained(wire, syn::header(syn::COMPACT, syn::F_DEFLATE, kSynprogVersion, other))).empty(), "codec " + std::to_string(other) + " refused");
}

TEST("synaptic codec: format 3, 2 and 1 programs still read, reason and grow as they were written, their sources with 1.x heads") {
  // Format 2 synaptic-compact: its codec implied (group_all, templates, ops in full, an inline pool), its bytes the same.
  syn::Opt f2c = codec_opt({0, syn::FR_INTERN, 0, 0});
  f2c.version = 2;
  const std::string v2 = syn::rechained(syn::compile(demo(), f2c).wire, syn::header(syn::COMPACT, syn::F_DEFLATE, 2));
  // Format 1: the same codec, implied.
  syn::Opt f1 = f2c;
  f1.version = 1;
  const std::string v1 = syn::rechained(syn::compile(demo(), f1).wire, syn::header(syn::COMPACT, syn::F_DEFLATE, 1));
  // Format 3: the codec in its header, its sources with 1.x heads (their records' git blob ids).
  syn::Opt f3 = codec_opt({});
  f3.version = 3;
  const syn::Grower g3 = syn::compile(demo(), f3);
  const std::string v3 = syn::rechained(g3.wire, syn::header(syn::COMPACT, syn::F_DEFLATE, 3, (uint8_t)g3.wire[7]));
  std::string why;
  for (auto& p : {std::make_pair(&v3, 3), std::make_pair(&v2, 2), std::make_pair(&v1, 1)}) {
    const std::string& w = *p.first;
    EQS(refusal(w), "");
    syn::Container c;
    OK(syn::unframe(w, c, why), why);
    EQN(c.version, p.second);
    if (p.second < 3) OK(c.codec == syn::implied_codec(), syn::codec_json(c.codec));
    for (auto& x : c.segs) for (auto& y : x.ops) OK(!syn::is_register(y), "format " + std::to_string(p.second) + ": no register");
    const J r = parse(syn::run_json("all", w, syn::Caps()));
    EQ(at(r, "match"), "true", js(at(r, "modes.2")).substr(0, 600));
    std::string back;
    OK(syn::reencode(w, back, why) && back == w, "format " + std::to_string(p.second) + " round-trips");
    // Grown from its first half: the same version, the whole program.
    const auto groups = syn::by_commit(demo());
    syn::Grower g;
    size_t added = 0;
    std::string half = w.substr(0, 12);
    for (size_t k = 0; k < c.segs.size() && k < groups.size() / 2; k++) half += w.substr(c.segs[k].at, c.segs[k].bytes);
    OK(syn::resume(g, half, demo(), syn::Opt(), added, why), why);
    EQN(added, groups.size() - groups.size() / 2);
    OK(g.wire == w, "format " + std::to_string(p.second) + " grows as it was written");
  }
}

TEST("synaptic codec: stress: single-witness records, templates, rebuilt fuses and interned tables dispatch in chunks under a small cap with the masks of the ops written in full") {
  const J l = parse(reason_impl("synprog.stress", R"({"entities":400,"commits":3,"single_witness":"group_all","frames":"keep_frames","derived":"materialize","tables":"inline"})"));
  const J c = parse(reason_impl("synprog.stress", R"({"entities":400,"commits":3})"));
  const J d = parse(reason_impl("synprog.stress", R"({"entities":400,"commits":3,"frames":"drop_frames","tables":"inline"})"));
  for (const J* r : {&l, &c, &d}) {
    EQ(at(*r, "ok"), "true", js(*r).substr(0, 800));
    OK(D(*r, "tight.chunks") > 1 && D(*r, "tight.peak_bytes") <= D(*r, "tight.max_pipeline_bytes"), js(at(*r, "tight")));
    EQS(S(*r, "tight.mask_digest"), S(l, "dispatch.mask_digest"));
  }
  EQS(S(l, "telemetry.codec.single_witness"), "group_all");
  EQS(S(c, "telemetry.codec.single_witness"), "compact_single_witness");
  EQS(S(d, "telemetry.codec.frames"), "drop_frames");
  OK(D(c, "telemetry.records.single_witness") > 0 && D(c, "telemetry.implied_lanes") > 0, js(at(c, "telemetry.records")));
}
TEST("synaptic: a synaptic-compact program grows without the text of the commits it has: its knowledge from its statement tables, each statement's frame and span hash from its ledgers; the program grown is the one compiled from all the text") {
  std::vector<std::string> commits;
  for (auto& v : demo()) if (commits.empty() || commits.back() != v.commit) commits.push_back(v.commit);
  OK(commits.size() > 3, "the demo's commits");
  for (const syn::CodecReq req : std::vector<syn::CodecReq>{{-1, -1, -1, -1}, {0, syn::FR_KEEP, 0, 0}}) {
    const syn::Opt o = codec_opt(req);
    const syn::Grower whole = syn::compile(demo(), o);
    EQN(whole.ends.size(), commits.size());
    for (size_t k : {(size_t)1, commits.size() / 2, commits.size() - 1}) {
      std::vector<mm::Version> more;
      for (auto& v : demo()) if ((size_t)(std::find(commits.begin(), commits.end(), v.commit) - commits.begin()) >= k) more.push_back(v);
      syn::Grower g;
      size_t added = 0;
      std::string why;
      const bool ok = syn::grow(g, whole.wire.substr(0, whole.ends[k - 1]), more, o, added, why);
      OK(ok, why);
      EQN(added, commits.size() - k);
      OK(ok && g.wire == whole.wire, "grown from commit " + std::to_string(k) + " (" + syn::codec_json(syn::effective_codec(req)) + "): " + std::to_string(g.wire.size()) + " B, compiled " + std::to_string(whole.wire.size()) + " B");
    }
  }
  // Without its frames, a program does not grow this way.
  syn::Grower g;
  size_t added = 0;
  std::string why;
  const syn::Grower drop = syn::compile(demo(), codec_opt({-1, syn::FR_DROP, -1, -1}));
  OK(!syn::grow(g, drop.wire.substr(0, drop.ends[1]), std::vector<mm::Version>(), codec_opt({-1, syn::FR_DROP, -1, -1}), added, why) && contains(why, "drop_frames"), why);
}
TEST("synaptic: chain: SHA-256, SHA-512 and HMAC-SHA256 give the reference digests; Ed25519 keys and signatures are RFC 8032's, and a changed message, signature or key, or a signature past the group order, is refused") {
  struct H { size_t n; const char *s256, *s512; };
  for (const H& h : std::vector<H>{
      {0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e"},
      {3, "6ab0dba1f4f1dfbb37b4f9eeb092c09fca4900ad32bdcd147d8dde35d6c87c35", "8853167ab14c043919981a6409307ef68b5b726f4b80dcab259daa24b7cabcb8b4bbfd3e2e36ed98465059661f672e6529cdcc673e7eabfa78dd3186745b112a"},
      {55, "e7313d333c272e639f790978283f9eb392e843d0f29b7016828bb1daa4aac70b", "14fd424b1fcadee624da946ab03f7e1def7c0d6e00f689594319881a26ff30b875ba4c622ac13100c8cc784c9c2eb23159aecbb4a02e3999062f551193e2b256"},
      {56, "4324d65f3c103567f5589c710bc08f8523f929a9272e3af36fc968e52abc6c27", "480fa85be41ef55a41208ca28ffc8743c91cf7d24758defe6f95bfb16de614fc86b701034896b047dd571de4318853d80e0809df162f1752cb26da6ddb94a0dd"},
      {63, "81c80242132f230c3bd41b3e63bbcff16107339549214a99614ff26664625055", "ecd42a703a4e93e163d60d55e3785b1a763838b0351bc2e6f7c94b4bfb24f9aa15da5d744ebcebe11f0fc4315d45ba3a047b6e60e07448357f2795bf34b73502"},
      {64, "39e3d7b6b5d075d37d053ad89b24b41bef4f3c29760c84447cab3f3be1882241", "8f3cc30b3fb5bf963688a46488249248ac2c67f0f85a145233c6c1e3c16dcd1df634c07d1d31da02576f65b9cf64e1c3fdb318b689b8a14e2e9552bcf30fb133"},
      {111, "67d9492e628fd376e0b2efec8ca2b99b123e202cf620deb270728df979b2f73e", "68cffa6d0d76f309c9ce0d35280939f8e25990c43b7b086ccdf709be35b07d4ddba599541ff2b1c19d34ea49aeafb9659adb7ac3c0b078bb30a22d57fc6687ef"},
      {112, "96b928cff8528dbb99602c709a65b846cb6467acb8b722f0d758e4dc27bfc508", "d0865c524d1dddf7c23b799c413f5adcd7caefd3f66a9b49750ec81066012c25a8bcf94ddea6dc525691673097ca40e0101e897fc97218cfdb0704084e2bef4b"},
      {127, "a8d23e75d936f303d248888d9b165ee543f4cbafcad3c9dd2a79bd84faa11d07", "e0b6a20f1c0c88970a9340152cd5a1c1ecf3d3b8de55102741879438079473540133b812706e5dbec322c8c9523b6fc8c6d16ee626e87ad5fe3d2916afedc369"},
      {128, "d2742f1f4ac6bb7ca2b239ee18402ba8b3f9f8e652d2a72973c2b9ba11c08cf6", "99b16f17aa0b969a5b8f08f367719d516e330ccd2660b6f0688ec031dbc783de50a1cd185a2568dba75070a2403d17d4741d163578515dfd2ff756ddfe4d47b1"},
      {1000, "1e9bc38cbf860b9ec31918b065f9b52476c549a782e0e7990bed8ce3868d2371", "00e36fccf193e59697a92b5ab24666ce6326d7fa16bf10832d0991ddc591112e9dfa6a636950ed9c4d67344a760654c2ff7785e1d60094d651038735b5dccabd"},
      {100000, "d96bab6a55ee326ba206dd4a85a6e95e14360d7fabbf448f03e689c24382b7d0", "f1fb14527782d69f6cd1aa6129c5f1486e23c4fbf328139e4dc30d41f9d2ca2b1d874ee7a969f0f071b8ae46932f7c3e13458ce172800e15cae9b1a5b52c4cea"}}) {
    std::string m(h.n, '\0');
    for (size_t i = 0; i < h.n; i++) m[i] = (char)((i * 7 + 3) & 255);
    EQS(crypto::hex(crypto::sha256(m)), h.s256, std::to_string(h.n));
    EQS(crypto::hex(crypto::sha512(m)), h.s512, std::to_string(h.n));
    crypto::Sha256 piecewise;  // fed in uneven pieces
    for (size_t i = 0; i < h.n;) { const size_t k = std::min<size_t>(1 + i % 97, h.n - i); piecewise.add(m.data() + i, k); i += k; }
    EQS(crypto::hex(piecewise.done()), h.s256, std::to_string(h.n) + " in pieces");
  }
  EQS(crypto::hex(crypto::hmac256("key", "The quick brown fox jumps over the lazy dog")), "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");
  std::string k100;
  for (int i = 0; i < 100; i++) k100 += (char)i;
  EQS(crypto::hex(crypto::hmac256(k100, std::string(300, 'x'))), "8459842d7b6e5db1d3b7d56facf1a960b1e3868900fd3575adf941e5d809770e");  // a key longer than a block
  std::string all3;
  for (int r = 0; r < 3; r++) for (int i = 0; i < 256; i++) all3 += (char)i;
  struct E { const char *seed, *pk; std::string m; const char* sig; };
  for (const E& e : std::vector<E>{
      {"9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "", "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"},
      {"4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb", "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", crypto::unhex("72"), "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"},
      {"c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7", "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", crypto::unhex("af82"), "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"},
      {"0101010101010101010101010101010101010101010101010101010101010101", "8a88e3dd7409f195fd52db2d3cba5d72ca6709bf1d94121bf3748801b40f6f5c", all3, "a13f017ecf2e6073b989a45dc3733d106c6677d5e4863027a3bb55dc411fcc160f030876db0b86041072dc48cbeb085b5f80ec32c684799fba67e3b51252d605"}}) {
    const std::string seed = crypto::unhex(e.seed), pk = crypto::ed25519_public(seed), sig = crypto::ed25519_sign(seed, e.m);
    EQS(crypto::hex(pk), e.pk);
    EQS(crypto::hex(sig), e.sig);
    OK(crypto::ed25519_verify(pk, e.m, sig), e.seed);
    OK(!crypto::ed25519_verify(pk, e.m + "x", sig), "another message");
    std::string bad = sig;
    bad[5] ^= 1;
    OK(!crypto::ed25519_verify(pk, e.m, bad), "another R");
    bad = sig;
    bad[40] ^= 1;
    OK(!crypto::ed25519_verify(pk, e.m, bad), "another S");
    OK(!crypto::ed25519_verify(crypto::ed25519_public(crypto::unhex(std::string(64, 'a'))), e.m, sig), "another key");
    // S + L verifies the same equation: refused, as RFC 8032 asks (no second signature from the first).
    std::string sl = sig;
    int carry = 0;
    for (int i = 0; i < 32; i++) { const int v = (unsigned char)sl[32 + i] + (int)crypto::ed::Lq[i] + carry; sl[32 + i] = (char)(v & 255); carry = v >> 8; }
    OK(!crypto::ed25519_verify(pk, e.m, sl), "S past the order");
  }
  // The tree hash: the same bytes the same digest at any chunk boundary; a byte changed anywhere, another.
  std::string big((3 << 20) + 5, '\0');
  for (size_t i = 0; i < big.size(); i++) big[i] = (char)(i * 131 + (i >> 20));
  const std::string t1 = crypto::sha256_tree(big.data(), big.size());
  EQS(crypto::hex(crypto::sha256_tree(big.data(), big.size())), crypto::hex(t1));
  for (size_t at : {(size_t)0, (size_t)(1 << 20) - 1, (size_t)(1 << 20), big.size() - 1}) {
    std::string b2 = big;
    b2[at] ^= 1;
    OK(crypto::sha256_tree(b2.data(), b2.size()) != t1, std::to_string(at));
  }
  OK(crypto::sha256_tree(big.data(), big.size() - 1) != t1, "a byte shorter");
  EQN(crypto::random_bytes(32).size(), 32);
  OK(crypto::random_bytes(32) != crypto::random_bytes(32));
}
TEST("synaptic: native images: a compiler read back from its image (src/image.cpp) and its program grows byte for byte as the one that wrote it, without the program replayed; its knowledge too; a damaged, foreign or open one, or one given another program, is refused") {
  std::vector<std::string> commits;
  for (auto& v : demo()) if (commits.empty() || commits.back() != v.commit) commits.push_back(v.commit);
  std::string why;
  for (const syn::CodecReq req : std::vector<syn::CodecReq>{{-1, -1, -1, -1}, {0, syn::FR_KEEP, 0, 0}}) {
    const syn::Opt o = codec_opt(req);
    const syn::Grower whole = syn::compile(demo(), o);
    for (size_t k : {(size_t)1, commits.size() / 2, commits.size() - 1}) {
      std::vector<mm::Version> first, more;
      for (auto& v : demo()) ((size_t)(std::find(commits.begin(), commits.end(), v.commit) - commits.begin()) < k ? first : more).push_back(v);
      const syn::Grower g1 = syn::compile(first, o);
      std::string image, again;
      OK(img::save_grower(g1, image, why), why);
      syn::Grower g2;
      OK(img::load_grower(image, std::string(g1.wire), g2, why), why);
      OK(img::save_grower(g2, again, why) && again == image, "read back, it writes the same image");
      EQS(g2.wire, g1.wire);
      { mm::Classical classical; for (auto& grp : syn::by_commit(more)) g2.add(grp); }
      OK(g2.wire == whole.wire, "grown from its image at commit " + std::to_string(k) + " (" + syn::codec_json(syn::effective_codec(req)) + "): " +
                                  std::to_string(g2.wire.size()) + " B, compiled " + std::to_string(whole.wire.size()) + " B");
      // The knowledge alone, as a load reads it: the same image again, and the same answers.
      KB kb;
      OK(img::load_kb(img::save_kb(g1.kb), kb, why), why);
      EQN(kb.facts.size(), g1.kb.facts.size()); EQN(kb.edges.size(), g1.kb.edges.size());
      OK(img::save_kb(kb) == img::save_kb(g1.kb), "its knowledge's image read back");
      std::string a, b;
      { KB x = g1.kb; mm::with_kb(x, [&] { a = reason_impl("stats", "") + reason_impl("violations", "") + reason_impl("audit", ""); }); }
      mm::with_kb(kb, [&] { b = reason_impl("stats", "") + reason_impl("violations", "") + reason_impl("audit", ""); });
      EQS(b, a);
    }
  }
  // Refused: damaged, cut short, of another kind or another build, or with a commit open.
  const syn::Grower g = syn::compile(demo(), codec_opt({-1, -1, -1, -1}));
  std::string image;
  OK(img::save_grower(g, image, why), why);
  syn::Grower x;
  std::string bad = image;
  bad[bad.size() / 2] ^= 0x55;
  OK(!img::load_grower(bad, std::string(g.wire), x, why) && contains(why, "damaged"), why);
  OK(!img::load_grower(image.substr(0, image.size() / 2), std::string(g.wire), x, why), why);
  OK(!img::load_grower(image, g.wire.substr(0, g.wire.size() - 1), x, why) && contains(why, "another program"), why);
  OK(img::load_grower(image, std::string(g.wire), x, why) && x.wire == g.wire, why);
  KB kb;
  OK(!img::load_kb(image, kb, why) && contains(why, "another kind"), why);
  bad = image;
  bad[9] ^= 0x7f;  // the image's ABI
  OK(!img::load_grower(bad, std::string(g.wire), x, why) && contains(why, "another build"), why);
  OK(!img::load_grower("not an image at all", std::string(g.wire), x, why), why);
  syn::Grower open = g;
  open.open_commit("x", 1);
  OK(!img::save_grower(open, image, why) && contains(why, "open"), why);
}
TEST("synaptic: a commit's reasoning follows the commit: a meaning group or lane whose fingerprint is the last commit's is carried, not made, and the conflict scan re-evaluates only the buckets the commit touched; every program is byte for byte the one written with every item made, with the same counts, in every codec, and grown from an image") {
  auto counts = [](const syn::Grower& g) {
    const syn::Shape& c = g.counts;
    return std::vector<size_t>{c.meanings, c.witnesses, c.current, c.attenuated, c.restated, c.corroborated, c.statement_witnesses, c.max_witnesses,
                               c.single_witness, c.lanes, c.lane_witnesses, c.lane_fuses, c.path_fuses, c.entities, c.synapses, c.frames};
  };
  std::string why;
  const std::vector<std::pair<std::string, std::vector<mm::Version>>> histories = {{"demo", demo()}, {"phrasings", syn::phrasing_versions()}, {"stress", syn::stress_versions(60, 12)}};
  const std::vector<syn::CodecReq> opts = {{-1, -1, -1, -1}, {0, syn::FR_KEEP, 0, 0}, {-1, syn::FR_DROP, -1, -1}};
  for (auto& [name, vs] : histories)
    for (auto& req : opts) {
      const syn::Opt o = codec_opt(req);
      const std::string pn = name + " " + syn::codec_json(syn::effective_codec(req));
      syn::g_follow = false;
      const size_t made0 = syn::g_made_groups + syn::g_made_lanes, scans0 = syn::g_scans_followed + syn::g_scans_whole;
      const syn::Grower full = syn::compile(vs, o);
      EQN(syn::g_made_groups + syn::g_made_lanes, made0);  // nothing followed
      EQN(syn::g_scans_followed + syn::g_scans_whole, scans0);  // every conflict scan over every bucket
      syn::g_follow = true;
      const size_t cg = syn::g_carried_groups, cl = syn::g_carried_lanes, mg = syn::g_made_groups, sk = syn::g_scans_followed, sw = syn::g_scans_whole;
      const syn::Grower followed = syn::compile(vs, o);
      OK(syn::g_scans_followed > sk && syn::g_scans_whole - sw == 1, pn + ": every commit's conflict scan but the first's went on from the last commit's buckets (" +
                                                                 std::to_string(syn::g_scans_followed - sk) + " followed, " + std::to_string(syn::g_scans_whole - sw) + " whole)");
      OK(followed.wire == full.wire, pn + ": the same program, " + std::to_string(followed.wire.size()) + " B and " + std::to_string(full.wire.size()) + " B");
      OK(followed.ends == full.ends, pn + ": every commit's segment the same");
      OK(counts(followed) == counts(full), pn + ": the same counts");
      OK(syn::g_carried_groups > cg && syn::g_carried_lanes > cl, pn + ": groups and lanes carried (" + std::to_string(syn::g_carried_groups - cg) + ", " +
                                                                    std::to_string(syn::g_carried_lanes - cl) + ")");
      OK(syn::g_made_groups > mg, pn + ": groups made");
      // Grown from an image half way: what it kept is in the image, and the program is the same.
      std::vector<std::string> commits;
      for (auto& v : vs) if (commits.empty() || commits.back() != v.commit) commits.push_back(v.commit);
      std::vector<mm::Version> first, more;
      for (auto& v : vs) ((size_t)(std::find(commits.begin(), commits.end(), v.commit) - commits.begin()) < commits.size() / 2 ? first : more).push_back(v);
      const syn::Grower g1 = syn::compile(first, o);
      OK(g1.follow.ok, pn + ": the memos kept");
      std::string image;
      OK(img::save_grower(g1, image, why), why);
      syn::Grower g2;
      OK(img::load_grower(image, std::string(g1.wire), g2, why), why);
      OK(g2.follow.ok && g2.follow.groups.size() == g1.follow.groups.size() && g2.follow.lanes.size() == g1.follow.lanes.size(), pn + ": the memos read back");
      OK(g1.kb.d.scan_state && g2.kb.d.scan_state && g2.kb.d.scan_state->buckets.size() == g1.kb.d.scan_state->buckets.size(), pn + ": the conflict scan's buckets kept and read back");
      const size_t cg2 = syn::g_carried_groups, sw2 = syn::g_scans_whole, sk2 = syn::g_scans_followed;
      { mm::Classical classical; for (auto& grp : syn::by_commit(more)) g2.add(grp); }
      OK(g2.wire == full.wire, pn + ": grown from its image");
      OK(syn::g_carried_groups > cg2, pn + ": the image's memos carried groups");
      OK(syn::g_scans_whole == sw2 && syn::g_scans_followed > sk2, pn + ": the commits after the image went on from its buckets");
    }
  // A grower that took a whole state (resumed by replay) keeps no memos: its next commit makes every item.
  syn::Grower g = syn::compile(demo(), syn::Opt());
  OK(g.follow.ok, "a compiled grower keeps its memos");
}
TEST("synaptic: a merge compiles another program's registers onto a program, without text: each statement keeps its span hash and the frame it was first compiled with; taking one commit's versions it is the program compiled from their text, but for the metadata that counts the text's bytes") {
  const syn::Opt o = codec_opt({-1, -1, -1, -1});
  std::vector<std::string> commits;
  long long last = 0;
  for (auto& v : demo()) { if (commits.empty() || commits.back() != v.commit) commits.push_back(v.commit); last = std::max(last, v.time); }
  const syn::Grower branch = syn::compile(demo(), o);
  std::string why;
  syn::Replay R;
  OK(syn::replay(branch.wire, R, why, [](const syn::Seg&, const syn::State&, const syn::View&, bool) { return true; }), why);
  auto replayed = [&](const std::string& w, syn::Replay& X) { return syn::replay(w, X, why, [](const syn::Seg&, const syn::State&, const syn::View&, bool) { return true; }); };
  for (size_t k : {commits.size() - 1, commits.size() / 2}) {
    std::vector<mm::Version> head, rest;
    for (auto& v : demo()) ((size_t)(std::find(commits.begin(), commits.end(), v.commit) - commits.begin()) < k ? head : rest).push_back(v);
    const syn::Grower main = syn::compile(head, o);
    // The branch's latest version of each source it changed since main, as a merge takes them.
    std::map<std::string, std::string> latest;  // ref -> its register's key
    for (auto it = R.st.lower_bound("4C\t"); it != R.st.end() && it->first.compare(0, 3, "4C\t") == 0; ++it)
      if ((size_t)atoll(it->first.substr(3, 8).c_str()) > k) latest[mm::unlex(it->second.ops[0].s[0])] = it->first;
    std::set<std::string> take;
    for (auto& kv : latest) take.insert(kv.second);
    auto pick = [&](const std::string& key, const mm::Ins&) { return take.count(key) > 0; };
    std::vector<syn::Grower::RegIn> regs;
    OK(syn::registers_of(R.st, pick, regs, why), why);
    EQN(regs.size(), latest.size());
    syn::Grower g;
    size_t added = 0;
    OK(syn::grow(g, main.wire, std::vector<mm::Version>(), o, added, why), why);
    bool merged = false;
    {
      mm::Classical classical;
      g.open_commit("merge", last + 86400);
      merged = g.add_registers(regs, why);
      if (merged) g.close_commit();
    }
    OK(merged, why);
    OK(g.wire.compare(0, main.wire.size(), main.wire) == 0, "main's segments unchanged");
    syn::Container c;
    OK(syn::unframe(g.wire, c, why), why);
    syn::Replay A;
    OK(replayed(g.wire, A), why);
    // Each register taken holds the branch's statement table, and each statement the branch's span hash and frame.
    size_t tables = 0;
    for (auto it = A.st.lower_bound("4C\t"); it != A.st.end() && it->first.compare(0, 3, "4C\t") == 0; ++it) {
      if ((size_t)atoll(it->first.substr(3, 8).c_str()) != k + 1) continue;
      const mm::Ins& h = it->second.ops[0];
      const std::string ref = mm::unlex(h.s[0]);
      OK(h.s[1] == "merge" && h.n[1] == last + 86400, ref + ": the merge commit's register");
      const syn::Item& from = R.st.at(latest[ref]);
      for (auto& x : it->second.ops) if (x.op == syn::STMTS) for (auto& y : from.ops) if (y.op == syn::STMTS) tables += x.b == y.b;
    }
    EQN(tables, latest.size());
    if (k + 1 == commits.size()) {
      // One commit's versions: the program its text compiles to, but for the metadata that counts the text's bytes.
      std::vector<mm::Version> text = head;
      for (auto& v : rest) { mm::Version m = v; m.commit = "merge"; m.time = last + 86400; text.push_back(m); }
      const syn::Grower want = syn::compile(text, o);
      syn::Replay B;
      OK(replayed(want.wire, B), why);
      std::vector<std::string> differ;
      for (auto& kv : B.st) {
        auto it = A.st.find(kv.first);
        if (it == A.st.end() || syn::dig_of(it->second).a != syn::dig_of(kv.second).a || syn::dig_of(it->second).b != syn::dig_of(kv.second).b) differ.push_back(kv.first);
      }
      for (auto& kv : A.st) if (!B.st.count(kv.first)) differ.push_back("+" + kv.first);
      const std::set<std::string> sizes = {"0M\trecord_bytes"};
      std::string ds;
      bool only = true;
      for (auto& d : differ) { ds += " [" + d + "]"; only = only && sizes.count(d) > 0; }
      OK(only, "differ:" + ds);
    }
  }
  // A statement not where its program says it is: refused.
  std::set<std::string> any;
  for (auto it = R.st.lower_bound("4C\t"); it != R.st.end() && it->first.compare(0, 3, "4C\t") == 0 && any.empty(); ++it) any.insert(it->first);
  std::vector<syn::Grower::RegIn> bad;
  OK(syn::registers_of(R.st, [&](const std::string& key, const mm::Ins&) { return any.count(key) > 0; }, bad, why), why);
  for (auto& r : bad) r.stmts.clear();
  syn::Grower h;
  size_t added = 0;
  OK(syn::grow(h, syn::compile(demo(), o).wire, std::vector<mm::Version>(), o, added, why), why);
  bool refused = false;
  {
    mm::Classical classical;
    h.open_commit("merge", last + 86400);
    refused = !h.add_registers(bad, why) && contains(why, "no meaning's ledger");
  }
  OK(refused, why);
}

// ---------------------------------------------------------------- assembly (.syna)
// A program's assembly, assembled: the same bytes; and the assembly of those bytes is the same text.
void asm_round_trip(const std::string& w, const std::string& name) {
  std::string text, back, again, why;
  if (!syn::disassemble(w, text, why)) { OK(false, name + ": " + why); return; }
  if (!syn::assemble(text, back, why)) { OK(false, name + ": " + why); return; }
  OK(back == w, name + ": " + std::to_string(back.size()) + " bytes back for " + std::to_string(w.size()));
  OK(syn::disassemble(back, again, why) && again == text, name + ": the same text again");
}
TEST("synaptic assembly: every program's text gives back its bytes: the demo's in every codec and with branches, formats 1 to 3, undeflated, stress") {
  asm_round_trip(grown().wire, "the demo's program");
  for (auto& vr : syn::variants()) {
    syn::Grower g = syn::compile(demo(), codec_opt(vr.req));
    syn::add_preset_branches(g);
    asm_round_trip(g.wire, std::string(vr.name) + ", with the presets' branches");
  }
  syn::Opt f2c = codec_opt({0, syn::FR_INTERN, 0, 0});
  f2c.version = 2;
  asm_round_trip(syn::rechained(syn::compile(demo(), f2c).wire, syn::header(syn::COMPACT, syn::F_DEFLATE, 2)), "format 2");
  syn::Opt f1 = f2c;
  f1.version = 1;
  asm_round_trip(syn::rechained(syn::compile(demo(), f1).wire, syn::header(syn::COMPACT, syn::F_DEFLATE, 1)), "format 1");
  syn::Opt f3 = codec_opt({});
  f3.version = 3;
  const syn::Grower g3 = syn::compile(demo(), f3);
  asm_round_trip(syn::rechained(g3.wire, syn::header(syn::COMPACT, syn::F_DEFLATE, 3, (uint8_t)g3.wire[7])), "format 3");
  asm_round_trip(syn::undeflated(grown().wire), "undeflated");
  syn::Opt so;
  so.answers = false;
  asm_round_trip(syn::compile(syn::stress_versions(300, 3), so).wire, "stress (300 entities, 3 commits)");
}
TEST("synaptic assembly: the text states the program; an edit is written and checked as any program is, and refused at its line when the wire cannot hold it") {
  // Ops in full (materialize): an edited op is what the program holds.
  const std::string w = syn::compile(demo(), codec_opt({-1, -1, 0, -1})).wire;
  std::string text, why;
  OK(syn::disassemble(w, text, why), why);
  OK(starts(text, "; synaptic assembly"), text.substr(0, 80));
  const std::string rel = std::string("META \"release\" \"") + kReleaseVersion + "\"";
  for (const std::string& want : {"\n.program format=" + std::to_string(syn::kVersion) + " profile=synaptic-compact deflate=true single_witness=compact_single_witness frames=intern_templates derived=materialize tables=interned\n",
                                  std::string("\n.segment commit\n"), std::string("\n  DIFF_BASE "), std::string("\n  GROUP_INIT register "), std::string("\n  GROUP_INIT meaning "),
                                  std::string("\n    STMTS {"), "\n  " + rel + "\n", std::string("\n  LANE "), std::string("\n    BASIS ["), std::string("\n    WITNESS_APPEND body ")})
    OK(contains(text, want), want);
  const size_t lines = std::count(text.begin(), text.end(), '\n');
  auto with = [&](const std::string& from, const std::string& to) { std::string t = text; const size_t at = t.find(from); return at == std::string::npos ? std::string() : t.replace(at, from.size(), to); };
  // An edit: the program written holds it, reads and replays.
  std::string edited, back;
  edited = with(rel, "META \"release\" \"9.9.9\"");
  OK(syn::assemble(edited, back, why), why);
  OK(back != w && refusal(back).empty(), refusal(back));
  syn::Shape sh;
  OK(syn::shape_of(back, sh, why), why);
  EQS(syn::meta_of(sh.st, "release"), "9.9.9");
  // The same edit in a program that rebuilds its derived ops: its segment's digest of them no longer holds.
  std::string rtext;
  OK(syn::disassemble(grown().wire, rtext, why), why);
  const size_t at = rtext.find(rel);
  OK(at != std::string::npos);
  rtext.replace(at, rel.size(), "META \"release\" \"9.9.9\"");
  OK(!syn::assemble(rtext, back, why) && contains(why, "does not read"), why);
  // Refused at their line, with what is wrong.
  auto refused = [&](const std::string& t, const std::string& want) {
    std::string b, y;
    const bool ok = syn::assemble(t, b, y);
    OK(!ok && contains(y, want), want + ": " + (ok ? std::string("assembled") : y));
  };
  refused(with("  META \"release\"", "  METAX \"release\""), "unknown op \"METAX\"");
  refused(with(rel, "META \"release\""), "META: want a quoted string");
  refused(with(rel, "META \"release\" \"x\" 1"), "META: more than its schema");
  refused(with("GROUP_INIT register", "GROUP_INIT registry"), "GROUP_INIT: unknown kind \"registry\"");
  refused(with("DIFF_BASE \"\"", "DIFF_BASE \"\\q\""), "DIFF_BASE: want a quoted string");
  refused(with(".program ", ".segment commit\n.program "), "line 2: .segment before .program");
  refused(with(".segment commit\n", ""), "line 3: an op before the first .segment");
  refused(with(".segment commit\n", ".segments commit\n"), "unknown directive \".segments\"");
  refused(with("deflate=true", "deflate=maybe"), "deflate=maybe is not one of its values");
  refused(with(" tables=interned", ""), ".program without tables");
  refused(with(" profile=synaptic-compact", " color=blue profile=synaptic-compact"), "unknown .program key color");
  {  // a number past 64 bits
    const size_t a = text.find("\n  DIFF_BASE ") + 1, e = text.find('\n', a);
    syn::Ins x;
    std::string y;
    OK(syn::asmx::op_of(text.substr(a, e - a), x, y), y);
    std::string line = text.substr(a, e - a);
    const std::string t0 = " " + std::to_string(x.n[0]) + " ";
    OK(line.find(t0) != std::string::npos, line);
    line.replace(line.find(t0), t0.size(), " 99999999999999999999 ");
    refused(text.substr(0, a) + line + text.substr(e), "DIFF_BASE: want a whole number, not \"99999999999999999999\"");
  }
  refused("; nothing\n", "no .program line");
  // A number the wire holds in fewer bits than the text gives: refused at its line, not cut to fit.
  {
    std::string t = text, y;
    bool found = false;
    size_t a = 0, n = 0;
    for (size_t e; !found && (e = t.find('\n', a)) != std::string::npos; a = e + 1, n++) {
      const std::string line = t.substr(a, e - a);
      if (line.compare(0, 24, "    WITNESS_APPEND body ") != 0) continue;
      syn::Ins x;
      OK(syn::asmx::op_of(line, x, y), y);
      x.n[6] += (int64_t)1 << 33;  // its span's FNV-1a 32: four bytes on the wire
      std::string l2 = "    ";
      OK(syn::asmx::line_of(x, l2, y), y);
      t.replace(a, e - a, l2);
      refused(t, "line " + std::to_string(n + 1) + ": WITNESS_APPEND does not read back as written");
      found = true;
    }
    OK(found, "a witness to edit");
  }
  // Any op line taken out: assembled and read, or refused; never anything else.
  size_t taken = 0, assembled = 0, replayed = 0;
  std::string t, b, y;
  for (size_t a = 0, n = 0; n < lines && taken < 160; n++) {
    const size_t e = text.find('\n', a);
    if (e == std::string::npos) break;
    if (text.compare(a, 2, "  ") == 0 && n % 3 == 0) {
      t = text.substr(0, a) + text.substr(e + 1);
      if (syn::assemble(t, b, y)) { assembled++; replayed += refusal(b).empty(); }
      taken++;
    }
    a = e + 1;
  }
  OK(taken >= 100, std::to_string(taken) + " lines taken out");
  printf("  assembly: %zu lines; %zu op lines taken out, one at a time: %zu refused by the assembler, %zu assembled (%zu of them replay, %zu refused by the replay)\n", lines,
         taken, taken - assembled, assembled, replayed, assembled - replayed);
}
TEST("synaptic assembly: blades named by their item's basis, exact decimals, factors in any order; the multivector's geometry checked at its line") {
  const std::string w = grown().wire;
  std::string text, raw, back, why;
  OK(syn::disassemble(w, text, why), why);
  syn::DisasmOpt ro;
  ro.raw = true;
  OK(syn::disassemble(w, raw, why, ro), why);
  // A register's multivector by its basis's names (its statement table's entity ids), a meaning's blade by its entities.
  for (const std::string& want : {std::string("\n    BASIS [\"checkout-service\",\"ledger-database\",\"metrics-pipeline\",\"payment-gateway\",\"reporting-job\",\"retention-policy\"] 0 0 \"fc07e7b40c3c7fa0\"\n    BLADE_ADD 1\n    BLADE_ADD 2.4 e[checkout-service]\n"),
                                  std::string("\n    BLADE_ADD -1 e[checkout-service]^e[metrics-pipeline]\n"), std::string("\n    BLADE_ADD -1 e[ledger-database]^e[payment-gateway]\n"),
                                  std::string("[\"Checkout Service\",\"Payment Gateway\"] [] 2\n    BLADE_ADD 1 e[\"Checkout Service\"]^e[\"Payment Gateway\"]\n")})
    OK(contains(text, want), want);
  // The raw text is the assembly's before blades were named: every op flush at two spaces, blades as MASK M E. Both give
  // back the bytes.
  OK(contains(raw, "\n  BLADE_ADD 2 24 -1\n") && contains(raw, "\n  BLADE_ADD 10 -1 0\n") && !contains(raw, "\n    ") && !contains(raw, "e["), raw.substr(0, 200));
  OK(syn::assemble(raw, back, why) && back == w, why);
  OK(std::count(text.begin(), text.end(), '\n') == std::count(raw.begin(), raw.end(), '\n'), "one line per op in both");
  auto with = [&](const std::string& from, const std::string& to) { std::string t = text; const size_t at = t.find(from); OK(at != std::string::npos, from); return at == std::string::npos ? t : t.replace(at, from.size(), to); };
  auto line_at = [&](const std::string& from) { const size_t at = text.find(from); return std::to_string(std::count(text.begin(), text.begin() + (std::ptrdiff_t)at, '\n') + 1); };
  // The same term written another way: factors reversed (e_b^e_a = -e_a^e_b), raw, the scalar named: the same bytes.
  const std::string rel = "    BLADE_ADD -1 e[ledger-database]^e[payment-gateway]\n";
  for (const std::string& same : {std::string("    BLADE_ADD 1 e[payment-gateway]^e[ledger-database]\n"), std::string("    BLADE_ADD 20 -1 0\n"), std::string("    BLADE_ADD -1 e2^e4\n"),
                                  std::string("    BLADE_ADD -1.0 e[ledger-database]^e[payment-gateway]  ; a comment\n")})
    OK(syn::assemble(with(rel, same), back, why) && back == w, same + ": " + why);
  OK(syn::assemble(with("    BLADE_ADD 1\n    BLADE_ADD 2.4 e[checkout-service]\n", "    BLADE_ADD 1 1\n    BLADE_ADD 24e-1 e[checkout-service]\n"), back, why) && back == w, why);
  // Refused at its line, with what the geometry wants.
  auto refused = [&](const std::string& t, const std::string& want) {
    std::string b, y;
    const bool ok = syn::assemble(t, b, y);
    OK(!ok && contains(y, want), want + ": " + (ok ? std::string("assembled") : y));
  };
  const std::string L = "line " + line_at(rel) + ": BLADE_ADD: ";
  refused(with(rel, "    BLADE_ADD 1 e[ledger-database]^e[payment-gateway]\n"), L + "its statement table states -1 e[ledger-database]^e[payment-gateway] here");
  refused(with(rel, "    BLADE_ADD -1.5 e[ledger-database]^e[payment-gateway]\n"), L + "its statement table states -1 e[ledger-database]^e[payment-gateway] here");
  refused(with(rel, "    BLADE_ADD -1 e[ledger-database]^e[payment-gateway]^e0\n"), L + "a source's blades have grade 0 to 2 (1, e_i, e0^e_i, e_s^e_o); e0^e[ledger-database]^e[payment-gateway] has grade 3");
  refused(with(rel, "    BLADE_ADD -1 e[ledger-database]^e9\n"), L + "e9 is past the item's basis (e0 and 6 vectors)");
  refused(with(rel, "    BLADE_ADD -1 e[ledger-database]^e[archive-job]\n"), L + "no basis vector named \"archive-job\" in the item's BASIS");
  refused(with(rel, "    BLADE_ADD -1 e[ledger-database]^e[ledger-database]\n"), L + "e[ledger-database] twice in one blade (e^e = 0)");
  refused(with(rel, "    BLADE_ADD -1 e[ledger-database]^e[metrics-pipeline]\n"), L + "e[ledger-database]^e[metrics-pipeline] after e[checkout-service]^e[payment-gateway]: an item's blades ascend");
  refused(with(rel, "    BLADE_ADD 0 e[ledger-database]^e[payment-gateway]\n"), L + "a term's coefficient is not 0");
  refused(with(rel, ""), L + "its statement table states -1 e[ledger-database]^e[payment-gateway] before this term");
  refused(with(rel, rel + "    BLADE_ADD 1 e[metrics-pipeline]^e[payment-gateway]\n"), "its statement table states no e[metrics-pipeline]^e[payment-gateway] term");
  refused(with(rel, "    BLADE_ADD -1 e[ledger-database]^e[payment-gateway\n"), L + "a basis vector's name without its ]");
  refused(with(rel, "    BLADE_ADD -1x e[ledger-database]^e[payment-gateway]\n"), L + "want its coefficient as an exact decimal (or MASK M E), not \"-1x\"");
  refused(with(rel, "    BLADE_ADD -1 e64\n"), L + "a basis vector is e0 to e63 or e[name], not e64");
  refused(with("\"retention-policy\"] 0 0 \"fc07e7b40c3c7fa0\"", "\"retention-policy\"] 1 0 \"fc07e7b40c3c7fa0\""), "BASIS: its statement table names the basis [\"checkout-service\",\"ledger-database\",");
  const std::string mb = "    BLADE_ADD 1 e[\"Checkout Service\"]^e[\"Payment Gateway\"]\n";
  refused(with(mb, "    BLADE_ADD -1 e[\"Checkout Service\"]^e[\"Payment Gateway\"]\n"),
          "line " + line_at(mb) + ": BLADE_ADD: a meaning's blade is its 2 entities on wires 1 to 2, signed by its polarity: want BLADE_ADD 1 e[\"Checkout Service\"]^e[\"Payment Gateway\"]");
  refused(with(mb, mb + mb), "BLADE_ADD: a meaning has one blade");
  refused(with(mb, ""), "GROUP_INIT: a meaning has its blade (its entities, signed by its polarity): want BLADE_ADD 1 e[\"Checkout Service\"]^e[\"Payment Gateway\"]");
  // Outside an item with a basis, a blade's vectors are numbered; a name is refused.
  syn::Ins x;
  OK(syn::asmx::op_of("BLADE_ADD -1 e1^e3", x, why) && x.n == std::vector<int64_t>({10, -1, 0}), why);
  OK(syn::asmx::op_of("BLADE_ADD 2.4 e3^e1  ; reversed", x, why) && x.n == std::vector<int64_t>({10, -24, -1}), why);
  OK(syn::asmx::op_of("BLADE_ADD 1", x, why) && x.n == std::vector<int64_t>({0, 1, 0}), why);
  OK(!syn::asmx::op_of("BLADE_ADD 1 e[a]", x, why) && contains(why, "names a basis vector outside a source's or a meaning's item"), why);
  // Names: a plain word bare, else quoted; a name the basis holds twice by its number. A decimal only when it reads back exactly.
  syn::asmx::BladeNames nm;
  nm.reset(1);
  nm.set({"a-1", "two words", "dup", "dup", ""});
  EQS(syn::asmx::blade_text(0x3f, nm), "e0^e[a-1]^e[\"two words\"]^e3^e4^e5");
  std::string c;
  OK(syn::asmx::coef_text(24, -1, c) && c == "2.4", c);
  OK(syn::asmx::coef_text(-5, -30, c) && c == "-5e-30", c);
  OK(syn::asmx::coef_text(1, 25, c) && c == "1e25", c);
  OK(!syn::asmx::coef_text(240, -2, c), "trailing zeros: raw");
  OK(!syn::asmx::coef_text(0, 3, c), "a zero with an exponent: raw");
  std::string o;
  OK(!syn::asmx::blade_line(syn::mk(syn::BLADE_ADD, {}, {2, 240, -2}), nm, o) && o.empty(), o);
}
TEST("synaptic assembly: each item's circuit as comments (disasm with circuits), and asm with check: the program run and its circuits checked, not only its bytes") {
  const std::string w = syn::compile(demo(), codec_opt({-1, -1, 0, -1})).wire;  // ops in full: its kernels in the text
  std::string text, back, why;
  syn::DisasmOpt co;
  co.circuits = true;
  OK(syn::disassemble(w, text, why, co), why);
  for (const std::string& want : {std::string("\n    ; circuit: source, 7 wires, 26 gates, 1 fused pass; h on every wire before and after its phases\n"),
                                  std::string("\n    BLADE_ADD 1  ; gphase(pi)\n    BLADE_ADD 2.4 e[checkout-service]  ; mcp(pi*2.4) on 1\n"),
                                  std::string("\n    BLADE_ADD -1 e[checkout-service]^e[metrics-pipeline]  ; mcp(-pi) on 1,3\n"),
                                  std::string("; its angle pi times its corroboration\n"), std::string("\n    BLADE_ADD 1 e[\"Checkout Service\"]  ; mcp(pi*0.8) on 1\n"),
                                  std::string("\n    ; circuit: threshold, 1 wire, 1 gate, 1 fused pass: ry(2*asin(sqrt(1/2))) on 0\n"),
                                  std::string("\n    ;   chunk 0: ry(2*asin(sqrt(4/5))) on 0, "), std::string("\n    ; circuit: kernel, "), std::string("x on the inputs its polarity complements\n")})
    OK(contains(text, want), want);
  OK(contains(text, "\n    RM_TERM ") && contains(text, "  ; mcp(pi) on "), "a monomial's gate on its line");
  OK(syn::assemble(text, back, why) && back == w, why);  // comments are not ops
  // asm with check: the program as it runs (its VM's checks, the modes' agreement) and every circuit against its analytic state.
  std::string plain;
  OK(syn::disassemble(w, plain, why), why);
  const J a = parse(reason_impl("synprog.asm", "{\"check\":true}\t" + plain));
  EQ(arr({at(a, "check.ok"), at(a, "check.run"), at(a, "check.problems"), at(a, "check.circuits.pass")}), "[true, true, [], true]");
  OK(D(a, "check.circuits.checks.source.runs") == 16 && D(a, "check.circuits.checks.kernel.mismatches") == 0, js(at(a, "check.circuits.checks")));
  EQS(S(a, "program"), S(parse(reason_impl("synprog.asm", plain)), "program"));
  // An edit the assembler holds but the program does not: a register's n_eff that its multivector does not give (ops in full,
  // so no derived digest refuses it first).
  OK(syn::disassemble(syn::compile(demo(), codec_opt({-1, -1, 0, -1})).wire, plain, why), why);
  const std::string reg = "\"11\" \"3\" 7 4 0 0 258 3\n";
  std::string t = plain;
  const size_t at0 = t.find(reg);
  OK(at0 != std::string::npos, reg);
  t.replace(at0, reg.size(), "\"11\" \"3\" 7 5 0 0 258 3\n");
  const J b = parse(reason_impl("synprog.asm", "{\"check\":true}\t" + t));
  EQ(arr({at(b, "check.ok"), at(b, "check.run")}), "[false, false]");
  OK(contains(js(at(b, "check.problems")), "its parameters are not the ones its multivector gives"), js(b).substr(0, 400));
  // The ops' options: disasm's raw and circuits, through the engine.
  const J d = parse(reason_impl("synprog.disasm", "{\"circuits\":true}\t" + std::string(syn::envelope(w, "{}", syn::COMPACT))));
  OK(contains(S(d, "assembly"), "; circuit: source, 7 wires"), js(d).substr(0, 200));
  const J r = parse(reason_impl("synprog.disasm", "{\"raw\":true}\t" + std::string(syn::envelope(w, "{}", syn::COMPACT))));
  OK(contains(S(r, "assembly"), "\n  BLADE_ADD 2 24 -1\n"), js(r).substr(0, 200));
}
TEST("synaptic assembly: synprog.disasm and synprog.asm: the program's text and back, as the page and meaning.js call them") {
  const std::string env = reason_impl("synprog.compile", R"({"source":"demo","branches":false})");
  const J e = parse(env);
  const J d = parse(reason_impl("synprog.disasm", env));
  OK(at(d, "error").t != 's', js(d).substr(0, 300));
  OK(D(d, "lines") > 1000 && D(d, "bytes") > 10000, js(at(d, "lines")));
  const J a = parse(reason_impl("synprog.asm", S(d, "assembly")));
  EQS(S(a, "format"), "meaning-synprog");
  EQS(S(a, "program"), S(e, "program"));
  const J bad = parse(reason_impl("synprog.asm", ".program format=4\n"));
  OK(contains(S(bad, "error"), "line 1: .program without profile"), js(bad));
  const J notprog = parse(reason_impl("synprog.disasm", "not a program"));
  OK(at(notprog, "error").t == 's', js(notprog));
}

// ---------------------------------------------------------------- format 5: statement tables apart
// Every register's ops as a whole-program read gives them, with the tables taken out (what a stripped read gives).
std::vector<std::vector<syn::Ins>> untabled(const syn::Container& c) {
  std::vector<std::vector<syn::Ins>> out;
  for (auto& s : c.segs) {
    out.emplace_back();
    for (auto& x : syn::stored_ops(s)) if (x.op != syn::STMTS) out.back().push_back(x);
  }
  return out;
}
TEST("synaptic formats 5 and 6: each segment's statement tables in a frame of their own; the program stripped of them runs, reasons, answers and cites alike, and refuses to grow") {
  const std::string& w = grown().wire;
  std::string why, cw;
  syn::Split sp;
  OK(syn::split_of(w, sp, why), why);
  EQN(sp.version, syn::kVersion);
  OK(sp.named > 0 && sp.frames == sp.named, "every segment that names tables has its frame here: " + std::to_string(sp.frames) + " of " + std::to_string(sp.named));
  OK(syn::circuits_of(w, cw, why), why);
  EQN(cw.size(), w.size() - sp.tbytes, "stripped: the program less its tables frames");
  OK(cw.compare(0, 12, w, 0, 12) == 0, "the same header");
  EQS(refusal(cw), "", "the stripped program reads");
  EQN(syn::program_digest(cw), syn::program_digest(w), "the same chain digest: the circuits name their tables by SHA-256");
  syn::Container whole, strip, passed;
  OK(syn::unframe(w, whole, why), why);
  OK(syn::unframe(cw, strip, why), why);
  OK(syn::unframe(w, passed, why, true, true, nullptr, false, false), why);
  EQN(whole.apart, 0); EQN(strip.apart, sp.named); EQN(passed.apart, sp.named);
  EQN(whole.tables_frames, sp.frames); EQN(whole.tables_bytes, sp.tbytes);
  OK(untabled(whole) == untabled(strip) && untabled(strip) == untabled(passed), "the same ops but the tables, whether stripped or passed over");
  size_t tabs = 0;
  for (auto& s : strip.segs) for (auto& x : syn::stored_ops(s)) tabs += x.op == syn::STMTS;
  EQN(tabs, 0, "no table read from the stripped program");
  // Its sources: registers with their tables from the whole program, without them stripped (or passed over).
  syn::State a, b, c;
  OK(syn::load_sources(w, a, why), why);
  OK(syn::load_sources(cw, b, why), why);
  OK(syn::load_sources(w, c, why, false), why);
  EQN(a.size(), demo().size()); EQN(b.size(), a.size()); EQN(c.size(), a.size());
  size_t ta = 0, tb = 0, tc = 0;
  for (auto& kv : a) for (auto& x : kv.second.ops) ta += x.op == syn::STMTS;
  for (auto& kv : b) for (auto& x : kv.second.ops) tb += x.op == syn::STMTS;
  for (auto& kv : c) for (auto& x : kv.second.ops) tc += x.op == syn::STMTS;
  EQN(ta, a.size(), "one table per register"); EQN(tb, 0); EQN(tc, 0);
  // Format 4 holds format 5's ops and tables, in its sources parts.
  syn::Opt o4, o5;
  o4.version = 4;
  o5.version = 5;
  const std::string w4 = syn::compile(demo(), o4).wire, w5 = syn::compile(demo(), o5).wire;
  syn::Container c4, c5;
  OK(syn::unframe(w4, c4, why) && syn::unframe(w5, c5, why), why);
  EQN(c4.version, 4);
  EQN(c5.version, 5);
  OK(c4.segs.size() == c5.segs.size() && c5.segs.size() == whole.segs.size(), "as many segments");
  bool same = c4.segs.size() == c5.segs.size();
  for (size_t k = 0; same && k < c4.segs.size(); k++) same = c4.segs[k].ops == c5.segs[k].ops;
  OK(same, "format 4 and 5 read to the same ops, tables included");
  syn::State a4, a5;
  OK(syn::load_sources(w4, a4, why) && syn::load_sources(w5, a5, why), why);
  bool same_src = a4.size() == a5.size() && a5.size() == a.size();
  for (auto i = a4.begin(), j = a5.begin(); same_src && i != a4.end(); ++i, ++j) same_src = i->first == j->first && i->second.ops == j->second.ops;
  OK(same_src, "and the same sources, tables included");
  printf("  demo: format %d %zu B (circuits %zu, tables %zu in %zu frames); format 5 %zu B; format 4 %zu B\n", sp.version, w.size(), cw.size(), sp.tbytes, sp.frames, w5.size(), w4.size());
  // Run alike: every commit's passes and the head's, in each mode, stripped or whole, in every codec.
  for (auto& v : syn::variants()) {
    const std::string vw = syn::compile(demo(), codec_opt(v.req)).wire;
    std::string vc;
    OK(syn::circuits_of(vw, vc, why), std::string(v.name) + ": " + why);
    const J r1 = parse(syn::run_json("all", vw, syn::Caps())), r2 = parse(syn::run_json("all", vc, syn::Caps()));
    OK(r1.at("error").t != 's' && r2.at("error").t != 's', std::string(v.name) + ": " + js(r2).substr(0, 300));
    EQ(at(r2, "match"), "true", std::string(v.name) + ": " + js(at(r2, "modes.2")).substr(0, 300));
    for (size_t m = 0; m < 3; m++) {
      EQS(S(r2, "modes." + std::to_string(m) + ".evolution_digest"), S(r1, "modes." + std::to_string(m) + ".evolution_digest"), std::string(v.name) + ": the same evolution");
      EQS(S(r2, "modes." + std::to_string(m) + ".mask_digest"), S(r1, "modes." + std::to_string(m) + ".mask_digest"), std::string(v.name) + ": the same head");
    }
  }
  // Loaded stripped: the reasoner's passes, findings and citations are the whole program's.
  const std::string env = syn::envelope(w, "{}", syn::COMPACT);
  const J lw = parse(reason_impl("synprog.load", env));
  const J rw = parse(reason_impl("synprog.reason", "parity")), qw = parse(reason_impl("synprog.query", R"({"family":"conflicts","mode":"parity","limit":5})"));
  const J st = parse(reason_impl("synprog.strip", env));
  OK(st.at("error").t != 's', js(st).substr(0, 300));
  EQN(D(st, "bytes"), cw.size()); EQN(D(st, "whole_bytes"), w.size()); EQN(D(st, "stripped_bytes"), sp.tbytes);
  EQ(at(st, "telemetry.tables.here"), "false"); EQN(D(st, "telemetry.tables.bytes"), 0); EQN(D(st, "telemetry.circuits_bytes"), cw.size());
  EQ(at(lw, "telemetry.tables.here"), "true"); EQN(D(lw, "telemetry.tables.bytes"), sp.tbytes); EQN(D(lw, "telemetry.circuits_bytes"), cw.size());
  const J rs = parse(reason_impl("synprog.reason", "parity")), qs = parse(reason_impl("synprog.query", R"({"family":"conflicts","mode":"parity","limit":5})"));
  EQ(at(rs, "ok"), "true", js(rs).substr(0, 300));
  EQS(S(rs, "mask_digest"), S(rw, "mask_digest")); EQJ(at(rs, "families"), at(rw, "families")); EQJ(at(rs, "answers"), at(rw, "answers"));
  OK(D(qs, "count") > 0, js(qs).substr(0, 300));
  EQJ(at(qs, "findings"), at(qw, "findings"), "the same findings, with the same citations");
  // What needs the tables says so: growing, a what-if fork, disassembly, writing it again.
  syn::Grower g;
  size_t added = 0;
  OK(!syn::grow(g, cw, std::vector<mm::Version>(), syn::Opt(), added, why) && contains(why, "without its statement tables"), why);
  OK(contains(S(parse(reason_impl("synprog.fork", R"({"preset":"cache-ttl-30m","mode":"parity"})")), "error"), "without its statement tables"), "a fork grows the program");
  std::string text, back;
  OK(!syn::disassemble(cw, text, why) && contains(why, "without its statement tables"), why);
  OK(!syn::reencode(cw, back, why) && contains(why, "without its statement tables"), why);
  OK(!syn::circuits_of(w4, back, why) && contains(why, "only format 5 and later set them apart"), why);
  // A tables frame checked by the SHA-256 its segment carries; every segment's here or none.
  std::vector<std::pair<size_t, size_t>> fr;  // each segment's frame end and tables frame end
  for (size_t at = 12; at < w.size();) { size_t se = 0, te = 0; OK(syn::frame_ends(w, at, sp.version, se, te, why), why); fr.push_back({se, te}); at = te; }
  size_t k = 0;
  while (k < fr.size() && fr[k].second == fr[k].first) k++;
  OK(k + 1 < fr.size(), "a middle segment with tables");
  std::string d = w;
  d[(fr[k].first + fr[k].second) / 2] ^= 0x20;
  OK(contains(refusal(d), "its tables frame is not the one its segment names by SHA-256"), refusal(d));
  OK(syn::unframe(d, passed, why, true, true, nullptr, false, false), "passed over, a damaged tables frame is not read: " + why);
  const std::string gap = w.substr(0, fr[k].first) + w.substr(fr[k].second);
  OK(contains(refusal(gap), "an earlier segment's are") || contains(refusal(gap), "here and an earlier segment's are not"), refusal(gap));
  const std::string cut = w.substr(0, fr.back().first);
  OK(fr.back().second == fr.back().first || contains(refusal(cut), "truncated synaptic program"), refusal(cut));
  // The assembler keeps one table per register, as its last op.
  std::string t5;
  OK(syn::disassemble(syn::compile(demo(), codec_opt({-1, -1, 0, -1})).wire, t5, why), why);
  const size_t s0 = t5.find("\n    STMTS ");
  OK(s0 != std::string::npos);
  const size_t s1 = t5.find('\n', s0 + 1);
  std::string none = t5;
  none.erase(s0, s1 - s0);
  OK(!syn::assemble(none, back, why) && contains(why, "a register without its statement table"), why);
  std::string twice = t5;
  twice.insert(s1, t5.substr(s0, s1 - s0));
  OK(!syn::assemble(twice, back, why) && contains(why, "a register with 2 statement tables"), why);
}

// A table with its hashes cut to 48 bits (the claim's wording token, the skeleton's and the about-words'): what format 6
// keeps of them. A statement's id (the analyzer's) is kept whole.
// Its runs of 16 hex digits cut to 12 (a hash as the knowledge compares it).
std::string hex48(const std::string& s) {
  std::string o;
  auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
  for (size_t i = 0; i < s.size();) {
    size_t j = i;
    while (j < s.size() && hex(s[j])) j++;
    if (j == i) { o += s[i++]; continue; }
    const bool alone = (i == 0 || !isalnum((unsigned char)s[i - 1])) && (j == s.size() || !isalnum((unsigned char)s[j]));
    o += s.substr(i, alone && j - i == 16 ? 12 : j - i);
    i = j;
  }
  return o;
}
std::string cut48(const std::string& table) {
  Parser p(table);
  J r = p.all();
  auto cut = [](J& s, size_t n) { if (s.t == 's' && s.s.size() > n) s.s = s.s.substr(0, n); };
  for (auto& sec : r.o) {
    if (sec.first != "claims" && sec.first != "decisions" && sec.first != "caveats" && sec.first != "removed") continue;
    for (auto& c : sec.second.a)
      for (auto& kv : c.o) {
        if (kv.first == "claim" && !kv.second.s.empty() && kv.second.s[0] == '#') cut(kv.second, 13);
        if (kv.first != "features") continue;
        for (auto& f : kv.second.o) {
          if (f.first == "sk") cut(f.second, 12);
          if (f.first == "about") for (auto& w : f.second.a) { cut(w, 12); for (auto& y : w.a) cut(y, 12); }
        }
      }
  }
  return jstr(r);
}
TEST("synaptic format 6: each tables frame as typed columns: its tables read back byte for byte, as format 5 holds them; each statement's id, span and confidence its witness's; a damaged column refused with its reason; format 5 still grown as format 5") {
  std::string why;
  syn::Opt o5, o6;
  o5.version = 5;
  o6.version = 6;
  const std::string w6 = syn::compile(demo(), o6).wire;
  const std::string w5 = syn::compile(demo(), o5).wire;
  syn::Container c5, c6;
  OK(syn::unframe(w5, c5, why) && syn::unframe(w6, c6, why), why);
  EQN(c6.version, 6);
  OK(c5.segs.size() == c6.segs.size(), "as many segments");
  size_t tables = 0;
  bool same = c5.segs.size() == c6.segs.size();
  for (size_t k = 0; same && k < c5.segs.size(); k++) {
    const std::vector<syn::Ins>& a = c5.segs[k].ops;
    const std::vector<syn::Ins>& b = c6.segs[k].ops;
    same = a.size() == b.size();
    for (size_t i = 0; same && i < a.size(); i++) {
      if (a[i].op == syn::STMTS && b[i].op == syn::STMTS) { tables++; same = cut48(a[i].b) == cut48(b[i].b); }
      else if (a[i].op == syn::ANSWER && b[i].op == syn::ANSWER) same = std::equal(a[i].s.begin(), a[i].s.begin() + 3, b[i].s.begin());  // a digest of what it answered, its tokens among it
      else {
        syn::Ins x = a[i], y = b[i];
        for (syn::Ins* z : {&x, &y}) { for (auto& t : z->s) t = hex48(t); z->b = hex48(z->b); }
        same = x == y;
      }
      if (!same) printf("# format 5 and 6 differ at segment %zu op %zu (%s): %s | %s\n", k, i, syn::def_of(a[i].op) ? syn::def_of(a[i].op)->name : "?", syn::join_with(a[i].s, " ").substr(0, 200).c_str(), syn::join_with(b[i].s, " ").substr(0, 200).c_str());
    }
  }
  OK(same, "the same ops (the answers asked alike), every hash as format 5 holds it cut to 48 bits");
  EQN(tables, demo().size(), "one table per register");
  // Format 6 writes each wording token, skeleton and about-word 48 bits wide (12 hex digits), format 5 64 (16).
  auto widths = [](const syn::Container& c) {
    std::set<size_t> tok, hx;
    for (auto& sg : c.segs)
      for (auto& x : sg.ops) {
        if (x.op != syn::STMTS) continue;
        const J r = parse(x.b);
        for (const char* sec : {"claims", "decisions", "caveats", "removed"})
          for (auto& st : r.at(sec).a) {
            tok.insert(st.at("claim").s.size());
            hx.insert(st.at("features").at("sk").s.size());
            for (auto& w : st.at("features").at("about").a) {
              if (w.t == 's') hx.insert(w.s.size());
              for (auto& y : w.a) hx.insert(y.s.size());
            }
          }
      }
    return std::make_pair(tok, hx);
  };
  OK(widths(c6) == std::make_pair(std::set<size_t>{13}, std::set<size_t>{12}), "format 6: tokens '#' and 12 hex digits, hashes 12");
  OK(widths(c5) == std::make_pair(std::set<size_t>{17}, std::set<size_t>{16}), "format 5: tokens '#' and 16 hex digits, hashes 16");
  syn::Split s5, s6;
  OK(syn::split_of(w5, s5, why) && syn::split_of(w6, s6, why), why);
  OK(s6.tbytes < s5.tbytes, "format 6's tables frames are smaller: " + std::to_string(s6.tbytes) + " vs " + std::to_string(s5.tbytes));
  // Every statement and relation is a witness of its segment: its id, span and confidence are its witness's.
  OK(c6.tstats.entries >= 64, std::to_string(c6.tstats.entries) + " entries");
  EQN(c6.tstats.witnessed, c6.tstats.entries, "every entry a witness");
  EQN(c6.tstats.misses, 0, "every id, span, confidence and source_ref as its witness and table give it");
  OK(c6.tstats.hits >= 6 * c6.tstats.entries, std::to_string(c6.tstats.hits) + " members from the witnesses");
  printf("  demo: tables frames %zu B (format 5: %zu B); %zu entries, all witnessed, %zu members from their witnesses\n", s6.tbytes, s5.tbytes, c6.tstats.entries, c6.tstats.hits);
  const J lw = parse(reason_impl("synprog.load", syn::envelope(w6, "{}", syn::COMPACT)));
  EQN(D(lw, "telemetry.tables.entries"), c6.tstats.entries);
  EQN(D(lw, "telemetry.tables.witnessed"), c6.tstats.witnessed);
  EQN(D(lw, "telemetry.tables.from_witnesses"), c6.tstats.hits);
  EQN(D(lw, "telemetry.tables.written"), 0);
  // Read again frame by frame: the same tables. A frame needs the columns its program met before it, its segment's
  // witnesses, and every byte of its columns read.
  std::vector<size_t> with;
  for (size_t k = 0; k < c6.segs.size(); k++) if (c6.segs[k].tables) with.push_back(k);
  OK(with.size() >= 2, "two segments with tables");
  syn::TabCols tc, before;
  bool again = true;
  for (size_t j = 0; again && j < with.size(); j++) {
    const syn::Seg& s = c6.segs[with[j]];
    if (j == 1) before = tc;
    std::vector<syn::Ins> tabs;
    again = syn::t6::read(s.tbody, s.tables, s.ops, tc, c6.tpool, tabs, why);
    std::vector<std::string> want;
    for (auto& x : s.ops) if (x.op == syn::STMTS) want.push_back(x.b);
    again = again && tabs.size() == want.size();
    for (size_t i = 0; again && i < want.size(); i++) again = tabs[i].b == want[i];
  }
  OK(again, "frame by frame, the same tables: " + why);
  const syn::Seg& s = c6.segs[with[1]];
  auto refused = [&](const std::string& body, size_t ntab, const std::vector<syn::Ins>& ops, syn::TabCols t) {
    std::vector<syn::Ins> tabs;
    std::string w;
    return syn::t6::read(body, ntab, ops, t, c6.tpool, tabs, w) ? std::string() : w;
  };
  EQS(refused(s.tbody, s.tables, s.ops, before), "", "with the columns before it");
  const std::string alone = refused(s.tbody, s.tables, s.ops, syn::TabCols());
  OK(contains(alone, "it has not met"), "without them: " + alone);
  OK(contains(refused(s.tbody, s.tables + 1, s.ops, before), "its tables run out"), refused(s.tbody, s.tables + 1, s.ops, before));
  OK(contains(refused(s.tbody + "x", s.tables, s.ops, before), "its header says"), refused(s.tbody + "x", s.tables, s.ops, before));
  OK(contains(refused(s.tbody.substr(0, s.tbody.size() - 1), s.tables, s.ops, before), "its header says"), "cut");
  std::vector<syn::Ins> bare;
  for (auto& x : s.ops) if (x.op != syn::WITNESS_APPEND) bare.push_back(x);
  OK(contains(refused(s.tbody, s.tables, bare, before), "no witnesses in its segment"), refused(s.tbody, s.tables, bare, before));
  // A column with a byte too many: its last column one byte longer, and the header saying so.
  {
    rec::In hd(s.tbody);
    const uint64_t n = hd.u();
    std::vector<std::pair<uint64_t, uint64_t>> cols;
    for (uint64_t i = 0; i < n; i++) { const uint64_t id = hd.u(), len = hd.u(); cols.push_back({id, len}); }
    rec::Out o;
    o.u(n);
    for (size_t i = 0; i < cols.size(); i++) { o.u(cols[i].first); o.u(cols[i].second + (i + 1 == cols.size())); }
    const std::string longer = o.b + s.tbody.substr(hd.i) + std::string(1, '\0');
    OK(contains(refused(longer, s.tables, s.ops, before), "unread"), refused(longer, s.tables, s.ops, before));
  }
  // A format 5 program still reads, and grows in format 5: each commit appended is the bytes of format 5's whole program.
  size_t cut = demo().size() / 2;  // a commit's first version
  while (cut < demo().size() && demo()[cut].commit == demo()[cut - 1].commit) cut++;
  const syn::Grower head5 = syn::compile(std::vector<mm::Version>(demo().begin(), demo().begin() + (long)cut), o5);
  syn::Grower g5;
  size_t added = 0;
  OK(syn::grow(g5, head5.wire, std::vector<mm::Version>(demo().begin() + (long)cut, demo().end()), o5, added, why), why);
  OK(g5.wire == w5, "format 5 grown by the rest of the demo is format 5's whole program: " + std::to_string(g5.wire.size()) + " vs " + std::to_string(w5.size()));
  const syn::Grower head6 = syn::compile(std::vector<mm::Version>(demo().begin(), demo().begin() + (long)cut), o6);
  syn::Grower g6;
  OK(syn::grow(g6, head6.wire, std::vector<mm::Version>(demo().begin() + (long)cut, demo().end()), o6, added, why), why);
  OK(g6.wire == w6, "and format 6's: " + std::to_string(g6.wire.size()) + " vs " + std::to_string(w6.size()));
  // Assembled back: the same bytes.
  std::string text, back;
  OK(syn::disassemble(w6, text, why) && syn::assemble(text, back, why), why);
  OK(back == w6, "its assembly gives back its bytes");
}
// A table without its terms: what format 6 holds of it.
std::string termless(const std::string& table) {
  Parser p(table);
  J r = p.all();
  for (auto& sec : r.o)
    for (auto& c : sec.second.a)
      if (c.t == 'o') c.o.erase(std::remove_if(c.o.begin(), c.o.end(), [](const std::pair<std::string, J>& kv) { return kv.first == "term"; }), c.o.end());
  return jstr(r);
}
TEST("synaptic format 7: a statement whose text is its term's canonical sentence keeps its term, and the tables frame leaves out the wording token and features the sentence gives back; read back byte for byte; a term that does not give its text back is not folded; format 6 still grown as format 6") {
  std::string why;
  syn::Opt o6;
  o6.version = 6;
  const std::string& w7 = grown().wire;
  const std::string w6 = syn::compile(demo(), o6).wire;
  syn::Container c6, c7;
  OK(syn::unframe(w6, c6, why) && syn::unframe(w7, c7, why), why);
  EQN(c7.version, 7);
  // The same program but for its tables' terms.
  bool same = c6.segs.size() == c7.segs.size();
  std::vector<std::string> terms;
  size_t entries = 0;
  for (size_t k = 0; same && k < c6.segs.size(); k++) {
    const std::vector<syn::Ins>& a = c6.segs[k].ops;
    const std::vector<syn::Ins>& b = c7.segs[k].ops;
    same = a.size() == b.size();
    for (size_t i = 0; same && i < a.size(); i++) {
      if (a[i].op != syn::STMTS || b[i].op != syn::STMTS) { same = a[i] == b[i]; continue; }
      same = termless(b[i].b) == a[i].b;
      const J r = parse(b[i].b);
      for (const char* sec : {"claims", "decisions", "caveats", "removed"})
        for (auto& st : r.at(sec).a) { entries++; if (st.at("term").t == 's') terms.push_back(st.at("term").s); }
    }
  }
  OK(same, "format 7's ops are format 6's, each table with its terms");
  std::sort(terms.begin(), terms.end());
  printf("  demo: %zu of %zu statements keep their term: %s\n", terms.size(), entries, syn::join_with(terms, ", ").c_str());
  EQN(terms.size(), 31, "the demo's statements whose text is their term's sentence");
  EQN(std::count(terms.begin(), terms.end(), "rel"), 21, "relations");
  for (const char* t : {"floor|0|eval score", "max|0|", "min|0|availability", "value|0|vRAM headroom"})
    OK(std::find(terms.begin(), terms.end(), t) != terms.end(), std::string("a term ") + t);
  syn::Split s6, s7;
  OK(syn::split_of(w6, s6, why) && syn::split_of(w7, s7, why), why);
  OK(s7.tbytes < s6.tbytes, "format 7's tables frames are smaller: " + std::to_string(s7.tbytes) + " vs " + std::to_string(s6.tbytes));
  printf("  demo: tables frames %zu B (format 6: %zu B, %.1f%% less); program %zu B (format 6: %zu B)\n", s7.tbytes, s6.tbytes, 100.0 * (double)(s6.tbytes - s7.tbytes) / (double)s6.tbytes, w7.size(), w6.size());
  // Frame by frame: unfolded, the tables; as the frame holds them, each term's entry without its token and features.
  syn::TabCols tc, raw;
  bool again = true;
  size_t folded = 0;
  for (size_t k = 0; again && k < c7.segs.size(); k++) {
    const syn::Seg& s = c7.segs[k];
    if (!s.tables) continue;
    std::vector<syn::Ins> tabs, held;
    again = syn::t6::read(s.tbody, s.tables, s.ops, tc, c7.tpool, tabs, why, nullptr, true) && syn::t6::read(s.tbody, s.tables, s.ops, raw, c7.tpool, held, why);
    std::vector<std::string> want;
    for (auto& x : s.ops) if (x.op == syn::STMTS) want.push_back(x.b);
    again = again && tabs.size() == want.size() && held.size() == want.size();
    for (size_t i = 0; again && i < want.size(); i++) {
      again = tabs[i].b == want[i] && syn::t7::fold(want[i]) == held[i].b && syn::t7::unfold(held[i].b) == want[i];
      const J h = parse(held[i].b);
      for (const char* sec : {"claims", "decisions", "caveats", "removed"})
        for (auto& st : h.at(sec).a)
          if (st.at("term").t == 's') { folded++; again = again && st.at("claim").s.empty() && st.at("features").t == 'n'; }
    }
  }
  OK(again, "frame by frame, the same tables: " + why);
  EQN(folded, terms.size(), "every term's entry folded");
  // A term whose sentence is not the text keeps the entry whole; a table without terms is itself.
  std::string table;
  for (auto& sg : c7.segs) for (auto& x : sg.ops) if (x.op == syn::STMTS && table.empty() && contains(x.b, "\"term\":\"value|")) table = x.b;
  OK(!table.empty(), "a table with a value's term");
  const size_t at = table.find("\"term\":\"value|");
  std::string wrong = table;
  wrong.insert(wrong.find('"', at + 8), "x");  // its metric one letter longer
  const std::string fw = syn::t7::fold(wrong);
  OK(syn::t7::unfold(fw) == wrong, "folded, it unfolds back");
  size_t kept = 0;
  const J fj = parse(fw);  // named: a loop over a member of a temporary would read it after it is gone
  for (auto& st : fj.at("claims").a) if (st.at("term").t == 's' && !st.at("claim").s.empty()) kept++;
  EQN(kept, 1, "the entry with the wrong term keeps its token and features");
  EQS(syn::t7::fold(termless(table)), termless(table), "a table without terms is not folded");
  EQS(syn::t7::unfold(termless(table)), termless(table), "nor unfolded");
  // Format 7 grows as it compiles; format 6 still grows as format 6.
  size_t cut = demo().size() / 2, added = 0;
  while (cut < demo().size() && demo()[cut].commit == demo()[cut - 1].commit) cut++;
  const syn::Grower head7 = syn::compile(std::vector<mm::Version>(demo().begin(), demo().begin() + (long)cut), syn::Opt());
  syn::Grower g7;
  OK(syn::grow(g7, head7.wire, std::vector<mm::Version>(demo().begin() + (long)cut, demo().end()), syn::Opt(), added, why), why);
  OK(g7.wire == w7, "format 7 grown is format 7 compiled whole: " + std::to_string(g7.wire.size()) + " vs " + std::to_string(w7.size()));
  std::string text, back;
  OK(syn::disassemble(w7, text, why) && syn::assemble(text, back, why), why);
  OK(back == w7, "its assembly gives back its bytes");
}
TEST("synprog syn: the knowledge a program states as .syn: each statement that keeps its term its typed line, read back as the statement it states; each other statement a comment with its wording token; each source's last version, every version, or one source's") {
  const std::string env = syn::envelope(grown().wire, "{}", syn::COMPACT);
  const J d = parse(reason_impl("synprog.syn", "{}\t" + env));
  std::set<std::string> refs;
  for (auto& v : demo()) refs.insert(v.ref);
  EQN(D(d, "summary.sources"), refs.size(), "each source's last version");
  printf("  demo: %s\n", jstr(d.at("summary")).c_str());
  EQN(D(d, "summary.verified"), D(d, "summary.typed") + D(d, "summary.text"), "every typed and text line read back");
  EQ(arr({at(d, "summary.statements"), at(d, "summary.typed"), at(d, "summary.text"), at(d, "summary.without_words")}), "[58, 24, 1, 33]", "the demo's counts");
  const J* arch = nullptr;
  for (auto& s : d.at("sources").a) if (s.at("ref").s == "demo/arch") arch = &s;
  OK(arch != nullptr, "demo/arch");
  if (arch)
    EQS(arch->at("syn").s,
        "# demo/arch at c5 as .syn (synprog syn): 4 typed line(s), 0 text line(s), 0 question(s), 2 statement(s) without words\n"
        "program arch\n"
        "date 2025-04-01\n"
        "entity checkout_service : service \"Checkout Service\"\n"
        "entity ledger_db : datastore \"Ledger DB\"\n"
        "entity metrics_pipeline : job \"Metrics Pipeline\"\n"
        "entity payment_gateway : service \"Payment Gateway\"\n"
        "entity retention_policy : policy \"Retention Policy\"\n"
        "\n"
        "claim depends_on(checkout_service, payment_gateway) conf 0.8  # line 2\n"
        "# line 2: #7d42b0c3cd23, a claim, conf 0.55, about Payment Gateway, Ledger DB\n"
        "claim depends_on(ledger_db, checkout_service) conf 0.8  # line 2\n"
        "# line 2: #6e732ca4b6aa, a claim, conf 0.8, about Checkout Service; 250 ms\n"
        "claim constrains(retention_policy, ledger_db) conf 0.8  # line 2\n"
        "claim measures(metrics_pipeline, checkout_service) conf 0.8  # line 2\n",
        "demo/arch's last version as .syn");
  // Read back as a source: each typed or text line's statement has the wording token the program's table has for it.
  syn::Shape sh;
  std::string why;
  syn::Recs recs;
  OK(syn::shape_of(grown().wire, sh, why) && syn::knowledge_records(sh.st, recs, why), why);
  size_t same = 0, termed = 0;
  for (auto& s : d.at("sources").a) {
    const std::string rec = analyze_impl(s.at("syn").s, s.at("ref").s + ".syn");
    const J back = parse(syn::statement_table(rec, 12, true));
    std::set<std::string> tokens;
    for (const char* sec : {"claims", "decisions", "caveats"}) for (auto& c : back.at(sec).a) tokens.insert(c.at("claim").s);
    for (auto& r : recs) {
      if (r.second.first != s.at("commit").s) continue;
      const J t = parse(r.first);
      if (t.at("source").at("ref").s != s.at("ref").s) continue;
      for (const char* sec : {"claims", "decisions", "caveats"})
        for (auto& c : t.at(sec).a) if (c.at("term").t == 's') { termed++; same += tokens.count(c.at("claim").s); }
    }
  }
  OK(termed > 0, "statements that keep their term");
  EQN(same, termed, "each statement that keeps its term read back with its wording token");
  // Every version; one source's; a source it does not have.
  const J all = parse(reason_impl("synprog.syn", "{\"all\":true}\t" + env));
  EQN(D(all, "summary.sources"), demo().size(), "every version");
  const J one = parse(reason_impl("synprog.syn", "{\"ref\":\"demo/arch\"}\t" + env));
  EQN(D(one, "summary.sources"), 1, "one source");
  if (arch) EQS(one.at("sources").a[0].at("syn").s, arch->at("syn").s, "its last version");
  OK(contains(parse(reason_impl("synprog.syn", "{\"ref\":\"nope\"}\t" + env)).at("error").s, "has no source nope"), "a source it does not have");
  // Format 6 keeps no terms: each statement a comment.
  syn::Opt o6;
  o6.version = 6;
  const J six = parse(reason_impl("synprog.syn", "{}\t" + syn::envelope(syn::compile(demo(), o6).wire, "{}", syn::COMPACT)));
  EQN(D(six, "summary.typed") + D(six, "summary.text"), 0, "format 6: no typed or text lines");
  EQN(D(six, "summary.without_words"), D(d, "summary.statements"), "each statement without words");
}
}  // namespace synaptic_test
