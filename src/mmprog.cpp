// Meaning micro-programs (.mmprog): a branch's ECGA capsules compiled into one compact, deterministic bytecode stream, with
// a frame that says what it is and checks itself. Included by meaning.cpp after engine.cpp; not compiled alone.
//
// Frame (little endian)
//   "MMPG", version (1), profile (0 lossless-full, 1 micro-compact), flags (1 deflate, 2 delta), 0, the body's length and
//   the stored payload's length (LEB128 each), the body's digest (FNV-1a 64 of the body as encoded, before deflate: the
//   program's id), the payload (the body, raw DEFLATE (RFC 1951) when flag 1), CRC-32 (IEEE) of every byte before it. A
//   reader checks the magic, the version, the lengths, the CRC, inflates, checks the length and the digest, then decodes: a
//   bad header, a truncated program and a checksum mismatch each say so.
// Body
//   the symbol pool (count, then each string: LEB128 length and bytes), most used first so the commonest are one-byte slot
//   ids; then the ops (count, then each: one opcode byte and its operands: pool slots and integers as LEB128, signed ones
//   zigzag, times and offsets as deltas from the previous capsule's and statement's, doubles as their shortest exact
//   decimal in the pool, raw bytes for sources and record ids).
// Ops
//   capsules    CAPSULE (source, commit, time, workspace, record_id, analyzer, schema), SRC (the raw source: lossless-full),
//               REC (the record as a tree of pool lexemes, when re-analysing the source would not give its bytes),
//               BASIS (its entity basis, truncation, inexact count, the source's hash), and per statement SET_SCOPE,
//               SET_ENT (its entities, a mask over the basis), SET_PRED, STMT (section, id, span, polarity, modality,
//               confidence lexeme, a 32-bit hash of the source text at the span), BOUND (a rule bound's exact lexemes),
//               POLARITY_EDGE (a relation's subject and object slots, weight, direction); EMIT_BLADE (one multivector term).
//   reasoning   SUPERSEDE_TAG, CONFLICT_TAG, CHK_BOUND (a rule, a statement, the bound and the observed value, rechecked in
//               exact decimals), IMPACT_HOP and IMPACT_ROOT (the graph the impact walk follows), WHATIF and WHATIF_TAG (each
//               hypothesis preset's introduced and resolved findings).
//   QPU         LANE and ATTENUATE (a guardrail product: the confidence and each factor), FUSE_ROT (the next k factors as
//               one product state, or fused into one exact 'c' rotation far from the threshold), SCALE_EXP2 (the product's
//               binary exponent, alpha_eff), SIN2_AMP (the threshold and its rounding boundary), RM_KERNEL and RM_TERM (each
//               decision kernel's fixed-polarity Reed–Muller monomials, so the program rebuilds its circuits).
//   answers     ANSWER (a reasoning op, its argument, and the digests of its classical answer: the whole JSON, and its
//               projection onto ids, kinds, bounds and depths), META.
//   deltas      DIFF_BASE (the base program's digest, the target's, the base's pool and op count), KEEP, PATCH_OP, DROP_OP:
//               an edit script over the base's ops; the delta's pool extends the base's.
// Profiles
//   lossless-full   every source's raw bytes; each record rehydrates byte for byte (re-analysed, checked against its git
//                   blob id) and the per-capsule ops are derived from it, so they are not stored.
//   micro-compact   no source or record text: the per-capsule ops are stored instead (ids, spans, text hashes, bounds, the
//                   multivector). It rehydrates no record: it is labelled as such everywhere.
// Exactness anchors: rule bounds as the record's own lexemes, capsule ids (recomputed from commit, time, workspace, source and
// record id), commit shas, source and record ids, spans, and n_eff / alpha_eff of every lane.
// Re-execution. A program's reasoning runs again in Classical, QPU Space and Parity:
//   - with records (lossless-full): a knowledge base is rebuilt from them and the engine (src/engine.cpp) runs every ANSWER
//     op in each mode; each answer's digest must be the compiled one;
//   - always: the VM interprets the ops. Classical: bound rechecks in exact decimals, guardrail products in f64 with their
//     exponent carried, breadth-first impact reach, kernel truth tables. QPU Space: every lane's chunks as product states on
//     the QPU simulator and every kernel's table from its Reed–Muller circuit. Parity: both, compared. Each family's
//     projection (supersessions, conflicts, guardrails, impact, rule bounds, what-if) must have the compiled digest.
#include <mutex>
#include <queue>

namespace {
namespace mm {

constexpr int kVersion = kMmprogVersion;
enum : uint8_t { LOSSLESS = 0, COMPACT = 1 };
enum : uint8_t { F_DEFLATE = 1, F_DELTA = 2 };
const char* profile_name(int p) { return p == COMPACT ? "micro-compact" : "lossless-full"; }

// ---------------------------------------------------------------- CRC-32 and FNV
uint32_t crc32(const std::string& s, size_t n) {
  static uint32_t T[256];
  static std::once_flag once;
  std::call_once(once, [] {
    for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; T[i] = c; }
  });
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; i++) c = T[(c ^ (unsigned char)s[i]) & 0xff] ^ (c >> 8);
  return ~c;
}
uint32_t fnv32(const std::string& s) { uint32_t h = 2166136261u; for (unsigned char c : s) { h ^= c; h *= 16777619u; } return h; }
uint64_t fnv(const std::string& s) { return cap::fnv64(s.data(), s.size()); }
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

std::string deflate_from(const std::string& s, size_t start) {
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
  if (toks.empty()) { w.put(1, 1); w.put(1, 2); w.put(0, 7); w.align(); return w.o; }  // one empty fixed block
  for (size_t t0 = 0; t0 < toks.size(); t0 += kBlock) {
    const size_t t1 = std::min(toks.size(), t0 + kBlock);
    const bool last = t1 == toks.size();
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
  w.align();
  return w.o;
}
std::string deflate(const std::string& s) { return deflate_from(s, 0); }
// DEFLATE of body with dict (its last 32 KiB) as the preset window (synaptic segments: the previous bodies).
std::string deflate_dict(const std::string& dict, const std::string& body) {
  const std::string d = dict.size() > 32768 ? dict.substr(dict.size() - 32768) : dict;
  return deflate_from(d + body, d.size());
}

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
  static Huff fl, fd;
  static std::once_flag once;
  std::call_once(once, [] {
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

// ---------------------------------------------------------------- ops
enum : uint8_t {
  CAPSULE = 0x01, SRC = 0x02, REC = 0x03, END = 0x04, BASIS = 0x05,
  SET_ENT = 0x10, SET_SCOPE = 0x11, SET_PRED = 0x12,
  STMT = 0x20, EMIT_BLADE = 0x21, BOUND = 0x22, POLARITY_EDGE = 0x23,
  LANE = 0x28, ATTENUATE = 0x29, FUSE_ROT = 0x2a, SCALE_EXP2 = 0x2b,
  CHK_BOUND = 0x30, CONFLICT_TAG = 0x31, SUPERSEDE_TAG = 0x32, IMPACT_HOP = 0x33, IMPACT_ROOT = 0x34, WHATIF = 0x35, WHATIF_TAG = 0x36,
  RM_KERNEL = 0x40, RM_TERM = 0x41, SIN2_AMP = 0x42,
  META = 0x50, ANSWER = 0x51,
  DIFF_BASE = 0x60, KEEP = 0x61, PATCH_OP = 0x62, DROP_OP = 0x63,
};
// Operand schemas: s pool slot, u LEB128, z zigzag, t time (zigzag delta from the previous CAPSULE), o offset (zigzag delta
// from the previous STMT of the capsule), m a monomial (zigzag delta from the previous RM_TERM of the same output), x a double
// (its shortest exact decimal, in the pool), h 20 raw bytes (a hex id), c a commit (0 and a slot, or 1 and 20 raw bytes),
// b bytes, R a record (a tree of pool lexemes), L a list of slots, 8 eight raw bytes (a digest), 4 four (a span's hash).
struct OpDef { uint8_t op; const char* name; const char* schema; };
const OpDef kOps[] = {
    {CAPSULE, "CAPSULE", "scts" "hss"}, {SRC, "SRC", "b"}, {REC, "REC", "R"}, {END, "END", ""}, {BASIS, "BASIS", "Luus"},
    {SET_ENT, "SET_ENT", "u"}, {SET_SCOPE, "SET_SCOPE", "s"}, {SET_PRED, "SET_PRED", "s"},
    {STMT, "STMT", "ssuouss4s"}, {EMIT_BLADE, "EMIT_BLADE", "uzz"}, {BOUND, "BOUND", "sssssss"}, {POLARITY_EDGE, "POLARITY_EDGE", "uuss"},
    {LANE, "LANE", "sx"}, {ATTENUATE, "ATTENUATE", "sxux"}, {FUSE_ROT, "FUSE_ROT", "uu"}, {SCALE_EXP2, "SCALE_EXP2", "zu"},
    {CHK_BOUND, "CHK_BOUND", "sssssssss"}, {CONFLICT_TAG, "CONFLICT_TAG", "sssss"}, {SUPERSEDE_TAG, "SUPERSEDE_TAG", "ssss"},
    {IMPACT_HOP, "IMPACT_HOP", "ss"}, {IMPACT_ROOT, "IMPACT_ROOT", "s"}, {WHATIF, "WHATIF", "suu"}, {WHATIF_TAG, "WHATIF_TAG", "sss"},
    {RM_KERNEL, "RM_KERNEL", "suuu"}, {RM_TERM, "RM_TERM", "um"}, {SIN2_AMP, "SIN2_AMP", "sx"},
    {META, "META", "ss"}, {ANSWER, "ANSWER", "sss88"},
    {DIFF_BASE, "DIFF_BASE", "88uu"}, {KEEP, "KEEP", "u"}, {PATCH_OP, "PATCH_OP", "u"}, {DROP_OP, "DROP_OP", "u"},
};
const OpDef* def_of(uint8_t op) {
  static const OpDef* t[256] = {nullptr};
  static std::once_flag once;
  std::call_once(once, [] { for (auto& d : kOps) t[d.op] = &d; });
  return t[op];
}
// A decoded op: its strings (slots, ids, doubles' decimals, list items) and integers in schema order; b for raw bytes.
struct Ins {
  uint8_t op = END;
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
struct St {
  int64_t time = 0, off = 0, mono = 0, out = -1;
  void after(const Ins& x) {
    if (x.op == CAPSULE) { time = x.n[0]; off = 0; }
    else if (x.op == STMT) off = x.n[1];
    else if (x.op == RM_KERNEL) { mono = 0; out = -1; }
    else if (x.op == RM_TERM) { out = x.n[0]; mono = x.n[1]; }
  }
};
// A pool string: its length times two, then its bytes; a lowercase hex string (ids, hashes) goes packed, two digits a byte,
// with the low bit set.
bool packable(const std::string& s) {
  if (s.size() < 8 || s.size() % 2) return false;
  for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}
void pool_put(cap::Out& o, const std::string& s) {
  if (packable(s)) { o.u((s.size() / 2) << 1 | 1); o.b += unhex(s); }
  else { o.u((uint64_t)s.size() << 1); o.b += s; }
}
bool pool_get(cap::In& in, std::string& s) {
  const uint64_t l = in.u();
  if (!in.ok || (l >> 1) > in.b.size() - in.i) { in.ok = false; return false; }
  s = in.b.substr(in.i, l >> 1);
  in.i += l >> 1;
  if (l & 1) s = tohex(s);
  return true;
}

// ---- the encoder: two passes, counting the pool's strings, then writing slots
struct Writer {
  std::vector<std::string> base_pool;  // a delta's base: these slots come first, in their order
  std::unordered_map<std::string, uint32_t> slot;
  std::vector<std::string> pool;       // the program's own strings
  std::unordered_map<std::string, uint64_t> uses;
  bool counting = true;
  St st;
  cap::Out o;
  void str(const std::string& x) {
    if (counting) { uses[x]++; return; }
    o.u(slot.at(x));
  }
  void tree(const cap::LNode& n, const cap::Lex& lx) {
    switch (n.t) {
      case 'n': o.b += (char)0; return;
      case 'T': o.b += (char)1; return;
      case 'F': o.b += (char)2; return;
      case 'd': o.b += (char)3; str(lx.v[n.lex]); return;
      case 's': o.b += (char)4; str(lx.v[n.lex]); return;
      case 'a': o.b += (char)5; o.u(n.kids.size()); for (auto& k : n.kids) tree(k, lx); return;
      default: o.b += (char)6; o.u(n.kids.size()); for (size_t k = 0; k < n.kids.size(); k++) { str(lx.v[n.keys[k]]); tree(n.kids[k], lx); }
    }
  }
  void ins(const Ins& x) {
    const OpDef* d = def_of(x.op);
    o.b += (char)x.op;
    size_t si = 0, ni = 0;
    for (const char* p = d->schema; *p; p++) {
      switch (*p) {
        case 's': case 'x': str(x.s[si++]); break;
        case 'u': o.u((uint64_t)x.n[ni++]); break;
        case 'z': o.z(x.n[ni++]); break;
        case 't': o.z(x.n[ni++] - st.time); break;
        case 'o': o.z(x.n[ni++] - st.off); break;
        case 'm': o.z(x.n[ni] - (x.n[0] == st.out ? st.mono : 0)); ni++; break;
        case '4': { const uint32_t v = (uint32_t)x.n[ni++]; for (int k = 0; k < 4; k++) o.b += (char)(v >> (8 * k) & 0xff); break; }
        case 'h': o.b += unhex(x.s[si++]); break;
        case '8': { const uint64_t v = u64_of(x.s[si++]); for (int k = 0; k < 8; k++) o.b += (char)(v >> (8 * k) & 0xff); break; }
        case 'c': { const std::string& c = x.s[si++]; if (is_hex40(c)) { o.u(1); o.b += unhex(c); } else { o.u(0); str(c); } break; }
        case 'b': o.bytes(x.b); break;
        case 'L': { const int64_t k = x.n[ni++]; o.u((uint64_t)k); for (int64_t j = 0; j < k; j++) str(x.s[si++]); break; }
        case 'R': {
          cap::Lex lx;
          cap::LNode root;
          cap::LParser ps(x.b, lx);
          bool tree_ok = ps.all(root);
          if (tree_ok) { std::string back; cap::lwrite(root, lx, back); tree_ok = back == x.b; }
          if (tree_ok) tree(root, lx);
          else { o.b += (char)7; o.bytes(x.b); }
          break;
        }
      }
    }
    st.after(x);
  }
  // Encodes the ops; for a delta (base_pool set) the pool holds only the strings the base lacks.
  std::string body(const std::vector<Ins>& v) {
    counting = true;
    for (auto& x : v) ins(x);
    for (size_t i = 0; i < base_pool.size(); i++) slot[base_pool[i]] = (uint32_t)i;
    std::vector<std::pair<std::string, uint64_t>> own;
    for (auto& kv : uses) if (!slot.count(kv.first)) own.push_back(kv);
    std::sort(own.begin(), own.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    for (auto& kv : own) { slot[kv.first] = (uint32_t)(base_pool.size() + pool.size()); pool.push_back(kv.first); }
    counting = false;
    o = cap::Out();
    st = St();
    std::string head;
    {
      cap::Out h;
      h.u(pool.size());
      for (auto& s : pool) pool_put(h, s);
      h.u(v.size());
      head = h.b;
    }
    for (auto& x : v) ins(x);
    return head + o.b;
  }
};

// ---- the decoder
struct Reader {
  const std::vector<std::string>* base_pool = nullptr;
  std::vector<std::string> pool;  // base pool, then the body's own
  St st;
  cap::In* in = nullptr;
  std::string why;
  bool str(std::string& out) {
    const uint64_t k = in->u();
    if (!in->ok || k >= pool.size()) { why = "bad pool slot"; return false; }
    out = pool[k];
    return true;
  }
  bool tree(std::string& o, int depth = 0) {
    if (depth > 512) return false;
    const uint8_t t = in->byte();
    std::string x;
    switch (t) {
      case 0: o += "null"; return in->ok;
      case 1: o += "true"; return in->ok;
      case 2: o += "false"; return in->ok;
      case 3: if (!str(x)) return false; o += x; return true;
      case 4: if (!str(x)) return false; o += '"'; o += x; o += '"'; return true;
      case 5: case 6: {
        const uint64_t n = in->u();
        if (!in->ok || n > in->b.size()) return false;
        o += t == 5 ? '[' : '{';
        for (uint64_t k = 0; k < n; k++) {
          if (k) o += ',';
          if (t == 6) { if (!str(x)) return false; o += '"'; o += x; o += "\":"; }
          if (!tree(o, depth + 1)) return false;
        }
        o += t == 5 ? ']' : '}';
        return true;
      }
    }
    return false;
  }
  bool ins(Ins& x) {
    x = Ins();
    x.op = in->byte();
    const OpDef* d = def_of(x.op);
    if (!in->ok) { why = "truncated micro-program"; return false; }
    if (!d) { why = "unknown opcode 0x" + hex16(x.op).substr(14); return false; }
    std::string t;
    for (const char* p = d->schema; *p; p++) {
      switch (*p) {
        case 's': case 'x': if (!str(t)) return false; x.s.push_back(t); break;
        case 'u': x.n.push_back((int64_t)in->u()); break;
        case 'z': x.n.push_back(in->z()); break;
        case 't': x.n.push_back(st.time + in->z()); break;
        case 'o': x.n.push_back(st.off + in->z()); break;
        case 'm': { const int64_t d = in->z(); x.n.push_back(d + (!x.n.empty() && x.n[0] == st.out ? st.mono : 0)); break; }
        case '4': {
          if (in->i + 4 > in->b.size()) { in->ok = false; break; }
          uint32_t v = 0;
          for (int k = 0; k < 4; k++) v |= (uint32_t)(unsigned char)in->b[in->i + k] << (8 * k);
          in->i += 4;
          x.n.push_back(v);
          break;
        }
        case 'h': { if (in->i + 20 > in->b.size()) { in->ok = false; break; } x.s.push_back(tohex(in->b.substr(in->i, 20))); in->i += 20; break; }
        case '8': {
          if (in->i + 8 > in->b.size()) { in->ok = false; break; }
          uint64_t v = 0;
          for (int k = 0; k < 8; k++) v |= (uint64_t)(unsigned char)in->b[in->i + k] << (8 * k);
          in->i += 8;
          x.s.push_back(hex16(v));
          break;
        }
        case 'c': {
          const uint64_t tag = in->u();
          if (tag == 1) { if (in->i + 20 > in->b.size()) { in->ok = false; break; } x.s.push_back(tohex(in->b.substr(in->i, 20))); in->i += 20; }
          else { if (!str(t)) return false; x.s.push_back(t); }
          break;
        }
        case 'b': x.b = in->bytes(); break;
        case 'L': { const uint64_t k = in->u(); if (!in->ok || k > in->b.size()) { in->ok = false; break; } x.n.push_back((int64_t)k); for (uint64_t j = 0; j < k; j++) { if (!str(t)) return false; x.s.push_back(t); } break; }
        case 'R': {
          if (!in->ok || in->i >= in->b.size()) { in->ok = false; break; }
          if ((uint8_t)in->b[in->i] == 7) { in->i++; x.b = in->bytes(); break; }
          if (!tree(x.b)) { if (why.empty()) why = "bad record tree"; return false; }
          break;
        }
      }
      if (!in->ok) { why = "truncated micro-program"; return false; }
    }
    st.after(x);
    return true;
  }
  bool body(const std::string& b, std::vector<Ins>& out, size_t* ops_declared = nullptr) {
    cap::In i(b);
    in = &i;
    pool = base_pool ? *base_pool : std::vector<std::string>();
    const uint64_t np = i.u();
    if (!i.ok || np > b.size()) { why = "truncated micro-program"; return false; }
    for (uint64_t k = 0; k < np && i.ok; k++) { std::string t; if (pool_get(i, t)) pool.push_back(t); }
    const uint64_t nops = i.u();
    if (!i.ok || nops > b.size()) { why = "truncated micro-program"; return false; }
    if (ops_declared) *ops_declared = nops;
    out.clear();
    out.reserve(nops);
    for (uint64_t k = 0; k < nops; k++) { Ins x; if (!ins(x)) return false; out.push_back(std::move(x)); }
    if (i.i != b.size()) { why = "trailing bytes after the ops"; return false; }
    return true;
  }
};

// ---------------------------------------------------------------- the frame
struct Frame { int version = 0, profile = 0, flags = 0; uint64_t raw_len = 0, digest = 0; std::string body; size_t bytes = 0; };
std::string frame(const std::string& body, int profile, int flags) {
  std::string payload = body;
  if (flags & F_DEFLATE) payload = z::deflate(body);
  cap::Out o;
  o.b = "MMPG";
  o.b += (char)kVersion; o.b += (char)profile; o.b += (char)flags; o.b += (char)0;
  o.u(body.size());
  o.u(payload.size());
  const uint64_t d = fnv(body);
  for (int k = 0; k < 8; k++) o.b += (char)(d >> (8 * k) & 0xff);
  o.b += payload;
  const uint32_t c = crc32(o.b, o.b.size());
  for (int k = 0; k < 4; k++) o.b += (char)(c >> (8 * k) & 0xff);
  return o.b;
}
bool unframe(const std::string& w, Frame& f, std::string& why) {
  if (w.size() < 4 || w.compare(0, 4, "MMPG") != 0) { why = "not a meaning micro-program (bad magic: want \"MMPG\")"; return false; }
  if (w.size() < 8 + 2 + 8 + 4) { why = "truncated micro-program (" + std::to_string(w.size()) + " bytes, shorter than a header)"; return false; }
  f.version = (unsigned char)w[4]; f.profile = (unsigned char)w[5]; f.flags = (unsigned char)w[6];
  if (f.version != kVersion) { why = "micro-program version " + std::to_string(f.version) + " is not supported (this build reads " + std::to_string(kVersion) + ")"; return false; }
  if (f.profile > COMPACT) { why = "unknown micro-program profile " + std::to_string(f.profile); return false; }
  if (f.flags & ~(F_DEFLATE | F_DELTA) || w[7] != 0) { why = "bad micro-program header (unknown flags)"; return false; }
  cap::In in(w, 8);
  f.raw_len = in.u();
  const uint64_t pay_len = in.u();
  if (!in.ok) { why = "truncated micro-program (" + std::to_string(w.size()) + " bytes, shorter than a header)"; return false; }
  if (f.raw_len > (uint64_t)256 << 20 || pay_len > (uint64_t)256 << 20) { why = "bad micro-program header (a body over 256 MiB)"; return false; }
  const uint64_t whole = in.i + 8 + pay_len + 4;
  if (w.size() < whole) { why = "truncated micro-program (" + std::to_string(w.size()) + " of the " + std::to_string(whole) + " bytes its header says)"; return false; }
  if (w.size() > whole) { why = "bad micro-program (" + std::to_string(w.size() - whole) + " bytes after its checksum)"; return false; }
  uint32_t want = 0;
  for (int k = 0; k < 4; k++) want |= (uint32_t)(unsigned char)w[w.size() - 4 + k] << (8 * k);
  const uint32_t got = crc32(w, w.size() - 4);
  if (want != got) { char b[128]; snprintf(b, sizeof b, "checksum mismatch (CRC-32 %08x, the program says %08x): the program is damaged", got, want); why = b; return false; }
  for (int k = 0; k < 8; k++) f.digest |= (uint64_t)(unsigned char)w[in.i + k] << (8 * k);
  const std::string payload = w.substr(in.i + 8, (size_t)pay_len);
  if (f.flags & F_DEFLATE) { if (!z::inflate(payload, f.body, (size_t)f.raw_len, why)) return false; }
  else f.body = payload;
  if (f.body.size() != f.raw_len) { why = "bad micro-program (its body has " + std::to_string(f.body.size()) + " of the " + std::to_string(f.raw_len) + " bytes its header says)"; return false; }
  if (fnv(f.body) != f.digest) { why = "digest mismatch: the body is not the program its header names"; return false; }
  f.bytes = w.size();
  return true;
}

// ---------------------------------------------------------------- compiling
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
struct Options {
  int profile = LOSSLESS;
  bool deflate = true, answers = true, kernels = true, whatif = true;
  double threshold = 0.5, margin = 1e-3;
  size_t roots = 16;
  std::string branch, head;
};
struct Program {
  int profile = LOSSLESS;
  std::vector<Ins> ins;
  std::vector<std::string> pool;  // set by encode / decode
};

Ins mk(uint8_t op, std::vector<std::string> s = {}, std::vector<int64_t> n = {}, std::string b = "") { Ins x; x.op = op; x.s = std::move(s); x.n = std::move(n); x.b = std::move(b); return x; }

// The per-capsule ops (BASIS, statements, bounds, relations, blades): derived from the record and the source, so a
// lossless-full program does not store them and a micro-compact one does; both expand to the same ops.
std::vector<Ins> capsule_ops(const cap::Capsule& c, const std::string& source, bool has_source) {
  std::vector<Ins> v;
  cap::Lex lx;
  cap::LNode root;
  cap::LParser p(c.record, lx);
  const bool ok = p.all(root) && root.t == 'o';
  Ins basis = mk(BASIS);
  basis.n.push_back((int64_t)(c.mv.basis.empty() ? 0 : c.mv.basis.size() - 1));
  for (size_t i = 1; i < c.mv.basis.size(); i++) basis.s.push_back(c.mv.basis[i]);
  basis.n.push_back(c.mv.truncated);
  basis.n.push_back(c.mv.inexact);
  basis.s.push_back(ok ? cap::lexeme(cap::member(cap::member(&root, lx, "source"), lx, "hash"), lx) : "");
  v.push_back(basis);
  std::unordered_map<std::string, int> bit;
  for (size_t i = 1; i < c.mv.basis.size(); i++) bit[c.mv.basis[i]] = (int)i;
  std::string scope = "\x01", pred = "\x01";
  int64_t ents = -1;
  size_t k = 0;  // c.prov follows the same sections and order
  for (const char* sec : cap::kSections) {
    const cap::LNode* xs = ok ? cap::member(&root, lx, sec) : nullptr;
    if (!xs) continue;
    const bool rel = !strcmp(sec, "relationships");
    for (auto& x : xs->kids) {
      if (k >= c.prov.size()) break;
      const cap::Prov& pv = c.prov[k++];
      if (pv.scope != scope) { v.push_back(mk(SET_SCOPE, {pv.scope})); scope = pv.scope; }
      uint64_t mask = 0;
      if (const cap::LNode* ei = cap::member(&x, lx, "entity_ids"))
        for (auto& t : ei->kids) { auto b = bit.find(t.t == 's' ? lx.v[t.lex] : ""); if (b != bit.end()) mask |= 1ULL << b->second; }
      if ((int64_t)mask != ents) { v.push_back(mk(SET_ENT, {}, {(int64_t)mask})); ents = (int64_t)mask; }
      if (rel) {
        const std::string pr = cap::lexeme(cap::member(&x, lx, "predicate"), lx);
        if (pr != pred) { v.push_back(mk(SET_PRED, {pr})); pred = pr; }
      }
      const int64_t off = atoll(pv.offset.c_str()), len = atoll(pv.length.c_str());
      uint32_t h = 0;
      if (has_source && !pv.offset.empty() && !pv.length.empty() && off >= 0 && len >= 0 && (size_t)(off + len) <= source.size()) h = fnv32(source.substr(off, len));
      const std::string conf = cap::lexeme(cap::member(&x, lx, rel ? "weight" : "confidence"), lx);
      v.push_back(mk(STMT, {sec, pv.id, pv.polarity, pv.modality, conf}, {atoll(pv.line.c_str()), off, len, (int64_t)h}));
      for (auto& b : pv.bounds) v.push_back(mk(BOUND, {b.about, b.cmp, b.value, b.unit, b.base, b.base_unit, b.stat}));
      if (rel) {
        auto s = bit.find(cap::lexeme(cap::member(&x, lx, "subject_id"), lx)), o = bit.find(cap::lexeme(cap::member(&x, lx, "object_id"), lx));
        v.push_back(mk(POLARITY_EDGE, {conf, cap::lexeme(cap::member(&x, lx, "direction"), lx)}, {s == bit.end() ? 0 : s->second, o == bit.end() ? 0 : o->second}));
      }
    }
  }
  for (auto& t : c.mv.terms) v.push_back(mk(EMIT_BLADE, {}, {(int64_t)t.mask, t.c.m, t.c.e}));
  return v;
}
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
template <class F> void with_kb(KB& kb, F f) {
  KB fork = std::move(g_fork);
  const bool had = g_has_fork;
  g_fork = KB(); g_has_fork = false;
  std::swap(g_kb, kb);
  changed(g_kb);
  f();
  std::swap(g_kb, kb);
  g_fork = std::move(fork); g_has_fork = had;
  changed(g_kb);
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

struct Sizes { size_t raw_source = 0, records = 0, capsule_json = 0, capsule_wire = 0, snapshot_json = 0; };
// The program's ops, from the versions as each streams them: a commit's versions become capsules (one actor kernel over
// them: re-analysis, packaging, their ops) and their records join the knowledge base, then the commit is dropped; the
// reasoning is the knowledge's at the end. z gets the versions' sizes.
std::vector<Ins> compile_ops(const Each& each, const Options& opt, Sizes& z, std::string& why) {
  bounded_heap();
  std::vector<Ins> v;
  v.push_back(mk(META, {"release", kReleaseVersion}));
  v.push_back(mk(META, {"analyzer", kAnalyzerVersion}));
  v.push_back(mk(META, {"schema", kSchemaVersion}));
  v.push_back(mk(META, {"profile", profile_name(opt.profile)}));
  if (!opt.branch.empty()) v.push_back(mk(META, {"branch", opt.branch}));
  if (!opt.head.empty()) v.push_back(mk(META, {"head", opt.head}));
  const size_t versions_at = v.size();
  // Capsules, in history order. Each version is independent work (re-analysis, packaging, its ops): one actor kernel over
  // a commit's versions, each chunk writing its own slots, so the ops come out in history order whatever ran where.
  struct Cap { std::string record; std::vector<Ins> ops; size_t json = 0, wire = 0; };
  KB kb;
  size_t count = 0;
  const bool read = each([&](std::vector<Version>& vs) {
    std::vector<Cap> caps = actor::parallel_map<Cap>(vs.size(), 1, [&](size_t i) {
      const Version& x = vs[i];
      Cap k;
      const std::string again = x.has_source && (opt.profile == LOSSLESS || x.record.empty()) ? analyze_impl(x.source, x.ref) : "";
      k.record = x.record.empty() ? again : x.record;
      const cap::Capsule c = cap::build(x.commit, x.time, k.record);
      k.json = cap::to_json(c).size() + 1;
      k.wire = cap::to_wire(c).size();
      k.ops.push_back(mk(CAPSULE, {c.source, c.commit, c.workspace, c.record_id, c.analyzer, c.schema}, {x.time}));
      if (opt.profile == LOSSLESS) {
        if (x.has_source) k.ops.push_back(mk(SRC, {}, {}, x.source));
        if (!x.has_source || again != k.record) k.ops.push_back(mk(REC, {}, {}, k.record));  // re-analysis would not give its bytes
      } else {
        for (auto& y : capsule_ops(c, x.source, x.has_source)) k.ops.push_back(std::move(y));
      }
      return k;
    });
    for (size_t i = 0; i < vs.size(); i++) {
      z.raw_source += vs[i].has_source ? vs[i].source.size() : 0;
      z.records += caps[i].record.size();
      z.capsule_json += caps[i].json;
      z.capsule_wire += caps[i].wire;
      z.snapshot_json += vs[i].has_source ? jquote(vs[i].source).size() + jquote(vs[i].ref).size() + 32 : 0;
      // The reasoning, from a knowledge base built from the records (as an import rebuilds it), in history order.
      Parser p(caps[i].record);
      const J j = p.all();
      if (j.t == 'o') add_record(kb, j, vs[i].commit, (long)vs[i].time);
      for (auto& y : caps[i].ops) v.push_back(std::move(y));
    }
    count += vs.size();
    release_memory();
    return true;
  });
  if (!read) { why = "the versions could not be read"; return {}; }
  v.insert(v.begin() + (long)versions_at, mk(META, {"versions", std::to_string(count)}));
  // As kb_of does: knowledge that lives in one workspace (a FineWeb-Edu source alone) is reasoned over in that workspace.
  own_workspace(kb);
  changed(kb);
  Classical classical;
  const double t = opt.threshold, bnd = eng::below_boundary(t);
  with_kb(kb, [&] {
    // The reasoner's answers are read an element at a time and dropped once read: what an answer op records is its digests.
    Asked asked;
    asked.supersessions([&](const J& h) { v.push_back(mk(SUPERSEDE_TAG, {h.at("kind").s, idof(h.at("older")), idof(h.at("newer")), h.at("superseding_commit").s})); });
    json_each(asked.ask("conflicts", "conflicts", ""), "",
              [&](const J& c) { v.push_back(mk(CONFLICT_TAG, {c.at("type").s, c.at("status").s, c.at("reason").s, idof(c.at("a")), idof(c.at("b"))})); });
    json_each(asked.ask("rule_bounds", "rule_violations", ""), "violations", [&](const J& x) {
      v.push_back(mk(CHK_BOUND, {x.at("certainty").s, idof(x.at("rule")), idof(x.at("statement")), x.at("about").s, x.at("allowed").at("comparator").s,
                                 jstr(x.at("allowed").at("base_value")), jstr(x.at("quantity").at("base_value")), x.at("allowed").at("base_unit").s,
                                 x.at("quantity").at("comparator").s}));
    });
    // Guardrail lanes.
    v.push_back(mk(SIN2_AMP, {dbl(t), dbl(bnd)}));
    for (auto& l : lanes_now()) {
      int e2 = 0;
      const auto ch = chunks_of(l.base, l.rs, bnd, opt.margin, e2);
      v.push_back(mk(LANE, {l.id, dbl(l.base)}));
      size_t i = 0;
      for (auto& c : ch) {
        v.push_back(mk(FUSE_ROT, {}, {(int64_t)c.k, c.fused ? 1 : 0}));
        for (size_t k = 0; k < c.k; k++, i++) {
          const Reason& r = l.rs[i];
          v.push_back(mk(ATTENUATE, {r.type, dbl(r.factor), dbl(r.hops > 0 ? r.strength : 0)}, {r.hops}));
        }
      }
      size_t widest = 0;
      for (auto& c : ch) widest = std::max(widest, c.fused ? (size_t)1 : c.k);
      v.push_back(mk(SCALE_EXP2, {}, {e2, (int64_t)(1 + widest)}));
    }
    // The impact walk's graph, and the roots it is recorded from.
    std::set<std::string> want;
    for (size_t a = 0, e; a <= strlen(kImpactPreds); a = e + 1) { e = std::string(kImpactPreds).find(',', a); if (e == std::string::npos) e = strlen(kImpactPreds); want.insert(predicate_of(std::string(kImpactPreds).substr(a, e - a))); }
    const Graph& g = graph(g_kb, want, "affected");
    std::set<std::pair<std::string, std::string>> hops;
    std::vector<std::string> roots;
    for (size_t n = 0; n < g.names.size(); n++) {
      bool any = false;
      for (auto it = g.begin((int)n); it != g.end((int)n); ++it)
        if (hops.insert({g.names[n], g.names[it->second]}).second) { v.push_back(mk(IMPACT_HOP, {g.names[n], g.names[it->second]})); any = true; }
        else any = true;
      if (any) roots.push_back(g.names[n]);
    }
    std::sort(roots.begin(), roots.end());
    if (roots.size() > opt.roots) roots.resize(opt.roots);
    for (auto& r : roots) v.push_back(mk(IMPACT_ROOT, {r}));
    // What if: each preset's findings.
    std::vector<std::string> presets;  // the presets whose source this knowledge has
    if (opt.whatif) for (auto& pr : kPresets) if (g_kb.vers.count(pr.ref)) presets.push_back(pr.id);
    std::set<std::string> cf;  // the presets with findings, by name
    for (auto& p : presets) {
      const std::string r = asked.ask("what_if", "counterfactual", "preset:" + p);
      if (json_field(r, "error").t == 's') continue;
      cf.insert(p);
      std::vector<Ins> tags;
      for (const char* dir : {"introduced", "resolved"})
        json_each(r, dir, [&](const J& x) { tags.push_back(mk(WHATIF_TAG, {dir, x.at("type").s, key_of(x)})); });
      v.push_back(mk(WHATIF, {p}, {json_field(r, "mergeable").d ? 1 : 0, (int64_t)tags.size()}));
      for (auto& x : tags) v.push_back(std::move(x));
    }
    // Decision kernels as Reed–Muller monomials.
    if (opt.kernels)
      for (auto& d : qr::defs()) {
        const qr::Synth& s = qr::synth(d);
        v.push_back(mk(RM_KERNEL, {d.name}, {d.k, d.m, s.pol}));
        for (int j = 0; j < d.m; j++) for (uint32_t y : s.mono[j]) v.push_back(mk(RM_TERM, {}, {j, y}));
      }
    // The answers' digests.
    if (opt.answers) {
      const std::vector<std::string> ps(cf.begin(), cf.end());
      for (auto& a : answer_ops(roots, ps, t)) {
        const AnswerDigest d = asked.of(a);
        v.push_back(mk(ANSWER, {a.family, a.op, a.arg, hex16(d.text), hex16(d.proj)}));
      }
    }
  });
  v.push_back(mk(END));
  (void)why;
  return v;
}

std::string encode(const Program& p, bool deflate, std::vector<std::string>* pool_out = nullptr) {
  Writer e;
  const std::string body = e.body(p.ins);
  if (pool_out) *pool_out = e.pool;
  return frame(body, p.profile, deflate ? F_DEFLATE : 0);
}
uint64_t digest_of(const Program& p) { Writer e; return fnv(e.body(p.ins)); }

// Decodes a full program (a delta needs its base: see apply).
bool decode(const std::string& w, Program& p, std::string& why, Frame* fr = nullptr) {
  Frame f;
  if (!unframe(w, f, why)) return false;
  if (f.flags & F_DELTA) { why = "this is a delta program: give its base program too"; return false; }
  Reader d;
  if (!d.body(f.body, p.ins)) { why = d.why; return false; }
  p.profile = f.profile;
  p.pool = d.pool;
  if (p.ins.empty() || p.ins.back().op != END) { why = "truncated micro-program (no END op)"; return false; }
  if (fr) *fr = std::move(f);
  return true;
}

// ---------------------------------------------------------------- deltas
// An edit script from base to target ops. A stretch of up to 20,000 ops (on both sides together) is Myers' diff on whole
// ops, the shortest script, when it needs at most 1024 edits. A longer stretch, or one that needs more, is anchored on the ops
// that occur once on each side (patience diff: the longest run of such ops in the same order on both), and each stretch
// between anchors is diffed the same way; one with no anchors is dropped and added whole. So a small change is the shortest
// script, and a program that gains long documents keeps every op it already had, however many ops are new, with memory linear
// in the ops (Myers' trace keeps only each step's live diagonals). Ops are compared by hash first, then whole.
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
// Myers on A[a0,a1) against B[b0,b1): marks the pairs it keeps; false, marking nothing, past maxd edits.
bool myers(const std::vector<Ins>& A, const std::vector<uint64_t>& ha, int a0, int a1, const std::vector<Ins>& B, const std::vector<uint64_t>& hb, int b0, int b1,
           std::vector<char>& keepA, std::vector<char>& keepB, int maxd) {
  const int N = a1 - a0, M = b1 - b0;
  maxd = std::min(maxd, N + M);
  const int off = maxd + 1;
  std::vector<std::vector<int>> trace;  // trace[d]: V on diagonals -d..d before step d
  std::vector<int> V(2 * off + 2, 0);
  int D = 0;
  bool found = false;
  for (; D <= maxd && !found; D++) {
    trace.emplace_back(V.begin() + off - D, V.begin() + off + D + 1);
    for (int k = -D; k <= D; k += 2) {
      int x = (k == -D || (k != D && V[off + k - 1] < V[off + k + 1])) ? V[off + k + 1] : V[off + k - 1] + 1;
      int y = x - k;
      while (x < N && y < M && ha[a0 + x] == hb[b0 + y] && A[a0 + x] == B[b0 + y]) { x++; y++; }
      V[off + k] = x;
      if (x >= N && y >= M) { found = true; break; }
    }
  }
  if (!found) return false;
  auto T = [&](int d, int k) { return trace[d][k + d]; };
  int x = N, y = M;
  for (int d = D - 1; d >= 0 && (x > 0 || y > 0); d--) {
    const int k = x - y;
    const int pk = d == 0 ? 0 : (k == -d || (k != d && T(d, k - 1) < T(d, k + 1))) ? k + 1 : k - 1;
    const int px = d == 0 ? 0 : T(d, pk), py = px - pk;
    while (x > px && y > py) { keepA[a0 + x - 1] = keepB[b0 + y - 1] = 1; x--; y--; }
    x = px; y = py;
  }
  return true;
}
}  // namespace dif
std::vector<Ins> diff_ops(const std::vector<Ins>& A, const std::vector<Ins>& B) {
  std::vector<Ins> out;
  const int N = (int)A.size(), M = (int)B.size();
  std::vector<char> keepA(N, 0), keepB(M, 0);
  std::vector<uint64_t> ha(N), hb(M);
  // Both sides' hashes in one launch over N + M indices.
  actor::parallel_for((size_t)N + M, 2048, [&](size_t lo, size_t hi) { for (size_t i = lo; i < hi; i++) if (i < (size_t)N) ha[i] = dif::hash(A[i]); else hb[i - N] = dif::hash(B[i - N]); });
  struct Gap { int a0, a1, b0, b1; };
  std::vector<Gap> work{{0, N, 0, M}};
  while (!work.empty()) {
    Gap g = work.back();
    work.pop_back();
    while (g.a0 < g.a1 && g.b0 < g.b1 && A[g.a0] == B[g.b0]) { keepA[g.a0++] = 1; keepB[g.b0++] = 1; }
    while (g.a0 < g.a1 && g.b0 < g.b1 && A[g.a1 - 1] == B[g.b1 - 1]) { keepA[--g.a1] = 1; keepB[--g.b1] = 1; }
    if (g.a0 == g.a1 || g.b0 == g.b1) continue;
    const bool small = (g.a1 - g.a0) + (g.b1 - g.b0) <= 20000;
    if (small && dif::myers(A, ha, g.a0, g.a1, B, hb, g.b0, g.b1, keepA, keepB, 1024)) continue;
    // Anchors: the ops that occur once in this gap on each side, the same op on both.
    std::unordered_map<uint64_t, std::pair<int, int>> ca, cb;  // hash -> (count, position)
    for (int i = g.a0; i < g.a1; i++) { auto& c = ca[ha[i]]; c.first++; c.second = i; }
    for (int j = g.b0; j < g.b1; j++) { auto& c = cb[hb[j]]; c.first++; c.second = j; }
    std::vector<std::pair<int, int>> pairs;  // (position in A, in B), in A's order
    for (int i = g.a0; i < g.a1; i++) {
      if (ca[ha[i]].first != 1) continue;
      auto y = cb.find(ha[i]);
      if (y != cb.end() && y->second.first == 1 && A[i] == B[y->second.second]) pairs.push_back({i, y->second.second});
    }
    // The longest run of anchors in the same order on both sides (patience sorting on B's positions).
    std::vector<int> tails, prev(pairs.size(), -1);
    for (size_t p = 0; p < pairs.size(); p++) {
      int lo = 0, hi = (int)tails.size();
      while (lo < hi) { const int mid = (lo + hi) / 2; if (pairs[tails[mid]].second < pairs[p].second) lo = mid + 1; else hi = mid; }
      if (lo > 0) prev[p] = tails[lo - 1];
      if (lo == (int)tails.size()) tails.push_back((int)p); else tails[lo] = (int)p;
    }
    if (tails.empty()) continue;  // nothing to anchor on, and too many edits for Myers: dropped and added whole
    std::vector<std::pair<int, int>> anchors;
    for (int p = tails.back(); p >= 0; p = prev[p]) anchors.push_back(pairs[p]);
    std::reverse(anchors.begin(), anchors.end());
    int a = g.a0, b = g.b0;
    for (auto& [x, y] : anchors) {
      keepA[x] = keepB[y] = 1;
      if (x > a || y > b) work.push_back({a, x, b, y});
      a = x + 1; b = y + 1;
    }
    if (a < g.a1 || b < g.b1) work.push_back({a, g.a1, b, g.b1});
  }
  int i = 0, j = 0;
  while (i < N || j < M) {
    int k = 0;
    while (i < N && j < M && keepA[i] && keepB[j]) { i++; j++; k++; }
    if (k) out.push_back(mk(KEEP, {}, {k}));
    int dr = 0;
    while (i < N && !keepA[i]) { i++; dr++; }
    if (dr) out.push_back(mk(DROP_OP, {}, {dr}));
    std::vector<Ins> add;
    while (j < M && !keepB[j]) add.push_back(B[j++]);
    if (!add.empty()) { out.push_back(mk(PATCH_OP, {}, {(int64_t)add.size()})); for (auto& x : add) out.push_back(std::move(x)); }
    if (!k && !dr && add.empty()) break;
  }
  return out;
}
// The delta program from base to target: its pool extends the base's; KEEP and DROP_OP walk the base's ops.
std::string make_delta(const Program& base, const Program& target, bool deflate) {
  std::vector<Ins> v;
  Writer be;
  be.body(base.ins);
  std::vector<Ins> script = diff_ops(base.ins, target.ins);
  v.push_back(mk(DIFF_BASE, {hex16(digest_of(base)), hex16(digest_of(target))}, {(int64_t)be.pool.size(), (int64_t)base.ins.size()}));
  for (auto& x : script) v.push_back(std::move(x));
  v.push_back(mk(END));
  // The delta's own strings come after the base's slots; times and offsets are deltas along the target's ops.
  Writer e;
  e.base_pool = be.pool;
  // Encode: patched ops carry their own state, so walk the target in order (kept ops advance the state too).
  e.counting = true;
  for (auto& x : v) if (x.op != KEEP) e.ins(x);
  for (size_t i = 0; i < e.base_pool.size(); i++) e.slot[e.base_pool[i]] = (uint32_t)i;
  std::vector<std::pair<std::string, uint64_t>> own;
  for (auto& kv : e.uses) if (!e.slot.count(kv.first)) own.push_back(kv);
  std::sort(own.begin(), own.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
  for (auto& kv : own) { e.slot[kv.first] = (uint32_t)(e.base_pool.size() + e.pool.size()); e.pool.push_back(kv.first); }
  e.counting = false;
  cap::Out h;
  h.u(e.pool.size());
  for (auto& s : e.pool) pool_put(h, s);
  h.u(v.size());
  e.o = cap::Out();
  e.st = St();
  size_t bi = 0;  // position in the base
  for (auto& x : v) {
    const St keep = e.st;
    e.ins(x);
    if (x.op == KEEP || x.op == DROP_OP || x.op == PATCH_OP || x.op == DIFF_BASE || x.op == END) e.st = keep;  // script ops do not move the state
    if (x.op == KEEP) for (int64_t k = 0; k < x.n[0]; k++, bi++) e.st.after(base.ins[bi]);
    else if (x.op == DROP_OP) bi += x.n[0];
  }
  return frame(h.b + e.o.b, target.profile, (deflate ? F_DEFLATE : 0) | F_DELTA);
}
// Applies a delta to its base: the target program, checked against the digest the delta names.
bool apply(const Program& base, const std::string& w, Program& out, std::string& why) {
  Frame f;
  if (!unframe(w, f, why)) return false;
  if (!(f.flags & F_DELTA)) { why = "not a delta program"; return false; }
  Writer be;
  be.body(base.ins);
  Reader d;
  d.base_pool = &be.pool;
  cap::In in(f.body);
  d.in = &in;
  d.pool = be.pool;
  const uint64_t np = in.u();
  if (!in.ok || np > f.body.size()) { why = "truncated micro-program"; return false; }
  for (uint64_t k = 0; k < np && in.ok; k++) { std::string t; if (pool_get(in, t)) d.pool.push_back(t); }
  const uint64_t nops = in.u();
  if (!in.ok) { why = "truncated micro-program"; return false; }
  Ins x;
  if (!nops || !d.ins(x) || x.op != DIFF_BASE) { why = d.why.empty() ? "a delta program starts with DIFF_BASE" : d.why; return false; }
  if (u64_of(x.s[0]) != digest_of(base)) { why = "delta base mismatch: the delta was made from program " + x.s[0] + ", not " + hex16(digest_of(base)); return false; }
  if ((size_t)x.n[0] != be.pool.size() || (size_t)x.n[1] != base.ins.size()) { why = "delta base mismatch (pool or op count)"; return false; }
  const std::string target = x.s[1];
  out = Program();
  out.profile = f.profile;
  size_t bi = 0;
  for (uint64_t k = 1; k < nops; k++) {
    if (!d.ins(x)) { why = d.why; return false; }
    if (x.op == END) break;
    if (x.op == KEEP) {
      if (bi + x.n[0] > base.ins.size()) { why = "delta keeps past the base's end"; return false; }
      for (int64_t j = 0; j < x.n[0]; j++, bi++) { out.ins.push_back(base.ins[bi]); d.st.after(base.ins[bi]); }
    } else if (x.op == DROP_OP) {
      bi += x.n[0];
      if (bi > base.ins.size()) { why = "delta drops past the base's end"; return false; }
    } else if (x.op == PATCH_OP) {
      for (int64_t j = 0; j < x.n[0]; j++) { Ins y; if (!d.ins(y)) { why = d.why; return false; } out.ins.push_back(std::move(y)); k++; }
    } else { why = "unexpected op in a delta program"; return false; }
  }
  if (hex16(digest_of(out)) != target) { why = "delta applied to its base does not give the program it names (" + target + ")"; return false; }
  return true;
}

// ---------------------------------------------------------------- expanding: records back, per-capsule ops derived
struct Rehydrated { std::string ref, commit, source, record, record_id, capsule_id, workspace; long long time = 0; bool has_source = false, has_record = false; };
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
std::string capsule_id(const std::string& commit, long long time, const std::string& ws, const std::string& source, const std::string& record_id) {
  return cap::sha1_hex("capsule\n" + commit + "\n" + std::to_string(time) + "\n" + ws + "\n" + source + "\n" + record_id).substr(0, 16);
}
// strict: every record must come back and match its id (else an error); otherwise a capsule whose record this build cannot
// re-derive (another analyzer) keeps its source only (a store import re-analyses sources anyway).
bool expand(const Program& p, Expanded& x, std::string& why, bool strict = true) {
  x = Expanded();
  x.records = p.profile == LOSSLESS;
  // Find the capsules (a cheap pass), then rehydrate them on actor kernels (re-analysis, record ids, packaging and the
  // derived ops are independent per capsule), then assemble in program order: the first failing capsule is the one reported.
  struct At { size_t op = 0; Rehydrated r; bool stored_record = false, ok = true, header_ok = true; std::string why; std::vector<Ins> ops; };
  std::vector<At> at;
  for (size_t i = 0; i < p.ins.size(); i++) {
    const Ins& in = p.ins[i];
    if (in.op != CAPSULE) continue;
    At a;
    a.op = i;
    Rehydrated& r = a.r;
    r.ref = unlex(in.s[0]); r.commit = in.s[1]; r.workspace = in.s[2]; r.record_id = in.s[3]; r.time = in.n[0];
    r.capsule_id = capsule_id(in.s[1], in.n[0], in.s[2], in.s[0], in.s[3]);
    for (size_t j = i + 1; j < p.ins.size() && (p.ins[j].op == SRC || p.ins[j].op == REC); j++) {
      if (p.ins[j].op == SRC) { r.source = p.ins[j].b; r.has_source = true; }
      else { r.record = p.ins[j].b; r.has_record = a.stored_record = true; }
    }
    at.push_back(std::move(a));
  }
  if (p.profile == LOSSLESS)
    actor::parallel_for(at.size(), 1, [&](size_t b, size_t e) {
      for (size_t k = b; k < e; k++) {
        At& a = at[k];
        Rehydrated& r = a.r;
        const Ins& in = p.ins[a.op];
        if (!r.has_record && r.has_source) { r.record = analyze_impl(r.source, r.ref); r.has_record = true; }
        a.ok = r.has_record && cap::git_blob_id(r.record) == r.record_id;
        if (!a.ok) {
          a.why = "capsule " + r.capsule_id + " (" + r.ref + "): " + (!r.has_record ? "it has neither source nor record" : a.stored_record ? "its record does not match its record_id" :
                  "re-analysing its source does not give its record (record_id " + r.record_id + "); this build's analyzer is " + kAnalyzerVersion);
          continue;
        }
        const cap::Capsule c = cap::build(r.commit, r.time, r.record);
        a.header_ok = c.source == in.s[0] && c.workspace == in.s[2] && c.analyzer == in.s[4] && c.schema == in.s[5];
        if (!a.header_ok) a.why = "capsule " + r.capsule_id + ": its header differs from its record";
        a.ops = capsule_ops(c, r.source, r.has_source);
      }
    });
  size_t next = 0;
  for (size_t i = 0; i < p.ins.size(); i++) {
    const Ins& in = p.ins[i];
    if (in.op == SRC || in.op == REC) continue;
    x.ins.push_back(in);
    if (in.op != CAPSULE) continue;
    At& a = at[next++];
    Rehydrated& r = a.r;
    if (r.has_source) { x.with_source++; x.source_bytes += r.source.size(); }
    if (p.profile == LOSSLESS) {
      if (!a.ok) {
        if (strict) { why = a.why; return false; }
        r.record.clear(); r.has_record = false; x.records = false;
      } else {
        if (!a.header_ok) {
          if (strict) { why = a.why; return false; }
          x.records = false;
        }
        for (auto& y : a.ops) x.ins.push_back(std::move(y));
        x.record_bytes += r.record.size();
      }
    }
    x.caps.push_back(std::move(r));
  }
  if (x.caps.empty()) x.records = false;
  return true;
}

// ---------------------------------------------------------------- the VM
struct Lane { std::string id; double base = 0; std::vector<Reason> rs; std::vector<Chunk> ch; int e2 = 0, neff = 0; };
struct KernelP { std::string name; int k = 0, m = 0; uint32_t pol = 0; std::vector<std::vector<uint32_t>> mono; };
struct Vm {
  bool qpu = false;
  double t = 0.5, boundary = 0;
  std::map<std::string, std::vector<std::string>> fam;  // "family\targ" -> projected lines
  std::vector<Lane> lanes;
  std::vector<double> mant;  // each lane's product: mant * 2^ex
  std::vector<int> ex;
  std::vector<char> below;
  std::vector<KernelP> kernels;
  std::vector<std::vector<uint32_t>> tables;
  std::vector<Ins> answers;
  size_t capsules = 0, statements = 0, bounds = 0, blades = 0, edges = 0, hops = 0, roots = 0;
  size_t bounds_checked = 0, bounds_range = 0, bounds_disagree = 0, alpha_mismatch = 0, fused = 0, chunks = 0, factors = 0, unknown_kernels = 0, kernel_rows = 0;
  std::map<int, size_t> neff_hist;
  int alpha_min = 0, alpha_max = 0;
  std::vector<std::string> problems;
};
int dec_cmp(const std::string& a, const std::string& b, bool& ok) {
  cap::Dec x, y, d;
  ok = cap::dec_parse(a, x) && cap::dec_parse(b, y) && cap::dec_add(x, cap::dec_neg(y), d);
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
qpu::Circuit kernel_circuit(const KernelP& kp) {
  qpu::Circuit c;
  c.name = "mmprog.kernel." + kp.name;
  c.n = kp.k + kp.m;
  for (int i = 0; i < kp.k; i++) c.g.push_back(qpu::G1(qpu::H, i));
  for (int i = 0; i < kp.k; i++) if (kp.pol >> i & 1) c.g.push_back(qpu::G1(qpu::X, i));
  for (int j = 0; j < kp.m; j++) c.g.push_back(qpu::G1(qpu::H, kp.k + j));
  for (int j = 0; j < kp.m; j++)
    for (uint32_t y : kp.mono[j]) { qpu::Gate g; g.k = qpu::MCP; g.q = kp.k + j; g.mask = (uint64_t)y | (1ULL << (kp.k + j)); g.a = qr::pi_angle(); c.g.push_back(g); }
  for (int j = 0; j < kp.m; j++) c.g.push_back(qpu::G1(qpu::H, kp.k + j));
  for (int i = 0; i < kp.k; i++) if (kp.pol >> i & 1) c.g.push_back(qpu::G1(qpu::X, i));
  return c;
}
std::vector<uint32_t> kernel_table(const KernelP& kp, bool on_qpu) {
  std::vector<uint32_t> t((size_t)1 << kp.k);
  if (!on_qpu) {
    for (auto& d : qr::defs()) if (d.name == kp.name) { for (uint32_t x = 0; x < t.size(); x++) t[x] = d.truth(x); return t; }
    return {};
  }
  const qpu::State s = qpu::run_fused(qpu::compile(kernel_circuit(kp), true), false);
  for (uint32_t x = 0; x < t.size(); x++) {
    uint32_t best = 0;
    double bm = -1;
    for (uint32_t y = 0; y < (1u << kp.m); y++) { const double a = std::abs(s[x | (size_t)y << kp.k]); if (a > bm) { bm = a; best = y; } }
    t[x] = best;
  }
  return t;
}
std::string fkey(const std::string& family, const std::string& arg) { return family + "\t" + arg; }

// Interprets the expanded ops: classical, or in the QPU space (lanes and kernels on the simulator).
Vm interpret(const std::vector<Ins>& ins, bool on_qpu) {
  Vm v;
  v.qpu = on_qpu;
  std::map<std::string, std::vector<std::string>> adj;
  std::vector<std::string> roots;
  Lane* cur = nullptr;
  size_t pending = 0;  // factors left in the current chunk
  for (size_t i = 0; i < ins.size(); i++) {
    const Ins& x = ins[i];
    switch (x.op) {
      case CAPSULE: v.capsules++; break;
      case STMT: v.statements++; break;
      case BOUND: v.bounds++; break;
      case EMIT_BLADE: v.blades++; break;
      case POLARITY_EDGE: v.edges++; break;
      case SUPERSEDE_TAG: v.fam[fkey("supersessions", "")].push_back("S|" + x.s[0] + "|" + x.s[1] + "|" + x.s[2] + "|" + x.s[3]); break;
      case CONFLICT_TAG: v.fam[fkey("conflicts", "")].push_back("C|" + x.s[0] + "|" + x.s[1] + "|" + x.s[2] + "|" + x.s[3] + "|" + x.s[4]); break;
      case CHK_BOUND: {
        v.fam[fkey("rule_bounds", "")].push_back("B|" + x.s[0] + "|" + x.s[1] + "|" + x.s[2] + "|" + x.s[3] + "|" + x.s[4] + "|" + x.s[5] + "|" + x.s[6] + "|" + x.s[7]);
        // A point value is rechecked in exact decimals: the bound must not hold. Ranges are the reasoner's to judge.
        if (x.s[8] == "=" || x.s[8].empty()) {
          bool ok = false, known = false;
          const int c = dec_cmp(x.s[6], x.s[5], ok);
          const bool h = holds(c, x.s[4], known);
          if (!ok || !known) v.bounds_range++;
          else { v.bounds_checked++; if (h) { v.bounds_disagree++; v.problems.push_back("bound " + x.s[1] + " holds for " + x.s[2] + " in exact decimals"); } }
        } else v.bounds_range++;
        break;
      }
      case SIN2_AMP: v.t = num_of(x.s[0]); v.boundary = num_of(x.s[1]); break;
      case LANE: v.lanes.push_back(Lane()); cur = &v.lanes.back(); cur->id = x.s[0]; cur->base = num_of(x.s[1]); pending = 0; break;
      case FUSE_ROT:
        if (cur && x.n[0] >= 0 && x.n[0] <= 8) { cur->ch.push_back({(size_t)x.n[0], x.n[1] != 0}); pending = (size_t)x.n[0]; v.chunks++; if (x.n[1]) v.fused++; }
        else v.problems.push_back("FUSE_ROT outside a lane, or wider than 8 factors");
        break;
      case ATTENUATE:
        if (cur && pending) {
          Reason r;
          r.type = x.s[0]; r.factor = num_of(x.s[1]); r.hops = (int)x.n[0]; r.strength = r.hops > 0 ? num_of(x.s[2]) : 1;
          cur->rs.push_back(r); pending--; v.factors++;
        } else v.problems.push_back("ATTENUATE outside a chunk");
        break;
      case SCALE_EXP2: if (cur) { cur->e2 = (int)x.n[0]; cur->neff = (int)x.n[1]; } break;
      case IMPACT_HOP: adj[x.s[0]].push_back(x.s[1]); v.hops++; break;
      case IMPACT_ROOT: roots.push_back(x.s[0]); break;
      case WHATIF: {
        const std::string k = fkey("what_if", x.s[0]);
        v.fam[k].push_back("W|" + x.s[0] + "|mergeable|" + (x.n[0] ? "true" : "false"));
        for (int64_t j = 0; j < x.n[1] && i + 1 < ins.size() && ins[i + 1].op == WHATIF_TAG; j++) {
          const Ins& t = ins[++i];
          v.fam[k].push_back("W|" + x.s[0] + "|" + t.s[0] + "|" + t.s[1] + "|" + t.s[2]);
        }
        break;
      }
      case RM_KERNEL: {
        // A kernel's register is bounded (2^(k+m) amplitudes): a program cannot ask for more.
        if (x.n[0] < 1 || x.n[1] < 1 || x.n[0] > 16 || x.n[1] > 4) { v.problems.push_back("kernel " + x.s[0] + " is too large"); v.kernels.push_back(KernelP()); v.kernels.back().k = -1; break; }
        KernelP kp; kp.name = x.s[0]; kp.k = (int)x.n[0]; kp.m = (int)x.n[1]; kp.pol = (uint32_t)x.n[2]; kp.mono.assign(kp.m, {}); v.kernels.push_back(kp);
        break;
      }
      case RM_TERM:
        if (!v.kernels.empty() && v.kernels.back().k > 0 && x.n[0] >= 0 && x.n[0] < v.kernels.back().m && x.n[1] >= 0 && x.n[1] < (1LL << v.kernels.back().k))
          v.kernels.back().mono[x.n[0]].push_back((uint32_t)x.n[1]);
        else v.problems.push_back("RM_TERM outside its kernel");
        break;
      case ANSWER: v.answers.push_back(x); break;
      default: break;
    }
  }
  // Guardrail lanes: each lane's product (classical, and on the QPU its chunk circuits) is one fused kernel over the lanes;
  // the tally after it runs in lane order.
  const size_t nl = v.lanes.size();
  v.mant.resize(nl); v.ex.resize(nl); v.below.resize(nl);
  std::vector<char> mismatch(nl), uncovered(nl);
  actor::parallel_for(nl, 4, [&](size_t b, size_t e) {
    for (size_t i = b; i < e; i++) {
      const Lane& l = v.lanes[i];
      double cm = 0; int ce = 0;
      product_classical(l, cm, ce);
      mismatch[i] = ce != l.e2 && cm != 0;
      size_t in_chunks = 0;
      for (auto& c : l.ch) in_chunks += c.k;
      uncovered[i] = in_chunks != l.rs.size();
      if (on_qpu && !uncovered[i]) product_qpu(l, v.mant[i], v.ex[i]); else { v.mant[i] = cm; v.ex[i] = ce; }
      v.below[i] = round3(value_of(v.mant[i], v.ex[i])) < v.t;
    }
  });
  bool first = true;
  for (size_t i = 0; i < nl; i++) {
    const Lane& l = v.lanes[i];
    v.alpha_mismatch += mismatch[i];
    if (uncovered[i]) v.problems.push_back("lane " + l.id + ": its chunks do not cover its factors");
    if (v.below[i]) v.fam[fkey("guardrails", "")].push_back("G|" + l.id);
    v.neff_hist[l.neff]++;
    if (first || l.e2 < v.alpha_min) v.alpha_min = l.e2;
    if (first || l.e2 > v.alpha_max) v.alpha_max = l.e2;
    first = false;
  }
  if (v.alpha_mismatch) v.problems.push_back(std::to_string(v.alpha_mismatch) + " lane(s) whose product's exponent is not their SCALE_EXP2");
  // Impact: breadth first from each root, at most 5 hops.
  for (auto& r : roots) {
    v.roots++;
    std::map<std::string, int> depth{{r, 0}};
    std::vector<std::string> fr{r};
    for (int d = 1; d <= 5 && !fr.empty(); d++) {
      std::vector<std::string> nx;
      for (auto& n : fr) for (auto& m : adj[n]) if (!depth.count(m)) { depth[m] = d; nx.push_back(m); }
      fr = nx;
    }
    auto& lines = v.fam[fkey("impact", r)];
    for (auto& kv : depth) if (kv.first != r) lines.push_back("I|" + r + "|" + kv.first + "|" + std::to_string(kv.second));
  }
  // Kernels.
  // Decision kernels: each table (its circuit on the QPU) on its own actor.
  v.tables = actor::parallel_map<std::vector<uint32_t>>(v.kernels.size(), 1, [&](size_t i) { return v.kernels[i].k < 0 ? std::vector<uint32_t>() : kernel_table(v.kernels[i], on_qpu); });
  for (size_t i = 0; i < v.kernels.size(); i++) {
    if (v.kernels[i].k >= 0 && v.tables[i].empty()) { v.unknown_kernels++; v.problems.push_back("kernel " + v.kernels[i].name + " is not one this build knows"); }
    v.kernel_rows += v.tables[i].size();
  }
  for (auto& kv : v.fam) std::sort(kv.second.begin(), kv.second.end());
  return v;
}
// The answers whose projection the VM recomputes: digest each family's lines and compare with ANSWER.
struct FamilyCheck { std::string family, op, arg; bool same = false; };
std::vector<FamilyCheck> check_answers(const Vm& v) {
  std::vector<FamilyCheck> out;
  static const std::vector<std::string> none;
  for (auto& a : v.answers) {
    if (a.s[4] == hex16(0)) continue;  // no projection: the reasoner's alone
    const std::string arg = a.s[0] == "what_if" ? a.s[2].substr(7) : a.s[0] == "impact" ? a.s[2] : "";
    auto it = v.fam.find(fkey(a.s[0], arg));
    out.push_back({a.s[0], a.s[1], a.s[2], hex16(lines_digest(it == v.fam.end() ? none : it->second)) == a.s[4]});
  }
  return out;
}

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
    const std::string b = reason_impl("engine.begin", "{\"mode\":" + jquote(mode) + ",\"timings\":false,\"label\":\"mmprog\",\"ops\":[" + ops + "]}");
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

// ---------------------------------------------------------------- telemetry, envelopes, reading any form
std::string meta(const std::vector<Ins>& ins, const std::string& key) {
  for (auto& x : ins) if (x.op == META && x.s[0] == key) return x.s[1];
  return "";
}
std::string pct(double x) { char b[32]; snprintf(b, sizeof b, "%.1f", x); return b; }
std::string ratio(double x) { char b[32]; snprintf(b, sizeof b, "%.3f", x); return b; }
// Sizes measured at compile time, kept in META so a reader can report them too.
Sizes sizes_of(const std::vector<Version>& vs) {
  Sizes z;
  std::vector<std::string> recs(vs.size());
  std::vector<std::pair<size_t, size_t>> enc = actor::parallel_map<std::pair<size_t, size_t>>(vs.size(), 1, [&](size_t i) {
    recs[i] = vs[i].record.empty() && vs[i].has_source ? analyze_impl(vs[i].source, vs[i].ref) : vs[i].record;
    const cap::Capsule c = cap::build(vs[i].commit, vs[i].time, recs[i]);
    return std::make_pair(cap::to_json(c).size() + 1, cap::to_wire(c).size());
  });
  for (size_t i = 0; i < vs.size(); i++) {
    z.raw_source += vs[i].has_source ? vs[i].source.size() : 0;
    z.records += recs[i].size();
    z.capsule_json += enc[i].first;
    z.capsule_wire += enc[i].second;
    z.snapshot_json += vs[i].has_source ? jquote(vs[i].source).size() + jquote(vs[i].ref).size() + 32 : 0;
  }
  return z;
}
std::string telemetry(const Program& p, const std::string& wire, const Frame& f, const std::vector<std::string>& pool) {
  std::map<std::string, size_t> by_op;
  size_t lanes = 0, fused = 0, chunks = 0, caps = 0, src = 0, rec = 0, src_bytes = 0;
  std::map<int64_t, size_t> neff;
  int64_t amin = 0, amax = 0;
  bool first = true;
  for (auto& x : p.ins) {
    by_op[def_of(x.op)->name]++;
    if (x.op == CAPSULE) caps++;
    if (x.op == SRC) { src++; src_bytes += x.b.size(); }
    if (x.op == REC) rec++;
    if (x.op == LANE) lanes++;
    if (x.op == FUSE_ROT) { chunks++; if (x.n[1]) fused++; }
    if (x.op == SCALE_EXP2) {
      neff[x.n[1]]++;
      if (first || x.n[0] < amin) amin = x.n[0];
      if (first || x.n[0] > amax) amax = x.n[0];
      first = false;
    }
  }
  const size_t raw = (size_t)atoll(meta(p.ins, "raw_source_bytes").c_str()), js = (size_t)atoll(meta(p.ins, "capsule_json_bytes").c_str());
  std::string ops = "{", ne = "{";
  for (auto& kv : by_op) ops += (ops.size() > 1 ? "," : "") + jquote(kv.first) + ":" + std::to_string(kv.second);
  for (auto& kv : neff) ne += (ne.size() > 1 ? "," : "") + jquote(std::to_string(kv.first)) + ":" + std::to_string(kv.second);
  return "{\"profile\":" + jquote(profile_name(p.profile)) + ",\"verbatim_text\":" + (p.profile == LOSSLESS ? "true" : "false") +
         ",\"raw_source_bytes\":" + std::to_string(raw) + ",\"micro_program_bytes\":" + std::to_string(wire.size()) +
         ",\"ratio_vs_raw\":" + (raw ? ratio((double)wire.size() / raw) : "null") +
         ",\"capsule_json_bytes\":" + std::to_string(js) + ",\"savings_vs_json_pct\":" + (js ? pct(100.0 * (1.0 - (double)wire.size() / js)) : "null") +
         ",\"record_bytes\":" + (meta(p.ins, "record_bytes").empty() ? "null" : meta(p.ins, "record_bytes")) +
         ",\"capsule_wire_bytes\":" + (meta(p.ins, "capsule_wire_bytes").empty() ? "null" : meta(p.ins, "capsule_wire_bytes")) +
         ",\"body_bytes\":" + std::to_string(f.raw_len) + ",\"deflate\":" + (f.flags & F_DEFLATE ? "true" : "false") +
         ",\"op_count\":" + std::to_string(p.ins.size()) + ",\"dictionary_entries\":" + std::to_string(pool.size()) +
         ",\"capsules\":" + std::to_string(caps) + ",\"sources\":" + std::to_string(src) + ",\"source_bytes\":" + std::to_string(src_bytes) + ",\"records_stored\":" + std::to_string(rec) +
         ",\"lanes\":" + std::to_string(lanes) + ",\"chunks\":" + std::to_string(chunks) + ",\"fused_chunks\":" + std::to_string(fused) +
         ",\"n_eff\":" + ne + "},\"alpha_eff\":" + (first ? "null" : "{\"min\":" + std::to_string(amin) + ",\"max\":" + std::to_string(amax) + "}") +
         ",\"digest\":\"" + hex16(f.digest) + "\",\"crc32\":\"" + hex16(crc32(wire, wire.size() - 4)).substr(8) + "\",\"ops\":" + ops + "}}";
}
std::string envelope(const std::string& wire, const std::string& tel, const Frame& f) {
  return "{\"format\":\"meaning-mmprog\",\"version\":" + std::to_string(kVersion) + ",\"profile\":" + jquote(profile_name(f.profile)) +
         ",\"delta\":" + (f.flags & F_DELTA ? "true" : "false") + ",\"encoding\":\"base64\",\"bytes\":" + std::to_string(wire.size()) +
         ",\"digest\":\"" + hex16(f.digest) + "\",\"telemetry\":" + tel + ",\"program\":\"" + cap::b64(wire) + "\"}";
}
// A program as given: .mmprog bytes, their base64, or a JSON envelope.
bool read_any(const std::string& in, std::string& wire, std::string& why) {
  if (in.compare(0, 4, "MMPG") == 0) { wire = in; return true; }
  size_t a = 0;
  while (a < in.size() && isspace((unsigned char)in[a])) a++;
  if (a < in.size() && in[a] == '{') {
    Parser p(in);
    const J j = p.all();
    if (!p.ok || j.t != 'o' || j.at("format").s != "meaning-mmprog") { why = "not a meaning micro-program (a JSON envelope has \"format\":\"meaning-mmprog\")"; return false; }
    if (j.at("version").d != kVersion) { why = "micro-program envelope version " + jstr(j.at("version")) + " is not supported (this build reads " + std::to_string(kVersion) + ")"; return false; }
    if (j.at("program").t != 's' || !cap::unb64(j.at("program").s, wire)) { why = "the envelope's program is not base64"; return false; }
    if ((size_t)j.at("bytes").d != wire.size()) { why = "truncated micro-program (the envelope says " + jstr(j.at("bytes")) + " bytes, its program has " + std::to_string(wire.size()) + ")"; return false; }
    return true;
  }
  std::string t;
  for (char c : in) if (!isspace((unsigned char)c)) t += c;
  if (!t.empty() && cap::unb64(t, wire) && wire.compare(0, 4, "MMPG") == 0) return true;
  why = "not a meaning micro-program (want .mmprog bytes, their base64, or a JSON envelope)";
  return false;
}

// ---------------------------------------------------------------- compile to bytes
struct Compiled { std::string wire, tel; Program p; Frame f; std::vector<std::string> pool; size_t raw = 0; };
Compiled compile(const Each& each, const Options& opt) {
  Compiled c;
  std::string why;
  c.p.profile = opt.profile;
  Sizes z;
  c.p.ins = compile_ops(each, opt, z, why);
  c.raw = z.raw_source;
  // Measured sizes, before END.
  std::vector<Ins> m = {mk(META, {"raw_source_bytes", std::to_string(z.raw_source)}), mk(META, {"record_bytes", std::to_string(z.records)}),
                        mk(META, {"capsule_json_bytes", std::to_string(z.capsule_json)}), mk(META, {"capsule_wire_bytes", std::to_string(z.capsule_wire)})};
  if (c.p.ins.empty()) return c;
  c.p.ins.insert(c.p.ins.begin() + 1, m.begin(), m.end());
  c.wire = encode(c.p, opt.deflate, &c.pool);
  std::string w;
  unframe(c.wire, c.f, w);
  c.tel = telemetry(c.p, c.wire, c.f, c.pool);
  return c;
}
Compiled compile(const std::vector<Version>& vs, const Options& opt) { return compile(each_of(vs), opt); }
std::vector<Version> demo_versions() {
  const auto ds = demo_ingest();
  return actor::parallel_map<Version>(ds.size(), 1, [&](size_t i) {
    const auto& s = ds[i];
    Version v; v.ref = s[1]; v.commit = s[2]; v.time = atoll(s[3].c_str()); v.source = s[4]; v.has_source = true; v.record = analyze_impl(s[4], s[1]);
    return v;
  });
}
Options options_of(const J& j) {
  Options o;
  if (j.at("profile").s == "micro-compact" || j.at("profile").s == "compact") o.profile = COMPACT;
  if (j.at("deflate").t == 'b') o.deflate = j.at("deflate").d != 0;
  if (j.at("answers").t == 'b') o.answers = j.at("answers").d != 0;
  if (j.at("kernels").t == 'b') o.kernels = j.at("kernels").d != 0;
  if (j.at("whatif").t == 'b') o.whatif = j.at("whatif").d != 0;
  if (j.at("threshold").t == 'd') o.threshold = j.at("threshold").d;
  if (j.at("roots").t == 'd') o.roots = (size_t)j.at("roots").d;
  return o;
}

// The delta from base to target as an envelope (the target's telemetry), with both digests and the sizes it saves.
std::string delta_envelope(const Program& base, const Program& target) {
  const std::string d = make_delta(base, target, true), full = encode(target, true);
  Frame df;
  std::string why;
  unframe(d, df, why);
  Writer e;
  e.body(target.ins);
  const std::string env = envelope(d, telemetry(target, full, df, e.pool), df);
  return env.substr(0, env.size() - 1) + ",\"base_digest\":\"" + hex16(digest_of(base)) + "\",\"target_digest\":\"" + hex16(digest_of(target)) + "\",\"delta_bytes\":" + std::to_string(d.size()) +
         ",\"target_bytes\":" + std::to_string(full.size()) + ",\"saving_pct\":" + pct(100.0 * (1.0 - (double)d.size() / full.size())) + "}";
}

// ---------------------------------------------------------------- reading a program (a delta through its base)
bool load(const std::string& text, const std::string& base_text, Program& p, Frame& f, std::string& why) {
  std::string wire;
  if (!read_any(text, wire, why)) return false;
  if (!unframe(wire, f, why)) return false;
  if (!(f.flags & F_DELTA)) return decode(wire, p, why);
  if (base_text.empty()) { why = "this is a delta program: give its base program too"; return false; }
  std::string bw;
  Program base;
  if (!read_any(base_text, bw, why) || !decode(bw, base, why)) { why = "base: " + why; return false; }
  return apply(base, wire, p, why);
}

std::string disasm(const Ins& x) {
  const OpDef* d = def_of(x.op);
  std::string o = d->name;
  size_t si = 0, ni = 0;
  auto shortq = [](const std::string& s) { return jquote(s.size() > 48 ? s.substr(0, 45) + "..." : s); };
  for (const char* p = d->schema; *p; p++) {
    o += ' ';
    switch (*p) {
      case 's': case 'x': case 'h': case 'c': case '8': o += shortq(x.s[si++]); break;
      case 'u': case 'z': case 't': case 'o': o += std::to_string(x.n[ni++]); break;
      case 'b': case 'R': o += "<" + std::to_string(x.b.size()) + " bytes>"; break;
      case 'L': { const int64_t k = x.n[ni++]; o += "[" + std::to_string(k) + "]"; si += (size_t)k; break; }
    }
  }
  return o;
}

std::string run_json(const std::string& mode, const std::string& text, const std::string& base_text) {
  Program p;
  Frame f;
  std::string why;
  if (!load(text, base_text, p, f, why)) return "{\"error\":" + jquote(why) + "}";
  Expanded x;
  if (!expand(p, x, why)) return "{\"error\":" + jquote(why) + "}";
  Classical classical;
  std::vector<std::string> modes = mode == "all" || mode.empty() ? std::vector<std::string>{"classical", "qpu", "parity"} : std::vector<std::string>{mode};
  for (auto& m : modes) if (m != "classical" && m != "qpu" && m != "parity") return "{\"error\":\"mode is classical, qpu, parity or all\"}";
  std::vector<Ins> answers;
  for (auto& y : x.ins) if (y.op == ANSWER) answers.push_back(y);
  bool all_ok = true;
  std::string out = "[";
  std::unique_ptr<Vm> vc, vq;
  for (size_t mi = 0; mi < modes.size(); mi++) {
    const std::string& m = modes[mi];
    if ((m == "classical" || m == "parity") && !vc) vc.reset(new Vm(interpret(x.ins, false)));
    if ((m == "qpu" || m == "parity") && !vq) vq.reset(new Vm(interpret(x.ins, true)));
    const Vm& v = m == "classical" ? *vc : *vq;
    // The VM's families against the compiled projections.
    std::map<std::string, std::pair<size_t, size_t>> fams;  // family -> (checked, same)
    for (auto& c : check_answers(v)) { auto& e = fams[c.family]; e.first++; if (c.same) e.second++; }
    std::string fj = "{";
    bool vm_ok = v.problems.empty();
    for (auto& kv : fams) { fj += (fj.size() > 1 ? "," : "") + jquote(kv.first) + ":" + (kv.second.first == kv.second.second ? "true" : "false"); vm_ok &= kv.second.first == kv.second.second; }
    fj += "}";
    size_t below = 0;
    for (char b : v.below) below += b;
    std::string pj = "null";
    if (m == "parity") {
      size_t mask_diff = 0, table_diff = 0, fam_diff = 0;
      double rel = 0;
      for (size_t i = 0; i < vc->lanes.size() && i < vq->lanes.size(); i++) {
        mask_diff += vc->below[i] != vq->below[i];
        if (vc->mant[i] != 0) rel = std::max(rel, std::fabs(std::ldexp(vq->mant[i], vq->ex[i] - vc->ex[i]) - vc->mant[i]) / std::fabs(vc->mant[i]));
      }
      for (size_t i = 0; i < vc->tables.size() && i < vq->tables.size(); i++)
        for (size_t r = 0; r < vc->tables[i].size() && r < vq->tables[i].size(); r++) table_diff += vc->tables[i][r] != vq->tables[i][r];
      fam_diff = vc->fam != vq->fam;
      const bool same = !mask_diff && !table_diff && !fam_diff && rel <= 1e-9;
      vm_ok &= same;
      pj = "{\"lanes_compared\":" + std::to_string(vc->lanes.size()) + ",\"mask_diff\":" + std::to_string(mask_diff) + ",\"max_rel_err\":\"" + (rel <= 1e-12 ? "<=1e-12" : rel <= 1e-9 ? "<=1e-9" : "> 1e-9") +
           "\",\"kernel_rows_compared\":" + std::to_string(vc->kernel_rows) + ",\"kernel_rows_diff\":" + std::to_string(table_diff) + ",\"families_identical\":" + (fam_diff ? "false" : "true") +
           ",\"identical\":" + (same ? "true" : "false") + "}";
    }
    std::string pr = "[";
    for (size_t i = 0; i < v.problems.size() && i < 5; i++) pr += (i ? "," : "") + jquote(v.problems[i]);
    pr += "]";
    std::string vmj = "{\"families\":" + fj + ",\"lanes\":" + std::to_string(v.lanes.size()) + ",\"below\":" + std::to_string(below) + ",\"chunks\":" + std::to_string(v.chunks) +
                      ",\"fused_chunks\":" + std::to_string(v.fused) + ",\"bounds\":{\"rechecked\":" + std::to_string(v.bounds_checked) + ",\"ranges\":" + std::to_string(v.bounds_range) +
                      ",\"disagree\":" + std::to_string(v.bounds_disagree) + "},\"impact_roots\":" + std::to_string(v.roots) + ",\"kernels\":" + std::to_string(v.kernels.size()) +
                      ",\"kernel_rows\":" + std::to_string(v.kernel_rows) + ",\"parity\":" + pj + ",\"problems\":" + pr + ",\"ok\":" + (vm_ok ? "true" : "false") + "}";
    std::string rj = "null";
    bool r_ok = true;
    if (x.records && !answers.empty()) {
      const ModeRun r = reexec(x, answers, m);
      r_ok = r.identical == r.answers && r.projections_identical == r.projections && r.engine_match;
      std::string mm = "[";
      for (size_t i = 0; i < r.mismatches.size(); i++) mm += (i ? "," : "") + jquote(r.mismatches[i]);
      rj = "{\"answers\":" + std::to_string(r.answers) + ",\"identical\":" + std::to_string(r.identical) + ",\"projections\":" + std::to_string(r.projections) +
           ",\"projections_identical\":" + std::to_string(r.projections_identical) + ",\"backend\":" + jquote(r.backend) +
           ",\"engine_match\":" + (m == "parity" ? (r.engine_match ? "true" : "false") : "null") + ",\"mismatches\":" + mm + "],\"ok\":" + (r_ok ? "true" : "false") + "}";
    }
    all_ok &= vm_ok && r_ok;
    out += std::string(mi ? "," : "") + "{\"mode\":" + jquote(m) + ",\"vm\":" + vmj + ",\"reasoner\":" + rj + "}";
  }
  out += "]";
  return "{\"program\":{\"digest\":\"" + hex16(digest_of(p)) + "\",\"profile\":" + jquote(profile_name(p.profile)) + ",\"delta\":" + (f.flags & F_DELTA ? "true" : "false") +
         ",\"capsules\":" + std::to_string(x.caps.size()) + ",\"records\":" + (x.records ? "true" : "false") + ",\"answers\":" + std::to_string(answers.size()) +
         ",\"reasoner_rerun\":" + (x.records ? "true" : "false") + "},\"modes\":" + out + ",\"match\":" + (all_ok ? "true" : "false") + "}";
}

std::string inspect_json(const std::string& text, const std::string& base_text, size_t max_ops) {
  Program p;
  Frame f;
  std::string why;
  if (!load(text, base_text, p, f, why)) return "{\"error\":" + jquote(why) + "}";
  std::string wire;
  read_any(text, wire, why);
  Writer e;
  e.body(p.ins);
  std::string caps = "[", ops = "[";
  size_t nc = 0;
  for (size_t i = 0; i < p.ins.size(); i++) {
    const Ins& x = p.ins[i];
    if (x.op == CAPSULE && nc++ < 256) {
      bool src = i + 1 < p.ins.size() && p.ins[i + 1].op == SRC;
      caps += std::string(caps.size() > 1 ? "," : "") + "{\"capsule_id\":\"" + capsule_id(x.s[1], x.n[0], x.s[2], x.s[0], x.s[3]) + "\",\"source_id\":" + jquote(unlex(x.s[0])) +
              ",\"commit_sha\":" + jquote(x.s[1]) + ",\"time\":" + std::to_string(x.n[0]) + ",\"record_id\":\"" + x.s[3] + "\",\"source_bytes\":" + (src ? std::to_string(p.ins[i + 1].b.size()) : "null") + "}";
    }
    if (i < max_ops) ops += std::string(i ? "," : "") + jquote(disasm(x));
  }
  return "{\"header\":{\"magic\":\"MMPG\",\"version\":" + std::to_string(f.version) + ",\"profile\":" + jquote(profile_name(f.profile)) + ",\"deflate\":" + (f.flags & F_DEFLATE ? "true" : "false") +
         ",\"delta\":" + (f.flags & F_DELTA ? "true" : "false") + ",\"body_bytes\":" + std::to_string(f.raw_len) + ",\"digest\":\"" + hex16(f.digest) + "\",\"bytes\":" + std::to_string(f.bytes) +
         "},\"program_digest\":\"" + hex16(digest_of(p)) + "\",\"telemetry\":" + telemetry(p, f.flags & F_DELTA ? encode(p, true) : wire, f, e.pool) + ",\"capsules\":" + caps + "],\"ops\":" + ops + "]}";
}

// The demo's self-check: both profiles, round trips, records back byte for byte, deltas across commits, malformed input
// refused, and re-execution in every mode.
std::string demo_json(bool rerun) {
  const std::vector<Version> vs = demo_versions();
  Options lo, co, raw;
  co.profile = COMPACT;
  raw.deflate = false;
  const Compiled L = compile(vs, lo), C = compile(vs, co);
  const std::string Lraw = encode(L.p, false);
  std::string why;
  // Round trips: decode then encode gives the same bytes.
  Program pl, pc;
  const bool rt_l = decode(L.wire, pl, why) && encode(pl, true) == L.wire;
  const bool rt_c = decode(C.wire, pc, why) && encode(pc, true) == C.wire;
  // Records and sources back, byte for byte; and both profiles expand to the same ops.
  Expanded xl, xc;
  size_t same_rec = 0, same_src = 0;
  std::string why_x;
  const bool ex_l = expand(pl, xl, why_x), ex_c = expand(pc, xc, why_x);
  for (size_t i = 0; i < xl.caps.size() && i < vs.size(); i++) { same_rec += xl.caps[i].record == vs[i].record; same_src += xl.caps[i].source == vs[i].source; }
  auto strip = [](const std::vector<Ins>& v) { std::vector<Ins> o; for (auto& x : v) if (x.op != META) o.push_back(x); return o; };
  const bool same_ops = ex_l && ex_c && strip(xl.ins) == strip(xc.ins);
  // Deltas across the last commits.
  std::string deltas = "[";
  bool deltas_ok = true;
  size_t dsum = 0, fsum = 0;
  const size_t from = vs.size() > 4 ? vs.size() - 4 : 1;
  Compiled prev = compile(std::vector<Version>(vs.begin(), vs.begin() + from), lo);
  for (size_t k = from + 1; k <= vs.size(); k++) {
    const Compiled next = k == vs.size() ? L : compile(std::vector<Version>(vs.begin(), vs.begin() + k), lo);
    const std::string d = make_delta(prev.p, next.p, true);
    Program back;
    const bool ok = apply(prev.p, d, back, why) && digest_of(back) == digest_of(next.p);
    deltas_ok &= ok;
    dsum += d.size(); fsum += next.wire.size();
    deltas += std::string(deltas.size() > 1 ? "," : "") + "{\"versions\":" + std::to_string(k) + ",\"commit\":" + jquote(vs[k - 1].commit) + ",\"delta_bytes\":" + std::to_string(d.size()) +
              ",\"full_bytes\":" + std::to_string(next.wire.size()) + ",\"applies\":" + (ok ? "true" : "false") + "}";
    prev = next;
  }
  deltas += "]";
  // Malformed input is refused with a reason.
  auto refused = [&](std::string w, const char* want, const char* label) {
    Program q;
    std::string y;
    const bool bad = !decode(w, q, y);
    return std::string("{\"case\":") + jquote(label) + ",\"refused\":" + (bad ? "true" : "false") + ",\"error\":" + jquote(y) + ",\"ok\":" + (bad && y.find(want) != std::string::npos ? "true" : "false") + "}";
  };
  std::string flip = L.wire;
  flip[flip.size() / 2] ^= 0x40;
  std::string ver = L.wire;
  ver[4] = 9;
  std::string flags = L.wire;
  flags[6] |= 0x10;
  const std::string errs = "[" + refused("MMPX" + L.wire.substr(4), "bad magic", "bad magic") + "," + refused(ver, "version 9 is not supported", "unsupported version") + "," +
                           refused(flags, "bad micro-program header", "bad header") + "," + refused(L.wire.substr(0, 12), "truncated micro-program", "truncated header") + "," +
                           refused(L.wire.substr(0, L.wire.size() - 9), "truncated micro-program", "truncated body") + "," + refused(L.wire + "x", "after its checksum", "trailing bytes") + "," +
                           refused(flip, "checksum mismatch", "damaged byte") + "]";
  bool errs_ok = errs.find("\"ok\":false") == std::string::npos;
  std::string runs = "null";
  bool run_ok = true;
  if (rerun) {
    const std::string rl = run_json("all", L.wire, ""), rc = run_json("all", C.wire, "");
    run_ok = rl.find("\"match\":true") != std::string::npos && rc.find("\"match\":true") != std::string::npos;
    runs = "{\"lossless-full\":" + rl + ",\"micro-compact\":" + rc + "}";
  }
  const bool ok = rt_l && rt_c && ex_l && ex_c && same_rec == vs.size() && same_src == vs.size() && same_ops && deltas_ok && errs_ok && run_ok;
  return "{\"versions\":" + std::to_string(vs.size()) + ",\"lossless-full\":" + L.tel + ",\"micro-compact\":" + C.tel +
         ",\"lossless_without_deflate_bytes\":" + std::to_string(Lraw.size()) + ",\"round_trip\":{\"lossless-full\":" + (rt_l ? "true" : "false") + ",\"micro-compact\":" + (rt_c ? "true" : "false") +
         "},\"records_identical\":" + std::to_string(same_rec) + ",\"sources_identical\":" + std::to_string(same_src) + ",\"profiles_expand_alike\":" + (same_ops ? "true" : "false") +
         ",\"deltas\":" + deltas + ",\"delta_bytes\":" + std::to_string(dsum) + ",\"full_bytes\":" + std::to_string(fsum) + ",\"errors\":" + errs + ",\"runs\":" + runs + (why_x.empty() ? "" : ",\"expand_error\":" + jquote(why_x)) + ",\"ok\":" + (ok ? "true" : "false") + "}";
}
}  // namespace mm

// ---------------------------------------------------------------- reasoner ops (mmprog.*)
//   mmprog.compile  {"source":"demo"|"capsules"|"text","profile":"lossless-full"|"micro-compact","deflate","answers","kernels","whatif"}
//                   ("text": one source not yet stored, with "ref" and "text")
//                   -> the JSON envelope (the program as base64, with its telemetry)
//   mmprog.inspect  program [\t base]       -> header, telemetry, capsules (ids, spans' sources), the first ops disassembled
//   mmprog.run      mode \t program [\t base] -> re-execution in classical | qpu | parity | all (records rebuilt when present)
//   mmprog.load     program [\t base]       -> the reasoner's main replaced by the program's records (lossless-full)
//   mmprog.delta    base \t target          -> the delta program (envelope) and its size
//   mmprog.apply    base \t delta           -> the target program (envelope)
//   mmprog.demo     [norun]                 -> the self-check over the demo's versions
// A program is .mmprog bytes, base64, or a JSON envelope.
std::string mmprog_op(const std::string& op, const std::string& arg) {
  using namespace mm;
  auto tabs = [&](size_t n) { return split(arg, n); };
  if (op == "mmprog.compile") {
    const std::string spec = arg.empty() ? "{}" : arg;  // named: a Parser keeps a reference to its input
    Parser ps(spec);
    const J j = ps.all();
    if (!ps.ok || j.t != 'o') return "{\"error\":\"mmprog.compile takes a JSON object\"}";
    std::vector<Version> vs;
    if (j.at("source").s == "text") {  // one source as given (not stored): one capsule, no commit
      Version v; v.ref = j.at("ref").s; v.source = j.at("text").s; v.has_source = true; v.record = analyze_impl(v.source, v.ref);
      vs.push_back(v);
    } else if (j.at("source").s == "capsules") {
      for (auto& c : cap::working_set()) { Version v; Parser pr(c.record); const J r = pr.all(); v.ref = r.at("source").at("ref").s; v.commit = c.commit; v.time = c.time; v.record = c.record; vs.push_back(v); }
    } else vs = demo_versions();
    const Compiled c = compile(vs, options_of(j));
    return envelope(c.wire, c.tel, c.f);
  }
  if (op == "mmprog.inspect") { auto v = tabs(2); return inspect_json(v[0], v.size() > 1 ? v[1] : "", 64); }
  if (op == "mmprog.run") {
    auto v = tabs(3);
    if (v.size() < 2) return "{\"error\":\"want a mode, then a program\"}";
    return run_json(v[0], v[1], v.size() > 2 ? v[2] : "");
  }
  if (op == "mmprog.load") {
    auto v = tabs(2);
    Program p;
    Frame f;
    std::string why;
    if (!load(v[0], v.size() > 1 ? v[1] : "", p, f, why)) return "{\"error\":" + jquote(why) + "}";
    if (p.profile != LOSSLESS) return "{\"error\":\"a micro-compact program carries no record text to load: run it (mmprog.run) instead\"}";
    Expanded x;
    if (!expand(p, x, why)) return "{\"error\":" + jquote(why) + "}";
    Classical classical;
    g_kb = KB(); g_has_fork = false;
    std::vector<cap::Capsule> cs;
    for (auto& c : x.caps) { Parser pr(c.record); J j = pr.all(); if (j.t == 'o') add_record(g_kb, j, c.commit, (long)c.time); cs.push_back(cap::build(c.commit, c.time, c.record)); }
    changed(g_kb);
    cap::last_set() = cs;
    return "{\"loaded\":" + std::to_string(x.caps.size()) + ",\"facts\":" + std::to_string(g_kb.facts.size()) + ",\"profile\":" + jquote(profile_name(p.profile)) + ",\"digest\":\"" + hex16(digest_of(p)) + "\"}";
  }
  if (op == "mmprog.delta" || op == "mmprog.apply") {
    auto v = tabs(2);
    if (v.size() < 2) return "{\"error\":\"want two programs\"}";
    Program base, other;
    Frame f;
    std::string why, bw;
    if (!read_any(v[0], bw, why) || !decode(bw, base, why)) return "{\"error\":" + jquote("base: " + why) + "}";
    if (op == "mmprog.delta") {
      if (!load(v[1], "", other, f, why)) return "{\"error\":" + jquote("target: " + why) + "}";
      return delta_envelope(base, other);
    }
    std::string dw;
    if (!read_any(v[1], dw, why) || !apply(base, dw, other, why)) return "{\"error\":" + jquote(why) + "}";
    const std::string w = encode(other, true);
    Frame tf;
    unframe(w, tf, why);
    Writer e;
    e.body(other.ins);
    return envelope(w, telemetry(other, w, tf, e.pool), tf);
  }
  if (op == "mmprog.demo") return demo_json(arg != "norun");
  return "{\"error\":\"unknown op\"}";
}
}  // namespace
