// Streaming ingest (src/stream.cpp): documents read in pieces and capsuled part by part in bounded memory. The cuts and every
// part's record and capsule are the same however the bytes are fed and with any batch or number of workers; the parts are the
// document byte for byte; every statement's span and line are exact in the document; a document that fits in one part is
// analysed exactly as whole; capsules verify in both encodings; datasets-server answers are read at any split, refused when
// truncated or malformed; and what the ingest holds stays bounded by its options, not by the document. The "# stream digest"
// line is compared across native and wasm (tests/driver). Included by tests/run.cpp.
namespace {  // (its types hold the engine's, which are internal)
namespace stream_test {
using namespace check;

// A long document of everything the analyzer reads in prose: the corpus' documents, multi-byte text without white space
// (cut on a character boundary), CRLF line ends, blank lines, and a long line without a line end.
std::string long_doc(size_t want) {
  std::string unit;
  const char* pieces[] = {
    "By Ana Ray\nThe API uses Redis. It calls Ledger. Latency is about 200 ms in May 2025. Rollout may fail unless Billing App is ready.\n\n",
    "Café Münster decided to use Zürich-Server — naïve “quotes” and 日本語テキスト. 😀 Emoji here too.\r\nPayment Gateway supersedes Legacy Billing.\r\n\r\n",
    "Checkout Svc is cached. Checkout Service is not cached. 3 of 7 nodes are down. If Queue Worker blocks Ingest Svc, about 30 jobs stall.\n",
    "The p99 latency budget for Probe Tool is 200 ms with 10% headroom. Keep 20% headroom on Probe Tool. Search Index depends on Ledger DB. ",
    "Build Bot deprecated Legacy CI. New Router replaces Old Router! Does Alpha Service call Beta Service? Version 2.1 shipped 7.\n\n",
  };
  for (auto p : pieces) unit += p;
  std::string cjk;
  for (int i = 0; i < 700; i++) cjk += "日本語の文章";  // 12,600 bytes, no white space or ASCII
  std::string s;
  for (size_t k = 0; s.size() < want; k++) {
    s += unit;
    if (k % 7 == 3) s += cjk + "\n";
    if (k % 11 == 5) for (int i = 0; i < 400; i++) s += "Gamma Job uses Alpha Service and ";  // one long line
  }
  return s;
}

struct Got {
  std::vector<stream::Part> parts;
  std::vector<stream::Doc> docs;
  size_t peak = 0;
};
// The documents fed `step` bytes at a time (0: each whole) into an ingest with these options.
Got ingest(const std::vector<std::pair<std::string, std::string>>& docs, size_t step, stream::Options o) {
  Got g;
  stream::Ingest in(o, [&](const stream::Part& p) { g.parts.push_back(p); }, [&](const stream::Doc& d) { g.docs.push_back(d); });
  for (auto& d : docs) {
    in.begin(d.second);
    const std::string& t = d.first;
    if (!step) in.feed(t);
    else for (size_t i = 0; i < t.size(); i += step) in.feed(t.data() + i, std::min(step, t.size() - i));
    in.end("{\"n\":" + std::to_string(t.size()) + "}");
  }
  in.finish();
  g.peak = in.peak_held();
  return g;
}
std::string sig(const Got& g) {  // every part's place, bytes, record and capsule
  std::string s;
  for (auto& p : g.parts) s += p.part_ref + "|" + std::to_string(p.base_offset) + "|" + std::to_string(p.base_line) + "|" + p.text + "|" + p.record + "|" + cap::to_json(p.capsule) + "\n";
  for (auto& d : g.docs) s += d.ref + "|" + d.sha1 + "|" + d.meta + "|" + std::to_string(d.parts) + "|" + std::to_string(d.lines) + "\n";
  return s;
}

TEST("stream: SHA-1 in pieces is the one-shot SHA-1") {
  std::string m;
  for (size_t n : {0, 1, 3, 55, 56, 57, 63, 64, 65, 119, 120, 128, 1000, 70000}) {
    m.clear();
    for (size_t i = 0; i < n; i++) m += (char)(i * 131 + 7);
    for (size_t step : {1, 5, 63, 64, 65, 4096}) {
      stream::Sha1 h;
      for (size_t i = 0; i < n; i += step) h.update(m.data() + i, std::min(step, n - i));
      EQS(h.hex(), cap::sha1_hex(m), std::to_string(n) + " bytes, " + std::to_string(step) + " at a time");
    }
  }
  stream::Sha1 h;
  h.update("ab", 2);
  const std::string mid = h.hex();
  h.update("c", 1);
  EQS(mid, cap::sha1_hex("ab"), "hex() leaves the hash going");
  EQS(h.hex(), cap::sha1_hex("abc"));
}

TEST("stream: cuts depend only on the bytes, and the parts are the document") {
  const std::string doc = long_doc(150000);
  const size_t max = 4096;
  stream::Options o;
  o.max_segment = max;
  o.batch = 5;
  const Got whole = ingest({{doc, "long"}}, 0, o);
  OK(whole.parts.size() > doc.size() / max, "cut into parts: " + std::to_string(whole.parts.size()));
  std::string back;
  uint64_t off = 0, line = 1;
  size_t at_char = 0, at_line = 0;
  for (size_t i = 0; i < whole.parts.size(); i++) {
    const stream::Part& p = whole.parts[i];
    char k[32];
    snprintf(k, sizeof k, "#p%05zu", i);
    EQS(p.part_ref, std::string("long") + k);
    EQN(p.index, i);
    OK(p.text.size() <= max, "at most max_segment bytes");
    OK(p.last == (i + 1 == whole.parts.size()), "only the last part says so");
    if (!p.last) OK(p.text.size() > max / 4, "a part is more than a quarter of max_segment");
    OK(!p.text.empty() && ((unsigned char)p.text[0] & 0xC0) != 0x80, "never starts inside a UTF-8 character");
    EQN(p.base_offset, off);
    EQN(p.base_line, line);
    off += p.text.size();
    line += std::count(p.text.begin(), p.text.end(), '\n');
    back += p.text;
    if (p.text.back() == '\n') at_line++; else if (((unsigned char)p.text.back() & 0x80) != 0) at_char++;
  }
  OK(back == doc, "the parts concatenate to the document");
  OK(at_line > 0 && at_char > 0, "cut at line ends, and on a character boundary inside text without white space: " + std::to_string(at_line) + ", " + std::to_string(at_char));
  EQN(whole.docs.size(), 1);
  EQS(whole.docs[0].sha1, cap::sha1_hex(doc), "the document's SHA-1, taken as it streamed");
  EQN(whole.docs[0].bytes, doc.size());
  EQN(whole.docs[0].lines, line);
  EQN(whole.docs[0].parts, whole.parts.size());
  EQS(whole.docs[0].meta, "{\"n\":" + std::to_string(doc.size()) + "}");
  const std::string want = sig(whole);
  for (size_t step : {1, 7, 333, 4096, 4097, 65536}) EQS(sig(ingest({{doc, "long"}}, step, o)), want, "fed " + std::to_string(step) + " bytes at a time");
  stream::Options o1 = o, o9 = o;
  o1.batch = 1;
  o9.batch = 64;
  EQS(sig(ingest({{doc, "long"}}, 1000, o1)), want, "one part a batch");
  EQS(sig(ingest({{doc, "long"}}, 1000, o9)), want, "64 parts a batch");
  actor::inline_only() = true;
  EQS(sig(ingest({{doc, "long"}}, 0, o)), want, "on one thread");
  actor::inline_only() = false;
}

TEST("stream: every part's record, span and line is exact in its document") {
  std::vector<std::pair<std::string, std::string>> docs = {{long_doc(60000), "long"}};
  for (auto& d : read_fineweb_large()) docs.push_back({d.first, "fineweb-large/" + d.second});
  stream::Options o;
  o.max_segment = 8192;
  o.commit = "c0ffee";
  o.time = 1760000000;
  const Got g = ingest(docs, 65536, o);
  EQN(g.docs.size(), docs.size());
  size_t statements = 0;
  std::string all;
  for (auto& p : g.parts) {
    const std::string& doc = docs[p.doc].first;
    EQS(p.ref, docs[p.doc].second);
    EQS(p.record, analyze_impl(p.text, p.part_ref), p.part_ref + ": the record is the part's analysis");
    J r = check::parse(p.record);
    EQS(check::S(r, "source.ref"), p.part_ref);
    J items = check::cat({&check::at(r, "claims"), &check::at(r, "decisions"), &check::at(r, "caveats"), &check::at(r, "relationships"), &check::at(r, "questions"), &check::at(r, "removed")});
    for (auto& c : items.a) {
      if (!check::has(c, "provenance.offset")) continue;
      statements++;
      const size_t off = (size_t)check::D(c, "provenance.offset"), len = (size_t)check::D(c, "provenance.length"), ln = (size_t)check::D(c, "provenance.line");
      OK(off + len <= p.text.size(), p.part_ref + ": the span is inside the part");
      const size_t at_doc = (size_t)p.base_offset + off;
      OK(doc.compare(at_doc, len, p.text, off, len) == 0, p.part_ref + ": the span is the document's bytes at base_offset + offset");
      EQN(p.base_line + ln - 1, 1 + std::count(doc.begin(), doc.begin() + at_doc, '\n'), p.part_ref + ": base_line + line - 1 is the document's line");
      if (check::S(r, "source.format") == "text" && check::has(c, "claim")) EQS(analyzer_test::squash(doc.substr(at_doc, len)), check::S(c, "claim"), p.part_ref);
    }
    // The capsule: what the record, commit and time build, in both encodings, verified.
    EQS(p.capsule.record, p.record);
    EQS(p.capsule.record_id, cap::git_blob_id(p.record));
    EQS(p.capsule.commit, "c0ffee");
    cap::Capsule back;
    std::string why;
    const std::string j = cap::to_json(p.capsule), w = cap::to_wire(p.capsule);
    OK(cap::verify_json(j, back, why) && back.record == p.record, p.part_ref + ": JSON capsule verifies: " + why);
    OK(cap::verify_wire(w, back, why) && back.record == p.record, p.part_ref + ": wire capsule verifies: " + why);
    all += j + "\n";
  }
  OK(statements > 100, "statements checked: " + std::to_string(statements));
  for (auto& d : g.docs) EQS(d.sha1, cap::sha1_hex(docs[d.doc].first), d.ref);
  printf("# stream digest: %zu documents, %zu parts, %zu statements %s\n", g.docs.size(), g.parts.size(), statements, sha256(all).substr(0, 16).c_str());
}

TEST("stream: a document that fits in one part is analysed as whole") {
  std::vector<std::pair<std::string, std::string>> docs;
  for (auto& d : analyzer_test::corpus()) docs.push_back({d.first, d.second.empty() ? "anon" : d.second});
  for (auto& d : read_fineweb()) docs.push_back({d.first, "fineweb/" + d.second});
  docs.push_back({"", "empty"});
  stream::Options o;
  o.max_segment = 1 << 20;
  const Got g = ingest(docs, 3, o);
  EQN(g.parts.size(), docs.size());
  EQN(g.docs.size(), docs.size());
  for (size_t i = 0; i < g.parts.size() && i < docs.size(); i++) {
    const stream::Part& p = g.parts[i];
    EQS(p.part_ref, docs[i].second, "one part keeps the document's ref");
    OK(p.last && p.index == 0 && p.base_offset == 0 && p.base_line == 1, docs[i].second);
    EQS(p.record, analyze_impl(docs[i].first, docs[i].second), docs[i].second + ": the record analysing the whole document gives");
    EQN(g.docs[i].doc, i);
  }
}

TEST("stream: what the ingest holds is bounded by its options, not the document") {
  const std::string doc = long_doc(2 << 20);
  for (size_t max : {4096, 16384}) {
    stream::Options o;
    o.max_segment = max;
    o.batch = 4;
    size_t parts = 0, biggest = 0;
    stream::Ingest in(o, [&](const stream::Part& p) { parts++; biggest = std::max(biggest, p.text.size()); });
    in.begin("big");
    for (size_t i = 0; i < doc.size(); i += 1 << 18) in.feed(doc.data() + i, std::min<size_t>(1 << 18, doc.size() - i));  // 256 KiB pieces
    in.end();
    in.finish();
    EQN(in.held(), 0);
    OK(in.peak_held() <= (o.batch + 2) * max, std::to_string(max) + ": held at most " + std::to_string(in.peak_held()) + " bytes of a " + std::to_string(doc.size()) + "-byte document");
    OK(biggest <= max && parts >= doc.size() / max, std::to_string(parts) + " parts");
    EQN(in.bytes(), doc.size());
  }
  stream::Options tiny;
  tiny.max_segment = 1;  // raised to 64
  size_t n = 0;
  stream::Ingest in(tiny, [&](const stream::Part& p) { n++; OK(p.text.size() <= 64); });
  in.feed(std::string(1000, 'x'));  // no begin: a document of its own
  in.finish();
  OK(n >= 16, std::to_string(n));
  EQN(in.documents(), 1);
}

// A datasets-server answer read in pieces gives what the engine's Parser reads from it whole.
TEST("stream: datasets-server answers at any split") {
  const std::string answer =
      "{\"features\":[{\"feature_idx\":0,\"name\":\"text\",\"type\":{\"dtype\":\"string\"}}],\"rows\":["
      "{\"row_idx\":7,\"row\":{\"text\":\"Line one.\\nCaf\\u00e9 \\\"q\\\" \\/ tab\\t \\ud83d\\ude00 lone \\ud800x low \\udc00 hi-hi \\ud800\\ud83d\\ude00 end\\\\\",\"id\":\"<urn:uuid:1>\","
      "\"dump\":\"CC-MAIN\",\"url\":\"https://a.example/x?y=1&z=\\u00fc\",\"language_score\":0.97,\"token_count\":1234,\"score\":3.5,\"int_score\":4,\"nested\":{\"a\":[1,2]}},"
      "\"truncated_cells\":[]},"
      "{\"row\":{\"id\":\"<urn:uuid:2>\",\"text\":\"\"},\"row_idx\":8},"
      "{\"row_idx\":9,\"row\":{\"id\":\"no text\",\"text\":null}},"
      "{\"row_idx\":10,\"row\":{\"text\":\"plain \\u65e5\\u672c \xe6\x97\xa5 raw\",\"score\":-1.5e+2,\"flag\":true,\"none\":null}}"
      "],\"num_rows_total\":4,\"num_rows_per_page\":100,\"partial\":true}";
  Parser ps(answer);
  J whole = ps.all();
  OK(ps.ok, "the sample answer is JSON");
  std::vector<std::string> want_text, want_id;
  for (auto& r : whole.at("rows").a) if (r.at("row").at("text").t == 's') { want_text.push_back(r.at("row").at("text").s); want_id.push_back(r.at("row").at("id").s); }
  for (size_t split = 1; split <= answer.size(); split += split < 40 ? 1 : 37) {
    stream::Rows rd;
    std::vector<std::string> text, meta;
    std::vector<long long> idx;
    bool inside = false;
    rd.on_begin = [&](long long i) { OK(!inside); inside = true; idx.push_back(i); text.emplace_back(); };
    rd.on_text = [&](const char* p, size_t n) { OK(inside); text.back().append(p, n); };
    rd.on_end = [&](long long i, const std::string& m) { OK(inside && i == idx.back()); inside = false; meta.push_back(m); };
    for (size_t i = 0; i < answer.size(); i += split) rd.feed(answer.data() + i, std::min(split, answer.size() - i));
    OK(rd.finish(), "split " + std::to_string(split) + ": " + rd.error());
    if (text.size() != want_text.size() || meta.size() != want_text.size()) { OK(false, "split " + std::to_string(split) + ": rows"); continue; }
    for (size_t k = 0; k < text.size(); k++) {
      EQS(text[k], want_text[k], "split " + std::to_string(split) + ": the text the Parser reads");
      J m = check::parse(meta[k]);
      EQS(check::S(m, "id"), want_id[k]);
    }
    if (split == 1) {
      OK(idx == std::vector<long long>({7, 1, 10}), "row_idx when it comes before the text, else the place in rows");
      EQS(meta[0], "{\"id\":\"<urn:uuid:1>\",\"dump\":\"CC-MAIN\",\"url\":\"https://a.example/x?y=1&z=\\u00fc\",\"language_score\":0.97,\"token_count\":1234,\"score\":3.5,\"int_score\":4}",
          "the row's other scalar fields, as written");
      EQS(meta[2], "{\"score\":-1.5e+2,\"flag\":true,\"none\":null}");
      EQN(rd.rows, 4);
      EQN(rd.texts, 3);
      EQN(rd.text_bytes, want_text[0].size() + want_text[1].size() + want_text[2].size());
    }
  }
  // Refused: truncated anywhere, malformed, or not a rows answer.
  size_t truncated = 0;
  for (size_t cut = 0; cut < answer.size(); cut += 9) {
    stream::Rows rd;
    rd.feed(answer.data(), cut);
    if (!rd.finish()) truncated++;
  }
  EQN(truncated, (answer.size() + 8) / 9, "every truncation is refused");
  for (const char* bad : {"{\"rows\":[{\"row\":{\"text\":\"a\\q\"}}]}", "{\"rows\":[{\"row\":{\"text\":\"a\"}}]}}", "{\"rows\":[1,]}", "{\"rows\":[01]}",
                          "{\"rows\":[{\"row\":{\"text\":\"\\u12\"}}]}", "{\"rows\" [] }", "{\"rows\":[]} x", "{\"rows\":[tru]}", "{\"rows\":[-]}", "[]", "{}", "{\"error\":\"x\"}", ""}) {
    stream::Rows rd;
    rd.feed(bad);
    OK(!rd.finish() && !rd.error().empty(), std::string("refused: ") + bad);
  }
  stream::Rows ok;
  ok.feed(" {\"rows\":[]}\n");
  OK(ok.finish(), "an answer without rows is still an answer: " + ok.error());
}

// Rows into Ingest: a datasets-server answer read in pieces is capsuled without the answer or a document ever whole.
TEST("stream: datasets-server answers into capsules") {
  std::string answer = "{\"rows\":[";
  const std::string doc = long_doc(40000);
  for (int i = 0; i < 3; i++) answer += std::string(i ? "," : "") + "{\"row_idx\":" + std::to_string(i) + ",\"row\":{\"text\":" + jquote(doc.substr(i * 1000)) + ",\"id\":\"d" + std::to_string(i) + "\"}}";
  answer += "]}";
  stream::Options o;
  o.max_segment = 8192;
  std::vector<stream::Part> parts;
  std::vector<stream::Doc> docs;
  stream::Ingest in(o, [&](const stream::Part& p) { parts.push_back(p); }, [&](const stream::Doc& d) { docs.push_back(d); });
  stream::Rows rd;
  rd.on_begin = [&](long long i) { in.begin("fw/" + std::to_string(i)); };
  rd.on_text = [&](const char* p, size_t n) { in.feed(p, n); };
  rd.on_end = [&](long long, const std::string& m) { in.end(m); };
  for (size_t i = 0; i < answer.size(); i += 5000) rd.feed(answer.data() + i, std::min<size_t>(5000, answer.size() - i));
  OK(rd.finish(), rd.error());
  in.finish();
  EQN(docs.size(), 3);
  for (size_t i = 0; i < docs.size(); i++) {
    EQS(docs[i].sha1, cap::sha1_hex(doc.substr(i * 1000)));
    EQS(docs[i].meta, "{\"id\":\"d" + std::to_string(i) + "\"}");
  }
  std::string d0;
  for (auto& p : parts) if (p.doc == 0) d0 += p.text;
  OK(d0 == doc, "the first document's parts are its text");
  OK(in.peak_held() <= (o.batch + 2) * o.max_segment, std::to_string(in.peak_held()));
}

}  // namespace stream_test
}  // namespace
