// The git store suite: stream documents into the libgit2 store (src/store.cpp, called through its C API exactly as the wasm
// wrapper calls it), read them back, and cross-check every repository with the real `git` CLI. Uses the FineWeb-Edu documents
// in tests/data/fineweb-edu plus built-in ones (tests/docs.hpp), so it also runs offline. Native: make store-test.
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

// Puts a source in chunks of `chunk` bytes (0: one chunk); returns the commit, "unchanged" or "error: <message>".
std::string put(const std::string& ref, const std::string& text, const std::string& branch = "", size_t chunk = 0) {
  On on(branch);
  if (on.rc < 0 || store_put_begin(ref.c_str()) < 0) return "error: " + err();
  const size_t step = chunk ? chunk : std::max<size_t>(text.size(), 1);
  for (size_t i = 0; i < text.size(); i += step)
    if (store_put_chunk(text.data() + i, (int)std::min(step, text.size() - i)) < 0) return "error: " + err();
  return out(store_put_end());
}
J get(const std::string& ref, const std::string& branch = "") { On on(branch); const char* p = store_get(ref.c_str()); return p ? parse(p) : J(); }
J source(const std::string& ref, const std::string& branch = "") { On on(branch); const char* p = store_source(ref.c_str()); return p ? str(std::string(p, (size_t)store_ret_len())) : J(); }
std::string reanalyze(const std::string& ref = "") { return out(store_reanalyze(ref.c_str())); }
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
// git -C dir ...: its trimmed stdout; a failing command is a failed check.
std::string git_at(int line, const std::string& dir, std::initializer_list<std::string> args) {
  std::string cmd = "git -C " + shq(dir) + " -c user.name=e2e -c user.email=e2e@localhost";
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
bool is_commit(const std::string& s) { if (s.size() != 40) return false; for (char c : s) if (!isxdigit((unsigned char)c) || isupper((unsigned char)c)) return false; return true; }
bool re(const std::string& s, const char* pat) { return std::regex_search(s, std::regex(pat, std::regex::ECMAScript)); }
std::vector<std::string> refs_of(const std::vector<J>& v) { std::vector<std::string> o; for (auto& r : v) o.push_back(S(r, "source.ref")); return o; }
std::vector<std::string> sorted(std::vector<std::string> v) { std::sort(v.begin(), v.end()); return v; }
std::string analyzer() { return S(parse(analyze_impl("x", "")), "source.analyzer"); }
J& mut(J& j, const std::string& k) { for (auto& m : j.o) if (m.first == k) return m.second; j.t = 'o'; j.o.push_back({k, J()}); return j.o.back().second; }
void drop(J& j, const std::string& k) { j.o.erase(std::remove_if(j.o.begin(), j.o.end(), [&](const std::pair<std::string, J>& m) { return m.first == k; }), j.o.end()); }
std::string edge3(const J& e) { return S(e, "subject") + " " + S(e, "predicate") + " " + S(e, "object"); }

// One repository the first tests share, as e2e.mjs did.
const std::string& repo() { static const std::string r = tmp("meaning-e2e-"); return r; }
const docs::Docs& DOCS() { return docs::all(); }
std::string revised() { return DOCS()[docs::A()].second + " Policy X supersedes Policy Y."; }

TEST("store: put every document, then identical re-put is unchanged") {
  printf("# store: %zu documents (%zu fineweb-edu)\n", DOCS().size(), DOCS().size() - 7);
  OK(open(repo()), err());
  for (auto& d : DOCS()) OK(is_commit(put(d.first, d.second)), d.first);
  for (auto& d : DOCS()) EQS(put(d.first, d.second), "unchanged", d.first);
}
TEST("store: chunked put (split multi-byte chars) equals one put") {
  const std::string& text = DOCS()[docs::A() + 1].second;
  EQS(put("builtin-utf8", text, "", 7), "unchanged");
  EQS(put("builtin-utf8", text, "", 5), "unchanged");
  EQS(put("builtin-utf8", text, "", 1), "unchanged");
}
TEST("store: second version of a source is a new commit and shows in log") {
  OK(is_commit(put("builtin-a", revised())));
  EQN(log("builtin-a").size(), 2);
  OK(some(at(get("builtin-a"), "relationships"), [](const J& x) { return S(x, "predicate") == "supersedes"; }));
  OK(get("missing").t == 'n');
}
TEST("store: list streams the latest record per source") {
  auto items = list();
  EQN(items.size(), DOCS().size());
  std::vector<std::string> want; for (auto& d : DOCS()) want.push_back(d.first);
  EQJ(jstrs(sorted(refs_of(items))), jstrs(sorted(want)));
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
TEST("store: every stored record follows schema 3: canonical entities, modality, polarity, scope, quantities, actors, standards, typed relations, exact provenance") {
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
  for (const J& r : list()) {
    const std::string ref = S(r, "source.ref"), src = source(ref).s;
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
  for (const char* r : {"c1", "c2", "c3", "c4"}) OK(is_commit(put(r, std::string("Service ") + r + " depends on Service Z.")), r);
  EQN(list().size(), DOCS().size() + 4);
}
TEST("store: an iterator left early does not hold the store") {
  OK(store_list_begin() == 0 && store_next() != nullptr);
  OK(get("builtin-a").t == 'o');
  close();
}
TEST("store: the real git CLI reads the repository libgit2 wrote") {
  const std::string& r = repo();
  GIT(r, "fsck", "--strict");
  EQN(atol(GIT(r, "rev-list", "--count", "HEAD").c_str()), DOCS().size() + 1 + 4);
  EQS(GIT(r, "log", "--format=%s", "-1", "--grep", "^meaning: builtin-a$"), "meaning: builtin-a");
  EQN(lines(GIT(r, "ls-tree", "--name-only", "HEAD")).size(), 2 * (DOCS().size() + 4));  // <h>.json + <h>.src per source
  EQS(GIT(r, "show", "HEAD:" + hash("builtin-a") + ".src"), revised());             // the raw source, readable with git
}
TEST("store: a reopened store reads the repository it wrote") {
  OK(open(repo()), err());
  EQN(log("builtin-a").size(), 2);
  EQS(put("builtin-a", revised()), "unchanged");
  close();
  rm(repo());
}
TEST("store: log lists versions of refs with trailing whitespace or newlines") {
  const std::string d = tmp("meaning-ws-");
  OK(open(d), err());
  for (const char* ref : {"note ", "two\nlines", "tab\t"}) {
    put(ref, "Alpha Service depends on Beta Service."); put(ref, "Alpha Service depends on Gamma Service.");
    EQN(log(ref).size(), 2, quote(ref));
  }
  EQN(log("note").size(), 0);  // a different ref
  close(); rm(d);
}
TEST("store: large and binary sources keep every byte") {
  const std::string d = tmp("meaning-big-");
  OK(open(d), err());
  const std::string big = std::string(65535, 'a') + "\xF0\x9F\x98\x80 Zed Service is ready.";  // a 4-byte character straddles the 64K boundary
  put("big", big, "", 65536);
  EQS(S(get("big"), "source.hash"), S(parse(analyze_impl(big, "big")), "source.hash"));
  EQS(source("big").s, big);
  const std::string cafe = "Caf\xC3\xA9 Service uses Z\xC3\xBCrich DB.";
  put("ab", cafe, "", 3);
  EQS(put("ab", cafe), "unchanged");
  EQS(S(get("ab"), "source.hash"), S(parse(analyze_impl(cafe, "ab")), "source.hash"));
  close(); rm(d);
}
TEST("store: store and reasoner share one engine: reasonLoad after store calls (as the page does)") {
  const std::string d = tmp("meaning-share-");
  OK(open(d), err());
  put("a", "Checkout Service depends on Payment Gateway."); put("b", "Payment Gateway depends on Ledger DB.");
  reanalyze(); source("a");
  EQN(D(reason_load(), "sources"), 2);
  EQ(map(R("impact", {"Ledger DB", "5"}), [](const J& x) { return at(x, "entity"); }), "['Payment Gateway', 'Checkout Service']");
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
  EQS(S(get("hist"), "source.context.basis"), "declared");
  close(); rm(d);
}

struct Stored { std::string ref, commit; J rec; };
J snapshot(const std::vector<Stored>& stored, const std::vector<std::string>& refs) {
  J history = arr(); for (auto& r : refs) history.a.push_back(R("history", {r}));
  J diffs = arr(); for (size_t i = 0; i < stored.size(); i++) diffs.a.push_back(R("diff", {i ? stored[i - 1].commit : "", stored[i].commit}));
  J qualified = arr(), cur = R("query", {"", "", "", "", "", "", ""});
  for (auto& f : at(cur, "facts").a) qualified.a.push_back(R("qualify", {S(f, "id")}));
  return obj({{"stats", R("stats")}, {"conflicts", R("conflicts")}, {"supersessions", R("supersessions")}, {"history", history},
              {"everything", R("query", {"", "", "", "", "", "", "1"})}, {"changed", R("ask", {"What changed in Checkout Service?"})},
              {"impact", R("impact", {"Ledger DB", "5"})}, {"report", R("impact.report", {"Ledger DB", "5"})}, {"diffs", diffs}, {"qualified", qualified}});
}
J brief_diff(const J& d) {
  J rel = arr();
  for (auto& r : at(d, "added_relations").a) rel.a.push_back(str("+" + edge3(r)));
  for (auto& r : at(d, "removed_relations").a) rel.a.push_back(str("-" + edge3(r)));
  return obj({{"added", map(at(d, "added_claims"), [](const J& c) { return at(c, "text"); })},
              {"removed", map(at(d, "removed_claims"), [](const J& c) { return at(c, "text"); })},
              {"modified", map(at(d, "modified_claims"), [](const J& x) { return arr({at(x, "before.text"), at(x, "after.text"), map(at(x, "changes"), [](const J& c) { return at(c, "field"); })}); })},
              {"relations", rel}});
}
TEST("store: reasonLoad replays version history: a reload reasons exactly like the session that stored the sources") {
  const std::string d = tmp("meaning-replay-");
  OK(open(d), err());
  R("reset");
  std::vector<Stored> stored;  // every version as the session added it
  auto commit = [&](const std::string& r, const std::string& text) {  // what the page does on Store
    const std::string c = put(r, text);
    if (c == "unchanged") return;
    const long time = log(r).at(0).time;
    J rec = get(r);
    R("add", {c, std::to_string(time), js(rec)});
    stored.push_back({r, c, rec});
  };
  const std::vector<std::string> refs = {"arch", "ops", "plan"};
  commit("arch", "Checkout Svc depends on Payment Gateway. Latency of Checkout Svc is 200 ms.");
  commit("ops", "Latency of Checkout Service is 450 ms. Ledger DB blocks Archive Job.");
  commit("arch", "Checkout Service depends on Payment Gateway. Payment Gateway depends on Ledger DB. Latency of Checkout Service is 200 ms.");
  commit("plan", "Payment Gateway supersedes Legacy Billing. We decided to use Ledger DB because it is reliable.");
  commit("ops", "Latency of Checkout Service is 450 ms. Ledger DB blocks Archive Job.");  // unchanged: no version
  commit("ops", "Latency of Checkout Service is 300 ms.");
  commit("arch", "Checkout Service depends on Payment Gateway. Payment Gateway depends on Ledger DB.");
  const J session = snapshot(stored, refs);
  EQN(at(session, "history.0").a.size(), 3);
  OK(re(S(session, "changed.answer"), "removed \\[Latency of Checkout Service is 200 ms\\.\\]"), S(session, "changed.answer"));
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
  // Each commit changed one source, so the knowledge diff across it is that source's record diff (semdiff of its versions).
  bool modified = false;
  for (size_t i = 0; i < stored.size(); i++) {
    const Stored* prev = nullptr;
    for (size_t k = 0; k < i; k++) if (stored[k].ref == stored[i].ref) prev = &stored[k];
    J before = stored[i].rec;
    if (!prev) { mut(mut(before, "source"), "hash") = str(""); for (const char* k : {"claims", "decisions", "caveats", "relationships", "entities"}) mut(before, k) = arr(); }
    else before = prev->rec;
    J sem = R("semdiff", {js(before), js(stored[i].rec)});
    const std::string what = stored[i].ref + "@" + stored[i].commit;
    const J& diff = at(session, "diffs." + std::to_string(i));
    EQS(S(sem, "cause"), "source_edit", what);
    EQJ(at(diff, "sources_changed"), jstrs({stored[i].ref}));
    EQJ(brief_diff(diff), brief_diff(sem), what);
    if (at(diff, "modified_claims").a.size()) modified = true;
  }
  OK(modified, "a figure changed between versions");
  close(); rm(d);
  const std::string e = tmp("meaning-empty-");
  OK(open(e), err());
  EQN(D(reason_load(), "facts"), 0);
  close(); rm(e);
}
TEST("store: raw sources are kept: unchanged source is unchanged, reanalyze makes no versions") {
  const std::string d = tmp("meaning-raw-");
  OK(open(d), err());
  const std::string v1 = "Alpha Service depends on Beta Service.", v2 = "Alpha Service depends on Gamma Service.", nul("A uses B.\0C uses D.", 20);
  put("doc", v1); put("doc", v2); put("nul", nul);
  EQJ(source("doc"), str(v2)); EQJ(source("nul"), str(nul)); OK(source("missing").t == 'n');
  EQS(reanalyze(), "unchanged"); EQS(reanalyze("doc"), "unchanged");
  EQS(reanalyze("missing"), "error: no stored source");
  EQN(log("doc").size(), 2);
  EQN(list().size(), 2);  // .src files are not records
  close(); rm(d);
}
TEST("store: a repository from before sources were kept: same source backfills, reanalyze upgrades, versions unchanged") {
  const std::string old = tmp("meaning-old-");
  // What an older analyzer stored: a record only (no .src), without source.analyzer and with different entities.
  const std::string text = "Ledger DB blocks Archive Job.";
  J rec = parse(analyze_impl(text, "old"));
  drop(mut(rec, "source"), "analyzer");
  J& ents = mut(rec, "entities"); ents.a.insert(ents.a.begin(), str("The Ledger"));
  mut(mut(rec, "claims").a[0], "claim") = str("Claim worded by the old analyzer.");
  GIT(old, "init", "-q");
  write_file(old + "/" + hash("old") + ".json", js(rec));
  GIT(old, "add", "-A"); GIT(old, "commit", "-q", "-m", "meaning: old");
  OK(open(old), err());
  EQN(log("old").size(), 1); OK(source("old").t == 'n');
  EQS(put("old", text), "unchanged");  // same source: no new version...
  EQJ(source("old"), str(text));         // ...but the source is now kept
  EQJ(get("old"), rec);                  // and the old analysis is untouched
  OK(is_commit(reanalyze()));
  EQJ(get("old"), parse(analyze_impl(text, "old")));  // now from this analyzer
  // What re-analysis changed is told apart from a source edit: same source hash, another analyzer.
  J r = R("semdiff", {js(rec), js(get("old"))});
  EQS(S(r, "cause"), "reanalysis");
  EQJ(at(r, "analyzer"), obj({{"from", str("")}, {"to", str(analyzer())}}));
  EQ(map(at(r, "removed_claims"), [](const J& c) { return at(c, "text"); }), "['Claim worded by the old analyzer.']");
  EQJ(map(at(r, "added_claims"), [](const J& c) { return at(c, "text"); }), jstrs({text}));
  EQ(at(r, "removed_entities"), "['the-ledger']");
  EQN(at(r, "added_relations").a.size() + at(r, "removed_relations").a.size(), 0);
  const J before = get("old");
  EQN(log("old").size(), 1);  // re-analysis is not a version
  OK(is_commit(put("old", text + " Archive Job uses Ledger DB.")));
  EQN(log("old").size(), 2);
  J edit = R("semdiff", {js(before), js(get("old"))});
  EQS(S(edit, "cause"), "source_edit");
  EQ(map(at(edit, "added_relations"), [](const J& x) { return str(edge3(x)); }), "['Archive Job uses Ledger DB']");
  EQN(at(edit, "removed_claims").a.size(), 0);
  // Replayed history: two versions; the first as last analyzed (re-analysis included), the current one as stored now.
  reason_load();
  J h = R("history", {"old"}), cur = R("query", {"", "", "", "", "", "", ""});
  EQN(h.a.size(), 2);
  OK(!contains(js(h), "old analyzer"));
  std::vector<std::string> a, b;
  for (auto& f : at(cur, "facts").a) a.push_back(S(f, "id"));
  const J now = get("old");
  for (auto& c : at(now, "claims").a) b.push_back(S(c, "id"));
  EQJ(jstrs(sorted(a)), jstrs(sorted(b)));
  close();
  GIT(old, "fsck", "--strict");
  EQS(GIT(old, "log", "--format=%s"), "meaning: old\nmeaning: reanalyze all sources\nmeaning: old (stored source)\nmeaning: old");
  rm(old);
}

// ---- counterfactual branches: each test on a fresh repository ----
const std::string ARCH = "Date: 2025-01-01\nCheckout Service depends on Ledger DB. Latency of Checkout Service must not exceed 300 ms.";
J names(const J& bs) { return map(bs, [](const J& x) { return arr({at(x, "name"), at(x, "head"), at(x, "ahead"), at(x, "behind")}); }); }
TEST("store: branches: a counterfactual is a git branch; puts on it leave main truth alone") {
  const std::string d = tmp("meaning-cf-");
  OK(open(d), err());
  OK(re(branch("what-if"), "empty store"));
  const std::string c1 = put("arch", ARCH);
  EQS(branch("what-if"), c1);
  OK(re(branch("what-if"), "branch exists"));
  OK(re(branch("bad..name"), "bad branch name"));
  const std::string c2 = put("metrics", "service,latency_ms\nCheckout Service,450\n", "what-if");
  OK(is_commit(c2), c2);
  OK(get("metrics").t == 'n');  // main does not see the branch's source
  EQS(S(get("metrics", "what-if"), "source.format"), "table");
  EQJ(source("metrics", "what-if"), str("service,latency_ms\nCheckout Service,450\n"));
  EQ(jstrs(sorted(refs_of(list("what-if")))), "['arch', 'metrics']");
  EQ(jstrs(refs_of(list())), "['arch']");
  EQJ(jstrs(commits(log("metrics", "what-if"))), jstrs({c2}));
  EQN(log("metrics").size(), 0);
  EQ(names(branches()), "[['master', true, 0, 0], ['what-if', false, 1, 0]]");
  OK(re(put("x", "X uses Y.", "missing"), "no such branch: missing"));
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
  put("arch", ARCH);
  branch("slow");
  const std::string tip = put("metrics", "service,latency_ms\nCheckout Service,450\n", "slow");
  J w = whatif("slow");
  EQS(S(w, "branch"), "slow"); EQS(S(w, "into"), "master"); EQS(S(w, "tip"), tip); EQN(D(w, "ahead"), 1); EQN(D(w, "behind"), 0);
  EQ(at(w, "sources"), "['metrics']"); EQ(at(w, "conflicts"), "[]");
  EQ(map(at(w, "diff.added_claims"), [](const J& c) { return at(c, "text"); }), "['Checkout Service latency is 450 ms.']");
  EQS(S(w, "diff.added_claims.0.commit"), tip);
  EQN(at(w, "violations").a.size(), 1); EQS(S(w, "violations.0.type"), "rule_violation"); EQS(S(w, "violations.0.certainty"), "definite");
  OK(includes(at(w, "touched"), "Checkout Service"), js(at(w, "touched")));
  OK(some(at(w, "impact"), [](const J& i) { return S(i, "entity") == "Checkout Service" && at(i, "blast_radius").t == 'd' && at(i, "main_blast_radius").t == 'd'; }));
  OK(at(w, "mergeable").t == 'b' && !D(w, "mergeable"));
  // The reasoner holds main truth and the counterfactual as its fork.
  EQN(at(R("rule_violations"), "violations").a.size(), 0);
  EQN(at(R("fork.rule_violations"), "violations").a.size(), 1);
  OK(re(S(R("fork.ask", {"What violates a rule?"}), "answer"), "450 ms"));
  // A clean branch: a new dependency, nothing broken.
  branch("cache");
  put("cache", "Checkout Service uses Redis Cache.", "cache");
  J ok = whatif("cache");
  EQ(at(ok, "violations"), "[]"); EQ(at(ok, "mergeable"), "true");
  EQ(map(at(ok, "diff.added_relations"), [](const J& r) { return str(edge3(r)); }), "['Checkout Service uses Redis Cache']");
  close(); rm(d);
}
TEST("store: merge: gated by the preview; a merge commit with two parents; history reads it as one version per source") {
  const std::string d = tmp("meaning-cf-");
  OK(open(d), err());
  const std::string c1 = put("arch", ARCH);
  branch("slow"); branch("cache"); branch("edit");
  const std::string t1 = put("metrics", "service,latency_ms\nCheckout Service,450\n", "slow");
  put("metrics", "service,latency_ms\nCheckout Service,460\n", "slow");  // two commits on the branch
  put("cache", "Checkout Service uses Redis Cache.", "cache");
  // refused: violations (unless forced), nothing to merge, a source both sides changed
  J no = merge("slow");
  EQ(at(no, "merged"), "false"); EQS(S(no, "reason"), "violations"); EQN(at(no, "preview.violations").a.size(), 1);
  OK(get("metrics").t == 'n');
  branch("empty");
  EQS(S(merge("empty"), "reason"), "nothing to merge");
  J clean = merge("cache");
  EQ(at(clean, "merged"), "true"); EQ(at(clean, "forced"), "false"); EQ(at(clean, "sources"), "['cache']");
  EQS(S(get("cache"), "source.ref"), "cache");
  J forced = merge("slow", true);
  EQ(at(forced, "merged"), "true"); EQ(at(forced, "forced"), "true"); EQN(at(forced, "violations").a.size(), 1);
  OK(re(S(get("metrics"), "claims.0.claim"), "460 ms"));
  // the merge is one version of each source, at the merge commit, on main's first-parent history
  EQJ(jstrs(commits(log("metrics"))), jstrs({S(forced, "commit")}));
  EQJ(jstrs(commits(log("arch"))), jstrs({c1}));
  EQN(log("metrics", "slow").size(), 2);
  OK(S(forced, "commit") != t1);
  // the reasoner was reloaded from main: the merged violation is now main truth
  EQN(at(R("rule_violations"), "violations").a.size(), 1);
  EQJ(map(R("commits"), [](const J& c) { return at(c, "commit"); }), jstrs({c1, S(clean, "commit"), S(forced, "commit")}));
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
  EQ(map(branches(), [](const J& b) { return at(b, "name"); }), "['edit', 'empty', 'master', 'slow']");
  close();
  GIT(d, "fsck", "--strict");
  EQN(lines(GIT(d, "rev-list", "--parents", "-n", "1", S(forced, "commit"))).at(0).size(), 3 * 40 + 2);  // commit + two parents
  OK(re(GIT(d, "log", "-1", "--format=%B", S(forced, "commit")), "merge slow[\\s\\S]*violations: 1\\nforced: yes"));
  EQ(jstrs(sorted(lines(GIT(d, "branch", "--format=%(refname:short)")))), "['edit', 'empty', 'master', 'slow']");
  rm(d);
}

// ---- snapshots and the CLI ----
std::string exported() { const char* p = store_export(); return p ? std::string(p) : "error: " + err(); }
J import_(const std::string& snap) {
  if (store_import_begin() < 0) return J();
  store_put_chunk(snap.data(), (int)snap.size());
  const char* p = store_import_end();
  return p ? parse(p) : str("error: " + err());
}
std::vector<std::string> snap_lines(const std::string& s) { std::vector<std::string> o; for (auto& l : lines(s)) if (!l.empty()) o.push_back(l); return o; }
TEST("store: snapshots: export every version with its time, import replays them byte for byte, with the same commits and the same reasoning") {
  const std::string d = tmp("meaning-snap-"), e = tmp("meaning-snap2-");
  const std::string bin("A uses B.\0C uses \xff\xfe D.", 23);
  OK(open(d), err());
  EQN(snap_lines(exported()).size(), 1);  // empty store: the header alone
  put("arch", "Checkout Service depends on Payment Gateway. Latency of Checkout Service is 200 ms.");
  put("ops", "Latency of Checkout Service is 450 ms. Ledger DB blocks Archive Job.");
  put("arch", "Checkout Service depends on Payment Gateway. Payment Gateway depends on Ledger DB.");
  put("blob", bin);
  put("notes/été", "Café Service uses Redis Cache.\n\tIndented \"quoted\" line.\n");
  branch("what");
  put("cache", "Checkout Service uses Redis Cache.", "what");  // another branch: not in main's snapshot
  const std::string snap = exported();
  const auto ls = snap_lines(snap);
  J h = parse(ls.at(0));
  EQS(S(h, "format"), "meaning-snapshot"); EQN(D(h, "version"), 1); EQS(S(h, "branch"), "master");
  EQN(D(h, "versions"), 5); EQN(D(h, "sources"), 4); EQN(D(h, "without_source"), 0);
  EQ(jstrs({S(parse(ls[1]), "ref"), S(parse(ls[2]), "ref"), S(parse(ls[3]), "ref")}), "['arch', 'ops', 'arch']");  // history order
  OK(at(parse(ls[4]), "source").t == 'n' && at(parse(ls[4]), "source_base64").t == 's', ls[4]);  // not UTF-8: base64
  EQN(snap_lines(([&] { On on("what"); return exported(); })()).size(), 7);  // a branch exports its own history
  J before = reason_load();
  const J commits_before = R("commits"), changed_before = R("ask", {"What changed?"});
  close();
  OK(open(e), err());
  J im = import_(snap);
  EQN(D(im, "imported"), 5); EQN(D(im, "unchanged"), 0); EQS(S(im, "from.commit"), S(h, "commit"));
  EQS(S(im, "commit"), S(h, "commit"));  // same sources, times and messages: the same commits
  EQS(exported(), snap);
  EQS(S(source("blob"), ""), bin);
  EQJ(reason_load(), before);
  EQJ(R("commits"), commits_before);
  EQJ(R("ask", {"What changed?"}), changed_before);
  // importing again (or into the store it came from) adds nothing
  J again = import_(snap);
  EQN(D(again, "imported"), 0); EQN(D(again, "unchanged"), 5); EQS(S(again, "commit"), "");
  // a newer version in a snapshot goes on top
  const std::string more = snap + "{\"ref\":\"ops\",\"time\":" + std::to_string(time(nullptr) + 5) + ",\"source\":\"Latency of Checkout Service is 300 ms.\"}\n";
  EQN(D(import_(more), "imported"), 1);
  OK(re(S(get("ops"), "claims.0.claim"), "300 ms"));
  // a bad snapshot is refused whole: nothing is stored
  const std::string head_before = S(branches(), "0.commit");
  OK(re(S(import_("{\"ref\":\"x\",\"source\":\"y\"}\n"), ""), "not a meaning snapshot"));
  OK(re(S(import_("{\"format\":\"meaning-snapshot\",\"version\":2}\n"), ""), "version 2 is not supported"));
  OK(re(S(import_(ls[0] + "\n{\"ref\":\"a\",\"source\":\"A uses B.\"}\nnot json\n"), ""), "line 3: not a JSON object"));
  OK(re(S(import_(ls[0] + "\n{\"ref\":\"a\"}\n"), ""), "line 2: no source"));
  OK(re(S(import_(""), ""), "empty snapshot"));
  EQS(S(branches(), "0.commit"), head_before);
  close();
  GIT(e, "fsck", "--strict");
  rm(d); rm(e);
}
// Runs the CLI in this process, as a shell would (stdin given as a string).
struct Cli { int rc; std::string out, err; };
Cli cli_(std::vector<std::string> args, const std::string& in = "") {
  close();
  Cli c{0, "", ""};
  c.rc = cli::run(args, [&] { return in; }, c.out, c.err);
  return c;
}
TEST("store: meaning-cli: put, get, list, log, export/import, branches, what-if, merge and reasoner ops on a plain git directory") {
  const std::string d = tmp("meaning-cli-"), e = tmp("meaning-cli2-"), file = d + "-snap.jsonl";
  auto C = [&](std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", d}); return cli_(a, in); };
  Cli put1 = C({"put", "arch"}, ARCH);
  EQN(put1.rc, 0); EQN(put1.out.size(), 41);  // a commit id and a newline
  EQS(C({"put", "arch"}, ARCH).out, "unchanged\n");
  write_file(d + "-ops.txt", "Latency of Checkout Service is 250 ms.");
  EQN(C({"put", "ops", d + "-ops.txt"}).rc, 0);
  EQS(S(parse(C({"get", "arch"}).out), "source.ref"), "arch");
  EQS(C({"source", "arch"}).out, ARCH);
  EQN(snap_lines(C({"list"}).out).size(), 2);
  EQN(snap_lines(C({"log", "arch"}).out).size(), 1);
  EQN(D(parse(C({"reason", "stats"}).out), "sources"), 2);
  OK(re(S(parse(C({"ask", "What", "depends", "on", "Ledger", "DB?"}).out), "answer"), "Checkout Service"));
  // a counterfactual branch: put on it, preview, merge (gated)
  EQN(C({"branch", "slow"}).rc, 0);
  EQN(C({"--branch", "slow", "put", "metrics"}, "service,latency_ms\nCheckout Service,450\n").rc, 0);
  EQN(at(parse(C({"whatif", "slow"}).out), "violations").a.size(), 1);
  EQS(S(parse(C({"merge", "slow"}).out), "reason"), "violations");
  EQ(at(parse(C({"merge", "slow", "--force"}).out), "merged"), "true");
  EQN(at(parse(C({"reason", "rule_violations"}).out), "violations").a.size(), 1);
  // workspaces scope reasoner ops as the page's switcher does
  C({"put", "serve"}, "Workspace: inference\nLlama Server uses KV Cache.");
  OK(re(C({"--workspace", "nope", "reason", "stats"}).err, "no workspace nope \\(the store has: inference, main"));
  EQS(S(parse(C({"--workspace", "inference", "reason", "workspace"}).out), "active"), "inference");
  EQS(S(parse(C({"reason", "workspace"}).out), "active"), "main");
  // export to a file, import it elsewhere: same snapshot, same answers
  Cli ex = C({"export", file});
  EQN(ex.rc, 0); EQS(S(parse(ex.out), "format"), "meaning-snapshot");
  Cli im = cli_({"--repo", e, "import", file});
  EQN(im.rc, 0);
  std::string snap;
  cli::read_file(file, snap);
  // the same versions (the merge's version is a put of its own there, so the head commit differs)
  const auto again = snap_lines(cli_({"--repo", e, "export"}).out), want = snap_lines(snap);
  EQJ(jstrs(std::vector<std::string>(again.begin() + 1, again.end())), jstrs(std::vector<std::string>(want.begin() + 1, want.end())));
  auto texts = [](const J& v) { return map(at(v, "violations"), [](const J& x) { return arr({at(x, "rule.text"), at(x, "statement.text"), at(x, "certainty")}); }); };
  EQJ(texts(parse(cli_({"--repo", e, "reason", "rule_violations"}).out)), texts(parse(C({"reason", "rule_violations"}).out)));
  EQN(D(parse(cli_({"--repo", e, "import"}, snap).out), "unchanged"), D(parse(ex.out), "versions"));  // stdin
  // errors: exit status and message
  Cli bad = C({"frobnicate"});
  EQN(bad.rc, 2); OK(re(bad.err, "bad command"));
  EQN(C({"get", "nope"}).rc, 1);
  EQN(C({"--color", "x", "list"}).rc, 2);
  EQN(C({"reason", "no-such-op"}).rc, 1);
  EQN(C({"help"}).rc, 0);
  std::string readme;  // the README states the same release and formats (the suite runs from the repository root)
  OK(cli::read_file("README.md", readme), "README.md");
  OK(readme.find(std::string("**Version ") + kReleaseVersion + "** (analyzer " + kAnalyzerVersion + ", record schema " + kSchemaVersion + ", snapshot format 1, micro-program format " + std::to_string(kMmprogVersion) +
                        ", synaptic program format " + std::to_string(kSynprogVersion) + ")") != std::string::npos,
     "README.md does not state version " + std::string(kReleaseVersion));
  EQS(cli_({"--version"}).out, std::string("meaning-cli ") + kReleaseVersion + " (analyzer " + kAnalyzerVersion + ", schema " + kSchemaVersion + ", snapshot 1, mmprog " + std::to_string(kMmprogVersion) + ", synprog " + std::to_string(kSynprogVersion) + ")\n");
  GIT(d, "fsck", "--strict");
  OK(re(GIT(d, "log", "--format=%s"), "meaning: merge slow"));
  rm(d); rm(e); rm(file); rm(d + "-ops.txt");
}
// ---- capsules: every stored version packaged losslessly, from the real repository ----
std::vector<std::string> nonempty(const std::string& s) { std::vector<std::string> o; for (auto& l : lines(s)) if (!l.empty()) o.push_back(l); return o; }
TEST("store: capsules: the demo and inference commits round-trip losslessly; record ids are git's blobs; reanalyze, new versions and branches keep it so") {
  const std::string d = tmp("meaning-caps-");
  OK(open(d), err());
  for (auto& s : demo_ingest()) OK(is_commit(put(s[1], s[4])), s[1]);
  J ck = parse(out(store_capsule_check()));
  EQJ(at(ck, "lossless"), boolean(true)); EQJ(at(ck, "reasoning_identical"), boolean(true)); EQ(at(ck, "problems"), "[]");
  EQN(D(ck, "versions"), 16); EQN(D(ck, "git_blob_ids"), 16); EQN(D(ck, "record_ids"), 16); OK(D(ck, "probes") > 200);
  EQS(S(ck, "head"), GIT(d, "rev-parse", "HEAD"));
  // JSON Lines: a header, then one capsule per version; each record id is a blob git holds with exactly the record's bytes,
  // each base commit a commit that git knows, and the inference workspace travels with its records.
  const std::string jl = out(store_capsules(0));
  const auto ls = nonempty(jl);
  EQN(ls.size(), 17);
  EQS(S(parse(ls[0]), "format"), "meaning-capsules"); EQN(D(parse(ls[0]), "capsules"), 16);
  std::set<std::string> workspaces;
  for (size_t i = 1; i < ls.size(); i++) {
    cap::Capsule c;
    std::string why;
    OK(cap::verify_json(ls[i], c, why), why);
    EQS(GIT(d, "cat-file", "-t", c.record_id), "blob"); EQS(GIT(d, "cat-file", "-t", c.commit), "commit");
    EQS(GIT(d, "cat-file", "-p", c.record_id), c.record);
    EQS(S(get(S(parse(c.record), "source.ref")), "source.ref"), S(parse(c.record), "source.ref"));
    workspaces.insert(c.workspace);
  }
  EQ(jstrs(std::vector<std::string>(workspaces.begin(), workspaces.end())), "['inference', 'main']");
  // The wire form: a packed list, every capsule verified, the same records in the same order.
  const std::string wire = out(store_capsules(1));
  std::vector<std::string> wires;
  OK(cap::unpack(wire, wires)); EQN(wires.size(), 16);
  for (size_t i = 0; i < wires.size(); i++) {
    cap::Capsule a, b;
    std::string why;
    OK(cap::verify_wire(wires[i], a, why), why); OK(cap::verify_json(ls[i + 1], b, why), why);
    EQS(a.record, b.record); EQS(a.id, b.id); EQS(cap::to_json(a), ls[i + 1]);
  }
  OK(wire.size() < jl.size() / 2, std::to_string(wire.size()) + " wire bytes, " + std::to_string(jl.size()) + " JSON");
  // Rehydrated from the capsules alone, the reasoner answers as the store's own history does.
  J loaded = reason_load();
  const std::string stats = reason_impl("stats", ""), audit = reason_impl("audit", ""), conflicts = reason_impl("conflicts.history", "");
  EQN(D(parse(reason_impl("capsule.load", "main\t" + jl)), "loaded"), 16);
  EQS(reason_impl("stats", ""), stats); EQS(reason_impl("audit", ""), audit); EQS(reason_impl("conflicts.history", ""), conflicts);
  // Re-analysis with the same analyzer makes no versions and changes no capsule; a new version is one more capsule.
  reanalyze();
  EQS(out(store_capsules(0)), jl);
  OK(is_commit(put("demo/arch", demo_ingest()[0][4] + "\nLedger DB depends on Archive Store.")));
  ck = parse(out(store_capsule_check()));
  EQJ(at(ck, "lossless"), boolean(true)); EQJ(at(ck, "reasoning_identical"), boolean(true)); EQN(D(ck, "versions"), 17); EQN(D(ck, "git_blob_ids"), 17);
  // A counterfactual branch: its capsules (main's plus its own) rehydrate to the violations the what-if preview finds.
  std::string ref, text;
  OK(preset_source("cache-ttl-30m", ref, text));
  branch("ttl-30m");
  const std::string tip = put(ref, text, "ttl-30m");
  OK(is_commit(tip), tip);
  J w = whatif("ttl-30m");
  EQN(at(w, "violations").a.size(), 1); EQJ(at(w, "mergeable"), boolean(false));
  std::string mine, theirs;
  { On on("ttl-30m"); theirs = out(store_capsules(0)); }
  mine = out(store_capsules(0));
  std::set<std::string> main_ids;
  for (auto& l : nonempty(mine)) main_ids.insert(S(parse(l), "capsule_id"));
  std::string extra;
  for (auto& l : nonempty(theirs)) if (!main_ids.count(S(parse(l), "capsule_id")) && S(parse(l), "format").empty()) extra += l + "\n";
  EQN(nonempty(extra).size(), 1);
  EQS(S(parse(nonempty(extra)[0]), "base_commit_sha"), tip);
  reason_impl("capsule.load", "main\t" + mine);
  EQN(D(parse(reason_impl("capsule.load", "fork\t" + extra)), "loaded"), 1);
  J v = parse(reason_impl("violations", ""));
  auto kinds = [](const J& a) { return map(a, [](const J& x) { return arr({at(x, "type"), at(x, "certainty"), at(x, "rule.text")}); }); };
  EQJ(kinds(v), kinds(at(w, "violations")));
  EQS(S(v, "0.rule.text"), "Do not cache past 15 minutes.");
  // The QPU's capsule circuits run the set the store packaged last (this branch's main: 17 versions).
  J q = parse(reason_impl("qpu.run", "{\"circuit\":\"capsules\",\"n\":10,\"batch\":0,\"timings\":false}"));
  EQN(D(q, "batch"), 17); EQ(arr({at(q, "pass.f64"), at(q, "pass.f32")}), "[true, true]"); EQJ(at(q, "exact_params_intact"), boolean(true));
  GIT(d, "fsck", "--strict");
  close(); rm(d);
}
TEST("store: meaning-cli: capsules (JSON Lines and wire), capsule-check, rehydrate to the exact records, qpu and qpu-bench") {
  const std::string d = tmp("meaning-cli-caps-"), fj = d + "-caps.jsonl", fw = d + "-caps.bin";
  auto C = [&](std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", d}); return cli_(a, in); };
  for (auto& s : demo_ingest()) EQN(C({"put", s[1]}, s[4]).rc, 0);
  Cli j = C({"capsules", fj});
  EQN(j.rc, 0); OK(re(j.out, "^wrote [0-9]+ bytes to "), j.out);
  EQN(C({"capsules", "--wire", fw}).rc, 0);
  std::string jl, wb;
  cli::read_file(fj, jl); cli::read_file(fw, wb);
  EQS(C({"capsules"}).out, jl);
  EQS(wb.substr(0, 4), "MCAL");
  // rehydrate: each record, exactly, one per line: from JSON Lines, from the binary file, and from stdin.
  std::string records;
  for (size_t i = 1; i < nonempty(jl).size(); i++) { cap::Capsule c; std::string why; cap::verify_json(nonempty(jl)[i], c, why); records += c.record + "\n"; }
  Cli r1 = C({"rehydrate", fj}), r2 = C({"rehydrate", fw}), r3 = C({"rehydrate"}, jl);
  EQN(r1.rc, 0); EQS(r1.out, records); EQS(r2.out, records); EQS(r3.out, records);
  EQN(nonempty(records).size(), 16);
  // A damaged file is refused with the reason.
  std::string bad = wb;
  bad[bad.size() / 2] ^= 0x10;
  write_file(fw, bad);
  Cli rb = C({"rehydrate", fw});
  EQN(rb.rc, 1); OK(re(rb.err, "checksum|record|capsule"), rb.err);
  J ck = parse(C({"capsule-check"}).out);
  EQJ(at(ck, "lossless"), boolean(true)); EQJ(at(ck, "reasoning_identical"), boolean(true)); EQN(D(ck, "git_blob_ids"), 16);
  J q = parse(C({"qpu", "{\"circuit\":\"capsules\",\"n\":8,\"batch\":0,\"timings\":false}"}).out);
  EQN(D(q, "batch"), 16); EQ(arr({at(q, "pass.f64"), at(q, "pass.f32")}), "[true, true]");
  J p = parse(C({"qpu", "{\"circuit\":\"pow2_phase\",\"n\":8,\"alpha\":\"77\",\"timings\":false}"}).out);
  EQN(D(p, "peak"), 77);
  EQN(C({"qpu", "{\"n\":99}"}).rc, 1);
  J b = parse(C({"qpu-bench"}).out);
  EQS(S(b, "backend"), "cpu"); EQN(at(b, "runs").a.size(), 5);
  OK(every(at(b, "runs"), [](const J& r) { return D(r, "pass.f64") && D(r, "pass.f32") && D(r, "fused_steps") < D(r, "unfused_steps"); }));
  rm(d); rm(fj); rm(fw);
}

// ---- micro-programs (src/mmprog.cpp) through the store ----
std::string mm_export(const std::string& spec) { const char* p = store_mmprog_export(spec.c_str()); return p ? std::string(p) : "error: " + err(); }
std::string program_bytes(const std::string& env) { std::string w; cap::unb64(S(parse(env), "program"), w); return w; }
void feed(const std::string& data) { store_import_begin(); store_put_chunk(data.data(), (int)data.size()); }
J mm_import(const std::string& prog, const std::string& base = "") {
  if (!base.empty()) { feed(base); store_mmprog_base(); }
  return import_(prog);
}
J mm_read(const std::string& op, const std::string& prog, const std::string& base = "") {
  if (!base.empty()) { feed(base); store_mmprog_base(); }
  feed(prog);
  const char* p = store_mmprog_read(op.c_str());
  return p ? parse(p) : str("error: " + err());
}
std::string head_of(const std::string& repo) { return trim(GIT(repo, "rev-parse", "HEAD")); }
TEST("store: micro-programs: a lossless-full program replays every version with the same commits; again adds nothing; micro-compact and damaged programs are refused; a failed import is rolled back") {
  const std::string d = tmp("meaning-mm-"), e = tmp("meaning-mm2-"), f = tmp("meaning-mm3-"), g = tmp("meaning-mm4-");
  OK(open(d), err());
  for (auto& s : demo_ingest()) put(s[1], s[4]);
  const std::string L = mm_export("{}"), C = mm_export(R"({"profile":"micro-compact"})"), Ljson = L;
  const J lj = parse(L), cj = parse(C);
  EQS(S(lj, "format"), "meaning-mmprog"); EQS(S(lj, "profile"), "lossless-full"); EQS(S(cj, "profile"), "micro-compact");
  EQN(D(lj, "telemetry.capsules"), 16); EQN(D(lj, "telemetry.sources"), 16); EQN(D(cj, "telemetry.sources"), 0);
  OK(D(lj, "telemetry.savings_vs_json_pct") >= 90 && D(cj, "telemetry.savings_vs_json_pct") >= 90, L.substr(0, 400));
  const std::string lb = program_bytes(L), cb = program_bytes(C);
  EQS(lb.substr(0, 4), "MMPG"); EQN(lb.size(), D(lj, "bytes"));
  // Re-executed in every engine mode straight from the bytes (nothing stored).
  EQ(at(mm_read("run:all", lb), "match"), "true");
  EQ(at(mm_read("run:parity", cb), "match"), "true");
  EQN(at(mm_read("inspect", L), "capsules").a.size(), 16);
  close();
  // Into an empty store: every version, with the same commits (same sources, times and messages).
  OK(open(e), err());
  J im = mm_import(lb);
  EQN(D(im, "imported"), 16); EQN(D(im, "unchanged"), 0); EQN(D(im, "records_verified"), 16); EQN(D(im, "without_source"), 0);
  EQS(S(im, "from.head"), head_of(d)); EQS(S(im, "commit"), head_of(d));
  EQS(GIT(e, "log", "--format=%H %at %s"), GIT(d, "log", "--format=%H %at %s"));
  // Again, as the JSON envelope or as base64: nothing new.
  J again = mm_import(Ljson), again64 = mm_import(cap::b64(lb));
  EQN(D(again, "imported"), 0); EQN(D(again, "unchanged"), 16); EQN(D(again64, "unchanged"), 16);
  // Refused whole, the branch as it was: micro-compact (no verbatim text), damaged, truncated, not a program.
  const std::string before = head_of(e);
  OK(re(S(mm_import(cb)), "micro-compact program cannot be imported"), S(mm_import(cb)));
  std::string bad = lb; bad[bad.size() / 2] ^= 0x20;
  OK(re(S(mm_import(bad)), "checksum mismatch"), S(mm_import(bad)));
  OK(re(S(mm_import(lb.substr(0, lb.size() - 7))), "truncated micro-program"));
  OK(re(S(mm_import("MMPG")), "truncated micro-program"));
  OK(re(S(mm_import("not json at all\n")), "not a meaning snapshot or micro-program"));
  EQS(head_of(e), before);
  close();
  GIT(e, "fsck", "--strict");
  // A put that fails midway rolls the branch back: on a branch with history, and on an empty store (no ref left behind).
  OK(open(f), err());
  put("keep", "Checkout Service depends on Payment Gateway.");
  const std::string keep = head_of(f);
  g_import_fail_at = 5;
  J failed = mm_import(lb);
  g_import_fail_at = -1;
  OK(re(S(failed), "failing as the test asked.*nothing imported: the branch is as it was"), S(failed));
  EQS(head_of(f), keep);
  EQN(nonempty(GIT(f, "log", "--format=%H")).size(), 1);
  g_import_fail_at = 2;
  J failed_snap = import_(([&] { close(); open(d); const std::string s = exported(); close(); open(f); return s; })());
  g_import_fail_at = -1;
  OK(re(S(failed_snap), "nothing imported"), S(failed_snap));
  EQS(head_of(f), keep);
  EQN(D(mm_import(lb), "imported"), 16);  // and then it imports
  close();
  OK(open(g), err());
  g_import_fail_at = 3;
  OK(re(S(mm_import(lb)), "nothing imported"));
  g_import_fail_at = -1;
  EQS(trim(GIT(g, "for-each-ref")), "");
  EQN(D(mm_import(lb), "imported"), 16);
  EQS(GIT(g, "log", "--format=%H"), GIT(d, "log", "--format=%H"));
  close();
  GIT(f, "fsck", "--strict"); GIT(g, "fsck", "--strict");
  rm(d); rm(e); rm(f); rm(g);
}
TEST("store: micro-programs: deltas across commits (since a commit, or from a base program) apply on import; a delta without its base is refused") {
  const std::string d = tmp("meaning-mmd-"), e = tmp("meaning-mmd2-"), f = tmp("meaning-mmd3-");
  OK(open(d), err());
  const auto demo = demo_ingest();
  for (size_t i = 0; i < 12; i++) put(demo[i][1], demo[i][4]);
  const std::string c12 = head_of(d);
  for (size_t i = 12; i < demo.size(); i++) put(demo[i][1], demo[i][4]);
  const std::string base = mm_export(R"({"at":")" + c12 + R"("})"), full = mm_export("{}"), delta = mm_export(R"({"since":")" + c12 + R"("})");
  EQN(D(parse(base), "telemetry.capsules"), 12);
  const J dj = parse(delta);
  EQ(at(dj, "delta"), "true");
  EQS(S(dj, "base_digest"), S(parse(base), "digest")); EQS(S(dj, "target_digest"), S(parse(full), "digest"));
  OK(D(dj, "delta_bytes") * 5 < D(dj, "target_bytes"), delta.substr(0, 300));
  feed(base); store_mmprog_base();
  EQS(program_bytes(mm_export(R"({"delta":true})")), program_bytes(delta));  // the same delta from the base program
  OK(re(mm_export(R"({"at":"0123456789012345678901234567890123456789"})"), "no such commit"));
  EQ(at(mm_read("run:parity", program_bytes(delta), program_bytes(base)), "match"), "true");
  close();
  // The base first, then the delta: its base is the branch's own program, so no base needs giving.
  OK(open(e), err());
  EQN(D(mm_import(program_bytes(base)), "imported"), 12);
  J dl = mm_import(program_bytes(delta));
  EQN(D(dl, "imported"), 4); EQN(D(dl, "unchanged"), 12); EQ(at(dl, "from.delta"), "true");
  EQS(GIT(e, "log", "--format=%H"), GIT(d, "log", "--format=%H"));
  close();
  OK(open(f), err());
  OK(re(S(mm_import(program_bytes(delta))), "this is a delta program, and the branch's own program is not its base"));
  EQS(trim(GIT(f, "for-each-ref")), "");
  EQN(D(mm_import(program_bytes(delta), program_bytes(base)), "imported"), 16);
  EQS(GIT(f, "log", "--format=%H"), GIT(d, "log", "--format=%H"));
  close();
  rm(d); rm(e); rm(f);
}
TEST("store: meaning-cli mmprog: export (binary, JSON, micro-compact, --at, --since, --base), import, inspect, run, delta, apply, demo, errors") {
  const std::string d = tmp("meaning-cli-mm-"), e = tmp("meaning-cli-mm2-"), x = d + "-x";
  auto C = [&](const std::string& repo, std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", repo}); return cli_(a, in); };
  const auto demo = demo_ingest();
  for (size_t i = 0; i < demo.size(); i++) { EQN(C(d, {"put", demo[i][1]}, demo[i][4]).rc, 0); if (i == 11) write_file(x + ".c12", trim(GIT(d, "rev-parse", "HEAD"))); }
  std::string c12;
  cli::read_file(x + ".c12", c12);
  Cli ex = C(d, {"mmprog", "export", x + ".mmprog"});
  EQN(ex.rc, 0); OK(re(ex.out, "^wrote [0-9]+ bytes to .*\n\\{\"profile\":\"lossless-full\""), ex.out);
  EQN(C(d, {"mmprog", "export", "--json", x + ".json"}).rc, 0);
  EQN(C(d, {"mmprog", "export", "--profile", "micro-compact", x + "-c.mmprog"}).rc, 0);
  EQN(C(d, {"mmprog", "export", "--at", c12, x + "-12.mmprog"}).rc, 0);
  EQN(C(d, {"mmprog", "export", "--since", c12, x + "-d.mmprog"}).rc, 0);
  EQN(C(d, {"mmprog", "export", "--base", x + "-12.mmprog", x + "-d2.mmprog"}).rc, 0);
  EQN(C(d, {"mmprog", "delta", x + "-12.mmprog", x + ".mmprog", x + "-d3.mmprog"}).rc, 0);
  EQN(C(d, {"mmprog", "apply", x + "-12.mmprog", x + "-d.mmprog", x + "-applied.mmprog"}).rc, 0);
  std::string full, dl, dl2, dl3, applied, js, stdout_bytes = C(d, {"mmprog", "export"}).out;
  cli::read_file(x + ".mmprog", full); cli::read_file(x + "-d.mmprog", dl); cli::read_file(x + "-d2.mmprog", dl2); cli::read_file(x + "-d3.mmprog", dl3);
  cli::read_file(x + "-applied.mmprog", applied); cli::read_file(x + ".json", js);
  EQS(stdout_bytes, full);
  OK(dl == dl2 && dl == dl3, "--since, --base and delta give the same delta");
  OK(applied == full, "apply gives the full program byte for byte");
  OK(dl.size() * 5 < full.size());
  EQS(S(parse(js), "format"), "meaning-mmprog");
  J ins = parse(C(d, {"mmprog", "inspect", x + ".json"}).out);
  EQN(at(ins, "capsules").a.size(), 16); EQS(S(ins, "header.magic"), "MMPG");
  for (auto file : {x + ".mmprog", x + "-c.mmprog"}) {
    Cli run = C(d, {"mmprog", "run", "all", file});
    EQN(run.rc, 0, file); EQ(at(parse(run.out), "match"), "true", file);
  }
  EQN(C(d, {"mmprog", "run", "parity", "--base", x + "-12.mmprog", x + "-d.mmprog"}).rc, 0);
  // import: a new store gets the same history; again: unchanged; micro-compact and a delta without its base refused.
  J im = parse(C(e, {"mmprog", "import", x + ".mmprog"}).out);
  EQN(D(im, "imported"), 16);
  EQS(GIT(e, "log", "--format=%H"), GIT(d, "log", "--format=%H"));
  EQN(D(parse(C(e, {"mmprog", "import"}, js).out), "unchanged"), 16);  // the envelope on stdin
  Cli cc = C(e, {"mmprog", "import", x + "-c.mmprog"});
  EQN(cc.rc, 1); OK(re(cc.err, "micro-compact program cannot be imported"), cc.err);
  std::string bad = full; bad[bad.size() / 3] ^= 1;
  write_file(x + "-bad.mmprog", bad);
  Cli b = C(e, {"mmprog", "inspect", x + "-bad.mmprog"});
  EQN(b.rc, 1); OK(re(b.err, "checksum mismatch"), b.err);
  write_file(x + "-cut.mmprog", full.substr(0, full.size() / 2));
  Cli t = C(e, {"mmprog", "import", x + "-cut.mmprog"});
  EQN(t.rc, 1); OK(re(t.err, "truncated micro-program"), t.err);
  EQN(C(e, {"mmprog", "export", "--profile", "tiny"}).rc, 2);
  EQN(C(e, {"mmprog", "frobnicate"}).rc, 2);
  Cli demo_run = C(e, {"mmprog", "demo"});
  EQN(demo_run.rc, 0); EQ(at(parse(demo_run.out), "ok"), "true");
  rm(d); rm(e);
  for (auto sfx : {".c12", ".mmprog", ".json", "-c.mmprog", "-12.mmprog", "-d.mmprog", "-d2.mmprog", "-d3.mmprog", "-applied.mmprog", "-bad.mmprog", "-cut.mmprog"}) std::remove((x + sfx).c_str());
}
// The long FineWeb-Edu documents (tests/data/fineweb-edu-large, 30-110 KB each) end to end: stored one commit each, through the
// store's API and through meaning-cli, exported as one lossless-full program, imported into new stores with the same commits,
// again with nothing new; a delta of the last four onto a store of the first four; snapshots agree with the programs.
TEST("store: long FineWeb-Edu documents: stored, exported as one program, imported into new stores with the same commits; a delta adds the rest; meaning-cli too") {
  const auto L = check::read_fineweb_large();
  if (L.empty()) {
    const char* req = getenv("MEANING_REQUIRE_FINEWEB");
    OK(!(req && *req == '1'), "MEANING_REQUIRE_FINEWEB=1, and there are no long documents");
    printf("  (no long FineWeb-Edu documents: skipped)\n");
    return;
  }
  const std::string d = tmp("meaning-lg-"), e = tmp("meaning-lg2-"), f = tmp("meaning-lg3-");
  size_t raw = 0;
  OK(open(d), err());
  std::string c4;
  for (size_t i = 0; i < L.size(); i++) {
    put("fineweb-large/" + L[i].second, L[i].first);
    raw += L[i].first.size();
    if (i == 3) c4 = head_of(d);
  }
  EQN(nonempty(GIT(d, "log", "--format=%H")).size(), L.size());
  const std::string full = mm_export("{}"), base = mm_export(R"({"at":")" + c4 + R"("})"), delta = mm_export(R"({"since":")" + c4 + R"("})");
  const std::string snap = exported();
  const J t = at(parse(full), "telemetry");
  EQN(D(t, "capsules"), L.size()); EQN(D(t, "sources"), L.size()); EQN(D(t, "raw_source_bytes"), raw);
  const std::string fb = program_bytes(full), bb = program_bytes(base), db = program_bytes(delta);
  OK(fb.size() < raw, std::to_string(fb.size()) + " program bytes for " + std::to_string(raw) + " bytes of text");
  OK(D(t, "savings_vs_json_pct") > 90, js(t));
  OK(db.size() * 3 < fb.size() * 2, std::to_string(db.size()) + " delta bytes for a " + std::to_string(fb.size()) + "-byte program");
  EQ(at(mm_read("run:all", fb), "match"), "true");
  EQ(at(mm_read("run:parity", db, bb), "match"), "true");
  printf("  %zu documents, %zu bytes of text: program %zu bytes, delta of the last %zu %zu bytes, snapshot %zu bytes\n", L.size(), raw, fb.size(), L.size() - 4, db.size(), snap.size());
  close();
  // A new store from the program: every version, the same commits; again, nothing new.
  OK(open(e), err());
  J im = mm_import(fb);
  EQN(D(im, "imported"), L.size()); EQN(D(im, "records_verified"), L.size());
  EQS(GIT(e, "log", "--format=%H %at %s"), GIT(d, "log", "--format=%H %at %s"));
  EQN(D(mm_import(fb), "unchanged"), L.size());
  EQS(GIT(e, "ls-tree", "-r", "HEAD"), GIT(d, "ls-tree", "-r", "HEAD"));  // every source and record blob, byte for byte
  close();
  GIT(e, "fsck", "--strict");
  // The first four from the base program, the rest from the delta (its base is the branch's own program).
  OK(open(f), err());
  EQN(D(mm_import(bb), "imported"), 4);
  J dl = mm_import(db);
  EQN(D(dl, "imported"), L.size() - 4); EQN(D(dl, "unchanged"), 4); EQ(at(dl, "from.delta"), "true");
  EQS(GIT(f, "log", "--format=%H"), GIT(d, "log", "--format=%H"));
  close();
  // meaning-cli: put each document from stdin, export, import into a new directory: the same history; run every mode.
  const std::string g = tmp("meaning-lg-cli-"), h = tmp("meaning-lg-cli2-"), x = g + "-x";
  auto C = [&](const std::string& repo, std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", repo}); return cli_(a, in); };
  for (auto& doc : L) EQN(C(g, {"put", "fineweb-large/" + doc.second}, doc.first).rc, 0, doc.second);
  EQN(C(g, {"mmprog", "export", x + ".mmprog"}).rc, 0);
  std::string prog;
  cli::read_file(x + ".mmprog", prog);
  EQN(D(parse(C(g, {"mmprog", "inspect", x + ".mmprog"}).out), "telemetry.raw_source_bytes"), raw);
  EQN(prog.size() / 1000, fb.size() / 1000, "the same program but for its commits and times");
  Cli run = C(g, {"mmprog", "run", "all", x + ".mmprog"});
  EQN(run.rc, 0); EQ(at(parse(run.out), "match"), "true");
  J ci = parse(C(h, {"mmprog", "import", x + ".mmprog"}).out);
  EQN(D(ci, "imported"), L.size());
  EQS(GIT(h, "log", "--format=%H"), GIT(g, "log", "--format=%H"));
  EQN(D(parse(C(h, {"mmprog", "import", x + ".mmprog"}).out), "unchanged"), L.size());
  GIT(h, "fsck", "--strict");
  rm(d); rm(e); rm(f); rm(g); rm(h);
  std::remove((x + ".mmprog").c_str());
}
// ---- synaptic micro-programs (src/synaptic.cpp) through the store ----
std::string syn_export(const std::string& spec, const std::string& base = "") {
  if (!base.empty()) { feed(base); store_synprog_base(); }
  const char* p = store_synprog_export(spec.c_str());
  return p ? std::string(p) : "error: " + err();
}
J syn_read(const std::string& op, const std::string& prog) {
  feed(prog);
  const char* p = store_synprog_read(op.c_str());
  return p ? parse(p) : str("error: " + err());
}
TEST("store: synaptic programs: grown one segment per commit; appending keeps every earlier byte; nothing new is a no-op; both profiles verify against the branch") {
  const std::string d = tmp("meaning-syn-");
  OK(open(d), err());
  const auto demo = demo_ingest();
  for (size_t i = 0; i < 10; i++) put(demo[i][1], demo[i][4]);
  const std::string first = syn_export("{}");
  const J fj = parse(first);
  EQS(S(fj, "format"), "meaning-synprog"); EQS(S(fj, "profile"), "lossless-full");
  EQN(D(fj, "telemetry.delta_commits"), 10); EQN(D(fj, "appended_commits"), 10);
  const std::string fb = program_bytes(first);
  EQS(fb.substr(0, 4), "SYNP");
  for (size_t i = 10; i < demo.size(); i++) put(demo[i][1], demo[i][4]);
  // Appended: the first program's bytes are the start of the grown one, and it is the program compiled whole.
  const std::string grown = syn_export("{}", fb), whole = syn_export("{}");
  const J gj = parse(grown);
  EQN(D(gj, "appended_commits"), 6);
  const std::string gb = program_bytes(grown);
  EQS(gb.substr(0, fb.size()), fb);
  EQN(D(gj, "appended_bytes"), gb.size() - fb.size());
  EQS(gb, program_bytes(whole));
  size_t raw6 = 0;  // lossless-full stores the six commits' sources and rebuilds the rest: less than their text
  for (size_t i = 10; i < demo.size(); i++) raw6 += demo[i][4].size();
  OK(D(gj, "appended_bytes") < raw6, "six commits appended cost less than their sources' " + std::to_string(raw6) + " bytes: " + grown.substr(0, 200));
  // Nothing new: the same bytes.
  const J same = parse(syn_export("{}", gb));
  EQN(D(same, "appended_commits"), 0); EQS(program_bytes(js(same)), gb);
  // Run in every mode and verified against the branch, in both profiles.
  const std::string cb = program_bytes(syn_export(R"({"profile":"synaptic-compact"})"));
  EQ(at(syn_read("run:all", gb), "match"), "true");
  EQ(at(syn_read("run:parity", cb), "match"), "true");
  const J vl = syn_read("verify", gb), vc = syn_read("verify", cb);
  EQ(at(vl, "ok"), "true", js(vl)); EQ(at(vc, "ok"), "true", js(vc));
  EQN(D(vl, "sources_identical"), 16); EQN(D(vl, "records_identical"), 16); EQN(D(vl, "same_commit"), 16);
  EQ(at(vc, "sources_identical"), "null"); OK(D(vc, "spans") >= 80 && D(vc, "spans_verified") == D(vc, "spans"), js(vc));
  EQN(at(syn_read("inspect", gb), "segments").a.size(), 16);
  // A program from another history is not appended to.
  const std::string other = tmp("meaning-syn-o-");
  close();
  OK(open(other), err());
  put("x", "Checkout Service depends on Payment Gateway.");
  OK(re(syn_export("{}", gb), "not the same history"), syn_export("{}", gb));
  close();
  rm(d); rm(other);
}
TEST("store: synaptic programs: a lossless-full import replays every version with the same commits; again stores nothing; synaptic-compact, damaged and forged programs are refused") {
  const std::string d = tmp("meaning-syni-"), e = tmp("meaning-syni2-");
  OK(open(d), err());
  for (auto& s : demo_ingest()) put(s[1], s[4]);
  const std::string L = syn_export("{}"), C = syn_export(R"({"profile":"synaptic-compact"})"), lb = program_bytes(L), cb = program_bytes(C);
  close();
  OK(open(e), err());
  J im = import_(lb);
  EQN(D(im, "imported"), 16); EQN(D(im, "unchanged"), 0); EQN(D(im, "records_verified"), 16);
  EQS(S(im, "from.format"), "meaning-synprog"); EQN(D(im, "from.commits"), 16);
  EQS(GIT(e, "log", "--format=%H %at %s"), GIT(d, "log", "--format=%H %at %s"));
  J again = import_(L), again64 = import_(cap::b64(lb));
  EQN(D(again, "imported"), 0); EQN(D(again, "unchanged"), 16); EQN(D(again64, "unchanged"), 16);
  // The importing store's own program is the same bytes (the same commits, sources and times).
  EQS(program_bytes(syn_export("{}")), lb);
  const std::string before = head_of(e);
  OK(re(S(import_(cb)), "synaptic-compact program cannot be imported"), S(import_(cb)));
  std::string bad = lb; bad[bad.size() / 2] ^= 0x20;
  OK(re(S(import_(bad)), "checksum mismatch|chain digest|truncated|bad"), S(import_(bad)));
  OK(re(S(import_(lb.substr(0, lb.size() - 5))), "truncated synaptic program"), S(import_(lb.substr(0, lb.size() - 5))));
  OK(re(S(import_("SYNP")), "truncated synaptic program"));
  EQS(head_of(e), before);
  close();
  GIT(e, "fsck", "--strict");
  rm(d); rm(e);
}
TEST("store: synaptic programs: each codec option exports, verifies and grows with its own options (another is refused); lossless-full written in full imports; compare and codecs over the branch") {
  const std::string d = tmp("meaning-synx-"), e = tmp("meaning-synx2-");
  OK(open(d), err());
  const auto demo = demo_ingest();
  for (size_t i = 0; i < 10; i++) put(demo[i][1], demo[i][4]);
  const std::vector<std::string> specs = {R"({"profile":"synaptic-compact"})", R"({"profile":"synaptic-compact","frames":"drop_frames"})",
                                          R"({"profile":"synaptic-compact","frames":"keep_frames","single_witness":"group_all"})",
                                          R"({"profile":"synaptic-compact","derived":"materialize","tables":"inline"})", R"({"derived":"materialize"})"};
  const std::vector<std::string> frames = {"intern_templates", "drop_frames", "keep_frames", "intern_templates", "keep_frames"};
  std::vector<std::string> firsts;
  for (auto& sp : specs) { firsts.push_back(program_bytes(syn_export(sp))); OK(firsts.back().size() > 12, sp + ": " + syn_export(sp).substr(0, 200)); }
  for (size_t i = 10; i < demo.size(); i++) put(demo[i][1], demo[i][4]);
  for (size_t k = 0; k < specs.size(); k++) {
    const std::string grown = program_bytes(syn_export(specs[k], firsts[k])), whole = program_bytes(syn_export(specs[k]));
    EQS(grown.substr(0, firsts[k].size()), firsts[k], specs[k] + ": appended, its bytes kept");
    EQS(grown, whole, specs[k] + ": appended is the program compiled whole");
    const J v = syn_read("verify", whole);
    EQ(at(v, "ok"), "true", specs[k] + ": " + js(v));
    EQ(at(v, "parity"), "true", specs[k]);
    EQS(S(syn_read("inspect", whole), "header.codec.frames"), frames[k], specs[k]);
  }
  OK(re(syn_export(R"({"profile":"synaptic-compact","frames":"drop_frames"})", firsts[0]), "grows only with the options it was written with"), "another option on append is refused");
  OK(re(syn_export(R"({"tables":"sometimes"})"), "tables is one of"), syn_export(R"({"tables":"sometimes"})"));
  OK(re(syn_export(R"({"frames":"drop_frames"})"), "keeps its wording frames"), syn_export(R"({"frames":"drop_frames"})"));
  // The program against the branch's text and its micro-programs.
  const J cj = parse(syn_export(R"({"profile":"synaptic-compact","compare":true})"));
  OK(D(cj, "telemetry.compare.raw_bytes") > 0 && D(cj, "telemetry.compare.mmprog_bytes") > 0 && D(cj, "telemetry.compare.micro_compact_bytes") > 0, js(at(cj, "telemetry.compare")));
  EQN(D(cj, "telemetry.compare.program_bytes"), D(cj, "bytes"));
  OK(D(cj, "telemetry.records.single_witness") > 0 && D(cj, "telemetry.program_bytes") == D(cj, "bytes"), js(at(cj, "telemetry.records")));
  // Every variant over the branch (sizes only here).
  const char* r = store_synprog_codecs(R"({"runs":false,"variants":["synaptic-compact","synaptic-compact format-2"]})");
  OK(r != nullptr, err());
  const J cr = parse(r ? r : "{}");
  EQ(at(cr, "ok"), "true", js(cr).substr(0, 600));
  EQN(at(cr, "variants").a.size(), 2);
  auto bytes_of = [&](const std::string& name) { for (auto& v : at(cr, "variants").a) if (v.at("variant").s == name) return v.at("program_bytes").d; return -1.0; };
  OK(bytes_of("synaptic-compact") > 0 && bytes_of("synaptic-compact") < bytes_of("synaptic-compact format-2"), js(cr).substr(0, 600));
  OK(store_synprog_codecs(R"({"variants":["nonsense"]})") == nullptr && re(err(), "unknown codec variant"), err());
  // lossless-full written in full (single-witness records, interned tables) imports with the same commits.
  const std::string lm = program_bytes(syn_export(R"({"derived":"materialize"})"));
  close();
  OK(open(e), err());
  const J im = import_(lm);
  EQN(D(im, "imported"), 16); EQN(D(im, "records_verified"), 16);
  EQS(GIT(e, "log", "--format=%H %at %s"), GIT(d, "log", "--format=%H %at %s"));
  close();
  GIT(e, "fsck", "--strict");
  rm(d); rm(e);
}
TEST("store: meaning-cli synprog: export, append in place (a no-op with nothing new), import, inspect, run, verify, demo") {
  const std::string d = tmp("meaning-sync-"), e = tmp("meaning-sync2-"), file = d + "-prog.synprog";
  auto C = [&](const std::string& repo, std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", repo}); return cli_(a, in); };
  const auto demo = demo_ingest();
  for (size_t i = 0; i < 12; i++) EQN(C(d, {"put", demo[i][1]}, demo[i][4]).rc, 0);
  Cli ex = C(d, {"synprog", "export", file});
  EQN(ex.rc, 0, ex.err);
  OK(re(ex.out, "^wrote [0-9]+ bytes to .*\\(appended_commits 12"), ex.out);
  std::string before;
  OK(cli::read_file(file, before));
  for (size_t i = 12; i < demo.size(); i++) EQN(C(d, {"put", demo[i][1]}, demo[i][4]).rc, 0);
  Cli ap = C(d, {"synprog", "append", file});
  EQN(ap.rc, 0, ap.err);
  OK(re(ap.out, "appended_commits 4"), ap.out);
  std::string after;
  OK(cli::read_file(file, after));
  EQS(after.substr(0, before.size()), before);
  Cli ap2 = C(d, {"synprog", "append", file});
  OK(re(ap2.out, "appended_commits 0, appended_bytes 0"), ap2.out);
  std::string again;
  OK(cli::read_file(file, again));
  EQS(again, after);
  Cli in = C(d, {"synprog", "inspect", file});
  EQN(in.rc, 0); EQS(S(parse(in.out), "header.magic"), "SYNP");
  Cli ru = C(d, {"synprog", "run", "all", "--max-pipeline-bytes", "8192", file});
  EQN(ru.rc, 0, ru.out.substr(0, 400) + ru.err);
  OK(D(parse(ru.out), "modes.1.dispatch.chunks") > 1, "a small cap: several chunks");
  Cli ve = C(d, {"synprog", "verify", file});
  EQN(ve.rc, 0, ve.out);
  Cli im = C(e, {"synprog", "import", file});
  EQN(im.rc, 0, im.err);
  EQN(D(parse(im.out), "imported"), 16);
  EQN(D(parse(C(e, {"synprog", "import", file}).out), "imported"), 0);
  Cli js_ = C(e, {"synprog", "export", "--profile", "synaptic-compact", "--json"});
  EQS(S(parse(js_.out), "profile"), "synaptic-compact");
  EQN(C(e, {"synprog", "export", "--profile", "sideways"}).rc, 2);
  Cli dm = C(e, {"synprog", "demo"});
  EQN(dm.rc, 0, dm.out.substr(0, 600));
  // The codec options: exported with them, named in the header, kept on append (another is refused), compared.
  const std::string cfile = d + "-compact.synprog";
  Cli cx = C(d, {"synprog", "export", "--profile", "synaptic-compact", "--frames", "drop_frames", "--tables", "inline", "--compare", cfile});
  EQN(cx.rc, 0, cx.err);
  OK(re(cx.out, "\"compare\":\\{\"raw_bytes\":[0-9]+") && re(cx.out, "\"frames\":\"drop_frames\""), cx.out.substr(0, 400));
  Cli ci = C(d, {"synprog", "inspect", cfile});
  EQN(ci.rc, 0); EQS(S(parse(ci.out), "header.codec.frames"), "drop_frames"); EQS(S(parse(ci.out), "header.codec.tables"), "inline");
  EQN(C(d, {"synprog", "verify", cfile}).rc, 0);
  Cli bad = C(d, {"synprog", "export", "--profile", "synaptic-compact", "--frames", "keep_frames", "--append", cfile});
  EQN(bad.rc, 1); OK(re(bad.err, "grows only with the options it was written with"), bad.err);
  EQN(C(d, {"synprog", "export", "--frames", "sideways"}).rc, 1);
  Cli cd = C(d, {"synprog", "codecs", "demo", "--no-runs", "--variants", "synaptic-compact,synaptic-compact format-2"});
  EQN(cd.rc, 0, cd.out.substr(0, 400) + cd.err);
  EQN(at(parse(cd.out), "variants").a.size(), 2);
  Cli cbr = C(d, {"synprog", "codecs", "branch", "--variants", "synaptic-compact"});
  EQN(cbr.rc, 0, cbr.out.substr(0, 400) + cbr.err);
  EQ(at(parse(cbr.out), "variants.0.parity.classical_qpu_identical"), "true");
  EQN(C(d, {"synprog", "codecs", "sideways"}).rc, 2);
  rm(d); rm(e);
  std::remove(file.c_str());
  std::remove(cfile.c_str());
}

// meaning-cli ingest: no store, inputs and outputs streamed (src/stream.cpp); verify-capsules reads the stream a line at a time.
TEST("store: meaning-cli ingest: a document and datasets-server answers streamed into capsules; verify-capsules; tampering refused") {
  const std::string d = tmp("meaning-cli-ingest-"), doc = d + "/doc.txt", out = d + "/caps.jsonl", wout = d + "/caps.b64", idx = d + "/index.jsonl", rows = d + "/rows.json";
  std::string text;
  for (int i = 0; i < 12; i++) text += "Part " + std::to_string(i) + ". " + ARCH + "\n\n";
  write_file(doc, text);
  Cli r = cli_({"ingest", "--out", out, "--index", idx, "--ref", "arch", "--max-segment", "512", "--commit", "c1", "--time", "7", doc});
  EQN(r.rc, 0, r.err);
  J s = parse(r.out);
  EQN(D(s, "documents"), 1);
  OK(D(s, "parts") > 2, r.out);
  EQN(D(s, "bytes"), text.size());
  EQS(S(s, "encoding"), "json");
  OK(D(s, "peak_held") > 0 && D(s, "peak_held") <= (16 + 2) * 512, r.out);
  std::string caps, ix;
  cli::read_file(out, caps);
  cli::read_file(idx, ix);
  std::vector<cap::Capsule> cs;
  std::string why;
  OK(cap::read_set(caps, cs, why), why);
  EQN(cs.size(), D(s, "parts"));
  const auto il = snap_lines(ix);
  EQN(il.size(), cs.size() + 1);  // a line per part, then the document's
  std::string back;
  for (size_t i = 0; i + 1 < il.size() && i < cs.size(); i++) {
    J p = parse(il[i]);
    char k[32];
    snprintf(k, sizeof k, "arch#p%05zu", i);
    EQS(S(p, "part"), k);
    EQN(D(p, "base_offset"), back.size());
    EQN(D(p, "base_line"), 1 + std::count(back.begin(), back.end(), '\n'));
    const std::string part = text.substr(back.size(), (size_t)D(p, "bytes"));
    EQS(cs[i].record, analyze_impl(part, k), "each capsule carries its part's analysis");
    EQS(S(p, "record_id"), cs[i].record_id);
    EQS(cs[i].commit, "c1");
    EQN(cs[i].time, 7);
    back += part;
  }
  OK(back == text, "the parts are the document");
  J dl = parse(il.back());
  EQS(S(dl, "document"), "arch");
  EQS(S(dl, "sha1"), cap::sha1_hex(text));
  EQN(D(dl, "parts"), cs.size());
  // verify-capsules, and the same capsules as base64 wire lines (rehydrate gives every record back)
  Cli v = cli_({"verify-capsules", out});
  EQN(v.rc, 0, v.err);
  J vj = parse(v.out);
  EQN(D(vj, "capsules"), cs.size());
  EQN(cli_({"ingest", "--wire", "--out", wout, "--ref", "arch", "--max-segment", "512", "--commit", "c1", "--time", "7", doc}).rc, 0);
  Cli vw = cli_({"verify-capsules", wout});
  EQN(vw.rc, 0, vw.err);
  EQS(S(parse(vw.out), "records_sha1"), S(vj, "records_sha1"), "the same records either way");
  std::string recs;
  for (auto& c : cs) recs += c.record + "\n";
  EQS(cli_({"--repo", d + "/repo", "rehydrate", wout}).out, recs);
  // tampering: a record id, a record's bytes, a cut line
  std::string bad = caps;
  const size_t rid = bad.find("\"record_id\":\"") + 13;
  bad[rid] = bad[rid] == '0' ? '1' : '0';
  write_file(d + "/bad1.jsonl", bad);
  Cli b1 = cli_({"verify-capsules", d + "/bad1.jsonl"});
  EQN(b1.rc, 1);
  OK(re(b1.err, "line 1: record does not match its record_id"), b1.err);
  bad = caps;
  const size_t dep = bad.find("depends on", bad.find("\n") + 1);  // in the second capsule
  OK(dep != std::string::npos && dep < bad.find("\n", bad.find("\n") + 1));
  if (dep != std::string::npos) bad[dep] = 'D';
  write_file(d + "/bad2.jsonl", bad);
  Cli b2 = cli_({"verify-capsules", d + "/bad2.jsonl"});
  EQN(b2.rc, 1);
  OK(re(b2.err, "line 2: "), b2.err);
  write_file(d + "/bad3.jsonl", caps.substr(0, caps.size() - 40));
  EQN(cli_({"verify-capsules", d + "/bad3.jsonl"}).rc, 1);
  // datasets-server answers: each row's text a document R/<row_idx>, its other fields in the index
  write_file(rows, "{\"rows\":[{\"row_idx\":0,\"row\":{\"text\":" + jquote(ARCH) + ",\"id\":\"u0\",\"token_count\":30}},{\"row_idx\":5,\"row\":{\"text\":\"Ledger DB uses Disk\\u00e9.\",\"id\":\"u5\"}}]}");
  Cli rr = cli_({"ingest", "--rows", "--ref", "fw", "--out", out, "--index", idx, rows});
  EQN(rr.rc, 0, rr.err);
  EQN(D(parse(rr.out), "documents"), 2);
  EQN(D(parse(rr.out), "answers"), 1);
  cli::read_file(out, caps);
  cli::read_file(idx, ix);
  cs.clear();
  OK(cap::read_set(caps, cs, why), why);
  EQN(cs.size(), 2);
  if (cs.size() == 2) {
    EQS(cs[0].record, analyze_impl(ARCH, "fw/0"));
    EQS(cs[1].record, analyze_impl("Ledger DB uses Disk\xc3\xa9.", "fw/5"));
  }
  OK(contains(ix, "{\"document\":\"fw/5\",\"doc\":1,\"bytes\":22,\"lines\":1,\"parts\":1,\"sha1\":\"" + cap::sha1_hex("Ledger DB uses Disk\xc3\xa9.") + "\",\"meta\":{\"id\":\"u5\"}}"), ix);
  write_file(rows, "{\"rows\":[{\"row_idx\":0,\"row\":{\"text\":\"Ledger DB uses Di");
  Cli tr = cli_({"ingest", "--rows", "--out", out, rows});
  EQN(tr.rc, 1);
  OK(re(tr.err, "truncated"), tr.err);
  // usage errors
  EQN(cli_({"ingest", doc}).rc, 2);
  EQN(cli_({"ingest", "--out", out, "--ref", "x", doc, doc}).rc, 2);
  EQN(cli_({"ingest", "--out", out, "--frobnicate", doc}).rc, 2);
  EQN(cli_({"ingest", "--out", out, d + "/nope.txt"}).rc, 1);
  EQN(cli_({"verify-capsules"}).rc, 2);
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

TEST("store: ingest: documents streamed into the branch part by part, each part a version, committed in batches; their capsules are the branch's; capsule-check holds; again is unchanged") {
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
  EQS(S(s, "head"), GIT(d, "rev-parse", "HEAD"));
  EQS(commits.a.back().s, S(s, "head"));
  EQN(std::stoul(GIT(d, "rev-list", "--count", "HEAD")), commits.a.size());
  GIT(d, "fsck", "--strict");
  // Each part is a version of its own ref with its bytes and its analysis, as a put of the part would store it.
  std::string back;
  for (size_t i = 0; i + 1 < parts; i++) {
    char k[32];
    snprintf(k, sizeof k, "arch#p%05zu", i);
    const J& c = at(s, "capsules." + std::to_string(i));
    EQS(S(c, "part"), k); EQS(S(c, "ref"), "arch"); EQN(D(c, "index"), i); EQN(D(c, "base_offset"), back.size());
    const std::string part = S(source(k));
    EQN(D(c, "bytes"), part.size());
    EQS(jstr(get(k)), jstr(parse(analyze_impl(part, k))), k);
    EQN(log(k).size(), 1);
    EQS(log(k)[0].commit, S(c, "commit"));
    OK(includes(commits, S(c, "commit")), S(c, "commit"));
    back += part;
  }
  OK(back == text, "the parts are the document");
  EQS(S(source("notes/a")), note);
  EQS(S(s, "capsules." + std::to_string(parts - 1) + ".part"), "notes/a");
  // The capsules made as the parts were committed are the branch's: the same capsules, commit by commit (within a commit
  // the branch lists them in tree order), and the round trip holds.
  const auto ls = nonempty(out(store_capsules(0)));
  EQN(ls.size(), parts + 1);
  std::vector<std::string> branch_caps, ingest_caps;
  for (size_t i = 1; i < ls.size(); i++) {
    cap::Capsule c;
    std::string why;
    OK(cap::verify_json(ls[i], c, why), why);
    branch_caps.push_back(c.commit + " " + c.id + " " + c.record_id);
    const J& x = at(s, "capsules." + std::to_string(i - 1));
    ingest_caps.push_back(S(x, "commit") + " " + S(x, "capsule_id") + " " + S(x, "record_id"));
  }
  EQJ(jstrs(sorted(ingest_caps)), jstrs(sorted(branch_caps)));
  J ck = parse(out(store_capsule_check()));
  EQJ(at(ck, "lossless"), boolean(true)); EQJ(at(ck, "reasoning_identical"), boolean(true)); EQ(at(ck, "problems"), "[]");
  EQN(D(ck, "versions"), parts); EQN(D(ck, "git_blob_ids"), parts);
  // The reasoner loads the ingested parts like any other versions.
  EQN(D(reason_load(), "sources"), parts);
  // Again: nothing new, no commit. One part changed (same length, so the cuts stay): one version, one commit.
  J again = ingest({{"arch", text}, {"notes/a", note}}, "{\"max_segment\":512,\"commit_bytes\":1024}", 7);
  EQN(D(again, "stored"), 0); EQN(D(again, "unchanged"), parts); EQN(at(again, "commits").a.size(), 0);
  EQS(S(again, "head"), S(s, "head")); OK(!has(again, "capsules.0.commit") || at(again, "capsules.0.commit").t == 'n', jstr(again));
  std::string edited = text;
  const size_t at3 = edited.find("Part 3.") + 5;
  edited[at3] = '4';
  J one = ingest({{"arch", edited}}, "{\"max_segment\":512}");
  EQN(D(one, "stored"), 1); EQN(D(one, "unchanged"), parts - 2); EQN(at(one, "commits").a.size(), 1);
  EQN(nonempty(out(store_capsules(0))).size(), parts + 2);
  // A ref that comes twice before a commit: the earlier version is committed first, so both are versions.
  J dup = ingest({{"dup", "Ledger DB uses Disk A."}, {"dup", "Ledger DB uses Disk B."}}, "");
  EQN(D(dup, "stored"), 2); EQN(at(dup, "commits").a.size(), 2);
  EQN(log("dup").size(), 2);
  EQS(S(source("dup")), "Ledger DB uses Disk B.");
  // Errors: no store, calls out of order.
  close();
  EQN(store_ingest_begin(""), -1);
  OK(open(d), err());
  EQN(store_ingest_chunk("x", 1), -1);
  OK(store_ingest_end() == nullptr);
  EQN(store_ingest_begin("[1]"), -1);
  close();
  rm(d);
}

TEST("store: meaning-cli ingest --store: parts committed into the repository; their capsules are `capsules`; capsule-check; again adds nothing") {
  const std::string d = tmp("meaning-cli-ingest-store-"), repo = d + "/repo", doc = d + "/doc.txt", out = d + "/caps.jsonl", idx = d + "/index.jsonl";
  auto C = [&](std::vector<std::string> a, const std::string& in = "") { a.insert(a.begin(), {"--repo", repo}); return cli_(a, in); };
  std::string text;
  for (int i = 0; i < 40; i++) text += "Part " + std::to_string(i) + ". " + ARCH + "\n\n";
  write_file(doc, text);
  Cli r = C({"ingest", "--store", "--commit-bytes", "1024", "--max-segment", "512", "--ref", "arch", "--out", out, "--index", idx, doc});
  EQN(r.rc, 0, r.err);
  J s = parse(r.out);
  const size_t parts = (size_t)D(s, "parts");
  OK(parts > 4, r.out);
  EQN(D(s, "capsules"), parts);
  EQN(D(s, "store.stored"), parts); EQN(D(s, "store.unchanged"), 0);
  OK(at(s, "store.commits").a.size() > 1, r.out);
  EQS(S(s, "store.head"), GIT(repo, "rev-parse", "HEAD"));
  std::string caps, ix;
  cli::read_file(out, caps);
  cli::read_file(idx, ix);
  const auto ls = nonempty(C({"capsules"}).out);
  EQN(ls.size(), parts + 1);
  std::vector<std::string> branch_caps(ls.begin() + (ls.empty() ? 0 : 1), ls.end());
  EQJ(jstrs(sorted(nonempty(caps))), jstrs(sorted(branch_caps)), "--out gets the capsules `capsules` gives, in the parts' order");
  const auto il = snap_lines(ix);
  EQN(il.size(), parts + 1);
  for (size_t i = 0; i < parts && i < il.size(); i++) OK(includes(at(s, "store.commits"), S(parse(il[i]), "commit")), il[i]);
  J ck = parse(C({"capsule-check"}).out);
  EQJ(at(ck, "lossless"), boolean(true)); EQN(D(ck, "versions"), parts);
  EQN(cli_({"verify-capsules", out}).rc, 0);
  // Again: nothing stored, no commit, no capsule (each part's index line says so).
  Cli a = C({"ingest", "--store", "--max-segment", "512", "--ref", "arch", "--index", idx, doc});
  EQN(a.rc, 0, a.err);
  J aj = parse(a.out);
  EQN(D(aj, "store.stored"), 0); EQN(D(aj, "store.unchanged"), parts); EQN(at(aj, "store.commits").a.size(), 0); EQN(D(aj, "capsules"), 0);
  cli::read_file(idx, ix);
  OK(contains(snap_lines(ix)[0], "\"commit\":null"), snap_lines(ix)[0]);
  // --rows into the store: each row a document of its own.
  write_file(d + "/rows.json", "{\"rows\":[{\"row_idx\":0,\"row\":{\"text\":" + jquote(ARCH) + "}},{\"row_idx\":5,\"row\":{\"text\":\"Ledger DB uses Disk A.\"}}]}");
  Cli rr = C({"ingest", "--store", "--rows", "--ref", "fw", d + "/rows.json"});
  EQN(rr.rc, 0, rr.err);
  EQN(D(parse(rr.out), "store.stored"), 2);
  EQS(C({"source", "fw/5"}).out, "Ledger DB uses Disk A.");
  // `capsules` writes the branch's capsules as they are made, a block of 16 at a time: over many blocks, the same bytes
  // as the store's whole capsule set, as JSON Lines and as wire.
  Cli small = C({"ingest", "--store", "--max-segment", "64", "--ref", "small", doc});
  EQN(small.rc, 0, small.err);
  OK(D(parse(small.out), "parts") > 64, small.out);
  const std::string jl = C({"capsules"}).out;
  EQN(C({"capsules", "--wire", d + "/caps.bin"}).rc, 0);
  std::string wb;
  cli::read_file(d + "/caps.bin", wb);
  OK(open(repo), err());
  EQS(store_test::out(store_capsules(0)), jl);
  EQS(store_test::out(store_capsules(1)), wb);
  close();
  OK(nonempty(jl).size() > 128, std::to_string(nonempty(jl).size()));
  // Usage: the capsules' commit and time are the store's.
  EQN(C({"ingest", "--store", "--commit", "c1", doc}).rc, 2);
  rm(d);
}

}  // namespace store_test

int main(int argc, char** argv) { return check::main(argc, argv, "store"); }
