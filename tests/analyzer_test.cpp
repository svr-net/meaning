// The analyzer suite: text in, one record out (analyze_impl in src/meaning.cpp). Included by tests/run.cpp.


namespace analyzer_test {
using namespace check;

J an(const std::string& text, const std::string& ref = "") { return parse(analyze_impl(text, ref)); }

const std::string DOC = "Skip to content\nAuthor: Ana Ray\nDate: 2025-03-01\n"
  "Service Alpha depends on Service Beta. We decided to use Postgres because it is reliable. Latency is 250 under load. However, the figure is estimated.\n"
  "Policy X supersedes Policy Y.\n";

// Analyzer output is pinned to source.analyzer: a record says which analyzer made it, so stores can re-analyze older records
// from their stored sources. If this test fails because you changed the analyzer on purpose, bump kAnalyzerVersion in
// src/meaning.cpp and update both values below (the new fingerprint is in the failure message). The corpus exercises every
// current rule, but a rule for text it does not contain (a new keyword) changes nothing here: add such text when you add one.
// The fingerprint is the first 16 hex digits of SHA-256 over the records, each as JSON.stringify writes it, joined by newlines.
const char* PINNED_ANALYZER = "11";
const char* PINNED_FINGERPRINT = "c0f8b4c20dafed8d";

typedef std::vector<std::pair<std::string, std::string>> Docs;  // text, ref
// One of each structured format the analyzer lowers (formats.cpp), plus questions and parentheses in prose.
const Docs STRUCTURED = {
  {"service,owner,latency_ms,region,depends_on,status,deprecated\nCheckout Service,Team Alpha,250,EU,\"Ledger DB; Redis Cache\",Degraded,false\n"
   "Ledger DB,Team Beta,40,US,,Healthy,true\nPayments,,,,n/a,,\n", "csv"},
  {"| Service | max_latency_ms | blocked_by | notes |\n|---|---|---|---|\n| Checkout Service | 300 | Fraud Check | Must not exceed 300 ms during peak. |\n", "md"},
  {"date\tp99_latency_ms\terror_rate_pct\n2025-03-01\t250\t0.4\n2025-03-02\t410\t1.2\n", "tsv"},
  {"{\"services\":[{\"name\":\"Checkout Service\",\"depends_on\":[\"Ledger DB\"],\"latency_ms\":250,\"env\":\"prod\",\"limits\":{\"latency_ms\":300},"
   "\"is_public\":true,\"has_cache\":false,\"database\":\"Postgres\",\"note\":\"Checkout Service must not exceed 300 ms.\"},"
   "{\"name\":\"Ledger DB\",\"owner\":\"Team Beta\",\"desc\":\"Ledger DB is the \\u201csystem of record\\u201d.\"}],\"owner\":\"Team Alpha\",\"region\":\"EU\"}", "json"},
  {"{\"ts\":\"2025-03-01T10:00:00Z\",\"service\":\"checkout-service\",\"level\":\"error\",\"msg\":\"timeout calling ledger-db after 5000 ms\"}\n"
   "{\"ts\":\"2025-03-02T10:00:00Z\",\"service\":\"checkout-service\",\"level\":\"info\",\"msg\":\"recovered\"}\n", "jsonl"},
  {"2025-03-01T10:00:00Z ERROR checkout-service: timeout calling ledger-db after 5000 ms\n[2025-03-01 10:00:02] [WARN] [ledger] slow query took 2 s\n"
   "    at Foo.bar(Foo.java:10)\n2025-03-01 10:00:05 INFO Payment Gateway recovered\n", "log"},
  {"diff --git a/notes.md b/notes.md\nindex 1a2b..3c4d 100644\n--- a/notes.md\n+++ b/notes.md\n@@ -1,3 +1,3 @@\n-Checkout Service depends on Ledger DB.\n"
   "+Checkout Service no longer depends on Ledger DB.\n Payment Gateway uses Redis Cache.\n+Is Redis Cache the bottleneck?\n\\ No newline at end of file\n", "diff"},
  {"--- a/deploy/checkout.yaml\n+++ b/deploy/checkout.yaml\n@@ -1,5 +1,4 @@\n service: Checkout Service\n-cache_ttl: 30m\n+cache_ttl: 10m\n-retries: 3\n"
   "   timeout_ms: 500 # p99\n+owner: Team Beta\n", "cfgdiff"},
  {"Workspace: News Archive\nDate: 2008-03-01\nLedger DB was founded in 1990.\n", "workspace"},
  {"Checkout Service (which depends on Ledger DB, e.g. for balances) is slow. Why would anyone use Redis Cache? Is the Ledger DB really the bottleneck? "
   "Ledger DB is slow (see the March report. It was bad.) today. Report Tool is not deprecated.", "questions"},
  {"{\"broken\": [1, 2", "badjson"}};

std::string rules_doc() {
  std::string s = "From: Ops Desk\nValid from 2023-04-01\nEffective 2023-05-01 for EU Region.\nSubscribe | Privacy policy | Back to top\n"
    "We chose Kafka instead of Rabbit MQ; the rationale is throughput. We rejected Mongo. We will migrate in Q3. "
    "Assuming no outage, Payments App is part of Core Platform. Search Index owns Query Cache unless overloaded, except Fridays. "
    "Login Flow calls Auth API. It may not scale. Cost is approximately $5 per run. Uptime is estimated at 99.9%. Caveat: Cache Tier might lag. "
    "Reportedly Batch Job uses 4 GB and 2 nodes. Possibly 12 retries. Report Tool is deprecated. Old API is superseded. "
    "Fax Gateway is obsolete; Wiki Page is outdated. New Router replaces Old Router. Build Bot deprecated Legacy CI. "
    "If Queue Worker blocks Ingest Svc, about 30 jobs stall. Latency was 120ms, 3.5 s and 1,200 requests. Version 2.1 shipped 7.\n"
    // every unit the missing-unit check knows, and every boilerplate key on its own line
    "Limits: 5 %, 6 ms, 7 s then, 8 sec, 9 min, 10 hour, 11 day, 12 week, 13 month, 14 year, 15 kb, 16 mb, 17 gb, 18 tb, 19 usd, 20 eur, "
    "21 users, 22 requests, 23 percent, 24 x faster, 25 items, 26 rows, 27 nodes, 28 ms. 29 s. 30 s, $31 and 32 apples.\n";
  const char* keys[] = {"Skip to content", "Cookie notice", "All rights reserved", "Privacy policy", "Terms of use", "Subscribe now", "Sign in", "Log in",
                        "Menu", "Share this", "Back to top", "Click here"};
  for (size_t i = 0; i < 12; i++) s += (i ? "\n" : "") + std::string(keys[i]);
  return s;
}

Docs corpus() {
  Docs c = {{DOC, "doc1"}, {"{\"a\":1}", ""}, {"a,b\n1,2\n3,4", "t"}, {"2025-01-01 INFO start\n2025-01-02 WARN x", "l"},
    {"By Ana Ray\nThe API uses Redis. It calls Ledger. Latency is about 200 ms in May 2025. Rollout may fail unless Billing App is ready.", "b"},
    {"Café Münster decided to use Zürich-Server — naïve “quotes” and 日本語 テキスト. 😀 Emoji here too.\nPayment Gateway supersedes Legacy Billing.", "u8"},
    {"Skip to content\nCookie settings\nDate: 2024-02-01\nCheckout Svc is cached. Checkout Service is not cached. 3 of 7 nodes are down.", "c"},
    {rules_doc(), "rules"},
    // a budget's margin is the headroom, not what the budget caps (analyzer 11)
    {"The p99 latency budget for Probe Tool is 200 ms with 10% headroom. Keep 20% headroom on Probe Tool.", "budget-margin"},
    {"Effective 2022-09-01 for all teams.\nThis note is about Search Index tuning. Released in May 2025. However Batch Job failed twice.", "effective"},
    {"By Ana Maria Del Rio Garcia Lopez\nRoute Map uses Geo DB.", "long-byline"},
    // offsets of later sentences on a line, possessives, typographic quotes, dashes, dotted initials, contractions, prepositions
    // polarity, quantities, actors, standards and client scope (analyzer 5)
    {"Author: Ana Ray\nDecision: Marcus is shipping a 10-minute Redis cache for Checkout Service. Caching should cut latency by ~60%. "
     "Security (Priya) flagged a PCI-DSS rule. Do not cache past 15 minutes. Checkout Service does not use Redis. Legacy API no longer depends on Ledger DB. "
     "Billing App never calls Fraud Check. Ledger DB isn't owned by Payments Team. Latency of Checkout Service must not exceed 300 ms. "
     "Uptime must be at least 99.9% on iOS and Android clients. The proposal was approved by Priya. Owner: Dana Lee. Researchers noted 3 GB, 2 hours, "
     "$40 and 1,200 requests. In the 1970s, 8-year-olds kept data under 20 KB for GDPR, HIPAA, SOC 2, ISO 27001 and the SLA. "
     "Colleagues at Johns Hopkins University reported it. Retention is no more than 30 days. Errors stay below 2 percent. Please do not use the \"Refresh\" button.", "a5"},
    {"Readers of Austen’s novels mention “Emma”. For more, see the U.S. report by Mr. Darcy — Ph.D. holders at Frösön Lab. I’ll ask Microsoft's System Centre team. "
     "In 2020 Checkout Service, Auth API, Ledger DB and Search Index used Amazon.com via USB 2.0 Hub.", "typography"},
    // units and measured attributes in capitals, team words and honorifics that start a name, dotted region codes (analyzer 6)
    {"Team Beta owns Checkout Service. Squad Nine runs Fraud Check. Dr. Lee approved it. We will set the cache TTL to 30 minutes for Checkout Service. "
     "Ledger DB holds 4 TB and 512 GB of indexes; p99 latency is 80 ms and MTTR is 2 hours. CPU of Batch Job is 80%. Errors rose in the U.K. and E.U. markets.", "a6"}};
  // structured sources lowered to statements, questions, parentheses (analyzer 7)
  c.insert(c.end(), STRUCTURED.begin(), STRUCTURED.end());
  return c;
}
const std::string& text_of(const Docs& d, const std::string& ref) { for (auto& x : d) if (x.second == ref) return x.first; static std::string none; return none; }

std::string edge(const J& x) { return S(x, "subject") + "|" + S(x, "predicate") + "|" + S(x, "object"); }
std::string edge_id(const J& x) { return S(x, "subject_id") + "|" + S(x, "predicate") + "|" + S(x, "object_id"); }
J statements(const J& r) { return cat({&at(r, "claims"), &at(r, "decisions"), &at(r, "caveats")}); }
J ids(const J& entities) { return map(entities, [](const J& e) { return at(e, "id"); }); }
J texts(const J& a, const char* key = "claim") { return map(a, [&](const J& c) { return at(c, key); }); }
J by_claim(const J& r) { J o; o.t = 'o'; for (auto& x : statements(r).a) o.o.push_back({S(x, "claim"), x}); return o; }

TEST("analyzer: format and context") {
  J r = an(DOC, "doc1");
  EQS(S(r, "source.format"), "text"); EQS(S(r, "source.author"), "Ana Ray");
  EQS(S(r, "source.applies"), "2025-03-01"); EQN(D(r, "source.boilerplate_removed"), 1);
}
TEST("analyzer: relationships") {
  J p = map(at(an(DOC, "doc1"), "relationships"), [](const J& x) { return str(edge(x)); });
  OK(includes(p, "Service Alpha|depends_on|Service Beta")); OK(includes(p, "Policy X|supersedes|Policy Y"));
}
TEST("analyzer: decision, caveat, warning") {
  J r = an(DOC, "doc1");
  OK(contains(S(r, "decisions.0.claim"), "Postgres")); OK(contains(S(r, "caveats.0.claim"), "estimated"));
  EQ(at(r, "warnings.0.values"), "['250']");
}
TEST("analyzer: provenance") {
  J r = an(DOC, "doc1");
  for (auto& c : statements(r).a) { EQS(S(c, "provenance.source_ref"), "doc1"); OK(D(c, "provenance.line") >= 1); }
}
TEST("analyzer: formats") {
  EQS(S(an("{\"a\":1}"), "source.format"), "json");
  EQS(S(an("a,b\n1,2\n3,4"), "source.format"), "table");
  EQS(S(an("2025-01-01 INFO start\n2025-01-02 WARN x"), "source.format"), "log");
  EQS(S(an("   "), "source.format"), "empty");
}
TEST("analyzer: source context: declared by a Context line (not a claim), inferred for historical accounts, else the default") {
  J d = an("Context: Roman history\nThe Ledger holds 40 tonnes.\n");
  EQ(at(d, "source.context"), "{ name: 'roman history', kind: 'reference', basis: 'declared' }");
  EQ(texts(at(d, "claims")), "['The Ledger holds 40 tonnes.']");
  EQ(at(an("Domain: Payments (operational)\nCheckout Service uses Ledger DB.\n"), "source.context"), "{ name: 'payments', kind: 'operational', basis: 'declared' }");
  EQS(S(an("Context: Field notes (archive)\nThe dam is full.\n"), "source.context.kind"), "reference");
  J h = an("The Mint was founded in 1820 by the Senate. The Mint was closed in 1902.\n");
  EQ(at(h, "source.context"), "{ name: 'history', kind: 'reference', basis: 'inferred' }");
  // Past tense alone is not history: incident notes date by ISO dates and clock times, and name engineering entities.
  EQS(S(an("On 2024-05-01 the cache failed at 03:00. We rolled back in 2024.\n"), "source.context.name"), "default");
  EQS(S(an("Checkout Service was down in 2019. It was restored in 2019.\n"), "source.context.name"), "default");
  EQ(at(an("Checkout Service uses Redis.\n"), "source.context"), "{ name: 'default', kind: 'operational', basis: 'inferred' }");
}
TEST("analyzer: quotes escaped / valid JSON") { EQS(S(an("He said \"hi\" \\ there.\n"), "claims.0.claim"), "He said \"hi\" \\ there."); }
TEST("analyzer: analyzer output is pinned to its version") {
  std::string all;
  bool first = true;
  for (auto& d : corpus()) {
    J o = an(d.first, d.second);
    EQS(S(o, "source.analyzer"), PINNED_ANALYZER, d.second);
    all += (first ? "" : "\n") + js(o);
    first = false;
  }
  std::string fp = sha256(all).substr(0, 16);
  EQS(fp, PINNED_FINGERPRINT, "analyzer output changed: bump kAnalyzerVersion in src/meaning.cpp, then update PINNED_FINGERPRINT");
}
TEST("analyzer: tables: one statement per cell, keyed by the row; relation columns are edges, scope columns scope, flags polarity") {
  J r = an(text_of(STRUCTURED, "csv"), "csv");
  EQS(S(r, "source.format"), "table");
  EQ(map(at(r, "entities"), [](const J& e) { return str(S(e, "id") + ":" + S(e, "type")); }),
     "['checkout-service:service', 'ledger-database:datastore', 'redis-cache:cache', 'team-alpha:team', 'team-beta:team']");
  EQ(map(at(r, "relationships"), [](const J& x) { return str(edge_id(x) + "|" + S(x, "direction")); }),
     "['team-alpha|owns|checkout-service|reverse', 'checkout-service|depends_on|ledger-database|forward', 'checkout-service|depends_on|redis-cache|forward', 'team-beta|owns|ledger-database|reverse']");
  const J& lat = find(at(r, "claims"), [](const J& c) { return S(c, "origin.column") == "latency_ms" && S(c, "origin.key") == "Checkout Service"; });
  EQS(S(lat, "claim"), "Checkout Service latency is 250 ms (in EU)."); EQ(at(lat, "scope"), "{ region: 'EU' }");
  EQ(map(at(lat, "quantities"), [](const J& q) { return arr({at(q, "base_value"), at(q, "base_unit"), at(q, "about")}); }), "[[0.25, 's', 'latency']]");
  EQ(at(lat, "entity_ids"), "['checkout-service']");
  EQN(D(lat, "origin.row"), 1);
  // "Degraded" is a value, not a name; "false" denies the flag (not deprecated); "true" sets it
  OK(!some(at(r, "entities"), [](const J& e) { auto& i = S(e, "id"); return i == "degraded" || i == "healthy" || i == "false" || i == "true"; }));
  J dep = filter(at(r, "claims"), [](const J& c) { return S(c, "origin.column") == "deprecated"; });
  EQ(map(dep, [](const J& c) { return arr({at(c, "origin.key"), at(c, "polarity"), at(c, "status")}); }),
     "[['Checkout Service', 'negative', 'active'], ['Ledger DB', 'positive', 'deprecated']]");
  // a row whose cells are empty or n/a states nothing
  OK(!some(at(r, "claims"), [](const J& c) { return S(c, "origin.key") == "Payments"; }));
  J md = an(text_of(STRUCTURED, "md"), "md");
  EQS(S(md, "source.format"), "table");
  EQ(map(at(md, "claims"), [](const J& c) { return arr({at(c, "claim"), at(c, "modality")}); }),
     "[['Checkout Service latency must not exceed 300 ms.', 'rule'], ['Checkout Service is blocked by Fraud Check.', 'observed'], ['Checkout Service: Must not exceed 300 ms during peak.', 'rule']]");
  EQ(texts(at(md, "claims.0.quantities"), "comparator"), "['<=']");
  EQ(map(at(md, "relationships"), [](const J& x) { return str(edge_id(x)); }), "['fraud-check|blocks|checkout-service']");
  EQ(ids(at(md, "entities")), "['checkout-service', 'fraud-check']");  // "Must" after the subject prefix is not a name
  J tsv = an(text_of(STRUCTURED, "tsv"), "tsv");  // no key column: the row is the statement, dated by its date column
  EQS(S(tsv, "source.format"), "table");
  EQ(map(at(tsv, "claims"), [](const J& c) { return arr({at(c, "claim"), at(c, "scope.time_window")}); }),
     "[['p99 latency is 250 ms, error rate is 0.4% (as of 2025-03-01).', '2025-03-01'], ['p99 latency is 410 ms, error rate is 1.2% (as of 2025-03-02).', '2025-03-02']]");
  EQ(at(tsv, "entities"), "[]"); EQ(at(tsv, "warnings"), "[]");
  EQS(S(an("name,notes\n\"Ledger, DB\",\"He said \"\"no\"\" twice.\"\n"), "claims.0.claim"), "Ledger, DB: He said \"no\" twice.");  // quoted cells
}
TEST("analyzer: JSON: values by path; names from name members and containers; limits are bounds; prose members are read as prose") {
  J r = an(text_of(STRUCTURED, "json"), "json");
  EQS(S(r, "source.format"), "json");
  auto by = [&](const std::string& path) -> const J& { return find(at(r, "claims"), [&](const J& c) { return S(c, "origin.path") == path; }); };
  EQS(S(by("/services/0/latency_ms"), "claim"), "Checkout Service latency is 250 ms (in EU, in production).");
  EQ(at(by("/services/0/latency_ms"), "scope"), "{ region: 'EU', environment: 'production' }");
  EQS(S(by("/services/0/limits/latency_ms"), "modality"), "rule"); EQS(S(by("/services/0/limits/latency_ms"), "quantities.0.comparator"), "<=");
  EQS(S(by("/services/0/is_public"), "claim"), "Checkout Service is public (in EU, in production).");
  EQS(S(by("/services/0/has_cache"), "polarity"), "negative");
  EQ(at(by("/services/0/database"), "entity_ids"), "['checkout-service', 'postgres']");
  EQS(S(by("/services/0/note"), "claim"), "Checkout Service must not exceed 300 ms."); EQS(S(by("/services/0/note"), "modality"), "rule");
  EQS(S(by("/services/1/desc"), "claim"), "Ledger DB is the “system of record”.");  // escapes decoded; cited as the string token
  EQ(map(at(r, "entities"), [](const J& e) { return str(S(e, "id") + ":" + S(e, "type")); }),
     "['checkout-service:service', 'ledger-database:datastore', 'postgres:datastore', 'team-beta:team']");
  EQ(map(at(r, "relationships"), [](const J& x) { return str(edge_id(x)); }), "['checkout-service|depends_on|ledger-database', 'team-beta|owns|ledger-database']");
  J l = an(text_of(STRUCTURED, "jsonl"), "jsonl");
  EQS(S(l, "source.format"), "jsonl");
  EQ(map(at(l, "claims"), [](const J& c) { return arr({at(c, "origin.path"), at(c, "scope.time_window")}); }),
     "[['/0/level', '2025-03-01'], ['/0/msg', '2025-03-01'], ['/1/level', '2025-03-02'], ['/1/msg', '2025-03-02']]");
  EQ(at(l, "claims.1.entity_ids"), "['checkout-service', 'ledger-database']");
  J bad = an("{\"broken\": [1, 2", "bad");
  EQS(S(bad, "source.format"), "text"); EQS(S(bad, "warnings.0.type"), "malformed_json");
  EQS(S(an("{\"a\":1}"), "source.format"), "json");
}
TEST("analyzer: logs: time, level and component read off; the level is never an entity; stack frames state nothing") {
  J r = an(text_of(STRUCTURED, "log"), "log");
  EQS(S(r, "source.format"), "log");
  EQ(map(at(r, "claims"), [](const J& c) { return arr({at(c, "claim"), at(c, "origin.level"), at(c, "origin.component"), at(c, "scope.time_window")}); }),
     "[['checkout-service: timeout calling ledger-db after 5000 ms (2025-03-01)', 'ERROR', 'checkout-service', '2025-03-01'],"
     " ['ledger: slow query took 2 s (2025-03-01)', 'WARN', 'ledger', '2025-03-01'], ['Payment Gateway recovered (2025-03-01)', 'INFO', null, '2025-03-01']]");
  EQS(S(r, "claims.0.origin.time"), "2025-03-01T10:00:00Z");
  OK(!some(at(r, "entities"), [](const J& e) { auto& i = S(e, "id"); return i == "error" || i == "warn" || i == "info" || i == "foo.bar-foo.java-10"; }),
     js(ids(at(r, "entities"))));
  EQ(at(r, "warnings"), "[]");
}
TEST("analyzer: diffs: added and context lines are current, removed lines are kept apart; markers and headers are not text") {
  J r = an(text_of(STRUCTURED, "diff"), "diff");
  EQS(S(r, "source.format"), "diff");
  EQ(map(at(r, "claims"), [](const J& c) { return arr({at(c, "claim"), at(c, "origin.change"), at(c, "origin.file")}); }),
     "[['Checkout Service no longer depends on Ledger DB.', 'added', 'notes.md'], ['Payment Gateway uses Redis Cache.', 'context', 'notes.md']]");
  EQ(map(at(r, "removed"), [](const J& c) { return arr({at(c, "claim"), at(c, "origin.change")}); }), "[['Checkout Service depends on Ledger DB.', 'removed']]");
  OK(S(r, "removed.0.id") != S(r, "claims.0.id"));
  EQ(map(at(r, "relationships"), [](const J& x) { return str(S(x, "subject_id") + "|" + S(x, "polarity") + "|" + S(x, "predicate") + "|" + S(x, "object_id")); }),
     "['checkout-service|negative|depends_on|ledger-database', 'payment-gateway|positive|uses|redis-cache']");  // a removed line's relation is not stated
  EQ(map(at(r, "questions"), [](const J& q) { return arr({at(q, "question"), at(q, "entity_ids")}); }), "[['Is Redis Cache the bottleneck?', ['redis-cache']]]");
}
TEST("analyzer: config diffs: key lines are attributes of the file's subject; a changed key is an update naming what it supersedes, a removed one a retraction") {
  J r = an(text_of(STRUCTURED, "cfgdiff"), "cfg");
  EQS(S(r, "source.format"), "diff");
  EQ(map(at(r, "claims"), [](const J& c) { return arr({at(c, "claim"), at(c, "origin.change"), at(c, "origin.key"), at(c, "change")}); }),
     "[['Checkout Service cache ttl is now 10m.', 'added', 'cache_ttl', 'override'], ['Checkout Service retries is no longer 3.', 'removed', 'retries', 'retraction'], "
     "['Checkout Service timeout is 500 ms.', 'context', 'timeout_ms', undefined], ['Checkout Service is owned by Team Beta.', 'added', 'owner', undefined]]");
  EQ(map(at(r, "removed"), [](const J& c) { return arr({at(c, "claim"), at(c, "origin.retracted")}); }),
     "[['Checkout Service cache ttl is 30m.', false], ['Checkout Service retries is 3.', true]]");
  EQS(S(r, "claims.0.supersedes"), S(r, "removed.0.id"));  // the update names the value it replaces
  EQS(S(r, "claims.0.origin.replaces"), "30m");
  EQS(S(r, "claims.1.supersedes"), S(r, "removed.1.id"));
  EQS(S(r, "claims.1.negation"), "no_longer");
  EQ(at(r, "claims.0.quantities"), "[{ text: '10m', value: 10, unit: 'min', comparator: '=', base_value: 600, base_unit: 's', about: 'ttl' }]");
  EQ(map(at(r, "relationships"), [](const J& x) { return str(edge_id(x)); }), "['team-beta|owns|checkout-service']");
  EQN(at(r, "warnings").a.size(), 1);  // "retries: 3" has no unit: warned once, on the removed line, not again on its retraction
  // Prose with a colon is still prose; outside a configuration file only a lower-case key with a short value is a setting.
  J p = an("--- a/n.md\n+++ b/n.md\n@@ -1 +1 @@\n-Decision: we keep Redis for sessions.\n+Decision: we drop Redis for sessions.\n", "n");
  EQ(texts(at(p, "decisions")), "['Decision: we drop Redis for sessions.']");
  EQ(at(p, "decisions.0.supersedes"), "undefined");
}
TEST("analyzer: a Workspace line names the source's workspace (a namespace) and states nothing; main is the default") {
  J r = an(text_of(STRUCTURED, "workspace"), "w");
  EQS(S(r, "source.workspace"), "news-archive");
  EQ(texts(at(r, "claims")), "['Ledger DB was founded in 1990.']");
  EQ(at(an("Workspace: main\nLedger DB is slow."), "source.workspace"), "undefined");
  EQ(at(an("Ledger DB is slow."), "source.workspace"), "undefined");
}
TEST("analyzer: questions are asked, not stated; a sentence does not end inside parentheses; \"not deprecated\" is not deprecated") {
  J r = an(text_of(STRUCTURED, "questions"), "q");
  EQ(texts(at(r, "questions"), "question"), "['Why would anyone use Redis Cache?', 'Is the Ledger DB really the bottleneck?']");
  EQ(texts(at(r, "claims")), "['Checkout Service (which depends on Ledger DB, e.g. for balances) is slow.', "
     "'Ledger DB is slow (see the March report. It was bad.) today.', 'Report Tool is not deprecated.']");
  EQS(S(r, "claims.2.status"), "active");
  EQ(at(an("Does Checkout Service depend on Ledger DB?"), "relationships"), "[]");
  EQ(texts(at(an("A (b. C) d. E f."), "claims")), "['A (b. C) d.', 'E f.']");
  EQ(texts(at(an("Unclosed (paren. Next one."), "claims")), "['Unclosed (paren.', 'Next one.']");
}
TEST("analyzer: dedupe") { EQN(at(an("Same thing here. Same thing here."), "claims").a.size(), 1); }
TEST("analyzer: sentence-initial pronouns and articles are not entities") {
  J s = an("We decided to use Postgres. The API uses Redis. It calls Ledger. However, Billing may fail.");
  EQ(texts(at(s, "entities"), "name"), "['API', 'Billing', 'Ledger', 'Postgres', 'Redis']");
  EQ(map(at(s, "relationships"), [](const J& x) { return str(edge(x)); }), "['API|uses|Redis']");  // "It" has no referent
  EQ(at(s, "decisions.0.tags"), "['Postgres']");
}
TEST("analyzer: byline author only for a short line of names") {
  J a = an("By Ana Ray\nBilling depends on Ledger.\n");
  EQS(S(a, "source.author"), "Ana Ray"); EQN(at(a, "claims").a.size(), 1);  // the byline is context, not a claim
  EQS(S(an("By 2026, we will migrate Billing.\n"), "source.author"), "");
  EQS(S(an("By default, Billing retries.\n"), "source.author"), "");
}
TEST("analyzer: \"about\" hedges only before a number, \"May\" before a number is a date") {
  J c = by_claim(an("This guide is about Kubernetes networking. Latency is about 200 ms. Released in May 2025. Rollout may fail."));
  auto review = [&](const std::string& k) { for (auto& m : c.o) if (m.first == k) return at(m.second, "review_needed"); return J(); };
  EQJ(review("This guide is about Kubernetes networking."), boolean(false));
  EQJ(review("Latency is about 200 ms."), boolean(true));
  EQJ(review("Released in May 2025."), boolean(false));
  EQJ(review("Rollout may fail."), boolean(true));
}
TEST("analyzer: canonical entities: one id for case, separator, abbreviation and version variants") {
  J r = an("Checkout Service depends on ledger_db. checkout-service calls Auth API. v2.4 checkout is slow. Checkout Svc v2.5 shipped. Ledger is fine.");
  auto v = list(ids(at(r, "entities")));
  std::sort(v.begin(), v.end());
  EQJ(jstrs(v), L("['auth-api', 'checkout-service', 'ledger-database']"));
  const J& c = find(at(r, "entities"), [](const J& e) { return S(e, "id") == "checkout-service"; });
  EQS(S(c, "name"), "Checkout Service"); EQS(S(c, "type"), "service");
  auto al = list(at(c, "aliases"));
  std::sort(al.begin(), al.end());
  EQJ(jstrs(al), L("['Checkout Service', 'Checkout Svc v2.5', 'checkout-service', 'v2.4 checkout']"));
  EQ(at(c, "versions"), "['v2.4', 'v2.5']");
  const J& l = find(at(r, "entities"), [](const J& e) { return S(e, "id") == "ledger-database"; });
  EQS(S(l, "type"), "datastore"); OK(includes(at(l, "aliases"), "Ledger"));  // linked by its base name
  EQ(texts(at(r, "claims"), "entity_ids"), "[['checkout-service', 'ledger-database'], ['checkout-service', 'auth-api'], ['checkout-service'], ['checkout-service'], ['ledger-database']]");
  EQ(map(at(r, "relationships"), [](const J& x) { return str(edge_id(x)); }), "['checkout-service|depends_on|ledger-database', 'checkout-service|calls|auth-api']");
}
TEST("analyzer: words that only start sentences, dates, regions and platforms are not entities") {
  J r = an("Latency was 1.8s in May 2025. Do not cache in EU for Safari users. Rollout is done. Billing depends on Ledger.");
  EQ(texts(at(r, "entities"), "name"), "['Billing', 'Ledger']");  // relation ends are names even at the start of a sentence
}
TEST("analyzer: modality: observed, decided, proposal, hypothetical, rule, caveat") {
  J r = an("Latency was 1.8s. We decided to use Postgres. We will migrate in Q3. Caching should cut latency by about 60%. "
           "Do not cache past 15 minutes. Checkout Service must not exceed 500 ms. However, the baseline is skewed.");
  J m; m.t = 'o';
  for (auto& x : statements(r).a) m.o.push_back({S(x, "claim"), at(x, "modality")});
  EQ(m, "{ 'Latency was 1.8s.': 'observed', 'We decided to use Postgres.': 'decided', 'We will migrate in Q3.': 'proposal',"
        " 'Caching should cut latency by about 60%.': 'hypothetical', 'Do not cache past 15 minutes.': 'rule',"
        " 'Checkout Service must not exceed 500 ms.': 'rule', 'However, the baseline is skewed.': 'caveat' }");
}
TEST("analyzer: scope envelope: time window, region, environment, client, population, condition") {
  J s = an("Checkout Service is slow in EU production for mobile Safari users under load. Latency was 200 ms in Q3 2025. "
           "Error rate rose since March 2024. Uptime was 99% between 2023-01 and 2023-06 in eu-west-1 staging. Guest checkout fails on iOS when the cache is cold. "
           "Billing App depends on Ledger DB.");
  EQ(texts(at(s, "claims"), "scope"), "[{ region: 'EU', environment: 'production', client: 'mobile Safari', condition: 'under load' },"
     " { time_window: '2025-Q3' }, { time_window: '2024-03..' }, { time_window: '2023-01..2023-06', region: 'eu-west-1', environment: 'staging' },"
     " { population: 'guest', client: 'iOS', condition: 'when the cache is cold' }, {}]");
  J c = an("Checkout fails for returning users on iOS and Android clients. Enterprise customers use Chrome. New users churn.");
  EQ(texts(at(c, "claims"), "scope"), "[{ client: 'iOS, Android', population: 'returning users' }, { client: 'Chrome', population: 'enterprise customers' }, { population: 'new users' }]");
}
TEST("analyzer: relations: standard predicates, passive voice reversed, negation kept as polarity, strength from hedging") {
  J r = an("Billing App is blocked by Fraud Check. Rate Limiter limits Checkout API. Circuit Breaker mitigates Ledger Outage. "
           "Latency Probe monitors Checkout API. Search Index conflicts with Query Cache. Legacy API no longer depends on Ledger DB. "
           "Report Tool reportedly uses Data Lake. We will make Billing App rely on New Ledger.");
  EQ(map(at(r, "relationships"), [](const J& x) { return arr({str(edge(x)), at(x, "direction"), at(x, "weight"), at(x, "polarity")}); }),
     "[['Fraud Check|blocks|Billing App', 'reverse', 1, 'positive'], ['Rate Limiter|constrains|Checkout API', 'forward', 1, 'positive'],"
     " ['Circuit Breaker|mitigates|Ledger Outage', 'forward', 1, 'positive'], ['Latency Probe|measures|Checkout API', 'forward', 1, 'positive'],"
     " ['Search Index|contradicts|Query Cache', 'forward', 1, 'positive'], ['Legacy API|depends_on|Ledger DB', 'forward', 1, 'negative'],"
     " ['Report Tool|uses|Data Lake', 'forward', 0.6, 'positive'], ['Billing App|depends_on|New Ledger', 'forward', 0.5, 'positive']]");
  EQS(S(r, "relationships.5.negation"), "no_longer");
}

// Collapses runs of white space (JavaScript's \s: ASCII white space, NBSP, and the Unicode spaces) to one space.
std::string squash(const std::string& s) {
  std::string o;
  bool sp = false;
  for (size_t i = 0; i < s.size();) {
    unsigned char c = s[i];
    size_t n = 0;
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') n = 1;
    else if (c == 0xC2 && i + 1 < s.size() && (unsigned char)s[i + 1] == 0xA0) n = 2;
    else if (c == 0xE2 && i + 2 < s.size() && (unsigned char)s[i + 1] == 0x80 && (((unsigned char)s[i + 2] >= 0x80 && (unsigned char)s[i + 2] <= 0x8A) || (unsigned char)s[i + 2] == 0xA8 || (unsigned char)s[i + 2] == 0xA9 || (unsigned char)s[i + 2] == 0xAF)) n = 3;
    else if (c == 0xE3 && i + 2 < s.size() && (unsigned char)s[i + 1] == 0x80 && (unsigned char)s[i + 2] == 0x80) n = 3;
    else if (c == 0xEF && i + 2 < s.size() && (unsigned char)s[i + 1] == 0xBB && (unsigned char)s[i + 2] == 0xBF) n = 3;
    if (n) { if (!sp) o += ' '; sp = true; i += n; }
    else { o += (char)c; sp = false; i++; }
  }
  return o;
}
std::string trimmed(const std::string& s) { std::string t = squash(s); size_t a = t.find_first_not_of(' '), b = t.find_last_not_of(' '); return a == std::string::npos ? "" : t.substr(a, b - a + 1); }

TEST("analyzer: provenance: source bytes [offset, offset + length) are the statement as written (boilerplate removed before it, whitespace runs)") {
  const std::string spaced = "Skip to content\r\n\tAlpha   Service depends on\tBeta Service.  Gamma  Job uses Alpha Service.\r\nCafé — Ledger DB is   slow.";
  Docs all = corpus();
  all.push_back({spaced, "spaced"});
  for (auto& d : all) {
    const std::string& text = d.first;
    const std::string& ref = d.second;
    J o = an(text, ref);
    // Prose (and a diff's lines): the span is the statement. Structured sources: the span is the value the statement reads
    // (a cell, a JSON value, a log message), quoted in the reading unless it is a flag, or a JSON string with escapes.
    J items = cat({&at(o, "claims"), &at(o, "decisions"), &at(o, "caveats"), &at(o, "relationships"), &at(o, "questions"), &at(o, "removed")});
    for (auto& c : items.a) {
      // (A diff's configuration line is structured: its span is the value. Its prose lines are prose.)
      const bool structured = S(o, "source.format") != "text" && (S(o, "source.format") != "diff" || has(c, "origin.key"));
      size_t off = (size_t)D(c, "provenance.offset"), len = (size_t)D(c, "provenance.length");
      std::string span = off <= text.size() ? text.substr(off, len) : "";
      std::string t = has(c, "claim") ? S(c, "claim") : S(c, "question");
      OK(!span.empty(), ref + ": span not empty");
      OK(trimmed(span) == squash(span) && (span.empty() || squash(span).front() != ' '), ref + ": span has no outer whitespace");
      if (t.empty()) continue;
      if (!structured) EQS(squash(span), t, ref + ": " + t);
      else if (!contains(span, "\\")) {
        std::string cur;
        auto piece = [&](std::string v) {
          v = trimmed(v);
          if (!v.empty() && v.front() == '"') v = v.substr(1);
          if (!v.empty() && v.back() == '"') v.pop_back();
          if (v.empty()) return;
          std::string lo = v;
          for (auto& ch : lo) ch = (char)tolower((unsigned char)ch);
          bool flag = lo == "true" || lo == "false" || lo == "yes" || lo == "no";
          OK(contains(t, squash(v)) || flag, ref + ": " + quote(v) + " in " + t);
        };
        for (char ch : span) { if (ch == ',' || ch == ';' || ch == '|' || ch == '\t') { piece(cur); cur.clear(); } else cur += ch; }
        piece(cur);
      }
    }
  }
  J s = an(spaced, "spaced");
  EQ(map(at(s, "claims"), [](const J& c) { return arr({at(c, "claim"), at(c, "provenance.line")}); }),
     "[['Alpha Service depends on Beta Service.', 2], ['Gamma Job uses Alpha Service.', 2], ['Café — Ledger DB is slow.', 3]]");
}

// A canonical id: letters and digits (any script), in dot-joined runs, joined by dashes.
bool canonical_id(const std::string& id) {
  if (id.empty()) return false;
  char prev = '-';
  for (size_t i = 0; i < id.size(); i++) {
    unsigned char c = id[i];
    bool sep = c == '.' || c == '-';
    if (sep && (prev == '.' || prev == '-')) return false;
    if (!sep && c < 0x80 && !isalnum(c)) return false;
    if (c >= 0x80) {  // a letter or digit beyond ASCII: reject the typographic punctuation the analyzer strips
      static const char* punct[] = {"’", "‘", "“", "”", "—", "–", "…", "\xC2\xA0"};
      for (auto p : punct) if (id.compare(i, strlen(p), p) == 0) return false;
    }
    prev = (char)c;
  }
  return prev != '.' && prev != '-';
}

TEST("analyzer: canonical ids drop possessives, quotes, dashes and the dots of initials; tags name every entity_id") {
  J r = an(text_of(corpus(), "typography"), "typography");
  J idl = ids(at(r, "entities"));
  for (auto id : {"austen", "emma", "mr-darcy", "ph.d", "frösön-lab", "microsoft", "system-centre", "amazon.com", "checkout-service", "auth-api", "ledger-database", "search-index"})
    OK(includes(idl, id), std::string(id) + " in " + js(idl));
  for (auto& id : idl.a) OK(canonical_id(id.s), id.s);
  for (auto bad : {"for", "in", "i’ll", "ill", "i", "readers", "us", "u.s"}) OK(!includes(idl, bad), js(idl));  // "U.S." is a region
  EQ(at(find(at(r, "claims"), [](const J& c) { return starts(S(c, "claim"), "For more"); }), "scope"), "{ region: 'US' }");
  std::vector<std::string> first;
  for (size_t i = 0; i < 3 && i < at(r, "claims").a.size(); i++) {
    std::string c = S(at(r, "claims").a[i], "claim");
    size_t a = c.find(' '), b = a == std::string::npos ? a : c.find(' ', a + 1);
    first.push_back(c.substr(0, b));
  }
  EQJ(jstrs(first), L("['Readers of', 'For more,', 'I’ll ask']"));  // no split after U.S., Mr. or Ph.D.
  const J& many = find(at(r, "claims"), [](const J& c) { return starts(S(c, "claim"), "In 2020"); });
  J four = at(many, "entity_ids");
  four.a.resize(std::min<size_t>(4, four.a.size()));
  EQ(four, "['checkout-service', 'auth-api', 'ledger-database', 'search-index']");
  for (auto& c : statements(r).a) {
    EQN(at(c, "tags").a.size(), at(c, "entity_ids").a.size());
    for (size_t i = 0; i < at(c, "tags").a.size() && i < at(c, "entity_ids").a.size(); i++) {
      const std::string& id = at(c, "entity_ids").a[i].s;
      EQS(S(find(at(r, "entities"), [&](const J& e) { return S(e, "id") == id; }), "name"), at(c, "tags").a[i].s);
    }
  }
}
TEST("analyzer: records say which schema they follow") { EQS(S(an("Billing App depends on Ledger DB."), "source.schema_version"), "3"); }

const J& a5() { static J r = an(text_of(corpus(), "a5"), "a5"); return r; }
const J& st(const std::string& claim) { static J m = by_claim(a5()); for (auto& x : m.o) if (x.first == claim) return x.second; static J none; return none; }
std::string decade() { for (auto& x : by_claim(a5()).o) if (starts(x.first, "In the 1970s")) return x.first; return ""; }

TEST("analyzer: polarity: not, never and no_longer deny; a comparator's negation is its bound") {
  auto pol = [](const char* c) { return arr({at(st(c), "polarity"), at(st(c), "negation")}); };
  EQ(pol("Checkout Service does not use Redis."), "['negative', 'not']");
  EQ(pol("Legacy API no longer depends on Ledger DB."), "['negative', 'no_longer']");
  EQ(pol("Billing App never calls Fraud Check."), "['negative', 'never']");
  EQ(pol("Do not cache past 15 minutes."), "['negative', 'not']");
  EQ(pol("Latency of Checkout Service must not exceed 300 ms."), "['positive', undefined]");
  EQ(pol("Retention is no more than 30 days."), "['positive', undefined]");
  J rel; rel.t = 'o';
  for (auto& x : at(a5(), "relationships").a) rel.o.push_back({edge_id(x), has(x, "negation") && !S(x, "negation").empty() ? at(x, "negation") : at(x, "polarity")});
  EQ(rel, "{ 'checkout-service|uses|redis': 'not', 'legacy-api|depends_on|ledger-database': 'no_longer',"
          " 'billing-app|calls|fraud-check': 'never', 'payments-team|owns|ledger-database': 'not' }");  // "isn't owned by": passive, reversed
}
TEST("analyzer: quantities: value, unit, base unit, comparator, approximation, change and the attribute measured") {
  auto q = [](const std::string& c) {
    return map(at(st(c), "quantities"), [](const J& x) {
      return arr({at(x, "text"), at(x, "value"), at(x, "unit"), at(x, "comparator"), at(x, "base_value"), at(x, "base_unit"),
                  str(S(x, "about")), boolean(at(x, "approx").d != 0), boolean(at(x, "delta").d != 0)});
    });
  };
  EQ(q("Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service."), "[['10-minute', 10, 'min', '=', 600, 's', 'ttl', false, false]]");
  EQ(q("Caching should cut latency by ~60%."), "[['60%', 60, '%', '=', 60, '%', 'latency', true, true]]");
  EQ(q("Do not cache past 15 minutes."), "[['15 minutes', 15, 'min', '>', 900, 's', 'ttl', false, false]]");
  EQ(q("Latency of Checkout Service must not exceed 300 ms."), "[['300 ms', 300, 'ms', '<=', 0.3, 's', 'latency', false, false]]");
  EQ(q("Uptime must be at least 99.9% on iOS and Android clients."), "[['99.9%', 99.9, '%', '>=', 99.9, '%', 'availability', false, false]]");
  EQ(q("Researchers noted 3 GB, 2 hours, $40 and 1,200 requests."), "[['3 GB', 3, 'GB', '=', 3e9, 'B', '', false, false],"
     " ['2 hours', 2, 'h', '=', 7200, 's', '', false, false], ['$40', 40, 'USD', '=', 40, 'USD', '', false, false], ['1,200 requests', 1200, 'requests', '=', 1200, 'requests', '', false, false]]");
  EQ(q("Retention is no more than 30 days."), "[['30 days', 30, 'd', '<=', 2592000, 's', 'retention', false, false]]");
  EQ(q("Errors stay below 2 percent."), "[['2 percent', 2, '%', '<', 2, '%', 'error_rate', false, false]]");
  EQ(map(q(decade()), [](const J& x) { return x.a[0]; }), "['20 KB']");  // not the decade, not the age
}
TEST("analyzer: actors: owner, flagged_by with team, approver, key lines, the record's author on decisions and proposals") {
  auto a = [](const char* c) { return map(at(st(c), "actors"), [](const J& x) { return arr({at(x, "name"), at(x, "id"), at(x, "role"), str(S(x, "team"))}); }); };
  EQ(a("Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service."), "[['Marcus', 'marcus', 'owner', ''], ['Ana Ray', 'ana-ray', 'author', '']]");
  EQ(a("Security (Priya) flagged a PCI-DSS rule."), "[['Priya', 'priya', 'flagged_by', 'Security']]");
  EQ(a("The proposal was approved by Priya."), "[['Priya', 'priya', 'approver', ''], ['Ana Ray', 'ana-ray', 'author', '']]");
  EQ(a("Owner: Dana Lee."), "[['Dana Lee', 'dana-lee', 'owner', '']]");
  EQ(a("Researchers noted 3 GB, 2 hours, $40 and 1,200 requests."), "[]");  // a plural opening the sentence names no one
  EQ(a("Colleagues at Johns Hopkins University reported it."), "[]");  // nor does a name after a preposition
  EQ(at(st("Security (Priya) flagged a PCI-DSS rule."), "entity_ids"), "['security', 'priya', 'pci-dss']");
}
TEST("analyzer: standards, and person, team, standard and organization entities") {
  EQ(at(st(decade()), "standards"), "['GDPR', 'HIPAA', 'SOC 2', 'ISO 27001', 'SLA']");
  EQ(at(st("Security (Priya) flagged a PCI-DSS rule."), "standards"), "['PCI DSS']");
  auto type = [](const std::string& id) { return S(find(at(a5(), "entities"), [&](const J& e) { return S(e, "id") == id; }), "type"); };
  std::pair<const char*, const char*> want[] = {{"marcus", "person"}, {"priya", "person"}, {"dana-lee", "person"}, {"security", "team"}, {"pci-dss", "standard"},
    {"gdpr", "standard"}, {"hipaa", "standard"}, {"sla", "standard"}, {"johns-hopkins-university", "organization"}, {"payments-team", "team"}};
  for (auto& w : want) EQS(type(w.first), w.second, w.first);
  J idl = ids(at(a5(), "entities"));
  OK(!includes(idl, "researchers") && !includes(idl, "please") && !includes(idl, "do") && !includes(idl, "release"), js(idl));
  EQN(at(an("We will roll out the v2 release in Q3."), "entities").a.size(), 0);
}
TEST("analyzer: units and measured attributes in capitals are not entities; team words and honorifics type a name; dotted region codes are regions") {
  J a6 = an(text_of(corpus(), "a6"), "a6");
  EQ(map(at(a6, "entities"), [](const J& e) { return arr({at(e, "id"), at(e, "type")}); }),
     "[['batch-job', 'job'], ['checkout-service', 'service'], ['dr-lee', 'person'], ['fraud-check', 'unknown'],"
     " ['ledger-database', 'datastore'], ['squad-nine', 'team'], ['team-beta', 'team']]");  // no TTL, TB, GB, MTTR or CPU
  J s6 = by_claim(a6);
  auto c = [&](const std::string& k) -> const J& { for (auto& m : s6.o) if (m.first == k) return m.second; static J none; return none; };
  EQ(at(c("We will set the cache TTL to 30 minutes for Checkout Service."), "entity_ids"), "['checkout-service']");
  EQ(map(at(c("We will set the cache TTL to 30 minutes for Checkout Service."), "quantities"), [](const J& q) { return arr({at(q, "base_value"), at(q, "about")}); }), "[[1800, 'ttl']]");
  EQ(at(c("Errors rose in the U.K. and E.U. markets."), "scope"), "{ region: 'UK, EU' }");
  EQ(at(c("Team Beta owns Checkout Service."), "entity_ids"), "['team-beta', 'checkout-service']");
  OK(!has(an("The e.g. case stays as written."), "claims.0.scope.region"));  // dotted lower-case words are not codes
}
TEST("analyzer: a ref with tabs, newlines, quotes and control characters comes back as given; apostrophes join a name; a region named twice is one") {
  const std::string ref = "notes\tv2\n\r\"draft\" \\ é \x01";
  EQS(S(an("Latency of Checkout Service is 20 ms.", ref), "source.ref"), ref);
  J ob = an("Sean O'Brien approved the Billing API budget.");
  EQ(map(at(ob, "entities"), [](const J& e) { return arr({at(e, "id"), at(e, "name"), at(e, "type")}); }),
     "[['billing-api', 'Billing API', 'api'], ['sean-obrien', \"Sean O'Brien\", 'person']]");
  EQ(at(ob, "claims.0.actors"), "[{ name: \"Sean O'Brien\", id: 'sean-obrien', role: 'approver' }]");
  EQ(at(an("Errors rose in EU and EU markets in EU."), "claims.0.scope"), "{ region: 'EU' }");
  EQ(at(an("Errors rose in the EU and the U.S. and in the US."), "claims.0.scope"), "{ region: 'EU, US' }");  // U.S. is US
}

// The page runs the wasm build and CI the native one too: both must extract exactly the same records. The pinned fingerprint
// above holds both to the corpus; this digest covers the FineWeb-Edu documents when they are present (tests/data/fineweb-edu,
// fetched by the Docker build), and the runner compares the line it prints across builds.
TEST("analyzer: digest of the FineWeb-Edu records (compared across native and wasm)") {
  std::vector<std::pair<std::string, std::string>> docs = read_fineweb();
  std::string all;
  for (auto& d : docs) all += analyze_impl(d.first, d.second) + "\n";
  printf("# fineweb digest: %zu documents %s\n", docs.size(), sha256(all).substr(0, 16).c_str());
}

}  // namespace analyzer_test
