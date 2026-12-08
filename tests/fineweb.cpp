// Writes a sample of FineWeb-Edu documents for the page's document picker and the cross-build checks:
//   curl -s 'https://datasets-server.huggingface.co/rows?dataset=HuggingFaceFW/fineweb-edu&config=sample-10BT&split=train&offset=0&length=20' |
//     fineweb tests/data/fineweb-edu
// reads the datasets-server answer on stdin (/rows or /filter: both list rows the same way) and writes <dir>/doc000.txt... plus
// <dir>/index.json ({file, id, url, score, tokens, bytes, title} per document). make fineweb-cache runs it on the samples it
// downloads once (.cache/fineweb/rows.json into tests/data/fineweb-edu, .cache/fineweb/large.json, the long documents, into
// tests/data/fineweb-edu-large), and the Dockerfile's test stage on the same files, passed in as the fineweb stage. fineweb --check only says whether stdin is such an answer with at
// least one document (exit 0) or not (exit 1), and writes nothing: make fineweb-cache keeps a download only when it is.
#include "../src/meaning.cpp"
#include <iostream>
#include <sstream>
#include <sys/stat.h>

int main(int argc, char** argv) {
  if (argc < 2) { fprintf(stderr, "usage: fineweb <dir> < rows.json\n       fineweb --check < rows.json\n"); return 2; }
  std::string dir = argv[1];
  std::stringstream ss;
  ss << std::cin.rdbuf();
  std::string body = ss.str();
  Parser p(body);
  J j = p.all();
  if (!p.ok || j.at("rows").t != 'a') { fprintf(stderr, "fineweb: not a datasets-server rows answer: %.200s\n", body.c_str()); return 1; }
  if (dir == "--check") {
    for (auto& r : j.at("rows").a) if (r.at("row").at("text").t == 's' && !r.at("row").at("text").s.empty()) return 0;
    fprintf(stderr, "fineweb: the answer has no documents\n");
    return 1;
  }
  for (size_t i = 1; i <= dir.size(); i++) if (i == dir.size() || dir[i] == '/') mkdir(dir.substr(0, i).c_str(), 0755);  // mkdir -p
  std::string index = "[";
  int n = 0;
  for (auto& r : j.at("rows").a) {
    const J& row = r.at("row");
    const std::string& text = row.at("text").s;
    char file[32];
    snprintf(file, sizeof file, "doc%03d.txt", n);
    FILE* f = fopen((dir + "/" + file).c_str(), "wb");
    if (!f || fwrite(text.data(), 1, text.size(), f) != text.size()) { fprintf(stderr, "fineweb: cannot write %s/%s\n", dir.c_str(), file); return 1; }
    fclose(f);
    // The title: the text's first 100 characters (code points) with white space runs collapsed.
    std::string title;
    size_t chars = 0;
    bool sp = false;
    for (size_t i = 0; i < text.size() && chars < 100; i++) {
      unsigned char c = text[i];
      if (isspace(c)) { sp = !title.empty(); continue; }
      if (sp) { title += ' '; chars++; sp = false; if (chars >= 100) break; }
      title += (char)c;
      if ((c & 0xC0) != 0x80) chars++;
      while (i + 1 < text.size() && ((unsigned char)text[i + 1] & 0xC0) == 0x80) title += text[++i];
    }
    index += std::string(n ? "," : "") + "{\"file\":" + jquote(file) + ",\"id\":" + jstr(row.at("id")) + ",\"url\":" + jstr(row.at("url")) + ",\"score\":" + jstr(row.at("score")) +
             ",\"tokens\":" + jstr(row.at("token_count")) + ",\"bytes\":" + std::to_string(text.size()) + ",\"title\":" + jquote(title) + "}";
    n++;
  }
  FILE* f = fopen((dir + "/index.json").c_str(), "wb");
  if (!f) return 1;
  index += "]";
  fwrite(index.data(), 1, index.size(), f);
  fclose(f);
  printf("wrote %d documents to %s\n", n, dir.c_str());
  return 0;
}
