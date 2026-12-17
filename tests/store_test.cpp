// The store suite: the store (src/store.cpp) is a directory that holds only .synprog files, one per branch, each a meaning
// sketch (src/sketch.cpp). These tests call its C API exactly as the wasm wrapper (meaning.js) calls it, and meaning-cli as a
// shell would, and check the specification (CLAUDE.md): one output, the program, compiled ahead so a read loads it and runs it;
// no text in any form, only entities' names, provenance being the SHA-1 of the text an ingest read, and where in it; at most a
// thousandth of the text (4 KiB below 4 MB); incremental without limits, in bounded memory. Uses the FineWeb-Edu documents in
// tests/data plus built-in ones (tests/docs.hpp), so it also runs offline. Native: make store-test.
#define MEANING_CLI_NO_MAIN
#include "../src/cli.cpp"
#include "check.hpp"
#include "docs.hpp"
#include <regex>
#include <cstdlib>
#include <set>

namespace store_test {
using namespace check;

// ---- the store API, as meaning.js wraps it ----
std::string err() { return store_error(); }
std::string out(const char* p) { return p ? std::string(p, (size_t)store_ret_len()) : "error: " + err(); }
bool opened = false;
void close() { if (opened) store_close(); opened = false; }
bool open(const std::string& path) { close(); opened = store_open(path.c_str()) == 0; return opened; }
// Selects a branch for one call ("" = main), as store.on(name) does.
struct On { int rc; explicit On(const std::string& b) : rc(store_use(b.c_str())) {} ~On() { store_use(""); } };
J js_or_err(const char* p) { return p ? parse(std::string(p, (size_t)store_ret_len())) : str("error: " + err()); }
bool is_err(const J& j) { return j.t == 's' && starts(j.s, "error: "); }

// Puts a source in chunks of `chunk` bytes (0: one chunk) -> the put's JSON, or a string "error: ...".
J put(const std::string& ref, const std::string& text, const std::string& branch = "", size_t chunk = 0) {
  On on(branch);
  if (on.rc < 0 || store_put_begin(ref.c_str()) < 0) return str("error: " + err());
  const size_t step = chunk ? chunk : std::max<size_t>(text.size(), 1);
  for (size_t i = 0; i < text.size(); i += step)
    if (store_put_chunk(text.data() + i, (int)std::min(step, text.size() - i)) < 0) return str("error: " + err());
  return js_or_err(store_put_end());
}
// Streams documents (ref, text) in one ingest, each in chunks of 64 KiB -> the ingest's JSON.
J ingest(const std::vector<std::pair<std::string, std::string>>& ds, const std::string& options = "", const std::string& branch = "") {
  On on(branch);
  if (on.rc < 0 || store_ingest_begin(options.c_str()) < 0) return str("error: " + err());
  for (auto& d : ds) {
    store_ingest_doc(d.first.c_str());
    for (size_t i = 0; i < d.second.size(); i += 65536) store_ingest_chunk(d.second.data() + i, (int)std::min<size_t>(65536, d.second.size() - i));
    store_ingest_doc_end("");
  }
  return js_or_err(store_ingest_end());
}
J info(const std::string& branch = "") { On on(branch); return js_or_err(store_info()); }
J verify(const std::string& branch = "") { On on(branch); return js_or_err(store_verify()); }
J ask(const std::string& name, int limit = 20, const std::string& branch = "") { On on(branch); return js_or_err(store_ask(name.c_str(), limit)); }
std::string exported(const std::string& branch = "") { On on(branch); const char* p = store_export(); return p ? std::string(p, (size_t)store_ret_len()) : ""; }
J import_(const std::string& data, const std::string& branch = "") {
  On on(branch);
  if (store_import_begin() < 0) return str("error: " + err());
  store_put_chunk(data.data(), (int)data.size());
  return js_or_err(store_import_end());
}
J syn_read(const std::string& op, const std::string& prog) {
  store_import_begin();
  store_put_chunk(prog.data(), (int)prog.size());
  return js_or_err(store_synprog_read(op.c_str()));
}

// ---- the filesystem ----
std::string tmp(const char* name) {
  const char* base = getenv("TMPDIR");
  std::string t = std::string(base && *base ? base : "/tmp") + "/" + name + "XXXXXX";
  std::vector<char> b(t.begin(), t.end()); b.push_back(0);
  return mkdtemp(b.data()) ? std::string(b.data()) : t;
}
std::string shq(const std::string& s) { std::string o = "'"; for (char c : s) o += c == '\'' ? std::string("'\\''") : std::string(1, c); return o + "'"; }
void rm(const std::string& dir) { if (system(("rm -rf " + shq(dir)).c_str()) != 0) printf("  (could not remove %s)\n", dir.c_str()); }
void write_file(const std::string& path, const std::string& data) { FILE* f = fopen(path.c_str(), "wb"); if (f) { fwrite(data.data(), 1, data.size(), f); fclose(f); } }
std::string read_file(const std::string& path) { std::string s; cli::read_file(path, s); return s; }
// The entries of a directory (not . and ..), sorted.
std::vector<std::string> entries(const std::string& dir) {
  std::vector<std::string> v;
  if (DIR* d = opendir(dir.c_str())) { while (dirent* e = readdir(d)) { std::string n = e->d_name; if (n != "." && n != "..") v.push_back(n); } closedir(d); }
  std::sort(v.begin(), v.end());
  return v;
}
// Every file under a directory, recursively, as paths relative to it.
void files_under(const std::string& dir, const std::string& rel, std::vector<std::string>& out) {
  for (auto& n : entries(dir)) {
    struct stat st;
    const std::string full = dir + "/" + n, r = rel.empty() ? n : rel + "/" + n;
    if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) files_under(full, r, out); else out.push_back(r);
  }
}
const docs::Docs& DOCS() { return docs::all(); }
std::string all_text() { std::string t; for (auto& d : DOCS()) t += d.second; return t; }
bool re(const std::string& s, const char* pat) { return std::regex_search(s, std::regex(pat, std::regex::ECMAScript)); }
bool re(const std::string& s, const std::string& pat) { return re(s, pat.c_str()); }
std::string lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }

// ---- the program's bytes, read without the engine's reader ----
// The program's body as stored (inflated): its totals, digests and columns, every byte a reader rebuilds anything from.
std::string body_of(const std::string& w) {
  if (w.size() < 12) return "";
  rec::In in(w, 12);
  const uint64_t blen = in.u(), plen = in.u();
  if (!in.ok || in.i + plen > w.size()) return "";
  const std::string payload = w.substr(in.i, plen);
  if (!(w[6] & 1)) return payload;
  std::string body, why;
  return mm::z::inflate(payload, body, blen, why) ? body : "";
}
// The words of a text: runs of letters, as they are written.
std::vector<std::string> words(const std::string& s) {
  std::vector<std::string> v;
  std::string w;
  for (unsigned char c : s + " ") {
    if (isalpha(c) || c >= 0x80) { w += (char)c; continue; }
    if (!w.empty()) v.push_back(w);
    w.clear();
  }
  return v;
}
// A corpus of about `bytes`: every document again and again, each copy its own source.
std::vector<std::pair<std::string, std::string>> corpus(size_t bytes) {
  std::vector<std::pair<std::string, std::string>> v;
  size_t n = 0;
  for (int copy = 0; n < bytes; copy++)
    for (auto& d : DOCS()) {
      v.push_back({d.first + "#" + std::to_string(copy), "Copy " + std::to_string(copy) + ".\n" + d.second});
      n += v.back().second.size();
    }
  return v;
}

// ---- meaning-cli, as a shell runs it ----
struct Cli { int rc; std::string out, err; };
Cli cli_(const std::vector<std::string>& args, const std::string& input = "") {
  Cli c;
  c.rc = cli::run(args, [&] { return input; }, c.out, c.err);
  return c;
}

// =============================================================================================================== the store

TEST("store: put streams a source into the branch's program; the store holds that one .synprog and nothing else") {
  const std::string d = tmp("meaning-store-");
  OK(open(d), err());
  uint64_t bytes = 0;
  for (auto& doc : DOCS()) {
    const J r = put(doc.first, doc.second, "", 4096);
    OK(!is_err(r), doc.first + ": " + js(r));
    bytes += doc.second.size();
    EQN(D(r, "bytes"), doc.second.size(), doc.first);
    EQN(D(r, "program.text_bytes"), bytes, doc.first);
  }
  EQS(join(entries(d), " "), "main.synprog");
  const J i = info();
  OK(D(i, "exists") == 1, js(i));
  EQS(S(i, "program.profile"), "synaptic-sketch");
  EQN(D(i, "program.format"), sk::kVersion);
  EQN(D(i, "program.documents"), DOCS().size());
  EQN(D(i, "program.text_bytes"), bytes);
  EQN(D(i, "program.bytes"), read_file(d + "/main.synprog").size());
  OK(D(i, "program.facts") > 0 && D(i, "program.entities") > 0, js(i));
  close();
  rm(d);
}

TEST("store: a put in chunks (multi-byte characters split) writes the same program as one put") {
  const std::string a = tmp("meaning-chunk-a-"), b = tmp("meaning-chunk-b-");
  const auto& u = DOCS()[DOCS().size() - 2];  // builtin-utf8
  OK(open(a), err()); OK(!is_err(put(u.first, u.second, "", 1))); close();
  OK(open(b), err()); OK(!is_err(put(u.first, u.second))); close();
  const std::string pa = read_file(a + "/main.synprog"), pb = read_file(b + "/main.synprog");
  OK(!pa.empty());
  OK(pa == pb, "a byte-at-a-time put wrote another program");
  rm(a); rm(b);
}

TEST("spec: a statement is one gate however its names were numbered: the same statement whose evidence names a source (\"85% on the MMLU benchmark\"), read in two documents with other names before it, is one gate that both documents witness") {
  // its identity is its names' keys, never the slot a name sits in: the evidence's name in slot 0 or in slot 5
  sk::St a;
  a.sec = 1; a.he = true; a.ev.name = 1;
  sk::St b = a;
  b.ev.name = 6;
  auto key = [](uint32_t) { return (uint64_t)0x9e3779b97f4a7c15ULL; };  // every slot holds the same name
  OK(sk::st_key(a, key) == sk::st_key(b, key), "a statement's key depends on the slot of its evidence's name");
  // end to end: each part's names are numbered on their own, the writer's pool on its own
  const std::string d = tmp("meaning-evidence-");
  OK(open(d), err());
  const std::string line = "The model scores 85% on the MMLU benchmark.\n";
  const J r = ingest({{"evidence-a", "Acme Corp builds tools in Berlin with Zeta Labs, Omega Inc and Delta Group. " + line}, {"evidence-b", line}});
  OK(!is_err(r), js(r));
  sk::Program p;
  std::string why;
  OK(sk::read(exported(), p, why), why);
  size_t gates = 0, docs = 0;
  for (uint32_t i = 0; i < p.stored; i++)
    if (sk::fact_text(p, p.facts[i]).find("evidence public_benchmark MMLU") != std::string::npos) { gates++; docs = p.facts[i].wit.size(); }
  EQN(gates, 1);
  EQN(docs, 2);
  close();
  rm(d);
}

TEST("spec: no text in any form and no reference to it: the program's bytes are the entities' names and, outside them, no source word, no word code and no SHA-1 of the text (whole or any document)") {
  const std::string d = tmp("meaning-spec-");
  OK(open(d), err());
  std::vector<std::pair<std::string, std::string>> ds(DOCS().begin(), DOCS().end());
  std::string readme;  // prose of its own, so the check sees thousands of words whatever data the suite has
  if (cli::read_file("README.md", readme)) ds.push_back({"README.md", readme});
  OK(!is_err(ingest(ds)));
  const std::string w = exported();
  close();
  rm(d);
  sk::Program p;
  std::string why;
  OK(sk::read(w, p, why), why);
  const std::string body = body_of(w);
  OK(!body.empty(), "the program's body did not inflate");
  // The names column is exactly the entities' names, each the count of bytes it shares at its end with the one before (LEB128),
  // the bytes it adds, NUL.
  std::string names;
  for (size_t i = 0; i < p.names.size(); i++) {
    const std::string& n = p.names[i];
    size_t e = i ? sk::shared_end(p.names[i - 1], n) : 0;
    for (size_t v = e; ; v >>= 7) { names += (char)((v & 0x7f) | (v > 0x7f ? 0x80 : 0)); if (v <= 0x7f) break; }
    names.append(n, 0, n.size() - e);
    names += '\0';
  }
  const size_t at_names = body.find(names);
  OK(at_names != std::string::npos, "the names column is not the entities' names");
  // Every byte but the names column: totals, digests and the facts' columns (numbers and SHA-1s).
  const std::string rest = at_names == std::string::npos ? body : body.substr(0, at_names) + body.substr(at_names + names.size());
  std::set<std::string> name_words;
  for (auto& n : p.names) for (auto& x : words(n)) name_words.insert(lower(x));
  // No other word of the source outside the names, and no word's code anywhere.
  std::set<std::string> held, seen;
  size_t codes = 0;
  for (auto& doc : ds)
    for (auto& x : words(doc.second)) {
      if (x.size() < 5 || name_words.count(lower(x)) || !seen.insert(x).second) continue;
      if (rest.find(x) != std::string::npos) held.insert(x);
      const uint64_t h = rec::fnv64(x.data(), x.size());  // either byte order
      std::string le(8, '\0'), be(8, '\0');
      for (int k = 0; k < 8; k++) { le[k] = (char)(h >> (8 * k)); be[7 - k] = (char)(h >> (8 * k)); }
      codes += body.find(le) != std::string::npos || body.find(be) != std::string::npos;
    }
  std::string ex;
  for (auto& x : held) { if (ex.size() > 200) break; ex += x + " "; }
  EQN(held.size(), 0, "source words the program holds, e.g. " + ex);
  EQN(codes, 0, "word codes the program holds");
  // No reference to the source: no SHA-1 of the text read, nor of any document, in the program's bytes or its body.
  std::string all;
  for (auto& x : ds) all += x.second;
  size_t sha1s = 0;
  auto look = [&](const std::string& t) { const std::string h = sk::unhex(rec::sha1_hex(t)); sha1s += w.find(h) != std::string::npos || body.find(h) != std::string::npos; };
  look(all);
  for (auto& x : ds) look(x.second);
  EQN(sha1s, 0, "SHA-1s of the text the program holds");
  printf("# spec: %zu source words of 5+ letters, %zu entity names (%zu words); held %zu, word codes %zu, SHA-1s of the text %zu; %zu facts\n",
         seen.size(), p.names.size(), name_words.size(), held.size(), codes, sha1s, p.stored);
}

TEST("spec: 1/1000: the program is at most a thousandth of the text it read (4 KiB under 4 MB of text)") {
  const std::string d = tmp("meaning-ratio-");
  OK(open(d), err());
  std::vector<std::pair<std::string, std::string>> small(DOCS().begin(), DOCS().end());
  const J s = ingest(small);
  OK(!is_err(s), js(s));
  OK(D(s, "program.bytes") <= 4096, js(s));
  const J b = ingest(corpus(8u << 20), "", "big");
  OK(!is_err(b), js(b));
  const double text = D(b, "program.text_bytes"), prog = D(b, "program.bytes");
  OK(text >= (8u << 20), js(b));
  OK(prog <= text / 1000, std::to_string(prog) + " B for " + std::to_string(text) + " B of text");
  EQN(read_file(d + "/big.synprog").size(), prog);
  printf("# spec: %.0f B of text -> %.0f B of program (1/%.1f); %.0f facts, %.0f entities, %.0f sources\n", text, prog, text / prog, D(b, "program.facts"),
         D(b, "program.entities"), D(b, "program.sources"));
  close();
  rm(d);
}

TEST("spec: incremental without limits, in bounded memory: ingests add to the branch's program; versions are written as it reads, each naming the one before; parts held and facts tracked stay bounded") {
  const std::string d = tmp("meaning-incr-");
  OK(open(d), err());
  const auto ds = corpus(3u << 20);
  const size_t half = ds.size() / 2;
  const std::vector<std::pair<std::string, std::string>> first(ds.begin(), ds.begin() + half), second(ds.begin() + half, ds.end());
  // a version every 512 KiB (or a quarter more), parts of 16 KiB, at most 4096 facts tracked
  const std::string opts = "{\"commit_bytes\":524288,\"max_segment\":16384,\"batch\":4,\"track_max\":4096}";
  const J a = ingest(first, opts);
  OK(!is_err(a), js(a));
  OK(D(a, "commits") >= 2, js(a));
  OK(D(a, "peak_held") <= (4 + 2) * 16384, "held " + std::to_string(D(a, "peak_held")) + " B");
  OK(D(a, "tracked") <= 2 * 4096, "tracked " + std::to_string(D(a, "tracked")));
  OK(S(a, "program.previous") != std::string(64, '0'), "the last version names the one written before it");
  const std::string after_a = S(a, "program.digest");
  const J b = ingest(second, opts);
  OK(!is_err(b), js(b));
  uint64_t bytes = 0;
  for (auto& x : ds) bytes += x.second.size();
  EQN(D(b, "program.text_bytes"), bytes);
  EQN(D(b, "program.documents"), ds.size());
  OK(D(b, "tracked") <= 2 * 4096, "tracked " + std::to_string(D(b, "tracked")));
  const J v = verify();
  OK(D(v, "ok") == 1, js(v));
  OK(S(v, "previous") != std::string(64, '0') && S(v, "digest") != after_a, js(v));
  // no hash of the text read is kept (no ingest chain): what the program read is said by its totals alone
  OK(!has(b, "program.ingest_chain") && !has(b, "program.sources"), js(at(b, "program")));
  close();
  rm(d);
}

TEST("store: reads load the program and run it: ask (gates in the circuit's order, what the conformal geometry gives), path, impact and findings (the reasoner on its knowledge), entities, disasm") {
  const std::string d = tmp("meaning-read-");
  OK(open(d), err());
  OK(!is_err(put("arch", "Service Alpha depends on Service Beta. Service Beta depends on Ledger DB. Service Alpha depends on Service Beta.\n"
                         "Latency of Checkout Service is 250 ms. Latency of Checkout Service must not exceed 300 ms.\n")));
  OK(!is_err(put("ops", "Latency of Checkout Service is 450 ms.\n")));
  const J a = ask("Service Alpha");
  OK(D(a, "found") == 1, js(a));
  OK(D(a, "facts_total") >= 1, js(a));
  // the gates on its wire in the circuit's order: stored gates by index, then what the geometry gives
  double prev = -1;
  bool ordered = true, derived_seen = false;
  for (auto& f : at(a, "facts").a) {
    const bool dv = at(f, "derived").t == 'b';
    if (dv) { derived_seen = true; continue; }
    ordered = ordered && !derived_seen && D(f, "fact") > prev;
    prev = D(f, "fact");
    OK(!has(f, "support") && !has(f, "probability"), js(f));
  }
  OK(ordered, "facts in the circuit's order, then the derived");
  OK(D(ask("No Such Entity"), "found") == 0);
  const J p = parse(out(store_path("Service Alpha", "Ledger DB")));
  OK(D(p, "found") == 1, js(p));
  EQN(D(p, "hops"), 2, js(p));
  const J im = parse(out(store_impact("Ledger DB", 5)));
  std::vector<std::string> reached;
  for (auto& r : at(im, "nodes").a) reached.push_back(S(r, "entity"));
  OK(std::count(reached.begin(), reached.end(), "Service Beta") && std::count(reached.begin(), reached.end(), "Service Alpha"), js(im));
  const J fi = parse(out(store_findings()));
  OK(at(fi, "conflicts").a.size() >= 1, js(fi));
  OK(D(fi, "rule_violations.count") >= 1, js(fi));
  const J en = parse(out(store_entities(50)));
  OK(D(en, "total") >= 4, js(en));
  for (size_t i = 1; i < at(en, "entities").a.size(); i++) OK(D(at(en, "entities").a[i], "wire") > D(at(en, "entities").a[i - 1], "wire"), "entities in wire order: " + js(en));
  const std::string dis = out(store_disasm());
  OK(re(dis, "^; synaptic-sketch \\(format 13\\)"), dis.substr(0, 200));
  OK(dis.find("SOURCE") == std::string::npos && dis.find("ingest chain") == std::string::npos && dis.find(" @") == std::string::npos, "no source, no place in the text: " + dis.substr(0, 400));
  OK(re(dis, "\n; [0-9]+ gates stored \\([0-9]+ relations\\), [0-9]+ facts derived: [0-9]+ read off their conformal geometry, [0-9]+ kinds in the kind their name narrows, [0-9]+ what some of a concept does or is, [0-9]+ what is done to some of a concept, [0-9]+ denials read off [0-9]+ flats, [0-9]+ read off [0-9]+ denials of relations, [0-9]+ gates reversed \\([0-9]+ inner products, 0 failed\\); [0-9]+ negated gates contradicted; (no gate read was left out|gates read were left out to fit the budget)\n"), dis.substr(0, 400));
  OK(dis.find("\nGEOMETRY g0 located_in(x,y) in PLACE: an individual's sphere in the object's, a kind's point in it; x located_in every sphere it lies in\n") != std::string::npos, dis.substr(0, 1500));
  OK(dis.find("proper name") == std::string::npos && dis.find("said of a kind") == std::string::npos, "the geometry is the relation's alone: " + dis.substr(0, 1500));
  OK(dis.find("WIRE e0 \"") != std::string::npos && dis.find("CIRCUIT") != std::string::npos, dis.substr(0, 400));
  OK(dis.find("support") == std::string::npos && dis.find(" RY ") == std::string::npos, "no support, no rotation from a count");
  close();
  rm(d);
}

TEST("store: running the program maps its wires conformally: a chain of places, a birthplace, a taxonomy and a negated gate the geometry contradicts, all read off the spheres by the conformal inner product") {
  const std::string d = tmp("meaning-geo-");
  OK(open(d), err());
  OK(!is_err(put("places", "Paris is located in France. France is located in Europe. Lyon is located in France.\n"
                           "Victor Hugo was born in Paris.\n"
                           "A poodle is a type of dog. A dog is a type of mammal.\n"
                           "Lyon is not located in Europe.\n")));
  const J in = info();
  EQN(D(in, "program.conformal_failed"), 0, js(in));
  OK(D(in, "program.conformal_tests") >= 4, js(in));
  OK(D(in, "program.placed.region") >= 3, js(in));
  OK(D(in, "program.derived") >= 4, js(in));
  OK(D(in, "program.conflicts") >= 1, "Lyon lies in France's sphere, which lies in Europe's: the negated gate is contradicted: " + js(in));
  auto names = [](const J& x) { std::string o; for (auto& e : x.a) o += (o.empty() ? "" : ",") + e.s; return o; };
  const J pa = ask("Paris");
  EQS(names(at(pa, "where")), "France,Europe", js(pa));
  auto derives = [](const J& x, const std::string& what) {
    for (auto& f : at(x, "facts").a) if (at(f, "derived").t == 'b' && S(f, "statement").find(what) != std::string::npos) return true;
    return false;
  };
  OK(derives(pa, "Paris located_in Europe"), js(pa));
  const J vh = ask("Victor Hugo");
  OK(derives(vh, "Victor Hugo born_in France") && derives(vh, "Victor Hugo born_in Europe"), js(vh));
  const J fr = ask("France");
  OK(("," + names(at(fr, "holds.place")) + ",").find(",Paris,") != std::string::npos, js(fr));
  const J po = ask("poodle");
  OK(derives(po, "poodle is_a mammal"), js(po));
  const std::string dis = out(store_disasm());
  // radius by scope: Paris and Lyon hold nothing (2), France holds them (6), Europe holds France (18); each placed 2ρ from its
  // container's center, a dilation by 1/3
  OK(re(dis, "\nGATE f[0-9]+ located_in e[0-9]+ e[0-9]+  PLACE sphere s[0-9]+: T\\([+-]4 e[0-9]+\\)·D\\(1/3\\) in e[0-9]+'s sphere s[0-9]+, radius 2  \\| "), dis);
  OK(re(dis, "\nGATE f[0-9]+ located_in e[0-9]+ e[0-9]+  PLACE sphere s[0-9]+: T\\([+-]12 e[0-9]+\\)·D\\(1/3\\) in e[0-9]+'s sphere s[0-9]+, radius 6  \\| "), dis);
  OK(re(dis, "\nSPHERE PLACE s[0-9]+ e[0-9]+ radius 18 T\\([+-]36 e[0-9]+\\)·D\\(18\\)\n"), dis);
  OK(re(dis, "\nHOLDS f[0-9]+ g[0-9]+ via f[0-9]+ f[0-9]+ at [0-9]+\\.[0-9]{3}  \\| claim \\(observed\\): Paris located_in Europe"), dis);
  OK(re(dis, "\nCONFLICT f[0-9]+ f[0-9]+  \\| .*[Ll]yon not located_in Europe"), dis);
  printf("# geometry: %.0f gates, %.0f spheres, %.0f points, %.0f derived, %.0f inner products, %.0f conflicts\n", D(in, "program.facts"), D(in, "program.spheres"),
         D(in, "program.points"), D(in, "program.derived"), D(in, "program.conformal_tests"), D(in, "program.conflicts"));
  close();
  rm(d);
}

TEST("spec: overlap, read by a synaptic walk: every wire an actor, every reference a synapse, all actors at once round after round, so neither the order of the gates nor the threads change what is read; a kind lies in the kind its name narrows (\"hunting dog\" in \"dog\"), and so does what lies in it, never carried on to what the program states of the head; a stated is_a the names give is not stored, one the head's stated containers need is; each containment read off the geometry carries its relative geodesic distance (the scope gap ln(ρ outer / ρ inner)), growing up the chain; what a thing does or is, some of each least concept it lies in does or is (\"dogs eat meat\", \"a dog is a pet\": some pet eats meat; \"a dog is a mammal\" and \"a pet\": some mammal is a pet, their meet spheres crossing), never further up; the gate's other end is read up the spheres that hold it the same way (\"smoking causes lung cancer\", lung cancer in cancer: smoking causes some cancer); a denial of the kind against it is a conflict, and against the gate of a thing in it (dog eats meat); crossing meet spheres print their rim (the circle σa∧σb) with its exact radius²; the file holds the names in containment order, each as what it adds to the one before, and the relation gates by relation, object and subject") {
  const std::string d = tmp("meaning-overlap-");
  OK(open(d), err());
  const std::string a = "A beagle is a hunting dog. Dogs are mammals. A dog is a pet. Mammals are animals. Dogs eat meat. Pets do not eat meat.\n"
                        "A collie is a herding dog. Lung cancer is a type of cancer. Smoking causes lung cancer. Cancer is a disease.\n"
                        "Plants absorb water. Paris is a city. A beagle is a dog.\n";
  const std::string b = "A beagle is a dog. Paris is a city. Plants absorb water. Cancer is a disease. Smoking causes lung cancer. Lung cancer is a type of cancer.\n"
                        "A collie is a herding dog. Pets do not eat meat. Dogs eat meat. Mammals are animals. A dog is a pet. Dogs are mammals.\n"
                        "A beagle is a hunting dog.\n";
  OK(!is_err(put("overlap", a)));
  OK(!is_err(put("overlap", b, "other")));
  const std::string w = exported(), w2 = exported("other");
  sk::Program p;
  std::string why;
  OK(sk::read(w, p, why), why);
  std::set<std::string> stored, named, some, someo, flat, rel, geo;
  for (size_t i = 0; i < p.facts.size(); i++) {
    const sk::PFact& f = p.facts[i];
    const std::string t = sk::fact_text(p, f);
    (i < p.stored ? stored : f.how == sk::D_NAME ? named : f.how == sk::D_SOME ? some : f.how == sk::D_SOMEO ? someo : f.how == sk::D_FLAT ? flat
     : f.how == sk::D_RDEN || f.how == sk::D_REV ? rel : geo).insert(t);
  }
  auto all = [](const std::set<std::string>& x) { std::string o; for (auto& y : x) o += y + "; "; return o; };
  const std::string fs = "stored: " + all(stored) + "| by name: " + all(named) + "| some: " + all(some) + "| object: " + all(someo) + "| geometry: " + all(geo);
  // containment by name: hunting dog and herding dog in dog, and a collie (a herding dog) in dog through it. "Lung cancer is a
  // type of cancer" and "A beagle is a dog" are stored: cancer and dog lie in what the text states of them (a disease; a
  // mammal and a pet), which the names do not carry on
  EQS(all(named), "claim (observed): collie is_a dog; claim (observed): herding dog is_a dog; claim (observed): hunting dog is_a dog; ", fs);
  OK(stored.count("claim (observed): lung cancer is_a cancer") && stored.count("claim (observed): beagle is_a dog") && stored.count("claim (observed): smoking causes lung cancer") &&
     stored.count("claim (observed): beagle is_a hunting dog"), fs);
  // the geometry: the stated chains, read through; what the program states of dog is not carried into what its name narrows:
  // no hunting dog, herding dog or collie in mammal, pet or animal
  EQS(all(geo), "claim (observed): beagle is_a animal; claim (observed): beagle is_a mammal; claim (observed): beagle is_a pet; claim (observed): dog is_a animal; "
                "claim (observed): lung cancer is_a disease; ", fs);
  for (const char* x : {"hunting dog", "herding dog", "collie"})
    for (const char* z : {"mammal", "pet", "animal"}) OK(!geo.count(std::string("claim (observed): ") + x + " is_a " + z), x + (" is_a " + std::string(z)) + " | " + fs);
  // the relative geodesic distance grows up the chain: beagle in dog, in mammal, in animal
  auto dist_of = [&](const std::string& t) -> uint32_t {
    for (auto& f : p.facts) if (sk::fact_text(p, f) == "claim (observed): " + t) return f.dist;
    return UINT32_MAX;
  };
  const uint32_t d1 = dist_of("beagle is_a dog"), d2 = dist_of("beagle is_a mammal"), d3 = dist_of("beagle is_a animal");
  OK(d1 > 0 && d1 < d2 && d2 < d3 && d3 != UINT32_MAX, std::to_string(d1) + " " + std::to_string(d2) + " " + std::to_string(d3));
  EQN(dist_of("dog is_a mammal") > 0 && dist_of("dog is_a animal") > dist_of("dog is_a mammal"), 1, fs);
  // some of a concept, the least it lies in: dog lies in mammal and in pet (its own gates), and in animal through mammal; and where the
  // meet spheres around what two concepts share cross (neither holds the other), some of each is the other
  // (a beagle is a dog and a hunting dog, but the names hold every hunting dog a dog: nothing of some of either)
  EQS(all(some), "claim (observed): some mammal eats meat; claim (observed): some mammal is_a pet; claim (observed): some pet eats meat; claim (observed): some pet is_a mammal; ", fs);
  // a plant absorbs water and smoking causes lung cancer, but plant and smoking lie in no concept: nothing of some of them.
  // The other end of the gate, lung cancer, lies in cancer (its sphere in cancer's, in the space of kinds and in the space of
  // names): smoking causes some cancer; water lies in nothing, meat in nothing. No denial of a kind: no flat
  OK(stored.count("claim (observed): plant absorbs water"), fs);
  EQS(all(someo), "claim (observed): smoking causes some cancer; ", fs);
  OK(flat.empty() && p.flats.empty(), fs);
  // the denial of the kind against what some of it does, and against a thing in it that does it (a dog, in pet's sphere, eats
  // meat): the denial is read no further (no relation is reversed here either)
  size_t denied = 0;
  for (auto& c : p.conflicts)
    if (sk::fact_text(p, p.facts[c.first]) == "claim (observed): pet not eats meat" &&
        (sk::fact_text(p, p.facts[c.second]) == "claim (observed): some pet eats meat" || sk::fact_text(p, p.facts[c.second]) == "claim (observed): dog eats meat"))
      denied++;
  EQN(denied, 2, fs);
  EQN(p.conflicts.size(), 2, fs);
  OK(rel.empty(), all(rel));
  // the same sentences in another order: the same file, byte for byte
  OK(w == w2, "the two orders give different programs");
  // the gates run in reverse: the same facts, each with the same distance and read through the same gates, and the same conflicts
  {
    auto facts_of = [](const sk::Program& x) {
      std::set<std::string> o;
      for (size_t i = x.stored; i < x.facts.size(); i++) {
        const sk::PFact& f = x.facts[i];
        std::string v = sk::fact_text(x, f) + " at " + std::to_string(f.dist) + " via";
        for (uint32_t g : f.via) v += " " + sk::fact_text(x, x.facts[g]);
        o.insert(v);
      }
      for (auto& c : x.conflicts) o.insert("conflict " + sk::fact_text(x, x.facts[c.first]) + " / " + sk::fact_text(x, x.facts[c.second]));
      return o;
    };
    sk::Program q = p;
    q.facts.resize(q.stored);
    std::reverse(q.facts.begin(), q.facts.begin() + q.rows);
    sk::run_program(q);
    OK(facts_of(q) == facts_of(p), "the reversed gates read otherwise");
  }
  // the names: kinds first, each group in order of the name read from its end, so a kind follows the name it ends with
  bool order = true;
  for (size_t i = 1; i < p.names.size(); i++) order = order && sk::wire_before(p.names[i - 1], p.types[i - 1], p.names[i], p.types[i]);
  OK(order, "the names' order");
  auto at_ = [&](const char* n) { size_t i = 0; while (i < p.names.size() && p.names[i] != n) i++; return i; };
  OK(at_("dog") < at_("herding dog") && at_("herding dog") < at_("hunting dog") && at_("cancer") < at_("lung cancer") && at_("hunting dog") < at_("Paris") && at_("Paris") < p.names.size(),
     "dog, herding dog, hunting dog; cancer, lung cancer; then the individuals");
  // the relation gates, as stored: by relation, object, subject
  bool rows = true;
  for (size_t i = 1; i < p.rows; i++) {
    const auto &x = p.facts[i - 1].s.r[0], &y = p.facts[i].s.r[0];
    rows = rows && std::make_tuple(x.pred >> 1, x.o, x.s) <= std::make_tuple(y.pred >> 1, y.o, y.s);
  }
  OK(rows && p.rows >= 8, "the relation gates' order");
  // the rims: dog lies in a lens of mammal's, pet's and animal's meet spheres; pet's crosses the others: a circle each
  const std::string dis = sk::disasm(p);
  OK(re(dis, "\nRIM KIND s[0-9]+ s[0-9]+ around e[0-9]+ radius² [0-9]+(/[0-9]+)?\n"), dis);
  OK(re(dis, "\nHOLDS f[0-9]+ g[0-9]+ by name  \\| claim \\(observed\\): hunting dog is_a dog\n"), dis);
  OK(re(dis, "\nHOLDS f[0-9]+ g[0-9]+ by name via f[0-9]+ f[0-9]+  \\| claim \\(observed\\): collie is_a dog\n"), dis);
  OK(re(dis, "\nHOLDS f[0-9]+ g[0-9]+ via f[0-9]+ f[0-9]+ f[0-9]+ at [0-9]+\\.[0-9]{3}  \\| claim \\(observed\\): beagle is_a animal\n"), dis);
  OK(re(dis, "\nSOME f[0-9]+ via f[0-9]+ f[0-9]+  \\| claim \\(observed\\): some pet eats meat\n"), dis);
  OK(re(dis, "\nSOME f[0-9]+ via f[0-9]+ f[0-9]+  \\| claim \\(observed\\): some mammal is_a pet\n"), dis);
  OK(re(dis, "\nSOMEOF f[0-9]+ via f[0-9]+ f[0-9]+  \\| claim \\(observed\\): smoking causes some cancer\n"), dis);
  const J in = info();
  EQN(D(in, "program.derived_how.name"), named.size(), js(in));
  EQN(D(in, "program.derived_how.some"), some.size(), js(in));
  EQN(D(in, "program.derived_how.geometry"), geo.size(), js(in));
  EQN(D(in, "program.derived_how.some_object"), someo.size(), js(in));
  EQN(D(in, "program.conformal_failed"), 0, js(in));
  const J be = ask("beagle");
  OK(js(be).find("\"how\":\"geometry\"") != std::string::npos && js(be).find("beagle is_a animal") != std::string::npos && js(be).find("\"distance\":") != std::string::npos, js(be));
  const J pe = ask("pet");
  OK(js(pe).find("some pet eats meat") != std::string::npos && js(pe).find("\"some\":true") != std::string::npos, js(pe));
  printf("# overlap: %zu stored, %zu by name, %zu of some of a concept, %zu read off the geometry (beagle at %s, %s, %s nats); %zu conflict(s); the same file from both orders, the same facts from the gates reversed\n",
         stored.size(), named.size(), some.size(), geo.size(), sk::dist_str(d1).c_str(), sk::dist_str(d2).c_str(), sk::dist_str(d3).c_str(), p.conflicts.size());
  close();
  rm(d);
}

TEST("spec: relations read off the eCGA geometry, not off rules: a denial of a kind (\"a whale is not a fish\") is a flat, the plane σS − σO of the two spheres; what lies in one concept's spheres (by the inner product, in the space of kinds or in the space of names), outside every sphere of the other (inside −σO, its sphere with the orientation turned) and on its side of the flat is denied the other, from both sides (Moby Dick and blue whale not fish, shark not whale); a thing in both is a conflict, never a denial (orca); a gate's object read up the least spheres that hold it gives what is done to some of a concept (blue whale eats some crustacean, smoking causes some cancer), against a denial a conflict; a stated is_a the names give stays when its object is an end of a flat; both orders the same file, the gates reversed the same facts") {
  const std::string d = tmp("meaning-flat-");
  OK(open(d), err());
  const std::string a = "A whale is not a fish. Blue whales eat krill. Krill is a crustacean. A shark is a fish. A whale is a mammal. Mammals are animals.\n"
                        "Moby Dick is a whale. An orca is a whale. An orca is a fish. Smoking causes lung cancer. Cancer is not an infection.\n"
                        "Lung cancer is a type of cancer. Adenocarcinoma is a type of lung cancer. Smoking does not cause cancer.\n";
  const std::string b = "Smoking does not cause cancer. Adenocarcinoma is a type of lung cancer. Lung cancer is a type of cancer.\n"
                        "Cancer is not an infection. Smoking causes lung cancer. An orca is a fish. An orca is a whale. Moby Dick is a whale.\n"
                        "Mammals are animals. A whale is a mammal. A shark is a fish. Krill is a crustacean. Blue whales eat krill. A whale is not a fish.\n";
  OK(!is_err(put("flat", a)));
  OK(!is_err(put("flat", b, "other")));
  const std::string w = exported(), w2 = exported("other");
  OK(w == w2, "the two orders give different programs");
  sk::Program p;
  std::string why;
  OK(sk::read(w, p, why), why);
  std::set<std::string> stored, flat, someo;
  for (size_t i = 0; i < p.facts.size(); i++) {
    const sk::PFact& f = p.facts[i];
    const std::string t = sk::fact_text(p, f);
    if (i < p.stored) stored.insert(t);
    else if (f.how == sk::D_FLAT) flat.insert(t);
    else if (f.how == sk::D_SOMEO) someo.insert(t);
  }
  auto all = [](const std::set<std::string>& x) { std::string o; for (auto& y : x) o += y + "; "; return o; };
  const std::string fs = "stored: " + all(stored) + "| flat: " + all(flat) + "| object: " + all(someo);
  // the flats' two sides: in whale (Moby Dick a point in its sphere; blue whale in the space of names), denied fish; in fish
  // (shark), denied whale; in cancer (lung cancer, and Adenocarcinoma through it), denied infection, which holds nothing
  EQS(all(flat), "claim (observed): Adenocarcinoma not is_a infection; claim (observed): Moby Dick not is_a fish; claim (observed): blue whale not is_a fish; "
                 "claim (observed): lung cancer not is_a infection; claim (observed): shark not is_a whale; ", fs);
  EQS(all(someo), "claim (observed): blue whale eats some crustacean; claim (observed): smoking causes some cancer; ", fs);
  // the names give lung cancer in cancer, but cancer is an end of a flat: the gate stays, so Adenocarcinoma's sphere lies in cancer's
  OK(stored.count("claim (observed): lung cancer is_a cancer"), fs);
  // conflicts: orca in whale and in fish (the flat's two sides), some whale a fish, smoking causing some cancer, and the gate of
  // causes from smoking to lung cancer, whose sphere lies in cancer's (the denial of a relation, read by the inner product)
  std::set<std::string> cs;
  for (auto& c : p.conflicts) cs.insert(sk::fact_text(p, p.facts[c.first]) + " / " + sk::fact_text(p, p.facts[c.second]));
  EQS(all(cs), "claim (observed): smoking not causes cancer / claim (observed): smoking causes lung cancer; "
               "claim (observed): smoking not causes cancer / claim (observed): smoking causes some cancer; claim (observed): whale not is_a fish / claim (observed): orca is_a fish; "
               "claim (observed): whale not is_a fish / claim (observed): orca is_a whale; claim (observed): whale not is_a fish / claim (observed): some whale is_a fish; ", fs);
  // the flats as the program prints them: whale's and fish's own spheres apart, the plane's normal and 2δ; infection has no sphere
  const std::string dis = sk::disasm(p);
  OK(re(dis, "\nFLAT f[0-9]+ e[0-9]+ e[0-9]+ KIND s[0-9]+ s[0-9]+ apart n \\([-+0-9e ]+\\) 2δ -?[0-9]+ denies 2 1  \\| claim \\(observed\\): whale not is_a fish\n"), dis);
  OK(re(dis, "\nFLAT f[0-9]+ e[0-9]+ e[0-9]+ no sphere denies 2 0  \\| claim \\(observed\\): cancer not is_a infection\n"), dis);
  OK(re(dis, "\nDENIES f[0-9]+ g[0-9]+ via f[0-9]+ f[0-9]+  \\| claim \\(observed\\): blue whale not is_a fish\n"), dis);
  OK(re(dis, "\nSOMEOF f[0-9]+ via f[0-9]+ f[0-9]+  \\| claim \\(observed\\): blue whale eats some crustacean\n"), dis);
  OK(re(dis, "\nSPHERE NAME s[0-9]+ e[0-9]+ radius 2 in s[0-9]+ T\\([+-]4 e[0-9]+\\)·D\\(1/3\\) by f[0-9]+\n"), dis);
  const J in = info();
  EQN(D(in, "program.derived_how.flat"), flat.size(), js(in));
  EQN(D(in, "program.derived_how.some_object"), someo.size(), js(in));
  EQN(D(in, "program.flats.denials"), 2, js(in));
  EQN(D(in, "program.flats.apart"), 1, js(in));
  EQN(D(in, "program.name_spheres"), 4, js(in));
  EQN(D(in, "program.conformal_failed"), 0, js(in));
  EQN(D(in, "program.conflicts"), 5, js(in));
  const J bw = ask("blue whale");
  OK(js(bw).find("\"how\":\"flat\"") != std::string::npos && js(bw).find("\"some_object\":true") != std::string::npos, js(bw));
  // the gates run in reverse: the same facts, read through the same gates, and the same conflicts
  {
    auto facts_of = [](const sk::Program& x) {
      std::set<std::string> o;
      for (size_t i = x.stored; i < x.facts.size(); i++) {
        std::string v = sk::fact_text(x, x.facts[i]) + " via";
        for (uint32_t g : x.facts[i].via) v += " " + sk::fact_text(x, x.facts[g]);
        o.insert(v);
      }
      for (auto& c : x.conflicts) o.insert("conflict " + sk::fact_text(x, x.facts[c.first]) + " / " + sk::fact_text(x, x.facts[c.second]));
      return o;
    };
    sk::Program q = p;
    q.facts.resize(q.stored);
    std::reverse(q.facts.begin(), q.facts.begin() + q.rows);
    sk::run_program(q);
    OK(facts_of(q) == facts_of(p), "the reversed gates read otherwise");
  }
  printf("# flats: %zu denials read off %zu flats, %zu of what is done to some of a concept, %zu conflict(s)\n", flat.size(), p.flats.size(), someo.size(), p.conflicts.size());
  close();
  rm(d);
}

TEST("spec: every relation's denial is read in the spaces its facts are read in, the other way, from both ends; what it says of what lies below its ends only where its relation has geometry of its own: a place relation's object end down the space of places (Munich in Germany, Lyon in France, Wales in the United Kingdom); down the spaces of kinds, where a relation is read up only as some of a concept, a denial is a check, not a fact (no macrolide not treats influenza, no smoking not causes Lewy body disease); a place relation's subject end is not read down its parts (no Belfast not part_of United Kingdom); a gate of R joining the two ends' spheres, read by the inner product (thimerosal vaccine causes regressive autism), is a conflict; a gate's point pair reversed by the schema's relations that read both ways or each other (Spain borders France, Marie Curie spouse_of Pierre Curie, Marie Curie parent_of Eve Curie, United Kingdom has_part Wales), denials too (Pierre Curie not spouse_of Irene Curie), and a denial of a gate read either way a conflict (Marie Curie not the wife of Pierre Curie); both orders the same file, the gates reversed the same facts") {
  const std::string d = tmp("meaning-rden-");
  OK(open(d), err());
  const std::string a = "Vaccines do not cause autism. MMR is a vaccine. Regressive autism is a type of autism. Thimerosal vaccines cause regressive autism.\n"
                        "Antibiotics do not cure influenza. A macrolide is an antibiotic. Macrolides cure pneumonia. A tetracycline is an antibiotic.\n"
                        "Smoking does not cause dementia. Lewy body disease is a type of dementia. Alcohol causes Lewy body disease. Pick disease is a type of dementia.\n"
                        "Ireland is not part of the United Kingdom. Wales is part of the United Kingdom. Belfast is part of Ireland. Lyon is located in France. Marie Curie was not born in France.\n"
                        "Paris is not located in Germany. Munich is located in Germany.\n"
                        "France borders Spain. Pierre Curie was the husband of Marie Curie. Marie Curie was not the wife of Pierre Curie. Pierre Curie was not the husband of Irene Curie. "
                        "Eve Curie was the daughter of Marie Curie.\n";
  const std::string b = "Eve Curie was the daughter of Marie Curie. Pierre Curie was not the husband of Irene Curie. Marie Curie was not the wife of Pierre Curie. "
                        "Pierre Curie was the husband of Marie Curie. France borders Spain.\n"
                        "Munich is located in Germany. Paris is not located in Germany.\n"
                        "Marie Curie was not born in France. Lyon is located in France. Belfast is part of Ireland. Wales is part of the United Kingdom. Ireland is not part of the United Kingdom.\n"
                        "Pick disease is a type of dementia. Alcohol causes Lewy body disease. Lewy body disease is a type of dementia. Smoking does not cause dementia.\n"
                        "A tetracycline is an antibiotic. Macrolides cure pneumonia. A macrolide is an antibiotic. Antibiotics do not cure influenza.\n"
                        "Thimerosal vaccines cause regressive autism. Regressive autism is a type of autism. MMR is a vaccine. Vaccines do not cause autism.\n";
  OK(!is_err(put("rden", a)));
  OK(!is_err(put("rden", b, "other")));
  const std::string w = exported(), w2 = exported("other");
  OK(w == w2, "the two orders give different programs");
  sk::Program p;
  std::string why;
  OK(sk::read(w, p, why), why);
  std::set<std::string> den, rev;
  for (size_t i = p.stored; i < p.facts.size(); i++) {
    const sk::PFact& f = p.facts[i];
    if (f.how == sk::D_RDEN) den.insert(sk::fact_text(p, f));
    else if (f.how == sk::D_REV) rev.insert(sk::fact_text(p, f));
  }
  auto all = [](const std::set<std::string>& x) { std::string o; for (auto& y : x) o += y + "; "; return o; };
  const std::string fs = "denied: " + all(den) + "| reversed: " + all(rev);
  EQS(all(den), "claim (observed): Ireland not part_of wales; claim (observed): Marie Curie not born_in Lyon; claim (observed): Paris not located_in Munich; ", fs);
  EQS(all(rev), "claim (observed): Ireland has_part belfast; claim (observed): Marie Curie parent_of Eve Curie; claim (observed): Marie Curie spouse_of Pierre Curie; "
                "claim (observed): Pierre Curie not spouse_of Irene Curie; claim (observed): Spain borders France; claim (observed): United Kingdom has_part wales; "
                "claim (observed): United Kingdom not has_part Ireland; ", fs);
  std::set<std::string> cs;
  for (auto& c : p.conflicts) cs.insert(sk::fact_text(p, p.facts[c.first]) + " / " + sk::fact_text(p, p.facts[c.second]));
  EQS(all(cs), "claim (observed): Pierre Curie not spouse_of Marie Curie / claim (observed): Pierre Curie spouse_of Marie Curie; "
               "claim (observed): vaccine not causes autism / claim (observed): thimerosal vaccine causes regressive autism; ", fs);
  const std::string dis = sk::disasm(p);
  OK(re(dis, "\nRDENIES f[0-9]+ via f[0-9]+ f[0-9]+  \\| claim \\(observed\\): Marie Curie not born_in Lyon\n"), dis);
  OK(re(dis, "\nREVERSES f[0-9]+ via f[0-9]+  \\| claim \\(observed\\): Spain borders France\n"), dis);
  OK(re(dis, "\nRDENY f[0-9]+ treats e[0-9]+ e[0-9]+ denies 0 0  \\| claim \\(observed\\): antibiotic not treats influenza\n"), dis);
  OK(re(dis, "\nRDENY f[0-9]+ causes e[0-9]+ e[0-9]+ denies 0 0  \\| claim \\(observed\\): vaccine not causes autism\n"), dis);
  OK(re(dis, "\nRDENY f[0-9]+ located_in e[0-9]+ e[0-9]+ denies 0 1  \\| claim \\(observed\\): Paris not located_in Germany\n"), dis);
  const J in = info();
  EQN(D(in, "program.derived_how.relation_denial"), den.size(), js(in));
  EQN(D(in, "program.derived_how.reversed"), rev.size(), js(in));
  EQN(D(in, "program.relation_denials.denials"), 7, js(in));
  EQN(D(in, "program.relation_denials.read"), 3, js(in));
  EQN(D(in, "program.conformal_failed"), 0, js(in));
  const J mc = ask("Marie Curie");
  OK(js(mc).find("\"how\":\"relation_denial\"") != std::string::npos && js(mc).find("Marie Curie not born_in Lyon") != std::string::npos, js(mc));
  const J sp = ask("Spain");
  OK(js(sp).find("\"how\":\"reversed\"") != std::string::npos && js(sp).find("Spain borders France") != std::string::npos, js(sp));
  // the gates run in reverse: the same facts, read through the same gates, and the same conflicts
  {
    auto facts_of = [](const sk::Program& x) {
      std::set<std::string> o;
      for (size_t i = x.stored; i < x.facts.size(); i++) {
        std::string v = sk::fact_text(x, x.facts[i]) + " via";
        for (uint32_t g : x.facts[i].via) v += " " + sk::fact_text(x, x.facts[g]);
        o.insert(v);
      }
      for (auto& c : x.conflicts) o.insert("conflict " + sk::fact_text(x, x.facts[c.first]) + " / " + sk::fact_text(x, x.facts[c.second]));
      return o;
    };
    sk::Program q = p;
    q.facts.resize(q.stored);
    std::reverse(q.facts.begin(), q.facts.begin() + q.rows);
    sk::run_program(q);
    OK(facts_of(q) == facts_of(p), "the reversed gates read otherwise");
  }
  printf("# relation denials: %zu read off %zu denials; %zu gates reversed; %zu conflict(s)\n", den.size(), p.rdens.size(), rev.size(), p.conflicts.size());
  close();
  rm(d);
}

TEST("spec: a stated gate that a relation's denial is read through is stored, not left to the names: \"a beagle is a dog\" beside \"a beagle is a hunting dog\" is given back by name where nothing is denied of dogs, and stays a gate where something is (\"dogs do not eat chocolate\"), so the denial is set against what the text says a beagle does; the program runs to the facts and conflicts of the gates the text states") {
  // nothing denied of dogs: the gate is left to the names, and running gives it back
  const std::string d = tmp("meaning-rden-name-");
  OK(open(d), err());
  OK(!is_err(put("kinds", "A beagle is a hunting dog. A beagle is a dog. Dogs eat meat. Beagles eat chocolate.\n")));
  const std::string plain = exported();
  close();
  rm(d);
  // dogs denied a relation; a conjecture denied a place: the gates stay
  const std::string d2 = tmp("meaning-rden-name2-");
  OK(open(d2), err());
  OK(!is_err(put("kinds", "A beagle is a hunting dog. A beagle is a dog. Dogs do not eat chocolate. Beagles eat chocolate.\n"
                          "A hypothesis is an unverified scientific conjecture. A hypothesis is a conjecture. A conjecture is not part of mathematics. "
                          "A hypothesis is part of mathematics.\n")));
  const std::string denied = exported();
  auto read_of = [&](const std::string& w, std::set<std::string>& stored, std::set<std::string>& named, std::set<std::string>& den, std::set<std::string>& cs) {
    sk::Program p;
    std::string why;
    OK(sk::read(w, p, why), why);
    for (size_t i = 0; i < p.facts.size(); i++) {
      const sk::PFact& f = p.facts[i];
      if (i < p.stored) stored.insert(sk::fact_text(p, f));
      else if (f.how == sk::D_NAME) named.insert(sk::fact_text(p, f));
      else if (f.how == sk::D_RDEN) den.insert(sk::fact_text(p, f));
    }
    for (auto& c : p.conflicts) cs.insert(sk::fact_text(p, p.facts[c.first]) + " / " + sk::fact_text(p, p.facts[c.second]));
  };
  auto all = [](const std::set<std::string>& x) { std::string o; for (auto& y : x) o += y + "; "; return o; };
  {
    std::set<std::string> stored, named, den, cs;
    read_of(plain, stored, named, den, cs);
    const std::string fs = "stored: " + all(stored) + "| by name: " + all(named) + "| conflicts: " + all(cs);
    OK(stored.count("claim (observed): beagle is_a hunting dog"), fs);
    OK(!stored.count("claim (observed): beagle is_a dog"), fs);
    OK(named.count("claim (observed): beagle is_a dog"), fs);
    OK(cs.empty(), fs);
  }
  {
    std::set<std::string> stored, named, den, cs;
    read_of(denied, stored, named, den, cs);
    const std::string fs = "stored: " + all(stored) + "| by name: " + all(named) + "| denied: " + all(den) + "| conflicts: " + all(cs);
    OK(stored.count("claim (observed): beagle is_a dog"), fs);
    OK(stored.count("claim (observed): hypothesis is_a conjecture"), fs);
    OK(cs.count("claim (observed): dog not eats chocolate / claim (observed): beagle eats chocolate"), fs);
    OK(cs.count("claim (observed): conjecture not part_of mathematics / claim (observed): hypothesis part_of mathematics"), fs);
    // a denial the program's own gates contradict is read no further
    OK(!den.count("claim (observed): conjecture not part_of hypothesis"), fs);
    printf("# a denial's gates stay: %zu stored, %zu conflict(s)\n", stored.size(), cs.size());
  }
  close();
  rm(d2);
}

TEST("spec: the run is a line of kernels over the actors: every stage read by its actors at once, the same facts in the same order with the same identities, distances and gates on one thread and on many; a row's identity made from its two names' keys is its statement's identity; a claim table keeps each statement's first and best reading whichever thread came first") {
  // a row's identity the short way: every relation, every flags byte
  {
    const sk::RowKeys& rk = sk::row_keys();
    size_t all = 0, fast = 0, same = 0;
    for (uint32_t c = 0; c < sk::kVocabN; c++)
      for (uint8_t fl = 0; fl < 4; fl++) {
        const sk::Val pred = (sk::Val)(c << 1);
        const uint64_t ka = 0x1234567890ABCDEFull * (c + 1), kb = 0x0F1E2D3C4B5A6978ull ^ ((uint64_t)c * 977 + fl);
        all++;
        fast += rk.has(pred, fl);
        same += rk.has(pred, fl) && rk.key(pred, ka, kb, fl) == sk::st_key(sk::row_st(pred, 0, 1, fl), [&](uint32_t r) { return r ? kb : ka; });
      }
    EQN(fast, all, "every relation's row ends with its two names");
    EQN(same, all, "the short key is the statement's key");
    OK(!rk.has((sk::Val)(5 << 1 | 1), 0), "a relation that is a name is keyed the long way");
  }
  // a claim table: 200,000 readings of 5,000 statements offered by every lane at once
  {
    const size_t M = 200000, S = 5000;
    std::vector<uint64_t> key(M);
    std::vector<uint32_t> rank(M), first(S, UINT32_MAX), best(S, UINT32_MAX);
    for (size_t c = 0; c < M; c++) {
      const uint64_t st = (c * 7919 + c / 13) % S;
      key[c] = rec::fnv64((const char*)&st, 8);
      rank[c] = (uint32_t)((c * 2654435761ull) % 1000);
      if (first[st] == UINT32_MAX) first[st] = (uint32_t)c;
      if (best[st] == UINT32_MAX || rank[c] < rank[best[st]]) best[st] = (uint32_t)c;
    }
    sk::Claims C(M);
    auto key_of = [&](uint32_t c) { return key[c]; };
    actor::parallel_for(M, 64, [&](size_t b, size_t e) {
      for (size_t c = b; c < e; c++) {
        const uint32_t sl = C.claim((uint32_t)c, key[c], key_of);
        sk::Claims::keep(C.slots[sl].first, (uint32_t)c, [](uint32_t u, uint32_t v) { return u < v; });
        sk::Claims::keep(C.slots[sl].best, (uint32_t)c, [&](uint32_t u, uint32_t v) { return rank[u] != rank[v] ? rank[u] < rank[v] : u < v; });
      }
    });
    size_t claimed = 0, right = 0;
    for (size_t i = 0; i <= C.mask; i++) claimed += C.slots[i].own.load() != 0;
    for (uint64_t st = 0; st < S; st++) {
      const uint32_t sl = C.find(rec::fnv64((const char*)&st, 8), key_of);
      right += sl != UINT32_MAX && C.slots[sl].first.load() == first[st] + 1 && C.slots[sl].best.load() == best[st] + 1;
    }
    EQN(claimed, S, "one slot per statement");
    EQN(right, S, "each statement's first reading and its best");
    const uint64_t none = 12345;
    OK(C.find(rec::fnv64((const char*)&none, 8), key_of) == UINT32_MAX, "a statement no reading gave has no slot");
  }
  // a program with every kind of fact the run reads (names, the geometry, reversals, some of a concept, flats, denials)
  const std::string d = tmp("meaning-line-");
  OK(open(d), err());
  const std::string text =
      "A beagle is a hunting dog. Dogs are mammals. A dog is a pet. Mammals are animals. Dogs eat meat. Pets do not eat meat.\n"
      "A collie is a herding dog. Lung cancer is a type of cancer. Smoking causes lung cancer. Cancer is a disease.\n"
      "Plants absorb water. Paris is a city. A beagle is a dog.\n"
      "A whale is not a fish. Blue whales eat krill. Krill is a crustacean. A shark is a fish. A whale is a mammal.\n"
      "Moby Dick is a whale. An orca is a whale. An orca is a fish. Cancer is not an infection.\n"
      "Adenocarcinoma is a type of lung cancer. Smoking does not cause cancer.\n"
      "Vaccines do not cause autism. MMR is a vaccine. Regressive autism is a type of autism. Thimerosal vaccines cause regressive autism.\n"
      "Antibiotics do not cure influenza. A macrolide is an antibiotic. Macrolides cure pneumonia. A tetracycline is an antibiotic.\n"
      "Ireland is not part of the United Kingdom. Wales is part of the United Kingdom. Belfast is part of Ireland. Lyon is located in France. Marie Curie was not born in France.\n"
      "Paris is not located in Germany. Munich is located in Germany.\n"
      "France borders Spain. Pierre Curie was the husband of Marie Curie. Marie Curie was not the wife of Pierre Curie. Pierre Curie was not the husband of Irene Curie. "
      "Eve Curie was the daughter of Marie Curie.\n";
  OK(!is_err(put("line", text)));
  sk::Program p;
  std::string why;
  OK(sk::read(exported(), p, why), why);
  // everything the run leaves, in order
  auto all_of = [](const sk::Program& x) {
    std::vector<std::string> o;
    for (size_t i = 0; i < x.facts.size(); i++) {
      const sk::PFact& f = x.facts[i];
      std::string v = std::to_string(i) + " " + sk::fact_text(x, f) + " key " + std::to_string(f.key) + " dist " + std::to_string(f.dist);
      if (i < x.stored) v += " placed " + std::to_string(x.placed[i]);
      else {
        v += " how " + std::to_string(f.how) + " rule " + std::to_string(f.rule) + " from " + std::to_string(f.from[0]) + " " + std::to_string(f.from[1]) + " via";
        for (uint32_t g : f.via) v += " " + std::to_string(g);
      }
      o.push_back(v);
    }
    for (auto& c : x.conflicts) o.push_back("conflict " + std::to_string(c.first) + " " + std::to_string(c.second));
    for (auto& f : x.flats) o.push_back("flat " + std::to_string(f.gate) + " " + std::to_string(f.side[0]) + " " + std::to_string(f.side[1]) + " " + std::to_string(f.meet));
    for (auto& r : x.rdens) o.push_back("denial " + std::to_string(r.gate) + " " + std::to_string(r.side[0]) + " " + std::to_string(r.side[1]));
    o.push_back("inner products " + std::to_string(x.tests) + " failed " + std::to_string(x.failed));
    o.push_back("lenses " + std::to_string(x.geo.lenses) + " " + std::to_string(x.geo.lens_cross) + " " + std::to_string(x.geo.lens_nest) + " " + std::to_string(x.geo.lens_miss) + " unplaced " +
                std::to_string(x.geo.unplaced) + " names " + std::to_string(x.ngeo.lenses) + " " + std::to_string(x.ngeo.unplaced));
    return o;
  };
  const std::vector<std::string> ran = all_of(p);
  size_t how[8] = {0, 0, 0, 0, 0, 0, 0, 0};
  for (size_t i = p.stored; i < p.facts.size(); i++) how[p.facts[i].how & 7]++;
  OK(how[sk::D_GEO] > 0 && how[sk::D_NAME] > 0 && how[sk::D_SOME] > 0 && how[sk::D_SOMEO] > 0 && how[sk::D_FLAT] > 0 && how[sk::D_RDEN] > 0 && how[sk::D_REV] > 0,
     "the text gives every kind of fact the run reads");
  OK(!p.conflicts.empty() && !p.flats.empty() && !p.rdens.empty(), "and conflicts, flats and denials");
  // one thread: every kernel on the caller, the two geometries at their joins
  {
    sk::Program q = p;
    q.facts.resize(q.stored);
    actor::inline_only() = true;
    sk::run_program(q);
    actor::inline_only() = false;
    OK(all_of(q) == ran, "one thread reads otherwise");
    OK(sk::disasm(q) == sk::disasm(p), "one thread: another program text");
  }
  // many threads, run again and again: the same every time
  for (int k = 0; k < 5; k++) {
    sk::Program q = p;
    q.facts.resize(q.stored);
    sk::run_program(q);
    OK(all_of(q) == ran, "run " + std::to_string(k) + " reads otherwise");
  }
  close();
}

TEST("spec: what some of a concept does is read off the least concepts a thing lies in (none of the others it lies in lies in that one for certain), which what the program holds decides, not which gates are stored: \"A wolf is a wild animal. A wolf is an animal. Wolves eat deer.\" gives some wild animal eats deer and not some animal eats deer (that follows from the name); stating that a wild animal is an animal, which makes the stated wolf in animal one the geometry already gives, changes nothing") {
  const std::string d = tmp("meaning-least-");
  OK(open(d), err());
  OK(!is_err(put("wolf", "A wolf is a wild animal. A wolf is an animal. Wolves eat deer.\n")));
  OK(!is_err(put("wolf", "A wolf is a wild animal. A wolf is an animal. Wolves eat deer.\nA wild animal is a kind of animal. An animal is a kind of organism.\n", "stated")));
  auto read_some = [&](const std::string& branch, std::string& all) {
    sk::Program p;
    std::string why;
    OK(sk::read(exported(branch), p, why), why);
    std::set<std::string> some;
    for (size_t i = 0; i < p.facts.size(); i++) {
      const std::string t = sk::fact_text(p, p.facts[i]);
      all += t + "; ";
      if (i >= p.stored && p.facts[i].how == sk::D_SOME) some.insert(t);
    }
    std::string o;
    for (auto& y : some) o += y + "; ";
    return o;
  };
  std::string fa, fb;
  const std::string a = read_some("", fa), b = read_some("stated", fb);
  // wolf lies in wild animal and in animal; every wild animal is an animal by its name, so the least concept is wild animal
  EQS(a, "claim (observed): some wild animal eats deer; ", fa);
  OK(fa.find("claim (observed): wild animal is_a animal") != std::string::npos, fa);
  // stated, "wild animal is_a animal" is a gate and "wolf is_a animal" is given by the geometry: the same least concept
  EQS(b, a, fb);
  OK(fb.find("claim (observed): wolf is_a animal") != std::string::npos && fb.find("claim (observed): wolf is_a organism") != std::string::npos, fb);
  printf("# least concepts: %s(the same with the containment stated)\n", a.c_str());
  close();
  rm(d);
}

TEST("spec: grammar is not meaning: the same facts in other words, voice, number, determiners and order give the same gates and the same facts read off them; no name carries a word class, each names one individual or a kind; no gate says how it was worded") {
  const std::string d = tmp("meaning-grammar-");
  OK(open(d), err());
  const std::string a = "A poodle is a type of dog.\nA dog is a type of mammal.\nMontmartre is located in Paris.\nParis is located in France.\n"
                        "Gustave Eiffel designed the Eiffel Tower.\nPlants absorb water.\nInsulin regulates blood sugar.\n";
  const std::string b = "Blood sugar is regulated by insulin.\nWater is absorbed by plants.\nThe Eiffel Tower was designed by Gustave Eiffel.\n"
                        "Paris is located in France.\nMontmartre is located in Paris.\nDogs are a kind of mammal.\nPoodles are dogs.\n";
  OK(!is_err(put("facts", a)));
  OK(!is_err(put("facts", b, "other")));
  struct M { std::set<std::string> facts; size_t classes = 0, names = 0, worded = 0; std::string bad; };
  auto meaning = [](const std::string& w) {
    M m;
    sk::Program p;
    std::string why;
    if (!sk::read(w, p, why)) { m.bad = why; return m; }
    for (size_t i = 0; i < p.facts.size(); i++) m.facts.insert(std::string(i < p.stored ? "" : "derived: ") + sk::fact_text(p, p.facts[i]));
    for (auto& c : p.conflicts) m.facts.insert("conflict: " + sk::render(p.names, p.facts[c.first].s));
    const uint8_t named = (uint8_t)(sk::T_ENTITY + sk::vocab_code("named"));
    // a name names one individual (an entity, or what the analyzer says it is: a place, a person, ...) or a kind of thing:
    // never a proper or a common noun
    for (size_t i = 0; i < p.names.size(); i++) { m.names++; m.classes += p.types[i] == named; }
    auto type_of = [&](const char* n) {
      size_t i = 0;
      while (i < p.names.size() && p.names[i] != n) i++;
      return i == p.names.size() ? std::string("(none)") : p.type_of((uint32_t)i);
    };
    for (const char* n : {"poodle", "dog", "mammal", "plant", "water", "insulin", "blood sugar"})
      if (type_of(n) != "kind") m.bad += std::string(n) + " is " + type_of(n) + "; ";
    for (const char* n : {"Paris", "France", "Montmartre", "Gustave Eiffel", "Eiffel Tower"})
      if (type_of(n) == "kind" || type_of(n) == "(none)") m.bad += std::string(n) + " is " + type_of(n) + "; ";
    const std::string dis = sk::disasm(p);
    for (size_t at = 0; (at = dis.find("\nGATE ", at)) != std::string::npos; at++) {
      const std::string line = dis.substr(at + 1, dis.find('\n', at + 1) - at - 1);
      for (const char* w : {" definite", " kind", " weak"}) if (line.find(w) != std::string::npos) m.worded++;
    }
    return m;
  };
  const M x = meaning(exported()), y = meaning(exported("other"));
  OK(x.bad.empty() && y.bad.empty(), x.bad + " | " + y.bad);
  std::string xs, ys;
  for (auto& f : x.facts) xs += f + "; ";
  for (auto& f : y.facts) ys += f + "; ";
  OK(x.facts == y.facts, xs + " || " + ys);
  OK(x.facts.count("derived: claim (observed): poodle is_a mammal") == 1, xs);  // "a type of" and "are" state one is_a: both chain
  OK(x.facts.count("derived: claim (observed): Montmartre located_in France") == 1, xs);
  EQN(x.classes + y.classes, 0);
  EQN(x.worded + y.worded, 0);
  printf("# grammar: %zu facts (stored and read off the geometry), the same from both wordings; %zu names, none with a word class\n", x.facts.size(), x.names);
  close();
  rm(d);
}

TEST("spec: a name names one individual or a kind of thing, never both; what is said of one particular thing the text does not name (\"the city\") is not said of the kind; a kind lies within a kind, an individual is one of its kind; a name asked for is the wire spelled exactly so (\"apple\" the kind, \"Apple\" the company), and spelled neither way the individual's") {
  const std::string d = tmp("meaning-kinds-");
  OK(open(d), err());
  OK(!is_err(put("kinds", "Mumbai is a city in India.\nA city is a settlement.\nThe city was an important trading centre.\n"
                          "Tim Cook leads Apple.\nAn apple is a fruit.\nA fruit is a kind of food.\n"
                          "The meeting was a perfect pandemonium.\n")));
  sk::Program p;
  std::string why;
  OK(sk::read(exported(), p, why), why);
  std::set<std::string> facts;
  for (size_t i = 0; i < p.facts.size(); i++) facts.insert(std::string(i < p.stored ? "" : "derived: ") + sk::fact_text(p, p.facts[i]));
  std::string fs;
  for (auto& f : facts) fs += f + "; ";
  // the kinds: a city within a settlement, an apple within a fruit within a food
  OK(facts.count("claim (observed): city is_a settlement") == 1 && facts.count("derived: claim (observed): apple is_a food") == 1, fs);
  // an individual is one of its kind: Mumbai is a settlement too, and nothing lies within Mumbai in KIND
  OK(facts.count("derived: claim (observed): Mumbai is_a settlement") == 1, fs);
  // Apple the company and an apple are two things: nothing said of the fruit is said of the company
  size_t apples = 0, apple_kind = 0;
  for (uint32_t i = 0; i < p.names.size(); i++)
    if (lower(p.names[i]) == "apple") { apples++; apple_kind += p.type_of(i) == "kind"; }
  EQN(apples, 2, fs);
  EQN(apple_kind, 1, fs);
  OK(fs.find("Apple is_a") == std::string::npos, fs);
  // one particular city, one particular meeting, which the text does not name: no fact of the kind
  OK(fs.find("trading centre") == std::string::npos && fs.find("pandemonium") == std::string::npos, fs);
  const J mu = ask("Mumbai");
  OK(S(mu, "type") != "kind", js(mu));
  // a name asked for is the wire spelled exactly so; spelled neither way, the individual's first, then the kind's
  const J ak = ask("apple"), aa = ask("Apple"), au = ask("APPLE");
  EQS(S(ak, "entity"), "apple", js(ak));
  EQS(S(ak, "type"), "kind", js(ak));
  OK(js(ak).find("apple is_a food") != std::string::npos, js(ak));
  EQS(S(aa, "entity"), "Apple", js(aa));
  OK(S(aa, "type") != "kind" && js(aa).find("Tim Cook") != std::string::npos && js(aa).find("is_a fruit") == std::string::npos, js(aa));
  EQS(S(au, "entity"), "Apple", js(au));
  const uint32_t wk = p.wire_of("apple"), wi = p.wire_of("Apple");
  OK(wk != wi && p.type_of(wk) == "kind" && p.type_of(wi) != "kind", fs);
  printf("# kinds: %zu facts; Apple and apple two wires; no fact of \"the city\" or \"the meeting\"\n", facts.size());
  close();
  rm(d);
}

TEST("spec: the reader's names are names: an owner's pronoun (\"ours\", \"theirs\") names nothing; a name is spelled without stray marks around it; a denial of a qualified kind (\"not a single disease\", \"not the same city\", \"not just a religion\", \"not a party to any treaties\", \"not a disease such as albinism\") denies no kind; \"are severing ties\" is no kind; a thing another name owns is no kind") {
  // the name spellings the analyzer gives, as they came out of FineWeb-Edu text, and what a name is spelled as
  const std::vector<std::pair<std::string, std::string>> spell = {
      {"France\xE2\x80\x99", "France"}, {"Japan,\xE2\x80\xA1", "Japan"}, {"Italy;\xE2\x80\xA6", "Italy"}, {"Spain\xE2\x80\x9D", "Spain"},
      {"Africa.()", "Africa"}, {"Australia(?)", "Australia"}, {"Mexico\\", "Mexico"}, {"\xC2\xB7 top medicine", "top medicine"},
      {"U.S.", "U.S."}, {"C++", "C++"}, {"Service (EU)", "Service (EU)"}, {"S\xC3\xA3o Paulo", "S\xC3\xA3o Paulo"}, {"US", "US"}, {"WHO", "WHO"},
      {"ours", ""}, {"Their wall", ""}, {"\xE2\x98\xBBshe", ""}, {"It", ""}};
  for (auto& x : spell) OK(sk::clean_name(x.first) == x.second, x.first + " -> " + sk::clean_name(x.first));
  const std::string d = tmp("meaning-reader-");
  OK(open(d), err());
  OK(!is_err(put("reader", "Ours is a dynamic world with a long story of change.\nParis is ours.\nParis is a city.\nTheirs is a burdensome yoke.\n"
                           "Leaders are severing ties with the old party.\nChristianity was not just a religion, it had become the custom of the land.\n"
                           "Buddhism is not a religion.\nPneumonia is not a single disease.\nChicago is not the same city it was 25 years ago.\n"
                           "Boxing is not a good sport.\nSanto Domingo is not entirely a tourist-friendly city.\nA whale is not a fish.\n"
                           "Louis Pasteur was born in Dole. Pasteur's father was a tanner.\n"
                           "Afghanistan is not a party to any bilateral treaties.\nAmerica was not a country for poets.\nWood was not a commodity that came easily.\n"
                           "Vitiligo is not a disease such as albinism.\nHinduism was not such a religion.\nSurgery is not used just as a last resort.\n"
                           "A tomato is not a vegetable but a fruit.\n")));
  sk::Program p;
  std::string why;
  OK(sk::read(exported(), p, why), why);
  std::string fs;
  for (size_t i = 0; i < p.facts.size(); i++) fs += std::string(i < p.stored ? "" : "derived: ") + sk::fact_text(p, p.facts[i]) + "; ";
  for (uint32_t i = 0; i < p.names.size(); i++) {
    if (!p.entity(i)) continue;  // the vocabulary's labels ("is_a", "observed") are not names
    const std::string lo = lower(p.names[i]);
    OK(lo != "our" && lo != "ours" && lo != "their" && lo != "theirs", p.names[i] + " | " + fs);
    OK(sk::clean_name(p.names[i]) == p.names[i], p.names[i]);
  }
  OK(fs.find("Paris is_a city") != std::string::npos && fs.find("world") == std::string::npos && fs.find("yoke") == std::string::npos, fs);
  OK(fs.find("Christianity is_a religion") != std::string::npos, fs);  // "not just a religion": more than one, so one
  OK(fs.find("Buddhism not is_a religion") != std::string::npos && fs.find("whale not is_a fish") != std::string::npos &&
     fs.find("tomato not is_a vegetable") != std::string::npos, fs);  // plain denials kept: the kind's name alone, the clause ends with it
  // the words after the noun narrow it ("a party to any treaties"), "such a religion" refers back, "just as" says one and more
  for (const char* z : {"Afghanistan", "America", "ood", "Vitiligo", "Hinduism", "urgery"}) OK(fs.find(std::string(z) + " not is_a") == std::string::npos, z + (" | " + fs));
  // no kind, denied or not, on a qualified denial (the analyzer keeps its own negated statement naming the subject, with no kind)
  for (const char* z : {"Pneumonia", "Chicago", "Boxing", "Santo Domingo"}) OK(fs.find(std::string(z) + " not is_a") == std::string::npos && fs.find(std::string(z) + " is_a") == std::string::npos, z + (" | " + fs));
  for (const char* z : {"severing", "tanner"}) OK(fs.find(z) == std::string::npos, z + (" | " + fs));
  OK(fs.find("Louis Pasteur born_in Dole") != std::string::npos, fs);
  printf("# reader: %zu facts, %zu names; no owner's pronoun, no qualified denial, no progressive kind\n", p.facts.size(), p.names.size());
  close();
  rm(d);
}

TEST("spec: the reader reads a list as the text states it: \"Ys such as A, B and C\", \"Ys, including A and B\" and \"A, B and other Ys\" say that each item is among the Ys (member_of, as \"Ys include X\" is read), a name and a kind alike: the list draws no sphere of Y around its items, so what the text says a Y is is not read of them, while it is still read of what the text says is a Y; a sentence's parts between \";\" are read one by one, but not inside a quotation, and a connective before a clause (\"However,\", \"For example,\") is stepped over; a plural is stemmed to its word (\"viruses\", \"gases\", \"tomatoes\"); no fact where a list names no kind's things: a slot (\"things\"), a standing toward someone (\"brothers\", \"rivals\", \"competitors\"), sizes said by adjectives, modifiers that end in the kind's own noun (\"colon, breast and ovarian cancers\"), a name cut short (\"Alta May Hulett\"), whose work (\"Hayes by Andrews\"), a word that says how (\"not very intuitive, and other proofs\"), an item inside another's phrase (\"ministers to the Seym, ambassadors and other officials\"), two words joined inside the last item (\"reed and papyrus wetlands\"); a bare name and its years after \";\" are no lifespan; \"identifies\" is no discovery and \"attends\" no study") {
  const std::string d = tmp("meaning-lists-");
  OK(open(d), err());
  OK(!is_err(put("lists",
                 // lists that say what each item is, or is among
                 "Crops such as maize, beans and sorghum are adversely affected.\n"
                 "Many Asian countries, including China, Japan and India, have a traditional diet.\n"
                 "The English also took hatchets, kettles and other utensils.\n"
                 "Trade unionists, including Agnes Nestor, achieved leadership roles.\n"
                 "Gases such as helium and neon are inert.\nViruses such as influenza spread quickly.\n"
                 "Some societies including the Nuer are flexible.\n"
                 "The casino features table games, including roulette, blackjack, and baccarat.\n"
                 "Painters such as Carl Larsson and Anders Zorn are well known.\n"
                 "Bed bugs feed on humans and other animals.\n"
                 "It should distribute weapons, clothing, food, and other materials.\n"
                 // what a kind is, said of the kind: read of what the text says is of the kind, not of what a list names among it
                 "A painter is an artist.\nA crop is a plant.\nA material is a substance.\nA mammal is an animal.\n"
                 // a sentence's parts, and a connective before a clause
                 "Franz Karl Achard (1753-1821) devised a method; Andreas Marggraf (1709-1782) discovered sugar in beet roots.\n"
                 "Whales are mammals; dolphins are mammals.\n"
                 "For example, \xE2\x80\x9C" "All dogs are mammals; therefore, all mammals are dogs.\xE2\x80\x9D\n"
                 "Moreover, the Colonial Congress used lotteries.\nHowever, bats are mammals.\n"
                 "For example, the Nile flows into the Mediterranean Sea.\nTomatoes contain potassium.\n"
                 // lists that name no kind's things, or not these things
                 "Cancers including colon, breast and ovarian cancers are common.\n"
                 "Activists, including Alta May Hulett, lobbied for the law.\n"
                 "He painted Hayes by Andrews, and other good portraits.\n"
                 "Things such as apples are sold at the market.\n"
                 "His brothers, including Mongke and Kubilai, were Christian.\n"
                 "Danish, Dutch and other European competitors arrived.\n"
                 "Potential rivals such as Sparta were watched.\n"
                 "The sizes of the prizes vary; sizes such as small and large are sold.\n"
                 "This proof is not very intuitive, and other proofs emerged.\n"
                 "Housing was found for ministers to the Seym, ambassadors and other foreign officials.\n"
                 "The site has landforms, including coral reefs, swamps, and extensive reed and papyrus wetlands.\n"
                 "A fruit such as an apple is sweet.\n"
                 // years of an office, a naming, a visit
                 "Several commanders served for long periods: Gregory Tarchaneiotes (998-1006); Basil Mesardonites (1010-1016).\n"
                 "Luke identifies Simon as a zealot.\nThe Colostomy Association attends open days.\n")));
  sk::Program p;
  std::string why;
  OK(sk::read(exported(), p, why), why);
  std::string fs = "; ", all = "; ";
  std::vector<std::string> stored;
  for (size_t i = 0; i < p.facts.size(); i++) {
    const std::string t = sk::fact_text(p, p.facts[i]);
    all += t + "; ";
    if (i < p.stored) { stored.push_back(t); fs += t + "; "; }
  }
  // a fact that names all of these (a year is written as the program writes dates)
  const auto says = [&](std::initializer_list<const char*> words) {
    for (auto& f : stored) {
      bool every = true;
      for (const char* w : words) every = every && f.find(w) != std::string::npos;
      if (every) return true;
    }
    return false;
  };
  // each item is among the Ys
  for (const char* f : {"China member_of country", "Japan member_of country", "India member_of country", "Agnes Nestor member_of unionist",
                        "Nuer member_of society", "Carl Larsson member_of painter", "Anders Zorn member_of painter", "maize member_of crop", "bean member_of crop", "sorghum member_of crop", "hatchet member_of utensil", "kettle member_of utensil",
                        "helium member_of gas", "neon member_of gas", "influenza member_of virus", "roulette member_of game", "blackjack member_of game",
                        "baccarat member_of game", "human member_of animal", "food member_of material", "ambassador member_of foreign official",
                        "coral reef member_of landform", "swamp member_of landform"})
    OK(fs.find(std::string(": ") + f + ";") != std::string::npos, f + (" | " + fs));
  // no item is thereby said to be a Y, and nothing a Y is said to be is read of it: Carl Larsson is among the painters spoken
  // of, maize among the crops, food among the materials
  for (const char* z : {"maize is_a", "bean is_a", "food is_a", "human is_a", "helium is_a", "kettle is_a", "roulette is_a", "China is_a", "Carl Larsson is_a",
                        "Anders Zorn is_a", "Agnes Nestor is_a", "Nuer is_a"})
    OK(all.find(z) == std::string::npos, z + (" | " + all));
  // what a kind is is still read of what the text says is of the kind: a whale, a mammal, is an animal
  OK(all.find(": whale is_a animal;") != std::string::npos && all.find(": dolphin is_a animal;") != std::string::npos, all);
  // the parts of a sentence, and clauses after a connective
  for (const char* f : {"whale is_a mammal", "dolphin is_a mammal", "bat is_a mammal", "Colonial Congress uses lottery", "Nile flows_into Mediterranean Sea",
                        "potassium part_of tomato", "Andreas Marggraf discovered sugar"})
    OK(fs.find(std::string(": ") + f + ";") != std::string::npos, f + (" | " + fs));
  OK(says({"Franz Karl Achard", "born", "1753"}) && says({"Franz Karl Achard", "died", "1821"}) && says({"Andreas Marggraf", "born", "1709"}) &&
     says({"Andreas Marggraf", "died", "1782"}), fs);
  // a quotation is not split: the fallacy it quotes is not read as a statement
  OK(all.find("mammal is_a dog") == std::string::npos, all);
  // nothing is said to be a Y, or among the Ys, by a list that names no kind's things (the analyzer's own statements still
  // name the entities it found: "Sparta", "Mongke, Kubilai")
  for (const char* z : {"colon", "breast", "ovarian", "Alta", "Alta May Hulett", "Hulett", "Andrews", "Hayes", "apple", "Mongke", "Kubilai", "Danish", "Dutch",
                        "Sparta", "small", "large", "intuitive", "Seym", "extensive reed", "reed", "minister"})
    OK(all.find(std::string(": ") + z + " is_a ") == std::string::npos && all.find(std::string(": ") + z + " member_of ") == std::string::npos, z + (" | " + all));
  for (const char* z : {"Luke discovered", "studied_at", "viruse", "gase", "tomatoe"}) OK(all.find(z) == std::string::npos, z + (" | " + all));
  // the years after a bare name in a later part are an office's: no lifespan
  OK(!says({"Basil Mesardonites", "born"}) && !says({"Basil Mesardonites", "died"}) && !says({"Gregory Tarchaneiotes", "born"}), fs);
  printf("# lists: %zu stored facts, %zu after the run; each item of a list is among the Ys, and nothing is read through a list\n",
         (size_t)p.stored, p.facts.size());
  close();
  rm(d);
}

TEST("spec: a figure of speech names no kind, so no chain runs through it: \"will be\", a stance word (\"essentially\", \"indeed\"), an ordinal (\"a second nature\"), a figure's mark (\"in microcosm\"), a sign (\"a metaphor\"), \"used as\" and \"serves as\", a thing named against another (\"an exception\"), and, of a kind, a grading word (\"the great school\") or what Y stands toward (\"a security for\", \"a weapon against\"); \"Twigs are used as toothbrushes\" is a role; a kind said with a qualifier before it (\"every other language\", \"Best disease\") is some of the kind; literal kinds stay") {
  const std::string d = tmp("meaning-figures-");
  OK(open(d), err());
  OK(!is_err(put("figures",
                 "A school, he argued, was a civilization in microcosm.\nA civilization will be a culture in the end.\n"
                 "Exceptions were mothers\xE2\x80\x99 use of food to control behavior.\nDiscipline is the most important good habit that one can possess.\n"
                 "Cities are essentially voids that are shaped by buildings.\nHabit is thus a second nature.\nTwigs are used as toothbrushes.\n"
                 "Every other language, however remote, is a corruption.\nProperty is a security for payment.\nSatire is a weapon against mediocrity.\n"
                 "War is the great school.\nAnimals serve as a metaphor for life.\nMaterials commonly used as dielectrics include glass.\n"
                 "Birds are an exception.\nBest disease is a maculopathy.\nExercise is a key component.\nFood is one of the greatest pleasures for humans.\n"
                 "Society is indeed a contract.\nEach plant will be a metaphor for the mind.\n"
                 "Mothers are also human beings.\nA poodle is a type of dog.\nDogs are animals.\nParis is a city.\nInsulin is a hormone.\n"
                 "Cancer is a disease for which there is no cure.\nWhales are classified as mammals.\nMumbai is the greatest city in India.\n"
                 "A treaty is an agreement between states.\nTriage is a system for classifying patients.\nGrains are the most important field crops.\n"
                 "Kimchi is one of the best probiotic foods.\nGoji berries are really valuable plants.\nMary Craft served as a delegate.\n"
                 "Cyprus is the third largest island in the Mediterranean.\n"
                 "We read of school, civilization, discipline, city, habit, twig, language, property, satire, war, animal, material, bird, disease, "
                 "exercise, food, society, plant, mother, poodle, dog, insulin, cancer, whale, treaty, triage, grain, kimchi and goji berry.\n")));
  sk::Program p;
  std::string why;
  OK(sk::read(exported(), p, why), why);
  std::string fs;
  for (size_t i = 0; i < p.facts.size(); i++) fs += std::string(i < p.stored ? "" : "derived: ") + sk::fact_text(p, p.facts[i]) + "; ";
  const std::string lf = lower(fs);
  // the figures: no kind of the subject, stored or derived
  for (const char* z : {"school is_a", "civilization is_a", "exception", "discipline is_a", "city is_a void", "habit is_a", "twig is_a",
                        "language is_a", "property is_a", "satire is_a", "war is_a", "animal is_a metaphor", "material is_a", "bird is_a",
                        "disease is_a maculopathy", "exercise is_a", "food is_a", "society is_a", "plant is_a", "metaphor", "paris is_a void"})
    OK(lf.find(z) == std::string::npos, z + (" | " + fs));
  // the literal kinds, and the chain through them
  for (const char* z : {"mother is_a human being", "dog is_a animal", "derived: claim (observed): poodle is_a animal", "paris is_a city", "insulin is_a hormone",
                        "cancer is_a disease", "whale is_a mammal", "mumbai is_a city", "treaty is_a agreement",
                        "triage is_a system", "grain is_a field crop", "kimchi is_a probiotic food", "goji berry is_a valuable plant",
                        "mary craft is_a delegate", "cyprus is_a island"})
    OK(lf.find(z) != std::string::npos, z + (" | " + fs));
  printf("# figures: %zu facts (%zu stored); no kind through a figure, the literal kinds kept\n", p.facts.size(), (size_t)p.stored);
  close();
  rm(d);
}

TEST("spec: a figure with no word that marks it names no kind: a genus that says what a thing is to something else, or what it is worth (\"a threat\", \"an ingredient\"), names none; a kind named as a mass (\"Art\", \"Disease\") is a kind only of a genus whose kinds are named so (\"a metal\", \"a disease\", \"a species\"), and a kind of countable things is no kind of a mass of the mind's or life's states (\"a life\"); a word that describes is no kind (\"a very hardy, deciduous bulb\"); literal kinds stay") {
  const std::string d = tmp("meaning-unmarked-");
  OK(open(d), err());
  OK(!is_err(put("unmarked",
                 "Art is a school that teaches you about materials.\nDisease is a trial: the trials one goes through.\n"
                 "A play, whether read at home or seen in the theatre, is a life lived in an evening.\nCulture is a skin between humanity and nature.\n"
                 "Society is an organism, not a machine.\nMalaria is a threat to children.\nFlour is an ingredient in bread.\n"
                 "Structure is an organization of parts.\nRisk is a probability of loss.\nAloe aristata is a very hardy, dwarf, stemless aloe.\n"
                 "Gold is a metal.\nProtein is a macromolecule.\nMalaria is a disease.\nAgriculture is the largest sector.\n"
                 "Bluefin tuna is a long-lived species.\nCapoeira is a martial art.\nApathy is a common symptom.\nA whale is a mammal.\n"
                 "Uracil is a pyrimidine.\nLondon is the largest city.\nWe visited London in May.\n"
                 "We read of art, disease, play, culture, society, malaria, flour, structure, risk, aloe, gold, protein, agriculture, tuna, "
                 "capoeira, apathy, whale and uracil.\n")));
  sk::Program p;
  std::string why;
  OK(sk::read(exported(), p, why), why);
  std::string fs;
  for (size_t i = 0; i < p.facts.size(); i++) fs += sk::fact_text(p, p.facts[i]) + "; ";
  const std::string lf = lower(fs);
  for (const char* z : {": art is_a", ": disease is_a", ": play is_a", ": culture is_a", ": society is_a", ": malaria is_a threat", ": flour is_a",
                        ": structure is_a", ": risk is_a", "hardy", ": aloe aristata is_a"})
    OK(lf.find(z) == std::string::npos, z + (" | " + fs));
  for (const char* z : {"gold is_a metal", "protein is_a macromolecule", "malaria is_a disease", "agriculture is_a sector",
                        "bluefin tuna is_a long-lived species", "capoeira is_a martial art", "apathy is_a symptom", "whale is_a mammal",
                        "uracil is_a pyrimidine", "london is_a city"})
    OK(lf.find(z) != std::string::npos, z + (" | " + fs));
  printf("# unmarked figures: %zu facts; no kind through a figure with no marker word, the literal kinds kept\n", p.facts.size());
  close();
  rm(d);
}

TEST("spec: what is said of some of a kind's things, or of a role they play, names no kind of the kind, so no chain runs through it: its things in the past (\"Participants were teachers\"), under a condition (\"if so determined\"), the plural said to be one thing (\"Jobs are a red herring\"), \"the new Y\", a role or a judgment (\"leaders\", \"customers\", \"consumers\"), a stage alone (\"Adults are tiny insects\"), \"practically every\", a graded example; a verb's phrase is no kind (\"summarized using\", \"are issued\", \"are aware teenagers change\"), nor a thing \"in itself\", nor a word in \"-less\"; a word that looks plural before a verb in the singular is one thing, as written (\"Mechanics is a science\"); literal kinds stay, in the past and with \"when\" too") {
  const std::string d = tmp("meaning-some-of-");
  OK(open(d), err());
  OK(!is_err(put("some of a kind",
                 "Participants were teachers recruited from local schools.\nA chemical is an eye irritant if so determined under the procedure.\n"
                 "Hormones are chemicals.\nCortisol is a hormone.\nAll variables were summarized using frequency distributions.\n"
                 "Companies are issued quotas.\nTeachers are aware teenagers change their minds.\nEach component is a complex system in itself.\n"
                 "Jobs are a red herring.\nExperts are the new high priests.\nTeachers are leaders.\nSoldiers are occasional customers.\n"
                 "Crops are voracious consumers.\nWheat is a crop.\nAdults are tiny insects with yellowish bodies.\n"
                 "Practically every town is a school district and may raise money by taxation.\nA prophet is an example of a good human being.\n"
                 "Anger is a healthy emotion when properly channeled.\nNectarines are a low-calorie fruit.\nA tithe was a political tax.\n"
                 "Cations are positively charged ions.\nMyoglobin is a protein present in muscle.\nEnzymes are proteins.\n"
                 "Liberal democracy is not simply a political system.\nA moth is an insect.\nMechanics is a science concerned with forces.\n"
                 "Scabies is a skin infection.\nChlorpyrifos is an insecticide.\nA sentence is a sequence-less, part-less unity.\n"
                 "We read of participant, chemical, hormone, cortisol, variable, company, teacher, component, job, expert, soldier, crop, wheat, "
                 "adult, town, prophet, anger, nectarine, tithe, cation, myoglobin, enzyme, democracy, moth, mechanics, scabies, chlorpyrifos and sentence.\n")));
  sk::Program p;
  std::string why;
  OK(sk::read(exported(), p, why), why);
  std::string fs;
  for (size_t i = 0; i < p.facts.size(); i++) fs += std::string(i < p.stored ? "" : "derived: ") + sk::fact_text(p, p.facts[i]) + "; ";
  const std::string lf = lower(fs);
  // said of some of the kind's things, or a role: no kind of the subject, stored or derived, and no chain through it
  for (const char* z : {"participant is_a", "eye irritant", "variable is_a", "company is_a", "teacher is_a", "component is_a", "job is_a",
                        "expert is_a", "soldier is_a", "consumer", "adult is_a", "town is_a", "prophet is_a", "wheat is_a voracious",
                        "mechanic is_a", "scaby", "chlorpyrifo is_a", "sentence is_a", "-less"})
    OK(lf.find(z) == std::string::npos, z + (" | " + fs));
  // the literal kinds, and the chain through them
  for (const char* z : {"hormone is_a chemical", "cortisol is_a hormone", "derived: claim (observed): cortisol is_a chemical", "wheat is_a crop",
                        "anger is_a healthy emotion", "nectarine is_a low-calorie fruit", "tithe is_a political tax", "cation is_a",
                        "myoglobin is_a protein", "enzyme is_a protein", "liberal democracy is_a political system", "moth is_a insect",
                        "mechanics is_a science", "scabies is_a skin infection", "chlorpyrifos is_a insecticide"})
    OK(lf.find(z) != std::string::npos, z + (" | " + fs));
  printf("# some of a kind: %zu facts (%zu stored); no kind through what is said of some of a kind's things, the literal kinds kept\n",
         p.facts.size(), (size_t)p.stored);
  close();
  rm(d);
}

TEST("store: meaning runs every way: an entity lies in every container it is stated in, along every path; each gate reads from both its ends; the same sentences in another order give the same program, and its gates in any order run to the same facts") {
  const std::string d = tmp("meaning-paths-");
  OK(open(d), err());
  const std::vector<std::string> lines = {"Montmartre is located in Paris.", "Paris is located in France.", "France is located in Europe.",
                                          "France is located in Western Europe.", "Marie Curie was born in Warsaw.", "Warsaw is located in Poland.",
                                          "Poland is located in Europe.", "Poland is located in Central Europe.", "A poodle is a type of dog.",
                                          "A dog is a type of mammal.", "A dog is a type of pet."};
  std::string text, back;
  for (auto& l : lines) text += l + "\n";
  for (size_t i = lines.size(); i-- > 0;) back += lines[i] + "\n";
  OK(!is_err(put("places", text)));
  const J in = info();
  EQN(D(in, "program.conformal_failed"), 0, js(in));
  auto names = [](const J& x) { std::string o; for (auto& e : x.a) o += "," + e.s; return o + ","; };
  auto derives = [](const J& x, const std::string& what) {  // a name the sentence starts with may be read lower case
    for (auto& f : at(x, "facts").a) if (at(f, "derived").t == 'b' && lower(S(f, "statement")).find(lower(what)) != std::string::npos) return true;
    return false;
  };
  // every path: France lies in Europe and in Western Europe, so Montmartre does too (and Paris)
  const J mo = ask("Montmartre");
  for (const char* z : {",Paris,", ",France,", ",Europe,", ",Western Europe,"}) OK(names(at(mo, "where")).find(z) != std::string::npos, z + js(at(mo, "where")));
  OK(derives(mo, "Montmartre located_in Western Europe") && derives(mo, "Montmartre located_in Europe"), js(mo));
  OK(derives(ask("Paris"), "Paris located_in Western Europe"), js(ask("Paris")));
  const J mc = ask("Marie Curie");
  OK(derives(mc, "Marie Curie born_in Poland") && derives(mc, "Marie Curie born_in Europe") && derives(mc, "Marie Curie born_in Central Europe"), js(mc));
  const J po = ask("poodle");
  OK(derives(po, "poodle is_a mammal") && derives(po, "poodle is_a pet"), js(po));
  // both ends: from a container, what lies in it
  OK(names(at(ask("Western Europe"), "holds.place")).find(",France,") != std::string::npos, js(ask("Western Europe")));
  OK(names(at(ask("Europe"), "holds.place")).find(",France,") != std::string::npos && names(at(ask("Europe"), "holds.place")).find(",Poland,") != std::string::npos, js(ask("Europe")));
  const std::string w = exported();
  // the same sentences in another order: the same program, byte for byte (nothing of where in the text, or in what order)
  OK(!is_err(put("places", back, "back")));
  const std::string wb = exported("back");
  OK(w == wb, "the program of the reversed text differs (" + std::to_string(w.size()) + " vs " + std::to_string(wb.size()) + " bytes)");
  // its gates in any order: the geometry, and every fact read off it, are the same
  sk::Program p;
  std::string why;
  OK(sk::read(w, p, why), why);
  auto facts = [](const sk::Program& q) {
    std::set<std::string> o;
    for (size_t i = q.stored; i < q.facts.size(); i++) o.insert(sk::render(q.names, q.facts[i].s));
    for (auto& c : q.conflicts) o.insert("conflict " + sk::render(q.names, q.facts[c.first].s));
    return o;
  };
  const std::set<std::string> want = facts(p);
  OK(want.size() >= 8, std::to_string(want.size()) + " facts read off the geometry");
  for (int k = 0; k < 3; k++) {
    sk::Program q = p;
    q.facts.resize(q.stored);
    if (k == 0) std::reverse(q.facts.begin(), q.facts.end());
    else if (k == 1) std::rotate(q.facts.begin(), q.facts.begin() + q.stored / 2, q.facts.end());
    else std::sort(q.facts.begin(), q.facts.end(), [](const sk::PFact& a, const sk::PFact& b) { return (a.key * 0x9E3779B97F4A7C15ull) < (b.key * 0x9E3779B97F4A7C15ull); });
    sk::run_program(q);
    OK(facts(q) == want, "order " + std::to_string(k) + ": " + std::to_string(facts(q).size()) + " facts vs " + std::to_string(want.size()));
    EQN(q.failed, 0);
  }
  printf("# every path: %zu gates, %.0f spheres, %.0f meet spheres, %.0f points, %zu facts read off the geometry, the same in 3 other orders\n", p.stored,
         D(in, "program.spheres"), D(in, "program.meet_spheres"), D(in, "program.points"), want.size());
  close();
  rm(d);
}

TEST("spec: concepts are spheres in conformal space: a sphere's radius is its scope (what it holds, not how deep it lies); concepts that share what they hold overlap, their meet spheres crossing in a lens around what they share; how concepts relate is read off how their spheres meet, by the inner product") {
  const std::string d = tmp("meaning-spheres-");
  OK(open(d), err());
  OK(!is_err(put("kinds", "A poodle is a type of dog.\nA dog is a type of mammal.\nA dog is a type of pet.\nA pet is a type of companion.\n"
                          "A mammal is a type of animal.\nA cat is a type of mammal.\nA goldfish is a type of pet.\n")));
  const J in = info();
  EQN(D(in, "program.conformal_failed"), 0, js(in));
  // one own sphere per concept; dog lies in mammal and in pet, which lie in neither: a lens of 3 meet spheres around dog, in
  // the sphere of the first of them (the names fix which): the first's, the other's and the one the other lies in (companion
  // or animal). Of its 3 pairs, 2 cross (the first's with each of the others) and 1 nests (the other in what it lies in)
  EQN(D(in, "program.spheres"), 8, js(in));
  EQN(D(in, "program.meet_spheres"), 3, js(in));
  EQN(D(in, "program.lenses.built"), 1, js(in));
  EQN(D(in, "program.lenses.cross"), 2, js(in));
  EQN(D(in, "program.lenses.nest"), 1, js(in));
  EQN(D(in, "program.lenses.miss"), 0, js(in));
  EQN(D(in, "program.lenses.nested"), 0, js(in));
  auto names = [](const J& x) { std::string o; for (auto& e : x.a) o += "," + e.s; return o + ","; };
  auto has = [](const std::string& list, const char* z) { return lower(list).find("," + std::string(z) + ",") != std::string::npos; };
  auto derives = [](const J& x, const std::string& what) {
    for (auto& f : at(x, "facts").a) if (at(f, "derived").t == 'b' && at(f, "some").t != 'b' && lower(S(f, "statement")).find(lower(what)) != std::string::npos) return true;
    return false;
  };
  auto some_of = [](const J& x, const std::string& what) {
    for (auto& f : at(x, "facts").a) if (at(f, "some").t == 'b' && lower(S(f, "statement")).find(lower(what)) != std::string::npos) return true;
    return false;
  };
  // radius by scope: what holds nothing has radius 2, wherever it lies (poodle three levels down, cat two, goldfish two); a
  // sphere that holds spheres has 3 times the radius of the largest; dog's lens (dog 6, its meet spheres 19, 25 and 19, scaled
  // by dog's radius) lies in a ball of radius 39 that takes dog's place, so the first of mammal and pet, which holds it, has
  // radius 117, and the other 6 (it holds cat or goldfish)
  const J po = ask("poodle"), dg = ask("dog"), ct = ask("cat"), gf = ask("goldfish"), mm = ask("mammal"), an = ask("animal"), pt = ask("pet");
  EQN(D(po, "radius.kind"), 2, js(po));
  EQN(D(ct, "radius.kind"), 2, js(ct));
  EQN(D(gf, "radius.kind"), 2, js(gf));
  EQN(D(dg, "radius.kind"), 6, js(dg));
  OK(D(an, "radius.kind") == 3 * D(mm, "radius.kind") && std::min(D(mm, "radius.kind"), D(pt, "radius.kind")) == 6 &&
         std::max(D(mm, "radius.kind"), D(pt, "radius.kind")) == 117,
     "animal holds mammal; one of mammal and pet holds dog's lens (39: 117), the other cat or goldfish (6): " + js(an) + js(mm) + js(pt));
  // what lies in what: every concept dog lies in, along every path, and nothing across
  for (const char* z : {",mammal,", ",animal,", ",pet,", ",companion,"}) OK(names(at(dg, "what")).find(z) != std::string::npos, z + js(at(dg, "what")));
  OK(derives(po, "poodle is_a pet") && derives(po, "poodle is_a companion") && derives(po, "poodle is_a animal") && derives(po, "poodle is_a mammal"), js(po));
  OK(derives(dg, "dog is_a companion") && derives(dg, "dog is_a animal") && derives(gf, "goldfish is_a companion") && derives(ct, "cat is_a animal"), js(dg) + js(gf) + js(ct));
  OK(!has(names(at(pt, "what")), "mammal") && !has(names(at(mm, "what")), "pet") && !has(names(at(ct, "what")), "pet") && !has(names(at(gf, "what")), "mammal"),
     "a meet sphere gives nothing of its own: " + js(pt) + js(mm) + js(ct) + js(gf));
  OK(!derives(pt, "pet is_a mammal") && !derives(mm, "mammal is_a pet") && !derives(ct, "cat is_a pet") && !derives(gf, "goldfish is_a mammal"), js(pt) + js(ct));
  // but what lies in both: where the meet spheres of mammal and pet cross around dog, some pets are mammals and some mammals pets
  OK(some_of(pt, "some pet is_a mammal") && some_of(mm, "some mammal is_a pet") && !some_of(pt, "some pet is_a companion") && !some_of(ct, "some cat"), js(pt) + js(mm));
  // both ends: pet holds dog (dog's own sphere lies in pet's meet sphere, or in pet's own)
  OK(has(names(at(pt, "holds.kind")), "dog") && has(names(at(mm, "holds.kind")), "dog") && has(names(at(mm, "holds.kind")), "cat"), js(pt) + js(mm));
  // overlapping scopes: pet and mammal share dog and neither lies in the other, so their meet spheres around dog cross (some
  // pets are mammals); a concept and one it lies in do not (pet and companion nest); cat and goldfish cross nothing
  OK(has(names(at(pt, "crosses.kind")), "mammal") && has(names(at(mm, "crosses.kind")), "pet"), js(pt) + js(mm));
  OK(has(names(at(pt, "crosses.kind")), "animal") || has(names(at(mm, "crosses.kind")), "companion"), js(pt) + js(mm));
  OK(!has(names(at(pt, "crosses.kind")), "dog") && !has(names(at(pt, "crosses.kind")), "companion") && !has(names(at(mm, "crosses.kind")), "animal"), js(pt) + js(mm));
  EQS(names(at(ct, "crosses.kind")), ",", js(ct));
  EQS(names(at(gf, "crosses.kind")), ",", js(gf));
  // the disassembly shows every sphere with the versor that placed it: dog's lens, each meet sphere moved from dog's center
  // along an axis of its own for each concept the lens gives that lies in it (the one the other lies in moved twice as far
  // along the other's axis as along its own: 12 and 6), the first container's along one more; dog's own sphere 2·39 from
  // its first container's center, which holds its lens (radius 6 of 117: 2/39)
  const std::string dis = out(store_disasm());
  std::string dog;
  for (size_t at = dis.find("\nWIRE e"); at != std::string::npos; at = dis.find("\nWIRE e", at + 1))
    if (dis.compare(dis.find(' ', at + 6) + 1, 5, "\"dog\"") == 0) dog = dis.substr(at + 7, dis.find(' ', at + 6) - at - 7);
  OK(!dog.empty(), dis.substr(0, 600));
  OK(re(dis, "\nMEET KIND s[0-9]+ e[0-9]+ radius 19 T\\(\\+12 e0\\)·D\\(19/6\\) around e" + dog + " by f[0-9]+\n"), dis);
  OK(re(dis, "\nMEET KIND s[0-9]+ e[0-9]+ radius 25 T\\(\\+12 e0 \\+6 e1\\)·D\\(25/6\\) around e" + dog + " by f[0-9]+\n"), dis);
  OK(re(dis, "\nMEET KIND s[0-9]+ e[0-9]+ radius 19 T\\(\\+12 e2\\)·D\\(19/6\\) around e" + dog + " by f[0-9]+\n"), dis);
  OK(re(dis, "\nSPHERE KIND s[0-9]+ e" + dog + " radius 6 in s[0-9]+ T\\([+-]78 e[0-9]+\\)·D\\(2/39\\) lens 39 by f[0-9]+\n"), dis);
  OK(re(dis, "\nGATE f[0-9]+ is_a e" + dog + " e[0-9]+  KIND meet sphere s[0-9]+ of e[0-9]+ around e" + dog + "; meet sphere s[0-9]+ of e[0-9]+ around e" + dog), dis);
  OK(re(dis, "\nGATE f[0-9]+ is_a e" + dog + " e[0-9]+  KIND meet sphere s[0-9]+ of e[0-9]+ around e" + dog + "; sphere s[0-9]+: T\\([+-]78 e[0-9]+\\)·D\\(2/39\\) in e[0-9]+'s sphere s[0-9]+, radius 6  \\| "), dis);
  // the gates in any order: the same spheres and the same facts
  sk::Program p;
  std::string why;
  OK(sk::read(exported(), p, why), why);
  auto facts = [](const sk::Program& q) { std::set<std::string> o; for (size_t i = q.stored; i < q.facts.size(); i++) o.insert(sk::render(q.names, q.facts[i].s)); return o; };
  const std::set<std::string> want = facts(p);
  sk::Program q = p;
  q.facts.resize(q.stored);
  std::reverse(q.facts.begin(), q.facts.end());
  sk::run_program(q);
  OK(facts(q) == want && q.geo.nodes[2].size() == p.geo.nodes[2].size(), std::to_string(facts(q).size()) + " vs " + std::to_string(want.size()));
  // dog's lens, tested here by the inner product: dog's own sphere lies in each meet sphere; two of concepts one of which lies
  // in the other nest, the smaller in the larger; the rest cross (κ strictly between −1 and 1)
  {
    uint32_t e = UINT32_MAX;
    for (uint32_t i = 0; i < p.names.size(); i++) if (p.names[i] == "dog") e = i;
    const sk::Geo& g = p.geo;
    const uint32_t o = g.own(sk::SP_KIND, e);
    OK(o != sk::Geo::NONE, "dog's own sphere");
    std::vector<uint32_t> lens;
    for (uint32_t x = g.nodes[sk::SP_KIND][o].parent; x != sk::Geo::NONE && g.nodes[sk::SP_KIND][x].meet; x = g.nodes[sk::SP_KIND][x].parent) lens.push_back(x);
    EQN(lens.size(), 3);
    sk::Geo::Vec ca, cb, cd;
    int64_t ra = 0, rb = 0, rd = 0;
    g.sphere(sk::SP_KIND, o, cd, rd);
    auto under = [&](const std::string& a, const std::string& b) { return (a == "pet" && b == "companion") || (a == "mammal" && b == "animal"); };
    size_t cross = 0, nest = 0;
    for (size_t i = 0; i < lens.size(); i++) {
      g.sphere(sk::SP_KIND, lens[i], ca, ra);
      OK(sk::Geo::within(cd, rd, ca, ra), "dog in its meet sphere of " + p.names[g.nodes[sk::SP_KIND][lens[i]].ent]);
      for (size_t j = i + 1; j < lens.size(); j++) {
        g.sphere(sk::SP_KIND, lens[j], cb, rb);
        const std::string a = p.names[g.nodes[sk::SP_KIND][lens[i]].ent], b = p.names[g.nodes[sk::SP_KIND][lens[j]].ent];
        const uint8_t k = sk::Geo::meet(ca, ra, cb, rb);
        if (under(a, b)) { OK(k == sk::Geo::M_IN, a + " in " + b + ": " + sk::kMeet[k]); nest++; }
        else if (under(b, a)) { OK(k == sk::Geo::M_HOLDS, b + " in " + a + ": " + sk::kMeet[k]); nest++; }
        else { OK(k == sk::Geo::M_CROSS, a + " and " + b + " cross: " + sk::kMeet[k]); cross++; }
      }
    }
    EQN(cross, 2);
    EQN(nest, 1);
  }
  printf("# spheres: %.0f own, %.0f meet in %.0f lens (%.0f pairs cross, %.0f nest), radii poodle %.0f dog %.0f mammal %.0f animal %.0f pet %.0f; pet crosses %s; %zu facts read off them\n",
         D(in, "program.spheres"), D(in, "program.meet_spheres"), D(in, "program.lenses.built"), D(in, "program.lenses.cross"), D(in, "program.lenses.nest"), D(po, "radius.kind"),
         D(dg, "radius.kind"), D(mm, "radius.kind"), D(an, "radius.kind"), D(pt, "radius.kind"), names(at(pt, "crosses.kind")).c_str(), want.size());
  close();
  rm(d);
}

TEST("store: run: the reasoner's read ops run on the knowledge expanded from the program (supersessions, conflicts, a what-if), each statement shown as its typed line; ops that change knowledge are refused; the program is left as it was") {
  const std::string d = tmp("meaning-run-");
  OK(open(d), err());
  OK(!is_err(put("arch", "Payment Gateway replaces Legacy Billing.\nLatency of Checkout Service is 250 ms.\n"
                         "Latency of Checkout Service must not exceed 300 ms.\n")));
  OK(!is_err(put("ops", "Latency of Checkout Service is 450 ms.\n")));
  const std::string before = exported();
  auto run = [](const std::string& op, const std::string& arg = "", const std::string& refs = "") {
    const char* p = store_run(op.c_str(), arg.c_str(), refs.c_str());
    return p ? std::string(p, (size_t)store_ret_len()) : "error: " + err();
  };
  const std::string su = run("supersessions");
  const J s = parse(su);
  bool replaced = false;
  for (auto& x : at(s, "supersedes").a) replaced = replaced || (S(x, "newer") == "Payment Gateway" && S(x, "older") == "Legacy Billing");
  OK(replaced, su);
  const std::string co = run("conflicts");
  OK(parse(co).t == 'a' && parse(co).a.size() >= 1, co);
  OK(co.find("claim (observed): Checkout Service; latency = 250 ms") != std::string::npos && co.find("latency = 450 ms") != std::string::npos, co);
  const std::string cf = run("counterfactual", "plan\tLatency of Checkout Service is 900 ms.");
  const J c = parse(cf);
  OK(at(c, "introduced").t == 'a' && at(c, "introduced").a.size() >= 1, cf);
  OK(cf.find("latency = 900 ms") != std::string::npos, "the what-if's statement is shown as its typed line: " + cf);
  const std::string rv = run("rule_violations");
  OK(D(parse(rv), "count") >= 1 && rv.find("latency <= 300 ms") != std::string::npos, rv);
  for (const std::string* a : {&su, &co, &cf, &rv}) OK(!re(*a, "#[0-9a-f]{16}"), "every statement is shown, none left as its key: " + *a);
  for (const char* w : {"ingest", "ingest_batch", "add", "alias", "fork", "merge", "reset", "demo"}) {
    OK(!store_run(w, "x", ""), w);
    OK(err().find("not an op a program is run with") != std::string::npos, err());
  }
  OK(exported() == before, "a run leaves the program as it was");
  close();
  rm(d);
}

TEST("store: the golden set on a meaning program: the demo sources streamed into a .synprog, written, read back and expanded, answer every case and check the text answers") {
  const J t = parse(reason_impl("golden", "")), g = parse(reason_impl("golden.store", ""));
  const std::string on = S(at(g, "summary"), "on");
  OK(re(on, "^a meaning program of the demo sources \\([0-9]+ bytes for [0-9]+ bytes of text, [0-9]+ facts\\)$"), on);
  EQN(D(g, "summary.cases"), D(t, "summary.cases"), js(at(g, "summary")));
  EQN(D(g, "summary.checks"), D(t, "summary.checks"), js(at(g, "summary")));
  std::string failed;
  for (auto& r : at(g, "results").a) if (D(r, "ok") != 1) failed += S(r, "id") + " ";
  EQN(D(g, "summary.passed"), D(g, "summary.cases"), "failed on the program: " + failed);
  EQN(D(g, "summary.checks_passed"), D(g, "summary.checks"), "failed on the program: " + failed);
}

TEST("store: a statement's long lists (70 numbers in one sentence, 70 standards) are kept to their caps: the program is written, read back and run") {
  const std::string d = tmp("meaning-lists-");
  OK(open(d), err());
  std::string nums, stds;
  for (int i = 0; i < 70; i++) nums += (i ? ", " : "") + std::to_string(i * 3 + 1);
  for (int i = 0; i < 70; i++) stds += (i ? ", " : "") + std::string("ISO ") + std::to_string(9000 + i);
  OK(!is_err(put("lists", "Service Alpha handled " + nums + " requests per second in Q3 2024.\nService Alpha complies with " + stds + ".\n"
                          "Service Alpha depends on Ledger DB.\n")), err());
  const J v = verify();
  OK(D(v, "ok") == 1, js(v));
  const J a = ask("Service Alpha");
  OK(D(a, "found") == 1 && D(a, "facts_total") >= 2, js(a));
  const std::string w = exported();
  sk::Program p;
  std::string why;
  OK(sk::read(w, p, why), why);
  for (auto& f : p.facts) { OK(f.s.nums.size() <= sk::kMaxNums && f.s.stds.size() <= sk::kMaxList, sk::render(p.names, f.s)); }
  OK(re(out(store_disasm()), "CIRCUIT f[0-9]+"), "disasm");
  close();
  rm(d);
}

TEST("store: no reference to the source: a reader that has the text finds each stored gate's words by reading the text again and matching the gate's identity; the program keeps no offset, line or SHA-1, and there is no locate") {
  const std::string d = tmp("meaning-words-");
  OK(open(d), err());
  std::vector<std::pair<std::string, std::string>> ds;
  for (auto& f : read_fineweb_large()) ds.push_back({f.second, f.first});
  if (ds.empty()) ds.assign(DOCS().begin(), DOCS().end());
  std::string text;
  for (auto& x : ds) text += x.second;
  OK(!is_err(put("src", text, "", 65536)));
  sk::Program p;
  std::string why;
  OK(sk::read(exported(), p, why), why);
  EQN(cli_({"--repo", d, "locate", "0", "x"}).rc, 2, "locate is gone");
  close();
  // the same readers over the same text: each statement's words by its identity
  std::unordered_map<uint64_t, std::string> words;
  stream::Options o;
  if (p.t.part_size) o.max_segment = (size_t)p.t.part_size;
  stream::Ingest in(o, [&](const stream::Part& x) { sk::words_by_identity(x, words); });
  in.begin("src"); in.feed(text); in.end(""); in.finish();
  size_t found = 0, checked = 0;
  for (size_t f = 0; f < p.stored; f++) found += words.count(p.facts[f].key);
  EQN(found, p.stored, "stored gates read again from the text by their identity");
  for (size_t f = 0; f < p.stored && checked < 6; f += std::max<size_t>(1, p.stored / 6)) {
    auto it = words.find(p.facts[f].key);
    if (it == words.end()) continue;
    const std::string span = it->second;
    bool names = false;
    const J fj = parse(sk::fact_json(p, p.facts[f]));
    for (auto& e : at(fj, "entities").a) {
      std::string first = lower(e.s);
      if (first.find(' ') != std::string::npos) first = first.substr(0, first.find(' '));
      names = names || lower(span).find(first) != std::string::npos || lower(span).find(first.substr(0, std::max<size_t>(3, first.size() * 2 / 3))) != std::string::npos;
    }
    OK(names, "the words name the gate's entity: " + span.substr(0, 160) + " / " + sk::render(p.names, p.facts[f].s));
    checked++;
  }
  OK(checked > 0);
  printf("# words by identity: %zu of %zu stored gates read again from %zu bytes of text\n", found, p.stored, text.size());
  rm(d);
}

TEST("store: tampering: any changed byte of a stored program is found; a signed program names its signer, trusted only by its key") {
  const std::string d = tmp("meaning-tamper-");
  OK(open(d), err());
  const J k = parse(out(store_keygen()));
  OK(store_sign_with(S(k, "seed").c_str()) == 0, err());
  OK(!is_err(put("a", DOCS()[docs::A()].second)));
  const std::string path = d + "/main.synprog", w = read_file(path);
  J v = verify();
  OK(D(v, "ok") == 1, js(v));
  EQS(S(v, "trust"), "trusted");
  EQS(S(v, "signer"), S(k, "public"));
  store_sign_with("");  // another writer: untrusted until its key is named
  EQS(S(verify(), "trust"), "untrusted");
  OK(store_trust(S(k, "public").c_str()) == 0, err());
  EQS(S(verify(), "trust"), "trusted");
  store_trust("");
  size_t found = 0;  // every byte, flipped
  for (size_t i = 0; i < w.size(); i++) {
    std::string t = w;
    t[i] ^= 0x01;
    write_file(path, t);
    found += D(verify(), "ok") == 0;
  }
  EQN(found, w.size(), "changed bytes found");
  write_file(path, w);
  OK(D(verify(), "ok") == 1);
  close();
  rm(d);
}

TEST("store: branches are files: a branch is a copy; puts on it leave main alone; merge adds only what the branch read since its fork, never the same text twice; delete removes it") {
  const std::string d = tmp("meaning-branch-");
  OK(open(d), err());
  OK(!is_err(put("a", DOCS()[docs::A()].second)));
  const double main0 = D(info(), "program.text_bytes");
  OK(!is_err(js_or_err(store_branch_create("trial", ""))), err());
  EQS(join(entries(d), " "), ".fork main.synprog trial.synprog");
  const std::string extra = "Policy X supersedes Policy Y. Service Gamma depends on Service Alpha.";
  OK(!is_err(put("b", extra, "trial")));
  EQN(D(info(), "program.text_bytes"), main0, "main is left alone");
  EQN(D(info("trial"), "program.text_bytes"), main0 + extra.size());
  J m = js_or_err(store_merge("trial"));
  OK(!is_err(m), js(m));
  OK(D(m, "since_fork") == 1, js(m));
  EQN(D(m, "program.text_bytes"), main0 + extra.size(), "the shared text counted once");
  OK(D(ask("Service Gamma"), "found") == 1);
  m = js_or_err(store_merge("trial"));
  EQN(D(m, "program.text_bytes"), main0 + extra.size(), "merging again adds nothing");
  const std::string more = "Service Delta uses Ledger DB.";
  OK(!is_err(put("c", more, "trial")));
  m = js_or_err(store_merge("trial"));
  EQN(D(m, "program.text_bytes"), main0 + extra.size() + more.size(), js(m));
  const J bs = parse(out(store_branches()));
  EQN(bs.a.size(), 2);
  EQS(S(bs.a[0], "name"), "main");
  OK(store_branch_delete("trial") == 0, err());
  EQS(join(entries(d), " "), ".fork main.synprog");
  OK(entries(d + "/.fork").empty());
  OK(store_branch_delete("main") < 0);
  OK(store_use("../x") < 0 && store_use("a/b") < 0);
  store_use("");
  OK(is_err(js_or_err(store_branch_create("trial2", "nope"))));
  close();
  rm(d);
}

TEST("store: programs in and out: export is the stored file; an empty branch takes an import as it came (signature too); the same again adds nothing; another merges; damaged or foreign bytes change nothing") {
  const std::string a = tmp("meaning-out-"), b = tmp("meaning-in-");
  OK(open(a), err());
  const J k = parse(out(store_keygen()));
  store_sign_with(S(k, "seed").c_str());
  OK(!is_err(put("a", DOCS()[docs::A()].second)));
  store_sign_with("");
  const std::string w = exported();
  EQS(w, read_file(a + "/main.synprog"));
  OK(!is_err(put("b", DOCS()[docs::A() + 2].second, "other")));
  const std::string w2 = exported("other");
  close();
  OK(open(b), err());
  J r = import_(w);
  OK(!is_err(r), js(r));
  OK(D(r, "merged") == 0, js(r));
  EQS(read_file(b + "/main.synprog"), w, "kept as it came");
  OK(store_trust(S(k, "public").c_str()) == 0);
  EQS(S(verify(), "trust"), "trusted");
  store_trust("");
  r = import_(w);
  OK(D(r, "unchanged") == 1, js(r));
  EQS(read_file(b + "/main.synprog"), w, "the same program again adds nothing");
  r = import_(w2);
  OK(D(r, "merged") == 1, js(r));
  EQN(D(r, "program.text_bytes"), DOCS()[docs::A()].second.size() + DOCS()[docs::A() + 2].second.size());
  const std::string now = read_file(b + "/main.synprog");
  for (const std::string& bad : {std::string("not a program"), w.substr(0, w.size() / 2), std::string("SYNP\x07\x03", 6) + w.substr(6)}) {
    OK(is_err(import_(bad)), "refused: " + bad.substr(0, 12));
    EQS(read_file(b + "/main.synprog"), now, "a refused import changes nothing");
  }
  const J insp = syn_read("inspect", w);  // read without storing
  EQN(D(insp, "text_bytes"), DOCS()[docs::A()].second.size());
  EQN(D(syn_read("verify", w), "ok"), 1);
  std::string t = w;
  t[t.size() / 2] ^= 4;
  EQN(D(syn_read("verify", t), "ok"), 0);
  close();
  rm(a); rm(b);
}

TEST("store: a directory holding a store of an earlier version (a git repository, or a program of an earlier format) is reported, not read") {
  const std::string d = tmp("meaning-old-");
  OK(mkdir((d + "/.git").c_str(), 0755) == 0);
  OK(open(d), err());
  const J i = info();
  OK(D(i, "old_store") == 1 && D(i, "exists") == 0, js(i));
  OK(is_err(ask("x")));
  close();
  rm(d);
  const std::string e = tmp("meaning-old8-");  // main's program written in format 8: its header names that format
  OK(open(e), err());
  OK(!is_err(put("a", "Service Alpha depends on Service Beta.\n")));
  close();
  std::string w = read_file(e + "/main.synprog");
  OK(w.size() > 5 && (unsigned char)w[4] == sk::kVersion, "format byte");
  w[4] = (char)(sk::kVersion - 1);
  write_file(e + "/main.synprog", w);
  OK(open(e), err());
  const J o = info();
  OK(D(o, "old_store") == 1 && D(o, "exists") == 0, js(o));
  OK(is_err(ask("Service Alpha")), "a program of an earlier format is not read");
  close();
  rm(e);
}

TEST("store: long FineWeb-Edu documents: streamed part by part into one program within its budget; reopened, the store reads the program it wrote") {
  const std::string d = tmp("meaning-long-");
  OK(open(d), err());
  std::vector<std::pair<std::string, std::string>> ds;
  for (auto& f : read_fineweb_large()) ds.push_back({f.second, f.first});
  for (auto& f : read_fineweb()) ds.push_back({f.second, f.first});
  if (ds.empty()) ds.assign(DOCS().begin(), DOCS().end());
  uint64_t bytes = 0;
  for (auto& x : ds) bytes += x.second.size();
  const J r = ingest(ds, "{\"max_segment\":16384}");
  OK(!is_err(r), js(r));
  EQN(D(r, "bytes"), bytes);
  OK(D(r, "parts") >= ds.size(), js(r));
  OK(D(r, "program.bytes") <= std::max<double>(4096, bytes / 1000.0), js(r));
  const std::string digest = S(r, "program.digest");
  close();
  OK(open(d), err());
  EQS(S(info(), "program.digest"), digest);
  OK(D(verify(), "ok") == 1);
  printf("# long: %zu documents, %llu B of text in %.0f parts -> %.0f B of program, %.0f facts\n", ds.size(), (unsigned long long)bytes, D(r, "parts"),
         D(r, "program.bytes"), D(r, "program.facts"));
  close();
  rm(d);
}

// =============================================================================================================== meaning-cli

TEST("store: meaning-cli: put, ingest (a file and datasets-server answers), info, verify, ask, path, impact, findings, run, entities, disasm, export, import, branches, merge, keygen, --key, --trust") {
  const std::string d = tmp("meaning-cli-"), e = tmp("meaning-cli-e-"), f = d + "-a.txt", rows = d + "-rows.json", key = d + "-k.key", prog = d + "-p.synprog";
  write_file(f, DOCS()[docs::A()].second);
  Cli c = cli_({"--repo", d, "put", "a", f});
  EQN(c.rc, 0, c.err);
  EQN(D(parse(c.out), "bytes"), DOCS()[docs::A()].second.size());
  c = cli_({"--repo", d, "put", "b"}, DOCS()[docs::A() + 2].second);  // stdin
  EQN(c.rc, 0, c.err);
  write_file(rows, "{\"rows\":[{\"row_idx\":0,\"row\":{\"text\":\"Service Alpha depends on Service Beta.\",\"id\":\"x\"}},{\"row_idx\":1,\"row\":{\"text\":\"Ledger DB uses Postgres.\",\"id\":\"y\"}}]}");
  c = cli_({"--repo", d, "ingest", "--rows", rows});
  EQN(c.rc, 0, c.err);
  const J r = parse(c.out);
  EQN(D(r, "documents"), 2, c.out);
  EQN(D(r, "answers"), 1, c.out);
  c = cli_({"--repo", d, "info"});
  EQN(c.rc, 0, c.err);
  EQN(D(parse(c.out), "program.documents"), 4, c.out);
  EQN(cli_({"--repo", d, "verify"}).rc, 0);
  c = cli_({"--repo", d, "ask", "Service Alpha", "--limit", "5"});
  EQN(c.rc, 0, c.err);
  OK(D(parse(c.out), "found") == 1, c.out);
  EQN(cli_({"--repo", d, "path", "Service Alpha", "Service Beta"}).rc, 0);
  EQN(cli_({"--repo", d, "impact", "Service Beta"}).rc, 0);
  EQN(cli_({"--repo", d, "findings"}).rc, 0);
  c = cli_({"--repo", d, "run", "supersessions"});
  EQN(c.rc, 0, c.err);
  OK(parse(c.out).t == 'o', c.out);
  c = cli_({"--repo", d, "run", "counterfactual", "h", "Service Alpha no longer depends on Service Beta.", "--ref", "a"});
  EQN(c.rc, 0, c.err);
  OK(parse(c.out).t == 'o', c.out);
  EQN(cli_({"--repo", d, "run", "ingest", "x"}).rc, 1, "an op that changes knowledge is refused");
  c = cli_({"--repo", d, "entities", "3"});
  EQN(c.rc, 0, c.err);
  OK(at(parse(c.out), "entities").a.size() <= 3, c.out);
  c = cli_({"--repo", d, "disasm"});
  OK(starts(c.out, "; synaptic-sketch"), c.out.substr(0, 100));
  c = cli_({"--repo", d, "export", prog});
  EQN(c.rc, 0, c.err);
  EQS(read_file(prog), read_file(d + "/main.synprog"));
  c = cli_({"--repo", e, "import", prog});
  EQN(c.rc, 0, c.err);
  EQS(read_file(e + "/main.synprog"), read_file(prog));
  EQN(cli_({"--repo", d, "branch", "t"}).rc, 0);
  EQN(cli_({"--repo", d, "--branch", "t", "put", "c"}, "Service Gamma depends on Ledger DB.").rc, 0);
  c = cli_({"--repo", d, "merge", "t"});
  EQN(c.rc, 0, c.err);
  OK(D(parse(c.out), "since_fork") == 1, c.out);
  c = cli_({"--repo", d, "branches"});
  EQN(parse(c.out).a.size(), 2, c.out);
  EQN(cli_({"--repo", d, "delete-branch", "t"}).rc, 0);
  c = cli_({"keygen", key});
  EQN(c.rc, 0, c.err);
  const std::string pub = S(parse(c.out), "public");
  EQN(cli_({"keygen", key}).rc, 1, "a key is never overwritten");
  EQN(cli_({"--repo", d, "--key", key, "put", "d"}, "Team Alpha owns Service Alpha.").rc, 0);
  EQS(S(parse(cli_({"--repo", d, "verify"}).out), "trust"), "untrusted");
  EQS(S(parse(cli_({"--repo", d, "--trust", pub, "verify"}).out), "trust"), "trusted");
  EQS(S(parse(cli_({"--repo", d, "--key", key, "info"}).out), "trust"), "trusted");
  for (const char* gone : {"get", "list", "log", "migrate", "chain", "whatif", "window", "locate"}) EQN(cli_({"--repo", d, gone, "x"}).rc, 2, gone);
  EQN(cli_({"--repo", d, "frobnicate"}).rc, 2);
  EQN(cli_({"--repo", d, "--branch", "nope", "ask", "x"}).rc, 1);
  EQN(cli_({"help"}).rc, 0);
  std::vector<std::string> fs;  // the store directory holds programs only
  files_under(d, "", fs);
  for (auto& x : fs) OK(re(x, "^(\\.fork/)?[A-Za-z0-9_.-]+\\.synprog$"), x);
  std::string readme;  // the README states the same release and formats (the suite runs from the repository root)
  OK(cli::read_file("README.md", readme), "README.md");
  OK(readme.find(std::string("**Version ") + kReleaseVersion + "** (analyzer " + kAnalyzerVersion + ", record schema " + kSchemaVersion + ", meaning program format " + std::to_string(sk::kVersion) + ")") != std::string::npos,
     "README.md does not state version " + std::string(kReleaseVersion));
  EQS(cli_({"--version"}).out, std::string("meaning-cli ") + kReleaseVersion + " (analyzer " + kAnalyzerVersion + ", schema " + kSchemaVersion + ", synprog " + std::to_string(sk::kVersion) + ")\n");
  rm(d); rm(e); rm(f); rm(rows); rm(key); rm(prog);
}

TEST("store: meaning-cli sketch: build, show, verify and merge on program files, no store (no locate: a program holds no place in the text)") {
  const std::string d = tmp("meaning-sk-"), f = d + "/a.txt", p = d + "/a.synprog", q = d + "/b.synprog", m = d + "/m.synprog";
  write_file(f, all_text());
  Cli c = cli_({"sketch", "build", "--out", p, f});
  EQN(c.rc, 0, c.err);
  EQN(D(parse(c.out), "program.text_bytes"), all_text().size(), c.out);
  EQN(cli_({"sketch", "verify", p}).rc, 0);
  EQN(D(parse(cli_({"sketch", "show", p}).out), "documents"), 1);
  c = cli_({"sketch", "build", "--from", p, "--out", q, f});
  EQN(c.rc, 0, c.err);
  EQN(D(parse(c.out), "program.text_bytes"), 2 * all_text().size(), "--from continues the program");
  c = cli_({"sketch", "merge", m, p, q});
  EQN(c.rc, 0, c.err);
  EQN(D(parse(c.out), "text_bytes"), 3 * all_text().size());
  EQN(cli_({"sketch", "locate", p, "0", f}).rc, 2, "sketch locate is gone");
  EQN(cli_({"sketch", "verify", d + "/none"}).rc, 1);
  rm(d);
}

TEST("store: meaning-cli reason, syn schema and syn lsp run on the --doc sources' knowledge, in memory: nothing is stored") {
  const std::string d = tmp("meaning-session-"), repo = d + "/store", a = d + "/a.txt";
  write_file(a, "Service Alpha depends on Ledger DB. Ledger DB depends on Postgres. Latency of Checkout Service must not exceed 300 ms.");
  Cli c = cli_({"--repo", repo, "--doc", a, "reason", "stats"});
  EQN(c.rc, 0, c.err);
  OK(D(parse(c.out), "facts") > 0, c.out);
  c = cli_({"--repo", repo, "--doc", a, "reason", "ask", "What depends on Ledger DB?"});
  EQN(c.rc, 0, c.err);
  OK(c.out.find("Service Alpha") != std::string::npos, c.out);
  c = cli_({"--repo", repo, "--doc", a, "syn", "schema"});
  EQN(c.rc, 0, c.err);
  struct stat st;
  OK(stat(repo.c_str(), &st) != 0, "the session commands made no store");
  EQN(cli_({"--doc", d + "/none.txt", "reason", "stats"}).rc, 1);
  const std::string init = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}";
  const std::string shut = "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"shutdown\"}", bye = "{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}";
  std::istream* saved_in = cli::lsp_in;
  cli::lsp_in = nullptr;  // the session as one input
  c = cli_({"--doc", a, "syn", "lsp"}, cli::lsp::frame(init) + cli::lsp::frame(shut) + cli::lsp::frame(bye));
  cli::lsp_in = saved_in;
  EQN(c.rc, 0, c.err);
  OK(c.out.find("\"capabilities\"") != std::string::npos, c.out.substr(0, 300));
  rm(d);
}

TEST("store: the QPU's findings in the session cite the circuits of main's program: the circuit on the statement's entities, polarity, modality and bound, read from a part whose SHA-1 the program keeps; a side that names no entity is reported as not held; at its budget, a side the program left out says so") {
  const std::string d = tmp("meaning-cite-");
  OK(open(d), err());
  reason_impl("reset", "");
  // The demo's sources (their conflicts and rule breaks are findings), as versions of this session's own (v1, v2, ...: no
  // register of the demo's program is theirs), each put into the store too.
  std::vector<std::pair<std::string, std::string>> ds;
  int i = 0;
  for (auto& st : demo_ingest()) {
    OK(!is_err(put(st[1], st[4])));
    reason_impl(st[0], st[1] + "\tv" + std::to_string(++i) + "\t" + st[3] + "\t" + st[4]);
    ds.push_back({st[1], st[4]});
  }
  J r = parse(reason_impl("qpu.reason", "{\"citations\":6}"));
  OK(D(r, "provenance.cited") >= 6, js(at(r, "provenance")));
  // Every side is a circuit of main's program, but one that names no entity (the program holds facts about entities).
  EQN(D(r, "provenance.linked") + D(r, "provenance.no_entity"), D(r, "provenance.cited"), js(at(r, "provenance")));
  EQJ(at(r, "provenance.held_verified"), boolean(true), js(at(r, "provenance")));
  size_t circuits = 0;
  for (auto& c : at(r, "citations").a)
    for (auto& x : at(c, "cites").a) {
      if (at(x, "register").t == 'n') { OK(starts(S(x, "unheld"), "names no entity"), js(x)); continue; }
      EQS(S(x, "register.program"), "main", js(x));
      OK(re(S(x, "register.register_id"), "^[0-9a-f]{16}$") && re(S(x, "register.circuit"), "^f[0-9]+$"), js(x));
      OK(!has(x, "register.source_sha1") && !has(x, "register.line") && !has(x, "register.offset"), "the circuit cites no place in the text: " + js(x));
      EQJ(at(x, "register.verified"), boolean(true));
      circuits++;
    }
  OK(circuits >= 4, std::to_string(circuits));
  // main's program at its budget: far more facts than 4 KiB holds, each on an entity of its own. The program records that it
  // left gates out (complete: false); a side it does not hold says it may be one of those, and every circuit cited is still
  // verified.
  {
    const char* syl[] = {"ka", "lo", "mi", "nu", "re", "sa", "to", "vi", "ze", "po", "du", "fe"};
    std::string many;
    for (int k = 0; k < 3000; k++) {
      std::string nm;
      for (int v = k + 144; v; v /= 12) nm += syl[v % 12];
      nm[0] = (char)toupper((unsigned char)nm[0]);
      many += "The " + nm + " gateway handles " + std::to_string(100 + k) + " requests per second.\n";
    }
    OK(!is_err(put("many.md", many)));
    const J in = info();
    OK(at(in, "program.complete").t == 'b' && D(in, "program.complete") == 0 && D(in, "program.bytes") <= 4096, js(in));
    r = parse(reason_impl("qpu.reason", "{\"citations\":6}"));
    OK(D(r, "provenance.cited") >= 6, js(at(r, "provenance")));
    EQN(D(r, "provenance.verified"), D(r, "provenance.linked"), js(at(r, "provenance")));
    size_t left_out = 0;
    for (auto& c : at(r, "citations").a)
      for (auto& x : at(c, "cites").a) {
        if (at(x, "register").t == 'n') {
          OK(starts(S(x, "unheld"), "names no entity") || starts(S(x, "unheld"), "left out of main's program"), js(x));
          left_out += starts(S(x, "unheld"), "left out");
          continue;
        }
        EQS(S(x, "register.program"), "main", js(x));
        EQJ(at(x, "register.verified"), boolean(true));
      }
    printf("# cite at budget: %.0f B of program for %.0f B of text, %.0f gates; %.0f sides cited, %.0f circuits, %zu left out\n", D(in, "program.bytes"),
           D(in, "program.text_bytes"), D(in, "program.facts"), D(r, "provenance.cited"), D(r, "provenance.linked"), left_out);
  }
  close();
  // With no store open nothing cites a circuit (these versions are not the demo's: no register states them either).
  r = parse(reason_impl("qpu.reason", "{\"citations\":6}"));
  for (auto& c : at(r, "citations").a)
    for (auto& x : at(c, "cites").a) OK(!has(x, "register.program"), js(x));
  reason_impl("reset", "");
  rm(d);
}

TEST("store: meaning-cli synprog reads the store's programs and earlier program files: inspect, verify, demo") {
  const std::string d = tmp("meaning-sp-"), p = d + "/a.synprog";
  OK(open(d), err());
  OK(!is_err(put("a", DOCS()[docs::A()].second)));
  write_file(p, exported());
  close();
  Cli c = cli_({"synprog", "inspect", p});
  EQN(c.rc, 0, c.err);
  EQS(S(parse(c.out), "profile"), "synaptic-sketch");
  EQN(cli_({"synprog", "verify", p}).rc, 0);
  c = cli_({"synprog", "demo"});
  EQN(c.rc, 0, c.err.substr(0, std::min<size_t>(300, c.err.size())));
  rm(d);
}

}  // namespace store_test

int main(int argc, char** argv) { return check::main(argc, argv, "store"); }
