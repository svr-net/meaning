// The answer quality of a 1/1000 meaning program: what a program the size of a thousandth of its text still answers, measured
// against every fact the text states.
//   build/quality --out PROGRAM.synprog [--json FILE] [--sample N] [--max-segment N] [--batch N] PAGE.json...
// Each PAGE is a datasets-server answer (FineWeb-Edu's /rows or /filter, as make fineweb-xl-cache writes them), each row's text
// a document "rows/<row_idx>", as `meaning-cli sketch build --rows` reads them. One streaming pass (64 KiB at a time, parts
// analysed in parallel; no document held whole) feeds two sinks with the same parts and records:
//   - the program: sk::Sketch with its default options (1/1000 of the text), the code `meaning-cli sketch build --rows` runs,
//     so the program written to --out is that command's program for the same pages, byte for byte (its digest is printed);
//   - the reference: every statement the program would read, by the same fact identity (sk::st_key over the names' keys),
//     counted exactly, with the entities it names, and where each was read (the SHA-1 of the text the session read, the offset,
//     length and line).
// Then the program is read back (sk::read) and compared with the reference:
//   precision   every fact the program holds: does the text state it, and how close is its support to the exact count;
//   provenance  every fact's source (part SHA-1, offset, length, line): is that statement read there;
//   recall      the text's distinct facts, by how many times each is stated: how many the program holds (and the share of all
//               statements they account for); and how many of the K most stated facts it holds (K its fact count);
//   ask         for a sample of entities (--sample per band, by how many statements name them): sk::ask(program, name, 5), as
//               `meaning-cli ask` answers it: is the entity answered, is its first answer one of the entity's most stated facts,
//               are its answers facts the text states about it, and how many of the entity's 5 most stated facts it gives;
//   path        for a sample of entity pairs a statement links (by how often it is stated): sk::path(program, a, b): are they
//               connected, and in one hop.
// Prints a JSON summary (and writes it to --json) and Markdown tables. The reference is held in memory: about 150 bytes for
// each distinct fact and 24 for each statement read (this is a measuring tool, not part of the store).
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
struct RFact { uint64_t key = 0; uint32_t n = 0, e0 = 0; uint8_t ne = 0; };  // its entities: ents_of[e0 .. e0 + ne)
struct REnt { std::string name; uint64_t occ = 0; std::vector<uint32_t> facts; };
struct RRead { uint64_t key = 0, off = 0; uint32_t len = 0, line = 0; };  // off: in the session's text (the program's source)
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
  size_t sample = 2000, nsamples = 0;
  stream::Options so;
  std::vector<std::string> pages;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    const bool more = i + 1 < argc;
    if (a == "--out" && more) outp = argv[++i];
    else if (a == "--json" && more) jsonp = argv[++i];
    else if (a == "--sample" && more) sample = (size_t)atoll(argv[++i]);
    else if (a == "--samples" && i + 2 < argc) { samplesp = argv[++i]; nsamples = (size_t)atoll(argv[++i]); }
    else if (a == "--max-segment" && more) so.max_segment = (size_t)atoll(argv[++i]);
    else if (a == "--batch" && more) so.batch = (size_t)atoll(argv[++i]);
    else pages.push_back(a);
  }
  if (outp.empty() || pages.empty()) {
    fprintf(stderr, "usage: quality --out PROGRAM.synprog [--json FILE] [--sample N] [--samples FILE N] [--max-segment N] [--batch N] PAGE.json...\n");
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
  uint64_t statements = 0, occurrences = 0, parts = 0, text = 0, docs = 0, prose_read = 0;
  stream::Sha1 session;

  stream::Ingest in(
      so,
      [&](const stream::Part& p) {
        sketch.add_part(p);
        parts++;
        const uint64_t at = text;
        text += p.text.size();
        session.update(p.text.data(), p.text.size());
        sk::NameTab n;
        auto one = [&](const sk::St& st, uint64_t off, uint32_t len, uint32_t line) {
          const uint64_t k = sk::st_key(st, [&](uint32_t ref) { return sk::name_key(n.v[ref].first, n.v[ref].second); });
          occurrences++;
          reads.push_back({k, at + off, len, line ? (uint32_t)(p.base_line + line - 1) : 0});
          auto it = fidx.find(k);
          uint32_t fi;
          if (it != fidx.end()) {
            fi = it->second;
            facts[fi].n++;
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
            f.key = k; f.n = 1; f.e0 = (uint32_t)ents_of.size(); f.ne = (uint8_t)std::min<size_t>(es.size(), 255);
            for (size_t j = 0; j < f.ne; j++) { ents_of.push_back(es[j]); ents[es[j]].facts.push_back(fi); }
            facts.push_back(f);
          }
          for (uint32_t j = 0; j < facts[fi].ne; j++) ents[ents_of[facts[fi].e0 + j]].occ++;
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
  {
    FILE* f = fopen(outp.c_str(), "wb");
    if (!f || fwrite(wire.data(), 1, wire.size(), f) != wire.size()) { fprintf(stderr, "cannot write %s\n", outp.c_str()); return 1; }
    fclose(f);
  }
  sk::Program P;
  std::string why;
  if (!sk::read(wire, P, why)) { fprintf(stderr, "the program does not read back: %s\n", why.c_str()); return 1; }

  // ---- precision and support: every fact the program holds
  uint64_t stated = 0, sup_exact = 0, sup_10 = 0, sup_2x = 0, sup_over = 0;
  std::vector<double> ratios;
  uint64_t tier0 = 0, prose_kept = 0;
  for (size_t i = 0; i < P.stored; i++) {
    const sk::PFact& x = P.facts[i];
    tier0 += sk::tier_of(x.s) == 0;
    prose_kept += sk::prose_fact(P, x);
    auto it = fidx.find(x.key);
    if (it == fidx.end()) continue;
    stated++;
    const double pc = (double)sk::count_of(x.amp), tc = (double)facts[it->second].n;
    const double q = pc / tc;
    ratios.push_back(q);
    if (pc == tc) sup_exact++;
    if (q >= 0.9 && q <= 1.1) sup_10++;
    if (q >= 0.5 && q <= 2.0) sup_2x++;
    if (pc > tc) sup_over++;
  }
  std::sort(ratios.begin(), ratios.end());
  const double sup_median = ratios.empty() ? 0 : ratios[ratios.size() / 2];

  // ---- provenance: every fact's source is a part where that statement is read, at its offset, length and line
  // (the program's source is this session: its SHA-1 and length are the session's)
  std::sort(reads.begin(), reads.end(), [](const RRead& a, const RRead& b) { return a.key != b.key ? a.key < b.key : a.off < b.off; });
  const std::string session_sha1 = sk::unhex(session.hex());
  uint64_t prov_ok = 0, src_ok = 0;
  for (size_t i = 0; i < P.stored; i++) {
    const sk::PFact& x = P.facts[i];
    if (P.srcs[x.src].sha1 != session_sha1 || P.srcs[x.src].bytes != text) continue;
    src_ok++;
    auto it = std::lower_bound(reads.begin(), reads.end(), x.key, [](const RRead& r, uint64_t k) { return r.key < k; });
    for (; it != reads.end() && it->key == x.key; ++it)
      if (it->off == x.off && it->len == x.len && (x.wit.empty() || it->line == x.line)) { prov_ok++; break; }  // a row's fact keeps no line
  }

  // ---- derived: the facts running the program's rule circuits gave; those the text also states, and what each rule gave
  uint64_t derived = P.facts.size() - P.stored, derived_stated = 0;
  std::vector<uint64_t> by_rule(P.rules.size(), 0);
  for (size_t i = P.stored; i < P.facts.size(); i++) {
    by_rule[P.facts[i].rule]++;
    auto it = fidx.find(P.facts[i].key);
    if (it != fidx.end()) { derived_stated++; }
  }

  // ---- recall by how many times a fact is stated
  struct Band { const char* name; uint64_t lo, hi; uint64_t distinct = 0, kept = 0, occ = 0, kept_occ = 0; };
  std::vector<Band> fb = {{"1", 1, 1}, {"2", 2, 2}, {"3-4", 3, 4}, {"5-9", 5, 9}, {"10-99", 10, 99}, {"100+", 100, UINT64_MAX}};
  uint64_t kept_all = 0, kept_occ_all = 0, kept_run = 0;
  for (auto& f : facts) {
    auto at = P.by_key.find(f.key);
    kept_run += at != P.by_key.end();
    const bool kept = at != P.by_key.end() && at->second < P.stored;  // stored (a fact the run gives back is counted in kept_run)
    for (auto& b : fb)
      if (f.n >= b.lo && f.n <= b.hi) { b.distinct++; b.occ += f.n; if (kept) { b.kept++; b.kept_occ += f.n; } }
    if (kept) { kept_all++; kept_occ_all += f.n; }
  }
  // the K most stated (K = the program's facts): those stated more often than the K-th most stated fact
  std::vector<uint32_t> counts;
  counts.reserve(facts.size());
  for (auto& f : facts) counts.push_back(f.n);
  const size_t K = P.stored;
  uint32_t kth = 0;
  if (K && K <= counts.size()) { std::nth_element(counts.begin(), counts.begin() + (K - 1), counts.end(), std::greater<uint32_t>()); kth = counts[K - 1]; }
  uint64_t above = 0, above_kept = 0;
  auto stored_key = [&](uint64_t k) { auto at = P.by_key.find(k); return at != P.by_key.end() && at->second < P.stored; };
  for (auto& f : facts) if (f.n > kth) { above++; if (stored_key(f.key)) above_kept++; }

  // ---- ask: a sample of entities in each band of how many statements name them
  struct EBand { const char* name; uint64_t lo, hi; uint64_t pop = 0, occ = 0, asked = 0, answered = 0, top1 = 0, ans = 0, ans_true = 0, derived = 0;
                 double r5 = 0, cover = 0, cover_occ = 0; };
  std::vector<EBand> eb = {{"1", 1, 1}, {"2-4", 2, 4}, {"5-19", 5, 19}, {"20-99", 20, 99}, {"100+", 100, UINT64_MAX}};
  std::vector<std::vector<uint32_t>> cand(eb.size());
  for (uint32_t i = 0; i < ents.size(); i++)
    for (size_t b = 0; b < eb.size(); b++)
      if (ents[i].occ >= eb[b].lo && ents[i].occ <= eb[b].hi) { eb[b].pop++; eb[b].occ += ents[i].occ; cand[b].push_back(i); }
  const double t_ask0 = now();
  for (size_t b = 0; b < eb.size(); b++) {
    auto& c = cand[b];
    std::sort(c.begin(), c.end(), [&](uint32_t x, uint32_t y) { return mixh(x * 0x9E3779B97F4A7C15ULL + 1) < mixh(y * 0x9E3779B97F4A7C15ULL + 1); });
    if (c.size() > sample) c.resize(sample);
    for (uint32_t ei : c) {
      const REnt& e = ents[ei];
      // the entity's facts, most stated first
      std::vector<uint32_t> fs = e.facts;
      std::sort(fs.begin(), fs.end(), [&](uint32_t x, uint32_t y) { return facts[x].n != facts[y].n ? facts[x].n > facts[y].n : x < y; });
      const uint32_t top = facts[fs[0]].n;
      const uint32_t c5 = facts[fs[std::min<size_t>(fs.size(), 5) - 1]].n;  // the 5th most stated's count (ties count as top 5)
      std::unordered_map<uint64_t, uint32_t> mine;  // the entity's facts: key -> count
      uint64_t kept = 0, kept_occ = 0, all_occ = 0;
      for (uint32_t f : fs) { mine[facts[f].key] = facts[f].n; all_occ += facts[f].n; if (stored_key(facts[f].key)) { kept++; kept_occ += facts[f].n; } }
      eb[b].cover += (double)kept / (double)fs.size();
      eb[b].cover_occ += (double)kept_occ / (double)all_occ;
      eb[b].asked++;
      const std::string a = sk::ask(P, e.name, 5);
      Parser ps(a);
      const J j = ps.all();
      const auto& fa = j.at("facts").a;
      if (a.find("\"found\":true") == std::string::npos || fa.empty()) continue;
      eb[b].answered++;
      size_t hit5 = 0;
      for (size_t i = 0; i < fa.size(); i++) {
        if (fa[i].at("derived").t == 'b') { eb[b].derived++; continue; }
        const uint64_t k = strtoull(fa[i].at("id").s.c_str(), nullptr, 16);
        auto m = mine.find(k);
        eb[b].ans++;
        if (m == mine.end()) continue;
        eb[b].ans_true++;
        if (i == 0 && m->second == top) eb[b].top1++;
        if (m->second >= c5) hit5++;
      }
      eb[b].r5 += (double)std::min<size_t>(hit5, 5) / (double)std::min<size_t>(fs.size(), 5);
    }
  }
  const double t_ask = now() - t_ask0;

  // ---- path: a sample of entity pairs a statement links, by how many times it is stated
  struct PBand { const char* name; uint64_t lo, hi; uint64_t pop = 0, asked = 0, found = 0, one = 0; };
  std::vector<PBand> pb = {{"1", 1, 1}, {"2-4", 2, 4}, {"5+", 5, UINT64_MAX}};
  std::vector<std::vector<uint32_t>> pc(pb.size());
  for (uint32_t i = 0; i < facts.size(); i++) {
    if (facts[i].ne < 2) continue;
    for (size_t b = 0; b < pb.size(); b++) if (facts[i].n >= pb[b].lo && facts[i].n <= pb[b].hi) { pb[b].pop++; pc[b].push_back(i); }
  }
  for (size_t b = 0; b < pb.size(); b++) {
    auto& c = pc[b];
    std::sort(c.begin(), c.end(), [&](uint32_t x, uint32_t y) { return mixh(facts[x].key) < mixh(facts[y].key); });
    if (c.size() > sample) c.resize(sample);
    for (uint32_t fi : c) {
      const std::string& A = ents[ents_of[facts[fi].e0]].name;
      const std::string& B = ents[ents_of[facts[fi].e0 + 1]].name;
      pb[b].asked++;
      const std::string r = sk::path(P, A, B);
      if (r.find("\"found\":true") == std::string::npos) continue;
      pb[b].found++;
      if (r.find("\"hops\":1,") != std::string::npos) pb[b].one++;
    }
  }

  // ---- report
  uint64_t occ_all = 0;
  for (auto& f : facts) occ_all += f.n;
  std::string js = "{\"pages\":" + std::to_string(pages.size()) + ",\"documents\":" + std::to_string(docs) + ",\"parts\":" + std::to_string(parts) +
                   ",\"text_bytes\":" + std::to_string(text) + ",\"statements_read\":" + std::to_string(statements) +
                   ",\"fact_statements\":" + std::to_string(occurrences) + ",\"distinct_facts\":" + std::to_string(facts.size()) +
                   ",\"entities\":" + std::to_string(ents.size()) + ",\"program\":{\"bytes\":" + std::to_string(wire.size()) +
                   ",\"facts\":" + std::to_string(P.stored) + ",\"relations_and_figures\":" + std::to_string(tier0) + ",\"prose_facts\":" + std::to_string(prose_kept) +
                   ",\"derived\":" + std::to_string(derived) + ",\"derived_stated_in_text\":" + std::to_string(derived_stated) +
                   ",\"digest\":\"" + sk::hexs(P.digest) + "\",\"summary\":" + sk::summary_json(P) + "}" + ",\"prose_facts_read\":" + std::to_string(prose_read) +
                   ",\"precision\":{\"facts\":" + std::to_string(P.stored) + ",\"stated_in_text\":" + std::to_string(stated) +
                   ",\"support_exact\":" + std::to_string(sup_exact) + ",\"support_within_10pct\":" + std::to_string(sup_10) +
                   ",\"support_within_2x\":" + std::to_string(sup_2x) + ",\"support_over\":" + std::to_string(sup_over) + ",\"support_median_ratio\":" + qnum(sup_median) +
                   ",\"source_sha1_verified\":" + std::to_string(src_ok) + ",\"provenance_verified\":" + std::to_string(prov_ok) + "}" + ",\"recall\":{\"distinct\":" + std::to_string(facts.size()) +
                   ",\"kept\":" + std::to_string(kept_all) + ",\"kept_after_run\":" + std::to_string(kept_run) + ",\"statements\":" + std::to_string(occ_all) + ",\"kept_statements\":" + std::to_string(kept_occ_all) +
                   ",\"kth_count\":" + std::to_string(kth) + ",\"above_kth\":" + std::to_string(above) + ",\"above_kth_kept\":" + std::to_string(above_kept) + ",\"bands\":[";
  for (size_t i = 0; i < fb.size(); i++)
    js += std::string(i ? "," : "") + "{\"stated\":\"" + fb[i].name + "\",\"distinct\":" + std::to_string(fb[i].distinct) + ",\"kept\":" + std::to_string(fb[i].kept) +
          ",\"statements\":" + std::to_string(fb[i].occ) + ",\"kept_statements\":" + std::to_string(fb[i].kept_occ) + "}";
  js += "]},\"ask\":[";
  for (size_t i = 0; i < eb.size(); i++)
    js += std::string(i ? "," : "") + "{\"named\":\"" + eb[i].name + "\",\"entities\":" + std::to_string(eb[i].pop) + ",\"statements\":" + std::to_string(eb[i].occ) +
          ",\"asked\":" + std::to_string(eb[i].asked) + ",\"answered\":" + std::to_string(eb[i].answered) + ",\"top1\":" + std::to_string(eb[i].top1) +
          ",\"answers\":" + std::to_string(eb[i].ans) + ",\"answers_true\":" + std::to_string(eb[i].ans_true) + ",\"answers_derived\":" + std::to_string(eb[i].derived) + ",\"recall5\":" + qnum(eb[i].asked ? eb[i].r5 / eb[i].asked : 0) +
          ",\"coverage\":" + qnum(eb[i].asked ? eb[i].cover / eb[i].asked : 0) + ",\"coverage_statements\":" + qnum(eb[i].asked ? eb[i].cover_occ / eb[i].asked : 0) + "}";
  js += "],\"path\":[";
  for (size_t i = 0; i < pb.size(); i++)
    js += std::string(i ? "," : "") + "{\"stated\":\"" + pb[i].name + "\",\"pairs\":" + std::to_string(pb[i].pop) + ",\"asked\":" + std::to_string(pb[i].asked) +
          ",\"found\":" + std::to_string(pb[i].found) + ",\"one_hop\":" + std::to_string(pb[i].one) + "}";
  js += "],\"seconds\":{\"stream\":" + qnum(t_stream) + ",\"ask\":" + qnum(t_ask) + ",\"all\":" + qnum(now() - t0) + "},\"peak_rss_mb\":" + std::to_string(rss_mb()) + "}";
  printf("%s\n", js.c_str());
  if (!jsonp.empty()) { FILE* f = fopen(jsonp.c_str(), "wb"); if (f) { fputs(js.c_str(), f); fputc('\n', f); fclose(f); } }

  printf("\n## %s bytes of text (%s documents) -> %s-byte program (1/%.1f), %s facts\n\n", qcommas(text).c_str(), qcommas(docs).c_str(), qcommas(wire.size()).c_str(),
         (double)text / (double)std::max<size_t>(1, wire.size()), qcommas(P.stored).c_str());
  printf("Stored: %s facts, %s of them relations or figures (%s), %s from the prose reader; %s as template rows. Running the program's %zu rule circuits "
         "(%s circuit runs, %.0f ms) derived %s more (x%.2f); %s of those the text also states.\n\n",
         qcommas(P.stored).c_str(), qcommas(tier0).c_str(), qpct(tier0, P.stored).c_str(), qcommas(prose_kept).c_str(), qcommas(P.rows).c_str(), P.rules.size(),
         qcommas(P.circuits_run).c_str(), P.run_ms, qcommas(derived).c_str(), P.stored ? (double)P.facts.size() / (double)P.stored : 0.0, qcommas(derived_stated).c_str());
  printf("The text: %s statements read, %s of them facts (%s distinct) naming %s entities.\n\n", qcommas(statements).c_str(), qcommas(occurrences).c_str(),
         qcommas(facts.size()).c_str(), qcommas(ents.size()).c_str());
  printf("Precision: %s of the program's %s facts are stated in the text (%s). Provenance verified: %s (%s). Support: exact %s, within 10%% %s, within 2x %s, over the true count %s, median program/true %s.\n\n",
         qcommas(stated).c_str(), qcommas(P.stored).c_str(), qpct(stated, P.stored).c_str(), qcommas(prov_ok).c_str(), qpct(prov_ok, P.stored).c_str(),
         qpct(sup_exact, stated).c_str(), qpct(sup_10, stated).c_str(), qpct(sup_2x, stated).c_str(), qpct(sup_over, stated).c_str(), qnum(sup_median).c_str());
  printf("| times a fact is stated | distinct facts | kept | kept %% | statements | statements kept %% |\n|---|---|---|---|---|---|\n");
  for (auto& b : fb) printf("| %s | %s | %s | %s | %s | %s |\n", b.name, qcommas(b.distinct).c_str(), qcommas(b.kept).c_str(), qpct(b.kept, b.distinct).c_str(), qcommas(b.occ).c_str(), qpct(b.kept_occ, b.occ).c_str());
  printf("| all | %s | %s | %s | %s | %s |\n\n", qcommas(facts.size()).c_str(), qcommas(kept_all).c_str(), qpct(kept_all, facts.size()).c_str(), qcommas(occ_all).c_str(), qpct(kept_occ_all, occ_all).c_str());
  printf("The %s most stated facts: the K-th is stated %u times; of the %s facts stated more often, the program holds %s (%s).\n\n", qcommas(K).c_str(), kth,
         qcommas(above).c_str(), qcommas(above_kept).c_str(), qpct(above_kept, above).c_str());
  printf("| entity named in N statements | entities | asked | answered | first answer is a most-stated fact | answers stated about it | recall@5 | facts held |\n|---|---|---|---|---|---|---|---|\n");
  for (auto& b : eb)
    printf("| %s | %s | %s | %s | %s | %s | %s | %s |\n", b.name, qcommas(b.pop).c_str(), qcommas(b.asked).c_str(), qpct(b.answered, b.asked).c_str(), qpct(b.top1, b.asked).c_str(),
           qpct(b.ans_true, b.ans).c_str(), (qnum(100 * (b.asked ? b.r5 / b.asked : 0)) + "%").c_str(), (qnum(100 * (b.asked ? b.cover / b.asked : 0)) + "%").c_str());
  printf("\n| pair linked by a fact stated N times | pairs | asked | connected | in one hop |\n|---|---|---|---|---|\n");
  for (auto& b : pb) printf("| %s | %s | %s | %s | %s |\n", b.name, qcommas(b.pop).c_str(), qcommas(b.asked).c_str(), qpct(b.found, b.asked).c_str(), qpct(b.one, b.asked).c_str());
  printf("\nstream %.1f s, ask %.1f s, all %.1f s, peak RSS %zu MB\n", t_stream, t_ask, now() - t0, rss_mb());
  if (!samplesp.empty() && nsamples) {
    // A random sample of the prose reader's stored facts and of the derived facts, each with the sentence(s) it was read from
    // (the derived: its premises'), for judging by hand. The pages are streamed again (nothing analysed) to cut the spans.
    std::vector<uint32_t> ps, ds;
    for (uint32_t i = 0; i < P.stored; i++) if (sk::prose_fact(P, P.facts[i])) ps.push_back(i);
    for (uint32_t i = (uint32_t)P.stored; i < P.facts.size(); i++) ds.push_back(i);
    auto shuffle = [&](std::vector<uint32_t>& v) {
      std::sort(v.begin(), v.end(), [&](uint32_t x, uint32_t y) { return mixh(P.facts[x].key ^ 0x5bd1e995) < mixh(P.facts[y].key ^ 0x5bd1e995); });
      if (v.size() > nsamples) v.resize(nsamples);
    };
    shuffle(ps); shuffle(ds);
    std::map<uint64_t, std::pair<uint32_t, std::string>> want;  // offset -> (length, words)
    auto need = [&](uint32_t f) { if (f < P.stored) want[P.facts[f].off] = {P.facts[f].len, std::string()}; };
    for (uint32_t f : ps) need(f);
    for (uint32_t f : ds) { need(P.facts[f].from[0]); need(P.facts[f].from[1]); }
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
      if (f >= P.stored) return std::string("(derived: ") + sk::render(P.names, P.facts[f].s) + ")";
      std::string w = want[P.facts[f].off].second;
      for (char& c : w) if (c == '\n' || c == '|') c = ' ';
      return w;
    };
    std::string md = "# Stored prose facts (" + std::to_string(ps.size()) + " of " + std::to_string(P.rows) + " rows)\n\n| # | fact | sentence |\n|---|---|---|\n";
    for (size_t i = 0; i < ps.size(); i++) md += "| " + std::to_string(i + 1) + " | " + sk::render(P.names, P.facts[ps[i]].s) + " | " + words(ps[i]) + " |\n";
    md += "\n# Derived facts (" + std::to_string(ds.size()) + " of " + std::to_string(derived) + ")\n\n| # | derived | P | rule | premise 1 | premise 2 |\n|---|---|---|---|---|---|\n";
    for (size_t i = 0; i < ds.size(); i++) {
      const sk::PFact& d = P.facts[ds[i]];
      const sk::Rule& r = P.rules[d.rule];
      md += "| " + std::to_string(i + 1) + " | " + sk::render(P.names, d.s) + " | " + qnum(d.prob) + " | " + sk::rule_str(r) + " | " + sk::render(P.names, P.facts[d.from[0]].s) + ": " +
            words(d.from[0]) + " | " + (r.kind == sk::RK_CHAIN ? sk::render(P.names, P.facts[d.from[1]].s) + ": " + words(d.from[1]) : std::string()) + " |\n";
    }
    FILE* f = fopen(samplesp.c_str(), "wb");
    if (f) { fputs(md.c_str(), f); fclose(f); }
  }
  return 0;
}
