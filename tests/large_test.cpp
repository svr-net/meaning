// Long FineWeb-Edu documents (tests/data/fineweb-edu-large: the first 8 of sample-10BT with 8,000 tokens or more, 30-110 KB
// each; make fineweb-cache fetches them once): the analyzer's exactness anchors on long text, capsules, micro-programs in both
// profiles over all eight (every source and record back byte for byte, re-execution in Classical, QPU Space and Parity, deltas),
// and the reasoner and the engine over the knowledge they make (selects past the default limit, Parity byte for byte). Without
// the documents each test says so and passes, unless MEANING_REQUIRE_FINEWEB=1. The "# fineweb-large ... digest" lines are
// compared across native and wasm (tests/driver). Included by tests/run.cpp.
#include <map>

namespace large_test {
using namespace check;
typedef std::vector<std::pair<std::string, std::string>> Docs;

const Docs& docs() { static const Docs d = read_fineweb_large(); return d; }
bool present() {
  if (!docs().empty()) return true;
  const char* req = getenv("MEANING_REQUIRE_FINEWEB");
  OK(!(req && *req == '1'), "MEANING_REQUIRE_FINEWEB=1, and there are no long documents in " + data_dir() + "/fineweb-edu-large");
  printf("  (no long FineWeb-Edu documents in %s/fineweb-edu-large: skipped)\n", data_dir().c_str());
  return false;
}
std::string ref_of(size_t i) { return "fineweb-large/" + docs()[i].second; }
// Each document as a version of its own commit, a day apart.
const std::vector<mm::Version>& versions() {
  static const std::vector<mm::Version> vs = actor::parallel_map<mm::Version>(docs().size(), 1, [](size_t i) {
    mm::Version v;
    v.ref = ref_of(i); v.commit = "L" + std::to_string(i); v.time = 1760000000 + (long long)i * 86400;
    v.source = docs()[i].first; v.has_source = true; v.record = analyze_impl(v.source, v.ref);
    return v;
  });
  return vs;
}
// The programs over the first n versions (all with n = 0), compiled once.
const mm::Compiled& program(int profile, size_t n = 0) {
  static std::map<std::pair<int, size_t>, mm::Compiled> done;
  auto it = done.find({profile, n});
  if (it != done.end()) return it->second;
  mm::Options o;
  o.profile = profile;
  auto vs = versions();
  if (n) vs.resize(n);
  return done[{profile, n}] = mm::compile(vs, o);
}
size_t count_op(const mm::Program& p, uint8_t op) { size_t k = 0; for (auto& x : p.ins) k += x.op == op; return k; }
size_t raw_bytes() { size_t b = 0; for (auto& d : docs()) b += d.first.size(); return b; }
bool all_true(const J& o) { if (o.t != 'o' || o.o.empty()) return false; for (auto& m : o.o) if (m.second.t != 'b' || !m.second.d) return false; return true; }

TEST("large: long FineWeb-Edu documents: the analyzer is deterministic; every claim is its source span, every span on its line") {
  if (!present()) return;
  std::string all;
  size_t spans = 0, ents = 0;
  for (size_t i = 0; i < docs().size(); i++) {
    const std::string& text = docs()[i].first;
    const mm::Version& v = versions()[i];
    const std::string& name = docs()[i].second;
    OK(text.size() >= 30000, name + " is a long document (" + std::to_string(text.size()) + " bytes)");
    EQS(analyze_impl(text, v.ref), v.record, name + ": analysing again gives the same bytes");
    std::vector<size_t> nl;  // where each line ends
    for (size_t k = 0; k < text.size(); k++) if (text[k] == '\n') nl.push_back(k);
    const J r = parse(v.record);
    size_t n = 0, inside = 0, same = 0, lines = 0, cited = 0;
    for (const char* key : {"claims", "decisions", "caveats", "questions", "relationships"})
      for (auto& x : at(r, key).a) {
        const J& pv = x.at("provenance");
        if (pv.t != 'o') continue;
        n++;
        const size_t off = (size_t)pv.at("offset").d, len = (size_t)pv.at("length").d;
        cited += pv.at("source_ref").s == v.ref;
        if (off + len > text.size() || len == 0) continue;
        inside++;
        same += x.at("claim").t != 's' || text.compare(off, len, x.at("claim").s) == 0;
        lines += (size_t)pv.at("line").d == 1 + (size_t)(std::lower_bound(nl.begin(), nl.end(), off) - nl.begin());
      }
    OK(n >= 100, name + ": " + std::to_string(n) + " statements and relations with spans");
    EQN(inside, n, name + ": every span inside the document");
    EQN(same, n, name + ": every claim is the text of its span");
    EQN(lines, n, name + ": every span starts on the line it names");
    EQN(cited, n, name + ": every span cites the document");
    spans += n;
    ents += at(r, "entities").a.size();
    all += v.record + "\n";
  }
  actor::inline_only() = true;
  const std::string one = analyze_impl(docs().back().first, versions().back().ref);
  actor::inline_only() = false;
  EQS(one, versions().back().record, "on one thread, the same record");
  printf("# fineweb-large digest: %zu documents, %zu bytes, %zu spans, %zu entities: %s\n", docs().size(), raw_bytes(), spans, ents, sha256(all).substr(0, 16).c_str());
}

TEST("large: capsules: every long record round-trips through JSON and the wire byte for byte; record ids are git's blob ids") {
  if (!present()) return;
  size_t rec = 0, wire = 0;
  for (auto& v : versions()) {
    const cap::Capsule c = cap::build(v.commit, v.time, v.record);
    const std::string js = cap::to_json(c), w = cap::to_wire(c);
    cap::Capsule a, b;
    std::string why;
    OK(cap::verify_json(js, a, why), v.ref + ": " + why);
    OK(cap::verify_wire(w, b, why), v.ref + ": " + why);
    OK(a.record == v.record && b.record == v.record, v.ref + ": the record comes back byte for byte");
    OK(cap::to_wire(b) == w && cap::to_json(a) == js, v.ref + ": and encodes to the same bytes");
    EQS(b.record_id, cap::git_blob_id(v.record));
    OK(c.structured, v.ref);
    rec += v.record.size();
    wire += w.size();
  }
  OK(wire < rec * 0.7, std::to_string(wire) + " wire bytes for " + std::to_string(rec) + " record bytes");
  printf("  %zu record bytes as %zu capsule wire bytes (%.1f%%)\n", rec, wire, 100.0 * wire / rec);
}

TEST("large: one lossless-full program holds all eight: every source and record back byte for byte, in fewer bytes than the raw text") {
  if (!present()) return;
  const mm::Compiled& L = program(mm::LOSSLESS);
  mm::Program p;
  mm::Frame f;
  std::string why;
  OK(mm::decode(L.wire, p, why, &f), why);
  EQS(mm::encode(p, true), L.wire, "decoded, it encodes to the same bytes");
  mm::Expanded x;
  OK(mm::expand(p, x, why), why);
  OK(x.records, "every record came back and matched its record id");
  EQN(x.caps.size(), docs().size());
  EQN(count_op(p, mm::SRC), docs().size());
  for (size_t i = 0; i < x.caps.size() && i < versions().size(); i++) {
    const mm::Version& v = versions()[i];
    OK(x.caps[i].source == v.source, v.ref + ": the source byte for byte");
    OK(x.caps[i].record == v.record, v.ref + ": the record byte for byte");
    EQS(x.caps[i].ref, v.ref); EQS(x.caps[i].commit, v.commit); EQN(x.caps[i].time, v.time);
    EQS(x.caps[i].record_id, cap::git_blob_id(v.record));
  }
  const J t = parse(L.tel);
  EQN(D(t, "raw_source_bytes"), raw_bytes());
  EQN(D(t, "micro_program_bytes"), L.wire.size());
  OK(L.wire.size() < raw_bytes(), std::to_string(L.wire.size()) + " program bytes for " + std::to_string(raw_bytes()) + " bytes of text");
  OK(D(t, "savings_vs_json_pct") > 90, js(t));
  OK(D(t, "op_count") > 1000 && D(t, "dictionary_entries") > 100 && D(t, "lanes") > 1000, js(t));
  // Compiling is deterministic: on one thread, the same bytes (over the first four, to keep the suite quick).
  actor::inline_only() = true;
  mm::Options o;
  auto four = versions();
  four.resize(4);
  const std::string one = mm::compile(four, o).wire;
  actor::inline_only() = false;
  OK(one == program(mm::LOSSLESS, 4).wire, "one thread compiles the same bytes");
  const mm::Compiled& C = program(mm::COMPACT);
  printf("  %zu bytes of text: lossless-full %zu bytes (%.3f), micro-compact %zu (%.3f); capsule JSON %.0f\n", raw_bytes(), L.wire.size(), (double)L.wire.size() / raw_bytes(),
         C.wire.size(), (double)C.wire.size() / raw_bytes(), D(t, "capsule_json_bytes"));
  printf("# fineweb-large program digest: lossless-full %s, micro-compact %s\n", mm::hex16(mm::digest_of(L.p)).c_str(), mm::hex16(mm::digest_of(C.p)).c_str());
}

TEST("large: the synaptic program over all eight stores only their sources (each segment rebuilt from them) in fewer bytes than the micro-program; every source and record back") {
  if (!present()) return;
  const std::string w = syn::compile(versions(), syn::Opt()).wire;
  syn::Shape sh;
  std::string why;
  OK(syn::shape_of(w, sh, why), why);
  EQN(sh.c.segs.size(), docs().size());
  EQN(sh.c.derived_segments, docs().size());
  const mm::Compiled& L = program(mm::LOSSLESS);
  OK(w.size() <= L.wire.size(), std::to_string(w.size()) + " synaptic bytes, " + std::to_string(L.wire.size()) + " micro-program bytes");
  OK(w.size() < raw_bytes() / 2, std::to_string(w.size()) + " bytes for " + std::to_string(raw_bytes()) + " bytes of text");
  std::vector<mm::Version> back;
  OK(syn::versions_of(sh.st, back, why), why);
  EQN(back.size(), versions().size());
  for (size_t i = 0; i < back.size() && i < versions().size(); i++)
    OK(back[i].source == versions()[i].source && back[i].record == versions()[i].record, versions()[i].ref + ": its source and record byte for byte");
  syn::Opt co;
  co.profile = syn::COMPACT;
  const std::string cw = syn::compile(versions(), co).wire;
  syn::Container c;
  OK(syn::unframe(cw, c, why), why);
  OK(c.singles > 1000 && c.implied_lanes > 1000 && c.implied_blades > 1000 && c.list_refs > 100,
     std::to_string(c.singles) + " single-witness records, " + std::to_string(c.implied_lanes) + " implied lanes, " + std::to_string(c.implied_blades) + " implied blades, " + std::to_string(c.list_refs) + " interned entity lists named again");
  const mm::Compiled& C = program(mm::COMPACT);
  printf("  synaptic: lossless-full %zu bytes (%.3f of the text, %.3f of the micro-program); synaptic-compact %zu (%.3f of micro-compact)\n", w.size(), (double)w.size() / raw_bytes(),
         (double)w.size() / L.wire.size(), cw.size(), (double)cw.size() / C.wire.size());
  printf("# fineweb-large synaptic digest: lossless-full %s, synaptic-compact %s\n", mm::hex16(mm::fnv(w)).c_str(), mm::hex16(mm::fnv(cw)).c_str());
}

// Every codec variant over the same versions: its bytes against the text, .mmprog and micro-compact; each round-trips, keeps the
// same meaning_ids, citations and bounds, and reasons alike in Classical, QPU Space and under a 64 KiB cap.
void codec_matrix(const std::string& name, const std::vector<mm::Version>& vs) {
  const auto t0 = std::chrono::steady_clock::now();
  const J r = parse(syn::codecs_json(vs, syn::Opt(), false, true, {}));
  EQ(at(r, "ok"), "true", name + ": " + js(r).substr(0, 1500));
  printf("  %s: %.0f bytes of text, .mmprog %.0f, micro-compact %.0f (%.0f ms)\n", name.c_str(), D(r, "raw_bytes"), D(r, "mmprog_bytes"), D(r, "micro_compact_bytes"),
         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  for (auto& v : at(r, "variants").a) {
    EQ(at(v, "ok"), "true", name + " " + S(v, "variant") + ": " + js(v).substr(0, 600));
    printf("    %-44s %8.0f B  %.3f of the text, %.3f of .mmprog, %.3f of micro-compact; %5.0f single-witness records, %5.0f groups, %5.0f implied lanes\n", S(v, "variant").c_str(),
           D(v, "program_bytes"), D(v, "ratio_vs_raw"), D(v, "ratio_vs_mmprog"), D(v, "ratio_vs_micro_compact"), D(v, "records.single_witness"), D(v, "records.meaning_groups"), D(v, "implied_lanes"));
  }
  const J* f2 = nullptr;
  const J* def = nullptr;
  for (auto& v : at(r, "variants").a) { if (S(v, "variant") == "synaptic-compact format-2") f2 = &v; if (S(v, "variant") == "synaptic-compact") def = &v; }
  OK(f2 && def && D(*def, "program_bytes") < 0.85 * D(*f2, "program_bytes"), name + ": synaptic-compact at least 15% under format 2's");
}

TEST("large: codec variants over the 20 FineWeb-Edu documents and the 8 long ones: smaller synaptic-compact, every variant round-trips and reasons alike") {
  const auto twenty = read_fineweb();
  if (!twenty.empty()) {
    const std::vector<mm::Version> vs = actor::parallel_map<mm::Version>(twenty.size(), 1, [&](size_t i) {
      mm::Version v;
      v.ref = "fineweb/" + twenty[i].second; v.commit = "F" + std::to_string(i); v.time = 1760000000 + (long long)i * 86400;
      v.source = twenty[i].first; v.has_source = true; v.record = analyze_impl(v.source, v.ref);
      return v;
    });
    codec_matrix("fineweb-edu (20)", vs);
  }
  if (!present()) return;
  codec_matrix("fineweb-edu-large (8)", versions());
}

TEST("large: micro-compact carries none of the documents' text, keeps every capsule's anchors, and is smaller than lossless-full") {
  if (!present()) return;
  const mm::Compiled& C = program(mm::COMPACT);
  OK(C.wire.size() < program(mm::LOSSLESS).wire.size());
  mm::Program p;
  mm::Frame f;
  std::string why;
  OK(mm::decode(C.wire, p, why, &f), why);
  EQN(count_op(p, mm::SRC), 0); EQN(count_op(p, mm::REC), 0);
  OK(count_op(p, mm::STMT) > 1000);
  size_t checked = 0, found = 0;
  for (auto& v : versions()) {
    const J r = parse(v.record);
    size_t k = 0;
    for (auto& c : at(r, "claims").a)
      if (c.at("claim").s.size() >= 60 && k++ < 40) { checked++; found += f.body.find(c.at("claim").s) != std::string::npos; }
  }
  OK(checked >= 100, std::to_string(checked) + " sentences looked for");
  EQN(found, 0, "no sentence of any document is in the program's body");
  std::vector<const mm::Ins*> caps;
  for (auto& x : p.ins) if (x.op == mm::CAPSULE) caps.push_back(&x);
  EQN(caps.size(), versions().size());
  for (size_t i = 0; i < caps.size() && i < versions().size(); i++) {
    const mm::Version& v = versions()[i];
    EQS(mm::unlex(caps[i]->s[0]), v.ref); EQS(caps[i]->s[1], v.commit); EQN(caps[i]->n[0], v.time);
    EQS(caps[i]->s[3], cap::git_blob_id(v.record), "the record id of the record it was compiled from");
  }
  const J t = parse(C.tel);
  EQ(at(t, "verbatim_text"), "false");
  EQN(D(t, "sources"), 0);
}

TEST("large: re-execution of both profiles over the long documents matches in Classical, QPU Space and Parity, past select's 200") {
  if (!present()) return;
  for (int profile : {mm::LOSSLESS, mm::COMPACT}) {
    const std::string name = mm::profile_name(profile);
    const J r = parse(mm::run_json("all", program(profile).wire, ""));
    EQ(at(r, "match"), "true", name);
    EQN(at(r, "modes").a.size(), 3, name);
    for (auto& m : at(r, "modes").a) {
      OK(all_true(at(m, "vm.families")), name + " " + S(m, "mode") + ": " + js(at(m, "vm.families")));
      OK(has(m, "vm.families.guardrails") && has(m, "vm.families.conflicts") && has(m, "vm.families.rule_bounds"), js(at(m, "vm.families")));
      EQN(at(m, "vm.problems").a.size(), 0, name + " " + js(at(m, "vm.problems")));
      if (profile == mm::LOSSLESS) EQN(D(m, "reasoner.identical"), D(m, "reasoner.answers"), name + " " + S(m, "mode"));
    }
    EQ(at(r, "modes.2.vm.parity.identical"), "true", name);
    EQN(D(r, "modes.2.vm.parity.mask_diff"), 0); EQN(D(r, "modes.2.vm.parity.kernel_rows_diff"), 0);
    // More statements under the threshold than select returns by default: the answer asks for all of them.
    OK(D(r, "modes.0.vm.below") > 200, name + ": " + std::to_string(D(r, "modes.0.vm.below")) + " statements below the threshold");
  }
  mm::Program p;
  std::string why;
  OK(mm::decode(program(mm::LOSSLESS).wire, p, why), why);
  size_t asked = 0;
  for (auto& x : p.ins)
    if (x.op == mm::ANSWER && x.s[0] == "guardrails" && x.s[1] == "select") { asked++; OK(x.s[2].find("\"limit\":") != std::string::npos, x.s[2]); }
  EQN(asked, 1);
}

TEST("large: a delta from four long documents to eight applies to its base and gives the target byte for byte; a wrong base is refused") {
  if (!present()) return;
  const mm::Compiled &A = program(mm::LOSSLESS, 4), &B = program(mm::LOSSLESS);
  const std::string d = mm::make_delta(A.p, B.p, true);
  // The delta carries what is new (the four documents are 57% of the text), not the four it already had: under two thirds of
  // the program. (A diff that gives up past a bounded number of edits re-sends nearly all of it.)
  OK(d.size() * 3 < B.wire.size() * 2, std::to_string(d.size()) + " delta bytes, " + std::to_string(B.wire.size()) + " for the program");
  mm::Program out;
  std::string why;
  OK(mm::apply(A.p, d, out, why), why);
  OK(mm::encode(out, true) == B.wire, "applied, it encodes to the target's bytes");
  OK(!mm::apply(B.p, d, out, why));
  OK(starts(why, "delta base mismatch"), why);
  const std::string none = mm::make_delta(B.p, B.p, true);
  OK(none.size() * 50 < B.wire.size(), std::to_string(none.size()) + " bytes for no change");
  OK(mm::apply(B.p, none, out, why) && mm::encode(out, true) == B.wire, why);
  EQ(at(parse(mm::run_json("parity", d, A.wire)), "match"), "true");
  printf("  delta of four documents: %zu bytes (target %zu, base %zu); no change: %zu bytes\n", d.size(), B.wire.size(), A.wire.size(), none.size());
}

TEST("large: the reasoner over all eight: select past its default 200 says it is cut, with a limit gives every statement; the engine's Parity byte for byte") {
  if (!present()) return;
  reason_impl("reset", "");
  for (auto& v : versions()) {
    const J r = parse(reason_impl("ingest", v.ref + "\t" + v.commit + "\t" + std::to_string(v.time) + "\t" + v.source));
    OK(at(r, "error").t == 'n', v.ref + ": " + js(r).substr(0, 300));
  }
  const J cut = parse(reason_impl("select", "{\"effective_confidence_below\":0.5}"));
  const size_t n = (size_t)D(cut, "count.facts");
  OK(n > 200, std::to_string(n) + " statements below 0.5");
  EQN(at(cut, "facts").a.size(), 200);
  EQ(at(cut, "truncated"), "true");
  const std::string every = "{\"effective_confidence_below\":0.5,\"limit\":" + std::to_string(n) + "}";
  const J all = parse(reason_impl("select", every));
  EQN(at(all, "facts").a.size(), n);
  EQ(at(all, "truncated"), "false");
  // The engine over the same knowledge: Parity answers with the classical bytes, and both sides agree.
  const std::string root = S(parse(versions()[0].record), "relationships.0.subject");
  const engine_test::Ops ops = {{"supersessions", ""}, {"conflicts", ""}, {"rule_violations", ""}, {"caveats", ""}, {"select", every}, {"impact.report", root}};
  const auto want = engine_test::classical(ops);
  const J r = engine_test::engine("parity", ops);
  engine_test::same_answers(r, want, ops);
  OK(at(r, "status.match").d, js(at(r, "status.mismatches")).substr(0, 400));
  EQN(D(r, "status.identical"), ops.size());
  EQN(D(r, "status.pipeline.uploads"), 1); EQN(D(r, "status.pipeline.readbacks"), 1);
  std::string answers;
  for (auto& a : want) answers += a + "\n";
  printf("# fineweb-large reasoner digest: %zu statements below 0.5, %zu ops: %s\n", n, ops.size(), sha256(answers).substr(0, 16).c_str());
  reason_impl("reset", "");
}

}  // namespace large_test
