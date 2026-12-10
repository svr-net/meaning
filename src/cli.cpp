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
//     mmprog SUB ...           meaning micro-programs (src/mmprog.cpp): .mmprog bytecode, or its JSON envelope with --json
//       export [--profile lossless-full|micro-compact] [--at COMMIT] [--since COMMIT | --base FILE] [--no-deflate] [--json] [FILE]
//                              the branch as a program (a delta with --since or --base); with FILE, prints its telemetry
//       import [--base FILE] [FILE]   replay a lossless-full program's versions onto the branch (idempotent; rolled back on failure)
//       inspect [--base FILE] FILE    header, telemetry, capsules and the first ops disassembled
//       run MODE [--base FILE] FILE   re-execute in classical | qpu | parity | all; exit 1 unless every mode matches
//       delta BASE TARGET [FILE] | apply BASE DELTA [FILE]   make or apply a delta program
//       demo                   the self-check over the demo's versions (round trips, profiles, deltas, errors, parity)
//     synprog SUB ...          synaptic micro-programs (src/synaptic.cpp): .synprog bytecode, or its JSON envelope with --json
//       export [--profile lossless-full|synaptic-compact] [--at COMMIT] [--append FILE] [--no-deflate] [--json] [CODEC] [--compare] [FILE]
//                              the branch as a program grown one segment per commit (with --append, FILE's program grown
//                              by the commits it does not have: its bytes unchanged). CODEC (format 3; each the profile's
//                              default when absent): --single-witness group_all|compact_single_witness, --frames
//                              keep_frames|intern_templates|drop_frames, --derived materialize|rebuild, --tables inline|interned.
//                              --compare adds the program's bytes against the raw text, .mmprog and micro-compact
//       append FILE [OUT]      the same, written back to FILE (or OUT); nothing new is a no-op
//       import [FILE]          replay a lossless-full program's versions onto the branch (idempotent; rolled back on failure)
//       inspect FILE | verify FILE   header, segments, telemetry (meaning groups, witnesses) and ops | each source and
//                              witness span against the branch, and parity
//       run MODE [--max-pipeline-bytes N] FILE   every commit's passes in classical | qpu | parity | all; exit 1 unless all match
//       parity FILE            run parity FILE
//       demo | stress [ENTITIES]   the self-check over the demo | bounded dispatch at scale
//       codecs [demo|stress [ENTITIES]|branch] [--no-runs] [--variants A,B]   every codec variant over the same versions:
//                              bytes and ratios, records, round trip and parity; exit 1 unless all hold
//     ingest --out FILE [--index FILE] [--wire] [--rows] [--ref R] [--commit C] [--time T] [--max-segment N] [--batch N] [FILE...|-]
//                              stream documents into capsules in bounded memory (src/stream.cpp): each FILE (or stdin) is
//                              read 64 KiB at a time, cut into parts of at most N bytes (65536) at the best boundary, each
//                              part analysed and made a capsule, written to --out as it is made (JSON Lines, or base64 wire
//                              lines with --wire); --index gets a line per part (its place in its document) and per document
//                              (bytes, lines, parts, SHA-1). With --rows each FILE is a datasets-server answer (FineWeb-Edu's
//                              /rows or /filter) and each row's text a document, R/<row_idx>. No store is opened
//     verify-capsules FILE     a capsule stream (JSON Lines or base64 wire lines) read a line at a time, each capsule verified
//                              (its record against its record id, and the capsule against what the record encodes to)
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
    "          capsules [--wire] [FILE] | capsule-check | rehydrate FILE | qpu SPEC | qpu-bench\n"
    "          mmprog export [--profile P] [--at C] [--since C | --base F] [--no-deflate] [--json] [FILE]\n"
    "          mmprog import [--base F] [FILE] | mmprog inspect [--base F] FILE | mmprog run MODE [--base F] FILE\n"
    "          mmprog delta BASE TARGET [FILE] | mmprog apply BASE DELTA [FILE] | mmprog demo\n"
    "          synprog export [--profile P] [--at C] [--append F] [--no-deflate] [--json] [--single-witness S] [--frames F] [--derived D]\n"
    "                         [--tables T] [--compare] [FILE] | synprog append FILE [OUT]\n"
    "          synprog import [FILE] | synprog inspect FILE | synprog verify FILE | synprog run MODE [--max-pipeline-bytes N] FILE | synprog parity FILE\n"
    "          synprog demo | synprog stress [ENTITIES] | synprog codecs [demo|stress [ENTITIES]|branch] [--no-runs] [--variants A,B]\n"
    "          ingest --out FILE [--index FILE] [--wire] [--rows] [--ref R] [--commit C] [--time T] [--max-segment N] [--batch N] [FILE...|-]\n"
    "          verify-capsules FILE\n";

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

// `meaning-cli mmprog ...` on the open store (see the header). Programs are read as .mmprog bytes, base64 or an envelope.
int mmprog(const std::vector<std::string>& a, const std::function<std::string()>& input, std::string& out, std::string& err) {
  const std::string sub = a[0];
  std::vector<std::string> pos;
  std::string profile, at, since, base_file;
  bool as_json = false, deflate = true;
  for (size_t i = 1; i < a.size(); i++) {
    const std::string& x = a[i];
    std::string* dst = x == "--profile" ? &profile : x == "--at" ? &at : x == "--since" ? &since : x == "--base" ? &base_file : nullptr;
    if (dst) { if (i + 1 >= a.size()) { err = x + " wants a value\n" + kUsage; return 2; } *dst = a[++i]; }
    else if (x == "--json") as_json = true;
    else if (x == "--no-deflate") deflate = false;
    else if (x.size() > 2 && x.compare(0, 2, "--") == 0) { err = "unknown option " + x + "\n" + kUsage; return 2; }
    else pos.push_back(x);
  }
  std::string base;
  if (!base_file.empty() && !read_file(base_file, base)) { err = "cannot read " + base_file; return 1; }
  auto program = [&](const std::string& path, std::string& wire) {  // a program file as .mmprog bytes
    std::string data, why;
    if (path == "-") data = input();
    else if (!read_file(path, data)) { err = "cannot read " + path; return false; }
    if (!mm::read_any(data, wire, why)) { err = path + ": " + why; return false; }
    return true;
  };
  auto feed_base = [&]() {  // the --base program, for the next export or import
    if (base.empty()) return true;
    store_import_begin();
    store_put_chunk(base.data(), (int)base.size());
    if (store_mmprog_base() < 0) { err = store_error(); return false; }
    return true;
  };
  // An envelope as the program's bytes (the envelope itself with --json), to FILE (pos[file_at]) or stdout; with FILE, the
  // telemetry is printed.
  auto emit = [&](const std::string& env, size_t file_at) {
    Parser p(env);
    const J j = p.all();
    if (!p.ok || j.t != 'o') { err = "not an envelope"; return 1; }
    if (j.at("error").t == 's') { err = j.at("error").s; return 1; }
    std::string bytes = env + "\n";
    if (!as_json && !cap::unb64(j.at("program").s, bytes)) { err = "the envelope's program is not base64"; return 1; }
    if (pos.size() <= file_at) { out = bytes; return 0; }
    if (!write_file(pos[file_at], bytes)) { err = "cannot write " + pos[file_at]; return 1; }
    const size_t t = env.find("\"telemetry\":"), e = env.find(",\"program\":\"");
    out = "wrote " + std::to_string(bytes.size()) + " bytes to " + pos[file_at] + "\n" + (t != std::string::npos && e != std::string::npos && e > t ? env.substr(t + 12, e - t - 12) + "\n" : "");
    return 0;
  };
  if (sub == "export" && pos.size() <= 1) {
    if (!since.empty() && !base.empty()) { err = "give --since or --base, not both"; return 2; }
    if (!profile.empty() && profile != "lossless-full" && profile != "micro-compact") { err = "--profile is lossless-full or micro-compact"; return 2; }
    std::string spec = "{\"deflate\":" + std::string(deflate ? "true" : "false");
    if (!profile.empty()) spec += ",\"profile\":" + q(profile);
    if (!at.empty()) spec += ",\"at\":" + q(at);
    if (!since.empty()) spec += ",\"since\":" + q(since);
    if (!base.empty()) spec += ",\"delta\":true";
    spec += "}";
    if (!feed_base()) return 1;
    const char* r = store_mmprog_export(spec.c_str());
    if (!r) { err = store_error(); return 1; }
    return emit(r, 0);
  }
  if (sub == "import" && pos.size() <= 1) {
    std::string data;
    if (pos.empty() || pos[0] == "-") data = input();
    else if (!read_file(pos[0], data)) { err = "cannot read " + pos[0]; return 1; }
    if (!feed_base()) return 1;
    store_import_begin();
    store_put_chunk(data.data(), (int)data.size());
    const char* r = store_import_end();
    if (!r) { err = store_error(); return 1; }
    out = std::string(r) + "\n";
    return 0;
  }
  if ((sub == "inspect" && pos.size() == 1) || (sub == "run" && pos.size() == 2)) {
    std::string wire;
    if (!program(pos.back(), wire)) return 1;
    out = (sub == "run" ? mm::run_json(pos[0], wire, base) : mm::inspect_json(wire, base, 64)) + "\n";
    if (out.compare(0, 9, "{\"error\":") == 0) { err = out.substr(0, out.size() - 1); out.clear(); return 1; }
    const std::string ok_end = "\"match\":true}\n";
    return sub == "run" && (out.size() < ok_end.size() || out.compare(out.size() - ok_end.size(), ok_end.size(), ok_end) != 0) ? 1 : 0;
  }
  if ((sub == "delta" || sub == "apply") && (pos.size() == 2 || pos.size() == 3)) {
    std::string b, t;
    if (!program(pos[0], b) || !program(pos[1], t)) return 1;
    return emit(reason_impl("mmprog." + sub, cap::b64(b) + "\t" + cap::b64(t)), 2);
  }
  if (sub == "demo" && pos.empty()) {
    out = reason_impl("mmprog.demo", "") + "\n";
    return out.size() > 11 && out.compare(out.size() - 11, 11, "\"ok\":true}\n") == 0 ? 0 : 1;
  }
  err = "bad mmprog command or arguments: " + sub + "\n" + kUsage;
  return 2;
}

// `meaning-cli synprog ...` on the open store (see the header). Programs are read as .synprog bytes, base64 or an envelope.
int synprog(const std::vector<std::string>& a, const std::function<std::string()>& input, std::string& out, std::string& err) {
  const std::string sub = a[0];
  std::vector<std::string> pos;
  std::string profile, at, append_file, pipe_cap, single, frames, derived, tables, variants;
  bool as_json = false, deflate = true, compare = false, runs = true;
  for (size_t i = 1; i < a.size(); i++) {
    const std::string& x = a[i];
    std::string* dst = x == "--profile" ? &profile : x == "--at" ? &at : x == "--append" ? &append_file : x == "--max-pipeline-bytes" ? &pipe_cap :
                       x == "--single-witness" ? &single : x == "--frames" ? &frames : x == "--derived" ? &derived : x == "--tables" ? &tables :
                       x == "--variants" ? &variants : nullptr;
    if (dst) { if (i + 1 >= a.size()) { err = x + " wants a value\n" + kUsage; return 2; } *dst = a[++i]; }
    else if (x == "--json") as_json = true;
    else if (x == "--no-deflate") deflate = false;
    else if (x == "--compare") compare = true;
    else if (x == "--no-runs") runs = false;
    else if (x.size() > 2 && x.compare(0, 2, "--") == 0) { err = "unknown option " + x + "\n" + kUsage; return 2; }
    else pos.push_back(x);
  }
  auto read_program = [&](const std::string& path, std::string& data) {
    if (path == "-") { data = input(); return true; }
    if (!read_file(path, data)) { err = "cannot read " + path; return false; }
    return true;
  };
  // An envelope as the program's bytes (the envelope itself with --json), to `file` or stdout; with a file, the telemetry.
  auto emit = [&](const std::string& env, const std::string& file) {
    Parser p(env);
    const J j = p.all();
    if (!p.ok || j.t != 'o') { err = "not an envelope"; return 1; }
    if (j.at("error").t == 's') { err = j.at("error").s; return 1; }
    std::string bytes = env + "\n";
    if (!as_json && !cap::unb64(j.at("program").s, bytes)) { err = "the envelope's program is not base64"; return 1; }
    if (file.empty()) { out = bytes; return 0; }
    if (!write_file(file, bytes)) { err = "cannot write " + file; return 1; }
    const size_t t = env.find("\"telemetry\":"), e = env.find(",\"program\":\"");
    std::string extra;
    for (const char* k : {"appended_commits", "appended_bytes"}) if (j.at(k).t == 'd') extra += std::string(extra.empty() ? "" : ", ") + k + " " + jstr(j.at(k));
    out = "wrote " + std::to_string(bytes.size()) + " bytes to " + file + (extra.empty() ? "" : " (" + extra + ")") + "\n" +
          (t != std::string::npos && e != std::string::npos && e > t ? env.substr(t + 12, e - t - 12) + "\n" : "");
    return 0;
  };
  auto read_op = [&](const std::string& op, const std::string& data) {
    store_import_begin();
    store_put_chunk(data.data(), (int)data.size());
    const char* r = store_synprog_read(op.c_str());
    if (!r) { err = store_error(); return 1; }
    out = std::string(r) + "\n";
    const std::string ok_end = (op == "verify" ? "\"ok\":true}\n" : "\"match\":true}\n");
    return op == "inspect" || (out.size() >= ok_end.size() && out.compare(out.size() - ok_end.size(), ok_end.size(), ok_end) == 0) ? 0 : 1;
  };
  // The codec options as spec fields (the engine checks their values).
  std::string codec_spec;
  for (auto& kv : std::vector<std::pair<const char*, const std::string*>>{{"single_witness", &single}, {"frames", &frames}, {"derived", &derived}, {"tables", &tables}})
    if (!kv.second->empty()) codec_spec += std::string(",\"") + kv.first + "\":" + q(*kv.second);
  if (sub == "codecs" && pos.size() <= 2) {
    const std::string src = pos.empty() ? "demo" : pos[0];
    std::string spec = "{\"deflate\":" + std::string(deflate ? "true" : "false") + ",\"runs\":" + (runs ? "true" : "false");
    if (!variants.empty()) {
      spec += ",\"variants\":[";
      size_t n = 0;
      for (size_t b = 0, e; b <= variants.size(); b = e + 1) { e = variants.find(',', b); if (e == std::string::npos) e = variants.size(); if (e > b) spec += (n++ ? "," : "") + q(variants.substr(b, e - b)); }
      spec += "]";
    }
    if (src == "branch") {
      if (pos.size() > 1) { err = "bad synprog command or arguments: codecs branch takes no count\n" + std::string(kUsage); return 2; }
      if (!at.empty()) spec += ",\"at\":" + q(at);
      const char* r = store_synprog_codecs((spec + "}").c_str());
      if (!r) { err = store_error(); return 1; }
      out = std::string(r) + "\n";
    } else if (src == "demo" || src == "stress") {
      if (src == "stress") spec += ",\"source\":\"stress\"" + (pos.size() > 1 ? ",\"entities\":" + std::to_string(atoi(pos[1].c_str())) : std::string());
      else if (pos.size() > 1) { err = "bad synprog command or arguments: codecs demo takes no count\n" + std::string(kUsage); return 2; }
      out = reason_impl("synprog.codecs", spec + "}") + "\n";
      if (out.compare(0, 9, "{\"error\":") == 0) { err = out.substr(0, out.size() - 1); out.clear(); return 1; }
    } else { err = "synprog codecs takes demo, stress [ENTITIES] or branch\n" + std::string(kUsage); return 2; }
    return out.size() > 11 && out.compare(out.size() - 11, 11, "\"ok\":true}\n") == 0 ? 0 : 1;
  }
  if ((sub == "export" && pos.size() <= 1) || (sub == "append" && (pos.size() == 1 || pos.size() == 2))) {
    if (!profile.empty() && profile != "lossless-full" && profile != "synaptic-compact") { err = "--profile is lossless-full or synaptic-compact"; return 2; }
    const std::string base_file = sub == "append" ? pos[0] : append_file;
    std::string spec = "{\"deflate\":" + std::string(deflate ? "true" : "false") + codec_spec;
    if (!profile.empty()) spec += ",\"profile\":" + q(profile);
    if (!at.empty()) spec += ",\"at\":" + q(at);
    if (compare) spec += ",\"compare\":true";
    spec += "}";
    if (!base_file.empty()) {
      std::string base;
      if (!read_program(base_file, base)) return 1;
      store_import_begin();
      store_put_chunk(base.data(), (int)base.size());
      if (store_synprog_base() < 0) { err = store_error(); return 1; }
    }
    const char* r = store_synprog_export(spec.c_str());
    if (!r) { err = store_error(); return 1; }
    // append FILE [OUT]: grown in place unless OUT is given
    return emit(r, sub == "append" ? (pos.size() == 2 ? pos[1] : pos[0]) : pos.empty() ? "" : pos[0]);
  }
  if (sub == "import" && pos.size() <= 1) {
    std::string data;
    if (!read_program(pos.empty() ? "-" : pos[0], data)) return 1;
    store_import_begin();
    store_put_chunk(data.data(), (int)data.size());
    const char* r = store_import_end();
    if (!r) { err = store_error(); return 1; }
    out = std::string(r) + "\n";
    return 0;
  }
  if ((sub == "inspect" || sub == "verify") && pos.size() == 1) {
    std::string data;
    if (!read_program(pos[0], data)) return 1;
    return read_op(sub, data);
  }
  if ((sub == "run" && pos.size() == 2) || (sub == "parity" && pos.size() == 1)) {  // parity FILE: run parity FILE
    const std::string mode = sub == "parity" ? "parity" : pos[0], file = pos.back();
    std::string data, wire, why;
    if (!read_program(file, data)) return 1;
    if (!syn::read_any(data, wire, why)) { err = file + ": " + why; return 1; }
    syn::Caps caps;
    if (!pipe_cap.empty()) caps.max_pipeline_bytes = (uint64_t)std::max(4096.0, atof(pipe_cap.c_str()));
    out = syn::run_json(mode, wire, caps) + "\n";
    if (out.compare(0, 9, "{\"error\":") == 0) { err = out.substr(0, out.size() - 1); out.clear(); return 1; }
    const std::string ok_end = "\"match\":true}\n";
    return out.size() >= ok_end.size() && out.compare(out.size() - ok_end.size(), ok_end.size(), ok_end) == 0 ? 0 : 1;
  }
  if (sub == "demo" && pos.empty()) {
    out = reason_impl("synprog.demo", "") + "\n";
    return out.size() > 11 && out.compare(out.size() - 11, 11, "\"ok\":true}\n") == 0 ? 0 : 1;
  }
  if (sub == "stress" && pos.size() <= 1) {
    out = reason_impl("synprog.stress", pos.empty() ? "{}" : "{\"entities\":" + std::to_string(atoi(pos[0].c_str())) + "}") + "\n";
    return out.size() > 11 && out.compare(out.size() - 11, 11, "\"ok\":true}\n") == 0 ? 0 : 1;
  }
  err = "bad synprog command or arguments: " + sub + "\n" + kUsage;
  return 2;
}

// `meaning-cli ingest ...` (see the header): no store; inputs and outputs are streamed, so nothing is held whole.
int ingest(const std::vector<std::string>& a, std::string& out, std::string& err) {
  stream::Options o;
  std::string out_path, index_path, ref;
  bool wire = false, rows = false;
  std::vector<std::string> inputs;
  for (size_t i = 0; i < a.size(); i++) {
    const std::string& f = a[i];
    const bool more = i + 1 < a.size();
    if (f == "--wire") wire = true;
    else if (f == "--rows") rows = true;
    else if (f == "--out" && more) out_path = a[++i];
    else if (f == "--index" && more) index_path = a[++i];
    else if (f == "--ref" && more) ref = a[++i];
    else if (f == "--commit" && more) o.commit = a[++i];
    else if (f == "--time" && more) o.time = atoll(a[++i].c_str());
    else if (f == "--max-segment" && more) o.max_segment = (size_t)atoll(a[++i].c_str());
    else if (f == "--batch" && more) o.batch = (size_t)atoll(a[++i].c_str());
    else if (f.size() > 1 && f[0] == '-' && f != "-") { err = "bad ingest option " + f + "\n" + kUsage; return 2; }
    else inputs.push_back(f);
  }
  if (out_path.empty()) { err = "ingest needs --out FILE\n" + std::string(kUsage); return 2; }
  if (inputs.empty()) inputs.push_back("-");
  if (!rows && !ref.empty() && inputs.size() > 1) { err = "ingest: --ref names one document; give one FILE (or --rows)"; return 2; }
  FILE* fo = fopen(out_path.c_str(), "wb");
  if (!fo) { err = "cannot write " + out_path; return 1; }
  FILE* fi = index_path.empty() ? nullptr : fopen(index_path.c_str(), "wb");
  if (!index_path.empty() && !fi) { fclose(fo); err = "cannot write " + index_path; return 1; }
  bool wrote = true;
  uint64_t out_bytes = 0;
  auto put = [&](FILE* f, const std::string& s) { if (f && fwrite(s.data(), 1, s.size(), f) != s.size()) wrote = false; };
  stream::Ingest in(
      o,
      [&](const stream::Part& p) {
        const std::string line = (wire ? cap::b64(cap::to_wire(p.capsule)) : cap::to_json(p.capsule)) + "\n";
        out_bytes += line.size();
        put(fo, line);
        put(fi, "{\"part\":" + jquote(p.part_ref) + ",\"ref\":" + jquote(p.ref) + ",\"doc\":" + std::to_string(p.doc) + ",\"index\":" + std::to_string(p.index) +
                    ",\"base_offset\":" + std::to_string(p.base_offset) + ",\"base_line\":" + std::to_string(p.base_line) + ",\"bytes\":" + std::to_string(p.text.size()) +
                    ",\"last\":" + (p.last ? "true" : "false") + ",\"record_id\":\"" + p.capsule.record_id + "\",\"capsule_id\":\"" + p.capsule.id + "\"}\n");
      },
      [&](const stream::Doc& d) {
        put(fi, "{\"document\":" + jquote(d.ref) + ",\"doc\":" + std::to_string(d.doc) + ",\"bytes\":" + std::to_string(d.bytes) + ",\"lines\":" + std::to_string(d.lines) +
                    ",\"parts\":" + std::to_string(d.parts) + ",\"sha1\":\"" + d.sha1 + "\"" + (d.meta.empty() ? "" : ",\"meta\":" + d.meta) + "}\n");
      });
  std::string bad;
  size_t answers = 0;
  for (const std::string& path : inputs) {
    FILE* f = path == "-" ? stdin : fopen(path.c_str(), "rb");
    if (!f) { bad = "cannot read " + path; break; }
    stream::Rows rd;
    const std::string prefix = !ref.empty() ? ref : rows ? "rows" : path == "-" ? "stdin" : path;
    if (rows) {
      rd.on_begin = [&](long long i) { in.begin(prefix + "/" + std::to_string(i)); };
      rd.on_text = [&](const char* p, size_t n) { in.feed(p, n); };
      rd.on_end = [&](long long, const std::string& m) { in.end(m); };
    } else in.begin(prefix);
    char b[65536];
    size_t k;
    while ((k = fread(b, 1, sizeof b, f)) > 0) {
      if (!rows) { in.feed(b, k); continue; }
      rd.feed(b, k);
      if (!rd.error().empty()) break;
    }
    const bool read_err = ferror(f) != 0;
    if (f != stdin) fclose(f);
    if (read_err) { bad = "cannot read " + path; break; }
    if (rows && !rd.finish()) { bad = path + ": " + rd.error(); break; }
    if (rows) answers++; else in.end();
  }
  in.finish();
  const bool closed = fclose(fo) == 0 && (!fi || fclose(fi) == 0);
  if (!bad.empty()) { err = "ingest: " + bad + " (what came before it is in " + out_path + ")"; return 1; }
  if (!wrote || !closed) { err = "cannot write " + out_path + (fi ? " or " + index_path : ""); return 1; }
  out = "{\"documents\":" + std::to_string(in.documents()) + ",\"parts\":" + std::to_string(in.parts()) + ",\"bytes\":" + std::to_string(in.bytes()) +
        (rows ? ",\"answers\":" + std::to_string(answers) : "") + ",\"capsules\":" + std::to_string(in.parts()) + ",\"encoding\":\"" + (wire ? "wire-base64" : "json") +
        "\",\"out\":" + jquote(out_path) + ",\"out_bytes\":" + std::to_string(out_bytes) + ",\"max_segment\":" + std::to_string(std::max<size_t>(o.max_segment, 64)) +
        ",\"peak_held\":" + std::to_string(in.peak_held()) + "}\n";
  return 0;
}
// `meaning-cli verify-capsules FILE`: a capsule stream verified a line at a time (cap::read_set's rules, never the file whole).
int verify_capsules(const std::string& path, std::string& out, std::string& err) {
  FILE* f = path == "-" ? stdin : fopen(path.c_str(), "rb");
  if (!f) { err = "cannot read " + path; return 1; }
  std::string line, why;
  size_t capsules = 0, lineno = 0;
  uint64_t record_bytes = 0;
  stream::Sha1 records;  // over every record, in order
  bool ok = true;
  auto take = [&] {
    lineno++;
    std::vector<cap::Capsule> cs;
    if (!cap::read_set(line, cs, why)) { err = path + ": line " + std::to_string(lineno) + ": " + why; ok = false; }
    for (auto& c : cs) { capsules++; record_bytes += c.record.size(); records.update(c.record.data(), c.record.size()); }
    line.clear();
  };
  char b[65536];
  size_t k;
  while (ok && (k = fread(b, 1, sizeof b, f)) > 0) {
    for (size_t i = 0; i < k && ok; i++) {
      if (b[i] != '\n') { line += b[i]; continue; }
      take();
    }
  }
  if (ok && !line.empty()) take();
  if (f != stdin) fclose(f);
  if (!ok) return 1;
  out = "{\"capsules\":" + std::to_string(capsules) + ",\"record_bytes\":" + std::to_string(record_bytes) + ",\"records_sha1\":\"" + records.hex() + "\",\"verified\":true}\n";
  return 0;
}

// Runs one command. `input` reads stdin (only called by commands that take it). Output goes to `out`, a message to `err`;
// returns the exit status. The store is closed again before returning, so calls can follow each other in one process.
int run(std::vector<std::string> args, const std::function<std::string()>& input, std::string& out, std::string& err) {
  const char* env = getenv("MEANING_REPO");
  std::string repo = env && *env ? env : ".meaning", branch, workspace;
  if (!args.empty() && (args[0] == "--version" || args[0] == "version")) {
    out = std::string("meaning-cli ") + kReleaseVersion + " (analyzer " + kAnalyzerVersion + ", schema " + kSchemaVersion + ", snapshot " + std::to_string(kSnapshotVersion) + ", mmprog " + std::to_string(kMmprogVersion) + ", synprog " + std::to_string(kSynprogVersion) + ")\n";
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
  if (cmd == "ingest") return ingest(a, out, err);  // no store
  if (cmd == "verify-capsules") { if (a.size() != 1) { err = "usage: verify-capsules FILE"; return 2; } return verify_capsules(a[0], out, err); }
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
  if (cmd == "mmprog" && !a.empty()) return mmprog(a, input, out, err);
  if (cmd == "synprog" && !a.empty()) return synprog(a, input, out, err);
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
