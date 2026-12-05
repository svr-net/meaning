// Meaning pipeline core: inspect -> normalize -> extract -> JSON records with provenance.
// Build to WebAssembly with build.sh (emcc); build natively with `g++ -DMEANING_MAIN` for tests.
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace {

// Recorded in every record (source.analyzer) and commit, so records from an older analyzer can be told apart and re-analysed
// from their stored sources. Bump it whenever analyzer output changes: tests/test.mjs pins the output to this version.
constexpr const char* kAnalyzerVersion = "2";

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

struct Line { std::string text; int no; };

struct Sentence { std::string text; int line; size_t offset; };

std::vector<Sentence> sentences(const std::vector<Line>& lines) {
  std::vector<Sentence> out;
  size_t off = 0;
  for (auto& l : lines) {
    std::string cur;
    size_t start = off;
    for (size_t i = 0; i < l.text.size(); i++) {
      cur += l.text[i];
      bool end = l.text[i] == '.' || l.text[i] == '!' || l.text[i] == '?' || l.text[i] == ';';
      if (end && i + 1 < l.text.size() && !isspace((unsigned char)l.text[i + 1])) end = false;
      if (end && l.text[i] == '.' && i > 0 && isdigit((unsigned char)l.text[i - 1]) && i + 1 < l.text.size() &&
          isdigit((unsigned char)l.text[i + 1])) end = false;
      if (end) {
        std::string t = trim(cur);
        if (t.size() > 3) out.push_back({t, l.no, start});
        cur.clear();
        start = off + i + 1;
      }
    }
    std::string t = trim(cur);
    if (t.size() > 3) out.push_back({t, l.no, start});
    off += l.text.size() + 1;
  }
  return out;
}

// Capitalized only because they start a sentence or clause: never the start of an entity name ("The API" -> "API").
bool function_word(const std::string& w) {
  static const std::set<std::string> k = {"a", "an", "the", "this", "that", "these", "those", "it", "its", "we", "our", "us",
                                          "they", "their", "he", "she", "his", "her", "i", "you", "your", "however", "also",
                                          "but", "and", "or", "if", "when", "while", "then", "so", "thus", "there", "here"};
  return k.count(lower(w)) > 0;
}

std::vector<std::string> entities_in(const std::string& s) {
  std::vector<std::string> out;
  std::string cur;
  int words = 0;
  size_t i = 0;
  bool first = true;  // still on the sentence's first word: a lone capitalized word there followed by ,.; is not an entity
  auto flush = [&]() {
    if (!cur.empty() && !(words == 1 && first)) out.push_back(cur);
    cur.clear(); words = 0;
  };
  while (i < s.size()) {
    if (isspace((unsigned char)s[i])) { i++; continue; }
    size_t j = i;
    while (j < s.size() && !isspace((unsigned char)s[j])) j++;
    std::string w = s.substr(i, j - i);
    while (!w.empty() && ispunct((unsigned char)w.back()) && w.back() != ')') w.pop_back();
    bool cap = !w.empty() && (isupper((unsigned char)w[0]) || (isdigit((unsigned char)w[0]) && words > 0));
    bool stop = (j < s.size() && (s[j - 1] == ',' || s[j - 1] == '.' || s[j - 1] == ';'));
    if (cap && cur.empty() && function_word(w)) cap = false;
    if (cap) { if (!cur.empty()) cur += ' '; cur += w; words++; if (stop) flush(); }
    else flush();
    first = false;
    i = j;
  }
  flush();
  return out;
}

struct Rel { const char* verb; const char* pred; };
const Rel RELS[] = {{" depends on ", "depends_on"}, {" supersedes ", "supersedes"}, {" replaces ", "supersedes"},
                    {" is part of ", "part_of"},   {" uses ", "uses"},               {" owns ", "owns"},
                    {" calls ", "calls"},          {" deprecated ", "deprecates"},   {" blocks ", "blocks"}};

std::string last_entity(const std::string& s) {
  auto e = entities_in(s);
  return e.empty() ? std::string() : e.back();
}
std::string first_entity(const std::string& s) {
  auto e = entities_in(s);
  return e.empty() ? std::string() : e.front();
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
  for (auto& l : split_lines(raw)) {
    no++;
    std::string t;
    bool sp = false;
    for (char c : l) {
      if (isspace((unsigned char)c)) sp = true;
      else { if (sp && !t.empty()) t += ' '; sp = false; t += c; }
    }
    if (t.empty()) continue;
    if (is_boilerplate(t)) { removed.push_back(t); continue; }
    lines.push_back({t, no});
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
  else { size_t off = 0; for (auto& l : lines) { sents.push_back({l.text, l.no, off}); off += l.text.size() + 1; } }

  std::string claims = "[", decisions = "[", caveats = "[", rels = "[", warnings = "[";
  std::set<std::string> ents;
  std::set<std::string> seen;
  int nc = 0, nd = 0, nk = 0, nr = 0, nw = 0;
  std::vector<std::string> claim_texts;

  for (auto& s : sents) {
    std::string lo = lower(s.text);
    if (lo.rfind("author:", 0) == 0 || lo.rfind("date:", 0) == 0 || lo.rfind("from:", 0) == 0 || s.line == byline_no) continue;  // context, not claims
    if (seen.count(lo)) continue;  // dedupe within a source
    seen.insert(lo);
    std::string id = hash(src + "|" + s.text);
    std::string prov = "{\"source_ref\":\"" + esc(src) + "\",\"line\":" + std::to_string(s.line) +
                       ",\"offset\":" + std::to_string(s.offset) + ",\"length\":" + std::to_string(s.text.size()) + "}";

    auto ee = entities_in(s.text);
    ents.insert(ee.begin(), ee.end());

    bool is_decision = has(lo, "decided") || has(lo, "we chose") || has(lo, "rejected") || has(lo, "because") ||
                       has(lo, "instead of") || has(lo, "rationale") || has(lo, "we will ");
    bool is_caveat = has(lo, "however") || has(lo, "assum") || has(lo, "unless") || has(lo, "except") ||
                     has(lo, "may not") || has(lo, "approximately") || has(lo, "estimated") || has(lo, "caveat") ||
                     has(lo, "might") || has(lo, "if ");
    bool hedge = has_word(lo, "may ", false) || has(lo, "might") || has(lo, "approximately") || has(lo, "estimated") ||
                 has(lo, "reportedly") || has(lo, "possibly") || has_word(lo, "about ", true);
    bool deprecated = has(lo, "deprecated") || has(lo, "superseded") || has(lo, "obsolete") || has(lo, "outdated");

    for (auto& r : RELS) {
      size_t p = lo.find(r.verb);
      if (p == std::string::npos) continue;
      std::string subj = last_entity(s.text.substr(0, p));
      std::string obj = first_entity(s.text.substr(p + strlen(r.verb)));
      if (subj.empty() || obj.empty()) continue;
      if (nr++) rels += ",";
      rels += "{\"id\":\"" + id + "\",\"subject\":\"" + esc(subj) + "\",\"predicate\":\"" + r.pred +
              "\",\"object\":\"" + esc(obj) + "\",\"provenance\":" + prov + "}";
      ents.insert(subj); ents.insert(obj);
      break;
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
                      ",\"tags\":" + str_arr(ee.size() > 3 ? std::vector<std::string>(ee.begin(), ee.begin() + 3) : ee) +
                      ",\"provenance\":" + prov + "}";
    if (is_decision) { if (nd++) decisions += ","; decisions += rec; }
    else if (is_caveat) { if (nk++) caveats += ","; caveats += rec; }
    else { if (nc++) claims += ","; claims += rec; }
    claim_texts.push_back(s.text);
  }
  claims += "]"; decisions += "]"; caveats += "]"; rels += "]"; warnings += "]";

  std::string exec = claim_texts.empty() ? "" : claim_texts[0];
  std::string detail;
  for (size_t i = 0; i < claim_texts.size() && i < 5; i++) detail += (i ? " " : "") + claim_texts[i];

  std::vector<std::string> ev(ents.begin(), ents.end());
  std::string out = "{\"source\":{\"ref\":\"" + esc(src) + "\",\"format\":\"" + fmt + "\",\"hash\":\"" + hash(raw) +
                    "\",\"bytes\":" + std::to_string(raw.size()) + ",\"lines\":" + std::to_string(no) +
                    ",\"author\":\"" + esc(author) + "\",\"applies\":\"" + esc(applies) +
                    "\",\"boilerplate_removed\":" + std::to_string(removed.size()) + ",\"analyzer\":\"" + kAnalyzerVersion + "\"},";
  out += "\"summary\":{\"executive\":\"" + esc(exec) + "\",\"detail\":\"" + esc(detail) + "\"},";
  out += "\"claims\":" + claims + ",\"decisions\":" + decisions + ",\"caveats\":" + caveats +
         ",\"entities\":" + str_arr(ev) + ",\"relationships\":" + rels + ",\"warnings\":" + warnings + "}";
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
