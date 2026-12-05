// Git-repo store for meaning records, built on libgit2.
// Each source ref maps to one file <hash(ref)>.json; every changed analysis becomes a commit, so git history is the version history.
// Usage: meaning-store <repo> put <ref>   (text on stdin; prints commit id, or "unchanged")
//        meaning-store <repo> get <ref>   (latest JSON)
//        meaning-store <repo> log <ref>   (commit id + time per version, newest first)
//        meaning-store <repo> list        (latest JSON of every source, one per line)
#include <git2.h>

#include <iostream>
#include <sstream>

#include "meaning.cpp"

namespace {
int fail(const char* what) {
  const git_error* e = git_error_last();
  std::cerr << what << ": " << (e ? e->message : "error") << "\n";
  return 1;
}
std::string path_for(const std::string& ref) { return hash(ref) + ".json"; }
const std::string kPrefix = "meaning: ";
}  // namespace

int main(int argc, char** argv) {
  if (argc < 3 || (argc < 4 && std::string(argv[2]) != "list")) {
    std::cerr << "usage: meaning-store <repo> put|get|log <ref> | list\n"; return 2;
  }
  const std::string cmd = argv[2], ref = argc > 3 ? argv[3] : "", file = path_for(ref);
  git_libgit2_init();
  git_repository* repo = nullptr;
  int rc = 0;
  if (git_repository_init(&repo, argv[1], 0) < 0) return fail("init");

  git_oid head_oid;
  bool has_head = git_reference_name_to_id(&head_oid, repo, "HEAD") == 0;
  git_commit* head = nullptr;
  git_tree* head_tree = nullptr;
  if (has_head) {
    if (git_commit_lookup(&head, repo, &head_oid) < 0 || git_commit_tree(&head_tree, head) < 0) return fail("head");
  }

  if (cmd == "put") {
    std::stringstream ss; ss << std::cin.rdbuf();
    const std::string json = meaning_analyze(ss.str().c_str(), ref.c_str());
    git_oid blob_oid, tree_oid, commit_oid;
    git_treebuilder* tb = nullptr;
    if (git_blob_create_from_buffer(&blob_oid, repo, json.data(), json.size()) < 0) return fail("blob");
    if (git_treebuilder_new(&tb, repo, head_tree) < 0) return fail("treebuilder");
    if (git_treebuilder_insert(nullptr, tb, file.c_str(), &blob_oid, GIT_FILEMODE_BLOB) < 0) return fail("insert");
    if (git_treebuilder_write(&tree_oid, tb) < 0) return fail("tree");
    git_treebuilder_free(tb);
    if (head_tree && git_oid_equal(&tree_oid, git_tree_id(head_tree))) {
      std::cout << "unchanged\n";
    } else {
      git_tree* tree = nullptr; git_signature* sig = nullptr;
      if (git_tree_lookup(&tree, repo, &tree_oid) < 0) return fail("tree lookup");
      if (git_signature_now(&sig, "meaning", "meaning@localhost") < 0) return fail("signature");
      const std::string msg = kPrefix + ref + "\n\nhash: " + hash(ss.str()) + "\n";
      const git_commit* parents[1] = {head};
      if (git_commit_create(&commit_oid, repo, "HEAD", sig, sig, nullptr, msg.c_str(), tree, head ? 1 : 0, parents) < 0)
        return fail("commit");
      char hex[GIT_OID_MAX_HEXSIZE + 1];
      git_oid_tostr(hex, sizeof hex, &commit_oid);
      std::cout << hex << "\n";
      git_tree_free(tree); git_signature_free(sig);
    }
  } else if (cmd == "get") {
    git_tree_entry* entry = nullptr; git_blob* blob = nullptr;
    if (!head_tree || git_tree_entry_bypath(&entry, head_tree, file.c_str()) < 0) { std::cerr << "not found\n"; rc = 1; }
    else if (git_blob_lookup(&blob, repo, git_tree_entry_id(entry)) < 0) return fail("blob");
    else { std::cout.write((const char*)git_blob_rawcontent(blob), (std::streamsize)git_blob_rawsize(blob)); std::cout << "\n"; }
    git_blob_free(blob); git_tree_entry_free(entry);
  } else if (cmd == "list") {
    for (size_t i = 0, n = head_tree ? git_tree_entrycount(head_tree) : 0; i < n; i++) {
      git_blob* blob = nullptr;
      if (git_blob_lookup(&blob, repo, git_tree_entry_id(git_tree_entry_byindex(head_tree, i))) < 0) return fail("blob");
      std::cout.write((const char*)git_blob_rawcontent(blob), (std::streamsize)git_blob_rawsize(blob)); std::cout << "\n";
      git_blob_free(blob);
    }
  } else if (cmd == "log") {
    if (has_head) {
      git_revwalk* w = nullptr;
      git_revwalk_new(&w, repo); git_revwalk_push_head(w);
      git_oid id;
      while (git_revwalk_next(&id, w) == 0) {
        git_commit* c = nullptr; git_commit_lookup(&c, repo, &id);
        if (std::string(git_commit_summary(c)) == kPrefix + ref) {
          char hex[GIT_OID_MAX_HEXSIZE + 1]; git_oid_tostr(hex, sizeof hex, &id);
          std::cout << hex << " " << (long long)git_commit_time(c) << "\n";
        }
        git_commit_free(c);
      }
      git_revwalk_free(w);
    }
  } else { std::cerr << "unknown command\n"; rc = 2; }

  git_tree_free(head_tree); git_commit_free(head); git_repository_free(repo);
  git_libgit2_shutdown();
  return rc;
}
