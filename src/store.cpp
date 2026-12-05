// Git-repo store for meaning records on libgit2, compiled to WebAssembly together with the analyzer (see build.sh).
// Each source ref maps to one file <hash(ref)>.json; every changed analysis is one commit, so git history is the version history.
// The C API is incremental so the JS wrapper can stream: put as begin/chunk/end, list and log as pull iterators.
#include <git2.h>

#include <string>
#include <vector>

#include "meaning.cpp"

namespace {
constexpr const char* kPrefix = "meaning: ";
git_repository* g_repo = nullptr;
std::string g_err, g_ret;

// put state
std::string g_put_ref, g_put_buf;
bool g_putting = false;

// iterator state (list walks the HEAD tree, log walks history)
git_tree* g_it_tree = nullptr;
size_t g_it_index = 0;
git_revwalk* g_it_walk = nullptr;
std::string g_it_ref;  // log: the ref's file name

int fail(const char* what) {
  const git_error* e = git_error_last();
  g_err = std::string(what) + ": " + (e ? e->message : "error");
  return -1;
}
std::string file_for(const std::string& ref) { return hash(ref) + ".json"; }

void iter_reset() {
  if (g_it_tree) git_tree_free(g_it_tree);
  if (g_it_walk) git_revwalk_free(g_it_walk);
  g_it_tree = nullptr; g_it_walk = nullptr; g_it_index = 0; g_it_ref.clear();
}

// Loads HEAD commit and tree; returns 0 if present, 1 if the repo is empty, -1 on error.
int load_head(git_commit** commit, git_tree** tree) {
  git_oid id;
  *commit = nullptr; *tree = nullptr;
  if (git_reference_name_to_id(&id, g_repo, "HEAD") != 0) return 1;
  if (git_commit_lookup(commit, g_repo, &id) < 0 || git_commit_tree(tree, *commit) < 0) return fail("head");
  return 0;
}

// True if `c` changed `file` relative to its first parent (what `git log -- <file>` lists). Unlike matching the commit
// summary, this works for any ref: git trims and squashes summaries, so refs with trailing spaces or newlines never matched.
bool changes_file(git_commit* c, const std::string& file) {
  auto entry_id = [&](git_commit* commit, git_oid* out) {
    git_tree* t = nullptr;
    bool found = false;
    if (git_commit_tree(&t, commit) == 0) {
      if (const git_tree_entry* e = git_tree_entry_byname(t, file.c_str())) { git_oid_cpy(out, git_tree_entry_id(e)); found = true; }
      git_tree_free(t);
    }
    return found;
  };
  git_oid mine, theirs;
  if (!entry_id(c, &mine)) return false;
  git_commit* parent = nullptr;
  if (git_commit_parentcount(c) == 0 || git_commit_parent(&parent, c, 0) < 0) return true;
  const bool same = entry_id(parent, &theirs) && git_oid_equal(&mine, &theirs);
  git_commit_free(parent);
  return !same;
}

const char* blob_json(const git_oid* id) {
  git_blob* blob = nullptr;
  if (git_blob_lookup(&blob, g_repo, id) < 0) { fail("blob"); return nullptr; }
  g_ret.assign((const char*)git_blob_rawcontent(blob), (size_t)git_blob_rawsize(blob));
  git_blob_free(blob);
  return g_ret.c_str();
}
}  // namespace

extern "C" {
const char* store_error() { return g_err.c_str(); }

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

// Analyzes the buffered source and commits it. Returns the commit id, "unchanged", or NULL on error.
const char* store_put_end() {
  if (!g_putting) { g_err = "put not started"; return nullptr; }
  g_putting = false;
  const std::string json = analyze_impl(g_put_buf, g_put_ref);  // whole buffer: a C string would stop at the first NUL
  git_commit* head = nullptr; git_tree* head_tree = nullptr;
  if (load_head(&head, &head_tree) < 0) return nullptr;
  git_oid blob_oid, tree_oid, commit_oid;
  git_treebuilder* tb = nullptr;
  const char* result = nullptr;
  git_tree* tree = nullptr; git_signature* sig = nullptr;
  const std::string file = file_for(g_put_ref);
  if (git_blob_create_from_buffer(&blob_oid, g_repo, json.data(), json.size()) < 0) { fail("blob"); goto done; }
  if (git_treebuilder_new(&tb, g_repo, head_tree) < 0) { fail("treebuilder"); goto done; }
  if (git_treebuilder_insert(nullptr, tb, file.c_str(), &blob_oid, GIT_FILEMODE_BLOB) < 0) { fail("insert"); goto done; }
  if (git_treebuilder_write(&tree_oid, tb) < 0) { fail("tree"); goto done; }
  if (head_tree && git_oid_equal(&tree_oid, git_tree_id(head_tree))) { g_ret = "unchanged"; result = g_ret.c_str(); goto done; }
  if (git_tree_lookup(&tree, g_repo, &tree_oid) < 0) { fail("tree lookup"); goto done; }
  if (git_signature_now(&sig, "meaning", "meaning@localhost") < 0) { fail("signature"); goto done; }
  {
    const std::string msg = kPrefix + g_put_ref + "\n\nhash: " + hash(g_put_buf) + "\n";
    const git_commit* parents[1] = {head};
    if (git_commit_create(&commit_oid, g_repo, "HEAD", sig, sig, nullptr, msg.c_str(), tree, head ? 1 : 0, parents) < 0) { fail("commit"); goto done; }
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    git_oid_tostr(hex, sizeof hex, &commit_oid);
    g_ret = hex; result = g_ret.c_str();
  }
done:
  if (tb) git_treebuilder_free(tb);
  if (tree) git_tree_free(tree);
  if (sig) git_signature_free(sig);
  if (head_tree) git_tree_free(head_tree);
  if (head) git_commit_free(head);
  g_put_buf.clear();
  return result;
}

// Latest JSON for a ref, or NULL if absent.
const char* store_get(const char* ref) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  git_commit* head; git_tree* head_tree; git_tree_entry* entry = nullptr;
  const char* r = nullptr;
  const int rc = load_head(&head, &head_tree);
  if (rc != 0) { if (rc > 0) g_err = "not found"; return nullptr; }  // rc < 0: load_head already set the error
  if (git_tree_entry_bypath(&entry, head_tree, file_for(ref).c_str()) == 0) r = blob_json(git_tree_entry_id(entry)); else g_err = "not found";
  git_tree_entry_free(entry); git_tree_free(head_tree); git_commit_free(head);
  return r;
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

// Iterator over versions of a ref, newest first, as "<commit> <unix time>".
int store_log_begin(const char* ref) {
  iter_reset();
  if (!g_repo) { g_err = "store not open"; return -1; }
  g_it_ref = file_for(ref);
  git_oid id;
  if (git_reference_name_to_id(&id, g_repo, "HEAD") != 0) return 0;
  if (git_revwalk_new(&g_it_walk, g_repo) < 0 || git_revwalk_push_head(g_it_walk) < 0) return fail("revwalk");
  return 0;
}

const char* store_next() {
  if (g_it_tree) {
    if (g_it_index >= git_tree_entrycount(g_it_tree)) return nullptr;
    return blob_json(git_tree_entry_id(git_tree_entry_byindex(g_it_tree, g_it_index++)));
  }
  git_oid id;
  while (g_it_walk && git_revwalk_next(&id, g_it_walk) == 0) {
    git_commit* c = nullptr;
    if (git_commit_lookup(&c, g_repo, &id) < 0) continue;
    const bool match = changes_file(c, g_it_ref);
    if (match) {
      char hex[GIT_OID_MAX_HEXSIZE + 1];
      git_oid_tostr(hex, sizeof hex, &id);
      g_ret = std::string(hex) + " " + std::to_string((long long)git_commit_time(c));
    }
    git_commit_free(c);
    if (match) return g_ret.c_str();
  }
  return nullptr;
}
}
