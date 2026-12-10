// The scale test: the very large FineWeb-Edu sample (make fineweb-xl-cache: 1 GiB of text, the largest documents of
// sample-10BT first, as datasets-server pages .cache/fineweb-xl/page-00000.json...) streamed into capsules in bounded memory.
//   build/xl DIR [--pages N] [--max-segment N] [--batch N] [--out FILE] [--max-rss MB]
// Each page is read 64 KiB at a time through stream::Rows into stream::Ingest (src/stream.cpp): neither a page nor a document is
// ever held whole. For every part it checks: the record is the part's analysis under its ref (re-run on one thread for every
// 50th part: the parallel batches give what one thread gives); the capsule verifies in both encodings (JSON, wire) and carries
// the record byte for byte; every statement's span lies in the part and its line is the part's line at that offset, so
// base_offset + offset and base_line + line - 1 place it exactly in the document; the parts follow each other in their document
// with no byte added or lost (each document's SHA-1, taken as its text streamed in, is the SHA-1 of its parts). With --out the
// capsules are written as JSON Lines as they are made, then read back a line at a time and verified again. At the end it prints
// the totals, the throughput, the peak resident memory and the "# xl digest" (over every capsule, in order: the same for any
// batch, any number of workers, any feeding), and fails when the peak resident memory passes --max-rss (512 MB): what it holds
// depends on max_segment and batch, never on how large the sample is. Exit status: 0 when every check held.
#include "../src/meaning.cpp"
#include <chrono>
#include <dirent.h>
#include <set>
#include <sys/resource.h>

namespace {
size_t failures = 0;
void bad(const std::string& what) {
  if (failures++ < 50) printf("not ok %s\n", what.c_str());
  fflush(stdout);
}
size_t rss_mb() {  // the peak resident set so far
  rusage u{};
  getrusage(RUSAGE_SELF, &u);
  return (size_t)u.ru_maxrss / 1024;
}
double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// What one part's checks found (run in parallel over a batch of parts).
struct Checked {
  std::string json;  // the capsule's JSON line
  size_t wire = 0, statements = 0;
  std::string why;   // empty when every check held
};
Checked check_part(const stream::Part& p, bool rerun) {
  Checked c;
  auto no = [&](const std::string& w) { if (c.why.empty()) c.why = p.part_ref + ": " + w; };
  if (p.capsule.record != p.record) no("the capsule does not carry the record");
  if (p.capsule.source != p.part_ref) no("the capsule's source is " + p.capsule.source);
  if (rerun && analyze_impl(p.text, p.part_ref) != p.record) no("the record differs on one thread");
  c.json = cap::to_json(p.capsule);
  const std::string w = cap::to_wire(p.capsule);
  c.wire = w.size();
  cap::Capsule back;
  std::string why;
  if (!cap::verify_json(c.json, back, why) || back.record != p.record) no("JSON capsule: " + why);
  if (!cap::verify_wire(w, back, why) || back.record != p.record) no("wire capsule: " + why);
  std::vector<size_t> nl;  // where the part's lines end
  for (size_t i = 0; i < p.text.size(); i++) if (p.text[i] == '\n') nl.push_back(i);
  for (auto& v : p.capsule.prov) {
    if (v.offset.empty() || v.length.empty() || v.line.empty()) continue;
    c.statements++;
    const size_t off = (size_t)atoll(v.offset.c_str()), len = (size_t)atoll(v.length.c_str()), line = (size_t)atoll(v.line.c_str());
    if (off + len > p.text.size()) { no("a span past the part's end"); continue; }
    const size_t want = 1 + (size_t)(std::lower_bound(nl.begin(), nl.end(), off) - nl.begin());
    if (line != want) no("line " + std::to_string(line) + " at offset " + std::to_string(off) + " is the part's line " + std::to_string(want));
  }
  return c;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) { fprintf(stderr, "usage: xl DIR [--pages N] [--max-segment N] [--batch N] [--out FILE] [--max-rss MB]\n"); return 2; }
  const std::string dir = argv[1];
  size_t pages = (size_t)-1, max_rss = 512;
  std::string out_path;
  stream::Options o;
  o.commit = "fineweb-xl";
  o.time = 1760000000;
  for (int i = 2; i + 1 < argc; i += 2) {
    const std::string f = argv[i], v = argv[i + 1];
    if (f == "--pages") pages = (size_t)atoll(v.c_str());
    else if (f == "--max-segment") o.max_segment = (size_t)atoll(v.c_str());
    else if (f == "--batch") o.batch = (size_t)atoll(v.c_str());
    else if (f == "--out") out_path = v;
    else if (f == "--max-rss") max_rss = (size_t)atoll(v.c_str());
    else { fprintf(stderr, "xl: unknown option %s\n", f.c_str()); return 2; }
  }
  std::vector<std::string> files;
  if (DIR* d = opendir(dir.c_str())) {
    while (dirent* e = readdir(d)) { std::string n = e->d_name; if (n.compare(0, 5, "page-") == 0 && n.size() > 5 && n.compare(n.size() - 5, 5, ".json") == 0) files.push_back(n); }
    closedir(d);
  }
  std::sort(files.begin(), files.end());
  if (files.size() > pages) files.resize(pages);
  if (files.empty()) { printf("xl: no pages in %s (make fineweb-xl-cache downloads them)\n", dir.c_str()); return 1; }
  FILE* fo = out_path.empty() ? nullptr : fopen(out_path.c_str(), "wb");
  if (!out_path.empty() && !fo) { printf("xl: cannot write %s\n", out_path.c_str()); return 1; }

  const size_t rss0 = rss_mb();
  const double t0 = now();
  uint64_t text = 0, json_bytes = 0, wire_bytes = 0, record_bytes = 0, statements = 0, biggest_doc = 0, cut_docs = 0;
  stream::Sha1 digest, doc_sha;
  std::string cur_ref;
  uint64_t next_off = 0, next_line = 1;
  size_t next_index = 0, done_docs = 0, seen_parts = 0;
  std::vector<stream::Part> held;  // parts waiting for their checks (at most a batch's worth)
  auto drain = [&] {
    std::vector<Checked> cs = actor::parallel_map<Checked>(held.size(), 1, [&](size_t i) { return check_part(held[i], (seen_parts + i) % 50 == 0); });
    for (size_t i = 0; i < held.size(); i++) {
      const stream::Part& p = held[i];
      if (!cs[i].why.empty()) bad(cs[i].why);
      if (p.index == 0) { cur_ref = p.ref; next_off = 0; next_line = 1; next_index = 0; doc_sha = stream::Sha1(); }
      if (p.ref != cur_ref || p.index != next_index || p.base_offset != next_off || p.base_line != next_line) bad(p.part_ref + ": does not follow the part before it");
      next_index++;
      next_off += p.text.size();
      next_line += (uint64_t)std::count(p.text.begin(), p.text.end(), '\n');
      doc_sha.update(p.text.data(), p.text.size());
      statements += cs[i].statements;
      json_bytes += cs[i].json.size() + 1;
      wire_bytes += cs[i].wire;
      record_bytes += p.record.size();
      digest.update(cs[i].json.data(), cs[i].json.size());
      digest.update("\n", 1);
      if (fo && (fwrite(cs[i].json.data(), 1, cs[i].json.size(), fo) != cs[i].json.size() || fputc('\n', fo) == EOF)) bad("cannot write " + out_path);
    }
    seen_parts += held.size();
    held.clear();
  };
  stream::Ingest in(
      o,
      [&](const stream::Part& p) {
        held.push_back(p);
        if (held.size() >= std::max<size_t>(o.batch, 1) * 2) drain();
      },
      [&](const stream::Doc& d) {
        drain();  // its last part is checked before the document is
        done_docs++;
        biggest_doc = std::max<uint64_t>(biggest_doc, d.bytes);
        if (d.parts > 1) cut_docs++;
        if (d.ref != cur_ref || d.parts != next_index || d.bytes != next_off || d.lines != next_line) bad(d.ref + ": its parts do not add up to it");
        if (doc_sha.hex() != d.sha1) bad(d.ref + ": its parts are not its bytes (SHA-1)");
      });
  size_t page_no = 0, rows_total = 0;
  std::set<long long> seen_rows;  // the datasets server orders by token_count, whose ties can put a row on two pages
  size_t repeated = 0;
  for (const std::string& name : files) {
    FILE* f = fopen((dir + "/" + name).c_str(), "rb");
    if (!f) { bad("cannot read " + name); continue; }
    stream::Rows rd;
    rd.on_begin = [&](long long i) { if (!seen_rows.insert(i).second) repeated++; in.begin("fineweb-edu/" + std::to_string(i)); };
    rd.on_text = [&](const char* p, size_t n) { in.feed(p, n); text += n; };
    rd.on_end = [&](long long, const std::string& m) { in.end(m); };
    char b[65536];
    size_t k;
    while ((k = fread(b, 1, sizeof b, f)) > 0) {
      rd.feed(b, k);
      if (!rd.error().empty()) break;
    }
    fclose(f);
    if (!rd.finish()) bad(name + ": " + rd.error());
    rows_total += rd.rows;
    page_no++;
    if (page_no % 10 == 0 || page_no == files.size()) {
      const double s = now() - t0;
      printf("xl: %zu/%zu pages, %zu documents, %.1f MB of text, %.2f MB/s, peak RSS %zu MB, held at most %zu bytes\n", page_no, files.size(), in.documents(), text / 1e6,
             text / 1e6 / std::max(s, 1e-9), rss_mb(), in.peak_held());
      fflush(stdout);
    }
  }
  in.finish();
  drain();
  const double secs = now() - t0;
  if (fo && fclose(fo) != 0) bad("cannot write " + out_path);
  const std::string dg = digest.hex();

  // Read the written stream back, a line at a time, and verify every capsule again.
  if (fo) {
    FILE* f = fopen(out_path.c_str(), "rb");
    size_t lines = 0;
    uint64_t bytes = 0;
    stream::Sha1 again;
    std::string line, why;
    auto take = [&] {
      lines++;
      bytes += line.size() + 1;
      again.update(line.data(), line.size());
      again.update("\n", 1);
      cap::Capsule c;
      if (!cap::verify_json(line, c, why)) bad(out_path + ": line " + std::to_string(lines) + ": " + why);
      line.clear();
    };
    char b[65536];
    size_t k;
    while (f && (k = fread(b, 1, sizeof b, f)) > 0)
      for (size_t i = 0; i < k; i++) { if (b[i] == '\n') take(); else line += b[i]; }
    if (f) fclose(f);
    if (!line.empty()) take();
    if (lines != in.parts() || bytes != json_bytes || again.hex() != dg) bad(out_path + ": read back " + std::to_string(lines) + " capsules, not the stream written");
    else printf("xl: read %zu capsules back from %s (%.1f MB), every one verified\n", lines, out_path.c_str(), bytes / 1e6);
  }

  const size_t rss = rss_mb();
  if (in.documents() != done_docs || seen_parts != in.parts() || in.bytes() != text) bad("the totals do not add up");
  if (rss > max_rss) bad("peak RSS " + std::to_string(rss) + " MB is over " + std::to_string(max_rss) + " MB");
  printf("# xl: %zu pages, %zu rows, %zu documents (%zu distinct; %zu on two pages), %llu of them cut into parts (the largest %llu bytes), %zu parts of at most %zu bytes, %.1f MB of text\n",
         files.size(), rows_total, in.documents(), seen_rows.size(), repeated, (unsigned long long)cut_docs, (unsigned long long)biggest_doc, in.parts(), std::max<size_t>(o.max_segment, 64), text / 1e6);
  printf("# xl: %llu statements; records %.1f MB, capsules %.1f MB as JSON Lines, %.1f MB as wire\n", (unsigned long long)statements, record_bytes / 1e6, json_bytes / 1e6, wire_bytes / 1e6);
  printf("# xl: %.1f s, %.2f MB/s of text on %u workers; peak RSS %zu MB (%zu MB before the first page), held at most %zu bytes of text\n", secs, text / 1e6 / std::max(secs, 1e-9),
         std::max(1u, std::thread::hardware_concurrency()), rss, rss0, in.peak_held());
  printf("# xl digest: %zu documents %zu parts %s\n", in.documents(), in.parts(), dg.substr(0, 16).c_str());
  printf("# xl: %s (%zu failed checks)\n", failures ? "FAILED" : "every check held", failures);
  return failures ? 1 : 0;
}
