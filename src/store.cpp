// Git-repo store for meaning records on libgit2, compiled to WebAssembly together with the analyzer (see build.sh).
// Each source ref maps to two files named by hash(ref): <h>.src holds the raw source as given, <h>.json its analysis.
// A version of a source is a commit that changed the source itself. Re-analysing stored sources (store_reanalyze) commits new
// analyses without creating versions, so an analyzer upgrade never looks like an edit. Repositories written before .src files
// existed keep working: a record's source.hash identifies its source, and putting the same source again stores the .src file.
// The C API is incremental so the JS wrapper can stream: put as begin/chunk/end, list and log as pull iterators.
// Counterfactuals are git branches (refs/heads/<name>): store_use selects the branch every other call acts on ("" is HEAD,
// main truth), store_whatif previews what merging a branch into HEAD would change in meaning (semantic diff, the violations
// it would introduce, the impact on what it touches, sources edited on both sides), and store_merge makes the merge commit
// only when that preview is clean (or forced). History is read along first parents, so a merge is one version per source.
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
std::string g_last_commit;  // the newest commit store_reason_load added a version from ("" none)
std::string g_err, g_ret;  // g_ret backs every returned pointer until the next call

// put state
std::string g_put_ref, g_put_buf;
bool g_putting = false, g_importing = false;  // store_put_chunk feeds a put, or a snapshot being imported
long long g_time = 0;  // commit time for the next commits (a snapshot's import replays each version's time); 0 = now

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

std::string hexof(const git_oid* id) { char h[GIT_OID_MAX_HEXSIZE + 1]; git_oid_tostr(h, sizeof h, id); return h; }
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

// Commits the treebuilder's tree on the current branch. Returns the commit id, "unchanged" if the tree equals HEAD's, or NULL on error.
const char* commit_tree(git_treebuilder* tb, git_commit* head, git_tree* head_tree, const std::string& msg) {
  git_oid tree_oid, commit_oid;
  if (git_treebuilder_write(&tree_oid, tb) < 0) { fail("tree"); return nullptr; }
  if (head_tree && git_oid_equal(&tree_oid, git_tree_id(head_tree))) return ret("unchanged");
  git_tree* tree = nullptr;
  git_signature* sig = nullptr;
  const char* result = nullptr;
  const git_commit* parents[1] = {head};
  if (git_tree_lookup(&tree, g_repo, &tree_oid) < 0) fail("tree lookup");
  else if ((g_time > 0 ? git_signature_new(&sig, "meaning", "meaning@localhost", (git_time_t)g_time, 0) : git_signature_now(&sig, "meaning", "meaning@localhost")) < 0) fail("signature");
  else if (git_commit_create(&commit_oid, g_repo, cur_ref().c_str(), sig, sig, nullptr, msg.c_str(), tree, head ? 1 : 0, parents) < 0) fail("commit");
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
// Stores `raw` as the source of `ref` on the current branch (see store_put_end).
const char* put_source(const std::string& ref, const std::string& raw) {
  const std::string base = base_for(ref), src_hash = hash(raw);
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
      if (insert(tb, base + ".src", &src_id) && commit_tree(tb, head, head_tree, kPrefix + ref + " (stored source)\n\nhash: " + src_hash + "\n"))
        result = ret("unchanged");
    } else if (insert(tb, base + ".src", &src_id) && insert(tb, base + ".json", analyze_impl(raw, ref)))
      result = commit_tree(tb, head, head_tree, kPrefix + ref + "\n\nhash: " + src_hash + "\nanalyzer: " + kAnalyzerVersion + "\n");
  }
  git_treebuilder_free(tb); git_tree_free(head_tree); git_commit_free(head);
  return result;
}

// ---- streaming ingest into the store ----
// What an ingest stored, one per part, once its commit is made.
struct Ingested {
  std::string ref, part_ref, commit;  // commit: "" for a part whose source the branch already held (unchanged)
  size_t doc = 0, index = 0;
  uint64_t base_offset = 0, base_line = 1, bytes = 0;
  bool last = false;
  cap::Capsule capsule;  // cap::build(commit, time, record): the capsule store_capsules gives for this version
};
// Documents streamed into the current branch (src/stream.cpp cuts and analyses them part by part). Each part becomes a version
// of its own ref (the document's, or ref#pNNNNN when it was cut): its bytes as <h>.src and its record as <h>.json, the files
// a put of that part writes. The blobs are written as the parts come; the parts are committed together each time
// commit_bytes of their text is pending, and when the ingest ends. So the tree (one flat tree of every source) is written
// once per commit, never once per part. A commit's capsules are made once its id and time are known, from the records
// read back from git a block at a time: an ingest holds a batch of parts, per pending part its refs and blob ids, and one
// block's records and capsules.
class StoreIngest {
 public:
  StoreIngest(const stream::Options& o, uint64_t commit_bytes, std::function<void(const Ingested&)> on_part, std::function<void(const stream::Doc&)> on_doc = {})
      : commit_bytes_(commit_bytes ? commit_bytes : 1), on_part_(std::move(on_part)), on_doc_(std::move(on_doc)),
        in_(with_no_capsules(o), [this](const stream::Part& p) { part(p); }, [this](const stream::Doc& d) { doc(d); }) {}
  ~StoreIngest() { git_treebuilder_free(tb_); git_tree_free(head_tree_); git_commit_free(head_); }
  // Opens the current branch's tree for writing; false (g_err set) on error.
  bool begin() {
    if (!g_repo) { g_err = "store not open"; return false; }
    if (load_head(&head_, &head_tree_) < 0) return false;
    if (git_treebuilder_new(&tb_, g_repo, head_tree_) < 0) { fail("treebuilder"); return false; }
    bounded_heap();  // what a block frees goes back (see release_memory below)
    return ok_ = true;
  }
  void doc_begin(const std::string& ref) { in_.begin(ref); }
  void feed(const char* p, size_t n) { in_.feed(p, n); }
  void doc_end(const std::string& meta = "") { in_.end(meta); }
  // Every part analysed, stored and committed; false (g_err set) if a blob or commit could not be written.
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
  std::string head() const {
    if (!head_) return "";
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    git_oid_tostr(hex, sizeof hex, git_commit_id(head_));
    return hex;
  }

 private:
  struct Pending { Ingested x; git_oid record; bool stored = false; std::unique_ptr<stream::Doc> doc; };
  static stream::Options with_no_capsules(stream::Options o) { o.capsules = false; return o; }
  void part(const stream::Part& p) {
    if (!ok_) return;
    Pending q;
    q.x.ref = p.ref; q.x.part_ref = p.part_ref; q.x.doc = p.doc; q.x.index = p.index;
    q.x.base_offset = p.base_offset; q.x.base_line = p.base_line; q.x.bytes = p.text.size(); q.x.last = p.last;
    const std::string base = base_for(p.part_ref);
    if (pending_bases_.count(base)) commit();  // the same ref again: its earlier version is committed first
    if (!ok_) return;
    git_oid src;
    if (git_blob_create_from_buffer(&src, g_repo, p.text.data(), p.text.size()) < 0) { fail("blob"); ok_ = false; return; }
    const git_tree_entry* have = git_treebuilder_get(tb_, (base + ".src").c_str());
    if (have && git_oid_equal(git_tree_entry_id(have), &src)) unchanged_++;  // stored already: not a new version
    else if (!have && tree_source_hash(head_tree_, base) == hash(p.text)) {  // recorded before .src files existed: as a put does,
      if (!insert(tb_, base + ".src", &src)) { ok_ = false; return; }       // store the source and keep its analysis
      unchanged_++;
      touched_ = true;
    } else if (git_blob_create_from_buffer(&q.record, g_repo, p.record.data(), p.record.size()) < 0 || !insert(tb_, base + ".src", &src) ||
             !insert(tb_, base + ".json", &q.record)) { if (g_err.empty()) fail("blob"); ok_ = false; return; }
    else { q.stored = true; pending_bytes_ += p.text.size(); stored_++; pending_bases_.insert(base); }
    pending_.push_back(std::move(q));
    if (pending_bytes_ >= commit_bytes_) commit();
  }
  // A document's line follows its last part's: with it while that part waits for its commit, else at once.
  void doc(const stream::Doc& d) {
    if (!pending_.empty()) pending_.back().doc.reset(new stream::Doc(d));
    else if (on_doc_) on_doc_(d);
  }
  void commit() {
    if (pending_.empty()) return;
    std::string hex;
    long long time = 0;
    if (stored_ || touched_) {
      const std::string first = pending_.front().x.part_ref, last = pending_.back().x.part_ref;
      const char* r = commit_tree(tb_, head_, head_tree_, std::string(kPrefix) + "ingest " + std::to_string(stored_) + (stored_ == 1 ? " part" : " parts") + ": " + first +
                                                                (first == last ? "" : " .. " + last) + "\n\nanalyzer: " + kAnalyzerVersion + "\n");
      if (!r) { ok_ = false; return; }
      if (strcmp(r, "unchanged") != 0) {
        hex = r;
        git_oid id;
        git_commit* c = nullptr;
        git_tree* t = nullptr;
        if (git_oid_fromstr(&id, hex.c_str()) < 0 || git_commit_lookup(&c, g_repo, &id) < 0 || git_commit_tree(&t, c) < 0) {
          git_commit_free(c); fail("commit lookup"); ok_ = false; return;
        }
        git_commit_free(head_); git_tree_free(head_tree_);
        head_ = c; head_tree_ = t;
        time = (long long)git_commit_time(c);
        commits_.push_back(hex);
      }
    }
    // The capsules, a block at a time (as many as the stream analyses at once): records read back from git, then built in one
    // fused launch, handed on and dropped; the pages a block freed are handed back before the next.
    const size_t kBlock = std::max<size_t>(in_.batch(), 1);
    for (size_t a = 0; a < pending_.size() && ok_; a += kBlock) {
      const size_t z = std::min(pending_.size(), a + kBlock);
      std::vector<std::string> recs(z - a);
      for (size_t i = a; i < z; i++)
        if (pending_[i].stored && !hex.empty() && !read_blob(&pending_[i].record, recs[i - a])) { ok_ = false; break; }
      if (!ok_) break;
      actor::parallel_for(z - a, 1, [&](size_t b, size_t e) {
        for (size_t k = b; k < e; k++) {
          Pending& q = pending_[a + k];
          if (!q.stored || hex.empty()) continue;
          q.x.commit = hex;
          q.x.capsule = cap::build(hex, time, recs[k]);
        }
      });
      for (size_t i = a; i < z; i++) {
        on_part_(pending_[i].x);
        if (pending_[i].doc && on_doc_) on_doc_(*pending_[i].doc);
        // Handed on, so dropped: moved out and destroyed (assigning an empty capsule would copy into the old strings and
        // keep their buffers), so a commit holds one block's capsules at a time.
        { cap::Capsule gone = std::move(pending_[i].x.capsule); }
        pending_[i].doc.reset();
      }
      recs.clear(); recs.shrink_to_fit();
      release_memory();
    }
    pending_.clear();
    pending_bases_.clear();
    pending_bytes_ = 0;
    stored_ = 0;
    touched_ = false;
  }
  uint64_t commit_bytes_;
  std::function<void(const Ingested&)> on_part_;
  std::function<void(const stream::Doc&)> on_doc_;
  stream::Ingest in_;
  git_commit* head_ = nullptr;
  git_tree* head_tree_ = nullptr;
  git_treebuilder* tb_ = nullptr;
  std::vector<Pending> pending_;
  std::unordered_set<std::string> pending_bases_;  // the refs (their file names) the pending parts write
  uint64_t pending_bytes_ = 0;
  size_t stored_ = 0, unchanged_ = 0;
  bool touched_ = false;  // a pending part's source was added to its old analysis (no new version)
  std::vector<std::string> commits_;
  bool ok_ = false;
};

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
  g_branch.clear();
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

// Stores the buffered source and its analysis. Returns the commit id of the new version, "unchanged" if the source is the
// one already stored (whatever the analyzer would now say: see store_reanalyze), or NULL on error.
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
// unchanged, bytes, commits, head, peak_held, max_segment, commit_bytes, capsules: [{part, ref, doc, index, base_offset,
// base_line, bytes, commit, capsule_id, record_id}] (the first 1000), listed}, or NULL on error.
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
  g_ingest.reset(new StoreIngest(o, commit_bytes, [](const Ingested& x) {
    if (g_ingest_listed >= 1000) return;
    g_ingest_list += std::string(g_ingest_listed++ ? "," : "") + "{\"part\":" + q(x.part_ref) + ",\"ref\":" + q(x.ref) + ",\"doc\":" + std::to_string(x.doc) +
                     ",\"index\":" + std::to_string(x.index) + ",\"base_offset\":" + std::to_string(x.base_offset) + ",\"base_line\":" + std::to_string(x.base_line) +
                     ",\"bytes\":" + std::to_string(x.bytes) + ",\"commit\":" + (x.commit.empty() ? "null" : q(x.commit)) +
                     ",\"capsule_id\":" + (x.commit.empty() ? "null" : q(x.capsule.id)) + ",\"record_id\":" + (x.commit.empty() ? "null" : q(x.capsule.record_id)) + "}";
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
                        ",\"commit_bytes\":" + std::to_string(g_ingest_commit_bytes) + ",\"capsules\":[" + g_ingest_list + "],\"listed\":" + std::to_string(g_ingest_listed) + "}";
  g_ingest_list.clear();
  return ret(o);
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
  // Read every stored source (libgit2: this thread), analyze them all in one parallel kernel (one source per task; each
  // analysis runs its own kernels), then write the new records in tree order.
  struct Job { std::string base, raw, json, out; };
  std::vector<Job> jobs;
  for (size_t i = 0; ok && i < git_tree_entrycount(head_tree); i++) {
    const git_tree_entry* e = git_tree_entry_byindex(head_tree, i);
    const std::string name = git_tree_entry_name(e);
    if (!ends_with(name, ".src")) continue;
    const std::string base = name.substr(0, name.size() - 4);
    git_oid json_id;
    if ((!only.empty() && base != only) || !entry_id(head_tree, base + ".json", &json_id)) continue;
    Job j{base, "", "", ""};
    ok = read_blob(git_tree_entry_id(e), j.raw) && read_blob(&json_id, j.json);
    if (ok) jobs.push_back(std::move(j));
  }
  if (ok)
    actor::parallel_for(jobs.size(), 1, [&](size_t b, size_t e) {
      for (size_t i = b; i < e; i++) {
        Parser p(jobs[i].json);  // the ref as recorded ("source:<hash>" when it was put without one: analyze_impl gives the same result)
        jobs[i].out = analyze_impl(jobs[i].raw, p.val().at("source").at("ref").s);
      }
    });
  for (size_t i = 0; ok && i < jobs.size(); i++) { ok = insert(tb, jobs[i].base + ".json", jobs[i].out); n++; }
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

}  // extern "C"
namespace {
// Every version of every source on the current branch, oldest first (in commit order; tree order within a commit), each
// with its commit and time and the record it had: the last analysis the store held of it (for the latest version HEAD's,
// so re-analyses count; for an older one the record the next version replaced), with that record blob's id. A record no
// version accounts for (history that could not be read) comes last, without a commit. Sets g_last_commit.
// With `sources`, each version also carries the raw source its commit kept (micro-programs, src/mmprog.cpp).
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
bool history_of(git_commit* head, git_tree* head_tree, std::vector<HistRec>& out, bool sources, std::string& last) {
  return history_walk(head, head_tree, sources, last, [&](HistRec&& h) { out.push_back(std::move(h)); return true; });
}
bool collect_history(std::vector<HistRec>& out) {
  g_last_commit.clear();
  git_commit* head; git_tree* head_tree;
  const int rc = load_head(&head, &head_tree);
  if (rc < 0) return false;
  if (rc > 0) return true;  // an empty store
  const bool ok = history_of(head, head_tree, out, false, g_last_commit);
  git_tree_free(head_tree); git_commit_free(head);
  return ok;
}
}  // namespace
extern "C" {

// Replaces the reasoner's knowledge with the store's history (collect_history), so a reload reasons exactly as the
// session that made the commits did. Three stages: read every version's record from git (libgit2: this thread), parse them
// all in one parallel kernel, then add them to the reasoner in history order. Records are parsed once, here, with no JSON
// round trip through JS. Returns the reasoner's stats JSON.
const char* store_reason_load() {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  reason_impl("reset", "");
  std::vector<HistRec> loads;
  if (!collect_history(loads)) return nullptr;
  std::vector<J> recs(loads.size());
  actor::parallel_for(loads.size(), 16, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) { Parser p(loads[i].json); recs[i] = p.val(); } });
  for (size_t i = 0; i < loads.size(); i++) if (recs[i].t == 'o') add_record(g_kb, recs[i], loads[i].commit, (long)loads[i].time);
  return ret(reason_impl("stats", ""));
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
  if (git_reference_name_to_id(&head, g_repo, cur_ref().c_str()) != 0) {
    if (g_branch.empty()) return 0;
    g_err = "no such branch: " + g_branch;
    return -1;
  }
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
}  // extern "C"

// ---- counterfactual branches ----
namespace {
std::string jarr(const std::vector<std::string>& v) { std::string o = "["; for (size_t i = 0; i < v.size(); i++) o += (i ? "," : "") + q(v[i]); return o + "]"; }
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

// One source in a tree: its .src and .json blobs (zero oid when absent).
struct Group { git_oid src{}, json{}; bool has_src = false, has_json = false; };
bool same_group(const Group& a, const Group& b) {
  return a.has_src == b.has_src && a.has_json == b.has_json && (!a.has_src || git_oid_equal(&a.src, &b.src)) && (!a.has_json || git_oid_equal(&a.json, &b.json));
}
std::map<std::string, Group> groups(const git_tree* t) {
  std::map<std::string, Group> g;
  for (size_t i = 0; t && i < git_tree_entrycount(t); i++) {
    const git_tree_entry* e = git_tree_entry_byindex(t, i);
    const std::string n = git_tree_entry_name(e);
    if (ends_with(n, ".src")) { Group& x = g[n.substr(0, n.size() - 4)]; x.src = *git_tree_entry_id(e); x.has_src = true; }
    else if (ends_with(n, ".json")) { Group& x = g[n.substr(0, n.size() - 5)]; x.json = *git_tree_entry_id(e); x.has_json = true; }
  }
  return g;
}
// The sources whose files differ between two trees.
std::set<std::string> changed(const std::map<std::string, Group>& a, const std::map<std::string, Group>& b) {
  std::set<std::string> out;
  for (auto& [k, g] : a) { auto it = b.find(k); if (it == b.end() || !same_group(g, it->second)) out.insert(k); }
  for (auto& [k, g] : b) if (!a.count(k)) out.insert(k);
  return out;
}
std::string group_ref(const Group& g, const std::string& base) {  // the ref its record names (else its file name)
  std::string json;
  if (!g.has_json || !read_blob(&g.json, json)) return base;
  Parser p(json);
  J j = p.val();
  return j.t == 'o' && !j.at("source").at("ref").s.empty() ? j.at("source").at("ref").s : base;
}

// What merging `name` into HEAD would do. Fills the reasoner: main store = HEAD's history, fork = that plus the branch's
// versions since the merge base, so fork.* ops explore the counterfactual afterwards.
struct WhatIf {
  git_oid main{}, tip{}, base{};
  size_t ahead = 0, behind = 0;
  std::vector<std::string> take;              // file groups (hash(ref)) the merge takes from the branch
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
  git_commit *cm = nullptr, *ct = nullptr, *cb = nullptr;
  git_tree *tm = nullptr, *tt = nullptr, *tb = nullptr;
  bool ok = git_commit_lookup(&cm, g_repo, &w.main) == 0 && git_commit_lookup(&ct, g_repo, &w.tip) == 0 && git_commit_lookup(&cb, g_repo, &w.base) == 0 &&
            git_commit_tree(&tm, cm) == 0 && git_commit_tree(&tt, ct) == 0 && git_commit_tree(&tb, cb) == 0;
  std::set<std::string> on_branch;
  if (!ok) fail("trees");
  else {
    const auto gm = groups(tm), gt = groups(tt), gb = groups(tb);
    on_branch = changed(gb, gt);
    const auto on_main = changed(gb, gm);
    for (const std::string& k : on_branch) {
      const Group none;
      const Group& t = gt.count(k) ? gt.at(k) : none;
      const Group& m = gm.count(k) ? gm.at(k) : none;
      w.sources.push_back(group_ref(t.has_json ? t : gb.count(k) ? gb.at(k) : none, k));
      if (!on_main.count(k)) { w.take.push_back(k); continue; }
      if (same_group(t, m)) continue;  // both made the same change
      // Both changed it: the same source (re-analysed on either side) keeps main's record; a different source is a conflict.
      const bool same_src = t.has_src == m.has_src && (!t.has_src || git_oid_equal(&t.src, &m.src));
      if (!same_src) w.conflicts.push_back(w.sources.back());
    }
    std::sort(w.sources.begin(), w.sources.end());
    std::sort(w.conflicts.begin(), w.conflicts.end());
  }
  git_tree_free(tm); git_tree_free(tt); git_tree_free(tb); git_commit_free(cm); git_commit_free(ct); git_commit_free(cb);
  if (!ok) return false;

  // Reasoner: main truth, then a fork with the branch's versions (first parents, oldest first) on top.
  if (!store_reason_load()) return false;
  const std::string main_last = g_last_commit;
  const long main_seq = g_kb.seq;
  reason_impl("fork", "");
  git_revwalk* walk = nullptr;
  if (git_revwalk_new(&walk, g_repo) < 0 || git_revwalk_push(walk, &w.tip) < 0 || git_revwalk_hide(walk, &w.base) < 0) {
    git_revwalk_free(walk);
    fail("revwalk");
    return false;
  }
  git_revwalk_sorting(walk, GIT_SORT_TOPOLOGICAL | GIT_SORT_REVERSE);
  git_revwalk_simplify_first_parent(walk);
  {
    TreeCache tc;
    git_oid id;
    while (git_revwalk_next(&id, walk) == 0) {
      git_commit* c = nullptr;
      if (git_commit_lookup(&c, g_repo, &id) < 0) continue;
      const std::string hex = hexof(&id);
      const long time = (long)git_commit_time(c);
      commit_versions(c, tc, [&](const std::string& b, const git_oid* record, const git_oid*) {
        if (!on_branch.count(b)) return;  // changed and changed back: not part of the merge
        std::string json;
        if (!read_blob(record, json)) return;
        Parser p(json);
        J j = p.val();
        if (j.t == 'o') add_record(g_fork, j, hex, time);
      });
      git_commit_free(c);
    }
  }
  git_revwalk_free(walk);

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
    J a = pm.val(), b = pf.val();
    if (a.t != 'o' || b.t != 'o' || b.at("error").t == 's') continue;
    impact += std::string(n++ ? "," : "") + "{\"entity\":" + q(ent) + ",\"reached\":" + num(b.at("reached").d) + ",\"blast_radius\":" + num(b.at("blast_radius").d) +
              ",\"main_reached\":" + num(a.at("error").t == 's' ? 0 : a.at("reached").d) + ",\"main_blast_radius\":" + num(a.at("error").t == 's' ? 0 : a.at("blast_radius").d) + "}";
  }
  impact += "]";
  w.violations = reason_impl("violations", "");
  const bool mergeable = w.ahead > 0 && w.conflicts.empty() && w.violations == "[]";
  w.json = "{\"branch\":" + q(name) + ",\"into\":" + q(head_branch()) + ",\"base\":" + q(hexof(&w.base)) + ",\"main\":" + q(hexof(&w.main)) +
           ",\"tip\":" + q(hexof(&w.tip)) + ",\"ahead\":" + std::to_string(w.ahead) + ",\"behind\":" + std::to_string(w.behind) +
           ",\"sources\":" + jarr(w.sources) + ",\"conflicts\":" + jarr(w.conflicts) + ",\"diff\":" + reason_impl("fork.diff", main_last + "\tnow") +
           ",\"violations\":" + w.violations + ",\"resolved\":" + reason_impl("violations.resolved", "") + ",\"touched\":" + jarr(std::vector<std::string>(touched.begin(), touched.end())) +
           ",\"impact\":" + impact + ",\"mergeable\":" + (mergeable ? "true" : "false") + "}";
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

// Every branch as JSON: [{name, commit, head, ahead, behind}], ahead/behind counted against HEAD.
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
    rows.push_back({nm ? nm : "", "{\"name\":" + q(nm ? nm : "") + ",\"commit\":" + q(tip ? hexof(tip) : "") + ",\"head\":" + (git_branch_is_head(r) ? "true" : "false") +
                                      ",\"ahead\":" + std::to_string(ahead) + ",\"behind\":" + std::to_string(behind) + "}"});
    git_reference_free(r);
  }
  git_branch_iterator_free(it);
  std::sort(rows.begin(), rows.end());
  std::string o = "[";
  for (size_t i = 0; i < rows.size(); i++) o += (i ? "," : "") + rows[i].second;
  return ret(o + "]");
}

// Creates branch `name` at `from` (a branch, a commit id, or "" for HEAD). Returns its commit id, or NULL (an existing name,
// a bad name, an empty store).
const char* store_branch_create(const char* name, const char* from) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  const std::string n = name ? name : "", f = from ? from : "";
  if (!valid_branch(n)) { g_err = "bad branch name"; return nullptr; }
  git_oid at;
  if (f.empty()) { if (git_reference_name_to_id(&at, g_repo, "HEAD") != 0) { g_err = "empty store: put a source first"; return nullptr; } }
  else if (git_reference_name_to_id(&at, g_repo, ("refs/heads/" + f).c_str()) != 0) {
    git_object* o = nullptr;
    if (git_revparse_single(&o, g_repo, f.c_str()) < 0 || git_object_type(o) != GIT_OBJECT_COMMIT) { git_object_free(o); g_err = "unknown start: " + f; return nullptr; }
    at = *git_object_id(o);
    git_object_free(o);
  }
  git_commit* c = nullptr;
  git_reference* r = nullptr;
  const char* out = nullptr;
  if (git_commit_lookup(&c, g_repo, &at) < 0) fail("commit");
  else if (git_branch_create(&r, g_repo, n.c_str(), c, 0) < 0) { const int exists = git_error_last() && strstr(git_error_last()->message, "exists"); exists ? (void)(g_err = "branch exists: " + n) : (void)fail("branch"); }
  else out = ret(hexof(&at));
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
// source was edited differently on both sides, or, unless `force`, when the merge would introduce violations. Otherwise one
// commit with two parents (HEAD's tip, then the branch's) takes the branch's version of every source only it changed; its
// message records the gate. The reasoner is then reloaded from HEAD. Returns JSON, or NULL on error.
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
  git_commit *cm = nullptr, *ct = nullptr;
  git_tree *tm = nullptr, *tt = nullptr, *tree = nullptr;
  git_treebuilder* tb = nullptr;
  git_signature* sig = nullptr;
  git_oid tree_id, commit_id;
  const char* out = nullptr;
  bool ok = git_commit_lookup(&cm, g_repo, &w.main) == 0 && git_commit_lookup(&ct, g_repo, &w.tip) == 0 && git_commit_tree(&tm, cm) == 0 &&
            git_commit_tree(&tt, ct) == 0 && git_treebuilder_new(&tb, g_repo, tm) == 0;
  if (!ok) fail("merge");
  for (size_t i = 0; ok && i < w.take.size(); i++)
    for (const char* ext : {".src", ".json"}) {
      const std::string file = w.take[i] + ext;
      git_oid id;
      if (entry_id(tt, file, &id)) ok = insert(tb, file, &id);
      else if (git_treebuilder_get(tb, file.c_str())) ok = git_treebuilder_remove(tb, file.c_str()) == 0;
      if (!ok) break;
    }
  int nv = 0;
  { Parser p(w.violations); J v = p.val(); nv = v.t == 'a' ? (int)v.a.size() : 0; }
  std::string refs;
  for (auto& s : w.sources) refs += "\n  " + s;
  const std::string msg = std::string(kPrefix) + "merge " + name + "\n\nbranch: " + name + "\nbase: " + hexof(&w.base) + "\nsources:" + refs +
                          "\nviolations: " + std::to_string(nv) + "\nforced: " + (force && nv ? "yes" : "no") + "\nanalyzer: " + kAnalyzerVersion + "\n";
  const git_commit* parents[2] = {cm, ct};
  if (ok && git_treebuilder_write(&tree_id, tb) < 0) { fail("tree"); ok = false; }
  if (ok && git_tree_lookup(&tree, g_repo, &tree_id) < 0) { fail("tree lookup"); ok = false; }
  if (ok && git_signature_now(&sig, "meaning", "meaning@localhost") < 0) { fail("signature"); ok = false; }
  if (ok && git_commit_create(&commit_id, g_repo, "HEAD", sig, sig, nullptr, msg.c_str(), tree, 2, parents) < 0) { fail("commit"); ok = false; }
  git_signature_free(sig); git_tree_free(tree); git_treebuilder_free(tb); git_tree_free(tm); git_tree_free(tt); git_commit_free(cm); git_commit_free(ct);
  if (!ok) return nullptr;
  if (!store_reason_load()) return nullptr;
  out = ret("{\"merged\":true,\"commit\":" + q(hexof(&commit_id)) + ",\"branch\":" + q(name) + ",\"sources\":" + jarr(w.sources) +
            ",\"forced\":" + (force && nv ? "true" : "false") + ",\"violations\":" + w.violations + "}");
  return out;
}
}

// ---- portable snapshots: export / import ----
// A snapshot is JSON Lines: a header ({"format":"meaning-snapshot","version":1,...}), then every version of every source of
// the current branch in history order (the order store_reason_load replays), each {"ref","time","source"}: the source exactly
// as put, with its commit time. Text that is not valid UTF-8 goes as "source_base64" instead, so every byte survives.
// Analyses are not exported: they are derived, and importing re-analyses each version with this analyzer. Importing replays
// the versions as puts with their original times (a source already stored as is is unchanged), so history, supersessions
// and "what changed" survive, and the snapshot of an import is the snapshot that was imported. A snapshot is the same
// whichever build wrote it (wasm in the page, or the native CLI), so it moves knowledge between browsers, machines and git.
namespace {
constexpr const char* kSnapshotFormat = "meaning-snapshot";
constexpr int kSnapshotVersion = 1;  // also in reason("version")
const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string b64(const std::string& in) {
  std::string o;
  for (size_t i = 0; i < in.size(); i += 3) {
    const unsigned n = ((unsigned char)in[i] << 16) | (i + 1 < in.size() ? (unsigned char)in[i + 1] << 8 : 0) | (i + 2 < in.size() ? (unsigned char)in[i + 2] : 0);
    o += kB64[(n >> 18) & 63]; o += kB64[(n >> 12) & 63];
    o += i + 1 < in.size() ? kB64[(n >> 6) & 63] : '=';
    o += i + 2 < in.size() ? kB64[n & 63] : '=';
  }
  return o;
}
bool unb64(const std::string& in, std::string& out) {
  out.clear();
  unsigned acc = 0; int bits = 0;
  for (char c : in) {
    if (c == '=') break;
    const char* p = c ? strchr(kB64, c) : nullptr;
    if (!p) return false;
    acc = (acc << 6) | (unsigned)(p - kB64); bits += 6;
    if (bits >= 8) { bits -= 8; out += (char)((acc >> bits) & 0xFF); }
  }
  return true;
}
bool valid_utf8(const std::string& s) {
  for (size_t i = 0; i < s.size();) {
    const unsigned char c = (unsigned char)s[i];
    const int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
    if (n < 0 || i + n >= s.size() + (n == 0)) return false;
    for (int k = 1; k <= n; k++) if (((unsigned char)s[i + k] >> 6) != 2) return false;
    i += n + 1;
  }
  return true;
}
// The versions the branch already has, as "<base> <source hash> <time>": an import does not put them again, so importing the
// same knowledge twice, or into the store it came from, adds nothing.
bool versions_had(std::set<std::string>& have) {
  git_commit* head; git_tree* head_tree;
  const int rc = load_head(&head, &head_tree);
  if (rc < 0) return false;
  if (rc > 0) return true;
  const git_oid id = *git_commit_id(head);
  git_tree_free(head_tree); git_commit_free(head);
  if (!index_update(&id)) return false;
  for (auto& kv : g_vi.by_base)
    for (const Version& v : kv.second) have.insert(kv.first + " " + blob_source_hash(&v.record) + " " + std::to_string(v.time));
  return true;
}
// The branch's ref as an import found it. If a put fails midway, restore() moves the ref back (the commits already made stay
// in the object database, unreferenced), so a failed import leaves the branch, and every other branch, as it was.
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
    g_vi.built = false;  // the index may hold versions the ref no longer reaches
    g_err = err;
  }
};
// Tests set this to make the n-th put of an import fail (-1: never), to check the rollback.
int g_import_fail_at = -1;

std::string snapshot_header(const std::string& branch, const std::string& commit, size_t versions, size_t sources, int skipped) {
  return "{\"format\":" + q(kSnapshotFormat) + ",\"version\":" + std::to_string(kSnapshotVersion) + ",\"analyzer\":" + q(kAnalyzerVersion) + ",\"schema\":" + q(kSchemaVersion) +
         ",\"branch\":" + q(branch) + ",\"commit\":" + q(commit) + ",\"versions\":" + std::to_string(versions) + ",\"sources\":" + std::to_string(sources) +
         ",\"without_source\":" + std::to_string(skipped) + "}";
}

// ---- micro-programs (src/mmprog.cpp): the branch compiled to .mmprog bytecode, and a lossless-full program replayed onto it ----
std::string g_mm_base;  // the program store_mmprog_base was given: the base of the next delta export, or of a delta import

// Every version on the branch as of `at` (a commit the branch reaches; its head when empty), for a micro-program: in history
// order as collect_history reads them, each with its ref (from its record) and the raw source its commit kept. They are
// handed to fn one commit at a time (a version outside any commit is a group of its own), read from git just before and
// dropped after, so a branch of any size is compiled in the memory of its largest commit; fn returns false to stop.
// The commit `at` names on the branch (its head when empty), with its tree: 0, or 1 when the branch has no commits and `at` is
// empty (nothing to read), or -1 on error (g_err says why).
int commit_at(const std::string& at, git_commit** head, git_tree** head_tree) {
  const int rc = load_head(head, head_tree);
  if (rc < 0) return -1;
  if (rc > 0) { if (at.empty()) return 1; g_err = "the branch has no commits"; return -1; }
  if (!at.empty()) {
    git_object* o = nullptr;
    git_commit* c = nullptr;
    const bool found = git_revparse_single(&o, g_repo, at.c_str()) == 0 && git_commit_lookup(&c, g_repo, git_object_id(o)) == 0;
    const bool on = found && (git_oid_equal(git_commit_id(c), git_commit_id(*head)) || git_graph_descendant_of(g_repo, git_commit_id(*head), git_commit_id(c)) == 1);
    git_object_free(o); git_tree_free(*head_tree); git_commit_free(*head);
    if (!on) { git_commit_free(c); g_err = found ? "commit " + at + " is not on the branch" : "no such commit: " + at; return -1; }
    *head = c;
    if (git_commit_tree(head_tree, *head) < 0) { git_commit_free(*head); fail("tree"); return -1; }
  }
  return 0;
}
// The commit id `at` names ("" when the branch has no commits).
bool head_at(const std::string& at, std::string& head_hex) {
  git_commit* head; git_tree* head_tree;
  const int rc = commit_at(at, &head, &head_tree);
  head_hex.clear();
  if (rc != 0) return rc > 0;
  head_hex = hexof(git_commit_id(head));
  git_tree_free(head_tree); git_commit_free(head);
  return true;
}
bool mm_each(const std::string& at, std::string& head_hex, const std::function<bool(std::vector<mm::Version>&)>& fn) {
  git_commit* head; git_tree* head_tree;
  const int rc = commit_at(at, &head, &head_tree);
  if (rc != 0) return rc > 0;
  head_hex = hexof(git_commit_id(head));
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
  git_tree_free(head_tree); git_commit_free(head);
  if (!ok) return false;
  flush();
  return true;
}
// The same versions, all of them at once (what holds only a few: the page's branches, tests).
bool mm_versions(const std::string& at, std::vector<mm::Version>& out, std::string& head_hex) {
  return mm_each(at, head_hex, [&](std::vector<mm::Version>& g) { for (auto& v : g) out.push_back(std::move(v)); return true; });
}
// The branch's versions as a stream a compiler pulls more than once (each pass reads them from git again).
mm::Each branch_each(const std::string& at) {
  return [at](const std::function<bool(std::vector<mm::Version>&)>& fn) { std::string head; return mm_each(at, head, fn); };
}
// The branch's program as of `at` with the options of `spec` (see store_mmprog_export).
bool mm_program(const J& spec, const std::string& at, mm::Compiled& c) {
  mm::Options opt = mm::options_of(spec);
  opt.branch = g_branch.empty() ? head_branch() : g_branch;
  // The versions stream through the compiler a commit at a time, from the head `at` names.
  if (!head_at(at, opt.head)) return false;
  bool read = true;
  mm::Each each = [&](const std::function<bool(std::vector<mm::Version>&)>& fn) { std::string head; return read = mm_each(at, head, fn); };
  c = mm::compile(each, opt);
  return read;
}
// .mmprog bytes, their base64, or a micro-program's JSON envelope (single-line or pretty-printed); a snapshot is none of these.
bool is_mmprog(const std::string& d) {
  if (d.compare(0, 4, "MMPG") == 0 || d.compare(0, 6, "TU1QRw") == 0) return true;
  const std::string first = trim(d.substr(0, d.find('\n')));
  return first.find("\"format\":\"meaning-mmprog\"") != std::string::npos || (first == "{" && d.find("\"meaning-mmprog\"") != std::string::npos);
}
// A micro-program import (store_import_end hands it here). A delta is applied to its base first: the program store_mmprog_base
// was given, else the branch's own program (default options) when the delta was made from it. Only a lossless-full program
// carries the sources a version is stored as; the whole program is decoded and its checksums and digests checked before
// anything is stored, versions the branch already has are skipped (as for a snapshot), and if a put fails the branch is moved
// back to where it was.
const char* mm_import(const std::string& data) {
  const std::string base_text = std::move(g_mm_base);
  g_mm_base.clear();
  std::string wire, why;
  mm::Frame f;
  mm::Program p;
  if (!mm::read_any(data, wire, why) || !mm::unframe(wire, f, why)) { g_err = why; return nullptr; }
  const bool delta = f.flags & mm::F_DELTA;
  if (!delta) { if (!mm::decode(wire, p, why)) { g_err = why; return nullptr; } }
  else if (!base_text.empty()) { if (!mm::load(data, base_text, p, f, why)) { g_err = why; return nullptr; } }
  else {
    mm::Compiled own;
    if (!mm_program(J(), "", own)) return nullptr;
    if (!mm::apply(own.p, wire, p, why)) {
      g_err = "this is a delta program, and the branch's own program is not its base (" + why + "): import its base program first, or give it as the base";
      return nullptr;
    }
  }
  if (p.profile != mm::LOSSLESS)
    { g_err = "a micro-compact program cannot be imported into the store: it omits the verbatim source text a version is stored as (export lossless-full to move knowledge; a micro-compact program can still be inspected and re-executed)"; return nullptr; }
  mm::Expanded x;
  if (!mm::expand(p, x, why, false)) { g_err = why; return nullptr; }
  std::set<std::string> have;
  if (!versions_had(have)) return nullptr;
  RefGuard guard;
  int imported = 0, unchanged = 0, without = 0, verified = 0, puts = 0;
  std::string last;
  for (const mm::Rehydrated& r : x.caps) {
    if (!r.has_source) { without++; continue; }
    verified += r.has_record;  // its source re-analyses to the record its record_id names
    if (have.count(base_for(r.ref) + " " + hash(r.source) + " " + std::to_string(r.time))) { unchanged++; continue; }
    g_time = r.time > 0 ? r.time : 0;
    const char* c = puts++ == g_import_fail_at ? (g_err = "failing as the test asked", nullptr) : put_source(r.ref, r.source);
    g_time = 0;
    if (!c) { g_err = r.ref + ": " + g_err + " (nothing imported: the branch is as it was)"; guard.restore(); return nullptr; }
    if (std::string(c) == "unchanged") unchanged++;
    else { imported++; last = c; }
  }
  return ret("{\"imported\":" + std::to_string(imported) + ",\"unchanged\":" + std::to_string(unchanged) + ",\"versions\":" + std::to_string(x.caps.size()) +
             ",\"without_source\":" + std::to_string(without) + ",\"records_verified\":" + std::to_string(verified) + ",\"commit\":" + q(last) +
             ",\"from\":{\"format\":\"meaning-mmprog\",\"version\":" + std::to_string(f.version) + ",\"profile\":" + q(mm::profile_name(p.profile)) +
             ",\"delta\":" + (delta ? "true" : "false") + ",\"digest\":\"" + mm::hex16(mm::digest_of(p)) + "\",\"bytes\":" + std::to_string(wire.size()) +
             ",\"analyzer\":" + q(mm::meta(p.ins, "analyzer")) + ",\"branch\":" + q(mm::meta(p.ins, "branch")) + ",\"head\":" + q(mm::meta(p.ins, "head")) + "}}");
}

// ---- synaptic micro-programs (src/synaptic.cpp): the branch grown one segment per commit ----
std::string g_syn_base;  // the program store_synprog_base was given: the one the next store_synprog_export appends to

// .synprog bytes, their base64, or a synaptic program's JSON envelope.
bool is_synprog(const std::string& d) {
  if (d.compare(0, 4, "SYNP") == 0 || d.compare(0, 6, "U1lOUA") == 0) return true;
  const std::string first = trim(d.substr(0, d.find('\n')));
  return first.find("\"format\":\"meaning-synprog\"") != std::string::npos || (first == "{" && d.find("\"meaning-synprog\"") != std::string::npos);
}
// A synaptic program import (store_import_end hands it here). The whole program is replayed and checked (frame, checksums,
// chain, every commit's state and fuses) before anything is stored; then each capsule of its head whose source the branch
// does not have yet is put with its time, in commit order (a re-import stores nothing), and if a put fails the branch is
// moved back to where it was. Branch segments (what-if previews) are not stored.
const char* syn_import(const std::string& data) {
  std::string wire, why;
  syn::Shape sh;
  if (!syn::read_any(data, wire, why) || !syn::shape_of(wire, sh, why)) { g_err = why; return nullptr; }
  if (sh.c.profile != syn::LOSSLESS)
    { g_err = "a synaptic-compact program cannot be imported into the store: it omits the verbatim source text a version is stored as (export lossless-full to move knowledge; a synaptic-compact program can still be inspected, run and cited)"; return nullptr; }
  const std::vector<syn::CapsuleX> xs = syn::expand(sh.st, false, why);  // sources as stored; each record checked below
  if (!why.empty()) { g_err = why; return nullptr; }
  std::set<std::string> have;
  if (!versions_had(have)) return nullptr;
  std::vector<char> verified = actor::parallel_map<char>(xs.size(), 1, [&](size_t i) {
    const syn::Rehydrated& r = xs[i].r;
    return (char)(r.has_source && cap::git_blob_id(analyze_impl(r.source, r.ref)) == r.record_id);
  });
  RefGuard guard;
  int imported = 0, unchanged = 0, without = 0, nverified = 0, puts = 0;
  std::string last;
  for (size_t i = 0; i < xs.size(); i++) {
    const syn::Rehydrated& r = xs[i].r;
    if (!r.has_source) { without++; continue; }
    nverified += verified[i];
    if (have.count(base_for(r.ref) + " " + hash(r.source) + " " + std::to_string(r.time))) { unchanged++; continue; }
    g_time = r.time > 0 ? r.time : 0;
    const char* c = puts++ == g_import_fail_at ? (g_err = "failing as the test asked", nullptr) : put_source(r.ref, r.source);
    g_time = 0;
    if (!c) { g_err = r.ref + ": " + g_err + " (nothing imported: the branch is as it was)"; guard.restore(); return nullptr; }
    if (std::string(c) == "unchanged") unchanged++;
    else { imported++; last = c; }
  }
  return ret("{\"imported\":" + std::to_string(imported) + ",\"unchanged\":" + std::to_string(unchanged) + ",\"versions\":" + std::to_string(xs.size()) +
             ",\"without_source\":" + std::to_string(without) + ",\"records_verified\":" + std::to_string(nverified) + ",\"commit\":" + q(last) +
             ",\"from\":{\"format\":\"meaning-synprog\",\"version\":" + std::to_string(sh.c.version) + ",\"profile\":" + q(syn::profile_name(sh.c.profile)) +
             ",\"digest\":\"" + mm::hex16(syn::program_digest(wire)) + "\",\"bytes\":" + std::to_string(wire.size()) + ",\"commits\":" + std::to_string(sh.commits) +
             ",\"branches\":" + std::to_string(sh.branches) + ",\"analyzer\":" + q(syn::meta_of(sh.st, "analyzer")) + ",\"branch\":" + q(syn::meta_of(sh.st, "branch")) + "}}");
}
// A program checked against the branch, nothing changed: each capsule of its head found among the branch's versions (by
// commit and source, else by source and time) and its source compared byte for byte (lossless-full), or each statement's
// span hashed in the branch's source and compared with the hash the program keeps (synaptic-compact); then its passes in
// Classical and QPU Space compared (Parity).
std::string syn_verify(const std::string& data) {
  std::string wire, why, head;
  syn::Shape sh;
  if (!syn::read_any(data, wire, why) || !syn::shape_of(wire, sh, why)) return "{\"error\":" + jquote(why) + "}";
  const bool lossless = sh.c.profile == syn::LOSSLESS;
  const std::vector<syn::CapsuleX> xs = syn::expand(sh.st, lossless, why);
  if (!why.empty()) return "{\"error\":" + jquote(why) + "}";
  // Each capsule's checks against the branch's version it is (by commit and source, else by source and time); the branch
  // streams past a commit at a time, so each version is compared as it is read and nothing of it is kept.
  struct Res { bool found = false, sha = false, same_src = false, same_rec = false; size_t spans = 0, spans_ok = 0; };
  std::vector<Res> res(xs.size());
  std::unordered_map<std::string, std::vector<size_t>> by_commit, by_time;
  for (size_t i = 0; i < xs.size(); i++) {
    by_commit[xs[i].r.commit + "\t" + xs[i].r.ref].push_back(i);
    by_time[xs[i].r.ref + "\t" + std::to_string(xs[i].r.time)].push_back(i);
  }
  // Every witness's span by its source's key: checked in the branch's own bytes against the hash its ledger holds.
  std::unordered_map<std::string, std::vector<syn::Wit>> spans_of;
  for (auto& kv : sh.st) {
    if (!syn::has_ledger(kv.second.ops[0])) continue;
    for (auto& op : kv.second.ops)
      if (op.op == syn::WITNESS_APPEND) { syn::Wit w = syn::wit_of(op); if (w.len > 0) spans_of[syn::source_key(w.ordinal, w.index)].push_back(std::move(w)); }
  }
  auto check = [&](size_t i, const mm::Version& v, bool sha) {
    Res r;
    r.found = true;
    r.sha = sha;
    if (lossless) { r.same_src = v.has_source && xs[i].r.source == v.source; r.same_rec = cap::git_blob_id(v.record) == xs[i].r.record_id; }
    auto sp = spans_of.find(xs[i].key);
    if (sp != spans_of.end() && v.has_source)
      for (auto& w : sp->second) {
        r.spans++;
        if (w.off >= 0 && (size_t)(w.off + w.len) <= v.source.size() && mm::fnv32(v.source.substr((size_t)w.off, (size_t)w.len)) == (uint32_t)w.hash) r.spans_ok++;
      }
    res[i] = r;
  };
  const bool read = mm_each("", head, [&](std::vector<mm::Version>& g) {
    for (auto& v : g) {
      auto a = by_commit.find(v.commit + "\t" + v.ref);
      if (a != by_commit.end()) for (size_t i : a->second) check(i, v, true);
      auto b = by_time.find(v.ref + "\t" + std::to_string(v.time));
      if (b != by_time.end()) for (size_t i : b->second) if (!res[i].sha) check(i, v, false);
    }
    g.clear();
    return true;
  });
  if (!read) return "{\"error\":" + jquote(g_err) + "}";
  size_t found = 0, by_sha = 0, same_src = 0, same_rec = 0, spans = 0, spans_ok = 0;
  std::vector<std::string> missing;
  for (size_t i = 0; i < xs.size(); i++) {
    const Res& r = res[i];
    if (!r.found) { if (missing.size() < 8) missing.push_back(xs[i].r.ref + " @ " + xs[i].r.commit.substr(0, 12)); continue; }
    found++; by_sha += r.sha; same_src += r.same_src; same_rec += r.same_rec; spans += r.spans; spans_ok += r.spans_ok;
  }
  const std::string run = syn::run_json("parity", wire, syn::Caps());
  const bool parity = run.size() > 13 && run.compare(run.size() - 13, 13, "\"match\":true}") == 0;
  std::string ms = "[";
  for (size_t i = 0; i < missing.size(); i++) ms += (i ? "," : "") + q(missing[i]);
  const bool ok = found == xs.size() && (!lossless || (same_src == xs.size() && same_rec == xs.size())) && spans_ok == spans && parity;
  return "{\"profile\":" + q(syn::profile_name(sh.c.profile)) + ",\"capsules\":" + std::to_string(xs.size()) + ",\"found\":" + std::to_string(found) +
         ",\"same_commit\":" + std::to_string(by_sha) + ",\"missing\":" + ms + "],\"sources_identical\":" + (lossless ? std::to_string(same_src) : "null") +
         ",\"records_identical\":" + (lossless ? std::to_string(same_rec) : "null") + ",\"spans\":" + std::to_string(spans) + ",\"spans_verified\":" + std::to_string(spans_ok) +
         ",\"parity\":" + (parity ? "true" : "false") + ",\"ok\":" + (ok ? "true" : "false") + "}";
}
}  // namespace

extern "C" {
// The current branch as a snapshot (JSON Lines, see above), or NULL on error. An empty store gives the header alone.
// Versions recorded before sources were kept have no source to export: the header counts them (without_source).
const char* store_export() {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  git_commit* head; git_tree* head_tree;
  const int rc = load_head(&head, &head_tree);
  if (rc < 0) return nullptr;
  const std::string branch = g_branch.empty() ? head_branch() : g_branch;
  if (rc > 0) return ret(snapshot_header(branch, "", 0, 0, 0) + "\n");
  const git_oid head_id = *git_commit_id(head);
  git_tree_free(head_tree); git_commit_free(head);
  if (!index_update(&head_id)) return nullptr;
  struct Step { long long seq; const std::string* base; size_t i; };
  std::vector<Step> steps;
  for (auto& kv : g_vi.by_base) for (size_t i = 0; i < kv.second.size(); i++) steps.push_back({kv.second[i].seq, &kv.first, i});
  std::sort(steps.begin(), steps.end(), [](const Step& a, const Step& b) { return a.seq != b.seq ? a.seq < b.seq : *a.base < *b.base; });
  std::unordered_map<std::string, std::string> refs;  // hash(ref) -> ref, read once from a record
  std::string body;
  size_t versions = 0;
  int skipped = 0;
  TreeCache tc;
  for (const Step& st : steps) {
    const Version& v = g_vi.by_base[*st.base][st.i];
    auto r = refs.find(*st.base);
    if (r == refs.end()) {
      std::string json;
      std::string ref = *st.base;
      if (read_blob(&v.record, json)) { Parser p(json); J j = p.val(); if (j.t == 'o' && !j.at("source").at("ref").s.empty()) ref = j.at("source").at("ref").s; }
      r = refs.emplace(*st.base, ref).first;
    }
    git_commit* c = nullptr;
    git_tree* t = nullptr;
    git_oid src;
    std::string raw;
    const bool has = git_commit_lookup(&c, g_repo, &v.commit) == 0 && (t = tc.get(git_commit_tree_id(c))) && entry_id(t, *st.base + ".src", &src) && read_blob(&src, raw);
    git_commit_free(c);
    if (!has) { skipped++; continue; }
    body += "{\"ref\":" + q(r->second) + ",\"time\":" + std::to_string(v.time) + (valid_utf8(raw) ? ",\"source\":" + q(raw) : ",\"source_base64\":" + q(b64(raw))) + "}\n";
    versions++;
  }
  std::set<std::string> sources;
  for (auto& kv : refs) sources.insert(kv.second);
  return ret(snapshot_header(branch, hexof(&head_id), versions, sources.size(), skipped) + "\n" + body);
}

// Import: store_import_begin, the snapshot's bytes through store_put_chunk, then store_import_end. The whole snapshot is read
// and checked before anything is stored, then each version is put on the current branch with its time; if a put fails, the
// branch is moved back to where it was. Returns {"imported","unchanged","versions","commit","from":<header>} (commit: the last
// new one, "" if none), or NULL on error. A micro-program (.mmprog bytes, their base64, or its JSON envelope) is recognised by
// its first bytes and imported as one (see store_mmprog_export).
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
  if (is_mmprog(data)) return mm_import(data);
  if (is_synprog(data)) return syn_import(data);
  struct Entry { std::string ref, raw; long long time; };
  std::vector<Entry> entries;
  std::string header;
  size_t line_no = 0;
  for (size_t p = 0; p < data.size();) {
    size_t e = data.find('\n', p);
    if (e == std::string::npos) e = data.size();
    const std::string line = trim(data.substr(p, e - p));
    p = e + 1;
    line_no++;
    if (line.empty()) continue;
    Parser ps(line);
    J j = ps.all();
    if (!ps.ok || j.t != 'o') {
      g_err = header.empty() ? "not a meaning snapshot or micro-program (line " + std::to_string(line_no) + " is not a JSON object, and the data does not start with \"MMPG\")"
                             : "line " + std::to_string(line_no) + ": not a JSON object";
      return nullptr;
    }
    if (header.empty()) {
      if (j.at("format").s != kSnapshotFormat) { g_err = "not a meaning snapshot (line " + std::to_string(line_no) + " has no \"format\":\"" + kSnapshotFormat + "\")"; return nullptr; }
      if (j.at("version").d != kSnapshotVersion) { g_err = "snapshot version " + num(j.at("version").d) + " is not supported (this build reads " + std::to_string(kSnapshotVersion) + ")"; return nullptr; }
      header = line;
      continue;
    }
    Entry en{j.at("ref").s, "", (long long)j.at("time").d};
    if (en.ref.empty()) { g_err = "line " + std::to_string(line_no) + ": no ref"; return nullptr; }
    if (j.at("source").t == 's') en.raw = j.at("source").s;
    else if (j.at("source_base64").t != 's' || !unb64(j.at("source_base64").s, en.raw)) { g_err = "line " + std::to_string(line_no) + ": no source"; return nullptr; }
    entries.push_back(std::move(en));
  }
  if (header.empty()) { g_err = "empty snapshot"; return nullptr; }
  // Versions the branch already has (the same source at the same time) are not put again.
  std::set<std::string> have;
  if (!versions_had(have)) return nullptr;
  RefGuard guard;
  int imported = 0, unchanged = 0, puts = 0;
  std::string last;
  for (const Entry& en : entries) {
    if (have.count(base_for(en.ref) + " " + hash(en.raw) + " " + std::to_string(en.time))) { unchanged++; continue; }
    g_time = en.time > 0 ? en.time : 0;
    const char* r = puts++ == g_import_fail_at ? (g_err = "failing as the test asked", nullptr) : put_source(en.ref, en.raw);
    g_time = 0;
    if (!r) { g_err = en.ref + ": " + g_err + " (nothing imported: the branch is as it was)"; guard.restore(); return nullptr; }
    if (std::string(r) == "unchanged") unchanged++;
    else { imported++; last = r; }
  }
  return ret("{\"imported\":" + std::to_string(imported) + ",\"unchanged\":" + std::to_string(unchanged) + ",\"versions\":" + std::to_string(entries.size()) +
             ",\"commit\":" + q(last) + ",\"from\":" + header + "}");
}
}  // extern "C"

// ---- capsules (src/capsule.cpp): every version on the branch, packaged losslessly ----
namespace {
std::string branch_head_hex() {
  git_oid id;
  return git_reference_name_to_id(&id, g_repo, cur_ref().c_str()) == 0 ? hexof(&id) : "";
}
std::string capsules_header(size_t n, const char* encoding) {
  return "{\"format\":\"meaning-capsules\",\"version\":1,\"encoding\":\"" + std::string(encoding) + "\",\"branch\":" + q(g_branch.empty() ? head_branch() : g_branch) +
         ",\"head\":" + q(branch_head_hex()) + ",\"capsules\":" + std::to_string(n) + ",\"analyzer\":" + q(kAnalyzerVersion) + "}";
}
// The branch's capsules as store_capsules gives them, byte for byte, but written a block at a time as they are made: the
// history is read one version at a time, and each block of 16 is built and encoded in one fused launch, written, and
// dropped. So nothing holds more than a block, however long the branch. write returns false to stop (an error).
bool capsules_write(int format, const std::function<bool(const std::string&)>& write) {
  git_commit* head; git_tree* head_tree;
  const int rc = load_head(&head, &head_tree);
  if (rc < 0) return false;
  size_t n = 0;
  bool ok = rc > 0 || index_update(git_commit_id(head));
  if (rc == 0 && ok) {  // the versions the walk visits: every indexed one, and each record at HEAD that no version names
    for (auto& kv : g_vi.by_base) n += kv.second.size();
    for (size_t i = 0; i < git_tree_entrycount(head_tree); i++) {
      const std::string name = git_tree_entry_name(git_tree_entry_byindex(head_tree, i));
      if (ends_with(name, ".json") && !g_vi.by_base.count(name.substr(0, name.size() - 5))) n++;
    }
  }
  if (ok) {
    std::string h;
    if (format == 1) { cap::Out o; o.b = "MCAL"; o.u(n); h = o.b; } else h = capsules_header(n, "json") + "\n";
    ok = write(h);
  }
  std::vector<HistRec> block;
  size_t written = 0;
  auto flush = [&] {
    std::vector<std::string> enc(block.size());
    actor::fused_for(block.size(), 1, [&](size_t b, size_t e) {
      for (size_t i = b; i < e; i++) {
        const cap::Capsule c = cap::build(block[i].commit, block[i].time, block[i].json);
        if (format == 1) { cap::Out o; o.bytes(cap::to_wire(c)); enc[i] = std::move(o.b); } else enc[i] = cap::to_json(c) + "\n";
      }
    });
    for (auto& x : enc) if (ok) ok = write(x);
    written += block.size();
    block.clear();
    return ok;
  };
  if (ok && rc == 0) {
    std::string last;
    ok = history_walk(head, head_tree, false, last, [&](HistRec&& h) { block.push_back(std::move(h)); return block.size() < 16 || flush(); });
    if (ok && !block.empty()) flush();
    if (ok && written != n) { g_err = "capsules: read " + std::to_string(written) + " of " + std::to_string(n) + " versions"; ok = false; }
  }
  if (rc == 0) { git_tree_free(head_tree); git_commit_free(head); }
  return ok;
}
}  // namespace

extern "C" {
// Every version of every source on the current branch as capsules, in history order (as store_reason_load replays them):
// format 0, JSON Lines (a header line, then one capsule per line); 1, the wire format (a packed list, "MCAL"; length:
// store_ret_len()). The set is also the batch the QPU's capsule circuits run (qpu.run with circuit "capsules").
const char* store_capsules(int format) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  std::vector<HistRec> hs;
  if (!collect_history(hs)) return nullptr;
  // Packaging is independent per version: one fused launch over the versions builds and encodes each (results in history order).
  std::vector<cap::Capsule> cs(hs.size());
  std::vector<std::string> enc(hs.size());
  actor::fused_for(hs.size(), 1,
                   [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) cs[i] = cap::build(hs[i].commit, hs[i].time, hs[i].json); },
                   [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) enc[i] = format == 1 ? cap::to_wire(cs[i]) : cap::to_json(cs[i]); });
  cap::last_set() = cs;
  if (format == 1) return ret(cap::pack(enc));
  std::string o = capsules_header(cs.size(), "json") + "\n";
  for (auto& e : enc) o += e + "\n";
  return ret(o);
}

// The capsule round trip over the branch: every version is encoded both ways, decoded and verified (its record's bytes,
// its record id against the blob id libgit2 holds, its provenance index and multivector), and a reasoner rehydrated from
// the wire capsules must answer every probe exactly as one loaded from the store. The reasoner's own state is not touched.
const char* store_capsule_check() {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  std::vector<HistRec> hs;
  if (!collect_history(hs)) return nullptr;
  std::vector<cap::Version> vs;
  size_t git_ids = 0;
  for (auto& h : hs) {
    vs.push_back({h.commit, h.time, h.json});
    git_ids += cap::git_blob_id(h.json) == h.blob;
  }
  cap::Check ck = cap::check_versions(vs);
  cap::last_set() = ck.rehydrated;
  const std::string body = cap::check_json(ck);
  return ret("{\"branch\":" + q(g_branch.empty() ? head_branch() : g_branch) + ",\"head\":" + q(branch_head_hex()) + ",\"git_blob_ids\":" + std::to_string(git_ids) + "," + body.substr(1));
}
}  // extern "C"

extern "C" {
// The current branch as a micro-program (src/mmprog.cpp): a JSON envelope {"format":"meaning-mmprog", ..., "telemetry", "program":
// base64 of the .mmprog bytes}, or NULL on error. spec (JSON, every field optional): profile ("lossless-full", the default:
// every source's raw bytes, so a store can import it; or "micro-compact": capsule ops and no verbatim text), deflate, answers,
// kernels, whatif, threshold, roots; at: a commit the branch reaches, to compile the branch as it was there; since: a commit,
// for a delta from the program as of it; delta: true for a delta from the program store_mmprog_base was given.
const char* store_mmprog_export(const char* spec) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  const std::string text = spec && *spec ? spec : "{}";
  Parser ps(text);
  const J j = ps.all();
  if (!ps.ok || j.t != 'o') { g_err = "store_mmprog_export takes a JSON object"; return nullptr; }
  mm::Compiled c;
  if (!mm_program(j, j.at("at").s, c)) return nullptr;
  const bool from_commit = !j.at("since").s.empty(), from_base = j.at("delta").t == 'b' && j.at("delta").d != 0;
  if (!from_commit && !from_base) return ret(mm::envelope(c.wire, c.tel, c.f));
  mm::Program base;
  if (from_commit) {
    mm::Compiled b;
    if (!mm_program(j, j.at("since").s, b)) return nullptr;
    base = b.p;
  } else {
    std::string bw, why;
    const std::string base_text = std::move(g_mm_base);
    g_mm_base.clear();
    if (base_text.empty()) { g_err = "a delta needs its base: give since (a commit) or a base program (store_mmprog_base)"; return nullptr; }
    if (!mm::read_any(base_text, bw, why) || !mm::decode(bw, base, why)) { g_err = "base: " + why; return nullptr; }
  }
  return ret(mm::delta_envelope(base, c.p));
}
// Takes the bytes fed through store_put_chunk since store_import_begin as the base program of the next store_mmprog_export
// (delta: true) or of the next import of a delta program. Returns 0, or -1 if no import was begun.
int store_mmprog_base() {
  if (!g_importing) { g_err = "import not started"; return -1; }
  g_mm_base = std::move(g_put_buf);
  g_put_buf.clear();
  g_importing = false;
  return 0;
}
// Reads the bytes fed since store_import_begin as a program (.mmprog bytes, base64 or an envelope; a delta through the base
// store_mmprog_base was given) without storing anything: op "inspect" (header, telemetry, capsules, the first ops) or
// "run:<mode>" (re-execution in classical | qpu | parity | all). Returns the JSON, or NULL with the reason (a bad header, a
// truncated program, a checksum mismatch, ...).
const char* store_mmprog_read(const char* op) {
  if (!g_importing) { g_err = "no program fed (store_import_begin, then store_put_chunk)"; return nullptr; }
  g_importing = false;
  const std::string data = std::move(g_put_buf), base = std::move(g_mm_base), o = op ? op : "";
  g_put_buf.clear(); g_mm_base.clear();
  std::string r;
  if (o == "inspect") r = mm::inspect_json(data, base, 64);
  else if (o.compare(0, 4, "run:") == 0) r = mm::run_json(o.substr(4), data, base);
  else { g_err = "unknown micro-program op " + o; return nullptr; }
  if (r.compare(0, 9, "{\"error\":") == 0) { Parser p(r); const J j = p.all(); g_err = j.at("error").s; return nullptr; }
  return ret(r);
}
// The current branch as a synaptic program (src/synaptic.cpp): a JSON envelope {"format":"meaning-synprog", ..., "telemetry",
// "program": base64 of the .synprog bytes}, or NULL on error. spec (JSON, every field optional): profile ("lossless-full",
// the default, or "synaptic-compact"), deflate, answers, kernels, whatif, threshold, roots, max_dense_qubits,
// max_pipeline_bytes; the codec (format 3): single_witness ("group_all" | "compact_single_witness"), frames ("keep_frames" |
// "intern_templates" | "drop_frames"), derived ("materialize" | "rebuild"), tables ("inline" | "interned"), each the
// profile's default when absent; compare: also the program's bytes against the branch's raw text and its micro-programs
// (telemetry.compare); at: a commit the branch reaches. When store_synprog_base was given a program, the branch's commits it
// does not have are appended to it (its bytes unchanged; none when it has them all), with the options it was compiled with
// (codec options that differ from its own are refused).
const char* store_synprog_export(const char* spec) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  const std::string text = spec && *spec ? spec : "{}", base_text = std::move(g_syn_base);
  g_syn_base.clear();
  Parser ps(text);
  const J j = ps.all();
  if (!ps.ok || j.t != 'o') { g_err = "store_synprog_export takes a JSON object"; return nullptr; }
  syn::Opt opt = syn::options_of(j);
  if (!opt.error.empty()) { g_err = opt.error; return nullptr; }
  opt.branch = g_branch.empty() ? head_branch() : g_branch;
  // The branch streams through the compiler a commit at a time: a commit's versions are read from git, compiled and freed
  // before the next is read, so the memory is the network's, not the branch's text.
  std::string head, why, base;
  const std::string at = j.at("at").s;
  mm::Each each = [&](const std::function<bool(std::vector<mm::Version>&)>& fn) { return mm_each(at, head, fn); };
  syn::Grower g;
  size_t added = 0;
  if (!base_text.empty()) {
    if (!syn::read_any(base_text, base, why)) { g_err = "base: " + why; return nullptr; }
    if (!syn::resume(g, base, each, opt, added, why)) { g_err = g.read_ok ? why : g_err; return nullptr; }
  } else {
    g = syn::compile(each, opt);
    if (!g.read_ok) return nullptr;
    added = g.ends.size();
  }
  // The telemetry comes from what the grower holds (the program is read back once, not compiled again), once what only
  // growing needed is freed.
  g.finish();
  syn::Shape sh;
  if (!syn::shape_from(g, sh, why)) { g_err = why; return nullptr; }
  std::string tel = syn::telemetry(g.wire, sh, nullptr);
  if (j.at("compare").t == 'b' && j.at("compare").d != 0) {
    tel = tel.substr(0, tel.size() - 1) + ",\"compare\":" + syn::compare_json(syn::baseline_of(each, g.opt), g.wire.size()) + "}";
  }
  const std::string env = syn::envelope(g.wire, tel, sh.c.profile);
  return ret(env.substr(0, env.size() - 1) + ",\"appended_commits\":" + std::to_string(added) + ",\"base_bytes\":" + std::to_string(base.size()) +
             ",\"appended_bytes\":" + std::to_string(g.wire.size() - base.size()) + ",\"head\":" + q(head) + "}");
}
// Every codec variant of a synaptic program over the branch (src/synaptic.cpp, codecs_json): each one's bytes and ratios
// (the raw text, .mmprog, micro-compact), records, round trip and, unless "runs" is false, its passes in Classical and QPU
// Space compared with the first variant's. spec: the export's options, at, and "variants" (names; all when absent).
// Returns the JSON, or NULL on error.
const char* store_synprog_codecs(const char* spec) {
  if (!g_repo) { g_err = "store not open"; return nullptr; }
  const std::string text = spec && *spec ? spec : "{}";  // the parser holds a reference: a named string outlives it
  Parser ps(text);
  const J j = ps.all();
  if (!ps.ok || j.t != 'o') { g_err = "store_synprog_codecs takes a JSON object"; return nullptr; }
  syn::Opt opt = syn::options_of(j);
  if (!opt.error.empty()) { g_err = opt.error; return nullptr; }
  opt.branch = g_branch.empty() ? head_branch() : g_branch;
  std::string head;
  const std::string at = j.at("at").s;
  bool read = true;
  mm::Each each = [&](const std::function<bool(std::vector<mm::Version>&)>& fn) { return read = mm_each(at, head, fn); };
  std::vector<std::string> names;
  for (auto& x : j.at("variants").a) names.push_back(x.s);
  for (auto& nm : names) {
    bool known = false;
    for (auto& v : syn::variants()) known = known || nm == v.name;
    if (!known) { g_err = "unknown codec variant " + nm; return nullptr; }
  }
  const std::string out = syn::codecs_json(each, opt, false, j.at("runs").t == 'b' ? j.at("runs").d != 0 : true, names);
  if (!read) return nullptr;
  return ret(out);
}
// Takes the bytes fed through store_put_chunk since store_import_begin as the program the next store_synprog_export appends
// to. Returns 0, or -1 if no import was begun.
int store_synprog_base() {
  if (!g_importing) { g_err = "import not started"; return -1; }
  g_syn_base = std::move(g_put_buf);
  g_put_buf.clear();
  g_importing = false;
  return 0;
}
// Reads the bytes fed since store_import_begin as a synaptic program without storing anything: op "inspect", "run:<mode>"
// (classical | qpu | parity | all), "verify" (against the branch: sources, records, spans, parity) or "load" (the reasoner's
// resident synaptic program, for synprog.reason, synprog.query, synprog.cite and synprog.fork). Returns the JSON, or NULL
// with the reason.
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
}  // extern "C"
