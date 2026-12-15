// The demo knowledge base: small engineering notes, committed in this order (demo/arch twice). The page's "Load demo sources"
// stores exactly these, the golden set (golden_cases.cpp) asks questions about them, and the test suites reason over them.
// Included by meaning.cpp after reason.cpp; not compiled alone.
namespace {

struct DemoSource { const char* ref; const char* text; };
const DemoSource kDemoSources[] = {
  {"demo/arch", "Date: 2025-01-10\nCheckout Service depends on Payment Gateway. Payment Gateway depends on Ledger DB. Reporting Job depends on Ledger DB. "
                "Latency of Checkout Service is 200 ms. Retention Policy constrains Ledger DB. Metrics Pipeline measures Checkout Service.\n"},
  {"demo/ops", "Date: 2025-02-10\nLatency of Checkout Svc is 450 ms. However, the Metrics Pipeline baseline is skewed. Ledger DB blocks Archive Job. Error rate of Payment Gateway is 2% in EU. "
               "Uptime of Ledger DB was 99% in Q3 2024.\n"},
  {"demo/sre", "Date: 2025-02-12\nError rate of Payment Gateway is 5% in US. Error rate of Payment Gateway is 3%. Report Tool depends on Legacy Billing. We decided to keep Legacy Billing for refunds.\n"},
  {"demo/plan", "Date: 2025-03-01\nPayment Gateway supersedes Legacy Billing. We will migrate Ledger DB in Q3. Checkout Service must not exceed 300 ms. Team Alpha owns Checkout Service.\n"},
  {"demo/arch", "Date: 2025-04-01\nCheckout Service depends on Payment Gateway. Payment Gateway reportedly depends on Ledger DB. Ledger DB depends on Checkout Service. "
                "Latency of Checkout Service is now 250 ms. Retention Policy constrains Ledger DB. Metrics Pipeline measures Checkout Service.\n"},
  {"demo/org", "Date: 2025-05-01\nTeam Beta owns Checkout Service.\n"},
  {"demo/cache", "Date: 2025-05-20\nDo not cache past 15 minutes. Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service. Security (Priya) flagged a PCI-DSS rule. "
                 "Archive Job depends on Payment Gateway. Ledger DB no longer blocks Archive Job.\n"},
  {"demo/review", "Date: 2025-06-02\nWe will set the cache TTL to 30 minutes for Checkout Service. The proposal was approved by Priya. Checkout Service does not use Redis on iOS clients. "
                  "Archive Job does not depend on Payment Gateway.\n"},
  {"demo/slo", "Date: 2025-06-05\nAvailability of Ledger DB must be at least 99.9%. Availability of Ledger DB was 99.5% in H1 2025. Report Tool is deprecated. "
               "Load Test Report contradicts Metrics Pipeline.\n"},
  // An inference serving stack, in a workspace of its own (budgets, phases, optimization trade-offs, cached state and an
  // adaptation loop): the engineering notes above never meet it.
  {"infer/budgets", "Date: 2026-03-01\nWorkspace: inference\nThe p99 TTFT budget for Llama Server is 250 ms with 20% headroom. The p99 inter-token latency budget for Llama Server is 40 ms. "
                    "Llama Server must keep at least 30% VRAM headroom. The minimum eval score for Llama Server is 0.92. The minimum eval score for Router Model is 0.85.\n"},
  {"infer/cache", "Date: 2026-03-02\nWorkspace: inference\nLlama Server runs model version 2.0. Chat API reuses the KV cache of Llama Server when the model version matches. "
                  "Search API reuses the prefix cache of Llama Server for the same system prompt. Summary Service reuses state from Chat API.\n"},
  {"infer/bench", "Date: 2026-03-03\nWorkspace: inference\nMean TTFT of Llama Server is 180 ms on online traffic. The p99 TTFT of Llama Server is 230 ms. "
                  "Under bursty traffic, inter-token latency of Llama Server is 35 ms. VRAM headroom of Llama Server is 35%. Decode throughput of Llama Server is 1,200 tokens/s on dedicated GPUs.\n"},
  {"infer/optim", "Date: 2026-03-05\nWorkspace: inference\nLlama Server uses FP8 quantization, which cuts VRAM by 40% on our workload. Llama Server runs continuous batching with large batch sizes. "
                  "Large batch sizes compete with speculative decoding for spare compute on Llama Server. Speculative decoding doubles decode throughput of Llama Server on a public benchmark. "
                  "Prefill throughput of Llama Server is 9,000 tokens/s on dedicated GPUs. Router Model uses INT4 quantization, which degrades accuracy on long prompts.\n"},
  {"infer/eval", "Date: 2026-03-06\nWorkspace: inference\nEval score of Llama Server is 0.94 on our targeted eval.\n"},
  {"infer/loop", "Date: 2026-03-08\nWorkspace: inference\nLlama Server feeds Trace Store. Trace Store feeds Eval Pipeline. Eval Pipeline retrains Llama Server nightly.\n"},
  {"infer/upgrade", "Date: 2026-03-10\nWorkspace: inference\nLlama Server now runs model version 2.1.\n"}};
const size_t kDemoCount = sizeof kDemoSources / sizeof kDemoSources[0];

// Each version is committed as c1..c9 at midnight (UTC) of its Date line: the ingest steps as [op, ref, commit, time, text].
std::vector<std::vector<std::string>> demo_ingest() {
  std::vector<std::vector<std::string>> v;
  for (size_t i = 0; i < kDemoCount; i++) {
    std::string t = kDemoSources[i].text;
    long day = day_of(t.substr(6, 10));
    v.push_back({"ingest", kDemoSources[i].ref, "c" + std::to_string(i + 1), std::to_string(day * 86400L), t});
  }
  return v;
}

// One-click hypotheses over the demo sources: each edits the latest version of one demo source (one replacement) and is tried
// as a counterfactual (reason op "counterfactual" with "preset:<id>"; the page stores it on a branch and previews the merge).
// verdict: the merge gate's, which the preset's .syn expects (blocked or mergeable).
struct Preset { const char *id, *label, *ref, *from, *to, *expect, *verdict; };
const Preset kPresets[] = {
  {"cache-ttl-30m", "Test: raise cache TTL to 30m", "demo/cache", "a 10-minute Redis cache", "a 30-minute Redis cache",
   "Marcus's cache would break \"Do not cache past 15 minutes\" too: a second definite breach, so the merge gate blocks it.", "blocked"},
  {"cache-ttl-10m", "Test: lower the reviewed TTL to 10m", "demo/review", "the cache TTL to 30 minutes", "the cache TTL to 10 minutes",
   "The review's 30-minute TTL is the definite breach of the 15-minute rule; at 10 minutes it holds, so the gate clears.", "mergeable"},
  {"retract-skew", "Test: retract the skewed baseline caveat", "demo/ops", " However, the Metrics Pipeline baseline is skewed.", "",
   "Only a caveat goes: Checkout Service's figures lose a discount, nothing is violated or resolved.", "mergeable"},
  {"billing-cycle", "Test: Legacy Billing depends on Report Tool", "demo/sre", "We decided to keep Legacy Billing", "Legacy Billing depends on Report Tool. We decided to keep Legacy Billing",
   "Report Tool already depends on Legacy Billing, so this closes a cycle, and Report Tool is deprecated: a cycle and a stale dependency block the merge.", "blocked"},
  {"ttft-breach", "Test: p99 TTFT of Llama Server at 270 ms", "infer/bench", "The p99 TTFT of Llama Server is 230 ms.", "The p99 TTFT of Llama Server is 270 ms.",
   "270 ms is past the 250 ms p99 TTFT budget: a definite breach, so the merge gate blocks it (230 ms only ran short of headroom).", "blocked"},
  {"router-loop", "Test: Router Model trains on its own logs", "infer/loop", "Eval Pipeline retrains Llama Server nightly.",
   "Eval Pipeline retrains Llama Server nightly. Router Model feeds Router Logs. Router Logs feed Router Model.",
   "Router Model's outputs feed back into it with no retraining cadence or version: an unbounded loop, which blocks the merge. The nightly Llama Server loop stays healthy.", "blocked"},
  {"scope-error-rate", "Test: scope sre's error rate to APAC", "demo/sre", "Error rate of Payment Gateway is 3%.", "Error rate of Payment Gateway is 3% in APAC.",
   "sre's unscoped 3% may describe ops's EU traffic, an open conflict. Scoped to APAC it is a different region: a context difference, so the conflict resolves and the merge is clean.", "mergeable"}};

bool preset_source(const std::string& id, std::string& ref, std::string& text) {
  for (auto& p : kPresets) {
    if (id != p.id) continue;
    const char* latest = nullptr;
    for (size_t i = 0; i < kDemoCount; i++) if (!strcmp(kDemoSources[i].ref, p.ref)) latest = kDemoSources[i].text;
    if (!latest) return false;
    text = latest;
    const size_t at = text.find(p.from);
    if (at == std::string::npos) return false;
    text.replace(at, strlen(p.from), p.to);
    ref = p.ref;
    return true;
  }
  return false;
}
// The presets as JSON, for the page: [{id, label, ref, text, expect, syn}]; syn is the preset as a .syn what-if (its edit).
std::string presets_json() {
  std::string o = "[";
  for (size_t i = 0; i < sizeof kPresets / sizeof kPresets[0]; i++) {
    std::string ref, text;
    preset_source(kPresets[i].id, ref, text);
    const Preset& p = kPresets[i];
    const std::string syn = "whatif " + syn_word(p.id) + " " + syn_quote(p.label) + "\n  edit " + syn_word(p.ref) + " " + syn_quote(p.from) + " -> " + syn_quote(p.to) +
                            "\nexpect whatif " + syn_word(p.id) + " " + p.verdict + "\n";
    o += std::string(i ? "," : "") + "{\"id\":" + q(p.id) + ",\"label\":" + q(p.label) + ",\"ref\":" + q(ref) + ",\"text\":" + q(text) +
         ",\"expect\":" + q(p.expect) + ",\"syn\":" + q(syn) + "}";
  }
  return o + "]";
}

// The sources as JSON, for the page: [{ref, commit, time, text}].
std::string demo_json() {
  std::string o = "[";
  auto steps = demo_ingest();
  for (size_t i = 0; i < steps.size(); i++)
    o += std::string(i ? "," : "") + "{\"ref\":" + q(steps[i][1]) + ",\"commit\":" + q(steps[i][2]) + ",\"time\":" + steps[i][3] + ",\"text\":" + q(steps[i][4]) + "}";
  return o + "]";
}


// ---- JSON values as JavaScript's JSON.stringify writes them (the page and the tests compare these texts) ----
std::string jnum(double x) {
  if (std::isnan(x) || std::isinf(x)) return "null";
  if (x == 0) return "0";
  char b[40];
  if (x == std::floor(x) && std::fabs(x) < 1e15) return std::to_string((long long)x);  // exact: the same digits as %.0f
  if (x == std::floor(x) && std::fabs(x) < 1e21) { snprintf(b, sizeof b, "%.0f", x); return b; }
  int p = 1;
  for (; p <= 17; p++) { snprintf(b, sizeof b, "%.*e", p - 1, x); if (strtod(b, nullptr) == x) break; }
  std::string m = b, sign;
  if (m[0] == '-') { sign = "-"; m = m.substr(1); }
  size_t e = m.find('e');
  int ex = atoi(m.c_str() + e + 1);
  std::string d;
  for (size_t i = 0; i < e; i++) if (m[i] != '.') d += m[i];
  while (d.size() > 1 && d.back() == '0') d.pop_back();
  int k = (int)d.size(), n = ex + 1;
  std::string o;
  if (k <= n && n <= 21) o = d + std::string(n - k, '0');
  else if (0 < n && n <= 21) o = d.substr(0, n) + "." + d.substr(n);
  else if (-6 < n && n <= 0) o = "0." + std::string(-n, '0') + d;
  else o = d.substr(0, 1) + (k > 1 ? "." + d.substr(1) : "") + "e" + (n - 1 >= 0 ? "+" : "-") + std::to_string(std::abs(n - 1));
  return sign + o;
}
std::string jquote(const std::string& s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    if (c == '"') o += "\\\""; else if (c == '\\') o += "\\\\"; else if (c == '\n') o += "\\n"; else if (c == '\r') o += "\\r";
    else if (c == '\t') o += "\\t"; else if (c == '\b') o += "\\b"; else if (c == '\f') o += "\\f";
    else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
    else o += (char)c;
  }
  return o + "\"";
}
std::string jstr(const J& j) {
  switch (j.t) {
    case 's': return jquote(j.s);
    case 'd': return jnum(j.d);
    case 'b': return j.d ? "true" : "false";
    case 'a': { std::string o = "["; for (size_t i = 0; i < j.a.size(); i++) o += (i ? "," : "") + jstr(j.a[i]); return o + "]"; }
    case 'o': { std::string o = "{"; for (size_t i = 0; i < j.o.size(); i++) o += (i ? "," : "") + jquote(j.o[i].first) + ":" + jstr(j.o[i].second); return o + "}"; }
  }
  return "null";
}
// The same, with every object's members in name order: two values are equal exactly when these texts are.
std::string jcanon(const J& j) {
  if (j.t == 'a') { std::string o = "["; for (size_t i = 0; i < j.a.size(); i++) o += (i ? "," : "") + jcanon(j.a[i]); return o + "]"; }
  if (j.t != 'o') return jstr(j);
  std::vector<const std::pair<std::string, J>*> m;
  for (auto& x : j.o) m.push_back(&x);
  std::stable_sort(m.begin(), m.end(), [](auto* a, auto* b) { return a->first < b->first; });
  std::string o = "{";
  for (size_t i = 0; i < m.size(); i++) o += (i ? "," : "") + jquote(m[i]->first) + ":" + jcanon(m[i]->second);
  return o + "}";
}

// A JavaScript-style literal: JSON plus unquoted keys, single-quoted strings, trailing commas, undefined (read as null).
// Golden answers are written this way, as are the test suites' expected values.
struct JLit {
  const std::string& s;
  size_t i = 0;
  explicit JLit(const std::string& str) : s(str) {}
  void ws() { while (i < s.size() && isspace((unsigned char)s[i])) i++; }
  std::string str() {
    char qc = s[i++];
    std::string o;
    while (i < s.size() && s[i] != qc) {
      char c = s[i++];
      if (c != '\\' || i >= s.size()) { o += c; continue; }
      c = s[i++];
      if (c == 'n') o += '\n'; else if (c == 't') o += '\t'; else if (c == 'r') o += '\r';
      else if (c == 'u') { unsigned u = (unsigned)strtoul(s.substr(i, 4).c_str(), nullptr, 16); i += 4; Parser::utf8(o, u); }
      else o += c;
    }
    i++;
    return o;
  }
  std::string ident() { size_t a = i; while (i < s.size() && (isalnum((unsigned char)s[i]) || s[i] == '_' || s[i] == '$')) i++; return s.substr(a, i - a); }
  J val() {
    J j;
    ws();
    if (i >= s.size()) return j;
    char c = s[i];
    if (c == '[' || c == '{') {
      bool obj = c == '{';
      j.t = obj ? 'o' : 'a';
      i++;
      for (;;) {
        ws();
        if (i >= s.size()) break;
        if (s[i] == ']' || s[i] == '}') { i++; break; }
        if (s[i] == ',') { i++; continue; }
        if (obj) {
          std::string k = s[i] == '"' || s[i] == '\'' ? str() : ident();
          ws();
          if (i < s.size() && s[i] == ':') i++;
          j.o.push_back({k, val()});
        } else j.a.push_back(val());
      }
    } else if (c == '"' || c == '\'') { j.t = 's'; j.s = str(); }
    else if (c == '-' || c == '.' || isdigit((unsigned char)c)) { char* e; j.t = 'd'; j.d = strtod(s.c_str() + i, &e); i = (size_t)(e - s.c_str()); }
    else { std::string w = ident(); if (w == "true" || w == "false") { j.t = 'b'; j.d = w == "true"; } else if (w.empty()) i++; }  // null, undefined
    return j;
  }
};
J jlit(const std::string& s) { JLit l(s); return l.val(); }

}  // namespace

// ---- the golden set: questions over the demo sources with hand-checked answers ----
// Every expected value below was worked out by hand from the sources, not copied from the reasoner's output: when an answer
// and its golden answer disagree, one of them is wrong, and the case's `why` says what the golden answer rests on.
//
// A case runs one op (`run`: an analyzer call or a reasoning op with its arguments) and checks parts of its answer. Each check
// picks a value from the answer (`get`) and compares it with the golden value (a JavaScript-style literal) in one of these ways:
//   same: the same members, in any order       has: contains each of these (members of a list, or words of a text)
//   none: contains none of these               eq: exactly this value       near: this number, to within 0.001
//   lt: a number below this one
namespace {
namespace golden {

typedef std::function<J(const J&)> Get;
// on_program: the answer on a meaning program, where it is not the text reasoner's (program_why says why: the program holds
// meaning, not wording, so two statements the text words differently can be one fact, one attribute, one figure).
struct Check { std::string what; Get get; std::string kind; J want; bool has_program = false; J on_program; std::string program_why; };
// ws: the workspace the case runs in (the active one is set for it and put back after); "" is main.
struct Case { std::string id, group, q; std::vector<std::string> run; std::string why; std::vector<Check> checks; std::string ws; };

const J& at(const J& j, const std::string& path) {
  static actor::Lazy<const J> none_;
  const J& none = none_([] { return J(); });
  const J* p = &j;
  size_t a = 0;
  while (!path.empty() && a <= path.size()) {
    size_t b = path.find('.', a);
    if (b == std::string::npos) b = path.size();
    std::string k = path.substr(a, b - a);
    if (p->t == 'a') { if (k.empty() || !isdigit((unsigned char)k[0]) || (size_t)atol(k.c_str()) >= p->a.size()) return none; p = &p->a[(size_t)atol(k.c_str())]; }
    else if (p->t == 'o') { const J* f = nullptr; for (auto& m : p->o) if (m.first == k) { f = &m.second; break; } if (!f) return none; p = f; }
    else return none;
    a = b + 1;
  }
  return *p;
}
std::string S(const J& j, const std::string& path = "") { const J& v = at(j, path); return v.t == 's' ? v.s : v.t == 'n' ? "undefined" : jstr(v); }
J str(const std::string& s) { J j; j.t = 's'; j.s = s; return j; }
J list(std::vector<J> v = {}) { J j; j.t = 'a'; j.a = std::move(v); return j; }
J W(const std::string& lit) { return jlit(lit); }
template <class F> J map(const J& a, F f) { J j; j.t = 'a'; for (auto& x : a.a) j.a.push_back(f(x)); return j; }
template <class F> J filter(const J& a, F f) { J j; j.t = 'a'; for (auto& x : a.a) if (f(x)) j.a.push_back(x); return j; }
template <class F> J find(const J& a, F f) { for (auto& x : a.a) if (f(x)) return x; return J(); }
J uniq(const J& a) { J j; j.t = 'a'; std::set<std::string> seen; for (auto& x : a.a) if (seen.insert(jcanon(x)).second) j.a.push_back(x); return j; }
J flat(const J& a) { J j; j.t = 'a'; for (auto& x : a.a) for (auto& y : x.a) j.a.push_back(y); return j; }
std::string joined(const J& a, const char* sep) { std::string o; for (size_t i = 0; i < a.a.size(); i++) o += (i ? sep : "") + S(a.a[i]); return o; }

J stmts(const J& r) { J j = list(); for (auto k : {"claims", "decisions", "caveats"}) for (auto& x : at(r, k).a) j.a.push_back(x); return j; }
J first(const J& r) { J s = stmts(r); return s.a.empty() ? J() : s.a[0]; }
J ents(const J& r) { return map(at(r, "entities"), [](const J& e) { return str(S(e, "id") + " (" + S(e, "type") + ")"); }); }
J rels(const J& r) {
  return map(at(r, "relationships"), [](const J& x) {
    return str(S(x, "subject_id") + " " + S(x, "predicate") + " " + S(x, "object_id") + (S(x, "polarity") == "negative" ? " (" + S(x, "negation") + ")" : ""));
  });
}
J qty(const J& q) { J a = at(q, "about"); return list({at(q, "value"), at(q, "unit"), at(q, "comparator"), at(q, "base_value"), at(q, "base_unit"), a}); }
J texts(const J& xs) { return map(xs, [](const J& x) { return at(x, "text"); }); }
std::string edge(const J& e) { return S(e, "subject") + " " + S(e, "predicate") + " " + S(e, "object") + (S(e, "polarity") == "negative" ? " (" + S(e, "negation") + ")" : ""); }
J edges(const J& a) { return map(a, [](const J& e) { return str(edge(e)); }); }
std::string pair(const J& c) {
  return at(c, "b").t == 'o' ? S(c, "reason") + ", " + S(c, "type") + ": " + S(c, "a.text") + " | " + S(c, "b.text") : S(c, "reason") + ": " + joined(at(c, "entities"), " contradicts ");
}
std::string overrides(const J& h) {
  std::string k = S(h, "kind");
  return k + ": " + (k == "explicit" ? S(h, "newer") + " supersedes " + S(h, "older") : k == "update" ? S(h, "older.text") + " -> " + S(h, "newer.text") :
                     k == "retraction" ? S(h, "relation") : S(h, "delta.from") + " -> " + S(h, "delta.to"));
}
std::string change(const J& c) { return S(c, "field") + " " + S(c, "from") + " -> " + S(c, "to"); }
// A statement's id: the analyzer's hash of "<source ref>|<statement>", so a case can name a statement.
std::string statement_id(const std::string& ref, const std::string& text) { return hash(ref + "|" + text); }
const std::string ARCH2 = "Latency of Checkout Service is now 250 ms.";
const std::string ARCH2Q = "'Latency of Checkout Service is now 250 ms.'";

Check C(const std::string& what, Get get, const std::string& kind, const std::string& want) { return {what, std::move(get), kind, W(want)}; }
Check onP(Check c, const std::string& want, const std::string& why) { c.has_program = true; c.on_program = W(want); c.program_why = why; return c; }
// "Uptime of Ledger DB was 99% in Q3 2024." and "Availability of Ledger DB was 99.5% in H1 2025.": the analyzer reads uptime as
// availability; the text reasoner keeps them apart only because the words differ. A meaning program keeps the attribute, not
// the word: they are two figures of Ledger DB's availability, and the later window's updates the earlier's, as any figure's does.
const char* const kUptime = "On a meaning program uptime is availability (the attribute the analyzer reads it as; the word is not kept): Ledger DB's "
                            "H1 2025 figure (99.5%) updates its Q3 2024 figure (99%), as a later window's figure of one attribute does.";
J facts_texts(const J& r) { return texts(at(r, "facts")); }

std::vector<Case> cases() {
  std::vector<Case> v;
  auto qtyfirst = [](const J& r) { return qty(at(first(r), "quantities.0")); };
  const std::string QTY = "quantity [value, unit, comparator, base value, base unit, about]";
  // ---- Extraction: what the analyzer reads from one sentence ----
  auto ex = [&](const std::string& id, const std::string& text, const std::string& why, std::vector<Check> checks) {
    v.push_back({id, "Extraction", text, {"analyze", text}, why, std::move(checks)});
  };
  ex("x-bound", "Latency of Checkout Service must not exceed 300 ms.",
     "A bound is a rule with a comparator (\"must not exceed\" is at most), in the base unit (0.3 s); its \"not\" is part of the bound, not a denial.",
     {C("modality", [](const J& r) { return at(first(r), "modality"); }, "eq", "'rule'"), C("polarity", [](const J& r) { return at(first(r), "polarity"); }, "eq", "'positive'"),
      C(QTY, qtyfirst, "eq", "[300, 'ms', '<=', 0.3, 's', 'latency']"), C("entities", ents, "same", "['checkout-service (service)']")});
  ex("x-denial", "Archive Job does not depend on Payment Gateway.", "A denial keeps the relation as a triple with negative polarity, from the verb's base form after \"does not\".",
     {C("relations", rels, "eq", "['archive-job depends_on payment-gateway (not)']"), C("polarity", [](const J& r) { return at(first(r), "polarity"); }, "eq", "'negative'")});
  ex("x-no-longer", "Ledger DB no longer blocks Archive Job.", "\"No longer\" is its own negation: it retracts what was true before rather than denying it outright.",
     {C("relations", rels, "eq", "['ledger-database blocks archive-job (no_longer)']")});
  ex("x-passive", "Checkout Service is blocked by Fraud Check.", "A passive verb gives the same triple as the active one (Fraud Check blocks Checkout Service), marked as reversed in the text.",
     {C("relations", rels, "eq", "['fraud-check blocks checkout-service']"), C("direction", [](const J& r) { return at(r, "relationships.0.direction"); }, "eq", "'reverse'")});
  ex("x-hedge", "Payment Gateway reportedly depends on Ledger DB.", "\"Reportedly\" hedges: the dependency is kept at strength 0.6 and the statement is less certain than a plain one (0.8).",
     {C("relation strength", [](const J& r) { return at(r, "relationships.0.weight"); }, "eq", "0.6"), C("statement confidence", [](const J& r) { return at(first(r), "confidence"); }, "lt", "0.8")});
  ex("x-decision", "Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.",
     "A \"Decision:\" line is decided; whoever \"is shipping\" it owns it; \"10-minute\" before \"cache\" is a 600 s TTL.",
     {C("modality", [](const J& r) { return at(first(r), "modality"); }, "eq", "'decided'"),
      C("actors", [](const J& r) { return map(at(first(r), "actors"), [](const J& a) { return str(S(a, "name") + " (" + S(a, "role") + ")"); }); }, "eq", "['Marcus (owner)']"),
      C(QTY, qtyfirst, "eq", "[10, 'min', '=', 600, 's', 'ttl']")});
  ex("x-team-standard", "Security (Priya) flagged a PCI-DSS rule.",
     "The name in parentheses is the person who flagged it, the name before them their team; PCI-DSS is the standard PCI DSS.",
     {C("actors", [](const J& r) { return map(at(first(r), "actors"), [](const J& a) { return str(S(a, "name") + " (" + S(a, "role") + ", team " + S(a, "team") + ")"); }); }, "eq", "['Priya (flagged_by, team Security)']"),
      C("standards", [](const J& r) { return at(first(r), "standards"); }, "eq", "['PCI DSS']"), C("entities", ents, "same", "['pci-dss (standard)', 'priya (person)', 'security (team)']")});
  ex("x-client", "Checkout Service does not use Redis on iOS clients.", "iOS is a client platform: scope, not an entity; the relation is denied.",
     {C("scope", [](const J& r) { return at(first(r), "scope"); }, "eq", "{ client: 'iOS' }"), C("relations", rels, "eq", "['checkout-service uses redis (not)']")});
  ex("x-region", "Error rate of Payment Gateway is 2% in EU.", "EU is a region (scope, not an entity) and the figure measures the error rate.",
     {C("scope", [](const J& r) { return at(first(r), "scope"); }, "eq", "{ region: 'EU' }"), C(QTY, qtyfirst, "eq", "[2, '%', '=', 2, '%', 'error_rate']"),
      C("entities", ents, "same", "['payment-gateway (service)']")});
  ex("x-variants", "Checkout Svc calls Auth API. checkout-service is slow. Checkout Service v2.4 shipped.", "An abbreviation, an identifier and a versioned name are one entity; the version is kept apart.",
     {C("entities", ents, "same", "['auth-api (api)', 'checkout-service (service)']"),
      C("versions of checkout-service", [](const J& r) { return at(find(at(r, "entities"), [](const J& e) { return S(e, "id") == "checkout-service"; }), "versions"); }, "eq", "['v2.4']"),
      C("first entity of each statement", [](const J& r) { return map(stmts(r), [](const J& s) { return at(s, "entity_ids.0"); }); }, "eq", "['checkout-service', 'checkout-service', 'checkout-service']")});
  ex("x-lower-bound", "Uptime must be at least 99.9% on iOS and Android clients.", "\"At least\" is a lower bound; uptime is measured as availability; both platforms are the client scope.",
     {C(QTY, qtyfirst, "eq", "[99.9, '%', '>=', 99.9, '%', 'availability']"), C("scope", [](const J& r) { return at(first(r), "scope"); }, "eq", "{ client: 'iOS, Android' }"),
      C("modality", [](const J& r) { return at(first(r), "modality"); }, "eq", "'rule'")});
  ex("x-units", "We will set the cache TTL to 30 minutes for Checkout Service. Ledger DB holds 4 TB.", "TTL is what the figure measures and TB its unit: neither is an entity. \"We will\" proposes.",
     {C("entities", ents, "same", "['checkout-service (service)', 'ledger-database (datastore)']"),
      C("modality of the TTL statement", [](const J& r) { return at(find(stmts(r), [](const J& s) { return S(s, "claim").rfind("We will", 0) == 0; }), "modality"); }, "eq", "'proposal'"),
      C("figures in base units", [](const J& r) {
         J o = list();
         for (auto& s : stmts(r).a) for (auto& q : at(s, "quantities").a) o.a.push_back(str(S(q, "base_value") + " " + S(q, "base_unit") + (at(q, "about").t == 's' && !S(q, "about").empty() ? " " + S(q, "about") : "")));
         return o; }, "same", "['1800 s ttl', '4000000000000 B']")});
  ex("x-names", "Team Beta owns Checkout Service. Dr. Lee approved the U.S. rollout.", "\"Team\" before a name makes a team and \"Dr.\" a person; \"U.S.\" is the region US, as \"EU\" is a region.",
     {C("entities", ents, "same", "['checkout-service (service)', 'dr-lee (person)', 'team-beta (team)']"),
      C("scope of the rollout", [](const J& r) { return at(stmts(r), "1.scope"); }, "eq", "{ region: 'US' }"), C("relations", rels, "eq", "['team-beta owns checkout-service']")});
  ex("x-environment", "Checkout Service fails in the dev environment.", "\"The dev environment\" is the development environment.",
     {C("scope", [](const J& r) { return at(first(r), "scope"); }, "eq", "{ environment: 'development' }")});

  // ---- Supersession ----
  v.push_back({"s-hard", "Supersession", "What replaced what?", {"supersessions"},
    "plan says Payment Gateway supersedes Legacy Billing; arch's second version says latency is \"now\" 250 ms (ops said 450 ms); org names a new owner; "
    "cache says Ledger DB no longer blocks Archive Job. Each is superseded by the commit that said it.",
    {onP(C("overrides", [](const J& r) { return map(at(r, "hard"), [](const J& h) { return str(overrides(h)); }); }, "same", "['explicit: Payment Gateway supersedes Legacy Billing',"
       " 'update: Latency of Checkout Svc is 450 ms. -> Latency of Checkout Service is now 250 ms.', 'retraction: Ledger DB blocks Archive Job', 'owner_change: Team Alpha -> Team Beta']"),
       "['explicit: Payment Gateway supersedes Legacy Billing', 'update: Latency of Checkout Svc is 450 ms. -> Latency of Checkout Service is now 250 ms.',"
       " 'update: Uptime of Ledger DB was 99% in Q3 2024. -> Availability of Ledger DB was 99.5% in H1 2025.', 'retraction: Ledger DB blocks Archive Job',"
       " 'owner_change: Team Alpha -> Team Beta']", kUptime),
     onP(C("superseding commits", [](const J& r) { return map(at(r, "hard"), [](const J& h) { return str(S(h, "kind") + " @" + S(h, "superseding_commit")); }); }, "same",
       "['explicit @c4', 'update @c5', 'owner_change @c6', 'retraction @c7']"), "['explicit @c4', 'update @c5', 'update @c9', 'owner_change @c6', 'retraction @c7']", kUptime),
     C("the update", [](const J& r) { return at(find(at(r, "hard"), [](const J& h) { return S(h, "kind") == "update"; }), "delta"); }, "eq", "{ reason: 'value', from: '450', to: '250' }"),
     C("aging over 365 days", [](const J& r) { return map(at(r, "soft"), [](const J& x) { return at(x, "fact.text"); }); }, "eq", "[]")}});
  v.push_back({"s-aging", "Supersession", "Which observations are older than 100 days on 2025-06-05?", {"supersessions", "100", "2025-06-05"},
    "ops (2025-02-10) and sre (2025-02-12) are 115 and 113 days old; the Q3 2024 uptime dates from the end of its quarter (248 days). "
    "The replaced 450 ms and the retracted block are not aging: they are superseded. The H1 2025 figure was observed on 2025-06-05.",
    {onP(C("aging [statement, days]", [](const J& r) { return map(at(r, "soft"), [](const J& x) { return str(S(x, "fact.text") + " " + S(x, "age_days")); }); }, "same",
       "['Error rate of Payment Gateway is 2% in EU. 115', 'Uptime of Ledger DB was 99% in Q3 2024. 248', 'Error rate of Payment Gateway is 5% in US. 113',"
       " 'Error rate of Payment Gateway is 3%. 113', 'Report Tool depends on Legacy Billing. 113']"),
       "['Error rate of Payment Gateway is 2% in EU. 115', 'Error rate of Payment Gateway is 5% in US. 113', 'Error rate of Payment Gateway is 3%. 113',"
       " 'Report Tool depends on Legacy Billing. 113']", std::string(kUptime) + " Superseded, it is not aging."),
     C("not aging", [](const J& r) { return map(at(r, "soft"), [](const J& x) { return at(x, "fact.text"); }); }, "none",
       "['Latency of Checkout Svc is 450 ms.', 'Ledger DB blocks Archive Job.', 'Availability of Ledger DB was 99.5% in H1 2025.']")}});

  // ---- Conflicts ----
  v.push_back({"c-now", "Conflicts", "Which statements contradict each other?", {"conflicts"},
    "The EU error rate (ops) and the unscoped one (sre) may describe the same traffic: open. The EU and US rates differ by region: a context difference. "
    "cache says Archive Job depends on Payment Gateway, review denies it: open. slo asserts a contradiction. The latency 450 -> \"now\" 250 is an update, "
    "not a conflict, and sre's own 5% US and 3% are not compared with each other.",
    {C("open", [](const J& r) { return map(filter(r, [](const J& c) { return S(c, "status") == "open"; }), [](const J& c) { return str(pair(c)); }); }, "same",
       "['value, scope_overlap: Error rate of Payment Gateway is 2% in EU. | Error rate of Payment Gateway is 3%.',"
       " 'polarity, direct: Archive Job depends on Payment Gateway. | Archive Job does not depend on Payment Gateway.', 'asserted: Load Test Report contradicts Metrics Pipeline']"),
     C("context differences", [](const J& r) { return map(filter(r, [](const J& c) { return S(c, "status") == "context_difference"; }), [](const J& c) { return str(pair(c)); }); }, "same",
       "['value, scope_conditional: Error rate of Payment Gateway is 2% in EU. | Error rate of Payment Gateway is 5% in US.']"),
     C("how they differ", [](const J& r) { return at(find(r, [](const J& c) { return S(c, "status") == "context_difference"; }), "scope_diff"); }, "eq", "[{ dimension: 'region', a: 'EU', b: 'US' }]"),
     C("statements in a conflict", [](const J& r) {
        J o = list();
        for (auto& c : r.a) for (auto k : {"a.text", "b.text"}) if (at(c, k).t == 's') o.a.push_back(at(c, k));
        return o; }, "none", "['Latency of Checkout Svc is 450 ms.', " + ARCH2Q + ", 'Latency of Checkout Service is 200 ms.']")}});
  v.push_back({"c-history", "Conflicts", "How did each conflict open and close?", {"conflicts.history"},
    "arch said 200 ms and ops 450 ms from c2 until arch's next version (c5) stopped saying 200 ms; the error rates conflict from c3 (sre); "
    "the Archive Job relation from c8 (review). The lifecycle covers statements and relations; the asserted contradiction is listed by conflicts.",
    {C("lifecycle", [](const J& r) { return map(at(r, "conflicts"), [](const J& c) {
        return str(S(c, "status") + " " + S(c, "opened.commit") + (at(c, "closed").t == 'o' ? ".." + S(c, "closed.commit") : "") + ": " + S(c, "a.text") + " | " + S(c, "b.text")); }); }, "same",
       "['closed c2..c5: Latency of Checkout Service is 200 ms. | Latency of Checkout Svc is 450 ms.',"
       " 'context_difference c3: Error rate of Payment Gateway is 2% in EU. | Error rate of Payment Gateway is 5% in US.',"
       " 'open c3: Error rate of Payment Gateway is 2% in EU. | Error rate of Payment Gateway is 3%.',"
       " 'open c8: Archive Job depends on Payment Gateway. | Archive Job does not depend on Payment Gateway.']"),
     C("closed by", [](const J& r) { return texts(at(find(at(r, "conflicts"), [](const J& c) { return S(c, "status") == "closed"; }), "closed_by.statements")); }, "eq",
       "['Latency of Checkout Service is 200 ms.']")}});

  // ---- Rule bounds ----
  v.push_back({"r-violations", "Rule bounds", "Which figures break a rule?", {"rule_violations"},
    "A 30-minute TTL (1800 s) is past \"do not cache past 15 minutes\" (<= 900 s), and 99.5% is under \"at least 99.9%\": definite. "
    "The bare 300 ms bound on Checkout Service does not say it bounds the cache TTL, so the 10- and 30-minute caches only may break it. "
    "The replaced 450 ms breaks nothing, 250 ms is within 300 ms, and the Q3 2024 uptime is from before the rule's period.",
    {C("violations", [](const J& r) { return map(at(r, "violations"), [](const J& x) { return str(S(x, "certainty") + ": " + S(x, "statement.text") + " / " + S(x, "rule.text")); }); }, "same",
       "['definite: We will set the cache TTL to 30 minutes for Checkout Service. / Do not cache past 15 minutes.',"
       " 'definite: Availability of Ledger DB was 99.5% in H1 2025. / Availability of Ledger DB must be at least 99.9%.',"
       " 'possible: We will set the cache TTL to 30 minutes for Checkout Service. / Checkout Service must not exceed 300 ms.',"
       " 'possible: Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service. / Checkout Service must not exceed 300 ms.']"),
     C("bounds", [](const J& r) { return uniq(map(at(r, "violations"), [](const J& x) {
        return str(S(x, "rule.text") + " allows " + S(x, "allowed.comparator") + " " + S(x, "allowed.base_value") + " " + S(x, "allowed.base_unit")); })); }, "same",
       "['Do not cache past 15 minutes. allows <= 900 s', 'Availability of Ledger DB must be at least 99.9%. allows >= 99.9 %', 'Checkout Service must not exceed 300 ms. allows <= 0.3 s']"),
     C("attribute of the possible ones", [](const J& r) { return map(filter(at(r, "violations"), [](const J& x) { return S(x, "certainty") == "possible"; }), [](const J& x) { return at(x, "attribute"); }); },
       "eq", "['unstated', 'unstated']"),
     C("statements breaking a rule", [](const J& r) { return map(at(r, "violations"), [](const J& x) { return at(x, "statement.text"); }); }, "none",
       "['Latency of Checkout Svc is 450 ms.', " + ARCH2Q + ", 'Uptime of Ledger DB was 99% in Q3 2024.']")}});

  // ---- Impact ----
  auto nodes = [](const J& r) { return map(at(r, "nodes"), [](const J& n) { return at(n, "entity"); }); };
  v.push_back({"i-ledger", "Impact", "What does a change to Ledger DB affect?", {"impact.report", "Ledger DB", "5"},
    "Payment Gateway depends on Ledger DB (\"reportedly\": strength 0.6), and Checkout Service and Archive Job depend on Payment Gateway. "
    "Reporting Job's dependency was dropped in arch's second version, Ledger DB no longer blocks Archive Job, and Retention Policy constrains Ledger DB "
    "(a change to Ledger DB does not change the policy). Ledger DB depends on Checkout Service, which closes a cycle.",
    {C("reached", nodes, "same", "['Payment Gateway', 'Checkout Service', 'Archive Job']"), C("not reached", nodes, "none", "['Reporting Job', 'Retention Policy']"),
     C("path strengths", [](const J& r) { return map(at(r, "nodes"), [](const J& n) { return str(S(n, "entity") + " " + S(n, "strength")); }); }, "same",
       "['Payment Gateway 0.6', 'Checkout Service 0.6', 'Archive Job 0.6']"),
     C("blast radius", [](const J& r) { return at(r, "blast_radius"); }, "near", "1.8"),
     C("cycles", [](const J& r) { return at(r, "cycles"); }, "eq", "[['Ledger DB', 'Payment Gateway', 'Checkout Service', 'Ledger DB']]")}});
  v.push_back({"i-policy", "Impact", "What does a change to Retention Policy affect?", {"impact.report", "Retention Policy", "5"},
    "Retention Policy constrains Ledger DB, so changing it reaches Ledger DB and everything that depends on Ledger DB, each through that constraint.",
    {C("reached", nodes, "same", "['Ledger DB', 'Payment Gateway', 'Checkout Service', 'Archive Job']"),
     C("constraints on the paths", [](const J& r) { return uniq(flat(map(at(r, "nodes"), [](const J& n) { return map(at(n, "constraints"), [](const J& c) { return at(c, "edge"); }); }))); },
       "eq", "['Retention Policy constrains Ledger DB']"),
     C("blast radius", [](const J& r) { return at(r, "blast_radius"); }, "near", "2.8")}});
  v.push_back({"i-invalid", "Impact", "What loses confidence if Ledger DB is wrong?", {"impact.invalidate", "Ledger DB"},
    "Statements about Ledger DB lose most (0.8 -> 0.64 for the constraint on it); Payment Gateway's depend on it and lose less; nothing gains.",
    {C("largest drop", [](const J& r) { return str(S(r, "affected.0.fact.text") + " " + S(r, "affected.0.before") + " -> " + S(r, "affected.0.after")); }, "eq",
       "'Retention Policy constrains Ledger DB. 0.8 -> 0.64'"),
     C("affected", [](const J& r) { return map(at(r, "affected"), [](const J& a) { return at(a, "fact.text"); }); }, "has",
       "['Payment Gateway reportedly depends on Ledger DB.', 'Error rate of Payment Gateway is 2% in EU.', 'Uptime of Ledger DB was 99% in Q3 2024.']"),
     C("statements that do not lose confidence", [](const J& r) {
        return map(filter(at(r, "affected"), [](const J& a) { return !(at(a, "after").d < at(a, "before").d); }), [](const J& a) { return at(a, "fact.text"); }); }, "eq", "[]")}});
  v.push_back({"i-relation", "Impact", "What if \"Metrics Pipeline measures Checkout Service\" is wrong?",
    {"impact.invalidate", statement_id("demo/arch", "Metrics Pipeline measures Checkout Service."), "relation"},
    "The skewed Metrics Pipeline baseline reaches the latency figure only over that measurement: without it the figure is trusted more.",
    {C("affected", [](const J& r) { return map(at(r, "affected"), [](const J& a) { return at(a, "fact.text"); }); }, "has", "[" + ARCH2Q + "]"),
     C("statements that do not gain confidence", [](const J& r) {
        return map(filter(at(r, "affected"), [](const J& a) { return !(at(a, "after").d > at(a, "before").d); }), [](const J& a) { return at(a, "fact.text"); }); }, "eq", "[]")}});

  // ---- Guardrails ----
  auto reasons = [](const char* key) { return [key](const J& r) { return map(at(r, "reasons"), [key](const J& x) { return at(x, key); }); }; };
  v.push_back({"g-latency", "Guardrails", "Why is \"" + ARCH2 + "\" trusted less than stated?", {"qualify", statement_id("demo/arch", ARCH2)},
    "The 300 ms rule on Checkout Service applies directly (x0.8); the skewed Metrics Pipeline baseline is one hop away over the measurement (x0.9); "
    "the constraint on Ledger DB two hops over a 0.6 dependency (1 - 0.2 x 0.25 x 0.6 = x0.97). 0.8 x 0.8 x 0.9 x 0.97 = 0.559.",
    {C("effective confidence", [](const J& r) { return at(r, "effective_confidence"); }, "near", "0.559"),
     C("guardrails [type, factor]", [](const J& r) { return map(at(r, "reasons"), [](const J& x) { return str(S(x, "type") + " " + S(x, "factor")); }); }, "same", "['rule 0.8', 'caveat 0.9', 'constraint 0.97']"),
     C("what they say", reasons("text"), "same", "['Checkout Service must not exceed 300 ms.', 'However, the Metrics Pipeline baseline is skewed.', 'Retention Policy constrains Ledger DB']"),
     C("the caveat comes via", [](const J& r) { return map(at(find(at(r, "reasons"), [](const J& x) { return S(x, "type") == "caveat"; }), "via"), [](const J& x) { return at(x, "edge"); }); },
       "eq", "['Metrics Pipeline measures Checkout Service']")}});
  v.push_back({"g-own", "Guardrails", "Does a constraint discount its own statement?", {"qualify", statement_id("demo/arch", "Retention Policy constrains Ledger DB.")},
    "A constraint limits what it constrains; the statement of the constraint is not limited by itself.",
    {C("guardrails", reasons("text"), "none", "['Retention Policy constrains Ledger DB']")}});
  v.push_back({"g-stale", "Guardrails", "Is \"Report Tool depends on Legacy Billing.\" discounted?", {"qualify", statement_id("demo/sre", "Report Tool depends on Legacy Billing.")},
    "Report Tool is deprecated (slo) and Legacy Billing superseded (plan): the dependency rests on stale things.",
    {C("guardrail types", reasons("type"), "has", "['stale']"), C("effective confidence", [](const J& r) { return at(r, "effective_confidence"); }, "lt", "0.8")}});

  // ---- Query ----
  auto sel = [&](const std::string& id, const std::string& q, const std::string& filter_, const std::string& why, std::vector<Check> checks) {
    v.push_back({id, "Query", q, {"select", filter_}, why, std::move(checks)});
  };
  auto rel_edges = [](const J& r) { return edges(at(r, "edges")); };
  sel("q-negative", "What do the sources deny?", "{\"polarity\":\"negative\"}", "Three denials and a prohibition (\"do not cache\"), and the three denied relations.",
      {C("statements", facts_texts, "same", "['Do not cache past 15 minutes.', 'Ledger DB no longer blocks Archive Job.', 'Checkout Service does not use Redis on iOS clients.', 'Archive Job does not depend on Payment Gateway.']"),
       C("relations", rel_edges, "same", "['Ledger DB blocks Archive Job (no_longer)', 'Checkout Service uses Redis (not)', 'Archive Job depends_on Payment Gateway (not)']")});
  sel("q-client", "What holds on iOS?", "{\"scope\":{\"client\":\"iOS\"}}", "Only review scopes a statement to iOS clients.",
      {C("statements", facts_texts, "eq", "['Checkout Service does not use Redis on iOS clients.']")});
  sel("q-region", "What holds in the EU?", "{\"scope\":{\"region\":\"EU\"}}", "Only ops scopes a figure to the EU.",
      {C("statements", facts_texts, "eq", "['Error rate of Payment Gateway is 2% in EU.']")});
  sel("q-owner", "What do owners own?", "{\"actor_role\":\"owner\"}", "Marcus owns the cache he is shipping; Team Beta owns Checkout Service, having replaced Team Alpha.",
      {C("statements", facts_texts, "eq", "['Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.']"), C("relations", rel_edges, "eq", "['Team Beta owns Checkout Service']")});
  sel("q-standard", "What invokes PCI?", "{\"standard\":\"PCI\"}", "PCI matches PCI DSS, which only the flagged rule invokes.",
      {C("statements", facts_texts, "eq", "['Security (Priya) flagged a PCI-DSS rule.']")});
  sel("q-superseded", "Which statements were superseded?", "{\"superseded\":true}", "The 450 ms figure by the update, Team Alpha's ownership by Team Beta's, and the block by its retraction.",
      {onP(C("statements and how", [](const J& r) { return map(at(r, "facts"), [](const J& f) { return str(S(f, "text") + " (" + S(f, "superseded_by.kind") + ")"); }); }, "same",
         "['Latency of Checkout Svc is 450 ms. (update)', 'Team Alpha owns Checkout Service. (owner_change)', 'Ledger DB blocks Archive Job. (retraction)']"),
         "['Latency of Checkout Svc is 450 ms. (update)', 'Uptime of Ledger DB was 99% in Q3 2024. (update)', 'Team Alpha owns Checkout Service. (owner_change)',"
         " 'Ledger DB blocks Archive Job. (retraction)']", kUptime)});
  sel("q-expired-june", "Which time windows have ended by 2025-06-30?", "{\"expired\":true,\"date\":\"2025-06-30\"}",
      "Q3 2024 ended on 2024-09-30; H1 2025 runs to 2025-06-30 inclusive; \"Q3\" without a year names no window that can end.",
      {C("statements", facts_texts, "eq", "['Uptime of Ledger DB was 99% in Q3 2024.']")});
  sel("q-expired-july", "Which time windows have ended by 2025-07-01?", "{\"expired\":true,\"date\":\"2025-07-01\"}", "By 2025-07-01 H1 2025 has ended too.",
      {C("statements", facts_texts, "same", "['Uptime of Ledger DB was 99% in Q3 2024.', 'Availability of Ledger DB was 99.5% in H1 2025.']")});
  sel("q-stale-dep", "What depends on something superseded?", "{\"stale_dependency\":true}", "Report Tool depends on Legacy Billing, which Payment Gateway supersedes.",
      {C("relations", rel_edges, "eq", "['Report Tool depends_on Legacy Billing']"), C("statements", facts_texts, "eq", "[]")});
  sel("q-as-of", "What was known as of c4 (after plan)?", "{\"as_of\":\"c4\"}",
      "Before arch's second version (c5) and org (c6): the 200 ms figure, Reporting Job's dependency and Team Alpha's ownership stood.",
      {C("statements", facts_texts, "has", "['Latency of Checkout Service is 200 ms.', 'Reporting Job depends on Ledger DB.', 'Team Alpha owns Checkout Service.']"),
       C("not yet stated", facts_texts, "none", "[" + ARCH2Q + ", 'Team Beta owns Checkout Service.', 'Do not cache past 15 minutes.']")});
  sel("q-added", "What did c7 and c8 add?", "{\"added_between\":[\"c6\",\"c8\"]}", "Everything cache (c7) and review (c8) say: neither source existed before.",
      {C("statements", facts_texts, "same", "['Do not cache past 15 minutes.', 'Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.',"
         " 'Security (Priya) flagged a PCI-DSS rule.', 'Archive Job depends on Payment Gateway.', 'Ledger DB no longer blocks Archive Job.',"
         " 'We will set the cache TTL to 30 minutes for Checkout Service.', 'The proposal was approved by Priya.', 'Checkout Service does not use Redis on iOS clients.',"
         " 'Archive Job does not depend on Payment Gateway.']")});
  sel("q-added-as-of", "What did c2 to c9 add that was already known at c4?", "{\"added_between\":[\"c1\",\"c9\"],\"as_of\":\"c4\"}",
      "ops, sre and plan (c2-c4) were added after c1 and still stand; arch's first statements were there at c1, and org came after c4.",
      {C("statements", facts_texts, "has", "['Error rate of Payment Gateway is 3%.', 'Team Alpha owns Checkout Service.']"),
       C("excluded", facts_texts, "none", "['Latency of Checkout Service is 200 ms.', 'Team Beta owns Checkout Service.', " + ARCH2Q + "]")});
  sel("q-conflict", "Which statements are in an open conflict?", "{\"has_conflict\":true}",
      "Both error rates of the open pair, both sides of the Archive Job clash, and the statement that asserts a contradiction.",
      {C("statements", facts_texts, "same", "['Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 3%.',"
         " 'Archive Job depends on Payment Gateway.', 'Archive Job does not depend on Payment Gateway.', 'Load Test Report contradicts Metrics Pipeline.']")});
  sel("q-no-rule", "Which decisions break no rule?", "{\"violates_rule\":false,\"kind\":\"decision\"}",
      "Keeping Legacy Billing and migrating Ledger DB have no figures; the cache decisions have TTLs that break, or may break, a bound.",
      {C("statements", facts_texts, "same", "['We decided to keep Legacy Billing for refunds.', 'We will migrate Ledger DB in Q3.']"),
       C("why", [](const J& r) { return uniq(flat(map(at(r, "facts"), [](const J& f) { return at(f, "why"); }))); }, "has", "['breaks no rule']")});
  sel("q-bad", "A filter with an unknown conflict status", "{\"conflict_status\":\"maybe\"}", "A bad filter is an error, not an empty answer.",
      {C("error", [](const J& r) { return at(r, "error"); }, "eq", "'conflict_status is open, resolved or context_difference'")});

  // ---- Audit ----
  v.push_back({"a-audit", "Audit", "How healthy is the knowledge?", {"audit"},
    "Three open conflicts and one context difference (above); the decision to keep Legacy Billing is about something superseded; the Q3 2024 window has ended; "
    "Report Tool depends on Legacy Billing; four rule violations; Reporting Job is only named by arch's first version; \"do not cache\" names nothing.",
    {C("counts", [](const J& r) {
        J o; o.t = 'o';
        for (auto k : {"open_conflicts", "resolved_conflicts", "context_differences", "superseded_decisions", "expired", "stale_dependencies", "rule_violations", "orphaned_entities", "ungrounded"})
          o.o.push_back({k, at(r, std::string("summary.") + k)});
        return o; }, "eq", "{ open_conflicts: 3, resolved_conflicts: 0, context_differences: 1, superseded_decisions: 1, expired: 1, stale_dependencies: 1, rule_violations: 4, orphaned_entities: 1, ungrounded: 1 }"),
     C("healthy", [](const J& r) { return at(r, "ok"); }, "eq", "false"),
     C("orphaned entities", [](const J& r) { return at(r, "orphaned_entities"); }, "eq", "['Reporting Job']"),
     C("superseded decisions", [](const J& r) { return map(at(r, "superseded_decisions"), [](const J& x) { return at(x, "fact.text"); }); }, "eq", "['We decided to keep Legacy Billing for refunds.']"),
     C("expired", [](const J& r) { return map(at(r, "expired"), [](const J& x) { return at(x, "fact.text"); }); }, "eq", "['Uptime of Ledger DB was 99% in Q3 2024.']"),
     C("ungrounded", [](const J& r) { return texts(at(r, "ungrounded")); }, "eq", "['Do not cache past 15 minutes.']"),
     C("queries", [](const J& r) { return list({at(r, "queries.open_conflicts"), at(r, "queries.rule_violations")}); }, "eq", "[{ conflict_status: 'open' }, { violates_rule: true }]")}});

  // ---- Evolution ----
  v.push_back({"d-arch", "Evolution", "What did arch's second version (c5) change?", {"diff", "c4", "c5"},
    "The latency went from 200 to \"now\" 250 ms, Payment Gateway's dependency became hedged (1 -> 0.6), Ledger DB now depends on Checkout Service and "
    "Reporting Job's dependency is gone; the 200 vs 450 ms conflict went with the 200 ms figure.",
    {C("sources changed", [](const J& r) { return at(r, "sources_changed"); }, "eq", "['demo/arch']"),
     C("modified statements", [](const J& r) { return map(at(r, "modified_claims"), [](const J& m) {
        J ch = map(filter(at(m, "changes"), [](const J& c) { return S(c, "field") != "text"; }), [](const J& c) { return str(change(c)); });
        return str(S(m, "before.text") + " -> " + S(m, "after.text") + " (" + joined(ch, ", ") + ")"); }); }, "eq",
       "['Latency of Checkout Service is 200 ms. -> Latency of Checkout Service is now 250 ms. (value 200 -> 250)']"),
     C("added relations", [](const J& r) { return edges(at(r, "added_relations")); }, "eq", "['Ledger DB depends_on Checkout Service']"),
     C("removed relations", [](const J& r) { return edges(at(r, "removed_relations")); }, "eq", "['Reporting Job depends_on Ledger DB']"),
     C("modified relations", [](const J& r) { return map(at(r, "modified_relations"), [](const J& m) {
        return str(edge(at(m, "after")) + ": " + joined(map(at(m, "changes"), [](const J& c) { return str(change(c)); }), ", ")); }); }, "eq",
       "['Payment Gateway depends_on Ledger DB: weight 1 -> 0.6']"),
     C("resolved conflicts", [](const J& r) { return map(at(r, "resolved_conflicts"), [](const J& c) { return str(pair(c)); }); }, "eq",
       "['value, direct: Latency of Checkout Service is 200 ms. | Latency of Checkout Svc is 450 ms.']")}});
  v.push_back({"d-ops", "Evolution", "What conflict did ops (c2) open?", {"diff", "c1", "c2"}, "ops said 450 ms where arch said 200 ms.",
    {C("new conflicts", [](const J& r) { return map(at(r, "new_conflicts"), [](const J& c) { return str(pair(c)); }); }, "eq",
       "['value, direct: Latency of Checkout Service is 200 ms. | Latency of Checkout Svc is 450 ms.']")}});
  J commits = list();
  for (size_t i = 0; i < kDemoCount; i++) commits.a.push_back(str("c" + std::to_string(i + 1) + " " + kDemoSources[i].ref));
  v.push_back({"d-commits", "Evolution", "Which commit changed which source?", {"commits"}, "One source version per commit, in the order stored.",
    {{"commits", [](const J& r) { return map(r, [](const J& c) { return str(S(c, "commit") + " " + joined(at(c, "sources"), ", ")); }); }, "eq", commits}}});

  // ---- Ask ----
  auto ask = [&](const std::string& id, const std::string& q, const std::string& why, std::vector<Check> checks) { v.push_back({id, "Ask", q, {"ask", q}, why, std::move(checks)}); };
  auto items = [](std::function<std::string(const J&)> f) { return [f](const J& r) { return map(at(r, "items"), [f](const J& i) { return str(f(i)); }); }; };
  ask("k-impact", "What depends on Ledger DB?", "Directly Payment Gateway; through it Checkout Service and Archive Job (see Impact).",
      {C("intent", [](const J& r) { return at(r, "intent"); }, "eq", "'impact'"), C("items", items([](const J& i) { return S(i, "entity"); }), "same", "['Payment Gateway', 'Checkout Service', 'Archive Job']"),
       C("reproduced by", [](const J& r) { return str(S(r, "query.op") + " " + S(r, "query.args.direction")); }, "eq", "'impact.report affected'")});
  ask("k-deps", "What does Checkout Service depend on?", "Payment Gateway, and through it Ledger DB.",
      {C("items", items([](const J& i) { return S(i, "entity") + " (" + S(i, "depth") + ")"; }), "eq", "['Payment Gateway (1)', 'Ledger DB (2)']")});
  ask("k-owner", "Who owns Checkout Service?", "Team Beta (org) replaced Team Alpha (plan) as its owner.",
      {C("owners", items([](const J& i) { return S(i, "name"); }), "has", "['Team Beta']"), C("not owners", items([](const J& i) { return S(i, "name"); }), "none", "['Team Alpha']")});
  ask("k-approver", "Who approved the proposal?", "review: \"The proposal was approved by Priya.\"",
      {C("items", items([](const J& i) { return S(i, "name") + " (" + S(i, "role") + ")"; }), "eq", "['Priya (approver)']")});
  ask("k-flagged", "Who flagged the PCI rule?", "cache: \"Security (Priya) flagged a PCI-DSS rule.\"",
      {C("items", items([](const J& i) { return S(i, "name") + " (" + S(i, "role") + ")"; }), "eq", "['Priya (flagged_by)']")});
  ask("k-conflicts", "Any conflicts?", "The three open conflicts; the EU and US rates are named as a difference of context, not a contradiction.",
      {C("items", items([](const J& i) { return S(i, "type") + " " + S(i, "status"); }), "same", "['scope_overlap open', 'direct open', 'asserted open']"),
       C("answer", [](const J& r) { return at(r, "answer"); }, "has", "['differ by context (region EU vs US)', 'Load Test Report is asserted to contradict Metrics Pipeline']")});
  ask("k-stale", "What is stale?", "The four overrides (see Supersession), and Report Tool, which slo deprecates.",
      {onP(C("kinds", items([](const J& i) { return S(i, "kind"); }), "same", "['explicit', 'update', 'retraction', 'owner_change']"),
           "['explicit', 'update', 'update', 'retraction', 'owner_change']", kUptime),
       C("answer", [](const J& r) { return at(r, "answer"); }, "has", "['Deprecated: \"Report Tool is deprecated.\"', '(450 -> 250)']")});
  ask("k-rules", "Which statements violate a rule?", "Two definite and two possible (see Rule bounds).",
      {C("certainty", [](const J& r) { J c = map(at(r, "items"), [](const J& i) { return at(i, "certainty"); }); std::sort(c.a.begin(), c.a.end(), [](const J& a, const J& b) { return a.s < b.s; }); return c; },
         "eq", "['definite', 'definite', 'possible', 'possible']")});
  ask("k-trust", "Can I trust Checkout Service?",
      "The current latency figure is discounted to 0.559 (see Guardrails); the 450 ms figure and Team Alpha's ownership were replaced, so they come last, marked superseded.",
      {C("superseded, listed last", [](const J& r) {
         J o = list(); const auto& it = at(r, "items").a;
         for (size_t i = it.size() >= 2 ? it.size() - 2 : 0; i < it.size(); i++) o.a.push_back(str(S(it[i], "text") + " (" + S(it[i], "superseded_by.kind") + ")"));
         return o; }, "same", "['Latency of Checkout Svc is 450 ms. (update)', 'Team Alpha owns Checkout Service. (owner_change)']"),
       C("current latency", [](const J& r) { return at(find(at(r, "items"), [](const J& i) { return S(i, "text") == ARCH2; }), "effective_confidence"); }, "near", "0.559"),
       C("answer", [](const J& r) { return at(r, "answer"); }, "has", "['superseded (update 450 -> 250)']")});
  ask("k-history", "What changed in demo/arch?", "As in Evolution: the latency was modified (200 -> 250), the Payment Gateway dependency hedged, Reporting Job's dropped.",
      {C("answer", [](const J& r) { return at(r, "answer"); }, "has", "['modified [Latency of Checkout Service is 200 ms. -> Latency of Checkout Service is now 250 ms. (value 200 -> 250)',"
         " 'Payment Gateway depends_on Ledger DB (weight 1 -> 0.6)', 'Ledger DB depends_on Checkout Service', 'Reporting Job depends_on Ledger DB']"),
       C("changes", items([](const J& i) { return S(i, "commit") + ": " + S(i, "modified") + " modified"; }), "eq", "['c5: 2 modified']")});
  ask("k-pg-conflicts", "What conflicts exist about Payment Gateway?", "The error rates, and the clash over whether Archive Job depends on it.",
      {C("items", items([](const J& i) { return S(i, "type") + " " + S(i, "status"); }), "same", "['scope_overlap open', 'direct open']")});
  // Paraphrases: other words for the same question get the same answer.
  auto impacted = C("items", items([](const J& i) { return S(i, "entity"); }), "same", "['Payment Gateway', 'Checkout Service', 'Archive Job']");
  auto by_impact = C("reproduced by", [](const J& r) { return str(S(r, "query.op") + " " + S(r, "query.args.entity")); }, "eq", "'impact.report Ledger DB'");
  ask("k-impact-down", "What breaks if Ledger DB goes down?", "The same question as \"What depends on Ledger DB?\": Ledger DB going down affects what depends on it.", {impacted, by_impact});
  ask("k-impact-failing", "Impact of Ledger DB failing", "The same question again, without a verb to ask it.", {impacted, by_impact});
  // A hypothesis checked against the rules: the figure the question names, in the rule's base unit.
  auto verdicts = [](const J& r) { return map(at(r, "items"), [](const J& i) { return str(S(i, "verdict") + (S(i, "certainty") == "undefined" ? "" : " (" + S(i, "certainty") + ")") + ": " + S(i, "rule.text")); }); };
  ask("k-ttl-can", "Can we cache guest risk scores for 30m?", "30 minutes is 1800 s; cache says \"Do not cache past 15 minutes\" (at most 900 s): it breaks the rule, definitely.",
      {C("intent", [](const J& r) { return at(r, "intent"); }, "eq", "'rule_check'"), C("verdicts", verdicts, "eq", "['breaks (definite): Do not cache past 15 minutes.']"),
       C("checked as", [](const J& r) { return at(r, "query.args.statement"); }, "eq", "'We cache guest risk scores for 30m.'")});
  ask("k-ttl-violate", "Does a 30-minute cache TTL violate any rule?", "The same figure asked another way: the same rule, broken the same way.",
      {C("verdicts", verdicts, "eq", "['breaks (definite): Do not cache past 15 minutes.']"), C("answer", [](const J& r) { return at(r, "answer"); }, "has", "['No:', '(allowed <= 900 s)']")});
  ask("k-ttl-ok", "Can we cache guest risk scores for 10 minutes?", "600 s is within the 900 s the rule allows.",
      {C("verdicts", verdicts, "eq", "['holds: Do not cache past 15 minutes.']"), C("answer", [](const J& r) { return at(r, "answer"); }, "has", "['Yes:']")});
  // Compound questions: impact (what it relies on), conflicts and guardrails together.
  auto decisions = C("decisions", items([](const J& i) { return S(i, "text"); }), "same",
                     "['Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.', 'We will set the cache TTL to 30 minutes for Checkout Service.']");
  auto because = [](const J& r) { return uniq(flat(map(at(r, "items"), [](const J& i) { return map(at(i, "because"), [](const J& b) { return str(S(b, "entity") + ": " + S(b, "condition")); }); }))); };
  ask("k-compound", "Which active decisions on Checkout Service rely on a source with an open conflict or skewed baseline?",
      "Both cache decisions are about Checkout Service, which depends on Payment Gateway (its error rates conflict) and is measured by Metrics Pipeline "
      "(its baseline is skewed, and Load Test Report contradicts it).",
      {C("intent", [](const J& r) { return at(r, "intent"); }, "eq", "'compound'"), decisions,
       C("because", because, "same", "['Payment Gateway: open conflict', 'Metrics Pipeline: caveat', 'Metrics Pipeline: open conflict']"),
       C("ops", [](const J& r) { return map(at(r, "plan.ops"), [](const J& o) { return at(o, "op"); }); }, "eq", "['select', 'traverse', 'select', 'select', 'select']")});
  ask("k-compound-and", "Which decisions on Checkout Service rely on a source with an open conflict and a skewed baseline?",
      "Both conditions at once: only Metrics Pipeline has an open conflict and the skewed-baseline caveat.",
      {decisions, C("because", because, "same", "['Metrics Pipeline: caveat', 'Metrics Pipeline: open conflict']")});
  ask("k-compound-not", "Which decisions on Checkout Service do not rely on anything with an open conflict?",
      "Negated: none, since Payment Gateway and Metrics Pipeline both have open conflicts.",
      {C("items", [](const J& r) { return at(r, "items"); }, "eq", "[]"), C("answer", [](const J& r) { return at(r, "answer"); }, "has", "['None:', 'Payment Gateway', 'Metrics Pipeline']")});

  // ---- Counterfactual: a hypothesis on a fork of the store, and the merge gate it meets ----
  auto cf = [&](const std::string& id, const std::string& preset, const std::string& q, const std::string& why, std::vector<Check> checks) {
    v.push_back({id, "Counterfactual", q, {"counterfactual", "preset:" + preset}, why, std::move(checks)});
  };
  auto gate = [](const std::string& want) { return C("merge gate", [](const J& r) { return at(r, "mergeable"); }, "eq", want); };
  auto kinds = [](const char* k) { return [k](const J& r) { return map(at(r, k), [](const J& x) { return at(x, "type"); }); }; };
  cf("cf-fix", "cache-ttl-10m", "What if review sets the TTL to 10 minutes?",
     "The review's 30-minute TTL is the definite breach of \"Do not cache past 15 minutes\"; at 10 minutes (600 s) it holds, and nothing new breaks.",
     {gate("true"), C("introduced", kinds("introduced"), "eq", "[]"), C("resolved", kinds("resolved"), "eq", "['rule_violation']"),
      C("resolved statement", [](const J& r) { return at(r, "resolved.0.statement.text"); }, "eq", "'We will set the cache TTL to 30 minutes for Checkout Service.'")});
  cf("cf-breach", "cache-ttl-30m", "What if Marcus ships a 30-minute cache?",
     "1800 s is past the 900 s the rule allows: a new definite breach, so the gate blocks the merge; the review's breach stays.",
     {gate("false"), C("introduced", kinds("introduced"), "eq", "['rule_violation']"), C("resolved", kinds("resolved"), "eq", "[]"),
      C("breaking statement", [](const J& r) { return at(r, "introduced.0.statement.text"); }, "eq", "'Decision: Marcus is shipping a 30-minute Redis cache for Checkout Service.'")});
  cf("cf-cycle", "billing-cycle", "What if Legacy Billing depends on Report Tool?",
     "Report Tool depends on Legacy Billing (sre), so this closes a cycle; and slo deprecates Report Tool, so it is a dependency on something stale.",
     {gate("false"), C("introduced", kinds("introduced"), "same", "['cycle', 'depends_on_stale']"),
      C("cycle", [](const J& r) { return at(find(at(r, "introduced"), [](const J& x) { return S(x, "type") == "cycle"; }), "entities"); }, "eq", "['Legacy Billing', 'Report Tool']")});
  cf("cf-caveat", "retract-skew", "What if ops drops the skewed-baseline caveat?",
     "A caveat is no violation: dropping it introduces and resolves nothing (the figures it discounted only gain confidence).",
     {gate("true"), C("introduced", kinds("introduced"), "eq", "[]"), C("resolved", kinds("resolved"), "eq", "[]"),
      C("change", [](const J& r) { return at(r, "change"); }, "has", "['removed', 'baseline is skewed']")});
  cf("cf-resolve", "scope-error-rate", "What if sre's 3% error rate is for APAC?",
     "ops says 2% in EU, sre an unscoped 3% that may cover EU too: an open scope-overlap conflict. 3% in APAC differs from EU by region, so the conflict resolves and nothing new is introduced.",
     {gate("true"), C("introduced", kinds("introduced"), "eq", "[]"), C("resolved", kinds("resolved"), "eq", "['conflict']"),
      C("resolved conflict", [](const J& r) { return at(r, "resolved.0.conflict_type"); }, "eq", "'scope_overlap'")});
  cf("cf-ttft", "ttft-breach", "What if the p99 TTFT of Llama Server is 270 ms?",
     "The budget caps the p99 TTFT at 250 ms (0.25 s); 270 ms is past it, a definite breach the merge gate blocks. At 230 ms it only ran short of the 20% headroom.",
     {gate("false"), C("introduced", kinds("introduced"), "eq", "['rule_violation']"),
      C("broken budget", [](const J& r) { return at(r, "introduced.0.rule.text"); }, "eq", "'The p99 TTFT budget for Llama Server is 250 ms with 20% headroom.'")});
  cf("cf-loop", "router-loop", "What if Router Model is trained on its own logs?",
     "Router Model feeds Router Logs and Router Logs feed Router Model, with no retraining cadence or model version: an unbounded adaptation loop, which blocks the merge. "
     "The nightly Llama Server loop was healthy and stays so.",
     {gate("false"), C("introduced", [](const J& r) { return map(at(r, "introduced"), [](const J& x) { return str(S(x, "type") + " " + S(x, "status")); }); }, "eq", "['feedback_loop unbounded']"),
      C("loop", [](const J& r) { return at(r, "introduced.0.entities"); }, "eq", "['Router Logs', 'Router Model']")});

  // ---- Language: .syn programs checked on the demo, nothing stored (src/synlang.cpp) ----
  auto sy = [&](const std::string& id, const std::string& question, const std::string& text, const std::string& why, std::vector<Check> checks) {
    std::map<std::string, std::string> latest;  // what a what-if's edit edits: each demo source as it stands
    for (size_t i = 0; i < kDemoCount; i++) latest[kDemoSources[i].ref] = kDemoSources[i].text;
    std::string src = "{";
    for (auto& kv : latest) src += (src.size() > 1 ? "," : "") + q(kv.first) + ":" + q(kv.second);
    v.push_back({id, "Language", question, {"syn.check", "{\"text\":" + q(text) + ",\"sources\":" + src + "}}"}, why, std::move(checks)});
  };
  sy("syn-cap", "Written as .syn, what would a 20-minute cap on Checkout Service's cache TTL break?", "rule cache_TTL(\"Checkout Service\") <= 20 minutes\n",
     "The line reads \"Cache TTL of Checkout Service must not exceed 20 minutes.\" (1200 s). The review's 30-minute TTL (1800 s) is past it: a definite "
     "breach, so the merge gate would block the program. Marcus's 10-minute cache (600 s) is within it.",
     {C("reading", [](const J& r) { return at(r, "statements.0.reading"); }, "eq", "'Cache TTL of Checkout Service must not exceed 20 minutes.'"),
      C("merge gate", [](const J& r) { return at(r, "program.mergeable"); }, "eq", "false"),
      C("breaks", [](const J& r) { return map(at(r, "rules.0.breaks"), [](const J& b) { return str(S(b, "certainty") + ": " + S(b, "statement.text")); }); }, "eq",
        "['definite: We will set the cache TTL to 30 minutes for Checkout Service.']"),
      C("holds", [](const J& r) { return map(at(r, "rules.0.holds"), [](const J& b) { return at(b, "statement.text"); }); }, "eq",
        "['Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service.']")});
  {
    std::string all = "program hypotheses\n";
    for (auto& p : kPresets) all += "whatif " + syn_word(p.id) + " " + syn_quote(p.label) + "\n  edit " + syn_word(p.ref) + " " + syn_quote(p.from) + " -> " + syn_quote(p.to) + "\n";
    sy("syn-hypotheses", "Written as .syn what-ifs, which of the one-click hypotheses would the merge gate block?", all,
       "Each what-if edits its demo source on a fork of its own, as the counterfactual cases above do: the 30-minute cache, the billing cycle, the 270 ms "
       "TTFT and the router's own-logs loop each bring in a blocking finding; the 10-minute TTL, the dropped caveat and the APAC scope bring in none.",
       {C("verdicts", [](const J& r) { return map(at(r, "results.whatifs"), [](const J& w) { return str(S(w, "name") + (at(w, "mergeable").d ? " mergeable" : " blocked")); }); }, "eq",
          "['cache-ttl-30m blocked', 'cache-ttl-10m mergeable', 'retract-skew mergeable', 'billing-cycle blocked', 'ttft-breach blocked', 'router-loop blocked', 'scope-error-rate mergeable']")});
  }

  // ---- Inference: budgets, phases, trade-offs, cached state and loops, in the "inference" workspace ----
  ex("x-budget", "The p99 TTFT budget for Llama Server is 250 ms with 20% headroom.",
     "A budget is a rule with its kind (a cap), metric, statistic and the margin it asks to keep; TTFT is a prefill figure.",
     {C("modality", [](const J& r) { return at(first(r), "modality"); }, "eq", "'rule'"),
      C("budget", [](const J& r) { return at(first(r), "budget"); }, "eq", "{ kind: 'cap', metric: 'ttft', stat: 'p99', margin_pct: 20, quantity: '250 ms' }"),
      C("phase", [](const J& r) { return at(first(r), "scope.phase"); }, "eq", "'prefill'")});
  ex("x-tradeoff", "Router Model uses INT4 quantization, which degrades accuracy on long prompts.",
     "An optimization with the fidelity it states (degraded; quantization's default is unknown), what it affects, and a long-context regime.",
     {C("tradeoff", [](const J& r) { return at(first(r), "tradeoff"); }, "eq",
        "{ optimizations: ['quantization'], fidelity_impact: 'degraded', fidelity_basis: 'stated', affects: ['quality'] }"),
      C("regime", [](const J& r) { return at(first(r), "scope.regime"); }, "eq", "'long_context'")});
  ex("x-evidence", "Speculative decoding doubles decode throughput of Llama Server on a public benchmark.",
     "A gain claim says what it rests on: a public benchmark, not an eval on this workload. Speculative decoding does not change outputs (lossless by default).",
     {C("evidence", [](const J& r) { return at(first(r), "evidence"); }, "eq", "{ kind: 'public_benchmark', claim: 'gain' }"),
      C("fidelity", [](const J& r) { return at(first(r), "tradeoff.fidelity_impact"); }, "eq", "'lossless'")});
  ex("x-reuse", "Chat API reuses the KV cache of Llama Server when the model version matches.",
     "Reused state is a relation with the conditions it holds under: here the model version must match.",
     {C("relations", rels, "eq", "['chat-api reuses_state_from llama-server']"),
      C("match", [](const J& r) { return at(r, "relationships.0.match"); }, "eq", "['model_version']")});
  auto inf = [&](const std::string& id, const std::string& q, std::vector<std::string> run, const std::string& why, std::vector<Check> checks) {
    v.push_back({id, "Inference", q, std::move(run), why, std::move(checks), "inference"});
  };
  inf("i-budgets", "Which budgets of Llama Server are at risk?", {"budgets", "Llama Server"},
      "Nothing breaks a budget, but the p99 TTFT budget is backed only by a mean (tail risk) and a p99 of 230 ms that keeps 8% of the 20% headroom it asks for; "
      "the inter-token latency figure is not a tail statistic under bursty traffic. The VRAM floor (35% of 30%) and the eval bar (0.94 of 0.92) are kept.",
      {C("status", [](const J& r) { return map(at(r, "budgets"), [](const J& b) { return str(S(b, "budget.text") + ": " + S(b, "status")); }); }, "same",
         "['The p99 TTFT budget for Llama Server is 250 ms with 20% headroom.: at_risk', 'The p99 inter-token latency budget for Llama Server is 40 ms.: at_risk',"
         " 'Llama Server must keep at least 30% VRAM headroom.: kept', 'The minimum eval score for Llama Server is 0.92.: kept']"),
       C("risks", [](const J& r) { return flat(map(at(r, "budgets"), [](const J& b) { return map(at(b, "risks"), [](const J& x) { return str(S(x, "kind") + ": " + S(x, "statement.text")); }); })); }, "same",
         "['tail_risk: Mean TTFT of Llama Server is 180 ms on online traffic.', 'low_headroom: The p99 TTFT of Llama Server is 230 ms.',"
         " 'tail_risk: Under bursty traffic, inter-token latency of Llama Server is 35 ms.']"),
       C("p99 headroom", [](const J& r) { return at(find(flat(map(at(r, "budgets"), [](const J& b) { return at(b, "risks"); })), [](const J& x) { return S(x, "kind") == "low_headroom"; }), "margin_pct"); }, "near", "8")});
  inf("i-phase", "Do the throughput figures of Llama Server contradict each other?", {"conflicts"},
      "1,200 tokens/s is decode and 9,000 tokens/s is prefill: different phases, so a context difference, not a conflict. Nothing in the workspace is open.",
      {C("conflicts", [](const J& r) { return map(r, [](const J& c) { return str(S(c, "status") + ": " + S(c, "a.text") + " | " + S(c, "b.text")); }); }, "same",
         "['context_difference: Decode throughput of Llama Server is 1,200 tokens/s on dedicated GPUs. | Prefill throughput of Llama Server is 9,000 tokens/s on dedicated GPUs.']"),
       C("how they differ", [](const J& r) { return at(r, "0.scope_diff"); }, "eq", "[{ dimension: 'phase', a: 'decode', b: 'prefill' }]")});
  inf("i-tradeoffs", "How do the optimizations interact, and do they hold the quality bars?", {"tradeoffs"},
      "Large batches compete with speculative decoding (stated); quantization reinforces batching (built in: smaller weights free VRAM for larger batches). "
      "FP8 on Llama Server has unknown fidelity, but a targeted eval of 0.94 clears its 0.92 bar; INT4 on Router Model degrades accuracy with no eval against its 0.85 bar: at risk.",
      {C("interactions", [](const J& r) { return map(at(r, "interactions"), [](const J& x) { return str(S(x, "a") + " " + S(x, "interaction") + " " + S(x, "b") + " (" + S(x, "basis") + ")"); }); }, "same",
         "['speculative_decoding competes_with batching (stated)', 'quantization reinforces batching (builtin)']"),
       C("fidelity", [](const J& r) { return map(at(r, "fidelity_risks"), [](const J& x) { return str(S(x, "verdict") + ": " + S(x, "statement.text")); }); }, "same",
         "['verified: Llama Server uses FP8 quantization, which cuts VRAM by 40% on our workload.', 'at_risk: Router Model uses INT4 quantization, which degrades accuracy on long prompts.']"),
       C("verified by", [](const J& r) { return at(find(at(r, "fidelity_risks"), [](const J& x) { return S(x, "verdict") == "verified"; }), "evaluated_by.text"); }, "eq",
         "'Eval score of Llama Server is 0.94 on our targeted eval.'")});
  inf("i-evidence", "How far can the speculative decoding gain be trusted?", {"qualify", statement_id("infer/optim", "Speculative decoding doubles decode throughput of Llama Server on a public benchmark.")},
      "A gain resting on a public benchmark, not a targeted eval, is discounted (x 0.9): 0.8 -> 0.72.",
      {C("reasons", [](const J& r) { return map(at(r, "reasons"), [](const J& x) { return at(x, "type"); }); }, "eq", "['evidence']"),
       C("effective confidence", [](const J& r) { return at(r, "effective_confidence"); }, "near", "0.72")});
  inf("i-caches", "Which cached state is still valid after the upgrade to model version 2.1?", {"caches"},
      "Chat API reuses Llama Server's KV cache only while the model version matches, and 2.0 -> 2.1 changed it: a miss. Search API's prefix cache depends on the system prompt, "
      "which did not change: a hit. Summary Service reuses Chat API's state, so it is derived from invalidated state: a miss.",
      {C("status", [](const J& r) { return map(at(r, "caches"), [](const J& c) { return str(S(c, "consumer") + " <- " + S(c, "source") + ": " + S(c, "status")); }); }, "same",
         "['Chat API <- Llama Server: miss', 'Search API <- Llama Server: hit', 'Summary Service <- Chat API: miss']"),
       C("the change that misses Chat API's cache", [](const J& r) -> J {
           for (auto& c : at(r, "caches").a) if (S(c, "consumer") == "Chat API") return at(c, "changes.0.change");
           return J();
         }, "eq", "'\"Llama Server runs model version 2.0.\" -> \"Llama Server now runs model version 2.1.\"'")});
  inf("i-loops", "Is the feedback from Llama Server's traces healthy?", {"loops"},
      "Llama Server feeds Trace Store, which feeds Eval Pipeline, which retrains Llama Server nightly: a versioned adaptation loop, not a circular dependency.",
      {C("loops", [](const J& r) { return map(at(r, "loops"), [](const J& l) { return str(S(l, "kind") + " " + S(l, "status") + ": " + S(l, "explanation")); }); }, "eq",
         "['adaptation_loop healthy: feedback loop: Eval Pipeline -> Llama Server -> Trace Store -> Eval Pipeline']")});
  // Ask, routed to the same answers: budgets, trade-offs, cached state and loops, each with its reproducing op.
  auto iask = [&](const std::string& id, const std::string& q, const std::string& why, std::vector<Check> checks) { inf(id, q, {"ask", q}, why, std::move(checks)); };
  auto routed = [](const std::string& intent) { return C("intent and op", [](const J& r) { return list({at(r, "intent"), at(r, "query.op")}); }, "eq", "['" + intent + "', '" + intent + "']"); };
  iask("i-ask-budgets", "Which budgets of Llama Server are at risk?", "As in budgets: the TTFT and inter-token budgets are at risk, the VRAM floor and the eval bar kept.",
       {routed("budgets"), C("status", [](const J& r) { return map(at(r, "items"), [](const J& i) { return str(S(i, "metric") + " " + S(i, "status")); }); }, "same",
                             "['ttft at_risk', 'itl at_risk', 'headroom kept', 'quality kept']"),
        C("answer", [](const J& r) { return at(r, "answer"); }, "has", "['0 broken, 2 at risk, 2 kept', 'with 8% headroom; the budget asks for 20%']")});
  iask("i-ask-quality", "Does Router Model meet its quality bar?",
       "Nothing measures Router Model's eval score, but its INT4 quantization degrades accuracy and no targeted eval shows the 0.85 bar holds: the bar is at risk.",
       {routed("budgets"), C("risks", [](const J& r) { return map(at(r, "items.0.risks"), [](const J& x) { return str(S(x, "kind") + ": " + S(x, "statement.text")); }); }, "eq",
                             "['fidelity: Router Model uses INT4 quantization, which degrades accuracy on long prompts.']")});
  iask("i-ask-tradeoffs", "How do the optimizations interact?", "As in tradeoffs: one competing pair (stated), one reinforcing (built in), FP8 verified, INT4 at risk.",
       {routed("tradeoffs"), C("items", [](const J& r) { return map(at(r, "items"), [](const J& i) {
          return str(S(i, "type") == "interaction" ? S(i, "a") + " " + S(i, "interaction") + " " + S(i, "b") : S(i, "verdict") + ": " + S(i, "statement.text")); }); }, "same",
          "['speculative_decoding competes_with batching', 'quantization reinforces batching', 'verified: Llama Server uses FP8 quantization, which cuts VRAM by 40% on our workload.',"
          " 'at_risk: Router Model uses INT4 quantization, which degrades accuracy on long prompts.']")});
  iask("i-ask-caches", "Which cached state is still valid after the upgrade?", "As in caches: only Search API's prefix cache survives the model upgrade.",
       {routed("caches"), C("status", [](const J& r) { return map(at(r, "items"), [](const J& i) { return str(S(i, "consumer") + ": " + S(i, "status")); }); }, "same",
                            "['Chat API: miss', 'Search API: hit', 'Summary Service: miss']"),
        C("answer", [](const J& r) { return at(r, "answer"); }, "has", "['1 hit, 2 miss', 'while the model version matches']")});
  iask("i-ask-loops", "Is the feedback loop healthy?", "As in loops: the nightly retraining loop is versioned, so healthy.",
       {routed("loops"), C("items", [](const J& r) { return map(at(r, "items"), [](const J& i) { return str(S(i, "status") + ": " + S(i, "loop")); }); }, "eq",
                           "['healthy: Eval Pipeline -> Llama Server -> Trace Store -> Eval Pipeline']")});
  v.push_back({"g-graph", "Impact", "What does Ledger DB's neighbourhood look like?", {"graph", "Ledger DB", "2"},
    "Two hops around Ledger DB. Its impact walk's critical path runs back through the hedged \"reportedly\" dependency (0.6) to Checkout Service; "
    "review retracted the blocks relation, Team Beta's ownership replaced Team Alpha's, and the Redis and Archive Job denials are drawn as denials, not walked.",
    {C("critical path", [](const J& r) { return map(filter(at(r, "edges"), [](const J& e) { return S(e, "critical") == "true"; }), [](const J& e) { return at(e, "text"); }); }, "same",
       "['Checkout Service depends_on Payment Gateway', 'Payment Gateway depends_on Ledger DB']"),
     C("not current", [](const J& r) { return map(filter(at(r, "edges"), [](const J& e) { return S(e, "status") != "active" && S(e, "status") != "hedged"; }), [](const J& e) { return str(S(e, "status") + ": " + S(e, "text")); }); }, "same",
       "['retracted: Ledger DB blocks Archive Job', 'superseded: Team Alpha owns Checkout Service', 'denied: Checkout Service not uses Redis', 'denied: Archive Job not depends_on Payment Gateway']"),
     C("affected", [](const J& r) { return map(filter(at(r, "nodes"), [](const J& n) { return S(n, "role") == "affected"; }), [](const J& n) { return str(S(n, "name") + " " + S(n, "strength")); }); }, "same",
       "['Archive Job 0.6', 'Payment Gateway 0.6', 'Checkout Service 0.6']")}, ""});
  inf("i-audit", "What does an audit of the inference workspace find?", {"audit"},
      "Three budget risks, two stale caches, two trade-off risks (the competing optimizations and the INT4 quality bar), no unhealthy loop. None of these blocks a merge, so it is ok; "
      "the engineering notes in main are not part of it.",
      {C("ok", [](const J& r) { return at(r, "ok"); }, "eq", "true"),
       C("counts", [](const J& r) { J o = list(); for (auto k : {"statements", "budget_risks", "stale_caches", "tradeoff_risks", "feedback_loops", "open_conflicts"}) o.a.push_back(at(r, std::string("summary.") + k)); return o; },
         "eq", "[25, 3, 2, 2, 0, 0]")});

  // ---- QPU: circuits on 2^n = exp(n ln 2), fused and checked ----
  auto cq = [&](const std::string& id, const std::string& q, std::vector<std::string> run, const std::string& why, std::vector<Check> checks) {
    v.push_back({id, "QPU", q, std::move(run), why, std::move(checks)});
  };
  auto field = [](const char* k) { return [k](const J& r) { return at(r, k); }; };
  auto both = [](const J& r) { return list({at(r, "pass.f64"), at(r, "pass.f32")}); };
  cq("q-pow2-integer", "Does the phase circuit for alpha = 45 on 6 qubits read out 45?", {"qpu.run", "{\"circuit\":\"pow2_phase\",\"n\":6,\"alpha\":\"45\",\"timings\":false}"},
     "A phase pi*45*exp(-j ln 2) on qubit j, then the inverse QFT (controlled phases -pi*exp(-(j-m) ln 2)): an integer alpha reads out as the basis state |45> "
     "with probability 1. Fused, the 33 gates are one shared-memory tile.",
     {C("peak", field("peak"), "eq", "45"), C("probability", field("peak_probability"), "eq", "1"), C("[f64, f32] within tolerance", both, "eq", "[true, true]"),
      C("[raw gates, fused steps]", [](const J& r) { return list({at(r, "raw_gates"), at(r, "fused_steps")}); }, "eq", "[33, 1]"),
      C("exact parameters intact", field("exact_params_intact"), "eq", "true")});
  cq("q-pow2-scale", "What does the block-encoded scale 2^(-3/2) leave on the ancilla?", {"qpu.run", "{\"circuit\":\"pow2_scale\",\"n\":8,\"alpha\":\"3/2\",\"timings\":false}"},
     "Ry(2*acos(exp(-1.5*ln 2))) on the ancilla block-encodes 2^(-3/2): P(ancilla = 0) = exp(-3 ln 2) = 1/8, every amplitude there exp(-(4 + 1.5) ln 2).",
     {C("P(ancilla = 0)", field("p_ancilla0"), "eq", "0.125"), C("[f64, f32] within tolerance", both, "eq", "[true, true]")});
  cq("q-program", "Do the demo program's sources run as one fused batch within tolerance?", {"qpu.run", "{\"circuit\":\"program\",\"program\":\"demo\",\"n\":10,\"batch\":0,\"timings\":false}"},
     "Each source register's multivector as multi-controlled phases between Hadamard layers: 16 circuits in one batch, fused to fewer passes than gates, checked "
     "against a fast Walsh-Hadamard transform (f64) and the GPU plan's f32 emulation.",
     {C("batch", field("batch"), "eq", "16"), C("[f64, f32] within tolerance", both, "eq", "[true, true]"),
      C("fewer passes than gates", [](const J& r) { J b; b.t = 'b'; b.d = at(r, "fused_steps").d < at(r, "raw_gates").d; return b; }, "eq", "true")});

  // ---- QPU reasoning: the passes in the QPU space (src/qreason.cpp) ----
  auto cr = [&](const std::string& id, const std::string& q, std::vector<std::string> run, const std::string& why, std::vector<Check> checks) {
    v.push_back({id, "QPU reasoning", q, std::move(run), why, std::move(checks)});
  };
  auto yes = [](bool b) { J j; j.t = 'b'; j.d = b; return j; };
  auto decided = [yes](const char* k) { return [k, yes](const J& r) { return yes(at(r, std::string("decisions.") + k).d > 0); }; };
  auto in_answer = [](const J& r) { return at(r, "answer"); };
  cr("qr-parity", "Does every reasoning pass answer the same in the QPU space?", {"qpu.reason", "{\"timings\":false,\"citations\":0}"},
     "Each decision (update or conflict, conflict type, status, retraction, owner change, delta, rule gate, bound, branch finding) is read off a kernel "
     "circuit's decoded output, and confidences and path strengths off amplitudes: ten passes, every op byte for byte the classical reasoner's.",
     {C("parity", field("parity.all"), "eq", "true"), C("[passes, agreeing]", [](const J& r) { return list({at(r, "parity.passes"), at(r, "parity.passes_agree")}); }, "eq", "[10, 10]"),
      C("tables exact", field("tables_exact"), "eq", "true"), C("batches exact", field("batches_exact"), "eq", "true"), C("backend", field("backend"), "eq", "'cpu-fallback'"),
      C("guardrail products within 1e-11", field("guard.within_tolerance"), "eq", "true"), C("rounded confidences that differ", field("guard.rounded_differ"), "eq", "0"),
      C("path strengths within 1e-11", field("paths.within_tolerance"), "eq", "true")});
  cr("qr-conflicts", "In the QPU space, which statements contradict each other?", {"qpu.reason", "{\"op\":\"conflicts\"}"},
     "The pair kernel tells updates from conflicts, the classify kernel types them and the status kernel says which are open: the same three open "
     "conflicts and one context difference as the classical scan.",
     {C("parity", field("parity"), "eq", "true"), C("pair and classify kernels decided", [decided](const J& r) { return list({decided("pair")(r), decided("classify")(r), decided("status")(r)}); }, "eq", "[true, true, true]"),
      C("open", [in_answer](const J& r) { return map(filter(in_answer(r), [](const J& c) { return S(c, "status") == "open"; }), [](const J& c) { return str(pair(c)); }); }, "same",
        "['value, scope_overlap: Error rate of Payment Gateway is 2% in EU. | Error rate of Payment Gateway is 3%.',"
        " 'polarity, direct: Archive Job depends on Payment Gateway. | Archive Job does not depend on Payment Gateway.', 'asserted: Load Test Report contradicts Metrics Pipeline']")});
  cr("qr-violations", "In the QPU space, which figures break a rule?", {"qpu.reason", "{\"op\":\"rule_violations\"}"},
     "The gate kernel says which rules bind which statements and the bound kernel compares comparators and the order of the figures: the same definite and "
     "possible violations as the classical check.",
     {C("parity", field("parity"), "eq", "true"), C("gate and bound kernels decided", [decided](const J& r) { return list({decided("gate")(r), decided("bound")(r)}); }, "eq", "[true, true]"),
      C("definite", [in_answer](const J& r) { return map(filter(at(in_answer(r), "violations"), [](const J& x) { return S(x, "certainty") == "definite"; }), [](const J& x) { return str(S(x, "statement.text") + " / " + S(x, "rule.text")); }); }, "has",
        "['We will set the cache TTL to 30 minutes for Checkout Service. / Do not cache past 15 minutes.', 'Availability of Ledger DB was 99.5% in H1 2025. / Availability of Ledger DB must be at least 99.9%.']")});
  cr("qr-cite", "Which register does a breach of the 300 ms rule cite, found in the QPU space?", {"qpu.reason", "{\"timings\":false,\"passes\":\"rule_bounds\",\"citations\":6}"},
     "Each side of a finding cites the register of its source at its version (register id, commit, source, its SHA-1, line, offset, length) and a rule's bound as "
     "written; every cited register's statement table states the statement.",
     {C("rule bound [comparator, value, unit, base, base unit]", [](const J& r) {
        for (auto& c : at(r, "citations").a)
          for (auto& x : at(c, "cites").a)
            if (S(x, "text") == "Checkout Service must not exceed 300 ms.")
              return list({at(x, "register.bounds.0.comparator"), at(x, "register.bounds.0.value"), at(x, "register.bounds.0.unit"), at(x, "register.bounds.0.base"), at(x, "register.bounds.0.base_unit")});
        return J(); }, "eq", "['<=', 300, 'ms', 0.3, 's']"),
      C("cited sides all verified", field("provenance.all_verified"), "eq", "true"),
      C("rule bounds pass agrees", field("passes.0.parity"), "eq", "true")});
  cr("qr-counterfactual", "In the QPU space, would merging a 30-minute cache pass the gate?", {"qpu.reason", "{\"op\":\"counterfactual\",\"arg\":\"preset:cache-ttl-30m\"}"},
     "Main and the branch are judged in one space by the cf kernel: the branch introduces a definite breach of \"do not cache past 15 minutes\", so the gate stays closed.",
     {C("parity", field("parity"), "eq", "true"), C("mergeable", [in_answer](const J& r) { return at(in_answer(r), "mergeable"); }, "eq", "false"),
      C("introduced", [in_answer](const J& r) { return map(at(in_answer(r), "introduced"), [](const J& x) { return at(x, "type"); }); }, "eq", "['rule_violation']"),
      C("cf kernel decided", decided("cf"), "eq", "true")});
  cr("qr-invalidate", "In the QPU space, what loses confidence if Ledger DB is wrong?", {"qpu.reason", "{\"op\":\"impact.invalidate\",\"arg\":\"Ledger DB\"}"},
     "Confidences before and after are amplitudes of product states (a qubit for the confidence and one per guardrail discount, 0.2·exp(−h ln 2)·s for one "
     "inherited over h hops): the same statements lose the same confidence.",
     {C("parity", field("parity"), "eq", "true"), C("products read off amplitudes", [yes](const J& r) { return yes(at(r, "products.guard").d > 0); }, "eq", "true")});
  cr("qr-kernel-bound", "How big is the rule-bound kernel as a circuit?", {"qpu.reason", "{\"timings\":false,\"passes\":\"rule_bounds\",\"citations\":0}"},
     "11 input qubits (two comparators, two denials, the order of the figures, whether both say what they measure) and 3 outputs: one table run evaluates all "
     "2,048 patterns at once, decoded without a mismatch; the fuser turns its gates into a few passes.",
     {C("[qubits, patterns, mismatches f64, mismatches f32]", [](const J& r) {
        const J k = find(at(r, "kernels"), [](const J& x) { return S(x, "kernel") == "bound"; });
        return list({at(k, "qubits"), at(k, "table.patterns"), at(k, "table.mismatches_f64"), at(k, "table.mismatches_f32")}); }, "eq", "[14, 2048, 0, 0]"),
      C("fewer passes than gates", [yes](const J& r) {
        const J k = find(at(r, "kernels"), [](const J& x) { return S(x, "kernel") == "bound"; });
        return yes(at(k, "table.run.fused_steps").d * 4 < at(k, "table.run.raw_gates").d); }, "eq", "true")});

  // ---- QPU pipeline: every pass in one plan, one upload and one compact readback (src/qpipe.cpp) ----
  auto cp = [&](const std::string& id, const std::string& q, const std::string& spec, const std::string& why, std::vector<Check> checks) {
    v.push_back({id, "QPU pipeline", q, {"qpu.pipeline", spec}, why, std::move(checks)});
  };
  auto nums = [](std::vector<const char*> ks) { return [ks](const J& r) { J o = list(); for (auto k : ks) o.a.push_back(at(r, k)); return o; }; };
  auto flagged = [](const char* flag) {
    return [flag](const J& r) {
      return map(filter(at(r, "findings"), [flag](const J& f) { for (auto& x : at(f, "flags").a) if (x.s == flag) return true; return false; }), [](const J& f) { return at(f, "cite.text"); });
    };
  };
  const std::string GATE3 = "[mergeable, classical, preview]";
  cp("qp-plan", "Does the whole reasoning program run with one upload and one readback, and agree with the classical reasoner?", "{\"timings\":false,\"citations\":0}",
     "One plan chains the kernels' circuits, the guardrail products, the rule bounds and supersession, conflicts, impact and the gate as four compute passes of one "
     "command encoder; the masks it reads back are the classical reasoner's, flag for flag, its decision rows the truth tables', and the sparse executor agrees.",
     {C("[uploads, readbacks, mid-pipeline host syncs, compute passes]", nums({"plan.uploads", "plan.readbacks", "plan.mid_pipeline_host_syncs", "plan.compute_passes"}), "eq", "[1, 1, 0, 4]"),
      C("parity", field("parity.all"), "eq", "true"), C("masks identical to the classical reasoner", field("parity.classical.identical"), "eq", "true"),
      C("decision rows exact", field("decisions.exact"), "eq", "true"), C("plan hash read back", field("hash_match"), "eq", "true"),
      C("sparse executor agrees", field("parity.sparse.decisions_identical"), "eq", "true"), C("backend", field("backend"), "eq", "'cpu-fallback'"),
      onP(C("[supersedes, superseded, conflict, open, context difference, definite, possible, rule breached, retracted]",
        nums({"masks.supersedes", "masks.superseded", "masks.conflict", "masks.conflict_open", "masks.context_difference", "masks.breach_definite", "masks.breach_possible", "masks.rule_breached", "masks.retracted"}),
        "eq", "[2, 2, 7, 4, 4, 2, 2, 3, 1]"), "[3, 3, 7, 4, 4, 2, 2, 3, 1]", kUptime),
      C("at least ten gates per state pass", [yes](const J& r) { return yes(at(r, "fusion.state_passes").d * 10 <= at(r, "fusion.raw_gates").d); }, "eq", "true")});
  cp("qp-lifecycle", "Decided on the pipeline's rows: how did each conflict open and close across the commits?", "{\"timings\":false,\"citations\":0}",
     "The pair, relation and classify decisions over every version are rows of the same plan; the status kernel's table (lifecycle view) says open, closed or a "
     "context difference, and the commits come from the pairs' version spans: the same lifecycle as conflicts.history.",
     {C("lifecycle", [](const J& r) { return map(at(r, "lifecycle.conflicts"), [](const J& c) {
        return str(S(c, "status") + " " + S(c, "opened") + (at(c, "closed").t == 's' ? ".." + S(c, "closed") : "") + ": " + S(c, "a") + " | " + S(c, "b")); }); }, "same",
       "['closed c2..c5: Latency of Checkout Service is 200 ms. | Latency of Checkout Svc is 450 ms.',"
       " 'context_difference c3: Error rate of Payment Gateway is 2% in EU. | Error rate of Payment Gateway is 5% in US.',"
       " 'open c3: Error rate of Payment Gateway is 2% in EU. | Error rate of Payment Gateway is 3%.',"
       " 'open c8: Archive Job depends on Payment Gateway. | Archive Job does not depend on Payment Gateway.']"),
      C("closed by", [](const J& r) { return at(find(at(r, "lifecycle.conflicts"), [](const J& c) { return S(c, "status") == "closed"; }), "closed_by.statements"); }, "eq",
        "['Latency of Checkout Service is 200 ms.']"),
      C("agrees with conflicts.history", field("parity.lifecycle"), "eq", "true")});
  cp("qp-conflicts", "Read back from the masks: which statements update or contradict each other now?", "{\"timings\":false,\"citations\":0}",
     "The pair rows mark updates (supersedes, superseded); the classify rows type conflicts and the status table, fed by the supersession and retraction bits "
     "the same pass wrote, says which are open: every status the classical scan's.",
     {onP(C("updates (older -> newer)", [](const J& r) { return map(at(r, "lanes.updates"), [](const J& x) { return str(S(x, "older") + " -> " + S(x, "newer")); }); }, "same",
        "['Latency of Checkout Svc is 450 ms. -> Latency of Checkout Service is now 250 ms.', 'Llama Server runs model version 2.0. -> Llama Server now runs model version 2.1.']"),
        "['Latency of Checkout Svc is 450 ms. -> Latency of Checkout Service is now 250 ms.',"
        " 'Uptime of Ledger DB was 99% in Q3 2024. -> Availability of Ledger DB was 99.5% in H1 2025.',"
        " 'Llama Server runs model version 2.0. -> Llama Server now runs model version 2.1.']", kUptime),
      C("open", [](const J& r) { return map(filter(at(r, "lanes.conflicts"), [](const J& c) { return S(c, "status") == "open"; }), [](const J& c) { return str(S(c, "a") + " | " + S(c, "b")); }); }, "same",
        "['Error rate of Payment Gateway is 2% in EU. | Error rate of Payment Gateway is 3%.', 'Archive Job depends on Payment Gateway. | Archive Job does not depend on Payment Gateway.']"),
      C("statuses that differ from the classical scan", [](const J& r) { return filter(at(r, "lanes.conflicts"), [](const J& c) { return S(c, "status") != S(c, "classical"); }); }, "eq", "[]")});
  cp("qp-breaches", "Read back from the masks: which figures break a rule?", "{\"timings\":false,\"citations\":0}",
     "The gate rows say which rules bind which figures and the bound rows compare them; the rule pass writes definite or possible on the statement and breached on the rule.",
     {C("breaches", [](const J& r) { return map(at(r, "lanes.breaches"), [](const J& x) { return str(S(x, "certainty") + ": " + S(x, "statement") + " / " + S(x, "rule")); }); }, "same",
        "['definite: We will set the cache TTL to 30 minutes for Checkout Service. / Do not cache past 15 minutes.',"
        " 'definite: Availability of Ledger DB was 99.5% in H1 2025. / Availability of Ledger DB must be at least 99.9%.',"
        " 'possible: We will set the cache TTL to 30 minutes for Checkout Service. / Checkout Service must not exceed 300 ms.',"
        " 'possible: Decision: Marcus is shipping a 10-minute Redis cache for Checkout Service. / Checkout Service must not exceed 300 ms.']")});
  cp("qp-invalidate", "In the pipeline: what if Ledger DB is wrong?", "{\"whatif\":\"Ledger DB\",\"timings\":false,\"citations\":0}",
     "Reach is a fixed number of BFS levels on the device; the what-if guardrail products run beside the main ones, with exponents, and a statement is invalidated "
     "when its product drops: the 25 statements impact.invalidate lists, the constraint on Ledger DB losing most.",
     {C("[invalidated, classical, listed by impact.invalidate]", nums({"whatif.invalidation.invalidated", "whatif.invalidation.classical", "whatif.invalidation.listed_by_impact_invalidate"}), "eq", "[25, 25, 25]"),
      C("largest drop", [](const J& r) { return str(S(r, "lanes.invalidated.0.statement") + " " + S(r, "lanes.invalidated.0.before") + " -> " + S(r, "lanes.invalidated.0.after")); }, "eq",
        "'Retention Policy constrains Ledger DB. 0.8 -> 0.64'"),
      C("invalidated", [](const J& r) { return map(at(r, "lanes.invalidated"), [](const J& x) { return at(x, "statement"); }); }, "has",
        "['Payment Gateway reportedly depends on Ledger DB.', 'Error rate of Payment Gateway is 2% in EU.', 'Uptime of Ledger DB was 99% in Q3 2024.']"),
      C("statements that do not lose confidence", [](const J& r) { return filter(at(r, "lanes.invalidated"), [](const J& x) { return !(at(x, "after").d < at(x, "before").d); }); }, "eq", "[]"),
      C("impact levels agree", field("whatif.impact.levels_agree"), "eq", "true")});
  cp("qp-gate-breach", "In the pipeline: would merging a 30-minute cache pass the gate?", "{\"counterfactual\":\"preset:cache-ttl-30m\",\"timings\":false,\"citations\":6}",
     "Main and the hypothesis branch run in one plan; the cf table, keyed by each violation and conflict, marks what the branch introduces: a new definite "
     "breach, so the gate is closed, as the classical check and the preview say.",
     {C(GATE3, nums({"gate.mergeable", "gate.classical_mergeable", "gate.preview.mergeable"}), "eq", "[false, false, false]"),
      C("[introduced, resolved]", nums({"gate.introduced", "gate.resolved"}), "eq", "[1, 0]"),
      C("introduced", flagged("introduced"), "eq", "['Decision: Marcus is shipping a 30-minute Redis cache for Checkout Service.']"), C("parity", field("parity.all"), "eq", "true")});
  cp("qp-gate-fix", "In the pipeline: what if review sets the TTL to 10 minutes?", "{\"counterfactual\":\"preset:cache-ttl-10m\",\"timings\":false,\"citations\":6}",
     "The branch's 10 minutes holds, so main's definite breach is resolved by the branch and nothing new breaks: the gate opens.",
     {C(GATE3, nums({"gate.mergeable", "gate.classical_mergeable", "gate.preview.mergeable"}), "eq", "[true, true, true]"),
      C("[introduced, resolved]", nums({"gate.introduced", "gate.resolved"}), "eq", "[0, 1]"),
      C("resolved by the branch", flagged("resolved_by_branch"), "eq", "['We will set the cache TTL to 30 minutes for Checkout Service.']")});
  cp("qp-gate-resolve", "In the pipeline: what if sre's 3% error rate is for APAC?", "{\"counterfactual\":\"preset:scope-error-rate\",\"timings\":false,\"citations\":12}",
     "On the branch the 3% is scoped to APAC, so the open scope-overlap conflict with 2% in EU does not hold there: the branch resolves it and the gate opens.",
     {C(GATE3, nums({"gate.mergeable", "gate.classical_mergeable", "gate.preview.mergeable"}), "eq", "[true, true, true]"),
      C("[introduced, resolved]", nums({"gate.introduced", "gate.resolved"}), "eq", "[0, 1]"),
      C("resolved by the branch", flagged("resolved_by_branch"), "same", "['Error rate of Payment Gateway is 2% in EU.', 'Error rate of Payment Gateway is 3%.']")});
  cp("qp-cite", "Do the pipeline's findings cite the registers that state them?", "{\"timings\":false,\"citations\":6}",
     "The device returns only masks and words; each finding is cited from C++ (register id, commit, source, exact rule bounds), "
     "and the register's statement table states it.",
     {C("[cited, linked, verified]", nums({"provenance.cited", "provenance.linked", "provenance.verified"}), "eq", "[6, 6, 6]"),
      C("first finding [statement, commit, source, bound]", nums({"findings.0.cite.text", "findings.0.cite.commit_sha", "findings.0.cite.source_id", "findings.0.cite.register.bounds.0.base"}),
        "eq", "['We will set the cache TTL to 30 minutes for Checkout Service.', 'c8', 'demo/review', 1800]"),
      C("every cited register verified", [](const J& r) { return map(at(r, "findings"), [](const J& f) { return at(f, "cite.register.verified"); }); }, "eq", "[true, true, true, true, true, true]")});
  cp("qp-fusion", "Fused, unfused and analytic: do the pipeline's amplitudes agree to 1e-5?", "{\"verify\":true,\"timings\":false,\"citations\":0}",
     "The fused plan (DAG tiles in workgroup memory) against the same plan unfused, an f64 reference executor and the analytic 2^(-k/2) = exp(-(k/2) ln 2) of the guardrail "
     "circuits' basis states: every amplitude within 1e-5 in f32.",
     {C("pass", field("parity.fusion.pass"), "eq", "true"),
      C("max_abs_err [fused vs unfused, vs reference, vs analytic]", nums({"parity.fusion.max_abs_err.fused_vs_unfused", "parity.fusion.max_abs_err.fused_vs_reference", "parity.fusion.max_abs_err.fused_vs_analytic"}),
        "eq", "['<=1e-5', '<=1e-5', '<=1e-5']")});
  cp("qp-chunked", "With a 2,048-amplitude budget, does the pipeline chunk and still agree?", "{\"amp_budget\":2048,\"timings\":false,\"citations\":0}",
     "A capped dense state: segments run in chunks that reuse the state buffers once their results are read, so the peak is one item, the 15-qubit classify "
     "kernel's 2^15 amplitudes (285,232 unchunked); the masks are the same as unchunked.",
     {C("chunked", [yes](const J& r) { return yes(at(r, "plan.chunks").d > 1); }, "eq", "true"), C("peak amplitudes: one 15-qubit item", field("plan.amp_peak"), "eq", "32768"),
      C("parity", field("parity.all"), "eq", "true"),
      C("[conflict, open, definite, possible]", nums({"masks.conflict", "masks.conflict_open", "masks.breach_definite", "masks.breach_possible"}), "eq", "[7, 4, 2, 2]")});
  v.push_back({"qp-scaled", "QPU pipeline", "Does a product of 300 factors of 0.5 survive in f32?", {"qpu.pipeline.scaled", "{\"factors\":300,\"timings\":false}"},
     "0.5^301 is far below f32's range: multiplied plainly it underflows to 0. The guardrail pass keeps a mantissa and an exponent (frexp) per chunk of factors, "
     "so the product comes back as 2^-301 to within 1e-5.",
     {C("[exponent, chunks, underflows without the exponent]", nums({"exponent", "chunks", "underflows_without_exponent"}), "eq", "[-301, 38, true]"),
      C("[log2, relative error]", nums({"log2", "rel_err"}), "eq", "[-301, '<=1e-5']")}});

  cp("qp-adaptive", "With adaptive parameters, do the guardrail lanes run on the registers they need, fused only far from every boundary, and still give the classical masks?",
     "{\"timings\":false,\"citations\":0,\"adaptive\":{\"merge_below\":0,\"traces\":4096}}",
     "Each lane's parameters are pure functions of its factors, its statement's classical flags and the thresholds: a statement in a conflict or a rule breach, or with a "
     "what-if lane (whose invalidation compares two lanes bit for bit), keeps every factor's own exact angle; one far from the threshold and the discount boundary has "
     "its factors fused into one rotation; each register is as wide as its lane's widest chunk. The masks are the classical reasoner's, on fewer amplitudes, and "
     "every decision is traced to its statement.",
     {C("parity", field("parity.all"), "eq", "true"),
      C("[conflict, open, definite, possible]", nums({"masks.conflict", "masks.conflict_open", "masks.breach_definite", "masks.breach_possible"}), "eq", "[7, 4, 2, 2]"),
      C("fewer amplitudes than the fixed layout", [yes](const J& r) { return yes(at(r, "adaptive.amplitudes.adaptive").d < at(r, "adaptive.amplitudes.fixed").d); }, "eq", "true"),
      C("every lane's resolution traced to its statement", [yes](const J& r) {
          size_t n = 0;
          bool cited = true;
          for (auto& t : at(r, "adaptive.traces").a)
            if (at(t, "rule").s == "resolution") { n++; cited = cited && !at(t, "provenance.statement_id").s.empty() && at(t, "provenance.register_id").t == 's'; }
          return yes(cited && n == (size_t)at(r, "adaptive.lanes").d && n == (size_t)at(r, "plan.lanes.guard").d); }, "eq", "true"),
      C("no fused lane at a boundary", [yes](const J& r) {
          std::set<double> whatif;
          for (auto& t : at(r, "adaptive.traces").a) if (at(t, "pass").s == "what-if") whatif.insert(at(t, "statement").d);
          bool ok = !whatif.empty();
          for (auto& t : at(r, "adaptive.traces").a)
            if (at(t, "rule").s == "resolution" && at(t, "chosen").s == "coarse") ok = ok && !whatif.count(at(t, "statement").d) && at(t, "why").s.rfind("far from every boundary", 0) == 0;
          return yes(ok); }, "eq", "true")});
  v.push_back({"qp-adaptive-alpha", "QPU pipeline", "With adaptive parameters, does a product of 300 factors of 1e-6 keep its exponent in f32?",
     {"qpu.pipeline.scaled", "{\"factors\":300,\"factor\":1e-6,\"timings\":false,\"adaptive\":true}"},
     "0.5 x (1e-6)^300 = 2^-5980.47. In fixed chunks of eight a chunk's product is 1e-48, below f32's least normal number, and comes back 0. Adaptive chunks stop "
     "before a chunk's product falls below 2^-60: the first holds the confidence and two factors (5e-13; a third would make 5e-19), each later one three (1e-18), so "
     "the 300 factors take 101 chunks and 100 splits, and the exponent (frexp: -5980) comes back exactly.",
     {C("[exponent, chunks, alpha splits]", nums({"exponent", "chunks", "adaptive.alpha_splits"}), "eq", "[-5980, 101, 100]"),
      C("[log2, relative error]", nums({"log2", "rel_err"}), "eq", "[-5980.471, '<=1e-5']")}});

  // ---- Engine mode: Classical, QPU Space or Parity for reasoning, queries and counterfactuals (src/engine.cpp) ----
  auto ce = [&](const std::string& id, const std::string& q, const std::string& spec, const std::string& why, std::vector<Check> checks) {
    v.push_back({id, "Engine mode", q, {"engine", spec}, why, std::move(checks)});
  };
  const std::string PLAN1 = "[uploads per plan, readbacks per plan, readbacks per pass, mid-pipeline host syncs, plans]";
  auto plan1 = nums({"status.pipeline.uploads_per_plan", "status.pipeline.readbacks_per_plan", "status.pipeline.per_pass_readbacks", "status.pipeline.mid_pipeline_host_syncs", "status.pipeline.plans"});
  ce("eng-parity-reasoning", "In Parity, do supersession, conflicts, rule bounds, the lifecycle, budgets, impact, the audit and Ask answer byte for byte as the classical reasoner?",
     R"({"mode":"parity","timings":false,"ops":[["supersessions",""],["conflicts",""],["rule_violations",""],["conflicts.history",""],["budgets",""],["impact.report","Ledger DB"],["audit",""],)"
     R"(["ask","What depends on Ledger DB?"],["ask","Which statements violate a rule?"]]})",
     "Each call runs twice: classically, and in the QPU space (decisions from the kernels' decoded tables, products off amplitudes); the bytes are the same, "
     "every citation (source, commit, span) the same, and the batch's pipeline plan, uploaded once and read back once, holds the classical reasoner's masks.",
     {C("[compared, identical, byte for byte]", nums({"status.compared", "status.identical", "status.byte_for_byte"}), "eq", "[9, 9, true]"),
      C(PLAN1, plan1, "eq", "[1, 1, 0, 0, 1]"),
      C("[masks, decision rows, lifecycle]", nums({"status.pipeline.masks_identical", "status.pipeline.decisions_exact", "status.pipeline.lifecycle_identical"}), "eq", "[true, true, true]"),
      C("citations identical", field("status.citations.identical"), "eq", "true"),
      C("max_abs_err [guardrails, paths, pipeline relative]", nums({"status.max_abs_err.guard", "status.max_abs_err.path", "status.max_abs_err.pipeline_rel"}), "eq", "['<=1e-11', '<=1e-11', '<=1e-5']"),
      C("rounded confidences that differ", field("status.products.rounded_differ"), "eq", "0"), C("verified", field("status.match"), "eq", "true")});
  const std::string SEL = R"(["select","{\"reachable_from\":{\"entity\":\"Ledger DB\",\"direction\":\"in\",\"max_hops\":3},\"effective_confidence_below\":0.9}"])";
  ce("eng-qpu-select", "In QPU Space, which statements about what reaches Ledger DB within 3 hops have an effective confidence below 0.9?",
     R"({"mode":"qpu","timings":false,"ops":[)" + SEL + "]}",
     "The walk is the device's breadth-first levels over the plan's graph, and the threshold the device's guardrail products against 0.8995, the boundary "
     "below which a confidence rounds under 0.9 (a product within the f32 error of it is decided on the host). The JSON and its provenance stay the classical records'.",
     {C("count", field("answers.0.count.facts"), "eq", "27"),
      C("statements", [](const J& r) { return map(at(r, "answers.0.facts"), [](const J& f) { return at(f, "text"); }); }, "has",
        "['Payment Gateway reportedly depends on Ledger DB.', 'Availability of Ledger DB was 99.5% in H1 2025.', 'Retention Policy constrains Ledger DB.', 'Archive Job depends on Payment Gateway.']"),
      C("walks on the device", field("status.masked.reach_walks"), "eq", "1"),
      C("threshold decisions on the device", [yes](const J& r) { return yes(at(r, "status.masked.below_device").d > 0); }, "eq", "true"),
      C(PLAN1, plan1, "eq", "[1, 1, 0, 0, 1]"), C("verified", field("status.match"), "eq", "true")});
  ce("eng-parity-select", "In Parity, does the select read off the masks answer byte for byte as the classical one?", R"({"mode":"parity","timings":false,"ops":[)" + SEL + "]}",
     "The same select run classically (traverse and the rounded confidence) and over the device's masks: the same statements, in the same order, with the same why lines.",
     {C("[compared, identical, byte for byte]", nums({"status.compared", "status.identical", "status.byte_for_byte"}), "eq", "[1, 1, true]"),
      C("ran on the masks", field("status.per_op.0.masked"), "eq", "true"), C("verified", field("status.match"), "eq", "true")});
  ce("eng-branches", "In Parity, three hypotheses at once: what would each introduce or resolve, and does the device's gate agree?",
     R"({"mode":"parity","timings":false,"ops":[["counterfactual","preset:cache-ttl-30m"],["counterfactual","preset:cache-ttl-10m"],["counterfactual","preset:scope-error-rate"]]})",
     "Main and the three branches run in one plan (main uploaded once): each branch's merge gate runs through the cf table with its own counters, and the "
     "counts are those the classical lanes imply; the hypotheses' answers are byte for byte the classical ones.",
     {C("[branch, introduced, resolved, agrees]", [](const J& r) { return map(at(r, "status.branches"), [](const J& b) { return list({at(b, "branch"), at(b, "introduced"), at(b, "resolved"), at(b, "agree")}); }); }, "eq",
        "[['preset:cache-ttl-30m', 1, 0, true], ['preset:cache-ttl-10m', 0, 1, true], ['preset:scope-error-rate', 0, 1, true]]"),
      C("mergeable (the reasoner's gate)", [](const J& r) { return map(at(r, "answers"), [](const J& a) { return at(a, "mergeable"); }); }, "eq", "[false, true, true]"),
      C("[plans, statements, branches]", nums({"status.pipeline.plans", "status.pipeline.statements", "status.pipeline.branches"}), "eq", "[1, 228, 3]"),
      C("byte for byte", field("status.byte_for_byte"), "eq", "true"), C("verified", field("status.match"), "eq", "true")});
  ce("eng-adaptive", "In Parity with adaptive parameters, do the reasoning ops still answer byte for byte?",
     R"({"mode":"parity","timings":false,"adaptive":true,"ops":[["supersessions",""],["conflicts",""],["rule_violations",""],["impact.report","Ledger DB"],["ask","What depends on Ledger DB?"]]})",
     "Adaptive parameters change only how the guardrail products are evaluated (register widths, chunking, fused rotations far from every boundary), never the classical "
     "facts: the answers and their citations are the same bytes, on fewer amplitudes.",
     {C("[compared, identical, byte for byte]", nums({"status.compared", "status.identical", "status.byte_for_byte"}), "eq", "[5, 5, true]"),
      C("fewer amplitudes", [yes](const J& r) { return yes(at(r, "status.adaptive.amplitudes.adaptive").d <= at(r, "status.adaptive.amplitudes.fixed").d && at(r, "status.adaptive.lanes").d > 0); }, "eq", "true"),
      C("verified", field("status.match"), "eq", "true")});
  ce("eng-classical", "In Classical, does the engine leave the reasoner as it is?", R"({"mode":"classical","ops":[["conflicts",""]]})",
     "Classical runs the reasoner as always: no plan, nothing compared, the answer the conflicts op gives.",
     {C("[mode, pipeline, match]", nums({"status.mode", "status.pipeline", "status.match"}), "eq", "['classical', null, null]"),
      C("conflicts in main", [](const J& r) { J n; n.t = 'd'; n.d = (double)at(r, "answers.0").a.size(); return n; }, "eq", "4")});

  // ---- Synaptic programs: the demo grown one segment per commit, replayed, refused when damaged or forged, run (src/synaptic.cpp) ----
  auto cy = [&](const std::string& id, const std::string& q, const std::string& arg, const std::string& why, std::vector<Check> checks) {
    v.push_back({id, "Synaptic programs", q, {"synprog.demo", arg}, why, std::move(checks)});
  };
  cy("syn-textless", "Does the demo's synaptic program keep no text, each source only its register, its blades and its statement table, and re-encode byte for byte?", "norun",
     "A program keeps no source or record text: each source version is its register (where it is, its SHA-1, bytes and lines), its multivector's blades "
     "and its statement table, the record with every statement's text a wording token. Re-encoding every segment's ops gives the program's bytes back.",
     {C("[statement tables, sources with blades, round trip]", nums({"statement_tables", "sources_with_blades", "round_trip"}), "eq", "[16, 16, true]"),
      C("profile", field("telemetry.profile"), "eq", "'synaptic-compact'")});
  cy("syn-growth", "Does the synaptic program grow one segment per commit without rewriting earlier bytes, and is appending commits it already has a no-op?", "norun",
     "Each commit's segment holds only what changed (references into the state before it, then new items); the first eight commits compiled alone are the "
     "first bytes of the sixteen; resuming them with the whole history gives the same program; a what-if branch leaves the commit segments as they are.",
     {C("[commits, prefix compiled alone, resumed from half, appended, re-import no-op, branch keeps history]",
        nums({"commits", "growth.prefix_compiled_alone", "growth.resumed_from_half", "growth.appended", "growth.reimport_noop", "growth.branch_keeps_history"}), "eq", "[16, true, true, 8, true, true]"),
      C("against its records as JSON, the program (its statement tables included) saves at least 55%", [yes](const J& r) { return yes(at(r, "telemetry.savings_vs_records_pct").d >= 55); }, "eq", "true"),
      C("single-witness records rewritten", field("growth.records_rewritten"), "eq", "0"),
      C("single-witness meanings promoted to groups by appended witnesses", [yes](const J& r) { return yes(at(r, "growth.promoted").d > 0); }, "eq", "true")});
  cy("syn-errors", "Is a damaged or forged synaptic program refused, saying what is wrong?", "norun",
     "The container checks its magic, version, flags, header and segment checksums, lengths and chain digests; the replay checks what a valid frame can still get "
     "wrong: commits out of order or with another parent, references past the state, attenuating or appending a witness to what has no ledger, a meaning_id "
     "that is not the hash of its group's invariants (or a bound changed under it), a fuse before its commits made it due, and (format 4) a source "
     "outside its segment's sources part, another op in it, or the part spliced past the segment's ops. The header's codec byte is "
     "checked too: unknown bits, a lossless-full program (the profile 2.x removed: it kept the text), segments read under options they were not "
     "written with, a rebuilt segment's digest or stored fuses forged, a truncated program.",
     {C("[case, refused with its reason]", [](const J& r) { return map(at(r, "errors"), [](const J& e) { return list({at(e, "case"), at(e, "ok")}); }); }, "eq",
        "[['bad magic', true], ['unsupported version', true], ['unknown flags', true], ['damaged header', true], ['truncated header', true], ['truncated segment', true], "
        "['trailing bytes', true], ['damaged byte', true], ['segments out of order', true], ['commit ordinal skipped', true], ['wrong parent commit', true], ['commit removed', true], "
        "['reference past the state', true], ['attenuating an item without a ledger', true], ['a witness onto an item without a ledger', true], "
        "['a forged meaning_id', true], ['a changed bound under the same meaning_id', true], ['a fuse before it is due', true], "
        "['format 4: a source among the other ops', true], ['format 4: other ops in the sources part', true], ['format 4: sources spliced past the ops', true], "
        "['unknown codec bits', true], "
        "['a lossless-full program', true], ['single-witness records under group_all', true], ['rebuilt segments under materialize', true], "
        "['a forged digest of rebuilt ops', true], ['a fuse stored where fuses are rebuilt', true], ['a truncated compact program', true]]"),
      C("adaptive parameters at their edges", field("params"), "eq", "true")});
  cy("syn-parity", "Does every commit of a synaptic program reason to the same masks in Classical, QPU Space and Parity, with and without its fused hot paths?", "",
     "Each commit's passes (supersession, conflicts, guardrail lanes in their precision tiers, impact with fused shortcuts, rule bounds in exact decimals, what-ifs) "
     "are recomputed from the state and checked against the reasoner's answers compiled in; sources and meanings are dispatched dense or sparse in chunks; "
     "Parity compares the masks commit by commit.",
     {C("matches", field("runs.match"), "eq", "true"),
      C("parity [commits that differ, soma masks that differ, identical]", nums({"runs.modes.2.parity.commits_diff", "runs.modes.2.parity.soma_mask_diff",
        "runs.modes.2.parity.identical"}), "eq", "[0, 0, true]"),
      C("fused hot paths change nothing", field("runs.fusion.same_without"), "eq", "true"),
      C("self-check", field("ok"), "eq", "true")});
  v.push_back({"syn-codecs", "Synaptic programs",
               "Does every codec option (single-witness records, wording frames kept, interned or dropped, derived ops rebuilt on load, interned tables) "
               "round-trip and reason exactly as the others, with the same meaning_ids, citations and bounds?",
               {"synprog.codecs", "{\"source\":\"demo\"}"},
               "Each variant compiles the demo with its options (named in the header's codec byte); the program is re-encoded byte for byte, and its "
               "passes run in Classical, QPU Space and under a 64 KiB pipeline cap, compared with the first variant's: masks at every commit and branch, "
               "families, dispatch, every witness and every bound. synaptic-compact's default is smaller than format 2's.",
               {C("[variants, all hold]", [](const J& r) { J n; n.t = 'd'; n.d = (double)at(r, "variants").a.size(); return list({n, at(r, "ok")}); }, "eq", "[7, true]"),
                C("synaptic-compact [single-witness, frames, derived, tables]", [](const J& r) {
                    const J v = find(at(r, "variants"), [](const J& x) { return S(x, "variant") == "synaptic-compact"; });
                    return list({at(v, "codec.single_witness"), at(v, "codec.frames"), at(v, "codec.derived"), at(v, "codec.tables")}); }, "eq",
                  "['compact_single_witness', 'intern_templates', 'rebuild', 'interned']"),
                C("smaller than format 2's synaptic-compact", [](const J& r) {
                    const J a = find(at(r, "variants"), [](const J& x) { return S(x, "variant") == "synaptic-compact"; });
                    const J b = find(at(r, "variants"), [](const J& x) { return S(x, "variant") == "synaptic-compact format-2"; });
                    J o; o.t = 'b'; o.d = at(a, "program_bytes").d < at(b, "program_bytes").d; return o; }, "eq", "true")}});
  v.push_back({"syn-grouping", "Synaptic programs",
               "Do equivalent phrasings of one statement, across sources and commits, share one meaning group, while another value, region, negation, approximation or service stays apart?",
               {"synprog.grouping", ""},
               "A statement's meaning_id hashes its canonical invariants, not its words: its wording frame with entity mentions as places (@0) and "
               "plurals, order and function words normalized, its quantities in base units (250 ms and 0.25 s are both 0.25 s), scope, polarity and "
               "modality. Each occurrence is a witness in its group's ledger; a source's next version attenuates its old witness and appends the new one, "
               "and the group is not emitted again. Near matches (same entities and frame) are related_to synapses weighted by the invariants they share.",
               {C("[statements, meaning groups, relations, slot frames]", nums({"statements", "meaning_groups", "relations", "slot_frames"}), "eq", "[18, 8, 1, 5]"),
                C("the most witnessed meaning [frame, bound, witnesses, current, sources]", [](const J& r) {
                    const J g = find(at(r, "groups"), [](const J& x) { return at(x, "witnesses").d == 5; });
                    return list({at(g, "frame"), at(g, "bound"), at(g, "witnesses"), at(g, "current"), at(g, "sources")}); }, "eq", "['@0 latency', '= 0.25 s', 5, 4, 3]"),
                C("its nuances apart [bound, scope, polarity]", [](const J& r) {
                    return map(filter(at(r, "groups"), [](const J& x) { return S(x, "frame") == "@0 latency" && S(x, "entities") == "Checkout Service" && at(x, "witnesses").d == 1; }),
                               [](const J& x) { return list({at(x, "bound"), at(x, "scope"), at(x, "polarity")}); }); }, "eq",
                  "[['= 0.3 s', 'default|', 'asserted'], ['= 0.25 s', 'default|region=EU', 'asserted'], ['= 0.25 s', 'default|', 'not'], ['= 0.25 s ~', 'default|', 'asserted']]"),
                C("related_to [shared / all invariants]", [](const J& r) { return map(at(r, "related_to"), [](const J& x) { return str(S(x, "shared") + "/" + S(x, "total")); }); }, "eq",
                  "['4/5', '3/5', '3/5', '3/5']"),
                C("the restated version's segment [a meaning group emitted again, witnesses appended, attenuated]", [yes](const J& r) {
                    return list({yes(at(r, "last_segment.GROUP_INIT:2").t != 'n'), at(r, "last_segment.WITNESS_APPEND:ref"), at(r, "last_segment.SYN_ATTENUATE")}); }, "eq", "[false, 4, 4]")}});
  return v;
}

// ---- checking ----
const char* match_word(const std::string& kind) {
  return kind == "same" ? "exactly" : kind == "has" ? "includes" : kind == "none" ? "excludes" : kind == "eq" ? "equals" : kind == "near" ? "about" : "below";
}
struct Verdict { bool ok = false; J missing, extra; };
Verdict compare(const std::string& kind, const J& want, const J& got) {
  Verdict v;
  v.missing = list(); v.extra = list();
  bool isList = got.t == 'a';
  auto inGot = [&](const J& w) {
    if (isList) { std::string c = jcanon(w); for (auto& g : got.a) if (jcanon(g) == c) return true; return false; }
    return got.t == 's' && w.t == 's' && got.s.find(w.s) != std::string::npos;
  };
  if (kind == "eq") v.ok = jcanon(got) == jcanon(want);
  else if (kind == "near") v.ok = got.t == 'd' && std::fabs(got.d - want.d) <= 0.001 + 1e-12;
  else if (kind == "lt") v.ok = got.t == 'd' && got.d < want.d;
  else if (kind == "has") { for (auto& w : want.a) if (!inGot(w)) v.missing.a.push_back(w); v.ok = v.missing.a.empty(); }
  else if (kind == "none") { for (auto& w : want.a) if (inGot(w)) v.extra.a.push_back(w); v.ok = v.extra.a.empty(); }
  else if (kind == "same") {
    if (!isList) return v;
    std::vector<std::string> left;
    std::vector<const J*> leftJ;
    for (auto& g : got.a) { left.push_back(jcanon(g)); leftJ.push_back(&g); }
    for (auto& w : want.a) {
      auto it = std::find(left.begin(), left.end(), jcanon(w));
      if (it == left.end()) v.missing.a.push_back(w);
      else { leftJ.erase(leftJ.begin() + (it - left.begin())); left.erase(it); }
    }
    for (auto* x : leftJ) v.extra.a.push_back(*x);
    v.ok = v.missing.a.empty() && v.extra.a.empty();
  }
  return v;
}

}  // namespace golden

// Runs the golden set in a reasoner of its own (the store's knowledge and any fork are set aside and put back): it is loaded
// with the demo sources and asked every case (all, or those whose id `only` names, comma-separated). The answer: a summary
// (cases and checks passed, per group) and one judged result per case, with every check's golden value, what the answer gave,
// and what is missing or extra.
// What the golden set runs on other than the demo sources read as text: load fills the reasoner's knowledge (it starts empty),
// arg gives a case's argument as that knowledge names it, show makes an answer readable as the golden values are written
// (each unset: as is). name: what the summary calls the knowledge.
struct GoldenOn {
  std::string name;
  std::function<void()> load;
  std::function<std::string(const std::string&)> arg, show;
  std::function<bool(const Fact&, std::string&)> citer;  // what findings cite (unset: the demo's registers)
};
std::string golden_run(const std::string& only, const GoldenOn* on);
std::string golden_json(const std::string& only) { return golden_run(only, nullptr); }
std::string golden_run(const std::string& only, const GoldenOn* on) {
  using namespace golden;
  // The demo's versions are not the store's: their citations are the demo's registers, whatever the store holds.
  struct Aside { std::function<bool(const Fact&, std::string&)> c = std::move(qr::program_citer); ~Aside() { qr::program_citer = std::move(c); } } aside;
  qr::program_citer = nullptr;
  if (on && on->citer) qr::program_citer = on->citer;
  KB saved = std::move(g_kb), savedFork = std::move(g_fork);
  bool savedHas = g_has_fork;
  reason_impl("reset", "");
  if (on && on->load) on->load();
  else
    for (auto& s : demo_ingest()) reason_impl(s[0], s[1] + "\t" + s[2] + "\t" + s[3] + "\t" + s[4]);
  std::set<std::string> pick;
  for (size_t a = 0; a < only.size();) { size_t b = only.find(',', a); if (b == std::string::npos) b = only.size(); if (b > a) pick.insert(only.substr(a, b - a)); a = b + 1; }
  std::string res = "[";
  int ncases = 0, npassed = 0, nchecks = 0, nchecks_ok = 0;
  std::vector<std::string> groups;
  std::map<std::string, std::pair<int, int>> per;
  for (auto& c : cases()) {
    if (!pick.empty() && !pick.count(c.id)) continue;
    std::string answer;
    if (!c.ws.empty()) reason_impl("workspace", c.ws);
    if (c.run[0] == "analyze") answer = analyze_impl(c.run[1], "golden");
    else {
      std::string args;
      for (size_t i = 1; i < c.run.size(); i++) args += (i > 1 ? "\t" : "") + (on && on->arg ? on->arg(c.run[i]) : c.run[i]);
      answer = reason_impl(c.run[0], args);
      if (on && on->show) answer = on->show(answer);
    }
    if (!c.ws.empty()) reason_impl("workspace", "main");
    Parser p(answer);
    J a = p.all();
    std::string checks = "[";
    bool ok = true;
    for (size_t i = 0; i < c.checks.size(); i++) {
      const Check& ch = c.checks[i];
      J got = ch.get(a);
      const bool prog = on && ch.has_program;
      const J& want = prog ? ch.on_program : ch.want;
      Verdict v = compare(ch.kind, want, got);
      ok = ok && v.ok;
      nchecks++;
      nchecks_ok += v.ok;
      checks += std::string(i ? "," : "") + "{\"what\":" + jquote(ch.what) + ",\"kind\":" + jquote(ch.kind) + ",\"match\":" + jquote(match_word(ch.kind)) +
                ",\"want\":" + jstr(want) + (prog ? ",\"on_program\":" + jquote(ch.program_why) : std::string()) + ",\"got\":" + jstr(got) + ",\"ok\":" + (v.ok ? "true" : "false") +
                (v.missing.a.empty() ? "" : ",\"missing\":" + jstr(v.missing)) + (v.extra.a.empty() ? "" : ",\"extra\":" + jstr(v.extra)) + "}";
    }
    J run = list();
    for (auto& r : c.run) run.a.push_back(str(r));
    res += std::string(ncases ? "," : "") + "{\"id\":" + jquote(c.id) + ",\"group\":" + jquote(c.group) + ",\"q\":" + jquote(c.q) + ",\"run\":" + jstr(run) + (c.ws.empty() ? "" : ",\"workspace\":" + jquote(c.ws)) +
           ",\"why\":" + jquote(c.why) + ",\"ok\":" + (ok ? "true" : "false") + ",\"checks\":" + checks + "],\"answer\":" + (p.ok ? answer : "null") + "}";
    ncases++;
    npassed += ok;
    if (!per.count(c.group)) groups.push_back(c.group);
    per[c.group].first++;
    per[c.group].second += ok;
  }
  g_kb = std::move(saved);
  g_fork = std::move(savedFork);
  g_has_fork = savedHas;
  std::string gs = "[";
  for (size_t i = 0; i < groups.size(); i++)
    gs += std::string(i ? "," : "") + "{\"group\":" + jquote(groups[i]) + ",\"cases\":" + std::to_string(per[groups[i]].first) + ",\"passed\":" + std::to_string(per[groups[i]].second) + "}";
  return "{\"summary\":{\"on\":" + jquote(on ? on->name : std::string("the demo sources")) + ",\"cases\":" + std::to_string(ncases) + ",\"passed\":" + std::to_string(npassed) + ",\"checks\":" + std::to_string(nchecks) +
         ",\"checks_passed\":" + std::to_string(nchecks_ok) + ",\"groups\":" + gs + "]},\"results\":" + res + "]}";
}

}  // namespace
