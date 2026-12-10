// Writes a sample of FineWeb-Edu documents for the page's document picker and the cross-build checks:
//   curl -s 'https://datasets-server.huggingface.co/rows?dataset=HuggingFaceFW/fineweb-edu&config=sample-10BT&split=train&offset=0&length=20' |
//     fineweb tests/data/fineweb-edu
// reads the datasets-server answer on stdin (/rows or /filter: both list rows the same way) and writes <dir>/doc000.txt... plus
// <dir>/index.json ({file, id, url, score, tokens, bytes, title} per document). make fineweb-cache runs it on the samples it
// downloads once (.cache/fineweb/rows.json into tests/data/fineweb-edu, .cache/fineweb/large.json, the long documents, into
// tests/data/fineweb-edu-large), and the Dockerfile's test stage on the same files, passed in as the fineweb stage. fineweb --check only says whether stdin is such an answer with at
// least one document (exit 0) or not (exit 1), and writes nothing: make fineweb-cache keeps a download only when it is.
// fineweb --bytes prints the answer's documents and their bytes of text ("<documents> <bytes>"): make fineweb-xl-cache counts
// the very large sample with it, page by page, until it holds FINEWEB_XL_BYTES.
// The answer is read 64 KiB at a time through stream::Rows (src/stream.cpp), and each document's text is written to its file
// as it is unescaped: neither the answer nor any document is ever held whole. A row without a text string is no document.
#include "../src/meaning.cpp"
#include <sys/stat.h>

namespace {
// The title: the text's first 100 characters (code points) with white space runs collapsed, taken a byte at a time.
struct Title {
  std::string s;
  size_t chars = 0;
  bool sp = false, prev = false, done = false;  // prev: the last byte was put in (its continuation bytes follow it)
  void put(unsigned char c) {
    if (done) return;
    if (prev && (c & 0xC0) == 0x80) { s += (char)c; return; }
    prev = false;
    if (chars >= 100) { done = true; return; }
    if (isspace(c)) { sp = !s.empty(); return; }
    if (sp) { s += ' '; chars++; sp = false; if (chars >= 100) { done = true; return; } }
    s += (char)c;
    if ((c & 0xC0) != 0x80) chars++;
    prev = true;
  }
};
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) { fprintf(stderr, "usage: fineweb <dir> < rows.json\n       fineweb --check < rows.json\n       fineweb --bytes < rows.json\n"); return 2; }
  const std::string dir = argv[1];
  const bool check = dir == "--check", bytes = dir == "--bytes", write = !check && !bytes;
  if (write) for (size_t i = 1; i <= dir.size(); i++) if (i == dir.size() || dir[i] == '/') mkdir(dir.substr(0, i).c_str(), 0755);  // mkdir -p
  std::string index = "[", head, failed;
  int n = 0;
  size_t docs = 0, total = 0, len = 0;
  FILE* out = nullptr;
  Title title;
  char file[32] = {};
  stream::Rows rows;
  rows.on_begin = [&](long long) {
    len = 0;
    title = Title();
    if (!write || !failed.empty()) return;
    snprintf(file, sizeof file, "doc%03d.txt", n);
    out = fopen((dir + "/" + file).c_str(), "wb");
    if (!out) failed = dir + "/" + file;
  };
  rows.on_text = [&](const char* p, size_t k) {
    len += k;
    if (!write) return;
    for (size_t i = 0; i < k && !title.done; i++) title.put((unsigned char)p[i]);
    if (out && fwrite(p, 1, k, out) != k) failed = dir + "/" + file;
  };
  rows.on_end = [&](long long, const std::string& meta) {
    if (len) { docs++; total += len; }
    if (!write) return;
    if (out && fclose(out) != 0) failed = dir + "/" + file;
    out = nullptr;
    if (!failed.empty()) return;
    Parser p(meta);  // the row's other fields as written: read here, they write as they would from the whole answer
    J row = p.all();
    index += std::string(n ? "," : "") + "{\"file\":" + jquote(file) + ",\"id\":" + jstr(row.at("id")) + ",\"url\":" + jstr(row.at("url")) + ",\"score\":" + jstr(row.at("score")) +
             ",\"tokens\":" + jstr(row.at("token_count")) + ",\"bytes\":" + std::to_string(len) + ",\"title\":" + jquote(title.s) + "}";
    n++;
  };
  char buf[65536];
  size_t k;
  while ((k = fread(buf, 1, sizeof buf, stdin)) > 0 && failed.empty()) {
    if (head.size() < 200) head.append(buf, std::min(k, 200 - head.size()));
    rows.feed(buf, k);
    if (!rows.error().empty()) break;
  }
  if (out) fclose(out);
  if (!failed.empty()) { fprintf(stderr, "fineweb: cannot write %s\n", failed.c_str()); return 1; }
  if (!rows.finish()) { fprintf(stderr, "fineweb: not a datasets-server rows answer (%s): %.200s\n", rows.error().c_str(), head.c_str()); return 1; }
  if (check || bytes) {
    if (!docs) { fprintf(stderr, "fineweb: the answer has no documents\n"); return 1; }
    if (bytes) printf("%zu %zu\n", docs, total);
    return 0;
  }
  FILE* f = fopen((dir + "/index.json").c_str(), "wb");
  if (!f) return 1;
  index += "]";
  fwrite(index.data(), 1, index.size(), f);
  fclose(f);
  printf("wrote %d documents to %s\n", n, dir.c_str());
  return 0;
}
