// Git-repo store for meaning records on libgit2, compiled to WebAssembly together with the analyzer (see build.sh).
// Each source ref maps to two files named by hash(ref): <h>.src holds the raw source as given, <h>.json its analysis.
// A version of a source is a commit that changed the source itself. Re-analysing stored sources (store_reanalyze) commits new
// analyses without creating versions, so an analyzer upgrade never looks like an edit. Repositories written before .src files
// existed keep working: a record's source.hash identifies its source, and putting the same source again stores the .src file.
// The C API is incremental so the JS wrapper can stream: put as begin/chunk/end, list and log as pull iterators.
#include <git2.h>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

#include "meaning.cpp"

namespace {
constexpr const char* kPrefix = "meaning: ";
git_repository* g_repo = nullptr;
std::string g_err, g_ret;  // g_ret backs every returned pointer until the next call

// put state
std::string g_put_ref, g_put_buf;
bool g_putting = false;

// iterator state (list walks the HEAD tree, log reads a copy of one source's versions from the version index)
git_tree* g_it_tree = nullptr;
size_t g_it_index = 0;
// A version of a source: its commit and time, its record there, the record it replaced (the first parent's, if any), and the
// position of its commit in history (oldest first), which orders versions of different sources.
struct Version { git_oid commit; long long time; git_oid record, before; bool has_before; long long seq; };
std::vector<Version> g_it_versions;  // oldest first; store_next pops from the back

int fail(const char* what) {
  const git_error* e = git_error_last();
  g_err = std::string(what) + ": " + (e ? e->message : "error");
  return -1;
}
std::string base_for(const std::string& ref) { return hash(ref); }
bool ends_with(const std::string& s, const char* suffix) {
  const size_t n = strlen(suffix);
  return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}
const char* ret(const std::string& s) { g_ret = s; return g_ret.c_str(); }

void iter_reset() {
  if (g_it_tree) git_tree_free(g_it_tree);
  g_it_tree = nullptr; g_it_index = 0; g_it_versions.clear();
}

// Loads HEAD commit and tree; returns 0 if present, 1 if the repo is empty, -1 on error.
int load_head(git_commit** commit, git_tree** tree) {
  git_oid id;
  *commit = nullptr; *tree = nullptr;
  if (git_reference_name_to_id(&id, g_repo, "HEAD") != 0) return 1;
  if (git_commit_lookup(commit, g_repo, &id) < 0 || git_commit_tree(tree, *commit) < 0) return fail("head");
  return 0;
}

// Blob id of `name` in `tree`, if present.
bool entry_id(const git_tree* tree, const std::string& name, git_oid* out) {
  const git_tree_entry* e = tree ? git_tree_entry_byname(tree, name.c_str()) : nullptr;
  if (e) git_oid_cpy(out, git_tree_entry_id(e));
  return e != nullptr;
}

bool read_blob(const git_oid* id, std::string& out) {
  git_blob* blob = nullptr;
  if (git_blob_lookup(&blob, g_repo, id) < 0) { fail("blob"); return false; }
  out.assign((const char*)git_blob_rawcontent(blob), (size_t)git_blob_rawsize(blob));
  git_blob_free(blob);
  return true;
}

bool insert(git_treebuilder* tb, const std::string& name, const git_oid* id) {
  if (git_treebuilder_insert(nullptr, tb, name.c_str(), id, GIT_FILEMODE_BLOB) < 0) { fail("insert"); return false; }
  return true;
}
bool insert(git_treebuilder* tb, const std::string& name, const std::string& data) {
  git_oid id;
  if (git_blob_create_from_buffer(&id, g_repo, data.data(), data.size()) < 0) { fail("blob"); return false; }
  return insert(tb, name, &id);
}

// The source.hash of a stored record. Records are written by analyze_impl, which escapes every quote inside strings, so the
// first `"hash":"` in the text is the key of the source object (it precedes claims and every other object).
std::string record_source_hash(const std::string& json) {
  static const std::string key = "\"hash\":\"";
  size_t p = json.find(key);
  if (p == std::string::npos) return "";
  p += key.size();
  const size_t e = json.find('"', p);
  return e == std::string::npos ? "" : json.substr(p, e - p);
}
// Source hash of the record for `base` in `tree`; "" if it has none.
std::string tree_source_hash(const git_tree* tree, const std::string& base) {
  git_oid id;
  std::string json;
  if (!entry_id(tree, base + ".json", &id) || !read_blob(&id, json)) return "";
  return record_source_hash(json);
}

// ---- version index ----
// A version of a source is a commit whose record for it has a different source than its first parent's (or that adds the
// record). Asking that of every commit per log() call cost a walk over all of history, comparing two trees at each commit,
// per source: the page's store table (log of every source) and reasonLoad grew as sources x commits, with every tree
// re-read (libgit2 does not cache trees over 4 KB). The index is that work fused into one pass: one history walk compares
// each commit's tree with its first parent's once and records the versions of every source it touches. It is kept for the
// HEAD it was built at and, when commits are added on top (a linear extension, as puts make), only the new commits are read.
struct VersionIndex {
  bool built = false;
  git_oid head{};
  long long next_seq = 0;  // seq of the next commit on top of head
  std::unordered_map<std::string, std::vector<Version>> by_base;  // hash(ref) -> versions, oldest first
  std::unordered_map<std::string, std::string> src_hash;          // record blob id -> its source.hash (blobs are immutable)
};
VersionIndex g_vi;

std::string oid_key(const git_oid* id) { return std::string((const char*)id->id, GIT_OID_MAX_SIZE); }
// source.hash of the record blob `id`, "" if it has none (or is not a readable blob).
const std::string& blob_source_hash(const git_oid* id) {
  auto it = g_vi.src_hash.find(oid_key(id));
  if (it != g_vi.src_hash.end()) return it->second;
  std::string json;
  return g_vi.src_hash[oid_key(id)] = read_blob(id, json) ? record_source_hash(json) : "";
}

// The three most recently used trees: walking history either way, each tree is read once (a commit's tree is the parent
// tree of the next commit, newest first, or of the previous one, oldest first). A get never evicts the tree of the get
// before it, so a commit's tree and its parent's are both valid together.
struct TreeCache {
  git_tree* t[3] = {};
  unsigned long long used[3] = {}, clock = 0;
  ~TreeCache() { for (git_tree* x : t) git_tree_free(x); }
  git_tree* get(const git_oid* id) {
    int k = 0;
    for (int i = 0; i < 3; i++) {
      if (t[i] && git_oid_equal(git_tree_id(t[i]), id)) { used[i] = ++clock; return t[i]; }
      if (used[i] < used[k]) k = i;  // least recently used (an empty slot first)
    }
    git_tree* n = nullptr;
    if (git_tree_lookup(&n, g_repo, id) < 0) return nullptr;
    git_tree_free(t[k]);
    used[k] = ++clock;
    return t[k] = n;
  }
};

// Calls emit(base, record, before) for every source `c` makes a version of: each <base>.json entry that its first parent
// lacks (before is then null), or whose record's source differs from the parent's (a re-analysis or a stored .src file alone
// is not a version).
template <class Emit> void commit_versions(git_commit* c, TreeCache& tc, Emit emit) {
  git_tree* tree = tc.get(git_commit_tree_id(c));
  if (!tree) return;
  git_tree* ptree = nullptr;
  git_commit* parent = nullptr;
  if (git_commit_parentcount(c) > 0 && git_commit_parent(&parent, c, 0) == 0) {
    if (git_oid_equal(git_commit_tree_id(parent), git_tree_id(tree))) { git_commit_free(parent); return; }  // nothing changed
    ptree = tc.get(git_commit_tree_id(parent));
  }
  git_commit_free(parent);
  // Both trees are sorted, so the parent's entry is normally found by advancing a cursor; any other order falls back to
  // libgit2's own lookup, so the result never depends on the order.
  const size_t n = git_tree_entrycount(tree), pn = ptree ? git_tree_entrycount(ptree) : 0;
  size_t pj = 0;
  for (size_t i = 0; i < n; i++) {
    const git_tree_entry* e = git_tree_entry_byindex(tree, i);
    const char* name = git_tree_entry_name(e);
    if (!ends_with(name, ".json")) continue;
    const git_tree_entry* pe = nullptr;
    if (ptree) {
      while (pj < pn && strcmp(git_tree_entry_name(git_tree_entry_byindex(ptree, pj)), name) < 0) pj++;
      pe = pj < pn && strcmp(git_tree_entry_name(git_tree_entry_byindex(ptree, pj)), name) == 0 ? git_tree_entry_byindex(ptree, pj)
                                                                                                : git_tree_entry_byname(ptree, name);
    }
    const git_oid* mine = git_tree_entry_id(e);
    bool v = !pe;
    if (pe && !git_oid_equal(mine, git_tree_entry_id(pe))) {
      const std::string a = blob_source_hash(mine);
      v = a.empty() || a != blob_source_hash(git_tree_entry_id(pe));
    }
    if (v) emit(std::string(name, strlen(name) - 5), mine, pe ? git_tree_entry_id(pe) : nullptr);
  }
}

void index_add(git_commit* c, long long seq, const std::string& base, const git_oid* record, const git_oid* before) {
  g_vi.by_base[base].push_back({*git_commit_id(c), (long long)git_commit_time(c), *record, before ? *before : git_oid{}, before != nullptr, seq});
}

// Brings the index up to HEAD `head`: reads only the commits on top of the indexed HEAD when they extend it linearly (then
// a full walk would list them first and the rest in the same order as before), else rebuilds it with one walk.
bool index_update(const git_oid* head) {
  if (g_vi.built && git_oid_equal(&g_vi.head, head)) return true;
  TreeCache tc;
  if (g_vi.built) {
    std::vector<git_commit*> added;  // newest first
    git_oid id = *head;
    bool linear = false;
    for (;;) {
      git_commit* c = nullptr;
      if (git_commit_lookup(&c, g_repo, &id) < 0) break;
      if (git_commit_parentcount(c) != 1) { git_commit_free(c); break; }
      added.push_back(c);
      id = *git_commit_parent_id(c, 0);
      if (git_oid_equal(&id, &g_vi.head)) { linear = true; break; }
    }
    if (linear)
      for (auto it = added.rbegin(); it != added.rend(); ++it) {
        const long long seq = g_vi.next_seq++;
        commit_versions(*it, tc, [&](const std::string& b, const git_oid* r, const git_oid* p) { index_add(*it, seq, b, r, p); });
      }
    for (git_commit* c : added) git_commit_free(c);
    if (linear) { g_vi.head = *head; return true; }
  }
  g_vi.built = false;
  g_vi.by_base.clear();
  git_revwalk* walk = nullptr;
  if (git_revwalk_new(&walk, g_repo) < 0 || git_revwalk_push(walk, head) < 0) { fail("revwalk"); git_revwalk_free(walk); return false; }
  git_oid id;
  long long k = 0;  // commits read, newest first
  while (git_revwalk_next(&id, walk) == 0) {
    git_commit* c = nullptr;
    if (git_commit_lookup(&c, g_repo, &id) < 0) continue;
    commit_versions(c, tc, [&](const std::string& b, const git_oid* r, const git_oid* p) { index_add(c, k, b, r, p); });
    git_commit_free(c);
    k++;
  }
  git_revwalk_free(walk);
  for (auto& kv : g_vi.by_base) {
    std::reverse(kv.second.begin(), kv.second.end());
    for (Version& v : kv.second) v.seq = k - 1 - v.seq;  // oldest first
  }
  g_vi.next_seq = k;
  g_vi.built = true;
  g_vi.head = *head;
  return true;
}

// Commits the treebuilder's tree on HEAD. Returns the commit id, "unchanged" if the tree equals HEAD's, or NULL on error.
const char* commit_tree(git_treebuilder* tb, git_commit* head, git_tree* head_tree, const std::string& msg) {
  git_oid tree_oid, commit_oid;
  if (git_treebuilder_write(&tree_oid, tb) < 0) { fail("tree"); return nullptr; }
  if (head_tree && git_oid_equal(&tree_oid, git_tree_id(head_tree))) return ret("unchanged");
  git_tree* tree = nullptr;
  git_signature* sig = nullptr;
  const char* result = nullptr;
  const git_commit* parents[1] = {head};
  if (git_tree_lookup(&tree, g_repo, &tree_oid) < 0) fail("tree lookup");
  else if (git_signature_now(&sig, "meaning", "meaning@localhost") < 0) fail("signature");
  else if (git_commit_create(&commit_oid, g_repo, "HEAD", sig, sig, nullptr, msg.c_str(), tree, head ? 1 : 0, parents) < 0) fail("commit");
  else {
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    git_oid_tostr(hex, sizeof hex, &commit_oid);
    result = ret(hex);
  }
  git_signature_free(sig); git_tree_free(tree);
  return result;
}

// The file `name` at HEAD (into g_ret), or NULL with g_err "not found" if absent.
const char* head_file(const std::string& name) {
  git_commit* head; git_tree* head_tree;
  const int rc = load_head(&head, &head_tree);
  if (rc != 0) { if (rc > 0) g_err = "not found"; return nullptr; }  // rc < 0: load_head already set the error
  git_oid id;
  const char* r = nullptr;
  if (!entry_id(head_tree, name, &id)) g_err = "not found";
  else if (read_blob(&id, g_ret)) r = g_ret.c_str();
  git_tree_free(head_tree); git_commit_free(head);
  return r;
}
}  // namespace

extern "C" {
const char* store_error() { return g_err.c_str(); }
// Length of the last returned string (raw sources may contain NUL bytes).
int store_ret_len() { return (int)g_ret.size(); }

// Opens (creating if needed) the repository at `path`. Returns 0 on success.
int store_open(const char* path) {
  if (g_repo) return 0;
  git_libgit2_init();
  git_libgit2_opts(GIT_OPT_SET_OWNER_VALIDATION, 0);
  if (git_repository_init(&g_repo, path, 0) < 0) return fail("init");
  return 0;
}

void store_close() {
  iter_reset();
  g_vi = VersionIndex();
  if (g_repo) git_repository_free(g_repo);
  g_repo = nullptr;
  git_libgit2_shutdown();
}

int store_put_begin(const char* ref) {
  if (!g_repo) { g_err = "store not open"; return -1; }
  g_put_ref = ref; g_put_buf.clear(); g_putting = true;
  return 0;
}

int store_put_chunk(const char* data, int len) {
  if (!g_putting) { g_err = "put not started"; return -1; }
  g_put_buf.append(data, (size_t)len);
  return 0;
}

// Stores the buffered source and its analysis. Returns the commit id of the new version, "unchanged" if the source is the
// one already stored (whatever the analyzer would now say: see store_reanalyze), or NULL on error.
const char* store_put_end() {
  if (!g_putting) { g_err = "put not started"; return nullptr; }
  g_putting = false;
  const std::string raw = std::move(g_put_buf), base = base_for(g_put_ref), src_hash = hash(raw);
  g_put_buf.clear();
  git_commit* head = nullptr; git_tree* head_tree = nullptr;
  if (load_head(&head, &head_tree) < 0) return nullptr;
  git_treebuilder* tb = nullptr;
  git_oid src_id, have;
  const char* result = nullptr;
  if (git_blob_create_from_buffer(&src_id, g_repo, raw.data(), raw.size()) < 0) fail("blob");
  else if (git_treebuilder_new(&tb, g_repo, head_tree) < 0) fail("treebuilder");
  else {
    const bool has_src = entry_id(head_tree, base + ".src", &have);
    const bool same = has_src ? git_oid_equal(&have, &src_id) : tree_source_hash(head_tree, base) == src_hash;
    if (same && has_src) result = ret("unchanged");
    else if (same) {  // recorded before .src files existed: store the source, keep its analysis
      if (insert(tb, base + ".src", &src_id) && commit_tree(tb, head, head_tree, kPrefix + g_put_ref + " (stored source)\n\nhash: " + src_hash + "\n"))
        result = ret("unchanged");
    } else if (insert(tb, base + ".src", &src_id) && insert(tb, base + ".json", analyze_impl(raw, g_put_ref)))
      result = commit_tree(tb, head, head_tree, kPrefix + g_put_ref + "\n\nhash: " + src_hash + "\nanalyzer: " + kAnalyzerVersion + "\n");
  }
  git_treebuilder_free(tb); git_tree_free(head_tree); git_commit_free(head);
  return result;
}

// Re-runs the current analyzer over stored sources (one ref, or every source when ref is empty) and commits the new analyses
// as one commit, which is not a version of any source. Returns its id, "unchanged", or NULL on error (e.g. no stored source).
const char* store_reanalyze(const char* ref) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  const std::string only = ref && *ref ? base_for(ref) : "";
  git_commit* head; git_tree* head_tree;
  const int rc = load_head(&head, &head_tree);
  if (rc < 0) return nullptr;
  if (rc > 0) { if (only.empty()) return ret("unchanged"); g_err = "no stored source"; return nullptr; }
  git_treebuilder* tb = nullptr;
  const char* result = nullptr;
  int n = 0;
  bool ok = git_treebuilder_new(&tb, g_repo, head_tree) == 0;
  if (!ok) fail("treebuilder");
  for (size_t i = 0; ok && i < git_tree_entrycount(head_tree); i++) {
    const git_tree_entry* e = git_tree_entry_byindex(head_tree, i);
    const std::string name = git_tree_entry_name(e);
    if (!ends_with(name, ".src")) continue;
    const std::string base = name.substr(0, name.size() - 4);
    git_oid json_id;
    if ((!only.empty() && base != only) || !entry_id(head_tree, base + ".json", &json_id)) continue;
    std::string raw, json;
    ok = read_blob(git_tree_entry_id(e), raw) && read_blob(&json_id, json);
    if (!ok) break;
    Parser p(json);  // the ref as recorded ("source:<hash>" when it was put without one: analyze_impl gives the same result)
    ok = insert(tb, base + ".json", analyze_impl(raw, p.val().at("source").at("ref").s));
    n++;
  }
  if (ok && !only.empty() && n == 0) { g_err = "no stored source"; ok = false; }
  if (ok)
    result = commit_tree(tb, head, head_tree, std::string(kPrefix) + "reanalyze " + (only.empty() ? std::string("all sources") : std::string(ref)) +
                                                  "\n\nanalyzer: " + kAnalyzerVersion + "\nsources: " + std::to_string(n) + "\n");
  git_treebuilder_free(tb); git_tree_free(head_tree); git_commit_free(head);
  return result;
}

// Latest analysis JSON for a ref, or NULL if absent.
const char* store_get(const char* ref) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  return head_file(base_for(ref) + ".json");
}

// Raw source of a ref exactly as put (length: store_ret_len()), or NULL if absent (also for records stored before .src files
// existed, until the same source is put again).
const char* store_source(const char* ref) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  return head_file(base_for(ref) + ".src");
}

// Replaces the reasoner's knowledge with the store's history: every version of every source, oldest first (in commit order,
// so a reload reasons exactly as the session that made the commits did), each with its commit and time. A version's record
// is the last analysis the store held of it: for the latest version HEAD's, so current knowledge is what store_get gives
// (re-analyses included), and for an older one the record the next version replaced. Records are parsed once, here, with
// no JSON round trip through JS. Returns the reasoner's stats JSON.
const char* store_reason_load() {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  reason_impl("reset", "");
  git_commit* head; git_tree* head_tree;
  const int rc = load_head(&head, &head_tree);
  if (rc < 0) return nullptr;
  if (rc > 0) return ret(reason_impl("stats", ""));
  const bool ok = index_update(git_commit_id(head));
  if (ok) {
    struct Step { long long seq; const std::string* base; size_t i; };
    std::vector<Step> steps;
    for (auto& kv : g_vi.by_base) for (size_t i = 0; i < kv.second.size(); i++) steps.push_back({kv.second[i].seq, &kv.first, i});
    std::sort(steps.begin(), steps.end(), [](const Step& a, const Step& b) { return a.seq != b.seq ? a.seq < b.seq : *a.base < *b.base; });  // tree order within a commit
    auto add = [](const git_oid* record, const std::string& commit, long long time) {
      std::string json;
      if (!read_blob(record, json)) return;
      Parser p(json);
      J j = p.val();
      if (j.t == 'o') add_record(g_kb, j, commit, (long)time);
    };
    for (const Step& st : steps) {
      const auto& vs = g_vi.by_base[*st.base];
      const Version& v = vs[st.i];
      git_oid record = v.record, at_head;
      if (st.i + 1 < vs.size()) { if (vs[st.i + 1].has_before) record = vs[st.i + 1].before; }
      else if (entry_id(head_tree, *st.base + ".json", &at_head)) record = at_head;
      char hex[GIT_OID_MAX_HEXSIZE + 1];
      git_oid_tostr(hex, sizeof hex, &v.commit);
      add(&record, hex, v.time);
    }
    // A record no version accounts for (history that could not be read) is still known, without a commit, as before.
    for (size_t i = 0; i < git_tree_entrycount(head_tree); i++) {
      const git_tree_entry* e = git_tree_entry_byindex(head_tree, i);
      const std::string name = git_tree_entry_name(e);
      if (ends_with(name, ".json") && !g_vi.by_base.count(name.substr(0, name.size() - 5))) add(git_tree_entry_id(e), "", 0);
    }
  }
  git_tree_free(head_tree); git_commit_free(head);
  return ok ? ret(reason_impl("stats", "")) : nullptr;
}

// Iterator over the latest JSON of every source. Pull with store_next() until it returns NULL.
int store_list_begin() {
  iter_reset();
  if (!g_repo) { g_err = "store not open"; return -1; }
  git_commit* head;
  int rc = load_head(&head, &g_it_tree);
  if (rc == 0) git_commit_free(head);
  return rc < 0 ? -1 : 0;
}

// Iterator over versions of a ref (commits that changed its source), newest first, as "<commit> <unix time>".
int store_log_begin(const char* ref) {
  iter_reset();
  if (!g_repo) { g_err = "store not open"; return -1; }
  git_oid head;
  if (git_reference_name_to_id(&head, g_repo, "HEAD") != 0) return 0;
  if (!index_update(&head)) return -1;
  auto it = g_vi.by_base.find(base_for(ref));
  if (it != g_vi.by_base.end()) g_it_versions = it->second;
  return 0;
}

const char* store_next() {
  if (g_it_tree) {
    while (g_it_index < git_tree_entrycount(g_it_tree)) {
      const git_tree_entry* e = git_tree_entry_byindex(g_it_tree, g_it_index++);
      if (ends_with(git_tree_entry_name(e), ".json")) return read_blob(git_tree_entry_id(e), g_ret) ? g_ret.c_str() : nullptr;
    }
    return nullptr;
  }
  if (g_it_versions.empty()) return nullptr;
  const Version v = g_it_versions.back();
  g_it_versions.pop_back();
  char hex[GIT_OID_MAX_HEXSIZE + 1];
  git_oid_tostr(hex, sizeof hex, &v.commit);
  return ret(std::string(hex) + " " + std::to_string(v.time));
}
}
