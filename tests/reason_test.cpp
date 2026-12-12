// The reasoner suite: scripts of reasoning ops over analyzed records (reason_impl in src/reason.cpp). Included by tests/run.cpp.
#include <regex>

namespace reason_test {
using namespace check;

typedef std::vector<std::string> Step;
typedef std::vector<Step> Steps;

std::string str_of(long n) { return std::to_string(n); }
Step ing(const std::string& ref, const std::string& commit, const std::string& time, const std::string& text) { return {"ingest", ref, commit, time, text}; }
Step ing(const std::string& ref, const std::string& commit, long time, const std::string& text) { return ing(ref, commit, str_of(time), text); }
std::string doc(const std::string& date, std::initializer_list<std::string> lines) {
  std::vector<std::string> v(lines);
  return "Date: " + date + "\n" + join(v, " ") + "\n";
}
Steps operator+(Steps a, const Steps& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
// A script runs on a fresh reasoner: one parsed result per step (state persists within a script).
std::vector<J> run(const Steps& steps) {
  reason_impl("reset", "");
  std::vector<J> out;
  for (auto& s : steps) {
    std::vector<std::string> args(s.begin() + 1, s.end());
    out.push_back(parse(reason_impl(s[0], join(args, "\t"))));
  }
  return out;
}
std::vector<J> tail(const std::vector<J>& v, size_t from) { return std::vector<J>(v.begin() + (long)std::min(from, v.size()), v.end()); }
J an(const std::string& text, const std::string& ref = "") { return parse(analyze_impl(text, ref)); }
const std::string& fid(const J& facts, const std::string& text) { return S(find(facts, [&](const J& f) { return S(f, "text") == text; }), "id"); }
bool re(const std::string& s, const char* pat) { return std::regex_search(s, std::regex(pat, std::regex::ECMAScript)); }
J sorted(J a) { std::sort(a.a.begin(), a.a.end(), [](const J& x, const J& y) { return js(x) < js(y); }); return a; }
J field(const J& a, const char* path) { return map(a, [&](const J& x) { return at(x, path); }); }
std::string edge3(const J& e) { return S(e, "subject") + " " + S(e, "predicate") + " " + S(e, "object"); }
J& mut(J& j, const std::string& k) { for (auto& m : j.o) if (m.first == k) return m.second; j.t = 'o'; j.o.push_back({k, J()}); return j.o.back().second; }
long unix_day(const std::string& date) { return day_of(date) * 86400L; }

const std::string ARCH1 = doc("2025-01-10", {"Checkout Service depends on Payment Gateway.", "Payment Gateway depends on Ledger DB.", "Latency of Checkout Service is 200 ms."});
const std::string ARCH2 = doc("2025-01-10", {"Checkout Service depends on Payment Gateway.", "Payment Gateway depends on Ledger DB.", "Latency of Checkout Service is 200 ms.", "Payment Gateway supersedes Legacy Billing."});
const std::string OPS = doc("2025-02-10", {"Latency of Checkout Svc is 450 ms.", "However, the Ledger DB baseline is skewed.", "Ledger DB blocks Archive Job.", "Checkout Service is cached."});
const char* ALL7[] = {"query", "", "", "", "", "", "", ""};
Step query(std::initializer_list<std::string> a) { Step s = {"query"}; s.insert(s.end(), a); return s; }
Step all_facts() { return Step(ALL7, ALL7 + 8); }

TEST("reason: structured sources reason with prose: a CSV figure breaks a JSON rule; a diff retracts a prose relation") {
  std::string csv = "service,latency_ms\nCheckout Service,450\n";
  std::string json = "{\"name\":\"Checkout Service\",\"limits\":{\"latency_ms\":300}}";
  std::string prose = "Date: 2025-01-01\nCheckout Service depends on Ledger DB.\n";
  std::string diff = "--- a/n.md\n+++ b/n.md\n@@ -1 +1 @@\n-Checkout Service depends on Ledger DB.\n+Checkout Service no longer depends on Ledger DB.\n";
  auto o = run({ing("metrics.csv", "c1", 1, csv), ing("limits.json", "c2", 2, json), ing("arch", "c3", 3, prose), {"rule_violations"}, ing("arch.diff", "c4", 4, diff), {"supersessions"}, {"impact", "Ledger DB"}});
  const J &v = o[3], &imp = o[6];
  EQN(at(v, "violations").a.size(), 1, js(v));
  EQS(S(v, "violations.0.certainty"), "definite");
  OK(re(S(v, "violations.0.statement.text"), "450 ms")); OK(re(S(v, "violations.0.rule.text"), "must not exceed 300 ms"));
  OK(!contains(js(imp), "Checkout Service"), js(imp));  // retracted: no longer walked
}
TEST("reason: a config diff's changed key is an update of the old value, not a conflict; a removed key is retracted; removed values stay history") {
  std::string rule = doc("2025-01-01", {"Checkout Service cache ttl must not exceed 15 minutes."});
  std::string cfg1 = "--- /dev/null\n+++ b/checkout.yaml\n@@ -0,0 +1,3 @@\n+service: Checkout Service\n+cache_ttl: 30m\n+retries: 3\n";
  std::string cfg2 = "--- a/checkout.yaml\n+++ b/checkout.yaml\n@@ -1,3 +1,2 @@\n service: Checkout Service\n-cache_ttl: 30m\n+cache_ttl: 10m\n-retries: 3\n";
  auto o = run({ing("rules", "c1", 1, rule), ing("cfg/a", "c2", 2, cfg1), {"rule_violations"}, ing("cfg/b", "c3", 3, cfg2),
                {"supersessions"}, {"conflicts"}, {"rule_violations"}, {"diff", "c2", "c3"}, {"query", "Checkout Service", "", "", "", "", "", "true"}});
  EQN(at(o[2], "violations").a.size(), 1, js(o[2]));  // 30m breaks the 15-minute bound
  const J hard = filter(at(o[4], "hard"), [](const J& h) { return starts(S(h, "older.text"), "Checkout Service"); });
  // The diff's own pairs, and the update of the first config's value (another source, an earlier commit).
  EQ(sorted(map(hard, [](const J& h) { return str(S(h, "older.source_ref") + " " + S(h, "older.text") + " -> " + S(h, "newer.text") + " " + S(h, "delta.reason")); })),
     "['cfg/a Checkout Service cache ttl is 30m. -> Checkout Service cache ttl is now 10m. value', "
     "'cfg/b Checkout Service cache ttl is 30m. -> Checkout Service cache ttl is now 10m. value', 'cfg/b Checkout Service retries is 3. -> Checkout Service retries is no longer 3. polarity']");
  EQ(at(find(hard, [](const J& h) { return S(h, "older.source_ref") == "cfg/b" && S(h, "delta.reason") == "value"; }), "delta"), "{ reason: 'value', from: '30m', to: '10m' }");
  OK(!contains(js(o[5]), "cache ttl"), js(o[5]));  // an update, not two conflicting values
  EQ(at(o[6], "violations"), "[]");  // the bound now holds: 30m was replaced
  EQ(map(at(o[7], "added_claims"), [](const J& c) { return at(c, "text"); }), "['Checkout Service cache ttl is now 10m.', 'Checkout Service retries is no longer 3.']");
  // History keeps the removed value (never current), as of no commit.
  const J removed = find(at(o[8], "facts"), [](const J& f) { return S(f, "source_ref") == "cfg/b" && S(f, "text") == "Checkout Service cache ttl is 30m."; });
  EQS(S(removed, "status"), "removed");
}
TEST("reason: workspaces: another corpus shares names, not entities, conflicts, rules or aging; audit, query, select and ask look at the active one") {
  std::string eng = doc("2025-03-01", {"Checkout Service depends on Ledger DB.", "Latency of Checkout Service is 200 ms.", "Latency of Checkout Service must not exceed 300 ms."});
  std::string news = "Workspace: News\nDate: 2008-01-05\nLatency of Checkout Service is 900 ms. Ledger DB was founded in 1990 for the Q3 2007 season.\n";
  auto o = run({ing("eng", "c1", unix_day("2025-03-01"), eng), {"audit"}, ing("nyt/1", "c2", unix_day("2008-01-05"), news),
                {"audit"}, {"conflicts"}, {"rule_violations"}, {"workspace", ""}, {"query", "Checkout Service"}, {"select", "{\"text\":\"900\"}"},
                {"select", "{\"text\":\"900\",\"workspace\":\"news\"}"}, {"ask", "Any rule violations?"},
                {"workspace", "news"}, {"audit"}, {"query", "Checkout Service"}, {"workspace", "*"}, {"audit"}, {"contexts"}});
  EQJ(at(o[3], "summary"), at(o[1], "summary"));  // the news story changes nothing the engineering audit says
  EQS(S(o[3], "workspace"), "main");
  EQ(o[4], "[]");                                  // 200 ms and 900 ms are about two different entities
  EQN(at(o[5], "violations").a.size(), 0, js(o[5]));  // nor does the rule reach the story's figure (it would break 300 ms)
  EQ(map(at(o[6], "workspaces"), [](const J& w) { return arr({at(w, "name"), at(w, "sources")}); }), "[['main', 1], ['news', 1]]");
  OK(!contains(js(o[7]), "900 ms"), js(o[7]));
  EQN(at(o[8], "facts").a.size(), 0);
  EQN(at(o[9], "facts").a.size(), 1);
  OK(!contains(S(o[10], "answer"), "900"), S(o[10], "answer"));
  EQS(S(o[11], "active"), "news");
  EQN((long)D(o[12], "summary.statements"), 2); EQN((long)D(o[12], "summary.sources"), 1);
  EQN((long)D(o[12], "summary.expired"), 1);  // the story's own window, judged at its own date
  OK(contains(js(o[13]), "900 ms"));
  EQN((long)D(o[15], "summary.statements"), 5);
  EQ(map(at(o[16], "contexts"), [](const J& c) { return arr({at(c, "name"), at(c, "workspace")}); }), "[['default', 'main'], ['news:default', 'news']]");
  EQ(map(at(o[16], "homonyms"), [](const J& h) { return at(h, "name"); }), "['checkout service', 'ledger database']");
  EQ(map(at(o[16], "homonyms.0.entities"), [](const J& e) { return at(e, "entity"); }), "['Checkout Service', 'Checkout Service (news)']");
}
TEST("reason: context isolation: a historical article and engineering notes share names, not entities, conflicts, rules, guardrails or aging") {
  std::string eng = doc("2025-03-01", {"Checkout Service depends on Ledger.", "Ledger capacity is 2 TB.", "Latency must not exceed 300 ms.", "Checkout Service is cached."});
  std::string hist = "Context: Roman history\nLedger capacity is 40 TB. Latency of Mint is 900 ms. However, the Ledger figures are unreliable. Ledger depends on Mint.\n";
  std::string inferred = "The Mint was founded in 1820 by the Senate. The Mint was closed in 1902. The Senate funded the Ledger.\n";
  auto r = tail(run({ing("eng", "c1", 1, eng), ing("hist", "c2", 2, hist), ing("mint", "c3", 3, inferred),
    {"contexts"}, {"conflicts"}, {"rule_violations"}, {"audit"}, {"entity", "Ledger"}, {"entity", "Ledger (roman history)"},
    {"select", "{\"context\":\"roman history\"}"}, {"impact", "Ledger"}, all_facts(), {"supersessions"}}), 3);
  const J &cx = r[0], &conf = r[1], &viol = r[2], &audit = r[3], &led = r[4], &hled = r[5], &sel = r[6], &imp = r[7], &all = r[8], &sup = r[9];
  EQN(at(sup, "hard").a.size(), 0, js(at(sup, "hard")));
  EQ(map(at(cx, "contexts"), [](const J& c) { return arr({at(c, "name"), at(c, "kind"), at(c, "sources")}); }),
     "[['default', 'operational', ['eng']], ['history', 'reference', ['mint']], ['roman history', 'reference', ['hist']]]", js(cx));
  EQS(S(cx, "contexts.0.as_of"), "2025-03-01"); OK(at(cx, "contexts.2.as_of").t == 'n');
  const J& ledger = find(at(cx, "homonyms"), [](const J& h) { return S(h, "name") == "ledger"; });
  EQ(field(at(ledger, "entities"), "entity"), "['Ledger', 'Ledger (history)', 'Ledger (roman history)']");
  // Two capacities of two Ledgers, and a 900 ms that no engineering rule bounds.
  EQN(conf.a.size(), 0, js(conf)); EQN(D(viol, "count"), 0, js(viol));
  EQ(at(led, "sources"), "['eng']"); EQ(at(hled, "sources"), "['hist']");
  // The history's caveat qualifies its own Ledger, not the engineering one or what depends on it.
  const J& f = find(at(all, "facts"), [](const J& x) { return S(x, "text") == "Checkout Service is cached."; });
  EQS(S(f, "context"), "default");
  J q = run({ing("eng", "c1", 1, eng), ing("hist", "c2", 2, hist), {"qualify", S(f, "id")}})[2];
  EQN(at(q, "reasons").a.size(), 0, js(at(q, "reasons")));
  OK(!contains(js(imp), "Mint"), js(imp));
  // History is not "now": its 1871 statements and the inferred account's do not age against the 2025 notes.
  EQN(D(audit, "summary.aging"), 0, js(at(audit, "aging")));
  OK(at(sel, "facts").a.size() >= 3 && every(at(sel, "facts"), [](const J& x) { return S(x, "context") == "roman history"; }));
  OK(every(at(sel, "edges"), [](const J& x) { return S(x, "context") == "roman history"; }) &&
     some(at(sel, "edges"), [](const J& x) { return S(x, "subject") == "Ledger (roman history)" && S(x, "object") == "Mint"; }), js(at(sel, "edges")));
  // Without the declaration the same text collides: one Ledger with two capacities, and a 900 ms the engineering latency rule bounds.
  std::string h2 = hist.substr(std::string("Context: Roman history\n").size());
  auto c = tail(run({ing("eng", "c1", 1, eng), ing("hist", "c2", 2, h2), {"conflicts"}, {"rule_violations"}}), 2);
  OK(some(c[0], [](const J& x) { return includes(at(x, "entities"), "Ledger"); }), js(c[0]));
  EQN(D(c[1], "count"), 1, js(c[1]));
}
TEST("reason: context isolation: an operational context ages against its own newest day, and records without a context share the default") {
  std::string a = doc("2023-01-01", {"Latency of Batch Job is 900 ms."});
  std::string b = "Context: Payments\nDate: 2025-06-01\nLatency of Checkout Service is 200 ms.\n";
  auto o = tail(run({ing("a", "c1", 1, a), ing("b", "c2", 2, b), {"audit"}, {"select", "{\"aging\":true}"}}), 2);
  EQN(D(o[0], "summary.aging"), 0, js(at(o[0], "aging"))); EQN(at(o[1], "facts").a.size(), 0);
  J given = run({ing("a", "c1", 1, a), ing("b", "c2", 2, b), {"audit", "2025-06-01"}})[2];
  EQN(D(given, "summary.aging"), 1);  // a date asked for is "now" for every operational context
}
TEST("reason: entity resolution: aliases and abbreviations merge into one profile") {
  J e = run({{"alias", "Checkout Service", "Payment Checkout"}, ing("a", "c1", 1, "Payment Checkout is owned by Pay Team."), ing("b", "c2", 2, "Checkout Svc is cached."), {"entity", "checkout-svc"}})[3];
  EQS(S(e, "entity"), "Checkout Service"); EQ(sorted(at(e, "sources")), "['a', 'b']"); OK(includes(at(e, "aliases"), "payment checkout"));
  EQN(at(e, "claims").a.size(), 2);
}
TEST("reason: schema 2 entities: canonical ids link variants across records; a bare base name joins its typed entity in either order") {
  auto o = run({ing("a", "c1", 1, "Checkout Service depends on Ledger DB."), ing("b", "c2", 2, "v2.4 checkout is slow. checkout-service calls Auth API."),
    ing("c", "c3", 3, "The edge cache fronts Checkout."), {"entity", "checkout"}, {"entity", "Checkout Service v2.4"}, {"stats"}});
  const J& e = o[3];
  EQS(S(e, "entity"), "Checkout Service"); EQS(S(e, "id"), "checkout-service"); EQS(S(e, "type"), "service");
  EQ(at(e, "versions"), "['v2.4']"); EQ(at(e, "sources"), "['a', 'b', 'c']");
  EQJ(o[4], e);  // a version in the name does not make another entity
  OK(!includes(at(o[5], "entities"), "Checkout"));
  auto r = run({ing("c", "c3", 3, "The edge cache fronts Checkout."), ing("a", "c1", 1, "Checkout Service depends on Ledger DB."), {"entity", "Checkout"}, {"stats"}});
  EQS(S(r[2], "entity"), "Checkout Service"); EQ(at(r[2], "sources"), "['a', 'c']"); OK(!includes(at(r[3], "entities"), "Checkout"));
}
TEST("reason: schema 2 statements keep modality and scope; edges keep strength and modality") {
  auto o = run({ing("a", "c1", 1, "Checkout Service is slow in EU production. Checkout Service should recover in Q3 2025. Report Tool reportedly uses Data Lake."),
    query({"Checkout Service", "", "", "", "", "", ""}), query({"", "", "uses", "", "", "", ""})});
  EQ(map(at(o[1], "facts"), [](const J& f) { return arr({at(f, "modality"), at(f, "scope")}); }),
     "[['observed', { region: 'EU', environment: 'production' }], ['hypothetical', { time_window: '2025-Q3' }]]");
  EQ(map(at(o[2], "edges"), [](const J& x) { return arr({at(x, "predicate"), at(x, "weight"), at(x, "modality")}); }), "[['uses', 0.6, 'observed']]");
}
TEST("reason: schema 1 records still load: entity names, observed and unscoped statements, full-strength edges") {
  std::string prov = "{\"source_ref\":\"old\",\"line\":1,\"offset\":0,\"length\":10}";
  std::string rec = "{\"source\":{\"ref\":\"old\",\"format\":\"text\",\"hash\":\"h\",\"applies\":\"2024\"},\"claims\":[{\"id\":\"k1\",\"kind\":\"claim\",\"claim\":\"Ledger DB is slow.\","
    "\"confidence\":0.8,\"valid_from\":\"\",\"status\":\"active\",\"tags\":[\"Ledger DB\"],\"provenance\":" + prov + "}],"
    "\"decisions\":[{\"id\":\"k2\",\"kind\":\"decision\",\"claim\":\"We decided to keep Ledger DB.\",\"confidence\":0.8,\"valid_from\":\"\",\"status\":\"active\",\"tags\":[\"Ledger DB\"],\"provenance\":" + prov + "}],"
    "\"caveats\":[],\"entities\":[\"Ledger DB\"],\"relationships\":[{\"id\":\"k3\",\"subject\":\"Fraud Check\",\"predicate\":\"blocks\",\"object\":\"Billing App\",\"provenance\":" + prov + "}],\"warnings\":[]}";
  auto o = run({{"add", "c1", "1", rec}, query({"Ledger DB", "", "", "", "", "", ""}), query({"", "", "blocks", "", "", "", ""}), {"entity", "Ledger DB"}});
  EQ(map(at(o[1], "facts"), [](const J& f) { return arr({at(f, "modality"), at(f, "scope")}); }), "[['observed', {}], ['decided', {}]]");
  EQ(map(at(o[2], "edges"), [](const J& x) { return arr({at(x, "subject"), at(x, "predicate"), at(x, "object"), at(x, "weight")}); }), "[['Fraud Check', 'blocks', 'Billing App', 1]]");
  EQS(S(o[3], "type"), "unknown");
}
TEST("reason: state evolution: history, introduced_in, current vs history queries") {
  auto o = run({ing("arch", "c1", 100, ARCH1), ing("arch", "c2", 200, ARCH2), {"history", "arch"}, {"introduced", "arch", "x"},
    query({"Legacy Billing", "", "", "", "", "", ""}), query({"Legacy Billing", "", "", "c1", "", "", "1"}), query({"Ledger DB", "", "", "", "", "", ""}), query({"Ledger DB", "", "", "", "", "", "1"})});
  const J& h = o[2];
  EQN(h.a.size(), 2); EQN(at(h, "0.removed").a.size(), 0);
  EQ(sorted(field(at(h, "1.added"), "text")), "['Payment Gateway supersedes Legacy Billing', 'Payment Gateway supersedes Legacy Billing.']");
  EQN(at(h, "1.removed").a.size(), 0);
  const J& added = find(at(h, "1.added"), [](const J& i) { return S(i, "kind") == "claim"; });
  EQS(S(run({ing("arch", "c1", 100, ARCH1), ing("arch", "c2", 200, ARCH2), {"introduced", "arch", S(added, "id")}})[2], "commit"), "c2");
  OK(o[3].t == 'n');
  EQN(at(o[4], "facts").a.size(), 1); EQN(at(o[5], "facts").a.size(), 0);  // commit filter with history
  EQN(at(o[6], "facts").a.size(), 1); EQN(at(o[7], "facts").a.size(), 2);  // current only vs full history
}
TEST("reason: query by predicate, kind and time window") {
  auto o = run({ing("arch", "c1", 100, ARCH1), ing("ops", "c2", 200, OPS), query({"", "", "depends_on", "", "", "", ""}), query({"", "caveat", "", "", "", "", ""}),
    query({"", "", "", "", "150", "300", ""}), query({"", "", "", "", "", "150", ""})});
  EQN(at(o[2], "edges").a.size(), 2); EQN(at(o[2], "facts").a.size(), 0);
  OK(at(o[3], "facts").a.size() >= 1 && every(at(o[3], "facts"), [](const J& f) { return S(f, "kind") == "caveat"; }) && at(o[3], "edges").a.empty());
  OK(every(at(o[4], "facts"), [](const J& f) { return S(f, "source_ref") == "ops"; })); OK(every(at(o[5], "facts"), [](const J& f) { return S(f, "source_ref") == "arch"; }));
}
TEST("reason: supersession: stale entities, with evidence") {
  J s = run({ing("arch", "c2", 200, ARCH2), {"supersessions"}})[1];
  EQ(at(s, "stale"), "['Legacy Billing']"); EQS(S(s, "supersedes.0.newer"), "Payment Gateway"); EQS(S(s, "supersedes.0.evidence.commit"), "c2");
}
TEST("reason: guardrails: caveats and constraints discount confidence; a constraint limits what it constrains or blocks, not the constrainer") {
  Step POL = ing("pol", "c2", 2, "Retention Policy constrains Ledger DB.");
  auto o = run({ing("ops", "c1", 1, OPS), POL, {"caveats", "Ledger DB"}, {"caveats", "Archive Job"}, {"caveats", "Retention Policy"}, {"qualify", "x"}});
  const J &cv = o[2], &ca = o[3], &cp = o[4], &q = o[5];
  EQN(at(cv, "caveats").a.size(), 1); EQ(field(at(cv, "constraints"), "subject"), "['Retention Policy']");
  EQ(map(at(ca, "constraints"), [](const J& c) { return str(S(c, "subject") + " " + S(c, "predicate")); }), "['Ledger DB blocks']"); EQN(at(cp, "constraints").a.size(), 0); OK(q.t == 'n');
  J facts = at(run({ing("ops", "c1", 1, OPS), POL, query({"", "claim", "", "", "", "", ""})})[2], "facts");
  auto rr = tail(run({ing("ops", "c1", 1, OPS), POL, {"qualify", fid(facts, "Ledger DB blocks Archive Job.")}, {"qualify", fid(facts, "Retention Policy constrains Ledger DB.")}}), 2);
  const J &r = rr[0], &own = rr[1];
  OK(at(r, "qualified").d && D(r, "confidence") < D(r, "base_confidence"));
  EQ(map(at(r, "reasons"), [](const J& x) { return arr({at(x, "type"), at(x, "entity")}); }), "[['caveat', 'Ledger DB'], ['constraint', 'Ledger DB']]");
  EQS(S(r, "reasons.0.evidence.source_ref"), "ops"); EQS(S(r, "reasons.1.text"), "Retention Policy constrains Ledger DB");
  EQ(field(at(own, "reasons"), "type"), "['caveat']");  // the statement of a constraint is not discounted by itself
}
TEST("reason: guardrails: a rule qualifies claims about what it limits, a measurement caveat only figures") {
  Step SRC = ing("s", "c1", 1, "Checkout Service must not exceed 300 ms. Latency of Checkout Service is 250 ms. Team Beta owns Checkout Service. "
                                "Metrics Pipeline measures Checkout Service. However, Metrics Pipeline data is skewed.");
  J facts = at(run({SRC, all_facts()})[1], "facts");
  auto o = tail(run({SRC, {"qualify", fid(facts, "Latency of Checkout Service is 250 ms.")}, {"qualify", fid(facts, "Team Beta owns Checkout Service.")}}), 1);
  EQ(map(at(o[0], "reasons"), [](const J& x) { return arr({at(x, "type"), at(x, "entity"), number(D(x, "hops"))}); }), "[['rule', 'Checkout Service', 0], ['caveat', 'Metrics Pipeline', 1]]");
  EQJ(at(o[1], "qualified"), boolean(false));
}
TEST("reason: guardrails propagate along typed edges: measured-by, depends-on (two hops), hedged edges count less, cycles end") {
  Steps src = {ing("m", "c1", 1, "Metrics Pipeline measures Checkout Service. However, Metrics Pipeline data is skewed. Checkout Service latency is 200 ms."),
    ing("d", "c2", 2, "Checkout Service depends on Ledger DB. Ledger DB latency must not exceed 50 ms. Storefront App depends on Checkout Service. Storefront App latency is 900 ms."),
    ing("h", "c3", 3, "Report Tool reportedly uses Data Lake. However, Data Lake has gaps. Report Tool is accurate."),
    ing("y", "c4", 4, "Alpha Service depends on Beta Service. Beta Service depends on Alpha Service. However, Alpha Service is flaky. Beta Service is stable.")};
  J facts = at(run(src + Steps{query({"", "claim", "", "", "", "", ""})})[4], "facts");
  auto q = tail(run(src + Steps{{"qualify", fid(facts, "Checkout Service latency is 200 ms.")}, {"qualify", fid(facts, "Storefront App latency is 900 ms.")},
                                {"qualify", fid(facts, "Report Tool is accurate.")}, {"qualify", fid(facts, "Beta Service is stable.")}}), 4);
  auto brief = [](const J& r) { return map(at(r, "reasons"), [](const J& x) { return arr({at(x, "type"), at(x, "entity"), number(D(x, "hops")), at(x, "factor")}); }); };
  EQ(brief(q[0]), "[['caveat', 'Metrics Pipeline', 1, 0.9], ['rule', 'Ledger DB', 1, 0.9]]");
  EQN(D(q[0], "base_confidence"), 0.8); EQN(D(q[0], "effective_confidence"), 0.648); EQN(D(q[0], "confidence"), 0.648);
  EQ(field(at(q[0], "reasons.0.via"), "edge"), "['Metrics Pipeline measures Checkout Service']"); EQS(S(q[0], "reasons.0.applies_to"), "Checkout Service");
  EQ(brief(q[1]), "[['caveat', 'Metrics Pipeline', 2, 0.95], ['rule', 'Ledger DB', 2, 0.95]]");
  EQ(field(at(q[1], "reasons.1.via"), "edge"), "['Checkout Service depends_on Ledger DB', 'Storefront App depends_on Checkout Service']");
  EQ(brief(q[2]), "[['caveat', 'Data Lake', 1, 0.94]]");  // the hedged edge (strength 0.6) passes less on
  EQ(brief(q[3]), "[['caveat', 'Alpha Service', 1, 0.9]]");  // the cycle back to Beta Service is not walked again
  J a = run({src[0], {"ask", "Can I trust Checkout Service?"}})[1];
  OK(re(S(a, "answer"), "confidence 0\\.8 -> 0\\.72 because caveat \\(However, Metrics Pipeline data is skewed\\.\\) inherited from Metrics Pipeline via Metrics Pipeline measures Checkout Service;"), S(a, "answer"));
}
TEST("reason: conflicts: value and polarity within a window; none across windows or sources") {
  std::string a = doc("2025-01-10", {"Latency of Checkout Service is 200 ms.", "Checkout Service is cached."}), b = doc("2025-06-10", {"Latency of Checkout Service is 450 ms.", "Checkout Service is not cached."});
  std::string c = doc("2024-06-10", {"Latency of Checkout Service is 450 ms."});
  auto o = run({ing("a", "c1", 1, a), ing("b", "c2", 2, b), {"conflicts"}, {"reset"}, ing("a", "c1", 1, a), ing("c", "c3", 3, c), {"conflicts"}, {"reset"}, ing("a", "c1", 1, a), ing("a", "c2", 2, a), {"conflicts"}});
  EQ(sorted(field(o[2], "reason")), "['polarity', 'value']");
  OK(S(o[2], "0.a.source_ref") != S(o[2], "0.b.source_ref")); OK(D(o[2], "0.a.provenance.line") >= 1);
  EQN(o[6].a.size(), 0); EQN(o[10].a.size(), 0);
}
TEST("reason: supersession: hard overrides (explicit, attribute update with delta and commit, owner change) and soft aging") {
  auto o = run({ing("arch", "c1", 1, ARCH2),
    ing("old", "c2", 2, doc("2024-03-01", {"Latency of Checkout Service is 200 ms.", "Ledger DB holds 4 TB."})),
    ing("new", "c3", 3, doc("2025-05-01", {"Latency of Checkout Service is 450 ms."})),
    ing("e1", "c4", 4, doc("2025-01-10", {"Error rate of Checkout Service is 2%."})), ing("e2", "c5", 5, doc("2025-02-10", {"Error rate of Checkout Service is now 5%."})),
    ing("t1", "c6", 6, "Team Alpha owns Billing App."), ing("t2", "c7", 7, "Team Beta owns Billing App."),
    {"supersessions"}, {"supersessions", "30", "2025-06-01"}});
  const J& s = o[7];
  EQ(field(at(s, "hard"), "kind"), "['explicit', 'update', 'update', 'owner_change']");
  const J &explicit_ = at(s, "hard.0"), &latency = at(s, "hard.1"), &errors = at(s, "hard.2"), &owner = at(s, "hard.3");
  EQS(S(explicit_, "older"), "Legacy Billing"); EQS(S(explicit_, "superseding_commit"), "c1"); EQ(at(s, "stale"), "['Legacy Billing']");
  EQ(at(latency, "delta"), "{ reason: 'value', from: '200', to: '450' }"); EQS(S(latency, "superseding_commit"), "c3");
  EQS(S(latency, "older.source_ref"), "old"); EQS(S(latency, "newer.source_ref"), "new"); EQS(S(latency, "attribute"), "latency of checkout service is # ms");
  EQ(at(errors, "delta"), "{ reason: 'value', from: '2', to: '5' }"); EQS(S(errors, "superseding_commit"), "c5");  // same year, but "is now"
  EQ(at(owner, "delta"), "{ reason: 'owner', from: 'Team Alpha', to: 'Team Beta' }"); EQS(S(owner, "superseding_commit"), "c7");
  EQS(S(s, "as_of"), "2025-05-01"); EQN(D(s, "stale_after_days"), 365);
  EQ(map(at(s, "soft"), [](const J& x) { return arr({at(x, "fact.text"), at(x, "age_days")}); }), "[['Ledger DB holds 4 TB.', 426]]");  // the replaced latency is not aging, it is overridden
  EQS(S(o[8], "as_of"), "2025-06-01"); OK(at(o[8], "soft").a.size() > at(s, "soft").a.size());
  EQN(run({ing("old", "c2", 2, doc("2024-03-01", {"Latency of Checkout Service is 200 ms."})), ing("new", "c3", 3, doc("2025-05-01", {"Latency of Checkout Service is 450 ms."})), {"conflicts"}})[2].a.size(), 0);
}
TEST("reason: conflicts: direct, scope overlap, scope-conditional and modality are told apart; only unresolved ones block a merge") {
  auto o = run({ing("eu", "c1", 1, doc("2025-01-10", {"Checkout Service latency is 200 ms in EU production."})),
    ing("us", "c2", 2, doc("2025-03-01", {"Checkout Service latency is 900 ms in US production."})),
    ing("all", "c3", 3, doc("2025-04-01", {"Checkout Service latency is 500 ms."})),
    ing("eu2", "c4", 4, doc("2025-05-01", {"Checkout Service latency is 300 ms in EU production."})), {"conflicts"}});
  auto c = [&](const std::string& k) -> const J& { return find(o[4], [&](const J& x) { return S(x, "a.source_ref") + "-" + S(x, "b.source_ref") == k; }); };
  EQ(sorted(map(o[4], [](const J& x) { return str(S(x, "a.source_ref") + "-" + S(x, "b.source_ref")); })), "['all-eu2', 'eu-all', 'eu-eu2', 'eu-us', 'us-all', 'us-eu2']");
  EQS(S(c("eu-us"), "type"), "scope_conditional"); EQJ(at(c("eu-us"), "unresolved"), boolean(false));
  EQ(at(c("eu-us"), "scope_diff"), "[{ dimension: 'region', a: 'EU', b: 'US' }]");
  EQS(S(c("eu-all"), "type"), "scope_overlap"); EQJ(at(c("eu-all"), "unresolved"), boolean(true));
  EQ(at(c("eu-all"), "scope_diff"), "[{ dimension: 'region', a: 'EU', b: null }, { dimension: 'environment', a: 'production', b: null }]");
  EQS(S(c("eu-eu2"), "type"), "direct"); EQJ(at(c("eu-eu2"), "unresolved"), boolean(true)); EQ(at(c("eu-eu2"), "scope_diff"), "[]");
  J m = run({ing("a", "c1", 1, doc("2025-01-10", {"Checkout Service is cached."})), ing("b", "c2", 2, doc("2025-01-11", {"Checkout Service should not be cached."})), {"conflicts"}})[2];
  EQN(m.a.size(), 0);  // different wording ("should"): not compared
  auto g = run({ing("eu", "c1", 1, doc("2025-01-10", {"Checkout Service latency is 200 ms in EU production."})), {"fork"},
    {"fork.ingest", "us", "c2", "2", doc("2025-03-01", {"Checkout Service latency is 900 ms in US production."})}, {"violations"},
    {"fork.ingest", "all", "c3", "3", doc("2025-04-01", {"Checkout Service latency is 500 ms."})}, {"violations"}});
  EQ(g[3], "[]");  // a context difference does not block a merge
  EQ(map(g[5], [](const J& v) { return arr({at(v, "type"), at(v, "conflict_type")}); }), "[['conflict', 'scope_overlap'], ['conflict', 'scope_overlap']]");
  J a = run({ing("eu", "c1", 1, doc("2025-01-10", {"Checkout Service latency is 200 ms in EU production."})), ing("us", "c2", 2, doc("2025-03-01", {"Checkout Service latency is 900 ms in US production."})),
    {"ask", "Any conflicts about Checkout Service?"}})[2];
  OK(re(S(a, "answer"), "No conflicting claims found about Checkout Service\\. .* differ by context \\(region EU vs US\\), not a contradiction\\."), S(a, "answer"));
}
TEST("reason: multi-hop traversal and impact with evidence chain") {
  auto o = run({ing("d1", "c1", 1, "Alpha Service depends on Beta Service."), ing("d2", "c2", 2, "Beta Service depends on Gamma Service."),
    {"traverse", "Alpha Service", "depends_on", "out", "3"}, {"traverse", "Alpha Service", "depends_on", "out", "1"}, {"impact", "Gamma Service", "5"}, {"traverse", "Alpha Service", "uses", "out", "3"}});
  EQ(field(o[2], "entity"), "['Beta Service', 'Gamma Service']"); EQ(field(at(o[2], "1.path"), "evidence.source_ref"), "['d1', 'd2']");
  EQN(o[3].a.size(), 1); EQ(field(o[4], "entity"), "['Beta Service', 'Alpha Service']"); EQS(S(o[4], "1.path.1.evidence.commit"), "c1");
  EQN(o[5].a.size(), 0);
}
TEST("reason: impact: what a change reaches (dependents, and what it constrains or blocks), path strength, predicate filter, max_hops, and a report with blast radius, critical path and cycles") {
  auto o = run({ing("d1", "c1", 1, doc("2025-01-10", {"Checkout Service depends on Payment Gateway.", "Payment Gateway reportedly depends on Ledger DB.",
      "Reporting Job depends on Ledger DB.", "Retention Policy constrains Ledger DB.", "Ledger DB depends on Checkout Service."})),
    {"impact", "Ledger DB", "5"}, {"impact", "Ledger DB", "5", "constrains"}, {"impact", "Ledger DB", "1"},
    {"impact.report", "Ledger DB", "5"}, {"impact.report", "Ledger DB", "5", "", "", "0.7"}, {"impact.report", "Nobody Here", "3"},
    {"impact", "Retention Policy", "5"}, {"impact.report", "Retention Policy", "5"}, {"impact.report", "Ledger DB", "5", "", "in"}});
  auto by = [&](const std::string& e) -> const J& { return find(o[1], [&](const J& r) { return S(r, "entity") == e; }); };
  // Retention Policy constrains Ledger DB: a change to Ledger DB does not reach the policy; a change to the policy reaches Ledger DB.
  EQ(sorted(field(o[1], "entity")), "['Checkout Service', 'Payment Gateway', 'Reporting Job']");
  EQN(D(by("Payment Gateway"), "strength"), 0.6); EQN(D(by("Payment Gateway"), "path.0.weight"), 0.6);  // hedged: "reportedly"
  EQS(S(by("Payment Gateway"), "path.0.edge"), "Payment Gateway depends_on Ledger DB");  // each hop names its edge as written
  EQN(D(by("Checkout Service"), "strength"), 0.6); EQN(D(by("Reporting Job"), "strength"), 1);
  EQ(o[2], "[]");  // Ledger DB constrains nothing
  EQN(o[3].a.size(), 2); OK(every(o[3], [](const J& r) { return D(r, "depth") == 1; }));
  const J& rep = o[4];
  EQS(S(rep, "entity"), "Ledger DB"); EQS(S(rep, "direction"), "affected"); EQN(D(rep, "reached"), 3); EQN(D(rep, "blast_radius"), 2.2);
  EQ(at(rep, "by_depth"), "[{ depth: 1, count: 2 }, { depth: 2, count: 1 }]");
  EQS(S(rep, "critical_path.entity"), "Checkout Service"); EQN(D(rep, "critical_path.strength"), 0.6);
  EQ(field(at(rep, "critical_path.path"), "predicate"), "['depends_on', 'depends_on']");
  const J& cs = find(at(rep, "nodes"), [](const J& x) { return S(x, "entity") == "Checkout Service"; });
  EQS(S(cs, "weakest_hop.from"), "Ledger DB"); EQS(S(cs, "weakest_hop.to"), "Payment Gateway"); EQN(D(cs, "weakest_hop.weight"), 0.6);
  EQ(at(rep, "cycles"), "[['Ledger DB', 'Payment Gateway', 'Checkout Service', 'Ledger DB']]");
  EQ(sorted(field(at(o[5], "nodes"), "entity")), "['Reporting Job']");  // min_strength 0.7 drops the hedged branch
  EQN(D(o[6], "reached"), 0); OK(at(o[6], "critical_path").t == 'n');
  EQ(map(o[7], [](const J& r) { return arr({at(r, "entity"), at(r, "depth")}); }), "[['Ledger DB', 1], ['Payment Gateway', 2], ['Reporting Job', 2], ['Checkout Service', 3]]");
  const J& pol = o[8];  // every path from the policy passes its constraint
  OK(every(at(pol, "nodes"), [](const J& n) { return at(n, "constraints").a.size() == 1 && S(n, "constraints.0.edge") == "Retention Policy constrains Ledger DB"; }));
  EQ(field(at(find(at(pol, "nodes"), [](const J& n) { return S(n, "entity") == "Ledger DB"; }), "constraints"), "predicate"), "['constrains']");
  // An explicit direction walks every predicate that way: "in" reaches whatever points at Ledger DB, the policy included.
  EQ(sorted(field(at(o[9], "nodes"), "entity")), "['Checkout Service', 'Payment Gateway', 'Reporting Job', 'Retention Policy']");
}
TEST("reason: diff: knowledge between commits as added, removed and modified claims and relations, new and resolved conflicts") {
  auto o = tail(run({ing("a", "c1", 1, doc("2025-01-10", {"Checkout Service depends on Payment Gateway.", "Latency of Checkout Service is 200 ms.", "Ledger DB holds 4 TB."})),
    ing("b", "c2", 2, doc("2025-01-20", {"Latency of Checkout Service is 450 ms."})),
    ing("a", "c3", 3, doc("2025-01-10", {"Checkout Service depends on Payment Gateway.", "Checkout Service depends on Ledger DB.", "Latency of Checkout Service is 450 ms."})),
    {"diff", "c1", "c2"}, {"diff", "c2", "c3"}, {"diff", "", "c1"}, {"diff", "c9", ""}, {"diff", "c1", ""}}), 3);
  const J &d12 = o[0], &d23 = o[1], &d01 = o[2], &bad = o[3], &d1n = o[4];
  EQ(at(d12, "sources_changed"), "['b']"); EQ(field(at(d12, "added_claims"), "text"), "['Latency of Checkout Service is 450 ms.']");
  EQN(at(d12, "new_conflicts").a.size(), 1); EQS(S(d12, "new_conflicts.0.type"), "direct"); EQN(at(d12, "resolved_conflicts").a.size(), 0);
  EQ(at(d23, "sources_changed"), "['a']");
  EQ(field(at(d23, "removed_claims"), "text"), "['Ledger DB holds 4 TB.']");
  EQ(map(at(d23, "added_relations"), [](const J& r) { return str(edge3(r)); }), "['Checkout Service depends_on Ledger DB']");
  EQN(at(d23, "modified_claims").a.size(), 1);
  EQ(field(at(d23, "modified_claims.0.changes"), "field"), "['text', 'value']");
  EQ(at(d23, "modified_claims.0.changes.1"), "{ field: 'value', from: '200', to: '450' }");
  EQS(S(d23, "modified_claims.0.after.commit"), "c3");
  EQN(at(d23, "new_conflicts").a.size(), 0); EQN(at(d23, "resolved_conflicts").a.size(), 1);
  EQN(at(d01, "added_claims").a.size(), 3); EQN(at(d01, "removed_claims").a.size(), 0); EQN(at(d01, "added_relations").a.size(), 1);
  EQ(bad, "{ error: 'unknown commit', commit: 'c9' }");
  EQS(S(d1n, "to"), "now"); EQ(at(d1n, "sources_changed"), "['a', 'b']"); EQN(at(d1n, "new_conflicts").a.size(), 0);
  EQ(run({ing("z", "c1", 5, "Alpha Service depends on Beta Service."), ing("a", "c2", 5, "Beta Service depends on Gamma Service."),
          {"add", "c3", "5", analyze_impl("Gamma Service uses Delta DB.", "y")}, ing("z", "c3", 5, "Alpha Service depends on Delta DB."), {"commits"}})[4],
     "[{ commit: 'c1', time: 5, sources: ['z'] }, { commit: 'c2', time: 5, sources: ['a'] }, { commit: 'c3', time: 5, sources: ['y', 'z'] }]");  // in the order added, not by name or time
}
TEST("reason: semdiff: two records of one source, with the cause told apart (source edit, reanalysis, both, none)") {
  std::string v1 = analyze_impl(doc("2025-01-10", {"Checkout Service depends on Payment Gateway.", "Latency of Checkout Service is 200 ms.", "Ledger DB holds 4 TB."}), "arch.md");
  std::string v2 = analyze_impl(doc("2025-01-10", {"Checkout Service depends on Payment Gateway.", "Latency of Checkout Service is 450 ms in EU.", "Retention Policy constrains Ledger DB."}), "arch.md");
  J old = parse(v1);  // as an older analyzer might have extracted it: lower confidence, a weaker relation
  std::string cur = S(old, "source.analyzer"), prev = std::to_string(atoi(cur.c_str()) - 1);
  mut(mut(old, "source"), "analyzer") = str(prev);
  mut(mut(old, "claims").a[1], "confidence") = number(0.6);
  mut(mut(old, "relationships").a[0], "weight") = number(0.6);
  std::string olds = js(old);
  auto o = run({{"semdiff", v1, v2}, {"semdiff", olds, v1}, {"semdiff", v1, v1}, {"semdiff", olds, v2}, {"semdiff", "nope", "{}"}});
  const J &edit = o[0], &re_ = o[1], &none = o[2], &both = o[3], &bad = o[4];
  EQS(S(edit, "cause"), "source_edit"); EQJ(at(edit, "analyzer"), obj({{"from", str(cur)}, {"to", str(cur)}}));
  EQN(at(edit, "modified_claims").a.size(), 1);
  EQ(field(at(edit, "modified_claims.0.changes"), "field"), "['text', 'value', 'scope']");
  EQ(at(edit, "modified_claims.0.changes.2.to"), "{ region: 'EU' }");
  EQ(field(at(edit, "removed_claims"), "text"), "['Ledger DB holds 4 TB.']");
  EQ(field(at(edit, "added_relations"), "predicate"), "['constrains']");
  OK(includes(at(edit, "added_entities"), "retention-policy"));
  EQS(S(re_, "cause"), "reanalysis"); EQJ(at(re_, "analyzer"), obj({{"from", str(prev)}, {"to", str(cur)}}));
  EQ(field(at(re_, "modified_claims"), "changes"), "[[{ field: 'confidence', from: 0.6, to: 0.8 }]]");
  EQ(field(at(re_, "modified_relations"), "changes"), "[[{ field: 'weight', from: 0.6, to: 1 }]]");
  EQN(at(re_, "added_claims").a.size() + at(re_, "removed_claims").a.size(), 0);
  EQS(S(none, "cause"), "none"); EQN(at(none, "modified_claims").a.size() + at(none, "added_claims").a.size() + at(none, "removed_claims").a.size(), 0);
  EQS(S(both, "cause"), "both");
  EQ(bad, "{ error: 'bad record' }");
}
TEST("reason: traversal results own their hops, and an alias renames the ends of cached hops") {
  auto o = run({ing("d1", "c1", 1, "Alpha Service depends on Beta Service. Beta Service depends on Gamma Service."),
    {"impact", "Gamma Service", "5"}, {"alias", "Beta Platform", "Beta Service"}, {"impact", "Gamma Service", "5"}, {"traverse", "Alpha Service", "depends_on", "out", "3"}});
  EQJ(at(o[1], "1.path.0"), at(o[1], "0.path.0"));  // equal hops (each result has its own copy, as JSON always does)
  EQ(field(o[3], "entity"), "['Beta Platform', 'Alpha Service']");
  EQ(map(at(o[3], "1.path"), [](const J& h) { return str(S(h, "from") + ">" + S(h, "to")); }), "['Gamma Service>Beta Platform', 'Beta Platform>Alpha Service']");
  EQ(map(at(o[4], "1.path"), [](const J& h) { return str(S(h, "from") + ">" + S(h, "to")); }), "['Alpha Service>Beta Platform', 'Beta Platform>Gamma Service']");
}
TEST("reason: what-if: fork, violations, merge only when clean") {
  auto o = run({ing("arch", "c1", 1, ARCH2), {"fork"}, {"fork.ingest", "h", "x", "2", doc("2025-01-10", {"Latency of Checkout Service is 900 ms."})}, {"violations"}, {"merge"},
    query({"Checkout Service", "claim", "", "", "", "", ""}),
    {"fork"}, {"fork.ingest", "h2", "x", "2", "Billing App depends on Legacy Billing."}, {"violations"},
    {"fork"}, {"fork.ingest", "h3", "x", "2", "Region Map is eu."}, {"violations"}, {"merge"}, {"stats"}});
  EQS(S(o[3], "0.type"), "conflict"); EQJ(at(o[4], "merged"), boolean(false)); EQN(at(o[5], "facts").a.size(), 2);  // fork discarded from main
  EQS(S(o[8], "0.type"), "depends_on_stale"); EQS(S(o[8], "0.edge"), "Billing App depends_on Legacy Billing");
  EQ(o[11], "[]"); EQJ(at(o[12], "merged"), boolean(true)); EQN(D(o[13], "sources"), 2);
  EQS(S(run({{"merge"}})[0], "error"), "no fork");
}
TEST("reason: add ingests analyzer JSON identically to ingest (git-store path)") {
  std::string rec = analyze_impl(OPS, "ops");
  J viaAdd = run({{"add", "c1", "5", rec}, {"entity", "Ledger DB"}})[1], viaIngest = run({ing("ops", "c1", 5, OPS), {"entity", "Ledger DB"}})[1];
  EQJ(viaAdd, viaIngest); OK(at(viaAdd, "claims").a.size() >= 1);
  EQS(S(run({{"add", "c", "1", "not json"}})[0], "error"), "bad record");
}
TEST("reason: ask: deterministic QA routes to reasoning with cited evidence") {
  auto o = tail(run({ing("arch", "c1", 100, ARCH1), ing("arch", "c2", 200, ARCH2), ing("ops", "c3", 300, OPS),
    {"ask", "What depends on Ledger DB?"}, {"ask", "What does Checkout Service depend on?"}, {"ask", "What changed in arch?"}, {"ask", "Any conflicts?"},
    {"ask", "Can I trust Ledger DB?"}, {"ask", "What is stale?"}, {"ask", "What do we know about checkout-svc?"}, {"ask", "Tell me about Unicorns"}}), 3);
  const J &dep = o[0], &dependsOn = o[1], &hist = o[2], &conf = o[3], &trust = o[4], &stale = o[5], &prof = o[6], &none = o[7];
  EQS(S(dep, "intent"), "impact"); OK(re(S(dep, "answer"), "Payment Gateway")); OK(re(S(dep, "answer"), "Checkout Service")); OK(at(dep, "evidence").a.size() >= 2);
  EQS(S(dependsOn, "intent"), "dependencies"); OK(re(S(dependsOn, "answer"), "Ledger DB"));
  EQS(S(hist, "intent"), "history"); OK(re(S(hist, "answer"), "Legacy Billing"));
  EQS(S(conf, "intent"), "conflicts"); OK(re(S(conf, "answer"), "Unresolved conflict \\(value\\)")); EQN(at(conf, "evidence").a.size(), 2);
  EQS(S(trust, "intent"), "guardrails"); OK(re(S(trust, "answer"), "skewed")); OK(re(S(trust, "answer"), "->"));
  EQS(S(stale, "intent"), "supersession"); OK(re(S(stale, "answer"), "Legacy Billing is stale"));
  EQS(S(prof, "intent"), "profile"); EQS(S(prof, "entity"), "Checkout Service");
  OK(every(at(prof, "evidence"), [](const J& e) { return !S(e, "commit").empty() && D(e, "provenance.line") >= 1; }));
  EQS(S(none, "intent"), "unknown"); OK(re(S(none, "answer"), "Known entities"));
}
TEST("reason: guardrails: a statement counts at most the three strongest inherited guardrails and says how many more it reached") {
  std::vector<std::string> caveats;
  for (auto x : {"Alpha", "Beta", "Gamma", "Delta", "Epsilon"}) caveats.push_back(std::string("However, the ") + x + " Store figures are estimated.");
  Steps hub = {ing("arch", "c1", 1, doc("2025-01-10", {"Checkout Service reportedly depends on Alpha Store.", "Checkout Service depends on Beta Store.",
      "Checkout Service depends on Gamma Store.", "Checkout Service depends on Delta Store.", "Delta Store depends on Epsilon Store.", "Latency of Checkout Service is 200 ms."})),
    ing("ops", "c2", 2, "Date: 2025-01-11\n" + join(caveats, " ") + "\n")};
  std::string id = fid(at(run(hub + Steps{all_facts()})[2], "facts"), "Latency of Checkout Service is 200 ms.");
  auto o = tail(run(hub + Steps{{"qualify", id}, {"explain", id}}), 2);
  const J &q = o[0], &ex = o[1];
  // Alpha is reached over a hedged edge (0.94) and Epsilon over two hops (0.95): the three direct dependencies (0.9) count.
  EQ(map(at(q, "reasons"), [](const J& r) { return arr({at(r, "entity"), at(r, "factor"), at(r, "hops")}); }), "[['Beta Store', 0.9, 1], ['Gamma Store', 0.9, 1], ['Delta Store', 0.9, 1]]");
  EQN(D(q, "inherited_omitted"), 2); EQN(D(q, "effective_confidence"), 0.583);
  EQN(D(ex, "inherited_omitted"), 2); EQN(at(ex, "proof.penalties").a.size(), 3); EQN(D(ex, "effective_confidence"), D(q, "effective_confidence"));
}
TEST("reason: the conflict scan kept between calls (only changed buckets re-scanned) equals a full scan, through versions, aliases and forks") {
  double seed = 7;  // the same generator as JavaScript numbers: doubles, so the same corpus
  auto rnd = [&]() { seed = std::fmod(seed * 1103515245 + 12345, 2147483648.0); return seed / 2147483648.0; };
  const char* E[] = {"Checkout Service", "Payment Gateway", "Ledger DB", "Search API", "Billing App", "Auth Proxy"};
  auto pick = [&](const char* const* a, size_t n) { return std::string(a[(size_t)std::floor(rnd() * n)]); };
  auto line = [&]() {
    std::string x = pick(E, 6);
    double n = 10 * (1 + std::floor(rnd() * 5)), r = rnd();
    if (r < 0.35) return "Latency of " + x + " is " + check::num(n) + " ms.";
    if (r < 0.55) return rnd() < 0.5 ? x + " is cached." : x + " is not cached.";
    if (r < 0.7) return "Latency of " + x + " is now " + check::num(n) + " ms.";
    if (r < 0.85) return x + " depends on " + pick(E, 6) + ".";
    const char* R[] = {"EU", "US"};
    return "Error rate of " + x + " is " + check::num(n / 10) + "% in " + pick(R, 2) + ".";
  };
  Steps steps;
  for (int i = 0; i < 40; i++) {
    std::vector<std::string> ls;
    for (int k = 0; k < 4; k++) ls.push_back(line());
    std::string date = "2025-0" + std::to_string(1 + (i % 9)) + "-1" + std::to_string(i % 10);
    steps.push_back(ing("s" + std::to_string(i % 9), "c" + std::to_string(i), i + 1, "Date: " + date + "\n" + join(ls, " ") + "\n"));
    if (i == 17) steps.push_back({"alias", "Checkout Service", "Checkout Svc", "Search API"});
    if (i == 25) { steps.push_back({"fork"}); steps.push_back(ing("s3", "f1", 99, doc("2025-09-09", {"Latency of Ledger DB is 999 ms."}))); steps.push_back({"merge"}); }
  }
  Steps end = {{"conflicts"}, {"supersessions"}, {"audit"}};
  auto fresh = run(steps + end);
  Steps inter;
  for (auto& s : steps) { inter.push_back(s); inter.push_back({"conflicts"}); }
  auto kept = run(inter + end);
  fresh = tail(fresh, fresh.size() - 3); kept = tail(kept, kept.size() - 3);
  OK(fresh[0].a.size() > 5 && at(fresh[1], "hard").a.size() > 2);  // the corpus exercises it
  for (int i = 0; i < 3; i++) EQJ(kept[i], fresh[i]);
}
TEST("reason: actors: parallel ingest_batch equals serial ingest; bench is deterministic; perf counters add up") {
  std::vector<std::vector<std::string>> docs = {{"arch", "c1", "100", ARCH1}, {"ops", "c2", "200", OPS}, {"arch", "c3", "300", ARCH2}};
  Steps ser;
  std::vector<std::string> recs;
  for (auto& d : docs) { ser.push_back(ing(d[0], d[1], d[2], d[3])); recs.push_back(join(d, "\t")); }
  auto serial = tail(run(ser + Steps{{"conflicts"}, {"impact", "Ledger DB", "5"}, {"stats"}}), 3);
  auto batch = run({{"ingest_batch", join(recs, "\x1e")}, {"conflicts"}, {"impact", "Ledger DB", "5"}, {"stats"}});
  EQN(D(batch[0], "docs"), 3); EQN(D(batch[0], "bad"), 0);
  for (int i = 0; i < 3; i++) EQJ(batch[i + 1], serial[i]);
  auto bp = run({{"bench", "2000"}, {"perf"}});
  const J &b = bp[0], &p = bp[1];
  // Both modes make the same fused launches of the same chunks; only the pool schedules helper actors (with workers).
  EQJ(at(b, "identical"), boolean(true)); EQN(at(b, "runs").a.size(), 2); EQN(D(b, "runs.0.messages"), 0);
  EQN(D(b, "runs.0.launches"), D(b, "runs.1.launches")); EQN(D(b, "runs.0.chunks"), D(b, "runs.1.chunks"));
  const bool pool = D(p, "workers") > 0;
  OK(pool ? D(b, "runs.0.launches") > 0 && D(b, "runs.1.messages") > 0 : D(b, "runs.1.messages") == 0, jstr(b));
  OK(D(p, "handled") <= D(p, "sent") && D(p, "chunks") >= D(p, "caller_chunks"), jstr(p));  // a helper may run after its launch is done
  OK(some(at(p, "ops"), [&](const J& o) { return S(o, "op") == "traverse" && (pool ? D(o, "launches") > 0 : D(o, "launches") == 0); }), jstr(at(p, "ops")));
}
TEST("reason: unix times and large offsets survive exactly (no %g rounding)") {
  const long now = 1733400123;
  std::string pad;
  for (int i = 0; i < 60001; i++) pad += "Filler line here. ";
  pad += "\n";  // deduped to one claim; next line's offset 1080018 > 1e6
  auto o = run({ing("big", "c1", now, pad + "Alpha Service depends on Beta Service."), {"history", "big"}, query({"", "", "depends_on", "", "", "", ""}), {"introduced", "big", "nope"}});
  EQN(D(o[1], "0.time"), now); EQN(D(o[2], "edges.0.time"), now);
  OK(D(o[2], "edges.0.provenance.offset") > 1e6);
  EQN(D(o[2], "edges.0.provenance.offset"), D(an(pad + "Alpha Service depends on Beta Service.", "big"), "relationships.0.provenance.offset"));
  OK(o[3].t == 'n');
}
TEST("reason: read-only ops do not register the names they look up") {
  auto o = run({ing("a", "c1", 1, "Alpha Service depends on Beta Service."), {"entity", "Nobody Here"}, {"caveats", "Ghost"}, {"traverse", "Phantom Thing", "", "", ""},
    query({"Unseen", "", "", "", "", "", ""}), {"stats"}, {"ask", "Tell me about unicorns"}});
  EQ(at(o[5], "entities"), "['Alpha Service', 'Beta Service']");
  OK(!re(S(o[6], "answer"), "Nobody|Ghost|Phantom|Unseen"));
}
TEST("reason: what-if: a fork that supersedes an existing dependency is a violation; fork.<main-only op> is refused") {
  auto o = run({ing("a", "c1", 1, "Billing App depends on Legacy Billing."), {"fork"}, {"fork.ingest", "b", "c2", "2", "New Billing supersedes Legacy Billing."}, {"violations"}, {"merge"}, {"stats"},
    {"fork"}, {"fork.reset"}, {"fork.merge"}, {"fork.violations"}, {"fork.fork"}, {"stats"}});
  EQN(o[3].a.size(), 1); EQS(S(o[3], "0.type"), "depends_on_stale"); EQS(S(o[3], "0.edge"), "Billing App depends_on Legacy Billing");
  EQJ(at(o[4], "merged"), boolean(false)); EQN(D(o[5], "sources"), 1);
  for (int i = 7; i < 11; i++) EQS(S(o[i], "error"), "not a fork op");
  EQN(D(o[11], "facts"), 1);  // main store untouched
  // a violation already present in the main store is not blamed on the fork
  auto p = run({ing("a", "c1", 1, "Billing App depends on Legacy Billing. New Billing supersedes Legacy Billing."), {"fork"}, {"fork.ingest", "h", "x", "2", "Region Map is eu."}, {"violations"}});
  EQ(p[3], "[]");
}
TEST("reason: dates in statements: a month and day, a year and month numbers, are time words, not the wording that is compared") {
  auto o = run({ing("a", "c1", 1, "Latency of Checkout Service was 200 ms on February 12."), ing("b", "c2", 2, "Latency of Checkout Service was 300 ms on February 12."),
    ing("c", "c3", 3, "Uptime of Ledger DB was 99 percent on 2025-03-01."), ing("d", "c4", 4, "Uptime of Ledger DB was 97 percent on 2025-03-01."), {"conflicts"}});
  EQ(map(o[4], [](const J& c) { return arr({at(c, "entities.0"), at(c, "reason"), at(c, "type")}); }), "[['Checkout Service', 'value', 'direct'], ['Ledger DB', 'value', 'direct']]");
}

// A small knowledge base for proofs, select and audit.
const Steps KB4 = {
  ing("arch", "c1", 1, doc("2025-01-10", {"Checkout Service depends on Payment Gateway.", "Payment Gateway reportedly depends on Ledger DB.", "Latency of Checkout Service is 200 ms.",
    "Retention Policy constrains Ledger DB.", "Metrics Pipeline measures Checkout Service.", "We decided to use Legacy Billing for refunds."})),
  ing("ops", "c2", 2, doc("2025-02-10", {"Latency of Checkout Svc is 450 ms.", "However, the Metrics Pipeline baseline is skewed.", "Error rate of Payment Gateway is 2% in EU.",
    "Uptime of Ledger DB was 99% in Q3 2024."})),
  ing("sre", "c3", 3, doc("2025-02-12", {"Error rate of Payment Gateway is 5% in US.", "Error rate of Payment Gateway is 3%.", "Report Tool depends on Legacy Billing."})),
  ing("plan", "c4", 4, doc("2025-03-01", {"Payment Gateway supersedes Legacy Billing.", "Checkout Service must not exceed 300 ms.", "Something happened today."}))};
std::vector<J> run4(const Steps& steps) { return tail(run(KB4 + steps), KB4.size()); }
J texts(const J& r) { return field(at(r, "facts"), "text"); }
J rels(const J& r) { return map(at(r, "edges"), [](const J& e) { return str(edge3(e)); }); }

TEST("reason: proofs: every answer carries a tree of steps with rules, confidence, supporting records, penalties and open conflicts") {
  auto o = run4({{"ask", "What depends on Ledger DB?"}, {"ask", "Can I trust Checkout Service?"}, {"ask", "Any conflicts?"},
    {"ask", "What is stale?"}, {"ask", "Tell me about Ledger DB"}, {"ask", "What is affected by Retention Policy?"}});
  const J &imp = o[0], &trust = o[1], &conf = o[2], &stale = o[3], &prof = o[4], &pol = o[5];
  const J& p = at(imp, "proof");
  EQS(S(p, "conclusion"), S(imp, "answer")); EQ(at(p, "rules"), "['edge', 'transitive_dependency']");
  // Changing Ledger DB affects what depends on it; the policy that constrains it is not affected by it.
  EQ(map(at(p, "steps"), [](const J& s) { return arr({at(s, "claim"), at(s, "rule"), at(s, "confidence")}); }),
     "[['Changing Ledger DB affects Payment Gateway', 'edge', 0.6], ['Changing Ledger DB affects Checkout Service', 'transitive_dependency', 0.6]]");
  EQ(field(at(p, "steps.1.steps"), "claim"), "['Payment Gateway depends_on Ledger DB', 'Checkout Service depends_on Payment Gateway']");
  EQN(D(p, "confidence"), 0.6);  // the weakest thing it asserts
  EQ(map(at(p, "penalties"), [](const J& x) { return arr({at(x, "type"), at(x, "edge")}); }), "[['weak_edge', 'Payment Gateway depends_on Ledger DB']]");
  // Changing the policy reaches Ledger DB and everything that depends on it, each path through the constraint.
  EQ(map(at(pol, "proof.steps"), [](const J& s) { return arr({at(s, "claim"), at(s, "confidence")}); }),
     "[['Changing Retention Policy affects Ledger DB', 1], ['Changing Retention Policy affects Payment Gateway', 0.6], ['Changing Retention Policy affects Checkout Service', 0.6]]");
  EQ(map(at(pol, "proof.penalties"), [](const J& x) { return arr({at(x, "type"), at(x, "edge")}); }),
     "[['constraint_on_path', 'Retention Policy constrains Ledger DB'], ['weak_edge', 'Payment Gateway depends_on Ledger DB']]");
  OK(every(at(p, "support"), [](const J& e) { return !S(e, "source_ref").empty() && !S(e, "commit").empty() && D(e, "provenance.length") > 0; }));
  EQN(at(trust, "proof.steps").a.size(), 5);  // one per claim about Checkout Service
  const J& lat = find(at(trust, "proof.steps"), [](const J& s) { return S(s, "claim") == "Latency of Checkout Service is 200 ms."; });
  EQS(S(lat, "rule"), "guardrail.discount"); EQ(field(at(lat, "steps"), "rule"), "['stated', 'guardrail.rule', 'guardrail.caveat.inherited', 'guardrail.constraint.inherited']");
  EQ(field(at(lat, "steps.2.steps"), "claim"), "['Metrics Pipeline measures Checkout Service']");
  double mn = 1e9;
  for (auto& s : at(trust, "proof.steps").a) mn = std::min(mn, D(s, "confidence"));
  EQN(D(trust, "proof.confidence"), mn);
  EQN(at(trust, "proof.conflicts").a.size(), 1);  // the latency figures disagree
  OK(every(at(trust, "proof.penalties"), [](const J& x) { return D(x, "factor") > 0 && D(x, "factor") < 1; }));
  EQ(sorted(field(at(conf, "proof.steps"), "rule")), "['conflict.value_mismatch', 'conflict.value_mismatch', 'context_difference.scope']");
  EQN(at(conf, "proof.conflicts").a.size(), 2);
  OK(at(find(at(conf, "proof.steps"), [](const J& s) { return starts(S(s, "rule"), "context"); }), "confidence").t == 'n');
  EQN(D(conf, "proof.confidence"), 0.8);  // context differences are not part of the conclusion's strength
  EQ(field(at(conf, "proof.steps.0.steps"), "rule"), "['stated', 'stated']");
  OK(includes(at(stale, "proof.rules"), "supersession.explicit"));
  OK(at(prof, "proof.confidence").t == 'n');
  std::vector<std::string> rules;
  for (auto& s : at(prof, "proof.steps").a) if (std::find(rules.begin(), rules.end(), S(s, "rule")) == rules.end()) rules.push_back(S(s, "rule"));
  std::sort(rules.begin(), rules.end());
  EQJ(jstrs(rules), L("['edge', 'stated']"));
}
TEST("reason: explain: a statement's effective confidence proved, with the conflicts and overrides it is part of") {
  J facts = at(run4({all_facts()})[0], "facts");
  auto o = run4({{"explain", fid(facts, "Latency of Checkout Service is 200 ms.")}, {"explain", fid(facts, "Report Tool depends on Legacy Billing.")}, {"explain", "nope"}});
  const J &lat = o[0], &plain = o[1], &none = o[2];
  EQS(S(lat, "fact.text"), "Latency of Checkout Service is 200 ms."); EQN(D(lat, "base_confidence"), 0.8);
  EQN(D(lat, "proof.confidence"), D(lat, "effective_confidence")); OK(D(lat, "effective_confidence") < 0.8);
  EQ(field(at(lat, "proof.steps.0.steps"), "rule"), "['stated', 'guardrail.rule', 'guardrail.caveat.inherited', 'guardrail.constraint.inherited', 'conflict.value_mismatch']");
  EQN(at(lat, "proof.conflicts").a.size(), 1); EQN(at(lat, "proof.penalties").a.size(), 3);
  EQS(S(plain, "proof.steps.0.rule"), "guardrail.discount");  // Legacy Billing is superseded: stale
  EQ(field(at(plain, "proof.penalties"), "type"), "['stale']");
  OK(none.t == 'n');
}
TEST("reason: select: filters compose; statements and relations; as of a commit, added between commits, reachable from an entity") {
  auto o = run4({{"select", "{\"entity\":\"checkout-service\",\"kind\":\"claim\"}"}, {"select", "{\"kind\":\"claim\",\"min_effective_confidence\":0.7}"}, {"select", "{\"has_conflict\":true}"},
    {"select", "{\"conflict_type\":\"scope_conditional\"}"}, {"select", "{\"scope\":{\"region\":\"eu\"}}"}, {"select", "{\"scope\":{\"time_window\":\"2024\"}}"},
    {"select", "{\"predicate\":\"depends_on\",\"reachable_from\":{\"entity\":\"Checkout Service\",\"max_hops\":1}}"}, {"select", "{\"added_between\":[\"c2\",\"c4\"],\"kind\":\"relationship\"}"},
    {"select", "{\"as_of\":\"c2\",\"entity\":\"Payment Gateway\"}"}, {"select", "{\"modality\":\"rule\"}"}, {"select", "{\"text\":\"ERROR RATE\",\"unscoped\":true}"},
    {"select", "{\"kind\":\"claim\",\"limit\":2}"}, {"select", "{\"qualified\":false,\"kind\":\"claim\"}"}, {"select", ""},
    {"select", "{\"bogus\":1}"}, {"select", "{\"as_of\":\"c9\"}"}, {"select", "{\"scope\":{\"planet\":\"mars\"}}"}, {"select", "{\"kind\":\"rumour\"}"}, {"select", "[1]"},
    all_facts()});
  EQ(texts(o[0]), "['Checkout Service depends on Payment Gateway.', 'Latency of Checkout Service is 200 ms.', 'Metrics Pipeline measures Checkout Service.',"
                  " 'Latency of Checkout Svc is 450 ms.', 'Checkout Service must not exceed 300 ms.']");
  EQN(at(o[0], "edges").a.size(), 0);
  OK(at(o[1], "facts").a.size() > 0 && every(at(o[1], "facts"), [](const J& f) { return D(f, "effective_confidence") >= 0.7; }));
  EQ(texts(o[2]), "['Latency of Checkout Service is 200 ms.', 'Latency of Checkout Svc is 450 ms.', 'Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 3%.']");
  EQ(texts(o[3]), "['Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 5% in US.']");
  EQ(texts(o[4]), "['Error rate of Payment Gateway is 2% in EU.']"); EQ(texts(o[5]), "['Uptime of Ledger DB was 99% in Q3 2024.']");
  EQ(rels(o[6]), "['Checkout Service depends_on Payment Gateway', 'Payment Gateway depends_on Ledger DB']"); EQN(at(o[6], "facts").a.size(), 0);
  EQ(rels(o[7]), "['Report Tool depends_on Legacy Billing', 'Payment Gateway supersedes Legacy Billing']"); EQN(at(o[7], "facts").a.size(), 0);
  EQ(texts(o[8]), "['Checkout Service depends on Payment Gateway.', 'Payment Gateway reportedly depends on Ledger DB.', 'Error rate of Payment Gateway is 2% in EU.']");
  EQ(texts(o[9]), "['Checkout Service must not exceed 300 ms.']");
  EQ(texts(o[10]), "['Error rate of Payment Gateway is 3%.']");
  EQN(at(o[11], "facts").a.size(), 2); EQJ(at(o[11], "truncated"), boolean(true)); OK(D(o[11], "count.facts") > 2);
  OK(every(at(o[12], "facts"), [](const J& f) { return D(f, "effective_confidence") == D(f, "confidence"); }));
  EQN(D(o[13], "count.facts"), at(o.back(), "facts").a.size()); EQN(D(o[13], "count.edges"), at(o.back(), "edges").a.size());  // no filter: everything current
  EQJ(arr({o[14], o[15], o[16], o[17], o[18]}), L("[{ error: 'unknown filter', key: 'bogus' }, { error: 'unknown commit', commit: 'c9' }, { error: 'unknown scope dimension', dimension: 'planet' },"
                                                  " { error: 'unknown kind', kind: 'rumour' }, { error: 'bad filter' }]"));
}
TEST("reason: select: superseded statements say what supersedes them (an update or a new owner), as of the selected state") {
  auto o = tail(run4({ing("arch2", "c5", 5, doc("2025-03-05", {"Latency of Checkout Service is now 250 ms.", "Team Alpha owns Checkout Service."})),
    ing("org", "c6", 6, doc("2025-03-06", {"Team Beta owns Checkout Service."})),
    {"select", "{\"superseded\":true}"}, {"select", "{\"superseded\":false,\"text\":\"checkout service\"}"}, {"select", "{\"superseded\":true,\"as_of\":\"c5\"}"}}), 2);
  const J &sup = o[0], &cur = o[1], &then = o[2];
  EQ(map(at(sup, "facts"), [](const J& f) { return arr({at(f, "text"), at(f, "superseded_by.kind")}); }),
     "[['Latency of Checkout Service is 200 ms.', 'update'], ['Latency of Checkout Svc is 450 ms.', 'update'], ['Team Alpha owns Checkout Service.', 'owner_change']]");
  EQ(at(sup, "facts.0.superseded_by.delta"), "{ reason: 'value', from: '200', to: '250' }");
  EQS(S(sup, "facts.0.superseded_by.by.text"), "Latency of Checkout Service is now 250 ms."); EQS(S(sup, "facts.0.superseded_by.by.commit"), "c5");
  EQ(at(sup, "facts.2.superseded_by.delta"), "{ reason: 'owner', from: 'Team Alpha', to: 'Team Beta' }"); EQS(S(sup, "facts.2.superseded_by.by.commit"), "c6");
  EQN(at(sup, "edges").a.size(), 0);  // a statement filter
  OK(includes(texts(cur), "Latency of Checkout Service is now 250 ms.") &&
     every(at(cur, "facts"), [](const J& f) { return at(f, "superseded_by").t == 'n' && !re(S(f, "text"), "200 ms|450 ms|Team Alpha"); }));
  EQ(texts(then), "['Latency of Checkout Service is 200 ms.', 'Latency of Checkout Svc is 450 ms.']");  // before Team Beta
}
TEST("reason: audit: open conflicts, low confidence, ungrounded statements, superseded decisions, expired windows, stale dependencies, orphans, aging") {
  auto o = run4({{"audit"}, {"audit", "2027-01-01", "", "365"}, {"audit", "", "0.7"}});
  const J &a = o[0], &later = o[1], &strict = o[2];
  J empty = run({{"audit"}})[0];
  EQS(S(a, "as_of"), "2025-03-01"); EQJ(at(a, "ok"), boolean(false));
  EQ(at(a, "summary"), "{ statements: 16, relations: 6, sources: 4, entities: 7, open_conflicts: 2, resolved_conflicts: 0, context_differences: 1, low_confidence: 1,"
                       " ungrounded: 1, superseded_decisions: 1, expired: 1, stale_dependencies: 1, rule_violations: 1, orphaned_entities: 0, aging: 0, budget_risks: 0, stale_caches: 0, tradeoff_risks: 0, feedback_loops: 0 }");
  // The rule does not say what must stay under 300 ms, so a latency of 450 ms only may break it.
  EQ(map(at(a, "rule_violations"), [](const J& v) { return arr({at(v, "certainty"), at(v, "attribute"), at(v, "statement.text"), at(v, "rule.text")}); }),
     "[['possible', 'unstated', 'Latency of Checkout Svc is 450 ms.', 'Checkout Service must not exceed 300 ms.']]");
  OK(re(S(a, "rule_violations.0.explanation"), "may break .*; the rule does not say what it bounds$"));
  EQ(field(at(a, "ungrounded"), "text"), "['Something happened today.']");
  EQ(map(at(a, "low_confidence"), [](const J& x) { return arr({at(x, "fact.text"), at(x, "effective_confidence")}); }), "[['Payment Gateway reportedly depends on Ledger DB.', 0.44]]");
  EQ(map(at(a, "superseded_decisions"), [](const J& x) { return arr({at(x, "fact.text"), at(x, "why")}); }), "[['We decided to use Legacy Billing for refunds.', 'Legacy Billing is superseded']]");
  EQ(map(at(a, "expired"), [](const J& x) { return arr({at(x, "window"), at(x, "ended")}); }), "[['2024-Q3', '2024-10-01']]");
  EQ(field(at(a, "stale_dependencies"), "edge"), "['Report Tool depends_on Legacy Billing']");
  EQN(D(a, "summary.open_conflicts"), at(a, "open_conflicts").a.size()); OK(every(at(a, "open_conflicts"), [](const J& c) { return at(c, "unresolved").d != 0; }));
  OK(D(later, "summary.aging") > 0 && every(at(later, "aging"), [](const J& x) { return D(x, "age_days") > 365; }));
  OK(D(strict, "summary.low_confidence") > 0 && every(at(strict, "low_confidence"), [](const J& x) { return D(x, "effective_confidence") < 0.7; }));
  EQJ(at(empty, "ok"), boolean(true)); OK(at(empty, "as_of").t == 'n'); EQN(D(empty, "summary.statements"), 0);
  J orph = run4({{"alias", "Ghost Service", "Phantom Svc"}, ing("sre", "c5", 5, doc("2025-02-12", {"Error rate of Payment Gateway is 5% in US."})), {"audit"}})[2];
  EQ(at(orph, "orphaned_entities"), "['Ghost Service', 'Report Tool']");  // only an alias; no longer mentioned after the new version
  EQN(D(orph, "summary.stale_dependencies"), 0);
  // A bare quarter has no year: the statement is dated by its source, not by when it was committed.
  J q3 = run4({ing("plan2", "c5", 1767225600, doc("2025-03-02", {"We will migrate Ledger DB in Q3."})), {"audit"}})[1];
  EQS(S(q3, "as_of"), "2025-03-02");
}
TEST("reason: denied relations are never walked; a later \"no longer\" retracts a relation, a plain denial clashes with it") {
  Steps NEG = {ing("a", "c1", 100, doc("2025-01-10", {"Report Tool depends on Legacy API.", "Legacy API depends on Ledger DB.", "Checkout Service uses Redis."})),
    ing("b", "c2", 200, doc("2025-03-10", {"Legacy API no longer depends on Ledger DB.", "Checkout Service does not use Redis.", "Billing App does not depend on Ledger DB."}))};
  J ids = run(NEG + Steps{{"select", "{\"text\":\"Legacy API depends on Ledger DB\"}"}}).back();
  auto o = tail(run(NEG + Steps{{"traverse", "Report Tool", "depends_on", "out", "3"}, {"impact", "Ledger DB", "5"}, {"supersessions"}, {"conflicts"},
    {"select", "{\"polarity\":\"negative\",\"kind\":\"claim\"}"}, {"select", "{\"superseded\":true}"}, {"explain", S(ids, "facts.0.id")}, {"ask", "What no longer holds?"},
    query({"", "", "depends_on", "", "", "", ""})}), 2);
  EQ(field(o[0], "entity"), "['Legacy API']");  // not Ledger DB: the relation was retracted
  EQ(o[1], "[]");  // nothing depends on Ledger DB any more: retracted, or denied
  EQ(map(at(o[2], "hard"), [](const J& h) { return arr({at(h, "kind"), at(h, "relation"), at(h, "superseding_commit")}); }), "[['retraction', 'Legacy API depends_on Ledger DB', 'c2']]");
  EQ(map(o[3], [](const J& c) { return arr({at(c, "reason"), at(c, "type"), at(c, "status"), at(c, "basis"), at(c, "relation"), at(c, "a.text"), at(c, "b.text")}); }),
     "[['polarity', 'direct', 'open', 'relation', 'Checkout Service uses Redis', 'Checkout Service uses Redis.', 'Checkout Service does not use Redis.']]");
  EQ(map(at(o[4], "facts"), [](const J& f) { return arr({at(f, "text"), at(f, "negation")}); }),
     "[['Legacy API no longer depends on Ledger DB.', 'no_longer'], ['Checkout Service does not use Redis.', 'not'], ['Billing App does not depend on Ledger DB.', 'not']]");
  EQ(map(at(o[5], "facts"), [](const J& f) { return arr({at(f, "text"), at(f, "superseded_by.kind"), at(f, "superseded_by.by.commit")}); }), "[['Legacy API depends on Ledger DB.', 'retraction', 'c2']]");
  OK(re(S(o[5], "facts.0.why.0"), "^retracted by \"Legacy API no longer depends on Ledger DB\\.\" @c2$"));
  OK(includes(at(o[6], "proof.rules"), "supersession.retraction"));
  EQS(S(o[7], "intent"), "supersession"); OK(re(S(o[7], "answer"), "Retracted: Legacy API depends_on Ledger DB \\[a\\] no longer holds"));
  EQ(map(at(o[8], "edges"), [](const J& e) { return arr({at(e, "subject"), at(e, "object"), at(e, "polarity"), at(e, "negation")}); }),
     "[['Report Tool', 'Legacy API', 'positive', undefined], ['Legacy API', 'Ledger DB', 'positive', undefined], ['Legacy API', 'Ledger DB', 'negative', 'no_longer'], ['Billing App', 'Ledger DB', 'negative', 'not']]");
  // An older "no longer" does not retract a relation taken up again later, and nothing conflicts.
  auto r = tail(run({ing("b", "c1", 100, doc("2025-01-10", {"Legacy API no longer depends on Ledger DB."})), ing("a", "c2", 200, doc("2025-03-10", {"Legacy API depends on Ledger DB."})),
    {"traverse", "Legacy API", "depends_on", "out", "2"}, {"conflicts"}, {"supersessions"}}), 2);
  EQ(field(r[0], "entity"), "['Ledger DB']"); EQ(r[1], "[]"); EQ(at(r[2], "hard"), "[]");
}
TEST("reason: conflicts: a later statement that overrides a side resolves a conflict; the lifecycle says when each opened and closed") {
  Step E1 = ing("eu", "c1", 100, doc("2025-02-10", {"Error rate of Payment Gateway is 2% in EU."})), E2 = ing("eu2", "c2", 200, doc("2025-02-12", {"Error rate of Payment Gateway is 3% in EU."}));
  auto o = tail(run({E1, E2, {"conflicts.history"}, ing("eu3", "c3", 300, doc("2025-02-20", {"Error rate of Payment Gateway is now 1% in EU."})),
    {"conflicts"}, {"audit"}, {"select", "{\"conflict_status\":\"resolved\"}"}, {"select", "{\"has_conflict\":true}"}, {"conflicts.history"}, {"conflicts.history", "Ledger DB"}}), 2);
  EQ(at(o[0], "summary"), "{ total: 1, open: 1, resolved: 0, closed: 0, context_differences: 0 }");
  EQ(arr({at(o[0], "conflicts.0.status"), at(o[0], "conflicts.0.opened.commit"), at(o[0], "conflicts.0.closed"), at(o[0], "conflicts.0.current")}), "['open', 'c2', null, true]");
  EQ(map(o[2], [](const J& c) { return arr({at(c, "status"), at(c, "unresolved"), at(c, "resolved_by.kind"), at(c, "resolved_by.statement.commit")}); }), "[['resolved', false, 'update', 'c3']]");
  EQ(arr({at(o[3], "summary.open_conflicts"), at(o[3], "summary.resolved_conflicts")}), "[0, 1]");
  EQ(texts(o[4]), "['Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 3% in EU.']");
  EQ(map(at(o[4], "facts.0.conflicts_with"), [](const J& c) { return arr({at(c, "source_ref"), at(c, "status")}); }), "[['eu2', 'resolved']]");
  EQN(D(o[5], "count.facts"), 0);
  const J& h = at(o[6], "conflicts.0");
  EQ(arr({at(h, "status"), at(h, "opened.commit"), at(h, "introduced_by.a.commit"), at(h, "introduced_by.b.commit"), at(h, "closed.commit"), at(h, "closed_by.kind"), at(h, "closed_by.statement.text")}),
     "['resolved', 'c2', 'c1', 'c2', 'c3', 'update', 'Error rate of Payment Gateway is now 1% in EU.']");
  EQN(D(o[7], "summary.total"), 0);  // filtered by an entity it does not involve
  // A side retired by a later version of its source closes the conflict; the current scan no longer has it.
  auto r = tail(run({E1, E2, ing("eu2", "c3", 300, doc("2025-02-12", {"Error rate of Payment Gateway is 2% in EU."})), {"conflicts.history"}, {"conflicts"}}), 3);
  const J& c = at(r[0], "conflicts.0");
  EQ(arr({at(c, "status"), at(c, "opened.commit"), at(c, "closed.commit"), at(c, "closed_by.kind"), field(at(c, "closed_by.statements"), "text"), at(c, "current")}),
     "['closed', 'c2', 'c3', 'retired', ['Error rate of Payment Gateway is 3% in EU.'], false]");
  EQ(r[1], "[]");
}
TEST("reason: rule violations: quantities outside a rule's bound, by attribute or entity, with certainty; in audit, select, ask and merge") {
  Steps RV = {ing("policy", "c1", 100, doc("2025-01-10", {"Do not cache past 15 minutes.", "Latency of Checkout Service must not exceed 300 ms.", "Latency of Checkout Service is 250 ms."})),
    ing("plan", "c2", 200, doc("2025-03-01", {"Decision: Marcus is shipping a 10-minute Redis cache.", "We will set the cache TTL to 30 minutes for Checkout Service.",
      "Latency of Checkout Service is 450 ms.", "Latency of Payment Gateway is 900 ms.", "Keep the cache TTL under 20 minutes in EU staging.", "Caching should cut latency by ~60%."}))};
  auto o = tail(run(RV + Steps{{"rule_violations"}, {"select", "{\"violates_rule\":true}"}, {"ask", "Which statements violate a rule?"}, {"audit"}, {"rule_violations", "Payment Gateway"},
    {"fork"}, {"fork.ingest", "x", "c3", "300", doc("2025-03-02", {"We will set the cache TTL to 45 minutes for Search Service."})}, {"merge"}}), 2);
  // Statements in record order: a record's claims, then its decisions.
  EQ(map(at(o[0], "violations"), [](const J& v) { return arr({at(v, "certainty"), at(v, "about"), at(v, "quantity.text"), at(v, "allowed.comparator"), at(v, "allowed.base_value"), at(v, "allowed.base_unit"), at(v, "rule.text")}); }),
     "[['possible', 'ttl', '20 minutes', '<=', 900, 's', 'Do not cache past 15 minutes.'], ['definite', 'ttl', '30 minutes', '<=', 900, 's', 'Do not cache past 15 minutes.'],"
     " ['definite', 'latency', '450 ms', '<=', 0.3, 's', 'Latency of Checkout Service must not exceed 300 ms.']]");
  EQ(arr({at(o[0], "count"), at(o[0], "definite")}), "[3, 2]");
  OK(re(S(o[0], "violations.1.explanation"), "^30 minutes \\(1800 s\\) breaks \"Do not cache past 15 minutes\\.\" \\(allowed <= 900 s\\)$"));
  EQ(texts(o[1]), "['Latency of Checkout Service is 450 ms.', 'Keep the cache TTL under 20 minutes in EU staging.', 'We will set the cache TTL to 30 minutes for Checkout Service.']");
  OK(re(S(o[1], "facts.0.why.0"), "^breaks \"Latency of Checkout Service must not exceed 300 ms\\.\" \\(definite: 450 ms, allowed <= 0\\.3 s\\)$"));
  EQS(S(o[2], "intent"), "rule_violations"); EQ(at(o[2], "query"), "{ op: 'select', args: { violates_rule: true } }"); EQN(at(o[2], "items").a.size(), 3);
  OK(includes(at(o[2], "proof.rules"), "rule_violation.definite") && includes(at(o[2], "proof.rules"), "rule_violation.possible"));
  EQ(arr({at(o[3], "summary.rule_violations"), at(o[3], "ok")}), "[3, false]");
  EQN(D(o[4], "count"), 0);  // the latency rule names Checkout Service, not Payment Gateway
  EQJ(at(o[7], "merged"), boolean(false));
  EQ(map(at(o[7], "violations"), [](const J& v) { return arr({at(v, "type"), at(v, "certainty"), at(v, "statement.text")}); }),
     "[['rule_violation', 'definite', 'We will set the cache TTL to 45 minutes for Search Service.']]");
  EQ(field(at(o[0], "violations"), "attribute"), "['same', 'same', 'same']");
  // A bare bound on a service and a cache TTL may measure different things: at most possible, and said so.
  J bare = run({ing("p", "c1", 1, doc("2025-01-10", {"Checkout Service must not exceed 300 ms.", "Marcus is shipping a 10-minute Redis cache for Checkout Service."})), {"rule_violations"}})[1];
  EQ(map(at(bare, "violations"), [](const J& v) { return arr({at(v, "certainty"), at(v, "attribute"), at(v, "quantity.text")}); }), "[['possible', 'unstated', '10-minute']]");
  EQN(D(bare, "definite"), 0);
  // A figure an update replaced no longer breaks the rule; the new figure is held to every rule in force.
  auto up = run({ing("ops", "c1", 100, doc("2025-01-10", {"Latency of Checkout Service must not exceed 300 ms.", "Latency of Checkout Service is 450 ms."})), {"rule_violations"},
    ing("ops2", "c2", 200, doc("2025-02-10", {"Latency of Checkout Service is now 280 ms."})), {"rule_violations"}, {"select", "{\"violates_rule\":true}"},
    ing("pol", "c3", 300, doc("2025-03-10", {"Latency of Checkout Service must now not exceed 200 ms."})), {"rule_violations"}});
  EQ(arr({at(up[1], "count"), at(up[3], "count"), at(up[4], "count.facts")}), "[1, 0, 0]");
  EQ(map(at(up[6], "violations"), [](const J& v) { return arr({at(v, "certainty"), at(v, "statement.text"), at(v, "rule.text")}); }),
     "[['definite', 'Latency of Checkout Service is now 280 ms.', 'Latency of Checkout Service must now not exceed 200 ms.']]");
}
TEST("reason: impact.invalidate: what loses effective confidence if an entity is invalid, along which edges; a dropped relation") {
  Steps IV = {ing("arch", "c1", 100, doc("2025-01-10", {"Checkout Service depends on Payment Gateway.", "Payment Gateway depends on Ledger DB.", "Latency of Checkout Service is 200 ms.",
    "Error rate of Payment Gateway is 2%.", "However, Ledger DB backups are untested."}))};
  std::string id = S(run(IV + Steps{{"select", "{\"text\":\"Payment Gateway depends on Ledger DB\"}"}}).back(), "facts.0.id");
  auto o = tail(run(IV + Steps{{"impact.invalidate", "Ledger DB"}, {"impact.invalidate", id, "relation"}, {"impact.invalidate", "nope", "relation"}}), 1);
  // Largest drop first: stale on the entity itself (x0.8), then inherited over one hop (x0.9) and two (x0.95).
  EQ(map(at(o[0], "affected"), [](const J& a) { return arr({at(a, "fact.text"), at(a, "hops"), at(a, "before"), at(a, "after")}); }),
     "[['However, Ledger DB backups are untested.', 0, 0.8, 0.64], ['Payment Gateway depends on Ledger DB.', 0, 0.64, 0.512],"
     " ['Error rate of Payment Gateway is 2%.', 1, 0.72, 0.648], ['Checkout Service depends on Payment Gateway.', 1, 0.76, 0.722],"
     " ['Latency of Checkout Service is 200 ms.', 2, 0.76, 0.722]]");
  EQ(field(at(o[0], "affected.4.via"), "edge"), "['Payment Gateway depends_on Ledger DB', 'Checkout Service depends_on Payment Gateway']");
  EQ(at(o[0], "by_entity"), "[{ entity: 'Checkout Service', hops: 2, statements: 1 }, { entity: 'Ledger DB', hops: 0, statements: 2 }, { entity: 'Payment Gateway', hops: 1, statements: 2 }]");
  EQJ(at(o[0], "already_stale"), boolean(false));
  // Without the edge, the caveat on Ledger DB no longer reaches what relies on Payment Gateway: confidence rises.
  EQS(S(o[1], "kind"), "relation"); EQS(S(o[1], "target"), "Payment Gateway depends_on Ledger DB");
  EQ(at(o[1], "disconnected"), "['Checkout Service', 'Payment Gateway']");
  OK(at(o[1], "affected").a.size() == 3 && every(at(o[1], "affected"), [](const J& a) { return D(a, "after") > D(a, "before"); }), js(at(o[1], "affected")));
  EQS(S(o[2], "error"), "no current relation with that id");
}
TEST("reason: select: polarity, actor, standard, grounded, confidence below, expiry, aging, outdated, stale dependencies, client; every result says why; audit queries list exactly its records") {
  Step X = ing("a5", "c5", 5, doc("2025-03-02", {"Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.", "Security (Priya) flagged a PCI-DSS rule.",
    "The proposal was approved by Priya.", "Checkout Service does not use Redis on iOS clients.", "Load Test Report contradicts Metrics Pipeline."}));
  auto o = tail(run4({X, {"select", "{\"polarity\":\"negative\"}"}, {"select", "{\"actor\":\"priya\"}"}, {"select", "{\"actor_role\":\"owner\"}"}, {"select", "{\"standard\":\"pci\"}"},
    {"select", "{\"grounded\":false}"}, {"select", "{\"scope\":{\"client\":\"ios\"}}"}, {"select", "{\"stale_dependency\":true}"}, {"select", "{\"kind\":[\"decision\",\"caveat\"],\"outdated\":true}"},
    {"select", "{\"polarity\":\"sideways\"}"}, {"select", "{\"date\":\"someday\",\"expired\":true}"}, {"audit"}, {"audit", "2027-01-01"}}), 1);
  EQ(texts(o[0]), "['Checkout Service does not use Redis on iOS clients.']");
  EQ(at(o[0], "facts.0.why"), "['polarity negative (not)']"); EQS(S(o[0], "edges.0.negation"), "not");
  EQ(texts(o[1]), "['Security (Priya) flagged a PCI-DSS rule.', 'The proposal was approved by Priya.']");
  EQ(field(at(o[1], "facts"), "why.0"), "['actor Priya (flagged_by)', 'actor Priya (approver)']");
  EQ(texts(o[2]), "['Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.']");
  EQ(map(at(o[3], "facts"), [](const J& f) { return arr({at(f, "text"), at(f, "why.0")}); }), "[['Security (Priya) flagged a PCI-DSS rule.', 'invokes PCI DSS']]");
  J t4 = texts(o[4]);
  EQJ(t4, filter(L("['However, the Metrics Pipeline baseline is skewed.', 'Something happened today.']"), [&](const J& t) { return includes(t4, t.s); }));
  OK(includes(t4, "Something happened today.") && every(at(o[4], "facts"), [](const J& f) { return at(f, "entities").a.empty() && S(f, "why.0") == "mentions no entity"; }));
  EQ(texts(o[5]), "['Checkout Service does not use Redis on iOS clients.']");
  EQ(map(at(o[6], "edges"), [](const J& e) { return arr({str(edge3(e)), at(e, "why.0")}); }), "[['Report Tool depends_on Legacy Billing', 'depends on Legacy Billing, which is superseded']]");
  EQN(at(o[6], "facts").a.size(), 0);
  EQ(map(at(o[7], "facts"), [](const J& f) { return arr({at(f, "text"), at(f, "why.1")}); }), "[['We decided to use Legacy Billing for refunds.', 'about Legacy Billing, which is superseded']]");
  EQ(arr({at(o[8], "error"), at(o[9], "error")}), "['polarity is positive or negative', 'bad date']");
  // Every statement carries its effective confidence, what supersedes it and what it conflicts with.
  for (int i = 0; i < 8; i++)
    for (auto& f : at(o[i], "facts").a) {
      bool hasSup = false;
      for (auto& m : f.o) if (m.first == "superseded_by") hasSup = true;
      OK(has(f, "effective_confidence") && hasSup && at(f, "conflicts_with").t == 'a' && at(f, "why").t == 'a', S(f, "text"));
    }
  // A contradiction stated outright is an open conflict, and its query selects the statement that says it.
  EQ(map(filter(at(o[10], "open_conflicts"), [](const J& c) { return S(c, "type") == "asserted"; }), [](const J& c) { return arr({at(c, "entities"), at(c, "b")}); }),
     "[[['Load Test Report', 'Metrics Pipeline'], null]]");
  // Each audit category's query selects exactly the records the category lists.
  for (int k = 10; k < 12; k++) {
    const J& a = o[k];
    std::vector<std::pair<std::string, J>> cats;
    for (auto& m : at(a, "queries").o) if (m.second.t != 'n') cats.push_back(m);
    Steps sels = {X};
    for (auto& c : cats) {
      J q = c.second;
      bool set = false;
      for (auto& m : q.o) if (m.first == "limit") { m.second = number(1000); set = true; }
      if (!set) q.o.push_back({"limit", number(1000)});
      sels.push_back({"select", js(q)});
    }
    auto sel = tail(run4(sels), 1);
    for (size_t i = 0; i < cats.size(); i++) {
      const std::string& cat = cats[i].first;
      std::vector<std::string> got, listed;
      for (auto& f : at(sel[i], "facts").a) got.push_back(S(f, "id"));
      for (auto& e : at(sel[i], "edges").a) got.push_back(S(e, "id"));
      std::sort(got.begin(), got.end());
      bool conflictish = (cat.size() >= 9 && cat.compare(cat.size() - 9, 9, "conflicts") == 0) || cat == "context_differences";
      for (auto& x : at(a, cat).a) {
        if (conflictish) { if (has(x, "a")) listed.push_back(S(x, "a.id")); if (has(x, "b")) listed.push_back(S(x, "b.id")); }
        else if (cat == "stale_dependencies") listed.push_back(S(x, "evidence.id"));
        else if (cat == "rule_violations") listed.push_back(S(x, "statement.id"));
        else listed.push_back(has(x, "fact") ? S(x, "fact.id") : S(x, "id"));
      }
      listed.erase(std::remove(listed.begin(), listed.end(), std::string()), listed.end());
      std::sort(listed.begin(), listed.end());
      listed.erase(std::unique(listed.begin(), listed.end()), listed.end());
      EQJ(jstrs(got), jstrs(listed), cat + ": " + js(cats[i].second));
    }
  }
}
TEST("reason: ask: every answer carries the query that reproduces it and its items; who-questions name actors") {
  Step X = ing("a5", "c5", 5, doc("2025-03-02", {"Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.", "The proposal was approved by Priya.", "Team Beta owns Checkout Service."}));
  auto o = tail(run4({X, {"ask", "What conflicts exist about Checkout Service?"}, {"ask", "What depends on Ledger DB?"}, {"ask", "What does Checkout Service depend on?"},
    {"ask", "Can I trust Checkout Service?"}, {"ask", "Tell me about Payment Gateway"}, {"ask", "Who approved the proposal?"}, {"ask", "Who owns Checkout Service?"},
    {"ask", "What did Marcus do? Who is Marcus?"}, {"ask", "What is stale?"}}), 1);
  J ops; ops.t = 'a';
  for (auto& a : o) ops.a.push_back(arr({at(a, "intent"), at(a, "query.op")}));
  EQ(ops, "[['conflicts', 'select'], ['impact', 'impact.report'], ['dependencies', 'traverse'], ['guardrails', 'select'],"
          " ['profile', 'select'], ['actors', 'select'], ['actors', 'select'], ['actors', 'select'], ['supersession', 'select']]");
  EQ(at(o[0], "query.args"), "{ entity: 'Checkout Service', conflict_status: 'open' }");
  EQN(at(o[0], "items").a.size(), 1); EQS(S(o[0], "items.0.status"), "open");
  EQ(map(at(o[1], "items"), [](const J& i) { return arr({at(i, "entity"), at(i, "depth")}); }), "[['Payment Gateway', 1], ['Checkout Service', 2]]");
  EQ(at(o[1], "query.args"), "{ entity: 'Ledger DB', predicates: 'depends_on,constrains,blocks,reuses_state_from,invalidates_cache_of', direction: 'affected', max_hops: 5 }");
  OK(every(at(o[3], "items"), [](const J& i) { return D(i, "effective_confidence") <= D(i, "base_confidence"); }));
  auto who = [](const J& a) { return map(at(a, "items"), [](const J& i) { return arr({at(i, "name"), at(i, "role")}); }); };
  EQ(who(o[5]), "[['Priya', 'approver']]"); EQ(at(o[5], "query.args"), "{ actor_role: 'approver' }");
  EQ(who(o[6]), "[['Marcus', 'owner'], ['Team Beta', 'owner']]");
  EQ(at(o[7], "query.args"), "{ actor: 'Marcus' }"); EQ(field(at(o[7], "items"), "role"), "['owner']");
  EQ(at(o[8], "query.args"), "{ outdated: true }");
  // The query reproduces the answer's records.
  J sel = run4({X, {"select", js(at(o[0], "query.args"))}}).back();
  EQJ(sorted(field(at(sel, "facts"), "id")), sorted(arr({at(o[0], "items.0.a.id"), at(o[0], "items.0.b.id")})));
  // An owns relation names an owner, until a later owner replaces it: in ask and in the select it hands over.
  auto ow = tail(run({ing("a", "c1", 1, "Team Alpha owns Billing API."), ing("b", "c2", 2, "Team Beta owns Billing API. Marcus approved the Billing API budget."),
    {"ask", "Who owns Billing API?"}, {"ask", "What does Team Beta own? Who is Team Beta?"}, {"select", "{\"actor\":\"Team Alpha\"}"}, {"select", "{\"actor_role\":\"owner\"}"}, {"select", "{\"actor_role\":\"approver\"}"}}), 2);
  EQ(who(ow[0]), "[['Team Beta', 'owner']]"); OK(!re(S(ow[0], "answer"), "Team Alpha"));
  EQ(at(ow[0], "query"), "{ op: 'select', args: { entity: 'Billing API', actor_role: 'owner' } }");
  EQ(arr({at(ow[1], "query"), field(at(ow[1], "items"), "relation.source_ref")}), "[{ op: 'select', args: { actor: 'Team Beta', actor_role: 'owner' } }, ['b']]");
  EQ(arr({number(at(ow[2], "facts").a.size()), number(at(ow[2], "edges").a.size())}), "[0, 0]");
  EQ(map(at(ow[3], "edges"), [](const J& e) { return arr({str(edge3(e)), at(e, "why")}); }), "[['Team Beta owns Billing API', ['actor Team Beta (owner)']]]");
  EQ(arr({field(at(ow[4], "facts"), "why.0"), number(at(ow[4], "edges").a.size())}), "[['actor Marcus (approver)'], 0]");
}
TEST("reason: records and filters must be well-formed JSON: a malformed one is refused whole; escapes decode, a surrogate pair to one character") {
  // \u escapes (two- and three-byte UTF-8), a surrogate pair (four bytes), lone surrogates (U+FFFD; a high one before a plain \u
  // stands alone), quotes, backslash, slash and the control escapes.
  std::string rec = "{\"source\":{\"ref\":\"esc\"},\"claims\":[{\"claim\":\"Caf\\u00e9 \\u65e5 \\ud83d\\ude00 \\ud83d \\ud83d\\u0041 \\\"q\\\" \\\\ \\/ \\t\\n\\r\\b\\f end\","
                    "\"tags\":[\"Payment Gateway\"],\"scope\":{}}]}";
  std::vector<std::string> bad = {"{\"claims\":[{\"claim\":\"A \"q\" end\"}]}", "{\"claims\":[{\"claim\":\"ok\"", "{\"claims\":[{\"claim\":\"x\\u00\"}]}", "{\"claims\":[]} trailing",
    "{\"claims\":[1,]}", "{\"claims\" []}", "{\"claims\":[{\"claim\":\"a\\qb\"}]}", "[]", "nope", ""};
  std::vector<std::string> filters = {"{\"entity\":", "{\"entity\" \"x\"}", "{\"entity\":\"A\"} x", "{\"entity\":\"A\",}", "{\"kind\":[\"claim\" \"decision\"]}", "{\"min_confidence\":.}"};
  Steps s;
  for (auto& r : bad) s.push_back({"add", "c0", "1", r});
  s.push_back({"stats"}); s.push_back({"add", "c1", "1", rec}); s.push_back({"select", " {\"entity\":\"Payment Gateway\"} "});
  for (auto& f : filters) s.push_back({"select", f});
  s.push_back({"semdiff", rec, "{\"claims\":["}); s.push_back({"semdiff", rec, rec + ","});
  auto o = run(s);
  for (size_t i = 0; i < bad.size(); i++) EQ(o[i], "{ error: 'bad record' }", bad[i]);
  EQN(D(o[bad.size()], "facts"), 0);  // nothing of a refused record is kept
  EQJ(texts(o[bad.size() + 2]), jstrs({"Café 日 😀 \xEF\xBF\xBD \xEF\xBF\xBD" "A \"q\" \\ / \t\n\r\b\f end"}));
  for (size_t i = 0; i < filters.size(); i++) EQ(o[bad.size() + 3 + i], "{ error: 'bad filter' }", filters[i]);
  EQ(o[o.size() - 2], "{ error: 'bad record' }"); EQ(o[o.size() - 1], "{ error: 'bad record' }");
}
TEST("reason: time windows end the day after their last day; an observation is dated by the end of its window, no later than its source") {
  std::string when = str_of(unix_day("2025-02-01"));
  std::vector<std::string> SS = {"Uptime of Svc One was 99% in H1 2024.", "Uptime of Svc Two was 98% in H2 2024.", "Uptime of Svc Three was 97% in December 2024.",
    "Uptime of Svc Four was 96% in November 2024.", "Uptime of Svc Five was 95% on 2024-12-31.", "Uptime of Svc Six was 94% in 2023.",
    "Uptime of Svc Seven was 93% in Q4 2024.", "Uptime of Svc Eight was 92% from January 2024 to March 2024.", "Uptime of Svc Nine was 91% since March 2024.",
    "Uptime of Svc Ten was 90% in Q1 2025."};
  Steps s;
  for (size_t i = 0; i < SS.size(); i++) s.push_back(ing("w" + std::to_string(i), "c" + std::to_string(i), when, "Date: 2025-02-01\n" + SS[i]));
  for (auto d : {"2024-07-01", "2024-12-31", "2025-01-01"}) s.push_back({"select", std::string("{\"expired\":true,\"date\":\"") + d + "\"}"});
  s.push_back({"supersessions", "0", "2025-03-03"});
  auto o = tail(run(s), SS.size());
  auto expired = [](const J& r) {
    return map(at(r, "facts"), [](const J& f) {
      std::smatch m; std::string t = S(f, "text");
      std::regex_search(t, m, std::regex("\\d+%"));
      return str(m.str(0) + " " + S(f, "why.0"));
    });
  };
  EQ(expired(o[0]), "['99% window 2024-H1 ended 2024-07-01', '94% window 2023 ended 2024-01-01', '92% window 2024-01..2024-03 ended 2024-04-01']");
  EQ(expired(o[1]), "['99% window 2024-H1 ended 2024-07-01', '96% window 2024-11 ended 2024-12-01', '94% window 2023 ended 2024-01-01', '92% window 2024-01..2024-03 ended 2024-04-01']");
  EQ(map(expired(o[2]), [](const J& x) { return str(x.s.substr(0, x.s.find(' '))); }), "['99%', '98%', '97%', '96%', '95%', '94%', '93%', '92%']");  // "since" has no end; Q1 2025 is not over
  OK(includes(expired(o[2]), "98% window 2024-H2 ended 2025-01-01") && includes(expired(o[2]), "95% window 2024-12-31 ended 2025-01-01"));
  // Ages on 2025-03-03: H2 2024, December 2024 and the day 2024-12-31 all date from 2024-12-31 (62 days), H1 2024 from 2024-06-30 (246);
  // an open window and one not over yet date from their source (2025-02-01: 30).
  auto age = [&](const std::string& e) { return find(at(o[3], "soft"), [&](const J& x) { return S(x, "kind") == "aging" && S(x, "entities.0") == e; }); };
  EQ(arr({at(age("Svc Two"), "age_days"), at(age("Svc Three"), "age_days"), at(age("Svc Five"), "age_days"), at(age("Svc One"), "age_days"), at(age("Svc Nine"), "age_days"), at(age("Svc Ten"), "age_days")}),
     "[62, 62, 62, 246, 30, 30]");
}
TEST("reason: semdiff: a relation that becomes denied or retracted is modified (its polarity), not removed and added") {
  std::string v1 = analyze_impl("Archive Job depends on Payment Gateway. Ledger DB blocks Archive Job.", "a");
  std::string v2 = analyze_impl("Archive Job does not depend on Payment Gateway. Ledger DB no longer blocks Archive Job.", "a");
  J d = run({{"semdiff", v1, v2}})[0];
  EQ(arr({number(at(d, "added_relations").a.size()), number(at(d, "removed_relations").a.size())}), "[0, 0]");
  EQ(map(at(d, "modified_relations"), [](const J& m) { return arr({str(edge3(at(m, "after"))), at(m, "after.negation"), at(m, "changes")}); }),
     "[['Archive Job depends_on Payment Gateway', 'not', [{ field: 'polarity', from: 'positive', to: 'negative' }]],"
     " ['Ledger DB blocks Archive Job', 'no_longer', [{ field: 'polarity', from: 'positive', to: 'negative' }]]]");
}
TEST("reason: over the golden sources: reachable_from selects statements about what a change reaches; explain names the update that overrides; old observations age in ask; history of an entity") {
  Steps G = demo_ingest();
  std::string id450 = S(run(G + Steps{{"select", "{\"text\":\"450 ms\"}"}}).back(), "facts.0.id");
  auto o = tail(run(G + Steps{{"select", "{\"reachable_from\":{\"entity\":\"Retention Policy\",\"direction\":\"affected\"},\"kind\":\"claim\",\"text\":\"latency\"}"},
    {"explain", id450}, {"ask", "What changed about Checkout Service?"},
    ing("old", "c10", unix_day("2025-06-06"), "Date: 2025-06-06\nUptime of Batch Job was 90% in 2023."), {"ask", "What is stale?"}}), G.size());
  // A change to the policy reaches Ledger DB, Payment Gateway and Checkout Service: Checkout Service's latency statements.
  EQ(map(at(o[0], "facts"), [](const J& f) { return arr({at(f, "text"), at(f, "why").a.empty() ? J() : at(f, "why").a.back()}); }),
     "[['Latency of Checkout Svc is 450 ms.', 'about Checkout Service, reachable from Retention Policy'], ['Latency of Checkout Service is now 250 ms.', 'about Checkout Service, reachable from Retention Policy']]");
  const J& steps = at(o[1], "proof.steps.0.steps");
  const J& last = steps.a.empty() ? at(steps, "x") : steps.a.back();
  EQS(S(last, "rule"), "supersession.update");
  OK(re(S(last, "claim"), "^Overridden by \"Latency of Checkout Service is now 250 ms\\.\" @c5"), S(last, "claim"));
  // Every source that says something about Checkout Service; only demo/arch has two versions.
  EQ(at(o[2], "query"), "{ op: 'history', args: { sources: ['demo/arch', 'demo/cache', 'demo/ops', 'demo/org', 'demo/plan', 'demo/review'] } }");
  EQ(map(at(o[2], "items"), [](const J& i) { return arr({at(i, "source_ref"), at(i, "commit"), at(i, "modified")}); }), "[['demo/arch', 'c5', 2]]");
  OK(re(S(o[2], "answer"), "demo/ops has a single version\\."));
  // "in 2023" dates from 2023-12-31; the newest dated statement is demo/slo's (2025-06-05): 522 days, past the 365-day threshold.
  EQ(field(filter(at(o[4], "proof.steps"), [](const J& s) { return S(s, "rule") == "aging"; }), "claim"), "['\"Uptime of Batch Job was 90% in 2023.\" is 522 days old']");
  OK(re(S(o[4], "answer"), "Aging: \"Uptime of Batch Job was 90% in 2023\\.\" \\[old\\] is 522 days old\\."));
}
TEST("reason: rule bounds: \"over\" is a strict lower bound, so the bound itself breaks it") {
  J r = run({ing("r", "c1", 1, "Uptime of Ledger DB must be over 99%. Uptime of Ledger DB was 99% in May. Uptime of Ledger DB was 99.5% in June."), {"rule_violations"}})[1];
  EQ(map(at(r, "violations"), [](const J& v) { return arr({at(v, "certainty"), at(v, "statement.text"), at(v, "allowed.comparator"), at(v, "allowed.base_value")}); }),
     "[['definite', 'Uptime of Ledger DB was 99% in May.', '>', 99]]");
}
TEST("reason: counterfactual: a hypothesis on a throwaway fork reports what it introduces and resolves; the store and the caller's fork are untouched") {
  Steps G = demo_ingest();
  auto o = tail(run(G + Steps{{"audit"}, {"fork"}, {"fork.ingest", "mine", "c99", "1", "Date: 2025-07-01\nZeta Job depends on Omega Job.\n"},
    {"counterfactual", "preset:billing-cycle"}, {"counterfactual", "demo/review\tDate: 2025-06-02\nWe will set the cache TTL to 10 minutes for Checkout Service.\n"},
    {"counterfactual", "preset:nope"}, {"audit"}, {"fork.query", "Zeta Job"}, {"presets"}}), G.size());
  EQ(at(o[3], "mergeable"), "false");
  EQ(map(at(o[3], "introduced"), [](const J& x) { return at(x, "type"); }), "['depends_on_stale', 'cycle']");
  EQS(S(o[3], "introduced.1.explanation"), "dependency cycle: Legacy Billing -> Report Tool -> Legacy Billing");
  EQ(at(o[4], "mergeable"), "true");
  // The 30-minute TTL's breach goes, and so does the clash over Archive Job (the edit drops the review's denial).
  EQ(map(at(o[4], "resolved"), [](const J& x) { return at(x, "type"); }), "['conflict', 'rule_violation']");
  OK(contains(S(o[4], "change"), "removed"), S(o[4], "change"));
  EQS(S(o[5], "error"), "unknown preset");
  EQJ(at(o[6], "summary"), at(o[0], "summary"));  // the store is as it was
  EQN(at(o[7], "facts").a.size() + at(o[7], "relationships").a.size(), 1, js(o[7]));  // and so is the caller's fork
  EQ(map(o[8], [](const J& p) { return at(p, "id"); }), "['cache-ttl-30m', 'cache-ttl-10m', 'retract-skew', 'billing-cycle', 'ttft-breach', 'router-loop', 'scope-error-rate']");
  OK(every(o[8], [](const J& p) { return !S(p, "text").empty() && (starts(S(p, "ref"), "demo/") || starts(S(p, "ref"), "infer/")); }));
}
TEST("reason: merge gate: a fork that closes a dependency cycle is blocked; one that breaks the cycle resolves it") {
  std::string a = doc("2025-01-01", {"Alpha Service depends on Beta Service.", "Beta Service depends on Gamma Service."});
  auto o = run({ing("a", "c1", 1, a), {"fork"}, ing("x", "c2", 2, doc("2025-01-02", {"Gamma Service depends on Alpha Service."})), {"fork.ingest", "b", "c2", "2", doc("2025-01-02", {"Gamma Service depends on Alpha Service."})},
                {"violations"}, {"violations.resolved"}, {"merge"}, {"fork"}, {"fork.ingest", "x", "c3", "3", doc("2025-01-03", {"Gamma Service no longer depends on Alpha Service."})},
                {"violations"}, {"violations.resolved"}});
  EQ(o[4], "[]");  // main closed the same cycle itself: nothing new
  EQ(o[5], "[]");
  EQ(at(o[6], "merged"), "true");
  EQ(o[9], "[]");
  EQ(map(o[10], [](const J& x) { return at(x, "entities"); }), "[['Alpha Service', 'Beta Service', 'Gamma Service']]");
  auto p = run({ing("a", "c1", 1, a), {"fork"}, {"fork.ingest", "b", "c2", "2", doc("2025-01-02", {"Gamma Service depends on Alpha Service."})}, {"violations"}, {"merge"}});
  EQ(map(p[3], [](const J& x) { return arr({at(x, "type"), at(x, "entities")}); }), "[['cycle', ['Alpha Service', 'Beta Service', 'Gamma Service']]]");
  EQ(at(p[4], "merged"), "false");
}
TEST("reason: rule_check: a hypothesis is checked against the rules without touching the store; ask routes \"can we\" questions with a figure to it") {
  Steps G = demo_ingest();
  auto o = tail(run(G + Steps{{"stats"}, {"rule_check", "We cache guest risk scores for 30m."}, {"rule_check", "We cache sessions for 5 minutes."},
    {"rule_check", "Our office has 30 desks."}, {"ask", "Can we cache guest risk scores for 30m?"}, {"stats"}}), G.size());
  EQS(S(o[1], "verdict"), "breaks");
  EQ(map(at(o[1], "breaks"), [](const J& v) { return arr({at(v, "certainty"), at(v, "rule.text"), at(v, "quantity.base_value")}); }), "[['definite', 'Do not cache past 15 minutes.', 1800]]");
  EQS(S(o[2], "verdict"), "holds");
  EQ(field(at(o[2], "holds"), "text"), "['Do not cache past 15 minutes.']");
  EQS(S(o[3], "verdict"), "unbounded");
  EQS(S(o[4], "intent"), "rule_check");
  EQ(at(o[4], "plan.ops"), "[{ op: 'rule_check', args: { statement: 'We cache guest risk scores for 30m.' } }]");
  EQ(at(o[4], "plan.routed_by"), "['can we']");
  EQJ(o[5], o[0]);  // nothing was added
}
TEST("reason: every ask answer carries its plan: the routing words, the entity as mentioned and resolved, the workspace and the compiled ops") {
  Steps G = demo_ingest();
  auto o = tail(run(G + Steps{{"ask", "What breaks if Ledger DB goes down?"}, {"ask", "Which active decisions on Checkout Service rely on a source with an open conflict or skewed baseline?"},
    {"ask", "Hello there"}}), G.size());
  EQ(at(o[0], "plan"), "{ intent: 'impact', routed_by: ['break'], entity: { mention: 'ledger database', resolved: 'Ledger DB', context: 'default', workspace: 'main' }, workspace: 'main', "
     "ops: [{ op: 'impact.report', args: { entity: 'Ledger DB', predicates: 'depends_on,constrains,blocks,reuses_state_from,invalidates_cache_of', direction: 'affected', max_hops: 5 } }] }");
  EQ(map(at(o[1], "plan.ops"), [](const J& x) { return str(S(x, "op") + " " + js(at(x, "args"))); }),
     "['select {\"entity\":\"Checkout Service\",\"kind\":\"decision\"}', 'traverse {\"entity\":\"Checkout Service\",\"predicates\":\"depends_on\",\"direction\":\"out\",\"max_hops\":5}', "
     "'select {\"predicate\":\"measures\",\"entity\":\"Checkout Service\"}', 'select {\"conflict_status\":\"open\"}', 'select {\"kind\":\"caveat\",\"text\":\"skewed\"}']");
  EQ(at(o[2], "plan"), "{ intent: 'unknown', routed_by: [], entity: null, workspace: 'main', ops: [] }");
}
TEST("reason: performance diagnostics name the build, SIMD and per-kernel timings; the stress preset builds 10-hop chains with cycles in a store of its own") {
  auto o = run({{"stats"}, {"stress", "1000"}, {"stats"}, {"perf"}});
  const J& r = o[1];
  EQN((long)D(r, "sources"), 100); EQN((long)D(r, "walks"), 90); EQN((long)D(r, "reached"), 900); EQN((long)D(r, "cycles"), 30);
  OK(D(r, "entities") >= 1000 && D(r, "statements") >= 5000, js(r));
  EQ(map(at(r, "kernels"), [](const J& k) { return at(k, "kernel"); }), "['ingest / parse', 'conflict scan', 'guardrail walk', 'rule check', 'audit', 'multi-hop walk']");
  EQJ(o[2], o[0]);  // the store is untouched
  EQ(map(at(o[3], "kernels"), [](const J& k) { return at(k, "kernel"); }), "['ingest / parse', 'guardrail walk', 'conflict scan', 'rule check', 'audit', 'multi-hop walk']");
#ifdef __EMSCRIPTEN__
  OK(S(o[3], "build").rfind("wasm-", 0) == 0 && S(o[3], "simd") == "wasm-simd128", js(o[3]));
#else
  OK(S(o[3], "build") == "native" && !S(o[3], "simd").empty(), js(o[3]));
#endif
}
TEST("reason: unknown op and empty store are safe") {
  auto o = run({{"bogus"}, {"stats"}, {"conflicts"}, {"impact", "Nobody Here", "3"}, {"ask", "what is stale?"}, {"history", "nope"}});
  EQS(S(o[0], "error"), "unknown op"); EQN(D(o[1], "facts"), 0); EQ(o[2], "[]"); EQ(o[3], "[]"); OK(re(S(o[4], "answer"), "Nothing")); EQ(o[5], "[]");
}

// The wasm wrapper (meaning.js) rebuilds traverse/impact results from a compact form: each hop once, and per node [entity, depth,
// parent node, hop, path strength]. Rebuilt the same way here, it must equal the plain op, on a graph with branches, diamonds,
// cycles, both directions and a fork.
J expand(const J& c) {
  J out; out.t = 'a';
  std::vector<J> via;
  for (auto& n : at(c, "nodes").a) {
    long parent = (long)n.a[2].d;
    J path = parent < 0 ? arr() : via[(size_t)parent];
    path.a.push_back(at(c, "hops").a[(size_t)n.a[3].d]);
    via.push_back(path);
    out.a.push_back(obj({{"entity", n.a[0]}, {"depth", n.a[1]}, {"strength", n.a[4]}, {"path", path}}));
  }
  return out;
}
TEST("reason: traverse.compact and impact.compact rebuild to the plain traverse and impact") {
  std::string g = "Edge Proxy depends on Auth API. Edge Proxy depends on Cart API. Auth API depends on User DB. Cart API depends on User DB. "
    "User DB depends on Disk Pool. Disk Pool depends on Edge Proxy. Cart API uses Price Cache. Batch Job blocks User DB. Audit Log governs Cart API.";
  Steps q;
  for (auto e : {"User DB", "Disk Pool", "Edge Proxy", "Price Cache", "Nobody"}) q.push_back({"impact", e, "5"});
  q = q + Steps{{"impact", "User DB", "1"}, {"traverse", "Edge Proxy", "depends_on", "out", "6"}, {"traverse", "User DB", "", "both", "4"}, {"traverse", "Cart API", "uses,depends_on", "in", "3"}};
  Steps compact;
  for (auto s : q) { s[0] += ".compact"; compact.push_back(s); }
  Steps base = {ing("g", "c1", 1, g), ing("h", "c2", 2, "Price Cache depends on User DB. Report Job depends on Cart API.")};
  auto o = tail(run(base + q + compact), 2);
  for (size_t i = 0; i < q.size(); i++) EQJ(expand(o[q.size() + i]), o[i], q[i][0] + " " + q[i][1]);
  OK(o[0].a.size() > 3 && some(o[0], [](const J& r) { return D(r, "depth") >= 3; }));
  size_t hops = 0;
  for (auto& r : o[0].a) hops += at(r, "path").a.size();
  OK(at(o[q.size()], "hops").a.size() < hops);  // each hop once
  auto f = tail(run(base + Steps{{"fork"}, {"fork.ingest", "f", "x", "3", "Search API depends on Disk Pool."}, {"fork.impact", "Disk Pool", "5"}, {"fork.impact.compact", "Disk Pool", "5"}, {"impact", "Disk Pool", "5"}}), 4);
  EQJ(expand(f[1]), f[0]);
  OK(js(f[0]) != js(f[2]));  // the fork reaches Search API; the main store does not
}

TEST("reason: budgets: a breach is broken, a thin margin or a mean against a tail budget is at risk; a config file's keys are budgets") {
  auto o = run({ing("slo", "c1", 1, doc("2026-01-01", {"The p95 latency budget for Ranker Service is 200 ms.", "The minimum eval score for Ranker Service is 0.9."})),
                ing("bench", "c2", 2, doc("2026-01-02", {"The p95 latency of Ranker Service is 230 ms.", "Eval score of Ranker Service is 0.95 on our targeted eval."})),
                ing("cfg", "c3", 3, "Date: 2026-01-03\nservice: Embed Service\nmax_p99_latency_ms: 100\n"),
                ing("bench2", "c4", 4, doc("2026-01-04", {"Mean latency of Embed Service is 60 ms."})),
                {"budgets"}, {"audit"}});
  auto st = [](const J& r) { return map(at(r, "budgets"), [](const J& b) { return str(S(b, "budget.text") + ": " + S(b, "status")); }); };
  EQ(st(o[4]), "['The p95 latency budget for Ranker Service is 200 ms.: broken', 'The minimum eval score for Ranker Service is 0.9.: kept', 'max_p99_latency_ms: 100: at_risk']");
  EQS(S(o[4], "budgets.2.risks.0.kind"), "tail_risk");
  EQN(D(o[4], "breaches"), 1);
  EQJ(at(o[5], "ok"), boolean(false));  // a broken budget is a rule violation
}
TEST("reason: phase and regime slices: figures for different phases never conflict or supersede; within a slice a later figure is an update") {
  auto o = run({ing("a", "c1", 1, doc("2026-01-01", {"Decode throughput of Gen Server is 1,000 tokens/s."})),
                ing("b", "c2", 2, doc("2026-01-02", {"Prefill throughput of Gen Server is 8,000 tokens/s."})),
                {"conflicts"}, {"supersessions"},
                ing("c", "c3", 3, doc("2026-01-03", {"Decode throughput of Gen Server is now 1,400 tokens/s."})), {"supersessions"}});
  EQ(map(o[2], [](const J& c) { return at(c, "status"); }), "['context_difference']");
  EQ(at(o[3], "hard"), "[]");
  EQ(map(at(o[5], "hard"), [](const J& h) { return str(S(h, "kind") + ": " + S(h, "older.text") + " -> " + S(h, "newer.text")); }),
     "['update: Decode throughput of Gen Server is 1,000 tokens/s. -> Decode throughput of Gen Server is now 1,400 tokens/s.']");
}
TEST("reason: caches: an explicit invalidation after the reuse is a miss; a reuse with no change since is a hit") {
  auto o = run({ing("a", "c1", 1, doc("2026-01-01", {"Chat API reuses the prefix cache of Gen Server for the same system prompt.", "Batch API reuses state from Gen Server."})),
                {"caches"}, ing("b", "c2", 2, doc("2026-01-02", {"Prompt Deploy invalidates the prefix cache of Gen Server."})), {"caches"}, {"select", "{\"stale_cache\":true}"}});
  auto st = [](const J& r) { return map(at(r, "caches"), [](const J& c) { return str(S(c, "consumer") + ": " + S(c, "status")); }); };
  EQ(st(o[1]), "['Chat API: hit', 'Batch API: hit']");
  EQ(st(o[3]), "['Chat API: miss', 'Batch API: miss']");
  EQ(map(at(o[4], "edges"), [](const J& e) { return at(e, "subject"); }), "['Chat API', 'Batch API']");
}
TEST("reason: loops: a dependency cycle is static and blocking; feedback with no version gate is unbounded; an open conflict on the loop makes it conflicting") {
  auto o = run({ing("a", "c1", 1, doc("2026-01-01", {"Alpha Job depends on Beta Job.", "Beta Job depends on Alpha Job.", "Tagger Model feeds Tag Logs.", "Tag Logs feed Tagger Model."})),
                {"loops"},
                ing("b", "c2", 2, doc("2026-01-02", {"Latency of Tagger Model is 40 ms."})), ing("c", "c3", 3, doc("2026-01-03", {"Latency of Tagger Model is 90 ms."})), {"loops"}});
  auto st = [](const J& r) { return map(at(r, "loops"), [](const J& l) { return str(S(l, "kind") + " " + S(l, "status") + ": " + js(at(l, "entities"))); }); };
  EQ(st(o[1]), "['static blocking: [\"Alpha Job\",\"Beta Job\"]', 'adaptation_loop unbounded: [\"Tag Logs\",\"Tagger Model\"]']");
  EQ(st(o[4]), "['static blocking: [\"Alpha Job\",\"Beta Job\"]', 'adaptation_loop conflicting: [\"Tag Logs\",\"Tagger Model\"]']");
  EQN(D(o[4], "unhealthy"), 2);
}

TEST("reason: graph: statuses, the critical path and a layered layout (edges point to later layers, no two nodes share a place); stats keep to the workspace") {
  auto o = run({ing("a", "c1", 1, doc("2026-01-01", {"Web App depends on Auth Service.", "Auth Service reportedly depends on User DB.", "Cron Job blocks Web App.",
                                                      "Web App does not depend on Mail Service."})),
                ing("b", "c2", 2, doc("2026-01-02", {"Cron Job no longer blocks Web App.", "User DB depends on Web App."})),
                ing("n", "c3", 3, "Workspace: lab\nDate: 2026-01-03\nProbe Tool depends on Lab DB.\n"),
                {"graph", "User DB", "3"}, {"graph", "Nobody"}, {"stats"}, {"workspace", "lab"}, {"stats"}, {"graph", "Web App"}});
  const J& g = o[3];
  auto st = [](const J& g) { return map(at(g, "edges"), [](const J& e) { return str(S(e, "status") + ": " + S(e, "text")); }); };
  EQ(st(g), "['active: Web App depends_on Auth Service', 'hedged: Auth Service depends_on User DB', 'retracted: Cron Job blocks Web App',"
            " 'denied: Web App not depends_on Mail Service', 'active: User DB depends_on Web App']");
  EQ(map(filter(at(g, "edges"), [](const J& e) { return js(at(e, "critical")) == "true"; }), [](const J& e) { return at(e, "text"); }),
     "['Web App depends_on Auth Service', 'Auth Service depends_on User DB']");  // User DB <- Auth Service (0.6) <- Web App
  std::map<std::string, std::pair<double, double>> at_;
  std::set<std::pair<double, double>> places;
  for (auto& n : at(g, "nodes").a) { at_[S(n, "name")] = {D(n, "x"), D(n, "y")}; places.insert({D(n, "x"), D(n, "y")}); }
  EQN(places.size(), at_.size());
  for (auto& e : at(g, "edges").a)
    if ((S(e, "status") == "active" || S(e, "status") == "hedged") && js(at(e, "back")) != "true") OK(at_[S(e, "from")].first < at_[S(e, "to")].first, js(e));
  EQN(at(g, "edges").a.size() - filter(at(g, "edges"), [](const J& e) { return js(at(e, "cycle")) == "true"; }).a.size(), 2);  // the three depends_on edges form a cycle
  EQS(S(o[4], "error"), "unknown entity");
  OK(!includes(at(o[5], "entities"), "Probe Tool") && includes(at(o[5], "entities"), "Web App"));
  EQ(at(o[7], "entities"), "['Lab DB', 'Probe Tool']");
  EQS(S(o[8], "error"), "unknown entity");  // main's entity, from the lab workspace
}

TEST("reason: rule builder: templates, worded so the analyzer reads a bound, previewed on a copy of the KB (breaks, holds, existing rules), nothing stored") {
  const std::string f1 = R"({"entity":"Payment Gateway","metric":"error rate","bound":"below","value":"4","unit":"%"})";
  const std::string f2 = R"({"entity":"Payment Gateway","metric":"error rate","bound":"max","value":"1","unit":"%","region":"EU"})";
  const std::string f3 = R"({"entity":"Probe Tool","metric":"p99 latency","bound":"budget","value":"200","unit":"ms","headroom":"10"})";
  const std::string f4 = R"({"entity":"Payment Gateway","metric":"","bound":"max","value":"3","unit":"%"})";
  auto o = run({ing("a", "c1", 1, doc("2026-01-01", {"Error rate of Payment Gateway is 5% in US.", "Error rate of Payment Gateway is 2% in EU.", "Error rate of Payment Gateway is 3%.",
                                                      "Error rate of Payment Gateway must not exceed 6%."})),
                ing("n", "c2", 2, "Workspace: lab\nDate: 2026-01-03\nThe p99 latency of Probe Tool is 230 ms.\n"),
                {"rule.templates"}, {"rule.build", f1}, {"rule.build", f2}, {"rule.build", f4}, {"rule.build", "nope"},
                {"rule.build", R"({"entity":"","metric":"latency","value":""})"}, {"rule.build", f3}, {"workspace", "lab"}, {"rule.build", f3}, {"rule_violations"}});
  const J& t = o[2];
  OK(t.a.size() >= 8);
  for (auto& x : t.a) for (const char* k : {"id", "label", "entity", "metric", "bound", "value"}) OK(!S(x, k).empty(), js(x));
  const J& a = o[3];
  EQS(S(a, "text"), "Error rate of Payment Gateway must stay below 4%.");
  EQS(S(a, "ref"), "rules/payment-gateway-error-rate.syn");
  EQS(S(a, "syn"), "rule error_rate(\"Payment Gateway\") < 4%");
  EQS(S(a, "source"), "rule error_rate(\"Payment Gateway\") < 4%\n");
  EQ(at(a, "recognized"), "true");
  EQS(S(a, "bound.attribute"), "error_rate"); EQS(S(a, "bound.comparator"), "<"); EQN(D(a, "bound.base_value"), 4);
  EQ(map(at(a, "breaks"), [](const J& v) { return str(S(v, "certainty") + ": " + S(v, "statement.text")); }), "['definite: Error rate of Payment Gateway is 5% in US.']");
  EQ(map(at(a, "holds"), [](const J& v) { return at(v, "statement.text"); }), "['Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 3%.']");
  EQ(map(at(a, "existing"), [](const J& v) { return at(v, "text"); }), "['Error rate of Payment Gateway must not exceed 6%.']");
  EQS(S(a, "summary"), "Breaks 1 statement(s) definitely; within the bound: 2.");
  // a regional bound binds that region's figures (and those with none), not other regions'
  EQS(S(o[4], "text"), "Error rate of Payment Gateway must not exceed 1% in EU.");
  EQ(map(at(o[4], "breaks"), [](const J& v) { return at(v, "statement.text"); }), "['Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 3%.']");
  // no metric: any figure in the unit, possible at most, and said so
  EQS(S(o[5], "text"), "Payment Gateway must not exceed 3%.");
  OK(D(o[5], "definite") == 0 && D(o[5], "possible") > 0, js(o[5]));
  OK(re(js(at(o[5], "issues")), "Name the metric"));
  EQS(S(o[6], "error"), "rule.build takes a JSON object of fields");
  EQ(at(o[7], "recognized"), "false");
  OK(re(js(at(o[7], "issues")), "Name the entity[\\s\\S]*Give the bound's value"));
  // workspaces: from main the lab figure is out of reach; in lab the budget breaks it, and the source says its workspace
  EQS(S(o[8], "text"), "The p99 latency budget for Probe Tool is 200 ms with 10% headroom.");
  EQN(at(o[8], "breaks").a.size(), 0);
  EQ(at(o[10], "bound.budget"), "true");
  EQS(S(o[10], "workspace"), "lab"); EQS(S(o[10], "source"), "workspace lab\nbudget p99_latency(\"Probe Tool\") <= 200 ms headroom 10%\n");
  EQ(map(at(o[10], "breaks"), [](const J& v) { return at(v, "statement.text"); }), "['The p99 latency of Probe Tool is 230 ms.']");
  // the preview stored nothing
  EQN(D(o[11], "count"), 0);
}

TEST("reason: read without its text, a statement is found by the whole words it is about, by their hashes") {
  const std::string text = doc("2025-02-10", {"Latency of Checkout Svc is 450 ms.", "Ledger DB blocks Archive Job."});
  auto o = run({{"add", "c1", "5", textless_record(analyze_impl(text, "ops"))},
                {"select", "{\"text\":\"latency\"}"}, {"select", "{\"text\":\"LATENCY of checkout svc\"}"}, {"select", "{\"text\":\"Checkout Service\"}"},
                {"select", "{\"text\":\"Ledger\"}"}, {"select", "{\"text\":\"laten\"}"}, {"select", "{\"text\":\"is 450\"}"}, {"select", "{\"text\":\"latency archive\"}"}});
  const std::string lat = "#" + word_hash("Latency of Checkout Svc is 450 ms."), led = "#" + word_hash("Ledger DB blocks Archive Job.");
  auto texts = [](const J& r) { return field(at(r, "facts"), "text"); };
  for (int i : {1, 2, 3}) EQJ(texts(o[i]), arr({str(lat)}), std::to_string(i));  // a word, any case; an abbreviation as its expansion
  EQJ(texts(o[4]), arr({str(led)}));
  EQS(S(o[1], "facts.0.why.0"), "words \"latency\"");
  for (int i : {5, 6, 7}) EQN(at(o[i], "facts").a.size(), 0, std::to_string(i));  // part of a word; no word it could be about; not both words
  // with its text, the same filter is a search in the text
  auto t = run({ing("ops", "c1", 5, text), {"select", "{\"text\":\"laten\"}"}});
  EQ(texts(t[1]), "['Latency of Checkout Svc is 450 ms.']");
}

TEST("reason: read without its text, the demo's inference stack gives the cached state, loops and audit its text gives") {
  const J demo = parse(reason_impl("demo", ""));
  Steps text, free;
  long t = 1;
  for (auto& d : demo.a) {  // each source as its text, and as its record made text-free (as a program's statement table is)
    const std::string c = "c" + std::to_string(t);
    text.push_back(ing(S(d, "ref"), c, t, S(d, "text")));
    free.push_back({"add", c, std::to_string(t), textless_record(analyze_impl(S(d, "text"), S(d, "ref")))});
    t++;
  }
  const Steps ops = {{"workspace", "inference"}, {"caches"}, {"loops"}, {"audit"}, {"ask", "Is the cached state of Chat API still valid?"}};
  const auto a = tail(run(text + ops), demo.a.size()), b = tail(run(free + ops), demo.a.size());
  auto caches = [](const J& r) { return map(at(r, "caches"), [](const J& c) { return str(S(c, "consumer") + " <- " + S(c, "source") + ": " + S(c, "status") + " (" + S(c, "why") + ") " + js(map(at(c, "changes"), [](const J& x) { return at(x, "touches"); }))); }); };
  auto loops = [](const J& r) { return map(at(r, "loops"), [](const J& l) { return str(S(l, "kind") + " " + S(l, "status") + ": " + js(at(l, "entities"))); }); };
  EQJ(caches(b[1]), caches(a[1]));
  OK(contains(js(caches(a[1])), ": miss"), js(caches(a[1])));  // the stack has stale cached state, found without the text too
  EQJ(loops(b[2]), loops(a[2]));
  EQN(D(b[2], "unhealthy"), D(a[2], "unhealthy"));
  size_t lists = 0;
  for (auto& kv : a[3].o) if (kv.second.t == 'a') { lists++; EQN(at(b[3], kv.first).a.size(), kv.second.a.size(), "audit " + kv.first); }
  OK(lists > 5, std::to_string(lists) + " audit lists");
  EQS(S(b[4], "intent"), S(a[4], "intent")); EQN(at(b[4], "items").a.size(), at(a[4], "items").a.size());
}

// Its 16-hex-digit runs cut to 12: a wording token, skeleton or about-word hash as the knowledge compares it.
std::string hex48(const std::string& s) {
  std::string o;
  auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
  for (size_t i = 0; i < s.size();) {
    size_t j = i;
    while (j < s.size() && hex(s[j])) j++;
    if (j == i) { o += s[i++]; continue; }
    const bool alone = (i == 0 || !isalnum((unsigned char)s[i - 1])) && (j == s.size() || !isalnum((unsigned char)s[j]));
    o += s.substr(i, alone && j - i == 16 ? 12 : j - i);
    i = j;
  }
  return o;
}
TEST("reason: read without its text, a statement's hashes read alike 64 or 48 bits wide: knowledge holding both (format 6's tables beside older ones) reasons as either width does") {
  const J demo = parse(reason_impl("demo", ""));
  Steps w16, w12, mixed;
  long t = 1;
  for (auto& d : demo.a) {
    const std::string c = "c" + std::to_string(t), raw = analyze_impl(S(d, "text"), S(d, "ref"));
    w16.push_back({"add", c, std::to_string(t), textless_record(raw, 16)});
    w12.push_back({"add", c, std::to_string(t), textless_record(raw, 12)});
    mixed.push_back({"add", c, std::to_string(t), textless_record(raw, t % 2 ? 16 : 12)});
    t++;
  }
  const std::string last = "c" + std::to_string(t - 1);
  const Steps ops = {{"workspace", "*"}, {"conflicts"}, {"supersessions"}, {"diff", "c2", last}, {"select", "{\"added_between\":[\"c2\",\"" + last + "\"]}"},
                     {"select", "{\"text\":\"latency\"}"}, {"impact", "Ledger DB", "5"}, {"caches"}, {"loops"}, {"rule_violations"}, {"audit"}};
  const auto a = tail(run(w16 + ops), w16.size()), b = tail(run(w12 + ops), w12.size()), m = tail(run(mixed + ops), mixed.size());
  EQN(a.size(), ops.size()); EQN(b.size(), ops.size()); EQN(m.size(), ops.size());
  OK(re(js(a[1]) + js(a[2]), "\"#[0-9a-f]{16}\""), "the demo's conflicts or updates name statements by their tokens: " + js(a[2]).substr(0, 300));
  OK(js(a[5]).find("#") != std::string::npos, "a statement found by its words: " + js(a[5]).substr(0, 200));
  for (size_t i = 1; i < ops.size(); i++) {
    EQS(hex48(js(b[i])), hex48(js(a[i])), ops[i][0] + ": 48 bits as 64");
    EQS(hex48(js(m[i])), hex48(js(a[i])), ops[i][0] + ": both widths as 64");
  }
  // The tokens are as written: 64 bits in a format 5 table, 48 in format 6's.
  OK(re(js(a[5]), "\"#[0-9a-f]{16}\""), js(a[5]).substr(0, 200));
  OK(re(js(b[5]), "\"#[0-9a-f]{12}\""), js(b[5]).substr(0, 200));
}

TEST("reason: version: the release (semantic versioning) and the formats this build reads and writes") {
  auto o = run({{"version"}});
  EQS(S(o[0], "release"), kReleaseVersion);
  OK(re(S(o[0], "release"), "^[0-9]+\\.[0-9]+\\.[0-9]+$"), S(o[0], "release"));
  EQS(S(o[0], "analyzer"), kAnalyzerVersion); EQS(S(o[0], "schema"), kSchemaVersion);
  OK(!has(o[0], "snapshot"), "the store keeps only its program: no snapshots");
  OK(!has(o[0], "mmprog"), "one program format");
  EQN(D(o[0], "synprog"), kSynprogVersion);
}

}  // namespace reason_test
