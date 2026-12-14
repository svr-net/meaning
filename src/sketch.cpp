// The meaning program: a corpus's meaning in a thousandth of its bytes, as one .synprog of QPU circuits (format 9, profile 3
// "synaptic-sketch"), compiled ahead so a reader loads it and runs it.
//
// What it keeps. Every analysed statement becomes a typed fact: its section (claim, decision, caveat, removed), modality,
// negation, status, confidence, the entities it names, every figure it states (value, unit, comparator, the attribute it
// measures, the statistic), its relations (predicate, subject, object, direction, weight, polarity, the conditions cached
// state is kept under), its scope (time window, region, environment, client, population, condition, phase, regime,
// bottleneck), the people it names with their roles, the standards it cites, its budget, its trade-off and its evidence. Every
// closed value is a code of the engine's compiled-in vocabulary (kVocab, units()); entities, regions, clients, dates,
// workspaces and standards are names. A few readings of the statement's words are kept as bits and numbers, never as words:
// the numbers it states (in order, as written), whether its wording negates, whether it says it updates a figure, the
// conditions of cached state a change to it touches, and the word that says it versions what it feeds (as a vocabulary code).
// A population or condition that is a free phrase is kept as what it is about (a cohort noun, the conditions it names), not as
// its words. No text is kept: no words, no word codes, no sentence or wording hashes.
//
// Identity and support. Two statements with the same typed fields are one fact. Facts are counted in a bounded table (heavy
// hitters: a fact first seen when the table is full enters with the table's floor as its count and as its error, so a fact
// seen more often than the floor is never lost); the table grows with the text read, up to a fixed number of facts, so memory
// is bounded however much is read. When the program is written, the facts best supported (count minus error) are written, as
// many as fit in the text's bytes / ratio (1000 by default; never under 4 KiB, which is 1/1000 of 4 MB).
//
// Versions and provenance. Each document put is a version (a global sequence number, its time, the date it applies from, its
// context and workspace); a document is named by the first 8 bytes of its ref's SHA-1, never by the ref. A fact keeps where it
// was first read (the SHA-1 of the part of the document, where that part starts in it, and the statement's offset and length
// in the part, and its line) and its witnesses: for up to two documents, the first and the last version it was stated in. Running a
// program expands it into the reasoner's knowledge (expand()): each version a record of the facts it stated, in order, so the
// reasoner retires a document's older statements when a newer version restates or drops them, as it does with text.
//
// The circuits. A fact is a circuit over entity qubits: its blade (the entities' qubits; a relation's subject controls its
// object through its predicate's gate), its support as an amplitude exponent (one byte: count = (8 + m)·2^(e − 1), or m when
// e is 0; exact to 15, within 1/16 above), a Z phase when it is negative, and its typed fields as the circuit's classical
// parameters. Running a program expands it: the entity graph, each fact's amplitude from its exponent, and an answer ranked by
// the probabilities its circuit gives on the QPU simulator (src/qpu.cpp), or the reasoner's answers over the expanded facts.
//
// Wire format (little endian)
//   header   "SYNP", 9, profile 3, flags (1: deflate; 2: signed), 0, CRC-32 of those 8
//   frame    body length, payload length (LEB128), the payload (the body, DEFLATE when flag 1), the SHA-256 of every byte
//            before it; when signed, then the signer's Ed25519 public key (32 bytes) and its signature of that digest (64)
//   body     totals (LEB128: text bytes, documents, parts, statements, facts observed, the table's floor, the highest support
//            left out to fit the budget, the analyzer version, the part size, versions put, then the counts of facts, names,
//            sources, versions, documents), the ingest chain (SHA-256 folded over every part's SHA-1 in the order read), the
//            previous program's digest (zero for the first), then the columns, each its length then its bytes:
//              names    names, NUL separated (entities most supported first, then labels)
//              types    one byte each: 0 a label, 1 a standard, 2 + the entity type's vocabulary code
//              facts    per fact: its typed fields (put_st), names as indices
//              amps     per fact: its support's amplitude exponent byte
//              prov     per fact: its source (zigzag delta from the previous fact's), offset, length and line in that part
//              wit      per fact: witnesses (count; each its first version, and its last as a delta from the first)
//              sources  per source: its version, where its part starts in the document, and the document's line it starts on
//              sha1     per source: 20 bytes
//              versions per version (in put order): document, sequence (delta), time (zigzag delta), the names of the date it
//                       applies from, its context and workspace (index + 1, 0 none), its context kind (vocabulary code)
//              docs     per document: 8 bytes (its ref's SHA-1, first 8), its latest version
// The vocabulary and the units are compiled in and never written.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
namespace sk {

constexpr int kVersion = kProgramFormat;
constexpr uint8_t kProfile = 3;
constexpr int kMaxEnts = 8;
// A statement's lists, at most: the numbers its wording states, its scope items, people and standards; a trade-off's
// optimizations and what it affects. The recorder keeps the first ones, the writer writes no more, and a reader refuses a
// count above them (a program's bytes are read exactly as written, never past a list cut short).
constexpr size_t kMaxNums = 64, kMaxList = 64, kMaxOpts = 32;
enum : uint8_t { F_DEFLATE = 1, F_SIGNED = 2 };

// ---------------------------------------------------------------- the compiled-in vocabulary (append only: a code is an index)
const char* const kVocab[] = {
    "",
    // modality
    "observed", "decided", "caveat", "proposal", "hypothetical", "rule",
    // negation, status
    "not", "never", "no_longer", "active", "deprecated", "removed",
    // predicates, direction
    "depends_on", "supersedes", "blocks", "mitigates", "constrains", "measures", "uses", "owns", "calls", "contradicts", "part_of",
    "reuses_state_from", "invalidates_cache_of", "feeds", "forward", "reverse",
    // entity types
    "service", "api", "datastore", "cache", "queue", "job", "application", "infrastructure", "library", "model", "system", "policy",
    "organization", "process", "team", "person", "standard", "unknown", "other",
    // comparators
    "=", "<=", ">=", "<", ">",
    // measured attributes
    "latency", "ttl", "timeout", "error_rate", "availability", "throughput", "retention", "cost", "memory", "size", "downtime",
    "conversion", "retries", "ttft", "itl", "headroom", "quality", "acceptance", "hit_rate", "context", "batch_size",
    // statistics
    "p50", "p90", "p95", "p99", "p999", "mean", "max", "min",
    // environments, phases, regimes, bottlenecks
    "production", "staging", "sandbox", "canary", "qa", "uat", "on-prem", "development", "test", "prefill", "decode", "end_to_end",
    "cold_start", "online", "batch", "dedicated", "shared", "bursty", "steady", "long_context", "compute_bound", "memory_bound",
    "bandwidth_bound",
    // population segments and cohort nouns
    "guest", "anonymous", "logged-in", "enterprise", "premium", "free-tier", "trial", "users", "customers", "tenants", "accounts",
    "subscribers", "merchants", "clients", "visitors", "buyers", "shoppers",
    // roles, context kinds and names
    "owner", "approver", "flagged_by", "author", "decided_by", "proposed_by", "operational", "reference", "default", "history",
    // budgets, trade-offs, evidence
    "cap", "floor", "quantization", "kv_cache_compression", "prefix_caching", "speculative_decoding", "batching", "parallelism",
    "routing", "distillation", "pruning", "lossless", "bounded_delta", "degraded", "stated", "tps", "vram", "competes_with",
    "reinforces", "independent", "targeted", "public_benchmark", "vendor_claim", "synthetic", "unverified", "gain",
    // conditions of cached state, the words that version what a loop feeds
    "model_version", "prefix", "hardware", "retrain", "fine-tun", "nightly", "weekly", "daily", "each release", "every release",
    "versioned", "next version", "new version", "offline",
    // a condition the statement states without naming one of the conditions above
    "condition",
    // the lexicon's words for measured attributes (src/meaning.cpp attribute_near), where they are not the attribute's name
    "latencies", "response time", "load time", "caching", "cached", "expiry", "expiration", "timeouts", "error rate", "failure rate",
    "errors", "uptime", "retain", "retained", "kept", "keep", "costs", "price", "spend", "ram", "heap", "storage", "disk", "retry",
    "time to first token", "time-to-first-token", "inter-token latency", "tpot", "tokens per second", "tokens/s", "gpu memory",
    "eval score", "score", "accuracy", "pass rate", "win rate", "acceptance rate", "hit rate", "cache hit rate", "context length",
    "context window", "batch size", "budget"};
constexpr uint32_t kVocabN = sizeof kVocab / sizeof kVocab[0];
uint32_t vocab_code(const std::string& s) {
  static actor::Lazy<const std::unordered_map<std::string, uint32_t>> m_;
  const auto& m = m_([] {
    std::unordered_map<std::string, uint32_t> m;
    for (uint32_t i = 1; i < kVocabN; i++) m.emplace(kVocab[i], i);
    return m;
  });
  auto it = m.find(s);
  return it == m.end() ? 0 : it->second;
}
const char* vocab(uint32_t c) { return c < kVocabN ? kVocab[c] : ""; }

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
uint32_t unit_code(const std::string& s) {
  const auto& u = units();
  for (size_t i = 1; i < u.size(); i++) if (u[i] == s) return (uint32_t)i;
  return 0;
}
const std::string& unit_name(uint32_t c) { const auto& u = units(); return u[c < u.size() ? c : 0]; }

uint64_t mix(uint64_t h, uint64_t v) {
  h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
  h ^= h >> 31; h *= 0xbf58476d1ce4e5b9ULL; h ^= h >> 27;
  return h;
}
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
// A number as written ("2.0", "1200"): its digits and its decimals, kept (2.0 is not 2).
bool written_number(const std::string& w, int64_t& mant, int& ex) {
  std::string d;
  int dec = -1;
  for (char c : w) {
    if (isdigit((unsigned char)c)) { d += c; if (dec >= 0) dec++; }
    else if (c == '.' && dec < 0) dec = 0;
    else if (c == ',') continue;
    else break;
  }
  if (d.empty() || d.size() > 17) return false;
  mant = strtoll(d.c_str(), nullptr, 10);
  ex = dec > 0 ? -dec : 0;
  return true;
}
std::string written_str(int64_t mant, int ex) {
  std::string d = std::to_string(mant < 0 ? -mant : mant);
  if (ex < 0) {
    const size_t k = (size_t)-ex;
    if (d.size() <= k) d = std::string(k + 1 - d.size(), '0') + d;
    d.insert(d.size() - k, ".");
  } else if (ex > 0) d += std::string((size_t)ex, '0');
  return (mant < 0 ? "-" : "") + d;
}
std::string hexs(const std::string& raw) { return crypto::hex(raw); }
std::string unhex(const std::string& h) {
  std::string o;
  for (size_t i = 0; i + 1 < h.size(); i += 2) o += (char)strtol(h.substr(i, 2).c_str(), nullptr, 16);
  return o;
}
std::string hex16(uint64_t k) { char b[20]; snprintf(b, sizeof b, "%016llx", (unsigned long long)k); return b; }

// ---------------------------------------------------------------- a statement as typed fields
// A closed value: a vocabulary code (v << 1), or a name (ref << 1 | 1) when the vocabulary has no code for it; 0 is none.
using Val = uint32_t;
enum : uint8_t { T_LABEL = 0, T_STANDARD = 1, T_ENTITY = 2 };  // a name's type byte: 2 + the entity type's code for an entity
// fl: 1 approx, 2 delta, 4 has term; term: the lexicon's word that named the attribute, when it is not the attribute's name
struct Qt { uint32_t unit = 0; Val about = 0, stat = 0, term = 0; uint8_t cmp = 0, fl = 0; int64_t m = 0; int e = 0; };
struct Rl { Val pred = 0, mod = 0, neg = 0; uint8_t rev = 0, match = 0, w = 100; uint32_t s = 0, o = 0; };   // match: bits of kMatch
struct Sc { uint8_t dim = 0, qual = 0; Val v = 0; };  // qual: a cohort the statement qualifies ("returning users": users, qualified)
struct Ac { uint32_t name = 0; Val role = 0; };
struct Bg { Val kind = 0, metric = 0, stat = 0; int32_t margin = -1; int32_t qi = -1; };  // margin: percent × 100; qi: its figure
struct Td { std::vector<Val> opts, affects; Val fid = 0, basis = 0, inter = 0; };
struct Ev { Val kind = 0, claim = 0; uint32_t name = 0; };  // name: ref + 1, 0 none
enum : uint8_t { FL_REVIEW = 1, FL_UPD = 2, FL_SKNEG = 4 };  // flags; touch bits are kept apart
struct St {
  uint8_t sec = 1, flags = 0, touch = 0, conf = 80;  // sec: 0 removed, 1 claim, 2 decision, 3 caveat; touch: bits of kMatch
  Val mod = 0, neg = 0, status = 0, gate = 0;
  uint32_t vf = 0;                          // the date it is valid from: name ref + 1, 0 when it is its version's
  std::vector<uint32_t> ents;               // names, sorted by key
  std::vector<std::pair<int64_t, int>> nums;  // the numbers its wording states, as written, in order
  std::vector<Qt> q;
  std::vector<Rl> r;
  std::vector<Sc> sc;
  std::vector<Ac> ac;
  std::vector<uint32_t> stds;
  bool hb = false, ht = false, he = false;
  Bg b; Td t; Ev ev;
};
const char* const kSecs[4] = {"removed", "claim", "decision", "caveat"};
const char* const kCmpStr[5] = {"=", "<=", ">=", "<", ">"};
const char* const kMatch[3] = {"model_version", "prefix", "hardware"};
const char* const kDims[9] = {"time_window", "region", "environment", "population", "condition", "client", "phase", "regime", "bottleneck"};
enum : uint8_t { D_TIME, D_REGION, D_ENV, D_POP, D_COND, D_CLIENT, D_PHASE, D_REGIME, D_BOUND };
uint8_t match_bits(const std::vector<std::string>& v) {
  uint8_t b = 0;
  for (auto& x : v) for (int i = 0; i < 3; i++) if (x == kMatch[i]) b |= (uint8_t)(1 << i);
  return b;
}
std::vector<std::string> match_list(uint8_t b) {
  std::vector<std::string> v;
  for (int i = 0; i < 3; i++) if (b >> i & 1) v.push_back(kMatch[i]);
  return v;
}

// The typed fields as bytes. name(o, ref) writes a name: its key (identity) or its index (the wire).
template <class N> void put_val(rec::Out& o, Val v, N&& name) {
  if (v & 1) { o.u(1); name(o, v >> 1); } else o.u(v);  // a code c is written as 2c: 1 marks a name
}
template <class N> void put_st(rec::Out& o, const St& s, N&& name) {
  // head: sec (2) | has mod (1) | has neg (1) | status not active (1) | conf not 80 (1) | has flags (1) | has extra (1)
  const bool ex = s.gate || s.vf || !s.sc.empty() || !s.ac.empty() || !s.stds.empty() || s.hb || s.ht || s.he;
  o.b += (char)(s.sec | (s.mod ? 4 : 0) | (s.neg ? 8 : 0) | (s.status ? 16 : 0) | (s.conf != 80 ? 32 : 0) | (s.flags || s.touch ? 64 : 0) | (ex ? 128 : 0));
  if (s.mod) put_val(o, s.mod, name);
  if (s.neg) put_val(o, s.neg, name);
  if (s.status) put_val(o, s.status, name);
  if (s.conf != 80) o.b += (char)s.conf;
  if (s.flags || s.touch) o.b += (char)(s.flags | s.touch << 4);
  o.u(s.ents.size() | s.q.size() << 4 | s.r.size() << 7);  // fewer than 16 entities, 8 figures, 4 relations
  for (uint32_t e : s.ents) name(o, e);
  const size_t nn = std::min(s.nums.size(), kMaxNums);
  o.u(nn);
  for (size_t i = 0; i < nn; i++) { o.z(s.nums[i].first); o.z(s.nums[i].second); }
  for (auto& q : s.q) {
    o.u(q.unit); o.b += (char)(q.cmp | (q.fl | (q.term ? 4 : 0)) << 4);
    put_val(o, q.about, name); put_val(o, q.stat, name);
    if (q.term) put_val(o, q.term, name);
    o.z(q.m); o.z(q.e);
  }
  for (auto& r : s.r) {
    put_val(o, r.pred, name); put_val(o, r.mod, name); put_val(o, r.neg, name);
    o.b += (char)(r.rev | r.match << 1); o.b += (char)r.w;
    name(o, r.s); name(o, r.o);
  }
  if (!ex) return;
  o.b += (char)((s.gate ? 1 : 0) | (s.vf ? 2 : 0) | (!s.sc.empty() ? 4 : 0) | (!s.ac.empty() ? 8 : 0) | (!s.stds.empty() ? 16 : 0) | (s.hb ? 32 : 0) | (s.ht ? 64 : 0) | (s.he ? 128 : 0));
  if (s.gate) put_val(o, s.gate, name);
  if (s.vf) name(o, s.vf - 1);
  if (!s.sc.empty()) { const size_t n = std::min(s.sc.size(), kMaxList); o.u(n); for (size_t i = 0; i < n; i++) { o.b += (char)(s.sc[i].dim | s.sc[i].qual << 4); put_val(o, s.sc[i].v, name); } }
  if (!s.ac.empty()) { const size_t n = std::min(s.ac.size(), kMaxList); o.u(n); for (size_t i = 0; i < n; i++) { name(o, s.ac[i].name); put_val(o, s.ac[i].role, name); } }
  if (!s.stds.empty()) { const size_t n = std::min(s.stds.size(), kMaxList); o.u(n); for (size_t i = 0; i < n; i++) name(o, s.stds[i]); }
  if (s.hb) { put_val(o, s.b.kind, name); put_val(o, s.b.metric, name); put_val(o, s.b.stat, name); o.z(s.b.margin); o.z(s.b.qi); }
  if (s.ht) {
    const size_t no = std::min(s.t.opts.size(), kMaxOpts), na = std::min(s.t.affects.size(), kMaxOpts);
    o.u(no); for (size_t i = 0; i < no; i++) put_val(o, s.t.opts[i], name);
    o.u(na); for (size_t i = 0; i < na; i++) put_val(o, s.t.affects[i], name);
    put_val(o, s.t.fid, name); put_val(o, s.t.basis, name); put_val(o, s.t.inter, name);
  }
  if (s.he) { put_val(o, s.ev.kind, name); put_val(o, s.ev.claim, name); o.u(s.ev.name); if (s.ev.name) name(o, s.ev.name - 1); }
}
// Reads put_st's bytes (names as indices or slots); false when they do not read.
bool get_st(rec::In& in, St& s) {
  s = St();
  auto val = [&]() -> Val { const uint64_t c = in.u(); if (c == 1) return (Val)(in.u() << 1 | 1); return (Val)c; };
  const uint8_t h = in.byte();
  s.sec = h & 3;
  if (h & 4) s.mod = val();
  if (h & 8) s.neg = val();
  if (h & 16) s.status = val();
  if (h & 32) s.conf = in.byte();
  if (h & 64) { const uint8_t f = in.byte(); s.flags = f & 15; s.touch = f >> 4; }
  const uint64_t c = in.u();
  const size_t ne = c & 15, nq = (c >> 4) & 7, nr = (c >> 7) & 3;
  for (size_t i = 0; i < ne && in.ok; i++) s.ents.push_back((uint32_t)in.u());
  const uint64_t nn = in.u();
  if (nn > kMaxNums) return in.ok = false;
  for (uint64_t i = 0; i < nn && in.ok; i++) { const int64_t m = in.z(); const int e = (int)in.z(); s.nums.push_back({m, e}); }
  for (size_t i = 0; i < nq && in.ok; i++) {
    Qt q;
    q.unit = (uint32_t)in.u();
    const uint8_t b = in.byte();
    q.cmp = b & 15; q.fl = (b >> 4) & 3;
    q.about = val(); q.stat = val();
    if (b & 64) q.term = val();
    q.m = in.z(); q.e = (int)in.z();
    s.q.push_back(q);
  }
  for (size_t i = 0; i < nr && in.ok; i++) {
    Rl r;
    r.pred = val(); r.mod = val(); r.neg = val();
    const uint8_t b = in.byte();
    r.rev = b & 1; r.match = b >> 1; r.w = in.byte();
    r.s = (uint32_t)in.u(); r.o = (uint32_t)in.u();
    s.r.push_back(r);
  }
  if (h & 128) {
    const uint8_t x = in.byte();
    if (x & 1) s.gate = val();
    if (x & 2) s.vf = (uint32_t)in.u() + 1;
    if (x & 4) { const uint64_t n = in.u(); if (n > kMaxList) return in.ok = false; for (uint64_t i = 0; i < n && in.ok; i++) { Sc y; const uint8_t b = in.byte(); y.dim = b & 15; y.qual = b >> 4; y.v = val(); s.sc.push_back(y); } }
    if (x & 8) { const uint64_t n = in.u(); if (n > kMaxList) return in.ok = false; for (uint64_t i = 0; i < n && in.ok; i++) { Ac a; a.name = (uint32_t)in.u(); a.role = val(); s.ac.push_back(a); } }
    if (x & 16) { const uint64_t n = in.u(); if (n > kMaxList) return in.ok = false; for (uint64_t i = 0; i < n && in.ok; i++) s.stds.push_back((uint32_t)in.u()); }
    if (x & 32) { s.hb = true; s.b.kind = val(); s.b.metric = val(); s.b.stat = val(); s.b.margin = (int32_t)in.z(); s.b.qi = (int32_t)in.z(); }
    if (x & 64) {
      s.ht = true;
      uint64_t n = in.u();
      if (n > kMaxOpts) return in.ok = false;
      for (uint64_t i = 0; i < n && in.ok; i++) s.t.opts.push_back(val());
      n = in.u();
      if (n > kMaxOpts) return in.ok = false;
      for (uint64_t i = 0; i < n && in.ok; i++) s.t.affects.push_back(val());
      s.t.fid = val(); s.t.basis = val(); s.t.inter = val();
    }
    if (x & 128) { s.he = true; s.ev.kind = val(); s.ev.claim = val(); const uint64_t n = in.u(); if (n) s.ev.name = (uint32_t)in.u() + 1; }
  }
  return in.ok;
}
// Every name a statement refers to (refs), each once per place.
template <class F> void each_name(const St& s, F&& f) {
  auto v = [&](Val x) { if (x & 1) f(x >> 1); };
  v(s.mod); v(s.neg); v(s.status); v(s.gate);
  if (s.vf) f(s.vf - 1);
  for (uint32_t e : s.ents) f(e);
  for (auto& q : s.q) { v(q.about); v(q.stat); v(q.term); }
  for (auto& r : s.r) { v(r.pred); v(r.mod); v(r.neg); f(r.s); f(r.o); }
  for (auto& x : s.sc) v(x.v);
  for (auto& a : s.ac) { f(a.name); v(a.role); }
  for (uint32_t x : s.stds) f(x);
  if (s.hb) { v(s.b.kind); v(s.b.metric); v(s.b.stat); }
  if (s.ht) { for (Val x : s.t.opts) v(x); for (Val x : s.t.affects) v(x); v(s.t.fid); v(s.t.basis); v(s.t.inter); }
  if (s.he) { v(s.ev.kind); v(s.ev.claim); if (s.ev.name) f(s.ev.name - 1); }
}
// The statement with each name ref mapped.
template <class F> St remap(const St& s0, F&& f) {
  St s = s0;
  auto v = [&](Val& x) { if (x & 1) x = (Val)(f(x >> 1) << 1 | 1); };
  v(s.mod); v(s.neg); v(s.status); v(s.gate);
  if (s.vf) s.vf = f(s.vf - 1) + 1;
  for (auto& e : s.ents) e = f(e);
  for (auto& q : s.q) { v(q.about); v(q.stat); v(q.term); }
  for (auto& r : s.r) { v(r.pred); v(r.mod); v(r.neg); r.s = f(r.s); r.o = f(r.o); }
  for (auto& x : s.sc) v(x.v);
  for (auto& a : s.ac) { a.name = f(a.name); v(a.role); }
  for (auto& x : s.stds) x = f(x);
  if (s.hb) { v(s.b.kind); v(s.b.metric); v(s.b.stat); }
  if (s.ht) { for (Val& x : s.t.opts) v(x); for (Val& x : s.t.affects) v(x); v(s.t.fid); v(s.t.basis); v(s.t.inter); }
  if (s.he) { v(s.ev.kind); v(s.ev.claim); if (s.ev.name) s.ev.name = f(s.ev.name - 1) + 1; }
  return s;
}
// A name's identity: an entity's canonical id (its name's words, abbreviations expanded), a label or a standard as written.
uint64_t name_key(const std::string& s, uint8_t type) {
  if (type >= T_ENTITY) { const std::string id = canon_id(s); return rec::fnv64(id.data(), id.size()); }
  const std::string k = std::string(1, (char)(type + 1)) + s;
  return rec::fnv64(k.data(), k.size());
}
// A fact's identity: every typed field, names by their keys.
template <class K> uint64_t st_key(const St& s, K&& key) {
  rec::Out o;
  put_st(o, s, [&](rec::Out& w, uint32_t ref) { const uint64_t k = key(ref); w.b.append((const char*)&k, 8); });
  return rec::fnv64(o.b.data(), o.b.size());
}
// What the reasoner compares as a statement's wording skeleton: every typed field but its numbers, its negation, its scope,
// its date and the readings that say it updates or touches something (those are compared on their own, as the reasoner does
// with the words of a skeleton). "No longer" is kept: it says a state ended (a retraction), not the same statement denied,
// as the words of a skeleton keep "longer".
template <class K> uint64_t skel_key(const St& s0, K&& key) {
  St s = s0;
  const Val ended = (Val)(vocab_code("no_longer") << 1);
  s.nums.clear(); s.sc.clear(); s.vf = 0; s.flags &= (uint8_t)~(FL_UPD | FL_SKNEG); s.touch = 0;
  if (s.neg != ended) s.neg = 0;
  for (auto& q : s.q) { q.m = 0; q.e = 0; }  // a figure's value is one of its numbers
  for (auto& r : s.r) if (r.neg != ended) r.neg = 0;
  const uint64_t h = st_key(s, key);
  return mix(h, s0.nums.size() + 7919);
}

// ---------------------------------------------------------------- statements as the analyzer gives them
// The names a statement refers to, as strings, while it is read.
struct NameTab {
  std::vector<std::pair<std::string, uint8_t>> v;
  std::unordered_map<uint64_t, uint32_t> at;
  uint32_t ref(const std::string& s, uint8_t type) {
    const uint64_t k = name_key(s, type);
    auto it = at.find(k);
    if (it != at.end()) return it->second;
    at.emplace(k, (uint32_t)v.size());
    v.push_back({s, type});
    return (uint32_t)v.size() - 1;
  }
};
Val val_of(const std::string& s, NameTab& n) {
  if (s.empty()) return 0;
  const uint32_t c = vocab_code(s);
  return c ? (Val)(c << 1) : (Val)(n.ref(s, T_LABEL) << 1 | 1);
}
// A statement's scope as typed items: dates, regions and clients are names; a population that is a free phrase keeps its
// cohort noun, qualified; a condition keeps the conditions of cached state it names, or that it states one.
void scope_items(const Scope& sc, NameTab& n, std::vector<Sc>& out) {
  auto items = [](const std::string& f) {
    std::vector<std::string> v;
    for (size_t a = 0; a < f.size();) { size_t e = f.find(", ", a); if (e == std::string::npos) e = f.size(); if (e > a) v.push_back(f.substr(a, e - a)); a = e + 2; }
    return v;
  };
  auto add = [&](uint8_t dim, Val v, uint8_t qual) {
    for (auto& x : out) if (x.dim == dim && x.v == v && x.qual == qual) return;
    out.push_back({dim, qual, v});
  };
  for (auto& x : items(sc.time)) add(D_TIME, (Val)(n.ref(x, T_LABEL) << 1 | 1), 0);
  for (auto& x : items(sc.region)) add(D_REGION, (Val)(n.ref(x, T_LABEL) << 1 | 1), 0);
  for (auto& x : items(sc.client)) add(D_CLIENT, (Val)(n.ref(x, T_LABEL) << 1 | 1), 0);
  for (auto& x : items(sc.env)) if (vocab_code(x)) add(D_ENV, vocab_code(x) << 1, 0);
  for (auto& x : items(sc.phase)) if (vocab_code(x)) add(D_PHASE, vocab_code(x) << 1, 0);
  for (auto& x : items(sc.regime)) if (vocab_code(x)) add(D_REGIME, vocab_code(x) << 1, 0);
  for (auto& x : items(sc.bottleneck)) if (vocab_code(x)) add(D_BOUND, vocab_code(x) << 1, 0);
  for (auto& x : items(sc.pop)) {
    if (vocab_code(x)) { add(D_POP, vocab_code(x) << 1, 0); continue; }
    const size_t sp = x.rfind(' ');
    const std::string noun = sp == std::string::npos ? x : x.substr(sp + 1);
    add(D_POP, (vocab_code(noun) ? vocab_code(noun) : vocab_code("users")) << 1, 1);
  }
  for (auto& x : items(sc.cond)) {
    const std::vector<std::string> t = touched_conditions(x);
    if (t.empty()) add(D_COND, vocab_code("condition") << 1, 0);
    for (auto& m : t) add(D_COND, vocab_code(m) << 1, 0);
  }
}
// A record's statements (analyze_impl's JSON, read), each as typed fields, with the span it was read at; statements counts
// every statement entry read. Statements that name nothing and state nothing typed are passed over: without their words they
// say nothing.
struct Read { St s; uint64_t off = 0, len = 0, line = 0; std::string id; };  // line: in the part, from 1
template <class F> void record_statements(const J& r, NameTab& n, uint64_t& statements, F&& each) {
  std::unordered_map<std::string, std::pair<std::string, uint8_t>> ents;  // id -> name, entity type code
  for (auto& e : r.at("entities").a)
    if (e.t == 'o' && named(e.at("name").s)) {
      const uint32_t tc = vocab_code(e.at("type").s);
      ents[e.at("id").s] = {e.at("name").s, (uint8_t)std::min<uint32_t>(253, T_ENTITY + (tc ? tc : vocab_code("unknown")))};
    }
  auto ent = [&](const std::string& id, const std::string& fallback, uint32_t& out) {
    auto it = ents.find(id);
    if (it != ents.end()) { out = n.ref(it->second.first, it->second.second); return true; }
    const std::string& nm = !fallback.empty() ? fallback : id;
    if (!named(nm)) return false;
    out = n.ref(nm, (uint8_t)(T_ENTITY + vocab_code("unknown")));
    return true;
  };
  // relationships by statement id (a statement's relation shares its id)
  std::unordered_map<std::string, std::vector<const J*>> rels;
  for (auto& x : r.at("relationships").a) if (x.t == 'o') rels[x.at("id").s].push_back(&x);
  static const char* const secs[4] = {"removed", "claims", "decisions", "caveats"};
  for (int sec = 0; sec < 4; sec++)
    for (auto& c : r.at(secs[sec]).a) {
      if (c.t != 'o') continue;
      statements++;
      Read rd;
      St& s = rd.s;
      s.sec = (uint8_t)sec;
      rd.id = c.at("id").s;
      const std::string& mod = c.at("modality").s;
      const char* dflt = sec == 2 ? "decided" : sec == 3 ? "caveat" : "observed";
      if (!mod.empty() && mod != dflt) s.mod = val_of(mod, n);
      if (c.at("polarity").s == "negative") s.neg = val_of(c.at("negation").s.empty() ? std::string("not") : c.at("negation").s, n);
      if (!c.at("status").s.empty() && c.at("status").s != "active") s.status = val_of(c.at("status").s, n);
      s.conf = (uint8_t)std::max(0.0, std::min(255.0, std::round(c.at("confidence").d * 100)));
      if (c.at("review_needed").t == 'b' && c.at("review_needed").d) s.flags |= FL_REVIEW;
      const std::string text = c.at("claim").s;
      const Scope scope = scope_of_json(c.at("scope"));
      // The readings of its words, as bits and numbers.
      const Skel k = skeleton(text, scope);
      if (k.neg) s.flags |= FL_SKNEG;
      if (update_words(text)) s.flags |= FL_UPD;
      s.touch = match_bits(touched_conditions(text));
      const std::string gw = gate_word(text);
      if (!gw.empty()) s.gate = val_of(gw, n);
      for (size_t a = 0; a < k.nums.size();) {
        size_t e = k.nums.find(',', a);
        if (e == std::string::npos) e = k.nums.size();
        int64_t m; int ex;
        if (s.nums.size() < kMaxNums && written_number(k.nums.substr(a, e - a), m, ex)) s.nums.push_back({m, ex});
        a = e + 1;
      }
      const J& ids = c.at("entity_ids");
      for (auto& t : ids.t == 'a' ? ids.a : c.at("tags").a) {
        uint32_t e;
        if (t.t != 's' || !ent(t.s, t.s, e)) continue;
        if (std::find(s.ents.begin(), s.ents.end(), e) == s.ents.end() && s.ents.size() < 15) s.ents.push_back(e);
      }
      for (auto& x : c.at("quantities").a) {
        if (x.t != 'o' || s.q.size() >= 7) continue;
        Qt q;
        q.unit = unit_code(x.at("unit").s);
        const std::string& cm = x.at("comparator").s;
        for (uint8_t i = 0; i < 5; i++) if (cm == kCmpStr[i]) q.cmp = i;
        q.about = val_of(x.at("about").s, n);
        q.stat = val_of(x.at("stat").s, n);
        {  // the lexicon's word that named the attribute, nearest the figure (a closed term: the vocabulary has a code for each)
          const std::string lo = lower(text), qt = lower(x.at("text").s);
          const size_t at = qt.empty() ? std::string::npos : lo.find(qt);
          std::string term;
          if (attribute_near(lo, at == std::string::npos ? 0 : at, &term) == x.at("about").s && !term.empty() && term != x.at("about").s) {
            const uint32_t c = vocab_code(term);
            if (c) q.term = (Val)(c << 1);
          }
        }
        q.fl = (uint8_t)((x.at("approx").t == 'b' && x.at("approx").d ? 1 : 0) | (x.at("delta").t == 'b' && x.at("delta").d ? 2 : 0));
        decimal(x.at("value").d, q.m, q.e);
        s.q.push_back(q);
      }
      for (const J* xp : rels[rd.id]) {
        const J& x = *xp;
        Rl rl;
        if (s.r.size() >= 3 || !ent(x.at("subject_id").s, x.at("subject").s, rl.s) || !ent(x.at("object_id").s, x.at("object").s, rl.o)) continue;
        rl.pred = val_of(x.at("predicate").s, n);
        if (!x.at("modality").s.empty() && x.at("modality").s != "observed") rl.mod = val_of(x.at("modality").s, n);
        if (x.at("polarity").s == "negative") rl.neg = val_of(x.at("negation").s.empty() ? std::string("not") : x.at("negation").s, n);
        rl.rev = x.at("direction").s == "reverse";
        rl.w = (uint8_t)std::max(0.0, std::min(255.0, std::round((x.at("weight").t == 'd' ? x.at("weight").d : 1.0) * 100)));
        std::vector<std::string> m;
        for (auto& y : x.at("match").a) m.push_back(y.s);
        rl.match = match_bits(m);
        s.r.push_back(rl);
      }
      scope_items(scope, n, s.sc);
      if (s.sc.size() > kMaxList) s.sc.resize(kMaxList);
      for (auto& x : c.at("actors").a) {
        uint32_t e;
        if (s.ac.size() >= kMaxList || x.t != 'o' || !ent(x.at("id").s, x.at("name").s, e)) continue;
        s.ac.push_back({e, val_of(x.at("role").s, n)});
      }
      for (auto& x : c.at("standards").a) if (s.stds.size() < kMaxList && x.t == 's' && !x.s.empty()) s.stds.push_back(n.ref(x.s, T_STANDARD));
      if (c.at("budget").t == 'o') {
        const J& b = c.at("budget");
        s.hb = true;
        s.b.kind = val_of(b.at("kind").s, n); s.b.metric = val_of(b.at("metric").s, n); s.b.stat = val_of(b.at("stat").s, n);
        if (b.at("margin_pct").t == 'd') s.b.margin = (int32_t)std::round(b.at("margin_pct").d * 100);
        const std::string& bq = b.at("quantity").s;
        const J& qs = c.at("quantities");
        for (size_t i = 0; i < qs.a.size() && i < s.q.size(); i++) if (qs.a[i].at("text").s == bq) { s.b.qi = (int32_t)i; break; }
      }
      if (c.at("tradeoff").t == 'o') {
        const J& t = c.at("tradeoff");
        s.ht = true;
        for (auto& x : t.at("optimizations").a) if (s.t.opts.size() < kMaxOpts) s.t.opts.push_back(val_of(x.s, n));
        for (auto& x : t.at("affects").a) if (s.t.affects.size() < kMaxOpts) s.t.affects.push_back(val_of(x.s, n));
        s.t.fid = val_of(t.at("fidelity_impact").s, n); s.t.basis = val_of(t.at("fidelity_basis").s, n); s.t.inter = val_of(t.at("interaction").s, n);
      }
      if (c.at("evidence").t == 'o') {
        const J& x = c.at("evidence");
        s.he = true;
        s.ev.kind = val_of(x.at("kind").s, n); s.ev.claim = val_of(x.at("claim").s, n);
        if (!x.at("name").s.empty()) s.ev.name = n.ref(x.at("name").s, T_LABEL) + 1;
      }
      if (!c.at("valid_from").s.empty() && c.at("valid_from").s != r.at("source").at("applies").s) s.vf = n.ref(c.at("valid_from").s, T_LABEL) + 1;
      // Entities in key order, so a statement's set of entities is one fact however it lists them.
      std::sort(s.ents.begin(), s.ents.end(), [&](uint32_t a, uint32_t b) { return name_key(n.v[a].first, n.v[a].second) < name_key(n.v[b].first, n.v[b].second); });
      if (s.ents.empty() && s.q.empty() && s.r.empty() && s.ac.empty() && s.stds.empty() && !s.hb && !s.ht && !s.he) continue;
      const J& pv = c.at("provenance");
      rd.off = (uint64_t)pv.at("offset").d; rd.len = (uint64_t)pv.at("length").d;
      rd.line = pv.at("line").t == 'd' && pv.at("line").d >= 1 ? (uint64_t)pv.at("line").d : 0;
      each(rd);
    }
}

// floor: the highest count the table let go when it was full (0: it let none go). left: the highest support of a fact the
// program left out to stay within its budget, in this program or one it continues (0: every fact the table held is in it).
struct Totals { uint64_t bytes = 0, docs = 0, parts = 0, stmts = 0, observed = 0, floor = 0, left = 0, analyzer = 0, part_size = 0, versions = 0; };

// ---------------------------------------------------------------- the program as read
struct Wit { uint32_t first = 0, last = 0; };  // versions
struct PFact {
  St s;
  uint64_t key = 0;
  uint8_t amp = 0;
  uint32_t src = 0, off = 0, len = 0, line = 0;  // line: in its source part, from 1 (0: not known)
  std::vector<Wit> wit;
};
struct PVer { uint32_t doc = 0; uint64_t seq = 0; int64_t time = 0; uint32_t applies = 0, ctx = 0, ws = 0; uint32_t kind = 0; };  // names + 1
struct PDoc { std::string key; uint32_t latest = 0; };  // key: 8 bytes
struct PSrc { std::string sha1; uint32_t ver = 0; uint64_t base = 0, base_line = 1; };  // base, base_line: where the part starts in its document
struct Program {
  Totals t;
  std::string chain, prev, digest, signer;  // 32 raw bytes each (signer empty when unsigned)
  std::vector<std::string> names;
  std::vector<uint8_t> types;
  std::vector<PFact> facts;
  std::vector<PSrc> srcs;
  std::vector<PVer> vers;
  std::vector<PDoc> docs;
  size_t wire = 0, body = 0;
  std::unordered_map<std::string, uint32_t> by_id;  // entity id (canonical, from its name) -> index
  std::vector<std::vector<uint32_t>> facts_of;      // name -> facts naming it as an entity, a relation's end or an actor
  std::unordered_map<uint64_t, uint32_t> by_key;    // fact identity -> index
  bool entity(uint32_t i) const { return i < types.size() && types[i] >= T_ENTITY; }
  std::string type_of(uint32_t i) const { return entity(i) ? vocab(types[i] - T_ENTITY) : types[i] == T_STANDARD ? "standard" : "label"; }
  uint64_t name_key_of(uint32_t i) const { return name_key(names[i], types[i]); }
  void index() {
    by_id.clear(); by_key.clear();
    facts_of.assign(names.size(), {});
    for (uint32_t i = 0; i < names.size(); i++) if (entity(i)) by_id.emplace(canon_id(names[i]), i);
    for (uint32_t f = 0; f < facts.size(); f++) {
      std::vector<uint32_t> es(facts[f].s.ents);
      for (auto& r : facts[f].s.r) { es.push_back(r.s); es.push_back(r.o); }
      for (auto& a : facts[f].s.ac) es.push_back(a.name);
      std::sort(es.begin(), es.end());
      es.erase(std::unique(es.begin(), es.end()), es.end());
      for (uint32_t e : es) if (e < facts_of.size()) facts_of[e].push_back(f);
      by_key.emplace(facts[f].key, f);
    }
  }
  uint64_t key(const St& s) const { return st_key(s, [&](uint32_t r) { return name_key_of(r); }); }
  // A version's display: the document's key as hex ("doc:" and 16 hex digits).
  std::string doc_ref(uint32_t d) const { return "doc:" + hexs(docs[d].key); }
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
  if (!is_sketch(w)) { why = "not a meaning program of this version (want format " + std::to_string(kVersion) + ", profile 3)"; return false; }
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
  p.t.analyzer = b.u(); p.t.part_size = b.u(); p.t.versions = b.u();
  const uint64_t nf = b.u(), nn = b.u(), ns = b.u(), nv = b.u(), nd = b.u();
  if (!b.ok || b.i + 64 > body.size() || nf > body.size() || nn > body.size() || ns > body.size() || nv > body.size() || nd > body.size()) { why = "bad totals"; return false; }
  p.chain = body.substr(b.i, 32); p.prev = body.substr(b.i + 32, 32); b.i += 64;
  std::string col[11];
  for (auto& c : col) { c = b.bytes(); if (!b.ok) { why = "bad column"; return false; } }
  if (b.i != body.size()) { why = "trailing body bytes"; return false; }
  if (nn != col[1].size() || nf != col[3].size() || ns * 20 != col[7].size() || nd * 8 > col[9].size()) { why = "column sizes disagree"; return false; }
  for (size_t a = 0, k = 0; k < nn; k++) {
    const size_t z = col[0].find('\0', a);
    if (z == std::string::npos) { why = "bad names"; return false; }
    p.names.push_back(col[0].substr(a, z - a));
    a = z + 1;
  }
  p.types.assign(col[1].begin(), col[1].end());
  // documents and versions first: facts refer to them
  rec::In dc(col[9]);
  for (uint64_t i = 0; i < nd; i++) {
    PDoc d;
    if (dc.i + 8 > col[9].size()) { why = "bad documents"; return false; }
    d.key = col[9].substr(dc.i, 8); dc.i += 8;
    d.latest = (uint32_t)dc.u();
    p.docs.push_back(d);
  }
  rec::In vc(col[8]);
  uint64_t seq = 0;
  int64_t time = 0;
  for (uint64_t i = 0; i < nv; i++) {
    PVer v;
    v.doc = (uint32_t)vc.u(); seq += vc.u(); v.seq = seq; time += vc.z(); v.time = time;
    v.applies = (uint32_t)vc.u(); v.ctx = (uint32_t)vc.u(); v.ws = (uint32_t)vc.u(); v.kind = (uint32_t)vc.u();
    if (v.doc >= nd || v.applies > nn || v.ctx > nn || v.ws > nn) { why = "bad version"; return false; }
    p.vers.push_back(v);
  }
  for (auto& d : p.docs) if (d.latest >= nv) { why = "bad document version"; return false; }
  rec::In sc(col[6]);
  for (uint64_t i = 0; i < ns; i++) {
    PSrc s;
    s.sha1 = col[7].substr(20 * i, 20);
    s.ver = (uint32_t)sc.u(); s.base = sc.u(); s.base_line = sc.u();
    if (s.ver >= nv) { why = "bad source"; return false; }
    p.srcs.push_back(s);
  }
  rec::In fc(col[2]), pc(col[4]), wc(col[5]);
  int64_t prev_src = 0;
  p.facts.resize(nf);
  for (size_t f = 0; f < nf; f++) {
    PFact& x = p.facts[f];
    if (!get_st(fc, x.s)) { why = "bad fact"; return false; }
    bool ok = true;
    each_name(x.s, [&](uint32_t r) { ok = ok && r < nn; });
    if (!ok) { why = "name index out of range"; return false; }
    x.amp = (uint8_t)col[3][f];
    const int64_t s = prev_src + pc.z();
    prev_src = s;
    if (s < 0 || (uint64_t)s >= ns) { why = "source index out of range"; return false; }
    x.src = (uint32_t)s; x.off = (uint32_t)pc.u(); x.len = (uint32_t)pc.u(); x.line = (uint32_t)pc.u();
    const uint64_t nw = wc.u();
    for (uint64_t k = 0; k < nw && k < 8; k++) {
      Wit t;
      t.first = (uint32_t)wc.u(); t.last = t.first + (uint32_t)wc.u();
      if (t.first >= nv || t.last >= nv) { why = "witness out of range"; return false; }
      x.wit.push_back(t);
    }
  }
  if (!fc.ok || !pc.ok || !wc.ok || !vc.ok || !sc.ok || !dc.ok || fc.i != col[2].size() || pc.i != col[4].size() || wc.i != col[5].size() || vc.i != col[8].size() ||
      sc.i != col[6].size() || dc.i != col[9].size()) { why = "bad columns"; return false; }
  for (auto& x : p.facts) x.key = p.key(x.s);
  p.index();
  return true;
}

// ---------------------------------------------------------------- the writer: a bounded table of facts
struct Options {
  uint64_t ratio = 1000;            // the program's bytes are at most the text's bytes / ratio
  uint64_t min_bytes = 4096;        // but may be this many for a smaller text (1/1000 of 4 MB)
  size_t track_min = 1 << 16;       // the facts the table holds at least
  size_t track_max = 1 << 20;       // and at most (about 150 bytes each, twice that while it fills)
  uint64_t bytes_per_track = 2000;  // and one per this many bytes of text read, between the two
  uint64_t part_size = 64 << 10;    // the parts the text was cut into
};

class Sketch {
 public:
  explicit Sketch(const Options& o = Options()) : o_(o) { chain_.assign(32, '\0'); prev_.assign(32, '\0'); }

  // Continues from a program written before: its facts, names, versions and sources, its totals and chain; the next program
  // names it as its previous.
  bool load(const std::string& wire, std::string& why) {
    Program p;
    if (!read(wire, p, why)) return false;
    *this = Sketch(o_);
    t_ = p.t; chain_ = p.chain; prev_ = p.digest;
    add(p, nullptr, false, 0);
    return true;
  }
  // Another program's facts added to these (a branch merged, a program imported): supports add up, and the totals; the
  // ingest chain becomes the SHA-256 of both chains. base: the program both grew from (a branch's fork point), or empty: only
  // what the other program read since then is added (its supports and totals less the base's; its versions after the base's
  // are numbered after these).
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
    for (auto& x : b.facts) had[x.key] += count_of(x.amp);
    add(p, had.empty() ? nullptr : &had, true, b.t.versions);
    return true;
  }

  // The time the next documents are put at (seconds; 0: midnight UTC of the date each says it applies from, or 0).
  void set_time(int64_t t) { time_ = t; }
  // One analysed part of a document (src/stream.cpp): its first part starts the document's new version.
  void add_part(const stream::Part& p) {
    t_.bytes += p.text.size();
    t_.parts++;
    const std::string sha1 = unhex(rec::sha1_hex(p.text));
    chain_ = crypto::sha256(chain_ + sha1);
    if (p.index == 0 || cur_ver_ == UINT32_MAX) begin_version(p.ref);
    Parser ps(p.record);
    const J r = ps.all();
    if (!ps.ok || r.t != 'o') return;
    Ver& v = vers_[cur_ver_];
    const J& src = r.at("source");
    NameTab n;
    if (!v.applies && !src.at("applies").s.empty()) {
      v.applies = slot(src.at("applies").s, T_LABEL) + 1;
      if (!time_) v.time = day_of(src.at("applies").s) * 86400L;
    }
    const J& cx = src.at("context");
    if (!v.ctx && cx.at("name").t == 's' && !cx.at("name").s.empty() && cx.at("name").s != "default") v.ctx = slot(cx.at("name").s, T_LABEL) + 1;
    if (!v.kind && cx.at("kind").t == 's') v.kind = vocab_code(cx.at("kind").s);
    if (!v.ws && src.at("workspace").t == 's' && !src.at("workspace").s.empty()) v.ws = slot(src.at("workspace").s, T_LABEL) + 1;
    uint32_t sidx = UINT32_MAX;
    record_statements(r, n, t_.stmts, [&](const Read& rd) {
      if (sidx == UINT32_MAX) sidx = src_slot(sha1, cur_ver_, p.base_offset, p.base_line);
      std::vector<uint32_t> map(n.v.size(), UINT32_MAX);
      const St s = remap(rd.s, [&](uint32_t ref) { if (map[ref] == UINT32_MAX) map[ref] = slot(n.v[ref].first, n.v[ref].second); return map[ref]; });
      observe(s, sidx, (uint32_t)rd.off, (uint32_t)rd.len, (uint32_t)rd.line);
    });
    if (facts_.size() >= 2 * cap() || live() > 8 * cap()) prune(cap());
  }
  void add_doc() { t_.docs++; }

  // The program: the best supported facts within the text's bytes / ratio. seed: an Ed25519 seed (32 raw bytes) to sign
  // it with, or empty.
  std::string write(const std::string& seed = "") {
    // Best supported first, by the support the program can hold (its amplitude byte). Facts of equal support read the same
    // once written, so among them the cheapest go first: those whose source is already in, then the smallest.
    std::vector<uint32_t> all(facts_.size());
    for (uint32_t i = 0; i < all.size(); i++) all[i] = i;
    auto amp = [&](uint32_t i) { return amp_of(facts_[i].n - facts_[i].err); };
    std::sort(all.begin(), all.end(), [&](uint32_t a, uint32_t b) { const uint8_t x = amp(a), y = amp(b); return x != y ? x > y : facts_[a].key < facts_[b].key; });
    std::vector<uint32_t> order;
    order.reserve(all.size());
    std::vector<char> sin(srcs_.size(), 0);
    std::vector<std::pair<size_t, uint32_t>> grp;
    for (size_t g = 0; g < all.size();) {
      size_t h = g;
      while (h < all.size() && amp(all[h]) == amp(all[g])) h++;
      grp.clear();
      for (size_t i = g; i < h; i++) { const Fact& f = facts_[all[i]]; grp.push_back({(sin[f.src] ? 0 : 64) + f.body.size(), all[i]}); }
      std::stable_sort(grp.begin(), grp.end(), [](auto& a, auto& b) { return a.first < b.first; });
      for (auto& x : grp) { order.push_back(x.second); sin[facts_[x.second].src] = 1; }
      g = h;
    }
    const uint64_t budget = this->budget();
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
    size_t k = std::min(hi - 1, (size_t)std::max<uint64_t>(1, budget / 12));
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
  struct WitS { uint32_t doc = 0, first = 0, last = 0; };
  struct Fact {
    uint64_t key = 0, n = 0, err = 0;
    std::string body;  // put_st with name slots
    uint32_t src = 0, off = 0, len = 0, line = 0;
    uint8_t nw = 0;
    WitS w[2];
  };
  struct Name { std::string s; uint8_t type = 0; uint64_t key = 0; bool used = false; };
  struct Src { std::string sha1; uint32_t ver = 0; uint64_t base = 0, base_line = 1; bool used = false; };
  struct Ver { uint32_t doc = 0; uint64_t seq = 0; int64_t time = 0; uint32_t applies = 0, ctx = 0, ws = 0, kind = 0; bool used = false; };  // names + 1
  struct Doc { std::string key; uint32_t latest = UINT32_MAX; bool used = false; };

  size_t live() const { return names_.size() - name_free_.size() + srcs_.size() - src_free_.size() + vers_.size() - ver_free_.size() + docs_.size() - doc_free_.size(); }
  size_t cap() const {
    const uint64_t c = t_.bytes / (o_.bytes_per_track ? o_.bytes_per_track : 1);
    return (size_t)std::min<uint64_t>(o_.track_max, std::max<uint64_t>(o_.track_min, c));  // track_max is a ceiling
  }
  template <class T> static uint32_t take(std::vector<T>& v, std::vector<uint32_t>& free) {
    uint32_t s;
    if (!free.empty()) { s = free.back(); free.pop_back(); v[s] = T(); } else { s = (uint32_t)v.size(); v.emplace_back(); }
    v[s].used = true;
    return s;
  }
  uint32_t slot(const std::string& s, uint8_t type) {
    const uint64_t k = name_key(s, type);
    auto it = name_idx_.find(k);
    if (it != name_idx_.end()) return it->second;
    const uint32_t i = take(names_, name_free_);
    names_[i].s = s; names_[i].type = type; names_[i].key = k;
    name_idx_.emplace(k, i);
    return i;
  }
  uint32_t doc_slot(const std::string& key) {
    auto it = doc_idx_.find(key);
    if (it != doc_idx_.end()) return it->second;
    const uint32_t i = take(docs_, doc_free_);
    docs_[i].key = key;
    doc_idx_.emplace(key, i);
    return i;
  }
  uint32_t src_slot(const std::string& sha1, uint32_t ver, uint64_t base, uint64_t base_line) {
    const std::string k = sha1 + std::string((const char*)&ver, 4);
    auto it = src_idx_.find(k);
    if (it != src_idx_.end()) return it->second;
    const uint32_t i = take(srcs_, src_free_);
    srcs_[i].sha1 = sha1; srcs_[i].ver = ver; srcs_[i].base = base; srcs_[i].base_line = base_line;
    src_idx_.emplace(k, i);
    return i;
  }
  void begin_version(const std::string& ref) {
    const std::string h = unhex(rec::sha1_hex(ref)).substr(0, 8);
    const uint32_t d = doc_slot(h);
    const uint32_t v = take(vers_, ver_free_);
    vers_[v].doc = d; vers_[v].seq = ++t_.versions; vers_[v].time = time_;
    docs_[d].latest = v;
    cur_ver_ = v;
  }
  uint64_t key_of(const St& s) const { return st_key(s, [&](uint32_t r) { return names_[r].key; }); }

  void observe(const St& s, uint32_t src, uint32_t off, uint32_t len, uint32_t line) {
    t_.observed++;
    const uint64_t h = key_of(s);
    const uint32_t doc = vers_[cur_ver_].doc;
    auto it = idx_.find(h);
    if (it != idx_.end()) {
      Fact& f = facts_[it->second];
      f.n++;
      witness(f, doc, cur_ver_);
      return;
    }
    Fact f;
    f.key = h;
    rec::Out o;
    put_st(o, s, [](rec::Out& w, uint32_t r) { w.u(r); });
    f.body = std::move(o.b);
    f.src = src; f.off = off; f.len = len; f.line = line;
    f.n = t_.floor + 1; f.err = t_.floor;
    witness(f, doc, cur_ver_);
    idx_.emplace(h, (uint32_t)facts_.size());
    facts_.push_back(std::move(f));
  }
  void witness(Fact& f, uint32_t doc, uint32_t ver) {
    for (int i = 0; i < f.nw; i++)
      if (f.w[i].doc == doc) { if (vers_[ver].seq > vers_[f.w[i].last].seq) f.w[i].last = ver; if (vers_[ver].seq < vers_[f.w[i].first].seq) f.w[i].first = ver; return; }
    if (f.nw < 2) f.w[f.nw++] = {doc, ver, ver};
  }
  // A program's facts added; `had`: supports to take off each (by key) first, facts left with none skipped. merging: the
  // program's versions after base_versions (the versions both held at a branch's fork point; 0: none) are numbered after
  // these, so every version keeps a sequence number of its own.
  void add(const Program& p, const std::unordered_map<uint64_t, uint64_t>* had, bool merging, uint64_t base_versions) {
    std::vector<uint32_t> nslot(p.names.size()), dslot(p.docs.size()), vslot(p.vers.size()), sslot(p.srcs.size());
    for (size_t i = 0; i < p.names.size(); i++) nslot[i] = slot(p.names[i], p.types[i]);
    for (size_t i = 0; i < p.docs.size(); i++) dslot[i] = doc_slot(p.docs[i].key);
    std::map<std::pair<uint32_t, uint64_t>, uint32_t> have;  // (doc, seq) -> version
    for (uint32_t i = 0; i < vers_.size(); i++) if (vers_[i].used) have[{vers_[i].doc, vers_[i].seq}] = i;
    std::vector<uint32_t> order(p.vers.size());
    for (uint32_t i = 0; i < order.size(); i++) order[i] = i;
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return p.vers[a].seq < p.vers[b].seq; });
    for (uint32_t i : order) {
      const PVer& x = p.vers[i];
      const bool renumber = merging && x.seq > base_versions;
      auto h = renumber ? have.end() : have.find({dslot[x.doc], x.seq});
      if (h != have.end()) { vslot[i] = h->second; continue; }
      const uint32_t v = take(vers_, ver_free_);
      Ver& y = vers_[v];
      y.doc = dslot[x.doc]; y.seq = renumber ? ++t_.versions : x.seq; y.time = x.time;
      y.applies = x.applies ? nslot[x.applies - 1] + 1 : 0; y.ctx = x.ctx ? nslot[x.ctx - 1] + 1 : 0; y.ws = x.ws ? nslot[x.ws - 1] + 1 : 0; y.kind = x.kind;
      t_.versions = std::max(t_.versions, y.seq);
      vslot[i] = v;
      have[{y.doc, y.seq}] = v;
    }
    for (size_t i = 0; i < p.docs.size(); i++) {
      Doc& d = docs_[dslot[i]];
      const uint32_t v = vslot[p.docs[i].latest];
      if (d.latest == UINT32_MAX || vers_[v].seq > vers_[d.latest].seq) d.latest = v;
    }
    for (size_t i = 0; i < p.srcs.size(); i++) sslot[i] = src_slot(p.srcs[i].sha1, vslot[p.srcs[i].ver], p.srcs[i].base, p.srcs[i].base_line);
    for (auto& x : p.facts) {
      uint64_t n = count_of(x.amp);
      if (had) {
        const auto h = had->find(x.key);
        if (h != had->end()) n = n > h->second ? n - h->second : 0;
        if (!n) continue;
      }
      auto it = idx_.find(x.key);
      if (it != idx_.end()) {
        Fact& f = facts_[it->second];
        f.n += n;
        for (auto& w : x.wit) { witness(f, vers_[vslot[w.first]].doc, vslot[w.first]); witness(f, vers_[vslot[w.last]].doc, vslot[w.last]); }
        continue;
      }
      Fact f;
      f.key = x.key;
      rec::Out o;
      put_st(o, remap(x.s, [&](uint32_t r) { return nslot[r]; }), [](rec::Out& w, uint32_t r) { w.u(r); });
      f.body = std::move(o.b);
      f.src = sslot[x.src]; f.off = x.off; f.len = x.len; f.line = x.line;
      f.n = n; f.err = 0;
      for (auto& w : x.wit) { witness(f, vers_[vslot[w.first]].doc, vslot[w.first]); witness(f, vers_[vslot[w.last]].doc, vslot[w.last]); }
      idx_.emplace(f.key, (uint32_t)facts_.size());
      facts_.push_back(std::move(f));
    }
    if (facts_.size() >= 2 * cap()) prune(cap());
    else sweep();
  }
  // Keeps the `keep` facts with the highest counts; the floor becomes the highest count let go. Then lets go of the names,
  // sources, versions and documents no fact refers to.
  void prune(size_t keep) {
    if (facts_.size() > keep) {
      std::nth_element(facts_.begin(), facts_.begin() + keep, facts_.end(), [](const Fact& a, const Fact& b) { return a.n != b.n ? a.n > b.n : a.key < b.key; });
      for (size_t i = keep; i < facts_.size(); i++) t_.floor = std::max(t_.floor, facts_[i].n);
      facts_.resize(keep);
      idx_.clear();
      idx_.reserve(keep * 2);
      for (uint32_t i = 0; i < facts_.size(); i++) idx_.emplace(facts_[i].key, i);
    }
    sweep();
  }
  void sweep() {
    std::vector<char> nm(names_.size(), 0), sm(srcs_.size(), 0), vm(vers_.size(), 0), dm(docs_.size(), 0);
    auto ver = [&](uint32_t v) { if (v < vm.size() && !vm[v]) { vm[v] = 1; dm[vers_[v].doc] = 1; } };
    for (auto& f : facts_) {
      rec::In in(f.body);
      St s;
      get_st(in, s);
      each_name(s, [&](uint32_t r) { if (r < nm.size()) nm[r] = 1; });
      sm[f.src] = 1;
      for (int i = 0; i < f.nw; i++) { ver(f.w[i].first); ver(f.w[i].last); }
    }
    for (uint32_t i = 0; i < srcs_.size(); i++) if (sm[i]) ver(srcs_[i].ver);
    if (cur_ver_ != UINT32_MAX) ver(cur_ver_);
    for (uint32_t d = 0; d < docs_.size(); d++) if (dm[d] && docs_[d].latest != UINT32_MAX) ver(docs_[d].latest);
    for (uint32_t i = 0; i < vers_.size(); i++)
      if (vm[i]) { const Ver& v = vers_[i]; for (uint32_t r : {v.applies, v.ctx, v.ws}) if (r) nm[r - 1] = 1; }
    for (uint32_t i = 0; i < names_.size(); i++) if (names_[i].used && !nm[i]) { name_idx_.erase(names_[i].key); names_[i] = Name(); name_free_.push_back(i); }
    for (uint32_t i = 0; i < srcs_.size(); i++)
      if (srcs_[i].used && !sm[i]) { src_idx_.erase(srcs_[i].sha1 + std::string((const char*)&srcs_[i].ver, 4)); srcs_[i] = Src(); src_free_.push_back(i); }
    for (uint32_t i = 0; i < vers_.size(); i++) if (vers_[i].used && !vm[i]) { vers_[i] = Ver(); ver_free_.push_back(i); }
    for (uint32_t i = 0; i < docs_.size(); i++) if (docs_[i].used && !dm[i]) { doc_idx_.erase(docs_[i].key); docs_[i] = Doc(); doc_free_.push_back(i); }
  }

  // The first k facts of `order` as a program.
  std::string encode(const std::vector<uint32_t>& order, size_t k, const std::string& seed) const {
    std::vector<uint32_t> fs(order.begin(), order.begin() + k);
    std::vector<St> sts(k);
    for (size_t i = 0; i < k; i++) { rec::In in(facts_[fs[i]].body); get_st(in, sts[i]); }
    // Names: entities by their facts' support, most supported first, then the others.
    std::unordered_map<uint32_t, uint64_t> w;
    for (size_t i = 0; i < k; i++) {
      const uint64_t sup = facts_[fs[i]].n - facts_[fs[i]].err;
      each_name(sts[i], [&](uint32_t r) { w[r] += names_[r].type >= T_ENTITY ? sup + 1 : 0; });
    }
    // Versions and documents: those the facts were read in, each document's latest, and the names they give.
    std::vector<uint32_t> vs;
    std::unordered_map<uint32_t, uint32_t> vix, dix, six;
    std::vector<uint32_t> ds, ss;
    auto add_ver = [&](uint32_t v) { if (vix.emplace(v, 0).second) vs.push_back(v); };
    for (size_t i = 0; i < k; i++) {
      const Fact& f = facts_[fs[i]];
      if (six.emplace(f.src, 0).second) ss.push_back(f.src);
      for (int j = 0; j < f.nw; j++) { add_ver(f.w[j].first); add_ver(f.w[j].last); }
    }
    for (uint32_t s : ss) add_ver(srcs_[s].ver);
    for (size_t i = 0, n = vs.size(); i < n; i++) { const uint32_t d = vers_[vs[i]].doc; if (dix.emplace(d, 0).second) ds.push_back(d); }
    for (uint32_t d : ds) if (docs_[d].latest != UINT32_MAX) add_ver(docs_[d].latest);
    std::sort(vs.begin(), vs.end(), [&](uint32_t a, uint32_t b) { return vers_[a].seq < vers_[b].seq; });
    for (uint32_t i = 0; i < vs.size(); i++) vix[vs[i]] = i;
    std::sort(ds.begin(), ds.end(), [&](uint32_t a, uint32_t b) { return vers_[docs_[a].latest].seq < vers_[docs_[b].latest].seq; });
    for (uint32_t i = 0; i < ds.size(); i++) dix[ds[i]] = i;
    for (uint32_t v : vs) for (uint32_t r : {vers_[v].applies, vers_[v].ctx, vers_[v].ws}) if (r) w.emplace(r - 1, 0);
    std::vector<std::pair<uint32_t, uint64_t>> ns(w.begin(), w.end());
    std::sort(ns.begin(), ns.end(), [&](auto& a, auto& b) {
      const bool ea = names_[a.first].type >= T_ENTITY, eb = names_[b.first].type >= T_ENTITY;
      if (ea != eb) return ea;
      return a.second != b.second ? a.second > b.second : names_[a.first].key < names_[b.first].key;
    });
    std::unordered_map<uint32_t, uint32_t> nix;
    for (uint32_t i = 0; i < ns.size(); i++) nix[ns[i].first] = i;
    // Facts in the order they were read (by source, then offset): neighbours share their names and sources.
    std::sort(ss.begin(), ss.end(), [&](uint32_t a, uint32_t b) { return vers_[srcs_[a].ver].seq != vers_[srcs_[b].ver].seq ? vers_[srcs_[a].ver].seq < vers_[srcs_[b].ver].seq : srcs_[a].base < srcs_[b].base; });
    for (uint32_t i = 0; i < ss.size(); i++) six[ss[i]] = i;
    std::vector<uint32_t> rows(k);
    for (uint32_t i = 0; i < k; i++) rows[i] = i;
    std::sort(rows.begin(), rows.end(), [&](uint32_t a, uint32_t b) {
      const Fact &x = facts_[fs[a]], &y = facts_[fs[b]];
      if (six[x.src] != six[y.src]) return six[x.src] < six[y.src];
      return x.off != y.off ? x.off < y.off : x.key < y.key;
    });
    std::string names, types, amps, sha1;
    rec::Out body, prov, wit, srcs, vers, docs;
    for (auto& n : ns) { names += names_[n.first].s; names += '\0'; types += (char)names_[n.first].type; }
    int64_t prev_src = 0;
    for (uint32_t r : rows) {
      const Fact& f = facts_[fs[r]];
      put_st(body, sts[r], [&](rec::Out& o, uint32_t ref) { o.u(nix[ref]); });
      amps += (char)amp_of(f.n - f.err);
      const int64_t s = six[f.src];
      prov.z(s - prev_src); prev_src = s;
      prov.u(f.off); prov.u(f.len); prov.u(f.line);
      wit.u(f.nw);
      for (int j = 0; j < f.nw; j++) { wit.u(vix[f.w[j].first]); wit.u(vix[f.w[j].last] - vix[f.w[j].first]); }
    }
    for (uint32_t s : ss) { sha1 += srcs_[s].sha1; srcs.u(vix[srcs_[s].ver]); srcs.u(srcs_[s].base); srcs.u(srcs_[s].base_line); }
    uint64_t pseq = 0;
    int64_t ptime = 0;
    for (uint32_t v : vs) {
      const Ver& x = vers_[v];
      vers.u(dix[x.doc]); vers.u(x.seq - pseq); pseq = x.seq; vers.z(x.time - ptime); ptime = x.time;
      vers.u(x.applies ? nix[x.applies - 1] + 1 : 0); vers.u(x.ctx ? nix[x.ctx - 1] + 1 : 0); vers.u(x.ws ? nix[x.ws - 1] + 1 : 0); vers.u(x.kind);
    }
    for (uint32_t d : ds) { docs.b += docs_[d].key; docs.u(vix[docs_[d].latest]); }
    rec::Out b;
    b.u(t_.bytes); b.u(t_.docs); b.u(t_.parts); b.u(t_.stmts); b.u(t_.observed); b.u(t_.floor); b.u(std::max(t_.left, k < left_.size() ? left_[k] : 0));
    b.u((uint64_t)atoll(kAnalyzerVersion)); b.u(o_.part_size); b.u(t_.versions);
    b.u(k); b.u(ns.size()); b.u(ss.size()); b.u(vs.size()); b.u(ds.size());
    b.b += chain_; b.b += prev_;
    for (const std::string* c : {&names, &types, &body.b, &amps, &prov.b, &wit.b, &srcs.b, &sha1, &vers.b, &docs.b}) b.bytes(*c);
    b.bytes(std::string());  // reserved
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
  int64_t time_ = 0;
  uint32_t cur_ver_ = UINT32_MAX;
  std::vector<Fact> facts_;
  std::unordered_map<uint64_t, uint32_t> idx_;
  std::vector<Name> names_;
  std::unordered_map<uint64_t, uint32_t> name_idx_;
  std::vector<uint32_t> name_free_;
  std::vector<Src> srcs_;
  std::unordered_map<std::string, uint32_t> src_idx_;
  std::vector<uint32_t> src_free_;
  std::vector<Ver> vers_;
  std::vector<uint32_t> ver_free_;
  std::vector<Doc> docs_;
  std::unordered_map<std::string, uint32_t> doc_idx_;
  std::vector<uint32_t> doc_free_;
  size_t last_k_ = 0;
  std::vector<uint64_t> left_;  // write(): the highest support left out by a program of k facts
};

// ---------------------------------------------------------------- reading a fact's fields
// A value as a string (vocabulary or name).
std::string val_str(const std::vector<std::string>& names, Val v) { return (v & 1) ? ((v >> 1) < names.size() ? names[v >> 1] : std::string()) : vocab(v >> 1); }
std::string qty_text(const Qt& q) {
  const std::string u = unit_name(q.unit), v = decimal_str(q.m, q.e);
  return u.empty() ? v : u == "%" ? v + "%" : v + " " + u;
}
// A scope's dimension as the analyzer writes it (items joined by ", ").
std::string scope_dim(const std::vector<std::string>& names, const St& s, uint8_t dim) {
  std::string o;
  for (auto& x : s.sc) {
    if (x.dim != dim) continue;
    std::string v = val_str(names, x.v);
    if (x.qual) v = "qualified " + v;
    o += (o.empty() ? "" : ", ") + v;
  }
  return o;
}
Scope scope_struct(const std::vector<std::string>& names, const St& s) {
  return Scope{scope_dim(names, s, D_TIME), scope_dim(names, s, D_REGION), scope_dim(names, s, D_ENV), scope_dim(names, s, D_POP), scope_dim(names, s, D_COND),
               scope_dim(names, s, D_CLIENT), scope_dim(names, s, D_PHASE), scope_dim(names, s, D_REGIME), scope_dim(names, s, D_BOUND)};
}
std::string mod_str(const std::vector<std::string>& names, const St& s) { return s.mod ? val_str(names, s.mod) : s.sec == 2 ? "decided" : s.sec == 3 ? "caveat" : "observed"; }
// A statement as a line of its typed fields: what the program holds instead of its words.
std::string render(const std::vector<std::string>& names, const St& s) {
  std::string o = std::string(kSecs[s.sec & 3]) + " (" + mod_str(names, s) + (s.neg ? ", " + val_str(names, s.neg) : "") + "):";
  if (!s.r.empty())
    for (auto& r : s.r) o += " " + names[r.s] + (r.neg ? " " + val_str(names, r.neg) : "") + " " + val_str(names, r.pred) + " " + names[r.o] + (r.w != 100 ? " (weight " + jnum(r.w / 100.0) + ")" : "") + ";";
  std::string es;
  for (uint32_t e : s.ents) es += (es.empty() ? "" : ", ") + names[e];
  if (!es.empty() && s.r.empty()) o += " " + es + ";";
  for (auto& q : s.q) o += " " + std::string(q.about ? val_str(names, q.about) + " " : "") + (q.stat ? val_str(names, q.stat) + " " : "") + kCmpStr[q.cmp % 5] + " " + qty_text(q) + ";";
  if (!s.nums.empty() && s.q.empty()) { o += " numbers"; for (auto& n : s.nums) o += " " + written_str(n.first, n.second); o += ";"; }
  for (auto& a : s.ac) o += " " + val_str(names, a.role) + " " + names[a.name] + ";";
  for (uint32_t x : s.stds) o += " standard " + names[x] + ";";
  if (s.hb) o += " budget " + val_str(names, s.b.kind) + " " + val_str(names, s.b.metric) + (s.b.margin >= 0 ? " margin " + jnum(s.b.margin / 100.0) + "%" : "") + ";";
  if (s.ht) { o += " trade-off"; for (Val v : s.t.opts) o += " " + val_str(names, v); o += " (" + val_str(names, s.t.fid) + ")" + (s.t.inter ? " " + val_str(names, s.t.inter) : "") + ";"; }
  if (s.he) o += " evidence " + val_str(names, s.ev.kind) + (s.ev.name ? " " + names[s.ev.name - 1] : "") + ";";
  for (uint8_t d = 0; d < 9; d++) { const std::string v = scope_dim(names, s, d); if (!v.empty()) o += " " + std::string(kDims[d]) + " " + v + ";"; }
  if (s.status) o += " " + val_str(names, s.status) + ";";
  if (!o.empty() && o.back() == ';') o.pop_back();
  return o;
}

// ---------------------------------------------------------------- running a program
std::string fact_json(const Program& p, const PFact& f, double prob) {
  std::string ents;
  std::vector<uint32_t> es(f.s.ents);
  for (auto& r : f.s.r) for (uint32_t e : {r.s, r.o}) if (std::find(es.begin(), es.end(), e) == es.end()) es.push_back(e);
  for (uint32_t e : es) ents += (ents.empty() ? "" : ",") + jquote(p.names[e]);
  char pb[32];
  snprintf(pb, sizeof pb, "%.6g", prob);
  std::string o = "{\"fact\":" + std::to_string(&f - &p.facts[0]) + ",\"id\":\"" + hex16(f.key) + "\",\"kind\":\"" + kSecs[f.s.sec & 3] + "\",\"statement\":" + jquote(render(p.names, f.s)) +
                  ",\"entities\":[" + ents + "]";
  if (!f.s.r.empty()) {
    const Rl& r = f.s.r[0];
    o += ",\"relation\":{\"subject\":" + jquote(p.names[r.s]) + ",\"predicate\":" + jquote(val_str(p.names, r.pred)) + ",\"object\":" + jquote(p.names[r.o]) +
         ",\"polarity\":\"" + (r.neg ? "negative" : "positive") + "\",\"weight\":" + jnum(r.w / 100.0) + "}";
  }
  o += ",\"polarity\":\"" + std::string(f.s.neg ? "negative" : "positive") + "\",\"modality\":" + jquote(mod_str(p.names, f.s));
  if (!f.s.q.empty()) {
    const Qt& q = f.s.q[0];
    o += ",\"quantity\":{\"comparator\":\"" + std::string(kCmpStr[q.cmp % 5]) + "\",\"value\":" + decimal_str(q.m, q.e) + ",\"unit\":" + jquote(unit_name(q.unit)) +
         (q.about ? ",\"about\":" + jquote(val_str(p.names, q.about)) : "") + "}";
  }
  const PSrc& s = p.srcs[f.src];
  o += ",\"support\":" + std::to_string(count_of(f.amp)) + ",\"amplitude_exponent\":" + std::to_string(f.amp) + ",\"probability\":" + pb;
  o += ",\"source_sha1\":\"" + hexs(s.sha1) + "\",\"document\":\"" + p.doc_ref(p.vers[s.ver].doc) + "\",\"line\":" + std::to_string(f.line ? s.base_line + f.line - 1 : 0) +
       ",\"offset\":" + std::to_string(s.base + f.off) + ",\"length\":" + std::to_string(f.len) +
       ",\"versions\":" + std::to_string(f.wit.size()) + "}";
  return o;
}
// A fact's circuit as the reasoner cites a statement (src/qreason.cpp cite_fact): the circuit, its source part's SHA-1, its
// section, its line, offset and length in its document, and its figures as bounds (with each value in its base unit). The
// fact's identity is the statement's: the citation states the statement exactly (verified).
std::string circuit_cite(const Program& p, uint32_t i, const std::string& program) {
  const PFact& x = p.facts[i];
  const PSrc& src = p.srcs[x.src];
  static const char* const sections[4] = {"removed", "claims", "decisions", "caveats"};
  std::string blade, bounds;
  for (size_t k = 0; k < x.s.ents.size(); k++) blade += (k ? "^e" : "e") + std::to_string(x.s.ents[k]);
  const auto& ub = unit_bases();
  for (auto& q : x.s.q) {
    const UnitBase& b = ub[q.unit < ub.size() ? q.unit : 0];
    bounds += (bounds.empty() ? "{" : ",{") + (q.about ? "\"about\":" + jquote(val_str(p.names, q.about)) + "," : std::string()) + "\"comparator\":\"" + kCmpStr[q.cmp % 5] +
              "\",\"value\":" + decimal_str(q.m, q.e) + ",\"unit\":" + jquote(unit_name(q.unit)) + ",\"base\":" + jnum(value_of(q.m, q.e) * b.f) + ",\"base_unit\":" + jquote(b.base) + "}";
  }
  return "{\"register_id\":\"" + hex16(x.key) + "\",\"program\":" + jquote(program) + ",\"circuit\":\"f" + std::to_string(i) + "\",\"blade\":\"" + blade +
         "\",\"source_sha1\":\"" + hexs(src.sha1) + "\",\"section\":\"" + sections[x.s.sec & 3] + "\",\"line\":" + (x.line ? std::to_string(src.base_line + x.line - 1) : std::string("null")) +
         ",\"offset\":" + std::to_string(src.base + x.off) + ",\"length\":" + std::to_string(x.len) + ",\"statement\":" + jquote(render(p.names, x.s)) +
         ",\"support\":" + std::to_string(count_of(x.amp)) + ",\"bounds\":[" + bounds + "],\"verified\":true}";
}
// The reasoner's citer (qr::program_citer) for knowledge expanded from a program: a statement's id is its fact's identity.
std::function<bool(const Fact&, std::string&)> citer(const Program& p, const std::string& program) {
  return [&p, program](const Fact& f, std::string& json) {
    auto it = f.id.size() == 16 ? p.by_key.find(strtoull(f.id.c_str(), nullptr, 16)) : p.by_key.end();
    if (it == p.by_key.end()) { json = "not a statement of the program (" + program + ")"; return false; }
    json = circuit_cite(p, it->second, program);
    return true;
  };
}
// The analyzer's statement ids in a record (analyze_impl's JSON) -> the typed ids a typed knowledge base gives them.
std::unordered_map<std::string, std::string> typed_ids(const std::string& raw) {
  std::unordered_map<std::string, std::string> out;
  Parser ps(raw);
  const J r = ps.all();
  if (!ps.ok || r.t != 'o') return out;
  NameTab n;
  uint64_t stmts = 0;
  record_statements(r, n, stmts, [&](const Read& rd) {
    out[rd.id] = hex16(st_key(rd.s, [&](uint32_t x) { return name_key(n.v[x].first, n.v[x].second); }));
  });
  return out;
}
// A text's statements as a typed knowledge base meets them (a hypothesis given to counterfactual): each typed identity, with
// its words (the span it was read from) and its typed line.
void typed_texts(const std::string& text, const std::string& ref, std::unordered_map<uint64_t, std::pair<std::string, std::string>>& out) {
  const std::string raw = analyze_impl(text, ref);  // Parser keeps a reference: the record must outlive it
  Parser ps(raw);
  const J r = ps.all();
  if (!ps.ok || r.t != 'o') return;
  NameTab n;
  uint64_t stmts = 0;
  record_statements(r, n, stmts, [&](const Read& rd) {
    std::vector<std::string> names;
    for (auto& x : n.v) names.push_back(x.first);
    const uint64_t k = st_key(rd.s, [&](uint32_t x) { return name_key(n.v[x].first, n.v[x].second); });
    out[k] = {rd.off + rd.len <= text.size() ? text.substr(rd.off, rd.len) : std::string(), render(names, rd.s)};
  });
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
    if (p.facts[fs[i]].s.neg) c.g.push_back(qpu::G1(qpu::Z, i));
  }
  for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) {
    bool share = false;
    for (uint32_t a : p.facts[fs[i]].s.ents) for (uint32_t b : p.facts[fs[j]].s.ents) share |= a == b;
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
// A fact as its documents hold it now: stated in some document's latest version (a newer version that drops or denies it ends it).
bool current(const Program& p, const PFact& f) {
  for (auto& w : f.wit) if (p.docs[p.vers[w.last].doc].latest == w.last) return true;
  return f.wit.empty();
}
// The entities a fact links: those it names and its relations' ends.
std::set<uint32_t> linked(const PFact& f) {
  std::set<uint32_t> es(f.s.ents.begin(), f.s.ents.end());
  for (auto& r : f.s.r) { es.insert(r.s); es.insert(r.o); }
  return es;
}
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
  for (uint32_t f : p.facts_of[e]) {
    if (!current(p, p.facts[f])) continue;
    for (uint32_t x : linked(p.facts[f])) if (x != e) near[x] += count_of(p.facts[f].amp);
  }
  std::vector<std::pair<uint32_t, uint64_t>> nv(near.begin(), near.end());
  std::sort(nv.begin(), nv.end(), [](auto& a, auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
  std::string facts, rel;
  for (size_t i = 0; i < fs.size(); i++) facts += (i ? "," : "") + fact_json(p, p.facts[fs[i]], i < prob.size() ? prob[i] : 0);
  for (size_t i = 0; i < nv.size() && i < 20; i++) rel += (i ? "," : "") + std::string("{\"entity\":") + jquote(p.names[nv[i].first]) + ",\"support\":" + std::to_string(nv[i].second) + "}";
  char eb[32];
  snprintf(eb, sizeof eb, "%.3g", err);
  return "{\"entity\":" + jquote(p.names[e]) + ",\"found\":true,\"type\":" + jquote(p.type_of(e)) + ",\"facts_total\":" + std::to_string(total) +
         ",\"facts\":[" + facts + "],\"related\":[" + rel + "],\"qpu\":{\"qubits\":" + std::to_string(q.size()) + ",\"max_abs_err\":" + eb + "}}";
}
// How two entities connect: the shortest chain of facts between them (breadth first), each fact linking the entities it
// names and its relations' ends, as ask's related entities are; only facts their documents' latest versions still state.
std::string path(const Program& p, const std::string& a, const std::string& b) {
  auto ia = p.by_id.find(canon_id(a)), ib = p.by_id.find(canon_id(b));
  if (ia == p.by_id.end() || ib == p.by_id.end()) return "{\"from\":" + jquote(a) + ",\"to\":" + jquote(b) + ",\"found\":false,\"facts\":[]}";
  std::vector<int64_t> via(p.names.size(), -1), from(p.names.size(), -1);
  std::vector<uint32_t> q{ia->second};
  from[ia->second] = ia->second;
  for (size_t h = 0; h < q.size() && from[ib->second] < 0; h++)
    for (uint32_t f : p.facts_of[q[h]]) {
      const PFact& x = p.facts[f];
      if (!current(p, x)) continue;
      for (uint32_t other : linked(x)) {
        if (other >= from.size() || from[other] >= 0) continue;
        from[other] = q[h]; via[other] = f; q.push_back(other);
      }
    }
  if (from[ib->second] < 0) return "{\"from\":" + jquote(p.names[ia->second]) + ",\"to\":" + jquote(p.names[ib->second]) + ",\"found\":false,\"facts\":[]}";
  std::vector<uint32_t> chain;
  for (uint32_t x = ib->second; x != ia->second; x = (uint32_t)from[x]) chain.push_back((uint32_t)via[x]);
  std::reverse(chain.begin(), chain.end());
  std::string o;
  for (size_t i = 0; i < chain.size(); i++) o += (i ? "," : "") + fact_json(p, p.facts[chain[i]], 1);
  return "{\"from\":" + jquote(p.names[ia->second]) + ",\"to\":" + jquote(p.names[ib->second]) + ",\"found\":true,\"hops\":" + std::to_string(chain.size()) + ",\"facts\":[" + o + "]}";
}
// The entities best supported (by their facts' supports), at most `limit`.
std::string entities(const Program& p, size_t limit) {
  std::vector<std::pair<uint64_t, uint32_t>> w;
  for (uint32_t i = 0; i < p.names.size(); i++) {
    if (!p.entity(i)) continue;
    uint64_t s = 0;
    for (uint32_t f : p.facts_of[i]) s += count_of(p.facts[f].amp);
    w.push_back({s, i});
  }
  std::sort(w.begin(), w.end(), [](auto& a, auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
  std::string o;
  for (size_t i = 0; i < w.size() && i < limit; i++)
    o += (i ? "," : "") + std::string("{\"entity\":") + jquote(p.names[w[i].second]) + ",\"type\":" + jquote(p.type_of(w[i].second)) + ",\"facts\":" +
         std::to_string(p.facts_of[w[i].second].size()) + ",\"support\":" + std::to_string(w[i].first) + "}";
  return "{\"entities\":[" + o + "],\"total\":" + std::to_string(w.size()) + "}";
}
std::string summary_json(const Program& p) {
  size_t rels = 0, quants = 0, ents = 0;
  for (auto& f : p.facts) { rels += !f.s.r.empty(); quants += !f.s.q.empty(); }
  for (uint32_t i = 0; i < p.names.size(); i++) ents += p.entity(i);
  char r[32];
  snprintf(r, sizeof r, "%.1f", p.wire ? (double)p.t.bytes / (double)p.wire : 0.0);
  return "{\"format\":" + std::to_string(kVersion) + ",\"profile\":\"synaptic-sketch\",\"bytes\":" + std::to_string(p.wire) + ",\"text_bytes\":" + std::to_string(p.t.bytes) + ",\"ratio\":" + r +
         ",\"documents\":" + std::to_string(p.t.docs) + ",\"parts\":" + std::to_string(p.t.parts) + ",\"statements\":" + std::to_string(p.t.stmts) +
         ",\"observed\":" + std::to_string(p.t.observed) + ",\"floor\":" + std::to_string(p.t.floor) + ",\"left\":" + std::to_string(p.t.left) + ",\"facts\":" + std::to_string(p.facts.size()) +
         ",\"relations\":" + std::to_string(rels) + ",\"quantities\":" + std::to_string(quants) + ",\"entities\":" + std::to_string(ents) + ",\"names\":" + std::to_string(p.names.size()) +
         ",\"sources\":" + std::to_string(p.srcs.size()) + ",\"versions\":" + std::to_string(p.vers.size()) + ",\"versions_put\":" + std::to_string(p.t.versions) +
         ",\"analyzer\":\"" + std::to_string(p.t.analyzer) + "\",\"part_size\":" + std::to_string(p.t.part_size) +
         ",\"digest\":\"" + hexs(p.digest) + "\",\"previous\":\"" + hexs(p.prev) + "\",\"ingest_chain\":\"" + hexs(p.chain) + "\"" +
         (p.signer.empty() ? "" : ",\"signer\":\"" + hexs(p.signer) + "\"") + "}";
}
// The program as circuits, one per fact, for reading.
std::string disasm(const Program& p) {
  std::string o = "; synaptic-sketch (format " + std::to_string(kVersion) + "): " + std::to_string(p.wire) + " bytes for " + std::to_string(p.t.bytes) + " bytes of text in " +
                  std::to_string(p.t.docs) + " documents, " + std::to_string(p.t.parts) + " parts, " + std::to_string(p.t.stmts) + " statements\n";
  o += "; " + std::to_string(p.facts.size()) + " facts; " + (p.t.left || p.t.floor ? "facts supported at most " + std::to_string(std::max(p.t.left, p.t.floor)) + " times were left out to fit the budget" : std::string("no fact was left out")) + "\n";
  o += "; analyzer " + std::to_string(p.t.analyzer) + ", parts of " + std::to_string(p.t.part_size) + " bytes; digest " + hexs(p.digest) + "  previous " + hexs(p.prev) +
       "  ingest chain " + hexs(p.chain) + (p.signer.empty() ? "" : "  signer " + hexs(p.signer)) + "\n";
  for (size_t i = 0; i < p.names.size(); i++) o += std::string(p.entity((uint32_t)i) ? "QUBIT e" : "NAME n") + std::to_string(i) + " " + jquote(p.names[i]) + " " + p.type_of((uint32_t)i) + "\n";
  for (size_t i = 0; i < p.docs.size(); i++) o += "DOC d" + std::to_string(i) + " " + hexs(p.docs[i].key) + " latest v" + std::to_string(p.docs[i].latest) + "\n";
  for (size_t i = 0; i < p.vers.size(); i++) {
    const PVer& v = p.vers[i];
    o += "VERSION v" + std::to_string(i) + " d" + std::to_string(v.doc) + " c" + std::to_string(v.seq) + " time " + std::to_string(v.time);
    if (v.applies) o += " applies " + jquote(p.names[v.applies - 1]);
    if (v.ws) o += " workspace " + jquote(p.names[v.ws - 1]);
    if (v.ctx) o += " context " + jquote(p.names[v.ctx - 1]);
    if (v.kind) o += " " + std::string(vocab(v.kind));
    o += "\n";
  }
  for (size_t i = 0; i < p.facts.size(); i++) {
    const PFact& f = p.facts[i];
    o += "CIRCUIT f" + std::to_string(i) + " " + kSecs[f.s.sec & 3] + " blade";
    for (size_t k = 0; k < f.s.ents.size(); k++) o += (k ? "^e" : " e") + std::to_string(f.s.ents[k]);
    o += "  RY amp=" + std::to_string(f.amp) + " (support " + std::to_string(count_of(f.amp)) + ")";
    if (f.s.neg) o += "  Z";
    for (auto& r : f.s.r) o += "  CX e" + std::to_string(r.s) + "->e" + std::to_string(r.o) + " " + val_str(p.names, r.pred);
    o += "  | " + render(p.names, f.s);
    o += "  src s" + std::to_string(f.src) + " line " + std::to_string(f.line) + " @" + std::to_string(f.off) + "+" + std::to_string(f.len);
    for (auto& w : f.wit) o += " v" + std::to_string(w.first) + ".." + "v" + std::to_string(w.last);
    o += "\n";
  }
  for (size_t i = 0; i < p.srcs.size(); i++) o += "SOURCE s" + std::to_string(i) + " sha1 " + hexs(p.srcs[i].sha1) + " v" + std::to_string(p.srcs[i].ver) + " at " + std::to_string(p.srcs[i].base) + " line " + std::to_string(p.srcs[i].base_line) + "\n";
  return o;
}
// Where a fact was read: given one analysed part of a document (its SHA-1, where it starts in its document and its record),
// the span of the statement the fact was first read from, as a JSON object (offset in the document, length), appended to
// out, and every other statement in the part that states it. The part must be the fact's source (same SHA-1); returns how
// many were found.
size_t locate(const Program& p, const PFact& f, const std::string& sha1_raw, uint64_t base, const std::string& record, std::string& out) {
  if (sha1_raw != p.srcs[f.src].sha1) return 0;
  size_t n = 0;
  Parser ps(record);
  const J r = ps.all();
  if (!ps.ok || r.t != 'o') return 0;
  NameTab names;
  uint64_t stmts = 0;
  record_statements(r, names, stmts, [&](const Read& rd) {
    const uint64_t k = st_key(rd.s, [&](uint32_t ref) { return name_key(names.v[ref].first, names.v[ref].second); });
    if (k != f.key) return;
    out += (out.empty() ? "" : ",") + std::string("{\"offset\":") + std::to_string(base + rd.off) + ",\"length\":" + std::to_string(rd.len) + ",\"part_offset\":" + std::to_string(rd.off) + "}";
    n++;
  });
  return n;
}

// ---------------------------------------------------------------- expanding a program into the reasoner's knowledge
// A statement's features as the reasoner reads them without text (Feat): its skeleton (the typed key, 48 bits), its numbers,
// whether its wording negates, what it is about (its figures' attributes, units and statistics, its predicates, its budget's
// metric, and its entities' names' words: each as the hash of that word, as the reasoner hashes words it is asked about), whether it
// states a number, says it updates one, the conditions it touches and the word that versions what it feeds.
std::shared_ptr<const Feat> feat_of(const std::vector<std::string>& names, const St& s, uint64_t skel) {
  auto fp = std::make_shared<Feat>();
  fp->sk.key = hex16(skel).substr(0, kHashHex);
  for (auto& n : s.nums) fp->sk.nums += (fp->sk.nums.empty() ? "" : ",") + written_str(n.first, n.second);
  fp->sk.neg = (s.flags & FL_SKNEG) != 0;
  if (!s.ents.empty() || !s.r.empty()) {
    std::set<std::string> toks;
    auto tok = [&](const std::string& t) {
      if (t.empty()) return;
      toks.insert(t);
      if (t.find('_') != std::string::npos) for (auto& w : words(t)) toks.insert(w);
    };
    for (auto& q : s.q) {
      tok(val_str(names, q.about)); tok(unit_name(q.unit)); tok(val_str(names, q.stat));
      if (q.term) for (auto& w : words(val_str(names, q.term))) toks.insert(w);
    }
    for (auto& r : s.r) tok(val_str(names, r.pred));
    if (s.hb) tok(val_str(names, s.b.metric));
    for (uint32_t e : s.ents) for (auto& w : words(names[e])) toks.insert(w);
    for (auto& t : toks) {
      std::string a = hash_cut(word_hash(t)), b = hash_cut(word_hash(abbr(t)));
      fp->about.push_back({a, b});
    }
  }
  fp->quant = !s.nums.empty() || !s.q.empty();
  fp->upd = (s.flags & FL_UPD) != 0;
  fp->touch = match_list(s.touch);
  fp->gate = s.gate ? val_str(names, s.gate) : "";
  return fp;
}
// A statement's typed fields as the reasoner's typed statement (KStmt), its relations as KRel.
KStmt kstmt_typed(const std::vector<std::string>& names, const St& s, uint64_t key, uint64_t skel, const KProv& prov) {
  KStmt k;
  k.id = hex16(key);
  k.claim = "#" + hex16(key);
  k.confidence = s.conf / 100.0;
  k.status = s.status ? val_str(names, s.status) : "active";
  k.feat = feat_of(names, s, skel);
  k.valid_from = s.vf ? names[s.vf - 1] : "";
  k.prov = prov;
  k.modality = mod_str(names, s);
  k.scope = scope_struct(names, s);
  k.polarity = s.neg ? "negative" : "positive";
  k.negation = s.neg ? val_str(names, s.neg) : "";
  for (auto& q : s.q) {
    Qty x;
    x.text = qty_text(q);
    x.unit = unit_name(q.unit);
    const auto& b = unit_bases();
    x.base_unit = b[q.unit < b.size() ? q.unit : 0].base;
    x.value = value_of(q.m, q.e);
    x.base = x.value * (q.unit < b.size() ? b[q.unit].f : 1);
    x.cmp = kCmpStr[q.cmp % 5];
    x.about = val_str(names, q.about); x.stat = val_str(names, q.stat);
    x.approx = q.fl & 1; x.delta = (q.fl & 2) != 0;
    k.qty.push_back(x);
  }
  if (s.hb) k.budget = kbudget(val_str(names, s.b.kind), val_str(names, s.b.metric), val_str(names, s.b.stat), s.b.qi >= 0 && (size_t)s.b.qi < s.q.size() ? qty_text(s.q[s.b.qi]) : "",
                               s.b.margin >= 0, s.b.margin / 100.0);
  if (s.ht) {
    auto tp = std::make_shared<Tradeoff>();
    for (Val v : s.t.opts) tp->opts.push_back(val_str(names, v));
    for (Val v : s.t.affects) tp->affects.push_back(val_str(names, v));
    tp->fidelity = val_str(names, s.t.fid); tp->basis = val_str(names, s.t.basis); tp->interaction = val_str(names, s.t.inter);
    k.tradeoff = tp;
  }
  if (s.he) k.evidence = std::make_shared<Evidence>(Evidence{val_str(names, s.ev.kind), s.ev.name ? names[s.ev.name - 1] : "", val_str(names, s.ev.claim)});
  for (auto& a : s.ac) k.actors.push_back({canon_id(names[a.name]), names[a.name], val_str(names, a.role)});
  for (uint32_t x : s.stds) k.standards.push_back(names[x]);
  for (uint32_t e : s.ents) k.names.push_back(canon_id(names[e]));
  return k;
}
void krels_typed(const std::vector<std::string>& names, const St& s, const std::string& id, const KProv& prov, std::vector<KRel>& out) {
  for (size_t i = 0; i < s.r.size(); i++) {
    const Rl& r = s.r[i];
    KRel e;
    e.id = i ? id + ":" + std::to_string(i) : id;
    e.subject = names[r.s]; e.predicate = val_str(names, r.pred); e.object = names[r.o];
    e.direction = r.rev ? "reverse" : "forward";
    e.modality = r.mod ? val_str(names, r.mod) : "observed";
    e.polarity = r.neg ? "negative" : "positive";
    e.negation = r.neg ? val_str(names, r.neg) : "";
    e.weight = r.w / 100.0; e.has_weight = true;
    e.match = match_list(r.match);
    e.prov = prov;
    out.push_back(std::move(e));
  }
}
// How an expansion names documents: by a ref the caller gives for a document's key (8 bytes), else "doc:" and its hex.
struct Refs {
  std::unordered_map<std::string, std::string> by_key;
  void add(const std::string& ref) { by_key[unhex(rec::sha1_hex(ref)).substr(0, 8)] = ref; }
  std::string of(const Program& p, uint32_t d) const { auto it = by_key.find(p.docs[d].key); return it != by_key.end() ? it->second : p.doc_ref(d); }
};
// Expands a program into knowledge: each version a typed record of the facts it stated, in put order, committed as "c" and
// its sequence number at its time. The knowledge is typed (KB::typed): what it is asked to read later is made typed alike.
void expand(const Program& p, KB& kb, const Refs& refs) {
  // each document's versions in order, and each version's facts (a witness covers its first to last version)
  std::vector<std::vector<uint32_t>> dv(p.docs.size());
  for (uint32_t v = 0; v < p.vers.size(); v++) dv[p.vers[v].doc].push_back(v);
  for (auto& x : dv) std::sort(x.begin(), x.end(), [&](uint32_t a, uint32_t b) { return p.vers[a].seq < p.vers[b].seq; });
  std::vector<std::vector<uint32_t>> at(p.vers.size());
  for (uint32_t f = 0; f < p.facts.size(); f++)
    for (auto& w : p.facts[f].wit) {
      const uint32_t d = p.vers[w.first].doc;
      for (uint32_t v : dv[d]) if (p.vers[v].seq >= p.vers[w.first].seq && p.vers[v].seq <= p.vers[w.last].seq && (at[v].empty() || at[v].back() != f)) at[v].push_back(f);
    }
  std::vector<uint32_t> order(p.vers.size());
  for (uint32_t i = 0; i < order.size(); i++) order[i] = i;
  std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return p.vers[a].seq < p.vers[b].seq; });
  std::vector<uint64_t> skel(p.facts.size());
  for (uint32_t f = 0; f < p.facts.size(); f++) skel[f] = skel_key(p.facts[f].s, [&](uint32_t r) { return p.name_key_of(r); });
  for (uint32_t v : order) {
    const PVer& ver = p.vers[v];
    KRec r;
    r.ref = refs.of(p, ver.doc);
    r.applies = ver.applies ? p.names[ver.applies - 1] : "";
    r.ctx_name = ver.ctx ? p.names[ver.ctx - 1] : "";
    r.ctx_kind = ver.kind ? vocab(ver.kind) : "";
    r.workspace = ver.ws ? p.names[ver.ws - 1] : "";
    auto& fs = at[v];
    // in the order they were read in this version when it is where they were first read, else after those
    std::stable_sort(fs.begin(), fs.end(), [&](uint32_t a, uint32_t b) {
      const bool ia = p.srcs[p.facts[a].src].ver == v, ib = p.srcs[p.facts[b].src].ver == v;
      if (ia != ib) return ia;
      return p.facts[a].off < p.facts[b].off;
    });
    std::set<uint32_t> es;
    for (uint32_t f : fs) {
      const PFact& x = p.facts[f];
      const PSrc& s = p.srcs[x.src];
      KProv prov;
      prov.source_ref = r.ref; prov.has_ref = true;
      prov.offset = (double)(s.base + x.off); prov.length = x.len; prov.line = x.line ? (double)(s.base_line + x.line - 1) : 0;
      KStmt k = kstmt_typed(p.names, x.s, x.key, skel[f], prov);
      krels_typed(p.names, x.s, k.id, prov, r.rels);
      r.sec[x.s.sec & 3].push_back(std::move(k));
      for (uint32_t e : x.s.ents) es.insert(e);
      for (auto& rl : x.s.r) { es.insert(rl.s); es.insert(rl.o); }
      for (auto& a : x.s.ac) es.insert(a.name);
    }
    for (uint32_t e : es) {
      if (!p.entity(e)) continue;
      KEnt k;
      k.obj = true; k.id = canon_id(p.names[e]); k.name = p.names[e]; k.type = p.type_of(e); k.aliases = {p.names[e]};
      r.entities.push_back(std::move(k));
    }
    add_record(kb, r, "c" + std::to_string(ver.seq), (long)ver.time);
  }
  kb.typed = true;
}
// A record (analyze_impl's JSON) made typed, as an expanded program's statements are: each statement's claim becomes its typed
// token ("#" and its identity's 16 hex digits), its features are its typed features, its scope and figures read as the
// program keeps them; the summary, questions and warnings are left out. What a typed knowledge base is asked to read (a
// hypothesis, a rule, a new version) meets its statements in the same form.
std::string typed_record_json(const std::string& raw) {
  Parser ps(raw);
  J r = ps.all();
  if (!ps.ok || r.t != 'o') return raw;
  NameTab n;
  std::unordered_map<std::string, Read> by_id;
  uint64_t stmts = 0;
  record_statements(r, n, stmts, [&](const Read& rd) { by_id[rd.id] = rd; });
  std::vector<std::string> names;
  for (auto& x : n.v) names.push_back(x.first);
  auto key = [&](uint32_t ref) { return name_key(n.v[ref].first, n.v[ref].second); };
  r.o.erase(std::remove_if(r.o.begin(), r.o.end(), [](const std::pair<std::string, J>& kv) { return kv.first == "summary" || kv.first == "questions" || kv.first == "warnings"; }), r.o.end());
  auto str = [](const std::string& v) { J j; j.t = 's'; j.s = v; return j; };
  auto boo = [](bool v) { J j; j.t = 'b'; j.d = v ? 1 : 0; return j; };
  std::unordered_map<std::string, std::string> rel_id;  // statement id -> its typed id
  for (auto& sec : r.o) {
    if (sec.first != "claims" && sec.first != "decisions" && sec.first != "caveats" && sec.first != "removed") continue;
    J kept;
    kept.t = 'a';
    for (auto& c : sec.second.a) {
      if (c.t != 'o') continue;
      auto it = by_id.find(c.at("id").s);
      if (it == by_id.end()) continue;  // names nothing and states nothing typed: the program would not keep it
      const St& s = it->second.s;
      const uint64_t k = st_key(s, key), sk = skel_key(s, key);
      const std::shared_ptr<const Feat> f = feat_of(names, s, sk);
      for (auto& kv : c.o) {
        if (kv.first == "claim") kv.second = str("#" + hex16(k));
        else if (kv.first == "id") { rel_id[kv.second.s] = hex16(k); kv.second = str(hex16(k)); }
        else if (kv.first == "scope") {
          const Scope sc = scope_struct(names, s);
          J o; o.t = 'o';
          auto put = [&](const char* name, const std::string& v) { if (!v.empty()) o.o.push_back({name, str(v)}); };
          put("time_window", sc.time); put("region", sc.region); put("environment", sc.env); put("client", sc.client); put("population", sc.pop);
          put("condition", sc.cond); put("phase", sc.phase); put("regime", sc.regime); put("bottleneck", sc.bottleneck);
          kv.second = o;
        } else if (kv.first == "quantities") {
          for (size_t i = 0; i < kv.second.a.size() && i < s.q.size(); i++)
            for (auto& qv : kv.second.a[i].o) if (qv.first == "text") qv.second = str(qty_text(s.q[i]));
        } else if (kv.first == "budget" && kv.second.t == 'o') {
          for (auto& bv : kv.second.o) if (bv.first == "quantity") bv.second = str(s.b.qi >= 0 && (size_t)s.b.qi < s.q.size() ? qty_text(s.q[s.b.qi]) : "");
        }
      }
      J fo;
      fo.t = 'o';
      fo.o.push_back({"sk", str(f->sk.key)});
      fo.o.push_back({"nums", str(f->sk.nums)});
      fo.o.push_back({"neg", boo(f->sk.neg)});
      J ab;
      ab.t = 'a';
      for (auto& pr : f->about) { J x; x.t = 'a'; x.a.push_back(str(pr.first)); x.a.push_back(str(pr.second)); ab.a.push_back(x); }
      fo.o.push_back({"about", ab});
      fo.o.push_back({"quant", boo(f->quant)});
      fo.o.push_back({"upd", boo(f->upd)});
      if (!f->touch.empty()) { J t; t.t = 'a'; for (auto& x : f->touch) t.a.push_back(str(x)); fo.o.push_back({"touch", t}); }
      if (!f->gate.empty()) fo.o.push_back({"gate", str(f->gate)});
      c.o.push_back({"features", fo});
      kept.a.push_back(std::move(c));
    }
    sec.second = std::move(kept);
  }
  for (auto& kv : r.o)
    if (kv.first == "relationships")
      for (auto& x : kv.second.a)
        for (auto& f : x.o) if (f.first == "id") { auto it = rel_id.find(f.second.s); if (it != rel_id.end()) f.second = str(it->second); }
  return jstr(r);
}
// An answer of the reasoner over expanded knowledge, made readable: each statement's typed token ("#" and 16 hex digits) is
// replaced by what `show` gives for its identity (the statement's typed line, or, where the reader has the source, its words
// located by the fact's provenance), escaped for the JSON string it is in.
template <class F> std::string display(const std::string& answer, F&& show) {
  std::string o;
  o.reserve(answer.size());
  auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
  for (size_t i = 0; i < answer.size(); i++) {
    if (answer[i] == '#' && i + 17 <= answer.size()) {
      bool ok = true;
      for (size_t j = 1; j <= 16 && ok; j++) ok = hex(answer[i + j]);
      if (ok && (i + 17 == answer.size() || !hex(answer[i + 17]))) {
        const uint64_t k = strtoull(answer.substr(i + 1, 16).c_str(), nullptr, 16);
        std::string s;
        if (show(k, s)) { o += esc(s); i += 16; continue; }
      }
    }
    o += answer[i];
  }
  return o;
}

}  // namespace sk

// The golden set on a meaning program (reason op "golden.store"): the demo sources streamed into a program as the store
// streams a source (each part analysed, added to the sketch and let go), the program written and read back, and expanded into
// the reasoner's knowledge, which every case is then asked. The program holds no text; the harness holds the demo sources, as
// the golden values are written for them: it names the program's documents by their refs, gives the analyzer's statement ids
// in a case's arguments as the program's typed ids, and shows each typed statement in an answer as the words it was read from
// (its source part's bytes at its offset and length).
std::string golden_store_json(const std::string& only) {
  sk::Sketch s;
  std::unordered_map<std::string, std::string> text_of;  // a part's SHA-1 (raw) -> its bytes
  std::unordered_map<std::string, std::string> ids;      // the analyzer's statement id -> the program's typed id
  sk::Refs refs;
  stream::Options so;
  stream::Ingest in(so, [&](const stream::Part& part) {
    s.add_part(part);
    text_of[sk::unhex(rec::sha1_hex(part.text))] = part.text;
    for (auto& kv : sk::typed_ids(part.record)) ids.insert(kv);
  }, [&](const stream::Doc&) { s.add_doc(); });
  for (auto& st : demo_ingest()) {
    refs.add(st[1]);
    in.begin(st[1]);
    in.feed(st[4].data(), st[4].size());
    in.end("");
  }
  in.finish();
  const std::string w = s.write();
  sk::Program p;
  std::string why;
  if (!sk::read(w, p, why)) return "{\"error\":" + jquote("the program does not read back: " + why) + "}";
  auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
  GoldenOn on;
  on.name = "a meaning program of the demo sources (" + std::to_string(p.wire) + " bytes for " + std::to_string(p.t.bytes) + " bytes of text, " +
            std::to_string(p.facts.size()) + " facts)";
  on.load = [&] { sk::expand(p, g_kb, refs); };
  on.citer = sk::citer(p, "main");
  // the presets' hypotheses (counterfactual "preset:<id>"): their statements' words, as the case gives them
  std::unordered_map<uint64_t, std::pair<std::string, std::string>> extra;
  for (auto& x : kPresets) {
    std::string ref, text;
    if (preset_source(x.id, ref, text)) sk::typed_texts(text, ref, extra);
  }
  on.arg = [&](const std::string& a) {
    std::string o;
    for (size_t i = 0; i < a.size();) {
      if (i + 16 <= a.size() && (i == 0 || !hex(a[i - 1])) && (i + 16 == a.size() || !hex(a[i + 16]))) {
        bool all = true;
        for (size_t j = i; j < i + 16 && all; j++) all = hex(a[j]);
        auto it = all ? ids.find(a.substr(i, 16)) : ids.end();
        if (it != ids.end()) { o += it->second; i += 16; continue; }
      }
      o += a[i++];
    }
    return o;
  };
  on.show = [&](const std::string& answer) {
    return sk::display(answer, [&](uint64_t k, std::string& out) {
      auto it = p.by_key.find(k);
      if (it == p.by_key.end()) {
        auto x = extra.find(k);
        if (x == extra.end() || x->second.first.empty()) return false;
        out = x->second.first;
        return true;
      }
      const sk::PFact& f = p.facts[it->second];
      auto t = text_of.find(p.srcs[f.src].sha1);
      if (t == text_of.end() || (size_t)f.off + f.len > t->second.size()) return false;
      out = t->second.substr(f.off, f.len);
      return true;
    });
  };
  return golden_run(only, &on);
}

}  // namespace
