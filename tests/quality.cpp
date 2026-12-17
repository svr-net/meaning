// The answer quality of a 1/1000 meaning program, checked automatically against every fact the text states.
//   build/quality --out PROGRAM.synprog [--json FILE] [--sample N] [--samples FILE N] [--max-segment N] [--batch N] PAGE.json...
// Each PAGE is a datasets-server answer (FineWeb-Edu's /rows or /filter, as make fineweb-xl-cache writes them), each row's text
// a document "rows/<row_idx>", as `meaning-cli sketch build --rows` reads them. One streaming pass (64 KiB at a time, parts
// analysed in parallel; no document held whole) feeds two sinks with the same parts and records:
//   - the program: sk::Sketch with its default options (1/1000 of the text), the code `meaning-cli sketch build --rows` runs,
//     so the program written to --out is that command's program for the same pages, byte for byte (its digest is printed);
//   - the reference: every fact the program would read, by the same identity (sk::st_key over the names' keys), once each,
//     with the entities it names, and where the tool read each statement (the offset and length in the session's text: the
//     tool's own, to cut the samples; the program holds no reference to the text).
// Then the program is read back and run (sk::read), and checked; nothing is judged by hand:
//   precision   every gate the program stores: is it a fact the text states;
//   grammar     no name carries a word class (a proper name's or a common noun's): the program holds meaning only;
//   geometry    what each relation gate placed when run, what was past the bounds, the conformal inner products made and
//               failed, the negated gates the geometry contradicts;
//   order       the stored gates in three other orders, run again: the same facts read off the geometry, the same conflicts;
//   derived     the facts read off the geometry: how many, how many of them the text also states, and whether every gate each
//               was read through is a stored gate the text states;
//   implied     the gates the writer left to the geometry: does running the program give each back;
//   recall      the text's distinct facts: how many the program holds, stored or read off its geometry;
//   ask, path   for a sample of the text's entities (--sample, in a fixed order of their keys' hashes): sk::ask(program, name,
//               5), as `meaning-cli ask` answers it: is the entity found, and is each fact it answers one the text states
//               about it; for a sample of pairs a fact of the text links: sk::path: are they connected, in one hop.
// --samples FILE N writes N stored prose gates and N derived facts with the sentences they were read from, to look at.
// Prints a JSON summary (and writes it to --json) and Markdown. The reference is held in memory (this is a measuring tool,
// not part of the store).
#include "../src/meaning.cpp"
#include <chrono>
#include <sys/resource.h>

namespace {
double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
size_t rss_mb() {
  rusage u{};
  getrusage(RUSAGE_SELF, &u);
  return (size_t)u.ru_maxrss / 1024;
}
struct RFact { uint64_t key = 0; uint32_t e0 = 0; uint8_t ne = 0; };  // its entities: ents_of[e0 .. e0 + ne)
struct REnt { std::string name; std::vector<uint32_t> facts; };
struct RRead { uint64_t key = 0, off = 0; uint32_t len = 0; };  // off: in the session's text (the tool's, not the program's)
uint64_t mixh(uint64_t x) { x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ULL; x ^= x >> 33; return x; }
std::string qpct(uint64_t a, uint64_t b) {
  char t[32];
  snprintf(t, sizeof t, "%.1f%%", b ? 100.0 * (double)a / (double)b : 0.0);
  return t;
}
std::string qnum(double x) { char t[32]; snprintf(t, sizeof t, "%.4g", x); return t; }
std::string qcommas(uint64_t x) {
  std::string s = std::to_string(x), o;
  for (size_t i = 0; i < s.size(); i++) { if (i && (s.size() - i) % 3 == 0) o += ','; o += s[i]; }
  return o;
}
}  // namespace

int main(int argc, char** argv) {
  std::string outp, jsonp, samplesp;
  size_t sample = 2000, nsamples = 0, same_gates = 0;
  stream::Options so;
  std::vector<std::string> pages;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    const bool more = i + 1 < argc;
    if (a == "--out" && more) outp = argv[++i];
    else if (a == "--json" && more) jsonp = argv[++i];
    else if (a == "--sample" && more) sample = (size_t)atoll(argv[++i]);
    else if (a == "--samples" && i + 2 < argc) { samplesp = argv[++i]; nsamples = (size_t)atoll(argv[++i]); }
    else if (a == "--gates" && more) same_gates = (size_t)atoll(argv[++i]);
    else if (a == "--max-segment" && more) so.max_segment = (size_t)atoll(argv[++i]);
    else if (a == "--batch" && more) so.batch = (size_t)atoll(argv[++i]);
    else pages.push_back(a);
  }
  if (outp.empty() || pages.empty()) {
    fprintf(stderr, "usage: quality --out PROGRAM.synprog [--json FILE] [--sample N] [--samples FILE N] [--gates N] [--max-segment N] [--batch N] PAGE.json...\n");
    return 2;
  }
  const double t0 = now();
  sk::Options ko;
  ko.part_size = std::max<size_t>(so.max_segment, 64);
  sk::Sketch sketch(ko);

  // The reference.
  std::unordered_map<uint64_t, uint32_t> fidx;  // fact key -> facts
  std::vector<RFact> facts;
  std::vector<uint32_t> ents_of;                // entity indices, per fact
  std::unordered_map<uint64_t, uint32_t> eidx;  // entity key -> ents
  std::vector<REnt> ents;
  std::vector<RRead> reads;  // every statement read, where in the session's text
  uint64_t statements = 0, parts = 0, text = 0, docs = 0, prose_read = 0;

  stream::Ingest in(
      so,
      [&](const stream::Part& p) {
        sketch.add_part(p);
        parts++;
        const uint64_t at = text;
        text += p.text.size();
        sk::NameTab n;
        auto one = [&](const sk::St& st, uint64_t off, uint32_t len, uint32_t line) {
          const uint64_t k = sk::st_key(st, [&](uint32_t ref) { return sk::name_key(n.v[ref].first, n.v[ref].second); });
          (void)line;
          reads.push_back({k, at + off, len});
          auto it = fidx.find(k);
          uint32_t fi;
          if (it != fidx.end()) {
            fi = it->second;
          } else {
            // the entities it names, as the program indexes them (sk::Program::index): its entities, its relations' ends and
            // its actors, those whose type is an entity's
            std::vector<uint32_t> refs(st.ents);
            for (auto& x : st.r) { refs.push_back(x.s); refs.push_back(x.o); }
            for (auto& x : st.ac) refs.push_back(x.name);
            std::vector<uint32_t> es;
            for (uint32_t ref : refs) {
              if (ref >= n.v.size() || n.v[ref].second < sk::T_ENTITY) continue;
              const uint64_t ek = sk::name_key(n.v[ref].first, n.v[ref].second);
              auto e = eidx.find(ek);
              uint32_t ei;
              if (e == eidx.end()) { ei = (uint32_t)ents.size(); eidx.emplace(ek, ei); ents.emplace_back(); ents.back().name = n.v[ref].first; }
              else ei = e->second;
              if (std::find(es.begin(), es.end(), ei) == es.end()) es.push_back(ei);
            }
            fi = (uint32_t)facts.size();
            fidx.emplace(k, fi);
            RFact f;
            f.key = k; f.e0 = (uint32_t)ents_of.size(); f.ne = (uint8_t)std::min<size_t>(es.size(), 255);
            for (size_t j = 0; j < f.ne; j++) { ents_of.push_back(es[j]); ents[es[j]].facts.push_back(fi); }
            facts.push_back(f);
          }
        };
        Parser ps(p.record);
        const J r = ps.all();
        if (ps.ok && r.t == 'o') sk::record_statements(r, n, statements, [&](const sk::Read& rd) { one(rd.s, rd.off, (uint32_t)rd.len, (uint32_t)rd.line); });
        // the prose reader's facts, as the program reads them (sk::prose_statement)
        for (const pr::Fact& f : pr::decode(p.facts)) {
          statements++;
          sk::St st;
          if (!sk::prose_statement(f, st, [&](const std::string& nm, uint8_t t) { return n.ref(nm, t); },
                                   [&](uint32_t ref) { return sk::name_key(n.v[ref].first, n.v[ref].second); }))
            continue;
          prose_read++;
          one(st, f.off, f.len, f.line);
        }
      },
      [&](const stream::Doc&) { sketch.add_doc(); docs++; });
  for (const std::string& path : pages) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { fprintf(stderr, "cannot read %s\n", path.c_str()); return 1; }
    stream::Rows rd;
    rd.on_begin = [&](long long i) { in.begin("rows/" + std::to_string(i)); };
    rd.on_text = [&](const char* q, size_t k) { in.feed(q, k); };
    rd.on_end = [&](long long, const std::string& m) { in.end(m); };
    char b[65536];
    size_t k;
    while ((k = fread(b, 1, sizeof b, f)) > 0) { rd.feed(b, k); if (!rd.error().empty()) break; }
    fclose(f);
    if (!rd.finish()) { fprintf(stderr, "%s: %s\n", path.c_str(), rd.error().c_str()); return 1; }
  }
  in.finish();
  const double t_stream = now() - t0;
  const std::string wire = sketch.write();
  // --gates N: the bytes of the program of the first N gates of the writer's order (another format's program of N gates, on
  // the same gates), and of every prose gate the pool holds
  size_t same_bytes = 0, prose_pool = 0, prose_bytes = 0;
  if (same_gates) same_bytes = sketch.program_of(same_gates).size();
  {
    prose_pool = sketch.prose_tracked();
    prose_bytes = sketch.program_of(prose_pool).size();
  }
  {
    FILE* f = fopen(outp.c_str(), "wb");
    if (!f || fwrite(wire.data(), 1, wire.size(), f) != wire.size()) { fprintf(stderr, "cannot write %s\n", outp.c_str()); return 1; }
    fclose(f);
  }
  sk::Program P;
  std::string why;
  if (!sk::read(wire, P, why)) { fprintf(stderr, "the program does not read back: %s\n", why.c_str()); return 1; }

  // ---- precision: every gate the program stores is a fact the text states
  uint64_t stated = 0, tier0 = 0, prose_kept = 0;
  for (size_t i = 0; i < P.stored; i++) {
    const sk::PFact& x = P.facts[i];
    tier0 += sk::tier_of(x.s) == 0;
    prose_kept += sk::prose_fact(P, x);
    stated += fidx.count(x.key);
  }

  std::sort(reads.begin(), reads.end(), [](const RRead& a, const RRead& b) { return a.key != b.key ? a.key < b.key : a.off < b.off; });
  std::vector<char> verified(P.stored, 0);
  for (size_t i = 0; i < P.stored; i++) verified[i] = fidx.count(P.facts[i].key) > 0;

  // ---- grammar: no name carries a word class; what a name names (one individual or a kind of thing) is meaning
  uint64_t word_classes = 0, kinds = 0, individuals = 0;
  {
    const uint8_t named = (uint8_t)(sk::T_ENTITY + sk::vocab_code("named"));
    for (uint8_t t : P.types) { word_classes += t == named; kinds += t == sk::kind_type(); individuals += t >= sk::T_ENTITY && t != sk::kind_type(); }
  }

  // ---- order: the stored gates in three other orders, run again
  auto read_off = [](const sk::Program& q) {
    std::vector<uint64_t> v;
    for (size_t i = q.stored; i < q.facts.size(); i++) v.push_back(q.facts[i].key);
    for (auto& c : q.conflicts) {
      const uint64_t a = q.facts[c.first].key, b = q.facts[c.second].key;
      v.push_back(mixh(std::min(a, b) * 0x9E3779B97F4A7C15ULL + std::max(a, b)));
    }
    std::sort(v.begin(), v.end());
    return v;
  };
  const std::vector<uint64_t> want_off = read_off(P);
  uint64_t orders_same = 0;
  double t_orders = 0;
  for (int k = 0; k < 3; k++) {
    sk::Program q = P;
    q.facts.resize(q.stored);
    if (k == 0) std::reverse(q.facts.begin(), q.facts.end());
    else if (k == 1) std::rotate(q.facts.begin(), q.facts.begin() + q.stored / 2, q.facts.end());
    else std::sort(q.facts.begin(), q.facts.end(), [](const sk::PFact& a, const sk::PFact& b) { return mixh(a.key) < mixh(b.key); });
    sk::run_program(q);
    t_orders += q.run_ms;
    orders_same += read_off(q) == want_off && q.failed == P.failed;
  }

  // ---- derived: the facts read off the geometry; those the text also states; each read through stored gates the text states
  const uint64_t derived = P.facts.size() - P.stored;
  uint64_t derived_stated = 0, derived_traced = 0, derived_hedged = 0;
  std::vector<uint64_t> by_def(P.defs.size(), 0);
  uint64_t how[sk::kHows] = {}, how_stated[sk::kHows] = {}, how_hedged[sk::kHows] = {};
  std::vector<char> traced(P.facts.size(), 0);  // a derived fact read through what the text states (each fact it is read through is)
  for (size_t i = P.stored; i < P.facts.size(); i++) {
    const sk::PFact& d = P.facts[i];
    how[d.how % sk::kHows]++;
    if (d.how == sk::D_GEO && d.rule < by_def.size()) by_def[d.rule]++;
    const bool st = fidx.count(d.key);
    derived_stated += st; how_stated[d.how % sk::kHows] += st;
    derived_hedged += d.hedged(); how_hedged[d.how % sk::kHows] += d.hedged();
    // read through stored gates the text states, containments by name (read from the program's own names) and facts derived
    // so before it
    bool ok = d.how == sk::D_NAME || !d.via.empty();
    for (uint32_t g : d.via) ok = ok && ((g < P.stored && verified[g]) || (g >= P.stored && g < i && traced[g]));
    traced[i] = ok;
    derived_traced += ok;
  }
  uint64_t placed[6] = {0, 0, 0, 0, 0, 0};  // none, sphere, point, already given, cycle, too deep
  for (uint8_t x : P.placed) placed[x % 6]++;

  // ---- implied: the gates the writer left to the geometry, each given back by running the program
  uint64_t implied_back = 0;
  for (uint64_t k : sketch.implied_keys()) implied_back += P.by_key.count(k);
  // and nothing else lost: the program with them put back (stored) runs to the same facts and conflicts
  uint64_t lossless_facts = 0, lossless_missing = 0, lossless_extra = 0;
  bool lossless_conflicts = false;
  {
    sk::Program q = P;
    q.facts.resize(q.stored);
    for (uint64_t k : sketch.implied_keys()) {
      auto it = P.by_key.find(k);
      if (it == P.by_key.end()) continue;
      sk::PFact f = P.facts[it->second];
      f.derived = false; f.how = 0; f.rule = 0; f.via.clear(); f.from[0] = f.from[1] = 0;
      q.facts.push_back(std::move(f));
    }
    q.stored = q.facts.size();
    sk::run_program(q);
    std::unordered_set<uint64_t> a, b;
    for (auto& f : P.facts) a.insert(f.key);
    for (auto& f : q.facts) b.insert(f.key);
    lossless_facts = b.size();
    for (uint64_t k : b) lossless_missing += !a.count(k);
    for (uint64_t k : a) lossless_extra += !b.count(k);
    // the first few each way, on stderr, to read
    int shown = 0;
    for (auto& f : q.facts)
      if (!a.count(f.key) && shown++ < 12) fprintf(stderr, "put back, the program lacks: %s (%s)\n", sk::fact_text(q, f).c_str(), f.derived ? sk::kHow[f.how % sk::kHows] : "stored");
    shown = 0;
    for (auto& f : P.facts)
      if (!b.count(f.key) && shown++ < 12) fprintf(stderr, "put back, they lack: %s (%s)\n", sk::fact_text(P, f).c_str(), f.derived ? sk::kHow[f.how % sk::kHows] : "stored");
    auto pairs = [](const sk::Program& x) {
      std::vector<std::pair<uint64_t, uint64_t>> v;
      for (auto& c : x.conflicts) v.push_back({x.facts[c.first].key, x.facts[c.second].key});
      std::sort(v.begin(), v.end());
      return v;
    };
    lossless_conflicts = pairs(P) == pairs(q);
  }

  // ---- recall: the text's distinct facts the program holds, stored or read off its geometry
  uint64_t held_stored = 0, held_run = 0;
  for (auto& f : facts) {
    auto at = P.by_key.find(f.key);
    if (at == P.by_key.end()) continue;
    held_run++;
    held_stored += at->second < P.stored;
  }

  // ---- ask: a sample of the text's entities, in a fixed order of their keys' hashes
  uint64_t asked = 0, found = 0, answers = 0, answers_true = 0, answers_derived = 0, derived_true = 0;
  std::vector<uint32_t> cand(ents.size());
  for (uint32_t i = 0; i < cand.size(); i++) cand[i] = i;
  std::sort(cand.begin(), cand.end(), [&](uint32_t x, uint32_t y) { return mixh(x * 0x9E3779B97F4A7C15ULL + 1) < mixh(y * 0x9E3779B97F4A7C15ULL + 1); });
  if (cand.size() > sample) cand.resize(sample);
  const double t_ask0 = now();
  for (uint32_t ei : cand) {
    const REnt& e = ents[ei];
    std::unordered_set<uint64_t> mine;
    for (uint32_t f : e.facts) mine.insert(facts[f].key);
    asked++;
    const std::string a = sk::ask(P, e.name, 5);
    Parser ps(a);
    const J j = ps.all();
    if (a.find("\"found\":true") == std::string::npos) continue;
    found++;
    for (auto& x : j.at("facts").a) {
      const uint64_t k = strtoull(x.at("id").s.c_str(), nullptr, 16);
      if (x.at("derived").t == 'b') { answers_derived++; derived_true += mine.count(k); continue; }
      answers++;
      answers_true += mine.count(k);
    }
  }
  const double t_ask = now() - t_ask0;

  // ---- path: a sample of the pairs a fact of the text links
  uint64_t pairs = 0, p_asked = 0, p_found = 0, p_one = 0;
  std::vector<uint32_t> pc;
  for (uint32_t i = 0; i < facts.size(); i++) if (facts[i].ne >= 2) { pairs++; pc.push_back(i); }
  std::sort(pc.begin(), pc.end(), [&](uint32_t x, uint32_t y) { return mixh(facts[x].key) < mixh(facts[y].key); });
  if (pc.size() > sample) pc.resize(sample);
  for (uint32_t fi : pc) {
    p_asked++;
    const std::string r = sk::path(P, ents[ents_of[facts[fi].e0]].name, ents[ents_of[facts[fi].e0 + 1]].name);
    if (r.find("\"found\":true") == std::string::npos) continue;
    p_found++;
    if (r.find("\"hops\":1,") != std::string::npos) p_one++;
  }

  // ---- report
  std::string defs;
  for (size_t i = 0; i < P.defs.size(); i++) defs += std::string(i ? "," : "") + "{\"gate\":\"" + sk::vocab(P.defs[i].rel) + "\",\"gives\":\"" + sk::vocab(P.defs[i].conc) + "\",\"derived\":" + std::to_string(by_def[i]) + "}";
  std::string js = "{\"pages\":" + std::to_string(pages.size()) + ",\"documents\":" + std::to_string(docs) + ",\"parts\":" + std::to_string(parts) +
                   ",\"text_bytes\":" + std::to_string(text) + ",\"statements_read\":" + std::to_string(statements) +
                   ",\"distinct_facts\":" + std::to_string(facts.size()) + ",\"entities\":" + std::to_string(ents.size()) + ",\"prose_facts_read\":" + std::to_string(prose_read) +
                   ",\"program\":{\"bytes\":" + std::to_string(wire.size()) + ",\"gates\":" + std::to_string(P.stored) + ",\"relations_and_figures\":" + std::to_string(tier0) +
                   ",\"prose_gates\":" + std::to_string(prose_kept) + ",\"digest\":\"" + sk::hexs(P.digest) + "\",\"summary\":" + sk::summary_json(P) + "}" +
                   ",\"precision\":{\"gates\":" + std::to_string(P.stored) + ",\"stated_in_text\":" + std::to_string(stated) + "}" +
                   ",\"grammar\":{\"names\":" + std::to_string(P.names.size()) + ",\"with_a_word_class\":" + std::to_string(word_classes) + ",\"kinds\":" + std::to_string(kinds) + ",\"individuals\":" + std::to_string(individuals) + "}" +
                   ",\"geometry\":{\"region\":" + std::to_string(placed[1]) + ",\"mark\":" + std::to_string(placed[2]) + ",\"already\":" + std::to_string(placed[3]) +
                   ",\"cycle\":" + std::to_string(placed[4]) + ",\"too_deep\":" + std::to_string(placed[5]) + ",\"past_bounds\":" + std::to_string(P.geo.unplaced) +
                   ",\"conformal_tests\":" + std::to_string(P.tests) + ",\"conformal_failed\":" + std::to_string(P.failed) + ",\"conflicts\":" + std::to_string(P.conflicts.size()) + "}" +
                   ",\"order\":{\"orders\":3,\"same\":" + std::to_string(orders_same) + ",\"facts_and_conflicts\":" + std::to_string(want_off.size()) + "}" +
                   ",\"derived\":{\"facts\":" + std::to_string(derived) + ",\"stated_in_text\":" + std::to_string(derived_stated) + ",\"hedged\":" + std::to_string(derived_hedged) +
                   ",\"through_stated_gates\":" + std::to_string(derived_traced) + ",\"by_gate\":[" + defs + "]" +
                   ",\"by_geometry\":{\"facts\":" + std::to_string(how[0]) + ",\"stated_in_text\":" + std::to_string(how_stated[0]) + ",\"hedged\":" + std::to_string(how_hedged[0]) + "}" +
                   ",\"by_name\":{\"facts\":" + std::to_string(how[1]) + ",\"stated_in_text\":" + std::to_string(how_stated[1]) + "}" +
                   ",\"some\":{\"facts\":" + std::to_string(how[2]) + ",\"hedged\":" + std::to_string(how_hedged[2]) + "}" +
                   ",\"some_object\":{\"facts\":" + std::to_string(how[3]) + ",\"hedged\":" + std::to_string(how_hedged[3]) + "}" +
                   ",\"flat\":{\"facts\":" + std::to_string(how[4]) + ",\"stated_in_text\":" + std::to_string(how_stated[4]) + ",\"hedged\":" + std::to_string(how_hedged[4]) +
                   ",\"denials\":" + std::to_string(P.flats.size()) + "}" +
                   ",\"relation_denial\":{\"facts\":" + std::to_string(how[sk::D_RDEN]) + ",\"stated_in_text\":" + std::to_string(how_stated[sk::D_RDEN]) +
                   ",\"hedged\":" + std::to_string(how_hedged[sk::D_RDEN]) + ",\"denials\":" + std::to_string(P.rdens.size()) + "}" +
                   ",\"reversed\":{\"facts\":" + std::to_string(how[sk::D_REV]) + ",\"stated_in_text\":" + std::to_string(how_stated[sk::D_REV]) +
                   ",\"hedged\":" + std::to_string(how_hedged[sk::D_REV]) + "}}" +
                   ",\"implied\":{\"left_out\":" + std::to_string(sketch.implied()) + ",\"given_back\":" + std::to_string(implied_back) + ",\"put_back_facts\":" +
                   std::to_string(lossless_facts) + ",\"put_back_missing\":" + std::to_string(lossless_missing) + ",\"put_back_extra\":" + std::to_string(lossless_extra) +
                   ",\"put_back_same_conflicts\":" + (lossless_conflicts ? "true" : "false") + "}" +
                   ",\"recall\":{\"distinct\":" + std::to_string(facts.size()) + ",\"stored\":" + std::to_string(held_stored) + ",\"after_run\":" + std::to_string(held_run) + "}" +
                   ",\"ask\":{\"asked\":" + std::to_string(asked) + ",\"found\":" + std::to_string(found) + ",\"answers\":" + std::to_string(answers) +
                   ",\"answers_stated_about_it\":" + std::to_string(answers_true) + ",\"answers_derived\":" + std::to_string(answers_derived) +
                   ",\"derived_stated_about_it\":" + std::to_string(derived_true) + "}" +
                   ",\"path\":{\"pairs\":" + std::to_string(pairs) + ",\"asked\":" + std::to_string(p_asked) + ",\"connected\":" + std::to_string(p_found) + ",\"one_hop\":" + std::to_string(p_one) + "}" +
                   ",\"same_gates\":{\"gates\":" + std::to_string(same_gates) + ",\"bytes\":" + std::to_string(same_bytes) + "}" +
                   ",\"prose_pool\":{\"gates\":" + std::to_string(prose_pool) + ",\"bytes\":" + std::to_string(prose_bytes) + "}" +
                   ",\"seconds\":{\"stream\":" + qnum(t_stream) + ",\"ask\":" + qnum(t_ask) + ",\"all\":" + qnum(now() - t0) + "},\"peak_rss_mb\":" + std::to_string(rss_mb()) + "}";
  printf("%s\n", js.c_str());
  if (!jsonp.empty()) { FILE* f = fopen(jsonp.c_str(), "wb"); if (f) { fputs(js.c_str(), f); fputc('\n', f); fclose(f); } }

  printf("\n## %s bytes of text (%s documents) -> %s-byte program (1/%.1f), %s gates\n\n", qcommas(text).c_str(), qcommas(docs).c_str(), qcommas(wire.size()).c_str(),
         (double)text / (double)std::max<size_t>(1, wire.size()), qcommas(P.stored).c_str());
  printf("Stored: %s gates, %s of them relations or figures, %s from the prose reader, %s relation gates. The text: %s statements read, %s distinct facts, %s entities.\n\n",
         qcommas(P.stored).c_str(), qcommas(tier0).c_str(), qcommas(prose_kept).c_str(), qcommas(P.rows).c_str(), qcommas(statements).c_str(), qcommas(facts.size()).c_str(),
         qcommas(ents.size()).c_str());
  printf("Precision: %s of %s gates are facts the text states.\n\n", qcommas(stated).c_str(), qcommas(P.stored).c_str());
  printf("Bytes: every prose gate the pool holds (%s, the first of the writer's order) in a program of %s bytes (1/%.1f of the text)",
         qcommas(prose_pool).c_str(), qcommas(prose_bytes).c_str(), (double)text / (double)std::max<size_t>(1, prose_bytes));
  if (same_gates) printf("; the first %s gates in %s bytes", qcommas(same_gates).c_str(), qcommas(same_bytes).c_str());
  printf(".\n\n");
  printf("Grammar: %s of %s names carry a word class. What they name: %s individuals, %s kinds of thing.\n\n", qcommas(word_classes).c_str(),
         qcommas(P.names.size()).c_str(), qcommas(individuals).c_str(), qcommas(kinds).c_str());
  uint64_t own_spheres = 0, meet_spheres = 0, points = 0, deepest = 0, largest = 0;
  for (int sp = 1; sp < sk::SP_N; sp++) {
    points += P.geo.marks[sp].size();
    for (auto& nd : P.geo.nodes[sp]) {
      (nd.meet ? meet_spheres : own_spheres)++;
      deepest = std::max<uint64_t>(deepest, nd.h);
      largest = std::max<uint64_t>(largest, (uint64_t)nd.r);
    }
  }
  printf("Geometry (run in %.1f ms): %s spheres of their own, %s meet spheres, %s points, the largest radius %s (%s levels of spheres of their own held); %s gates placed spheres, %s points, "
         "%s already given by another path, %s refused as cycles, %s too deep, %s placements past the bounds; "
         "%s conformal inner products, %s failed; %s negated gates contradicted.\n\n",
         P.run_ms, qcommas(own_spheres).c_str(), qcommas(meet_spheres).c_str(), qcommas(points).c_str(), qcommas(largest).c_str(),
         qcommas(deepest).c_str(), qcommas(placed[1]).c_str(), qcommas(placed[2]).c_str(), qcommas(placed[3]).c_str(), qcommas(placed[4]).c_str(), qcommas(placed[5]).c_str(),
         qcommas(P.geo.unplaced).c_str(), qcommas(P.tests).c_str(), qcommas(P.failed).c_str(), qcommas(P.conflicts.size()).c_str());
  printf("Overlap: %s lenses around what concepts share; of their pairs of meet spheres, tested by the inner product, %s cross (concepts neither of which lies in "
         "the other: some of each is the other), %s nest (one lies in the other), %s do neither as they should; %s lenses built nested instead.\n\n",
         qcommas(P.geo.lenses).c_str(), qcommas(P.geo.lens_cross).c_str(), qcommas(P.geo.lens_nest).c_str(), qcommas(P.geo.lens_miss).c_str(), qcommas(P.geo.lens_nested).c_str());
  printf("Order: the stored gates in 3 other orders, run again (%.1f ms in all): %s of 3 give the same %s facts and conflicts.\n\n", t_orders, qcommas(orders_same).c_str(),
         qcommas(want_off.size()).c_str());
  printf("Derived: %s facts (x%.3f), %s hedged; %s of them the text also states; %s read through stored gates the text states (and containments by name). "
         "%s read off the geometry (%s of them the text also states); %s kinds in the kind their name narrows (%s of them the text also states); "
         "%s what some of a concept does or is (%s hedged); %s what is done to some of a concept (%s hedged); %s denials read off %s flats (%s of them the text "
         "also states, %s hedged); %s read off %s denials of relations (%s of them the text also states, %s hedged); %s gates reversed (%s of them the text "
         "also states).\n\n",
         qcommas(derived).c_str(), P.stored ? (double)P.facts.size() / (double)P.stored : 0.0, qcommas(derived_hedged).c_str(), qcommas(derived_stated).c_str(), qcommas(derived_traced).c_str(),
         qcommas(how[0]).c_str(), qcommas(how_stated[0]).c_str(), qcommas(how[1]).c_str(), qcommas(how_stated[1]).c_str(), qcommas(how[2]).c_str(), qcommas(how_hedged[2]).c_str(),
         qcommas(how[3]).c_str(), qcommas(how_hedged[3]).c_str(), qcommas(how[4]).c_str(), qcommas(P.flats.size()).c_str(), qcommas(how_stated[4]).c_str(), qcommas(how_hedged[4]).c_str(),
         qcommas(how[sk::D_RDEN]).c_str(), qcommas(P.rdens.size()).c_str(), qcommas(how_stated[sk::D_RDEN]).c_str(), qcommas(how_hedged[sk::D_RDEN]).c_str(),
         qcommas(how[sk::D_REV]).c_str(), qcommas(how_stated[sk::D_REV]).c_str());
  printf("| read off the geometry through a gate of | gives | derived |\n|---|---|---|\n");
  for (size_t i = 0; i < P.defs.size(); i++) printf("| %s | %s | %s |\n", sk::vocab(P.defs[i].rel), sk::vocab(P.defs[i].conc), qcommas(by_def[i]).c_str());
  printf("\nImplied: the writer left %s gates to the geometry and the names; running the program gives back %s. Put back, they run to %s facts: %s the program lacks, %s it has that they do not; the conflicts %s.\n\n",
         qcommas(sketch.implied()).c_str(), qcommas(implied_back).c_str(), qcommas(lossless_facts).c_str(), qcommas(lossless_missing).c_str(), qcommas(lossless_extra).c_str(),
         lossless_conflicts ? "the same" : "differ");
  printf("Recall: of the text's %s distinct facts the program stores %s (%s) and holds %s after running (%s).\n\n", qcommas(facts.size()).c_str(), qcommas(held_stored).c_str(),
         qpct(held_stored, facts.size()).c_str(), qcommas(held_run).c_str(), qpct(held_run, facts.size()).c_str());
  printf("Ask (%s entities of the text): found %s (%s); %s stored answers, %s of them stated about the entity; %s derived answers, %s of them also stated about it.\n\n",
         qcommas(asked).c_str(), qcommas(found).c_str(), qpct(found, asked).c_str(), qcommas(answers).c_str(), qcommas(answers_true).c_str(), qcommas(answers_derived).c_str(),
         qcommas(derived_true).c_str());
  printf("Path (%s pairs a fact links): connected %s (%s), in one hop %s.\n\n", qcommas(p_asked).c_str(), qcommas(p_found).c_str(), qpct(p_found, p_asked).c_str(), qcommas(p_one).c_str());
  printf("stream %.1f s, ask %.1f s, all %.1f s, peak RSS %zu MB\n", t_stream, t_ask, now() - t0, rss_mb());
  if (!samplesp.empty() && nsamples) {
    // N stored prose gates and N derived facts, in a fixed order of their keys' hashes, each with the sentence(s) it was read
    // from (a derived fact: the gates it was read through). The pages are streamed again (nothing analysed) to cut the spans.
    std::vector<uint32_t> ps, ds;
    for (uint32_t i = 0; i < P.stored; i++) if (sk::prose_fact(P, P.facts[i])) ps.push_back(i);
    std::vector<uint32_t> dh[sk::kHows];  // derived, by how
    for (uint32_t i = (uint32_t)P.stored; i < P.facts.size(); i++) dh[P.facts[i].how % sk::kHows].push_back(i);
    auto order = [&](std::vector<uint32_t>& v) {
      std::sort(v.begin(), v.end(), [&](uint32_t x, uint32_t y) { return mixh(P.facts[x].key ^ 0x5bd1e995) < mixh(P.facts[y].key ^ 0x5bd1e995); });
      if (v.size() > nsamples) v.resize(nsamples);
    };
    order(ps);
    for (auto& v : dh) { order(v); ds.insert(ds.end(), v.begin(), v.end()); }
    // where the tool read a fact first (the program does not say)
    auto first_read = [&](uint64_t key) -> const RRead* {
      auto it = std::lower_bound(reads.begin(), reads.end(), key, [](const RRead& r, uint64_t k) { return r.key < k; });
      return it != reads.end() && it->key == key ? &*it : nullptr;
    };
    std::map<uint64_t, std::pair<uint32_t, std::string>> want;  // offset -> (length, words)
    auto need = [&](uint32_t f) { if (f < P.stored) if (const RRead* r = first_read(P.facts[f].key)) want[r->off] = {r->len, std::string()}; };
    for (uint32_t f : ps) need(f);
    for (uint32_t f : ds) for (uint32_t g : P.facts[f].via) need(g);
    stream::Options o2 = so;
    o2.skip = [](const std::string&, const std::string&) { return true; };
    uint64_t at2 = 0;
    stream::Ingest in2(o2, [&](const stream::Part& x) {
      for (auto it = want.lower_bound(at2); it != want.end() && it->first < at2 + x.text.size(); ++it)
        it->second.second = x.text.substr((size_t)(it->first - at2), it->second.first);
      at2 += x.text.size();
    });
    for (const std::string& path : pages) {
      FILE* f = fopen(path.c_str(), "rb");
      if (!f) continue;
      stream::Rows rd;
      rd.on_begin = [&](long long i) { in2.begin("rows/" + std::to_string(i)); };
      rd.on_text = [&](const char* q, size_t k) { in2.feed(q, k); };
      rd.on_end = [&](long long, const std::string& m) { in2.end(m); };
      char b[65536];
      size_t k;
      while ((k = fread(b, 1, sizeof b, f)) > 0) rd.feed(b, k);
      fclose(f);
      rd.finish();
    }
    in2.finish();
    auto words = [&](uint32_t f) {
      const RRead* r = first_read(P.facts[f].key);
      std::string w = r ? want[r->off].second : std::string();
      for (char& c : w) if (c == '\n' || c == '|') c = ' ';
      return w;
    };
    std::string md = "# Stored prose gates (" + std::to_string(ps.size()) + " of " + std::to_string(P.rows) + " relation gates)\n\n| # | gate | sentence |\n|---|---|---|\n";
    for (size_t i = 0; i < ps.size(); i++) md += "| " + std::to_string(i + 1) + " | " + sk::render(P.names, P.facts[ps[i]].s) + " | " + words(ps[i]) + " |\n";
    md += "\n# Derived facts (" + std::to_string(ds.size()) + " of " + std::to_string(derived) + ": up to " + std::to_string(nsamples) +
          " each read off the geometry, by name, of some of a concept, done to some of a concept, and off a flat)\n\n| # | how | derived | read through |\n|---|---|---|---|\n";
    for (size_t i = 0; i < ds.size(); i++) {
      const sk::PFact& d = P.facts[ds[i]];
      std::string via;
      for (uint32_t g : d.via) via += (via.empty() ? "" : "<br>") + sk::fact_text(P, P.facts[g]) + ": " + (g < P.stored ? words(g) : P.facts[g].how == sk::D_NAME ? std::string("(by name)") : std::string("(derived)"));
      md += "| " + std::to_string(i + 1) + " | " + sk::kHow[d.how % sk::kHows] + " | " + sk::fact_text(P, d) + " | " + via + " |\n";
    }
    FILE* f = fopen(samplesp.c_str(), "wb");
    if (f) { fputs(md.c_str(), f); fclose(f); }
  }
  return 0;
}
