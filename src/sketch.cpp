// The meaning program: a corpus's meaning in a thousandth of its bytes, as one .synprog of QPU circuits (format 12, profile 3
// "synaptic-sketch"), compiled ahead so a reader loads it and runs it. It is a text circuit in the manner of DisCoCirc
// (Coecke 2019; Laakkonen, Meichanetzidis and Coecke 2024): every entity the text names is a wire, every relation the text
// states between two of them is a gate on their two wires. The circuit is stored in an order of its own (structural: by
// relation and names), not the text's. Nothing in it is learned or counted: a gate is fixed by its relation's code, never by data.
//
// Grammar is not meaning. The readers use grammar to read: word order, voice ("designed" / "was designed by"), number
// ("poodles"), determiners ("the", "a"), capital letters, which verb or phrase the text chose ("is a type of" / "is a"). Then
// they forget it. What reaches the program is the meaning only: the relation, its two names, negation, whether it is stated
// as possible ("may"), figures, dates, and what each name names: one individual (Paris, Marie Curie, Bill) or a kind of thing
// (a city, a dog, a bill), two things however the text spelled them. A name carries no word class (whether the text
// capitalised it or put "the" before it is how the reader told); a gate carries no mark of how it was worded; a figure keeps
// its attribute, not the word the text named it with ("uptime" is availability). A sentence about one particular thing the
// text does not name ("the city was a trading centre") says nothing of the kind, and gives no gate. So the same facts said
// with other words give the same gates.
//
// What it keeps. Two deterministic readers feed it. The prose reader (src/prose.cpp) reads each sentence as facts: a relation
// between two names (is_a, part_of, member_of, located_in, capital_of, born_in, owns, ...), negated or hedged as the sentence
// says ("X includes Y" and "Y belongs to X": Y is among X, member_of, since the words do not say whether as a kind, a part or
// a member; "X owns Y": a possession). The analyzer reads each statement as a typed fact: its section, modality, negation,
// status, confidence, the entities it names, every figure it states (value, unit, comparator, attribute, statistic), its
// relations, scope, people, standards, budget, trade-off and evidence. Every closed value is a code of the engine's
// compiled-in vocabulary (kVocab, units()); entities, regions, clients, dates, workspaces and standards are names. No text is
// kept: no words, no word codes, no sentence or wording hashes.
//
// Identity, not frequency. Two statements with the same fields are one gate: a statement read again is the gate already held
// (it keeps the versions that state it); nothing is counted. Memory is bounded: the writer holds at most a fixed number of
// gates (more as more text is read, up to a ceiling); past twice that it keeps the ones that go first in the program's order
// and lets the others go. The program's order is structural and fixed: by tier (the prose reader's relations, then the
// analyzer's relations and figures, then its other typed facts, then mentions), then by how the gate joins the circuit
// (first a relation whose subject or object is an end of another gate of the same conformal space, then one that shares a
// wire with another gate, then an island: each "is another gate there", never "how many"), then by identity (the fact's
// 64-bit key, which no count or frequency enters). As many as fit in the text's bytes / ratio (1000 by default; never under
// 4 KiB) are written, relation gates first, by relation, object and subject. A plain relation that another path of the
// geometry already gives is not written: running the program gives it back.
//
// Expansion, by conformal maps. Each relation that has a conformal meaning (kGateDefs, written in the geometry column) is a
// map in conformal geometric algebra: the object's wire carries spheres (CGA dual spheres c + e0 + (c^2 - r^2)/2 einf) in
// one of two spaces (PLACE, KIND), and the gate applies a versor, a dilator and a translator T·D, taking the object's sphere
// onto a sphere inside it (located_in, capital_of, is_a: the subject's own sphere, or a meet sphere where the subject's
// containers' scopes overlap) or onto a point in it (part_of, born_in, died_in, lives_in, found_in: a mark). The relation
// alone decides which, never how the text said it. A sphere's radius is its scope, 2·3^h for the h levels of spheres it
// holds, so a concept is as large as what lies in it; a concept is its own sphere and its meet spheres, and how two concepts
// relate is read off how their spheres meet: one in the other (all of it is the other), crossing (some of each is the
// other: they share what lies in both, and neither lies in the other), apart. Coordinates are exact integers (inner
// products in 128 bits). Running the program (run_program) builds the geometry from the whole set of gates, in an order
// fixed by the names and the gates' identities, so any order of the gates builds the same spheres and points; then it reads
// what holds off the geometry: x relates to every sphere its own sphere or its points lie in, tested by the conformal inner
// product (2 s_a·s_b = r_a^2 + r_b^2 - |c_a - c_b|^2 >= 2 r_a r_b, r_a <= r_b), exact (it holds or it does not: no
// probability, no threshold). A hedged gate gives a hedged point and what it gives is hedged; a negated gate places nothing,
// and a negated gate whose positive the geometry gives is a contradiction. Each derived fact keeps the gates it was read
// through.
//
// No reference to the source. The program holds the meaning alone: entities' names (its wires), the relations and typed
// fields between them (its gates), the gates' geometry and the documents' versions. It keeps no offset, length, line or
// SHA-1 of the text, no hash of its parts, no order of the text: nothing in it points back into the text, and nothing it does
// needs the text. A reader that has the text and wants a gate's sentence reads the text again with the same readers and finds
// the statement whose identity is the gate's (the identity is of the names and codes, so it is the same however often read).
//
// Versions. Each document put is a version (a global sequence number, its time, the date it applies from, its context and
// workspace); a document is named by the first 8 bytes of its ref's SHA-1, never by the ref, so a later version of it, put
// in a later session, continues it. A gate keeps its witnesses: for up to two documents, the first and the last version it
// was stated in (a newer version that no longer states it ends it). A dataset row is no document: its gates have no version.
//
// Wire format (little endian)
//   header   "SYNP", 13, profile 3, flags (1: deflate; 2: signed), 0, CRC-32 of those 8
//   frame    body length, payload length (LEB128), the payload (the body, DEFLATE when flag 1), the SHA-256 of every byte
//            before it; when signed, then the signer's Ed25519 public key (32 bytes) and its signature of that digest (64)
//   body     totals (LEB128: text bytes read, documents, parts, statements, whether a gate was let go (0 or 1), the analyzer
//            version, the part size, versions put, then the counts of relation gates, typed gates, names, versions,
//            documents), the previous program's digest (zero for the first), then the columns, each its length then its bytes:
//              names    the wires' names in containment order (wire_before: kinds first, then every other name; each by
//                       its name read from its end, so a name follows the names it ends with), each the count of bytes it
//                       shares at its end with the name before it (LEB128), then the bytes it adds before them, then NUL
//              types    one byte each: 0 a label, 1 a standard, 2 an entity (one individual), 2 + the code of "concept" a
//                       kind of thing, 2 + an entity type's vocabulary code (the analyzer's: a service, a person, ...)
//              facts    per typed gate: its typed fields (put_st), names as indices; flags only 1 review, 2 an update, 8 prose
//              wit      per gate, in circuit order: witnesses (count; each its first version, and its last as a delta from the
//                       first)
//              versions per version (in put order): document, sequence (delta), time (zigzag delta), the names of the date it
//                       applies from, its context and workspace (index + 1, 0 none), its context kind (vocabulary code)
//              docs     per document: 8 bytes (its ref's SHA-1, first 8), its latest version
//              circuit  the relation gates in order of relation (vocabulary code), object wire and subject wire, as four
//                       parts, each its length then its bytes (put_rows): runs (their number; per run of one relation its
//                       code and its count of gates), objects (per gate: the first of a run as it is, each next as the
//                       zigzag difference from the one before), subjects (per gate: as it is when its object is not the
//                       one before's, else the difference from the one before's), flags (a byte each: 1 negated, 2
//                       hedged). The typed gates (the facts column) follow the relation gates, in the facts column's order.
//              geometry the gates' conformal meaning (kGateDefs): count; per relation with one, its code, the relation a
//                       containment gives, its space (1 PLACE, 2 KIND), its role (1 place: an individual's sphere, a
//                       kind's point; 2 kind: a kind's sphere, an individual's point; 3 a point), and
//                       whether the sphere it is placed in gives that relation (1) or only those beyond (0)
// The vocabulary and the units are compiled in and never written.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <numeric>
#include <queue>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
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
    // the lexicon's words for measured attributes (src/meaning.cpp attribute_near): no longer written (a figure keeps its attribute,
    // not the word the text named it with); kept so that every code after them keeps its number
    "latencies", "response time", "load time", "caching", "cached", "expiry", "expiration", "timeouts", "error rate", "failure rate",
    "errors", "uptime", "retain", "retained", "kept", "keep", "costs", "price", "spend", "ram", "heap", "storage", "disk", "retry",
    "time to first token", "time-to-first-token", "inter-token latency", "tpot", "tokens per second", "tokens/s", "gpu memory",
    "eval score", "score", "accuracy", "pass rate", "win rate", "acceptance rate", "hit rate", "cache hit rate", "context length",
    "context window", "batch size", "budget",
    // the prose reader's relations (src/prose.cpp kRels; "part_of", "uses" and "owns" are above), "named" (no longer used) and
    // "concept" (its code is the type of a kind: kind_type()), the attributes of its figures
    "named", "concept", "is_a", "same_as", "has_part", "member_of", "made_of", "located_in", "capital_of", "seat_of", "borders", "flows_into",
    "lives_in", "found_in", "born_in", "died_in", "born", "died", "child_of", "parent_of", "spouse_of", "leader_of", "founded",
    "wrote", "created", "invented", "discovered", "built", "designed", "developed", "works_for", "studied_at", "won", "defeated",
    "causes", "prevents", "increases", "decreases", "affects", "requires", "produces", "converts", "absorbs", "releases", "eats",
    "protects", "controls", "transports", "stores", "used_for", "connects", "treats", "infects", "orbits", "named_after",
    "occurred", "supports", "opposes", "influenced", "quantity", "count", "population", "area", "length",
    "height", "width", "depth", "mass", "temperature", "speed", "age", "distance", "duration", "volume", "diameter", "percentage",
    "elevation", "density", "energy", "power", "pressure", "frequency"};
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
    // the prose reader's units (src/prose.cpp kUnits, as prose_unit names them); "date" is a day as yyyymmdd (00 for not said)
    for (const char* s : {"km", "m", "cm", "mm", "mi", "ft", "in", "kg", "g", "lb", "t", "km2", "mi2", "ha", "acre", "°C", "°F", "K", "km/h",
                          "mph", "m/s", "l", "ml", "gal", "GBP", "people", "W", "kW", "MW", "J", "kcal", "Hz", "MHz", "GHz", "Pa", "kPa",
                          "atm", "m2", "ft2", "m3", "ly", "AU", "mg", "mm2", "date"}) add(s);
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
// A name as a name, without what the page put around it: quotes, apostrophes, brackets with nothing in them, marks and
// symbols ("France’" France, "Japan,‡" Japan, "Africa.()" Africa, "• root bark" root bark). An abbreviation keeps its dot
// ("U.S."), a balanced bracket its contents ("Service (EU)"), "C++" and "C#" their marks. A pronoun or an owner's word
// ("she", "Their wall") names nothing: empty.
std::string clean_name(const std::string& in) {
  auto cp_at = [](const std::string& x, size_t i, size_t& n) -> uint32_t {
    const unsigned char c = (unsigned char)x[i];
    n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (i + n > x.size()) { n = 1; return c; }
    if (n == 1) return c;
    uint32_t v = c & (n == 2 ? 0x1F : n == 3 ? 0x0F : 0x07);
    for (size_t k = 1; k < n; k++) v = v << 6 | ((unsigned char)x[i + k] & 0x3F);
    return v;
  };
  auto junk = [](uint32_t c) {
    if (c < 0x80) return !isalnum((int)c);
    return (c >= 0x80 && c <= 0xBF) || c == 0xD7 || c == 0xF7 || (c >= 0x2000 && c <= 0x2BFF) || (c >= 0x3000 && c <= 0x303F) ||
           (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF || c == 0xFFFC || c == 0xFFFD || (c >= 0x1F000 && c <= 0x1FAFF);
  };
  std::string x = in;
  for (bool again = true; again && !x.empty();) {
    again = false;
    // the front
    size_t n = 0;
    if (junk(cp_at(x, 0, n))) { x.erase(0, n); again = true; continue; }
    // the back: the last code point
    size_t b = x.size() - 1;
    while (b > 0 && ((unsigned char)x[b] & 0xC0) == 0x80) b--;
    const uint32_t c = cp_at(x, b, n);
    if (!junk(c)) continue;
    if (c == ')') {
      const size_t o = x.rfind('(');
      bool inside = false;
      if (o != std::string::npos) for (size_t k = o + 1; k < b; k++) inside |= isalnum((unsigned char)x[k]) || (unsigned char)x[k] >= 0xC0;
      if (inside) continue;
    }
    if ((c == '+' || c == '#') && b > 0 && (isalnum((unsigned char)x[b - 1]) || x[b - 1] == '+')) continue;
    if (c == '.' && b >= 2 && isupper((unsigned char)x[b - 1]) && x[b - 2] == '.') continue;
    x.erase(b);
    again = true;
  }
  if (x.empty()) return x;
  static const char* const pron[] = {"i", "me", "my", "mine", "myself", "you", "your", "yours", "he", "him", "his", "she", "her", "hers",
                                     "it", "its", "we", "us", "our", "ours", "they", "them", "their", "theirs", "this", "that", "these",
                                     "those", "who", "whom", "whose", "which", "what"};
  bool caps = x.size() > 1;
  for (unsigned char c : x) if (islower(c)) caps = false;
  if (!caps) {
    const size_t sp = x.find(' ');
    std::string w = x.substr(0, sp);
    for (auto& c : w) c = (char)tolower((unsigned char)c);
    static const char* const owner[] = {"my", "your", "his", "her", "its", "our", "their"};
    for (auto p : pron) if (sp == std::string::npos && w == p) return std::string();
    for (auto p : owner) if (sp != std::string::npos && w == p) return std::string();
  }
  return x;
}
// A name that names something: two letters at least.
bool named(const std::string& name) {
  int letters = 0;
  for (unsigned char c : name) letters += isalpha(c) || c >= 0xC0;
  return letters >= 2;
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
// The values of the two words a row can carry, looked up once: the first thread to ask stores the value, and any other that
// asks meanwhile stores the same one (no guard, no lock).
inline Val hyp_val() {
  static std::atomic<Val> v{0};
  Val x = v.load(std::memory_order_relaxed);
  if (!x) { x = (Val)(vocab_code("hypothetical") << 1); v.store(x, std::memory_order_relaxed); }
  return x;
}
inline Val not_val() {
  static std::atomic<Val> v{0};
  Val x = v.load(std::memory_order_relaxed);
  if (!x) { x = (Val)(vocab_code("not") << 1); v.store(x, std::memory_order_relaxed); }
  return x;
}
enum : uint8_t { T_LABEL = 0, T_STANDARD = 1, T_ENTITY = 2 };  // a name's type byte: 2 + the entity type's code for an entity
// The type of an entity that is a kind of thing (a dog, a city, water), not one individual (Paris, Marie Curie): 2 + the code of
// "concept" (a type is one byte, so a code appended past 253 would not fit). Shown as "kind".
// (an actor::Lazy, as every value made on first use here: a function-local static is guarded by a lock)
inline uint8_t kind_type() { static actor::Lazy<const uint8_t> t; return t([] { return (uint8_t)(T_ENTITY + vocab_code("concept")); }); }
// fl: 1 approx, 2 delta. A figure is its attribute, statistic, unit, comparator and value: not the word the text named the
// attribute with ("latencies", "response time" and "latency" are one attribute).
struct Qt { uint32_t unit = 0; Val about = 0, stat = 0; uint8_t cmp = 0, fl = 0; int64_t m = 0; int e = 0; };
struct Rl { Val pred = 0, mod = 0, neg = 0; uint8_t rev = 0, match = 0, w = 100; uint32_t s = 0, o = 0; };   // match: bits of kMatch
struct Sc { uint8_t dim = 0, qual = 0; Val v = 0; };  // qual: a cohort the statement qualifies ("returning users": users, qualified)
struct Ac { uint32_t name = 0; Val role = 0; };
struct Bg { Val kind = 0, metric = 0, stat = 0; int32_t margin = -1; int32_t qi = -1; };  // margin: percent × 100; qi: its figure
struct Td { std::vector<Val> opts, affects; Val fid = 0, basis = 0, inter = 0; };
struct Ev { Val kind = 0, claim = 0; uint32_t name = 0; };  // name: ref + 1, 0 none
enum : uint8_t { FL_REVIEW = 1, FL_UPD = 2, FL_PROSE = 8 };  // flags; touch bits are kept apart.
// FL_REVIEW: the analyzer asks for it to be reviewed. FL_UPD: it states a change (what was so is so no longer). FL_PROSE: read
// by the prose reader. No flag says how the text worded it: a determiner, a capital letter, the verb or phrase the text chose,
// how many negation words it used are grammar, the reader's, and none reaches the program.
constexpr uint8_t kFlags = FL_REVIEW | FL_UPD | FL_PROSE;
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
  if (s.flags || s.touch) o.u((uint64_t)s.flags | (uint64_t)s.touch << 7);  // flags in 7 bits, then the 3 touch bits
  o.u(s.ents.size() | s.q.size() << 4 | s.r.size() << 7);  // fewer than 16 entities, 8 figures, 4 relations
  for (uint32_t e : s.ents) name(o, e);
  const size_t nn = std::min(s.nums.size(), kMaxNums);
  o.u(nn);
  for (size_t i = 0; i < nn; i++) { o.z(s.nums[i].first); o.z(s.nums[i].second); }
  for (auto& q : s.q) {
    o.u(q.unit); o.b += (char)(q.cmp | q.fl << 4);
    put_val(o, q.about, name); put_val(o, q.stat, name);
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
  // whether the evidence names a source (1), then the name: never the slot it sits in, which would make a statement's identity
  // depend on where its name was put (readers take any value but 0 as "named", as programs before 3.8 wrote the slot)
  if (s.he) { put_val(o, s.ev.kind, name); put_val(o, s.ev.claim, name); o.u(s.ev.name ? 1 : 0); if (s.ev.name) name(o, s.ev.name - 1); }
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
  if (h & 64) {
    const uint64_t f = in.u();
    if (f >> 10 || (f & 127 & ~kFlags)) return in.ok = false;
    s.flags = (uint8_t)(f & 127); s.touch = (uint8_t)(f >> 7);
  }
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
    if (b >> 6) return in.ok = false;
    q.cmp = b & 15; q.fl = (b >> 4) & 3;
    q.about = val(); q.stat = val();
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
  for (auto& q : s.q) { v(q.about); v(q.stat); }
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
  for (auto& q : s.q) { v(q.about); v(q.stat); }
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
// id_key: the key of an entity's or a kind's name from its canonical id (made once).
uint64_t id_key(std::string id, uint8_t type) {
  // a kind and an individual of the same words are two things (a bill, Bill): two wires
  if (type == kind_type()) id += "\x01kind";
  return rec::fnv64(id.data(), id.size());
}
uint64_t name_key(const std::string& s, uint8_t type) {
  if (type >= T_ENTITY || type == kind_type()) return id_key(canon_id(s), type);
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
  s.nums.clear(); s.sc.clear(); s.vf = 0; s.flags &= (uint8_t)~FL_UPD; s.touch = 0;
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
  std::vector<uint64_t> k;  // each name's key (name_key)
  std::unordered_map<uint64_t, uint32_t> at;
  uint32_t ref(const std::string& s, uint8_t type) {
    const uint64_t key = name_key(s, type);
    auto it = at.find(key);
    if (it != at.end()) return it->second;
    at.emplace(key, (uint32_t)v.size());
    v.push_back({s, type});
    k.push_back(key);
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
// A record's statements (the analyzer's typed record, src/meaning.cpp ARec), each as typed fields, with the span it was read
// at; statements counts every statement entry read. Statements that name nothing and state nothing typed are passed over:
// without their words they say nothing. The record is read as it is: no JSON is written or read on the way.
struct Read { St s; uint64_t off = 0, len = 0, line = 0; const std::string* id = nullptr; };  // line: in the part, from 1; id: the analyzer's statement id, in the record
// A figure as the record's JSON gives it back: a confidence or a weight to 2 decimals, a value to 10 digits (so a record read
// typed and one read from its JSON give the same gates).
double as_2f(double v) { char b[40]; snprintf(b, sizeof b, "%.2f", v); return strtod(b, nullptr); }
double as_10g(double v) { char b[40]; snprintf(b, sizeof b, "%.10g", v); return strtod(b, nullptr); }
template <class F> void record_statements(const ARec& r, NameTab& n, uint64_t& statements, F&& each) {
  auto f2 = [&](double v) { return r.raw_figures ? as_2f(v) : v; };
  auto f10 = [&](double v) { return r.raw_figures ? as_10g(v) : v; };
  std::unordered_map<std::string_view, std::pair<std::string, uint8_t>> ents;  // id -> name, entity type code
  for (const AEnt& e : r.ents) {
    std::string nm = clean_name(e.name);
    if (!named(nm)) continue;
    const uint32_t tc = vocab_code(e.type);
    ents[e.id] = {std::move(nm), (uint8_t)std::min<uint32_t>(253, T_ENTITY + (tc ? tc : vocab_code("unknown")))};
  }
  auto ent = [&](const std::string& id, const std::string& fallback, uint32_t& out) {
    auto it = ents.find(id);
    if (it != ents.end()) { out = n.ref(it->second.first, it->second.second); return true; }
    const std::string nm = clean_name(!fallback.empty() ? fallback : id);
    if (!named(nm)) return false;
    out = n.ref(nm, (uint8_t)(T_ENTITY + vocab_code("unknown")));
    return true;
  };
  // relationships by statement id (a statement's relation shares its id)
  std::unordered_map<std::string_view, std::vector<const ARel*>> rels;
  for (const ARel& x : r.rels) rels[x.id].push_back(&x);
  static const char kSecs[4] = {'x', 'c', 'd', 'k'};  // removed, claims, decisions, caveats
  for (int sec = 0; sec < 4; sec++) {
    if (sec == 0 && !r.removed_listed) continue;
    for (const AStmt& c : r.stmts) {
      if (c.bucket != kSecs[sec]) continue;
      statements++;
      Read rd;
      St& s = rd.s;
      s.sec = (uint8_t)sec;
      rd.id = &c.id;
      const char* dflt = sec == 2 ? "decided" : sec == 3 ? "caveat" : "observed";
      if (!c.modality.empty() && c.modality != dflt) s.mod = val_of(c.modality, n);
      if (c.has_neg) s.neg = val_of(c.negation.empty() ? std::string("not") : c.negation, n);
      if (!c.status.empty() && c.status != "active") s.status = val_of(c.status, n);
      s.conf = (uint8_t)std::max(0.0, std::min(255.0, std::round(f2(c.conf) * 100)));
      if (c.review) s.flags |= FL_REVIEW;
      const std::string& text = c.text;
      const Scope& scope = c.scope;
      // The readings of its words, as bits and numbers.
      const Skel k = skeleton(text, scope);
      if (update_words(text)) s.flags |= FL_UPD;
      s.touch = match_bits(touched_conditions(text));
      // what versions what a loop feeds: a meaning (retrained, nightly, weekly, daily, each release, versioned, offline), not the
      // word the text used ("fine-tuned", "every release", "next version")
      std::string gw = gate_word(text);
      if (gw == "fine-tun") gw = "retrain";
      else if (gw == "every release") gw = "each release";
      else if (gw == "next version" || gw == "new version") gw = "versioned";
      if (!gw.empty()) s.gate = val_of(gw, n);
      for (size_t a = 0; a < k.nums.size();) {
        size_t e = k.nums.find(',', a);
        if (e == std::string::npos) e = k.nums.size();
        int64_t m; int ex;
        if (s.nums.size() < kMaxNums && written_number(k.nums.substr(a, e - a), m, ex)) s.nums.push_back({m, ex});
        a = e + 1;
      }
      for (const std::string& t : c.eids) {
        uint32_t e;
        if (!ent(t, t, e)) continue;
        if (std::find(s.ents.begin(), s.ents.end(), e) == s.ents.end() && s.ents.size() < 15) s.ents.push_back(e);
      }
      for (const Quantity& x : c.qs) {
        if (s.q.size() >= 7) continue;
        Qt q;
        q.unit = unit_code(x.unit);
        for (uint8_t i = 0; i < 5; i++) if (x.comparator == kCmpStr[i]) q.cmp = i;
        q.about = val_of(x.about, n);
        q.stat = val_of(x.stat, n);
        q.fl = (uint8_t)((x.approx ? 1 : 0) | (x.delta ? 2 : 0));
        decimal(f10(x.value), q.m, q.e);
        s.q.push_back(q);
      }
      if (auto ri = rels.find(c.id); ri != rels.end())
        for (const ARel* xp : ri->second) {
          const ARel& x = *xp;
          Rl rl;
          if (s.r.size() >= 3 || !ent(x.subject_id, x.subject, rl.s) || !ent(x.object_id, x.object, rl.o)) continue;
          rl.pred = val_of(x.predicate, n);
          if (!x.modality.empty() && x.modality != "observed") rl.mod = val_of(x.modality, n);
          if (x.has_neg) rl.neg = val_of(x.negation.empty() ? std::string("not") : x.negation, n);
          rl.rev = x.reverse;
          rl.w = (uint8_t)std::max(0.0, std::min(255.0, std::round(f2(x.weight) * 100)));
          rl.match = match_bits(x.match);
          s.r.push_back(rl);
        }
      scope_items(scope, n, s.sc);
      if (s.sc.size() > kMaxList) s.sc.resize(kMaxList);
      for (const AActor& x : c.actors) {
        uint32_t e;
        if (s.ac.size() >= kMaxList || !ent(x.id, x.name, e)) continue;
        s.ac.push_back({e, val_of(x.role, n)});
      }
      for (const std::string& x : c.standards) if (s.stds.size() < kMaxList && !x.empty()) s.stds.push_back(n.ref(x, T_STANDARD));
      if (c.hb) {
        s.hb = true;
        s.b.kind = val_of(c.b.kind, n); s.b.metric = val_of(c.b.metric, n); s.b.stat = val_of(c.b.stat, n);
        if (c.b.has_margin) s.b.margin = (int32_t)std::round(f10(c.b.margin) * 100);
        for (size_t i = 0; i < c.qs.size() && i < s.q.size(); i++) if (c.qs[i].text == c.b.quantity) { s.b.qi = (int32_t)i; break; }
      }
      if (c.ht) {
        s.ht = true;
        for (auto& x : c.t.opts) if (s.t.opts.size() < kMaxOpts) s.t.opts.push_back(val_of(x, n));
        for (auto& x : c.t.affects) if (s.t.affects.size() < kMaxOpts) s.t.affects.push_back(val_of(x, n));
        s.t.fid = val_of(c.t.fidelity, n); s.t.basis = val_of(c.t.basis, n); s.t.inter = val_of(c.t.interaction, n);
      }
      if (c.he) {
        s.he = true;
        s.ev.kind = val_of(c.ev.kind, n); s.ev.claim = val_of(c.ev.claim, n);
        if (!c.ev.name.empty()) s.ev.name = n.ref(c.ev.name, T_LABEL) + 1;
      }
      const std::string& vf = c.own_vf ? c.valid_from : r.applies;
      if (!vf.empty() && vf != r.applies) s.vf = n.ref(vf, T_LABEL) + 1;
      // Entities in key order, so a statement's set of entities is one fact however it lists them.
      std::sort(s.ents.begin(), s.ents.end(), [&](uint32_t a, uint32_t b) { return n.k[a] < n.k[b]; });
      if (s.ents.empty() && s.q.empty() && s.r.empty() && s.ac.empty() && s.stds.empty() && !s.hb && !s.ht && !s.he) continue;
      rd.off = c.prov.offset; rd.len = c.prov.length;
      rd.line = c.prov.line >= 1 ? (uint64_t)c.prov.line : 0;
      each(rd);
    }
  }
}
// A record given as JSON (analyze_impl's, or one a caller holds) as the typed record it writes: what record_statements reads.
ARec record_of_json(const J& r) {
  ARec a;
  a.raw_figures = false;
  a.removed_listed = true;
  const J& src = r.at("source");
  a.applies = src.at("applies").s;
  const J& cx = src.at("context");
  a.ctx_name = cx.at("name").t == 's' ? cx.at("name").s : std::string();
  a.has_ctx_kind = cx.at("kind").t == 's';
  a.ctx_kind = cx.at("kind").s;
  a.workspace = src.at("workspace").t == 's' ? src.at("workspace").s : std::string();
  for (auto& e : r.at("entities").a)
    if (e.t == 'o') a.ents.push_back({e.at("id").s, e.at("name").s, e.at("type").s, {}, {}});
  auto prov = [](const J& pv, AProv& o) {
    o.offset = (size_t)pv.at("offset").d; o.length = (size_t)pv.at("length").d;
    o.line = pv.at("line").t == 'd' && pv.at("line").d >= 1 ? (int)pv.at("line").d : 0;
  };
  for (auto& x : r.at("relationships").a) {
    if (x.t != 'o') continue;
    ARel rl;
    rl.id = x.at("id").s;
    rl.subject = x.at("subject").s; rl.subject_id = x.at("subject_id").s;
    rl.object = x.at("object").s; rl.object_id = x.at("object_id").s;
    rl.predicate = x.at("predicate").s;
    rl.modality = x.at("modality").s;
    rl.has_neg = x.at("polarity").s == "negative";
    rl.negation = x.at("negation").s;
    rl.reverse = x.at("direction").s == "reverse";
    rl.weight = x.at("weight").t == 'd' ? x.at("weight").d : 1.0;
    for (auto& y : x.at("match").a) rl.match.push_back(y.s);
    rl.has_match = !rl.match.empty();
    prov(x.at("provenance"), rl.prov);
    a.rels.push_back(std::move(rl));
  }
  static const char* const secs[4] = {"removed", "claims", "decisions", "caveats"};
  static const char kSecs[4] = {'x', 'c', 'd', 'k'};
  for (int sec = 0; sec < 4; sec++)
    for (auto& c : r.at(secs[sec]).a) {
      if (c.t != 'o') continue;
      AStmt st;
      st.bucket = kSecs[sec];
      st.id = c.at("id").s;
      st.modality = c.at("modality").s;
      st.has_neg = c.at("polarity").s == "negative";
      st.negation = c.at("negation").s;
      st.status = c.at("status").s;
      st.conf = c.at("confidence").d;
      st.review = c.at("review_needed").t == 'b' && c.at("review_needed").d;
      st.text = c.at("claim").s;
      st.scope = scope_of_json(c.at("scope"));
      const J& ids = c.at("entity_ids");
      for (auto& t : ids.t == 'a' ? ids.a : c.at("tags").a) if (t.t == 's') st.eids.push_back(t.s);
      for (auto& x : c.at("quantities").a) {
        if (x.t != 'o') continue;
        Quantity q;
        q.text = x.at("text").s; q.unit = x.at("unit").s; q.comparator = x.at("comparator").s; q.about = x.at("about").s; q.stat = x.at("stat").s;
        q.approx = x.at("approx").t == 'b' && x.at("approx").d;
        q.delta = x.at("delta").t == 'b' && x.at("delta").d;
        q.value = x.at("value").d;
        st.qs.push_back(std::move(q));
      }
      for (auto& x : c.at("actors").a) if (x.t == 'o') st.actors.push_back({x.at("name").s, x.at("id").s, x.at("role").s, {}, false});
      for (auto& x : c.at("standards").a) if (x.t == 's') st.standards.push_back(x.s);
      if (c.at("budget").t == 'o') {
        const J& b = c.at("budget");
        st.hb = true;
        st.b.kind = b.at("kind").s; st.b.metric = b.at("metric").s; st.b.stat = b.at("stat").s; st.b.quantity = b.at("quantity").s;
        st.b.has_margin = b.at("margin_pct").t == 'd';
        st.b.margin = b.at("margin_pct").d;
      }
      if (c.at("tradeoff").t == 'o') {
        const J& t = c.at("tradeoff");
        st.ht = true;
        for (auto& x : t.at("optimizations").a) st.t.opts.push_back(x.s);
        for (auto& x : t.at("affects").a) st.t.affects.push_back(x.s);
        st.t.fidelity = t.at("fidelity_impact").s; st.t.basis = t.at("fidelity_basis").s; st.t.interaction = t.at("interaction").s;
      }
      if (c.at("evidence").t == 'o') {
        const J& x = c.at("evidence");
        st.he = true;
        st.ev.kind = x.at("kind").s; st.ev.claim = x.at("claim").s; st.ev.name = x.at("name").s;
      }
      st.valid_from = c.at("valid_from").s;
      st.own_vf = st.valid_from != a.applies;
      prov(c.at("provenance"), st.prov);
      a.stmts.push_back(std::move(st));
    }
  return a;
}

// cut: 1 when a gate read was let go (the writer's bound on memory, or the program's budget), in this program or one it
// continues; 0 when the program holds every gate read.
struct Totals { uint64_t bytes = 0, docs = 0, parts = 0, stmts = 0, cut = 0, analyzer = 0, part_size = 0, versions = 0; };

// ---------------------------------------------------------------- the program as read
struct Wit { uint32_t first = 0, last = 0; };  // versions
struct PFact {
  St s;
  uint64_t key = 0;
  std::vector<Wit> wit;
  // A fact the program's geometry gave when it was run: no source of its own; the gates it was read through.
  bool derived = false;
  uint8_t rule = 0;                     // its gate definition (Program::defs); a D_SOME fact has none
  uint8_t how = 0;                      // D_GEO, D_NAME, D_SOME, D_SOMEO, D_FLAT, D_RDEN or D_REV (below)
  uint32_t dist = UINT32_MAX;           // once run, the relative geodesic distance (scope_gap()) of its subject's sphere (a point's:
                                        // the sphere it lies in) and the sphere of its object that holds it: a gate the geometry
                                        // placed (a point: 0) and a D_GEO fact; UINT32_MAX for the rest (no sphere to measure)
  uint32_t from[2] = {0, 0};            // the gate that placed its subject, and the last gate on the way to its object
  std::vector<uint32_t> via;            // the facts it is read through: D_GEO, every gate the containment passes through, from the
                                        // subject's out; D_NAME, none (its kinds' names alone), or "x is_a c" and c's containment by
                                        // name; D_SOME, the gate and its subject's containment; D_SOMEO, the gate and its
                                        // object's containment; D_FLAT, its subject's way into the concept on one side of the
                                        // denial's flat, then the denial; D_RDEN, the way of the end read into its concept, then
                                        // the denial; D_REV, the gate reversed
  bool hedged() const { return s.mod == hyp_val(); }
};
// How a derived fact was read: D_GEO, off the spheres and points its gates placed (a relation a containment gives); D_NAME, a
// kind in the kind its name narrows, and what lies in it (containment by name: name_heads, NameChains); D_SOME, what a thing in a concept's sphere is said to do,
// read up one sphere as what some of the concept does ("some K R y": the concept's sphere holds an end of the gate's point pair);
// D_SOMEO, the same read from the gate's other end, its object up one sphere ("x R some K": "smoking causes lung cancer", lung
// cancer in cancer, gives "smoking causes some cancer"); D_FLAT, a denial read off its flat: "S not is_a O" is the plane σS − σO
// (the radical plane of the two spheres, a dual vector with no e0 part), and what lies on one side of it, in one of the two
// concepts, is denied the other ("a blue whale is a whale", "a whale is not a fish": "blue whale not is_a fish"; "a shark is a
// fish": "shark not is_a whale").
// D_RDEN, a denial of a place relation read down the place spheres of its object: "S not R O" denies S R every place in O's
// place spheres ("Marie Curie was not born in France", "Lyon is in France": "Marie Curie not born_in Lyon"); D_REV, a
// relation gate's point pair reversed, x∧y read as y∧x, by the schema's relations that read both ways or read each other
// from the other end ("Benares same_as Varanasi": "Varanasi same_as Benares"; "x child_of y": "y parent_of x").
enum : uint8_t { D_GEO = 0, D_NAME = 1, D_SOME = 2, D_SOMEO = 3, D_FLAT = 4, D_RDEN = 5, D_REV = 6 };
constexpr uint8_t kHows = 7;
// A D_SOME fact's identity: its statement's ("K R y"), marked, since "some K R y" is not "K R y"; a D_SOMEO fact's, marked
// otherwise ("x R some K" is neither "x R K" nor "some x R K"). A D_FLAT, D_RDEN or D_REV fact's is its statement's, as
// stated.
constexpr uint64_t kSomeKey = 0x50D3C0F7A1E4B29Bull, kSomeOKey = 0x7C1B94E2D05A3F61ull;
// Containment by name: a kind whose name is another kind's name with words before it ("severe pneumonia", "pneumonia") lies
// in that kind, the kind it narrows; its head is the longest such end that names one of the kinds given. A meaning of the
// names alone: the name of a kind of thing is its head kind narrowed (src/prose.cpp's kind names: a head noun with at most two
// modifiers), so its sphere lies in the head's, where it crosses whatever else holds it. kinds: the wires that are kinds;
// name(i) a wire's name (its storage outlives the call). Pairs (kind, head), in the order of kinds.
// Read by every kind at once (actor::parallel_for): the names are hashed side by side, put in one table (the first kind of a
// name keeps it), and each kind looks its name's ends up in it.
template <class Name>
std::vector<std::pair<uint32_t, uint32_t>> name_heads(const std::vector<uint32_t>& kinds, Name&& name) {
  const size_t n = kinds.size();
  size_t cap = 16;
  int bits = 4;
  while (cap < n * 2) { cap <<= 1; bits++; }
  const size_t mask = cap - 1;
  auto home = [&](uint64_t h) { return (size_t)((h * 0x9E3779B97F4A7C15ull) >> (64 - bits)); };
  std::vector<uint64_t> hs(n);
  actor::parallel_for(n, 2048, [&](size_t b, size_t e) {
    for (size_t i = b; i < e; i++) { const std::string_view v(name(kinds[i])); hs[i] = rec::fnv64(v.data(), v.size()); }
  });
  std::vector<uint32_t> slot(cap, UINT32_MAX);  // a name's hash -> the first kind of that name (its index in kinds)
  for (size_t i = 0; i < n; i++) {
    const std::string_view v(name(kinds[i]));
    size_t j = home(hs[i]);
    while (slot[j] != UINT32_MAX && !(hs[slot[j]] == hs[i] && std::string_view(name(kinds[slot[j]])) == v)) j = (j + 1) & mask;
    if (slot[j] == UINT32_MAX) slot[j] = (uint32_t)i;
  }
  auto find = [&](std::string_view v) -> uint32_t {  // the kind named v, or UINT32_MAX
    const uint64_t h = rec::fnv64(v.data(), v.size());
    for (size_t j = home(h);; j = (j + 1) & mask) {
      if (slot[j] == UINT32_MAX) return UINT32_MAX;
      if (hs[slot[j]] == h && std::string_view(name(kinds[slot[j]])) == v) return kinds[slot[j]];
    }
  };
  std::vector<uint32_t> head(n, UINT32_MAX);
  actor::parallel_for(n, 1024, [&](size_t b, size_t e) {
    for (size_t x = b; x < e; x++) {
      const uint32_t k = kinds[x];
      const std::string_view v(name(k));
      for (size_t i = v.find(' '); i != std::string_view::npos; i = v.find(' ', i + 1)) {
        const uint32_t h = find(v.substr(i + 1));
        if (h != UINT32_MAX && h != k) { head[x] = h; break; }
      }
    }
  });
  std::vector<std::pair<uint32_t, uint32_t>> out;
  for (size_t i = 0; i < n; i++) if (head[i] != UINT32_MAX) out.push_back({kinds[i], head[i]});
  return out;
}
// Containment by name, followed: from a kind, its head, its head's head, ... (every shorter end of its name that names a
// kind), stopping before a step a gate denies, of the step's kind or of the kind the walk started from ("guinea pig not is_a
// pig": neither "guinea pig" nor "Peruvian guinea pig" is a pig by its name). denied: the (x << 32 | h) of the negated is_a
// gates. A reading of the names alone, one step beside the geometry: a kind's name says what it narrows, not where else that
// lies (what the program states of the head is not read into the narrowed kind).
struct NameChains {
  static constexpr uint32_t NONE = UINT32_MAX;
  std::vector<uint32_t> head_of;  // a kind's wire -> the kind its name narrows (NONE: none)
  const std::unordered_set<uint64_t>* denied = nullptr;
  template <class Name>
  NameChains(const std::vector<uint32_t>& kinds, Name&& name, const std::unordered_set<uint64_t>& d) : denied(&d) {
    uint32_t top = 0;
    for (uint32_t k : kinds) top = std::max(top, k + 1);
    head_of.assign(top, NONE);
    for (auto [x, h] : name_heads(kinds, name)) head_of[x] = h;
  }
  // the kind x's name narrows, or NONE
  uint32_t head(uint32_t x) const { return x < head_of.size() ? head_of[x] : NONE; }
  bool no(uint32_t x, uint32_t h) const { return !denied->empty() && denied->count((uint64_t)x << 32 | h) != 0; }
  // x's chain, in order, into out
  void chain(uint32_t x, std::vector<uint32_t>& out) const {
    out.clear();
    for (uint32_t c = x;;) {
      const uint32_t h = head(c);
      if (h == NONE || no(c, h) || no(x, h)) return;
      c = h;
      out.push_back(c);
    }
  }
  bool reaches(uint32_t x, uint32_t h) const {
    for (uint32_t c = x;;) {
      const uint32_t n = head(c);
      if (n == NONE || no(c, n) || no(x, n)) return false;
      if ((c = n) == h) return true;
    }
  }
};
// A version of a named document: where in which source its text starts.
struct PVer { uint32_t doc = 0; uint64_t seq = 0; int64_t time = 0; uint32_t applies = 0, ctx = 0, ws = 0; uint32_t kind = 0; };  // names + 1
struct PDoc { std::string key; uint32_t latest = 0; };  // key: 8 bytes
// ---------------------------------------------------------------- conformal geometry: how a gate places its wires
// A relation gate with a geometric meaning (kGateDefs) places its subject relative to its object in one of two conformal
// spaces (conformal geometric algebra of R^n, n unbounded and sparse): PLACE, where things are, and KIND, what things are.
// A region is a sphere, a dual sphere σ = c + e₀ + ½(c² − ρ²)e∞ (a vector of the algebra). A gate's conformal map, a versor
// T·D (a dilation, then a translation along an axis of the sphere's own), takes its object's sphere onto a sphere inside it,
// one of the subject's; or onto a point inside it (a mark), when the subject is not one that holds others.
// Radius by scope. Every entity has one sphere of its own in a space, and its radius is its scope: what it holds, never
// where it lies. A sphere that holds no sphere has radius 2 (room for its points); one that holds spheres, 3 times the radius
// of the largest it holds (2·3^h when it holds h levels of own spheres and no lens). A sphere's center lies 2ρ from its
// container's along an axis of its own, so it lies in its container (at most touching it inside: 3ρ is at most the
// container's radius) and apart from every other sphere placed there.
// Overlap: where concepts share what they hold. A concept can lie in several that do not lie in one another (a dog is a
// mammal and a pet; Paris is in France and in Île-de-France), and then those concepts overlap: some mammals are pets, some
// pets are mammals, and the dog is both. Spheres need not only nest or lie apart: there they cross. The dog's own sphere
// lies in its first container's (the least name); around it, each concept it lies in that this container does not give
// (mammal, and animal when mammal lies in animal) and the first container itself has a meet sphere: the part of that
// concept's scope that holds the dog. Together they form the dog's lens: each holds the dog's sphere; two of concepts where
// one lies in the other nest (mammal's in animal's); two of concepts where neither lies in the other cross (pet's and
// mammal's, pet's and animal's), and the dog lies where they cross. The lens is built exactly (Geo::lens): each meet sphere
// m's center is the dog's moved along an axis of its own for each concept the lens gives that lies in m (m included), by a
// weight that halves with each level up (2^(H−h), at most 64); its radius is the dog's, 1, and the least that holds every
// meet sphere in it, and the first container's crosses all; a pair that should cross and does not is made to (its smaller
// sphere grown to reach out of the other, at most 8 rounds). Then every pair is tested by the inner product, and the lens is
// scaled by the dog's radius (at most to 1024 units), so concepts overlap by as much as they share. The lens lies in a ball
// around the dog's center that takes the dog's place in its first container (2ρ from its center, ρ the ball's radius), so
// nothing outside the lens touches it. A meet sphere is no level of scope: only own spheres count toward kMaxLevel. A lens
// of more than 64 meet spheres, or one that would pass 1024 units unscaled, is built as nested meet spheres instead (each 1
// larger, on the dog's center), and so is counted. So a concept is a set of spheres, its own and its meet spheres, and how
// two concepts relate is read off how their spheres meet, by the conformal inner product (Geo::meet: κ = 2σa·σb / 2ρaρb;
// one in the other when κ ≥ 1, crossing when −1 < κ < 1, touching when κ = −1, apart when κ < −1): a concept lies in another
// when its own sphere lies in a sphere of the other; the two overlap when a meet sphere of one crosses a meet sphere of the
// other (ask: crosses).
// Every direction, every path. A sphere or a point lies in every sphere of every concept its subject lies in, along every
// path of the gates (the spheres above an own sphere are its meet spheres, its first container's own and all above that: one
// each for everything it lies in), and each gate reads both ways: from its subject, the spheres it lies in; from its object,
// what lies in its spheres. The geometry is built from the set of gates, never from their order: containers first (an
// order fixed by the gates alone), the spheres in one sphere in an order fixed by the names' and gates' identities, a cycle
// of containments (x in y, y in x) refused whole, and a containment that another path already gives (x in z when x is in y
// and y in z; a second gate between the same two) placing nothing. Whatever order the gates come in, the same spheres and
// points are built, and the same facts are read off them.
//   role 1 (place): an individual's sphere in the object's (a place within a place); a kind's point in its sphere (where
//           things of the kind are);
//   role 2 (kind): a kind's sphere in the object's (a kind within a kind); an individual's point in its sphere (one of the kind);
//   role 3 (mark): the subject's point in the object's sphere.
// The relation and what the entities are (one individual, or a kind of thing) decide which: never how the text said it
// (whether a word was capitalised, a noun had "the" or "a type of", which verb said it). Grammar is the reader's: it reads the
// relation and the entities, and is forgotten.
// conc: the relation a containment gives (capital_of x in y: located_in); direct: whether the sphere the subject was placed
// in gives it too (part_of x in y gives located_in only in the spheres y lies in). Not every relation has a geometry: the
// others are gates on their two wires and nothing more. A negated gate places nothing: the geometry is checked against it.
// A hedged one ("may") places a mark only, and what the geometry reads from that mark is hedged.
// Coordinates are exact integers: radii 2 and up, offsets 2ρ, a point 1 from its sphere's center, a lens's offsets and radii.
// Every value is held exactly, so every test is exact (in 128 bits), down to kMaxLevel own spheres deep with at most kMaxMeets
// meet spheres around each; a sphere past them, or past kMaxNodes in a space, is not placed.
struct GDef { uint32_t rel = 0, conc = 0; uint8_t space = 0, role = 0, direct = 0; };
enum : uint8_t { SP_PLACE = 1, SP_KIND = 2, SP_N = 3 };
enum : uint8_t { RO_PLACE = 1, RO_KIND = 2, RO_MARK = 3 };
constexpr int kMaxLevel = 28;
constexpr size_t kMaxMeets = 1024;
constexpr size_t kMaxNodes = (size_t)1 << 22;
constexpr size_t kLensMax = 64;     // meet spheres in one lens built to cross; past it, nested
constexpr int64_t kLensSpan = 1024; // a lens's scale: its offsets and radii past the dog's, at most
struct Geo {
  static constexpr uint32_t NONE = UINT32_MAX;
  enum Status : uint8_t { G_NONE = 0, G_REGION, G_MARK, G_SAME, G_CYCLE, G_DEEP };
  // How two spheres meet (meet()): a in b, a holds b, the same sphere, crossing, touching from outside, apart.
  enum Meet : uint8_t { M_APART = 0, M_TOUCH, M_CROSS, M_IN, M_HOLDS, M_SAME };
  // A sphere: an entity's own, or a meet sphere (meet: the part of ent's scope that holds `around`'s own sphere, in its
  // lens). gate: the gate that placed it (around's containment that reaches ent; an own sphere's: its first container's),
  // hop: that gate's object. h: its scope, the levels of spheres it holds. parent: the sphere it was placed in (an own
  // sphere with a lens: its innermost meet sphere; a meet sphere: the next one out, the outermost in the first container's
  // own sphere), so the spheres above an own sphere are its lens and then all above its first container. first, next: the
  // spheres placed in it (the last placed first), and the next placed in its container before it.
  struct Node {
    uint32_t ent = 0, parent = NONE, slot = 0, kids = 0, gate = NONE, around = NONE, hop = NONE, first = NONE, next = NONE;
    int64_t r = 0;  // its radius: its scope
    uint8_t def = 0, meet = 0, h = 0, depth = 0;
  };
  struct Mark { uint32_t ent = 0, node = 0, slot = 0, gate = 0; uint8_t def = 0; bool hedged = false; };
  // A relation gate to place: its relation, subject and object (wires), flags (1 negated, 2 hedged), its index (gate), and the
  // identities that fix the order things are placed in (the names' keys, the gate's key).
  // kind_x, kind_y: whether the subject, the object, is a kind of thing (not one individual)
  struct In { uint32_t rel = 0, x = 0, y = 0, gate = 0; uint8_t fl = 0; bool kind_x = false, kind_y = false; uint64_t kx = 0, ky = 0, key = 0; };
  using Vec = std::vector<std::pair<uint32_t, int64_t>>;  // sparse: (axis, value), by axis
  std::vector<GDef> defs;
  std::unordered_map<uint32_t, uint8_t> def_of;  // relation code -> defs index
  std::vector<Node> nodes[SP_N];
  std::unordered_map<uint32_t, uint32_t> own_of[SP_N];                 // entity -> its own sphere
  std::unordered_map<uint32_t, std::vector<uint32_t>> meets_of[SP_N];  // entity -> its meet spheres
  std::vector<Mark> marks[SP_N];
  std::unordered_map<uint32_t, std::vector<uint32_t>> marks_of[SP_N];  // entity -> its marks
  // A lens: each meet sphere's center less the center of the own sphere it is around (none: the same center); the radius of
  // the ball around an own sphere's center that holds its lens.
  std::unordered_map<uint32_t, Vec> lens_of[SP_N];
  std::unordered_map<uint32_t, int64_t> ball_of[SP_N];
  uint32_t roots[SP_N] = {0, 0, 0};
  uint64_t unplaced = 0;  // spheres and points past kMaxNodes or kMaxLevel
  // the lenses built, and their pairs of meet spheres tested by the inner product: crossing (concepts neither of which lies
  // in the other), nested (one lies in the other), and those that do neither as they should; lenses built nested instead
  uint64_t lenses = 0, lens_cross = 0, lens_nest = 0, lens_miss = 0, lens_nested = 0;
  // the same counts while the spaces are built, each space its own (the spaces are built side by side; added up when done)
  struct alignas(64) Tally { uint64_t unplaced = 0, lenses = 0, cross = 0, nest = 0, miss = 0, nested = 0; double ms = 0; };  // ms: diagnostics
  Tally tally[SP_N];

  void set_defs(const std::vector<GDef>& d) {
    defs = d;
    def_of.clear();
    for (size_t i = 0; i < d.size(); i++) def_of[d[i].rel] = (uint8_t)i;
  }
  int def(uint32_t rel) const { auto it = def_of.find(rel); return it == def_of.end() ? -1 : it->second; }
  uint32_t own(int sp, uint32_t e) const { auto it = own_of[sp].find(e); return it == own_of[sp].end() ? NONE : it->second; }
  const std::vector<uint32_t>* meets(int sp, uint32_t e) const { auto it = meets_of[sp].find(e); return it == meets_of[sp].end() ? nullptr : &it->second; }
  // The sphere of z that holds sphere n (strictly), or NONE.
  uint32_t above(int sp, uint32_t n, uint32_t z) const {
    for (uint32_t a = nodes[sp][n].parent; a != NONE; a = nodes[sp][a].parent)
      if (nodes[sp][a].ent == z) return a;
    return NONE;
  }
  // The gates on the way from x's own sphere up to the sphere of z above it: the gate that placed that sphere when it is a
  // meet sphere around x, else x's own (its first containment); then on from that gate's object, the same way. The first
  // gate's geometry in d. False when no sphere of z holds x's, or when the first gate's object is z and its relation is not
  // given where it is placed (direct, first only). A way cut short by the bounds keeps the gates found.
  bool way(int sp, uint32_t x, uint32_t z, std::vector<uint32_t>& via, uint8_t& d, bool first = true) const {
    via.clear();
    for (int step = 0; step < 4 * (kMaxLevel + 2); step++) {
      const uint32_t o = own(sp, x);
      const uint32_t a = o == NONE ? NONE : above(sp, o, z);
      if (a == NONE) return step > 0;
      const Node& s = nodes[sp][a];
      const Node& m = s.meet && s.around == x ? s : nodes[sp][o];
      if (m.gate == NONE) return step > 0;
      if (step == 0) {
        d = m.def;
        if (first && m.hop == z && !defs[d].direct) return false;
      }
      via.push_back(m.gate);
      if (m.hop == z) return true;
      x = m.hop;
    }
    return true;
  }
  // Whether the geometry gives rel(x, z) through a placement of x by a gate other than `but`: x's own sphere in a sphere of
  // z, by a way whose first gate's containment gives rel; or a point of x placed by a gate whose containment gives rel, in
  // z's sphere (when its gate gives rel there too) or in a sphere of z above it. hedged: given by hedged points only.
  // upto: the last space read.
  bool holds(uint32_t rel, uint32_t x, uint32_t z, bool& hedged, uint32_t but = NONE, int upto = SP_N - 1) const {
    bool any = false;
    hedged = true;
    std::vector<uint32_t> via;
    uint8_t d = 0;
    for (int sp = 1; sp <= upto; sp++) {
      if (way(sp, x, z, via, d) && !via.empty() && via[0] != but && defs[d].conc == rel) { hedged = false; return true; }
      auto mi = marks_of[sp].find(x);
      if (mi == marks_of[sp].end()) continue;
      for (uint32_t m : mi->second) {
        const Mark& k = marks[sp][m];
        if (k.gate == but || defs[k.def].conc != rel) continue;
        if (nodes[sp][k.node].ent == z ? !defs[k.def].direct : above(sp, k.node, z) == NONE) continue;
        any = true;
        if (!k.hedged) { hedged = false; return true; }
      }
    }
    return any;
  }
  // Builds the geometry of a set of relation gates (their order does not matter); what each placed, by its index in gs.
  // The spaces are built side by side (actor::parallel_for): each reads the gates and writes only its own spheres, points and
  // counts, and its gates' places in st. Then a point another placement already gives is found, a space reading itself and
  // the spaces before it, as when they were built one after another.
  std::vector<uint8_t> build(const std::vector<In>& gs) {
    std::vector<uint8_t> st(gs.size(), G_NONE);
    auto gate_less = [&](uint32_t a, uint32_t b) {
      if (gs[a].kx != gs[b].kx) return gs[a].kx < gs[b].kx;
      if (gs[a].ky != gs[b].ky) return gs[a].ky < gs[b].ky;
      return gs[a].key != gs[b].key ? gs[a].key < gs[b].key : a < b;
    };
    std::vector<uint32_t> pts_of[SP_N];  // each space's points (gs indices), in the order they are placed
    auto space = [&](int sp) {
      // the space's sphere edges (x's sphere in y's) and its marks
      std::vector<uint32_t> edges;
      std::vector<uint32_t>& pts = pts_of[sp];
      uint64_t& unplaced = tally[sp].unplaced;
      for (uint32_t i = 0; i < gs.size(); i++) {
        const In& g = gs[i];
        const int d = def(g.rel);
        if (d < 0 || g.x == g.y || (g.fl & 1) || defs[d].space != sp) continue;
        // an individual's sphere in an individual's (PLACE), a kind's in a kind's (KIND); every other gate a point
        const bool sphere_edge = !(g.fl & 2) && ((defs[d].role == RO_PLACE && !g.kind_x && !g.kind_y) || (defs[d].role == RO_KIND && g.kind_x && g.kind_y));
        (sphere_edge ? edges : pts).push_back(i);
      }
      std::sort(edges.begin(), edges.end(), gate_less);
      std::sort(pts.begin(), pts.end(), gate_less);
      // cycles: every edge inside a strongly connected set of entities is refused (Tarjan, iterative)
      std::vector<uint32_t> ents;
      std::vector<uint64_t> ekey;  // each entity's name's key
      std::unordered_map<uint32_t, uint32_t> ix;
      ix.reserve(edges.size() + pts.size());
      auto id = [&](uint32_t e, uint64_t key) {
        auto r = ix.emplace(e, (uint32_t)ents.size());
        if (r.second) { ents.push_back(e); ekey.push_back(key); }
        return r.first->second;
      };
      std::vector<uint32_t> ex(gs.size(), NONE), ey(gs.size(), NONE);  // a gate's subject and object, as entity indices
      for (uint32_t i : edges) { ex[i] = id(gs[i].x, gs[i].kx); ey[i] = id(gs[i].y, gs[i].ky); }
      for (uint32_t i : pts) ey[i] = id(gs[i].y, gs[i].ky);
      const uint32_t n = (uint32_t)ents.size();
      std::vector<std::vector<uint32_t>> out(n);  // entity -> its edges (gs indices)
      for (uint32_t i : edges) out[ex[i]].push_back(i);
      {
        std::vector<int64_t> idx(n, -1), low(n, 0);
        std::vector<uint32_t> comp(n, NONE), stk;
        std::vector<char> on(n, 0);
        std::vector<std::pair<uint32_t, uint32_t>> call;  // (vertex, next edge)
        int64_t counter = 0;
        uint32_t ncomp = 0;
        for (uint32_t r = 0; r < n; r++) {
          if (idx[r] >= 0) continue;
          call.push_back({r, 0});
          idx[r] = low[r] = counter++; stk.push_back(r); on[r] = 1;
          while (!call.empty()) {
            auto& [v, k] = call.back();
            if (k < out[v].size()) {
              const uint32_t w = ey[out[v][k]];
              k++;
              if (idx[w] < 0) { idx[w] = low[w] = counter++; stk.push_back(w); on[w] = 1; call.push_back({w, 0}); }
              else if (on[w]) low[v] = std::min(low[v], idx[w]);
              continue;
            }
            if (low[v] == idx[v]) {
              uint32_t w;
              do { w = stk.back(); stk.pop_back(); on[w] = 0; comp[w] = ncomp; } while (w != v);
              ncomp++;
            }
            const uint32_t done = v;
            call.pop_back();
            if (!call.empty()) low[call.back().first] = std::min(low[call.back().first], low[done]);
          }
        }
        for (uint32_t v = 0; v < n; v++) {
          std::vector<uint32_t> keep;
          for (uint32_t i : out[v]) { if (comp[ey[i]] == comp[v]) st[i] = G_CYCLE; else keep.push_back(i); }
          out[v].swap(keep);
        }
      }
      // containers first: an order of the entities fixed by the edges and the names' keys alone (Kahn's, least key first)
      std::vector<uint32_t> indeg(n, 0), order, rank(n, 0);
      std::vector<std::vector<uint32_t>> in(n);  // y -> the entities with an edge into y
      for (uint32_t v = 0; v < n; v++) for (uint32_t i : out[v]) { const uint32_t w = ey[i]; in[w].push_back(v); indeg[v]++; }
      auto later = [&](uint32_t a, uint32_t b) { return ekey[b] != ekey[a] ? ekey[b] < ekey[a] : ents[b] < ents[a]; };
      std::priority_queue<uint32_t, std::vector<uint32_t>, decltype(later)> ready(later);
      for (uint32_t v = 0; v < n; v++) if (!indeg[v]) ready.push(v);
      while (!ready.empty()) {
        const uint32_t v = ready.top();
        ready.pop();
        rank[v] = (uint32_t)order.size();
        order.push_back(v);
        for (uint32_t u : in[v]) if (--indeg[u] == 0) ready.push(u);
      }
      // what each entity lies in, by its edges; an edge another path already gives places nothing, and so does a second
      // edge between the same two (its first, in the fixed order, places)
      std::vector<std::vector<uint32_t>> anc(n);  // sorted entity indices
      for (uint32_t v : order) {
        std::vector<uint32_t> a;
        for (uint32_t i : out[v]) { const uint32_t w = ey[i]; a.push_back(w); a.insert(a.end(), anc[w].begin(), anc[w].end()); }
        std::sort(a.begin(), a.end());
        a.erase(std::unique(a.begin(), a.end()), a.end());
        std::vector<uint32_t> keep, to;
        for (uint32_t i : out[v]) {
          const uint32_t z = ey[i];
          bool other = std::find(to.begin(), to.end(), z) != to.end();
          for (uint32_t j : out[v]) {
            if (other) break;
            const uint32_t w = ey[j];
            if (w != z && std::binary_search(anc[w].begin(), anc[w].end(), z)) other = true;
          }
          if (other) st[i] = G_SAME; else { keep.push_back(i); to.push_back(z); }
        }
        out[v].swap(keep);
        anc[v].swap(a);
      }
      // the spheres: containers first; an entity with no edge left is a root
      auto new_node = [&](uint32_t e, uint32_t parent, uint32_t gate, uint8_t d, bool meet, uint32_t around, uint32_t hop) {
        Node x;
        x.ent = e; x.parent = parent; x.gate = gate; x.def = d; x.meet = meet; x.around = around; x.hop = hop;
        const uint32_t k = (uint32_t)nodes[sp].size();
        if (parent == NONE) x.slot = roots[sp]++;
        else {
          Node& p = nodes[sp][parent];
          x.slot = p.kids++; x.depth = (uint8_t)(p.meet ? p.depth : p.depth + 1); x.next = p.first; p.first = k;
        }
        nodes[sp].push_back(x);
        if (meet) meets_of[sp][e].push_back(k); else own_of[sp][e] = k;
        return k;
      };
      std::vector<uint32_t> own_ix(n, NONE);  // entity index -> its own sphere
      for (uint32_t v : order) {
        const uint32_t e = ents[v];
        if (nodes[sp].size() >= kMaxNodes) { unplaced++; for (uint32_t i : out[v]) st[i] = G_DEEP; continue; }
        if (out[v].empty()) { own_ix[v] = new_node(e, NONE, NONE, 0, false, NONE, NONE); continue; }
        const uint32_t u0 = out[v][0], w1 = ey[u0], pw = own_ix[w1];
        if (pw == NONE || nodes[sp][pw].depth + 1 > kMaxLevel) {
          unplaced++;
          for (uint32_t i : out[v]) st[i] = G_DEEP;
          own_ix[v] = new_node(e, NONE, NONE, 0, false, NONE, NONE);
          continue;
        }
        // what it lies in that its first container does not give: its lens, a meet sphere each and one of the first
        // container, in the container's sphere around its own (the first container's outermost, then containers before what
        // they hold); as many as fit in kMaxMeets and kMaxNodes. Their centers and radii are set once its own radius is known.
        std::vector<uint32_t> M;
        for (uint32_t z : anc[v]) if (z != w1 && !std::binary_search(anc[w1].begin(), anc[w1].end(), z)) M.push_back(z);
        std::sort(M.begin(), M.end(), [&](uint32_t a, uint32_t b) { return rank[a] < rank[b]; });
        const size_t room = std::min<size_t>(kMaxMeets, kMaxNodes - nodes[sp].size() - 1);
        uint32_t at = pw;
        std::vector<uint32_t> met;  // entity indices given a meet sphere
        if (!M.empty() && room < 2) { unplaced += M.size(); M.clear(); }
        if (!M.empty()) at = new_node(ents[w1], at, gs[u0].gate, (uint8_t)def(gs[u0].rel), true, e, gs[u0].y);
        for (size_t j = 0; j < M.size(); j++) {
          if (j + 1 >= room) { unplaced += M.size() - j; break; }
          const uint32_t z = M[j];
          uint32_t ui = NONE;  // its first edge that reaches z
          for (uint32_t i : out[v]) {
            const uint32_t y = ey[i];
            if (y == z || std::binary_search(anc[y].begin(), anc[y].end(), z)) { ui = i; break; }
          }
          if (ui == NONE) continue;
          at = new_node(ents[z], at, gs[ui].gate, (uint8_t)def(gs[ui].rel), true, e, gs[ui].y);
          met.push_back(z);
        }
        own_ix[v] = new_node(e, at, gs[u0].gate, (uint8_t)def(gs[u0].rel), false, NONE, gs[u0].y);
        for (uint32_t i : out[v]) st[i] = i == u0 || std::find(met.begin(), met.end(), ey[i]) != met.end() ? G_REGION : G_DEEP;
      }
      // scope (its spheres are placed after it): a sphere that holds none has radius 2; one that holds spheres, 3 times the
      // largest it holds (an own sphere with a lens: the ball its lens lies in); a meet sphere, as its lens gives. h: the
      // levels of own spheres held
      for (size_t k = nodes[sp].size(); k-- > 0;) {
        Node& x = nodes[sp][k];
        if (x.meet) continue;  // set with the lens it is in
        if (!x.r) x.r = 2;
        if (x.parent == NONE) continue;
        uint32_t q = x.parent;
        int64_t span = x.r;
        if (nodes[sp][q].meet) {
          span = lens(sp, (uint32_t)k, [&](uint32_t a, uint32_t b) {  // whether the entity a lies in b
            const uint32_t ia = ix.find(a)->second, ib = ix.find(b)->second;
            return std::binary_search(anc[ia].begin(), anc[ia].end(), ib);
          }, [&](uint32_t a, std::vector<uint32_t>& to) {  // what a lies in directly
            to.clear();
            for (uint32_t i : out[ix.find(a)->second]) to.push_back(gs[i].y);
          });
          while (nodes[sp][q].meet) q = nodes[sp][q].parent;
        }
        Node& c = nodes[sp][q];
        c.r = std::max(c.r, 3 * span); c.h = std::max<uint8_t>(c.h, (uint8_t)(x.h + 1));
      }
      // the marks: a point in the object's own sphere
      for (uint32_t i : pts) {
        const In& g = gs[i];
        const uint32_t yb = own_ix[ey[i]];
        if (yb == NONE || marks[sp].size() >= kMaxNodes) { unplaced++; st[i] = G_DEEP; continue; }
        Mark k;
        k.ent = g.x; k.node = yb; k.slot = nodes[sp][yb].kids++; k.gate = g.gate; k.def = (uint8_t)def(g.rel); k.hedged = (g.fl & 2) != 0;
        marks[sp].push_back(k);
        marks_of[sp][g.x].push_back((uint32_t)marks[sp].size() - 1);
        st[i] = G_MARK;
      }
    };
    // the spaces side by side, each a whole stage: the first on this thread, each other a long job (an idle worker's, or this
    // thread's at the join), so no thread takes a space for a short chunk in the middle of its wait on a kernel
    {
      auto timed = [&](int sp) {
        const auto t = std::chrono::steady_clock::now();
        space(sp);
        tally[sp].ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
      };
      auto rest = [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) timed((int)i + 2); };
      actor::Background<decltype(rest)> beside((size_t)SP_N - 2, 1, rest, true);
      timed(1);
    }
    // a mark another placement of its subject already gives (certain, or this one hedged) is one the geometry holds anyway
    actor::parallel_for((size_t)SP_N - 1, 1, [&](size_t b, size_t e) {
      for (size_t k = b; k < e; k++) {
        const int sp = (int)k + 1;
        for (uint32_t i : pts_of[sp]) {
          if (st[i] != G_MARK) continue;
          const In& g = gs[i];
          bool h;
          if (holds(defs[def(g.rel)].conc, g.x, g.y, h, g.gate, sp) && defs[def(g.rel)].conc == g.rel && (!h || (g.fl & 2))) st[i] = G_SAME;
        }
      }
    });
    for (int sp = 1; sp < SP_N; sp++) {
      const Tally& t = tally[sp];
      unplaced += t.unplaced; lenses += t.lenses; lens_cross += t.cross; lens_nest += t.nest; lens_miss += t.miss; lens_nested += t.nested;
      const double ms = t.ms;
      tally[sp] = Tally();
      tally[sp].ms = ms;
    }
    return st;
  }
  // ---- the conformal geometry itself
  static void add_axis(Vec& v, uint32_t axis, int64_t val) {
    auto it = std::lower_bound(v.begin(), v.end(), std::make_pair(axis, INT64_MIN));
    if (it != v.end() && it->first == axis) it->second += val; else v.insert(it, {axis, val});
  }
  // The least r with r·r ≥ n.
  static int64_t root_up(__int128 n) {
    if (n <= 0) return 0;
    int64_t r = (int64_t)std::sqrt((long double)n);
    while ((__int128)r * r < n) r++;
    while (r > 0 && (__int128)(r - 1) * (r - 1) >= n) r--;
    return r;
  }
  // An own sphere's lens's outermost meet sphere (the first container's: its slot in that container's own sphere is the
  // lens's), or NONE when it has no lens.
  uint32_t outermost(int sp, uint32_t n) const {
    uint32_t q = nodes[sp][n].parent;
    if (q == NONE || !nodes[sp][q].meet) return NONE;
    while (nodes[sp][nodes[sp][q].parent].meet) q = nodes[sp][q].parent;
    return q;
  }
  // The radius of the ball an own sphere's lens lies in (its own radius when it has none).
  int64_t ball(int sp, uint32_t n) const { auto it = ball_of[sp].find(n); return it == ball_of[sp].end() ? nodes[sp][n].r : it->second; }
  // The lens around own sphere o (the Overlap comment above): its meet spheres' centers (lens_of) and radii, and the radius of
  // the ball that holds them (returned, and kept in ball_of). in(a, b): whether entity a lies in b (every path); up(a, to):
  // the entities a lies in directly.
  template <class In, class Up>
  int64_t lens(int sp, uint32_t o, In in, Up up) {
    std::vector<uint32_t> ps;  // its meet spheres, inner to outer: what lies in a concept before it, the first container's last
    for (uint32_t q = nodes[sp][o].parent; nodes[sp][q].meet; q = nodes[sp][q].parent) ps.push_back(q);
    const int64_t rv = nodes[sp][o].r;
    for (uint32_t q : ps) nodes[sp][q].h = nodes[sp][o].h;
    tally[sp].lenses++;
    const size_t m = ps.size() - 1;  // the concepts the first container does not give; ps[m] is the first container's
    auto nested = [&]() {  // each 1 larger than the one inside it, on the own sphere's center
      int64_t r = rv;
      for (uint32_t q : ps) { nodes[sp][q].r = ++r; lens_of[sp].erase(q); }
      tally[sp].nested++;
      ball_of[sp][o] = r;
      return r;
    };
    if (m > kLensMax) return nested();
    // what lies in what among them: below[j], the meet spheres of the concepts that lie in j's concept, j's own bit included
    // (from what each lies in directly, which every path between two of them passes through); h, its level from the lowest
    std::vector<uint64_t> below(m, 0);
    std::vector<int> h(m, 1);
    std::vector<std::vector<size_t>> in_j(m);  // j -> the i that lie in j directly
    std::vector<uint32_t> to;
    for (size_t i = 0; i < m; i++) {
      up(nodes[sp][ps[i]].ent, to);
      for (uint32_t z : to)
        for (size_t j = i + 1; j < m; j++) if (nodes[sp][ps[j]].ent == z) in_j[j].push_back(i);
    }
    int H = 1;
    for (size_t j = 0; j < m; j++) {
      below[j] |= 1ull << j;
      for (size_t i : in_j[j]) { below[j] |= below[i]; h[j] = std::max(h[j], h[i] + 1); }
      H = std::max(H, h[j]);
    }
    std::vector<int64_t> a(m);  // each concept's weight: 2^(H − h), at most 64
    for (size_t j = 0; j < m; j++) a[j] = (int64_t)1 << std::min(H - h[j], 6);
    auto Q = [&](uint64_t b) { int64_t q = 0; for (; b; b &= b - 1) { const int i = __builtin_ctzll(b); q += a[i] * a[i]; } return q; };
    // radii past the own sphere's: the least that holds the own sphere and every meet sphere below; the first container's,
    // half the largest; a pair that does not cross, its smaller grown to reach out of the other
    std::vector<int64_t> psi(m, 0), least(m, 0);
    int64_t pmax = 1, ap = 1;
    for (int round = 0; round < 8; round++) {
      pmax = 1;
      for (size_t j = 0; j < m; j++) {
        int64_t q = std::max(least[j], root_up(Q(below[j])));
        for (size_t i : in_j[j]) q = std::max(q, psi[i] + root_up(Q(below[j] & ~below[i])));
        psi[j] = q;
        pmax = std::max(pmax, q);
      }
      ap = std::max<int64_t>(1, (pmax + 1) / 2);
      bool again = false;
      for (size_t i = 0; i < m; i++)
        for (size_t j = i + 1; j < m; j++) {
          if ((below[j] >> i) & 1) continue;
          const int64_t d2 = Q(below[i] ^ below[j]), dr = psi[i] - psi[j];
          if ((__int128)dr * dr < d2) continue;
          const size_t sm = psi[i] <= psi[j] ? i : j, bg = sm == i ? j : i;
          const int64_t need = psi[bg] - root_up(d2) + 1;
          if (need > least[sm]) { least[sm] = need; again = true; }
        }
      if (!again) break;
    }
    if (pmax > kLensSpan) return nested();
    // scaled by the own sphere's radius, at most to kLensSpan
    const int64_t s = std::max<int64_t>(1, std::min<int64_t>(rv, kLensSpan / pmax));
    int64_t b = rv;
    for (size_t j = 0; j <= m; j++) {
      Vec off;
      int64_t r;
      if (j < m) {
        for (uint64_t x = below[j]; x; x &= x - 1) { const int i = __builtin_ctzll(x); off.push_back({(uint32_t)i, s * a[i]}); }
        r = rv + 1 + s * psi[j];
      } else {
        off.push_back({(uint32_t)m, s * ap});
        r = rv + 1 + s * ap;
      }
      __int128 n2 = 0;
      for (auto& [ax, x] : off) n2 += (__int128)x * x;
      b = std::max(b, r + root_up(n2));
      nodes[sp][ps[j]].r = r;
      lens_of[sp][ps[j]] = std::move(off);
    }
    ball_of[sp][o] = b;
    // every pair tested by the inner product: concepts one of which lies in the other nest, the rest cross; and each holds
    // the own sphere
    const Vec none;
    for (size_t i = 0; i <= m; i++) {
      const Vec& ci = lens_of[sp][ps[i]];
      if (!within(none, rv, ci, nodes[sp][ps[i]].r)) tally[sp].miss++;
      for (size_t j = i + 1; j <= m; j++) {
        const uint32_t ei = nodes[sp][ps[i]].ent, ej = nodes[sp][ps[j]].ent;
        const uint8_t k = meet(ci, nodes[sp][ps[i]].r, lens_of[sp][ps[j]], nodes[sp][ps[j]].r);
        const bool ij = j < m && in(ei, ej), ji = j < m && in(ej, ei);
        if (ij || ji) (k == (ij ? M_IN : M_HOLDS) ? tally[sp].nest : tally[sp].miss)++;
        else (k == M_CROSS ? tally[sp].cross : tally[sp].miss)++;
      }
    }
    return b;
  }
  // A sphere's center and radius: the composition of the versors that placed it, from its root down (each a translation by
  // twice its radius along its axis, the sign by its slot; an own sphere with a lens, by twice its ball's radius along the
  // lens's axis in its first container's sphere); a meet sphere's, its lens offset from the center of the own sphere it is
  // around.
  void sphere(int sp, uint32_t n, Vec& c, int64_t& r) const {
    c.clear();
    r = nodes[sp][n].r;
    uint32_t x = n;
    if (nodes[sp][x].meet) {
      auto it = lens_of[sp].find(x);
      if (it != lens_of[sp].end()) c = it->second;
      x = own(sp, nodes[sp][x].around);
    }
    while (x != NONE) {
      const uint32_t q = outermost(sp, x);
      const Node& s = nodes[sp][q == NONE ? x : q];
      const int64_t t = q == NONE ? nodes[sp][x].r : ball(sp, x);
      add_axis(c, s.slot >> 1, (s.slot & 1) ? -2 * t : 2 * t);
      x = s.parent;
    }
  }
  // A mark's point: 1 from its sphere's center along the axis of its slot.
  void point(int sp, const Mark& m, Vec& c) const {
    int64_t r;
    sphere(sp, m.node, c, r);
    add_axis(c, m.slot >> 1, (m.slot & 1) ? -1 : 1);
  }
  // 2σa·σb, the conformal inner product of two dual spheres (a point: radius 0): ρa² + ρb² − |ca − cb|².
  static __int128 ip2(const Vec& a, int64_t ra, const Vec& b, int64_t rb) {
    __int128 d2 = 0;
    size_t i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
      int64_t x;
      if (j >= b.size() || (i < a.size() && a[i].first < b[j].first)) x = a[i++].second;
      else if (i >= a.size() || b[j].first < a[i].first) x = -b[j++].second;
      else { x = a[i].second - b[j].second; i++; j++; }
      d2 += (__int128)x * x;
    }
    return (__int128)ra * ra + (__int128)rb * rb - d2;
  }
  // How the sphere (or point) a meets the sphere b, by κ = 2σa·σb / 2ρaρb: nested when κ ≥ 1, crossing when −1 < κ < 1 (κ the
  // cosine of the angle they cross at), touching from outside when κ = −1, apart when κ < −1. Exact: no division.
  static uint8_t meet(const Vec& a, int64_t ra, const Vec& b, int64_t rb) {
    const __int128 q = ip2(a, ra, b, rb), t = (__int128)2 * ra * rb;
    if (q >= t) return ra < rb ? M_IN : ra > rb ? M_HOLDS : M_SAME;
    if (q > -t) return M_CROSS;
    return q == -t ? M_TOUCH : M_APART;
  }
  // Whether the sphere (or point) a lies in the sphere b.
  static bool within(const Vec& a, int64_t ra, const Vec& b, int64_t rb) { return ra <= rb && ip2(a, ra, b, rb) >= (__int128)2 * ra * rb; }
};
// The relative geodesic distance of two scopes: a sphere in R^n bounds a hyperplane of hyperbolic space (the half-space over
// R^n), and the dilation that takes a sphere's radius ρi to the radius ρo of a sphere that holds it is a hyperbolic
// translation of length ln(ρo / ρi): the distance of the two hyperplanes, were the spheres concentric. It depends on the radii
// alone (each concept's scope), never on where in its container a sphere was placed (the conformal inner product of the two
// placed spheres would: a sphere placed against its container's rim touches it, distance 0), so neither the order of the
// gates nor the layout changes it; along a chain of containments the lengths add up to the scope gap of its ends. In
// 1/65536ths of a nat, in integers only (a fixed-point log), so every build gives the same value. A point (radius 0): 0.
constexpr uint32_t kNoDist = UINT32_MAX;
// log2(a / b) for a ≥ b > 0, in 1/65536ths: the integer part by doubling b, then 16 bits of the fraction by squaring.
inline uint64_t log2_ratio(unsigned __int128 a, unsigned __int128 b) {
  int bl = 0;
  for (unsigned __int128 m = b; m; m >>= 1) bl++;
  if (bl > 60) { a >>= bl - 60; b >>= bl - 60; }  // keep b below 2^60 (a below 2^127 after the shift)
  uint64_t k = 0;
  while (a >= (b << 1)) { b <<= 1; k++; if (k > 4000) break; }
  int al = 0;
  for (unsigned __int128 m = a; m; m >>= 1) al++;
  if (al > 64) { a >>= al - 64; b >>= al - 64; }  // a < 2b: both below 2^64, so a << 62 fits
  if (b == 0) return k << 16;
  unsigned __int128 y = (a << 62) / b;  // a / b in [1, 2), 62 bits after the point
  if (y < ((unsigned __int128)1 << 62)) y = (unsigned __int128)1 << 62;
  const unsigned __int128 two = (unsigned __int128)1 << 63;
  uint64_t r = k << 16;
  for (int i = 15; i >= 0; i--) {
    y = (y * y) >> 62;
    if (y >= two) { y >>= 1; r |= (uint64_t)1 << i; }
  }
  return r;
}
inline uint32_t scope_gap(int64_t outer, int64_t inner) {
  if (inner <= 0 || outer <= inner) return 0;
  const uint64_t nats = (log2_ratio((unsigned __int128)outer, (unsigned __int128)inner) * 45426u) >> 16;  // × ln 2 (45426/65536)
  return nats >= kNoDist ? kNoDist - 1 : (uint32_t)nats;
}
// A distance as nats with three decimals.
inline std::string dist_str(uint32_t d) {
  const uint64_t m = ((uint64_t)d * 1000 + 32768) / 65536;
  std::string f = std::to_string(m % 1000);
  return std::to_string(m / 1000) + "." + std::string(3 - f.size(), '0') + f;
}
const char* const kStatus[] = {"none", "region", "mark", "already", "cycle", "too_deep"};
const char* const kMeet[] = {"apart", "touch", "cross", "in", "holds", "same"};
// A nonnegative 128-bit integer in decimal.
std::string dec128(__int128 v) {
  if (v < 0) return "-" + dec128(-v);
  std::string s;
  do { s += char('0' + (int)(v % 10)); v /= 10; } while (v);
  return std::string(s.rbegin(), s.rend());
}

struct Program {
  Totals t;
  std::string prev, digest, signer;  // 32 raw bytes each (signer empty when unsigned)
  std::vector<std::string> names;
  std::vector<uint8_t> types;
  std::vector<PFact> facts;                 // the stored facts, then (once run) the derived ones
  size_t stored = 0;                        // facts[0, stored) are stored
  std::vector<PVer> vers;
  std::vector<PDoc> docs;
  std::vector<GDef> defs;                   // the gates' geometry, as the program carries it
  size_t wire = 0, body = 0, rows = 0;      // rows: stored gates that are relations (relation, subject, object)
  // Once run: the geometry its gates built, what each stored gate placed (Geo::Status), the negated gates the geometry
  // contradicts (the negated gate, the fact that says otherwise), and the conformal tests made and failed.
  Geo geo;
  Geo ngeo;  // the space of names: each kind's sphere in the sphere of the kind its name narrows (containment by name)
  std::vector<uint8_t> placed;
  std::vector<std::pair<uint32_t, uint32_t>> conflicts;
  // a denial of a kind, "S not is_a O", as a flat (D_FLAT): its gate, how S's and O's own spheres meet (Geo::Meet; kNoMeet when
  // either has none), and the facts read off each side of it (in S, denied O; in O, denied S)
  struct Flat { uint32_t gate = 0, side[2] = {0, 0}; uint8_t meet = 0xFF; };
  std::vector<Flat> flats;
  // a denial of a relation, "S not R O" (R not is_a, not hedged, not contradicted where S stands), set against the program in
  // its ends' spheres (D_RDEN): its gate and the facts read off each end (side[0]: a thing in S denied R O, none so far, as a
  // relation read up a space of kinds is only "some K R y"; side[1]: S denied R a place in O's place spheres)
  struct RDen { uint32_t gate = 0, side[2] = {0, 0}; };
  std::vector<RDen> rdens;
  uint64_t tests = 0, failed = 0;
  double run_ms = 0;
  std::vector<std::pair<const char*, double>> stages;  // the run's stages and the time each took, in ms (diagnostics only)
  std::unordered_map<std::string, uint32_t> by_id;  // entity id (canonical, from its name) -> index
  std::unordered_map<std::string, uint32_t> spelled;  // a name whose canonical id another name holds ("dog" beside "DOG") -> index
  std::vector<std::vector<uint32_t>> facts_of;      // name -> facts naming it as an entity, a relation's end or an actor
  std::unordered_map<uint64_t, uint32_t> by_key;    // fact identity -> index
  bool entity(uint32_t i) const { return i < types.size() && types[i] >= T_ENTITY; }
  // the wire a name asked for names (see index()), or UINT32_MAX
  uint32_t wire_of(const std::string& name) const {
    if (const auto it = spelled.find(name); it != spelled.end()) return it->second;
    const auto it = by_id.find(canon_id(name));
    return it == by_id.end() ? UINT32_MAX : it->second;
  }
  std::string type_of(uint32_t i) const {
    if (!entity(i)) return types[i] == T_STANDARD ? "standard" : "label";
    // "entity": one individual, nothing more said of what it is; "kind": a kind of thing
    return types[i] == T_ENTITY ? "entity" : types[i] == kind_type() ? "kind" : vocab(types[i] - T_ENTITY);
  }
  // Each name's key and (an entity's or a kind's) canonical id, made once when the program is read, by actors in parallel
  // (keys(); a name's id is read about six times on the way to a run: the stored gates' keys, the run's, the index's).
  std::vector<uint64_t> nkeys;
  std::vector<std::string> ids;
  void keys() {
    nkeys.assign(names.size(), 0);
    ids.assign(names.size(), {});
    actor::parallel_for(names.size(), 1024, [&](size_t b, size_t e) {
      for (size_t i = b; i < e; i++) {
        if (types[i] >= T_ENTITY || types[i] == kind_type()) { ids[i] = canon_id(names[i]); nkeys[i] = id_key(ids[i], types[i]); }
        else nkeys[i] = name_key(names[i], types[i]);
      }
    });
  }
  uint64_t name_key_of(uint32_t i) const { return i < nkeys.size() ? nkeys[i] : name_key(names[i], types[i]); }
  // The index, in two parts. The names' (what a name asked for finds) reads only the names, so read() has a helper actor build
  // it beside the run. The facts' (each name's facts, each fact's identity) waits for the derived facts: actors read each
  // block of facts' names in parallel, then they are laid into each name's list in fact order, while a helper actor keys the
  // facts by identity.
  void index() { index_names(); index_facts(); }
  void index_names() {
    if (ids.size() != names.size()) keys();
    by_id.clear(); spelled.clear();
    by_id.reserve(names.size());
    // a name asked for is the wire spelled exactly so; else the individual's, else the kind's of the same words
    for (uint32_t i = 0; i < names.size(); i++) if (entity(i) && types[i] != kind_type()) by_id.emplace(ids[i], i);
    for (uint32_t i = 0; i < names.size(); i++) if (types[i] == kind_type()) by_id.emplace(ids[i], i);
    for (uint32_t i = 0; i < names.size(); i++) {
      if (!entity(i) && types[i] != kind_type()) continue;
      const auto it = by_id.find(ids[i]);
      if (it != by_id.end() && it->second != i && names[it->second] != names[i]) spelled.emplace(names[i], i);
    }
  }
  void index_facts() {
    const size_t F = facts.size(), N = names.size();
    by_key.clear();
    facts_of.assign(N, {});
    actor::Background keyed(1, 1, [&](size_t, size_t) {
      by_key.reserve(F);
      for (uint32_t f = 0; f < F; f++) by_key.emplace(facts[f].key, f);
    });
    // blocks of facts: each fact's names (sorted, each once) in es, from at[j] to at[j + 1]
    struct Block { std::vector<uint32_t> es, at; };
    const size_t B = std::min<size_t>(F / 1024 + 1, 512);
    std::vector<Block> bl(B);
    actor::parallel_for(B, 1, [&](size_t b0, size_t e0) {
      for (size_t k = b0; k < e0; k++) {
        Block& x = bl[k];
        for (size_t f = F * k / B, fe = F * (k + 1) / B; f < fe; f++) {
          const size_t s0 = x.es.size();
          x.at.push_back((uint32_t)s0);
          x.es.insert(x.es.end(), facts[f].s.ents.begin(), facts[f].s.ents.end());
          for (auto& r : facts[f].s.r) { x.es.push_back(r.s); x.es.push_back(r.o); }
          for (auto& a : facts[f].s.ac) x.es.push_back(a.name);
          std::sort(x.es.begin() + s0, x.es.end());
          x.es.erase(std::unique(x.es.begin() + s0, x.es.end()), x.es.end());
        }
        x.at.push_back((uint32_t)x.es.size());
      }
    });
    std::vector<uint32_t> cnt(N, 0);
    for (const Block& x : bl) for (uint32_t e : x.es) if (e < N) cnt[e]++;
    actor::parallel_for(N, 4096, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) facts_of[i].reserve(cnt[i]); });
    for (size_t k = 0; k < B; k++) {
      const Block& x = bl[k];
      const uint32_t f0 = (uint32_t)(F * k / B);
      for (size_t j = 0; j + 1 < x.at.size(); j++)
        for (uint32_t q = x.at[j]; q < x.at[j + 1]; q++) if (x.es[q] < N) facts_of[x.es[q]].push_back(f0 + (uint32_t)j);
    }
    keyed.join();
  }
  uint64_t key(const St& s) const { return st_key(s, [&](uint32_t r) { return name_key_of(r); }); }
  // A version's display: the document's key as hex ("doc:" and 16 hex digits).
  std::string doc_ref(uint32_t d) const { return "doc:" + hexs(docs[d].key); }
  // The version a stored fact was first read in (its first witness's first), or UINT32_MAX for a fact of a row (no document).
  uint32_t ver_of(const PFact& f) const { return f.wit.empty() ? UINT32_MAX : f.wit[0].first; }
};

// A template row: a fact of the prose reader that is one relation between two names and nothing else, kept as
// (relation, subject, object, flags) in its relation's group. flags: 1 negated, 2 hedged (possible, not stated as so).
bool is_row(const St& s) {
  if (s.sec != 1 || s.flags != FL_PROSE || s.touch || s.conf != 80 || s.neg || s.status || s.gate || s.vf || !s.ents.empty() || !s.nums.empty() || !s.q.empty() ||
      s.r.size() != 1 || !s.sc.empty() || !s.ac.empty() || !s.stds.empty() || s.hb || s.ht || s.he)
    return false;
  if (s.mod && s.mod != hyp_val()) return false;
  const Rl& r = s.r[0];
  return !(r.pred & 1) && !r.mod && (!r.neg || r.neg == not_val()) && !r.rev && !r.match && r.w == 100;
}
St row_st(Val pred, uint32_t a, uint32_t b, uint8_t fl) {
  St s;
  s.sec = 1;
  s.flags = FL_PROSE;
  if (fl & 2) s.mod = hyp_val();
  Rl r;
  r.pred = pred; r.s = a; r.o = b;
  if (fl & 1) r.neg = not_val();
  s.r.push_back(r);
  return s;
}
uint8_t row_flags(const St& s) {
  return (uint8_t)((s.r[0].neg ? 1 : 0) | (s.mod ? 2 : 0));
}
// A row's identity without building its statement. The bytes a row is keyed by (put_st) are the same for every row of one
// relation and one flags byte up to its two names, which come last, each as its 8-byte key. So the hash of what comes before
// the names is made once per (relation, flags), and a row's key is that state run over its two names' keys: the value
// st_key(row_st(R, x, y, fl)) gives, in sixteen steps instead of a statement built, written and hashed. A relation whose row
// is not laid out so (none is; `ok` says) is keyed the long way.
struct RowKeys {
  std::vector<uint64_t> pre;  // (relation code, flags) -> the hash of the row's bytes before its names
  std::vector<uint8_t> ok;    // whether that row ends with its two names and names nothing else
  RowKeys() : pre((size_t)kVocabN * 4, 0), ok((size_t)kVocabN * 4, 0) {
    const uint64_t ka = 0x0123456789ABCDEFull, kb = 0xFEDCBA9876543210ull;
    for (uint32_t c = 0; c < kVocabN; c++)
      for (uint8_t fl = 0; fl < 4; fl++) {
        rec::Out o;
        int named = 0;
        put_st(o, row_st((Val)(c << 1), 0, 1, fl), [&](rec::Out& w, uint32_t ref) {
          const uint64_t k = ref ? kb : ka;
          w.b.append((const char*)&k, 8);
          named++;
        });
        const size_t n = o.b.size(), i = (size_t)c * 4 + fl;
        if (named != 2 || n < 16 || memcmp(o.b.data() + n - 16, &ka, 8) || memcmp(o.b.data() + n - 8, &kb, 8)) continue;
        pre[i] = rec::fnv64(o.b.data(), n - 16);
        ok[i] = 1;
      }
  }
  // the hash h run over a name's key (rec::fnv64's step, over the key's 8 bytes as st_key writes them)
  static uint64_t more(uint64_t h, uint64_t k) {
    const unsigned char* q = (const unsigned char*)&k;
    for (int i = 0; i < 8; i++) { h ^= q[i]; h *= 1099511628211ULL; }
    return h;
  }
  // whether the row of relation `pred` (flags fl) is keyed the short way, and its key from its names' keys
  bool has(Val pred, uint8_t fl) const { return !(pred & 1) && (pred >> 1) < kVocabN && ok[(size_t)(pred >> 1) * 4 + fl]; }
  uint64_t key(Val pred, uint64_t ka, uint64_t kb, uint8_t fl) const { return more(more(pre[(size_t)(pred >> 1) * 4 + fl], ka), kb); }
};
const RowKeys& row_keys() {
  static actor::Lazy<const RowKeys> k;
  return k([] { return RowKeys(); });
}
// A table from a 64-bit identity to a fact: open addressing, the identity its own hash (mixed once), so a lookup is a probe
// or two of one array where a node table follows a pointer for each. One thread writes it at a time (the run's sequential
// steps); between writes any number of actors read it.
struct KeyMap {
  static constexpr uint32_t NONE = UINT32_MAX;
  std::vector<uint64_t> keys;
  std::vector<uint32_t> vals;  // NONE: an empty slot
  size_t n = 0, mask = 0;
  int shift = 64;
  explicit KeyMap(size_t room = 0) { grow(room); }
  size_t home(uint64_t k) const { return (size_t)((k * 0x9E3779B97F4A7C15ull) >> shift); }
  void grow(size_t room) {
    size_t cap = 16;
    int bits = 4;
    while (cap < room * 2) { cap <<= 1; bits++; }
    if (cap <= keys.size()) return;
    std::vector<uint64_t> ok(cap, 0);
    std::vector<uint32_t> ov(cap, NONE);
    ok.swap(keys);
    ov.swap(vals);
    mask = cap - 1;
    shift = 64 - bits;
    for (size_t i = 0; i < ov.size(); i++)
      if (ov[i] != NONE) {
        size_t j = home(ok[i]);
        while (vals[j] != NONE) j = (j + 1) & mask;
        keys[j] = ok[i];
        vals[j] = ov[i];
      }
  }
  // the fact of identity k, or null
  const uint32_t* find(uint64_t k) const {
    for (size_t j = home(k);; j = (j + 1) & mask) {
      if (vals[j] == NONE) return nullptr;
      if (keys[j] == k) return &vals[j];
    }
  }
  uint32_t* find(uint64_t k) { return const_cast<uint32_t*>(static_cast<const KeyMap*>(this)->find(k)); }
  bool count(uint64_t k) const { return find(k) != nullptr; }
  // k's fact, set to v if it has none (second: whether it was set)
  std::pair<uint32_t*, bool> emplace(uint64_t k, uint32_t v) {
    if ((n + 1) * 2 > keys.size()) grow(keys.size());
    for (size_t j = home(k);; j = (j + 1) & mask) {
      if (vals[j] == NONE) { keys[j] = k; vals[j] = v; n++; return {&vals[j], true}; }
      if (keys[j] == k) return {&vals[j], false};
    }
  }
  void set(uint64_t k, uint32_t v) { *emplace(k, v).first = v; }
};
// A claim table: every actor offers candidates at once, each for a statement (a 64-bit identity), and each statement gets one
// slot, claimed by compare-exchange by whichever candidate reaches it first. Which one that is depends on the threads, so
// nothing is read from it but the statement: what a slot keeps is the least of its candidates by a fixed order (keep(): a
// compare-exchange loop), the same whatever ran where. No lock; a slot is never given up, so a probe never misses.
struct Claims {
  struct Slot { std::atomic<uint32_t> own, first, best; uint32_t fact; };  // candidates + 1 (0: none); the statement's fact
  Slot* slots = nullptr;
  size_t mask = 0;
  int shift = 64;
  explicit Claims(size_t room) {
    size_t cap = 16;
    int bits = 4;
    while (cap < room * 2) { cap <<= 1; bits++; }
    slots = static_cast<Slot*>(::operator new(cap * sizeof(Slot)));
    actor::parallel_for(cap, 1 << 16, [&](size_t b, size_t e) {
      for (size_t i = b; i < e; i++) { Slot* s = new (slots + i) Slot; s->own.store(0, std::memory_order_relaxed); s->first.store(0, std::memory_order_relaxed); s->best.store(0, std::memory_order_relaxed); s->fact = UINT32_MAX; }
    });
    mask = cap - 1;
    shift = 64 - bits;
  }
  Claims(const Claims&) = delete;
  Claims& operator=(const Claims&) = delete;
  ~Claims() { ::operator delete(slots); }
  size_t home(uint64_t k) const { return (size_t)((k * 0x9E3779B97F4A7C15ull) >> shift); }
  // The slot of candidate c's statement (identity k), claimed if no candidate of it came before. key_of(candidate): its
  // statement's identity.
  template <class KeyOf> uint32_t claim(uint32_t c, uint64_t k, KeyOf&& key_of) {
    for (size_t j = home(k);; j = (j + 1) & mask) {
      uint32_t o = slots[j].own.load(std::memory_order_acquire);
      if (!o && slots[j].own.compare_exchange_strong(o, c + 1, std::memory_order_acq_rel, std::memory_order_acquire)) return (uint32_t)j;
      if (key_of(o - 1) == k) return (uint32_t)j;
    }
  }
  // the slot of the statement of identity k, or UINT32_MAX (once every actor is done)
  template <class KeyOf> uint32_t find(uint64_t k, KeyOf&& key_of) const {
    for (size_t j = home(k);; j = (j + 1) & mask) {
      const uint32_t o = slots[j].own.load(std::memory_order_acquire);
      if (!o) return UINT32_MAX;
      if (key_of(o - 1) == k) return (uint32_t)j;
    }
  }
  // a keeps candidate c if it has none, or if c comes before the one it has by `before` (a strict total order)
  template <class Before> static void keep(std::atomic<uint32_t>& a, uint32_t c, Before&& before) {
    uint32_t cur = a.load(std::memory_order_acquire);
    while ((!cur || before(c, cur - 1)) && !a.compare_exchange_weak(cur, c + 1, std::memory_order_acq_rel, std::memory_order_acquire)) {}
  }
};

// The gates' geometry every program carries (written into it, read back and run from it): per relation with a geometric
// meaning, its space, its role, the relation a containment gives, and whether the sphere it was placed in gives it.
struct GateDefSrc { const char *rel, *conc; uint8_t space, role, direct; };
const GateDefSrc kGateDefs[] = {
    {"located_in", "located_in", SP_PLACE, RO_PLACE, 1}, {"capital_of", "located_in", SP_PLACE, RO_PLACE, 1},
    {"part_of", "located_in", SP_PLACE, RO_MARK, 0},     {"born_in", "born_in", SP_PLACE, RO_MARK, 1},
    {"died_in", "died_in", SP_PLACE, RO_MARK, 1},        {"lives_in", "lives_in", SP_PLACE, RO_MARK, 1},
    {"found_in", "found_in", SP_PLACE, RO_MARK, 1},      {"is_a", "is_a", SP_KIND, RO_KIND, 1}};
std::string put_defs() {
  rec::Out o;
  o.u(sizeof kGateDefs / sizeof kGateDefs[0]);
  for (auto& d : kGateDefs) { o.u(vocab_code(d.rel)); o.u(vocab_code(d.conc)); o.u(d.space); o.u(d.role); o.u(d.direct); }
  return o.b;
}
bool get_defs(const std::string& c, std::vector<GDef>& out) {
  rec::In in(c);
  const uint64_t n = in.u();
  if (n > 64) return false;
  std::set<uint32_t> seen;
  for (uint64_t i = 0; i < n && in.ok; i++) {
    GDef d;
    d.rel = (uint32_t)in.u(); d.conc = (uint32_t)in.u(); d.space = (uint8_t)in.u(); d.role = (uint8_t)in.u(); d.direct = (uint8_t)in.u();
    if (!d.rel || !d.conc || d.rel >= kVocabN || d.conc >= kVocabN || d.space < SP_PLACE || d.space >= SP_N || d.role < RO_PLACE || d.role > RO_MARK || d.direct > 1 ||
        !seen.insert(d.rel).second) return false;
    out.push_back(d);
  }
  return in.ok && in.i == c.size();
}
const std::vector<GDef>& default_defs() {
  static actor::Lazy<const std::vector<GDef>> d;
  return d([] { std::vector<GDef> v; get_defs(put_defs(), v); return v; });
}
// A gate's geometry as it reads.
std::string def_str(const GDef& d) {
  const std::string r = vocab(d.rel), c = vocab(d.conc);
  const char* sp = d.space == SP_PLACE ? "PLACE" : "KIND";
  const std::string what = d.role == RO_PLACE ? "an individual's sphere in the object's, a kind's point in it"
                            : d.role == RO_KIND ? "a kind's sphere in the object's, an individual's point in it"
                                                : "the subject's point in the object's sphere";
  return r + "(x,y) in " + sp + ": " + what + "; x " + c + " every sphere it lies in" + (d.direct ? "" : " beyond y's");
}

std::string header(uint8_t flags) {
  std::string h = "SYNP";
  h += (char)kVersion; h += (char)kProfile; h += (char)flags; h += (char)0;
  syn::put32(h, mm::crc32(h, 8));
  return h;
}
bool is_sketch(const std::string& w) { return w.size() >= 12 && w.compare(0, 4, "SYNP") == 0 && (unsigned char)w[4] == kVersion && (unsigned char)w[5] == kProfile; }

// ---------------------------------------------------------------- the circuit's order and columns (format 13)
// The wires' order: kinds first, then every other name; within each, by the name read from its end (byte by byte from the last),
// a shorter name before every name that ends with it, then by type. So a kind follows the kind whose name it narrows (its
// head: "pneumonia", then "bacterial pneumonia", "severe pneumonia"), depth first, and names that share an end are neighbours.
bool wire_before(const std::string& a, uint8_t ta, const std::string& b, uint8_t tb) {
  const bool ka = ta == kind_type(), kb = tb == kind_type();
  if (ka != kb) return ka;
  size_t i = a.size(), j = b.size();
  while (i && j) {
    const unsigned char x = (unsigned char)a[--i], y = (unsigned char)b[--j];
    if (x != y) return x < y;
  }
  if (i != j) return i < j;
  return ta < tb;
}
// The bytes a name shares at its end with the one before it (at most all of the shorter).
size_t shared_end(const std::string& prev, const std::string& s) {
  size_t e = 0;
  while (e < s.size() && e < prev.size() && s[s.size() - 1 - e] == prev[prev.size() - 1 - e]) e++;
  return e;
}
// A relation gate as the circuit column holds it: its relation's code, subject and object wires, flags (1 negated, 2 hedged).
struct Row { uint32_t rel = 0, s = 0, o = 0; uint8_t fl = 0; };
// The relation gates (in order: by relation, object, subject, flags) as four parts, each its length then its bytes: runs (their
// number, then per run of one relation its code and its gates), objects (per gate its object wire: the first of a run as it is,
// each next as the zigzag difference from the one before), subjects (per gate its subject wire: as it is when its object is not
// the one before's, else the difference from the one before's), flags (a byte each).
void put_rows(rec::Out& o, const std::vector<Row>& rs) {
  rec::Out runs, obj, sub;
  std::string fl;
  uint64_t nrun = 0;
  for (size_t i = 0; i < rs.size();) {
    size_t j = i;
    while (j < rs.size() && rs[j].rel == rs[i].rel) j++;
    runs.u(rs[i].rel); runs.u(j - i); nrun++;
    for (size_t k = i; k < j; k++) {
      const bool same = k > i && rs[k].o == rs[k - 1].o;
      if (k == i) obj.u(rs[k].o); else obj.z((int64_t)rs[k].o - (int64_t)rs[k - 1].o);
      sub.u(same ? rs[k].s - rs[k - 1].s : rs[k].s);
      fl += (char)rs[k].fl;
    }
    i = j;
  }
  rec::Out r0;
  r0.u(nrun);
  r0.b += runs.b;
  o.bytes(r0.b); o.bytes(obj.b); o.bytes(sub.b); o.bytes(fl);
}
// Reads put_rows's parts: n gates, wires below nn; false unless they read exactly, in order, within the vocabulary.
bool get_rows(const std::string& c, uint64_t n, uint64_t nn, std::vector<Row>& out) {
  rec::In in(c);
  const std::string r0 = in.bytes(), ob = in.bytes(), sb = in.bytes(), fl = in.bytes();
  if (!in.ok || in.i != c.size() || fl.size() != n) return false;
  rec::In rr(r0), oo(ob), ss(sb);
  const uint64_t nrun = rr.u();
  out.clear();
  out.reserve(n);
  uint32_t prel = 0;
  for (uint64_t r = 0; r < nrun && rr.ok; r++) {
    const uint64_t rel = rr.u(), cnt = rr.u();
    if (!rr.ok || rel == 0 || rel >= kVocabN || (r && rel <= prel) || cnt == 0 || cnt > n - out.size()) return false;
    prel = (uint32_t)rel;
    for (uint64_t k = 0; k < cnt; k++) {
      Row x;
      x.rel = (uint32_t)rel;
      const int64_t ov = k == 0 ? (int64_t)oo.u() : (int64_t)out.back().o + oo.z();
      if (!oo.ok || ov < 0 || (uint64_t)ov >= nn) return false;
      x.o = (uint32_t)ov;
      const bool same = k > 0 && x.o == out.back().o;
      if (k > 0 && x.o < out.back().o) return false;
      const uint64_t sv = same ? out.back().s + ss.u() : ss.u();
      if (!ss.ok || sv >= nn) return false;
      x.s = (uint32_t)sv;
      x.fl = (uint8_t)fl[out.size()];
      if (x.fl > 3) return false;
      out.push_back(x);
    }
  }
  return rr.ok && oo.ok && ss.ok && out.size() == n && rr.i == r0.size() && oo.i == ob.size() && ss.i == sb.size();
}

void run_program(Program& p);
// Reads a program; run: and runs its rules (the derived facts follow the stored ones).
bool read(const std::string& w, Program& p, std::string& why, bool run = true) {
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
  p.t.bytes = b.u(); p.t.docs = b.u(); p.t.parts = b.u(); p.t.stmts = b.u(); p.t.cut = b.u();
  p.t.analyzer = b.u(); p.t.part_size = b.u(); p.t.versions = b.u();
  const uint64_t nr = b.u(), nt = b.u(), nn = b.u(), nv = b.u(), nd = b.u();
  if (!b.ok || p.t.cut > 1 || b.i + 32 > body.size() || nr > body.size() || nt > body.size() || nn > body.size() || nv > body.size() || nd > body.size()) { why = "bad totals"; return false; }
  const uint64_t nf = nr + nt;
  p.prev = body.substr(b.i, 32); b.i += 32;
  enum { C_NAMES, C_TYPES, C_FACTS, C_WIT, C_VERS, C_DOCS, C_CIRCUIT, C_GEO, C_N };
  std::string col[C_N];
  for (auto& c : col) { c = b.bytes(); if (!b.ok) { why = "bad column"; return false; } }
  if (b.i != body.size()) { why = "trailing body bytes"; return false; }
  if (nn != col[C_TYPES].size() || nd * 8 > col[C_DOCS].size()) { why = "column sizes disagree"; return false; }
  // the names: each the bytes it adds before the end it shares with the one before it
  {
    rec::In nc(col[C_NAMES]);
    for (uint64_t k = 0; k < nn; k++) {
      const uint64_t e = nc.u();
      const size_t z = nc.ok ? col[C_NAMES].find('\0', nc.i) : std::string::npos;
      if (z == std::string::npos || (k == 0 ? e != 0 : e > p.names.back().size())) { why = "bad names"; return false; }
      std::string s = col[C_NAMES].substr(nc.i, z - nc.i);
      if (e) s.append(p.names.back(), p.names.back().size() - e, e);
      if (s.empty()) { why = "bad names"; return false; }
      p.names.push_back(std::move(s));
      nc.i = z + 1;
    }
    if (nc.i != col[C_NAMES].size()) { why = "bad names"; return false; }
  }
  p.types.assign(col[C_TYPES].begin(), col[C_TYPES].end());
  if (!get_defs(col[C_GEO], p.defs)) { why = "bad gate geometry"; return false; }
  // documents and versions first: facts refer to them
  rec::In dc(col[C_DOCS]);
  for (uint64_t i = 0; i < nd; i++) {
    PDoc d;
    if (dc.i + 8 > col[C_DOCS].size()) { why = "bad documents"; return false; }
    d.key = col[C_DOCS].substr(dc.i, 8); dc.i += 8;
    d.latest = (uint32_t)dc.u();
    p.docs.push_back(d);
  }
  rec::In vc(col[C_VERS]);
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
  p.facts.reserve((size_t)nf * 3);  // and room for what the run derives (run_program)
  p.facts.resize(nf);
  // the circuit: the relation gates (in order: relation, object, subject), then the typed gates
  rec::In fc(col[C_FACTS]);
  {
    std::vector<Row> rs;
    if (!get_rows(col[C_CIRCUIT], nr, nn, rs)) { why = "bad circuit"; return false; }
    for (size_t f = 0; f < nr; f++) p.facts[f].s = row_st((Val)(rs[f].rel << 1), rs[f].s, rs[f].o, rs[f].fl);
  }
  for (size_t f = nr; f < nf; f++) {
    PFact& x = p.facts[f];
    if (!get_st(fc, x.s)) { why = "bad typed gate"; return false; }
    bool ok = true;
    each_name(x.s, [&](uint32_t r) { ok = ok && r < nn; });
    if (!ok) { why = "name index out of range"; return false; }
  }
  p.rows = nr;
  rec::In wc(col[C_WIT]);
  for (size_t f = 0; f < nf; f++) {
    PFact& x = p.facts[f];
    const uint64_t nw = wc.u();
    for (uint64_t k = 0; k < nw && k < 8; k++) {
      Wit t;
      t.first = (uint32_t)wc.u(); t.last = t.first + (uint32_t)wc.u();
      if (t.first >= nv || t.last >= nv) { why = "witness out of range"; return false; }
      x.wit.push_back(t);
    }
  }
  if (!fc.ok || !wc.ok || !vc.ok || !dc.ok || fc.i != col[C_FACTS].size() || wc.i != col[C_WIT].size() || vc.i != col[C_VERS].size() || dc.i != col[C_DOCS].size()) {
    why = "bad columns";
    return false;
  }
  p.keys();
  actor::parallel_for(p.facts.size(), 1024, [&](size_t b, size_t e) { for (size_t f = b; f < e; f++) p.facts[f].key = p.key(p.facts[f].s); });
  p.stored = p.facts.size();
  {
    // beside the run (it reads only the names), a long job: a whole stage, not a chunk for a thread waiting on a kernel
    actor::Background names_ix(1, 1, [&](size_t, size_t) { p.index_names(); }, true);
    if (run) run_program(p);
    names_ix.join();
  }
  p.index_facts();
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

// A row of a dataset (stream ref "rows/N") is no document that comes back in a new version: it has no version, and its facts
// no witnesses.
bool is_row_ref(const std::string& ref) { return ref.compare(0, 5, "rows/") == 0; }
// What a statement says, for the order facts go into a program: 0 a fact of the prose reader (a relation between two names,
// or a name's figure or date), 1 the analyzer's relation or figure of a name, 2 any other typed field, 3 only names (a mention).
uint8_t tier_of(const St& s) {
  if (s.flags & FL_PROSE) return 0;
  if (!s.r.empty() || (!s.q.empty() && !s.ents.empty())) return 1;
  if (!s.q.empty() || !s.sc.empty() || !s.ac.empty() || !s.stds.empty() || s.hb || s.ht || s.he || s.status || s.gate) return 2;
  return 3;
}
// The prose reader's unit as a program unit.
uint32_t prose_unit(uint8_t u) {
  if (!u || u >= pr::kUnitN) return 0;
  static const std::pair<const char*, const char*> m[] = {
      {"c", "°C"}, {"f", "°F"}, {"k", "K"}, {"w", "W"}, {"kw", "kW"}, {"mw", "MW"}, {"j", "J"}, {"hz", "Hz"}, {"mhz", "MHz"}, {"ghz", "GHz"},
      {"pa", "Pa"}, {"kpa", "kPa"}, {"au", "AU"}, {"gbp", "GBP"}, {"usd", "USD"}, {"eur", "EUR"}, {"percent", "%"}, {"person", "people"},
      {"day", "d"}, {"hour", "h"}, {"minute", "min"}, {"second", "s"}, {"kb", "KB"}, {"mb", "MB"}, {"gb", "GB"}};
  const char* n = pr::kUnits[u];
  for (auto& x : m) if (!strcmp(x.first, n)) return unit_code(x.second);
  return unit_code(n);
}

// A fact of the prose reader as a typed statement: a relation between two names (in one direction: has_part is part_of
// the other way, parent_of child_of, and a symmetric one goes from the name with the smaller key), or a name's figure or
// date. No word of the sentence is kept: only the names and the schema's codes.
template <class Slot, class Key> bool prose_statement(const pr::Fact& f, St& s, Slot&& slot, Key&& key) {
  if (f.s.kind != pr::A_NAME || f.s.name.empty()) return false;
  const uint32_t hyp = vocab_code("hypothetical"), no = vocab_code("not");
  // the names as names (clean_name): a name that is only marks, a pronoun or an owner's word gives no statement
  const std::string sn = clean_name(f.s.name), on = f.o.kind == pr::A_NAME ? clean_name(f.o.name) : std::string();
  // the prose reader's names are its own noun phrases: a letter is enough ("B12", "M81"); a pronoun or an owner's phrase is none
  auto letter = [](const std::string& x) { for (unsigned char c : x) if (isalpha(c) || c >= 0xC0) return true; return false; };
  if (!letter(sn) || (f.o.kind == pr::A_NAME && !letter(on))) return false;
  auto nm = [&](const pr::Arg& a) { return slot(&a == &f.s ? sn : on, a.kind_name ? kind_type() : T_ENTITY); };  // one individual, or a kind
  uint32_t pred = vocab_code(pr::rel_name(f.rel));
  if (!pred) return false;
  s = St();
  s.sec = 1;
  s.flags = FL_PROSE;
  if (f.hedged) s.mod = (Val)(hyp << 1);
  if (f.o.kind == pr::A_NAME) {
    if (f.o.name.empty()) return false;
    uint32_t a = nm(f.s), b = nm(f.o);
    if (a == b) return false;
    if (f.rel == pr::R_HAS_PART) { pred = vocab_code("part_of"); std::swap(a, b); }
    else if (f.rel == pr::R_PARENT_OF) { pred = vocab_code("child_of"); std::swap(a, b); }
    else if (pr::kRels[f.rel].symmetric && key(a) > key(b)) std::swap(a, b);
    Rl r;
    r.pred = (Val)(pred << 1); r.s = a; r.o = b;
    if (f.neg) r.neg = (Val)(no << 1);
    s.r.push_back(r);
    if (f.count) { Qt q; q.about = (Val)(vocab_code("count") << 1); q.m = f.count; s.q.push_back(q); }
    return true;
  }
  s.ents.push_back(nm(f.s));
  if (f.neg) s.neg = (Val)(no << 1);
  Qt q;
  if (f.o.kind == pr::A_VALUE) {
    if (!f.o.attr || !std::isfinite(f.o.value)) return false;
    const uint32_t at = vocab_code(pr::kAttrs[f.o.attr]);
    if (!at) return false;
    q.about = (Val)(at << 1); q.unit = prose_unit(f.o.unit);
    decimal(f.o.value, q.m, q.e);
  } else if (f.o.kind == pr::A_DATE) {
    q.about = (Val)(pred << 1); q.unit = unit_code("date");
    q.m = (int64_t)f.o.year * 10000 + f.o.month * 100 + f.o.day;
  } else return false;
  s.q.push_back(q);
  return true;
}

// What a sketch reads off one analysed part, read on any thread: its record's source fields, its record's statements and its
// prose's facts as typed statements over the part's own names, each with its key. stream::Options::prepare (prepare_part) makes
// it in the analysis kernel, beside the record, so the sink (add_part), which runs in order on one thread, only names and holds
// what was read: the same slot() calls, in the same order, and the same statements as reading the part there would make.
struct PrePart {
  bool rec = false;                                   // the part has a record (its text was analysed)
  std::string applies, ctx, ws;                       // its source's applies, context name and workspace
  bool ctx_ok = false, kind_ok = false, ws_ok = false;
  uint32_t kind = 0;                                  // its context's kind (vocab)
  uint64_t counted = 0;                               // statements its record holds (record_statements counts them)
  NameTab n;                                          // the record's names
  struct S { St s; uint64_t key = 0, off = 0, len = 0, line = 0; };  // where in the part it was read (off, len; line from 1)
  std::vector<S> stmts;                               // the record's statements over n, each with its key
  NameTab pn;                                         // the prose facts' names
  std::vector<std::pair<std::string, uint8_t>> calls; // every name the prose facts ask a slot for, in order, as written
  std::vector<uint32_t> cref;                         // each call's name in pn
  struct Pr { St s; uint64_t key = 0; uint32_t end = 0, off = 0, len = 0, line = 0; bool ok = false; };  // end: where its calls end in calls
  std::vector<Pr> prose;
};
const char kPreKind = 0;  // stream::Options::pre_kind for prepare_part
// A part read as the writer reads it. analyse: its text analysed here (analyze_typed: the typed record, no JSON); else its
// record as the stream gave it (JSON; none when the part was skipped).
std::shared_ptr<const PrePart> read_part(const stream::Part& p, bool analyse) {
  std::shared_ptr<PrePart> x = std::make_shared<PrePart>();
  auto take = [&](const ARec& r) {
    x->rec = true;
    x->applies = r.applies;
    x->ctx_ok = !r.ctx_name.empty() && r.ctx_name != "default";
    if (x->ctx_ok) x->ctx = r.ctx_name;
    x->kind_ok = r.has_ctx_kind;
    if (x->kind_ok) x->kind = vocab_code(r.ctx_kind);
    x->ws_ok = !r.workspace.empty();
    if (x->ws_ok) x->ws = r.workspace;
    NameTab& n = x->n;
    record_statements(r, n, x->counted, [&](const Read& rd) {
      x->stmts.push_back({rd.s, st_key(rd.s, [&](uint32_t ref) { return n.k[ref]; }), rd.off, rd.len, rd.line});
    });
  };
  if (analyse) take(analyze_typed(p.text, p.part_ref));
  else if (!p.record.empty()) {
    Parser ps(p.record);
    const J r = ps.all();
    if (ps.ok && r.t == 'o') take(record_of_json(r));
  }
  for (const pr::Fact& f : pr::decode(p.facts)) {
    PrePart::Pr q;
    q.ok = prose_statement(f, q.s, [&](const std::string& nm, uint8_t t) {
      const uint32_t ref = x->pn.ref(nm, t);
      x->calls.push_back({nm, t});
      x->cref.push_back(ref);
      return ref;
    }, [&](uint32_t ref) { return x->pn.k[ref]; });
    if (q.ok) q.key = st_key(q.s, [&](uint32_t ref) { return x->pn.k[ref]; });
    q.end = (uint32_t)x->calls.size();
    q.off = f.off; q.len = f.len; q.line = f.line;
    x->prose.push_back(std::move(q));
  }
  return x;
}
// stream::Options::prepare for a sketch's sink (with pre_kind = &kPreKind): the part's text analysed typed, in the analysis
// kernel.
std::shared_ptr<const void> prepare_part(const stream::Part& p) { return read_part(p, true); }
// Stream options for a sketch: each part analysed and read in the analysis kernel, typed (no JSON record is made).
stream::Options sketch_stream(stream::Options o) { o.prepare = prepare_part; o.pre_kind = &kPreKind; o.record = false; return o; }
// A part as the writer reads it: what the analysis kernel made (sketch_stream), or, for a part streamed otherwise, read here
// from its record (own holds it).
const PrePart* part_read(const stream::Part& p, std::shared_ptr<const PrePart>& own) {
  if (p.pre_kind == &kPreKind && p.pre) return static_cast<const PrePart*>(p.pre.get());
  own = read_part(p, false);
  return own.get();
}

class Sketch {
 public:
  explicit Sketch(const Options& o = Options()) : o_(o) { prev_.assign(32, '\0'); }

  // Continues from a program written before: its facts, names and versions, its totals; the next program names it as its
  // previous.
  bool load(const std::string& wire, std::string& why) {
    Program p;
    if (!read(wire, p, why, false)) return false;
    *this = Sketch(o_);
    t_ = p.t; prev_ = p.digest;
    add(p, false, 0);
    return true;
  }
  // Another program's gates added to these (a branch merged, a program imported): a gate both hold is one gate (it keeps the
  // witnesses of both); the totals add up. base: the program both grew from (a branch's fork point), or empty: the totals are
  // the other's less the base's, and its versions after the base's are numbered after these.
  bool merge(const std::string& wire, std::string& why, const std::string& base_wire = "") {
    Program p, b;
    if (!read(wire, p, why, false)) return false;
    if (!base_wire.empty() && !read(base_wire, b, why, false)) { why = "the fork point: " + why; return false; }
    auto less = [](uint64_t x, uint64_t y) { return x > y ? x - y : 0; };
    t_.bytes += less(p.t.bytes, b.t.bytes); t_.docs += less(p.t.docs, b.t.docs); t_.parts += less(p.t.parts, b.t.parts);
    t_.stmts += less(p.t.stmts, b.t.stmts);
    t_.cut = std::max(t_.cut, p.t.cut);
    add(p, true, b.t.versions);
    return true;
  }

  // The time the next documents are put at (seconds; 0: midnight UTC of the date each says it applies from, or 0).
  void set_time(int64_t t) { time_ = t; }
  // One analysed part of a document (src/stream.cpp): its first part starts the document's new version (a row's has none).
  // Its statements and its prose's facts are observed (nothing of where in the text is kept).
  // A part made with sketch_stream() options was read in the analysis kernel (p.pre); any other is read here, the same way.
  void add_part(const stream::Part& p) {
    std::shared_ptr<const PrePart> own;
    const PrePart* x = part_read(p, own);
    t_.bytes += p.text.size();
    t_.parts++;
    if (p.index == 0 || p.ref != cur_ref_) {
      cur_ref_ = p.ref;
      if (is_row_ref(p.ref)) cur_ver_ = UINT32_MAX; else begin_version(p.ref);
    }
    if (x->rec) {
      if (cur_ver_ != UINT32_MAX) {
        Ver& v = vers_[cur_ver_];
        if (!v.applies && !x->applies.empty()) {
          v.applies = slot(x->applies, T_LABEL) + 1;
          if (!time_) v.time = day_of(x->applies) * 86400L;
        }
        if (!v.ctx && x->ctx_ok) v.ctx = slot(x->ctx, T_LABEL) + 1;
        if (!v.kind && x->kind_ok) v.kind = x->kind;
        if (!v.ws && x->ws_ok) v.ws = slot(x->ws, T_LABEL) + 1;
      }
      t_.stmts += x->counted;
      const NameTab& n = x->n;
      std::vector<uint32_t> map(n.v.size(), UINT32_MAX);
      std::vector<uint32_t> set;  // the refs mapped for this statement (each statement asks for its names afresh)
      for (const PrePart::S& q : x->stmts) {
        for (uint32_t r : set) map[r] = UINT32_MAX;
        set.clear();
        const St s = remap(q.s, [&](uint32_t ref) {
          if (map[ref] == UINT32_MAX) { map[ref] = slot_k(n.v[ref].first, n.v[ref].second, n.k[ref]); set.push_back(ref); }
          return map[ref];
        });
        observe_k(s, q.key);
      }
    }
    std::vector<uint32_t> g(x->pn.v.size(), UINT32_MAX);
    uint32_t c = 0;
    for (const PrePart::Pr& f : x->prose) {
      t_.stmts++;
      for (; c < f.end; c++) g[x->cref[c]] = slot_k(x->calls[c].first, x->calls[c].second, x->pn.k[x->cref[c]]);
      if (f.ok) observe_k(remap(f.s, [&](uint32_t ref) { return g[ref]; }), f.key);
    }
    if (facts_.size() >= 2 * cap() || live() > 8 * cap()) prune(cap());
  }
  void add_doc() { t_.docs++; }

  // The program: as many gates as fit in the text's bytes / ratio, in the program's order (by tier, then how the gate joins
  // the circuit, then identity: see order()), written in structural order (relation gates by relation, object and subject). seed: an Ed25519 seed (32 raw
  // bytes) to sign it with, or empty. A plain relation that the geometry of the gates before it gives is not written: running
  // the program gives it back.
  std::string write(const std::string& seed = "") {
    const std::vector<uint32_t> order = this->order();
    const uint64_t budget = this->budget();
    std::vector<uint64_t> dropped;
    // the program of the first k gates of the order: their circuit less what its geometry gives back
    auto program = [&](size_t k) { dropped.clear(); return encode(circuit(order, k, dropped), k < order.size(), seed); };
    std::string best = program(0);
    std::vector<uint64_t> best_dropped;
    last_k_ = 0;
    implied_.clear();
    if (best.size() >= budget || order.empty()) return best;
    {
      std::string w = program(order.size());
      if (w.size() <= budget) { last_k_ = order.size(); implied_ = dropped; return w; }
    }
    // The most facts that fit, to within 1/256: guesses scaled by the bytes each took, then halving.
    size_t lo = 0, hi = order.size();  // lo fits, hi does not
    size_t k = std::min(hi - 1, (size_t)std::max<uint64_t>(1, budget / 12));
    for (int it = 0; it < 40 && k > lo && k < hi; it++) {
      std::string w = program(k);
      const size_t wn = w.size();
      if (wn <= budget) { lo = k; best.swap(w); best_dropped.swap(dropped); } else hi = k;
      if (hi - lo <= std::max<size_t>(1, lo / 256)) break;
      size_t g = lo + (hi - lo) / 2;
      if (it < 4) g = (size_t)((double)k * (double)budget / (double)std::max<size_t>(1, wn) * (wn <= budget ? 0.995 : 0.98));
      k = std::max(lo + 1, std::min(hi - 1, g));
    }
    last_k_ = lo;
    implied_.swap(best_dropped);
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
  size_t implied() const { return implied_.size(); }  // gates the last write left to the geometry
  const std::vector<uint64_t>& implied_keys() const { return implied_; }
  // The prose reader's gates the pool holds (they go first in the order).
  size_t prose_tracked() const { size_t n = 0; for (auto& f : facts_) n += f.tier == 0; return n; }
  // The program of the first k gates of the order, whether or not it fits the budget (to measure a format on given gates).
  std::string program_of(size_t k) const {
    const std::vector<uint32_t> o = order();
    k = std::min(k, o.size());
    std::vector<uint64_t> d;
    return encode(circuit(o, k, d), k < o.size(), "");
  }
  size_t capacity() const { return cap(); }
  uint64_t budget() const { return std::max<uint64_t>(t_.bytes / (o_.ratio ? o_.ratio : 1), o_.min_bytes); }

 private:
  struct WitS { uint32_t doc = 0, first = 0, last = 0; };
  struct Fact {
    uint64_t key = 0;
    std::string body;  // put_st with name slots
    uint8_t nw = 0, tier = 0;
    WitS w[2];
  };
  struct Name { std::string s; uint8_t type = 0; uint64_t key = 0; bool used = false; };
  struct Ver { uint32_t doc = 0; uint64_t seq = 0; int64_t time = 0; uint32_t applies = 0, ctx = 0, ws = 0, kind = 0; bool used = false; };  // names + 1
  struct Doc { std::string key; uint32_t latest = UINT32_MAX; bool used = false; };

  size_t live() const { return names_.size() - name_free_.size() + vers_.size() - ver_free_.size() + docs_.size() - doc_free_.size(); }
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
  // A name's slot. An individual is one however it is written ("France", "france"), and so is a kind; a kind and an
  // individual of the same words are two (name_key). It keeps the reading that goes first by a fixed rule, not the first read:
  // a type that says what it is (a service, a person) before none, then by type, then a spelling not all in capitals before
  // one that is, past four letters ("India" before "INDIA"; "XP" stays), then by bytes ("France" before "france"). So what an
  // entity is does not depend on how or in what order the text said it.
  static bool before(const std::string& a, uint8_t ta, const std::string& b, uint8_t tb) {
    if ((ta == T_ENTITY) != (tb == T_ENTITY)) return tb == T_ENTITY;
    if (ta != tb) return ta < tb;
    auto shout = [](const std::string& x) {
      size_t letters = 0;
      for (unsigned char c : x) { if (c >= 'a' && c <= 'z') return false; letters += c >= 'A' && c <= 'Z'; }
      return letters > 4;
    };
    const bool sa = shout(a), sb = shout(b);
    if (sa != sb) return sb;
    return a < b;
  }
  uint32_t slot(const std::string& s, uint8_t type) { return slot_k(s, type, name_key(s, type)); }
  uint32_t slot_k(const std::string& s, uint8_t type, uint64_t k) {  // k: name_key(s, type)
    auto it = name_idx_.find(k);
    if (it != name_idx_.end()) {
      Name& n = names_[it->second];
      if (type >= T_ENTITY && n.type >= T_ENTITY && before(s, type, n.s, n.type)) { n.s = s; n.type = type; }
      return it->second;
    }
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
  void begin_version(const std::string& ref) {
    const std::string h = unhex(rec::sha1_hex(ref)).substr(0, 8);
    const uint32_t d = doc_slot(h);
    const uint32_t v = take(vers_, ver_free_);
    vers_[v].doc = d; vers_[v].seq = ++t_.versions; vers_[v].time = time_;
    docs_[d].latest = v;
    cur_ver_ = v;
  }
  uint64_t key_of(const St& s) const { return st_key(s, [&](uint32_t r) { return names_[r].key; }); }

  // A statement read: the gate it is, held once (a statement read again is the same gate: its witnesses grow, nothing else).
  void observe(const St& s) { observe_k(s, key_of(s)); }
  void observe_k(const St& s, uint64_t h) {  // h: key_of(s)
    auto it = idx_.find(h);
    if (it != idx_.end()) {
      if (cur_ver_ != UINT32_MAX) witness(facts_[it->second], vers_[cur_ver_].doc, cur_ver_);
      return;
    }
    Fact f;
    f.key = h;
    rec::Out o;
    put_st(o, s, [](rec::Out& w, uint32_t r) { w.u(r); });
    f.body = std::move(o.b);
    f.tier = tier_of(s);
    if (cur_ver_ != UINT32_MAX) witness(f, vers_[cur_ver_].doc, cur_ver_);
    idx_.emplace(h, (uint32_t)facts_.size());
    facts_.push_back(std::move(f));
  }
  void witness(Fact& f, uint32_t doc, uint32_t ver) {
    for (int i = 0; i < f.nw; i++)
      if (f.w[i].doc == doc) { if (vers_[ver].seq > vers_[f.w[i].last].seq) f.w[i].last = ver; if (vers_[ver].seq < vers_[f.w[i].first].seq) f.w[i].first = ver; return; }
    if (f.nw < 2) f.w[f.nw++] = {doc, ver, ver};
  }
  // A program's stored gates added (one already held keeps its own place and gains the other's witnesses). merging: the
  // program's versions after base_versions (the versions both held at a branch's fork point; 0: none) are numbered after
  // these, so every version keeps a sequence number of its own.
  void add(const Program& p, bool merging, uint64_t base_versions) {
    std::vector<uint32_t> nslot(p.names.size()), dslot(p.docs.size()), vslot(p.vers.size());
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
    for (size_t fi = 0; fi < p.stored; fi++) {
      const PFact& x = p.facts[fi];
      auto it = idx_.find(x.key);
      if (it != idx_.end()) {
        Fact& f = facts_[it->second];
        for (auto& w : x.wit) { witness(f, vers_[vslot[w.first]].doc, vslot[w.first]); witness(f, vers_[vslot[w.last]].doc, vslot[w.last]); }
        continue;
      }
      Fact f;
      f.key = x.key;
      const St s = remap(x.s, [&](uint32_t r) { return nslot[r]; });
      rec::Out o;
      put_st(o, s, [](rec::Out& w, uint32_t r) { w.u(r); });
      f.body = std::move(o.b);
      f.tier = tier_of(s);
      for (auto& w : x.wit) { witness(f, vers_[vslot[w.first]].doc, vslot[w.first]); witness(f, vers_[vslot[w.last]].doc, vslot[w.last]); }
      idx_.emplace(f.key, (uint32_t)facts_.size());
      facts_.push_back(std::move(f));
    }
    if (facts_.size() >= 2 * cap()) prune(cap());
    else sweep();
  }
  // The held gates in the program's order: by tier; then by how each joins the circuit (links()); then by identity (the
  // 64-bit key). Nothing counted or estimated enters it: a gate read a thousand times goes where it would read once.
  std::vector<uint32_t> order() const {
    const std::vector<uint8_t> lk = links();
    std::vector<uint32_t> o(facts_.size());
    for (uint32_t i = 0; i < o.size(); i++) o[i] = i;
    std::sort(o.begin(), o.end(), [&](uint32_t a, uint32_t b) {
      const Fact &x = facts_[a], &y = facts_[b];
      if (x.tier != y.tier) return x.tier < y.tier;
      return lk[a] != lk[b] ? lk[a] < lk[b] : x.key < y.key;
    });
    return o;
  }
  // How each held gate joins the circuit: 0 a relation with a geometry (kGateDefs) whose subject or object is an end of
  // another such gate in its space (it nests, or holds, or shares a sphere: the geometry reads more from it); 1 a gate that
  // shares a wire (an entity) with another gate; 2 an island. Whether another gate is there, never how many.
  std::vector<uint8_t> links() const {
    const std::vector<GDef>& defs = default_defs();
    std::unordered_map<uint32_t, int> dof;
    for (size_t i = 0; i < defs.size(); i++) dof[defs[i].rel] = defs[i].space;
    std::vector<std::vector<uint32_t>> wires(facts_.size());
    std::vector<int8_t> space(facts_.size(), 0);
    std::unordered_map<uint64_t, uint32_t> first;  // (space, entity) or (0, entity) -> the first gate on it
    std::unordered_set<uint64_t> shared;           // ... and another gate is on it too
    auto touch = [&](uint64_t w, uint32_t f) {
      auto r = first.emplace(w, f);
      if (!r.second && r.first->second != f) shared.insert(w);
    };
    for (uint32_t i = 0; i < facts_.size(); i++) {
      rec::In in(facts_[i].body);
      St s;
      get_st(in, s);
      each_name(s, [&](uint32_t r) { if (r < names_.size() && names_[r].type >= T_ENTITY) wires[i].push_back(r); });
      std::sort(wires[i].begin(), wires[i].end());
      wires[i].erase(std::unique(wires[i].begin(), wires[i].end()), wires[i].end());
      for (uint32_t w : wires[i]) touch(w, i);
      if (is_row(s) && !(row_flags(s) & (1 | 4 | 16))) {
        auto d = dof.find(s.r[0].pred >> 1);
        if (d != dof.end()) {
          space[i] = (int8_t)d->second;
          touch((uint64_t)d->second << 32 | s.r[0].s, i);
          touch((uint64_t)d->second << 32 | s.r[0].o, i);
        }
      }
    }
    std::vector<uint8_t> lk(facts_.size(), 2);
    for (uint32_t i = 0; i < facts_.size(); i++) {
      for (uint32_t w : wires[i]) if (shared.count(w)) { lk[i] = 1; break; }
      if (space[i]) {
        rec::In in(facts_[i].body);
        St s;
        get_st(in, s);
        if (shared.count((uint64_t)space[i] << 32 | s.r[0].s) || shared.count((uint64_t)space[i] << 32 | s.r[0].o)) lk[i] = 0;
      }
    }
    return lk;
  }
  // Keeps the `keep` gates that go first in the program's order and lets the others go (cut: the program no longer holds
  // every gate read). Then lets go of the names, versions and documents no gate refers to.
  void prune(size_t keep) {
    if (facts_.size() > keep) {
      const std::vector<uint32_t> o = order();
      std::vector<Fact> kept;
      kept.reserve(keep);
      std::vector<uint32_t> take(o.begin(), o.begin() + keep);
      std::sort(take.begin(), take.end());  // as they were read
      for (uint32_t i : take) kept.push_back(std::move(facts_[i]));
      facts_.swap(kept);
      t_.cut = 1;
      idx_.clear();
      idx_.reserve(keep * 2);
      for (uint32_t i = 0; i < facts_.size(); i++) idx_.emplace(facts_[i].key, i);
    }
    sweep();
  }
  void sweep() {
    std::vector<char> nm(names_.size(), 0), vm(vers_.size(), 0), dm(docs_.size(), 0);
    auto ver = [&](uint32_t v) { if (v < vm.size() && !vm[v]) { vm[v] = 1; dm[vers_[v].doc] = 1; } };
    for (auto& f : facts_) {
      rec::In in(f.body);
      St s;
      get_st(in, s);
      each_name(s, [&](uint32_t r) { if (r < nm.size()) nm[r] = 1; });
      for (int i = 0; i < f.nw; i++) { ver(f.w[i].first); ver(f.w[i].last); }
    }
    if (cur_ver_ != UINT32_MAX) ver(cur_ver_);
    for (uint32_t d = 0; d < docs_.size(); d++) if (dm[d] && docs_[d].latest != UINT32_MAX) ver(docs_[d].latest);
    for (uint32_t i = 0; i < vers_.size(); i++)
      if (vm[i]) { const Ver& v = vers_[i]; for (uint32_t r : {v.applies, v.ctx, v.ws}) if (r) nm[r - 1] = 1; }
    for (uint32_t i = 0; i < names_.size(); i++) if (names_[i].used && !nm[i]) { name_idx_.erase(names_[i].key); names_[i] = Name(); name_free_.push_back(i); }
    for (uint32_t i = 0; i < vers_.size(); i++) if (vers_[i].used && !vm[i]) { vers_[i] = Ver(); ver_free_.push_back(i); }
    for (uint32_t i = 0; i < docs_.size(); i++) if (docs_[i].used && !dm[i]) { doc_idx_.erase(docs_[i].key); docs_[i] = Doc(); doc_free_.push_back(i); }
  }
  // The first k gates of `order` as the program's circuit, in an order fixed by their structure (not by the text's): the
  // prose reader's relations by relation, object and subject (their names' keys), so the gates on one container go together;
  // then the typed gates by identity. Less the plain relations (no flag: not negated, hedged, definite, weak or a kind's)
  // that the geometry of the others gives (a sphere's containment another path gives, or a point another placement of its
  // subject gives: Geo::build's G_SAME): the reader builds the same geometry from the gates kept (it does not depend on their
  // order, and every path a dropped gate stood for is still there), and running it gives back each gate left out. A plain
  // relation that a flagged one states between the same ends (a kind's, a hedged one, ...) is kept: the reader reads that one
  // as stating it, and gives back nothing for it. dropped: their keys.
  std::vector<uint32_t> circuit(const std::vector<uint32_t>& order, size_t k, std::vector<uint64_t>& dropped) const {
    std::vector<St> st0(k);
    std::vector<char> row0(k, 0);
    for (size_t j = 0; j < k; j++) {
      rec::In in_(facts_[order[j]].body);
      get_st(in_, st0[j]);
      row0[j] = facts_[order[j]].tier == 0 && is_row(st0[j]);
    }
    std::vector<uint32_t> perm(k);
    for (uint32_t j = 0; j < k; j++) perm[j] = j;
    std::sort(perm.begin(), perm.end(), [&](uint32_t a, uint32_t b) {
      if (row0[a] != row0[b]) return row0[a] > row0[b];
      if (row0[a]) {
        const Rl &p = st0[a].r[0], &q = st0[b].r[0];
        if (p.pred != q.pred) return p.pred < q.pred;
        if (p.o != q.o) return names_[p.o].key < names_[q.o].key;
        if (p.s != q.s) return names_[p.s].key < names_[q.s].key;
      }
      return facts_[order[a]].key < facts_[order[b]].key;
    });
    std::vector<uint32_t> fs(k);
    std::vector<St> sts(k);
    std::vector<char> row(k, 0);
    for (size_t j = 0; j < k; j++) { fs[j] = order[perm[j]]; sts[j] = std::move(st0[perm[j]]); row[j] = row0[perm[j]]; }
    std::unordered_set<uint64_t> flagged;  // (relation, subject, object) of the flagged relations not negated
    auto ends = [](uint32_t rel, uint32_t x, uint32_t y) { return ((uint64_t)rel * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)x << 32 | y); };
    std::vector<Geo::In> gs;
    std::vector<uint32_t> at(fs.size(), UINT32_MAX);  // fs index -> gs index
    for (size_t j = 0; j < fs.size(); j++) {
      const uint32_t i = fs[j];
      if (!row[j]) continue;
      const St& s = sts[j];
      const uint8_t fl = row_flags(s);
      if (fl && !(fl & 1)) flagged.insert(ends(s.r[0].pred >> 1, s.r[0].s, s.r[0].o));
      Geo::In g;
      g.rel = s.r[0].pred >> 1; g.x = s.r[0].s; g.y = s.r[0].o; g.gate = (uint32_t)j; g.fl = fl;
      g.kx = names_[g.x].key; g.ky = names_[g.y].key; g.key = facts_[i].key;
      g.kind_x = names_[g.x].type == kind_type(); g.kind_y = names_[g.y].type == kind_type();
      at[j] = (uint32_t)gs.size();
      gs.push_back(g);
    }
    // containment by name, as the reader reads it (run_program: NameChains): a plain is_a gate from a kind to a kind its name
    // narrows ("lung cancer is_a cancer"), or to one that the name of a kind a plain is_a gate states it in narrows ("beagle
    // is_a dog" beside "beagle is_a hunting dog"), the reader gives back by name; left out (unless a gate denies it, or a
    // hedged one states it too) before the geometry is built, which is then the reader's, when it places nothing else: its
    // object lies in nothing (no is_a gate leaves it: else the stated chain through it, "beagle is_a dog", "dog is_a mammal",
    // would be lost, since the names are not read on through what is stated of the head). What its subject does gives the same
    // "some" without it: the reader reads that of the least concepts the subject lies in, and a kind a name reaches is not one.
    // A gate left out keeps its wires: one whose subject or object no other gate names stays.
    const uint32_t isa = vocab_code("is_a");
    std::vector<char> named(fs.size(), 0);
    {
      std::unordered_set<uint64_t> denied;
      std::unordered_set<uint32_t> above;  // the subjects of an is_a gate not negated
      for (const Geo::In& g : gs) {
        if ((g.fl & 1) && g.rel == isa) denied.insert((uint64_t)g.x << 32 | g.y);
        if (!(g.fl & 1) && g.rel == isa && g.x != g.y) above.insert(g.x);
      }
      std::vector<uint32_t> kinds;
      std::unordered_set<uint32_t> seen;
      auto see = [&](uint32_t r) { if (r < names_.size() && names_[r].type == kind_type() && seen.insert(r).second) kinds.push_back(r); };
      for (size_t j = 0; j < k; j++) each_name(sts[j], see);
      const NameChains ch(kinds, [&](uint32_t i) -> const std::string& { return names_[i].s; }, denied);
      std::unordered_map<uint32_t, std::vector<uint32_t>> in;  // a wire -> the kinds plain is_a gates state it in
      for (const Geo::In& g : gs) if (!g.fl && g.rel == isa && g.x != g.y) in[g.x].push_back(g.y);
      // a gate a flat reads more from stays: its object a concept a denial of a kind is a flat of (what lies in the subject by
      // the gates the program states, read off the flat's side in the space of kinds, would not be read in the space of names)
      std::unordered_set<uint32_t> flat_end;
      for (const Geo::In& g : gs)
        if (g.fl == 1 && g.rel == isa && g.kind_x && g.kind_y) { flat_end.insert(g.x); flat_end.insert(g.y); }
      // and a gate a denial of a relation reads through stays: its object an end of one (run_program's relation denials: a
      // certain "S not R O", R not is_a). The denial is read down its ends' spheres, each space by itself: "dogs do not eat
      // chocolate" is set against "beagles eat chocolate" where the beagle lies in the dog's sphere. Left to the names beside
      // "a beagle is a hunting dog", the beagle would lie in the hunting dog's sphere in the space of kinds and the hunting dog
      // in the dog's in the space of names, in neither space in the dog's: the conflict would not be read.
      std::unordered_set<uint32_t> rden_end;
      for (size_t j = 0; j < fs.size(); j++) {
        if (at[j] == UINT32_MAX) continue;
        const Rl& rl = sts[j].r[0];
        if ((gs[at[j]].fl & 3) == 1 && !(rl.pred & 1) && (rl.pred >> 1) != isa && rl.s != rl.o) { rden_end.insert(rl.s); rden_end.insert(rl.o); }
      }
      for (size_t j = 0; j < fs.size(); j++) {
        if (at[j] == UINT32_MAX) continue;
        const Geo::In& g = gs[at[j]];
        if (g.fl || g.rel != isa || g.x == g.y || flagged.count(ends(isa, g.x, g.y)) || denied.count((uint64_t)g.x << 32 | g.y) || above.count(g.y) ||
            flat_end.count(g.y) || rden_end.count(g.y))
          continue;
        bool by = ch.reaches(g.x, g.y);
        if (!by) {
          auto it = in.find(g.x);
          if (it != in.end()) for (uint32_t c : it->second) if (c != g.y && ch.reaches(c, g.y)) { by = true; break; }
        }
        named[j] = by;
      }
      std::unordered_set<uint32_t> used;
      for (size_t j = 0; j < fs.size(); j++) if (!named[j]) each_name(sts[j], [&](uint32_t r) { used.insert(r); });
      for (size_t j = 0; j < fs.size(); j++)
        if (named[j] && (!used.count(sts[j].r[0].s) || !used.count(sts[j].r[0].o))) named[j] = 0;
    }
    std::vector<Geo::In> gg;  // the geometry the reader builds: the gates not left to the names
    std::vector<uint32_t> gat(fs.size(), UINT32_MAX);
    for (size_t j = 0; j < fs.size(); j++) if (at[j] != UINT32_MAX && !named[j]) { gat[j] = (uint32_t)gg.size(); gg.push_back(gs[at[j]]); }
    Geo geo;
    geo.set_defs(default_defs());
    const std::vector<uint8_t> st = geo.build(gg);
    std::vector<char> keep(fs.size(), 1);
    for (size_t j = 0; j < fs.size(); j++) {
      if (named[j]) { keep[j] = 0; continue; }
      if (gat[j] == UINT32_MAX) continue;
      const Geo::In& g = gg[gat[j]];
      const int d = geo.def(g.rel);
      if (st[gat[j]] == Geo::G_SAME && !g.fl && d >= 0 && geo.defs[d].conc == g.rel && !flagged.count(ends(g.rel, g.x, g.y))) keep[j] = 0;
    }
    // a gate the geometry gives keeps its wires too (its names, and so the reader's containments by name, are the program's)
    {
      std::unordered_set<uint32_t> used;
      for (size_t j = 0; j < fs.size(); j++) if (keep[j]) each_name(sts[j], [&](uint32_t r) { used.insert(r); });
      for (size_t j = 0; j < fs.size(); j++)
        if (!keep[j] && !named[j] && (!used.count(sts[j].r[0].s) || !used.count(sts[j].r[0].o))) keep[j] = 1;
    }
    std::vector<uint32_t> kept;
    kept.reserve(fs.size());
    for (size_t j = 0; j < fs.size(); j++) {
      if (keep[j]) kept.push_back(fs[j]); else dropped.push_back(facts_[fs[j]].key);
    }
    return kept;
  }

  // A circuit (its gates in the order circuit() fixed) as a program: its wires numbered as it first uses them. cut: gates
  // were left out to fit the budget.
  std::string encode(const std::vector<uint32_t>& fs, bool cut, const std::string& seed) const {
    const size_t k = fs.size();
    std::vector<St> sts(k);
    for (size_t i = 0; i < k; i++) { rec::In in(facts_[fs[i]].body); get_st(in, sts[i]); }
    // Versions and documents: those the gates were read in, each document's latest, and the names they give.
    std::vector<uint32_t> vs;
    std::unordered_map<uint32_t, uint32_t> vix, dix, nix;
    std::vector<uint32_t> ds, ns;
    auto add_ver = [&](uint32_t v) { if (vix.emplace(v, 0).second) vs.push_back(v); };
    for (size_t i = 0; i < k; i++) {
      const Fact& f = facts_[fs[i]];
      for (int j = 0; j < f.nw; j++) { add_ver(f.w[j].first); add_ver(f.w[j].last); }
    }
    for (size_t i = 0, n = vs.size(); i < n; i++) { const uint32_t d = vers_[vs[i]].doc; if (dix.emplace(d, 0).second) ds.push_back(d); }
    for (uint32_t d : ds) if (docs_[d].latest != UINT32_MAX) add_ver(docs_[d].latest);
    std::sort(vs.begin(), vs.end(), [&](uint32_t a, uint32_t b) { return vers_[a].seq < vers_[b].seq; });
    for (uint32_t i = 0; i < vs.size(); i++) vix[vs[i]] = i;
    std::sort(ds.begin(), ds.end(), [&](uint32_t a, uint32_t b) { return vers_[docs_[a].latest].seq < vers_[docs_[b].latest].seq; });
    for (uint32_t i = 0; i < ds.size(); i++) dix[ds[i]] = i;
    // Wires (names): every name the gates and the versions' labels use, in containment order (wire_before): kinds first, each
    // name after the names it ends with, so a kind follows the kind whose name it narrows; each written as the bytes it adds
    // before the end it shares with the one before it.
    auto name = [&](uint32_t r) { if (nix.emplace(r, 0).second) ns.push_back(r); };
    for (size_t i = 0; i < k; i++) {
      if (is_row(sts[i])) { name(sts[i].r[0].s); name(sts[i].r[0].o); }
      else each_name(sts[i], name);
    }
    for (uint32_t v : vs) for (uint32_t r : {vers_[v].applies, vers_[v].ctx, vers_[v].ws}) if (r) name(r - 1);
    std::sort(ns.begin(), ns.end(), [&](uint32_t a, uint32_t b) { return wire_before(names_[a].s, names_[a].type, names_[b].s, names_[b].type); });
    for (uint32_t i = 0; i < ns.size(); i++) nix[ns[i]] = i;
    rec::Out names;
    std::string types;
    rec::Out body, wit, vers, docs;
    {
      const std::string* prev = nullptr;
      for (uint32_t n : ns) {
        const std::string& s = names_[n].s;
        const size_t e = prev ? shared_end(*prev, s) : 0;
        names.u(e); names.b.append(s, 0, s.size() - e); names.b += '\0';
        types += (char)names_[n].type;
        prev = &s;
      }
    }
    // The gates: the relation gates by relation, object wire and subject wire (then flags), then the typed gates as given.
    std::vector<uint32_t> gi(k);
    for (uint32_t i = 0; i < k; i++) gi[i] = i;
    std::stable_sort(gi.begin(), gi.end(), [&](uint32_t a, uint32_t b) {
      const bool ra = is_row(sts[a]), rb = is_row(sts[b]);
      if (ra != rb) return ra;
      if (!ra) return false;
      const Rl &p = sts[a].r[0], &q = sts[b].r[0];
      if (p.pred != q.pred) return p.pred < q.pred;
      if (nix[p.o] != nix[q.o]) return nix[p.o] < nix[q.o];
      if (nix[p.s] != nix[q.s]) return nix[p.s] < nix[q.s];
      return row_flags(sts[a]) < row_flags(sts[b]);
    });
    std::vector<Row> rws;
    uint64_t rows = 0;
    for (uint32_t i : gi) {
      const St& s = sts[i];
      if (is_row(s)) { rows++; rws.push_back({(uint32_t)(s.r[0].pred >> 1), nix[s.r[0].s], nix[s.r[0].o], row_flags(s)}); }
      else put_st(body, s, [&](rec::Out& o, uint32_t ref) { o.u(nix[ref]); });
      const Fact& f = facts_[fs[i]];
      wit.u(f.nw);
      for (int j = 0; j < f.nw; j++) { wit.u(vix[f.w[j].first]); wit.u(vix[f.w[j].last] - vix[f.w[j].first]); }
    }
    rec::Out circuit;
    put_rows(circuit, rws);
    uint64_t pseq = 0;
    int64_t ptime = 0;
    for (uint32_t v : vs) {
      const Ver& x = vers_[v];
      vers.u(dix[x.doc]); vers.u(x.seq - pseq); pseq = x.seq; vers.z(x.time - ptime); ptime = x.time;
      vers.u(x.applies ? nix[x.applies - 1] + 1 : 0); vers.u(x.ctx ? nix[x.ctx - 1] + 1 : 0); vers.u(x.ws ? nix[x.ws - 1] + 1 : 0); vers.u(x.kind);
    }
    for (uint32_t d : ds) { docs.b += docs_[d].key; docs.u(vix[docs_[d].latest]); }
    rec::Out b;
    b.u(t_.bytes); b.u(t_.docs); b.u(t_.parts); b.u(t_.stmts); b.u(t_.cut || cut ? 1 : 0);
    b.u((uint64_t)atoll(kAnalyzerVersion)); b.u(o_.part_size); b.u(t_.versions);
    b.u(rows); b.u(k - rows); b.u(ns.size()); b.u(vs.size()); b.u(ds.size());
    b.b += prev_;
    const std::string geo = put_defs();
    for (const std::string* c : std::initializer_list<const std::string*>{&names.b, &types, &body.b, &wit.b, &vers.b, &docs.b, &circuit.b, &geo}) b.bytes(*c);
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
  std::string prev_;
  int64_t time_ = 0;
  uint32_t cur_ver_ = UINT32_MAX;
  std::string cur_ref_;
  std::vector<Fact> facts_;
  std::unordered_map<uint64_t, uint32_t> idx_;
  std::vector<Name> names_;
  std::unordered_map<uint64_t, uint32_t> name_idx_;
  std::vector<uint32_t> name_free_;
  std::vector<Ver> vers_;
  std::vector<uint32_t> ver_free_;
  std::vector<Doc> docs_;
  std::unordered_map<std::string, uint32_t> doc_idx_;
  std::vector<uint32_t> doc_free_;
  size_t last_k_ = 0;
  std::vector<uint64_t> implied_;  // write(): the keys of the gates it left to the geometry
};

// ---------------------------------------------------------------- running a program: its gates map its wires conformally
// Runs the program: its relation gates, all at once (their order does not matter), map their wires (Geo::build). Then one
// synaptic walk reads what the geometry and the names hold, in parallel and in no order. Each wire is an actor; each gate the
// geometry placed (a sphere in a sphere, a point in a sphere), each containment by name among its kinds (NameChains: a kind
// in the kind its name narrows, unless a gate denies it) and each relation with no geometry is a synapse between two actors,
// read from both ends, its length the relative geodesic distance of the two scopes (scope_gap()). Round after round every actor
// at once pulls, through its synapses, what its containers lie in, and keeps per (relation, container) the best way: certain
// before hedged, then the shortest geodesic sum, then the fewest steps, then the gate of lower identity (never the first
// found). A way is of gates only (D_GEO), or of names only, or gates and then names (D_NAME): a name is read on only through
// names, never into the containers the program states of the kind it narrows (a misread "h is_a z" would carry every
// narrowed kind of h, and all that lies in them, into z). A point is not read on. Each way of gates is confirmed by the
// conformal inner product (Geo::within: a test that fails is counted in `failed`) of the subject's sphere (a point's: the
// point) and the object's sphere that holds it, and is a derived fact with its geodesic distance and the gates it went
// through (`via`), unless the program states it (a hedged one becomes certain when a certain way gives it). Then across:
// what some of a concept does or is (D_SOME). A relation gate with no geometry (not negated) joins its two ends, a point
// pair; each least concept the subject lies in (by a gate, tested by the inner product, or by name; no other it lies in lies
// in that one for certain: what the program holds decides it, not which gates are stored) gives "some K R y"; and two least
// concepts a kind lies in whose meet spheres around it cross (or either by name, when neither is held in the other) give
// "some K1 is_a K2" and "some K2 is_a K1": what lies in both. Hedged when a gate on the way is; never when the program holds
// "K R y" itself; only one sphere up.
// At most 2^22 derived facts. Then each negated gate is set against what the program states and derives: one it
// contradicts is a conflict ("K not R y" against "some K R y" too).
void run_program(Program& p) {
  const auto t0 = std::chrono::steady_clock::now();
  p.stages.clear();
  auto lap = [&p, last = t0](const char* what) mutable {
    const auto now = std::chrono::steady_clock::now();
    p.stages.push_back({what, std::chrono::duration<double, std::milli>(now - last).count()});
    last = now;
  };
  auto since = [](std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); };
  p.geo = Geo();
  p.geo.set_defs(p.defs);
  p.ngeo = Geo();
  p.ngeo.set_defs(p.defs);
  p.placed.assign(p.stored, 0);
  p.conflicts.clear();
  p.flats.clear();
  p.rdens.clear();
  p.tests = p.failed = 0;
  p.facts.resize(p.stored);
  // room for what the run derives, in one block: no fact is moved while the stages add theirs (past it, the block grows)
  if (p.facts.capacity() < (size_t)p.stored * 3) p.facts.reserve((size_t)p.stored * 3);
  // The run is a line of stages, each a kernel over the actors (actor::parallel_for) with at most a short step after it that
  // puts what the actors found in its fixed order: an actor reads what the stages before left and writes only its own slot,
  // so the facts, their order and their identities are the same whatever ran where. The two geometries are stages of their
  // own that run beside the line (actor::Background, long jobs): the gates' spheres while the names are read, the space of
  // names while the walk runs.
  const size_t N = p.names.size();
  std::vector<uint64_t> nk(N);
  actor::parallel_for(N, 4096, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) nk[i] = p.name_key_of((uint32_t)i); });
  auto keyof = [&](const St& s) { return st_key(s, [&](uint32_t r) { return nk[r]; }); };
  // the identity of the row "a R b" (flags fl): st_key(row_st(R, a, b, fl)), from the two names' keys (RowKeys)
  const RowKeys& rks = row_keys();
  auto rowkey = [&](Val pred, uint32_t a, uint32_t b, uint8_t fl) -> uint64_t {
    return rks.has(pred, fl) ? rks.key(pred, nk[a], nk[b], fl) : keyof(row_st(pred, a, b, fl));
  };
  // every stored fact read once: whether it is a row (1), a negated row (2) or neither (0), and a row's statement (its relation
  // and names alone, whatever its flags) by identity
  std::vector<uint8_t> rowk(p.stored, 0);
  std::vector<uint64_t> skey(p.stored, 0);
  actor::parallel_for(p.stored, 2048, [&](size_t b, size_t e) {
    for (size_t f = b; f < e; f++) {
      PFact& pf = p.facts[f];
      pf.dist = kNoDist;
      if (!is_row(pf.s)) continue;
      const Rl& r = pf.s.r[0];
      rowk[f] = r.neg ? 2 : 1;
      skey[f] = rowkey(r.pred, r.s, r.o, 0);
    }
  });
  // what the program says holds, by relation and names alone: its stored relations that are not negated, then what it derives
  // (when it states one twice, certain and hedged, the certain one, then the one of lower identity: never the first in order)
  KeyMap holds((size_t)p.stored * 3);
  for (uint32_t f = 0; f < p.stored; f++) {
    if (rowk[f] != 1) continue;
    auto [it, fresh] = holds.emplace(skey[f], f);
    if (fresh) continue;
    const PFact &a = p.facts[*it], &b = p.facts[f];
    if ((a.hedged() && !b.hedged()) || (a.hedged() == b.hedged() && b.key < a.key)) *it = f;
  }
  lap("holds");
  const uint32_t isa = vocab_code("is_a");
  const Val isa_pr = (Val)(isa << 1);
  const uint8_t isa_def = (uint8_t)std::max(0, p.geo.def(isa));
  std::vector<Geo::In> gs;
  for (uint32_t f = 0; f < p.stored; f++) {
    if (!rowk[f]) continue;
    const St& s = p.facts[f].s;
    const Rl& r = s.r[0];
    Geo::In g;
    g.rel = r.pred >> 1; g.x = r.s; g.y = r.o; g.gate = f; g.fl = row_flags(s);
    g.kx = nk[r.s]; g.ky = nk[r.o]; g.key = p.facts[f].key;
    g.kind_x = p.types[r.s] == kind_type(); g.kind_y = p.types[r.o] == kind_type();
    gs.push_back(g);
  }
  std::unordered_set<uint64_t> denied;  // (x, h) of the negated is_a gates
  for (const Geo::In& e : gs) if ((e.fl & 1) && e.rel == isa) denied.insert((uint64_t)e.x << 32 | e.y);
  // the gates' geometry, built beside the names' reading (which needs none of it): what each gate placed, in gst
  std::vector<uint8_t> gst;
  double geo_ms = 0, ngeo_ms = 0, geo_late = 0, ngeo_late = 0;  // late: from made to started (diagnostics)
  const auto geo_made = std::chrono::steady_clock::now();
  auto build_geo = [&](size_t, size_t) {
    const auto t = std::chrono::steady_clock::now();
    geo_late = since(geo_made);
    gst = p.geo.build(gs);
    geo_ms = since(t);
  };
  actor::Background<decltype(build_geo)> geo_job(1, 1, build_geo, true);
  const size_t cap = 1u << 22;
  // containment by name (NameChains), a fact of its own (D_NAME) each, unless the program holds it certain: the fact that
  // holds it
  std::vector<uint32_t> kinds;
  for (uint32_t i = 0; i < N; i++) if (p.types[i] == kind_type()) kinds.push_back(i);
  const NameChains names(kinds, [&](uint32_t i) -> const std::string& { return p.names[i]; }, denied);
  // each kind's containment by name, read by every kind at once: the kind its name narrows, the statement's identity, and
  // the fact when the program already holds it certain; then, in the kinds' order, a fact for each of the rest
  lap("names: chains");
  struct Named { uint32_t h = UINT32_MAX, f = UINT32_MAX; uint64_t k0 = 0; bool fresh = false; };
  std::vector<Named> nm(kinds.size());
  actor::parallel_for(kinds.size(), 1024, [&](size_t b, size_t e) {
    for (size_t i = b; i < e; i++) {
      const uint32_t x = kinds[i];
      const uint32_t h = names.head(x);
      if (h == NameChains::NONE || names.no(x, h)) continue;
      Named& n = nm[i];
      n.h = h;
      n.k0 = rowkey(isa_pr, x, n.h, 0);
      if (const uint32_t* held = holds.find(n.k0); held && !p.facts[*held].hedged()) n.f = *held;
    }
  });
  {
    const size_t base = p.facts.size();
    size_t made = 0;
    for (Named& n : nm) {
      if (n.h == UINT32_MAX || n.f != UINT32_MAX) continue;
      if (base + made - p.stored >= cap) { n.h = UINT32_MAX; continue; }
      n.f = (uint32_t)(base + made++);
      n.fresh = true;
    }
    p.facts.resize(base + made);
    actor::parallel_for(kinds.size(), 1024, [&](size_t b, size_t e) {
      for (size_t i = b; i < e; i++) {
        const Named& n = nm[i];
        if (!n.fresh) continue;
        PFact& d = p.facts[n.f];
        d.s = row_st(isa_pr, kinds[i], n.h, 0); d.key = n.k0; d.derived = true; d.how = D_NAME; d.rule = isa_def;
      }
    });
    for (const Named& n : nm) if (n.fresh) holds.set(n.k0, n.f);
  }
  lap("names: facts");
  // The space of names: each containment by name a sphere in its head's (built as the gates build theirs), a conformal space of
  // its own, so that what a kind's name gives is not read into what the program states of its head, nor the other way. Built
  // beside the walk, which reads the names as synapses and needs no sphere of theirs.
  std::vector<Geo::In> name_edges;
  for (size_t i = 0; i < kinds.size(); i++) {
    const Named& n = nm[i];
    if (n.f == UINT32_MAX) continue;
    Geo::In ne;
    ne.rel = isa; ne.x = kinds[i]; ne.y = n.h; ne.gate = n.f; ne.kx = nk[kinds[i]]; ne.ky = nk[n.h]; ne.key = p.facts[n.f].key; ne.kind_x = ne.kind_y = true;
    name_edges.push_back(ne);
  }
  const auto ngeo_made = std::chrono::steady_clock::now();
  auto build_names = [&](size_t, size_t) {
    const auto t = std::chrono::steady_clock::now();
    ngeo_late = since(ngeo_made);
    p.ngeo.build(name_edges);
    ngeo_ms = since(t);
  };
  actor::Background<decltype(build_names)> ngeo_job(1, 1, build_names, true);
  lap("names: edges");
  geo_job.join();
  for (size_t i = 0; i < gs.size(); i++) p.placed[gs[i].gate] = gst[i];
  lap("geometry: wait");
  const Geo& g = p.geo;
  // ---- the synaptic walk. Every wire is an actor; every reference is a synapse, read from both its ends: a gate the geometry
  // placed (a sphere in a sphere, or a point in one), a containment by name, a relation with no geometry. A synapse's length is
  // the relative geodesic distance of the two scopes it joins (scope_gap(): 0 for a point in the sphere it was placed in, and
  // for a name). All actors fire at once (actor::parallel_for), round after round: each pulls what its containers lie in and
  // writes only its own table, so neither the order of the gates nor the threads change what it reads. Where two ways reach
  // the same thing, the shorter (in geodesic distance) is kept, then the one through the gate of lower identity: never the
  // first found.
  enum : uint8_t { Y_REGION = 0, Y_MARK, Y_NAME, Y_REL, Y_NONE = 255 };
  struct Syn { uint32_t to, fact, len; uint8_t kind, sp, def, fl; bool back; };
  // each stored gate's synapse as its subject reads it (its object reads the same one back), every gate at once
  struct Half { uint32_t len; uint8_t kind, sp, def, fl; };
  std::vector<Half> half(p.stored);
  actor::parallel_for(p.stored, 1024, [&](size_t b, size_t e) {
    for (size_t f = b; f < e; f++) {
      Half& h = half[f];
      h = {0, Y_NONE, 0, 0, 0};
      if (rowk[f] != 1) continue;
      const St& s = p.facts[f].s;
      const Rl& rl = s.r[0];
      if (rl.s == rl.o) continue;
      const int d = g.def(rl.pred >> 1);
      const uint8_t fl = row_flags(s);
      if (d < 0) { h = {0, Y_REL, 0, 0, fl}; continue; }
      const uint8_t sp = g.defs[d].space;
      if (p.placed[f] == Geo::G_REGION) {
        uint32_t len = 0;
        const uint32_t o = g.own(sp, rl.s), a = o == Geo::NONE ? Geo::NONE : g.above(sp, o, rl.o);
        if (a != Geo::NONE) len = scope_gap(g.nodes[sp][a].r, g.nodes[sp][o].r);
        p.facts[f].dist = len;
        h = {len, Y_REGION, sp, (uint8_t)d, fl};
      } else if (p.placed[f] == Geo::G_MARK) {
        p.facts[f].dist = 0;
        h = {0, Y_MARK, sp, (uint8_t)d, fl};
      }
    }
  });
  lap("synapses");
  // each actor's synapses, side by side: the gates', then the names'
  std::vector<uint32_t> off(N + 1, 0);
  for (uint32_t f = 0; f < p.stored; f++)
    if (half[f].kind != Y_NONE) { const Rl& rl = p.facts[f].s.r[0]; off[rl.s + 1]++; off[rl.o + 1]++; }
  for (size_t i = 0; i < kinds.size(); i++)
    if (nm[i].f != UINT32_MAX) { off[kinds[i] + 1]++; off[nm[i].h + 1]++; }
  for (size_t i = 0; i < N; i++) off[i + 1] += off[i];
  std::vector<Syn> syn(off[N]);
  {
    std::vector<uint32_t> at(off.begin(), off.end() - 1);
    for (uint32_t f = 0; f < p.stored; f++) {
      const Half& h = half[f];
      if (h.kind == Y_NONE) continue;
      const Rl& rl = p.facts[f].s.r[0];
      syn[at[rl.s]++] = {rl.o, f, h.len, h.kind, h.sp, h.def, h.fl, false};
      syn[at[rl.o]++] = {rl.s, f, h.len, h.kind, h.sp, h.def, h.fl, true};
    }
    for (size_t i = 0; i < kinds.size(); i++) {
      const Named& n = nm[i];
      if (n.f == UINT32_MAX) continue;
      syn[at[kinds[i]]++] = {n.h, n.f, 0, Y_NAME, SP_KIND, isa_def, 0, false};
      syn[at[n.h]++] = {kinds[i], n.f, 0, Y_NAME, SP_KIND, isa_def, 0, true};
    }
  }
  std::vector<Half>().swap(half);
  actor::parallel_for(N, 512, [&](size_t b, size_t e) {
    for (size_t x = b; x < e; x++)
      std::sort(syn.begin() + off[x], syn.begin() + off[x + 1], [&](const Syn& u, const Syn& v) {
        if (u.back != v.back) return !u.back;
        if (u.kind != v.kind) return u.kind < v.kind;
        if (nk[u.to] != nk[v.to]) return nk[u.to] < nk[v.to];
        return p.facts[u.fact].key < p.facts[v.fact].key;
      });
  });
  lap("synapse table");
  // What an actor lies in: (relation, container, class) and the best way there. Classes: G, by gates only; N, by names only;
  // M, by gates and then names (a name is read on only through names: what is stated of a head is not read into what its name
  // narrows).
  enum : uint8_t { C_G = 0, C_N, C_M };
  struct Ent {
    uint32_t z, conc, pred, first, dist;
    uint8_t d, cls, pcls, hops;
    bool hedged, region;
    bool operator==(const Ent& o) const {
      return z == o.z && conc == o.conc && pred == o.pred && first == o.first && dist == o.dist && d == o.d && cls == o.cls && pcls == o.pcls && hops == o.hops &&
             hedged == o.hedged && region == o.region;
    }
  };
  auto better = [&](const Ent& a, const Ent& b) {
    if (a.hedged != b.hedged) return !a.hedged;
    if (a.dist != b.dist) return a.dist < b.dist;
    if (a.hops != b.hops) return a.hops < b.hops;
    const uint64_t ka = p.facts[a.first].key, kb = p.facts[b.first].key;
    if (ka != kb) return ka < kb;
    return nk[a.pred] < nk[b.pred];
  };
  auto key_less = [&](const Ent& a, const Ent& b) {
    if (a.conc != b.conc) return a.conc < b.conc;
    if (a.z != b.z) return nk[a.z] != nk[b.z] ? nk[a.z] < nk[b.z] : a.z < b.z;
    return a.cls < b.cls;
  };
  std::vector<std::vector<Ent>> cur(N), nxt(N);
  auto pull = [&](uint32_t x, std::vector<Ent>& out) {
    out.clear();
    for (uint32_t i = off[x]; i < off[x + 1]; i++) {
      const Syn& s = syn[i];
      if (s.back || s.kind == Y_REL) continue;
      const bool name = s.kind == Y_NAME;
      const uint8_t d = s.def;
      const uint32_t conc = g.defs[d].conc;
      const bool hedged = (s.fl & 2) != 0, region = s.kind != Y_MARK;
      if (name || g.defs[d].direct) out.push_back({s.to, conc, s.to, s.fact, s.len, d, name ? C_N : C_G, C_G, 1, hedged, region});
      for (const Ent& e : cur[s.to]) {
        if (!e.region || e.z == x || g.defs[e.d].space != s.sp) continue;
        if (name && e.cls != C_N) continue;
        const uint8_t cls = name ? C_N : e.cls == C_G ? C_G : C_M;
        if (cls == C_N && names.no(x, e.z)) continue;  // a name read on is denied at x: it stops there
        const uint32_t dist = e.dist > kNoDist - 1 - s.len ? kNoDist - 1 : s.len + e.dist;
        out.push_back({e.z, conc, s.to, s.fact, dist, d, cls, e.cls, (uint8_t)std::min(255, e.hops + 1), hedged || e.hedged, region});
      }
    }
    std::sort(out.begin(), out.end(), [&](const Ent& a, const Ent& b) { return key_less(a, b) || (!key_less(b, a) && better(a, b)); });
    size_t k = 0;
    for (size_t i = 0; i < out.size(); i++)
      if (k == 0 || key_less(out[k - 1], out[i])) out[k++] = out[i];
    out.resize(k);
  };
  // An actor fires only when something it reads moved: in the first round every actor, after it those with a synapse to a
  // table the round before changed. One that does not fire keeps its table: what it would read is what it read. So every
  // round leaves the tables it would with every actor firing, and the walk ends in the same round.
  std::vector<uint8_t> moved(N, 0), was(N, 0);  // whether each table changed in this round, and in the one before
  for (int round = 0; round < 64; round++) {
    actor::parallel_for(N, 256, [&](size_t b, size_t e) {
      for (size_t x = b; x < e; x++) {
        bool fire = round == 0;
        for (uint32_t i = off[x]; i < off[x + 1] && !fire; i++) fire = !syn[i].back && syn[i].kind != Y_REL && was[syn[i].to];
        if (fire) { pull((uint32_t)x, nxt[x]); moved[x] = nxt[x] != cur[x]; continue; }
        if (was[x]) nxt[x] = cur[x];  // nxt holds the table of two rounds back: the same, unless it changed in the last
        moved[x] = 0;
      }
    });
    std::swap(cur, nxt);
    std::swap(moved, was);
    bool any = false;
    for (uint8_t m : was) any = any || m;
    if (!any) break;
  }
  lap("rounds");
  for (auto& v : nxt) std::vector<Ent>().swap(v);
  // the way an actor reached a container: its gates (and containments by name), from the actor out
  auto route = [&](const Ent& e0, std::vector<uint32_t>& via) {
    via.clear();
    const Ent* e = &e0;
    for (int step = 0; e && step < 256; step++) {
      via.push_back(e->first);
      if (e->pred == e->z) break;
      const uint32_t y = e->pred;
      const Ent* nx = nullptr;
      for (const Ent& q : cur[y]) if (q.z == e->z && q.region && q.cls == e->pcls && g.defs[q.d].space == g.defs[e->d].space) { nx = &q; break; }
      e = nx;
    }
  };
  // Each containment read, confirmed by the conformal inner product (by the gates only: a name has no sphere to test), as a
  // fact: by name when the way has a containment by name in it; its relative geodesic distance with it.
  // Read by every actor at once (what the program holds of the actor's own statements, which no other actor writes); then
  // each read becomes a fact, in the actors' order.
  struct Read { PFact n; uint64_t k0; uint32_t over, at; uint64_t tests, failed; };  // over: the hedged fact it replaces; at: its own
  std::vector<std::vector<Read>> reads(N);
  std::vector<std::pair<uint64_t, uint64_t>> rtf(N, {0, 0});  // each actor's inner products, and those that failed
  actor::parallel_for(N, 256, [&](size_t b0, size_t e0) {
    Geo::Vec c, ca;
    int64_t r = 0, ra = 0;
    std::vector<uint32_t> via;
    for (size_t xi = b0; xi < e0; xi++) {
      const uint32_t x = (uint32_t)xi;
      const std::vector<Ent>& t = cur[x];
      uint64_t tests = 0, failed = 0;
      for (size_t i0 = 0, i1 = 0; i0 < t.size(); i0 = i1) {
        // one fact per (relation, container), its ways side by side (by class): a certain way before a hedged one, then the way
        // by gates, then the better of the others
        size_t w = i0;
        for (i1 = i0 + 1; i1 < t.size() && t[i1].conc == t[i0].conc && t[i1].z == t[i0].z; i1++) {
          const Ent &a = t[i1], &b = t[w];
          if (a.hedged != b.hedged ? !a.hedged : (a.cls == C_G) != (b.cls == C_G) ? a.cls == C_G : better(a, b)) w = i1;
        }
        const Ent& e = t[w];
        if (e.z == x) continue;
        const Val pred = (Val)(e.conc << 1);
        const uint64_t k0 = rowkey(pred, x, e.z, 0);
        const uint32_t* held = holds.find(k0);
        if (held && (!p.facts[*held].hedged() || e.hedged)) continue;
        uint32_t dist = kNoDist;
        if (e.cls == C_G) {
          const uint8_t sp = g.defs[e.d].space;
          uint32_t node = Geo::NONE;
          bool point = false;
          if (e.region) node = g.own(sp, x);
          else if (auto mi = g.marks_of[sp].find(x); mi != g.marks_of[sp].end())
            for (uint32_t mk : mi->second) if (g.marks[sp][mk].gate == e.first) { node = mk; point = true; break; }
          uint32_t a = Geo::NONE;
          if (node != Geo::NONE) {
            if (point) { const Geo::Mark& m = g.marks[sp][node]; a = g.nodes[sp][m.node].ent == e.z ? m.node : g.above(sp, m.node, e.z); g.point(sp, m, c); r = 0; }
            else { a = g.above(sp, node, e.z); g.sphere(sp, node, c, r); }
          }
          tests++;
          if (a == Geo::NONE) { failed++; continue; }
          g.sphere(sp, a, ca, ra);
          if (!Geo::within(c, r, ca, ra)) { failed++; continue; }
          dist = scope_gap(ra, point ? g.nodes[sp][g.marks[sp][node].node].r : r);
        }
        route(e, via);
        Read rd;
        PFact& n = rd.n;
        n.s = row_st(pred, x, e.z, e.hedged ? 2 : 0); n.key = rowkey(pred, x, e.z, e.hedged ? 2 : 0); n.derived = true; n.how = e.cls == C_G ? D_GEO : D_NAME; n.rule = e.d;
        n.via = via; n.from[0] = via.front(); n.from[1] = via.back(); n.dist = dist;
        rd.k0 = k0;
        rd.over = held && p.facts[*held].derived ? *held : UINT32_MAX;  // a hedged one, now certain
        rd.at = UINT32_MAX;
        rd.tests = tests; rd.failed = failed;
        reads[x].push_back(std::move(rd));
      }
      rtf[x] = {tests, failed};
    }
  });
  lap("read-off: read");
  {
    const size_t base = p.facts.size();
    size_t made = 0;
    for (uint32_t x = 0; x < N; x++) {
      std::vector<Read>& rs = reads[x];
      uint64_t tests = rtf[x].first, failed = rtf[x].second;
      for (size_t j = 0; j < rs.size(); j++) {
        Read& rd = rs[j];
        if (base + made - p.stored >= cap) { tests = rd.tests; failed = rd.failed; rs.resize(j); break; }  // full: the actor reads no further
        if (rd.over != UINT32_MAX) { p.facts[rd.over] = std::move(rd.n); continue; }
        rd.at = (uint32_t)(base + made++);
        holds.set(rd.k0, rd.at);
      }
      p.tests += tests;
      p.failed += failed;
    }
    p.facts.resize(base + made);
    actor::parallel_for(N, 256, [&](size_t b0, size_t e0) {
      for (size_t x = b0; x < e0; x++) {
        for (Read& rd : reads[x]) if (rd.at != UINT32_MAX) p.facts[rd.at] = std::move(rd.n);
        std::vector<Read>().swap(reads[x]);
      }
    });
  }
  lap("read-off: facts");
  // ---- Reversion. A relation gate is a point pair, x∧y; its reverse is y∧x. The schema's relations that read both ways
  // (src/prose.cpp kRels: same_as, borders, spouse_of, connects) read the reverse as themselves; the pairs that read each
  // other from the other end (child_of and parent_of, part_of and has_part) as each other: "y R' x" (D_REV), unless the
  // program holds it (stated, or read off the geometry). A denial reversed is a denial ("x not spouse_of y": "y not spouse_of
  // x"), unless stated. The reader states each of these one way only, so the reverse says nothing its gate does not: it is
  // what the program answers asked from the other end, and what sets a denial stated one way against a gate stated the other
  // (a conflict, never a fact). Stored gates only, each statement once (the gate the program holds of it); the gates first,
  // then the denials, so that neither order of the gates nor of the denials changes what is read.
  std::unordered_set<uint64_t> said_not;  // "x R y" of each denial stated or reversed (R not is_a)
  // the fact a conflict names for a fact held: a reversed gate's gate (what was stated), else itself
  auto gate_of = [&](uint32_t h) { return p.facts[h].derived && p.facts[h].how == D_REV ? p.facts[h].via[0] : h; };
  {
    std::vector<uint32_t> rev(kVocabN, 0);  // relation -> the relation its reverse reads as (0: none)
    for (const char* r : {"same_as", "borders", "spouse_of", "connects"})
      if (const uint32_t c = vocab_code(r)) rev[c] = c;
    for (auto [a, b] : {std::pair<const char*, const char*>{"child_of", "parent_of"}, {"part_of", "has_part"}})
      if (const uint32_t ca = vocab_code(a), cb = vocab_code(b); ca && cb) { rev[ca] = cb; rev[cb] = ca; }
    KeyMap best_not;  // each denial's statement -> the denial of it reversed (certain first, then lower identity)
    for (uint32_t f = 0; f < p.stored; f++) {
      if (rowk[f] != 2 || (p.facts[f].s.r[0].pred >> 1) == isa) continue;
      said_not.insert(skey[f]);
      auto [it, fresh] = best_not.emplace(skey[f], f);
      const PFact &a = p.facts[*it], &b = p.facts[f];
      if (!fresh && ((a.hedged() && !b.hedged()) || (a.hedged() == b.hedged() && b.key < a.key))) *it = f;
    }
    auto reverse = [&](uint32_t f, uint8_t fl) {
      const Rl rl = p.facts[f].s.r[0];
      const Val rp = (Val)(rev[rl.pred >> 1] << 1);
      PFact n;
      n.s = row_st(rp, rl.o, rl.s, fl); n.key = rowkey(rp, rl.o, rl.s, fl); n.derived = true; n.how = D_REV; n.rule = 0;
      n.via = {f}; n.from[0] = n.from[1] = f;
      p.facts.push_back(std::move(n));
    };
    for (int neg = 0; neg < 2; neg++)
      for (uint32_t f = 0; f < p.stored; f++) {
        if (rowk[f] != neg + 1) continue;
        const Rl rl = p.facts[f].s.r[0];
        if ((rl.pred & 1) || (rl.pred >> 1) >= kVocabN || !rev[rl.pred >> 1] || rl.s == rl.o) continue;
        const uint64_t k = rowkey((Val)(rev[rl.pred >> 1] << 1), rl.o, rl.s, 0);
        if (p.facts.size() - p.stored >= cap) break;
        if (!neg) {
          const uint32_t* hi = holds.find(skey[f]);
          if (!hi || *hi != f || holds.count(k)) continue;  // not the gate held of its statement, or held reversed
          holds.set(k, (uint32_t)p.facts.size());
          reverse(f, row_flags(p.facts[f].s) & 2);
          continue;
        }
        // a gate stated the other way (the conflict names the gate, not its reverse)
        if (const uint32_t* hi = holds.find(k)) { p.conflicts.push_back({f, gate_of(*hi)}); continue; }
        if (const uint32_t* hi = holds.find(skey[f]); hi && gate_of(*hi) != *hi) {
          p.conflicts.push_back({f, gate_of(*hi)});
          continue;
        }
        if (*best_not.find(skey[f]) != f || !said_not.insert(k).second) continue;  // not the denial reversed of its statement, or stated so
        reverse(f, row_flags(p.facts[f].s));
      }
  }
  lap("reversion");
  // Across: what some of a concept does or is, read one sphere up. A relation gate with no geometry (not negated) joins its
  // two ends, a point pair; each least concept the subject lies in (no other it lies in lies in that one for certain; by a gate,
  // tested by the inner product, or by name) gives "some K R y". Two least concepts a kind lies in whose meet spheres around
  // it cross (the inner product: −1 < κ < 1), or either by name, give "some K1 is_a K2" and "some K2 is_a K1": their rim holds
  // what they share. Hedged when a gate on the way is; never when the program holds "K R y" itself. What is said of a concept
  // further up follows ("some mental illness causes S" and "mental illness is_a illness"). Read by each actor at once, kept per
  // statement by the gates of lower identity.
  struct Some { uint64_t key; uint32_t pred, K, y, a, b; bool hedged; };
  std::vector<std::vector<Some>> found(N), found_o(N);
  std::atomic<uint64_t> tests{0}, failed{0};
  ngeo_job.join();  // the space of names, read from here on
  std::vector<Geo::In>().swap(name_edges);
  lap("space of names: wait");
  // The least spheres that hold a thing's places, read off the geometry alone, in the space of kinds and in the space of names:
  // its own sphere's lens (a meet sphere around it of each concept it lies in) or, with no lens, the sphere it was placed in;
  // for each point of it, the sphere the point lies in. Each tested by the inner product (the place lies within the sphere);
  // least when no other of them lies within it (the inner product again: the two spheres in one space, or the other concept's
  // own sphere within a sphere of this one, its own or a meet sphere, in either space), whichever gates placed them. One per concept: a certain place before a hedged one, then the one whose
  // gate is of lower identity.
  struct Holder { uint32_t K, sphere, gate; bool hedged; };
  auto holders = [&](uint32_t x, std::vector<Holder>& hs, uint64_t& t, uint64_t& fl) {
    hs.clear();
    const int sp = SP_KIND;
    const Geo* const spaces[2] = {&g, &p.ngeo};  // the space of kinds the gates built, the space of names
    struct Cand { Holder h; int space; Geo::Vec c; int64_t r; Geo::Vec hc; int64_t hr; };
    std::vector<Cand> cs, in;
    for (int k = 0; k < 2; k++) {
      const Geo* G = spaces[k];
      if (const uint32_t o = G->own(sp, x); o != Geo::NONE) {
        Geo::Vec c0;
        int64_t r0 = 0;
        G->sphere(sp, o, c0, r0);
        uint32_t q = G->nodes[sp][o].parent;
        if (q != Geo::NONE && G->nodes[sp][q].meet)
          for (; q != Geo::NONE && G->nodes[sp][q].meet && G->nodes[sp][q].around == x; q = G->nodes[sp][q].parent)
            cs.push_back({{G->nodes[sp][q].ent, q, G->nodes[sp][q].gate, false}, k, c0, r0, {}, 0});
        else if (q != Geo::NONE) cs.push_back({{G->nodes[sp][q].ent, q, G->nodes[sp][o].gate, false}, k, c0, r0, {}, 0});
      }
      if (auto mi = G->marks_of[sp].find(x); mi != G->marks_of[sp].end())
        for (uint32_t mk : mi->second) {
          const Geo::Mark& m = G->marks[sp][mk];
          Cand c{{G->nodes[sp][m.node].ent, m.node, m.gate, m.hedged}, k, {}, 0, {}, 0};
          G->point(sp, m, c.c);
          cs.push_back(std::move(c));
        }
    }
    for (Cand& c : cs) {
      if (c.h.gate == Geo::NONE || c.h.K == x) continue;
      spaces[c.space]->sphere(sp, c.h.sphere, c.hc, c.hr);
      t++;
      if (!Geo::within(c.c, c.r, c.hc, c.hr)) { fl++; continue; }
      in.push_back(std::move(c));
    }
    // whether concept a lies in b: a's own sphere within a sphere of b (b's own, or a meet sphere of b, where b holds a
    // through a lens: "a state is a region", the state's own sphere in the political community's and region's meet sphere
    // around it), in either space
    Geo::Vec ca2, cb2;
    int64_t ra2 = 0, rb2 = 0;
    auto lies_in = [&](uint32_t a, uint32_t b) {
      for (const Geo* G : spaces) {
        const uint32_t oa = G->own(sp, a);
        if (oa == Geo::NONE) continue;
        G->sphere(sp, oa, ca2, ra2);
        auto in_b = [&](uint32_t s) {
          G->sphere(sp, s, cb2, rb2);
          t++;
          return Geo::within(ca2, ra2, cb2, rb2);
        };
        if (const uint32_t ob = G->own(sp, b); ob != Geo::NONE && in_b(ob)) return true;
        if (const auto* ms = G->meets(sp, b))
          for (uint32_t m : *ms)
            if (in_b(m)) return true;
      }
      return false;
    };
    for (size_t i = 0; i < in.size(); i++) {
      bool least = true;
      for (size_t j = 0; j < in.size() && least; j++) {
        if (in[j].h.K == in[i].h.K) continue;
        if (in[j].space == in[i].space) {
          t++;
          least = !Geo::within(in[j].hc, in[j].hr, in[i].hc, in[i].hr);
        }
        if (least) least = !lies_in(in[j].h.K, in[i].h.K);
      }
      if (!least) continue;
      bool dup = false;
      for (Holder& h : hs)
        if (h.K == in[i].h.K) {
          dup = true;
          const Holder& n = in[i].h;
          if (h.hedged != n.hedged ? !n.hedged : p.facts[n.gate].key < p.facts[h.gate].key) h = n;
        }
      if (!dup) hs.push_back(in[i].h);
    }
  };
  actor::parallel_for(N, 256, [&](size_t b0, size_t e0) {
    Geo::Vec cx, ck, ck2;
    int64_t rx = 0, rk = 0, rk2 = 0;
    uint64_t t = 0, fl = 0;
    std::vector<Holder> hs;
    for (size_t xi = b0; xi < e0; xi++) {
      const uint32_t x = (uint32_t)xi;
      std::vector<Some>& out = found[x];
      // The gate's other end, read off the geometry alone: x the object of a relation gate (the point pair z, x), each least
      // sphere that holds x's place holds that end of the pair, so "z R x" is said of some of that concept: "z R some K".
      {
        bool end = false;
        for (uint32_t i = off[x]; i < off[x + 1] && !end; i++) end = syn[i].back && syn[i].kind == Y_REL;
        if (end) {
          holders(x, hs, t, fl);
          for (uint32_t i = off[x]; i < off[x + 1]; i++) {
            const Syn& s = syn[i];
            if (!s.back || s.kind != Y_REL) continue;
            const Val pr = p.facts[s.fact].s.r[0].pred;
            for (const Holder& h : hs)
              if (h.K != s.to) found_o[x].push_back({rowkey(pr, s.to, h.K, 0), (uint32_t)pr, s.to, h.K, s.fact, h.gate, (s.fl & 2) || h.hedged});
          }
        }
      }
      // the least concepts x lies in: of the kinds its table holds it in (by gates, by names, or both; one way each: a certain
      // way before a hedged one, then the way by gates), those no other of them lies in for certain, x lying in that other
      // no less certainly (so what is not read of one follows from what is read of the other). What the program holds decides
      // it, not which gates are stored: a gate the names or the geometry give, stored or left out, changes nothing.
      // Each read by a gate is tested by the inner product; the sphere that holds x with it (NONE: by name, or a point).
      struct In { uint32_t K, fact, a; bool hedged, name; };
      std::vector<In> ins;
      const uint32_t o = g.own(SP_KIND, x);
      if (o != Geo::NONE) g.sphere(SP_KIND, o, cx, rx);
      const std::vector<Ent>& tx = cur[x];
      std::vector<const Ent*> all;
      for (size_t i0 = 0, i1 = 0; i0 < tx.size(); i0 = i1) {
        size_t w = i0;
        for (i1 = i0 + 1; i1 < tx.size() && tx[i1].conc == tx[i0].conc && tx[i1].z == tx[i0].z; i1++) {
          const Ent &a = tx[i1], &b = tx[w];
          if (a.hedged != b.hedged ? !a.hedged : (a.cls == C_G) != (b.cls == C_G) ? a.cls == C_G : better(a, b)) w = i1;
        }
        const Ent& e = tx[w];
        if (e.conc == isa && e.z != x && g.defs[e.d].space == SP_KIND) all.push_back(&e);
      }
      auto certain = [&](uint32_t a, uint32_t b) {  // the program holds "a is_a b", not hedged
        const uint32_t* h = holds.find(rowkey(isa_pr, a, b, 0));
        return h && !p.facts[*h].hedged();
      };
      for (const Ent* e : all) {
        bool least = true;
        for (const Ent* f : all)
          if (f != e && (!f->hedged || e->hedged) && certain(f->z, e->z) && !certain(e->z, f->z)) { least = false; break; }
        if (!least) continue;
        In in{e->z, e->first, Geo::NONE, e->hedged, e->cls != C_G};
        if (e->cls == C_G && e->region) {
          in.a = o == Geo::NONE ? Geo::NONE : g.above(SP_KIND, o, e->z);
          t++;
          if (in.a == Geo::NONE) { fl++; continue; }
          g.sphere(SP_KIND, in.a, ck, rk);
          if (!Geo::within(cx, rx, ck, rk)) { fl++; continue; }
        } else if (e->cls == C_G) {
          bool okm = false;
          if (auto mi = g.marks_of[SP_KIND].find(x); mi != g.marks_of[SP_KIND].end())
            for (uint32_t mk : mi->second) {
              const Geo::Mark& m = g.marks[SP_KIND][mk];
              if (m.gate != e->first) continue;
              const uint32_t na = g.nodes[SP_KIND][m.node].ent == e->z ? m.node : g.above(SP_KIND, m.node, e->z);
              t++;
              if (na == Geo::NONE) { fl++; break; }
              Geo::Vec pc;
              g.point(SP_KIND, m, pc);
              g.sphere(SP_KIND, na, ck, rk);
              if (Geo::within(pc, 0, ck, rk)) { okm = true; in.hedged = in.hedged || m.hedged; } else fl++;
              break;
            }
          if (!okm) continue;
        }
        ins.push_back(in);
      }
      if (ins.empty()) continue;
      for (uint32_t i = off[x]; i < off[x + 1]; i++) {
        const Syn& s = syn[i];
        if (s.back || s.kind != Y_REL) continue;
        const Val pr = p.facts[s.fact].s.r[0].pred;
        for (const In& in : ins) {
          if (in.K == s.to) continue;
          out.push_back({rowkey(pr, in.K, s.to, 0), (uint32_t)pr, in.K, s.to, s.fact, in.fact, (s.fl & 2) || in.hedged});
        }
      }
      // what lies in two concepts: two of the least x lies in
      for (size_t i = 0; i < ins.size(); i++)
        for (size_t j = i + 1; j < ins.size(); j++) {
          const In &u = ins[i], &v = ins[j];
          if (u.K == v.K || (!u.name && u.a == Geo::NONE) || (!v.name && v.a == Geo::NONE)) continue;  // a point: no sphere of x
          // neither holds the other: the program holds neither containment (stated, read off the geometry or by name), and two
          // spheres' meet spheres around x cross
          const uint64_t kuv = rowkey(isa_pr, u.K, v.K, 0), kvu = rowkey(isa_pr, v.K, u.K, 0);
          if (holds.count(kuv) || holds.count(kvu)) continue;
          if (u.a != Geo::NONE && v.a != Geo::NONE) {
            g.sphere(SP_KIND, u.a, ck, rk);
            g.sphere(SP_KIND, v.a, ck2, rk2);
            t++;
            if (Geo::meet(ck, rk, ck2, rk2) != Geo::M_CROSS) continue;
          }
          out.push_back({kuv, (uint32_t)isa_pr, u.K, v.K, u.fact, v.fact, u.hedged || v.hedged});
          out.push_back({kvu, (uint32_t)isa_pr, v.K, u.K, v.fact, u.fact, u.hedged || v.hedged});
        }
    }
    tests.fetch_add(t, std::memory_order_relaxed);
    failed.fetch_add(fl, std::memory_order_relaxed);
  });
  lap("some: read");
  p.tests += tests.load();
  p.failed += failed.load();
  // Each statement read (one the program does not hold of the concept itself: that says more) becomes one fact, "some K R y"
  // (D_SOME) or "x R some K" (D_SOMEO): in the order the statements are first read (by actor, then as the actor read them),
  // through the gates of lower identity among all that give it (a certain reading first). Every actor offers its readings at
  // once to a claim table: a statement's slot keeps the first of its readings in that order and the best, by
  // compare-exchange, whichever thread came first; then each statement's fact is made at its place, all at once.
  struct SomeSet {
    std::unique_ptr<Some[]> cand;    // every reading, in the actors' order
    std::unique_ptr<Claims> claims;  // statement -> its fact
    uint32_t fact(uint64_t k) const {
      const uint32_t s = claims->find(k, [&](uint32_t c) { return cand[c].key; });
      return s == UINT32_MAX ? UINT32_MAX : claims->slots[s].fact;
    }
  };
  auto merge = [&](std::vector<std::vector<Some>>& from, SomeSet& set, uint64_t mark, uint8_t how) {
    std::vector<size_t> start(N + 1, 0);
    for (size_t x = 0; x < N; x++) start[x + 1] = start[x] + from[x].size();
    const size_t M = start[N];
    set.cand.reset(new Some[M]);  // written by the actors (not zeroed first)
    Some* const cand = set.cand.get();
    set.claims.reset(new Claims(M));
    Claims& C = *set.claims;
    const std::unique_ptr<uint32_t[]> slot(new uint32_t[M]);  // each reading's statement's slot (none: the program holds the statement)
    auto key_of = [&](uint32_t c) { return cand[c].key; };
    auto before = [&](uint32_t u, uint32_t v) {  // a certain reading first, then the gates of lower identity, then the first read
      const Some &a = cand[u], &b = cand[v];
      if (a.hedged != b.hedged) return !a.hedged;
      if (p.facts[a.a].key != p.facts[b.a].key) return p.facts[a.a].key < p.facts[b.a].key;
      if (p.facts[a.b].key != p.facts[b.b].key) return p.facts[a.b].key < p.facts[b.b].key;
      return u < v;
    };
    auto earlier = [](uint32_t u, uint32_t v) { return u < v; };
    std::vector<size_t> firsts(N + 1, 0);  // the statements first read by the actors before each
    actor::parallel_for(N, 256, [&](size_t b0, size_t e0) {
      for (size_t x = b0; x < e0; x++) {
        std::copy(from[x].begin(), from[x].end(), cand + start[x]);
        std::vector<Some>().swap(from[x]);
      }
      for (size_t c = start[b0]; c < start[e0]; c++) {
        if (holds.count(cand[c].key)) { slot[c] = UINT32_MAX; continue; }
        const uint32_t s = C.claim((uint32_t)c, cand[c].key, key_of);
        slot[c] = s;
        Claims::keep(C.slots[s].first, (uint32_t)c, earlier);
        Claims::keep(C.slots[s].best, (uint32_t)c, before);
      }
    });
    actor::parallel_for(N, 256, [&](size_t b0, size_t e0) {
      for (size_t x = b0; x < e0; x++) {
        size_t n = 0;
        for (size_t c = start[x]; c < start[x + 1]; c++) n += slot[c] != UINT32_MAX && C.slots[slot[c]].first.load(std::memory_order_relaxed) == c + 1;
        firsts[x + 1] = n;
      }
    });
    for (size_t x = 0; x < N; x++) firsts[x + 1] += firsts[x];
    lap(how == D_SOME ? "some: claims" : "some to: claims");
    const size_t base = p.facts.size(), room = cap > base - p.stored ? cap - (base - p.stored) : 0, made = std::min(firsts[N], room);
    p.facts.resize(base + made);
    actor::parallel_for(N, 256, [&](size_t b0, size_t e0) {
      for (size_t x = b0; x < e0; x++) {
        size_t r = firsts[x];
        for (size_t c = start[x]; c < start[x + 1]; c++) {
          if (slot[c] == UINT32_MAX) continue;
          Claims::Slot& s = C.slots[slot[c]];
          if (s.first.load(std::memory_order_relaxed) != c + 1) continue;
          if (r >= made) break;  // full: no statement first read from here on
          const Some& sm = cand[s.best.load(std::memory_order_relaxed) - 1];
          const uint8_t fl = sm.hedged ? 2 : 0;
          s.fact = (uint32_t)(base + r);
          PFact& n = p.facts[base + r++];
          n.s = row_st((Val)sm.pred, sm.K, sm.y, fl); n.key = rowkey((Val)sm.pred, sm.K, sm.y, fl) ^ mark; n.derived = true; n.how = how; n.rule = 0;
          n.via = {sm.a, sm.b}; n.from[0] = sm.a; n.from[1] = sm.b;
        }
      }
    });
    std::vector<std::vector<Some>>().swap(from);
    lap(how == D_SOME ? "some: facts" : "some to: facts");
  };
  SomeSet some, some_o;
  merge(found, some, kSomeKey, D_SOME);
  merge(found_o, some_o, kSomeOKey, D_SOMEO);
  // a concept denied what some of it does or is ("K not R y"); a thing denied what it does to some of a concept ("x not R K")
  for (uint32_t f = 0; f < p.stored; f++) {
    if (rowk[f] != 2) continue;
    if (const uint32_t d = some.fact(skey[f]); d != UINT32_MAX) p.conflicts.push_back({f, d});
    if (const uint32_t d = some_o.fact(skey[f]); d != UINT32_MAX) p.conflicts.push_back({f, d});
  }
  // ---- Flats. A denial of a kind, "S not is_a O" (S and O kinds, not hedged), is a flat: the plane π = σS − σO, the
  // difference of the two own spheres' dual vectors (no e0 part: a plane, their radical plane, which lies between them when they
  // are apart). What it says is read off the geometry alone, from each side: every place (an own sphere, or a point) inside a
  // sphere of S by the inner product, outside every sphere of O (inside −σO, O's sphere with its orientation turned, whose
  // inside is O's outside) and on S's side of the flat (2X·π > 0 for the centre X of the place, the
  // flat of the sphere of S that holds it and O's own) is denied O, "x not is_a O"; and from O's side, "x not is_a S". The
  // places are found in the spheres' nesting (each sphere of S and what is placed in it, the points in them), never through
  // the facts. A place inside a sphere of the other concept too, or a thing the program holds in it (by name, say), is a
  // conflict (the denial, the fact that holds it there), never a denial; one the program states is not read again. One fact
  // per thing and concept denied: a certain place first, then the place whose gate is of lower identity, then the flat's.
  {
    const int sp = SP_KIND;
    std::unordered_set<uint64_t> stated_not;           // "x is_a O" of each stated "x not is_a O"
    std::vector<std::pair<uint32_t, uint32_t>> fends;  // each flat's (S, O)
    {
      Geo::Vec c, ca;
      int64_t r = 0, ra = 0;
      for (uint32_t f = 0; f < p.stored; f++) {
        if (rowk[f] != 2) continue;
        const St& s = p.facts[f].s;
        const Rl& rl = s.r[0];
        if ((rl.pred >> 1) != isa) continue;
        stated_not.insert(skey[f]);
        if ((row_flags(s) & 2) || rl.s == rl.o || p.types[rl.s] != kind_type() || p.types[rl.o] != kind_type()) continue;
        Program::Flat fl;
        fl.gate = f;
        const uint32_t os = g.own(sp, rl.s), oo = g.own(sp, rl.o);
        if (os != Geo::NONE && oo != Geo::NONE) {
          g.sphere(sp, os, c, r);
          g.sphere(sp, oo, ca, ra);
          fl.meet = Geo::meet(c, r, ca, ra);
        }
        fends.push_back({rl.s, rl.o});
        p.flats.push_back(fl);
      }
    }
    if (!p.flats.empty()) {
      struct Den { uint32_t x, other, flat, gate; bool hedged; std::vector<uint32_t> via; };
      // Each (space, flat, side) is read by an actor of its own, all at once: what it denies and what it finds against the
      // program, put side by side afterwards in the order of the spaces, the flats and the sides.
      const Geo* const spaces[2] = {&g, &p.ngeo};  // the space of kinds, then the space of names: each read in its own
      std::vector<std::vector<uint32_t>> pts_in[2];  // per space, the points in each sphere
      actor::parallel_for(2, 1, [&](size_t b0, size_t e0) {
        for (size_t k = b0; k < e0; k++) {
          const Geo* G = spaces[k];
          pts_in[k].resize(G->nodes[sp].size());
          for (uint32_t m = 0; m < G->marks[sp].size(); m++) pts_in[k][G->marks[sp][m].node].push_back(m);
        }
      });
      const size_t F = p.flats.size();
      struct Unit { std::vector<Den> ds; std::vector<std::pair<uint32_t, uint32_t>> against; };
      std::vector<Unit> units(4 * F);
      std::atomic<uint64_t> ftests{0}, ffailed{0};
      actor::parallel_for(units.size(), 1, [&](size_t b0, size_t e0) {
        std::vector<uint32_t> as, bs, stack, wv;
        Geo::Vec cA, cB, cP;
        int64_t rA = 0, rB = 0, rP = 0;
        uint8_t dd = 0;
        uint64_t t = 0, bad = 0;
        for (size_t u = b0; u < e0; u++) {
          const Geo* G = spaces[u / (2 * F)];
          const std::vector<std::vector<uint32_t>>& pin = pts_in[u / (2 * F)];
          const uint32_t fi = (uint32_t)(u % (2 * F) / 2);
          const int side = (int)(u & 1);
          Unit& un = units[u];
          auto spheres_of = [&](uint32_t e, std::vector<uint32_t>& v) {
            v.clear();
            if (const uint32_t o = G->own(sp, e); o != Geo::NONE) v.push_back(o);
            if (const auto* ms = G->meets(sp, e)) v.insert(v.end(), ms->begin(), ms->end());
          };
          const uint32_t A = side == 0 ? fends[fi].first : fends[fi].second, B = side == 0 ? fends[fi].second : fends[fi].first;
          spheres_of(A, as);
          if (as.empty()) continue;
          spheres_of(B, bs);
          // a place of x (centre cP, radius rP) in the sphere of A (cA, rA): tested, then a denial or a conflict
          auto place = [&](uint32_t x, uint32_t gate, bool hedged, uint32_t from) {  // from: whose own sphere x's way starts at
            if (x == A || x == B) return;
            const uint64_t kpos = rowkey(isa_pr, x, B, 0);
            if (const uint32_t* hi = holds.find(kpos)) { un.against.push_back({p.flats[fi].gate, *hi}); return; }
            if (stated_not.count(kpos)) return;
            t++;
            if (!Geo::within(cP, rP, cA, rA)) { bad++; return; }
            for (size_t k = 0; k < bs.size(); k++) {
              G->sphere(sp, bs[k], cB, rB);
              t++;
              const uint8_t mt = Geo::meet(cP, rP, cB, rB);
              if (mt != Geo::M_APART && mt != Geo::M_TOUCH) { bad++; return; }
              if (k == 0) {
                t++;
                if (Geo::ip2(cP, 0, cA, rA) - Geo::ip2(cP, 0, cB, rB) <= 0) { bad++; return; }
              }
            }
            Den d{x, B, fi, gate, hedged, {}};
            if (from != x) d.via.push_back(gate);
            if (from != A && G->way(sp, from, A, wv, dd, false)) d.via.insert(d.via.end(), wv.begin(), wv.end());
            if (d.via.empty()) d.via.push_back(gate);
            d.via.push_back(p.flats[fi].gate);
            un.ds.push_back(std::move(d));
          };
          for (uint32_t a : as) {
            G->sphere(sp, a, cA, rA);
            stack.assign(1, a);
            while (!stack.empty()) {
              const uint32_t n = stack.back();
              stack.pop_back();
              const Geo::Node& nd = G->nodes[sp][n];
              for (uint32_t k = nd.first; k != Geo::NONE; k = G->nodes[sp][k].next) stack.push_back(k);
              if (n != a && !nd.meet && nd.gate != Geo::NONE) { G->sphere(sp, n, cP, rP); place(nd.ent, nd.gate, false, nd.ent); }
              for (uint32_t m : pin[n]) {
                const Geo::Mark& mk = G->marks[sp][m];
                G->point(sp, mk, cP);
                rP = 0;
                place(mk.ent, mk.gate, mk.hedged, nd.ent);
              }
            }
          }
        }
        ftests.fetch_add(t, std::memory_order_relaxed);
        ffailed.fetch_add(bad, std::memory_order_relaxed);
      });
      p.tests += ftests.load();
      p.failed += ffailed.load();
      std::vector<Den> ds;
      for (Unit& un : units) {
        ds.insert(ds.end(), std::make_move_iterator(un.ds.begin()), std::make_move_iterator(un.ds.end()));
        p.conflicts.insert(p.conflicts.end(), un.against.begin(), un.against.end());
      }
      std::vector<Unit>().swap(units);
      // one per (thing, concept denied): certain first, then the place's gate, then the flat's, by identity
      std::sort(ds.begin(), ds.end(), [&](const Den& a, const Den& b) {
        if (a.x != b.x) return a.x < b.x;
        if (a.other != b.other) return nk[a.other] != nk[b.other] ? nk[a.other] < nk[b.other] : a.other < b.other;
        if (a.hedged != b.hedged) return !a.hedged;
        if (a.gate != b.gate) return p.facts[a.gate].key < p.facts[b.gate].key;
        return p.facts[p.flats[a.flat].gate].key < p.facts[p.flats[b.flat].gate].key;
      });
      for (size_t i = 0; i < ds.size(); i++) {
        if (i > 0 && ds[i].x == ds[i - 1].x && ds[i].other == ds[i - 1].other) continue;
        if (p.facts.size() - p.stored >= cap) break;
        Den& d = ds[i];
        const uint32_t fg = p.flats[d.flat].gate;
        PFact n;
        n.s = row_st(isa_pr, d.x, d.other, d.hedged ? 3 : 1); n.key = rowkey(isa_pr, d.x, d.other, d.hedged ? 3 : 1); n.derived = true; n.how = D_FLAT; n.rule = isa_def;
        n.via = std::move(d.via); n.from[0] = n.via.front(); n.from[1] = fg;
        p.facts.push_back(std::move(n));
        p.flats[d.flat].side[p.facts[fg].s.r[0].o == d.other ? 0 : 1]++;
      }
    }
  }
  lap("flats");
  // ---- Denials of a relation. "S not R O" (R any relation but is_a, whose denials are the flats above; not hedged) is set
  // against the program in the spaces the relation's facts are read in, the other way: where the program reads a gate up the
  // spheres that hold its ends, a denial is read down the spheres its ends hold. Down the space of kinds and the space of
  // names from both ends (every place, an own sphere or a point, by the inner product in a sphere of S or of O, its own or a
  // meet sphere), and a place relation's object end down the space of places too (the places in O's place spheres, put
  // there by located_in, capital_of or part_of). A place whose thing the program holds R the other end (stated, reversed, or
  // read off the geometry), or whose gate of R (no geometry of its own) has its other end in a sphere of the other end (the
  // inner product, in the space being read), is a conflict (the denial, that fact); so is S itself, so joined to O. A denial
  // the program contradicts anywhere is read no further. What a denial says of what lies below its ends is read only in the
  // space where its relation has geometry of its own, as the relation is read up there: a place relation's object end, down
  // the space of places ("x not born_in France": "x not born_in Lyon"; "potassium not part_of canola oil": not part_of the
  // oleic acid in it), its contrapositive (were x born in Lyon, the place spheres would put it in France). Down a space of
  // kinds a relation is read up only as "some K R y", which says nothing of every K, so a denial says nothing there either
  // ("the plant does not use fertilizer" is not "no plant uses fertilizer"): it is a check against the gates, not a fact.
  // Nor down a place's parts ("Ireland not part_of U.K." says nothing of Belfast). No plane: unlike S and O of a kind flat,
  // the two ends of R are not two concepts of one role for a plane to separate. One the program states (or reverses) is not
  // read again. One fact per statement: a certain place first, then the place whose gate is of lower identity, then the
  // denial's.
  {
    std::vector<std::pair<uint32_t, uint32_t>> rends;  // each denial's (S, O)
    std::vector<Val> rpred;                            // its relation
    std::vector<uint8_t> rplace;                       // whether its relation is a place relation (its facts read in the space of places)
    const uint32_t loc = vocab_code("located_in"), cap_of = vocab_code("capital_of"), part = vocab_code("part_of");
    struct Scratch { Geo::Vec cz, cK; int64_t rz = 0, rK = 0; std::vector<uint32_t> ks; uint64_t tests = 0, failed = 0; };  // an actor's own
    // whether a place of z lies in a sphere of K (own or meet) in space sp of G: the inner product
    auto lies = [&](Scratch& w, const Geo* G, int sp, uint32_t z, uint32_t K) {
      if (z == K) return true;
      std::vector<uint32_t>& ks = w.ks;
      ks.clear();
      if (const uint32_t o = G->own(sp, K); o != Geo::NONE) ks.push_back(o);
      if (const auto* ms = G->meets(sp, K)) ks.insert(ks.end(), ms->begin(), ms->end());
      if (ks.empty()) return false;
      auto in_ks = [&]() {
        for (uint32_t k : ks) {
          G->sphere(sp, k, w.cK, w.rK);
          w.tests++;
          if (Geo::within(w.cz, w.rz, w.cK, w.rK)) return true;
        }
        return false;
      };
      if (const uint32_t o = G->own(sp, z); o != Geo::NONE) { G->sphere(sp, o, w.cz, w.rz); if (in_ks()) return true; }
      if (auto mi = G->marks_of[sp].find(z); mi != G->marks_of[sp].end())
        for (uint32_t mk : mi->second) { G->point(sp, G->marks[sp][mk], w.cz); w.rz = 0; if (in_ks()) return true; }
      return false;
    };
    // a gate of R (no geometry of its own) joining x (its subject when out, its object when not) to a thing whose place lies in
    // a sphere of K in space sp of G: that gate, or UINT32_MAX
    auto joined = [&](Scratch& w, const Geo* G, int sp, uint32_t x, Val R, bool out, uint32_t K) -> uint32_t {
      for (uint32_t i = off[x]; i < off[x + 1]; i++) {
        const Syn& sy = syn[i];
        if (sy.kind != Y_REL || sy.back == out || p.facts[sy.fact].s.r[0].pred != R) continue;
        if (lies(w, G, sp, sy.to, K)) return sy.fact;
      }
      return UINT32_MAX;
    };
    {
      Scratch w;
      for (uint32_t f = 0; f < p.stored; f++) {
        if (rowk[f] != 2) continue;
        const St& s = p.facts[f].s;
        if ((row_flags(s) & 2) || (s.r[0].pred & 1) || (s.r[0].pred >> 1) == isa) continue;
        const Rl& rl = s.r[0];
        if (rl.s == rl.o) continue;
        const int d = g.def(rl.pred >> 1);
        uint32_t j = UINT32_MAX;
        if (const uint32_t* hi = holds.find(skey[f])) j = gate_of(*hi);
        for (const Geo* G : {&g, (const Geo*)&p.ngeo})
          if (j == UINT32_MAX && d < 0) j = joined(w, G, SP_KIND, rl.s, rl.pred, true, rl.o);
        if (j != UINT32_MAX) { p.conflicts.push_back({f, j}); continue; }
        p.rdens.push_back({f});
        rends.push_back({rl.s, rl.o});
        rpred.push_back(rl.pred);
        rplace.push_back(d >= 0 && g.defs[d].space == SP_PLACE);
      }
      p.tests += w.tests;
      p.failed += w.failed;
    }
    if (!p.rdens.empty()) {
      struct RD { uint32_t s, o, den, gate; bool hedged; std::vector<uint32_t> via; };
      // Each (space, denial, side) is read by an actor of its own, all at once: the denials it reads, and each place it finds
      // against the program (the denial, the thing, the fact); put side by side afterwards in the order of the spaces, the
      // denials and the sides, where a thing set against a denial is kept once: the first found in that order.
      struct Sp { const Geo* G; int sp; };
      const Sp spaces[3] = {{&g, SP_KIND}, {&p.ngeo, SP_KIND}, {&g, SP_PLACE}};
      auto place_rel = [&](uint32_t gate) {  // a gate that puts a place in a place
        const uint32_t r = p.facts[gate].s.r[0].pred >> 1;
        return r == loc || r == cap_of || r == part;
      };
      std::vector<std::vector<uint32_t>> pts_in[3];  // per space, the points in each sphere
      actor::parallel_for(3, 1, [&](size_t b0, size_t e0) {
        for (size_t k = b0; k < e0; k++) {
          const Geo* G = spaces[k].G;
          const int sp = spaces[k].sp;
          pts_in[k].resize(G->nodes[sp].size());
          for (uint32_t m = 0; m < G->marks[sp].size(); m++) pts_in[k][G->marks[sp][m].node].push_back(m);
        }
      });
      const size_t D = p.rdens.size();
      struct Clash { uint32_t x, against; };
      struct Unit { std::vector<RD> rds; std::vector<Clash> clashes; };
      std::vector<Unit> units(6 * D);
      std::atomic<uint64_t> rtests{0}, rfailed{0};
      actor::parallel_for(units.size(), 1, [&](size_t b0, size_t e0) {
        Scratch w;
        std::vector<uint32_t> as, stack, wv;
        Geo::Vec cA, cP;
        int64_t rA = 0, rP = 0;
        uint8_t dd = 0;
        for (size_t u = b0; u < e0; u++) {
          const Geo* G = spaces[u / (2 * D)].G;
          const int sp = spaces[u / (2 * D)].sp;
          const std::vector<std::vector<uint32_t>>& pin = pts_in[u / (2 * D)];
          const uint32_t di = (uint32_t)(u % (2 * D) / 2);
          const int side = (int)(u & 1);
          Unit& un = units[u];
          if (sp == SP_PLACE && (side == 0 || !rplace[di])) continue;  // the space of places: a place relation's object end only
          const uint32_t A = side == 0 ? rends[di].first : rends[di].second, B = side == 0 ? rends[di].second : rends[di].first;
          const Val R = rpred[di];
          as.clear();
          if (const uint32_t o = G->own(sp, A); o != Geo::NONE) as.push_back(o);
          if (const auto* ms = G->meets(sp, A)) as.insert(as.end(), ms->begin(), ms->end());
          if (as.empty()) continue;
          auto place = [&](uint32_t x, uint32_t gate, bool hedged, uint32_t from) {
            if (x == A || x == B) return;
            if (sp == SP_PLACE && !place_rel(gate)) return;  // a thing placed in a place, not a place in it
            const uint32_t fs = side == 0 ? x : B, fo = side == 0 ? B : x;
            const uint64_t kpos = rowkey(R, fs, fo, 0);
            uint32_t against = UINT32_MAX;
            if (const uint32_t* hi = holds.find(kpos)) against = gate_of(*hi);
            else if (!rplace[di] && g.def(R >> 1) < 0) against = joined(w, G, sp, x, R, side == 0, B);
            if (against != UINT32_MAX) { un.clashes.push_back({x, against}); return; }
            if (said_not.count(kpos) || sp != SP_PLACE) return;  // a fact only where the relation has geometry: the space of places
            w.tests++;
            if (!Geo::within(cP, rP, cA, rA)) { w.failed++; return; }
            RD d{fs, fo, di, gate, hedged, {}};
            if (from != x) d.via.push_back(gate);
            if (from != A && G->way(sp, from, A, wv, dd, false)) d.via.insert(d.via.end(), wv.begin(), wv.end());
            if (d.via.empty()) d.via.push_back(gate);
            d.via.push_back(p.rdens[di].gate);
            un.rds.push_back(std::move(d));
          };
          for (uint32_t a : as) {
            G->sphere(sp, a, cA, rA);
            stack.assign(1, a);
            while (!stack.empty()) {
              const uint32_t n = stack.back();
              stack.pop_back();
              const Geo::Node& nd = G->nodes[sp][n];
              for (uint32_t k = nd.first; k != Geo::NONE; k = G->nodes[sp][k].next) stack.push_back(k);
              if (n != a && !nd.meet && nd.gate != Geo::NONE) { G->sphere(sp, n, cP, rP); place(nd.ent, nd.gate, false, nd.ent); }
              for (uint32_t m : pin[n]) {
                const Geo::Mark& mk = G->marks[sp][m];
                G->point(sp, mk, cP);
                rP = 0;
                place(mk.ent, mk.gate, mk.hedged, nd.ent);
              }
            }
          }
        }
        rtests.fetch_add(w.tests, std::memory_order_relaxed);
        rfailed.fetch_add(w.failed, std::memory_order_relaxed);
      });
      p.tests += rtests.load();
      p.failed += rfailed.load();
      std::vector<RD> rds;
      std::unordered_set<uint64_t> clashed;  // (denial, thing) set against a fact: once
      std::vector<uint8_t> refuted(D, 0);    // a denial the program contradicts in its spheres: read no further
      for (size_t u = 0; u < units.size(); u++) {
        Unit& un = units[u];
        const uint32_t di = (uint32_t)(u % (2 * D) / 2);
        for (const Clash& c : un.clashes) {
          if (clashed.insert((uint64_t)di << 32 | c.x).second) p.conflicts.push_back({p.rdens[di].gate, c.against});
          refuted[di] = 1;
        }
        rds.insert(rds.end(), std::make_move_iterator(un.rds.begin()), std::make_move_iterator(un.rds.end()));
      }
      std::vector<Unit>().swap(units);
      rds.erase(std::remove_if(rds.begin(), rds.end(), [&](const RD& d) { return refuted[d.den] != 0; }), rds.end());
      // one per statement: certain first, then the place's gate, then the denial's, by identity
      auto rkey = [&](const RD& d) { return std::make_tuple(nk[d.s], d.s, nk[d.o], d.o, (uint32_t)rpred[d.den]); };
      std::sort(rds.begin(), rds.end(), [&](const RD& a, const RD& b) {
        if (rkey(a) != rkey(b)) return rkey(a) < rkey(b);
        if (a.hedged != b.hedged) return !a.hedged;
        if (a.gate != b.gate) return p.facts[a.gate].key < p.facts[b.gate].key;
        return p.facts[p.rdens[a.den].gate].key < p.facts[p.rdens[b.den].gate].key;
      });
      for (size_t i = 0; i < rds.size(); i++) {
        if (i > 0 && rkey(rds[i]) == rkey(rds[i - 1])) continue;
        if (p.facts.size() - p.stored >= cap) break;
        RD& d = rds[i];
        const uint32_t dg = p.rdens[d.den].gate;
        const uint8_t fl = d.hedged ? 3 : 1;
        PFact n;
        n.s = row_st(rpred[d.den], d.s, d.o, fl); n.key = rowkey(rpred[d.den], d.s, d.o, fl); n.derived = true; n.how = D_RDEN; n.rule = 0;
        n.via = std::move(d.via); n.from[0] = n.via.front(); n.from[1] = dg;
        p.facts.push_back(std::move(n));
        p.rdens[d.den].side[p.facts[dg].s.r[0].s == d.s ? 1 : 0]++;  // S denied R a thing in O: the object's end
      }
    }
  }
  lap("relation denials");
  // the negated gates set against what the program holds
  for (uint32_t f = 0; f < p.stored; f++) {
    if (rowk[f] != 2 || g.def(p.facts[f].s.r[0].pred >> 1) < 0) continue;
    if (const uint32_t* hi = holds.find(skey[f])) p.conflicts.push_back({f, gate_of(*hi)});
  }
  std::sort(p.conflicts.begin(), p.conflicts.end());
  p.conflicts.erase(std::unique(p.conflicts.begin(), p.conflicts.end()), p.conflicts.end());
  lap("conflicts");
  p.run_ms = since(t0);
  p.stages.push_back({"beside: geometry", geo_ms});  // the two stages that ran beside the line: how long each took, how
  p.stages.push_back({"its start", geo_late});        // long after it was made it started, and its spaces
  p.stages.push_back({"its places", p.geo.tally[SP_PLACE].ms});
  p.stages.push_back({"its kinds", p.geo.tally[SP_KIND].ms});
  p.stages.push_back({"beside: space of names", ngeo_ms});
  p.stages.push_back({"its start", ngeo_late});
#ifndef __EMSCRIPTEN__
  if (getenv("MEANING_RUN_STAGES")) {  // diagnostics: each stage's time, on stderr
    fprintf(stderr, "run %.1f ms:", p.run_ms);
    for (const auto& st : p.stages) fprintf(stderr, " %s %.1f;", st.first, st.second);
    fputc('\n', stderr);
  }
#endif
}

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

// A fact as text: its statement; a D_SOME fact's subject is some of its concept ("claim (observed): some insect eats nectar"),
// a D_SOMEO fact's object ("claim (observed): smoking causes some cancer").
std::string fact_text(const Program& p, const PFact& f) {
  std::string t = render(p.names, f.s);
  if (f.derived && f.how == D_SOME) { const size_t i = t.find(": "); t.insert(i == std::string::npos ? 0 : i + 2, "some "); }
  if (f.derived && f.how == D_SOMEO && is_row(f.s) && f.s.r[0].o < p.names.size()) {
    const std::string& o = p.names[f.s.r[0].o];
    if (t.size() >= o.size()) t.insert(t.size() - o.size(), "some ");
  }
  return t;
}
const char* const kHow[kHows] = {"geometry", "name", "some", "some_object", "flat", "relation_denial", "reversed"};

// ---------------------------------------------------------------- running a program
std::string fact_json(const Program& p, const PFact& f) {
  std::string ents;
  std::vector<uint32_t> es(f.s.ents);
  for (auto& r : f.s.r) for (uint32_t e : {r.s, r.o}) if (std::find(es.begin(), es.end(), e) == es.end()) es.push_back(e);
  for (uint32_t e : es) ents += (ents.empty() ? "" : ",") + jquote(p.names[e]);
  const size_t i = (size_t)(&f - &p.facts[0]);
  std::string o = "{\"fact\":" + std::to_string(i) + ",\"id\":\"" + hex16(f.key) + "\",\"kind\":\"" + kSecs[f.s.sec & 3] + "\",\"statement\":" + jquote(fact_text(p, f)) +
                  ",\"entities\":[" + ents + "]";
  if (!f.s.r.empty()) {
    const Rl& r = f.s.r[0];
    o += ",\"relation\":{\"subject\":" + jquote(p.names[r.s]) + ",\"predicate\":" + jquote(val_str(p.names, r.pred)) + ",\"object\":" + jquote(p.names[r.o]) +
         ",\"polarity\":\"" + (r.neg ? "negative" : "positive") + "\",\"weight\":" + jnum(r.w / 100.0) + "}";
  }
  o += ",\"polarity\":\"" + std::string(f.s.neg ? "negative" : "positive") + "\",\"modality\":" + jquote(mod_str(p.names, f.s)) + ",\"hedged\":" + (f.hedged() ? "true" : "false");
  if (!f.s.q.empty()) {
    const Qt& q = f.s.q[0];
    o += ",\"quantity\":{\"comparator\":\"" + std::string(kCmpStr[q.cmp % 5]) + "\",\"value\":" + decimal_str(q.m, q.e) + ",\"unit\":" + jquote(unit_name(q.unit)) +
         (q.about ? ",\"about\":" + jquote(val_str(p.names, q.about)) : "") + "}";
  }
  if (f.dist != kNoDist) o += ",\"distance\":" + dist_str(f.dist);
  if (f.derived) {
    std::string via;
    for (uint32_t g : f.via) via += (via.empty() ? "\"" : ",\"") + hex16(p.facts[g].key) + "\"";
    o += ",\"derived\":true,\"how\":\"" + std::string(kHow[f.how % kHows]) + "\"";
    if (f.how == D_SOME) o += ",\"some\":true";
    else if (f.how == D_SOMEO) o += ",\"some_object\":true";
    else if (f.how == D_REV) o += ",\"reversed\":true";
    else if (f.how == D_RDEN) o += ",\"relation_denial\":true";
    else if (f.rule < p.defs.size()) o += ",\"geometry\":" + jquote(def_str(p.defs[f.rule]));
    return o + ",\"via\":[" + via + "]}";
  }
  const uint32_t v = p.ver_of(f);
  if (i < p.placed.size() && p.placed[i]) o += ",\"placed\":\"" + std::string(kStatus[p.placed[i] % 6]) + "\"";
  o += ",\"document\":" + (v < p.vers.size() ? "\"" + p.doc_ref(p.vers[v].doc) + "\"" : std::string("null")) + ",\"versions\":" + std::to_string(f.wit.size()) + "}";
  return o;
}
// A fact's circuit as the reasoner cites a statement (src/qreason.cpp cite_fact): the circuit, its section and its figures
// as bounds (with each value in its base unit); nothing of where in the text it was read (the program keeps none). The
// fact's identity is the statement's: the citation states the statement exactly (verified).
std::string circuit_cite(const Program& p, uint32_t i, const std::string& program) {
  const PFact& x = p.facts[i];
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
         "\",\"section\":\"" + sections[x.s.sec & 3] + "\",\"statement\":" + jquote(render(p.names, x.s)) +
         ",\"bounds\":[" + bounds + "],\"verified\":true}";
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
// The analyzer's statement ids in a record -> the typed ids a typed knowledge base gives them.
std::unordered_map<std::string, std::string> typed_ids(const ARec& r) {
  std::unordered_map<std::string, std::string> out;
  NameTab n;
  uint64_t stmts = 0;
  record_statements(r, n, stmts, [&](const Read& rd) { out[*rd.id] = hex16(st_key(rd.s, [&](uint32_t x) { return n.k[x]; })); });
  return out;
}
// The words each statement of an analysed part was read from (the part's text at the statement's offset and length in it),
// by the gate's identity, the first read kept: its typed statements and its prose's facts, read as the writer reads them.
// For a reader that has the text: the program keeps nothing of where it was read, and the identity is of names and codes.
void words_by_identity(const stream::Part& part, std::unordered_map<uint64_t, std::string>& out) {
  std::shared_ptr<const PrePart> own;
  const PrePart* x = part_read(part, own);
  auto put = [&](uint64_t k, uint64_t off, uint64_t len) { if (off + len <= part.text.size()) out.emplace(k, part.text.substr((size_t)off, (size_t)len)); };
  for (const PrePart::S& q : x->stmts) put(q.key, q.off, q.len);
  for (const PrePart::Pr& f : x->prose) if (f.ok) put(f.key, f.off, f.len);
}
// A text's statements as a typed knowledge base meets them (a hypothesis given to counterfactual): each typed identity, with
// its words (the span it was read from) and its typed line.
void typed_texts(const std::string& text, const std::string& ref, std::unordered_map<uint64_t, std::pair<std::string, std::string>>& out) {
  const ARec r = analyze_typed(text, ref);
  NameTab n;
  uint64_t stmts = 0;
  record_statements(r, n, stmts, [&](const Read& rd) {
    std::vector<std::string> names;
    for (auto& x : n.v) names.push_back(x.first);
    const uint64_t k = st_key(rd.s, [&](uint32_t x) { return n.k[x]; });
    out[k] = {rd.off + rd.len <= text.size() ? text.substr(rd.off, rd.len) : std::string(), render(names, rd.s)};
  });
}

// A fact as its documents hold it now: stated in some document's latest version (a newer version that drops or denies it ends it).
bool current(const Program& p, const PFact& f) {
  if (f.derived) return true;
  for (auto& w : f.wit) if (p.docs[p.vers[w.last].doc].latest == w.last) return true;
  return f.wit.empty();
}
// The entities a fact links: those it names and its relations' ends.
std::set<uint32_t> linked(const PFact& f) {
  std::set<uint32_t> es(f.s.ents.begin(), f.s.ents.end());
  for (auto& r : f.s.r) { es.insert(r.s); es.insert(r.o); }
  return es;
}
// Where an entity lies in a space: the entities whose spheres hold its own sphere (its lens, its first container's and all
// above: every path), nearest first; when it has no sphere placed in another, those holding its certain points placed by a
// containment (located_in in PLACE, is_a in KIND); none when no gate placed it. What lies directly in its spheres (its own
// and its meet spheres: spheres and points, in the order they were placed; a meet sphere stands for the one it is around).
// And the concepts it overlaps: a meet sphere of the other crosses one of its own in a lens (they share what that lens is
// around, and neither lies in the other), each pair confirmed by the conformal inner product (at most 2^16 tested).
std::vector<uint32_t> within_of(const Program& p, int sp, uint32_t e) {
  std::vector<std::pair<int, uint32_t>> o;  // (steps up, entity)
  std::vector<uint32_t> from;
  const uint32_t own = p.geo.own(sp, e);
  if (own != Geo::NONE && p.geo.nodes[sp][own].parent != Geo::NONE) from.push_back(p.geo.nodes[sp][own].parent);
  else {
    const uint32_t loc = vocab_code("located_in"), isa = vocab_code("is_a");
    auto mi = p.geo.marks_of[sp].find(e);
    if (mi != p.geo.marks_of[sp].end())
      for (uint32_t m : mi->second) {
        const Geo::Mark& k = p.geo.marks[sp][m];
        if (!k.hedged && p.geo.defs[k.def].conc == (sp == SP_PLACE ? loc : isa)) from.push_back(k.node);
      }
  }
  for (uint32_t f : from) {
    int up = 0;
    for (uint32_t a = f; a != Geo::NONE; a = p.geo.nodes[sp][a].parent) o.push_back({up++, p.geo.nodes[sp][a].ent});
  }
  std::stable_sort(o.begin(), o.end(), [](const std::pair<int, uint32_t>& a, const std::pair<int, uint32_t>& b) { return a.first < b.first; });
  std::vector<uint32_t> r;
  for (auto& x : o) if (x.second != e && std::find(r.begin(), r.end(), x.second) == r.end()) r.push_back(x.second);
  return r;
}
// an entity's spheres in a space: its own first, then its meet spheres
std::vector<uint32_t> spheres_of(const Program& p, int sp, uint32_t e) {
  std::vector<uint32_t> s;
  const uint32_t own = p.geo.own(sp, e);
  if (own != Geo::NONE) s.push_back(own);
  if (auto ms = p.geo.meets(sp, e)) s.insert(s.end(), ms->begin(), ms->end());
  return s;
}
std::vector<uint32_t> contains_of(const Program& p, int sp, uint32_t e, size_t limit) {
  std::vector<std::pair<uint32_t, uint32_t>> o;  // (slot, entity)
  const std::vector<uint32_t> mine = spheres_of(p, sp, e);
  if (mine.empty()) return {};
  for (uint32_t s : mine)
    for (uint32_t k = p.geo.nodes[sp][s].first; k != Geo::NONE; k = p.geo.nodes[sp][k].next) {
      const Geo::Node& x = p.geo.nodes[sp][k];
      o.push_back({x.slot, x.meet ? x.around : x.ent});
    }
  const std::unordered_set<uint32_t> in(mine.begin(), mine.end());
  for (auto& m : p.geo.marks[sp]) if (in.count(m.node)) o.push_back({m.slot, m.ent});
  std::stable_sort(o.begin(), o.end(), [](const std::pair<uint32_t, uint32_t>& a, const std::pair<uint32_t, uint32_t>& b) { return a.first < b.first; });
  std::vector<uint32_t> r;
  for (auto& x : o) { if (r.size() >= limit) break; if (x.second != e && std::find(r.begin(), r.end(), x.second) == r.end()) r.push_back(x.second); }
  return r;
}
std::vector<uint32_t> overlaps_of(const Program& p, int sp, uint32_t e, size_t limit) {
  const Geo& g = p.geo;
  const std::vector<uint32_t>* mine = g.meets(sp, e);
  if (!mine) return {};
  std::vector<uint32_t> r;
  std::unordered_set<uint32_t> seen{e};
  Geo::Vec ca, cb;
  int64_t ra = 0, rb = 0;
  size_t tested = 0;
  for (uint32_t s : *mine) {
    const uint32_t v = g.nodes[sp][s].around, o = g.own(sp, v);
    if (o == Geo::NONE) continue;
    g.sphere(sp, s, ca, ra);
    for (uint32_t q = g.nodes[sp][o].parent; q != Geo::NONE && g.nodes[sp][q].meet && g.nodes[sp][q].around == v; q = g.nodes[sp][q].parent) {
      const uint32_t z = g.nodes[sp][q].ent;
      if (q == s || seen.count(z)) continue;
      if (++tested > ((size_t)1 << 16)) return r;
      g.sphere(sp, q, cb, rb);
      if (Geo::meet(ca, ra, cb, rb) != Geo::M_CROSS) continue;
      seen.insert(z);
      r.push_back(z);
      if (r.size() >= limit) return r;
    }
  }
  return r;
}
std::string names_json(const Program& p, const std::vector<uint32_t>& es) {
  std::string o;
  for (uint32_t e : es) o += (o.empty() ? "" : ",") + jquote(p.names[e]);
  return "[" + o + "]";
}
// What the program holds about an entity: the gates on its wire in the circuit's order (at most `limit`), what
// the geometry gives about it (at most `limit`), where it lies (in PLACE and in KIND: the spheres holding its own, innermost
// first), what lies in its spheres, the concepts its scope crosses, its own sphere's radius (its scope), and the entities its
// gates connect it to (in the order they first do).
std::string ask(const Program& p, const std::string& name, size_t limit) {
  const uint32_t e = p.wire_of(name);
  if (e == UINT32_MAX) return "{\"entity\":" + jquote(name) + ",\"found\":false,\"facts\":[],\"related\":[]}";
  std::string facts;
  size_t stated = 0, derived = 0;
  for (uint32_t f : p.facts_of[e]) {
    size_t& n = p.facts[f].derived ? derived : stated;
    if (n++ < limit) facts += (facts.empty() ? "" : ",") + fact_json(p, p.facts[f]);
  }
  // the entities its stated facts link it to, nearest first: the relative geodesic distance (scope_gap()) of the fact, stated
  // or derived, that joins them most closely (unknown when no fact between them has spheres to measure: last), then by name,
  // never by the order read
  std::vector<std::pair<uint32_t, uint32_t>> near;  // (distance, entity)
  {
    std::unordered_map<uint32_t, uint32_t> at;  // entity -> its distance
    for (uint32_t f : p.facts_of[e]) {
      const PFact& x = p.facts[f];
      if (!x.derived && !current(p, x)) continue;
      for (uint32_t y : linked(x)) if (y != e) { auto [it, fresh] = at.emplace(y, x.dist); if (!fresh) it->second = std::min(it->second, x.dist); }
    }
    std::unordered_set<uint32_t> seen{e};
    for (uint32_t f : p.facts_of[e]) {
      if (p.facts[f].derived || !current(p, p.facts[f])) continue;
      for (uint32_t x : linked(p.facts[f])) if (seen.insert(x).second) near.push_back({at[x], x});
    }
    std::sort(near.begin(), near.end(), [&](const std::pair<uint32_t, uint32_t>& a, const std::pair<uint32_t, uint32_t>& b) {
      if (a.first != b.first) return a.first < b.first;
      const uint64_t ka = p.name_key_of(a.second), kb = p.name_key_of(b.second);
      return ka != kb ? ka < kb : a.second < b.second;
    });
  }
  std::string rel;
  for (size_t i = 0; i < near.size() && i < 20; i++)
    rel += (i ? "," : "") + std::string("{\"entity\":") + jquote(p.names[near[i].second]) + (near[i].first != kNoDist ? ",\"distance\":" + dist_str(near[i].first) : "") + "}";
  // its own sphere's radius in a space (its scope; 0: none)
  auto radius_of = [&](int sp) { const uint32_t o = p.geo.own(sp, e); return std::to_string(o == Geo::NONE ? 0 : p.geo.nodes[sp][o].r); };
  return "{\"entity\":" + jquote(p.names[e]) + ",\"found\":true,\"type\":" + jquote(p.type_of(e)) + ",\"facts_total\":" + std::to_string(stated + derived) +
         ",\"derived\":" + std::to_string(derived) + ",\"facts\":[" + facts + "],\"related\":[" + rel + "],\"where\":" + names_json(p, within_of(p, SP_PLACE, e)) +
         ",\"what\":" + names_json(p, within_of(p, SP_KIND, e)) + ",\"holds\":{\"place\":" + names_json(p, contains_of(p, SP_PLACE, e, 20)) +
         ",\"kind\":" + names_json(p, contains_of(p, SP_KIND, e, 20)) + "},\"crosses\":{\"place\":" + names_json(p, overlaps_of(p, SP_PLACE, e, 20)) +
         ",\"kind\":" + names_json(p, overlaps_of(p, SP_KIND, e, 20)) + "},\"radius\":{\"place\":" + radius_of(SP_PLACE) + ",\"kind\":" + radius_of(SP_KIND) + "}}";
}
// How two entities connect: a walk from both ends at once. Each entity is an actor and each fact a synapse between the
// entities it links (as ask's related entities are; only facts their documents' latest versions still state); its length is
// the fact's relative geodesic distance (0 for a fact with no sphere to measure). Round by round, the side with the smaller
// front moves: each actor next to it (claimed by compare-exchange, no lock) pulls, from its own facts, the best way in: the
// fewest steps, then the shortest geodesic sum, then the fact of lower identity. When the two sides meet, the meeting actor
// with the fewest steps, then the shortest sum, then the lowest name, joins them. Neither the order of the facts nor the
// threads change the chain.
std::string path(const Program& p, const std::string& a, const std::string& b) {
  const uint32_t A = p.wire_of(a), B = p.wire_of(b);
  if (A == UINT32_MAX || B == UINT32_MAX) return "{\"from\":" + jquote(a) + ",\"to\":" + jquote(b) + ",\"found\":false,\"facts\":[]}";
  const size_t N = p.names.size();
  auto none = [&](const std::string& why) {
    return "{\"from\":" + jquote(p.names[A]) + ",\"to\":" + jquote(p.names[B]) + ",\"found\":false" + why + ",\"facts\":[]}";
  };
  auto len = [&](uint32_t f) { const uint32_t d = p.facts[f].dist; return d == kNoDist ? 0u : d; };
  struct Side {
    std::vector<int32_t> step;  // -1: not reached
    std::vector<uint64_t> dist;
    std::vector<uint32_t> fact, from;
    std::vector<uint32_t> front;
  };
  Side sd[2];
  for (int k = 0; k < 2; k++) {
    sd[k].step.assign(N, -1); sd[k].dist.assign(N, 0); sd[k].fact.assign(N, UINT32_MAX); sd[k].from.assign(N, UINT32_MAX);
  }
  sd[0].step[A] = 0; sd[0].front = {A};
  sd[1].step[B] = 0; sd[1].front = {B};
  std::unique_ptr<std::atomic<uint8_t>[]> claim(new std::atomic<uint8_t>[N]);
  for (size_t i = 0; i < N; i++) claim[i].store(0, std::memory_order_relaxed);
  uint32_t meet = A == B ? A : UINT32_MAX;
  for (int round = 0; meet == UINT32_MAX && round < 4096; round++) {
    if (sd[0].front.empty() && sd[1].front.empty()) break;
    const int k = sd[1].front.empty() || (!sd[0].front.empty() && sd[0].front.size() <= sd[1].front.size()) ? 0 : 1;
    Side& s = sd[k];
    if (s.front.empty()) break;
    const int32_t at = s.step[s.front[0]];
    // the actors next to the front, each claimed once (compare-exchange)
    std::vector<std::vector<uint32_t>> found(s.front.size());
    actor::parallel_for(s.front.size(), 16, [&](size_t b0, size_t e0) {
      for (size_t i = b0; i < e0; i++)
        for (uint32_t f : p.facts_of[s.front[i]]) {
          if (!current(p, p.facts[f])) continue;
          for (uint32_t x : linked(p.facts[f])) {
            if (x >= N || s.step[x] >= 0) continue;
            uint8_t z = 0;
            if (claim[x].compare_exchange_strong(z, 1, std::memory_order_acq_rel)) found[i].push_back(x);
          }
        }
    });
    std::vector<uint32_t> next;
    for (auto& v : found) next.insert(next.end(), v.begin(), v.end());
    std::sort(next.begin(), next.end());
    for (uint32_t x : next) claim[x].store(0, std::memory_order_relaxed);
    // each pulls its best way in from the front: the shortest sum, then the fact of lower identity, then the lower name
    std::vector<uint64_t> nd(next.size(), UINT64_MAX);
    std::vector<uint32_t> nf(next.size(), UINT32_MAX), nfrom(next.size(), UINT32_MAX);
    actor::parallel_for(next.size(), 16, [&](size_t b0, size_t e0) {
      for (size_t i = b0; i < e0; i++) {
        const uint32_t x = next[i];
        for (uint32_t f : p.facts_of[x]) {
          if (!current(p, p.facts[f])) continue;
          for (uint32_t y : linked(p.facts[f])) {
            if (y >= N || s.step[y] != at) continue;
            const uint64_t d = s.dist[y] + len(f);
            const bool win = nf[i] == UINT32_MAX || d < nd[i] ||
                             (d == nd[i] && (p.facts[f].key < p.facts[nf[i]].key ||
                                             (p.facts[f].key == p.facts[nf[i]].key && p.name_key_of(y) < p.name_key_of(nfrom[i]))));
            if (win) { nd[i] = d; nf[i] = f; nfrom[i] = y; }
          }
        }
      }
    });
    s.front.clear();
    for (size_t i = 0; i < next.size(); i++) {
      const uint32_t x = next[i];
      s.step[x] = at + 1; s.dist[x] = nd[i]; s.fact[x] = nf[i]; s.from[x] = nfrom[i];
      s.front.push_back(x);
    }
    // where the two sides meet: the fewest steps, then the shortest sum, then the lowest name
    const Side& o = sd[1 - k];
    for (uint32_t x : s.front) {
      if (o.step[x] < 0) continue;
      if (meet == UINT32_MAX) { meet = x; continue; }
      const int64_t h = s.step[x] + o.step[x], hm = s.step[meet] + o.step[meet];
      const uint64_t d = s.dist[x] + o.dist[x], dm = s.dist[meet] + o.dist[meet];
      if (h < hm || (h == hm && (d < dm || (d == dm && p.name_key_of(x) < p.name_key_of(meet))))) meet = x;
    }
  }
  if (meet == UINT32_MAX) return none("");
  std::vector<uint32_t> chain;
  for (uint32_t x = meet; x != A; x = sd[0].from[x]) chain.push_back(sd[0].fact[x]);
  std::reverse(chain.begin(), chain.end());
  for (uint32_t x = meet; x != B; x = sd[1].from[x]) chain.push_back(sd[1].fact[x]);
  uint64_t total = 0;
  for (uint32_t f : chain) total += len(f);
  std::string o;
  for (size_t i = 0; i < chain.size(); i++) o += (i ? "," : "") + fact_json(p, p.facts[chain[i]]);
  return "{\"from\":" + jquote(p.names[A]) + ",\"to\":" + jquote(p.names[B]) + ",\"found\":true,\"hops\":" + std::to_string(chain.size()) +
         ",\"distance\":" + dist_str((uint32_t)std::min<uint64_t>(total, kNoDist - 1)) + ",\"facts\":[" + o + "]}";
}
// The entities (wires) in the order the circuit first uses them, at most `limit`, each with the gates on its wire.
std::string entities(const Program& p, size_t limit) {
  std::string o;
  size_t n = 0;
  for (uint32_t i = 0; i < p.names.size(); i++) {
    if (!p.entity(i)) continue;
    if (n++ < limit)
      o += (o.empty() ? "" : ",") + std::string("{\"entity\":") + jquote(p.names[i]) + ",\"wire\":" + std::to_string(i) + ",\"type\":" + jquote(p.type_of(i)) +
           ",\"facts\":" + std::to_string(p.facts_of[i].size()) + "}";
  }
  return "{\"entities\":[" + o + "],\"total\":" + std::to_string(n) + "}";
}
std::string summary_json(const Program& p) {
  size_t rels = 0, quants = 0, ents = 0, marks = 0, spheres = 0, meets = 0;
  int64_t largest = 0;
  uint64_t st[6] = {0, 0, 0, 0, 0, 0};
  for (size_t i = 0; i < p.stored; i++) { rels += !p.facts[i].s.r.empty(); quants += !p.facts[i].s.q.empty(); }
  for (uint8_t x : p.placed) st[x % 6]++;
  for (int sp = 1; sp < SP_N; sp++) {
    marks += p.geo.marks[sp].size();
    for (auto& n : p.geo.nodes[sp]) { (n.meet ? meets : spheres)++; largest = std::max(largest, n.r); }
  }
  for (uint32_t i = 0; i < p.names.size(); i++) ents += p.entity(i);
  size_t how[kHows] = {};
  for (size_t i = p.stored; i < p.facts.size(); i++) how[p.facts[i].how % kHows]++;
  size_t flat_apart = 0;
  for (auto& f : p.flats) flat_apart += f.meet == Geo::M_APART || f.meet == Geo::M_TOUCH;
  size_t rden_read = 0;
  for (auto& d : p.rdens) rden_read += d.side[0] + d.side[1] > 0;
  char r[32], x[32], ms[32];
  snprintf(r, sizeof r, "%.1f", p.wire ? (double)p.t.bytes / (double)p.wire : 0.0);
  snprintf(x, sizeof x, "%.2f", p.stored ? (double)p.facts.size() / (double)p.stored : 0.0);
  snprintf(ms, sizeof ms, "%.1f", p.run_ms);
  return "{\"format\":" + std::to_string(kVersion) + ",\"profile\":\"synaptic-sketch\",\"bytes\":" + std::to_string(p.wire) + ",\"text_bytes\":" + std::to_string(p.t.bytes) + ",\"ratio\":" + r +
         ",\"documents\":" + std::to_string(p.t.docs) + ",\"parts\":" + std::to_string(p.t.parts) + ",\"statements\":" + std::to_string(p.t.stmts) +
         ",\"complete\":" + (p.t.cut ? "false" : "true") + ",\"facts\":" + std::to_string(p.stored) + ",\"relation_gates\":" + std::to_string(p.rows) +
         ",\"typed_gates\":" + std::to_string(p.stored - p.rows) + ",\"geometry\":" + std::to_string(p.defs.size()) + ",\"derived\":" + std::to_string(p.facts.size() - p.stored) +
         ",\"derived_how\":{\"geometry\":" + std::to_string(how[D_GEO]) + ",\"name\":" + std::to_string(how[D_NAME]) + ",\"some\":" + std::to_string(how[D_SOME]) +
         ",\"some_object\":" + std::to_string(how[D_SOMEO]) + ",\"flat\":" + std::to_string(how[D_FLAT]) +
         ",\"relation_denial\":" + std::to_string(how[D_RDEN]) + ",\"reversed\":" + std::to_string(how[D_REV]) + "}" +
         ",\"flats\":{\"denials\":" + std::to_string(p.flats.size()) + ",\"apart\":" + std::to_string(flat_apart) + "}" +
         ",\"relation_denials\":{\"denials\":" + std::to_string(p.rdens.size()) + ",\"read\":" + std::to_string(rden_read) + "}" +
         ",\"facts_after_run\":" + std::to_string(p.facts.size()) + ",\"expansion\":" + x + ",\"run_ms\":" + ms + ",\"spheres\":" + std::to_string(spheres) + ",\"meet_spheres\":" + std::to_string(meets) +
         ",\"points\":" + std::to_string(marks) + ",\"name_spheres\":" + std::to_string(p.ngeo.nodes[SP_KIND].size()) + ",\"largest_radius\":" + std::to_string(largest) +
         ",\"lenses\":{\"built\":" + std::to_string(p.geo.lenses) + ",\"cross\":" + std::to_string(p.geo.lens_cross) + ",\"nest\":" + std::to_string(p.geo.lens_nest) +
         ",\"miss\":" + std::to_string(p.geo.lens_miss) + ",\"nested\":" + std::to_string(p.geo.lens_nested) + "}" +
         ",\"placed\":{\"region\":" + std::to_string(st[1]) + ",\"mark\":" + std::to_string(st[2]) + ",\"already\":" + std::to_string(st[3]) + ",\"cycle\":" + std::to_string(st[4]) +
         ",\"too_deep\":" + std::to_string(st[5]) + "},\"conformal_tests\":" + std::to_string(p.tests) + ",\"conformal_failed\":" + std::to_string(p.failed) +
         ",\"conflicts\":" + std::to_string(p.conflicts.size()) +
         ",\"relations\":" + std::to_string(rels) + ",\"quantities\":" + std::to_string(quants) + ",\"entities\":" + std::to_string(ents) + ",\"names\":" + std::to_string(p.names.size()) +
         ",\"versions\":" + std::to_string(p.vers.size()) + ",\"versions_put\":" + std::to_string(p.t.versions) +
         ",\"analyzer\":\"" + std::to_string(p.t.analyzer) + "\",\"part_size\":" + std::to_string(p.t.part_size) +
         ",\"digest\":\"" + hexs(p.digest) + "\",\"previous\":\"" + hexs(p.prev) + "\"" +
         (p.signer.empty() ? "" : ",\"signer\":\"" + hexs(p.signer) + "\"") + "}";
}
// A sphere's versor, for reading: the translation and the dilation that take its container's sphere onto it. An own
// sphere's: twice its radius along its axis, signed by its slot (one with a lens: twice its ball's radius along the lens's
// axis, in its first container's sphere), and its radius over the container's, in lowest terms (a root's from the origin, by
// its radius). A meet sphere's, from the own sphere it is around: its offset in the lens (none: the same center), and its
// radius over that sphere's.
std::string versor_str(const Geo& g, int sp, uint32_t n) {
  const Geo::Node& x = g.nodes[sp][n];
  const int64_t r = x.r;
  auto over = [&](int64_t q) { const int64_t c = std::gcd(r, q); return std::to_string(r / c) + "/" + std::to_string(q / c) + ")"; };
  if (x.meet) {
    std::string t;
    auto it = g.lens_of[sp].find(n);
    if (it != g.lens_of[sp].end())
      for (auto& [ax, v] : it->second) t += (t.empty() ? "" : " ") + std::string(v < 0 ? "-" : "+") + std::to_string(v < 0 ? -v : v) + " e" + std::to_string(ax);
    return "T(" + (t.empty() ? std::string("0") : t) + ")·D(" + over(g.nodes[sp][g.own(sp, x.around)].r);
  }
  const uint32_t q = g.outermost(sp, n);
  const Geo::Node& s = g.nodes[sp][q == Geo::NONE ? n : q];
  const int64_t t = q == Geo::NONE ? r : g.ball(sp, n);
  const std::string o = std::string("T(") + ((s.slot & 1) ? "-" : "+") + std::to_string(2 * t) + " e" + std::to_string(s.slot >> 1) + ")·D(";
  if (s.parent == Geo::NONE) return o + std::to_string(r) + ")";
  return o + over(g.nodes[sp][s.parent].r);
}
// The sphere an own sphere lies in, as drawn: its first container's own sphere (the lens between them is around it).
uint32_t container_of(const Geo& g, int sp, uint32_t n) {
  const uint32_t q = g.outermost(sp, n);
  return g.nodes[sp][q == Geo::NONE ? n : q].parent;
}
// The program as a circuit, for reading: its wires, the gates' geometry, the spheres and points running it built (each with
// the versor that placed it: SPHERE an own sphere, in its first container's (lens: the radius of the ball its lens lies
// in), MEET a meet sphere of the lens around an own sphere, POINT a mark; s<n> numbers a space's spheres), its gates in the circuit's order (each with what it placed when run, or what it is), and what
// running it read off the geometry.
std::string disasm(const Program& p) {
  std::string o = "; synaptic-sketch (format " + std::to_string(kVersion) + "): " + std::to_string(p.wire) + " bytes for " + std::to_string(p.t.bytes) + " bytes of text in " +
                  std::to_string(p.t.docs) + " documents, " + std::to_string(p.t.parts) + " parts, " + std::to_string(p.t.stmts) + " statements\n";
  size_t how[kHows] = {};
  for (size_t i = p.stored; i < p.facts.size(); i++) how[p.facts[i].how % kHows]++;
  o += "; " + std::to_string(p.stored) + " gates stored (" + std::to_string(p.rows) + " relations), " + std::to_string(p.facts.size() - p.stored) +
       " facts derived: " + std::to_string(how[D_GEO]) + " read off their conformal geometry, " + std::to_string(how[D_NAME]) + " kinds in the kind their name narrows, " +
       std::to_string(how[D_SOME]) + " what some of a concept does or is, " + std::to_string(how[D_SOMEO]) + " what is done to some of a concept, " +
       std::to_string(how[D_FLAT]) + " denials read off " + std::to_string(p.flats.size()) + " flats, " + std::to_string(how[D_RDEN]) + " read off " +
       std::to_string(p.rdens.size()) + " denials of relations, " + std::to_string(how[D_REV]) + " gates reversed (" + std::to_string(p.tests) + " inner products, " +
       std::to_string(p.failed) + " failed); " +
       std::to_string(p.conflicts.size()) + " negated gates contradicted; " + (p.t.cut ? "gates read were left out to fit the budget" : std::string("no gate read was left out")) + "\n";
  o += "; analyzer " + std::to_string(p.t.analyzer) + ", parts of " + std::to_string(p.t.part_size) + " bytes; digest " + hexs(p.digest) + "  previous " + hexs(p.prev) +
       (p.signer.empty() ? "" : "  signer " + hexs(p.signer)) + "\n";
  for (size_t i = 0; i < p.names.size(); i++) o += std::string(p.entity((uint32_t)i) ? "WIRE e" : "NAME n") + std::to_string(i) + " " + jquote(p.names[i]) + " " + p.type_of((uint32_t)i) + "\n";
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
  for (size_t i = 0; i < p.defs.size(); i++) o += "GEOMETRY g" + std::to_string(i) + " " + def_str(p.defs[i]) + "\n";
  // every sphere and point, and what each gate placed
  std::unordered_map<uint32_t, std::string> placed;
  for (int sp = 1; sp < SP_N; sp++) {
    const char* spn = sp == SP_PLACE ? "PLACE" : "KIND";
    const Geo& g = p.geo;
    for (uint32_t n = 0; n < g.nodes[sp].size(); n++) {
      const Geo::Node& x = g.nodes[sp][n];
      const uint32_t in = x.meet ? Geo::NONE : container_of(g, sp, n);
      o += std::string(x.meet ? "MEET " : "SPHERE ") + spn + " s" + std::to_string(n) + " e" + std::to_string(x.ent) + " radius " + std::to_string(x.r);
      if (in != Geo::NONE) o += " in s" + std::to_string(in);
      o += " " + versor_str(g, sp, n);
      if (x.meet) o += " around e" + std::to_string(x.around);
      if (!x.meet && g.outermost(sp, n) != Geo::NONE) o += " lens " + std::to_string(g.ball(sp, n));
      if (x.gate != Geo::NONE) o += " by f" + std::to_string(x.gate);
      o += "\n";
      if (x.gate == Geo::NONE) continue;
      std::string& d = placed[x.gate];
      d += d.empty() ? std::string("  ") + spn + " " : "; ";
      d += x.meet ? "meet sphere s" + std::to_string(n) + " of e" + std::to_string(x.ent) + " around e" + std::to_string(x.around)
                  : "sphere s" + std::to_string(n) + ": " + versor_str(g, sp, n) + " in e" + std::to_string(g.nodes[sp][in].ent) + "'s sphere s" + std::to_string(in) +
                        ", radius " + std::to_string(x.r);
    }
    // Where two meet spheres around the same thing cross, their rim: the circle σa∧σb, of grade 2, whose square
    // (σa·σb)² − σa²σb² is negative exactly when they cross. Its radius² is (4ρa²ρb² − q²) / 4d², q = 2σa·σb and d the
    // distance between their centres, kept as an exact fraction.
    std::map<uint32_t, std::vector<uint32_t>> around;
    for (uint32_t n = 0; n < g.nodes[sp].size(); n++)
      if (g.nodes[sp][n].meet) around[g.nodes[sp][n].around].push_back(n);
    for (auto& [e, ms] : around)
      for (size_t i = 0; i < ms.size(); i++) {
        Geo::Vec ca, cb;
        int64_t ra, rb;
        g.sphere(sp, ms[i], ca, ra);
        for (size_t j = i + 1; j < ms.size(); j++) {
          g.sphere(sp, ms[j], cb, rb);
          if (Geo::meet(ca, ra, cb, rb) != Geo::M_CROSS) continue;
          const __int128 q = Geo::ip2(ca, ra, cb, rb), d2 = (__int128)ra * ra + (__int128)rb * rb - q;
          __int128 num = (__int128)4 * ra * ra * rb * rb - q * q, den = 4 * d2, a = num, b = den;
          while (b) { const __int128 t = a % b; a = b; b = t; }
          if (a > 1) { num /= a; den /= a; }
          o += std::string("RIM ") + spn + " s" + std::to_string(ms[i]) + " s" + std::to_string(ms[j]) + " around e" + std::to_string(e) + " radius² " + dec128(num) +
               (den == 1 ? "" : "/" + dec128(den)) + "\n";
        }
      }
    for (const Geo::Mark& m : g.marks[sp]) {
      const std::string t = std::string("T(") + ((m.slot & 1) ? "-" : "+") + "1 e" + std::to_string(m.slot >> 1) + ")";
      o += std::string("POINT ") + spn + " e" + std::to_string(m.ent) + " in s" + std::to_string(m.node) + " " + t + " by f" + std::to_string(m.gate) + (m.hedged ? " hedged" : "") + "\n";
      placed[m.gate] = std::string("  ") + spn + " point: " + t + " in e" + std::to_string(g.nodes[sp][m.node].ent) + "'s sphere s" + std::to_string(m.node) +
                       (m.hedged ? " (hedged)" : "");
    }
  }
  // the space of names: each kind's sphere in the sphere of the kind its name narrows, placed by its containment by name
  for (uint32_t n = 0; n < p.ngeo.nodes[SP_KIND].size(); n++) {
    const Geo::Node& x = p.ngeo.nodes[SP_KIND][n];
    const uint32_t in = container_of(p.ngeo, SP_KIND, n);
    o += "SPHERE NAME s" + std::to_string(n) + " e" + std::to_string(x.ent) + " radius " + std::to_string(x.r) + (in != Geo::NONE ? " in s" + std::to_string(in) : "") + " " +
         versor_str(p.ngeo, SP_KIND, n) + (x.gate != Geo::NONE ? " by f" + std::to_string(x.gate) : "") + "\n";
  }
  for (size_t i = 0; i < p.facts.size(); i++) {
    const PFact& f = p.facts[i];
    if (f.derived) {
      if (f.how == D_NAME) {
        o += "HOLDS f" + std::to_string(i) + " g" + std::to_string(f.rule) + " by name";
        if (!f.via.empty()) o += " via";
        for (uint32_t g : f.via) o += " f" + std::to_string(g);
      } else {
        o += f.how == D_SOME    ? "SOME f" + std::to_string(i) + " via"
             : f.how == D_SOMEO ? "SOMEOF f" + std::to_string(i) + " via"
             : f.how == D_FLAT  ? "DENIES f" + std::to_string(i) + " g" + std::to_string(f.rule) + " via"
             : f.how == D_RDEN  ? "RDENIES f" + std::to_string(i) + " via"
             : f.how == D_REV   ? "REVERSES f" + std::to_string(i) + " via"
                                : "HOLDS f" + std::to_string(i) + " g" + std::to_string(f.rule) + " via";
        for (uint32_t g : f.via) o += " f" + std::to_string(g);
      }
      if (f.dist != kNoDist) o += " at " + dist_str(f.dist);
      o += "  | " + fact_text(p, f) + "\n";
      continue;
    }
    if (is_row(f.s)) {
      const Rl& r = f.s.r[0];
      o += "GATE f" + std::to_string(i) + " " + val_str(p.names, r.pred) + " e" + std::to_string(r.s) + " e" + std::to_string(r.o);
      const uint8_t fl = row_flags(f.s);
      if (fl & 1) o += " not";
      if (fl & 2) o += " may";
      auto v = placed.find((uint32_t)i);
      if (v != placed.end()) o += v->second;
      else if (i < p.placed.size() && p.placed[i] >= Geo::G_SAME) o += std::string("  ") + kStatus[p.placed[i] % 6];
    } else {
      o += "CIRCUIT f" + std::to_string(i) + " " + kSecs[f.s.sec & 3] + " blade";
      for (size_t k = 0; k < f.s.ents.size(); k++) o += (k ? "^e" : " e") + std::to_string(f.s.ents[k]);
      if (f.s.neg) o += "  Z";
      for (auto& r : f.s.r) o += "  CX e" + std::to_string(r.s) + "->e" + std::to_string(r.o) + " " + val_str(p.names, r.pred);
    }
    o += "  | " + render(p.names, f.s);
    for (auto& w : f.wit) o += " v" + std::to_string(w.first) + ".." + "v" + std::to_string(w.last);
    o += "\n";
  }
  // Each denial of a kind as its flat: the plane π = σS − σO of S's and O's own spheres, n + δe∞ with n = cS − cO and
  // 2δ = |cS|² − ρS² − |cO|² + ρO² (exact), how the two spheres meet (apart or touching: the plane separates them), and the
  // denials read off its two sides (in S, in O).
  static const char* const kMeet[] = {"apart", "touch", "cross", "in", "holds", "same"};
  for (const Program::Flat& fl : p.flats) {
    const Rl& rl = p.facts[fl.gate].s.r[0];
    o += "FLAT f" + std::to_string(fl.gate) + " e" + std::to_string(rl.s) + " e" + std::to_string(rl.o);
    const uint32_t os = p.geo.own(SP_KIND, rl.s), oo = p.geo.own(SP_KIND, rl.o);
    if (fl.meet < 6 && os != Geo::NONE && oo != Geo::NONE) {
      Geo::Vec a, b;
      int64_t ra = 0, rb = 0;
      p.geo.sphere(SP_KIND, os, a, ra);
      p.geo.sphere(SP_KIND, oo, b, rb);
      const __int128 two_delta = Geo::ip2(b, rb, Geo::Vec(), 0) - Geo::ip2(a, ra, Geo::Vec(), 0);  // (ρO² − |cO|²) − (ρS² − |cS|²)
      std::map<uint32_t, int64_t> n;
      for (auto& [k, v] : a) n[k] += v;
      for (auto& [k, v] : b) n[k] -= v;
      std::string nv;
      for (auto& [k, v] : n) if (v) nv += (nv.empty() ? "" : " ") + std::string(v < 0 ? "-" : "+") + std::to_string(v < 0 ? -v : v) + " e" + std::to_string(k);
      o += " KIND s" + std::to_string(os) + " s" + std::to_string(oo) + " " + kMeet[fl.meet] + " n (" + nv + ") 2δ " + dec128(two_delta);
    } else o += " no sphere";
    o += " denies " + std::to_string(fl.side[0]) + " " + std::to_string(fl.side[1]) + "  | " + render(p.names, p.facts[fl.gate].s) + "\n";
  }
  // Each denial of a relation: its two ends, the relation, and the denials read off each end (a thing in S; a place in O).
  for (const Program::RDen& d : p.rdens) {
    const Rl& rl = p.facts[d.gate].s.r[0];
    o += "RDENY f" + std::to_string(d.gate) + " " + val_str(p.names, rl.pred) + " e" + std::to_string(rl.s) + " e" + std::to_string(rl.o) + " denies " +
         std::to_string(d.side[0]) + " " + std::to_string(d.side[1]) + "  | " + render(p.names, p.facts[d.gate].s) + "\n";
  }
  for (auto& c : p.conflicts) o += "CONFLICT f" + std::to_string(c.first) + " f" + std::to_string(c.second) + "  | " + render(p.names, p.facts[c.first].s) + "  /  " + fact_text(p, p.facts[c.second]) + "\n";
  return o;
}
// ---------------------------------------------------------------- expanding a program into the reasoner's knowledge
// A statement's features as the reasoner reads them without text (Feat): its skeleton (the typed key, 48 bits), its numbers,
// whether it is negated, what it is about (its figures' attributes, units and statistics, its predicates, its budget's
// metric, and its entities' names' words: each as the hash of that word, as the reasoner hashes words it is asked about), whether it
// states a number, says it updates one, the conditions it touches and what versions what it feeds.
std::shared_ptr<const Feat> feat_of(const std::vector<std::string>& names, const St& s, uint64_t skel) {
  auto fp = std::make_shared<Feat>();
  fp->sk.key = hex16(skel).substr(0, kHashHex);
  for (auto& n : s.nums) fp->sk.nums += (fp->sk.nums.empty() ? "" : ",") + written_str(n.first, n.second);
  fp->sk.neg = s.neg != 0;  // its polarity: the meaning (not, never, no longer), not a count of negation words
  if (!s.ents.empty() || !s.r.empty()) {
    std::set<std::string> toks;
    auto tok = [&](const std::string& t) {
      if (t.empty()) return;
      toks.insert(t);
      if (t.find('_') != std::string::npos) for (auto& w : words(t)) toks.insert(w);
    };
    for (auto& q : s.q) {
      tok(val_str(names, q.about)); tok(unit_name(q.unit)); tok(val_str(names, q.stat));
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
// The prose reader's facts (FL_PROSE) are left out unless `prose`: the reasoner's records are
// the analyzer's statements.
bool prose_fact(const Program&, const PFact& f) { return (f.s.flags & FL_PROSE) != 0; }
void expand(const Program& p, KB& kb, const Refs& refs, bool prose = false) {
  // each document's versions in order, and each version's facts (a witness covers its first to last version)
  std::vector<std::vector<uint32_t>> dv(p.docs.size());
  for (uint32_t v = 0; v < p.vers.size(); v++) dv[p.vers[v].doc].push_back(v);
  for (auto& x : dv) std::sort(x.begin(), x.end(), [&](uint32_t a, uint32_t b) { return p.vers[a].seq < p.vers[b].seq; });
  std::vector<std::vector<uint32_t>> at(p.vers.size());
  for (uint32_t f = 0; f < p.stored; f++) {
    if (!prose && prose_fact(p, p.facts[f])) continue;
    for (auto& w : p.facts[f].wit) {
      const uint32_t d = p.vers[w.first].doc;
      for (uint32_t v : dv[d]) if (p.vers[v].seq >= p.vers[w.first].seq && p.vers[v].seq <= p.vers[w.last].seq && (at[v].empty() || at[v].back() != f)) at[v].push_back(f);
    }
  }
  std::vector<uint32_t> order(p.vers.size());
  for (uint32_t i = 0; i < order.size(); i++) order[i] = i;
  std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return p.vers[a].seq < p.vers[b].seq; });
  std::vector<uint64_t> skel(p.stored);
  for (uint32_t f = 0; f < p.stored; f++) skel[f] = skel_key(p.facts[f].s, [&](uint32_t r) { return p.name_key_of(r); });
  for (uint32_t v : order) {
    const PVer& ver = p.vers[v];
    KRec r;
    r.ref = refs.of(p, ver.doc);
    r.applies = ver.applies ? p.names[ver.applies - 1] : "";
    r.ctx_name = ver.ctx ? p.names[ver.ctx - 1] : "";
    r.ctx_kind = ver.kind ? vocab(ver.kind) : "";
    r.workspace = ver.ws ? p.names[ver.ws - 1] : "";
    auto& fs = at[v];
    // in the circuit's order when this version is where they were first read, else after those
    std::stable_sort(fs.begin(), fs.end(), [&](uint32_t a, uint32_t b) {
      const bool ia = p.ver_of(p.facts[a]) == v, ib = p.ver_of(p.facts[b]) == v;
      if (ia != ib) return ia;
      return a < b;
    });
    std::set<uint32_t> es;
    for (uint32_t f : fs) {
      const PFact& x = p.facts[f];
      KProv prov;  // its document; where in it, the program does not keep
      prov.source_ref = r.ref; prov.has_ref = true;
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
  const ARec typed = record_of_json(r);  // by_id's reads point into it
  record_statements(typed, n, stmts, [&](const Read& rd) { by_id[*rd.id] = rd; });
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
// replaced by what `show` gives for its identity (the statement's typed line, or, where the reader has the source, the words
// the reader reads there for that identity), escaped for the JSON string it is in.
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
// in a case's arguments as the program's typed ids, and shows each typed statement in an answer as the words the harness
// reads for its identity in the sources it holds (the program keeps nothing of where it was read).
std::string golden_store_json(const std::string& only) {
  sk::Sketch s;
  std::unordered_map<uint64_t, std::string> words;      // a typed statement's identity -> the words the harness read it from
  std::unordered_map<std::string, std::string> ids;      // the analyzer's statement id -> the program's typed id
  sk::Refs refs;
  stream::Options so;
  stream::Ingest in(sk::sketch_stream(so), [&](const stream::Part& part) {
    s.add_part(part);
    sk::words_by_identity(part, words);
    for (auto& kv : sk::typed_ids(analyze_typed(part.text, part.part_ref))) ids.insert(kv);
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
            std::to_string(p.stored) + " facts)";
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
      if (p.facts[it->second].derived) return false;
      auto w = words.find(k);
      if (w == words.end()) return false;
      out = w->second;
      return true;
    });
  };
  return golden_run(only, &on);
}

}  // namespace
