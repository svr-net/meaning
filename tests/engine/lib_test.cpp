// The functions the page calls (src/engine/lib.conforma), called natively, as `conforma build --lib` gives them to C: a source fed in
// pieces, every answer, branches, a file exported and put back, a damaged one refused. tests/wasm_test.mjs calls the same ones compiled
// to WebAssembly; this is what counts their lines (the Dockerfile's `coverage` target).
//   lib_test GRAMMAR WORDS TEXT SECOND        (it keeps its files in /store and /work, as in WebAssembly)
#include "lib.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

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

/// The parts a call cut off a text (or its error), read, and their facts added: whether all went well.
bool read(std::size_t cut) {
  const std::string parts = told(cut);
  if (!error().empty()) return false;
  if (parts.empty()) return true;
  const std::string facts = told(read_parts(bytes(parts), parts.size()));
  return error().empty() && reading_add(bytes(facts), facts.size());
}

/// A source put into a branch in pieces of `piece` bytes, its program brought up to date past each `fold` bytes read.
std::string put(const std::string& branch, const std::string& text, std::size_t piece, bool rows = false, std::int64_t fold = 0,
                std::int64_t section = 0) {
  if (!reading_start(branch.data(), branch.size(), rows, section, fold)) return "error: " + error();
  for (std::size_t at = 0; at < text.size(); at += piece) {
    const std::string part = text.substr(at, piece);
    if (!read(reading_cut(bytes(part), part.size()))) return "error: " + error();
  }
  if (!read(reading_last())) return "error: " + error();
  return told(reading_end());
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 5) return 2;
  const std::string m = "main", dog = "dog", poodle = "poodle", none, any = "?";
  const std::string world = whole(argv[3]), second = whole(argv[4]);
  has("version", told(version()), "meaning ");
  has("a reading with no grammar is refused", put(m, world, world.size()), "error: ");
  const std::string damaged = "MNGG", english = whole(argv[1]), words = whole(argv[2]);
  const auto load = [](const std::string& g, const std::string& w) { return told(language(bytes(g), g.size(), bytes(w), w.size())); };
  has("a damaged grammar is refused", load(damaged, words), "not a saved space");
  has("damaged words are refused", load(english, damaged), "not a saved space");
  check("the grammar is taken, with its words", load(english, words).size() == 64, load(english, words));
  has("a reading with no reader of parts is refused", put(m, world, world.size()), "error: ");
  check("a reader of parts is given the language, and names its words", told(reader(bytes(english), english.size(), bytes(words), words.size())) == load(english, words), error());
  const std::string more = "x";
  delete_branch("nothing", 7);
  has("put, in pieces", put(m, world, 100), "sha1 ");
  has("a piece with no reading begun is refused", told(reading_cut(bytes(more), 1)), "no reading");
  has("facts", told(facts(m.data(), m.size(), 1000)), "poodle be dog");
  has("ask", told(ask(m.data(), m.size(), poodle.data(), poodle.size(), 50)), "poodle be animal");
  has("a name the program does not hold", told(ask(m.data(), m.size(), "xyzzy", 5, 50)), "no name xyzzy");
  has("find", told(find_facts(m.data(), m.size(), any.data(), 1, "be", 2, dog.data(), dog.size(), 50)), "poodle be dog");
  has("findings", told(findings(m.data(), m.size(), 1000)), "denied, yet follows");
  has("path", told(path(m.data(), m.size(), "Marie Curie", 11, "Europe", 6)), "Poland be located in Europe");
  has("like", told(like(m.data(), m.size(), dog.data(), dog.size(), 10)), "both: be mammal");
  has("impact", told(impact(m.data(), m.size(), "Poland", 6, 3, 50)), "Warsaw");
  has("the spheres of a question", told(space_lines(m.data(), m.size(), dog.data(), dog.size(), 1000)), "\tdog\t");
  has("the whole space", told(space_lines(m.data(), m.size(), none.data(), 0, 100)), "\nentries\t");
  has("info", told(info(m.data(), m.size())), "facts      ");
  has("verify", told(verify(m.data(), m.size())), "ok: ");
  check("sources", told(sources(m.data(), m.size())).size() > 40);
  has("names", told(entities(m.data(), m.size(), 1000)), "poodle");
  has("the index, every part of it counted", told(index_text(m.data(), m.size(), none.data(), 0)), "every one is found through the index");
  has("the index, one entry", told(index_text(m.data(), m.size(), "-ness", 5)), "-ness\n  is         a suffix\n  kept in    Conforma\n");
  std::string rows;
  for (int i = 0; i < 40; ++i) rows += "{\"text\": \"Text " + std::to_string(i) + ". A poodle is a dog. Bacteria cause cholera.\"}\n";
  has("rows", put("rows", rows, 1000, true), "sha1 ");
  std::string longer;
  for (int i = 0; longer.size() < 300000; ++i) longer += std::to_string(i) + ". " + world;
  put("folded", longer, 65536, false, 1);
  put("unfolded", longer, 65536);
  check("a reading brought up to date as it goes gives the same program",
        told(verify("folded", 6)) == told(verify("unfolded", 8)));
  // two batches cut before the first is read, by one engine: read in another order, added in theirs
  const std::string half = longer.substr(0, 140000);
  const std::string rest = longer.substr(140000);
  check("a reading begins", reading_start("ahead", 5, false, 0, 0), error());
  const std::string first = told(reading_cut(bytes(half), half.size()));
  const std::string next = told(reading_cut(bytes(rest), rest.size()));
  const std::string last = told(reading_last());
  has("a reading does not end before its facts are added", told(reading_end()), "were not added");
  check("a reading begins again", reading_start("ahead", 5, false, 0, 0), error());
  has("nor before its text is cut to its end", told(reading_end()), "reading_last");
  check("a reading begins once more", reading_start("ahead", 5, false, 0, 0), error());
  has("facts no part waits for are refused", (reading_add(bytes(first), first.size()), error()), "waits for these facts");
  (void)reading_cut(bytes(half), half.size());
  (void)reading_cut(bytes(rest), rest.size());
  (void)reading_last();
  const std::string said_last = told(read_parts(bytes(last), last.size()));
  const std::string said_next = told(read_parts(bytes(next), next.size()));
  const std::string said_first = told(read_parts(bytes(first), first.size()));
  check("the facts are added in the order of the text", reading_add(bytes(said_first), said_first.size()) &&
        reading_add(bytes(said_next), said_next.size()) && reading_add(bytes(said_last), said_last.size()), error());
  has("the reading ends", told(reading_end()), "sha1 ");
  check("the program is the same", told(verify("ahead", 5)) == told(verify("unfolded", 8)), told(verify("ahead", 5)));
  // in sections: the same program however it is brought up to date, and the same facts as in one file
  const auto lines = [&](const std::string& branch) {
    std::istringstream in(told(facts(branch.data(), branch.size(), 1000000)));
    std::multiset<std::string> out;
    for (std::string line; std::getline(in, line);) out.insert(line);
    return out;
  };
  std::string regions;
  for (int i = 1; i <= 600; ++i) {
    const std::string r = "Region" + std::to_string(i);
    regions += "{\"text\": \"" + r + " is part of Region" + std::to_string(i / 7) + ". " + r + " exports wheat.\"}\n";
  }
  const std::string region = "Region7";
  put("one", regions, 4096, true);
  has("a text in sections", put("cut", regions, 4096, true, 0, 100), " sections of ");
  put("cut-folded", regions, 4096, true, 1, 100);
  check("sections: the same however the reading is brought up to date", told(verify("cut", 3)) == told(verify("cut-folded", 10)));
  check("sections: the same facts as in one file", lines("cut") == lines("one") && lines("one").size() > 1000, std::to_string(lines("one").size()));
  check("sections: the same answer", told(ask("cut", 3, region.data(), region.size(), 50)) == told(ask("one", 3, region.data(), region.size(), 50)),
        told(ask("cut", 3, region.data(), region.size(), 50)));
  // the files of the store, as a browser keeps them from one visit to the next (conformaLoad's `keep`)
  namespace fs = std::filesystem;
  std::vector<std::pair<std::string, std::string>> files{{"/store/cut.meaning", whole("/store/cut.meaning")}};
  for (const auto& entry : fs::recursive_directory_iterator("/store/sections")) {
    if (entry.is_regular_file()) files.emplace_back(entry.path().string(), whole(entry.path().c_str()));
  }
  check("sections: each a file of the store", files.size() > 3, std::to_string(files.size()));
  const std::string cut = told(verify("cut", 3)), bundle = told(export_program("cut", 3));
  check("sections: their branches deleted", delete_branch("cut", 3) && delete_branch("cut-folded", 10), error());
  check("sections: they go with the last branch that names them", !fs::exists(files.back().first), files.back().first);
  const auto keep = [](const std::string& path, const std::string& data) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path, std::ios::binary) << data;
  };
  for (const auto& [path, data] : files) keep(path, data);
  check("sections: there again from kept files", told(verify("cut", 3)) == cut);
  check("sections: in one file and out of it", restore("cut-again", 9, bytes(bundle), bundle.size()) && told(verify("cut-again", 9)) == cut, error());
  put("other", second, second.size());
  check("merge", told(merge_branch(m.data(), m.size(), "other", 5)).rfind("error", 0) != 0, error());
  has("branches", told(list_branches()), "other");
  const std::string file = told(export_program(m.data(), m.size()));
  check("a program is restored", restore("back", 4, bytes(file), file.size()), error());
  keep("/store/back.meaning", file);
  check("the same facts, of a kept file too", told(facts("back", 4, 1000)) == told(facts(m.data(), m.size(), 1000)));
  std::string broken = file;
  broken[broken.size() / 2] = static_cast<char>(broken[broken.size() / 2] ^ 1);
  check("a damaged file is refused", !restore("broken", 6, bytes(broken), broken.size()) && !error().empty());
  has("a branch nothing was put into says so", told(ask("nothing", 7, dog.data(), dog.size(), 50)), "put a text or a file into its branch first");
  check("a branch is deleted", delete_branch("other", 5), error());
  has("a name that is no branch's", put("../x", second, second.size()), "not a branch name");
  conforma_close();
  return failed;
}
