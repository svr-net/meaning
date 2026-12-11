// Git-repo store for meaning 2.0 on libgit2, compiled to WebAssembly together with the analyzer (see build.sh). A branch holds
// one synaptic program and nothing else (docs/2.0.md): a commit's tree is synprog/header and one blob per segment,
// synprog/<seq>.seg, the program being the header followed by the segments in order. Each commit adds one segment and shares
// every earlier blob. Text given to put or ingest is analysed in memory, compiled into the commit's segment (format 4,
// synaptic-compact, compiled in full: its fused hot paths and kernels written, not left to be rebuilt) and dropped: no source
// text and no record is stored. A read loads the compiled program and runs it; nothing is compiled again to read it.
// A segment names its version's commit, and a git commit's id depends on its tree, so a version is named by an id fixed before
// its segment is compiled (version_id), which the git commit's message carries ("version: <id>"). Every call names versions by
// these ids; a git revision is taken wherever a version is.
// Reading: list and log read the registers, reason_load builds the reasoner's knowledge from the statement tables.
// Counterfactuals are git branches (refs/heads/<name>): store_use selects the branch every other call acts on ("" is HEAD),
// store_whatif previews merging a branch into HEAD (semantic diff, the violations it would introduce, the impact on what it
// touches, sources changed on both sides), and store_merge compiles the branch's sources onto HEAD's program from their
// registers, without text, when that preview is clean (or forced). History is read along first parents.
// A 1.x branch (each source as <h>.src and <h>.json) is read only by store_migrate, which compiles its history into a program.
// The C API is incremental so the JS wrapper can stream: put as begin/chunk/end, list and log as pull iterators.
#include <git2.h>

#include <algorithm>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "meaning.cpp"

#include <sys/stat.h>
#include <unistd.h>
// Emscripten's in-memory FS (3.1.64) leaves a file replaced by rename() in its name lookup table: once the new file is
// unlinked, lookups find the old one again. libgit2 updates a ref by renaming its lock file over it, so deleting a branch
// that had commits failed ("still present") and its name stayed taken. The link step wraps rename (-Wl,--wrap=rename):
// unlinking a file target first makes rename replace it.
extern "C" int __real_rename(const char* from, const char* to);
extern "C" int __wrap_rename(const char* from, const char* to) {
  struct stat st;
  if (lstat(to, &st) == 0 && !S_ISDIR(st.st_mode)) unlink(to);
  return __real_rename(from, to);
}

namespace {
constexpr const char* kPrefix = "meaning: ";
git_repository* g_repo = nullptr;
std::string g_branch;       // the branch calls act on ("" = HEAD)
std::string g_last_commit;  // the newest version store_reason_load added ("" none)
std::string g_known_branch;  // the branch store_reason_load read ("" = HEAD)
std::string g_err, g_ret;  // g_ret backs every returned pointer until the next call

// put state
std::string g_put_ref, g_put_buf;
bool g_putting = false, g_importing = false;  // store_put_chunk feeds a put, or a program being imported
long long g_time = 0;  // the time of the next commits (tests and migration give one); 0 = now

// iterator state: the rows list or log gives, handed out by store_next
std::vector<std::string> g_it_rows;
size_t g_it_index = 0;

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
void iter_reset() { g_it_rows.clear(); g_it_index = 0; }

// The reference calls act on: HEAD, or the selected branch.
std::string cur_ref() { return g_branch.empty() ? "HEAD" : "refs/heads/" + g_branch; }

// Loads the current branch's commit and tree; returns 0 if present, 1 if the repo is empty, -1 on error (also: no such branch).
int load_head(git_commit** commit, git_tree** tree) {
  git_oid id;
  *commit = nullptr; *tree = nullptr;
  if (git_reference_name_to_id(&id, g_repo, cur_ref().c_str()) != 0) {
    if (g_branch.empty()) return 1;
    g_err = "no such branch: " + g_branch;
    return -1;
  }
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
std::string hexof(const git_oid* id) { char h[GIT_OID_MAX_HEXSIZE + 1]; git_oid_tostr(h, sizeof h, id); return h; }
std::string oid_key(const git_oid* id) { return std::string((const char*)id->id, GIT_OID_MAX_SIZE); }
std::string jarr(const std::vector<std::string>& v) { std::string o = "["; for (size_t i = 0; i < v.size(); i++) o += (i ? "," : "") + q(v[i]); return o + "]"; }
}  // namespace

// ---- 1.x branches, read only to migrate them ----
// A 1.x branch keeps each source ref as two files named by hash(ref): <h>.src, the raw source, and <h>.json, its analysis. A
// version of a source is a commit whose record for it has a different source than its first parent's (or that adds it).
namespace {
namespace v1 {
// A version of a source: its commit and time, its record there, the record it replaced (the first parent's, if any), and the
// position of its commit in history (oldest first), which orders versions of different sources.
struct Version { git_oid commit; long long time; git_oid record, before; bool has_before; long long seq; };
// The source.hash of a stored record. Records are written by analyze_impl, which escapes every quote inside strings, so the
// first `"hash":"` in the text is the key of the source object (it precedes claims and every other object).
std::string record_source_hash(const std::string& json) {
  static constexpr std::string_view key = "\"hash\":\"";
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
  git_revwalk_simplify_first_parent(walk);  // a merged branch is one version per source, at its merge commit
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

// With `sources`, each version also carries the raw source its commit kept (synaptic programs, src/synaptic.cpp).
struct HistRec { std::string json, commit, blob; long long time = 0; std::string base, source; bool has_source = false; };
// The history as of `head` (any commit on the branch's first-parent line: the version index is rebuilt for it); `last` gets
// the newest commit a version came from.
// Every version as of head, in history order, handed to visit one at a time with its record (and source, when asked) read
// just before (visit returns false to stop). Only the versions' ids are held, never their bytes.
bool history_walk(git_commit* head, git_tree* head_tree, bool sources, std::string& last, const std::function<bool(HistRec&&)>& visit) {
  const bool ok = index_update(git_commit_id(head));
  TreeCache tc;
  if (ok) {
    struct Step { long long seq; const std::string* base; size_t i; };
    std::vector<Step> steps;
    for (auto& kv : g_vi.by_base) for (size_t i = 0; i < kv.second.size(); i++) steps.push_back({kv.second[i].seq, &kv.first, i});
    std::sort(steps.begin(), steps.end(), [](const Step& a, const Step& b) { return a.seq != b.seq ? a.seq < b.seq : *a.base < *b.base; });  // tree order within a commit
    bool go = true;
    auto add = [&](const git_oid* record, const std::string& commit, long long time, const std::string& base, const git_oid* at) {
      HistRec h{"", commit, hexof(record), time, base};
      git_commit* c = nullptr;
      git_tree* t = nullptr;
      git_oid src;
      if (sources && at && git_commit_lookup(&c, g_repo, at) == 0 && (t = tc.get(git_commit_tree_id(c))) && entry_id(t, base + ".src", &src)) h.has_source = read_blob(&src, h.source);
      else if (sources && !at && entry_id(head_tree, base + ".src", &src)) h.has_source = read_blob(&src, h.source);
      git_commit_free(c);
      if (read_blob(record, h.json)) go = visit(std::move(h));
    };
    for (const Step& st : steps) {
      if (!go) break;
      const auto& vs = g_vi.by_base[*st.base];
      const Version& v = vs[st.i];
      git_oid record = v.record, at_head;
      if (st.i + 1 < vs.size()) { if (vs[st.i + 1].has_before) record = vs[st.i + 1].before; }
      else if (entry_id(head_tree, *st.base + ".json", &at_head)) record = at_head;
      const std::string hex = hexof(&v.commit);
      add(&record, hex, v.time, *st.base, &v.commit);
      last = hex;
    }
    for (size_t i = 0; go && i < git_tree_entrycount(head_tree); i++) {
      const git_tree_entry* e = git_tree_entry_byindex(head_tree, i);
      const std::string name = git_tree_entry_name(e);
      if (ends_with(name, ".json") && !g_vi.by_base.count(name.substr(0, name.size() - 5))) add(git_tree_entry_id(e), "", 0, name.substr(0, name.size() - 5), nullptr);
    }
  }
  return ok;
}
// Every version as of `head`, in history order, with its ref (from its record) and the raw source its commit kept, handed
// to fn one commit at a time (a version outside any commit is a group of its own), read just before and dropped after.
bool each(git_commit* head, git_tree* head_tree, const std::function<bool(std::vector<mm::Version>&)>& fn) {
  std::string last;
  std::unordered_map<std::string, std::string> refs;  // base -> ref, read once from a record
  std::vector<mm::Version> group;
  bool go = true;
  auto flush = [&] {
    if (go && !group.empty()) go = fn(group);
    group.clear();
    return go;
  };
  const bool ok = history_walk(head, head_tree, true, last, [&](HistRec&& h) {
    auto r = refs.find(h.base);
    if (r == refs.end()) {
      Parser p(h.json);
      const J j = p.val();
      r = refs.emplace(h.base, j.t == 'o' && !j.at("source").at("ref").s.empty() ? j.at("source").at("ref").s : h.base).first;
    }
    if (!group.empty() && (h.commit.empty() || group.front().commit != h.commit) && !flush()) return false;
    mm::Version v;
    v.ref = r->second; v.commit = h.commit; v.time = h.time; v.record = std::move(h.json); v.source = std::move(h.source); v.has_source = h.has_source;
    group.push_back(std::move(v));
    return true;
  });
  if (!ok) return false;
  flush();
  return true;
}
}  // namespace v1
}  // namespace

// ---- the branch's program in git ----
namespace {
constexpr const char* kProgDir = "synprog";
std::string seg_name(size_t k) { char b[32]; snprintf(b, sizeof b, "%08zu.seg", k); return b; }

// The program in a commit's tree: its header's and segments' blob ids. A tree without synprog/ has none: an empty branch, or a
// 1.x branch (v1: its records are there; store_migrate reads it).
struct Layout { bool has = false, v1 = false; git_oid header{}; std::vector<git_oid> segs; };
bool layout_of(const git_tree* root, Layout& L) {
  L = Layout();
  if (!root) return true;
  const git_tree_entry* e = git_tree_entry_byname(root, kProgDir);
  if (!e) {
    for (size_t i = 0; i < git_tree_entrycount(root) && !L.v1; i++) L.v1 = ends_with(git_tree_entry_name(git_tree_entry_byindex(root, i)), ".json");
    return true;
  }
  if (git_tree_entry_type(e) != GIT_OBJECT_TREE) { g_err = "synprog is not a directory"; return false; }
  git_tree* t = nullptr;
  if (git_tree_lookup(&t, g_repo, git_tree_entry_id(e)) < 0) return fail("synprog") == 0;
  bool ok = entry_id(t, "header", &L.header);
  if (!ok) g_err = "synprog/ has no header";
  for (size_t k = 1; ok; k++) {
    git_oid id;
    if (!entry_id(t, seg_name(k), &id)) break;
    L.segs.push_back(id);
  }
  if (ok && git_tree_entrycount(t) != L.segs.size() + 1) { g_err = "synprog/ holds files other than its header and segments numbered from 1"; ok = false; }
  git_tree_free(t);
  L.has = ok;
  return ok;
}
// The program: the header and the first `upto` segments (all of them by default).
bool read_program(const Layout& L, std::string& wire, size_t upto = (size_t)-1) {
  wire.clear();
  if (!L.has) return true;
  std::string b;
  if (!read_blob(&L.header, wire)) return false;
  for (size_t k = 0; k < L.segs.size() && k < upto; k++) { if (!read_blob(&L.segs[k], b)) return false; wire += b; }
  return true;
}
// How the store writes programs: synaptic-compact, format 4, compiled in full (derived: materialize: the fused hot paths and
// kernels are written, so loading the program rebuilds nothing), no branch name (branches that share history share their
// segments).
syn::Opt store_opt() {
  const std::string spec = "{\"profile\":\"synaptic-compact\",\"derived\":\"materialize\"}";
  Parser p(spec);
  syn::Opt o = syn::options_of(p.all());
  o.branch.clear();
  return o;
}
// A version's id: fixed before its segment is compiled, from the version before it, its time and its first source.
std::string version_id(const std::string& prev, long long time, const std::string& ref, const std::string& sha1) {
  return cap::sha1_hex("meaning version\n" + prev + "\n" + std::to_string(time) + "\n" + ref + "\n" + sha1);
}
long long now_time() { return g_time > 0 ? g_time : (long long)::time(nullptr); }
// A version's commit message, from what its segment holds (its registers' count, first and last ref, and the one's SHA-1):
// put, ingest, migrate and import write the same message for the same segment, so a program imported into another store
// gets the same git commits.
std::string version_message(size_t n, const std::string& first, const std::string& last, const std::string& sha1, const std::string& id) {
  return std::string(kPrefix) + (n == 1 ? first : std::to_string(n) + " sources: " + first + " .. " + last) + "\n\nversion: " + id + "\n" +
         (n == 1 ? "sha1: " + sha1 + "\n" : "");
}
// The version a commit's message names ("version: <id>"); a commit that names none (a merge that took nothing) is its first
// parent's version. "" before any.
std::string version_of(const git_commit* c) {
  git_commit* cur = nullptr;
  git_commit_dup(&cur, const_cast<git_commit*>(c));
  std::string v;
  while (cur && v.empty()) {
    const char* m = git_commit_message(cur);
    const char* p = m ? strstr(m, "\nversion: ") : nullptr;
    if (p) { p += 10; const char* e = strchr(p, '\n'); v = e ? std::string(p, e - p) : std::string(p); break; }
    git_commit* parent = nullptr;
    if (git_commit_parentcount(cur) == 0 || git_commit_parent(&parent, cur, 0) < 0) break;
    git_commit_free(cur);
    cur = parent;
  }
  git_commit_free(cur);
  return v;
}
std::string version_at(const git_oid* id) {
  git_commit* c = nullptr;
  if (git_commit_lookup(&c, g_repo, id) < 0) return "";
  const std::string v = version_of(c);
  git_commit_free(c);
  return v;
}
// The commit on `ref`'s first-parent line whose version is `v`. false when none is.
bool commit_of_version(const std::string& ref, const std::string& v, git_oid* out) {
  git_oid head;
  if (v.empty() || git_reference_name_to_id(&head, g_repo, ref.c_str()) != 0) return false;
  git_revwalk* walk = nullptr;
  if (git_revwalk_new(&walk, g_repo) < 0 || git_revwalk_push(walk, &head) < 0) { git_revwalk_free(walk); return false; }
  git_revwalk_simplify_first_parent(walk);
  git_oid id;
  bool found = false;
  while (!found && git_revwalk_next(&id, walk) == 0) {
    git_commit* c = nullptr;
    if (git_commit_lookup(&c, g_repo, &id) < 0) continue;
    const char* m = git_commit_message(c);
    const std::string line = "\nversion: " + v + "\n";
    if (m && strstr(m, line.c_str())) { *out = id; found = true; }
    git_commit_free(c);
  }
  git_revwalk_free(walk);
  return found;
}
// What `at` names: a version on the current branch (or HEAD), a branch, or any git revision that is a commit.
bool resolve(const std::string& at, git_oid* out) {
  if (commit_of_version(cur_ref(), at, out) || commit_of_version("HEAD", at, out)) return true;
  if (git_reference_name_to_id(out, g_repo, ("refs/heads/" + at).c_str()) == 0) return true;
  git_object* o = nullptr;
  const bool ok = git_revparse_single(&o, g_repo, at.c_str()) == 0 && git_object_type(o) == GIT_OBJECT_COMMIT;
  if (ok) *out = *git_object_id(o);
  git_object_free(o);
  return ok;
}

// Commits a tree that holds only the program: L's blobs, then the new segments `add` (with `header` when L has none), at `time`
// on `ref`, with `parents` (the first is the ref's tip). Returns the commit's id, or "" (g_err).
std::string commit_program(const std::string& ref, const std::vector<const git_commit*>& parents, const Layout& L, const std::string& header,
                           const std::vector<std::string>& add, const std::string& msg, long long time) {
  git_treebuilder *sub = nullptr, *root = nullptr;
  git_oid sub_id, root_id, cid;
  git_tree* tree = nullptr;
  git_signature* sig = nullptr;
  std::string out;
  bool ok = git_treebuilder_new(&sub, g_repo, nullptr) == 0 && git_treebuilder_new(&root, g_repo, nullptr) == 0;
  if (!ok) fail("treebuilder");
  if (ok) ok = L.has ? insert(sub, "header", &L.header) : insert(sub, "header", header);
  for (size_t k = 0; ok && k < L.segs.size(); k++) ok = insert(sub, seg_name(k + 1), &L.segs[k]);
  for (size_t k = 0; ok && k < add.size(); k++) ok = insert(sub, seg_name(L.segs.size() + k + 1), add[k]);
  if (ok && (git_treebuilder_write(&sub_id, sub) < 0 || git_treebuilder_insert(nullptr, root, kProgDir, &sub_id, GIT_FILEMODE_TREE) < 0 ||
             git_treebuilder_write(&root_id, root) < 0 || git_tree_lookup(&tree, g_repo, &root_id) < 0)) ok = fail("tree") == 0;
  if (ok && git_signature_new(&sig, "meaning", "meaning@localhost", (git_time_t)time, 0) < 0) ok = fail("signature") == 0;
  if (ok && git_commit_create(&cid, g_repo, ref.c_str(), sig, sig, nullptr, msg.c_str(), tree, parents.size(), parents.empty() ? nullptr : const_cast<const git_commit**>(parents.data())) < 0)
    ok = fail("commit") == 0;
  if (ok) out = hexof(&cid);
  git_signature_free(sig); git_tree_free(tree); git_treebuilder_free(sub); git_treebuilder_free(root);
  return out;
}

// The grower at a branch's head: kept from the last growth while the head is the commit it made (puts one after another
// compile only their own commit), else resumed from the program in git, its knowledge rebuilt from its statement tables.
struct Tip {
  bool valid = false;
  git_oid head{};
  syn::Grower g;
};
Tip g_tip;
bool tip_at(const git_commit* head, const Layout& L) {
  if (g_tip.valid && head && git_oid_equal(&g_tip.head, git_commit_id(head))) return true;
  g_tip = Tip();
  if (!L.has) { g_tip.g.begin(store_opt()); }
  else {
    std::string wire, why;
    if (!read_program(L, wire)) return false;
    size_t added = 0;
    if (!syn::grow(g_tip.g, wire, std::vector<mm::Version>(), store_opt(), added, why)) { g_err = why; return false; }
  }
  g_tip.valid = head != nullptr;
  if (head) g_tip.head = *git_commit_id(head);
  return true;
}
// The tip moved to `commit` (hex) by a growth the grower made.
void tip_moved(const std::string& commit) {
  if (commit.empty() || git_oid_fromstr(&g_tip.head, commit.c_str()) < 0) g_tip.valid = false;
  else g_tip.valid = true;
}
// The current branch's head commit, tree and program layout. 0, 1 for a branch with no commits, -1 on error. A 1.x branch is
// refused unless v1_ok.
int branch_at(git_commit** head, git_tree** tree, Layout& L, bool v1_ok = false) {
  const int rc = load_head(head, tree);
  if (rc < 0) return -1;
  if (!layout_of(*tree, L)) { git_tree_free(*tree); git_commit_free(*head); *tree = nullptr; *head = nullptr; return -1; }
  if (L.v1 && !v1_ok) {
    g_err = "this branch is a 1.x store (its sources and records as files): run migrate to compile it into a program";
    git_tree_free(*tree); git_commit_free(*head); *tree = nullptr; *head = nullptr;
    return -1;
  }
  return rc;
}
// The program at what `at` names on the current branch (its head when empty), and that commit's id.
bool program_at(const std::string& at, std::string& wire, std::string& commit_hex) {
  git_commit* head = nullptr; git_tree* tree = nullptr;
  Layout L;
  wire.clear(); commit_hex.clear();
  int rc = 0;
  if (at.empty()) rc = branch_at(&head, &tree, L);
  else {
    git_oid id;
    if (!resolve(at, &id)) { g_err = "no such version or commit: " + at; return false; }
    rc = git_commit_lookup(&head, g_repo, &id) == 0 && git_commit_tree(&tree, head) == 0 ? 0 : fail("commit");
    if (rc == 0 && !layout_of(tree, L)) rc = -1;
  }
  if (rc < 0) return false;
  const bool ok = rc > 0 || read_program(L, wire);
  if (head) commit_hex = hexof(git_commit_id(head));
  git_tree_free(tree); git_commit_free(head);
  return ok;
}
// A branch's registers, loaded from its compiled program (each segment decoded once; nothing rebuilt or replayed): what
// get, list, log, reasonLoad, citations and what-if read.
bool sources_of(const std::string& wire, syn::State& st) {
  std::string why;
  if (wire.empty()) { st.clear(); return true; }
  if (!syn::load_sources(wire, st, why)) { g_err = why; return false; }
  return true;
}
// A program's final state (its registers, meanings and ledgers), replayed: what a merge reads.
bool state_of(const std::string& wire, syn::State& st) {
  st.clear();
  if (wire.empty()) return true;
  syn::Replay R;
  std::string why;
  if (!syn::replay(wire, R, why, [](const syn::Seg&, const syn::State&, const syn::View&, bool) { return true; })) { g_err = why; return false; }
  st = std::move(R.st);
  return true;
}
// Calls fn(key, item) for every register of a state, in history order.
template <class F> void each_register(const syn::State& st, F fn) {
  for (auto it = st.lower_bound("4C\t"); it != st.end() && it->first.compare(0, 3, "4C\t") == 0; ++it)
    if (syn::is_register(it->second.ops[0])) fn(it->first, it->second);
}
int64_t ordinal_of(const std::string& key) { return atoll(key.substr(3, 8).c_str()); }
// Each ref's latest SHA-1 on the branch at `head` (layout L): the grower's, when it is at that head; else read from the
// program's registers (loaded, not replayed), so a write that changes nothing never builds the grower.
bool sha1s_at(const git_commit* head, const Layout& L, std::unordered_map<std::string, std::string>& out) {
  out.clear();
  if (g_tip.valid && head && git_oid_equal(&g_tip.head, git_commit_id(head))) { out = g_tip.g.sha1_of; return true; }
  std::string wire;
  syn::State st;
  if (!read_program(L, wire) || !sources_of(wire, st)) return false;
  each_register(st, [&](const std::string&, const syn::Item& it) { out[mm::unlex(it.ops[0].s[0])] = it.ops[0].s[3]; });
  return true;
}

// Stores `raw` as the source of `ref` on the current branch: analysed in memory, compiled into one segment and committed; the
// text is then dropped. Returns the version's id, "unchanged" when the ref's latest version has the same SHA-1, or NULL.
const char* put_source(const std::string& ref, const std::string& raw) {
  git_commit* head = nullptr; git_tree* tree = nullptr;
  Layout L;
  if (branch_at(&head, &tree, L) < 0) return nullptr;
  const char* result = nullptr;
  const std::string sha1 = cap::sha1_hex(raw);
  std::unordered_map<std::string, std::string> have;
  if (!sha1s_at(head, L, have)) {}
  else if (have.count(ref) && have[ref] == sha1) result = ret("unchanged");
  else if (tip_at(head, L)) {
    {
      mm::Version v;
      v.ref = ref; v.time = now_time(); v.source = raw; v.has_source = true; v.record = analyze_impl(raw, ref);
      v.commit = version_id(g_tip.g.last_commit, v.time, ref, sha1);
      const std::string id = v.commit;
      const long long time = v.time;
      const size_t before = g_tip.g.wire.size();
      const std::string header = g_tip.g.wire.substr(0, 12);
      { mm::Classical classical; g_tip.g.add({&v}, true); }
      const std::vector<const git_commit*> parents = head ? std::vector<const git_commit*>{head} : std::vector<const git_commit*>{};
      const std::string c = commit_program(cur_ref(), parents, L, header, {g_tip.g.wire.substr(before)},
                                           version_message(1, ref, ref, sha1, id), time);
      tip_moved(c);
      if (!c.empty()) result = ret(id);
    }
  }
  git_tree_free(tree); git_commit_free(head);
  return result;
}

// ---- streaming ingest into the store ----
// What an ingest stored, one per part, once its commit is made.
struct Ingested {
  std::string ref, part_ref, commit, sha1;  // commit: the version's id; "" for a part whose source the branch already held
  size_t doc = 0, index = 0;
  uint64_t base_offset = 0, base_line = 1, bytes = 0;
  bool last = false;
};
// Documents streamed into the current branch (src/stream.cpp cuts and analyses them part by part). Each part becomes a version
// of its own ref (the document's, or ref#pNNNNN when it was cut), compiled into the open commit as it comes and then dropped:
// the parts' text is never held past its compilation. A commit is closed (its reasoning done and its segment committed) each
// time commit_bytes of text are in it, when a ref comes again, and when the ingest ends.
class StoreIngest {
 public:
  StoreIngest(const stream::Options& o, uint64_t commit_bytes, std::function<void(const Ingested&)> on_part, std::function<void(const stream::Doc&)> on_doc = {})
      : commit_bytes_(commit_bytes ? commit_bytes : 1), on_part_(std::move(on_part)), on_doc_(std::move(on_doc)),
        in_(with_no_capsules(o), [this](const stream::Part& p) { part(p); }, [this](const stream::Doc& d) { doc(d); }) {}
  ~StoreIngest() {
    if (g_tip.g.commit_open()) g_tip.valid = false;  // an ingest left open: the grower holds a commit git never got
    git_tree_free(tree_); git_commit_free(head_);
  }
  // Opens the current branch for writing; false (g_err set) on error.
  bool begin() {
    if (!g_repo) { g_err = "store not open"; return false; }
    if (branch_at(&head_, &tree_, L_) < 0 || !sha1s_at(head_, L_, have_)) return false;
    bounded_heap();
    return ok_ = true;
  }
  void doc_begin(const std::string& ref) { in_.begin(ref); }
  void feed(const char* p, size_t n) { in_.feed(p, n); }
  void doc_end(const std::string& meta = "") { in_.end(meta); }
  // Every part analysed, compiled and committed; false (g_err set) if a commit could not be made.
  bool finish() {
    in_.finish();
    if (ok_) commit();
    return ok_;
  }
  size_t documents() const { return in_.documents(); }
  size_t parts() const { return in_.parts(); }
  size_t unchanged() const { return unchanged_; }
  uint64_t bytes() const { return in_.bytes(); }
  size_t peak_held() const { return in_.peak_held(); }
  const std::vector<std::string>& commits() const { return commits_; }
  std::string head() const { return version_; }

 private:
  struct Pending { Ingested x; std::unique_ptr<stream::Doc> doc; };
  static stream::Options with_no_capsules(stream::Options o) { o.capsules = false; return o; }
  void part(const stream::Part& p) {
    if (!ok_) return;
    if (pending_refs_.count(p.part_ref)) commit();  // the same ref again: its earlier version is committed first
    if (!ok_) return;
    Pending q;
    q.x.ref = p.ref; q.x.part_ref = p.part_ref; q.x.doc = p.doc; q.x.index = p.index;
    q.x.base_offset = p.base_offset; q.x.base_line = p.base_line; q.x.bytes = p.text.size(); q.x.last = p.last;
    q.x.sha1 = cap::sha1_hex(p.text);
    auto have = have_.find(p.part_ref);
    if (have != have_.end() && have->second == q.x.sha1) unchanged_++;  // stored already: not a new version
    else {
      if (!grower_) {  // the first part that is new: only now is the grower built (an ingest of nothing new never builds it)
        if (!tip_at(head_, L_)) { ok_ = false; return; }
        grower_ = true;
      }
      have_[p.part_ref] = q.x.sha1;
      if (!g_tip.g.commit_open()) {
        time_ = now_time();
        id_ = version_id(g_tip.g.last_commit, time_, p.part_ref, q.x.sha1);
        start_ = g_tip.g.wire.size();
        first_ = p.part_ref;
        mm::Classical classical;
        g_tip.g.open_commit(id_, time_);
      }
      auto v = std::make_unique<mm::Version>();
      v->ref = p.part_ref; v->commit = id_; v->time = time_; v->record = p.record; v->source = p.text; v->has_source = true;
      batch_bytes_ += p.text.size() + p.record.size();
      batch_.push_back(std::move(v));
      if (batch_.size() >= kBatch || batch_bytes_ >= kBatchBytes) compile_batch();
      q.x.commit = id_;
      last_ = p.part_ref;
      pending_bytes_ += p.text.size();
      stored_++;
      pending_refs_.insert(p.part_ref);
    }
    pending_.push_back(std::move(q));
    if (pending_bytes_ >= commit_bytes_) commit();
  }
  // A document's line follows its last part's: with it while that part waits for its commit, else at once.
  void doc(const stream::Doc& d) {
    if (!pending_.empty()) pending_.back().doc.reset(new stream::Doc(d));
    else if (on_doc_) on_doc_(d);
  }
  // The new parts waiting, compiled into the open commit in their order (each part's own work on every core).
  void compile_batch() {
    if (batch_.empty()) return;
    std::vector<const mm::Version*> group;
    for (auto& v : batch_) group.push_back(v.get());
    { mm::Classical classical; g_tip.g.add_versions(group, true); }
    batch_.clear();
    batch_bytes_ = 0;
  }
  void commit() {
    if (pending_.empty()) return;
    compile_batch();
    if (g_tip.g.commit_open()) {
      { mm::Classical classical; g_tip.g.close_commit(); }
      const std::string header = g_tip.g.wire.substr(0, 12);
      const std::vector<const git_commit*> parents = head_ ? std::vector<const git_commit*>{head_} : std::vector<const git_commit*>{};
      const std::string c = commit_program(cur_ref(), parents, L_, header, {g_tip.g.wire.substr(start_)},
                                           version_message(stored_, first_, last_, g_tip.g.sha1_of[first_], id_), time_);
      tip_moved(c);
      git_oid id;
      git_commit* nc = nullptr;
      git_tree* nt = nullptr;
      if (c.empty() || git_oid_fromstr(&id, c.c_str()) < 0 || git_commit_lookup(&nc, g_repo, &id) < 0 || git_commit_tree(&nt, nc) < 0 || !layout_of(nt, L_)) {
        git_commit_free(nc); git_tree_free(nt);
        if (g_err.empty()) fail("commit");
        g_tip.valid = false;
        ok_ = false;
        return;
      }
      git_commit_free(head_); git_tree_free(tree_);
      head_ = nc; tree_ = nt;
      commits_.push_back(id_);
      version_ = id_;
    }
    for (auto& p : pending_) {
      on_part_(p.x);
      if (p.doc && on_doc_) on_doc_(*p.doc);
    }
    pending_.clear();
    pending_refs_.clear();
    pending_bytes_ = 0;
    stored_ = 0;
    release_memory();
  }
  uint64_t commit_bytes_;
  std::function<void(const Ingested&)> on_part_;
  std::function<void(const stream::Doc&)> on_doc_;
  stream::Ingest in_;
  git_commit* head_ = nullptr;
  git_tree* tree_ = nullptr;
  Layout L_;
  std::vector<Pending> pending_;
  std::unordered_set<std::string> pending_refs_;  // the refs the open commit has
  static constexpr size_t kBatch = 16, kBatchBytes = (size_t)4 << 20;  // new parts compiled together: at most these many, or bytes
  std::vector<std::unique_ptr<mm::Version>> batch_;
  uint64_t batch_bytes_ = 0;
  uint64_t pending_bytes_ = 0;
  size_t stored_ = 0, unchanged_ = 0, start_ = 0;
  long long time_ = 0;
  std::string id_, first_, last_, version_;
  std::vector<std::string> commits_;
  std::unordered_map<std::string, std::string> have_;  // each ref's latest SHA-1 (the parts this ingest stored included)
  bool ok_ = false, grower_ = false;
};

// A statement's citation by register (qr::register_citer while the store is open): the register of `ref` at `version` in the
// program of the branch whose knowledge was loaded last, else of HEAD. Each head's program is read and indexed once.
bool cite_register(const std::string& ref, const std::string& version, const std::string& id, const std::string& token, std::string& json, bool& verified) {
  if (!g_repo) return false;
  std::string seen;
  for (const std::string& b : {g_known_branch, std::string()}) {
    git_oid head;
    if (git_reference_name_to_id(&head, g_repo, b.empty() ? "HEAD" : ("refs/heads/" + b).c_str()) < 0) continue;
    const std::string key = hexof(&head);
    if (key == seen) continue;
    seen = key;
    auto load = [&](std::string& wire) {
      git_commit* c = nullptr; git_tree* t = nullptr;
      Layout L;
      const bool ok = git_commit_lookup(&c, g_repo, &head) == 0 && git_commit_tree(&t, c) == 0 && layout_of(t, L) && read_program(L, wire);
      git_tree_free(t); git_commit_free(c);
      return ok;
    };
    if (syn::register_cite(key, load, ref, version, id, token, json, verified)) return true;
  }
  return false;
}
}  // namespace

extern "C" {
const char* store_error() { return g_err.c_str(); }
// Length of the last returned string.
int store_ret_len() { return (int)g_ret.size(); }

// Opens (creating if needed) the repository at `path`. Returns 0 on success.
int store_open(const char* path) {
  if (g_repo) return 0;
  git_libgit2_init();
  git_libgit2_opts(GIT_OPT_SET_OWNER_VALIDATION, 0);
  if (git_repository_init(&g_repo, path, 0) < 0) return fail("init");
  qr::register_citer = cite_register;
  return 0;
}

void store_close() {
  iter_reset();
  v1::g_vi = v1::VersionIndex();
  g_tip = Tip();
  g_branch.clear();
  g_known_branch.clear();
  qr::register_citer = nullptr;
  if (g_repo) git_repository_free(g_repo);
  g_repo = nullptr;
  git_libgit2_shutdown();
}

int store_put_begin(const char* ref) {
  if (!g_repo) { g_err = "store not open"; return -1; }
  g_put_ref = ref; g_put_buf.clear(); g_putting = true; g_importing = false;
  return 0;
}

int store_put_chunk(const char* data, int len) {
  if (!g_putting && !g_importing) { g_err = "put not started"; return -1; }
  g_put_buf.append(data, (size_t)len);
  return 0;
}

// Compiles the buffered source into the branch's program (put_source). Returns the version's id, "unchanged", or NULL.
const char* store_put_end() {
  if (!g_putting) { g_err = "put not started"; return nullptr; }
  g_putting = false;
  const std::string raw = std::move(g_put_buf);
  g_put_buf.clear();
  return put_source(g_put_ref, raw);
}
// Streaming ingest into the current branch (StoreIngest): store_ingest_begin(options), then per document store_ingest_doc(ref),
// store_ingest_chunk any number of times and store_ingest_doc_end(meta), then store_ingest_end(). Options (JSON, all
// optional): max_segment (65536), batch (16), commit_bytes (64 MiB). store_ingest_end returns {documents, parts, stored,
// unchanged, bytes, commits (version ids), head, peak_held, max_segment, commit_bytes, parts_list: [{part, ref, doc, index,
// base_offset, base_line, bytes, sha1, commit}] (the first 1000), listed}, or NULL on error.
std::unique_ptr<StoreIngest> g_ingest;
std::string g_ingest_list;
size_t g_ingest_listed = 0, g_ingest_max_segment = 0;
uint64_t g_ingest_commit_bytes = 0;
int store_ingest_begin(const char* options) {
  if (!g_repo) { g_err = "store not open"; return -1; }
  stream::Options o;
  uint64_t commit_bytes = 64ull << 20;
  if (options && *options) {
    const std::string text = options;
    Parser p(text);
    const J j = p.all();
    if (j.t != 'o') { g_err = "ingest options are not a JSON object"; return -1; }
    if (j.at("max_segment").t == 'd') o.max_segment = (size_t)j.at("max_segment").d;
    if (j.at("batch").t == 'd') o.batch = (size_t)j.at("batch").d;
    if (j.at("commit_bytes").t == 'd') commit_bytes = (uint64_t)j.at("commit_bytes").d;
  }
  g_ingest_list.clear();
  g_ingest_listed = 0;
  g_ingest_max_segment = std::max<size_t>(o.max_segment, 64);
  g_ingest_commit_bytes = commit_bytes;
  g_ingest.reset();
  g_ingest.reset(new StoreIngest(o, commit_bytes, [](const Ingested& x) {
    if (g_ingest_listed >= 1000) return;
    g_ingest_list += std::string(g_ingest_listed++ ? "," : "") + "{\"part\":" + q(x.part_ref) + ",\"ref\":" + q(x.ref) + ",\"doc\":" + std::to_string(x.doc) +
                     ",\"index\":" + std::to_string(x.index) + ",\"base_offset\":" + std::to_string(x.base_offset) + ",\"base_line\":" + std::to_string(x.base_line) +
                     ",\"bytes\":" + std::to_string(x.bytes) + ",\"sha1\":" + q(x.sha1) + ",\"commit\":" + (x.commit.empty() ? "null" : q(x.commit)) + "}";
  }));
  if (!g_ingest->begin()) { g_ingest.reset(); return -1; }
  return 0;
}
int store_ingest_doc(const char* ref) {
  if (!g_ingest) { g_err = "ingest not started"; return -1; }
  g_ingest->doc_begin(ref ? ref : "");
  return 0;
}
int store_ingest_chunk(const char* data, int len) {
  if (!g_ingest) { g_err = "ingest not started"; return -1; }
  g_ingest->feed(data, (size_t)len);
  return 0;
}
int store_ingest_doc_end(const char* meta) {
  if (!g_ingest) { g_err = "ingest not started"; return -1; }
  g_ingest->doc_end(meta ? meta : "");
  return 0;
}
const char* store_ingest_end() {
  if (!g_ingest) { g_err = "ingest not started"; return nullptr; }
  std::unique_ptr<StoreIngest> in = std::move(g_ingest);
  if (!in->finish()) return nullptr;
  std::string commits;
  for (auto& c : in->commits()) commits += (commits.empty() ? "" : ",") + q(c);
  const std::string o = "{\"documents\":" + std::to_string(in->documents()) + ",\"parts\":" + std::to_string(in->parts()) +
                        ",\"stored\":" + std::to_string(in->parts() - in->unchanged()) + ",\"unchanged\":" + std::to_string(in->unchanged()) +
                        ",\"bytes\":" + std::to_string(in->bytes()) + ",\"commits\":[" + commits + "],\"head\":" + (in->head().empty() ? "null" : q(in->head())) +
                        ",\"peak_held\":" + std::to_string(in->peak_held()) + ",\"max_segment\":" + std::to_string(g_ingest_max_segment) +
                        ",\"commit_bytes\":" + std::to_string(g_ingest_commit_bytes) + ",\"parts_list\":[" + g_ingest_list + "],\"listed\":" + std::to_string(g_ingest_listed) + "}";
  g_ingest_list.clear();
  return ret(o);
}

// A source's latest register (src/synaptic.cpp, register_json, with its statement table), or NULL ("not found").
const char* store_get(const char* ref) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  std::string wire, commit;
  syn::State st;
  if (!program_at("", wire, commit) || !sources_of(wire, st)) return nullptr;
  const std::string r = ref ? ref : "";
  const syn::Item* last = nullptr;
  each_register(st, [&](const std::string&, const syn::Item& it) { if (mm::unlex(it.ops[0].s[0]) == r) last = &it; });
  if (!last) { g_err = "not found"; return nullptr; }
  return ret(syn::register_json(*last, true));
}

// Replaces the reasoner's knowledge with the branch's: each register's statement table added in history order, as the
// program's compiler added them, so the reasoner answers as the program does. Returns the reasoner's stats JSON.
const char* store_reason_load() {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  reason_impl("reset", "");
  g_last_commit.clear();
  std::string wire, commit, why;
  syn::State st;
  if (!program_at("", wire, commit) || !sources_of(wire, st)) return nullptr;
  syn::Recs recs;
  if (!syn::knowledge_records(st, false, recs, why)) { g_err = why; return nullptr; }
  st.clear();
  std::vector<J> js(recs.size());
  actor::parallel_for(recs.size(), 16, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) { Parser p(recs[i].first); js[i] = p.all(); } });
  for (size_t i = 0; i < recs.size(); i++) if (js[i].t == 'o') add_record(g_kb, js[i], recs[i].second.first, (long)recs[i].second.second);
  if (!recs.empty()) g_last_commit = recs.back().second.first;
  g_known_branch = g_branch;
  return ret(reason_impl("stats", ""));
}

// Iterator over every source's latest register (register_json, without its table), by ref. Pull with store_next() until NULL.
int store_list_begin() {
  iter_reset();
  if (!g_repo) { g_err = "store not open"; return -1; }
  std::string wire, commit;
  syn::State st;
  if (!program_at("", wire, commit) || !sources_of(wire, st)) return -1;
  std::map<std::string, const syn::Item*> latest;
  each_register(st, [&](const std::string&, const syn::Item& it) { latest[mm::unlex(it.ops[0].s[0])] = &it; });
  for (auto& kv : latest) g_it_rows.push_back(syn::register_json(*kv.second, false));
  return 0;
}

// Iterator over the versions of a ref, newest first, as "<version> <unix time>".
int store_log_begin(const char* ref) {
  iter_reset();
  if (!g_repo) { g_err = "store not open"; return -1; }
  std::string wire, commit;
  syn::State st;
  if (!program_at("", wire, commit) || !sources_of(wire, st)) return -1;
  const std::string r = ref ? ref : "";
  each_register(st, [&](const std::string&, const syn::Item& it) {
    if (mm::unlex(it.ops[0].s[0]) == r) g_it_rows.push_back(it.ops[0].s[1] + " " + std::to_string(it.ops[0].n[1]));
  });
  std::reverse(g_it_rows.begin(), g_it_rows.end());
  return 0;
}

const char* store_next() {
  if (g_it_index >= g_it_rows.size()) { iter_reset(); return nullptr; }
  return ret(g_it_rows[g_it_index++]);
}
}  // extern "C"

// ---- counterfactual branches ----
namespace {
bool valid_branch(const std::string& name) {
  int ok = 0;
  return !name.empty() && git_branch_name_is_valid(&ok, name.c_str()) == 0 && ok;
}
// The name of the branch HEAD points at ("master" in a new repository).
std::string head_branch() {
  git_reference* r = nullptr;
  std::string n;
  if (git_reference_lookup(&r, g_repo, "HEAD") == 0) {
    const char* t = git_reference_symbolic_target(r);
    if (t && strncmp(t, "refs/heads/", 11) == 0) n = t + 11;
  }
  git_reference_free(r);
  return n;
}
// Restores the selected branch when a call that switches to HEAD returns.
struct UseHead {
  std::string saved;
  UseHead() : saved(g_branch) { g_branch.clear(); }
  ~UseHead() { g_branch = saved; }
};
// One commit's program: its commit, layout and bytes.
struct Prog {
  git_oid id{};
  Layout L;
  std::string wire;
};
bool prog_of(const git_oid* id, Prog& p) {
  git_commit* c = nullptr;
  git_tree* t = nullptr;
  p = Prog();
  p.id = *id;
  const bool ok = git_commit_lookup(&c, g_repo, id) == 0 && git_commit_tree(&t, c) == 0 && layout_of(t, p.L) && read_program(p.L, p.wire);
  if (!ok && g_err.empty()) fail("commit");
  git_tree_free(t); git_commit_free(c);
  return ok;
}
// The latest register of each ref among the registers after the first `from` segments (and, with upto, up to it), by ref.
std::map<std::string, std::pair<std::string, std::string>> latest_after(const syn::State& st, int64_t from, int64_t upto = INT64_MAX) {
  std::map<std::string, std::pair<std::string, std::string>> m;  // ref -> (its register's key, its SHA-1)
  each_register(st, [&](const std::string& key, const syn::Item& it) {
    const int64_t o = ordinal_of(key);
    if (o > from && o <= upto) m[mm::unlex(it.ops[0].s[0])] = {key, it.ops[0].s[3]};
  });
  return m;
}

// What merging `name` into HEAD would do. The base is git's merge base and its program's segments; when the base holds no
// program (branches migrated one at a time), the segments the two programs share. Fills the reasoner: main = HEAD's knowledge,
// fork = that plus the branch's statement tables since the base, so fork.* ops explore the counterfactual afterwards.
struct WhatIf {
  git_oid main{}, tip{}, base{};
  size_t ahead = 0, behind = 0, base_segs = 0;
  Prog pm, pt;
  syn::State st;                              // the branch's program's state (a merge takes its registers)
  std::vector<std::string> take;              // the keys of the branch's registers the merge takes
  std::vector<std::string> sources, conflicts;  // refs the branch changes; refs changed differently on both sides
  std::string violations = "[]", json;
};
bool whatif(const std::string& name, WhatIf& w) {
  if (!valid_branch(name)) { g_err = "bad branch name"; return false; }
  UseHead use_head;
  if (git_reference_name_to_id(&w.main, g_repo, "HEAD") != 0) { g_err = "empty store"; return false; }
  if (git_reference_name_to_id(&w.tip, g_repo, ("refs/heads/" + name).c_str()) != 0) { g_err = "no such branch: " + name; return false; }
  if (git_merge_base(&w.base, g_repo, &w.main, &w.tip) < 0) { fail("merge base"); return false; }
  if (git_graph_ahead_behind(&w.ahead, &w.behind, g_repo, &w.tip, &w.main) < 0) { fail("ahead/behind"); return false; }
  Prog pb;
  if (!prog_of(&w.main, w.pm) || !prog_of(&w.tip, w.pt) || !prog_of(&w.base, pb)) return false;
  if (w.pm.L.v1 || w.pt.L.v1) { g_err = "a 1.x branch: run migrate on it first"; return false; }
  auto shared = [](const Layout& x, const Layout& y) {
    size_t k = 0;
    while (k < x.segs.size() && k < y.segs.size() && git_oid_equal(&x.segs[k], &y.segs[k])) k++;
    return k;
  };
  // The branch's versions since the base are those after the segments its program shares with the base's (all of the base's
  // when the branch grew from it). When the base holds no program, the segments the two programs share stand for it.
  w.base_segs = pb.L.has ? shared(pb.L, w.pt.L) : shared(w.pm.L, w.pt.L);
  syn::State sm, sb;
  if (!sources_of(w.pt.wire, w.st) || !sources_of(w.pm.wire, sm) || (pb.L.has && !sources_of(pb.wire, sb))) return false;
  const int64_t b = (int64_t)w.base_segs;
  // Each source's latest version (by SHA-1) at the base, on the branch and on main, compared three ways. Main's program need
  // not hold the base's segments: a merge adds its own segment, so a branch merged before is compared by what main holds.
  const auto at_base = pb.L.has ? latest_after(sb, 0) : latest_after(w.st, 0, b), on_branch = latest_after(w.st, b), on_main = latest_after(sm, 0);
  for (auto& [ref, reg] : on_branch) {
    auto was = at_base.find(ref);
    auto m = on_main.find(ref);
    const std::string base_sha = was == at_base.end() ? "" : was->second.second, main_sha = m == on_main.end() ? "" : m->second.second;
    if (base_sha == reg.second) continue;  // changed and changed back: not part of the merge
    w.sources.push_back(ref);
    if (main_sha == reg.second) continue;  // main has it: the same change, or merged before
    if (main_sha == base_sha) w.take.push_back(reg.first);  // only the branch changed it
    else w.conflicts.push_back(ref);
  }
  sm.clear(); sb.clear();

  // Reasoner: main truth, then a fork with the branch's versions (in history order) on top.
  if (!store_reason_load()) return false;
  const std::string main_last = g_last_commit;
  const long main_seq = g_kb.seq;
  reason_impl("fork", "");
  {
    std::set<std::string> changed(w.sources.begin(), w.sources.end());
    syn::Recs recs;
    std::string why;
    syn::State since;
    each_register(w.st, [&](const std::string& key, const syn::Item& it) {
      if (ordinal_of(key) > b && changed.count(mm::unlex(it.ops[0].s[0]))) since.emplace(key, it);
    });
    if (!syn::knowledge_records(since, false, recs, why)) { g_err = why; return false; }
    for (auto& r : recs) {
      Parser p(r.first);
      const J j = p.all();
      if (j.t == 'o') add_record(g_fork, j, r.second.first, (long)r.second.second);
    }
  }

  // What the branch touches: entities of statements and relations it adds or retires.
  std::set<std::string> touched;
  for (auto& f : g_fork.facts) if (f.seq > main_seq || (f.until != kForever && f.until > main_seq)) touched.insert(f.ents.begin(), f.ents.end());
  for (auto& e : g_fork.edges) if (e.seq > main_seq || (e.until != kForever && e.until > main_seq)) { touched.insert(e.subj); touched.insert(e.obj); }
  std::string impact = "[";
  int n = 0;
  for (const std::string& ent : touched) {
    if (n == 25) break;
    const std::string rm = reason_impl("impact.report", ent), rf = reason_impl("fork.impact.report", ent);  // Parser keeps a reference
    Parser pm(rm), pf(rf);
    J a = pm.val(), c = pf.val();
    if (a.t != 'o' || c.t != 'o' || c.at("error").t == 's') continue;
    impact += std::string(n++ ? "," : "") + "{\"entity\":" + q(ent) + ",\"reached\":" + num(c.at("reached").d) + ",\"blast_radius\":" + num(c.at("blast_radius").d) +
              ",\"main_reached\":" + num(a.at("error").t == 's' ? 0 : a.at("reached").d) + ",\"main_blast_radius\":" + num(a.at("error").t == 's' ? 0 : a.at("blast_radius").d) + "}";
  }
  impact += "]";
  w.violations = reason_impl("violations", "");
  const bool mergeable = w.ahead > 0 && w.conflicts.empty() && w.violations == "[]";
  w.json = "{\"branch\":" + q(name) + ",\"into\":" + q(head_branch()) + ",\"base\":" + q(version_at(&w.base)) + ",\"main\":" + q(version_at(&w.main)) +
           ",\"tip\":" + q(version_at(&w.tip)) + ",\"base_segments\":" + std::to_string(w.base_segs) + ",\"ahead\":" + std::to_string(w.ahead) +
           ",\"behind\":" + std::to_string(w.behind) + ",\"sources\":" + jarr(w.sources) + ",\"conflicts\":" + jarr(w.conflicts) +
           ",\"diff\":" + reason_impl("fork.diff", main_last + "\tnow") + ",\"violations\":" + w.violations + ",\"resolved\":" + reason_impl("violations.resolved", "") +
           ",\"touched\":" + jarr(std::vector<std::string>(touched.begin(), touched.end())) + ",\"impact\":" + impact + ",\"mergeable\":" + (mergeable ? "true" : "false") + "}";
  return true;
}
}  // namespace

extern "C" {
// Selects the branch later calls act on ("" = HEAD). Returns 0, or -1 for a name git would not accept.
int store_use(const char* branch) {
  const std::string b = branch ? branch : "";
  if (!b.empty() && !valid_branch(b)) { g_err = "bad branch name"; return -1; }
  g_branch = b;
  return 0;
}

// Every branch as JSON: [{name, commit (its tip's version), git (the tip's commit id), head, ahead, behind}], ahead/behind
// counted against HEAD.
const char* store_branches() {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  git_oid head{};
  const bool has_head = git_reference_name_to_id(&head, g_repo, "HEAD") == 0;
  git_branch_iterator* it = nullptr;
  if (git_branch_iterator_new(&it, g_repo, GIT_BRANCH_LOCAL) < 0) { fail("branches"); return nullptr; }
  std::vector<std::pair<std::string, std::string>> rows;
  git_reference* r = nullptr;
  git_branch_t type;
  while (git_branch_next(&r, &type, it) == 0) {
    const char* nm = nullptr;
    git_branch_name(&nm, r);
    const git_oid* tip = git_reference_target(r);
    size_t ahead = 0, behind = 0;
    if (tip && has_head) git_graph_ahead_behind(&ahead, &behind, g_repo, tip, &head);
    rows.push_back({nm ? nm : "", "{\"name\":" + q(nm ? nm : "") + ",\"commit\":" + q(tip ? version_at(tip) : "") + ",\"git\":" + q(tip ? hexof(tip) : "") +
                                      ",\"head\":" + (git_branch_is_head(r) ? "true" : "false") + ",\"ahead\":" + std::to_string(ahead) + ",\"behind\":" + std::to_string(behind) + "}"});
    git_reference_free(r);
  }
  git_branch_iterator_free(it);
  std::sort(rows.begin(), rows.end());
  std::string o = "[";
  for (size_t i = 0; i < rows.size(); i++) o += (i ? "," : "") + rows[i].second;
  return ret(o + "]");
}

// Creates branch `name` at `from` (a branch, a version, a commit id, or "" for HEAD). Returns its version, or NULL (an existing
// name, a bad name, an empty store).
const char* store_branch_create(const char* name, const char* from) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  const std::string n = name ? name : "", f = from ? from : "";
  if (!valid_branch(n)) { g_err = "bad branch name"; return nullptr; }
  git_oid at;
  if (f.empty()) { if (git_reference_name_to_id(&at, g_repo, "HEAD") != 0) { g_err = "empty store: put a source first"; return nullptr; } }
  else if (!resolve(f, &at)) { g_err = "unknown start: " + f; return nullptr; }
  git_commit* c = nullptr;
  git_reference* r = nullptr;
  const char* out = nullptr;
  if (git_commit_lookup(&c, g_repo, &at) < 0) fail("commit");
  else if (git_branch_create(&r, g_repo, n.c_str(), c, 0) < 0) { const int exists = git_error_last() && strstr(git_error_last()->message, "exists"); exists ? (void)(g_err = "branch exists: " + n) : (void)fail("branch"); }
  else out = ret(version_of(c));
  git_reference_free(r); git_commit_free(c);
  return out;
}

// Deletes branch `name` (not the one HEAD is on). Returns 0 or -1.
int store_branch_delete(const char* name) {
  if (!g_repo) { g_err = "store not open"; return -1; }
  const std::string n = name ? name : "";
  git_reference* r = nullptr;
  if (!valid_branch(n) || git_branch_lookup(&r, g_repo, n.c_str(), GIT_BRANCH_LOCAL) < 0) { g_err = "no such branch: " + n; return -1; }
  int rc = 0;
  if (git_branch_is_head(r)) { g_err = "cannot delete the branch HEAD is on"; rc = -1; }
  else if (git_branch_delete(r) < 0) rc = fail("delete");
  git_reference_free(r);
  if (rc == 0 && g_branch == n) g_branch.clear();
  return rc;
}

// Previews merging `branch` into HEAD (see whatif). The reasoner is left holding HEAD's knowledge and the counterfactual
// as its fork. Returns JSON, or NULL on error.
const char* store_whatif(const char* branch) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  WhatIf w;
  return whatif(branch ? branch : "", w) ? ret(w.json) : nullptr;
}

// Merges `branch` into HEAD: refused (merged: false, with the reason and the preview) when there is nothing to merge, when a
// source was changed differently on both sides, or, unless `force`, when the merge would introduce violations. Otherwise one
// commit with two parents (HEAD's tip, then the branch's) whose segment compiles the branch's latest register of every source
// only it changed onto HEAD's program, from the registers (their statement tables, blades, span hashes and frames), without
// text; its message records the gate. The reasoner is then reloaded from HEAD. Returns JSON, or NULL on error.
const char* store_merge(const char* branch, int force) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  const std::string name = branch ? branch : "";
  WhatIf w;
  if (!whatif(name, w)) return nullptr;
  auto refused = [&](const char* why) { return ret("{\"merged\":false,\"reason\":\"" + std::string(why) + "\",\"preview\":" + w.json + "}"); };
  if (w.ahead == 0) return refused("nothing to merge");
  if (!w.conflicts.empty()) return refused("conflict");
  if (w.violations != "[]" && !force) return refused("violations");
  UseHead use_head;
  int nv = 0;
  { Parser p(w.violations); J v = p.val(); nv = v.t == 'a' ? (int)v.a.size() : 0; }
  std::string refs;
  for (auto& s : w.sources) refs += "\n  " + s;
  git_commit *cm = nullptr, *ct = nullptr;
  std::string c, id, why;
  const long long time = now_time();
  if (git_commit_lookup(&cm, g_repo, &w.main) < 0 || git_commit_lookup(&ct, g_repo, &w.tip) < 0) fail("merge");
  else if (!tip_at(cm, w.pm.L)) {}
  else {
    std::set<std::string> take(w.take.begin(), w.take.end());
    std::vector<syn::Grower::RegIn> regs;
    std::vector<std::string> add;
    syn::State full;  // the branch replayed: its registers' statements are found in its meanings' ledgers
    bool ok = state_of(w.pt.wire, full) && syn::registers_of(full, [&](const std::string& key, const mm::Ins&) { return take.count(key) > 0; }, regs, why);
    full.clear();
    if (!ok && !why.empty()) g_err = why;
    if (ok && !regs.empty()) {
      id = version_id(g_tip.g.last_commit, time, "merge " + name, version_at(&w.tip));
      const size_t before = g_tip.g.wire.size();
      mm::Classical classical;
      g_tip.g.open_commit(id, time);
      ok = g_tip.g.add_registers(regs, why);
      if (ok) { g_tip.g.close_commit(); add.push_back(g_tip.g.wire.substr(before)); }
      else { g_err = why; g_tip.valid = false; }
    }
    if (ok) {
      const std::string msg = std::string(kPrefix) + "merge " + name + "\n\n" + (id.empty() ? "" : "version: " + id + "\n") + "branch: " + name + "\nbase: " + version_at(&w.base) +
                              "\nsources:" + refs + "\nviolations: " + std::to_string(nv) + "\nforced: " + (force && nv ? "yes" : "no") + "\nanalyzer: " + kAnalyzerVersion + "\n";
      c = commit_program("HEAD", {cm, ct}, w.pm.L, g_tip.g.wire.substr(0, 12), add, msg, time);
      tip_moved(c);
    }
  }
  git_commit_free(cm); git_commit_free(ct);
  if (c.empty()) return nullptr;
  if (!store_reason_load()) return nullptr;
  return ret("{\"merged\":true,\"commit\":" + q(id.empty() ? version_at(&w.main) : id) + ",\"git\":" + q(c) + ",\"branch\":" + q(name) + ",\"sources\":" + jarr(w.sources) +
             ",\"taken\":" + std::to_string(w.take.size()) + ",\"forced\":" + (force && nv ? "true" : "false") + ",\"violations\":" + w.violations + "}");
}
}  // extern "C"

// ---- programs in and out ----
namespace {
// The branch's ref as an import found it. If a commit fails midway, restore() moves the ref back (the commits already made
// stay in the object database, unreferenced), so a failed import leaves the branch, and every other branch, as it was.
struct RefGuard {
  std::string name;  // the ref commits go to: refs/heads/<branch>, HEAD's target, or HEAD when detached
  git_oid id{};
  bool had = false;
  RefGuard() : name(cur_ref()) {
    git_reference* h = nullptr;
    if (name == "HEAD" && git_reference_lookup(&h, g_repo, "HEAD") == 0) {
      if (git_reference_type(h) == GIT_REFERENCE_SYMBOLIC) name = git_reference_symbolic_target(h);
      git_reference_free(h);
    }
    had = git_reference_name_to_id(&id, g_repo, name.c_str()) == 0;
  }
  void restore() {
    const std::string err = g_err;
    git_reference* r = nullptr;
    if (had && name == "HEAD") git_repository_set_head_detached(g_repo, &id);
    else if (had) { if (git_reference_create(&r, g_repo, name.c_str(), &id, 1, "meaning: import rolled back") == 0) git_reference_free(r); }
    else if (git_reference_lookup(&r, g_repo, name.c_str()) == 0) { git_reference_delete(r); git_reference_free(r); }
    g_tip.valid = false;
    g_err = err;
  }
};
// Tests set this to make the n-th commit of an import fail (-1: never), to check the rollback.
int g_import_fail_at = -1;

// .synprog bytes, their base64, or a synaptic program's JSON envelope.
bool is_synprog(const std::string& d) {
  if (d.compare(0, 4, "SYNP") == 0 || d.compare(0, 6, "U1lOUA") == 0) return true;
  const std::string first = trim(d.substr(0, d.find('\n')));
  return first.find("\"format\":\"meaning-synprog\"") != std::string::npos || (first == "{" && d.find("\"meaning-synprog\"") != std::string::npos);
}
// Imports a program onto the current branch: one the store could have written (format 4, synaptic-compact, the default
// codec, commit segments only), onto an empty branch or one whose program it extends. It is read and checked whole (frame,
// checksums, chain, every commit's state) first; then each segment the branch lacks is committed as its own commit, with its
// version's id and time. If a commit fails the branch is moved back to where it was.
const char* syn_import(const std::string& data) {
  std::string wire, why;
  syn::Container c;
  if (!syn::read_any(data, wire, why) || !syn::unframe(wire, c, why, false, false)) { g_err = why; return nullptr; }
  const syn::Codec want = syn::effective_codec(syn::COMPACT, store_opt().codec);
  if (c.version != 4 || c.profile != syn::COMPACT || c.codec != want || !(c.flags & syn::F_DEFLATE))
    { g_err = "the store holds format 4 synaptic-compact programs compiled in full (" + syn::codec_json(want) + "): this one is format " + std::to_string(c.version) + " " +
              syn::profile_name(c.profile) + " " + syn::codec_json(c.codec); return nullptr; }
  for (auto& s : c.segs) if (s.kind != syn::SEG_COMMIT) { g_err = "a program with what-if branch segments is not stored (its later commits are chained to them)"; return nullptr; }
  syn::Replay R;
  struct Head { std::string id; long long time; std::string msg; };
  std::vector<Head> heads;  // each segment's version and time (its DIFF_BASE), and its commit message
  if (!syn::replay(wire, R, why, [&](const syn::Seg& g, const syn::State&, const syn::View&, bool) {
        if (g.ops.empty() || g.ops[0].op != syn::DIFF_BASE) return true;
        std::vector<const syn::Ins*> regs;
        for (auto& op : g.ops) if (syn::is_register(op)) regs.push_back(&op);
        const std::string first = regs.empty() ? "" : mm::unlex(regs.front()->s[0]), last = regs.empty() ? "" : mm::unlex(regs.back()->s[0]);
        heads.push_back({g.ops[0].s[1], g.ops[0].n[0], version_message(regs.size(), first, last, regs.empty() ? "" : regs.front()->s[3], g.ops[0].s[1])});
        return true;
      })) { g_err = why; return nullptr; }
  R = syn::Replay();
  if (heads.size() != c.segs.size()) { g_err = "a segment without its commit head"; return nullptr; }
  git_commit* head = nullptr; git_tree* tree = nullptr;
  Layout L;
  if (branch_at(&head, &tree, L) < 0) return nullptr;
  std::string have;
  const bool read = read_program(L, have);
  git_tree_free(tree);
  if (!read) { git_commit_free(head); return nullptr; }
  size_t from = L.segs.size();
  const bool extends = have.empty() || (wire.size() >= have.size() && wire.compare(0, have.size(), have) == 0);
  if (!extends && have.compare(0, wire.size(), wire) == 0) from = c.segs.size();  // the branch has it all already
  else if (!extends) { git_commit_free(head); g_err = "the program is not the branch's: its segments differ from the branch's first " + std::to_string(L.segs.size()) + " (merge it through a branch instead)"; return nullptr; }
  RefGuard guard;
  size_t imported = 0;
  std::string last;
  for (size_t k = from; k < c.segs.size(); k++) {
    const std::string seg = wire.substr(c.segs[k].at, c.segs[k].bytes);
    const std::vector<const git_commit*> parents = head ? std::vector<const git_commit*>{head} : std::vector<const git_commit*>{};
    const std::string cid = (int)imported == g_import_fail_at ? (g_err = "failing as the test asked", std::string())
                                                               : commit_program(cur_ref(), parents, L, wire.substr(0, 12), {seg},
                                                                                heads[k].msg, heads[k].time);
    git_oid id;
    git_commit* nc = nullptr;
    git_tree* nt = nullptr;
    if (cid.empty() || git_oid_fromstr(&id, cid.c_str()) < 0 || git_commit_lookup(&nc, g_repo, &id) < 0 || git_commit_tree(&nt, nc) < 0 || !layout_of(nt, L)) {
      git_commit_free(nc); git_tree_free(nt); git_commit_free(head);
      g_err = "segment " + std::to_string(k + 1) + ": " + g_err + " (nothing imported: the branch is as it was)";
      guard.restore();
      return nullptr;
    }
    git_tree_free(nt);
    git_commit_free(head);
    head = nc;
    imported++;
    last = heads[k].id;
  }
  git_commit_free(head);
  g_tip.valid = false;
  return ret("{\"imported\":" + std::to_string(imported) + ",\"unchanged\":" + std::to_string(c.segs.size() - imported) + ",\"segments\":" + std::to_string(c.segs.size()) +
             ",\"commit\":" + q(last) + ",\"from\":{\"format\":\"meaning-synprog\",\"version\":" + std::to_string(c.version) + ",\"profile\":" + q(syn::profile_name(c.profile)) +
             ",\"digest\":\"" + mm::hex16(syn::program_digest(wire)) + "\",\"bytes\":" + std::to_string(wire.size()) + ",\"commits\":" + std::to_string(c.segs.size()) + "}}");
}
// A program checked against the branch, nothing changed: how many of its segments are the branch's first ones, and its passes
// in Classical and QPU Space compared (Parity).
std::string syn_verify(const std::string& data) {
  std::string wire, why, have, commit;
  syn::Container c;
  if (!syn::read_any(data, wire, why) || !syn::unframe(wire, c, why, false, false)) return "{\"error\":" + jquote(why) + "}";
  if (!program_at("", have, commit)) return "{\"error\":" + jquote(g_err) + "}";
  syn::Container b;
  if (!have.empty() && !syn::unframe(have, b, why, false, false)) return "{\"error\":" + jquote(why) + "}";
  size_t shared = 0;
  const bool same_header = !have.empty() && wire.compare(0, 12, have, 0, 12) == 0;
  while (same_header && shared < c.segs.size() && shared < b.segs.size() && c.segs[shared].digest == b.segs[shared].digest && c.segs[shared].bytes == b.segs[shared].bytes) shared++;
  const std::string run = syn::run_json("parity", wire, syn::Caps());
  const bool parity = run.size() > 13 && run.compare(run.size() - 13, 13, "\"match\":true}") == 0;
  const bool ok = shared == c.segs.size() && parity;
  return "{\"profile\":" + q(syn::profile_name(c.profile)) + ",\"segments\":" + std::to_string(c.segs.size()) + ",\"branch_segments\":" + std::to_string(b.segs.size()) +
         ",\"shared\":" + std::to_string(shared) + ",\"is_branch\":" + (shared == c.segs.size() && shared == b.segs.size() ? "true" : "false") +
         ",\"parity\":" + (parity ? "true" : "false") + ",\"ok\":" + (ok ? "true" : "false") + "}";
}
}  // namespace

extern "C" {
// Import: store_import_begin, the program's bytes through store_put_chunk, then store_import_end (syn_import). Returns
// {"imported","unchanged","segments","commit","from"}, or NULL on error.
int store_import_begin() {
  if (!g_repo) { g_err = "store not open"; return -1; }
  g_put_buf.clear(); g_importing = true; g_putting = false;
  return 0;
}
const char* store_import_end() {
  if (!g_importing) { g_err = "import not started"; return nullptr; }
  g_importing = false;
  const std::string data = std::move(g_put_buf);
  g_put_buf.clear();
  if (!is_synprog(data)) { g_err = "not a synaptic program (the store keeps only its program: a 1.x snapshot carries text; migrate a 1.x store instead)"; return nullptr; }
  return syn_import(data);
}

// The current branch's program (src/synaptic.cpp): a JSON envelope {"format":"meaning-synprog", ..., "telemetry", "program":
// base64 of the .synprog bytes}, read from git as it is (nothing is compiled), or NULL on error. spec (JSON, every field
// optional): at (a version or commit the branch reaches; its head when absent); profile, if given, synaptic-compact.
const char* store_synprog_export(const char* spec) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  const std::string text = spec && *spec ? spec : "{}";
  Parser ps(text);
  const J j = ps.all();
  if (!ps.ok || j.t != 'o') { g_err = "store_synprog_export takes a JSON object"; return nullptr; }
  if (j.at("profile").t == 's' && j.at("profile").s != "synaptic-compact") { g_err = "the store holds its program as synaptic-compact: it has no text to export another profile from"; return nullptr; }
  for (const char* k : {"single_witness", "frames", "derived", "tables", "deflate", "compare"})
    if (j.at(k).t != 'n' && j.at(k).t != 0) { g_err = std::string(k) + ": the store's program is exported as it is stored (compiled in full); it has no text to compile another from"; return nullptr; }
  std::string wire, commit, why;
  if (!program_at(j.at("at").s, wire, commit)) return nullptr;
  if (wire.empty()) { g_err = "the branch has no program yet: put a source first"; return nullptr; }
  syn::Shape sh;
  if (!syn::shape_of(wire, sh, why)) { g_err = why; return nullptr; }
  const std::string tel = syn::telemetry(wire, sh, nullptr), env = syn::envelope(wire, tel, sh.c.profile);
  git_oid id;
  const std::string version = git_oid_fromstr(&id, commit.c_str()) == 0 ? version_at(&id) : "";
  return ret(env.substr(0, env.size() - 1) + ",\"head\":" + q(version) + ",\"git\":" + q(commit) + "}");
}
// Reads the bytes fed since store_import_begin as a synaptic program without storing anything: op "inspect", "run:<mode>"
// (classical | qpu | parity | all), "verify" (against the branch: its segments the branch's first, and parity) or "load"
// (the reasoner's resident synaptic program, for synprog.reason, synprog.query, synprog.cite and synprog.fork). Returns
// the JSON, or NULL with the reason.
const char* store_synprog_read(const char* op) {
  if (!g_importing) { g_err = "no program fed (store_import_begin, then store_put_chunk)"; return nullptr; }
  g_importing = false;
  const std::string data = std::move(g_put_buf), o = op ? op : "";
  g_put_buf.clear();
  std::string r;
  if (o == "inspect") r = syn::inspect_json(data, 64);
  else if (o.compare(0, 4, "run:") == 0) r = syn::run_json(o.substr(4), data, syn::Caps());
  else if (o == "verify") r = syn_verify(data);
  else if (o == "load") r = synprog_op("synprog.load", data);
  else { g_err = "unknown synaptic program op " + o; return nullptr; }
  if (r.compare(0, 9, "{\"error\":") == 0) { Parser p(r); const J j = p.all(); g_err = j.at("error").s; return nullptr; }
  return ret(r);
}

// Compiles the current branch's 1.x history (its first-parent versions, with their sources and records) into a program: one
// commit per 1.x commit on top of the branch, each holding only the program so far, with that commit's time and its id as the
// version's. Returns {"versions","commits","head","bytes","from"}, or NULL (a branch that is not 1.x, an empty one).
const char* store_migrate() {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  git_commit* head = nullptr; git_tree* tree = nullptr;
  Layout L;
  const int rc = branch_at(&head, &tree, L, true);
  if (rc < 0) return nullptr;
  if (rc > 0) { g_err = "the branch has no commits"; return nullptr; }
  if (!L.v1) { git_tree_free(tree); git_commit_free(head); g_err = L.has ? "the branch is a program already" : "the branch has no 1.x sources"; return nullptr; }
  const std::string from = hexof(git_commit_id(head));
  RefGuard guard;
  syn::Grower g;
  g.begin(store_opt());
  Layout out;
  size_t versions = 0, commits = 0;
  bool ok = true;
  git_commit* parent = head;
  git_commit_dup(&parent, head);
  const bool read = v1::each(head, tree, [&](std::vector<mm::Version>& vs) {
    std::string id = vs.front().commit;
    const long long time = vs.front().time > 0 ? vs.front().time : now_time();
    if (id.empty()) id = version_id(g.last_commit, time, vs.front().ref, vs.front().has_source ? cap::sha1_hex(vs.front().source) : std::string(40, '0'));
    for (auto& v : vs) { v.commit = id; v.time = time; }
    std::vector<const mm::Version*> grp;
    for (auto& v : vs) grp.push_back(&v);
    const size_t before = g.wire.size();
    { mm::Classical classical; g.add(grp, true); }
    versions += vs.size();
    const std::string c = commit_program(cur_ref(), {parent}, out, g.wire.substr(0, 12), {g.wire.substr(before)},
                                         version_message(vs.size(), vs.front().ref, vs.back().ref, g.sha1_of[vs.front().ref], id), time);
    git_oid nid;
    git_tree* nt = nullptr;
    git_commit* nc = nullptr;
    if (c.empty() || git_oid_fromstr(&nid, c.c_str()) < 0 || git_commit_lookup(&nc, g_repo, &nid) < 0 || git_commit_tree(&nt, nc) < 0 || !layout_of(nt, out)) {
      git_commit_free(nc); git_tree_free(nt);
      ok = false;
      return false;
    }
    git_tree_free(nt);
    git_commit_free(parent);
    parent = nc;
    commits++;
    vs.clear();
    release_memory();
    return true;
  });
  git_commit_free(parent);
  git_tree_free(tree); git_commit_free(head);
  if (!read || !ok) { if (g_err.empty()) g_err = "the 1.x history could not be read"; guard.restore(); return nullptr; }
  g_tip.valid = false;
  return ret("{\"versions\":" + std::to_string(versions) + ",\"commits\":" + std::to_string(commits) + ",\"head\":" + q(g.last_commit) + ",\"bytes\":" + std::to_string(g.wire.size()) +
             ",\"from\":" + q(from) + "}");
}
}  // extern "C"
