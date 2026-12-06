// Documents shared by the store and corpus suites: every FineWeb-Edu document in tests/data/fineweb-edu (build/fineweb fetches
// them) plus built-in ones, so the suites also run offline. Each is (ref, text).
#pragma once

namespace docs {
typedef std::vector<std::pair<std::string, std::string>> Docs;

inline const Docs& all() {
  static const Docs d = [] {
    Docs v;
    for (auto& f : check::read_fineweb()) v.push_back({f.second, f.first});
    // structured sources: each is lowered to statements cited by the value they read
    v.push_back({"builtin-csv", "service,owner,latency_ms,region,depends_on\nInvoice Service,Team Alpha,250,EU,\"Ledger DB; Redis Cache\"\n"});
    v.push_back({"builtin-json", "{\"services\":[{\"name\":\"Ledger DB\",\"limits\":{\"latency_ms\":50},\"note\":\"Ledger DB is not deprecated. Is it the bottleneck?\"}]}"});
    v.push_back({"builtin-log", "2025-03-01T10:00:00Z ERROR checkout-service: timeout calling ledger-db after 5000 ms\n"});
    v.push_back({"builtin-diff", "--- a/n.md\n+++ b/n.md\n@@ -1 +1 @@\n-Archive Job depends on Ledger DB.\n+Archive Job no longer depends on Ledger DB.\n"});
    v.push_back({"builtin-a", "Author: Ana Ray\nDate: 2025-03-01\nService Alpha depends on Service Beta. We decided to use Postgres because it is reliable."});
    v.push_back({"builtin-utf8", "Caf\xC3\xA9 M\xC3\xBCnster decided to use Z\xC3\xBCrich-Server \xE2\x80\x94 na\xC3\xAFve \xE2\x80\x9Cquotes\xE2\x80\x9D and \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xE3\x83\x86\xE3\x82\xAD\xE3\x82\xB9\xE3\x83\x88. \xF0\x9F\x98\x80 Emoji here too."});
    // schema 3 fields without the FineWeb documents: a denial, a bound, an actor, a standard
    v.push_back({"builtin-b", "Date: 2025-04-01\nCheckout Service does not use Redis on iOS clients. Latency of Checkout Service must not exceed 300 ms. The SOC 2 audit was approved by Priya."});
    return v;
  }();
  return d;
}
inline size_t A() { return all().size() - 3; }  // index of builtin-a
}  // namespace docs
