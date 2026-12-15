// meaning-cli: the page's store and reasoner from a shell, natively (the same C++ as the wasm build).
// The store is a directory that holds only .synprog files, one per branch (src/store.cpp): each a meaning sketch
// (src/sketch.cpp), the meaning of every source read into the branch in a thousandth of their bytes, as QPU circuits compiled
// ahead, so a read loads it and runs it. No text is stored: a source is streamed, analysed part by part and let go.
//
//   meaning-cli [--repo DIR] [--branch NAME] [--key FILE] [--trust KEYS] [--doc FILE]... [--workspace NAME] COMMAND [ARGS]
//     --repo DIR               the store (default $MEANING_REPO, else ./.meaning; made when missing)
//     --branch NAME            the branch commands act on (default main): <DIR>/<NAME>.synprog
//     --key FILE               sign every version this command writes with the Ed25519 key in FILE (as keygen writes it);
//                              default $MEANING_KEY, else versions are unsigned
//     --trust KEYS             the public keys (hex, separated by commas; or a file of them) trusted to sign: info and verify
//                              report the standing of a program's signer; default $MEANING_TRUST
//     --doc FILE               a source read into the session's knowledge (in memory, nothing stored) for reason, syn check,
//                              syn query, syn schema and syn lsp; may be given more than once
//     --workspace NAME         the workspace reasoner ops look at (as the page's switcher)
//     --version                the release, analyzer, record schema and program format
//
//   The store (the branch's program):
//     put REF [FILE]           stream a source (FILE, or stdin) into the branch's meaning; prints what was read and the
//                              program's summary
//     ingest [--rows] [--ref R] [--commit-bytes N] [--max-segment N] [--batch N] [--ratio N] [--track-max N] [FILE...|-]
//                              stream documents into the branch's meaning in bounded memory (src/stream.cpp): each FILE (or
//                              stdin) is read 64 KiB at a time, cut into parts of at most N bytes (65536) and each part
//                              analysed and added; the branch's program is written whenever N more bytes were read (64 MiB),
//                              or a quarter more, and at the end. With --rows each FILE is a datasets-server answer
//                              (FineWeb-Edu's /rows or /filter) and each row's text a document
//     info                     the branch's program: its summary (bytes, text bytes, ratio, facts, entities, sources), trust
//     verify                   its program checked whole: header, digest, structure, signature; exit 1 unless it holds
//     ask NAME [--limit N]     what the program holds about an entity: its gates in text order, what its geometry gives
//                              (where it lies, what it is, what lies in it), the entities its gates connect it to
//     path A B | entities [N] | disasm
//     run OP [ARG...] [--ref REF]...   the reasoner run on the branch's program (its knowledge expanded from the typed
//                              statements, no text): any op that reads knowledge (conflicts, supersessions, rule_violations,
//                              impact.report, audit, select, ask, qualify, counterfactual, ...); --ref names a document the
//                              program names by its key; each statement shows as its typed line
//     impact NAME [HOPS] | findings   run impact.report on NAME | run conflicts and rule_violations
//     locate FACT [--rows] SOURCE...   where a fact was read: the source streamed again, its SHA-1 checked, the span cut
//     export [FILE]            the branch's .synprog as stored | import [FILE]: a .synprog added to the branch (merged)
//     branches | branch NAME [FROM] | delete-branch NAME | merge NAME
//     keygen [FILE]            a new Ed25519 key: its secret seed written to FILE (mode 0600, never over a file), or printed
//                              with the public key when no FILE is given
//   Programs as files (no store):
//     sketch build --out FILE [--from FILE] [--sign KEY] [--ratio N] [--track-max N] [--rows] [--max-segment N] [--batch N]
//                  [FILE...|-] | sketch show|verify|disasm FILE | sketch ask FILE NAME [--limit N] | sketch path FILE A B
//     sketch impact FILE NAME | sketch findings FILE | sketch entities FILE [N] | sketch merge OUT A B
//     sketch run FILE OP [ARG...] [--ref REF]...
//     sketch locate FILE FACT [--rows] SOURCE...
//   The session reasoner (the --doc sources, in memory):
//     reason OP [ARG...]       any reasoner op (as reason(op, ...args) on the page)
//     syn SUB ...              .syn programs: rules, budgets, figures, what-ifs and questions as source (src/synlang.cpp)
//       compile FILE | templates | terms FILE | emit FILE [OUT] | run FILE EXPR | table FILE KERNEL   read nothing else
//       check [--ref REF] [--source REF=FILE]... [--strategies] FILE   the program on the --doc knowledge (JSON); exit 1
//                              unless it compiles and every expect holds
//       query FILE [REL] | schema | lsp   rules run on the knowledge | its structure | a language server over stdio
//     qpu SPEC | qpu-bench     the QPU simulator on the CPU: one circuit spec (JSON), or the benchmark suite
//     synprog SUB ...          earlier synaptic program files (src/synaptic.cpp): inspect, verify, disasm, asm, strip, syn,
//                              run, parity, demo, stress, codecs
#include "store.cpp"

#include <functional>
#include <istream>
#include <sstream>

namespace cli {
const char* kUsage =
    "usage: meaning-cli [--repo DIR] [--branch NAME] [--key FILE] [--trust KEYS] [--doc FILE]... [--workspace NAME] COMMAND [ARGS]\n"
    "store:    put REF [FILE] | ingest [--rows] [--ref R] [--commit-bytes N] [--max-segment N] [--batch N] [--ratio N] [--track-max N] [FILE...|-]\n"
    "          info | verify | ask NAME [--limit N] | path A B | impact NAME [HOPS] | findings | entities [N] | disasm\n"
    "          run OP [ARG...] [--ref REF]...\n"
    "          locate FACT [--rows] SOURCE... | export [FILE] | import [FILE] | keygen [FILE]\n"
    "          branches | branch NAME [FROM] | delete-branch NAME | merge NAME\n"
    "files:    sketch build --out FILE [--from FILE] [--sign KEY] [--ratio N] [--track-max N] [--rows] [--max-segment N] [--batch N] [FILE...|-]\n"
    "          sketch show FILE | sketch verify FILE | sketch disasm FILE | sketch ask FILE NAME [--limit N] | sketch path FILE A B\n"
    "          sketch impact FILE NAME | sketch findings FILE | sketch entities FILE [N] | sketch merge OUT A B\n"
    "          sketch locate FILE FACT [--rows] SOURCE... | sketch run FILE OP [ARG...] [--ref REF]...\n"
    "session:  reason OP [ARG...] | qpu SPEC | qpu-bench\n"
    "          syn compile FILE | syn check [--ref REF] [--source REF=FILE]... [--strategies] FILE | syn templates | syn terms FILE | syn emit FILE [OUT] | syn schema | syn lsp\n"
    "          syn run FILE EXPR | syn table FILE KERNEL | syn query FILE [REL]\n"
    "          synprog inspect FILE | synprog verify FILE | synprog disasm [--circuits] [--raw] FILE [OUT] | synprog asm [--check] FILE [OUT]\n"
    "          synprog strip FILE [OUT] | synprog syn [--ref REF] [--all] FILE [OUT]\n"
    "          synprog run MODE [--max-pipeline-bytes N] FILE | synprog parity FILE | synprog demo | synprog stress [ENTITIES]\n"
    "          synprog codecs [demo|stress [ENTITIES]] [--no-runs] [--variants A,B]\n";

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
// syn run FILE EXPR: the expression run in the file's code (its functions, enums and records), its value and type. syn table
// FILE KERNEL: the kernel's truth table, a row per input pattern ("INPUT<TAB>ARGS<TAB>RESULT"), then its circuit.
int syn(const std::vector<std::string>& a, const std::function<std::string()>& input, std::string& out, std::string& err) {
  if ((a[0] == "run" || a[0] == "table") && a.size() == 3) {
    std::string text;
    if (a[1] == "-") text = input();
    else if (!read_file(a[1], text)) { err = "cannot read " + a[1]; return 1; }
    const bool run = a[0] == "run";
    const std::string res = reason_impl(run ? "syn.run" : "syn.table", "{\"text\":" + jquote(text) + (run ? ",\"expr\":" : ",\"rows\":true,\"kernel\":") + jquote(a[2]) + "}");
    Parser p(res);
    const J r = p.all();
    if (!p.ok || r.t != 'o' || r.at("error").t == 's') { err = r.at("error").t == 's' ? r.at("error").s : "syn." + a[0] + " failed"; return 1; }
    if (run) { out = jcanon(r.at("value")) + "\t" + r.at("type").s + "\n"; return 0; }
    auto n = [](const J& j) { return std::to_string((long)j.d); };
    for (const J& row : r.at("rows").a) {
      std::string args;
      for (auto& [k, v] : row.at("args").o) args += (args.empty() ? "" : ", ") + k + "=" + jcanon(v);
      out += n(row.at("input")) + "\t" + args + "\t" + jcanon(row.at("result")) + "\n";
    }
    const J& c = r.at("circuit");
    out += "kernel " + a[2] + ": " + n(r.at("k")) + " bits in, " + n(r.at("m")) + " out; " + n(r.at("patterns")) + " patterns (" + n(r.at("outside")) + " outside its domain); " +
           n(c.at("monomials")) + " monomials at polarity " + c.at("polarity").s + " (" + n(c.at("positive_monomials")) + " with none complemented), " + n(c.at("qubits")) + " qubits\n";
    return 0;
  }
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
  if (a[0] != "compile" || a.size() != 2) { err = "bad arguments: syn compile FILE | syn templates | syn terms FILE | syn emit FILE [OUT] | syn run FILE EXPR | syn table FILE KERNEL\n" + std::string(kUsage); return 2; }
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
  if (c.at("use").t == 'o') {  // use reason: src/reason.syn's declarations in scope, those the program overrides
    std::string o;
    for (const J& x : c.at("use").at("overrides").a) o += (o.empty() ? "" : ", ") + x.at("kind").s + " " + x.at("name").s + " (line " + n(x.at("line")) + ")";
    out += n(c.at("use").at("line")) + "\tuse reason · src/reason.syn" + (o.empty() ? "" : "; overrides " + o) + "\n";
  }
  if (c.at("code").t == 'o') {  // the program's declarations (not src/reason.syn's): each function with its signature, a kernel with its bits
    auto mine = [](const J& x) { return x.at("from").t != 's'; };
    for (const J& e : c.at("code").at("enums").a) if (mine(e)) out += n(e.at("line")) + "\tenum " + e.at("name").s + " (" + n(e.at("bits")) + " bits)\n";
    for (const J& t : c.at("code").at("types").a) if (mine(t)) out += n(t.at("line")) + "\ttype " + t.at("name").s + "\n";
    for (const J& f : c.at("code").at("functions").a) {
      if (!mine(f)) continue;
      std::string ps;
      for (const J& p : f.at("params").a) ps += (ps.empty() ? "" : ", ") + p.at("name").s + ": " + p.at("type").s;
      out += n(f.at("line")) + "\t" + f.at("kind").s + " " + f.at("name").s + "(" + ps + ") -> " + f.at("result").s +
             (f.at("k").t == 'd' ? " · " + n(f.at("k")) + " bits in, " + n(f.at("m")) + " out" : "") + "\n";
    }
    for (const J& r : c.at("code").at("relations").a) {  // the relations: an input's fields as the engine gives them, a derived one's rules
      if (!mine(r)) continue;
      std::string fs;
      for (const J& f : r.at("fields").a) fs += (fs.empty() ? "" : ", ") + f.at("name").s + ": " + f.at("type").s;
      out += n(r.at("line")) + "\t" + (r.at("input").d != 0 ? "input rel " : "rel ") + r.at("name").s + "(" + fs + ")" +
             (r.at("input").d != 0 ? "" : r.at("components").t == 's' ? " = components(" + r.at("components").s + ")" : " · " + n(r.at("rules")) + (r.at("rules").d == 1 ? " rule" : " rules")) + "\n";
    }
  }
  for (const J& i : c.at("issues").a) err += (err.empty() ? "" : "\n") + (a[1] == "-" ? std::string("-") : a[1]) + ":" + n(i.at("line")) + ": " + i.at("message").s;
  return c.at("issues").a.empty() ? 0 : 1;
}

int synprog(const std::vector<std::string>& a, const std::function<std::string()>& input, std::string& out, std::string& err) {
  const std::string sub = a[0];
  std::vector<std::string> pos;
  std::string pipe_cap, variants, ref;
  bool runs = true, circuits = false, raw = false, check = false, all = false;
  for (size_t i = 1; i < a.size(); i++) {
    const std::string& x = a[i];
    std::string* dst = x == "--max-pipeline-bytes" ? &pipe_cap : x == "--variants" ? &variants : x == "--ref" ? &ref : nullptr;
    if (dst) { if (i + 1 >= a.size()) { err = x + " wants a value\n" + kUsage; return 2; } *dst = a[++i]; }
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
  auto read_op = [&](const std::string& op, const std::string& data) {
    store_import_begin();
    store_put_chunk(data.data(), (int)data.size());
    const char* r = store_synprog_read(op.c_str());
    if (!r) { err = store_error(); return 1; }
    out = std::string(r) + "\n";
    return op == "inspect" || out.find("\"ok\":true") != std::string::npos ? 0 : 1;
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
    } else { err = "synprog codecs takes demo or stress [ENTITIES]\n" + std::string(kUsage); return 2; }
    return out.size() > 11 && out.compare(out.size() - 11, 11, "\"ok\":true}\n") == 0 ? 0 : 1;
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

// Streams each input (a file, or "-" for stdin) 64 KiB at a time, so nothing is held whole: begin(ref), feed and end(meta)
// for each document. With rows each input is a datasets-server answer (FineWeb-Edu's /rows or /filter) and each row's text a
// document, <prefix>/<row_idx>; answers counts the inputs read so. Returns "", or the problem with the first input that
// failed (what came before it was fed).
std::string stream_inputs(const std::vector<std::string>& inputs, bool rows, const std::string& ref, const std::function<void(const std::string&)>& begin,
                          const std::function<void(const char*, size_t)>& feed, const std::function<void(const std::string&)>& end, size_t* answers = nullptr) {
  for (const std::string& path : inputs) {
    FILE* f = path == "-" ? stdin : fopen(path.c_str(), "rb");
    if (!f) return "cannot read " + path;
    stream::Rows rd;
    const std::string prefix = !ref.empty() ? ref : rows ? "rows" : path == "-" ? "stdin" : path;
    if (rows) {
      rd.on_begin = [&](long long i) { begin(prefix + "/" + std::to_string(i)); };
      rd.on_text = [&](const char* p, size_t n) { feed(p, n); };
      rd.on_end = [&](long long, const std::string& m) { end(m); };
    } else begin(prefix);
    char b[65536];
    size_t k;
    while ((k = fread(b, 1, sizeof b, f)) > 0) {
      if (!rows) { feed(b, k); continue; }
      rd.feed(b, k);
      if (!rd.error().empty()) break;
    }
    const bool bad = ferror(f) != 0;
    if (f != stdin) fclose(f);
    if (bad) return "cannot read " + path;
    if (rows && !rd.finish()) return path + ": " + rd.error();
    if (rows) { if (answers) ++*answers; }
    else end("");
  }
  return "";
}

// `meaning-cli ingest ...` (see the header), with the store open: the inputs are streamed into the branch's program.
int ingest(const std::vector<std::string>& a, std::string& out, std::string& err) {
  std::string ref, opts;
  bool rows = false;
  std::vector<std::string> inputs;
  for (size_t i = 0; i < a.size(); i++) {
    const std::string& f = a[i];
    const bool more = i + 1 < a.size();
    auto num = [&](const char* key) { opts += std::string(opts.empty() ? "" : ",") + "\"" + key + "\":" + std::to_string(atoll(a[++i].c_str())); };
    if (f == "--rows") rows = true;
    else if (f == "--ref" && more) ref = a[++i];
    else if (f == "--max-segment" && more) num("max_segment");
    else if (f == "--batch" && more) num("batch");
    else if (f == "--commit-bytes" && more) num("commit_bytes");
    else if (f == "--ratio" && more) num("ratio");
    else if (f == "--track-max" && more) num("track_max");
    else if (f.size() > 1 && f[0] == '-' && f != "-") { err = "bad ingest option " + f + "\n" + kUsage; return 2; }
    else inputs.push_back(f);
  }
  if (inputs.empty()) inputs.push_back("-");
  if (!rows && !ref.empty() && inputs.size() > 1) { err = "ingest: --ref names one document; give one FILE (or --rows)"; return 2; }
  if (store_ingest_begin(("{" + opts + "}").c_str()) < 0) { err = store_error(); return 1; }
  size_t answers = 0;
  const std::string bad = stream_inputs(inputs, rows, ref, [](const std::string& r) { store_ingest_doc(r.c_str()); },
                                        [](const char* p, size_t n) { store_ingest_chunk(p, (int)n); },
                                        [](const std::string& m) { store_ingest_doc_end(m.c_str()); }, &answers);
  const char* r = store_ingest_end();  // what was read before a bad input is still added and written
  if (!r) { err = std::string("ingest: ") + store_error(); return 1; }
  out = r;
  if (rows) out.insert(1, "\"answers\":" + std::to_string(answers) + ",");
  out += "\n";
  if (!bad.empty()) { err = "ingest: " + bad + " (what came before it is in the branch's program)"; return 1; }
  return 0;
}

// Where a program's fact was read: its source is the text one ingest read, in order, so the inputs are streamed again as
// they were read (nothing analysed), the SHA-1 of the source's bytes checked against the program's, and the fact's span cut
// from the text at its offset.
int locate(const sk::Program& p, const std::string& fact, bool rows, const std::vector<std::string>& inputs, std::string& out, std::string& err) {
  if (fact.empty() || fact.find_first_not_of("0123456789") != std::string::npos) { err = "locate takes a fact's number (as ask prints it)"; return 2; }
  const size_t fi = (size_t)atoll(fact.c_str());
  if (fi >= p.facts.size()) { err = "no fact " + fact + " (the program has " + std::to_string(p.facts.size()) + ")"; return 1; }
  if (inputs.empty()) { err = "locate takes the sources to look in"; return 2; }
  const sk::PFact& f = p.facts[fi];
  if (f.derived) { err = "fact " + fact + " is read off the program's geometry: it has no source of its own (the gates it was read through have)"; return 1; }
  stream::Options o;
  if (p.t.part_size) o.max_segment = (size_t)p.t.part_size;
  o.skip = [](const std::string&, const std::string&) { return true; };  // nothing is analysed
  sk::Locator lc(p, f);
  stream::Ingest in(o, [&](const stream::Part& x) { lc.feed(x.text, x.part_ref); });
  const std::string bad = stream_inputs(inputs, rows, "", [&](const std::string& r) { in.begin(r); }, [&](const char* q, size_t n) { in.feed(q, n); },
                                        [&](const std::string& m) { in.end(m); });
  in.finish();
  if (!bad.empty()) { err = bad; return 1; }
  const bool ok = lc.sha1_ok() && lc.words.size() == f.len;
  out = "{\"fact\":" + sk::fact_json(p, f) + ",\"sha1_matches\":" + (lc.sha1_ok() ? "true" : "false") + ",\"read\":" + std::to_string(lc.at) +
        ",\"part\":" + (lc.part_ref.empty() ? std::string("null") : jquote(lc.part_ref)) + ",\"words\":" + (ok ? jquote(lc.words) : std::string("null")) + "}\n";
  if (!ok) err = lc.sha1_ok() ? "the span is not in the inputs" : "the inputs are not the fact's source (SHA-1 " + sk::hexs(p.srcs[f.src].sha1) + ", " + std::to_string(p.srcs[f.src].bytes) + " bytes)";
  return ok ? 0 : 1;
}

// `meaning-cli sketch ...`: the meaning sketch (src/sketch.cpp), a corpus's meaning in a thousandth of its bytes. build streams
// its inputs (nothing held whole), analyses them part by part and writes one .synprog; --from continues from one written
// before (its facts, totals and chain), so a corpus can be added to without limit.
int sketch(const std::vector<std::string>& a, std::string& out, std::string& err) {
  const std::string sub = a.empty() ? "" : a[0];
  auto load = [&](const std::string& path, sk::Program& p) {
    std::string w, why;
    if (!read_file(path, w)) { err = "cannot read " + path; return false; }
    if (!sk::read(w, p, why)) { err = path + ": " + why; return false; }
    return true;
  };
  if (sub == "build") {
    stream::Options o;
    sk::Options so;
    std::string outp, from, sign;
    bool rows = false;
    std::vector<std::string> inputs;
    for (size_t i = 1; i < a.size(); i++) {
      const std::string& f = a[i];
      const bool more = i + 1 < a.size();
      if (f == "--rows") rows = true;
      else if (f == "--out" && more) outp = a[++i];
      else if (f == "--from" && more) from = a[++i];
      else if (f == "--sign" && more) sign = a[++i];
      else if (f == "--ratio" && more) so.ratio = (uint64_t)atoll(a[++i].c_str());
      else if (f == "--track-max" && more) so.track_max = (size_t)atoll(a[++i].c_str());
      else if (f == "--max-segment" && more) o.max_segment = (size_t)atoll(a[++i].c_str());
      else if (f == "--batch" && more) o.batch = (size_t)atoll(a[++i].c_str());
      else if (f.size() > 1 && f[0] == '-' && f != "-") { err = "bad sketch option " + f + "\n" + kUsage; return 2; }
      else inputs.push_back(f);
    }
    if (outp.empty()) { err = "sketch build: --out FILE is required\n" + std::string(kUsage); return 2; }
    so.part_size = std::max<size_t>(o.max_segment, 64);
    std::string seed;
    if (!sign.empty()) {
      std::string hex;
      if (!read_file(sign, hex)) { err = "cannot read the key " + sign; return 1; }
      while (!hex.empty() && isspace((unsigned char)hex.back())) hex.pop_back();
      seed = sk::unhex(hex);
      if (seed.size() != 32) { err = sign + ": not a key (want 64 hex digits)"; return 1; }
    }
    if (inputs.empty()) inputs.push_back("-");
    sk::Sketch s(so);
    if (!from.empty()) {
      std::string w, why;
      if (!read_file(from, w)) { err = "cannot read " + from; return 1; }
      if (!s.load(w, why)) { err = from + ": " + why; return 1; }
    }
    stream::Ingest in(o, [&](const stream::Part& p) {
      s.add_part(p);
    }, [&](const stream::Doc&) { s.add_doc(); });
    const std::string bad = stream_inputs(inputs, rows, "", [&](const std::string& r) { in.begin(r); }, [&](const char* q, size_t n) { in.feed(q, n); },
                                          [&](const std::string& m) { in.end(m); });
    if (!bad.empty()) { err = bad; return 1; }
    in.finish();
    const std::string w = s.write(seed);
    if (!write_file(outp, w)) { err = "cannot write " + outp; return 1; }
    sk::Program p;
    std::string why;
    if (!sk::read(w, p, why)) { err = "the program written does not read back: " + why; return 1; }
    out = "{\"out\":" + jquote(outp) + ",\"tracked\":" + std::to_string(s.tracked()) + ",\"peak_held\":" + std::to_string(in.peak_held()) + ",\"program\":" + sk::summary_json(p) + "}\n";
    return 0;
  }
  sk::Program p;
  if ((sub == "show" || sub == "verify") && a.size() == 2) {
    if (!load(a[1], p)) return 1;
    out = sub == "verify" ? "{\"ok\":true,\"digest\":\"" + sk::hexs(p.digest) + "\"}\n" : sk::summary_json(p) + "\n";
    return 0;
  }
  if (sub == "disasm" && a.size() == 2) { if (!load(a[1], p)) return 1; out = sk::disasm(p); return 0; }
  if (sub == "ask" && (a.size() == 3 || (a.size() == 5 && a[3] == "--limit"))) {
    if (!load(a[1], p)) return 1;
    out = sk::ask(p, a[2], a.size() == 5 ? (size_t)atoll(a[4].c_str()) : 20) + "\n";
    return 0;
  }
  if (sub == "path" && a.size() == 4) { if (!load(a[1], p)) return 1; out = sk::path(p, a[2], a[3]) + "\n"; return 0; }
  if (sub == "locate" && a.size() >= 4) {  // locate PROGRAM FACT [--rows] FILE...
    if (!load(a[1], p)) return 1;
    bool rows = false;
    std::vector<std::string> inputs;
    for (size_t i = 3; i < a.size(); i++) { if (a[i] == "--rows") rows = true; else inputs.push_back(a[i]); }
    return locate(p, a[2], rows, inputs, out, err);
  }
  if (sub == "impact" && a.size() == 3) { if (!load(a[1], p)) return 1; out = run_program(p, "impact.report", a[2] + "\t5", "") + "\n"; return 0; }
  if (sub == "findings" && a.size() == 2) {
    if (!load(a[1], p)) return 1;
    out = "{\"conflicts\":" + run_program(p, "conflicts", "", "") + ",\"rule_violations\":" + run_program(p, "rule_violations", "", "") + "}\n";
    return 0;
  }
  if (sub == "run" && a.size() >= 3) {  // run PROGRAM OP [ARG...] [--ref REF]...: the reasoner on the program's knowledge
    if (!load(a[1], p)) return 1;
    std::string arg, refs;
    for (size_t i = 3; i < a.size(); i++) {
      if (a[i] == "--ref" && i + 1 < a.size()) { refs += a[++i] + "\n"; continue; }
      arg += (arg.empty() ? "" : "\t") + a[i];
    }
    if (!read_op(a[2])) { err = "not an op a program is run with (it reads knowledge and changes none): " + a[2]; return 2; }
    out = run_program(p, a[2], arg, refs) + "\n";
    return 0;
  }
  if (sub == "entities" && (a.size() == 2 || a.size() == 3)) { if (!load(a[1], p)) return 1; out = sk::entities(p, a.size() == 3 ? (size_t)atoll(a[2].c_str()) : 50) + "\n"; return 0; }
  if (sub == "merge" && a.size() == 4) {  // merge OUT A B: B's facts added to A's
    std::string wa, wb, why;
    if (!read_file(a[2], wa) || !read_file(a[3], wb)) { err = "cannot read " + a[2] + " or " + a[3]; return 1; }
    sk::Sketch s;
    if (!s.load(wa, why) || !s.merge(wb, why)) { err = why; return 1; }
    const std::string w = s.write();
    if (!write_file(a[1], w)) { err = "cannot write " + a[1]; return 1; }
    if (!sk::read(w, p, why)) { err = why; return 1; }
    out = sk::summary_json(p) + "\n";
    return 0;
  }
  err = "bad sketch command or arguments\n" + std::string(kUsage);
  return 2;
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

// ---------------------------------------------------------------- syn lsp (step 7)
// A language server for .syn over stdio (the Language Server Protocol: JSON-RPC behind Content-Length headers). Every answer
// comes from syn.edit, the op the page's editor uses: a document's problems as diagnostics as it is typed, hover, completion,
// go to definition, references and its symbols. With --doc sources their knowledge is read once, in memory: completions name
// its entities, sources and scopes, and saving a document checks it on that knowledge (syn.check under the classical and QPU strategies), so a failed expect, a bound's definite breach and a
// strategy that answers otherwise are diagnostics too. A what-if's `edit REF` reads REF's text from the file REF, if there is
// one. Positions are UTF-16 code units, the protocol's default.
std::istream* lsp_in = nullptr;  // main's stdin and stdout: a session is answered as it arrives (a test passes stdin whole)
std::ostream* lsp_out = nullptr;

namespace lsp {
std::string frame(const std::string& body) { return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body; }
bool read_msg(std::istream& in, std::string& body) {
  size_t len = 0;
  bool have = false;
  std::string line;
  for (;;) {
    if (!std::getline(in, line)) return false;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty()) { if (have) break; continue; }
    if (line.size() > 15 && lower(line.substr(0, 15)) == "content-length:") { len = strtoul(line.c_str() + 15, nullptr, 10); have = true; }
  }
  body.assign(len, '\0');
  if (len) in.read(&body[0], (std::streamsize)len);
  return (size_t)in.gcount() == len || len == 0;
}
std::string pos(int line, double ch) { return "{\"line\":" + std::to_string(std::max(0, line - 1)) + ",\"character\":" + std::to_string((long)ch) + "}"; }
// A syn.edit span ({line, from, to}, lines from 1) as a protocol range (lines from 0).
std::string range(const J& p) { const int l = (int)p.at("line").d; return "{\"start\":" + pos(l, p.at("from").d) + ",\"end\":" + pos(l, p.at("to").d) + "}"; }
std::string line_range(int l) { return "{\"start\":" + pos(l, 0) + ",\"end\":" + pos(l, 100000) + "}"; }  // the protocol clamps to the line
std::string id_json(const J& id) { return id.t == 's' ? jquote(id.s) : id.t == 'd' ? std::to_string((long long)id.d) : "null"; }
std::string uri_path(const std::string& uri) {
  const std::string p = uri.rfind("file://", 0) == 0 ? uri.substr(7) : uri;
  std::string o;
  for (size_t i = 0; i < p.size(); i++) {
    if (p[i] == '%' && i + 2 < p.size() && isxdigit((unsigned char)p[i + 1]) && isxdigit((unsigned char)p[i + 2])) { o += (char)strtol(p.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; }
    else o += p[i];
  }
  return o;
}
int item_kind(const std::string& k) {  // CompletionItemKind
  return k == "keyword" ? 14 : k == "metric" ? 10 : k == "relation" ? 3 : k == "entity" ? 6 : k == "whatif" ? 3 : k == "op" ? 2 : k == "unit" ? 11 : k == "scope" ? 5
       : k == "comparator" ? 24 : k == "source" ? 17 : k == "value" ? 12 : k == "type" ? 7 : k == "fn" || k == "kernel" ? 3 : k == "enum" ? 13 : k == "rel" ? 22 : 1;
}
int symbol_kind(const std::string& k) {  // SymbolKind
  return k == "program" ? 2 : k == "entity" ? 14 : k == "whatif" ? 12 : k == "ask" ? 24 : k == "expect" ? 17 : k == "enum" ? 10 : k == "type" ? 23 : k == "fn" || k == "kernel" ? 12 : k == "rel" ? 23 : 7;
}
std::string diag(const std::string& range, int severity, const std::string& message) {
  return "{\"range\":" + range + ",\"severity\":" + std::to_string(severity) + ",\"source\":\"syn\",\"message\":" + jquote(message) + "}";
}
std::string clip(const std::string& s, size_t n = 160) { return s.size() <= n ? s : s.substr(0, n) + "…"; }

struct Doc { std::string text, ref; };
struct Server {
  std::function<void(const std::string&)> send;
  bool knowledge = false;  // the --doc sources' knowledge is loaded
  std::string cwd;
  std::map<std::string, Doc> docs;
  void reply(const J& id, const std::string& result) { send("{\"jsonrpc\":\"2.0\",\"id\":" + id_json(id) + ",\"result\":" + result + "}"); }
  void fail(const J& id, int code, const std::string& m) { send("{\"jsonrpc\":\"2.0\",\"id\":" + id_json(id) + ",\"error\":{\"code\":" + std::to_string(code) + ",\"message\":" + jquote(m) + "}}"); }
  void notify(const char* method, const std::string& params) { send("{\"jsonrpc\":\"2.0\",\"method\":\"" + std::string(method) + "\",\"params\":" + params + "}"); }
  std::string ref_of(const std::string& uri) const {
    const std::string p = uri_path(uri);
    return !cwd.empty() && p.compare(0, cwd.size() + 1, cwd + "/") == 0 ? p.substr(cwd.size() + 1) : p;
  }
  J op(const char* name, const std::string& arg) {
    const std::string r = reason_impl(name, arg);
    Parser p(r);
    return p.all();
  }
  J edit(const Doc& d, int line = 0, double ch = 0) {
    return op("syn.edit", "{\"text\":" + jquote(d.text) + ",\"ref\":" + jquote(d.ref) +
                              (line ? ",\"at\":{\"line\":" + std::to_string(line) + ",\"character\":" + std::to_string((long)ch) + "}" : std::string()) + "}");
  }
  // The document on the knowledge: classical and QPU, with the text of each source a what-if edits (from its file).
  J check(const Doc& d) {
    const J c = op("syn.compile", "{\"text\":" + jquote(d.text) + ",\"ref\":" + jquote(d.ref) + "}");
    std::string sources;
    for (const J& n : c.at("needs").a) {
      std::string t;
      if (read_file(n.s, t)) sources += std::string(sources.empty() ? "" : ",") + jquote(n.s) + ":" + jquote(t);
    }
    return op("syn.check", "{\"text\":" + jquote(d.text) + ",\"ref\":" + jquote(d.ref) + ",\"sources\":{" + sources + "},\"strategies\":[\"classical\",\"qpu\"]}");
  }
  void publish(const std::string& uri, const Doc& d, bool checked) {
    const J e = edit(d);
    std::vector<std::string> ds;
    std::set<std::string> said;
    for (const J& p : e.at("problems").a) { ds.push_back(diag(range(p), 1, p.at("message").s)); said.insert(std::to_string((int)p.at("line").d) + "\x1f" + p.at("message").s); }
    if (checked && knowledge && e.at("ok").d) {
      const J c = check(d);
      for (const J& is : c.at("issues").a)
        if (!said.count(std::to_string((int)is.at("line").d) + "\x1f" + is.at("message").s)) ds.push_back(diag(line_range((int)is.at("line").d), 2, is.at("message").s));
      for (const J& x : c.at("results").at("expects").a)
        if (!x.at("pass").d) ds.push_back(diag(line_range((int)x.at("line").d), 2, "expect fails on the knowledge: got " + clip(jstr(x.at("got"))) + ", want " + clip(jstr(x.at("want")))));
      for (const J& r : c.at("rules").a) {
        const int def = (int)r.at("definite").d, pos = (int)r.at("possible").d;
        if (def || pos) ds.push_back(diag(line_range((int)r.at("line").d), def ? 2 : 3, "breaks " + std::to_string(def) + " definite and " + std::to_string(pos) + " possible on the knowledge"));
      }
      for (const J& l : c.at("strategies").at("lines").a) {
        if (l.at("agree").d) continue;
        std::string res;
        for (auto& [k, v] : l.at("results").o) res += (res.empty() ? "" : ", ") + k + " " + (v.t == 's' ? v.s : jstr(v));
        ds.push_back(diag(line_range((int)l.at("line").d), 1, "the strategies disagree: " + res));
      }
    }
    notify("textDocument/publishDiagnostics", "{\"uri\":" + jquote(uri) + ",\"diagnostics\":" + arr(ds) + "}");
  }
  std::string symbols(const J& e) {
    // A what-if holds its lines; the rest are the document's.
    std::map<std::string, std::vector<std::string>> children;
    for (const J& s : e.at("symbols").a)
      if (s.at("whatif").t == 's')
        children[s.at("whatif").s].push_back("{\"name\":" + jquote(s.at("name").s) + ",\"detail\":" + jquote(s.at("detail").s) + ",\"kind\":" + std::to_string(symbol_kind(s.at("kind").s)) +
                                            ",\"range\":" + range(s.at("at")) + ",\"selectionRange\":" + range(s.at("at")) + "}");
    std::vector<std::string> out;
    for (const J& s : e.at("symbols").a) {
      if (s.at("whatif").t == 's') continue;
      const std::string& kind = s.at("kind").s;
      std::string r = range(s.at("at"));
      if (kind == "whatif") r = "{\"start\":" + pos((int)s.at("at").at("line").d, 0) + ",\"end\":" + pos((int)s.at("last_line").d, 100000) + "}";
      const auto c = children.find(kind == "whatif" ? s.at("name").s : std::string("\x1f"));
      out.push_back("{\"name\":" + jquote(s.at("name").s) + ",\"detail\":" + jquote(s.at("detail").s) + ",\"kind\":" + std::to_string(symbol_kind(kind)) + ",\"range\":" + r +
                    ",\"selectionRange\":" + range(s.at("at")) + (c != children.end() ? ",\"children\":" + arr(c->second) : std::string()) + "}");
    }
    return arr(out);
  }
  // One message; false once the session is over (exit), with rc its exit code.
  bool handle(const J& m, bool& down, int& rc) {
    const std::string method = m.at("method").s;
    const J& id = m.at("id");
    const J& pr = m.at("params");
    const std::string uri = pr.at("textDocument").at("uri").s;
    auto doc = [&]() -> Doc* { auto it = docs.find(uri); return it == docs.end() ? nullptr : &it->second; };
    if (method == "initialize") {
      reply(id, std::string("{\"capabilities\":{\"positionEncoding\":\"utf-16\",\"textDocumentSync\":{\"openClose\":true,\"change\":1,\"save\":{\"includeText\":true}},") +
                    "\"hoverProvider\":true,\"completionProvider\":{\"triggerCharacters\":[\"(\",\"\\\"\",\" \",\",\"]},\"definitionProvider\":true,\"referencesProvider\":true," +
                    "\"documentSymbolProvider\":true},\"serverInfo\":{\"name\":\"meaning-cli syn lsp\",\"version\":\"" + kReleaseVersion + "\"}}");
      return true;
    }
    if (method == "shutdown") { down = true; reply(id, "null"); return true; }
    if (method == "exit") { rc = down ? 0 : 1; return false; }
    if (method == "textDocument/didOpen" || method == "textDocument/didChange" || method == "textDocument/didSave") {
      Doc& d = docs[uri];
      d.ref = ref_of(uri);
      if (method == "textDocument/didOpen") d.text = pr.at("textDocument").at("text").s;
      else if (method == "textDocument/didChange") { const auto& ch = pr.at("contentChanges").a; if (!ch.empty()) d.text = ch.back().at("text").s; }
      else if (pr.at("text").t == 's') d.text = pr.at("text").s;
      publish(uri, d, method != "textDocument/didChange");
      return true;
    }
    if (method == "textDocument/didClose") { docs.erase(uri); notify("textDocument/publishDiagnostics", "{\"uri\":" + jquote(uri) + ",\"diagnostics\":[]}"); return true; }
    const bool request = id.t == 's' || id.t == 'd';
    if (method == "textDocument/hover" || method == "textDocument/completion" || method == "textDocument/definition" || method == "textDocument/references" ||
        method == "textDocument/documentSymbol") {
      Doc* d = doc();
      if (!d) { fail(id, -32602, "the document is not open: " + uri); return true; }
      if (method == "textDocument/documentSymbol") { reply(id, symbols(edit(*d))); return true; }
      const J e = edit(*d, (int)pr.at("position").at("line").d + 1, pr.at("position").at("character").d);
      const J& at = e.at("at");
      if (method == "textDocument/hover") {
        reply(id, at.at("hover").t != 's' ? "null" : "{\"contents\":{\"kind\":\"markdown\",\"value\":" + jquote(at.at("hover").s) + "},\"range\":" + range(at.at("span")) + "}");
      } else if (method == "textDocument/completion") {
        std::vector<std::string> items;
        const std::string r = range(at.at("completions").at("replace"));
        for (const J& it : at.at("completions").at("items").a)
          items.push_back("{\"label\":" + jquote(it.at("label").s) + ",\"kind\":" + std::to_string(item_kind(it.at("kind").s)) + ",\"detail\":" + jquote(it.at("detail").s) +
                          ",\"textEdit\":{\"range\":" + r + ",\"newText\":" + jquote(it.at("insert").s) + "}}");
        reply(id, "{\"isIncomplete\":false,\"items\":" + arr(items) + "}");
      } else if (method == "textDocument/definition") {
        reply(id, at.at("definition").t != 'o' ? "null" : "{\"uri\":" + jquote(uri) + ",\"range\":" + range(at.at("definition")) + "}");
      } else {  // references: the entity's or the what-if's uses, and its definition when asked for
        std::vector<std::string> locs;
        const J& def = at.at("definition");
        for (const J& s : e.at("symbols").a) {
          if ((s.at("kind").s != "entity" && s.at("kind").s != "whatif") || def.t != 'o' || s.at("at").at("line").d != def.at("line").d || s.at("at").at("from").d != def.at("from").d) continue;
          if (pr.at("context").at("includeDeclaration").d) locs.push_back("{\"uri\":" + jquote(uri) + ",\"range\":" + range(s.at("at")) + "}");
          for (const J& u : s.at("uses").a) locs.push_back("{\"uri\":" + jquote(uri) + ",\"range\":" + range(u) + "}");
        }
        reply(id, arr(locs));
      }
      return true;
    }
    if (request) fail(id, -32601, "not handled: " + method);  // a notification nobody handles is ignored ($/cancelRequest, initialized, ...)
    return true;
  }
};
int serve(std::istream& in, const std::function<void(const std::string&)>& send, bool knowledge) {
  Server s;
  s.send = send;
  s.knowledge = knowledge;
  char buf[4096];
  if (getcwd(buf, sizeof buf)) s.cwd = buf;
  bool down = false;
  int rc = 1;
  std::string body;
  while (read_msg(in, body)) {
    Parser p(body);
    const J m = p.all();
    if (!p.ok || m.t != 'o') { s.send("{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32700,\"message\":\"not JSON\"}}"); continue; }
    if (!s.handle(m, down, rc)) return rc;
  }
  return down ? 0 : 1;  // the input ended: a clean end only after shutdown
}
}  // namespace lsp

// Runs one command. `input` reads stdin (only called by commands that take it). Output goes to `out`, a message to `err`;
// returns the exit status. The store is closed again before returning, so calls can follow each other in one process.
int run(std::vector<std::string> args, const std::function<std::string()>& input, std::string& out, std::string& err) {
  const char* env = getenv("MEANING_REPO");
  std::string repo = env && *env ? env : ".meaning", branch, workspace;
  std::vector<std::string> docs;
  if (!args.empty() && (args[0] == "--version" || args[0] == "version")) {
    out = std::string("meaning-cli ") + kReleaseVersion + " (analyzer " + kAnalyzerVersion + ", schema " + kSchemaVersion + ", synprog " + std::to_string(sk::kVersion) + ")\n";
    return 0;
  }
  const char* key_env = getenv("MEANING_KEY");
  const char* trust_env = getenv("MEANING_TRUST");
  std::string key = key_env ? key_env : "", trust = trust_env ? trust_env : "";
  while (!args.empty() && args[0].size() > 2 && args[0].compare(0, 2, "--") == 0) {
    const std::string flag = args[0];
    std::string doc;
    std::string* dst = flag == "--repo" ? &repo : flag == "--branch" ? &branch : flag == "--workspace" ? &workspace : flag == "--key" ? &key : flag == "--trust" ? &trust : flag == "--doc" ? &doc : nullptr;
    if (args.size() < 2 || !dst) { err = "unknown option " + flag + "\n" + kUsage; return 2; }
    *dst = args[1];
    if (dst == &doc) docs.push_back(doc);
    args.erase(args.begin(), args.begin() + 2);
  }
  if (args.empty() || args[0] == "help" || args[0] == "--help") { out = kUsage; return args.empty() ? 2 : 0; }
  const std::string cmd = args[0];
  const std::vector<std::string> a(args.begin() + 1, args.end());
  if (cmd == "keygen" && a.size() <= 1) return keygen(a.empty() ? "" : a[0], out, err);
  if (!keys(key, trust, err)) return 1;  // set for this command only: a call without them signs nothing and trusts none
  if (cmd == "sketch") return sketch(a, out, err);  // program files, no store
  if (cmd == "synprog" && !a.empty()) return synprog(a, input, out, err);
  if (cmd == "syn" && !a.empty() && (a[0] == "compile" || a[0] == "templates" || a[0] == "terms" || a[0] == "emit" || a[0] == "run" || a[0] == "table")) return syn(a, input, out, err);
  if ((cmd == "qpu" && a.size() == 1) || (cmd == "qpu-bench" && a.empty())) {
    out = reason_impl(cmd == "qpu" ? "qpu.run" : "qpu.bench", cmd == "qpu" ? a[0] : "") + "\n";
    return out.compare(0, 9, "{\"error\":") == 0 ? 1 : 0;
  }
  // The session's knowledge: each --doc source analysed into the reasoner, in memory; nothing is stored.
  auto load = [&]() -> bool {
    reason_impl("reset", "");
    for (size_t i = 0; i < docs.size(); i++) {
      std::string text;
      if (!read_file(docs[i], text)) { err = "cannot read " + docs[i]; return false; }
      const std::string ref = docs[i].compare(0, 2, "./") == 0 ? docs[i].substr(2) : docs[i];
      const std::string r = reason_impl("ingest", ref + "\tdoc" + std::to_string(i + 1) + "\t" + std::to_string(i + 1) + "\t" + text);
      if (r.compare(0, 9, "{\"error\":") == 0) { err = docs[i] + ": " + r; return false; }
    }
    if (!workspace.empty()) {  // a workspace the knowledge has, or "*" (all)
      const std::string list = reason_impl("workspace", "");
      Parser p(list);
      const J ws = p.val();
      std::string names;
      bool known = workspace == "*";
      for (const J& w : ws.at("workspaces").a) { names += (names.empty() ? "" : ", ") + w.at("name").s; known |= w.at("name").s == workspace; }
      if (!known) { err = "no workspace " + workspace + " (the knowledge has: " + names + ", or * for all)"; return false; }
      reason_impl("workspace", workspace);
    }
    return true;
  };
  if (cmd == "syn" && a.size() == 1 && a[0] == "lsp") {
    const bool knowledge = !docs.empty() && load();
    if (!docs.empty() && !knowledge) return 1;
    if (lsp_in) return lsp::serve(*lsp_in, [&](const std::string& b) { *lsp_out << lsp::frame(b) << std::flush; }, knowledge);
    std::istringstream is(input());
    return lsp::serve(is, [&](const std::string& b) { out += lsp::frame(b); }, knowledge);
  }
  if (cmd == "syn" && !a.empty() && a[0] == "check") {
    std::string text, ref, file;
    std::string sources = "{";
    bool strategies = false;
    for (size_t i = 1; i < a.size(); i++) {
      if (a[i] == "--ref" && i + 1 < a.size()) { ref = a[++i]; continue; }
      if (a[i] == "--strategies") { strategies = true; continue; }
      if (a[i] == "--source" && i + 1 < a.size()) {
        const std::string s = a[++i];
        const size_t eq = s.find('=');
        std::string t;
        if (eq == std::string::npos || eq == 0) { err = "--source takes REF=FILE"; return 2; }
        if (!read_file(s.substr(eq + 1), t)) { err = "cannot read " + s.substr(eq + 1); return 1; }
        sources += std::string(sources.size() > 1 ? "," : "") + jquote(s.substr(0, eq)) + ":" + jquote(t);
        continue;
      }
      if (!file.empty() || (a[i].size() > 2 && a[i].compare(0, 2, "--") == 0)) { err = "bad arguments: syn check [--ref REF] [--source REF=FILE]... [--strategies] FILE\n" + std::string(kUsage); return 2; }
      file = a[i];
    }
    if (file.empty()) { err = "syn check takes a FILE (- for stdin)"; return 2; }
    if (file == "-") text = input();
    else if (!read_file(file, text)) { err = "cannot read " + file; return 1; }
    if (ref.empty() && file != "-") ref = file.compare(0, 2, "./") == 0 ? file.substr(2) : file;
    if (!load()) return 1;
    out = reason_impl("syn.check", "{\"text\":" + jquote(text) + ",\"ref\":" + jquote(ref) + ",\"sources\":" + sources + "}" + (strategies ? ",\"strategies\":true" : "") + "}") + "\n";
    // With --strategies, the classical and QPU strategies must agree too (WebGPU needs the page's GPU).
    const bool split = strategies && out.find("\"strategies\":{") != std::string::npos && out.find("\"agree\":true,\"compared\"") == std::string::npos;
    return out.compare(0, 9, "{\"error\":") == 0 || out.find(",\"ok\":true,") == std::string::npos || split ? 1 : 0;
  }
  // syn query FILE [REL]: the file's rules run on the knowledge, with the file's own statements: a line per relation
  // ("NAME<TAB>COUNT"), then the strata, rounds and tuples derived; with REL, its tuples, a line each ("FIELD=VALUE<TAB>..."),
  // then their count. Its problems as FILE:LINE: message.
  if (cmd == "syn" && (a.size() == 2 || a.size() == 3) && a[0] == "query") {
    std::string text;
    if (a[1] == "-") text = input();
    else if (!read_file(a[1], text)) { err = "cannot read " + a[1]; return 1; }
    const std::string ref = a[1] == "-" ? "" : a[1].compare(0, 2, "./") == 0 ? a[1].substr(2) : a[1];
    if (!load()) return 1;
    const std::string res = reason_impl("syn.query", "{\"text\":" + jquote(text) + ",\"ref\":" + jquote(ref) + (a.size() == 3 ? ",\"limit\":100000000,\"rel\":" + jquote(a[2]) : "") + "}");
    Parser p(res);
    const J r = p.all();
    if (!p.ok || r.t != 'o' || r.at("error").t == 's') { err = r.at("error").t == 's' ? r.at("error").s : "syn.query failed"; return 1; }
    auto n = [](const J& j) { return std::to_string((long)j.d); };
    if (r.at("ran").d == 0) {
      for (const J& i : r.at("issues").a) err += (err.empty() ? "" : "\n") + (a[1] == "-" ? std::string("-") : a[1]) + ":" + n(i.at("line")) + ": " + i.at("message").s;
      return 1;
    }
    if (a.size() == 3) {
      for (const J& row : r.at("rows").a) {
        std::string l;
        for (auto& [k, v] : row.o) l += (l.empty() ? "" : "\t") + k + "=" + jcanon(v);
        out += l + "\n";
      }
      out += a[2] + ": " + n(r.at("count")) + (r.at("count").d == 1 ? " tuple\n" : " tuples\n");
      return 0;
    }
    for (const J& x : r.at("relations").a) out += x.at("name").s + "\t" + n(x.at("count")) + "\n";
    out += n(r.at("rules")) + " rules in " + n(r.at("strata")) + " strata: " + n(r.at("rounds")) + " rounds, " + n(r.at("derived")) + " tuples derived\n";
    return 0;
  }
  if (cmd == "syn" && a.size() == 1 && a[0] == "schema") {  // the knowledge typed by its structure
    if (!load()) return 1;
    out = reason_impl("syn.schema", "") + "\n";
    return out.compare(0, 9, "{\"error\":") == 0 ? 1 : 0;
  }
  if (cmd == "reason" && !a.empty()) {
    if (!load()) return 1;
    std::string arg;
    for (size_t i = 1; i < a.size(); i++) arg += (i > 1 ? "\t" : "") + a[i];
    out = reason_impl(a[0], arg) + "\n";
    return out.compare(0, 9, "{\"error\":") == 0 ? 1 : 0;
  }

  // The store: the branch's program.
  auto need = [&](size_t lo, size_t hi) { return a.size() >= lo && a.size() <= hi; };
  if (store_open(repo.c_str()) < 0) { err = std::string("cannot open ") + repo + ": " + store_error(); return 1; }
  struct Close { ~Close() { store_close(); } } closer;
  if (store_use(branch.c_str()) < 0) { err = store_error(); return 1; }
  auto give = [&](const char* r) {  // a store result, or its error
    if (!r) { err = store_error(); return 1; }
    out.assign(r, (size_t)store_ret_len());
    if (out.empty() || out.back() != '\n') out += '\n';
    return 0;
  };
  if (cmd == "ingest") return ingest(a, out, err);
  if (cmd == "put" && need(1, 2)) {  // streamed: the source is never held whole
    if (store_put_begin(a[0].c_str()) < 0) { err = store_error(); return 1; }
    if (a.size() == 1 || a[1] == "-") {
      const std::string data = input();
      for (size_t at = 0; at < data.size(); at += 65536) store_put_chunk(data.data() + at, (int)std::min<size_t>(65536, data.size() - at));
    } else {
      FILE* f = fopen(a[1].c_str(), "rb");
      if (!f) { store_put_end(); err = "cannot read " + a[1]; return 1; }
      char b[65536];
      size_t k;
      while ((k = fread(b, 1, sizeof b, f)) > 0) store_put_chunk(b, (int)k);
      fclose(f);
    }
    return give(store_put_end());
  }
  if (cmd == "info" && need(0, 0)) return give(store_info());
  if (cmd == "verify" && need(0, 0)) {
    if (give(store_verify())) return 1;
    return out.compare(0, 10, "{\"ok\":true") == 0 ? 0 : 1;
  }
  if (cmd == "ask" && (a.size() == 1 || (a.size() == 3 && a[1] == "--limit"))) return give(store_ask(a[0].c_str(), a.size() == 3 ? atoi(a[2].c_str()) : 20));
  if (cmd == "path" && need(2, 2)) return give(store_path(a[0].c_str(), a[1].c_str()));
  if (cmd == "impact" && need(1, 2)) return give(store_impact(a[0].c_str(), a.size() == 2 ? atoi(a[1].c_str()) : 5));
  if (cmd == "findings" && need(0, 0)) return give(store_findings());
  if (cmd == "run" && a.size() >= 1) {  // run OP [ARG...] [--ref REF]...: the reasoner on the branch's program
    std::string arg, refs;
    for (size_t i = 1; i < a.size(); i++) {
      if (a[i] == "--ref" && i + 1 < a.size()) { refs += a[++i] + "\n"; continue; }
      arg += (arg.empty() ? "" : "\t") + a[i];
    }
    return give(store_run(a[0].c_str(), arg.c_str(), refs.c_str()));
  }
  if (cmd == "entities" && need(0, 1)) return give(store_entities(a.empty() ? 50 : atoi(a[0].c_str())));
  if (cmd == "disasm" && need(0, 0)) return give(store_disasm());
  if (cmd == "locate" && a.size() >= 2) {
    const char* r = store_export();
    if (!r) { err = store_error(); return 1; }
    sk::Program p;
    std::string why;
    if (!sk::read(std::string(r, (size_t)store_ret_len()), p, why)) { err = why; return 1; }
    bool rows = false;
    std::vector<std::string> inputs;
    for (size_t i = 1; i < a.size(); i++) { if (a[i] == "--rows") rows = true; else inputs.push_back(a[i]); }
    return locate(p, a[0], rows, inputs, out, err);
  }
  if (cmd == "export" && need(0, 1)) {
    const char* r = store_export();
    if (!r) { err = store_error(); return 1; }
    const std::string w(r, (size_t)store_ret_len());
    if (a.empty() || a[0] == "-") { out = w; return 0; }
    if (!write_file(a[0], w)) { err = "cannot write " + a[0]; return 1; }
    out = "wrote " + std::to_string(w.size()) + " bytes to " + a[0] + "\n";
    return 0;
  }
  if (cmd == "import" && need(0, 1)) {
    std::string data;
    if (a.size() == 1 && a[0] != "-") { if (!read_file(a[0], data)) { err = "cannot read " + a[0]; return 1; } }
    else data = input();
    store_import_begin();
    store_put_chunk(data.data(), (int)data.size());
    return give(store_import_end());
  }
  if (cmd == "branches" && need(0, 0)) return give(store_branches());
  if (cmd == "branch" && need(1, 2)) return give(store_branch_create(a[0].c_str(), a.size() > 1 ? a[1].c_str() : ""));
  if (cmd == "delete-branch" && need(1, 1)) { if (store_branch_delete(a[0].c_str()) < 0) { err = store_error(); return 1; } out = "deleted " + a[0] + "\n"; return 0; }
  if (cmd == "merge" && need(1, 1)) return give(store_merge(a[0].c_str()));
  err = "bad command or arguments: " + cmd + "\n" + kUsage;
  return 2;
}
}  // namespace cli

#ifndef MEANING_CLI_NO_MAIN
#include <iostream>
#include <sstream>
int main(int argc, char** argv) {
  std::string out, err;
  cli::lsp_in = &std::cin;  // syn lsp answers each message as it arrives
  cli::lsp_out = &std::cout;
  const int rc = cli::run(std::vector<std::string>(argv + 1, argv + argc), [] { std::stringstream ss; ss << std::cin.rdbuf(); return ss.str(); }, out, err);
  fwrite(out.data(), 1, out.size(), stdout);
  if (!err.empty()) fprintf(stderr, "meaning-cli: %s\n", err.c_str());
  return rc;
}
#endif
