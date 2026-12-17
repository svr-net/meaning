// The .syn source language (docs/synaptic-language.md, step 4): rules, budgets, figures, what-ifs and questions written as
// source, compiled and checked. The parser, and the lowering of a program's knowledge lines to statements, are the analyzer's
// (src/formats.cpp): a .syn source is stored, analyzed, compiled into the synaptic program and cited as any source is, each
// statement at its line. Here, the ops over a program as a whole:
//   syn.compile {text, ref}             each line's reading, the entities, what-ifs, questions and checks, and every problem at
//                                       its line; nothing is reasoned
//   syn.edit {text, ref, at}            what an editor shows as it is typed (the page's .syn editor, meaning-cli syn lsp): each
//                                       line's reading, term and tier, the problems with their columns, the symbols and where
//                                       they are used, and at a cursor its hover, definition and completions
//   syn.check {text, ref, sources}      the program added to a copy of the knowledge (nothing is stored): what it would
//                                       introduce and resolve (the merge gate), what each of its bounds breaks and holds, each
//                                       what-if's verdict, each question's answer and each expect's result. `sources` holds
//                                       the text of each source a what-if edits (the store keeps no text: the caller has it).
//                                       `strategies` (true, or names) checks it again under classical, qpu and webgpu and
//                                       says, line by line, whether they agree
// Either takes the program's text alone instead of the object. A ref is the program's (default syn/<program name>.syn); it
// always ends in .syn, so the analyzer reads it as .syn. Included by meaning.cpp after golden.cpp, inside its namespace.
namespace {

// The ops an ask or an expect may run: the reasoning ops that read the knowledge, never change it.
const std::set<std::string>& syn_ask_ops() {
  static actor::Lazy<const std::set<std::string>> s;
  return s([] { return std::set<std::string>{"ask", "query", "select", "audit", "entity", "history", "conflicts", "conflicts.history", "supersessions", "caveats",
                                             "qualify", "rule_violations", "rule_check", "impact", "traverse", "impact.report", "impact.invalidate", "budgets",
                                             "tradeoffs", "caches", "loops", "explain", "stats", "contexts"}; });
}

struct SynIn { std::string text, ref; std::map<std::string, std::string> sources; bool sources_given = false; };
bool syn_in(const std::string& arg, SynIn& in, std::string& err) {
  size_t i = 0;
  while (i < arg.size() && isspace((unsigned char)arg[i])) i++;
  if (i < arg.size() && arg[i] == '{') {
    Parser p(arg);
    const J j = p.all();
    if (!p.ok || j.t != 'o') { err = "expected {text, ref, sources} or the program's text"; return false; }
    in.text = j.at("text").s;
    in.ref = trim(j.at("ref").s);
    for (auto& kv : j.at("sources").o) if (kv.second.t == 's') in.sources[kv.first] = kv.second.s;
    in.sources_given = j.at("sources").t == 'o';
  } else in.text = arg;
  return true;
}
std::string syn_ref(const SynIn& in, const SynProgram& P) {
  std::string r = in.ref.empty() ? "syn/" + (P.name.empty() ? std::string("program") : P.name) : in.ref;
  if (r.size() < 4 || r.compare(r.size() - 4, 4, ".syn") != 0) r += ".syn";
  return r;
}

// A literal an expect compares with: JSON, or JavaScript-style (as golden answers are written). False when it is not one.
bool syn_literal(const std::string& s, J& out) {
  JLit l(s);
  l.ws();
  out = l.val();
  l.ws();
  return l.i == s.size() && (out.t != 'n' || trim(s) == "null");
}

// The checks the parser cannot make alone: ops an ask may run, what-ifs an expect names, literals, what a drop removes.
// With use reason: the program's library (src/reason.syn's declarations, the program's in place of those it overrides), made
// and checked as src/reason.syn's is. A problem with it is told at the override of the declaration it is about, else at the
// use line. Null without use reason, or while the program's code has problems.
std::shared_ptr<const qr::Library> syn_library(const SynProgram& P, std::vector<SynIssue>& issues) {
  if (!P.use_line || !P.code || !P.issues.empty()) return nullptr;
  auto L = std::make_shared<qr::Library>(qr::make_library(P.code));
  for (auto& pr : L->problems) {
    int line = P.use_line;
    for (auto& o : P.overrides) if (o.name == pr.name) line = o.line;
    issues.push_back({line, 0, 0, (line == P.use_line ? "src/reason.syn with the program's overrides: " : "") + pr.msg});
  }
  return L;
}
std::shared_ptr<const qr::Library> syn_validate(const SynProgram& P, std::vector<SynIssue>& issues) {
  auto issue = [&](int line, const std::string& m) { issues.push_back({line, 0, 0, m}); };
  auto target = [&](int line, const SynTarget& t) {
    if (t.kind == 'o' && !syn_ask_ops().count(t.op))
      issue(line, t.op + " is not a question: ask runs a reasoning op that reads (ask, impact, conflicts, rule_violations, budgets, select, ...)");
    if (t.kind == 'w' && std::none_of(P.whatifs.begin(), P.whatifs.end(), [&](const SynWhatif& w) { return w.name == t.name; }))
      issue(line, "no whatif " + t.name + " in this program");
  };
  for (auto& a : P.asks) target(a.line, a.t);
  for (auto& x : P.expects) {
    target(x.line, x.t);
    J w;
    if (!syn_literal(x.want, w)) issue(x.line, "expected a value to compare with (3, \"text\", true, [\"a\", \"b\"]), not " + x.want);
    else if ((x.cmp == "<" || x.cmp == "<=" || x.cmp == ">" || x.cmp == ">=") && w.t != 'd') issue(x.line, x.cmp + " compares numbers");
  }
  std::set<std::string> keys;
  for (auto& s : P.stmts) keys.insert(s.key);
  for (auto& w : P.whatifs) {
    for (auto& d : w.drops) if (!keys.count(d.key)) issue(d.line, "drop: no line of the program states this (the same kind, metric, entity and scope)");
    if (w.adds.empty() && w.drops.empty() && w.edits.empty()) issue(w.line, "whatif " + w.name + " changes nothing: follow it with indented lines");
  }
  return syn_library(P, issues);
}

std::string syn_stmt_json(const SynStmt& s) {
  return "{\"line\":" + std::to_string(s.line) + ",\"kind\":" + q(s.kind) + ",\"syn\":" + q(s.text) + ",\"reading\":" + q(s.reading) + "}";
}
std::string syn_target_json(const SynTarget& t) {
  std::string path;
  for (size_t i = 0; i < t.path.size(); i++) path += (i ? "." : "") + t.path[i];
  const std::string op = t.kind == 'w' ? "whatif" : t.kind == 'p' ? "program" : t.op, arg = t.kind == 'w' ? t.name : t.arg;
  return "\"op\":" + q(op) + ",\"arg\":" + q(arg) + ",\"path\":" + q(path);
}
std::string syn_issues_json(const std::vector<SynIssue>& v) {
  std::vector<SynIssue> s = v;
  std::stable_sort(s.begin(), s.end(), [](const SynIssue& a, const SynIssue& b) { return a.line < b.line; });
  std::vector<std::string> o;
  for (auto& i : s) o.push_back("{\"line\":" + std::to_string(i.line) + ",\"message\":" + q(i.msg) + "}");
  return arr(o);
}
std::string code_json(const code::Module& M);  // below: a program's declarations
std::string syn_overrides_json(const SynProgram& P, const qr::Library* L);  // below: use reason's overrides
// The program as compiled: everything but the reasoning (the fields syn.compile returns, without its braces).
std::string syn_compiled(const SynProgram& P, const std::string& ref, const std::vector<SynIssue>& issues, bool ok) {
  std::vector<std::string> st, en, wi, as, ex;
  std::set<std::string> needs;
  for (auto& s : P.stmts) st.push_back(syn_stmt_json(s));
  for (auto& [id, e] : P.ents) en.push_back("{\"id\":" + q(id) + ",\"name\":" + q(e.first) + ",\"type\":" + q(e.second) + "}");
  for (auto& w : P.whatifs) {
    std::vector<std::string> a, d, e;
    for (auto& s : w.adds) a.push_back(syn_stmt_json(s));
    for (auto& s : w.drops) d.push_back(syn_stmt_json(s));
    for (auto& x : w.edits) {
      e.push_back("{\"line\":" + std::to_string(x.line) + ",\"ref\":" + q(x.ref) + ",\"from\":" + q(x.from) + ",\"to\":" + q(x.to) + "}");
      needs.insert(x.ref);
    }
    wi.push_back("{\"name\":" + q(w.name) + ",\"label\":" + q(w.label) + ",\"line\":" + std::to_string(w.line) + ",\"statements\":" + arr(a) + ",\"drops\":" + arr(d) +
                 ",\"edits\":" + arr(e) + "}");
  }
  for (auto& a : P.asks) as.push_back("{\"line\":" + std::to_string(a.line) + ",\"syn\":" + q(a.text) + "," + syn_target_json(a.t) + "}");
  for (auto& x : P.expects)
    ex.push_back("{\"line\":" + std::to_string(x.line) + ",\"syn\":" + q(x.text) + "," + syn_target_json(x.t) + ",\"cmp\":" + q(x.cmp) + ",\"want\":" + q(x.want) + "}");
  return "\"ref\":" + q(ref) + ",\"name\":" + q(P.name) + ",\"workspace\":" + q(P.workspace.empty() ? "main" : P.workspace) + ",\"ok\":" + (ok ? "true" : "false") +
         ",\"statements\":" + arr(st) + ",\"entities\":" + arr(en) + ",\"whatifs\":" + arr(wi) + ",\"asks\":" + arr(as) + ",\"expects\":" + arr(ex) +
         ",\"needs\":" + strs(std::vector<std::string>(needs.begin(), needs.end())) + ",\"issues\":" + syn_issues_json(issues) +
         (P.use_line ? ",\"use\":{\"line\":" + std::to_string(P.use_line) + ",\"overrides\":" + syn_overrides_json(P, nullptr) + "}" : std::string()) +
         (P.code ? ",\"code\":" + code_json(*P.code) : std::string());
}

// ---- the code layer (src/syncode.cpp): a program's declarations, a kernel's table, an expression run
std::string syn_rm_json(const std::vector<uint32_t>& table, int k, int m);  // the kernel's Reed–Muller form (src/qreason.cpp)
std::string code_fields_json(const code::Module& M, const std::vector<code::Bits>& b) {
  std::vector<std::string> o;
  for (auto& x : b) o.push_back("{\"name\":" + q(x.name) + ",\"bits\":" + std::to_string(x.bits) + ",\"type\":" + q(x.type) + "}");
  return arr(o);
}
std::string code_json(const code::Module& M) {
  std::vector<std::string> en, ty, fn;
  // A declaration's line: with use reason, one of src/reason.syn's by its line there.
  auto ln = [&](int line) { return M.from_lib(line) ? ",\"line\":" + std::to_string(line - M.lib + 1) + ",\"from\":\"src/reason.syn\"" : ",\"line\":" + std::to_string(line); };
  for (auto& e : M.enums) {
    const int t = M.type_of.at(e.name);
    en.push_back("{\"name\":" + q(e.name) + ln(e.line) + ",\"values\":" + strs(e.vals) + ",\"bits\":" + std::to_string(M.width(t)) +
                 ",\"else\":" + (e.other < 0 ? "null" : q(e.vals[e.other])) + "}");
  }
  for (auto& r : M.recs) {
    if (r.name.empty()) continue;
    std::vector<std::string> f;
    for (auto& x : r.fields) f.push_back("{\"name\":" + q(x.name) + ",\"type\":" + q(M.name(x.type)) + "}");
    ty.push_back("{\"name\":" + q(r.name) + ln(r.line) + ",\"fields\":" + arr(f) + "}");
  }
  for (auto& f : M.fns) {
    std::vector<std::string> ps;
    for (size_t i = 0; i < f.pnames.size(); i++) ps.push_back("{\"name\":" + q(f.pnames[i]) + ",\"type\":" + q(M.name(f.ptypes[i])) + "}");
    std::string k;
    if (f.kernel && f.ok) {
      std::vector<code::Bits> in, out;
      for (size_t i = 0; i < f.ptypes.size(); i++) code::flatten(M, f.ptypes[i], f.pnames[i], in);
      code::flatten(M, f.ret, "", out);
      k = ",\"inputs\":" + code_fields_json(M, in) + ",\"outputs\":" + code_fields_json(M, out) + ",\"k\":" + std::to_string(code::inputs(M, f)) +
          ",\"m\":" + std::to_string(M.width(f.ret));
    }
    fn.push_back("{\"name\":" + q(f.name) + ",\"kind\":" + q(f.kernel ? "kernel" : "fn") + ln(f.line) + ",\"params\":" + arr(ps) +
                 ",\"result\":" + q(M.name(f.ret)) + ",\"ok\":" + (f.ok ? "true" : "false") + k + "}");
  }
  std::vector<std::string> rl, ru;
  for (auto& r : M.rels) {
    std::vector<std::string> fs;
    for (size_t i = 0; i < r.fields.size(); i++) fs.push_back("{\"name\":" + q(r.fields[i]) + ",\"type\":" + q(M.name(r.types[i])) + "}");
    int n = 0;
    for (auto& x : M.rules) n += M.rels[x.rel].name == r.name;
    rl.push_back("{\"name\":" + q(r.name) + ln(r.line) + ",\"input\":" + (r.input ? "true" : "false") + ",\"fields\":" + arr(fs) +
                 ",\"rules\":" + std::to_string(n) + (r.from_name.empty() ? std::string() : ",\"components\":" + q(r.from_name)) + "}");
  }
  for (auto& x : M.rules) {
    int stratum = -1;
    for (size_t i = 0; i < M.strata.size(); i++) for (int ri : M.strata[i].rules) if (&M.rules[(size_t)ri] == &x) stratum = (int)i;
    ru.push_back("{\"derives\":" + q(M.rels[x.rel].name) + ln(x.line) + ",\"clauses\":" + std::to_string(x.body.size()) +
                 ",\"stratum\":" + std::to_string(stratum) + ",\"ok\":" + (x.ok ? "true" : "false") + "}");
  }
  return "{\"enums\":" + arr(en) + ",\"types\":" + arr(ty) + ",\"functions\":" + arr(fn) + ",\"relations\":" + arr(rl) + ",\"rules\":" + arr(ru) +
         ",\"strata\":" + std::to_string(M.strata.size()) + "}";
}
// syn.run: {"text": SOURCE, "expr": "bound(le, true, gt, false, above, false)"} -> the value, run in the program's scope.
std::string syn_run_json(const std::string& arg) {
  Timer timer("syn.run");
  SynIn in;
  std::string err;
  if (!syn_in(arg, in, err)) return "{\"error\":" + q(err) + "}";
  Parser ap(arg);
  const J a = ap.all();
  const std::string expr = a.at("expr").t == 's' ? a.at("expr").s : "";
  if (expr.empty()) return "{\"error\":\"give expr: the expression to run\"}";
  const SynProgram P = syn_parse(in.text);
  const code::Module none;
  std::string json, type;
  if (!code::run_expr(P.code ? *P.code : none, expr, json, type, err)) return "{\"error\":" + q(err) + "}";
  return "{\"expr\":" + q(expr) + ",\"value\":" + json + ",\"type\":" + q(type) + "}";
}
// syn.table: {"text": SOURCE, "kernel": NAME[, "rows": true]} -> its fields, its truth table (output bits by input pattern), the
// patterns outside its domain, its Reed–Muller form (the circuit the QPU would run) and, with rows, each pattern decoded.
std::string syn_table_json(const std::string& arg) {
  Timer timer("syn.table");
  SynIn in;
  std::string err;
  if (!syn_in(arg, in, err)) return "{\"error\":" + q(err) + "}";
  Parser ap(arg);
  const J a = ap.all();
  const std::string name = a.at("kernel").t == 's' ? a.at("kernel").s : "";
  const SynProgram P = syn_parse(in.text);
  if (!P.code) return "{\"error\":\"the source declares no kernel\"}";
  const code::Module& M = *P.code;
  const int fi = M.find_fn(name);
  if (fi < 0 || !M.fns[fi].kernel) return "{\"error\":" + q("no kernel " + name + " in the source") + "}";
  std::vector<uint32_t> t;
  size_t outside = 0;
  if (!code::table(M, fi, t, err, &outside)) {
    for (auto& i : M.issues) if (err.find("compiles") != std::string::npos) { err = "line " + std::to_string(i.line) + ": " + i.msg; break; }
    return "{\"error\":" + q(err) + "}";
  }
  const code::Fn& f = M.fns[fi];
  std::vector<code::Bits> inb, outb;
  for (size_t i = 0; i < f.ptypes.size(); i++) code::flatten(M, f.ptypes[i], f.pnames[i], inb);
  code::flatten(M, f.ret, "", outb);
  const int k = code::inputs(M, f), m = M.width(f.ret);
  std::vector<std::string> tv, rows;
  for (uint32_t v : t) tv.push_back(std::to_string(v));
  if (a.at("rows").t == 'b' && a.at("rows").d != 0 && k <= 12) {
    for (uint32_t x = 0; x < t.size(); x++) {
      std::vector<code::Val> args(f.ptypes.size());
      int pos = 0;
      bool inside = true;
      for (size_t i = 0; i < f.ptypes.size(); i++) inside &= code::decode(M, f.ptypes[i], x, pos, args[i]);
      if (!inside) continue;
      std::string o = "{";
      pos = 0;
      for (size_t i = 0; i < f.ptypes.size(); i++) o += (i ? "," : "") + q(f.pnames[i]) + ":" + code::bits_json(M, f.ptypes[i], x, pos);
      int op = 0;
      rows.push_back("{\"input\":" + std::to_string(x) + ",\"args\":" + o + "},\"output\":" + std::to_string(t[x]) + ",\"result\":" + code::bits_json(M, f.ret, t[x], op) + "}");
    }
  }
  return "{\"kernel\":" + q(name) + ",\"line\":" + std::to_string(f.line) + ",\"inputs\":" + code_fields_json(M, inb) + ",\"outputs\":" + code_fields_json(M, outb) +
         ",\"k\":" + std::to_string(k) + ",\"m\":" + std::to_string(m) + ",\"patterns\":" + std::to_string(t.size()) + ",\"outside\":" + std::to_string(outside) +
         ",\"table\":[" + join(tv, ",") + "],\"circuit\":" + syn_rm_json(t, k, m) + (rows.empty() ? "" : ",\"rows\":" + arr(rows)) + "}";
}

std::string syn_compile_json(const std::string& arg) {
  Timer timer("syn.compile");
  SynIn in;
  std::string err;
  if (!syn_in(arg, in, err)) return "{\"error\":" + q(err) + "}";
  const SynProgram P = syn_parse(in.text);
  std::vector<SynIssue> issues = P.issues;
  syn_validate(P, issues);
  return "{" + syn_compiled(P, syn_ref(in, P), issues, issues.empty()) + "}";
}

// The program as a what-if leaves it: its header, its statements with the what-if's replacing those they share a key with
// (in place) and dropping those it drops, then the what-if's new statements.
std::string syn_whatif_text(const SynProgram& P, const SynWhatif& w) {
  std::string o;
  for (auto& h : P.head) o += h + "\n";
  std::set<std::string> drop, used;
  for (auto& d : w.drops) drop.insert(d.key);
  for (auto& s : P.stmts) {
    if (drop.count(s.key)) continue;
    const SynStmt* r = nullptr;
    for (auto& a : w.adds) if (a.key == s.key) r = &a;
    if (r) used.insert(r->key);
    o += (r ? r->text : s.text) + "\n";
  }
  for (auto& a : w.adds) if (!used.count(a.key)) o += a.text + "\n";
  return o;
}

// A part of an answer: path members are fields, list indices, * (every member) or length (of a list or a string).
J syn_pick(const J& j, const std::vector<std::string>& path, size_t k = 0) {
  if (k == path.size()) return j;
  const std::string& p = path[k];
  if (p == "*") {
    J out;
    out.t = 'a';
    if (j.t == 'a') for (auto& x : j.a) out.a.push_back(syn_pick(x, path, k + 1));
    else if (j.t == 'o') for (auto& kv : j.o) out.a.push_back(syn_pick(kv.second, path, k + 1));
    return out;
  }
  if (j.t == 'o') for (auto& kv : j.o) if (kv.first == p) return syn_pick(kv.second, path, k + 1);
  if (p == "length" && (j.t == 'a' || j.t == 's')) { J n; n.t = 'd'; n.d = (double)(j.t == 'a' ? j.a.size() : j.s.size()); return syn_pick(n, path, k + 1); }
  if (j.t == 'a' && !p.empty() && std::all_of(p.begin(), p.end(), [](char c) { return isdigit((unsigned char)c); })) {
    const size_t i = (size_t)atol(p.c_str());
    return i < j.a.size() ? syn_pick(j.a[i], path, k + 1) : J();
  }
  return J();
}
bool syn_equal(const J& a, const J& b) { return a.t == 'd' && b.t == 'd' ? std::fabs(a.d - b.d) <= 1e-9 * std::max(1.0, std::fabs(b.d)) : jcanon(a) == jcanon(b); }
// has: a list holds each wanted member (a list wants each of its own); a text holds each wanted text; an object each wanted key.
bool syn_has(const J& got, const J& want) {
  std::vector<const J*> ws;
  if (want.t == 'a') for (auto& w : want.a) ws.push_back(&w); else ws.push_back(&want);
  for (const J* w : ws) {
    bool in = false;
    if (got.t == 'a') for (auto& x : got.a) in = in || syn_equal(x, *w);
    else if (got.t == 's') in = w->t == 's' && got.s.find(w->s) != std::string::npos;
    else if (got.t == 'o') for (auto& kv : got.o) in = in || (w->t == 's' && kv.first == w->s);
    if (!in) return false;
  }
  return true;
}
bool syn_lacks(const J& got, const J& want) {
  if (want.t == 'a') { for (auto& w : want.a) if (syn_has(got, w)) return false; return true; }
  return !syn_has(got, want);
}
bool syn_compare(const J& got, const std::string& cmp, const J& want) {
  if (cmp == "=") return syn_equal(got, want);
  if (cmp == "!=") return !syn_equal(got, want);
  if (cmp == "has") return syn_has(got, want);
  if (cmp == "lacks") return syn_lacks(got, want);
  if (got.t != 'd' || want.t != 'd') return false;
  return cmp == "<" ? got.d < want.d : cmp == "<=" ? got.d <= want.d : cmp == ">" ? got.d > want.d : got.d >= want.d;
}

// One reasoning op on a knowledge that is not the session's (an engine session does not see it): the program's questions.
std::string syn_run(KB& kb, const std::string& op, const std::string& arg) {
  KB* saved = g_on;
  g_on = &kb;
  std::string r = reason_impl(op, arg);
  g_on = saved;
  return r;
}

// The strategies a program's questions can be answered under (src/qreason.cpp, included after this file): classical; qpu,
// every decision from the kernels' tables as the CPU's run of their circuits decodes them and every guardrail and path product
// off an amplitude; webgpu, the same from the tables the GPU's run decoded, once the page has run the kernels on it (qpu.reason
// with WebGPU). syn_strategy puts one in place ("" when it could, else why not); syn_strategy_end puts back what was.
std::string syn_strategy(const std::string& s);
void syn_strategy_end();
std::string syn_gpu_specs();  // the kernels' table specs: run on the GPU (qpu.plan, then qpu.check), they install webgpu's tables

// One run of a checked program on a knowledge: what syn.check reports of it.
struct SynRun {
  std::string program;
  std::vector<std::string> rules, whatifs, asks, expects;
  std::map<std::string, std::string> whatif;  // name -> its report
  std::vector<SynIssue> issues;               // what the what-ifs' edits could not do
  size_t introduced = 0;
  int definite = 0, possible = 0, passed = 0, failed = 0;
};
namespace sk { std::unordered_map<std::string, std::string> typed_ids(const ARec& r); }  // src/sketch.cpp
SynRun syn_check_run(KB& kb, const SynProgram& P, const SynIn& in, const std::string& ref) {
  SynRun R;
  // The program on a copy of the knowledge, a day after its latest version, in the program's workspace.
  const std::string ws = P.workspace.empty() ? "main" : P.workspace;
  long t = 0;
  for (auto& kv : kb.vers) for (auto& ver : kv.second) t = std::max(t, ver.time);
  KB base = kb;
  base.active_ws = ws;
  auto add = [&](KB& k, const std::string& text, const std::string& r, const char* commit, long time) {
    const std::string raw = analyzed_for(k, text, r);  // (a Parser reads the string it is given in place)
    Parser p(raw);
    const J rec = p.all();
    if (p.ok && rec.t == 'o') add_record(k, rec, commit, time);
  };
  add(base, in.text, ref, "syn", t + 86400);
  const Preview gate = preview(kb, base);
  R.introduced = gate.introduced.size();

  // Each bound the program states: what it breaks (definite or possible) and the figures it holds.
  std::vector<const Fact*> cur;
  std::unordered_map<std::string, const Fact*> mine;
  for (auto& f : base.facts) if (f.current) { cur.push_back(&f); if (f.source == ref) mine[f.id] = &f; }
  std::vector<Violation> held;
  const std::vector<Violation> vs = rule_violations(cur, scan(base), &held);
  const std::unordered_map<std::string, std::string> typed = base.typed ? sk::typed_ids(analyze_typed(in.text, ref)) : std::unordered_map<std::string, std::string>();
  for (auto& s : P.stmts) {
    if (s.kind != "rule" && s.kind != "budget" && s.kind != "floor") continue;
    std::string id = hash(ref + "|" + s.reading);
    if (base.typed) { auto t = typed.find(id); if (t != typed.end()) id = t->second; }  // typed knowledge names it by its typed identity
    auto f = mine.find(id);
    std::vector<std::string> br, ho;
    int definite = 0;
    std::set<std::string> seen;
    for (auto& v : vs) if (v.rule->id == id && v.rule->source == ref && in_ws(base, v.stmt->ctx)) { definite += v.certainty == "definite"; br.push_back(js(v)); }
    for (auto& v : held)
      if (v.rule->id == id && v.rule->source == ref && in_ws(base, v.stmt->ctx) && seen.insert(v.stmt->source + "|" + v.stmt->id + "|" + v.sq->text).second) ho.push_back(js(v));
    const int possible = (int)br.size() - definite;
    R.definite += definite; R.possible += possible;
    R.rules.push_back("{\"line\":" + std::to_string(s.line) + ",\"syn\":" + q(s.text) + ",\"reading\":" + q(s.reading) + ",\"id\":" + q(id) +
                      ",\"bound\":" + (f != mine.end() && f->second->modality == "rule" ? "true" : "false") + ",\"definite\":" + std::to_string(definite) +
                      ",\"possible\":" + std::to_string(possible) + ",\"breaks\":" + arr(br) + ",\"holds\":" + arr(ho) + "}");
  }
  R.program = "{\"mergeable\":" + std::string(gate.introduced.empty() ? "true" : "false") + ",\"introduced\":" + arr(gate.introduced) +
              ",\"resolved\":" + arr(gate.resolved) + ",\"statements\":" + std::to_string(mine.size()) + ",\"definite\":" + std::to_string(R.definite) +
              ",\"possible\":" + std::to_string(R.possible) + "}";

  // Each what-if: the program as it would leave it, and the sources it edits, on a fork of the checked knowledge.
  for (auto& w : P.whatifs) {
    KB fork = base;
    fork.active_ws = ws;
    std::vector<std::pair<std::string, std::string>> changed;  // ref, the text it would have
    if (!w.adds.empty() || !w.drops.empty()) changed.push_back({ref, syn_whatif_text(P, w)});
    std::map<std::string, std::string> edited;
    for (auto& e : w.edits) {
      std::string& text = edited.count(e.ref) ? edited[e.ref] : (edited[e.ref] = in.sources.at(e.ref));
      const size_t at = text.find(e.from);
      if (at == std::string::npos) { R.issues.push_back({e.line, 0, 0, "edit " + e.ref + ": \"" + e.from + "\" is not in its text"}); continue; }
      text.replace(at, e.from.size(), e.to);
    }
    for (auto& kv : edited) changed.push_back(kv);
    std::vector<std::string> changes;
    for (auto& [r, text] : changed) {
      add(fork, text, r, "whatif", t + 2 * 86400);
      const auto& vers = fork.vers[r];
      std::string change = "a new source";
      if (vers.size() >= 2) { int na = 0, nr = 0, nm = 0; change = version_change(fork, r, vers[vers.size() - 2], vers.back(), na, nr, nm); }
      changes.push_back("{\"ref\":" + q(r) + ",\"change\":" + q(change) + "}");
    }
    const Preview pv = preview(base, fork);
    const std::string rep = "{\"name\":" + q(w.name) + ",\"label\":" + q(w.label) + ",\"line\":" + std::to_string(w.line) +
                            ",\"mergeable\":" + (pv.introduced.empty() ? "true" : "false") + ",\"introduced\":" + arr(pv.introduced) + ",\"resolved\":" + arr(pv.resolved) +
                            ",\"changes\":" + arr(changes) + "}";
    R.whatif[w.name] = rep;
    R.whatifs.push_back(rep);
  }

  // The questions, on the checked knowledge in the program's workspace; each answer once.
  std::map<std::string, std::string> answers;
  auto answer = [&](const SynTarget& tg) -> const std::string& {
    const std::string k = tg.op + "\x1f" + tg.arg;
    auto it = answers.find(k);
    if (it == answers.end()) it = answers.emplace(k, syn_run(base, tg.op, tg.arg)).first;
    return it->second;
  };
  auto value = [&](const SynTarget& tg) {
    J j;
    if (tg.kind == 'w') { Parser p(R.whatif[tg.name]); j = p.all(); }
    else if (tg.kind == 'p') { Parser p(R.program); j = p.all(); }
    else { Parser p(answer(tg)); j = p.all(); }
    std::vector<std::string> path = tg.path;
    if (path.empty() && tg.kind == 'q') path = {"answer"};  // a question's answer is its words
    return syn_pick(j, path);
  };
  for (auto& a : P.asks) {
    const J v = value(a.t);
    R.asks.push_back("{\"line\":" + std::to_string(a.line) + ",\"syn\":" + q(a.text) + "," + syn_target_json(a.t) + ",\"answer\":" + jstr(v) + "}");
  }
  for (auto& x : P.expects) {
    J want;
    syn_literal(x.want, want);
    const J got = value(x.t);
    const bool ok = syn_compare(got, x.cmp, want);
    (ok ? R.passed : R.failed)++;
    R.expects.push_back("{\"line\":" + std::to_string(x.line) + ",\"syn\":" + q(x.text) + ",\"pass\":" + (ok ? "true" : "false") + ",\"got\":" + jstr(got) + ",\"want\":" + jstr(want) + "}");
  }
  return R;
}

// The program checked under each strategy, each on a copy of the knowledge with no derived caches (they are each mode's own),
// compared with the first: the program's verdict, each bound, what-if, question and check. A line's results are short (a
// check's pass, a question's answer digest, a what-if's verdict, a bound's breaches); where a strategy differs from the first,
// its whole result is kept.
std::string syn_strategies_json(KB& kb, const SynProgram& P, const SynIn& in, const std::string& ref, const std::vector<std::string>& names) {
  struct Ran { std::string name; SynRun r; double ms; };
  std::vector<Ran> ran;
  std::vector<std::string> unavailable;
  for (auto& n : names) {
    const std::string why = syn_strategy(n);
    if (!why.empty()) {
      syn_strategy_end();
      unavailable.push_back("{\"name\":" + q(n) + ",\"why\":" + q(why) + (n == "webgpu" ? ",\"specs\":" + syn_gpu_specs() : std::string()) + "}");
      continue;
    }
    const auto t0 = std::chrono::steady_clock::now();
    KB k = kb;
    changed(k, true);
    SynRun r = syn_check_run(k, P, in, ref);
    syn_strategy_end();
    ran.push_back({n, std::move(r), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count()});
  }
  auto fnv = [](const std::string& s) { uint64_t h = 1469598103934665603ULL; for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; } char b[20]; snprintf(b, sizeof b, "%016llx", (unsigned long long)h); return std::string(b); };
  auto field = [](const std::string& j, const char* k) { Parser p(j); const J x = p.all(); return x.at(k); };
  bool all = true;
  std::vector<std::string> lines;
  // One line's results under each strategy: short, with the whole result of each one that differs from the first.
  auto line = [&](int no, const char* what, const std::string& name, const std::function<const std::string&(const SynRun&)>& get, const std::function<std::string(const std::string&)>& brief) {
    if (ran.empty()) return;
    const std::string& first = get(ran[0].r);
    bool agree = true;
    std::string res, differ;
    for (auto& x : ran) {
      const std::string& v = get(x.r);
      res += std::string(res.empty() ? "" : ",") + q(x.name) + ":" + brief(v);
      if (v != first) { agree = false; differ += std::string(differ.empty() ? "" : ",") + q(x.name) + ":" + v; }
    }
    all &= agree;
    lines.push_back("{\"line\":" + std::to_string(no) + ",\"what\":" + q(what) + (name.empty() ? "" : ",\"name\":" + q(name)) + ",\"agree\":" + (agree ? "true" : "false") +
                    ",\"results\":{" + res + "}" + (agree ? "" : ",\"differ\":{\"" + ran[0].name + "\":" + first + "," + differ + "}") + "}");
  };
  int program_line = 0, no = 0;
  for (size_t p = 0; p <= in.text.size() && !program_line; p++) {
    const size_t e = std::min(in.text.find('\n', p), in.text.size());
    no++;
    size_t a = p;
    while (a < e && isspace((unsigned char)in.text[a])) a++;
    if (in.text.compare(a, 8, "program ") == 0) program_line = no;
    p = e;
  }
  line(program_line, "program", P.name, [](const SynRun& r) -> const std::string& { return r.program; },
       [&](const std::string& v) { return std::string(field(v, "mergeable").d != 0 ? "\"mergeable\"" : "\"blocked\""); });
  size_t ri = 0;
  for (auto& s : P.stmts) {
    if (s.kind != "rule" && s.kind != "budget" && s.kind != "floor") continue;
    const size_t i = ri++;
    line(s.line, "bound", "", [i](const SynRun& r) -> const std::string& { return r.rules[i]; },
         [&](const std::string& v) { return q(num(field(v, "definite").d) + " definite, " + num(field(v, "possible").d) + " possible"); });
  }
  for (size_t i = 0; i < P.whatifs.size(); i++)
    line(P.whatifs[i].line, "whatif", P.whatifs[i].name, [i](const SynRun& r) -> const std::string& { return r.whatifs[i]; },
         [&](const std::string& v) { return std::string(field(v, "mergeable").d != 0 ? "\"mergeable\"" : "\"blocked\""); });
  for (size_t i = 0; i < P.asks.size(); i++)
    line(P.asks[i].line, "ask", "", [i](const SynRun& r) -> const std::string& { return r.asks[i]; }, [&](const std::string& v) { return q(fnv(v)); });
  for (size_t i = 0; i < P.expects.size(); i++)
    line(P.expects[i].line, "expect", "", [i](const SynRun& r) -> const std::string& { return r.expects[i]; },
         [&](const std::string& v) { return std::string(field(v, "pass").d != 0 ? "\"pass\"" : "\"fail\""); });
  std::vector<std::string> rj;
  for (auto& x : ran) rj.push_back("{\"name\":" + q(x.name) + ",\"ms\":" + num(std::round(x.ms * 100) / 100) + ",\"passed\":" + std::to_string(x.r.passed) + ",\"failed\":" + std::to_string(x.r.failed) + "}");
  const bool agree = all && ran.size() >= 2;
  return "{\"ran\":" + arr(rj) + ",\"unavailable\":" + arr(unavailable) + ",\"agree\":" + (agree ? "true" : "false") + ",\"compared\":" + std::to_string(lines.size()) +
         ",\"differ\":" + std::to_string(std::count_if(lines.begin(), lines.end(), [](const std::string& l) { return l.find("\"agree\":false") != std::string::npos; })) +
         ",\"lines\":" + arr(lines) + "}";
}

void syn_strategy_forget();  // src/qreason.cpp: the program's kernels' QPU tables, dropped with its library
// While a program's checks run, its library is the reasoner's (qr::active); put back after, its kernels' tables dropped.
struct SynUse {
  const qr::Library* was = qr::active;
  explicit SynUse(const qr::Library* L) { if (L) qr::active = L; }
  ~SynUse() { qr::active = was; syn_strategy_forget(); }
  SynUse(const SynUse&) = delete;
  SynUse& operator=(const SynUse&) = delete;
};
// The program's overrides, each with what it changes: a kernel's input patterns whose output is not src/reason.syn's.
std::string syn_overrides_json(const SynProgram& P, const qr::Library* L) {
  std::vector<std::string> o;
  for (auto& x : P.overrides) {
    std::string k;
    for (int i = 0; L && i < qr::NK; i++)
      if (x.kind == "kernel" && x.name == qr::kKernelNames[i] && L->t[i] && qr::builtin().t[i]) {
        size_t n = 0;
        for (size_t j = 0; j < L->tab[i].size(); j++) n += L->tab[i][j] != qr::builtin().tab[i][j];
        k = ",\"patterns\":" + std::to_string(n) + ",\"of\":" + std::to_string(L->tab[i].size());
      }
    o.push_back("{\"line\":" + std::to_string(x.line) + ",\"kind\":" + q(x.kind) + ",\"name\":" + q(x.name) + k + "}");
  }
  return arr(o);
}
// The relations the engine's passes read, counted on the knowledge under src/reason.syn's library (a) and the program's (b).
std::string syn_engine_json(const SynPasses* a, const SynPasses* b) {
  std::vector<std::string> o;
  for (const char* r : {"judged", "walkable", "supersession", "stale_from", "stale_dependency", "cycle"}) {
    auto n = [&](const SynPasses* p) { return p ? std::to_string(syn_rows(*p->db, r).size()) : std::string("null"); };
    o.push_back("{\"relation\":" + q(r) + ",\"reason_syn\":" + n(a) + ",\"program\":" + n(b) + "}");
  }
  return arr(o);
}
std::string syn_check_json(KB& kb, const std::string& arg) {
  Timer timer("syn.check");
  SynIn in;
  std::string err;
  if (!syn_in(arg, in, err)) return "{\"error\":" + q(err) + "}";
  const SynProgram P = syn_parse(in.text);
  const std::string ref = syn_ref(in, P);
  std::vector<SynIssue> issues = P.issues;
  const std::shared_ptr<const qr::Library> own = syn_validate(P, issues);
  for (auto& w : P.whatifs)
    for (auto& e : w.edits) if (!in.sources.count(e.ref)) issues.push_back({e.line, 0, 0, "edit " + e.ref + ": its text was not given (the store keeps no text: pass it in sources)"});
  if (!issues.empty()) return "{" + syn_compiled(P, ref, issues, false) + ",\"checked\":false,\"summary\":" + q(std::to_string(issues.size()) + " problem(s): nothing was checked.") + "}";
  // strategies: true (classical, qpu and webgpu) or the names of those to run, besides the check itself.
  std::vector<std::string> strategies;
  if (trim(arg).rfind('{', 0) == 0) {
    Parser p(arg);
    const J j = p.all();
    const J& s = j.at("strategies");
    if (s.t == 'b' && s.d != 0) strategies = {"classical", "qpu", "webgpu"};
    if (s.t == 'a') for (auto& x : s.a) if (x.t == 's') strategies.push_back(x.s);
  }

  // use reason: the program's library in place, on a copy of the knowledge with no derived caches (the session's are left as
  // they are); the engine's relations counted under each library.
  std::string use;
  const SynPasses* before = own ? syn_passes(kb) : nullptr;
  SynUse in_place(own.get());
  std::unique_ptr<KB> copy;
  if (own) {
    copy = std::make_unique<KB>(kb);
    changed(*copy, true);
    use = ",\"library\":{\"overrides\":" + syn_overrides_json(P, own.get()) +
          ",\"engine\":" + syn_engine_json(before, syn_passes(*copy)) + ",\"ms\":" + num(std::round(own->ms * 100) / 100) + "}";
  }
  KB& on = copy ? *copy : kb;
  const SynRun R = syn_check_run(on, P, in, ref);
  for (auto& x : R.issues) issues.push_back(x);
  const bool ok = issues.empty() && R.failed == 0;
  int blocked = 0;
  for (auto& [n, r] : R.whatif) blocked += r.find("\"mergeable\":false") != std::string::npos;
  const std::string summary = std::string(R.introduced == 0 ? "Mergeable" : "Blocked: introduces " + std::to_string(R.introduced)) +
                              "; " + std::to_string(R.rules.size()) + " bound(s), " + std::to_string(R.definite) + " definite breach(es), " + std::to_string(R.possible) +
                              " possible; " + std::to_string(P.whatifs.size()) + " what-if(s), " + std::to_string(blocked) + " blocked; " + std::to_string(P.asks.size()) +
                              " question(s); expects " + std::to_string(R.passed) + " passed, " + std::to_string(R.failed) + " failed" +
                              (own ? "; src/reason.syn with " + std::to_string(P.overrides.size()) + " override(s)" : "") +
                              (issues.empty() ? "" : "; " + std::to_string(issues.size()) + " problem(s)") + ".";
  return "{" + syn_compiled(P, ref, issues, ok) + ",\"checked\":true,\"program\":" + R.program + ",\"rules\":" + arr(R.rules) + ",\"results\":{\"whatifs\":" + arr(R.whatifs) +
         ",\"asks\":" + arr(R.asks) + ",\"expects\":" + arr(R.expects) + "},\"passed\":" + std::to_string(R.passed) + ",\"failed\":" + std::to_string(R.failed) +
         ",\"summary\":" + q(summary) + use + (strategies.empty() ? "" : ",\"strategies\":" + syn_strategies_json(on, P, in, ref, strategies)) + "}";
}


// ---- relations and rules (step 9): a program's rules run on a knowledge
// The knowledge a program's rules and questions see: a copy of the session's, with the program's own statements added a day
// after its latest version, in the program's workspace (as syn.check reads it).
KB syn_knowledge(KB& kb, const SynProgram& P, const SynIn& in, const std::string& ref) {
  long t = 0;
  for (auto& kv : kb.vers) for (auto& ver : kv.second) t = std::max(t, ver.time);
  KB base = kb;
  base.active_ws = P.workspace.empty() ? "main" : P.workspace;
  if (P.stmts.empty()) return base;
  const std::string raw = analyzed_for(base, in.text, ref);
  Parser p(raw);
  const J rec = p.all();
  if (p.ok && rec.t == 'o') add_record(base, rec, "syn", t + 86400);
  return base;
}
// syn.query: {"text": SOURCE[, "rel": NAME][, "limit": N]} -> the program's rules run on the knowledge (with its statements):
// each relation and its count, the strata, the rounds and tuples derived; with rel, that relation's tuples (sorted, at most
// limit, 1000 by default).
std::string syn_query_json(KB& kb, const std::string& arg) {
  Timer timer("syn.query");
  SynIn in;
  std::string err;
  if (!syn_in(arg, in, err)) return "{\"error\":" + q(err) + "}";
  Parser ap(arg);
  const J a = ap.all();
  const std::string rel = a.at("rel").t == 's' ? a.at("rel").s : "";
  const size_t limit = a.at("limit").t == 'd' && a.at("limit").d >= 0 ? (size_t)a.at("limit").d : 1000;
  const SynProgram P = syn_parse(in.text);
  const std::string ref = syn_ref(in, P);
  std::vector<SynIssue> issues = P.issues;
  syn_validate(P, issues);
  if (!issues.empty()) return "{" + syn_compiled(P, ref, issues, false) + ",\"ran\":false,\"summary\":" + q(std::to_string(issues.size()) + " problem(s): nothing was run.") + "}";
  if (!P.code || P.code->rels.empty()) return "{\"error\":\"the source declares no relation: rel NAME(FIELD: TYPE, ...) and derive NAME(...) when ...\"}";
  const code::Module& M = *P.code;
  const int ri = rel.empty() ? -1 : M.find_rel(rel);
  if (!rel.empty() && ri < 0) return "{\"error\":" + q("no relation " + rel + " in the source") + "}";
  const auto t0 = std::chrono::steady_clock::now();
  KB base = syn_knowledge(kb, P, in, ref);
  code::Db db(M);
  syn_fill(db, base, nullptr, ri < 0 || !M.rels[(size_t)ri].input);  // every field of an input whose rows are asked for
  const auto t1 = std::chrono::steady_clock::now();
  const bool ran = db.run();
  const auto t2 = std::chrono::steady_clock::now();
  if (!ran) return "{\"error\":" + q(db.err) + "}";
  auto ms = [](std::chrono::steady_clock::time_point x, std::chrono::steady_clock::time_point y) { return num(std::chrono::duration<double, std::milli>(y - x).count()); };
  std::vector<std::string> rl;
  for (size_t r = 0; r < M.rels.size(); r++) rl.push_back("{\"name\":" + q(M.rels[r].name) + ",\"input\":" + (M.rels[r].input ? "true" : "false") + ",\"count\":" + std::to_string(db.t[r].rows.size()) + "}");
  std::string rows;
  if (ri >= 0) {
    std::vector<std::string> all = db.rows_json(ri);
    const bool cut = all.size() > limit;
    if (cut) all.resize(limit);
    rows = ",\"rel\":" + q(rel) + ",\"fields\":" + strs(M.rels[(size_t)ri].fields) + ",\"count\":" + std::to_string(db.t[(size_t)ri].rows.size()) + ",\"rows\":" + arr(all) +
           ",\"truncated\":" + (cut ? "true" : "false");
  }
  return "{\"ref\":" + q(ref) + ",\"ran\":true,\"relations\":" + arr(rl) + ",\"rules\":" + std::to_string(M.rules.size()) + ",\"strata\":" + std::to_string(M.strata.size()) +
         ",\"rounds\":" + std::to_string(db.rounds) + ",\"derived\":" + std::to_string(db.derived) + ",\"fill_ms\":" + ms(t0, t1) + ",\"run_ms\":" + ms(t1, t2) + rows + "}";
}

// ---------------------------------------------------------------- typed terms and structural identity (step 5)
// A statement typed by its structure: a predicate and its arguments.
//   a figure      value, decide, max, below, min, above or budget: its attribute (the analyzer's `about`) and statistic
//                 (p99), the entity it is about, its value in base units and its comparator, its scope
//   a relation    its predicate and its two entities (the relation the statement states)
// The entity schema is the entities' types; the predicate schema is each attribute's base units.
// Its keys are made of these parts, not of its words:
//   id     every part: two statements with one id say the same thing, however they are worded
//   slot   what it states a figure of (bound class, attribute, statistic, entity, scope), or a relation's predicate and ends:
//          two assertions in one slot with different values disagree, whatever their wording
//   about  its entities, sorted
// A part is hashed 8 bytes at a time and a key mixes its parts' hashes, all with 64-bit multiplies (wasm has no fast 128-bit
// one); a key is written 48 bits wide (12 hex digits), the width the knowledge compares hashes at.
// A statement read with its text has a tier: exact (its text is the canonical sentence of its term: the rule builder's and
// .syn's wording, so its wording token, skeleton and about-words follow from the term), typed (its term says every word it
// is about), partial (a term, and words it does not say: `rest`) or prose (no term). Read without its text: unknown.
namespace term {
uint64_t mix(uint64_t x) { x ^= x >> 30; x *= 0xbf58476d1ce4e5b9ULL; x ^= x >> 27; x *= 0x94d049bb133111ebULL; return x ^ (x >> 31); }
uint64_t in(uint64_t h, uint64_t v) { return mix(h ^ (v * 0x9e3779b97f4a7c15ULL)); }
constexpr uint64_t kSeed = 0x243f6a8885a308d3ULL;  // the vocabulary's version 1
uint64_t part(const std::string& s) {
  uint64_t h = kSeed;
  size_t i = 0;
  for (; i + 8 <= s.size(); i += 8) {
    uint64_t w = 0;
    for (int k = 7; k >= 0; k--) w = w << 8 | (unsigned char)s[i + (size_t)k];
    h = in(h, w);
  }
  uint64_t w = 0;
  for (size_t k = s.size(); k > i; k--) w = w << 8 | (unsigned char)s[k - 1];
  return in(in(h, w), s.size());
}
uint64_t key(std::initializer_list<const std::string*> parts, const std::vector<std::string>& more = {}) {
  uint64_t h = kSeed;
  for (const std::string* p : parts) h = in(h, part(*p));
  for (auto& p : more) h = in(h, part(p));
  return h;
}
std::string hex48(uint64_t h) { char b[20]; snprintf(b, sizeof b, "%012llx", (unsigned long long)(h >> 16)); return b; }
std::string exact_num(double d) { char b[40]; snprintf(b, sizeof b, "%.17g", d); return b; }

struct Term {
  bool rel = false;
  std::string kind, attr, stat, metric, value, unit, cmp, neg, modality, scope, headroom;
  std::vector<std::string> args;
  const Qty* q = nullptr;  // a figure's quantity
  uint64_t id = 0, slot = 0, about = 0;
};
const char* bound_class(const std::string& kind) {
  return kind == "max" || kind == "below" || kind == "budget" ? "cap" : kind == "min" || kind == "above" || kind == "floor" ? "floor" : "value";
}
std::string scope_of(const Scope& s) {
  std::string o;
  const std::pair<const char*, const std::string*> dims[] = {{"time", &s.time}, {"region", &s.region}, {"env", &s.env}, {"population", &s.pop}, {"condition", &s.cond},
                                                             {"client", &s.client}, {"phase", &s.phase}, {"regime", &s.regime}, {"bottleneck", &s.bottleneck}};
  for (auto& [k, v] : dims) if (!v->empty()) o += (o.empty() ? "" : ";") + std::string(k) + "=" + *v;
  return o;
}
void keys(Term& t) {
  t.id = key({&t.kind, &t.attr, &t.stat, &t.value, &t.unit, &t.cmp, &t.scope, &t.neg, &t.modality, &t.headroom}, t.args);
  std::vector<std::string> sorted = t.args;
  std::sort(sorted.begin(), sorted.end());
  const std::string cls = t.rel ? "rel" : bound_class(t.kind);
  t.slot = t.rel ? key({&cls, &t.kind}, t.args) : key({&cls, &t.attr, &t.stat, &t.scope}, std::vector<std::string>(t.args.begin(), t.args.begin() + 1));
  t.about = key({}, sorted);
}
// The relations a statement states, by the statement's id and source (a relation's id is its statement's).
using EdgesOf = std::unordered_map<std::string, std::vector<const Edge*>>;
EdgesOf edges_of(const KB& kb) {
  EdgesOf m;
  for (auto& e : kb.edges) if (e.current) m[e.source + "\x1f" + e.id].push_back(&e);
  return m;
}
// Its term, when it has one (false: prose). `many`: it states more than one relation or figure.
bool term_of(const Fact& f, const EdgesOf& eo, Term& t, bool& many) {
  many = false;
  auto it = eo.find(f.source + "\x1f" + f.id);
  t.modality = f.modality;
  t.neg = f.negation;
  t.scope = scope_of(f.scope);
  if (it != eo.end() && !it->second.empty()) {
    const Edge& e = *it->second[0];
    many = it->second.size() > 1;
    t.rel = true;
    t.kind = e.pred;
    t.neg = e.negation;
    t.args = {e.subj, e.obj};
    keys(t);
    return true;
  }
  const Qty* q = nullptr;
  for (auto& x : f.qty) {
    if (x.about.empty() || (f.budget && x.about == "headroom" && f.budget->metric != "headroom")) continue;  // a budget's headroom is its own part
    if (q) many = true; else q = &x;
  }
  if (!q || f.ents.empty()) return false;
  t.q = q;
  t.attr = q->about;
  t.stat = q->stat;
  t.value = exact_num(q->base);
  t.unit = q->base_unit;
  t.cmp = q->cmp;
  if (f.budget) { t.kind = f.budget->kind == "floor" ? "floor" : "budget"; if (f.budget->margin >= 0) t.headroom = num(f.budget->margin); }
  else if (f.modality == "rule") t.kind = q->cmp == "<" ? "below" : q->cmp == ">=" ? "min" : q->cmp == ">" ? "above" : "max";
  else if (f.modality == "decided") t.kind = "decide";
  else t.kind = "value";
  t.args = {f.ents[0]};
  keys(t);
  return true;
}
// The canonical sentence test: is the text the term's sentence, as the rule builder and .syn word it? Then `metric` is the
// metric as the sentence words it.
bool exact_text(const Fact& f, const Edge* e, Term& t) {
  const std::string& x = f.text;
  const Scope& s = f.scope;
  if (!s.time.empty() || !s.pop.empty() || !s.cond.empty() || !s.regime.empty() || !s.bottleneck.empty()) return false;
  if (e) {
    const SynRel* r = syn_rel(e->pred);
    return r && x == e->subj + " " + (e->neg() ? r->denied : r->verb) + " " + e->obj + scope_words(s.region, s.env, s.phase, s.client) + ".";
  }
  const Qty* q = t.q;
  if (!q) return false;
  const std::string Q = q->text, sc = scope_words(s.region, s.env, s.phase, s.client), E = f.ents[0];
  auto ends = [&](const std::string& tail) { return x.size() > tail.size() && x.compare(x.size() - tail.size(), tail.size(), tail) == 0; };
  auto subject = [&](const std::string& subj) {  // "Latency" -> latency, "The p99 TTFT" -> p99 TTFT
    std::vector<std::string> cands;
    if (subj.rfind("The ", 0) == 0) cands.push_back(subj.substr(4));
    if (!subj.empty()) { std::string m = subj; m[0] = (char)tolower((unsigned char)m[0]); cands.push_back(m); }
    for (auto& m : cands) if (!m.empty() && metric_subject(m) == subj) { t.metric = m; return true; }
    return false;
  };
  const char* verb = t.kind == "value" ? " is " : t.kind == "max" ? " must not exceed " : t.kind == "min" ? " must be at least " : t.kind == "below" ? " must stay below "
                   : t.kind == "above" ? " must stay above " : nullptr;
  if (verb) {
    const std::string tail = " of " + E + verb + Q + sc + ".";
    if (ends(tail) && subject(x.substr(0, x.size() - tail.size()))) return true;
    return t.kind != "value" && x == E + verb + Q + sc + ".";
  }
  auto between = [&](const std::string& pre, const std::string& post) {
    if (x.rfind(pre, 0) != 0 || !ends(post) || x.size() <= pre.size() + post.size()) return false;
    t.metric = x.substr(pre.size(), x.size() - pre.size() - post.size());
    return true;
  };
  if (t.kind == "decide") return between("We decided to set the ", " of " + E + " to " + Q + sc + ".");
  if (t.kind == "budget") return between("The ", " budget for " + E + " is " + Q + (t.headroom.empty() ? "" : " with " + t.headroom + "% headroom") + sc + ".");
  if (t.kind == "floor") return between("The minimum ", " for " + E + " is " + Q + sc + ".");
  return false;
}
// The words it is about that its term does not say (its entities' names, its figure, attribute, metric, scope and relation
// say theirs); empty: typed.
std::vector<std::string> rest_of(const Fact& f, const Term& t) {
  std::set<std::string> said;
  auto say = [&](const std::string& s) { for (auto& w : words(s)) said.insert(abbr(w)); };
  for (auto& q : f.qty) { say(q.text); say(q.about); say(q.stat); }
  say(t.metric); say(t.scope); say(t.kind);
  if (t.rel) { const SynRel* r = syn_rel(t.kind); if (r) { say(r->verb); say(r->denied); } }
  for (const char* w : {"we", "decided", "set", "budget", "minimum", "headroom", "clients", "during"}) said.insert(w);
  // A figure's metric as worded: the words just before its attribute.
  const std::vector<std::string> ws = words(f.text);
  for (size_t i = 0; i < ws.size(); i++)
    if (!t.attr.empty() && ws[i] == t.attr) for (size_t k = i; k > 0 && k + 2 >= i && about_word(ws[k - 1]); k--) said.insert(abbr(ws[k - 1]));
  std::vector<std::string> out;
  for (auto& w : about_words(f)) if (!said.count(w)) out.push_back(w);
  return out;
}
const char* tier_of(const Fact& f, const EdgesOf& eo, Term& t, std::vector<std::string>& rest) {
  bool many = false;
  if (!term_of(f, eo, t, many)) return f.feat ? "unknown" : "prose";
  if (f.feat) return "unknown";  // read without its text
  auto it = eo.find(f.source + "\x1f" + f.id);
  if (!many && exact_text(f, t.rel ? it->second[0] : nullptr, t)) return "exact";
  rest = rest_of(f, t);
  return rest.empty() && !many ? "typed" : "partial";
}
std::string term_json(const Term& t) {
  std::string o = "{\"predicate\":" + q(t.kind) + ",\"args\":" + strs(t.args);
  if (!t.rel) o += ",\"attribute\":" + q(t.attr) + ",\"stat\":" + q(t.stat) + ",\"value\":" + t.value + ",\"unit\":" + q(t.unit) + ",\"comparator\":" + q(t.cmp);
  if (!t.metric.empty()) o += ",\"metric\":" + q(t.metric);
  return o + ",\"scope\":" + q(t.scope) + ",\"negation\":" + q(t.neg) + ",\"modality\":" + q(t.modality) + ",\"keys\":{\"id\":" + q(hex48(t.id)) +
         ",\"slot\":" + q(hex48(t.slot)) + ",\"about\":" + q(hex48(t.about)) + "}}";
}
struct Tally { long statements = 0, exact = 0, typed = 0, partial = 0, prose = 0, unknown = 0; };
void count(Tally& c, const std::string& tier) {
  c.statements++;
  (tier == "exact" ? c.exact : tier == "typed" ? c.typed : tier == "partial" ? c.partial : tier == "prose" ? c.prose : c.unknown)++;
}
std::string tally_json(const Tally& c) {
  return "{\"statements\":" + std::to_string(c.statements) + ",\"exact\":" + std::to_string(c.exact) + ",\"typed\":" + std::to_string(c.typed) +
         ",\"partial\":" + std::to_string(c.partial) + ",\"prose\":" + std::to_string(c.prose) + ",\"unknown\":" + std::to_string(c.unknown) + "}";
}
}  // namespace term

// syn.terms {text, ref} (or the text): each statement of the text's analysis typed by its structure, with its tier and keys.
std::string syn_terms_json(const std::string& arg) {
  Timer timer("syn.terms");
  SynIn in;
  std::string err;
  if (!syn_in(arg, in, err)) return "{\"error\":" + q(err) + "}";
  const std::string ref = in.ref.empty() ? "terms" : in.ref;
  KB k;
  const std::string raw = analyze_impl(in.text, ref);
  Parser p(raw);
  const J rec = p.all();
  if (!p.ok || rec.t != 'o') return "{\"error\":\"the text was not analyzed\"}";
  add_record(k, rec, "terms", 0);
  const term::EdgesOf eo = term::edges_of(k);
  term::Tally c;
  std::vector<std::string> out;
  for (auto& f : k.facts) {
    if (!f.current) continue;
    term::Term t;
    std::vector<std::string> rest;
    const std::string tier = term::tier_of(f, eo, t, rest);
    term::count(c, tier);
    out.push_back("{\"line\":" + num(f.prov.line) + ",\"text\":" + q(f.text) + ",\"tier\":" + q(tier) + (t.kind.empty() ? "" : ",\"term\":" + term::term_json(t)) +
                  ",\"rest\":" + strs(rest) + "}");
  }
  return "{\"ref\":" + q(ref) + ",\"statements\":" + arr(out) + ",\"summary\":" + term::tally_json(c) + "}";
}

// syn.schema: the knowledge's statements typed by their structure (in the active workspace): the entity schema (entities by
// type), the predicate schema (each attribute's base units: more than one is a unit clash), the tiers, and the slots whose
// assertions disagree: figures of one attribute of one entity in one scope with different values, wherever their wording
// differs. Each says whether the conflict scan (which meets statements by their wording) finds it.
std::string syn_schema_json(KB& kb) {
  Timer timer("syn.schema");
  const term::EdgesOf eo = term::edges_of(kb);
  term::Tally c;
  std::map<std::string, std::pair<std::string, long>> ents;  // name -> type, statements
  std::map<std::string, std::map<std::string, long>> attrs;  // attribute (stat) -> base unit -> statements
  std::map<uint64_t, std::vector<std::pair<const Fact*, term::Term>>> slots;
  for (auto& f : kb.facts) {
    if (!f.current || !in_ws(kb, f.ctx)) continue;
    term::Term t;
    std::vector<std::string> rest;
    term::count(c, term::tier_of(f, eo, t, rest));
    for (auto& e : f.ents) { auto ty = kb.types.find(e); auto& x = ents[e]; x.first = ty == kb.types.end() ? "" : ty->second; x.second++; }
    if (t.kind.empty() || t.rel) continue;
    attrs[t.attr + (t.stat.empty() ? "" : " (" + t.stat + ")")][t.unit]++;
    if ((t.kind == "value" || t.kind == "decide") && t.cmp == "=" && (f.modality == "observed" || f.modality == "decided") && t.neg.empty())
      slots[t.slot].push_back({&f, t});
  }
  // What the conflict scan pairs: its conflicts' and updates' statements.
  std::set<std::pair<const Fact*, const Fact*>> met;
  const Scan& sc = scan(kb);
  auto meet = [&](const Fact* a, const Fact* b) { if (a && b) { met.insert({a, b}); met.insert({b, a}); } };
  for (auto& x : sc.conflicts) meet(x.a, x.b);
  for (auto& o : sc.overrides) meet(o.older, o.newer);
  std::vector<std::string> dis;
  long pairs = 0, found = 0;
  for (auto& [slot, v] : slots) {
    std::set<std::string> values;
    for (auto& [f, t] : v) values.insert(t.value + " " + t.unit);
    if (values.size() < 2) continue;
    std::vector<std::string> st;
    long p = 0, fnd = 0;
    for (size_t i = 0; i < v.size(); i++) {
      st.push_back("{\"value\":" + v[i].second.value + ",\"unit\":" + q(v[i].second.unit) + ",\"statement\":" + side(v[i].first) + "}");
      for (size_t j = i + 1; j < v.size(); j++)
        if (v[i].second.value != v[j].second.value || v[i].second.unit != v[j].second.unit) { p++; fnd += met.count({v[i].first, v[j].first}) > 0; }
    }
    pairs += p; found += fnd;
    const term::Term& t = v[0].second;
    dis.push_back("{\"slot\":" + q(term::hex48(slot)) + ",\"attribute\":" + q(t.attr) + ",\"stat\":" + q(t.stat) + ",\"entity\":" + q(t.args[0]) + ",\"scope\":" + q(t.scope) +
                  ",\"pairs\":" + std::to_string(p) + ",\"found\":" + std::to_string(fnd) + ",\"statements\":" + arr(st) + "}");
  }
  std::vector<std::string> ej, aj;
  for (auto& [n, x] : ents) ej.push_back("{\"name\":" + q(n) + ",\"type\":" + q(x.first) + ",\"statements\":" + std::to_string(x.second) + "}");
  for (auto& [a, u] : attrs) {
    std::vector<std::string> uj;
    long n = 0;
    for (auto& [unit, k] : u) { uj.push_back("{\"unit\":" + q(unit) + ",\"statements\":" + std::to_string(k) + "}"); n += k; }
    aj.push_back("{\"attribute\":" + q(a) + ",\"units\":" + arr(uj) + ",\"statements\":" + std::to_string(n) + ",\"clash\":" + (u.size() > 1 ? "true" : "false") + "}");
  }
  return "{\"workspace\":" + q(kb.active_ws) + ",\"tiers\":" + term::tally_json(c) + ",\"entities\":" + arr(ej) + ",\"attributes\":" + arr(aj) +
         ",\"disagreements\":" + arr(dis) + ",\"pairs\":" + std::to_string(pairs) + ",\"found_by_wording\":" + std::to_string(found) +
         ",\"found_by_structure_only\":" + std::to_string(pairs - found) + "}";
}

// ---------------------------------------------------------------- the analyzer emits .syn (step 6)
// syn.emit {text, ref} (or the text): a text's statements as a .syn program, in the text's order. A statement whose term
// fits a line (exact or typed, a figure or a relation, a scope of region, env, phase and client) is written as that line:
// claim, decide, rule, budget, floor or claim PRED(A, B), its entities declared once by ID with their types. Any other is
// written as a text line, its words as they are. A question is an ask. Each line ends with the line of the text it states.
// The program is then read back as .syn and each line checked: a typed line must state a statement with the same term id
// (so the same slot and about), a text line the same words; both the same confidence. A line that does not is written
// again in the next form (a typed line as text, then any line with its confidence), at most three readings.
namespace emit {
// The shortest decimal that reads back as d.
std::string shortest(double d) {
  char b[40];
  for (int p = 1; p <= 17; p++) {
    snprintf(b, sizeof b, "%.*g", p, d);
    if (strtod(b, nullptr) == d) break;
  }
  std::string s = b;
  if (s.find('e') != std::string::npos) {  // .syn numbers are plain digits
    snprintf(b, sizeof b, "%.17f", d);
    s = b;
    while (s.size() > 1 && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
  }
  return s;
}
// An entity's ID: its name's letters and digits joined by underscores, unique, never a keyword.
std::string entity_id(const std::string& name, std::set<std::string>& used) {
  std::string id;
  for (unsigned char c : name) {
    if (isalnum(c) || c >= 0x80) id += (char)(c >= 0x80 ? c : tolower(c));
    else if (!id.empty() && id.back() != '_') id += '_';
  }
  while (!id.empty() && id.back() == '_') id.pop_back();
  if (id.empty() || isdigit((unsigned char)id[0])) id = "e_" + id;
  static const char* const reserved_words[] = {"not", "where", "headroom", "conf"};
  auto reserved_has = [](const std::string& w) { for (const char* r : reserved_words) if (w == r) return true; return false; };
  std::string out = id;
  for (int k = 2; reserved_has(out) || used.count(out); k++) out = id + "_" + std::to_string(k);
  used.insert(out);
  return out;
}
struct Stmt {
  const Fact* f = nullptr;
  std::string tier, ask;  // ask: a question's words
  term::Term t;
  int line = 0;
  double offset = 0;
  int form = 0;  // 0 typed, 1 text, 2 text with its confidence
  int at = 0;    // its line in the program
  std::string note;  // a comment in place of a statement (one whose words the program does not have)
};
// Its typed line, or "" when its term does not fit one. ents: entity name -> ID.
std::string typed(const Stmt& s, const std::map<std::string, std::string>& ents) {
  const Fact& f = *s.f;
  const term::Term& t = s.t;
  if (t.kind.empty() || (s.tier != "exact" && s.tier != "typed")) return "";
  auto ent = [&](const std::string& n) { auto it = ents.find(n); return it == ents.end() ? syn_quote(n) : it->second; };
  const Scope& sc = f.scope;
  if (!sc.time.empty() || !sc.pop.empty() || !sc.cond.empty() || !sc.regime.empty() || !sc.bottleneck.empty()) return "";  // no where key for these
  std::string o;
  if (t.rel) {
    if (!syn_rel(t.kind) || t.args.size() != 2) return "";
    o = std::string("claim ") + (t.neg.empty() ? "" : "not ") + t.kind + "(" + ent(t.args[0]) + ", " + ent(t.args[1]) + ")";
  } else {
    if (!t.q || t.args.empty()) return "";
    const std::string metric = !t.metric.empty() ? t.metric : t.stat.empty() ? t.attr : t.stat + " " + t.attr;
    if (metric.empty()) return "";
    // Its quantity as the text wrote it when that is a .syn quantity (a number, then a % or unit words), else its value and unit.
    std::string qty = syn_qty(shortest(t.q->value), t.q->unit);
    {
      std::vector<SynTok> tk;
      std::string e;
      size_t end = 0;
      const std::string& w = t.q->text;
      bool plain = syn_lex(w, 0, w.size(), tk, e, end) && end == w.size() && !tk.empty() && tk[0].k == 'n';
      for (size_t i = 1; plain && i < tk.size(); i++) plain = tk[i].k == 'w' ? !synparse::keyword(tk[i].s) : (tk[i].k == 'p' && tk[i].s == "%" && i + 1 == tk.size() && i == 1);
      if (plain) qty = w;
    }
    const std::string m = syn_metric(metric) + "(" + ent(t.args[0]) + ")";
    if (t.kind == "value") o = "claim " + m + " = " + qty;
    else if (t.kind == "decide") o = "decide " + m + " = " + qty;
    else if (t.kind == "budget") o = "budget " + m + " <= " + qty + (t.headroom.empty() ? "" : " headroom " + t.headroom + "%");
    else if (t.kind == "floor") o = "floor " + m + " >= " + qty;
    else o = "rule " + m + " " + (t.kind == "min" ? ">=" : t.kind == "below" ? "<" : t.kind == "above" ? ">" : "<=") + " " + qty;
  }
  std::string w;
  for (auto [k, v] : {std::pair<const char*, const std::string*>{"region", &sc.region}, {"env", &sc.env}, {"phase", &sc.phase}, {"client", &sc.client}})
    if (!v->empty()) w += std::string(w.empty() ? " where " : ", ") + k + " = " + syn_word(*v);
  return o + w;
}
// The program's name for a ref: its last part without its extension.
std::string program_name(const std::string& ref) {
  std::string name = ref.substr(ref.find_last_of('/') == std::string::npos ? 0 : ref.find_last_of('/') + 1);
  if (name.find('.') != std::string::npos && name.find('.') > 0) name = name.substr(0, name.rfind('.'));
  return name.empty() ? "text" : name;
}
struct Written { std::string text; int passes = 0, typed = 0, prose = 0, asks = 0, notes = 0, verified = 0; };
// A program of statements (st, in their text's order, out of KB k): a typed line where a statement's term fits one, a text
// line where none does, a question's ask line, and a note's comment. Read back as syn_ref: a typed line must give the same
// term and confidence (and, with exact_only, the same text), a text line the same text and confidence; a line that does not
// is written as text, then with its confidence, at most 3 readings. header: what its first comment says it is.
Written write(const std::string& header, const std::string& name, const std::string& applies, const KB& k, std::vector<Stmt>& st, const std::string& syn_ref,
              bool exact_only = false) {
  Written w;
  std::string& text = w.text;
  int &passes = w.passes, &typed = w.typed, &prose = w.prose, &asks = w.asks, &notes = w.notes, &verified = w.verified;
  for (; passes < 3; passes++) {
    // The entities the typed lines name, declared by ID.
    std::map<std::string, std::string> ents;
    std::set<std::string> used;
    std::vector<std::string> lines;
    for (auto& s : st)
      if (s.f && s.form == 0 && !s.t.kind.empty())
        for (auto& a : s.t.args) if (!ents.count(a)) ents[a] = "";
    for (auto& [n, id] : ents) id = emit::entity_id(n, used);
    typed = prose = asks = notes = 0;
    std::string body;
    std::vector<std::string> decl;
    std::vector<std::pair<std::string, int>> out;  // a line and the text's line it states
    for (auto& s : st) {
      std::string l;
      if (!s.note.empty()) { l = "# " + s.note; notes++; }
      else if (!s.f) { l = "ask " + syn_quote(s.ask); asks++; }
      else {
        if (s.form == 0) l = emit::typed(s, ents);
        if (l.empty() && s.form == 0) s.form = 1;
        if (s.form >= 1) l = "text " + syn_quote(s.f->text);
        const bool conf = s.form == 2 || (s.form == 0 && std::fabs(s.f->conf - 0.9) > 1e-9);
        if (conf) l += " conf " + emit::shortest(s.f->conf);
        (s.form == 0 ? typed : prose)++;
      }
      out.push_back({l, s.line});
    }
    std::set<std::string> named;
    for (auto& s : st) if (s.f && s.form == 0) for (auto& a : s.t.args) named.insert(a);
    for (auto& [n, id] : ents)
      if (named.count(n)) {
        auto ty = k.types.find(n);
        decl.push_back("entity " + id + (ty == k.types.end() || ty->second.empty() ? "" : " : " + syn_word(ty->second)) + " " + syn_quote(n));
      }
    text = "# " + header + ": " + std::to_string(typed) + " typed line(s), " + std::to_string(prose) + " text line(s), " + std::to_string(asks) + " question(s)" +
           (notes ? ", " + std::to_string(notes) + " statement(s) without words" : std::string()) + "\n";
    text += "program " + syn_word(name) + "\n";
    int no = 2;
    if (!applies.empty() && applies.find_first_of("#\"\\\n") == std::string::npos) { text += "date " + applies + "\n"; no++; }
    for (auto& d : decl) { text += d + "\n"; no++; }
    if (!decl.empty()) { text += "\n"; no++; }
    for (size_t i = 0; i < out.size(); i++) {
      no++;
      st[i].at = no;
      text += out[i].first + (st[i].note.empty() ? "  # line " + std::to_string(out[i].second) : std::string()) + "\n";
    }
    // Read back: each line's statement against the one it states.
    const std::string back = analyze_impl(text, syn_ref);
    Parser bp(back);
    const J brec = bp.all();
    KB bk;
    if (bp.ok && brec.t == 'o') add_record(bk, brec, "emit", 0);
    const term::EdgesOf beo = term::edges_of(bk);
    std::map<int, std::vector<const Fact*>> at;
    for (auto& f : bk.facts) if (f.current) at[(int)f.prov.line].push_back(&f);
    verified = 0;
    bool again = false;
    for (auto& s : st) {
      if (!s.note.empty()) continue;
      if (!s.f) { verified++; continue; }
      bool ok = false;
      auto it = at.find(s.at);
      if (it != at.end() && it->second.size() == 1) {
        const Fact& g = *it->second[0];
        const bool conf = std::fabs(g.conf - s.f->conf) < 1e-9;
        if (s.form == 0) {
          term::Term t;
          std::vector<std::string> rest;
          term::tier_of(g, beo, t, rest);
          ok = conf && !t.kind.empty() && t.id == s.t.id;
          ok = ok && (!exact_only || g.text == s.f->text);
        } else ok = conf && g.text == s.f->text;
      }
      if (ok) verified++;
      else if (s.form < 2) { s.form = s.form == 0 ? 1 : 2; again = true; }
    }
    if (!again) { passes++; break; }
  }
  return w;
}
}  // namespace emit

std::string syn_emit_json(const std::string& arg) {
  Timer timer("syn.emit");
  SynIn in;
  std::string err;
  if (!syn_in(arg, in, err)) return "{\"error\":" + q(err) + "}";
  const std::string ref = in.ref.empty() ? "text" : in.ref;
  const std::string raw = analyze_impl(in.text, ref);
  Parser p(raw);
  const J rec = p.all();
  if (!p.ok || rec.t != 'o') return "{\"error\":\"the text was not analyzed\"}";
  KB k;
  add_record(k, rec, "emit", 0);
  const term::EdgesOf eo = term::edges_of(k);
  std::vector<emit::Stmt> st;
  for (auto& f : k.facts) {
    if (!f.current) continue;
    emit::Stmt s;
    s.f = &f;
    std::vector<std::string> rest;
    s.tier = term::tier_of(f, eo, s.t, rest);
    s.line = (int)f.prov.line;
    s.offset = f.prov.offset;
    st.push_back(s);
  }
  for (const J& x : rec.at("questions").a) {
    emit::Stmt s;
    s.ask = x.at("question").s;
    s.line = (int)x.at("provenance").at("line").d;
    s.offset = x.at("provenance").at("offset").d;
    st.push_back(s);
  }
  std::stable_sort(st.begin(), st.end(), [](const emit::Stmt& a, const emit::Stmt& b) { return a.line != b.line ? a.line < b.line : a.offset < b.offset; });
  const std::string syn_ref = (ref.size() > 4 && ref.compare(ref.size() - 4, 4, ".syn") == 0) ? ref : ref + ".syn";
  const emit::Written w = emit::write(ref + " as .syn (syn emit)", emit::program_name(ref), rec.at("source").at("applies").s, k, st, syn_ref);
  const std::string& text = w.text;
  const int passes = w.passes, typed = w.typed, prose = w.prose, asks = w.asks, verified = w.verified;
  const int statements = (int)std::count_if(st.begin(), st.end(), [](const emit::Stmt& s) { return s.f != nullptr; });
  std::vector<std::string> lj;
  for (auto& s : st)
    lj.push_back("{\"line\":" + std::to_string(s.at) + ",\"source_line\":" + std::to_string(s.line) + ",\"form\":" + q(!s.f ? "ask" : s.form == 0 ? "typed" : "text") +
                 (s.f ? ",\"tier\":" + q(s.tier) + ",\"text\":" + q(s.f->text) : ",\"text\":" + q(s.ask)) + "}");
  return "{\"ref\":" + q(syn_ref) + ",\"syn\":" + q(text) + ",\"lines\":" + arr(lj) + ",\"summary\":{\"statements\":" + std::to_string(statements) +
         ",\"typed\":" + std::to_string(typed) + ",\"text\":" + std::to_string(prose) + ",\"asks\":" + std::to_string(asks) +
         ",\"verified\":" + std::to_string(verified) + ",\"lines\":" + std::to_string(st.size()) + ",\"readings\":" + std::to_string(passes) + "}}";
}

// ---------------------------------------------------------------- the editor's op (step 7)
// syn.edit {text, ref, at: {line, character}} (or the text): what an editor shows while a program is typed, from one read of
// it and none of the knowledge's reasoning. The page's .syn editor and the language server (meaning-cli syn lsp) both use it.
//   lines      each line that states, declares, asks or checks something: its kind, its reading, and for a statement of the
//              program its term and tier (exact, typed, partial or prose) from the program's analysis, as syn.terms gives them
//   problems   every problem at its line, with the columns it spans: the token at fault where the parser knows it, else
//              the line (indent and comment left out)
//   symbols    the program, its entities, what-ifs, statements, questions and checks, each where it is defined; an entity
//              and a what-if with every place it is used (an entity by its ID or by its "quoted name")
//   at         at a cursor: the word under it, its hover text, where it is defined, and the completions that fit there
// Lines count from 1; a column is a UTF-16 code unit from 0, as an editor's and the language server protocol's are. Completions
// draw on the program and on the knowledge: its entities' names and types, its sources' refs, its scopes and attributes.
namespace synedit {
struct EdText {
  const std::string& s;
  std::vector<size_t> starts;  // each line's first byte
  explicit EdText(const std::string& t) : s(t) {
    starts.push_back(0);
    for (size_t i = 0; i < t.size(); i++) if (t[i] == '\n') starts.push_back(i + 1);
  }
  int lines() const { return (int)starts.size(); }
  size_t start(int line) const { return starts[(size_t)std::clamp(line, 1, lines()) - 1]; }
  size_t end(int line) const {  // its last byte + 1, without the line break
    size_t e = line < lines() ? starts[(size_t)line] - 1 : s.size();
    if (e > start(line) && s[e - 1] == '\r') e--;
    return e;
  }
  static size_t seq(unsigned char c) { return c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1; }
  // A byte of a line as its column (UTF-16 code units), and back (clamped to the line).
  size_t col(int line, size_t b) const {
    size_t c = 0;
    for (size_t i = start(line), e = std::min(b, s.size()); i < e;) { const size_t n = seq((unsigned char)s[i]); c += n == 4 ? 2 : 1; i += n; }
    return c;
  }
  size_t byte(int line, size_t col) const {
    size_t i = start(line), c = 0;
    const size_t e = end(line);
    while (i < e && c < col) { const size_t n = seq((unsigned char)s[i]); c += n == 4 ? 2 : 1; i = std::min(e, i + n); }
    return i;
  }
};

// A line as the editor sees it: its tokens (as far as they lex), its keyword, and the what-if block it is in.
struct EdLine {
  int no = 0;
  size_t a = 0, e = 0, first = 0;  // its bytes, and its first non-blank one
  bool indented = false, lexed = true;
  bool code = false;  // a declaration's line (enum, type, fn, kernel) or a line under one: lexed as code (src/syncode.cpp)
  std::vector<SynTok> t;
  std::string kw, block;
};
std::vector<EdLine> lines_of(const EdText& T) {
  std::vector<EdLine> out;
  std::string block;
  bool in_code = false;
  for (int no = 1; no <= T.lines(); no++) {
    EdLine L;
    L.no = no; L.a = T.start(no); L.e = T.end(no);
    L.first = L.a;
    while (L.first < L.e && isspace((unsigned char)T.s[L.first])) L.first++;
    L.indented = L.first > L.a;
    if (L.first < L.e && T.s[L.first] != '#' && !L.indented) {
      size_t w = L.first;
      while (w < L.e && code::name_char((unsigned char)T.s[w])) w++;
      in_code = code::decl_word(T.s.substr(L.first, w - L.first)) && (w == L.e || isspace((unsigned char)T.s[w]));
    }
    if (in_code) {  // as the parser reads it
      std::vector<code::Tok> ct;
      std::string err;
      size_t at = 0;
      L.lexed = code::lex(T.s, L.a, L.e, ct, err, at);
      for (auto& k : ct) L.t.push_back({k.k, k.s, k.a, k.b});
      L.code = true;
      if (!L.indented && !L.t.empty()) { L.kw = L.t[0].s; block.clear(); }
      out.push_back(std::move(L));
      continue;
    }
    std::string err;
    size_t end;
    L.lexed = syn_lex(T.s, L.a, L.e, L.t, err, end);
    if (!L.t.empty()) {
      if (!L.indented) block.clear();
      L.kw = L.t[0].k == 'w' ? L.t[0].s : "";
      if (L.indented) L.block = block;
      else if (L.kw == "whatif" && L.t.size() > 1 && L.t[1].k == 'w') block = L.t[1].s;
    } else if (L.indented) L.block = block;  // a blank line keeps the block (as the parser does): one being written in it
    out.push_back(std::move(L));
  }
  return out;
}
bool stmt_kw(const std::string& k) { return k == "rule" || k == "budget" || k == "floor" || k == "claim" || k == "decide"; }

// What each keyword starts, for hover.
const char* kw_doc(const std::string& k) {
  static const std::pair<const char*, const char*> docs[] = {
      {"program", "`program NAME [@ WORKSPACE]`: the program's name (one per source), and the workspace its statements go to (main by default)."},
      {"workspace", "`workspace WS`: the workspace the program's statements go to."},
      {"date", "`date D`: the date the program's statements apply from."},
      {"entity", "`entity ID [: TYPE] \"Name\"`: a name later lines can use by its ID, with its type."},
      {"rule", "`rule METRIC(ENTITY) <= | >= | < | > QTY [where k = v, ...] [conf C]`: a cap or a floor. `rule ENTITY <= QTY` bounds any figure in its unit."},
      {"budget", "`budget METRIC(ENTITY) <= QTY [headroom H%]`: a budget, a cap worded as one, with optional headroom."},
      {"floor", "`floor METRIC(ENTITY) >= QTY`: a minimum."},
      {"claim", "`claim METRIC(ENTITY) = QTY` states a figure; `claim [not] PREDICATE(A, B)` a relation (depends_on, uses, calls, part_of, feeds, ...)."},
      {"decide", "`decide METRIC(ENTITY) = QTY`: a decision that sets a figure."},
      {"text", "`text \"A sentence.\" [conf C]`: a statement in prose, read as a document's sentence is."},
      {"whatif", "`whatif NAME [\"label\"]` and its indented lines: a hypothesis. A line of the same kind, metric, entity and scope replaces the program's; `drop LINE` removes one; `edit REF \"FROM\" -> \"TO\"` edits a source."},
      {"ask", "`ask TARGET`: a question: `\"...\"` (op ask), a reasoning op that reads (`impact(\"Ledger DB\")`), `whatif NAME` or `program`, each with a path."},
      {"expect", "`expect [ask] TARGET CMP VALUE`: a check (`= != < <= > >= has lacks`); `expect whatif NAME mergeable | blocked`; `expect program mergeable | blocked`."},
      {"drop", "`drop STATEMENT`: in a what-if, the program's line it removes, written as the program writes it."},
      {"edit", "`edit REF \"FROM\" -> \"TO\"`: in a what-if, an edit to a source's text (the caller gives the text: the store keeps none)."},
      {"where", "`where k = v, ...`: the statement's scope: region, env, phase or client."},
      {"conf", "`conf C`: the statement's confidence, from 0 to 1 (0.9 when not given; a text line 0.8)."},
      {"headroom", "`headroom H%`: a budget's headroom."},
      {"use", "`use reason`: src/reason.syn's declarations in the program's scope: the reasoner's kernels, its relations (walkable, judged, cycle, ...) and enums. `override` replaces one for the program's checks; a `derive` adds a rule to a relation."}};
  for (auto& [w, d] : docs) if (k == w) return d;
  return nullptr;
}

struct EdPos { int line = 0; size_t a = 0, b = 0; };  // a span of bytes on a line
struct EdSym {
  std::string name, kind, detail, block;
  EdPos at;              // where it is defined (its name)
  int line_end = 0;    // a what-if's last line
  std::vector<EdPos> uses;
};

// The whole op's state, shared by its parts.
struct Ed {
  const EdText& T;
  const SynProgram& P;
  const std::vector<EdLine>& L;
  const KB& kb;
  std::vector<EdSym> syms;
  std::map<std::string, size_t> ent_sym, whatif_sym;  // ID or what-if name -> its symbol
  std::map<std::string, size_t> code_sym;             // a declared enum, type, fn, kernel or relation -> its symbol
  std::map<std::string, std::string> ent_by_name;      // a declared entity's name -> its ID
};

// A function's signature, as hover and the symbols show it; a kernel's with its bits.
std::string code_signature(const code::Module& M, const code::Fn& f) {
  std::vector<std::string> ps;
  for (size_t i = 0; i < f.pnames.size(); i++) ps.push_back(f.pnames[i] + ": " + M.name(f.ptypes[i]));
  std::string s = "(" + join(ps, ", ") + ") -> " + M.name(f.ret);
  if (f.kernel && f.ok) { const int k = code::inputs(M, f); s += " · " + std::to_string(k) + (k == 1 ? " bit in, " : " bits in, ") + std::to_string(M.width(f.ret)) + " out"; }
  return s;
}
// A relation's fields, as hover and the symbols show them; an input's with where it comes from.
std::string rel_signature(const code::Module& M, const code::Rel& r) {
  std::vector<std::string> fs;
  for (size_t i = 0; i < r.fields.size(); i++) fs.push_back(r.fields[i] + ": " + M.name(r.types[i]));
  int n = 0;
  for (auto& x : M.rules) n += x.rel == M.find_rel(r.name);
  if (!r.from_name.empty()) return "(" + join(fs, ", ") + ") = components(" + r.from_name + ") · a cycle's members, each with its least member";
  return "(" + join(fs, ", ") + ")" + (r.input ? " · filled by the engine from the knowledge" : " · " + std::to_string(n) + (n == 1 ? " rule" : " rules"));
}
void symbols(Ed& d) {
  for (auto& L : d.L) {
    if (L.t.size() < 2 || L.indented) continue;
    const SynTok& n = L.t[1];
    if (L.kw == "program" && (n.k == 'w' || n.k == 's')) d.syms.push_back({n.s, "program", "", "", {L.no, n.a, n.b}, 0, {}});
    if (L.kw == "entity" && n.k == 'w' && !d.ent_sym.count(n.s)) {
      auto it = d.P.ents.find(n.s);
      if (it == d.P.ents.end()) continue;  // a line the parser refused
      d.ent_sym[n.s] = d.syms.size();
      d.ent_by_name.emplace(it->second.first, n.s);
      d.syms.push_back({n.s, "entity", "\"" + it->second.first + "\"" + (it->second.second.empty() ? "" : " : " + it->second.second), "", {L.no, n.a, n.b}, 0, {}});
    }
    if (L.kw == "whatif" && n.k == 'w' && !d.whatif_sym.count(n.s)) {
      auto w = std::find_if(d.P.whatifs.begin(), d.P.whatifs.end(), [&](const SynWhatif& x) { return x.name == n.s; });
      if (w == d.P.whatifs.end()) continue;
      d.whatif_sym[n.s] = d.syms.size();
      int last = L.no;
      for (auto& M : d.L) if (M.block == n.s && M.no > L.no) last = M.no;
      d.syms.push_back({n.s, "whatif", w->label, "", {L.no, n.a, n.b}, last, {}});
    }
  }
  // The code's declarations, each at its name, used wherever a code line names it.
  if (d.P.code) {
    const code::Module& M = *d.P.code;
    std::map<std::string, EdSym> lib;
    auto decl = [&](const std::string& name, const char* kind, const std::string& detail, int line) {
      if (M.from_lib(line)) {  // src/reason.syn's (use reason): a symbol at the use line's reason, once a line of the program names it
        if (d.P.use_line && (size_t)d.P.use_line <= d.L.size() && d.L[(size_t)d.P.use_line - 1].t.size() >= 2)
          lib.emplace(name, EdSym{name, kind, "src/reason.syn:" + std::to_string(line - M.lib + 1) + " · " + detail, "",
                                  {d.P.use_line, d.L[(size_t)d.P.use_line - 1].t[1].a, d.L[(size_t)d.P.use_line - 1].t[1].b}, 0, {}});
        return;
      }
      if (line < 1 || (size_t)line > d.L.size()) return;
      const EdLine& L = d.L[(size_t)line - 1];
      size_t at = L.t.size() > 1 && L.t[0].s == "override" ? 2 : 1;  // override DECL NAME
      if (L.t.size() > at + 1 && L.t[at - 1].s == "input") at++;  // input rel NAME
      if (L.t.size() <= at) return;
      d.code_sym[name] = d.syms.size();
      d.syms.push_back({name, kind, detail, "", {line, L.t[at].a, L.t[at].b}, 0, {}});
    };
    for (auto& e : M.enums) decl(e.name, "enum", join(e.vals, " | ") + (e.other < 0 ? "" : " else " + e.vals[e.other]), e.line);
    for (auto& r : M.recs) if (!r.name.empty()) {
      std::vector<std::string> f;
      for (auto& x : r.fields) f.push_back(x.name + ": " + M.name(x.type));
      decl(r.name, "type", "{" + join(f, ", ") + "}", r.line);
    }
    for (auto& f : M.fns) decl(f.name, f.kernel ? "kernel" : "fn", code_signature(M, f), f.line);
    for (auto& r : M.rels) decl(r.name, "rel", rel_signature(M, r), r.line);
    for (auto& L : d.L) {
      if (!L.code) continue;
      for (size_t i = 0; i < L.t.size(); i++) {
        const SynTok& k = L.t[i];
        auto it = k.k == 'w' ? d.code_sym.find(k.s) : d.code_sym.end();
        if (it == d.code_sym.end() && k.k == 'w') {
          auto l = lib.find(k.s);
          if (l != lib.end()) { it = d.code_sym.emplace(k.s, d.syms.size()).first; d.syms.push_back(l->second); }
        }
        if (it == d.code_sym.end()) continue;
        const EdSym& s = d.syms[it->second];
        if (s.at.line == L.no && s.at.a == k.a) continue;  // its own name
        d.syms[it->second].uses.push_back({L.no, k.a, k.b});
      }
    }
  }
  // The statements, questions and checks: by their line (a what-if's lines inside it).
  auto line_sym = [&](const SynStmt& s, const std::string& block) {
    d.syms.push_back({s.text, s.kind, s.reading, block, {s.line, s.a, s.b}, 0, {}});
  };
  for (auto& s : d.P.stmts) line_sym(s, "");
  for (auto& w : d.P.whatifs) for (auto& s : w.adds) line_sym(s, w.name);
  for (auto& a : d.P.asks) { const EdLine& L = d.L[(size_t)a.line - 1]; d.syms.push_back({a.text, "ask", "", "", {a.line, L.first, L.first + a.text.size()}, 0, {}}); }
  for (auto& x : d.P.expects) { const EdLine& L = d.L[(size_t)x.line - 1]; d.syms.push_back({x.text, "expect", "", "", {x.line, L.first, L.first + x.text.size()}, 0, {}}); }
  // Uses: an entity by its ID (not a metric's or an op's name: those are followed by "("), or by its quoted name; a what-if by
  // `whatif NAME` in a question or a check.
  for (auto& L : d.L) {
    if (L.code || L.kw == "entity" || L.kw == "program" || L.kw == "whatif" || L.kw == "text" || L.kw == "edit" || L.kw.empty()) continue;
    for (size_t i = 1; i < L.t.size(); i++) {
      const SynTok& k = L.t[i];
      const bool call = i + 1 < L.t.size() && L.t[i + 1].k == 'p' && L.t[i + 1].s == "(";
      if (k.k == 'w' && !call && d.ent_sym.count(k.s) && !(i > 0 && L.t[i - 1].k == 'w' && L.t[i - 1].s == "whatif")) d.syms[d.ent_sym[k.s]].uses.push_back({L.no, k.a, k.b});
      if (k.k == 's' && i > 1) {
        auto it = d.ent_by_name.find(trim(k.s));
        if (it != d.ent_by_name.end()) d.syms[d.ent_sym[it->second]].uses.push_back({L.no, k.a, k.b});
      }
      if (k.k == 'w' && k.s == "whatif" && (L.kw == "ask" || L.kw == "expect") && i + 1 < L.t.size() && L.t[i + 1].k == 'w') {
        const SynTok& n = L.t[i + 1];
        const std::string head = n.s.substr(0, n.s.find('.'));
        auto it = d.whatif_sym.find(head);
        if (it != d.whatif_sym.end()) d.syms[it->second].uses.push_back({L.no, n.a, n.a + head.size()});
      }
    }
  }
}

// A statement line's program line of the same key: what a drop removes, or what a what-if's line replaces.
const SynStmt* program_line(const SynProgram& P, int line) {
  for (auto& w : P.whatifs)
    for (auto* v : {&w.adds, &w.drops})
      for (auto& s : *v)
        if (s.line == line) for (auto& p : P.stmts) if (p.key == s.key) return &p;
  return nullptr;
}

struct EdItem { std::string label, kind, detail, insert; };
// The completions at a cursor's byte on a line, and the bytes they replace.
std::vector<EdItem> completions(const Ed& d, const EdLine& L, size_t cur, size_t& ra, size_t& rb) {
  ra = rb = cur;
  std::vector<SynTok> pre;  // the tokens before the cursor's word
  std::string prefix;
  bool in_string = false;
  for (auto& k : L.t) {
    if (k.b < cur || (k.b == cur && k.k != 'w' && k.k != 'n')) { pre.push_back(k); continue; }
    if (k.a < cur && k.k == 'w') { prefix = k.s.substr(0, cur - k.a); ra = k.a; rb = k.b; }
    break;
  }
  if (!L.lexed && (pre.empty() || pre.back().b <= cur)) {  // a string left open before the cursor: a "quoted name" being typed
    size_t q = std::string::npos;
    for (size_t i = pre.empty() ? L.first : pre.back().b; i < cur; i++) if (d.T.s[i] == '"') { q = i; break; }
    if (q != std::string::npos) { in_string = true; prefix = d.T.s.substr(q + 1, cur - q - 1); ra = q; rb = cur; }
  }
  std::vector<EdItem> out;
  std::set<std::string> seen;
  auto add = [&](const std::string& label, const char* kind, const std::string& detail, const std::string& insert) {
    if (out.size() >= 200 || !seen.insert(std::string(kind) + "\x1f" + label).second) return;
    std::string l = lower(label);
    if (!l.empty() && l[0] == '"') l = l.substr(1);  // a "quoted name" matches what is typed of the name
    if (!prefix.empty() && l.compare(0, prefix.size(), lower(prefix)) != 0) return;
    out.push_back({label, kind, detail, insert});
  };
  auto quoted = [](const std::string& s) { return "\"" + s + "\""; };
  auto word = [](const std::string& s) { return !s.empty() && !isdigit((unsigned char)s[0]) && std::all_of(s.begin(), s.end(), [](char c) { return syn_word_char((unsigned char)c); }); };
  if (L.code) {  // a code line: the declarations' names, their enums' values, the keywords
    if (pre.empty() && !L.indented) {
      for (const char* k : {"enum", "type", "fn", "kernel", "rel", "input", "derive", "override"}) add(k, "keyword", "", std::string(k) + " ");
      return out;
    }
    if (d.P.code) {
      const code::Module& M = *d.P.code;
      for (auto& f : M.fns) add(f.name, f.kernel ? "kernel" : "fn", code_signature(M, f), f.name + "(");
      for (auto& e : M.enums) { add(e.name, "enum", join(e.vals, " | "), e.name); for (auto& v : e.vals) add(v, "value", e.name, v); }
      for (auto& r : M.recs) if (!r.name.empty()) add(r.name, "type", "record", r.name + "{");
      for (auto& r : M.rels) add(r.name, "rel", rel_signature(M, r), r.name + "(");
    }
    for (const char* k : {"let", "return", "if", "then", "else", "match", "and", "or", "not", "any", "all", "count", "in", "true", "false", "inf", "bool", "int", "num",
                          "str", "when", "rel", "components"})
      add(k, "keyword", "", k);
    return out;
  }
  auto entities = [&] {
    for (auto& [id, e] : d.P.ents) add(id, "entity", "\"" + e.first + "\"" + (e.second.empty() ? "" : " : " + e.second), id);
    for (auto& [name, type] : d.kb.types) add(quoted(name), "entity", type.empty() ? "in the knowledge" : type + ", in the knowledge", quoted(name));
  };
  auto metrics = [&] {
    std::set<std::string> m;
    for (auto& s : d.P.stmts) if (!s.metric.empty()) m.insert(s.metric);
    for (auto& f : d.kb.facts) if (f.current) for (auto& x : f.qty) if (!x.about.empty() && x.about.size() < 40) m.insert(x.about);
    for (const char* x : {"latency", "error rate", "availability", "cache TTL", "throughput", "cost"}) m.insert(x);
    for (auto& x : m) {
      std::string w = x;
      for (auto& c : w) if (c == ' ') c = '_';
      const std::string as = word(w) ? w : quoted(x);
      add(as, "metric", x, as + "(");
    }
  };
  auto keywords = [&](std::initializer_list<const char*> ks) { for (const char* k : ks) { const char* doc = kw_doc(k); add(k, "keyword", doc ? doc : "", std::string(k) + " "); } };
  if (in_string) {
    if (!pre.empty() && (pre[0].s == "ask" || pre[0].s == "expect") && pre.size() == 1) return out;  // a question's words
    for (auto& [name, e] : d.ent_by_name) add(quoted(name), "entity", e, quoted(name));
    for (auto& [name, type] : d.kb.types) add(quoted(name), "entity", type.empty() ? "in the knowledge" : type + ", in the knowledge", quoted(name));
    return out;
  }
  if (pre.empty()) {
    if (L.indented && !L.block.empty()) keywords({"rule", "budget", "floor", "claim", "decide", "drop", "edit"});
    else keywords({"program", "workspace", "date", "use", "entity", "rule", "budget", "floor", "claim", "decide", "text", "whatif", "ask", "expect"});
    return out;
  }
  const std::string kw = pre[0].k == 'w' ? pre[0].s : "";
  size_t i0 = 1;
  std::string sk = kw;
  if (kw == "drop") {
    if (pre.size() == 1) {
      for (auto& s : d.P.stmts) if (stmt_kw(s.kind)) add(s.text, "statement", "line " + std::to_string(s.line) + ": " + s.reading, s.text);
      return out;
    }
    sk = pre[1].s; i0 = 2;
  }
  if (stmt_kw(sk)) {
    std::vector<SynTok> s(pre.begin() + (long)i0, pre.end());
    if (sk == "claim" && !s.empty() && s[0].k == 'w' && s[0].s == "not") s.erase(s.begin());
    int depth = 0;
    bool closed = false;
    size_t args = 0;
    for (auto& k : s) {
      if (k.k == 'p' && k.s == "(") depth++;
      if (k.k == 'p' && k.s == ")") { depth--; closed = true; }
      if (k.k == 'p' && k.s == "," && depth > 0) args++;
    }
    const bool rel = !s.empty() && syn_rel(s[0].s) != nullptr;
    if (s.empty()) {
      if (sk == "claim") for (auto& r : kSynRels) add(r.pred, "relation", std::string("A ") + r.verb + " B", std::string(r.pred) + "(");
      metrics();
      if (sk == "rule") entities();
      return out;
    }
    if (depth > 0) { entities(); return out; }
    const SynTok& last = s.back();
    const bool where_open = std::any_of(s.begin(), s.end(), [](const SynTok& k) { return k.k == 'w' && k.s == "where"; });
    if (where_open && ((last.k == 'w' && last.s == "where") || (last.k == 'p' && last.s == ","))) {
      for (const char* k : {"region", "env", "phase", "client"}) add(k, "scope", "a scope key", std::string(k) + " = ");
      return out;
    }
    if (where_open && last.k == 'p' && (last.s == "=" || last.s == "==")) {
      const std::string key = s.size() >= 2 ? s[s.size() - 2].s : "";
      if (key != "region" && key != "env" && key != "phase" && key != "client") return out;
      for (auto& f : d.kb.facts) {
        if (!f.current) continue;
        const Scope& sc = f.scope;
        const std::string& v = key == "region" ? sc.region : key == "env" ? sc.env : key == "phase" ? sc.phase : sc.client;
        if (!v.empty()) add(word(v) ? v : quoted(v), "value", key + ", in the knowledge", word(v) ? v : quoted(v));
      }
      return out;
    }
    if (closed || (sk == "rule" && s.size() == 1 && last.k != 'p')) {
      const bool cmp_seen = std::any_of(s.begin(), s.end(), [](const SynTok& k) { return k.k == 'p' && (k.s == "<=" || k.s == ">=" || k.s == "<" || k.s == ">" || k.s == "=" || k.s == "=="); });
      if (rel && args == 1) { keywords({"where", "conf"}); return out; }
      if (!cmp_seen) {
        if (sk == "rule") for (const char* c : {"<=", ">=", "<", ">"}) add(c, "comparator", c[0] == '<' ? "a cap" : "a floor", std::string(c) + " ");
        else if (sk == "budget") add("<=", "comparator", "a budget is a cap", "<= ");
        else if (sk == "floor") add(">=", "comparator", "a floor is a minimum", ">= ");
        else add("=", "comparator", sk == "claim" ? "states a figure" : "sets a figure", "= ");
        return out;
      }
      if ((last.k == 'p' && last.s != "%") || (last.k == 'w' && (last.s == "conf" || last.s == "headroom"))) return out;  // a number comes next
      if (last.k == 'n') {
        std::set<std::string> units;
        for (auto& x : d.P.stmts) if (!x.unit.empty()) units.insert(x.unit);
        for (const char* u : {"ms", "s", "minutes", "hours", "%", "GB", "MB", "requests/s", "tokens/s", "USD"}) units.insert(u);
        for (auto& u : units) add(u, "unit", "", u == "%" || word(u) ? u : quoted(u));
      }
      if (sk == "budget") keywords({"headroom"});
      keywords({"where", "conf"});
    }
    return out;
  }
  if (kw == "ask" || kw == "expect") {
    std::vector<SynTok> s(pre.begin() + 1, pre.end());
    if (kw == "expect" && !s.empty() && s[0].k == 'w' && s[0].s == "ask") s.erase(s.begin());
    int depth = 0;
    for (auto& k : s) { if (k.k == 'p' && k.s == "(") depth++; if (k.k == 'p' && k.s == ")") depth--; }
    if (s.empty()) {
      for (auto& op : syn_ask_ops()) add(op, "op", "a reasoning op that reads the knowledge", op + "(");
      add("whatif", "keyword", "a what-if's report", "whatif ");
      add("program", "keyword", "the program's own report: mergeable, introduced, resolved, statements, definite, possible", "program");
      if (kw == "expect" && pre.size() == 1) add("ask", "keyword", "(optional) the check is on a question", "ask ");
      return out;
    }
    if (depth > 0) { entities(); return out; }
    if (s.back().k == 'w' && s.back().s == "whatif") {
      for (auto& w : d.P.whatifs) add(w.name, "whatif", w.label, w.name);
      return out;
    }
    if (kw == "expect") {
      const bool cmp_seen = std::any_of(s.begin(), s.end(), [](const SynTok& k) {
        return (k.k == 'p' && (k.s == "=" || k.s == "==" || k.s == "!=" || k.s == "<" || k.s == "<=" || k.s == ">" || k.s == ">=")) || (k.k == 'w' && (k.s == "has" || k.s == "lacks" || k.s == "mergeable" || k.s == "blocked"));
      });
      if (cmp_seen) return out;
      const bool report = (s[0].s == "whatif" && s.size() == 2 && s[1].s.find('.') == std::string::npos) || (s[0].s == "program" && s.size() == 1);
      if (report) { add("mergeable", "keyword", "the gate lets it merge", "mergeable"); add("blocked", "keyword", "the gate blocks it", "blocked"); }
      for (const char* c : {"=", "!=", "<", "<=", ">", ">=", "has", "lacks"}) add(c, "comparator", "", std::string(c) + " ");
    }
    return out;
  }
  if (kw == "edit" && pre.size() == 1) {
    for (auto& [ref, v] : d.kb.vers) add(word(ref) ? ref : quoted(ref), "source", std::to_string(v.size()) + " version(s)", word(ref) ? ref : quoted(ref));
    return out;
  }
  if (kw == "entity" && !pre.empty() && pre.back().k == 'p' && pre.back().s == ":") {
    std::set<std::string> types;
    for (auto& [id, e] : d.P.ents) if (!e.second.empty()) types.insert(e.second);
    for (auto& [name, type] : d.kb.types) if (!type.empty()) types.insert(type);
    for (auto& t : types) add(t, "type", "", t + " ");
    return out;
  }
  if (kw == "text" && pre.size() >= 2 && pre.back().k == 's') keywords({"conf"});
  return out;
}

std::string pos_json(const EdText& T, const EdPos& p) {
  return "{\"line\":" + std::to_string(p.line) + ",\"from\":" + std::to_string(T.col(p.line, p.a)) + ",\"to\":" + std::to_string(T.col(p.line, p.b)) + "}";
}
}  // namespace synedit

std::string syn_edit_json(KB& kb, const std::string& arg) {
  Timer timer("syn.edit");
  using namespace synedit;
  SynIn in;
  std::string err;
  if (!syn_in(arg, in, err)) return "{\"error\":" + q(err) + "}";
  int at_line = 0;
  size_t at_col = 0;
  {
    Parser p(arg);
    const J j = trim(arg).rfind('{', 0) == 0 ? p.all() : J();
    if (j.t == 'o' && j.at("at").t == 'o') { at_line = (int)j.at("at").at("line").d; at_col = (size_t)std::max(0.0, j.at("at").at("character").d); }
  }
  const SynProgram P = syn_parse(in.text);
  const std::string ref = syn_ref(in, P);
  std::vector<SynIssue> issues = P.issues;
  syn_validate(P, issues);
  const EdText T(in.text);
  const std::vector<EdLine> L = lines_of(T);
  Ed d{T, P, L, kb, {}, {}, {}, {}};
  symbols(d);

  // The program's statements as the analyzer reads them: each one's term and tier, by its line.
  struct Typed { std::string tier, term; std::vector<std::string> rest; };
  std::map<int, Typed> typed;
  term::Tally tally;
  if (!P.stmts.empty()) {
    KB k;
    const std::string raw = analyze_impl(in.text, ref);
    Parser p(raw);
    const J rec = p.all();
    if (p.ok && rec.t == 'o') {
      add_record(k, rec, "edit", 0);
      const term::EdgesOf eo = term::edges_of(k);
      for (auto& f : k.facts) {
        if (!f.current || typed.count((int)f.prov.line)) continue;
        term::Term t;
        Typed x;
        x.tier = term::tier_of(f, eo, t, x.rest);
        if (!t.kind.empty()) x.term = term::term_json(t);
        term::count(tally, x.tier);
        typed[(int)f.prov.line] = x;
      }
    }
  }
  std::map<int, const SynStmt*> stmt_at;
  for (auto& s : P.stmts) stmt_at[s.line] = &s;
  for (auto& w : P.whatifs) { for (auto& s : w.adds) stmt_at[s.line] = &s; for (auto& s : w.drops) stmt_at[s.line] = &s; }
  std::set<int> bad;
  for (auto& is : issues) bad.insert(is.line);
  std::vector<std::string> lj;
  for (auto& l : L) {
    if (l.t.empty() && l.lexed) continue;
    std::string o = "{\"line\":" + std::to_string(l.no) + ",\"kind\":" + q(l.code && l.indented ? "code" : l.kw.empty() ? "?" : l.kw) +
                    ",\"syn\":" + q(T.s.substr(l.first, (l.t.empty() ? l.first : l.t.back().b) - l.first));
    auto s = stmt_at.find(l.no);
    if (s != stmt_at.end()) o += ",\"reading\":" + q(s->second->reading);
    auto t = typed.find(l.no);
    if (t != typed.end() && !l.indented) { o += ",\"tier\":" + q(t->second.tier); if (!t->second.term.empty()) o += ",\"term\":" + t->second.term; if (!t->second.rest.empty()) o += ",\"rest\":" + strs(t->second.rest); }
    if (!l.block.empty()) o += ",\"whatif\":" + q(l.block);
    o += ",\"ok\":" + std::string(bad.count(l.no) ? "false" : "true") + "}";
    lj.push_back(o);
  }
  // Problems with their columns: the token at fault, else the line (a check the parser could not make alone: its line).
  std::vector<SynIssue> sorted = issues;
  std::stable_sort(sorted.begin(), sorted.end(), [](const SynIssue& a, const SynIssue& b) { return a.line < b.line; });
  std::vector<std::string> pj;
  for (auto& is : sorted) {
    const EdLine& l = L[(size_t)std::clamp(is.line, 1, (int)L.size()) - 1];
    size_t a = is.tb ? is.ta : is.b > is.a ? is.a : l.first, b = is.tb ? is.tb : is.b > is.a ? is.b : (l.t.empty() ? l.e : l.t.back().b);
    if (b < a) b = a;
    pj.push_back("{\"line\":" + std::to_string(is.line) + ",\"from\":" + std::to_string(T.col(l.no, a)) + ",\"to\":" + std::to_string(T.col(l.no, b)) + ",\"message\":" + q(is.msg) + "}");
  }
  std::vector<std::string> sj;
  for (auto& s : d.syms) {
    std::vector<std::string> u;
    for (auto& p : s.uses) u.push_back(pos_json(T, p));
    sj.push_back("{\"name\":" + q(s.name) + ",\"kind\":" + q(s.kind) + ",\"detail\":" + q(s.detail) + ",\"at\":" + pos_json(T, s.at) + (s.block.empty() ? "" : ",\"whatif\":" + q(s.block)) +
                 (s.line_end ? ",\"last_line\":" + std::to_string(s.line_end) : "") +
                 (s.kind == "entity" || s.kind == "whatif" || d.code_sym.count(s.name) ? ",\"uses\":" + arr(u) : "") + "}");
  }

  // At the cursor: the word, its hover, its definition, the completions.
  std::string at = "null";
  if (at_line >= 1 && at_line <= T.lines()) {
    const EdLine& l = L[(size_t)at_line - 1];
    const size_t cur = T.byte(at_line, at_col);
    const SynTok* k = nullptr;  // the token the cursor is in, else the one it is just after
    size_t ki = 0;
    for (size_t i = 0; i < l.t.size() && !k; i++) if (l.t[i].a <= cur && cur < l.t[i].b) { k = &l.t[i]; ki = i; }
    for (size_t i = 0; i < l.t.size() && !k; i++) if (l.t[i].b == cur) { k = &l.t[i]; ki = i; }
    std::string hover, def = "null";
    EdPos span{at_line, cur, cur};
    auto define = [&](const EdPos& p) { def = pos_json(T, p); };
    if (k && l.code) {  // a code line: a declared name's declaration, a value's enum, a keyword's form
      span = {at_line, k->a, k->b};
      auto it = k->k == 'w' ? d.code_sym.find(k->s) : d.code_sym.end();
      if (it != d.code_sym.end()) {
        const EdSym& s = d.syms[it->second];
        hover = "**" + s.kind + "** `" + s.name + (s.kind == "fn" || s.kind == "kernel" || s.kind == "rel" ? "" : " = ") + s.detail + "`; used " + std::to_string(s.uses.size()) + " time(s)";
        define(s.at);
      } else if (k->k == 'w' && P.code) {
        std::vector<std::string> of;
        for (auto& e : P.code->enums) for (auto& v : e.vals) if (v == k->s) of.push_back(e.name);
        if (!of.empty()) hover = "**value** `" + k->s + "` of " + join(of, ", ");
        static const std::pair<const char*, const char*> docs[] = {
            {"enum", "`enum NAME = A | B | C [else X]`: values coded 0, 1, 2, ... in ceil(log2 n) bits; a code past the last reads as X (without else, a kernel decides 0 there)."},
            {"type", "`type NAME = {FIELD: TYPE [= CONST], ...}`: a record; a literal `NAME{FIELD: V}` leaves out the fields with defaults."},
            {"fn", "`fn NAME(PARAMS) -> TYPE` and its body on the lines under it: let, if, return, and the result on its last line."},
            {"kernel", "`kernel NAME(PARAMS) -> TYPE`: a decision over finite inputs; compiled, its truth table (the table the reasoner reads) and its Reed–Muller circuit."},
            {"match", "`match E {P => V, ...}`, or `match E` with `P => V` lines under it; P is values joined by |, or _."},
            {"any", "`any X in XS: COND`: whether some element meets COND (all: every one; count: how many)."},
            {"rel", "`rel NAME(FIELD: TYPE, ...)`: a relation, a set of tuples of bool, int, num, str or enum fields, derived by rules."},
            {"input", "`input rel NAME`: a relation the engine fills from the knowledge: relation (each edge), statement (each fact) or names (the entities a statement names)."},
            {"derive", "`derive NAME(ARGS) [when CLAUSE, ...]`: a rule. A clause is a relation (its new names bind), `not` a relation, `let NAME = E` or a condition; the lines under it continue it."},
            {"when", "`when CLAUSE, ...`: a rule's body: relations, `not` relations, `let` and conditions, read in order."},
            {"components", "`rel NAME(member: T, component: T) = components(R)`: the cycles of the graph R (a relation of two T fields): each member of a strongly connected part with two members or more, or with an edge to itself, and the part's least member. Linear in R (Tarjan); R complete first."},
            {"override", "`override enum | type | fn | kernel | rel NAME ...`: with `use reason`, a declaration in place of src/reason.syn's of that name, for the program's own checks: a kernel the reasoner's decisions read (its fields' bits as the library's), or a relation its passes read (walkable, judged, cycle, ...), its rules the program's."}};
        if (hover.empty()) for (auto& [w, doc] : docs) if (k->s == w) hover = doc;
      }
    } else if (k) {
      span = {at_line, k->a, k->b};
      const bool call = ki + 1 < l.t.size() && l.t[ki + 1].k == 'p' && l.t[ki + 1].s == "(";
      auto ent = k->k == 'w' ? d.ent_sym.find(k->s) : d.ent_sym.end();
      auto byname = k->k == 's' ? d.ent_by_name.find(trim(k->s)) : d.ent_by_name.end();
      const bool after_whatif = ki > 0 && l.t[ki - 1].k == 'w' && l.t[ki - 1].s == "whatif" && (l.kw == "ask" || l.kw == "expect");
      if (after_whatif || (l.kw == "whatif" && ki == 1 && !l.indented)) {
        const std::string head = k->s.substr(0, k->s.find('.'));
        auto w = d.whatif_sym.find(head);
        if (w != d.whatif_sym.end()) {
          const EdSym& s = d.syms[w->second];
          auto x = std::find_if(P.whatifs.begin(), P.whatifs.end(), [&](const SynWhatif& y) { return y.name == head; });
          hover = "**whatif** `" + head + "`" + (s.detail.empty() ? "" : " \"" + s.detail + "\"") + ": " + std::to_string(x->adds.size()) + " line(s) added, " +
                  std::to_string(x->drops.size()) + " dropped, " + std::to_string(x->edits.size()) + " edit(s); used " + std::to_string(s.uses.size()) + " time(s)";
          define(s.at);
        } else if (after_whatif) hover = "no whatif " + head + " in this program";
      } else if ((ent != d.ent_sym.end() && !call) || byname != d.ent_by_name.end()) {
        const EdSym& s = d.syms[ent != d.ent_sym.end() ? ent->second : d.ent_sym.at(byname->second)];
        const std::string name = P.ents.at(s.name).first;
        size_t n = 0;
        for (auto& f : kb.facts) if (f.current && std::find(f.ents.begin(), f.ents.end(), name) != f.ents.end()) n++;
        hover = "**entity** `" + s.name + "` " + s.detail + ": used " + std::to_string(s.uses.size()) + " time(s) here; " + std::to_string(n) + " statement(s) of the knowledge name it";
        define(s.at);
      } else if (k->k == 's' && ki > 0 && l.kw != "text" && l.kw != "ask" && l.kw != "edit" && !(l.kw == "expect" && ki == 1)) {
        const std::string name = trim(k->s);
        size_t n = 0;
        for (auto& f : kb.facts) if (f.current && std::find(f.ents.begin(), f.ents.end(), name) != f.ents.end()) n++;
        auto ty = kb.types.find(name);
        hover = "\"" + name + "\"" + (ty != kb.types.end() && !ty->second.empty() ? " (" + ty->second + ")" : "") + ": " + std::to_string(n) + " statement(s) of the knowledge name it";
      } else if (ki == 0 || (l.kw == "drop" && ki == 1) || (k->k == 'w' && (k->s == "where" || k->s == "conf" || k->s == "headroom"))) {
        if (const char* doc = kw_doc(k->s)) hover = doc;
      } else if (k->k == 'w' && call && syn_rel(k->s) && l.kw == "claim") {
        const SynRel* r = syn_rel(k->s);
        hover = std::string("**relation** `") + r->pred + "`: A " + r->verb + " B (denied: A " + r->denied + " B)";
      } else if (k->k == 'w' && call && (l.kw == "ask" || l.kw == "expect")) {
        hover = syn_ask_ops().count(k->s) ? "**op** `" + k->s + "`: a reasoning op that reads the knowledge, answered on a copy of it" : k->s + " is not a question: ask runs a reasoning op that reads";
      } else if (k->k == 'w' && (k->s == "region" || k->s == "env" || k->s == "phase" || k->s == "client")) {
        hover = "**scope** `" + k->s + "`";
      }
      // On a statement line, wherever no word had its own: the line's reading, term and tier.
      auto s = stmt_at.find(at_line);
      if (s != stmt_at.end() && hover.empty()) {
        std::string h = "*" + s->second->reading + "*";
        if (call && !syn_rel(k->s)) h = "**metric** `" + (k->k == 's' ? trim(k->s) : synparse::metric_name(k->s)) + "`: " + h;
        auto t = typed.find(at_line);
        if (t != typed.end() && !l.indented) h += " · " + t->second.tier;
        if (const SynStmt* p = program_line(P, at_line)) h += " · " + std::string(l.kw == "drop" ? "drops" : "replaces") + " line " + std::to_string(p->line);
        hover = h;
      }
      if (def == "null") if (const SynStmt* p = program_line(P, at_line)) define({p->line, p->a, p->b});
    }
    size_t ra, rb;
    const std::vector<EdItem> items = completions(d, l, cur, ra, rb);
    std::vector<std::string> cj;
    for (auto& it : items) cj.push_back("{\"label\":" + q(it.label) + ",\"kind\":" + q(it.kind) + ",\"detail\":" + q(it.detail) + ",\"insert\":" + q(it.insert) + "}");
    at = "{\"line\":" + std::to_string(at_line) + ",\"character\":" + std::to_string(T.col(at_line, cur)) + ",\"word\":" + (k ? q(k->s) : "\"\"") + ",\"span\":" + pos_json(T, span) +
         ",\"hover\":" + (hover.empty() ? "null" : q(hover)) + ",\"definition\":" + def + ",\"completions\":{\"replace\":" + pos_json(T, {at_line, ra, rb}) + ",\"items\":" + arr(cj) + "}}";
  }
  const int statements = (int)P.stmts.size();
  return "{\"ref\":" + q(ref) + ",\"name\":" + q(P.name) + ",\"workspace\":" + q(P.workspace.empty() ? "main" : P.workspace) + ",\"ok\":" + (issues.empty() ? "true" : "false") +
         ",\"lines\":" + arr(lj) + ",\"problems\":" + arr(pj) + ",\"symbols\":" + arr(sj) + ",\"at\":" + at + ",\"summary\":{\"lines\":" + std::to_string(T.lines()) +
         ",\"statements\":" + std::to_string(statements) + ",\"whatifs\":" + std::to_string(P.whatifs.size()) + ",\"asks\":" + std::to_string(P.asks.size()) +
         ",\"expects\":" + std::to_string(P.expects.size()) + ",\"tiers\":" + term::tally_json(tally) + ",\"problems\":" + std::to_string(issues.size()) + "}}";
}

std::string syn_op(KB& kb, const std::string& op, const std::string& arg) {
  if (op == "syn.edit") return syn_edit_json(kb, arg);
  if (op == "syn.emit") return syn_emit_json(arg);
  if (op == "syn.compile") return syn_compile_json(arg);
  if (op == "syn.run") return syn_run_json(arg);
  if (op == "syn.table") return syn_table_json(arg);
  if (op == "syn.check") return syn_check_json(kb, arg);
  if (op == "syn.query") return syn_query_json(kb, arg);
  if (op == "syn.terms") return syn_terms_json(arg);
  if (op == "syn.schema") return syn_schema_json(kb);
  return "{\"error\":\"unknown op\"}";
}

}  // namespace
