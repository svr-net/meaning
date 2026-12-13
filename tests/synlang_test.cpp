// The .syn source language (src/formats.cpp: its parser and lowering; src/synlang.cpp: syn.compile and syn.check). Included by
// tests/run.cpp after the reasoner's suite, whose helpers it uses.
namespace synlang_test {
using namespace check;
using reason_test::Steps;
using reason_test::run;
using reason_test::re;
using reason_test::an;
using reason_test::ing;
using reason_test::field;
using reason_test::operator+;

// A program, its text and its JSON argument for syn.compile and syn.check.
std::string arg(const std::string& text, const std::string& ref = "", const std::string& sources = "") {
  return "{\"text\":" + quote(text) + (ref.empty() ? "" : ",\"ref\":" + quote(ref)) + (sources.empty() ? "" : ",\"sources\":" + sources) + "}";
}
// The demo's sources as they stand (each ref's latest text): what a what-if's edit lines edit.
std::string demo_sources() {
  std::map<std::string, std::string> latest;
  for (auto& s : demo_ingest()) latest[s[1]] = s[4];
  std::string o = "{";
  for (auto& [r, t] : latest) o += (o.size() > 1 ? "," : "") + quote(r) + ":" + quote(t);
  return o + "}";
}
J texts(const J& r) { J o = arr(); for (const char* k : {"claims", "decisions", "caveats"}) for (auto& c : at(r, k).a) o.a.push_back(at(c, "claim")); return o; }
J stmt(const J& r, const std::string& text) {
  for (const char* k : {"claims", "decisions", "caveats"}) for (auto& c : at(r, k).a) if (S(c, "claim") == text) return c;
  return J();
}

TEST("syn: each knowledge line is one statement, read as the rule builder words it, cited at its line, with the line's entities and scope") {
  const std::string src =
      "program checkout @ \"Lab Ops\"   # the program's name, and its workspace\n"
      "date 2025-03-01\n"
      "entity checkout : service \"Checkout Service\"\n"
      "entity probe : tool \"Probe\"\n"
      "\n"
      "rule   latency(checkout) <= 300 ms\n"
      "rule   \"error rate\"(\"Payment Gateway\") < 4% where region = US   # the US SLO\n"
      "budget p99_TTFT(\"Llama Server\") <= 200 ms headroom 10%\n"
      "floor  eval_score(\"Llama Server\") >= 0.95\n"
      "claim  depends_on(checkout, \"Ledger DB\")\n"
      "claim  not uses(checkout, probe) conf 0.7\n"
      "decide cache_TTL(checkout) = 30 minutes where env = staging\n"
      "rule   checkout <= 1,000 ms\n"
      "claim  throughput(probe) = 1,200 tokens/s where phase = decode, client = mobile\n"
      "whatif slower\n"
      "  claim latency(checkout) = 450 ms\n"
      "ask impact(checkout)\n";
  const J r = an(src, "rules/checkout.syn");
  EQS(S(r, "source.format"), "syn");
  EQS(S(r, "source.workspace"), "lab-ops");
  EQS(S(r, "source.applies"), "2025-03-01");
  EQ(at(r, "warnings"), "[]");
  // Knowledge lines only: the what-if's line and the question state nothing.
  EQ(texts(r), "['Latency of Checkout Service must not exceed 300 ms.', 'Error rate of Payment Gateway must stay below 4% in US.',"
               " 'The p99 TTFT budget for Llama Server is 200 ms with 10% headroom.', 'The minimum eval score for Llama Server is 0.95.',"
               " 'Checkout Service depends on Ledger DB.', 'Checkout Service does not use Probe.', 'Checkout Service must not exceed 1,000 ms.',"
               " 'Throughput of Probe is 1,200 tokens/s during decode on mobile clients.',"
               " 'We decided to set the cache TTL of Checkout Service to 30 minutes in staging.']");
  // Each cites its line's bytes (without its indent or comment).
  for (const char* k : {"claims", "decisions"})
    for (auto& c : at(r, k).a) {
      const size_t off = (size_t)D(c, "provenance.offset"), len = (size_t)D(c, "provenance.length");
      const std::string line = src.substr(off, len);
      OK(re(line, "^(rule|budget|floor|claim|decide) ") && line.back() != ' ' && line.find('#') == std::string::npos, line);
      EQN(D(c, "provenance.line"), 1 + (double)std::count(src.begin(), src.begin() + (long)off, '\n'), line);
      EQJ(at(c, "origin"), obj({{"syn", str(line.substr(0, line.find(' ')))}}), line);
    }
  const J err = stmt(r, "Error rate of Payment Gateway must stay below 4% in US.");
  EQS(S(err, "modality"), "rule"); EQ(at(err, "scope"), "{ region: 'US' }"); EQ(at(err, "tags"), "['Payment Gateway']");
  EQS(S(err, "quantities.0.comparator"), "<"); EQS(S(err, "quantities.0.about"), "error_rate");
  EQN(D(err, "confidence"), 0.9);  // as a structured source's
  const J bud = stmt(r, "The p99 TTFT budget for Llama Server is 200 ms with 10% headroom.");
  EQ(at(bud, "budget"), "{ kind: 'cap', metric: 'ttft', stat: 'p99', margin_pct: 10, quantity: '200 ms' }");
  EQS(S(stmt(r, "The minimum eval score for Llama Server is 0.95."), "budget.kind"), "floor");
  EQN(D(stmt(r, "Checkout Service does not use Probe."), "confidence"), 0.7);  // its own conf
  EQ(at(stmt(r, "Throughput of Probe is 1,200 tokens/s during decode on mobile clients."), "scope"), "{ client: 'mobile', phase: 'decode' }");
  EQ(at(stmt(r, "We decided to set the cache TTL of Checkout Service to 30 minutes in staging."), "scope"), "{ environment: 'staging' }");
  EQS(S(stmt(r, "We decided to set the cache TTL of Checkout Service to 30 minutes in staging."), "modality"), "decided");
  // Relations are the line's, entities its names (typed as declared where the name says no type).
  EQ(map(at(r, "relationships"), [](const J& x) { return str(S(x, "subject") + " " + S(x, "predicate") + " " + S(x, "object") + " " + S(x, "polarity")); }),
     "['Checkout Service depends_on Ledger DB positive', 'Checkout Service uses Probe negative']");
  EQ(map(at(r, "entities"), [](const J& e) { return str(S(e, "name") + ":" + S(e, "type")); }),
     "['Checkout Service:service', 'Ledger DB:datastore', 'Llama Server:service', 'Payment Gateway:service', 'Probe:tool']");
  // In main, a program says no workspace.
  OK(!has(an("program p @ main\nrule latency(\"X\") <= 3 ms\n", "p.syn"), "source.workspace"));
  EQS(S(an("workspace inference\nrule latency(\"X\") <= 3 ms\n", "p.syn"), "source.workspace"), "inference");
}

TEST("syn: a source is .syn by its ref, or by a first line `program NAME`; prose and other formats are not") {
  EQS(S(an("rule latency(\"X\") <= 3 ms\n", "rules/x.syn"), "source.format"), "syn");
  EQS(S(an("# limits\n\nprogram limits\nrule latency(\"X\") <= 3 ms\n", "notes"), "source.format"), "syn");
  EQS(S(an("program limits @ lab\nrule latency(\"X\") <= 3 ms\n"), "source.format"), "syn");
  EQS(S(an("rule latency(\"X\") <= 3 ms\n", "notes"), "source.format"), "text");
  EQS(S(an("Program review: latency of X must not exceed 3 ms.\n", "notes"), "source.format"), "text");
  EQS(S(an("program the new cache today\nIt went well.\n", "notes"), "source.format"), "text");
}

TEST("syn: a line the compiler refuses states nothing; the record warns at it, and syn.compile names every problem at its line") {
  const std::string src =
      "rule latency(nobody) <= 3 ms\n"                         // 1 unknown entity
      "budget latency(\"X\") >= 3 ms\n"                         // 2 a budget is a cap
      "floor latency(\"X\") <= 3 ms\n"                          // 3 a floor is a minimum
      "claim latency(\"X\") <= 3 ms\n"                          // 4 a claim states a figure
      "rule latency(\"X\") = 3 ms\n"                            // 5 a rule bounds
      "claim knows(\"A\", \"B\")\n"                             // 6 unknown relation
      "rule latency(\"X\") <= 3 ms where planet = Mars\n"       // 7 unknown scope key
      "rule latency(\"X\") <= 3 ms headroom 5%\n"               // 8 headroom is a budget's
      "rule latency(\"X\" <= 3 ms\n"                            // 9 expected , or )
      "rule latency(\"X) <= 3 ms\n"                             // 10 an open string
      "  rule latency(\"X\") <= 3 ms\n"                         // 11 indented outside a whatif
      "maybe latency(\"X\") <= 3 ms\n"                          // 12 unknown line
      "claim not latency(\"X\") = 3 ms\n"                       // 13 not denies a relation
      "rule latency(\"X\") <= ms\n"                             // 14 a number
      "entity x \"X\"\nentity x \"Y\"\n"                        // 15-16 declared twice
      "whatif w\n"                                              // 17 changes nothing
      "whatif d\n  drop rule latency(\"Q\") <= 3 ms\n"          // 18-19 drop: no such line
      "ask reset\n"                                             // 20 not a question
      "ask merge(\"x\")\n"                                      // 21 not a question
      "expect whatif nope mergeable\n"                          // 22 no such what-if
      "expect impact(\"X\").length >= many\n"                   // 23 not a literal
      "expect impact(\"X\") < \"a\"\n"                          // 24 < compares numbers
      "claim latency(\"X\") = 3 ms conf 2\n"                    // 25 a confidence
      "rule latency(\"OK\") <= 3 ms\n";                         // 26 fine
  const J r = an(src, "bad.syn");
  EQ(texts(r), "['Latency of OK must not exceed 3 ms.']");
  EQ(map(at(r, "warnings"), [](const J& w) { return at(w, "provenance.line"); }), "[1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 16, 25]");
  EQS(S(r, "warnings.0.type"), "syn_error");
  OK(re(S(r, "warnings.0.values.0"), "^unknown entity nobody"), js(at(r, "warnings.0")));
  const J c = parse(reason_impl("syn.compile", arg(src, "bad")));
  EQ(at(c, "ok"), "false");
  EQS(S(c, "ref"), "bad.syn");
  const std::vector<std::pair<int, const char*>> want = {
      {1, "unknown entity nobody: declare it"}, {2, "a budget is a cap: write <="}, {3, "a floor is a minimum: write >="},
      {4, "claim states a figure: write =, or state a bound with rule"}, {5, "a rule bounds a figure: write <=, >=, < or >"},
      {6, "unknown relation knows \\(depends_on, supersedes"}, {7, "unknown scope key planet"}, {8, "headroom belongs to a budget"},
      {9, "expected , or \\) at \"<=\""}, {10, "a string is not closed"}, {11, "an indented line belongs to a whatif block"},
      {12, "unknown line: a .syn line starts with program"}, {13, "not denies a relation"}, {14, "expected a number at \"ms\""},
      {16, "entity x is already declared"}, {17, "whatif w changes nothing"}, {19, "drop: no line of the program states this"},
      {20, "reset is not a question"}, {21, "merge is not a question"}, {22, "no whatif nope in this program"},
      {23, "expected a value to compare with"}, {24, "< compares numbers"}, {25, "a confidence is from 0 to 1"}};
  EQN(at(c, "issues").a.size(), want.size(), js(at(c, "issues")));
  for (size_t i = 0; i < want.size() && i < at(c, "issues").a.size(); i++) {
    const J& is = at(c, "issues").a[i];
    EQN(D(is, "line"), want[i].first, js(is));
    OK(re(S(is, "message"), want[i].second), js(is));
  }
  // syn.check checks nothing while the program has a problem.
  const J k = parse(reason_impl("syn.check", arg(src)));
  EQ(at(k, "checked"), "false"); EQ(at(k, "ok"), "false");
  OK(re(S(k, "summary"), "^23 problem\\(s\\): nothing was checked\\.$"), S(k, "summary"));
}

TEST("syn: the rule builder writes .syn that reads back as its sentence, for every template and for values that need quotes") {
  run({});  // main, as the builder sees it
  const J tpl = parse(reason_impl("rule.templates", ""));
  OK(tpl.a.size() >= 9);
  for (auto& t : tpl.a) {
    const J b = parse(reason_impl("rule.build", js(t)));
    const std::string syn = S(t, "syn");
    OK(re(syn, S(t, "workspace") == "main" ? "^(rule|budget|floor) " : "^workspace [a-z]+\\n(rule|budget|floor) "), syn);
    const J c = parse(reason_impl("syn.compile", arg(syn)));
    EQ(at(c, "issues"), "[]", syn);
    EQS(S(c, "statements.0.reading"), S(b, "text"), syn);
    EQS(S(c, "statements.0.syn"), S(b, "syn"), syn);
  }
  const std::vector<std::pair<std::string, std::string>> fields = {
      {R"({"entity":"Edge \"East\" Proxy","metric":"p99_latency","bound":"below","value":"80","unit":"ms","region":"us east"})",
       R"(rule "p99_latency"("Edge \"East\" Proxy") < 80 ms where region = "us east")"},
      {R"({"entity":"Router","metric":"decode throughput","bound":"above","value":"1,000","unit":"requests per second","client":"mobile"})",
       R"(rule decode_throughput("Router") > 1,000 requests per second where client = mobile)"},
      {R"({"entity":"Ledger DB","metric":"availability","bound":"min","value":"99.9","unit":"%","env":"prod"})",
       R"(rule availability("Ledger DB") >= 99.9% where env = prod)"},
      {R"({"entity":"GPU Pool","metric":"memory","bound":"budget","value":"24","unit":"GB #1","headroom":"5","phase":"where"})",
       R"(budget memory("GPU Pool") <= 24 "GB #1" headroom 5% where phase = "where")"},
      {R"({"entity":"Payment Gateway","metric":"","bound":"max","value":"3","unit":"%"})", R"(rule "Payment Gateway" <= 3%)"}};
  for (auto& [f, line] : fields) {
    const J b = parse(reason_impl("rule.build", f));
    EQS(S(b, "syn"), line);
    const J c = parse(reason_impl("syn.compile", arg(S(b, "source"))));
    EQ(at(c, "issues"), "[]", line);
    EQS(S(c, "statements.0.reading"), S(b, "text"), line);
  }
  // The builder stores its rule as .syn, at rules/<entity>-<metric>.syn.
  const J b = parse(reason_impl("rule.build", fields[2].first));
  EQS(S(b, "ref"), "rules/ledger-db-availability.syn");
  EQS(S(b, "source"), "rule availability(\"Ledger DB\") >= 99.9% where env = prod\n");
  EQS(S(b, "text"), "Availability of Ledger DB must be at least 99.9% in prod.");
}

TEST("syn: check runs a program on a copy of the knowledge: the merge gate, its bounds, its what-ifs, its questions and its expects; nothing is stored") {
  const std::string src =
      "program checkout\n"
      "rule cache_TTL(\"Checkout Service\") <= 20 minutes\n"
      "rule latency(\"Checkout Service\") <= 300 ms\n"
      "\n"
      "whatif raise_ttl \"Raise the reviewed TTL\"\n"
      "  decide cache_TTL(\"Checkout Service\") = 30 minutes\n"
      "whatif tighter \"A 15-minute cap\"\n"
      "  rule cache_TTL(\"Checkout Service\") <= 15 minutes      # replaces the 20-minute cap: same kind, metric, entity, scope\n"
      "whatif no_cap\n"
      "  drop rule cache_TTL(\"Checkout Service\") <= 20 minutes\n"
      "whatif marcus30\n"
      "  edit demo/cache \"a 10-minute Redis cache\" -> \"a 30-minute Redis cache\"\n"
      "\n"
      "ask \"What depends on Ledger DB?\"\n"
      "ask impact(\"Ledger DB\").*.entity\n"
      "expect program blocked\n"
      "expect whatif raise_ttl blocked\n"
      "expect whatif no_cap mergeable\n"
      "expect whatif marcus30.mergeable = false\n"
      "expect whatif tighter.resolved.length = 1\n"
      "expect impact(\"Ledger DB\").*.entity has ['Payment Gateway', \"Checkout Service\"]\n"
      "expect impact(\"Ledger DB\").*.entity lacks \"Ledger DB\"\n"
      "expect \"What depends on Ledger DB?\" has \"Archive Job\"\n"
      "expect impact(\"Ledger DB\").length = 3\n"
      "expect rule_violations().count >= 4\n"
      "expect impact(\"Ledger DB\").length != 3\n";  // fails
  Steps G = demo_ingest();
  const auto o = reason_test::tail(run(G + Steps{{"rule_violations"}, {"stats"}, {"syn.check", arg(src, "rules/checkout", demo_sources())}, {"rule_violations"}, {"stats"}}), G.size());
  const J& k = o[2];
  EQ(at(k, "checked"), "true");
  EQ(at(k, "ok"), "false");  // one expect fails
  EQS(S(k, "ref"), "rules/checkout.syn");
  EQS(S(k, "summary"), "Blocked: introduces 1; 2 bound(s), 1 definite breach(es), 0 possible; 4 what-if(s), 3 blocked; 2 question(s); expects 10 passed, 1 failed.");
  // The gate: the reviewed 30-minute TTL breaks the new 20-minute cap; Marcus's 10 minutes are within it.
  EQ(at(k, "program.mergeable"), "false");
  EQ(map(at(k, "program.introduced"), [](const J& v) { return arr({at(v, "type"), at(v, "certainty"), at(v, "statement.text")}); }),
     "[['rule_violation', 'definite', 'We will set the cache TTL to 30 minutes for Checkout Service.']]");
  EQN(D(k, "program.statements"), 2);
  EQ(map(at(k, "rules"), [](const J& x) { return arr({at(x, "line"), at(x, "bound"), at(x, "definite"), field(at(x, "breaks"), "statement.text"), field(at(x, "holds"), "statement.text")}); }),
     "[[2, true, 1, ['We will set the cache TTL to 30 minutes for Checkout Service.'], ['Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.']],"
     " [3, true, 0, [], ['Latency of Checkout Service is now 250 ms.']]]");
  // What-ifs: each on its own fork of the checked knowledge.
  EQ(map(at(k, "results.whatifs"), [](const J& w) { return arr({at(w, "name"), at(w, "mergeable"), number((double)at(w, "introduced").a.size()), number((double)at(w, "resolved").a.size()), field(at(w, "changes"), "change")}); }),
     "[['raise_ttl', false, 2, 0, ['added [We decided to set the cache TTL of Checkout Service to 30 minutes.]']],"
     " ['tighter', false, 1, 1, ['modified [Cache TTL of Checkout Service must not exceed 20 minutes. -> Cache TTL of Checkout Service must not exceed 15 minutes. (value 20 -> 15)]']],"
     " ['no_cap', true, 0, 1, ['removed [Cache TTL of Checkout Service must not exceed 20 minutes.]']],"
     " ['marcus30', false, 2, 0, ['modified [Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service. -> Decision: Marcus is shipping a 30-minute Redis cache for Checkout Service. (value 10 -> 30)]']]]");
  // Questions: a question's answer is its words; an op's answer is what its path picks.
  OK(re(S(k, "results.asks.0.answer"), "^Changing Ledger DB affects: Payment Gateway"), S(k, "results.asks.0.answer"));
  EQ(at(k, "results.asks.1.answer"), "['Payment Gateway', 'Checkout Service', 'Archive Job']");
  EQ(map(at(k, "results.expects"), [](const J& x) { return at(x, "pass"); }), "[true, true, true, true, true, true, true, true, true, true, false]");
  EQ(at(k, "results.expects.10.got"), "3");
  EQN(D(k, "passed"), 10); EQN(D(k, "failed"), 1);
  // Nothing was stored: the knowledge is as it was.
  EQJ(o[3], o[0]);
  EQJ(o[4], o[1]);
  // An edit needs its source's text: without it, nothing is checked.
  const J m = parse(reason_impl("syn.check", arg("whatif w\n  edit demo/cache \"x\" -> \"y\"\n")));
  EQ(at(m, "checked"), "false");
  OK(re(S(m, "issues.0.message"), "^edit demo/cache: its text was not given"), js(at(m, "issues")));
  const J n = parse(reason_impl("syn.check", arg("whatif w\n  edit demo/cache \"no such words\" -> \"y\"\n", "", demo_sources())));
  EQ(at(n, "ok"), "false");
  EQS(S(n, "issues.0.message"), "edit demo/cache: \"no such words\" is not in its text");
}

TEST("syn: the one-click hypotheses written as .syn what-ifs meet the verdicts the counterfactual op gives, each on its own fork") {
  const J ps = parse(reason_impl("presets", ""));
  std::string src = "program hypotheses\n";
  for (auto& p : ps.a) {
    OK(re(S(p, "syn"), "^whatif [a-z0-9-]+ \"[^\"]+\"\\n  edit [a-z/]+ \"[^\\n]*\" -> \"[^\\n]*\"\\nexpect whatif [a-z0-9-]+ (blocked|mergeable)\\n$"), S(p, "syn"));
    src += S(p, "syn");
  }
  Steps G = demo_ingest();
  Steps q;
  for (auto& p : ps.a) q.push_back({"counterfactual", "preset:" + S(p, "id")});
  q.push_back({"syn.check", arg(src, "", demo_sources())});
  const auto o = reason_test::tail(run(G + q), G.size());
  const J& k = o.back();
  EQ(at(k, "ok"), "true", S(k, "summary"));
  EQN(D(k, "passed"), (double)ps.a.size()); EQN(D(k, "failed"), 0);
  for (size_t i = 0; i < ps.a.size(); i++) {
    const J& w = at(k, "results.whatifs").a[i];
    EQS(S(w, "name"), S(ps.a[i], "id"));
    EQJ(at(w, "mergeable"), at(o[i], "mergeable"), S(w, "name"));
    EQJ(field(at(w, "introduced"), "type"), field(at(o[i], "introduced"), "type"), S(w, "name"));
    EQJ(field(at(w, "resolved"), "type"), field(at(o[i], "resolved"), "type"), S(w, "name"));
  }
  EQ(map(at(k, "results.whatifs"), [](const J& w) { return arr({at(w, "name"), at(w, "mergeable")}); }),
     "[['cache-ttl-30m', false], ['cache-ttl-10m', true], ['retract-skew', true], ['billing-cycle', false], ['ttft-breach', false], ['router-loop', false], ['scope-error-rate', true]]");
}

TEST("syn: a program's questions run in its workspace, on its own copy, outside an engine session's routing") {
  Steps G = demo_ingest();
  run(G);
  const std::string src = "workspace inference\nbudget p99_TTFT(\"Llama Server\") <= 240 ms\nask budgets\nexpect budgets().count >= 2\n";
  const std::string classical = reason_impl("syn.check", arg(src));
  const J c = parse(classical);
  EQ(at(c, "ok"), "true", S(c, "summary"));
  EQS(S(c, "workspace"), "inference");
  // The TTFT figures (the p99 of 230 ms, the mean of 180 ms) are within 240 ms; the inference workspace's budgets include the program's.
  EQ(map(at(c, "rules"), [](const J& x) { return arr({at(x, "definite"), field(at(x, "holds"), "statement.text")}); }),
     "[[0, ['Mean TTFT of Llama Server is 180 ms on online traffic.', 'The p99 TTFT of Llama Server is 230 ms.']]]");
  OK(re(js(at(c, "results.asks.0.answer")), "The p99 TTFT budget for Llama Server is 240 ms\\."), js(at(c, "results.asks.0.answer")));
  EQS(S(parse(reason_impl("workspace", "")), "active"), "main");  // the caller's workspace is as it was
  // In a parity session, syn.check is not routed, and neither are its questions: the session counts none of them.
  const J b = parse(reason_impl("engine.begin", engine_test::spec("parity", {{"conflicts", ""}})));
  EQS(S(b, "mode"), "parity");
  const double before = D(parse(reason_impl("engine.status", "")), "ops");
  EQS(reason_impl("syn.check", arg(src)), classical);
  EQN(D(parse(reason_impl("engine.status", "")), "ops"), before);
  reason_impl("engine.end", "");
}

// ---- typed terms and structural identity (step 5) ----
J terms_of(const std::string& text, const std::string& ref = "t") { return parse(reason_impl("syn.terms", arg(text, ref))); }
J term_where(const J& r, const std::string& text) { for (auto& s : at(r, "statements").a) if (S(s, "text") == text) return s; return J(); }

TEST("syn: typed terms: a statement's predicate and arguments, its tier, and keys made of its parts: one id however it is worded, one slot per figure") {
  // Every version of the demo: half its statements are the canonical sentences of their terms.
  long tiers[4] = {0, 0, 0, 0};
  for (auto& s : demo_ingest()) {
    const J r = terms_of(s[4], s[1]);
    tiers[0] += (long)D(r, "summary.exact"); tiers[1] += (long)D(r, "summary.typed"); tiers[2] += (long)D(r, "summary.partial"); tiers[3] += (long)D(r, "summary.prose");
  }
  EQS(std::to_string(tiers[0]) + " " + std::to_string(tiers[1]) + " " + std::to_string(tiers[2]) + " " + std::to_string(tiers[3]), "30 5 15 14");
  // A figure: exact, its metric as worded; another wording of it is the same statement (one id), another value the same slot.
  const J a = term_where(terms_of("Latency of Checkout Service is 200 ms."), "Latency of Checkout Service is 200 ms.");
  EQ(arr({at(a, "tier"), at(a, "term.predicate"), at(a, "term.args"), at(a, "term.attribute"), at(a, "term.metric"), at(a, "term.value"), at(a, "term.unit"), at(a, "term.comparator")}),
     "['exact', 'value', ['Checkout Service'], 'latency', 'latency', 0.2, 's', '=']");
  OK(re(S(a, "term.keys.id"), "^[0-9a-f]{12}$"), S(a, "term.keys.id"));
  EQS(S(a, "term.keys.id"), "483c5fb8ba9e");  // the key function and the vocabulary's version: a change shows here
  const J b = term_where(terms_of("Checkout Service latency is 200 ms."), "Checkout Service latency is 200 ms.");
  const J c = term_where(terms_of("Checkout Service latency is 250 ms."), "Checkout Service latency is 250 ms.");
  EQS(S(b, "tier"), "typed");
  EQS(S(b, "term.keys.id"), S(a, "term.keys.id"));
  OK(S(c, "term.keys.id") != S(a, "term.keys.id"));
  EQS(S(c, "term.keys.slot"), S(a, "term.keys.slot"));
  // A scope is part of the slot: a figure in US is not one in EU.
  EQ(at(term_where(terms_of("Error rate of Payment Gateway is 5% in US."), "Error rate of Payment Gateway is 5% in US."), "term.scope"), "'region=US'");
  OK(S(term_where(terms_of("Error rate of Payment Gateway is 5% in US."), "Error rate of Payment Gateway is 5% in US."), "term.keys.slot") !=
     S(term_where(terms_of("Error rate of Payment Gateway is 5% in EU."), "Error rate of Payment Gateway is 5% in EU."), "term.keys.slot"));
  // A relation: a .syn line and the same sentence in prose are one statement; its denial is another in the same slot.
  const J r1 = term_where(terms_of("Checkout Service depends on Payment Gateway."), "Checkout Service depends on Payment Gateway.");
  const J r2 = at(terms_of("claim depends_on(\"Checkout Service\", \"Payment Gateway\")\n", "x.syn"), "statements.0");
  const J r3 = term_where(terms_of("Checkout Service does not depend on Payment Gateway."), "Checkout Service does not depend on Payment Gateway.");
  EQ(arr({at(r1, "tier"), at(r1, "term.predicate"), at(r1, "term.args"), at(r2, "tier")}), "['exact', 'depends_on', ['Checkout Service', 'Payment Gateway'], 'exact']");
  EQS(S(r2, "term.keys.id"), S(r1, "term.keys.id"));
  EQ(arr({at(r3, "tier"), at(r3, "term.negation")}), "['exact', 'not']");
  OK(S(r3, "term.keys.id") != S(r1, "term.keys.id"));
  EQS(S(r3, "term.keys.slot"), S(r1, "term.keys.slot"));
  // Budgets and floors as the rule builder words them; a budget's headroom is a part of it.
  const J bu = term_where(terms_of("The p99 TTFT budget for Llama Server is 200 ms with 10% headroom."), "The p99 TTFT budget for Llama Server is 200 ms with 10% headroom.");
  EQ(arr({at(bu, "term.predicate"), at(bu, "term.attribute"), at(bu, "term.stat"), at(bu, "term.value")}), "['budget', 'ttft', 'p99', 0.2]");
  OK(S(bu, "term.keys.id") != S(term_where(terms_of("The p99 TTFT budget for Llama Server is 200 ms with 20% headroom."), "The p99 TTFT budget for Llama Server is 200 ms with 20% headroom."), "term.keys.id"));
  const J fl = term_where(terms_of("The minimum eval score for Llama Server is 0.92."), "The minimum eval score for Llama Server is 0.92.");
  EQ(arr({at(fl, "tier"), at(fl, "term.predicate"), at(fl, "term.metric")}), "['exact', 'floor', 'eval score']");
  // What a term does not say stays as words: partial, with them; a sentence with no figure or relation is prose.
  const J p = term_where(terms_of("Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service."), "Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.");
  EQ(arr({at(p, "tier"), at(p, "term.predicate"), at(p, "rest")}), "['partial', 'decide', ['cache', 'decision', 'shipping']]");
  EQ(at(term_where(terms_of("Report Tool is deprecated."), "Report Tool is deprecated."), "tier"), "'prose'");
}

TEST("syn: schema: the knowledge's entities by type and attributes by unit, its tiers, and the figures that disagree whatever their wording") {
  const J s = run(demo_ingest() + Steps{{"syn.schema"}}).back();
  EQ(at(s, "tiers"), "{ statements: 33, exact: 17, typed: 3, partial: 5, prose: 8, unknown: 0 }");
  EQ(map(filter(at(s, "entities"), [](const J& e) { return !S(e, "type").empty(); }), [](const J& e) { return arr({at(e, "name"), at(e, "type")}); }),
     "[['Archive Job', 'job'], ['Checkout Service', 'service'], ['Ledger DB', 'datastore'], ['Marcus', 'person'], ['Metrics Pipeline', 'job'], ['PCI-DSS', 'standard'], "
     "['Payment Gateway', 'service'], ['Priya', 'person'], ['Report Tool', 'application'], ['Retention Policy', 'policy'], ['Security', 'team'], ['Team Alpha', 'team'], "
     "['Team Beta', 'team']]");
  EQ(map(at(s, "attributes"), [](const J& a) { return arr({at(a, "attribute"), field(at(a, "units"), "unit"), at(a, "clash")}); }),
     "[['availability', ['%'], false], ['error_rate', ['%'], false], ['latency', ['s'], false], ['ttl', ['s'], false]]");
  // The demo's one disagreeing figure is worded alike, so the conflict scan meets it too.
  EQ(map(at(s, "disagreements"), [](const J& d) { return arr({at(d, "attribute"), at(d, "entity"), at(d, "pairs"), at(d, "found"), field(at(d, "statements"), "statement.text")}); }),
     "[['latency', 'Checkout Service', 1, 1, ['Latency of Checkout Svc is 450 ms.', 'Latency of Checkout Service is now 250 ms.']]]");
  // Four wordings of one figure: every pair disagrees; the scan, which meets statements by their wording, finds one of six.
  Steps four;
  const char* w[] = {"Latency of Checkout Service is 200 ms.", "Checkout Service latency is 250 ms.", "The latency of Checkout Service is 300 ms.", "Latency of Checkout Service is 450 ms."};
  for (int i = 0; i < 4; i++) four.push_back({"ingest", std::string(1, (char)('a' + i)), "c" + std::to_string(i + 1), std::to_string(1736467200 + i * 86400), w[i]});
  const J f = run(four + Steps{{"syn.schema"}}).back();
  EQ(arr({at(f, "pairs"), at(f, "found_by_wording"), at(f, "found_by_structure_only")}), "[6, 1, 5]");
  // A unit clash: one attribute in two dimensions.
  const J u = run(Steps{{"ingest", "u", "c1", "1736467200", "Latency of Checkout Service is 200 ms. Latency of Payment Gateway is 3%."}, {"syn.schema"}}).back();
  EQ(map(at(u, "attributes"), [](const J& a) { return arr({at(a, "attribute"), field(at(a, "units"), "unit"), at(a, "clash")}); }), "[['latency', ['%', 's'], true]]");
}

TEST("syn: structural keys mix a few words where the text's hash takes a multiply per byte; exact statements' hashes measured") {
  // The demo's typed statements: their texts and terms.
  std::vector<std::string> texts;
  std::vector<term::Term> terms;
  std::string before, after;
  for (auto& s : demo_ingest()) {
    const std::string rec = analyze_impl(s[4], s[1]);
    KB k;
    add_record(k, parse(rec), "m", 0);
    const term::EdgesOf eo = term::edges_of(k);
    std::map<std::string, std::string> exact;  // statement id -> its metric as worded
    for (auto& f : k.facts) {
      term::Term t;
      std::vector<std::string> rest;
      const std::string tier = term::tier_of(f, eo, t, rest);
      if (!t.kind.empty()) { texts.push_back(f.text); terms.push_back(t); }
      if (tier == "exact") exact[f.id] = t.metric;
    }
    // Its statement table without the hashes an exact statement's term gives (its wording token, skeleton, about-words).
    J tl = parse(textless_record(rec, 12));
    before += jstr(tl);
    for (auto& sec : tl.o)
      for (auto& c : sec.second.a) {
        if (c.t != 'o' || !exact.count(S(c, "id"))) continue;
        const std::string m = exact[S(c, "id")];
        c.o.erase(std::remove_if(c.o.begin(), c.o.end(), [](const std::pair<std::string, J>& kv) { return kv.first == "claim" || kv.first == "features"; }), c.o.end());
        c.o.push_back({"term", str(m)});
      }
    after += jstr(tl);
  }
  EQN(terms.size(), 50);
  const size_t b = mm::z::deflate(before).size(), a = mm::z::deflate(after).size();
  OK(a < b);
  printf("# syn tables: the demo's statement tables deflated %zu B; without the exact statements' hashes %zu B (%.1f%% less)\n", b, a, 100.0 * (double)(b - a) / (double)b);
  // Timed: FNV-1a 64 over each text (what a wording token costs), a key from the term's parts, and a key from parts already
  // interned (each part hashed once).
  std::vector<std::array<uint64_t, 10>> interned;
  for (auto& t : terms) interned.push_back({term::part(t.kind), term::part(t.attr), term::part(t.stat), term::part(t.value), term::part(t.unit), term::part(t.cmp),
                                            term::part(t.scope), term::part(t.neg), term::part(t.args[0]), term::part(t.args.size() > 1 ? t.args[1] : "")});
  const int N = 4000;
  volatile uint64_t sink = 0;
  auto ns = [&](auto f) {
    const auto t0 = std::chrono::steady_clock::now();
    for (int r = 0; r < N; r++) f();
    return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / ((double)N * (double)terms.size());
  };
  const double fnv = ns([&] { for (auto& x : texts) { uint64_t h = 1469598103934665603ULL; for (unsigned char ch : x) h = (h ^ ch) * 1099511628211ULL; sink = sink ^ h; } });
  const double parts = ns([&] { for (auto& t : terms) sink = sink ^ term::key({&t.kind, &t.attr, &t.stat, &t.value, &t.unit, &t.cmp, &t.scope, &t.neg}, t.args); });
  const double ids = ns([&] { for (auto& p : interned) { uint64_t h = term::kSeed; for (uint64_t v : p) h = term::in(h, v); sink = sink ^ h; } });
  size_t chars = 0;
  for (auto& x : texts) chars += x.size();
  printf("# syn keys: %zu statements, %.0f bytes of text each: FNV-1a 64 of the text %.1f ns, a key from its parts %.1f ns, from interned parts %.1f ns\n", terms.size(),
         (double)chars / (double)texts.size(), fnv, parts, ids);
  OK(ids < fnv, "interned parts mix 10 words; the text takes a multiply per byte");
}

// syn.emit over a text.
J emit_of(const std::string& text, const std::string& ref = "t.md") { return parse(reason_impl("syn.emit", arg(text, ref))); }

TEST("syn: emit writes a text's statements as .syn: a typed line where its term fits, a text line where none does, each read back as the statement it states") {
  // Every version of the demo: each statement a line, and each line read back as the statement it states.
  long statements = 0, typed = 0, text = 0, verified = 0, lines = 0;
  for (auto& s : demo_ingest()) {
    const J e = emit_of(s[4], s[1]);
    statements += (long)D(e, "summary.statements"); typed += (long)D(e, "summary.typed"); text += (long)D(e, "summary.text");
    verified += (long)D(e, "summary.verified"); lines += (long)D(e, "summary.lines");
    const J c = parse(reason_impl("syn.compile", arg(S(e, "syn"), S(e, "ref"))));
    EQ(at(c, "issues"), "[]");
    OK(at(c, "ok").t == 'b' && at(c, "ok").d != 0, s[1]);
  }
  EQS(std::to_string(statements) + " " + std::to_string(typed) + " " + std::to_string(text) + " " + std::to_string(verified) + " " + std::to_string(lines), "64 34 30 64 64");
  // Relations and a figure, their entities declared once with their types, each line naming the text's line it states.
  const J a = emit_of("Date: 2025-01-10\nCheckout Service depends on Payment Gateway. Latency of Checkout Service is 200 ms.\nReport Tool is deprecated.", "demo/arch");
  EQS(S(a, "syn"),
      "# demo/arch as .syn (syn emit): 2 typed line(s), 1 text line(s), 0 question(s)\n"
      "program arch\n"
      "date 2025-01-10\n"
      "entity checkout_service : service \"Checkout Service\"\n"
      "entity payment_gateway : service \"Payment Gateway\"\n"
      "\n"
      "claim depends_on(checkout_service, payment_gateway) conf 0.8  # line 2\n"
      "claim latency(checkout_service) = 200 ms conf 0.8  # line 2\n"
      "text \"Report Tool is deprecated.\"  # line 3\n");
  EQ(map(at(a, "lines"), [](const J& l) { return arr({at(l, "line"), at(l, "source_line"), at(l, "form"), at(l, "tier")}); }),
     "[[7, 2, 'typed', 'exact'], [8, 2, 'typed', 'exact'], [9, 3, 'text', 'prose']]");
  // A typed line states the statement the text does, worded or not as the rule builder words it: the same term id.
  const J t = term_where(terms_of("Checkout Service latency is 200 ms."), "Checkout Service latency is 200 ms.");
  const J te = emit_of("Checkout Service latency is 200 ms.");
  OK(contains(S(te, "syn"), "\nclaim latency(checkout_service) = 200 ms conf 0.8  # line 1\n"), S(te, "syn"));
  const J back = at(terms_of(S(te, "syn"), "t.syn"), "statements.0");
  EQ(arr({at(back, "tier"), at(back, "text")}), "['exact', 'Latency of Checkout Service is 200 ms.']");
  EQS(S(back, "term.keys.id"), S(t, "term.keys.id"));
  // A relation keeps its scope; bounds, budgets and floors as their lines; the confidence the text gave.
  const J r = emit_of("Checkout Service does not use Redis on iOS clients. Latency of Checkout Service must not exceed 300 ms in EU. "
                      "The p99 TTFT budget for Llama Server is 200 ms with 10% headroom. The minimum eval score for Llama Server is 0.92.", "r.md");
  for (const char* l : {"claim not uses(checkout_service, redis) where client = iOS conf 0.8", "rule latency(checkout_service) <= 300 ms where region = EU conf 0.8",
                        "budget p99_ttft(llama_server) <= 200 ms headroom 10% where phase = prefill conf 0.8", "floor eval_score(llama_server) >= 0.92 conf 0.8"})
    OK(contains(S(r, "syn"), std::string("\n") + l + "  # line 1\n"), S(r, "syn"));
  EQ(arr({at(r, "summary.typed"), at(r, "summary.verified"), at(r, "summary.lines")}), "[4, 4, 4]");
  // What fits no line: a scope .syn has no key for, a partial term, prose; a question is an ask.
  const J p = emit_of("Availability of Ledger DB was 99.5% in H1 2025. Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service. What depends on Ledger DB?");
  OK(contains(S(p, "syn"), "\ntext \"Availability of Ledger DB was 99.5% in H1 2025.\"  # line 1\n"), S(p, "syn"));
  OK(contains(S(p, "syn"), "\ntext \"Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.\"  # line 1\n"), S(p, "syn"));
  OK(contains(S(p, "syn"), "\nask \"What depends on Ledger DB?\"  # line 1\n"), S(p, "syn"));
  EQ(arr({at(p, "summary.typed"), at(p, "summary.text"), at(p, "summary.asks"), at(p, "summary.verified"), at(p, "summary.lines")}), "[0, 2, 1, 3, 3]");
  // The short FineWeb-Edu documents: prose, every statement a text line read back as its words.
  long fs = 0, ft = 0, fv = 0, fl = 0;
  for (auto& [body, name] : read_fineweb()) {
    const J e = emit_of(body, "fineweb/" + name);
    fs += (long)D(e, "summary.statements"); ft += (long)D(e, "summary.typed"); fv += (long)D(e, "summary.verified"); fl += (long)D(e, "summary.lines");
  }
  EQS(std::to_string(fs) + " " + std::to_string(ft) + " " + std::to_string(fv == fl), "666 0 1");
}

TEST("syn: a text line is a statement in prose: read as a document's sentence is, its entities and relation from its words, cited at its line") {
  const J r = parse(analyze_impl("program p\ntext \"Checkout Service depends on Payment Gateway.\"\ntext \"Report Tool is deprecated, we think.\" conf 0.4\n", "p.syn"));
  EQ(texts(r), "['Checkout Service depends on Payment Gateway.', 'Report Tool is deprecated, we think.']");
  const J a = stmt(r, "Checkout Service depends on Payment Gateway.");
  EQ(arr({at(a, "confidence"), at(a, "origin"), at(a, "provenance.line"), at(a, "entity_ids")}), "[0.8, { syn: 'text' }, 2, ['checkout-service', 'payment-gateway']]");
  EQ(map(at(r, "relationships"), [](const J& x) { return arr({at(x, "subject"), at(x, "predicate"), at(x, "object")}); }), "[['Checkout Service', 'depends_on', 'Payment Gateway']]");
  EQ(at(stmt(r, "Report Tool is deprecated, we think."), "confidence"), "0.4");
  // What the parser refuses, at its line.
  const J c = parse(reason_impl("syn.compile", arg("program p\ntext\ntext \"a.\" conf 2\ntext \"a.\" extra\ntext \"\"\n")));
  EQ(map(at(c, "issues"), [](const J& i) { return arr({at(i, "line"), at(i, "message")}); }),
     "[[2, 'expected the statement\\'s \"words\" after text'], [3, 'a confidence is from 0 to 1'], [4, 'unexpected \"extra\"'], [5, 'expected the statement\\'s \"words\" after text']]");
}

// What an editor shows as a program is typed (syn.edit): the program the editor tests read, and one cursor's answers.
const char* kEdited =
    "program checkout\n"
    "entity cs : service \"Checkout Service\"\n"
    "entity ledger \"Ledger DB\"\n"
    "rule latency(cs) <= 300 ms   # the SLO\n"
    "claim depends_on(cs, ledger)\n"
    "text \"Checkout Service calls Payment Gateway, we think.\"\n"
    "rule latency(svc) <= 3 ms\n"
    "claim uses(\"\xF0\x9F\x93\xA6 Store\", nope)\n"  // a character of 4 bytes is 2 UTF-16 columns
    "whatif tighter \"a 200 ms cap\"\n"
    "  rule latency(cs) <= 200 ms\n"
    "  drop claim depends_on(cs, ledger)\n"
    "ask impact(ledger).*.entity\n"
    "expect whatif tighter blocked\n"
    "expect impact(ledger).*.entity has [\"Checkout Service\"]\n";
J edit_at(const std::string& text, int line, int ch) {
  return at(parse(reason_impl("syn.edit", "{\"text\":" + quote(text) + ",\"at\":{\"line\":" + std::to_string(line) + ",\"character\":" + std::to_string(ch) + "}}")), "at");
}
J labels(const J& a) { return map(at(a, "completions.items"), [](const J& c) { return at(c, "label"); }); }

TEST("syn: edit reads a program as it is typed: each line's reading, term and tier, every problem at its token, the symbols and where each is used") {
  const J e = parse(reason_impl("syn.edit", arg(kEdited, "rules/checkout")));
  EQ(arr({at(e, "ref"), at(e, "name"), at(e, "workspace"), at(e, "ok"), at(e, "at")}), "['rules/checkout.syn', 'checkout', 'main', false, null]");
  EQ(map(at(e, "lines"), [](const J& l) { return arr({at(l, "line"), at(l, "kind"), at(l, "ok")}); }),
     "[[1, 'program', true], [2, 'entity', true], [3, 'entity', true], [4, 'rule', true], [5, 'claim', true], [6, 'text', true], [7, 'rule', false], [8, 'claim', false],"
     " [9, 'whatif', true], [10, 'rule', true], [11, 'drop', true], [12, 'ask', true], [13, 'expect', true], [14, 'expect', true]]");
  // A statement of the program: its reading, and its term and tier as the program's analysis reads it.
  const J& l4 = at(e, "lines").a[3];
  EQ(arr({at(l4, "syn"), at(l4, "reading"), at(l4, "tier"), at(l4, "term.predicate"), at(l4, "term.args"), at(l4, "term.value"), at(l4, "term.unit")}),
     "['rule latency(cs) <= 300 ms', 'Latency of Checkout Service must not exceed 300 ms.', 'exact', 'max', ['Checkout Service'], 0.3, 's']");
  EQ(arr({at(at(e, "lines").a[4], "tier"), at(at(e, "lines").a[4], "term.predicate"), at(at(e, "lines").a[5], "tier"), at(at(e, "lines").a[5], "term.predicate")}),
     "['exact', 'depends_on', 'partial', 'calls']");
  // A what-if's line: its reading and its what-if; its term is the what-if's, not the program's.
  const J& l10 = at(e, "lines").a[9];
  EQ(arr({at(l10, "reading"), at(l10, "whatif"), at(l10, "tier")}), "['Latency of Checkout Service must not exceed 200 ms.', 'tighter', undefined]");
  // Problems at their token, in UTF-16 columns.
  EQ(map(at(e, "problems"), [](const J& p) { return arr({at(p, "line"), at(p, "from"), at(p, "to"), at(p, "message")}); }),
     "[[7, 13, 16, 'unknown entity svc: declare it (entity svc \"Name\") or write its name in quotes'],"
     " [8, 23, 27, 'unknown entity nope: declare it (entity nope \"Name\") or write its name in quotes']]");
  // Symbols where they are defined; an entity used by its ID and by its quoted name, a what-if by `whatif NAME`.
  EQ(map(at(e, "symbols"), [](const J& s) { return arr({at(s, "kind"), at(s, "name"), at(s, "at.line"), at(s, "at.from"), at(s, "at.to")}); }),
     "[['program', 'checkout', 1, 8, 16], ['entity', 'cs', 2, 7, 9], ['entity', 'ledger', 3, 7, 13], ['whatif', 'tighter', 9, 7, 14],"
     " ['rule', 'rule latency(cs) <= 300 ms', 4, 0, 26], ['claim', 'claim depends_on(cs, ledger)', 5, 0, 28],"
     " ['text', 'text \"Checkout Service calls Payment Gateway, we think.\"', 6, 0, 56], ['rule', 'rule latency(cs) <= 200 ms', 10, 2, 28],"
     " ['ask', 'ask impact(ledger).*.entity', 12, 0, 27], ['expect', 'expect whatif tighter blocked', 13, 0, 29],"
     " ['expect', 'expect impact(ledger).*.entity has [\"Checkout Service\"]', 14, 0, 55]]");
  auto uses = [&](const char* name) { for (auto& s : at(e, "symbols").a) if (S(s, "name") == name) return map(at(s, "uses"), [](const J& u) { return arr({at(u, "line"), at(u, "from"), at(u, "to")}); }); return J(); };
  EQ(uses("cs"), "[[4, 13, 15], [5, 17, 19], [10, 15, 17], [11, 24, 26], [14, 36, 54]]");
  EQ(uses("ledger"), "[[5, 21, 27], [11, 28, 34], [12, 11, 17], [14, 14, 20]]");
  EQ(uses("tighter"), "[[13, 14, 21]]");
  EQ(at(at(e, "symbols").a[3], "last_line"), "11");
  EQ(at(e, "summary"), "{ lines: 15, statements: 3, whatifs: 1, asks: 1, expects: 2, tiers: { statements: 3, exact: 2, typed: 0, partial: 1, prose: 0, unknown: 0 }, problems: 2 }");
  // Its problems are syn.compile's, with their columns: the same lines and messages.
  const J c = parse(reason_impl("syn.compile", arg(kEdited)));
  EQJ(map(at(c, "issues"), [](const J& i) { return arr({at(i, "line"), at(i, "message")}); }), map(at(e, "problems"), [](const J& p) { return arr({at(p, "line"), at(p, "message")}); }));
  // A line the parser could not read to its end: its problem spans the line; a check the parser cannot make alone, its line.
  const J b = parse(reason_impl("syn.edit", arg("  rule x <= 3 ms\nask frobnicate(1)\nfrob\n")));
  EQ(map(at(b, "problems"), [](const J& p) { return arr({at(p, "line"), at(p, "from"), at(p, "to")}); }), "[[1, 2, 16], [2, 0, 17], [3, 0, 4]]");
}

TEST("syn: edit at a cursor: the word's hover, where it is defined, and the completions that fit there, the knowledge's entities and sources among them") {
  run(demo_ingest());
  // Hover and definition.
  J a = edit_at(kEdited, 4, 13);
  OK(re(S(a, "hover"), "^\\*\\*entity\\*\\* `cs` \"Checkout Service\" : service: used 5 time\\(s\\) here; [0-9]+ statement\\(s\\) of the knowledge name it$"), S(a, "hover"));
  EQ(arr({at(a, "word"), at(a, "span"), at(a, "definition")}), "['cs', { line: 4, from: 13, to: 15 }, { line: 2, from: 7, to: 9 }]");
  a = edit_at(kEdited, 14, 40);  // "Checkout Service" by its name
  EQ(at(a, "definition"), "{ line: 2, from: 7, to: 9 }");
  a = edit_at(kEdited, 13, 15);
  EQ(arr({at(a, "hover"), at(a, "definition")}), "['**whatif** `tighter` \"a 200 ms cap\": 1 line(s) added, 1 dropped, 0 edit(s); used 1 time(s)', { line: 9, from: 7, to: 14 }]");
  a = edit_at(kEdited, 11, 4);  // a drop: the program's line it drops
  EQ(arr({at(a, "word"), at(a, "definition")}), "['drop', { line: 5, from: 0, to: 28 }]");
  OK(re(S(a, "hover"), "^`drop STATEMENT`"), S(a, "hover"));
  EQ(at(edit_at(kEdited, 10, 4), "definition"), "{ line: 4, from: 0, to: 26 }");  // a what-if's line: the program's line it replaces
  EQS(S(edit_at(kEdited, 4, 7), "hover"), "**metric** `latency`: *Latency of Checkout Service must not exceed 300 ms.* · exact");
  EQS(S(edit_at(kEdited, 5, 9), "hover"), "**relation** `depends_on`: A depends on B (denied: A does not depend on B)");
  EQS(S(edit_at(kEdited, 12, 6), "hover"), "**op** `impact`: a reasoning op that reads the knowledge, answered on a copy of it");
  EQS(S(edit_at(kEdited, 10, 22), "hover"), "*Latency of Checkout Service must not exceed 200 ms.* · replaces line 4");
  EQ(at(edit_at(kEdited, 1, 0), "hover"), "'`program NAME [@ WORKSPACE]`: the program\\'s name (one per source), and the workspace its statements go to (main by default).'");
  // Completions: what fits where the cursor is.
  EQ(labels(edit_at("program p\n\n", 2, 0)), "['program', 'workspace', 'date', 'use', 'entity', 'rule', 'budget', 'floor', 'claim', 'decide', 'text', 'whatif', 'ask', 'expect']");
  EQ(labels(edit_at("program p\nwhatif w\n  \n", 3, 2)), "['rule', 'budget', 'floor', 'claim', 'decide', 'drop', 'edit']");
  a = edit_at("ru", 1, 2);
  EQ(arr({labels(a), at(a, "completions.replace")}), "[['rule'], { line: 1, from: 0, to: 2 }]");
  const J claim = labels(edit_at("claim ", 1, 6));
  EQ(J(arr(std::vector<J>(claim.a.begin(), claim.a.begin() + 3))), "['depends_on', 'supersedes', 'part_of']");
  OK(std::any_of(claim.a.begin(), claim.a.end(), [](const J& l) { return l.s == "latency"; }), js(claim));
  const J ents = labels(edit_at("entity db \"Ledger DB\"\nrule latency(", 2, 13));
  EQ(ents.a[0], "'db'");  // the program's entities first, then the knowledge's by their quoted names
  for (const char* n : {"\"Ledger DB\"", "\"Checkout Service\"", "\"Payment Gateway\""}) OK(std::any_of(ents.a.begin(), ents.a.end(), [&](const J& l) { return l.s == n; }), n);
  a = edit_at("rule latency(\"Chec", 1, 18);  // a quoted name being typed: what is typed of the name picks
  EQ(arr({labels(a), at(a, "completions.replace")}), "[['\"Checkout Service\"'], { line: 1, from: 13, to: 18 }]");
  EQ(labels(edit_at("rule latency(\"Checkout Service\") ", 1, 33)), "['<=', '>=', '<', '>']");
  EQ(labels(edit_at("budget cost(\"A\") ", 1, 17)), "['<=']");
  EQ(labels(edit_at("claim depends_on(\"A\", \"B\") ", 1, 27)), "['where', 'conf']");
  const J units = labels(edit_at("rule latency(\"A\") <= 300 ", 1, 25));
  for (const char* u : {"ms", "%", "minutes", "where", "conf"}) OK(std::any_of(units.a.begin(), units.a.end(), [&](const J& l) { return l.s == u; }), u);
  EQ(labels(edit_at("rule latency(\"A\") <= 300 ms where ", 1, 34)), "['region', 'env', 'phase', 'client']");
  const std::string wf = "program p\nwhatif slow\n  rule latency(\"A\") <= 1 ms\n";
  EQ(labels(edit_at(wf + "expect whatif ", 4, 14)), "['slow']");
  EQ(labels(edit_at(wf + "expect whatif slow ", 4, 19)), "['mergeable', 'blocked', '=', '!=', '<', '<=', '>', '>=', 'has', 'lacks']");
  EQ(labels(edit_at("rule latency(\"A\") <= 1 ms\nwhatif w\n  drop ", 3, 7)), "['rule latency(\"A\") <= 1 ms']");
  const J refs = labels(edit_at("whatif w\n  edit ", 2, 7));
  OK(std::any_of(refs.a.begin(), refs.a.end(), [](const J& l) { return l.s == "demo/cache"; }), js(refs));
  const J ops = labels(edit_at("ask ", 1, 4));
  for (const char* o : {"impact", "rule_violations", "whatif", "program"}) OK(std::any_of(ops.a.begin(), ops.a.end(), [&](const J& l) { return l.s == o; }), o);
  OK(!labels(edit_at("ask impact(", 1, 11)).a.empty(), "an op's arguments are entities");
  // An insert is what the label writes: a metric opens its argument list, a keyword is followed by a space.
  EQ(map(at(edit_at("rule lat", 1, 8), "completions.items"), [](const J& c) { return arr({at(c, "label"), at(c, "kind"), at(c, "insert")}); }), "[['latency', 'metric', 'latency(']]");
}

TEST("syn: check under every strategy: classical and QPU give each line the same results, line by line; WebGPU waits for the GPU's tables") {
  run(demo_ingest());
  const std::string src =
      "program checkout\n"
      "rule cache_TTL(\"Checkout Service\") <= 20 minutes\n"
      "whatif no_cap\n"
      "  drop rule cache_TTL(\"Checkout Service\") <= 20 minutes\n"
      "ask impact(\"Ledger DB\").*.entity\n"
      "expect program blocked\n"
      "expect whatif no_cap mergeable\n"
      "expect impact(\"Ledger DB\").*.entity has [\"Checkout Service\"]\n";
  const std::string plain = reason_impl("syn.check", arg(src)), before = reason_impl("impact", "Ledger DB");
  const J k = parse(reason_impl("syn.check", "{\"text\":" + quote(src) + ",\"strategies\":true}"));
  const J& s = at(k, "strategies");
  EQ(map(at(s, "ran"), [](const J& r) { return arr({at(r, "name"), at(r, "passed"), at(r, "failed")}); }), "[['classical', 3, 0], ['qpu', 3, 0]]");
  EQ(arr({at(s, "agree"), at(s, "compared"), at(s, "differ"), at(s, "unavailable.0.name")}), "[true, 7, 0, 'webgpu']");
  OK(re(S(s, "unavailable.0.why"), "^the GPU's decision tables are not installed"), S(s, "unavailable.0.why"));
  EQN(at(s, "unavailable.0.specs").a.size(), 9);  // one table spec per kernel: run on the GPU, they install its tables
  EQS(at(s, "unavailable.0.specs").a[0].s, "{\"circuit\":\"reason.pair\"}");
  EQ(map(at(s, "lines"), [](const J& l) { return arr({at(l, "line"), at(l, "what"), at(l, "agree"), at(l, "results.qpu")}); }),
     "[[1, 'program', true, 'blocked'], [2, 'bound', true, '1 definite, 0 possible'], [3, 'whatif', true, 'mergeable'], [5, 'ask', true, '" + S(s, "lines.3.results.classical") + "'],"
     " [6, 'expect', true, 'pass'], [7, 'expect', true, 'pass'], [8, 'expect', true, 'pass']]");
  // The check itself is the one without strategies: they are added beside it.
  J without = k;
  without.o.erase(std::remove_if(without.o.begin(), without.o.end(), [](const std::pair<std::string, J>& m) { return m.first == "strategies"; }), without.o.end());
  EQJ(without, parse(plain));
  // Named strategies: one alone compares nothing; an unknown one says so.
  const J one = at(parse(reason_impl("syn.check", "{\"text\":" + quote(src) + ",\"strategies\":[\"qpu\",\"nope\"]}")), "strategies");
  EQ(arr({map(at(one, "ran"), [](const J& r) { return at(r, "name"); }), at(one, "agree"), at(one, "differ"), at(one, "unavailable")}),
     "[['qpu'], false, 0, [{ name: 'nope', why: 'unknown strategy nope (classical, qpu or webgpu)' }]]");
  // The knowledge's own caches and the reasoner's mode are as they were: the next answers are those before.
  EQS(reason_impl("impact", "Ledger DB"), before);
  EQS(reason_impl("syn.check", arg(src)), plain);
}

// ---------------------------------------------------------------- the code layer (src/syncode.cpp, step 8)
J code_op(const std::string& op, const std::string& text, const std::string& more = "") { return parse(reason_impl(op, "{\"text\":" + quote(text) + more + "}")); }
J run_expr(const std::string& text, const std::string& expr) { return code_op("syn.run", text, ",\"expr\":" + quote(expr)); }
// The first problem syn_parse reports, with the text of the token it is at.
std::string problem(const std::string& text) {
  const SynProgram P = syn_parse(text);
  if (P.issues.empty()) return "";
  const SynIssue& i = P.issues[0];
  return std::to_string(i.line) + ": " + i.msg + (i.tb > i.ta ? " @" + text.substr(i.ta, i.tb - i.ta) : "");
}

TEST("syn code: enum, type, fn and kernel declarations sit beside the knowledge; a kernel compiles to a table over its input bits and a Reed–Muller circuit") {
  const std::string src =
      "program lights\n"
      "entity cs \"Checkout Service\"\n"
      "rule latency(cs) <= 300 ms\n"
      "\n"
      "enum Light = red | amber | green   # three values in two bits: code 3 is outside the domain\n"
      "# a comment between declarations\n"
      "kernel go(light: Light, emergency: bool) -> bool\n"
      "  if emergency then return false\n"
      "\n"
      "  light == green\n";
  const J c = code_op("syn.compile", src);
  EQ(at(c, "ok"), "true");
  EQ(at(c, "issues"), "[]");
  EQN(at(c, "statements").a.size(), 1);  // the rule: code lines state no knowledge
  EQ(at(c, "code.enums"), "[{name: 'Light', line: 5, values: ['red', 'amber', 'green'], bits: 2, else: null}]");
  EQ(at(c, "code.functions.0"), "{name: 'go', kind: 'kernel', line: 7, params: [{name: 'light', type: 'Light'}, {name: 'emergency', type: 'bool'}], result: 'bool', ok: true,"
                                " inputs: [{name: 'light', bits: 2, type: 'Light'}, {name: 'emergency', bits: 1, type: 'bool'}], outputs: [{name: '', bits: 1, type: 'bool'}], k: 3, m: 1}");
  const J t = code_op("syn.table", src, ",\"kernel\":\"go\",\"rows\":true");
  EQ(at(t, "table"), "[0, 0, 1, 0, 0, 0, 0, 0]");  // input bits: light in 0-1, emergency in 2; only green with no emergency goes
  EQN(D(t, "patterns"), 8);
  EQN(D(t, "outside"), 2);  // light code 3, with and without an emergency
  EQN(at(t, "rows").a.size(), 6);
  EQ(at(t, "rows.2"), "{input: 2, args: {light: 'green', emergency: false}, output: 1, result: true}");
  EQ(at(t, "circuit"), "{qubits: 4, polarity: '0x5', monomials: 1, positive_monomials: 4}");  // light = green and not emergency: one monomial, x1·x0'·x2', once x0 and x2 are complemented
  EQ(run_expr(src, "go(green, false)"), "{expr: 'go(green, false)', value: true, type: 'bool'}");
  EQ(at(run_expr(src, "go(Light.green, true)"), "value"), "false");
  // The knowledge still reads as before: the program's statement, its check, its what-ifs.
  const J k = parse(reason_impl("syn.check", arg(src)));
  EQ(at(k, "ok"), "true");
}

TEST("syn code: records with defaults, tuples, arrays, any, all and count, match by block and inline, if and else chains, ints and nums") {
  const std::string src =
      "enum Size = small | medium | large else large\n"
      "type Box = {w: num = 1, h: num = 1, size: Size = small}\n"
      "fn area(b: Box) -> num\n"
      "  b.w * b.h\n"
      "fn grade(n: int) -> Size\n"
      "  if n < 10\n"
      "    return small\n"
      "  else if n < 100\n"
      "    return medium\n"
      "  else\n"
      "    return large\n"
      "fn tally(xs: [bool; 4]) -> (yes: int, no: int, all_yes: bool)\n"
      "  (count x in xs: x, count x in xs: not x, all x in xs: x)\n"
      "fn rank(s: Size) -> int\n"
      "  match s\n"
      "    small => 1\n"
      "    medium | large => 2\n"
      "fn rank2(s: Size) -> int\n"
      "  let base = match s {small => 10, _ => 20}\n"
      "  base + rank(s)\n";
  EQS(problem(src), "");
  EQN(D(run_expr(src, "area(Box{w: 2.5, h: 4})"), "value"), 10);
  EQN(D(run_expr(src, "area(Box{})"), "value"), 1);
  EQ(run_expr(src, "Box{size: large}"), "{expr: 'Box{size: large}', value: {w: 1, h: 1, size: 'large'}, type: 'Box'}");
  EQ(arr({at(run_expr(src, "grade(5)"), "value"), at(run_expr(src, "grade(50)"), "value"), at(run_expr(src, "grade(500)"), "value")}), "['small', 'medium', 'large']");
  EQ(run_expr(src, "tally([true, false, true, true])"), "{expr: 'tally([true, false, true, true])', value: {yes: 3, no: 1, all_yes: false}, type: '(yes: int, no: int, all_yes: bool)'}");
  EQN(D(run_expr(src, "rank(Size.medium) + rank(small) * 10"), "value"), 12);
  EQN(D(run_expr(src, "rank2(large)"), "value"), 22);
  EQN(D(run_expr(src, "7 / 2"), "value"), 3);      // ints divide to an int
  EQN(D(run_expr(src, "7.0 / 2"), "value"), 3.5);
  EQ(at(run_expr(src, "-inf < -1 and 7 % 4 == 3"), "value"), "true");
  EQ(at(run_expr(src, "(1, true, small)"), "value"), "[1, true, 'small']");
  EQN(D(run_expr(src, "if any b in [Box{}, Box{w: 3}]: area(b) > 2 then 1 else 0"), "value"), 1);
  EQS(S(run_expr(src, "'text'"), "error"), "unexpected \"'\"");  // no strings: the code reasons over finite values and numbers
  EQS(S(run_expr(src, "[1, 2][5]"), "error"), "index 5 out of range (line 1)");
  EQS(S(run_expr(src, "1 / 0"), "error"), "division by zero (line 1)");
  EQS(S(run_expr(src, "rank(3)"), "error"), "rank's s is Size, not int");
}

TEST("syn code: every problem is reported at its token: unknown names, types that do not fit, a match that misses values, recursion, a body with no result, a kernel's inputs that are not finite") {
  EQS(problem("kernel k(a: bool) -> bool\n  a and b\n"), "2: unknown name b @b");
  EQS(problem("fn f(a: bool) -> int\n  a\n"), "2: f gives int, not bool @a");
  EQS(problem("enum L = red | amber | green\nfn f(l: L) -> int\n  match l\n    red => 1\n"), "3: the match does not cover amber, green: add arms, or _ => V @match l");
  EQS(problem("enum L = red | amber\nfn f(l: L) -> int\n  match l {red => 1, red => 2, _ => 3}\n"), "3: red is already matched by an arm above @red");
  EQS(problem("fn f(n: int) -> int\n  g(n)\nfn g(n: int) -> int\n  f(n)\n"), "1: functions do not recurse, so each one returns: f -> g -> f @f");
  EQS(problem("fn f(a: bool) -> bool\n  if a then return true\n"), "1: the body of f can end without a result: end it with return or a value @f");
  EQS(problem("kernel k(n: int) -> bool\n  n > 3\n"), "1: a kernel's inputs are finite (bool, enums, and records and arrays of them): n is int @k");
  EQS(problem("enum A = x | y\nenum B = x | z\nfn f() -> bool\n  let v = x\n  true\n"), "4: x is a value of A and B: write which, as A.x @x");
  EQS(problem("fn f() -> int\n  1 $ 2\n"), "2: unexpected \"$\" @$");
  EQS(problem("fn f() -> int\n  let a = 1\n    a\n"), "3: this line is indented under a line that opens no block @a");
  EQS(problem("type T = {a: int}\nfn f() -> T\n  T{}\n"), "3: T.a has no default: give it @T{}");
  EQS(problem("enum E = a | b\nenum E = c\n"), "2: type E is already declared @E");
  EQS(problem("fn f() -> int\n  return 1\n  2\n"), "3: this line is never reached: the lines above always return @2");
  EQS(problem("fn f(a: num, a: bool) -> num\n  a\n"), "1: parameter a is named twice @a");
  EQS(problem("kernel k(a, b: bool) -> Missing\n  a\n"), "1: unknown type Missing: declare it with enum or type @Missing");
  // A problem in the code leaves the knowledge lines as they are: the statement is still read, and the program is not ok.
  const J c = code_op("syn.compile", "program p\nentity cs \"Checkout Service\"\nrule latency(cs) <= 300 ms\nfn f() -> int\n  nope\n");
  EQN(at(c, "statements").a.size(), 1);
  EQ(at(c, "ok"), "false");
  EQ(at(c, "issues"), "[{line: 5, message: 'unknown name nope'}]");
  // syn.edit (and the language server) give each at its columns, with the code's symbols and their uses.
  const std::string src = "enum L = red | green\nkernel go(l: L) -> bool\n  l == green and stop\n";
  const J e = parse(reason_impl("syn.edit", "{\"text\":" + quote(src) + ",\"at\":{\"line\":3,\"character\":3}}"));
  EQ(at(e, "problems"), "[{line: 3, from: 17, to: 21, message: 'unknown name stop'}]");
  EQ(map(at(e, "lines"), [](const J& l) { return at(l, "kind"); }), "['enum', 'kernel', 'code']");
  EQ(map(at(e, "symbols"), [](const J& s) { return arr({at(s, "name"), at(s, "kind"), at(s, "detail"), number((double)at(s, "uses").a.size())}); }),
     "[['L', 'enum', 'red | green', 1], ['go', 'kernel', '(l: L) -> bool', 0]]");  // go has a problem: no bits until it compiles
  const J h = parse(reason_impl("syn.edit", "{\"text\":" + quote(src) + ",\"at\":{\"line\":3,\"character\":8}}"));
  EQS(S(h, "at.hover"), "**value** `green` of L");
  const J h2 = parse(reason_impl("syn.edit", "{\"text\":" + quote(src) + ",\"at\":{\"line\":2,\"character\":13}}"));
  EQS(S(h2, "at.hover"), "**enum** `L = red | green`; used 1 time(s)");
  EQ(at(h2, "at.definition"), "{line: 1, from: 5, to: 6}");
}

TEST("syn code: src/reason.syn, the reasoner's decisions, compiles through syn.compile; its kernels table and run as the reasoner reads them") {
  const std::string src = qr::kReasonSyn;
  const J c = code_op("syn.compile", src, ",\"ref\":\"src/reason.syn\"");
  EQ(at(c, "issues"), "[]");
  std::vector<std::string> kernels;
  for (auto& f : at(c, "code.functions").a) if (S(f, "kind") == "kernel") kernels.push_back(S(f, "name") + "/" + jnum(D(f, "k")) + "/" + jnum(D(f, "m")));
  EQS(join(kernels, " "), "pair/8/2 classify/12/3 status/4/2 edge/4/2 owner/3/2 delta/7/1 gate/6/1 bound/11/3 cf/8/2");
  const J t = code_op("syn.table", src, ",\"kernel\":\"bound\"");
  EQN(D(t, "patterns"), 2048);
  EQN(D(t, "outside"), 0);
  const qr::Synth& s = qr::synth(qr::defs()[qr::BOUND]);
  EQN(D(t, "circuit.monomials"), s.terms);
  EQN(D(t, "circuit.positive_monomials"), s.positive_terms);
  // "must not exceed 0" against a figure above it: bounded, not held, a definite breach; a statement's denial "not over" holds
  EQ(at(run_expr(src, "bound(le, false, eq, false, above, false)"), "value"), "{bounded: true, holds: false, definite: true}");
  EQ(at(run_expr(src, "bound(gt, true, gt, true, equal, false)"), "value"), "{bounded: true, holds: true, definite: false}");
  EQ(at(run_expr(src, "classify(true, true, Dim{differs: true, both_set: false}, Dim{differs: false, both_set: false}, Dim{differs: false, both_set: false},"
                     " Dim{differs: false, both_set: false}, Dim{differs: false, both_set: false})"), "value"), "{type: 'scope_overlap', unresolved: true}");
  EQS(S(run_expr(src, "flip(Cmp.ge)"), "value"), "lt");
  EQ(at(run_expr(src, "interval(lt, 3)"), "value"), "{lo: '-inf', hi: 3, lo_open: false, hi_open: true}");
}

// ---------------------------------------------------------------- relations and rules (step 9)
J query(const std::string& text, const std::string& rel = "") { return code_op("syn.query", text, rel.empty() ? "" : ",\"rel\":" + quote(rel)); }
J rows(const J& q) { return at(q, "rows"); }

TEST("syn rules: relations and rules: recursion to a fixed point, negation once a relation is complete, facts, strings, enums, functions and let in a rule's body") {
  const std::string src =
      "enum Light = red | amber | green\n"
      "rel link(a: str, b: str)\n"
      "derive link(\"a\", \"b\")   # a rule with no body states its tuple\n"
      "derive link(\"b\", \"c\")\n"
      "derive link(\"c\", \"a\")\n"
      "derive link(\"c\", \"d\")\n"
      "rel path(a: str, b: str)\n"
      "derive path(x, y) when link(x, y)\n"
      "derive path(x, z) when path(x, y), link(y, z)\n"
      "rel node(n: str)\n"
      "derive node(x) when link(x, _)\n"
      "derive node(y) when link(b: y)        # by name: a field left out is any value\n"
      "rel sink(n: str)\n"
      "derive sink(x) when node(x), not link(a: x)\n"
      "rel loop(n: str)\n"
      "derive loop(x) when path(x, x)\n"
      "rel lamp(at: str, light: Light, n: int)\n"
      "derive lamp(\"a\", green, 3)\n"
      "derive lamp(\"b\", red, 1)\n"
      "derive lamp(\"c\", green, 0)\n"
      "fn go(l: Light) -> bool\n"
      "  l == green\n"
      "rel moving(at: str, twice: int)\n"
      "derive moving(p, t) when\n"
      "    lamp(p, l, n)        # a line break between clauses is a comma\n"
      "    go(l) and n > 0\n"
      "    let t = n * 2\n";
  const J c = code_op("syn.compile", src);
  EQ(at(c, "issues"), "[]");
  EQ(at(c, "code.relations.1"), "{name: 'path', line: 7, input: false, fields: [{name: 'a', type: 'str'}, {name: 'b', type: 'str'}], rules: 2}");
  EQN(at(c, "code.rules").a.size(), 14);
  EQN(D(c, "code.strata"), 7);  // link, path (recursive), node, sink, loop, lamp, moving
  EQ(at(c, "code.rules.2"), "{derives: 'link', line: 5, clauses: 0, stratum: 0, ok: true}");
  const J p = query(src, "path");
  EQ(at(p, "ran"), "true");
  EQN(D(p, "count"), 12);  // a, b and c reach each other and d
  EQ(at(p, "rows.0"), "{a: 'a', b: 'a'}");
  EQ(at(p, "rows.11"), "{a: 'c', b: 'd'}");
  EQ(at(p, "fields"), "['a', 'b']");
  EQ(rows(query(src, "node")), "[{n: 'a'}, {n: 'b'}, {n: 'c'}, {n: 'd'}]");
  EQ(rows(query(src, "sink")), "[{n: 'd'}]");
  EQ(rows(query(src, "loop")), "[{n: 'a'}, {n: 'b'}, {n: 'c'}]");
  EQ(rows(query(src, "moving")), "[{at: 'a', twice: 6}]");
  EQ(rows(query(src, "lamp")), "[{at: 'a', light: 'green', n: 3}, {at: 'b', light: 'red', n: 1}, {at: 'c', light: 'green', n: 0}]");
  const J all = query(src);
  EQ(map(at(all, "relations"), [](const J& r) { return at(r, "count"); }), "[4, 12, 4, 1, 3, 3, 1]");
  EQN(D(all, "rules"), 14);
  OK(D(all, "rounds") >= 7);
  EQN(D(all, "derived"), 28);
  // A graph's cycles in time linear in its edges: components(R), each member with its part's least member; a part of one
  // member only with an edge to itself. A rule may test it once it is complete (not c, in a later stratum).
  const std::string cg = "rel e(a: int, b: int)\nderive e(1, 2)\nderive e(2, 1)\nderive e(3, 3)\nderive e(3, 4)\n"
                         "rel c(member: int, component: int) = components(e)\nrel lone(n: int)\nderive lone(x) when e(_, x), not c(x, _)\n";
  const J cc = code_op("syn.compile", cg);
  EQ(at(cc, "issues"), "[]");
  EQ(at(cc, "code.relations.1"), "{name: 'c', line: 6, input: false, fields: [{name: 'member', type: 'int'}, {name: 'component', type: 'int'}], rules: 0, components: 'e'}");
  EQN(D(cc, "code.strata"), 3);
  EQ(rows(query(cg, "c")), "[{member: 1, component: 1}, {member: 2, component: 1}, {member: 3, component: 3}]");
  EQ(rows(query(cg, "lone")), "[{n: 4}]");
  EQ(rows(query("rel g(a: str, b: str)\nderive g(\"b\", \"a\")\nderive g(\"a\", \"b\")\nrel ring(m: str, c: str) = components(g)\n", "ring")),
     "[{m: 'a', c: 'a'}, {m: 'b', c: 'a'}]");  // a str part is named by its least text
  // Strings in functions; escapes; the query of a relation the source lacks; a source with none
  const std::string str = "fn same(a: str, b: str) -> bool\n  a == b\n";
  EQ(at(run_expr(str, "same(\"a\", \"a\")"), "value"), "true");
  EQ(run_expr(str, "\"say \\\"hi\\\"\\n\""), "{expr: '\"say \\\\\"hi\\\\\"\\\\n\"', value: 'say \"hi\"\\n', type: 'str'}");
  EQS(S(query(src, "nope"), "error"), "no relation nope in the source");
  EQS(S(query(str), "error"), "the source declares no relation: rel NAME(FIELD: TYPE, ...) and derive NAME(...) when ...");
  // A rule may read the knowledge: the engine's relations (here an empty knowledge, so the program's own claim is all of them)
  reason_impl("reset", "");
  const J k = query("program deps\nentity a \"Alpha Service\"\nclaim depends_on(a, \"Beta DB\")\ninput rel relation\nrel dep(a: str, b: str)\n"
                    "derive dep(a, b) when relation(subj: a, pred: \"depends_on\", obj: b, negation: \"\", current: true)\n", "dep");
  EQ(rows(k), "[{a: 'Alpha Service', b: 'Beta DB'}]");
}

TEST("syn rules: every problem at its token: names a rule does not bind, a negation inside a recursion, an input as a head, fields and types that do not fit") {
  EQS(problem("rel r(a: str)\nderive r(x)"), "2: x is not bound: a rule's names are bound by the relations before it in its body, or by let @x");
  EQS(problem("rel s(a: str)\nrel r(a: str)\nderive s(\"x\")\nderive r(x) when s(x), not r(x)"), "4: r depends on not r, which depends on r: a negation inside a recursion has no single answer @r");
  EQS(problem("rel r(a: str)\nderive r(x) when not r(x)"), "2: x is not bound before the not: a negated relation tests names bound before it, or _ @x");
  EQS(problem("input rel names\nderive names(1, \"a\")"), "2: names is an input: the engine fills it, so a rule derives a relation of its own @names");
  EQS(problem("derive nope(1)"), "1: unknown relation nope: declare it with rel NAME(FIELD: TYPE, ...) @nope");
  EQS(problem("rel r(a: int)\nderive r(\"x\")"), "2: r.a is int, not str @\"x\"");
  EQS(problem("input rel things"), "1: the engine gives relation, statement, names: input rel names one of them @things");
  EQS(problem("input rel names(a: str)"), "1: the engine's names is (fact: int, entity: str): write input rel names, or its fields as they are @names");
  EQS(problem("rel r(a: [bool; 2])"), "1: a relation's fields are bool, int, num, str or an enum: a is [bool; 2] @r");
  EQS(problem("rel r(a: str, b: str)\nrel s(a: str)\nderive s(x) when r(x)"), "3: r has 2 fields (a, b): give each, or _, or name the ones you mean @)");
  EQS(problem("rel r(a: str)\nderive r(b: \"x\")"), "2: r has no field b: its fields are a @b");
  EQS(problem("rel r(a: str)\nderive r(_)"), "2: a rule's head gives each field a value, not _ @_");
  EQS(problem("rel r(a: str)\nfn f(x: str) -> bool\n  r"), "3: r is a relation: a rule's body names it with its fields, r(...) @r");
  EQS(problem("rel r(a: str)\nrel r(b: str)"), "2: relation r is already declared @r");
  EQS(problem("fn f(x: str) -> str\n  \"a\\q\""), "2: unknown escape \\q: a string escapes \\\" \\\\ \\n and \\t @\\");
  // components
  EQS(problem("rel g(a: str, b: str)\nrel c(m: str, k: int) = components(g)"), "2: a components relation has two fields of one type: (member: T, component: T) @c");
  EQS(problem("rel g(a: str, b: int)\nrel c(m: str, k: str) = components(g)"), "2: components reads a graph's edges, a relation of two fields of one type: g has 2 field(s) of two types @g");
  EQS(problem("rel c(m: str, k: str) = components(nope)"), "1: unknown relation nope: components reads a declared relation of two fields @nope");
  EQS(problem("rel g(a: int, b: int)\nrel c(m: str, k: str) = components(g)"), "2: c's fields are str, and g's int: a component's members are its graph's nodes @g");
  EQS(problem("rel g(a: str, b: str)\nrel c(m: str, k: str) = components(g)\nderive c(\"a\", \"a\")"), "3: c is components(g): no rule derives it @c");
  EQS(problem("rel g(a: str, b: str)\nrel c(m: str, k: str) = components(g)\nderive g(a, b) when c(a, b)"), "2: c is components(g), and g depends on c: components needs g complete before it @g");
  EQS(problem("rel c(m: str, k: str) = rules"), "1: expected components(RELATION) after =: a relation's tuples are its rules', or a graph's components @rules");
  // On a rule's later line, at the token
  EQS(problem("rel r(a: str)\nrel s(a: str)\nderive s(x) when\n    r(x)\n    y == \"a\""), "5: y is not bound: a rule's names are bound by the relations before it in its body, or by let @y");
  // The query reports them and runs nothing
  const J q = query("rel r(a: str)\nderive r(x)\n");
  EQ(at(q, "ran"), "false");
  EQS(S(q, "issues.0.message"), "x is not bound: a rule's names are bound by the relations before it in its body, or by let");
}

// The reasoner's passes on a knowledge, a finding per line: from src/reason.syn's rules, and from the C++ passes.
struct Passes {
  std::vector<std::string> retracted, clashes, walkable, stale, stale_deps, cycles;
  std::string order;  // the engine's: its lists in the order it gives them (retractions, clashes, stale entities, stale dependencies)
  size_t derived = 0, rounds = 0;
  double ms = 0;
};
std::string edge_at(const KB& kb, size_t i) { const Edge& e = kb.edges[i]; return std::to_string(i) + " " + e.subj + (e.neg() ? " " + e.negation + " " : " ") + e.pred + " " + e.obj; }
void sort_all(Passes& o) { for (auto* v : {&o.retracted, &o.clashes, &o.walkable, &o.stale, &o.stale_deps, &o.cycles}) std::sort(v->begin(), v->end()); }
Passes passes_syn(KB& kb) {
  Passes o;
  const code::Module& M = *qr::library().m;
  const auto t0 = std::chrono::steady_clock::now();
  code::Db db(M);
  syn_fill(db, kb);
  OK(db.run(), db.err);
  o.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  o.derived = db.derived;
  o.rounds = db.rounds;
  auto rows = [&](const char* r) -> const code::Rows& { return db.t[(size_t)M.find_rel(r)].rows; };
  for (auto& r : rows("retracted")) o.retracted.push_back(edge_at(kb, (size_t)r[0]));
  for (auto& r : rows("clashes")) o.clashes.push_back(edge_at(kb, (size_t)r[0]) + " / " + edge_at(kb, (size_t)r[1]));
  for (auto& r : rows("walkable")) o.walkable.push_back(edge_at(kb, (size_t)r[0]));
  for (auto& r : rows("stale")) o.stale.push_back(db.pool[(size_t)r[0]]);
  for (auto& r : rows("stale_dependency")) { const Edge& e = kb.edges[(size_t)r[0]]; o.stale_deps.push_back("dep|" + e.id + "|" + e.source); }
  std::map<std::string, std::set<std::string>> scc;  // a component (its least member) and its members
  for (auto& r : rows("cycle")) scc[db.pool[(size_t)r[1]]].insert(db.pool[(size_t)r[0]]);
  for (auto& [c, s] : scc) {
    OK(*s.begin() == c, "a component is named by its least member: " + c);
    o.cycles.push_back(join(std::vector<std::string>(s.begin(), s.end()), ","));
  }
  sort_all(o);
  return o;
}
// The engine's passes: the C++ (native) or, as the engine runs them, from src/reason.syn's rules.
Passes passes_cpp(KB& kb, bool native = true) {
  Passes o;
  const bool was = qr::native;
  qr::native = native;
  kb.d.edges.reset(); kb.d.passes.reset();
  const auto t0 = std::chrono::steady_clock::now();
  const EdgeJudgment& j = judged(kb);
  const Edge* base = kb.edges.data();
  for (const Edge* p : j.retracted) o.retracted.push_back(edge_at(kb, (size_t)(p - base)));
  for (auto& [p, n] : j.clashes) o.clashes.push_back(edge_at(kb, (size_t)(p - base)) + " / " + edge_at(kb, (size_t)(n - base)));
  for (size_t i = 0; i < kb.edges.size(); i++) if (walkable(kb, kb.edges[i])) o.walkable.push_back(edge_at(kb, i));
  o.stale = supersessions(kb).stale;
  for (auto& d : stale_deps(kb)) o.stale_deps.push_back(d.first);
  for (auto& c : dep_cycles(kb)) o.cycles.push_back(join(c, ","));
  o.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  for (auto& r : j.retractions) o.order += edge_at(kb, (size_t)(r.older - base)) + " < " + edge_at(kb, (size_t)(r.newer - base)) + "\n";
  o.order += join(o.clashes, "\n") + "\n" + join(o.stale, "|") + "\n" + join(o.stale_deps, "|") + "\n" + join(o.cycles, "|");
  qr::native = was;
  kb.d.edges.reset(); kb.d.passes.reset();
  sort_all(o);
  return o;
}
void same_passes(KB& kb, const std::string& what, size_t min_each = 0) {
  const Passes s = passes_syn(kb), c = passes_cpp(kb), e = passes_cpp(kb, false);
  const char* names[] = {"retracted", "clashes", "walkable", "stale", "stale_deps", "cycles"};
  const std::vector<std::string>* a[] = {&s.retracted, &s.clashes, &s.walkable, &s.stale, &s.stale_deps, &s.cycles};
  const std::vector<std::string>* b[] = {&c.retracted, &c.clashes, &c.walkable, &c.stale, &c.stale_deps, &c.cycles};
  const std::vector<std::string>* g[] = {&e.retracted, &e.clashes, &e.walkable, &e.stale, &e.stale_deps, &e.cycles};
  std::string counts;
  for (int i = 0; i < 6; i++) {
    EQS(join(*a[i], "\n"), join(*b[i], "\n"), what + ": " + names[i]);
    EQS(join(*g[i], "\n"), join(*b[i], "\n"), what + ": the engine's " + names[i]);
    if (i == 0) EQS(e.order, c.order, what + ": the engine's order");
    if (min_each) OK(b[i]->size() >= min_each, what + ": " + names[i] + " is not exercised");
    counts += std::string(i ? ", " : "") + std::to_string(b[i]->size()) + " " + names[i];
  }
  printf("  %s: %zu relations, %zu statements: %s; src/reason.syn derived %zu tuples in %zu rounds, %.2f ms; the engine's passes %.2f ms from the rules,"
         " %.2f ms in C++\n", what.c_str(), kb.edges.size(), kb.facts.size(), counts.c_str(), s.derived, s.rounds, s.ms, e.ms, c.ms);
}

TEST("syn rules: src/reason.syn's passes (retractions and clashes, walkable relations, stale entities and dependencies, dependency cycles) find what the C++ passes find") {
  EQ(at(code_op("syn.compile", qr::kReasonSyn), "issues"), "[]");
  // A constructed knowledge with every case: a later "no longer" from another source retracts (and not one from the same
  // source, nor an older one, nor one that is not current); a time tie goes to the later version; a plain denial clashes;
  // cycles of three and of one; supersessions, one retracted; a deprecated statement.
  KB kb;
  auto E = [&](const char* id, const char* s, const char* p, const char* o, const char* neg, const char* src, long time, long seq, bool cur = true) {
    Edge e;
    e.id = id; e.subj = s; e.pred = p; e.obj = o; e.negation = neg; e.source = src; e.time = time; e.seq = seq; e.current = cur;
    kb.edges.push_back(e);
  };
  E("r1", "A", "depends_on", "B", "", "s1", 10, 1);
  E("r2", "B", "depends_on", "C", "", "s1", 10, 1);
  E("r3", "C", "depends_on", "A", "", "s2", 11, 2);
  E("r4", "D", "depends_on", "D", "", "s2", 11, 2);
  E("r5", "G", "depends_on", "H", "", "s1", 10, 1);
  E("r5", "G", "depends_on", "H", "", "s4", 12, 3);        // the same relation from the denial's own source: kept
  E("r6", "G", "depends_on", "H", "no_longer", "s4", 20, 4);
  E("r7", "I", "uses", "J", "", "s1", 10, 1);
  E("r8", "I", "uses", "J", "not", "s2", 11, 2);           // a clash
  E("r9", "K", "depends_on", "L", "", "s1", 30, 5);
  E("r10", "K", "depends_on", "L", "no_longer", "s2", 25, 4);  // older than the relation: nothing
  E("r11", "M", "depends_on", "N", "", "s1", 40, 5);
  E("r12", "M", "depends_on", "N", "no_longer", "s2", 40, 6);  // the same time, a later version: a retraction
  E("r13", "P", "depends_on", "Q", "", "s1", 10, 1);
  E("r14", "P", "depends_on", "Q", "no_longer", "s2", 50, 7, false);  // not current: judged with nothing
  E("r15", "R", "depends_on", "S", "", "s1", 10, 1, false);  // not current: not walked
  E("r16", "NewDB", "supersedes", "OldDB", "", "s1", 10, 1);
  E("r17", "A", "depends_on", "OldDB", "", "s1", 10, 1);
  E("r18", "X2", "supersedes", "Y2", "", "s1", 10, 1);
  E("r19", "X2", "supersedes", "Y2", "no_longer", "s3", 60, 8);  // retracted: Y2 is not stale
  E("r20", "B", "depends_on", "Y2", "", "s1", 10, 1);
  E("r21", "C", "depends_on", "Report Tool", "", "s2", 11, 2);
  Fact f;
  f.id = "f1"; f.kind = "claim"; f.status = "deprecated"; f.current = true; f.ents = {"Report Tool"};
  kb.facts.push_back(f);
  Fact g = f;
  g.id = "f2"; g.current = false; g.ents = {"Gone"};
  kb.facts.push_back(g);
  E("r22", "D", "depends_on", "Gone", "", "s2", 11, 2);
  same_passes(kb, "constructed", 1);
  const Passes s = passes_syn(kb);
  EQS(join(s.retracted, "|"), "11 M depends_on N|18 X2 supersedes Y2|4 G depends_on H");
  EQS(join(s.clashes, "|"), "7 I uses J / 8 I not uses J");
  EQS(join(s.stale, "|"), "OldDB|Report Tool");
  EQS(join(s.stale_deps, "|"), "dep|r17|s1|dep|r21|s2");
  EQS(join(s.cycles, "|"), "A,B,C|D");
  // The demo's knowledge
  KB demo;
  for (auto& v : mm::demo_versions()) { Parser p(v.record); J j = p.all(); add_record(demo, j, v.commit, (long)v.time); }
  same_passes(demo, "demo");
  // A program's own claims join the knowledge it queries: a cycle, a supersession and a dependency on what it supersedes
  const std::string prog = "program loop\nclaim depends_on(\"Alpha\", \"Beta\")\nclaim depends_on(\"Beta\", \"Alpha\")\nclaim supersedes(\"Gamma\", \"Delta\")\n"
                           "claim depends_on(\"Alpha\", \"Delta\")\nclaim not uses(\"Alpha\", \"Beta\")\nclaim uses(\"Alpha\", \"Beta\")\n";
  SynIn in;
  in.text = prog;
  const SynProgram P = syn_parse(prog);
  KB with = syn_knowledge(demo, P, in, "loop.syn");
  OK(with.edges.size() > demo.edges.size());
  same_passes(with, "demo with a program's claims");
  const Passes w = passes_syn(with);
  OK(std::find(w.cycles.begin(), w.cycles.end(), "Alpha,Beta") != w.cycles.end(), join(w.cycles, "|"));
  OK(std::find(w.stale.begin(), w.stale.end(), "Delta") != w.stale.end(), join(w.stale, "|"));
  // FineWeb-Edu, when present: the 20 documents, a version each
  const auto docs = read_fineweb();
  if (docs.empty()) return;
  KB fw;
  for (size_t i = 0; i < docs.size(); i++) {
    const std::string rec = analyze_impl(docs[i].first, "fineweb/" + docs[i].second);
    Parser p(rec);
    const J j = p.all();
    add_record(fw, j, "F" + std::to_string(i), 1760000000 + (long)i * 86400);
  }
  same_passes(fw, "fineweb-edu (20)");
}

TEST("syn rules: src/reason.syn's passes at scale: 15,000 relations in rings, chains, denials and supersessions, found as the C++ passes find them") {
  KB kb;
  long seq = 0;
  auto E = [&](const std::string& id, const std::string& s, const std::string& p, const std::string& o, const char* neg, const std::string& src, long time) {
    Edge e;
    e.id = id; e.subj = s; e.pred = p; e.obj = o; e.negation = neg; e.source = src; e.time = time; e.seq = ++seq;
    kb.edges.push_back(e);
  };
  auto R = [](int r, int i) { return "R" + std::to_string(r) + "." + std::to_string(i % 5); };
  auto C = [](int c, int i) { return "C" + std::to_string(c) + "." + std::to_string(i); };
  for (int r = 0; r < 2000; r++) for (int i = 0; i < 5; i++) E("r" + std::to_string(r) + "." + std::to_string(i), R(r, i), "depends_on", R(r, i + 1), "", "s" + std::to_string(r % 3), 100);
  for (int c = 0; c < 500; c++) for (int i = 0; i < 9; i++) E("c" + std::to_string(c) + "." + std::to_string(i), C(c, i), "depends_on", C(c, i + 1), "", "t", 100);
  for (int r = 0; r < 2000; r += 7) E("n" + std::to_string(r), R(r, 0), "depends_on", R(r, 1), "no_longer", "other", 200);        // breaks the ring
  for (int r = 3; r < 2000; r += 11) E("m" + std::to_string(r), R(r, 2), "depends_on", R(r, 3), "no_longer", "s" + std::to_string(r % 3), 200);  // its own source: kept
  for (int r = 5; r < 2000; r += 13) E("k" + std::to_string(r), R(r, 3), "depends_on", R(r, 4), "not", "other", 200);           // a clash
  for (int c = 0; c < 500; c += 10) E("s" + std::to_string(c), "New" + std::to_string(c), "supersedes", C(c, 5), "", "t", 100);
  same_passes(kb, "synthetic", 1);
}

// ---------------------------------------------------------------- use reason: a program's own decisions and walks (11.2)
// A relation and a later denial of it from another source ("no longer"): src/reason.syn's edge kernel judges it a retraction,
// so the relation is not walked and the dependency is not in Ledger DB's impact.
const std::string kArch = "Date: 2025-01-01\nCheckout Service depends on Ledger DB.\n";
const std::string kArchDiff = "--- a/n.md\n+++ b/n.md\n@@ -1 +1 @@\n-Checkout Service depends on Ledger DB.\n+Checkout Service no longer depends on Ledger DB.\n";
const std::string kUse = "program denials\nuse reason\n";
// The decision: a denial never retracts, it clashes (lines 3 and 4).
const std::string kOwnEdge = "override kernel edge(same_source, no_longer, denial_later, never_together: bool) -> Judgment\n"
                             "  if same_source or never_together then nothing else clash\n";
// The walk: every current positive relation, retracted or not (lines 3 and 4).
const std::string kOwnWalk = "override rel walkable(edge: int)\nderive walkable(e) when relation(edge: e, negation: \"\", current: true)\n";
const std::string kWalked = "expect impact(\"Ledger DB\").*.entity has [\"Checkout Service\"]\n";

TEST("syn reason: use reason and override: every problem at its token, the library's problems at the override or the use line") {
  EQS(problem("use reasons\n"), "1: use reads src/reason.syn, the reasoner's own declarations: use reason @reasons");
  EQS(problem("use reason\nuse reason\n"), "2: use reason is written on line 1 @use");
  EQS(problem(kOwnEdge), "1: override replaces one of src/reason.syn's declarations: write use reason first @edge");
  EQS(problem("use reason\nkernel edge(a: bool) -> bool\n  a\n"), "2: edge is declared by src/reason.syn (use reason): write override kernel edge to replace it @edge");
  EQS(problem("use reason\nrel walkable(edge: int)\n"), "2: walkable is declared by src/reason.syn (use reason): write override rel walkable to replace it @walkable");
  EQS(problem("use reason\noverride kernel nope(a: bool) -> bool\n  a\n"), "2: src/reason.syn declares no kernel nope: there is nothing to override (declare it without override) @nope");
  EQS(problem("use reason\noverride fn edge(a: bool) -> bool\n  a\n"), "2: edge is a kernel in src/reason.syn: write override kernel edge @edge");
  EQS(problem("use reason\noverride rel relation(edge: int)\n"), "2: relation is the knowledge's input: the engine fills it, so a program reads it as src/reason.syn declares it @relation");
  EQS(problem("use reason\ninput rel names\n"), "2: names is declared by src/reason.syn (use reason): the knowledge's input, a program reads it as declared @names");
  EQS(problem("use reason\noverride derive walkable(e) when relation(edge: e)\n"),
      "2: a rule is not overridden: override rel NAME replaces the relation with its rules, and a derive adds a rule to it @override");
  // A problem on one of the library's lines (its rules read walkable's edge as an int) is told at the use line, by its line there.
  const std::string str_walk = problem("use reason\noverride rel walkable(edge: str)\nderive walkable(e) when relation(id: e)\n");
  OK(re(str_walk, "^1: src/reason\\.syn:[0-9]+: "), str_walk);
  // The library a program makes is checked as src/reason.syn's is: a kernel's bits, the relations the engine reads.
  J c = code_op("syn.compile", kUse + "override kernel owner(owners_differ, sources_differ: bool) -> (change: bool, second_newer: bool)\n  (owners_differ, sources_differ)\n");
  EQ(at(c, "issues"), "[{ line: 3, message: 'kernel owner reads 2 bits and writes 2; the reasoner gives it 3 and reads 2' }]");
  c = code_op("syn.compile", kUse + "override rel stale_dependency(d: int)\nderive stale_dependency(d) when relation(edge: d, pred: \"depends_on\")\n");
  EQ(at(c, "issues"), "[{ line: 3, message: 'the engine reads relation stale_dependency(edge: int), not (d: int)' }]");
  // A library rule the override breaks: told at the use line, by the rule's line in src/reason.syn.
  c = code_op("syn.compile", kUse + "override kernel edge(same_source, no_longer, denial_later: bool) -> Judgment\n  nothing\n");
  OK(re(S(c, "issues.0.message"), "^src/reason\\.syn:139: "), js(at(c, "issues")));
  EQN(D(c, "issues.0.line"), 2);
}

TEST("syn reason: use reason brings src/reason.syn into a program's scope; syn.compile lists the overrides and tells the library's declarations by their line there") {
  const J c = code_op("syn.compile", kUse + kOwnEdge + kOwnWalk);
  EQ(at(c, "issues"), "[]");
  EQ(at(c, "use"), "{line: 2, overrides: [{line: 3, kind: 'kernel', name: 'edge'}, {line: 5, kind: 'rel', name: 'walkable'}]}");
  const J fns = at(c, "code.functions");
  const J edge = find(fns, [](const J& f) { return S(f, "name") == "edge"; }), pair = find(fns, [](const J& f) { return S(f, "name") == "pair"; });
  EQ(arr({at(edge, "line"), at(edge, "from"), at(edge, "k"), at(edge, "m")}), "[3, null, 4, 2]");
  EQ(arr({at(pair, "line"), at(pair, "from")}), "[13, 'src/reason.syn']");
  const J rels = at(c, "code.relations");
  const J walk = find(rels, [](const J& r) { return S(r, "name") == "walkable"; }), cyc = find(rels, [](const J& r) { return S(r, "name") == "cycle"; });
  EQ(arr({at(walk, "line"), at(walk, "from"), at(walk, "rules")}), "[5, null, 1]");
  EQ(arr({at(cyc, "from"), at(cyc, "components")}), "['src/reason.syn', 'depends']");
  // The program's rules see the library's relations: syn.query runs them on the knowledge.
  run({ing("arch", "c1", 1, kArch), ing("arch.diff", "c2", 2, kArchDiff)});
  const J q0 = query(kUse, "retracted"), q1 = query(kUse + kOwnEdge, "retracted"), q2 = query(kUse + kOwnEdge, "clashes");
  EQN(at(q0, "rows").a.size(), 1, js(q0));
  EQN(at(q1, "rows").a.size(), 0, js(q1));
  EQN(at(q2, "rows").a.size(), 1, js(q2));
  // The editor: a library declaration a line names is a symbol at the use line, by its line in src/reason.syn.
  const std::string src = kUse + kOwnWalk;
  const J h = edit_at(src, 4, 26);  // relation
  EQ(arr({at(h, "word"), at(h, "definition")}), "['relation', { line: 2, from: 4, to: 10 }]");
  OK(re(S(h, "hover"), "src/reason\\.syn:132 · "), S(h, "hover"));
  EQ(at(parse(reason_impl("syn.edit", arg(src))), "problems"), "[]");
}

TEST("syn reason: a program replaces one of the reasoner's decisions or walks for its own checks: the engine's passes run its kernels and rules; the session's are left as they are") {
  run({ing("arch", "c1", 1, kArch), ing("arch.diff", "c2", 2, kArchDiff)});
  const std::string before = reason_impl("impact", "Ledger DB");
  OK(!contains(before, "Checkout Service"), before);  // retracted: not walked
  const std::string plain = reason_impl("syn.check", arg("program denials\nexpect impact(\"Ledger DB\").*.entity lacks [\"Checkout Service\"]\n"));
  EQ(at(parse(plain), "passed"), "1");
  // use reason with nothing overridden: the same answers, from the program's library.
  J k = parse(reason_impl("syn.check", arg(kUse + "expect impact(\"Ledger DB\").*.entity lacks [\"Checkout Service\"]\n")));
  EQ(arr({at(k, "passed"), at(k, "failed"), at(k, "library.overrides")}), "[1, 0, []]");
  for (auto& r : at(k, "library.engine").a) EQ(at(r, "program"), js(at(r, "reason_syn")), S(r, "relation"));
  // The decision: the denial clashes; the relation is walked.
  const auto t0 = std::chrono::steady_clock::now();
  k = parse(reason_impl("syn.check", arg(kUse + kOwnEdge + kWalked)));
  printf("# syn use: the program's library made in %.2f ms; the check with it %.2f ms\n", D(k, "library.ms"),
         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  EQ(arr({at(k, "passed"), at(k, "failed"), at(k, "issues")}), "[1, 0, []]");
  EQ(at(k, "library.overrides"), "[{line: 3, kind: 'kernel', name: 'edge', patterns: 2, of: 16}]");
  auto engine = [](const J& k, const char* rel) { const J r = find(at(k, "library.engine"), [&](const J& x) { return S(x, "relation") == rel; }); return arr({at(r, "reason_syn"), at(r, "program")}); };
  const J walk_edge = engine(k, "walkable");
  EQN(D(walk_edge.a[1], ""), D(walk_edge.a[0], "") + 1, js(walk_edge));
  EQ(engine(k, "judged"), "[1, 1]");
  OK(re(S(k, "summary"), "; src/reason.syn with 1 override\\(s\\)\\.$"), S(k, "summary"));
  // The walk: every current positive relation is walked, retracted or not.
  k = parse(reason_impl("syn.check", arg(kUse + kOwnWalk + kWalked)));
  EQ(arr({at(k, "passed"), at(k, "failed"), at(k, "library.overrides")}), "[1, 0, [{line: 3, kind: 'rel', name: 'walkable'}]]");
  EQ(engine(k, "walkable"), js(walk_edge));
  // A derive adds a rule to a library relation: here, what a clash denies is not walked.
  k = parse(reason_impl("syn.check", arg(kUse + kOwnEdge + "override rel walkable(edge: int)\nderive walkable(e) when relation(edge: e, negation: \"\", current: true), not clashes(e, _)\n"
                                         "expect impact(\"Ledger DB\").*.entity lacks [\"Checkout Service\"]\n")));
  EQ(arr({at(k, "passed"), at(k, "failed")}), "[1, 0]");
  // Under every strategy: the QPU runs the program's own circuit for the kernel it overrides, and agrees with the classical run;
  // the GPU's tables are src/reason.syn's, so WebGPU does not run.
  const J s = at(parse(reason_impl("syn.check", "{\"text\":" + quote(kUse + kOwnEdge + kWalked) + ",\"strategies\":true}")), "strategies");
  EQ(map(at(s, "ran"), [](const J& r) { return arr({at(r, "name"), at(r, "passed"), at(r, "failed")}); }), "[['classical', 1, 0], ['qpu', 1, 0]]");
  EQ(arr({at(s, "agree"), at(s, "differ"), at(s, "unavailable.0.name")}), "[true, 0, 'webgpu']");
  EQS(S(s, "unavailable.0.why"), "the program overrides kernel edge, and the GPU's tables are src/reason.syn's: qpu runs the program's circuit");
  // The session's knowledge, its caches and the reasoner's library are as they were.
  EQS(reason_impl("impact", "Ledger DB"), before);
  EQS(reason_impl("syn.check", arg("program denials\nexpect impact(\"Ledger DB\").*.entity lacks [\"Checkout Service\"]\n")), plain);
  OK(qr::active == nullptr);
}

}  // namespace synlang_test
