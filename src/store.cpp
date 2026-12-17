// The store: a directory that holds only .synprog files, one per branch (<dir>/<branch>.synprog), each a meaning sketch
// (src/sketch.cpp, format 11): the meaning of what was read in a thousandth of its bytes, as QPU circuits compiled ahead, so a
// read loads it and runs it. Text given to put or ingest is streamed part by part (src/stream.cpp), analysed in memory, added
// to the branch's sketch and let go: no text, no record and no statement is stored. A branch's file is replaced whole and
// atomically (written beside it, then renamed over it) at commit points while an ingest goes and when it ends; each version
// names the digest of the one it replaced, and only the newest is kept, so the store's size is its programs' sizes.
// Branches are files: store_use selects the one calls act on ("" is main); a branch is made by copying one, and its fork point
// (the program both then held) is kept as <dir>/.fork/<branch>.synprog, so merging adds only what one read since the other
// last took it (its gates joined to these, its totals less the fork point's), never the same text twice; deleting a branch removes its files.
// The C API is incremental so the JS wrapper can stream: put and ingest as begin/chunk/end.
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "meaning.cpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

// Emscripten's in-memory FS (3.1.64) leaves a file replaced by rename() in its name lookup table: once the new file is
// unlinked, lookups find the old one again. The link step wraps rename (-Wl,--wrap=rename): unlinking a file target first
// makes rename replace it.
extern "C" int __real_rename(const char* from, const char* to);
extern "C" int __wrap_rename(const char* from, const char* to) {
  struct stat st;
  if (lstat(to, &st) == 0 && !S_ISDIR(st.st_mode)) unlink(to);
  return __real_rename(from, to);
}

namespace {
std::string g_dir;                 // the store's directory ("" when closed)
std::string g_branch = "main";     // the branch calls act on
std::string g_err, g_ret;          // g_ret backs every returned pointer until the next call
std::string g_seed;                // the Ed25519 seed new versions are signed with (32 raw bytes), or empty
std::vector<std::string> g_trust;  // public keys trusted to sign (32 raw bytes each); the writer's own is trusted too
std::string g_feed;                // a program's bytes fed since store_import_begin (programs are small: 1/1000 of their text)
bool g_importing = false;

// The program last read: its file, the file's identity when read (inode, size, modification time: a version is written beside
// the file and renamed over it, so a new version is a new file), its last 128 bytes (its digest, and a signature when it has
// one) and what it reads as.
struct Cache { std::string path, tail; dev_t dev = 0; ino_t ino = 0; off_t size = -1; struct timespec mtime = {0, 0}; std::unique_ptr<sk::Program> p; };
Cache g_cache;

const char* ret(const std::string& s) { g_ret = s; return g_ret.c_str(); }
const char* fail(const std::string& why) { g_err = why; return nullptr; }

bool valid_branch(const std::string& b) {
  if (b.empty() || b.size() > 100 || b[0] == '.' || b[0] == '-') return false;
  for (unsigned char c : b) if (!(isalnum(c) || c == '-' || c == '_' || c == '.')) return false;
  return b.find("..") == std::string::npos;
}
std::string path_of(const std::string& branch) { return g_dir + "/" + branch + ".synprog"; }
std::string fork_of(const std::string& branch) { return g_dir + "/.fork/" + branch + ".synprog"; }
bool exists(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0; }
bool read_all(const std::string& path, std::string& out) {
  const int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0) return false;
  out.clear();
  char b[65536];
  ssize_t k;
  while ((k = ::read(fd, b, sizeof b)) > 0) out.append(b, (size_t)k);
  ::close(fd);
  return k == 0;
}
// Writes `data` beside `path` and renames it over: a reader sees the old file or the new one, never part of one.
bool write_atomic(const std::string& path, const std::string& data) {
  const std::string tmp = path + ".tmp";
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) { g_err = "cannot write " + tmp + ": " + strerror(errno); return false; }
  size_t at = 0;
  while (at < data.size()) {
    const ssize_t k = ::write(fd, data.data() + at, data.size() - at);
    if (k <= 0) { g_err = "cannot write " + tmp + ": " + strerror(errno); ::close(fd); unlink(tmp.c_str()); return false; }
    at += (size_t)k;
  }
  if (::close(fd) != 0 || rename(tmp.c_str(), path.c_str()) != 0) {
    g_err = "cannot replace " + path + ": " + strerror(errno);
    unlink(tmp.c_str());
    return false;
  }
  return true;
}
bool mkdirs(const std::string& d) {
  std::string at;
  for (size_t i = 0; i <= d.size(); i++) {
    if ((i == d.size() || d[i] == '/') && !at.empty() && !exists(at) && mkdir(at.c_str(), 0755) != 0 && errno != EEXIST) return false;
    if (i < d.size()) at += d[i];
  }
  return true;
}
// A signer's standing: "unsigned", "trusted" (the writer's own key or one given to store_trust) or "untrusted".
std::string trust_of(const sk::Program& p) {
  if (p.signer.empty()) return "unsigned";
  if (!g_seed.empty() && crypto::ed25519_public(g_seed) == p.signer) return "trusted";
  return std::find(g_trust.begin(), g_trust.end(), p.signer) != g_trust.end() ? "trusted" : "untrusted";
}
// A branch's program, read and checked once per version; null when it has none (g_err "") or it does not read (g_err why).
const sk::Program* program(const std::string& branch) {
  if (g_dir.empty()) { g_err = "store not open"; return nullptr; }
  const std::string path = path_of(branch);
  struct stat st;
  if (stat(path.c_str(), &st) != 0) { g_err = ""; return nullptr; }
  if (g_cache.p && g_cache.path == path && g_cache.dev == st.st_dev && g_cache.ino == st.st_ino && g_cache.size == st.st_size &&
      g_cache.mtime.tv_sec == st.st_mtim.tv_sec && g_cache.mtime.tv_nsec == st.st_mtim.tv_nsec)
    return g_cache.p.get();  // the same file as last read: not read again
  std::string w, why;
  if (!read_all(path, w)) { g_err = ""; return nullptr; }
  const std::string tail = w.size() > 128 ? w.substr(w.size() - 128) : w;
  auto keep = [&] { g_cache.dev = st.st_dev; g_cache.ino = st.st_ino; g_cache.size = st.st_size; g_cache.mtime = st.st_mtim; };
  if (g_cache.p && g_cache.path == path && g_cache.tail == tail) { keep(); return g_cache.p.get(); }
  std::unique_ptr<sk::Program> p(new sk::Program());
  if (!sk::read(w, *p, why)) { g_cache.p.reset(); g_err = path + ": " + why; return nullptr; }
  g_cache.path = path; g_cache.tail = tail; g_cache.p = std::move(p);
  keep();
  return g_cache.p.get();
}
const sk::Program* program() { return program(g_branch); }
std::string no_program() { return g_err.empty() ? "the branch " + g_branch + " holds no meaning yet: put or ingest a source first" : g_err; }
// A statement of the session reasoner's knowledge (qr::program_citer, src/qreason.cpp) as a circuit of main's program: one on
// the same entities (the named ones, at most sk::kMaxEnts, as the program keeps them; a program's entity counts as the
// reasoner's when its name is the reasoner's or one the statement's context folds into it) with the same polarity, modality
// and first bound. False when main's program holds none; json is then why, in words. When the program left facts out to stay
// within its budget (or its writer let some go to bound its memory), a statement it does not hold may be one of those, and the reason says so.
bool cite_in_program(const Fact& f, std::string& json) {
  const sk::Program* p = program("main");
  if (!p || p->facts.empty()) { json = "main holds no meaning program"; return false; }
  auto missing = [&](const char* why) {
    json = p->t.cut ? "left out of main's program: it holds the gates that fit its budget (" + std::to_string(p->wire) + " bytes for " +
                          std::to_string(p->t.bytes) + " bytes of text), taken by tier, by how they join its circuit and by identity, never by how often they were read"
                    : std::string(why);
    return false;
  };
  std::vector<std::string> fe;  // the statement's named entities
  for (const std::string& e : f.ents)
    if (sk::named(e) && std::find(fe.begin(), fe.end(), e) == fe.end()) fe.push_back(e);
  if (fe.empty()) { json = "names no entity (the program holds facts about entities)"; return false; }
  // Each entity's program entities: its own name's, and its aliases' in the statement's context.
  std::unordered_map<uint32_t, size_t> of;  // program entity -> the statement's entity it is
  const std::string ctx = f.ctx.str();
  for (size_t i = 0; i < fe.size(); i++) {
    auto add = [&](const std::string& name) { if (const uint32_t w = p->wire_of(name); w != UINT32_MAX) of.emplace(w, i); };
    add(fe[i]);
    auto cb = g_kb.ai.canon_by.find(fe[i]);
    if (cb != g_kb.ai.canon_by.end())
      for (const std::string& key : cb->second) {
        const size_t sep = key.find('\x1f');
        if (sep == std::string::npos || key.compare(0, sep, ctx) != 0) continue;
        auto now = g_kb.canon.find(key);
        if (now != g_kb.canon.end() && now->second == fe[i]) add(key.substr(sep + 1));
      }
  }
  std::vector<bool> seen(fe.size());
  for (auto& [pe, i] : of) seen[i] = true;
  if (std::find(seen.begin(), seen.end(), false) != seen.end()) { return missing("names an entity the program does not hold"); }
  const bool neg = !f.negation.str().empty(), hasq = !f.qty.empty();
  const std::string mod = f.modality.str();
  uint32_t unit = 0;
  uint8_t cmp = 0;
  int64_t qm = 0;
  int qe = 0;
  if (hasq) {
    unit = sk::unit_code(f.qty[0].unit);
    const std::string c = f.qty[0].cmp.empty() ? std::string("=") : f.qty[0].cmp;
    for (uint8_t i = 0; i < 5; i++) if (c == sk::kCmpStr[i]) cmp = i;
    sk::decimal(f.qty[0].value, qm, qe);
  }
  const uint32_t first = of.begin()->first;
  for (uint32_t i : p->facts_of[first]) {
    const sk::PFact& x = p->facts[i];
    if (x.s.ents.empty() || (x.s.neg != 0) != neg || sk::mod_str(p->names, x.s) != mod || x.s.q.empty() == hasq) continue;
    if (hasq && (x.s.q[0].unit != unit || x.s.q[0].cmp != cmp || x.s.q[0].m != qm || x.s.q[0].e != qe)) continue;
    std::vector<bool> got(fe.size());
    bool all = true;
    for (uint32_t e : x.s.ents) {
      auto it = of.find(e);
      if (it == of.end()) { all = false; break; }
      got[it->second] = true;
    }
    if (!all || std::find(got.begin(), got.end(), false) != got.end()) continue;
    json = sk::circuit_cite(*p, i, "main");
    return true;
  }
  return missing("no circuit states it as the session holds it");
}

// ---- running the reasoner on a branch's program ----
// The program expanded into the reasoner's knowledge (sk::expand: its typed statements, version by version, no text), kept
// for the program's version and the document names the caller gave; refs: those names, one per line (a document is named by
// the first 8 bytes of its name's SHA-1; one not given reads "doc:" and those bytes in hex).
struct Expanded { std::string key; KB kb; };
Expanded g_x;
// The reasoner's ops that read knowledge and change none of it: the ones a program is run with.
bool read_op(const std::string& op) {
  static const char* const ok[] = {"ask", "audit", "budgets", "caches", "caveats", "commits", "conflicts", "conflicts.history", "contexts", "counterfactual",
                                    "diff", "entity", "explain", "graph", "history", "impact", "impact.compact", "impact.invalidate", "impact.report", "introduced",
                                    "loops", "qualify", "query", "rule_check", "rule_violations", "select", "semdiff", "stats", "supersessions", "tradeoffs",
                                    "traverse", "traverse.compact", "violations.resolved", "qpu.reason"};
  for (const char* o : ok) if (op == o) return true;
  return false;
}
// Runs one of the reasoner's read ops on a program's knowledge (expanded once per version), then puts each typed statement's
// token in the answer as the statement's typed line. The session's own knowledge, fork and engine are left as they were.
std::string run_program(const sk::Program& p, const std::string& op, const std::string& arg, const std::string& refs) {
  const std::string key = p.digest + "\n" + refs;
  if (g_x.key != key) {
    g_x.kb = KB();
    sk::Refs r;
    for (size_t a = 0; a < refs.size();) {
      size_t e = refs.find('\n', a);
      if (e == std::string::npos) e = refs.size();
      if (e > a) r.add(refs.substr(a, e - a));
      a = e + 1;
    }
    sk::expand(p, g_x.kb, r);
    g_x.key = key;
  }
  // A hypothesis's statements (counterfactual: "ref<TAB>text" or a preset) are shown as their typed lines too.
  std::unordered_map<uint64_t, std::pair<std::string, std::string>> extra;
  if (op == "counterfactual") {
    std::string ref, text;
    const size_t tab = arg.find('\t');
    if (arg.rfind("preset:", 0) == 0) preset_source(arg.substr(7), ref, text);
    else if (tab != std::string::npos) { ref = arg.substr(0, tab); text = arg.substr(tab + 1); }
    if (!text.empty()) sk::typed_texts(text, ref, extra);
  }
  std::swap(g_kb, g_x.kb);
  KB fork = std::move(g_fork);
  const bool had = g_has_fork, inside = eng::S.inside;
  std::function<bool(const Fact&, std::string&)> citer = std::move(qr::program_citer);
  qr::program_citer = sk::citer(p, g_branch);  // a finding cites the program's circuit that states it
  g_has_fork = false;
  eng::S.inside = true;  // not routed to an engine session's knowledge
  std::string r = reason_impl(op, arg);
  eng::S.inside = inside;
  qr::program_citer = std::move(citer);
  g_fork = std::move(fork);
  g_has_fork = had;
  std::swap(g_kb, g_x.kb);
  return sk::display(r, [&](uint64_t k, std::string& s) {
    auto it = p.by_key.find(k);
    if (it != p.by_key.end()) { s = sk::render(p.names, p.facts[it->second].s); return true; }
    auto x = extra.find(k);
    if (x == extra.end()) return false;
    s = x->second.second;
    return true;
  });
}

// A sketch that continues a branch's program (an empty one when it has none).
bool sketch_of(const std::string& branch, sk::Sketch& s) {
  std::string w, why;
  if (!read_all(path_of(branch), w)) return true;
  if (!s.load(w, why)) { g_err = path_of(branch) + ": " + why; return false; }
  return true;
}
// Writes a branch's new version.
bool commit(const std::string& branch, sk::Sketch& s) {
  const std::string w = s.write(g_seed);
  if (!write_atomic(path_of(branch), w)) return false;
  s.stored(w);
  g_cache.p.reset();
  return true;
}

// ---- streaming into a branch: each part analysed, added to its sketch and let go ----
struct Ingest {
  sk::Sketch s;
  std::unique_ptr<stream::Ingest> in;
  std::string branch, ref;
  uint64_t commit_bytes = 64ull << 20, next = 0;  // a version is written once this much more is read, or a quarter more
  size_t commits = 0;
  bool ok = true;
  explicit Ingest(const sk::Options& o) : s(o) {}
  void part(const stream::Part& p) {
    if (!ok) return;
    s.add_part(p);
    if (s.totals().bytes < next) return;
    if (!commit(branch, s)) { ok = false; return; }
    commits++;
    const uint64_t b = s.totals().bytes;
    next = b + std::max<uint64_t>(commit_bytes, b / 4);
  }
};
std::unique_ptr<Ingest> g_ingest;
// A new ingest into the current branch, continuing its program. options (JSON, each optional): max_segment (bytes per part),
// batch (parts analysed at once), commit_bytes, ratio, track_max.
bool ingest_start(const std::string& options) {
  if (g_dir.empty()) { g_err = "store not open"; return false; }
  if (g_ingest) { g_err = "an ingest is already going: end it first"; return false; }
  stream::Options so;
  sk::Options ko;
  uint64_t commit_bytes = 64ull << 20;
  if (!options.empty()) {
    Parser ps(options);
    const J j = ps.all();
    if (!ps.ok || j.t != 'o') { g_err = "ingest options are not a JSON object"; return false; }
    if (j.at("max_segment").t == 'd' && j.at("max_segment").d >= 64) so.max_segment = (size_t)j.at("max_segment").d;
    if (j.at("batch").t == 'd' && j.at("batch").d >= 1) so.batch = (size_t)j.at("batch").d;
    if (j.at("commit_bytes").t == 'd' && j.at("commit_bytes").d >= 1) commit_bytes = (uint64_t)j.at("commit_bytes").d;
    if (j.at("ratio").t == 'd' && j.at("ratio").d >= 1) ko.ratio = (uint64_t)j.at("ratio").d;
    if (j.at("track_max").t == 'd' && j.at("track_max").d >= 1024) ko.track_max = (size_t)j.at("track_max").d;
  }
  ko.part_size = so.max_segment;
  std::unique_ptr<Ingest> g(new Ingest(ko));
  g->branch = g_branch;
  g->commit_bytes = commit_bytes;
  if (!sketch_of(g_branch, g->s)) return false;
  g->next = g->s.totals().bytes + commit_bytes;
  Ingest* raw = g.get();
  g->in.reset(new stream::Ingest(sk::sketch_stream(so), [raw](const stream::Part& p) { raw->part(p); }, [raw](const stream::Doc&) { raw->s.add_doc(); }));
  g_ingest = std::move(g);
  return true;
}
const char* ingest_finish() {
  std::unique_ptr<Ingest> g = std::move(g_ingest);
  g->in->finish();
  if (g->ok && commit(g->branch, g->s)) g->commits++;
  else return fail(g_err.empty() ? "the ingest failed" : g_err);
  const sk::Program* p = program(g->branch);
  if (!p) return fail(no_program());
  return ret("{" + (g->ref.empty() ? std::string() : "\"ref\":" + q(g->ref) + ",") + "\"branch\":" + q(g->branch) +
             ",\"documents\":" + std::to_string(g->in->documents()) + ",\"parts\":" + std::to_string(g->in->parts()) +
             ",\"bytes\":" + std::to_string(g->in->bytes()) + ",\"peak_held\":" + std::to_string(g->in->peak_held()) +
             ",\"commits\":" + std::to_string(g->commits) + ",\"tracked\":" + std::to_string(g->s.tracked()) +
             ",\"written\":" + std::to_string(g->s.written()) + ",\"trust\":\"" + trust_of(*p) + "\",\"program\":" + sk::summary_json(*p) + "}");
}
}  // namespace

extern "C" {
const char* store_error() { return g_err.c_str(); }
// The length of the last result (a result may hold NUL bytes: an exported program).
int store_ret_len() { return (int)g_ret.size(); }

// Opens (making it if needed) the store at `path` ("" or NULL: .meaning). Returns 0, or -1.
int store_open(const char* path) {
  std::string d = path && *path ? path : ".meaning";
  while (d.size() > 1 && d.back() == '/') d.pop_back();
  if (!mkdirs(d)) { g_err = "cannot make " + d + ": " + strerror(errno); return -1; }
  g_dir = d;
  g_branch = "main";
  g_cache = Cache();
  g_x = Expanded();
  qr::program_citer = cite_in_program;  // the QPU's findings cite main's circuits
  return 0;
}
void store_close() {
  g_ingest.reset();
  qr::program_citer = nullptr;
  g_dir.clear(); g_branch = "main"; g_cache = Cache(); g_x = Expanded();
  g_importing = false; g_feed.clear();
}
// Selects the branch the next calls act on ("" or NULL: main). Returns 0, or -1 for a name that is not a branch name.
int store_use(const char* branch) {
  const std::string b = branch && *branch ? branch : "main";
  if (!valid_branch(b)) { g_err = "not a branch name: " + b + " (letters, digits, - _ and .)"; return -1; }
  g_branch = b;
  return 0;
}

// One source: begin (its name), its bytes in chunks, end; each part is analysed and added as it fills, so the source is never
// held whole. end writes the branch's new version and returns what was read and the program's summary.
int store_put_begin(const char* ref) {
  if (!ingest_start("")) return -1;
  g_ingest->ref = ref ? ref : "";
  g_ingest->in->begin(g_ingest->ref);
  return 0;
}
int store_put_chunk(const char* data, int len) {
  if (g_importing) { g_feed.append(data, (size_t)len); return 0; }
  if (!g_ingest) { g_err = "no put, ingest or import begun"; return -1; }
  g_ingest->in->feed(data, (size_t)len);
  return g_ingest->ok ? 0 : -1;
}
const char* store_put_end() {
  if (!g_ingest) return fail("no put begun");
  g_ingest->in->end("");
  return ingest_finish();
}

// Many sources streamed: begin (options), then for each source doc, chunks (store_ingest_chunk) and doc_end, then end.
int store_ingest_begin(const char* options) { return ingest_start(options ? options : "") ? 0 : -1; }
int store_ingest_doc(const char* ref) {
  if (!g_ingest) { g_err = "no ingest begun"; return -1; }
  g_ingest->in->begin(ref ? ref : "");
  return g_ingest->ok ? 0 : -1;
}
int store_ingest_chunk(const char* data, int len) {
  if (!g_ingest) { g_err = "no ingest begun"; return -1; }
  g_ingest->in->feed(data, (size_t)len);
  return g_ingest->ok ? 0 : -1;
}
int store_ingest_doc_end(const char* meta) {
  if (!g_ingest) { g_err = "no ingest begun"; return -1; }
  g_ingest->in->end(meta ? meta : "");
  return g_ingest->ok ? 0 : -1;
}
const char* store_ingest_end() {
  if (!g_ingest) return fail("no ingest begun");
  return ingest_finish();
}

// Whether two programs are of the same reading (a program and its signed or re-written copy): the same totals and the same
// gates, by identity. Nothing of the text is compared: the programs keep none.
bool same_reading(const sk::Program& a, const sk::Program& b) {
  if (a.t.bytes != b.t.bytes || a.t.parts != b.t.parts || a.t.stmts != b.t.stmts || a.t.versions != b.t.versions || a.stored != b.stored) return false;
  for (size_t i = 0; i < b.stored; i++) {
    auto it = a.by_key.find(b.facts[i].key);
    if (it == a.by_key.end() || it->second >= a.stored) return false;
  }
  return true;
}

// A meaning program of an earlier format (its header names another): the file starts "SYNP" and its format byte is not this one's.
bool older_program(const std::string& path) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  unsigned char h[5] = {0};
  const size_t n = fread(h, 1, 5, f);
  fclose(f);
  return n == 5 && memcmp(h, "SYNP", 4) == 0 && h[4] != (unsigned char)sk::kVersion;
}
// What the branch holds: {"branch","exists","old_store", and when it exists "trust" and "program" (its summary)}. old_store:
// the directory also holds a store of an earlier version (a git repository, or the branch's program in an earlier format),
// which this store does not read.
const char* store_info() {
  if (g_dir.empty()) return fail("store not open");
  const bool older = older_program(path_of(g_branch));
  const bool old = older || exists(g_dir + "/.git") || exists(g_dir + "/HEAD") || exists(g_dir + "/objects");
  const sk::Program* p = older ? nullptr : program();
  if (!p && !older && !g_err.empty()) return nullptr;
  std::string o = "{\"branch\":" + q(g_branch) + ",\"exists\":" + (p ? "true" : "false") + ",\"old_store\":" + (old ? "true" : "false");
  if (p) o += ",\"trust\":\"" + trust_of(*p) + "\",\"program\":" + sk::summary_json(*p);
  return ret(o + "}");
}
// Reading the branch's program: each loads it (once per version) and runs it.
const char* store_ask(const char* name, int limit) {
  const sk::Program* p = program();
  return p ? ret(sk::ask(*p, name ? name : "", limit > 0 ? (size_t)limit : 20)) : fail(no_program());
}
const char* store_path(const char* a, const char* b) {
  const sk::Program* p = program();
  return p ? ret(sk::path(*p, a ? a : "", b ? b : "")) : fail(no_program());
}
// A Conforma source (src/conforma.cpp) run on the branch's program: what it shows, as text, or its problems, one a line.
// store_conforma_ok(): whether the last one ran with no problem and every expect held.
static bool g_conforma_ok = false;
const char* store_conforma(const char* src) {
  g_conforma_ok = false;
  const sk::Program* p = program();
  if (!p) return fail(no_program());
  std::string o;
  g_conforma_ok = cfm::run(*p, src ? src : "", o);
  return ret(o);
}
int store_conforma_ok() { return g_conforma_ok ? 1 : 0; }
// The reasoner run on the branch's program: op (one that reads, read_op) with its argument, refs the document names the
// caller knows (one per line; "" none). The answer is the reasoner's, each statement shown as its typed line.
const char* store_run(const char* op, const char* arg, const char* refs) {
  const sk::Program* p = program();
  if (!p) return fail(no_program());
  const std::string o = op ? op : "";
  if (!read_op(o)) return fail("not an op a program is run with (it reads knowledge and changes none): " + o);
  return ret(run_program(*p, o, arg ? arg : "", refs ? refs : ""));
}
// What a change to an entity reaches: the reasoner's impact report (impact.report) on the branch's program, at most
// `hops` hops (5 when 0).
const char* store_impact(const char* name, int hops) {
  const sk::Program* p = program();
  if (!p) return fail(no_program());
  return ret(run_program(*p, "impact.report", std::string(name ? name : "") + "\t" + std::to_string(hops > 0 ? hops : 5), ""));
}
// What the branch's program finds: {"conflicts": the reasoner's conflicts, "rule_violations": its figures that break a rule}.
const char* store_findings() {
  const sk::Program* p = program();
  if (!p) return fail(no_program());
  const std::string c = run_program(*p, "conflicts", "", ""), r = run_program(*p, "rule_violations", "", "");
  return ret("{\"conflicts\":" + c + ",\"rule_violations\":" + r + "}");
}
const char* store_entities(int limit) {
  const sk::Program* p = program();
  return p ? ret(sk::entities(*p, limit > 0 ? (size_t)limit : 50)) : fail(no_program());
}
const char* store_disasm() {
  const sk::Program* p = program();
  return p ? ret(sk::disasm(*p)) : fail(no_program());
}
// The branch's .synprog as stored (its length is store_ret_len()).
const char* store_export() {
  if (g_dir.empty()) return fail("store not open");
  std::string w;
  if (!read_all(path_of(g_branch), w)) { g_err = ""; return fail(no_program()); }
  return ret(w);
}
// A program's bytes in chunks (store_put_chunk), then added to the branch (its gates joined to the branch's), or made the branch's, as it came
// and with its signature, when it has none. A program of the reading the branch holds (its digest, or the same totals and
// gates) adds nothing.
int store_import_begin() {  // needs no open store: store_synprog_read reads what was fed without one
  if (g_ingest) { g_err = "an ingest is going: end it first"; return -1; }
  g_feed.clear();
  g_importing = true;
  return 0;
}
const char* store_import_end() {
  if (!g_importing) return fail("no import begun");
  g_importing = false;
  if (g_dir.empty()) { g_feed.clear(); return fail("store not open"); }
  const std::string data = std::move(g_feed);
  g_feed.clear();
  sk::Program in;
  std::string why;
  if (!sk::read(data, in, why)) return fail("not a meaning program this store takes: " + why);
  const sk::Program* cur = program();
  if (!cur && !g_err.empty()) return nullptr;
  const bool had = cur != nullptr;
  bool same = false;
  if (!had) {  // the branch's first program: kept as it came, with its signature
    if (!write_atomic(path_of(g_branch), data)) return nullptr;
  } else if (cur->digest == in.digest || same_reading(*cur, in)) {
    same = true;  // what it read is what the branch read: nothing to add
  } else {
    sk::Sketch s;
    if (!sketch_of(g_branch, s)) return nullptr;
    if (!s.merge(data, why)) return fail(why);
    if (!commit(g_branch, s)) return nullptr;
  }
  const sk::Program* p = program();
  if (!p) return fail(no_program());
  return ret("{\"branch\":" + q(g_branch) + ",\"merged\":" + (had && !same ? "true" : "false") + ",\"unchanged\":" + (same ? "true" : "false") +
             ",\"from_trust\":\"" + trust_of(in) + "\",\"program\":" + sk::summary_json(*p) + "}");
}
// Reads the branch's program and checks it whole (header, digest, structure, signature): {"ok", "digest", "previous",
// "trust", "signer", "bytes"}, or {"ok":false,"problem"}.
const char* store_verify() {
  if (g_dir.empty()) return fail("store not open");
  std::string w, why;
  if (!read_all(path_of(g_branch), w)) { g_err = ""; return fail(no_program()); }
  sk::Program p;
  if (!sk::read(w, p, why)) return ret("{\"ok\":false,\"problem\":" + q(why) + "}");
  return ret("{\"ok\":true,\"digest\":\"" + sk::hexs(p.digest) + "\",\"previous\":\"" + sk::hexs(p.prev) + "\",\"trust\":\"" + trust_of(p) + "\"" +
             (p.signer.empty() ? std::string() : ",\"signer\":\"" + sk::hexs(p.signer) + "\"") + ",\"bytes\":" + std::to_string(p.wire) + "}");
}

// The branches: [{"name","bytes","text_bytes","facts","entities","digest"}], main first.
const char* store_branches() {
  if (g_dir.empty()) return fail("store not open");
  std::vector<std::string> names;
  if (DIR* d = opendir(g_dir.c_str())) {
    while (dirent* e = readdir(d)) {
      const std::string n = e->d_name;
      if (n.size() > 8 && n.compare(n.size() - 8, 8, ".synprog") == 0 && valid_branch(n.substr(0, n.size() - 8))) names.push_back(n.substr(0, n.size() - 8));
    }
    closedir(d);
  }
  std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) { return (a == "main") != (b == "main") ? a == "main" : a < b; });
  std::string o;
  for (auto& n : names) {
    const sk::Program* p = program(n);
    o += (o.empty() ? "" : ",") + std::string("{\"name\":") + q(n);
    if (p) o += ",\"bytes\":" + std::to_string(p->wire) + ",\"text_bytes\":" + std::to_string(p->t.bytes) + ",\"facts\":" + std::to_string(p->facts.size()) +
                ",\"entities\":" + std::to_string(p->names.size()) + ",\"digest\":\"" + sk::hexs(p->digest) + "\"";
    else o += ",\"problem\":" + q(g_err);
    o += "}";
  }
  return ret("[" + o + "]");
}
// A new branch holding a copy of `from`'s program ("" or NULL: main; an empty program when main has none yet).
const char* store_branch_create(const char* name, const char* from) {
  if (g_dir.empty()) return fail("store not open");
  const std::string n = name ? name : "", f = from && *from ? from : "main";
  if (!valid_branch(n)) return fail("not a branch name: " + n);
  if (!valid_branch(f)) return fail("not a branch name: " + f);
  if (exists(path_of(n))) return fail("branch exists: " + n);
  std::string w;
  if (!read_all(path_of(f), w)) {
    if (f != "main") return fail("no such branch: " + f);
    sk::Sketch s;
    w = s.write(g_seed);
  }
  if (!mkdirs(g_dir + "/.fork") || !write_atomic(fork_of(n), w) || !write_atomic(path_of(n), w)) return fail(g_err.empty() ? "cannot make " + n : g_err);
  return ret("{\"name\":" + q(n) + ",\"from\":" + q(f) + "}");
}
int store_branch_delete(const char* name) {
  if (g_dir.empty()) { g_err = "store not open"; return -1; }
  const std::string n = name ? name : "";
  if (!valid_branch(n)) { g_err = "not a branch name: " + n; return -1; }
  if (n == "main") { g_err = "main is not deleted"; return -1; }
  if (unlink(path_of(n).c_str()) != 0) { g_err = "no such branch: " + n; return -1; }
  unlink(fork_of(n).c_str());
  g_cache.p.reset();
  return 0;
}
// Adds what `branch` read since the current branch last took it (the fork point of whichever of the two has one, else all of
// it) to the current branch's program and writes its new version; the fork point becomes `branch`'s program, now in both.
const char* store_merge(const char* branch) {
  if (g_dir.empty()) return fail("store not open");
  const std::string b = branch ? branch : "";
  if (!valid_branch(b) || b == g_branch) return fail("merge takes another branch");
  std::string w, base, why;
  if (!read_all(path_of(b), w)) return fail("no such branch: " + b);
  const std::string fork = exists(fork_of(b)) ? fork_of(b) : exists(fork_of(g_branch)) ? fork_of(g_branch) : "";
  if (!fork.empty() && !read_all(fork, base)) return fail("cannot read " + fork);
  sk::Sketch s;
  if (!sketch_of(g_branch, s)) return nullptr;
  if (!s.merge(w, why, base)) return fail(b + ": " + why);
  if (!commit(g_branch, s)) return nullptr;
  if (!fork.empty() && !write_atomic(fork, w)) return nullptr;
  const sk::Program* p = program();
  if (!p) return fail(no_program());
  return ret("{\"into\":" + q(g_branch) + ",\"from\":" + q(b) + ",\"since_fork\":" + (fork.empty() ? "false" : "true") + ",\"program\":" + sk::summary_json(*p) + "}");
}

// Reads the bytes fed since store_import_begin as a program, storing nothing: op "inspect" (its summary), "disasm" (its
// circuits as text) or "verify" ({"ok",...}). An earlier format's program is inspected only.
const char* store_synprog_read(const char* op) {
  if (!g_importing) return fail("no program fed (store_import_begin, then store_put_chunk)");
  g_importing = false;
  const std::string data = std::move(g_feed), o = op ? op : "";
  g_feed.clear();
  std::string why;
  if (sk::is_sketch(data)) {
    sk::Program p;
    if (!sk::read(data, p, why)) return o == "verify" ? ret("{\"ok\":false,\"problem\":" + q(why) + "}") : fail(why);
    if (o == "inspect") return ret(sk::summary_json(p));
    if (o == "disasm") return ret(sk::disasm(p));
    if (o == "verify") return ret("{\"ok\":true,\"digest\":\"" + sk::hexs(p.digest) + "\",\"trust\":\"" + trust_of(p) + "\",\"bytes\":" + std::to_string(p.wire) + "}");
    return fail("unknown op: " + o);
  }
  if (o == "inspect") {
    const std::string r = syn::inspect_json(data, 64);
    if (r.compare(0, 9, "{\"error\":") == 0) { Parser ps(r); return fail(ps.all().at("error").s); }
    return ret(r);
  }
  if (o == "verify") return ret("{\"ok\":false,\"problem\":\"not a meaning program of this version (format " + std::to_string(sk::kVersion) + ")\"}");
  return fail("not a meaning program of this version (format " + std::to_string(sk::kVersion) + ")");
}

// Signs every version written from now on with the Ed25519 key whose seed is `seed_hex` (64 hex digits); "" or NULL: unsigned.
int store_sign_with(const char* seed_hex) {
  std::string h = seed_hex ? seed_hex : "";
  while (!h.empty() && isspace((unsigned char)h.back())) h.pop_back();
  if (h.empty()) { g_seed.clear(); return 0; }
  const std::string seed = crypto::unhex(h);
  if (seed.size() != 32) { g_err = "a signing key is 64 hex digits (an Ed25519 seed)"; return -1; }
  g_seed = seed;
  return 0;
}
// The public keys (hex, separated by commas, spaces or newlines) trusted to sign; "" trusts only the writer's own.
int store_trust(const char* keys) {
  std::vector<std::string> t;
  std::string k;
  const std::string s = (keys ? keys : std::string()) + ",";
  for (char c : s) {
    if (c != ',' && c != ' ' && c != '\n' && c != '\t' && c != '\r') { k += c; continue; }
    if (k.empty()) continue;
    const std::string pk = crypto::unhex(k);
    if (pk.size() != 32) { g_err = "a trusted key is 64 hex digits (an Ed25519 public key): " + k; return -1; }
    t.push_back(pk);
    k.clear();
  }
  g_trust.swap(t);
  return 0;
}
// A new Ed25519 key: {"seed": 64 hex digits (secret: what store_sign_with takes), "public": 64 hex digits}.
const char* store_keygen() {
  const std::string seed = crypto::random_bytes(32);
  if (seed.size() != 32) return fail("no random source");
  return ret("{\"seed\":" + q(crypto::hex(seed)) + ",\"public\":" + q(crypto::hex(crypto::ed25519_public(seed))) + "}");
}
}  // extern "C"

#ifdef MEANING_OPFS
// The browser's on-disk storage (the origin private file system) as a directory: the threaded build links WasmFS, whose OPFS
// backend must be made off the browser's main thread (its proxy thread is spawned and waited for), so store_opfs_begin starts
// a thread that makes it and mounts it at `path`, and the page polls store_opfs_state: 0 not begun, 1 mounting, 2 mounted,
// -1 failed. Files under `path` then live on disk, not in memory.
#include <emscripten/wasmfs.h>
#include <pthread.h>
namespace {
std::atomic<int> g_opfs_state{0};
char g_opfs_path[256];
void* opfs_mount(void*) {
  backend_t b = wasmfs_create_opfs_backend();
  const int rc = b ? wasmfs_create_directory(g_opfs_path, 0777, b) : -1;
  g_opfs_state.store(rc == 0 ? 2 : -1, std::memory_order_release);
  return nullptr;
}
}  // namespace
extern "C" {
int store_opfs_begin(const char* path) {
  int was = 0;
  if (strlen(path) >= sizeof g_opfs_path) return -1;
  if (!g_opfs_state.compare_exchange_strong(was, 1)) return was;
  strcpy(g_opfs_path, path);
  pthread_t t;
  if (pthread_create(&t, nullptr, opfs_mount, nullptr) != 0) { g_opfs_state.store(-1); return -1; }
  pthread_detach(t);
  return 1;
}
int store_opfs_state() { return g_opfs_state.load(std::memory_order_acquire); }
}  // extern "C"
#endif
