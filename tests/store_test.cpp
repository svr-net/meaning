// The git store suite: stream documents into the libgit2 store (src/store.cpp, called through its C API exactly as the wasm
// wrapper calls it), read them back, and cross-check every repository with the real `git` CLI. A branch holds one synaptic
// program and nothing else: the tests check that it is the program the compiler makes from the same versions, that no text
// reaches git, and that programs move between stores with the same commits. Uses the FineWeb-Edu documents in
// tests/data/fineweb-edu plus built-in ones (tests/docs.hpp), so it also runs offline. Native: make store-test.
#define MEANING_CLI_NO_MAIN
#include "../src/cli.cpp"
#include "check.hpp"
#include "docs.hpp"
#include <regex>
#include <cstdlib>

namespace store_test {
using namespace check;

// ---- the store API, as meaning.js wraps it ----
std::string err() { return store_error(); }
std::string out(const char* p) { return p ? std::string(p, (size_t)store_ret_len()) : "error: " + err(); }
bool opened = false;
void close() { if (opened) store_close(); opened = false; }
bool open(const std::string& path) { close(); opened = store_open(path.c_str()) == 0; return opened; }
// Selects a branch for one call ("" = HEAD), as store.on(name) does.
struct On { int rc; explicit On(const std::string& b) : rc(store_use(b.c_str())) {} ~On() { store_use(""); } };

// Puts a source in chunks of `chunk` bytes (0: one chunk); returns the version, "unchanged" or "error: <message>".
std::string put(const std::string& ref, const std::string& text, const std::string& branch = "", size_t chunk = 0) {
  On on(branch);
  if (on.rc < 0 || store_put_begin(ref.c_str()) < 0) return "error: " + err();
  const size_t step = chunk ? chunk : std::max<size_t>(text.size(), 1);
  for (size_t i = 0; i < text.size(); i += step)
    if (store_put_chunk(text.data() + i, (int)std::min(step, text.size() - i)) < 0) return "error: " + err();
  return out(store_put_end());
}
J get(const std::string& ref, const std::string& branch = "") { On on(branch); const char* p = store_get(ref.c_str()); return p ? parse(p) : J(); }
std::vector<J> list(const std::string& branch = "") {
  On on(branch);
  std::vector<J> v;
  if (store_list_begin() < 0) return v;
  for (const char* o; (o = store_next());) v.push_back(parse(o));
  return v;
}
struct Version { std::string commit; long time; };
std::vector<Version> log(const std::string& ref, const std::string& branch = "") {
  On on(branch);
  std::vector<Version> v;
  if (on.rc < 0 || store_log_begin(ref.c_str()) < 0) return v;
  for (const char* o; (o = store_next());) { std::string s = o; size_t sp = s.find(' '); v.push_back({s.substr(0, sp), atol(s.c_str() + sp + 1)}); }
  return v;
}
std::vector<std::string> commits(const std::vector<Version>& v) { std::vector<std::string> o; for (auto& x : v) o.push_back(x.commit); return o; }
J reason_load(const std::string& branch = "") { On on(branch); const char* p = store_reason_load(); return p ? parse(p) : J(); }
std::string branch(const std::string& name, const std::string& from = "") { return out(store_branch_create(name.c_str(), from.c_str())); }
std::string delete_branch(const std::string& name) { return store_branch_delete(name.c_str()) < 0 ? "error: " + err() : "ok"; }
J branches() { return parse(out(store_branches())); }
J whatif(const std::string& name) { const char* p = store_whatif(name.c_str()); return p ? parse(p) : J(); }
J merge(const std::string& name, bool force = false) { const char* p = store_merge(name.c_str(), force ? 1 : 0); return p ? parse(p) : J(); }
// The branch's program as the store exports it (spec: {"at": ...}); its .synprog bytes.
std::string syn_export(const std::string& spec = "{}", const std::string& branch = "") { On on(branch); const char* p = store_synprog_export(spec.c_str()); return p ? std::string(p) : "error: " + err(); }
std::string program_bytes(const std::string& env) { std::string w; rec::unb64(S(parse(env), "program"), w); return w; }
std::string program(const std::string& branch = "") { return program_bytes(syn_export("{}", branch)); }
// A read loads the compiled program's sources (syn::load_sources: only each segment's sources part inflated and decoded,
// nothing rebuilt or replayed): they must be exactly the registers a full replay leaves.
void same_sources(const std::string& wire, const std::string& what) {
  syn::State full, srcs;
  std::string why;
  OK(state_of(wire, full), what + ": " + store_error());
  OK(syn::load_sources(wire, srcs, why), what + ": " + why);
  size_t n = 0;
  bool same = true;
  for (auto it = full.lower_bound("4C\t"); it != full.end() && it->first.compare(0, 3, "4C\t") == 0; ++it, n++) {
    auto o = srcs.find(it->first);
    same = same && o != srcs.end() && o->second.ops == it->second.ops;
  }
  EQN(srcs.size(), n, what);
  OK(same, what + ": the sources a load reads are the registers a replay leaves");
}
void feed(const std::string& data) { store_import_begin(); store_put_chunk(data.data(), (int)data.size()); }
J import_(const std::string& data, const std::string& branch = "") {
  On on(branch);
  if (store_import_begin() < 0) return str("error: " + err());
  store_put_chunk(data.data(), (int)data.size());
  const char* p = store_import_end();
  return p ? parse(p) : str("error: " + err());
}
J syn_read(const std::string& op, const std::string& prog) {
  feed(prog);
  const char* p = store_synprog_read(op.c_str());
  return p ? parse(p) : str("error: " + err());
}
J migrate() { const char* p = store_migrate(); return p ? parse(p) : str("error: " + err()); }

// ---- the reasoner, as meaning.reason(op, ...args) calls it ----
J R(const std::string& op, std::initializer_list<std::string> args = {}) { return parse(reason_impl(op, join(std::vector<std::string>(args), "\t"))); }

// ---- the filesystem and the git CLI ----
std::string tmp(const char* name) {
  const char* base = getenv("TMPDIR");
  std::string t = std::string(base && *base ? base : "/tmp") + "/" + name + "XXXXXX";
  std::vector<char> b(t.begin(), t.end()); b.push_back(0);
  return mkdtemp(b.data()) ? std::string(b.data()) : t;
}
std::string shq(const std::string& s) { std::string o = "'"; for (char c : s) o += c == '\'' ? std::string("'\\''") : std::string(1, c); return o + "'"; }
void rm(const std::string& dir) { if (system(("rm -rf " + shq(dir)).c_str()) != 0) printf("  (could not remove %s)\n", dir.c_str()); }
void write_file(const std::string& path, const std::string& data) { FILE* f = fopen(path.c_str(), "wb"); if (f) { fwrite(data.data(), 1, data.size(), f); fclose(f); } }
// `env` git -C dir ...: its trimmed stdout; a failing command is a failed check.
std::string git_at(int line, const std::string& dir, std::initializer_list<std::string> args, const std::string& env = "") {
  std::string cmd = env + "git -C " + shq(dir) + " -c user.name=e2e -c user.email=e2e@localhost";
  for (auto& a : args) cmd += " " + shq(a);
  FILE* p = popen((cmd + " 2>&1").c_str(), "r");
  std::string o;
  if (p) { char b[65536]; size_t k; while ((k = fread(b, 1, sizeof b, p)) > 0) o.append(b, k); }
  const int status = p ? pclose(p) : -1;
  if (status != 0) fail(line, cmd + " exited " + std::to_string(status) + ": " + brief(o));
  size_t a = o.find_first_not_of(" \t\r\n"), z = o.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? "" : o.substr(a, z - a + 1);
}
#define GIT(dir, ...) git_at(__LINE__, dir, {__VA_ARGS__})
std::vector<std::string> lines(const std::string& s) { std::vector<std::string> v; size_t a = 0; for (size_t b; (b = s.find('\n', a)) != std::string::npos; a = b + 1) v.push_back(s.substr(a, b - a)); v.push_back(s.substr(a)); return v; }
std::vector<std::string> nonempty(const std::string& s) { std::vector<std::string> o; for (auto& l : lines(s)) if (!l.empty()) o.push_back(l); return o; }
bool is_id(const std::string& s) { if (s.size() != 40) return false; for (char c : s) if (!isxdigit((unsigned char)c) || isupper((unsigned char)c)) return false; return true; }
bool re(const std::string& s, const char* pat) { return std::regex_search(s, std::regex(pat, std::regex::ECMAScript)); }
std::vector<std::string> refs_of(const std::vector<J>& v) { std::vector<std::string> o; for (auto& r : v) o.push_back(S(r, "ref")); return o; }
std::vector<std::string> sorted(std::vector<std::string> v) { std::sort(v.begin(), v.end()); return v; }
std::string analyzer() { return S(parse(analyze_impl("x", "")), "source.analyzer"); }
std::string edge3(const J& e) { return S(e, "subject") + " " + S(e, "predicate") + " " + S(e, "object"); }
// The version a git commit's message names.
std::string version_in(const std::string& dir, const std::string& rev) {
  const std::string m = GIT(dir, "log", "-1", "--format=%B", rev);
  const size_t p = m.find("version: ");
  return p == std::string::npos ? "" : m.substr(p + 9, 40);
}
// Every object in a repository's database, as git reads it (decompressed).
std::string all_objects(const std::string& dir) { return GIT(dir, "cat-file", "--batch-all-objects", "--batch"); }

// One repository the first tests share, as e2e.mjs did.
const std::string& repo() { static const std::string r = tmp("meaning-e2e-"); return r; }
const docs::Docs& DOCS() { return docs::all(); }
std::string revised() { return DOCS()[docs::A()].second + " Policy X supersedes Policy Y."; }
size_t statements_of(const std::string& record) { const J r = parse(record); return at(r, "claims").a.size() + at(r, "decisions").a.size() + at(r, "caveats").a.size(); }

TEST("store: put every document, then identical re-put is unchanged") {
  printf("# store: %zu documents (%zu fineweb-edu)\n", DOCS().size(), DOCS().size() - 7);
  OK(open(repo()), err());
  for (auto& d : DOCS()) OK(is_id(put(d.first, d.second)), d.first);
  for (auto& d : DOCS()) EQS(put(d.first, d.second), "unchanged", d.first);
}
TEST("store: chunked put (split multi-byte chars) equals one put") {
  const std::string& text = DOCS()[docs::A() + 1].second;
  EQS(put("builtin-utf8", text, "", 7), "unchanged");
  EQS(put("builtin-utf8", text, "", 5), "unchanged");
  EQS(put("builtin-utf8", text, "", 1), "unchanged");
}
TEST("store: second version of a source is a new version and shows in log") {
  const std::string v = put("builtin-a", revised());
  OK(is_id(v), v);
  EQN(log("builtin-a").size(), 2);
  EQS(log("builtin-a")[0].commit, v);
  EQS(S(get("builtin-a"), "sha1"), rec::sha1_hex(revised()));
  OK(some(at(get("builtin-a"), "table.relationships"), [](const J& x) { return S(x, "predicate") == "supersedes"; }));
  OK(get("missing").t == 'n');
  EQS(err(), "not found");
}
TEST("store: list streams the latest register per source") {
  auto items = list();
  EQN(items.size(), DOCS().size());
  std::vector<std::string> want; for (auto& d : DOCS()) want.push_back(d.first);
  EQJ(jstrs(refs_of(items)), jstrs(sorted(want)));
  OK(every(arr(items), [](const J& r) { return !has(r, "table"); }), "list leaves the tables out");
  for (auto& r : items) EQN(D(r, "versions"), log(S(r, "ref")).size(), S(r, "ref") + ": list counts the versions log gives");
}
TEST("store: each register names its source and what read it: SHA-1, bytes, lines, analyzer, schema, version and time; its statement table is the record without its text") {
  const std::string an = analyzer();
  size_t tables = 0;
  for (auto& d : DOCS()) {
    const std::string text = d.first == "builtin-a" ? revised() : d.second, rec = analyze_impl(text, d.first);
    const J r = get(d.first), src = at(parse(rec), "source");
    EQS(S(r, "ref"), d.first); EQS(S(r, "sha1"), rec::sha1_hex(text), d.first);
    EQN(D(r, "bytes"), D(src, "bytes"), d.first); EQN(D(r, "lines"), D(src, "lines"), d.first);
    EQS(S(r, "analyzer"), an, d.first); EQS(S(r, "schema"), "3", d.first);
    EQS(S(r, "commit"), log(d.first)[0].commit, d.first); EQN(D(r, "time"), log(d.first)[0].time, d.first);
    EQN(S(r, "register").size(), 16);
    EQN(D(r, "statements"), statements_of(rec), d.first);
    EQJ(at(r, "table"), parse(syn::statement_table(rec, syn::hash_hex(syn::kVersion), syn::kVersion >= 7)), d.first);
    const J pr = parse(rec);
    for (auto& c : at(pr, "claims").a)
      if (S(c, "claim").size() > 40) OK(!contains(js(at(r, "table")), S(c, "claim")), d.first + ": " + S(c, "claim"));
    tables++;
  }
  EQN(tables, DOCS().size());
}
// Entity ids: letters and digits in parts joined by "." and "-" (non-ASCII bytes are letters of UTF-8 text).
bool id_ok(const std::string& id) {
  if (id.empty()) return false;
  char prev = '-';
  for (unsigned char c : id) {
    const bool word = isalnum(c) || c >= 0x80;
    if (!word && c != '.' && c != '-') return false;
    if (!word && prev != 0) return false;  // a separator follows a word character
    prev = word ? 0 : (char)c;
  }
  return prev == 0;
}
std::string squash(const std::string& s) {
  std::string o; bool sp = false;
  for (unsigned char c : s) { if (isspace(c)) { if (!sp) o += ' '; sp = true; } else { o += (char)c; sp = false; } }
  return o;
}
TEST("store: every analysis a register is made from follows schema 3: canonical entities, modality, polarity, scope, quantities, actors, standards, typed relations, exact provenance") {
  const std::string an = analyzer();
  const std::vector<std::string> TYPES = {"service", "api", "datastore", "cache", "queue", "job", "application", "team", "policy", "infrastructure", "system", "model", "process", "library", "person", "standard", "organization", "unknown"};
  const std::vector<std::string> MODALITY = {"observed", "decided", "proposal", "hypothetical", "rule", "caveat"}, SCOPE = {"time_window", "region", "environment", "client", "population", "condition"};
  const std::vector<std::string> ROLES = {"owner", "approver", "author", "flagged_by", "decided_by", "proposed_by"}, CMP = {"=", "<", "<=", ">", ">="};
  const std::vector<std::string> STANDARDS = {"PCI DSS", "GDPR", "HIPAA", "SOC 2", "ISO 27001", "CCPA", "SOX", "FedRAMP", "NIST", "WCAG", "PSD2", "SLA", "SLO"};
  const std::vector<std::string> PREDS = {"depends_on", "blocks", "mitigates", "supersedes", "constrains", "contradicts", "measures", "part_of", "uses", "owns", "calls"};
  auto in = [](const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); };
  int negative = 0, quantities = 0, actors = 0, statements = 0;
  auto polar = [&](const J& x, const std::string& ref) {  // a negative statement or relation names its negation word; a positive one has none
    OK(S(x, "polarity") == "positive" || S(x, "polarity") == "negative", ref + ": polarity " + S(x, "polarity"));
    EQN(S(x, "polarity") == "negative", at(x, "negation").t == 's' && !S(x, "negation").empty(), ref + ": negation of " + js(x));
  };
  for (auto& d : DOCS()) {  // the store keeps no record: each is the analysis put compiled, made again from the same text
    const std::string ref = d.first, src = ref == "builtin-a" ? revised() : d.second;
    const J r = parse(analyze_impl(src, ref));
    EQS(S(r, "source.ref"), ref);
    EQS(S(r, "source.analyzer"), an, ref); EQS(S(r, "source.schema_version"), "3", ref);
    std::vector<std::string> ids; for (auto& e : at(r, "entities").a) ids.push_back(S(e, "id"));
    std::vector<std::string> uniq = sorted(ids); uniq.erase(std::unique(uniq.begin(), uniq.end()), uniq.end());
    EQJ(jstrs(ids), jstrs(uniq), ref + ": entity ids unique and sorted");
    for (auto& e : at(r, "entities").a) {
      OK(id_ok(S(e, "id")), ref + ": " + S(e, "id")); OK(in(TYPES, S(e, "type")), ref + ": type " + S(e, "type"));
      OK(!S(e, "name").empty() && at(e, "aliases").a.size() >= 1, ref);
    }
    auto span = [&](const J& p) { size_t o = (size_t)D(p, "offset"), n = (size_t)D(p, "length"); return o <= src.size() ? squash(src.substr(o, n)) : std::string(); };
    const bool prose = S(r, "source.format") == "text" || S(r, "source.format") == "diff";
    for (const char* kind : {"claims", "decisions", "caveats"})
      for (const J& c : at(r, kind).a) {
        statements++;
        OK(in(MODALITY, S(c, "modality")), ref + ": modality " + S(c, "modality"));
        for (auto& m : at(c, "scope").o) OK(in(SCOPE, m.first) && m.second.t == 's' && !m.second.s.empty(), ref + ": scope " + js(at(c, "scope")));
        for (auto& i : at(c, "entity_ids").a) OK(in(ids, i.s), ref + ": " + i.s);
        EQN(at(c, "tags").a.size(), at(c, "entity_ids").a.size(), ref);
        if (prose) EQS(span(at(c, "provenance")), S(c, "claim"), ref + ": provenance of " + S(c, "claim"));
        else OK(span(at(c, "provenance")).size() > 0 && has(c, "origin"), ref + ": structured provenance of " + S(c, "claim"));
        polar(c, ref); if (S(c, "polarity") == "negative") negative++;
        for (auto& q : at(c, "quantities").a) {  // each figure is quoted from the statement, in a known unit, with its value in the base unit
          quantities++;
          OK(contains(S(c, "claim"), S(q, "text")), ref + ": " + S(q, "text") + " in " + S(c, "claim")); OK(in(CMP, S(q, "comparator")), ref);
          OK(at(q, "value").t == 'd' && at(q, "base_value").t == 'd' && std::isfinite(D(q, "value")) && !S(q, "unit").empty() && !S(q, "base_unit").empty(), ref + ": " + js(q));
          if (S(q, "unit") == S(q, "base_unit")) EQN(D(q, "base_value"), D(q, "value"), ref);
        }
        OK(!has(c, "quantities") || at(c, "quantities").a.size(), ref);
        for (auto& a : at(c, "actors").a) {
          actors++;
          OK(in(ROLES, S(a, "role")), ref + ": role " + S(a, "role"));
          OK(!S(a, "name").empty() && (in(ids, S(a, "id")) || (S(a, "role") == "author" && S(a, "name") == S(r, "source.author"))), ref + ": actor " + S(a, "id"));
        }
        OK(!has(c, "actors") || at(c, "actors").a.size(), ref);
        for (auto& s : at(c, "standards").a) OK(in(STANDARDS, s.s), ref + ": standard " + s.s);
        OK(!has(c, "standards") || at(c, "standards").a.size(), ref);
      }
    for (const J& x : at(r, "relationships").a) {
      OK(in(PREDS, S(x, "predicate")), ref + ": " + S(x, "predicate"));
      const double w = D(x, "weight"); OK(w == 1 || w == 0.6 || w == 0.5, ref);
      OK(S(x, "direction") == "forward" || S(x, "direction") == "reverse", ref); OK(in(MODALITY, S(x, "modality")), ref);
      OK(in(ids, S(x, "subject_id")) && in(ids, S(x, "object_id")), ref + ": " + S(x, "subject_id") + " -> " + S(x, "object_id"));
      OK(span(at(x, "provenance")).size() > 0, ref);
      polar(x, ref);
    }
    for (const J& x : at(r, "questions").a) {  // questions: asked, cited exactly, about known entities
      const std::string qs = S(x, "question"), sp = span(at(x, "provenance"));
      if (prose) EQS(sp, qs, ref);
      else OK(qs.size() >= sp.size() && qs.compare(qs.size() - sp.size(), sp.size(), sp) == 0, ref + ": " + qs);  // led by its subject in a structured source
      OK(!qs.empty() && qs.back() == '?', ref);
      for (auto& i : at(x, "entity_ids").a) OK(in(ids, i.s), ref);
    }
  }
  OK(statements > (int)DOCS().size(), std::to_string(statements) + " statements");
  OK(negative > 0 && quantities > 0 && actors > 0, "negative " + std::to_string(negative) + ", quantities " + std::to_string(quantities) + ", actors " + std::to_string(actors));
}
TEST("store: puts one after another each make a commit") {
  for (const char* r : {"c1", "c2", "c3", "c4"}) OK(is_id(put(r, std::string("Service ") + r + " depends on Service Z.")), r);
  EQN(list().size(), DOCS().size() + 4);
}
TEST("store: an iterator left early does not hold the store") {
  OK(store_list_begin() == 0 && store_next() != nullptr);
  OK(get("builtin-a").t == 'o');
  close();
}
TEST("store: the real git CLI reads the repository: each commit holds the program so far and names its version; no text is in it") {
  const std::string& r = repo();
  GIT(r, "fsck", "--strict");
  const size_t n = DOCS().size() + 1 + 4;
  EQN(atol(GIT(r, "rev-list", "--count", "HEAD").c_str()), n);
  EQS(GIT(r, "log", "--format=%s", "-1", "--grep", "^meaning: builtin-a$"), "meaning: builtin-a");
  const auto files = lines(GIT(r, "ls-tree", "-r", "--name-only", "HEAD"));
  // synprog/header, and per commit a segment and its statement tables (formats 5 and 6: a blob of their own); its directory
  // (synprog/index/): a header and a run per commit.
  // Entries 1 to 15 lie flat; entry k from 16 on is in its level tree (seg.<digits less one>/<its top digits>/).
  auto at = [](size_t k, const char* ext) {
    char name[32];
    snprintf(name, sizeof name, "%08zu.%s", k, ext);
    const size_t j = fan_level(k);
    return j ? fan_path(kSegTag, j, k >> 4, j) + "/" + name : std::string(name);
  };
  std::vector<std::string> want = {"synprog/header", "synprog/index/header"};
  for (size_t k = 1; k <= n; k++) {
    want.push_back("synprog/" + at(k, "seg")); want.push_back("synprog/" + at(k, "tab"));
    want.push_back("synprog/index/" + at(k, "seg"));
  }
  EQN(files.size(), want.size());
  std::vector<std::string> got = files;
  std::sort(got.begin(), got.end()); std::sort(want.begin(), want.end());
  for (size_t i = 0; i < got.size() && i < want.size(); i++) EQS(got[i], want[i]);
  EQS(files.at(0), "synprog/00000001.seg"); EQS(files.at(1), "synprog/00000001.tab");
  EQS(GIT(r, "ls-tree", "--name-only", "HEAD"), "synprog");
  EQN(lines(GIT(r, "ls-tree", "-r", "--name-only", "HEAD~1")).size(), 3 * n - 1);  // the commit before: a segment, its tables and a run less, the same blobs
  EQS(GIT(r, "rev-parse", "HEAD:synprog/00000003.seg"), GIT(r, "rev-parse", "HEAD~1:synprog/00000003.seg"));
  EQS(GIT(r, "rev-parse", "HEAD:synprog/00000003.tab"), GIT(r, "rev-parse", "HEAD~1:synprog/00000003.tab"));
  // Every commit names its version.
  EQN(nonempty(GIT(r, "rev-list", "HEAD", "--grep", "^version: [0-9a-f]\\{40\\}$")).size(), n);
  // The bytes git holds are the program export gives: header, then the segments in order.
  std::string wire = GIT(r, "show", "HEAD:synprog/header");
  OK(starts(wire, "SYNP"), wire.substr(0, 4));
  const std::string all = all_objects(r);
  size_t checked = 0;
  for (auto& d : DOCS()) {
    if (d.second.size() < 100) continue;
    const std::string slice = d.second.substr(d.second.size() / 2 - 16, 32);
    OK(!contains(all, slice), d.first + ": its text is in the repository: " + slice);
    checked++;
  }
  OK(checked > 0, std::to_string(checked));
}
TEST("store: a reopened store reads the repository it wrote and grows its program from git") {
  OK(open(repo()), err());
  EQS(S(get("c4"), "commit"), version_in(repo(), "HEAD"));  // the version log gives is the one the commit names
  EQN(log("builtin-a").size(), 2);
  EQS(put("builtin-a", revised()), "unchanged");
  const std::string before = program();
  OK(is_id(put("c5", "Service C5 depends on Service Z.")));
  const std::string after = program();
  EQS(after.substr(0, before.size()), before);
  EQ(at(syn_read("verify", after), "ok"), "true");
  close();
  GIT(repo(), "fsck", "--strict");
  rm(repo());
}
TEST("store: log lists versions of refs with trailing whitespace or newlines") {
  const std::string d = tmp("meaning-ws-");
  OK(open(d), err());
  for (const char* ref : {"note ", "two\nlines", "tab\t"}) {
    put(ref, "Alpha Service depends on Beta Service."); put(ref, "Alpha Service depends on Gamma Service.");
    EQN(log(ref).size(), 2, quote(ref));
    EQS(S(get(ref), "ref"), ref);
  }
  EQN(log("note").size(), 0);  // a different ref
  close(); rm(d);
}
TEST("store: large and binary sources: their SHA-1 and size are kept, not their bytes") {
  const std::string d = tmp("meaning-big-");
  OK(open(d), err());
  const std::string big = std::string(65535, 'a') + "\xF0\x9F\x98\x80 Zed Service is ready.";  // a 4-byte character straddles the 64K boundary
  put("big", big, "", 65536);
  EQS(S(get("big"), "sha1"), rec::sha1_hex(big));
  EQN(D(get("big"), "bytes"), D(parse(analyze_impl(big, "big")), "source.bytes"));
  const std::string cafe = "Caf\xC3\xA9 Service uses Z\xC3\xBCrich DB.", nul("A uses B.\0C uses D.", 20);
  put("ab", cafe, "", 3);
  EQS(put("ab", cafe), "unchanged");
  EQS(S(get("ab"), "sha1"), rec::sha1_hex(cafe));
  OK(is_id(put("nul", nul)));
  EQS(put("nul", nul, "", 1), "unchanged");
  EQS(S(get("nul"), "sha1"), rec::sha1_hex(nul));
  close();
  OK(!contains(all_objects(d), "Zed Service is ready"));
  rm(d);
}
TEST("store: store and reasoner share one engine: reasonLoad after store calls (as the page does)") {
  const std::string d = tmp("meaning-share-");
  OK(open(d), err());
  put("a", "Checkout Service depends on Payment Gateway."); put("b", "Payment Gateway depends on Ledger DB.");
  get("a"); list();
  EQN(D(reason_load(), "sources"), 2);
  EQ(map(R("impact", {"Ledger DB", "5"}), [](const J& x) { return at(x, "entity"); }), "['Payment Gateway', 'Checkout Service']");
  close(); rm(d);
}
TEST("store: QPU reasoning cites the registers of the store's program: every cited statement is linked and its table states it") {
  const std::string d = tmp("meaning-cite-");
  OK(open(d), err());
  std::map<std::string, std::string> text;  // each source's latest version
  for (auto& s : demo_ingest()) { put(s[1], s[4]); text[s[1]] = s[4]; }
  reason_load();
  const J r = R("qpu.reason", {"{\"timings\":false}"});
  EQJ(at(r, "parity.all"), boolean(true));
  OK(D(r, "provenance.cited") >= 6, js(at(r, "provenance")));
  EQN(D(r, "provenance.linked"), D(r, "provenance.cited")); EQN(D(r, "provenance.verified"), D(r, "provenance.cited"));
  EQJ(at(r, "provenance.all_verified"), boolean(true));
  bool bound = false;
  size_t n = 0;
  for (auto& c : at(r, "citations").a)
    for (auto& x : at(c, "cites").a) {
      n++;
      OK(!has(x, "capsule"), js(x));
      OK(!S(x, "register.register_id").empty(), js(x));
      EQS(S(x, "register.source_sha1"), rec::sha1_hex(text[S(x, "source_id")]), S(x, "source_id"));
      EQJ(at(x, "register.verified"), boolean(true), js(x));
      OK(S(x, "register.section") == "claims" || S(x, "register.section") == "decisions" || S(x, "register.section") == "caveats", js(x));
      OK(D(x, "register.length") > 0, js(x));
      for (auto& b : at(x, "register.bounds").a) bound = bound || (S(b, "comparator") == "<=" && js(at(b, "value")).find("300") != std::string::npos && S(b, "unit") == "ms");
    }
  OK(n >= 6);
  OK(bound, "the rule's bound travels with its register's citation");
  // The pipeline's findings and adaptive traces name the same registers.
  const J p = R("qpu.pipeline", {"{\"timings\":false,\"citations\":6,\"adaptive\":{\"traces\":24}}"});
  OK(D(p, "provenance.cited") > 0, js(at(p, "provenance")));
  EQN(D(p, "provenance.linked"), D(p, "provenance.cited")); EQN(D(p, "provenance.verified"), D(p, "provenance.cited"));
  for (auto& f : at(p, "findings").a) OK(!S(f, "cite.register.register_id").empty(), js(f));
  size_t traced = 0;
  for (auto& t : at(p, "adaptive.traces").a)
    if (at(t, "provenance").t == 'o') { traced++; OK(!S(t, "provenance.register_id").empty(), js(t)); }
  OK(traced > 0, js(at(p, "adaptive")));
  close();
  // Closed, citations name the demo program's registers, which hold none of these sources: nothing links.
  EQN(D(R("qpu.reason", {"{\"timings\":false}"}), "provenance.linked"), 0);
  rm(d);
}
TEST("store: the golden set agrees with a store open: its citations, of the demo's versions, fall back to the demo program's registers") {
  // As the page runs it: the store holds the demo's sources at versions of its own, and the golden set's reasoner cites the
  // demo's versions, which no register of the store states.
  const std::string d = tmp("meaning-gold-");
  OK(open(d), err());
  for (auto& s : demo_ingest()) put(s[1], s[4]);
  reason_load();
  const J g = R("golden");
  std::string failed;
  for (auto& c : at(g, "results").a) if (at(c, "ok").t != 'b' || !at(c, "ok").d) failed += " " + S(c, "id");
  OK(D(g, "summary.cases") >= 50, js(at(g, "summary")));
  EQN(D(g, "summary.passed"), D(g, "summary.cases"), "failed:" + failed);
  close(); rm(d);
}
TEST("store: contexts survive the store: a historical article and engineering notes stay apart after a reload") {
  const std::string d = tmp("meaning-cx-");
  OK(open(d), err());
  put("eng", "Checkout Service depends on Ledger.\nLedger capacity is 2 TB.\n");
  put("hist", "Context: Roman history\nLedger capacity is 40 TB. Ledger depends on Mint.\n");
  reason_load();
  J cx = R("contexts");
  EQ(map(at(cx, "contexts"), [](const J& c) { return arr({at(c, "name"), at(c, "kind"), at(c, "sources")}); }),
     "[['default', 'operational', ['eng']], ['roman history', 'reference', ['hist']]]");
  EQN(R("conflicts").a.size(), 0);
  EQ(map(R("impact", {"Mint", "5"}), [](const J& x) { return at(x, "entity"); }), "['Ledger (roman history)']");
  EQS(S(get("hist"), "table.source.context.basis"), "declared");
  close(); rm(d);
}

// A statement as the store's knowledge holds it: its wording token, not its text.
// A statement's wording token as the store's tables write it (format 6: 48 bits).
std::string token(const std::string& text) { return "#" + word_hash(text).substr(0, syn::hash_hex(syn::kVersion)); }
// A version as the compiler takes it, for comparing the store's program with syn::compile's.
mm::Version version(const std::string& ref, const std::string& text, const std::string& id, long long time) {
  mm::Version x;
  x.ref = ref; x.commit = id; x.time = time; x.source = text; x.has_source = true; x.record = analyze_impl(text, ref);
  return x;
}
TEST("store: a branch's program is the one the compiler makes from the same versions: each put compiles only its own segment; a reopened store resumes from git, without text") {
  const std::string d = tmp("meaning-same-");
  OK(open(d), err());
  std::vector<mm::Version> vs;
  std::string last;
  long long t = 1700000000;
  auto P = [&](const std::string& ref, const std::string& text) {
    g_time = ++t;
    const std::string v = put(ref, text);
    g_time = 0;
    if (v == "unchanged") return;
    EQS(v, version_id(last, t, ref, rec::sha1_hex(text)), ref);
    vs.push_back(version(ref, text, v, t));
    last = v;
  };
  for (size_t i = 0; i < 6; i++) P(DOCS()[i].first, DOCS()[i].second);
  P(DOCS()[0].first, DOCS()[0].second);  // unchanged: no version
  P(DOCS()[1].first, DOCS()[1].second + " Ledger DB blocks Archive Job.");
  EQN(vs.size(), 7);
  close();
  OK(open(d), err());  // reopened: the next put grows the program read back from git
  P("late", "Checkout Service depends on Late Queue.");
  P(DOCS()[2].first, "Checkout Service uses Redis Cache.");
  const std::string got = program(), want = syn::compile(vs, store_opt()).wire;
  EQN(got.size(), want.size());
  OK(got == want, "the store's program is the compiled one");
  same_sources(got, "puts and a reopen");
  const J env = parse(syn_export());
  EQN(D(env, "telemetry.delta_commits"), vs.size());
  EQS(S(env, "head"), last); EQS(S(env, "git"), GIT(d, "rev-parse", "HEAD"));
  // log gives each ref's versions, newest first, with their times
  auto lg = log(DOCS()[1].first);
  EQN(lg.size(), 2); EQS(lg[0].commit, vs[6].commit); EQN(lg[0].time, vs[6].time); EQS(lg[1].commit, vs[1].commit); EQN(lg[1].time, vs[1].time);
  EQN(atoll(GIT(d, "log", "-1", "--format=%ct").c_str()), t);
  // the program at any version is the prefix up to its segment
  const std::string at3 = program_bytes(syn_export("{\"at\":\"" + vs[2].commit + "\"}"));
  EQS(at3, syn::compile(std::vector<mm::Version>(vs.begin(), vs.begin() + 3), store_opt()).wire);
  EQS(program_bytes(syn_export("{\"at\":\"" + GIT(d, "rev-parse", "HEAD~6") + "\"}")), at3);  // a git revision too
  OK(re(syn_export("{\"at\":\"nope\"}"), "no such version or commit: nope"));
  close(); rm(d);
}

struct Stored { std::string ref, commit; };
J snapshot(const std::vector<Stored>& stored, const std::vector<std::string>& refs) {
  J history = arr(); for (auto& r : refs) history.a.push_back(R("history", {r}));
  J diffs = arr(); for (size_t i = 0; i < stored.size(); i++) diffs.a.push_back(R("diff", {i ? stored[i - 1].commit : "", stored[i].commit}));
  J qualified = arr(), cur = R("query", {"", "", "", "", "", "", ""});
  for (auto& f : at(cur, "facts").a) qualified.a.push_back(R("qualify", {S(f, "id")}));
  return obj({{"stats", R("stats")}, {"conflicts", R("conflicts")}, {"supersessions", R("supersessions")}, {"history", history},
              {"everything", R("query", {"", "", "", "", "", "", "1"})}, {"changed", R("ask", {"What changed in Checkout Service?"})},
              {"impact", R("impact", {"Ledger DB", "5"})}, {"report", R("impact.report", {"Ledger DB", "5"})}, {"diffs", diffs}, {"qualified", qualified}});
}
TEST("store: reasonLoad replays version history: a reload reasons exactly like the session that added each stored version's statement table") {
  const std::string d = tmp("meaning-replay-");
  OK(open(d), err());
  R("reset");
  std::vector<Stored> stored;  // every version as the session added it
  auto commit = [&](const std::string& r, const std::string& text) {  // what the page does on Store
    const std::string c = put(r, text);
    if (c == "unchanged") return;
    const J reg = get(r);
    EQS(S(reg, "commit"), c);
    R("add", {c, std::to_string((long long)D(reg, "time")), js(at(reg, "table"))});
    stored.push_back({r, c});
  };
  const std::vector<std::string> refs = {"arch", "ops", "plan"};
  commit("arch", "Checkout Svc depends on Payment Gateway. Latency of Checkout Svc is 200 ms.");
  commit("ops", "Latency of Checkout Service is 450 ms. Ledger DB blocks Archive Job.");
  commit("arch", "Checkout Service depends on Payment Gateway. Payment Gateway depends on Ledger DB. Latency of Checkout Service is 200 ms.");
  commit("plan", "Payment Gateway supersedes Legacy Billing. We decided to use Ledger DB because it is reliable.");
  commit("ops", "Latency of Checkout Service is 450 ms. Ledger DB blocks Archive Job.");  // unchanged: no version
  commit("ops", "Latency of Checkout Service is 300 ms.");
  commit("arch", "Checkout Service depends on Payment Gateway. Payment Gateway depends on Ledger DB.");
  EQN(stored.size(), 6);
  const J session = snapshot(stored, refs);
  EQN(at(session, "history.0").a.size(), 3);
  OK(contains(S(session, "changed.answer"), token("Latency of Checkout Service is 200 ms.")), S(session, "changed.answer"));
  OK(!contains(js(session), "Latency of Checkout"), "the knowledge has no text");
  EQN(D(reason_load(), "sources"), 3);
  EQJ(snapshot(stored, refs), session);  // reload in the same process
  for (size_t i = 0; i < refs.size(); i++) {  // versions are the store's versions
    auto v = commits(log(refs[i])); std::reverse(v.begin(), v.end());
    EQJ(map(at(session, "history." + std::to_string(i)), [](const J& x) { return at(x, "commit"); }), jstrs(v), refs[i]);
  }
  close();
  OK(open(d), err());  // and after reopening, as after a page reload
  reason_load();
  EQJ(snapshot(stored, refs), session);
  // Each commit changed one source: the knowledge diff across it names that source.
  bool modified = false;
  for (size_t i = 0; i < stored.size(); i++) {
    const J& diff = at(session, "diffs." + std::to_string(i));
    EQJ(at(diff, "sources_changed"), jstrs({stored[i].ref}), stored[i].ref + "@" + stored[i].commit);
    if (at(diff, "modified_claims").a.size()) modified = true;
  }
  OK(modified, "a figure changed between versions");
  close(); rm(d);
  const std::string e = tmp("meaning-empty-");
  OK(open(e), err());
  EQN(D(reason_load(), "facts"), 0);
  OK(get("x").t == 'n'); EQN(list().size(), 0); EQN(log("x").size(), 0);
  OK(re(syn_export(), "no program yet"));
  close(); rm(e);
}

// ---- counterfactual branches: each test on a fresh repository ----
const std::string ARCH = "Date: 2025-01-01\nCheckout Service depends on Ledger DB. Latency of Checkout Service must not exceed 300 ms.";
J names(const J& bs) { return map(bs, [](const J& x) { return arr({at(x, "name"), at(x, "head"), at(x, "ahead"), at(x, "behind")}); }); }
TEST("store: branches: a counterfactual is a git branch with its own program; puts on it leave main truth alone") {
  const std::string d = tmp("meaning-cf-");
  OK(open(d), err());
  OK(re(branch("what-if"), "empty store"));
  const std::string c1 = put("arch", ARCH);
  EQS(branch("what-if"), c1);
  OK(re(branch("what-if"), "branch exists"));
  OK(re(branch("bad..name"), "bad branch name"));
  const std::string c2 = put("metrics", "service,latency_ms\nCheckout Service,450\n", "what-if");
  OK(is_id(c2), c2);
  OK(get("metrics").t == 'n');  // main does not see the branch's source
  EQS(S(get("metrics", "what-if"), "commit"), c2);
  EQ(jstrs(refs_of(list("what-if"))), "['arch', 'metrics']");
  EQ(jstrs(refs_of(list())), "['arch']");
  EQJ(jstrs(commits(log("metrics", "what-if"))), jstrs({c2}));
  EQN(log("metrics").size(), 0);
  EQ(names(branches()), "[['master', true, 0, 0], ['what-if', false, 1, 0]]");
  EQS(S(find(branches(), [](const J& b) { return S(b, "name") == "what-if"; }), "commit"), c2);
  OK(re(put("x", "X uses Y.", "missing"), "no such branch: missing"));
  // the branch's program is main's with one segment more
  const std::string pm = program(), pb = program("what-if");
  OK(pb.size() > pm.size() && pb.compare(0, pm.size(), pm) == 0, "the branch's program extends main's");
  EQS(GIT(d, "rev-parse", "master:synprog/00000001.seg"), GIT(d, "rev-parse", "what-if:synprog/00000001.seg"));
  // a branch made from a version
  EQS(branch("old", c1), c1);
  EQS(branch("old2", GIT(d, "rev-parse", "master")), c1);
  OK(re(branch("old3", "nope"), "unknown start: nope"));
  // reasonLoad of a branch loads its history; of the store, main's
  reason_load("what-if");
  EQN(at(R("rule_violations"), "violations").a.size(), 1);
  reason_load();
  EQN(at(R("rule_violations"), "violations").a.size(), 0);
  close(); rm(d);
}
TEST("store: what-if: the preview diffs meaning, finds the violations a merge would add, measures impact, and keeps the fork to explore") {
  const std::string d = tmp("meaning-cf-");
  OK(open(d), err());
  const std::string c1 = put("arch", ARCH);
  branch("slow");
  const std::string tip = put("metrics", "service,latency_ms\nCheckout Service,450\n", "slow");
  J w = whatif("slow");
  EQS(S(w, "branch"), "slow"); EQS(S(w, "into"), "master"); EQS(S(w, "tip"), tip); EQS(S(w, "main"), c1); EQS(S(w, "base"), c1);
  EQN(D(w, "base_segments"), 1); EQN(D(w, "ahead"), 1); EQN(D(w, "behind"), 0);
  EQ(at(w, "sources"), "['metrics']"); EQ(at(w, "conflicts"), "[]");
  EQJ(map(at(w, "diff.added_claims"), [](const J& c) { return at(c, "text"); }), jstrs({token("Checkout Service latency is 450 ms.")}));
  EQS(S(w, "diff.added_claims.0.commit"), tip);
  EQN(at(w, "violations").a.size(), 1); EQS(S(w, "violations.0.type"), "rule_violation"); EQS(S(w, "violations.0.certainty"), "definite");
  OK(includes(at(w, "touched"), "Checkout Service"), js(at(w, "touched")));
  OK(some(at(w, "impact"), [](const J& i) { return S(i, "entity") == "Checkout Service" && at(i, "blast_radius").t == 'd' && at(i, "main_blast_radius").t == 'd'; }));
  OK(at(w, "mergeable").t == 'b' && !D(w, "mergeable"));
  // The reasoner holds main truth and the counterfactual as its fork.
  EQN(at(R("rule_violations"), "violations").a.size(), 0);
  EQN(at(R("fork.rule_violations"), "violations").a.size(), 1);
  // A clean branch: a new dependency, nothing broken.
  branch("cache");
  put("cache", "Checkout Service uses Redis Cache.", "cache");
  J ok = whatif("cache");
  EQ(at(ok, "violations"), "[]"); EQ(at(ok, "mergeable"), "true");
  EQ(map(at(ok, "diff.added_relations"), [](const J& r) { return str(edge3(r)); }), "['Checkout Service uses Redis Cache']");
  OK(whatif("nope").t == 'n'); OK(re(err(), "no such branch: nope"));
  close(); rm(d);
}
TEST("store: merge: gated by the preview; one segment compiled from the branch's registers, without text, in a merge commit with two parents") {
  const std::string d = tmp("meaning-cf-");
  OK(open(d), err());
  const std::string c1 = put("arch", ARCH);
  branch("slow"); branch("cache"); branch("edit"); branch("same");
  const std::string t1 = put("metrics", "service,latency_ms\nCheckout Service,450\n", "slow");
  const std::string t2 = put("metrics", "service,latency_ms\nCheckout Service,460\n", "slow");  // two versions on the branch
  put("cache", "Checkout Service uses Redis Cache.", "cache");
  // refused: violations (unless forced), nothing to merge, a source both sides changed
  J no = merge("slow");
  EQ(at(no, "merged"), "false"); EQS(S(no, "reason"), "violations"); EQN(at(no, "preview.violations").a.size(), 1);
  OK(get("metrics").t == 'n');
  branch("empty");
  EQS(S(merge("empty"), "reason"), "nothing to merge");
  const std::string before = program();
  J clean = merge("cache");
  EQ(at(clean, "merged"), "true"); EQ(at(clean, "forced"), "false"); EQ(at(clean, "sources"), "['cache']"); EQN(D(clean, "taken"), 1);
  OK(is_id(S(clean, "commit")) && S(clean, "commit") != c1);
  EQS(S(get("cache"), "commit"), S(clean, "commit"));  // the register taken is the merge's version
  EQS(S(clean, "git"), GIT(d, "rev-parse", "HEAD"));
  EQS(version_in(d, "HEAD"), S(clean, "commit"));
  // the merged program is main's with one segment more, and holds the branch's table for the source
  const std::string merged = program();
  OK(merged.size() > before.size() && merged.compare(0, before.size(), before) == 0, "main's program grew by one segment");
  EQ(at(syn_read("verify", merged), "ok"), "true");
  EQJ(at(get("cache"), "table"), at(get("cache", "cache"), "table"));
  EQS(S(get("cache"), "sha1"), S(get("cache", "cache"), "sha1"));
  J forced = merge("slow", true);
  EQ(at(forced, "merged"), "true"); EQ(at(forced, "forced"), "true"); EQN(at(forced, "violations").a.size(), 1);
  EQS(S(get("metrics"), "sha1"), rec::sha1_hex("service,latency_ms\nCheckout Service,460\n"));
  // the merge is one version of each source, at the merge's version, on main's first-parent history
  EQJ(jstrs(commits(log("metrics"))), jstrs({S(forced, "commit")}));
  EQJ(jstrs(commits(log("arch"))), jstrs({c1}));
  EQJ(jstrs(commits(log("metrics", "slow"))), jstrs({t2, t1}));
  // the reasoner was reloaded from main: the merged violation is now main truth
  EQN(at(R("rule_violations"), "violations").a.size(), 1);
  EQJ(map(R("commits"), [](const J& c) { return at(c, "commit"); }), jstrs({c1, S(clean, "commit"), S(forced, "commit")}));
  // both sides made the same change: merged, nothing taken, no segment and no new version
  put("same", "Ledger DB uses Disk A.", "same");
  put("same", "Ledger DB uses Disk A.");
  const std::string head_v = log("same")[0].commit, prog_before = program();
  J sm = merge("same");
  EQ(at(sm, "merged"), "true"); EQN(D(sm, "taken"), 0); EQS(S(sm, "commit"), head_v);
  EQS(program(), prog_before);
  OK(!contains(GIT(d, "log", "-1", "--format=%B"), "version: "), "a merge that took nothing names no version: it is its first parent's");
  EQS(version_in(d, "HEAD^1"), head_v);
  EQS(S(find(branches(), [](const J& b) { return S(b, "name") == "master"; }), "commit"), head_v);
  // a source edited differently on both sides is a conflict
  put("arch", "Checkout Service depends on Billing DB.", "edit");
  put("arch", "Checkout Service depends on Audit DB.");
  J cf = merge("edit", true);
  EQ(at(cf, "merged"), "false"); EQS(S(cf, "reason"), "conflict"); EQ(at(cf, "preview.conflicts"), "['arch']");
  // branches can be deleted, except the one HEAD is on; plain git reads the result
  EQS(delete_branch("cache"), "ok");
  OK(re(delete_branch("master"), "HEAD"));
  OK(re(delete_branch("cache"), "no such branch"));
  // a deleted name is free again
  EQS(branch("cache"), S(find(branches(), [](const J& b) { return at(b, "head").d != 0; }), "commit"));
  EQS(delete_branch("cache"), "ok");
  EQ(map(branches(), [](const J& b) { return at(b, "name"); }), "['edit', 'empty', 'master', 'same', 'slow']");
  close();
  GIT(d, "fsck", "--strict");
  EQN(lines(GIT(d, "rev-list", "--parents", "-n", "1", S(forced, "git"))).at(0).size(), 3 * 40 + 2);  // commit + two parents
  OK(re(GIT(d, "log", "-1", "--format=%B", S(forced, "git")), "merge slow[\\s\\S]*violations: 1\\nforced: yes"));
  EQS(GIT(d, "ls-tree", "--name-only", S(forced, "git")), "synprog");
  EQ(jstrs(sorted(lines(GIT(d, "branch", "--format=%(refname:short)")))), "['edit', 'empty', 'master', 'same', 'slow']");
  rm(d);
}
TEST("store: merge: a branch that changed a source back is not merged for it; merged programs merge again, and a branch merged before merges again") {
  const std::string d = tmp("meaning-cf2-");
  OK(open(d), err());
  put("arch", ARCH);
  put("ops", "Ledger DB uses Disk A.");
  branch("b");
  put("ops", "Ledger DB uses Disk B.", "b");
  put("ops", "Ledger DB uses Disk A.", "b");  // back as it was
  put("cache", "Checkout Service uses Redis Cache.", "b");
  J w = whatif("b");
  EQ(at(w, "sources"), "['cache']"); EQ(at(w, "conflicts"), "[]");
  J m = merge("b");
  EQ(at(m, "merged"), "true"); EQN(D(m, "taken"), 1);
  EQN(log("ops").size(), 1);
  // the branch goes on from main's merge, and merges again: its base is now the merge
  branch("b2");
  put("cache", "Checkout Service uses Memcached.", "b2");
  J w2 = whatif("b2");
  EQS(S(w2, "base"), S(m, "commit")); EQ(at(w2, "sources"), "['cache']");
  EQ(at(merge("b2"), "merged"), "true");
  EQN(log("cache").size(), 2);
  // A branch merged before goes on, and main too: main's program holds the merge's segment, not the branch's, so the next
  // preview compares each source's latest version at the base, on the branch and on main.
  put("more", "Archive Job uses Disk C.", "b");
  put("arch", ARCH + " Checkout Service uses Kafka Queue.");
  J w3 = whatif("b");
  OK(w3.t == 'o', err());
  EQN(D(w3, "base_segments"), 5); EQ(at(w3, "sources"), "['more']"); EQ(at(w3, "conflicts"), "[]");
  J m3 = merge("b");
  EQ(at(m3, "merged"), "true"); EQN(D(m3, "taken"), 1);
  EQS(S(get("more"), "sha1"), rec::sha1_hex("Archive Job uses Disk C."));
  EQN(log("cache").size(), 2); EQN(log("arch").size(), 2);
  // the branch changes a source main changed since (through b2): a conflict
  put("cache", "Checkout Service uses Hazelcast.", "b");
  J w4 = whatif("b");
  EQ(at(w4, "sources"), "['cache']"); EQ(at(w4, "conflicts"), "['cache']");
  EQS(S(merge("b"), "reason"), "conflict");
  EQ(at(syn_read("verify", program()), "ok"), "true"); same_sources(program(), "line 705");
  close();
  GIT(d, "fsck", "--strict");
  rm(d);
}

// ---- programs in and out ----
syn::Opt opt_of(const std::string& spec) { return syn::options_of(parse(spec)); }
TEST("store: programs in and out: a new store imports a program with the same commits; a prefix grows by the rest; again is unchanged; a failed import leaves the branch as it was") {
  const std::string d = tmp("meaning-io-"), e = tmp("meaning-io2-"), f = tmp("meaning-io3-");
  OK(open(d), err());
  auto doc = [](size_t i) { return "Service S" + std::to_string(i) + " depends on Ledger DB. Latency of Service S" + std::to_string(i) + " is " + std::to_string(100 + i) + " ms."; };
  for (size_t i = 0; i < 8; i++) OK(is_id(put("s" + std::to_string(i), doc(i))));
  OK(is_id(put("s0", doc(0) + " Ledger DB blocks Archive Job.")));
  const std::string full = program(), v4 = version_in(d, "HEAD~5"), first4 = program_bytes(syn_export("{\"at\":\"" + v4 + "\"}"));
  OK(first4.size() < full.size() && full.compare(0, first4.size(), first4) == 0, "a version's program is a prefix of the head's");
  const std::string head = version_in(d, "HEAD"), git_log = GIT(d, "log", "--format=%H %ct %B");
  close();
  // A new store: every segment a commit, with its version and time: the same commits.
  OK(open(e), err());
  J im = import_(full);
  EQN(D(im, "imported"), 9); EQN(D(im, "unchanged"), 0); EQN(D(im, "segments"), 9);
  EQS(S(im, "commit"), head);
  EQS(S(im, "from.format"), "meaning-synprog"); EQN(D(im, "from.version"), kSynprogVersion); EQS(S(im, "from.profile"), "synaptic-compact"); EQN(D(im, "from.bytes"), full.size());
  EQS(GIT(e, "log", "--format=%H %ct %B"), git_log);
  EQS(program(), full);
  J again = import_(full);
  EQN(D(again, "imported"), 0); EQN(D(again, "unchanged"), 9);
  EQN(D(import_(first4), "imported"), 0);  // a prefix of the branch: nothing to do
  // A branch at the fourth version takes the rest: it is then master, commit for commit.
  EQS(branch("old", v4), v4);
  J ob = import_(full, "old");
  EQN(D(ob, "imported"), 5); EQN(D(ob, "unchanged"), 4);
  EQS(GIT(e, "rev-parse", "old"), GIT(e, "rev-parse", "master"));
  // what a program verifies against: its segments the branch's first, and parity
  J ve = syn_read("verify", full);
  EQ(at(ve, "ok"), "true"); EQ(at(ve, "is_branch"), "true"); EQN(D(ve, "shared"), 9);
  J vp = syn_read("verify", first4);
  EQ(at(vp, "ok"), "true"); EQ(at(vp, "is_branch"), "false"); EQN(D(vp, "shared"), 4);
  EQS(S(syn_read("inspect", full), "header.magic"), "SYNP");
  EQ(at(syn_read("run:all", full), "match"), "true");
  close();
  // A prefix, then the whole program (as base64, then as an envelope): only the rest are new.
  OK(open(f), err());
  EQN(D(import_(first4), "imported"), 4);
  J rest = import_(rec::b64(full));
  EQN(D(rest, "imported"), 5); EQN(D(rest, "unchanged"), 4);
  EQS(GIT(f, "log", "--format=%H"), GIT(e, "log", "--format=%H", "master"));
  EQN(D(import_(syn_export()), "unchanged"), 9);
  close();
  GIT(e, "fsck", "--strict"); GIT(f, "fsck", "--strict");
  rm(d); rm(e); rm(f);
}
TEST("store: programs in and out: only the store's own kind of program is imported or exported; damaged, foreign and failed imports change nothing") {
  const std::string d = tmp("meaning-io4-"), g = tmp("meaning-io5-");
  std::vector<mm::Version> vs;
  for (size_t i = 0; i < 4; i++) vs.push_back(version(DOCS()[i].first, DOCS()[i].second, rec::sha1_hex("v" + std::to_string(i)), 1700000000 + i));
  const std::string own = syn::compile(vs, store_opt()).wire;
  OK(open(d), err());
  // a lossless-full program (the profile 2.x removed), another codec, text that is not a program
  std::string lossless = own;
  lossless[5] = 0;
  OK(re(S(import_(syn::with_crc(lossless))), "a lossless-full program"));
  OK(re(S(import_(syn::compile(vs, opt_of("{\"profile\":\"synaptic-compact\",\"frames\":\"drop_frames\"}")).wire)), "compiled in full"));
  OK(re(S(import_(syn::compile(vs, opt_of("{\"profile\":\"synaptic-compact\"}")).wire)), "compiled in full"));  // rebuilds its derived ops on load
  OK(re(S(import_("{\"format\":\"meaning-snapshot\",\"version\":1}\n")), "not a synaptic program"));
  // damaged: a byte flipped in a segment
  std::string bad = own;
  bad[bad.size() / 2] ^= 0x20;
  OK(S(import_(bad)).compare(0, 7, "error: ") == 0, "a damaged program is refused");
  EQS(GIT(d, "for-each-ref"), "");  // nothing was committed
  // A commit that fails midway: the branch is moved back to where it was (nowhere, on an empty store).
  g_import_fail_at = 2;
  OK(re(S(import_(own)), "segment 3: failing as the test asked \\(nothing imported: the branch is as it was\\)"));
  EQS(GIT(d, "for-each-ref"), "");
  OK(get(DOCS()[0].first).t == 'n');
  g_import_fail_at = -1;
  EQN(D(import_(own), "imported"), 4);
  EQN(list().size(), 4);
  EQS(program(), own);
  // ... and on a branch with commits: back to its head
  OK(is_id(put("more", "Ledger DB uses Disk A.")));
  const std::string grown = program(), grown_head = GIT(d, "rev-parse", "HEAD");
  close();
  OK(open(g), err());
  EQN(D(import_(own), "imported"), 4);
  const std::string gh = GIT(g, "rev-parse", "HEAD");
  g_import_fail_at = 0;
  OK(re(S(import_(grown)), "segment 5: failing as the test asked"));
  g_import_fail_at = -1;
  EQS(GIT(g, "rev-parse", "HEAD"), gh);
  EQN(D(import_(grown), "imported"), 1);
  EQS(GIT(g, "rev-parse", "HEAD"), grown_head);  // the put's commit, made again from its segment
  // a program that is not the branch's is refused (merge it through a branch instead)
  close();
  OK(open(d), err());
  OK(is_id(put("only-there", "Audit DB uses Disk D.")));
  const std::string other = program();
  close();
  OK(open(g), err());
  OK(is_id(put("only-here", "Billing DB uses Disk C.")));
  OK(re(S(import_(other)), "the program is not the branch's"), S(import_(other)));
  // export: the store's program as it is; another profile or codec option is refused
  OK(re(syn_export("{\"profile\":\"lossless-full\"}"), "^error: .*synaptic-compact"));
  OK(re(syn_export("{\"frames\":\"drop_frames\"}"), "^error: frames: the store's program is exported as it is stored"));
  OK(re(syn_export("[1]"), "^error: store_synprog_export takes a JSON object"));
  close();
  GIT(d, "fsck", "--strict"); GIT(g, "fsck", "--strict");
  rm(d); rm(g);
}

// ---- migration from 1.x ----
// A 1.x repository as 1.5 wrote it: each source as <hash(ref)>.src and its record as <hash(ref)>.json, a commit per put (with
// keep_source false, the record alone, as stores from before sources were kept).
void v1_write(const std::string& dir, const std::string& ref, const std::string& text, bool keep_source = true) {
  if (keep_source) write_file(dir + "/" + ::hash(ref) + ".src", text);
  write_file(dir + "/" + ::hash(ref) + ".json", analyze_impl(text, ref));
}
void v1_commit(const std::string& dir, const std::string& msg, long long time) {
  GIT(dir, "add", "-A");
  const std::string t = shq("@" + std::to_string(time) + " +0000");
  git_at(__LINE__, dir, {"commit", "-q", "-m", msg}, "GIT_AUTHOR_DATE=" + t + " GIT_COMMITTER_DATE=" + t + " ");
}
mm::Version v1_version(const std::string& ref, const std::string& text, const std::string& commit, long long time, bool keep_source = true) {
  mm::Version x = version(ref, text, commit, time);
  if (!keep_source) { x.source.clear(); x.has_source = false; }
  return x;
}
TEST("store: migrate: a 1.x branch is compiled into a program, one commit per 1.x commit, its versions named by the 1.x commits; then it is a program like any other") {
  const std::string d = tmp("meaning-v1-");
  GIT(d, "init", "-q");
  const std::string ops = "Latency of Checkout Service is 450 ms.", arch2 = ARCH + " Checkout Service uses Redis Cache.", plan = "We decided to use Ledger DB because it is reliable.";
  v1_write(d, "arch", ARCH); v1_commit(d, "meaning: arch", 1600000001);
  v1_write(d, "ops", ops); v1_commit(d, "meaning: ops", 1600000002);
  GIT(d, "checkout", "-q", "-b", "b");
  v1_write(d, "cache", "Checkout Service uses Memcached."); v1_commit(d, "meaning: cache", 1600000005);
  GIT(d, "checkout", "-q", "master");
  v1_write(d, "arch", arch2); v1_commit(d, "meaning: arch", 1600000003);
  v1_write(d, "plan", plan, false); v1_write(d, "ops", ops + " Ledger DB blocks Archive Job."); v1_commit(d, "meaning: plan, ops", 1600000004);  // two sources, one without its text
  const auto c = nonempty(GIT(d, "rev-list", "--reverse", "HEAD"));
  EQN(c.size(), 4);
  OK(open(d), err());
  // a 1.x branch is read only by migrate
  OK(re(put("x", "X uses Y."), "1.x store.*run migrate"));
  OK(get("arch").t == 'n'); OK(re(err(), "migrate"));
  OK(re(syn_export(), "migrate"));
  J m = migrate();
  EQN(D(m, "versions"), 5); EQN(D(m, "commits"), 4); EQS(S(m, "head"), c[3]); EQS(S(m, "from"), c[3]);
  EQJ(jstrs(commits(log("arch"))), jstrs({c[2], c[0]}));
  EQN(log("arch")[0].time, 1600000003);
  EQS(S(get("ops"), "commit"), c[3]);
  EQS(S(get("plan"), "sha1"), std::string(40, '0'));  // a version whose text 1.x did not keep: its record alone
  // the program is the one the compiler makes from the 1.x versions (a commit's sources in tree order)
  std::vector<mm::Version> vs = {v1_version("arch", ARCH, c[0], 1600000001), v1_version("ops", ops, c[1], 1600000002), v1_version("arch", arch2, c[2], 1600000003)};
  const mm::Version vp = v1_version("plan", plan, c[3], 1600000004, false), vo = v1_version("ops", ops + " Ledger DB blocks Archive Job.", c[3], 1600000004);
  if (::hash("ops") < ::hash("plan")) { vs.push_back(vo); vs.push_back(vp); } else { vs.push_back(vp); vs.push_back(vo); }
  OK(program() == syn::compile(vs, store_opt()).wire, "the migrated program is the compiled one");
  // the 1.x commits stay in history; the new head holds only the program
  EQN(atol(GIT(d, "rev-list", "--count", "HEAD").c_str()), 8);
  EQS(GIT(d, "rev-parse", "HEAD~4"), c[3]);
  EQS(GIT(d, "ls-tree", "--name-only", "HEAD"), "synprog");
  EQS(version_in(d, "HEAD"), c[3]);
  // it reasons as the 1.x records' tables do
  reason_load();
  const J stats = R("stats");
  R("reset");
  for (auto& v : vs) R("add", {v.commit, std::to_string(v.time), syn::statement_table(v.record)});
  EQJ(R("stats"), stats);
  // again: refused; a what-if against a 1.x branch: refused until it is migrated too
  OK(re(S(migrate()), "a program already"));
  OK(whatif("b").t == 'n'); OK(re(err(), "1.x branch: run migrate on it first"));
  {
    On on("b");
    J mb = migrate();
    EQN(D(mb, "commits"), 3); EQS(S(mb, "head"), nonempty(GIT(d, "rev-list", "--reverse", "b~3")).back());
  }
  // Migrated one at a time, the two programs share their first two segments: the what-if base.
  EQS(GIT(d, "rev-parse", "master~2:synprog/00000002.seg"), GIT(d, "rev-parse", "b:synprog/00000002.seg"));
  J w = whatif("b");
  EQN(D(w, "base_segments"), 2); EQ(at(w, "sources"), "['cache']"); EQ(at(w, "conflicts"), "[]");
  EQ(at(merge("b"), "merged"), "true");
  EQS(S(get("cache"), "sha1"), rec::sha1_hex("Checkout Service uses Memcached."));
  // puts go on
  OK(is_id(put("late", "Late Queue depends on Ledger DB.")));
  EQ(at(syn_read("verify", program()), "ok"), "true"); same_sources(program(), "line 887");
  close();
  GIT(d, "fsck", "--strict");
  // an empty store, a store that is a program: nothing to migrate
  const std::string e = tmp("meaning-v1e-");
  OK(open(e), err());
  OK(re(S(migrate()), "no commits"));
  put("a", "A uses B.");
  OK(re(S(migrate()), "a program already"));
  close();
  rm(d); rm(e);
}

// ---- the CLI ----
struct Cli { int rc; std::string out, err; };
Cli cli_(std::vector<std::string> args, const std::string& in = "") {
  close();
  Cli c{0, "", ""};
  c.rc = cli::run(args, [&] { return in; }, c.out, c.err);
  return c;
}
TEST("store: meaning-cli: put, get, list, log, branches, what-if, merge, programs in and out, migrate, reasoner ops, qpu and qpu-bench on a plain git directory") {
  const std::string d = tmp("meaning-cli-"), e = tmp("meaning-cli2-"), v = tmp("meaning-cli3-"), file = d + "-prog.synprog";
  auto C = [&](std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", d}); return cli_(a, in); };
  Cli put1 = C({"put", "arch"}, ARCH);
  EQN(put1.rc, 0); EQN(put1.out.size(), 41);  // a version id and a newline
  EQS(C({"put", "arch"}, ARCH).out, "unchanged\n");
  write_file(d + "-ops.txt", "Latency of Checkout Service is 250 ms.");
  EQN(C({"put", "ops", d + "-ops.txt"}).rc, 0);
  EQS(S(parse(C({"get", "arch"}).out), "commit") + "\n", put1.out);
  EQN(nonempty(C({"list"}).out).size(), 2);
  EQS(C({"log", "arch"}).out.substr(0, 40) + "\n", put1.out);
  EQN(D(parse(C({"reason", "stats"}).out), "sources"), 2);
  OK(re(S(parse(C({"ask", "What", "depends", "on", "Ledger", "DB?"}).out), "answer"), "Checkout Service"));
  // a counterfactual branch: put on it, preview, merge (gated)
  EQN(C({"branch", "slow"}).rc, 0);
  EQN(C({"--branch", "slow", "put", "metrics"}, "service,latency_ms\nCheckout Service,450\n").rc, 0);
  EQN(at(parse(C({"whatif", "slow"}).out), "violations").a.size(), 1);
  EQS(S(parse(C({"merge", "slow"}).out), "reason"), "violations");
  EQ(at(parse(C({"merge", "slow", "--force"}).out), "merged"), "true");
  EQN(at(parse(C({"reason", "rule_violations"}).out), "violations").a.size(), 1);
  EQN(parse(C({"branches"}).out).a.size(), 2);
  // workspaces scope reasoner ops as the page's switcher does
  C({"put", "serve"}, "Workspace: inference\nLlama Server uses KV Cache.");
  OK(re(C({"--workspace", "nope", "reason", "stats"}).err, "no workspace nope \\(the store has: inference, main"));
  EQS(S(parse(C({"--workspace", "inference", "reason", "workspace"}).out), "active"), "inference");
  EQS(S(parse(C({"reason", "workspace"}).out), "active"), "main");
  // the program out to a file, into another directory: the same versions, the same answers
  Cli ex = C({"synprog", "export", file});
  EQN(ex.rc, 0, ex.err);
  OK(re(ex.out, "^wrote [0-9]+ bytes to .* \\(version [0-9a-f]{40}\\)\\n\\{"), ex.out.substr(0, 300));
  Cli im = cli_({"--repo", e, "import", file});
  EQN(im.rc, 0, im.err);
  const size_t segs = (size_t)D(parse(im.out), "segments");
  EQN(segs, 4);
  for (const char* r : {"arch", "ops", "metrics", "serve"}) EQS(cli_({"--repo", e, "log", r}).out, C({"log", r}).out, r);
  auto texts = [](const J& v) { return map(at(v, "violations"), [](const J& x) { return arr({at(x, "rule.text"), at(x, "statement.text"), at(x, "certainty")}); }); };
  EQJ(texts(parse(cli_({"--repo", e, "reason", "rule_violations"}).out)), texts(parse(C({"reason", "rule_violations"}).out)));
  std::string prog;
  cli::read_file(file, prog);
  EQN(D(parse(cli_({"--repo", e, "import"}, prog).out), "unchanged"), segs);  // stdin
  EQN(D(parse(cli_({"--repo", e, "synprog", "import", file}).out), "unchanged"), segs);
  // export at a version, as JSON; inspect, verify, run
  const std::string first = put1.out.substr(0, 40);
  Cli at1 = C({"synprog", "export", "--at", first, "--json"});
  EQN(at1.rc, 0, at1.err);
  EQS(S(parse(at1.out), "head"), first); EQN(D(parse(at1.out), "telemetry.delta_commits"), 1);
  EQN(C({"synprog", "export", "--at", "nope"}).rc, 1);
  EQN(C({"synprog", "export", "--profile", "lossless-full"}).rc, 2);
  EQS(S(parse(C({"synprog", "inspect", file}).out), "header.magic"), "SYNP");
  EQN(C({"synprog", "verify", file}).rc, 0);
  EQN(C({"synprog", "run", "all", file}).rc, 0);
  // migrate a 1.x directory
  GIT(v, "init", "-q");
  v1_write(v, "arch", ARCH); v1_commit(v, "meaning: arch", 1600000001);
  EQN(cli_({"--repo", v, "get", "arch"}).rc, 1);
  Cli mg = cli_({"--repo", v, "migrate"});
  EQN(mg.rc, 0, mg.err); EQN(D(parse(mg.out), "versions"), 1);
  EQS(S(parse(cli_({"--repo", v, "get", "arch"}).out), "commit"), GIT(v, "rev-parse", "HEAD~1"));
  EQN(cli_({"--repo", v, "migrate"}).rc, 1);
  // the QPU from a shell
  J p = parse(C({"qpu", "{\"circuit\":\"pow2_phase\",\"n\":8,\"alpha\":\"77\",\"timings\":false}"}).out);
  EQN(D(p, "peak"), 77);
  J q = parse(C({"qpu", "{\"circuit\":\"program\",\"n\":8,\"batch\":0,\"timings\":false}"}).out);
  OK(D(q, "batch") > 0, js(q).substr(0, 300)); EQ(arr({at(q, "pass.f64"), at(q, "pass.f32")}), "[true, true]");
  EQN(C({"qpu", "{\"n\":99}"}).rc, 1);
  J b = parse(C({"qpu-bench"}).out);
  EQS(S(b, "backend"), "cpu"); EQN(at(b, "runs").a.size(), 5);
  OK(every(at(b, "runs"), [](const J& r) { return D(r, "pass.f64") && D(r, "pass.f32") && D(r, "fused_steps") < D(r, "unfused_steps"); }));
  // errors: exit status and message
  Cli bad = C({"frobnicate"});
  EQN(bad.rc, 2); OK(re(bad.err, "bad command"));
  for (const char* gone : {"source", "reanalyze", "export", "capsules", "capsule-check", "verify-capsules", "rehydrate"}) EQN(C({gone, "arch"}).rc, 2, gone);
  EQN(C({"get", "nope"}).rc, 1);
  EQN(C({"--color", "x", "list"}).rc, 2);
  EQN(C({"reason", "no-such-op"}).rc, 1);
  EQN(C({"help"}).rc, 0);
  std::string readme;  // the README states the same release and formats (the suite runs from the repository root)
  OK(cli::read_file("README.md", readme), "README.md");
  OK(readme.find(std::string("**Version ") + kReleaseVersion + "** (analyzer " + kAnalyzerVersion + ", record schema " + kSchemaVersion + ", synaptic program format " + std::to_string(kSynprogVersion) + ")") != std::string::npos,
     "README.md does not state version " + std::string(kReleaseVersion));
  EQS(cli_({"--version"}).out, std::string("meaning-cli ") + kReleaseVersion + " (analyzer " + kAnalyzerVersion + ", schema " + kSchemaVersion + ", synprog " + std::to_string(kSynprogVersion) + ")\n");
  GIT(d, "fsck", "--strict"); GIT(e, "fsck", "--strict"); GIT(v, "fsck", "--strict");
  OK(re(GIT(d, "log", "--format=%s"), "meaning: merge slow"));
  rm(d); rm(e); rm(v); rm(file); rm(d + "-ops.txt");
}

// ---- long documents and the CLI's synprog ----
// The long FineWeb-Edu documents (tests/data/fineweb-edu-large, 30-110 KB each) end to end: stored one version each, through the
// store's API and through meaning-cli; the program, statement tables included, is smaller than what a 1.x store kept for them
// (each text and its record, deflated); imported into new stores with the same commits, again with nothing new; the first
// four's program grown by the rest.
TEST("store: long FineWeb-Edu documents: stored as one program smaller than a 1.x store's texts and records, which a new store imports with the same commits; onto the first four's, the rest; meaning-cli too") {
  const auto L = check::read_fineweb_large();
  if (L.empty()) {
    const char* req = getenv("MEANING_REQUIRE_FINEWEB");
    OK(!(req && *req == '1'), "MEANING_REQUIRE_FINEWEB=1, and there are no long documents");
    printf("  (no long FineWeb-Edu documents: skipped)\n");
    return;
  }
  const std::string d = tmp("meaning-lg-"), e = tmp("meaning-lg2-"), f = tmp("meaning-lg3-");
  size_t raw = 0, v1 = 0;  // v1: a 1.x store's blobs for them, each text and its record deflated
  OK(open(d), err());
  std::string bb;  // the program of the first four
  for (size_t i = 0; i < L.size(); i++) {
    OK(is_id(put("fineweb-large/" + L[i].second, L[i].first)), L[i].second);
    raw += L[i].first.size();
    v1 += mm::z::deflate(L[i].first).size() + mm::z::deflate(analyze_impl(L[i].first, "fineweb-large/" + L[i].second)).size();
    if (i == 3) bb = program();
  }
  EQN(nonempty(GIT(d, "log", "--format=%H")).size(), L.size());
  const std::string full = syn_export(), fb = program_bytes(full);
  const J t = at(parse(full), "telemetry");
  EQN(D(t, "delta_commits"), L.size()); EQN(D(t, "raw_source_bytes"), raw);
  OK(fb.size() < v1, std::to_string(fb.size()) + " program bytes; a 1.x store's texts and records " + std::to_string(v1));
  OK(fb.compare(0, bb.size(), bb) == 0, "the first four's program is the start of the whole");
  EQ(at(syn_read("run:all", fb), "match"), "true");
  EQ(at(syn_read("verify", fb), "ok"), "true");
  printf("  %zu documents, %zu bytes of text: program %zu bytes (%.2fx the text; a 1.x store's texts and records deflated: %zu bytes), the last %zu in %zu bytes\n",
         L.size(), raw, fb.size(), (double)fb.size() / raw, v1, L.size() - 4, fb.size() - bb.size());
  close();
  OK(!contains(all_objects(d), L[0].first.substr(L[0].first.size() / 2, 64)), "no text in the repository");
  // A new store from the program: every version, the same commits; again, nothing new.
  OK(open(e), err());
  J im = import_(fb);
  EQN(D(im, "imported"), L.size());
  EQS(GIT(e, "log", "--format=%H %at %s"), GIT(d, "log", "--format=%H %at %s"));
  EQN(D(import_(fb), "unchanged"), L.size());
  EQS(GIT(e, "ls-tree", "-r", "HEAD"), GIT(d, "ls-tree", "-r", "HEAD"));
  close();
  GIT(e, "fsck", "--strict");
  // The first four from their program, then the whole program: only the rest are new.
  OK(open(f), err());
  EQN(D(import_(bb), "imported"), 4);
  J dl = import_(fb);
  EQN(D(dl, "imported"), L.size() - 4); EQN(D(dl, "unchanged"), 4);
  EQS(GIT(f, "log", "--format=%H"), GIT(d, "log", "--format=%H"));
  close();
  // meaning-cli: put each document from stdin, export, import into a new directory: the same history; run every mode.
  const std::string g = tmp("meaning-lg-cli-"), h = tmp("meaning-lg-cli2-"), x = g + "-x";
  auto C = [&](const std::string& repo, std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", repo}); return cli_(a, in); };
  for (auto& doc : L) EQN(C(g, {"put", "fineweb-large/" + doc.second}, doc.first).rc, 0, doc.second);
  EQN(C(g, {"synprog", "export", x + ".synprog"}).rc, 0);
  std::string prog;
  cli::read_file(x + ".synprog", prog);
  EQN(D(parse(C(g, {"synprog", "inspect", x + ".synprog"}).out), "telemetry.raw_source_bytes"), raw);
  EQN(prog.size() / 1000, fb.size() / 1000, "the same program but for its versions and times");
  Cli run = C(g, {"synprog", "run", "all", x + ".synprog"});
  EQN(run.rc, 0); EQ(at(parse(run.out), "match"), "true");
  J ci = parse(C(h, {"synprog", "import", x + ".synprog"}).out);
  EQN(D(ci, "imported"), L.size());
  EQS(GIT(h, "log", "--format=%H"), GIT(g, "log", "--format=%H"));
  EQN(D(parse(C(h, {"synprog", "import", x + ".synprog"}).out), "unchanged"), L.size());
  GIT(h, "fsck", "--strict");
  rm(d); rm(e); rm(f); rm(g); rm(h);
  std::remove((x + ".synprog").c_str());
}
TEST("store: .syn: a program of rules stored as any source, read line by line and cited at its lines; meaning-cli syn compile, check, templates, terms, run, table, query and schema") {
  const std::string d = tmp("meaning-syn-"), file = d + "-checkout.syn", bad = d + "-bad.syn", cache = d + "-cache.txt";
  OK(open(d), err());
  std::map<std::string, std::string> text;
  for (auto& s : demo_ingest()) { put(s[1], s[4]); text[s[1]] = s[4]; }
  close();
  auto C = [&](std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", d}); return cli_(a, in); };
  const std::string prog = "program checkout\n# caps on the checkout path\nrule cache_TTL(\"Checkout Service\") <= 20 minutes\nrule latency(\"Checkout Service\") <= 300 ms\n"
                           "whatif tighter\n  rule cache_TTL(\"Checkout Service\") <= 15 minutes\nexpect program mergeable\nexpect whatif tighter blocked\n";
  write_file(file, prog);
  // compile: each line as the analyzer reads it; no store is opened
  Cli c = cli_({"syn", "compile", file});
  EQN(c.rc, 0, c.err);
  EQS(c.out, file + ": program checkout, workspace main\n3\trule\tCache TTL of Checkout Service must not exceed 20 minutes.\n"
             "4\trule\tLatency of Checkout Service must not exceed 300 ms.\n5\twhatif tighter\n6\t  rule\tCache TTL of Checkout Service must not exceed 15 minutes.\n"
             "7\texpect program mergeable\n8\texpect whatif tighter blocked\n");
  EQS(cli_({"syn", "compile", "-"}, prog).out.substr(0, 40), "syn/checkout.syn: program checkout, work");
  write_file(bad, "rule latency(svc) <= 3 ms\nbudget latency(\"X\") >= 3 ms\n");
  Cli b = cli_({"syn", "compile", bad});
  EQN(b.rc, 1);
  OK(b.err.rfind(bad + ":1: unknown entity svc: declare it ", 0) == 0 && contains(b.err, "\n" + bad + ":2: a budget is a cap: write <="), b.err);
  // check: before it is stored, the program would bring the reviewed 30-minute TTL's breach into the gate, so its expect fails
  Cli k1 = C({"syn", "check", "--ref", "rules/checkout.syn", file});
  EQN(k1.rc, 1);
  const J j1 = parse(k1.out);
  EQ(at(j1, "program.mergeable"), "false"); EQ(map(at(j1, "results.expects"), [](const J& x) { return at(x, "pass"); }), "[false, true]");
  // stored as a source (its ref ends in .syn): its statements are the lines' readings, cited at their lines
  EQN(C({"put", "rules/checkout.syn", file}).rc, 0);
  const J g = parse(C({"get", "rules/checkout.syn"}).out);
  EQ(map(at(g, "table.claims"), [](const J& s) { return arr({at(s, "provenance.line"), at(s, "provenance.offset"), at(s, "provenance.length")}); }), "[[3, 45, 48], [4, 94, 42]]");
  EQS(prog.substr(45, 48), "rule cache_TTL(\"Checkout Service\") <= 20 minutes");
  const J v = parse(C({"reason", "rule_violations"}).out);
  EQ(map(filter(at(v, "violations"), [](const J& x) { return S(x, "rule.source_ref") == "rules/checkout.syn"; }), [](const J& x) { return arr({at(x, "certainty"), at(x, "rule.text"), at(x, "rule.provenance.line")}); }),
     "[['definite', '" + token("Cache TTL of Checkout Service must not exceed 20 minutes.") + "', 3]]");  // the store holds its wording token
  // checked again as what put would store (the ref it is stored at): nothing new comes in, so it passes
  Cli k2 = C({"syn", "check", "--ref", "rules/checkout.syn", file});
  EQN(k2.rc, 0, k2.out.substr(0, 400));
  EQ(at(parse(k2.out), "program.introduced"), "[]");
  // a what-if that edits a source needs its text (the store keeps none): --source REF=FILE
  write_file(cache, text["demo/cache"]);
  write_file(d + "-marcus.syn", "whatif marcus30\n  edit demo/cache \"a 10-minute Redis cache\" -> \"a 30-minute Redis cache\"\nexpect whatif marcus30 blocked\n");
  Cli m0 = C({"syn", "check", d + "-marcus.syn"});
  EQN(m0.rc, 1); OK(re(S(parse(m0.out), "issues.0.message"), "^edit demo/cache: its text was not given"), m0.out.substr(0, 300));
  Cli m1 = C({"syn", "check", "--source", "demo/cache=" + cache, d + "-marcus.syn"});
  EQN(m1.rc, 0, m1.out.substr(0, 400));
  EQS(S(parse(m1.out), "ref"), d + "-marcus.syn");  // by default, the FILE's path
  EQN(C({"syn", "check"}).rc, 2);
  EQN(C({"syn", "check", "--source", "nofile", d + "-marcus.syn"}).rc, 2);
  // templates: the rule builder's, as .syn programs
  Cli t = cli_({"syn", "templates"});
  EQN(t.rc, 0);
  OK(contains(t.out, "# ttft-budget: p99 TTFT budget (Inference)\nworkspace inference\nbudget p99_TTFT(\"Llama Server\") <= 200 ms headroom 10%\n"), t.out);
  OK(contains(t.out, "# throughput-floor: Decode throughput floor (Inference)\nworkspace inference\nrule decode_throughput(\"Llama Server\") > 1,000 tokens/s where phase = decode\n"), t.out);
  // terms: each statement typed by its structure; two wordings of one figure share its slot (no store is opened)
  const std::string terms = d + "-terms.txt";
  write_file(terms, "Latency of Checkout Service is 200 ms.\nCheckout Service latency is 250 ms.\nReport Tool is deprecated.\n");
  Cli tm = cli_({"syn", "terms", terms});
  EQN(tm.rc, 0, tm.err);
  EQS(tm.out, "1\texact\tvalue(Checkout Service) latency\tid=483c5fb8ba9e\tLatency of Checkout Service is 200 ms.\n"
              "2\ttyped\tvalue(Checkout Service) latency\tid=676d5364073d\tCheckout Service latency is 250 ms.\n"
              "3\tprose\t-\t-\tReport Tool is deprecated.\n3 statements: 1 exact, 1 typed, 0 partial, 1 prose\n");
  EQN(cli_({"syn", "terms"}).rc, 2);
  // run and table: the code of a source (step 8): an expression's value and type, a kernel's rows and circuit
  const std::string code = d + "-code.syn";
  write_file(code, "enum Light = red | amber | green\nkernel go(light: Light, emergency: bool) -> bool\n  if emergency then return false\n  light == green\n");
  Cli rn = cli_({"syn", "run", code, "go(green, false)"});
  EQN(rn.rc, 0, rn.err);
  EQS(rn.out, "true\tbool\n");
  Cli tb = cli_({"syn", "table", code, "go"});
  EQN(tb.rc, 0, tb.err);
  EQS(tb.out, "0\tlight=\"red\", emergency=false\tfalse\n1\tlight=\"amber\", emergency=false\tfalse\n2\tlight=\"green\", emergency=false\ttrue\n"
              "4\tlight=\"red\", emergency=true\tfalse\n5\tlight=\"amber\", emergency=true\tfalse\n6\tlight=\"green\", emergency=true\tfalse\n"
              "kernel go: 3 bits in, 1 out; 8 patterns (2 outside its domain); 1 monomials at polarity 0x5 (4 with none complemented), 4 qubits\n");
  Cli unk = cli_({"syn", "run", code, "go(blue, false)"});
  EQN(unk.rc, 1);
  EQS(unk.err, "unknown name blue");
  Cli cc = cli_({"syn", "compile", code});
  EQN(cc.rc, 0, cc.err);
  OK(contains(cc.out, "1\tenum Light (2 bits)\n2\tkernel go(light: Light, emergency: bool) -> bool · 3 bits in, 1 out\n"), cc.out);
  // query: a file's rules (step 9) run on the branch's knowledge, with the file's own claims among it
  const std::string rules = d + "-rules.syn";
  write_file(rules, "program deps\nentity a \"Alpha Service\"\nclaim depends_on(a, \"Beta DB\")\ninput rel relation\nrel dep(a: str, b: str)\n"
                    "derive dep(a, b) when relation(subj: a, pred: \"depends_on\", obj: b, negation: \"\", current: true)\n"
                    "rel reach(a: str, b: str)\nderive reach(a, b) when dep(a, b)\nderive reach(a, c) when reach(a, b), dep(b, c)\n");
  Cli rc = cli_({"syn", "compile", rules});
  EQN(rc.rc, 0, rc.err);
  OK(contains(rc.out, "\n4\tinput rel relation(edge: int, id: str, subj: str, pred: str, obj: str, negation: str, source: str, ctx: str, time: int, seq: int, current: bool)\n"
                      "5\trel dep(a: str, b: str) · 1 rule\n7\trel reach(a: str, b: str) · 2 rules\n"), rc.out);
  Cli q = C({"syn", "query", rules});
  EQN(q.rc, 0, q.err);
  EQS(q.out, "relation\t27\ndep\t6\nreach\t14\n3 rules in 2 strata: 4 rounds, 20 tuples derived\n");  // the demo's cycle: Checkout -> Payment Gateway -> Ledger DB -> Checkout
  Cli qd = C({"syn", "query", rules, "dep"});
  EQN(qd.rc, 0, qd.err);
  EQS(qd.out, "a=\"Alpha Service\"\tb=\"Beta DB\"\na=\"Archive Job\"\tb=\"Payment Gateway\"\na=\"Checkout Service\"\tb=\"Payment Gateway\"\n"
              "a=\"Ledger DB\"\tb=\"Checkout Service\"\na=\"Payment Gateway\"\tb=\"Ledger DB\"\na=\"Report Tool\"\tb=\"Legacy Billing\"\ndep: 6 tuples\n");
  // use reason: src/reason.syn's relations in a file's scope, one of them its own (override); the demo's dependency cycle
  const std::string reasons = d + "-reason.syn";
  write_file(reasons, "program walks\nuse reason\noverride rel walkable(edge: int)\nderive walkable(e) when relation(edge: e, negation: \"\", current: true)\n");
  Cli uc = cli_({"syn", "compile", reasons});
  EQN(uc.rc, 0, uc.err);
  OK(contains(uc.out, "\n2\tuse reason · src/reason.syn; overrides rel walkable (line 3)\n3\trel walkable(edge: int) · 1 rule\n"), uc.out);
  OK(!contains(uc.out, "kernel pair"), uc.out);  // the library's own declarations are not the file's
  Cli uq = C({"syn", "query", reasons, "cycle"});
  EQN(uq.rc, 0, uq.err);
  EQS(uq.out, "member=\"Checkout Service\"\tcomponent=\"Checkout Service\"\nmember=\"Ledger DB\"\tcomponent=\"Checkout Service\"\n"
              "member=\"Payment Gateway\"\tcomponent=\"Checkout Service\"\ncycle: 3 tuples\n");
  Cli qn = C({"syn", "query", rules, "nope"});
  EQN(qn.rc, 1);
  EQS(qn.err, "no relation nope in the source");
  write_file(bad, "rel r(a: str)\nderive r(x)\n");
  Cli qb = C({"syn", "query", bad});
  EQN(qb.rc, 1);
  EQS(qb.err, bad + ":2: x is not bound: a rule's names are bound by the relations before it in its body, or by let");
  EQN(C({"syn", "query"}).rc, 2);
  // emit: the file's statements as a .syn program, each line read back as the statement it states (no store is opened)
  Cli em = cli_({"syn", "emit", terms});
  EQN(em.rc, 0, em.err);
  EQS(em.out, "# " + terms + " as .syn (syn emit): 2 typed line(s), 1 text line(s), 0 question(s)\nprogram " + terms.substr(terms.rfind('/') + 1, terms.size() - terms.rfind('/') - 5) +
              "\nentity checkout_service : service \"Checkout Service\"\n\nclaim latency(checkout_service) = 200 ms conf 0.8  # line 1\n"
              "claim latency(checkout_service) = 250 ms conf 0.8  # line 2\ntext \"Report Tool is deprecated.\"  # line 3\n");
  const std::string emitted = d + "-terms.syn";
  Cli ew = cli_({"syn", "emit", terms, emitted});
  EQN(ew.rc, 0, ew.err);
  EQS(ew.out, "wrote " + emitted + ": 3 statement(s), 2 typed line(s), 1 text line(s), 0 question(s); 3 of 3 line(s) read back\n");
  std::string back;
  OK(cli::read_file(emitted, back) && back == em.out);
  Cli ec = cli_({"syn", "compile", emitted});
  EQN(ec.rc, 0, ec.err);
  OK(contains(ec.out, "\tclaim\tLatency of Checkout Service is 250 ms.\n") && contains(ec.out, "\ttext\tReport Tool is deprecated.\n"), ec.out);
  EQN(cli_({"syn", "emit"}).rc, 2);
  // schema: the branch's knowledge by its structure. The store keeps no text, so no statement is exact or typed by its
  // wording; its entities, units and the figures that disagree come from the tables.
  Cli sc = C({"syn", "schema"});
  EQN(sc.rc, 0, sc.err);
  const J sj = parse(sc.out);
  EQ(arr({at(sj, "tiers.exact"), at(sj, "tiers.typed")}), "[0, 0]");
  OK(contains(sc.out, "{\"name\":\"Checkout Service\",\"type\":\"service\","), sc.out.substr(0, 400));
  EQ(map(filter(at(sj, "disagreements"), [](const J& x) { return S(x, "attribute") == "latency"; }), [](const J& x) { return at(x, "entity"); }), "['Checkout Service']");
  // synprog syn: the branch's program as .syn, from its tables. The emitted program, put in the store, comes back: each
  // typed line (its statement keeps its term) as a typed line, its text line a comment with its wording token.
  EQN(C({"put", "emit/terms.syn", emitted}).rc, 0);
  const std::string exported = d + "-prog.synprog", decompiled = d + "-prog.syn";
  EQN(C({"synprog", "export", exported}).rc, 0);
  Cli sy = C({"synprog", "syn", "--ref", "emit/terms.syn", exported});
  EQN(sy.rc, 0, sy.err);
  OK(re(sy.out, "^# emit/terms.syn at [0-9a-f]{40} as .syn \\(synprog syn\\): 2 typed line\\(s\\), 0 text line\\(s\\), 0 question\\(s\\), 1 statement\\(s\\) without words\nprogram terms\n"), sy.out);
  OK(contains(sy.out, "\nentity checkout_service : service \"Checkout Service\"\n\nclaim latency(checkout_service) = 200 ms conf 0.8  # line 5\n"
                      "claim latency(checkout_service) = 250 ms conf 0.8  # line 6\n# line 7: #"), sy.out);
  OK(re(sy.out, "# line 7: #[0-9a-f]{12}, a claim, conf 0.8, about Report Tool\n$"), sy.out);
  Cli sw = C({"synprog", "syn", exported, decompiled});
  EQN(sw.rc, 0, sw.err);
  OK(sw.out.rfind("wrote " + decompiled + ": ", 0) == 0 && re(sw.out, ": [0-9]+ source\\(s\\), [0-9]+ statement\\(s\\): [0-9]+ typed line\\(s\\), [0-9]+ text line\\(s\\), [0-9]+ without words; ([0-9]+) of \\1 line\\(s\\) read back\n$"), sw.out);
  std::string whole;
  OK(cli::read_file(decompiled, whole) && contains(whole, sy.out), "the file holds each source's program, emit/terms.syn's among them");
  EQN(C({"synprog", "syn", "--ref", "nope", exported}).rc, 1);
  EQN(C({"synprog", "syn"}).rc, 2);
  rm(d);
  for (auto& f : {file, bad, cache, d + "-marcus.syn", terms, emitted, exported, decompiled}) remove(f.c_str());
}

// A language server session: its messages framed as the protocol frames them, and the answers read back in order.
std::string lsp_msg(const std::string& body) { return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body; }
std::vector<J> lsp_read(const std::string& out) {
  std::vector<J> v;
  for (size_t i = 0; i < out.size();) {
    const size_t h = out.find("\r\n\r\n", i);
    if (h == std::string::npos || out.compare(i, 16, "Content-Length: ") != 0) break;
    const size_t n = strtoul(out.c_str() + i + 16, nullptr, 10);
    v.push_back(parse(out.substr(h + 4, n)));
    i = h + 4 + n;
  }
  return v;
}
TEST("store: meaning-cli syn lsp: a language server over stdio, from syn.edit: diagnostics as typed, hover, completion from the knowledge, definition, references, symbols; a save checks on the store's knowledge") {
  const std::string d = tmp("meaning-lsp-"), none = tmp("meaning-lsp-none-");
  EQN(cli_({"--repo", d, "put", "arch", "-"}, ARCH).rc, 0);
  const std::string uri = "file://" + d + "/prog.syn", td = "{\"textDocument\":{\"uri\":" + quote(uri) + "}";
  const std::string prog =
      "program checkout\n"
      "entity cs : service \"Checkout Service\"\n"
      "entity ledger \"Ledger DB\"\n"
      "rule latency(cs) <= 300 ms\n"
      "claim depends_on(cs, ledger)\n"
      "whatif tighter \"a 200 ms cap\"\n"
      "  rule latency(cs) <= 200 ms\n"
      "expect impact(ledger).*.entity has [\"Checkout Service\"]\n";
  auto req = [&](int id, const std::string& method, const std::string& params) { return lsp_msg("{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) + ",\"method\":\"" + method + "\",\"params\":" + params + "}"); };
  auto note = [&](const std::string& method, const std::string& params) { return lsp_msg("{\"jsonrpc\":\"2.0\",\"method\":\"" + method + "\",\"params\":" + params + "}"); };
  auto pos = [&](int line, int ch, const std::string& more = "") { return td + ",\"position\":{\"line\":" + std::to_string(line) + ",\"character\":" + std::to_string(ch) + "}" + more + "}"; };
  const std::string session = req(1, "initialize", "{\"capabilities\":{}}") + note("initialized", "{}") +
      note("textDocument/didOpen", "{\"textDocument\":{\"uri\":" + quote(uri) + ",\"languageId\":\"syn\",\"version\":1,\"text\":" + quote(prog) + "}}") +
      req(2, "textDocument/hover", pos(3, 14)) + req(3, "textDocument/completion", pos(3, 13)) + req(4, "textDocument/definition", pos(6, 16)) +
      req(5, "textDocument/references", pos(1, 8, ",\"context\":{\"includeDeclaration\":true}")) + req(6, "textDocument/documentSymbol", td + "}") +
      note("textDocument/didChange", "{\"textDocument\":{\"uri\":" + quote(uri) + ",\"version\":2},\"contentChanges\":[{\"text\":" + quote(prog + "rule latency(svc) <= 3 ms\n") + "}]}") +
      note("textDocument/didSave", td + ",\"text\":" + quote(prog + "expect impact(ledger).*.entity has [\"Nope\"]\n") + "}") +
      req(7, "textDocument/formatting", td + "}") + req(8, "shutdown", "null") + note("exit", "{}");
  Cli s = cli_({"--repo", d, "syn", "lsp"}, session);
  EQN(s.rc, 0, s.err);
  const std::vector<J> r = lsp_read(s.out);
  EQN(r.size(), 11);
  EQ(arr({at(r[0], "id"), at(r[0], "result.capabilities.positionEncoding"), at(r[0], "result.capabilities.textDocumentSync.change"), at(r[0], "result.capabilities.hoverProvider"),
          at(r[0], "result.capabilities.definitionProvider"), at(r[0], "result.capabilities.referencesProvider"), at(r[0], "result.capabilities.documentSymbolProvider"), at(r[0], "result.serverInfo.name")}),
     "[1, 'utf-16', 1, true, true, true, true, 'meaning-cli syn lsp']");
  // Opened: checked on the store's knowledge too, and clean.
  EQ(arr({at(r[1], "method"), at(r[1], "params.diagnostics")}), "['textDocument/publishDiagnostics', []]");
  EQS(S(r[1], "params.uri"), uri);
  EQ(arr({at(r[2], "id"), at(r[2], "result.contents.kind"), at(r[2], "result.range")}), "[2, 'markdown', { start: { line: 3, character: 13 }, end: { line: 3, character: 15 } }]");
  OK(re(S(r[2], "result.contents.value"), "^\\*\\*entity\\*\\* `cs` \"Checkout Service\" : service: used 4 time\\(s\\) here; 2 statement\\(s\\) of the knowledge name it$"), S(r[2], "result.contents.value"));
  const J& items = at(r[3], "result.items");
  EQ(arr({at(r[3], "result.isIncomplete"), at(items.a[0], "label"), at(items.a[0], "kind"), at(items.a[0], "textEdit")}),
     "[false, 'cs', 6, { range: { start: { line: 3, character: 13 }, end: { line: 3, character: 13 } }, newText: 'cs' }]");
  OK(std::any_of(items.a.begin(), items.a.end(), [](const J& i) { return S(i, "label") == "\"Ledger DB\"" && S(i, "detail").find("in the knowledge") != std::string::npos; }), js(items));
  EQ(at(r[4], "result.range"), "{ start: { line: 1, character: 7 }, end: { line: 1, character: 9 } }");
  EQS(S(r[4], "result.uri"), uri);
  EQ(map(at(r[5], "result"), [](const J& l) { return arr({at(l, "range.start.line"), at(l, "range.start.character"), at(l, "range.end.character")}); }),
     "[[1, 7, 9], [3, 13, 15], [4, 17, 19], [6, 15, 17], [7, 36, 54]]");
  EQ(map(at(r[6], "result"), [](const J& x) { return arr({at(x, "name"), at(x, "kind"), map(at(x, "children"), [](const J& c) { return at(c, "name"); })}); }),
     "[['checkout', 2, []], ['cs', 14, []], ['ledger', 14, []], ['tighter', 12, ['rule latency(cs) <= 200 ms']], ['rule latency(cs) <= 300 ms', 7, []],"
     " ['claim depends_on(cs, ledger)', 7, []], ['expect impact(ledger).*.entity has [\"Checkout Service\"]', 17, []]]");
  EQ(at(at(r[6], "result").a[3], "range"), "{ start: { line: 5, character: 0 }, end: { line: 6, character: 100000 } }");
  // Typed: the problem at its token. Saved: the check on the store's knowledge, its failed expect at its line.
  EQ(map(at(r[7], "params.diagnostics"), [](const J& x) { return arr({at(x, "range"), at(x, "severity"), at(x, "message")}); }),
     "[[{ start: { line: 8, character: 13 }, end: { line: 8, character: 16 } }, 1, 'unknown entity svc: declare it (entity svc \"Name\") or write its name in quotes']]");
  EQ(map(at(r[8], "params.diagnostics"), [](const J& x) { return arr({at(x, "range.start.line"), at(x, "severity"), at(x, "message")}); }),
     "[[8, 2, 'expect fails on the store\\'s knowledge: got [\"Checkout Service\"], want [\"Nope\"]']]");
  EQ(arr({at(r[9], "id"), at(r[9], "error.code")}), "[7, -32601]");
  EQ(arr({at(r[10], "id"), at(r[10], "result")}), "[8, null]");
  // An exit before shutdown is exit code 1. Without a store there is no knowledge, and none is created: the completions are
  // the program's own entities, by ID and by name.
  EQN(cli_({"--repo", d, "syn", "lsp"}, req(1, "initialize", "{}") + note("exit", "{}")).rc, 1);
  Cli n = cli_({"--repo", none, "syn", "lsp"}, note("textDocument/didOpen", "{\"textDocument\":{\"uri\":" + quote(uri) + ",\"text\":" + quote(prog) + "}}") +
                                                 req(2, "textDocument/completion", pos(3, 13)) + req(3, "shutdown", "null") + note("exit", "{}"));
  EQN(n.rc, 0, n.err);
  const std::vector<J> rn = lsp_read(n.out);
  EQN(rn.size(), 3);
  EQ(map(at(rn[1], "result.items"), [](const J& i) { return at(i, "label"); }), "['cs', 'ledger', '\"Checkout Service\"', '\"Ledger DB\"']");
  std::string head;
  OK(!cli::read_file(none + "/.git/HEAD", head), "the language server created a store");
  // syn check --strategies: the classical and QPU strategies agree, line by line.
  write_file(d + "-prog.syn", prog);
  Cli ck = cli_({"--repo", d, "syn", "check", "--strategies", d + "-prog.syn"});
  EQN(ck.rc, 0, ck.err + ck.out.substr(0, 400));
  const J kj = parse(ck.out);
  EQ(arr({at(kj, "strategies.agree"), map(at(kj, "strategies.ran"), [](const J& x) { return at(x, "name"); }), at(kj, "strategies.compared")}), "[true, ['classical', 'qpu'], 4]");
  rm(d); rm(none);
  remove((d + "-prog.syn").c_str());
}

TEST("store: meaning-cli synprog: export grows with the branch (the earlier file its start), import, inspect, run, verify, disasm (named blades, --circuits, --raw) and asm (--check), demo, codecs") {
  const std::string d = tmp("meaning-sync-"), e = tmp("meaning-sync2-"), file = d + "-prog.synprog", file2 = d + "-prog2.synprog";
  auto C = [&](const std::string& repo, std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", repo}); return cli_(a, in); };
  const auto demo = demo_ingest();
  for (size_t i = 0; i < 12; i++) EQN(C(d, {"put", demo[i][1]}, demo[i][4]).rc, 0);
  Cli ex = C(d, {"synprog", "export", file});
  EQN(ex.rc, 0, ex.err);
  std::string before;
  OK(cli::read_file(file, before));
  for (size_t i = 12; i < demo.size(); i++) EQN(C(d, {"put", demo[i][1]}, demo[i][4]).rc, 0);
  EQN(C(d, {"synprog", "export", file2}).rc, 0);
  std::string after;
  OK(cli::read_file(file2, after));
  OK(after.size() > before.size() && after.compare(0, before.size(), before) == 0, "the program grows at its end");
  Cli in = C(d, {"synprog", "inspect", file2});
  EQN(in.rc, 0); EQS(S(parse(in.out), "header.magic"), "SYNP");
  Cli ru = C(d, {"synprog", "run", "all", "--max-pipeline-bytes", "8192", file2});
  EQN(ru.rc, 0, ru.out.substr(0, 400) + ru.err);
  OK(D(parse(ru.out), "modes.1.dispatch.chunks") > 1, "a small cap: several chunks");
  EQN(C(d, {"synprog", "verify", file2}).rc, 0);
  EQN(C(d, {"synprog", "parity", file2}).rc, 0);
  // The store's program as text (.syna) and back: the exported bytes again, from a file or stdin; bad text refused at its line.
  const std::string syna = d + "-prog.syna", back = d + "-back.synprog";
  Cli da = C(d, {"synprog", "disasm", file2, syna});
  EQN(da.rc, 0, da.err);
  std::string text;
  OK(cli::read_file(syna, text));
  OK(starts(text, "; synaptic assembly") && contains(text, "\n.program format=" + std::to_string(syn::kVersion) + " profile=synaptic-compact deflate=true ") && contains(text, " derived=materialize "), text.substr(0, 300));
  EQS(C(d, {"synprog", "disasm", file2}).out, text);
  Cli as = C(d, {"synprog", "asm", syna, back});
  EQN(as.rc, 0, as.err);
  OK(contains(as.out, "wrote " + std::to_string(after.size()) + " bytes to " + back), as.out);
  std::string rt;
  OK(cli::read_file(back, rt) && rt == after, "asm gives back the exported bytes");
  OK(C(d, {"synprog", "asm", "-"}, text).out == after, "asm from stdin to stdout");
  Cli bad = C(d, {"synprog", "asm", "-"}, text.substr(0, text.find(".segment")) + "  META \"a\" \"b\"\n");
  EQN(bad.rc, 1);
  OK(contains(bad.err, "line 3: an op before the first .segment"), bad.err);
  EQN(C(d, {"synprog", "disasm"}).rc, 2);
  // Named blades in the text; with --circuits each item's circuit as comments; asm --check runs the program and its circuits.
  OK(contains(text, "\n    BASIS [") && contains(text, "\n    BLADE_ADD 1 e["), text.substr(0, 300));
  Cli dc = C(d, {"synprog", "disasm", "--circuits", file2});
  EQN(dc.rc, 0, dc.err);
  OK(contains(dc.out, "\n    ; circuit: source, ") && contains(dc.out, "  ; mcp(pi"), dc.out.substr(0, 300));
  OK(C(d, {"synprog", "asm", "-"}, dc.out).out == after, "the commented text gives back the same bytes");
  Cli dr = C(d, {"synprog", "disasm", "--raw", file2});
  EQN(dr.rc, 0, dr.err);
  OK(!contains(dr.out, "e[") && C(d, {"synprog", "asm", "-"}, dr.out).out == after, "the raw text gives back the same bytes");
  Cli ck = C(d, {"synprog", "asm", "--check", syna});
  EQN(ck.rc, 0, ck.err + ck.out.substr(0, 300));
  OK(starts(ck.out, "{\"run\":true,\"problems\":[],\"circuits\":{") && contains(ck.out, "\"ok\":true}"), ck.out.substr(0, 300));
  EQN(C(d, {"synprog", "disasm", "--check", file2}).rc, 2);
  EQN(C(d, {"synprog", "asm", "--raw", syna}).rc, 2);
  std::remove(syna.c_str()); std::remove(back.c_str());
  EQN(D(parse(C(e, {"synprog", "import", file}).out), "imported"), 12);
  EQN(C(e, {"synprog", "verify", file2}).rc, 1);  // the branch lacks its last segments
  EQN(D(parse(C(e, {"synprog", "import", file2}).out), "imported"), demo.size() - 12);
  EQN(C(e, {"synprog", "verify", file2}).rc, 0);
  Cli js_ = C(e, {"synprog", "export", "--profile", "synaptic-compact", "--json"});
  EQS(S(parse(js_.out), "profile"), "synaptic-compact");
  EQN(C(e, {"synprog", "export", "--profile", "sideways"}).rc, 2);
  EQN(C(e, {"synprog", "export", "--frames", "drop_frames"}).rc, 2);
  EQN(C(e, {"synprog", "append", file}).rc, 2);
  Cli dm = C(e, {"synprog", "demo"});
  EQN(dm.rc, 0, dm.out.substr(0, 600));
  Cli cd = C(d, {"synprog", "codecs", "demo", "--no-runs", "--variants", "synaptic-compact,synaptic-compact format-2"});
  EQN(cd.rc, 0, cd.out.substr(0, 400) + cd.err);
  EQN(at(parse(cd.out), "variants").a.size(), 2);
  EQN(C(d, {"synprog", "codecs", "branch"}).rc, 2);  // the store has no text to compile variants from
  EQN(C(d, {"synprog", "codecs", "sideways"}).rc, 2);
  rm(d); rm(e);
  std::remove(file.c_str()); std::remove(file2.c_str());
}

// meaning-cli ingest: inputs streamed (src/stream.cpp) into the branch's program; the index says where each part sits.
TEST("store: meaning-cli ingest: a document and datasets-server answers streamed part by part into the program; the index places each part; bad input refused") {
  const std::string d = tmp("meaning-cli-ingest-"), repo = d + "/repo", doc = d + "/doc.txt", idx = d + "/index.jsonl", rows = d + "/rows.json";
  std::string text;
  for (int i = 0; i < 12; i++) text += "Part " + std::to_string(i) + ". " + ARCH + "\n\n";
  write_file(doc, text);
  Cli r = cli_({"--repo", repo, "ingest", "--index", idx, "--ref", "arch", "--max-segment", "512", doc});  // the store is where parts go
  EQN(r.rc, 0, r.err);
  J s = parse(r.out);
  EQN(D(s, "documents"), 1);
  OK(D(s, "parts") > 2, r.out);
  EQN(D(s, "bytes"), text.size());
  EQN(D(s, "store.stored"), D(s, "parts"));
  OK(D(s, "peak_held") > 0 && D(s, "peak_held") <= (16 + 2) * 512, r.out);
  std::string ix;
  cli::read_file(idx, ix);
  const auto il = nonempty(ix);
  EQN(il.size(), D(s, "parts") + 1);  // a line per part, then the document's
  std::string back;
  for (size_t i = 0; i + 1 < il.size(); i++) {
    J p = parse(il[i]);
    char k[32];
    snprintf(k, sizeof k, "arch#p%05zu", i);
    EQS(S(p, "part"), k);
    EQN(D(p, "base_offset"), back.size());
    EQN(D(p, "base_line"), 1 + std::count(back.begin(), back.end(), '\n'));
    const std::string part = text.substr(back.size(), (size_t)D(p, "bytes"));
    const J g = parse(cli_({"--repo", repo, "get", k}).out);
    EQS(S(g, "sha1"), rec::sha1_hex(part), std::string(k) + ": its register holds the part's SHA-1");
    EQS(S(g, "commit"), S(p, "commit"), k);
    back += part;
  }
  OK(back == text, "the parts are the document");
  J dl = parse(il.back());
  EQS(S(dl, "document"), "arch");
  EQS(S(dl, "sha1"), rec::sha1_hex(text));
  EQN(D(dl, "parts"), il.size() - 1);
  // datasets-server answers: each row's text a document R/<row_idx>, its other fields in the index
  write_file(rows, "{\"rows\":[{\"row_idx\":0,\"row\":{\"text\":" + jquote(ARCH) + ",\"id\":\"u0\",\"token_count\":30}},{\"row_idx\":5,\"row\":{\"text\":\"Ledger DB uses Disk\\u00e9.\",\"id\":\"u5\"}}]}");
  Cli rr = cli_({"--repo", repo, "ingest", "--rows", "--ref", "fw", "--index", idx, rows});
  EQN(rr.rc, 0, rr.err);
  EQN(D(parse(rr.out), "documents"), 2);
  EQN(D(parse(rr.out), "answers"), 1);
  cli::read_file(idx, ix);
  OK(contains(ix, "{\"document\":\"fw/5\",\"doc\":1,\"bytes\":22,\"lines\":1,\"parts\":1,\"sha1\":\"" + rec::sha1_hex("Ledger DB uses Disk\xc3\xa9.") + "\",\"meta\":{\"id\":\"u5\"}}"), ix);
  EQS(S(parse(cli_({"--repo", repo, "get", "fw/5"}).out), "sha1"), rec::sha1_hex("Ledger DB uses Disk\xc3\xa9."));
  write_file(rows, "{\"rows\":[{\"row_idx\":0,\"row\":{\"text\":\"Ledger DB uses Di");
  Cli tr = cli_({"--repo", repo, "ingest", "--rows", rows});
  EQN(tr.rc, 1);
  OK(re(tr.err, "truncated"), tr.err);
  // usage errors, and the capsule options and commands, which are gone
  EQN(cli_({"--repo", repo, "ingest", "--ref", "x", doc, doc}).rc, 2);
  EQN(cli_({"--repo", repo, "ingest", "--frobnicate", doc}).rc, 2);
  for (const char* gone : {"--out", "--wire", "--commit", "--time"}) EQN(cli_({"--repo", repo, "ingest", gone, "x", doc}).rc, 2, gone);
  EQN(cli_({"--repo", repo, "ingest", d + "/nope.txt"}).rc, 1);
  for (const char* gone : {"verify-capsules", "rehydrate"}) EQN(cli_({"--repo", repo, gone, doc}).rc, 2, gone);
  rm(d);
}


// Streams documents into the store as meaning.js's store.ingest does, `chunk` bytes at a time; the summary (or null).
J ingest(const std::vector<std::pair<std::string, std::string>>& docs, const std::string& options, size_t chunk = 100) {
  if (store_ingest_begin(options.c_str()) < 0) return J();
  for (auto& d : docs) {
    if (store_ingest_doc(d.first.c_str()) < 0) return J();
    for (size_t i = 0; i < d.second.size(); i += chunk) store_ingest_chunk(d.second.data() + i, (int)std::min(chunk, d.second.size() - i));
    store_ingest_doc_end("");
  }
  const char* p = store_ingest_end();
  return p ? parse(p) : J();
}

TEST("store: ingest: documents streamed into the branch's program part by part, each part a version of its own, compiled into commits in batches and dropped; again is unchanged") {
  const std::string d = tmp("meaning-ingest-");
  OK(open(d), err());
  std::string text;
  for (int i = 0; i < 40; i++) text += "Part " + std::to_string(i) + ". " + ARCH + "\n\n";
  const std::string note = "Ledger DB depends on Archive Store.";
  J s = ingest({{"arch", text}, {"notes/a", note}}, "{\"max_segment\":512,\"commit_bytes\":1024}");
  EQN(D(s, "documents"), 2);
  const size_t parts = (size_t)D(s, "parts");
  OK(parts > 4, jstr(s));
  EQN(D(s, "stored"), parts); EQN(D(s, "unchanged"), 0); EQN(D(s, "bytes"), text.size() + note.size());
  EQN(D(s, "max_segment"), 512); EQN(D(s, "commit_bytes"), 1024); EQN(D(s, "listed"), parts);
  const J& commits = at(s, "commits");
  OK(commits.a.size() > 1 && commits.a.size() < parts, "parts are committed together, " + std::to_string(commits.a.size()) + " commits");
  EQS(S(s, "head"), version_in(d, "HEAD"));
  EQS(commits.a.back().s, S(s, "head"));
  EQN(std::stoul(GIT(d, "rev-list", "--count", "HEAD")), commits.a.size());
  EQN(lines(GIT(d, "ls-tree", "-r", "--name-only", "HEAD")).size(), 3 * commits.a.size() + 2);  // a segment, its tables and a directory run per commit
  GIT(d, "fsck", "--strict");
  OK(re(GIT(d, "log", "-1", "--format=%s", "HEAD~1"), "^meaning: [0-9]+ sources: arch#p[0-9]{5} \\.\\. arch#p[0-9]{5}$"));
  // Each part is a version of its own ref: its register has the part's SHA-1 and bytes, at its commit's version.
  uint64_t off = 0;
  for (size_t i = 0; i + 1 < parts; i++) {
    char k[32];
    snprintf(k, sizeof k, "arch#p%05zu", i);
    const J& c = at(s, "parts_list." + std::to_string(i));
    EQS(S(c, "part"), k); EQS(S(c, "ref"), "arch"); EQN(D(c, "index"), i); EQN(D(c, "base_offset"), off);
    const std::string part = text.substr(off, (size_t)D(c, "bytes"));
    EQS(S(c, "sha1"), rec::sha1_hex(part), k);
    const J reg = get(k);
    EQS(S(reg, "sha1"), rec::sha1_hex(part), k); EQS(S(reg, "commit"), S(c, "commit"), k);
    EQN(log(k).size(), 1);
    OK(includes(commits, S(c, "commit")), S(c, "commit"));
    off += part.size();
  }
  EQN(off, text.size());  // the parts are the document
  EQS(S(get("notes/a"), "sha1"), rec::sha1_hex(note));
  EQS(S(s, "parts_list." + std::to_string(parts - 1) + ".part"), "notes/a");
  OK(!contains(all_objects(d), "Part 17. "), "no text in the repository");
  // The program verifies; the reasoner loads the ingested parts like any other versions.
  EQ(at(syn_read("verify", program()), "ok"), "true"); same_sources(program(), "line 1260");
  EQN(D(reason_load(), "sources"), parts);
  // Again: nothing new, no commit. One part changed (same length, so the cuts stay): one version, one commit.
  J again = ingest({{"arch", text}, {"notes/a", note}}, "{\"max_segment\":512,\"commit_bytes\":1024}", 7);
  EQN(D(again, "stored"), 0); EQN(D(again, "unchanged"), parts); EQN(at(again, "commits").a.size(), 0);
  OK(at(again, "head").t == 'n', jstr(again)); OK(at(again, "parts_list.0.commit").t == 'n', jstr(again));
  std::string edited = text;
  const size_t at3 = edited.find("Part 3.") + 5;
  edited[at3] = '4';
  J one = ingest({{"arch", edited}}, "{\"max_segment\":512}");
  EQN(D(one, "stored"), 1); EQN(D(one, "unchanged"), parts - 2); EQN(at(one, "commits").a.size(), 1);
  OK(re(GIT(d, "log", "-1", "--format=%s"), "^meaning: arch#p00000$"));
  // A ref that comes twice before a commit: the earlier version is committed first, so both are versions.
  J dup = ingest({{"dup", "Ledger DB uses Disk A."}, {"dup", "Ledger DB uses Disk B."}}, "");
  EQN(D(dup, "stored"), 2); EQN(at(dup, "commits").a.size(), 2);
  EQN(log("dup").size(), 2);
  EQS(S(get("dup"), "sha1"), rec::sha1_hex("Ledger DB uses Disk B."));
  // A put after an ingest goes on from its commit; a reopened store too.
  OK(is_id(put("after", "Ledger DB uses Disk C.")));
  close();
  OK(open(d), err());
  J late = ingest({{"late", "Archive Store depends on Tape."}}, "");
  EQN(D(late, "stored"), 1);
  EQ(at(syn_read("verify", program()), "ok"), "true"); same_sources(program(), "line 1283");
  // Errors: no store, calls out of order.
  close();
  EQN(store_ingest_begin(""), -1);
  OK(open(d), err());
  EQN(store_ingest_chunk("x", 1), -1);
  OK(store_ingest_end() == nullptr);
  EQN(store_ingest_begin("[1]"), -1);
  close();
  GIT(d, "fsck", "--strict");
  rm(d);
}

// Each source's latest register as list gives it, without what names its version (two stores commit the same sources as
// different versions): ref, SHA-1, bytes, lines and statements.
std::vector<std::string> source_rows(const std::vector<J>& rows) {
  std::vector<std::string> o;
  for (auto& r : rows) o.push_back(S(r, "ref") + " " + S(r, "sha1") + " " + std::to_string((long)D(r, "bytes")) + " " + std::to_string((long)D(r, "lines")) + " " + std::to_string((long)D(r, "statements")));
  return o;
}
// A git diff's paths between two revisions.
std::vector<std::string> changed(const std::string& dir, const std::string& from, const std::string& to) { return nonempty(GIT(dir, "diff", "--name-only", from, to)); }
// The shards paths are in ("" for shard 0, "s000k" for shard k), the directory's left out.
std::set<std::string> shards_in(const std::vector<std::string>& paths) {
  std::set<std::string> o;
  for (auto& p : paths) {
    if (p.compare(0, 14, "synprog/index/") == 0) continue;
    const size_t a = p.find('/'), b = p.find('/', a + 1);
    o.insert(b == std::string::npos ? "" : p.substr(a + 1, b - a - 1));
  }
  return o;
}
bool has_path(const std::vector<std::string>& v, const std::string& x) { return std::find(v.begin(), v.end(), x) != v.end(); }
std::string joined(const std::vector<std::string>& v) { return join(v, "\n"); }

TEST("store: shards: past its budget a branch keeps its sources in shard programs of their own, routed by its directory; a write compiles one shard; reads, what-if, merge, programs out and a reopen answer as one shard does") {
  const std::string one = tmp("meaning-shard-one-"), many = tmp("meaning-shard-many-");
  std::vector<std::pair<std::string, std::string>> docs(DOCS().begin(), DOCS().end());
  uint64_t total = 0;
  for (auto& d : docs) total += d.second.size();
  const uint64_t budget = total / 5 + 1;  // about five shards
  // The same documents into one shard and into several.
  OK(open(one), err());
  J s1 = ingest(docs, "{\"max_segment\":2048}");
  EQN(D(s1, "shards"), 1);
  const auto rows1 = source_rows(list());
  const std::string stats1 = jstr(reason_load()), viol1 = jstr(R("violations"));
  close();
  OK(open(many), err());
  J sn = ingest(docs, "{\"max_segment\":2048,\"shard_bytes\":" + std::to_string(budget) + "}");
  const size_t shards = (size_t)D(sn, "shards");
  OK(shards >= 4 && shards <= 7, jstr(sn));
  EQN(D(sn, "stored"), D(s1, "stored")); EQN(D(sn, "shard_bytes"), budget);
  EQN(at(sn, "commits").a.size(), shards);  // a commit adds to one shard: the shard's switch closes it
  GIT(many, "fsck", "--strict");
  // The tree: shard 0 is synprog/ itself, shard k synprog/s000k/, the directory synprog/index/; each a header and its segments.
  const auto files = lines(GIT(many, "ls-tree", "-r", "--name-only", "HEAD"));
  for (size_t k = 1; k < shards; k++) {
    char sh[32];
    snprintf(sh, sizeof sh, "synprog/s%04zu/", k);
    OK(has_path(files, std::string(sh) + "header") && has_path(files, std::string(sh) + "00000001.seg") && has_path(files, std::string(sh) + "00000001.tab"), sh);
  }
  OK(has_path(files, "synprog/header") && has_path(files, "synprog/00000001.seg") && has_path(files, "synprog/index/header"), GIT(many, "ls-tree", "-r", "--name-only", "HEAD"));
  EQN(files.size(), 4 * shards + 1);  // each shard's header, segment and its tables; the directory's header and a run per commit
  // Reads: the same sources, the same knowledge, the same violations.
  EQS(joined(source_rows(list())), joined(rows1));
  for (auto& r : list()) EQS(S(get(S(r, "ref")), "sha1"), S(r, "sha1"), S(r, "ref"));
  EQS(jstr(reason_load()), stats1);
  EQS(jstr(R("violations")), viol1);
  // A source's new version goes to its shard, a new source to the newest shard: each write adds one segment and one run.
  const std::string first = S(list().front(), "ref"), last = S(list().back(), "ref");
  OK(is_id(put(first, "Ledger DB depends on Archive Store. Archive Store uses Tape Library.")));
  auto c1 = changed(many, "HEAD~1", "HEAD");
  EQN(c1.size(), 3, join(c1, " "));  // a segment of its shard, its tables and a run of the directory
  EQN(shards_in(c1).size(), 1, join(c1, " "));
  for (auto& f : c1) OK(re(f, "^synprog/(s[0-9]{4}/)?0000000[0-9]\\.(seg|tab)$") || re(f, "^synprog/index/0000000[0-9]\\.seg$"), f);
  OK(is_id(put("zz-new", "Ledger DB depends on Billing API.")));
  auto c2 = changed(many, "HEAD~1", "HEAD");
  EQN(shards_in(c2).size(), 1, join(c2, " "));  // the newest shard (or a new one past the budget)
  OK(!shards_in(c2).count(""), join(c2, " "));
  EQS(put("zz-new", "Ledger DB depends on Billing API."), "unchanged");
  EQN(log(first).size(), 2); EQN(log("zz-new").size(), 1);
  // The same writes on one shard: the same sources and knowledge.
  OK(open(one), err());
  OK(is_id(put(first, "Ledger DB depends on Archive Store. Archive Store uses Tape Library.")));
  OK(is_id(put("zz-new", "Ledger DB depends on Billing API.")));
  const auto rows2 = source_rows(list());
  const std::string stats2 = jstr(reason_load());
  // What-if and merge: a branch that changes sources in two shards and adds one.
  EQS(branch("b"), version_in(one, "HEAD"));
  OK(is_id(put(last, "Archive Store depends on Ledger DB.", "b")));
  OK(is_id(put("zz-new", "Ledger DB depends on Billing API v2.", "b")));
  OK(is_id(put("zz-branch", "Billing API uses Ledger DB.", "b")));
  const J w1 = whatif("b");
  const J m1 = merge("b", true);
  EQ(at(m1, "merged"), "true");
  const auto rows3 = source_rows(list());
  const std::string stats3 = jstr(reason_load());
  close();
  OK(open(many), err());
  EQS(joined(source_rows(list())), joined(rows2));
  EQS(jstr(reason_load()), stats2);
  EQS(branch("b"), version_in(many, "HEAD"));
  OK(is_id(put(last, "Archive Store depends on Ledger DB.", "b")));
  OK(is_id(put("zz-new", "Ledger DB depends on Billing API v2.", "b")));
  OK(is_id(put("zz-branch", "Billing API uses Ledger DB.", "b")));
  const J wn = whatif("b");
  for (const char* k : {"sources", "conflicts", "ahead", "behind", "violations", "touched", "impact", "mergeable"}) EQS(jstr(at(wn, k)), jstr(at(w1, k)), k);
  const J mn = merge("b", true);
  EQ(at(mn, "merged"), "true"); EQN(D(mn, "taken"), D(m1, "taken"));
  EQS(joined(source_rows(list())), joined(rows3));
  EQS(jstr(reason_load()), stats3);
  EQN(lines(GIT(many, "rev-list", "--parents", "-n", "1", "HEAD"))[0].size(), 3 * 40 + 2);  // two parents
  GIT(many, "fsck", "--strict");
  // Programs out: a shard at a time (named when there are several), each verified against the branch's shard.
  OK(starts(syn_export(), "error: the branch has "), syn_export());
  const size_t now = (size_t)D(parse(syn_export("{\"shard\":0}")), "shards");
  OK(now >= shards, std::to_string(now));
  for (size_t k = 0; k < now; k++) {
    const std::string env = syn_export("{\"shard\":" + std::to_string(k) + "}");
    EQN(D(parse(env), "shard"), k);
    const J v = syn_read("verify", program_bytes(env));
    EQ(at(v, "ok"), "true", jstr(v)); EQN(D(v, "shard"), k);
  }
  OK(starts(syn_export("{\"shard\":" + std::to_string(now) + "}"), "error: no shard"), "");
  // A program is imported into a branch of one shard only.
  const J imp = import_(program_bytes(syn_export("{\"shard\":0}")));
  OK(starts(jstr(imp), "\"error: the branch has "), jstr(imp));
  // Reopened: the same.
  close();
  OK(open(many), err());
  EQS(joined(source_rows(list())), joined(rows3));
  EQS(jstr(reason_load()), stats3);
  EQS(put(last, "Archive Store depends on Ledger DB."), "unchanged");
  close();
  rm(one); rm(many);
}

// ---- the chain ----
J chain(const std::string& opts = "") { const char* p = store_chain_verify(opts.c_str()); return p ? parse(p) : str("error: " + err()); }
std::string problems(const J& v) { std::string o; for (auto& p : at(v, "problems").a) o += p.s + "\n"; return o; }
// The branch's directory runs, as read (the store open).
std::vector<syn::DirRun> dir_runs() {
  Layout L;
  std::string head;
  Dir d;
  if (!layout_at("", L, head) || !dir_of(L, d)) return {};
  return d.runs;
}
TEST("store: shards: a store written before its directory reads its sources from shard 0, and its next commit writes the directory whole") {
  const std::string d = tmp("meaning-no-dir-");
  OK(open(d), err());
  for (const char* r : {"a", "b", "c"}) OK(is_id(put(r, std::string("Service ") + r + " depends on Service Z.")), r);
  const auto before = source_rows(list());
  const std::string stats = jstr(reason_load());
  close();
  // The same program without synprog/index/, as a store before the directory wrote it.
  const std::string sh = "cd " + shq(d) + " && t=$(git ls-tree HEAD:synprog | grep -v 'index$' | git mktree) && r=$(printf '040000 tree %s\\tsynprog\\n' $t | git mktree)"
                         " && c=$(git -c user.name=e2e -c user.email=e2e@localhost commit-tree $r -p HEAD -m 'meaning: before the directory') && git update-ref HEAD $c";
  EQN(system(sh.c_str()), 0);
  EQS(GIT(d, "ls-tree", "--name-only", "HEAD:synprog"), "00000001.seg\n00000001.tab\n00000002.seg\n00000002.tab\n00000003.seg\n00000003.tab\nheader");
  OK(open(d), err());
  EQS(joined(source_rows(list())), joined(before));
  EQS(jstr(reason_load()), stats);
  EQS(put("b", "Service b depends on Service Z."), "unchanged");
  OK(is_id(put("d", "Service d depends on Service Z.")));
  EQN(lines(GIT(d, "ls-tree", "--name-only", "HEAD:synprog/index")).size(), 5);  // the three versions before it, then its own
  EQN(log("a").size(), 1); EQN(list().size(), 4);
  // Its own run is the chain's genesis: it links to the three before it and records shard 0 whole.
  const J v = chain();
  EQ(at(v, "ok"), "true", problems(v)); EQN(D(v, "runs"), 4); EQN(D(v, "chain_from"), 4); EQN(D(v, "segments"), 4);
  close();
  GIT(d, "fsck", "--strict");
  // The directory is a .synprog of its own profile: no program of meanings, so it is neither run nor imported.
  syn::DirRun run;
  run.version = std::string(40, 'a');
  run.entries.push_back({"x", std::string(40, 'b'), 3, 7});
  std::string w, why;
  OK(syn::dir_append(w, run, why), why);
  std::vector<syn::DirRun> back;
  OK(syn::dir_read(w, back, why), why);
  EQN(back.size(), 1); EQS(back[0].entries[0].ref, "x"); EQN(back[0].entries[0].shard, 3); EQN(back[0].entries[0].bytes, 7);
  syn::Container c;
  OK(!syn::unframe(w, c, why, false, false) && re(why, "directory"), why);
  OK(open(d), err());
  OK(re(jstr(import_(w)), "directory"), jstr(import_(w)));
  close();
  rm(d);
}

// The native images' files: compiler/<key> per image.
std::vector<std::string> images(const std::string& dir) { return nonempty(GIT(dir, "ls-tree", "-r", "--name-only", "refs/meaning/native")); }
TEST("store: native images: a write resumes its shard from the compiler's image under refs/meaning/native and its program, not by replaying the program, and commits the same bytes; one image per shard a head holds, the replaced ones deleted; a damaged one is passed over") {
  const std::string on = tmp("meaning-img-"), off = tmp("meaning-img-off-");
  long long t = 0;
  auto P = [&](const std::string& d, const std::string& ref, const std::string& text, const std::string& branch = "") {
    OK(open(d), err());
    g_time = ++t;
    const std::string v = put(ref, text, branch);
    g_time = 0;
    close();
    return v;
  };
  // The same puts, a session each, with images and without: the same commits.
  const size_t loads = g_image_loads;
  for (const bool use : {true, false}) {
    g_images = use;
    t = 1700000000;
    for (size_t i = 0; i < 4; i++) OK(is_id(P(use ? on : off, DOCS()[i].first, DOCS()[i].second)), DOCS()[i].first);
  }
  g_images = true;
  EQN(g_image_loads - loads, 3);  // each put after the first resumed from the image the last session left
  EQS(GIT(on, "rev-parse", "HEAD"), GIT(off, "rev-parse", "HEAD"));
  EQS(GIT(off, "for-each-ref", "refs/meaning"), "");
  // One image: of the head's one shard; the images' commit has no parents, and the branch's tree holds only the program.
  auto im = images(on);
  EQN(im.size(), 1, joined(im));
  OK(re(im[0], "^compiler/[0-9a-f]{40}$"), im[0]);
  EQS(GIT(on, "rev-list", "--count", "refs/meaning/native"), "1");
  for (auto& f : lines(GIT(on, "ls-tree", "-r", "--name-only", "HEAD"))) OK(re(f, "^synprog/"), f);
  const std::string first = GIT(on, "rev-parse", "refs/meaning/native:" + im[0]), first_commit = GIT(on, "rev-parse", "refs/meaning/native");
  GIT(on, "cat-file", "-e", first);
  // Another put replaces it: the old image and the commit that named it are gone; the repository checks clean.
  OK(is_id(P(on, DOCS()[4].first, DOCS()[4].second)));
  im = images(on);
  EQN(im.size(), 1, joined(im));
  OK(GIT(on, "rev-parse", "refs/meaning/native:" + im[0]) != first);
  OK(system(("git -C " + shq(on) + " cat-file -e " + first + " 2>/dev/null").c_str()) != 0, "the replaced image is deleted");
  OK(system(("git -C " + shq(on) + " cat-file -e " + first_commit + " 2>/dev/null").c_str()) != 0, "the commit that named it too");
  GIT(on, "fsck", "--strict");
  // A branch's head holds another program: its image is kept beside main's; main's next put replaces only main's.
  t = 1700000100;
  OK(open(on), err());
  OK(is_id(branch("alt")), err());
  close();
  OK(is_id(P(on, "alt-only", "Ledger DB depends on Branch Queue.", "alt")));
  EQN(images(on).size(), 2, joined(images(on)));
  OK(is_id(P(on, DOCS()[5].first, DOCS()[5].second)));
  EQN(images(on).size(), 2, joined(images(on)));
  // A damaged image is passed over: the program is replayed, the commit is the same, and a good image replaces it.
  OK(open(on), err());
  const std::set<std::string> live = live_images();
  Layout L;
  std::string head;
  OK(layout_at("", L, head), err());
  const std::string key = image_key(L.shards[0]);
  OK(live.count(key) == 1);
  std::string good;
  OK(image_read("compiler/" + key, good));
  std::string bad = good;
  bad[bad.size() / 2] ^= 0x55;
  OK(native_write("compiler", key, bad, live));
  close();
  const std::string damaged = GIT(on, "rev-parse", "refs/meaning/native:compiler/" + key);
  size_t before = g_image_loads;
  t = 1700000200;
  OK(is_id(P(on, DOCS()[6].first, DOCS()[6].second)));
  EQN(g_image_loads, before);
  OK(system(("git -C " + shq(on) + " cat-file -e " + damaged + " 2>/dev/null").c_str()) != 0, "the damaged image is replaced");
  before = g_image_loads;
  OK(is_id(P(on, "late", "Checkout Service depends on Late Queue.")));
  EQN(g_image_loads, before + 1);
  // The same puts on main without images: the same head.
  g_images = false;
  for (const auto& [when, i] : std::vector<std::pair<long long, size_t>>{{1700000004, 4}, {1700000101, 5}, {1700000200, 6}}) {
    t = when;
    OK(is_id(P(off, DOCS()[i].first, DOCS()[i].second)), DOCS()[i].first);
  }
  OK(is_id(P(off, "late", "Checkout Service depends on Late Queue.")));
  g_images = true;
  EQS(GIT(on, "rev-parse", "HEAD"), GIT(off, "rev-parse", "HEAD"));
  GIT(on, "fsck", "--strict");
  close(); rm(on); rm(off);
}
// A commit on HEAD whose synprog/<sub> holds `blobs` (name, blob id) in place of its blobs ("" for shard 0's own, beside the
// other shards' trees); the store closed. false: a git command failed.
bool retree(const std::string& dir, const std::string& sub, const std::vector<std::pair<std::string, std::string>>& blobs, const std::string& msg) {
  const std::string t = tmp("meaning-retree-");
  std::string mk;
  for (auto& [n, o] : blobs) mk += "100644 blob " + o + "\t" + n + "\n";
  write_file(t + "/tree", mk);
  std::string sh = "cd " + shq(dir) + " && ";
  if (sub.empty()) sh += "p=$( (git ls-tree HEAD:synprog | grep '^040000'; cat " + shq(t + "/tree") + ") | git mktree)";
  else
    sh += "s=$(git mktree < " + shq(t + "/tree") + ") && p=$( (git ls-tree HEAD:synprog | awk -F'\\t' '$2 != \"" + sub + "\"'; printf '040000 tree %s\\t" + sub +
          "\\n' $s) | git mktree)";
  sh += " && r=$(printf '040000 tree %s\\tsynprog\\n' $p | git mktree) && c=$(git -c user.name=e2e -c user.email=e2e@localhost commit-tree $r -p HEAD -m " + shq(msg) +
        ") && git update-ref HEAD $c";
  const bool ok = system(sh.c_str()) == 0;
  rm(t);
  return ok;
}
// The blob id of `bytes`, written into dir's objects.
std::string blob(const std::string& dir, const std::string& bytes) {
  const std::string t = tmp("meaning-blob-");
  write_file(t + "/b", bytes);
  const std::string id = GIT(dir, "hash-object", "-w", t + "/b");
  rm(t);
  return id;
}
// A directory of `runs` as blobs (header, then a segment per run), each link as `runs` have it.
std::vector<std::pair<std::string, std::string>> dir_blobs(const std::string& dir, const std::vector<syn::DirRun>& runs) {
  std::string w, why;
  std::vector<std::pair<std::string, std::string>> v;
  for (auto& r : runs) {
    const size_t before = w.size();
    OK(syn::dir_append(w, r, why), why);
    v.push_back({seg_name(v.size() + 1), blob(dir, w.substr(before == 0 ? 12 : before))});
  }
  v.push_back({"header", blob(dir, w.substr(0, 12))});
  return v;
}
// Each block's prev made the link of the run before it (a genesis: of every run before it), as a writer that changed a run
// and relinked the rest would.
void relink(std::vector<syn::DirRun>& runs) {
  std::vector<std::string> links;
  for (auto& r : runs) {
    if (r.block.has) r.block.prev = r.block.genesis ? syn::genesis_prev(links) : links.back();
    links.push_back(crypto::sha256(syn::dir_body(r)));
  }
}
TEST("store: chain: each directory run links to the run before it by SHA-256 and records the chain digest of every shard its commit added to, signed with the writer's Ed25519 key; a changed blob, run or signature, an untrusted signer, and a shard grown or cut past its record are found; an older store's next commit begins the chain; meaning-cli keygen, --key, --trust, chain") {
  const std::string d = tmp("meaning-chain-");
  g_shard_bytes = 1;  // each new source a shard of its own
  OK(open(d), err());
  for (const char* r : {"a", "b", "c"}) OK(is_id(put(r, std::string("Service ") + r + " depends on Ledger DB.")), r);
  // Three runs, the first the genesis; three shards, each recorded by the run that began it.
  J v = chain();
  EQ(at(v, "ok"), "true", jstr(v));
  EQN(D(v, "runs"), 3); EQN(D(v, "chain_from"), 1); EQN(D(v, "signed"), 0); EQN(D(v, "unsigned"), 3); EQN(D(v, "shards"), 3); EQN(D(v, "segments"), 3);
  OK(re(S(v, "root"), "^[0-9a-f]{64}$"), S(v, "root"));
  auto runs = dir_runs();
  EQN(runs.size(), 3);
  OK(runs[0].block.genesis && runs[0].block.prev == std::string(32, '\0'));
  for (size_t i = 0; i < 3; i++) { EQN(runs[i].block.shards.size(), 1); EQN(runs[i].block.shards[0].shard, i); EQN(runs[i].block.shards[0].segs, 1); }
  EQS(runs[1].block.prev, runs[0].link); EQS(runs[2].block.prev, runs[1].link);
  EQS(S(v, "root"), crypto::hex(runs[2].link));
  // Signed: the writer's key signs its runs; its own key is trusted.
  const J k1 = parse(out(store_keygen())), k2 = parse(out(store_keygen()));
  OK(re(S(k1, "seed"), "^[0-9a-f]{64}$") && re(S(k1, "public"), "^[0-9a-f]{64}$") && S(k1, "seed") != S(k2, "seed"), jstr(k1));
  EQN(store_sign_with(S(k1, "seed").c_str()), 0);
  EQS(std::string(store_signer()), S(k1, "public"));
  OK(is_id(put("a", "Service a depends on Ledger DB. Service a uses Cache.")));
  EQN(store_sign_with(""), 0); EQS(std::string(store_signer()), "");
  v = chain();
  EQ(at(v, "ok"), "true", jstr(v));
  EQN(D(v, "signed"), 1); EQN(D(v, "unsigned"), 3); EQN(at(v, "signers").a.size(), 1);
  EQS(S(at(v, "signers").a[0], "key"), S(k1, "public")); EQN(D(at(v, "signers").a[0], "runs"), 1); EQ(at(at(v, "signers").a[0], "trusted"), "null");
  const std::string root4 = S(v, "root");
  OK(root4 != crypto::hex(runs[2].link));
  v = chain("{\"require_signed\":true}");
  EQ(at(v, "ok"), "false"); EQN(at(v, "problems").a.size(), 3, problems(v));
  OK(re(problems(v), "^run 1 \\(version [0-9a-f]{40}\\) is not signed"), problems(v));
  // Trust: a run signed by another key is a problem; the signer's key trusted, none is.
  EQN(store_trust(S(k2, "public").c_str()), 0);
  v = chain();
  EQ(at(v, "ok"), "false"); EQ(at(at(v, "signers").a[0], "trusted"), "false");
  OK(re(problems(v), ("run 4 .* is signed by a key not trusted: " + S(k1, "public")).c_str()), problems(v));
  EQN(store_trust((S(k2, "public") + ", " + S(k1, "public")).c_str()), 0);
  v = chain();
  EQ(at(v, "ok"), "true", problems(v)); EQ(at(at(v, "signers").a[0], "trusted"), "true");
  EQN(store_trust("12ab"), -1); OK(re(err(), "64 hex digits"), err());
  EQN(store_sign_with("not a key"), -1);
  EQN(store_trust(""), 0);
  runs = dir_runs();
  EQN(runs.size(), 4);
  OK(!runs[3].block.genesis && runs[3].block.shards.size() == 1 && runs[3].block.shards[0].shard == 0 && runs[3].block.shards[0].segs == 2);
  EQN(runs[3].block.signer.size(), 32); EQN(runs[3].block.sig.size(), 64);
  OK(crypto::ed25519_verify(runs[3].block.signer, syn::dir_signed(runs[3]), runs[3].block.sig));
  const auto rows = source_rows(list());
  close();
  const std::string good = GIT(d, "rev-parse", "HEAD");
  auto restore = [&]() { GIT(d, "update-ref", "HEAD", good); };
  auto oid = [&](const std::string& path) { return GIT(d, "rev-parse", "HEAD:synprog/" + path); };
  auto reads = [&]() { OK(open(d), err()); const int rc = store_list_begin(); while (rc == 0 && store_next()) {} return rc == 0 ? std::string("ok") : err(); };
  // A shard's segment replaced by another shard's: each is a well-formed program (the same header, its own CRC and FNV
  // chain), so only the SHA-256 chain tells them apart. Reads and writes refuse it; verify names the run it contradicts.
  OK(retree(d, "s0001", {{"header", oid("s0001/header")}, {"00000001.seg", oid("s0002/00000001.seg")}}, "swap"));
  OK(re(reads(), "shard 1 does not match the directory's chain: its program was changed"), err());
  OK(starts(put("b", "Service b depends on Ledger DB v2."), "error: shard 1 does not match"), err());
  v = chain();
  EQ(at(v, "ok"), "false"); OK(re(problems(v), "^shard 1: its first 1 segments are not those run 2 recorded"), problems(v));
  close(); restore();
  EQS(reads(), "ok");
  close();
  // A segment more than the chain recorded, and one fewer (a shard rolled back).
  OK(retree(d, "s0002", {{"header", oid("s0002/header")}, {"00000001.seg", oid("s0002/00000001.seg")}, {"00000002.seg", oid("s0001/00000001.seg")}}, "grow"));
  OK(re(reads(), "shard 2 has 2 segments, the directory's chain vouches for 1"), err());
  v = chain();
  OK(re(problems(v), "shard 2 holds 1 segments after the chain's last record of it"), problems(v));
  close(); restore();
  OK(retree(d, "", {{"header", oid("header")}, {"00000001.seg", oid("00000001.seg")}}, "cut"));
  OK(re(reads(), "shard 0 has 1 segments, the directory's chain vouches for 2"), err());
  v = chain();
  OK(re(problems(v), "shard 0: run 4 records 2 segments, the shard holds 1"), problems(v));
  close(); restore();
  // A run changed: the next run's link is broken, so nothing reads the branch.
  OK(open(d), err());
  runs = dir_runs();
  close();
  auto forged = runs;
  forged[1].entries[0].sha1 = std::string(40, 'f');
  OK(retree(d, "index", dir_blobs(d, forged), "changed run"));
  OK(re(reads(), "directory run 3: its link to the run before it is broken \\(the directory was changed\\)"), err());
  v = chain();
  EQ(at(v, "ok"), "false"); OK(re(problems(v), "link to the run before it is broken"), problems(v));
  close(); restore();
  // Changed and relinked: the runs read, but the signed run after it signed the old link; the root differs too.
  forged = runs;
  forged[1].entries[0].sha1 = std::string(40, 'f');
  relink(forged);
  OK(retree(d, "index", dir_blobs(d, forged), "relinked"));
  EQS(reads(), "ok");
  v = chain();
  EQ(at(v, "ok"), "false"); OK(re(problems(v), "^run 4 \\(version [0-9a-f]{40}\\): its signature does not verify"), problems(v));
  OK(S(v, "root") != root4);
  close(); restore();
  // The signed run itself changed, its signature kept: forged.
  forged = runs;
  forged[3].entries[0].bytes += 1;
  OK(retree(d, "index", dir_blobs(d, forged), "forged"));
  EQS(reads(), "ok");
  OK(re(problems(chain()), "^run 4 .*: its signature does not verify"), problems(chain()));
  close(); restore();
  // A run outside the chain after it began, a second genesis, a block before the genesis: refused when read.
  for (const auto& [what, edit] : std::vector<std::pair<std::string, std::function<void(std::vector<syn::DirRun>&)>>>{
           {"outside the chain, after it began", [](std::vector<syn::DirRun>& r) { r[2].block = syn::DirBlock(); }},
           {"a second genesis", [](std::vector<syn::DirRun>& r) { r[2].block.genesis = true; }},
           {"a block before the chain's genesis", [](std::vector<syn::DirRun>& r) { r[0].block = syn::DirBlock(); r[1].block.genesis = false; }}}) {
    forged = runs;
    edit(forged);
    if (what != "a block before the chain's genesis") relink(forged);
    OK(retree(d, "index", dir_blobs(d, forged), what));
    OK(re(reads(), what.c_str()), what + ": " + err());
    close(); restore();
  }
  EQS(reads(), "ok");
  EQS(joined(source_rows(list())), joined(rows));
  close();
  // A store whose directory was written before the chain: it reads as it is (unchained); its next commit is the genesis,
  // linked to every run before it, and records every shard.
  forged = runs;
  for (auto& r : forged) r.block = syn::DirBlock();
  OK(retree(d, "index", dir_blobs(d, forged), "before the chain"));
  EQS(reads(), "ok");
  EQS(joined(source_rows(list())), joined(rows));
  v = chain();
  EQ(at(v, "ok"), "true", problems(v)); EQN(D(v, "chain_from"), 0); EQS(S(v, "root"), ""); EQN(D(v, "unsigned"), 4);
  EQN(at(chain("{\"require_signed\":true}"), "problems").a.size(), 4);
  OK(is_id(put("c", "Service c depends on Ledger DB v3.")));
  v = chain();
  EQ(at(v, "ok"), "true", problems(v)); EQN(D(v, "chain_from"), 5); EQN(D(v, "runs"), 5); EQN(D(v, "segments"), 5);
  runs = dir_runs();
  OK(runs[4].block.genesis); EQN(runs[4].block.shards.size(), 3);
  std::vector<std::string> before;
  for (size_t i = 0; i < 4; i++) before.push_back(runs[i].link);
  EQS(runs[4].block.prev, syn::genesis_prev(before));
  OK(is_id(put("d", "Service d depends on Ledger DB.")));
  v = chain();
  EQ(at(v, "ok"), "true", problems(v)); EQN(D(v, "shards"), 4);
  close();
  GIT(d, "fsck", "--strict");
  g_shard_bytes = kShardBytes;
  // meaning-cli: keygen writes a key for its owner only, never over a file; --key signs, --trust and chain check.
  const std::string c = tmp("meaning-chain-cli-"), kf = c + "/writer.key", repo = c + "/repo";
  Cli kg = cli_({"keygen", kf});
  EQN(kg.rc, 0, kg.err);
  const std::string pub = S(parse(kg.out), "public");
  OK(re(pub, "^[0-9a-f]{64}$"), kg.out);
  struct stat st{};
  OK(stat(kf.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600, std::to_string(st.st_mode & 0777));
  Cli again = cli_({"keygen", kf});
  EQN(again.rc, 1); OK(re(again.err, "it exists"), again.err);
  const J printed = parse(cli_({"keygen"}).out);
  OK(re(S(printed, "seed"), "^[0-9a-f]{64}$") && re(S(printed, "public"), "^[0-9a-f]{64}$"), jstr(printed));
  auto C = [&](std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", repo}); return cli_(a, in); };
  EQN(C({"--key", kf, "put", "x"}, "Service x depends on Ledger DB.").rc, 0);
  Cli ch = C({"chain"});
  EQN(ch.rc, 0, ch.out + ch.err);
  v = parse(ch.out);
  EQN(D(v, "signed"), 1); EQS(S(at(v, "signers").a[0], "key"), pub);
  EQN(C({"put", "y"}, "Service y depends on Ledger DB.").rc, 0);  // a command without --key signs nothing
  EQN(D(parse(C({"chain"}).out), "unsigned"), 1);
  Cli rs = C({"chain", "--require-signed"});
  EQN(rs.rc, 1); OK(re(rs.out, "is not signed"), rs.out);
  setenv("MEANING_KEY", kf.c_str(), 1);
  EQN(C({"put", "z"}, "Service z depends on Ledger DB.").rc, 0);
  unsetenv("MEANING_KEY");
  EQN(D(parse(C({"chain"}).out), "signed"), 2);
  Cli un = C({"--trust", S(printed, "public"), "chain"});
  EQN(un.rc, 1); OK(re(un.out, "signed by a key not trusted"), un.out);
  write_file(c + "/trusted", S(printed, "public") + "\n" + pub + "\n");
  EQN(C({"--trust", c + "/trusted", "chain"}).rc, 0);
  Cli nokey = C({"--key", c + "/none", "put", "w"}, "Service w depends on Ledger DB.");
  EQN(nokey.rc, 1); OK(re(nokey.err, "cannot read the key"), nokey.err);
  EQS(C({"get", "w"}).rc == 0 ? "stored" : "not stored", "not stored");
  rm(c);
  rm(d);
}
TEST("store: native images are sealed to the chain and to the repository: one written elsewhere, changed, or of another program is passed over; one signed by a trusted key is loaded") {
  const std::string a = tmp("meaning-seal-a-"), b = tmp("meaning-seal-b-");
  auto P = [&](const std::string& d, size_t i) {
    OK(open(d), err());
    g_time = 1700000000 + (long long)i;
    const std::string v = put(DOCS()[i].first, DOCS()[i].second);
    g_time = 0;
    close();
    return v;
  };
  // The image of the head's program, its key and the program's chain digest (the store open).
  struct Img { std::string key, bytes, digest; };
  auto img_of = [&](const std::string& d) {
    Img m;
    OK(open(d), err());
    Layout L;
    std::string head;
    OK(layout_at("", L, head), err());
    m.key = image_key(L.shards[0]);
    OK(image_read("compiler/" + m.key, m.bytes), "no image");
    OK(program_digest(L, 0, m.digest), err());
    close();
    return m;
  };
  auto put_image = [&](const std::string& d, const Img& m) { OK(open(d), err()); OK(native_write("compiler", m.key, m.bytes, live_images())); close(); };
  // The same two puts into two repositories: the same program, each with its own key and image.
  for (const auto& d : {a, b}) for (size_t i = 0; i < 2; i++) OK(is_id(P(d, i)), d);
  EQS(GIT(a, "rev-parse", "HEAD"), GIT(b, "rev-parse", "HEAD"));
  const std::string key_file = GIT(a, "rev-parse", "--absolute-git-dir") + "/meaning/image.key";
  struct stat st{};
  OK(stat(key_file.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600 && st.st_size == 65, key_file);
  OK(GIT(a, "ls-files", "--others", "--exclude-standard").empty());  // nothing to commit: it is in the git directory
  Img ia = img_of(a), ib = img_of(b);
  EQS(ia.key, ib.key); EQS(ia.digest, ib.digest);
  OK(ia.bytes.size() > 8 && ia.bytes.compare(ia.bytes.size() - 4, 4, "MSL1") == 0);
  OK(ia.bytes != ib.bytes, "each sealed with its repository's key");
  // Why each is passed over.
  OK(open(a), err());
  std::string_view view;
  std::string why;
  OK(unseal_image(ia.bytes, ia.key, ia.digest, view, why), why);
  EQN(view.size(), ia.bytes.size() - 8 - 97);  // digest, tree, flags and MAC; its length and magic
  OK(!unseal_image(ib.bytes, ib.key, ib.digest, view, why) && re(why, "written elsewhere"), why);
  std::string other = ia.digest;
  other[0] ^= 1;
  OK(!unseal_image(ia.bytes, ia.key, other, view, why) && re(why, "a program the chain does not vouch for"), why);
  std::string changed = ia.bytes;
  changed[changed.size() / 3] ^= 0x10;
  OK(!unseal_image(changed, ia.key, ia.digest, view, why) && re(why, "was changed"), why);
  OK(!unseal_image(ia.bytes.substr(0, ia.bytes.size() - 120), ia.key, ia.digest, view, why) && re(why, "unsealed"), why);
  OK(!unseal_image(ia.bytes, std::string(40, '0'), ia.digest, view, why) && re(why, "written elsewhere"), why);  // another key's
  // Resealed by this repository for another program's digest: still refused.
  OK(unseal_image(ia.bytes, ia.key, ia.digest, view, why), why);
  std::string resealed(view.data(), view.size());
  OK(seal_image(resealed, ia.key, other));
  OK(!unseal_image(resealed, ia.key, ia.digest, view, why) && re(why, "does not vouch"), why);
  close();
  // End to end: a's image in b is passed over (replayed; the same commit), and b's next image is its own.
  put_image(b, ia);
  size_t loads = g_image_loads;
  OK(is_id(P(b, 2)));
  EQN(g_image_loads, loads);
  OK(is_id(P(a, 2)));
  EQN(g_image_loads, loads + 1);  // a's own
  EQS(GIT(a, "rev-parse", "HEAD"), GIT(b, "rev-parse", "HEAD"));
  // Signed: a's image signed with its writer's key is loaded in b when b trusts that key, else passed over.
  const J k1 = parse(out(store_keygen()));
  EQN(store_sign_with(S(k1, "seed").c_str()), 0);
  OK(is_id(P(a, 3)));
  EQN(store_sign_with(""), 0);
  OK(is_id(P(b, 3)));
  ia = img_of(a);
  EQS(ia.digest, img_of(b).digest);  // the same shard: the signed run is in the directory, not in it
  put_image(b, ia);
  loads = g_image_loads;
  EQN(store_trust(S(k1, "public").c_str()), 0);
  OK(is_id(P(b, 4)));
  EQN(store_trust(""), 0);
  EQN(g_image_loads, loads + 1);
  EQN(store_sign_with(S(k1, "seed").c_str()), 0);
  OK(is_id(P(a, 4)));
  EQN(store_sign_with(""), 0);
  ia = img_of(a);
  put_image(b, ia);
  loads = g_image_loads;
  OK(is_id(P(b, 5)));
  EQN(g_image_loads, loads);  // signed, but by a key b does not trust; its MAC is a's
  // Without its key, a repository loads none of its images: a new key is made and the next image sealed with it.
  OK(unlink(key_file.c_str()) == 0);
  loads = g_image_loads;
  OK(is_id(P(a, 5)));
  EQN(g_image_loads, loads);
  OK(stat(key_file.c_str(), &st) == 0);
  OK(is_id(P(a, 6)));
  EQN(g_image_loads, loads + 1);
  OK(is_id(P(b, 6)));
  EQS(GIT(a, "rev-parse", "HEAD:synprog/00000007.seg"), GIT(b, "rev-parse", "HEAD:synprog/00000007.seg"));
  GIT(a, "fsck", "--strict"); GIT(b, "fsck", "--strict");
  rm(a); rm(b);
}
// The knowledge images' names.
std::vector<std::string> kb_images_of(const std::string& dir) { return nonempty(GIT(dir, "ls-tree", "--name-only", "refs/meaning/native:knowledge")); }
TEST("store: knowledge images: reasonLoad begins from the image of the longest prefix of its branch's runs and adds only the runs after it, reading only the shards they added to; the knowledge is byte for byte a full load's; each head keeps the image of its longest prefix; a changed image, and a branch before the chain, load in full") {
  const std::string d = tmp("meaning-kb-");
  // What reasonLoad leaves: its stats, and the knowledge's image (the reasoner's state whole).
  struct Known { std::string stats, kb, violations; };
  auto load = [&](const std::string& branch = "") { Known k; k.stats = jstr(reason_load(branch)); k.kb = img::save_kb(g_kb); k.violations = jstr(R("violations")); return k; };
  auto full = [&](const std::string& branch = "") { g_images = false; Known k = load(branch); g_images = true; return k; };
  auto same = [&](const Known& a, const Known& b, const std::string& what) {
    EQS(a.stats, b.stats, what); EQS(a.violations, b.violations, what); OK(a.kb == b.kb, what + ": the knowledge differs");
  };
  OK(open(d), err());
  for (size_t i = 0; i < 4; i++) OK(is_id(put(DOCS()[i].first, DOCS()[i].second)), DOCS()[i].first);
  size_t loads = g_kb_image_loads;
  // The first load is a full one and writes the image of all four runs; the next begins from it and adds nothing.
  const Known f4 = full();
  same(load(), f4, "first");
  EQN(g_kb_image_loads, loads);
  auto im = kb_images_of(d);
  EQN(im.size(), 1, joined(im));
  OK(re(im[0], "^[0-9a-f]{16}-[0-9a-f]{64}$"), im[0]);
  EQS(im[0].substr(17), crypto::hex(dir_runs().back().link));
  same(load(), f4, "from the image");
  EQN(g_kb_image_loads, loads + 1);
  EQS(joined(kb_images_of(d)), joined(im));  // nothing new to write
  // A put: the image of four runs, then the fifth's tables; the image of five replaces it (main is the only head).
  OK(is_id(put(DOCS()[4].first, DOCS()[4].second)));
  const Known f5 = full();
  same(load(), f5, "four runs and one");
  EQN(g_kb_image_loads, loads + 2);
  auto im5 = kb_images_of(d);
  EQN(im5.size(), 1, joined(im5));
  OK(im5[0] != im[0]);
  // A branch shares main's runs: it begins from main's image and keeps its own beside it; main's next load is unchanged.
  EQS(branch("b"), version_in(d, "HEAD"));
  OK(is_id(put("b-only", "Ledger DB depends on Branch Queue. Branch Queue uses Ledger DB.", "b")));
  const Known fb = full("b");
  same(load("b"), fb, "a branch from main's image");
  EQN(g_kb_image_loads, loads + 3);
  EQN(kb_images_of(d).size(), 2, joined(kb_images_of(d)));
  same(load(), f5, "main after the branch");
  EQN(g_kb_image_loads, loads + 4);
  // A deleted branch's image is dropped at the next write.
  OK(is_id(put(DOCS()[5].first, DOCS()[5].second)));
  EQS(delete_branch("b"), "ok");
  const Known f6 = full();
  same(load(), f6, "main after the branch was deleted");
  EQN(kb_images_of(d).size(), 1, joined(kb_images_of(d)));
  // A changed image is passed over: a full load, the same knowledge, and a good image in its place.
  im = kb_images_of(d);
  std::string bytes;
  OK(image_read("knowledge/" + im[0], bytes));
  bytes[bytes.size() / 2] ^= 0x20;
  OK(native_write("knowledge", im[0], bytes, {im[0]}));
  loads = g_kb_image_loads;
  same(load(), f6, "a changed image");
  EQN(g_kb_image_loads, loads);
  std::string again;
  OK(image_read("knowledge/" + im[0], again) && again != bytes, "a good image in its place");
  same(load(), f6, "again");
  EQN(g_kb_image_loads, loads + 1);
  // The compilers' images are kept beside the knowledge's.
  OK(!images(d).empty(), joined(images(d)));
  close();
  // Shards: a source per shard; the runs after the image read only the shards they added to, in the order of the runs.
  const std::string m = tmp("meaning-kb-shards-");
  g_shard_bytes = 1;
  OK(open(m), err());
  for (size_t i = 0; i < 3; i++) OK(is_id(put(DOCS()[i].first, DOCS()[i].second)));
  same(load(), full(), "three shards");
  for (size_t i : {1, 3, 0}) OK(is_id(put(DOCS()[i].first, DOCS()[i].second + " Ledger DB depends on Shard Queue.")));
  loads = g_kb_image_loads;
  const Known fm = full();
  same(load(), fm, "three shards, then runs in shards 1, 3 and 0");
  EQN(g_kb_image_loads, loads + 1);
  close();
  g_shard_bytes = kShardBytes;
  GIT(m, "fsck", "--strict");
  rm(m);
  // A branch whose directory began before the chain loads in full and writes no image.
  OK(open(d), err());
  auto runs = dir_runs();
  close();
  for (auto& r : runs) r.block = syn::DirBlock();
  OK(retree(d, "index", dir_blobs(d, runs), "before the chain"));
  GIT(d, "update-ref", "-d", "refs/meaning/native");
  OK(open(d), err());
  loads = g_kb_image_loads;
  same(load(), f6, "before the chain");
  EQN(g_kb_image_loads, loads);
  OK(system(("git -C " + shq(d) + " rev-parse -q --verify refs/meaning/native:knowledge >/dev/null 2>&1").c_str()) != 0, "no knowledge image");
  close();
  GIT(d, "fsck");
  rm(d);
}
TEST("store: meaning-cli ingest --store: parts compiled into the repository's program; the index names each part's version; again adds nothing") {
  const std::string d = tmp("meaning-cli-ingest-store-"), repo = d + "/repo", doc = d + "/doc.txt", idx = d + "/index.jsonl";
  auto C = [&](std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", repo}); return cli_(a, in); };
  std::string text;
  for (int i = 0; i < 40; i++) text += "Part " + std::to_string(i) + ". " + ARCH + "\n\n";
  write_file(doc, text);
  Cli r = C({"ingest", "--store", "--commit-bytes", "1024", "--max-segment", "512", "--ref", "arch", "--index", idx, doc});
  EQN(r.rc, 0, r.err);
  J s = parse(r.out);
  const size_t parts = (size_t)D(s, "parts");
  OK(parts > 4, r.out);
  EQN(D(s, "store.stored"), parts); EQN(D(s, "store.unchanged"), 0);
  OK(at(s, "store.commits").a.size() > 1, r.out);
  EQS(S(s, "store.head"), version_in(repo, "HEAD"));
  std::string ix;
  cli::read_file(idx, ix);
  const auto il = nonempty(ix);
  EQN(il.size(), parts + 1);
  for (size_t i = 0; i < parts && i < il.size(); i++) OK(includes(at(s, "store.commits"), S(parse(il[i]), "commit")), il[i]);
  EQN(nonempty(C({"list"}).out).size(), parts);
  // Again: nothing stored, no commit (each part's index line says so).
  Cli a = C({"ingest", "--store", "--max-segment", "512", "--ref", "arch", "--index", idx, doc});
  EQN(a.rc, 0, a.err);
  J aj = parse(a.out);
  EQN(D(aj, "store.stored"), 0); EQN(D(aj, "store.unchanged"), parts); EQN(at(aj, "store.commits").a.size(), 0);
  cli::read_file(idx, ix);
  OK(contains(nonempty(ix)[0], "\"commit\":null"), nonempty(ix)[0]);
  // --rows into the store: each row a document of its own.
  write_file(d + "/rows.json", "{\"rows\":[{\"row_idx\":0,\"row\":{\"text\":" + jquote(ARCH) + "}},{\"row_idx\":5,\"row\":{\"text\":\"Ledger DB uses Disk A.\"}}]}");
  Cli rr = C({"ingest", "--store", "--rows", "--ref", "fw", d + "/rows.json"});
  EQN(rr.rc, 0, rr.err);
  EQN(D(parse(rr.out), "store.stored"), 2);
  EQS(S(parse(C({"get", "fw/5"}).out), "sha1"), rec::sha1_hex("Ledger DB uses Disk A."));
  // Many small parts: the program verifies and runs.
  Cli small = C({"ingest", "--store", "--max-segment", "64", "--ref", "small", doc});
  EQN(small.rc, 0, small.err);
  OK(D(parse(small.out), "parts") > 64, small.out);
  EQN(C({"synprog", "export", d + "/p.synprog"}).rc, 0);
  EQN(C({"synprog", "verify", d + "/p.synprog"}).rc, 0);
  // Usage: the store makes the versions (no --commit), and parts go only into the store (no --out).
  EQN(C({"ingest", "--store", "--commit", "c1", doc}).rc, 2);
  EQN(C({"ingest", "--store", "--out", d + "/caps.jsonl", doc}).rc, 2);
  GIT(repo, "fsck", "--strict");
  rm(d);
}

// Format 5 in the store: each commit's statement tables are a blob of their own, NNNNNNNN.tab beside its NNNNNNNN.seg.
TEST("store: formats 5 and 6: each commit's statement tables are a blob of their own; the circuits export, run and verify without them (export --strip, synprog strip); what needs the tables reads them, and a lost or swapped tables blob says so; a format 4 store grows in format 4, a format 5 store in format 5") {
  const std::string d = tmp("meaning-split-"), e = tmp("meaning-split4-"), whole = d + "-whole.synprog", circ = d + "-circ.synprog", circ2 = d + "-circ2.synprog",
                    f4 = d + "-f4.synprog";
  auto C = [&](const std::string& repo, std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", repo}); return cli_(a, in); };
  const auto demo = demo_ingest();
  for (auto& s : demo) EQN(C(d, {"put", s[1]}, s[4]).rc, 0);
  const size_t commits = std::stoul(GIT(d, "rev-list", "--count", "HEAD"));
  std::vector<std::pair<std::string, std::string>> blobs;  // synprog/'s own blobs (name, id): its trees (the directory, level trees) stay as they are
  size_t segs = 0, tabs = 0;
  for (auto& l : lines(GIT(d, "ls-tree", "HEAD:synprog"))) {
    const std::string f = l.substr(l.find('\t') + 1);
    if (l.compare(0, 6, "040000") == 0) continue;
    segs += ends_with(f, ".seg");
    tabs += ends_with(f, ".tab");
    blobs.push_back({f, GIT(d, "rev-parse", "HEAD:synprog/" + f)});
  }
  if (commits > 15)  // past 15, segments are in level trees (seg.1/...)
    for (auto& f : lines(GIT(d, "ls-tree", "-r", "--name-only", "HEAD:synprog/seg.1"))) { segs += ends_with(f, ".seg"); tabs += ends_with(f, ".tab"); }
  EQN(segs, commits); EQN(tabs, commits);
  // The circuits: the whole program with its tables frames left out, read from the segments' blobs alone.
  EQN(C(d, {"synprog", "export", whole}).rc, 0);
  Cli sx = C(d, {"synprog", "export", "--strip", circ});
  EQN(sx.rc, 0, sx.err);
  std::string w, c, c2;
  OK(cli::read_file(whole, w) && cli::read_file(circ, c));
  OK(c.size() < w.size() && c.compare(0, 12, w, 0, 12) == 0, std::to_string(c.size()) + " of " + std::to_string(w.size()));
  Cli st = C(d, {"synprog", "strip", whole, circ2});
  EQN(st.rc, 0, st.err);
  OK(cli::read_file(circ2, c2) && c2 == c, "synprog strip gives what export --strip reads");
  OK(contains(st.out, "wrote " + std::to_string(c.size()) + " bytes to " + circ2), st.out);
  OK(C(d, {"synprog", "strip", whole}).out == c, "strip to stdout");
  const J iw = parse(C(d, {"synprog", "inspect", whole}).out), ic = parse(C(d, {"synprog", "inspect", circ}).out);
  EQ(at(iw, "telemetry.tables.here"), "true"); EQ(at(ic, "telemetry.tables.here"), "false");
  EQN(D(iw, "telemetry.tables.frames"), commits); EQN(D(ic, "telemetry.tables.frames"), 0); EQN(D(ic, "telemetry.tables.segments"), commits);
  EQN(D(iw, "telemetry.tables.bytes"), w.size() - c.size()); EQN(D(iw, "telemetry.circuits_bytes"), c.size()); EQN(D(ic, "telemetry.circuits_bytes"), c.size());
  EQS(S(iw, "telemetry.digest"), S(ic, "telemetry.digest"));
  printf("  demo store: %zu commits, the program %zu B, its circuits %zu B, its tables %zu B in %zu blobs\n", commits, w.size(), c.size(), w.size() - c.size(), tabs);
  // They run and verify as the whole program does; what grows a program refuses them.
  Cli rc = C(d, {"synprog", "run", "all", circ});
  EQN(rc.rc, 0, rc.out.substr(0, 300) + rc.err);
  Cli vc = C(d, {"synprog", "verify", circ});
  EQN(vc.rc, 0, vc.out + vc.err);
  EQ(at(parse(vc.out), "is_branch"), "true");
  Cli ib = C(e, {"synprog", "import", circ});
  EQN(ib.rc, 1);
  OK(contains(ib.err, "without its statement tables"), ib.err);
  Cli db = C(d, {"synprog", "disasm", circ});
  EQN(db.rc, 1);
  OK(contains(db.err, "without its statement tables"), db.err);
  // A tables blob lost: list (it counts each source's statements) says so; the circuits still export.
  std::vector<std::pair<std::string, std::string>> lost;
  for (auto& b : blobs) if (b.first != "00000002.tab") lost.push_back(b);
  OK(retree(d, "", lost, "lose a tables blob"));
  Cli li = C(d, {"list"});
  EQN(li.rc, 1);
  OK(contains(li.err, "a program has every segment's tables frame or none"), li.err);
  Cli sx2 = C(d, {"synprog", "export", "--strip", circ2});
  EQN(sx2.rc, 0, sx2.err);
  OK(cli::read_file(circ2, c2) && c2 == c, "the circuits as before");
  Cli wx = C(d, {"synprog", "export", whole});
  EQN(wx.rc, 1);
  OK(contains(wx.err, "every segment's tables frame or none"), wx.err);
  // Two tables blobs swapped: each segment names its own by SHA-256.
  std::map<std::string, std::string> id(blobs.begin(), blobs.end());
  std::vector<std::pair<std::string, std::string>> swapped = blobs;
  for (auto& b : swapped) {
    if (b.first == "00000002.tab") b.second = id["00000003.tab"];
    else if (b.first == "00000003.tab") b.second = id["00000002.tab"];
  }
  OK(retree(d, "", swapped, "swap two tables blobs"));
  Cli ls = C(d, {"list"});
  EQN(ls.rc, 1);
  OK(contains(ls.err, "its tables frame is not the one its segment names by SHA-256"), ls.err);
  // A tables blob without its segment.
  std::vector<std::pair<std::string, std::string>> extra = blobs;
  extra.push_back({"00000999.tab", blobs[1].second});
  OK(retree(d, "", extra, "a tables blob past the segments"));
  Cli lx = C(d, {"list"});
  EQN(lx.rc, 1);
  OK(contains(lx.err, "holds 00000999.tab, the tables of a segment it does not have"), lx.err);
  // A store whose program is format 4 keeps growing in format 4: no tables blobs, and nothing to strip.
  syn::Opt o4 = store_opt();
  o4.version = 4;
  const std::string p4 = syn::compile(mm::demo_versions(), o4).wire;
  write_file(f4, p4);
  Cli i4 = C(e, {"synprog", "import", f4});
  EQN(i4.rc, 0, i4.err);
  EQN(C(e, {"put", "split-new"}, "Alpha Service depends on Beta Service.").rc, 0);
  for (auto& f : lines(GIT(e, "ls-tree", "-r", "--name-only", "HEAD"))) OK(!ends_with(f, ".tab"), f);
  std::string g4;
  EQN(C(e, {"synprog", "export", f4}).rc, 0);
  OK(cli::read_file(f4, g4) && g4.size() > p4.size() && g4.compare(0, p4.size(), p4) == 0, "grown at its end");
  EQN((unsigned char)g4[4], 4);
  Cli s4 = C(e, {"synprog", "export", "--strip"});
  EQN(s4.rc, 1);
  OK(contains(s4.err, "only format 5 and later set them apart"), s4.err);
  Cli t4 = C(e, {"synprog", "strip", f4});
  EQN(t4.rc, 1);
  OK(contains(t4.err, "only format 5 and later set them apart"), t4.err);
  GIT(e, "fsck", "--strict");
  // A store whose program is format 5 keeps growing in format 5: its tables in blobs, a new table's hashes 64 bits wide.
  const std::string g5d = tmp("meaning-split5-"), f5 = d + "-f5.synprog";
  syn::Opt o5 = store_opt();
  o5.version = 5;
  const std::string p5 = syn::compile(mm::demo_versions(), o5).wire;
  write_file(f5, p5);
  Cli i5 = C(g5d, {"synprog", "import", f5});
  EQN(i5.rc, 0, i5.err);
  EQN(C(g5d, {"put", "split-new"}, "Latency of Checkout Svc is 450 ms.\nLedger DB blocks Archive Job.\n").rc, 0);
  size_t segs5 = 0, tabs5 = 0;
  for (auto& f : lines(GIT(g5d, "ls-tree", "--name-only", "HEAD:synprog"))) { segs5 += ends_with(f, ".seg"); tabs5 += ends_with(f, ".tab"); }
  OK(segs5 > 1 && tabs5 == segs5, std::to_string(tabs5) + " tables blobs, " + std::to_string(segs5) + " segments");
  std::string g5;
  EQN(C(g5d, {"synprog", "export", f5}).rc, 0);
  OK(cli::read_file(f5, g5) && g5.size() > p5.size() && g5.compare(0, p5.size(), p5) == 0, "grown at its end");
  EQN((unsigned char)g5[4], 5);
  syn::Container c5;
  std::string why5;
  OK(syn::unframe(g5, c5, why5), why5);
  std::set<size_t> tok5;
  std::string seen5;
  for (auto& x : c5.segs.back().ops)
    if (x.op == syn::STMTS) {
      seen5 += x.b.substr(0, 400);
      static const std::regex tok("\"#([0-9a-f]+)\"");
      for (std::sregex_iterator it(x.b.begin(), x.b.end(), tok), end; it != end; ++it) tok5.insert((*it)[1].length());
    }
  OK(tok5 == std::set<size_t>{16}, "the new table's tokens: '#' and 16 hex digits: " + seen5);
  GIT(g5d, "fsck", "--strict");
  rm(d); rm(e); rm(g5d);
  for (auto* f : {&whole, &circ, &circ2, &f4, &f5}) std::remove(f->c_str());
}

TEST("store: fan-out: a listing keeps entries 1-15 in its tree and the rest in level trees of at most 16 (seg.<j>/<digits>/), whatever the count; a commit builds only the level trees on its new entries' paths, the same trees a build from nothing gives; the reader gives back every entry in order") {
  const std::string d = tmp("meaning-fanlevels-");
  OK(open(d), err());
  std::vector<git_oid> ids;
  auto blob = [&](size_t k) { while (ids.size() < k) { git_oid id; const std::string s = std::to_string(ids.size() + 1); OK(git_blob_create_from_buffer(&id, g_repo, s.data(), s.size()) == 0); ids.push_back(id); } return &ids[k - 1]; };
  git_oid header;
  OK(git_blob_create_from_buffer(&header, g_repo, "hdr", 3) == 0);
  // A program tree of n segments (each but every 7th with its tables blob), laid out from `fan` with `dirty`.
  auto write = [&](size_t n, Fan& fan, const std::set<std::string>& dirty, git_oid& out) {
    git_treebuilder* tb = nullptr;
    OK(git_treebuilder_new(&tb, g_repo, nullptr) == 0 && insert(tb, "header", &header));
    const bool ok = fan_write(tb, kSegTag, n, dirty, fan, [&](size_t k, git_treebuilder* b) {
      return insert(b, seg_name(k), blob(2 * k)) && (k % 7 == 0 || insert(b, tab_name(k), blob(2 * k - 1)));
    });
    OK(ok && git_treebuilder_write(&out, tb) == 0, err());
    git_treebuilder_free(tb);
  };
  // Every tree under t holds at most `most` entries.
  std::function<size_t(const git_oid&)> widest = [&](const git_oid& t) {
    git_tree* tr = nullptr;
    OK(git_tree_lookup(&tr, g_repo, &t) == 0);
    size_t w = git_tree_entrycount(tr);
    for (size_t i = 0; i < git_tree_entrycount(tr); i++)
      if (git_tree_entry_type(git_tree_entry_byindex(tr, i)) == GIT_OBJECT_TREE) w = std::max(w, widest(*git_tree_entry_id(git_tree_entry_byindex(tr, i))));
    git_tree_free(tr);
    return w;
  };
  for (size_t n : {1, 15, 16, 17, 255, 256, 257, 300, 4096, 4097}) {
    Fan fan;
    git_oid t;
    write(n, fan, {}, t);
    git_tree* tr = nullptr;
    OK(git_tree_lookup(&tr, g_repo, &t) == 0);
    Blobs b;
    OK(blobs_of(tr, b, "test/", [](const git_tree_entry*) { return false; }), err());
    git_tree_free(tr);
    EQN(b.segs.size(), n, "segments read back");
    bool same = true;
    for (size_t k = 1; k <= n; k++) same = same && git_oid_equal(&b.segs[k - 1], blob(2 * k)) && (k % 7 == 0 ? !b.tab(k - 1) : git_oid_equal(&b.tabs[k - 1], blob(2 * k - 1)));
    OK(same, "every segment and tables blob, in order, at " + std::to_string(n));
    EQN(b.fan.size(), fan.size(), "the level trees read are those written");
    OK(widest(t) <= 34, std::to_string(widest(t)) + " entries in a tree at " + std::to_string(n));  // 16 segments and their tables (the top: 15, the header, levels)
    // Growing by one entry builds only the trees on its path, and gives the tree a build from nothing gives.
    std::set<std::string> dirty;
    fan_dirty(kSegTag, n + 1, dirty);
    OK(dirty.size() == (fan_level(n + 1) ? fan_level(n + 1) + 1 : 0), "the trees on entry " + std::to_string(n + 1) + "'s path");
    Fan grown = b.fan, scratch;
    git_oid g, f;
    write(n + 1, grown, dirty, g);
    write(n + 1, scratch, {}, f);
    EQS(hexof(&g), hexof(&f), "a commit's trees at " + std::to_string(n + 1));
  }
  EQS(fan_path(kSegTag, 2, 0x1a, 2), "seg.2/1/a");
  EQN(fan_level(0x1a3), 2); EQN(fan_level(15), 0); EQN(fan_level(16), 1);
  size_t j = 0;
  OK(fan_level_of("seg.3", kSegTag, j) && j == 3); OK(!fan_level_of("seg.0", kSegTag, j)); OK(!fan_level_of("seg.x", kSegTag, j)); OK(!fan_level_of("shard.1", kSegTag, j));
  close();
  rm(d);
}
TEST("store: fan-out in a store: past 15 commits a shard's segments and the directory's runs go into level trees, past 15 shards the shards do; the next commit keeps the level trees off its path; the store reads back after a reopen and git fsck passes") {
  const std::string d = tmp("meaning-fan-");
  OK(open(d), err());
  for (int i = 0; i < 40; i++) OK(is_id(put("f" + std::to_string(i), "Service F" + std::to_string(i) + " depends on Ledger DB.")), std::to_string(i));
  const auto top = lines(GIT(d, "ls-tree", "--name-only", "HEAD:synprog"));
  size_t segs = 0;
  for (auto& f : top) segs += ends_with(f, ".seg");
  EQN(segs, 15, join(top, " "));
  OK(std::find(top.begin(), top.end(), "seg.1") != top.end() && std::find(top.begin(), top.end(), "index") != top.end(), join(top, " "));
  EQS(join(lines(GIT(d, "ls-tree", "--name-only", "HEAD:synprog/seg.1")), " "), "1 2");  // segments 16-31, then 32-40
  EQN(lines(GIT(d, "ls-tree", "--name-only", "HEAD:synprog/seg.1/2")).size(), 18);          // 32-40 and their tables
  OK(!GIT(d, "rev-parse", "HEAD:synprog/seg.1/2/00000040.seg").empty());
  OK(!GIT(d, "rev-parse", "HEAD:synprog/index/seg.1/2/00000040.seg").empty());               // the directory's 40th run
  EQS(GIT(d, "rev-parse", "HEAD:synprog/seg.1/1"), GIT(d, "rev-parse", "HEAD~1:synprog/seg.1/1"));  // off the 40th's path: kept
  EQS(GIT(d, "rev-parse", "HEAD:synprog/index/seg.1/1"), GIT(d, "rev-parse", "HEAD~1:synprog/index/seg.1/1"));
  // Past 15 shards: shard.1/1/s0016...
  g_shard_bytes = 1;
  for (int i = 0; i < 20; i++) OK(is_id(put("g" + std::to_string(i), "Service G" + std::to_string(i) + " depends on Queue Q.")), std::to_string(i));
  const auto top2 = lines(GIT(d, "ls-tree", "--name-only", "HEAD:synprog"));
  OK(std::find(top2.begin(), top2.end(), "shard.1") != top2.end() && std::find(top2.begin(), top2.end(), "s0015") != top2.end() &&
     std::find(top2.begin(), top2.end(), "s0016") == top2.end(), join(top2, " "));
  EQS(join(lines(GIT(d, "ls-tree", "--name-only", "HEAD:synprog/shard.1/1")), " "), "s0016 s0017 s0018 s0019 s0020");
  GIT(d, "fsck", "--strict");
  // Read back after a reopen: every source, its register, the knowledge.
  close();
  OK(open(d), err());
  EQN(list().size(), 60);
  OK(get("f39").t == 'o' && get("g19").t == 'o');
  reason_load();
  OK(S(R("ask", {"What does Service G19 depend on?"}), "answer").find("Queue Q") != std::string::npos);
  OK(S(R("ask", {"What does Service F39 depend on?"}), "answer").find("Ledger") != std::string::npos);
  // The listing of the first sources reads only the shards that hold them, and says how many there are.
  EQN(store_list_first(3), 60);
  std::vector<std::string> first;
  for (const char* o; (o = store_next());) first.push_back(S(parse(o), "ref"));
  EQS(join(first, " "), "f0 f1 f10");
  g_shard_bytes = kShardBytes;
  close();
  rm(d);
}
// The key index's runs: their spans, oldest first ("a-b", from each run's name k1-<a>-<b>-<history>).
std::vector<std::string> key_runs(const std::string& dir) {
  std::vector<std::string> v;
  for (auto& n : nonempty(GIT(dir, "ls-tree", "--name-only", "refs/meaning/native:keys"))) {
    OK(re(n, "^k1-[0-9a-f]{8}-[0-9a-f]{8}-[0-9a-f]{32}$"), n);
    v.push_back(std::to_string(std::stoul(n.substr(3, 8), nullptr, 16)) + "-" + std::to_string(std::stoul(n.substr(12, 8), nullptr, 16)));
  }
  return v;
}
TEST("store: window: past the window reasonLoad holds the newest runs' tables; the key index, runs of postings over binary-counter spans of the directory's runs under refs/meaning/native/keys, says which shards name each entity, and an entity question reads those shards; each commit adds a run and equal spans merge; a missing run is made again; within the window every run is held as before") {
  const std::string d = tmp("meaning-window-");
  g_shard_bytes = 1;  // each new source a shard of its own, each commit a run
  OK(open(d), err());
  const std::vector<std::pair<std::string, std::string>> src = {
      {"ledger", "Ledger DB depends on Raft Log."}, {"b", "Service B depends on Cache C."}, {"c", "Service C uses Queue Q."},
      {"d", "Service D calls Gateway G."}, {"e", "Service E depends on Store S."}};
  for (auto& x : src) OK(is_id(put(x.first, x.second)), x.first);
  // Within the window: every run, no window in the stats.
  store_window(0, 0, 0);
  const J all = reason_load();
  OK(at(all, "window").t == 'n', jstr(all));
  const J ask_all = R("ask", {"What does Ledger DB depend on?"});
  OK(S(ask_all, "answer").find("Raft Log") != std::string::npos, jstr(ask_all));
  OK(at(ask_all, "reach").t == 'n');
  // A window of one byte: the newest run alone; the index covers all five runs in two spans (0-4, 4-5).
  store_window(1, 0, 0);
  const J win = reason_load();
  EQN(D(at(win, "window"), "runs"), 1); EQN(D(at(win, "window"), "of_runs"), 5);
  OK(D(at(win, "window"), "bytes") > 0 && D(at(win, "window"), "bytes") < D(at(win, "window"), "of_bytes"), jstr(win));
  OK(D(win, "facts") < D(all, "facts"), jstr(win));
  for (auto& e : at(win, "entities").a) OK(e.s != "Ledger DB", "the window holds the newest run only");
  EQS(join(key_runs(d), " "), "0-4 4-5");
  // The question about Ledger DB reads the one shard that names it, and answers as the whole knowledge does.
  const J ask1 = R("ask", {"What does Ledger DB depend on?"});
  EQS(S(ask1, "answer"), S(ask_all, "answer"));
  EQS(S(at(ask1, "reach"), "name"), "ledger database");  // the name's normal form (abbreviations spelled out) EQN(D(at(ask1, "reach"), "shards"), 1); EQN(D(at(ask1, "reach"), "of_shards"), 1);
  EQ(at(at(ask1, "reach"), "complete"), "true");
  // A question that names nothing the index has is answered from the window.
  OK(at(R("ask", {"What does Nothing Known depend on?"}), "reach").t == 'n');
  // Each commit adds a run; equal spans merge as a binary counter carries.
  OK(is_id(put("f", "Service F depends on Ledger DB.")), "f");
  reason_load();
  EQS(join(key_runs(d), " "), "0-4 4-6");
  OK(is_id(put("g", "Service G depends on Ledger DB.")), "g");
  reason_load();
  EQS(join(key_runs(d), " "), "0-4 4-6 6-7");
  // Ledger DB is now named by three shards: the question reads them all, newest first, within its reach.
  const J ask3 = R("ask", {"What depends on Ledger DB?"});
  EQN(D(at(ask3, "reach"), "shards"), 3); EQN(D(at(ask3, "reach"), "of_shards"), 3);
  OK(S(ask3, "answer").find("Service F") != std::string::npos && S(ask3, "answer").find("Service G") != std::string::npos, jstr(ask3));
  // A reach of one shard: the newest shard that names it, marked incomplete.
  store_window(1, 0, 1);
  const J ask_one = R("ask", {"What depends on Ledger DB?"});
  EQN(D(at(ask_one, "reach"), "shards"), 1); EQ(at(at(ask_one, "reach"), "complete"), "false");
  store_window(1, 20000, 64);
  // The index is derived: with the native ref gone, the next load makes every run again, the same spans and answers.
  GIT(d, "update-ref", "-d", "refs/meaning/native");
  reason_load();
  EQS(join(key_runs(d), " "), "0-4 4-6 6-7");
  EQS(S(R("ask", {"What depends on Ledger DB?"}), "answer"), S(ask3, "answer"));
  GIT(d, "fsck", "--strict");
  store_window((double)kWindowBytes, 20000, 64);
  g_shard_bytes = kShardBytes;
  close();
  rm(d);
}

// The specification (the user's instructions): the store holds only .synprog as QPU circuits; no text in any form (no words,
// no word codes, no sentence hashes, no wording hashes), provenance being the source's SHA-1 and the exact position; and far
// smaller than the text. These two tests check the program a store of every document compiles, decoded in full (what a
// reader can rebuild from it counts as held).
namespace spec {
std::string fresh_program(std::string& text) {
  const std::string d = tmp("meaning-spec-");
  OK(open(d), err());
  text.clear();
  for (auto& doc : DOCS()) { OK(is_id(put(doc.first, doc.second)), doc.first); text += doc.second; text += '\n'; }
  const std::string wire = program();
  close();
  rm(d);
  return wire;
}
// The words of the entities the program names: the meaning's own names, the only words it may hold.
std::set<std::string> entity_words(const std::string& syna) {
  std::set<std::string> w;
  for (const char* key : {"GROUP_INIT entity \"", "\"name\":\"", "\"subject\":\"", "\"object\":\""}) {
    for (size_t at = syna.find(key); at != std::string::npos; at = syna.find(key, at + 1)) {
      const size_t a = at + strlen(key), b = syna.find('"', a);
      if (b == std::string::npos) break;
      for (auto& x : words(syna.substr(a, b - a))) w.insert(x);
    }
  }
  return w;
}
}  // namespace spec
TEST("spec: no text in any form: the program holds no source word, no word code, no sentence or wording hash and no run of the source's words, only its entities' names") {
  std::string text;
  const std::string wire = spec::fresh_program(text);
  std::string syna, why;
  OK(syn::disassemble(wire, syna, why), why);
  const std::set<std::string> names = spec::entity_words(syna);
  const std::vector<std::string> src = words(text);
  // word codes: any width the engine hashes words to (12 and 16 hex digits)
  std::set<std::string> codes_found;
  std::set<std::string> seen;
  for (auto& w : src) {
    if (w.size() < 2 || names.count(w) || !seen.insert(w).second) continue;
    const std::string h = word_hash(w);
    if (syna.find(h) != std::string::npos || syna.find(h.substr(0, 12)) != std::string::npos) codes_found.insert(w);
  }
  std::string ex;
  for (auto& w : codes_found) { if (ex.size() > 200) break; ex += w + " "; }
  EQN(codes_found.size(), 0, "source words whose codes the program holds, e.g. " + ex);
  // runs of three of the source's words, not all of them an entity's name
  const std::vector<std::string> held = words(syna);
  std::set<std::string> grams;
  for (size_t i = 0; i + 2 < held.size(); i++) grams.insert(held[i] + " " + held[i + 1] + " " + held[i + 2]);
  std::set<std::string> runs;
  for (size_t i = 0; i + 2 < src.size(); i++) {
    if (names.count(src[i]) && names.count(src[i + 1]) && names.count(src[i + 2])) continue;
    const std::string g = src[i] + " " + src[i + 1] + " " + src[i + 2];
    if (grams.count(g)) runs.insert(g);
  }
  ex.clear();
  for (auto& g : runs) { if (ex.size() > 200) break; ex += "\"" + g + "\" "; }
  EQN(runs.size(), 0, "runs of the source's words the program holds, e.g. " + ex);
  // sentence and wording hashes: a hash of a sentence's own text ("id", witnesses) or of its wording ("#" token)
  size_t wording = 0;
  for (size_t at = syna.find("\"#"); at != std::string::npos; at = syna.find("\"#", at + 1)) {
    size_t n = 0;
    while (at + 2 + n < syna.size() && isxdigit((unsigned char)syna[at + 2 + n])) n++;
    wording += (n == 12 || n == 16) && syna[at + 2 + n] == '"';
  }
  EQN(wording, 0, "wording hashes the program holds");
  size_t sentence = 0;
  for (size_t at = syna.find("WITNESS_APPEND "); at != std::string::npos; at = syna.find("WITNESS_APPEND ", at + 1)) {
    const size_t q = syna.find('"', at), e = syna.find('\n', at);
    if (q != std::string::npos && q < e && e - q > 17 && std::all_of(syna.begin() + q + 1, syna.begin() + q + 17, [](char c) { return isxdigit((unsigned char)c) != 0; })) sentence++;
  }
  EQN(sentence, 0, "sentence hashes the program holds");
  printf("# spec: %zu source words, %zu entity words; word codes held %zu, runs held %zu, wording hashes %zu, sentence hashes %zu\n",
         seen.size(), names.size(), codes_found.size(), runs.size(), wording, sentence);
}
TEST("spec: far smaller than the text: the program is smaller than its documents' text deflated") {
  std::string text;
  const std::string wire = spec::fresh_program(text);
  const size_t z = mm::z::deflate(text).size();
  printf("# spec: text %zu B, deflated %zu B, program %zu B (%.2f of the text, %.2f of it deflated)\n", text.size(), z, wire.size(),
         (double)wire.size() / (double)text.size(), (double)wire.size() / (double)z);
  OK(wire.size() < z, std::to_string(wire.size()) + " B of program for " + std::to_string(z) + " B of deflated text");
}

}  // namespace store_test

int main(int argc, char** argv) { return check::main(argc, argv, "store"); }
