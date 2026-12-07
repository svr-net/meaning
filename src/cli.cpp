// meaning-cli: the page's git store and reasoner from a shell, natively (the same C++ as the wasm build, linked with libgit2).
// The repository is a plain git directory, so it can be inspected, pushed and pulled with git itself; a snapshot (export /
// import) moves knowledge between it and the page. Build: make cli LIBGIT2=<native libgit2 prefix>.
//
//   meaning-cli [--repo DIR] [--branch NAME] [--workspace NAME] COMMAND [ARGS]
//     --version                the release, analyzer, record schema and snapshot format
//     put REF [FILE]           store a source (FILE, or stdin); prints the commit or "unchanged"
//     get REF | source REF     the latest analysis (JSON) / the raw source
//     list                     every source's latest analysis, one JSON per line
//     log REF                  versions of a source, newest first: "<commit> <unix time>"
//     reanalyze [REF]          re-run this analyzer over stored sources (one commit, not a version)
//     export [FILE]            the branch as a snapshot (JSON Lines; stdout without FILE)
//     import [FILE]            replay a snapshot's versions onto the branch (FILE, or stdin)
//     branches | branch NAME [FROM] | delete-branch NAME
//     whatif NAME | merge NAME [--force]
//     reason OP [ARG...]       any reasoner op (as reason(op, ...args) on the page) over the branch's history
//     ask QUESTION...          reason ask, with the words joined
//     capsules [--wire] [FILE] every version on the branch as capsules: JSON Lines, or the binary wire format (a packed list)
//     capsule-check            round-trip every version through both encodings and check the rehydrated reasoning
//     rehydrate FILE           read capsules (JSON Lines, wire, or base64 wire lines), verify each, print each record exactly
//     qpu SPEC | qpu-bench     the QPU simulator on the CPU: one circuit spec (JSON), or the benchmark suite; capsule
//                              circuits run the branch's capsules
// The repository defaults to $MEANING_REPO, else ./.meaning (created when missing). --branch acts on a counterfactual
// branch as the page's branch view does; --workspace selects the workspace reasoner ops look at (as the page's switcher).
#include "store.cpp"

#include <functional>

namespace cli {
const char* kUsage =
    "usage: meaning-cli [--repo DIR] [--branch NAME] [--workspace NAME] COMMAND [ARGS]\n"
    "commands: put REF [FILE] | get REF | source REF | list | log REF | reanalyze [REF] | export [FILE] | import [FILE]\n"
    "          branches | branch NAME [FROM] | delete-branch NAME | whatif NAME | merge NAME [--force]\n"
    "          reason OP [ARG...] | ask QUESTION...\n"
    "          capsules [--wire] [FILE] | capsule-check | rehydrate FILE | qpu SPEC | qpu-bench\n";

bool read_file(const std::string& path, std::string& out) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  char b[65536];
  size_t k;
  out.clear();
  while ((k = fread(b, 1, sizeof b, f)) > 0) out.append(b, k);
  fclose(f);
  return true;
}
bool write_file(const std::string& path, const std::string& data) {
  FILE* f = fopen(path.c_str(), "wb");
  if (!f) return false;
  const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
  return fclose(f) == 0 && ok;
}

// Runs one command. `input` reads stdin (only called by commands that take it). Output goes to `out`, a message to `err`;
// returns the exit status. The store is closed again before returning, so calls can follow each other in one process.
int run(std::vector<std::string> args, const std::function<std::string()>& input, std::string& out, std::string& err) {
  const char* env = getenv("MEANING_REPO");
  std::string repo = env && *env ? env : ".meaning", branch, workspace;
  if (!args.empty() && (args[0] == "--version" || args[0] == "version")) {
    out = std::string("meaning-cli ") + kReleaseVersion + " (analyzer " + kAnalyzerVersion + ", schema " + kSchemaVersion + ", snapshot " + std::to_string(kSnapshotVersion) + ")\n";
    return 0;
  }
  while (!args.empty() && args[0].size() > 2 && args[0].compare(0, 2, "--") == 0) {
    const std::string flag = args[0];
    if (args.size() < 2 || (flag != "--repo" && flag != "--branch" && flag != "--workspace")) { err = "unknown option " + flag + "\n" + kUsage; return 2; }
    (flag == "--repo" ? repo : flag == "--branch" ? branch : workspace) = args[1];
    args.erase(args.begin(), args.begin() + 2);
  }
  if (args.empty() || args[0] == "help" || args[0] == "--help") { out = kUsage; return args.empty() ? 2 : 0; }
  const std::string cmd = args[0];
  const std::vector<std::string> a(args.begin() + 1, args.end());
  auto need = [&](size_t lo, size_t hi) { return a.size() >= lo && a.size() <= hi; };
  auto source_arg = [&](size_t i, std::string& data) {  // FILE at a[i], or stdin
    if (a.size() > i && a[i] != "-") { if (!read_file(a[i], data)) { err = "cannot read " + a[i]; return false; } return true; }
    data = input();
    return true;
  };
  if (store_open(repo.c_str()) < 0) { err = std::string("cannot open ") + repo + ": " + store_error(); return 1; }
  struct Close { ~Close() { store_close(); } } closer;
  if (store_use(branch.c_str()) < 0) { err = store_error(); return 1; }
  auto give = [&](const char* r) {  // a store result, or its error
    if (!r) { err = store_error(); return 1; }
    out.assign(r, (size_t)store_ret_len());
    if (out.empty() || out.back() != '\n') out += '\n';
    return 0;
  };
  auto load = [&]() -> bool {  // the reasoner over the branch's history, looking at the chosen workspace
    if (!store_reason_load()) { err = store_error(); return false; }
    if (!workspace.empty()) {  // a workspace the store has, or "*" (all)
      const std::string list = reason_impl("workspace", "");
      Parser p(list);
      const J ws = p.val();
      std::string names;
      bool known = workspace == "*";
      for (const J& w : ws.at("workspaces").a) { names += (names.empty() ? "" : ", ") + w.at("name").s; known |= w.at("name").s == workspace; }
      if (!known) { err = "no workspace " + workspace + " (the store has: " + names + ", or * for all)"; return false; }
      reason_impl("workspace", workspace);
    }
    return true;
  };
  if (cmd == "put" && need(1, 2)) {
    std::string data;
    if (!source_arg(1, data) || store_put_begin(a[0].c_str()) < 0) { if (err.empty()) err = store_error(); return 1; }
    store_put_chunk(data.data(), (int)data.size());
    return give(store_put_end());
  }
  if (cmd == "get" && need(1, 1)) return give(store_get(a[0].c_str()));
  if (cmd == "source" && need(1, 1)) { const char* r = store_source(a[0].c_str()); if (!r) { err = store_error(); return 1; } out.assign(r, (size_t)store_ret_len()); return 0; }
  if ((cmd == "list" && need(0, 0)) || (cmd == "log" && need(1, 1))) {
    if ((cmd == "list" ? store_list_begin() : store_log_begin(a[0].c_str())) < 0) { err = store_error(); return 1; }
    for (const char* o; (o = store_next());) out += std::string(o) + "\n";
    return 0;
  }
  if (cmd == "reanalyze" && need(0, 1)) return give(store_reanalyze(a.empty() ? "" : a[0].c_str()));
  if (cmd == "export" && need(0, 1)) {
    const char* r = store_export();
    if (!r) { err = store_error(); return 1; }
    if (a.empty()) { out = r; return 0; }
    if (!write_file(a[0], r)) { err = "cannot write " + a[0]; return 1; }
    out = std::string(r).substr(0, std::string(r).find('\n') + 1);  // the header says what was written
    return 0;
  }
  if (cmd == "import" && need(0, 1)) {
    std::string data;
    if (!source_arg(0, data)) return 1;
    store_import_begin();
    store_put_chunk(data.data(), (int)data.size());
    return give(store_import_end());
  }
  if (cmd == "branches" && need(0, 0)) return give(store_branches());
  if (cmd == "branch" && need(1, 2)) return give(store_branch_create(a[0].c_str(), a.size() > 1 ? a[1].c_str() : ""));
  if (cmd == "delete-branch" && need(1, 1)) { if (store_branch_delete(a[0].c_str()) < 0) { err = store_error(); return 1; } out = "deleted " + a[0] + "\n"; return 0; }
  if (cmd == "whatif" && need(1, 1)) return give(store_whatif(a[0].c_str()));
  if (cmd == "merge" && need(1, 2) && (a.size() == 1 || a[1] == "--force")) return give(store_merge(a[0].c_str(), a.size() > 1));
  if (cmd == "capsules" && need(0, 2)) {
    std::vector<std::string> b(a);
    const bool wire = !b.empty() && b[0] == "--wire";
    if (wire) b.erase(b.begin());
    if (b.size() > 1) { err = "usage: capsules [--wire] [FILE]"; return 2; }
    const char* r = store_capsules(wire ? 1 : 0);
    if (!r) { err = store_error(); return 1; }
    const std::string data(r, (size_t)store_ret_len());
    if (b.empty()) { out = data; return 0; }
    if (!write_file(b[0], data)) { err = "cannot write " + b[0]; return 1; }
    out = "wrote " + std::to_string(data.size()) + " bytes to " + b[0] + "\n";
    return 0;
  }
  if (cmd == "capsule-check" && need(0, 0)) return give(store_capsule_check());
  if (cmd == "rehydrate" && need(0, 1)) {
    std::string data;
    if (!source_arg(0, data)) return 1;
    std::vector<cap::Capsule> cs;
    std::string why;
    std::vector<std::string> wires;
    if (cap::unpack(data, wires)) {
      for (auto& w : wires) { cap::Capsule c; if (!cap::verify_wire(w, c, why)) { err = why; return 1; } cs.push_back(std::move(c)); }
    } else if (!cap::read_set(data, cs, why)) { err = why; return 1; }
    for (auto& c : cs) out += c.record + "\n";
    return 0;
  }
  if ((cmd == "qpu" && need(1, 1)) || (cmd == "qpu-bench" && need(0, 0))) {
    if (store_capsules(0) == nullptr) { err = store_error(); return 1; }  // the branch's capsules are the capsule circuits' batch
    out = reason_impl(cmd == "qpu" ? "qpu.run" : "qpu.bench", cmd == "qpu" ? a[0] : "") + "\n";
    return out.compare(0, 9, "{\"error\":") == 0 ? 1 : 0;
  }
  if ((cmd == "reason" && !a.empty()) || (cmd == "ask" && !a.empty())) {
    if (!load()) return 1;
    std::string arg;
    if (cmd == "ask") for (size_t i = 0; i < a.size(); i++) arg += (i ? " " : "") + a[i];
    else for (size_t i = 1; i < a.size(); i++) arg += (i > 1 ? "\t" : "") + a[i];
    out = reason_impl(cmd == "ask" ? "ask" : a[0], arg) + "\n";
    return out.compare(0, 9, "{\"error\":") == 0 ? 1 : 0;
  }
  err = "bad command or arguments: " + cmd + "\n" + kUsage;
  return 2;
}
}  // namespace cli

#ifndef MEANING_CLI_NO_MAIN
#include <iostream>
#include <sstream>
int main(int argc, char** argv) {
  std::string out, err;
  const int rc = cli::run(std::vector<std::string>(argv + 1, argv + argc), [] { std::stringstream ss; ss << std::cin.rdbuf(); return ss.str(); }, out, err);
  fwrite(out.data(), 1, out.size(), stdout);
  if (!err.empty()) fprintf(stderr, "meaning-cli: %s\n", err.c_str());
  return rc;
}
#endif
