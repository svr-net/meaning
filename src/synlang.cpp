// The .syn source language (docs/synaptic-language.md, step 4): rules, budgets, figures, what-ifs and questions written as
// source, compiled and checked. The parser, and the lowering of a program's knowledge lines to statements, are the analyzer's
// (src/formats.cpp): a .syn source is stored, analyzed, compiled into the synaptic program and cited as any source is, each
// statement at its line. Here, the ops over a program as a whole:
//   syn.compile {text, ref}             each line's reading, the entities, what-ifs, questions and checks, and every problem at
//                                       its line; nothing is reasoned
//   syn.check {text, ref, sources}      the program added to a copy of the knowledge (nothing is stored): what it would
//                                       introduce and resolve (the merge gate), what each of its bounds breaks and holds, each
//                                       what-if's verdict, each question's answer and each expect's result. `sources` holds
//                                       the text of each source a what-if edits (the store keeps no text: the caller has it)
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
void syn_validate(const SynProgram& P, std::vector<SynIssue>& issues) {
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
         ",\"needs\":" + strs(std::vector<std::string>(needs.begin(), needs.end())) + ",\"issues\":" + syn_issues_json(issues);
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

std::string syn_check_json(KB& kb, const std::string& arg) {
  Timer timer("syn.check");
  SynIn in;
  std::string err;
  if (!syn_in(arg, in, err)) return "{\"error\":" + q(err) + "}";
  const SynProgram P = syn_parse(in.text);
  const std::string ref = syn_ref(in, P);
  std::vector<SynIssue> issues = P.issues;
  syn_validate(P, issues);
  for (auto& w : P.whatifs)
    for (auto& e : w.edits) if (!in.sources.count(e.ref)) issues.push_back({e.line, 0, 0, "edit " + e.ref + ": its text was not given (the store keeps no text: pass it in sources)"});
  if (!issues.empty()) return "{" + syn_compiled(P, ref, issues, false) + ",\"checked\":false,\"summary\":" + q(std::to_string(issues.size()) + " problem(s): nothing was checked.") + "}";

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

  // Each bound the program states: what it breaks (definite or possible) and the figures it holds.
  std::vector<const Fact*> cur;
  std::unordered_map<std::string, const Fact*> mine;
  for (auto& f : base.facts) if (f.current) { cur.push_back(&f); if (f.source == ref) mine[f.id] = &f; }
  std::vector<Violation> held;
  const std::vector<Violation> vs = rule_violations(cur, scan(base), &held);
  std::vector<std::string> rules;
  int definite_all = 0, possible_all = 0;
  for (auto& s : P.stmts) {
    if (s.kind != "rule" && s.kind != "budget" && s.kind != "floor") continue;
    const std::string id = hash(ref + "|" + s.reading);
    auto f = mine.find(id);
    std::vector<std::string> br, ho;
    int definite = 0;
    std::set<std::string> seen;
    for (auto& v : vs) if (v.rule->id == id && v.rule->source == ref && in_ws(base, v.stmt->ctx)) { definite += v.certainty == "definite"; br.push_back(js(v)); }
    for (auto& v : held)
      if (v.rule->id == id && v.rule->source == ref && in_ws(base, v.stmt->ctx) && seen.insert(v.stmt->source + "|" + v.stmt->id + "|" + v.sq->text).second) ho.push_back(js(v));
    const int possible = (int)br.size() - definite;
    definite_all += definite; possible_all += possible;
    rules.push_back("{\"line\":" + std::to_string(s.line) + ",\"syn\":" + q(s.text) + ",\"reading\":" + q(s.reading) + ",\"id\":" + q(id) +
                    ",\"bound\":" + (f != mine.end() && f->second->modality == "rule" ? "true" : "false") + ",\"definite\":" + std::to_string(definite) +
                    ",\"possible\":" + std::to_string(possible) + ",\"breaks\":" + arr(br) + ",\"holds\":" + arr(ho) + "}");
  }
  const std::string program = "{\"mergeable\":" + std::string(gate.introduced.empty() ? "true" : "false") + ",\"introduced\":" + arr(gate.introduced) +
                              ",\"resolved\":" + arr(gate.resolved) + ",\"statements\":" + std::to_string(mine.size()) + ",\"definite\":" + std::to_string(definite_all) +
                              ",\"possible\":" + std::to_string(possible_all) + "}";

  // Each what-if: the program as it would leave it, and the sources it edits, on a fork of the checked knowledge.
  std::map<std::string, std::string> whatif;  // name -> its report
  std::vector<std::string> wi;
  for (auto& w : P.whatifs) {
    KB fork = base;
    fork.active_ws = ws;
    std::vector<std::pair<std::string, std::string>> changed;  // ref, the text it would have
    std::vector<SynIssue> wissues;
    if (!w.adds.empty() || !w.drops.empty()) changed.push_back({ref, syn_whatif_text(P, w)});
    std::map<std::string, std::string> edited;
    for (auto& e : w.edits) {
      std::string& text = edited.count(e.ref) ? edited[e.ref] : (edited[e.ref] = in.sources.at(e.ref));
      const size_t at = text.find(e.from);
      if (at == std::string::npos) { wissues.push_back({e.line, 0, 0, "edit " + e.ref + ": \"" + e.from + "\" is not in its text"}); continue; }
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
    for (auto& x : wissues) issues.push_back(x);
    const std::string rep = "{\"name\":" + q(w.name) + ",\"label\":" + q(w.label) + ",\"line\":" + std::to_string(w.line) +
                            ",\"mergeable\":" + (pv.introduced.empty() ? "true" : "false") + ",\"introduced\":" + arr(pv.introduced) + ",\"resolved\":" + arr(pv.resolved) +
                            ",\"changes\":" + arr(changes) + "}";
    whatif[w.name] = rep;
    wi.push_back(rep);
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
    if (tg.kind == 'w') { Parser p(whatif[tg.name]); j = p.all(); }
    else if (tg.kind == 'p') { Parser p(program); j = p.all(); }
    else { Parser p(answer(tg)); j = p.all(); }
    std::vector<std::string> path = tg.path;
    if (path.empty() && tg.kind == 'q') path = {"answer"};  // a question's answer is its words
    return syn_pick(j, path);
  };
  std::vector<std::string> as, ex;
  for (auto& a : P.asks) {
    const J v = value(a.t);
    as.push_back("{\"line\":" + std::to_string(a.line) + ",\"syn\":" + q(a.text) + "," + syn_target_json(a.t) + ",\"answer\":" + jstr(v) + "}");
  }
  int passed = 0, failed = 0;
  for (auto& x : P.expects) {
    J want;
    syn_literal(x.want, want);
    const J got = value(x.t);
    const bool ok = syn_compare(got, x.cmp, want);
    (ok ? passed : failed)++;
    ex.push_back("{\"line\":" + std::to_string(x.line) + ",\"syn\":" + q(x.text) + ",\"pass\":" + (ok ? "true" : "false") + ",\"got\":" + jstr(got) + ",\"want\":" + jstr(want) + "}");
  }
  const bool ok = issues.empty() && failed == 0;
  int blocked = 0;
  for (auto& [n, r] : whatif) blocked += r.find("\"mergeable\":false") != std::string::npos;
  const std::string summary = std::string(gate.introduced.empty() ? "Mergeable" : "Blocked: introduces " + std::to_string(gate.introduced.size())) +
                              "; " + std::to_string(rules.size()) + " bound(s), " + std::to_string(definite_all) + " definite breach(es), " + std::to_string(possible_all) +
                              " possible; " + std::to_string(P.whatifs.size()) + " what-if(s), " + std::to_string(blocked) + " blocked; " + std::to_string(P.asks.size()) +
                              " question(s); expects " + std::to_string(passed) + " passed, " + std::to_string(failed) + " failed" +
                              (issues.empty() ? "" : "; " + std::to_string(issues.size()) + " problem(s)") + ".";
  return "{" + syn_compiled(P, ref, issues, ok) + ",\"checked\":true,\"program\":" + program + ",\"rules\":" + arr(rules) + ",\"results\":{\"whatifs\":" + arr(wi) + ",\"asks\":" + arr(as) +
         ",\"expects\":" + arr(ex) + "},\"passed\":" + std::to_string(passed) + ",\"failed\":" + std::to_string(failed) + ",\"summary\":" + q(summary) + "}";
}

std::string syn_op(KB& kb, const std::string& op, const std::string& arg) {
  if (op == "syn.compile") return syn_compile_json(arg);
  if (op == "syn.check") return syn_check_json(kb, arg);
  return "{\"error\":\"unknown op\"}";
}

}  // namespace
