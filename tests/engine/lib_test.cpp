// The functions the page calls (src/engine/lib.conforma), called natively, as `conforma build --lib` gives them to C: a source fed in
// pieces, every answer, branches, a file exported and put back, a damaged one refused. tests/wasm_test.mjs calls the same ones compiled
// to WebAssembly; this is what counts their lines (the Dockerfile's `coverage` target).
//   lib_test GRAMMAR TEXT SECOND        (it keeps its files in /store and /work, as in WebAssembly)
#include "lib.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace {

int failed = 0;

void check(const char* what, bool ok, const std::string& why = "") {
  std::printf("%s %s%s%s\n", ok ? "ok" : "FAIL", what, ok ? "" : ": ", ok ? "" : why.c_str());
  if (!ok) failed = 1;
}

std::string error() {
  const char* e = conforma_error();
  return e == nullptr ? "" : e;
}

/// What a call left: its text, or its error.
std::string told(std::size_t size) {
  const std::string e = error();
  return e.empty() ? std::string(static_cast<const char*>(conforma_result()), size) : "error: " + e;
}

void has(const char* what, const std::string& text, const std::string& part) { check(what, text.find(part) != std::string::npos, text); }

std::string whole(const char* path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

const std::uint8_t* bytes(const std::string& s) { return reinterpret_cast<const std::uint8_t*>(s.data()); }

/// A source put into a branch in pieces of `piece` bytes, its program brought up to date past each `fold` bytes read.
std::string put(const std::string& branch, const std::string& text, std::size_t piece, bool rows = false, std::int64_t fold = 0) {
  if (!reading_start(branch.data(), branch.size(), rows, fold)) return "error: " + error();
  for (std::size_t at = 0; at < text.size(); at += piece) {
    const std::string part = text.substr(at, piece);
    if (!reading_feed(bytes(part), part.size())) return "error: " + error();
  }
  return told(reading_end());
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 4) return 2;
  const std::string m = "main", dog = "dog", poodle = "poodle", none, any = "?";
  const std::string world = whole(argv[2]), second = whole(argv[3]);
  has("version", told(version()), "meaning ");
  has("a reading with no grammar is refused", put(m, world, world.size()), "error: ");
  const std::string damaged = "MNGG";
  has("a damaged grammar is refused", told(grammar(bytes(damaged), damaged.size())), "error: ");
  const std::string words = whole(argv[1]);
  check("the grammar is taken", told(grammar(bytes(words), words.size())).size() == 64);
  const std::string more = "x";
  delete_branch("nothing", 7);
  has("a piece with no reading begun is refused", (reading_feed(bytes(more), 1), error()), "no reading");
  has("put, in pieces", put(m, world, 100), "sha1 ");
  has("facts", told(facts(m.data(), m.size(), 1000)), "poodle be dog");
  has("ask", told(ask(m.data(), m.size(), poodle.data(), poodle.size(), 50)), "poodle be animal");
  has("a name the program does not hold", told(ask(m.data(), m.size(), "xyzzy", 5, 50)), "no name xyzzy");
  has("find", told(find_facts(m.data(), m.size(), any.data(), 1, "be", 2, dog.data(), dog.size(), 50)), "poodle be dog");
  has("findings", told(findings(m.data(), m.size(), 1000)), "denied, yet follows");
  has("path", told(path(m.data(), m.size(), "Marie Curie", 11, "Europe", 6)), "Poland be located in Europe");
  has("impact", told(impact(m.data(), m.size(), "Poland", 6, 3, 50)), "Warsaw");
  has("the spheres of a question", told(space_lines(m.data(), m.size(), dog.data(), dog.size(), 1000)), "\tdog\t");
  has("the whole space", told(space_lines(m.data(), m.size(), none.data(), 0, 100)), "\nentries\t");
  has("info", told(info(m.data(), m.size())), "facts      ");
  has("verify", told(verify(m.data(), m.size())), "ok: ");
  check("sources", told(sources(m.data(), m.size())).size() > 40);
  has("names", told(entities(m.data(), m.size(), 1000)), "poodle");
  std::string rows;
  for (int i = 0; i < 40; ++i) rows += "{\"text\": \"Text " + std::to_string(i) + ". A poodle is a dog. Bacteria cause cholera.\"}\n";
  has("rows", put("rows", rows, 1000, true), "sha1 ");
  std::string longer;
  for (int i = 0; longer.size() < 300000; ++i) longer += std::to_string(i) + ". " + world;
  put("folded", longer, 65536, false, 1);
  put("unfolded", longer, 65536);
  check("a reading brought up to date as it goes gives the same program",
        told(verify("folded", 6)) == told(verify("unfolded", 8)));
  put("other", second, second.size());
  check("merge", told(merge_branch(m.data(), m.size(), "other", 5)).rfind("error", 0) != 0, error());
  has("branches", told(list_branches()), "other");
  const std::string file = told(export_program(m.data(), m.size()));
  check("a program is restored", restore("back", 4, bytes(file), file.size()), error());
  check("a version is put back", put_back("back", 4, bytes(file), file.size()), error());
  check("the same facts", told(facts("back", 4, 1000)) == told(facts(m.data(), m.size(), 1000)));
  std::string broken = file;
  broken[broken.size() / 2] = static_cast<char>(broken[broken.size() / 2] ^ 1);
  check("a damaged file is refused", !restore("broken", 6, bytes(broken), broken.size()) && !error().empty());
  has("a branch nothing was put into says so", told(ask("nothing", 7, dog.data(), dog.size(), 50)), "put a text or a file into its branch first");
  check("a branch is deleted", delete_branch("other", 5), error());
  has("a name that is no branch's", put("../x", second, second.size()), "not a branch name");
  conforma_close();
  return failed;
}
