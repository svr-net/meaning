// The meaning sketch: a corpus's meaning in a thousandth of its bytes, as one .synprog of QPU circuits (format 8, profile 3
// "synaptic-sketch"), compiled ahead so a reader loads it and runs it.
//
// What it keeps. Every analysed statement becomes a fact: a claim (its kind, the entities it names, its polarity, modality
// and first quantity) or a relation (subject, predicate, object, polarity, modality). A statement that names no entity
// carries no meaning without its words and is not kept, nor are single letters (initials and list marks, not entities).
// Facts are counted in a bounded table (heavy hitters: a fact first seen when the table is full enters with the table's
// floor as its count and as its error, so a fact seen more often than the floor is never lost); the table grows with the
// text read, up to a fixed number of facts, so memory is bounded however much is read. When the program is written, the
// facts best supported (count minus error) are written, as many as fit in the text's bytes / ratio (1000 by default; never
// under 4 KiB, which is 1/1000 of 4 MB). Nothing of the text is kept: no words, no word codes, no sentence or wording
// hashes; only entities' names.
//
// Provenance. A fact names its first witness's source: the SHA-1 of the part of the document it was read in. Where in it is
// derived, not stored: the analyzer is deterministic, so running it over the source (cut into parts of the size the program
// records, by the analyzer version it records) gives every statement that makes the fact, with its exact offset and length
// (locate()). An offset could not be read without the source anyway; with the source it is found exactly.
//
// The circuits. A fact is a circuit over entity qubits: its blade (the entities' qubits; a relation's subject controls its
// object through its predicate's gate), its support as an amplitude exponent (one byte: count = (8 + m)·2^(e − 1), or m when
// e is 0; exact to 15, within 1/16 above), a Z phase when it is negative, and its modality and quantity as the circuit's
// classical parameters. Running a program expands it: the entity graph, each fact's amplitude from its exponent, and an
// answer ranked by the probabilities its circuit gives on the QPU simulator (src/qpu.cpp).
//
// Wire format (little endian)
//   header   "SYNP", 8, profile 3, flags (1: deflate; 2: signed), 0, CRC-32 of those 8
//   frame    body length, payload length (LEB128), the payload (the body, DEFLATE when flag 1), the SHA-256 of every byte
//            before it (header, lengths, payload: a change to any stored byte is found); when signed, then the signer's
//            Ed25519 public key (32 bytes) and its signature of that digest (64)
//   body     totals (LEB128: text bytes, documents, parts, statements, facts observed, the table's floor, the highest
//            support left out to fit the budget, the analyzer version, the part size, facts, entities, sources), the ingest chain (SHA-256 folded over every part's SHA-1 in
//            the order read), the previous program's digest (zero for the first), then the columns, each its length then
//            its bytes:
//              names    entities' names, NUL separated, most supported first
//              types    one byte each (engine table kTypes)
//              head     per fact: kind (3 bits) | negative (1) | has quantity (1) | entities − 1 (3)
//              mods     per fact: modality (engine table kMods)
//              preds    per relation: predicate (engine table kPreds)
//              ents     per fact: its first entity as a delta from the previous fact's (facts are sorted by their entities),
//                       then each next as a delta from the one before (a claim's ascending; a relation's object zigzag)
//              amps     per fact: its support's amplitude exponent byte
//              qty      per quantity: unit (engine table units()), comparator (kCmps), mantissa (zigzag), decimal
//                       exponent (zigzag)
//              srcs     per fact: its source as a zigzag delta from the previous fact's
//              sha1     per source: 20 bytes
// Engine tables are compiled in and never written, so a program holds no vocabulary but its entities' names.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
namespace sk {

constexpr int kVersion = kProgramFormat;
constexpr uint8_t kProfile = 3;
constexpr int kMaxEnts = 6;
enum : uint8_t { F_DEFLATE = 1, F_SIGNED = 2 };

const char* const kKinds[] = {"removed", "claim", "decision", "caveat", "relation"};
enum : uint8_t { K_REMOVED, K_CLAIM, K_DECISION, K_CAVEAT, K_REL };
const char* const kMods[] = {"observed", "decided", "caveat", "proposal", "hypothetical", "rule", "other"};
const char* const kPreds[] = {"depends_on", "supersedes", "blocks", "mitigates", "constrains", "measures", "uses", "owns",
                              "calls", "contradicts", "part_of", "reuses_state_from", "invalidates_cache_of", "feeds", "other"};
const char* const kTypes[] = {"unknown", "person", "team", "standard", "other"};
const char* const kCmps[] = {"=", "<=", ">=", "<", ">", "other"};
template <size_t N> uint8_t code_of(const char* const (&t)[N], const std::string& s) {
  for (size_t i = 0; i < N; i++) if (s == t[i]) return (uint8_t)i;
  return (uint8_t)(N - 1);
}
template <size_t N> const char* name_of(const char* const (&t)[N], unsigned i) { return i < N ? t[i] : "?"; }
// Units: none, then the analyzer's units in its table's order, then the ones it names outside it.
const std::vector<std::string>& units() {
  static actor::Lazy<const std::vector<std::string>> u;
  return u([] {
    std::vector<std::string> v{""};
    auto add = [&](const std::string& s) { if (std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s); };
    for (auto& x : UNITS) add(x.unit);
    for (const char* s : {"USD", "score", "tok/s"}) add(s);
    return v;
  });
}
// A unit's base unit and factor (value · factor is the value in its base unit), as the analyzer converts.
struct UnitBase { std::string base; double f = 1; };
const std::vector<UnitBase>& unit_bases() {
  static actor::Lazy<const std::vector<UnitBase>> b;
  return b([] {
    std::vector<UnitBase> v;
    for (auto& u : units()) {
      UnitBase x{u, 1};
      for (auto& y : UNITS) if (u == y.unit) { x.base = y.base; x.f = y.f; break; }
      v.push_back(x);
    }
    return v;
  });
}
uint8_t unit_code(const std::string& s) {
  const auto& u = units();
  for (size_t i = 1; i < u.size() && i < 255; i++) if (u[i] == s) return (uint8_t)i;
  return 0;
}
const std::string& unit_name(uint8_t c) { const auto& u = units(); return u[c < u.size() ? c : 0]; }

uint64_t mix(uint64_t h, uint64_t v) {
  h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
  h ^= h >> 31; h *= 0xbf58476d1ce4e5b9ULL; h ^= h >> 27;
  return h;
}
// An entity's identity: its canonical id (the analyzer's, from its name), hashed.
uint64_t ent_key(const std::string& name) { const std::string id = canon_id(name); return rec::fnv64(id.data(), id.size()); }
// A name that names something: two letters at least.
bool named(const std::string& name) {
  int letters = 0;
  for (unsigned char c : name) letters += isalpha(c) || c >= 0xC0;
  return letters >= 2;
}

// Support as one byte: e = 0 holds m (0..7) exactly; e >= 1 holds (8 + m)·2^(e − 1). Rounded to the nearest.
uint8_t amp_of(uint64_t n) {
  if (n < 8) return (uint8_t)n;
  int e = 1;
  while ((n >> (e - 1)) >= 16) e++;
  uint64_t m = ((n + ((1ULL << (e - 1)) >> 1)) >> (e - 1));
  if (m >= 16) { m >>= 1; e++; }
  if (e > 31) return 0xff;
  return (uint8_t)((e << 3) | (m - 8));
}
uint64_t count_of(uint8_t a) {
  const int e = a >> 3, m = a & 7;
  return e == 0 ? (uint64_t)m : (uint64_t)(8 + m) << (e - 1);
}
// A value as an exact decimal: mantissa·10^exp, from its shortest form in 9 significant digits.
void decimal(double v, int64_t& mant, int& ex) {
  char b[40];
  snprintf(b, sizeof b, "%.9g", v);
  std::string s = b;
  int e10 = 0;
  const size_t ep = s.find_first_of("eE");
  if (ep != std::string::npos) { e10 = atoi(s.c_str() + ep + 1); s = s.substr(0, ep); }
  bool neg = false;
  if (!s.empty() && s[0] == '-') { neg = true; s = s.substr(1); }
  const size_t dot = s.find('.');
  if (dot != std::string::npos) { e10 -= (int)(s.size() - dot - 1); s.erase(dot, 1); }
  while (s.size() > 1 && s.back() == '0') { s.pop_back(); e10++; }
  mant = strtoll(s.c_str(), nullptr, 10);
  if (neg) mant = -mant;
  if (mant == 0) e10 = 0;
  ex = e10;
}
double value_of(int64_t mant, int ex) { return (double)mant * std::pow(10.0, ex); }
std::string decimal_str(int64_t mant, int ex) {
  char b[48];
  snprintf(b, sizeof b, "%.9g", value_of(mant, ex));
  return b;
}
std::string hexs(const std::string& raw) { return crypto::hex(raw); }
std::string unhex(const std::string& h) {
  std::string o;
  for (size_t i = 0; i + 1 < h.size(); i += 2) o += (char)strtol(h.substr(i, 2).c_str(), nullptr, 16);
  return o;
}

// ---------------------------------------------------------------- facts as the analyzer gives them
// One fact of one statement: what makes its identity, its entities (key, name, type) and the statement's span.
struct Raw {
  uint8_t kind = 0, neg = 0, mod = 0, pred = 0, unit = 0, cmp = 0;
  bool hasq = false;
  int64_t qm = 0;
  int8_t qe = 0;
  struct E { uint64_t key; std::string name; uint8_t type; };
  std::vector<E> ents;  // a claim's sorted by key; a relation's subject, object
  uint64_t off = 0, len = 0;
};
uint64_t fact_key(uint8_t kind, uint8_t neg, uint8_t mod, uint8_t pred, uint8_t unit, uint8_t cmp, bool hasq, int64_t qm, int qe, const uint64_t* ek, int ne) {
  uint64_t h = mix(0x5ce7c4, ((uint64_t)kind << 32) | ((uint64_t)neg << 24) | ((uint64_t)mod << 16) | ((uint64_t)pred << 8) | unit | ((uint64_t)cmp << 40));
  if (hasq) { h = mix(h, (uint64_t)qm); h = mix(h, (uint64_t)(int64_t)qe + 1000); }
  uint64_t ks[kMaxEnts];
  for (int k = 0; k < ne; k++) ks[k] = ek[k];
  if (kind != K_REL) std::sort(ks, ks + ne);  // a claim's entities are a set; a relation's are subject, object
  for (int k = 0; k < ne; k++) h = mix(h, ks[k]);
  return h;
}
uint64_t raw_key(const Raw& r) {
  uint64_t ek[kMaxEnts];
  for (size_t k = 0; k < r.ents.size(); k++) ek[k] = r.ents[k].key;
  return fact_key(r.kind, r.neg, r.mod, r.pred, r.unit, r.cmp, r.hasq, r.qm, r.qe, ek, (int)r.ents.size());
}
// Every fact a record (analyze_impl's JSON) gives, in its order; statements counts every statement read.
template <class F> void record_facts(const std::string& record, uint64_t& statements, F&& each) {
  Parser ps(record);
  const J r = ps.all();
  if (!ps.ok || r.t != 'o') return;
  std::unordered_map<std::string, std::pair<std::string, uint8_t>> names;  // id -> name, type
  for (auto& e : r.at("entities").a) if (e.t == 'o') names[e.at("id").s] = {e.at("name").s, code_of(kTypes, e.at("type").s)};
  auto ent = [&](const std::string& id, const std::string& fallback, Raw::E& out) {
    auto nm = names.find(id);
    out.name = nm != names.end() ? nm->second.first : !fallback.empty() ? fallback : id;
    out.type = nm != names.end() ? nm->second.second : 0;
    out.key = ent_key(out.name);
    return named(out.name);
  };
  static const char* const secs[4] = {"removed", "claims", "decisions", "caveats"};
  for (int s = 0; s < 4; s++)
    for (auto& c : r.at(secs[s]).a) {
      statements++;
      const J& ids = c.at("entity_ids");
      if (ids.t != 'a' || ids.a.empty()) continue;
      Raw f;
      f.kind = (uint8_t)s;
      f.neg = c.at("polarity").s == "negative";
      f.mod = code_of(kMods, c.at("modality").s);
      for (auto& t : ids.a) {
        Raw::E e;
        if (t.t != 's' || !ent(t.s, "", e)) continue;
        if (std::none_of(f.ents.begin(), f.ents.end(), [&](const Raw::E& x) { return x.key == e.key; })) f.ents.push_back(e);
        if ((int)f.ents.size() == kMaxEnts) break;
      }
      if (f.ents.empty()) continue;
      std::sort(f.ents.begin(), f.ents.end(), [](const Raw::E& a, const Raw::E& b) { return a.key < b.key; });
      const J& qs = c.at("quantities");
      if (qs.t == 'a' && !qs.a.empty() && qs.a[0].t == 'o') {
        f.hasq = true;
        f.unit = unit_code(qs.a[0].at("unit").s);
        const std::string& cm = qs.a[0].at("comparator").s;
        f.cmp = code_of(kCmps, cm.empty() ? std::string("=") : cm);
        int ex = 0;
        decimal(qs.a[0].at("value").d, f.qm, ex);
        f.qe = (int8_t)std::max(-120, std::min(120, ex));
      }
      const J& pv = c.at("provenance");
      f.off = (uint64_t)pv.at("offset").d; f.len = (uint64_t)pv.at("length").d;
      each(f);
    }
  for (auto& x : r.at("relationships").a) {
    statements++;
    Raw f;
    Raw::E s, o;
    if (!ent(x.at("subject_id").s, x.at("subject").s, s) || !ent(x.at("object_id").s, x.at("object").s, o) || s.key == o.key) continue;
    f.kind = K_REL;
    f.neg = x.at("polarity").s == "negative";
    f.mod = code_of(kMods, x.at("modality").s);
    f.pred = code_of(kPreds, x.at("predicate").s);
    f.ents = {s, o};
    const J& pv = x.at("provenance");
    f.off = (uint64_t)pv.at("offset").d; f.len = (uint64_t)pv.at("length").d;
    each(f);
  }
}

// floor: the highest count the table let go when it was full (0: it let none go). left: the highest support of a fact the
// program left out to stay within its budget, in this program or one it continues (0: every fact the table held is in it).
struct Totals { uint64_t bytes = 0, docs = 0, parts = 0, stmts = 0, observed = 0, floor = 0, left = 0, analyzer = 0, part_size = 0; };

// ---------------------------------------------------------------- the program as read
struct PFact {
  uint8_t kind = 0, neg = 0, mod = 0, pred = 0, unit = 0, cmp = 0, amp = 0;
  bool hasq = false;
  int64_t qm = 0;
  int qe = 0;
  std::vector<uint32_t> ents;  // entity indices (a relation: subject, object)
  uint32_t src = 0;
};
struct Program {
  Totals t;
  std::string chain, prev, digest, signer;  // 32 raw bytes each (signer empty when unsigned)
  std::vector<std::string> names;
  std::vector<uint8_t> types;
  std::vector<PFact> facts;
  std::vector<std::string> sha1;  // 20 raw bytes each
  size_t wire = 0, body = 0;
  std::unordered_map<std::string, uint32_t> by_id;  // entity id (canonical, from its name) -> index
  std::vector<std::vector<uint32_t>> facts_of;      // entity -> facts naming it
  void index() {
    by_id.clear();
    facts_of.assign(names.size(), {});
    for (uint32_t i = 0; i < names.size(); i++) by_id.emplace(canon_id(names[i]), i);
    for (uint32_t f = 0; f < facts.size(); f++) for (uint32_t e : facts[f].ents) if (e < facts_of.size()) facts_of[e].push_back(f);
  }
  uint64_t key(const PFact& f) const {
    uint64_t ek[kMaxEnts];
    for (size_t k = 0; k < f.ents.size() && k < (size_t)kMaxEnts; k++) ek[k] = ent_key(names[f.ents[k]]);
    return fact_key(f.kind, f.neg, f.mod, f.pred, f.unit, f.cmp, f.hasq, f.qm, f.qe, ek, (int)std::min<size_t>(f.ents.size(), kMaxEnts));
  }
};

std::string header(uint8_t flags) {
  std::string h = "SYNP";
  h += (char)kVersion; h += (char)kProfile; h += (char)flags; h += (char)0;
  syn::put32(h, mm::crc32(h, 8));
  return h;
}
bool is_sketch(const std::string& w) { return w.size() >= 12 && w.compare(0, 4, "SYNP") == 0 && (unsigned char)w[4] == kVersion && (unsigned char)w[5] == kProfile; }

bool read(const std::string& w, Program& p, std::string& why) {
  p = Program();
  if (w.size() < 12 || w.compare(0, 4, "SYNP") != 0) { why = "not a synaptic micro-program (bad magic: want \"SYNP\")"; return false; }
  if (syn::get32(w, 8) != mm::crc32(w, 8)) { why = "bad header CRC"; return false; }
  if (!is_sketch(w)) { why = "not a meaning sketch (want format 8, profile 3)"; return false; }
  const uint8_t flags = (uint8_t)w[6];
  if (flags & ~(F_DEFLATE | F_SIGNED)) { why = "unknown header flags"; return false; }
  const size_t trailer = 32 + ((flags & F_SIGNED) ? 96 : 0);
  rec::In in(w, 12);
  const uint64_t blen = in.u(), plen = in.u();
  if (!in.ok || plen > w.size() - in.i || w.size() - in.i - plen != trailer) { why = "truncated or trailing bytes"; return false; }
  const size_t at = in.i + plen;
  p.digest = w.substr(at, 32);
  if (crypto::sha256(w.substr(0, at)) != p.digest) { why = "digest mismatch: the program was changed"; return false; }
  if (flags & F_SIGNED) {
    p.signer = w.substr(at + 32, 32);
    if (!crypto::ed25519_verify(p.signer, p.digest, w.substr(at + 64, 64))) { why = "bad signature"; return false; }
  }
  const std::string payload = w.substr(in.i, plen);
  std::string body;
  if (flags & F_DEFLATE) {
    if (blen > (1ull << 32) || !mm::z::inflate(payload, body, blen, why)) { why = "bad payload: " + why; return false; }
  } else body = payload;
  if (body.size() != blen) { why = "body length mismatch"; return false; }
  p.wire = w.size(); p.body = body.size();
  rec::In b(body);
  p.t.bytes = b.u(); p.t.docs = b.u(); p.t.parts = b.u(); p.t.stmts = b.u(); p.t.observed = b.u(); p.t.floor = b.u(); p.t.left = b.u();
  p.t.analyzer = b.u(); p.t.part_size = b.u();
  const uint64_t nf = b.u(), ne = b.u(), ns = b.u();
  if (!b.ok || b.i + 64 > body.size() || nf > body.size() || ne > body.size() || ns > body.size()) { why = "bad totals"; return false; }
  p.chain = body.substr(b.i, 32); p.prev = body.substr(b.i + 32, 32); b.i += 64;
  std::string col[10];
  for (auto& c : col) { c = b.bytes(); if (!b.ok) { why = "bad column"; return false; } }
  if (b.i != body.size()) { why = "trailing body bytes"; return false; }
  if (ne != col[1].size() || ns * 20 != col[9].size() || nf != col[2].size() || nf != col[3].size() || nf != col[6].size()) { why = "column sizes disagree"; return false; }
  for (size_t a = 0, k = 0; k < ne; k++) {
    const size_t z = col[0].find('\0', a);
    if (z == std::string::npos) { why = "bad names"; return false; }
    p.names.push_back(col[0].substr(a, z - a));
    a = z + 1;
  }
  p.types.assign(col[1].begin(), col[1].end());
  for (size_t k = 0; k < ns; k++) p.sha1.push_back(col[9].substr(20 * k, 20));
  rec::In ents(col[5]), qty(col[7]), srcs(col[8]);
  size_t ri = 0;
  int64_t prev_first = 0, prev_src = 0;
  p.facts.resize(nf);
  for (size_t f = 0; f < nf; f++) {
    PFact& x = p.facts[f];
    const uint8_t h = (uint8_t)col[2][f];
    x.kind = h >> 5; x.neg = (h >> 4) & 1; x.hasq = (h >> 3) & 1;
    if (x.kind > K_REL) { why = "bad fact kind"; return false; }
    const int n = (h & 7) + 1;
    x.mod = (uint8_t)col[3][f];
    if (x.kind == K_REL) {
      if (ri >= col[4].size() || n != 2) { why = "bad relation"; return false; }
      x.pred = (uint8_t)col[4][ri++];
    }
    const int64_t first = prev_first + (int64_t)ents.u();
    prev_first = first;
    x.ents.push_back((uint32_t)first);
    for (int k = 1; k < n; k++) {
      if (x.kind == K_REL) x.ents.push_back((uint32_t)(first + ents.z()));
      else x.ents.push_back(x.ents.back() + (uint32_t)ents.u());
    }
    for (uint32_t e : x.ents) if (e >= ne) { why = "entity index out of range"; return false; }
    x.amp = (uint8_t)col[6][f];
    if (x.hasq) { x.unit = qty.byte(); x.cmp = qty.byte(); x.qm = qty.z(); x.qe = (int)qty.z(); }
    const int64_t s = prev_src + srcs.z();
    prev_src = s;
    if (s < 0 || (uint64_t)s >= ns) { why = "source index out of range"; return false; }
    x.src = (uint32_t)s;
  }
  if (!ents.ok || !qty.ok || !srcs.ok || ri != col[4].size() || ents.i != col[5].size() || qty.i != col[7].size() || srcs.i != col[8].size()) { why = "bad columns"; return false; }
  p.index();
  return true;
}

// ---------------------------------------------------------------- the writer: a bounded table of facts
struct Options {
  uint64_t ratio = 1000;            // the program's bytes are at most the text's bytes / ratio
  uint64_t min_bytes = 4096;        // but may be this many for a smaller text (1/1000 of 4 MB)
  size_t track_min = 1 << 16;       // the facts the table holds at least
  size_t track_max = 1 << 22;       // and at most (about 80 bytes each, twice that while it fills)
  uint64_t bytes_per_track = 2000;  // and one per this many bytes of text read, between the two
  uint64_t part_size = 64 << 10;    // the parts the text was cut into (recorded so provenance can be located)
};

class Sketch {
 public:
  explicit Sketch(const Options& o = Options()) : o_(o) { chain_.assign(32, '\0'); prev_.assign(32, '\0'); }

  // Continues from a program written before: its facts, entities and sources, its totals and chain; the next program
  // names it as its previous.
  bool load(const std::string& wire, std::string& why) {
    Program p;
    if (!read(wire, p, why)) return false;
    *this = Sketch(o_);
    t_ = p.t; chain_ = p.chain; prev_ = p.digest;
    add(p);
    return true;
  }
  // Another program's facts added to these (a branch merged, a program imported): supports add up, and the totals; the
  // ingest chain becomes the SHA-256 of both chains. base: the program both grew from (a branch's fork point), or empty: only
  // what the other program read since then is added (its supports and totals less the base's).
  bool merge(const std::string& wire, std::string& why, const std::string& base_wire = "") {
    Program p, b;
    if (!read(wire, p, why)) return false;
    if (!base_wire.empty() && !read(base_wire, b, why)) { why = "the fork point: " + why; return false; }
    auto less = [](uint64_t x, uint64_t y) { return x > y ? x - y : 0; };
    t_.bytes += less(p.t.bytes, b.t.bytes); t_.docs += less(p.t.docs, b.t.docs); t_.parts += less(p.t.parts, b.t.parts);
    t_.stmts += less(p.t.stmts, b.t.stmts); t_.observed += less(p.t.observed, b.t.observed);
    t_.floor = std::max(t_.floor, p.t.floor);
    t_.left = std::max(t_.left, p.t.left);
    chain_ = crypto::sha256(chain_ + p.chain);
    std::unordered_map<uint64_t, uint64_t> had;
    for (auto& x : b.facts) had[b.key(x)] += count_of(x.amp);
    add(p, had.empty() ? nullptr : &had);
    return true;
  }

  // One analysed part: its bytes' SHA-1 (raw), its byte count and its record (analyze_impl's JSON).
  void add_part(const std::string& sha1_raw, uint64_t bytes, const std::string& record) {
    t_.bytes += bytes;
    t_.parts++;
    chain_ = crypto::sha256(chain_ + sha1_raw);
    uint32_t src = UINT32_MAX;
    record_facts(record, t_.stmts, [&](const Raw& f) {
      if (src == UINT32_MAX) src = src_slot(sha1_raw);
      observe(f, src);
    });
    // A part with no fact holds no slot.
    if (src != UINT32_MAX && srcs_[src].refs == 0) release_src(src);
  }
  void add_doc() { t_.docs++; }

  // The program: the best supported facts within the text's bytes / ratio. seed: an Ed25519 seed (32 raw bytes) to sign
  // it with, or empty.
  std::string write(const std::string& seed = "") {
    // Best supported first, by the support the program can hold (its amplitude byte). Facts of equal support read the same
    // once written, so among them the cheapest go first: those whose source and entities are already in.
    std::vector<uint32_t> all(facts_.size());
    for (uint32_t i = 0; i < all.size(); i++) all[i] = i;
    auto amp = [&](uint32_t i) { return amp_of(facts_[i].n - facts_[i].err); };
    std::sort(all.begin(), all.end(), [&](uint32_t a, uint32_t b) { const uint8_t x = amp(a), y = amp(b); return x != y ? x > y : facts_[a].key < facts_[b].key; });
    std::vector<uint32_t> order;
    order.reserve(all.size());
    std::vector<char> ein(ents_.size(), 0), sin(srcs_.size(), 0);
    std::vector<std::pair<int, uint32_t>> grp;
    for (size_t g = 0; g < all.size();) {
      size_t h = g;
      while (h < all.size() && amp(all[h]) == amp(all[g])) h++;
      grp.clear();
      for (size_t i = g; i < h; i++) {
        const Fact& f = facts_[all[i]];
        int ne = 0;
        for (int k = 0; k < f.ne; k++) ne += !ein[f.ent[k]];
        grp.push_back({(sin[f.src] ? 0 : 8) + ne, all[i]});
      }
      std::stable_sort(grp.begin(), grp.end(), [](auto& a, auto& b) { return a.first < b.first; });
      for (auto& x : grp) {
        const Fact& f = facts_[x.second];
        order.push_back(x.second);
        for (int k = 0; k < f.ne; k++) ein[f.ent[k]] = 1;
        sin[f.src] = 1;
      }
      g = h;
    }
    const uint64_t budget = std::max<uint64_t>(t_.bytes / (o_.ratio ? o_.ratio : 1), o_.min_bytes);
    // left_[k]: the highest support among the facts after the first k, the ones a program of k facts leaves out.
    left_.assign(order.size() + 1, 0);
    for (size_t i = order.size(); i-- > 0;) left_[i] = std::max(left_[i + 1], facts_[order[i]].n - facts_[order[i]].err);
    std::string best = encode(order, 0, seed);
    last_k_ = 0;
    if (best.size() >= budget || order.empty()) return best;
    {
      std::string w = encode(order, order.size(), seed);
      if (w.size() <= budget) { last_k_ = order.size(); return w; }
    }
    // The most facts that fit, to within 1/256: guesses scaled by the bytes each took, then halving.
    size_t lo = 0, hi = order.size();  // lo fits, hi does not
    size_t k = std::min(hi - 1, (size_t)std::max<uint64_t>(1, budget / 8));
    for (int it = 0; it < 40 && k > lo && k < hi; it++) {
      std::string w = encode(order, k, seed);
      const size_t wn = w.size();
      if (wn <= budget) { lo = k; best.swap(w); } else hi = k;
      if (hi - lo <= std::max<size_t>(1, lo / 256)) break;
      size_t g = lo + (hi - lo) / 2;
      if (it < 4) g = (size_t)((double)k * (double)budget / (double)std::max<size_t>(1, wn) * (wn <= budget ? 0.995 : 0.98));
      k = std::max(lo + 1, std::min(hi - 1, g));
    }
    last_k_ = lo;
    return best;
  }
  // A program this sketch wrote was stored: the next one it writes names that one's digest as its previous.
  void stored(const std::string& wire) {
    const size_t trailer = 32 + (wire.size() > 6 && ((uint8_t)wire[6] & F_SIGNED) ? 96 : 0);
    if (wire.size() >= 12 + trailer) prev_ = wire.substr(wire.size() - trailer, 32);
  }
  const Totals& totals() const { return t_; }
  size_t tracked() const { return facts_.size(); }
  size_t written() const { return last_k_; }
  size_t capacity() const { return cap(); }
  uint64_t budget() const { return std::max<uint64_t>(t_.bytes / (o_.ratio ? o_.ratio : 1), o_.min_bytes); }

 private:
  struct Fact {
    uint64_t key = 0, n = 0, err = 0;
    uint32_t ent[kMaxEnts] = {0};
    uint32_t src = 0;
    int64_t qm = 0;
    uint8_t kind = 0, neg = 0, mod = 0, pred = 0, unit = 0, cmp = 0, ne = 0;
    int8_t qe = 0;
    bool hasq = false;
  };
  struct Ent { std::string name; uint64_t key = 0; uint32_t refs = 0; uint8_t type = 0; bool used = false; };
  struct Src { std::string sha1; uint32_t refs = 0; bool used = false; };

  size_t cap() const {
    const uint64_t c = t_.bytes / (o_.bytes_per_track ? o_.bytes_per_track : 1);
    return (size_t)std::min<uint64_t>(o_.track_max, std::max<uint64_t>(o_.track_min, c));  // track_max is a ceiling
  }
  uint32_t ent_slot(uint64_t key, const std::string& name, uint8_t type) {
    auto it = ent_idx_.find(key);
    if (it != ent_idx_.end()) return it->second;
    uint32_t s;
    if (!ent_free_.empty()) { s = ent_free_.back(); ent_free_.pop_back(); } else { s = (uint32_t)ents_.size(); ents_.emplace_back(); }
    Ent& e = ents_[s];
    e.name = name; e.key = key; e.refs = 0; e.type = type; e.used = true;
    ent_idx_.emplace(key, s);
    return s;
  }
  void release_ent(uint32_t s) { Ent& e = ents_[s]; ent_idx_.erase(e.key); e = Ent(); ent_free_.push_back(s); }
  uint32_t src_slot(const std::string& sha1) {
    auto it = src_idx_.find(sha1);
    if (it != src_idx_.end()) return it->second;
    uint32_t s;
    if (!src_free_.empty()) { s = src_free_.back(); src_free_.pop_back(); } else { s = (uint32_t)srcs_.size(); srcs_.emplace_back(); }
    Src& x = srcs_[s];
    x.sha1 = sha1; x.refs = 0; x.used = true;
    src_idx_.emplace(sha1, s);
    return s;
  }
  void release_src(uint32_t s) { Src& x = srcs_[s]; src_idx_.erase(x.sha1); x = Src(); src_free_.push_back(s); }

  void observe(const Raw& r, uint32_t src) {
    t_.observed++;
    const uint64_t h = raw_key(r);
    auto it = idx_.find(h);
    if (it != idx_.end()) { facts_[it->second].n++; return; }
    Fact f;
    f.key = h;
    f.kind = r.kind; f.neg = r.neg; f.mod = r.mod; f.pred = r.pred; f.unit = r.unit; f.cmp = r.cmp; f.hasq = r.hasq; f.qm = r.qm; f.qe = r.qe;
    f.ne = (uint8_t)r.ents.size();
    for (size_t k = 0; k < r.ents.size(); k++) {
      const uint32_t s = ent_slot(r.ents[k].key, r.ents[k].name, r.ents[k].type);
      ents_[s].refs++;
      f.ent[k] = s;
    }
    f.src = src; srcs_[src].refs++;
    f.n = t_.floor + 1; f.err = t_.floor;
    idx_.emplace(h, (uint32_t)facts_.size());
    facts_.push_back(f);
    if (facts_.size() >= 2 * cap()) prune(cap());
  }
  // A program's facts added; `had`: supports to take off each (by key) first, facts left with none skipped.
  void add(const Program& p, const std::unordered_map<uint64_t, uint64_t>* had = nullptr) {
    std::vector<uint32_t> eslot(p.names.size()), sslot(p.sha1.size());
    for (size_t i = 0; i < p.names.size(); i++) eslot[i] = ent_slot(ent_key(p.names[i]), p.names[i], p.types[i]);
    for (size_t i = 0; i < p.sha1.size(); i++) sslot[i] = src_slot(p.sha1[i]);
    for (auto& x : p.facts) {
      Fact f;
      f.kind = x.kind; f.neg = x.neg; f.mod = x.mod; f.pred = x.pred; f.unit = x.unit; f.cmp = x.cmp; f.hasq = x.hasq; f.qm = x.qm; f.qe = (int8_t)x.qe;
      f.ne = (uint8_t)std::min<size_t>(x.ents.size(), kMaxEnts);
      for (int k = 0; k < f.ne; k++) f.ent[k] = eslot[x.ents[k]];
      f.src = sslot[x.src];
      f.n = count_of(x.amp); f.err = 0;
      f.key = p.key(x);
      if (had) {
        const auto h = had->find(f.key);
        if (h != had->end()) f.n = f.n > h->second ? f.n - h->second : 0;
        if (!f.n) continue;
      }
      auto it = idx_.find(f.key);
      if (it != idx_.end()) { facts_[it->second].n += f.n; continue; }
      for (int k = 0; k < f.ne; k++) ents_[f.ent[k]].refs++;
      srcs_[f.src].refs++;
      idx_.emplace(f.key, (uint32_t)facts_.size());
      facts_.push_back(f);
    }
    for (uint32_t i = 0; i < ents_.size(); i++) if (!ents_[i].refs && ents_[i].used) release_ent(i);
    for (uint32_t i = 0; i < srcs_.size(); i++) if (!srcs_[i].refs && srcs_[i].used) release_src(i);
    if (facts_.size() >= 2 * cap()) prune(cap());
  }
  // Keeps the `keep` facts with the highest counts; the floor becomes the highest count let go.
  void prune(size_t keep) {
    if (facts_.size() <= keep) return;
    std::nth_element(facts_.begin(), facts_.begin() + keep, facts_.end(), [](const Fact& a, const Fact& b) { return a.n != b.n ? a.n > b.n : a.key < b.key; });
    for (size_t i = keep; i < facts_.size(); i++) {
      const Fact& f = facts_[i];
      t_.floor = std::max(t_.floor, f.n);
      for (int k = 0; k < f.ne; k++) if (--ents_[f.ent[k]].refs == 0) release_ent(f.ent[k]);
      if (--srcs_[f.src].refs == 0) release_src(f.src);
    }
    facts_.resize(keep);
    idx_.clear();
    idx_.reserve(keep * 2);
    for (uint32_t i = 0; i < facts_.size(); i++) idx_.emplace(facts_[i].key, i);
  }

  // The first k facts of `order` as a program.
  std::string encode(const std::vector<uint32_t>& order, size_t k, const std::string& seed) const {
    std::vector<const Fact*> fs;
    for (size_t i = 0; i < k; i++) fs.push_back(&facts_[order[i]]);
    // Entities: most supported first.
    std::unordered_map<uint32_t, uint64_t> w;
    for (auto* f : fs) for (int j = 0; j < f->ne; j++) w[f->ent[j]] += f->n - f->err;
    std::vector<std::pair<uint32_t, uint64_t>> es(w.begin(), w.end());
    std::sort(es.begin(), es.end(), [&](auto& a, auto& b) { return a.second != b.second ? a.second > b.second : ents_[a.first].key < ents_[b.first].key; });
    std::unordered_map<uint32_t, uint32_t> eix;
    for (uint32_t i = 0; i < es.size(); i++) eix[es[i].first] = i;
    struct Row { const Fact* f; uint32_t e[kMaxEnts]; };
    std::vector<Row> rows;
    rows.reserve(fs.size());
    for (auto* f : fs) {
      Row r; r.f = f;
      for (int j = 0; j < f->ne; j++) r.e[j] = eix[f->ent[j]];
      if (f->kind != K_REL) std::sort(r.e, r.e + f->ne);
      rows.push_back(r);
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
      const int n = std::min(a.f->ne, b.f->ne);
      for (int j = 0; j < n; j++) if (a.e[j] != b.e[j]) return a.e[j] < b.e[j];
      if (a.f->ne != b.f->ne) return a.f->ne < b.f->ne;
      return a.f->key < b.f->key;
    });
    std::unordered_map<uint32_t, uint32_t> six;
    std::vector<uint32_t> sources;
    for (auto& r : rows) if (six.emplace(r.f->src, (uint32_t)sources.size()).second) sources.push_back(r.f->src);
    std::string names, types, head, mods, preds, amps, sha1;
    rec::Out ents, qty, srcs;
    for (auto& e : es) { names += ents_[e.first].name; names += '\0'; types += (char)ents_[e.first].type; }
    int64_t prev_first = 0, prev_src = 0;
    for (auto& r : rows) {
      const Fact& f = *r.f;
      head += (char)((f.kind << 5) | (f.neg << 4) | ((f.hasq ? 1 : 0) << 3) | (f.ne - 1));
      mods += (char)f.mod;
      if (f.kind == K_REL) preds += (char)f.pred;
      ents.u((uint64_t)((int64_t)r.e[0] - prev_first));
      prev_first = r.e[0];
      for (int j = 1; j < f.ne; j++) {
        if (f.kind == K_REL) ents.z((int64_t)r.e[j] - (int64_t)r.e[0]);
        else ents.u(r.e[j] - r.e[j - 1]);
      }
      amps += (char)amp_of(f.n - f.err);
      if (f.hasq) { qty.b += (char)f.unit; qty.b += (char)f.cmp; qty.z(f.qm); qty.z(f.qe); }
      const int64_t s = six[f.src];
      srcs.z(s - prev_src);
      prev_src = s;
    }
    for (uint32_t s : sources) sha1 += srcs_[s].sha1;
    rec::Out b;
    b.u(t_.bytes); b.u(t_.docs); b.u(t_.parts); b.u(t_.stmts); b.u(t_.observed); b.u(t_.floor); b.u(std::max(t_.left, k < left_.size() ? left_[k] : 0));
    b.u((uint64_t)atoll(kAnalyzerVersion)); b.u(o_.part_size);
    b.u(rows.size()); b.u(es.size()); b.u(sources.size());
    b.b += chain_; b.b += prev_;
    for (const std::string* c : {&names, &types, &head, &mods, &preds, &ents.b, &amps, &qty.b, &srcs.b, &sha1}) b.bytes(*c);
    const uint8_t flags = F_DEFLATE | (seed.size() == 32 ? F_SIGNED : 0);
    const std::string h = header(flags);
    const std::string payload = mm::z::deflate(b.b);
    rec::Out o;
    o.b = h;
    o.u(b.b.size()); o.u(payload.size());
    o.b += payload;
    const std::string digest = crypto::sha256(o.b);  // of every byte stored before it
    o.b += digest;
    if (flags & F_SIGNED) { o.b += crypto::ed25519_public(seed); o.b += crypto::ed25519_sign(seed, digest); }
    return o.b;
  }

  Options o_;
  Totals t_;
  std::string chain_, prev_;
  std::vector<Fact> facts_;
  std::unordered_map<uint64_t, uint32_t> idx_;
  std::vector<Ent> ents_;
  std::unordered_map<uint64_t, uint32_t> ent_idx_;
  std::vector<uint32_t> ent_free_;
  std::vector<Src> srcs_;
  std::unordered_map<std::string, uint32_t> src_idx_;
  std::vector<uint32_t> src_free_;
  size_t last_k_ = 0;
  std::vector<uint64_t> left_;  // write(): the highest support left out by a program of k facts
};

// ---------------------------------------------------------------- running a program
std::string fact_json(const Program& p, const PFact& f, double prob) {
  std::string ents;
  for (uint32_t e : f.ents) ents += (ents.empty() ? "" : ",") + jquote(p.names[e]);
  char pb[32];
  snprintf(pb, sizeof pb, "%.6g", prob);
  std::string o = "{\"fact\":" + std::to_string(&f - &p.facts[0]) + ",\"kind\":\"" + std::string(name_of(kKinds, f.kind)) + "\",\"entities\":[" + ents + "]";
  if (f.kind == K_REL) o += ",\"predicate\":\"" + std::string(name_of(kPreds, f.pred)) + "\"";
  o += ",\"polarity\":\"" + std::string(f.neg ? "negative" : "positive") + "\",\"modality\":\"" + name_of(kMods, f.mod) + "\"";
  if (f.hasq) o += ",\"quantity\":{\"comparator\":\"" + std::string(name_of(kCmps, f.cmp)) + "\",\"value\":" + decimal_str(f.qm, f.qe) + ",\"unit\":" + jquote(unit_name(f.unit)) + "}";
  o += ",\"support\":" + std::to_string(count_of(f.amp)) + ",\"amplitude_exponent\":" + std::to_string(f.amp) + ",\"probability\":" + pb;
  o += ",\"source_sha1\":\"" + hexs(p.sha1[f.src]) + "\"}";
  return o;
}
// The circuit of a set of facts on the QPU simulator: one qubit each, Ry(2·asin(√(support / max))) puts its support into
// the probability of |1⟩ (an 's' angle: exactly p/q), Z on a negative fact's qubit, and CZ between facts that share an
// entity. Returns P(qubit = 1) for each, from the state vector, and the largest difference from the analytic value (the
// simulator's check).
std::vector<double> qpu_rank(const Program& p, const std::vector<uint32_t>& fs, double& err) {
  err = 0;
  const int n = (int)fs.size();
  std::vector<double> out(n, 0);
  if (!n) return out;
  uint64_t mx = 1;
  for (uint32_t f : fs) mx = std::max<uint64_t>(mx, count_of(p.facts[f].amp));
  qpu::Circuit c;
  c.name = "sketch.ask"; c.n = n; c.params = "{}";
  for (int i = 0; i < n; i++) {
    qpu::Angle a; a.kind = 's'; a.p = (int64_t)count_of(p.facts[fs[i]].amp); a.q = (int64_t)mx;
    c.g.push_back(qpu::GA(qpu::RY, i, a));
    if (p.facts[fs[i]].neg) c.g.push_back(qpu::G1(qpu::Z, i));
  }
  for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) {
    bool share = false;
    for (uint32_t a : p.facts[fs[i]].ents) for (uint32_t b : p.facts[fs[j]].ents) share |= a == b;
    if (share) { qpu::Gate g; g.k = qpu::CZ; g.q = i; g.r = j; c.g.push_back(g); }
  }
  const qpu::Plan plan = qpu::compile(c, true);
  const qpu::State s = qpu::run_fused(plan, false);
  for (size_t x = 0; x < s.size(); x++) {
    const double pr = std::norm(s[x]);
    for (int i = 0; i < n; i++) if (x >> i & 1) out[i] += pr;
  }
  for (int i = 0; i < n; i++) err = std::max(err, std::fabs(out[i] - (double)count_of(p.facts[fs[i]].amp) / (double)mx));
  return out;
}

// What the program holds about an entity: its facts, best supported first (at most `limit`), with the probabilities the
// QPU gives the first 16, and the entities they connect it to.
std::string ask(const Program& p, const std::string& name, size_t limit) {
  auto it = p.by_id.find(canon_id(name));
  if (it == p.by_id.end()) return "{\"entity\":" + jquote(name) + ",\"found\":false,\"facts\":[],\"related\":[]}";
  const uint32_t e = it->second;
  std::vector<uint32_t> fs = p.facts_of[e];
  std::stable_sort(fs.begin(), fs.end(), [&](uint32_t a, uint32_t b) { return p.facts[a].amp > p.facts[b].amp; });
  const size_t total = fs.size();
  if (fs.size() > limit) fs.resize(limit);
  double err = 0;
  std::vector<uint32_t> q(fs.begin(), fs.begin() + std::min<size_t>(fs.size(), 16));
  const std::vector<double> prob = qpu_rank(p, q, err);
  std::unordered_map<uint32_t, uint64_t> near;
  for (uint32_t f : p.facts_of[e]) for (uint32_t x : p.facts[f].ents) if (x != e) near[x] += count_of(p.facts[f].amp);
  std::vector<std::pair<uint32_t, uint64_t>> nv(near.begin(), near.end());
  std::sort(nv.begin(), nv.end(), [](auto& a, auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
  std::string facts, rel;
  for (size_t i = 0; i < fs.size(); i++) facts += (i ? "," : "") + fact_json(p, p.facts[fs[i]], i < prob.size() ? prob[i] : 0);
  for (size_t i = 0; i < nv.size() && i < 20; i++) rel += (i ? "," : "") + std::string("{\"entity\":") + jquote(p.names[nv[i].first]) + ",\"support\":" + std::to_string(nv[i].second) + "}";
  char eb[32];
  snprintf(eb, sizeof eb, "%.3g", err);
  return "{\"entity\":" + jquote(p.names[e]) + ",\"found\":true,\"type\":\"" + name_of(kTypes, p.types[e]) + "\",\"facts_total\":" + std::to_string(total) +
         ",\"facts\":[" + facts + "],\"related\":[" + rel + "],\"qpu\":{\"qubits\":" + std::to_string(q.size()) + ",\"max_abs_err\":" + eb + "}}";
}
// How two entities connect: the shortest chain of facts between them (breadth first over the graph the facts make).
std::string path(const Program& p, const std::string& a, const std::string& b) {
  auto ia = p.by_id.find(canon_id(a)), ib = p.by_id.find(canon_id(b));
  if (ia == p.by_id.end() || ib == p.by_id.end()) return "{\"from\":" + jquote(a) + ",\"to\":" + jquote(b) + ",\"found\":false,\"facts\":[]}";
  std::vector<int64_t> via(p.names.size(), -1), from(p.names.size(), -1);
  std::vector<uint32_t> q{ia->second};
  from[ia->second] = ia->second;
  for (size_t h = 0; h < q.size() && from[ib->second] < 0; h++)
    for (uint32_t f : p.facts_of[q[h]]) for (uint32_t x : p.facts[f].ents)
      if (from[x] < 0) { from[x] = q[h]; via[x] = f; q.push_back(x); }
  if (from[ib->second] < 0) return "{\"from\":" + jquote(p.names[ia->second]) + ",\"to\":" + jquote(p.names[ib->second]) + ",\"found\":false,\"facts\":[]}";
  std::vector<uint32_t> chain;
  for (uint32_t x = ib->second; x != ia->second; x = (uint32_t)from[x]) chain.push_back((uint32_t)via[x]);
  std::reverse(chain.begin(), chain.end());
  std::string o;
  for (size_t i = 0; i < chain.size(); i++) o += (i ? "," : "") + fact_json(p, p.facts[chain[i]], 1);
  return "{\"from\":" + jquote(p.names[ia->second]) + ",\"to\":" + jquote(p.names[ib->second]) + ",\"found\":true,\"hops\":" + std::to_string(chain.size()) + ",\"facts\":[" + o + "]}";
}
// Predicates a change flows along, from object to subject: the subject depends on its object.
bool flows(uint8_t pred) {
  const std::string p = name_of(kPreds, pred);
  return p == "depends_on" || p == "uses" || p == "calls" || p == "reuses_state_from" || p == "part_of" || p == "feeds";
}
// What a change to an entity reaches: every entity that depends on it, over any number of hops (positive relations only),
// nearest first, each with the facts of its path.
std::string impact(const Program& p, const std::string& name, size_t limit) {
  auto it = p.by_id.find(canon_id(name));
  if (it == p.by_id.end()) return "{\"entity\":" + jquote(name) + ",\"found\":false,\"reached_total\":0,\"reached\":[]}";
  const uint32_t e0 = it->second;
  std::vector<int64_t> via(p.names.size(), -1), from(p.names.size(), -1), hops(p.names.size(), -1);
  std::vector<uint32_t> q{e0};
  hops[e0] = 0;
  for (size_t h = 0; h < q.size(); h++)
    for (uint32_t f : p.facts_of[q[h]]) {
      const PFact& x = p.facts[f];
      if (x.kind != K_REL || x.neg || !flows(x.pred) || x.ents[1] != q[h]) continue;
      const uint32_t s = x.ents[0];
      if (hops[s] >= 0) continue;
      hops[s] = hops[q[h]] + 1; from[s] = q[h]; via[s] = f;
      q.push_back(s);
    }
  std::string o;
  for (size_t i = 1, n = 0; i < q.size() && n < limit; i++, n++) {
    std::string chain;
    for (uint32_t x = q[i]; x != e0; x = (uint32_t)from[x]) chain = fact_json(p, p.facts[(uint32_t)via[x]], 1) + (chain.empty() ? "" : "," + chain);
    o += (n ? "," : "") + std::string("{\"entity\":") + jquote(p.names[q[i]]) + ",\"hops\":" + std::to_string(hops[q[i]]) + ",\"path\":[" + chain + "]}";
  }
  return "{\"entity\":" + jquote(p.names[e0]) + ",\"found\":true,\"reached_total\":" + std::to_string(q.size() - 1) + ",\"reached\":[" + o + "]}";
}
// A quantity in its base unit.
double base_value(const PFact& f) { const auto& b = unit_bases(); return value_of(f.qm, f.qe) * (f.unit < b.size() ? b[f.unit].f : 1); }
const std::string& base_unit(const PFact& f) { const auto& b = unit_bases(); return b[f.unit < b.size() ? f.unit : 0].base; }
// Conflicts: the same claim or relation (kind, predicate and entities) held both positive and negative; figures that
// disagree (observed values of one unit dimension for the same entities). Rule breaks: an observed figure for a rule's
// entities, in its unit dimension, outside the rule's limit. Each with its facts.
std::string findings(const Program& p, size_t limit) {
  std::unordered_map<std::string, std::vector<uint32_t>> by;
  std::vector<std::string> order;
  for (uint32_t i = 0; i < p.facts.size(); i++) {
    const PFact& f = p.facts[i];
    std::string k = std::to_string(f.kind == K_REL ? 9 : 0) + ":" + std::to_string(f.pred) + ":";
    for (uint32_t e : f.ents) k += std::to_string(e) + ",";
    auto& v = by[k];
    if (v.empty()) order.push_back(k);
    v.push_back(i);
  }
  std::string conf, rules;
  size_t nc = 0, nr = 0;
  for (auto& key : order) {
    const auto& v = by[key];
    int pos = -1, neg = -1;
    for (uint32_t i : v) { if (p.facts[i].hasq) continue; (p.facts[i].neg ? neg : pos) = (int)i; }
    if (pos >= 0 && neg >= 0 && nc < limit)
      conf += (nc++ ? "," : "") + std::string("{\"kind\":\"polarity\",\"facts\":[") + fact_json(p, p.facts[pos], 1) + "," + fact_json(p, p.facts[neg], 1) + "]}";
    std::vector<uint32_t> obs, lim;
    for (uint32_t i : v) {
      const PFact& f = p.facts[i];
      if (!f.hasq || f.neg) continue;
      if (f.cmp == 0 && name_of(kMods, f.mod) != std::string("rule")) obs.push_back(i);
      else if (f.cmp >= 1 && f.cmp <= 4) lim.push_back(i);
    }
    for (size_t a = 0; a < obs.size() && nc < limit; a++)
      for (size_t b = a + 1; b < obs.size() && nc < limit; b++) {
        const PFact &x = p.facts[obs[a]], &y = p.facts[obs[b]];
        if (base_unit(x) != base_unit(y) || base_unit(x).empty()) continue;
        if (std::fabs(base_value(x) - base_value(y)) <= 1e-9 * std::max(std::fabs(base_value(x)), std::fabs(base_value(y)))) continue;
        conf += (nc++ ? "," : "") + std::string("{\"kind\":\"figures\",\"facts\":[") + fact_json(p, x, 1) + "," + fact_json(p, y, 1) + "]}";
      }
    for (uint32_t r : lim)
      for (uint32_t o : obs) {
        if (nr >= limit) break;
        const PFact &R = p.facts[r], &O = p.facts[o];
        if (base_unit(R) != base_unit(O) || base_unit(R).empty()) continue;
        const double lv = base_value(R), ov = base_value(O);
        const std::string c = name_of(kCmps, R.cmp);
        const bool broken = (c == "<=" && ov > lv) || (c == "<" && ov >= lv) || (c == ">=" && ov < lv) || (c == ">" && ov <= lv);
        if (broken) rules += (nr++ ? "," : "") + std::string("{\"rule\":") + fact_json(p, R, 1) + ",\"figure\":" + fact_json(p, O, 1) + "}";
      }
  }
  return "{\"conflicts\":[" + conf + "],\"rule_breaks\":[" + rules + "]}";
}
// The entities best supported (by their facts' supports), at most `limit`.
std::string entities(const Program& p, size_t limit) {
  std::vector<std::pair<uint64_t, uint32_t>> w(p.names.size());
  for (uint32_t i = 0; i < p.names.size(); i++) { w[i].second = i; for (uint32_t f : p.facts_of[i]) w[i].first += count_of(p.facts[f].amp); }
  std::sort(w.begin(), w.end(), [](auto& a, auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
  std::string o;
  for (size_t i = 0; i < w.size() && i < limit; i++)
    o += (i ? "," : "") + std::string("{\"entity\":") + jquote(p.names[w[i].second]) + ",\"type\":\"" + name_of(kTypes, p.types[w[i].second]) + "\",\"facts\":" +
         std::to_string(p.facts_of[w[i].second].size()) + ",\"support\":" + std::to_string(w[i].first) + "}";
  return "{\"entities\":[" + o + "],\"total\":" + std::to_string(p.names.size()) + "}";
}
std::string summary_json(const Program& p) {
  size_t rels = 0, quants = 0;
  for (auto& f : p.facts) { rels += f.kind == K_REL; quants += f.hasq; }
  char r[32];
  snprintf(r, sizeof r, "%.1f", p.wire ? (double)p.t.bytes / (double)p.wire : 0.0);
  return "{\"format\":8,\"profile\":\"synaptic-sketch\",\"bytes\":" + std::to_string(p.wire) + ",\"text_bytes\":" + std::to_string(p.t.bytes) + ",\"ratio\":" + r +
         ",\"documents\":" + std::to_string(p.t.docs) + ",\"parts\":" + std::to_string(p.t.parts) + ",\"statements\":" + std::to_string(p.t.stmts) +
         ",\"observed\":" + std::to_string(p.t.observed) + ",\"floor\":" + std::to_string(p.t.floor) + ",\"left\":" + std::to_string(p.t.left) + ",\"facts\":" + std::to_string(p.facts.size()) +
         ",\"relations\":" + std::to_string(rels) + ",\"quantities\":" + std::to_string(quants) + ",\"entities\":" + std::to_string(p.names.size()) +
         ",\"sources\":" + std::to_string(p.sha1.size()) + ",\"analyzer\":\"" + std::to_string(p.t.analyzer) + "\",\"part_size\":" + std::to_string(p.t.part_size) +
         ",\"digest\":\"" + hexs(p.digest) + "\",\"previous\":\"" + hexs(p.prev) + "\",\"ingest_chain\":\"" + hexs(p.chain) + "\"" +
         (p.signer.empty() ? "" : ",\"signer\":\"" + hexs(p.signer) + "\"") + "}";
}
// The program as circuits, one per fact, for reading.
std::string disasm(const Program& p) {
  std::string o = "; synaptic-sketch (format 8): " + std::to_string(p.wire) + " bytes for " + std::to_string(p.t.bytes) + " bytes of text in " +
                  std::to_string(p.t.docs) + " documents, " + std::to_string(p.t.parts) + " parts, " + std::to_string(p.t.stmts) + " statements\n";
  o += "; " + std::to_string(p.facts.size()) + " facts; " + (p.t.left || p.t.floor ? "facts supported at most " + std::to_string(std::max(p.t.left, p.t.floor)) + " times were left out to fit the budget" : std::string("no fact was left out")) + "\n";
  o += "; analyzer " + std::to_string(p.t.analyzer) + ", parts of " + std::to_string(p.t.part_size) + " bytes; digest " + hexs(p.digest) + "  previous " + hexs(p.prev) +
       "  ingest chain " + hexs(p.chain) + (p.signer.empty() ? "" : "  signer " + hexs(p.signer)) + "\n";
  for (size_t i = 0; i < p.names.size(); i++) o += "QUBIT e" + std::to_string(i) + " " + jquote(p.names[i]) + " " + name_of(kTypes, p.types[i]) + "\n";
  for (size_t i = 0; i < p.facts.size(); i++) {
    const PFact& f = p.facts[i];
    o += "CIRCUIT f" + std::to_string(i) + " " + name_of(kKinds, f.kind) + " blade";
    for (size_t k = 0; k < f.ents.size(); k++) o += (k ? "^e" : " e") + std::to_string(f.ents[k]);
    o += "  RY amp=" + std::to_string(f.amp) + " (support " + std::to_string(count_of(f.amp)) + ")";
    if (f.neg) o += "  Z";
    if (f.kind == K_REL) o += "  CX e" + std::to_string(f.ents[0]) + "->e" + std::to_string(f.ents[1]) + " " + name_of(kPreds, f.pred);
    o += "  mod " + std::string(name_of(kMods, f.mod));
    if (f.hasq) o += "  qty " + std::string(name_of(kCmps, f.cmp)) + " " + decimal_str(f.qm, f.qe) + (f.unit ? " " + unit_name(f.unit) : "");
    o += "  src s" + std::to_string(f.src) + "\n";
  }
  for (size_t i = 0; i < p.sha1.size(); i++) o += "SOURCE s" + std::to_string(i) + " sha1 " + hexs(p.sha1[i]) + "\n";
  return o;
}
// Where a fact was read: given one analysed part of a source (its SHA-1, where it starts in its document and its record),
// the spans of the statements in it that make the fact, as JSON objects (offset in the document, length), appended to out.
// The part must be the fact's source (same SHA-1); returns how many were found.
size_t locate(const Program& p, const PFact& f, const std::string& sha1_raw, uint64_t base, const std::string& record, std::string& out) {
  if (sha1_raw != p.sha1[f.src]) return 0;
  const uint64_t want = p.key(f);
  uint64_t stmts = 0;
  size_t n = 0;
  record_facts(record, stmts, [&](const Raw& r) {
    if (raw_key(r) != want) return;
    out += (out.empty() ? "" : ",") + std::string("{\"offset\":") + std::to_string(base + r.off) + ",\"length\":" + std::to_string(r.len) + ",\"part_offset\":" + std::to_string(r.off) + "}";
    n++;
  });
  return n;
}

}  // namespace sk
}  // namespace
