// Git-repo store for meaning 2.0 on libgit2, compiled to WebAssembly together with the analyzer (see build.sh). A branch holds
// one synaptic program and nothing else (docs/2.0.md): a commit's tree is synprog/header and one blob per segment,
// synprog/<seq>.seg, the program being the header followed by the segments in order; a format 5 segment's statement tables
// are the blob next to it, synprog/<seq>.tab, read only by what needs them. Each commit adds one segment and shares every
// earlier blob. Text given to put or ingest is analysed in memory, compiled into the commit's segment (format 5, or 4 in a
// shard begun in it; synaptic-compact, compiled in full: its fused hot paths and kernels written, not left to be rebuilt) and
// dropped: no source text and no record is stored. A read loads the compiled program and runs it; nothing is compiled again
// to read it.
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
#include <cerrno>
#include <climits>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "meaning.cpp"

#include <fcntl.h>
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

// ---- the branch's shards and directory in git ----
// A branch's knowledge is a set of shards, each a program of its own (format 5 or 4, synaptic-compact: its own pool, circuits
// and segments), and a directory (src/synaptic.cpp, dir_*): a key index whose runs say, per commit, which sources it stored, with
// their SHA-1, shard and bytes. A write compiles only into the shards its sources go to: a new version of a source into its
// source's shard, a new source into the open shard (the newest, until the sources it took reach the shard budget; then a new
// one). A read loads only the shards it needs. Shard 0 is synprog/ itself, so a store of one shard is laid out as before;
// shard k is synprog/s000k/; the directory is synprog/index/.
namespace {
constexpr const char* kProgDir = "synprog";
constexpr const char* kIndexDir = "index";
// The shard budget: the bytes of sources a shard takes before the next new source opens another. A grower holds about 70
// bytes per byte of source it has compiled, so this bounds the memory of a write at any store size; small shards also let an
// entity question read only the shards that name its entity (the key index).
constexpr uint64_t kShardBytes = (uint64_t)1 << 20;
uint64_t g_shard_bytes = kShardBytes;
std::string seg_name(size_t k) { char b[32]; snprintf(b, sizeof b, "%08zu.seg", k); return b; }
std::string tab_name(size_t k) { char b[32]; snprintf(b, sizeof b, "%08zu.tab", k); return b; }  // format 5: its tables frame
std::string shard_name(size_t k) { char b[32]; snprintf(b, sizeof b, "s%04zu", k); return b; }
bool seg_number(const char* n, size_t& k, const char* ext = ".seg") {  // "00000003.seg" -> 3
  if (strlen(n) != 12 || strcmp(n + 8, ext) != 0) return false;
  k = 0;
  for (int i = 0; i < 8; i++) { if (n[i] < '0' || n[i] > '9') return false; k = k * 10 + (size_t)(n[i] - '0'); }
  return k > 0;
}
bool shard_number(const char* n, size_t& k) {  // "s0003" -> 3
  if (n[0] != 's' || strlen(n) < 5) return false;
  k = 0;
  for (const char* p = n + 1; *p; p++) { if (*p < '0' || *p > '9') return false; k = k * 10 + (size_t)(*p - '0'); }
  return k > 0;
}

// Fan-out. A listing of numbered entries (a program's segments with their tables frames, the shards in synprog/) keeps
// entries 1-15 in its own tree and every other in a level tree: entry k of j+1 hex digits (j >= 1) is in
// <tag>.<j>/<digit j>/.../<digit 1>/ (segment 0x1a3 = 419: seg.2/1/a/00000419.seg), so no tree holds more than 16 of a
// listing's entries and a commit rewrites only the j+1 level trees on its new entries' paths: a few small trees, whatever
// the count. (A flat listing grew by an entry each commit and was written whole each time: its bytes grew as the square of
// the commits.) The level trees' ids are kept by path as read (Fan), so a commit builds only those on its own paths. A
// flat listing, as a store written before reads, is laid out in levels by its next commit.
using Fan = std::map<std::string, git_oid>;
constexpr const char* kSegTag = "seg";
constexpr const char* kShardTag = "shard";
constexpr size_t kFanLevels = sizeof(size_t) * 2;  // hex digits of a size_t
const char* const kHex = "0123456789abcdef";
size_t fan_level(size_t k) { size_t j = 0; while (j + 1 < kFanLevels && k >> (4 * (j + 1))) j++; return j; }  // hex digits less one
std::string fan_dir(const char* tag, size_t j) { return std::string(tag) + "." + std::to_string(j); }
// The path of level j's tree p: p is its entries' top t digits (t = 0: the level tree itself).
std::string fan_path(const char* tag, size_t j, size_t p, size_t t) {
  std::string s = fan_dir(tag, j);
  for (size_t i = t; i-- > 0;) { s += '/'; s += kHex[(p >> (4 * i)) & 15]; }
  return s;
}
bool fan_level_of(const char* n, const char* tag, size_t& j) {  // "seg.3" -> 3
  const size_t l = strlen(tag);
  if (strncmp(n, tag, l) != 0 || n[l] != '.' || !n[l + 1]) return false;
  j = 0;
  for (const char* p = n + l + 1; *p; p++) { if (*p < '0' || *p > '9' || j > kFanLevels) return false; j = j * 10 + (size_t)(*p - '0'); }
  return j >= 1 && j < kFanLevels;
}
// The level trees a new entry k is in, by path, into `dirty`.
void fan_dirty(const char* tag, size_t k, std::set<std::string>& dirty) {
  const size_t j = fan_level(k);
  for (size_t t = 0; j && t <= j; t++) dirty.insert(fan_path(tag, j, k >> (4 * (j + 1 - t)), t));
}
// Reads level tree `id` (level j's tree p of t digits), keeping its id and its subtrees' in `fan` and giving each entry its
// leaves hold to `leaf` with the numbers it may have there.
bool fan_read(const git_oid& id, const char* tag, size_t j, size_t p, size_t t, Fan& fan, const std::string& what,
              const std::function<bool(const git_tree_entry*, size_t, size_t)>& leaf) {
  git_tree* tr = nullptr;
  if (git_tree_lookup(&tr, g_repo, &id) < 0) return fail("synprog") == 0;
  fan[fan_path(tag, j, p, t)] = id;
  bool ok = true;
  for (size_t i = 0; ok && i < git_tree_entrycount(tr); i++) {
    const git_tree_entry* e = git_tree_entry_byindex(tr, i);
    if (t == j) { ok = leaf(e, p << 4, p << 4 | 15); continue; }
    const char* n = git_tree_entry_name(e);
    const char* c = n[0] && !n[1] ? strchr(kHex, n[0]) : nullptr;
    const size_t d = c ? (size_t)(c - kHex) : 0;
    if (!c || git_tree_entry_type(e) != GIT_OBJECT_TREE || (t == 0 && d == 0)) {
      g_err = what + fan_path(tag, j, p, t) + "/ holds " + n + ", not a level tree";
      ok = false;
      break;
    }
    ok = fan_read(*git_tree_entry_id(e), tag, j, p << 4 | d, t + 1, fan, what, leaf);
  }
  git_tree_free(tr);
  return ok;
}
// Lays out entries 1..n of listing `tag` in pb: 1-15 there, the rest in level trees (each(k, tb) inserts entry k's tree
// entries into tb). A level tree on a path in `dirty`, or not in fan, is built and kept in fan; any other is fan's.
bool fan_write(git_treebuilder* pb, const char* tag, size_t n, const std::set<std::string>& dirty, Fan& fan,
               const std::function<bool(size_t, git_treebuilder*)>& each) {
  for (size_t k = 1; k <= n && k < 16; k++) if (!each(k, pb)) return false;
  std::function<bool(size_t, size_t, size_t, git_oid&)> build = [&](size_t j, size_t p, size_t t, git_oid& out) {
    const std::string path = fan_path(tag, j, p, t);
    auto it = fan.find(path);
    if (it != fan.end() && !dirty.count(path)) { out = it->second; return true; }
    git_treebuilder* tb = nullptr;
    if (git_treebuilder_new(&tb, g_repo, nullptr) < 0) return fail("treebuilder") == 0;
    bool ok = true;
    if (t == j) for (size_t d = 0; ok && d < 16; d++) { const size_t k = p << 4 | d; if (k <= n) ok = each(k, tb); }
    else
      for (size_t d = t ? 0 : 1; ok && d < 16; d++) {
        const size_t q = p << 4 | d;  // a tree of t+1 digits: its first entry is q, then j-t zero digits
        if ((q << (4 * (j - t))) > n) break;
        git_oid sub;
        const char nm[2] = {kHex[d], 0};
        ok = build(j, q, t + 1, sub) && git_treebuilder_insert(nullptr, tb, nm, &sub, GIT_FILEMODE_TREE) == 0;
      }
    ok = ok && git_treebuilder_write(&out, tb) == 0;
    git_treebuilder_free(tb);
    if (ok) fan[path] = out;
    else if (g_err.empty()) fail("tree");
    return ok;
  };
  for (size_t j = 1; j < kFanLevels && ((size_t)1 << (4 * j)) <= n; j++) {
    git_oid id;
    if (!build(j, 0, 0, id)) return false;
    if (git_treebuilder_insert(nullptr, pb, fan_dir(tag, j).c_str(), &id, GIT_FILEMODE_TREE) < 0) return fail("tree") == 0;
  }
  return true;
}

// One program's blobs: its header and segments (numbered from 1), and the subtree that holds them (a shard past 0, the
// directory). Format 5: each segment's tables frame is a blob of its own (NNNNNNNN.tab, by its segment's), read only by what
// needs the statement tables (growing, the reasoner's knowledge, registers, citations, merges); loading and running the
// program reads the segments alone. tabs[k] is segment k+1's (zero: it has none, as a format 4 segment). fan: its segments'
// level trees.
struct Blobs {
  bool has = false;
  git_oid header{};
  std::vector<git_oid> segs, tabs;
  git_oid tree{};
  Fan fan;
  bool tab(size_t k) const { return k < tabs.size() && !git_oid_is_zero(&tabs[k]); }
};
// The program in a commit's tree. A tree without synprog/ has none: an empty branch, or a 1.x branch (v1: its records are
// there; store_migrate reads it).
struct Layout {
  bool has = false, v1 = false;
  std::vector<Blobs> shards;  // shard 0 first
  Blobs index;                // the directory (none in a store written before it: derived from shard 0, see dir_of)
  Fan shard_fan;              // the shards' level trees
  git_oid prog{};             // synprog/'s tree
};
// A tree's header and numbered segments (in it, or in its level trees); `other` is given every other entry (false: refused).
bool blobs_of(const git_tree* t, Blobs& b, const std::string& what, const std::function<bool(const git_tree_entry*)>& other) {
  b.has = false;
  b.segs.clear();
  b.tabs.clear();
  b.fan.clear();
  std::map<size_t, git_oid> segs, tabs;
  bool header = false;
  auto seg = [&](const git_tree_entry* e, size_t lo, size_t hi) {  // a segment or its tables, numbered lo to hi
    const char* n = git_tree_entry_name(e);
    size_t k = 0;
    const bool blob = git_tree_entry_type(e) == GIT_OBJECT_BLOB, s = blob && seg_number(n, k), tb = !s && blob && seg_number(n, k, ".tab");
    if ((!s && !tb) || k < lo || k > hi) { g_err = what + " holds " + n + " where its segments are"; return false; }
    if (!(s ? segs : tabs).emplace(k, *git_tree_entry_id(e)).second) { g_err = what + " holds " + n + " twice"; return false; }
    return true;
  };
  for (size_t i = 0; i < git_tree_entrycount(t); i++) {
    const git_tree_entry* e = git_tree_entry_byindex(t, i);
    const char* n = git_tree_entry_name(e);
    size_t k = 0, j = 0;
    const bool blob = git_tree_entry_type(e) == GIT_OBJECT_BLOB;
    if (blob && strcmp(n, "header") == 0) { b.header = *git_tree_entry_id(e); header = true; }
    else if (blob && (seg_number(n, k) || seg_number(n, k, ".tab"))) { if (!seg(e, 1, SIZE_MAX)) return false; }
    else if (!blob && git_tree_entry_type(e) == GIT_OBJECT_TREE && fan_level_of(n, kSegTag, j)) {
      if (!fan_read(*git_tree_entry_id(e), kSegTag, j, 0, 0, b.fan, what, seg)) return false;
    } else if (!other(e)) return false;
  }
  if (!header) { g_err = what + " has no header"; return false; }
  size_t k = 1;
  for (auto& kv : segs) {
    if (kv.first != k++) { g_err = what + " holds files other than its header and segments numbered from 1"; return false; }
    b.segs.push_back(kv.second);
  }
  b.tabs.assign(b.segs.size(), git_oid{});
  for (auto& kv : tabs) {
    if (kv.first > b.segs.size()) { g_err = what + " holds " + tab_name(kv.first) + ", the tables of a segment it does not have"; return false; }
    b.tabs[kv.first - 1] = kv.second;
  }
  b.has = true;
  return true;
}
// The layout last read or committed, by synprog/'s tree: a store of many shards reads its layout once, not on every call.
struct LayoutMemo { bool has = false; git_oid prog{}; Layout L; };
LayoutMemo g_layout_memo;
void layout_remember(const Layout& L) {
  if (!L.has) return;
  g_layout_memo.has = true;
  g_layout_memo.prog = L.prog;
  g_layout_memo.L = L;
}
bool layout_of(const git_tree* root, Layout& L) {
  L = Layout();
  if (!root) return true;
  const git_tree_entry* e = git_tree_entry_byname(root, kProgDir);
  if (!e) {
    for (size_t i = 0; i < git_tree_entrycount(root) && !L.v1; i++) L.v1 = ends_with(git_tree_entry_name(git_tree_entry_byindex(root, i)), ".json");
    return true;
  }
  if (git_tree_entry_type(e) != GIT_OBJECT_TREE) { g_err = "synprog is not a directory"; return false; }
  if (g_layout_memo.has && git_oid_equal(&g_layout_memo.prog, git_tree_entry_id(e))) { L = g_layout_memo.L; return true; }
  git_tree* t = nullptr;
  if (git_tree_lookup(&t, g_repo, git_tree_entry_id(e)) < 0) return fail("synprog") == 0;
  L.prog = *git_tree_entry_id(e);
  std::map<size_t, git_oid> subs;  // shard k >= 1 -> its tree
  bool has_index = false;
  git_oid index_tree{};
  auto shard = [&](const git_tree_entry* x, size_t lo, size_t hi) {  // a shard's tree, numbered lo to hi
    size_t k = 0;
    const char* n = git_tree_entry_name(x);
    if (git_tree_entry_type(x) != GIT_OBJECT_TREE || !shard_number(n, k) || k < lo || k > hi) { g_err = std::string("synprog/ holds ") + n + " where its shards are"; return false; }
    if (!subs.emplace(k, *git_tree_entry_id(x)).second) { g_err = "synprog/ holds shard " + std::to_string(k) + " twice"; return false; }
    return true;
  };
  L.shards.resize(1);
  bool ok = blobs_of(t, L.shards[0], "synprog/", [&](const git_tree_entry* x) {
    size_t k = 0, j = 0;
    const char* n = git_tree_entry_name(x);
    const bool tree = git_tree_entry_type(x) == GIT_OBJECT_TREE;
    if (tree && strcmp(n, kIndexDir) == 0) { index_tree = *git_tree_entry_id(x); has_index = true; return true; }
    if (tree && shard_number(n, k)) return shard(x, 1, SIZE_MAX);
    if (tree && fan_level_of(n, kShardTag, j)) return fan_read(*git_tree_entry_id(x), kShardTag, j, 0, 0, L.shard_fan, "synprog/", shard);
    g_err = "synprog/ holds files other than its header and segments numbered from 1, its shards and its directory";
    return false;
  });
  git_tree_free(t);
  auto sub = [&](const git_oid& id, Blobs& b, const std::string& what) {
    git_tree* s = nullptr;
    if (git_tree_lookup(&s, g_repo, &id) < 0) return fail("synprog") == 0;
    const bool r = blobs_of(s, b, what, [&](const git_tree_entry*) { g_err = what + " holds files other than its header and segments numbered from 1"; return false; });
    git_tree_free(s);
    b.tree = id;
    return r;
  };
  for (auto& kv : subs) {
    if (!ok) break;
    if (kv.first != L.shards.size()) { g_err = "synprog/ has shards not numbered from 1"; ok = false; break; }
    L.shards.emplace_back();
    ok = sub(kv.second, L.shards.back(), "synprog/" + shard_name(kv.first) + "/");
  }
  if (ok && has_index) ok = sub(index_tree, L.index, "synprog/index/");
  L.has = ok;
  if (ok) layout_remember(L);
  return ok;
}
// A program: its header and its first `upto` segments (all of them by default), each followed by its tables frame (format
// 5) unless `tables` is false: then the program is its circuits, which load, run, reason, answer and cite alike.
bool read_program(const Blobs& b, std::string& wire, size_t upto = (size_t)-1, bool tables = true) {
  wire.clear();
  if (!b.has) return true;
  std::string s;
  if (!read_blob(&b.header, wire)) return false;
  for (size_t k = 0; k < b.segs.size() && k < upto; k++) {
    if (!read_blob(&b.segs[k], s)) return false;
    wire += s;
    if (tables && b.tab(k)) { if (!read_blob(&b.tabs[k], s)) return false; wire += s; }
  }
  return true;
}
// Format 5: a segment's bytes as the grower wrote them, its frame then its tables frame (seg: they end at `send`); a format
// 4 one is its frame alone. A commit adds one segment to a shard.
bool seg_parts(const std::string& header, const std::string& seg, size_t& send) {
  send = seg.size();
  if (header.size() < 12 || (uint8_t)header[4] < 5) return true;
  size_t tend = 0;
  std::string why;
  if (!syn::frame_ends(seg, 0, (uint8_t)header[4], send, tend, why)) { g_err = why; return false; }
  if (tend != seg.size()) { g_err = "a commit adds one segment to a shard (" + std::to_string(seg.size() - tend) + " bytes follow its first)"; return false; }
  return true;
}
// How the store writes programs: synaptic-compact, the current format (a shard begun in an earlier one grows in it), compiled in full
// (derived: materialize: the fused hot paths and kernels are written, so loading the program rebuilds nothing), no branch
// name (branches that share history share their segments).
syn::Opt store_opt() {
  const std::string spec = "{\"profile\":\"synaptic-compact\",\"derived\":\"materialize\"}";
  Parser p(spec);
  syn::Opt o = syn::options_of(p.all());
  o.branch.clear();
  return o;
}
// A shard's registers, loaded from its compiled program (each segment's sources part decoded once; nothing rebuilt or
// replayed): what get, list, log, reasonLoad, citations and what-if read.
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
std::string ref_of(const mm::Ins& h) { return mm::unlex(h.s[0]); }

// The directory as read, and where the branch's next sources go.
struct Dir {
  std::string wire;                // its bytes (empty: none yet)
  uint64_t tail = 0;               // the chain digest of its last run (0: not known yet; read from wire when needed)
  std::vector<syn::DirRun> runs;   // its runs, in commit order
  std::vector<syn::DirRun> unwritten;  // runs derived from shard 0 (a store written before its directory): written with the next commit
  struct At { uint32_t shard = 0; std::string sha1; };
  std::unordered_map<std::string, At> latest;   // each source's latest version: its shard and SHA-1
  std::vector<uint64_t> fill;                   // the bytes of sources each shard has taken (every version)
  std::unordered_map<std::string, size_t> pos;  // each version's run
  size_t shards = 0;                            // the branch's shards (those the next commit opens included)
  uint64_t budget = g_shard_bytes;
  // The chain (DirBlock in src/synaptic.cpp): whether the last run is a block of it, each run's link, and each shard as the
  // chain last recorded it (its segments and chain digest).
  bool chained = false;
  std::vector<std::string> links;
  std::map<size_t, syn::DirShard> vouched;
  void learn(const syn::DirRun& r) {
    pos[r.version] = runs.size();
    for (auto& e : r.entries) stored(e.ref, e.shard, e.sha1, e.bytes);
    if (r.block.has) { chained = true; for (auto& s : r.block.shards) vouched[s.shard] = s; }
    if (!r.link.empty()) links.push_back(r.link);
    runs.push_back(r);
  }
  void stored(const std::string& ref, size_t shard, const std::string& sha1, uint64_t bytes) {
    latest[ref] = {(uint32_t)shard, sha1};
    if (fill.size() <= shard) fill.resize(shard + 1, 0);
    fill[shard] += bytes;
    shards = std::max(shards, shard + 1);
  }
  uint64_t fill_of(size_t k) const { return k < fill.size() ? fill[k] : 0; }
  // The shard a source goes to: its source's, else the open shard while it is under the budget, else a new one.
  size_t route(const std::string& ref) const {
    auto it = latest.find(ref);
    if (it != latest.end()) return it->second.shard;
    if (shards == 0) return 0;
    return fill_of(shards - 1) < budget ? shards - 1 : shards;
  }
  const At* find(const std::string& ref) const { auto it = latest.find(ref); return it == latest.end() ? nullptr : &it->second; }
};
bool dir_of(const Layout& L, Dir& d) {
  d = Dir();
  if (!L.has) return true;
  std::string why;
  if (L.index.has) {
    std::vector<syn::DirRun> runs;
    if (!read_program(L.index, d.wire)) return false;
    if (!syn::dir_read(d.wire, runs, why)) { g_err = why; return false; }
    for (auto& r : runs) d.learn(r);
  } else {
    // A store written before its directory (one shard): its runs from shard 0's registers, by version in history order.
    std::string wire;
    syn::State st;
    if (!read_program(L.shards[0], wire) || !sources_of(wire, st)) return false;
    each_register(st, [&](const std::string&, const syn::Item& it) {
      const mm::Ins& h = it.ops[0];
      if (d.unwritten.empty() || d.unwritten.back().version != h.s[1]) { d.unwritten.emplace_back(); d.unwritten.back().version = h.s[1]; }
      d.unwritten.back().entries.push_back({ref_of(h), h.s[3], 0, (uint64_t)h.n[6]});
    });
    for (auto& r : d.unwritten) d.learn(r);
  }
  d.shards = std::max(d.shards, L.shards.size());
  return true;
}
// The directory last read, by its tree: reading it reads a blob per commit, so a load, a question and a listing of a store
// of many commits share one read while the branch stays at the same commit. Null on error (g_err).
struct DirMemo { std::string tree; std::shared_ptr<const Dir> d; };
DirMemo g_dir_memo;
std::shared_ptr<const Dir> dir_shared(const Layout& L) {
  const std::string tree = L.index.has ? hexof(&L.index.tree) : "";
  if (!tree.empty() && g_dir_memo.d && g_dir_memo.tree == tree) return g_dir_memo.d;
  auto d = std::make_shared<Dir>();
  if (!dir_of(L, *d)) return nullptr;
  if (!tree.empty()) { g_dir_memo.d.reset(); g_dir_memo.tree = tree; g_dir_memo.d = d; }
  return d;
}

// ---- the chain ----
// The writer's Ed25519 key (each run it writes is signed; empty: unsigned) and the public keys trusted to sign runs and
// native images (raw 32 bytes each). Both outlive store_close: they are the caller's, not the repository's.
std::string g_sign_seed, g_sign_pub;
std::set<std::string> g_trust;
// A shard's chain digest: SHA-256 over its header's SHA-256, then each segment's in turn (format 5: its frame's, which names
// its tables frame by SHA-256).
std::string shard_start(const std::string& header) { return crypto::sha256("meaning shard\n" + crypto::sha256(header)); }
std::string shard_next(const std::string& d, const std::string& seg) { return crypto::sha256(d + crypto::sha256(seg)); }
// The chain digest of a shard's header and first n segments as git holds them (their SHA-256s taken in parallel); with
// `wire`, the program they make too (with its tables frames unless `tables` is false).
bool shard_digest(const Blobs& b, size_t n, std::string& out, std::string* wire = nullptr, bool tables = true) {
  std::vector<std::string> blobs(n + 1), h(n + 1), tabs(wire && tables ? n : 0);
  if (!read_blob(&b.header, blobs[0])) return false;
  for (size_t k = 0; k < n; k++) if (!read_blob(&b.segs[k], blobs[k + 1])) return false;
  for (size_t k = 0; k < tabs.size(); k++) if (b.tab(k) && !read_blob(&b.tabs[k], tabs[k])) return false;
  actor::parallel_for(n + 1, 1, [&](size_t a, size_t e) { for (size_t i = a; i < e; i++) h[i] = crypto::sha256(blobs[i]); });
  out = crypto::sha256("meaning shard\n" + h[0]);
  for (size_t k = 1; k <= n; k++) out = crypto::sha256(out + h[k]);
  if (wire) {
    size_t total = 0;
    for (auto& x : blobs) total += x.size();
    for (auto& x : tabs) total += x.size();
    wire->clear();
    wire->reserve(total);
    for (size_t i = 0; i <= n; i++) {
      *wire += blobs[i];
      std::string().swap(blobs[i]);
      if (i && i - 1 < tabs.size()) { *wire += tabs[i - 1]; std::string().swap(tabs[i - 1]); }
    }
  }
  return true;
}
// What the chain records for each shard of a layout: its directory's, cached by the directory's tree (unchained: a branch
// whose directory began before the chain, or has none).
struct Vouch { std::string tree; bool chained = false; std::map<size_t, syn::DirShard> shards; };
Vouch g_vouch;
std::set<std::string> g_vouched_ok;  // shards (their blobs and the digest recorded) already checked in this process
bool vouch_of(const Layout& L, const Vouch*& out) {
  static const Vouch none;
  out = &none;
  if (!L.index.has) return true;
  const std::string tree = hexof(&L.index.tree);
  if (g_vouch.tree != tree) {
    Dir d;
    if (!dir_of(L, d)) return false;
    g_vouch = Vouch();
    g_vouch.tree = tree;
    g_vouch.chained = d.chained;
    g_vouch.shards = d.vouched;
  }
  out = &g_vouch;
  return true;
}
// A shard's program, checked against the directory's chain when the branch has one: its blobs must give the chain digest
// the chain last recorded for it, with as many segments. A shard that was changed, or holds a segment the chain does not
// vouch for, is refused before anything reads it.
// With `digest`, the shard's chain digest too (as the chain records it; unchained: taken from its blobs). Without `tables`,
// the program is its circuits (format 5: its tables blobs are not read).
bool read_shard(const Layout& L, size_t k, std::string& wire, std::string* digest = nullptr, bool tables = true) {
  wire.clear();
  if (digest) digest->clear();
  if (k >= L.shards.size() || !L.shards[k].has) return true;
  const Blobs& b = L.shards[k];
  const Vouch* v = nullptr;
  if (!vouch_of(L, v)) return false;
  if (!v->chained) return digest ? shard_digest(b, b.segs.size(), *digest, &wire, tables) : read_program(b, wire, (size_t)-1, tables);
  const std::string name = k ? "shard " + std::to_string(k) : "shard 0";
  auto it = v->shards.find(k);
  if (it == v->shards.end()) { g_err = name + " is not in the directory's chain (the branch was changed)"; return false; }
  std::string key = hexof(&b.header);
  for (auto& o : b.segs) key += hexof(&o);
  key = rec::sha1_hex(key) + crypto::hex(it->second.digest);
  if (digest) *digest = it->second.digest;
  if (g_vouched_ok.count(key)) return read_program(b, wire, (size_t)-1, tables);
  if (it->second.segs != b.segs.size()) {
    g_err = name + " has " + std::to_string(b.segs.size()) + " segments, the directory's chain vouches for " + std::to_string(it->second.segs) + " (the branch was changed)";
    return false;
  }
  std::string dg;
  if (!shard_digest(b, b.segs.size(), dg, &wire, tables)) return false;
  if (dg != it->second.digest) { wire.clear(); if (digest) digest->clear(); g_err = name + " does not match the directory's chain: its program was changed"; return false; }
  g_vouched_ok.insert(key);
  return true;
}

// A version's id: fixed before its segment is compiled, from the version before it, its time and its first source.
std::string version_id(const std::string& prev, long long time, const std::string& ref, const std::string& sha1) {
  return rec::sha1_hex("meaning version\n" + prev + "\n" + std::to_string(time) + "\n" + ref + "\n" + sha1);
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
  if (c) git_commit_dup(&cur, const_cast<git_commit*>(c));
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

// What a commit adds to a shard: its segments (and its header, used when the shard is new).
struct ShardAdd { size_t shard = 0; std::string header; std::vector<std::string> segs; };
// Commits a tree that holds only the program: L's shards with the segments `adds` appends (a shard past L's is new), and the
// directory with `run` appended (and, first, the runs it derived and has not written), at `time` on `ref`, with `parents`
// (the first is the ref's tip). Shards nothing is added to keep their trees, and every listing keeps the level trees off
// its new entries' paths (fan-out, above), so a commit writes a few small trees whatever the store's size. Returns the
// commit's id, or "" (g_err); d's bytes are then the directory as committed (what its runs say, the caller keeps:
// Dir::stored). With `next`, the layout committed is put there (next may be &L: it is then grown in place, not copied).
std::string commit_layout(const std::string& ref, const std::vector<const git_commit*>& parents, const Layout& L, const std::vector<ShardAdd>& adds, Dir& d,
                          const syn::DirRun* run, const std::string& msg, long long time, Layout* next = nullptr) {
  std::vector<git_treebuilder*> builders;
  auto builder = [&]() { git_treebuilder* b = nullptr; if (git_treebuilder_new(&b, g_repo, nullptr) < 0) return (git_treebuilder*)nullptr; builders.push_back(b); return b; };
  git_oid root_id, prog_id, cid;
  git_tree* tree = nullptr;
  git_signature* sig = nullptr;
  std::string out, why;
  size_t shards = L.shards.size();
  for (auto& a : adds) shards = std::max(shards, a.shard + 1);
  // Each added segment's frame end (format 5: its tables frame follows, a blob of its own).
  std::vector<std::vector<size_t>> ends(adds.size());
  bool ok = true;
  for (size_t a = 0; ok && a < adds.size(); a++)
    for (auto& sg : adds[a].segs) { size_t e = 0; ok = seg_parts(adds[a].header, sg, e); ends[a].push_back(e); }
  if (!ok) return "";
  // A program as committed: its header, the blobs of the segments added (written now) and its level trees.
  struct Grown { git_oid header{}; std::vector<git_oid> segs, tabs; Fan fan; git_oid tree{}; };
  // One program's entries into tb: its header, then its segments, what `have` had and then what `add` adds, in levels.
  auto program = [&](git_treebuilder* tb, const Blobs* have, const ShardAdd* add, const std::vector<size_t>* e, Grown& g) {
    const bool had = have && have->has;
    if (had) g.header = have->header;
    else if (!add || add->header.empty()) return false;
    else if (git_blob_create_from_buffer(&g.header, g_repo, add->header.data(), add->header.size()) < 0) return fail("blob") == 0;
    const size_t n = have ? have->segs.size() : 0;
    std::set<std::string> dirty;
    for (size_t k = 0; add && k < add->segs.size(); k++) {
      const std::string& sg = add->segs[k];
      const size_t se = e ? (*e)[k] : sg.size();
      git_oid so, to{};
      if (git_blob_create_from_buffer(&so, g_repo, sg.data(), se) < 0 ||
          (se < sg.size() && git_blob_create_from_buffer(&to, g_repo, sg.data() + se, sg.size() - se) < 0)) return fail("blob") == 0;
      g.segs.push_back(so);
      g.tabs.push_back(to);
      fan_dirty(kSegTag, n + k + 1, dirty);
    }
    if (had) g.fan = have->fan;
    return insert(tb, "header", &g.header) && fan_write(tb, kSegTag, n + g.segs.size(), dirty, g.fan, [&](size_t k, git_treebuilder* b) {
      const git_oid* so = k <= n ? &have->segs[k - 1] : &g.segs[k - n - 1];
      const git_oid* to = k <= n ? (have->tab(k - 1) ? &have->tabs[k - 1] : nullptr) : git_oid_is_zero(&g.tabs[k - n - 1]) ? nullptr : &g.tabs[k - n - 1];
      return insert(b, seg_name(k), so) && (!to || insert(b, tab_name(k), to));
    });
  };
  auto added = [&](size_t k) -> const ShardAdd* { for (auto& a : adds) if (a.shard == k) return &a; return nullptr; };
  auto ends_of = [&](const ShardAdd* a) { return a ? &ends[(size_t)(a - adds.data())] : nullptr; };
  auto frame = [&](const ShardAdd* add, size_t k) {  // an added segment's frame: what the chain takes
    const std::string& sg = add->segs[k];
    const size_t se = ends[(size_t)(add - adds.data())][k];
    return se == sg.size() ? sg : sg.substr(0, se);
  };
  std::vector<size_t> touched;  // the shards the commit adds to, in order
  for (auto& a : adds) touched.push_back(a.shard);
  std::sort(touched.begin(), touched.end());
  touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
  git_treebuilder* prog = builder();
  git_treebuilder* root = builder();
  ok = prog && root;
  if (!ok) fail("treebuilder");
  // Shard 0 is synprog/ itself; each shard added to is written as its subtree; the shards' listing keeps every other's.
  std::map<size_t, Grown> grown;
  if (ok) ok = program(prog, L.shards.empty() ? nullptr : &L.shards[0], added(0), ends_of(added(0)), grown[0]);
  std::set<std::string> sdirty;
  for (size_t k : touched) {
    if (!ok || k == 0) continue;
    git_treebuilder* sub = builder();
    Grown& g = grown[k];
    ok = sub && program(sub, k < L.shards.size() ? &L.shards[k] : nullptr, added(k), ends_of(added(k)), g) && git_treebuilder_write(&g.tree, sub) == 0;
    fan_dirty(kShardTag, k, sdirty);
  }
  Fan sfan = L.shard_fan;
  if (ok && shards > 1)
    ok = fan_write(prog, kShardTag, shards - 1, sdirty, sfan, [&](size_t k, git_treebuilder* b) {
      auto g = grown.find(k);
      const git_oid* id = g != grown.end() ? &g->second.tree : k < L.shards.size() && L.shards[k].has ? &L.shards[k].tree : nullptr;
      if (!id) { g_err = "shard " + std::to_string(k) + " has no program"; return false; }
      return git_treebuilder_insert(nullptr, b, shard_name(k).c_str(), id, GIT_FILEMODE_TREE) == 0 || fail("insert") != 0;
    });
  // The directory: its runs so far, then those not written yet and this commit's, a block of the chain. The block records
  // what each shard the commit adds to holds after it (a genesis: every shard), links to the run before it (a genesis: to
  // every run before it) and is signed with the writer's key when one is given.
  syn::DirRun br;
  std::vector<std::string> more;  // the links of the runs not written yet, then of this commit's run
  if (ok && run) {
    for (auto& r : d.unwritten) more.push_back(crypto::sha256(syn::dir_body(r)));
    br = *run;
    syn::DirBlock& b = br.block;
    b = syn::DirBlock();
    b.has = true;
    b.genesis = !d.chained;
    if (b.genesis) { std::vector<std::string> all = d.links; all.insert(all.end(), more.begin(), more.end()); b.prev = syn::genesis_prev(all); }
    else b.prev = more.empty() ? d.links.back() : more.back();
    auto record = [&](size_t k) {
      const ShardAdd* add = added(k);
      const Blobs* have = k < L.shards.size() && L.shards[k].has ? &L.shards[k] : nullptr;
      syn::DirShard s;
      if (have && !b.genesis) {
        auto it = d.vouched.find(k);
        if (it == d.vouched.end() || it->second.segs != have->segs.size()) {
          g_err = "shard " + std::to_string(k) + " holds segments the directory's chain does not vouch for (the branch was changed)";
          return false;
        }
        s = it->second;
      } else if (have) {
        if (!shard_digest(*have, have->segs.size(), s.digest)) return false;
        s.segs = have->segs.size();
      } else if (add && !add->header.empty()) s.digest = shard_start(add->header);
      else return true;  // no program in it yet
      s.shard = (uint32_t)k;
      if (add) for (size_t j = 0; j < add->segs.size(); j++) { s.digest = shard_next(s.digest, frame(add, j)); s.segs++; }
      b.shards.push_back(std::move(s));
      return true;
    };
    if (b.genesis) for (size_t k = 0; ok && k < shards; k++) ok = record(k);
    else for (size_t k : touched) if (ok) ok = record(k);
    if (ok && !g_sign_seed.empty()) { b.signer = g_sign_pub; b.sig = crypto::ed25519_sign(g_sign_seed, syn::dir_signed(br)); }
  }
  Grown gix;
  bool ixw = false;
  if (ok) {
    std::vector<const syn::DirRun*> runs;
    for (auto& r : d.unwritten) runs.push_back(&r);
    if (run) runs.push_back(&br);
    ShardAdd ix;
    if (!L.index.has) { d.wire.clear(); d.tail = 0; }
    for (auto* r : runs) {
      const size_t before = d.wire.size();
      if (!syn::dir_append(d.wire, *r, d.tail, why)) { g_err = why; ok = false; break; }
      ix.segs.push_back(d.wire.substr(before == 0 ? 12 : before));
    }
    ix.header = d.wire.substr(0, 12);
    if (ok && (L.index.has || !ix.segs.empty())) {
      git_oid sub_id;
      if (ix.segs.empty()) sub_id = L.index.tree;
      else {
        git_treebuilder* sub = builder();
        ok = sub && program(sub, L.index.has ? &L.index : nullptr, &ix, nullptr, gix) && git_treebuilder_write(&sub_id, sub) == 0;
        gix.tree = sub_id;
        ixw = true;
      }
      if (ok && git_treebuilder_insert(nullptr, prog, kIndexDir, &sub_id, GIT_FILEMODE_TREE) < 0) ok = false;
    }
    if (ok) d.unwritten.clear();
  }
  if (ok && (git_treebuilder_write(&prog_id, prog) < 0 || git_treebuilder_insert(nullptr, root, kProgDir, &prog_id, GIT_FILEMODE_TREE) < 0 ||
             git_treebuilder_write(&root_id, root) < 0 || git_tree_lookup(&tree, g_repo, &root_id) < 0)) ok = false;
  if (!ok && g_err.empty()) fail("tree");
  if (ok && git_signature_new(&sig, "meaning", "meaning@localhost", (git_time_t)time, 0) < 0) ok = fail("signature") == 0;
  if (ok && git_commit_create(&cid, g_repo, ref.c_str(), sig, sig, nullptr, msg.c_str(), tree, parents.size(), parents.empty() ? nullptr : const_cast<const git_commit**>(parents.data())) < 0)
    ok = fail("commit") == 0;
  if (ok) out = hexof(&cid);
  if (ok && run) {  // the chain as committed
    d.links.insert(d.links.end(), more.begin(), more.end());
    d.links.push_back(crypto::sha256(syn::dir_body(br)));
    d.chained = true;
    for (auto& s : br.block.shards) d.vouched[s.shard] = s;
  }
  if (ok && next) {  // the layout committed
    if (next != &L) *next = L;
    Layout& N = *next;
    auto grow = [](Blobs& b, Grown& g) {
      b.has = true;
      b.header = g.header;
      b.segs.insert(b.segs.end(), g.segs.begin(), g.segs.end());
      b.tabs.insert(b.tabs.end(), g.tabs.begin(), g.tabs.end());
      b.fan = std::move(g.fan);
      b.tree = g.tree;
    };
    if (N.shards.size() < shards) N.shards.resize(shards);
    for (auto& kv : grown) { git_oid t = N.shards[kv.first].tree; grow(N.shards[kv.first], kv.second); if (kv.first == 0) N.shards[0].tree = t; }
    N.shard_fan = std::move(sfan);
    if (ixw) grow(N.index, gix);
    N.prog = prog_id;
    N.has = true;
    N.v1 = false;
  }
  git_signature_free(sig);
  git_tree_free(tree);
  for (auto* b : builders) git_treebuilder_free(b);
  return out;
}

// The grower of one shard at a branch's head: kept from the last growth while the head is the commit it made and the shard
// is the same (puts one after another compile only their own commit), else loaded from the shard's native image (below) and
// its program, or read from git and grown (its knowledge rebuilt from its statement tables), or begun for a new shard. One
// shard's grower is held at a time, so a write's memory is that shard's, whatever the store's size.
struct Tip {
  bool valid = false;
  bool saved = false;  // its image is stored (it was loaded from one and has not grown since)
  git_oid head{};
  size_t shard = 0;
  syn::Grower g;
};
Tip g_tip;

// ---- native images ----
// Each shard's compiler as the engine lays it out in memory (src/image.cpp: its registers, dictionaries, knowledge, ledgers
// and writer state), kept under a ref of its own beside the branches: refs/meaning/native names one commit without parents
// (replaced at each update: no history) whose tree holds compiler/<key>, the image of a shard's program that some branch's
// head holds, keyed by that program's blobs. A write that resumes a shard loads the image and the program and goes on
// compiling: nothing is replayed. An image that is missing, damaged or from another build is passed over (the program is
// replayed, as without images). Images are derived and build-specific; the branches hold only the .synprog. A clone gets
// them by fetching the ref (git fetch origin 'refs/meaning/*:refs/meaning/*').
const char* kNativeRef = "refs/meaning/native";
bool g_images = true;
size_t g_image_loads = 0;  // compilers loaded from an image (not replayed)
size_t g_kb_image_loads = 0;  // reasonLoads that began from a knowledge image
// The key of the image of a shard's compiler: its program's blobs, under this build's fingerprint.
std::string image_key(const Blobs& b) {
  std::string s = std::to_string(img::fingerprint()) + "/" + hexof(&b.header);
  for (auto& o : b.segs) s += "/" + hexof(&o);
  return rec::sha1_hex(s);
}
// The images' tree (null: none yet), and its commit's id.
git_tree* native_tree(git_oid* commit = nullptr) {
  git_oid id;
  git_commit* c = nullptr;
  git_tree* t = nullptr;
  if (git_reference_name_to_id(&id, g_repo, kNativeRef) == 0 && git_commit_lookup(&c, g_repo, &id) == 0 && git_commit_tree(&t, c) == 0 && commit) *commit = id;
  git_commit_free(c);
  return t;
}
// The blob at `path` in the images' tree (null: none), read without git's hash check (an image carries its own checksum,
// over its words, which is many times faster than SHA-1 over hundreds of megabytes).
git_blob* image_blob(const std::string& path) {
  const std::string err = g_err;
  git_tree* t = native_tree();
  git_tree_entry* e = nullptr;
  git_blob* b = nullptr;
  if (t && git_tree_entry_bypath(&e, t, path.c_str()) == 0 && git_tree_entry_type(e) == GIT_OBJECT_BLOB) {
    git_libgit2_opts(GIT_OPT_ENABLE_STRICT_HASH_VERIFICATION, 0);
    if (git_blob_lookup(&b, g_repo, git_tree_entry_id(e)) < 0) b = nullptr;
    git_libgit2_opts(GIT_OPT_ENABLE_STRICT_HASH_VERIFICATION, 1);
  }
  git_tree_entry_free(e);
  git_tree_free(t);
  g_err = err;
  return b;
}
std::string_view blob_view(const git_blob* b) { return std::string_view((const char*)git_blob_rawcontent(b), (size_t)git_blob_rawsize(b)); }
bool image_read(const std::string& path, std::string& bytes) {
  git_blob* b = image_blob(path);
  if (b) bytes = std::string(blob_view(b));
  git_blob_free(b);
  return b != nullptr;
}
// An image is sealed to the program it was compiled from and to this repository: after its bytes comes a seal holding the
// program's chain digest (its shard's, as the chain records it), SHA-256 of the image's bytes (a tree of 1 MiB leaves, taken
// in parallel), an HMAC-SHA256 of both and the image's key under this repository's own key (.git/meaning/image.key: random,
// readable by its owner only, never committed or pushed), and, when the writer has a signing key, its Ed25519 signature of
// the same. An image is loaded only when the seal's digest is the program's, its bytes hash to the seal's, and the MAC
// checks under this repository's key or the signature is a trusted key's: an image written elsewhere, or changed, or of a
// program the chain does not vouch for, is replayed instead (the images' ref can be fetched, so it is not trusted as such).
// seal: digest(32) tree(32) flags(1: 1 MAC, 2 signed) [mac(32)] [signer(32) sig(64)] length(4, LE) "MSL1".
const char kSealMagic[] = "MSL1";
std::string image_message(const std::string& key, const std::string& digest, const std::string& tree) {
  return "meaning native image\n" + key + "\n" + digest + tree;
}
// This repository's image key (32 bytes); created when missing and `create`. "" when there is none.
std::string local_image_key(bool create) {
  const std::string dir = std::string(git_repository_path(g_repo)) + "meaning", path = dir + "/image.key";
  std::string hexk;
  FILE* f = fopen(path.c_str(), "rb");
  if (f) {
    char b[128];
    const size_t n = fread(b, 1, sizeof b, f);
    fclose(f);
    hexk.assign(b, n);
    while (!hexk.empty() && (hexk.back() == '\n' || hexk.back() == '\r')) hexk.pop_back();
    const std::string k = crypto::unhex(hexk);
    return k.size() == 32 ? k : std::string();
  }
  if (!create) return "";
  const std::string k = crypto::random_bytes(32);
  if (k.size() != 32) return "";
  mkdir(dir.c_str(), 0700);
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
  if (fd < 0) return errno == EEXIST ? local_image_key(false) : std::string();
  const std::string line = crypto::hex(k) + "\n";
  const bool ok = ::write(fd, line.data(), line.size()) == (ssize_t)line.size();
  if (::close(fd) != 0 || !ok) { unlink(path.c_str()); return ""; }
  return k;
}
// Appends the seal of the image `bytes` of the program `digest`, stored as compiler/<key>. false: no key to seal it with.
bool seal_image(std::string& bytes, const std::string& key, const std::string& digest) {
  const std::string mk = local_image_key(true);
  if (mk.empty() || digest.size() != 32) return false;
  const std::string tree = crypto::sha256_tree(bytes.data(), bytes.size()), m = image_message(key, digest, tree);
  std::string seal = digest + tree;
  seal += (char)(1 | (g_sign_seed.empty() ? 0 : 2));
  seal += crypto::hmac256(mk, m);
  if (!g_sign_seed.empty()) seal += g_sign_pub + crypto::ed25519_sign(g_sign_seed, m);
  const uint32_t n = (uint32_t)seal.size();
  for (int i = 0; i < 4; i++) seal += (char)(n >> (8 * i));
  bytes += seal + kSealMagic;
  return true;
}
// The image a sealed blob holds, when its seal says it is of the program `digest` and checks (see above); else why not.
bool unseal_image(std::string_view blob, const std::string& key, const std::string& digest, std::string_view& image, std::string& why) {
  why = "an unsealed native image";
  if (blob.size() < 8 || blob.compare(blob.size() - 4, 4, kSealMagic) != 0) return false;
  uint32_t n = 0;
  for (int i = 0; i < 4; i++) n |= (uint32_t)(unsigned char)blob[blob.size() - 8 + i] << (8 * i);
  if (n < 65 || n > blob.size() - 8) return false;
  const std::string seal(blob.substr(blob.size() - 8 - n, n));
  const unsigned flags = (unsigned char)seal[64];
  if (n != 65 + (flags & 1 ? 32 : 0) + (flags & 2 ? 96 : 0) || !(flags & 3) || (flags & ~3u)) { why = "a damaged native image seal"; return false; }
  image = blob.substr(0, blob.size() - 8 - n);
  if (seal.compare(0, 32, digest) != 0 || digest.size() != 32) { why = "a native image of a program the chain does not vouch for"; return false; }
  const std::string tree = crypto::sha256_tree(image.data(), image.size());
  if (seal.compare(32, 32, tree) != 0) { why = "a native image that was changed"; return false; }
  const std::string m = image_message(key, digest, tree);
  bool ok = false;
  if (flags & 1) {
    const std::string mk = local_image_key(false);
    ok = !mk.empty() && crypto::hmac256(mk, m) == seal.substr(65, 32);
  }
  if (!ok && (flags & 2)) {
    const size_t at = 65 + (flags & 1 ? 32 : 0);
    const std::string signer = seal.substr(at, 32);
    ok = (g_trust.count(signer) || signer == g_sign_pub) && crypto::ed25519_verify(signer, m, seal.substr(at + 32, 64));
  }
  if (!ok) { why = "a native image written elsewhere (not this repository's, nor signed by a trusted key)"; return false; }
  return true;
}
// Adler-32, zlib's trailer.
uint32_t adler32_of(const char* p, size_t n, uint32_t a = 1) {
  uint32_t s1 = a & 0xffff, s2 = a >> 16;
  while (n) {
    size_t k = n < 5552 ? n : 5552;  // the most bytes before s2 can overflow
    n -= k;
    for (; k; k--) { s1 += (unsigned char)*p++; s2 += s1; }
    s1 %= 65521;
    s2 %= 65521;
  }
  return s2 << 16 | s1;
}
// Writes an image's blob as a loose object of zlib's stored blocks (uncompressed: deflating hundreds of megabytes would take
// longer than the replay it saves; git compresses it like any object when it packs). `fresh`: the object was not there.
bool raw_blob(git_oid* id, const std::string& bytes, bool& fresh) {
  fresh = false;
  if (git_odb_hash(id, bytes.data(), bytes.size(), GIT_OBJECT_BLOB) < 0) return false;
  git_odb* odb = nullptr;
  if (git_repository_odb(&odb, g_repo) < 0) return false;
  const bool has = git_odb_exists(odb, id);
  git_odb_free(odb);
  if (has) return true;
  const std::string h = hexof(id), dir = std::string(git_repository_path(g_repo)) + "objects/" + h.substr(0, 2), path = dir + "/" + h.substr(2),
                    tmp = path + ".tmp" + std::to_string((long)getpid());
  mkdir(dir.c_str(), 0755);
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  const std::string head = "blob " + std::to_string(bytes.size()) + std::string(1, '\0');
  bool ok = fwrite("\x78\x01", 1, 2, f) == 2;
  auto block = [&](const char* p, size_t n, bool last) {
    const unsigned char b[5] = {(unsigned char)last, (unsigned char)(n & 0xff), (unsigned char)(n >> 8), (unsigned char)(~n & 0xff), (unsigned char)((~n >> 8) & 0xff)};
    ok = ok && fwrite(b, 1, 5, f) == 5 && fwrite(p, 1, n, f) == n;
  };
  block(head.data(), head.size(), bytes.empty());
  for (size_t i = 0; i < bytes.size(); i += 65535) block(bytes.data() + i, std::min<size_t>(65535, bytes.size() - i), i + 65535 >= bytes.size());
  const uint32_t a = adler32_of(bytes.data(), bytes.size(), adler32_of(head.data(), head.size()));
  const unsigned char tail[4] = {(unsigned char)(a >> 24), (unsigned char)(a >> 16), (unsigned char)(a >> 8), (unsigned char)a};
  ok = ok && fwrite(tail, 1, 4, f) == 4;
  ok = fclose(f) == 0 && ok;
  ok = ok && chmod(tmp.c_str(), 0444) == 0 && rename(tmp.c_str(), path.c_str()) == 0;
  if (!ok) unlink(tmp.c_str());
  fresh = ok;
  return ok;
}
// Each branch head's program layout (HEAD's too, when detached).
std::vector<Layout> head_layouts() {
  std::vector<git_oid> heads;
  git_oid id;
  if (git_reference_name_to_id(&id, g_repo, "HEAD") == 0) heads.push_back(id);
  git_branch_iterator* it = nullptr;
  if (git_branch_iterator_new(&it, g_repo, GIT_BRANCH_LOCAL) == 0) {
    git_reference* r = nullptr;
    git_branch_t type;
    while (git_branch_next(&r, &type, it) == 0) {
      if (const git_oid* tip = git_reference_target(r)) heads.push_back(*tip);
      git_reference_free(r);
    }
    git_branch_iterator_free(it);
  }
  std::vector<Layout> out;
  for (auto& h : heads) {
    git_commit* c = nullptr;
    git_tree* t = nullptr;
    Layout L;
    if (git_commit_lookup(&c, g_repo, &h) == 0 && git_commit_tree(&t, c) == 0 && layout_of(t, L)) out.push_back(std::move(L));
    git_tree_free(t);
    git_commit_free(c);
  }
  return out;
}
// The keys of the images a branch's head can use: one per shard of each head.
std::set<std::string> live_images() {
  std::set<std::string> live;
  for (auto& L : head_layouts())
    for (auto& b : L.shards) if (b.has) live.insert(image_key(b));
  return live;
}
// Stores `bytes` as <dir>/<key> (dir: compiler or knowledge) and drops the images of that kind no head can use any more (those
// not in `live`): a new commit without parents, the ref moved to it; the other kind's images are kept as they are. What only
// the ref's last commit named (that commit, its trees, the dropped images) is deleted when loose: nothing else names them,
// and an image is as large as the state it holds.
bool native_write(const std::string& dir, const std::string& key, const std::string& bytes, const std::set<std::string>& live) {
  git_oid was{};
  git_tree* old = native_tree(&was);
  git_tree* oldc = nullptr;
  if (old) if (const git_tree_entry* e = git_tree_entry_byname(old, dir.c_str())) git_tree_lookup(&oldc, g_repo, git_tree_entry_id(e));
  git_treebuilder *cb = nullptr, *rb = nullptr;
  std::vector<git_oid> dropped;
  git_oid blob, ctree, root, cid;
  git_tree* tree = nullptr;
  git_signature* sig = nullptr;
  git_reference* ref = nullptr;
  bool ok = git_treebuilder_new(&cb, g_repo, oldc) == 0 && git_treebuilder_new(&rb, g_repo, old) == 0;
  for (size_t i = 0; ok && oldc && i < git_tree_entrycount(oldc); i++) {
    const git_tree_entry* e = git_tree_entry_byindex(oldc, i);
    const std::string n = git_tree_entry_name(e);
    if (n == key || !live.count(n)) { dropped.push_back(*git_tree_entry_id(e)); ok = git_treebuilder_remove(cb, n.c_str()) == 0; }
  }
  bool fresh = false;
  ok = ok && raw_blob(&blob, bytes, fresh) &&
       git_treebuilder_insert(nullptr, cb, key.c_str(), &blob, GIT_FILEMODE_BLOB) == 0 && git_treebuilder_write(&ctree, cb) == 0 &&
       git_treebuilder_insert(nullptr, rb, dir.c_str(), &ctree, GIT_FILEMODE_TREE) == 0 && git_treebuilder_write(&root, rb) == 0 &&
       git_tree_lookup(&tree, g_repo, &root) == 0 && git_signature_new(&sig, "meaning", "meaning@localhost", 0, 0) == 0 &&
       git_commit_create(&cid, g_repo, nullptr, sig, sig, nullptr, "native images", tree, 0, nullptr) == 0 &&
       git_reference_create(&ref, g_repo, kNativeRef, &cid, 1, "native images") == 0;
  if (!ok && fresh) {  // the image was written, not named: nothing else would delete it
    const std::string h = hexof(&blob);
    unlink((std::string(git_repository_path(g_repo)) + "objects/" + h.substr(0, 2) + "/" + h.substr(2)).c_str());
  }
  if (ok && old) {
    dropped.push_back(was);
    dropped.push_back(*git_tree_id(old));
    if (oldc) dropped.push_back(*git_tree_id(oldc));
    const git_oid now[] = {blob, ctree, root, cid};
    git_tree* nc = nullptr;
    git_tree_lookup(&nc, g_repo, &ctree);
    for (auto& d : dropped) {
      if (std::any_of(std::begin(now), std::end(now), [&](const git_oid& n) { return git_oid_equal(&d, &n); }) || (nc && git_tree_entry_byid(nc, &d))) continue;
      const std::string h = hexof(&d);
      unlink((std::string(git_repository_path(g_repo)) + "objects/" + h.substr(0, 2) + "/" + h.substr(2)).c_str());
    }
    git_tree_free(nc);
  }
  git_reference_free(ref);
  git_signature_free(sig);
  git_tree_free(tree);
  git_treebuilder_free(rb);
  git_treebuilder_free(cb);
  git_tree_free(oldc);
  git_tree_free(old);
  return ok;
}
// A shard's chain digest: as the chain records it for as many segments as it holds, else taken from its blobs.
bool program_digest(const Layout& L, size_t k, std::string& digest) {
  const Vouch* v = nullptr;
  if (!vouch_of(L, v)) return false;
  auto it = v->shards.find(k);
  if (v->chained && it != v->shards.end() && it->second.segs == L.shards[k].segs.size()) { digest = it->second.digest; return true; }
  return shard_digest(L.shards[k], L.shards[k].segs.size(), digest);
}
// Writes the image of the held compiler, when it holds the program of a shard some branch's head has and no image of it is
// stored. Quiet: an image not written is a replay later, nothing else.
void tip_save() {
  if (!g_images || !g_repo || !g_tip.valid || g_tip.saved) return;
  g_tip.saved = true;
  const std::string err = g_err;
  git_commit* c = nullptr;
  git_tree* t = nullptr;
  Layout L;
  std::string key, bytes, why;
  if (git_commit_lookup(&c, g_repo, &g_tip.head) == 0 && git_commit_tree(&t, c) == 0 && layout_of(t, L) && g_tip.shard < L.shards.size() &&
      L.shards[g_tip.shard].has)
    key = image_key(L.shards[g_tip.shard]);
  git_tree_free(t);
  git_commit_free(c);
  if (!key.empty()) {
    const std::set<std::string> live = live_images();
    std::string digest;
    if (live.count(key) && program_digest(L, g_tip.shard, digest) && img::save_grower(g_tip.g, bytes, why) && seal_image(bytes, key, digest))
      native_write("compiler", key, bytes, live);
  }
  g_err = err;
}

bool tip_at(const git_commit* head, const Layout& L, size_t shard) {
  if (g_tip.valid && head && g_tip.shard == shard && git_oid_equal(&g_tip.head, git_commit_id(head))) return true;
  g_tip = Tip();
  release_memory();
  g_tip.shard = shard;
  if (shard >= L.shards.size() || !L.shards[shard].has) g_tip.g.begin(store_opt());
  else {
    std::string wire, why, digest;
    if (!read_shard(L, shard, wire, g_images ? &digest : nullptr)) return false;
    const std::string key = image_key(L.shards[shard]);
    git_blob* ib = g_images ? image_blob("compiler/" + key) : nullptr;
    std::string_view image;
    const bool lg = ib && unseal_image(blob_view(ib), key, digest, image, why) && img::load_grower(image, std::move(wire), g_tip.g, why);
    git_blob_free(ib);
    if (lg) {
      g_tip.saved = true;
      g_image_loads++;
    }
    else {
      size_t added = 0;
      if (!syn::grow(g_tip.g, wire, std::vector<mm::Version>(), store_opt(), added, why)) { g_err = why; g_tip = Tip(); return false; }
    }
  }
  g_tip.valid = head != nullptr;
  if (head) g_tip.head = *git_commit_id(head);
  return true;
}
// The tip moved to `commit` (hex) by a growth the grower made.
void tip_moved(const std::string& commit) {
  g_tip.saved = false;
  if (commit.empty() || git_oid_fromstr(&g_tip.head, commit.c_str()) < 0) g_tip.valid = false;
  else g_tip.valid = true;
}

// ---- knowledge images ----
// The reasoner's knowledge after the first n runs of a branch's directory, as reasonLoad builds it (src/image.cpp: the KB),
// kept as knowledge/<build>-<link> beside the compilers' images: link is the chain's link of run n, which covers every run
// before it and every shard as it then was, so the image names exactly the knowledge it holds whichever branch reads it.
// reasonLoad loads the image of the longest prefix of its branch's runs there is and adds only the statement tables of the
// runs after it, read from the shards those runs added to; then it writes the image of all its runs, and the images no
// branch head would load are dropped (each head keeps the one of its longest prefix). Only a chained directory's runs name
// their knowledge, so a branch before the chain loads in full. An image is sealed as a compiler's is, its digest the link.
// The image: n (8 bytes), the version reasonLoad added last (4-byte length, then its bytes), then the KB's image.
std::string kb_image_prefix() {
  char b[24];
  snprintf(b, sizeof b, "%016llx-", (unsigned long long)img::fingerprint());
  return b;
}
std::string kb_image_name(const std::string& link) { return kb_image_prefix() + crypto::hex(link); }
// The knowledge images' names (this build's).
std::set<std::string> kb_images() {
  std::set<std::string> names;
  git_tree* t = native_tree();
  git_tree* k = nullptr;
  if (t) if (const git_tree_entry* e = git_tree_entry_byname(t, "knowledge")) git_tree_lookup(&k, g_repo, git_tree_entry_id(e));
  const std::string pre = kb_image_prefix();
  for (size_t i = 0; k && i < git_tree_entrycount(k); i++) {
    const std::string n = git_tree_entry_name(git_tree_entry_byindex(k, i));
    if (n.compare(0, pre.size(), pre) == 0) names.insert(n);
  }
  git_tree_free(k);
  git_tree_free(t);
  return names;
}
// The longest prefix of d's runs, a block's, that `names` has an image of: its run count (0: none).
size_t kb_best(const Dir& d, const std::set<std::string>& names) {
  for (size_t i = d.runs.size(); i-- > 0;)
    if (d.runs[i].block.has && names.count(kb_image_name(d.runs[i].link))) return i + 1;
  return 0;
}
// Loads the knowledge of the longest prefix of d's runs an image holds into g_kb: the runs it holds (0: none, g_kb as it
// was) and the version added last.
size_t kb_image_load(const Dir& d, std::string& last) {
  if (!g_images || !d.chained) return 0;
  const size_t n = kb_best(d, kb_images());
  if (!n) return 0;
  const std::string name = kb_image_name(d.runs[n - 1].link), err = g_err;
  git_blob* b = image_blob("knowledge/" + name);
  std::string_view v;
  std::string why;
  bool ok = b && unseal_image(blob_view(b), name, d.runs[n - 1].link, v, why) && v.size() >= 12;
  uint64_t held = 0;
  uint32_t len = 0;
  if (ok) { memcpy(&held, v.data(), 8); memcpy(&len, v.data() + 8, 4); ok = held == n && v.size() >= 12 + (size_t)len; }
  if (ok) {
    KB kb;
    ok = img::load_kb(v.substr(12 + len), kb, why);
    if (ok) { g_kb = std::move(kb); last.assign(v.data() + 12, len); }
  }
  git_blob_free(b);
  g_err = err;
  return ok ? n : 0;
}
// Writes the image of g_kb as the knowledge of all of d's runs (the last a block's), and drops the images no head would load.
// Quiet: an image not written is a fuller load later.
void kb_image_save(const Dir& d, const std::string& last) {
  if (!g_images || !d.chained || d.runs.empty() || !d.runs.back().block.has) return;
  const std::string err = g_err, name = kb_image_name(d.runs.back().link);
  std::set<std::string> names = kb_images(), live;
  names.insert(name);
  std::map<std::string, size_t> best;  // each head directory's tree -> its longest prefix with an image
  for (auto& L : head_layouts()) {
    if (!L.index.has) continue;
    const std::string tree = hexof(&L.index.tree);
    if (best.count(tree)) continue;
    Dir h;
    best[tree] = 0;
    if (!dir_of(L, h)) continue;
    if (const size_t n = kb_best(h, names)) live.insert(kb_image_name(h.runs[n - 1].link));
  }
  live.insert(name);
  std::string bytes(12, '\0');
  const uint64_t n = d.runs.size();
  const uint32_t len = (uint32_t)last.size();
  memcpy(&bytes[0], &n, 8);
  memcpy(&bytes[8], &len, 4);
  bytes += last;
  bytes += img::save_kb(g_kb);
  if (seal_image(bytes, name, d.runs.back().link)) native_write("knowledge", name, bytes, live);
  g_err = err;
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
// The layout at what `at` names on the current branch (its head when empty), and that commit's id ("" for a branch with no
// commits).
bool layout_at(const std::string& at, Layout& L, std::string& commit_hex) {
  git_commit* head = nullptr; git_tree* tree = nullptr;
  L = Layout();
  commit_hex.clear();
  int rc = 0;
  if (at.empty()) rc = branch_at(&head, &tree, L);
  else {
    git_oid id;
    if (!resolve(at, &id)) { g_err = "no such version or commit: " + at; return false; }
    rc = git_commit_lookup(&head, g_repo, &id) == 0 && git_commit_tree(&tree, head) == 0 ? 0 : fail("commit");
    if (rc == 0 && !layout_of(tree, L)) rc = -1;
  }
  if (head) commit_hex = hexof(git_commit_id(head));
  git_tree_free(tree); git_commit_free(head);
  return rc >= 0;
}
// One shard's program at what `at` names (shard 0 by default), that commit's id and the branch's shard count. Without
// `tables`, its circuits (format 5: its tables blobs are not read).
bool program_at(const std::string& at, std::string& wire, std::string& commit_hex, size_t shard = 0, size_t* shards = nullptr, bool tables = true) {
  Layout L;
  wire.clear();
  if (!layout_at(at, L, commit_hex)) return false;
  if (shards) *shards = L.shards.size();
  if (!L.has) return true;
  if (shard >= L.shards.size()) { g_err = "no shard " + std::to_string(shard) + " (the branch has " + std::to_string(L.shards.size()) + ")"; return false; }
  return read_shard(L, shard, wire, nullptr, tables);
}
// The registers of the shard that holds `ref` at the branch's head (none when no shard does).
bool shard_sources(const std::string& ref, syn::State& st) {
  Layout L;
  Dir d;
  std::string commit;
  st.clear();
  if (!layout_at("", L, commit) || !dir_of(L, d)) return false;
  const Dir::At* at = d.find(ref);
  if (!at || at->shard >= L.shards.size()) return true;
  std::string wire;
  return read_shard(L, at->shard, wire) && sources_of(wire, st);
}

// Stores `raw` as the source of `ref` on the current branch: analysed in memory, compiled into one segment of the shard it
// routes to and committed; the text is then dropped. Returns the version's id, "unchanged" when the ref's latest version has
// the same SHA-1, or NULL.
const char* put_source(const std::string& ref, const std::string& raw) {
  git_commit* head = nullptr; git_tree* tree = nullptr;
  Layout L;
  if (branch_at(&head, &tree, L) < 0) return nullptr;
  const char* result = nullptr;
  const std::string sha1 = rec::sha1_hex(raw);
  Dir d;
  if (!dir_of(L, d)) {}
  else if (const Dir::At* at = d.find(ref); at && at->sha1 == sha1) result = ret("unchanged");
  else {
    const size_t shard = d.route(ref);
    if (tip_at(head, L, shard)) {
      mm::Version v;
      v.ref = ref; v.time = now_time(); v.source = raw; v.has_source = true; v.record = analyze_impl(raw, ref);
      v.commit = version_id(version_of(head), v.time, ref, sha1);
      const std::string id = v.commit;
      const long long time = v.time;
      const size_t before = g_tip.g.wire.size();
      { mm::Classical classical; g_tip.g.add({&v}, true); }
      const std::vector<const git_commit*> parents = head ? std::vector<const git_commit*>{head} : std::vector<const git_commit*>{};
      syn::DirRun run;
      run.version = id;
      run.entries.push_back({ref, sha1, (uint32_t)shard, (uint64_t)raw.size()});
      const std::string c = commit_layout(cur_ref(), parents, L, {ShardAdd{shard, g_tip.g.wire.substr(0, 12), {g_tip.g.wire.substr(before)}}}, d, &run,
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
// ---- the key index: where each name's statements are, kept in levels ----
// The reasoner holds a window of the knowledge: the statement tables of the newest runs, up to g_window_bytes of their
// sources (always the last run; every run when the store is within it). What lies before the window stays compressed in the
// shards, and the key index says where: for each name (an entity's name or alias, a statement's name, in the normal form
// questions are matched in), the shards holding a statement table that names it. An entity question then reads the shards
// that name its entity, newest first, into a knowledge of its own (store_focus).
// The index is a set of runs, each the postings (key, shard) of a span of the directory's runs, sorted. The spans are the
// binary digits of the run count: for 13 runs, runs 0-7, 8-11 and 12. Each new run adds a run of its own and merges equal
// spans as a binary counter carries (12 and 13 make 12-13), so every posting is rewritten about log2(runs) times in all, and
// a lookup reads one block of at most log2(runs)+1 runs. A run is a tree under refs/meaning/native/keys/: its head (each
// block's first key and size) and its blocks of up to kKeysBlock postings, delta coded; a merge streams both runs a block at
// a time, so building or merging holds a few blocks whatever the store's size. A run is named by its span and a hash of the
// directory's runs up to its end, so it names exactly the history it indexes, whichever branch reads it. The index is derived:
// a missing run is built again from its halves, and a run of one directory run from that run's statement tables.
constexpr const char* kKeysDir = "keys";
constexpr size_t kKeysBlock = 4096;
#ifdef __EMSCRIPTEN__
constexpr uint64_t kWindowBytes = 4ull << 20;   // a tab holds about 100 MB per MB of text it reasons over
#else
constexpr uint64_t kWindowBytes = 32ull << 20;
#endif
uint64_t g_window_bytes = kWindowBytes;
size_t g_focus_statements = 20000, g_focus_shards = 64;  // an entity question's reach: statements, shards read
struct Posting {
  uint64_t key = 0;
  uint32_t shard = 0;
  bool operator<(const Posting& o) const { return key != o.key ? key < o.key : shard < o.shard; }
  bool operator==(const Posting& o) const { return key == o.key && shard == o.shard; }
};
// A name's key: FNV-1a 64 of its normal form (norm, the form kb.any holds and ask matches).
uint64_t name_key(const std::string& normed) { return rec::fnv64(normed.data(), normed.size()); }
// The keys of the names a record's knowledge answers to.
void record_keys(const KRec& r, std::vector<uint64_t>& out) {
  auto add = [&](const std::string& s) { const std::string n = norm(s); if (!n.empty()) out.push_back(name_key(n)); };
  for (auto& e : r.entities) { add(e.name); for (auto& a : e.aliases) add(a); }
  for (auto& sec : r.sec) for (auto& s : sec) for (auto& n : s.names) add(n);
}
bool record_names(const KRec& r, uint64_t key) {
  std::vector<uint64_t> ks;
  record_keys(r, ks);
  return std::find(ks.begin(), ks.end(), key) != ks.end();
}
// The spans of the index of n runs, oldest first: the binary digits of n, each a span of that many runs, up to spans of
// g_keys_span runs (beyond, n is that many spans of g_keys_span and its binary digits below). A merge then reads and writes
// at most g_keys_span runs' postings, so no commit waits on a merge of the whole index, and a lookup reads at most
// n / g_keys_span + log2(g_keys_span) runs.
size_t g_keys_span = 1024;  // a power of 2
std::vector<std::pair<size_t, size_t>> key_spans(size_t n) {
  std::vector<std::pair<size_t, size_t>> v;
  size_t a = 0;
  for (; n - a >= g_keys_span; a += g_keys_span) v.push_back({a, a + g_keys_span});
  const size_t r = n - a;
  for (size_t s = g_keys_span >> 1; s; s >>= 1) if (r & s) { v.push_back({a, a + s}); a += s; }
  return v;
}
// h[i]: the hash of the directory's first i runs (each run's version and link).
std::vector<std::string> key_history(const Dir& d) {
  std::vector<std::string> h{crypto::sha256(std::string("meaning keys 1"))};
  for (auto& r : d.runs) h.push_back(crypto::sha256(h.back() + r.version + "\n" + r.link));
  return h;
}
std::string key_run_name(size_t a, size_t b, const std::vector<std::string>& h) {
  char p[48];
  snprintf(p, sizeof p, "k1-%08zx-%08zx-", a, b);
  return p + crypto::hex(h[b]).substr(0, 32);
}
// Writes postings (sorted, any repeats dropped) as a run's blocks, then its head and tree.
struct KeyRunWriter {
  rec::Out head;
  std::vector<std::pair<std::string, git_oid>> blobs;
  std::vector<Posting> buf;
  Posting last;
  bool any = false, ok = true;
  size_t postings = 0;
  void add(const Posting& p) {
    if (any && p == last) return;
    last = p; any = true;
    buf.push_back(p);
    if (buf.size() == kKeysBlock) flush();
  }
  void flush() {
    if (buf.empty() || !ok) return;
    rec::Out o;
    o.u(buf.size());
    uint64_t k = 0;
    for (auto& p : buf) { o.u(p.key - k); k = p.key; o.u(p.shard); }
    git_oid id;
    ok = git_blob_create_from_buffer(&id, g_repo, o.b.data(), o.b.size()) == 0;
    char n[16];
    snprintf(n, sizeof n, "b%08zu", blobs.size());
    blobs.push_back({n, id});
    for (int i = 0; i < 8; i++) head.b += (char)(buf[0].key >> (8 * i));
    head.u(buf.size());
    postings += buf.size();
    buf.clear();
  }
  bool finish(git_oid& tree) {
    flush();
    rec::Out h;
    h.u(1);  // format
    h.u(blobs.size());
    h.b += head.b;
    git_oid hid;
    git_treebuilder* tb = nullptr;
    ok = ok && git_blob_create_from_buffer(&hid, g_repo, h.b.data(), h.b.size()) == 0 && git_treebuilder_new(&tb, g_repo, nullptr) == 0 &&
         git_treebuilder_insert(nullptr, tb, "head", &hid, GIT_FILEMODE_BLOB) == 0;
    for (auto& b : blobs) ok = ok && git_treebuilder_insert(nullptr, tb, b.first.c_str(), &b.second, GIT_FILEMODE_BLOB) == 0;
    ok = ok && git_treebuilder_write(&tree, tb) == 0;
    git_treebuilder_free(tb);
    return ok;
  }
};
// A run's postings, read a block at a time.
struct KeyRun {
  git_tree* t = nullptr;
  std::vector<uint64_t> first;  // each block's first key
  std::vector<git_oid> block;
  std::vector<Posting> cur;
  size_t b = 0, i = 0;
  ~KeyRun() { git_tree_free(t); }
  bool open(const git_oid& tree) {
    if (git_tree_lookup(&t, g_repo, &tree) < 0) return false;
    const git_tree_entry* he = git_tree_entry_byname(t, "head");
    git_blob* hb = nullptr;
    if (!he || git_blob_lookup(&hb, g_repo, git_tree_entry_id(he)) < 0) return false;
    const std::string h((const char*)git_blob_rawcontent(hb), (size_t)git_blob_rawsize(hb));
    git_blob_free(hb);
    rec::In in(h);
    if (in.u() != 1) return false;
    const size_t n = (size_t)in.u();
    for (size_t k = 0; k < n && in.ok; k++) {
      if (in.i + 8 > h.size()) return false;
      uint64_t key = 0;
      for (int j = 0; j < 8; j++) key |= (uint64_t)(unsigned char)h[in.i + j] << (8 * j);
      in.i += 8;
      in.u();
      char nm[16];
      snprintf(nm, sizeof nm, "b%08zu", k);
      const git_tree_entry* e = git_tree_entry_byname(t, nm);
      if (!e) return false;
      first.push_back(key);
      block.push_back(*git_tree_entry_id(e));
    }
    return in.ok;
  }
  bool load(size_t k) {
    cur.clear();
    i = 0;
    b = k;
    if (k >= block.size()) return true;
    git_blob* bb = nullptr;
    if (git_blob_lookup(&bb, g_repo, &block[k]) < 0) return false;
    const std::string s((const char*)git_blob_rawcontent(bb), (size_t)git_blob_rawsize(bb));
    git_blob_free(bb);
    rec::In in(s);
    const size_t n = (size_t)in.u();
    uint64_t key = 0;
    for (size_t j = 0; j < n && in.ok; j++) { key += in.u(); cur.push_back({key, (uint32_t)in.u()}); }
    return in.ok;
  }
  // Streaming: the next posting (false at the end; ok says whether the run read cleanly).
  bool ok = true, started = false;
  bool next(Posting& p) {
    while (!started || i >= cur.size()) {
      const size_t k = started ? b + 1 : 0;
      started = true;
      if (k >= block.size()) return false;
      if (!load(k)) { ok = false; return false; }
    }
    p = cur[i++];
    return true;
  }
  // The shards holding each of `keys` (sorted), into out. A key's postings can begin at the end of the block before the
  // first block that starts with it.
  bool find(const std::vector<uint64_t>& keys, std::map<uint64_t, std::set<uint32_t>>& out) {
    bool loaded = false;
    for (uint64_t k : keys) {
      size_t j = std::lower_bound(first.begin(), first.end(), k) - first.begin();
      if (j > 0) j--;
      for (; j < first.size() && first[j] <= k; j++) {
        if (!loaded || b != j) { if (!load(j)) return false; loaded = true; }
        for (auto& p : cur) if (p.key == k) out[k].insert(p.shard);
      }
    }
    return true;
  }
};
// The index of a branch as one load, focus or ingest reads it: its runs' trees by name, the runs made this time (to write)
// and those made and merged away (to delete).
struct KeyIndex {
  std::map<std::string, git_oid> have, made;
  std::set<std::string> merged;
  std::vector<std::string> h;
  const Dir* d = nullptr;
  const Layout* L = nullptr;
  bool trusted = false;  // shards read as git holds them (an ingest's own branch, which it wrote): not checked against the chain again
  std::unordered_map<std::string, std::vector<git_oid>> entries;  // a run's blobs, by its tree (what keys_save keeps)
  size_t runs() const { return h.size() - 1; }
  bool open(const Dir& dir, const Layout& lay) {
    d = &dir; L = &lay;
    h = key_history(dir);
    git_tree* t = native_tree();
    git_tree* k = nullptr;
    if (t) if (const git_tree_entry* e = git_tree_entry_byname(t, kKeysDir)) git_tree_lookup(&k, g_repo, git_tree_entry_id(e));
    for (size_t i = 0; k && i < git_tree_entrycount(k); i++) {
      const git_tree_entry* e = git_tree_entry_byindex(k, i);
      if (git_tree_entry_type(e) == GIT_OBJECT_TREE) have[git_tree_entry_name(e)] = *git_tree_entry_id(e);
    }
    git_tree_free(k);
    git_tree_free(t);
    return true;
  }
  const git_oid* tree_of(const std::string& n) const {
    auto m = made.find(n);
    if (m != made.end()) return &m->second;
    auto x = have.find(n);
    return x == have.end() ? nullptr : &x->second;
  }
  // The postings of the tables `version` added to a shard, from the shard's program.
  static bool postings_of(const std::string& wire, const std::string& version, uint32_t shard, std::vector<Posting>& ps) {
    std::string why;
    syn::State st;
    std::vector<KRec> typed;
    std::vector<syn::TRec> recs;
    const std::unordered_set<std::string> only{version};
    syn::g_typed_tables = &typed;
    const bool read = sources_of(wire, st);
    syn::g_typed_tables = nullptr;
    if (!read || !syn::knowledge_typed(st, typed, recs, why, &only)) { if (g_err.empty()) g_err = why; return false; }
    std::vector<uint64_t> ks;
    for (auto& r : recs) { ks.clear(); record_keys(r.k, ks); for (auto x : ks) ps.push_back({x, shard}); }
    return true;
  }
  // The run of directory run a from its postings.
  bool write_one(size_t a, std::vector<Posting>& ps, git_oid& out) {
    KeyRunWriter w;
    std::sort(ps.begin(), ps.end());
    for (auto& p : ps) w.add(p);
    if (!w.finish(out)) return false;
    made[key_run_name(a, a + 1, h)] = out;
    return true;
  }
  // The run of directory run a, whose version added to `shard` the program `wire` (the commit an ingest just made).
  bool add_one(size_t a, const std::string& wire, const std::string& version, uint32_t shard) {
    std::vector<Posting> ps;
    git_oid t;
    return postings_of(wire, version, shard, ps) && write_one(a, ps, t);
  }
  // The run of span [a, b), made if missing.
  bool ensure(size_t a, size_t b, git_oid& out) {
    const std::string name = key_run_name(a, b, h);
    if (const git_oid* t = tree_of(name)) { out = *t; return true; }
    if (b - a == 1) {  // one directory run: its versions' tables, from the shards it added to
      if (a >= d->runs.size()) { g_err = "directory run " + std::to_string(a) + " is not read"; return false; }
      std::vector<Posting> ps;
      std::set<size_t> shards;
      for (auto& e : d->runs[a].entries) shards.insert(e.shard);
      for (size_t k : shards) {
        if (k >= L->shards.size()) continue;
        std::string wire;
        if (!(trusted ? read_program(L->shards[k], wire) : read_shard(*L, k, wire)) || !postings_of(wire, d->runs[a].version, (uint32_t)k, ps)) return false;
      }
      return write_one(a, ps, out);
    }
    KeyRunWriter w;
    const size_t m = a + (b - a) / 2;
    git_oid lo, hi;
    if (!ensure(a, m, lo) || !ensure(m, b, hi)) return false;
    KeyRun x, y;
    if (!x.open(lo) || !y.open(hi)) return false;
    Posting p, q;
    bool hp = x.next(p), hq = y.next(q);
    while (hp || hq) {
      if (hp && (!hq || p < q || p == q)) { if (hq && p == q) hq = y.next(q); w.add(p); hp = x.next(p); }
      else { w.add(q); hq = y.next(q); }
    }
    if (!x.ok || !y.ok) return false;
    for (auto& s : {key_run_name(a, m, h), key_run_name(m, b, h)}) if (made.count(s)) merged.insert(s);
    if (!w.finish(out)) return false;
    made[name] = out;
    return true;
  }
  // Makes what is missing of span [a, b), at most `budget` runs of one directory run (each read from its shards), merging
  // halves as both are had: 1 when the span's run is had (out), 0 when the budget ran out first, -1 on error.
  int advance(size_t a, size_t b, size_t& budget, git_oid& out) {
    if (const git_oid* t = tree_of(key_run_name(a, b, h))) { out = *t; return 1; }
    if (b - a == 1) {
      if (!budget) return 0;
      budget--;
      return ensure(a, b, out) ? 1 : -1;
    }
    const size_t m = a + (b - a) / 2;
    git_oid x;
    int r = advance(a, m, budget, x);
    if (r == 1) r = advance(m, b, budget, x);
    if (r != 1) return r;
    return ensure(a, b, out) ? 1 : -1;
  }
  // The runs had that cover span [a, b), oldest first; `whole` is cleared when a directory run in it has none yet.
  void cover(size_t a, size_t b, std::vector<git_oid>& out, bool& whole) const {
    if (const git_oid* t = tree_of(key_run_name(a, b, h))) { out.push_back(*t); return; }
    if (b - a == 1) { whole = false; return; }
    const size_t m = a + (b - a) / 2;
    cover(a, m, out, whole);
    cover(m, b, out, whole);
  }
};
// The runs a history's index keeps (each span's, or where a span's is missing, its halves' as far as they are had: the
// runs a budgeted build has made so far), by name, into `live`.
void key_live(size_t n, const std::vector<std::string>& h, const std::function<bool(const std::string&)>& has, std::set<std::string>& live) {
  std::function<void(size_t, size_t)> walk = [&](size_t a, size_t b) {
    const std::string nm = key_run_name(a, b, h);
    if (b - a == 1 || has(nm)) { live.insert(nm); return; }
    const size_t m = a + (b - a) / 2;
    walk(a, m);
    walk(m, b);
  };
  for (auto& s : key_spans(n)) walk(s.first, s.second);
}
// Brings the index toward all of its history's runs, making at most `budget` runs of one directory run: the directory runs
// it then covers, or -1 on error (g_err).
long keys_progress(KeyIndex& ix, size_t budget) {
  size_t covered = 0;
  for (auto& s : key_spans(ix.runs())) {
    git_oid t;
    const int r = ix.advance(s.first, s.second, budget, t);
    if (r < 0) return -1;
    if (r == 0) break;
    covered = s.second;
  }
  return (long)covered;
}
// Writes the runs made (those a head's index keeps; the rest of what was made is deleted) and drops the runs no head's index
// keeps; ix then has what was written. `self`: the commit whose history ix indexes (its head is not read again). Quiet: a run
// not written is made again later.
void keys_save(KeyIndex& ix, const git_oid* self = nullptr) {
  if (ix.made.empty()) return;
  const std::string err = g_err;
  std::set<std::string> live;
  auto has = [&](const std::string& n) { return ix.tree_of(n) != nullptr; };
  std::vector<git_oid> heads;
  {
    git_oid id;
    if (git_reference_name_to_id(&id, g_repo, "HEAD") == 0) heads.push_back(id);
    git_branch_iterator* it = nullptr;
    if (git_branch_iterator_new(&it, g_repo, GIT_BRANCH_LOCAL) == 0) {
      git_reference* r = nullptr;
      git_branch_t type;
      while (git_branch_next(&r, &type, it) == 0) {
        if (const git_oid* tip = git_reference_target(r)) heads.push_back(*tip);
        git_reference_free(r);
      }
      git_branch_iterator_free(it);
    }
  }
  std::set<std::string> seen;
  for (auto& hd : heads) {
    if ((self && git_oid_equal(&hd, self)) || !seen.insert(hexof(&hd)).second) continue;
    git_commit* c = nullptr;
    git_tree* t = nullptr;
    Layout L;
    const bool ok = git_commit_lookup(&c, g_repo, &hd) == 0 && git_commit_tree(&t, c) == 0 && layout_of(t, L);
    git_tree_free(t);
    git_commit_free(c);
    if (!ok || !L.index.has || !seen.insert(hexof(&L.index.tree)).second) continue;
    std::shared_ptr<const Dir> hdir = dir_shared(L);
    if (hdir) key_live(hdir->runs.size(), key_history(*hdir), has, live);
  }
  key_live(ix.runs(), ix.h, has, live);
  git_oid was{};
  git_tree* old = native_tree(&was);
  git_tree* oldk = nullptr;
  if (old) if (const git_tree_entry* e = git_tree_entry_byname(old, kKeysDir)) git_tree_lookup(&oldk, g_repo, git_tree_entry_id(e));
  std::vector<git_oid> gone;  // run trees no longer named
  git_treebuilder *kb = nullptr, *rb = nullptr;
  bool ok = git_treebuilder_new(&kb, g_repo, oldk) == 0 && git_treebuilder_new(&rb, g_repo, old) == 0;
  for (size_t i = 0; ok && oldk && i < git_tree_entrycount(oldk); i++) {
    const git_tree_entry* e = git_tree_entry_byindex(oldk, i);
    const std::string n = git_tree_entry_name(e);
    if (!live.count(n)) { gone.push_back(*git_tree_entry_id(e)); ok = git_treebuilder_remove(kb, n.c_str()) == 0; }
  }
  for (auto& m : ix.made) {
    if (live.count(m.first)) ok = ok && git_treebuilder_insert(nullptr, kb, m.first.c_str(), &m.second, GIT_FILEMODE_TREE) == 0;
    else gone.push_back(m.second);
  }
  git_oid ktree, root, cid;
  git_tree* tree = nullptr;
  git_signature* sig = nullptr;
  git_reference* ref = nullptr;
  ok = ok && git_treebuilder_write(&ktree, kb) == 0 && git_treebuilder_insert(nullptr, rb, kKeysDir, &ktree, GIT_FILEMODE_TREE) == 0 &&
       git_treebuilder_write(&root, rb) == 0 && git_tree_lookup(&tree, g_repo, &root) == 0 &&
       git_signature_new(&sig, "meaning", "meaning@localhost", 0, 0) == 0 &&
       git_commit_create(&cid, g_repo, nullptr, sig, sig, nullptr, "key index", tree, 0, nullptr) == 0 &&
       git_reference_create(&ref, g_repo, kNativeRef, &cid, 1, "key index") == 0;
  if (ok) {
    // What only the old ref named, and the runs dropped or merged away, are deleted when loose (blocks a kept run shares stay).
    // A run's blobs are read once (ix.entries keeps them by its tree), so saving again reads only the runs made since.
    std::unordered_set<std::string> keep;
    std::unordered_map<std::string, std::vector<git_oid>> now;
    git_tree* nk = nullptr;
    if (git_tree_lookup(&nk, g_repo, &ktree) == 0)
      for (size_t i = 0; i < git_tree_entrycount(nk); i++) {
        const git_oid* rid = git_tree_entry_id(git_tree_entry_byindex(nk, i));
        const std::string rh = hexof(rid);
        keep.insert(rh);
        auto c = ix.entries.find(rh);
        std::vector<git_oid> blobs;
        if (c != ix.entries.end()) blobs = std::move(c->second);
        else {
          git_tree* r = nullptr;
          if (git_tree_lookup(&r, g_repo, rid) == 0) for (size_t j = 0; j < git_tree_entrycount(r); j++) blobs.push_back(*git_tree_entry_id(git_tree_entry_byindex(r, j)));
          git_tree_free(r);
        }
        for (auto& b : blobs) keep.insert(hexof(&b));
        now[rh] = std::move(blobs);
      }
    git_tree_free(nk);
    ix.entries = std::move(now);
    keep.insert(hexof(&ktree)); keep.insert(hexof(&root)); keep.insert(hexof(&cid));
    auto unlink_loose = [&](const git_oid* id) {
      const std::string hx = hexof(id);
      if (!keep.count(hx)) unlink((std::string(git_repository_path(g_repo)) + "objects/" + hx.substr(0, 2) + "/" + hx.substr(2)).c_str());
    };
    for (auto& g : gone) {
      git_tree* r = nullptr;
      if (git_tree_lookup(&r, g_repo, &g) == 0) for (size_t j = 0; j < git_tree_entrycount(r); j++) unlink_loose(git_tree_entry_id(git_tree_entry_byindex(r, j)));
      git_tree_free(r);
      unlink_loose(&g);
    }
    if (old) { unlink_loose(&was); unlink_loose(git_tree_id(old)); if (oldk) unlink_loose(git_tree_id(oldk)); }
    // ix has what was written.
    for (auto& m : ix.made) if (live.count(m.first)) ix.have[m.first] = m.second;
    for (auto it = ix.have.begin(); it != ix.have.end();) it = live.count(it->first) ? std::next(it) : ix.have.erase(it);
    ix.made.clear();
    ix.merged.clear();
  }
  git_reference_free(ref);
  git_signature_free(sig);
  git_tree_free(tree);
  git_treebuilder_free(kb);
  git_treebuilder_free(rb);
  git_tree_free(oldk);
  git_tree_free(old);
  g_err = err;
}
// Documents streamed into the current branch (src/stream.cpp cuts and analyses them part by part). Each part becomes a version
// of its own ref (the document's, or ref#pNNNNN when it was cut), compiled into the open commit as it comes and then dropped:
// the parts' text is never held past its compilation. A commit adds to one shard: a part goes to the shard the directory
// routes it to, and a commit is closed (its reasoning done, its segment and directory run committed) when the next part goes
// to another shard, each time commit_bytes of text are in it, when a ref comes again, and when the ingest ends.
class StoreIngest {
 public:
  StoreIngest(const stream::Options& o, uint64_t commit_bytes, uint64_t shard_bytes, std::function<void(const Ingested&)> on_part,
              std::function<void(const stream::Doc&)> on_doc = {})
      : commit_bytes_(commit_bytes ? commit_bytes : 1), shard_bytes_(shard_bytes ? shard_bytes : 1), on_part_(std::move(on_part)), on_doc_(std::move(on_doc)),
        in_(skipping(o, this), [this](const stream::Part& p) { part(p); }, [this](const stream::Doc& d) { doc(d); }) {}
  ~StoreIngest() {
    if (open_) g_tip.valid = false;  // an ingest left open: the grower holds a commit git never got
    git_tree_free(tree_); git_commit_free(head_);
  }
  // Opens the current branch for writing; false (g_err set) on error.
  bool begin() {
    if (!g_repo) { g_err = "store not open"; return false; }
    if (branch_at(&head_, &tree_, L_) < 0 || !dir_of(L_, d_)) return false;
    d_.budget = shard_bytes_;
    // The key index follows the commits (a directory still to be derived from shard 0 is indexed by a later load instead).
    keys_on_ = d_.unwritten.empty();
    if (keys_on_) { keys_.open(d_, L_); keys_.trusted = true; }
    last_version_ = version_of(head_);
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
    if (ok_ && keys_on_ && keys_since_) { keys_save(keys_, head_ ? git_commit_id(head_) : nullptr); keys_since_ = 0; }
    if (ok_) layout_remember(L_);
    return ok_;
  }
  size_t documents() const { return in_.documents(); }
  size_t parts() const { return in_.parts(); }
  size_t unchanged() const { return unchanged_; }
  uint64_t bytes() const { return in_.bytes(); }
  size_t peak_held() const { return in_.peak_held(); }
  const std::vector<std::string>& commits() const { return commits_; }
  std::string head() const { return version_; }
  size_t shards() const { return d_.shards; }

 private:
  struct Pending { Ingested x; std::unique_ptr<stream::Doc> doc; };
  // A part whose ref's latest version has its SHA-1 is not analysed (it is counted unchanged): ingesting files again, or
  // again after a stop, reads and hashes what is stored, nothing more. (The directory is only read while parts are analysed.)
  static stream::Options skipping(stream::Options o, const StoreIngest* self) {
    o.skip = [self](const std::string& ref, const std::string& text) { const Dir::At* a = self->d_.find(ref); return a && a->sha1 == rec::sha1_hex(text); };
    return o;
  }
  void part(const stream::Part& p) {
    if (!ok_) return;
    if (pending_refs_.count(p.part_ref)) commit();  // the same ref again: its earlier version is committed first
    if (!ok_) return;
    Pending q;
    q.x.ref = p.ref; q.x.part_ref = p.part_ref; q.x.doc = p.doc; q.x.index = p.index;
    q.x.base_offset = p.base_offset; q.x.base_line = p.base_line; q.x.bytes = p.text.size(); q.x.last = p.last;
    q.x.sha1 = rec::sha1_hex(p.text);
    const Dir::At* have = d_.find(p.part_ref);
    if (have && have->sha1 == q.x.sha1) unchanged_++;  // stored already: not a new version
    else {
      const size_t shard = d_.route(p.part_ref);
      if (open_ && shard != shard_) commit();  // a commit adds to one shard
      if (!ok_) return;
      if (!open_) {  // only now is the shard's grower built (an ingest of nothing new builds none)
        if (!tip_at(head_, L_, shard)) { ok_ = false; return; }
        shard_ = shard;
        time_ = now_time();
        id_ = version_id(last_version_, time_, p.part_ref, q.x.sha1);
        start_ = g_tip.g.wire.size();
        first_ = p.part_ref;
        run_ = syn::DirRun();
        run_.version = id_;
        mm::Classical classical;
        g_tip.g.open_commit(id_, time_);
        open_ = true;
      }
      d_.stored(p.part_ref, shard, q.x.sha1, p.text.size());
      run_.entries.push_back({p.part_ref, q.x.sha1, (uint32_t)shard, (uint64_t)p.text.size()});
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
    if (open_) {
      open_ = false;
      { mm::Classical classical; g_tip.g.close_commit(); }
      const std::vector<const git_commit*> parents = head_ ? std::vector<const git_commit*>{head_} : std::vector<const git_commit*>{};
      // L_ grows in place to the layout committed: nothing is read back, whatever the store's size.
      const std::string c = commit_layout(cur_ref(), parents, L_, {ShardAdd{shard_, g_tip.g.wire.substr(0, 12), {g_tip.g.wire.substr(start_)}}}, d_, &run_,
                                          version_message(stored_, first_, last_, g_tip.g.sha1_of[first_], id_), time_, &L_);
      tip_moved(c);
      git_oid id;
      git_commit* nc = nullptr;
      git_tree* nt = nullptr;
      if (c.empty() || git_oid_fromstr(&id, c.c_str()) < 0 || git_commit_lookup(&nc, g_repo, &id) < 0 || git_commit_tree(&nt, nc) < 0) {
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
      last_version_ = id_;
      if (keys_on_) keys_commit();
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
  // The key index's run of the commit just made, from the shard's program the grower holds (no shard is read back), then
  // what the index is missing before it, kKeysCatchUp directory runs a commit (a store indexed before this ingest has
  // nothing missing); written every kKeysEvery commits and at the end. Quiet: the index is derived, and what is missing is
  // made by later loads.
  static constexpr size_t kKeysCatchUp = 2, kKeysEvery = 32;
  void keys_commit() {
    const std::string err = g_err;
    keys_.h.push_back(crypto::sha256(keys_.h.back() + run_.version + "\n" + d_.links.back()));
    const bool ok = keys_.add_one(keys_.runs() - 1, g_tip.g.wire, run_.version, (uint32_t)shard_) && keys_progress(keys_, kKeysCatchUp) >= 0;
    if (ok && ++keys_since_ >= kKeysEvery) { keys_save(keys_, git_commit_id(head_)); keys_since_ = 0; }
    if (!ok) keys_on_ = false;
    g_err = err;
  }
  uint64_t commit_bytes_, shard_bytes_;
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
  std::string id_, first_, last_, version_, last_version_;  // last_version_: the branch's newest version (the next one's id is made from it)
  std::vector<std::string> commits_;
  Dir d_;                // the directory: each ref's latest SHA-1 and shard (the parts this ingest stored included)
  syn::DirRun run_;      // the open commit's run
  size_t shard_ = 0;     // the open commit's shard
  bool ok_ = false, open_ = false;
  KeyIndex keys_;        // the key index, following the commits
  bool keys_on_ = false;
  size_t keys_since_ = 0;
};

// A statement's citation by register (qr::register_citer while the store is open): the register of `ref` at `version` in the
// shard that holds it, in the program of the branch whose knowledge was loaded last, else of HEAD. Each head's layout and
// directory are read once, and each shard's program read and indexed once.
struct CiteAt { std::string head; Layout L; Dir d; };
CiteAt g_cite_at;
bool cite_register(const std::string& ref, const std::string& version, const std::string& id, const std::string& token, std::string& json, bool& verified) {
  if (!g_repo) return false;
  std::string seen;
  for (const std::string& b : {g_known_branch, std::string()}) {
    git_oid head;
    if (git_reference_name_to_id(&head, g_repo, b.empty() ? "HEAD" : ("refs/heads/" + b).c_str()) < 0) continue;
    const std::string key = hexof(&head);
    if (key == seen) continue;
    seen = key;
    if (g_cite_at.head != key) {
      g_cite_at = CiteAt();
      git_commit* c = nullptr; git_tree* t = nullptr;
      const bool ok = git_commit_lookup(&c, g_repo, &head) == 0 && git_commit_tree(&t, c) == 0 && layout_of(t, g_cite_at.L) && dir_of(g_cite_at.L, g_cite_at.d);
      git_tree_free(t); git_commit_free(c);
      if (!ok) { g_cite_at = CiteAt(); continue; }
      g_cite_at.head = key;
    }
    const Dir::At* at = g_cite_at.d.find(ref);
    if (!at || at->shard >= g_cite_at.L.shards.size()) continue;
    const Blobs& shard = g_cite_at.L.shards[at->shard];
    auto load = [&](std::string& wire) { return read_shard(g_cite_at.L, at->shard, wire); };
    if (syn::register_cite(key + ":" + std::to_string(at->shard), load, ref, version, id, token, json, verified)) return true;
  }
  return false;
}

// The window the last load kept, for stats and store_focus.
struct Window { bool on = false; size_t from = 0, runs = 0, indexed = 0; uint64_t bytes = 0, total = 0; };
Window g_window;
uint64_t run_bytes(const syn::DirRun& r) { uint64_t s = 0; for (auto& e : r.entries) s += e.bytes; return s; }
// The first run of the window over d (0: every run).
size_t window_start(const Dir& d) {
  if (!g_window_bytes || d.runs.empty()) return 0;
  uint64_t s = 0;
  size_t w = d.runs.size();
  while (w > 0) {
    const uint64_t b = run_bytes(d.runs[w - 1]);
    if (w < d.runs.size() && s + b > g_window_bytes) break;
    s += b;
    w--;
  }
  return w;
}
// How much of a missing index a load makes (runs of one directory run, each read from the shards it added to; a question
// makes a quarter as many): the rest is made by later loads and questions, so none waits on the whole store. An ingest makes
// its own commits' runs as it commits them.
#ifdef __EMSCRIPTEN__
size_t g_keys_budget = 16;
#else
size_t g_keys_budget = 256;
#endif
// An entity question's knowledge, when the reasoner holds a window: the statement tables that name the longest name in the
// question that the index has (as ask picks the longest name the knowledge has), read from the shards holding them, newest
// first, up to g_focus_statements statements and g_focus_shards shards, and added in history order. Null: no window, or no
// name of the question is in the index.
struct Focus { std::string head, name, cover; uint64_t key = 0; size_t shards = 0, of = 0, statements = 0; bool complete = true; KB kb; };
std::unique_ptr<Focus> g_focus_kb;
KB* store_focus(const std::string& question) {
  if (!g_repo || !g_window.on) return nullptr;
  std::vector<std::string> ws;
  {
    std::string w;
    for (char c : norm(question) + " ") { if (c == ' ') { if (!w.empty()) ws.push_back(w); w.clear(); } else w += c; }
  }
  std::map<uint64_t, std::string> cand;
  for (size_t i = 0; i < ws.size(); i++) {
    std::string n;
    for (size_t j = i; j < ws.size() && j < i + 12; j++) { n += (j > i ? " " : "") + ws[j]; cand[name_key(n)] = n; }
  }
  if (cand.empty()) return nullptr;
  std::string commit;
  Layout L;
  const std::string err = g_err;
  std::shared_ptr<const Dir> dp;
  if (!layout_at("", L, commit) || !(dp = dir_shared(L)) || dp->runs.empty()) { g_err = err; return nullptr; }
  const Dir& d = *dp;
  KeyIndex ix;
  ix.open(d, L);
  std::vector<uint64_t> keys;
  for (auto& c : cand) keys.push_back(c.first);
  std::map<uint64_t, std::set<uint32_t>> hit;
  // The runs committed since the load (and what an earlier load left missing) are made first, within a question's budget;
  // a directory run the index does not cover yet makes the reach incomplete.
  if (keys_progress(ix, std::max<size_t>(1, g_keys_budget / 4)) < 0) { g_err = err; return nullptr; }
  std::vector<git_oid> runs;
  bool whole = true;
  for (auto& s : key_spans(ix.runs())) ix.cover(s.first, s.second, runs, whole);
  for (auto& t : runs) {
    KeyRun r;
    if (!r.open(t) || !r.find(keys, hit)) { g_err = err; return nullptr; }
  }
  git_oid self;
  keys_save(ix, git_oid_fromstr(&self, commit.c_str()) == 0 ? &self : nullptr);
  uint64_t key = 0;
  std::string name;
  for (auto& x : hit) if (cand[x.first].size() > name.size()) { name = cand[x.first]; key = x.first; }
  if (name.empty()) return nullptr;
  std::string cover = whole ? "" : "-";  // the index runs read: a focus is kept while they are the same
  for (auto& t : runs) cover += hexof(&t).substr(0, 8);
  if (g_focus_kb && g_focus_kb->head == commit && g_focus_kb->key == key && g_focus_kb->cover == cover) { g_focus_kb->kb.active_ws = g_kb.active_ws; return &g_focus_kb->kb; }
  std::unique_ptr<Focus> f(new Focus());
  f->head = commit; f->name = name; f->key = key; f->cover = cover;
  f->complete = whole;
  const std::set<uint32_t>& shards = hit[key];
  f->of = shards.size();
  auto pos_of = [&](const std::string& v) { auto p = d.pos.find(v); return p == d.pos.end() ? SIZE_MAX : p->second; };
  std::vector<syn::TRec> kept;
  for (auto it = shards.rbegin(); it != shards.rend(); ++it) {
    if (f->shards >= g_focus_shards || (f->shards && f->statements >= g_focus_statements)) { f->complete = false; break; }
    if (*it >= L.shards.size()) continue;
    std::string wire, why;
    syn::State st;
    std::vector<KRec> typed;
    std::vector<syn::TRec> recs;
    if (!read_shard(L, *it, wire)) { g_err = err; return nullptr; }
    syn::g_typed_tables = &typed;
    const bool read = sources_of(wire, st);
    syn::g_typed_tables = nullptr;
    if (!read || !syn::knowledge_typed(st, typed, recs, why, nullptr)) { g_err = err; return nullptr; }
    f->shards++;
    for (auto& r : recs) {
      if (!r.ok || !record_names(r.k, key)) continue;
      for (auto& sec : r.k.sec) f->statements += sec.size();
      kept.push_back(std::move(r));
    }
  }
  std::stable_sort(kept.begin(), kept.end(), [&](const syn::TRec& a, const syn::TRec& b) { return pos_of(a.commit) < pos_of(b.commit); });
  f->kb.active_ws = g_kb.active_ws;
  for (auto& r : kept) add_record(f->kb, r.k, r.commit, (long)r.time);
  g_focus_kb = std::move(f);
  g_err = err;
  return &g_focus_kb->kb;
}
// The focus an answer came from, as JSON (for the answer's "reach").
std::string focus_json() {
  if (!g_focus_kb) return "null";
  const Focus& f = *g_focus_kb;
  return "{\"name\":" + q(f.name) + ",\"shards\":" + std::to_string(f.shards) + ",\"of_shards\":" + std::to_string(f.of) + ",\"statements\":" +
         std::to_string(f.statements) + ",\"complete\":" + (f.complete ? "true" : "false") + ",\"window_runs\":" + std::to_string(g_window.runs - g_window.from) +
         ",\"runs\":" + std::to_string(g_window.runs) + "}";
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
  tip_save();
  g_window = Window();
  g_focus_kb.reset();
  g_focus = nullptr;
  g_focus_reach = nullptr;
  g_vouch = Vouch();
  g_vouched_ok.clear();
  g_layout_memo = LayoutMemo();
  g_dir_memo = DirMemo();
  iter_reset();
  v1::g_vi = v1::VersionIndex();
  g_tip = Tip();
  g_cite_at = CiteAt();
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
// optional): max_segment (65536), batch (16), commit_bytes (64 MiB), shard_bytes (the shard budget, 1 MiB of sources: a new
// source goes to a new shard once the newest has taken that much). store_ingest_end returns {documents, parts, stored,
// unchanged, bytes, commits (version ids), head, peak_held, max_segment, commit_bytes, shard_bytes, shards (the branch's),
// parts_list: [{part, ref, doc, index,
// base_offset, base_line, bytes, sha1, commit}] (the first 1000), listed}, or NULL on error.
std::unique_ptr<StoreIngest> g_ingest;
std::string g_ingest_list;
size_t g_ingest_listed = 0, g_ingest_max_segment = 0;
uint64_t g_ingest_commit_bytes = 0, g_ingest_shard_bytes = 0;
int store_ingest_begin(const char* options) {
  if (!g_repo) { g_err = "store not open"; return -1; }
  stream::Options o;
  uint64_t commit_bytes = 64ull << 20, shard_bytes = g_shard_bytes;
  if (options && *options) {
    const std::string text = options;
    Parser p(text);
    const J j = p.all();
    if (j.t != 'o') { g_err = "ingest options are not a JSON object"; return -1; }
    if (j.at("max_segment").t == 'd') o.max_segment = (size_t)j.at("max_segment").d;
    if (j.at("batch").t == 'd') o.batch = (size_t)j.at("batch").d;
    if (j.at("commit_bytes").t == 'd') commit_bytes = (uint64_t)j.at("commit_bytes").d;
    if (j.at("shard_bytes").t == 'd') shard_bytes = (uint64_t)j.at("shard_bytes").d;
  }
  g_ingest_list.clear();
  g_ingest_listed = 0;
  g_ingest_max_segment = std::max<size_t>(o.max_segment, 64);
  g_ingest_commit_bytes = commit_bytes;
  g_ingest_shard_bytes = shard_bytes;
  g_ingest.reset();
  g_ingest.reset(new StoreIngest(o, commit_bytes, shard_bytes, [](const Ingested& x) {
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
                        ",\"commit_bytes\":" + std::to_string(g_ingest_commit_bytes) +
                        ",\"shard_bytes\":" + std::to_string(g_ingest_shard_bytes) + ",\"shards\":" + std::to_string(in->shards()) + ",\"parts_list\":[" + g_ingest_list + "],\"listed\":" + std::to_string(g_ingest_listed) + "}";
  g_ingest_list.clear();
  return ret(o);
}

// A source's latest register (src/synaptic.cpp, register_json, with its statement table), or NULL ("not found").
const char* store_get(const char* ref) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  const std::string r = ref ? ref : "";
  syn::State st;
  if (!shard_sources(r, st)) return nullptr;
  const syn::Item* last = nullptr;
  each_register(st, [&](const std::string&, const syn::Item& it) { if (mm::unlex(it.ops[0].s[0]) == r) last = &it; });
  if (!last) { g_err = "not found"; return nullptr; }
  return ret(syn::register_json(*last, true));
}

// Replaces the reasoner's knowledge with the branch's: each register's statement table added in history order, as the
// program's compiler added them, so the reasoner answers as the program does. It begins from the knowledge image of the
// longest prefix of the branch's runs there is (see knowledge images), adds the runs after it, and writes the image of them
// all. Returns the reasoner's stats JSON.
// collect: read every table before adding any (what a load does when the shards' runs interleave).
const char* knowledge_load(bool collect) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  reason_impl("reset", "");
  g_window = Window();
  g_focus_kb.reset();
  g_last_commit.clear();
  std::string commit, why;
  Layout L;
  std::shared_ptr<const Dir> dp;
  if (!layout_at("", L, commit) || !(dp = dir_shared(L))) return nullptr;
  const Dir& d = *dp;
  // Past the window, only the newest runs' tables are added, and the key index is brought toward every run: what it is
  // missing is made within the load's budget (an ingest makes its own commits' runs as it goes), the rest by later loads
  // and questions.
  const size_t w = L.index.has ? window_start(d) : 0;
  const bool windowed = w > 0;
  size_t indexed = 0;
  if (w) {
    const std::string err = g_err;
    KeyIndex ix;
    ix.open(d, L);
    const long c = keys_progress(ix, g_keys_budget);
    git_oid self;
    keys_save(ix, git_oid_fromstr(&self, commit.c_str()) == 0 ? &self : nullptr);
    if (c > 0) indexed = (size_t)c;
    g_err = err;
  }
  // The knowledge of the runs an image holds; then the tables of the runs after it, from the shards they added to.
  const size_t from = windowed ? 0 : kb_image_load(d, g_last_commit), first = windowed ? w : from;
  std::unordered_set<std::string> later;
  std::set<size_t> shards;
  for (size_t i = first; first && i < d.runs.size(); i++) {
    later.insert(d.runs[i].version);
    for (auto& e : d.runs[i].entries) shards.insert(e.shard);
  }
  // Every table is added in the order its version was committed (a stable sort by its run; a version the directory does not
  // name after every other). Each shard's tables are read off their columns straight into typed records (no JSON is written
  // or parsed), and each is let go once it is added, so the load holds the knowledge and one shard's records. When the
  // directory shows the shards' runs do not interleave (as ingest writes them: each shard takes the sources after the last),
  // the shards are read one at a time and each one's tables added before the next is read; otherwise every table is read
  // first and sorted.
  auto pos_of = [&](const std::string& v) { auto p = d.pos.find(v); return p == d.pos.end() ? SIZE_MAX : p->second; };
  std::vector<size_t> todo;
  for (size_t k = 0; k < L.shards.size(); k++) if (!first || shards.count(k)) todo.push_back(k);
  std::vector<size_t> lo(L.shards.size(), SIZE_MAX), hi(L.shards.size(), 0);
  for (size_t i = first; i < d.runs.size(); i++)
    for (auto& e : d.runs[i].entries)
      if (e.shard < L.shards.size()) { lo[e.shard] = std::min(lo[e.shard], i); hi[e.shard] = std::max(hi[e.shard], i); }
  bool stream = !collect;
  for (size_t t = 1; t < todo.size() && stream; t++)
    if (lo[todo[t - 1]] != SIZE_MAX && lo[todo[t]] != SIZE_MAX && hi[todo[t - 1]] > lo[todo[t]]) stream = false;
  const bool sorted = L.shards.size() > 1;
  using TRecs = std::vector<syn::TRec>;
  auto by_run = [&](TRecs& rs) { std::stable_sort(rs.begin(), rs.end(), [&](const auto& a, const auto& b) { return pos_of(a.commit) < pos_of(b.commit); }); };
  auto add = [&](TRecs& rs) {
    for (auto& r : rs) {
      if (r.ok) add_record(g_kb, r.k, r.commit, (long)r.time);
      r.k = KRec();
      g_last_commit = r.commit;
    }
    TRecs().swap(rs);
  };
  TRecs recs, unnamed;  // unnamed: the tables of versions the directory does not name, added after every other
  size_t added = 0;     // streaming: the run of the last table added
  for (size_t k : todo) {
    TRecs mine;
    {
      std::string wire;
      syn::State st;
      std::vector<KRec> typed;
      if (!read_shard(L, k, wire)) { reason_impl("reset", ""); g_last_commit.clear(); return nullptr; }
      syn::g_typed_tables = &typed;  // its tables are read into typed records as they are decoded, never written as JSON
      const bool read = sources_of(wire, st);
      syn::g_typed_tables = nullptr;
      std::string().swap(wire);
      if (!read) { reason_impl("reset", ""); g_last_commit.clear(); return nullptr; }
      if (!syn::knowledge_typed(st, typed, mine, why, first ? &later : nullptr)) { reason_impl("reset", ""); g_last_commit.clear(); g_err = why; return nullptr; }
    }
    if (!stream) { for (auto& r : mine) recs.push_back(std::move(r)); continue; }
    if (sorted) {
      by_run(mine);
      size_t n = mine.size();
      while (n && pos_of(mine[n - 1].commit) == SIZE_MAX) n--;
      for (size_t i = n; i < mine.size(); i++) unnamed.push_back(std::move(mine[i]));
      mine.resize(n);
      // The directory said the shards' runs do not interleave; should a table say otherwise, load again reading every table first.
      if (n && pos_of(mine[0].commit) < added) return knowledge_load(true);
      if (n) added = pos_of(mine[n - 1].commit);
    }
    add(mine);
  }
  if (!stream) {
    if (sorted) by_run(recs);
    add(recs);
  }
  add(unnamed);
  g_kb_image_loads += from > 0;
  if (!windowed && from < d.runs.size()) kb_image_save(d, g_last_commit);
  g_known_branch = g_branch;
  std::string stats = reason_impl("stats", "");
  if (windowed) {
    g_window.on = true;
    g_window.from = w;
    g_window.runs = d.runs.size();
    g_window.indexed = indexed;
    for (size_t i = 0; i < d.runs.size(); i++) (i >= w ? g_window.bytes : g_window.total) += run_bytes(d.runs[i]);
    g_window.total += g_window.bytes;
    g_focus = store_focus;
    g_focus_reach = focus_json;
    if (!stats.empty() && stats.back() == '}')
      stats.insert(stats.size() - 1, ",\"window\":{\"runs\":" + std::to_string(d.runs.size() - w) + ",\"of_runs\":" + std::to_string(d.runs.size()) +
                                         ",\"bytes\":" + std::to_string(g_window.bytes) + ",\"of_bytes\":" + std::to_string(g_window.total) +
                                         ",\"indexed\":" + std::to_string(g_window.indexed) + "}");
  }
  return ret(stats);
}
const char* store_reason_load() { return knowledge_load(false); }
// The reasoner's window: the bytes of sources whose tables reasonLoad holds, the newest runs' (0: every run). Past it, an entity
// question also reads the shards the key index says name its entity, up to `statements` statements and `shards` shards (0:
// as they were).
void store_window(double bytes, int statements, int shards) {
  g_window_bytes = bytes > 0 ? (uint64_t)bytes : 0;
  if (statements > 0) g_focus_statements = (size_t)statements;
  if (shards > 0) g_focus_shards = (size_t)shards;
  g_focus_kb.reset();  // a focus read within other bounds
}

// Iterator over the first `limit` sources' latest registers by ref (register_json, without its table, with its number of
// versions; limit 0: every source). The directory says which shard holds each source, so only the shards holding the
// sources listed are read: a page lists the first few of a store of any size. Pull with store_next() until NULL. Returns
// the branch's number of sources, or -1.
int store_list_first(int limit) {
  iter_reset();
  if (!g_repo) { g_err = "store not open"; return -1; }
  std::string commit;
  Layout L;
  if (!layout_at("", L, commit)) return -1;
  std::shared_ptr<const Dir> dp = dir_shared(L);
  if (!dp) return -1;
  std::vector<const std::string*> refs;
  for (auto& kv : dp->latest) refs.push_back(&kv.first);
  const size_t n = limit > 0 ? std::min(refs.size(), (size_t)limit) : refs.size();
  auto by_ref = [](const std::string* a, const std::string* b) { return *a < *b; };
  std::partial_sort(refs.begin(), refs.begin() + n, refs.end(), by_ref);
  std::map<size_t, std::unordered_set<std::string>> want;  // shard -> the sources listed in it
  for (size_t i = 0; i < n; i++) want[dp->latest.at(*refs[i]).shard].insert(*refs[i]);
  std::map<std::string, std::string> rows;  // a source is in one shard: each shard's latest registers, a shard at a time
  for (auto& w : want) {
    if (w.first >= L.shards.size()) continue;
    std::string wire;
    syn::State st;
    if (!read_shard(L, w.first, wire) || !sources_of(wire, st)) return -1;
    std::map<std::string, const syn::Item*> latest;
    std::map<std::string, size_t> versions;  // each source's versions, counted on the same pass: log(ref) need not walk them again
    each_register(st, [&](const std::string&, const syn::Item& it) {
      const std::string r = ref_of(it.ops[0]);
      if (w.second.count(r)) { latest[r] = &it; versions[r]++; }
    });
    for (auto& kv : latest) {
      std::string j = syn::register_json(*kv.second, false);
      j.insert(j.size() - 1, ",\"versions\":" + std::to_string(versions[kv.first]));
      rows[kv.first] = std::move(j);
    }
  }
  for (auto& kv : rows) g_it_rows.push_back(std::move(kv.second));
  return (int)std::min<size_t>(refs.size(), INT_MAX);
}
// Every source's latest register, by ref (store_list_first(0)).
int store_list_begin() { return store_list_first(0) < 0 ? -1 : 0; }

// Iterator over the versions of a ref, newest first, as "<version> <unix time>".
int store_log_begin(const char* ref) {
  iter_reset();
  if (!g_repo) { g_err = "store not open"; return -1; }
  const std::string r = ref ? ref : "";
  syn::State st;
  if (!shard_sources(r, st)) return -1;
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
// One commit's program: its commit, layout and directory (its shards are read as they are needed).
struct Prog {
  git_oid id{};
  Layout L;
  Dir d;
};
bool prog_of(const git_oid* id, Prog& p) {
  git_commit* c = nullptr;
  git_tree* t = nullptr;
  p = Prog();
  p.id = *id;
  const bool ok = git_commit_lookup(&c, g_repo, id) == 0 && git_commit_tree(&t, c) == 0 && layout_of(t, p.L) && dir_of(p.L, p.d);
  if (!ok && g_err.empty()) fail("commit");
  git_tree_free(t); git_commit_free(c);
  return ok;
}
// Each source's latest SHA-1 among a directory's runs from `from` (and, with upto, before it), by ref.
std::map<std::string, std::string> latest_in(const Dir& d, size_t from, size_t upto = SIZE_MAX) {
  std::map<std::string, std::string> m;
  for (size_t r = from; r < d.runs.size() && r < upto; r++)
    for (auto& e : d.runs[r].entries) m[e.ref] = e.sha1;
  return m;
}
// How many runs two directories begin with alike (the same versions, in the same order).
size_t shared_runs(const Dir& x, const Dir& y) {
  size_t k = 0;
  while (k < x.runs.size() && k < y.runs.size() && x.runs[k].version == y.runs[k].version) k++;
  return k;
}

// What merging `name` into HEAD would do. The base is git's merge base and its directory's runs (its versions); when the base
// holds no program (branches migrated one at a time), the runs the two directories share. The three sides are compared by
// their directories, so no shard is read for it. Fills the reasoner: main = HEAD's knowledge, fork = that plus the branch's
// statement tables since the base (read from the branch's shards that hold them), so fork.* ops explore the counterfactual
// afterwards.
struct WhatIf {
  git_oid main{}, tip{}, base{};
  size_t ahead = 0, behind = 0, base_runs = 0;
  Prog pm, pt;
  std::map<size_t, std::set<std::string>> take;  // by the branch's shard: the sources whose latest register there the merge takes
  size_t taken = 0;
  std::vector<std::string> sources, conflicts;   // refs the branch changes; refs changed differently on both sides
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
  // The branch's versions since the base are its runs after those it shares with the base's directory (all of the base's when
  // the branch grew from it). When the base holds no program, the runs the two directories share stand for it.
  w.base_runs = pb.L.has ? shared_runs(pb.d, w.pt.d) : shared_runs(w.pm.d, w.pt.d);
  const size_t b = w.base_runs;
  // Each source's latest version (by SHA-1) at the base, on the branch and on main, compared three ways. Main need not hold
  // the base's runs: a merge adds its own run, so a branch merged before is compared by what main holds.
  const auto at_base = pb.L.has ? latest_in(pb.d, 0) : latest_in(w.pt.d, 0, b), on_branch = latest_in(w.pt.d, b), on_main = latest_in(w.pm.d, 0);
  for (auto& [ref, sha] : on_branch) {
    auto was = at_base.find(ref);
    auto m = on_main.find(ref);
    const std::string base_sha = was == at_base.end() ? "" : was->second, main_sha = m == on_main.end() ? "" : m->second;
    if (base_sha == sha) continue;  // changed and changed back: not part of the merge
    w.sources.push_back(ref);
    if (main_sha == sha) continue;  // main has it: the same change, or merged before
    if (main_sha == base_sha) { w.take[w.pt.d.find(ref)->shard].insert(ref); w.taken++; }  // only the branch changed it
    else w.conflicts.push_back(ref);
  }

  // Reasoner: main truth, then a fork with the branch's versions (in history order) on top.
  if (!store_reason_load()) return false;
  const std::string main_last = g_last_commit;
  const long main_seq = g_kb.seq;
  reason_impl("fork", "");
  {
    std::set<std::string> changed(w.sources.begin(), w.sources.end()), since;
    std::set<size_t> shards;  // the branch's shards those versions are in
    for (size_t r = b; r < w.pt.d.runs.size(); r++) {
      since.insert(w.pt.d.runs[r].version);
      for (auto& e : w.pt.d.runs[r].entries) if (changed.count(e.ref)) shards.insert(e.shard);
    }
    syn::Recs recs;
    std::string why;
    for (size_t k : shards) {
      if (k >= w.pt.L.shards.size()) continue;
      std::string wire;
      syn::State st, picked;
      if (!read_shard(w.pt.L, k, wire) || !sources_of(wire, st)) return false;
      each_register(st, [&](const std::string& key, const syn::Item& it) {
        if (since.count(it.ops[0].s[1]) && changed.count(ref_of(it.ops[0]))) picked.emplace(key, it);
      });
      st.clear();
      if (!syn::knowledge_records(picked, recs, why)) { g_err = why; return false; }
    }
    if (shards.size() > 1)
      std::stable_sort(recs.begin(), recs.end(), [&](const auto& x, const auto& y) {
        auto px = w.pt.d.pos.find(x.second.first), py = w.pt.d.pos.find(y.second.first);
        return (px == w.pt.d.pos.end() ? SIZE_MAX : px->second) < (py == w.pt.d.pos.end() ? SIZE_MAX : py->second);
      });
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
           ",\"tip\":" + q(version_at(&w.tip)) + ",\"base_segments\":" + std::to_string(w.base_runs) + ",\"ahead\":" + std::to_string(w.ahead) +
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
  else {
    // The registers it takes, a branch shard at a time (each replayed: their statements are found in its meanings' ledgers),
    // then each routed on main and grouped by main's shard.
    bool ok = true;
    Dir dm = w.pm.d;
    std::map<size_t, std::vector<syn::Grower::RegIn>> into;  // main's shard -> the registers it takes
    syn::DirRun run;
    for (auto& [k, refs] : w.take) {
      if (!ok) break;
      std::string wire;
      syn::State full;
      std::map<std::string, std::string> last;  // ref -> the key of its latest register in the shard
      std::vector<syn::Grower::RegIn> regs;
      ok = k < w.pt.L.shards.size() && read_shard(w.pt.L, k, wire) && state_of(wire, full);
      wire.clear();
      if (!ok) break;
      each_register(full, [&](const std::string& key, const syn::Item& it) { const std::string r = ref_of(it.ops[0]); if (refs.count(r)) last[r] = key; });
      std::set<std::string> keys;
      for (auto& kv : last) keys.insert(kv.second);
      ok = syn::registers_of(full, [&](const std::string& key, const mm::Ins&) { return keys.count(key) > 0; }, regs, why);
      full.clear();
      if (!ok) { if (!why.empty()) g_err = why; break; }
      for (auto& r : regs) {
        const mm::Ins& h = r.item.ops[0];
        const std::string ref = ref_of(h);
        const size_t s = dm.route(ref);
        dm.stored(ref, s, h.s[3], (uint64_t)std::max<int64_t>(h.n[6], 0));
        into[s].push_back(std::move(r));
      }
    }
    std::vector<ShardAdd> adds;
    if (ok && !into.empty()) {
      id = version_id(version_of(cm), time, "merge " + name, version_at(&w.tip));
      run.version = id;
      for (auto& [s, regs] : into) {
        for (auto& r : regs) { const mm::Ins& h = r.item.ops[0]; run.entries.push_back({ref_of(h), h.s[3], (uint32_t)s, (uint64_t)std::max<int64_t>(h.n[6], 0)}); }
        if (!tip_at(cm, w.pm.L, s)) { ok = false; break; }
        const size_t before = g_tip.g.wire.size();
        mm::Classical classical;
        g_tip.g.open_commit(id, time);
        ok = g_tip.g.add_registers(regs, why);
        if (!ok) { g_err = why; g_tip.valid = false; break; }
        g_tip.g.close_commit();
        adds.push_back(ShardAdd{s, g_tip.g.wire.substr(0, 12), {g_tip.g.wire.substr(before)}});
        g_tip.valid = false;  // grown past main's head: valid again once committed (tip_moved)
      }
    }
    if (ok) {
      const std::string msg = std::string(kPrefix) + "merge " + name + "\n\n" + (id.empty() ? "" : "version: " + id + "\n") + "branch: " + name + "\nbase: " + version_at(&w.base) +
                              "\nsources:" + refs + "\nviolations: " + std::to_string(nv) + "\nforced: " + (force && nv ? "yes" : "no") + "\nanalyzer: " + kAnalyzerVersion + "\n";
      c = commit_layout("HEAD", {cm, ct}, w.pm.L, adds, dm, id.empty() ? nullptr : &run, msg, time);
      if (!adds.empty()) tip_moved(c);
      else if (!c.empty() && g_tip.valid && git_oid_equal(&g_tip.head, &w.main)) tip_moved(c);  // the same program: its tip holds
    }
    if (!ok && g_err.empty()) g_err = "the merge could not read the branch's program";
  }
  git_commit_free(cm); git_commit_free(ct);
  if (c.empty()) return nullptr;
  if (!store_reason_load()) return nullptr;
  return ret("{\"merged\":true,\"commit\":" + q(id.empty() ? version_at(&w.main) : id) + ",\"git\":" + q(c) + ",\"branch\":" + q(name) + ",\"sources\":" + jarr(w.sources) +
             ",\"taken\":" + std::to_string(w.taken) + ",\"forced\":" + (force && nv ? "true" : "false") + ",\"violations\":" + w.violations + "}");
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
// Imports a program onto the current branch: one the store could have written (format 4 to 6, synaptic-compact, the default
// codec, commit segments only, whole: with its statement tables), onto an empty branch or one whose program it extends. It
// is read and checked whole (frame, checksums, chain, every commit's state) first; then each segment the branch lacks is
// committed as its own commit, with its version's id and time. If a commit fails the branch is moved back to where it was.
const char* syn_import(const std::string& data) {
  std::string wire, why;
  syn::Container c;
  if (!syn::read_any(data, wire, why) || !syn::unframe(wire, c, why, false, false)) { g_err = why; return nullptr; }
  const syn::Codec want = syn::effective_codec(store_opt().codec);
  if (c.version < 4 || c.profile != syn::COMPACT || c.codec != want || !(c.flags & syn::F_DEFLATE))
    { g_err = "the store holds format 4 to 6 synaptic-compact programs compiled in full (" + syn::codec_json(want) + "): this one is format " + std::to_string(c.version) + " " +
              syn::profile_name(c.profile) + " " + syn::codec_json(c.codec); return nullptr; }
  if (c.apart) { g_err = "the program is its circuits without its statement tables (formats 5 and 6 keep them in frames of their own): the store keeps a program whole, to grow it"; return nullptr; }
  for (auto& s : c.segs) if (s.kind != syn::SEG_COMMIT) { g_err = "a program with what-if branch segments is not stored (its later commits are chained to them)"; return nullptr; }
  syn::Replay R;
  struct Head { std::string id; long long time; std::string msg; syn::DirRun run; };
  std::vector<Head> heads;  // each segment's version and time (its DIFF_BASE), its commit message and its directory run
  if (!syn::replay(wire, R, why, [&](const syn::Seg& g, const syn::State&, const syn::View&, bool) {
        if (g.ops.empty() || g.ops[0].op != syn::DIFF_BASE) return true;
        std::vector<const syn::Ins*> regs;
        for (auto& op : g.ops) if (syn::is_register(op)) regs.push_back(&op);
        const std::string first = regs.empty() ? "" : mm::unlex(regs.front()->s[0]), last = regs.empty() ? "" : mm::unlex(regs.back()->s[0]);
        heads.push_back({g.ops[0].s[1], g.ops[0].n[0], version_message(regs.size(), first, last, regs.empty() ? "" : regs.front()->s[3], g.ops[0].s[1]), {}});
        heads.back().run.version = g.ops[0].s[1];
        for (const syn::Ins* h : regs) heads.back().run.entries.push_back({ref_of(*h), h->s[3], 0, (uint64_t)std::max<int64_t>(h->n[6], 0)});
        return true;
      })) { g_err = why; return nullptr; }
  R = syn::Replay();
  if (heads.size() != c.segs.size()) { g_err = "a segment without its commit head"; return nullptr; }
  git_commit* head = nullptr; git_tree* tree = nullptr;
  Layout L;
  if (branch_at(&head, &tree, L) < 0) return nullptr;
  git_tree_free(tree);
  if (L.shards.size() > 1) { git_commit_free(head); g_err = "the branch has " + std::to_string(L.shards.size()) + " shards: a program is imported into a branch of one (merge it through a branch instead)"; return nullptr; }
  std::string have;
  Dir d;
  const bool read = (L.shards.empty() || read_shard(L, 0, have)) && dir_of(L, d);
  if (!read) { git_commit_free(head); return nullptr; }
  size_t from = L.shards.empty() ? 0 : L.shards[0].segs.size();
  const bool extends = have.empty() || (wire.size() >= have.size() && wire.compare(0, have.size(), have) == 0);
  if (!extends && have.compare(0, wire.size(), wire) == 0) from = c.segs.size();  // the branch has it all already
  else if (!extends) { git_commit_free(head); g_err = "the program is not the branch's: its segments differ from the branch's first " + std::to_string(from) + " (merge it through a branch instead)"; return nullptr; }
  RefGuard guard;
  size_t imported = 0;
  std::string last;
  for (size_t k = from; k < c.segs.size(); k++) {
    const std::string seg = wire.substr(c.segs[k].at, c.segs[k].bytes);
    const std::vector<const git_commit*> parents = head ? std::vector<const git_commit*>{head} : std::vector<const git_commit*>{};
    const std::string cid = (int)imported == g_import_fail_at ? (g_err = "failing as the test asked", std::string())
                                                               : commit_layout(cur_ref(), parents, L, {ShardAdd{0, wire.substr(0, 12), {seg}}}, d, &heads[k].run,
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
// A program checked against the branch, nothing changed: how many of its segments are the first ones of the branch's shard
// that shares the most with it (a shard at a time), and its passes in Classical and QPU Space compared (Parity). A segment is
// the branch's when its frame is (its chain digest names its tables frame by SHA-256): a program of circuits alone verifies
// as the whole one does.
std::string syn_verify(const std::string& data) {
  std::string wire, why, commit;
  syn::Container c;
  if (!syn::read_any(data, wire, why) || !syn::unframe(wire, c, why, false, false)) return "{\"error\":" + jquote(why) + "}";
  Layout L;
  if (!layout_at("", L, commit)) return "{\"error\":" + jquote(g_err) + "}";
  size_t shared = 0, shard = 0, branch_segs = 0;
  for (size_t k = 0; k < L.shards.size(); k++) {
    std::string have;
    syn::Container b;
    if (!read_shard(L, k, have, nullptr, false)) return "{\"error\":" + jquote(g_err) + "}";  // its frames: the tables are not compared
    if (!have.empty() && !syn::unframe(have, b, why, false, false)) return "{\"error\":" + jquote(why) + "}";
    size_t n = 0;
    const bool same_header = !have.empty() && wire.compare(0, 12, have, 0, 12) == 0;
    while (same_header && n < c.segs.size() && n < b.segs.size() && c.segs[n].digest == b.segs[n].digest && c.segs[n].bytes - c.segs[n].tframe == b.segs[n].bytes - b.segs[n].tframe) n++;
    if (k == 0 || n > shared) { shared = n; shard = k; branch_segs = b.segs.size(); }
  }
  const std::string run = syn::run_json("parity", wire, syn::Caps());
  const bool parity = run.size() > 13 && run.compare(run.size() - 13, 13, "\"match\":true}") == 0;
  const bool ok = shared == c.segs.size() && parity;
  return "{\"profile\":" + q(syn::profile_name(c.profile)) + ",\"segments\":" + std::to_string(c.segs.size()) + ",\"branch_segments\":" + std::to_string(branch_segs) +
         ",\"shard\":" + std::to_string(shard) + ",\"shards\":" + std::to_string(L.shards.size()) +
         ",\"shared\":" + std::to_string(shared) + ",\"is_branch\":" + (shared == c.segs.size() && shared == branch_segs ? "true" : "false") +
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
// base64 of the .synprog bytes, "shard", "shards"}, read from git as it is (nothing is compiled), or NULL on error. spec (JSON,
// every field optional): at (a version or commit the branch reaches; its head when absent); shard (which of the branch's
// shard programs; needed when it has more than one); strip (true: its circuits alone, its tables blobs not read: what loads
// and runs; a format 5 program's); profile, if given, synaptic-compact.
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
  Layout L;
  if (!layout_at(j.at("at").s, L, commit)) return nullptr;
  if (!L.has) { g_err = "the branch has no program yet: put a source first"; return nullptr; }
  const J& js = j.at("shard");
  if (js.t != 'd' && L.shards.size() > 1) { g_err = "the branch has " + std::to_string(L.shards.size()) + " shards: give shard (0 to " + std::to_string(L.shards.size() - 1) + ")"; return nullptr; }
  const double sd = js.t == 'd' ? js.d : 0;
  if (sd < 0 || sd != (double)(size_t)sd || (size_t)sd >= L.shards.size()) { g_err = "no shard " + num(sd) + " (the branch has " + std::to_string(L.shards.size()) + ")"; return nullptr; }
  const size_t shard = (size_t)sd;
  const bool strip = j.at("strip").t == 'b' && j.at("strip").d != 0;
  if (j.at("strip").t != 'n' && j.at("strip").t != 'b') { g_err = "strip is true or false"; return nullptr; }
  if (!read_shard(L, shard, wire, nullptr, !strip)) return nullptr;
  if (strip && wire.size() > 4 && (uint8_t)wire[4] < 5) { g_err = "shard " + std::to_string(shard) + " is a format " + std::to_string((uint8_t)wire[4]) + " program: its statement tables are in its sources parts (only format 5 and later set them apart)"; return nullptr; }
  syn::Shape sh;
  if (!syn::shape_of(wire, sh, why)) { g_err = why; return nullptr; }
  const std::string tel = syn::telemetry(wire, sh, nullptr), env = syn::envelope(wire, tel, sh.c.profile);
  git_oid id;
  const std::string version = git_oid_fromstr(&id, commit.c_str()) == 0 ? version_at(&id) : "";
  return ret(env.substr(0, env.size() - 1) + ",\"head\":" + q(version) + ",\"git\":" + q(commit) + ",\"shard\":" + std::to_string(shard) +
             ",\"shards\":" + std::to_string(L.shards.size()) + "}");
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
  Layout out;
  Dir d;  // the program's directory as it is made: where each source goes (by the shard budget), as a put would route it
  std::vector<uint64_t> bytes;  // each shard's program's size
  std::string last;
  size_t versions = 0, commits = 0;
  bool ok = true;
  git_commit* parent = head;
  git_commit_dup(&parent, head);
  g_tip = Tip();
  const bool read = v1::each(head, tree, [&](std::vector<mm::Version>& vs) {
    std::string id = vs.front().commit;
    const long long time = vs.front().time > 0 ? vs.front().time : now_time();
    if (id.empty()) id = version_id(last, time, vs.front().ref, vs.front().has_source ? rec::sha1_hex(vs.front().source) : std::string(40, '0'));
    std::map<size_t, std::vector<const mm::Version*>> grp;  // by shard
    std::vector<uint64_t> size(vs.size());
    for (size_t i = 0; i < vs.size(); i++) {
      mm::Version& v = vs[i];
      v.commit = id; v.time = time;
      size[i] = v.has_source ? v.source.size() : 0;
      const size_t s = d.route(v.ref);
      d.stored(v.ref, s, "", size[i]);  // its SHA-1 once compiled
      grp[s].push_back(&v);
    }
    syn::DirRun run;
    run.version = id;
    std::vector<ShardAdd> adds;
    std::string first_sha1;
    for (auto& [s, vg] : grp) {
      if (!tip_at(parent, out, s)) { ok = false; return false; }
      const size_t before = g_tip.g.wire.size();
      { mm::Classical classical; g_tip.g.add(vg, true); }
      for (const mm::Version* v : vg) {
        const std::string sha1 = g_tip.g.sha1_of[v->ref];
        d.latest[v->ref].sha1 = sha1;
        run.entries.push_back({v->ref, sha1, (uint32_t)s, size[v - vs.data()]});
        if (v == &vs.front()) first_sha1 = sha1;
      }
      adds.push_back(ShardAdd{s, g_tip.g.wire.substr(0, 12), {g_tip.g.wire.substr(before)}});
      if (bytes.size() <= s) bytes.resize(s + 1, 0);
      bytes[s] = g_tip.g.wire.size();
      g_tip.valid = false;  // grown past the parent: valid again once committed
    }
    versions += vs.size();
    const std::string c = commit_layout(cur_ref(), {parent}, out, adds, d, &run, version_message(vs.size(), vs.front().ref, vs.back().ref, first_sha1, id), time);
    tip_moved(c);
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
    last = id;
    vs.clear();
    release_memory();
    return true;
  });
  git_commit_free(parent);
  git_tree_free(tree); git_commit_free(head);
  if (!read || !ok) { if (g_err.empty()) g_err = "the 1.x history could not be read"; guard.restore(); return nullptr; }
  uint64_t total = 0;
  for (uint64_t x : bytes) total += x;
  return ret("{\"versions\":" + std::to_string(versions) + ",\"commits\":" + std::to_string(commits) + ",\"head\":" + q(last) + ",\"bytes\":" + std::to_string(total) +
             ",\"shards\":" + std::to_string(bytes.size()) +
             ",\"from\":" + q(from) + "}");
}
}  // extern "C"

// ---- the chain: the writer's key, trust and verification ----
namespace {
std::string trimmed(const char* s) {
  std::string x = s ? s : "";
  const size_t a = x.find_first_not_of(" \t\r\n"), z = x.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? "" : x.substr(a, z - a + 1);
}
// The chain digests of a shard's header and every segment in turn, as git holds them (out[n]: after n segments).
bool shard_chain(const Blobs& b, std::vector<std::string>& out) {
  out.clear();
  std::string blob;
  if (!read_blob(&b.header, blob)) return false;
  out.push_back(shard_start(blob));
  for (auto& o : b.segs) {
    if (!read_blob(&o, blob)) return false;
    out.push_back(shard_next(out.back(), blob));
  }
  return true;
}
}  // namespace

extern "C" {
// Signs every directory run this process writes from now on with the Ed25519 key whose seed is `seed_hex` (64 hex digits);
// "" or NULL: runs are unsigned. Returns 0, or -1 for a key that is not 64 hex digits.
int store_sign_with(const char* seed_hex) {
  const std::string h = trimmed(seed_hex);
  if (h.empty()) { g_sign_seed.clear(); g_sign_pub.clear(); return 0; }
  const std::string seed = crypto::unhex(h);
  if (seed.size() != 32) { g_err = "a signing key is 64 hex digits (an Ed25519 seed)"; return -1; }
  g_sign_seed = seed;
  g_sign_pub = crypto::ed25519_public(seed);
  return 0;
}
// The public key runs are signed with, in hex ("" when they are unsigned).
const char* store_signer() { return ret(crypto::hex(g_sign_pub)); }
// The public keys (hex, separated by commas, spaces or newlines) trusted to sign directory runs and native images; "" trusts
// none but the writer's own. Returns 0, or -1 (and trusts none) for a key that is not 64 hex digits.
int store_trust(const char* keys) {
  g_trust.clear();
  std::string k;
  const std::string s = (keys ? keys : std::string()) + ",";
  for (char c : s) {
    if (c != ',' && c != ' ' && c != '\n' && c != '\t' && c != '\r') { k += c; continue; }
    if (k.empty()) continue;
    const std::string pk = crypto::unhex(k);
    if (pk.size() != 32) { g_trust.clear(); g_err = "a trusted key is 64 hex digits (an Ed25519 public key): " + k; return -1; }
    g_trust.insert(pk);
    k.clear();
  }
  return 0;
}
// A new Ed25519 key: {"seed": its 64 hex digits (secret: what store_sign_with takes), "public": 64 hex digits}.
const char* store_keygen() {
  const std::string seed = crypto::random_bytes(32);
  if (seed.size() != 32) { g_err = "no random source"; return nullptr; }
  return ret("{\"seed\":" + q(crypto::hex(seed)) + ",\"public\":" + q(crypto::hex(crypto::ed25519_public(seed))) + "}");
}
// Checks the current branch's chain whole: each run's link to the one before it (the directory is read with them checked),
// each signature, and every shard's blobs against every chain digest a run recorded for them, the last one with as many
// segments as the shard holds. opts (JSON, optional): require_signed (every run signed: none before the chain began). With trusted keys (store_trust,
// and the writer's own), a run signed by another key is a problem too. Returns {ok, root (the last run's link), runs,
// chain_from (the genesis run, from 1; 0: no chain yet), signed, unsigned (runs: either), signers [{key, runs, trusted}], shards,
// segments, problems}, or NULL (store_error) when the branch cannot be read.
const char* store_chain_verify(const char* opts) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  bool require_signed = false;
  const std::string text = opts ? opts : "";
  if (!trimmed(opts).empty()) {
    Parser p(text);
    const J o = p.all();
    if (!p.ok || o.t != 'o') { g_err = "chain verify: options are a JSON object"; return nullptr; }
    require_signed = o.at("require_signed").t == 'b' && o.at("require_signed").d;
  }
  git_commit* head = nullptr;
  git_tree* tree = nullptr;
  Layout L;
  if (branch_at(&head, &tree, L) < 0) return nullptr;
  git_tree_free(tree);
  git_commit_free(head);
  std::vector<std::string> problems;
  Dir d;
  const bool read = dir_of(L, d);
  if (!read) problems.push_back(g_err);
  std::set<std::string> trusted = g_trust;
  if (!g_sign_pub.empty()) trusted.insert(g_sign_pub);
  size_t chain_from = 0, nsigned = 0, nunsigned = 0, segments = 0;
  std::map<std::string, std::pair<size_t, bool>> signers;  // key -> runs, trusted
  std::map<size_t, std::vector<std::pair<size_t, syn::DirShard>>> records;  // shard -> (run, what it recorded), in order
  for (size_t i = 0; read && i < d.runs.size(); i++) {
    const syn::DirRun& r = d.runs[i];
    const syn::DirBlock& b = r.block;
    const std::string name = "run " + std::to_string(i + 1) + " (version " + r.version + ")";
    if (!b.has) {
      nunsigned++;
      if (require_signed) problems.push_back(name + " is before the chain began: not signed");
      continue;
    }
    if (b.genesis) chain_from = i + 1;
    for (auto& s : b.shards) records[s.shard].push_back({i + 1, s});
    if (b.sig.empty()) {
      nunsigned++;
      if (require_signed) problems.push_back(name + " is not signed");
      continue;
    }
    if (!crypto::ed25519_verify(b.signer, syn::dir_signed(r), b.sig)) { problems.push_back(name + ": its signature does not verify (the run was changed, or forged)"); continue; }
    nsigned++;
    const bool ok = trusted.count(b.signer) > 0;
    auto& sg = signers[b.signer];
    sg.first++;
    sg.second = ok;
    if (!trusted.empty() && !ok) problems.push_back(name + " is signed by a key not trusted: " + crypto::hex(b.signer));
  }
  if (read && d.chained) {
    for (size_t k = 0; k < L.shards.size(); k++) {
      if (!L.shards[k].has) continue;
      const std::string name = "shard " + std::to_string(k);
      auto it = records.find(k);
      if (it == records.end()) { problems.push_back(name + " is not in the chain"); continue; }
      std::vector<std::string> chain;
      if (!shard_chain(L.shards[k], chain)) { problems.push_back(name + ": " + g_err); continue; }
      segments += chain.size() - 1;
      for (auto& rec : it->second) {
        if (rec.second.segs >= chain.size()) {
          problems.push_back(name + ": run " + std::to_string(rec.first) + " records " + std::to_string(rec.second.segs) + " segments, the shard holds " + std::to_string(chain.size() - 1));
          break;
        }
        if (chain[rec.second.segs] != rec.second.digest) {
          problems.push_back(name + ": its first " + std::to_string(rec.second.segs) + " segments are not those run " + std::to_string(rec.first) + " recorded (the program was changed)");
          break;
        }
      }
      if (it->second.back().second.segs + 1 < chain.size())
        problems.push_back(name + " holds " + std::to_string(chain.size() - 1 - it->second.back().second.segs) + " segments after the chain's last record of it");
    }
    for (auto& kv : records)
      if (kv.first >= L.shards.size() || !L.shards[kv.first].has) problems.push_back("shard " + std::to_string(kv.first) + " is in the chain but not in the branch");
  }
  std::string sj = "[";
  for (auto& kv : signers)
    sj += std::string(sj.size() > 1 ? "," : "") + "{\"key\":" + q(crypto::hex(kv.first)) + ",\"runs\":" + std::to_string(kv.second.first) +
          ",\"trusted\":" + (trusted.empty() ? "null" : kv.second.second ? "true" : "false") + "}";
  sj += "]";
  return ret("{\"ok\":" + std::string(problems.empty() ? "true" : "false") + ",\"root\":" + q(d.links.empty() || !d.chained ? "" : crypto::hex(d.links.back())) +
             ",\"runs\":" + std::to_string(d.runs.size()) + ",\"chain_from\":" + std::to_string(chain_from) + ",\"signed\":" + std::to_string(nsigned) +
             ",\"unsigned\":" + std::to_string(nunsigned) + ",\"signers\":" + sj + ",\"shards\":" + std::to_string(L.shards.size()) +
             ",\"segments\":" + std::to_string(segments) + ",\"problems\":" + jarr(problems) + "}");
}
}  // extern "C"

#ifdef MEANING_OPFS
// The browser's on-disk storage (the origin private file system) as a directory: the threaded build links WasmFS, whose OPFS
// backend must be made off the browser's main thread (its proxy thread is spawned and waited for), so store_opfs_begin starts
// a thread that makes it and mounts it at `path`, and the page polls store_opfs_state: 0 not begun, 1 mounting, 2 mounted,
// -1 failed. Files under `path` then live on disk, not in memory; each file call from the main thread is carried out by that
// proxy thread while the caller waits.
#include <emscripten/wasmfs.h>
#include <pthread.h>
namespace {
std::atomic<int> g_opfs_state{0};
char g_opfs_path[256];
void* opfs_mount(void*) {
  backend_t b = wasmfs_create_opfs_backend();
  int rc = b ? wasmfs_create_directory(g_opfs_path, 0777, b) : -1;
  g_opfs_state.store(rc == 0 ? 2 : -1, std::memory_order_release);
  return nullptr;
}
}  // namespace
extern "C" {
int store_opfs_begin(const char* path) {
  int was = 0;
  if (strlen(path) >= sizeof g_opfs_path || !g_opfs_state.compare_exchange_strong(was, 1)) return was ? was : -1;
  strcpy(g_opfs_path, path);
  pthread_t t;
  if (pthread_create(&t, nullptr, opfs_mount, nullptr) != 0) { g_opfs_state.store(-1); return -1; }
  pthread_detach(t);
  return 1;
}
int store_opfs_state() { return g_opfs_state.load(std::memory_order_acquire); }
}  // extern "C"
#endif
