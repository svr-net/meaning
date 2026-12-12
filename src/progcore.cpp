// The program core shared by the synaptic program (src/synaptic.cpp): raw DEFLATE (RFC 1951) with a preset dictionary,
// CRC-32 and FNV, the symbol pool's string coding, a decoded op (Ins), a branch's versions as a stream (Each), the reasoner's
// answers read element by element and digested (Asked), the classical knowledge base swapped in for a compile (with_kb), the
// guardrail lanes with their chunks and exact products (classical and as product states on the QPU simulator), exact decimal
// comparison of rule bounds, and the reasoner re-run over records in every engine mode (reexec). Included by meaning.cpp
// after engine.cpp and before synaptic.cpp; not compiled alone.
#include <queue>

namespace {
namespace mm {


// ---------------------------------------------------------------- CRC-32 and FNV
uint32_t g_crc_table[256];
actor::Once g_crc_once;
uint32_t crc32(const std::string& s, size_t n) {
  uint32_t* T = g_crc_table;
  g_crc_once.run([T] {
    for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; T[i] = c; }
  });
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; i++) c = T[(c ^ (unsigned char)s[i]) & 0xff] ^ (c >> 8);
  return ~c;
}
uint32_t fnv32(const std::string& s) { uint32_t h = 2166136261u; for (unsigned char c : s) { h ^= c; h *= 16777619u; } return h; }
uint64_t fnv(const std::string& s) { return rec::fnv64(s.data(), s.size()); }
std::string hex16(uint64_t x) { char b[20]; snprintf(b, sizeof b, "%016llx", (unsigned long long)x); return b; }

// ---------------------------------------------------------------- raw DEFLATE (RFC 1951)
namespace z {
const uint16_t kLBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t kLExt[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint8_t kDExt[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
const uint8_t kClOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
int lcode(int len) { int i = 28; while (kLBase[i] > len) i--; return i; }
int dcode(int d) { int i = 29; while (kDBase[i] > d) i--; return i; }

struct BitW {
  std::string o;
  uint64_t acc = 0;
  int n = 0;
  void put(uint32_t v, int bits) { acc |= (uint64_t)v << n; n += bits; while (n >= 8) { o += (char)(acc & 0xff); acc >>= 8; n -= 8; } }
  void align() { if (n) put(0, 8 - n); }
};
// Code lengths of a Huffman code for `freq`, at most `maxbits` long (lengths enforced as in miniz: overflowing codes move to
// the longest length, then shorter ones are split until the Kraft sum is exact; the least frequent symbols get the longest).
void lengths(const std::vector<uint32_t>& freq, int maxbits, std::vector<uint8_t>& len) {
  len.assign(freq.size(), 0);
  std::vector<int> syms;
  for (size_t i = 0; i < freq.size(); i++) if (freq[i]) syms.push_back((int)i);
  if (syms.empty()) return;
  if (syms.size() == 1) { len[syms[0]] = 1; return; }
  struct Node { uint64_t f; int parent; };
  std::vector<Node> nodes;
  using Q = std::pair<uint64_t, int>;
  std::priority_queue<Q, std::vector<Q>, std::greater<Q>> pq;
  for (int s : syms) { pq.push({freq[s], (int)nodes.size()}); nodes.push_back({freq[s], -1}); }
  while (pq.size() > 1) {
    const Q a = pq.top(); pq.pop();
    const Q b = pq.top(); pq.pop();
    const int p = (int)nodes.size();
    nodes.push_back({a.first + b.first, -1});
    nodes[a.second].parent = p; nodes[b.second].parent = p;
    pq.push({a.first + b.first, p});
  }
  int count[64] = {0};
  for (size_t i = 0; i < syms.size(); i++) {
    int d = 0;
    for (int x = (int)i; nodes[x].parent >= 0; x = nodes[x].parent) d++;
    count[std::min(d, maxbits)]++;
  }
  uint32_t total = 0;
  for (int i = 1; i <= maxbits; i++) total += (uint32_t)count[i] << (maxbits - i);
  while (total != (1u << maxbits)) {
    count[maxbits]--;
    for (int i = maxbits - 1; i > 0; i--) if (count[i]) { count[i]--; count[i + 1] += 2; break; }
    total--;
  }
  std::vector<int> order(syms);
  std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return freq[a] < freq[b]; });  // least frequent first
  size_t k = 0;
  for (int l = maxbits; l >= 1; l--) for (int c = 0; c < count[l]; c++) len[order[k++]] = (uint8_t)l;
}
void codes(const std::vector<uint8_t>& len, std::vector<uint16_t>& code) {
  int bl[16] = {0};
  for (uint8_t l : len) bl[l]++;
  bl[0] = 0;
  int next[16] = {0}, c = 0;
  for (int b = 1; b < 16; b++) { c = (c + bl[b - 1]) << 1; next[b] = c; }
  code.assign(len.size(), 0);
  for (size_t s = 0; s < len.size(); s++)
    if (len[s]) {
      uint32_t v = next[len[s]]++, r = 0;
      for (int i = 0; i < len[s]; i++) { r = (r << 1) | (v & 1); v >>= 1; }
      code[s] = (uint16_t)r;
    }
}
struct Tok { uint16_t len, dist; uint8_t lit; };

// final false: no block is the last, and the stream ends on an empty stored block (a sync flush, byte-aligned), so another
// stream's blocks may follow it.
std::string deflate_from(const std::string& s, size_t start, bool final = true) {
  // LZ77 with hash chains (32 KiB window, lazy matching). The bytes before start are a preset dictionary: matches reach
  // back into them, and they are not emitted.
  const size_t n = s.size();
  std::vector<Tok> toks;
  toks.reserve(n / 2 + 16);
  const int HB = 15, kMaxChain = 512;
  std::vector<int> head((size_t)1 << HB, -1), prev(n, -1);
  auto h3 = [&](size_t i) { uint32_t v = (uint8_t)s[i] | (uint8_t)s[i + 1] << 8 | (uint8_t)s[i + 2] << 16; return (v * 2654435761u) >> (32 - HB); };
  auto insert = [&](size_t i) { if (i + 2 < n) { const uint32_t h = h3(i); prev[i] = head[h]; head[h] = (int)i; } };
  auto match = [&](size_t i, int& best_d) {
    int best = 0;
    if (i + 2 >= n) return 0;
    const size_t lim = std::min<size_t>(258, n - i);
    int chain = kMaxChain;
    for (int j = head[h3(i)]; j >= 0 && chain-- > 0 && i - (size_t)j <= 32768; j = prev[j]) {
      if ((size_t)j >= i) continue;
      if (s[j + best] != s[i + best]) continue;
      size_t l = 0;
      while (l < lim && s[j + l] == s[i + l]) l++;
      if ((int)l > best) { best = (int)l; best_d = (int)(i - j); if (l == lim) break; }
    }
    return best >= 3 ? best : 0;
  };
  for (size_t k = start > 32768 ? start - 32768 : 0; k < start; k++) insert(k);
  size_t i = start;
  while (i < n) {
    int d = 0;
    const int l = match(i, d);
    if (l && l < 32 && i + 1 < n) {  // lazy: a longer match one byte on wins
      insert(i);
      int d2 = 0;
      const int l2 = match(i + 1, d2);
      if (l2 > l) { toks.push_back({0, 0, (uint8_t)s[i]}); i++; continue; }
      toks.push_back({(uint16_t)l, (uint16_t)d, 0});
      for (size_t k = 1; k < (size_t)l; k++) insert(i + k);
      i += l;
      continue;
    }
    if (l) { toks.push_back({(uint16_t)l, (uint16_t)d, 0}); for (size_t k = 0; k < (size_t)l; k++) insert(i + k); i += l; continue; }
    insert(i);
    toks.push_back({0, 0, (uint8_t)s[i]});
    i++;
  }
  // Blocks of up to 16K tokens, each dynamic, fixed or stored, whichever is smallest.
  BitW w;
  const size_t kBlock = 16384;
  size_t byte_at = start;
  auto sync = [&] { w.put(0, 1); w.put(0, 2); w.align(); w.put(0, 16); w.put(0xffff, 16); };
  if (toks.empty()) {
    if (final) { w.put(1, 1); w.put(1, 2); w.put(0, 7); w.align(); }  // one empty fixed block
    else sync();
    return w.o;
  }
  for (size_t t0 = 0; t0 < toks.size(); t0 += kBlock) {
    const size_t t1 = std::min(toks.size(), t0 + kBlock);
    const bool last = t1 == toks.size() && final;
    std::vector<uint32_t> lf(286, 0), df(30, 0);
    size_t bytes = 0;
    for (size_t t = t0; t < t1; t++) {
      if (!toks[t].len) { lf[toks[t].lit]++; bytes++; continue; }
      lf[257 + lcode(toks[t].len)]++; df[dcode(toks[t].dist)]++; bytes += toks[t].len;
    }
    lf[256] = 1;
    std::vector<uint8_t> ll, dl;
    lengths(lf, 15, ll);
    lengths(df, 15, dl);
    if (std::all_of(dl.begin(), dl.end(), [](uint8_t x) { return x == 0; })) dl[0] = 1;
    int hlit = 286; while (hlit > 257 && !ll[hlit - 1]) hlit--;
    int hdist = 30; while (hdist > 1 && !dl[hdist - 1]) hdist--;
    std::vector<uint8_t> all(ll.begin(), ll.begin() + hlit);
    all.insert(all.end(), dl.begin(), dl.begin() + hdist);
    struct Rle { uint8_t sym, bits; uint8_t val; };
    std::vector<Rle> rle;
    for (size_t a = 0; a < all.size();) {
      size_t b = a;
      while (b < all.size() && all[b] == all[a]) b++;
      size_t r = b - a;
      if (all[a] == 0) {
        while (r >= 11) { const size_t k = std::min<size_t>(r, 138); rle.push_back({18, 7, (uint8_t)(k - 11)}); r -= k; }
        if (r >= 3) { rle.push_back({17, 3, (uint8_t)(r - 3)}); r = 0; }
        while (r--) rle.push_back({0, 0, 0});
      } else {
        rle.push_back({all[a], 0, 0}); r--;
        while (r >= 3) { const size_t k = std::min<size_t>(r, 6); rle.push_back({16, 2, (uint8_t)(k - 3)}); r -= k; }
        while (r--) rle.push_back({all[a], 0, 0});
      }
      a = b;
    }
    std::vector<uint32_t> cf(19, 0);
    for (auto& x : rle) cf[x.sym]++;
    std::vector<uint8_t> cl;
    lengths(cf, 7, cl);
    int hclen = 19; while (hclen > 4 && !cl[kClOrder[hclen - 1]]) hclen--;
    // Sizes in bits.
    auto data_bits = [&](const std::vector<uint8_t>& L, const std::vector<uint8_t>& D) {
      uint64_t b = L[256];
      for (size_t t = t0; t < t1; t++) {
        if (!toks[t].len) { b += L[toks[t].lit]; continue; }
        const int lc = lcode(toks[t].len), dc = dcode(toks[t].dist);
        b += L[257 + lc] + kLExt[lc] + D[dc] + kDExt[dc];
      }
      return b;
    };
    uint64_t dyn = 3 + 14 + 3 * (uint64_t)hclen;
    for (auto& x : rle) dyn += cl[x.sym] + x.bits;
    dyn += data_bits(ll, dl);
    std::vector<uint8_t> fl(288), fd(30, 5);
    for (int k = 0; k < 288; k++) fl[k] = k < 144 ? 8 : k < 256 ? 9 : k < 280 ? 7 : 8;
    const uint64_t fix = 3 + data_bits(fl, fd);
    const uint64_t sto = (bytes / 65535 + 1) * 40 + bytes * 8 + 8;
    if (sto < dyn && sto < fix) {
      for (size_t off = 0; off < bytes || off == 0;) {
        const size_t k = std::min<size_t>(65535, bytes - off);
        const bool fin = last && off + k == bytes;
        w.put(fin ? 1 : 0, 1); w.put(0, 2); w.align();
        w.put((uint32_t)k, 16); w.put((uint32_t)(~k & 0xffff), 16);
        w.o.append(s, byte_at + off, k);
        off += k;
        if (off >= bytes) break;
      }
    } else {
      const bool use_dyn = dyn <= fix;
      std::vector<uint8_t> L = use_dyn ? ll : fl, D = use_dyn ? dl : fd;
      std::vector<uint16_t> lc, dc;
      codes(L, lc); codes(D, dc);
      w.put(last ? 1 : 0, 1);
      w.put(use_dyn ? 2 : 1, 2);
      if (use_dyn) {
        std::vector<uint16_t> cc;
        codes(cl, cc);
        w.put(hlit - 257, 5); w.put(hdist - 1, 5); w.put(hclen - 4, 4);
        for (int k = 0; k < hclen; k++) w.put(cl[kClOrder[k]], 3);
        for (auto& x : rle) { w.put(cc[x.sym], cl[x.sym]); if (x.bits) w.put(x.val, x.bits); }
      }
      for (size_t t = t0; t < t1; t++) {
        if (!toks[t].len) { w.put(lc[toks[t].lit], L[toks[t].lit]); continue; }
        const int l = lcode(toks[t].len), d = dcode(toks[t].dist);
        w.put(lc[257 + l], L[257 + l]);
        if (kLExt[l]) w.put(toks[t].len - kLBase[l], kLExt[l]);
        w.put(dc[d], D[d]);
        if (kDExt[d]) w.put(toks[t].dist - kDBase[d], kDExt[d]);
      }
      w.put(lc[256], L[256]);
    }
    byte_at += bytes;
  }
  if (!final) sync();
  w.align();
  return w.o;
}
std::string deflate(const std::string& s) { return deflate_from(s, 0); }
// DEFLATE of body with dict (its last 32 KiB) as the preset window (synaptic segments: the previous bodies). A body over one
// chunk is compressed a chunk at a time in one fused launch (pigz's way): each chunk has the 32 KiB before it as its window,
// and every chunk but the last ends on a sync flush, so the chunks' bytes joined are one stream, read as any other. The
// chunks are fixed, so the bytes are the same however many lanes ran them; a body of one chunk is compressed as before.
const size_t kDeflateChunk = (size_t)1 << 20;
// The chunks of body's stream: c's bytes into out[c] (its window: the 32 KiB before it, the first's the dictionary d).
void deflate_chunk(const std::string& d, const std::string& body, size_t c, size_t n, std::string& out) {
  const size_t at = c * kDeflateChunk, len = std::min(kDeflateChunk, body.size() - at);
  std::string w = c ? body.substr(at - 32768, 32768) : d;
  const size_t from = w.size();
  w.append(body, at, len);
  out = deflate_from(w, from, c + 1 == n);
}
std::string joined(std::vector<std::string>& out) {
  size_t total = 0;
  for (auto& o : out) total += o.size();
  std::string r;
  r.reserve(total);
  for (auto& o : out) { r += o; std::string().swap(o); }
  return r;
}
std::string window_of(const std::string& dict) { return dict.size() > 32768 ? dict.substr(dict.size() - 32768) : dict; }
std::string deflate_dict(const std::string& dict, const std::string& body) {
  const std::string d = window_of(dict);
  if (body.size() <= kDeflateChunk) return deflate_from(d + body, d.size());
  const size_t n = (body.size() + kDeflateChunk - 1) / kDeflateChunk;
  std::vector<std::string> out(n);
  actor::parallel_for(n, 1, [&](size_t b, size_t e) { for (size_t c = b; c < e; c++) deflate_chunk(d, body, c, n, out[c]); });
  return joined(out);
}
// deflate_dict started on the helper actors now, while the caller goes on; take() has the caller run the chunks still left
// and returns the stream (the same bytes). dict and body are read until then.
class DeflateLater {
  std::string d_;
  const std::string& body_;
  size_t n_;
  std::vector<std::string> out_;
  struct Run {
    DeflateLater* z;
    void operator()(size_t b, size_t e) const { for (size_t c = b; c < e; c++) deflate_chunk(z->d_, z->body_, c, z->n_, z->out_[c]); }
  };
  actor::Background<Run> job_;
 public:
  DeflateLater(const std::string& dict, const std::string& body)
      : d_(window_of(dict)), body_(body), n_(body.size() <= kDeflateChunk ? 1 : (body.size() + kDeflateChunk - 1) / kDeflateChunk), out_(n_),
        job_(body.size() <= kDeflateChunk ? 0 : n_, 1, Run{this}) {}
  std::string take() {
    if (body_.size() <= kDeflateChunk) return deflate_from(d_ + body_, d_.size());
    job_.join();
    return joined(out_);
  }
};

// Inflate (canonical decoding, as zlib's puff): stops at the final block; fails on a bad or truncated stream, or when the
// output would pass `limit` bytes.
struct BitR {
  const std::string& s;
  size_t i = 0;
  uint32_t acc = 0;
  int cnt = 0;
  bool bad = false;
  explicit BitR(const std::string& x) : s(x) {}
  uint32_t bits(int need) {
    uint32_t v = acc;
    while (cnt < need) {
      if (i >= s.size()) { bad = true; return 0; }
      v |= (uint32_t)(unsigned char)s[i++] << cnt;
      cnt += 8;
    }
    acc = v >> need; cnt -= need;
    return v & ((1u << need) - 1);
  }
};
struct Huff { short count[16] = {0}; std::vector<short> sym; };
Huff g_fixed_lit, g_fixed_dist;  // the fixed Huffman codes, built once (actor::Once) on first use
bool build(Huff& h, const uint8_t* len, int n) {
  h.sym.assign(n, 0);
  for (int k = 0; k < 16; k++) h.count[k] = 0;
  for (int s = 0; s < n; s++) h.count[len[s]]++;
  if (h.count[0] == n) return true;
  int left = 1;
  for (int l = 1; l < 16; l++) { left <<= 1; left -= h.count[l]; if (left < 0) return false; }  // over-subscribed
  short offs[16] = {0};
  for (int l = 1; l < 15; l++) offs[l + 1] = offs[l] + h.count[l];
  for (int s = 0; s < n; s++) if (len[s]) h.sym[offs[len[s]]++] = (short)s;
  return true;
}
int decode(BitR& r, const Huff& h) {
  int code = 0, first = 0, index = 0;
  for (int l = 1; l < 16; l++) {
    code |= (int)r.bits(1);
    if (r.bad) return -1;
    const int c = h.count[l];
    if (code - c < first) return h.sym[index + (code - first)];
    index += c; first += c; first <<= 1; code <<= 1;
  }
  return -1;
}
// Appends to out (limit: out's size at most, after).
bool inflate_into(const std::string& in, std::string& out, size_t limit, std::string& why) {
  BitR r(in);
  static actor::Once once;
  Huff& fl = g_fixed_lit;
  Huff& fd = g_fixed_dist;
  once.run([&] {
    uint8_t l[288];
    for (int k = 0; k < 288; k++) l[k] = k < 144 ? 8 : k < 256 ? 9 : k < 280 ? 7 : 8;
    build(fl, l, 288);
    uint8_t d[30];
    for (int k = 0; k < 30; k++) d[k] = 5;
    build(fd, d, 30);
  });
  auto codes_ = [&](const Huff& L, const Huff& D) {
    for (;;) {
      int sym = decode(r, L);
      if (sym < 0) { why = r.bad ? "truncated deflate stream" : "bad deflate code"; return false; }
      if (sym < 256) { if (out.size() >= limit) { why = "deflate stream longer than its header says"; return false; } out += (char)sym; continue; }
      if (sym == 256) return true;
      sym -= 257;
      if (sym >= 29) { why = "bad deflate length"; return false; }
      const int len = kLBase[sym] + (int)r.bits(kLExt[sym]);
      const int ds = decode(r, D);
      if (ds < 0 || ds >= 30) { why = r.bad ? "truncated deflate stream" : "bad deflate distance"; return false; }
      const size_t dist = kDBase[ds] + r.bits(kDExt[ds]);
      if (r.bad) { why = "truncated deflate stream"; return false; }
      if (dist > out.size()) { why = "deflate distance too far back"; return false; }
      if (out.size() + len > limit) { why = "deflate stream longer than its header says"; return false; }
      for (int k = 0; k < len; k++) out += out[out.size() - dist];
    }
  };
  for (bool last = false; !last;) {
    last = r.bits(1);
    const int type = (int)r.bits(2);
    if (r.bad) { why = "truncated deflate stream"; return false; }
    if (type == 0) {
      r.acc = 0; r.cnt = 0;
      if (r.i + 4 > in.size()) { why = "truncated deflate stream"; return false; }
      const unsigned len = (unsigned char)in[r.i] | (unsigned char)in[r.i + 1] << 8, nlen = (unsigned char)in[r.i + 2] | (unsigned char)in[r.i + 3] << 8;
      r.i += 4;
      if (len != (~nlen & 0xffff)) { why = "bad stored block"; return false; }
      if (r.i + len > in.size()) { why = "truncated deflate stream"; return false; }
      if (out.size() + len > limit) { why = "deflate stream longer than its header says"; return false; }
      out.append(in, r.i, len);
      r.i += len;
    } else if (type == 1) {
      if (!codes_(fl, fd)) return false;
    } else if (type == 2) {
      const int nlen = (int)r.bits(5) + 257, ndist = (int)r.bits(5) + 1, ncode = (int)r.bits(4) + 4;
      if (r.bad || nlen > 286 || ndist > 30) { why = "bad deflate header"; return false; }
      uint8_t lens[320] = {0};
      for (int k = 0; k < ncode; k++) lens[kClOrder[k]] = (uint8_t)r.bits(3);
      Huff lc;
      if (!build(lc, lens, 19)) { why = "bad deflate header"; return false; }
      uint8_t ld[320] = {0};
      for (int k = 0; k < nlen + ndist;) {
        int sym = decode(r, lc);
        if (sym < 0) { why = r.bad ? "truncated deflate stream" : "bad deflate header"; return false; }
        if (sym < 16) { ld[k++] = (uint8_t)sym; continue; }
        int rep = 0;
        uint8_t v = 0;
        if (sym == 16) { if (!k) { why = "bad deflate header"; return false; } v = ld[k - 1]; rep = 3 + (int)r.bits(2); }
        else if (sym == 17) rep = 3 + (int)r.bits(3);
        else rep = 11 + (int)r.bits(7);
        if (k + rep > nlen + ndist) { why = "bad deflate header"; return false; }
        while (rep--) ld[k++] = v;
      }
      Huff L, D;
      if (!build(L, ld, nlen) || !build(D, ld + nlen, ndist)) { why = "bad deflate header"; return false; }
      if (!codes_(L, D)) return false;
    } else { why = "bad deflate block type"; return false; }
  }
  return true;
}
bool inflate(const std::string& in, std::string& out, size_t limit, std::string& why) { out.clear(); return inflate_into(in, out, limit, why); }
// A stream deflate_dict made, with the same dictionary.
bool inflate_dict(const std::string& in, const std::string& dict, std::string& out, size_t limit, std::string& why) {
  std::string o = dict.size() > 32768 ? dict.substr(dict.size() - 32768) : dict;
  const size_t d = o.size();
  if (!inflate_into(in, o, limit + d, why)) return false;
  out = o.substr(d);
  return true;
}
}  // namespace z

// A decoded op: its strings (slots, ids, doubles' decimals, list items) and integers in schema order; b for raw bytes.
struct Ins {
  uint8_t op = 0;
  std::vector<std::string> s;
  std::vector<int64_t> n;
  std::string b;
  bool operator==(const Ins& o) const { return op == o.op && s == o.s && n == o.n && b == o.b; }
};
std::string dbl(double x) {  // the shortest decimal that reads back as x
  char b[40];
  for (int p = 15; p <= 17; p++) { snprintf(b, sizeof b, "%.*g", p, x); if (strtod(b, nullptr) == x) break; }
  return b;
}
double num_of(const std::string& s) { return strtod(s.c_str(), nullptr); }
bool is_hex40(const std::string& s) {
  if (s.size() != 40) return false;
  for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}
std::string unhex(const std::string& h) { std::string o; for (size_t i = 0; i + 1 < h.size(); i += 2) o += (char)std::stoi(h.substr(i, 2), nullptr, 16); return o; }
std::string tohex(const std::string& raw) { static const char* d = "0123456789abcdef"; std::string o; for (unsigned char c : raw) { o += d[c >> 4]; o += d[c & 15]; } return o; }
uint64_t u64_of(const std::string& s) { return strtoull(s.c_str(), nullptr, 16); }

// The delta state that times, offsets and monomials are coded against, advanced after every op (kept ops of a delta too).

// A pool string: its length times two, then its bytes; a lowercase hex string (ids, hashes) goes packed, two digits a byte,
// with the low bit set.
bool packable(const std::string& s) {
  if (s.size() < 8 || s.size() % 2) return false;
  for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}
void pool_put(rec::Out& o, const std::string& s) {
  if (packable(s)) { o.u((s.size() / 2) << 1 | 1); o.b += unhex(s); }
  else { o.u((uint64_t)s.size() << 1); o.b += s; }
}
bool pool_get(rec::In& in, std::string& s) {
  const uint64_t l = in.u();
  if (!in.ok || (l >> 1) > in.b.size() - in.i) { in.ok = false; return false; }
  s = in.b.substr(in.i, l >> 1);
  in.i += l >> 1;
  if (l & 1) s = tohex(s);
  return true;
}

struct Version { std::string ref, commit, source, record; long long time = 0; bool has_source = false; };
// A branch's versions as a stream: each(fn) hands fn one commit's versions at a time, in history order (fn may move them
// out; it returns false to stop), and returns false if they could not be read. A compiler may pull it more than once.
using Each = std::function<bool(const std::function<bool(std::vector<Version>&)>&)>;
// The versions in memory as a stream, one commit at a time (a version outside any commit is a group of its own).
Each each_of(const std::vector<Version>& vs) {
  return [&vs](const std::function<bool(std::vector<Version>&)>& fn) {
    std::vector<Version> g;
    for (size_t i = 0; i < vs.size(); i++) {
      g.push_back(vs[i]);
      if (i + 1 == vs.size() || vs[i + 1].commit != vs[i].commit || vs[i + 1].commit.empty() || vs[i].commit.empty()) {
        if (!fn(g)) return true;
        g.clear();
      }
    }
    return true;
  };
}

Ins mk(uint8_t op, std::vector<std::string> s = {}, std::vector<int64_t> n = {}, std::string b = "") { Ins x; x.op = op; x.s = std::move(s); x.n = std::move(n); x.b = std::move(b); return x; }

// ---- the reasoner's answers, projected: what the VM can recompute from the ops, as sorted lines
std::string idof(const J& x) { return x.t == 'o' ? x.at("id").s : x.t == 's' ? x.s : ""; }
std::string key_of(const J& x) {  // a what-if finding, by what it names
  std::string k;
  auto add = [&](const std::string& s) { if (!s.empty()) k += (k.empty() ? "" : "|") + s; };
  add(idof(x.at("rule"))); add(idof(x.at("statement"))); add(idof(x.at("evidence"))); add(x.at("edge").s);
  std::string es;
  for (auto& e : x.at("entities").a) es += (es.empty() ? "" : ",") + e.s;
  add(es);
  return k;
}
// ---- a reasoner answer the size of the knowledge, read without its whole tree ----
// The end of the JSON value at s[i] (just past it), or npos if it is not well formed.
size_t json_skip(const std::string& s, size_t i) {
  const size_t npos = std::string::npos;
  while (i < s.size() && isspace((unsigned char)s[i])) i++;
  if (i >= s.size()) return npos;
  if (s[i] == '"') {
    for (i++; i < s.size(); i++) { if (s[i] == '\\') i++; else if (s[i] == '"') return i + 1; }
    return npos;
  }
  if (s[i] == '{' || s[i] == '[') {
    int depth = 0;
    for (; i < s.size(); i++) {
      const char c = s[i];
      if (c == '"') {
        for (i++; i < s.size() && s[i] != '"'; i++) if (s[i] == '\\') i++;
        if (i >= s.size()) return npos;
      } else if (c == '{' || c == '[') depth++;
      else if ((c == '}' || c == ']') && --depth == 0) return i + 1;
    }
    return npos;
  }
  while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && !isspace((unsigned char)s[i])) i++;
  return i;
}
// Where the value of `key` starts in the JSON object s (its first member of that name, as J::at finds it), or npos; an
// empty key: where s's own value starts.
size_t json_value_at(const std::string& s, const char* key) {
  Parser p(s);
  p.ws();
  if (!*key) return p.i;
  if (p.i >= s.size() || s[p.i] != '{') return std::string::npos;
  p.i++;
  for (;;) {
    p.ws();
    if (p.i >= s.size() || s[p.i] != '"') return std::string::npos;
    const std::string k = p.str();
    p.ws();
    if (p.i >= s.size() || s[p.i] != ':') return std::string::npos;
    p.i++;
    p.ws();
    if (k == key) return p.i;
    const size_t e = json_skip(s, p.i);
    if (e == std::string::npos) return e;
    p.i = e;
    p.ws();
    if (p.i >= s.size() || s[p.i] != ',') return std::string::npos;
    p.i++;
  }
}
// The value of `key` in the JSON object s, parsed alone (null when it has none).
J json_field(const std::string& s, const char* key) {
  const size_t i = json_value_at(s, key);
  if (i == std::string::npos) return J();
  Parser p(s);
  p.i = i;
  return p.val();
}
// Calls f on each element of the array that is the value of `key` in s (an empty key: s is the array), each parsed alone,
// so an answer as large as the knowledge is never one tree in memory. Not an array: no elements (as J's .a would be).
void json_each(const std::string& s, const char* key, const std::function<void(const J&)>& f) {
  const size_t i = json_value_at(s, key);
  if (i == std::string::npos || i >= s.size() || s[i] != '[') return;
  Parser p(s);
  p.i = i + 1;
  for (bool first = true;; first = false) {
    p.ws();
    if (p.i >= s.size() || s[p.i] == ']') return;
    if (!first) {
      if (s[p.i] != ',') return;
      p.i++;
    }
    const J e = p.val();
    f(e);
  }
}
// A family's answer as sorted lines (what its digest is over), from the elements `each` hands over and the fields `field`
// gives: the one projection, over a parsed tree or over the answer's text read element by element.
std::string supersession_line(const J& h) { return "S|" + h.at("kind").s + "|" + idof(h.at("older")) + "|" + idof(h.at("newer")) + "|" + h.at("superseding_commit").s; }
template <class Each, class Field> std::vector<std::string> project_by(const std::string& family, const std::string& arg, Each each, Field field) {
  std::vector<std::string> v;
  if (family == "supersessions")
    each("hard", [&](const J& h) { v.push_back(supersession_line(h)); });
  else if (family == "conflicts")
    each("", [&](const J& c) { v.push_back("C|" + c.at("type").s + "|" + c.at("status").s + "|" + c.at("reason").s + "|" + idof(c.at("a")) + "|" + idof(c.at("b"))); });
  else if (family == "guardrails")
    each("facts", [&](const J& f) { v.push_back("G|" + f.at("id").s); });
  else if (family == "impact")
    each("nodes", [&](const J& n) { v.push_back("I|" + arg + "|" + n.at("entity").s + "|" + jstr(n.at("depth"))); });
  else if (family == "rule_bounds")
    each("violations", [&](const J& x) {
      v.push_back("B|" + x.at("certainty").s + "|" + idof(x.at("rule")) + "|" + idof(x.at("statement")) + "|" + x.at("about").s + "|" + x.at("allowed").at("comparator").s +
                  "|" + jstr(x.at("allowed").at("base_value")) + "|" + jstr(x.at("quantity").at("base_value")) + "|" + x.at("allowed").at("base_unit").s);
    });
  else if (family == "what_if") {
    v.push_back("W|" + arg + "|mergeable|" + (field("mergeable").d ? "true" : "false"));
    for (const char* dir : {"introduced", "resolved"})
      each(dir, [&](const J& x) { v.push_back("W|" + arg + "|" + dir + "|" + x.at("type").s + "|" + key_of(x)); });
  }
  std::sort(v.begin(), v.end());
  return v;
}
std::vector<std::string> project(const std::string& family, const std::string& arg, const J& j) {
  return project_by(
      family, arg, [&](const char* k, const std::function<void(const J&)>& f) { for (auto& x : (*k ? j.at(k) : j).a) f(x); }, [&](const char* k) { return j.at(k); });
}
// The same projection from the answer's text, an element at a time.
std::vector<std::string> project_text(const std::string& family, const std::string& arg, const std::string& json) {
  return project_by(
      family, arg, [&](const char* k, const std::function<void(const J&)>& f) { json_each(json, k, f); }, [&](const char* k) { return json_field(json, k); });
}
uint64_t lines_digest(const std::vector<std::string>& v) {  // the FNV-1a 64 of the lines, each ended by a newline
  uint64_t h = 1469598103934665603ULL;
  auto add = [&](const char* p, size_t n) { for (size_t i = 0; i < n; i++) { h ^= (unsigned char)p[i]; h *= 1099511628211ULL; } };
  for (auto& x : v) { add(x.data(), x.size()); add("\n", 1); }
  return h;
}

// The ops each family's answers come from. Impact runs from each root the program names. The guardrail select asks for every
// statement below the threshold (a limit past any knowledge base, so it is never cut at select's default 200): the VM
// recomputes all of them, and one long document has more than 200. The limit is a constant, so the op is the same text in
// every program, and a delta does not carry a new one.
constexpr const char* kEveryStatement = "1000000000";
struct AnswerOp { std::string family, op, arg; };
std::vector<AnswerOp> answer_ops(const std::vector<std::string>& roots, const std::vector<std::string>& presets, double t) {
  std::vector<AnswerOp> v = {{"supersessions", "supersessions", ""}, {"conflicts", "conflicts", ""},
                             {"guardrails", "select", "{\"effective_confidence_below\":" + dbl(t) + ",\"limit\":" + kEveryStatement + "}"},
                             {"guardrails", "audit", ""},
                             {"rule_bounds", "rule_violations", ""}, {"rule_bounds", "budgets", ""}};
  for (auto& r : roots) v.push_back({"impact", "impact.report", r});
  for (auto& p : presets) v.push_back({"what_if", "counterfactual", "preset:" + p});
  return v;
}
bool projected(const AnswerOp& a) { return a.op != "audit" && a.op != "budgets"; }
// An answer's digests as ANSWER records them: its text's, and its projection's (zero when the family has none). The text is
// hashed and read an element at a time, and the caller drops it: no answer is kept, or parsed whole.
struct AnswerDigest { uint64_t text = 0, proj = 0; };
AnswerDigest answer_digest(const AnswerOp& a, const std::string& json) {
  return {fnv(json), projected(a) ? lines_digest(project_text(a.family, a.arg.rfind("preset:", 0) == 0 ? a.arg.substr(7) : a.arg, json)) : 0};
}
// Each (op, arg) the reasoner was asked, with its answer's digests: an op that items and an answer both read is asked once.
struct Asked {
  std::map<std::string, AnswerDigest> digests;
  // The answer's text (for the items that read it); its digests are kept as the family `family` would record them.
  std::string ask(const std::string& family, const std::string& op, const std::string& arg) {
    std::string r = reason_impl(op, arg);
    digests[op + "\t" + arg] = answer_digest({family, op, arg}, r);
    return r;
  }
  // The supersessions' hard list, an element at a time: where the reasoner writes the answer in pieces it is hashed as it
  // comes and only the hard rows are read (the aging list, often most of it, is never held); else as ask reads it.
  void supersessions(const std::function<void(const J&)>& each) {
    if (!digest_streams("supersessions")) { json_each(ask("supersessions", "supersessions", ""), "hard", each); return; }
    std::vector<std::string> lines;
    const uint64_t text = reason_digest("supersessions", "", [&](const std::string& row) {
      Parser p(row);
      const J h = p.all();
      lines.push_back(supersession_line(h));
      each(h);
    });
    std::sort(lines.begin(), lines.end());
    digests["supersessions\t"] = {text, lines_digest(lines)};
  }
  AnswerDigest of(const AnswerOp& a) {
    auto it = digests.find(a.op + "\t" + a.arg);
    if (it != digests.end()) return it->second;
    // An answer without a projection is only hashed: written in pieces where the reasoner can, so it is never held whole.
    if (!projected(a)) return digests[a.op + "\t" + a.arg] = {reason_digest(a.op, a.arg), 0};
    // The guardrail select too: its projection is read from its statement rows, one at a time, as project_text reads them.
    if (a.family == "guardrails" && a.op == "select" && digest_streams(a.op)) {
      std::vector<std::string> lines;
      const uint64_t text = reason_digest(a.op, a.arg, [&](const std::string& row) { Parser p(row); lines.push_back("G|" + p.all().at("id").s); });
      std::sort(lines.begin(), lines.end());
      return digests[a.op + "\t" + a.arg] = {text, lines_digest(lines)};
    }
    return digests[a.op + "\t" + a.arg] = answer_digest(a, reason_impl(a.op, a.arg));
  }
};

// An engine session the page has open is closed for the knowledge swap and opened again after.
struct Classical {
  std::string resume;
  Classical() { if (eng::S.active) { resume = eng::g_begin_arg; eng::end_session(); } }
  ~Classical() { if (!resume.empty()) engine_op("engine.begin", resume); }
};
// Runs f with kb as the reasoner's knowledge (main; the fork is put aside), then puts everything back.
// keep_scan: kb's conflict scan buckets stay (a grower's knowledge, whose every change goes through changed(): its next
// commit's scan re-evaluates only the buckets that commit touched).
template <class F> void with_kb(KB& kb, F f, bool keep_scan = false) {
  KB fork = std::move(g_fork);
  const bool had = g_has_fork;
  g_fork = KB(); g_has_fork = false;
  std::swap(g_kb, kb);
  changed(g_kb, !keep_scan);
  f();
  std::swap(g_kb, kb);
  g_fork = std::move(fork); g_has_fork = had;
  changed(g_kb);
  if (keep_scan) changed(kb, false);
}
// Knowledge that lives in one workspace is reasoned over in that workspace (a FineWeb-Edu source alone reasons in
// "fineweb", not in main, where none of its statements would count); knowledge across workspaces, in main.
void own_workspace(KB& kb) {
  std::set<std::string> ws;
  for (auto& f : kb.facts) ws.insert(ws_of(kb, f.ctx));
  for (auto& e : kb.edges) ws.insert(ws_of(kb, e.ctx));
  kb.active_ws = ws.size() == 1 ? *ws.begin() : "main";
}
KB kb_of(const std::vector<std::pair<std::string, std::pair<std::string, long long>>>& recs) {  // record, (commit, time)
  KB kb;
  for (auto& r : recs) { Parser p(r.first); J j = p.all(); if (j.t == 'o') add_record(kb, j, r.second.first, (long)r.second.second); }
  own_workspace(kb);
  changed(kb);
  return kb;
}

// The guardrail lanes, their chunks and resolution (on g_kb, classical).
struct LaneC { std::string id; double base; std::vector<Reason> rs; };
std::vector<LaneC> lanes_now() {
  std::vector<LaneC> v;
  const Guards& g = qualified(g_kb);
  for (auto& f : g_kb.facts) {
    if (!f.current || !in_ws(g_kb, f.ctx)) continue;
    const Qual& q = qualify(g, f);
    v.push_back({f.id, f.conf, q.reasons});
  }
  return v;
}
// Chunks: at most 8 factors, split before a chunk's product would fall below 2^-60; fused into one exact 'c' rotation when the
// lane is far from the threshold's rounding boundary (relative margin), else one rotation per factor.
struct Chunk { size_t k; bool fused; };
std::vector<Chunk> chunks_of(double base, const std::vector<Reason>& rs, double boundary, double margin, int& exp2) {
  std::vector<Chunk> out;
  double m = base;
  int e = 0;
  m = std::frexp(m, &e);
  double prod = 1;
  size_t k = 0;
  for (auto& r : rs) {
    if (k == 8 || (k && prod * r.factor < std::ldexp(1.0, -60))) { out.push_back({k, false}); k = 0; prod = 1; }
    prod *= r.factor; k++;
    int ex = 0;
    m = std::frexp(m * r.factor, &ex);
    e += ex;
  }
  if (k || out.empty()) out.push_back({k, false});
  exp2 = e;
  const double c = e < -1060 ? 0 : std::ldexp(m, e);
  const bool far = boundary <= 0 || std::fabs(c - boundary) > margin * boundary;
  for (auto& ch : out) ch.fused = far && ch.k > 1;
  return out;
}

namespace dif {
uint64_t hash(const Ins& x) {
  std::string k(1, (char)x.op);
  for (auto& t : x.s) { k += t; k += '\x1f'; }
  k += '\x1e';
  for (auto n : x.n) { k += std::to_string(n); k += ','; }
  k += '\x1d';
  k += x.b;
  return fnv(k);
}
}  // namespace dif

struct Rehydrated { std::string ref, commit, source, record, record_id, reg_id, workspace; long long time = 0; bool has_source = false, has_record = false; };
struct Expanded {
  std::vector<Ins> ins;  // the program's ops, every capsule's own ops in place (SRC and REC left out)
  std::vector<Rehydrated> caps;
  bool records = false;  // every capsule's record came back, checked against its record id
  size_t source_bytes = 0, record_bytes = 0, with_source = 0;
};
std::string unlex(const std::string& lexeme) {
  const std::string quoted = "\"" + lexeme + "\"";  // named: a Parser keeps a reference to its input
  Parser p(quoted);
  const J j = p.all();
  return j.t == 's' ? j.s : lexeme;
}
// A source's id in formats 1 to 3 (1.x's ids, so a program written then names its sources as it did).
std::string v1_source_id(const std::string& commit, long long time, const std::string& ws, const std::string& source, const std::string& record_id) {
  return rec::sha1_hex("capsule\n" + commit + "\n" + std::to_string(time) + "\n" + ws + "\n" + source + "\n" + record_id).substr(0, 16);
}

struct Lane { std::string id; double base = 0; std::vector<Reason> rs; std::vector<Chunk> ch; int e2 = 0, neff = 0; };
int dec_cmp(const std::string& a, const std::string& b, bool& ok) {
  rec::Dec x, y, d;
  ok = rec::dec_parse(a, x) && rec::dec_parse(b, y) && rec::dec_add(x, rec::dec_neg(y), d);
  return !ok ? 0 : d.m > 0 ? 1 : d.m < 0 ? -1 : 0;
}
bool holds(int c, const std::string& cmp, bool& known) {
  known = true;
  if (cmp == "<=") return c <= 0;
  if (cmp == "<") return c < 0;
  if (cmp == ">=") return c >= 0;
  if (cmp == ">") return c > 0;
  if (cmp == "=" || cmp == "==") return c == 0;
  if (cmp == "!=") return c != 0;
  known = false;
  return true;
}
double value_of(double m, int e) { return m == 0 || e < -1060 ? 0 : std::ldexp(m, e); }
double round3(double c) { return std::max(0.05, std::round(c * 1000) / 1000); }
void product_classical(const Lane& l, double& m, int& e) {
  m = std::frexp(l.base, &e);
  for (auto& r : l.rs) { int x = 0; m = std::frexp(m * r.factor, &x); e += x; }
}
// Each chunk is one product state on the QPU simulator: the confidence wire (first chunk) and one wire per factor, or one
// exact 'c' rotation for a fused chunk; |amplitude|² of the read state is the chunk's product, exponents carried between.
void product_qpu(const Lane& l, double& m, int& e) {
  m = 0.5; e = 1;
  size_t i = 0;
  bool first = true;
  for (auto& c : l.ch) {
    std::vector<qpu::Angle> a;
    if (first) a.push_back(qr::sine_angle(l.base));
    if (c.fused) {
      double prod = 1;
      for (size_t k = 0; k < c.k; k++) prod *= l.rs[i + k].factor;
      qpu::Angle f;
      f.kind = 'c'; f.p = 1; f.q = 1; f.w = prod;
      a.push_back(f);
    } else
      for (size_t k = 0; k < c.k; k++) a.push_back(qr::discount_angle(l.rs[i + k]));
    i += c.k;
    const double v = qr::amplitude(a, 1, !first);
    int x = 0;
    m = std::frexp(m * v * v, &x);
    e += x;
    first = false;
  }
}
std::string fkey(const std::string& family, const std::string& arg) { return family + "\t" + arg; }

// ---------------------------------------------------------------- re-running the reasoner on the records
struct ModeRun { std::string mode, backend; size_t answers = 0, identical = 0, projections = 0, projections_identical = 0; std::vector<std::string> mismatches; J status; bool engine_match = true; };
ModeRun reexec(const Expanded& x, const std::vector<Ins>& answers, const std::string& mode) {
  ModeRun m;
  m.mode = mode;
  std::vector<std::pair<std::string, std::pair<std::string, long long>>> recs;
  for (auto& c : x.caps) recs.push_back({c.record, {c.commit, c.time}});
  KB kb = kb_of(recs);
  with_kb(kb, [&] {
    std::string ops;
    for (auto& a : answers) ops += (ops.empty() ? "" : ",") + std::string("[") + jquote(a.s[1]) + "," + jquote(a.s[2]) + "]";
    const std::string b = reason_impl("engine.begin", "{\"mode\":" + jquote(mode) + ",\"timings\":false,\"label\":\"program\",\"ops\":[" + ops + "]}");
    if (b.rfind("{\"error\"", 0) == 0) { m.mismatches.push_back("engine.begin: " + b); m.engine_match = false; return; }
    for (auto& a : answers) {
      const std::string r = reason_impl(a.s[1], a.s[2]);
      m.answers++;
      const bool same = hex16(fnv(r)) == a.s[3];
      if (same) m.identical++;
      if (a.s[4] != hex16(0)) {
        m.projections++;
        const std::string arg = a.s[0] == "what_if" ? a.s[2].substr(7) : a.s[2];
        if (hex16(lines_digest(project_text(a.s[0], arg, r))) == a.s[4]) m.projections_identical++;
        else if (m.mismatches.size() < 8) m.mismatches.push_back("projection " + a.s[1] + " " + a.s[2]);
      }
      if (!same && m.mismatches.size() < 8) m.mismatches.push_back(a.s[1] + (a.s[2].empty() ? "" : " " + a.s[2]));
    }
    const std::string st = reason_impl("engine.end", "");
    Parser ps(st);
    m.status = ps.all();
    m.backend = m.status.at("backend").s;
    if (mode == "parity") m.engine_match = m.status.at("match").t == 'b' && m.status.at("match").d;
  });
  return m;
}

std::vector<Version> demo_versions() {
  const auto ds = demo_ingest();
  return actor::parallel_map<Version>(ds.size(), 1, [&](size_t i) {
    const auto& s = ds[i];
    Version v; v.ref = s[1]; v.commit = s[2]; v.time = atoll(s[3].c_str()); v.source = s[4]; v.has_source = true; v.record = analyze_impl(s[4], s[1]);
    return v;
  });
}
}  // namespace mm
}  // namespace
