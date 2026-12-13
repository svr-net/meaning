// Long FineWeb-Edu documents (tests/data/fineweb-edu-large: the first 8 of sample-10BT with 8,000 tokens or more, 30-110 KB
// each; make fineweb-cache fetches them once): the analyzer's exactness anchors on long text, each record's analysis, the synaptic program
// over all eight (no text: registers, blades and statement tables; every codec variant, runs in Classical, QPU Space and Parity), and the reasoner and the engine over the knowledge they make (selects past the default limit, Parity byte for byte). Without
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
size_t raw_bytes() { size_t b = 0; for (auto& d : docs()) b += d.first.size(); return b; }
// A span's bytes as the analyzer reads a line: carriage returns dropped, each run of white space one space, none at either end.
std::string as_read(const std::string& t, size_t off, size_t len) {
  std::string out;
  bool gap = false;
  for (size_t k = off; k < off + len; k++) {
    const unsigned char c = (unsigned char)t[k];
    if (c == '\r') continue;
    if (isspace(c)) { gap = true; continue; }
    if (gap && !out.empty()) out += ' ';
    gap = false;
    out += (char)c;
  }
  return out;
}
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
        same += x.at("claim").t != 's' || as_read(text, off, len) == x.at("claim").s;
        lines += (size_t)pv.at("line").d == 1 + (size_t)(std::lower_bound(nl.begin(), nl.end(), off) - nl.begin());
      }
    OK(n >= 100, name + ": " + std::to_string(n) + " statements and relations with spans");
    EQN(inside, n, name + ": every span inside the document");
    EQN(same, n, name + ": every claim is the text of its span, read as the analyzer reads a line (white space runs as one space)");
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

TEST("large: every long record's analysis: read lexeme for lexeme, every statement and relation with its provenance and bounds") {
  if (!present()) return;
  size_t statements = 0, bounds = 0;
  for (auto& v : versions()) {
    const rec::Analysis a = rec::analysis_of(v.record);
    OK(a.structured, v.ref + ": the record reads back to its own bytes");
    EQS(a.source, v.ref);
    const J r = parse(v.record);
    size_t want = 0;
    for (const char* sec : {"removed", "claims", "decisions", "caveats", "relationships"}) want += at(r, sec).a.size();
    EQN(a.prov.size(), want, v.ref + ": one provenance entry per statement and relation");
    for (auto& p : a.prov) {
      OK(!p.offset.empty() && !p.length.empty(), v.ref + ": " + p.id);
      bounds += p.bounds.size();
    }
    OK(!a.mv.terms.empty() && a.mv.inexact == 0, v.ref + ": an exact multivector");
    statements += a.prov.size();
  }
  printf("  %zu statements and relations, %zu bounds\n", statements, bounds);
}

TEST("large: the synaptic program over all eight keeps no text, in under a third of its records' JSON: each source a register, its blades and its statement table; its assembly gives back its bytes") {
  if (!present()) return;
  const std::string w = syn::compile(versions(), syn::Opt()).wire;
  syn::Shape sh;
  std::string why;
  OK(syn::shape_of(w, sh, why), why);
  EQN(sh.c.segs.size(), docs().size());
  EQN(sh.c.derived_segments, docs().size());
  size_t records = 0;
  for (auto& v : versions()) records += v.record.size();
  OK(w.size() * 3 < records, std::to_string(w.size()) + " bytes for " + std::to_string(records) + " bytes of records");
  const std::vector<syn::SourceX> xs = syn::expand(sh.st);
  EQN(xs.size(), versions().size());
  for (auto& x : xs) OK(x.r.reg && !x.r.table.empty() && !x.body.empty(), x.r.ref + ": a register, a statement table and blades");
  OK(sh.c.singles > 1000 && sh.c.implied_lanes > 1000 && sh.c.implied_blades > 1000 && sh.c.list_refs > 100,
     std::to_string(sh.c.singles) + " single-witness records, " + std::to_string(sh.c.implied_lanes) + " implied lanes, " + std::to_string(sh.c.implied_blades) + " implied blades, " + std::to_string(sh.c.list_refs) + " interned entity lists named again");
  printf("  synaptic: %zu bytes (%.3f of the text, %.3f of the records' %zu bytes of JSON)\n", w.size(), (double)w.size() / raw_bytes(), (double)w.size() / records, records);
  std::string text, back, raw;
  OK(syn::disassemble(w, text, why), why);
  const auto t0 = std::chrono::steady_clock::now();
  OK(syn::assemble(text, back, why) && back == w, why.empty() ? std::to_string(back.size()) + " bytes back for " + std::to_string(w.size()) : why);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  syn::DisasmOpt ro;
  ro.raw = true;
  OK(syn::disassemble(w, raw, why, ro), why);
  // Each blade line by its form: led by a vector its basis names, the scalar, a rule's e0 term, a vector by number, or MASK M E.
  size_t blades = 0, named = 0, scalar = 0, rule = 0, numbered = 0, rawn = 0;
  for (size_t a = 0; (a = text.find("\n    BLADE_ADD ", a)) != std::string::npos; a++) {
    blades++;
    const size_t b = a + 15, e = text.find('\n', b), sp = text.find(' ', b);
    const std::string next = sp < e ? text.substr(sp + 1, e - sp - 1) : "";
    if (next.empty()) scalar++;
    else if (next.compare(0, 2, "e[") == 0) named++;
    else if (next.compare(0, 2, "e0") == 0) rule++;
    else if (next[0] == 'e') numbered++;
    else rawn++;
  }
  OK(blades > 1000 && named > 1000, std::to_string(blades) + " blades, " + std::to_string(named) + " named");
  printf("  assembly: %zu bytes of text in %zu lines (raw %zu bytes), %zu blades (%zu led by a vector named by its basis, %zu scalar, %zu rule terms e0^, %zu by number, %zu raw) checked against their %zu statement tables, assembled in %.0f ms to the same %zu bytes\n",
         text.size(), (size_t)std::count(text.begin(), text.end(), '\n'), raw.size(), blades, named, scalar, rule, numbered, rawn, xs.size(), ms, back.size());
  printf("# fineweb-large synaptic digest: %s\n", mm::hex16(mm::fnv(w)).c_str());
}

// Every codec variant over the same versions: its bytes against the text; each round-trips, keeps the
// same meaning_ids, citations and bounds, and reasons alike in Classical, QPU Space and under a 64 KiB cap.
void codec_matrix(const std::string& name, const std::vector<mm::Version>& vs) {
  const auto t0 = std::chrono::steady_clock::now();
  const J r = parse(syn::codecs_json(vs, syn::Opt(), false, true, {}));
  EQ(at(r, "ok"), "true", name + ": " + js(r).substr(0, 1500));
  printf("  %s: %.0f bytes of text (%.0f ms)\n", name.c_str(), D(r, "raw_bytes"),
         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  for (auto& v : at(r, "variants").a) {
    EQ(at(v, "ok"), "true", name + " " + S(v, "variant") + ": " + js(v).substr(0, 600));
    printf("    %-44s %8.0f B  %.3f of the text; %5.0f single-witness records, %5.0f groups, %5.0f implied lanes\n", S(v, "variant").c_str(),
           D(v, "program_bytes"), D(v, "ratio_vs_raw"), D(v, "records.single_witness"), D(v, "records.meaning_groups"), D(v, "implied_lanes"));
  }
  const J* f2 = nullptr;
  const J* def = nullptr;
  for (auto& v : at(r, "variants").a) { if (S(v, "variant") == "synaptic-compact format-2") f2 = &v; if (S(v, "variant") == "synaptic-compact") def = &v; }
  // Every variant holds the same statement tables (format 6 writes them as typed columns whatever the codec), so the codec's
  // saving is on the circuits alone: 0.860 and 0.842 of format 2's program measured.
  OK(f2 && def && D(*def, "program_bytes") < 0.88 * D(*f2, "program_bytes"), name + ": synaptic-compact at least 12% under format 2's");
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

TEST("large: typed terms over FineWeb-Edu: its prose fits the predicate vocabulary almost nowhere, so its statements keep their text hashes") {
  auto tiers = [](const std::vector<std::pair<std::string, std::string>>& docs, const std::string& tag) {
    long n[5] = {0, 0, 0, 0, 0};
    for (auto& d : docs) {
      const J r = parse(reason_impl("syn.terms", "{\"text\":" + quote(d.first) + ",\"ref\":" + quote(tag + "/" + d.second) + "}"));
      n[0] += (long)D(r, "summary.statements"); n[1] += (long)D(r, "summary.exact"); n[2] += (long)D(r, "summary.typed"); n[3] += (long)D(r, "summary.partial"); n[4] += (long)D(r, "summary.prose");
    }
    printf("# syn terms %s: %ld statements: %ld exact, %ld typed, %ld partial, %ld prose\n", tag.c_str(), n[0], n[1], n[2], n[3], n[4]);
    return std::to_string(n[0]) + " " + std::to_string(n[1]) + " " + std::to_string(n[2]) + " " + std::to_string(n[3]) + " " + std::to_string(n[4]);
  };
  const auto twenty = read_fineweb();
  if (!twenty.empty()) EQS(tiers(twenty, "fineweb"), "666 0 0 1 665");
  if (!present()) return;
  EQS(tiers(docs(), "fineweb-large"), "3957 0 0 15 3942");
  // syn emit: the long documents as .syn programs. Each statement is a text line, read back as its words, and each question
  // an ask; no line needs a third reading.
  long st = 0, ty = 0, tx = 0, as = 0, ve = 0, li = 0, bytes = 0, text = 0;
  const auto t0 = std::chrono::steady_clock::now();
  for (auto& d : docs()) {
    const J e = parse(reason_impl("syn.emit", "{\"text\":" + quote(d.first) + ",\"ref\":" + quote("fineweb-large/" + d.second) + "}"));
    st += (long)D(e, "summary.statements"); ty += (long)D(e, "summary.typed"); tx += (long)D(e, "summary.text"); as += (long)D(e, "summary.asks");
    ve += (long)D(e, "summary.verified"); li += (long)D(e, "summary.lines");
    OK(D(e, "summary.readings") <= 2, d.second);
    bytes += (long)S(e, "syn").size();
    text += (long)d.first.size();
  }
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  printf("# syn emit fineweb-large: %ld statements: %ld typed lines, %ld text lines, %ld questions; %ld of %ld lines read back; %ld bytes of .syn for %ld of text, in %.0f ms\n",
         st, ty, tx, as, ve, li, bytes, text, ms);
  EQS(std::to_string(st) + " " + std::to_string(ty) + " " + std::to_string(tx) + " " + std::to_string(ve == li), "3957 0 3957 1");
}

TEST("large: the synaptic program over the long documents runs alike in Classical, QPU Space and Parity, written in full or with the codec's options") {
  if (!present()) return;
  for (const syn::CodecReq req : std::vector<syn::CodecReq>{{-1, -1, -1, -1}, {0, syn::FR_KEEP, 0, 0}}) {
    syn::Opt o;
    o.codec = req;
    const std::string name = syn::codec_json(syn::effective_codec(req));
    const J r = parse(syn::run_json("all", syn::compile(versions(), o).wire, syn::Caps()));
    EQ(at(r, "match"), "true", name + ": " + js(r).substr(0, 1200));
    EQN(at(r, "modes").a.size(), 3, name);
    for (auto& m : at(r, "modes").a) {
      EQ(at(m, "ok"), "true", name + " " + S(m, "mode") + ": " + js(at(m, "problems")));
      EQN(D(m, "identical"), D(m, "answers"), name + " " + S(m, "mode"));
    }
    EQ(at(r, "modes.2.parity.identical"), "true", name);
    EQ(at(r, "fusion.same_without"), "true", name);
  }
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
