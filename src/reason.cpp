// Deterministic reasoning over analyzed records. Included by meaning.cpp (so it ships in the same wasm module); not compiled alone.
// State lives here in C++; JS only forwards `op` + tab-separated args and parses the JSON that comes back (see meaning_reason below).
// Every result carries evidence: source_ref, commit, atomic claim/edge id and provenance.
#include <functional>
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <initializer_list>
#include <map>
#include <set>
#include <memory>
#include <atomic>
#include <unordered_map>
#include <unordered_set>

#include "actor.cpp"

namespace {

// ---- the QPU space (src/qreason.cpp) ----
// Every reasoning decision below (is a pair an update or a conflict, which type of conflict, is it open, is an edge a
// retraction, did an owner change, was a claim modified, does a rule bind a statement, does the statement break the bound,
// did a branch introduce or resolve a finding) is a function of a few bits read off the two records. Each is written in .syn,
// as a kernel of src/reason.syn (compiled once, on first use, into its truth table), and called through qr::decide, which
// reads that table. The C++ *_rule functions below are the reference each kernel is checked against on every input pattern
// (tests/qreason_test.cpp); qr::native makes decide run them instead. While the reasoner runs in the QPU space (qr::table
// set), decide reads the output decoded from the
// kernel's circuit (a fixed-polarity Reed–Muller form fused into H · one diagonal pass · H), run on the fused CPU executor
// or on the GPU. Guardrail discounts and path strengths are products of factors in [0, 1]: classically multiplied; in the
// QPU space (qr::amp) read off one amplitude of a product state of Ry rotations with exact angles.
namespace qr {
enum Kernel { PAIR, CLASSIFY, STATUS, EDGE, OWNER, DELTA, GATE, BOUND, CF, NK };
const uint32_t* table[NK] = {};          // decoded outputs, by input pattern, while reasoning runs in the QPU space
bool amp = false;                        // products as amplitudes
bool recording = false;                  // diagnostics: count the candidates and the patterns they present
std::atomic<uint64_t> calls[NK];
std::atomic<uint64_t> seen[NK][64];      // patterns met, a bit each (a kernel reads at most 12 bits)
bool native = false;                     // decide runs the C++ reference (the *_rule functions) instead of the .syn kernels
// The kernels' source, built in from src/reason.syn (make writes the header), and the library compiled from it.
const char* const kReasonSyn =
#include "reason_syn.h"
    ;
const char* const kKernelNames[NK] = {"pair", "classify", "status", "edge", "owner", "delta", "gate", "bound", "cf"};
const int kKernelIn[NK] = {8, 12, 4, 4, 3, 7, 6, 11, 8}, kKernelOut[NK] = {2, 3, 2, 2, 2, 1, 1, 3, 2};  // the bits each reads and writes
struct Library {
  std::shared_ptr<const code::Module> m;
  int fn[NK];                      // each kernel's function in m (-1: missing)
  std::vector<uint32_t> tab[NK];   // its truth table, by input pattern
  const uint32_t* t[NK] = {};      // null where the kernel did not compile (decide then runs the reference)
  size_t outside[NK] = {};         // patterns outside its domain (an enum's spare code with no else), which decide 0
  struct Problem { std::string name, msg; };  // name: the declaration it is about ("" for the source's own problems)
  std::vector<Problem> problems;
  double ms = 0;                   // compiling and tabling
  bool rules = false;              // the passes' rules compiled, with the relations the engine reads (else it runs the C++ passes)
  double retraction = -1, clash = -1;  // the Judgment values judged's rows hold
};
// The library a module makes: each kernel's table, checked against the bits the reasoner gives and reads; the relations the
// passes read, checked by their fields and types; Judgment's values. src/reason.syn's own, or a program's with use reason.
Library make_library(std::shared_ptr<const code::Module> m) {
  const auto t0 = std::chrono::steady_clock::now();
  Library L;
  L.m = std::move(m);
  for (int k = 0; k < NK; k++) {
    L.fn[k] = L.m ? L.m->find_fn(kKernelNames[k]) : -1;
    const code::Fn* f = L.fn[k] >= 0 ? &L.m->fns[L.fn[k]] : nullptr;
    if (!f || !f->kernel) { L.problems.push_back({kKernelNames[k], std::string("no kernel ") + kKernelNames[k]}); continue; }
    if (!f->ok) continue;  // its own problems are told
    if (code::inputs(*L.m, *f) != kKernelIn[k] || L.m->width(f->ret) != kKernelOut[k]) {
      L.problems.push_back({kKernelNames[k], std::string("kernel ") + kKernelNames[k] + " reads " + std::to_string(code::inputs(*L.m, *f)) + " bits and writes " +
                                                 std::to_string(L.m->width(f->ret)) + "; the reasoner gives it " + std::to_string(kKernelIn[k]) + " and reads " + std::to_string(kKernelOut[k])});
      continue;
    }
    std::string err;
    if (!code::table(*L.m, L.fn[k], L.tab[k], err, &L.outside[k])) { L.problems.push_back({kKernelNames[k], err}); continue; }
    L.t[k] = L.tab[k].data();
  }
  // The passes (src/reason.cpp: judged, supersessions, stale_deps, walkable, dep_cycles) read these relations, by these fields.
  L.rules = L.m && L.m->ok();
  const std::pair<const char*, const char*> reads[] = {{"judged", "positive: int, negative: int, judgment: Judgment"}, {"walkable", "edge: int"}, {"supersession", "edge: int"},
                                                       {"stale_from", "entity: str, how: int, place: int"}, {"stale_dependency", "edge: int"},
                                                       {"cycle", "member: str, component: str"}};
  for (auto& [name, fields] : reads) {
    const int r = L.m ? L.m->find_rel(name) : -1;
    std::string have;
    if (r >= 0) {
      const code::Rel& R = L.m->rels[(size_t)r];
      for (size_t i = 0; i < R.fields.size(); i++) have += (i ? ", " : "") + R.fields[i] + ": " + L.m->name(R.types[i]);
    }
    if (have != fields) { L.rules = false; L.problems.push_back({name, std::string("the engine reads relation ") + name + "(" + fields + ")" + (r < 0 ? "" : ", not (" + have + ")")}); }
  }
  if (L.m) {
    const auto it = L.m->type_of.find("Judgment");
    if (it != L.m->type_of.end() && L.m->types[(size_t)it->second].k == code::ENUM) {
      const auto& vals = L.m->enums[(size_t)L.m->types[(size_t)it->second].ref].vals;
      for (size_t i = 0; i < vals.size(); i++) { if (vals[i] == "retraction") L.retraction = (double)i; if (vals[i] == "clash") L.clash = (double)i; }
    }
    if (L.retraction < 0 || L.clash < 0) { L.rules = false; L.problems.push_back({"Judgment", "the engine reads enum Judgment's retraction and clash"}); }
  }
  L.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  return L;
}
const char* library_text() { return kReasonSyn; }
// src/reason.syn's library, compiled once on first use.
const Library& builtin() {
  static actor::Lazy<const Library> lib;
  return lib([] {
    const SynProgram P = syn_parse(kReasonSyn);
    Library L = make_library(P.code);
    for (auto& i : P.issues) L.problems.push_back({"", "src/reason.syn:" + std::to_string(i.line) + ": " + i.msg});
    return L;
  });
}
// A program's library (syn.check of a program with use reason), in place of src/reason.syn's while its checks run: the
// decisions read its kernels' tables and the passes run its rules. Set and cleared by the engine's thread between runs.
const Library* active = nullptr;
const Library& library() { return active ? *active : builtin(); }
// A kernel's table from the .syn library (null under native, or where it did not compile).
inline const uint32_t* syn_table(Kernel k) { return native ? nullptr : library().t[k]; }
inline uint32_t decide(Kernel k, uint32_t bits, uint32_t (*truth)(uint32_t)) {
  if (recording) {
    calls[k].fetch_add(1, std::memory_order_relaxed);
    seen[k][(bits >> 6) & 63].fetch_or(1ULL << (bits & 63), std::memory_order_relaxed);
  }
  const uint32_t* t = table[k];
  if (t) return t[bits];
  const uint32_t* s = syn_table(k);
  return s ? s[bits] : truth(bits);
}
inline uint32_t bit(bool b, int i) { return (uint32_t)b << i; }
inline bool at(uint32_t x, int i) { return x >> i & 1; }
// Lanes: the QPU pipeline (src/qpipe.cpp) records the decisions of one reasoning pass, each with the input bits, the classical
// output and the two records (facts) it read, and replays them on the GPU in one batch. Off (null) except while it records.
struct Lane { Kernel k; uint32_t bits, out, aux; const void *a, *b, *c; long lo = 0, hi = 0; };  // lo, hi: a pair's shared version span (history)
actor::Log<Lane>* lanes = nullptr;  // lock-free: the kernels that reason append to it
inline void lane(Kernel k, uint32_t bits, uint32_t out, const void* a, const void* b, uint32_t aux = 0, const void* c = nullptr, long lo = 0, long hi = 0) {
  lanes->push({k, bits, out, aux, a, b, c, lo, hi});
}
}  // namespace qr
struct KB;
struct Fact;
namespace qr {
// Masks: while an engine session runs in the QPU space (src/engine.cpp), select reads two of its filters off the pipeline's
// readback instead of working them out: reachable_from (the device's breadth-first levels) and effective_confidence_below
// (the device's guardrail products against the threshold's rounding boundary). Null otherwise, and for any knowledge or
// arguments the session's plan was not built for.
struct Masks {
  virtual ~Masks() = default;
  // The entities a walk from `start` reaches, the start included; false: the plan holds no such walk.
  virtual bool reach(const KB& kb, const std::string& start, const std::string& preds, const std::string& dir, int hops, std::set<std::string>& out) = 0;
  // 1 or 0: whether the statement's effective confidence is below t; -1: not on the device (decided on the host).
  virtual int below(const KB& kb, const Fact& f, double t) = 0;
};
Masks* masks = nullptr;
// Citations by the store's meaning program (3.0): src/store.cpp sets this while a store is open. True when a circuit of main's
// program states the statement exactly (its entities, polarity, modality and first bound); json then names that circuit and
// the SHA-1 of the source part it was read from (src/qreason.cpp, cite_fact). The golden set's reasoner, which reasons over the
// demo's versions and not the store's, sets it aside while it runs.
std::function<bool(const Fact& f, std::string& json)> program_citer;
}  // namespace qr

// ---- minimal JSON reader (enough to ingest records produced by analyze_impl / read back from the git store) ----
struct J {
  char t = 'n';  // n null, s string, d number, b bool, a array, o object
  std::string s;
  double d = 0;
  std::vector<J> a;
  std::vector<std::pair<std::string, J>> o;
  const J& at(const char* k) const {
    for (auto& p : o) if (p.first == k) return p.second;
    static actor::Lazy<const J> none;
    return none([] { return J(); });
  }
};

struct Parser {
  const std::string& s;
  size_t i = 0;
  bool ok = true;  // false once the text is not well-formed JSON (what was read so far is still returned)
  explicit Parser(const std::string& str) : s(str) {}
  // One whole JSON value and nothing after it but white space.
  J all() {
    J j = val();
    ws();
    if (i < s.size()) ok = false;
    return j;
  }
  static void utf8(std::string& o, unsigned u) {
    if (u < 0x80) o += (char)u;
    else if (u < 0x800) { o += (char)(0xC0 | (u >> 6)); o += (char)(0x80 | (u & 63)); }
    else if (u < 0x10000) { o += (char)(0xE0 | (u >> 12)); o += (char)(0x80 | ((u >> 6) & 63)); o += (char)(0x80 | (u & 63)); }
    else { o += (char)(0xF0 | (u >> 18)); o += (char)(0x80 | ((u >> 12) & 63)); o += (char)(0x80 | ((u >> 6) & 63)); o += (char)(0x80 | (u & 63)); }
  }
  // Four hex digits after \u, or -1.
  long hex4() {
    if (i + 4 > s.size()) return -1;
    long u = 0;
    for (size_t k = 0; k < 4; k++) {
      char c = s[i + k];
      int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
      if (d < 0) return -1;
      u = u * 16 + d;
    }
    i += 4;
    return u;
  }
  void ws() { while (i < s.size() && isspace((unsigned char)s[i])) i++; }
  bool lit(const char* w) {
    size_t n = strlen(w);
    if (s.compare(i, n, w) != 0) return false;
    i += n;
    return true;
  }
  std::string str() {
    std::string o;
    i++;
    while (i < s.size() && s[i] != '"') {
      char c = s[i++];
      if (c != '\\') { o += c; continue; }
      if (i >= s.size()) break;
      c = s[i++];
      switch (c) {
        case 'n': o += '\n'; break;
        case 't': o += '\t'; break;
        case 'r': o += '\r'; break;
        case 'b': o += '\b'; break;
        case 'f': o += '\f'; break;
        case '"': case '\\': case '/': o += c; break;
        case 'u': {
          long u = hex4();
          if (u < 0) { ok = false; break; }
          if (u >= 0xD800 && u < 0xDC00 && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {  // a surrogate pair: one code point
            size_t at = i;
            i += 2;
            long lo = hex4();
            if (lo >= 0xDC00 && lo < 0xE000) { utf8(o, 0x10000 + (((unsigned)u - 0xD800) << 10) + ((unsigned)lo - 0xDC00)); break; }
            i = at;
          }
          utf8(o, u >= 0xD800 && u < 0xE000 ? 0xFFFD : (unsigned)u);  // a lone surrogate is no character
          break;
        }
        default: ok = false; o += c;
      }
    }
    if (i >= s.size()) ok = false;  // unterminated
    i++;
    return o;
  }
  J val() {
    J j;
    ws();
    if (i >= s.size()) { ok = false; return j; }
    if (s[i] == '{' || s[i] == '[') {
      bool obj = s[i] == '{';
      char close = obj ? '}' : ']';
      j.t = obj ? 'o' : 'a';
      i++;
      bool want = false;  // a member must come next (after a comma)
      for (;;) {
        ws();
        if (i >= s.size()) { ok = false; break; }
        if (s[i] == close) { if (want) ok = false; i++; break; }
        if ((obj ? j.o.size() : j.a.size()) && !want) {  // members are separated by commas
          if (s[i] != ',') { ok = false; break; }
          i++;
          want = true;
          continue;
        }
        want = false;
        if (obj) {
          if (s[i] != '"') { ok = false; break; }
          std::string k = str();
          ws();
          if (i < s.size() && s[i] == ':') i++;
          else ok = false;
          j.o.push_back({k, val()});
        } else j.a.push_back(val());
      }
    } else if (s[i] == '"') { j.t = 's'; j.s = str(); }
    else if (lit("true")) { j.t = 'b'; j.d = 1; }
    else if (lit("false")) { j.t = 'b'; }
    else if (lit("null")) {}
    else {
      char* e = nullptr;
      j.d = strtod(s.c_str() + i, &e);
      size_t n = (size_t)(e - (s.c_str() + i));
      if (!n) ok = false;
      i += n ? n : 1;
      j.t = 'd';
    }
    return j;
  }
};

// ---- normalization: aliases, abbreviations, negation and numbers ----
std::vector<std::string> words(const std::string& s) {
  std::vector<std::string> out;
  std::string cur;
  auto flush = [&]() {
    while (!cur.empty() && cur.back() == '\'') cur.pop_back();
    if (!cur.empty()) out.push_back(cur);
    cur.clear();
  };
  for (size_t i = 0; i < s.size(); i++) {
    unsigned char c = (unsigned char)s[i];
    bool next_digit = i + 1 < s.size() && isdigit((unsigned char)s[i + 1]);
    if (isalnum(c)) cur += (char)tolower(c);
    else if (c == '\'' && !cur.empty()) cur += '\'';
    else if (c == '.' && !cur.empty() && isdigit((unsigned char)cur.back()) && next_digit) cur += '.';
    else flush();
  }
  flush();
  return out;
}

std::string abbr(const std::string& w) {
  static actor::Lazy<const std::map<std::string, std::string>> m_;
  const std::map<std::string, std::string>& m = m_([] { return std::map<std::string, std::string>{{"svc", "service"}, {"srv", "service"}, {"db", "database"}, {"config", "configuration"}}; });
  auto it = m.find(w);
  return it == m.end() ? w : it->second;
}

// Normalized name: lower-case words, abbreviations expanded, version tokens dropped ("Checkout Svc v2.4" -> "checkout service").
std::string norm(const std::string& s) {
  std::string o;
  for (auto& w : words(s)) if (!is_version(w)) o += (o.empty() ? "" : " ") + abbr(w);
  return o;
}

bool is_neg(const std::string& w) {
  static actor::Lazy<const std::set<std::string>> n_;
  const std::set<std::string>& n = n_([] { return std::set<std::string>{"not", "never", "no", "cannot", "can't", "isn't", "aren't", "won't", "doesn't", "don't", "without"}; });
  return n.count(w) > 0;
}

// Same-wording key: negations dropped, numbers masked. nums = the masked numbers, neg = negation parity.
// The words that say which slice a statement is about are left out of the key: its scope (region, environment, client,
// population, condition, as the analyzer found them), time expressions, and "now"/"currently"; scope and time are compared on their own
// (see classify and same_slice), so "200 ms in EU" and "900 ms in US" meet as a context difference, not as strangers.
struct Skel { std::string key, nums; bool neg = false; };
// Words of a date: a year (2025), a quarter or half (q3, h1), a month before a year or a day ("may 2025", "february 12"),
// and a day or month number after a year or a month ("2025-03-01" -> 2025 03 01). Looks only at neighbours, never recurses.
bool time_token(const std::vector<std::string>& w, size_t i) {
  auto year = [](const std::string& x) {
    return x.size() == 4 && (x.compare(0, 2, "19") == 0 || x.compare(0, 2, "20") == 0) && x.find_first_not_of("0123456789") == std::string::npos;
  };
  auto small = [](const std::string& x) { return !x.empty() && x.size() <= 2 && x.find_first_not_of("0123456789") == std::string::npos; };
  const std::string& x = w[i];
  if (year(x)) return true;
  if (x.size() == 2 && ((x[0] == 'q' && x[1] >= '1' && x[1] <= '4') || (x[0] == 'h' && (x[1] == '1' || x[1] == '2')))) return true;
  if (month_of(x) && i + 1 < w.size() && (year(w[i + 1]) || small(w[i + 1]))) return true;
  if (small(x) && i > 0 && (year(w[i - 1]) || month_of(w[i - 1]) || (i > 1 && small(w[i - 1]) && year(w[i - 2])))) return true;
  return false;
}
Skel skeleton(const std::string& text, const Scope& sc = Scope()) {
  static actor::Lazy<const std::set<std::string>> filler_;
  const std::set<std::string>& filler = filler_([] { return std::set<std::string>{"now", "currently", "still", "today", "presently", "anymore"}; });
  static actor::Lazy<const std::set<std::string>> envw_;
  const std::set<std::string>& envw = envw_([] { return std::set<std::string>{"production", "prod", "staging", "preprod", "pre", "sandbox", "canary", "qa", "uat", "environment", "env"}; });
  static actor::Lazy<const std::set<std::string>> prep_;
  const std::set<std::string>& prep = prep_([] { return std::set<std::string>{"in", "on", "for", "at", "during", "across", "within", "from", "since", "until", "between", "and", "to", "of"}; });
  std::vector<std::string> w = words(text);
  std::vector<bool> drop(w.size(), false);
  auto mark = [&](const std::string& phrase) {  // every occurrence of the phrase's word sequence
    std::vector<std::string> p = words(phrase);
    if (p.empty()) return;
    for (size_t i = 0; i + p.size() <= w.size(); i++)
      if (std::equal(p.begin(), p.end(), w.begin() + i)) for (size_t j = 0; j < p.size(); j++) drop[i + j] = true;
  };
  for (const std::string* f : {&sc.region, &sc.client, &sc.pop, &sc.cond})
    for (size_t a = 0; a < f->size();) { size_t e = f->find(", ", a); if (e == std::string::npos) e = f->size(); mark(f->substr(a, e - a)); a = e + 2; }
  // Inference slices: the words that name a phase, regime or bottleneck (compared on their own, see same_regime).
  static const char* phase_words[] = {"prefill", "pre-fill", "prompt processing", "decode", "decoding", "end-to-end", "e2e", "cold start", "cold starts", "cold-start"};
  static const char* regime_words[] = {"online", "offline", "batch", "dedicated", "shared", "multi-tenant", "bursty", "burst", "bursts", "steady",
                                       "steady-state", "long-context", "long context", "long prompts", "real-time", "interactive"};
  static const char* bound_words[] = {"compute-bound", "compute bound", "memory-bound", "memory bound", "bandwidth-bound", "bandwidth bound", "network-bound"};
  if (!sc.phase.empty()) for (const char* x : phase_words) mark(x);
  if (!sc.regime.empty()) for (const char* x : regime_words) mark(x);
  if (!sc.bottleneck.empty()) for (const char* x : bound_words) mark(x);
  for (size_t i = 0; i < w.size(); i++) {
    if (time_token(w, i) || filler.count(w[i])) drop[i] = true;
    if (!sc.env.empty() && envw.count(w[i])) drop[i] = true;
  }
  for (size_t i = w.size(); i-- > 0;)  // a preposition that only introduced a dropped phrase ("in EU", "for guest users")
    if (!drop[i] && prep.count(w[i]) && i + 1 < w.size() && drop[i + 1]) drop[i] = true;
  Skel k;
  int negs = 0;
  for (size_t i = 0; i < w.size(); i++) {
    if (drop[i]) continue;
    if (is_neg(w[i])) { negs++; continue; }
    if (isdigit((unsigned char)w[i][0])) { k.key += (k.key.empty() ? "" : " ") + std::string("#"); k.nums += (k.nums.empty() ? "" : ",") + w[i]; }
    else k.key += (k.key.empty() ? "" : " ") + abbr(w[i]);
  }
  k.neg = negs % 2 == 1;
  return k;
}

// Standard predicates (see the analyzer): older spellings and query names map onto them.
std::string predicate_of(const std::string& p) {
  if (p == "deprecates" || p == "replaces") return "supersedes";
  if (p == "governs" || p == "constrained_by" || p == "limits") return "constrains";
  if (p == "relies_on" || p == "requires") return "depends_on";
  return p;
}
// Edges that put a limit on their ends: guardrails count them as constraints, impact walks them with dependencies.
bool constraint_pred(const std::string& p) { return p == "constrains" || p == "blocks"; }
// (invalidates_cache_of: a change to X reaches the cached state it invalidates; reuses_state_from: a change to the source of
// cached state reaches whoever reuses it)
const char* kImpactPreds = "depends_on,constrains,blocks,reuses_state_from,invalidates_cache_of";

// ---- knowledge base ----
// A number with a unit as the analyzer read it (schema 3): base is the value in base_unit, shared by the unit's dimension.
struct Qty { std::string text, unit, base_unit, cmp = "=", about, stat; double value = 0, base = 0; bool approx = false, delta = false; };
// Analyzer 10: a budget (cap or floor on a metric, the statistic it bounds, the margin to keep), the optimizations a statement
// names with their trade-offs, and what a quality or gain claim rests on.
struct Budget { std::string kind, metric, stat, qty; double margin = -1; };
struct Tradeoff { std::vector<std::string> opts, affects; std::string fidelity, basis, interaction; };
struct Evidence { std::string kind, name, claim; };
struct ActorRef { std::string name, role; };  // name: the canonical entity name when the actor is an entity, else as written
const long kForever = LONG_MAX;  // until: never retired (long is 32 bits in wasm32)
// A short value many statements share (a kind, status, date, source, commit, context, modality or negation): each distinct
// value is kept once, for the life of the process, and a statement holds a pointer to it (8 bytes, where a string is 32 and
// its own copy). It reads as the string it holds; two atoms are equal when they point to the same value.
// The values are interned without a lock: in insert-only tables whose slots each go once from empty to a value by
// compare-exchange. A value probes its table's slots in a fixed order from its hash and, past kProbe slots holding other
// values, goes on to the next table (twice the size, installed by compare-exchange the first time one is needed). A slot is
// never emptied, so two threads interning one value walk the same slots, find the same ones taken, and meet at one: each
// value is kept exactly once, whichever thread is first.
class Atom {
  const std::string* p_;
  struct Value { size_t h; std::string s; };
  struct Table {
    size_t cap;
    std::atomic<const Value*>* slot;
    std::atomic<Table*> next{nullptr};
    explicit Table(size_t c) : cap(c), slot(new std::atomic<const Value*>[c]) { for (size_t i = 0; i < c; i++) slot[i].store(nullptr, std::memory_order_relaxed); }
  };
  static constexpr size_t kProbe = 64;
  static inline const std::string kNone{};               // the empty value (made before main)
  static inline std::atomic<Table*> first_{nullptr};     // the first table, installed by compare-exchange on first use
  static Table* first() {
    Table* t = first_.load(std::memory_order_acquire);
    if (t) return t;
    Table* fresh = new Table((size_t)1 << 16);
    if (first_.compare_exchange_strong(t, fresh, std::memory_order_acq_rel, std::memory_order_acquire)) return fresh;
    delete[] fresh->slot;
    delete fresh;
    return t;
  }
  static const std::string* intern(const std::string& s) {
    if (s.empty()) return &kNone;
    const size_t h = std::hash<std::string>()(s);
    Value* mine = nullptr;
    for (Table* t = first();;) {
      for (size_t k = 0, i = h & (t->cap - 1); k < kProbe; k++, i = (i + 1) & (t->cap - 1)) {
        const Value* v = t->slot[i].load(std::memory_order_acquire);
        if (!v) {
          if (!mine) mine = new Value{h, s};
          if (t->slot[i].compare_exchange_strong(v, mine, std::memory_order_acq_rel, std::memory_order_acquire)) return &mine->s;
        }
        if (v->h == h && v->s == s) { delete mine; return &v->s; }  // v: the value in the slot (another thread's, if it won)
      }
      Table* n = t->next.load(std::memory_order_acquire);
      if (!n) {
        Table* fresh = new Table(t->cap * 2);
        if (t->next.compare_exchange_strong(n, fresh, std::memory_order_acq_rel, std::memory_order_acquire)) n = fresh;
        else { delete[] fresh->slot; delete fresh; }
      }
      t = n;
    }
  }
 public:
  Atom() : p_(intern(std::string())) {}
  Atom(const std::string& s) : p_(intern(s)) {}
  Atom(const char* s) : p_(intern(s)) {}
  Atom& operator=(const std::string& s) { p_ = intern(s); return *this; }
  Atom& operator=(const char* s) { p_ = intern(s); return *this; }
  operator const std::string&() const { return *p_; }
  const std::string& str() const { return *p_; }
  bool empty() const { return p_->empty(); }
  size_t size() const { return p_->size(); }
  const char* c_str() const { return p_->c_str(); }
  const char* data() const { return p_->data(); }
  char operator[](size_t i) const { return (*p_)[i]; }
  std::string::const_iterator begin() const { return p_->begin(); }
  std::string::const_iterator end() const { return p_->end(); }
  std::string substr(size_t pos = 0, size_t n = std::string::npos) const { return p_->substr(pos, n); }
  size_t find(const std::string& x, size_t pos = 0) const { return p_->find(x, pos); }
  size_t find(char c, size_t pos = 0) const { return p_->find(c, pos); }
  size_t rfind(const std::string& x, size_t pos = std::string::npos) const { return p_->rfind(x, pos); }
  int compare(const std::string& x) const { return p_->compare(x); }
  int compare(size_t pos, size_t n, const std::string& x) const { return p_->compare(pos, n, x); }
  int compare(size_t pos, size_t n, const char* x) const { return p_->compare(pos, n, x); }
  friend bool operator==(const Atom& a, const Atom& b) { return a.p_ == b.p_; }
  friend bool operator!=(const Atom& a, const Atom& b) { return a.p_ != b.p_; }
  friend bool operator<(const Atom& a, const Atom& b) { return *a.p_ < *b.p_; }
};
inline bool operator==(const Atom& a, const std::string& b) { return a.str() == b; }
inline bool operator==(const std::string& a, const Atom& b) { return a == b.str(); }
inline bool operator==(const Atom& a, const char* b) { return a.str() == b; }
inline bool operator==(const char* a, const Atom& b) { return b.str() == a; }
inline bool operator!=(const Atom& a, const std::string& b) { return a.str() != b; }
inline bool operator!=(const std::string& a, const Atom& b) { return a != b.str(); }
inline bool operator!=(const Atom& a, const char* b) { return a.str() != b; }
inline bool operator!=(const char* a, const Atom& b) { return b.str() != a; }
inline bool operator<(const Atom& a, const std::string& b) { return a.str() < b; }
inline bool operator<(const std::string& a, const Atom& b) { return a < b.str(); }
inline std::string operator+(const Atom& a, const std::string& b) { return a.str() + b; }
inline std::string operator+(const std::string& a, const Atom& b) { return a + b.str(); }
inline std::string operator+(const Atom& a, const char* b) { return a.str() + b; }
inline std::string operator+(const char* a, const Atom& b) { return a + b.str(); }
inline std::string operator+(const Atom& a, char b) { return a.str() + b; }
inline std::string operator+(char a, const Atom& b) { return a + b.str(); }
inline std::string operator+(std::string&& a, const Atom& b) { a += b.str(); return std::move(a); }
// A statement's scope, shared: most statements have none, and none is a null pointer (8 or 16 bytes, not nine strings).
class ScopeRef {
  std::shared_ptr<const Scope> p_;
 public:
  ScopeRef() = default;
  ScopeRef(const Scope& s) { *this = s; }
  ScopeRef& operator=(const Scope& s) {
    const bool none = s.time.empty() && s.region.empty() && s.env.empty() && s.pop.empty() && s.cond.empty() && s.client.empty() && s.phase.empty() &&
                      s.regime.empty() && s.bottleneck.empty();
    p_ = none ? nullptr : std::make_shared<const Scope>(s);
    return *this;
  }
  const std::shared_ptr<const Scope>& ptr() const { return p_; }  // shared (null: none), as a native image holds it
  void set_ptr(std::shared_ptr<const Scope> p) { p_ = std::move(p); }
  const Scope& get() const {
    if (p_) return *p_;
    static actor::Lazy<const Scope> none;
    return none([] { return Scope(); });
  }
  operator const Scope&() const { return get(); }
  const Scope* operator->() const { return &get(); }
  const std::string& operator->*(std::string Scope::*d) const { return get().*d; }
  const std::string& operator->*(const std::string Scope::*d) const { return get().*d; }
};
// A statement's provenance: its source's name (interned) and where in it, as the record gave them; written as the JSON it
// was read as when asked (json()), so no statement holds that text.
struct ProvRef {
  Atom ref;
  double line = 0, offset = 0, length = 0;
  bool set = false;
  std::string json() const;
};
// A statement read without its text (2.0): what the reasoner reads off its words, worked out once from the text when its record
// is made text-free (textless_record, below): its wording skeleton (the key as a hash: only compared), the words it
// is about as hashes (each word's and its abbreviation's: entity names are taken out when it is read, as they resolve then),
// whether it states a figure and whether it says it updates one, the conditions of cached state a change to it touches, and
// the word that says it versions what it feeds. Its text is then its wording token, equal exactly when the texts are.
struct Feat { Skel sk; std::vector<std::pair<std::string, std::string>> about; bool quant = false, upd = false; std::vector<std::string> touch; std::string gate; };
struct Fact {
  std::string id;
  Atom kind;
  std::string text;
  Atom status, valid_from, source, commit;
  ProvRef prov;
  Atom ctx = "default";        // the context of its source (analyzer 8; older records: default)
  Atom modality = "observed";  // schema 1 records: decided for decisions, caveat for caveats, observed otherwise
  Atom negation;               // schema 3: not, never or no_longer when the statement denies; "" asserts (older schemas: "")
  ScopeRef scope;
  double conf = 0;
  long time = 0, seq = 0;  // seq: the record version it came from (KB::seq when it was added)
  long until = kForever;   // the record version that retired it (a later version of its source)
  bool current = true;
  std::vector<std::string> ents;
  std::vector<Qty> qty;
  std::vector<ActorRef> actors;
  std::vector<std::string> standards;
  std::shared_ptr<const Budget> budget;      // null: not a budget
  std::shared_ptr<const Tradeoff> tradeoff;  // null: names no optimization
  std::shared_ptr<const Evidence> evidence;  // null: not a quality or gain claim
  Skel sk;  // wording skeleton for the conflict scan, computed on first use (the text never changes)
  bool sk_ok = false;
  std::shared_ptr<const Feat> feat;  // a statement read without its text (its record's features): null when it has its text
  std::string fr;  // its wording frame, fixed when a synaptic program compiled its version (src/synaptic.cpp); "" until then
};
// Its wording skeleton: its text's, or the one its record states (a statement read without its text).
Skel skel_of(const Fact& f) { return f.feat ? f.feat->sk : skeleton(f.text, f.scope); }
// A word as the reasoner compares it without the text: the first 16 hex digits of FNV-1a 64 of its letters.
std::string word_hash(const std::string& w) {
  uint64_t h = 1469598103934665603ULL;
  for (unsigned char c : w) h = (h ^ c) * 1099511628211ULL;
  char b[20];
  snprintf(b, sizeof b, "%016llx", (unsigned long long)h);
  return b;
}
// The width the knowledge compares hashes at: 48 bits, 12 hex digits. Format 6 writes a text-free statement's hashes (its
// wording token, skeleton and about-words) 12 digits wide, the formats before it 16; one store can hold both, so the knowledge
// compares every hash by its first 12 digits and either width reads the same.
constexpr size_t kHashHex = 12;
// A hash cut to the width the knowledge compares at.
std::string hash_cut(const std::string& h) { return h.size() > kHashHex ? h.substr(0, kHashHex) : h; }
// The same hash at either width (a and b are hashes).
bool same_hash(const std::string& a, const std::string& b) { return a.size() >= kHashHex && b.size() >= kHashHex ? a.compare(0, kHashHex, b, 0, kHashHex) == 0 : a == b; }
// A statement's text as the knowledge keys it: a text-free statement's wording token ('#' and its hash) cut to 48 bits.
std::string text_key(const Fact& f) { return f.feat && f.text.size() > kHashHex + 1 && f.text[0] == '#' ? f.text.substr(0, kHashHex + 1) : f.text; }
struct Edge {
  std::string id, subj, pred, obj, source, commit, prov;
  std::string ctx = "default";
  std::string direction = "forward", modality = "observed";
  std::string negation;  // schema 3: the relation is denied ("does not use"), never or no longer holds ("no_longer")
  double weight = 1;  // strength of the statement: 1, 0.6 hedged, 0.5 proposal or possibility (schema 1 records: 1)
  std::vector<std::string> match;  // reuses_state_from / invalidates_cache_of: the conditions the cached state holds under
  long time = 0, seq = 0, until = kForever;
  bool current = true;
  bool neg() const { return !negation.empty(); }
  mutable std::string hop[2];  // traverse hop JSON, subject->object and object->subject: formatted once (add_alias clears)
};
// A version's item: a statement, by its place in the knowledge's facts (its id, kind and text are the fact's, not copied), or
// a relation, with its id and text as they read when it was added (an alias may rename its ends later).
struct Item {
  std::string id, text;  // a relation's; empty for a statement
  Atom kind;
  long fact = -1;
};
struct Ver { std::string commit; long time; std::vector<Item> items; long seq = 0; };
// Adjacency of the current edges with some predicates, in one direction: node names and, per node, (edge index, neighbour)
// in edge order, as one flat array (CSR: node n's pairs are nbr[off[n] .. off[n+1])). Built once and reused by every traverse
// with the same predicates and direction until the KB changes.
struct Graph {
  std::unordered_map<std::string, int> id;
  std::vector<std::string> names;
  std::vector<int> off;
  std::vector<std::pair<int, int>> nbr;
  const std::pair<int, int>* begin(int n) const { return nbr.data() + off[n]; }
  const std::pair<int, int>* end(int n) const { return nbr.data() + off[n + 1]; }
};
struct Guards;
struct Scan;
struct ScanState;
struct EdgeJudgment;
struct SynPasses;
// Derived structures that hold pointers into a KB's own facts and edges. A copy of the KB (fork, merge) starts without them,
// since its pointers would be the original's; a move keeps them (the same facts and edges in memory).
struct Derived {
  std::shared_ptr<const Guards> guards;
  std::shared_ptr<const Scan> scan;       // the conflict scan of the current facts
  std::shared_ptr<ScanState> scan_state;  // its buckets, brought up to date after an ingest instead of rebuilt
  std::shared_ptr<const std::unordered_map<std::string, size_t>> current_ids;  // statement id -> its current fact
  std::shared_ptr<const EdgeJudgment> edges;  // retractions and polarity clashes among the current edges
  std::shared_ptr<const std::unordered_map<std::string, int>> mentions;  // entity -> current statements about it
  std::shared_ptr<const SynPasses> passes;  // src/reason.syn's rules on this knowledge (syn_passes): edges and statements by place
  Derived() = default;
  Derived(const Derived&) {}
  Derived& operator=(const Derived&) { guards.reset(); scan.reset(); scan_state.reset(); current_ids.reset(); edges.reset(); mentions.reset(); passes.reset(); return *this; }
  Derived(Derived&&) = default;
  Derived& operator=(Derived&&) = default;
};
// A knowledge base's instance: new for every KB made or copied (a reset, a fork), kept by a move (the same facts in memory).
// Plans and readbacks that point into a KB's facts are keyed by it, so a KB rebuilt with the same content is never mistaken
// for the one they point into.
struct Instance {
  static uint64_t next() { static std::atomic<uint64_t> n{0}; return ++n; }
  uint64_t id = next();
  Instance() = default;
  Instance(const Instance&) : id(next()) {}
  Instance(Instance&& o) noexcept : id(o.id) {}
  Instance& operator=(const Instance& o) { if (this != &o) id = next(); return *this; }
  Instance& operator=(Instance&& o) noexcept { id = o.id; return *this; }
};
struct KB {
  Instance instance;
  bool textless = false;  // its statements were read without their text (2.0): what it analyses later is made text-free too
  bool typed = false;     // expanded from a meaning program (3.0, src/sketch.cpp): what it analyses later is made typed alike
  uint8_t hash_hex = 16;  // the hash width of what it makes text-free (a hypothesis, a rule): 12 once it holds a format 6 table
  long seq = 0;  // record versions added so far: orders versions across sources, so the knowledge as of any commit can be rebuilt
  std::vector<Fact> facts;
  std::vector<Edge> edges;
  std::vector<std::pair<size_t, size_t>> diff_links;
  // Workspaces: a source's namespace ("Workspace: fineweb"; "main" when it declares none). A workspace's contexts are its own
  // ("fineweb:default"), so its entities, conflicts, rules, guardrails and aging never meet another's. `active` is the default
  // filter of audit, query, select and ask ("*": every workspace).
  std::map<std::string, std::string> ctx_ws;
  std::string active_ws = "main";  // a diff's (removed line, the line that replaces or retracts it): fact indices
  std::map<std::string, std::vector<Ver>> vers;  // source_ref -> versions, oldest first
  // Entities are named per context: canon is keyed by "<context>\x1f<normalized alias>", so a "Ledger" in a historical article
  // and a "Ledger" in engineering notes are two entities, with their own edges, guardrails and supersessions. An entity whose
  // name another context already uses is displayed with its context ("Ledger (history)").
  std::map<std::string, std::string> canon;      // context-qualified normalized alias -> canonical display name
  std::map<std::string, std::string> any;        // normalized alias -> the entity a query means (operational contexts first)
  std::map<std::string, std::string> ent_ctx;    // canonical display name -> its context
  std::map<std::string, std::string> ctx_kind;   // context -> operational | reference
  std::map<std::string, std::string> src_ctx;    // source_ref -> its context (latest version)
  std::string cur = "default";                   // the context of the record being ingested
  std::unordered_map<std::string, std::vector<size_t>> live_facts, live_edges;  // source_ref -> its current facts / edges (indices)
  std::map<std::string, std::string> types;      // canonical display name -> entity type (schema 2 records)
  std::map<std::string, std::vector<std::string>> versions;  // canonical display name -> versions seen ("v2.4")
  std::map<std::string, std::set<std::string>> typed_bases;  // normalized base ("checkout") -> typed names with it ("Checkout Service")
  std::map<std::string, Graph> graphs;           // derived: "<dir>|<pred>|..." -> adjacency; cleared by changed()
  Derived d;                                     // derived: caches that point into facts and edges; cleared by changed()
  // What add_alias reads so that it touches only what an alias changes (it did a pass over every fact and edge of the
  // context, and every alias, each time): the facts and edges by each name they hold (its context-qualified normalized key),
  // those added since their context's last pass, the keys whose canon value changed since, and canon's and any's keys by value.
  struct AliasIdx {
    size_t facts = 0, edges = 0;  // the facts and edges indexed so far
    size_t passes = 0, visited = 0;  // alias passes made, and the facts and edges they visited
    std::unordered_map<std::string, std::vector<uint32_t>> fact_at, edge_at;     // ck(ctx, norm(name)) -> facts / edges
    std::unordered_map<std::string, std::vector<uint32_t>> new_facts, new_edges;  // ctx -> indexed since its last pass
    std::unordered_map<std::string, std::unordered_set<std::string>> dirty;      // ctx -> keys changed since its last pass
    std::unordered_map<std::string, std::vector<std::string>> canon_by, any_by;  // value -> keys given it (some since changed)
  } ai;
};
// Every change to facts, edges or names goes through here, so derived structures never outlive what they were built from.
// (Copies, as fork and merge make, may keep them: they describe the same content.)
// names: entity names may have changed in facts no one listed (a bucket's conflicts read its facts' names): every bucket is
// found again. Otherwise facts and edges were added or retired, or an alias pass listed the facts it renamed (renamed_fact),
// and the conflict scan re-evaluates just the buckets they are in.
void changed(KB& kb, bool names = true) {
  kb.graphs.clear(); kb.d.guards.reset(); kb.d.scan.reset(); kb.d.current_ids.reset(); kb.d.edges.reset(); kb.d.mentions.reset(); kb.d.passes.reset();
  if (names) kb.d.scan_state.reset();
}
void retire(KB& kb, size_t i);
// The current fact with a statement id (the first, in fact order), from an index kept until the KB changes.
const Fact* current_fact(KB& kb, const std::string& id) {
  if (!kb.d.current_ids) {
    auto m = std::make_shared<std::unordered_map<std::string, size_t>>();
    for (size_t i = 0; i < kb.facts.size(); i++) if (kb.facts[i].current) m->emplace(kb.facts[i].id, i);
    kb.d.current_ids = m;
  }
  auto it = kb.d.current_ids->find(id);
  return it == kb.d.current_ids->end() ? nullptr : &kb.facts[it->second];
}
// ---- denied relations: retractions and polarity clashes ----
// A relation the analyzer read as denied ("Checkout Service does not use Redis") is never walked: no dependency, guardrail,
// ownership or supersession flows over it. Against a positive edge with the same subject, predicate and object from another
// source it is one of:
// - a retraction: the denial says the relation no longer holds ("no longer depends on") and is the newer of the two (a later
//   commit time, else a later record version): the positive edge is retracted, and is not walked either;
// - nothing: a "no longer" that is older than the positive edge (the relation was taken up again);
// - a polarity clash: otherwise ("does not use" against "uses"): a conflict of reason polarity (see scan).
struct Retraction { const Edge *older, *newer; };
struct EdgeJudgment {
  std::vector<Retraction> retractions;
  std::vector<std::pair<const Edge*, const Edge*>> clashes;  // (positive, negative), in the negative edges' order
  std::unordered_set<const Edge*> retracted;
};
std::string triple(const Edge& e) { return e.subj + "\x1f" + e.pred + "\x1f" + e.obj; }
// ---- the passes, from src/reason.syn's rules (step 10) ----
// judged, supersessions and stale_deps read the relations src/reason.syn derives (judged; supersession and stale_from;
// stale_dependency) from one run of its rules on the knowledge, kept until the knowledge changes (kb.d.passes: it names edges
// and statements by their place, so it holds no pointers); under qr::native, or if the library's rules did not compile, the C++
// passes run instead: the reference the rules are checked against (tests/synlang_test.cpp, and the native and .syn runs of
// every probe in tests/qreason_test.cpp). A kernel the rules call decides through qr::decide, as the C++ passes' calls do (the
// QPU's and the GPU's tables where they are in place). walkable and dep_cycles read walkable and cycle too (cycle: the
// components of depends, found by Tarjan's algorithm in the rules' evaluator, linear in the edges).
// The engine's input relations of a program's rules (src/syncode.cpp, input_rels) from a knowledge: each relation it holds
// (an edge, by its place), each statement (a fact, by its place) and the entities each names. need: the relations a run
// reads (null: all); a relation the program does not declare as an input is not filled. lean: a str field no rule reads is
// left 0 (not looked up in the pool), for a reader of derived relations only. An edge's and a statement's place make each row
// new, so those rows skip the set's check.
void syn_fill(code::Db& db, const KB& kb, const std::vector<char>* need = nullptr, bool lean = false) {
  const code::Module& M = db.M;
  auto wants = [&](const char* n) { const int r = M.find_rel(n); return r >= 0 && M.rels[(size_t)r].input && (!need || (*need)[(size_t)r]) ? r : -1; };
  if (const int r = wants("relation"); r >= 0) {
    std::vector<char> on = lean ? db.read(r) : std::vector<char>(M.rels[(size_t)r].fields.size(), 1);
    auto s = [&](size_t c, const std::string& v) { return on[c] ? db.str(v) : 0.0; };
    for (size_t i = 0; i < kb.edges.size(); i++) {
      const Edge& e = kb.edges[i];
      db.add(r, {(double)i, s(1, e.id), s(2, e.subj), s(3, e.pred), s(4, e.obj), s(5, e.negation), s(6, e.source), s(7, e.ctx), (double)e.time, (double)e.seq, e.current ? 1.0 : 0.0});
    }
  }
  const int st = wants("statement"), nm = wants("names");
  std::vector<char> on = st >= 0 && lean ? db.read(st) : std::vector<char>(9, 1);  // the schema's 9 fields (input_rels)
  auto s = [&](size_t c, const std::string& v) { return on[c] ? db.str(v) : 0.0; };
  if (st >= 0 || nm >= 0)
    for (size_t i = 0; i < kb.facts.size(); i++) {
      const Fact& f = kb.facts[i];
      if (st >= 0)
        db.add(st, {(double)i, s(1, f.id), s(2, f.kind.str()), s(3, f.modality.str()), s(4, f.status.str()), s(5, f.negation.str()), s(6, f.source.str()), s(7, f.ctx.str()),
                    f.current ? 1.0 : 0.0});
      if (nm >= 0) for (auto& e : f.ents) db.insert(nm, {(double)i, db.str(e)});
    }
}
using KernelRef = uint32_t (*)(uint32_t);
KernelRef kernel_ref(int k);  // a kernel's C++ reference (at the end of this file)
// A kernel the rules call decides as the C++ passes' calls do: through qr::decide, with the kernel's reference.
const code::KernelHook kSynDecide = [](int fi, uint32_t x, uint32_t& o) {
  const qr::Library& L = qr::library();
  for (int k = 0; k < qr::NK; k++)
    if (L.fn[k] == fi) { o = qr::decide((qr::Kernel)k, x, kernel_ref(k)); return true; }
  return false;
};
// The library's rules on a knowledge, run as far as the relations the engine reads need, once until the knowledge changes (or
// another library is in place: a program's, for its own checks); null under qr::native or when they cannot run. walk: the
// walkable relation by edge, as walkable reads it.
struct SynPasses { std::shared_ptr<code::Db> db; std::vector<char> walk; const qr::Library* of = nullptr; };
const SynPasses* syn_passes(KB& kb) {
  if (qr::native) return nullptr;
  const qr::Library& L = qr::library();
  if (!L.rules) return nullptr;
  if (!kb.d.passes || kb.d.passes->of != &L) {
    auto p = std::make_shared<SynPasses>();
    p->of = &L;
    p->db = std::make_shared<code::Db>(*L.m);
    code::Db& db = *p->db;
    db.kernel = &kSynDecide;
    std::vector<int> want;
    for (const char* r : {"judged", "walkable", "supersession", "stale_from", "stale_dependency", "cycle"}) want.push_back(L.m->find_rel(r));
    const std::vector<char> need = db.needed(want);
    syn_fill(db, kb, &need, true);
    if (!db.run(want)) return nullptr;
    db.keep_only(want);  // only the rows the passes read (and the strings they name)
    p->walk.assign(kb.edges.size(), 0);
    for (auto& row : db.t[(size_t)want[1]].rows) if (row[0] >= 0 && row[0] < (double)kb.edges.size()) p->walk[(size_t)row[0]] = 1;
    kb.d.passes = p;
  }
  return kb.d.passes.get();
}
const code::Rows& syn_rows(const code::Db& db, const char* rel) { return db.t[(size_t)db.M.find_rel(rel)].rows; }
// A relation and its denial (kernel EDGE): bit 0 same source, 1 the denial says "no longer", 2 the denial is the later,
// 3 they were never current together (lifecycle only). Output: 1 a retraction, 2 a clash, 0 nothing.
uint32_t edge_rule(uint32_t x) {
  using qr::at;
  if (at(x, 0) || at(x, 3)) return 0;  // one record states what it states
  if (at(x, 1)) return at(x, 2) ? 1 : 0;
  return 2;
}
EdgeJudgment judge_edges(const std::vector<const Edge*>& edges) {
  EdgeJudgment out;
  std::unordered_map<std::string, std::vector<const Edge*>> pos;
  for (const Edge* e : edges) if (!e->neg()) pos[triple(*e)].push_back(e);
  if (pos.size() == edges.size()) return out;  // nothing denied
  for (const Edge* n : edges) {
    if (!n->neg()) continue;
    auto it = pos.find(triple(*n));
    if (it == pos.end()) continue;
    for (const Edge* p : it->second) {
      const bool later = n->time != p->time ? n->time > p->time : n->seq > p->seq;
      const uint32_t o = qr::decide(qr::EDGE, qr::bit(p->source == n->source, 0) | qr::bit(n->negation == "no_longer", 1) | qr::bit(later, 2), edge_rule);
      if (o == 1) { out.retractions.push_back({p, n}); out.retracted.insert(p); }
      else if (o == 2) out.clashes.push_back({p, n});
    }
  }
  return out;
}
// The same, from src/reason.syn's judged: in the denials' order, then the relations', as judge_edges finds them.
EdgeJudgment judge_edges(const KB& kb, const code::Db& db) {
  EdgeJudgment out;
  const qr::Library& L = qr::library();
  std::vector<std::array<double, 3>> r;  // (negative, positive, judgment)
  for (auto& row : syn_rows(db, "judged")) r.push_back({row[1], row[0], row[2]});
  std::sort(r.begin(), r.end());
  for (auto& x : r) {
    const Edge *n = &kb.edges[(size_t)x[0]], *p = &kb.edges[(size_t)x[1]];
    if (x[2] == L.retraction) { out.retractions.push_back({p, n}); out.retracted.insert(p); }
    else if (x[2] == L.clash) out.clashes.push_back({p, n});
  }
  return out;
}
const EdgeJudgment& judged(KB& kb) {
  if (!kb.d.edges) {
    if (const SynPasses* p = syn_passes(kb)) kb.d.edges = std::make_shared<EdgeJudgment>(judge_edges(kb, *p->db));
    else {
      std::vector<const Edge*> cur;
      for (auto& e : kb.edges) if (e.current) cur.push_back(&e);
      kb.d.edges = std::make_shared<EdgeJudgment>(judge_edges(cur));
    }
  }
  return *kb.d.edges;
}
// How many current statements mention an entity.
int mentions(KB& kb, const std::string& ent) {
  if (!kb.d.mentions) {
    auto m = std::make_shared<std::unordered_map<std::string, int>>();
    for (auto& f : kb.facts) if (f.current) for (auto& e : f.ents) (*m)[e]++;
    kb.d.mentions = m;
  }
  auto it = kb.d.mentions->find(ent);
  return it == kb.d.mentions->end() ? 0 : it->second;
}
// Whether reasoning walks an edge: current, asserted, and not retracted by a later denial.
// A relation reasoning walks: src/reason.syn's walkable (by its place among the knowledge's edges), else the C++ reference.
bool walkable(KB& kb, const Edge& e) {
  if (const SynPasses* p = syn_passes(kb)) {
    const std::less<const Edge*> lt;
    const Edge* b = kb.edges.data();
    if (!lt(&e, b) && lt(&e, b + kb.edges.size())) return p->walk[(size_t)(&e - b)] != 0;
  }
  return e.current && !e.neg() && !judged(kb).retracted.count(&e);
}
// The relation as words: "Checkout Service uses Redis", "Legacy API no longer depends_on Ledger DB".
std::string edge_text(const Edge& e) {
  return e.subj + (e.negation.empty() ? " " : e.negation == "no_longer" ? " no longer " : e.negation == "never" ? " never " : " not ") + e.pred + " " + e.obj;
}

KB g_kb, g_fork;
bool g_has_fork = false;
KB* g_on = nullptr;  // syn.check (src/synlang.cpp): the knowledge its questions run on, outside any engine session

std::string ck(const std::string& ctx, const std::string& k) { return ctx + "\x1f" + k; }
std::string ws_of(const KB& kb, const std::string& ctx) { auto it = kb.ctx_ws.find(ctx); return it == kb.ctx_ws.end() ? "main" : it->second; }
bool in_ws(const KB& kb, const std::string& ctx) { return kb.active_ws == "*" || ws_of(kb, ctx) == kb.active_ws; }
// How an entity's context is shown after its name: "Ledger DB (fineweb)" for a workspace's default context.
std::string ctx_label(const KB& kb, const std::string& ctx) { const std::string ws = ws_of(kb, ctx); return ws != "main" && ctx == ws + ":default" ? ws : ctx; }
bool is_reference(const KB& kb, const std::string& ctx) { auto it = kb.ctx_kind.find(ctx); return it != kb.ctx_kind.end() && it->second == "reference"; }
std::string ctx_of(const KB& kb, const std::string& ent) { auto it = kb.ent_ctx.find(ent); return it == kb.ent_ctx.end() ? "default" : it->second; }
// Canonical name for a known entity, or the name itself. Read-only: queries must not register the names they ask about. A name
// several contexts use means the operational context's entity (the first registered among equals); "Ledger (history)" names
// the other.
std::string lookup(const KB& kb, const std::string& name) {
  auto exact = kb.ent_ctx.find(name);  // a name exactly as an entity is listed means that entity (in the workspace looked at)
  if (exact != kb.ent_ctx.end() && in_ws(kb, exact->second)) return name;
  if (kb.active_ws != "main" && kb.active_ws != "*") {  // a workspace looked at on its own: its entity, its operational one first
    std::string hit;
    for (auto& [ctx, ws] : kb.ctx_ws) {
      if (ws != kb.active_ws) continue;
      auto c = kb.canon.find(ck(ctx, norm(name)));
      if (c != kb.canon.end() && (hit.empty() || !is_reference(kb, ctx))) hit = c->second;
    }
    if (!hit.empty()) return hit;
  }
  if (exact != kb.ent_ctx.end()) return name;
  auto it = kb.any.find(norm(name));
  return it == kb.any.end() ? name : it->second;
}
// The entity a name means within one context, or the name itself.
std::string lookup_in(const KB& kb, const std::string& ctx, const std::string& name) {
  auto it = kb.canon.find(ck(ctx, norm(name)));
  return it == kb.canon.end() ? name : it->second;
}
// Every write to canon and any goes through these: the keys by value (a merge re-points them), and a changed key that an
// indexed fact or edge names is one its context's next alias pass revisits.
void set_canon(KB& kb, const std::string& key, const std::string& value) {
  auto it = kb.canon.find(key);
  if (it == kb.canon.end()) kb.canon.emplace(key, value);
  else if (it->second == value) return;
  else it->second = value;
  kb.ai.canon_by[value].push_back(key);
  if (kb.ai.fact_at.count(key) || kb.ai.edge_at.count(key)) kb.ai.dirty[key.substr(0, key.find('\x1f'))].insert(key);
}
void set_any(KB& kb, const std::string& key, const std::string& value) {
  kb.any[key] = value;
  kb.ai.any_by[value].push_back(key);
}
// Makes a context-qualified alias known to queries: an alias no entity has yet, or one a reference context holds and an
// operational context now uses too.
void note_any(KB& kb, const std::string& k, const std::string& name) {
  if (k.empty()) return;
  auto it = kb.any.find(k);
  if (it == kb.any.end()) set_any(kb, k, name);
  else if (it->second != name) {
    auto rank = [&](const std::string& e) { const std::string c = ctx_of(kb, e); return (ws_of(kb, c) != "main" ? 2 : 0) + (is_reference(kb, c) ? 1 : 0); };
    if (rank(name) < rank(it->second)) set_any(kb, k, name);
  }
}
void add_alias(KB& kb, const std::string& name, const std::vector<std::string>& alts);
void merged_names(KB& kb, const std::string& name, const std::vector<std::string>& merged);
void renamed_fact(KB& kb, uint32_t i);
// The base of a typed name, normalized ("Checkout Service" -> "checkout"; "" for a name without a type word).
std::string norm_base(const std::string& name) {
  std::string b = canon_base(name);
  std::replace(b.begin(), b.end(), '-', ' ');
  return b;
}
// The display name of a new entity of the current context: the name, or "name (context)" when another context's entity is
// already displayed (or known) by it.
std::string display_name(KB& kb, const std::string& name) {
  auto it = kb.any.find(norm(name));
  if (it == kb.any.end() || ctx_of(kb, it->second) == kb.cur) return name;
  return name + " (" + ctx_label(kb, kb.cur) + ")";
}
std::string new_entity(KB& kb, const std::string& k, const std::string& name) {
  const std::string d = display_name(kb, name);
  set_canon(kb, ck(kb.cur, k), d);
  if (!kb.ent_ctx.count(d)) kb.ent_ctx[d] = kb.cur;
  note_any(kb, k, d);
  note_any(kb, norm(d), d);
  return d;
}
// Like lookup, but registers an unknown name as a new canonical entity of the current context (used when ingesting records).
// A name without a type word joins the one typed entity with the same base ("checkout" -> "Checkout Service"); a new typed
// name takes in an untyped entity registered earlier under its base, if it is the only typed name with that base. Linking
// happens within the context, when it is unambiguous at the time: a second typed name with the same base later does not undo it.
std::string resolve(KB& kb, const std::string& name) {
  std::string k = norm(name);
  if (k.empty()) return name;
  auto it = kb.canon.find(ck(kb.cur, k));
  if (it != kb.canon.end()) return it->second;
  const std::string base = norm_base(name);
  if (base.empty()) {
    auto t = kb.typed_bases.find(ck(kb.cur, k));
    if (t != kb.typed_bases.end() && t->second.size() == 1) {
      const std::string d = *t->second.begin();
      note_any(kb, k, d);
      set_canon(kb, ck(kb.cur, k), d);
      return d;
    }
    return new_entity(kb, k, name);
  }
  const std::string d = new_entity(kb, k, name);
  auto& typed = kb.typed_bases[ck(kb.cur, base)];
  typed.insert(d);
  auto u = kb.canon.find(ck(kb.cur, base));
  if (typed.size() == 1 && u != kb.canon.end() && norm_base(u->second).empty() && u->second != d) add_alias(kb, d, {u->second});
  return d;
}

// ---- typed records: what the knowledge reads of a record, without JSON ----
// A record as the knowledge base reads it (KRec): its source, entities, statements (by section) and relations, each member as a
// JSON reader would give it (strings unescaped; a member the record does not have is "", 0 or false; an element of a list
// that is not an object reads as one with no members). The store's tables and the compiler's records are read into it
// straight from their columns (src/synaptic.cpp, krec_of), so loading never writes or parses JSON; a JSON record is read into
// it once (krec_of below), and every record adds to the knowledge through add_record(KB&, const KRec&).
struct KProv { std::string source_ref; bool has_ref = false; double line = 0, offset = 0, length = 0; };
struct KStmt {
  std::string id, claim, status, valid_from, modality, polarity, negation, supersedes;
  bool has_supersedes = false;
  double confidence = 0;
  KProv prov;
  Scope scope;
  std::shared_ptr<const Budget> budget;
  std::shared_ptr<const Tradeoff> tradeoff;
  std::shared_ptr<const Evidence> evidence;
  std::shared_ptr<const Feat> feat;  // a text-free statement's features (null: it has its text)
  std::vector<Qty> qty;
  struct Actor { std::string id, name, role; };
  std::vector<Actor> actors;
  std::vector<std::string> standards;
  std::vector<std::string> names;  // its entities: entity_ids when it has any, else tags
};
struct KRel {
  std::string id, subject, predicate, object, direction, modality, polarity, negation;
  KProv prov;
  double weight = 0;
  bool has_weight = false;
  std::vector<std::string> match;
};
struct KEnt { std::string id, name, type; std::vector<std::string> aliases, versions; bool obj = false; };
struct KRec {
  std::string ref, applies, ctx_name, ctx_kind, workspace;  // ctx_name, ctx_kind, workspace: "" when not a string
  std::vector<KEnt> entities;
  std::vector<KStmt> sec[4];  // removed, claims, decisions, caveats
  std::vector<KRel> rels;
};
// The parts of a typed record that are kept whole however they are read.
std::shared_ptr<const Budget> kbudget(const std::string& kind, const std::string& metric, const std::string& stat, const std::string& qty, bool has_margin, double margin) {
  auto bp = std::make_shared<Budget>();
  bp->kind = kind; bp->metric = metric; bp->stat = stat; bp->qty = qty;
  if (has_margin) bp->margin = margin;
  return bp;
}
KProv kprov_of(const J& p) {
  KProv r;
  r.has_ref = p.at("source_ref").t == 's';
  r.source_ref = p.at("source_ref").s;
  r.line = p.at("line").d; r.offset = p.at("offset").d; r.length = p.at("length").d;
  return r;
}
std::shared_ptr<const Feat> kfeat_of(const J& x) {
  auto fp = std::make_shared<Feat>();
  fp->sk.key = x.at("sk").s; fp->sk.nums = x.at("nums").s; fp->sk.neg = x.at("neg").t == 'b' && x.at("neg").d;
  fp->quant = x.at("quant").t == 'b' && x.at("quant").d; fp->upd = x.at("upd").t == 'b' && x.at("upd").d;
  for (auto& t : x.at("touch").a) if (t.t == 's') fp->touch.push_back(t.s);
  fp->gate = x.at("gate").s;
  for (auto& w : x.at("about").a) {
    if (w.t == 's') fp->about.push_back({w.s, w.s});
    else if (w.t == 'a' && w.a.size() == 2) fp->about.push_back({w.a[0].s, w.a[1].s});
  }
  return fp;
}
KStmt kstmt_of(const J& c) {
  KStmt k;
  k.id = c.at("id").s; k.claim = c.at("claim").s; k.confidence = c.at("confidence").d; k.status = c.at("status").s;
  if (c.at("features").t == 'o') k.feat = kfeat_of(c.at("features"));
  k.valid_from = c.at("valid_from").s;
  k.prov = kprov_of(c.at("provenance"));
  k.modality = c.at("modality").s;
  const J& sc = c.at("scope");
  k.scope = {sc.at("time_window").s, sc.at("region").s, sc.at("environment").s, sc.at("population").s, sc.at("condition").s, sc.at("client").s,
             sc.at("phase").s, sc.at("regime").s, sc.at("bottleneck").s};
  if (c.at("budget").t == 'o') {
    const J& b = c.at("budget");
    k.budget = kbudget(b.at("kind").s, b.at("metric").s, b.at("stat").s, b.at("quantity").s, b.at("margin_pct").t == 'd', b.at("margin_pct").d);
  }
  if (c.at("tradeoff").t == 'o') {
    const J& t = c.at("tradeoff");
    auto tp = std::make_shared<Tradeoff>();
    for (auto& x : t.at("optimizations").a) tp->opts.push_back(x.s);
    for (auto& x : t.at("affects").a) tp->affects.push_back(x.s);
    tp->fidelity = t.at("fidelity_impact").s; tp->basis = t.at("fidelity_basis").s; tp->interaction = t.at("interaction").s;
    k.tradeoff = tp;
  }
  if (c.at("evidence").t == 'o') {
    const J& x = c.at("evidence");
    k.evidence = std::make_shared<Evidence>(Evidence{x.at("kind").s, x.at("name").s, x.at("claim").s});
  }
  k.polarity = c.at("polarity").s; k.negation = c.at("negation").s;
  for (auto& x : c.at("quantities").a) {
    Qty qy;
    qy.text = x.at("text").s; qy.unit = x.at("unit").s; qy.base_unit = x.at("base_unit").s; qy.about = x.at("about").s; qy.stat = x.at("stat").s;
    if (!x.at("comparator").s.empty()) qy.cmp = x.at("comparator").s;
    qy.value = x.at("value").d; qy.base = x.at("base_value").d; qy.approx = x.at("approx").t == 'b' && x.at("approx").d; qy.delta = x.at("delta").t == 'b' && x.at("delta").d;
    k.qty.push_back(qy);
  }
  for (auto& x : c.at("actors").a) k.actors.push_back({x.at("id").s, x.at("name").s, x.at("role").s});
  for (auto& x : c.at("standards").a) k.standards.push_back(x.s);
  const J& ids = c.at("entity_ids");
  for (auto& t : ids.t == 'a' && !ids.a.empty() ? ids.a : c.at("tags").a) k.names.push_back(t.s);
  k.has_supersedes = c.at("supersedes").t == 's';
  k.supersedes = c.at("supersedes").s;
  return k;
}
// A JSON record as a typed one.
KRec krec_of(const J& r) {
  KRec k;
  const J& src = r.at("source");
  k.ref = src.at("ref").s; k.applies = src.at("applies").s;
  const J& cx = src.at("context");
  if (cx.at("name").t == 's') k.ctx_name = cx.at("name").s;
  if (cx.at("kind").t == 's') k.ctx_kind = cx.at("kind").s;
  if (src.at("workspace").t == 's') k.workspace = src.at("workspace").s;
  for (auto& e : r.at("entities").a) {
    KEnt x;
    x.obj = e.t == 'o';
    if (x.obj) {
      x.id = e.at("id").s; x.name = e.at("name").s; x.type = e.at("type").s;
      for (auto& a : e.at("aliases").a) x.aliases.push_back(a.s);
      for (auto& v : e.at("versions").a) x.versions.push_back(v.s);
    }
    k.entities.push_back(std::move(x));
  }
  static const char* const secs[4] = {"removed", "claims", "decisions", "caveats"};
  for (int i = 0; i < 4; i++) for (auto& c : r.at(secs[i]).a) k.sec[i].push_back(kstmt_of(c));
  for (auto& x : r.at("relationships").a) {
    KRel e;
    e.id = x.at("id").s; e.subject = x.at("subject").s; e.predicate = x.at("predicate").s; e.object = x.at("object").s;
    e.prov = kprov_of(x.at("provenance"));
    e.has_weight = x.at("weight").t == 'd'; e.weight = x.at("weight").d;
    e.direction = x.at("direction").s; e.modality = x.at("modality").s; e.polarity = x.at("polarity").s; e.negation = x.at("negation").s;
    for (auto& m : x.at("match").a) e.match.push_back(m.s);
    k.rels.push_back(std::move(e));
  }
  return k;
}

// Registers a schema 2 record's entities: each alias names the entity's canonical display name (unless the alias already names
// another entity of the context), and the entity's type and versions are kept.
void add_entities(KB& kb, const KRec& r) {
  for (auto& e : r.entities) {
    if (!e.obj) continue;  // schema 1: entity names only, registered through tags
    const std::string name = resolve(kb, e.name);
    for (auto& a : e.aliases) {
      std::string k = norm(a);
      if (k.empty()) continue;
      auto it = kb.canon.find(ck(kb.cur, k));
      if (it == kb.canon.end()) { set_canon(kb, ck(kb.cur, k), name); note_any(kb, k, name); }
      else if (it->second != name && norm_base(it->second).empty() && !norm_base(name).empty() && norm(it->second) == k) add_alias(kb, name, {it->second});
    }
    const std::string& type = e.type;
    if (!type.empty() && type != "unknown" && !kb.types.count(name)) kb.types[name] = type;
    for (auto& v : e.versions) {
      auto& vs = kb.versions[name];
      if (std::find(vs.begin(), vs.end(), v) == vs.end()) vs.push_back(v);
    }
  }
}

// Tests: every alias pass made over the whole context and every alias, as add_alias did before it was indexed (the reference
// the indexed pass must match).
bool alias_full_pass = false;
// Makes alts names of `name`, within name's context: statements and relations of that context that named them now name it.
void add_alias(KB& kb, const std::string& name_arg, const std::vector<std::string>& alts) {
  const std::string name = kb.ent_ctx.count(name_arg) ? name_arg : lookup(kb, name_arg);
  const std::string ctx = kb.ent_ctx.count(name) ? kb.ent_ctx[name] : kb.cur;
  if (!kb.ent_ctx.count(name)) kb.ent_ctx[name] = ctx;
  std::vector<std::string> merged;  // display names of the context's entities that become this one
  for (auto& a : alts) {
    if (a.empty()) continue;
    auto d = kb.ent_ctx.find(a);
    if (d != kb.ent_ctx.end() && d->second == ctx) { if (a != name) merged.push_back(a); continue; }
    auto it = kb.canon.find(ck(ctx, norm(a)));
    if (it != kb.canon.end() && it->second != name) merged.push_back(it->second);
  }
  set_canon(kb, ck(ctx, norm(name)), name);
  note_any(kb, norm(name), name);
  for (auto& a : alts) if (!a.empty()) { set_canon(kb, ck(ctx, norm(a)), name); note_any(kb, norm(a), name); }
  KB::AliasIdx& ai = kb.ai;
  if (alias_full_pass) {
    for (auto& m : merged) {
      for (auto& kv : kb.canon) if (kv.second == m && kv.first.compare(0, ctx.size() + 1, ctx + "\x1f") == 0) kv.second = name;
      for (auto& kv : kb.any) if (kv.second == m) kv.second = name;
    }
    auto fix = [&](std::string& e) { auto it = kb.canon.find(ck(ctx, norm(e))); if (it != kb.canon.end()) e = it->second; };
    for (auto& f : kb.facts) {
      if (f.ctx != ctx) continue;
      for (auto& e : f.ents) fix(e);
      std::vector<std::string> u; for (auto& e : f.ents) if (std::find(u.begin(), u.end(), e) == u.end()) u.push_back(e); f.ents = u;
      for (auto& a : f.actors) if (kb.ent_ctx.count(a.name)) fix(a.name);
    }
    for (auto& e : kb.edges) if (e.ctx == ctx) { fix(e.subj); fix(e.obj); e.hop[0].clear(); e.hop[1].clear(); }
    kb.d.scan_state.reset();  // this pass does not say which facts it renamed: every bucket is found again
    merged_names(kb, name, merged);
    return;
  }
  for (auto& m : merged) {  // every alias of a merged entity now names this one (its keys by value: some since changed)
    auto cb = ai.canon_by.find(m);
    if (cb != ai.canon_by.end()) {
      std::vector<std::string> keys = std::move(cb->second), other;
      ai.canon_by.erase(cb);
      for (auto& k : keys) {
        auto it = kb.canon.find(k);
        if (it == kb.canon.end() || it->second != m) continue;
        if (k.compare(0, ctx.size() + 1, ctx + "\x1f") == 0) set_canon(kb, k, name);
        else other.push_back(k);  // another context's: still m
      }
      if (!other.empty()) { auto& v = ai.canon_by[m]; v.insert(v.end(), other.begin(), other.end()); }
    }
    auto ab = ai.any_by.find(m);
    if (ab != ai.any_by.end()) {
      std::vector<std::string> keys = std::move(ab->second);
      ai.any_by.erase(ab);
      for (auto& k : keys) {
        auto it = kb.any.find(k);
        if (it != kb.any.end() && it->second == m) set_any(kb, k, name);
      }
    }
  }
  // Statements and relations of the context that named an alias now name the entity. Only those that can change are
  // visited: the ones added since the context's last pass, and the ones naming a key whose canon value changed since (every
  // other one names what canon maps its names to already, or what it cannot map: a full pass would leave it as it is).
  for (; ai.facts < kb.facts.size(); ai.facts++) {
    const Fact& f = kb.facts[ai.facts];
    for (auto& e : f.ents) ai.fact_at[ck(f.ctx, norm(e))].push_back((uint32_t)ai.facts);
    for (auto& a : f.actors) ai.fact_at[ck(f.ctx, norm(a.name))].push_back((uint32_t)ai.facts);
    ai.new_facts[f.ctx].push_back((uint32_t)ai.facts);
  }
  for (; ai.edges < kb.edges.size(); ai.edges++) {
    const Edge& e = kb.edges[ai.edges];
    ai.edge_at[ck(e.ctx, norm(e.subj))].push_back((uint32_t)ai.edges);
    ai.edge_at[ck(e.ctx, norm(e.obj))].push_back((uint32_t)ai.edges);
    ai.new_edges[e.ctx].push_back((uint32_t)ai.edges);
  }
  std::vector<uint32_t> fv, ev;
  auto take = [&](std::unordered_map<std::string, std::vector<uint32_t>>& m, std::vector<uint32_t>& out) {
    auto it = m.find(ctx);
    if (it == m.end()) return;
    out.insert(out.end(), it->second.begin(), it->second.end());
    m.erase(it);
  };
  take(ai.new_facts, fv);
  take(ai.new_edges, ev);
  auto dk = ai.dirty.find(ctx);
  if (dk != ai.dirty.end()) {
    for (auto& k : dk->second) {
      auto a = ai.fact_at.find(k);
      if (a != ai.fact_at.end()) fv.insert(fv.end(), a->second.begin(), a->second.end());
      auto b = ai.edge_at.find(k);
      if (b != ai.edge_at.end()) ev.insert(ev.end(), b->second.begin(), b->second.end());
    }
    ai.dirty.erase(dk);
  }
  for (auto* v : {&fv, &ev}) { std::sort(v->begin(), v->end()); v->erase(std::unique(v->begin(), v->end()), v->end()); }
  ai.passes++;
  ai.visited += fv.size() + ev.size();
  // A name made what canon maps it to (a new name is indexed); a name canon maps elsewhere after the pass (a chain, or an
  // actor that is no entity) keeps its key for the next pass, which a full pass would change.
  std::unordered_set<std::string> again;
  auto fix = [&](std::string& e, bool apply, uint32_t i, bool fact) {
    const std::string k = ck(ctx, norm(e));
    auto it = kb.canon.find(k);
    if (it == kb.canon.end() || it->second == e) return;
    if (!apply) { again.insert(k); return; }
    e = it->second;
    if (fact) renamed_fact(kb, i);
    const std::string k2 = ck(ctx, norm(e));
    (fact ? ai.fact_at : ai.edge_at)[k2].push_back(i);
    auto n = kb.canon.find(k2);
    if (n != kb.canon.end() && n->second != e) again.insert(k2);
  };
  for (uint32_t i : fv) {
    Fact& f = kb.facts[i];
    for (auto& e : f.ents) fix(e, true, i, true);
    std::vector<std::string> u; for (auto& e : f.ents) if (std::find(u.begin(), u.end(), e) == u.end()) u.push_back(e); f.ents = u;
    for (auto& a : f.actors) fix(a.name, kb.ent_ctx.count(a.name) > 0, i, true);
  }
  for (uint32_t i : ev) { Edge& e = kb.edges[i]; fix(e.subj, true, i, false); fix(e.obj, true, i, false); e.hop[0].clear(); e.hop[1].clear(); }
  if (!again.empty()) ai.dirty[ctx].insert(again.begin(), again.end());
  merged_names(kb, name, merged);
}
// A merged name's type and versions move to the canonical name, and it is no entity of its own.
void merged_names(KB& kb, const std::string& name, const std::vector<std::string>& merged) {
  for (auto& a : merged) {
    if (a == name) continue;
    auto t = kb.types.find(a);
    if (t != kb.types.end()) { if (!kb.types.count(name)) kb.types[name] = t->second; kb.types.erase(t); }
    auto v = kb.versions.find(a);
    if (v != kb.versions.end()) { for (auto& x : v->second) { auto& vs = kb.versions[name]; if (std::find(vs.begin(), vs.end(), x) == vs.end()) vs.push_back(x); } kb.versions.erase(v); }
    kb.ent_ctx.erase(a);
  }
  changed(kb, false);  // a bucket's conflicts read only its facts' names: the passes list the facts they renamed (renamed_fact)
}

std::string q(const std::string& s) { return "\"" + esc(s) + "\""; }
std::string arr(const std::vector<std::string>& v) {
  std::string o = "[";
  for (size_t i = 0; i < v.size(); i++) o += (i ? "," : "") + v[i];
  return o + "]";
}
// Integers (unix times, offsets, line numbers) print exactly; %g alone would turn 1733400000 into 1.7334e+09.
std::string num(double d) {
  char b[32];
  if (std::isfinite(d) && d == std::floor(d) && std::fabs(d) < 9007199254740992.0) snprintf(b, sizeof b, "%.0f", d);
  else snprintf(b, sizeof b, "%g", d);
  return b;
}

std::string prov_json(const J& p, const std::string& ref) {
  return "{\"source_ref\":" + q(p.at("source_ref").t == 's' ? p.at("source_ref").s : ref) + ",\"line\":" + num(p.at("line").d) +
         ",\"offset\":" + num(p.at("offset").d) + ",\"length\":" + num(p.at("length").d) + "}";
}
std::string ProvRef::json() const {
  if (!set) return "";
  return "{\"source_ref\":" + q(ref) + ",\"line\":" + num(line) + ",\"offset\":" + num(offset) + ",\"length\":" + num(length) + "}";
}

std::string prov_json(const KProv& p, const std::string& ref) {
  return "{\"source_ref\":" + q(p.has_ref ? p.source_ref : ref) + ",\"line\":" + num(p.line) + ",\"offset\":" + num(p.offset) + ",\"length\":" + num(p.length) + "}";
}
ProvRef prov_of(const KProv& p, const std::string& ref) {
  ProvRef r;
  r.ref = p.has_ref ? p.source_ref : ref;
  r.line = p.line; r.offset = p.offset; r.length = p.length;
  r.set = true;
  return r;
}
void add_record(KB& kb, const KRec& r, const std::string& commit, long time) {
  const std::string& ref = r.ref;
  const std::string& applies = r.applies;
  kb.cur = !r.ctx_name.empty() ? r.ctx_name : "default";  // analyzer 8; older records belong to the default context
  const std::string ws = !r.workspace.empty() ? r.workspace : "main";
  if (ws != "main") { kb.cur = ws + ":" + kb.cur; kb.ctx_ws[kb.cur] = ws; }
  const std::string kind = !r.ctx_kind.empty() ? r.ctx_kind : "operational";
  if (!kb.ctx_kind.count(kb.cur) || kind == "operational") kb.ctx_kind[kb.cur] = kind;  // any operational source makes it operational
  kb.src_ctx[ref] = kb.cur;
  // The source's previous version retires (from the per-source index: a new version does not scan the whole KB).
  auto& lf = kb.live_facts[ref];
  auto& le = kb.live_edges[ref];
  for (size_t i : lf) if (kb.facts[i].current) retire(kb, i);
  for (size_t i : le) if (kb.edges[i].current) { kb.edges[i].current = false; kb.edges[i].until = kb.seq + 1; }
  lf.clear(); le.clear();
  Ver v{commit, time, {}, ++kb.seq};
  add_entities(kb, r);
  std::map<std::string, std::string> id_names;  // schema 2: entity id -> its display name in this record
  for (auto& e : r.entities) if (e.obj) id_names[e.id] = e.name;
  static const char* const kinds[4] = {"claim", "claim", "decision", "caveat"};
  std::unordered_map<std::string, size_t> removed_at;  // a diff's removed lines: id -> its fact (never current)
  // Room for the record's statements, grown by a quarter at a time rather than doubled: a Fact is large, and a doubled array
  // of a large knowledge base is mostly empty.
  size_t adding = 0;
  for (auto& sec : r.sec) adding += sec.size();
  if (kb.facts.size() + adding > kb.facts.capacity()) kb.facts.reserve(std::max(kb.facts.size() + adding, kb.facts.capacity() + kb.facts.capacity() / 4 + 64));
  for (int pass = 0; pass < 4; pass++) {  // what a diff removed, then claims, decisions and caveats
    for (auto& c : r.sec[pass]) {
      Fact f;
      f.id = c.id; f.kind = kinds[pass]; f.text = c.claim; f.conf = c.confidence; f.status = c.status;
      if (c.feat) {  // a text-free record (2.0): the claim is its wording token, its features say the rest
        f.sk = c.feat->sk; f.sk_ok = true;
        f.feat = c.feat;
        kb.textless = true;
        if (c.feat->sk.key.size() == kHashHex) kb.hash_hex = (uint8_t)kHashHex;  // a format 6 table: what it meets is made text-free alike
      }
      f.valid_from = c.valid_from.empty() ? applies : c.valid_from;
      f.source = ref; f.ctx = kb.cur; f.commit = commit; f.time = time; f.seq = kb.seq; f.prov = prov_of(c.prov, ref);
      f.modality = !c.modality.empty() ? c.modality : f.kind == "decision" ? "decided" : f.kind == "caveat" ? "caveat" : "observed";
      f.scope = c.scope;
      f.budget = c.budget;
      f.tradeoff = c.tradeoff;
      f.evidence = c.evidence;
      // Schema 3: polarity, quantities, actors and standards (absent in older records: asserted, none).
      if (c.polarity == "negative") f.negation = c.negation.empty() ? "not" : c.negation;
      f.qty = c.qty;
      for (auto& x : c.actors) {
        auto nm = id_names.find(x.id);
        f.actors.push_back({nm != id_names.end() ? resolve(kb, nm->second) : lookup_in(kb, kb.cur, x.name), x.role});
      }
      f.standards = c.standards;
      // Schema 2: every entity of the statement, by id (named as the record names it); schema 1: the display names in tags.
      for (auto& t : c.names) {
        auto nm = id_names.find(t);
        std::string e = resolve(kb, nm != id_names.end() ? nm->second : t);
        if (std::find(f.ents.begin(), f.ents.end(), e) == f.ents.end()) f.ents.push_back(e);
      }
      if (!pass) {  // what the diff removed: kept as history (the value it had), retired from the moment it is added
        f.current = false; f.until = f.seq; f.status = "removed";
        removed_at[f.id] = kb.facts.size();
        kb.facts.push_back(std::move(f));
        continue;
      }
      if (c.has_supersedes) {
        auto it = removed_at.find(c.supersedes);
        if (it != removed_at.end()) kb.diff_links.push_back({it->second, kb.facts.size()});
      }
      v.items.push_back({"", "", f.kind, (long)kb.facts.size()});
      lf.push_back(kb.facts.size());
      kb.facts.push_back(std::move(f));
    }
  }
  for (auto& x : r.rels) {
    Edge e;
    e.id = x.id; e.subj = resolve(kb, x.subject); e.pred = predicate_of(x.predicate); e.obj = resolve(kb, x.object);
    e.source = ref; e.ctx = kb.cur; e.commit = commit; e.time = time; e.seq = kb.seq; e.prov = prov_json(x.prov, ref);
    if (x.has_weight) e.weight = x.weight;
    if (!x.direction.empty()) e.direction = x.direction;
    if (!x.modality.empty()) e.modality = x.modality;
    if (x.polarity == "negative") e.negation = x.negation.empty() ? "not" : x.negation;
    e.match = x.match;
    v.items.push_back({e.id, e.subj + (e.neg() ? " not " : " ") + e.pred + " " + e.obj, "relationship"});
    le.push_back(kb.edges.size());
    kb.edges.push_back(std::move(e));
  }
  kb.vers[ref].push_back(v);
  kb.cur = "default";
  changed(kb, false);
}
// A JSON record (as analyze_impl writes it, or as a caller gives it): read into a typed record once.
void add_record(KB& kb, const J& r, const std::string& commit, long time) { add_record(kb, krec_of(r), commit, time); }

// ---- JSON views ----
std::string ev(const std::string& id, const std::string& src, const std::string& commit, const std::string& prov) {
  return "{\"id\":" + q(id) + ",\"source_ref\":" + q(src) + ",\"commit\":" + q(commit) + ",\"provenance\":" + prov + "}";
}
std::string ev(const Fact& f) { return ev(f.id, f.source, f.commit, f.prov.json()); }
std::string ev(const Edge& e) { return ev(e.id, e.source, e.commit, e.prov); }
std::string strs(const std::vector<std::string>& v) {
  std::vector<std::string> o;
  for (auto& s : v) o.push_back(q(s));
  return arr(o);
}
std::string qty_json(const Qty& x) {
  return "{\"text\":" + q(x.text) + ",\"value\":" + num(x.value) + ",\"unit\":" + q(x.unit) + ",\"comparator\":" + q(x.cmp) + ",\"base_value\":" + num(x.base) +
         ",\"base_unit\":" + q(x.base_unit) + (x.about.empty() ? "" : ",\"about\":" + q(x.about)) + (x.stat.empty() ? "" : ",\"stat\":" + q(x.stat)) + (x.approx ? ",\"approx\":true" : "") + (x.delta ? ",\"delta\":true" : "") + "}";
}
// Polarity always; quantities, actors and standards when the statement has them (schema 3).
std::string extras_json(const Fact& f) {
  std::string o = ",\"polarity\":" + std::string(f.negation.empty() ? "\"positive\"" : "\"negative\",\"negation\":" + q(f.negation));
  if (!f.qty.empty()) { std::vector<std::string> v; for (auto& x : f.qty) v.push_back(qty_json(x)); o += ",\"quantities\":" + arr(v); }
  if (!f.actors.empty()) { std::vector<std::string> v; for (auto& a : f.actors) v.push_back("{\"name\":" + q(a.name) + ",\"role\":" + q(a.role) + "}"); o += ",\"actors\":" + arr(v); }
  if (!f.standards.empty()) o += ",\"standards\":" + strs(f.standards);
  if (f.budget) {
    const Budget& b = *f.budget;
    o += ",\"budget\":{\"kind\":" + q(b.kind) + ",\"metric\":" + q(b.metric) + (b.stat.empty() ? "" : ",\"stat\":" + q(b.stat)) +
         (b.margin >= 0 ? ",\"margin_pct\":" + num(b.margin) : "") + ",\"quantity\":" + q(b.qty) + "}";
  }
  if (f.tradeoff) {
    const Tradeoff& t = *f.tradeoff;
    o += ",\"tradeoff\":{\"optimizations\":" + strs(t.opts) + ",\"fidelity_impact\":" + q(t.fidelity) + ",\"fidelity_basis\":" + q(t.basis) +
         ",\"affects\":" + strs(t.affects) + (t.interaction.empty() ? "" : ",\"interaction\":" + q(t.interaction)) + "}";
  }
  if (f.evidence) o += ",\"evidence\":{\"kind\":" + q(f.evidence->kind) + (f.evidence->name.empty() ? "" : ",\"name\":" + q(f.evidence->name)) + ",\"claim\":" + q(f.evidence->claim) + "}";
  return o;
}
std::string js(const Fact& f) {
  return "{\"id\":" + q(f.id) + ",\"kind\":" + q(f.kind) + ",\"text\":" + q(f.text) + ",\"confidence\":" + num(f.conf) + ",\"status\":" + q(f.status) +
         ",\"modality\":" + q(f.modality) + extras_json(f) + ",\"scope\":" + scope_json(f.scope) +
         ",\"entities\":" + strs(f.ents) + ",\"context\":" + q(f.ctx) + ",\"source_ref\":" + q(f.source) + ",\"commit\":" + q(f.commit) + ",\"time\":" + num((double)f.time) +
         ",\"provenance\":" + f.prov.json() + "}";
}
std::string polarity_json(const Edge& e) { return ",\"polarity\":" + std::string(e.neg() ? "\"negative\",\"negation\":" + q(e.negation) : "\"positive\""); }
std::string js(const Edge& e) {
  return "{\"id\":" + q(e.id) + ",\"subject\":" + q(e.subj) + ",\"predicate\":" + q(e.pred) + ",\"object\":" + q(e.obj) + ",\"weight\":" + num(e.weight) +
         ",\"modality\":" + q(e.modality) + polarity_json(e) + (e.match.empty() ? "" : ",\"match\":" + strs(e.match)) + ",\"context\":" + q(e.ctx) + ",\"source_ref\":" + q(e.source) +
         ",\"commit\":" + q(e.commit) + ",\"time\":" + num((double)e.time) + ",\"provenance\":" + e.prov + "}";
}
template <class T> std::string js_all(const std::vector<const T*>& v) {
  std::vector<std::string> o;
  for (auto p : v) o.push_back(js(*p));
  return arr(o);
}

// ---- reasoning primitives ----
struct Sel { std::vector<const Fact*> facts; std::vector<const Edge*> edges; };
bool has_ent(const Fact& f, const std::string& e) { return std::find(f.ents.begin(), f.ents.end(), e) != f.ents.end(); }

struct QueryArgs { std::string entity, kind, pred, commit, from, to; bool history = false; };
Sel query(KB& kb, const QueryArgs& a) {
  Sel s;
  std::string e = a.entity.empty() ? "" : lookup(kb, a.entity);
  auto keep = [&](bool cur, const std::string& commit, long t) {
    return (a.history || cur) && (a.commit.empty() || commit == a.commit) && (a.from.empty() || t >= atol(a.from.c_str())) &&
           (a.to.empty() || t <= atol(a.to.c_str()));
  };
  if (a.pred.empty())
    for (auto& f : kb.facts) if (keep(f.current, f.commit, f.time) && in_ws(kb, f.ctx) && (a.kind.empty() || f.kind == a.kind) && (e.empty() || has_ent(f, e))) s.facts.push_back(&f);
  if (a.kind.empty() || !a.pred.empty())
    for (auto& x : kb.edges)
      if (keep(x.current, x.commit, x.time) && in_ws(kb, x.ctx) && (a.pred.empty() || x.pred == predicate_of(a.pred)) && (e.empty() || x.subj == e || x.obj == e)) s.edges.push_back(&x);
  return s;
}

// Op timers for the page's performance diagnostics.
struct OpStat { uint64_t calls = 0, ns = 0, msgs = 0, launches = 0; };  // msgs: helper actors scheduled
std::map<std::string, OpStat>& opstats() {
  static actor::Lazy<std::map<std::string, OpStat>> m;
  return m([] { return std::map<std::string, OpStat>(); });
}
struct Timer {
  const char* name;
  std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
  uint64_t sent0 = actor::stats().sent.load(), launches0 = actor::stats().launches.load();
  explicit Timer(const char* n) : name(n) {}
  ~Timer() {
    if (actor::in_kernel()) return;  // op timings are kept by the caller's thread only (the map is not shared)
    auto& o = opstats()[name];
    o.calls++;
    o.ns += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
    o.msgs += actor::stats().sent.load() - sent0;
    o.launches += actor::stats().launches.load() - launches0;
  }
};

// ---- time: slices, dates and ages ----
// Days since 1970-01-01 (proleptic Gregorian), and back.
long days_from_civil(long y, unsigned m, unsigned d) {
  y -= m <= 2;
  const long era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400), doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (long)doe - 719468;
}
std::string civil_from_days(long z) {
  z += 719468;
  const long era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = (unsigned)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
  char b[48];  // room for any long year, so the compiler can prove no truncation
  snprintf(b, sizeof b, "%04ld-%02u-%02u", (long)yoe + era * 400 + (m <= 2), m, d);
  return b;
}
// Start of a date or period as days: 2025, 2025-03, 2025-03-01, 2025-Q3, 2025-H2, or a range's start ("2024-03.."). -1 if none.
long day_of(const std::string& t) {
  std::string s = t.substr(0, t.find(".."));
  if (s.size() < 4 || !isdigit((unsigned char)s[0]) || !isdigit((unsigned char)s[1]) || !isdigit((unsigned char)s[2]) || !isdigit((unsigned char)s[3])) return -1;
  long y = atol(s.substr(0, 4).c_str());
  unsigned m = 1, d = 1;
  if (s.size() >= 7 && s[4] == '-') {
    if (s[5] == 'Q' && s[6] >= '1' && s[6] <= '4') m = 1 + 3 * (s[6] - '1');
    else if (s[5] == 'H' && (s[6] == '1' || s[6] == '2')) m = s[6] == '1' ? 1 : 7;
    else if (isdigit((unsigned char)s[5]) && isdigit((unsigned char)s[6])) m = (unsigned)atoi(s.substr(5, 2).c_str());
    if (s.size() >= 10 && s[7] == '-' && isdigit((unsigned char)s[8]) && isdigit((unsigned char)s[9])) d = (unsigned)atoi(s.substr(8, 2).c_str());
  }
  if (m < 1 || m > 12 || d < 1 || d > 31) return -1;
  return days_from_civil(y, m, d);
}
// The time slice a statement speaks about: its scope's time_window when it states one, else the year of its record's date
// (document dates are coarse context, so two documents from the same year speak about the same slice).
std::string slice(const Fact& f) { return !f.scope->time.empty() ? f.scope->time : f.valid_from.substr(0, 4); }
// Same slice when either is unknown or one contains the other (2025 contains 2025-Q3 and 2025-03).
bool same_slice(const std::string& a, const std::string& b) {
  auto start = [](const std::string& x) { return x.substr(0, x.find("..")); };
  const std::string x = start(a), y = start(b);
  return x.empty() || y.empty() || x.rfind(y, 0) == 0 || y.rfind(x, 0) == 0;
}
// "Latency is now 450 ms", "Owner changed to Team B": the statement says it updates an earlier value.
bool update_words(const std::string& text) {
  const std::string t = " " + lower(text) + " ";
  for (const char* w : {" now ", " no longer ", " changed to ", " updated to ", " increased to ", " decreased to ", " dropped to ", " rose to ",
                        " raised to ", " lowered to ", " as of ", " currently ", " anymore "})
    if (t.find(w) != std::string::npos) return true;
  return false;
}
bool says_update(const Fact& f) { return f.feat ? f.feat->upd : update_words(f.text); }
// Statements that assert how things are (observed, decided). Proposals, possibilities and rules do not contradict an observation.
bool assertive(const Fact& f) { return f.modality == "observed" || f.modality == "decided"; }
// b is newer than a: a later slice, else a later commit time, else later in the knowledge base.
bool newer(const Fact& a, const Fact& b) {
  const long da = day_of(slice(a)), db = day_of(slice(b));
  if (da >= 0 && db >= 0 && da != db) return db > da;
  // Then the date the source says it applies from: a note dated February is older than one dated April, whenever each was
  // committed (a later edit of the February note does not make its figures newer).
  const long va = day_of(a.valid_from), vb = day_of(b.valid_from);
  if (va >= 0 && vb >= 0 && va != vb) return vb > va;
  if (a.time != b.time) return b.time > a.time;
  return &b > &a;
}

// ---- conflicts and hard overrides: one scan ----
// Two current statements whose wording differs only in numbers or negation ("Latency of X is 200 ms" / "... 450 ms"), about a
// shared entity, are one of three things:
// - an update (hard override): both assert, and they speak about different time slices, or the newer says it updates
//   ("is now 450 ms"). The newer supersedes the older; reported with its commit and the delta.
// - a conflict: two sources, same slice. Classified by scope (region, environment, population, condition):
//     direct            same scope: a contradiction, unresolved;
//     scope_overlap     one is scoped and the other is not (narrower vs broader): unresolved;
//     scope_conditional both are scoped differently on some dimension: a context difference, not a contradiction;
//     modality          one of them proposes, supposes or prescribes: not a contradiction.
//   Edges asserting `contradicts` are conflicts of type asserted. A relation and its denial from another source ("uses" /
//   "does not use", see judge_edges) are a conflict of reason polarity between their statements, classified the same way.
// A conflict is resolved when a later statement overrides one of its sides (an update) or a later denial retracts the
// relation one side states: it stays listed, with what resolved it, but no longer counts as open.
struct Conf {
  std::vector<std::string> ents;
  std::string reason, type;  // reason: polarity, value or asserted
  bool unresolved = true;
  std::vector<std::array<std::string, 3>> diff;  // scope dimension, a's value, b's value
  const Fact *a = nullptr, *b = nullptr;
  const Edge* edge = nullptr;   // asserted: the contradicts edge; a relation clash: the positive edge
  const Edge* edge2 = nullptr;  // a relation clash: the denying edge
  const Fact* resolved_by = nullptr;
  const char* resolved_kind = "";  // update or retraction
};
struct Override { std::vector<std::string> ents; std::string reason; const Fact *older = nullptr, *newer = nullptr; };
struct Retracted { const Edge *older, *newer; const Fact *older_fact, *newer_fact; };  // facts: the edges' statements (may be null)
struct Scan { std::vector<Conf> conflicts; std::vector<Override> overrides; std::vector<Retracted> retractions; };

// The inference slice: execution phase and workload regime. Two figures meet only in the same slice: a decode throughput never
// overrides or contradicts a prefill latency, and a figure for no stated phase is not one for a stated phase.
bool same_regime(const Fact& a, const Fact& b) { return a.scope->phase == b.scope->phase && a.scope->regime == b.scope->regime; }
// The conflict type (kernel CLASSIFY): bit 0 both assert, 1 same regime, then per scope dimension i (region, environment,
// client, population, condition) bit 2+2i the values differ and bit 3+2i both are set. Output: bits 0-1 the type (0 direct,
// 1 scope_overlap, 2 scope_conditional, 3 modality), bit 2 unresolved (a contradiction rather than a context difference).
const char* const kConfTypes[] = {"direct", "scope_overlap", "scope_conditional", "modality"};
uint32_t classify_rule(uint32_t x) {
  using qr::at;
  if (!at(x, 0)) return 3;  // one of them proposes, supposes or prescribes
  if (!at(x, 1)) return 2;  // a context difference, whatever else they share
  bool disjoint = false, partial = false;
  for (int i = 0; i < 5; i++) if (at(x, 2 + 2 * i)) { if (at(x, 3 + 2 * i)) disjoint = true; else partial = true; }
  return (disjoint ? 2u : partial ? 1u : 0u) | qr::bit(!disjoint, 2);
}
void classify(Conf& c) {
  using qr::bit;
  const bool both = assertive(*c.a) && assertive(*c.b), regime = same_regime(*c.a, *c.b);
  const std::string Scope::*dims[] = {&Scope::region, &Scope::env, &Scope::client, &Scope::pop, &Scope::cond};
  const char* names[] = {"region", "environment", "client", "population", "condition"};
  uint32_t x = bit(both, 0) | bit(regime, 1);
  for (int i = 0; i < 5; i++) {
    const std::string &u = c.a->scope->*dims[i], &v = c.b->scope->*dims[i];
    x |= bit(u != v, 2 + 2 * i) | bit(!u.empty() && !v.empty(), 3 + 2 * i);
  }
  const uint32_t o = qr::decide(qr::CLASSIFY, x, classify_rule);
  if (qr::lanes) qr::lane(qr::CLASSIFY, x, o, c.a, c.b);
  c.type = kConfTypes[o & 3];
  c.unresolved = qr::at(o, 2);
  if (!both) return;
  if (!regime) {  // what differs: the slice
    if (c.a->scope->phase != c.b->scope->phase) c.diff.push_back({"phase", c.a->scope->phase, c.b->scope->phase});
    if (c.a->scope->regime != c.b->scope->regime) c.diff.push_back({"regime", c.a->scope->regime, c.b->scope->regime});
    return;
  }
  for (int i = 0; i < 5; i++) if (c.a->scope->*dims[i] != c.b->scope->*dims[i]) c.diff.push_back({names[i], c.a->scope->*dims[i], c.b->scope->*dims[i]});
}

// The pair decision (kernel PAIR): bit 0 they share an entity, 1 their signs differ, 2 their figures differ, 3 both assert,
// 4 same regime (phase and workload), 5 same time slice, 6 the newer says it updates, 7 same source. Output: 1 the newer
// overrides the older (an update), 2 a conflict, 0 nothing. Bits that cannot change the outcome are left 0 and not read.
uint32_t pair_rule(uint32_t x) {
  using qr::at;
  if (!at(x, 0) || (!at(x, 1) && !at(x, 2))) return 0;                // nothing shared, or the same figure and sign
  if (at(x, 4) && (!at(x, 5) || (at(x, 3) && at(x, 6)))) return at(x, 3) ? 1 : 0;  // an update when both assert
  return at(x, 7) ? 0 : 2;                                             // within one source only an update counts
}
uint32_t pair_bits(const Fact& a, const Fact& b, bool shared) {
  using qr::bit;
  const bool neg = a.sk.neg != b.sk.neg, num = a.sk.nums != b.sk.nums;
  uint32_t x = bit(shared, 0) | bit(neg, 1) | bit(num, 2);
  if (!shared || (!neg && !num)) return x;
  const bool both = assertive(a) && assertive(b), regime = same_regime(a, b), sl = same_slice(slice(a), slice(b));
  const bool upd = regime && sl && both && says_update(newer(a, b) ? b : a);
  return x | bit(both, 3) | bit(regime, 4) | bit(sl, 5) | bit(upd, 6) | bit(a.source == b.source, 7);
}
// Conflict scan as a hash join: two facts can only conflict when their wording skeletons are equal, so facts are bucketed by
// skeleton and only pairs inside a bucket are compared (the sum of squared bucket sizes instead of facts squared). One virtual
// actor per bucket of two or more facts writes only to its own facts' slots, so no sharing, no locks; reading the slots in
// fact order gives exactly the order of comparing every pair (i, j) in turn, so results are deterministic.
struct ConfJob { const std::vector<Fact*>* cur; const std::vector<std::vector<int>>* buckets; std::vector<std::vector<Conf>>* out; std::vector<std::vector<Override>>* ovr; };
void conf_scan(void* ctx, uintptr_t bi, uintptr_t) {
  auto& J = *(ConfJob*)ctx;
  const auto& cur = *J.cur;
  const auto& bucket = (*J.buckets)[bi];
  for (size_t x = 0; x < bucket.size(); x++) {
    const Fact& a = *cur[bucket[x]];
    for (size_t y = x + 1; y < bucket.size(); y++) {
      const Fact& b = *cur[bucket[y]];
      std::vector<std::string> ents;
      for (auto& t : a.ents) if (has_ent(b, t)) ents.push_back(t);
      const uint32_t pb = pair_bits(a, b, !ents.empty()), verdict = qr::decide(qr::PAIR, pb, pair_rule);
      if (qr::lanes) qr::lane(qr::PAIR, pb, verdict, &a, &b, newer(a, b));  // aux: b is the newer
      if (!verdict) continue;
      const std::string reason = a.sk.neg != b.sk.neg ? "polarity" : "value";
      if (verdict & 1) {
        const bool later = newer(a, b);
        (*J.ovr)[bucket[x]].push_back({ents, reason, later ? &a : &b, later ? &b : &a});
        continue;
      }
      Conf c;
      c.ents = ents; c.reason = reason; c.a = &a; c.b = &b;
      classify(c);
      (*J.out)[bucket[x]].push_back(c);
    }
  }
}
// What the edges add to a statement scan: asserted contradictions, relation clashes (unless the statements already meet as a
// conflict or an update), retractions; then which conflicts a later statement resolved. `stmt` finds an edge's statement.
void finish_scan(Scan& out, const std::vector<const Edge*>& edges, const EdgeJudgment& jd, const std::function<const Fact*(const Edge&)>& stmt) {
  for (const Edge* e : edges)
    if (e->pred == "contradicts" && !e->neg() && !jd.retracted.count(e)) {
      Conf c; c.ents = {e->subj, e->obj}; c.reason = "asserted"; c.type = "asserted"; c.edge = e; out.conflicts.push_back(c);
    }
  std::unordered_set<std::string> met;
  auto pair_key = [](const Fact* x, const Fact* y) { return x < y ? x->id + "|" + y->id : y->id + "|" + x->id; };
  for (auto& c : out.conflicts) if (c.a && c.b) met.insert(pair_key(c.a, c.b));
  for (auto& o : out.overrides) met.insert(pair_key(o.older, o.newer));
  for (auto& [p, n] : jd.clashes) {
    const Fact *a = stmt(*p), *b = stmt(*n);
    if (!a || !b || a == b || !met.insert(pair_key(a, b)).second) continue;
    Conf c;
    c.ents = {p->subj, p->obj}; c.reason = "polarity"; c.a = a; c.b = b; c.edge = p; c.edge2 = n;
    classify(c);
    out.conflicts.push_back(c);
  }
  for (auto& r : jd.retractions) out.retractions.push_back({r.older, r.newer, stmt(*r.older), stmt(*r.newer)});
  std::unordered_map<const Fact*, std::pair<const Fact*, const char*>> by;  // a superseded statement -> what supersedes it, how
  for (auto& o : out.overrides) by.emplace(o.older, std::make_pair(o.newer, "update"));
  for (auto& r : out.retractions) if (r.older_fact && r.newer_fact) by.emplace(r.older_fact, std::make_pair(r.newer_fact, "retraction"));
  if (by.empty()) return;
  for (auto& c : out.conflicts) {
    if (!c.a || !c.b || !c.unresolved) continue;
    auto it = by.find(c.a);
    if (it == by.end()) it = by.find(c.b);
    if (it == by.end()) continue;
    c.unresolved = false; c.resolved_by = it->second.first; c.resolved_kind = it->second.second;
  }
}
// A fact's conflict bucket: its wording skeleton within its context. Statements of different contexts never conflict or update
// one another: a historical "the Ledger held 40 tonnes" does not contradict an engineering "the Ledger holds 2 TB".
std::string bucket_key(const Fact& f) { return f.ctx + "\x1e" + (f.feat ? hash_cut(f.sk.key) : f.sk.key); }
// Scan of the given facts (and contradicts edges); scan(kb) scans the current ones. Caveats are context, never compared.
Scan scan(std::vector<Fact*> cur, const std::vector<const Edge*>& edges) {
  Timer timer("conflicts");
  std::unordered_map<std::string, const Fact*> by_id;  // an edge's statement: same id and source
  for (Fact* f : cur) by_id.emplace(f->source + "\x1f" + f->id, f);
  cur.erase(std::remove_if(cur.begin(), cur.end(), [](Fact* f) { return f->kind == "caveat"; }), cur.end());
  actor::parallel_for(cur.size(), 128, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) if (!cur[i]->sk_ok) { cur[i]->sk = skel_of(*cur[i]); cur[i]->sk_ok = true; } });
  std::unordered_map<std::string, int> slot;
  std::vector<std::vector<int>> buckets;  // fact indices, ascending
  for (size_t i = 0; i < cur.size(); i++) {
    auto it = slot.emplace(bucket_key(*cur[i]), (int)buckets.size());
    if (it.second) buckets.emplace_back();
    buckets[it.first->second].push_back((int)i);
  }
  std::vector<std::vector<Conf>> per(cur.size());
  std::vector<std::vector<Override>> ovr(cur.size());
  ConfJob job{&cur, &buckets, &per, &ovr};
  std::vector<size_t> multi;  // the buckets with something to compare, scanned in one fused launch (each writes its own slots)
  for (size_t b = 0; b < buckets.size(); b++) if (buckets[b].size() > 1) multi.push_back(b);
  actor::parallel_for(multi.size(), 1, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) conf_scan(&job, multi[i], 0); });
  Scan out;  // slot order == the sequential order, so results are deterministic
  for (auto& v : per) out.conflicts.insert(out.conflicts.end(), v.begin(), v.end());
  for (auto& v : ovr) out.overrides.insert(out.overrides.end(), v.begin(), v.end());
  const EdgeJudgment jd = judge_edges(edges);
  finish_scan(out, edges, jd, [&](const Edge& e) { auto it = by_id.find(e.source + "\x1f" + e.id); return it == by_id.end() ? nullptr : it->second; });
  return out;
}
// The scan of the current facts, kept until the KB changes. A fact meets only the facts of its bucket (same wording skeleton),
// so after an ingest only the buckets that gained or lost a fact are scanned again; the others keep their results. Results are
// kept by fact index (the facts vector may move as it grows) and put in the order a full scan gives: by the first fact's index,
// then the pair order within its bucket (each fact is in one bucket), then the contradicts edges.
// A bucket's key: the 128-bit hash of its skeleton key (two 64-bit mixes), so no bucket holds its key's text.
struct Key128 {
  uint64_t a = 0, b = 0;
  bool operator==(const Key128& o) const { return a == o.a && b == o.b; }
  bool operator<(const Key128& o) const { return a != o.a ? a < o.a : b < o.b; }
};
struct Key128Hash { size_t operator()(const Key128& k) const { return (size_t)(k.a ^ (k.b * 0x9e3779b97f4a7c15ULL)); } };
Key128 key128(const std::string& s) {
  Key128 k{1469598103934665603ULL, 0x6a09e667f3bcc909ULL};
  for (unsigned char c : s) { k.a = (k.a ^ c) * 1099511628211ULL; k.b = (k.b + c + 1) * 0xff51afd7ed558ccdULL; k.b ^= k.b >> 31; }
  return k;
}
struct ScanState {
  struct Found {
    std::vector<Conf> confs;               // with (a, b, slot) fact indices
    std::vector<std::array<int, 3>> cidx;
    std::vector<Override> ovr;             // with (older, newer, slot)
    std::vector<std::array<int, 3>> oidx;
  };
  struct Bucket {
    std::vector<int> members;     // current facts with this skeleton, ascending index
    std::unique_ptr<Found> found;  // what its pairs gave (most buckets hold one fact and find nothing)
  };
  std::unordered_map<Key128, Bucket, Key128Hash> buckets;
  size_t nfacts = 0;         // facts the buckets account for
  std::vector<int> retired;  // facts made non-current since
  std::vector<int> renamed;  // facts it accounts for whose entity names an alias pass changed since: their buckets are found again
};
void renamed_fact(KB& kb, uint32_t i) {  // an alias pass changed a fact's entity names: its bucket's pairs are compared again
  if (kb.d.scan_state && i < kb.d.scan_state->nfacts) kb.d.scan_state->renamed.push_back((int)i);
}
void retire(KB& kb, size_t i) {  // called by add_record before it numbers the new version (kb.seq + 1)
  kb.facts[i].current = false;
  kb.facts[i].until = kb.seq + 1;
  if (kb.d.scan_state) kb.d.scan_state->retired.push_back((int)i);
}
const Scan& scan(KB& kb) {
  if (kb.d.scan) return *kb.d.scan;
  Timer timer("conflicts");
  auto& st = kb.d.scan_state;
  auto skel = [](Fact& f) { if (!f.sk_ok) { f.sk = skel_of(f); f.sk_ok = true; } return bucket_key(f); };
  std::set<Key128> dirty;
  if (!st) st = std::make_shared<ScanState>();
  actor::parallel_for(kb.facts.size() - std::min(st->nfacts, kb.facts.size()), 128, [&](size_t b, size_t e) {  // new facts' skeletons
    for (size_t i = st->nfacts + b; i < st->nfacts + e; i++) { Fact& f = kb.facts[i]; if (f.current && f.kind != "caveat" && !f.sk_ok) { f.sk = skel_of(f); f.sk_ok = true; } }
  });
  for (int i : st->retired) {
    Fact& f = kb.facts[i];
    if (!f.sk_ok) continue;  // never scanned
    auto it = st->buckets.find(key128(bucket_key(f)));
    if (it == st->buckets.end()) continue;
    auto& m = it->second.members;
    auto pos = std::lower_bound(m.begin(), m.end(), i);
    if (pos != m.end() && *pos == i) { m.erase(pos); dirty.insert(it->first); }
  }
  for (int i : st->renamed) {  // still in the bucket its skeleton names (a name is no part of it), if any
    const Fact& f = kb.facts[i];
    if (!f.sk_ok) continue;
    const Key128 k = key128(bucket_key(f));
    if (st->buckets.count(k)) dirty.insert(k);
  }
  st->renamed.clear();
  for (size_t i = st->nfacts; i < kb.facts.size(); i++) {
    Fact& f = kb.facts[i];
    if (!f.current || f.kind == "caveat") continue;  // caveats are context, never compared
    const Key128 k = key128(skel(f));
    st->buckets[k].members.push_back((int)i);
    dirty.insert(k);
  }
  st->retired.clear();
  st->nfacts = kb.facts.size();
  // Scan the dirty buckets (in parallel, as a full scan does).
  std::vector<Fact*> cur;
  std::vector<int> idx;
  std::vector<std::vector<int>> jobs;
  std::vector<ScanState::Bucket*> which;
  for (auto& k : dirty) {
    auto it = st->buckets.find(k);
    auto& b = it->second;
    b.found.reset();
    if (b.members.empty()) { st->buckets.erase(it); continue; }
    if (b.members.size() < 2) continue;
    std::vector<int> j;
    for (int i : b.members) { j.push_back((int)cur.size()); cur.push_back(&kb.facts[i]); idx.push_back(i); }
    jobs.push_back(std::move(j));
    which.push_back(&b);
  }
  std::vector<std::vector<Conf>> per(cur.size());
  std::vector<std::vector<Override>> ovr(cur.size());
  ConfJob job{&cur, &jobs, &per, &ovr};
  actor::parallel_for(jobs.size(), 1, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) conf_scan(&job, i, 0); });
  const Fact* base = kb.facts.data();
  for (size_t b = 0; b < jobs.size(); b++)
    for (int i : jobs[b]) {
      if (per[i].empty() && ovr[i].empty()) continue;
      auto& F = which[b]->found;
      if (!F) F = std::make_unique<ScanState::Found>();
      for (auto& c : per[i]) { F->cidx.push_back({(int)(c.a - base), (int)(c.b - base), idx[i]}); F->confs.push_back(std::move(c)); }
      for (auto& o : ovr[i]) { F->oidx.push_back({(int)(o.older - base), (int)(o.newer - base), idx[i]}); F->ovr.push_back(std::move(o)); }
    }
  // Gather every bucket's results in full-scan order.
  auto out = std::make_shared<Scan>();
  std::vector<std::pair<int, Conf*>> cs;
  std::vector<std::pair<int, Override*>> os;
  for (auto& kv : st->buckets) {
    if (!kv.second.found) continue;
    auto& b = *kv.second.found;
    for (size_t j = 0; j < b.confs.size(); j++) { b.confs[j].a = &kb.facts[b.cidx[j][0]]; b.confs[j].b = &kb.facts[b.cidx[j][1]]; cs.push_back({b.cidx[j][2], &b.confs[j]}); }
    for (size_t j = 0; j < b.ovr.size(); j++) { b.ovr[j].older = &kb.facts[b.oidx[j][0]]; b.ovr[j].newer = &kb.facts[b.oidx[j][1]]; os.push_back({b.oidx[j][2], &b.ovr[j]}); }
  }
  std::stable_sort(cs.begin(), cs.end(), [](auto& x, auto& y) { return x.first < y.first; });
  std::stable_sort(os.begin(), os.end(), [](auto& x, auto& y) { return x.first < y.first; });
  for (auto& c : cs) out->conflicts.push_back(*c.second);
  for (auto& o : os) out->overrides.push_back(*o.second);
  // A diff's own updates and retractions: the removed value is superseded by the line that sets it again or says it no longer holds.
  for (auto& [oi, ni] : kb.diff_links) {
    Fact &o = kb.facts[oi], &n = kb.facts[ni];
    if (!n.current) continue;
    if (!o.sk_ok) { o.sk = skel_of(o); o.sk_ok = true; }
    if (!n.sk_ok) { n.sk = skel_of(n); n.sk_ok = true; }
    std::vector<std::string> ents;
    for (auto& t : n.ents) if (has_ent(o, t)) ents.push_back(t);
    out->overrides.push_back({ents, o.sk.neg != n.sk.neg ? "polarity" : "value", &o, &n});
  }
  std::vector<const Edge*> cur_edges;
  for (auto& e : kb.edges) if (e.current) cur_edges.push_back(&e);
  finish_scan(*out, cur_edges, judged(kb), [&](const Edge& e) { const Fact* f = current_fact(kb, e.id); return f && f->source == e.source ? f : nullptr; });
  kb.d.scan = out;
  return *out;
}
std::vector<Conf> conflicts(KB& kb) { return scan(kb).conflicts; }

std::string side(const Fact* f) {
  return "{\"text\":" + q(f->text) + ",\"modality\":" + q(f->modality) + ",\"scope\":" + scope_json(f->scope) + "," + ev(*f).substr(1);
}
// open: a contradiction nothing has settled; resolved: a later statement settled it; context_difference: scope or modality
// explain it, it never was a contradiction.
// A conflict's status (kernel STATUS): bit 0 unresolved, 1 settled by a later statement, 2 no longer current, 3 the lifecycle
// view (across commits) rather than the current scan. Output: 0 open, 1 resolved, 2 context_difference, 3 closed.
const char* const kConfStatus[] = {"open", "resolved", "context_difference", "closed"};
uint32_t status_rule(uint32_t x) {
  using qr::at;
  if (!at(x, 3)) return at(x, 0) ? 0 : at(x, 1) ? 1 : 2;
  return at(x, 1) ? 1 : !at(x, 0) ? 2 : at(x, 2) ? 3 : 0;
}
const char* conf_status(const Conf& c) { return kConfStatus[qr::decide(qr::STATUS, qr::bit(c.unresolved, 0) | qr::bit(c.resolved_by, 1), status_rule)]; }
std::string js(const Conf& c) {
  std::vector<std::string> d;
  for (auto& x : c.diff) d.push_back("{\"dimension\":" + q(x[0]) + ",\"a\":" + (x[1].empty() ? "null" : q(x[1])) + ",\"b\":" + (x[2].empty() ? "null" : q(x[2])) + "}");
  return "{\"entities\":" + strs(c.ents) + ",\"reason\":" + q(c.reason) + ",\"type\":" + q(c.type) + ",\"unresolved\":" + (c.unresolved ? "true" : "false") +
         ",\"status\":" + q(conf_status(c)) + (c.edge2 ? ",\"basis\":\"relation\",\"relation\":" + q(edge_text(*c.edge)) : std::string()) +
         (c.resolved_by ? ",\"resolved_by\":{\"kind\":" + q(c.resolved_kind) + ",\"statement\":" + side(c.resolved_by) + "}" : std::string()) +
         ",\"scope_diff\":" + arr(d) + ",\"a\":" + (c.a ? side(c.a) : ev(*c.edge)) + ",\"b\":" + (c.b ? side(c.b) : "null") + "}";
}
std::string conf_key(const Conf& c) {  // the pair, in either order (a later edit of one side can swap which is older)
  std::string x = c.a ? c.a->id : c.edge->id, y = c.b ? c.b->id : "";
  if (!y.empty() && y < x) std::swap(x, y);
  return c.reason + "|" + x + "|" + y;
}

// ---- supersession: hard overrides and soft staleness ----
// Hard: an explicit `supersedes` edge (the older entity is stale), an update of the same attribute (from the scan above), or a
// new owner of the same thing (two current `owns` edges for one object: the newer wins). Each names the superseding commit and
// the delta. Soft: an observation that nothing replaced but that is older than `stale_after` days at `as_of` (default: the
// newest date in the knowledge base) is aging out: kept, but flagged.
struct Supers { std::vector<const Edge*> edges; std::vector<std::string> stale; };
Supers supersessions(KB& kb) {
  Supers s;
  if (const SynPasses* p = syn_passes(kb)) {  // src/reason.syn: supersession and stale_from, in the C++ pass's order
    const code::Db* db = p->db.get();
    std::vector<size_t> at;
    for (auto& row : syn_rows(*db, "supersession")) at.push_back((size_t)row[0]);
    std::sort(at.begin(), at.end());
    for (size_t i : at) s.edges.push_back(&kb.edges[i]);
    std::map<std::string, std::array<double, 3>> first;  // an entity's first cause: (how, place, its place among the statement's entities)
    for (auto& row : syn_rows(*db, "stale_from")) {
      const std::string& e = db->pool[(size_t)row[0]];
      std::array<double, 3> k = {row[1], row[2], 0};
      if (row[1] == 1) { const auto& ents = kb.facts[(size_t)row[2]].ents; k[2] = (double)(std::find(ents.begin(), ents.end(), e) - ents.begin()); }
      auto it = first.find(e);
      if (it == first.end() || k < it->second) first[e] = k;
    }
    std::vector<std::pair<std::array<double, 3>, std::string>> order;
    for (auto& [e, k] : first) order.push_back({k, e});
    std::sort(order.begin(), order.end());
    for (auto& o : order) s.stale.push_back(o.second);
    return s;
  }
  auto stale = [&](const std::string& e) { if (std::find(s.stale.begin(), s.stale.end(), e) == s.stale.end()) s.stale.push_back(e); };
  for (auto& e : kb.edges) if (e.pred == "supersedes" && walkable(kb, e)) { s.edges.push_back(&e); stale(e.obj); }
  for (auto& f : kb.facts) if (f.current && f.status == "deprecated") for (auto& t : f.ents) stale(t);
  return s;
}
std::string delta_json(const Override& o) {
  if (o.reason == "polarity") return std::string("{\"reason\":\"polarity\",\"from\":") + (o.older->sk.neg ? "\"negative\"" : "\"positive\"") + ",\"to\":" + (o.newer->sk.neg ? "\"negative\"" : "\"positive\"") + "}";
  return "{\"reason\":\"value\",\"from\":" + q(o.older->sk.nums) + ",\"to\":" + q(o.newer->sk.nums) + "}";
}
struct Owner { const Edge *older, *newer; };
// An owner change (kernel OWNER): bit 0 the owners differ, 1 the sources differ, 2 the second is not older. Output: bit 0 a
// change, bit 1 the second is the newer.
uint32_t owner_rule(uint32_t x) { return qr::at(x, 0) && qr::at(x, 1) ? 1u | qr::bit(qr::at(x, 2), 1) : 0u; }
std::vector<Owner> owner_changes(const std::vector<const Edge*>& edges) {
  std::vector<Owner> out;
  std::map<std::string, std::vector<const Edge*>> by_obj;
  for (const Edge* e : edges) if (e->pred == "owns" && !e->neg()) by_obj[e->obj].push_back(e);
  for (auto& kv : by_obj) {
    auto& v = kv.second;
    for (size_t i = 0; i < v.size(); i++)
      for (size_t j = i + 1; j < v.size(); j++)
        if (const uint32_t o = qr::decide(qr::OWNER, qr::bit(v[i]->subj != v[j]->subj, 0) | qr::bit(v[i]->source != v[j]->source, 1) | qr::bit(v[j]->time >= v[i]->time, 2), owner_rule))
          out.push_back(qr::at(o, 1) ? Owner{v[i], v[j]} : Owner{v[j], v[i]});
  }
  return out;
}
std::vector<Owner> owner_changes(KB& kb) {
  std::vector<const Edge*> cur;
  for (auto& e : kb.edges) if (walkable(kb, e)) cur.push_back(&e);
  return owner_changes(cur);
}
struct Soft { const Fact* f; long age; };
long window_end(const std::string& w);
// The day an observation dates from: the last day of the time it is about ("2024-Q3": 2024-09-30), but no later than the date
// of its source (a note of June 5 about "H1 2025" observed it on June 5); with no time window (or an open "since" one, or a
// bare "Q3" without a year), the date of its source, else its commit time (unix seconds).
long fact_day(const Fact& f) {
  long src = day_of(f.valid_from);
  if (src < 0 && f.time > 100000000) src = f.time / 86400;
  const long end = f.scope->time.empty() ? -1 : window_end(f.scope->time);  // the first day after the window
  if (end >= 0) return src >= 0 ? std::min(end - 1, src) : end - 1;
  if (src < 0) src = day_of(f.scope->time);  // only a start is known
  return src;
}
// The newest day each operational context's statements reach: what "now" is for that context when no date is given, so a
// context whose notes stopped in 2023 is not aged against another that runs to 2025. Reference contexts (historical articles,
// archives) record the past on purpose: they have no "now", and nothing in them ages or expires.
std::map<std::string, long> newest_days(KB& kb) {
  std::map<std::string, long> n;
  for (auto& f : kb.facts)
    if (f.current && !is_reference(kb, f.ctx)) { auto it = n.emplace(f.ctx, -1).first; it->second = std::max(it->second, fact_day(f)); }
  return n;
}
// The newest day over the active workspace's operational contexts (-1 if none has a date).
long newest_day(KB& kb) {
  long n = -1;
  for (auto& kv : newest_days(kb)) if (in_ws(kb, kv.first)) n = std::max(n, kv.second);
  return n;
}
// The day a statement is judged at: the date asked for, else the newest day of its own context; -1 for a reference context.
struct AsOf {
  long given = -1;
  std::map<std::string, long> per;
  AsOf(KB& kb, long given_day, bool given_set) { if (given_set) given = given_day; else per = newest_days(kb); set = given_set; }
  bool set = false;
  long day(const KB& kb, const Fact& f) const {
    if (is_reference(kb, f.ctx)) return -1;
    if (set) return given;
    auto it = per.find(f.ctx);
    return it == per.end() ? -1 : it->second;
  }
};
// Observations nothing replaced (an update) or retracted ("no longer") that are older than `after` days at their context's day.
std::vector<Soft> aging(KB& kb, const Scan& sc, const AsOf& as_of, long after) {
  std::set<const Fact*> replaced;
  for (auto& o : sc.overrides) replaced.insert(o.older);
  for (auto& r : sc.retractions) if (r.older_fact) replaced.insert(r.older_fact);
  std::vector<Soft> out;
  for (auto& f : kb.facts) {
    if (!f.current || f.kind != "claim" || f.modality != "observed" || replaced.count(&f)) continue;
    const long now = as_of.day(kb, f), d = fact_day(f);
    if (now >= 0 && d >= 0 && now - d > after) out.push_back({&f, now - d});
  }
  return out;
}
std::string cache_invalidations_json(KB& kb);  // cached state whose source changed (see cache_checks)
// Where an answer written in pieces goes (their concatenation is the answer).
using JOut = std::function<void(const std::string&)>;
// The supersessions answer, written to out in pieces (supersessions_json gathers them): each list's rows in blocks, and the
// hard rows also to hard_rows one at a time. Only a block is held: the aging list alone can be most of a long history.
void supersessions_out(KB& kb, const std::string& after_arg, const std::string& as_of_arg, const JOut& out, const JOut& hard_rows = JOut()) {
  auto s = supersessions(kb);
  const Scan& sc = scan(kb);
  std::string blk;
  bool first = true;
  auto list = [&](const char* head) { blk += head; first = true; };
  auto row = [&](const std::string& r) {
    blk += first ? "" : ",";
    blk += r;
    first = false;
    if (blk.size() >= 65536) { out(blk); blk.clear(); }
  };
  auto hard = [&](const std::string& r) { if (hard_rows) hard_rows(r); row(r); };
  // A list's rows: those of the active workspace (see KB::active_ws, as in audit) are picked here, then made a block at a
  // time in one fused launch (a row reads only its own statements) and taken in order.
  auto rows = [&](size_t n, const std::function<bool(size_t)>& in, const std::function<std::string(size_t)>& make, const std::function<void(const std::string&)>& take) {
    std::vector<size_t> at;
    for (size_t i = 0; i < n; i++) if (in(i)) at.push_back(i);
    const size_t block = 1024;
    for (size_t a = 0; a < at.size(); a += block) {
      const size_t z = std::min(at.size(), a + block);
      const auto part = actor::parallel_map<std::string>(z - a, 64, [&](size_t k) { return make(at[a + k]); });
      for (auto& r : part) take(r);
    }
  };
  list("{\"supersedes\":[");
  rows(s.edges.size(), [&](size_t i) { return in_ws(kb, s.edges[i]->ctx); }, [&](size_t i) {
    const Edge* e = s.edges[i];
    return "{\"newer\":" + q(e->subj) + ",\"older\":" + q(e->obj) + ",\"evidence\":" + ev(*e) + "}";
  }, row);
  blk += "],\"stale\":" + strs(s.stale);
  list(",\"hard\":[");
  rows(s.edges.size(), [&](size_t i) { return in_ws(kb, s.edges[i]->ctx); }, [&](size_t i) {
    const Edge* e = s.edges[i];
    return "{\"kind\":\"explicit\",\"entities\":" + strs({e->obj}) + ",\"newer\":" + q(e->subj) + ",\"older\":" + q(e->obj) + ",\"superseding_commit\":" + q(e->commit) + ",\"evidence\":" + ev(*e) + "}";
  }, hard);
  rows(sc.overrides.size(), [&](size_t i) { return in_ws(kb, sc.overrides[i].newer->ctx); }, [&](size_t i) {
    const auto& x = sc.overrides[i];
    return "{\"kind\":\"update\",\"entities\":" + strs(x.ents) + ",\"attribute\":" + q(x.newer->sk.key) + ",\"delta\":" + delta_json(x) + ",\"older\":" + side(x.older) +
           ",\"newer\":" + side(x.newer) + ",\"superseding_commit\":" + q(x.newer->commit) + "}";
  }, hard);
  rows(sc.retractions.size(), [&](size_t i) { return in_ws(kb, sc.retractions[i].newer->ctx); }, [&](size_t i) {
    const auto& r = sc.retractions[i];
    return "{\"kind\":\"retraction\",\"entities\":" + strs({r.older->subj, r.older->obj}) + ",\"relation\":" + q(edge_text(*r.older)) +
           ",\"delta\":{\"reason\":\"polarity\",\"from\":\"positive\",\"to\":\"negative\"},\"older\":" + (r.older_fact ? side(r.older_fact) : ev(*r.older)) +
           ",\"newer\":" + (r.newer_fact ? side(r.newer_fact) : ev(*r.newer)) + ",\"superseding_commit\":" + q(r.newer->commit) + "}";
  }, hard);
  {
    const auto owners = owner_changes(kb);
    rows(owners.size(), [&](size_t i) { return in_ws(kb, owners[i].newer->ctx); }, [&](size_t i) {
      const auto& x = owners[i];
      return "{\"kind\":\"owner_change\",\"entities\":" + strs({x.newer->obj}) + ",\"delta\":{\"reason\":\"owner\",\"from\":" + q(x.older->subj) + ",\"to\":" + q(x.newer->subj) +
             "},\"older\":" + ev(*x.older) + ",\"newer\":" + ev(*x.newer) + ",\"superseding_commit\":" + q(x.newer->commit) + "}";
    }, hard);
  }
  blk += "]";
  const long after = after_arg.empty() ? 365 : atol(after_arg.c_str());
  const long as_of = as_of_arg.empty() ? newest_day(kb) : day_of(as_of_arg);
  list(",\"soft\":[");
  if (as_of >= 0) {
    const auto aged = aging(kb, sc, AsOf(kb, as_of, !as_of_arg.empty()), after);
    rows(aged.size(), [&](size_t i) { return in_ws(kb, aged[i].f->ctx); }, [&](size_t i) {
      const auto& x = aged[i];
      return "{\"kind\":\"aging\",\"entities\":" + strs(x.f->ents) + ",\"fact\":" + side(x.f) + ",\"age_days\":" + std::to_string(x.age) + "}";
    }, row);
  }
  blk += "],\"cache_invalidations\":" + cache_invalidations_json(kb) + ",\"as_of\":" + (as_of >= 0 ? q(civil_from_days(as_of)) : "null") +
         ",\"stale_after_days\":" + std::to_string(after) + "}";
  out(blk);
}
std::string supersessions_json(KB& kb, const std::string& after_arg, const std::string& as_of_arg) {
  std::string o;
  supersessions_out(kb, after_arg, as_of_arg, [&](const std::string& x) { o += x; });
  return o;
}

struct Hop { const Edge* edge; std::string from, to; };
// parent: index of the Reach this path extends; strength: product of the edge strengths along the path (1 when all are explicit).
double qr_path_product(const std::vector<Hop>& path);  // the QPU space: one qubit per hop (src/qreason.cpp)
struct Reach { std::string entity; int depth; std::vector<Hop> path; int parent = -1; double strength = 1; };
// Level-synchronous BFS. Each level is one fused launch over the frontier, its chunks claimed by the caller and the helper actors;
// they claim newly reached nodes by compare-exchange-min on an atomic key (frontier position << 32 | adjacency slot) in
// unmanaged node cells, which reproduces the sequential discovery order exactly whichever lane expanded which node. The first
// claimer pushes the node onto a lock-free "touched" stack; the launch returning is the level barrier.
struct WNode { std::atomic<uint64_t> claim{~0ULL}; std::atomic<WNode*> next_touched{nullptr}; int idx = 0, depth = -1, parent = -1, via = -1; };
struct Walk {
  WNode* nodes;
  const Graph* g;
  const std::vector<int>* frontier;
  std::atomic<WNode*> touched{nullptr};
};
void expand(void* ctx, uintptr_t p, uintptr_t) {
  Walk& W = *(Walk*)ctx;
  const int at = (*W.frontier)[p];
  const std::pair<int, int>* list = W.g->begin(at);
  const size_t n = W.g->end(at) - list;
  for (size_t k = 0; k < n; k++) {
    WNode& t = W.nodes[list[k].second];
    if (t.depth >= 0) continue;
    uint64_t key = ((uint64_t)p << 32) | k, cur = t.claim.load(std::memory_order_relaxed);
    if (cur == ~0ULL) {
      if (t.claim.compare_exchange_strong(cur, key, std::memory_order_acq_rel)) {
        WNode* head = W.touched.load(std::memory_order_relaxed);
        do { t.next_touched.store(head, std::memory_order_relaxed); } while (!W.touched.compare_exchange_weak(head, &t, std::memory_order_release, std::memory_order_relaxed) && ++actor::stats().cas_retries);
        continue;
      }
    }
    while (key < cur && !t.claim.compare_exchange_weak(cur, key, std::memory_order_acq_rel)) actor::stats().cas_retries++;
  }
}
// The adjacency for (want, dir), built on first use from the current edges in edge order (so neighbours, and with them the
// discovery order, are what a fresh build would give). Node numbers do not affect results: claims order by frontier position.
const Graph& graph(KB& kb, const std::set<std::string>& want, const std::string& dir) {
  std::string key = dir;
  for (auto& p : want) key += "|" + p;
  auto it = kb.graphs.find(key);
  if (it != kb.graphs.end()) return it->second;
  if (kb.graphs.size() >= 16) kb.graphs.clear();  // traverse takes any predicates: keep the cache small
  Graph& g = kb.graphs[key];
  auto node = [&](const std::string& n) { auto r = g.id.emplace(n, (int)g.names.size()); if (r.second) g.names.push_back(n); return r.first->second; };
  std::vector<std::pair<int, std::pair<int, int>>> pairs;  // (node, (edge index, neighbour)) in edge order
  for (size_t i = 0; i < kb.edges.size(); i++) {
    const Edge& e = kb.edges[i];
    if (!e.current || (!want.empty() && !want.count(e.pred)) || !walkable(kb, e)) continue;
    int s = node(e.subj), o = node(e.obj);
    if (dir == "affected") {  // toward what a change reaches: X depends on (uses, calls...) it, it constrains or blocks Y
      if (constraint_pred(e.pred) || e.pred == "invalidates_cache_of") pairs.push_back({s, {(int)i, o}}); else pairs.push_back({o, {(int)i, s}});
      continue;
    }
    if (dir != "in") pairs.push_back({s, {(int)i, o}});
    if (dir != "out") pairs.push_back({o, {(int)i, s}});
  }
  g.off.assign(g.names.size() + 1, 0);
  for (auto& x : pairs) g.off[x.first + 1]++;
  for (size_t n = 0; n < g.names.size(); n++) g.off[n + 1] += g.off[n];
  g.nbr.resize(pairs.size());
  std::vector<int> fill(g.off.begin(), g.off.end() - 1);
  for (auto& x : pairs) g.nbr[fill[x.first]++] = x.second;  // a stable counting sort: each node's pairs stay in edge order
  return g;
}
std::vector<Reach> traverse(KB& kb, const std::string& name, const std::string& preds, const std::string& dir, int maxd) {
  Timer timer("traverse");
  std::string start = lookup(kb, name);
  std::set<std::string> want;
  size_t p = 0;
  while (!preds.empty() && p <= preds.size()) {
    size_t e = preds.find(',', p);
    if (e == std::string::npos) e = preds.size();
    if (e > p) want.insert(predicate_of(preds.substr(p, e - p)));
    p = e + 1;
  }
  const Graph& g = graph(kb, want, dir);
  const auto& names = g.names;
  std::vector<Reach> out;
  auto at = g.id.find(start);
  if (at == g.id.end()) return out;  // no such edges touch the start: nothing is reachable
  WNode* nodes = new WNode[names.size()];  // unmanaged cells shared by the actors
  for (size_t i = 0; i < names.size(); i++) nodes[i].idx = (int)i;
  nodes[at->second].depth = 0;
  std::vector<int> frontier{at->second};
  std::vector<int> result_of(names.size(), -1);  // node -> index of its Reach in `out` (the start has none)
  for (int d = 1; d <= maxd && !frontier.empty(); d++) {
    Walk W{nodes, &g, &frontier};
    // The level in one fused launch over the frontier; it returns when every node is expanded (the level barrier).
    actor::parallel_for(frontier.size(), 16, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) expand(&W, i, 0); });
    std::vector<WNode*> found;
    for (WNode* t = W.touched.load(std::memory_order_acquire); t; t = t->next_touched.load(std::memory_order_relaxed)) found.push_back(t);
    std::sort(found.begin(), found.end(), [](WNode* a, WNode* b) { return a->claim.load() < b->claim.load(); });
    for (WNode* t : found) {
      uint64_t key = t->claim.load();
      int par = frontier[key >> 32];
      t->depth = d;
      t->parent = par;
      t->via = g.begin(par)[key & 0xffffffffu].first;
      Reach r{names[t->idx], d, {}, result_of[par]};
      result_of[t->idx] = (int)out.size();
      for (WNode* c = t; c->parent >= 0; c = &nodes[c->parent]) r.path.push_back({&kb.edges[c->via], names[c->parent], names[c->idx]});
      std::reverse(r.path.begin(), r.path.end());
      r.strength = qr::amp ? qr_path_product(r.path) : (r.parent >= 0 ? out[r.parent].strength : 1.0) * r.path.back().edge->weight;
      out.push_back(std::move(r));
    }
    frontier.clear();
    for (WNode* t : found) frontier.push_back(t->idx);
  }
  delete[] nodes;
  return out;
}
// JSON of a traverse result, in one fused pass. A node's path is its parent's path plus one hop (parents come first, at a
// smaller depth), so each path is copied from its parent's text already in the output; and a hop's JSON depends only on its
// edge and direction, so it is formatted once per edge and kept on it (until add_alias renames its ends). Impact output is
// mostly repeated hops (tens of MB for a few hundred calls on a mid-size store), so formatting was most of its cost.
uintptr_t hop_key(const Hop& h) { return (uintptr_t)h.edge * 2 + (h.from == h.edge->subj ? 0 : 1); }  // (edge, direction)
const std::string& hop_json(const Hop& h) {
  std::string& j = h.edge->hop[h.from == h.edge->subj ? 0 : 1];
  if (j.empty()) j = "{\"from\":" + q(h.from) + ",\"to\":" + q(h.to) + ",\"predicate\":" + q(h.edge->pred) + ",\"edge\":" + q(h.edge->subj + " " + h.edge->pred + " " + h.edge->obj) +
                     ",\"weight\":" + num(h.edge->weight) + ",\"evidence\":" + ev(*h.edge) + "}";
  return j;
}
std::string reach_json(const std::vector<Reach>& rs) {
  std::vector<std::pair<size_t, size_t>> paths(rs.size());  // per result: its path's hops in `o` (offset, length)
  std::string o = "[";
  for (size_t i = 0; i < rs.size(); i++) {
    const Reach& r = rs[i];
    const std::string& hop = hop_json(r.path.back());
    o += i ? ",{\"entity\":" : "{\"entity\":";
    o += q(r.entity);
    o += ",\"depth\":" + std::to_string(r.depth) + ",\"strength\":" + num(std::round(r.strength * 10000) / 10000) + ",\"path\":[";
    const size_t start = o.size();
    if (r.parent >= 0) {
      const auto parent = paths[r.parent];
      o.reserve(o.size() + parent.second + 1 + hop.size());  // no reallocation: the copy reads from `o` itself
      o.append(o.data() + parent.first, parent.second);
      o += ',';
    }
    o += hop;
    paths[i] = {start, o.size() - start};
    o += "]}";
  }
  return o + "]";
}
// The same result for the JS wrapper without the repetition: every distinct hop once, and per reached node (in result order)
// [entity, depth, parent, hop, strength], where parent is the index of the node its path extends (-1: the start) and hop
// indexes `hops`. meaning.js rebuilds exactly the objects of reach_json from it, so reason('impact') returns what it always did.
std::string reach_compact(const std::vector<Reach>& rs) {
  std::unordered_map<uintptr_t, int> hop_at;
  std::string hops = "[", nodes = "[";
  for (size_t i = 0; i < rs.size(); i++) {
    const Reach& r = rs[i];
    const Hop& h = r.path.back();
    auto hop = hop_at.find(hop_key(h));
    if (hop == hop_at.end()) {
      hop = hop_at.emplace(hop_key(h), (int)hop_at.size()).first;
      if (hops.size() > 1) hops += ',';
      hops += hop_json(h);
    }
    nodes += i ? ",[" : "[";
    nodes += q(r.entity);
    nodes += "," + std::to_string(r.depth) + "," + std::to_string(r.parent) + "," + std::to_string(hop->second) + "," + num(std::round(r.strength * 10000) / 10000) + "]";
  }
  return "{\"hops\":" + hops + "],\"nodes\":" + nodes + "]}";
}
// ---- impact report: blast radius, critical path, weakest hops, constraints and cycles ----
// Over the walk traverse() makes (shortest paths, in discovery order): per reached node the strength of its path, its weakest
// hop and the constraint edges on the way; the blast radius (sum of path strengths: an explicit chain counts fully, a hedged one
// less); the critical path (the longest chain, the weakest first among equals); and the cycles the walk closes (an edge back to
// the start or to an ancestor). min_strength drops nodes whose path is weaker (strength never grows along a path, so this
// prunes whole branches).

// ---- optimization trade-offs (inference engineering) ----
// Optimizations interact: some reinforce each other, some compete for the same resource, and some trade output fidelity for
// speed or memory. Interactions come from what the sources state ("large batch sizes compete with speculative decoding") and
// from a small table of well-known ones, marked "builtin" so an answer never passes one off as stated.
struct Interaction { std::string a, b, mode, basis, why; const Fact* stmt = nullptr; };
const std::array<const char*, 4> kKnownInteractions[] = {
    {"batching", "speculative_decoding", "competes_with", "large batches use the spare compute speculative decoding relies on, so its speedup shrinks as batch size grows"},
    {"quantization", "batching", "reinforces", "smaller weights and KV cache free VRAM for larger batches"},
    {"kv_cache_compression", "batching", "reinforces", "a compressed KV cache fits more concurrent sequences in VRAM"},
    {"prefix_caching", "routing", "reinforces", "cache-aware routing sends a request to the replica that holds its prefix, raising the hit rate"},
    {"kv_cache_compression", "prefix_caching", "competes_with", "compacting or evicting KV entries leaves less cached prefix state to reuse"}};
bool applies_tradeoff(const Fact& f) {
  return f.tradeoff && f.negation.empty() && (f.modality == "observed" || f.modality == "decided" || f.modality == "proposal");
}
// The optimizations stated about any of `ents` (all of the active workspace's when ents is null), and how they interact.
struct Tradeoffs { std::vector<std::pair<std::string, const Fact*>> opts; std::vector<Interaction> inter; };
Tradeoffs tradeoffs_among(KB& kb, const std::set<std::string>* ents) {
  Tradeoffs t;
  std::set<std::string> present;
  std::vector<const Fact*> stated;
  for (auto& f : kb.facts) {
    if (!f.current || !applies_tradeoff(f) || !in_ws(kb, f.ctx)) continue;
    if (ents && std::none_of(f.ents.begin(), f.ents.end(), [&](const std::string& e) { return ents->count(e) > 0; })) continue;
    for (auto& o : f.tradeoff->opts) { t.opts.push_back({o, &f}); present.insert(o); }
    if (!f.tradeoff->interaction.empty() && f.tradeoff->opts.size() >= 2) stated.push_back(&f);
  }
  std::set<std::string> said;
  for (const Fact* f : stated) {
    const auto& o = f->tradeoff->opts;
    for (size_t i = 0; i < o.size(); i++)
      for (size_t j = i + 1; j < o.size(); j++) {
        t.inter.push_back({o[i], o[j], f->tradeoff->interaction, "stated", f->text, f});
        said.insert(std::min(o[i], o[j]) + "|" + std::max(o[i], o[j]));
      }
  }
  for (auto& k : kKnownInteractions)
    if (present.count(k[0]) && present.count(k[1]) && !said.count(std::min<std::string>(k[0], k[1]) + "|" + std::max<std::string>(k[0], k[1])))
      t.inter.push_back({k[0], k[1], k[2], "builtin", k[3], nullptr});
  return t;
}
std::string interaction_json(const Interaction& x) {
  return "{\"a\":" + q(x.a) + ",\"b\":" + q(x.b) + ",\"interaction\":" + q(x.mode) + ",\"basis\":" + q(x.basis) + ",\"why\":" + q(x.why) +
         (x.stmt ? ",\"statement\":" + side(x.stmt) : "") + "}";
}

// The optimizations that compete on the walk (the start and every node it reached): a change's blast radius and what it may
// squeeze, side by side.
std::string interactions_on(KB& kb, const std::string& start, const std::vector<Reach>& rs) {
  std::set<std::string> on{start};
  for (auto& r : rs) on.insert(r.entity);
  std::vector<std::string> o;
  for (auto& x : tradeoffs_among(kb, &on).inter) if (x.mode == "competes_with") o.push_back(interaction_json(x));
  return arr(o);
}
std::string impact_report(KB& kb, const std::string& name, int maxd, const std::string& preds, const std::string& dir, double min_strength) {
  Timer timer("impact.report");
  const std::string start = lookup(kb, name);
  std::vector<Reach> all = traverse(kb, start, preds, dir, maxd);
  std::vector<int> keep_at(all.size(), -1);
  std::vector<Reach> rs;
  for (size_t i = 0; i < all.size(); i++) {
    if (all[i].strength + 1e-12 < min_strength) continue;
    keep_at[i] = (int)rs.size();
    rs.push_back(all[i]);
    rs.back().parent = all[i].parent >= 0 ? keep_at[all[i].parent] : -1;
  }
  auto hop_brief = [](const Hop& h) { return hop_json(h); };
  std::vector<std::string> nodes;
  std::map<int, int> by_depth;
  double blast = 0;
  int crit = -1;
  for (size_t i = 0; i < rs.size(); i++) {
    const Reach& r = rs[i];
    blast += r.strength;
    by_depth[r.depth]++;
    if (crit < 0 || r.depth > rs[crit].depth || (r.depth == rs[crit].depth && r.strength < rs[crit].strength)) crit = (int)i;
    size_t weakest = 0;
    std::vector<std::string> cons;
    for (size_t k = 0; k < r.path.size(); k++) {
      if (r.path[k].edge->weight < r.path[weakest].edge->weight) weakest = k;
      if (constraint_pred(r.path[k].edge->pred)) cons.push_back(hop_brief(r.path[k]));
    }
    nodes.push_back("{\"entity\":" + q(r.entity) + ",\"depth\":" + std::to_string(r.depth) + ",\"strength\":" + num(std::round(r.strength * 10000) / 10000) +
                    ",\"statements\":" + std::to_string(mentions(kb, r.entity)) + ",\"weakest_hop\":" + hop_brief(r.path[weakest]) + ",\"constraints\":" + arr(cons) + "}");
  }
  // Cycles: an edge of the walked graph from a reached node (or the start) back to the start or to one of its ancestors.
  std::vector<std::string> cycles;
  std::set<std::string> seen_cycles;
  std::unordered_map<std::string, int> at;
  for (size_t i = 0; i < rs.size(); i++) at[rs[i].entity] = (int)i;
  std::set<std::string> want;
  for (size_t p = 0; p <= preds.size() && !preds.empty();) { size_t e = preds.find(',', p); if (e == std::string::npos) e = preds.size(); if (e > p) want.insert(predicate_of(preds.substr(p, e - p))); p = e + 1; }
  const Graph& g = graph(kb, want, dir);
  auto chain = [&](int i) { std::vector<std::string> c; for (; i >= 0; i = rs[i].parent) c.push_back(rs[i].entity); c.push_back(start); std::reverse(c.begin(), c.end()); return c; };
  for (int i = -1; i < (int)rs.size() && cycles.size() < 20; i++) {
    const std::string& u = i < 0 ? start : rs[i].entity;
    auto gi = g.id.find(u);
    if (gi == g.id.end()) continue;
    std::vector<std::string> anc = i < 0 ? std::vector<std::string>{start} : chain(i);
    for (const auto* p = g.begin(gi->second); p != g.end(gi->second); p++) {
      const std::string& vn = g.names[p->second];
      auto pos = std::find(anc.begin(), anc.end(), vn);
      if (pos == anc.end()) continue;
      std::vector<std::string> cyc(pos, anc.end());
      cyc.push_back(vn);
      std::string key;
      std::vector<std::string> sorted(cyc.begin(), cyc.end() - 1);
      std::sort(sorted.begin(), sorted.end());
      for (auto& x : sorted) key += x + "|";
      if (seen_cycles.insert(key).second) cycles.push_back(strs(cyc));
    }
  }
  std::vector<std::string> depths;
  for (auto& kv : by_depth) depths.push_back("{\"depth\":" + std::to_string(kv.first) + ",\"count\":" + std::to_string(kv.second) + "}");
  std::string critical = "null";
  if (crit >= 0) {
    std::vector<std::string> hops;
    for (auto& h : rs[crit].path) hops.push_back(hop_brief(h));
    critical = "{\"entity\":" + q(rs[crit].entity) + ",\"depth\":" + std::to_string(rs[crit].depth) + ",\"strength\":" + num(std::round(rs[crit].strength * 10000) / 10000) + ",\"path\":" + arr(hops) + "}";
  }
  return "{\"entity\":" + q(start) + ",\"direction\":" + q(dir) + ",\"predicates\":" + strs(std::vector<std::string>(want.begin(), want.end())) + ",\"max_hops\":" + std::to_string(maxd) +
         ",\"reached\":" + std::to_string(rs.size()) + ",\"blast_radius\":" + num(std::round(blast * 10000) / 10000) + ",\"by_depth\":" + arr(depths) +
         ",\"critical_path\":" + critical + ",\"cycles\":" + arr(cycles) + ",\"interactions\":" + interactions_on(kb, start, rs) + ",\"nodes\":" + arr(nodes) + "}";
}

std::string path_text(const Reach& r) {
  std::string o;
  for (auto& h : r.path) o += (o.empty() ? "" : "; ") + h.edge->subj + " " + h.edge->pred + " " + h.edge->obj + " [" + h.edge->source + "]";
  return o;
}

// ---- guardrails: caveats, constraints, rules and staleness, direct and inherited ----
// A guardrail on an entity discounts claims about it: a caveat that mentions it, a constraint edge (constrains, blocks) at
// either end, a rule ("must not exceed 500 ms") that mentions it, or its being stale. Guardrails also travel along typed edges,
// in the direction a problem travels:
//   Y depends_on / uses / calls X:  X -> Y   (a caveat on what Y relies on discounts claims about Y)
//   X measures Y:                   X -> Y   (a data-quality caveat on the measuring source discounts the measured claims)
//   X part_of Y:                    X -> Y   (a problem with a part is a problem with the whole)
// up to 3 hops, each entity once (cycle-safe). A direct guardrail multiplies confidence by 0.8; one inherited over h hops by
// 1 - 0.2 * 0.5^h * s, where s is the product of the edge strengths on the way, so distant and weakly linked guardrails count less.
// A string the reasons of many statements share (a guardrail's text and evidence, an entity's name): a copy is a reference, so
// a reason costs the same whatever it quotes.
struct RStr {
  std::shared_ptr<const std::string> p;
  RStr() = default;
  RStr(const std::string& x) : p(x.empty() ? nullptr : std::make_shared<const std::string>(x)) {}
  RStr(std::string&& x) : p(x.empty() ? nullptr : std::make_shared<const std::string>(std::move(x))) {}
  RStr(const char* x) : RStr(std::string(x)) {}
  const std::string& str() const {
    if (p) return *p;
    static actor::Lazy<const std::string> none;
    return none([] { return std::string(); });
  }
  operator const std::string&() const { return str(); }
  bool empty() const { return !p || p->empty(); }
};
inline std::string operator+(const std::string& a, const RStr& b) { return a + b.str(); }
inline std::string operator+(const RStr& a, const std::string& b) { return a.str() + b; }
inline std::string operator+(const char* a, const RStr& b) { return a + b.str(); }
inline std::string operator+(const RStr& a, const char* b) { return a.str() + b; }
inline bool operator==(const RStr& a, const std::string& b) { return a.str() == b; }
struct Reason {
  Atom type;  // one of a few kinds: interned
  RStr entity, text, evidence;  // entity: where the guardrail sits
  int hops = 0;                 // 0: on the fact's own entity
  RStr applies_to;              // the fact's entity it reaches (inherited only)
  std::vector<const Edge*> via;               // edges from the guardrail's entity to the fact's entity
  double factor = 0.8;
  double strength = 1;                        // inherited: the product of the edge strengths on the way
};
struct Qual { const Fact* f = nullptr; double base = 0, conf = 0; std::vector<Reason> reasons; int omitted = 0, direct_omitted = 0; };
// Inherited guardrails are indirect evidence, and in a dense graph a statement reaches hundreds of them within three hops: each
// statement counts at most the kInherited strongest (smallest factor; the nearer, earlier one among equals) and says how many
// more it reached.
const size_t kInherited = 3;
// Direct guardrails count up to kDirect: in web text a common entity gathers hundreds of caveats, and every statement about it
// would list them all (statements times caveats). Past kDirect the effective confidence is at its floor whichever count
// (0.8^16 < 0.05), so the cap changes no confidence; a statement keeps its stale flags, constraints, rules and then caveats, in
// that order of preference and listed as before, and says how many more applied (direct_omitted).
const size_t kDirect = 16;
// What qualifies a fact, gathered in one pass over the KB and kept until the KB changes (guards(kb)): entity names interned
// to numbers; per entity its current caveats, rules and constraints (in fact and edge order) and whether it is stale; where
// problems flow from, as flat (CSR) adjacency. Per entity, on first use: the upstream walk (a visited stamp per entity, no
// set of names) and the guardrails it reaches, before the checks that depend on the statement. Qualifying a statement then
// filters its entities' lists; nothing scans the KB.
struct Guards {
  std::unordered_map<std::string, int> id;
  std::vector<std::string> names;
  std::vector<std::vector<const Fact*>> caveats, rules;
  std::vector<std::vector<const Fact*>> fidelity;  // per entity: optimizations stated about it that may change outputs
  std::vector<std::vector<const Edge*>> constraints;
  std::vector<char> stale;
  std::vector<std::vector<int>> caveat_gid, rule_gid, constraint_gid;  // each guardrail's number, parallel to its list
  std::vector<int> stale_gid;
  int ngids = 0;
  uint64_t serial = 0;  // tells thread-local scratch (walk marks, admission stamps) which tables it was sized for
  const Fact* base = nullptr;  // the KB's facts: dense per-fact tables below are indexed by f - base
  size_t nbase = 0;
  std::vector<RStr> rnames;                     // names, shared by the reasons that quote them
  std::vector<RStr> gtext, gev;                 // per guardrail number: the text and evidence its reasons quote
  std::unordered_map<std::string, uint32_t> word_id;  // the about words, numbered
  std::vector<uint32_t> about_off, about_w;     // per fact (current ones): about_words as numbers, sorted, in about_w[about_off[i] .. about_off[i+1])
  std::vector<char> about_ok;
  mutable std::vector<Qual> dense;  // per fact: its qualification, once computed (prime fills them in parallel)
  mutable std::vector<char> dense_ok;
  mutable bool primed_all = false;
  std::vector<int> up_off, up_to;  // entity n's upstream entities: up_to[up_off[n] .. up_off[n+1]), with the edges in up_edge
  std::vector<const Edge*> up_edge;
  struct Up { int entity, hops; double strength; bool measures; std::vector<const Edge*> via; };  // measures: a measures edge on the way
  // A guardrail on an upstream entity: 'c' caveat, 'r' rule, 'k' constraint, 's' stale; what states it; the walk step; its factor.
  struct Cand { char kind; const Fact* fact; const Edge* edge; int up; double factor; int gid; };
  mutable std::vector<std::vector<Up>> walks;
  mutable std::vector<std::vector<Cand>> cands;
  mutable std::vector<char> walked, listed;
  // Each guardrail numbered once when the tables are built (by kind and the id of what states it, or the stale entity's name),
  // so that a statement counts it once by a stamp per number instead of a set of strings.
  std::unordered_map<std::string, int> gids;
  mutable std::unordered_map<const Fact*, Qual> quals;  // qualifications of statements outside the KB's facts (sequential use)
  int of(const std::string& n) const { auto it = id.find(n); return it == id.end() ? -1 : it->second; }
};
// What a statement is about beyond its entities: its words without entity names, numbers and the words rules are phrased in.
// A rule qualifies a claim only when they share such a word ("must not exceed 300 ms" and "latency is 250 ms" share "ms";
// "Team Beta owns Checkout Service" shares nothing with it).
// A word that can say what a statement is about: not a number, nor one of the words rules are phrased in.
bool about_word(const std::string& w) {
  static actor::Lazy<const std::set<std::string>> stop_;
  const std::set<std::string>& stop = stop_([] { return std::set<std::string>{"must", "not", "never", "no", "do", "does", "don't", "should", "shall", "may", "can", "cannot",
                                             "always", "only", "exceed", "exceeds", "below", "above", "under", "over", "within", "at", "most",
                                             "least", "more", "less", "than", "be", "is", "are", "was", "were", "been", "the", "a", "an", "of",
                                             "to", "in", "on", "for", "with", "by", "and", "or", "it", "its", "now", "keep", "stay", "remain"}; });
  return !(w.size() < 2 || isdigit((unsigned char)w[0]) || stop.count(w));
}
// Without its text: its about-words' hashes, less those of its entities' names.
std::set<std::string> about_words(const Fact& f) {
  std::set<std::string> names;
  for (auto& e : f.ents) for (auto& w : words(e)) names.insert(f.feat ? hash_cut(word_hash(w)) : w);
  std::set<std::string> out;
  if (f.feat) {
    for (auto& p : f.feat->about) {
      std::string a = hash_cut(p.first), b = hash_cut(p.second);
      if (!names.count(a) && !names.count(b)) out.insert(std::move(b));
    }
    return out;
  }
  for (auto& w : words(f.text)) {
    if (!about_word(w)) continue;
    std::string a = abbr(w);
    if (names.count(w) || names.count(a)) continue;
    out.insert(a);
  }
  return out;
}
// A record without its statements' text (2.0). Each statement's claim becomes its wording token ("#" and the FNV-1a 64 of its
// text), and it gains "features": what the reasoner reads off the text, worked out from it here. They are:
// - its wording skeleton: the key hashed (it is only compared), its numbers and its negation as they are;
// - the words it is about, each word's hash (with its abbreviation's, when it has one), when it names entities (a rule
//   reaches a statement only through its entities);
// - whether it states a figure, and whether it says it updates one;
// - the conditions of cached state a change to it touches (touched_conditions), and the word that says it versions what it
//   feeds (gate_word), when it has them.
// The summary, questions and warnings are left out. The reasoner reasons over this record as it does over the text, except
// for searches in the text itself. Its hashes are `hex` digits wide: 16 before format 6, 12 (48 bits) in format 6's tables.
std::string jstr(const J& j);  // src/golden.cpp
std::vector<std::string> touched_conditions(const std::string& text);  // below: cached and derived state
std::string gate_word(const std::string& text);                        // below: loops
// A statement's features, from its text: what textless_record writes for it. named: it names entities.
J statement_features(const std::string& text, const Scope& scope, bool named, size_t hex) {
  const Skel k = skeleton(text, scope);
  J f;
  f.t = 'o';
  auto str = [](const std::string& v) { J j; j.t = 's'; j.s = v; return j; };
  auto boo = [](bool v) { J j; j.t = 'b'; j.d = v ? 1 : 0; return j; };
  f.o.push_back({"sk", str(word_hash(k.key).substr(0, hex))});
  f.o.push_back({"nums", str(k.nums)});
  f.o.push_back({"neg", boo(k.neg)});
  J about;
  about.t = 'a';
  std::set<std::pair<std::string, std::string>> seen;
  // Only a statement that names entities is ever about anything: a rule reaches a statement through its entities.
  for (auto& w : named ? words(text) : std::vector<std::string>()) {
    if (!about_word(w)) continue;
    std::pair<std::string, std::string> h{word_hash(w).substr(0, hex), word_hash(abbr(w)).substr(0, hex)};
    if (!seen.insert(h).second) continue;
    if (h.first == h.second) { about.a.push_back(str(h.first)); continue; }  // a word that is its own abbreviation: one hash
    J pr;
    pr.t = 'a';
    pr.a.push_back(str(h.first));
    pr.a.push_back(str(h.second));
    about.a.push_back(std::move(pr));
  }
  f.o.push_back({"about", std::move(about)});
  f.o.push_back({"quant", boo(std::any_of(text.begin(), text.end(), [](char ch) { return isdigit((unsigned char)ch) != 0; }))});
  f.o.push_back({"upd", boo(update_words(text))});
  const std::vector<std::string> touch = touched_conditions(text);
  if (!touch.empty()) {
    J t;
    t.t = 'a';
    for (auto& x : touch) t.a.push_back(str(x));
    f.o.push_back({"touch", std::move(t)});
  }
  const std::string gate = gate_word(text);
  if (!gate.empty()) f.o.push_back({"gate", str(gate)});
  return f;
}
// A statement's wording token: '#' and its text's hash, hex digits wide.
std::string wording_token(const std::string& text, size_t hex) { return "#" + word_hash(text).substr(0, hex); }
// A statement's scope, from its record's scope object.
Scope scope_of_json(const J& sc) {
  return Scope{sc.at("time_window").s, sc.at("region").s, sc.at("environment").s, sc.at("population").s, sc.at("condition").s, sc.at("client").s,
               sc.at("phase").s, sc.at("regime").s, sc.at("bottleneck").s};
}
// A record made text-free in place (an object already read). texts (optional): each statement entry's text, the sections in
// the record's order and each in its order; "" for an entry that was already text-free.
void textless_tree(J& r, size_t hex, std::vector<std::string>* texts) {
  // The summary, questions and warnings are the document's sentences; the reasoner reads none of them.
  r.o.erase(std::remove_if(r.o.begin(), r.o.end(), [](const std::pair<std::string, J>& kv) { return kv.first == "summary" || kv.first == "questions" || kv.first == "warnings"; }), r.o.end());
  for (auto& sec : r.o) {
    if (sec.first != "claims" && sec.first != "decisions" && sec.first != "caveats" && sec.first != "removed") continue;
    for (auto& c : sec.second.a) {
      if (c.t != 'o') continue;
      J* claim = nullptr;
      for (auto& kv : c.o) if (kv.first == "claim") claim = &kv.second;
      if (!claim || claim->t != 's' || c.at("features").t == 'o') { if (texts) texts->push_back(""); continue; }
      const std::string text = claim->s;
      const bool named = !c.at("entity_ids").a.empty() || !c.at("tags").a.empty();
      J f = statement_features(text, scope_of_json(c.at("scope")), named, hex);
      claim->s = wording_token(text, hex);
      c.o.push_back({"features", std::move(f)});
      if (texts) texts->push_back(text);
    }
  }
}
std::string textless_record(const std::string& record, size_t hex = 16, std::vector<std::string>* texts = nullptr) {
  Parser p(record);
  J r = p.all();
  if (!p.ok || r.t != 'o') return record;
  textless_tree(r, hex, texts);
  return jstr(r);
}
// A text as the knowledge reads it: its record, made text-free when the knowledge was (a hypothesis, a rule or a new version
// meets the statements in the same form).
namespace sk { std::string typed_record_json(const std::string& raw); }  // src/sketch.cpp
std::string analyzed_for(const KB& kb, const std::string& text, const std::string& ref) {
  const std::string raw = analyze_impl(text, ref);
  return kb.typed ? sk::typed_record_json(raw) : kb.textless ? textless_record(raw, kb.hash_hex) : raw;
}
// (reuses_state_from: state derived from another's carries its problems along)
bool flows_up(const std::string& p) { return p == "depends_on" || p == "uses" || p == "calls" || p == "reuses_state_from"; }       // problem flows object -> subject
bool flows_down(const std::string& p) { return p == "measures" || p == "part_of"; }                 // problem flows subject -> object
// The guardrails of the KB as it is (guards), or as it would be if entity `invalid` were stale or edge `drop` did not hold
// (impact.invalidate asks both).
std::shared_ptr<Guards> build_guards(KB& kb, const std::string& invalid, const Edge* drop) {
  Timer timer("guards.build");
  auto gp = std::make_shared<Guards>();
  Guards& g = *gp;
  auto node = [&](const std::string& n) { auto r = g.id.emplace(n, (int)g.names.size()); if (r.second) g.names.push_back(n); return r.first->second; };
  auto s = supersessions(kb);
  if (!invalid.empty()) s.stale.push_back(invalid);
  for (auto& c : kb.facts) if (c.current && (c.kind == "caveat" || c.modality == "rule")) for (auto& t : c.ents) node(t);
  auto risky = [](const Fact& c) { return c.current && applies_tradeoff(c) && c.tradeoff->fidelity != "lossless"; };
  for (auto& c : kb.facts) if (risky(c)) for (auto& t : c.ents) node(t);
  for (auto& e : kb.edges) if (&e != drop && (constraint_pred(e.pred) || flows_up(e.pred) || flows_down(e.pred)) && walkable(kb, e)) { node(e.subj); node(e.obj); }
  for (auto& t : s.stale) node(t);
  const size_t n = g.names.size();
  g.caveats.resize(n); g.rules.resize(n); g.fidelity.resize(n); g.constraints.resize(n); g.stale.assign(n, 0);
  for (auto& c : kb.facts) if (risky(c)) for (auto& t : c.ents) { auto& v = g.fidelity[g.id[t]]; if (v.empty() || v.back() != &c) v.push_back(&c); }
  g.walks.resize(n); g.cands.resize(n); g.walked.assign(n, 0); g.listed.assign(n, 0);
  for (auto& c : kb.facts) {
    if (!c.current) continue;
    auto* m = c.kind == "caveat" ? &g.caveats : c.modality == "rule" ? &g.rules : nullptr;
    if (m) for (auto& t : c.ents) { auto& v = (*m)[g.id[t]]; if (v.empty() || v.back() != &c) v.push_back(&c); }
  }
  std::vector<std::pair<int, std::pair<int, const Edge*>>> up;  // (entity, (upstream entity, edge)), in edge order
  for (auto& e : kb.edges) {
    if (&e == drop || !walkable(kb, e)) continue;
    if (constraint_pred(e.pred)) g.constraints[g.id[e.obj]].push_back(&e);  // "X constrains Y", "X blocks Y": Y is the one limited
    if (flows_up(e.pred)) up.push_back({g.id[e.subj], {g.id[e.obj], &e}});
    else if (flows_down(e.pred)) up.push_back({g.id[e.obj], {g.id[e.subj], &e}});
  }
  g.up_off.assign(n + 1, 0);
  for (auto& x : up) g.up_off[x.first + 1]++;
  for (size_t i = 0; i < n; i++) g.up_off[i + 1] += g.up_off[i];
  g.up_to.resize(up.size()); g.up_edge.resize(up.size());
  std::vector<int> fill(g.up_off.begin(), g.up_off.end() - 1);
  for (auto& x : up) { int k = fill[x.first]++; g.up_to[k] = x.second.first; g.up_edge[k] = x.second.second; }
  for (auto& t : s.stale) g.stale[g.id[t]] = 1;
  // Number the guardrails, in table order (deterministic).
  auto num = [&](char kind, const std::string& id) {
    std::string k(1, kind);
    k += id;
    return g.gids.emplace(std::move(k), (int)g.gids.size()).first->second;
  };
  g.caveat_gid.resize(n); g.rule_gid.resize(n); g.constraint_gid.resize(n); g.stale_gid.assign(n, -1);
  for (size_t t = 0; t < n; t++) {
    for (const Fact* x : g.caveats[t]) g.caveat_gid[t].push_back(num('c', x->id));
    for (const Fact* x : g.rules[t]) g.rule_gid[t].push_back(num('r', x->id));
    for (const Edge* e : g.constraints[t]) g.constraint_gid[t].push_back(num('e', e->id));
    if (g.stale[t]) g.stale_gid[t] = num('s', g.names[t]);
  }
  g.ngids = (int)g.gids.size();
  g.rnames.assign(g.names.begin(), g.names.end());
  g.gtext.resize(g.ngids); g.gev.resize(g.ngids);
  for (size_t t = 0; t < n; t++) {
    for (size_t j = 0; j < g.caveats[t].size(); j++) { const int k = g.caveat_gid[t][j]; if (!g.gev[k].p) { g.gtext[k] = g.caveats[t][j]->text; g.gev[k] = ev(*g.caveats[t][j]); } }
    for (size_t j = 0; j < g.rules[t].size(); j++) { const int k = g.rule_gid[t][j]; if (!g.gev[k].p) { g.gtext[k] = g.rules[t][j]->text; g.gev[k] = ev(*g.rules[t][j]); } }
    for (size_t j = 0; j < g.constraints[t].size(); j++) {
      const int k = g.constraint_gid[t][j];
      const Edge* e = g.constraints[t][j];
      if (!g.gev[k].p) { g.gtext[k] = e->subj + " " + e->pred + " " + e->obj; g.gev[k] = ev(*e); }
    }
  }
  static std::atomic<uint64_t> serials{0};
  g.serial = ++serials;
  // What each current statement is about (for rules), computed for all of them in parallel: qualification only reads it.
  g.base = kb.facts.data(); g.nbase = kb.facts.size();
  g.about_off.assign(g.nbase + 1, 0); g.about_ok.assign(g.nbase, 0);
  g.dense.resize(g.nbase); g.dense_ok.assign(g.nbase, 0);
  // A block of statements at a time: their words in parallel, then numbered in statement order.
  const size_t block = 4096;
  for (size_t a = 0; a < g.nbase; a += block) {
    const size_t z = std::min(g.nbase, a + block);
    std::vector<std::vector<std::string>> ws(z - a);
    actor::parallel_for(z - a, 256, [&](size_t b, size_t e) {
      for (size_t i = b; i < e; i++) {
        const Fact& f = kb.facts[a + i];
        if (!f.current) continue;
        auto w = about_words(f);
        ws[i].assign(w.begin(), w.end());
      }
    });
    for (size_t i = a; i < z; i++) {
      const size_t at = g.about_w.size();
      g.about_off[i] = (uint32_t)at;
      if (!kb.facts[i].current) continue;
      for (auto& w : ws[i - a]) g.about_w.push_back(g.word_id.emplace(w, (uint32_t)g.word_id.size()).first->second);
      std::sort(g.about_w.begin() + (long)at, g.about_w.end());
      g.about_ok[i] = 1;
    }
  }
  g.about_off[g.nbase] = (uint32_t)g.about_w.size();
  g.about_w.shrink_to_fit();
  return gp;
}
const Guards& guards(KB& kb) {
  if (!kb.d.guards) kb.d.guards = build_guards(kb, "", nullptr);
  return *kb.d.guards;
}
// Per-thread scratch for the guardrail kernels: visited marks for walks and admission stamps for guardrails, sized for one
// Guards (by its serial) and reset by bumping a generation, so kernels on different threads never share mutable state.
struct GScratch { uint64_t serial = 0; std::vector<unsigned> mark, stamp; unsigned gen = 0, sgen = 0; };
GScratch& scratch(const Guards& g) {
  thread_local GScratch s;
  if (s.serial != g.serial) { s.serial = g.serial; s.mark.assign(g.names.size(), 0); s.stamp.assign(g.ngids, 0); s.gen = s.sgen = 0; }
  return s;
}
// Upstream entities within 3 hops, nearest first (breadth first, each entity once; the start is not its own upstream).
// Computed once per entity: concurrently only for different entities (prime), afterwards read-only.
const std::vector<Guards::Up>& upstream(const Guards& g, int start) {
  auto& out = g.walks[start];
  if (g.walked[start]) return out;
  g.walked[start] = 1;
  GScratch& sc = scratch(g);
  const unsigned gen = ++sc.gen;
  sc.mark[start] = gen;
  std::vector<Guards::Up> frontier{{start, 0, 1.0, false, {}}};
  for (int h = 1; h <= 3 && !frontier.empty(); h++) {
    std::vector<Guards::Up> next;
    for (auto& f : frontier)
      for (int k = g.up_off[f.entity]; k < g.up_off[f.entity + 1]; k++) {
        const int x = g.up_to[k];
        if (sc.mark[x] == gen) continue;
        sc.mark[x] = gen;
        const Edge* e = g.up_edge[k];
        Guards::Up u{x, h, f.strength * e->weight, f.measures || e->pred == "measures", {}};
        u.via.reserve(f.via.size() + 1);
        u.via.push_back(e);  // edges read from the guardrail's entity towards the start
        u.via.insert(u.via.end(), f.via.begin(), f.via.end());
        next.push_back(std::move(u));
      }
    out.insert(out.end(), next.begin(), next.end());
    frontier = std::move(next);
  }
  return out;
}
// The guardrails on the entities upstream of `start`, in walk order and, per entity, in the order direct() lists them.
const std::vector<Guards::Cand>& candidates(const Guards& g, int start) {
  auto& out = g.cands[start];
  if (g.listed[start]) return out;
  g.listed[start] = 1;
  const auto& ups = upstream(g, start);
  for (size_t i = 0; i < ups.size(); i++) {
    const auto& u = ups[i];
    const double factor = 1 - 0.2 * std::pow(0.5, u.hops) * u.strength;
    const int t = u.entity;
    for (size_t j = 0; j < g.caveats[t].size(); j++) out.push_back({'c', g.caveats[t][j], nullptr, (int)i, factor, g.caveat_gid[t][j]});
    for (size_t j = 0; j < g.rules[t].size(); j++) out.push_back({'r', g.rules[t][j], nullptr, (int)i, factor, g.rule_gid[t][j]});
    for (size_t j = 0; j < g.constraints[t].size(); j++) out.push_back({'k', nullptr, g.constraints[t][j], (int)i, factor, g.constraint_gid[t][j]});
    if (g.stale[t]) out.push_back({'s', nullptr, nullptr, (int)i, factor, g.stale_gid[t]});
  }
  return out;
}
// What a statement is about, as the tables number its words: from the tables for the KB's current statements, else worked out
// into `tmp` (never cached, so kernels on any thread can call it; a word the tables never numbered is one no statement of
// theirs shares, and is left out).
struct Words { const uint32_t* p = nullptr; size_t n = 0; };
Words about_of(const Guards& g, const Fact& f, std::vector<uint32_t>& tmp) {
  if (&f >= g.base && &f < g.base + g.nbase && g.about_ok[&f - g.base]) {
    const size_t i = &f - g.base;
    return {g.about_w.data() + g.about_off[i], (size_t)(g.about_off[i + 1] - g.about_off[i])};
  }
  tmp.clear();
  for (auto& w : about_words(f)) { auto it = g.word_id.find(w); if (it != g.word_id.end()) tmp.push_back(it->second); }
  std::sort(tmp.begin(), tmp.end());
  return {tmp.data(), tmp.size()};
}
bool shares_words(const Guards& g, const Fact& a, const Fact& b) {
  const bool in_a = &a >= g.base && &a < g.base + g.nbase && g.about_ok[&a - g.base], in_b = &b >= g.base && &b < g.base + g.nbase && g.about_ok[&b - g.base];
  if (!in_a && !in_b) {  // neither is in the tables: their own words
    const auto x = about_words(a), y = about_words(b);
    for (auto& w : x) if (y.count(w)) return true;
    return false;
  }
  std::vector<uint32_t> ta, tb;
  const Words x = about_of(g, a, ta), y = about_of(g, b, tb);
  for (size_t i = 0, j = 0; i < x.n && j < y.n;) {
    if (x.p[i] == y.p[j]) return true;
    x.p[i] < y.p[j] ? i++ : j++;
  }
  return false;
}
bool quantitative(const Fact& f) { return f.feat ? f.feat->quant : std::any_of(f.text.begin(), f.text.end(), [](char c) { return isdigit((unsigned char)c); }); }
// Whether a guardrail applies to statement f (not the statement itself; a rule only about what f is about) and is new for it:
// a guardrail counts once per statement (stamped with the statement's generation).
bool admit(const Guards& g, const Fact& f, char kind, const Fact* x, const Edge* e, int id, unsigned gen) {
  unsigned& stamp = scratch(g).stamp[id];
  if (stamp == gen) return false;
  if ((kind == 'c' || kind == 'r') && (x->id == f.id || (kind == 'r' && !shares_words(g, *x, f)))) return false;
  if (kind == 'r' && f.budget && f.modality == "rule") return false;  // one budget does not make another less certain
  if (kind == 'k' && e->id == f.id) return false;
  stamp = gen;
  return true;
}
Reason make_reason(const Guards& g, char kind, int t, int gid) {
  if (kind == 'c') return {"caveat", g.rnames[t], g.gtext[gid], g.gev[gid]};
  if (kind == 'r') return {"rule", g.rnames[t], g.gtext[gid], g.gev[gid]};
  if (kind == 'k') return {"constraint", g.rnames[t], g.gtext[gid], g.gev[gid]};
  return {"stale", g.rnames[t], RStr(), RStr()};
}
// The guardrails on entity t itself, as reasons (factor 0.8): its caveats, the rules about what the fact is about, and the
// edges that constrain or block it (not the fact that states the edge).
void direct(const Guards& g, const Fact& f, int t, unsigned gen, std::vector<Reason>& rs) {
  for (size_t j = 0; j < g.caveats[t].size(); j++) { const Fact* x = g.caveats[t][j]; if (admit(g, f, 'c', x, nullptr, g.caveat_gid[t][j], gen)) rs.push_back(make_reason(g, 'c', t, g.caveat_gid[t][j])); }
  for (size_t j = 0; j < g.rules[t].size(); j++) { const Fact* x = g.rules[t][j]; if (admit(g, f, 'r', x, nullptr, g.rule_gid[t][j], gen)) rs.push_back(make_reason(g, 'r', t, g.rule_gid[t][j])); }
  for (size_t j = 0; j < g.constraints[t].size(); j++) { const Edge* e = g.constraints[t][j]; if (admit(g, f, 'k', nullptr, e, g.constraint_gid[t][j], gen)) rs.push_back(make_reason(g, 'k', t, g.constraint_gid[t][j])); }
  if (g.stale[t] && admit(g, f, 's', nullptr, nullptr, g.stale_gid[t], gen)) rs.push_back(make_reason(g, 's', t, g.stale_gid[t]));
}
std::vector<Reason> caveat_reasons(const Guards& g, const Fact& f, int* omitted = nullptr, int* direct_omitted = nullptr) {
  std::vector<Reason> rs;
  std::vector<int> ts;
  for (auto& name : f.ents) { int t = g.of(name); if (t >= 0) ts.push_back(t); }
  for (int t : ts) candidates(g, t);  // number every guardrail this statement can reach before stamping
  const unsigned gen = ++scratch(g).sgen;
  for (int t : ts) direct(g, f, t, gen, rs);  // each is stamped, so one left out below is not counted again as inherited
  if (direct_omitted) *direct_omitted = 0;
  if (rs.size() > kDirect) {
    auto rank = [](const Reason& r) { return r.type == "stale" ? 0 : r.type == "constraint" ? 1 : r.type == "rule" ? 2 : 3; };
    std::vector<size_t> keep(rs.size());
    for (size_t i = 0; i < keep.size(); i++) keep[i] = i;
    std::stable_sort(keep.begin(), keep.end(), [&](size_t a, size_t b) { return rank(rs[a]) < rank(rs[b]); });
    keep.resize(kDirect);
    std::sort(keep.begin(), keep.end());
    std::vector<Reason> kept;
    kept.reserve(kDirect);
    for (size_t i : keep) kept.push_back(std::move(rs[i]));
    if (direct_omitted) *direct_omitted = (int)(rs.size() - kDirect);
    rs = std::move(kept);
  }
  const bool quant = quantitative(f);
  std::vector<std::pair<const Guards::Cand*, int>> inh;  // admitted inherited guardrails (candidate, the fact's entity), walk order
  for (int t : ts) {
    const auto& ups = upstream(g, t);
    for (auto& c : candidates(g, t)) {
      const auto& u = ups[c.up];
      // What qualifies a measurement qualifies the figures it produces, not every statement about the measured thing.
      if ((!quant && u.measures) || !admit(g, f, c.kind, c.fact, c.edge, c.gid, gen)) continue;
      inh.push_back({&c, t});
    }
  }
  std::vector<size_t> keep(inh.size());
  for (size_t i = 0; i < keep.size(); i++) keep[i] = i;
  if (keep.size() > kInherited) {
    std::nth_element(keep.begin(), keep.begin() + kInherited, keep.end(), [&](size_t a, size_t b) {
      return inh[a].first->factor != inh[b].first->factor ? inh[a].first->factor < inh[b].first->factor : a < b; });
    keep.resize(kInherited);
    std::sort(keep.begin(), keep.end());  // listed in walk order
  }
  if (omitted) *omitted = (int)(inh.size() - keep.size());
  for (size_t i : keep) {
    const Guards::Cand& c = *inh[i].first;
    const auto& u = upstream(g, inh[i].second)[c.up];
    Reason r = make_reason(g, c.kind, u.entity, c.gid);
    r.hops = u.hops; r.applies_to = g.rnames[inh[i].second]; r.via = u.via; r.factor = c.factor; r.strength = u.strength;
    rs.push_back(std::move(r));
  }
  return rs;
}
// What a quality or gain claim rests on: a targeted evaluation counts in full; a public benchmark, a synthetic one, a vendor's
// figure or nothing stated discount it (the workload it matters for was not measured).
double evidence_factor(const std::string& kind) {
  return kind == "targeted" ? 1 : kind == "public_benchmark" ? 0.9 : kind == "synthetic" ? 0.85 : kind == "vendor_claim" ? 0.8 : 0.75;
}
bool quality_claim(const Fact& f) {
  if (f.modality == "rule") return false;
  if (f.evidence && f.evidence->claim == "quality") return true;
  return std::any_of(f.qty.begin(), f.qty.end(), [](const Qty& x) { return x.about == "quality"; });
}
// The trade-off guardrails of a statement: its own evidence, and, for a claim about output quality, every optimization on its
// entities that may change outputs (degraded 0.85, unknown 0.9, a bounded delta 0.95).
void tradeoff_reasons(const Guards& g, const Fact& f, std::vector<Reason>& rs) {
  if (f.evidence && f.evidence->kind != "targeted")
    rs.push_back({"evidence", f.ents.empty() ? "" : f.ents[0], f.evidence->claim + " claim resting on " + f.evidence->kind + (f.evidence->name.empty() ? "" : " (" + f.evidence->name + ")"),
                  ev(f), 0, "", {}, evidence_factor(f.evidence->kind)});
  // A quality figure from a targeted eval measured the optimized system itself: the optimization's fidelity is already in it.
  if (!quality_claim(f) || (f.evidence && f.evidence->kind == "targeted")) return;
  std::set<const Fact*> seen;
  for (auto& name : f.ents) {
    const int t = g.of(name);
    if (t < 0) continue;
    for (const Fact* x : g.fidelity[t]) {
      if (x == &f || !seen.insert(x).second) continue;
      const std::string& fi = x->tradeoff->fidelity;
      rs.push_back({"fidelity", name, join(x->tradeoff->opts, ", ") + " (" + fi + "): " + x->text, ev(*x), 0, "", {},
                    fi == "degraded" ? 0.85 : fi == "unknown" ? 0.9 : 0.95});
    }
  }
}
// In the QPU space: the confidence and every factor as one qubit each, read off one amplitude (src/qreason.cpp).
double qr_guard_product(double base, const std::vector<Reason>& rs);
Qual qualify_now(const Guards& g, const Fact& f) {
  Qual r;
  r.f = &f;
  r.base = f.conf;
  r.reasons = caveat_reasons(g, f, &r.omitted, &r.direct_omitted);
  tradeoff_reasons(g, f, r.reasons);
  double c = f.conf;
  if (qr::amp) c = qr_guard_product(f.conf, r.reasons);
  else for (auto& x : r.reasons) c *= x.factor;
  r.conf = std::max(0.05, std::round(c * 1000) / 1000);
  return r;
}
// A statement's qualification depends only on the guardrail tables, which live until the knowledge changes: computed once.
const Qual& qualify(const Guards& g, const Fact& f) {
  if (&f >= g.base && &f < g.base + g.nbase) {
    const size_t i = &f - g.base;
    if (!g.dense_ok[i]) { g.dense[i] = qualify_now(g, f); g.dense_ok[i] = 1; }
    return g.dense[i];
  }
  auto it = g.quals.find(&f);
  return it != g.quals.end() ? it->second : g.quals.emplace(&f, qualify_now(g, f)).first->second;
}
// The fused guardrail kernel: qualifies many statements at once. Pass 1 walks upstream from every entity they name and lists
// the guardrails each walk reaches (one entity per task); pass 2 runs admission and the confidence product for every statement
// (one statement per task), into the dense table qualify() then reads. Both passes write only their own slots; no locks.
void prime(const Guards& g, const std::vector<const Fact*>& fs) {
  std::vector<int> ts;
  std::vector<char> seen(g.names.size(), 0);
  std::vector<const Fact*> todo;
  for (const Fact* f : fs) {
    if (f < g.base || f >= g.base + g.nbase || g.dense_ok[f - g.base]) continue;
    todo.push_back(f);
    for (auto& name : f->ents) { int t = g.of(name); if (t >= 0 && !seen[t] && !g.listed[t]) { seen[t] = 1; ts.push_back(t); } }
  }
  actor::parallel_for(ts.size(), 16, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) candidates(g, ts[i]); });
  actor::parallel_for(todo.size(), 64, [&](size_t b, size_t e) {
    for (size_t i = b; i < e; i++) { const size_t k = todo[i] - g.base; g.dense[k] = qualify_now(g, *todo[i]); g.dense_ok[k] = 1; }
  });
}
// The guardrail tables with every current statement qualified (audit, select and listings read them all).
const Guards& qualified(KB& kb) {
  const Guards& g = guards(kb);
  if (!g.primed_all) {
    std::vector<const Fact*> cur;
    for (auto& f : kb.facts) if (f.current) cur.push_back(&f);
    prime(g, cur);
    g.primed_all = true;
  }
  return g;
}
std::string reason_json(const Reason& x) {
  std::string o = "{\"type\":" + q(x.type) + ",\"entity\":" + q(x.entity) + (x.text.empty() ? "" : ",\"text\":" + q(x.text)) + (x.evidence.empty() ? "" : ",\"evidence\":" + x.evidence) +
                  ",\"factor\":" + num(std::round(x.factor * 10000) / 10000);
  if (x.hops) {
    std::vector<std::string> via;
    for (const Edge* e : x.via) via.push_back("{\"edge\":" + q(e->subj + " " + e->pred + " " + e->obj) + ",\"weight\":" + num(e->weight) + ",\"evidence\":" + ev(*e) + "}");
    o += ",\"inherited\":true,\"hops\":" + std::to_string(x.hops) + ",\"applies_to\":" + q(x.applies_to) + ",\"via\":" + arr(via);
  }
  return o + "}";
}
std::string js(const Qual& r) {
  std::vector<std::string> rs;
  for (auto& x : r.reasons) rs.push_back(reason_json(x));
  return "{\"fact\":" + js(*r.f) + ",\"base_confidence\":" + num(r.base) + ",\"effective_confidence\":" + num(r.conf) + ",\"confidence\":" + num(r.conf) +
         ",\"qualified\":" + (rs.empty() ? "false" : "true") + ",\"reasons\":" + arr(rs) + ",\"inherited_omitted\":" + std::to_string(r.omitted) +
         (r.direct_omitted ? ",\"direct_omitted\":" + std::to_string(r.direct_omitted) : "") + ",\"evidence\":" + ev(*r.f) + "}";
}

// ---- rule violations: statements whose quantities break a rule's bound ----
// A rule with a quantity ("Latency of Checkout Service must not exceed 300 ms", "Do not cache past 15 minutes") allows an
// interval of values: its comparator, turned around when the rule forbids ("do not ... past 15 minutes" allows <= 15 min). A
// statement (observed, decided or proposed; not a change "by 60%") with a quantity in the same base unit breaks it when the
// two are about the same thing: the same measured attribute (latency, ttl, ...) when both name one, and a shared entity when
// the rule names entities or either names no attribute; and their scopes do not exclude each other. The statement's own
// interval ("30 minutes", "up to 30 minutes", "over 300 ms") decides how: outside the allowed one entirely (definite) or only
// in part (possible). When only one side names its attribute ("Checkout Service must not exceed 300 ms" and "a 10-minute
// cache TTL"), they may measure different things: possible at most.
struct Interval { double lo = -INFINITY, hi = INFINITY; bool lo_open = false, hi_open = false; };
Interval interval_of(const std::string& cmp, double v) {
  Interval i;
  if (cmp == "=") i.lo = i.hi = v;
  else if (cmp == "<=") i.hi = v;
  else if (cmp == "<") { i.hi = v; i.hi_open = true; }
  else if (cmp == ">=") i.lo = v;
  else if (cmp == ">") { i.lo = v; i.lo_open = true; }
  return i;
}
// The comparator a denial means: "not over 300 ms" is <= 300 ms. "" for "not exactly", which bounds nothing.
std::string flip_cmp(const std::string& c) { return c == ">" ? "<=" : c == ">=" ? "<" : c == "<" ? ">=" : c == "<=" ? ">" : ""; }
bool below(double a, bool a_open, double b, bool b_open) { return a < b || (a == b && (a_open || b_open)); }  // a's end before b's start
bool disjoint(const Interval& x, const Interval& y) { return below(x.hi, x.hi_open, y.lo, y.lo_open) || below(y.hi, y.hi_open, x.lo, x.lo_open); }
bool inside(const Interval& x, const Interval& y) {  // x within y
  const bool lo_ok = x.lo > y.lo || (x.lo == y.lo && (!y.lo_open || x.lo_open));
  const bool hi_ok = x.hi < y.hi || (x.hi == y.hi && (!y.hi_open || x.hi_open));
  return lo_ok && hi_ok;
}
bool scopes_meet(const Fact& a, const Fact& b) {
  if (a.ctx != b.ctx) return false;  // a rule binds the statements of its own context only
  for (auto d : {&Scope::region, &Scope::env, &Scope::client, &Scope::pop, &Scope::cond, &Scope::phase, &Scope::regime})
    if (!(a.scope->*d).empty() && !(b.scope->*d).empty() && lower(a.scope->*d) != lower(b.scope->*d)) return false;
  return same_slice(slice(a), slice(b));
}
// Whether a rule binds a statement (kernel GATE): bit 0 the statement is the rule, 1 both name what they measure, 2 they name
// the same, 3 the rule names entities, 4 they share one, 5 their scopes meet. Output: 1 the rule binds it.
uint32_t gate_rule(uint32_t x) {
  using qr::at;
  if (at(x, 0) || (at(x, 1) && !at(x, 2))) return 0;
  if ((at(x, 3) || !at(x, 1)) && !at(x, 4)) return 0;
  return at(x, 5);
}
// The bound itself (kernel BOUND): bits 0-2 the rule's comparator, 3 the rule is a denial ("must not exceed"), 4-6 the
// statement's comparator, 7 the statement is a denial, 8-9 the order of the statement's figure to the rule's (0 equal, 1 below,
// 2 above), 10 one of them does not say what it measures. Output: bit 0 both comparators bound something, 1 the statement
// holds (its interval lies within the allowed one), 2 a definite violation (the intervals are disjoint and both say what they
// measure); neither 1 nor 2: a possible violation. Comparators: 0 none, 1 =, 2 <, 3 <=, 4 >, 5 >=, 6 anything else.
const char* const kCmp[] = {"", "=", "<", "<=", ">", ">=", "~", "~"};
uint32_t cmp_code(const std::string& c) {
  for (uint32_t i = 0; i < 6; i++) if (c == kCmp[i]) return i;
  return 6;
}
uint32_t bound_of(const std::string& rc, bool rneg, double vr, const std::string& sc, bool sneg, double vs, bool unstated) {
  const std::string allowed = rneg ? flip_cmp(rc) : rc, got_c = sneg ? flip_cmp(sc) : sc;
  if (allowed.empty() || got_c.empty()) return 0;
  const Interval ok = interval_of(allowed, vr), got = interval_of(got_c, vs);
  if (inside(got, ok)) return 3;
  return 1 | qr::bit(disjoint(got, ok) && !unstated, 2);
}
uint32_t bound_rule(uint32_t x) {
  const uint32_t ord = x >> 8 & 3;
  return bound_of(kCmp[x & 7], qr::at(x, 3), 0, kCmp[x >> 4 & 7], qr::at(x, 7), ord == 1 ? -1 : ord == 2 ? 1 : 0, qr::at(x, 10));
}
// The kernel reads the order of the two figures, which is all the intervals depend on while both are finite (always, for a
// parsed figure); a figure that is not finite is checked on its value.
// The BOUND kernel's input bits for two finite figures (bit 31 set), or the classical verdict for a figure that is not finite
// (bit 30 set, verdict in bits 0-2): what a rule lane of the QPU pipeline replays.
uint32_t bound_input(const Qty& rq, bool rneg, const Qty& sq, bool sneg, bool unstated) {
  if (!std::isfinite(rq.base) || !std::isfinite(sq.base)) return 1u << 30 | bound_of(rq.cmp, rneg, rq.base, sq.cmp, sneg, sq.base, unstated);
  const uint32_t ord = sq.base < rq.base ? 1 : sq.base > rq.base ? 2 : 0;
  return 1u << 31 | cmp_code(rq.cmp) | qr::bit(rneg, 3) | cmp_code(sq.cmp) << 4 | qr::bit(sneg, 7) | ord << 8 | qr::bit(unstated, 10);
}
uint32_t bound(const Qty& rq, bool rneg, const Qty& sq, bool sneg, bool unstated) {
  const uint32_t x = bound_input(rq, rneg, sq, sneg, unstated);
  return x >> 31 ? qr::decide(qr::BOUND, x & 0x7ff, bound_rule) : x & 7;
}
struct Violation { const Fact *rule, *stmt; const Qty *rq, *sq; std::string allowed, certainty; std::vector<std::string> ents; bool unstated = false; };
// A statement or rule a later one replaced (the older side of an update: "Latency is now 250 ms") neither breaks nor sets a bound.
// held (optional) gets the statements a rule binds that are within its bound (certainty "holds"), for the rule builder.
std::vector<Violation> rule_violations(const std::vector<const Fact*>& facts, const Scan& sc, std::vector<Violation>* held = nullptr) {
  Timer timer("rules.check");
  std::vector<Violation> out;
  std::unordered_set<const Fact*> replaced;
  for (auto& o : sc.overrides) replaced.insert(o.older);
  std::unordered_map<std::string, std::vector<std::pair<const Fact*, const Qty*>>> by_unit;  // statements' quantities by base unit
  for (const Fact* f : facts) {
    if (f->kind == "caveat" || replaced.count(f) || !(f->modality == "observed" || f->modality == "decided" || f->modality == "proposal")) continue;
    for (auto& x : f->qty) if (!x.delta) by_unit[x.base_unit].push_back({f, &x});
  }
  // One task per rule: each rule is checked against the statements with figures in its unit, in parallel; results gathered in
  // rule order (the order a sequential pass gives).
  std::vector<const Fact*> rules;
  for (const Fact* r : facts) if (r->modality == "rule" && !replaced.count(r)) rules.push_back(r);
  std::vector<std::vector<Violation>> per(rules.size()), per_held(held ? rules.size() : 0);
  actor::parallel_for(rules.size(), 4, [&](size_t rb, size_t re) {
  for (size_t ri = rb; ri < re; ri++) {
    const Fact* r = rules[ri];
    auto& out = per[ri];
    for (auto& rq : r->qty) {
      if (rq.delta || (r->budget && rq.text != r->budget->qty)) continue;  // a budget's margin ("with 20% headroom") bounds nothing
      const std::string allowed = r->negation.empty() ? rq.cmp : flip_cmp(rq.cmp);
      if (allowed.empty()) continue;  // bounds nothing (BOUND says so for every statement; skipped before the join)
      auto it = by_unit.find(rq.base_unit);
      if (it == by_unit.end()) continue;
      for (auto& [s, sq] : it->second) {
        std::vector<std::string> shared;
        if (s != r) for (auto& e : r->ents) if (has_ent(*s, e)) shared.push_back(e);
        const bool named = !rq.about.empty() && !sq->about.empty();
        uint32_t gx = qr::bit(s == r, 0) | qr::bit(named, 1) | qr::bit(rq.about == sq->about, 2) | qr::bit(!r->ents.empty(), 3) | qr::bit(!shared.empty(), 4);
        if (gate_rule(gx | 32)) gx |= qr::bit(scopes_meet(*r, *s), 5);  // (read only when it can decide)
        const uint32_t binds = qr::decide(qr::GATE, gx, gate_rule);
        const bool unstated = rq.about.empty() != sq->about.empty();
        if (qr::lanes) qr::lane(qr::GATE, gx, binds, r, s, bound_input(rq, !r->negation.empty(), *sq, !s->negation.empty(), unstated), sq);
        if (!binds) continue;
        const uint32_t o = bound(rq, !r->negation.empty(), *sq, !s->negation.empty(), unstated);
        if (!(o & 1)) continue;
        if (o & 2) { if (held) per_held[ri].push_back({r, s, &rq, sq, allowed, "holds", shared, unstated}); continue; }
        out.push_back({r, s, &rq, sq, allowed, qr::at(o, 2) ? "definite" : "possible", shared, unstated});
      }
    }
  }
  });
  for (auto& v : per) out.insert(out.end(), std::make_move_iterator(v.begin()), std::make_move_iterator(v.end()));
  for (auto& v : per_held) held->insert(held->end(), std::make_move_iterator(v.begin()), std::make_move_iterator(v.end()));
  return out;
}
std::vector<Violation> rule_violations(KB& kb) {
  std::vector<const Fact*> cur;
  for (auto& f : kb.facts) if (f.current) cur.push_back(&f);
  return rule_violations(cur, scan(kb));
}
std::string violation_key(const Violation& v) { return v.rule->source + "|" + v.rule->id + "|" + v.stmt->source + "|" + v.stmt->id + "|" + v.sq->text; }
std::string js(const Violation& v) {
  const std::string unit = v.rq->base_unit;
  std::string why = v.sq->text + " (" + num(v.sq->base) + " " + unit + ") " + (v.certainty == "definite" ? "breaks" : "may break") + " \"" + v.rule->text +
                          "\" (allowed " + v.allowed + " " + num(v.rq->base) + " " + unit + ")" +
                          (!v.unstated ? "" : v.rq->about.empty() ? "; the rule does not say what it bounds" : "; the statement does not say what it measures");
  if (v.certainty == "holds") why = v.sq->text + " (" + num(v.sq->base) + " " + unit + ") is within \"" + v.rule->text + "\" (allowed " + v.allowed + " " + num(v.rq->base) + " " + unit + ")";
  return "{\"certainty\":" + q(v.certainty) + ",\"about\":" + q(!v.rq->about.empty() ? v.rq->about : v.sq->about) +
         ",\"attribute\":" + q(v.unstated ? "unstated" : v.rq->about.empty() ? "none" : "same") + ",\"entities\":" + strs(v.ents) +
         ",\"allowed\":{\"comparator\":" + q(v.allowed) + ",\"base_value\":" + num(v.rq->base) + ",\"base_unit\":" + q(unit) + "},\"rule\":" + side(v.rule) +
         ",\"rule_quantity\":" + qty_json(*v.rq) + ",\"statement\":" + side(v.stmt) + ",\"quantity\":" + qty_json(*v.sq) + ",\"explanation\":" + q(why) + "}";
}
std::string rule_violations_json(KB& kb, const std::string& ent_arg) {
  Timer timer("rule_violations");
  const std::string ent = ent_arg.empty() ? "" : lookup(kb, ent_arg);
  std::vector<std::string> o;
  int definite = 0;
  for (auto& v : rule_violations(kb)) {
    if ((!ent.empty() && !has_ent(*v.rule, ent) && !has_ent(*v.stmt, ent)) || !in_ws(kb, v.stmt->ctx)) continue;
    definite += v.certainty == "definite";
    o.push_back(js(v));
  }
  return "{\"violations\":" + arr(o) + ",\"count\":" + std::to_string(o.size()) + ",\"definite\":" + std::to_string(definite) + "}";
}

// ---- rule / budget builder: a constraint from fields, written as .syn, read as a bound, previewed on the KB ----
// rule.templates lists starting points (SLA latency, error rate, availability, cache TTL, retention cap, inference budgets),
// each with its .syn program. rule.build takes the fields as a JSON object {entity, metric, bound, value, unit, region, env,
// phase, client, headroom} and returns its .syn line and program (`source`, stored as rules/<slug>.syn), the sentence the
// analyzer reads the line as (`text`), how it reads it (attribute, comparator, base value and unit, scope, budget), whether that
// is a bound the checker can hold figures to, and what the rule would do to the current statements of the active workspace:
// which it breaks (definite or possible) and which it holds, plus the rules already bounding the same thing. Nothing is
// stored: the preview runs on a copy of the KB. bound: max (must not exceed), min (must be at least), below (must stay
// below), above (must stay above), budget (a cap worded as a budget, with optional headroom) or floor (a minimum, as
// "The minimum eval score for ... is ..."); bound_sentence and bound_syn (src/formats.cpp) word them.
struct RuleTemplate { const char *id, *label, *group, *ws, *entity, *metric, *bound, *value, *unit, *region, *phase, *headroom, *note; };
const RuleTemplate kRuleTemplates[] = {
    {"sla-latency", "Latency SLA", "SLA", "main", "Checkout Service", "latency", "max", "200", "ms", "", "", "", "A ceiling on a measured latency: figures above it break the rule."},
    {"error-rate", "Error-rate SLO", "SLA", "main", "Payment Gateway", "error rate", "below", "4", "%", "", "", "", "Scoped figures (US, EU) are each held to it."},
    {"availability", "Availability floor", "SLA", "main", "Ledger DB", "availability", "min", "99.9", "%", "", "", "", "A floor: figures below it break the rule."},
    {"cache-ttl", "Cache TTL cap", "TTL", "main", "Checkout Service", "cache TTL", "max", "20", "minutes", "", "", "", "Units are normalized: a 30-minute TTL breaks 20 minutes."},
    {"retention", "Retention cap (compliance)", "Compliance", "main", "Audit Logs", "retention", "max", "90", "days", "EU", "", "", "A regional cap binds statements in that region (or with none)."},
    {"ttft-budget", "p99 TTFT budget", "Inference", "inference", "Llama Server", "p99 TTFT", "budget", "200", "ms", "", "", "10", "A budget is a cap with optional headroom; the budget report weighs it too."},
    {"vram-floor", "VRAM headroom floor", "Inference", "inference", "Llama Server", "VRAM headroom", "min", "25", "%", "", "", "", "Memory headroom as a floor."},
    {"throughput-floor", "Decode throughput floor", "Inference", "inference", "Llama Server", "decode throughput", "above", "1,000", "tokens/s", "", "decode", "", "Phase-scoped: binds decode figures only."},
    {"eval-floor", "Minimum eval score", "Inference", "inference", "Llama Server", "eval score", "floor", "0.95", "", "", "", "", "A quality gate for the retraining loop."},
};
Bound template_bound(const RuleTemplate& t) { return Bound{t.entity, t.metric, t.bound, t.value, t.unit, t.region, "", t.phase, "", t.headroom}; }
std::string rule_templates_json() {
  std::vector<std::string> o;
  for (auto& t : kRuleTemplates)
    o.push_back("{\"id\":" + q(t.id) + ",\"label\":" + q(t.label) + ",\"group\":" + q(t.group) + ",\"workspace\":" + q(t.ws) + ",\"entity\":" + q(t.entity) +
                ",\"metric\":" + q(t.metric) + ",\"bound\":" + q(t.bound) + ",\"value\":" + q(t.value) + ",\"unit\":" + q(t.unit) + ",\"region\":" + q(t.region) +
                ",\"phase\":" + q(t.phase) + ",\"headroom\":" + q(t.headroom) + ",\"note\":" + q(t.note) + ",\"syn\":" + q(bound_program(template_bound(t), t.ws)) + "}");
  return arr(o);
}
Bound rule_fields(const J& in) {
  auto f = [&](const char* k) { return trim(in.at(k).s); };
  return Bound{f("entity"), f("metric"), f("bound"), f("value"), f("unit"), f("region"), f("env"), f("phase"), f("client"), f("headroom")};
}
std::string rule_sentence(const J& in, std::vector<std::string>& issues) { return bound_sentence(rule_fields(in), issues); }
std::string rule_build_json(KB& kb, const std::string& arg) {
  Timer timer("rule.build");
  Parser p(arg);
  const J in = p.all();
  if (!p.ok || in.t != 'o') return "{\"error\":\"rule.build takes a JSON object of fields\"}";
  std::vector<std::string> issues;
  const Bound fields = rule_fields(in);
  const std::string text = bound_sentence(fields, issues);
  const std::string ws = kb.active_ws == "*" ? "main" : kb.active_ws;
  std::string slug;
  for (char c : lower(trim(in.at("entity").s) + "-" + trim(in.at("metric").s))) if (isalnum((unsigned char)c)) slug += c; else if (!slug.empty() && slug.back() != '-') slug += '-';
  while (!slug.empty() && slug.back() == '-') slug.pop_back();
  // The rule is stored as .syn: its line, read as the sentence above, cited at that line.
  const std::string ref = "rules/" + (slug.empty() ? std::string("rule") : slug) + ".syn";
  const std::string line = bound_syn(fields), source = bound_program(fields, ws);
  for (auto& is : syn_parse(source).issues) issues.push_back(".syn line " + std::to_string(is.line) + ": " + is.msg);
  const std::string rec_json = analyzed_for(kb, source, ref);
  Parser rp(rec_json);
  const J rec = rp.val();
  // How the analyzer read it: the rule statement and its bound.
  const J* rule = nullptr;
  for (const char* sec : {"claims", "decisions"})
    for (auto& c : rec.at(sec).a) if (!rule && c.at("modality").s == "rule") rule = &c;
  std::string bound = "null", attr;
  bool ok = false;
  if (!rule) issues.push_back("The analyzer does not read this as a rule: reword it with must not exceed, must be at least, or as a budget.");
  else {
    const J* qx = nullptr;
    for (auto& x : rule->at("quantities").a) if (!qx && x.at("comparator").s != "" && x.at("comparator").s != "=" ) qx = &x;
    if (!qx) for (auto& x : rule->at("quantities").a) if (!qx) qx = &x;
    if (!qx) issues.push_back("The rule has no figure the checker can hold statements to.");
    else {
      const std::string about = attr = qx->at("about").s;
      const bool neg = !rule->at("negation").s.empty();
      const std::string allowed = neg ? flip_cmp(qx->at("comparator").s) : qx->at("comparator").s;
      ok = !allowed.empty() && allowed != "=";
      if (!ok) issues.push_back("The figure has no comparator: it states a value, not a bound.");
      if (about.empty()) issues.push_back("The analyzer could not tell what the figure measures: breaches can only be possible, not definite.");
      std::string sc = "{";
      for (auto& kv : rule->at("scope").o) sc += std::string(sc.size() > 1 ? "," : "") + q(kv.first) + ":" + q(kv.second.s);
      sc += "}";
      bound = "{\"attribute\":" + q(about) + ",\"comparator\":" + q(allowed) + ",\"quantity\":" + q(qx->at("text").s) + ",\"base_value\":" + num(qx->at("base_value").d) +
              ",\"base_unit\":" + q(qx->at("base_unit").s) + ",\"scope\":" + sc + ",\"budget\":" + (rule->at("budget").t == 'o' ? "true" : "false") + "}";
    }
  }
  // What it would do: on a copy of the KB with the rule added as its own source, every statement it binds.
  std::vector<std::string> breaks, holds, existing;
  int definite = 0;
  if (rec.t == 'o') {
    KB tmp = kb;
    tmp.active_ws = kb.active_ws;
    add_record(tmp, rec, "", 0);
    std::vector<const Fact*> cur;
    for (auto& f : tmp.facts) if (f.current) cur.push_back(&f);
    std::vector<Violation> held;
    for (auto& v : rule_violations(cur, scan(tmp), &held)) {
      if (v.rule->source != ref || !in_ws(tmp, v.stmt->ctx)) continue;
      definite += v.certainty == "definite";
      breaks.push_back(js(v));
    }
    std::set<std::string> seen;
    for (auto& v : held) if (v.rule->source == ref && in_ws(tmp, v.stmt->ctx) && seen.insert(v.stmt->source + "|" + v.stmt->id + "|" + v.sq->text).second) holds.push_back(js(v));
    // Rules already bounding the same attribute of the same entity (in the same workspace).
    if (rule) {
      const std::string ent = lookup(kb, trim(in.at("entity").s));
      for (auto& f : kb.facts) {
        if (!f.current || f.modality != "rule" || f.source == ref || !in_ws(kb, f.ctx)) continue;
        bool same_attr = false;
        for (auto& x : f.qty) same_attr |= !attr.empty() && x.about == attr && !x.delta && (!f.budget || x.text == f.budget->qty);
        if (same_attr && (f.ents.empty() || has_ent(f, ent))) existing.push_back("{\"text\":" + q(f.text) + ",\"source\":" + q(f.source) + "}");
      }
    }
  }
  const int possible = (int)breaks.size() - definite;
  std::string summary = !ok ? "Not a bound the checker can use yet." :
      breaks.empty() && holds.empty() ? "Binds no current statement yet: state a figure for it and the checker will hold it to this bound." :
      "Breaks " + std::to_string(definite) + " statement(s) definitely" + (possible ? ", may break " + std::to_string(possible) : "") + "; within the bound: " + std::to_string(holds.size()) + ".";
  return "{\"text\":" + q(text) + ",\"syn\":" + q(line) + ",\"ref\":" + q(ref) + ",\"workspace\":" + q(ws) + ",\"source\":" + q(source) + ",\"recognized\":" + (ok ? "true" : "false") +
         ",\"bound\":" + bound + ",\"issues\":" + strs(issues) + ",\"breaks\":" + arr(breaks) + ",\"definite\":" + std::to_string(definite) + ",\"possible\":" + std::to_string(possible) +
         ",\"holds\":" + arr(holds) + ",\"existing\":" + arr(existing) + ",\"summary\":" + q(summary) + "}";
}

// ---- conflict lifecycle: when each conflict opened and how it closed, across commits ----
// A statement lives from the record version that added it until the version that retired it. Two statements can only have
// conflicted while both lived, so the pair rules of the current scan run once over every statement ever ingested (bucketed by
// wording skeleton, as there) and over every edge (relation clashes). For each conflict: the commit that opened it (the later
// of the versions that introduced its sides), the commit that introduced each side, and its status: open (both sides current,
// nothing settles it), resolved (a later statement overrides a side or retracts its relation: settled at that commit, and
// still settled now when both sides are current), closed (a side was retired: a later version of its source no longer says
// it), or context_difference (scope or modality explain it).
std::string conflict_history(KB& kb, const std::string& ent_arg) {
  Timer timer("conflicts.history");
  const std::string ent = ent_arg.empty() ? "" : lookup(kb, ent_arg);
  std::unordered_map<long, std::pair<std::string, long>> ver;  // record version -> (commit, time)
  for (auto& kv : kb.vers) for (auto& v : kv.second) ver[v.seq] = {v.commit, v.time};
  auto at = [&](long seq) {
    auto it = ver.find(seq);
    return it == ver.end() ? std::string("null") : "{\"commit\":" + q(it->second.first) + ",\"time\":" + num((double)it->second.second) + "}";
  };
  std::unordered_map<std::string, std::vector<Fact*>> buckets;
  std::vector<std::string> order;  // bucket keys in first-fact order, for a deterministic result
  for (auto& f : kb.facts) {
    if (f.kind == "caveat") continue;
    if (!f.sk_ok) { f.sk = skel_of(f); f.sk_ok = true; }
    auto& b = buckets[bucket_key(f)];
    if (b.empty()) order.push_back(bucket_key(f));
    b.push_back(&f);
  }
  struct Life { Conf c; long opened, closed; const Fact* by = nullptr; const char* how = ""; long settled = kForever; };
  struct Ovr { const Fact *older, *newer; long from, to; const char* kind; };
  std::vector<Life> lives;
  std::vector<Ovr> ovrs;
  std::unordered_set<std::string> met;
  auto pair_key = [](const Fact* x, const Fact* y) { return x < y ? x->source + x->id + "|" + y->source + y->id : y->source + y->id + "|" + x->source + x->id; };
  for (auto& key : order) {
    auto& b = buckets[key];
    for (size_t x = 0; x < b.size(); x++)
      for (size_t y = x + 1; y < b.size(); y++) {
        const Fact &a = *b[x], &c = *b[y];
        const long lo = std::max(a.seq, c.seq), hi = std::min(a.until, c.until);
        if (lo >= hi) continue;  // never both current
        bool share = false;
        for (auto& t : a.ents) share = share || has_ent(c, t);
        const uint32_t pb = pair_bits(a, c, share), verdict = qr::decide(qr::PAIR, pb, pair_rule);
        if (qr::lanes) qr::lane(qr::PAIR, pb, verdict, &a, &c, newer(a, c), nullptr, lo, hi);
        if (!verdict) continue;
        const std::string reason = a.sk.neg != c.sk.neg ? "polarity" : "value";
        if (verdict & 1) {
          const bool later = newer(a, c);
          ovrs.push_back({later ? &a : &c, later ? &c : &a, lo, hi, "update"});
          met.insert(pair_key(&a, &c));
          continue;
        }
        Life l;
        l.c.ents.clear();
        for (auto& t : a.ents) if (has_ent(c, t)) l.c.ents.push_back(t);
        l.c.reason = reason; l.c.a = &a; l.c.b = &c;
        classify(l.c);
        l.opened = lo; l.closed = hi;
        met.insert(pair_key(&a, &c));
        lives.push_back(std::move(l));
      }
  }
  // Relation clashes and retractions over every edge, with their statements (same id, source and version).
  std::unordered_map<std::string, const Fact*> stmt;
  for (auto& f : kb.facts) stmt.emplace(f.source + "\x1f" + f.id + "\x1f" + std::to_string(f.seq), &f);
  auto stmt_of = [&](const Edge& e) { auto it = stmt.find(e.source + "\x1f" + e.id + "\x1f" + std::to_string(e.seq)); return it == stmt.end() ? nullptr : it->second; };
  std::unordered_map<std::string, std::vector<const Edge*>> pos;
  for (auto& e : kb.edges) if (!e.neg()) pos[triple(e)].push_back(&e);
  for (auto& n : kb.edges) {
    if (!n.neg()) continue;
    auto it = pos.find(triple(n));
    if (it == pos.end()) continue;
    for (const Edge* p : it->second) {
      const long lo = std::max(p->seq, n.seq), hi = std::min(p->until, n.until);
      const bool later = n.time != p->time ? n.time > p->time : n.seq > p->seq;
      const uint32_t ex = qr::bit(p->source == n.source, 0) | qr::bit(n.negation == "no_longer", 1) | qr::bit(later, 2) | qr::bit(lo >= hi, 3), o = qr::decide(qr::EDGE, ex, edge_rule);
      const Fact *a = stmt_of(*p), *c = stmt_of(n);
      if (qr::lanes && a && c) qr::lane(qr::EDGE, ex, o, a, c, 0, nullptr, lo, hi);
      if (!o) continue;
      if (!a || !c) continue;
      if (o == 1) { ovrs.push_back({a, c, lo, hi, "retraction"}); continue; }
      if (!met.insert(pair_key(a, c)).second) continue;
      Life l;
      l.c.ents = {p->subj, p->obj}; l.c.reason = "polarity"; l.c.a = a; l.c.b = c; l.c.edge = p; l.c.edge2 = &n;
      classify(l.c);
      l.opened = lo; l.closed = hi;
      lives.push_back(std::move(l));
    }
  }
  // Settled by an override of a side: the first one that lived while the conflict did.
  std::unordered_map<const Fact*, std::vector<const Ovr*>> ov_of;
  for (auto& o : ovrs) ov_of[o.older].push_back(&o);
  for (auto& l : lives) {
    if (!l.c.unresolved) continue;
    for (const Fact* side_f : {l.c.a, l.c.b}) {
      auto it = ov_of.find(side_f);
      if (it == ov_of.end()) continue;
      for (const Ovr* o : it->second) {
        const long s0 = std::max(o->from, l.opened);
        if (s0 >= l.closed || s0 >= o->to) continue;
        if (l.closed == kForever && o->to != kForever) continue;  // an open conflict is settled only by an override that still holds
        if (s0 < l.settled) { l.settled = s0; l.by = o->newer; l.how = o->kind; }
      }
    }
  }
  std::stable_sort(lives.begin(), lives.end(), [](const Life& x, const Life& y) { return x.opened < y.opened; });
  std::vector<std::string> out;
  int n_open = 0, n_res = 0, n_closed = 0, n_ctx = 0;
  for (auto& l : lives) {
    if (!ent.empty() && std::find(l.c.ents.begin(), l.c.ents.end(), ent) == l.c.ents.end()) continue;
    if (!in_ws(kb, l.c.a->ctx)) continue;
    const uint32_t st = qr::decide(qr::STATUS, qr::bit(l.c.unresolved, 0) | qr::bit(l.by, 1) | qr::bit(l.closed != kForever, 2) | qr::bit(true, 3), status_rule);
    const std::string status = kConfStatus[st];
    (st == 0 ? n_open : st == 1 ? n_res : st == 2 ? n_ctx : n_closed)++;
    std::string closed = "null", closed_by = "null";
    if (l.by) { closed = at(l.settled); closed_by = "{\"kind\":" + q(l.how) + ",\"statement\":" + side(l.by) + "}"; }
    else if (l.closed != kForever) {
      std::vector<std::string> gone;
      for (const Fact* f : {l.c.a, l.c.b}) if (f->until == l.closed) gone.push_back(side(f));
      closed = at(l.closed); closed_by = "{\"kind\":\"retired\",\"statements\":" + arr(gone) + "}";
    }
    out.push_back("{\"entities\":" + strs(l.c.ents) + ",\"reason\":" + q(l.c.reason) + ",\"type\":" + q(l.c.type) + ",\"status\":" + q(status) +
                  (l.c.edge2 ? ",\"basis\":\"relation\",\"relation\":" + q(edge_text(*l.c.edge)) : std::string()) + ",\"opened\":" + at(l.opened) +
                  ",\"introduced_by\":{\"a\":" + at(l.c.a->seq) + ",\"b\":" + at(l.c.b->seq) + "},\"closed\":" + closed + ",\"closed_by\":" + closed_by +
                  ",\"current\":" + (l.closed == kForever ? "true" : "false") + ",\"a\":" + side(l.c.a) + ",\"b\":" + side(l.c.b) + "}");
  }
  return "{\"conflicts\":" + arr(out) + ",\"summary\":{\"total\":" + std::to_string(out.size()) + ",\"open\":" + std::to_string(n_open) + ",\"resolved\":" +
         std::to_string(n_res) + ",\"closed\":" + std::to_string(n_closed) + ",\"context_differences\":" + std::to_string(n_ctx) + "}}";
}

// ---- invalidation impact: what loses confidence if a node or a relation turns out to be wrong ----
// Entity X invalid: X is treated as stale, a guardrail that flows to everything that relies on X (the way guardrails travel:
// dependents of X, what X measures, the wholes X is part of, up to 3 hops); every current statement whose effective confidence
// drops is listed with its before and after values and the edges the discount travels along. Relation invalid (a statement id
// of an edge): the edge is dropped; listed are the statements whose effective confidence changes (a guardrail that reached them
// over it no longer does) and the entities that relied on its object only through it.
std::vector<std::pair<int, int>> downstream_of(const Guards& g, int start) {  // (entity, hops) that have `start` upstream, nearest first
  std::vector<std::vector<int>> rev(g.names.size());
  for (size_t n = 0; n < g.names.size(); n++)
    for (int k = g.up_off[n]; k < g.up_off[n + 1]; k++) rev[g.up_to[k]].push_back((int)n);
  std::vector<std::pair<int, int>> out;
  std::vector<char> seen(g.names.size(), 0);
  seen[start] = 1;
  std::vector<int> frontier{start};
  for (int h = 1; h <= 3 && !frontier.empty(); h++) {
    std::vector<int> next;
    for (int x : frontier) for (int y : rev[x]) if (!seen[y]) { seen[y] = 1; next.push_back(y); out.push_back({y, h}); }
    frontier = std::move(next);
  }
  return out;
}
std::string invalidate(KB& kb, const std::string& target, const std::string& kind_arg) {
  Timer timer("impact.invalidate");
  const bool rel = kind_arg == "relation";
  const Edge* drop = nullptr;
  std::string ent;
  if (rel) {
    for (auto& e : kb.edges) if (e.id == target && walkable(kb, e)) { drop = &e; break; }
    if (!drop) return "{\"error\":\"no current relation with that id\",\"id\":" + q(target) + "}";
  } else ent = lookup(kb, target);
  const Guards& g0 = guards(kb);
  auto g1p = build_guards(kb, ent, drop);
  const Guards& g1 = *g1p;
  // The entities whose statements can change: X and what relies on it (entity), or what relied on the edge's subject (relation).
  std::unordered_map<std::string, int> hops;  // entity -> hops from the target
  std::vector<std::string> lost;
  if (!rel) {
    hops[ent] = 0;
    int x = g1.of(ent);
    if (x >= 0) for (auto& [y, h] : downstream_of(g1, x)) hops.emplace(g1.names[y], h);
  } else {
    // An edge carries problems from one end to the other: depends_on/uses/calls from object to subject, measures/part_of the other way.
    const std::string from = flows_down(drop->pred) ? drop->subj : drop->obj, to = flows_down(drop->pred) ? drop->obj : drop->subj;
    hops[to] = 1;
    std::set<std::string> before, after;
    int x0 = g0.of(from), x1 = g1.of(from);
    if (x0 >= 0) for (auto& [y, h] : downstream_of(g0, x0)) { before.insert(g0.names[y]); hops.emplace(g0.names[y], h); }
    if (x1 >= 0) for (auto& [y, h] : downstream_of(g1, x1)) after.insert(g1.names[y]);
    for (auto& n : before) if (!after.count(n)) lost.push_back(n);
  }
  struct Hit { const Fact* f; std::string entity; int hops; double before, after; std::vector<const Edge*> via; };
  std::vector<Hit> hits;
  const bool already = !rel && g0.of(ent) >= 0 && g0.stale[g0.of(ent)];  // stale already: treating it so changes nothing
  // An invalid entity adds one guardrail, "X is stale", and changes nothing else (same edges, same walks). A statement that
  // does not mention X feels it only as inherited, and an inherited guardrail counts only among the kInherited strongest: if
  // the statement already counts that many, each stronger than the strongest factor X's could have along any of its walks,
  // nothing changes. (A dropped relation changes walks: every statement it may reach is qualified again.)
  const int x0 = rel ? -1 : g0.of(ent);
  auto may_change = [&](const Fact& f) {
    if (rel || std::find(f.ents.begin(), f.ents.end(), ent) != f.ents.end()) return true;
    if (x0 < 0) return false;  // a name no edge mentions: nothing inherits from it
    const bool quant = quantitative(f);
    double strongest = 2;
    for (auto& e : f.ents) {
      const int t = g0.of(e);
      if (t >= 0) for (auto& u : upstream(g0, t)) if (u.entity == x0 && (quant || !u.measures)) strongest = std::min(strongest, 1 - 0.2 * std::pow(0.5, u.hops) * u.strength);
    }
    if (strongest > 1) return false;  // not upstream of anything it is about
    size_t better = 0;
    for (auto& r : qualify(g0, f).reasons) better += r.hops > 0 && r.factor < strongest;
    return better < kInherited;
  };
  for (auto& f : kb.facts) {
    if (!f.current || already || !may_change(f)) continue;
    std::string near;
    int h = 99;
    for (auto& e : f.ents) { auto it = hops.find(e); if (it != hops.end() && it->second < h) { h = it->second; near = e; } }
    if (near.empty()) continue;
    const double b = qualify(g0, f).conf, a = qualify_now(g1, f).conf;
    if (std::fabs(a - b) < 1e-9) continue;
    Hit hit{&f, near, h, b, a, {}};
    if (!rel && h > 0) {
      int t = g1.of(near), x = g1.of(ent);
      if (t >= 0 && x >= 0) for (auto& u : upstream(g1, t)) if (u.entity == x) { hit.via = u.via; break; }
    }
    hits.push_back(std::move(hit));
  }
  std::stable_sort(hits.begin(), hits.end(), [](const Hit& x, const Hit& y) { return (x.after - x.before) < (y.after - y.before); });
  std::vector<std::string> out, by_ent;
  std::map<std::string, std::pair<int, int>> per;  // entity -> (hops, statements changed)
  for (size_t i = 0; i < hits.size(); i++) {
    auto& x = hits[i];
    auto& pe = per[x.entity]; pe.first = x.hops; pe.second++;
    if (i >= 200) continue;
    std::vector<std::string> via;
    for (const Edge* e : x.via) via.push_back("{\"edge\":" + q(edge_text(*e)) + ",\"weight\":" + num(e->weight) + ",\"evidence\":" + ev(*e) + "}");
    out.push_back("{\"fact\":" + js(*x.f) + ",\"entity\":" + q(x.entity) + ",\"hops\":" + std::to_string(x.hops) + ",\"before\":" + num(x.before) +
                  ",\"after\":" + num(x.after) + ",\"delta\":" + num(std::round((x.after - x.before) * 1000) / 1000) + ",\"via\":" + arr(via) + "}");
  }
  for (auto& [e, v] : per) by_ent.push_back("{\"entity\":" + q(e) + ",\"hops\":" + std::to_string(v.first) + ",\"statements\":" + std::to_string(v.second) + "}");
  return "{\"target\":" + q(rel ? edge_text(*drop) : ent) + ",\"kind\":" + q(rel ? "relation" : "entity") + (rel ? ",\"relation\":" + ev(*drop) : std::string()) +
         ",\"already_stale\":" + (already ? "true" : "false") + ",\"affected\":" + arr(out) + ",\"count\":" + std::to_string(hits.size()) +
         ",\"by_entity\":" + arr(by_ent) + (rel ? ",\"disconnected\":" + strs(lost) : std::string()) + "}";
}

// Current dependencies on stale entities, as (key, violation JSON).
std::vector<std::pair<std::string, std::string>> stale_deps(KB& kb, bool active_only = false) {
  std::vector<std::pair<std::string, std::string>> out;
  auto dep = [&](const Edge& e) {
    out.push_back({"dep|" + e.id + "|" + e.source, "{\"type\":\"depends_on_stale\",\"edge\":" + q(e.subj + " depends_on " + e.obj) + ",\"evidence\":" + ev(e) + "}"});
  };
  if (const SynPasses* p = syn_passes(kb)) {  // src/reason.syn: stale_dependency, in the edges' order
    const code::Db* db = p->db.get();
    std::vector<size_t> at;
    for (auto& row : syn_rows(*db, "stale_dependency")) at.push_back((size_t)row[0]);
    std::sort(at.begin(), at.end());
    for (size_t i : at) if (!active_only || in_ws(kb, kb.edges[i].ctx)) dep(kb.edges[i]);
    return out;
  }
  auto st = supersessions(kb);
  std::set<std::string> stale(st.stale.begin(), st.stale.end());
  for (auto& e : kb.edges) if (e.pred == "depends_on" && stale.count(e.obj) && walkable(kb, e) && (!active_only || in_ws(kb, e.ctx))) dep(e);
  return out;
}

// ---- budgets: headroom and tail risk ----
// A statement can keep a budget and still be at risk. Low headroom: it passes with less margin than the budget asks ("with 20%
// headroom"; 10% for a cap that says none, nothing for a floor). Tail risk: the budget bounds a tail (p95, p99, max) and the figure is a mean or median,
// or the traffic is bursty or long-context and the figure is not a tail statistic, so passing says little about the spikes.
// Only budgets (analyzer 10: budget, SLO, capacity, quality bar) are judged this way; other rules only break or keep.
struct BudgetRisk { const Fact *rule, *stmt; const Qty *rq, *sq; std::string kind, why; double margin = -1, required = 0; };
bool tail_stat(const std::string& s) { return s == "p95" || s == "p99" || s == "p999" || s == "max" || s == "tail"; }
bool central_stat(const std::string& s) { return s == "mean" || s == "p50"; }
bool in_list(const std::string& list, const char* v) {
  for (size_t a = 0; a <= list.size();) { size_t e = list.find(", ", a); if (e == std::string::npos) e = list.size(); if (list.compare(a, e - a, v) == 0 && strlen(v) == e - a) return true; a = e + 2; }
  return false;
}
std::vector<BudgetRisk> budget_risks(KB& kb) {
  Timer timer("rules.check");
  const Scan& sc = scan(kb);
  std::unordered_set<const Fact*> replaced;
  for (auto& o : sc.overrides) replaced.insert(o.older);
  std::unordered_map<std::string, std::vector<std::pair<const Fact*, const Qty*>>> by_unit;
  for (auto& f : kb.facts) {
    if (!f.current || f.kind == "caveat" || replaced.count(&f) || !(f.modality == "observed" || f.modality == "decided" || f.modality == "proposal")) continue;
    for (auto& x : f.qty) if (!x.delta) by_unit[x.base_unit].push_back({&f, &x});
  }
  std::vector<BudgetRisk> out;
  for (auto& r : kb.facts) {
    if (!r.current || r.modality != "rule" || !r.budget || replaced.count(&r)) continue;
    for (auto& rq : r.qty) {
      if (rq.delta || rq.text != r.budget->qty) continue;
      const std::string allowed = r.negation.empty() ? rq.cmp : flip_cmp(rq.cmp);
      if (allowed.empty()) continue;
      const Interval ok = interval_of(allowed, rq.base);
      auto it = by_unit.find(rq.base_unit);
      if (it == by_unit.end()) continue;
      for (auto& [s, sq] : it->second) {
        std::vector<std::string> shared;
        for (auto& e : r.ents) if (has_ent(*s, e)) shared.push_back(e);
        const bool named = !rq.about.empty() && !sq->about.empty();
        if (named && rq.about != sq->about) continue;
        if ((!r.ents.empty() || !named) && shared.empty()) continue;
        if (!scopes_meet(r, *s)) continue;
        const std::string scmp = s->negation.empty() ? sq->cmp : flip_cmp(sq->cmp);
        if (scmp.empty()) continue;
        const Interval got = interval_of(scmp, sq->base);
        if (!inside(got, ok) || rq.base == 0) continue;  // a breach is a rule violation, not a risk
        const bool cap = allowed[0] == '<';
        const double v = cap ? got.hi : got.lo;
        const double margin = std::isfinite(v) ? std::round((cap ? rq.base - v : v - rq.base) / std::fabs(rq.base) * 1000) / 10 : -1;
        // A cap keeps 10% unless it states its margin; a floor (a quality bar, a minimum headroom) asks for none unless it says so.
        const double required = r.budget->margin >= 0 ? r.budget->margin : cap ? 10 : 0;
        if (margin >= 0 && margin < required)
          out.push_back({&r, s, &rq, sq, "low_headroom", sq->text + " keeps \"" + r.text + "\" with " + num(margin) + "% headroom; the budget asks for " + num(required) + "%",
                         margin, required});
        const std::string rstat = !rq.stat.empty() ? rq.stat : r.budget->stat;
        const bool spiky = in_list(s->scope->regime, "bursty") || in_list(r.scope->regime, "bursty") || in_list(s->scope->regime, "long_context") ||
                           in_list(r.scope->regime, "long_context");
        if (tail_stat(rstat) && central_stat(sq->stat))
          out.push_back({&r, s, &rq, sq, "tail_risk", sq->text + " is a " + (sq->stat == "p50" ? "median" : "mean") + "; \"" + r.text + "\" bounds the " + rstat +
                         ", which a passing " + sq->stat + " does not show", margin, required});
        else if (spiky && !tail_stat(sq->stat))
          out.push_back({&r, s, &rq, sq, "tail_risk", sq->text + " passes as " + (sq->stat.empty() ? "an unstated statistic" : "a " + sq->stat) + ", but under " +
                         (in_list(s->scope->regime, "bursty") || in_list(r.scope->regime, "bursty") ? "bursty" : "long-context") + " traffic the tail can spike past \"" + r.text + "\"",
                         margin, required});
      }
    }
  }
  return out;
}
std::string js(const BudgetRisk& x) {
  return "{\"kind\":" + q(x.kind) + ",\"budget\":" + side(x.rule) + ",\"budget_quantity\":" + qty_json(*x.rq) + ",\"statement\":" + side(x.stmt) +
         ",\"quantity\":" + qty_json(*x.sq) + ",\"margin_pct\":" + (x.margin >= 0 ? num(x.margin) : "null") + ",\"required_pct\":" + num(x.required) +
         ",\"explanation\":" + q(x.why) + "}";
}
// Every budget of the active workspace (optionally about one entity) with what keeps it, breaks it and puts it at risk.

// ---- cached and derived state: hits, misses and what invalidated them ----
// "Chat API reuses the KV cache of Llama Server when the model version matches": Chat API's cached state is valid while Llama
// Server stays as it was on the conditions the reuse names (model_version, prefix, hardware; any change when it names none).
// A later update of Llama Server that touches one of them, a supersession of it, or a change to something that invalidates
// its cache ("Deploy Pipeline flushes the cache of Llama Server") makes it a miss; state derived from a miss misses too.
std::vector<std::string> touched_conditions(const std::string& text) {
  const std::string lo = " " + lower(text) + " ";
  std::vector<std::string> m;
  auto has_any = [&](std::initializer_list<const char*> l) { for (const char* x : l) if (lo.find(x) != std::string::npos) return true; return false; };
  if (has_any({" version", " weights", " model ", " retrain", " fine-tun", " checkpoint", " upgrade", " v2", " v3"})) m.push_back("model_version");
  if (has_any({" prefix", " prompt", " context", " template"})) m.push_back("prefix");
  if (has_any({" hardware", " gpu", " engine", " h100", " a100", " b200", " runtime"})) m.push_back("hardware");
  return m;
}
// The conditions a change from statement a to statement b touches: those either names (read without its text, as its record
// states them).
std::vector<std::string> touched_by(const Fact& a, const Fact& b) {
  if (!a.feat && !b.feat) return touched_conditions(a.text + " " + b.text);
  const std::vector<std::string> x = a.feat ? a.feat->touch : touched_conditions(a.text), y = b.feat ? b.feat->touch : touched_conditions(b.text);
  std::vector<std::string> m;
  for (const char* k : {"model_version", "prefix", "hardware"})
    if (std::find(x.begin(), x.end(), k) != x.end() || std::find(y.begin(), y.end(), k) != y.end()) m.push_back(k);
  return m;
}
// The word that says a statement about a feedback edge versions what it feeds ("retrained nightly"), or "".
std::string gate_word(const std::string& text) {
  const std::string t = " " + lower(text) + " ";
  for (const char* w : {"retrain", "fine-tun", "nightly", "weekly", "daily", "each release", "every release", "versioned", "next version", "new version", "offline"})
    if (t.find(w) != std::string::npos) return w;
  return "";
}
struct Change { const Fact* stmt; const Edge* edge; std::string entity, what; std::vector<std::string> touches; };
// What changed about an entity after record version `after`: updates of its statements, supersessions of it.
std::vector<Change> changes_after(KB& kb, const std::string& ent, long after) {
  std::vector<Change> out;
  for (auto& o : scan(kb).overrides)
    if (o.newer->seq > after && std::find(o.ents.begin(), o.ents.end(), ent) != o.ents.end())
      out.push_back({o.newer, nullptr, ent, "\"" + o.older->text + "\" -> \"" + o.newer->text + "\"", touched_by(*o.older, *o.newer)});
  for (auto& e : kb.edges)
    if (e.pred == "supersedes" && e.obj == ent && e.seq > after && walkable(kb, e))
      out.push_back({nullptr, &e, ent, e.subj + " supersedes " + e.obj, {"model_version", "prefix", "hardware"}});
  return out;
}
struct CacheCheck { const Edge* e; bool miss = false; std::vector<std::pair<Change, bool>> changes; std::vector<const Edge*> invalidators; std::string derived_from; };
std::vector<CacheCheck> cache_checks(KB& kb) {
  std::vector<CacheCheck> out;
  for (auto& e : kb.edges) {
    if (e.pred != "reuses_state_from" || !walkable(kb, e) || !in_ws(kb, e.ctx)) continue;
    CacheCheck c;
    c.e = &e;
    for (auto& ch : changes_after(kb, e.obj, e.seq)) {
      bool relevant = e.match.empty();
      for (auto& t : ch.touches) relevant = relevant || std::find(e.match.begin(), e.match.end(), t) != e.match.end();
      c.miss = c.miss || relevant;
      c.changes.push_back({ch, relevant});
    }
    for (auto& x : kb.edges)  // what invalidates the consumer's or the source's cache, and changed since
      if (x.pred == "invalidates_cache_of" && walkable(kb, x) && (x.obj == e.subj || x.obj == e.obj) && (x.seq > e.seq || !changes_after(kb, x.subj, e.seq).empty())) {
        c.invalidators.push_back(&x);
        c.miss = true;
      }
    out.push_back(std::move(c));
  }
  for (bool more = true; more;) {  // state derived from a miss misses
    more = false;
    for (auto& c : out) {
      if (c.miss) continue;
      for (auto& d : out)
        if (d.miss && d.e->subj == c.e->obj) { c.miss = true; c.derived_from = d.e->subj + " reuses_state_from " + d.e->obj; more = true; break; }
    }
  }
  return out;
}
std::string conditions_text(const std::vector<std::string>& m) {
  std::vector<std::string> o;
  for (auto t : m) { std::replace(t.begin(), t.end(), '_', ' '); o.push_back(t); }
  return join(o, ", ");
}
std::string cache_why(const CacheCheck& c) {
  return c.miss ? (!c.derived_from.empty() ? "derived from invalidated state (" + c.derived_from + ")"
                   : !c.invalidators.empty() && c.changes.empty() ? "invalidated by " + c.invalidators[0]->subj
                   : "the source of the state changed on a condition the reuse depends on")
                : c.changes.empty() ? "nothing it depends on changed since" : "what changed does not touch the conditions it holds under";
}
std::string js(const CacheCheck& c) {
  std::vector<std::string> ch, inv;
  for (auto& [x, rel] : c.changes)
    ch.push_back("{\"change\":" + q(x.what) + ",\"touches\":" + strs(x.touches) + ",\"invalidates\":" + (rel ? "true" : "false") +
                 ",\"evidence\":" + (x.stmt ? ev(*x.stmt) : ev(*x.edge)) + "}");
  for (auto* x : c.invalidators) inv.push_back("{\"edge\":" + q(x->subj + " invalidates_cache_of " + x->obj) + ",\"evidence\":" + ev(*x) + "}");
  const std::string why = cache_why(c);
  return "{\"consumer\":" + q(c.e->subj) + ",\"source\":" + q(c.e->obj) + ",\"match\":" + strs(c.e->match) + ",\"status\":" + q(c.miss ? "miss" : "hit") +
         ",\"why\":" + q(why) + ",\"changes\":" + arr(ch) + ",\"invalidated_by\":" + arr(inv) + ",\"edge\":" + js(*c.e) + "}";
}
std::string caches_json(KB& kb, const std::string& ent_arg) {
  const std::string ent = ent_arg.empty() ? "" : lookup(kb, ent_arg);
  std::vector<std::string> o;
  int miss = 0;
  for (auto& c : cache_checks(kb)) {
    if (!ent.empty() && c.e->subj != ent && c.e->obj != ent) continue;
    miss += c.miss;
    o.push_back(js(c));
  }
  return "{\"caches\":" + arr(o) + ",\"hits\":" + std::to_string(o.size() - miss) + ",\"misses\":" + std::to_string(miss) + "}";
}
std::string cache_invalidations_json(KB& kb) {
  std::vector<std::string> o;
  for (auto& c : cache_checks(kb)) if (c.miss) o.push_back(js(c));
  return arr(o);
}
// A fidelity risk: a non-lossless optimization (opt) against a quality bar, verified when a targeted eval meets the bar.
struct FidRisk { std::string verdict, json; const Fact *opt, *bar, *eval; };
struct TradeReport { std::string ent; std::set<std::string> on; Tradeoffs t; std::vector<FidRisk> risks; };
TradeReport trade_report(KB& kb, const std::string& ent_arg) {
  TradeReport rep;
  std::set<std::string>& on = rep.on;
  std::string& ent = rep.ent;
  if (!ent_arg.empty()) {
    ent = lookup(kb, ent_arg);
    on.insert(ent);
    for (auto& r : traverse(kb, ent, "depends_on,uses,calls,reuses_state_from", "out", 3)) on.insert(r.entity);
  }
  rep.t = tradeoffs_among(kb, ent.empty() ? nullptr : &on);
  const Tradeoffs& t = rep.t;
  // Fidelity: an optimization that may change outputs, on something with a quality bar.
  std::set<const Fact*> done, breaking;
  for (auto& v : rule_violations(kb)) breaking.insert(v.stmt);
  for (auto& [o, f] : t.opts) {
    if (f->tradeoff->fidelity == "lossless" || !done.insert(f).second) continue;
    for (auto& r : kb.facts) {
      if (!r.current || r.modality != "rule" || !in_ws(kb, r.ctx)) continue;
      const bool bar = (r.budget && r.budget->metric == "quality") || std::any_of(r.qty.begin(), r.qty.end(), [](const Qty& x) { return x.about == "quality"; });
      if (!bar || std::none_of(r.ents.begin(), r.ents.end(), [&](const std::string& e) { return has_ent(*f, e); })) continue;
      const Fact* eval = nullptr;  // a targeted evaluation of quality on the same thing, within the bar
      for (auto& c : kb.facts)
        if (c.current && c.evidence && c.evidence->kind == "targeted" && quality_claim(c) &&
            std::any_of(r.ents.begin(), r.ents.end(), [&](const std::string& e) { return has_ent(c, e); }) &&
            !breaking.count(&c))
          eval = &c;
      const std::string& fi = f->tradeoff->fidelity;
      const std::string verdict = fi == "degraded" ? "at_risk" : eval ? "verified" : fi == "bounded_delta" ? "bounded" : "unverified";
      rep.risks.push_back({verdict, "{\"optimizations\":" + strs(f->tradeoff->opts) + ",\"fidelity_impact\":" + q(fi) + ",\"verdict\":" + q(verdict) + ",\"statement\":" + side(f) +
                      ",\"quality_bar\":" + side(&r) + (eval ? ",\"evaluated_by\":" + side(eval) : "") + "}", f, &r, eval});
    }
  }
  return rep;
}
// A quality bar is at risk from an optimization that degrades fidelity, or may change it, with no targeted eval to show it holds.
bool fidelity_threat(const FidRisk& f) { return f.verdict == "at_risk" || f.verdict == "unverified"; }
std::string fidelity_explanation(const FidRisk& f) {
  return join(f.opt->tradeoff->opts, ", ") + " (fidelity " + f.opt->tradeoff->fidelity + ") in \"" + f.opt->text + "\" may lower what \"" + f.bar->text +
         "\" bounds, and no targeted eval shows it holds";
}
std::string fidelity_risk_json(const FidRisk& f) {
  return "{\"kind\":\"fidelity\",\"budget\":" + side(f.bar) + ",\"statement\":" + side(f.opt) + ",\"verdict\":" + q(f.verdict) + ",\"explanation\":" + q(fidelity_explanation(f)) + "}";
}
std::string budgets_json(KB& kb, const std::string& ent_arg) {
  const std::string ent = ent_arg.empty() ? "" : lookup(kb, ent_arg);
  const auto vs = rule_violations(kb);
  const auto rs = budget_risks(kb);
  const TradeReport tr = trade_report(kb, "");
  std::vector<std::string> out;
  int nrisk = 0, nbreak = 0;
  for (auto& r : kb.facts) {
    if (!r.current || !r.budget || r.modality != "rule" || !in_ws(kb, r.ctx) || (!ent.empty() && !has_ent(r, ent))) continue;
    std::vector<std::string> br, ri;
    for (auto& v : vs) if (v.rule == &r) br.push_back(js(v));
    for (auto& x : rs) if (x.rule == &r) ri.push_back(js(x));
    for (auto& f : tr.risks) if (f.bar == &r && fidelity_threat(f)) ri.push_back(fidelity_risk_json(f));
    nrisk += (int)ri.size(); nbreak += (int)br.size();
    out.push_back("{\"budget\":" + side(&r) + ",\"kind\":" + q(r.budget->kind) + ",\"metric\":" + q(r.budget->metric) + (r.budget->stat.empty() ? "" : ",\"stat\":" + q(r.budget->stat)) +
                  (r.budget->margin >= 0 ? ",\"margin_pct\":" + num(r.budget->margin) : "") + ",\"status\":" + q(!br.empty() ? "broken" : !ri.empty() ? "at_risk" : "kept") +
                  ",\"breaches\":" + arr(br) + ",\"risks\":" + arr(ri) + "}");
  }
  return "{\"budgets\":" + arr(out) + ",\"count\":" + std::to_string(out.size()) + ",\"breaches\":" + std::to_string(nbreak) + ",\"risks\":" + std::to_string(nrisk) + "}";
}
std::string tradeoffs_json(KB& kb, const std::string& ent_arg) {
  const TradeReport rep = trade_report(kb, ent_arg);
  const std::string& ent = rep.ent;
  const std::set<std::string>& on = rep.on;
  std::vector<std::string> opts, inter, risks;
  for (auto& [o, f] : rep.t.opts)
    opts.push_back("{\"optimization\":" + q(o) + ",\"fidelity_impact\":" + q(f->tradeoff->fidelity) + ",\"fidelity_basis\":" + q(f->tradeoff->basis) +
                   ",\"affects\":" + strs(f->tradeoff->affects) + ",\"statement\":" + side(f) + "}");
  int competing = 0;
  for (auto& x : rep.t.inter) { competing += x.mode == "competes_with"; inter.push_back(interaction_json(x)); }
  for (auto& r : rep.risks) risks.push_back(r.json);
  return "{\"entity\":" + (ent.empty() ? std::string("null") : q(ent)) + ",\"scope\":" + strs(std::vector<std::string>(on.begin(), on.end())) + ",\"optimizations\":" + arr(opts) +
         ",\"interactions\":" + arr(inter) + ",\"competing\":" + std::to_string(competing) + ",\"fidelity_risks\":" + arr(risks) + "}";
}

// What-if: hard violations a fork introduces over the main store. A violation counts whether the fork adds the dependency
// or the supersession that makes an existing dependency stale; violations already present in the main store do not.
// Dependency cycles: the strongly connected parts of the depends_on graph (walkable edges) with more than one member, or one
// that depends on itself; each as its members, sorted. Iterative Tarjan, so a long chain does not exhaust the stack.
std::vector<std::vector<std::string>> sccs(KB& kb, const std::set<std::string>& preds);
// Dependency cycles, each a sorted list of its members, in order: src/reason.syn's cycle (components of the walkable
// depends_on edges), else the C++ (Tarjan's, the reference).
std::vector<std::vector<std::string>> dep_cycles(KB& kb) {
  if (const SynPasses* p = syn_passes(kb)) {
    const code::Db& db = *p->db;
    std::map<std::string, std::vector<std::string>> by;  // a component's least member -> its members
    for (auto& row : syn_rows(db, "cycle")) by[db.pool[(size_t)row[1]]].push_back(db.pool[(size_t)row[0]]);
    std::vector<std::vector<std::string>> out;
    for (auto& [c, ms] : by) { std::sort(ms.begin(), ms.end()); out.push_back(ms); }
    std::sort(out.begin(), out.end());
    return out;
  }
  return sccs(kb, {"depends_on"});
}
std::vector<std::vector<std::string>> sccs(KB& kb, const std::set<std::string>& preds) {
  std::unordered_map<std::string, int> id;
  std::vector<std::string> names;
  std::vector<std::vector<int>> adj;
  auto node = [&](const std::string& n) { auto it = id.find(n); if (it != id.end()) return it->second; id[n] = (int)names.size(); names.push_back(n); adj.emplace_back(); return (int)names.size() - 1; };
  for (auto& e : kb.edges) if (preds.count(e.pred) && walkable(kb, e)) { const int a = node(e.subj), b = node(e.obj); adj[a].push_back(b); }
  const int n = (int)names.size();
  std::vector<int> index(n, -1), low(n, 0), st;
  std::vector<char> on(n, 0);
  int next = 0;
  std::vector<std::vector<std::string>> out;
  for (int s0 = 0; s0 < n; s0++) {
    if (index[s0] >= 0) continue;
    std::vector<std::pair<int, size_t>> call{{s0, 0}};
    index[s0] = low[s0] = next++; st.push_back(s0); on[s0] = 1;
    while (!call.empty()) {
      const int v = call.back().first;
      size_t& i = call.back().second;
      if (i < adj[v].size()) {
        const int w = adj[v][i++];
        if (index[w] < 0) { index[w] = low[w] = next++; st.push_back(w); on[w] = 1; call.push_back({w, 0}); }
        else if (on[w]) low[v] = std::min(low[v], index[w]);
        continue;
      }
      if (low[v] == index[v]) {
        std::vector<std::string> comp;
        int w;
        do { w = st.back(); st.pop_back(); on[w] = 0; comp.push_back(names[w]); } while (w != v);
        const bool self = comp.size() == 1 && std::find(adj[v].begin(), adj[v].end(), v) != adj[v].end();
        if (comp.size() > 1 || self) { std::sort(comp.begin(), comp.end()); out.push_back(comp); }
      }
      call.pop_back();
      if (!call.empty()) low[call.back().first] = std::min(low[call.back().first], low[v]);
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

// ---- feedback loops: healthy adaptation or a static circular dependency ----
// A cycle of dependencies alone is static architecture that cannot start (it blocks a merge). A cycle closed by a "feeds" edge
// (traces feed an eval pipeline, a model is retrained on its outputs) is an adaptation loop: healthy when the feedback is
// versioned (retrained or fine-tuned per release, nightly, weekly, or into a model with versions), so each turn of the loop is
// a new commit; unbounded when nothing gates it; conflicting when something on the loop is in an open conflict.
struct Loop { std::vector<std::string> ents, order; std::string kind, status, why; std::vector<const Edge*> feeds; };
// The members of a strongly connected set in the direction its edges run, from its first name: a greedy walk along unvisited
// members; the sorted names when the walk does not close over all of them.
std::vector<std::string> cycle_order(KB& kb, const std::vector<std::string>& comp, const std::set<std::string>& preds) {
  std::set<std::string> in(comp.begin(), comp.end()), seen{comp[0]};
  std::vector<std::string> path{comp[0]};
  while (path.size() < comp.size()) {
    std::string next;
    for (auto& e : kb.edges)
      if (preds.count(e.pred) && walkable(kb, e) && e.subj == path.back() && in.count(e.obj) && !seen.count(e.obj) && (next.empty() || e.obj < next)) next = e.obj;
    if (next.empty()) return comp;
    seen.insert(next); path.push_back(next);
  }
  for (auto& e : kb.edges) if (preds.count(e.pred) && walkable(kb, e) && e.subj == path.back() && e.obj == path[0]) return path;
  return comp;
}
std::vector<Loop> feedback_loops(KB& kb) {
  std::vector<Loop> out;
  std::set<std::vector<std::string>> statics;
  for (auto& c : dep_cycles(kb)) statics.insert(c);
  std::unordered_map<std::string, const Fact*> stmt;
  for (auto& f : kb.facts) if (f.current) stmt.emplace(f.source + "\x1f" + f.id, &f);
  std::set<std::string> open_ents;
  for (auto& c : scan(kb).conflicts) if (c.unresolved) for (auto& e : c.ents) open_ents.insert(e);
  for (auto& comp : sccs(kb, {"depends_on", "feeds"})) {
    Loop l;
    l.ents = comp;
    l.order = cycle_order(kb, comp, {"depends_on", "feeds"});
    std::set<std::string> in(comp.begin(), comp.end());
    for (auto& e : kb.edges) if (e.pred == "feeds" && walkable(kb, e) && in.count(e.subj) && in.count(e.obj)) l.feeds.push_back(&e);
    if (l.feeds.empty()) { l.kind = "static"; l.status = "blocking"; l.why = "a dependency cycle: nothing on it can start before the rest"; out.push_back(l); continue; }
    l.kind = "adaptation_loop";
    std::string gate;
    for (const Edge* e : l.feeds) {
      auto it = stmt.find(e->source + "\x1f" + e->id);
      const std::string w = it == stmt.end() ? "" : it->second->feat ? it->second->feat->gate : gate_word(it->second->text);
      if (!w.empty()) gate = "\"" + it->second->text + "\" versions the feedback (" + w + ")";
      if (gate.empty()) { auto v = kb.versions.find(e->obj); if (v != kb.versions.end() && !v->second.empty()) gate = e->obj + " is versioned (" + join(v->second, ", ") + ")"; }
      if (!gate.empty()) break;
    }
    std::string conflicted;
    for (auto& e : comp) if (open_ents.count(e)) { conflicted = e; break; }
    if (!conflicted.empty()) { l.status = "conflicting"; l.why = conflicted + " is in an open conflict, so the loop feeds back contradictory state"; }
    else if (!gate.empty()) { l.status = "healthy"; l.why = gate; }
    else { l.status = "unbounded"; l.why = "outputs feed back with no version gate: each turn changes what produced it in place"; }
    out.push_back(l);
  }
  return out;
}
std::string js(const Loop& l) {
  std::vector<std::string> f;
  for (const Edge* e : l.feeds) f.push_back("{\"edge\":" + q(e->subj + " feeds " + e->obj) + ",\"evidence\":" + ev(*e) + "}");
  return "{\"type\":\"feedback_loop\",\"kind\":" + q(l.kind) + ",\"status\":" + q(l.status) + ",\"entities\":" + strs(l.ents) + ",\"feeds\":" + arr(f) +
         ",\"why\":" + q(l.why) + ",\"explanation\":" + q((l.kind == "static" ? "dependency cycle: " : "feedback loop: ") + join(l.order, " -> ") + " -> " + l.order[0]) + "}";
}
std::string loops_json(KB& kb) {
  std::vector<std::string> o;
  int bad = 0;
  for (auto& l : feedback_loops(kb)) {
    if (!std::any_of(l.ents.begin(), l.ents.end(), [&](const std::string& e) { return in_ws(kb, ctx_of(kb, e)); })) continue;
    bad += l.status != "healthy";
    o.push_back(js(l));
  }
  return "{\"loops\":" + arr(o) + ",\"count\":" + std::to_string(o.size()) + ",\"unhealthy\":" + std::to_string(bad) + "}";
}

// ---- graph: an entity's neighbourhood, laid out for drawing ----
// The relations within `hops` of the entity (either direction) in the active workspace: current ones (hedged when weaker than
// 1), denials, retracted ones and a former owner's, with what an impact walk from the entity reaches (strength, depth), its critical path and the
// dependency cycles. Nodes say whether they are stale, in an open conflict, ruled or caveated. The layout is layered: an edge
// points from a layer to a later one (back edges of cycles excepted), nodes within a layer ordered by their neighbours'
// positions to cut crossings; x and y are pixel positions, so a page only draws it.
std::string graph_json(KB& kb, const std::string& ent_arg, const std::string& hops_arg) {
  const std::string ent = ent_arg.empty() ? "" : lookup(kb, ent_arg);
  if (ent.empty() || !kb.ent_ctx.count(ent) || !in_ws(kb, ctx_of(kb, ent))) return "{\"error\":\"unknown entity\",\"entity\":" + q(ent_arg) + "}";
  const int hops = std::max(1, std::min(4, hops_arg.empty() ? 2 : atoi(hops_arg.c_str())));
  const size_t kMaxNodes = 40;
  const Scan& sc = scan(kb);
  // Candidate edges and their status.
  std::unordered_map<const Edge*, std::string> status;
  std::unordered_map<const Edge*, const Edge*> retracted_by;
  std::unordered_set<const Edge*> retraction_edges;
  for (auto& r : sc.retractions) { retracted_by[r.older] = r.newer; retraction_edges.insert(r.newer); }
  std::unordered_map<const Edge*, const Edge*> replaced_by;  // a former owner's edge, replaced by the new owner's
  for (auto& x : owner_changes(kb)) replaced_by[x.older] = x.newer;
  std::vector<const Edge*> cand;
  for (auto& e : kb.edges) {
    if (!in_ws(kb, e.ctx) || retraction_edges.count(&e)) continue;
    if (retracted_by.count(&e)) status[&e] = "retracted";
    else if (replaced_by.count(&e)) status[&e] = "superseded";
    else if (e.current && e.neg()) status[&e] = "denied";
    else if (walkable(kb, e)) status[&e] = e.weight < 1 ? "hedged" : "active";
    else continue;
    cand.push_back(&e);
  }
  // Neighbourhood: breadth first, either direction.
  std::vector<std::string> order{ent};
  std::map<std::string, int> dist{{ent, 0}};
  for (size_t i = 0; i < order.size() && order.size() < kMaxNodes; i++) {
    const std::string at = order[i];
    if (dist[at] >= hops) continue;
    for (const Edge* e : cand) {
      for (const std::string* nb : {&e->obj, &e->subj}) {
        const std::string& other = nb == &e->obj ? e->subj : e->obj;
        if (other != at || dist.count(*nb) || order.size() >= kMaxNodes) continue;
        dist[*nb] = dist[at] + 1;
        order.push_back(*nb);
      }
    }
  }
  std::map<std::string, int> idx;
  for (size_t i = 0; i < order.size(); i++) idx[order[i]] = (int)i;
  std::vector<const Edge*> drawn;
  std::set<std::string> seen_edge;
  for (const Edge* e : cand)
    if (idx.count(e->subj) && idx.count(e->obj) && e->subj != e->obj && seen_edge.insert(triple(*e) + "\x1f" + status[e]).second) drawn.push_back(e);
  // Impact from the entity: reach, strength and the critical path (deepest, then weakest).
  std::map<std::string, std::pair<int, double>> reach;
  std::unordered_set<const Edge*> critical;
  {
    auto rs = traverse(kb, ent, kImpactPreds, "affected", 5);
    const Reach* deep = nullptr;
    for (auto& r : rs) {
      reach[r.entity] = {r.depth, r.strength};
      if (!deep || r.depth > deep->depth || (r.depth == deep->depth && r.strength < deep->strength)) deep = &r;
    }
    if (deep) for (auto& h : deep->path) critical.insert(h.edge);
  }
  std::set<std::string> cyc_nodes;
  std::set<std::pair<std::string, std::string>> cyc_pairs;
  for (auto& c : dep_cycles(kb)) { std::set<std::string> in(c.begin(), c.end()); for (auto& n : c) cyc_nodes.insert(n);
    for (const Edge* e : drawn) if (e->pred == "depends_on" && in.count(e->subj) && in.count(e->obj)) cyc_pairs.insert({e->subj, e->obj}); }
  // Node flags.
  std::set<std::string> stale, conflicted, ruled, caveated;
  for (auto& x : supersessions(kb).stale) stale.insert(x);
  for (auto& c : sc.conflicts) if (c.unresolved && in_ws(kb, c.a ? c.a->ctx.str() : c.edge->ctx)) for (auto& e : c.ents) conflicted.insert(e);
  for (auto& f : kb.facts) {
    if (!f.current || !in_ws(kb, f.ctx)) continue;
    for (auto& e : f.ents) { if (f.modality == "rule") ruled.insert(e); if (f.kind == "caveat") caveated.insert(e); if (f.status == "deprecated") stale.insert(e); }
  }
  // Layers: longest path over the edges as stated (subject -> object), back edges found by depth-first search left out.
  const int n = (int)order.size();
  std::vector<std::vector<int>> out(n);
  for (const Edge* e : drawn) if (status[e] == "active" || status[e] == "hedged") out[idx[e->subj]].push_back(idx[e->obj]);
  for (auto& o : out) { std::sort(o.begin(), o.end()); o.erase(std::unique(o.begin(), o.end()), o.end()); }
  std::vector<int> color(n, 0), topo;
  std::set<std::pair<int, int>> back;
  for (int s0 = 0; s0 < n; s0++) {
    if (color[s0]) continue;
    std::vector<std::pair<int, size_t>> st{{s0, 0}};
    color[s0] = 1;
    while (!st.empty()) {
      auto& [v, k] = st.back();
      if (k < out[v].size()) {
        const int w = out[v][k++];
        if (color[w] == 1) back.insert({v, w});
        else if (!color[w]) { color[w] = 1; st.push_back({w, 0}); }
      } else { color[v] = 2; topo.push_back(v); st.pop_back(); }
    }
  }
  std::reverse(topo.begin(), topo.end());
  std::vector<int> layer(n, 0);
  for (int v : topo) for (int w : out[v]) if (!back.count({v, w})) layer[w] = std::max(layer[w], layer[v] + 1);
  // Denied, retracted and superseded edges do not order layers; a node reached only by them sits next to its neighbour.
  int nl = 0;
  for (int v = 0; v < n; v++) nl = std::max(nl, layer[v] + 1);
  std::vector<std::vector<int>> rows(nl);
  for (int v = 0; v < n; v++) rows[layer[v]].push_back(v);
  std::vector<std::vector<int>> nbr(n);
  for (const Edge* e : drawn) { int a = idx[e->subj], b = idx[e->obj]; nbr[a].push_back(b); nbr[b].push_back(a); }
  std::vector<double> pos(n, 0);
  auto place = [&]() { for (auto& r : rows) for (size_t i = 0; i < r.size(); i++) pos[r[i]] = (double)i; };
  place();
  for (int sweep = 0; sweep < 4; sweep++) {
    for (int li = 0; li < nl; li++) {
      const int l = sweep % 2 ? nl - 1 - li : li;
      std::vector<std::pair<double, int>> key;
      for (int v : rows[l]) {
        double sum = 0; int cnt = 0;
        for (int w : nbr[v]) if (layer[w] != l) { sum += pos[w]; cnt++; }
        key.push_back({cnt ? sum / cnt : pos[v], v});
      }
      std::stable_sort(key.begin(), key.end(), [](const std::pair<double, int>& a, const std::pair<double, int>& b) { return a.first < b.first; });
      for (size_t i = 0; i < key.size(); i++) { rows[l][i] = key[i].second; pos[key[i].second] = (double)i; }
    }
  }
  size_t tallest = 1;
  for (auto& r : rows) tallest = std::max(tallest, r.size());
  const int dx = 190, dy = 64, mx = 90, my = 34;
  std::vector<int> X(n), Y(n);
  for (int l = 0; l < nl; l++)
    for (size_t i = 0; i < rows[l].size(); i++) {
      X[rows[l][i]] = mx + l * dx;
      Y[rows[l][i]] = my + (int)std::lround(((double)i + ((double)tallest - (double)rows[l].size()) / 2.0) * dy);
    }
  std::vector<std::string> nodes, edges;
  for (int v = 0; v < n; v++) {
    const std::string& name = order[v];
    std::vector<std::string> flags;
    if (stale.count(name)) flags.push_back("stale");
    if (conflicted.count(name)) flags.push_back("conflict");
    if (ruled.count(name)) flags.push_back("rule");
    if (caveated.count(name)) flags.push_back("caveat");
    if (cyc_nodes.count(name)) flags.push_back("cycle");
    auto r = reach.find(name);
    nodes.push_back("{\"name\":" + q(name) + ",\"role\":" + q(name == ent ? "focus" : r != reach.end() ? "affected" : "related") + ",\"hops\":" + std::to_string(dist[name]) +
                    ",\"layer\":" + std::to_string(layer[v]) + ",\"x\":" + std::to_string(X[v]) + ",\"y\":" + std::to_string(Y[v]) +
                    (r != reach.end() ? ",\"depth\":" + std::to_string(r->second.first) + ",\"strength\":" + num(r->second.second) : "") + ",\"flags\":" + strs(flags) + "}");
  }
  int ncrit = 0;
  for (const Edge* e : drawn) {
    const int a = idx[e->subj], b = idx[e->obj];
    const bool crit = critical.count(e) > 0;
    ncrit += crit;
    const auto rb = retracted_by.find(e);
    edges.push_back("{\"from\":" + q(e->subj) + ",\"to\":" + q(e->obj) + ",\"predicate\":" + q(e->pred) + ",\"status\":" + q(status[e]) + ",\"weight\":" + num(e->weight) +
                    ",\"text\":" + q(edge_text(*e)) + ",\"critical\":" + (crit ? "true" : "false") + ",\"constraint\":" + (constraint_pred(e->pred) ? "true" : "false") +
                    ",\"cycle\":" + (cyc_pairs.count({e->subj, e->obj}) ? "true" : "false") + ",\"back\":" + (back.count({a, b}) || layer[b] <= layer[a] ? "true" : "false") +
                    (rb != retracted_by.end() ? ",\"retracted_by\":" + ev(*rb->second) : "") + ",\"evidence\":" + ev(*e) + "}");
  }
  return "{\"entity\":" + q(ent) + ",\"workspace\":" + q(kb.active_ws) + ",\"hops\":" + std::to_string(hops) + ",\"truncated\":" + (order.size() >= kMaxNodes ? "true" : "false") +
         ",\"width\":" + std::to_string(2 * mx + (nl - 1) * dx) + ",\"height\":" + std::to_string(2 * my + (int)(tallest - 1) * dy) +
         ",\"nodes\":" + arr(nodes) + ",\"edges\":" + arr(edges) + ",\"critical_hops\":" + std::to_string(ncrit) + "}";
}
std::string cycle_json(const std::vector<std::string>& c) {
  return "{\"type\":\"cycle\",\"entities\":" + strs(c) + ",\"explanation\":" + q("dependency cycle: " + join(c, " -> ") + " -> " + c[0]) + "}";
}
// What merging a fork would do to the store's health. Introduced: violations the fork has that the main store does not (an
// unresolved conflict, a dependency on something superseded, a definite breach of a rule's bound, a dependency cycle).
// Resolved: violations the main store has that the fork no longer has. A violation counts whether the fork adds the
// statement or the change that makes an existing one a violation.
struct Preview { std::vector<std::string> introduced, resolved; };
// A finding of main or of a branch, judged in one space (kernel CF): bits 0-2 its kind (0 conflict, 1 stale dependency,
// 2 rule violation, 3 dependency cycle, 4 adaptation loop), 3 main has it, 4 it blocks in main (an open conflict, a definite
// violation), 5 the branch has it, 6 it blocks in the branch, 7 a branch cycle contains it. Output: bit 0 the branch
// introduces it, bit 1 the branch resolves it. The merge gate is closed while anything is introduced.
uint32_t cf_rule(uint32_t x) {
  using qr::at;
  const uint32_t k = x & 7;
  const bool im = at(x, 3), mb = at(x, 4), inf = at(x, 5), fb = at(x, 6), grown = at(x, 7);
  if (k == 0 || k == 2) return qr::bit(inf && fb && !im, 0) | qr::bit(im && mb && !fb, 1);  // only what blocks counts
  if (k == 1 || k == 4) return qr::bit(inf && !im, 0) | qr::bit(im && !inf, 1);
  if (k == 3) return qr::bit(inf && !im, 0) | qr::bit(im && !inf && !grown, 1);            // gone, not grown into a larger cycle
  return 0;
}
uint32_t cf(uint32_t kind, bool in_main, bool main_blocks, bool in_fork, bool fork_blocks, bool grown = false) {
  using qr::bit;
  return qr::decide(qr::CF, kind | bit(in_main, 3) | bit(main_blocks, 4) | bit(in_fork, 5) | bit(fork_blocks, 6) | bit(grown, 7), cf_rule);
}
Preview preview(KB& base, KB& fork) {
  Preview p;
  auto conf_json = [](const Conf& c) { std::string j = js(c); j.replace(j.find(",\"type\":"), 8, ",\"conflict_type\":"); return "{\"type\":\"conflict\"," + j.substr(1); };
  std::set<std::string> base_all, base_open, fork_all, fork_open;
  for (auto& c : conflicts(base)) { base_all.insert(conf_key(c)); if (c.unresolved) base_open.insert(conf_key(c)); }
  for (auto& c : conflicts(fork)) { fork_all.insert(conf_key(c)); if (c.unresolved) fork_open.insert(conf_key(c)); }
  // Only unresolved conflicts block a merge: a context difference (scope_conditional) or a proposal is not a contradiction.
  for (auto& c : conflicts(fork)) if (cf(0, base_all.count(conf_key(c)), base_open.count(conf_key(c)), true, c.unresolved) & 1) p.introduced.push_back(conf_json(c));
  for (auto& c : conflicts(base)) if (cf(0, true, c.unresolved, fork_all.count(conf_key(c)), fork_open.count(conf_key(c))) & 2) p.resolved.push_back(conf_json(c));
  std::set<std::string> bd, fd;
  for (auto& d : stale_deps(base)) bd.insert(d.first);
  for (auto& d : stale_deps(fork)) { fd.insert(d.first); if (cf(1, bd.count(d.first), false, true, false) & 1) p.introduced.push_back(d.second); }
  for (auto& d : stale_deps(base)) if (cf(1, true, false, fd.count(d.first), false) & 2) p.resolved.push_back(d.second);
  std::set<std::string> bv, fv;
  for (auto& v : rule_violations(base)) bv.insert(violation_key(v));
  for (auto& v : rule_violations(fork)) {
    const bool definite = v.certainty == "definite";
    if (definite) fv.insert(violation_key(v));
    if (cf(2, bv.count(violation_key(v)), false, true, definite) & 1) p.introduced.push_back("{\"type\":\"rule_violation\"," + js(v).substr(1));
  }
  for (auto& v : rule_violations(base)) if (cf(2, true, v.certainty == "definite", fv.count(violation_key(v)), fv.count(violation_key(v))) & 2) p.resolved.push_back("{\"type\":\"rule_violation\"," + js(v).substr(1));
  const auto bc = dep_cycles(base), fc = dep_cycles(fork);
  for (auto& c : fc) if (cf(3, std::binary_search(bc.begin(), bc.end(), c), false, true, false) & 1) p.introduced.push_back(cycle_json(c));
  for (auto& c : bc) {
    const bool in_fork = std::binary_search(fc.begin(), fc.end(), c);
    const bool grown = !in_fork && std::any_of(fc.begin(), fc.end(), [&](const std::vector<std::string>& f) { return std::includes(f.begin(), f.end(), c.begin(), c.end()); });
    if (cf(3, true, false, in_fork, false, grown) & 2) p.resolved.push_back(cycle_json(c));
  }
  // Adaptation loops that feed back unbounded or conflicting state (a healthy, versioned loop blocks nothing).
  auto bad_loops = [](KB& k) {
    std::map<std::string, std::string> m;
    for (auto& l : feedback_loops(k)) if (l.kind == "adaptation_loop" && l.status != "healthy") m[join(l.ents, "|") + "|" + l.status] = js(l);
    return m;
  };
  const auto bl = bad_loops(base), fl = bad_loops(fork);
  for (auto& [k, j] : fl) if (cf(4, bl.count(k), false, true, false) & 1) p.introduced.push_back(j);
  for (auto& [k, j] : bl) if (cf(4, true, false, fl.count(k), false) & 2) p.resolved.push_back(j);
  return p;
}
std::string violations(KB& base, KB& fork) { return arr(preview(base, fork).introduced); }

const std::string& item_id(const KB& kb, const Item& i) { return i.fact >= 0 ? kb.facts[(size_t)i.fact].id : i.id; }
const std::string& item_text(const KB& kb, const Item& i) { return i.fact >= 0 ? kb.facts[(size_t)i.fact].text : i.text; }
std::string version_items(const KB& kb, const std::vector<Item>& v) {
  std::vector<std::string> o;
  for (auto& i : v) o.push_back("{\"id\":" + q(item_id(kb, i)) + ",\"kind\":" + q(i.kind) + ",\"text\":" + q(item_text(kb, i)) + "}");
  return arr(o);
}
// State evolution of one source: what each version added or removed relative to the previous one.
std::string history(KB& kb, const std::string& ref) {
  std::vector<std::string> out;
  auto it = kb.vers.find(ref);
  if (it == kb.vers.end()) return "[]";
  auto key = [&](const Item& i) { return i.kind + "|" + item_id(kb, i); };
  for (size_t n = 0; n < it->second.size(); n++) {
    auto& cur = it->second[n];
    std::set<std::string> a, b;
    if (n) for (auto& i : it->second[n - 1].items) a.insert(key(i));
    for (auto& i : cur.items) b.insert(key(i));
    std::vector<Item> added, removed;
    for (auto& i : cur.items) if (!a.count(key(i))) added.push_back(i);
    if (n) for (auto& i : it->second[n - 1].items) if (!b.count(key(i))) removed.push_back(i);
    out.push_back("{\"commit\":" + q(cur.commit) + ",\"time\":" + num((double)cur.time) + ",\"added\":" + version_items(kb, added) + ",\"removed\":" + version_items(kb, removed) + "}");
  }
  return arr(out);
}

// ---- semantic diff: what a change did to the knowledge, beside what it did to the text ----
// Between two states (two versions of a record, or the knowledge as of two commits): statements are matched by id (the same
// text in the same source), then the unmatched ones by wording skeleton within a source and kind, which pairs "latency is 200
// ms" with "latency is 450 ms in EU" as one modified claim (value and scope changed) rather than a removal and an addition.
// Relations are matched by subject, predicate and object; conflicts by the statements in them, so a conflict an edit creates
// is new and one it removes is resolved.
struct State { std::vector<Fact*> facts; std::vector<const Edge*> edges; };
std::string change(const char* field, const std::string& from, const std::string& to) {
  return "{\"field\":" + q(field) + ",\"from\":" + from + ",\"to\":" + to + "}";
}
std::string fact_brief(const Fact& f) {
  return "{\"kind\":" + q(f.kind) + ",\"text\":" + q(f.text) + ",\"confidence\":" + num(f.conf) + ",\"modality\":" + q(f.modality) +
         ",\"scope\":" + scope_json(f.scope) + "," + ev(f).substr(1);
}
std::string edge_brief(const Edge& e) {
  return "{\"subject\":" + q(e.subj) + ",\"predicate\":" + q(e.pred) + ",\"object\":" + q(e.obj) + ",\"weight\":" + num(e.weight) +
         ",\"modality\":" + q(e.modality) + polarity_json(e) + "," + ev(e).substr(1);
}
std::string diff_conf_key(const Conf& c) {
  if (c.edge) return "edge|" + c.edge->subj + "|" + c.edge->obj;
  std::string x = c.a->source + "|" + text_key(*c.a), y = c.b->source + "|" + text_key(*c.b);
  if (y < x) std::swap(x, y);
  return c.reason + "|" + x + "|" + y;
}
// A commit-to-commit delta (kernel DELTA): bit 0 text, 1 value, 2 polarity, 3 scope, 4 confidence (a relation's weight),
// 5 modality, 6 status changed. Output: 1 the claim or relation was modified.
uint32_t delta_rule(uint32_t x) { return (x & 0x7f) != 0; }
// Each kernel's C++ reference, by kernel (the rules' calls fall back to it as the C++ passes' calls do).
KernelRef kernel_ref(int k) {
  switch (k) {
    case qr::PAIR: return pair_rule;
    case qr::CLASSIFY: return classify_rule;
    case qr::STATUS: return status_rule;
    case qr::EDGE: return edge_rule;
    case qr::OWNER: return owner_rule;
    case qr::DELTA: return delta_rule;
    case qr::GATE: return gate_rule;
    case qr::BOUND: return bound_rule;
    default: return cf_rule;
  }
}
std::string semantic_diff(const State& A, const State& B, bool by_source) {
  for (auto* st : {&A, &B})
    actor::parallel_for(st->facts.size(), 128, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) { Fact* f = st->facts[i]; if (!f->sk_ok) { f->sk = skel_of(*f); f->sk_ok = true; } } });
  auto id_key = [&](const Fact* f) { return (by_source ? f->source : "") + "|" + f->kind + "|" + text_key(*f); };
  auto sk_key = [&](const Fact* f) { return (by_source ? f->source : "") + "|" + f->kind + "|" + bucket_key(*f); };
  std::map<std::string, std::vector<const Fact*>> in_b;
  for (Fact* f : B.facts) in_b[id_key(f)].push_back(f);
  std::vector<const Fact*> gone, fresh;
  std::vector<std::pair<const Fact*, const Fact*>> same;
  for (Fact* f : A.facts) {
    auto it = in_b.find(id_key(f));
    if (it == in_b.end() || it->second.empty()) { gone.push_back(f); continue; }
    same.push_back({f, it->second.front()});
    it->second.erase(it->second.begin());
  }
  for (Fact* f : B.facts) { auto& v = in_b[id_key(f)]; if (std::find(v.begin(), v.end(), f) != v.end()) fresh.push_back(f); }
  // Pair the leftovers by skeleton, in order.
  std::map<std::string, std::vector<const Fact*>> fresh_by;
  for (const Fact* f : fresh) fresh_by[sk_key(f)].push_back(f);
  std::vector<const Fact*> removed;
  std::set<const Fact*> paired;
  for (const Fact* f : gone) {
    auto it = fresh_by.find(sk_key(f));
    if (it == fresh_by.end() || it->second.empty()) { removed.push_back(f); continue; }
    same.push_back({f, it->second.front()});
    paired.insert(it->second.front());
    it->second.erase(it->second.begin());
  }
  std::vector<std::string> added_j, removed_j, modified_j;
  for (const Fact* f : fresh) if (!paired.count(f)) added_j.push_back(fact_brief(*f));
  for (const Fact* f : removed) removed_j.push_back(fact_brief(*f));
  for (auto& [a, b] : same) {
    std::vector<std::string> ch;
    uint32_t d = 0;
    if (text_key(*a) != text_key(*b)) { d |= 1; ch.push_back(change("text", q(a->text), q(b->text))); }
    if (a->sk.nums != b->sk.nums) { d |= 2; ch.push_back(change("value", q(a->sk.nums), q(b->sk.nums))); }
    if (a->sk.neg != b->sk.neg) { d |= 4; ch.push_back(change("polarity", a->sk.neg ? "\"negative\"" : "\"positive\"", b->sk.neg ? "\"negative\"" : "\"positive\"")); }
    if (scope_json(a->scope) != scope_json(b->scope)) { d |= 8; ch.push_back(change("scope", scope_json(a->scope), scope_json(b->scope))); }
    if (a->conf != b->conf) { d |= 16; ch.push_back(change("confidence", num(a->conf), num(b->conf))); }
    if (a->modality != b->modality) { d |= 32; ch.push_back(change("modality", q(a->modality), q(b->modality))); }
    if (a->status != b->status) { d |= 64; ch.push_back(change("status", q(a->status), q(b->status))); }
    if (qr::decide(qr::DELTA, d, delta_rule)) modified_j.push_back("{\"before\":" + fact_brief(*a) + ",\"after\":" + fact_brief(*b) + ",\"changes\":" + arr(ch) + "}");
  }
  // Relations.
  auto rel_key = [&](const Edge* e) { return (by_source ? e->source : "") + "|" + e->subj + "|" + e->pred + "|" + e->obj; };
  std::map<std::string, const Edge*> ea, eb;
  for (const Edge* e : A.edges) ea.emplace(rel_key(e), e);
  for (const Edge* e : B.edges) eb.emplace(rel_key(e), e);
  std::vector<std::string> radd, rrem, rmod;
  for (auto& [k, e] : eb) if (!ea.count(k)) radd.push_back(edge_brief(*e));
  for (auto& [k, e] : ea) {
    auto it = eb.find(k);
    if (it == eb.end()) { rrem.push_back(edge_brief(*e)); continue; }
    std::vector<std::string> ch;
    uint32_t d = 0;
    if (e->weight != it->second->weight) { d |= 16; ch.push_back(change("weight", num(e->weight), num(it->second->weight))); }
    if (e->modality != it->second->modality) { d |= 32; ch.push_back(change("modality", q(e->modality), q(it->second->modality))); }
    if (e->negation != it->second->negation) {
      d |= 4;
      ch.push_back(change("polarity", e->neg() ? "\"negative\"" : "\"positive\"", it->second->neg() ? "\"negative\"" : "\"positive\""));
    }
    if (qr::decide(qr::DELTA, d, delta_rule)) rmod.push_back("{\"before\":" + edge_brief(*e) + ",\"after\":" + edge_brief(*it->second) + ",\"changes\":" + arr(ch) + "}");
  }
  // Conflicts.
  Scan sa = scan(A.facts, A.edges), sb = scan(B.facts, B.edges);
  std::set<std::string> ka, kb_;
  for (auto& c : sa.conflicts) ka.insert(diff_conf_key(c));
  for (auto& c : sb.conflicts) kb_.insert(diff_conf_key(c));
  std::vector<std::string> cnew, cres;
  for (auto& c : sb.conflicts) if (!ka.count(diff_conf_key(c))) cnew.push_back(js(c));
  for (auto& c : sa.conflicts) if (!kb_.count(diff_conf_key(c))) cres.push_back(js(c));
  return "\"added_claims\":" + arr(added_j) + ",\"removed_claims\":" + arr(removed_j) + ",\"modified_claims\":" + arr(modified_j) +
         ",\"added_relations\":" + arr(radd) + ",\"removed_relations\":" + arr(rrem) + ",\"modified_relations\":" + arr(rmod) +
         ",\"new_conflicts\":" + arr(cnew) + ",\"resolved_conflicts\":" + arr(cres);
}
// Two analyzer records of one source: the semantic diff, the entities each has that the other lacks, and the cause:
// source_edit (the text changed), reanalysis (the analyzer or schema changed), both, or none.
std::string semdiff(const std::string& old_json, const std::string& new_json) {
  Parser pa(old_json), pb(new_json);
  J ja = pa.all(), jb = pb.all();
  if (ja.t != 'o' || jb.t != 'o' || !pa.ok || !pb.ok) return "{\"error\":\"bad record\"}";
  KB k;  // one alias space, so "Checkout Svc" in the old record and "Checkout Service" in the new one are one entity
  add_record(k, ja, "old", 0);
  add_record(k, jb, "new", 0);
  State A, B;
  for (auto& f : k.facts) if (f.status != "removed") (f.seq == 1 ? A : B).facts.push_back(&f);
  for (auto& e : k.edges) (e.seq == 1 ? A : B).edges.push_back(&e);
  const J &sa = ja.at("source"), &sb = jb.at("source");
  const bool edited = sa.at("hash").s != sb.at("hash").s;
  const bool reanalyzed = sa.at("analyzer").s != sb.at("analyzer").s || sa.at("schema_version").s != sb.at("schema_version").s;
  auto ent_ids = [](const J& r) {
    std::set<std::string> ids;
    for (auto& e : r.at("entities").a) ids.insert(e.t == 's' ? canon_id(e.s) : e.at("id").s);
    return ids;
  };
  std::set<std::string> ea = ent_ids(ja), eb = ent_ids(jb);
  std::vector<std::string> eadd, erem;
  for (auto& x : eb) if (!ea.count(x)) eadd.push_back(x);
  for (auto& x : ea) if (!eb.count(x)) erem.push_back(x);
  auto pair = [](const std::string& a, const std::string& b) { return "{\"from\":" + q(a) + ",\"to\":" + q(b) + "}"; };
  return "{\"cause\":" + q(edited && reanalyzed ? "both" : edited ? "source_edit" : reanalyzed ? "reanalysis" : "none") +
         ",\"source_hash\":" + pair(sa.at("hash").s, sb.at("hash").s) + ",\"analyzer\":" + pair(sa.at("analyzer").s, sb.at("analyzer").s) +
         ",\"schema_version\":" + pair(sa.at("schema_version").s, sb.at("schema_version").s) + "," + semantic_diff(A, B, false) +
         ",\"added_entities\":" + strs(eadd) + ",\"removed_entities\":" + strs(erem) + "}";
}
// The knowledge as of a commit: per source, its latest version added up to the last version that commit added. "" before
// the first version (nothing), "now" or "" as the later end: every current statement.
long seq_of(const KB& kb, const std::string& commit, bool upper) {
  if (commit.empty()) return upper ? kb.seq : 0;
  if (commit == "now") return kb.seq;
  long s = -1;
  for (auto& kv : kb.vers) for (auto& v : kv.second) if (v.commit == commit) s = std::max(s, v.seq);
  return s;
}
State state_at(KB& kb, long seq) {
  std::map<std::string, long> latest;
  for (auto& kv : kb.vers) for (auto& v : kv.second) if (v.seq <= seq) latest[kv.first] = std::max(latest[kv.first], v.seq);
  State st;
  auto in = [&](const std::string& src, long s) { auto it = latest.find(src); return it != latest.end() && it->second == s; };
  for (auto& f : kb.facts) if (in(f.source, f.seq) && f.until > f.seq) st.facts.push_back(&f);  // (not a diff's removed line)
  for (auto& e : kb.edges) if (in(e.source, e.seq)) st.edges.push_back(&e);
  return st;
}
// What one version of a source changed against the version before it, in words: statements and relations modified (matched
// as semantic_diff matches them: "200 ms" -> "now 250 ms" is one modified claim, not a removal and an addition), added and removed.
std::string version_change(KB& kb, const std::string& ref, const Ver& before, const Ver& after, int& na, int& nr, int& nm) {
  State A, B;
  for (auto& f : kb.facts) if (f.source == ref && f.until > f.seq) { if (f.seq == before.seq) A.facts.push_back(&f); else if (f.seq == after.seq) B.facts.push_back(&f); }
  for (auto& e : kb.edges) if (e.source == ref) { if (e.seq == before.seq) A.edges.push_back(&e); else if (e.seq == after.seq) B.edges.push_back(&e); }
  const std::string js_diff = "{" + semantic_diff(A, B, true) + "}";
  Parser p(js_diff);
  const J d = p.val();
  auto rel = [](const J& r) { return r.at("subject").s + (r.at("polarity").s == "negative" ? " not " : " ") + r.at("predicate").s + " " + r.at("object").s; };
  auto val = [](const J& v) { return v.t == 's' ? v.s : v.t == 'd' ? num(v.d) : v.t == 'o' ? std::string(v.o.empty() ? "unscoped" : "scoped") : std::string(""); };
  std::vector<std::string> mod, add, rem;
  for (auto& m : d.at("modified_claims").a) {
    std::string ch;
    for (auto& c : m.at("changes").a) if (c.at("field").s != "text") ch += (ch.empty() ? "" : ", ") + c.at("field").s + " " + val(c.at("from")) + " -> " + val(c.at("to"));
    const std::string& b = m.at("before").at("text").s, &a = m.at("after").at("text").s;
    mod.push_back((b == a ? a : b + " -> " + a) + (ch.empty() ? "" : " (" + ch + ")"));
  }
  for (auto& m : d.at("modified_relations").a) {
    std::string ch;
    for (auto& c : m.at("changes").a) ch += (ch.empty() ? "" : ", ") + c.at("field").s + " " + val(c.at("from")) + " -> " + val(c.at("to"));
    mod.push_back(rel(m.at("after")) + " (" + ch + ")");
  }
  for (auto& c : d.at("added_claims").a) add.push_back(c.at("text").s);
  for (auto& r : d.at("added_relations").a) add.push_back(rel(r));
  for (auto& c : d.at("removed_claims").a) rem.push_back(c.at("text").s);
  for (auto& r : d.at("removed_relations").a) rem.push_back(rel(r));
  na = (int)add.size(); nr = (int)rem.size(); nm = (int)mod.size();
  auto part = [](const char* label, const std::vector<std::string>& v) {
    std::string o;
    for (auto& x : v) o += (o.empty() ? "" : "; ") + x;
    return v.empty() ? std::string() : std::string(label) + " [" + o + "]";
  };
  std::string out;
  for (auto x : {part("modified", mod), part("added", add), part("removed", rem)}) if (!x.empty()) out += (out.empty() ? "" : ", ") + x;
  return out.empty() ? "no change in meaning" : out;
}
std::string kb_diff(KB& kb, const std::string& from, const std::string& to) {
  Timer timer("diff");
  long a = seq_of(kb, from, false), b = seq_of(kb, to, true);
  if (a < 0) return "{\"error\":\"unknown commit\",\"commit\":" + q(from) + "}";
  if (b < 0) return "{\"error\":\"unknown commit\",\"commit\":" + q(to) + "}";
  std::set<std::string> touched;
  for (auto& kv : kb.vers) for (auto& v : kv.second) if (v.seq > std::min(a, b) && v.seq <= std::max(a, b)) touched.insert(kv.first);
  return "{\"from\":" + q(from) + ",\"to\":" + q(to.empty() ? "now" : to) + ",\"sources_changed\":" + strs(std::vector<std::string>(touched.begin(), touched.end())) +
         "," + semantic_diff(state_at(kb, a), state_at(kb, b), true) + "}";
}

// ---- select: composable filters over statements and relations ----
// One JSON object; every key given must hold (they compose with AND). Statements: entity (a name, alias or canonical id), ids,
// kind (claim, decision, caveat, or a list of them), modality, polarity (positive, negative), source, text (substring, any
// case), scope ({dimension: value}; a time window matches by containment), unscoped, min_confidence (as extracted),
// min_effective_confidence and effective_confidence_below (after guardrails), qualified (some guardrail applies), grounded
// (mentions an entity), actor (a name) and actor_role, standard (PCI DSS, GDPR, ...), has_conflict (in an open conflict),
// conflict_type (one or a list) and conflict_status (open, resolved, context_difference), superseded (an update, retraction
// or owner change overrides it), outdated (superseded, or about a superseded entity), violates_rule (breaks a rule's bound),
// expired (its time window ended by `date`) and aging (an observation older than stale_after_days at `date`; `date` defaults
// to the newest date in the store, as audit's as_of does). Relations: entity (either end), ids, predicate, modality, polarity,
// source, text, min_confidence (strength), stale_dependency (depends on a superseded entity); kind "relationship" or a
// predicate selects relations only, a statement-only key statements only. For both: as_of (a commit: the knowledge then,
// instead of now), added_between ([from, to] commits: what the later state has that the earlier lacked), reachable_from
// ({entity, max_hops, predicates, direction}: about an entity that walk reaches, the start included), limit (200).
// Every result says why it matched: `why` has one line per filter, naming the value it was judged on (its effective confidence
// and the guardrails behind it, what supersedes it and in which commit, the id of the statement it conflicts with, ...). Every
// statement also carries effective_confidence, superseded_by and conflicts_with whatever the filters, and every relation
// retracted_by, so no result is read without them. An unknown key is an error, so a typo never silently selects everything.
bool fold_has(const std::string& hay, const std::string& needle) { return lower(hay).find(lower(needle)) != std::string::npos; }
// A statement's text contains `needle` (any case). Read without its text (2.0), it has each of the needle's words that can say
// what a statement is about, by hash (the words it is about, its entities' names among them, each also as its abbreviation's
// expansion): whole words, not parts of words, and only in a statement that names entities. A needle with no such word
// matches no statement read without its text.
bool text_has(const Fact& f, const std::string& needle) {
  if (!f.feat) return fold_has(f.text, needle);
  bool any = false;
  for (auto& w : words(needle)) {
    if (!about_word(w)) continue;
    any = true;
    const std::string h = word_hash(w), a = word_hash(abbr(w));
    if (!std::any_of(f.feat->about.begin(), f.feat->about.end(), [&](const std::pair<std::string, std::string>& p) {
          return same_hash(p.first, h) || same_hash(p.second, h) || same_hash(p.first, a) || same_hash(p.second, a);
        }))
      return false;
  }
  return any;
}
// The end of a time window: "2025-Q3" ends 2025-10-01, "2025-03" 2025-04-01, "2025" 2026-01-01, "a..b" when b ends, "a.." never.
long window_end(const std::string& w) {
  size_t dots = w.find("..");
  std::string last = dots == std::string::npos ? w : w.substr(dots + 2);
  if (last.empty() || day_of(last) < 0) return -1;
  long y = atol(last.substr(0, 4).c_str());
  unsigned m = 1;
  if (last.size() >= 7 && last[4] == '-') {
    if (last[5] == 'Q') return days_from_civil(last[6] == '4' ? y + 1 : y, last[6] == '4' ? 1 : 1 + 3 * (last[6] - '0'), 1);
    if (last[5] == 'H') return days_from_civil(last[6] == '2' ? y + 1 : y, last[6] == '2' ? 1 : 7, 1);
    m = (unsigned)atoi(last.substr(5, 2).c_str());
    if (last.size() >= 10) return day_of(last) + 1;
    return days_from_civil(m == 12 ? y + 1 : y, m == 12 ? 1 : m + 1, 1);
  }
  return days_from_civil(y + 1, 1, 1);
}
// What supersedes each statement of a state: an update or a retraction (from its scan) or a new owner (from its edges); as
// JSON and as a line for `why`.
struct Super { std::string json, why; };
std::map<const Fact*, Super> superseded_in(const Scan& sc, const std::vector<Fact*>& facts, const std::vector<const Edge*>& edges) {
  std::map<const Fact*, Super> over;
  for (auto& o : sc.overrides)
    if (o.older && o.newer)
      over.emplace(o.older, Super{"{\"kind\":\"update\",\"delta\":" + delta_json(o) + ",\"by\":" + side(o.newer) + "}",
                                  "superseded (update" + (o.reason == "value" ? " " + o.older->sk.nums + " -> " + o.newer->sk.nums : std::string(", polarity")) +
                                      ") by \"" + o.newer->text + "\" @" + o.newer->commit});
  for (auto& r : sc.retractions)
    if (r.older_fact && r.newer_fact)
      over.emplace(r.older_fact, Super{"{\"kind\":\"retraction\",\"delta\":{\"reason\":\"polarity\",\"from\":\"positive\",\"to\":\"negative\"},\"by\":" + side(r.newer_fact) + "}",
                                       "retracted by \"" + r.newer_fact->text + "\" @" + r.newer_fact->commit});
  std::map<std::string, std::pair<std::string, std::string>> owner_of;  // the statement of an older owns edge -> the newer owner
  for (auto& x : owner_changes(edges))
    owner_of.emplace(x.older->id, std::make_pair("{\"kind\":\"owner_change\",\"delta\":{\"reason\":\"owner\",\"from\":" + q(x.older->subj) + ",\"to\":" + q(x.newer->subj) +
                                                     "},\"by\":" + ev(*x.newer) + "}",
                                                 "superseded (owner " + x.older->subj + " -> " + x.newer->subj + ") @" + x.newer->commit));
  for (Fact* f : facts) { auto it = owner_of.find(f->id); if (it != owner_of.end()) over.emplace(f, Super{it->second.first, it->second.second}); }
  return over;
}
// Superseded entities of a state: the objects of its supersedes edges (asserted, not retracted) and what deprecated statements name.
std::set<std::string> stale_in(const std::vector<Fact*>& facts, const std::vector<const Edge*>& edges, const EdgeJudgment& jd) {
  std::set<std::string> out;
  for (const Edge* e : edges) if (e->pred == "supersedes" && !e->neg() && !jd.retracted.count(e)) out.insert(e->obj);
  for (const Fact* f : facts) if (f->status == "deprecated") out.insert(f->ents.begin(), f->ents.end());
  return out;
}
// "PCI" matches "PCI DSS", "soc2" matches "SOC 2": letters and digits, any case, as a prefix.
std::string alnum_lower(const std::string& s) { std::string o; for (char c : s) if (isalnum((unsigned char)c)) o += (char)tolower((unsigned char)c); return o; }
// select, written to `sink` a piece at a time; each statement row it lists also goes, whole, to `fact_rows` when given.
void select_out(KB& kb, const std::string& spec_arg, const JOut& sink, const JOut& fact_rows = JOut()) {
  Timer timer("select");
  const std::string spec = spec_arg.empty() ? "{}" : spec_arg;
  Parser parser(spec);
  const J j = parser.all();
  if (j.t != 'o' || !parser.ok) return sink("{\"error\":\"bad filter\"}");
  static actor::Lazy<const std::set<std::string>> fact_only_;
  const std::set<std::string>& fact_only = fact_only_([] { return std::set<std::string>{"scope", "unscoped", "min_effective_confidence", "effective_confidence_below", "qualified", "has_conflict",
                                                  "conflict_type", "conflict_status", "superseded", "outdated", "grounded", "standard",
                                                  "violates_rule", "expired", "aging", "budget_risk", "evidence", "optimization"}; });
  static actor::Lazy<const std::set<std::string>> edge_only_;
  const std::set<std::string>& edge_only = edge_only_([] { return std::set<std::string>{"stale_dependency", "stale_cache"}; });
  static actor::Lazy<const std::set<std::string>> keys_;
  const std::set<std::string>& keys = keys_([] { return std::set<std::string>{"entity", "ids", "kind", "predicate", "modality", "polarity", "source", "text", "workspace", "min_confidence", "min_effective_confidence",
                                             "effective_confidence_below", "qualified", "grounded", "actor", "actor_role", "standard", "has_conflict", "conflict_type",
                                             "conflict_status", "superseded", "outdated", "violates_rule", "expired", "aging", "stale_after_days", "date",
                                             "stale_dependency", "scope", "unscoped", "as_of", "added_between", "reachable_from", "limit", "context",
                                             "budget_risk", "evidence", "optimization", "stale_cache"}; });
  bool want_facts = true, want_edges = true;
  for (auto& kv : j.o) {
    if (!keys.count(kv.first)) return sink("{\"error\":\"unknown filter\",\"key\":" + q(kv.first) + "}");
    if (fact_only.count(kv.first)) want_edges = false;
    if (edge_only.count(kv.first)) want_facts = false;
  }
  auto list = [](const J& v) { std::set<std::string> s; if (v.t == 's') s.insert(v.s); for (auto& x : v.a) if (x.t == 's') s.insert(x.s); return s; };
  const std::set<std::string> kinds = list(j.at("kind")), ctypes = list(j.at("conflict_type")), ids = list(j.at("ids"));
  for (auto& k : kinds) if (k != "relationship" && k != "claim" && k != "decision" && k != "caveat") return sink("{\"error\":\"unknown kind\",\"kind\":" + q(k) + "}");
  if (!kinds.empty()) {
    if (!kinds.count("relationship")) want_edges = false;
    if (kinds.size() == 1 && kinds.count("relationship")) want_facts = false;
  }
  const J& pred = j.at("predicate");
  if (pred.t == 's') want_facts = false;
  const std::string pol = j.at("polarity").s, cstatus = j.at("conflict_status").s;
  if (j.at("polarity").t == 's' && pol != "positive" && pol != "negative") return sink("{\"error\":\"polarity is positive or negative\"}");
  if (j.at("conflict_status").t == 's' && cstatus != "open" && cstatus != "resolved" && cstatus != "context_difference")
    return sink("{\"error\":\"conflict_status is open, resolved or context_difference\"}");
  const long day = j.at("date").t == 's' ? day_of(j.at("date").s) : newest_day(kb);
  if (j.at("date").t == 's' && day < 0) return sink("{\"error\":\"bad date\",\"date\":" + q(j.at("date").s) + "}");
  const long stale_after = j.at("stale_after_days").t == 'd' ? (long)j.at("stale_after_days").d : 365;
  const AsOf at(kb, day, j.at("date").t == 's');
  const std::set<std::string> ctxs = list(j.at("context"));
  // The state: now, as of a commit, or what was added between two.
  State st;
  if (j.at("as_of").t == 's') {
    long a = seq_of(kb, j.at("as_of").s, true);
    if (a < 0) return sink("{\"error\":\"unknown commit\",\"commit\":" + q(j.at("as_of").s) + "}");
    st = state_at(kb, a);
  } else {
    for (auto& f : kb.facts) if (f.current) st.facts.push_back(&f);
    for (auto& e : kb.edges) if (e.current) st.edges.push_back(&e);
  }
  {  // the workspace asked for, else the active one ("*": all)
    const std::string ws = j.at("workspace").t == 's' ? j.at("workspace").s : kb.active_ws;
    auto out = [&](const std::string& ctx) { return ws != "*" && ws_of(kb, ctx) != ws; };
    st.facts.erase(std::remove_if(st.facts.begin(), st.facts.end(), [&](const Fact* f) { return out(f->ctx); }), st.facts.end());
    st.edges.erase(std::remove_if(st.edges.begin(), st.edges.end(), [&](const Edge* e) { return out(e->ctx); }), st.edges.end());
  }
  const J& range = j.at("added_between");
  if (range.t == 'a') {
    if (range.a.size() != 2) return sink("{\"error\":\"added_between takes [from, to]\"}");
    long a = seq_of(kb, range.a[0].s, false), b = seq_of(kb, range.a[1].s, true);
    if (a < 0 || b < 0) return sink("{\"error\":\"unknown commit\",\"commit\":" + q(a < 0 ? range.a[0].s : range.a[1].s) + "}");
    State before = state_at(kb, a), after = state_at(kb, b);
    std::set<std::string> had;
    for (Fact* f : before.facts) had.insert(f->source + "|" + f->kind + "|" + text_key(*f));
    for (const Edge* e : before.edges) had.insert(e->source + "|rel|" + e->subj + "|" + e->pred + "|" + e->obj + "|" + e->negation);
    State added;
    for (Fact* f : after.facts) if (!had.count(f->source + "|" + f->kind + "|" + text_key(*f))) added.facts.push_back(f);
    for (const Edge* e : after.edges) if (!had.count(e->source + "|rel|" + e->subj + "|" + e->pred + "|" + e->obj + "|" + e->negation)) added.edges.push_back(e);
    if (j.at("as_of").t == 's') {  // both: what was added in the range and is still there as of the commit
      std::set<const void*> in;
      for (Fact* f : st.facts) in.insert(f);
      for (const Edge* e : st.edges) in.insert(e);
      added.facts.erase(std::remove_if(added.facts.begin(), added.facts.end(), [&](Fact* f) { return !in.count(f); }), added.facts.end());
      added.edges.erase(std::remove_if(added.edges.begin(), added.edges.end(), [&](const Edge* e) { return !in.count(e); }), added.edges.end());
    }
    st = added;
  }
  // The state is the first reason a record is listed: as of a commit, or added (at its commit) between two.
  auto state_why = [&](std::vector<std::string>& why, const std::string& commit) {
    if (range.t == 'a') why.push_back("added between " + range.a[0].s + " and " + range.a[1].s + " (" + commit + ")");
    if (j.at("as_of").t == 's') why.push_back("as of " + j.at("as_of").s);
  };
  std::string ent;
  if (j.at("entity").t == 's') ent = lookup(kb, j.at("entity").s);
  std::set<std::string> reach;
  std::string reach_start;
  const J& rf = j.at("reachable_from");
  if (rf.t == 'o') {
    reach_start = lookup(kb, rf.at("entity").s);
    int h = rf.at("max_hops").t == 'd' ? (int)rf.at("max_hops").d : 3;
    const std::string dir = rf.at("direction").s.empty() ? "out" : rf.at("direction").s;
    if (!qr::masks || !qr::masks->reach(kb, reach_start, rf.at("predicates").s, dir, h > 0 ? h : 3, reach)) {
      reach.insert(reach_start);
      for (auto& r : traverse(kb, reach_start, rf.at("predicates").s, dir, h > 0 ? h : 3)) reach.insert(r.entity);
    }
  }
  // Guardrails for effective confidence; the conflict scan of the selected state for conflicts and for what is superseded, so a
  // query never presents an old value as simply current; the state's denials, superseded entities and rule violations.
  const Guards& g = guards(kb);
  prime(g, std::vector<const Fact*>(st.facts.begin(), st.facts.end()));  // every candidate's qualification, in parallel
  const bool now = j.at("as_of").t != 's' && range.t != 'a';
  Scan then;
  EdgeJudgment jd_then;
  if (!now) { then = scan(st.facts, st.edges); jd_then = judge_edges(st.edges); }
  const Scan& sc = now ? scan(kb) : then;
  const EdgeJudgment& jd = now ? judged(kb) : jd_then;
  std::map<const Fact*, std::vector<const Conf*>> in_conf;
  for (auto& c : sc.conflicts) if (c.a && c.b) { in_conf[c.a].push_back(&c); in_conf[c.b].push_back(&c); }
  {  // an asserted conflict (a "contradicts" relation) is in the statement that asserts it
    std::map<std::string, Fact*> by_id;
    for (Fact* f : st.facts) by_id.emplace(f->source + "|" + f->id, f);
    for (auto& c : sc.conflicts)
      if (!c.a && c.edge) if (auto it = by_id.find(c.edge->source + "|" + c.edge->id); it != by_id.end()) in_conf[it->second].push_back(&c);
  }
  std::vector<const Edge*> live;
  for (const Edge* e : st.edges) if (!e->neg() && !jd.retracted.count(e)) live.push_back(e);
  const auto over = superseded_in(sc, st.facts, live);
  const std::set<std::string> stale = stale_in(st.facts, st.edges, jd);
  std::map<const Fact*, std::vector<Violation>> broke;
  if (j.at("violates_rule").t == 'b') {
    std::vector<const Fact*> cf(st.facts.begin(), st.facts.end());
    for (auto& v : rule_violations(cf, sc)) broke[v.stmt].push_back(v);
  }
  std::map<const Fact*, std::vector<std::string>> at_risk;  // budget_risk: the current knowledge's risks (budgets are judged now)
  if (j.at("budget_risk").t == 'b') for (auto& x : budget_risks(kb)) at_risk[x.stmt].push_back(x.kind + ": " + x.why);
  std::map<const Edge*, std::string> stale_cache;
  if (j.at("stale_cache").t == 'b') for (auto& c : cache_checks(kb)) if (c.miss) stale_cache[c.e] = js(c);
  const std::set<std::string> ev_kinds = list(j.at("evidence")), opt_ids = list(j.at("optimization"));
  std::set<const Fact*> replaced;  // aging skips what an update replaced or a "no longer" retracted, as audit does
  for (auto& o : sc.overrides) replaced.insert(o.older);
  for (auto& r : sc.retractions) if (r.older_fact) replaced.insert(r.older_fact);
  const size_t limit = j.at("limit").t == 'd' && j.at("limit").d > 0 ? (size_t)j.at("limit").d : 200;
  auto flag = [&](const char* k) { const J& v = j.at(k); return v.t == 'b' ? (v.d != 0 ? 1 : 0) : -1; };  // -1: not asked
  size_t nf = 0, ne = 0;
  // Statements: one fused kernel per pass. Pass 1 runs every filter on every candidate in parallel (match or not); pass 2
  // writes the JSON of the first `limit` matches in parallel. Both keep the candidates' order.
  auto fact_row = [&](Fact* f, std::string* out) -> int {  // 1 match (JSON into *out when given), 0 no match, -1 bad scope dimension
      std::vector<std::string> why;
      state_why(why, f->commit);
      if (!kinds.empty()) { if (!kinds.count(f->kind)) return 0; why.push_back("kind " + f->kind); }
      if (!ids.empty()) { if (!ids.count(f->id)) return 0; why.push_back("id " + f->id); }
      if (!ent.empty()) { if (!has_ent(*f, ent)) return 0; why.push_back("mentions " + ent); }
      if (j.at("modality").t == 's') { if (f->modality != j.at("modality").s) return 0; why.push_back("modality " + f->modality); }
      if (!pol.empty()) { if ((pol == "negative") != !f->negation.empty()) return 0; why.push_back("polarity " + pol + (f->negation.empty() ? "" : " (" + f->negation + ")")); }
      if (j.at("source").t == 's') { if (f->source != j.at("source").s) return 0; why.push_back("source " + f->source); }
      if (!ctxs.empty()) { if (!ctxs.count(f->ctx)) return 0; why.push_back("context " + f->ctx); }
      if (j.at("text").t == 's') { if (!text_has(*f, j.at("text").s)) return 0; why.push_back(std::string(f->feat ? "words " : "text contains ") + "\"" + j.at("text").s + "\""); }
      if (j.at("min_confidence").t == 'd') { if (f->conf + 1e-9 < j.at("min_confidence").d) return 0; why.push_back("confidence " + num(f->conf) + " >= " + num(j.at("min_confidence").d)); }
      if (j.at("unscoped").t == 'b') { if ((scope_json(f->scope) == "{}") != (j.at("unscoped").d != 0)) return 0; why.push_back(j.at("unscoped").d != 0 ? "no scope" : "scope " + scope_json(f->scope)); }
      const J& sco = j.at("scope");
      if (sco.t == 'o') {
        bool ok = true;
        for (auto& [dim, v] : sco.o) {
          const std::string got = dim == "time_window" ? f->scope->time : dim == "region" ? f->scope->region : dim == "environment" ? f->scope->env :
                                  dim == "client" ? f->scope->client : dim == "population" ? f->scope->pop : dim == "condition" ? f->scope->cond :
                                  dim == "phase" ? f->scope->phase : dim == "regime" ? f->scope->regime : dim == "bottleneck" ? f->scope->bottleneck : std::string("\x01");
          if (got == "\x01") { if (out) *out = dim; return -1; }
          const bool listed = dim == "phase" || dim == "regime" || dim == "bottleneck";  // these hold lists ("prefill, decode")
          ok = ok && !got.empty() && (dim == "time_window" ? same_slice(got, v.s) : listed ? in_list(got, lower(v.s).c_str()) : lower(got) == lower(v.s));
          if (ok) why.push_back(dim + " " + got);
        }
        if (!ok) return 0;
      }
      if (j.at("actor").t == 's' || j.at("actor_role").t == 's') {
        const std::string want = j.at("actor").t == 's' ? lower(lookup(kb, j.at("actor").s)) : "", raw = lower(j.at("actor").s), role = j.at("actor_role").s;
        const ActorRef* hit = nullptr;
        for (auto& a : f->actors)
          if ((role.empty() || a.role == role) && (want.empty() || lower(a.name) == want || lower(a.name) == raw || canon_id(a.name) == canon_id(j.at("actor").s))) { hit = &a; break; }
        if (!hit) return 0;
        why.push_back("actor " + hit->name + " (" + hit->role + ")");
      }
      if (j.at("standard").t == 's') {
        const std::string want = alnum_lower(j.at("standard").s);
        auto it = std::find_if(f->standards.begin(), f->standards.end(), [&](const std::string& s) { return !want.empty() && alnum_lower(s).rfind(want, 0) == 0; });
        if (it == f->standards.end()) return 0;
        why.push_back("invokes " + *it);
      }
      if (int v = flag("grounded"); v >= 0) {
        if (f->ents.empty() == (v == 1)) return 0;
        why.push_back(f->ents.empty() ? "mentions no entity" : "mentions " + std::to_string(f->ents.size()) + " entities");
      }
      if (!reach.empty()) {
        auto it = std::find_if(f->ents.begin(), f->ents.end(), [&](const std::string& e) { return reach.count(e) > 0; });
        if (it == f->ents.end()) return 0;
        why.push_back("about " + *it + ", reachable from " + reach_start);
      }
      // Conflicts of the statement, whatever the filters ask.
      std::vector<std::string> cw;
      const Conf* open_c = nullptr;
      const Conf* typed_c = nullptr;
      const Conf* status_c = nullptr;
      if (auto it = in_conf.find(f); it != in_conf.end())
        for (const Conf* c : it->second) {
          const Fact* o = c->a == f ? c->b : c->a;
          if (!o)  // asserted: the other side is the entity it contradicts, not a statement
            cw.push_back("{\"id\":null,\"source_ref\":" + q(c->edge->source) + ",\"text\":" + q(edge_text(*c->edge)) + ",\"reason\":" + q(c->reason) +
                         ",\"type\":" + q(c->type) + ",\"status\":" + q(conf_status(*c)) + "}");
          else
            cw.push_back("{\"id\":" + q(o->id) + ",\"source_ref\":" + q(o->source) + ",\"text\":" + q(o->text) + ",\"reason\":" + q(c->reason) + ",\"type\":" + q(c->type) +
                         ",\"status\":" + q(conf_status(*c)) + "}");
          if (c->unresolved && !open_c) open_c = c;
          if (ctypes.count(c->type) && !typed_c) typed_c = c;
          if (conf_status(*c) == cstatus && !status_c) status_c = c;
        }
      auto with = [&](const Conf* c) {
        const Fact* o = c->a == f ? c->b : c->a;
        return " conflict (" + c->reason + ", " + c->type + ")" + (o ? " with " + o->id + " [" + o->source + "]" : ": " + edge_text(*c->edge));
      };
      if (int v = flag("has_conflict"); v >= 0) { if ((open_c != nullptr) != (v == 1)) return 0; why.push_back(open_c ? "in open" + with(open_c) : "in no open conflict"); }
      if (!ctypes.empty()) { if (!typed_c) return 0; why.push_back("in a " + typed_c->type + with(typed_c)); }
      if (!cstatus.empty()) { if (!status_c) return 0; why.push_back("in a " + cstatus + with(status_c)); }
      auto ov = over.find(f);
      if (int v = flag("superseded"); v >= 0) { if ((ov != over.end()) != (v == 1)) return 0; why.push_back(ov != over.end() ? ov->second.why : "not superseded"); }
      if (int v = flag("outdated"); v >= 0) {
        std::string why_o = ov != over.end() ? ov->second.why : "";
        if (why_o.empty()) for (auto& e : f->ents) if (stale.count(e)) { why_o = "about " + e + ", which is superseded"; break; }
        if (why_o.empty() == (v == 1)) return 0;
        why.push_back(why_o.empty() ? "not outdated" : why_o);
      }
      if (int v = flag("violates_rule"); v >= 0) {
        auto it = broke.find(f);
        if ((it != broke.end()) != (v == 1)) return 0;
        if (it != broke.end()) {  // every rule it breaks, definite ones first
          for (const char* c : {"definite", "possible"})
            for (auto& x : it->second)
              if (x.certainty == c) why.push_back("breaks \"" + x.rule->text + "\" (" + x.certainty + ": " + x.sq->text + ", allowed " + x.allowed + " " + num(x.rq->base) + " " + x.rq->base_unit + ")");
        } else why.push_back("breaks no rule");
      }
      if (int v = flag("budget_risk"); v >= 0) {
        auto it = at_risk.find(f);
        if ((it != at_risk.end()) != (v == 1)) return 0;
        if (it != at_risk.end()) for (auto& w : it->second) why.push_back(w); else why.push_back("no budget at risk");
      }
      if (!ev_kinds.empty()) {
        if (!f->evidence || !ev_kinds.count(f->evidence->kind)) return 0;
        why.push_back(f->evidence->claim + " claim resting on " + f->evidence->kind + (f->evidence->name.empty() ? "" : " (" + f->evidence->name + ")"));
      }
      if (!opt_ids.empty()) {
        std::string hit;
        if (f->tradeoff) for (auto& o : f->tradeoff->opts) if (opt_ids.count(o)) { hit = o; break; }
        if (hit.empty()) return 0;
        why.push_back("optimization " + hit + " (fidelity " + f->tradeoff->fidelity + ")");
      }
      if (int v = flag("expired"); v >= 0) {
        const long fday = at.day(kb, *f);
        const long end = fday >= 0 && !f->scope->time.empty() ? window_end(f->scope->time) : -1;
        const bool gone = end >= 0 && end <= fday;
        if (gone != (v == 1)) return 0;
        why.push_back(gone ? "window " + f->scope->time + " ended " + civil_from_days(end) : "not expired");
      }
      if (int v = flag("aging"); v >= 0) {
        const long d = fact_day(*f), fday = at.day(kb, *f);
        const bool old = fday >= 0 && f->kind == "claim" && f->modality == "observed" && !replaced.count(f) && d >= 0 && fday - d > stale_after;
        if (old != (v == 1)) return 0;
        why.push_back(old ? "observed " + std::to_string(fday - d) + " days before " + civil_from_days(fday) : "not aging");
      }
      const Qual& qu = qualify(g, *f);
      std::string guard_list;
      for (auto& x : qu.reasons) guard_list += (guard_list.empty() ? "" : ", ") + std::string(x.hops ? "inherited " : "") + x.type;
      const std::string eff = "effective confidence " + num(qu.conf) + " (base " + num(qu.base) + (guard_list.empty() ? "" : "; " + guard_list) + ")";
      if (int v = flag("qualified"); v >= 0) { if (qu.reasons.empty() == (v == 1)) return 0; why.push_back(qu.reasons.empty() ? "no guardrail applies" : eff); }
      if (j.at("min_effective_confidence").t == 'd') { if (qu.conf + 1e-9 < j.at("min_effective_confidence").d) return 0; why.push_back(eff); }
      if (j.at("effective_confidence_below").t == 'd') {
        const double t = j.at("effective_confidence_below").d;
        const int m = qr::masks ? qr::masks->below(kb, *f, t) : -1;  // the device's flag, else the host's comparison
        if (m >= 0 ? !m : !(qu.conf < t)) return 0;
        why.push_back(eff);
      }
      if (!out) return 1;
      std::string x = js(*f);
      std::vector<std::string> wj;
      for (auto& w : why) wj.push_back(q(w));
      x.insert(x.size() - 1, ",\"effective_confidence\":" + num(qu.conf) + ",\"superseded_by\":" + (ov == over.end() ? std::string("null") : ov->second.json) +
                                 ",\"conflicts_with\":" + arr(cw) + ",\"why\":" + arr(wj));
      *out = std::move(x);
      return 1;
      };
  // The rows are written a block at a time (each block's in parallel), once nothing can fail: no answer is held whole.
  auto rows = [&](const std::vector<size_t>& shown, const std::function<void(size_t, std::string&)>& row, const JOut& each) {
    const size_t kBlock = 1024;
    for (size_t b = 0; b < shown.size(); b += kBlock) {
      const size_t e = std::min(shown.size(), b + kBlock);
      const auto xs = actor::parallel_map<std::string>(e - b, 16, [&](size_t k) { std::string x; row(shown[b + k], x); return x; });
      std::string o;
      for (size_t k = 0; k < xs.size(); k++) o += (b + k ? "," : "") + xs[k];
      sink(o);
      if (each) for (auto& x : xs) each(x);
    }
  };
  std::vector<size_t> shown_facts;
  if (want_facts) {
    const auto hit = actor::parallel_map<signed char>(st.facts.size(), 128, [&](size_t i) { return (signed char)fact_row(st.facts[i], nullptr); });
    for (size_t i = 0; i < hit.size(); i++) {
      if (hit[i] < 0) { std::string dim; fact_row(st.facts[i], &dim); return sink("{\"error\":\"unknown scope dimension\",\"dimension\":" + q(dim) + "}"); }
      if (hit[i] > 0 && nf++ < limit) shown_facts.push_back(i);
    }
  }
  sink("{\"facts\":[");
  rows(shown_facts, [&](size_t i, std::string& x) { fact_row(st.facts[i], &x); }, fact_rows);
  sink("],\"edges\":[");
  if (want_edges) {
    std::unordered_map<const Edge*, const Edge*> retracted_by;
    for (auto& r : jd.retractions) retracted_by.emplace(r.older, r.newer);
    // An actor filter also matches "X owns Y": X is Y's owner, unless the relation is denied, retracted or a later owner replaced X.
    const bool by_actor = j.at("actor").t == 's' || j.at("actor_role").t == 's';
    std::unordered_set<const Edge*> prev_owner;
    const std::string actor_want = j.at("actor").t == 's' ? lower(lookup(kb, j.at("actor").s)) : "";
    if (by_actor) for (auto& o : owner_changes(live)) prev_owner.insert(o.older);
    auto edge_row = [&](const Edge* e, std::string* out) -> int {
      std::vector<std::string> why;
      state_why(why, e->commit);
      if (!kinds.empty()) { if (!kinds.count("relationship")) return 0; why.push_back("kind relationship"); }
      if (!ids.empty()) { if (!ids.count(e->id)) return 0; why.push_back("id " + e->id); }
      if (pred.t == 's') { if (e->pred != predicate_of(pred.s)) return 0; why.push_back("predicate " + e->pred); }
      if (!ent.empty()) { if (e->subj != ent && e->obj != ent) return 0; why.push_back(e->subj == ent ? "subject " + ent : "object " + ent); }
      if (j.at("modality").t == 's') { if (e->modality != j.at("modality").s) return 0; why.push_back("modality " + e->modality); }
      if (!pol.empty()) { if ((pol == "negative") != e->neg()) return 0; why.push_back("polarity " + pol + (e->neg() ? " (" + e->negation + ")" : "")); }
      if (j.at("source").t == 's') { if (e->source != j.at("source").s) return 0; why.push_back("source " + e->source); }
      if (!ctxs.empty()) { if (!ctxs.count(e->ctx)) return 0; why.push_back("context " + e->ctx); }
      if (j.at("text").t == 's') { if (!fold_has(edge_text(*e), j.at("text").s)) return 0; why.push_back("text contains \"" + j.at("text").s + "\""); }
      if (j.at("min_confidence").t == 'd') { if (e->weight + 1e-9 < j.at("min_confidence").d) return 0; why.push_back("strength " + num(e->weight) + " >= " + num(j.at("min_confidence").d)); }
      if (!reach.empty()) { if (!reach.count(e->subj) && !reach.count(e->obj)) return 0; why.push_back("touches " + (reach.count(e->subj) ? e->subj : e->obj) + ", reachable from " + reach_start); }
      auto rb = retracted_by.find(e);
      if (by_actor) {
        const std::string& role = j.at("actor_role").s;
        if (e->pred != "owns" || e->neg() || rb != retracted_by.end() || prev_owner.count(e) || (!role.empty() && role != "owner")) return 0;
        if (!actor_want.empty() && lower(e->subj) != actor_want && canon_id(e->subj) != canon_id(j.at("actor").s)) return 0;
        why.push_back("actor " + e->subj + " (owner)");
      }
      if (int v = flag("stale_dependency"); v >= 0) {
        const bool dep = e->pred == "depends_on" && !e->neg() && rb == retracted_by.end() && stale.count(e->obj);
        if (dep != (v == 1)) return 0;
        why.push_back(dep ? "depends on " + e->obj + ", which is superseded" : "no stale dependency");
      }
      if (int v = flag("stale_cache"); v >= 0) {
        const bool miss = stale_cache.count(e) > 0;
        if (miss != (v == 1)) return 0;
        why.push_back(miss ? "reuses state from " + e->obj + ", which changed on a condition the reuse holds under" : "cached state still valid");
      }
      if (!out) return 1;
      std::string x = js(*e);
      std::vector<std::string> wj;
      for (auto& w : why) wj.push_back(q(w));
      x.insert(x.size() - 1, ",\"retracted_by\":" + (rb == retracted_by.end() ? std::string("null") : "{\"relation\":" + q(edge_text(*rb->second)) + ",\"by\":" + ev(*rb->second) + "}") +
                                 ",\"why\":" + arr(wj));
      *out = std::move(x);
      return 1;
    
    };
    const auto hit = actor::parallel_map<signed char>(st.edges.size(), 256, [&](size_t i) { return (signed char)edge_row(st.edges[i], nullptr); });
    std::vector<size_t> shown;
    for (size_t i = 0; i < hit.size(); i++) if (hit[i] > 0 && ne++ < limit) shown.push_back(i);
    rows(shown, [&](size_t i, std::string& x) { edge_row(st.edges[i], &x); }, JOut());
  }
  sink("],\"count\":{\"facts\":" + std::to_string(nf) + ",\"edges\":" + std::to_string(ne) + "},\"truncated\":" + (nf > limit || ne > limit ? "true" : "false") + "}");
}
std::string select(KB& kb, const std::string& spec_arg) {
  std::string s;
  select_out(kb, spec_arg, [&](const std::string& x) { s += x; });
  return s;
}

// ---- audit: one deterministic health pass over the store ----
// Each category comes with the select filter that lists its records (`queries`), so the page can open any of them in Query:
// conflicts list pairs, their query the statements in them; orphaned entities are names, with no query.
// The audit, written to `out` a piece at a time: the per-statement lists (low confidence, ungrounded, superseded decisions,
// expired windows) are counted first and then written a block of statements at a time, so however large the knowledge, the
// audit never holds its own text (audit() gathers the pieces into one string; a program's answer only hashes them).
void audit_out(KB& kb, const std::string& as_of_arg, const std::string& low_arg, const std::string& stale_arg, const JOut& out) {
  Timer timer("audit");
  const long as_of = as_of_arg.empty() ? newest_day(kb) : day_of(as_of_arg);
  const double low = low_arg.empty() ? 0.5 : atof(low_arg.c_str());
  const long stale_after = stale_arg.empty() ? 365 : atol(stale_arg.c_str());
  const AsOf at(kb, as_of, !as_of_arg.empty());
  const Scan& sc = scan(kb);
  auto sup = supersessions(kb);
  const std::set<std::string> stale(sup.stale.begin(), sup.stale.end());
  const Guards& g = [&]() -> const Guards& { Timer t("audit.qualify"); return qualified(kb); }();
  Timer rows_timer("audit.kernels");
  std::vector<std::string> deps, broken;
  // One fused kernel per list: every conflict and every current statement is judged in parallel (each task fills its own
  // slot), then the lists are gathered in order.
  // Only the active workspace's (see KB::active_ws): another corpus's conflicts, rules and ages are its own business.
  auto conf_ctx = [](const Conf& c) -> const std::string& { return c.a ? c.a->ctx.str() : c.edge->ctx; };
  std::vector<const Conf*> open, resolved, context;
  for (auto& c : sc.conflicts) if (in_ws(kb, conf_ctx(c))) (c.unresolved ? open : c.resolved_by ? resolved : context).push_back(&c);
  std::vector<Fact*> cur_facts;
  std::vector<const Edge*> live;
  for (auto& f : kb.facts) if (f.current && in_ws(kb, f.ctx)) cur_facts.push_back(&f);
  for (auto& e : kb.edges) if (walkable(kb, e) && in_ws(kb, e.ctx)) live.push_back(&e);
  const auto over = superseded_in(sc, cur_facts, live);
  // Which lists each current statement is on (low, ungrounded, superseded, expired), and the row it is on each.
  enum : char { L_LOW = 1, L_UNGROUNDED = 2, L_SUPERSEDED = 4, L_EXPIRED = 8 };
  auto superseded_why = [&](size_t i) {
    const Fact& f = *cur_facts[i];
    if (f.kind != "decision") return std::string();
    auto ov = over.find(cur_facts[i]);
    std::string why = ov != over.end() ? ov->second.why : "";
    if (why.empty()) for (auto& e : f.ents) if (stale.count(e)) { why = e + " is superseded"; break; }
    return why;
  };
  auto expired_end = [&](size_t i) -> long {
    const Fact& f = *cur_facts[i];
    const long day = at.day(kb, f);
    if (day < 0 || f.scope->time.empty()) return -1;
    const long end = window_end(f.scope->time);
    return end >= 0 && end <= day ? end : -1;
  };
  const auto lists = actor::parallel_map<char>(cur_facts.size(), 64, [&](size_t i) {
    const Fact& f = *cur_facts[i];
    char l = 0;
    if (qualify(g, f).conf < low) l |= L_LOW;
    if (f.ents.empty() && f.kind != "caveat") l |= L_UNGROUNDED;
    if (!superseded_why(i).empty()) l |= L_SUPERSEDED;
    if (expired_end(i) >= 0) l |= L_EXPIRED;
    return l;
  });
  size_t nlow = 0, nungrounded = 0, nsuperseded = 0, nexpired = 0;
  std::unordered_set<std::string_view> mentioned;  // views of the names the knowledge holds (no copies)
  for (size_t i = 0; i < lists.size(); i++) {
    for (auto& e : cur_facts[i]->ents) mentioned.insert(e);
    nlow += (lists[i] & L_LOW) != 0; nungrounded += (lists[i] & L_UNGROUNDED) != 0;
    nsuperseded += (lists[i] & L_SUPERSEDED) != 0; nexpired += (lists[i] & L_EXPIRED) != 0;
  }
  // A list of n rows, written a block at a time (each block's rows made in parallel).
  auto list = [&](size_t n, const std::function<std::string(size_t)>& row_of) {
    out("[");
    const size_t block = 1024;
    for (size_t a = 0; a < n; a += block) {
      const size_t z = std::min(n, a + block);
      const auto part = actor::parallel_map<std::string>(z - a, 64, [&](size_t k) { return row_of(a + k); });
      std::string o;
      for (size_t k = 0; k < part.size(); k++) o += (a + k ? "," : "") + part[k];
      out(o);
    }
    out("]");
  };
  auto row = [&](size_t i, char l) {
    const Fact& f = *cur_facts[i];
    if (l == L_LOW) { const Qual& r = qualify(g, f); return "{\"fact\":" + js(f) + ",\"effective_confidence\":" + num(r.conf) + ",\"reasons\":" + std::to_string(r.reasons.size()) + "}"; }
    if (l == L_UNGROUNDED) return js(f);
    if (l == L_SUPERSEDED) return "{\"fact\":" + js(f) + ",\"why\":" + q(superseded_why(i)) + "}";
    return "{\"fact\":" + js(f) + ",\"window\":" + q(f.scope->time) + ",\"ended\":" + q(civil_from_days(expired_end(i))) + "}";
  };
  // A list of the statements on list l, its rows made a block at a time.
  auto rows = [&](char l) {
    out("[");
    bool first = true;
    const size_t block = 1024;
    for (size_t a = 0; a < cur_facts.size(); a += block) {
      const size_t z = std::min(cur_facts.size(), a + block);
      const auto part = actor::parallel_map<std::string>(z - a, 64, [&](size_t k) { return lists[a + k] & l ? row(a + k, l) : std::string(); });
      for (size_t k = 0; k < part.size(); k++) if (lists[a + k] & l) { if (!first) out(","); out(part[k]); first = false; }
    }
    out("]");
  };
  int definite = 0;
  auto vs = rule_violations(kb);
  vs.erase(std::remove_if(vs.begin(), vs.end(), [&](const Violation& v) { return !in_ws(kb, v.stmt->ctx); }), vs.end());
  broken = actor::parallel_map<std::string>(vs.size(), 64, [&](size_t i) { return js(vs[i]); });
  for (auto& v : vs) definite += v.certainty == "definite";
  for (auto& e : kb.edges) if (e.current) { mentioned.insert(e.subj); mentioned.insert(e.obj); }
  auto by_text = [](const std::string* a, const std::string* b) { return *a < *b; };
  std::set<const std::string*, decltype(by_text)> names(by_text);  // the canonical names, each once (as the knowledge holds them)
  for (auto& kv : kb.canon) if (in_ws(kb, ctx_of(kb, kv.second))) names.insert(&kv.second);
  std::vector<const std::string*> orphans;
  for (auto* n : names) if (!mentioned.count(*n)) orphans.push_back(n);
  for (auto& d : stale_deps(kb, true)) deps.push_back(d.second);
  std::vector<Soft> aged;
  if (as_of >= 0) {
    aged = aging(kb, sc, at, stale_after);
    aged.erase(std::remove_if(aged.begin(), aged.end(), [&](const Soft& x) { return !in_ws(kb, x.f->ctx); }), aged.end());
  }
  // Inference engineering: budgets at risk, cached state that misses, competing optimizations or ones that may cost quality
  // against a quality bar, and feedback loops that are not healthy. Findings to look at; they do not make the store not ok.
  std::vector<std::string> brisks, caches, trisks, loops;
  for (auto& x : budget_risks(kb)) if (in_ws(kb, x.stmt->ctx)) brisks.push_back(js(x));
  for (auto& c : cache_checks(kb)) if (c.miss) caches.push_back(js(c));
  {
    const TradeReport tr = trade_report(kb, "");
    for (auto& x : tr.t.inter) if (x.mode == "competes_with") trisks.push_back("{\"type\":\"competing_optimizations\"," + interaction_json(x).substr(1));
    for (auto& r : tr.risks) if (r.verdict == "at_risk" || r.verdict == "unverified") trisks.push_back("{\"type\":\"fidelity\"," + r.json.substr(1));
  }
  for (auto& l : feedback_loops(kb))
    if (l.status != "healthy" && std::any_of(l.ents.begin(), l.ents.end(), [&](const std::string& e) { return in_ws(kb, ctx_of(kb, e)); })) loops.push_back(js(l));
  int cur = 0, cedges = 0, nsrc = 0;
  for (auto& f : kb.facts) cur += f.current && in_ws(kb, f.ctx);
  for (auto& e : kb.edges) cedges += e.current && in_ws(kb, e.ctx);
  for (auto& kv : kb.vers) { auto c = kb.src_ctx.find(kv.first); nsrc += in_ws(kb, c == kb.src_ctx.end() ? "default" : c->second); }
  const bool ok = open.empty() && deps.empty() && nsuperseded == 0 && nexpired == 0 && definite == 0;
  auto n = [](const auto& v) { return std::to_string(v.size()); };
  const std::string date = as_of >= 0 ? ",\"date\":" + q(civil_from_days(as_of)) : "";
  const std::string queries = "{\"open_conflicts\":{\"conflict_status\":\"open\"},\"resolved_conflicts\":{\"conflict_status\":\"resolved\"},"
                              "\"context_differences\":{\"conflict_status\":\"context_difference\"},\"low_confidence\":{\"effective_confidence_below\":" + num(low) + "},"
                              "\"ungrounded\":{\"grounded\":false,\"kind\":[\"claim\",\"decision\"]},\"superseded_decisions\":{\"kind\":\"decision\",\"outdated\":true},"
                              "\"expired\":{\"expired\":true" + date + "},\"stale_dependencies\":{\"stale_dependency\":true},\"rule_violations\":{\"violates_rule\":true},"
                              "\"aging\":{\"aging\":true" + date + ",\"stale_after_days\":" + std::to_string(stale_after) + "},\"orphaned_entities\":null," +
                              "\"budget_risks\":{\"budget_risk\":true},\"stale_caches\":{\"stale_cache\":true},\"tradeoff_risks\":null,\"feedback_loops\":null}";
  out("{\"workspace\":" + q(kb.active_ws) + ",\"as_of\":" + (as_of >= 0 ? q(civil_from_days(as_of)) : "null") + ",\"low_confidence_below\":" + num(low) + ",\"stale_after_days\":" + std::to_string(stale_after) +
      ",\"ok\":" + (ok ? "true" : "false") + ",\"summary\":{\"statements\":" + std::to_string(cur) + ",\"relations\":" + std::to_string(cedges) +
      ",\"sources\":" + std::to_string(nsrc) + ",\"entities\":" + std::to_string(names.size()) + ",\"open_conflicts\":" + n(open) +
      ",\"resolved_conflicts\":" + n(resolved) + ",\"context_differences\":" + n(context) + ",\"low_confidence\":" + std::to_string(nlow) + ",\"ungrounded\":" + std::to_string(nungrounded) +
      ",\"superseded_decisions\":" + std::to_string(nsuperseded) + ",\"expired\":" + std::to_string(nexpired) + ",\"stale_dependencies\":" + n(deps) + ",\"rule_violations\":" + n(broken) +
      ",\"orphaned_entities\":" + n(orphans) + ",\"aging\":" + n(aged) + ",\"budget_risks\":" + n(brisks) + ",\"stale_caches\":" + n(caches) +
      ",\"tradeoff_risks\":" + n(trisks) + ",\"feedback_loops\":" + n(loops) + "}" +
      ",\"open_conflicts\":");
  for (auto* l : {&open, &resolved, &context}) {
    if (l != &open) out(l == &resolved ? ",\"resolved_conflicts\":" : ",\"context_differences\":");
    list(l->size(), [&](size_t i) { return js(*(*l)[i]); });
  }
  out(",\"low_confidence\":");
  rows(L_LOW);
  out(",\"ungrounded\":");
  rows(L_UNGROUNDED);
  out(",\"superseded_decisions\":");
  rows(L_SUPERSEDED);
  out(",\"expired\":");
  rows(L_EXPIRED);
  out(",\"stale_dependencies\":" + arr(deps) + ",\"rule_violations\":" + arr(broken) + ",\"orphaned_entities\":");
  list(orphans.size(), [&](size_t i) { return q(*orphans[i]); });
  out(",\"aging\":");
  list(aged.size(), [&](size_t i) { return "{\"fact\":" + side(aged[i].f) + ",\"age_days\":" + std::to_string(aged[i].age) + "}"; });
  out(",\"budget_risks\":" + arr(brisks) +
      ",\"stale_caches\":" + arr(caches) + ",\"tradeoff_risks\":" + arr(trisks) + ",\"feedback_loops\":" + arr(loops) + ",\"queries\":" + queries + "}");
}
std::string audit(KB& kb, const std::string& as_of_arg, const std::string& low_arg, const std::string& stale_arg) {
  std::string o;
  audit_out(kb, as_of_arg, low_arg, stale_arg, [&](const std::string& x) { o += x; });
  return o;
}

// ---- proofs: why an answer holds ----
// A proof is a tree. Each step states something, names the rule that derives it (or "stated" for a record as written, "edge"
// for a recorded relation), its confidence when it has one, the records that support it (source, commit, provenance span)
// and the steps it rests on. The proof's confidence is its weakest scored top-level step (a conclusion is as strong as the
// weakest thing it asserts); listings (history, profiles) have none. Penalties are what lowered a confidence (guardrails,
// hedged edges) and what to keep in mind (constraints on a path); conflicts are the unresolved ones about the subject.
struct Step { std::string claim, rule; double conf = -1; std::vector<std::string> support; std::vector<Step> steps; };
struct Proof { std::vector<Step> steps; std::vector<std::string> penalties, conflicts; bool scored = true; };
std::string step_json(const Step& s) {
  std::vector<std::string> kids;
  for (auto& k : s.steps) kids.push_back(step_json(k));
  return "{\"claim\":" + q(s.claim) + ",\"rule\":" + q(s.rule) + ",\"confidence\":" + (s.conf < 0 ? "null" : num(std::round(s.conf * 10000) / 10000)) +
         ",\"support\":" + arr(s.support) + ",\"steps\":" + arr(kids) + "}";
}
void rules_of(const Step& s, std::vector<std::string>& out) {
  if (std::find(out.begin(), out.end(), s.rule) == out.end()) out.push_back(s.rule);
  for (auto& k : s.steps) rules_of(k, out);
}
std::string proof_json(const Proof& p, const std::string& conclusion) {
  double c = 2;
  for (auto& s : p.steps) if (s.conf >= 0) c = std::min(c, s.conf);
  std::vector<std::string> rules, steps, support;
  std::set<std::string> seen;
  std::function<void(const Step&)> walk = [&](const Step& s) { for (auto& e : s.support) if (seen.insert(e).second) support.push_back(e); for (auto& k : s.steps) walk(k); };
  for (auto& s : p.steps) { rules_of(s, rules); steps.push_back(step_json(s)); walk(s); }
  return "{\"conclusion\":" + q(conclusion) + ",\"confidence\":" + (p.scored && c <= 1 ? num(std::round(c * 10000) / 10000) : "null") + ",\"rules\":" + strs(rules) +
         ",\"steps\":" + arr(steps) + ",\"support\":" + arr(support) + ",\"penalties\":" + arr(p.penalties) + ",\"conflicts\":" + arr(p.conflicts) + "}";
}
Step stated(const Fact& f) { return {f.text, "stated", f.conf, {ev(f)}, {}}; }
Step edge_step(const Edge& e) { return {edge_text(e), "edge", e.weight, {ev(e)}, {}}; }
// A guardrail reason as a step: the caveat, rule, constraint or staleness, and the edges it was inherited along.
Step reason_step(const Reason& x) {
  Step s{x.type == "stale" ? x.entity + " is stale" : x.text.str(), "guardrail." + x.type + (x.hops ? ".inherited" : ""), x.factor, {}, {}};
  if (!x.evidence.empty()) s.support.push_back(x.evidence);
  for (const Edge* e : x.via) s.steps.push_back(edge_step(*e));
  return s;
}
// Proof that a statement's effective confidence is what qualify says: the statement as stated, each guardrail, and whatever
// overrides it or conflicts with it.
Step qualified_step(const Qual& r) {
  Step s{r.f->text, r.reasons.empty() ? "stated" : "guardrail.discount", r.conf, {ev(*r.f)}, {}};
  if (!r.reasons.empty()) { s.steps.push_back(stated(*r.f)); for (auto& x : r.reasons) s.steps.push_back(reason_step(x)); }
  return s;
}
std::vector<std::string> open_conflicts(KB& kb, const std::string& ent) {
  std::vector<std::string> out;
  for (auto& c : conflicts(kb)) if (c.unresolved && (ent.empty() || std::find(c.ents.begin(), c.ents.end(), ent) != c.ents.end())) out.push_back(js(c));
  return out;
}
std::string explain(KB& kb, const std::string& id) {
  const Fact* f = current_fact(kb, id);
  if (!f) return "null";
  const Guards& g = guards(kb);
  const Qual& r = qualify(g, *f);
  Proof p;
  p.steps.push_back(qualified_step(r));
  for (auto& x : r.reasons) p.penalties.push_back(reason_json(x));
  const Scan& sc = scan(kb);
  for (auto& c : sc.conflicts) if (c.a == f || c.b == f) {
    const Fact* other = c.a == f ? c.b : c.a;
    Step s{c.unresolved ? "Unresolved conflict (" + c.reason + ") with \"" + other->text + "\"" : "Differs by " + c.type + " from \"" + other->text + "\", not a contradiction",
           c.unresolved ? "conflict." + c.reason + "_mismatch" : "context_difference." + std::string(c.type == "modality" ? "modality" : "scope"), -1, {}, {stated(*other)}};
    p.steps[0].steps.push_back(s);
    if (c.unresolved) p.conflicts.push_back(js(c));
  }
  for (auto& o : sc.overrides) if (o.older == f)
    p.steps[0].steps.push_back({"Overridden by \"" + o.newer->text + "\" @" + o.newer->commit.substr(0, 8), "supersession.update", -1, {}, {stated(*o.newer)}});
  for (auto& r : sc.retractions) if (r.older_fact == f && r.newer_fact)
    p.steps[0].steps.push_back({"Retracted by \"" + r.newer_fact->text + "\" @" + r.newer->commit.substr(0, 8), "supersession.retraction", -1, {}, {stated(*r.newer_fact)}});
  return "{\"fact\":" + js(*f) + ",\"base_confidence\":" + num(r.base) + ",\"effective_confidence\":" + num(r.conf) + ",\"inherited_omitted\":" + std::to_string(r.omitted) +
         (r.direct_omitted ? ",\"direct_omitted\":" + std::to_string(r.direct_omitted) : "") + ",\"proof\":" + proof_json(p, f->text) + "}";
}

// ---- contexts: the bodies of knowledge the store holds side by side ----
// Per context: its kind, sources, current statements, relations and entities, and the day it reaches (operational contexts;
// reference ones have no "now"). homonyms: names that several contexts use, each context's entity kept apart.
std::string contexts_json(KB& kb) {
  struct C { std::set<std::string> sources, ents; int facts = 0, edges = 0; };
  std::map<std::string, C> cs;
  for (auto& kv : kb.src_ctx) cs[kv.second].sources.insert(kv.first);
  for (auto& f : kb.facts) if (f.current) cs[f.ctx].facts++;
  for (auto& e : kb.edges) if (e.current) cs[e.ctx].edges++;
  for (auto& kv : kb.ent_ctx) cs[kv.second].ents.insert(kv.first);
  const auto days = newest_days(kb);
  std::vector<std::string> o;
  for (auto& [name, c] : cs) {
    auto d = days.find(name);
    o.push_back("{\"name\":" + q(name) + ",\"workspace\":" + q(ws_of(kb, name)) + ",\"kind\":" + q(is_reference(kb, name) ? "reference" : "operational") +
                ",\"sources\":" + strs(std::vector<std::string>(c.sources.begin(), c.sources.end())) + ",\"facts\":" + std::to_string(c.facts) +
                ",\"relationships\":" + std::to_string(c.edges) + ",\"entities\":" + std::to_string(c.ents.size()) +
                ",\"as_of\":" + (d != days.end() && d->second >= 0 ? q(civil_from_days(d->second)) : "null") + "}");
  }
  std::map<std::string, std::map<std::string, std::string>> by;  // normalized name -> context -> entity
  for (auto& kv : kb.canon) {
    const size_t cut = kv.first.find('\x1f');
    const std::string ctx = kv.first.substr(0, cut), k = kv.first.substr(cut + 1);
    if (norm(kv.second) == k || norm(kv.second) == k + " " + norm(ctx) || norm(kv.second) == k + " " + norm(ctx_label(kb, ctx))) by[k].emplace(ctx, kv.second);  // display names, not every alias
  }
  std::vector<std::string> h;
  for (auto& [k, m] : by) {
    if (m.size() < 2) continue;
    std::vector<std::string> es;
    for (auto& [ctx, ent] : m) es.push_back("{\"context\":" + q(ctx) + ",\"entity\":" + q(ent) + "}");
    h.push_back("{\"name\":" + q(k) + ",\"entities\":" + arr(es) + "}");
  }
  return "{\"contexts\":" + arr(o) + ",\"homonyms\":" + arr(h) + "}";
}

// ---- hypotheses checked against the rules ----
// A statement nobody made yet ("We set the cache TTL to 30 minutes"), analyzed and added to a copy of the store (in the active
// workspace, dated at the store's newest day), so the store is not touched. Every rule that bounds one of its figures (same
// base unit, the same attribute, a shared entity when the rule names one, scopes that meet) says whether it holds.
std::string rule_check(KB& kb, const std::string& statement) {
  KB k = kb;
  const std::string ref = "\x1fhypothesis";
  const std::string text = (kb.active_ws != "main" && kb.active_ws != "*" ? "Workspace: " + kb.active_ws + "\n" : "") + statement;
  const std::string raw = analyzed_for(kb, text, ref);
  Parser p(raw);
  J rec = p.all();
  if (rec.t != 'o' || !p.ok) return "{\"error\":\"bad record\"}";
  const long day = newest_day(kb);
  add_record(k, rec, "hypothesis", day >= 0 ? day * 86400 : 0);
  std::vector<const Fact*> cur, mine;
  for (auto& f : k.facts) if (f.current) { cur.push_back(&f); if (f.source == ref) mine.push_back(&f); }
  std::vector<std::string> figures, broken, held;
  for (const Fact* f : mine) for (auto& x : f->qty) figures.push_back(qty_json(x));
  // Every rule over a figure of the hypothesis: those it breaks come from the violation kernel; the rest of the rules that
  // bound the same thing hold.
  int definite = 0;
  std::set<const Fact*> breaks;
  for (auto& v : rule_violations(cur, scan(k))) {
    if (v.stmt->source != ref || !in_ws(k, v.rule->ctx)) continue;
    breaks.insert(v.rule);
    definite += v.certainty == "definite";
    broken.push_back(js(v));
  }
  for (const Fact* r : cur) {
    if (r->modality != "rule" || r->source == ref || breaks.count(r) || !in_ws(k, r->ctx)) continue;
    bool bounds = false;
    for (auto& rq : r->qty) for (const Fact* f : mine) for (auto& sq : f->qty) {
      if (rq.base_unit != sq.base_unit || rq.delta || sq.delta) continue;
      const bool named = !rq.about.empty() && !sq.about.empty();
      if (named && rq.about != sq.about) continue;
      bool shared = false;
      for (auto& e : r->ents) shared = shared || has_ent(*f, e);
      if ((!r->ents.empty() || !named) && !shared) continue;
      bounds = true;
    }
    if (bounds) held.push_back(side(r));
  }
  const std::string verdict = definite ? "breaks" : !broken.empty() ? "may_break" : !held.empty() ? "holds" : "unbounded";
  return "{\"statement\":" + q(statement) + ",\"verdict\":" + q(verdict) + ",\"figures\":" + arr(figures) + ",\"breaks\":" + arr(broken) +
         ",\"holds\":" + arr(held) + "}";
}
// "Can we cache guest risk scores for 30m?" -> "We cache guest risk scores for 30m."; "Does a 30-minute cache TTL violate any
// rule?" -> "A 30-minute cache TTL.": the question's own statement, without the asking.
std::string hypothesis_of(const std::string& question) {
  std::string t = trim(question);
  while (!t.empty() && (t.back() == '?' || t.back() == '.' || t.back() == ' ')) t.pop_back();
  std::string lo = lower(t);
  for (const char* tail : {" violate", " break", " breach", " exceed", " comply", " stay within", " fall within", " go against", " be allowed", " be ok", " be okay"}) {
    const size_t at = lo.find(tail);
    if (at != std::string::npos && at > 0) { t = t.substr(0, at); lo = lo.substr(0, at); break; }
  }
  static const std::pair<const char*, const char*> heads[] = {
    {"can we ", "We "}, {"could we ", "We "}, {"may we ", "We "}, {"should we ", "We "}, {"is it ok to ", "We "}, {"is it okay to ", "We "},
    {"are we allowed to ", "We "}, {"would ", ""}, {"will ", ""}, {"does ", ""}, {"do ", ""}, {"is ", ""}};
  for (auto& [h, w] : heads)
    if (lo.rfind(h, 0) == 0) { t = std::string(w) + t.substr(strlen(h)); break; }
  if (!t.empty() && islower((unsigned char)t[0])) t[0] = (char)toupper((unsigned char)t[0]);
  return t + ".";
}

// ---- question answering: deterministic intent routing over the primitives above ----
std::string ask(KB& kb, const std::string& question) {
  const std::string lq = lower(question), nq = " " + norm(question) + " ";
  std::string ent, mention;
  size_t best = 0;
  for (auto& kv : kb.any)
    if (kv.first.size() > best && nq.find(" " + kv.first + " ") != std::string::npos) { ent = kv.second; mention = kv.first; best = kv.first.size(); }
  if (!ent.empty()) ent = lookup(kb, ent);  // the active workspace's entity of that name
  std::vector<std::string> evs;
  std::set<std::string> evseen;
  auto cite = [&](const std::string&, const std::string& e) { if (evseen.insert(e).second) evs.push_back(e); };
  std::vector<std::string> hits;  // the routing words the question matched, in the order they decided (the plan shows them)
  auto any = [&](std::initializer_list<const char*> ks) { for (auto k : ks) if (has(lq, k)) { hits.push_back(k); return true; } return false; };
  std::string intent, answer;
  std::vector<std::string> ops;  // the compiled ops the answer ran, beyond its reproducing query
  Proof P;
  // The structured answer: the query that reproduces it ({op, args}: select filters, a traverse, an impact report) and one
  // object per thing the answer lists.
  std::string query = "null";
  std::vector<std::string> items;
  auto with_ent = [&](const std::string& args) { return ent.empty() ? "{" + args + "}" : "{\"entity\":" + q(ent) + (args.empty() ? "" : "," + args) + "}"; };
  auto select_query = [&](const std::string& args) { query = "{\"op\":\"select\",\"args\":" + with_ent(args) + "}"; };

  const bool hypothesis = !quantities_of(question).empty() &&
      any({"can we", "could we", "may we", "should we", "is it ok", "is it okay", "allowed", "permitted", "violate", "breach", "exceed", "comply", "break any", "within", "against"});
  const bool relies = !hypothesis && !ent.empty() &&
      any({"rely on", "relies on", "relying on", "rest on", "rests on", "based on", "built on", "depend on a", "depends on a", "depend on any", "depends on any",
           "depend on something", "depends on something", "depend on anything", "depends on anything"});
  // Conditions a compound question asks about what its entity relies on.
  const bool c_conf = relies && any({"conflict", "contradict", "disagree"}), c_cav = relies && any({"caveat", "skew", "unreliable", "baseline", "estimat", "assum"}),
             c_viol = relies && any({"violat", "breach", "broken rule", "breaks a rule"}), c_stale = relies && any({"stale", "supersed", "deprecat", "outdated", "obsolete"});
  if (hypothesis) {
    intent = "rule_check";
    P.scored = false;
    const std::string st = hypothesis_of(question);
    query = "{\"op\":\"rule_check\",\"args\":{\"statement\":" + q(st) + "}}";
    const std::string rc = rule_check(kb, st);
    Parser rp(rc);
    J r = rp.all();
    const std::string verdict = r.at("verdict").s;
    for (auto& v : r.at("breaks").a) {
      items.push_back("{\"verdict\":\"breaks\",\"certainty\":" + q(v.at("certainty").s) + ",\"rule\":{\"id\":" + q(v.at("rule").at("id").s) + ",\"source_ref\":" +
                      q(v.at("rule").at("source_ref").s) + ",\"text\":" + q(v.at("rule").at("text").s) + "},\"quantity\":" + q(v.at("quantity").at("text").s) +
                      ",\"allowed\":" + q(v.at("allowed").at("comparator").s + " " + num(v.at("allowed").at("base_value").d) + " " + v.at("allowed").at("base_unit").s) + "}");
      answer += (answer.empty() ? "" : " ") + std::string(v.at("certainty").s == "definite" ? "Breaks" : "May break") + " \"" + v.at("rule").at("text").s + "\" [" +
                v.at("rule").at("source_ref").s + "]: " + v.at("explanation").s + ".";
      P.steps.push_back({"\"" + st + "\" " + (v.at("certainty").s == "definite" ? "breaks" : "may break") + " \"" + v.at("rule").at("text").s + "\"", "rule_check." + v.at("certainty").s, -1, {},
                         {{v.at("rule").at("text").s, "stated", -1, {"{\"id\":" + q(v.at("rule").at("id").s) + ",\"source_ref\":" + q(v.at("rule").at("source_ref").s) + ",\"commit\":" +
                           q(v.at("rule").at("commit").s) + ",\"provenance\":" + prov_json(v.at("rule").at("provenance"), v.at("rule").at("source_ref").s) + "}"}, {}}}});
    }
    for (auto& h : r.at("holds").a) {
      items.push_back("{\"verdict\":\"holds\",\"rule\":{\"id\":" + q(h.at("id").s) + ",\"source_ref\":" + q(h.at("source_ref").s) + ",\"text\":" + q(h.at("text").s) + "}}");
      answer += (answer.empty() ? "" : " ") + std::string("Within \"") + h.at("text").s + "\" [" + h.at("source_ref").s + "].";
    }
    for (auto& v : r.at("breaks").a) cite(v.at("rule").at("id").s + v.at("rule").at("source_ref").s, "{\"id\":" + q(v.at("rule").at("id").s) + ",\"source_ref\":" + q(v.at("rule").at("source_ref").s) +
                                          ",\"commit\":" + q(v.at("rule").at("commit").s) + ",\"provenance\":" + prov_json(v.at("rule").at("provenance"), v.at("rule").at("source_ref").s) + "}");
    const std::string lead = verdict == "breaks" ? "No: " : verdict == "may_break" ? "Possibly not: " : verdict == "holds" ? "Yes: " : "";
    answer = verdict == "unbounded" ? "No rule bounds \"" + st + "\"." : lead + "\"" + st + "\" checked against the rules. " + answer;
  } else if (relies && (c_conf || c_cav || c_viol || c_stale)) {
    intent = "compound";
    P.scored = false;
    const bool negated = any({" not ", "n't ", " without ", " free of ", " no "});
    const size_t rel_at = [&]() { for (const char* k : {"rely", "relies", "relying", "rest on", "rests on", "based on", "built on", "depend"}) { size_t a = lq.find(k); if (a != std::string::npos) return a; } return (size_t)0; }();
    const bool all_of = lq.find(" and ", rel_at) != std::string::npos;
    const std::string kind = has(lq, "decision") ? "decision" : has(lq, "claim") ? "claim" : has(lq, "caveat") && !c_cav ? "caveat" : "";
    const bool active = any({"active", "current", "standing"});
    // What the entity relies on: itself, what it depends on (5 hops) and what measures any of these.
    std::vector<std::string> up{ent};
    std::map<std::string, std::string> via{{ent, ent + " itself"}};
    for (auto& x : traverse(kb, ent, "depends_on", "out", 5)) if (via.emplace(x.entity, "via " + path_text(x)).second) up.push_back(x.entity);
    for (size_t i = 0, n = up.size(); i < n; i++)
      for (auto& e : kb.edges) if (e.pred == "measures" && e.obj == up[i] && walkable(kb, e) && via.emplace(e.subj, e.subj + " measures " + e.obj).second) up.push_back(e.subj);
    ops.push_back("{\"op\":\"traverse\",\"args\":{\"entity\":" + q(ent) + ",\"predicates\":\"depends_on\",\"direction\":\"out\",\"max_hops\":5}}");
    ops.push_back("{\"op\":\"select\",\"args\":{\"predicate\":\"measures\",\"entity\":" + q(ent) + "}}");
    const std::set<std::string> upset(up.begin(), up.end());
    // Per entity relied on, what holds of it: open conflicts, caveats (those the question's own words name, if it names any),
    // rule violations, staleness.
    std::map<std::string, std::map<std::string, std::vector<std::string>>> cond;  // entity -> condition -> evidence
    if (c_conf) {
      ops.push_back("{\"op\":\"select\",\"args\":{\"conflict_status\":\"open\"}}");
      for (auto& c : conflicts(kb)) if (c.unresolved && in_ws(kb, c.a ? c.a->ctx.str() : c.edge->ctx))
        for (auto& e : c.ents) if (upset.count(e)) cond[e]["open conflict"].push_back(c.b ? "\"" + c.a->text + "\" vs \"" + c.b->text + "\"" : c.ents[0] + " contradicts " + c.ents.back());
    }
    if (c_cav) {
      static actor::Lazy<const std::set<std::string>> stop_;
      const std::set<std::string>& stop = stop_([] { return std::set<std::string>{"which", "active", "decisions", "decision", "claims", "statements", "source", "sources", "rely", "relies", "relying",
                                                 "depend", "depends", "based", "built", "anything", "something", "caveat", "caveats", "conflict", "conflicts",
                                                 "current", "standing", "there", "their", "about", "service", "without"}; });
      std::vector<std::string> terms;
      const std::string en = " " + norm(ent) + " ";
      for (auto& w : words(lq)) if (w.size() >= 5 && !stop.count(w) && en.find(" " + w + " ") == std::string::npos) terms.push_back(w);
      ops.push_back("{\"op\":\"select\",\"args\":{\"kind\":\"caveat\"" + std::string(terms.empty() ? "" : ",\"text\":" + q(terms[0])) + "}}");
      for (auto& f : kb.facts) {
        if (!f.current || f.kind != "caveat" || !in_ws(kb, f.ctx)) continue;
        // Typed knowledge (a meaning program's) keeps that a caveat is stated about an entity, not its words: any caveat names it.
        bool named = terms.empty() || (kb.typed && f.feat);
        for (auto& t : terms) named = named || (f.feat ? text_has(f, t) : lower(f.text).find(t.substr(0, t.size() - 1)) != std::string::npos);  // "skewed" names "skew..."
        if (!named) continue;
        for (auto& e : f.ents) if (upset.count(e)) cond[e]["caveat"].push_back("\"" + f.text + "\" [" + f.source + "]");
      }
    }
    if (c_viol) {
      ops.push_back("{\"op\":\"select\",\"args\":{\"violates_rule\":true}}");
      for (auto& v : rule_violations(kb)) if (in_ws(kb, v.stmt->ctx)) for (auto& e : v.stmt->ents) if (upset.count(e)) cond[e]["rule violation"].push_back("\"" + v.stmt->text + "\" breaks \"" + v.rule->text + "\"");
    }
    if (c_stale) {
      ops.push_back("{\"op\":\"supersessions\",\"args\":{}}");
      for (auto& e : supersessions(kb).stale) if (upset.count(e)) cond[e]["superseded"].push_back(e + " is superseded or deprecated");
    }
    const int asked = c_conf + c_cav + c_viol + c_stale;
    std::vector<std::string> because, reasons;
    for (auto& e : up) {
      auto it = cond.find(e);
      if (it == cond.end() || (all_of && (int)it->second.size() < asked)) continue;
      for (auto& [what, evs] : it->second) {
        because.push_back("{\"entity\":" + q(e) + ",\"via\":" + q(via[e]) + ",\"condition\":" + q(what) + ",\"evidence\":" + strs(evs) + "}");
        reasons.push_back(e + " (" + via[e] + ") has " + (evs.size() > 1 ? std::to_string(evs.size()) + " x " : "") + what + ": " + evs[0]);
      }
    }
    const bool holds = negated ? because.empty() : !because.empty();
    std::vector<Fact*> cur, base;
    std::vector<const Edge*> live;
    for (auto& f : kb.facts) if (f.current) cur.push_back(&f);
    for (auto& e : kb.edges) if (walkable(kb, e)) live.push_back(&e);
    const auto over = superseded_in(scan(kb), cur, live);
    for (Fact* f : cur)
      if (in_ws(kb, f->ctx) && has_ent(*f, ent) && (kind.empty() || f->kind == kind) && !(active && (over.count(f) || f->status == "deprecated"))) base.push_back(f);
    select_query(kind.empty() ? "" : "\"kind\":" + q(kind));
    if (holds) for (Fact* f : base) {
      items.push_back("{\"id\":" + q(f->id) + ",\"kind\":" + q(f->kind) + ",\"text\":" + q(f->text) + ",\"source_ref\":" + q(f->source) + ",\"because\":" + arr(because) + "}");
      cite(f->id + f->source, ev(*f));
      P.steps.push_back(stated(*f));
    }
    const std::string what = (active ? "active " : "") + (kind.empty() ? std::string("statement") : kind) + "s about " + ent;
    if (base.empty()) answer = "No " + what + ".";
    else if (!holds) answer = negated ? "None: every one of the " + std::to_string(base.size()) + " " + what + " relies on something that has it." : "None of the " + std::to_string(base.size()) + " " + what + ": nothing " + ent + " relies on has it.";
    else answer = std::to_string(base.size()) + " " + what + (negated ? ": nothing " + ent + " relies on has it." : " rely on what has it:");
    if (!reasons.empty()) for (auto& r : reasons) answer += " " + r + ".";
    if (holds) for (Fact* f : base) answer += " [" + f->kind + "] " + f->text + " (" + f->source + ")";
  } else if (any({"cached", "cache hit", "cache miss", "kv cache", "prefix cache", "still valid", "invalidat", "reuse", "reuses", "reused"})) {
    // Cached and derived state (see cache_checks): each reuse a hit or a miss, and why.
    intent = "caches";
    P.scored = false;
    query = "{\"op\":\"caches\",\"args\":" + with_ent("") + "}";
    int nhit = 0, nmiss = 0;
    std::string detail;
    for (auto& c : cache_checks(kb)) {
      if (!ent.empty() && c.e->subj != ent && c.e->obj != ent) continue;
      (c.miss ? nmiss : nhit)++;
      const std::string status = c.miss ? "miss" : "hit", why = cache_why(c);
      items.push_back("{\"consumer\":" + q(c.e->subj) + ",\"source\":" + q(c.e->obj) + ",\"status\":" + q(status) + ",\"match\":" + strs(c.e->match) + ",\"why\":" + q(why) +
                      ",\"evidence\":" + ev(*c.e) + "}");
      detail += " " + c.e->subj + " reuses state from " + c.e->obj + (c.e->match.empty() ? "" : " (while the " + conditions_text(c.e->match) + (c.e->match.size() > 1 ? " match)" : " matches)")) + ": " + status + ", " + why;
      Step st{c.e->subj + " reuses state from " + c.e->obj + ": " + status, "cache." + status, -1, {}, {edge_step(*c.e)}};
      cite(c.e->id + c.e->source, ev(*c.e));
      for (auto& [ch, rel] : c.changes) {
        if (!rel) continue;
        detail += "; " + ch.what;
        if (ch.stmt) { st.steps.push_back(stated(*ch.stmt)); cite(ch.stmt->id + ch.stmt->source, ev(*ch.stmt)); }
        else if (ch.edge) { st.steps.push_back(edge_step(*ch.edge)); cite(ch.edge->id + ch.edge->source, ev(*ch.edge)); }
      }
      for (auto* x : c.invalidators) { st.steps.push_back(edge_step(*x)); cite(x->id + x->source, ev(*x)); }
      detail += ".";
      P.steps.push_back(std::move(st));
    }
    answer = nhit + nmiss == 0 ? (ent.empty() ? "No cached or reused state is stated." : "No cached or reused state is stated for " + ent + ".")
                               : std::to_string(nhit + nmiss) + " reused state(s): " + std::to_string(nhit) + " hit, " + std::to_string(nmiss) + " miss." + detail;
  } else if (any({"feedback", "loop", "retrain", "adaptation"})) {
    // Feedback loops (see feedback_loops): static cycles, and adaptation loops healthy, unbounded or conflicting.
    intent = "loops";
    P.scored = false;
    query = "{\"op\":\"loops\",\"args\":{}}";
    int n = 0, bad = 0;
    std::string detail;
    for (auto& l : feedback_loops(kb)) {
      if (!std::any_of(l.ents.begin(), l.ents.end(), [&](const std::string& e) { return in_ws(kb, ctx_of(kb, e)); })) continue;
      if (!ent.empty() && std::find(l.ents.begin(), l.ents.end(), ent) == l.ents.end()) continue;
      n++; bad += l.status != "healthy";
      const std::string chain = join(l.order, " -> ") + " -> " + l.order[0];
      items.push_back("{\"kind\":" + q(l.kind) + ",\"status\":" + q(l.status) + ",\"entities\":" + strs(l.ents) + ",\"loop\":" + q(chain) + ",\"why\":" + q(l.why) + "}");
      detail += " " + std::string(l.kind == "static" ? "Dependency cycle " : "Feedback loop ") + chain + ": " + l.status + ", " + l.why + ".";
      Step st{(l.kind == "static" ? "dependency cycle " : "feedback loop ") + chain + ": " + l.status, "loop." + l.status, -1, {}, {}};
      for (const Edge* e : l.feeds) { st.steps.push_back(edge_step(*e)); cite(e->id + e->source, ev(*e)); }
      P.steps.push_back(std::move(st));
    }
    answer = !n ? (ent.empty() ? "No feedback loop or dependency cycle." : "No feedback loop or dependency cycle through " + ent + ".")
                : std::to_string(n) + " loop(s), " + (bad ? std::to_string(bad) + " unhealthy." : std::string("all healthy.")) + detail;
  } else if (any({"trade-off", "tradeoff", "trade off", "optimization", "optimisation", "interact", "compete", "fidelity", "quantiz", "speculative", "batching"})) {
    // Optimization trade-offs (see trade_report): how the optimizations in use interact, and their fidelity against quality bars.
    intent = "tradeoffs";
    P.scored = false;
    query = "{\"op\":\"tradeoffs\",\"args\":" + with_ent("") + "}";
    const TradeReport rep = trade_report(kb, ent);
    std::set<std::string> used;
    for (auto& [o, f] : rep.t.opts) used.insert(o);
    std::string detail;
    for (auto& x : rep.t.inter) {
      items.push_back("{\"type\":\"interaction\",\"a\":" + q(x.a) + ",\"b\":" + q(x.b) + ",\"interaction\":" + q(x.mode) + ",\"basis\":" + q(x.basis) + "}");
      auto pretty = [](std::string t) { std::replace(t.begin(), t.end(), '_', ' '); return t; };
      detail += " " + pretty(x.a) + " " + pretty(x.mode) + " " + pretty(x.b) + " (" + (x.stmt ? "\"" + x.stmt->text + "\" [" + x.stmt->source + "]" : "built in: " + x.why) + ").";
      if (x.stmt) { P.steps.push_back({pretty(x.a) + " " + pretty(x.mode) + " " + pretty(x.b), "interaction.stated", -1, {}, {stated(*x.stmt)}}); cite(x.stmt->id + x.stmt->source, ev(*x.stmt)); }
      else P.steps.push_back({pretty(x.a) + " " + pretty(x.mode) + " " + pretty(x.b) + ": " + x.why, "interaction.builtin", -1, {}, {}});
    }
    for (auto& r : rep.risks) {
      items.push_back("{\"type\":\"fidelity\",\"verdict\":" + q(r.verdict) + ",\"statement\":{\"id\":" + q(r.opt->id) + ",\"source_ref\":" + q(r.opt->source) +
                      ",\"text\":" + q(r.opt->text) + "},\"quality_bar\":{\"id\":" + q(r.bar->id) + ",\"source_ref\":" + q(r.bar->source) + ",\"text\":" + q(r.bar->text) + "}}");
      const std::string fi = r.opt->tradeoff->fidelity;
      detail += " \"" + r.opt->text + "\" [" + r.opt->source + "] (fidelity " + fi + ") against \"" + r.bar->text + "\": " +
                (r.verdict == "verified" ? "verified by \"" + r.eval->text + "\" [" + r.eval->source + "]" : r.verdict == "at_risk" ? "at risk, nothing verifies it" :
                 r.verdict == "bounded" ? "bounded" : "unverified, no targeted eval") + ".";
      Step st{"\"" + r.opt->text + "\" against \"" + r.bar->text + "\": " + r.verdict, "fidelity." + r.verdict, -1, {}, {stated(*r.opt), stated(*r.bar)}};
      cite(r.opt->id + r.opt->source, ev(*r.opt)); cite(r.bar->id + r.bar->source, ev(*r.bar));
      if (r.eval) { st.steps.push_back(stated(*r.eval)); cite(r.eval->id + r.eval->source, ev(*r.eval)); }
      P.steps.push_back(std::move(st));
    }
    int competing = 0, atrisk = 0;
    for (auto& x : rep.t.inter) competing += x.mode == "competes_with";
    for (auto& r : rep.risks) atrisk += r.verdict == "at_risk";
    std::vector<std::string> names;
    for (auto& o : used) { std::string t = o; std::replace(t.begin(), t.end(), '_', ' '); names.push_back(t); }
    answer = used.empty() ? (ent.empty() ? "No optimizations are stated." : "No optimizations are stated for " + ent + " or what it relies on.")
                          : "Optimizations in use: " + join(names, ", ") + ". " + std::to_string(competing) + " competing, " + std::to_string(atrisk) + " at risk against a quality bar." + detail;
  } else if (any({"budget", "slo", "headroom", "tail risk", "quality bar", "eval bar", "capacity"})) {
    // Budgets (see budget_risks): each budget broken, at risk (thin headroom, tail risk) or kept.
    intent = "budgets";
    P.scored = false;
    query = "{\"op\":\"budgets\",\"args\":" + with_ent("") + "}";
    const auto vs = rule_violations(kb);
    const auto rs = budget_risks(kb);
    const TradeReport tr = trade_report(kb, "");
    int nb = 0, nr = 0, nk = 0;
    std::string detail;
    for (auto& r : kb.facts) {
      if (!r.current || !r.budget || r.modality != "rule" || !in_ws(kb, r.ctx) || (!ent.empty() && !has_ent(r, ent))) continue;
      std::vector<std::string> br, ri;
      Step st{"", "", -1, {}, {stated(r)}};
      cite(r.id + r.source, ev(r));
      for (auto& v : vs) if (v.rule == &r) {
        br.push_back("{\"certainty\":" + q(v.certainty) + ",\"statement\":{\"id\":" + q(v.stmt->id) + ",\"source_ref\":" + q(v.stmt->source) + ",\"text\":" + q(v.stmt->text) + "}}");
        detail += " Broken: \"" + v.stmt->text + "\" [" + v.stmt->source + "] " + (v.certainty == "definite" ? "breaks" : "may break") + " \"" + r.text + "\".";
        st.steps.push_back(stated(*v.stmt)); cite(v.stmt->id + v.stmt->source, ev(*v.stmt));
      }
      for (auto& x : rs) if (x.rule == &r) {
        ri.push_back("{\"kind\":" + q(x.kind) + ",\"statement\":{\"id\":" + q(x.stmt->id) + ",\"source_ref\":" + q(x.stmt->source) + ",\"text\":" + q(x.stmt->text) + "}}");
        detail += " At risk (" + std::string(x.kind == "tail_risk" ? "tail" : "headroom") + "): " + x.why + " [" + x.stmt->source + "].";
        st.steps.push_back(stated(*x.stmt)); cite(x.stmt->id + x.stmt->source, ev(*x.stmt));
      }
      for (auto& f : tr.risks) if (f.bar == &r && fidelity_threat(f)) {
        ri.push_back("{\"kind\":\"fidelity\",\"statement\":{\"id\":" + q(f.opt->id) + ",\"source_ref\":" + q(f.opt->source) + ",\"text\":" + q(f.opt->text) + "}}");
        detail += " At risk (fidelity): " + fidelity_explanation(f) + " [" + f.opt->source + "].";
        st.steps.push_back(stated(*f.opt)); cite(f.opt->id + f.opt->source, ev(*f.opt));
      }
      const std::string status = !br.empty() ? "broken" : !ri.empty() ? "at_risk" : "kept";
      (status == "broken" ? nb : status == "at_risk" ? nr : nk)++;
      if (status == "kept") detail += " Kept: \"" + r.text + "\" [" + r.source + "].";
      st.claim = "\"" + r.text + "\" is " + (status == "at_risk" ? "at risk" : status);
      st.rule = "budget." + status;
      P.steps.push_back(std::move(st));
      items.push_back("{\"budget\":{\"id\":" + q(r.id) + ",\"source_ref\":" + q(r.source) + ",\"text\":" + q(r.text) + "},\"kind\":" + q(r.budget->kind) +
                      ",\"metric\":" + q(r.budget->metric) + ",\"status\":" + q(status) + ",\"breaches\":" + arr(br) + ",\"risks\":" + arr(ri) + "}");
    }
    answer = nb + nr + nk == 0 ? (ent.empty() ? "No budget is stated." : "No budget is stated for " + ent + ".")
                               : std::to_string(nb + nr + nk) + " budget(s)" + (ent.empty() ? "" : " for " + ent) + ": " + std::to_string(nb) + " broken, " + std::to_string(nr) +
                                     " at risk, " + std::to_string(nk) + " kept." + detail;
  } else if (any({"conflict", "contradict", "disagree", "inconsisten"})) {
    intent = "conflicts";
    select_query("\"conflict_status\":\"open\"");
    int n = 0;
    std::string context;  // differences explained by scope or modality: reported, not counted as conflicts
    for (auto& c : conflicts(kb)) {
      if (!ent.empty() && std::find(c.ents.begin(), c.ents.end(), ent) == c.ents.end()) continue;
      if (!in_ws(kb, c.a ? c.a->ctx.str() : c.edge->ctx)) continue;
      if (!c.unresolved) {
        std::string why;
        for (auto& d : c.diff) why += (why.empty() ? "" : ", ") + d[0] + " " + (d[1].empty() ? "unstated" : d[1]) + " vs " + (d[2].empty() ? "unstated" : d[2]);
        context += (context.empty() ? "" : " ") + std::string("\"") + c.a->text + "\" [" + c.a->source + "] and \"" + c.b->text + "\" [" + c.b->source + "] differ by " +
                   (c.type == "modality" ? "modality (" + c.a->modality + " vs " + c.b->modality + ")" : "context (" + why + ")") + ", not a contradiction.";
        cite(c.a->id + c.a->source, ev(*c.a)); cite(c.b->id + c.b->source, ev(*c.b));
        P.steps.push_back({"\"" + c.a->text + "\" and \"" + c.b->text + "\" differ by " + (c.type == "modality" ? "modality" : why), "context_difference." + std::string(c.type == "modality" ? "modality" : "scope"),
                           -1, {}, {stated(*c.a), stated(*c.b)}});
        continue;
      }
      n++;
      items.push_back("{\"reason\":" + q(c.reason) + ",\"type\":" + q(c.type) + ",\"status\":" + q(conf_status(c)) + ",\"entities\":" + strs(c.ents) +
                      (c.a ? ",\"a\":{\"id\":" + q(c.a->id) + ",\"source_ref\":" + q(c.a->source) + "}" : "") + (c.b ? ",\"b\":{\"id\":" + q(c.b->id) + ",\"source_ref\":" + q(c.b->source) + "}" : "") + "}");
      if (c.a && c.b) {
        std::string why;
        for (auto& d : c.diff) why += (why.empty() ? "" : ", ") + d[0] + " " + (d[1].empty() ? "unstated" : d[1]) + " vs " + (d[2].empty() ? "unstated" : d[2]);
        answer += (answer.empty() ? "" : " ") + std::string("Unresolved conflict (") + c.reason + (c.type == "scope_overlap" ? ", scope overlap: " + why : "") + ") on " + c.ents[0] +
                  ": \"" + c.a->text + "\" [" + c.a->source + "] vs \"" + c.b->text + "\" [" + c.b->source + "]. Verify before relying on either.";
        cite(c.a->id + c.a->source, ev(*c.a)); cite(c.b->id + c.b->source, ev(*c.b));
        P.steps.push_back({"Unresolved conflict (" + c.reason + ", " + c.type + ") on " + c.ents[0], "conflict." + c.reason + "_mismatch", std::min(c.a->conf, c.b->conf), {}, {stated(*c.a), stated(*c.b)}});
      } else {
        answer += (answer.empty() ? "" : " ") + c.ents[0] + " is asserted to contradict " + c.ents[1] + ".";
        cite(c.edge->id + c.edge->source, ev(*c.edge));
        P.steps.push_back({c.ents[0] + " contradicts " + c.ents[1], "conflict.asserted", c.edge->weight, {}, {edge_step(*c.edge)}});
      }
      P.conflicts.push_back(js(c));
    }
    if (!n) answer = ent.empty() ? "No conflicting claims found." : "No conflicting claims found about " + ent + ".";
    if (!context.empty()) answer += " " + context;
  } else if (any({"stale", "supersed", "outdated", "obsolete", "deprecat", "replaced", "retract", "no longer"})) {
    intent = "supersession";
    select_query("\"outdated\":true");
    auto s = supersessions(kb);
    const Scan& sc = scan(kb);
    for (auto e : s.edges) {
      if ((!ent.empty() && e->subj != ent && e->obj != ent) || !in_ws(kb, e->ctx)) continue;
      answer += (answer.empty() ? "" : " ") + e->subj + " supersedes " + e->obj + " [" + e->source + "], so " + e->obj + " is stale.";
      items.push_back("{\"kind\":\"explicit\",\"older\":" + q(e->obj) + ",\"newer\":" + q(e->subj) + ",\"evidence\":" + ev(*e) + "}");
      cite(e->id + e->source, ev(*e));
      P.steps.push_back({e->obj + " is stale: " + e->subj + " supersedes it", "supersession.explicit", e->weight, {}, {edge_step(*e)}});
    }
    for (auto& o : sc.overrides) {
      if ((!ent.empty() && std::find(o.ents.begin(), o.ents.end(), ent) == o.ents.end()) || !in_ws(kb, o.newer->ctx)) continue;
      answer += (answer.empty() ? "" : " ") + std::string("Updated: \"") + o.newer->text + "\" [" + o.newer->source + " @" + o.newer->commit.substr(0, 8) + "] overrides \"" +
                o.older->text + "\" [" + o.older->source + "] (" + (o.reason == "value" ? o.older->sk.nums + " -> " + o.newer->sk.nums : std::string("polarity flipped")) + ").";
      cite(o.newer->id + o.newer->source, ev(*o.newer)); cite(o.older->id + o.older->source, ev(*o.older));
      P.steps.push_back({"\"" + o.newer->text + "\" overrides \"" + o.older->text + "\"", "supersession.update", o.newer->conf, {}, {stated(*o.newer), stated(*o.older)}});
      items.push_back("{\"kind\":\"update\",\"older\":{\"id\":" + q(o.older->id) + ",\"source_ref\":" + q(o.older->source) + "},\"newer\":{\"id\":" + q(o.newer->id) +
                      ",\"source_ref\":" + q(o.newer->source) + ",\"commit\":" + q(o.newer->commit) + "}}");
    }
    for (auto& r : sc.retractions) {
      if ((!ent.empty() && r.older->subj != ent && r.older->obj != ent) || !in_ws(kb, r.newer->ctx)) continue;
      answer += (answer.empty() ? "" : " ") + std::string("Retracted: ") + edge_text(*r.older) + " [" + r.older->source + "] no longer holds (" + r.newer->source + " @" + r.newer->commit.substr(0, 8) + ").";
      cite(r.newer->id + r.newer->source, ev(*r.newer)); cite(r.older->id + r.older->source, ev(*r.older));
      P.steps.push_back({edge_text(*r.older) + " no longer holds", "supersession.retraction", r.newer->weight, {}, {edge_step(*r.newer), edge_step(*r.older)}});
      items.push_back("{\"kind\":\"retraction\",\"relation\":" + q(edge_text(*r.older)) + ",\"older\":" + ev(*r.older) + ",\"newer\":" + ev(*r.newer) + "}");
    }
    for (auto& x : owner_changes(kb)) {
      if ((!ent.empty() && x.newer->obj != ent && x.newer->subj != ent && x.older->subj != ent) || !in_ws(kb, x.newer->ctx)) continue;
      answer += (answer.empty() ? "" : " ") + x.newer->obj + " changed owner: " + x.older->subj + " -> " + x.newer->subj + " [" + x.newer->source + "].";
      cite(x.newer->id + x.newer->source, ev(*x.newer));
      P.steps.push_back({x.newer->obj + " is owned by " + x.newer->subj + ", no longer " + x.older->subj, "supersession.owner_change", x.newer->weight, {}, {edge_step(*x.newer), edge_step(*x.older)}});
      items.push_back("{\"kind\":\"owner_change\",\"entity\":" + q(x.newer->obj) + ",\"from\":" + q(x.older->subj) + ",\"to\":" + q(x.newer->subj) + ",\"evidence\":" + ev(*x.newer) + "}");
    }
    const long as_of = newest_day(kb);
    if (as_of >= 0)
      for (auto& x : aging(kb, sc, AsOf(kb, as_of, false), 365)) {
        if ((!ent.empty() && !has_ent(*x.f, ent)) || !in_ws(kb, x.f->ctx)) continue;
        answer += (answer.empty() ? "" : " ") + std::string("Aging: \"") + x.f->text + "\" [" + x.f->source + "] is " + std::to_string(x.age) + " days old.";
        cite(x.f->id + x.f->source, ev(*x.f));
        P.steps.push_back({"\"" + x.f->text + "\" is " + std::to_string(x.age) + " days old", "aging", -1, {}, {stated(*x.f)}});
      }
    for (auto& f : kb.facts)
      if (f.current && f.status == "deprecated" && in_ws(kb, f.ctx) && (ent.empty() || has_ent(f, ent))) {
        answer += (answer.empty() ? "" : " ") + std::string("Deprecated: \"") + f.text + "\" [" + f.source + "]."; cite(f.id + f.source, ev(f));
        P.steps.push_back({"\"" + f.text + "\" says something is deprecated", "deprecated", -1, {}, {stated(f)}});
      }
    if (answer.empty()) answer = ent.empty() ? "Nothing is marked superseded or deprecated." : ent + " is not marked superseded or deprecated.";
  } else if (any({"violat", "breach", "exceed", "comply", "complian", "out of bounds", "break the rule", "breaks the rule", "against the rule"})) {
    intent = "rule_violations";
    select_query("\"violates_rule\":true");
    for (auto& v : rule_violations(kb)) {
      if ((!ent.empty() && !has_ent(*v.rule, ent) && !has_ent(*v.stmt, ent)) || !in_ws(kb, v.stmt->ctx)) continue;
      const std::string unit = v.rq->base_unit;
      answer += (answer.empty() ? "" : " ") + std::string(v.certainty == "definite" ? "Breaks" : "May break") + " \"" + v.rule->text + "\" [" + v.rule->source + "]: \"" +
                v.stmt->text + "\" [" + v.stmt->source + "] has " + v.sq->text + " (" + num(v.sq->base) + " " + unit + "), allowed " + v.allowed + " " + num(v.rq->base) + " " + unit + ".";
      cite(v.rule->id + v.rule->source, ev(*v.rule)); cite(v.stmt->id + v.stmt->source, ev(*v.stmt));
      P.steps.push_back({"\"" + v.stmt->text + "\" " + (v.certainty == "definite" ? "breaks" : "may break") + " \"" + v.rule->text + "\"", "rule_violation." + v.certainty,
                         v.stmt->conf, {}, {stated(*v.rule), stated(*v.stmt)}});
      items.push_back("{\"certainty\":" + q(v.certainty) + ",\"rule\":{\"id\":" + q(v.rule->id) + ",\"source_ref\":" + q(v.rule->source) + "},\"statement\":{\"id\":" + q(v.stmt->id) +
                      ",\"source_ref\":" + q(v.stmt->source) + "},\"quantity\":" + q(v.sq->text) + ",\"allowed\":" + q(v.allowed + " " + num(v.rq->base) + " " + unit) + "}");
    }
    if (answer.empty()) answer = ent.empty() ? "No statement breaks a rule's bound." : "No statement about " + ent + " breaks a rule's bound.";
  } else if (has(" " + lq, " who ") || lq.rfind("who", 0) == 0) {
    intent = "actors";
    static const std::pair<const char*, const char*> roles[] = {{"approv", "approver"}, {"sign", "approver"}, {"flag", "flagged_by"}, {"raise", "flagged_by"},
                                                                {"warn", "flagged_by"}, {"report", "flagged_by"}, {"decid", "decided_by"}, {"chose", "decided_by"},
                                                                {"propos", "proposed_by"}, {"suggest", "proposed_by"}, {"recommend", "proposed_by"}, {"wrote", "author"},
                                                                {"author", "author"}, {"own", "owner"}, {"ship", "owner"}, {"lead", "owner"}, {"responsib", "owner"}};
    std::string role;
    for (auto& r : roles) if (has(lq, r.first)) { role = r.second; break; }
    std::unordered_set<const Edge*> prev_owner;  // owners a later owner replaced
    for (auto& x : owner_changes(kb)) prev_owner.insert(x.older);
    auto owner_rel = [&](const Edge& e) { return e.pred == "owns" && walkable(kb, e) && !prev_owner.count(&e); };
    bool person = false;  // the entity is itself an actor: what did they do
    for (auto& f : kb.facts) if (f.current) for (auto& a : f.actors) person = person || (!ent.empty() && a.name == ent);
    for (auto& e : kb.edges) person = person || (!ent.empty() && e.subj == ent && owner_rel(e));
    const std::string role_arg = role.empty() ? "" : "\"actor_role\":" + q(role);
    if (person) query = "{\"op\":\"select\",\"args\":{\"actor\":" + q(ent) + (role.empty() ? "" : "," + role_arg) + "}}";
    else select_query(role_arg);
    for (auto& f : kb.facts) {
      if (!f.current) continue;
      if (!person && !ent.empty() && !has_ent(f, ent)) continue;
      for (auto& a : f.actors) {
        if ((!role.empty() && a.role != role) || (person && a.name != ent)) continue;
        answer += (answer.empty() ? "" : " ") + a.name + " (" + a.role + "): \"" + f.text + "\" [" + f.source + "].";
        cite(f.id + f.source, ev(f));
        P.steps.push_back({a.name + " is " + a.role + " of \"" + f.text + "\"", "actor." + a.role, f.conf, {}, {stated(f)}});
        items.push_back("{\"name\":" + q(a.name) + ",\"role\":" + q(a.role) + ",\"statement\":{\"id\":" + q(f.id) + ",\"source_ref\":" + q(f.source) + ",\"text\":" + q(f.text) + "}}");
      }
    }
    if (!ent.empty() && (role.empty() || role == "owner"))  // a recorded owner of the entity, or what the actor owns
      for (auto& e : kb.edges)
        if (owner_rel(e) && (person ? e.subj == ent : e.obj == ent)) {
          answer += (answer.empty() ? "" : " ") + e.subj + " owns " + e.obj + " [" + e.source + "].";
          cite(e.id + e.source, ev(e));
          P.steps.push_back(edge_step(e));
          items.push_back("{\"name\":" + q(e.subj) + ",\"role\":\"owner\",\"relation\":" + ev(e) + "}");
        }
    if (answer.empty()) answer = "No recorded " + (role.empty() ? std::string("actor") : role) + (ent.empty() ? "" : " for " + ent) + ".";
    P.scored = false;
  } else if (any({"changed", "change between", "history", "evolv", "version", "introduced", "what's new", "what is new", "diff"})) {
    intent = "history";
    std::vector<std::string> refs;
    for (auto& kv : kb.vers) if (has(lq, lower(kv.first).c_str())) refs.push_back(kv.first);
    if (refs.empty()) {  // sources with any fact (of any version) about the entity, or every source; one pass over the facts
      std::set<std::string> about;
      if (!ent.empty()) for (auto& f : kb.facts) if (has_ent(f, ent)) about.insert(f.source);
      for (auto& kv : kb.vers) if (ent.empty() || about.count(kv.first)) refs.push_back(kv.first);
    }
    for (auto& ref : refs) {
      auto& vs = kb.vers[ref];
      if (vs.size() < 2) { answer += (answer.empty() ? "" : " ") + ref + " has a single version."; continue; }
      for (size_t n = 1; n < vs.size(); n++) {
        int na = 0, nr = 0, nm = 0;
        const std::string what = ref + " @" + vs[n].commit.substr(0, 8) + ": " + version_change(kb, ref, vs[n - 1], vs[n], na, nr, nm);
        answer += (answer.empty() ? "" : " ") + what + ".";
        cite(ref + vs[n].commit, ev("", ref, vs[n].commit, "null"));
        items.push_back("{\"source_ref\":" + q(ref) + ",\"commit\":" + q(vs[n].commit) + ",\"modified\":" + std::to_string(nm) + ",\"added\":" + std::to_string(na) +
                        ",\"removed\":" + std::to_string(nr) + "}");
        P.steps.push_back({what, "version_diff", -1, {ev("", ref, vs[n].commit, "null")}, {}});
      }
    }
    if (answer.empty()) answer = "No stored source matches the question.";
    query = "{\"op\":\"history\",\"args\":{\"sources\":" + strs(refs) + "}}";
    P.scored = false;
  } else if (ent.empty()) {
    intent = "unknown";
    answer = "No known entity found in the question.";
    std::set<std::string> names;
    for (auto& kv : kb.canon) names.insert(kv.second);
    if (!names.empty()) { answer += " Known entities:"; for (auto& n : names) answer += " " + n + ";"; }
    P.scored = false;
  } else if (any({"depend", "impact", "affect", "break", "downstream", "blast", "fail", "outage", "remov", "need", "require", "use "})) {
    bool out_dir = any({"does ", "do "}) && any({"depend", "need", "require", "use "});
    intent = out_dir ? "dependencies" : "impact";
    auto r = out_dir ? traverse(kb, ent, "depends_on", "out", 5) : traverse(kb, ent, kImpactPreds, "affected", 5);
    query = out_dir ? "{\"op\":\"traverse\",\"args\":{\"entity\":" + q(ent) + ",\"predicates\":\"depends_on\",\"direction\":\"out\",\"max_hops\":5}}"
                    : "{\"op\":\"impact.report\",\"args\":{\"entity\":" + q(ent) + ",\"predicates\":" + q(kImpactPreds) + ",\"direction\":\"affected\",\"max_hops\":5}}";
    for (auto& x : r) {
      std::vector<std::string> path;
      for (auto& h : x.path) path.push_back(q(edge_text(*h.edge)));
      items.push_back("{\"entity\":" + q(x.entity) + ",\"depth\":" + std::to_string(x.depth) + ",\"strength\":" + num(std::round(x.strength * 10000) / 10000) + ",\"path\":" + arr(path) + "}");
    }
    if (r.empty()) answer = out_dir ? ent + " has no recorded dependencies." : "Nothing recorded depends on " + ent + ".";
    else {
      answer = out_dir ? ent + " depends on:" : "Changing " + ent + " affects:";
      std::set<std::string> noted;
      for (auto& x : r) {
        answer += " " + x.entity + " (" + std::to_string(x.depth) + " hop" + (x.depth > 1 ? "s" : "") + ": " + path_text(x) + ");";
        Step s{out_dir ? ent + " depends on " + x.entity : "Changing " + ent + " affects " + x.entity, x.depth > 1 ? "transitive_dependency" : "edge", x.strength, {}, {}};
        for (auto& h : x.path) {
          cite(h.edge->id + h.edge->source, ev(*h.edge));
          s.steps.push_back(edge_step(*h.edge));
          const std::string et = h.edge->subj + " " + h.edge->pred + " " + h.edge->obj;
          if (h.edge->weight < 1 && noted.insert("w" + et).second)
            P.penalties.push_back("{\"type\":\"weak_edge\",\"edge\":" + q(et) + ",\"factor\":" + num(h.edge->weight) + ",\"evidence\":" + ev(*h.edge) + "}");
          if (constraint_pred(h.edge->pred) && noted.insert("c" + et).second)
            P.penalties.push_back("{\"type\":\"constraint_on_path\",\"edge\":" + q(et) + ",\"evidence\":" + ev(*h.edge) + "}");
        }
        if (x.depth == 1) { Step one = s.steps[0]; one.claim = s.claim; s = std::move(one); }  // one hop: the recorded edge itself
        P.steps.push_back(s);
      }
    }
    P.conflicts = open_conflicts(kb, ent);
  } else if (any({"trust", "caveat", "reliab", "confiden", "risk", "safe", "qualif", "assum", "constraint"})) {
    intent = "guardrails";
    select_query("\"kind\":\"claim\"");
    const Guards& g = guards(kb);
    // Current claims first; a claim an update, retraction or new owner replaced comes after them, marked as superseded.
    std::vector<Fact*> cur_facts, about;
    std::vector<const Edge*> live;
    for (auto& f : kb.facts) if (f.current) cur_facts.push_back(&f);
    for (auto& e : kb.edges) if (walkable(kb, e)) live.push_back(&e);
    const auto over = superseded_in(scan(kb), cur_facts, live);
    for (Fact* f : cur_facts) if (f->kind == "claim" && has_ent(*f, ent) && !over.count(f)) about.push_back(f);
    for (Fact* f : cur_facts) if (f->kind == "claim" && has_ent(*f, ent) && over.count(f)) about.push_back(f);
    for (Fact* fp : about) {
      const Fact& f = *fp;
      const Qual& r = qualify(g, f);
      auto ov = over.find(fp);
      items.push_back("{\"id\":" + q(f.id) + ",\"source_ref\":" + q(f.source) + ",\"text\":" + q(f.text) + ",\"base_confidence\":" + num(r.base) +
                      ",\"effective_confidence\":" + num(r.conf) + ",\"guardrails\":" + std::to_string(r.reasons.size()) +
                      ",\"superseded_by\":" + (ov == over.end() ? std::string("null") : ov->second.json) + "}");
      P.steps.push_back(qualified_step(r));
      for (auto& x : r.reasons) P.penalties.push_back(reason_json(x));
      answer += (answer.empty() ? "" : " ") + std::string("\"") + f.text + "\" [" + f.source + "] " + (ov == over.end() ? "" : "(" + ov->second.why + ") ") +
                "confidence " + num(f.conf) + (r.reasons.empty() ? "" : " -> " + num(r.conf) + " because");
      for (auto& x : r.reasons) {
        answer += " " + x.type + (x.text.empty() ? "" : " (" + x.text + ")");
        if (x.hops) {
          answer += " inherited from " + x.entity + " via";
          for (const Edge* e : x.via) { answer += " " + e->subj + " " + e->pred + " " + e->obj + ";"; cite(e->id + e->source, ev(*e)); }
        } else answer += ";";
        if (!x.evidence.empty()) cite(x.type.str() + x.text, x.evidence);
      }
      cite(f.id + f.source, ev(f));
    }
    if (answer.empty()) answer = "No active claims about " + ent + ".";
    P.conflicts = open_conflicts(kb, ent);
  } else {
    intent = "profile";
    select_query("");
    QueryArgs a; a.entity = ent;
    auto s = ::query(kb, a);
    for (auto f : s.facts) items.push_back("{\"id\":" + q(f->id) + ",\"kind\":" + q(f->kind) + ",\"text\":" + q(f->text) + ",\"source_ref\":" + q(f->source) + "}");
    for (auto e : s.edges) items.push_back("{\"id\":" + q(e->id) + ",\"kind\":\"relationship\",\"text\":" + q(edge_text(*e)) + ",\"source_ref\":" + q(e->source) + "}");
    int c = 0, d = 0, k = 0;
    std::set<std::string> srcs;
    for (auto f : s.facts) { (f->kind == "claim" ? c : f->kind == "decision" ? d : k)++; srcs.insert(f->source); cite(f->id + f->source, ev(*f)); answer += (answer.empty() ? "" : " ") + std::string("[") + f->kind + "] " + f->text + " (" + f->source + ")"; P.steps.push_back(stated(*f)); }
    for (auto e : s.edges) { srcs.insert(e->source); cite(e->id + e->source, ev(*e)); answer += (answer.empty() ? "" : " ") + std::string("[relationship] ") + edge_text(*e) + " (" + e->source + ")"; P.steps.push_back(edge_step(*e)); }
    P.scored = false;
    P.conflicts = open_conflicts(kb, ent);
    answer = ent + ": " + std::to_string(c) + " claim(s), " + std::to_string(d) + " decision(s), " + std::to_string(k) + " caveat(s), " + std::to_string(s.edges.size()) + " relationship(s) across " + std::to_string(srcs.size()) + " source(s). " + answer;
  }
  // The plan: how the question was read (the words that routed it, the entity it names and how that was resolved) and the
  // compiled ops the answer ran, the reproducing query first; for a walk, the paths it took are the items' paths.
  std::vector<std::string> all_ops;
  if (query != "null") all_ops.push_back(query);
  for (auto& o : ops) if (o != query) all_ops.push_back(o);
  const std::string ent_json = ent.empty() ? "null" : "{\"mention\":" + q(mention) + ",\"resolved\":" + q(ent) + ",\"context\":" + q(ctx_of(kb, ent)) +
                                                      ",\"workspace\":" + q(ws_of(kb, ctx_of(kb, ent))) + "}";
  const std::string plan = "{\"intent\":" + q(intent) + ",\"routed_by\":" + strs(hits) + ",\"entity\":" + ent_json + ",\"workspace\":" + q(kb.active_ws) +
                           ",\"ops\":" + arr(all_ops) + "}";
  return "{\"question\":" + q(question) + ",\"intent\":" + q(intent) + ",\"entity\":" + q(ent) + ",\"answer\":" + q(answer) + ",\"query\":" + query +
         ",\"plan\":" + plan + ",\"items\":" + arr(items) + ",\"evidence\":" + arr(evs) + ",\"proof\":" + proof_json(P, answer) + "}";
}

std::vector<std::string> split(const std::string& s, size_t limit) {
  std::vector<std::string> v;
  size_t p = 0;
  while (v.size() + 1 < limit) {
    size_t e = s.find('\t', p);
    if (e == std::string::npos) break;
    v.push_back(s.substr(p, e - p));
    p = e + 1;
  }
  v.push_back(s.substr(p));
  return v;
}


// ---- parallel ingest pipeline and performance diagnostics ----
struct IngestJob { const std::vector<std::vector<std::string>>* docs; std::vector<std::string>* json; std::vector<J>* parsed; bool textless = false; size_t hex = 16; bool typed = false; };
void ingest_one(void* ctx, uintptr_t i, uintptr_t) {
  IngestJob& j = *(IngestJob*)ctx;
  const auto& d = (*j.docs)[i];
  (*j.json)[i] = analyze_impl(d[3], d[0]);
  if (j.typed) (*j.json)[i] = sk::typed_record_json((*j.json)[i]);
  else if (j.textless) (*j.json)[i] = textless_record((*j.json)[i], j.hex);
  Parser p((*j.json)[i]);
  (*j.parsed)[i] = p.val();
}
// docs separated by \x1e, each "ref \t commit \t time \t text". Analysis + parsing run in one fused launch over the documents; the KB update stays ordered.
std::string ingest_batch(KB& kb, const std::string& arg) {
  Timer timer("ingest_batch");
  std::vector<std::vector<std::string>> docs;
  size_t p = 0;
  while (p <= arg.size()) {
    size_t e = arg.find('\x1e', p);
    if (e == std::string::npos) e = arg.size();
    if (e > p) { auto v = split(arg.substr(p, e - p), 4); v.resize(4); docs.push_back(v); }
    p = e + 1;
  }
  std::vector<std::string> json(docs.size());
  std::vector<J> parsed(docs.size());
  IngestJob job{&docs, &json, &parsed, kb.textless, kb.hash_hex, kb.typed};
  {
    Timer t("ingest.analyze");
    actor::parallel_for(docs.size(), 1, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) ingest_one(&job, i, 0); });
  }
  Timer t("ingest.add");
  int bad = 0;
  for (size_t i = 0; i < docs.size(); i++) {
    if (parsed[i].t != 'o') { bad++; continue; }
    add_record(kb, parsed[i], docs[i][1], atol(docs[i][2].c_str()));
  }
  return "{\"docs\":" + std::to_string(docs.size()) + ",\"bad\":" + std::to_string(bad) + ",\"facts\":" + std::to_string(kb.facts.size()) + "}";
}

// How this build runs its kernels: native or WebAssembly, threaded or not, and whether it was compiled with SIMD.
const char* build_mode() {
#if defined(__EMSCRIPTEN__) && defined(__EMSCRIPTEN_PTHREADS__)
  return "wasm-threaded";
#elif defined(__EMSCRIPTEN__)
  return "wasm-single-threaded";
#else
  return "native";
#endif
}
const char* simd_mode() {
#if defined(__wasm_simd128__)
  return "wasm-simd128";
#elif defined(__AVX2__)
  return "avx2";
#elif defined(__SSE2__)
  return "sse2";
#elif defined(__ARM_NEON)
  return "neon";
#else
  return "none";
#endif
}
// The engine's kernels and the op timers each is measured by (an op's time includes the kernels it calls).
const std::pair<const char*, std::vector<const char*>> kKernels[] = {
  {"ingest / parse", {"ingest.analyze", "ingest.add"}}, {"guardrail walk", {"guards.build", "audit.qualify"}}, {"conflict scan", {"conflicts"}},
  {"rule check", {"rules.check"}}, {"audit", {"audit"}}, {"multi-hop walk", {"traverse", "impact.report", "impact.invalidate"}}};
std::string perf_json() {
  auto& s = actor::stats();
  std::vector<std::string> ops, kernels;
  for (auto& kv : opstats())
    ops.push_back("{\"op\":" + q(kv.first) + ",\"calls\":" + std::to_string(kv.second.calls) + ",\"ms\":" + num(kv.second.ns / 1e6) + ",\"launches\":" + std::to_string(kv.second.launches) + ",\"messages\":" + std::to_string(kv.second.msgs) + "}");
  for (auto& [k, names] : kKernels) {
    uint64_t calls = 0, ns = 0, msgs = 0, launches = 0;
    for (auto n : names) { auto it = opstats().find(n); if (it != opstats().end()) { calls += it->second.calls; ns += it->second.ns; msgs += it->second.msgs; launches += it->second.launches; } }
    kernels.push_back("{\"kernel\":" + q(k) + ",\"timers\":" + strs(std::vector<std::string>(names.begin(), names.end())) + ",\"calls\":" + std::to_string(calls) +
                      ",\"ms\":" + num(ns / 1e6) + ",\"launches\":" + std::to_string(launches) + ",\"messages\":" + std::to_string(msgs) + "}");
  }
  return "{\"build\":" + q(build_mode()) + ",\"simd\":" + q(simd_mode()) + ",\"kernels\":" + arr(kernels) + ",\"workers\":" + std::to_string(actor::workers()) + ",\"sent\":" + std::to_string(s.sent.load()) + ",\"handled\":" + std::to_string(s.handled.load()) +
         ",\"cas_retries\":" + std::to_string(s.cas_retries.load()) +
         ",\"spins\":" + std::to_string(s.spins.load()) + ",\"helped\":" + std::to_string(s.helped.load()) + ",\"launches\":" + std::to_string(s.launches.load()) +
         ",\"chunks\":" + std::to_string(s.chunks.load()) + ",\"caller_chunks\":" + std::to_string(s.caller_chunks.load()) + ",\"ops\":" + arr(ops) + "}";
}

// The scale preset: a synthetic store of `ents` services (default 1,000) in 100 dated sources, five statements each (a latency,
// an error rate, an uptime, a caveat on every third, an owner), latency rules, figures two sources disagree on, and dependency
// chains of 10 hops (11 services), every third chain closed into a cycle. It is analyzed and reasoned over in a store of its
// own (the user's store is not touched), timing each kernel.
std::string syllable_name(int i) {
  static const char* syl[] = {"ka", "lo", "mi", "ne", "ru", "sa", "ti", "vo", "ze", "pu"};
  std::string n = std::string(syl[i % 10]) + syl[i / 10 % 10] + syl[i / 100 % 10] + (i >= 1000 ? syl[i / 1000 % 10] : "");
  n[0] = (char)toupper((unsigned char)n[0]);
  return n + " Service";
}
// The stress workload's sources: ents services over nsrc sources (figures in scopes, caveats, owners, rules, a second
// source disagreeing on every other latency, dependency chains of 11 with a cycle in every third). src/synaptic.cpp
// grows a program from them.
std::vector<std::string> stress_texts(int ents, int nsrc) {
  std::vector<std::string> text(nsrc);
  for (int i = 0; i < nsrc; i++) text[i] = "Date: 2025-" + std::string(i / 28 + 1 < 10 ? "0" : "") + std::to_string(i / 28 + 1) + "-" + (i % 28 + 1 < 10 ? "0" : "") + std::to_string(i % 28 + 1) + "\n";
  for (int e = 0; e < ents; e++) {
    const std::string n = syllable_name(e);
    std::string& t = text[e % nsrc];
    t += "Latency of " + n + " is " + std::to_string(120 + (e * 37) % 260) + " ms. ";
    t += "Error rate of " + n + " is " + std::to_string(1 + e % 4) + "% in EU. ";
    t += "Uptime of " + n + " was 99." + std::to_string(e % 10) + "% in Q3 2024. ";
    if (e % 3 == 0) t += "However, the " + n + " baseline is estimated. ";
    t += "Team " + syllable_name(e / 50).substr(0, syllable_name(e / 50).size() - 8) + " owns " + n + ". ";
    if (e % 10 == 0) t += "Latency of " + n + " must not exceed 300 ms. ";
    if (e % 2 == 0) text[(e + 1) % nsrc] += "Latency of " + n + " is " + std::to_string(150 + (e * 53) % 300) + " ms. ";  // a second source disagrees
    // Chains of 11 services, 10 hops; every third chain's last service depends on its first again (a cycle).
    const int pos = e % 11, chain = e / 11;
    if (pos < 10 && e + 1 < ents) t += n + " depends on " + syllable_name(e + 1) + ". ";
    else if (pos == 10 && chain % 3 == 0) t += n + " depends on " + syllable_name(e - 10) + ". ";
  }
  return text;
}
std::string stress(const std::string& arg) {
  const int ents = std::max(110, std::min(10000, arg.empty() ? 1000 : atoi(arg.c_str())));
  const int nsrc = 100;
  const std::vector<std::string> text = stress_texts(ents, nsrc);
  std::string batch;
  for (int i = 0; i < nsrc; i++) batch += std::string(i ? "\x1e" : "") + "stress/" + std::to_string(i) + "\tc" + std::to_string(i + 1) + "\t" + std::to_string(1735689600L + i * 86400L) + "\t" + text[i];
  KB kb;
  std::vector<std::string> kernels;
  double total = 0;
  auto timed = [&](const char* name, auto&& f) {
    const auto t0 = std::chrono::steady_clock::now();
    const uint64_t m0 = actor::stats().sent.load(), l0 = actor::stats().launches.load();
    f();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    total += ms;
    kernels.push_back("{\"kernel\":" + q(name) + ",\"ms\":" + num(std::round(ms * 100) / 100) + ",\"launches\":" + std::to_string(actor::stats().launches.load() - l0) +
                      ",\"messages\":" + std::to_string(actor::stats().sent.load() - m0) + "}");
  };
  size_t nconf = 0, nviol = 0, reached = 0, walks = 0, ncyc = 0, flagged = 0;
  timed("ingest / parse", [&] { ingest_batch(kb, batch); });
  timed("conflict scan", [&] { nconf = conflicts(kb).size(); });
  timed("guardrail walk", [&] { const Guards& g = qualified(kb); for (auto& f : kb.facts) if (f.current && !qualify(g, f).reasons.empty()) flagged++; });
  timed("rule check", [&] { nviol = rule_violations(kb).size(); });
  timed("audit", [&] { audit(kb, "", "", ""); });
  timed("multi-hop walk", [&] { for (int e = 0; e + 10 < ents; e += 11) { reached += traverse(kb, syllable_name(e), "depends_on", "out", 10).size(); walks++; } ncyc = dep_cycles(kb).size(); });
  int facts = 0, edges = 0;
  for (auto& f : kb.facts) facts += f.current;
  for (auto& e : kb.edges) edges += e.current;
  std::set<std::string> names;
  for (auto& kv : kb.canon) names.insert(kv.second);
  return "{\"entities\":" + std::to_string(names.size()) + ",\"statements\":" + std::to_string(facts) + ",\"relations\":" + std::to_string(edges) +
         ",\"sources\":" + std::to_string(nsrc) + ",\"conflicts\":" + std::to_string(nconf) + ",\"rule_violations\":" + std::to_string(nviol) +
         ",\"guarded_statements\":" + std::to_string(flagged) + ",\"walks\":" + std::to_string(walks) + ",\"reached\":" + std::to_string(reached) +
         ",\"cycles\":" + std::to_string(ncyc) + ",\"build\":" + q(build_mode()) + ",\"simd\":" + q(simd_mode()) + ",\"workers\":" + std::to_string(actor::workers()) +
         ",\"total_ms\":" + num(std::round(total * 100) / 100) + ",\"kernels\":" + arr(kernels) + "}";
}

// Deterministic synthetic workload: n-node dependency graph plus facts across two sources; runs it with the caller alone and with
// the actor pool, checks both give byte-identical results and reports timings and runtime counters.
std::string bench(int n) {
  if (n < 100) n = 100;
  if (n > 200000) n = 200000;
  KB kb;
  int nf = std::min(n / 10, 2000);
  for (int i = 0; i < n; i++) {
    Edge e; e.id = "e" + std::to_string(i); e.subj = "N" + std::to_string(i); e.pred = "depends_on"; e.obj = "N" + std::to_string((i + 1) % n); e.source = "bench"; kb.edges.push_back(e);
    Edge f = e; f.id = "x" + std::to_string(i); f.obj = "N" + std::to_string((i * 7 + 3) % n); kb.edges.push_back(f);
  }
  for (int i = 0; i < nf; i++) {
    Fact f; f.id = "f" + std::to_string(i); f.kind = "claim"; f.status = "asserted"; f.conf = 0.9; f.source = i % 2 ? "B" : "A"; f.time = 1;
    f.valid_from = "2024-01-01"; f.ents = {"E" + std::to_string(i % 39)};
    f.text = std::string("E") + std::to_string(i % 39) + (i % 3 ? " listens on port " : " does not listen on port ") + std::to_string(8000 + i % 5);
    kb.facts.push_back(f);
  }
  uint64_t launches[2] = {}, chunks[2] = {};
  int mode = 0;
  auto sig = [&](std::string& s, double& ms, uint64_t& msgs, uint64_t& retries, uint64_t& spins, uint64_t& helped) {
    auto& st = actor::stats();
    uint64_t m0 = st.sent, r0 = st.cas_retries, s0 = st.spins, h0 = st.helped, l0 = st.launches, c0 = st.chunks;
    changed(kb);
    for (auto& f : kb.facts) f.sk_ok = f.feat != nullptr;  // both modes start cold
    auto t0 = std::chrono::steady_clock::now();
    size_t nc = conflicts(kb).size();
    auto reach = traverse(kb, "N0", "depends_on", "out", 1000000);
    uint64_t h = 1469598103934665603ULL;
    for (auto& r : reach) { for (char c : r.entity) h = (h ^ (unsigned char)c) * 1099511628211ULL; h = (h ^ (uint64_t)r.depth) * 1099511628211ULL; }
    ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    msgs = st.sent - m0; retries = st.cas_retries - r0; spins = st.spins - s0; helped = st.helped - h0;
    launches[mode] = st.launches - l0; chunks[mode] = st.chunks - c0; mode++;
    s = std::to_string(nc) + ":" + std::to_string(reach.size()) + ":" + std::to_string(h);
  };
  std::string s1, s2; double t1, t2; uint64_t m1, r1, p1, h1, m2, r2, p2, h2;
  actor::wake();
  actor::inline_only() = true;
  sig(s1, t1, m1, r1, p1, h1);
  actor::inline_only() = false;
  sig(s2, t2, m2, r2, p2, h2);
  auto run = [&](const char* name, int k, double ms, uint64_t m, uint64_t r, uint64_t sp, uint64_t h) {
    return std::string("{\"mode\":\"") + name + "\",\"ms\":" + num(ms) + ",\"launches\":" + std::to_string(launches[k]) + ",\"chunks\":" + std::to_string(chunks[k]) +
           ",\"messages\":" + std::to_string(m) + ",\"cas_retries\":" + std::to_string(r) + ",\"spins\":" + std::to_string(sp) + ",\"helped\":" + std::to_string(h) + "}";
  };
  return "{\"nodes\":" + std::to_string(n) + ",\"facts\":" + std::to_string(nf) + ",\"workers\":" + std::to_string(actor::workers()) + ",\"identical\":" + (s1 == s2 ? "true" : "false") +
         ",\"signature\":" + q(s1) + ",\"runs\":" + arr({run("caller only", 0, t1, m1, r1, p1, h1), run("actor pool", 1, t2, m2, r2, p2, h2)}) + "}";
}

// The demo sources and the golden set (golden.cpp, included after this file).
std::string demo_json();
// Synaptic programs (src/synaptic.cpp) and the QPU simulator (src/qpu.cpp), included after this file.
std::string synprog_op(const std::string& op, const std::string& arg);  // src/synaptic.cpp
std::string qpu_op(const std::string& op, const std::string& arg);
std::string golden_json(const std::string& only);
std::string golden_store_json(const std::string& only);  // src/sketch.cpp
std::string presets_json();
std::string syn_op(KB& kb, const std::string& op, const std::string& arg);  // src/synlang.cpp: syn.compile, syn.check
bool preset_source(const std::string& id, std::string& ref, std::string& text);

// The engine mode (src/engine.cpp, included after this file): a session runs the reasoning ops in Classical, QPU Space or Parity.
std::string engine_op(const std::string& op, const std::string& arg);
std::string engine_route(const std::string& op, const std::string& arg, bool& routed);
bool engine_routes(const std::string& op);

std::string reason_impl(std::string op, const std::string& arg);
// Whether reason_digest writes op's answer in pieces: audit and select, on the main knowledge outside an engine session.
bool digest_streams(const std::string& op) { return (op == "audit" || op == "select" || op == "supersessions") && !engine_routes(op); }
// The FNV-1a 64 of reason_impl(op, arg)'s answer. An op that writes itself in pieces (digest_streams) is hashed as it is
// written, never held whole; its rows also go to `rows`, one at a time: select's statements, supersessions' hard list.
uint64_t reason_digest(const std::string& op, const std::string& arg, const JOut& rows = JOut()) {
  uint64_t h = 1469598103934665603ULL;
  auto add = [&](const std::string& x) { for (unsigned char c : x) { h ^= c; h *= 1099511628211ULL; } };
  if (op == "audit" && digest_streams(op)) {
    auto v = split(arg, 99);
    v.resize(std::max<size_t>(v.size(), 3));
    audit_out(g_kb, v[0], v[1], v[2], add);
  } else if (op == "select" && digest_streams(op)) select_out(g_kb, arg, add, rows);
  else if (op == "supersessions" && digest_streams(op)) {
    auto v = split(arg, 99);
    v.resize(std::max<size_t>(v.size(), 2));
    supersessions_out(g_kb, v[0], v[1], add, rows);
  } else add(reason_impl(op, arg));
  return h;
}
// A store that holds a window of its knowledge gives an entity question the knowledge it needs (store_focus in src/store.cpp),
// and says where that came from (the answer's "reach"). Unset: the reasoner answers from what it holds.
KB* (*g_focus)(const std::string& question) = nullptr;
std::string (*g_focus_reach)() = nullptr;
std::string reason_impl(std::string op, const std::string& arg) {
  if (!g_on) {
    bool routed = false;
    std::string r = engine_route(op, arg, routed);
    if (routed) return r;
  }
  if (!g_on && op.rfind("engine", 0) == 0 && (op.size() == 6 || op[6] == '.')) return engine_op(op, arg);
  KB* kb = g_on ? g_on : &g_kb;
  if (op.rfind("syn.", 0) == 0) return syn_op(*kb, op, arg);  // .syn programs compiled and checked (src/synlang.cpp)
  if (!g_on && op.rfind("fork.", 0) == 0) {
    if (!g_has_fork) return "{\"error\":\"no fork\"}";
    kb = &g_fork; op = op.substr(5);
    // These always act on the main store and the fork as a pair; under "fork." they would silently change the main store.
    if (op == "reset" || op == "fork" || op == "violations" || op == "merge") return "{\"error\":\"not a fork op\"}";
  }
  auto A = [&](size_t n, size_t limit = 99) { auto v = split(arg, limit); v.resize(std::max(v.size(), n)); return v; };

  if (op == "reset") { g_kb = KB(); g_has_fork = false; g_focus = nullptr; g_focus_reach = nullptr; return "{\"ok\":true}"; }
  if (op == "demo") return demo_json();
  if (op == "golden") return golden_json(arg);
  if (op == "golden.store") return golden_store_json(arg);
  if (op == "contexts") return contexts_json(*kb);
  if (op == "workspace") {  // arg: the workspace audit, query, select and ask look at ("*" all); "" just reports
    if (!arg.empty()) kb->active_ws = arg;
    std::map<std::string, std::array<int, 3>> n;  // sources, statements, relations
    n["main"];
    for (auto& kv : kb->src_ctx) n[ws_of(*kb, kv.second)][0]++;
    for (auto& f : kb->facts) if (f.current) n[ws_of(*kb, f.ctx)][1]++;
    for (auto& e : kb->edges) if (e.current) n[ws_of(*kb, e.ctx)][2]++;
    std::vector<std::string> o;
    for (auto& [w, c] : n) o.push_back("{\"name\":" + q(w) + ",\"sources\":" + std::to_string(c[0]) + ",\"statements\":" + std::to_string(c[1]) + ",\"relations\":" + std::to_string(c[2]) + "}");
    return "{\"active\":" + q(kb->active_ws) + ",\"workspaces\":" + arr(o) + "}";
  }
  if (op == "alias") { auto v = split(arg, 99); add_alias(*kb, v[0], std::vector<std::string>(v.begin() + 1, v.end())); return "{\"ok\":true}"; }
  if (op == "add" || op == "ingest") {
    // add: commit \t time \t record-json     ingest: ref \t commit \t time \t raw-text (analyzed here, then added)
    auto v = A(op == "add" ? 3 : 4, op == "add" ? 3 : 4);
    std::string rec;
    { Timer t("ingest.analyze"); rec = op == "add" ? v[2] : analyzed_for(*kb, v[3], v[0]); }
    Timer t("ingest.add");
    Parser p(rec);
    J j = p.all();
    if (j.t != 'o' || !p.ok) return "{\"error\":\"bad record\"}";
    add_record(*kb, j, v[op == "add" ? 0 : 1], atol(v[op == "add" ? 1 : 2].c_str()));
    return "{\"facts\":" + std::to_string(kb->facts.size()) + "}";
  }
  if (op == "ingest_batch") return ingest_batch(*kb, arg);
  if (op.rfind("synprog.", 0) == 0) return synprog_op(op, arg);
  if (op.rfind("qpu.", 0) == 0) return qpu_op(op, arg);
  if (op == "perf") return perf_json();
  if (op == "bench") return bench(atoi(arg.c_str()));
  if (op == "stress") return stress(arg);  // entities (1000): the scale preset, in a store of its own
  if (op == "version")  // the release and the formats this build reads and writes
    return std::string("{\"release\":\"") + kReleaseVersion + "\",\"analyzer\":\"" + kAnalyzerVersion + "\",\"schema\":\"" + kSchemaVersion + "\",\"synprog\":" + std::to_string(kSynprogVersion) + ",\"program\":" + std::to_string(kProgramFormat) + "}";
  if (op == "stats") {
    std::set<std::string> names;
    for (auto& kv : kb->canon) if (in_ws(*kb, ctx_of(*kb, kv.second))) names.insert(kv.second);  // the active workspace's entities
    int cur = 0;
    for (auto& f : kb->facts) cur += f.current;
    return "{\"facts\":" + std::to_string(kb->facts.size()) + ",\"current\":" + std::to_string(cur) + ",\"edges\":" + std::to_string(kb->edges.size()) +
           ",\"sources\":" + std::to_string(kb->vers.size()) + ",\"entities\":" + strs(std::vector<std::string>(names.begin(), names.end())) + "}";
  }
  if (op == "query") {
    auto v = A(7);
    QueryArgs a{v[0], v[1], v[2], v[3], v[4], v[5], v[6] == "1" || v[6] == "true"};
    auto s = query(*kb, a);
    return "{\"facts\":" + js_all(s.facts) + ",\"edges\":" + js_all(s.edges) + "}";
  }
  if (op == "entity") {
    std::string e = lookup(*kb, arg);
    QueryArgs a; a.entity = e;
    auto s = query(*kb, a);
    std::vector<const Fact*> cl, de, ca;
    std::set<std::string> srcs;
    std::vector<std::string> aliases;
    for (auto f : s.facts) { (f->kind == "claim" ? cl : f->kind == "decision" ? de : ca).push_back(f); srcs.insert(f->source); }
    for (auto x : s.edges) srcs.insert(x->source);
    for (auto& kv : kb->canon) if (kv.second == e) aliases.push_back(kv.first.substr(kv.first.find('\x1f') + 1));
    auto ty = kb->types.find(e);
    auto vs = kb->versions.find(e);
    return "{\"entity\":" + q(e) + ",\"id\":" + q(canon_id(e)) + ",\"type\":" + q(ty == kb->types.end() ? "unknown" : ty->second) +
           ",\"versions\":" + strs(vs == kb->versions.end() ? std::vector<std::string>() : vs->second) + ",\"aliases\":" + strs(aliases) + ",\"sources\":" + strs(std::vector<std::string>(srcs.begin(), srcs.end())) + ",\"claims\":" + js_all(cl) +
           ",\"decisions\":" + js_all(de) + ",\"caveats\":" + js_all(ca) + ",\"relationships\":" + js_all(s.edges) + "}";
  }
  if (op == "history") return history(*kb, arg);
  if (op == "commits") {  // the commits that added versions, in the order they were added, each with the sources it changed
    std::vector<std::tuple<long, std::string, long, std::string>> vs;
    for (auto& kv : kb->vers) for (auto& v : kv.second) vs.emplace_back(v.seq, v.commit, v.time, kv.first);
    std::sort(vs.begin(), vs.end());
    std::vector<std::string> out, refs;
    for (size_t i = 0; i < vs.size(); i++) {
      refs.push_back(std::get<3>(vs[i]));
      if (i + 1 < vs.size() && std::get<1>(vs[i + 1]) == std::get<1>(vs[i])) continue;
      out.push_back("{\"commit\":" + q(std::get<1>(vs[i])) + ",\"time\":" + num((double)std::get<2>(vs[i])) + ",\"sources\":" + strs(refs) + "}");
      refs.clear();
    }
    return arr(out);
  }
  if (op == "diff") { auto v = A(2); return kb_diff(*kb, v[0], v[1]); }  // from commit ("" = empty), to commit ("" or "now" = current)
  if (op == "semdiff") { auto v = A(2, 2); return semdiff(v[0], v[1]); }  // old record JSON, new record JSON
  if (op == "introduced") {
    auto v = A(2);
    auto it = kb->vers.find(v[0]);
    if (it != kb->vers.end())
      for (auto& ver : it->second) for (auto& i : ver.items) if (item_id(*kb, i) == v[1]) return "{\"commit\":" + q(ver.commit) + ",\"time\":" + num((double)ver.time) + "}";
    return "null";
  }
  if (op == "supersessions") { auto v = A(2); return supersessions_json(*kb, v[0], v[1]); }  // args: stale_after_days, as_of (date)
  if (op == "caveats") {
    std::string e = lookup(*kb, arg);
    std::vector<const Fact*> cv;
    std::vector<const Edge*> cs;
    for (auto& f : kb->facts) if (f.current && f.kind == "caveat" && has_ent(f, e)) cv.push_back(&f);
    for (auto& x : kb->edges) if (constraint_pred(x.pred) && x.obj == e && walkable(*kb, x)) cs.push_back(&x);  // what limits e
    return "{\"caveats\":" + js_all(cv) + ",\"constraints\":" + js_all(cs) + "}";
  }
  if (op == "qualify") {
    const Fact* f = current_fact(*kb, arg);
    return f ? js(qualify(guards(*kb), *f)) : "null";
  }
  if (op == "conflicts") {
    std::vector<std::string> o;
    for (auto& c : conflicts(*kb)) if (in_ws(*kb, c.a ? c.a->ctx.str() : c.edge->ctx)) o.push_back(js(c));  // the active workspace's, as in audit
    return arr(o);
  }
  if (op == "conflicts.history") return conflict_history(*kb, arg);  // optional entity
  if (op == "rule_violations") return rule_violations_json(*kb, arg);  // optional entity
  if (op == "rule.templates") return rule_templates_json();
  if (op == "rule.build") return rule_build_json(*kb, arg);  // JSON fields, see rule_build_json
  if (op == "impact.invalidate") { auto v = A(2); return invalidate(*kb, v[0], v[1]); }  // entity name, or a relation's statement id with "relation"
  if (op == "traverse" || op == "impact" || op == "traverse.compact" || op == "impact.compact") {  // .compact: see reach_compact
    // traverse: entity, predicates, direction, max_hops     impact: entity, max_hops, predicates (default depends_on,constrains,blocks)
    auto v = A(4);
    bool imp = op.rfind("impact", 0) == 0, compact = op.size() > 8 && op.compare(op.size() - 8, 8, ".compact") == 0;
    int d = atoi((imp ? v[1] : v[3]).c_str());
    auto r = imp ? traverse(*kb, v[0], v[2].empty() ? kImpactPreds : v[2], "affected", d > 0 ? d : 5) : traverse(*kb, v[0], v[1], v[2].empty() ? "out" : v[2], d > 0 ? d : 3);
    return compact ? reach_compact(r) : reach_json(r);
  }
  if (op == "impact.report") {  // entity, max_hops (5), predicates (impact's), direction (affected), min_strength (0)
    auto v = A(5);
    int d = atoi(v[1].c_str());
    return impact_report(*kb, v[0], d > 0 ? d : 5, v[2].empty() ? kImpactPreds : v[2], v[3].empty() ? "affected" : v[3], v[4].empty() ? 0 : atof(v[4].c_str()));
  }
  if (op == "budgets") return budgets_json(*kb, arg);      // optional entity: each budget, kept, broken or at risk (headroom, tail)
  if (op == "tradeoffs") return tradeoffs_json(*kb, arg);  // optional entity (and what it depends on): optimizations and how they interact
  if (op == "caches") return caches_json(*kb, arg);        // optional entity: reused state, hit or miss, and what invalidated it
  if (op == "graph") { auto v = A(2); return graph_json(*kb, v[0], v[1]); }  // entity, hops (2; 1-4)
  if (op == "loops") return loops_json(*kb);               // dependency cycles and adaptation loops, classified
  if (op == "ask") {
    if (g_focus && kb == &g_kb)
      if (KB* f = g_focus(arg)) {
        std::string a = ask(*f, arg);
        if (g_focus_reach && !a.empty() && a.back() == '}') a.insert(a.size() - 1, ",\"reach\":" + g_focus_reach());
        return a;
      }
    return ask(*kb, arg);
  }
  if (op == "rule_check") return rule_check(*kb, arg);  // a statement: which rules it would break or keep (the store is not touched)
  if (op == "explain") return explain(*kb, arg);  // a current statement's id: its effective confidence, proved
  if (op == "select") return select(*kb, arg);    // one JSON filter object (see select)
  if (op == "audit") { auto v = A(3); return audit(*kb, v[0], v[1], v[2]); }  // as_of (date), low confidence (0.5), stale_after_days (365)
  if (op == "fork") { g_fork = g_kb; g_has_fork = true; return "{\"ok\":true}"; }
  if (op == "violations") return g_has_fork ? violations(g_kb, g_fork) : "[]";
  if (op == "violations.resolved") return g_has_fork ? arr(preview(g_kb, g_fork).resolved) : "[]";
  if (op == "presets") return presets_json();
  if (op == "counterfactual") {
    // A hypothesis tried and dropped: "<ref>\t<text>" (or "preset:<id>") is stored on a fork of the main store, which reports
    // what merging it would introduce and resolve; the fork (and any fork the caller had) is then put back as it was.
    auto v = A(2, 2);
    std::string ref = v[0], text = v[1], label;
    if (ref.rfind("preset:", 0) == 0) { label = ref.substr(7); if (!preset_source(label, ref, text)) return "{\"error\":\"unknown preset\",\"preset\":" + q(label) + "}"; }
    if (ref.empty()) return "{\"error\":\"counterfactual takes a source ref and its text\"}";
    KB saved = std::move(g_fork);
    const bool had = g_has_fork;
    g_fork = g_kb; g_has_fork = true;
    long t = 0;
    for (auto& kv : g_fork.vers) for (auto& ver : kv.second) t = std::max(t, ver.time);
    const std::string raw = analyzed_for(g_fork, text, ref);
    Parser p(raw);
    J rec = p.all();
    std::string out;
    if (rec.t != 'o' || !p.ok) out = "{\"error\":\"bad record\"}";
    else {
      add_record(g_fork, rec, "hypothesis", t + 86400);
      const Preview pv = preview(g_kb, g_fork);
      const auto& vs = g_fork.vers[ref];
      std::string change = q("a new source");
      if (vs.size() >= 2) { int na = 0, nr = 0, nm = 0; change = q(version_change(g_fork, ref, vs[vs.size() - 2], vs.back(), na, nr, nm)); }
      out = "{\"source_ref\":" + q(ref) + (label.empty() ? "" : ",\"preset\":" + q(label)) + ",\"mergeable\":" + (pv.introduced.empty() ? "true" : "false") +
            ",\"introduced\":" + arr(pv.introduced) + ",\"resolved\":" + arr(pv.resolved) + ",\"change\":" + change + "}";
    }
    g_fork = std::move(saved); g_has_fork = had;
    return out;
  }
  if (op == "merge") {
    if (!g_has_fork) return "{\"error\":\"no fork\"}";
    std::string v = violations(g_kb, g_fork);
    if (v != "[]") return "{\"merged\":false,\"violations\":" + v + "}";
    g_kb = g_fork; g_has_fork = false;
    return "{\"merged\":true,\"violations\":[]}";
  }
  return "{\"error\":\"unknown op\"}";
}

}  // namespace

extern "C" {
static std::string g_rout;
// Single entry point for the reasoning layer. Returns JSON valid until the next call.
const char* meaning_reason(const char* op, const char* arg) {
  g_rout = reason_impl(op ? op : "", arg ? arg : "");
  return g_rout.c_str();
}
}
