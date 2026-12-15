// The golden set (src/golden.cpp): the set itself, its checker, and the reasoner against it. Included by tests/run.cpp.
namespace golden_test {
using namespace check;

TEST("golden: every case has an id, a group, a question, what its golden answer rests on, an op and checks with one known match each") {
  auto cs = golden::cases();
  std::set<std::string> ids, ops;
  for (auto& c : cs) {
    OK(ids.insert(c.id).second, "duplicate case id " + c.id);
    OK(!c.id.empty() && !c.group.empty() && !c.q.empty() && !c.why.empty() && !c.run.empty(), c.id);
    OK(!c.checks.empty(), c.id);
    for (auto& ch : c.checks) {
      OK(!ch.what.empty() && ch.get, c.id);
      OK(ch.kind == "same" || ch.kind == "has" || ch.kind == "none" || ch.kind == "eq" || ch.kind == "near" || ch.kind == "lt", c.id + ": " + ch.what + " has match " + ch.kind);
      if (ch.kind == "same" || ch.kind == "has" || ch.kind == "none") OK(ch.want.t == 'a', c.id + ": " + ch.what + " needs a list");
      if (ch.kind == "near" || ch.kind == "lt") OK(ch.want.t == 'd', c.id + ": " + ch.what + " needs a number");
    }
    ops.insert(c.run[0]);
  }
  // Every group of the panel is represented, and every reasoning op the page offers is asked at least once.
  for (auto op : {"analyze", "ask", "select", "audit", "conflicts", "conflicts.history", "supersessions", "rule_violations", "impact.report", "impact.invalidate", "diff", "commits"})
    OK(ops.count(op), std::string("no case runs ") + op);
}
TEST("golden: the demo sources: each dated, committed in order, demo/arch twice; statement ids are the reasoner's hash of ref and text") {
  auto in = demo_ingest();
  EQN(in.size(), kDemoCount);
  int arch = 0;
  for (size_t i = 0; i < in.size(); i++) {
    EQS(in[i][2], "c" + std::to_string(i + 1));
    arch += in[i][1] == "demo/arch";
    OK(std::regex_search(in[i][4], std::regex("^Date: \\d{4}-\\d\\d-\\d\\d\\n")) && atol(in[i][3].c_str()) > 0, in[i][1]);
  }
  EQN(arch, 2);
  OK(std::regex_match(golden::statement_id("a", "b"), std::regex("[0-9a-f]{16}")));
  J demo = parse(reason_impl("demo", ""));
  EQN(demo.a.size(), kDemoCount); EQS(S(demo, "4.ref"), "demo/arch"); EQS(S(demo, "4.commit"), "c5");
}
TEST("golden: checker: each match kind passes the right answer and fails a wrong one, saying what is missing or extra") {
  auto c = [](const char* kind, const char* want, const char* got) { return golden::compare(kind, L(want), L(got)); };
  OK(c("same", "['a', 'b']", "['b', 'a']").ok);
  auto s = c("same", "['a', 'b']", "['a', 'c']");
  OK(!s.ok); EQJ(arr({s.missing, s.extra}), L("[['b'], ['c']]"));
  OK(!c("same", "['a', 'a']", "['a']").ok);  // counts members: one 'a' is not two
  OK(!c("same", "['a']", "'a'").ok);         // not a list
  OK(c("has", "['a']", "['a', 'b']").ok); EQ(c("has", "['a', 'z']", "['a']").missing, "['z']");
  OK(c("has", "['250 ms']", "'is now 250 ms.'").ok);  // words of a text
  OK(c("none", "['z']", "['a']").ok); EQ(c("none", "['a', 'z']", "['a']").extra, "['a']");
  OK(c("eq", "{ b: 1, a: [2] }", "{ a: [2], b: 1 }").ok);  // key order does not matter, list order does
  OK(!c("eq", "[1, 2]", "[2, 1]").ok);
  OK(c("near", "0.559", "0.5594").ok); OK(!c("near", "0.559", "0.561").ok); OK(!c("near", "1", "'1'").ok);
  OK(c("lt", "0.8", "0.79").ok); OK(!c("lt", "0.8", "0.8").ok);
  OK(c("same", "[{ x: 1, y: [2] }]", "[{ y: [2], x: 1 }]").ok);  // objects compare by value as list members too
}
TEST("golden: every golden case passes; a run sets the store aside and gives it back") {
  reason_impl("reset", "");
  reason_impl("ingest", "noise\tn1\t1\tLedger DB depends on Noise Service.");
  J g = parse(reason_impl("golden", ""));
  for (auto& r : at(g, "results").a)
    for (auto& ch : at(r, "checks").a)
      OK(at(ch, "ok").d != 0, S(r, "id") + ": " + S(ch, "what") + " " + S(ch, "match") + " " + js(at(ch, "want")) + ", got " + js(at(ch, "got")));
  EQN(D(g, "summary.passed"), D(g, "summary.cases")); EQN(D(g, "summary.checks_passed"), D(g, "summary.checks"));
  EQN(D(g, "summary.cases"), golden::cases().size());
  J st = parse(reason_impl("stats", ""));
  EQ(at(st, "entities"), "['Ledger DB', 'Noise Service']");  // the store's own knowledge is back
  // Twice gives the same answers; one case alone gives that case.
  std::string again = reason_impl("golden", "");
  EQS(sha256(js(parse(again))), sha256(js(g)));
  J one = parse(reason_impl("golden", "i-ledger,k-owner"));
  EQ(map(at(one, "results"), [](const J& r) { return at(r, "id"); }), "['i-ledger', 'k-owner']");
  // Answers compared across builds: the runner checks this digest is the same natively and in wasm.
  std::string answers;
  for (auto& r : at(g, "results").a) answers += js(at(r, "answer")) + "\n";
  printf("# golden digest: %s\n", sha256(answers).substr(0, 16).c_str());
}
TEST("golden: a wrong golden answer is caught, with what is missing and what is extra") {
  // A plausible wrong answer: Retention Policy reached from Ledger DB, as walking constraints backwards would.
  reason_impl("reset", "");
  for (auto& s : demo_ingest()) reason_impl(s[0], s[1] + "\t" + s[2] + "\t" + s[3] + "\t" + s[4]);
  J r = parse(reason_impl("impact.report", "Ledger DB\t5"));
  auto v = golden::compare("same", L("['Payment Gateway', 'Retention Policy']"), map(at(r, "nodes"), [](const J& n) { return at(n, "entity"); }));
  OK(!v.ok); EQ(v.missing, "['Retention Policy']"); OK(includes(v.extra, "Checkout Service"), js(v.extra));
  reason_impl("reset", "");
}
TEST("golden: the page shows the engine's meaning program and keeps no golden set or reasoner of its own") {
  FILE* f = fopen("index.html", "rb");
  if (!f) return;  // run where there is no page: the page test checks it in the browser
  std::string html; char b[65536]; size_t k;
  while ((k = fread(b, 1, sizeof b, f)) > 0) html.append(b, k);
  fclose(f);
  // what it shows is read from the program the engine builds and runs: the store's own reads, through meaning.js
  OK(contains(html, "from './meaning.js'"), "the page loads the engine through meaning.js");
  OK(contains(html, ".disasm()") && contains(html, ".ask(") && contains(html, ".path(") && contains(html, ".exportProgram()"), "the page reads the program with the store's own reads");
  OK(contains(html, "persist: null"), "the page's store lives in memory: nothing it is given is kept");
  // the golden set is the engine's (above); the page has none, in JavaScript or otherwise
  OK(!contains(html, "golden.js") && !contains(html, "reason('golden'") && !contains(html, "reason('demo')"), "no golden set or demo in the page");
}

}  // namespace golden_test
