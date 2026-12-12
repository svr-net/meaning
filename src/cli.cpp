// meaning-cli: the page's git store and reasoner from a shell, natively (the same C++ as the wasm build, linked with libgit2).
// The repository is a plain git directory that holds one synaptic program per branch (src/store.cpp), so it can be inspected,
// pushed and pulled with git itself. Build: make cli LIBGIT2=<native libgit2 prefix>.
//
//   meaning-cli [--repo DIR] [--branch NAME] [--workspace NAME] [--key FILE] [--trust KEYS] COMMAND [ARGS]
//     --key FILE               sign every directory run this command writes with the Ed25519 key in FILE (as keygen writes
//                              it); default $MEANING_KEY, else runs are unsigned
//     --trust KEYS             the public keys (hex, separated by commas; or a file of them) trusted to sign runs: chain
//                              reports a run signed by any other key; default $MEANING_TRUST
//     --version                the release, analyzer, record schema and program format
//     keygen [FILE]            a new Ed25519 key: its secret seed written to FILE (mode 0600, never over a file), or printed
//                              with the public key when no FILE is given
//     chain [--require-signed] the branch's chain checked whole: every run's link, every signature, every shard's blobs
//                              against what the runs recorded; who signed what (JSON); exit 1 unless it holds
//     put REF [FILE]           compile a source (FILE, or stdin) into the branch's program; prints the version or "unchanged"
//     get REF                  the source's latest register, with its statement table (JSON)
//     list                     every source's latest register, one JSON per line
//     log REF                  versions of a source, newest first: "<version> <unix time>"
//     import [FILE]            a program (.synprog, base64 or envelope) onto the branch: an empty one, or one it extends
//     migrate                  compile a 1.x branch (sources and records as files) into a program
//     branches | branch NAME [FROM] | delete-branch NAME
//     whatif NAME | merge NAME [--force]
//     reason OP [ARG...]       any reasoner op (as reason(op, ...args) on the page) over the branch's knowledge
//     ask QUESTION...          reason ask, with the words joined
//     syn SUB ...              .syn programs: rules, budgets, figures, what-ifs and questions as source (src/synlang.cpp)
//       compile FILE           each line's reading, its what-ifs, questions and checks; every problem as FILE:LINE: message
//                              (on stderr, exit 1). Reads no store
//       check [--ref REF] [--source REF=FILE]... FILE   the program on the branch's knowledge, nothing stored (JSON): what it
//                              would introduce (the merge gate), what its bounds break and hold, each what-if's verdict,
//                              each question's answer, each expect; exit 1 unless it compiles and every expect holds. REF
//                              is the source it would be (default FILE: check what put REF FILE would store); --source
//                              gives the text of a source a what-if edits (the store keeps none)
//       templates              the rule builder's templates, each as a .syn program. Reads no store
//       emit FILE [OUT]        the file's statements as a .syn program: a typed line where a statement's term fits one, a
//                              text line where it does not, each read back and checked. Reads no store
//     put REF FILE stores a .syn program as any source: a REF ending in .syn (or a first line `program NAME`) is read as .syn.
//     qpu SPEC | qpu-bench     the QPU simulator on the CPU: one circuit spec (JSON; "program" runs the branch's program's
//                              circuits), or the benchmark suite
//     synprog SUB ...          synaptic programs (src/synaptic.cpp): .synprog bytecode, or its JSON envelope with --json
//       export [--at VERSION] [--shard K] [--strip] [--json] [FILE]   the branch's program as the store holds it; with
//                              --strip its circuits alone (format 5: its statement tables' blobs are not read)
//       strip FILE [OUT]       a format 5 program's circuits, without its statement tables: it loads, runs, reasons,
//                              answers and cites as the whole program does, and does not grow
//       import [FILE]          as import above
//       inspect FILE | verify FILE   header, segments, telemetry (meaning groups, witnesses) and ops | its segments against
//                              the branch's, and parity
//       run MODE [--max-pipeline-bytes N] FILE   every commit's passes in classical | qpu | parity | all; exit 1 unless all match
//       parity FILE            run parity FILE
//       demo | stress [ENTITIES]   the self-check over the demo | bounded dispatch at scale
//       codecs [demo|stress [ENTITIES]] [--no-runs] [--variants A,B]   every codec variant over the same versions: bytes and
//                              ratios, records, round trip and parity; exit 1 unless all hold
//     ingest [--store] [--commit-bytes N] [--shard-bytes N] [--index FILE] [--rows] [--ref R] [--max-segment N] [--batch N]
//            [FILE...|-]
//                              stream documents into the branch's program in bounded memory (src/stream.cpp): each FILE (or
//                              stdin) is read 64 KiB at a time, cut into parts of at most N bytes (65536) at the best boundary
//                              and each part analysed and compiled as a version of its own ref, a commit every N bytes of text
//                              (64 MiB) and at the end; a new source goes to the newest shard until it has taken --shard-bytes
//                              of sources (32 MiB), then to a new shard, and a commit adds to one shard. --index gets a line
//                              per part (its place in its document and its version) and per document (bytes, lines, parts,
//                              SHA-1). With --rows each FILE is a datasets-server answer (FineWeb-Edu's /rows or /filter) and
//                              each row's text a document, R/<row_idx>.
// The repository defaults to $MEANING_REPO, else ./.meaning (created when missing). --branch acts on a counterfactual
// branch as the page's branch view does; --workspace selects the workspace reasoner ops look at (as the page's switcher).
#include "store.cpp"

#include <functional>

namespace cli {
const char* kUsage =
    "usage: meaning-cli [--repo DIR] [--branch NAME] [--workspace NAME] [--key FILE] [--trust KEYS] COMMAND [ARGS]\n"
    "commands: put REF [FILE] | get REF | list | log REF | import [FILE] | migrate | keygen [FILE] | chain [--require-signed]\n"
    "          branches | branch NAME [FROM] | delete-branch NAME | whatif NAME | merge NAME [--force]\n"
    "          reason OP [ARG...] | ask QUESTION... | qpu SPEC | qpu-bench\n"
    "          syn compile FILE | syn check [--ref REF] [--source REF=FILE]... FILE | syn templates | syn terms FILE | syn emit FILE [OUT] | syn schema\n"
    "          synprog export [--at V] [--shard K] [--strip] [--json] [FILE] | synprog import [FILE] | synprog inspect FILE | synprog verify FILE\n"
    "          synprog disasm [--circuits] [--raw] FILE [OUT] | synprog asm [--check] FILE [OUT] | synprog strip FILE [OUT]\n"
    "          synprog syn [--ref REF] [--all] FILE [OUT]\n"
    "          synprog run MODE [--max-pipeline-bytes N] FILE | synprog parity FILE | synprog demo | synprog stress [ENTITIES]\n"
    "          synprog codecs [demo|stress [ENTITIES]] [--no-runs] [--variants A,B]\n"
    "          ingest [--store] [--commit-bytes N] [--shard-bytes N] [--index FILE] [--rows] [--ref R] [--max-segment N] [--batch N] [FILE...|-]\n";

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

// `meaning-cli synprog ...` on the open store (see the header). Programs are read as .synprog bytes, base64 or an envelope.
// syn compile FILE: the program's lines as the analyzer reads them, one per line ("LINE<TAB>KIND<TAB>READING"), then its
// what-ifs, questions and checks; every problem as FILE:LINE: message. syn templates: the rule templates as .syn programs.
// syn terms FILE: each statement of the file's analysis typed by its structure ("LINE<TAB>TIER<TAB>PREDICATE(ARGS)<TAB>
// id=KEY<TAB>TEXT"; prose has no term), then the tiers' counts.
int syn(const std::vector<std::string>& a, const std::function<std::string()>& input, std::string& out, std::string& err) {
  // syn emit FILE [OUT]: the .syn program; with OUT, written there, and a line of what it holds.
  if (a[0] == "emit" && (a.size() == 2 || a.size() == 3)) {
    std::string text;
    if (a[1] == "-") text = input();
    else if (!read_file(a[1], text)) { err = "cannot read " + a[1]; return 1; }
    const std::string ref = a[1] == "-" ? "" : a[1].compare(0, 2, "./") == 0 ? a[1].substr(2) : a[1];
    const std::string res = reason_impl("syn.emit", "{\"text\":" + jquote(text) + ",\"ref\":" + jquote(ref) + "}");
    Parser p(res);
    const J r = p.all();
    if (!p.ok || r.t != 'o' || r.at("error").t == 's') { err = r.at("error").t == 's' ? r.at("error").s : "syn.emit failed"; return 1; }
    const J& m = r.at("summary");
    auto n = [](const J& j) { return std::to_string((long)j.d); };
    const bool all = m.at("verified").d == m.at("lines").d;
    if (!all) err = n(m.at("lines")) + " line(s), " + n(m.at("verified")) + " read back as the statements they state";
    if (a.size() == 3) {
      if (!write_file(a[2], r.at("syn").s)) { err = "cannot write " + a[2]; return 1; }
      out = "wrote " + a[2] + ": " + n(m.at("statements")) + " statement(s), " + n(m.at("typed")) + " typed line(s), " + n(m.at("text")) + " text line(s), " +
            n(m.at("asks")) + " question(s); " + n(m.at("verified")) + " of " + n(m.at("lines")) + " line(s) read back\n";
    } else out = r.at("syn").s;
    return all ? 0 : 1;
  }
  if (a[0] == "terms" && a.size() == 2) {
    std::string text;
    if (a[1] == "-") text = input();
    else if (!read_file(a[1], text)) { err = "cannot read " + a[1]; return 1; }
    const std::string ref = a[1] == "-" ? "" : a[1].compare(0, 2, "./") == 0 ? a[1].substr(2) : a[1];
    const std::string res = reason_impl("syn.terms", "{\"text\":" + jquote(text) + ",\"ref\":" + jquote(ref) + "}");
    Parser p(res);  // reads res in place: res outlives it
    const J r = p.all();
    if (!p.ok || r.t != 'o' || r.at("error").t == 's') { err = r.at("error").t == 's' ? r.at("error").s : "syn.terms failed"; return 1; }
    auto n = [](const J& j) { return std::to_string((long)j.d); };
    for (const J& s : r.at("statements").a) {
      const J& t = s.at("term");
      std::string pred;
      if (t.t == 'o') {
        pred = t.at("predicate").s + "(";
        for (size_t i = 0; i < t.at("args").a.size(); i++) pred += (i ? ", " : "") + t.at("args").a[i].s;
        pred += ")" + (t.at("attribute").t == 's' && !t.at("attribute").s.empty() ? " " + t.at("attribute").s : "") + "\tid=" + t.at("keys").at("id").s;
      }
      out += n(s.at("line")) + "\t" + s.at("tier").s + "\t" + (pred.empty() ? "-\t-" : pred) + "\t" + s.at("text").s + "\n";
    }
    const J& m = r.at("summary");
    out += n(m.at("statements")) + " statements: " + n(m.at("exact")) + " exact, " + n(m.at("typed")) + " typed, " + n(m.at("partial")) + " partial, " +
           n(m.at("prose")) + " prose\n";
    return 0;
  }
  if (a[0] == "templates" && a.size() == 1) {
    const std::string list = reason_impl("rule.templates", "");
    Parser lp(list);
    for (const J& t : lp.all().a) out += "# " + t.at("id").s + ": " + t.at("label").s + " (" + t.at("group").s + ")\n" + t.at("syn").s + "\n";
    return 0;
  }
  if (a[0] != "compile" || a.size() != 2) { err = "bad arguments: syn compile FILE | syn templates | syn terms FILE | syn emit FILE [OUT]\n" + std::string(kUsage); return 2; }
  std::string text;
  if (a[1] == "-") text = input();
  else if (!read_file(a[1], text)) { err = "cannot read " + a[1]; return 1; }
  const std::string ref = a[1] == "-" ? "" : a[1].compare(0, 2, "./") == 0 ? a[1].substr(2) : a[1];
  const std::string res = reason_impl("syn.compile", "{\"text\":" + jquote(text) + ",\"ref\":" + jquote(ref) + "}");
  Parser p(res);
  const J c = p.all();
  if (!p.ok || c.t != 'o' || c.at("error").t == 's') { err = c.at("error").t == 's' ? c.at("error").s : "syn.compile failed"; return 1; }
  auto n = [](const J& j) { return std::to_string((long)j.d); };
  out = c.at("ref").s + ": " + (c.at("name").s.empty() ? "" : "program " + c.at("name").s + ", ") + "workspace " + c.at("workspace").s + "\n";
  for (const J& s : c.at("statements").a) out += n(s.at("line")) + "\t" + s.at("kind").s + "\t" + s.at("reading").s + "\n";
  for (const J& w : c.at("whatifs").a) {
    out += n(w.at("line")) + "\twhatif " + w.at("name").s + (w.at("label").s.empty() ? "" : " \"" + w.at("label").s + "\"") + "\n";
    for (const J& s : w.at("statements").a) out += n(s.at("line")) + "\t  " + s.at("kind").s + "\t" + s.at("reading").s + "\n";
    for (const J& s : w.at("drops").a) out += n(s.at("line")) + "\t  drop\t" + s.at("reading").s + "\n";
    for (const J& e : w.at("edits").a) out += n(e.at("line")) + "\t  edit\t" + e.at("ref").s + "\n";
  }
  for (const char* k : {"asks", "expects"})
    for (const J& x : c.at(k).a) out += n(x.at("line")) + "\t" + x.at("syn").s + "\n";
  for (const J& i : c.at("issues").a) err += (err.empty() ? "" : "\n") + (a[1] == "-" ? std::string("-") : a[1]) + ":" + n(i.at("line")) + ": " + i.at("message").s;
  return c.at("issues").a.empty() ? 0 : 1;
}

int synprog(const std::vector<std::string>& a, const std::function<std::string()>& input, std::string& out, std::string& err) {
  const std::string sub = a[0];
  std::vector<std::string> pos;
  std::string profile, at, pipe_cap, variants, shard, ref;
  bool as_json = false, runs = true, strip = false, circuits = false, raw = false, check = false, all = false;
  for (size_t i = 1; i < a.size(); i++) {
    const std::string& x = a[i];
    std::string* dst = x == "--profile" ? &profile : x == "--at" ? &at : x == "--max-pipeline-bytes" ? &pipe_cap : x == "--variants" ? &variants : x == "--shard" ? &shard : x == "--ref" ? &ref : nullptr;
    if (dst) { if (i + 1 >= a.size()) { err = x + " wants a value\n" + kUsage; return 2; } *dst = a[++i]; }
    else if (x == "--json") as_json = true;
    else if (x == "--strip") strip = true;
    else if (x == "--circuits") circuits = true;
    else if (x == "--raw") raw = true;
    else if (x == "--check") check = true;
    else if (x == "--all") all = true;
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
    if (!as_json && !rec::unb64(j.at("program").s, bytes)) { err = "the envelope's program is not base64"; return 1; }
    if (file.empty()) { out = bytes; return 0; }
    if (!write_file(file, bytes)) { err = "cannot write " + file; return 1; }
    const size_t t = env.find("\"telemetry\":"), e = env.find(",\"program\":\"");
    out = "wrote " + std::to_string(bytes.size()) + " bytes to " + file + " (version " + j.at("head").s + ")\n" +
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
  if (sub == "codecs" && pos.size() <= 2) {
    const std::string src = pos.empty() ? "demo" : pos[0];
    std::string spec = std::string("{\"runs\":") + (runs ? "true" : "false");
    if (!variants.empty()) {
      spec += ",\"variants\":[";
      size_t n = 0;
      for (size_t b = 0, e; b <= variants.size(); b = e + 1) { e = variants.find(',', b); if (e == std::string::npos) e = variants.size(); if (e > b) spec += (n++ ? "," : "") + q(variants.substr(b, e - b)); }
      spec += "]";
    }
    if (src == "demo" || src == "stress") {
      if (src == "stress") spec += ",\"source\":\"stress\"" + (pos.size() > 1 ? ",\"entities\":" + std::to_string(atoi(pos[1].c_str())) : std::string());
      else if (pos.size() > 1) { err = "bad synprog command or arguments: codecs demo takes no count\n" + std::string(kUsage); return 2; }
      out = reason_impl("synprog.codecs", spec + "}") + "\n";
      if (out.compare(0, 9, "{\"error\":") == 0) { err = out.substr(0, out.size() - 1); out.clear(); return 1; }
    } else { err = "synprog codecs takes demo or stress [ENTITIES] (the store holds no text to compile variants from)\n" + std::string(kUsage); return 2; }
    return out.size() > 11 && out.compare(out.size() - 11, 11, "\"ok\":true}\n") == 0 ? 0 : 1;
  }
  if (sub == "export" && pos.size() <= 1) {
    if (!profile.empty() && profile != "synaptic-compact") { err = "--profile: the store holds its program as synaptic-compact"; return 2; }
    if (!shard.empty() && (shard.find_first_not_of("0123456789") != std::string::npos || shard.size() > 9)) { err = "--shard takes a shard number"; return 2; }
    const std::string spec = "{\"at\":" + q(at) + (shard.empty() ? "" : ",\"shard\":" + shard) + (strip ? ",\"strip\":true" : "") + "}";
    const char* r = store_synprog_export(spec.c_str());
    if (!r) { err = store_error(); return 1; }
    return emit(r, pos.empty() ? "" : pos[0]);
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
  // The program as text (.syna) and back: disasm reads a program (bytes, base64 or an envelope), asm its assembly; each
  // writes to OUT, or to stdout. disasm --circuits adds each item's circuit as comments, --raw writes blades as MASK M E
  // with every op flush; asm --check also runs the program and its circuits (asm_check_json) and prints that, writing the
  // program only to OUT; exit 1 unless it holds.
  if ((sub == "disasm" || sub == "asm") && (pos.size() == 1 || pos.size() == 2)) {
    if ((sub == "disasm" && check) || (sub == "asm" && (circuits || raw))) { err = "bad synprog command or arguments: --circuits and --raw are disasm's, --check is asm's\n" + std::string(kUsage); return 2; }
    std::string data, result, why;
    if (!read_program(pos[0], data)) return 1;
    if (sub == "disasm") {
      std::string wire;
      syn::DisasmOpt o;
      o.circuits = circuits;
      o.raw = raw;
      if (!syn::read_any(data, wire, why) || !syn::disassemble(wire, result, why, o)) { err = pos[0] + ": " + why; return 1; }
    } else if (!syn::assemble(data, result, why)) { err = pos[0] + ": " + why; return 1; }
    std::string report;
    bool held = true;
    if (check) {
      report = syn::asm_check_json(result) + "\n";
      held = report.size() > 11 && report.compare(report.size() - 11, 11, "\"ok\":true}\n") == 0;
    }
    if (pos.size() == 1) { out = check ? report : result; return held ? 0 : 1; }
    if (!write_file(pos[1], result)) { err = "cannot write " + pos[1]; return 1; }
    out = "wrote " + std::to_string(result.size()) + " bytes to " + pos[1] + (sub == "asm" ? " (digest " + syn::hex16(syn::program_digest(result)) + ")" : std::string()) + "\n" + report;
    return held ? 0 : 1;
  }
  // The knowledge a program states, as .syn (synprog.syn): a program per source version, each source's last (--all: every
  // version; --ref: that source's alone), one after another, to OUT or stdout. Exit 1 unless each typed and text line was
  // read back as the statement it states.
  if (sub == "syn" && (pos.size() == 1 || pos.size() == 2)) {
    std::string data;
    if (!read_program(pos[0], data)) return 1;
    const std::string spec = std::string("{\"all\":") + (all ? "true" : "false") + (ref.empty() ? "" : ",\"ref\":" + q(ref)) + "}";
    const std::string r = reason_impl("synprog.syn", spec + "\t" + rec::b64(data));
    Parser p(r);
    const J j = p.all();
    if (!p.ok || j.t != 'o') { err = "synprog.syn failed"; return 1; }
    if (j.at("error").t == 's') { err = pos[0] + ": " + j.at("error").s; return 1; }
    std::string text;
    for (auto& s : j.at("sources").a) text += (text.empty() ? "" : "\n") + s.at("syn").s;
    const J& m = j.at("summary");
    const bool held = m.at("verified").d == m.at("typed").d + m.at("text").d;
    if (pos.size() == 1) { out = text; return held ? 0 : 1; }
    if (!write_file(pos[1], text)) { err = "cannot write " + pos[1]; return 1; }
    auto n = [](double d) { return std::to_string((long)d); };
    out = "wrote " + pos[1] + ": " + n(m.at("sources").d) + " source(s), " + n(m.at("statements").d) + " statement(s): " + n(m.at("typed").d) + " typed line(s), " +
          n(m.at("text").d) + " text line(s), " + n(m.at("without_words").d) + " without words; " + n(m.at("verified").d) + " of " +
          n(m.at("typed").d + m.at("text").d) + " line(s) read back\n";
    return held ? 0 : 1;
  }
  // A format 5 program's circuits: its tables frames left out (OUT, or stdout).
  if (sub == "strip" && (pos.size() == 1 || pos.size() == 2)) {
    std::string data, wire, result, why;
    if (!read_program(pos[0], data)) return 1;
    if (!syn::read_any(data, wire, why) || !syn::circuits_of(wire, result, why)) { err = pos[0] + ": " + why; return 1; }
    if (pos.size() == 1) { out = result; return 0; }
    if (!write_file(pos[1], result)) { err = "cannot write " + pos[1]; return 1; }
    out = "wrote " + std::to_string(result.size()) + " bytes to " + pos[1] + " (the circuits of " + std::to_string(wire.size()) + "; digest " + syn::hex16(syn::program_digest(result)) + ")\n";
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

// `meaning-cli ingest ...` (see the header): inputs are streamed, so nothing is held whole, and each part is compiled into the
// branch's program (StoreIngest).
int ingest(const std::vector<std::string>& a, const std::string& repo, const std::string& branch, std::string& out, std::string& err) {
  stream::Options o;
  std::string index_path, ref;
  bool rows = false;
  uint64_t commit_bytes = 64ull << 20, shard_bytes = g_shard_bytes;
  std::vector<std::string> inputs;
  for (size_t i = 0; i < a.size(); i++) {
    const std::string& f = a[i];
    const bool more = i + 1 < a.size();
    if (f == "--rows") rows = true;
    else if (f == "--store") {}  // the only place parts go
    else if (f == "--index" && more) index_path = a[++i];
    else if (f == "--ref" && more) ref = a[++i];
    else if (f == "--max-segment" && more) o.max_segment = (size_t)atoll(a[++i].c_str());
    else if (f == "--batch" && more) o.batch = (size_t)atoll(a[++i].c_str());
    else if (f == "--commit-bytes" && more) commit_bytes = (uint64_t)atoll(a[++i].c_str());
    else if (f == "--shard-bytes" && more) shard_bytes = (uint64_t)atoll(a[++i].c_str());
    else if (f.size() > 1 && f[0] == '-' && f != "-") { err = "bad ingest option " + f + "\n" + kUsage; return 2; }
    else inputs.push_back(f);
  }
  if (inputs.empty()) inputs.push_back("-");
  if (!rows && !ref.empty() && inputs.size() > 1) { err = "ingest: --ref names one document; give one FILE (or --rows)"; return 2; }
  if (store_open(repo.c_str()) < 0) { err = std::string("cannot open ") + repo + ": " + store_error(); return 1; }
  if (store_use(branch.c_str()) < 0) { err = store_error(); store_close(); return 1; }
  struct Close { ~Close() { store_close(); } } closer;
  FILE* fi = index_path.empty() ? nullptr : fopen(index_path.c_str(), "wb");
  if (!index_path.empty() && !fi) { err = "cannot write " + index_path; return 1; }
  bool wrote = true;
  auto put = [&](const std::string& s) { if (fi && fwrite(s.data(), 1, s.size(), fi) != s.size()) wrote = false; };
  StoreIngest stored(o, commit_bytes, shard_bytes, [&](const Ingested& x) {
    put("{\"part\":" + jquote(x.part_ref) + ",\"ref\":" + jquote(x.ref) + ",\"doc\":" + std::to_string(x.doc) + ",\"index\":" + std::to_string(x.index) +
        ",\"base_offset\":" + std::to_string(x.base_offset) + ",\"base_line\":" + std::to_string(x.base_line) + ",\"bytes\":" + std::to_string(x.bytes) +
        ",\"last\":" + (x.last ? "true" : "false") + ",\"commit\":" + (x.commit.empty() ? std::string("null") : jquote(x.commit)) + "}\n");
  }, [&](const stream::Doc& d) {
    put("{\"document\":" + jquote(d.ref) + ",\"doc\":" + std::to_string(d.doc) + ",\"bytes\":" + std::to_string(d.bytes) + ",\"lines\":" + std::to_string(d.lines) +
        ",\"parts\":" + std::to_string(d.parts) + ",\"sha1\":\"" + d.sha1 + "\"" + (d.meta.empty() ? "" : ",\"meta\":" + d.meta) + "}\n");
  });
  if (!stored.begin()) { if (fi) fclose(fi); err = store_error(); return 1; }
  std::string bad;
  size_t answers = 0;
  for (const std::string& path : inputs) {
    FILE* f = path == "-" ? stdin : fopen(path.c_str(), "rb");
    if (!f) { bad = "cannot read " + path; break; }
    stream::Rows rd;
    const std::string prefix = !ref.empty() ? ref : rows ? "rows" : path == "-" ? "stdin" : path;
    if (rows) {
      rd.on_begin = [&](long long i) { stored.doc_begin(prefix + "/" + std::to_string(i)); };
      rd.on_text = [&](const char* p, size_t n) { stored.feed(p, n); };
      rd.on_end = [&](long long, const std::string& m) { stored.doc_end(m); };
    } else stored.doc_begin(prefix);
    char b[65536];
    size_t k;
    while ((k = fread(b, 1, sizeof b, f)) > 0) {
      if (!rows) { stored.feed(b, k); continue; }
      rd.feed(b, k);
      if (!rd.error().empty()) break;
    }
    const bool read_err = ferror(f) != 0;
    if (f != stdin) fclose(f);
    if (read_err) { bad = "cannot read " + path; break; }
    if (rows && !rd.finish()) { bad = path + ": " + rd.error(); break; }
    if (rows) answers++; else stored.doc_end("");
  }
  // What was read before a bad input is still stored (and committed).
  const bool finished = stored.finish();
  const bool closed = !fi || fclose(fi) == 0;
  if (!finished) { err = "ingest: cannot store into " + repo + ": " + store_error(); return 1; }
  if (!bad.empty()) { err = "ingest: " + bad + " (what came before it is in " + repo + ")"; return 1; }
  if (!wrote || !closed) { err = "cannot write " + index_path; return 1; }
  std::string commits;
  for (auto& c : stored.commits()) commits += (commits.empty() ? "" : ",") + jquote(c);
  const size_t parts = stored.parts();
  out = "{\"documents\":" + std::to_string(stored.documents()) + ",\"parts\":" + std::to_string(parts) + ",\"bytes\":" + std::to_string(stored.bytes()) +
        (rows ? ",\"answers\":" + std::to_string(answers) : "") + ",\"max_segment\":" + std::to_string(std::max<size_t>(o.max_segment, 64)) +
        ",\"peak_held\":" + std::to_string(stored.peak_held()) + ",\"store\":{\"repo\":" + jquote(repo) + ",\"commits\":[" + commits + "],\"head\":" +
        (stored.head().empty() ? "null" : jquote(stored.head())) + ",\"stored\":" + std::to_string(parts - stored.unchanged()) + ",\"unchanged\":" + std::to_string(stored.unchanged()) +
        ",\"commit_bytes\":" + std::to_string(commit_bytes) + ",\"shard_bytes\":" + std::to_string(shard_bytes) + ",\"shards\":" + std::to_string(stored.shards()) + "}}\n";
  return 0;
}

// `keygen [FILE]`: a new Ed25519 key. With FILE its seed (64 hex digits) is written there, readable by its owner only, and
// never over a file that exists; the public key is printed. Without, both are printed.
int keygen(const std::string& path, std::string& out, std::string& err) {
  const char* r = store_keygen();
  if (!r) { err = store_error(); return 1; }
  const std::string js = r;
  Parser pj(js);
  const J k = pj.all();
  if (path.empty()) { out = js + "\n"; return 0; }
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
  if (fd < 0) { err = "cannot create " + path + (errno == EEXIST ? ": it exists (a key is never overwritten)" : ""); return 1; }
  const std::string line = k.at("seed").s + "\n";
  const bool ok = ::write(fd, line.data(), line.size()) == (ssize_t)line.size();
  if (::close(fd) != 0 || !ok) { err = "cannot write " + path; return 1; }
  out = "{\"public\":" + jquote(k.at("public").s) + ",\"key\":" + jquote(path) + "}\n";
  return 0;
}
// The writer's key (a file holding the seed, as keygen writes it) and the trusted keys (hex, or a file of them), for one
// command; empty clears each.
bool keys(const std::string& key, const std::string& trust, std::string& err) {
  std::string seed, list = trust;
  if (!key.empty() && !read_file(key, seed)) { err = "cannot read the key " + key; return false; }
  if (store_sign_with(seed.c_str()) < 0) { err = key + ": " + store_error(); return false; }
  if (!trust.empty() && trust.find_first_not_of("0123456789abcdefABCDEF, \t\n") != std::string::npos && !read_file(trust, list)) {
    err = "cannot read the trusted keys " + trust;
    return false;
  }
  if (store_trust(list.c_str()) < 0) { err = store_error(); return false; }
  return true;
}

// Runs one command. `input` reads stdin (only called by commands that take it). Output goes to `out`, a message to `err`;
// returns the exit status. The store is closed again before returning, so calls can follow each other in one process.
int run(std::vector<std::string> args, const std::function<std::string()>& input, std::string& out, std::string& err) {
  const char* env = getenv("MEANING_REPO");
  std::string repo = env && *env ? env : ".meaning", branch, workspace;
  if (!args.empty() && (args[0] == "--version" || args[0] == "version")) {
    out = std::string("meaning-cli ") + kReleaseVersion + " (analyzer " + kAnalyzerVersion + ", schema " + kSchemaVersion + ", synprog " + std::to_string(kSynprogVersion) + ")\n";
    return 0;
  }
  const char* key_env = getenv("MEANING_KEY");
  const char* trust_env = getenv("MEANING_TRUST");
  std::string key = key_env ? key_env : "", trust = trust_env ? trust_env : "";
  while (!args.empty() && args[0].size() > 2 && args[0].compare(0, 2, "--") == 0) {
    const std::string flag = args[0];
    std::string* dst = flag == "--repo" ? &repo : flag == "--branch" ? &branch : flag == "--workspace" ? &workspace : flag == "--key" ? &key : flag == "--trust" ? &trust : nullptr;
    if (args.size() < 2 || !dst) { err = "unknown option " + flag + "\n" + kUsage; return 2; }
    *dst = args[1];
    args.erase(args.begin(), args.begin() + 2);
  }
  if (args.empty() || args[0] == "help" || args[0] == "--help") { out = kUsage; return args.empty() ? 2 : 0; }
  const std::string cmd = args[0];
  const std::vector<std::string> a(args.begin() + 1, args.end());
  if (cmd == "keygen" && a.size() <= 1) return keygen(a.empty() ? "" : a[0], out, err);
  if (!keys(key, trust, err)) return 1;  // set for this command only: a call without them signs nothing and trusts none
  if (cmd == "ingest") return ingest(a, repo, branch, out, err);  // opens the store itself
  if (cmd == "syn" && !a.empty() && (a[0] == "compile" || a[0] == "templates" || a[0] == "terms" || a[0] == "emit")) return syn(a, input, out, err);  // no store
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
  if ((cmd == "list" && need(0, 0)) || (cmd == "log" && need(1, 1))) {
    if ((cmd == "list" ? store_list_begin() : store_log_begin(a[0].c_str())) < 0) { err = store_error(); return 1; }
    for (const char* o; (o = store_next());) out += std::string(o) + "\n";
    return 0;
  }
  if (cmd == "import" && need(0, 1)) {
    std::string data;
    if (!source_arg(0, data)) return 1;
    store_import_begin();
    store_put_chunk(data.data(), (int)data.size());
    return give(store_import_end());
  }
  if (cmd == "migrate" && need(0, 0)) return give(store_migrate());
  if (cmd == "chain" && need(0, 1) && (a.empty() || a[0] == "--require-signed")) {
    if (give(store_chain_verify(a.empty() ? "" : "{\"require_signed\":true}"))) return 1;
    return out.compare(0, 10, "{\"ok\":true") == 0 ? 0 : 1;
  }
  if (cmd == "branches" && need(0, 0)) return give(store_branches());
  if (cmd == "branch" && need(1, 2)) return give(store_branch_create(a[0].c_str(), a.size() > 1 ? a[1].c_str() : ""));
  if (cmd == "delete-branch" && need(1, 1)) { if (store_branch_delete(a[0].c_str()) < 0) { err = store_error(); return 1; } out = "deleted " + a[0] + "\n"; return 0; }
  if (cmd == "whatif" && need(1, 1)) return give(store_whatif(a[0].c_str()));
  if (cmd == "merge" && need(1, 2) && (a.size() == 1 || a[1] == "--force")) return give(store_merge(a[0].c_str(), a.size() > 1));
  if ((cmd == "qpu" && need(1, 1)) || (cmd == "qpu-bench" && need(0, 0))) {
    // The branch's program is the resident one, so {"circuit": "program"} runs its circuits (its tables blobs not read).
    std::string wire, commit;
    if (!program_at("", wire, commit, 0, nullptr, false)) { err = store_error(); return 1; }
    if (!wire.empty() && synprog_op("synprog.load", wire).compare(0, 9, "{\"error\":") == 0) { err = "the branch's program could not be loaded"; return 1; }
    out = reason_impl(cmd == "qpu" ? "qpu.run" : "qpu.bench", cmd == "qpu" ? a[0] : "") + "\n";
    return out.compare(0, 9, "{\"error\":") == 0 ? 1 : 0;
  }
  if (cmd == "synprog" && !a.empty()) return synprog(a, input, out, err);
  if (cmd == "syn" && !a.empty() && a[0] == "check") {
    std::string text, ref, file;
    std::string sources = "{";
    for (size_t i = 1; i < a.size(); i++) {
      if (a[i] == "--ref" && i + 1 < a.size()) { ref = a[++i]; continue; }
      if (a[i] == "--source" && i + 1 < a.size()) {
        const std::string s = a[++i];
        const size_t eq = s.find('=');
        std::string t;
        if (eq == std::string::npos || eq == 0) { err = "--source takes REF=FILE"; return 2; }
        if (!read_file(s.substr(eq + 1), t)) { err = "cannot read " + s.substr(eq + 1); return 1; }
        sources += std::string(sources.size() > 1 ? "," : "") + jquote(s.substr(0, eq)) + ":" + jquote(t);
        continue;
      }
      if (!file.empty() || (a[i].size() > 2 && a[i].compare(0, 2, "--") == 0)) { err = "bad arguments: syn check [--ref REF] [--source REF=FILE]... FILE\n" + std::string(kUsage); return 2; }
      file = a[i];
    }
    if (file.empty()) { err = "syn check takes a FILE (- for stdin)"; return 2; }
    if (file == "-") text = input();
    else if (!read_file(file, text)) { err = "cannot read " + file; return 1; }
    if (ref.empty() && file != "-") ref = file.compare(0, 2, "./") == 0 ? file.substr(2) : file;
    if (!load()) return 1;
    out = reason_impl("syn.check", "{\"text\":" + jquote(text) + ",\"ref\":" + jquote(ref) + ",\"sources\":" + sources + "}}") + "\n";
    return out.compare(0, 9, "{\"error\":") == 0 || out.find(",\"ok\":true,") == std::string::npos ? 1 : 0;
  }
  if (cmd == "syn" && a.size() == 1 && a[0] == "schema") {  // the branch's knowledge typed by its structure
    if (!load()) return 1;
    out = reason_impl("syn.schema", "") + "\n";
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
