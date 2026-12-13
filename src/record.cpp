// A record's analysis as a program holds it, and the codec pieces programs are written with (src/synaptic.cpp,
// src/progcore.cpp): SHA-1 (git object ids) and FNV-1a, lexeme-preserving JSON, exact decimals, the sparse multivector,
// varints and base64.
//
// The analysis (analysis_of) reads an analyzer record into where it is (its source ref and workspace), the analyzer and
// schema that wrote it, every statement's provenance and bounds (as the record's own number lexemes, never as floats, so
// "300" stays "300" and "0.3" stays "0.3"), and its exact sparse multivector. A synaptic program's source register and its
// circuit are made from it.
//
// The multivector. Basis: e0 and one vector per entity id the record names (sorted, at most 63 in all; any more are counted
// as truncated). The metric is elliptic: every basis vector squares to +1 (Cl(n,0)), so unlike the conformal model there is
// no null vector e∞ and no point at infinity whose coefficient grows with the square of a position; coefficients are
// bounded (confidences and weights in [0, 1]). Terms:
//   1                     the scalar, for a record that says anything
//   ±c e_i                a statement about entity i with confidence c (minus when it is a denial)
//   ±c e0∧e_i             the same for a rule (modality "rule"): e0 marks the bound
//   ±w e_s∧e_o            a relation subject → object with weight w (the blade's orientation is its direction)
// Coefficients are exact decimals (m·10^e, 64-bit m): sums are exact; an operation that would not fit is counted as inexact
// rather than rounded silently. A blade's sign follows the reordering of its vectors into ascending order.
#include <cstdint>
#include <cmath>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
namespace rec {

// ---------------------------------------------------------------- SHA-1 (git object ids) and FNV-1a
// Lowercase hex of n bytes into out (2n characters): a nibble table, no formatting calls (ids are made on every hot path).
inline void hex_into(const unsigned char* p, size_t n, char* out) {
  static const char kHex[] = "0123456789abcdef";
  for (size_t i = 0; i < n; i++) { out[2 * i] = kHex[p[i] >> 4]; out[2 * i + 1] = kHex[p[i] & 15]; }
}
// The 64-bit value as 16 lowercase hex digits (the same as %016llx).
inline void hex16_into(uint64_t x, char* out) {
  static const char kHex[] = "0123456789abcdef";
  for (int i = 15; i >= 0; i--, x >>= 4) out[i] = kHex[x & 15];
}
std::string sha1_hex(const char* data, size_t size) {
  uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
  auto rol = [](uint32_t x, int n) { return (x << n) | (x >> (32 - n)); };
  // One block: the schedule in a 16-word ring, each round's function and constant fixed per twenty rounds.
  auto block = [&](const unsigned char* p) {
    uint32_t w[16];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | (uint32_t)p[4 * i + 3];
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    auto W = [&](int i) -> uint32_t {
      if (i < 16) return w[i];
      const uint32_t x = rol(w[(i - 3) & 15] ^ w[(i - 8) & 15] ^ w[(i - 14) & 15] ^ w[i & 15], 1);
      w[i & 15] = x;
      return x;
    };
    auto step = [&](uint32_t f, uint32_t k, uint32_t wi) {
      const uint32_t t = rol(a, 5) + f + e + k + wi;
      e = d; d = c; c = rol(b, 30); b = a; a = t;
    };
    for (int i = 0; i < 20; i++) step((b & c) | (~b & d), 0x5A827999u, W(i));
    for (int i = 20; i < 40; i++) step(b ^ c ^ d, 0x6ED9EBA1u, W(i));
    for (int i = 40; i < 60; i++) step((b & c) | (b & d) | (c & d), 0x8F1BBCDCu, W(i));
    for (int i = 60; i < 80; i++) step(b ^ c ^ d, 0xCA62C1D6u, W(i));
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
  };
  size_t off = 0;
  for (; off + 64 <= size; off += 64) block((const unsigned char*)data + off);
  // The tail: the rest, 0x80, zeros to 56 mod 64, the length in bits (big-endian), in one or two blocks on the stack.
  unsigned char tail[128] = {0};
  const size_t rest = size - off;
  if (rest) memcpy(tail, data + off, rest);
  tail[rest] = 0x80;
  const size_t tn = rest + 1 + 8 <= 64 ? 64 : 128;
  const uint64_t bits = (uint64_t)size * 8;
  for (int i = 0; i < 8; i++) tail[tn - 1 - i] = (unsigned char)(bits >> (8 * i));
  for (size_t t = 0; t < tn; t += 64) block(tail + t);
  unsigned char be[20];
  for (int i = 0; i < 5; i++) for (int j = 0; j < 4; j++) be[4 * i + j] = (unsigned char)(h[i] >> (24 - 8 * j));
  std::string out(40, '\0');
  hex_into(be, 20, &out[0]);
  return out;
}
std::string sha1_hex(const std::string& msg) { return sha1_hex(msg.data(), msg.size()); }
// The id git gives a blob with these bytes (the store's record files are such blobs).
std::string git_blob_id(const std::string& data) { return sha1_hex("blob " + std::to_string(data.size()) + std::string(1, '\0') + data); }
uint64_t fnv64(const char* p, size_t n) {
  uint64_t h = 1469598103934665603ULL;
  for (size_t i = 0; i < n; i++) { h ^= (unsigned char)p[i]; h *= 1099511628211ULL; }
  return h;
}

// ---------------------------------------------------------------- lexeme-preserving JSON
// Strings are kept as their raw text between the quotes (escapes as written) and numbers as their lexeme, so writing the
// tree back gives the input exactly when the input has no white space between tokens (analyzer records never do; anything
// else is carried as raw bytes).
struct Lex {
  std::vector<std::string> v;
  std::unordered_map<std::string, uint32_t> at;
  uint32_t id(const std::string& s) {
    auto it = at.find(s);
    if (it != at.end()) return it->second;
    at.emplace(s, (uint32_t)v.size());
    v.push_back(s);
    return (uint32_t)v.size() - 1;
  }
};
struct LNode {
  char t = 'n';      // n null, T true, F false, d number, s string, a array, o object
  uint32_t lex = 0;  // d, s: the lexeme
  size_t b = 0, e = 0;  // the value's bytes in the parsed text
  std::vector<uint32_t> keys;  // o: member names (raw lexemes)
  std::vector<LNode> kids;     // a: items; o: member values
};
struct LParser {
  const std::string& s;
  Lex& lx;
  size_t i = 0;
  int depth = 0;
  LParser(const std::string& str, Lex& l) : s(str), lx(l) {}
  void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++; }
  bool raw_string(std::string& out) {  // at '"'
    const size_t a = ++i;
    while (i < s.size() && s[i] != '"') {
      if ((unsigned char)s[i] < 0x20) return false;
      if (s[i] == '\\') { if (++i >= s.size()) return false; }
      i++;
    }
    if (i >= s.size()) return false;
    out.assign(s, a, i - a);
    i++;
    return true;
  }
  bool digits() { const size_t a = i; while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++; return i > a; }
  bool value(LNode& n) {
    ws();
    if (i >= s.size() || depth > 512) return false;
    n.b = i;
    const char c = s[i];
    if (c == '{' || c == '[') {
      depth++;
      i++;
      n.t = c == '{' ? 'o' : 'a';
      ws();
      if (i < s.size() && s[i] == (c == '{' ? '}' : ']')) i++;
      else
        for (;;) {
          if (c == '{') {
            ws();
            std::string k;
            if (i >= s.size() || s[i] != '"' || !raw_string(k)) return false;
            n.keys.push_back(lx.id(k));
            ws();
            if (i >= s.size() || s[i] != ':') return false;
            i++;
          }
          n.kids.emplace_back();
          if (!value(n.kids.back())) return false;
          ws();
          if (i < s.size() && s[i] == ',') { i++; continue; }
          if (i < s.size() && s[i] == (c == '{' ? '}' : ']')) { i++; break; }
          return false;
        }
      depth--;
    } else if (c == '"') {
      std::string r;
      if (!raw_string(r)) return false;
      n.t = 's'; n.lex = lx.id(r);
    } else if (c == '-' || (c >= '0' && c <= '9')) {
      if (c == '-') i++;
      if (!digits()) return false;
      if (i < s.size() && s[i] == '.') { i++; if (!digits()) return false; }
      if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) { i++; if (i < s.size() && (s[i] == '+' || s[i] == '-')) i++; if (!digits()) return false; }
      n.t = 'd'; n.lex = lx.id(s.substr(n.b, i - n.b));
    } else if (s.compare(i, 4, "true") == 0) { n.t = 'T'; i += 4; }
    else if (s.compare(i, 5, "false") == 0) { n.t = 'F'; i += 5; }
    else if (s.compare(i, 4, "null") == 0) { n.t = 'n'; i += 4; }
    else return false;
    n.e = i;
    return true;
  }
  // One whole value with nothing after it but white space.
  bool all(LNode& n) { if (!value(n)) return false; ws(); return i == s.size(); }
};
void lwrite(const LNode& n, const Lex& lx, std::string& o) {
  switch (n.t) {
    case 'T': o += "true"; return;
    case 'F': o += "false"; return;
    case 'n': o += "null"; return;
    case 'd': o += lx.v[n.lex]; return;
    case 's': o += '"'; o += lx.v[n.lex]; o += '"'; return;
    case 'a':
      o += '[';
      for (size_t k = 0; k < n.kids.size(); k++) { if (k) o += ','; lwrite(n.kids[k], lx, o); }
      o += ']';
      return;
    default:
      o += '{';
      for (size_t k = 0; k < n.kids.size(); k++) { if (k) o += ','; o += '"'; o += lx.v[n.keys[k]]; o += "\":"; lwrite(n.kids[k], lx, o); }
      o += '}';
  }
}
const LNode* member(const LNode* n, const Lex& lx, const char* key) {
  if (!n || n->t != 'o') return nullptr;
  for (size_t k = 0; k < n->keys.size(); k++) if (lx.v[n->keys[k]] == key) return &n->kids[k];
  return nullptr;
}
std::string lexeme(const LNode* n, const Lex& lx) { return n && (n->t == 's' || n->t == 'd') ? lx.v[n->lex] : ""; }
std::string slice(const LNode* n, const std::string& text) { return n ? text.substr(n->b, n->e - n->b) : "null"; }

// ---------------------------------------------------------------- exact decimals
struct Dec { int64_t m = 0; int32_t e = 0; };
Dec norm(Dec d) {
  if (!d.m) return Dec();
  while (d.m % 10 == 0) { d.m /= 10; d.e++; }
  return d;
}
bool operator==(const Dec& a, const Dec& b) { return a.m == b.m && a.e == b.e; }
const __int128 kMax = (__int128)INT64_MAX;
// Reduces a 128-bit mantissa into 64 bits; false when digits had to be dropped.
bool fit(__int128 p, int32_t e, Dec& out) {
  bool exact = true;
  while (p > kMax || p < -kMax) { if (p % 10) exact = false; p /= 10; e++; }
  out = norm(Dec{(int64_t)p, e});
  return exact;
}
// A JSON number lexeme, exactly; false when it has more significant digits than fit (then the nearest that fit).
bool dec_parse(const std::string& s, Dec& out) {
  size_t i = 0;
  bool neg = false, exact = true;
  if (i < s.size() && (s[i] == '-' || s[i] == '+')) neg = s[i++] == '-';
  __int128 m = 0;
  int32_t e = 0;
  bool any = false;
  for (; i < s.size() && isdigit((unsigned char)s[i]); i++) { any = true; if (m < kMax / 10) m = m * 10 + (s[i] - '0'); else { e++; exact = exact && s[i] == '0'; } }
  if (i < s.size() && s[i] == '.')
    for (i++; i < s.size() && isdigit((unsigned char)s[i]); i++) { any = true; if (m < kMax / 10) { m = m * 10 + (s[i] - '0'); e--; } else exact = exact && s[i] == '0'; }
  if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
    i++;
    bool en = false;
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) en = s[i++] == '-';
    if (i >= s.size() || !isdigit((unsigned char)s[i])) { out = Dec(); return false; }  // "1e": no exponent digits
    long x = 0;
    for (; i < s.size() && isdigit((unsigned char)s[i]); i++) x = std::min(x * 10 + (s[i] - '0'), 100000L);
    e += (int32_t)(en ? -x : x);
  }
  if (!any || i != s.size()) { out = Dec(); return false; }
  return fit(neg ? -m : m, e, out) && exact;
}
std::string dec_str(Dec d) {
  d = norm(d);
  if (!d.m) return "0";
  const bool neg = d.m < 0;
  const std::string g = std::to_string(neg ? (uint64_t)0 - (uint64_t)d.m : (uint64_t)d.m);
  std::string o;
  if (d.e >= 0) o = d.e <= 21 ? g + std::string((size_t)d.e, '0') : g + "e" + std::to_string(d.e);
  else if ((size_t)(-d.e) < g.size()) o = g.substr(0, g.size() + d.e) + "." + g.substr(g.size() + d.e);
  else if (-d.e - (int)g.size() <= 20) o = "0." + std::string((size_t)(-d.e) - g.size(), '0') + g;
  else o = g + "e" + std::to_string(d.e);
  return neg ? "-" + o : o;
}
bool dec_add(const Dec& a, const Dec& b, Dec& out) {
  if (!a.m) { out = b; return true; }
  if (!b.m) { out = a; return true; }
  const Dec& hi = a.e >= b.e ? a : b;
  const Dec& lo = a.e >= b.e ? b : a;
  // Align hi to lo's exponent (hi's mantissa times 10^k), in 128 bits.
  const __int128 lim = ((__int128)1 << 120) / 10;
  __int128 x = hi.m;
  int32_t k = hi.e - lo.e;
  for (; k > 0 && x <= lim && x >= -lim; k--) x *= 10;
  if (k > 0) { out = hi; return false; }  // too far apart to align: lo is dropped
  return fit(x + lo.m, lo.e, out);
}
Dec dec_neg(Dec d) { d.m = -d.m; return d; }

// ---------------------------------------------------------------- sparse multivectors (Cl(n,0), elliptic)
struct Term { uint64_t mask = 0; Dec c; };
struct MV {
  std::vector<std::string> basis;  // e0, then entity ids (raw lexemes)
  std::vector<Term> terms;         // by mask, no zero coefficients
  int truncated = 0;               // entities beyond the 63 basis vectors a 64-bit mask holds
  int inexact = 0;                 // operations that could not be done exactly (none for analyzer records)
};
int popcount(uint64_t x) { int n = 0; while (x) { x &= x - 1; n++; } return n; }
// The sign of reordering the product of two basis blades into canonical (ascending) order; with every e_i² = +1 that is
// the whole of the product's sign.
int reorder_sign(uint64_t a, uint64_t b) {
  int s = 0;
  for (a >>= 1; a; a >>= 1) s += popcount(a & b);
  return s & 1 ? -1 : 1;
}
std::vector<Term> collect(const std::map<uint64_t, Dec>& m) {
  std::vector<Term> v;
  for (auto& kv : m) if (kv.second.m) v.push_back({kv.first, kv.second});
  return v;
}

std::string hex64(uint64_t x) {  // as %llx: no leading zeros
  char b[16];
  hex16_into(x, b);
  size_t z = 0;
  while (z < 15 && b[z] == '0') z++;
  return std::string(b + z, 16 - z);
}

// ---------------------------------------------------------------- a record's analysis
struct Bound { std::string about, cmp, value, unit, base, base_unit, stat; };  // value, base: number lexemes
struct Prov {
  std::string id, section, line, offset, length, polarity, modality, scope;  // raw lexemes; scope: the record's JSON text
  std::vector<Bound> bounds;
};

const char* kSections[] = {"removed", "claims", "decisions", "caveats", "relationships"};

// A record's analysis as a program holds it, with no ids of its own: where it is (its source ref and workspace), the
// analyzer and schema that wrote it, every statement's provenance and bounds, and its exact sparse multivector (the basis
// e0 and the entity ids it names; a statement's confidence on its entities, a rule's also on e0 ∧ e_i, a relation's weight
// on e_s ∧ e_o, signed by polarity). A synaptic program's source register and its circuit are made from this.
struct Analysis {
  std::string workspace = "main", source, analyzer, schema;  // workspace, source: raw lexemes
  std::vector<Prov> prov;
  MV mv;
  bool structured = false;  // the record parsed as compact JSON
  bool parsed = false;      // the record parsed (an object): hash, bytes and lines are its source's
  std::string hash;         // its source's hash (raw lexeme)
  int64_t bytes = 0, lines = 0;  // its source's bytes and lines, as numbers (true reads 1, anything else not a number 0)
};
Analysis analysis_of(const std::string& record) {
  Analysis c;
  Lex lx;
  LNode root;
  LParser p(record, lx);
  if (p.all(root) && root.t == 'o') {
    std::string back;
    lwrite(root, lx, back);
    c.structured = back == record;
    const LNode* src = member(&root, lx, "source");
    c.source = lexeme(member(src, lx, "ref"), lx);
    const std::string ws = lexeme(member(src, lx, "workspace"), lx);
    if (!ws.empty()) c.workspace = ws;
    c.analyzer = lexeme(member(src, lx, "analyzer"), lx);
    c.schema = lexeme(member(src, lx, "schema_version"), lx);
    c.parsed = true;
    c.hash = lexeme(member(src, lx, "hash"), lx);
    auto num = [&](const char* k) -> int64_t {
      const LNode* n = member(src, lx, k);
      return !n ? 0 : n->t == 'd' ? (int64_t)strtod(lx.v[n->lex].c_str(), nullptr) : n->t == 'T' ? 1 : 0;
    };
    c.bytes = num("bytes");
    c.lines = num("lines");
    // Basis: e0, then every entity id the record names, sorted.
    std::set<std::string> ids;
    if (const LNode* es = member(&root, lx, "entities"))
      for (auto& e : es->kids) { const std::string id = lexeme(member(&e, lx, "id"), lx); if (!id.empty()) ids.insert(id); }
    for (const char* sec : kSections) {
      const LNode* xs = member(&root, lx, sec);
      if (!xs) continue;
      for (auto& x : xs->kids) {
        if (const LNode* ei = member(&x, lx, "entity_ids")) for (auto& t : ei->kids) if (t.t == 's') ids.insert(lx.v[t.lex]);
        for (const char* k : {"subject_id", "object_id"}) { const std::string id = lexeme(member(&x, lx, k), lx); if (!id.empty()) ids.insert(id); }
      }
    }
    c.mv.basis.push_back("e0");
    std::unordered_map<std::string, int> bit;
    for (auto& id : ids) {
      if (c.mv.basis.size() == 64 - 1) { c.mv.truncated++; continue; }
      bit[id] = (int)c.mv.basis.size();
      c.mv.basis.push_back(id);
    }
    std::map<uint64_t, Dec> acc;
    auto add = [&](uint64_t mask, const Dec& d) { Dec& s = acc[mask]; if (!dec_add(s, d, s)) c.mv.inexact++; };
    bool says = false;
    for (const char* sec : kSections) {
      const LNode* xs = member(&root, lx, sec);
      if (!xs) continue;
      const bool rel = !strcmp(sec, "relationships"), removed = !strcmp(sec, "removed");
      for (auto& x : xs->kids) {
        Prov pv;
        pv.id = lexeme(member(&x, lx, "id"), lx);
        pv.section = sec;
        const LNode* pr = member(&x, lx, "provenance");
        pv.line = lexeme(member(pr, lx, "line"), lx);
        pv.offset = lexeme(member(pr, lx, "offset"), lx);
        pv.length = lexeme(member(pr, lx, "length"), lx);
        pv.polarity = lexeme(member(&x, lx, "polarity"), lx);
        pv.modality = lexeme(member(&x, lx, "modality"), lx);
        const LNode* sc = member(&x, lx, "scope");
        pv.scope = sc ? slice(sc, record) : "";
        if (const LNode* qs = member(&x, lx, "quantities"))
          for (auto& qn : qs->kids) {
            const std::string cmp = lexeme(member(&qn, lx, "comparator"), lx);
            if (cmp.empty()) continue;  // a measurement, not a bound
            pv.bounds.push_back({lexeme(member(&qn, lx, "about"), lx), cmp, lexeme(member(&qn, lx, "value"), lx), lexeme(member(&qn, lx, "unit"), lx),
                                 lexeme(member(&qn, lx, "base_value"), lx), lexeme(member(&qn, lx, "base_unit"), lx), lexeme(member(&qn, lx, "stat"), lx)});
          }
        c.prov.push_back(pv);
        if (removed) continue;  // history, not what the record says now
        says = true;
        const bool negative = pv.polarity == "negative";
        if (rel) {
          Dec w;
          if (!dec_parse(lexeme(member(&x, lx, "weight"), lx), w)) { if (w.m == 0) w = Dec{1, 0}; else c.mv.inexact++; }
          auto s = bit.find(lexeme(member(&x, lx, "subject_id"), lx)), o = bit.find(lexeme(member(&x, lx, "object_id"), lx));
          if (s == bit.end() || o == bit.end() || s->second == o->second) continue;  // truncated, or e∧e = 0
          const uint64_t ms = 1ULL << s->second, mo = 1ULL << o->second;
          add(ms | mo, reorder_sign(ms, mo) * (negative ? -1 : 1) < 0 ? dec_neg(w) : w);
        } else {
          Dec conf;
          if (!dec_parse(lexeme(member(&x, lx, "confidence"), lx), conf)) c.mv.inexact++;
          if (negative) conf = dec_neg(conf);
          const bool rule = pv.modality == "rule";
          if (const LNode* ei = member(&x, lx, "entity_ids"))
            for (auto& t : ei->kids) {
              auto b = bit.find(t.t == 's' ? lx.v[t.lex] : "");
              if (b == bit.end()) continue;
              add(1ULL << b->second, conf);
              if (rule) add(1ULL | 1ULL << b->second, conf);  // e0 ∧ e_i
            }
        }
      }
    }
    if (says) add(0, Dec{1, 0});
    c.mv.terms = collect(acc);
  }
  return c;
}

// ---------------------------------------------------------------- varints
struct Out {
  std::string b;
  void u(uint64_t v) { while (v >= 0x80) { b += (char)(v | 0x80); v >>= 7; } b += (char)v; }
  void z(int64_t v) { u(((uint64_t)v << 1) ^ (uint64_t)(v >> 63)); }
  void bytes(const std::string& s) { u(s.size()); b += s; }
};
struct In {
  const std::string& b;
  size_t i = 0;
  bool ok = true;
  explicit In(const std::string& s, size_t at = 0) : b(s), i(at) {}
  uint64_t u() {
    uint64_t v = 0;
    for (int sh = 0; sh < 64; sh += 7) {
      if (i >= b.size()) { ok = false; return 0; }
      const unsigned char c = (unsigned char)b[i++];
      v |= (uint64_t)(c & 0x7f) << sh;
      if (!(c & 0x80)) return v;
    }
    ok = false;
    return 0;
  }
  int64_t z() { const uint64_t v = u(); return (int64_t)(v >> 1) ^ -(int64_t)(v & 1); }
  std::string bytes() { const uint64_t n = u(); if (!ok || n > b.size() - i) { ok = false; return ""; } std::string s = b.substr(i, n); i += n; return s; }
  uint8_t byte() { if (i >= b.size()) { ok = false; return 0; } return (uint8_t)b[i++]; }
};

// ---------------------------------------------------------------- base64 (programs inside JSON envelopes)
const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string b64(const std::string& in) {
  std::string o;
  size_t i = 0;
  for (; i + 2 < in.size(); i += 3) {
    const uint32_t v = (unsigned char)in[i] << 16 | (unsigned char)in[i + 1] << 8 | (unsigned char)in[i + 2];
    for (int k = 18; k >= 0; k -= 6) o += kB64[v >> k & 63];
  }
  if (i < in.size()) {
    const uint32_t v = (unsigned char)in[i] << 16 | (i + 1 < in.size() ? (unsigned char)in[i + 1] << 8 : 0);
    o += kB64[v >> 18 & 63]; o += kB64[v >> 12 & 63];
    o += i + 1 < in.size() ? kB64[v >> 6 & 63] : '=';
    o += '=';
  }
  return o;
}
bool unb64(const std::string& in, std::string& out) {
  out.clear();
  uint32_t v = 0;
  int n = 0;
  for (char ch : in) {
    if (ch == '=') break;
    const char* p = strchr(kB64, ch);
    if (!p || !ch) return false;
    v = v << 6 | (uint32_t)(p - kB64);
    if (++n == 4) { out += (char)(v >> 16); out += (char)(v >> 8 & 255); out += (char)(v & 255); v = 0; n = 0; }
  }
  if (n == 2) out += (char)(v >> 4);
  else if (n == 3) { out += (char)(v >> 10); out += (char)(v >> 2 & 255); }
  else if (n == 1) return false;
  return true;
}

}  // namespace rec
}  // namespace
