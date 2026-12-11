// ECGA capsules: one stored version of one source (its analysis record, exactly as the store holds it) packaged with where it
// comes from and an exact geometric-algebra summary of what it says, in two encodings that both round-trip byte for byte.
//
//   header      capsule_id, base_commit_sha (the commit that made the version), time, workspace, source_id (the source ref),
//               record_id (the git blob id of the record: sha1("blob <n>\0" + bytes), so a rehydrated record is checked
//               against the id git itself gives it), analyzer and schema versions
//   provenance  per statement and relation: id, section, line / byte offset / byte length, polarity, modality, scope, and
//               its rule bounds (comparator, value, unit, base value, base unit) as the record's own number lexemes, never
//               as floats, so "300" stays "300" and "0.3" stays "0.3"
//   multivector a sparse multivector over an elliptic basis (below): terms (blade mask, exact decimal coefficient)
//   record      the record's bytes, verbatim
//
// Encodings: capsule JSON (one line; the record embedded verbatim, so its bytes are a slice of the capsule text) and the
// wire format "MCAP" (binary: varints, one string table of the record's raw string and number lexemes, a tagged tree, an
// FNV-1a checksum), about 60% of the record's size (the demo's 16 versions: 32,234 bytes for 53,793). Rehydration reads either back to the exact record bytes; encode
// (decode (x)) == x is checked for both, which also covers the provenance index and the multivector.
//
// The multivector. Basis: e0 and one vector per entity id the record names (sorted, at most 63 in all; any more are counted
// as truncated). The metric is elliptic: every basis vector squares to +1 (Cl(n,0)), so unlike the conformal model there is
// no null vector e∞ and no point at infinity whose coefficient grows with the square of a position; norms are sums of
// squares of bounded coefficients (confidences and weights in [0, 1]). Terms:
//   1                     the scalar, for a record that says anything
//   ±c e_i                a statement about entity i with confidence c (minus when it is a denial)
//   ±c e0∧e_i             the same for a rule (modality "rule"): e0 marks the bound
//   ±w e_s∧e_o            a relation subject → object with weight w (the blade's orientation is its direction)
// Coefficients are exact decimals (m·10^e, 64-bit m): sums and geometric products are exact; an operation that would not
// fit is counted as inexact rather than rounded silently. Blade products use the mask XOR with the reordering sign.
#include <cstdint>
#include <cmath>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
namespace cap {

// ---------------------------------------------------------------- SHA-1 (git object ids) and FNV-1a
std::string sha1_hex(const std::string& msg) {
  uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
  const uint64_t bits = (uint64_t)msg.size() * 8;
  std::string tail = msg.substr(msg.size() - msg.size() % 64);
  tail += (char)0x80;
  while (tail.size() % 64 != 56) tail += (char)0;
  for (int i = 7; i >= 0; i--) tail += (char)((bits >> (i * 8)) & 0xff);
  auto rol = [](uint32_t x, int n) { return (x << n) | (x >> (32 - n)); };
  auto block = [&](const unsigned char* p) {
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
  };
  for (size_t off = 0; off + 64 <= msg.size(); off += 64) block((const unsigned char*)msg.data() + off);
  for (size_t off = 0; off < tail.size(); off += 64) block((const unsigned char*)tail.data() + off);
  char out[41];
  for (int i = 0; i < 5; i++) snprintf(out + 8 * i, 9, "%08x", h[i]);
  return std::string(out, 40);
}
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
bool dec_mul(const Dec& a, const Dec& b, Dec& out) { return fit((__int128)a.m * b.m, a.e + b.e, out); }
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
// Geometric product (outer: only blades with no common vector, the wedge).
std::vector<Term> product(const std::vector<Term>& A, const std::vector<Term>& B, int& inexact, bool outer = false) {
  std::map<uint64_t, Dec> acc;
  for (auto& a : A)
    for (auto& b : B) {
      if (outer && (a.mask & b.mask)) continue;
      Dec c;
      if (!dec_mul(a.c, b.c, c)) inexact++;
      if (reorder_sign(a.mask, b.mask) < 0) c = dec_neg(c);
      Dec& s = acc[a.mask ^ b.mask];
      if (!dec_add(s, c, s)) inexact++;
    }
  return collect(acc);
}
std::vector<Term> reverse(std::vector<Term> A) {
  for (auto& t : A) { const int k = popcount(t.mask); if ((k * (k - 1) / 2) & 1) t.c = dec_neg(t.c); }
  return A;
}
// <A ~A>_0: the squared norm, a sum of squares in this metric (never negative, never infinite).
Dec norm2(const std::vector<Term>& A, int& inexact) {
  Dec s;
  for (auto& t : A) { Dec sq; if (!dec_mul(t.c, t.c, sq)) inexact++; if (!dec_add(s, sq, s)) inexact++; }
  return s;
}
std::string blade_name(uint64_t mask) {
  if (!mask) return "1";
  std::string o;
  for (int i = 0; i < 64; i++) if (mask >> i & 1) o += (o.empty() ? "e" : "^e") + std::to_string(i);
  return o;
}
std::string mv_text(const std::vector<Term>& terms) {
  std::string o;
  for (auto& t : terms) {
    std::string c = dec_str(t.c);
    const bool neg = c[0] == '-';
    if (neg) c = c.substr(1);
    o += o.empty() ? (neg ? "-" : "") : (neg ? " - " : " + ");
    o += t.mask ? (c == "1" ? "" : c + "*") + blade_name(t.mask) : c;
  }
  return o.empty() ? "0" : o;
}
std::string hex64(uint64_t x) { char b[20]; snprintf(b, sizeof b, "%llx", (unsigned long long)x); return b; }

// ---------------------------------------------------------------- capsules
struct Bound { std::string about, cmp, value, unit, base, base_unit, stat; };  // value, base: number lexemes
struct Prov {
  std::string id, section, line, offset, length, polarity, modality, scope;  // raw lexemes; scope: the record's JSON text
  std::vector<Bound> bounds;
};
struct Capsule {
  std::string id, commit, workspace, source, record_id, analyzer, schema;  // workspace, source: raw lexemes
  long long time = 0;
  std::vector<Prov> prov;
  MV mv;
  std::string record;  // the exact bytes
  bool structured = false;  // the record parsed as compact JSON (else it travels as raw bytes)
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
// Derives everything from the record's bytes (commit and time are where the store holds the version).
Capsule build(const std::string& commit, long long time, const std::string& record) {
  Analysis a = analysis_of(record);
  Capsule c;
  c.commit = commit; c.time = time; c.record = record;
  c.record_id = git_blob_id(record);
  c.workspace = std::move(a.workspace); c.source = std::move(a.source); c.analyzer = std::move(a.analyzer); c.schema = std::move(a.schema);
  c.prov = std::move(a.prov); c.mv = std::move(a.mv); c.structured = a.structured;
  c.id = sha1_hex("capsule\n" + c.commit + "\n" + std::to_string(c.time) + "\n" + c.workspace + "\n" + c.source + "\n" + c.record_id).substr(0, 16);
  return c;
}

// ---- capsule JSON
std::string raw_q(const std::string& raw) { return "\"" + raw + "\""; }  // a raw lexeme from a record is already escaped
std::string num_or_null(const std::string& lexeme) { return lexeme.empty() ? "null" : lexeme; }
std::string terms_json(const std::vector<Term>& terms) {
  std::string o = "[";
  for (size_t i = 0; i < terms.size(); i++) o += std::string(i ? "," : "") + "[\"" + hex64(terms[i].mask) + "\",\"" + dec_str(terms[i].c) + "\"]";
  return o + "]";
}
std::string mv_json(const MV& mv) {
  std::string b = "[";
  for (size_t i = 0; i < mv.basis.size(); i++) b += std::string(i ? "," : "") + raw_q(mv.basis[i]);
  int inexact = 0;
  const Dec n2 = norm2(mv.terms, inexact);
  return "{\"signature\":\"elliptic\",\"metric\":\"+1\",\"basis\":" + b + "],\"truncated\":" + std::to_string(mv.truncated) + ",\"inexact\":" + std::to_string(mv.inexact + inexact) +
         ",\"terms\":" + terms_json(mv.terms) + ",\"norm2\":\"" + dec_str(n2) + "\",\"text\":" + jquote(mv_text(mv.terms)) + "}";
}
std::string prov_entry_json(const Prov& p) {
  std::string o = "{\"id\":" + raw_q(p.id) + ",\"section\":\"" + p.section + "\",\"line\":" + num_or_null(p.line) + ",\"offset\":" + num_or_null(p.offset) +
                  ",\"length\":" + num_or_null(p.length) + ",\"polarity\":" + (p.polarity.empty() ? "null" : raw_q(p.polarity)) +
                  ",\"modality\":" + (p.modality.empty() ? "null" : raw_q(p.modality)) + ",\"scope\":" + (p.scope.empty() ? "null" : p.scope) + ",\"bounds\":[";
  for (size_t i = 0; i < p.bounds.size(); i++) {
    const Bound& b = p.bounds[i];
    o += std::string(i ? "," : "") + "{\"about\":" + raw_q(b.about) + ",\"comparator\":" + raw_q(b.cmp) + ",\"value\":" + num_or_null(b.value) + ",\"unit\":" + raw_q(b.unit) +
         ",\"base_value\":" + num_or_null(b.base) + ",\"base_unit\":" + raw_q(b.base_unit) + (b.stat.empty() ? "" : ",\"stat\":" + raw_q(b.stat)) + "}";
  }
  return o + "]}";
}
std::string to_json(const Capsule& c) {
  std::string o = "{\"capsule\":\"meaning-capsule\",\"version\":1,\"capsule_id\":\"" + c.id + "\",\"base_commit_sha\":" + jquote(c.commit) +
                  ",\"time\":" + std::to_string(c.time) + ",\"workspace\":" + raw_q(c.workspace) + ",\"source_id\":" + raw_q(c.source) +
                  ",\"record_id\":\"" + c.record_id + "\",\"analyzer\":" + raw_q(c.analyzer) + ",\"schema\":" + raw_q(c.schema) +
                  ",\"record_bytes\":" + std::to_string(c.record.size()) + ",\"provenance\":[";
  for (size_t i = 0; i < c.prov.size(); i++) o += (i ? "," : "") + prov_entry_json(c.prov[i]);
  o += "],\"multivector\":" + mv_json(c.mv);
  // Last: the record itself, verbatim when it is JSON (a slice of this text), else as a string.
  Lex lx;
  LNode root;
  LParser p(c.record, lx);
  const bool json = p.all(root) && c.record.find('\n') == std::string::npos && c.record.find('\r') == std::string::npos;
  return o + (json ? ",\"record\":" + c.record : ",\"record_text\":" + jquote(c.record)) + "}";
}
// Reads a capsule JSON back: the header it states, and the record's exact bytes. Derived parts are not trusted: see verify.
bool from_json(const std::string& text, Capsule& c, std::string& why) {
  Lex lx;
  LNode root;
  LParser p(text, lx);
  if (!p.all(root) || root.t != 'o') { why = "not JSON"; return false; }
  if (lexeme(member(&root, lx, "capsule"), lx) != "meaning-capsule") { why = "not a capsule"; return false; }
  if (lexeme(member(&root, lx, "version"), lx) != "1") { why = "unknown capsule version"; return false; }
  c = Capsule();
  c.id = lexeme(member(&root, lx, "capsule_id"), lx);
  // (a JSON string: unescaped with the engine's reader)
  const std::string commit_text = slice(member(&root, lx, "base_commit_sha"), text);
  Parser pc(commit_text);
  c.commit = pc.all().s;
  c.time = atoll(lexeme(member(&root, lx, "time"), lx).c_str());
  c.workspace = lexeme(member(&root, lx, "workspace"), lx);
  c.source = lexeme(member(&root, lx, "source_id"), lx);
  c.record_id = lexeme(member(&root, lx, "record_id"), lx);
  c.analyzer = lexeme(member(&root, lx, "analyzer"), lx);
  c.schema = lexeme(member(&root, lx, "schema"), lx);
  if (const LNode* r = member(&root, lx, "record")) c.record = slice(r, text);
  else if (const LNode* rt = member(&root, lx, "record_text")) { const std::string s = slice(rt, text); Parser pr(s); c.record = pr.all().s; }
  else { why = "no record"; return false; }
  return true;
}

// ---- the wire format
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
enum : uint8_t { kNull = 0, kTrue = 1, kFalse = 2, kNum = 3, kStr = 4, kArr = 5, kObj = 6 };
void wtree(const LNode& n, Out& o) {
  switch (n.t) {
    case 'n': o.b += (char)kNull; return;
    case 'T': o.b += (char)kTrue; return;
    case 'F': o.b += (char)kFalse; return;
    case 'd': o.b += (char)kNum; o.u(n.lex); return;
    case 's': o.b += (char)kStr; o.u(n.lex); return;
    case 'a': o.b += (char)kArr; o.u(n.kids.size()); for (auto& k : n.kids) wtree(k, o); return;
    default: o.b += (char)kObj; o.u(n.kids.size()); for (size_t k = 0; k < n.kids.size(); k++) { o.u(n.keys[k]); wtree(n.kids[k], o); }
  }
}
bool rtree(In& in, const std::vector<std::string>& st, std::string& o, int depth = 0) {
  if (depth > 512) return false;
  const uint8_t t = in.byte();
  auto idx = [&](std::string& dst, bool quoted) {
    const uint64_t k = in.u();
    if (!in.ok || k >= st.size()) return false;
    if (quoted) { dst += '"'; dst += st[k]; dst += '"'; } else dst += st[k];
    return true;
  };
  switch (t) {
    case kNull: o += "null"; return in.ok;
    case kTrue: o += "true"; return in.ok;
    case kFalse: o += "false"; return in.ok;
    case kNum: return idx(o, false);
    case kStr: return idx(o, true);
    case kArr: {
      const uint64_t n = in.u();
      if (!in.ok || n > in.b.size()) return false;
      o += '[';
      for (uint64_t k = 0; k < n; k++) { if (k) o += ','; if (!rtree(in, st, o, depth + 1)) return false; }
      o += ']';
      return true;
    }
    case kObj: {
      const uint64_t n = in.u();
      if (!in.ok || n > in.b.size()) return false;
      o += '{';
      for (uint64_t k = 0; k < n; k++) { if (k) o += ','; if (!idx(o, true)) return false; o += ':'; if (!rtree(in, st, o, depth + 1)) return false; }
      o += '}';
      return true;
    }
  }
  return false;
}
const char kMagic[] = "MCAP";
std::string to_wire(const Capsule& c) {
  Lex lx;
  LNode root;
  bool tree = false;
  {
    LParser p(c.record, lx);
    if (p.all(root)) { std::string back; lwrite(root, lx, back); tree = back == c.record; }
    if (!tree) { lx = Lex(); }
  }
  // The string table: the record's lexemes first (the tree refers to them), then the header's, provenance's and basis's.
  auto S = [&](const std::string& s) { return lx.id(s); };
  std::vector<uint64_t> head = {S(c.id), S(c.commit), S(c.workspace), S(c.source), S(c.record_id), S(c.analyzer), S(c.schema)};
  Out body;
  for (auto h : head) body.u(h);
  body.z(c.time);
  body.u(c.prov.size());
  for (auto& p : c.prov) {
    for (const std::string* f : {&p.id, &p.section, &p.line, &p.offset, &p.length, &p.polarity, &p.modality, &p.scope}) body.u(S(*f));
    body.u(p.bounds.size());
    for (auto& b : p.bounds) for (const std::string* f : {&b.about, &b.cmp, &b.value, &b.unit, &b.base, &b.base_unit, &b.stat}) body.u(S(*f));
  }
  body.u(c.mv.basis.size());
  for (auto& b : c.mv.basis) body.u(S(b));
  body.u((uint64_t)c.mv.truncated);
  body.u((uint64_t)c.mv.inexact);
  body.u(c.mv.terms.size());
  for (auto& t : c.mv.terms) { body.u(t.mask); body.z(t.c.m); body.z(t.c.e); }
  if (tree) wtree(root, body);
  else body.bytes(c.record);
  Out o;
  o.b.append(kMagic, 4);
  o.b += (char)1;               // version
  o.b += (char)(tree ? 0 : 1);  // flags: 1 = the record travels as raw bytes
  o.u(lx.v.size());
  for (auto& s : lx.v) o.bytes(s);
  o.b += body.b;
  const uint64_t h = fnv64(o.b.data(), o.b.size());
  for (int k = 0; k < 8; k++) o.b += (char)(h >> (8 * k) & 0xff);
  return o.b;
}
bool from_wire(const std::string& w, Capsule& c, std::string& why, size_t* used = nullptr) {
  // A wire capsule is self-delimiting only through its checksum's position, so callers that pack several give lengths.
  if (w.size() < 4 + 2 + 8 || w.compare(0, 4, kMagic) != 0) { why = "not a wire capsule"; return false; }
  if (w[4] != 1) { why = "unknown wire version"; return false; }
  const uint64_t want = fnv64(w.data(), w.size() - 8);
  uint64_t got = 0;
  for (int k = 0; k < 8; k++) got |= (uint64_t)(unsigned char)w[w.size() - 8 + k] << (8 * k);
  if (want != got) { why = "checksum mismatch"; return false; }
  const bool raw = w[5] & 1;
  In in(w, 6);
  const uint64_t ns = in.u();
  if (!in.ok || ns > w.size()) { why = "bad string table"; return false; }
  std::vector<std::string> st;
  st.reserve(ns);
  for (uint64_t k = 0; k < ns && in.ok; k++) st.push_back(in.bytes());
  auto S = [&]() -> std::string { const uint64_t k = in.u(); if (!in.ok || k >= st.size()) { in.ok = false; return ""; } return st[k]; };
  c = Capsule();
  c.id = S(); c.commit = S(); c.workspace = S(); c.source = S(); c.record_id = S(); c.analyzer = S(); c.schema = S();
  c.time = in.z();
  const uint64_t np = in.u();
  for (uint64_t k = 0; k < np && in.ok; k++) {
    Prov p;
    for (std::string* f : {&p.id, &p.section, &p.line, &p.offset, &p.length, &p.polarity, &p.modality, &p.scope}) *f = S();
    const uint64_t nb = in.u();
    for (uint64_t j = 0; j < nb && in.ok; j++) { Bound b; for (std::string* f : {&b.about, &b.cmp, &b.value, &b.unit, &b.base, &b.base_unit, &b.stat}) *f = S(); p.bounds.push_back(b); }
    c.prov.push_back(p);
  }
  const uint64_t nbasis = in.u();
  for (uint64_t k = 0; k < nbasis && in.ok; k++) c.mv.basis.push_back(S());
  c.mv.truncated = (int)in.u();
  c.mv.inexact = (int)in.u();
  const uint64_t nt = in.u();
  for (uint64_t k = 0; k < nt && in.ok; k++) { Term t; t.mask = in.u(); t.c.m = in.z(); t.c.e = (int32_t)in.z(); c.mv.terms.push_back(t); }
  if (!in.ok) { why = "truncated capsule"; return false; }
  if (raw) c.record = in.bytes();
  else if (!rtree(in, st, c.record)) { why = "bad record tree"; return false; }
  c.structured = !raw;
  if (!in.ok || in.i != w.size() - 8) { why = "trailing bytes"; return false; }
  if (used) *used = w.size();
  return true;
}

// The record a capsule carries, checked: the bytes hash to the capsule's record id (git's blob id), and the capsule is
// exactly what those bytes, commit and time encode to (so its provenance index and multivector are the record's).
bool verify_json(const std::string& text, Capsule& c, std::string& why) {
  if (!from_json(text, c, why)) return false;
  if (git_blob_id(c.record) != c.record_id) { why = "record does not match its record_id"; return false; }
  Capsule full = build(c.commit, c.time, c.record);
  if (to_json(full) != text) { why = "capsule differs from its record's encoding"; return false; }
  c = std::move(full);  // the provenance index and the multivector too, not only the header JSON states
  return true;
}
bool verify_wire(const std::string& w, Capsule& c, std::string& why) {
  if (!from_wire(w, c, why)) return false;
  if (git_blob_id(c.record) != c.record_id) { why = "record does not match its record_id"; return false; }
  if (to_wire(build(c.commit, c.time, c.record)) != w) { why = "capsule differs from its record's encoding"; return false; }
  return true;
}

// Several wire capsules in one buffer: "MCAL", a count, then each capsule's length and bytes.
[[maybe_unused]] std::string pack(const std::vector<std::string>& wires) {  // used by the store (not in every build)
  Out o;
  o.b = "MCAL";
  o.u(wires.size());
  for (auto& w : wires) o.bytes(w);
  return o.b;
}
bool unpack(const std::string& b, std::vector<std::string>& wires) {
  if (b.compare(0, 4, "MCAL") != 0) return false;
  In in(b, 4);
  const uint64_t n = in.u();
  for (uint64_t k = 0; k < n && in.ok; k++) wires.push_back(in.bytes());
  return in.ok && in.i == b.size();
}

// ---- base64 (wire capsules inside JSON results)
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

// ---------------------------------------------------------------- reasoning equivalence
// What the reasoner answers from a knowledge base: every reasoning mode, in every workspace, plus each statement's proof
// chain (explain) and qualification and each entity's impact report. Two knowledge bases reason identically when these
// texts are equal. kb is probed in place of g_kb and put back.
std::vector<std::pair<std::string, std::string>> probe(KB& kb) {
  std::vector<std::pair<std::string, std::string>> out;
  std::swap(g_kb, kb);
  const std::string active = g_kb.active_ws;
  auto run = [&](const std::string& op, const std::string& arg = "") { out.push_back({op + " " + arg, reason_impl(op, arg)}); };
  std::vector<std::string> wss;
  {
    const std::string w = reason_impl("workspace", "");
    Parser p(w);
    J j = p.all();
    for (auto& x : j.at("workspaces").a) wss.push_back(x.at("name").s);
  }
  run("commits");
  run("contexts");
  for (auto& ws : wss) {
    reason_impl("workspace", ws);
    run("stats");
    run("supersessions"); run("conflicts"); run("conflicts.history"); run("rule_violations"); run("audit"); run("caveats");
    run("budgets"); run("tradeoffs"); run("caches"); run("loops");
    run("select", "{\"qualified\":true}");
    run("ask", "What changed?"); run("ask", "What conflicts?"); run("ask", "What breaks a rule?");
    const std::string st = reason_impl("stats", "");
    Parser ps(st);
    J sj = ps.all();
    size_t k = 0;
    for (auto& e : sj.at("entities").a) {
      if (k++ == 40) break;
      run("impact.report", e.s + "\t5");
      run("graph", e.s + "\t2");
    }
  }
  for (auto& kv : g_kb.vers) run("history", kv.first);  // each source's versions: what each one changed
  reason_impl("workspace", "*");
  const std::string all = reason_impl("query", "\t\t\t\t\t\t");
  Parser pq(all);
  J qj = pq.all();
  size_t k = 0;
  for (auto& f : qj.at("facts").a) {
    if (k++ == 400) break;
    run("explain", f.at("id").s);
    run("qualify", f.at("id").s);
  }
  reason_impl("workspace", active);
  std::swap(g_kb, kb);
  return out;
}
struct ProbeDiff { size_t compared = 0; std::vector<std::string> mismatches; };
ProbeDiff compare(KB& a, KB& b) {
  ProbeDiff d;
  const auto pa = probe(a), pb = probe(b);
  d.compared = pa.size();
  if (pa.size() != pb.size()) d.mismatches.push_back("different probe counts: " + std::to_string(pa.size()) + " vs " + std::to_string(pb.size()));
  for (size_t i = 0; i < pa.size() && i < pb.size(); i++)
    if (pa[i] != pb[i] && d.mismatches.size() < 5) d.mismatches.push_back(pa[i].first);
  return d;
}

// One version to package: where it is (commit, time) and the record's bytes.
struct Version { std::string commit; long long time = 0; std::string record; };
struct Check {
  size_t versions = 0, record_bytes = 0, json_bytes = 0, wire_bytes = 0, statements = 0, bounds = 0, terms = 0;
  size_t json_ok = 0, wire_ok = 0, ids_ok = 0;
  std::vector<std::string> problems;
  ProbeDiff reasoning;
  std::vector<Capsule> rehydrated;  // from the wire, in order
};
// Encodes every version both ways, decodes and verifies them, then rehydrates a knowledge base from the wire capsules and
// compares its reasoning with one built from the original records.
Check check_versions(const std::vector<Version>& vs) {
  Check ck;
  KB orig, back;
  // Encoding and verifying are independent per version: one actor kernel over the versions. Folding them into the two
  // knowledge bases stays in history order.
  struct Coded { Capsule c, a, b; std::string js, w, why_json, why_wire; bool json_ok = false, wire_ok = false; };
  std::vector<Coded> coded = actor::parallel_map<Coded>(vs.size(), 1, [&](size_t i) {
    const Version& v = vs[i];
    Coded x;
    x.c = build(v.commit, v.time, v.record);
    x.js = to_json(x.c); x.w = to_wire(x.c);
    x.json_ok = verify_json(x.js, x.a, x.why_json) && x.a.record == v.record && x.a.commit == v.commit && x.a.time == v.time;
    x.wire_ok = verify_wire(x.w, x.b, x.why_wire) && x.b.record == v.record && x.b.commit == v.commit && x.b.time == v.time;
    return x;
  });
  for (size_t i = 0; i < vs.size(); i++) {
    const Version& v = vs[i];
    const Capsule& c = coded[i].c;
    Capsule& b = coded[i].b;
    const std::string &js = coded[i].js, &w = coded[i].w;
    ck.versions++;
    ck.record_bytes += v.record.size(); ck.json_bytes += js.size(); ck.wire_bytes += w.size();
    ck.terms += c.mv.terms.size();
    for (auto& p : c.prov) { ck.statements++; ck.bounds += p.bounds.size(); }
    if (coded[i].json_ok) ck.json_ok++;
    else if (ck.problems.size() < 5) ck.problems.push_back("json " + c.source + "@" + v.commit + ": " + (coded[i].why_json.empty() ? "differs" : coded[i].why_json));
    if (coded[i].wire_ok) ck.wire_ok++;
    else if (ck.problems.size() < 5) ck.problems.push_back("wire " + c.source + "@" + v.commit + ": " + (coded[i].why_wire.empty() ? "differs" : coded[i].why_wire));
    if (b.record_id == git_blob_id(v.record)) ck.ids_ok++;
    Parser po(v.record), pb(b.record);
    J jo = po.all(), jb = pb.all();
    if (jo.t == 'o') add_record(orig, jo, v.commit, (long)v.time);
    if (jb.t == 'o') add_record(back, jb, b.commit, (long)b.time);
    ck.rehydrated.push_back(std::move(b));
  }
  ck.reasoning = compare(orig, back);
  return ck;
}
std::string check_json(const Check& ck) {
  std::string mm = "[";
  for (size_t i = 0; i < ck.reasoning.mismatches.size(); i++) mm += (i ? "," : "") + jquote(ck.reasoning.mismatches[i]);
  std::string pr = "[";
  for (size_t i = 0; i < ck.problems.size(); i++) pr += (i ? "," : "") + jquote(ck.problems[i]);
  const bool lossless = ck.json_ok == ck.versions && ck.wire_ok == ck.versions && ck.ids_ok == ck.versions;
  char ratio[32];
  snprintf(ratio, sizeof ratio, "%.3f", ck.record_bytes ? (double)ck.wire_bytes / ck.record_bytes : 0.0);
  return "{\"versions\":" + std::to_string(ck.versions) + ",\"statements\":" + std::to_string(ck.statements) + ",\"bounds\":" + std::to_string(ck.bounds) +
         ",\"terms\":" + std::to_string(ck.terms) + ",\"record_bytes\":" + std::to_string(ck.record_bytes) + ",\"json_bytes\":" + std::to_string(ck.json_bytes) +
         ",\"wire_bytes\":" + std::to_string(ck.wire_bytes) + ",\"wire_ratio\":" + ratio + ",\"json_roundtrip\":" + std::to_string(ck.json_ok) +
         ",\"wire_roundtrip\":" + std::to_string(ck.wire_ok) + ",\"record_ids\":" + std::to_string(ck.ids_ok) + ",\"lossless\":" + (lossless ? "true" : "false") +
         ",\"probes\":" + std::to_string(ck.reasoning.compared) + ",\"reasoning_identical\":" + (ck.reasoning.mismatches.empty() ? "true" : "false") +
         ",\"mismatches\":" + mm + "],\"problems\":" + pr + "]}";
}

// The demo's versions as the store would hold them: each ingest step's analysis, at its commit and time.
std::vector<Version> demo_versions() {
  std::vector<Version> vs;
  for (auto& s : demo_ingest()) vs.push_back({s[2], atoll(s[3].c_str()), analyze_impl(s[4], s[1])});
  return vs;
}

// Capsule sets for the QPU's batched capsule circuits (src/qpu.cpp): the last set the store packaged, else the demo's.
std::vector<Capsule>& last_set() {
  static actor::Lazy<std::vector<Capsule>> v;
  return v([] { return std::vector<Capsule>(); });
}
std::vector<Capsule> working_set() {
  if (!last_set().empty()) return last_set();
  std::vector<Capsule> v;
  for (auto& x : demo_versions()) v.push_back(build(x.commit, x.time, x.record));
  return v;
}

// Reads capsules from text: JSON Lines (a header line is skipped) or base64 lines of wire capsules or packed lists.
bool read_set(const std::string& text, std::vector<Capsule>& out, std::string& why) {
  size_t a = 0;
  while (a < text.size()) {
    size_t b = text.find('\n', a);
    if (b == std::string::npos) b = text.size();
    std::string line = text.substr(a, b - a);
    a = b + 1;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (line.empty()) continue;
    if (line[0] == '{') {
      if (line.find("\"meaning-capsules\"") != std::string::npos && line.find("\"capsule\":\"meaning-capsule\"") == std::string::npos) continue;  // header
      Capsule c;
      if (!verify_json(line, c, why)) return false;
      out.push_back(std::move(c));
      continue;
    }
    std::string bin;
    if (!unb64(line, bin)) { why = "neither JSON nor base64"; return false; }
    std::vector<std::string> ws;
    if (!unpack(bin, ws)) ws = {bin};
    for (auto& w : ws) {
      Capsule c;
      if (!verify_wire(w, c, why)) return false;
      out.push_back(std::move(c));
    }
  }
  return true;
}

// Semantic diff of two capsules: blades whose coefficient changed, and statements added or removed (by id).
std::string diff_json(const Capsule& a, const Capsule& b) {
  // Blades are compared by the entities they name (the two bases may differ).
  auto named = [](const Capsule& c) {
    std::map<std::string, Dec> m;
    for (auto& t : c.mv.terms) {
      std::string n;
      for (int i = 0; i < 64; i++) if (t.mask >> i & 1) n += (n.empty() ? "" : "^") + (i ? c.mv.basis[i] : std::string("e0"));
      m[n.empty() ? "1" : n] = t.c;
    }
    return m;
  };
  const auto ma = named(a), mb = named(b);
  std::set<std::string> keys;
  for (auto& kv : ma) keys.insert(kv.first);
  for (auto& kv : mb) keys.insert(kv.first);
  std::string blades = "[";
  int n = 0;
  for (auto& k : keys) {
    auto ia = ma.find(k), ib = mb.find(k);
    const Dec da = ia == ma.end() ? Dec() : ia->second, db = ib == mb.end() ? Dec() : ib->second;
    if (da == db) continue;
    Dec delta;
    dec_add(db, dec_neg(da), delta);
    blades += std::string(n++ ? "," : "") + "{\"blade\":" + jquote(k) + ",\"from\":\"" + dec_str(da) + "\",\"to\":\"" + dec_str(db) + "\",\"delta\":\"" + dec_str(delta) + "\"}";
  }
  std::set<std::string> ia, ib;
  for (auto& p : a.prov) ia.insert(p.section + "/" + p.id);
  for (auto& p : b.prov) ib.insert(p.section + "/" + p.id);
  std::string added = "[", removed = "[";
  for (auto& x : ib) if (!ia.count(x)) added += std::string(added.size() > 1 ? "," : "") + jquote(x);
  for (auto& x : ia) if (!ib.count(x)) removed += std::string(removed.size() > 1 ? "," : "") + jquote(x);
  return "{\"from\":\"" + a.id + "\",\"to\":\"" + b.id + "\",\"blades\":" + blades + "],\"statements_added\":" + added + "],\"statements_removed\":" + removed + "]}";
}

}  // namespace cap

// ---------------------------------------------------------------- reasoner ops (capsule.*)
//   capsule.encode   commit \t time \t record-json      -> the capsule JSON
//   capsule.wire     commit \t time \t record-json      -> {bytes, record_bytes, base64}
//   capsule.decode   capsule JSON, or base64 wire        -> {capsule_id, ..., verified, record}  (the record verbatim)
//   capsule.mv       record-json                          -> the multivector, and its geometric square A·~A
//   capsule.diff     capsule \t capsule (JSON)            -> blades and statements that changed
//   capsule.demo     ""                                   -> round trip and reasoning check over the demo's versions
//   capsule.load     main|fork \t capsules (JSON Lines or base64 wire lines) -> rehydrates them: main is replaced by them;
//                    fork is main plus them (a counterfactual from capsules; then violations, fork.ask, ... explore it)
//   capsule.counterfactual  preset:<id> | ref \t text  -> the counterfactual op, from capsules alone: the demo's versions and
//                    the hypothesis travel as wire capsules, are rehydrated into a main knowledge base and its fork, and what
//                    merging would introduce and resolve must be what the counterfactual op finds over the same knowledge
std::string capsule_op(const std::string& op, const std::string& arg) {
  using namespace cap;
  auto three = [&](std::string& commit, long long& time, std::string& rec) {
    const size_t a = arg.find('\t'), b = a == std::string::npos ? a : arg.find('\t', a + 1);
    if (b == std::string::npos) return false;
    commit = arg.substr(0, a); time = atoll(arg.substr(a + 1, b - a - 1).c_str()); rec = arg.substr(b + 1);
    return true;
  };
  if (op == "capsule.encode" || op == "capsule.wire") {
    std::string commit, rec;
    long long time = 0;
    if (!three(commit, time, rec)) return "{\"error\":\"want commit, time and record\"}";
    const Capsule c = build(commit, time, rec);
    if (op == "capsule.encode") return to_json(c);
    const std::string w = to_wire(c);
    return "{\"capsule_id\":\"" + c.id + "\",\"bytes\":" + std::to_string(w.size()) + ",\"record_bytes\":" + std::to_string(rec.size()) + ",\"base64\":\"" + b64(w) + "\"}";
  }
  if (op == "capsule.decode") {
    Capsule c;
    std::string why, bin;
    bool ok = !arg.empty() && arg[0] == '{' ? verify_json(arg, c, why) : (unb64(arg, bin) && verify_wire(bin, c, why));
    if (!ok) return "{\"error\":" + jquote(why.empty() ? "not a capsule" : why) + "}";
    return "{\"capsule_id\":\"" + c.id + "\",\"base_commit_sha\":" + jquote(c.commit) + ",\"time\":" + std::to_string(c.time) + ",\"workspace\":" + raw_q(c.workspace) +
           ",\"source_id\":" + raw_q(c.source) + ",\"record_id\":\"" + c.record_id + "\",\"verified\":true,\"record_bytes\":" + std::to_string(c.record.size()) +
           ",\"record_text\":" + jquote(c.record) + "}";
  }
  if (op == "capsule.mv") {
    const Capsule c = build("", 0, arg);
    int inexact = 0;
    const auto sq = product(c.mv.terms, reverse(c.mv.terms), inexact);
    return "{\"multivector\":" + mv_json(c.mv) + ",\"square\":" + terms_json(sq) + ",\"square_text\":" + jquote(mv_text(sq)) + ",\"inexact\":" + std::to_string(inexact) + "}";
  }
  if (op == "capsule.diff") {
    const size_t t = arg.find('\t');
    Capsule a, b;
    std::string why;
    if (t == std::string::npos || !verify_json(arg.substr(0, t), a, why) || !verify_json(arg.substr(t + 1), b, why)) return "{\"error\":" + jquote(why.empty() ? "want two capsules" : why) + "}";
    return diff_json(a, b);
  }
  if (op == "capsule.demo") {
    const Check ck = check_versions(demo_versions());
    return check_json(ck);
  }
  if (op == "capsule.counterfactual") {
    std::string ref = arg, text;
    const size_t t = arg.find('\t');
    if (t != std::string::npos) { ref = arg.substr(0, t); text = arg.substr(t + 1); }
    else if (ref.rfind("preset:", 0) != 0 || !preset_source(ref.substr(7), ref, text)) return "{\"error\":\"want preset:<id>, or a ref and its text\"}";
    const std::vector<Version> vs = demo_versions();
    long long last = 0;
    for (auto& v : vs) last = std::max(last, v.time);
    const std::vector<std::string> wires = actor::parallel_map<std::string>(vs.size(), 1, [&](size_t i) { return to_wire(build(vs[i].commit, vs[i].time, vs[i].record)); });
    const std::string hyp = to_wire(build("hypothesis", last + 86400, analyze_impl(text, ref)));
    // Rehydrated: main from the demo's capsules, the fork from main plus the hypothesis capsule.
    KB main, fork;
    size_t ok = 0;
    for (auto& w : wires) { Capsule c; std::string why; if (!verify_wire(w, c, why)) continue; ok++; Parser p(c.record); J j = p.all(); add_record(main, j, c.commit, (long)c.time); }
    fork = main;
    Capsule h;
    std::string why;
    if (!verify_wire(hyp, h, why)) return "{\"error\":" + jquote(why) + "}";
    { Parser p(h.record); J j = p.all(); add_record(fork, j, h.commit, (long)h.time); }
    const Preview pv = preview(main, fork);
    // Direct: the counterfactual op over the same versions added from their records.
    KB direct;
    for (auto& v : vs) { Parser p(v.record); J j = p.all(); add_record(direct, j, v.commit, (long)v.time); }
    std::swap(g_kb, direct);
    const std::string want = reason_impl("counterfactual", arg);
    std::swap(g_kb, direct);
    Parser pw(want);
    const J w = pw.all();
    const std::string intro = arr(pv.introduced), res = arr(pv.resolved);
    const bool same = jstr(w.at("introduced")) == jstr(Parser(intro).all()) && jstr(w.at("resolved")) == jstr(Parser(res).all());
    return "{\"source_ref\":" + jquote(ref) + ",\"capsules\":" + std::to_string(wires.size() + 1) + ",\"verified\":" + std::to_string(ok + 1) +
           ",\"wire_bytes\":" + std::to_string([&] { size_t n = hyp.size(); for (auto& x : wires) n += x.size(); return n; }()) +
           ",\"mergeable\":" + (pv.introduced.empty() ? "true" : "false") + ",\"introduced\":" + intro + ",\"resolved\":" + res +
           ",\"matches_counterfactual\":" + (same ? "true" : "false") + "}";
  }
  if (op == "capsule.load") {
    const size_t t = arg.find('\t');
    const std::string mode = arg.substr(0, t);
    if (t == std::string::npos || (mode != "main" && mode != "fork")) return "{\"error\":\"want main or fork, then capsules\"}";
    std::vector<Capsule> cs;
    std::string why;
    if (!read_set(arg.substr(t + 1), cs, why)) return "{\"error\":" + jquote(why) + "}";
    if (mode == "main") { g_kb = KB(); g_has_fork = false; }
    else { g_fork = g_kb; g_has_fork = true; }
    KB& kb = mode == "main" ? g_kb : g_fork;
    for (auto& c : cs) { Parser p(c.record); J j = p.all(); if (j.t == 'o') add_record(kb, j, c.commit, (long)c.time); }
    changed(kb);
    if (mode == "main") last_set() = cs;
    return "{\"loaded\":" + std::to_string(cs.size()) + ",\"into\":\"" + mode + "\",\"facts\":" + std::to_string(kb.facts.size()) + "}";
  }
  return "{\"error\":\"unknown op\"}";
}

}  // namespace
