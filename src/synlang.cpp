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
  static const std::set<std::string> reserved = {"not", "where", "headroom", "conf"};
  std::string out = id;
  for (int k = 2; reserved.count(out) || used.count(out); k++) out = id + "_" + std::to_string(k);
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

std::string syn_op(KB& kb, const std::string& op, const std::string& arg) {
  if (op == "syn.emit") return syn_emit_json(arg);
  if (op == "syn.compile") return syn_compile_json(arg);
  if (op == "syn.check") return syn_check_json(kb, arg);
  if (op == "syn.terms") return syn_terms_json(arg);
  if (op == "syn.schema") return syn_schema_json(kb);
  return "{\"error\":\"unknown op\"}";
}

}  // namespace
