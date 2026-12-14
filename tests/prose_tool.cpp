// What src/prose.cpp reads from prose: build/prose [--sample N] [--seed S] [--docs N] PAGE.json...
// Each page is a datasets-server answer ({"rows":[{"row":{"text":"..."}}]}). Prints the facts per MB, how many of each relation,
// and a random sample of facts, each with the sentence it was read from, for reading by hand. --facts FILE writes every fact.
#include "../src/prose.cpp"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <random>
#include <sstream>

namespace {
// The "text" strings of a datasets-server page, decoded.
void json_texts(const std::string& s, std::vector<std::string>& out) {
  size_t i = 0;
  const std::string key = "\"text\":";
  while ((i = s.find(key, i)) != std::string::npos) {
    i += key.size();
    while (i < s.size() && isspace((unsigned char)s[i])) i++;
    if (i >= s.size() || s[i] != '"') continue;
    i++;
    std::string t;
    while (i < s.size() && s[i] != '"') {
      char c = s[i++];
      if (c != '\\') { t += c; continue; }
      if (i >= s.size()) break;
      c = s[i++];
      switch (c) {
        case 'n': t += '\n'; break;
        case 't': t += '\t'; break;
        case 'r': t += '\r'; break;
        case 'b': case 'f': break;
        case 'u': {
          if (i + 4 > s.size()) break;
          unsigned cp = (unsigned)strtoul(s.substr(i, 4).c_str(), nullptr, 16);
          i += 4;
          if (cp >= 0xD800 && cp < 0xDC00 && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
            const unsigned lo = (unsigned)strtoul(s.substr(i + 2, 4).c_str(), nullptr, 16);
            i += 6;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          }
          if (cp < 0x80) t += (char)cp;
          else if (cp < 0x800) { t += (char)(0xC0 | (cp >> 6)); t += (char)(0x80 | (cp & 63)); }
          else if (cp < 0x10000) { t += (char)(0xE0 | (cp >> 12)); t += (char)(0x80 | ((cp >> 6) & 63)); t += (char)(0x80 | (cp & 63)); }
          else { t += (char)(0xF0 | (cp >> 18)); t += (char)(0x80 | ((cp >> 12) & 63)); t += (char)(0x80 | ((cp >> 6) & 63)); t += (char)(0x80 | (cp & 63)); }
          break;
        }
        default: t += c;
      }
    }
    out.push_back(std::move(t));
  }
}
}  // namespace

int main(int argc, char** argv) {
  size_t sample = 100, max_docs = SIZE_MAX;
  unsigned seed = 1;
  std::string facts_file;
  std::vector<std::string> pages;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    if (a == "--sample" && i + 1 < argc) sample = std::stoul(argv[++i]);
    else if (a == "--seed" && i + 1 < argc) seed = (unsigned)std::stoul(argv[++i]);
    else if (a == "--docs" && i + 1 < argc) max_docs = std::stoul(argv[++i]);
    else if (a == "--facts" && i + 1 < argc) facts_file = argv[++i];
    else pages.push_back(a);
  }
  struct Seen { std::string sent, fact; };
  std::vector<Seen> all;
  std::map<std::string, size_t> by_rel;
  std::map<std::string, size_t> names;
  size_t bytes = 0, docs = 0, facts = 0, proper = 0, concepts = 0;
  std::ofstream ff;
  if (!facts_file.empty()) ff.open(facts_file);
  const auto t0 = std::chrono::steady_clock::now();
  for (const auto& p : pages) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    std::vector<std::string> texts;
    json_texts(ss.str(), texts);
    for (const auto& t : texts) {
      if (docs >= max_docs) break;
      docs++;
      bytes += t.size();
      for (const auto& f : pr::extract(t)) {
        facts++;
        by_rel[std::string(f.neg ? "not " : "") + pr::rel_name(f.rel)]++;
        for (const pr::Arg* a : {&f.s, &f.o}) if (a->kind == pr::A_NAME) { names[a->name]++; (a->ntype == pr::N_PROPER ? proper : concepts)++; }
        Seen s{t.substr(f.off, f.len), pr::fact_str(f)};
        if (ff) ff << s.fact << "\t" << s.sent << "\n";
        all.push_back(std::move(s));
      }
    }
  }
  const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  printf("docs %zu, text %zu B, facts %zu (%.0f per MB), distinct names %zu (proper %zu, concepts %zu mentions), %.1f s (%.1f MB/s)\n",
         docs, bytes, facts, facts / (bytes / 1e6), names.size(), proper, concepts, secs, bytes / 1e6 / secs);
  std::vector<std::pair<size_t, std::string>> rels;
  for (auto& [r, n] : by_rel) rels.push_back({n, r});
  std::sort(rels.rbegin(), rels.rend());
  printf("relations:");
  for (auto& [n, r] : rels) printf(" %s %zu,", r.c_str(), n);
  printf("\n");
  std::mt19937 rng(seed);
  std::shuffle(all.begin(), all.end(), rng);
  for (size_t i = 0; i < std::min(sample, all.size()); i++) {
    std::string s = all[i].sent;
    for (auto& c : s) if (c == '\n') c = ' ';
    if (s.size() > 300) s = s.substr(0, 300) + "...";
    printf("%3zu. %s\n     <- %s\n", i + 1, all[i].fact.c_str(), s.c_str());
  }
  return 0;
}
