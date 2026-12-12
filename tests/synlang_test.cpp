// The .syn source language (src/formats.cpp: its parser and lowering; src/synlang.cpp: syn.compile and syn.check). Included by
// tests/run.cpp after the reasoner's suite, whose helpers it uses.
namespace synlang_test {
using namespace check;
using reason_test::Steps;
using reason_test::run;
using reason_test::re;
using reason_test::an;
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

}  // namespace synlang_test
