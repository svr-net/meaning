// Meaning pipeline core: inspect -> normalize -> extract -> JSON records with provenance.
// Build to WebAssembly with build.sh (emcc); build natively with `g++ -DMEANING_MAIN` for tests.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

// Recorded in every record (source.analyzer) and commit, so records from an older analyzer can be told apart and re-analysed
// from their stored sources. Bump it whenever analyzer output changes: tests/test.mjs pins the output to this version.
constexpr const char* kAnalyzerVersion = "4";
// The shape of a record (which fields exist and what they mean), recorded as source.schema_version. Readers use it to tell
// records apart: schema 1 had entity names only; schema 2 adds canonical entities, modality, scope and typed relations.
constexpr const char* kSchemaVersion = "2";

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
  char b[20];
  snprintf(b, sizeof b, "%016llx", (unsigned long long)h);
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
  static const std::set<std::string> k = {"mr", "mrs", "dr", "prof", "st", "jr", "sr", "mt", "gen", "col", "sgt", "capt", "rev",
                                          "hon", "vs", "approx", "fig", "inc", "ltd", "corp", "dept", "vol", "cf"};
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
    for (size_t i = 0; i < l.text.size(); i++) {
      cur += l.text[i];
      bool end = l.text[i] == '.' || l.text[i] == '!' || l.text[i] == '?' || l.text[i] == ';';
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
  static const std::set<std::string> k = {"a", "an", "the", "this", "that", "these", "those", "it", "its", "we", "our", "us",
                                          "they", "their", "he", "she", "his", "her", "i", "you", "your", "however", "also",
                                          "but", "and", "or", "if", "when", "while", "then", "so", "thus", "there", "here",
                                          // prepositions, wh-words and quantifiers that open a sentence ("For more...", "In 2020...")
                                          "for", "in", "on", "at", "of", "to", "from", "with", "by", "as", "after", "before", "since",
                                          "during", "although", "because", "what", "why", "how", "which", "who", "where", "each",
                                          "every", "all", "some", "many", "most", "no", "not", "yes", "my", "me", "him", "them"};
  size_t ap = std::min(w.find('\''), w.find("\xE2\x80\x99"));  // a contraction of one: "I'll", "It’s", "We've"
  return k.count(lower(w.substr(0, ap))) > 0;
}

// ---- entities: mentions, canonical ids and types ----
// A mention is a name as written in one sentence. Its canonical id ignores case, separators and abbreviations ("Checkout Svc",
// "checkout-service" and "checkout_service" are all checkout-service) and version tokens ("Checkout Service v2.4"); the version
// is kept separately. A name without a type word ("v2.4 checkout") is linked to the one typed entity with the same base
// ("checkout" -> checkout-service) when there is exactly one, in the record here and across records in the reasoner.
struct Mention { std::string name, text, version; bool initial = false; };  // initial: one word, first in its sentence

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
      {"model", "model"},       {"flow", "process"},      {"process", "process"},    {"library", "library"},  {"sdk", "library"}};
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
std::string entity_type(const std::string& name) { auto w = name_words(name); return w.empty() ? "" : type_of_head(w.back()); }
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

std::vector<Mention> mentions_in(const std::string& s) {
  std::vector<Mention> out;
  std::vector<std::string> ws;  // words with trailing punctuation stripped, and whether each ended a clause
  std::vector<bool> stops;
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
      while (!w.empty() && (w[0] == '`' || w[0] == '"' || w[0] == '(')) { w.erase(0, 1); more = true; }
      if (u3(w, 0, {0x98, 0x9C})) { w.erase(0, 3); more = true; }
    }
    stops.push_back(stop);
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
               (stops[k] == false)) {  // "v2.4 checkout" or "v2.4 checkout service"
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
    if (cap) { if (cur.empty()) cur_first = k == 0; else cur += ' '; cur += w; words++; if (stops[k]) flush(); }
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
    {" measures ", "measures", false},           {" monitors ", "measures", false}};

// "no longer depends on", "never calls", "does not use" (the verb is matched without "does"): a negated relation is no edge.
bool negated_before(const std::string& lo, size_t p) {
  const std::string pre = " " + lo.substr(p >= 14 ? p - 14 : 0, p >= 14 ? 14 : p) + " ";
  for (const char* n : {" no longer", " never", " not", "n't", " no"})
    if (pre.size() >= strlen(n) + 1 && pre.compare(pre.size() - strlen(n) - 1, strlen(n), n) == 0) return true;
  return false;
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
// time_window, region, environment, population and condition, each only when the sentence says so. Two claims that seem to
// contradict often apply to different slices; the reasoner compares these to tell a contradiction from a context difference.
struct Scope { std::string time, region, env, pop, cond; };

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
  static const std::set<std::string> u = {"ms", "s", "sec", "secs", "seconds", "min", "mins", "minutes", "hours", "days", "kb", "mb", "gb", "tb", "usd",
                                          "eur", "users", "requests", "rps", "qps", "items", "rows", "nodes", "jobs", "errors", "%", "percent", "x"};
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
  static const std::set<std::string> codes = {"EU", "US", "USA", "UK", "APAC", "EMEA", "LATAM", "AMER", "ANZ", "DACH", "MENA"};
  static const std::set<std::string> places = {"Europe", "Asia", "Africa", "Oceania", "Germany", "France", "Spain", "Italy", "Netherlands", "Ireland",
                                               "Poland", "Sweden", "Norway", "Denmark", "Finland", "Switzerland", "Austria", "Belgium", "Portugal",
                                               "Japan", "China", "India", "Singapore", "Australia", "Canada", "Mexico", "Brazil", "Korea", "Indonesia"};
  for (size_t k = 0; k < raw.size(); k++) {
    const std::string& x = raw[k];
    if (codes.count(x)) add(sc.region, x == "USA" ? "US" : x);
    else if (places.count(x)) add(sc.region, x);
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

  // population: "<up to two modifiers> users|customers|...", else platforms and segments named alone.
  static const std::set<std::string> who = {"users", "customers", "tenants", "accounts", "subscribers", "merchants", "clients", "visitors", "buyers", "shoppers"};
  static const std::set<std::string> plat = {"ios", "android", "mobile", "desktop", "tablet", "safari", "chrome", "firefox", "guest", "guests",
                                             "anonymous", "logged-in", "enterprise", "premium", "free-tier", "trial"};
  static const std::set<std::string> skip = {"the", "a", "an", "all", "some", "our", "their", "for", "of", "to", "most", "many", "new", "these", "those",
                                             "with", "by", "in", "on", "and", "or"};
  bool phrase = false;
  for (size_t k = 0; k < w.size(); k++) {
    if (!who.count(w[k])) continue;
    size_t a = k;
    while (a > 0 && k - a < 2 && !skip.count(w[a - 1]) && !all_digits(w[a - 1]) && !codes.count(raw[a - 1]) && !places.count(raw[a - 1])) a--;
    if (a > 0 && w[a - 1] == "new" && a == k) a--;  // "new users" is a segment
    std::string ph;
    for (size_t i = a; i <= k; i++) ph += (ph.empty() ? "" : " ") + (plat.count(w[i]) && w[i] != "mobile" && w[i] != "desktop" ? raw[i] : w[i]);
    if (a < k || w[k] != "users") { add(sc.pop, ph); phrase = true; }
  }
  if (!phrase)
    for (size_t k = 0; k < w.size(); k++) {
      if (!plat.count(w[k])) continue;
      std::string v = w[k] == "guests" ? "guest" : w[k];
      if (v == "ios") v = "iOS"; else if (v == "android") v = "Android"; else if (v == "safari") v = "Safari";
      else if (v == "chrome") v = "Chrome"; else if (v == "firefox") v = "Firefox";
      add(sc.pop, v);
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

// A name that is only a region or a platform ("EU", "Germany", "Safari"): scope, not an entity.
bool scope_word(const std::string& name) {
  static const std::set<std::string> k = {"EU", "US", "USA", "UK", "APAC", "EMEA", "LATAM", "AMER", "ANZ", "DACH", "MENA", "Europe", "Asia", "Africa",
                                          "Oceania", "Germany", "France", "Spain", "Italy", "Netherlands", "Ireland", "Poland", "Sweden", "Norway",
                                          "Denmark", "Finland", "Switzerland", "Austria", "Belgium", "Portugal", "Japan", "China", "India", "Singapore",
                                          "Australia", "Canada", "Mexico", "Brazil", "Korea", "Indonesia", "North America", "South America",
                                          "Latin America", "iOS", "Android", "Safari", "Chrome", "Firefox", "QA", "UAT"};
  return k.count(name) > 0;
}

std::string scope_json(const Scope& sc) {
  std::string o = "{";
  auto f = [&](const char* k, const std::string& v) { if (!v.empty()) { if (o.size() > 1) o += ","; o += "\"" + std::string(k) + "\":\"" + esc(v) + "\""; } };
  f("time_window", sc.time); f("region", sc.region); f("environment", sc.env); f("population", sc.pop); f("condition", sc.cond);
  return o + "}";
}

// Ends of a relation: the nearest entity before the verb and after it (scope words such as EU are not entities).
std::string last_entity(const std::string& s) {
  auto e = mentions_in(s);
  for (size_t i = e.size(); i-- > 0;) if (!scope_word(e[i].name)) return e[i].name;
  return "";
}
std::string first_entity(const std::string& s) {
  for (auto& m : mentions_in(s)) if (!scope_word(m.name)) return m.name;
  return "";
}

// The sentence's relation, if any: the first verb of RELS it contains with an entity on each side, unless negated.
struct Found { const Rel* rel = nullptr; std::string subj, obj; };
Found find_rel(const std::string& text, const std::string& lo) {
  Found f;
  for (auto& r : RELS) {
    size_t p = lo.find(r.verb);
    if (p == std::string::npos) continue;
    if (negated_before(lo, p)) return f;  // "no longer depends on": not a relation
    std::string left = last_entity(text.substr(0, p)), right = first_entity(text.substr(p + strlen(r.verb)));
    if (left.empty() || right.empty()) continue;
    f.rel = &r; f.subj = r.passive ? right : left; f.obj = r.passive ? left : right;
    return f;
  }
  return f;
}

std::vector<std::string> numbers_missing_unit(const std::string& s) {
  std::vector<std::string> out;
  static const char* units[] = {"%", "ms", "s ", "sec", "min", "hour", "day", "week", "month", "year", "kb", "mb",
                                "gb", "tb", "usd", "eur", "$", "users", "requests", "percent", "x ", "items",
                                "rows", "nodes", "ms.", "s.", "s,"};
  std::string l = lower(s);
  for (size_t i = 0; i < l.size();) {
    if (isdigit((unsigned char)l[i]) && (i == 0 || !isalnum((unsigned char)l[i - 1]))) {
      size_t j = i;
      while (j < l.size() && (isdigit((unsigned char)l[j]) || l[j] == '.' || l[j] == ',')) j++;
      std::string num = l.substr(i, j - i);
      while (!num.empty() && (num.back() == '.' || num.back() == ',')) num.pop_back();
      std::string after = trim(l.substr(j, 12)) + " ";
      std::string before = i > 0 ? l.substr(i >= 2 ? i - 2 : 0, i >= 2 ? 2 : 1) : "";
      bool unit = before.find('$') != std::string::npos;
      for (auto u : units) if (after.compare(0, strlen(u), u) == 0 || after.find(u) == 0) unit = true;
      bool year = num.size() == 4 && (num[0] == '1' || num[0] == '2');
      bool alpha_after = j < l.size() && isalpha((unsigned char)l[j]);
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

}  // namespace

std::string analyze_impl(const std::string& raw, const std::string& source_ref) {
  const std::string fmt = detect_format(raw);
  const std::string src = source_ref.empty() ? "source:" + hash(raw) : source_ref;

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
  std::string author, applies;
  int byline_no = 0;  // a "By Name" line is context, not a claim
  for (auto& l : lines) {
    std::string lo = lower(l.text);
    if (author.empty() && (lo.rfind("author:", 0) == 0 || lo.rfind("from:", 0) == 0))
      author = trim(l.text.substr(l.text.find(':') + 1));
    else if (author.empty() && !(author = byline(l.text)).empty()) byline_no = l.no;
    if (applies.empty() && (lo.rfind("date:", 0) == 0 || lo.rfind("valid from", 0) == 0 || lo.rfind("effective", 0) == 0))
      applies = trim(l.text.substr(l.text.find_first_of(": ") + 1));
  }
  if (applies.empty()) applies = extract_year(text_for_ctx);

  // Prose is split into sentences; in structured sources (json, table, log) each line is an atomic record.
  std::vector<Sentence> sents;
  if (fmt == "text") sents = sentences(lines);
  else for (auto& l : lines) sents.push_back(span(l, l.text, 0));

  std::string claims = "[", decisions = "[", caveats = "[", rels = "[", warnings = "[";
  std::set<std::string> seen;
  int nc = 0, nd = 0, nk = 0, nr = 0, nw = 0;
  std::vector<std::string> claim_texts;

  auto context_line = [&](const Sentence& s) {  // author, date and byline lines are context, not claims
    const std::string lo = lower(s.text);
    return lo.rfind("author:", 0) == 0 || lo.rfind("date:", 0) == 0 || lo.rfind("from:", 0) == 0 || s.line == byline_no;
  };
  // Entities of the whole record first, so a name without a type word links to the typed entity named elsewhere in the source.
  struct Ent { std::string name, type; std::vector<std::string> aliases, versions; };
  std::map<std::string, Ent> ents;  // canonical id -> entity
  std::map<std::string, std::string> link;  // id of a name without a type word -> id of the one typed entity with that base
  std::set<std::string> kept;  // mentions (as written) that name entities
  {
    std::vector<Mention> all;
    for (auto& s : sents) if (!context_line(s)) for (auto& m : mentions_in(s.text)) all.push_back(m);
    // A capitalized word that only ever starts a sentence ("Latency was...", "Do not...") is an ordinary word, not a name,
    // unless it is written like one (API, PostgreSQL, S3). Region and platform words are scope, not entities.
    std::set<std::string> mid;  // ids named mid-sentence, as a relation end, or as the base of a typed name ("Ledger" of "Ledger DB")
    for (auto& m : all) { if (!m.initial) mid.insert(canon_id(m.name)); std::string b = canon_base(m.name); if (!b.empty()) mid.insert(b); }
    for (auto& s : sents) {
      if (context_line(s)) continue;
      Found f = find_rel(s.text, lower(s.text));
      if (f.rel) { mid.insert(canon_id(f.subj)); mid.insert(canon_id(f.obj)); }
    }
    auto keep = [&](const Mention& m) {
      if (scope_word(m.name)) return false;
      if (!m.initial || mid.count(canon_id(m.name))) return true;
      for (size_t i = 1; i < m.name.size(); i++) if (isupper((unsigned char)m.name[i]) || isdigit((unsigned char)m.name[i])) return true;
      return false;
    };
    all.erase(std::remove_if(all.begin(), all.end(), [&](const Mention& m) { return !keep(m); }), all.end());
    for (auto& m : all) kept.insert(m.text);
    std::map<std::string, std::set<std::string>> typed_by_base;
    for (auto& m : all) { std::string b = canon_base(m.name); if (!b.empty()) typed_by_base[b].insert(canon_id(m.name)); }
    for (auto& m : all) {
      std::string id = canon_id(m.name);
      if (id.empty()) continue;
      auto t = typed_by_base.find(id);
      if (t != typed_by_base.end() && t->second.size() == 1 && entity_type(m.name).empty()) { link[id] = *t->second.begin(); id = link[id]; }
      Ent& e = ents[id];
      // Display name: the first form with its type word and capitals, else the first form seen.
      const bool better = e.name.empty() || (canon_id(e.name) != id && canon_id(m.name) == id) || (islower((unsigned char)e.name[0]) && isupper((unsigned char)m.name[0]) && canon_id(m.name) == id);
      if (better) e.name = m.name;
      if (e.type.empty()) e.type = entity_type(m.name);
      if (std::find(e.aliases.begin(), e.aliases.end(), m.text) == e.aliases.end()) e.aliases.push_back(m.text);
      if (!m.version.empty() && std::find(e.versions.begin(), e.versions.end(), m.version) == e.versions.end()) e.versions.push_back(m.version);
    }
  }
  auto id_of = [&](const std::string& name) { std::string id = canon_id(name); auto l = link.find(id); return l == link.end() ? id : l->second; };
  auto display = [&](const std::string& name) { auto e = ents.find(id_of(name)); return e == ents.end() ? name : e->second.name; };

  for (auto& s : sents) {
    std::string lo = lower(s.text);
    if (context_line(s)) continue;
    if (seen.count(lo)) continue;  // dedupe within a source
    seen.insert(lo);
    std::string id = hash(src + "|" + s.text);
    std::string prov = "{\"source_ref\":\"" + esc(src) + "\",\"line\":" + std::to_string(s.line) +
                       ",\"offset\":" + std::to_string(s.offset) + ",\"length\":" + std::to_string(s.length) + "}";

    std::vector<std::string> ee, eids;  // entities of the sentence: display names and ids, in order of first mention
    for (auto& m : mentions_in(s.text)) {
      if (!kept.count(m.text)) continue;
      std::string id = id_of(m.name);
      if (id.empty() || std::find(eids.begin(), eids.end(), id) != eids.end()) continue;
      eids.push_back(id); ee.push_back(display(m.name));
    }

    bool is_decision = has(lo, "decided") || has(lo, "we chose") || has(lo, "rejected") || has(lo, "because") ||
                       has(lo, "instead of") || has(lo, "rationale") || has(lo, "we will ");
    bool is_caveat = has(lo, "however") || has(lo, "assum") || has(lo, "unless") || has(lo, "except") ||
                     has(lo, "may not") || has(lo, "approximately") || has(lo, "estimated") || has(lo, "caveat") ||
                     has(lo, "might") || has(lo, "if ");
    bool hedge = has_word(lo, "may ", false) || has(lo, "might") || has(lo, "approximately") || has(lo, "estimated") ||
                 has(lo, "reportedly") || has(lo, "possibly") || has_word(lo, "about ", true);
    bool deprecated = has(lo, "deprecated") || has(lo, "superseded") || has(lo, "obsolete") || has(lo, "outdated");

    const char* modality = modality_of(lo, is_decision && !is_caveat, is_caveat && !is_decision);
    const Scope scope = scope_of(s.text);

    if (Found f = find_rel(s.text, lo); f.rel) {
      // Strength: an explicit statement is 1; a hedged one 0.6; a proposal or a possibility 0.5.
      double weight = hedge ? 0.6 : 1.0;
      if (!strcmp(modality, "proposal") || !strcmp(modality, "hypothetical")) weight = std::min(weight, 0.5);
      char wb[16]; snprintf(wb, sizeof wb, "%.2f", weight);
      if (nr++) rels += ",";
      rels += "{\"id\":\"" + id + "\",\"subject\":\"" + esc(display(f.subj)) + "\",\"subject_id\":\"" + esc(id_of(f.subj)) +
              "\",\"predicate\":\"" + f.rel->pred + "\",\"object\":\"" + esc(display(f.obj)) + "\",\"object_id\":\"" + esc(id_of(f.obj)) +
              "\",\"direction\":\"" + (f.rel->passive ? "reverse" : "forward") + "\",\"weight\":" + wb + ",\"modality\":\"" + modality +
              "\",\"provenance\":" + prov + "}";
    }

    auto missing = numbers_missing_unit(s.text);
    if (!missing.empty()) {
      if (nw++) warnings += ",";
      warnings += "{\"type\":\"missing_unit_or_scope\",\"values\":" + str_arr(missing) + ",\"provenance\":" + prov + "}";
    }

    std::string kind = is_decision ? "decision" : (is_caveat ? "caveat" : "claim");
    double conf = 0.8;
    if (fmt == "table" || fmt == "json") conf = 0.9;
    if (hedge) conf -= 0.25;
    if (!missing.empty()) conf -= 0.1;
    if (s.text.size() < 15) conf -= 0.1;
    if (conf < 0.1) conf = 0.1;
    char cb[16]; snprintf(cb, sizeof cb, "%.2f", conf);
    std::string rec = "{\"id\":\"" + id + "\",\"kind\":\"" + kind + "\",\"claim\":\"" + esc(s.text) +
                      "\",\"confidence\":" + cb + ",\"valid_from\":\"" + esc(applies) + "\",\"status\":\"" +
                      (deprecated ? "deprecated" : "active") + "\",\"review_needed\":" +
                      ((hedge || deprecated || !missing.empty()) ? "true" : "false") +
                      ",\"modality\":\"" + modality + "\",\"scope\":" + scope_json(scope) +
                      ",\"tags\":" + str_arr(ee) +
                      ",\"entity_ids\":" + str_arr(eids) + ",\"provenance\":" + prov + "}";
    if (is_decision) { if (nd++) decisions += ","; decisions += rec; }
    else if (is_caveat) { if (nk++) caveats += ","; caveats += rec; }
    else { if (nc++) claims += ","; claims += rec; }
    claim_texts.push_back(s.text);
  }
  claims += "]"; decisions += "]"; caveats += "]"; rels += "]"; warnings += "]";

  std::string exec = claim_texts.empty() ? "" : claim_texts[0];
  std::string detail;
  for (size_t i = 0; i < claim_texts.size() && i < 5; i++) detail += (i ? " " : "") + claim_texts[i];

  std::string entities = "[";
  for (auto& kv : ents) {
    if (entities.size() > 1) entities += ",";
    entities += "{\"id\":\"" + esc(kv.first) + "\",\"name\":\"" + esc(kv.second.name) + "\",\"type\":\"" + (kv.second.type.empty() ? "unknown" : kv.second.type) +
                "\",\"aliases\":" + str_arr(kv.second.aliases) + (kv.second.versions.empty() ? "" : ",\"versions\":" + str_arr(kv.second.versions)) + "}";
  }
  entities += "]";
  std::string out = "{\"source\":{\"ref\":\"" + esc(src) + "\",\"format\":\"" + fmt + "\",\"hash\":\"" + hash(raw) +
                    "\",\"bytes\":" + std::to_string(raw.size()) + ",\"lines\":" + std::to_string(no) +
                    ",\"author\":\"" + esc(author) + "\",\"applies\":\"" + esc(applies) +
                    "\",\"boilerplate_removed\":" + std::to_string(removed.size()) + ",\"analyzer\":\"" + kAnalyzerVersion +
                    "\",\"schema_version\":\"" + kSchemaVersion + "\"},";
  out += "\"summary\":{\"executive\":\"" + esc(exec) + "\",\"detail\":\"" + esc(detail) + "\"},";
  out += "\"claims\":" + claims + ",\"decisions\":" + decisions + ",\"caveats\":" + caveats +
         ",\"entities\":" + entities + ",\"relationships\":" + rels + ",\"warnings\":" + warnings + "}";
  return out;
}

#include "reason.cpp"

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
