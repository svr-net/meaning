// Meaning pipeline core: inspect -> normalize -> extract -> JSON records with provenance.
// Build to WebAssembly with build.sh (emcc); build natively with `g++ -DMEANING_MAIN` for tests.
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "actor.cpp"

namespace {

// Recorded in every record (source.analyzer) and commit, so records from an older analyzer can be told apart and re-analysed
// from their stored sources. Bump it whenever analyzer output changes: tests/analyzer_test.cpp pins the output to this version.
constexpr const char* kAnalyzerVersion = "11";
// The release (semantic versioning): shown on the page, by `meaning-cli --version` and in the README. Bump it with a release.
constexpr const char* kReleaseVersion = "3.9.0";
// The synaptic program format (.synprog, src/synaptic.cpp): the version byte of its header and of its JSON envelope.
constexpr int kSynprogVersion = 7;  // 7: a statement whose text is its term's canonical sentence keeps its term, and the tables frame leaves out the wording token and features it gives back; 6: the tables frames as typed columns (each statement's id, span and confidence its witness's); 5: each segment's statement tables in a frame of their own (a reader loads the circuits without them); 4: sources headed by registers (the source's SHA-1, bytes and lines; no record id); 3: the codec in the header (single-witness records, frames, rebuilt derived ops, interned tables); 1 to 3 are still read (synaptic-compact: a lossless-full program, which kept the text, is refused)
// The meaning program (src/sketch.cpp): the version byte of the .synprog files the store holds, one per branch.
constexpr int kProgramFormat = 13;
// The shape of a record (which fields exist and what they mean), recorded as source.schema_version. Readers use it to tell
// records apart: schema 1 had entity names only; schema 2 adds canonical entities, modality, scope and typed relations; schema 3
// adds polarity (statements and relations), scope client, quantities, actors and standards, and person, team and standard entities.
constexpr const char* kSchemaVersion = "3";

std::string esc(const std::string& s) {
  std::string o;
  for (unsigned char c : s) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
  }
  return o;
}

std::string lower(std::string s) {
  for (auto& c : s) c = (char)tolower((unsigned char)c);
  return s;
}

std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && isspace((unsigned char)s[a])) a++;
  while (b > a && isspace((unsigned char)s[b - 1])) b--;
  return s.substr(a, b - a);
}

bool has(const std::string& hay, const char* needle) { return hay.find(needle) != std::string::npos; }

// `w` at a word start, followed (number = true) or not followed (number = false) by a number: "about 200 ms" is a hedge but
// "a guide about Kubernetes" is not; "may fail" is a hedge but "May 2025" is a date.
bool has_word(const std::string& lo, const char* w, bool number) {
  const size_t n = strlen(w);
  for (size_t p = lo.find(w); p != std::string::npos; p = lo.find(w, p + 1)) {
    if (p > 0 && isalnum((unsigned char)lo[p - 1])) continue;
    const bool num = p + n < lo.size() && (isdigit((unsigned char)lo[p + n]) || lo[p + n] == '$' || lo[p + n] == '~');
    if (num == number) return true;
  }
  return false;
}

// FNV-1a 64 with a non-standard offset basis (the standard 14695981039346656037 minus its last digit). Kept as is: record
// ids and store file names are derived from it.
std::string hash(const std::string& s) {
  uint64_t h = 1469598103934665603ULL;
  for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; }
  static const char kHex[] = "0123456789abcdef";  // as %016llx
  std::string b(16, '0');
  for (int i = 15; i >= 0; i--, h >>= 4) b[i] = kHex[h & 15];
  return b;
}

std::vector<std::string> split_lines(const std::string& t) {
  std::vector<std::string> v;
  std::string cur;
  for (char c : t) {
    if (c == '\n') { v.push_back(cur); cur.clear(); }
    else if (c != '\r') cur += c;
  }
  v.push_back(cur);
  return v;
}

const char* detect_format(const std::string& t) {
  std::string s = trim(t);
  if (s.empty()) return "empty";
  if ((s[0] == '{' || s[0] == '[') && (s.back() == '}' || s.back() == ']')) return "json";
  auto lines = split_lines(s);
  int logs = 0, delim = 0, n = 0;
  size_t cols = 0;
  bool consistent = true;
  for (auto& l : lines) {
    if (trim(l).empty()) continue;
    n++;
    if (isdigit((unsigned char)l[0]) && l.size() > 10 && l[4] == '-' && l[7] == '-') logs++;
    size_t c = 0;
    for (char ch : l) if (ch == ',' || ch == '\t' || ch == '|') c++;
    if (c > 0) { delim++; if (!cols) cols = c; else if (cols != c) consistent = false; }
  }
  if (n > 0 && logs * 2 >= n) return "log";
  if (n > 1 && delim == n && consistent) return "table";
  return "text";
}

bool is_boilerplate(const std::string& l) {
  std::string s = lower(trim(l));
  static const char* k[] = {"skip to content", "cookie", "all rights reserved", "privacy policy",
                            "terms of use", "subscribe", "sign in", "log in", "menu", "share this",
                            "back to top", "click here"};
  if (s.size() > 60) return false;
  for (auto p : k) if (has(s, p)) return true;
  return false;
}

// pos[i]: the byte offset in the source of text[i] (the text is the line with whitespace runs collapsed to one space).
struct Line { std::string text; int no; std::vector<size_t> pos; };

// offset, length: the bytes of the source the sentence was read from (whitespace as written; text has it collapsed).
struct Sentence { std::string text; int line; size_t offset, length; };

// A period that ends an abbreviation, not a sentence: a title ("Mr.", "Dr."), a common short form ("vs.", "Inc.", "Fig.") or
// dotted initials ("U.S.", "Ph.D.", "e.g."). `dot` is the period's index in `t`.
bool abbreviation(const std::string& t, size_t dot) {
  size_t a = dot;
  while (a > 0 && !isspace((unsigned char)t[a - 1]) && t[a - 1] != '(' && t[a - 1] != '"') a--;
  const std::string w = t.substr(a, dot - a);
  if (w.empty()) return false;
  // (Not "ms", "no" or a lone capital: "200 ms.", "the answer is no." and "Plan B." end sentences more often than not.)
  static actor::Lazy<const std::set<std::string>> k_;
  const std::set<std::string>& k = k_([] { return std::set<std::string>{"mr", "mrs", "dr", "prof", "st", "jr", "sr", "mt", "gen", "col", "sgt", "capt", "rev",
                                          "hon", "vs", "approx", "fig", "inc", "ltd", "corp", "dept", "vol", "cf"}; });
  std::string lw;
  for (char c : w) lw += (char)tolower((unsigned char)c);
  if (k.count(lw)) return true;
  // Dotted initials: segments of one or two letters, at least one dot inside.
  if (w.find('.') == std::string::npos) return false;
  size_t seg = 0;
  for (char c : w) {
    if (c == '.') { if (seg == 0) return false; seg = 0; continue; }
    if (!isalpha((unsigned char)c) || ++seg > 2) return false;
  }
  return seg > 0;
}

// Whitespace before the text: a sentence starts where its trimmed text does.
size_t lead(const std::string& s) { size_t a = 0; while (a < s.size() && isspace((unsigned char)s[a])) a++; return a; }

Sentence span(const Line& l, const std::string& t, size_t a) {  // t = l.text[a, a + t.size())
  return {t, l.no, l.pos[a], l.pos[a + t.size() - 1] + 1 - l.pos[a]};
}

std::vector<Sentence> sentences(const std::vector<Line>& lines) {
  std::vector<Sentence> out;
  for (auto& l : lines) {
    std::string cur;
    size_t start = 0;
    int depth = 0;  // open parentheses that close later on the line: a sentence does not end inside one ("(see Fig. 2. It ...)")
    for (size_t i = 0; i < l.text.size(); i++) {
      cur += l.text[i];
      if (l.text[i] == '(' && l.text.find(')', i) != std::string::npos) depth++;
      else if (l.text[i] == ')' && depth > 0) depth--;
      bool end = depth == 0 && (l.text[i] == '.' || l.text[i] == '!' || l.text[i] == '?' || l.text[i] == ';');
      if (end && i + 1 < l.text.size() && !isspace((unsigned char)l.text[i + 1])) end = false;
      if (end && l.text[i] == '.' && i > 0 && isdigit((unsigned char)l.text[i - 1]) && i + 1 < l.text.size() &&
          isdigit((unsigned char)l.text[i + 1])) end = false;
      if (end && l.text[i] == '.' && abbreviation(l.text, i)) end = false;
      if (end) {
        std::string t = trim(cur);
        if (t.size() > 3) out.push_back(span(l, t, start + lead(cur)));
        cur.clear();
        start = i + 1;
      }
    }
    std::string t = trim(cur);
    if (t.size() > 3) out.push_back(span(l, t, start + lead(cur)));
  }
  return out;
}

// Capitalized only because they start a sentence or clause: never the start of an entity name ("The API" -> "API").
bool function_word(const std::string& w) {
  static actor::Lazy<const std::set<std::string>> k_;
  const std::set<std::string>& k = k_([] { return std::set<std::string>{"a", "an", "the", "this", "that", "these", "those", "it", "its", "we", "our", "us",
                                          "they", "their", "he", "she", "his", "her", "i", "you", "your", "however", "also",
                                          "but", "and", "or", "if", "when", "while", "then", "so", "thus", "there", "here",
                                          // prepositions, wh-words and quantifiers that open a sentence ("For more...", "In 2020...")
                                          "for", "in", "on", "at", "of", "to", "from", "with", "by", "as", "after", "before", "since",
                                          "during", "although", "because", "what", "why", "how", "which", "who", "where", "each",
                                          "every", "all", "some", "many", "most", "no", "not", "yes", "my", "me", "him", "them",
                                          "please", "do", "does", "did",
                                          // auxiliaries that open a question ("Is Redis Cache the bottleneck?")
                                          "is", "are", "was", "were", "can", "could", "should", "would", "has", "have", "had", "must", "shall"}; });
  size_t ap = std::min(w.find('\''), w.find("\xE2\x80\x99"));  // a contraction of one: "I'll", "It’s", "We've"
  return k.count(lower(w.substr(0, ap))) > 0;
}

// ---- entities: mentions, canonical ids and types ----
// A mention is a name as written in one sentence. Its canonical id ignores case, separators and abbreviations ("Checkout Svc",
// "checkout-service" and "checkout_service" are all checkout-service) and version tokens ("Checkout Service v2.4"); the version
// is kept separately. A name without a type word ("v2.4 checkout") is linked to the one typed entity with the same base
// ("checkout" -> checkout-service) when there is exactly one, in the record here and across records in the reasoner.
struct Mention { std::string name, text, version; bool initial = false; std::string id, base; };  // initial: one word, first in its sentence; id, base: canon_id/canon_base of name, when the analyzer fills them in

bool is_version(const std::string& w) {  // v2, v2.4, v10.1.3 (a bare 2.4 is a number, not a version)
  if (w.size() < 2 || (w[0] != 'v' && w[0] != 'V') || !isdigit((unsigned char)w[1])) return false;
  for (size_t i = 1; i < w.size(); i++) if (!isdigit((unsigned char)w[i]) && w[i] != '.') return false;
  return w.back() != '.';
}

// The word that names an entity's kind, normalized: the last word of a name ("Ledger DB" -> datastore).
const char* type_of_head(const std::string& head) {
  static const std::pair<const char*, const char*> k[] = {
      {"service", "service"},   {"svc", "service"},       {"srv", "service"},        {"gateway", "service"},  {"server", "service"},
      {"router", "service"},    {"proxy", "service"},     {"balancer", "service"},   {"function", "service"}, {"lambda", "service"},
      {"api", "api"},           {"endpoint", "api"},      {"database", "datastore"}, {"db", "datastore"},     {"store", "datastore"},
      {"datastore", "datastore"}, {"warehouse", "datastore"}, {"index", "datastore"}, {"bucket", "datastore"}, {"table", "datastore"},
      {"cache", "cache"},       {"queue", "queue"},       {"topic", "queue"},        {"stream", "queue"},     {"bus", "queue"},
      {"job", "job"},           {"worker", "job"},        {"cron", "job"},           {"pipeline", "job"},     {"batch", "job"},
      {"app", "application"},   {"application", "application"}, {"tool", "application"}, {"dashboard", "application"}, {"portal", "application"},
      {"team", "team"},         {"squad", "team"},        {"group", "team"},         {"policy", "policy"},    {"rule", "policy"},
      {"cluster", "infrastructure"}, {"region", "infrastructure"}, {"network", "infrastructure"}, {"platform", "system"}, {"system", "system"},
      {"model", "model"},       {"flow", "process"},      {"process", "process"},    {"library", "library"},  {"sdk", "library"},
      {"university", "organization"}, {"institute", "organization"}, {"college", "organization"}, {"hospital", "organization"},
      {"agency", "organization"}, {"ministry", "organization"}, {"committee", "organization"}, {"council", "organization"},
      {"foundation", "organization"}, {"association", "organization"}, {"company", "organization"}, {"inc", "organization"},
      {"corp", "organization"}};
  for (auto& p : k) if (head == p.first) return p.second;
  return "";
}

std::string expand_abbr(const std::string& w) {  // the same expansions the reasoner's name normalization uses
  if (w == "svc" || w == "srv") return "service";
  if (w == "db") return "database";
  if (w == "config" || w == "cfg") return "configuration";
  return w;
}

// Lower-case words of a name, abbreviations expanded, versions dropped. Words are letters and digits (any non-ASCII letter
// included); everything else separates them, except a dot between two of them ("amazon.com", "3.0") and an apostrophe, which
// joins ("O'Brien" -> obrien) unless it makes a possessive, which is dropped ("Austen's" -> austen). Dotted initials lose
// their dots ("U.S." -> us). So an id is words joined by "-", each word letters and digits, possibly dotted.
std::vector<std::string> name_words(const std::string& name) {
  std::vector<std::string> out;
  std::string cur;
  auto word_char = [&](size_t i) {
    if (i >= name.size()) return false;
    const unsigned char c = (unsigned char)name[i];  // a letter or digit, or the lead byte of a non-ASCII character that is not punctuation
    return isalnum(c) || (c >= 0xC3 && !(c == 0xE2 && i + 1 < name.size() && (unsigned char)name[i + 1] < 0x82));
  };
  auto flush = [&]() {
    if (!cur.empty() && cur.back() == '.') cur.pop_back();
    bool initials = cur.size() >= 3;  // "u.s", "m.d": single letters between dots
    for (size_t i = 0; i < cur.size() && initials; i++) initials = (i % 2 == 0) ? isalpha((unsigned char)cur[i]) != 0 : cur[i] == '.';
    if (initials) cur.erase(std::remove(cur.begin(), cur.end(), '.'), cur.end());
    if (!cur.empty() && !is_version(cur)) out.push_back(expand_abbr(cur));
    cur.clear();
  };
  for (size_t i = 0; i < name.size(); i++) {
    const unsigned char c = (unsigned char)name[i];
    const bool curly = c == 0xE2 && i + 2 < name.size() && (unsigned char)name[i + 1] == 0x80 && (unsigned char)name[i + 2] == 0x99;
    if (c == '\'' || curly) {  // apostrophe: possessive 's dropped, otherwise joins
      const size_t n = i + (curly ? 3 : 1);
      if (n < name.size() && (name[n] == 's' || name[n] == 'S') && !word_char(n + 1)) { flush(); i = n; continue; }
      i = n - 1;
      continue;
    }
    if (c == '.' && !cur.empty() && word_char(i + 1)) { cur += '.'; continue; }
    if (c == 0xE2 && i + 2 < name.size() && (unsigned char)name[i + 1] < 0x82) { flush(); i += 2; continue; }  // U+2000-U+207F punctuation
    if (c == 0xC2 && i + 1 < name.size()) { flush(); i += 1; continue; }  // U+0080-U+00BF: no-break space, quotes, symbols
    if (c < 0x80 && !isalnum(c)) { flush(); continue; }
    cur += (char)tolower(c);
  }
  flush();
  return out;
}
std::string join(const std::vector<std::string>& v, const char* sep, size_t from = 0, size_t to = std::string::npos) {
  std::string o;
  for (size_t i = from; i < v.size() && i < to; i++) { if (i > from) o += sep; o += v[i]; }
  return o;
}
std::string canon_id(const std::string& name) { return join(name_words(name), "-"); }
// The type word ends the name ("Ledger DB"), except a team word or an honorific that starts it ("Team Beta", "Dr. Lee").
std::string entity_type(const std::string& name) {
  auto w = name_words(name);
  if (w.empty()) return "";
  if (*type_of_head(w.back())) return type_of_head(w.back());
  if (w.size() > 1 && (w[0] == "team" || w[0] == "squad")) return "team";
  if (w.size() > 1 && (w[0] == "mr" || w[0] == "mrs" || w[0] == "ms" || w[0] == "dr" || w[0] == "prof")) return "person";
  return "";
}
// The id without its type word, used to link "checkout" to checkout-service ("" when the name has no type word).
std::string canon_base(const std::string& name) {
  auto w = name_words(name);
  return w.size() > 1 && *type_of_head(w.back()) ? join(w, "-", 0, w.size() - 1) : "";
}

// snake_case anywhere, or kebab-case naming a typed thing ("checkout-service", "ledger-db"): lower-case identifiers that are
// names. Plain hyphenated words ("read-only", "follow-up", "eu-west-1") are not.
bool is_identifier(const std::string& w) {
  if (w.size() < 4 || !isalpha((unsigned char)w[0])) return false;
  bool under = false, dash = false;
  for (char c : w) {
    if (c == '_') under = true;
    else if (c == '-') dash = true;
    else if (!isalnum((unsigned char)c)) return false;
  }
  if (w.back() == '-' || w.back() == '_') return false;
  if (under) return true;
  if (!dash) return false;
  auto parts = name_words(w);
  return parts.size() >= 2 && *type_of_head(parts.back());
}

int month_of(const std::string& w);
bool is_year(const std::string& w);
// "Q3 2025", "May 2025", "H1": dates are scope (time_window), not entities.
bool time_words(const std::string& name) {
  size_t i = 0;
  bool any = false;
  while (i < name.size()) {
    size_t j = name.find(' ', i);
    if (j == std::string::npos) j = name.size();
    std::string w = lower(name.substr(i, j - i));
    bool t = month_of(w) || is_year(w) || (w.size() == 2 && ((w[0] == 'q' && w[1] >= '1' && w[1] <= '4') || (w[0] == 'h' && (w[1] == '1' || w[1] == '2'))));
    bool day = !w.empty() && w.size() <= 2 && isdigit((unsigned char)w[0]) && any;
    if (!t && !day) return false;
    any = true;
    i = j + 1;
  }
  return any;
}

// What a version is a version of when nothing names it: "the v2 release", "v3 rollout" name no entity.
bool version_noun(const std::string& w) {
  static actor::Lazy<const std::set<std::string>> k_;
  const std::set<std::string>& k = k_([] { return std::set<std::string>{"release", "releases", "version", "versions", "update", "updates", "upgrade", "rollout", "launch",
                                          "build", "builds", "patch", "migration", "deploy", "deployment", "branch", "beta", "alpha", "rc",
                                          "candidate", "draft", "spec", "schema", "format", "protocol", "milestone", "phase", "plan"}; });
  return k.count(lower(w)) > 0;
}

std::vector<Mention> mentions_in(const std::string& s) {
  std::vector<Mention> out;
  std::vector<std::string> ws;  // words with trailing punctuation stripped, and whether each ended a clause
  std::vector<bool> stops, parens;  // parens: the word is followed by a parenthesis
  // Typographic quotes (U+2018/2019/201C/201D) and dashes (U+2013/2014) are three bytes: E2 80 xx.
  auto u3 = [&](const std::string& t, size_t at, std::initializer_list<unsigned char> last) {
    if (at + 3 > t.size() || (unsigned char)t[at] != 0xE2 || (unsigned char)t[at + 1] != 0x80) return false;
    for (unsigned char c : last) if ((unsigned char)t[at + 2] == c) return true;
    return false;
  };
  auto dash = [&](size_t at) { return u3(s, at, {0x93, 0x94}); };
  for (size_t i = 0; i < s.size();) {
    if (isspace((unsigned char)s[i])) { i++; continue; }
    if (dash(i)) { if (!stops.empty()) stops.back() = true; i += 3; continue; }  // "M.D.—identified": a dash ends a name
    size_t j = i;
    while (j < s.size() && !isspace((unsigned char)s[j]) && !dash(j)) j++;
    std::string w = s.substr(i, j - i);
    bool stop = j < s.size() && (s[j - 1] == ',' || (s[j - 1] == '.' && !abbreviation(s, j - 1)) || s[j - 1] == ';' || s[j - 1] == ':');
    for (bool more = true; more;) {
      more = false;
      while (!w.empty() && ispunct((unsigned char)w.back()) && w.back() != ')') { w.pop_back(); more = true; }
      if (w.size() >= 3 && u3(w, w.size() - 3, {0x98, 0x99, 0x9C, 0x9D})) { w.resize(w.size() - 3); more = true; }
    }
    // A possessive ends the name it is on: "Microsoft's System Centre" -> Microsoft, then System Centre.
    for (size_t ap : {(size_t)2, (size_t)4})
      if (w.size() > ap + 1 && (w.back() == 's' || w.back() == 'S') && (ap == 2 ? w[w.size() - 2] == '\'' : u3(w, w.size() - 4, {0x99}))) {
        w.resize(w.size() - ap); stop = true; break;
      }
    for (bool more = true; more;) {
      more = false;
      while (!w.empty() && (w[0] == '`' || w[0] == '"' || w[0] == '(')) {
        if (w[0] == '(' && !stops.empty()) stops.back() = parens.back() = true;  // "Security (Priya)": a parenthesis ends the name before it
        w.erase(0, 1); more = true;
      }
      if (u3(w, 0, {0x98, 0x9C})) { w.erase(0, 3); more = true; }
    }
    // A closing parenthesis with no opening one in the word ends the name: "(Priya)" -> Priya; "f(x)" is kept as written.
    if (!w.empty() && w.back() == ')' && w.find('(') == std::string::npos) {
      while (!w.empty() && (w.back() == ')' || ispunct((unsigned char)w.back()))) w.pop_back();
      stop = true;
    }
    stops.push_back(stop);
    parens.push_back(false);
    ws.push_back(w);
    i = j;
  }
  std::string cur;
  int words = 0;
  bool first = true;  // still on the sentence's first word: a lone capitalized word there followed by ,.; is not an entity
  bool cur_first = false;  // cur started at the sentence's first word
  auto flush = [&]() {
    if (!cur.empty() && !(words == 1 && first) && !time_words(cur)) out.push_back({cur, cur, "", words == 1 && cur_first});
    cur.clear(); words = 0;
  };
  for (size_t k = 0; k < ws.size(); k++) {
    const std::string& w = ws[k];
    if (is_version(w)) {
      if (!cur.empty()) { first = false; out.push_back({cur, cur + " " + w, w}); cur.clear(); words = 0; }  // "Checkout Service v2.4"
      else if (k + 1 < ws.size() && !ws[k + 1].empty() && islower((unsigned char)ws[k + 1][0]) && !function_word(ws[k + 1]) &&
               !version_noun(ws[k + 1]) && (stops[k] == false)) {  // "v2.4 checkout" or "v2.4 checkout service"
        std::string name = ws[k + 1];
        size_t used = 1;
        if (!stops[k + 1] && k + 2 < ws.size() && *type_of_head(expand_abbr(lower(ws[k + 2])))) { name += " " + ws[k + 2]; used = 2; }
        out.push_back({name, w + " " + name, w});
        k += used;
      }
      first = false;
      continue;
    }
    if (is_identifier(w)) { flush(); out.push_back({w, w, ""}); first = false; continue; }
    bool cap = !w.empty() && (isupper((unsigned char)w[0]) || (isdigit((unsigned char)w[0]) && words > 0));
    if (cap && cur.empty() && function_word(w)) cap = false;
    if (cap) {
      if (cur.empty()) cur_first = k == 0; else cur += ' ';
      cur += w; words++;
      if (parens[k]) first = false;  // "Security (Priya) flagged": a name before a parenthesis is a name even first
      if (stops[k]) flush();
    }
    else flush();
    first = false;
  }
  flush();
  return out;
}

// ---- relations: typed triples with direction and strength ----
// Predicates are standardized: depends_on, blocks, mitigates, supersedes, constrains, contradicts, measures, plus part_of, uses,
// owns and calls. A passive verb ("is blocked by") gives the same triple with its ends swapped: the triple always reads
// subject -> object, and `direction` says whether the text did (forward) or not (reverse).
struct Rel { const char* verb; const char* pred; bool passive; };
const Rel RELS[] = {
    {" is depended on by ", "depends_on", true}, {" is required by ", "depends_on", true}, {" is needed by ", "depends_on", true},
    {" is superseded by ", "supersedes", true},  {" is replaced by ", "supersedes", true},  {" is deprecated by ", "supersedes", true},
    {" is blocked by ", "blocks", true},         {" is mitigated by ", "mitigates", true},  {" is constrained by ", "constrains", true},
    {" is limited by ", "constrains", true},     {" is governed by ", "constrains", true},  {" is measured by ", "measures", true},
    {" is monitored by ", "measures", true},     {" is used by ", "uses", true},            {" is owned by ", "owns", true},
    {" is called by ", "calls", true},           {" is contradicted by ", "contradicts", true},
    {" depends on ", "depends_on", false},       {" relies on ", "depends_on", false},      {" requires ", "depends_on", false},
    {" depend on ", "depends_on", false},        {" rely on ", "depends_on", false},
    {" supersedes ", "supersedes", false},       {" replaces ", "supersedes", false},       {" deprecated ", "supersedes", false},
    {" deprecates ", "supersedes", false},       {" is part of ", "part_of", false},        {" uses ", "uses", false},
    {" owns ", "owns", false},                   {" calls ", "calls", false},               {" blocks ", "blocks", false},
    {" mitigates ", "mitigates", false},         {" constrains ", "constrains", false},     {" limits ", "constrains", false},
    {" governs ", "constrains", false},          {" contradicts ", "contradicts", false},   {" conflicts with ", "contradicts", false},
    {" measures ", "measures", false},           {" monitors ", "measures", false},
    // Inference serving: cached or derived state, optimization interactions, adaptation loops.
    {" reuses state from ", "reuses_state_from", false}, {" reuses cached state from ", "reuses_state_from", false},
    {" reuses the kv cache of ", "reuses_state_from", false}, {" reuses the prefix cache of ", "reuses_state_from", false},
    {" reuses kv cache from ", "reuses_state_from", false}, {" reuses prefix cache from ", "reuses_state_from", false},
    {" reuses the cache of ", "reuses_state_from", false}, {" reuses cache entries from ", "reuses_state_from", false},
    {" serves cached results from ", "reuses_state_from", false}, {" caches the outputs of ", "reuses_state_from", false},
    {" invalidates the cache of ", "invalidates_cache_of", false}, {" invalidates the kv cache of ", "invalidates_cache_of", false},
    {" invalidates the prefix cache of ", "invalidates_cache_of", false}, {" invalidates cached state of ", "invalidates_cache_of", false},
    {" invalidates the cached state of ", "invalidates_cache_of", false}, {" flushes the cache of ", "invalidates_cache_of", false},
    {" feeds ", "feeds", false},                 {" feed ", "feeds", false},               {" feeds into ", "feeds", false},
    {" feed into ", "feeds", false},             {" retrains ", "feeds", false},           {" fine-tunes ", "feeds", false},
    {" is retrained on ", "feeds", true},        {" is fine-tuned on ", "feeds", true},    {" is trained on ", "feeds", true}};

// Verbs in the form that follows a negation ("does not use", "isn't owned by", "is not part of"): matched only when negated.
const Rel NEG_RELS[] = {
    {" use ", "uses", false},           {" call ", "calls", false},           {" own ", "owns", false},             {" block ", "blocks", false},
    {" mitigate ", "mitigates", false}, {" constrain ", "constrains", false}, {" limit ", "constrains", false},     {" govern ", "constrains", false},
    {" contradict ", "contradicts", false}, {" conflict with ", "contradicts", false}, {" measure ", "measures", false},
    {" monitor ", "measures", false},   {" supersede ", "supersedes", false}, {" replace ", "supersedes", false},   {" deprecate ", "supersedes", false},
    {" require ", "depends_on", false}, {" part of ", "part_of", false},
    {" used by ", "uses", true},        {" owned by ", "owns", true},         {" called by ", "calls", true},       {" blocked by ", "blocks", true},
    {" required by ", "depends_on", true}, {" needed by ", "depends_on", true}, {" depended on by ", "depends_on", true},
    {" replaced by ", "supersedes", true}, {" superseded by ", "supersedes", true}, {" constrained by ", "constrains", true},
    {" limited by ", "constrains", true}, {" governed by ", "constrains", true}, {" measured by ", "measures", true},
    {" monitored by ", "measures", true}, {" mitigated by ", "mitigates", true}};

// "no longer depends on" (no_longer: a retraction), "never calls" (never), "does not use" / "isn't owned by" (not): the kind of
// negation right before a verb, or null. A negated relation is kept as an edge with negative polarity.
// Phrases (" word ... ", space first and last) found by their first word: one pass over the words of a text instead of a
// search per phrase. find() gives every (phrase index, position) in phrase order, then position order, as a loop of
// lo.find(phrase) per phrase would.
struct PhraseIndex {
  std::vector<const char*> ph;
  std::unordered_map<std::string, std::vector<size_t>> by_first;
  template <class T, class Get> PhraseIndex(const T* b, const T* e, Get get) {
    for (; b != e; ++b) {
      const char* x = get(*b);
      const std::string w = x + 1;
      by_first[w.substr(0, w.find(' '))].push_back(ph.size());
      ph.push_back(x);
    }
  }
  std::vector<std::pair<size_t, size_t>> find(const std::string& lo) const {
    std::vector<std::pair<size_t, size_t>> out;
    for (size_t p = lo.find(' '); p != std::string::npos; p = lo.find(' ', p + 1)) {
      const size_t e = lo.find(' ', p + 1);
      auto it = by_first.find(lo.substr(p + 1, (e == std::string::npos ? lo.size() : e) - p - 1));
      if (it != by_first.end())
        for (size_t i : it->second) if (lo.compare(p, strlen(ph[i]), ph[i]) == 0) out.push_back({i, p});
    }
    std::sort(out.begin(), out.end());
    return out;
  }
};
// Whether the text has a negation word at all ("no", "not", "never", a "n't"): a cheap pass that lets sentences without one
// skip the denial verbs and the negation phrases (most sentences have none).
bool has_negation_word(const std::string& lo) {
  if (lo.find("n't") != std::string::npos || lo.find("n\xE2\x80\x99t") != std::string::npos) return true;
  for (size_t i = 0; i < lo.size();) {
    if (!isalpha((unsigned char)lo[i])) { i++; continue; }
    size_t j = i;
    while (j < lo.size() && isalpha((unsigned char)lo[j])) j++;
    const size_t n = j - i;
    if ((n == 2 && lo.compare(i, 2, "no") == 0) || (n == 3 && lo.compare(i, 3, "not") == 0) || (n == 5 && lo.compare(i, 5, "never") == 0) ||
        (n == 6 && lo.compare(i, 6, "cannot") == 0))
      return true;
    i = j;
  }
  return false;
}
const char* negated_before(const std::string& lo, size_t p) {
  const std::string pre = " " + lo.substr(p >= 14 ? p - 14 : 0, p >= 14 ? 14 : p) + " ";
  static const std::pair<const char*, const char*> k[] = {{" no longer", "no_longer"}, {" never", "never"}, {" not", "not"}, {"n't", "not"},
                                                          {"n\xE2\x80\x99t", "not"}, {" no", "not"}};
  for (auto& n : k)
    if (pre.size() >= strlen(n.first) + 1 && pre.compare(pre.size() - strlen(n.first) - 1, strlen(n.first), n.first) == 0) return n.second;
  return nullptr;
}

// ---- modality: what kind of statement this is ----
// observed (a fact or measurement), decided, proposal (intent: we will, we should, plan to), hypothetical (expectation or
// possibility: should cut, could, likely), rule (a norm or limit: must, do not, never, at most) or caveat. A reasoner treats
// "latency was 1.8s", "caching should cut latency by ~60%" and "do not cache past 15 minutes" differently.
bool starts_word(const std::string& lo, const char* w) { return lo.rfind(w, 0) == 0; }
const char* modality_of(const std::string& lo, bool is_decision, bool is_caveat) {
  if (is_caveat) return "caveat";
  const std::string sp = " " + lo + " ";
  for (const char* r : {"do not ", "don't ", "never ", "always ", "must ", "only "})
    if (starts_word(lo, r)) return "rule";
  for (const char* r : {" must ", " must not ", " shall ", " is not allowed", " are not allowed", " is required to", " are required to",
                        " is prohibited", " are prohibited", " cannot exceed", " may not exceed", " must not exceed", " at most ",
                        " no more than ", " not more than ", " is forbidden", " should never ", " should not exceed "})
    if (has(sp, r)) return "rule";
  for (const char* r : {" we will ", " we'll ", " we should ", " should we ", " propose", " proposal", " recommend", " plan to ",
                        " planning to ", " plans to ", " intend", " let's ", " going to ", " would like to ", " suggest"})
    if (has(sp, r)) return "proposal";
  if (is_decision) return "decided";
  for (const char* r : {" should ", " could ", " would ", " might ", " expected to ", " expect ", " likely ", " possibly ",
                        " potentially ", " projected ", " forecast", " hypothes", " predicted "})
    if (has(sp, r)) return "hypothetical";
  if (has_word(lo, "may ", false)) return "hypothetical";
  return "observed";
}

// ---- scope: the slice of the world a statement applies to ----
// time_window, region, environment, client, population (the cohort) and condition, each only when the sentence says so. Two
// claims that seem to contradict often apply to different slices; the reasoner compares these to tell a contradiction from a
// context difference.
// phase, regime and bottleneck (inference serving): the execution phase a figure is about (prefill, decode, end_to_end,
// cold_start), the workload or deployment regime (online, batch, dedicated, shared, bursty, steady, long_context) and what
// bounds it (compute_bound, memory_bound, bandwidth_bound). A decode throughput and a prefill latency never meet unless both
// slices agree.
struct Scope { std::string time, region, env, pop, cond, client, phase, regime, bottleneck; };

int month_of(const std::string& w) {
  static const char* m[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
  static const char* full[] = {"january", "february", "march", "april", "may", "june", "july", "august", "september", "october", "november", "december"};
  for (int i = 0; i < 12; i++) if (w == m[i] || w == full[i] || (w == "sept" && i == 8)) return i + 1;
  return 0;
}
bool all_digits(const std::string& w) { if (w.empty()) return false; for (char c : w) if (!isdigit((unsigned char)c)) return false; return true; }
bool is_year(const std::string& w) { return w.size() == 4 && all_digits(w) && (w.compare(0, 2, "19") == 0 || w.compare(0, 2, "20") == 0); }
bool is_iso_date(const std::string& w) {  // 2025-03 or 2025-03-01
  return (w.size() == 7 || w.size() == 10) && is_year(w.substr(0, 4)) && w[4] == '-' && all_digits(w.substr(5, 2)) && (w.size() == 7 || (w[7] == '-' && all_digits(w.substr(8, 2))));
}
bool is_unit_word(const std::string& w) {
  static actor::Lazy<const std::set<std::string>> u_;
  const std::set<std::string>& u = u_([] { return std::set<std::string>{"ms", "s", "sec", "secs", "seconds", "min", "mins", "minutes", "hours", "days", "kb", "mb", "gb", "tb", "usd",
                                          "eur", "users", "requests", "rps", "qps", "items", "rows", "nodes", "jobs", "errors", "%", "percent", "x"}; });
  return u.count(w) > 0;
}

Scope scope_of(const std::string& text) {
  Scope sc;
  const std::string lo = lower(text);
  std::vector<std::string> raw, w;  // words as written (punctuation trimmed) and lower-cased
  for (size_t i = 0; i < text.size();) {
    if (isspace((unsigned char)text[i])) { i++; continue; }
    size_t j = i;
    while (j < text.size() && !isspace((unsigned char)text[j])) j++;
    std::string t = text.substr(i, j - i);
    while (!t.empty() && (ispunct((unsigned char)t.back()) && t.back() != '%')) t.pop_back();
    while (!t.empty() && ispunct((unsigned char)t[0]) && t[0] != '$') t.erase(0, 1);
    raw.push_back(t); w.push_back(lower(t));
    i = j;
  }
  auto add = [](std::string& field, const std::string& v) {
    if (v.empty()) return;
    for (size_t p = 0; p <= field.size();) {  // skip duplicates in the comma-separated list
      size_t e = field.find(", ", p);
      if (field.substr(p, e == std::string::npos ? std::string::npos : e - p) == v) return;
      if (e == std::string::npos) break;
      p = e + 2;
    }
    field += (field.empty() ? "" : ", ") + v;
  };

  // time_window: dates, months with a year, quarters, halves and years; "since X" / "until X" / two points make a range.
  std::vector<std::pair<std::string, size_t>> pts;  // normalized point, word index
  for (size_t k = 0; k < w.size(); k++) {
    const std::string& x = w[k];
    const std::string nx = k + 1 < w.size() ? w[k + 1] : "";
    if (is_iso_date(x)) pts.push_back({x, k});
    else if (int m = month_of(x)) {
      size_t y = k + 1;
      if (y < w.size() && all_digits(w[y]) && w[y].size() <= 2) y++;  // "March 5 2025"
      if (y < w.size() && is_year(w[y])) { char b[16]; snprintf(b, sizeof b, "%s-%02d", w[y].c_str(), m); pts.push_back({b, k}); k = y; }
    } else if ((x.size() == 2 && (x[0] == 'q' || x[0] == 'h') && ((x[0] == 'q' && x[1] >= '1' && x[1] <= '4') || (x[0] == 'h' && (x[1] == '1' || x[1] == '2'))))) {
      std::string up = x; up[0] = (char)toupper(up[0]);
      if (is_year(nx)) { pts.push_back({nx + "-" + up, k}); k++; }
      else if (k > 0 && is_year(w[k - 1]) && !pts.empty() && pts.back().first == w[k - 1]) pts.back().first = w[k - 1] + "-" + up;
      else pts.push_back({up, k});
    } else if (is_year(x) && !(k + 1 < w.size() && is_unit_word(nx)) && !(k > 0 && raw[k - 1] == "$") && x.find('$') == std::string::npos) {
      pts.push_back({x, k});
    }
  }
  if (pts.size() >= 2) sc.time = pts[0].first + ".." + pts[1].first;
  else if (pts.size() == 1) {
    const std::string before = pts[0].second > 0 ? w[pts[0].second - 1] : "";
    if (before == "since" || before == "after" || before == "from") sc.time = pts[0].first + "..";
    else if (before == "until" || before == "before" || before == "through" || before == "till") sc.time = ".." + pts[0].first;
    else sc.time = pts[0].first;
  }

  // region: region codes, continents and countries as written, cloud regions (eu-west-1).
  static actor::Lazy<const std::set<std::string>> codes_;
  const std::set<std::string>& codes = codes_([] { return std::set<std::string>{"EU", "US", "USA", "UK", "APAC", "EMEA", "LATAM", "AMER", "ANZ", "DACH", "MENA"}; });
  static actor::Lazy<const std::set<std::string>> places_;
  const std::set<std::string>& places = places_([] { return std::set<std::string>{"Europe", "Asia", "Africa", "Oceania", "Germany", "France", "Spain", "Italy", "Netherlands", "Ireland",
                                               "Poland", "Sweden", "Norway", "Denmark", "Finland", "Switzerland", "Austria", "Belgium", "Portugal",
                                               "Japan", "China", "India", "Singapore", "Australia", "Canada", "Mexico", "Brazil", "Korea", "Indonesia"}; });
  // Each word as written: a region code (1) or a place (2). Both sets hold only words that start with a capital, so a word
  // that does not is looked up in neither.
  auto in_set = [](const std::set<std::string>& set, const std::string& x) { return !x.empty() && isupper((unsigned char)x[0]) && set.count(x) > 0; };
  std::vector<uint8_t> rc(raw.size(), 0);
  for (size_t k = 0; k < raw.size(); k++) rc[k] = (uint8_t)((in_set(codes, raw[k]) ? 1 : 0) | (in_set(places, raw[k]) ? 2 : 0));
  for (size_t k = 0; k < raw.size(); k++) {
    const std::string& x = raw[k];
    std::string un = x;  // dotted codes: "U.S." is US, "E.U." is EU
    bool code = rc[k] & 1;
    if (x.size() >= 3 && x.size() <= 5 && x[1] == '.') { un.erase(std::remove(un.begin(), un.end(), '.'), un.end()); code = in_set(codes, un); if (!code) un = x, code = rc[k] & 1; }
    if (code) add(sc.region, un == "USA" ? "US" : un);
    else if (rc[k] & 2) add(sc.region, x);
    else if ((x == "North" || x == "South" || x == "Latin") && k + 1 < raw.size() && raw[k + 1] == "America") { add(sc.region, x + " America"); k++; }
    else if (w[k] == "global" || w[k] == "globally" || w[k] == "worldwide") add(sc.region, "global");
    else {  // aa-bbbb-N
      size_t d1 = w[k].find('-'), d2 = w[k].rfind('-');
      if (d1 == 2 && d2 > d1 + 1 && d2 + 1 < w[k].size() && all_digits(w[k].substr(d2 + 1)) && isalpha((unsigned char)w[k][0]) && isalpha((unsigned char)w[k][1]))
        add(sc.region, w[k]);
    }
  }

  // environment
  for (size_t k = 0; k < w.size(); k++) {
    const std::string& x = w[k];
    const std::string nx = k + 1 < w.size() ? w[k + 1] : "";
    if (x == "production" || x == "prod") add(sc.env, "production");
    else if (x == "staging" || x == "preprod" || x == "pre-prod" || x == "pre-production") add(sc.env, "staging");
    else if (x == "sandbox") add(sc.env, "sandbox");
    else if (x == "canary") add(sc.env, "canary");
    else if (raw[k] == "QA") add(sc.env, "qa");
    else if (raw[k] == "UAT") add(sc.env, "uat");
    else if (x == "on-prem" || x == "on-premises") add(sc.env, "on-prem");
    else if ((x == "dev" || x == "development" || x == "test" || x == "testing") && (nx == "environment" || nx == "env" || nx == "cluster"))
      add(sc.env, x == "dev" || x == "development" ? "development" : "test");
    else if (x == "dev" && k > 0 && (w[k - 1] == "in" || w[k - 1] == "on")) add(sc.env, "development");
  }

  // client (device, OS or browser) and population (the cohort): "<up to two modifiers> users|customers|..." gives both,
  // "mobile Safari users" -> client "mobile Safari", "returning users" -> population; client words and segments also count alone
  // ("Guest checkout fails on iOS" -> population guest, client iOS).
  static actor::Lazy<const std::set<std::string>> who_;
  const std::set<std::string>& who = who_([] { return std::set<std::string>{"users", "customers", "tenants", "accounts", "subscribers", "merchants", "clients", "visitors", "buyers", "shoppers"}; });
  static actor::Lazy<const std::set<std::string>> dev_;
  const std::set<std::string>& dev = dev_([] { return std::set<std::string>{"ios", "android", "mobile", "desktop", "tablet", "safari", "chrome", "firefox", "macos"}; });
  static actor::Lazy<const std::set<std::string>> seg_;
  const std::set<std::string>& seg = seg_([] { return std::set<std::string>{"guest", "guests", "anonymous", "logged-in", "enterprise", "premium", "free-tier", "trial"}; });
  static actor::Lazy<const std::set<std::string>> skip_;
  const std::set<std::string>& skip = skip_([] { return std::set<std::string>{"the", "a", "an", "all", "some", "our", "their", "for", "of", "to", "most", "many", "new", "these", "those",
                                             "with", "by", "in", "on", "and", "or"}; });
  auto dev_name = [](const std::string& x) -> std::string {
    if (x == "ios") return "iOS";
    if (x == "macos") return "macOS";
    if (x == "android" || x == "safari" || x == "chrome" || x == "firefox") { std::string v = x; v[0] = (char)toupper(v[0]); return v; }
    return x;
  };
  std::vector<std::pair<size_t, std::string>> clients;  // word index, client as written in order of appearance
  std::vector<bool> used(w.size(), false);
  bool phrase = false;
  // each word lower-cased: a cohort noun (1), a client word (2), a segment (4); looked up once
  std::vector<uint8_t> wc(w.size(), 0);
  for (size_t k = 0; k < w.size(); k++) {
    const std::string& x = w[k];
    if (x.size() < 3 || x.size() > 11) continue;  // no word of the three sets is shorter or longer
    wc[k] = (uint8_t)((who.count(x) ? 1 : 0) | (dev.count(x) ? 2 : 0) | (seg.count(x) ? 4 : 0));
  }
  for (size_t k = 0; k < w.size(); k++) {
    if (!(wc[k] & 1)) continue;
    size_t a = k;
    while (a > 0 && k - a < 2 && !skip.count(w[a - 1]) && !all_digits(w[a - 1]) && !(rc[a - 1] & 3)) a--;
    if (a > 0 && w[a - 1] == "new" && a == k) a--;  // "new users" is a segment
    std::string cl, ph;
    for (size_t i = a; i < k; i++) {
      used[i] = true;
      if ((wc[i] & 2) || w[i] == "web") cl += (cl.empty() ? "" : " ") + dev_name(w[i]);
      else ph += (ph.empty() ? "" : " ") + w[i];
    }
    if (!cl.empty()) clients.push_back({a, cl});
    if (!ph.empty()) { add(sc.pop, ph + " " + w[k]); phrase = true; }
    else if (cl.empty() && w[k] != "users") { add(sc.pop, w[k]); phrase = true; }
  }
  for (size_t k = 0; k < w.size(); k++) {
    if (used[k]) continue;
    if (wc[k] & 2) clients.push_back({k, dev_name(w[k])});
    else if (!phrase && (wc[k] & 4)) add(sc.pop, w[k] == "guests" ? "guest" : w[k]);
  }
  std::sort(clients.begin(), clients.end());
  for (auto& c : clients) add(sc.client, c.second);

  // phase, regime and bottleneck: inference serving's slices (see Scope).
  {
    const std::string sp2 = " " + lo + " ";
    auto said = [&](const char* ph) {  // whole words or phrases
      for (size_t p = sp2.find(ph); p != std::string::npos; p = sp2.find(ph, p + 1)) {
        const size_t e = p + strlen(ph);
        if ((p == 0 || !isalnum((unsigned char)sp2[p - 1])) && (e >= sp2.size() || !isalnum((unsigned char)sp2[e]))) return true;
      }
      return false;
    };
    auto any = [&](std::initializer_list<const char*> l) { for (const char* x : l) if (said(x)) return true; return false; };
    if (any({"prefill", "pre-fill", "prompt processing", "ttft", "time to first token", "time-to-first-token"})) add(sc.phase, "prefill");
    if (any({"decode", "decoding", "inter-token", "itl", "tpot", "time per output token"})) add(sc.phase, "decode");
    else if (sc.phase.empty() && any({"tokens/s", "tokens per second", "tok/s", "tps"})) add(sc.phase, "decode");  // a token rate is decode's unless it says prefill
    if (any({"end-to-end", "e2e"})) add(sc.phase, "end_to_end");
    if (any({"cold start", "cold starts", "cold-start", "cold-starts"})) add(sc.phase, "cold_start");
    static const char* load_nouns[] = {"inference", "serving", "traffic", "workload", "workloads", "requests", "mode", "jobs", "job", "processing", "endpoint", "endpoints", "tier", "deployment", "deployments", "capacity", "gpus", "gpu", "instances", "api", "apis", "clusters", "cluster"};
    auto before_noun = [&](const char* adj) {
      if (!said(adj)) return false;  // "adj noun" said as words says adj as a word: most sentences say none of them
      for (auto n : load_nouns) { std::string ph = std::string(adj) + " " + n; if (said(ph.c_str())) return true; }
      return false;
    };
    if (before_noun("online") || said("real-time inference") || said("interactive traffic")) add(sc.regime, "online");
    if (before_noun("batch") || before_noun("offline")) add(sc.regime, "batch");
    if (before_noun("dedicated")) add(sc.regime, "dedicated");
    if (before_noun("shared") || said("multi-tenant")) add(sc.regime, "shared");
    if (any({"bursty", "under burst", "during bursts", "burst traffic", "traffic bursts"})) add(sc.regime, "bursty");
    if (any({"steady traffic", "steady load", "steady-state", "steady state"})) add(sc.regime, "steady");
    if (any({"long-context", "long context", "long prompts", "long contexts"})) add(sc.regime, "long_context");
    if (any({"compute-bound", "compute bound"})) add(sc.bottleneck, "compute_bound");
    if (any({"memory-bound", "memory bound", "memory-bandwidth-bound"})) add(sc.bottleneck, "memory_bound");
    if (any({"bandwidth-bound", "bandwidth bound", "network-bound"})) add(sc.bottleneck, "bandwidth_bound");
  }

  // condition: the clause after if / when / unless / under / while / as long as / provided that / assuming.
  const std::string sp = " " + lo + " ";
  for (const char* m : {" if ", " when ", " unless ", " under ", " while ", " as long as ", " provided that ", " assuming "}) {
    size_t p = sp.find(m);
    if (p == std::string::npos) continue;
    size_t a = p + 1, e = sp.find_first_of(",;.", p + strlen(m));
    if (e == std::string::npos) e = sp.size();
    std::string c = trim(sp.substr(a, e - a));
    if (c.size() > 80) c = trim(c.substr(0, 80));
    const std::string body = trim(c.substr(c.find(' ') == std::string::npos ? c.size() : c.find(' ')));
    if (body.empty() || is_year(body) || is_iso_date(body)) continue;
    add(sc.cond, c);
  }
  return sc;
}

// A unit or a measured attribute written in capitals ("4 TB", "the cache TTL", "p99 latency", "MTTR"): what a figure is in or
// about, not an entity.
bool unit_word(const std::string& name) {
  static actor::Lazy<const std::set<std::string>> k_;
  const std::set<std::string>& k = k_([] { return std::set<std::string>{"KB", "MB", "GB", "TB", "PB", "KiB", "MiB", "GiB", "TiB", "TTL", "RPS", "QPS", "TPS", "P50", "P90",
                                          "P95", "P99", "MTTR", "MTTD", "MTBF", "RTO", "RPO", "CPU", "RAM",
                                          "TTFT", "ITL", "TPOT", "VRAM", "HBM", "KV", "GPU", "GPUs", "FP8", "FP16", "BF16", "FP4", "INT8", "INT4"}; });
  if (k.count(name)) return true;
  // "Mean TTFT", "P99 TTFT", "Decode TPS": a statistic or phase word with a metric
  static actor::Lazy<const std::set<std::string>> lead_;
  const std::set<std::string>& lead = lead_([] { return std::set<std::string>{"Mean", "Median", "Average", "Peak", "Max", "Min", "Decode", "Prefill", "Tail"}; });
  const size_t sp = name.find(' ');
  if (sp != std::string::npos && name.find(' ', sp + 1) == std::string::npos && (lead.count(name.substr(0, sp)) || k.count(name.substr(0, sp))) && k.count(name.substr(sp + 1)))
    return true;
  // a config key that states a limit ("max_latency_ms", "vram_headroom_pct")
  if (name.find('_') != std::string::npos && std::none_of(name.begin(), name.end(), [](char c) { return isupper((unsigned char)c) || c == ' '; })) {
    for (const char* pre : {"max_", "min_", "target_", "limit_"}) if (name.rfind(pre, 0) == 0) return true;
    for (const char* suf : {"_ms", "_pct", "_gb", "_tps", "_score", "_s"}) if (name.size() > strlen(suf) && name.compare(name.size() - strlen(suf), strlen(suf), suf) == 0) return true;
  }
  return false;
}

// A name that is only a region or a platform ("EU", "Germany", "Safari"): scope, not an entity.
bool scope_word(const std::string& name) {
  static actor::Lazy<const std::set<std::string>> k_;
  const std::set<std::string>& k = k_([] { return std::set<std::string>{"EU", "US", "USA", "UK", "U.S", "U.S.A", "U.K", "E.U", "APAC", "EMEA", "LATAM", "AMER", "ANZ", "DACH", "MENA", "Europe", "Asia", "Africa",
                                          "Oceania", "Germany", "France", "Spain", "Italy", "Netherlands", "Ireland", "Poland", "Sweden", "Norway",
                                          "Denmark", "Finland", "Switzerland", "Austria", "Belgium", "Portugal", "Japan", "China", "India", "Singapore",
                                          "Australia", "Canada", "Mexico", "Brazil", "Korea", "Indonesia", "North America", "South America",
                                          "Latin America", "iOS", "Android", "Safari", "Chrome", "Firefox", "macOS", "QA", "UAT"}; });
  return k.count(name) > 0;
}

std::string scope_json(const Scope& sc) {
  std::string o = "{";
  auto f = [&](const char* k, const std::string& v) { if (!v.empty()) { if (o.size() > 1) o += ","; o += "\"" + std::string(k) + "\":\"" + esc(v) + "\""; } };
  f("time_window", sc.time); f("region", sc.region); f("environment", sc.env); f("client", sc.client); f("population", sc.pop);
  f("condition", sc.cond); f("phase", sc.phase); f("regime", sc.regime); f("bottleneck", sc.bottleneck);
  return o + "}";
}

// Ends of a relation: the nearest entity before the verb and after it (scope words such as EU are not entities).
std::string last_entity(const std::string& s) {
  auto e = mentions_in(s);
  for (size_t i = e.size(); i-- > 0;) if (!scope_word(e[i].name) && !unit_word(e[i].name)) return e[i].name;
  return "";
}
std::string first_entity(const std::string& s) {
  for (auto& m : mentions_in(s)) if (!scope_word(m.name) && !unit_word(m.name)) return m.name;
  return "";
}

// The sentence's relation, if any: the first verb of RELS it contains with an entity on each side, else a verb of NEG_RELS
// after a negation. `negation` says whether (and how) the relation is denied.
struct Found { const Rel* rel = nullptr; std::string subj, obj; const char* negation = nullptr; };
Found find_rel(const std::string& text, const std::string& lo) {
  Found f;
  auto verb = [](const Rel& r) { return r.verb; };
  static actor::Lazy<const std::array<PhraseIndex, 2>> ix_;
  const auto& ix = ix_([&] { return std::array<PhraseIndex, 2>{PhraseIndex{std::begin(RELS), std::end(RELS), verb}, PhraseIndex{std::begin(NEG_RELS), std::end(NEG_RELS), verb}}; });
  const int tables = has_negation_word(lo) ? 2 : 1;  // the denial verbs match only after a negation
  for (int table = 0; table < tables; table++) {
    size_t last = SIZE_MAX;
    for (auto& [i, p] : ix[table].find(lo)) {  // each verb at its first occurrence, in table order
      if (i == last) continue;
      last = i;
      const Rel* r = (table ? NEG_RELS : RELS) + i;
      const char* neg = negated_before(lo, p);
      if (table == 1 && !neg) continue;
      // The subject of a verb after a negation is in its own clause: "...this page.(Do not use your browser's" has none.
      const size_t from = table == 1 ? text.find_last_of("(.;:!?", p) : std::string::npos;
      const size_t a = from == std::string::npos ? 0 : from + 1;
      std::string left = last_entity(text.substr(a, p - a)), right = first_entity(text.substr(p + strlen(r->verb)));
      if (left.empty() || right.empty()) continue;
      f.rel = r; f.subj = r->passive ? right : left; f.obj = r->passive ? left : right; f.negation = neg;
      return f;
    }
  }
  return f;
}

std::vector<std::string> numbers_missing_unit(const std::string& s) {
  std::vector<std::string> out;
  static const char* units[] = {"%", "ms", "s ", "sec", "min", "hour", "day", "week", "month", "year", "kb", "mb",
                                "gb", "tb", "usd", "eur", "$", "users", "requests", "percent", "x ", "items",
                                "rows", "nodes", "ms.", "s.", "s,", "tok", "tps", "gpu"};
  std::string l = lower(s);
  for (size_t i = 0; i < l.size();) {
    if (isdigit((unsigned char)l[i]) && (i == 0 || !isalnum((unsigned char)l[i - 1]))) {
      if (i + 10 <= l.size() && is_iso_date(l.substr(i, 10))) {  // a date (2025-03-01, 2025-03-01T10:00:00Z) is not a figure
        size_t j = i + 10;
        while (j < l.size() && !isspace((unsigned char)l[j]) && l[j] != ')' && l[j] != ',') j++;
        i = j;
        continue;
      }
      size_t j = i;
      while (j < l.size() && (isdigit((unsigned char)l[j]) || l[j] == '.' || l[j] == ',')) j++;
      std::string num = l.substr(i, j - i);
      while (!num.empty() && (num.back() == '.' || num.back() == ',')) num.pop_back();
      std::string after = trim(l.substr(j, 12)) + " ";
      std::string before = i > 0 ? l.substr(i >= 2 ? i - 2 : 0, i >= 2 ? 2 : 1) : "";
      bool unit = before.find('$') != std::string::npos;
      for (auto u : units) if (after.compare(0, strlen(u), u) == 0 || after.find(u) == 0) unit = true;
      bool year = num.size() == 4 && (num[0] == '1' || num[0] == '2');
      bool alpha_after = j < l.size() && (isalpha((unsigned char)l[j]) || (l[j] == '-' && j + 1 < l.size() && isalpha((unsigned char)l[j + 1])));  // 15m, 10-minute
      if (!unit && !year && !alpha_after && num.size() > 0) out.push_back(num);
      i = j;
    } else i++;
  }
  return out;
}

std::string extract_year(const std::string& s) {
  for (size_t i = 0; i + 4 <= s.size(); i++) {
    if ((s[i] == '1' || s[i] == '2') && isdigit((unsigned char)s[i + 1]) && isdigit((unsigned char)s[i + 2]) &&
        isdigit((unsigned char)s[i + 3]) && (i == 0 || !isdigit((unsigned char)s[i - 1])) &&
        (i + 4 == s.size() || !isdigit((unsigned char)s[i + 4])))
      return s.substr(i, 4);
  }
  return "";
}

std::string str_arr(const std::vector<std::string>& v) {
  std::string o = "[";
  for (size_t i = 0; i < v.size(); i++) { if (i) o += ","; o += "\"" + esc(v[i]) + "\""; }
  return o + "]";
}

// "By Ana Ray" -> "Ana Ray". Only a short line of capitalized words counts, so "By 2026, we will migrate..." or
// "By default, ..." is not taken for an author.
std::string byline(const std::string& line) {
  if (line.size() > 60 || lower(line.substr(0, 3)) != "by ") return "";
  const std::string name = trim(line.substr(3));
  int words = 0;
  for (size_t i = 0; i < name.size(); i++) {
    const unsigned char c = (unsigned char)name[i];
    if (isdigit(c) || c == ',' || c == ';' || c == ':') return "";
    if ((i == 0 || name[i - 1] == ' ') && c != ' ') { words++; if (!isupper(c)) return ""; }
  }
  return words >= 1 && words <= 5 ? name : "";
}

// ---- polarity: whether a statement asserts or denies ----
// "Checkout Service does not use Redis" denies (not), "Legacy API no longer depends on Ledger DB" retracts (no_longer), "Billing
// never calls Fraud Check" (never). A comparator's negation belongs to its bound, not to the statement: "must not exceed 300 ms"
// and "no more than 3 retries" are positive, with the bound in their quantity. Returns the negation kind, or null.
const char* negation_of(const std::string& lo) {
  if (!has_negation_word(lo)) return nullptr;
  std::string sp = " ";
  for (unsigned char c : lo) sp += (c < 0x80 && ispunct(c) && c != '\'' && c != '-') ? ' ' : (char)c;  // "not-for-profit" stays a word
  sp += ' ';
  for (const char* k : {" not to exceed ", " not exceeding ", " not exceed ", "n't exceed ", " not more than ", " no more than ", " not less than ",
                        " no less than ", " no fewer than ", " not fewer than ", " no later than ", " not later than ", " no longer than ",
                        " not longer than ", " not only ", " not just ", " whether or not ", " if not ", " or not ", " no doubt "})
    for (size_t p; (p = sp.find(k)) != std::string::npos;) sp.replace(p, strlen(k), "  ");
  if (has(sp, " no longer ")) return "no_longer";
  if (has(sp, " never ")) return "never";
  if (has(sp, " not ") || has(sp, " cannot ") || has(sp, "n't ") || has(sp, "n\xE2\x80\x99t ")) return "not";
  return nullptr;
}

// ---- quantities: numbers with a unit, a comparator and what they measure ----
// "1.8s" -> 1.8 s; "a 10-minute cache" -> 10 min (600 s, about: ttl); "must not exceed 300 ms" -> <= 0.3 s; "by ~60%" -> a change
// of about 60 % (delta), not a level. base_value/base_unit put a quantity in a unit shared by its dimension (seconds, bytes), so
// the reasoner can compare "15 minutes" with "30 min" and "1.8s" with "300 ms". Numbers without a unit are left to warnings.
struct Quantity { std::string text, unit, base_unit, comparator = "=", about, stat; double value = 0, base = 0; bool approx = false, delta = false; };
struct Unit { const char* w; const char* unit; const char* base; double f; bool attached_only; };
const Unit UNITS[] = {
    {"ms", "ms", "s", 0.001, false},   {"msec", "ms", "s", 0.001, false},  {"millisecond", "ms", "s", 0.001, false}, {"milliseconds", "ms", "s", 0.001, false},
    {"s", "s", "s", 1, false},         {"sec", "s", "s", 1, false},        {"secs", "s", "s", 1, false},            {"second", "s", "s", 1, false},
    {"seconds", "s", "s", 1, false},   {"m", "min", "s", 60, true},        {"min", "min", "s", 60, false},          {"mins", "min", "s", 60, false},
    {"minute", "min", "s", 60, false}, {"minutes", "min", "s", 60, false}, {"h", "h", "s", 3600, false},            {"hr", "h", "s", 3600, false},
    {"hrs", "h", "s", 3600, false},    {"hour", "h", "s", 3600, false},    {"hours", "h", "s", 3600, false},        {"d", "d", "s", 86400, true},
    {"day", "d", "s", 86400, false},   {"days", "d", "s", 86400, false},   {"week", "week", "s", 604800, false},    {"weeks", "week", "s", 604800, false},
    {"month", "month", "s", 2592000, false}, {"months", "month", "s", 2592000, false}, {"year", "year", "s", 31536000, false},
    {"years", "year", "s", 31536000, false}, {"%", "%", "%", 1, false}, {"percent", "%", "%", 1, false},        {"kb", "KB", "B", 1e3, false},
    {"mb", "MB", "B", 1e6, false},     {"gb", "GB", "B", 1e9, false},      {"tb", "TB", "B", 1e12, false},          {"rps", "rps", "rps", 1, false},
    {"qps", "rps", "rps", 1, false},   {"usd", "USD", "USD", 1, false},    {"eur", "EUR", "EUR", 1, false},         {"x", "x", "x", 1, false},
    {"users", "users", "users", 1, false}, {"requests", "requests", "requests", 1, false}, {"nodes", "nodes", "nodes", 1, false},
    {"items", "items", "items", 1, false}, {"rows", "rows", "rows", 1, false}, {"jobs", "jobs", "jobs", 1, false},
    {"errors", "errors", "errors", 1, false}, {"retries", "retries", "retries", 1, false}, {"replicas", "replicas", "replicas", 1, false},
    {"instances", "instances", "instances", 1, false}, {"connections", "connections", "connections", 1, false},
    {"tokens", "tokens", "tokens", 1, false}, {"token", "tokens", "tokens", 1, false}, {"tok", "tokens", "tokens", 1, false},
    {"tps", "tok/s", "tok/s", 1, false}, {"gpus", "GPUs", "GPUs", 1, false}};

// The measured attribute nearest a number: latency, ttl (cache lifetimes), timeout, error_rate, availability, throughput,
// retention, cost, memory, size, downtime, conversion or retries. "" when the sentence names none. term: the lexicon's word
// that named it ("uptime" for availability), when asked for.
std::string attribute_near(const std::string& lo, size_t at, std::string* term = nullptr) {
  static const std::pair<const char*, const char*> k[] = {
      {"latency", "latency"}, {"latencies", "latency"}, {"response time", "latency"}, {"load time", "latency"}, {"ttl", "ttl"}, {"cache", "ttl"}, {"caching", "ttl"}, {"cached", "ttl"},
      {"expiry", "ttl"}, {"expiration", "ttl"}, {"timeout", "timeout"}, {"timeouts", "timeout"}, {"error rate", "error_rate"},
      {"failure rate", "error_rate"}, {"errors", "error_rate"}, {"uptime", "availability"}, {"availability", "availability"},
      {"throughput", "throughput"}, {"retention", "retention"}, {"retain", "retention"}, {"retained", "retention"}, {"kept", "retention"},
      {"keep", "retention"}, {"cost", "cost"}, {"costs", "cost"}, {"price", "cost"}, {"spend", "cost"},
      {"memory", "memory"}, {"ram", "memory"}, {"heap", "memory"}, {"storage", "size"}, {"disk", "size"}, {"size", "size"},
      {"downtime", "downtime"}, {"conversion", "conversion"}, {"retries", "retries"}, {"retry", "retries"},
      {"ttft", "ttft"}, {"time to first token", "ttft"}, {"time-to-first-token", "ttft"}, {"inter-token latency", "itl"}, {"itl", "itl"},
      {"tpot", "itl"}, {"tps", "throughput"}, {"tokens per second", "throughput"}, {"tokens/s", "throughput"}, {"headroom", "headroom"},
      {"vram", "memory"}, {"gpu memory", "memory"}, {"eval score", "quality"}, {"score", "quality"}, {"accuracy", "quality"},
      {"quality", "quality"}, {"pass rate", "quality"}, {"win rate", "quality"}, {"acceptance rate", "acceptance"},
      {"hit rate", "hit_rate"}, {"cache hit rate", "hit_rate"}, {"context length", "context"}, {"context window", "context"},
      {"batch size", "batch_size"}};
  // A budget word or a percentile names what is measured only when nothing else in the sentence does ("the p99 TTFT budget").
  static const std::pair<const char*, const char*> weak[] = {{"budget", "cost"}, {"p50", "latency"}, {"p90", "latency"}, {"p95", "latency"}, {"p99", "latency"}};
  std::string best;
  size_t dist = std::string::npos;
  struct Hit { size_t p, e; const char* v; };
  std::vector<Hit> hits;
  for (auto& a : k)
    for (size_t p = lo.find(a.first); p != std::string::npos; p = lo.find(a.first, p + 1)) {
      const size_t e = p + strlen(a.first);
      if ((p > 0 && isalnum((unsigned char)lo[p - 1])) || (e < lo.size() && isalnum((unsigned char)lo[e]))) continue;
      hits.push_back({p, e, a.second});
    }
  for (auto& h : hits) {
    // A word inside a longer name ("latency" in "inter-token latency") is that name's.
    if (std::any_of(hits.begin(), hits.end(), [&](const Hit& o) { return o.p <= h.p && o.e >= h.e && o.e - o.p > h.e - h.p; })) continue;
    // "with 20% headroom": headroom is what that percentage measures, not another figure's ("a 200 ms budget with 10% headroom").
    if (!strcmp(h.v, "headroom")) {
      size_t b = h.p;
      while (b > 0 && lo[b - 1] == ' ') b--;
      if (b > 0 && lo[b - 1] == '%') {
        size_t n = b - 1;
        while (n > 0 && (isdigit((unsigned char)lo[n - 1]) || lo[n - 1] == '.' || lo[n - 1] == ',')) n--;
        if (at < n || at >= b) continue;
      }
    }
    const size_t d = h.p < at ? at - h.p : 2 * (h.p - at);  // a word before the number is the likelier subject
    if (d < dist) { dist = d; best = h.v; if (term) *term = lo.substr(h.p, h.e - h.p); }
  }
  if (best.empty())
    for (auto& a : weak)
      for (size_t p = lo.find(a.first); p != std::string::npos; p = lo.find(a.first, p + 1)) {
        const size_t e = p + strlen(a.first);
        if ((p > 0 && isalnum((unsigned char)lo[p - 1])) || (e < lo.size() && isalnum((unsigned char)lo[e]))) continue;
        const size_t d = p < at ? at - p : 2 * (p - at);
        if (d < dist) { dist = d; best = a.second; if (term) *term = a.first; }
      }
  return best;
}
bool said_headroom(const std::string& lo) {
  for (size_t p = lo.find("headroom"); p != std::string::npos; p = lo.find("headroom", p + 1))
    if ((p == 0 || !isalnum((unsigned char)lo[p - 1])) && (p + 8 >= lo.size() || !isalnum((unsigned char)lo[p + 8]))) return true;
  return false;
}
// The statistic a figure is (p50, p90, p95, p99, p999, mean, max, tail): the nearest such word, "" when none. "max" right
// before the number is a comparator ("max 300 ms"), not a statistic.
std::string stat_near(const std::string& lo, size_t at) {
  static const std::pair<const char*, const char*> k[] = {
      {"p50", "p50"}, {"median", "p50"}, {"p90", "p90"}, {"p95", "p95"}, {"p99", "p99"}, {"p99.9", "p999"}, {"p999", "p999"}, {"mean", "mean"},
      {"average", "mean"}, {"avg", "mean"}, {"averages", "mean"}, {"averaged", "mean"}, {"max", "max"}, {"maximum", "max"}, {"peak", "max"},
      {"worst-case", "max"}, {"tail", "tail"}};
  std::string best;
  size_t dist = std::string::npos;
  for (auto& a : k)
    for (size_t p = lo.find(a.first); p != std::string::npos; p = lo.find(a.first, p + 1)) {
      const size_t e = p + strlen(a.first);
      if ((p > 0 && isalnum((unsigned char)lo[p - 1])) || (e < lo.size() && (isalnum((unsigned char)lo[e]) || (lo[e] == '.' && e + 1 < lo.size() && isdigit((unsigned char)lo[e + 1]))))) continue;
      if (e <= at && lo.find_first_not_of(" ", e) == at && (!strcmp(a.second, "max"))) continue;  // "max 300 ms": a comparator
      const size_t d = p < at ? at - p : 2 * (p - at);
      if (d < dist && d < 60) { dist = d; best = a.second; }
    }
  return best;
}

std::vector<Quantity> quantities_of(const std::string& text) {
  std::vector<Quantity> out;
  const std::string lo = lower(text);
  // Comparators as they end the text before a number; the longest match wins ("must not exceed" over "exceed").
  static const std::pair<const char*, const char*> cmp[] = {
      {"must not exceed", "<="}, {"may not exceed", "<="}, {"should not exceed", "<="}, {"cannot exceed", "<="}, {"can't exceed", "<="},
      {"not to exceed", "<="}, {"not exceeding", "<="}, {"not exceed", "<="}, {"no more than", "<="}, {"not more than", "<="},
      {"no longer than", "<="}, {"at most", "<="}, {"up to", "<="}, {"maximum of", "<="}, {"max", "<="}, {"within", "<="}, {"\xE2\x89\xA4", "<="},
      {"<=", "<="}, {"under", "<"}, {"below", "<"}, {"less than", "<"}, {"fewer than", "<"}, {"lower than", "<"}, {"shorter than", "<"},
      {"<", "<"}, {"at least", ">="}, {"no less than", ">="}, {"not less than", ">="}, {"no fewer than", ">="}, {"minimum of", ">="},
      {"\xE2\x89\xA5", ">="}, {">=", ">="}, {"over", ">"}, {"above", ">"}, {"more than", ">"}, {"greater than", ">"}, {"higher than", ">"},
      {"longer than", ">"}, {"exceeds", ">"}, {"exceeding", ">"}, {"exceed", ">"}, {"past", ">"}, {"beyond", ">"}, {">", ">"}};
  auto ends_word = [](const std::string& t, const char* w) {
    const size_t n = strlen(w);
    return t.size() >= n && t.compare(t.size() - n, n, w) == 0 && (t.size() == n || !isalnum((unsigned char)t[t.size() - n - 1]) || !isalnum((unsigned char)w[0]));
  };
  for (size_t i = 0; i < lo.size(); i++) {
    if (!isdigit((unsigned char)lo[i])) continue;
    const unsigned char pc = i ? (unsigned char)lo[i - 1] : ' ';
    if (isalnum(pc) || pc == '-' || pc == '.' || pc == '_' || pc == '/' || pc == ':' || pc == ',') {  // v2.4, eu-west-1, Q3, 2025-03, 1,200
      while (i + 1 < lo.size() && (isalnum((unsigned char)lo[i + 1]) || lo[i + 1] == '.')) i++;
      continue;
    }
    size_t j = i;
    std::string num;
    while (j < lo.size()) {
      const char c = lo[j];
      if (isdigit((unsigned char)c)) num += c;
      else if (c == ',' && j + 4 <= lo.size() && all_digits(lo.substr(j + 1, 3)) && (j + 4 == lo.size() || !isdigit((unsigned char)lo[j + 4]))) {}
      else if (c == '.' && j + 1 < lo.size() && isdigit((unsigned char)lo[j + 1])) num += c;
      else break;
      j++;
    }
    const size_t num_end = j;
    // The unit: letters (or %) right after the number, after one space, or after a hyphen ("10-minute").
    std::string uw;
    bool attached = false;
    size_t k = j;
    if (k < lo.size() && (isalpha((unsigned char)lo[k]) || lo[k] == '%')) attached = true;
    else if (k + 1 < lo.size() && (lo[k] == ' ' || lo[k] == '-') && (isalpha((unsigned char)lo[k + 1]) || lo[k + 1] == '%')) k++;
    else k = std::string::npos;
    size_t unit_end = j;
    if (k != std::string::npos) {
      size_t e = k;
      if (lo[e] == '%') e++;
      else while (e < lo.size() && isalpha((unsigned char)lo[e])) e++;
      uw = lo.substr(k, e - k);
      unit_end = e;
    }
    const bool dollar = i > 0 && lo[i - 1] == '$';
    const Unit* u = nullptr;
    for (auto& x : UNITS) if (uw == x.w && (attached || !x.attached_only)) { u = &x; break; }
    if (!u && attached && !dollar) { i = unit_end; continue; }  // 3rd, 10am, 4xx
    if (u && ((attached && uw == "s" && is_year(num)) ||                          // 1970s: a decade
              (unit_end < lo.size() && lo[unit_end] == '-' && k > j && lo[j] == '-'))) {  // 8-year-old: an age
      i = unit_end; continue;
    }
    // A bare fraction after a score word ("eval score of 0.94", "accuracy must stay at least 0.92"): a score.
    bool score = false;
    if (!u && !dollar) {
      const double v = strtod(num.c_str(), nullptr);
      const std::string back = lo.substr(i >= 40 ? i - 40 : 0, i >= 40 ? 40 : i);
      if (v > 0 && v <= 1 && num.find('.') != std::string::npos)
        for (const char* w : {"score", "accuracy", "pass rate", "win rate", "acceptance rate", "hit rate", "quality bar"}) {
          size_t p = back.rfind(w);
          if (p != std::string::npos && (p + strlen(w) >= back.size() || !isalnum((unsigned char)back[p + strlen(w)]))) { score = true; break; }
        }
      if (!score) { i = num_end; continue; }
    }
    Quantity q;
    q.value = strtod(num.c_str(), nullptr);
    if (u) {
      q.unit = u->unit; q.base_unit = u->base; q.base = q.value * u->f;
      if (q.unit == "tokens")  // "1,200 tokens/s", "900 tokens per second": a rate
        for (const char* r : {"/s", "/sec", "/second", " per second", " per sec", " a second"})
          if (lo.compare(unit_end, strlen(r), r) == 0 && (unit_end + strlen(r) >= lo.size() || !isalnum((unsigned char)lo[unit_end + strlen(r)]))) {
            q.unit = q.base_unit = "tok/s"; unit_end += strlen(r); break;
          }
    }
    else if (score) { q.unit = q.base_unit = "score"; q.base = q.value; unit_end = num_end; }
    else { q.unit = q.base_unit = "USD"; q.base = q.value; unit_end = num_end; }
    const size_t start = dollar ? i - 1 : i;
    q.text = text.substr(start, unit_end - start);
    // What comes before: an approximation (~, about), "by" (a change, not a level), then a comparator.
    std::string pre = trim(lo.substr(0, start));
    for (bool more = true; more;) {
      more = false;
      for (const char* a : {"~", "\xE2\x89\x88", "about", "around", "approximately", "approx.", "approx", "roughly", "nearly", "almost", "circa"})
        if (ends_word(pre, a)) { q.approx = true; pre = trim(pre.substr(0, pre.size() - strlen(a))); more = true; }
      if (ends_word(pre, "by")) { q.delta = true; pre = trim(pre.substr(0, pre.size() - 2)); more = true; }
    }
    size_t best = 0;
    for (auto& c : cmp) if (strlen(c.first) > best && ends_word(pre, c.first)) { best = strlen(c.first); q.comparator = c.second; }
    q.about = attribute_near(lo, start);
    q.stat = stat_near(lo, start);
    if (q.unit == "score" && q.about.empty()) q.about = "quality";
    if (q.unit == "%" && said_headroom(lo)) { q.about = "headroom"; q.stat.clear(); }
    if (q.unit == "tok/s" && q.about.empty()) q.about = "throughput";
    out.push_back(q);
    i = unit_end;
  }
  return out;
}

std::string num_json(double v) {
  char b[32];
  snprintf(b, sizeof b, "%.10g", v);
  return b;
}

std::string quantities_json(const std::vector<Quantity>& qs) {
  std::string o = "[";
  for (auto& q : qs) {
    if (o.size() > 1) o += ",";
    o += "{\"text\":\"" + esc(q.text) + "\",\"value\":" + num_json(q.value) + ",\"unit\":\"" + esc(q.unit) + "\",\"comparator\":\"" + q.comparator +
         "\",\"base_value\":" + num_json(q.base) + ",\"base_unit\":\"" + esc(q.base_unit) + "\"" + (q.about.empty() ? "" : ",\"about\":\"" + q.about + "\"") +
         (q.stat.empty() ? "" : ",\"stat\":\"" + q.stat + "\"") + (q.approx ? ",\"approx\":true" : "") + (q.delta ? ",\"delta\":true" : "") + "}";
  }
  return o + "]";
}


// ---- inference engineering: budgets, trade-offs, evidence, cache match conditions ----
bool said_word(const std::string& lo, const char* w) {
  for (size_t p = lo.find(w); p != std::string::npos; p = lo.find(w, p + 1)) {
    const size_t e = p + strlen(w);
    if ((p == 0 || !isalnum((unsigned char)lo[p - 1])) && (e >= lo.size() || !isalnum((unsigned char)lo[e]))) return true;
  }
  return false;
}
// A config line that states a limit by its key ("max_latency_ms: 250", "vram_headroom_pct: 50", "min_eval_score: 0.92"): the
// quantity its key and value give (unit from the key's suffix, comparator from its max_/min_ prefix), or false.
bool config_budget(const std::string& text, Quantity& q) {
  const size_t c = text.find(':');
  if (c == std::string::npos || c == 0) return false;
  std::string key = lower(trim(text.substr(0, c))), val = trim(text.substr(c + 1));
  if (key.find(' ') != std::string::npos || val.empty() || val.find(' ') != std::string::npos) return false;
  char* end = nullptr;
  const double v = strtod(val.c_str(), &end);
  if (end == val.c_str() || *end) return false;
  std::vector<std::string> parts;
  for (size_t a = 0; a <= key.size();) { size_t e = key.find_first_of("_-.", a); if (e == std::string::npos) e = key.size(); if (e > a) parts.push_back(key.substr(a, e - a)); a = e + 1; }
  if (parts.size() < 2) return false;
  std::string cmp;
  if (parts[0] == "max" || parts[0] == "maximum" || parts[0] == "limit") cmp = "<=";
  else if (parts[0] == "min" || parts[0] == "minimum") cmp = ">=";
  static const std::tuple<const char*, const char*, const char*, double> units[] = {
      {"ms", "ms", "s", 0.001}, {"s", "s", "s", 1}, {"sec", "s", "s", 1}, {"pct", "%", "%", 1}, {"percent", "%", "%", 1}, {"gb", "GB", "B", 1e9},
      {"mb", "MB", "B", 1e6}, {"tps", "tok/s", "tok/s", 1}, {"usd", "USD", "USD", 1}, {"score", "score", "score", 1}, {"tokens", "tokens", "tokens", 1}};
  const std::string& last = parts.back();
  const char *unit = nullptr, *base = nullptr;
  double f = 1;
  for (auto& u : units) if (last == std::get<0>(u)) { unit = std::get<1>(u); base = std::get<2>(u); f = std::get<3>(u); }
  if (!unit) return false;
  if (cmp.empty()) {  // "vram_headroom_pct: 50", "target_ttft_ms: 200": a floor for headroom and scores, else a cap
    cmp = (key.find("headroom") != std::string::npos || !strcmp(unit, "score")) ? ">=" : "<=";
  }
  std::string metric;
  for (size_t i = parts[0] == "max" || parts[0] == "min" || parts[0] == "maximum" || parts[0] == "minimum" || parts[0] == "limit" || parts[0] == "target" ? 1 : 0;
       i + 1 < parts.size(); i++) metric += (metric.empty() ? "" : " ") + parts[i];
  q.text = val; q.value = v; q.unit = unit; q.base_unit = base; q.base = v * f; q.comparator = cmp;
  q.about = metric.find("headroom") != std::string::npos ? "headroom" : attribute_near(metric + " ", 0);
  if (q.about.empty() && !strcmp(unit, "score")) q.about = "quality";
  for (auto& p : parts) for (const char* st : {"p50", "p90", "p95", "p99", "p999", "mean", "avg"}) if (p == st) q.stat = p == "avg" ? "mean" : p;
  return true;
}
// A budget, SLO, capacity or quality bar: a statement that sets a limit on a measured figure. Its kind (cap: at most; floor:
// at least), the metric, the statistic and the margin it asks to keep ("with 20% headroom"). false when the statement is not
// one. budget_json: as the record writes it.
struct ABudget { std::string kind, metric, stat, quantity; bool has_margin = false; double margin = 0; };  // kind: cap or floor
bool budget_of(const std::string& lo, std::vector<Quantity>& qs, bool config, ABudget& b) {
  if (qs.empty()) return false;
  const bool budget_word = said_word(lo, "budget") || said_word(lo, "budgets") || said_word(lo, "slo") || said_word(lo, "slos") ||
                           said_word(lo, "capacity") ||
                           (said_word(lo, "headroom") && (said_word(lo, "must") || said_word(lo, "should") || said_word(lo, "keep") || said_word(lo, "at least") ||
                                                          said_word(lo, "minimum") || said_word(lo, "require") || said_word(lo, "requires") || said_word(lo, "need"))) || said_word(lo, "quality bar") || said_word(lo, "eval bar") ||
                           said_word(lo, "ceiling") || said_word(lo, "cap") || said_word(lo, "target") ||
                           ((said_word(lo, "minimum") || said_word(lo, "maximum")) && std::any_of(qs.begin(), qs.end(), [](const Quantity& x) {
                              return x.unit == "score" || x.about == "ttft" || x.about == "itl" || x.about == "throughput" || x.about == "headroom"; }));
  if (!config && !budget_word) return false;
  Quantity* q = nullptr;
  for (auto& x : qs) if (!x.delta && x.unit != "USD") { q = &x; break; }
  if (!q) for (auto& x : qs) if (!x.delta) { q = &x; break; }
  if (!q) return false;
  const bool floor_words = said_word(lo, "at least") || said_word(lo, "minimum") || said_word(lo, "min") || said_word(lo, "floor") ||
                           said_word(lo, "quality bar") || said_word(lo, "eval bar") || said_word(lo, "no less than");
  if (q->comparator == "=") q->comparator = (floor_words || q->about == "headroom" || q->unit == "score" || q->about == "throughput") ? ">=" : "<=";
  b = ABudget();
  if (q->about != "headroom" && said_word(lo, "headroom"))  // "with 20% headroom": the margin to keep below the cap
    for (auto& x : qs) if (&x != q && x.unit == "%") { b.has_margin = true; b.margin = x.value; }
  b.kind = q->comparator[0] == '>' ? "floor" : "cap";
  b.metric = q->about; b.stat = q->stat; b.quantity = q->text;
  return true;
}
std::string budget_json(const ABudget& b) {
  std::string o = "{\"kind\":\"" + b.kind + "\",\"metric\":\"" + esc(b.metric) + "\"";
  if (!b.stat.empty()) o += ",\"stat\":\"" + b.stat + "\"";
  if (b.has_margin) o += ",\"margin_pct\":" + num_json(b.margin);
  return o + ",\"quantity\":\"" + esc(b.quantity) + "\"}";
}
// Optimizations a statement names (quantization, KV cache compression, prefix caching, speculative decoding, batching,
// parallelism, routing, distillation, pruning), with their trade-offs: fidelity_impact (lossless, bounded_delta, degraded,
// unknown; stated, or the optimization's usual one: speculative decoding, caching, batching, parallelism and routing do not
// change outputs), the metrics they affect and how two named together interact (reinforces, competes_with, independent).
// false when it names none. tradeoff_json: as the record writes it.
struct ATradeoff { std::vector<std::string> opts, affects; std::string fidelity, basis, interaction; };
bool tradeoff_of(const std::string& lo, ATradeoff& t) {
  struct Opt { const char* id; std::initializer_list<const char*> words; const char* fidelity; std::initializer_list<const char*> affects; };
  static const Opt opts[] = {
      {"quantization", {"quantization", "quantized", "quantize", "quantizing", "fp8", "int8", "int4", "4-bit", "8-bit", "awq", "gptq"}, "unknown", {"vram", "tps", "quality"}},
      {"kv_cache_compression", {"kv cache compression", "kv compaction", "kv cache compaction", "kv cache quantization", "kv cache eviction", "compressed kv cache"}, "unknown", {"vram", "quality"}},
      {"prefix_caching", {"prefix caching", "prefix cache", "prompt caching", "kv cache reuse", "kv-cache reuse"}, "lossless", {"ttft", "cost"}},
      {"speculative_decoding", {"speculative decoding", "speculation", "draft model", "medusa", "eagle heads"}, "lossless", {"tps"}},
      {"batching", {"batching", "batch size", "batch sizes", "larger batches", "large batches", "continuous batching"}, "lossless", {"tps", "cost"}},
      {"parallelism", {"tensor parallelism", "tensor parallel", "pipeline parallelism", "expert parallelism"}, "lossless", {"ttft", "tps"}},
      {"routing", {"cache-aware routing", "kv-aware routing", "load-aware routing", "request routing", "model routing"}, "lossless", {"ttft"}},
      {"distillation", {"distillation", "distilled"}, "unknown", {"cost", "quality"}},
      {"pruning", {"pruning", "pruned"}, "unknown", {"vram", "quality"}}};
  std::vector<const Opt*> found;
  for (auto& o : opts) for (const char* w : o.words) if (said_word(lo, w)) { found.push_back(&o); break; }
  if (found.empty()) return false;
  std::string fidelity, basis = "stated";
  if (said_word(lo, "lossless") || said_word(lo, "no quality loss") || said_word(lo, "without quality loss") || said_word(lo, "no accuracy loss") ||
      said_word(lo, "identical outputs") || said_word(lo, "same outputs") || said_word(lo, "no quality regression"))
    fidelity = "lossless";
  else if (said_word(lo, "degrades") || said_word(lo, "degraded") || said_word(lo, "degrade") || said_word(lo, "quality drop") || said_word(lo, "accuracy drop") ||
           said_word(lo, "hurts quality") || said_word(lo, "loses accuracy") || said_word(lo, "worse quality") || said_word(lo, "quality regression") ||
           said_word(lo, "regresses"))
    fidelity = "degraded";
  else if ((said_word(lo, "within") || said_word(lo, "less than") || said_word(lo, "under") || said_word(lo, "at most") || said_word(lo, "bounded")) &&
           (said_word(lo, "quality") || said_word(lo, "accuracy") || said_word(lo, "score") || said_word(lo, "eval")))
    fidelity = "bounded_delta";
  else {  // the least faithful of the named optimizations' usual impacts
    basis = "default";
    fidelity = "lossless";
    for (auto* o : found) if (strcmp(o->fidelity, "lossless")) fidelity = o->fidelity;
  }
  std::vector<std::string> affects;
  static const std::pair<const char*, const char*> metric_words[] = {
      {"ttft", "ttft"}, {"time to first token", "ttft"}, {"tps", "tps"}, {"throughput", "tps"}, {"tokens per second", "tps"}, {"tokens/s", "tps"},
      {"vram", "vram"}, {"gpu memory", "vram"}, {"memory", "vram"}, {"quality", "quality"}, {"accuracy", "quality"}, {"eval", "quality"},
      {"cost", "cost"}, {"costs", "cost"}, {"latency", "latency"}};
  for (auto& m : metric_words) if (said_word(lo, m.first) && std::find(affects.begin(), affects.end(), m.second) == affects.end()) affects.push_back(m.second);
  if (affects.empty()) for (auto* o : found) for (const char* a : o->affects) if (std::find(affects.begin(), affects.end(), a) == affects.end()) affects.push_back(a);
  std::string interaction;
  if (said_word(lo, "competes with") || said_word(lo, "compete with") || said_word(lo, "trades off against") || said_word(lo, "squeezes") ||
      said_word(lo, "crowds out") || said_word(lo, "at the expense of"))
    interaction = "competes_with";
  else if (said_word(lo, "reinforces") || said_word(lo, "complements") || said_word(lo, "compounds with") || said_word(lo, "stacks with") || said_word(lo, "frees"))
    interaction = "reinforces";
  else if (said_word(lo, "independent of") || said_word(lo, "orthogonal to") || said_word(lo, "independently of"))
    interaction = "independent";
  t = ATradeoff();
  for (auto* o : found) t.opts.push_back(o->id);
  t.fidelity = std::move(fidelity); t.basis = std::move(basis); t.affects = std::move(affects); t.interaction = std::move(interaction);
  return true;
}
std::string tradeoff_json(const ATradeoff& t) {
  return "{\"optimizations\":" + str_arr(t.opts) + ",\"fidelity_impact\":\"" + t.fidelity + "\",\"fidelity_basis\":\"" + t.basis + "\",\"affects\":" + str_arr(t.affects) +
         (t.interaction.empty() ? "" : ",\"interaction\":\"" + t.interaction + "\"") + "}";
}
// What a claim about model quality or an optimization's gain rests on: a targeted evaluation on the workload, a public
// benchmark, a vendor's figure, a synthetic benchmark, or nothing stated (unverified). false for other statements.
// evidence_json: as the record writes it.
struct AEvidence { std::string kind, name, claim; };  // claim: gain or quality
bool evidence_of(const std::string& lo, bool tradeoff, const std::vector<Quantity>& qs, AEvidence& ev) {
  bool gain = tradeoff && (std::any_of(qs.begin(), qs.end(), [](const Quantity& q) { return q.delta || q.unit == "x"; }) || said_word(lo, "faster") ||
                           said_word(lo, "speedup") || said_word(lo, "higher throughput") || said_word(lo, "improves") || said_word(lo, "cuts") ||
                           said_word(lo, "reduces") || said_word(lo, "doubles") || said_word(lo, "triples"));
  const bool quality = std::any_of(qs.begin(), qs.end(), [](const Quantity& q) { return q.about == "quality"; }) ||
                       said_word(lo, "eval score") || said_word(lo, "benchmark") || said_word(lo, "benchmarks");
  if (!gain && !quality) return false;
  static const std::pair<const char*, const char*> named[] = {{"mmlu", "MMLU"}, {"humaneval", "HumanEval"}, {"gsm8k", "GSM8K"}, {"mt-bench", "MT-Bench"},
                                                              {"helm", "HELM"}, {"arena", "Arena"}, {"swe-bench", "SWE-bench"}, {"mlperf", "MLPerf"}};
  std::string kind, name;
  for (auto& n : named) if (said_word(lo, n.first)) { name = n.second; kind = "public_benchmark"; break; }
  if (said_word(lo, "our workload") || said_word(lo, "our traffic") || said_word(lo, "production traffic") || said_word(lo, "targeted eval") ||
      said_word(lo, "our eval") || said_word(lo, "internal eval") || said_word(lo, "shadow traffic") || said_word(lo, "replay of") ||
      said_word(lo, "our prompts") || said_word(lo, "workload eval") || said_word(lo, "representative eval"))
    kind = "targeted";
  else if (kind.empty() && (said_word(lo, "public benchmark") || said_word(lo, "leaderboard"))) kind = "public_benchmark";
  else if (kind.empty() && (said_word(lo, "vendor") || said_word(lo, "datasheet") || said_word(lo, "marketing") || said_word(lo, "announcement")))
    kind = "vendor_claim";
  else if (kind.empty() && (said_word(lo, "synthetic") || said_word(lo, "microbenchmark") || said_word(lo, "micro-benchmark")))
    kind = "synthetic";
  if (kind.empty()) kind = "unverified";
  ev.kind = std::move(kind); ev.name = std::move(name); ev.claim = gain ? "gain" : "quality";
  return true;
}
std::string evidence_json(const AEvidence& e) {
  return "{\"kind\":\"" + e.kind + "\"" + (e.name.empty() ? "" : ",\"name\":\"" + e.name + "\"") + ",\"claim\":\"" + e.claim + "\"}";
}
// The conditions a reuse of cached state holds under ("when the model version matches", "for the same prefix", "on the same
// engine"): model_version, prefix, hardware.
std::vector<std::string> match_conditions(const std::string& lo) {
  std::vector<std::string> m;
  if (said_word(lo, "model version") || said_word(lo, "same model") || said_word(lo, "same weights") || said_word(lo, "model revision")) m.push_back("model_version");
  if (said_word(lo, "prefix") || said_word(lo, "same prompt") || said_word(lo, "same context") || said_word(lo, "system prompt")) m.push_back("prefix");
  if (said_word(lo, "same hardware") || said_word(lo, "same gpu") || said_word(lo, "same engine") || said_word(lo, "engine version") || said_word(lo, "gpu type"))
    m.push_back("hardware");
  return m;
}

// ---- standards: the regulations, frameworks and service agreements a statement invokes ----
// PCI DSS, GDPR, HIPAA, SOC 2, ISO 27001, CCPA, SOX, FedRAMP, NIST, WCAG, PSD2, SLA and SLO, by their usual spellings.
std::string standard_of(const std::string& id) {  // canonical entity id -> the standard's name, or ""
  static const std::pair<const char*, const char*> k[] = {
      {"pci", "PCI DSS"}, {"pci-dss", "PCI DSS"}, {"gdpr", "GDPR"}, {"hipaa", "HIPAA"}, {"soc-2", "SOC 2"}, {"soc2", "SOC 2"},
      {"iso-27001", "ISO 27001"}, {"iso-iec-27001", "ISO 27001"}, {"ccpa", "CCPA"}, {"sox", "SOX"}, {"fedramp", "FedRAMP"}, {"nist", "NIST"},
      {"wcag", "WCAG"}, {"psd2", "PSD2"}, {"sla", "SLA"}, {"slas", "SLA"}, {"slo", "SLO"}, {"slos", "SLO"}};
  for (auto& p : k) if (id == p.first) return p.second;
  return "";
}
std::vector<std::string> standards_of(const std::string& text) {
  std::vector<std::string> out;
  std::vector<std::string> w;  // words as written, punctuation trimmed; "PCI-DSS" and "ISO/IEC" split
  std::string cur;
  for (size_t i = 0; i <= text.size(); i++) {
    const char c = i < text.size() ? text[i] : ' ';
    if (isalnum((unsigned char)c)) cur += c;
    else { if (!cur.empty()) w.push_back(cur); cur.clear(); }
  }
  for (size_t i = 0; i < w.size(); i++) {
    const bool upper = w[i].size() > 1 && std::all_of(w[i].begin(), w[i].end(), [](char c) { return isupper((unsigned char)c) || isdigit((unsigned char)c) || c == 's'; });
    if (!upper && !(w[i].size() == 7 && lower(w[i]) == "fedramp")) continue;  // "sla" or "sox" in lower case is a word, not a standard
    std::string id = lower(w[i]);
    if ((id == "pci" && i + 1 < w.size() && lower(w[i + 1]) == "dss") || ((id == "soc" || id == "iso") && i + 1 < w.size() && all_digits(w[i + 1])))
      id += "-" + lower(w[++i]);
    else if (id == "iso" && i + 2 < w.size() && lower(w[i + 1]) == "iec" && all_digits(w[i + 2])) { id += "-" + lower(w[i + 2]); i += 2; }
    std::string s = standard_of(id);
    if (s.empty()) continue;
    if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
  }
  return out;
}

// ---- actors: who owns, approved, flagged, decided, proposed or wrote what a statement says ----
// "Marcus is shipping a 10-minute cache" -> Marcus, owner; "Security (Priya) flagged a PCI rule" -> Priya, flagged_by, of team
// Security; "The proposal was approved by Priya" -> Priya, approver; "Owner: Marcus" -> owner. Names are entity mentions, so
// "We decided" names no one.
struct Actor { std::string name, role, team; };
// A department named alone ("Security", "Legal") is a team; another actor without a type word is a person.
bool department(const std::string& name) {
  static actor::Lazy<const std::set<std::string>> k_;
  const std::set<std::string>& k = k_([] { return std::set<std::string>{"security", "legal", "finance", "ops", "operations", "engineering", "product", "marketing", "sales",
                                          "compliance", "platform", "infra", "infrastructure", "sre", "support", "design", "data", "hr",
                                          "leadership", "management", "procurement", "it", "devops", "secops", "privacy", "risk", "audit"}; });
  return k.count(lower(name)) > 0;
}
std::vector<Actor> actors_of(const std::string& text, const std::string& lo) {
  std::vector<Actor> out;
  auto add = [&](const std::string& name, const char* role, const std::string& team) {
    if (name.empty() || scope_word(name) || unit_word(name) || time_words(name)) return;
    for (auto& a : out) if (a.name == name && a.role == role) return;
    out.push_back({name, role, team});
  };
  auto strip = [](std::string t) { while (!t.empty() && (isspace((unsigned char)t.back()) || t.back() == ')')) t.pop_back(); return t; };
  // "<Name> verb": the mention that ends right before the verb, and the team its parenthesis follows.
  static const std::pair<const char*, const char*> after[] = {
      {" is shipping ", "owner"}, {" ships ", "owner"}, {" will ship ", "owner"}, {" is leading ", "owner"}, {" leads ", "owner"},
      {" will lead ", "owner"}, {" is driving ", "owner"}, {" drives ", "owner"}, {" is responsible for ", "owner"},
      {" is accountable for ", "owner"}, {" is implementing ", "owner"}, {" will implement ", "owner"}, {" is building ", "owner"},
      {" will build ", "owner"}, {" is rolling out ", "owner"}, {" will roll out ", "owner"}, {" will own ", "owner"},
      {" is the owner of ", "owner"}, {" approved ", "approver"}, {" approves ", "approver"}, {" has approved ", "approver"},
      {" signed off ", "approver"}, {" flagged ", "flagged_by"}, {" raised ", "flagged_by"}, {" warned ", "flagged_by"},
      {" reported ", "flagged_by"}, {" noted ", "flagged_by"}, {" pointed out ", "flagged_by"}, {" cautioned ", "flagged_by"},
      {" objected ", "flagged_by"}, {" decided ", "decided_by"}, {" chose ", "decided_by"}, {" proposed ", "proposed_by"},
      {" proposes ", "proposed_by"}, {" suggested ", "proposed_by"}, {" recommended ", "proposed_by"}, {" recommends ", "proposed_by"},
      {" wrote ", "author"}};
  static actor::Lazy<const PhraseIndex> after_ix_;
  const PhraseIndex& after_ix = after_ix_([] { return PhraseIndex(std::begin(after), std::end(after), [](auto& v) { return v.first; }); });
  for (auto& [vi, p] : after_ix.find(lo)) {
    const auto& v = after[vi];
    if (lo.compare(p + strlen(v.first), 3, "by ") == 0) continue;  // "approved by X": the name follows
    const std::string before = strip(text.substr(0, p));
    auto ms = mentions_in(before);
    if (ms.empty()) continue;
    const Mention& m = ms.back();
    if (before.size() < m.text.size() || before.compare(before.size() - m.text.size(), m.text.size(), m.text) != 0) continue;
    // A plural opening the sentence is a common noun, not a name: "Researchers noted", "Customers reported" (but "Marcus").
    const std::string lw = lower(m.name);
    if (m.initial && lw.size() > 3 && lw.back() == 's' && !strchr("uiaos", lw[lw.size() - 2])) continue;
    // The name is the subject only when nothing ties it to an earlier word: "colleagues at Vanderbilt reported" is not
    // Vanderbilt reporting.
    const std::string head = lower(trim(before.substr(0, before.size() - m.text.size())));
    const size_t sp = head.find_last_of(' ');
    const std::string prev = sp == std::string::npos ? head : head.substr(sp + 1);
    static actor::Lazy<const std::set<std::string>> prep_;
    const std::set<std::string>& prep = prep_([] { return std::set<std::string>{"at", "of", "in", "from", "with", "for", "by", "to", "on", "and", "or", "about", "than"}; });
    if (prep.count(prev)) continue;
    std::string team;
    const size_t open = before.size() - m.text.size();
    if (open > 0 && before[open - 1] == '(') {
      auto ts = mentions_in(strip(before.substr(0, open - 1)));
      if (!ts.empty()) team = ts.back().name;
    }
    add(m.name, v.second, team);
  }
  // "verb by <Name>" and "Key: <Name>": the mention that starts right after.
  static const std::pair<const char*, const char*> by[] = {
      {" approved by ", "approver"}, {" signed off by ", "approver"}, {" decided by ", "decided_by"}, {" proposed by ", "proposed_by"},
      {" suggested by ", "proposed_by"}, {" recommended by ", "proposed_by"}, {" flagged by ", "flagged_by"}, {" raised by ", "flagged_by"},
      {" reported by ", "flagged_by"}, {" written by ", "author"}, {" authored by ", "author"}, {" led by ", "owner"},
      {" driven by ", "owner"}, {" shipped by ", "owner"}};
  static const std::pair<const char*, const char*> key[] = {{"owner:", "owner"}, {"dri:", "owner"}, {"decision owner:", "owner"},
                                                            {"approver:", "approver"}, {"approved by:", "approver"}, {"proposed by:", "proposed_by"}};
  auto name_at = [&](size_t from, const char* role) {
    const std::string rest = trim(text.substr(from));
    auto ms = mentions_in("x " + rest);  // a leading word so that a lone name is not taken for a sentence start
    if (!ms.empty() && rest.compare(0, ms[0].text.size(), ms[0].text) == 0) add(ms[0].name, role, "");
  };
  static actor::Lazy<const PhraseIndex> by_ix_;
  const PhraseIndex& by_ix = by_ix_([] { return PhraseIndex(std::begin(by), std::end(by), [](auto& v) { return v.first; }); });
  for (auto& [vi, p] : by_ix.find(lo)) name_at(p + strlen(by[vi].first), by[vi].second);
  for (auto& v : key) if (lo.rfind(v.first, 0) == 0) name_at(strlen(v.first), v.second);
  return out;
}

// ---- source context: which body of knowledge a source belongs to ----
// "Context: Roman history (reference)" -> ("roman history", reference). Without a kind in parentheses, a name about history,
// archives or reference material is a reference context; anything else is operational.
void declared_context(std::string v, std::string& name, std::string& kind) {
  kind = "";
  const size_t open = v.rfind('(');
  if (open != std::string::npos && v.back() == ')') {
    const std::string k = lower(trim(v.substr(open + 1, v.size() - open - 2)));
    if (k == "reference" || k == "historical" || k == "history" || k == "archive" || k == "archival") kind = "reference";
    else if (k == "operational" || k == "engineering" || k == "live") kind = "operational";
    if (!kind.empty()) v = trim(v.substr(0, open));
  }
  name = lower(v);
  if (kind.empty()) {
    const std::string n = " " + name + " ";
    kind = "operational";
    for (const char* w : {" history ", " historical ", " archive ", " archives ", " archival ", " reference "})
      if (n.find(w) != std::string::npos) kind = "reference";
  }
}
// A statement written in the past tense: an auxiliary (was, were, had, did) or a regular past form ("founded", "signed").
bool past_tense(const std::string& text) {
  static actor::Lazy<const std::set<std::string>> aux_;
  const std::set<std::string>& aux = aux_([] { return std::set<std::string>{"was", "were", "had", "did", "became", "began", "fought", "built", "won", "lost", "led",
                                            "fell", "took", "made", "wrote", "ruled", "died", "rose", "grew", "gave", "sent", "held"}; });
  static actor::Lazy<const std::set<std::string>> not_past_;
  const std::set<std::string>& not_past = not_past_([] { return std::set<std::string>{"need", "needed", "speed", "indeed", "embed", "proceed", "exceed", "succeed", "breed", "seed", "feed"}; });
  std::string w;
  for (size_t i = 0; i <= text.size(); i++) {
    const char c = i < text.size() ? (char)tolower((unsigned char)text[i]) : ' ';
    if (isalpha((unsigned char)c)) { w += c; continue; }
    if (aux.count(w) || (w.size() >= 5 && w.compare(w.size() - 2, 2, "ed") == 0 && !not_past.count(w))) return true;
    w.clear();
  }
  return false;
}
// An undeclared prose source reads as a historical account, a reference context of its own, when: it names no engineering
// entity (a service, store, queue, job...), it dates what it says by bare years ("in 1871") and not by ISO dates or clock
// times (as incident notes and logs do), and most of its statements are in the past tense. Anything else is operational.
bool historical(const std::vector<std::string>& claims, const std::vector<std::string>& types, const std::string& text) {
  static actor::Lazy<const std::set<std::string>> eng_;
  const std::set<std::string>& eng = eng_([] { return std::set<std::string>{"service", "api", "datastore", "cache", "queue", "job", "application", "infrastructure", "library", "model", "system", "policy"}; });
  for (auto& t : types) if (eng.count(t)) return false;
  if (claims.size() < 2 || extract_year(text).empty()) return false;
  for (size_t i = 0; i + 1 < text.size(); i++) {
    if (text[i] == ':' && i && isdigit((unsigned char)text[i - 1]) && isdigit((unsigned char)text[i + 1])) return false;  // 03:00
    if (i + 10 <= text.size() && isdigit((unsigned char)text[i]) && isdigit((unsigned char)text[i + 3]) && text[i + 4] == '-' &&
        isdigit((unsigned char)text[i + 5]) && isdigit((unsigned char)text[i + 6]) && text[i + 7] == '-') return false;  // 2024-05-01
  }
  size_t past = 0;
  for (auto& c : claims) past += past_tense(c);
  return past * 2 > claims.size();
}

#include "syncode.cpp"
#include "formats.cpp"

// The analyzer's record, typed: what analyze_typed reads in a source. record_json writes it as the JSON record analyze_impl
// gives; the meaning program's writer (src/sketch.cpp) reads it as it is, without JSON. Figures keep the values the analyzer
// computed (a confidence, a weight, a quantity's value); a reader that wants them as the JSON gives them back rounds them the
// way the JSON writes them (to 2 decimals; to 10 digits).
struct AProv { int line = 0; size_t offset = 0, length = 0; };
struct AActor { std::string name, id, role, team; bool has_team = false; };  // name, team: display names
struct AStmt {
  char bucket = 0;  // 'c' a claim, 'd' a decision, 'k' a caveat, 'x' a line a diff removes, 'q' a question; 0 none
  std::string id, kind, text, origin;  // origin: what the format reader says of where in the structure it stands (JSON)
  std::string modality, negation, status;
  bool has_neg = false, review = false, own_vf = false, has_sup = false;
  std::string valid_from;  // when own_vf; else the record's applies
  double conf = 0;
  Scope scope;
  std::vector<Quantity> qs;
  std::vector<AActor> actors;
  std::vector<std::string> standards, tags, eids;  // tags: the entities' display names; eids: their ids
  bool hb = false, ht = false, he = false;
  ABudget b;
  ATradeoff t;
  AEvidence ev;
  std::string supersedes, change;
  AProv prov;
};
struct ARel {
  std::string id, subject, subject_id, predicate, object, object_id, modality, negation;
  bool reverse = false, has_neg = false, has_match = false;
  double weight = 1;
  std::vector<std::string> match;
  AProv prov;
};
struct AWarn { std::string type; std::vector<std::string> values; AProv prov; };
struct AEnt { std::string id, name, type; std::vector<std::string> aliases, versions; };
struct ARec {
  std::string ref, format, hash, author, applies, ctx_name, ctx_kind, ctx_basis, workspace;
  size_t bytes = 0, boilerplate = 0;
  int lines = 0;
  bool has_ctx_kind = true, removed_listed = false;  // removed_listed: the lines a diff removes are read (a diff's record)
  bool raw_figures = true;  // figures as computed (analyze_typed), not yet as the JSON writes them (a record read from JSON)
  std::vector<AStmt> stmts;  // in the source's order, each in its bucket
  std::vector<ARel> rels;
  std::vector<AWarn> warns;
  std::vector<AEnt> ents;
};

}  // namespace

ARec analyze_typed(const std::string& raw, const std::string& source_ref) {
  ARec rec;
  std::string fmt = detect_format(raw);
  const std::string src = source_ref.empty() ? "source:" + hash(raw) : source_ref;
  // A .syn source (formats.cpp) says its workspace and date on lines of its own, and states one statement per knowledge line.
  const bool syn = syn_source(raw, source_ref);
  SynProgram sp;
  if (syn) { fmt = "syn"; sp = syn_parse(raw); }

  // Normalize: drop boilerplate/blank lines, collapse whitespace, remember original line numbers.
  std::vector<Line> lines;
  std::vector<std::string> removed;
  int no = 0;
  for (size_t p = 0; p <= raw.size(); p++) {  // per line, keeping where each kept byte came from
    const size_t e = std::min(raw.find('\n', p), raw.size());
    no++;
    Line l{"", no, {}};
    size_t sp = std::string::npos;  // start of the pending whitespace run
    for (size_t i = p; i < e; i++) {
      const char c = raw[i];
      if (c == '\r') continue;
      if (isspace((unsigned char)c)) { if (sp == std::string::npos) sp = i; continue; }
      if (sp != std::string::npos && !l.text.empty()) { l.text += ' '; l.pos.push_back(sp); }
      sp = std::string::npos;
      l.text += c; l.pos.push_back(i);
    }
    p = e;
    if (l.text.empty()) continue;
    if (is_boilerplate(l.text)) { removed.push_back(l.text); continue; }
    lines.push_back(std::move(l));
  }

  std::string text_for_ctx;
  for (auto& l : lines) text_for_ctx += l.text + " ";
  const std::vector<Line> no_lines;
  const std::vector<Line>& ctx_lines = syn ? no_lines : lines;  // the lines read for author, date, context and workspace
  std::string author, applies = sp.date;
  int byline_no = 0;  // a "By Name" line is context, not a claim
  for (auto& l : ctx_lines) {
    std::string lo = lower(l.text);
    if (author.empty() && (lo.rfind("author:", 0) == 0 || lo.rfind("from:", 0) == 0))
      author = trim(l.text.substr(l.text.find(':') + 1));
    else if (author.empty() && !(author = byline(l.text)).empty()) byline_no = l.no;
    if (applies.empty() && (lo.rfind("date:", 0) == 0 || lo.rfind("valid from", 0) == 0 || lo.rfind("effective", 0) == 0))
      applies = trim(l.text.substr(l.text.find_first_of(": ") + 1));
  }
  if (applies.empty() && !syn) applies = extract_year(text_for_ctx);
  // The context a source belongs to: declared by a "Context:" or "Domain:" line (itself context, not a claim), else inferred
  // once the statements are read (see source_context).
  std::string ctx_name, ctx_kind;
  int ctx_no = 0;
  for (auto& l : ctx_lines) {
    const std::string lo = lower(l.text);
    if (lo.rfind("context:", 0) != 0 && lo.rfind("domain:", 0) != 0) continue;
    std::string v = trim(l.text.substr(l.text.find(':') + 1));
    if (v.empty()) continue;
    ctx_no = l.no;
    declared_context(v, ctx_name, ctx_kind);
    break;
  }
  // The workspace (namespace) a source belongs to: a "Workspace:", "Namespace:" or "Corpus:" line; "" the default (main).
  std::string workspace = sp.workspace == "main" ? "" : sp.workspace;
  int ws_no = 0;
  for (auto& l : ctx_lines) {
    const std::string lo = lower(l.text);
    if (lo.rfind("workspace:", 0) != 0 && lo.rfind("namespace:", 0) != 0 && lo.rfind("corpus:", 0) != 0) continue;
    std::string v = lower(trim(l.text.substr(l.text.find(':') + 1)));
    for (auto& c : v) if (isspace((unsigned char)c) || c == ':') c = '-';
    if (v.empty()) continue;
    ws_no = l.no;
    if (v != "main") workspace = v;
    break;
  }

  // Prose is split into sentences; structured sources are lowered to one statement per fact they state (formats.cpp).
  std::vector<Piece> pieces;
  std::vector<AWarn>& warn_pre = rec.warns;  // warnings found while reading the format (the record's first)
  {
    const LineIndex li(raw);
    bool jsonl = false;
    if (syn) {
      lower_syn(sp, pieces);
      for (auto& is : sp.issues)  // a line the compiler refuses states nothing: the record warns at it
        warn_pre.push_back({"syn_error", {is.msg}, {is.line, is.a, is.b - is.a}});
    }
    else if (fmt == "empty") {}
    else if (is_diff(raw)) { fmt = "diff"; lower_diff(raw, li, pieces); }
    else if ((fmt == "json" || trim(raw)[0] == '{') && lower_json(raw, li, pieces, jsonl)) fmt = jsonl ? "jsonl" : "json";
    else if (fmt == "json" || trim(raw)[0] == '{') {
      fmt = "text";
      warn_pre.push_back({"malformed_json", {}, {1, 0, raw.size()}});
    }
    else if (table_delimiter(raw) && !log_line_start(trim(raw))) { fmt = "table"; lower_table(raw, li, pieces); }  // a header row first
    else if (fmt == "log" || is_log(raw)) { fmt = "log"; lower_log(raw, li, pieces); }
    else fmt = "text";
    if (fmt == "text") for (auto& s : sentences(lines)) { Piece p; p.s = s; pieces.push_back(p); }
    for (auto& p : pieces)  // a question asks; it states nothing ("Is Ledger DB the bottleneck?")
      if (p.section.empty() && !p.s.text.empty() && p.s.text.back() == '?') p.section = "question";
  }
  // A plain config file ("model: Llama Server" then "max_latency_ms: 250"): its limits are about the thing it names first.
  if (fmt == "text") {
    std::string subject;
    for (auto& p : pieces) {
      const std::string& t = p.s.text;
      const size_t c = t.find(':');
      if (c == std::string::npos) continue;
      const std::string k = lower(trim(t.substr(0, c))), v = trim(t.substr(c + 1));
      if ((k == "model" || k == "service" || k == "deployment" || k == "engine" || k == "endpoint" || k == "system" || k == "server") &&
          !v.empty() && isupper((unsigned char)v[0])) { subject = v; break; }
    }
    if (!subject.empty())
      for (auto& p : pieces) { Quantity q; if (config_budget(p.s.text, q)) p.names.push_back({subject, ""}); }
  }
  std::vector<Sentence> sents;
  for (auto& p : pieces) sents.push_back(p.s);

  std::set<std::string> seen;
  std::vector<std::string> claim_texts;

  auto context_line = [&](const Sentence& s) {  // author, date and byline lines are context, not claims
    const std::string lo = lower(s.text);
    return lo.rfind("author:", 0) == 0 || lo.rfind("date:", 0) == 0 || lo.rfind("from:", 0) == 0 || s.line == byline_no || (ctx_no && s.line == ctx_no) || (ws_no && s.line == ws_no);
  };
  // Entities of the whole record first, so a name without a type word links to the typed entity named elsewhere in the source.
  struct Ent { std::string name, type; std::vector<std::string> aliases, versions; };
  std::map<std::string, Ent> ents;  // canonical id -> entity
  std::map<std::string, std::string> link;  // id of a name without a type word -> id of the one typed entity with that base
  std::set<std::string> kept;  // mentions (as written) that name entities
  std::vector<std::vector<Actor>> acts(sents.size());  // per sentence
  std::vector<std::vector<Mention>> ments(sents.size());  // per sentence: its mentions (kernel 1)
  std::vector<Found> found(sents.size());  // per sentence: the relation it states, if any (kernel 2)
  std::set<std::string> persons, teams;  // ids of actors without a type word: people, and departments or teams named in parentheses
  {
    std::vector<Mention> all;
    std::set<std::string> structural;  // ids the structure names: entities whatever their spelling
    // Kernel 1: every sentence's mentions, in parallel (kept for the statement kernel below).
    actor::parallel_for(sents.size(), 16, [&](size_t b, size_t e) {
      for (size_t i = b; i < e; i++)
        if (!(context_line(sents[i]) && pieces[i].origin.empty()) && !pieces[i].structural) {
          ments[i] = mentions_in(sents[i].text.substr(pieces[i].prefix));
          for (auto& m : ments[i]) { m.id = canon_id(m.name); m.base = canon_base(m.name); }  // once per mention, in the kernel
        }
    });
    for (size_t i = 0; i < sents.size(); i++) {
      const Sentence& s = sents[i];
      if (context_line(s) && pieces[i].origin.empty()) continue;
      if (!pieces[i].structural) all.insert(all.end(), ments[i].begin(), ments[i].end());
      for (auto& [n, ty] : pieces[i].names) {
        auto ms = mentions_in(n);
        Mention m = ms.size() == 1 && ms[0].text == n ? ms[0] : Mention{n, n, "", false};
        m.initial = false;
        m.id = canon_id(m.name); m.base = canon_base(m.name);
        all.push_back(m);
        structural.insert(m.id);
      }
    }
    // A capitalized word that only ever starts a sentence ("Latency was...", "Do not...") is an ordinary word, not a name,
    // unless it is written like one (API, PostgreSQL, S3). Region and platform words are scope, not entities.
    std::set<std::string> mid;  // ids named mid-sentence, as a relation end, or as the base of a typed name ("Ledger" of "Ledger DB")
    for (auto& m : all) { if (!m.initial) mid.insert(m.id); if (!m.base.empty()) mid.insert(m.base); }
    // Kernel 2: every sentence's relation and actors, in parallel; merged in sentence order.
    auto prose = [&](size_t i) { return !((context_line(sents[i]) && pieces[i].origin.empty()) || pieces[i].structural || pieces[i].section == "question"); };
    actor::parallel_for(sents.size(), 16, [&](size_t b, size_t e) {
      for (size_t i = b; i < e; i++) {
        if (!prose(i)) continue;
        const std::string lo = lower(sents[i].text);
        found[i] = find_rel(sents[i].text, lo);
        acts[i] = actors_of(sents[i].text, lo);
      }
    });
    for (size_t i = 0; i < sents.size(); i++) {
      if (!prose(i)) continue;
      const Found& f = found[i];
      if (f.rel) { mid.insert(canon_id(f.subj)); mid.insert(canon_id(f.obj)); }
      for (auto& a : acts[i]) {  // actors and their teams are names wherever they stand
        mid.insert(canon_id(a.name));
        (department(a.name) ? teams : persons).insert(canon_id(a.name));
        if (!a.team.empty()) { mid.insert(canon_id(a.team)); teams.insert(canon_id(a.team)); }
      }
    }
    auto keep = [&](const Mention& m) {
      if (structural.count(m.id)) return true;
      if (scope_word(m.name) || unit_word(m.name) || log_level(m.name)) return false;
      if (!m.initial || mid.count(m.id)) return true;
      for (size_t i = 1; i < m.name.size(); i++) if (isupper((unsigned char)m.name[i]) || isdigit((unsigned char)m.name[i])) return true;
      return false;
    };
    all.erase(std::remove_if(all.begin(), all.end(), [&](const Mention& m) { return !keep(m); }), all.end());
    for (auto& m : all) kept.insert(m.text);
    std::map<std::string, std::set<std::string>> typed_by_base;
    for (auto& m : all) if (!m.base.empty()) typed_by_base[m.base].insert(m.id);
    for (auto& m : all) {
      std::string id = m.id;
      if (id.empty()) continue;
      auto t = typed_by_base.find(id);
      if (t != typed_by_base.end() && t->second.size() == 1 && entity_type(m.name).empty()) { link[id] = *t->second.begin(); id = link[id]; }
      Ent& e = ents[id];
      // Display name: the first form with its type word and capitals, else the first form seen.
      const bool better = e.name.empty() || (canon_id(e.name) != id && m.id == id) || (islower((unsigned char)e.name[0]) && isupper((unsigned char)m.name[0]) && m.id == id);
      if (better) e.name = m.name;
      if (e.type.empty()) e.type = entity_type(m.name);
      if (std::find(e.aliases.begin(), e.aliases.end(), m.text) == e.aliases.end()) e.aliases.push_back(m.text);
      if (!m.version.empty() && std::find(e.versions.begin(), e.versions.end(), m.version) == e.versions.end()) e.versions.push_back(m.version);
    }
    for (auto& p : pieces)
      for (auto& [n, ty] : p.names) {
        if (ty.empty()) continue;
        auto e = ents.find(canon_id(n));
        if (e != ents.end() && e->second.type.empty()) e->second.type = ty;
      }
    for (auto& kv : ents) {
      if (!kv.second.type.empty()) continue;
      if (!standard_of(kv.first).empty()) kv.second.type = "standard";
      else if (teams.count(kv.first)) kv.second.type = "team";
      else if (persons.count(kv.first)) kv.second.type = "person";
    }
  }
  auto id_of = [&](const std::string& name) { std::string id = canon_id(name); auto l = link.find(id); return l == link.end() ? id : l->second; };
  auto display = [&](const std::string& name) { auto e = ents.find(id_of(name)); return e == ents.end() ? name : e->second.name; };

  // Dedupe within a source (and section), in order: the first of equal statements is the one kept.
  std::vector<char> live(sents.size(), 0);
  for (size_t si = 0; si < sents.size(); si++) {
    if (context_line(sents[si]) && pieces[si].origin.empty()) continue;
    live[si] = seen.insert(pieces[si].section + "|" + lower(sents[si].text)).second;
  }
  // Kernel 3: every statement (claim, decision, caveat, question or removed line), its relation and its warning, typed, in
  // parallel; gathered into the record in sentence order.
  struct Out { AStmt st; bool has_rel = false, has_warn = false; ARel rel; AWarn warn; };
  auto outs = actor::parallel_map<Out>(sents.size(), 8, [&](size_t si) {
    Out o;
    const Sentence& s = sents[si];
    const Piece& pc = pieces[si];
    if (!live[si]) return o;
    std::string lo = lower(s.text);
    AStmt& st = o.st;
    st.id = hash(src + "|" + (pc.section == "removed" ? "-|" : "") + s.text);
    st.prov = {s.line, s.offset, s.length};
    st.text = s.text;
    st.origin = pc.origin;
    // entities of the sentence: display names and ids, in order of first mention
    auto add_ent = [&](const std::string& name) {
      std::string id = id_of(name);
      if (id.empty() || !ents.count(id) || std::find(st.eids.begin(), st.eids.end(), id) != st.eids.end()) return;
      st.eids.push_back(id); st.tags.push_back(display(name));
    };
    for (auto& [n, ty] : pc.names) add_ent(n);  // the structure's names first (a row's key leads)
    if (!pc.structural)
      for (auto& m : ments[si]) if (kept.count(m.text)) add_ent(m.name);

    if (pc.section == "question") { st.bucket = 'q'; return o; }  // asked, not stated: no confidence, modality or relation

    bool is_decision = has(lo, "decided") || has(lo, "we chose") || has(lo, "rejected") || has(lo, "because") ||
                       has(lo, "instead of") || has(lo, "rationale") || has(lo, "we will ") || starts_word(lo, "decision:");
    bool is_caveat = has(lo, "however") || has(lo, "assum") || has(lo, "unless") || has(lo, "except") ||
                     has(lo, "may not") || has(lo, "approximately") || has(lo, "estimated") || has(lo, "caveat") ||
                     has(lo, "might") || has(lo, "if ");
    bool hedge = has_word(lo, "may ", false) || has(lo, "might") || has(lo, "approximately") || has(lo, "estimated") ||
                 has(lo, "reportedly") || has(lo, "possibly") || has_word(lo, "about ", true);
    bool deprecated = (has(lo, "deprecated") || has(lo, "superseded") || has(lo, "obsolete") || has(lo, "outdated")) && !negation_of(lo);

    const char* modality = modality_of(lo, is_decision && !is_caveat, is_caveat && !is_decision);
    Scope scope = scope_of(s.text);
    if (pc.has_scope) merge_scope(scope, pc.scope);
    const char* negation = negation_of(lo);
    auto quantities = quantities_of(s.text);
    Quantity cfg;
    const bool config = quantities.size() <= 1 && config_budget(s.text, cfg);
    if (config) quantities = {cfg};
    st.hb = !(pc.section == "removed" && !config) && budget_of(lo, quantities, config, st.b);
    if (st.hb && strcmp(modality, "caveat")) modality = "rule";  // a budget is a limit: the rule checker holds figures to it
    st.ht = tradeoff_of(lo, st.t);
    st.he = evidence_of(lo, st.ht, quantities, st.ev);
    st.standards = standards_of(s.text);
    std::vector<Actor> actors = acts[si];
    if (!author.empty() && (!strcmp(modality, "decided") || !strcmp(modality, "proposal")) &&
        std::none_of(actors.begin(), actors.end(), [&](const Actor& a) { return a.role == "author"; }))
      actors.push_back({author, "author", ""});

    if (Found f = pc.rel.rel ? pc.rel : pc.structural ? Found{} : found[si]; f.rel && pc.section.empty()) {
      if (f.negation && !negation) negation = f.negation;
      // Strength: an explicit statement is 1; a hedged one 0.6; a proposal or a possibility 0.5.
      double weight = hedge ? 0.6 : 1.0;
      if (!strcmp(modality, "proposal") || !strcmp(modality, "hypothetical")) weight = std::min(weight, 0.5);
      ARel& r = o.rel;
      o.has_rel = true;
      r.id = st.id;
      r.subject = display(f.subj); r.subject_id = id_of(f.subj);
      r.predicate = f.rel->pred;
      r.object = display(f.obj); r.object_id = id_of(f.obj);
      r.reverse = f.rel->passive;
      r.weight = weight;
      r.modality = modality;
      r.has_neg = f.negation != nullptr;
      if (f.negation) r.negation = f.negation;
      r.has_match = !strcmp(f.rel->pred, "reuses_state_from") || !strcmp(f.rel->pred, "invalidates_cache_of");
      if (r.has_match) r.match = match_conditions(lo);
      r.prov = st.prov;
    }

    auto missing = numbers_missing_unit(s.text);
    missing.erase(std::remove_if(missing.begin(), missing.end(), [&](const std::string& n) {  // scores and config limits have their unit
      return config || std::any_of(quantities.begin(), quantities.end(), [&](const Quantity& q) { return q.unit == "score" && q.text == n; }); }), missing.end());
    if (!missing.empty() && strcmp(pc.change, "retraction")) {  // (a retraction cites the removed line, which warns already)
      o.has_warn = true;
      o.warn = {"missing_unit_or_scope", missing, st.prov};
    }

    st.kind = is_decision ? "decision" : (is_caveat ? "caveat" : "claim");
    double conf = 0.8;
    if ((fmt == "table" || fmt == "json" || fmt == "jsonl" || fmt == "log" || fmt == "syn") && !pc.prose) conf = 0.9;
    if (hedge) conf -= 0.25;
    if (!missing.empty()) conf -= 0.1;
    if (s.text.size() < 15) conf -= 0.1;
    if (conf < 0.1) conf = 0.1;
    if (pc.conf >= 0) conf = pc.conf;  // a .syn line that states its own
    st.conf = conf;
    st.status = deprecated ? "deprecated" : "active";
    st.review = hedge || deprecated || !missing.empty();
    st.modality = modality;
    st.has_neg = negation != nullptr;
    if (negation) st.negation = negation;
    st.scope = std::move(scope);
    st.qs = std::move(quantities);
    for (auto& a : actors) st.actors.push_back({display(a.name), id_of(a.name), a.role, a.team.empty() ? std::string() : display(a.team), !a.team.empty()});
    if (pc.supersedes >= 0) { st.has_sup = true; st.supersedes = hash(src + "|-|" + pieces[pc.supersedes].s.text); st.change = pc.change; }
    st.bucket = pc.section == "removed" ? 'x' : is_decision ? 'd' : is_caveat ? 'k' : 'c';
    return o;
    });
  for (size_t si = 0; si < sents.size(); si++) {
    Out& o = outs[si];
    if (o.has_rel) rec.rels.push_back(std::move(o.rel));
    if (o.has_warn) rec.warns.push_back(std::move(o.warn));
    if (!o.st.bucket) continue;
    if (o.st.bucket != 'q' && o.st.bucket != 'x') claim_texts.push_back(sents[si].text);
    rec.stmts.push_back(std::move(o.st));
  }

  std::string ctx_basis = "declared";
  if (ctx_name.empty()) {
    ctx_basis = "inferred";
    std::vector<std::string> types;
    for (auto& kv : ents) types.push_back(kv.second.type);
    if (fmt == "text" && historical(claim_texts, types, text_for_ctx)) { ctx_name = "history"; ctx_kind = "reference"; }
    else { ctx_name = "default"; ctx_kind = "operational"; }
  }
  for (auto& kv : ents)
    rec.ents.push_back({kv.first, std::move(kv.second.name), kv.second.type.empty() ? std::string("unknown") : std::move(kv.second.type),
                        std::move(kv.second.aliases), std::move(kv.second.versions)});
  rec.ref = src; rec.format = fmt; rec.hash = hash(raw); rec.bytes = raw.size(); rec.lines = no;
  rec.author = author; rec.applies = applies;
  rec.ctx_name = ctx_name; rec.ctx_kind = ctx_kind; rec.ctx_basis = ctx_basis;
  rec.workspace = workspace; rec.boilerplate = removed.size();
  rec.removed_listed = fmt == "diff";
  return rec;
}

// The record as JSON (what analyze_impl gives).
std::string record_json(const ARec& r) {
  const std::string src = esc(r.ref);
  auto prov = [&](const AProv& p) {
    return "{\"source_ref\":\"" + src + "\",\"line\":" + std::to_string(p.line) + ",\"offset\":" + std::to_string(p.offset) + ",\"length\":" + std::to_string(p.length) + "}";
  };
  std::string claims = "[", decisions = "[", caveats = "[", rels = "[", warnings = "[", questions = "[", removed_st = "[";
  std::vector<const std::string*> claim_texts;
  auto add = [](std::string& list, const std::string& x) { if (list.size() > 1) list += ","; list += x; };
  for (const AWarn& w : r.warns) add(warnings, "{\"type\":\"" + w.type + "\",\"values\":" + str_arr(w.values) + ",\"provenance\":" + prov(w.prov) + "}");
  for (const ARel& x : r.rels) {
    char wb[16]; snprintf(wb, sizeof wb, "%.2f", x.weight);
    add(rels, "{\"id\":\"" + x.id + "\",\"subject\":\"" + esc(x.subject) + "\",\"subject_id\":\"" + esc(x.subject_id) +
              "\",\"predicate\":\"" + x.predicate + "\",\"object\":\"" + esc(x.object) + "\",\"object_id\":\"" + esc(x.object_id) +
              "\",\"direction\":\"" + (x.reverse ? "reverse" : "forward") + "\",\"weight\":" + wb + ",\"modality\":\"" + x.modality +
              "\",\"polarity\":\"" + (x.has_neg ? "negative" : "positive") + "\"" +
              (x.has_neg ? ",\"negation\":\"" + x.negation + "\"" : "") +
              (x.has_match ? ",\"match\":" + str_arr(x.match) : "") +
              ",\"provenance\":" + prov(x.prov) + "}");
  }
  for (const AStmt& st : r.stmts) {
    const std::string origin = st.origin.empty() ? "" : ",\"origin\":" + st.origin;
    if (st.bucket == 'q') {
      add(questions, "{\"id\":\"" + st.id + "\",\"question\":\"" + esc(st.text) + "\",\"tags\":" + str_arr(st.tags) + ",\"entity_ids\":" + str_arr(st.eids) +
                     origin + ",\"provenance\":" + prov(st.prov) + "}");
      continue;
    }
    std::string actors;
    if (!st.actors.empty()) {
      actors = ",\"actors\":[";
      for (size_t i = 0; i < st.actors.size(); i++) {
        const AActor& a = st.actors[i];
        actors += std::string(i ? "," : "") + "{\"name\":\"" + esc(a.name) + "\",\"id\":\"" + esc(a.id) + "\",\"role\":\"" + a.role + "\"" +
                  (a.has_team ? ",\"team\":\"" + esc(a.team) + "\"" : "") + "}";
      }
      actors += "]";
    }
    char cb[16]; snprintf(cb, sizeof cb, "%.2f", st.conf);
    std::string rec = "{\"id\":\"" + st.id + "\",\"kind\":\"" + st.kind + "\",\"claim\":\"" + esc(st.text) +
                      "\",\"confidence\":" + cb + ",\"valid_from\":\"" + esc(st.own_vf ? st.valid_from : r.applies) + "\",\"status\":\"" +
                      st.status + "\",\"review_needed\":" + (st.review ? "true" : "false") +
                      ",\"modality\":\"" + st.modality + "\",\"polarity\":\"" + (st.has_neg ? "negative" : "positive") + "\"" +
                      (st.has_neg ? ",\"negation\":\"" + st.negation + "\"" : "") + ",\"scope\":" + scope_json(st.scope) +
                      (st.qs.empty() ? "" : ",\"quantities\":" + quantities_json(st.qs)) + actors +
                      (st.standards.empty() ? "" : ",\"standards\":" + str_arr(st.standards)) +
                      (st.hb ? ",\"budget\":" + budget_json(st.b) : "") + (st.ht ? ",\"tradeoff\":" + tradeoff_json(st.t) : "") +
                      (st.he ? ",\"evidence\":" + evidence_json(st.ev) : "") +
                      ",\"tags\":" + str_arr(st.tags) +
                      ",\"entity_ids\":" + str_arr(st.eids) + origin +
                      (st.has_sup ? ",\"supersedes\":\"" + st.supersedes + "\",\"change\":\"" + st.change + "\"" : "") +
                      ",\"provenance\":" + prov(st.prov) + "}";
    switch (st.bucket) {
      case 'x': add(removed_st, rec); break;
      case 'd': add(decisions, rec); claim_texts.push_back(&st.text); break;
      case 'k': add(caveats, rec); claim_texts.push_back(&st.text); break;
      default: add(claims, rec); claim_texts.push_back(&st.text); break;
    }
  }
  claims += "]"; decisions += "]"; caveats += "]"; rels += "]"; warnings += "]"; questions += "]"; removed_st += "]";

  std::string exec = claim_texts.empty() ? "" : *claim_texts[0];
  std::string detail;
  for (size_t i = 0; i < claim_texts.size() && i < 5; i++) detail += (i ? " " : "") + *claim_texts[i];

  std::string entities = "[";
  for (const AEnt& e : r.ents)
    add(entities, "{\"id\":\"" + esc(e.id) + "\",\"name\":\"" + esc(e.name) + "\",\"type\":\"" + e.type +
                  "\",\"aliases\":" + str_arr(e.aliases) + (e.versions.empty() ? "" : ",\"versions\":" + str_arr(e.versions)) + "}");
  entities += "]";
  std::string out = "{\"source\":{\"ref\":\"" + src + "\",\"format\":\"" + r.format + "\",\"hash\":\"" + r.hash +
                    "\",\"bytes\":" + std::to_string(r.bytes) + ",\"lines\":" + std::to_string(r.lines) +
                    ",\"author\":\"" + esc(r.author) + "\",\"applies\":\"" + esc(r.applies) +
                    "\",\"context\":{\"name\":\"" + esc(r.ctx_name) + "\",\"kind\":\"" + r.ctx_kind + "\",\"basis\":\"" + r.ctx_basis + "\"}" +
                    (r.workspace.empty() ? "" : ",\"workspace\":\"" + esc(r.workspace) + "\"") +
                    ",\"boilerplate_removed\":" + std::to_string(r.boilerplate) + ",\"analyzer\":\"" + kAnalyzerVersion +
                    "\",\"schema_version\":\"" + kSchemaVersion + "\"},";
  out += "\"summary\":{\"executive\":\"" + esc(exec) + "\",\"detail\":\"" + esc(detail) + "\"},";
  out += "\"claims\":" + claims + ",\"decisions\":" + decisions + ",\"caveats\":" + caveats +
         ",\"entities\":" + entities + ",\"relationships\":" + rels + ",\"questions\":" + questions +
         (r.format == "diff" ? ",\"removed\":" + removed_st : "") + ",\"warnings\":" + warnings + "}";
  return out;
}

std::string analyze_impl(const std::string& raw, const std::string& source_ref) { return record_json(analyze_typed(raw, source_ref)); }

#include "reason.cpp"
#include "golden.cpp"
#include "synlang.cpp"
#include "record.cpp"
#include "crypto.cpp"
#include "qpu.cpp"
#include "qreason.cpp"
#include "qpipe.cpp"
#include "engine.cpp"
#include "progcore.cpp"
#include "synaptic.cpp"
#include "prose.cpp"
#include "stream.cpp"
#include "image.cpp"
#include "sketch.cpp"
#include "conforma.cpp"

extern "C" {
static std::string g_out;

// Returns pointer to a NUL-terminated JSON string valid until the next call.
const char* meaning_analyze(const char* text, const char* source_ref) {
  g_out = analyze_impl(text ? text : "", source_ref ? source_ref : "");
  return g_out.c_str();
}
}

#ifdef MEANING_MAIN
#include <iostream>
#include <sstream>
// `meaning [ref] < text` analyzes. `meaning --reason < script` runs reasoning ops, one per line ("op<TAB>args"; \n, \t, \\ are unescaped), one JSON line out each.
int main(int argc, char** argv) {
  if (argc > 1 && std::string(argv[1]) == "--reason") {
    for (std::string line; std::getline(std::cin, line);) {
      std::string u;
      for (size_t i = 0; i < line.size(); i++) {
        if (line[i] == '\\' && i + 1 < line.size()) { char c = line[++i]; u += c == 'n' ? '\n' : c == 't' ? '\t' : c; }
        else u += line[i];
      }
      size_t t = u.find('\t');
      std::cout << meaning_reason(u.substr(0, t).c_str(), t == std::string::npos ? "" : u.substr(t + 1).c_str()) << "\n";
    }
    return 0;
  }
  std::stringstream ss;
  ss << std::cin.rdbuf();
  std::cout << meaning_analyze(ss.str().c_str(), argc > 1 ? argv[1] : "") << "\n";
}
#endif
