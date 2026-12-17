// ---------------------------------------------------------------- streaming ingest (src/stream.cpp)
// Bytes in, analysed parts out, in bounded memory however large the input: nothing here ever holds a whole document or a whole input.
//   - stream::Ingest reads documents in pieces of any size (begin, feed, end), cuts each into segments of at most max_segment
//     bytes at the best boundary (a blank line, else a line end, else a sentence end, else white space, else a UTF-8 character
//     boundary), analyses each segment as a part (analyze_impl over its bytes, under the part's ref; a sink that reads the
//     analysis typed, as the meaning program's writer does, has it analysed by analyze_typed, with no JSON record) and hands it
//     to the sink in input order; then the part is dropped. Parts are analysed half a batch at a time, in parallel, across documents: one
//     half-batch is analysed by the helper actors (a background kernel) while the caller hands the half-batch before it over
//     and reads the input for the next, so the sink's work, which runs in order on one thread, overlaps the analysis instead of
//     following it. What it holds is at most batch segments and their records (with batch 1: one), and one segment's worth
//     of input still being read: held() and peak_held() say how many bytes of text that is.
//   - A part says where it sits in its document: its first byte is the document's byte base_offset, its line 1 the document's
//     line base_line. So every statement's span is exact in the document too: offset base_offset + offset, line
//     base_line + line - 1 (the part's bytes are the document's bytes at that offset, in order, with nothing added or lost; the
//     document's SHA-1 is taken as it streams). A document that fits in one segment is one part under the document's own ref,
//     and its record is the record analysing the whole document gives. A cut document's parts are ref#p00000, ref#p00001...;
//     each is analysed alone, so what would join two of them (a byline or date line for the parts after it, a relation between
//     statements on either side of a cut) is not found.
//   - The cuts depend only on the document's bytes, never on how they were fed, and a part's record only on its bytes and ref:
//     any feeding, any batch, any number of workers gives the same parts and records.
//   - stream::Rows reads a datasets-server answer (FineWeb-Edu's /rows or /filter) in pieces of any size and hands each row's
//     text over in pieces as it unescapes it, with the row's other fields when the row ends: a page of documents is never
//     parsed whole.
// Used by the store's ingest (src/store.cpp: each part compiled into the open commit's segment), meaning-cli ingest (a file,
// stdin or datasets-server answers), fineweb --check/--bytes, and the
// scale test (tests/xl.cpp, over 1 GiB of FineWeb-Edu).
#include <functional>
#include <map>
#include <memory>

namespace {
namespace stream {

// ---- SHA-1 over bytes given in pieces (rec::sha1_hex over the same bytes gives the same hex)
struct Sha1 {
  uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
  unsigned char buf[64] = {};
  size_t used = 0;
  uint64_t total = 0;
  void block(const unsigned char* p) {
    auto rol = [](uint32_t x, int n) { return (x << n) | (x >> (32 - n)); };
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | (uint32_t)p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
      uint32_t f, k;
      if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
      else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
      else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
      else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
      const uint32_t t = rol(a, 5) + f + e + k + w[i];
      e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
  }
  void update(const char* p, size_t n) {
    total += n;
    while (n) {
      if (!used && n >= 64) { block((const unsigned char*)p); p += 64; n -= 64; continue; }
      const size_t k = std::min(n, 64 - used);
      memcpy(buf + used, p, k);
      used += k; p += k; n -= k;
      if (used == 64) { block(buf); used = 0; }
    }
  }
  std::string hex() const {  // of the bytes so far (this one keeps going)
    Sha1 c = *this;
    const uint64_t bits = total * 8;
    c.buf[c.used++] = 0x80;
    if (c.used > 56) { memset(c.buf + c.used, 0, 64 - c.used); c.block(c.buf); c.used = 0; }
    memset(c.buf + c.used, 0, 56 - c.used);
    for (int i = 0; i < 8; i++) c.buf[56 + i] = (unsigned char)(bits >> (56 - 8 * i));
    c.block(c.buf);
    char out[41];
    for (int i = 0; i < 5; i++) snprintf(out + 8 * i, 9, "%08x", c.h[i]);
    return std::string(out, 40);
  }
};

// ---- segments
// Where a buffer longer than max is cut (the bytes before the cut are a segment): after the last blank line, else line end, else
// sentence end (". " "! " "? "), else white space, at or before max and past max/4; else the last UTF-8 character boundary at or
// before max. Only the first max + 1 bytes are looked at, so the cut is the same however the buffer was filled.
inline size_t cut_at(const std::string& b, size_t max) {
  const size_t lo = max / 4;
  auto back = [&](auto ok) -> size_t { for (size_t p = max; p > lo; p--) if (ok(p)) return p; return 0; };
  size_t p;
  if ((p = back([&](size_t q) { return b[q - 1] == '\n' && q >= 2 && (b[q - 2] == '\n' || (b[q - 2] == '\r' && q >= 3 && b[q - 3] == '\n')); }))) return p;
  if ((p = back([&](size_t q) { return b[q - 1] == '\n'; }))) return p;
  if ((p = back([&](size_t q) { return (b[q - 1] == ' ' || b[q - 1] == '\t') && q >= 2 && (b[q - 2] == '.' || b[q - 2] == '!' || b[q - 2] == '?'); }))) return p;
  if ((p = back([&](size_t q) { return isspace((unsigned char)b[q - 1]) != 0; }))) return p;
  for (p = max; p > 1 && ((unsigned char)b[p] & 0xC0) == 0x80; p--) {}
  return p;
}

// One part as the sink sees it (valid until the sink returns).
struct Part {
  size_t doc = 0, index = 0;      // the document's place in the stream (0, 1, ...) and the part's in its document
  std::string ref, part_ref;      // the document's ref; the part's (the document's, or ref#pNNNNN when it was cut)
  uint64_t base_offset = 0, base_line = 1;
  bool last = false;              // the document's last part
  std::string text, record;       // the part's bytes; analyze_impl(text, part_ref) (empty when Options::record is false)
  std::string facts;              // what its prose states (src/prose.cpp: pr::encode(pr::extract(text))), offsets in the part
  std::shared_ptr<const void> pre;  // Options::prepare(part), when set: made with the record, in the same kernel
  const void* pre_kind = nullptr;   // Options::pre_kind: who made pre (a sink reads only its own)
};
struct Options {
  size_t max_segment = 64 << 10;  // the most bytes a part holds (what the analyzer sees at once); at least 64
  size_t batch = 16;              // the most parts held at once: half of them analysed in parallel while the half before is handed over in order
  // A part the sink has already (skip(part_ref, text) true) is not analysed: it is handed over with an empty record. Called
  // from several threads at once.
  std::function<bool(const std::string&, const std::string&)> skip;
  // What a sink reads off each part, made in the analysis kernel right after the part's record and facts (from several threads
  // at once, so it may read only the part): it travels with the part as pre, so the sink, which runs in order on one thread,
  // only has to hold what it reads. pre_kind names the maker (a sink checks it before it reads pre).
  std::function<std::shared_ptr<const void>(const Part&)> prepare;
  const void* pre_kind = nullptr;
  // Whether each part is given its record as JSON (analyze_impl). A sink that reads the analysis typed in prepare
  // (analyze_typed: src/sketch.cpp's sketch_stream) sets it false: no JSON is written or read.
  bool record = true;
};
// A document once its last part was handed over.
struct Doc {
  size_t doc = 0, parts = 0;
  std::string ref, meta, sha1;    // meta: what end() was given (FineWeb-Edu: the row's other fields, as JSON)
  uint64_t bytes = 0, lines = 1;  // lines: 1 + its line feeds
};

class Ingest {
 public:
  Ingest(const Options& o, std::function<void(const Part&)> on_part, std::function<void(const Doc&)> on_doc = {})
      : o_(o), on_part_(std::move(on_part)), on_doc_(std::move(on_doc)) { if (o_.max_segment < 64) o_.max_segment = 64; if (!o_.batch) o_.batch = 1; }
  // A document starts (one still open ends first).
  void begin(const std::string& ref) {
    if (open_) end();
    cur_ = Doc();
    cur_.doc = docs_++;
    cur_.ref = ref;
    sha_ = Sha1();
    buf_.clear();
    k_ = 0; off_ = 0; line_ = 1;
    open_ = true;
  }
  // More of its bytes, any amount (taken max_segment at a time, so the input buffer stays under twice that).
  void feed(const char* p, size_t n) {
    if (!open_) begin("stream:" + std::to_string(docs_));
    while (n) {
      const size_t take = std::min(n, o_.max_segment);
      sha_.update(p, take);
      buf_.append(p, take);
      cur_.bytes += take;
      p += take; n -= take;
      while (buf_.size() > o_.max_segment) {
        const size_t c = cut_at(buf_, o_.max_segment);
        push(buf_.substr(0, c), false, true);
        buf_.erase(0, c);
      }
      note();
    }
  }
  void feed(const std::string& s) { feed(s.data(), s.size()); }
  // The document ends: its last part is queued (meta travels with its Doc).
  void end(const std::string& meta = "") {
    if (!open_) return;
    cur_.meta = meta;
    cur_.sha1 = sha_.hex();
    std::string rest = std::move(buf_);
    buf_.clear();
    open_ = false;
    push(std::move(rest), true, k_ > 0);
  }
  // Every queued part analysed and handed over (an open document ends first).
  void finish() {
    if (open_) end();
    flush();
    if (fly_) { std::unique_ptr<Batch> b = std::move(fly_); hand(*b); }
  }
  size_t documents() const { return docs_; }
  size_t parts() const { return parts_; }
  uint64_t bytes() const { return bytes_; }
  size_t held() const {
    size_t b = buf_.size();
    for (auto& s : q_) b += s.text.size();
    if (fly_) for (auto& p : fly_->parts) b += p.text.size();
    return b;
  }
  size_t peak_held() const { return peak_; }
  size_t batch() const { return o_.batch; }

 private:
  struct Seg { size_t doc = 0, index = 0; std::string ref, part_ref, text; uint64_t off = 0, line = 1; bool last = false; };
  void note() { peak_ = std::max(peak_, held()); }
  void push(std::string text, bool last, bool cut) {
    Seg s;
    s.doc = cur_.doc; s.index = k_; s.ref = cur_.ref; s.last = last;
    if (cut) { char k[32]; snprintf(k, sizeof k, "#p%05zu", k_); s.part_ref = cur_.ref + k; }
    else s.part_ref = cur_.ref;
    s.off = off_; s.line = line_;
    off_ += text.size();
    line_ += (uint64_t)std::count(text.begin(), text.end(), '\n');
    k_++;
    s.text = std::move(text);
    if (last) { cur_.parts = k_; cur_.lines = line_; pending_[cur_.doc] = cur_; }
    q_.push_back(std::move(s));
    note();
    if (q_.size() >= half()) flush();
  }
  // Parts analysed at once: half a batch, so the half analysed and the half queued or handed over stay within a batch.
  size_t half() const { return o_.batch > 1 ? o_.batch / 2 : 1; }
  // A half-batch in flight: its parts, analysed by one background kernel (each part one chunk: its record, its facts, and
  // prepare's pre). run is the last member, so it is joined (the chunks still left run on the caller) before the parts go.
  struct Batch {
    std::vector<Part> parts;
    std::function<bool(const std::string&, const std::string&)> skip;
    std::function<std::shared_ptr<const void>(const Part&)> prepare;
    const void* pre_kind = nullptr;
    bool record = true;
    std::unique_ptr<actor::Background<std::function<void(size_t, size_t)>>> run;
  };
  static void analyse(Batch& b, size_t i) {
    Part& p = b.parts[i];
    if (b.skip && b.skip(p.part_ref, p.text)) return;
    if (b.record) p.record = analyze_impl(p.text, p.part_ref);
    p.facts = pr::encode(pr::extract(p.text));
    if (b.prepare) { p.pre = b.prepare(p); p.pre_kind = b.pre_kind; }
  }
  // The queued parts start analysing (the helper actors take them at once); then the half-batch before them, if any, is
  // handed over while they are: so the sink's work overlaps the analysis. With batch 1 a part is handed over before the next
  // is read, as one at a time.
  void flush() {
    std::unique_ptr<Batch> b;
    if (!q_.empty()) {
      b.reset(new Batch);
      b->skip = o_.skip; b->prepare = o_.prepare; b->pre_kind = o_.pre_kind; b->record = o_.record;
      b->parts.resize(q_.size());
      for (size_t i = 0; i < q_.size(); i++) {
        Seg& s = q_[i];
        Part& p = b->parts[i];
        p.doc = s.doc; p.index = s.index; p.ref = std::move(s.ref); p.part_ref = std::move(s.part_ref);
        p.base_offset = s.off; p.base_line = s.line; p.last = s.last;
        p.text = std::move(s.text);
      }
      q_.clear();
      Batch* B = b.get();
      b->run.reset(new actor::Background<std::function<void(size_t, size_t)>>(B->parts.size(), 1, [B](size_t lo, size_t hi) {
        for (size_t i = lo; i < hi; i++) analyse(*B, i);
      }));
    }
    if (fly_) { std::unique_ptr<Batch> was = std::move(fly_); hand(*was); }
    fly_ = std::move(b);
    if (fly_ && o_.batch == 1) { std::unique_ptr<Batch> was = std::move(fly_); hand(*was); }
  }
  // A half-batch's parts handed over in input order, once every one is analysed (the caller runs any chunk still left), each
  // let go once its sink returns.
  void hand(Batch& b) {
    b.run->join();
    for (Part& p : b.parts) {
      parts_++;
      bytes_ += p.text.size();
      on_part_(p);
      const bool last = p.last;
      const size_t doc = p.doc;
      p = Part();
      if (last) {
        auto it = pending_.find(doc);
        if (it != pending_.end()) { if (on_doc_) on_doc_(it->second); pending_.erase(it); }
      }
    }
  }
  Options o_;
  std::function<void(const Part&)> on_part_;
  std::function<void(const Doc&)> on_doc_;
  Doc cur_;
  Sha1 sha_;
  std::string buf_;
  std::vector<Seg> q_;
  std::map<size_t, Doc> pending_;  // documents whose last part is queued, not yet handed over
  size_t docs_ = 0, parts_ = 0, k_ = 0, peak_ = 0;
  uint64_t off_ = 0, line_ = 1, bytes_ = 0;
  bool open_ = false;
  std::unique_ptr<Batch> fly_;  // the half-batch being analysed (last: joined before the rest of this goes)
};

// ---- datasets-server answers, read in pieces
// {"rows":[{"row_idx":N,"row":{"text":"...","id":"...",...},...},...],...}: on_begin(row) when a row's text starts, on_text with
// its unescaped UTF-8 in pieces (at most 64 KiB each, never the whole text), on_end(row, meta) when the row's object closes, meta
// a JSON object of the row's other scalar fields as written (id, url, token_count, score...; a field over 4 KiB is left out). row
// is the row's row_idx when it comes before the text (as the datasets server writes it), else the row's place in rows; on_end
// is given the same number as on_begin. finish() is true when the input was one complete, well-formed
// JSON value with a rows array; error() says what was wrong otherwise. A row without a text has no on_begin and no on_end.
class Rows {
 public:
  std::function<void(long long)> on_begin;
  std::function<void(const char*, size_t)> on_text;
  std::function<void(long long, const std::string&)> on_end;
  size_t rows = 0, texts = 0;   // rows seen; rows with a text
  uint64_t text_bytes = 0;      // their texts' bytes (unescaped)

  void feed(const char* p, size_t n) {
    for (size_t i = 0; i < n && err_.empty(); i++) step((unsigned char)p[i]);
    flush_text();
  }
  void feed(const std::string& s) { feed(s.data(), s.size()); }
  bool finish() {
    if (!err_.empty()) return false;
    if (st_ == SCALAR) end_scalar();
    if (st_ != DONE) { err_ = "the answer ends before its JSON does (truncated)"; return false; }
    if (!saw_rows_) { err_ = "no rows array"; return false; }
    return true;
  }
  const std::string& error() const { return err_; }

 private:
  enum St { VALUE, VALUE_OR_END, KEY_OR_END, KEY, COLON, AFTER, STRING, ESC, UHEX, ULOW_BS, ULOW_U, SCALAR, DONE };
  enum Use { NONE, AS_KEY, AS_TEXT, AS_META };
  struct Frame { char t; std::string key; size_t index = 0; };
  std::vector<Frame> st_k_;
  St st_ = VALUE;
  Use use_ = NONE;
  std::string err_, key_, raw_, out_, meta_, scalar_;
  bool raw_over_ = false, saw_rows_ = false, row_has_text_ = false;
  long long row_idx_ = -1, began_ = -1;
  unsigned code_ = 0, high_ = 0;
  int hex_left_ = 0;

  bool in_rows() const { return st_k_.size() >= 2 && st_k_[0].t == '{' && st_k_[0].key == "rows" && st_k_[1].t == '['; }
  bool at_row_fields() const { return st_k_.size() == 4 && in_rows() && st_k_[2].t == '{' && st_k_[2].key == "row" && st_k_[3].t == '{'; }
  bool at_element() const { return st_k_.size() == 3 && in_rows() && st_k_[2].t == '{'; }
  long long row_no() const { return row_idx_ >= 0 ? row_idx_ : (long long)st_k_[1].index; }
  void fail(const std::string& why) { err_ = why; }
  void flush_text() { if (!out_.empty() && on_text) on_text(out_.data(), out_.size()); text_bytes += out_.size(); out_.clear(); }
  void put_utf8(unsigned c) {
    std::string* to = use_ == AS_TEXT ? &out_ : use_ == AS_KEY && key_.size() <= 256 ? &key_ : nullptr;
    if (!to) return;
    if (c < 0x80) *to += (char)c;
    else if (c < 0x800) { *to += (char)(0xC0 | (c >> 6)); *to += (char)(0x80 | (c & 0x3F)); }
    else if (c < 0x10000) { *to += (char)(0xE0 | (c >> 12)); *to += (char)(0x80 | ((c >> 6) & 0x3F)); *to += (char)(0x80 | (c & 0x3F)); }
    else { *to += (char)(0xF0 | (c >> 18)); *to += (char)(0x80 | ((c >> 12) & 0x3F)); *to += (char)(0x80 | ((c >> 6) & 0x3F)); *to += (char)(0x80 | (c & 0x3F)); }
    if (use_ == AS_TEXT && out_.size() >= (64u << 10)) flush_text();
  }
  void raw(unsigned char c) { if (use_ != AS_META || raw_over_) return; if (raw_.size() >= 4096) { raw_over_ = true; return; } raw_ += (char)c; }
  // A value starts here (its first byte is c).
  void begin_value(unsigned char c) {
    if (c == '{' || c == '[') {
      st_k_.push_back({(char)c, "", 0});
      if (c == '[' && st_k_.size() == 2 && st_k_[0].t == '{' && st_k_[0].key == "rows") saw_rows_ = true;
      if (c == '{' && at_element()) { row_idx_ = -1; meta_.clear(); row_has_text_ = false; rows++; }
      st_ = c == '{' ? KEY_OR_END : VALUE_OR_END;
      return;
    }
    const bool meta = at_row_fields() || (at_element() && st_k_[2].key == "row_idx");
    if (c == '"') {
      if (at_row_fields() && st_k_[3].key == "text" && !row_has_text_) {  // (a second "text" in one row is skipped)
        use_ = AS_TEXT; row_has_text_ = true; texts++;
        began_ = row_no();
        if (on_begin) on_begin(began_);
      } else use_ = meta ? AS_META : NONE;
      raw_.clear(); raw_over_ = false; raw(c);
      st_ = STRING;
      return;
    }
    if (c == '-' || (c >= '0' && c <= '9') || c == 't' || c == 'f' || c == 'n') {
      use_ = meta ? AS_META : NONE;
      raw_.clear(); raw_over_ = false; scalar_.assign(1, (char)c); raw(c);
      st_ = SCALAR;
      return;
    }
    fail(std::string("unexpected '") + (char)c + "' where a JSON value starts");
  }
  void value_done() {
    if (use_ == AS_META && !raw_over_) {
      const Frame& f = st_k_.back();
      if (at_element() && f.key == "row_idx") row_idx_ = atoll(raw_.c_str());
      else meta_ += (meta_.empty() ? "" : ",") + jquote(f.key) + ":" + raw_;
    }
    if (use_ == AS_TEXT) flush_text();
    use_ = NONE;
    st_ = st_k_.empty() ? DONE : AFTER;
  }
  static bool number(const std::string& t) {  // -?(0|[1-9][0-9]*)(.[0-9]+)?([eE][+-]?[0-9]+)?
    size_t i = 0, n = t.size();
    auto digits = [&] { size_t a = i; while (i < n && isdigit((unsigned char)t[i])) i++; return i > a; };
    if (i < n && t[i] == '-') i++;
    if (i < n && t[i] == '0') i++; else if (!digits()) return false;
    if (i < n && t[i] == '.') { i++; if (!digits()) return false; }
    if (i < n && (t[i] == 'e' || t[i] == 'E')) { i++; if (i < n && (t[i] == '+' || t[i] == '-')) i++; if (!digits()) return false; }
    return i == n;
  }
  void end_scalar() {
    static const char* lits[] = {"true", "false", "null"};
    bool ok = false;
    if (scalar_[0] == 't' || scalar_[0] == 'f' || scalar_[0] == 'n') { for (auto l : lits) ok = ok || scalar_ == l; }
    else ok = number(scalar_);
    if (!ok) { fail("a malformed JSON scalar: " + scalar_.substr(0, 40)); return; }
    value_done();
  }
  void close(unsigned char c) {
    if (st_k_.empty() || st_k_.back().t != (c == '}' ? '{' : '[')) { fail(std::string("an unmatched '") + (char)c + "'"); return; }
    const bool element = c == '}' && at_element();
    st_k_.pop_back();
    if (element && row_has_text_ && on_end) on_end(began_, "{" + meta_ + "}");
    st_ = st_k_.empty() ? DONE : AFTER;
  }
  void step(unsigned char c) {
    switch (st_) {
      case VALUE: case VALUE_OR_END:
        if (isspace(c)) return;
        if (st_ == VALUE_OR_END && c == ']') { close(c); return; }
        begin_value(c);
        return;
      case KEY_OR_END: case KEY:
        if (isspace(c)) return;
        if (st_ == KEY_OR_END && c == '}') { close(c); return; }
        if (c != '"') { fail("an object key must be a string"); return; }
        key_.clear(); use_ = AS_KEY; st_ = STRING;
        return;
      case COLON:
        if (isspace(c)) return;
        if (c != ':') { fail("a ':' must follow an object key"); return; }
        st_ = VALUE;
        return;
      case AFTER:
        if (isspace(c)) return;
        if (c == ',') {
          if (st_k_.back().t == '{') st_ = KEY;
          else { st_k_.back().index++; st_ = VALUE; }
          return;
        }
        if (c == '}' || c == ']') { close(c); return; }
        fail(std::string("unexpected '") + (char)c + "' after a value");
        return;
      case STRING:
        raw(c);
        if (c == '"') {
          if (use_ == AS_KEY) { st_k_.back().key = key_.size() > 256 ? std::string() : key_; use_ = NONE; st_ = COLON; return; }
          value_done();
          return;
        }
        if (c == '\\') { st_ = ESC; return; }
        if (use_ == AS_TEXT) { out_ += (char)c; if (out_.size() >= (64u << 10)) flush_text(); }
        else if (use_ == AS_KEY && key_.size() <= 256) key_ += (char)c;
        return;
      case ESC:
        raw(c);
        switch (c) {
          case '"': put_utf8('"'); break; case '\\': put_utf8('\\'); break; case '/': put_utf8('/'); break;
          case 'b': put_utf8('\b'); break; case 'f': put_utf8('\f'); break; case 'n': put_utf8('\n'); break;
          case 'r': put_utf8('\r'); break; case 't': put_utf8('\t'); break;
          case 'u': code_ = 0; hex_left_ = 4; st_ = UHEX; return;
          default: fail("a bad escape in a JSON string"); return;
        }
        st_ = STRING;
        return;
      case UHEX: {
        raw(c);
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) { fail("a bad \\u escape in a JSON string"); return; }
        code_ = code_ * 16 + (unsigned)v;
        if (--hex_left_) return;
        if (high_) {  // after a high half: a low half makes the pair one code point
          if (code_ >= 0xDC00 && code_ <= 0xDFFF) { put_utf8(0x10000 + ((high_ - 0xD800) << 10) + (code_ - 0xDC00)); high_ = 0; st_ = STRING; return; }
          put_utf8(0xFFFD);  // else the high half is no character, and this escape is read afresh (as the engine's Parser does)
          high_ = 0;
        }
        if (code_ >= 0xD800 && code_ <= 0xDBFF) { high_ = code_; st_ = ULOW_BS; return; }
        put_utf8(code_ >= 0xDC00 && code_ <= 0xDFFF ? 0xFFFD : code_);  // a lone low half is no character either
        st_ = STRING;
        return;
      }
      case ULOW_BS:  // after a high half: its low half's "\u", or the string goes on without one
        if (c == '\\') { raw(c); st_ = ULOW_U; return; }
        put_utf8(0xFFFD); high_ = 0; st_ = STRING; step(c);
        return;
      case ULOW_U:
        if (c == 'u') { raw(c); code_ = 0; hex_left_ = 4; st_ = UHEX; return; }
        put_utf8(0xFFFD); high_ = 0; st_ = ESC; step(c);  // "\x" after a high half: the half replaced, the escape read
        return;
      case SCALAR:
        if (isalnum(c) || c == '+' || c == '-' || c == '.') {
          if (scalar_.size() >= 1024) { fail("a JSON scalar over 1 KiB"); return; }
          scalar_ += (char)c; raw(c);
          return;
        }
        end_scalar();
        if (err_.empty()) step(c);
        return;
      case DONE:
        if (!isspace(c)) fail("more after the answer's JSON");
        return;
    }
  }
};

}  // namespace stream
}  // namespace
