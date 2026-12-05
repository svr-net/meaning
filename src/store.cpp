// Git-repo store for meaning records on libgit2, compiled to WebAssembly together with the analyzer (see build.sh).
// Each source ref maps to two files named by hash(ref): <h>.src holds the raw source as given, <h>.json its analysis.
// A version of a source is a commit that changed the source itself. Re-analysing stored sources (store_reanalyze) commits new
// analyses without creating versions, so an analyzer upgrade never looks like an edit. Repositories written before .src files
// existed keep working: a record's source.hash identifies its source, and putting the same source again stores the .src file.
// The C API is incremental so the JS wrapper can stream: put as begin/chunk/end, list and log as pull iterators.
#include <git2.h>

#include <string>
#include <vector>

#include "meaning.cpp"

namespace {
constexpr const char* kPrefix = "meaning: ";
git_repository* g_repo = nullptr;
std::string g_err, g_ret;  // g_ret backs every returned pointer until the next call

// put state
std::string g_put_ref, g_put_buf;
bool g_putting = false;

// iterator state (list walks the HEAD tree, log walks history)
git_tree* g_it_tree = nullptr;
size_t g_it_index = 0;
git_revwalk* g_it_walk = nullptr;
std::string g_it_base;  // log: hash(ref)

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
  if (g_it_walk) git_revwalk_free(g_it_walk);
  g_it_tree = nullptr; g_it_walk = nullptr; g_it_index = 0; g_it_base.clear();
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

// True if `c` is a version of the source `base`: it has a record, and its source differs from the first parent's. A commit
// that only re-analysed the same source, or stored the .src file of a source already recorded, is not a version.
bool is_version(git_commit* c, const std::string& base) {
  git_tree *tree = nullptr, *ptree = nullptr;
  git_commit* parent = nullptr;
  git_oid mine, theirs;
  bool v = false;
  if (git_commit_tree(&tree, c) == 0 && entry_id(tree, base + ".json", &mine)) {
    if (git_commit_parentcount(c) == 0 || git_commit_parent(&parent, c, 0) < 0 || git_commit_tree(&ptree, parent) < 0 ||
        !entry_id(ptree, base + ".json", &theirs))
      v = true;
    else if (!git_oid_equal(&mine, &theirs)) {
      const std::string a = tree_source_hash(tree, base);
      v = a.empty() || a != tree_source_hash(ptree, base);
    }
  }
  git_tree_free(ptree); git_commit_free(parent); git_tree_free(tree);
  return v;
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
  g_it_base = base_for(ref);
  git_oid id;
  if (git_reference_name_to_id(&id, g_repo, "HEAD") != 0) return 0;
  if (git_revwalk_new(&g_it_walk, g_repo) < 0 || git_revwalk_push_head(g_it_walk) < 0) return fail("revwalk");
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
  git_oid id;
  while (g_it_walk && git_revwalk_next(&id, g_it_walk) == 0) {
    git_commit* c = nullptr;
    if (git_commit_lookup(&c, g_repo, &id) < 0) continue;
    const bool match = is_version(c, g_it_base);
    if (match) {
      char hex[GIT_OID_MAX_HEXSIZE + 1];
      git_oid_tostr(hex, sizeof hex, &id);
      ret(std::string(hex) + " " + std::to_string((long long)git_commit_time(c)));
    }
    git_commit_free(c);
    if (match) return g_ret.c_str();
  }
  return nullptr;
}
}
