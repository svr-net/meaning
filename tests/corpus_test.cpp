// Reasoning over a real corpus: a small versioned engineering knowledge base (dependencies, a measurement, a caveat, a rule,
// scoped and updated figures, an owner change, a cycle) plus every FineWeb-Edu document (tests/docs.hpp). One script of ops is
// run on the reasoner; the answers must hold the invariants each op promises. The suite prints a digest of every answer, which
// the native and wasm builds must agree on (tests/driver compares them). Included by tests/run.cpp.
#include "docs.hpp"
#include <map>
#include <regex>
#include <set>

namespace corpus_test {
using namespace check;
typedef std::vector<std::string> Q;

const char* ENG[][4] = {
  {"arch", "c1", "1736500000", "Date: 2025-01-10\nCheckout Service depends on Payment Gateway. Payment Gateway depends on Ledger DB. Reporting Job depends on Ledger DB. "
                               "Latency of Checkout Service is 200 ms. Retention Policy constrains Ledger DB. Metrics Pipeline measures Checkout Service."},
  {"ops", "c2", "1739200000", "Date: 2025-02-10\nLatency of Checkout Service is 450 ms. However, the Metrics Pipeline baseline is skewed. Ledger DB blocks Archive Job. "
                              "Error rate of Payment Gateway is 2% in EU. Error rate of Payment Gateway is 5% in US."},
  {"plan", "c3", "1740800000", "Date: 2025-03-01\nPayment Gateway supersedes Legacy Billing. We will migrate Ledger DB in Q3. Checkout Service must not exceed 300 ms. Team Alpha owns Checkout Service."},
  {"arch", "c4", "1743500000", "Date: 2025-04-01\nCheckout Service depends on Payment Gateway. Payment Gateway reportedly depends on Ledger DB. Ledger DB depends on Checkout Service. "
                               "Latency of Checkout Service is now 250 ms. Metrics Pipeline measures Checkout Service."},
  {"org", "c5", "1746100000", "Date: 2025-05-01\nTeam Beta owns Checkout Service."},
  {"deps", "c6", "1748800000", "Date: 2025-06-01\nLedger DB no longer blocks Archive Job. Archive Job depends on Payment Gateway. Do not cache past 15 minutes. "
                               "Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service. Security (Priya) flagged a PCI-DSS rule. Availability of Ledger DB is 99.9%."},
  {"review", "c7", "1749600000", "Date: 2025-06-10\nArchive Job does not depend on Payment Gateway. We will set the cache TTL to 30 minutes for Checkout Service. "
                                 "Checkout Service does not use Redis on iOS clients. The proposal was approved by Priya. Availability of Ledger DB is 99.5%."},
  {"sre", "c8", "1749900000", "Date: 2025-06-15\nAvailability of Ledger DB is now 99.95%."},
};

std::vector<J> run(const std::vector<Q>& steps) {
  reason_impl("reset", "");
  std::vector<J> out;
  for (auto& s : steps) out.push_back(parse(reason_impl(s[0], join(Q(s.begin() + 1, s.end()), "\t"))));
  return out;
}
std::vector<Q> plus(std::vector<Q> a, const std::vector<Q>& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
std::string key(const Q& q) { return join(q, "\x1f"); }
bool truthy(const J& j) { switch (j.t) { case 'n': return false; case 'b': case 'd': return j.d != 0 && j.d == j.d; case 's': return !j.s.empty(); default: return true; } }
bool member(const J& j, const std::string& k) { for (auto& m : j.o) if (m.first == k) return true; return false; }
bool re(const std::string& s, const char* pat) { return std::regex_search(s, std::regex(pat, std::regex::ECMAScript)); }
std::vector<std::string> ids(const J& a, const char* f = "id") { std::vector<std::string> v; for (auto& x : a.a) v.push_back(S(x, f)); return v; }
std::vector<std::string> first(std::vector<std::string> v, size_t n) { if (v.size() > n) v.resize(n); return v; }
std::vector<std::string> sorted(std::vector<std::string> v) { std::sort(v.begin(), v.end()); return v; }
std::string edge3(const J& e) { return S(e, "subject") + " " + S(e, "predicate") + " " + S(e, "object"); }
bool in(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }
std::string entity_q(const std::string& e) { return "{\"entity\":" + quote(e) + "}"; }

struct Corpus {
  std::vector<Q> ingests, queries;
  std::vector<J> out;
  std::vector<std::string> entities, commits;
  J current;
  std::map<std::string, size_t> index;
  // The answer to the first query that is exactly op and args.
  const J& at(Q q) const { static const J none; auto it = index.find(key(q)); if (it == index.end()) { printf("  (no such query: %s)\n", key(q).c_str()); return none; } return out[it->second]; }
};
const Corpus& C() {
  static const Corpus c = [] {
    Corpus c;
    for (auto& d : ENG) c.ingests.push_back({"ingest", d[0], d[1], d[2], d[3]});
    for (size_t i = 0; i < docs::A(); i++) c.ingests.push_back({"ingest", docs::all()[i].first, "f" + std::to_string(i), std::to_string(1750000000 + i), docs::all()[i].second});
    for (auto& q : c.ingests) c.commits.push_back(q[2]);
    auto base = run(plus(c.ingests, {{"stats"}, {"query", "", "", "", "", "", "", ""}}));
    for (auto& e : at(base[base.size() - 2], "entities").a) c.entities.push_back(e.s);
    c.current = at(base.back(), "facts");
    std::vector<Q>& q = c.queries;
    q = {{"stats"}, {"conflicts"}, {"supersessions"}, {"supersessions", "30", "2025-06-01"}, {"history", "arch"},
         {"diff", "", "c1"}, {"diff", "c1", "c4"}, {"diff", "c3", "now"}, {"diff", "", "now"}, {"diff", "c2", "c2"}};
    for (auto& e : c.entities) { q.push_back({"impact", e, "5"}); q.push_back({"impact.report", e, "5"}); q.push_back({"entity", e}); }
    q.push_back({"impact.report", "Ledger DB", "5", "depends_on"}); q.push_back({"impact.report", "Ledger DB", "5", "", "", "0.7"});
    q.push_back({"traverse", "Checkout Service", "", "both", "4"});
    for (auto& f : c.current.a) q.push_back({"qualify", S(f, "id")});
    for (auto& f : c.current.a) q.push_back({"explain", S(f, "id")});
    for (const char* s : {"{}", "{\"has_conflict\":true}", "{\"min_effective_confidence\":0.6}", "{\"qualified\":true,\"kind\":\"claim\"}", "{\"added_between\":[\"c1\",\"c4\"]}",
                          "{\"as_of\":\"c3\"}", "{\"superseded\":true}", "{\"superseded\":false}", "{\"reachable_from\":{\"entity\":\"Checkout Service\",\"max_hops\":3,\"direction\":\"both\"}}"})
      q.push_back({"select", s});
    for (auto& e : c.entities) q.push_back({"select", entity_q(e)});
    for (auto& e : c.entities) q.push_back({"query", e, "", "", "", "", "", ""});
    q.push_back({"audit"}); q.push_back({"audit", "2026-12-01", "0.6", "200"}); q.push_back({"conflicts"});
    q.push_back({"conflicts.history"});
    for (auto& e : c.entities) q.push_back({"conflicts.history", e});
    q.push_back({"rule_violations"});
    for (auto& e : c.entities) q.push_back({"rule_violations", e});
    for (auto& e : c.entities) q.push_back({"impact.invalidate", e});
    size_t n = 0;
    for (auto& f : c.current.a) if (S(f, "kind") != "caveat" && n++ < 60) q.push_back({"impact.invalidate", S(f, "id"), "relation"});
    for (const char* s : {"{\"polarity\":\"negative\"}", "{\"violates_rule\":true}", "{\"conflict_status\":\"open\"}", "{\"conflict_status\":\"resolved\"}", "{\"conflict_status\":\"context_difference\"}",
                          "{\"actor_role\":\"owner\"}", "{\"actor\":\"Priya\"}", "{\"standard\":\"PCI DSS\"}", "{\"grounded\":false}", "{\"scope\":{\"client\":\"ios\"}}", "{\"outdated\":true}",
                          "{\"stale_dependency\":true}", "{\"effective_confidence_below\":0.5}", "{\"expired\":true,\"date\":\"2026-12-01\"}", "{\"aging\":true,\"date\":\"2026-12-01\",\"stale_after_days\":200}"})
      q.push_back({"select", s});
    for (const char* s : {"what depends on Ledger DB?", "what conflicts?", "what is stale?", "what changed in arch?", "how confident is the latency of Checkout Service?",
                          "Which statements violate a rule?", "Who owns Checkout Service?", "Who approved the proposal?", "What conflicts exist about Payment Gateway?"})
      q.push_back({"ask", s});
    auto all = run(plus(c.ingests, q));
    c.out.assign(all.begin() + (long)c.ingests.size(), all.end());
    for (size_t i = 0; i < q.size(); i++) c.index.insert({key(q[i]), i});
    return c;
  }();
  return c;
}
const J& at(Q q) { return C().at(std::move(q)); }
using check::at;

TEST("corpus: every op answers; the digest of the answers is the same in every build") {
  const Corpus& c = C();
  EQN(c.out.size(), c.queries.size());
  std::string all;
  for (size_t i = 0; i < c.out.size(); i++) { OK(c.out[i].t != 'n', key(c.queries[i])); all += js(c.out[i]) + "\n"; }
  printf("# corpus digest: %zu ops over %zu sources, %zu entities, %zu statements: %s\n", c.queries.size(), c.ingests.size(), c.entities.size(), c.current.a.size(), sha256(all).substr(0, 16).c_str());
}
TEST("corpus: conflicts are typed: scope-conditional, overlap, direct, modality; only open ones are contradictions, a later update resolves one") {
  const J& cs = at({"conflicts"});
  for (auto& c : cs.a) {
    const std::string type = S(c, "type"), st = S(c, "status");
    OK(in({"direct", "scope_overlap", "scope_conditional", "modality", "asserted"}, type), type);
    OK(in({"open", "resolved", "context_difference"}, st), st);
    EQN(st == "resolved", truthy(at(c, "resolved_by")), js(c));
    EQN(st == "context_difference", type == "scope_conditional" || type == "modality", js(c));
    EQN(truthy(at(c, "unresolved")), st == "open", js(c));
    if (truthy(at(c, "resolved_by"))) OK(in({"update", "retraction"}, S(c, "resolved_by.kind")));
    if (type == "scope_conditional") OK(some(at(c, "scope_diff"), [](const J& d) { return truthy(at(d, "a")) && truthy(at(d, "b")) && js(at(d, "a")) != js(at(d, "b")); }));
    if (truthy(at(c, "b"))) OK(S(c, "a.source_ref") != S(c, "b.source_ref"));
  }
  OK(!some(cs, [](const J& c) { return starts(S(c, "a.text"), "Error rate of Payment Gateway"); }), "EU vs US figures of one source are not a conflict");
  OK(!some(cs, [](const J& c) { return truthy(at(c, "unresolved")) && includes(at(c, "entities"), "Checkout Service") && re(S(c, "a.text"), "Latency"); }), "the latency update overrides, it does not conflict");
}
TEST("corpus: supersession: explicit, update (with delta and superseding commit), retraction and owner change are hard; aging is soft") {
  const J& s = at({"supersessions"});
  std::vector<std::string> kinds;
  for (auto& h : at(s, "hard").a) {
    OK(in({"explicit", "update", "retraction", "owner_change"}, S(h, "kind")));
    OK(in(C().commits, S(h, "superseding_commit")), S(h, "superseding_commit"));
    kinds.push_back(S(h, "kind"));
  }
  for (const char* k : {"explicit", "update", "retraction", "owner_change"}) OK(in(kinds, k), std::string(k) + " in " + join(kinds, ","));
  EQ(at(find(at(s, "hard"), [](const J& h) { return S(h, "kind") == "retraction"; }), "delta"), "{reason: 'polarity', from: 'positive', to: 'negative'}");
  const J& upd = find(at(s, "hard"), [](const J& h) { return S(h, "kind") == "update" && includes(at(h, "entities"), "Checkout Service"); });
  EQ(arr({at(upd, "delta.from"), at(upd, "delta.to"), at(upd, "superseding_commit")}), "['450', '250', 'c4']");
  EQ(at(find(at(s, "hard"), [](const J& h) { return S(h, "kind") == "owner_change"; }), "delta"), "{reason: 'owner', from: 'Team Alpha', to: 'Team Beta'}");
  const J& s30 = at({"supersessions", "30", "2025-06-01"});
  EQS(S(s30, "as_of"), "2025-06-01"); EQN(D(s30, "stale_after_days"), 30);
  for (auto& x : at(s30, "soft").a) { EQS(S(x, "kind"), "aging"); OK(D(x, "age_days") > 30); }
  OK(at(s30, "soft").a.size() >= at(s, "soft").a.size());
}
TEST("corpus: guardrails: effective confidence is base times every factor, never above base; inherited reasons name their path") {
  int inherited = 0;
  for (auto& f : C().current.a) {
    const J& q = at({"qualify", S(f, "id")});
    const std::string t = S(f, "text");
    OK(D(q, "effective_confidence") <= D(q, "base_confidence") + 1e-9, t);
    double product = D(q, "base_confidence");
    for (auto& r : at(q, "reasons").a) product *= D(r, "factor");
    OK(std::fabs(product - D(q, "effective_confidence")) < 0.002, t + ": " + check::num(product) + " vs " + check::num(D(q, "effective_confidence")));
    EQN(truthy(at(q, "qualified")), at(q, "reasons").a.size() > 0, t);
    // At most three inherited guardrails count; any omitted ones are no stronger than the weakest that counts.
    const size_t inh = filter(at(q, "reasons"), [](const J& r) { return truthy(at(r, "inherited")); }).a.size();
    const J& om = at(q, "inherited_omitted");
    OK(inh <= 3 && om.t == 'd' && om.d == std::floor(om.d) && om.d >= 0, t);
    if (truthy(om)) EQN(inh, 3, t);
    for (auto& r : at(q, "reasons").a) {
      OK(D(r, "factor") > 0 && D(r, "factor") <= 1);
      if (truthy(at(r, "inherited"))) { inherited++; OK(D(r, "hops") >= 1 && at(r, "via").a.size() >= 1 && truthy(at(r, "applies_to"))); }
    }
  }
  OK(inherited > 0, "some guardrail is inherited along an edge");
  const J& latency = find(C().current, [](const J& f) { return S(f, "text") == "Latency of Checkout Service is now 250 ms."; });
  std::vector<std::string> types;
  for (auto& r : at(at({"qualify", S(latency, "id")}), "reasons").a) types.push_back(S(r, "type") + (truthy(at(r, "inherited")) ? "<-" + S(r, "entity") : ""));
  OK(in(types, "caveat<-Metrics Pipeline"), join(types, ","));
  OK(std::any_of(types.begin(), types.end(), [](const std::string& x) { return starts(x, "rule"); }), join(types, ","));
}
TEST("corpus: impact reports: blast radius, depth counts, critical path, weakest hops and cycles agree with the walk") {
  auto close = [](double a, double b) { return std::fabs(a - b) < 1e-3; };
  int cycles = 0;
  for (auto& e : C().entities) {
    const J &walk = at({"impact", e, "5"}), &rep = at({"impact.report", e, "5"});
    EQN(D(rep, "reached"), walk.a.size(), e); EQN(at(rep, "nodes").a.size(), walk.a.size(), e);
    EQJ(map(at(rep, "nodes"), [](const J& x) { return at(x, "entity"); }), map(walk, [](const J& x) { return at(x, "entity"); }), e);
    double n = 0, radius = 0, deepest = 0;
    for (auto& d : at(rep, "by_depth").a) n += D(d, "count");
    EQN(n, D(rep, "reached"), e);
    for (auto& x : walk.a) { radius += D(x, "strength"); deepest = std::max(deepest, D(x, "depth")); }
    OK(close(D(rep, "blast_radius"), radius), e);
    for (size_t i = 0; i < walk.a.size(); i++) {
      const J& x = walk.a[i];
      double product = 1, weakest = 1e9;
      for (auto& h : at(x, "path").a) { product *= D(h, "weight"); weakest = std::min(weakest, D(h, "weight")); }
      OK(D(x, "strength") > 0 && D(x, "strength") <= 1 && close(D(x, "strength"), product), e + " -> " + S(x, "entity"));
      const J& node = at(rep, "nodes").a.size() > i ? at(rep, "nodes").a[i] : J();
      EQN(D(node, "weakest_hop.weight"), weakest, e);
      EQJ(map(at(node, "constraints"), [](const J& h) { return at(h, "predicate"); }),
          map(filter(at(x, "path"), [](const J& h) { return S(h, "predicate") == "constrains" || S(h, "predicate") == "blocks"; }), [](const J& h) { return at(h, "predicate"); }), e);
    }
    if (walk.a.size()) EQN(D(rep, "critical_path.depth"), deepest, e); else OK(at(rep, "critical_path").t == 'n', e);
    for (auto& c : at(rep, "cycles").a) { cycles++; OK(c.a.size() >= 3 && js(c.a.front()) == js(c.a.back()), js(c)); }
  }
  OK(cycles > 0, "the Ledger DB / Checkout Service cycle is found");
  OK(D(find(at(at({"impact.report", "Ledger DB", "5"}), "nodes"), [](const J& x) { return S(x, "entity") == "Payment Gateway"; }), "strength") < 1, "the hedged dependency weakens the path");
  OK(every(at(at({"impact.report", "Ledger DB", "5", "", "", "0.7"}), "nodes"), [](const J& x) { return D(x, "strength") >= 0.7; }));
  OK(every(at(at({"impact.report", "Ledger DB", "5", "depends_on"}), "nodes"), [](const J& x) { return at(x, "constraints").a.empty(); }));
}
TEST("corpus: proofs: conclusion is the answer, confidence the weakest scored step, every support record exists") {
  std::set<std::string> known;
  auto rec = [](const J& x) { return S(x, "id") + "|" + S(x, "source_ref") + "|" + S(x, "commit"); };
  for (auto& f : C().current.a) known.insert(rec(f));
  for (auto& e : at(at({"select", "{}"}), "edges").a) known.insert(rec(e));
  std::function<void(const J&)> walk = [&](const J& s) {
    for (auto& e : at(s, "support").a) if (truthy(at(e, "id"))) OK(known.count(rec(e)), js(e));
    for (auto& x : at(s, "steps").a) walk(x);
  };
  auto proof = [&](const J& p, const J* answer) {
    if (answer) EQJ(at(p, "conclusion"), *answer);
    double low = 1e9;
    for (auto& s : at(p, "steps").a) if (at(s, "confidence").t != 'n') low = std::min(low, D(s, "confidence"));
    if (at(p, "confidence").t != 'n') EQN(D(p, "confidence"), low);
    for (auto& s : at(p, "steps").a) walk(s);
    for (auto& c : at(p, "conflicts").a) OK(at(c, "unresolved").t == 'b' && D(c, "unresolved"));
  };
  for (size_t i = 0; i < C().queries.size(); i++)
    if (C().queries[i][0] == "ask") { const J& r = C().out[i]; proof(at(r, "proof"), member(r, "answer") ? &at(r, "answer") : nullptr); }
  for (auto& f : C().current.a) {
    const J &x = at({"explain", S(f, "id")}), &qf = at({"qualify", S(f, "id")});
    EQN(D(x, "effective_confidence"), D(qf, "effective_confidence")); EQN(D(x, "proof.confidence"), D(qf, "effective_confidence"));
    EQN(at(x, "proof.penalties").a.size(), at(qf, "reasons").a.size());
    proof(at(x, "proof"), nullptr);
  }
}
TEST("corpus: select agrees with query, qualify and conflicts; audit counts what the other ops report") {
  const J& cur = C().current;
  const J& all = at({"select", "{}"});
  EQN(D(all, "count.facts"), cur.a.size()); EQJ(jstrs(ids(at(all, "facts"))), jstrs(first(ids(cur), 200)));
  for (auto& e : C().entities) {
    const J &sel = at({"select", entity_q(e)}), &qe = at({"query", e, "", "", "", "", "", ""});
    EQJ(jstrs(ids(at(sel, "facts"))), jstrs(first(ids(at(qe, "facts")), 200)), e);
    EQJ(jstrs(ids(at(sel, "edges"))), jstrs(first(ids(at(qe, "edges")), 200)), e);
  }
  std::map<std::string, const J*> eff;
  for (auto& f : cur.a) eff[S(f, "id")] = &at({"qualify", S(f, "id")});
  auto ids_where = [&](std::function<bool(const J&)> p) { std::vector<std::string> v; for (auto& f : cur.a) if (p(f)) v.push_back(S(f, "id")); return v; };
  EQJ(jstrs(ids(at(at({"select", "{\"min_effective_confidence\":0.6}"}), "facts"))), jstrs(first(ids_where([&](const J& f) { return D(*eff[S(f, "id")], "effective_confidence") >= 0.6; }), 200)));
  EQJ(jstrs(ids(at(at({"select", "{\"qualified\":true,\"kind\":\"claim\"}"}), "facts"))),
      jstrs(first(ids_where([&](const J& f) { return S(f, "kind") == "claim" && truthy(at(*eff[S(f, "id")], "qualified")); }), 200)));
  std::set<std::string> sides;
  for (auto& c : at({"conflicts"}).a) if (truthy(at(c, "unresolved")) && truthy(at(c, "b"))) { sides.insert(S(c, "a.id")); sides.insert(S(c, "b.id")); }
  EQJ(jstrs(ids(at(at({"select", "{\"has_conflict\":true}"}), "facts"))), jstrs(ids_where([&](const J& f) { return sides.count(S(f, "id")) > 0; })));
  OK(every(at(at({"select", "{\"added_between\":[\"c1\",\"c4\"]}"}), "facts"), [](const J& f) { return in({"arch", "ops", "plan"}, S(f, "source_ref")); }));
  OK(every(at(at({"select", "{\"as_of\":\"c3\"}"}), "facts"), [](const J& f) { return in({"c1", "c2", "c3"}, S(f, "commit")); }));
  // Superseded: exactly the older side of each update and owner change that supersessions reports, and the rest are not.
  const J hard = filter(at(at({"supersessions"}), "hard"), [](const J& h) { return S(h, "kind") != "explicit"; });
  std::set<std::string> older;
  for (auto& h : hard.a) older.insert(S(h, "older.id"));
  const J &sup = at({"select", "{\"superseded\":true}"}), &rest = at({"select", "{\"superseded\":false}"});
  OK(D(sup, "count.facts") > 0);
  EQJ(jstrs(ids(at(sup, "facts"))), jstrs(first(ids_where([&](const J& f) { return older.count(S(f, "id")) > 0; }), 200)));
  EQN(D(sup, "count.facts") + D(rest, "count.facts"), cur.a.size());
  OK(every(at(rest, "facts"), [](const J& f) { return member(f, "superseded_by") && at(f, "superseded_by").t == 'n'; }));
  for (auto& f : at(sup, "facts").a)
    OK(some(hard, [&](const J& h) { return S(h, "kind") == S(f, "superseded_by.kind") && S(h, "older.id") == S(f, "id") && S(h, "newer.id") == S(f, "superseded_by.by.id"); }), S(f, "text"));
  const J& a = at({"audit"});
  EQN(D(a, "summary.statements"), cur.a.size());
  EQN(D(a, "summary.open_conflicts"), filter(at({"conflicts"}), [](const J& c) { return truthy(at(c, "unresolved")); }).a.size());
  EQN(D(a, "summary.low_confidence"), ids_where([&](const J& f) { return D(*eff[S(f, "id")], "effective_confidence") < 0.5; }).size());
  EQN(D(a, "summary.ungrounded"), ids_where([](const J& f) { return at(f, "entities").a.empty() && S(f, "kind") != "caveat"; }).size());
  for (auto& m : at(a, "summary").o) if (at(a, m.first).t == 'a') EQN(m.second.d, at(a, m.first).a.size(), m.first);
  EQN(truthy(at(a, "ok")), at(a, "open_conflicts").a.empty() && at(a, "stale_dependencies").a.empty() && at(a, "superseded_decisions").a.empty() && at(a, "expired").a.empty() &&
                               !some(at(a, "rule_violations"), [](const J& v) { return S(v, "certainty") == "definite"; }));
  const J& b = at({"audit", "2026-12-01", "0.6", "200"});
  EQS(S(b, "as_of"), "2026-12-01"); OK(D(b, "summary.aging") >= D(a, "summary.aging") && D(b, "summary.low_confidence") >= D(a, "summary.low_confidence"));
}
TEST("corpus: diffs: everything is added from nothing, a commit diffs to nothing with itself, changes name their sources") {
  const J& all = at({"diff", "", "now"});
  EQN(at(all, "added_claims").a.size(), C().current.a.size()); EQN(at(all, "removed_claims").a.size() + at(all, "modified_claims").a.size(), 0);
  const J& self = at({"diff", "c2", "c2"});
  for (const char* k : {"added_claims", "removed_claims", "modified_claims", "added_relations", "removed_relations", "new_conflicts", "resolved_conflicts"}) EQN(at(self, k).a.size(), 0, k);
  const J& d = at({"diff", "c1", "c4"});
  EQ(at(d, "sources_changed"), "['arch', 'ops', 'plan']");
  OK(some(at(d, "modified_relations"), [](const J& m) { return some(at(m, "changes"), [](const J& c) { return S(c, "field") == "weight" && same(at(c, "from"), number(1)) && same(at(c, "to"), number(0.6)); }); }),
     "Payment Gateway -> Ledger DB became hedged");
  OK(some(at(d, "modified_claims"), [](const J& m) { return some(at(m, "changes"), [](const J& c) { return S(c, "field") == "value" && same(at(c, "from"), str("200")) && same(at(c, "to"), str("250")); }); }));
  OK(some(at(d, "added_relations"), [](const J& r) { return S(r, "subject") == "Ledger DB" && S(r, "object") == "Checkout Service"; }));
  EQ(at(at({"diff", "", "c1"}), "sources_changed"), "['arch']");
  EQN(at({"history", "arch"}).a.size(), 2);
}
TEST("corpus: polarity: denied relations are never walked; a later \"no longer\" retracts; any other denial clashes and is tracked across commits") {
  const J &all = at({"select", "{}"}), &neg = at({"select", "{\"polarity\":\"negative\"}"});
  const J denied = filter(at(all, "edges"), [](const J& e) { return S(e, "polarity") == "negative"; }), retracted = filter(at(all, "edges"), [](const J& e) { return truthy(at(e, "retracted_by")); });
  OK(denied.a.size() >= 2 && retracted.a.size() >= 1, std::to_string(denied.a.size()) + " denied, " + std::to_string(retracted.a.size()) + " retracted");
  EQJ(jstrs(sorted(ids(at(neg, "edges")))), jstrs(sorted(ids(denied))));
  OK(at(neg, "facts").a.size() >= 2 && every(at(neg, "facts"), [](const J& f) { return S(f, "polarity") == "negative" && starts(S(f, "why.0"), "polarity negative"); }));
  for (auto& r : retracted.a)
    OK(some(denied, [&](const J& d) { return S(d, "id") == S(r, "retracted_by.by.id") && S(d, "source_ref") == S(r, "retracted_by.by.source_ref") && S(d, "negation") == "no_longer" && edge3(d) == edge3(r); }), js(r));
  // No walk crosses a denied or retracted relation: impact, impact reports and traversal hops are all positive, live edges.
  std::set<std::string> dead, live;
  for (const J* set : {&denied, &retracted}) for (auto& e : set->a) dead.insert(S(e, "subject") + "|" + S(e, "predicate") + "|" + S(e, "object") + "|" + S(e, "source_ref"));
  for (auto& e : at(all, "edges").a) if (S(e, "polarity") == "positive" && !truthy(at(e, "retracted_by"))) live.insert(S(e, "subject") + "|" + S(e, "predicate") + "|" + S(e, "object"));
  int hops = 0;
  for (auto& e : C().entities)
    for (auto& x : at({"impact", e, "5"}).a)
      for (auto& h : at(x, "path").a) {
        hops++;
        const bool rev = S(h, "direction") == "reverse";
        const std::string s = rev ? S(h, "to") : S(h, "from"), p = S(h, "predicate"), o = rev ? S(h, "from") : S(h, "to");
        OK(live.count(s + "|" + p + "|" + o) || live.count(o + "|" + p + "|" + s), e + ": hop " + S(h, "from") + " " + p + " " + S(h, "to") + " is not a live relation");
        OK(!dead.count(s + "|" + p + "|" + o + "|" + S(h, "evidence.source_ref")), e + ": walked a dead relation");
      }
  OK(hops > 0);
  OK(!some(at({"impact", "Ledger DB", "5"}), [](const J& x) { return some(at(x, "path"), [](const J& h) { return S(h, "predicate") == "blocks"; }); }), "Ledger DB no longer blocks Archive Job");
  OK(some(retracted, [](const J& r) { return edge3(r) == "Ledger DB blocks Archive Job" && S(r, "retracted_by.by.commit") == "c6"; }));
  // The clash is a conflict on the relation; the retraction is a supersession, not a conflict.
  const J& cs = at({"conflicts"});
  const J& clash = find(cs, [](const J& c) { return S(c, "basis") == "relation"; });
  OK(S(clash, "relation") == "Archive Job depends_on Payment Gateway" && S(clash, "status") == "open", js(clash));
  OK(!some(cs, [](const J& c) { return S(c, "relation") == "Ledger DB blocks Archive Job"; }));
  OK(some(at(at({"supersessions"}), "hard"), [](const J& h) { return S(h, "kind") == "retraction"; }), "retraction among hard supersessions");
}
TEST("corpus: conflict lifecycle agrees with the current scan: open and resolved now are open and resolved in history; past ones say how they closed") {
  const J &h = at({"conflicts.history"}), &cs = at({"conflicts"});
  auto k = [](const J& c) { std::vector<std::string> v = {S(c, "a.source_ref") + S(c, "a.id"), S(c, "b.source_ref") + S(c, "b.id")}; return join(sorted(v), "~"); };
  auto pairs = [&](const char* st) { std::set<std::string> s; for (auto& c : cs.a) if (truthy(at(c, "a")) && truthy(at(c, "b")) && S(c, "status") == st) s.insert(k(c)); return s; };
  auto hist = [&](const char* st) { std::set<std::string> s; for (auto& c : at(h, "conflicts").a) if (truthy(at(c, "current")) && S(c, "status") == st) s.insert(k(c)); return s; };
  for (const char* st : {"open", "resolved"}) OK(hist(st) == pairs(st), st);
  OK(pairs("open").size() > 0 && pairs("resolved").size() > 0, "the corpus has open and resolved conflicts");
  const J& sm = at(h, "summary");
  EQN(D(sm, "total"), at(h, "conflicts").a.size());
  EQN(D(sm, "open") + D(sm, "resolved") + D(sm, "closed") + D(sm, "context_differences"), D(sm, "total"));
  auto order = [](const std::string& c) { auto& v = C().commits; return (long)(std::find(v.begin(), v.end(), c) - v.begin()); };
  for (auto& c : at(h, "conflicts").a) {
    const std::string st = S(c, "status");
    OK(in({"open", "resolved", "closed", "context_difference"}, st), st);
    const std::string ca = S(c, "introduced_by.a.commit"), cb = S(c, "introduced_by.b.commit");
    EQS(S(c, "opened.commit"), order(ca) > order(cb) ? ca : cb, "opened by the later side");
    if (st == "open") OK(truthy(at(c, "current")) && at(c, "closed").t == 'n' && at(c, "closed_by").t == 'n');
    if (st == "closed") OK(!truthy(at(c, "current")) && S(c, "closed_by.kind") == "retired" && at(c, "closed_by.statements").a.size() >= 1 && order(S(c, "closed.commit")) > order(S(c, "opened.commit")));
    if (st == "resolved") OK(in({"update", "retraction"}, S(c, "closed_by.kind")) && order(S(c, "closed.commit")) >= order(S(c, "opened.commit")), js(c));
  }
  // The latency figures of arch and ops conflicted until arch's next version stopped saying 200 ms; the availability figures of
  // deps and review conflict from c7 until sre's update settles them at c8.
  const J& lat = find(at(h, "conflicts"), [](const J& c) { return includes(at(c, "entities"), "Checkout Service") && re(S(c, "a.text"), "Latency"); });
  EQ(arr({at(lat, "status"), at(lat, "opened.commit"), at(lat, "closed.commit"), map(at(lat, "closed_by.statements"), [](const J& x) { return at(x, "text"); })}),
     "['closed', 'c2', 'c4', ['Latency of Checkout Service is 200 ms.']]");
  const J& av = find(at(h, "conflicts"), [](const J& c) { return re(S(c, "a.text"), "Availability"); });
  EQ(arr({at(av, "status"), at(av, "opened.commit"), at(av, "closed.commit"), at(av, "closed_by.kind"), at(av, "closed_by.statement.text")}),
     "['resolved', 'c7', 'c8', 'update', 'Availability of Ledger DB is now 99.95%.']");
  for (auto& e : C().entities)
    EQJ(at(at({"conflicts.history", e}), "conflicts"), filter(at(h, "conflicts"), [&](const J& c) { return includes(at(c, "entities"), e); }), e);
}
TEST("corpus: rule violations: each names its bound in one base unit; definite lies outside it, possible straddles it; in audit, select, ask and per entity") {
  const J& rv = at({"rule_violations"});
  std::set<std::string> sup;
  for (auto& f : at(at({"select", "{\"superseded\":true}"}), "facts").a) sup.insert(S(f, "id"));
  EQN(D(rv, "count"), at(rv, "violations").a.size());
  EQN(D(rv, "definite"), filter(at(rv, "violations"), [](const J& v) { return S(v, "certainty") == "definite"; }).a.size());
  OK(D(rv, "definite") >= 1, "the 30-minute TTL breaks the 15-minute rule");
  auto holds = [](const std::string& cmp, double a, double b) { return cmp == "<=" ? a <= b : cmp == "<" ? a < b : cmp == ">=" ? a >= b : cmp == ">" ? a > b : a == b; };
  for (auto& v : at(rv, "violations").a) {
    const std::string why = S(v, "explanation");
    EQS(S(v, "quantity.base_unit"), S(v, "allowed.base_unit")); EQS(S(v, "rule.modality"), "rule"); OK(S(v, "statement.modality") != "rule");
    OK(!sup.count(S(v, "statement.id")), S(v, "statement.text") + ": a replaced figure breaks nothing");
    if (S(v, "certainty") == "definite" && S(v, "quantity.comparator") == "=" && S(v, "statement.polarity") != "negative")
      OK(!holds(S(v, "allowed.comparator"), D(v, "quantity.base_value"), D(v, "allowed.base_value")), why);
    if (S(v, "certainty") == "possible") OK(S(v, "quantity.comparator") != "=" || S(v, "attribute") == "unstated" || S(v, "statement.polarity") == "negative", why);
    OK(in({"same", "none", "unstated"}, S(v, "attribute")));
    if (S(v, "attribute") == "unstated") EQS(S(v, "certainty"), "possible", why);
    for (auto& e : at(v, "entities").a) OK(in(C().entities, e.s), e.s);
  }
  OK(some(at(rv, "violations"), [](const J& v) { return S(v, "certainty") == "definite" && S(v, "quantity.text") == "30 minutes" && S(v, "rule.text") == "Do not cache past 15 minutes."; }));
  const J &sel = at({"select", "{\"violates_rule\":true}"}), &a = at({"audit"}), &ask = at({"ask", "Which statements violate a rule?"});
  std::vector<std::string> stmt = ids(at(rv, "violations"), "statement.id"), u = sorted(stmt);
  u.erase(std::unique(u.begin(), u.end()), u.end());
  EQJ(jstrs(sorted(ids(at(sel, "facts")))), jstrs(u));
  EQJ(at(a, "rule_violations"), at(rv, "violations")); EQN(D(a, "summary.rule_violations"), D(rv, "count"));
  EQJ(jstrs(ids(at(ask, "items"), "statement.id")), jstrs(stmt)); EQ(at(ask, "query"), "{op: 'select', args: {violates_rule: true}}");
  for (auto& e : C().entities) {
    const J& facts = at(at({"select", entity_q(e)}), "facts");
    EQJ(at(at({"rule_violations", e}), "violations"), filter(at(rv, "violations"), [&](const J& v) {
          return includes(at(v, "rule.entities"), e) || includes(at(v, "statement.entities"), e) ||
                 some(facts, [&](const J& f) { return S(f, "id") == S(v, "rule.id") || S(f, "id") == S(v, "statement.id"); });
        }), e);
  }
}
TEST("corpus: invalidation: an invalid entity only lowers confidence, nearest first along real edges; a dropped relation only raises it") {
  int ents = 0, rels = 0;
  std::set<std::string> known;
  for (auto& f : C().current.a) known.insert(S(f, "id"));
  for (auto& e : C().entities) {
    const J& x = at({"impact.invalidate", e});
    EQS(S(x, "kind"), "entity"); EQS(S(x, "target"), e);
    double n = 0; for (auto& b : at(x, "by_entity").a) n += D(b, "statements");
    EQN(D(x, "count"), n, e);
    EQN(at(x, "affected").a.size(), std::min(D(x, "count"), 200.0));
    const J& af = at(x, "affected");
    for (auto& a : af.a) {
      ents++;
      const std::string t = S(a, "fact.text");
      OK(D(a, "after") < D(a, "before"), e + ": " + t);
      OK(known.count(S(a, "fact.id")) && D(a, "before") == D(at({"qualify", S(a, "fact.id")}), "effective_confidence"), t);
      OK(D(a, "hops") == 0 ? S(a, "entity") == e : at(a, "via").a.size() >= 1 && at(a, "via").a.size() <= D(a, "hops"), e + ": " + t);
      OK(includes(at(a, "fact.entities"), S(a, "entity")));
    }
    for (size_t i = 1; i < af.a.size(); i++) OK(D(af.a[i - 1], "delta") <= D(af.a[i], "delta"), e + ": largest drop first");
  }
  for (auto& q : C().queries) {
    if (q[0] != "impact.invalidate" || q.size() < 3 || q[2] != "relation") continue;
    const J& x = at(q);
    if (truthy(at(x, "error"))) { EQS(S(x, "error"), "no current relation with that id"); continue; }
    rels++;
    EQS(S(x, "kind"), "relation"); EQS(S(x, "relation.id"), q[1]);
    for (auto& a : at(x, "affected").a) OK(D(a, "after") > D(a, "before"), S(x, "target") + ": " + S(a, "fact.text"));
    OK(every(at(x, "disconnected"), [](const J& n) { return in(C().entities, n.s); }));
  }
  OK(ents > 0 && rels > 0, std::to_string(ents) + " statement drops, " + std::to_string(rels) + " relations");
}
std::string unlimited(J q) { J& l = q.t == 'o' ? q : (q = obj({})); bool set = false; for (auto& m : l.o) if (m.first == "limit") { m.second = number(100000); set = true; } if (!set) l.o.push_back({"limit", number(100000)}); return js(l); }
TEST("corpus: audit actions: every category's query selects exactly its records; ask answers carry a query that reproduces them; select says why") {
  for (const J* a : {&at({"audit"}), &at({"audit", "2026-12-01", "0.6", "200"})}) {
    std::vector<std::pair<std::string, J>> cats;
    for (auto& m : at(*a, "queries").o) if (truthy(m.second)) cats.push_back(m);
    OK(cats.size() >= 9, std::to_string(cats.size()) + " categories");
    std::vector<Q> extra;
    for (auto& c : cats) extra.push_back({"select", unlimited(c.second)});
    auto sel = run(plus(C().ingests, extra));
    sel.erase(sel.begin(), sel.begin() + (long)C().ingests.size());
    for (size_t i = 0; i < cats.size(); i++) {
      const std::string& cat = cats[i].first;
      OK(!member(sel[i], "error"), cat);
      std::vector<std::string> got = ids(at(sel[i], "facts")), e = ids(at(sel[i], "edges")), listed;
      got.insert(got.end(), e.begin(), e.end());
      const bool pairs = (cat.size() >= 9 && cat.compare(cat.size() - 9, 9, "conflicts") == 0) || cat == "context_differences";
      for (auto& x : at(*a, cat).a) {
        if (pairs) { listed.push_back(S(x, "a.id")); listed.push_back(S(x, "b.id")); }
        else if (cat == "stale_dependencies") listed.push_back(S(x, "evidence.id"));
        else if (cat == "rule_violations") listed.push_back(S(x, "statement.id"));
        else listed.push_back(truthy(at(x, "fact")) ? S(x, "fact.id") : S(x, "id"));
      }
      listed.erase(std::remove(listed.begin(), listed.end(), std::string()), listed.end());
      listed = sorted(listed); listed.erase(std::unique(listed.begin(), listed.end()), listed.end());
      EQJ(jstrs(sorted(got)), jstrs(listed), cat + ": " + js(cats[i].second));
    }
    OK(member(at(*a, "queries"), "orphaned_entities") && at(*a, "queries.orphaned_entities").t == 'n');
  }
  // Every answer names the op that reproduces it; a select one returns the answer's records.
  std::vector<std::pair<std::string, const J*>> selects;
  for (size_t i = 0; i < C().queries.size(); i++) {
    if (C().queries[i][0] != "ask") continue;
    const J& r = C().out[i];
    OK(at(r, "query").t == 'n' || in({"select", "impact.report", "traverse", "history", "diff", "rule_check", "budgets", "tradeoffs", "caches", "loops"}, S(r, "query.op")), S(r, "query.op"));
    OK(at(r, "items").t == 'a', C().queries[i][1]);
    if (S(r, "query.op") == "select") selects.push_back({C().queries[i][1], &r});
  }
  std::vector<Q> extra;
  for (auto& s : selects) extra.push_back({"select", unlimited(at(*s.second, "query.args"))});
  auto again = run(plus(C().ingests, extra));
  again.erase(again.begin(), again.begin() + (long)C().ingests.size());
  for (size_t i = 0; i < selects.size(); i++) {
    std::set<std::string> have;
    for (auto& x : ids(at(again[i], "facts"))) have.insert(x);
    for (auto& x : ids(at(again[i], "edges"))) have.insert(x);
    for (auto& it : at(*selects[i].second, "items").a)
      for (const char* f : {"a.id", "b.id", "statement.id", "relation.id", "older.id"})
        if (!S(it, f).empty()) OK(have.count(S(it, f)), selects[i].first + ": " + S(it, f) + " not in " + js(at(*selects[i].second, "query")));
    OK(!member(again[i], "error"), selects[i].first);
  }
  const J& owners = at({"ask", "Who owns Checkout Service?"});
  EQS(S(owners, "intent"), "actors");
  OK(some(at(owners, "items"), [](const J& i) { return S(i, "name") == "Marcus" && S(i, "role") == "owner"; }) && some(at(owners, "items"), [](const J& i) { return S(i, "name") == "Team Beta"; }));
  EQ(map(at(at({"ask", "Who approved the proposal?"}), "items"), [](const J& i) { return arr({at(i, "name"), at(i, "role")}); }), "[['Priya', 'approver']]");
  // Each filtered select says why each record matched, and carries provenance-first fields.
  for (auto& q : C().queries) {
    if (q[0] != "select" || q[1] == "{}") continue;
    const J& r = at(q);
    for (auto& f : at(r, "facts").a)
      OK(at(f, "why").a.size() >= 1 && member(f, "effective_confidence") && member(f, "superseded_by") && at(f, "conflicts_with").t == 'a', q[1] + ": " + S(f, "text"));
    for (auto& e : at(r, "edges").a) OK(at(e, "why").t == 'a' && at(e, "why").a.size() >= 1, q[1] + ": " + edge3(e));
  }
  EQ(map(at(at({"select", "{\"scope\":{\"client\":\"ios\"}}"}), "facts"), [](const J& f) { return at(f, "text"); }), "['Checkout Service does not use Redis on iOS clients.']");
  EQ(map(at(at({"select", "{\"standard\":\"PCI DSS\"}"}), "facts"), [](const J& f) { return at(f, "text"); }), "['Security (Priya) flagged a PCI-DSS rule.']");
  EQ(map(at(at({"select", "{\"actor\":\"Priya\"}"}), "facts"), [](const J& f) { return at(f, "why.0"); }), "['actor Priya (flagged_by)', 'actor Priya (approver)']");
}
// add_alias visits only the statements and relations an alias can change; it must leave the knowledge exactly as the pass over
// every one of the context (and every alias) did. Both are built from the same records, then given the same explicit aliases:
// merges, merges of merged entities (chains), and new names.
TEST("corpus: an alias pass visits only what the alias changes, and leaves the knowledge a pass over the whole context leaves") {
  std::vector<std::pair<std::string, std::string>> ds;  // (ref, text)
  for (auto& e : ENG) ds.push_back({e[0], e[3]});
  for (auto& d : docs::all()) ds.push_back(d);
  for (auto& f : read_fineweb_large()) ds.push_back({f.second, f.first});
  ds.push_back({"alias-1", "Date: 2025-01-10\nCheckout is slow. Ledger depends on Redis. Priya approved the Ledger plan."});
  ds.push_back({"alias-2", "Date: 2025-01-11\nCheckout Service depends on Ledger DB. Ledger DB is the bottleneck. Checkout Svc must not exceed 300 ms."});
  ds.push_back({"alias-3", "Workspace: other\nDate: 2025-01-12\nLedger depends on Checkout. Ledger Service is owned by Priya."});
  std::vector<std::string> recs;
  for (auto& d : ds) recs.push_back(analyze_impl(d.second, d.first));
  auto build = [&](KB& kb, bool full) {
    alias_full_pass = full;
    for (size_t i = 0; i < recs.size(); i++) { Parser p(recs[i]); const J j = p.all(); add_record(kb, j, "c" + std::to_string(i), 1736500000L + (long)i * 3600); }
    alias_full_pass = false;
  };
  auto same = [](const KB& a, const KB& b) {
    bool ok = a.facts.size() == b.facts.size() && a.edges.size() == b.edges.size() && a.canon == b.canon && a.any == b.any && a.ent_ctx == b.ent_ctx &&
              a.types == b.types && a.versions == b.versions;
    for (size_t i = 0; ok && i < a.facts.size(); i++) {
      ok = a.facts[i].ents == b.facts[i].ents && a.facts[i].actors.size() == b.facts[i].actors.size();
      for (size_t k = 0; ok && k < a.facts[i].actors.size(); k++) ok = a.facts[i].actors[k].name == b.facts[i].actors[k].name;
    }
    for (size_t i = 0; ok && i < a.edges.size(); i++) ok = a.edges[i].subj == b.edges[i].subj && a.edges[i].obj == b.edges[i].obj;
    return ok;
  };
  KB a, b;
  build(a, false);
  build(b, true);
  OK(same(a, b), "after ingesting " + std::to_string(recs.size()) + " records (" + std::to_string(a.ai.passes) + " alias passes)");
  // Each context's entities in name order, each made an alias of the next (a merge, and from the second on a merge of a
  // merged entity), and every fifth also given a new name.
  std::map<std::string, std::vector<std::string>> by;
  for (auto& kv : a.ent_ctx) by[kv.second].push_back(kv.first);
  const size_t entities = a.ent_ctx.size();
  size_t steps = 0;
  bool all = true;
  for (auto& c : by) {
    const auto& v = c.second;
    for (size_t i = 0; i + 1 < v.size() && steps < 240; i++) {
      const std::vector<std::vector<std::string>> calls = {{v[i + 1], v[i]}, {v[i + 1], "zz alias " + std::to_string(i)}};
      for (auto& call : calls) {
        if (i % 5 && call[1].compare(0, 3, "zz ") == 0) continue;
        alias_full_pass = false; add_alias(a, call[0], {call[1]});
        alias_full_pass = true; add_alias(b, call[0], {call[1]});
        alias_full_pass = false;
        steps++;
        if (!same(a, b)) { all = false; OK(false, c.first + ": after " + call[1] + " -> " + call[0]); break; }
      }
      if (!all) break;
    }
    if (!all) break;
  }
  OK(steps >= 20 && a.ent_ctx.size() + 10 <= entities, std::to_string(steps) + " explicit aliases, " + std::to_string(entities - a.ent_ctx.size()) + " entities merged");
  OK(all, "the same knowledge after each of " + std::to_string(steps) + " explicit aliases");
  printf("  %zu records, %zu facts, %zu edges: %zu alias passes visited %zu statements and relations (a full pass: every one of the context)\n", recs.size(),
         a.facts.size(), a.edges.size(), a.ai.passes, a.ai.visited);
}
}  // namespace corpus_test
