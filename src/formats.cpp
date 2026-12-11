// Structured sources lowered to statements: tables (CSV, TSV, semicolon, pipe and Markdown), JSON and JSON Lines, logs and
// unified diffs. Each statement is one atomic fact the structure states (a cell, a JSON value, a log line, a changed line),
// read as a sentence (`reading`, the record's `claim`) and tied to the exact bytes it came from (provenance: the cell, the
// value, the message, the line without its +/- marker). The structure, not capitalization, decides what is an entity: a row's
// key, a relation column's values, a typed column's values ("database": "Postgres") and a log line's component. Included by
// meaning.cpp inside its namespace, after the prose pipeline it reuses.

// One statement to analyze: its reading, line and source bytes; where the structure put it (`origin`, a JSON object, "" for
// plain prose); the entities the structure names (name, type hint); a relation the structure states (rel null: read the
// reading for one); `structural`: entities come only from `names` (a value such as "Degraded" is not a name because it is
// capitalized); `scope`, set from scope columns or fields over what the reading says; and the record section it goes to.
struct Piece {
  Sentence s;
  std::string origin;
  std::vector<std::pair<std::string, std::string>> names;
  Found rel;
  bool structural = false;
  Scope scope;
  bool has_scope = false;
  size_t prefix = 0;    // the reading starts with this many bytes the structure added ("Checkout Service: "): not read for names
  std::string section;  // "" a statement, "removed" a line a diff removes, "question" a question
  int supersedes = -1;  // a diff's update or retraction: the piece (a removed line) whose value it replaces
  const char* change = "";  // "override" or "retraction" when it supersedes one
};

// Byte offset -> 1-based line number.
struct LineIndex {
  std::vector<size_t> starts{0};
  explicit LineIndex(const std::string& raw) { for (size_t i = 0; i < raw.size(); i++) if (raw[i] == '\n') starts.push_back(i + 1); }
  int at(size_t off) const { return (int)(std::upper_bound(starts.begin(), starts.end(), off) - starts.begin()); }
};

// The line of raw bytes [a, b) with whitespace runs collapsed, keeping where each kept byte came from (as analyze_impl does).
Line line_from(const std::string& raw, size_t a, size_t b, int no) {
  Line l{"", no, {}};
  size_t sp = std::string::npos;
  for (size_t i = a; i < b; i++) {
    const char c = raw[i];
    if (c == '\r') continue;
    if (isspace((unsigned char)c)) { if (sp == std::string::npos) sp = i; continue; }
    if (sp != std::string::npos && !l.text.empty()) { l.text += ' '; l.pos.push_back(sp); }
    sp = std::string::npos;
    l.text += c; l.pos.push_back(i);
  }
  return l;
}

std::string collapse(const std::string& s) { Line l = line_from(s, 0, s.size(), 0); return l.text; }
std::string jstr(const std::string& s) { return "\"" + esc(s) + "\""; }

bool is_null_value(const std::string& v) {
  const std::string lo = lower(trim(v));
  return lo.empty() || lo == "-" || lo == "--" || lo == "\xE2\x80\x94" || lo == "n/a" || lo == "na" || lo == "null" || lo == "none" ||
         lo == "nil" || lo == "?" || lo == "undefined" || lo == "nan";
}
bool is_number(const std::string& v) {
  std::string t = trim(v);
  if (t.empty()) return false;
  char* end = nullptr;
  strtod(t.c_str(), &end);
  return end && *end == 0 && (isdigit((unsigned char)t[0]) || ((t[0] == '-' || t[0] == '+' || t[0] == '.') && t.size() > 1));
}
bool is_bool(const std::string& v, bool& out) {
  const std::string lo = lower(trim(v));
  if (lo == "true" || lo == "yes" || lo == "y") { out = true; return true; }
  if (lo == "false" || lo == "no" || lo == "n") { out = false; return true; }
  return false;
}

// Words of a column header or JSON key: snake, kebab, dotted and camel case split, lower-cased ("p99LatencyMs" -> p99 latency ms).
std::vector<std::string> header_words(const std::string& h) {
  std::vector<std::string> out;
  std::string cur;
  for (size_t i = 0; i < h.size(); i++) {
    const unsigned char c = (unsigned char)h[i];
    if (!isalnum(c) && c < 0x80 && c != '%') { if (!cur.empty()) out.push_back(cur); cur.clear(); continue; }
    if (isupper(c) && !cur.empty() && (islower((unsigned char)h[i - 1]) || (i + 1 < h.size() && islower((unsigned char)h[i + 1]) && isupper((unsigned char)h[i - 1]))))
      { out.push_back(cur); cur.clear(); }
    cur += (char)tolower(c);
  }
  if (!cur.empty()) out.push_back(cur);
  return out;
}

const Rel* rel_by_verb(const char* verb) {
  for (auto& r : RELS) if (!strcmp(r.verb, verb)) return &r;
  return nullptr;
}

// What a column (or JSON key) holds.
struct Col {
  enum Kind { attribute, relation, note, scope, key } kind = attribute;
  std::string header, attr, unit;  // attribute: the words of what is measured, and the unit its values are in ("" none)
  const Rel* rel = nullptr;        // relation: the verb ("depends_on": " depends on "; "owner": " is owned by ")
  char dim = 0;                    // scope: t(ime), r(egion), e(nvironment), c(lient), p(opulation), k (condition)
  int limit = 0;                   // attribute: -1 a maximum ("max_latency_ms"), +1 a minimum, 0 a value
  std::string type;                // values name entities of this type ("database": "Postgres" is a datastore); "" values are values
  bool flag_is = false, flag_has = false;  // boolean attribute written "is_x" / "has_x"
};

Col classify(const std::string& header) {
  Col c;
  c.header = header;
  auto w = header_words(header);
  const std::string j = join(w, " ");
  static actor::Lazy<const std::set<std::string>> keys_;
  const std::set<std::string>& keys = keys_([] { return std::set<std::string>{"name", "id", "key", "title", "entity", "subject", "item", "component", "service", "system",
                                             "app", "application", "host", "resource", "job", "api", "database", "db", "queue", "cache",
                                             "endpoint", "module", "package", "library", "product", "feature", "project", "metric", "node",
                                             "service name", "component name", "system name", "name id"}; });
  static const std::pair<const char*, char> scopes[] = {
      {"region", 'r'}, {"country", 'r'}, {"geo", 'r'}, {"location", 'r'}, {"zone", 'r'}, {"area", 'r'}, {"env", 'e'}, {"environment", 'e'},
      {"stage", 'e'}, {"tier", 'e'}, {"client", 'c'}, {"platform", 'c'}, {"device", 'c'}, {"os", 'c'}, {"browser", 'c'},
      {"population", 'p'}, {"cohort", 'p'}, {"segment", 'p'}, {"audience", 'p'}, {"date", 't'}, {"day", 't'}, {"time", 't'},
      {"timestamp", 't'}, {"ts", 't'}, {"period", 't'}, {"quarter", 't'}, {"month", 't'}, {"year", 't'}, {"week", 't'}, {"as of", 't'},
      {"observed at", 't'}, {"updated at", 't'}, {"created at", 't'}, {"when", 't'}, {"valid from", 't'}, {"condition", 'k'}};
  static actor::Lazy<const std::set<std::string>> notes_;
  const std::set<std::string>& notes = notes_([] { return std::set<std::string>{"note", "notes", "comment", "comments", "description", "desc", "summary", "remark", "remarks",
                                              "details", "text", "message", "msg", "reason", "rationale", "statement", "claim"}; });
  static const std::pair<const char*, const char*> rels[] = {
      {"depends on", " depends on "}, {"dependencies", " depends on "}, {"dependency", " depends on "}, {"deps", " depends on "},
      {"requires", " depends on "}, {"relies on", " depends on "}, {"uses", " uses "}, {"calls", " calls "}, {"blocks", " blocks "},
      {"blocked by", " is blocked by "}, {"part of", " is part of "}, {"parent", " is part of "}, {"supersedes", " supersedes "},
      {"replaces", " replaces "}, {"superseded by", " is superseded by "}, {"replaced by", " is replaced by "}, {"mitigates", " mitigates "},
      {"mitigated by", " is mitigated by "}, {"constrains", " constrains "}, {"constrained by", " is constrained by "},
      {"governed by", " is governed by "}, {"measures", " measures "}, {"monitors", " monitors "}, {"monitored by", " is monitored by "},
      {"measured by", " is measured by "}, {"contradicts", " contradicts "}, {"used by", " is used by "}, {"called by", " is called by "},
      {"depended on by", " is depended on by "}, {"dependents", " is depended on by "}, {"required by", " is required by "},
      {"owner", " is owned by "}, {"owners", " is owned by "}, {"owned by", " is owned by "}, {"team", " is owned by "},
      {"owning team", " is owned by "}, {"owner team", " is owned by "}, {"maintainer", " is owned by "}, {"maintainers", " is owned by "}};
  if (w.empty()) return c;
  if (keys.count(j)) { c.kind = Col::key; c.type = type_of_head(expand_abbr(w.back())); return c; }
  for (auto& s : scopes) if (j == s.first) { c.kind = Col::scope; c.dim = s.second; return c; }
  if (notes.count(j)) { c.kind = Col::note; return c; }
  for (auto& r : rels) if (j == r.first) {
    c.kind = Col::relation; c.rel = rel_by_verb(r.second);
    if (j.find("team") != std::string::npos || j.find("owner") != std::string::npos) c.type = "team";
    return c;
  }
  // An attribute: a unit word last ("latency_ms"), a bound word first or last ("max_latency", "latency_limit").
  if (w.size() > 1) {
    const std::string& u = w.back();
    const std::string unit = u == "pct" || u == "percent" || u == "%" ? "%" : u == "secs" || u == "sec" ? "s" : u;
    for (auto& x : UNITS) if (unit == x.w && strlen(x.w) > 1 && strcmp(x.w, "x")) { c.unit = unit; w.pop_back(); break; }
    if (c.unit.empty() && unit == "%") { c.unit = "%"; w.pop_back(); }
  }
  if (w.size() > 1 && (w[0] == "max" || w[0] == "maximum")) { c.limit = -1; w.erase(w.begin()); }
  else if (w.size() > 1 && (w[0] == "min" || w[0] == "minimum")) { c.limit = 1; w.erase(w.begin()); }
  else if (w.size() > 1 && (w.back() == "limit" || w.back() == "max" || w.back() == "cap")) { c.limit = -1; w.pop_back(); }
  else if (w.size() > 1 && (w.back() == "min" || w.back() == "floor")) { c.limit = 1; w.pop_back(); }
  if (w.size() > 1 && w[0] == "is") { c.flag_is = true; w.erase(w.begin()); }
  else if (w.size() > 1 && w[0] == "has") { c.flag_has = true; w.erase(w.begin()); }
  c.attr = join(w, " ");
  if (c.unit.empty() && !c.limit) c.type = type_of_head(expand_abbr(w.back()));
  return c;
}

// The scope a scope column's value gives, normalized the way prose scope is ("2025-03-01T10:00Z" -> 2025-03-01, "prod" -> production).
void add_scope(Scope& sc, char dim, const std::string& value) {
  const std::string v = trim(value);
  if (v.empty()) return;
  const Scope p = scope_of("in " + v);
  auto set = [](std::string& f, const std::string& x) { if (!x.empty() && f.find(x) == std::string::npos) f += (f.empty() ? "" : ", ") + x; };
  switch (dim) {
    case 't': {
      std::string t = p.time;
      if (t.empty() && v.size() >= 10 && is_iso_date(v.substr(0, 10))) t = v.substr(0, 10);
      if (t.empty() && v.size() == 7 && is_year(v.substr(0, 4)) && v[4] == '-' && (v[5] == 'Q' || v[5] == 'q' || v[5] == 'H' || v[5] == 'h'))
        t = v.substr(0, 4) + "-" + (char)toupper((unsigned char)v[5]) + v[6];  // 2025-Q3
      set(sc.time, t);
      break;
    }
    case 'r': set(sc.region, p.region.empty() ? v : p.region); break;
    case 'e': set(sc.env, p.env.empty() ? lower(v) : p.env); break;
    case 'c': set(sc.client, p.client.empty() ? v : p.client); break;
    case 'p': set(sc.pop, p.pop.empty() ? v : p.pop); break;
    case 'k': set(sc.cond, v); break;
  }
}
void merge_scope(Scope& into, const Scope& from) {
  auto m = [](std::string& f, const std::string& x) { if (!x.empty()) f = x; };
  m(into.time, from.time); m(into.region, from.region); m(into.env, from.env); m(into.client, from.client); m(into.pop, from.pop); m(into.cond, from.cond);
}

// The statements of one structured value: a subject (the row's key; "" none), a column and its value (raw bytes [a, a + n),
// `exact` when those bytes are the value as written, so a part of it can be cited).
struct Lowering {
  const std::string& raw;
  const LineIndex& li;
  std::vector<Piece>& out;

  Piece base(const std::string& reading, size_t a, size_t n, const std::string& origin) {
    Piece p;
    p.s = {collapse(reading), li.at(a), a, n};
    p.origin = origin;
    p.structural = true;
    return p;
  }
  // Prose inside a structured value (a note, a description): its sentences, each cited exactly when the bytes are the text as
  // written; the subject leads a sentence that does not mention it ("must not exceed 300 ms" -> "Checkout Service: must ...").
  void prose(const std::string& subject, const std::string& subj_type, const std::string& text, size_t a, size_t n, bool exact,
             const std::string& origin, const Scope* sc) {
    std::vector<Sentence> ss;
    if (exact) ss = sentences({line_from(raw, a, a + n, li.at(a))});
    else { std::string t = collapse(text); if (!t.empty()) ss.push_back({t, li.at(a), a, n}); }
    for (auto& s : ss) {
      Piece p;
      p.s = s;
      p.origin = origin;
      if (!subject.empty() && lower(s.text).find(lower(subject)) == std::string::npos) {
        p.s.text = subject + ": " + s.text;
        p.prefix = subject.size() + 2;
        p.names.push_back({subject, subj_type});
      }
      if (sc) { p.scope = *sc; p.has_scope = true; }
      out.push_back(p);
    }
  }
  static std::string scope_text(const Scope& sc) {
    std::string t;
    auto add = [&](const char* k, const std::string& v) { if (!v.empty()) t += (t.empty() ? "" : ", ") + std::string(k) + " " + v; };
    add("in", sc.region); add("in", sc.env); add("on", sc.client); add("for", sc.pop); add("when", sc.cond); add("as of", sc.time);
    return t.empty() ? "" : " (" + t + ")";
  }
  // One cell or value. Values of a relation column are split on ";" and "," into one relation each.
  void value(const std::string& subject, const std::string& subj_type, const Col& c, const std::string& v, size_t a, size_t n,
             bool exact, const std::string& origin, const Scope& sc) {
    if (is_null_value(v)) return;
    const std::string stext = scope_text(sc);
    const bool scoped = !stext.empty();
    if (c.kind == Col::note || (c.kind == Col::attribute && c.unit.empty() && !c.limit && c.type.empty() && !is_number(v) &&
                                std::count(v.begin(), v.end(), ' ') >= 4 && strchr(".!?", trim(v).back()))) {
      prose(subject, subj_type, v, a, n, exact, origin, scoped ? &sc : nullptr);
      return;
    }
    if (c.kind == Col::relation) {
      if (subject.empty() || !c.rel) return;
      size_t p = 0;
      while (p <= v.size()) {
        size_t e = v.find_first_of(";,", p);
        if (e == std::string::npos) e = v.size();
        size_t s0 = p;
        while (s0 < e && isspace((unsigned char)v[s0])) s0++;
        size_t e0 = e;
        while (e0 > s0 && isspace((unsigned char)v[e0 - 1])) e0--;
        const std::string part = v.substr(s0, e0 - s0);
        if (!is_null_value(part)) {
          Piece pc = base(subject + c.rel->verb + part + stext + ".", exact ? a + s0 : a, exact ? e0 - s0 : n, origin);
          pc.names = {{subject, subj_type}, {part, c.type}};
          pc.rel.rel = c.rel;
          pc.rel.subj = c.rel->passive ? part : subject;
          pc.rel.obj = c.rel->passive ? subject : part;
          if (scoped) { pc.scope = sc; pc.has_scope = true; }
          out.push_back(pc);
        }
        p = e + 1;
      }
      return;
    }
    // An attribute: "<subject> <attr> is <value> <unit>", a bound "must not exceed" / "must be at least", a flag "is (not) <attr>".
    const std::string val = trim(v);
    const std::string who = subject.empty() ? "" : subject + " ";
    std::string r;
    bool flag;
    if (is_bool(val, flag) && !c.attr.empty()) {
      if (subject.empty()) r = c.attr + " is " + (flag ? "true" : "false");
      else if (c.flag_has) r = subject + (flag ? " has " : " does not have ") + c.attr;
      else r = subject + (flag ? " is " : " is not ") + c.attr;
    } else {
      std::string amount = val;
      if (is_number(val) && !c.unit.empty()) amount = c.unit == "%" ? val + "%" : val + " " + c.unit;
      const char* verb = c.limit < 0 ? " must not exceed " : c.limit > 0 ? " must be at least " : " is ";
      r = who + (c.attr.empty() ? c.header : c.attr) + verb + amount;
    }
    Piece pc = base(r + stext + ".", a, n, origin);
    if (!subject.empty()) pc.names.push_back({subject, subj_type});
    if (!c.type.empty() && !is_number(val) && !is_bool(val, flag)) pc.names.push_back({val, c.type});
    if (scoped) { pc.scope = sc; pc.has_scope = true; }
    out.push_back(pc);
  }
};

// ---- tables ----
struct Cell { size_t a, b; std::string v; bool exact; };  // raw bytes [a, b) of the value (inside quotes), decoded value
std::vector<Cell> split_row(const std::string& raw, size_t a, size_t b, char d) {
  std::vector<Cell> cells;
  if (d == '|') {  // Markdown: outer pipes are not cells
    while (a < b && isspace((unsigned char)raw[a])) a++;
    while (b > a && isspace((unsigned char)raw[b - 1])) b--;
    if (a < b && raw[a] == '|') a++;
    if (b > a && raw[b - 1] == '|') b--;
  }
  size_t i = a;
  while (i <= b) {
    while (i < b && (raw[i] == ' ' || raw[i] == '\r')) i++;
    Cell c{i, i, "", true};
    if (i < b && raw[i] == '"') {  // quoted: "" is a quote
      size_t j = i + 1;
      c.a = j;
      for (; j < b; j++) {
        if (raw[j] == '"') { if (j + 1 < b && raw[j + 1] == '"') { c.v += '"'; c.exact = false; j++; continue; } break; }
        c.v += raw[j];
      }
      c.b = j;
      i = j + 1;
      while (i < b && raw[i] != d) i++;
    } else {
      size_t j = i;
      while (j < b && raw[j] != d) j++;
      size_t e = j;
      while (e > i && isspace((unsigned char)raw[e - 1])) e--;
      c.b = e;
      c.v = raw.substr(i, e - i);
      i = j;
    }
    cells.push_back(c);
    if (i >= b) break;
    i++;  // past the delimiter
    if (i == b) { cells.push_back({b, b, "", true}); break; }
  }
  return cells;
}
bool md_separator(const std::string& l) {
  bool dash = false;
  for (char c : l) { if (c == '-') dash = true; else if (c != '|' && c != ':' && c != ' ' && c != '\t') return false; }
  return dash;
}
// The delimiter of a table: every non-empty line (Markdown separators aside) splits into the same number (>= 2) of cells, and a
// comma or semicolon header has short cells that do not end sentences. 0: not a table.
char table_delimiter(const std::string& raw) {
  std::vector<std::pair<size_t, size_t>> ls;
  for (size_t p = 0; p <= raw.size();) {
    size_t e = std::min(raw.find('\n', p), raw.size());
    if (!trim(raw.substr(p, e - p)).empty() && !md_separator(raw.substr(p, e - p))) ls.push_back({p, e});
    p = e + 1;
  }
  if (ls.size() < 2) return 0;
  for (char d : {'\t', '|', ',', ';'}) {
    size_t n = 0;
    bool ok = true;
    for (auto& [a, b] : ls) {
      auto cs = split_row(raw, a, b, d);
      if (cs.size() < 2 || (n && cs.size() != n)) { ok = false; break; }
      n = cs.size();
    }
    if (!ok) continue;
    if (d == ',' || d == ';')
      for (auto& c : split_row(raw, ls[0].first, ls[0].second, d))
        if (c.v.size() > 40 || c.v.empty() || c.v.back() == '.') ok = false;
    if (ok) return d;
  }
  return 0;
}

void lower_table(const std::string& raw, const LineIndex& li, std::vector<Piece>& out) {
  const char d = table_delimiter(raw);
  std::vector<std::vector<Cell>> rows;
  for (size_t p = 0; p <= raw.size();) {
    size_t e = std::min(raw.find('\n', p), raw.size());
    const std::string l = raw.substr(p, e - p);
    if (!trim(l).empty() && !md_separator(l)) rows.push_back(split_row(raw, p, e, d));
    p = e + 1;
  }
  if (rows.size() < 2) return;
  std::vector<Col> cols;
  for (auto& h : rows[0]) cols.push_back(classify(h.v));
  // The key: a key-named column, else the first attribute column whose values are mostly not numbers.
  int key = -1;
  for (size_t c = 0; c < cols.size() && key < 0; c++) if (cols[c].kind == Col::key) key = (int)c;
  for (size_t c = 0; c < cols.size() && key < 0; c++) {
    if (cols[c].kind != Col::attribute || !cols[c].unit.empty()) continue;
    size_t text = 0, n = 0;
    for (size_t r = 1; r < rows.size(); r++) if (c < rows[r].size() && !is_null_value(rows[r][c].v)) { n++; if (!is_number(rows[r][c].v)) text++; }
    if (n && text * 2 > n) key = (int)c;
  }
  std::string key_type = key >= 0 ? cols[key].type : "";
  Lowering L{raw, li, out};
  for (size_t r = 1; r < rows.size(); r++) {
    const auto& row = rows[r];
    Scope sc;
    for (size_t c = 0; c < cols.size() && c < row.size(); c++) if (cols[c].kind == Col::scope) add_scope(sc, cols[c].dim, row[c].v);
    const std::string subject = key >= 0 && (size_t)key < row.size() && !is_null_value(row[key].v) ? trim(row[key].v) : "";
    if (key >= 0 && subject.empty()) continue;  // a row without its key states nothing about anything
    if (key < 0) {  // no key: the row is the statement ("a is 1, b is 2")
      std::string r_text;
      for (size_t c = 0; c < cols.size() && c < row.size(); c++) {
        if (cols[c].kind == Col::scope || is_null_value(row[c].v)) continue;
        std::string amount = trim(row[c].v);
        if (is_number(amount) && !cols[c].unit.empty()) amount = cols[c].unit == "%" ? amount + "%" : amount + " " + cols[c].unit;
        r_text += (r_text.empty() ? "" : ", ") + (cols[c].attr.empty() ? cols[c].header : cols[c].attr) + " is " + amount;
      }
      if (r_text.empty()) continue;
      const size_t a = row.front().a, b = row.back().b;
      Piece p = L.base(r_text + Lowering::scope_text(sc) + ".", a, b - a, "{\"row\":" + std::to_string(r) + "}");
      if (!Lowering::scope_text(sc).empty()) { p.scope = sc; p.has_scope = true; }
      out.push_back(p);
      continue;
    }
    for (size_t c = 0; c < cols.size() && c < row.size(); c++) {
      if ((int)c == key || cols[c].kind == Col::scope || cols[c].kind == Col::key) continue;
      const Cell& cell = row[c];
      const std::string origin = "{\"row\":" + std::to_string(r) + ",\"column\":" + jstr(cols[c].header) + ",\"key\":" + jstr(subject) + "}";
      L.value(subject, key_type, cols[c], cell.v, cell.a, cell.b - cell.a, cell.exact, origin, sc);
    }
  }
}

// ---- JSON ----
struct JNode {
  char t = 'z';  // o(bject) a(rray) s(tring) n(umber) b(oolean) z (null)
  size_t a = 0, b = 0;  // raw bytes of the value (a string: inside its quotes)
  bool exact = true;    // a string without escapes: its bytes are its value
  std::string s;        // a scalar's value as text
  std::vector<std::pair<std::string, JNode>> kids;  // members (arrays: keys "")
};
struct JParser {
  const std::string& t;
  size_t i = 0;
  int depth = 0;
  void ws() { while (i < t.size() && isspace((unsigned char)t[i])) i++; }
  static void utf8(std::string& o, unsigned cp) {
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) { o += (char)(0xC0 | cp >> 6); o += (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { o += (char)(0xE0 | cp >> 12); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    else { o += (char)(0xF0 | cp >> 18); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
  }
  bool hex4(unsigned& v) {
    if (i + 4 > t.size()) return false;
    v = 0;
    for (int k = 0; k < 4; k++) {
      const char c = t[i + k];
      v = v * 16 + (isdigit((unsigned char)c) ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : 99);
      if (v > 0xFFFF) return false;
    }
    i += 4;
    return true;
  }
  bool str(JNode& n) {
    if (i >= t.size() || t[i] != '"') return false;
    n.t = 's'; n.a = ++i;
    while (i < t.size() && t[i] != '"') {
      const unsigned char c = (unsigned char)t[i];
      if (c < 0x20) return false;
      if (c != '\\') { n.s += (char)c; i++; continue; }
      n.exact = false;
      if (++i >= t.size()) return false;
      const char e = t[i++];
      switch (e) {
        case 'n': n.s += '\n'; break; case 't': n.s += '\t'; break; case 'r': n.s += '\r'; break;
        case 'b': n.s += '\b'; break; case 'f': n.s += '\f'; break;
        case '"': case '\\': case '/': n.s += e; break;
        case 'u': {
          unsigned cp;
          if (!hex4(cp)) return false;
          if (cp >= 0xD800 && cp < 0xDC00) {
            unsigned lo2;
            if (i + 6 <= t.size() && t[i] == '\\' && t[i + 1] == 'u') { i += 2; if (!hex4(lo2)) return false;
              cp = lo2 >= 0xDC00 && lo2 < 0xE000 ? 0x10000 + ((cp - 0xD800) << 10) + (lo2 - 0xDC00) : 0xFFFD; }
            else cp = 0xFFFD;
          } else if (cp >= 0xDC00 && cp < 0xE000) cp = 0xFFFD;
          utf8(n.s, cp);
          break;
        }
        default: return false;
      }
    }
    if (i >= t.size()) return false;
    n.b = i++;
    return true;
  }
  bool val(JNode& n) {
    ws();
    if (i >= t.size()) return false;
    const char c = t[i];
    if (c == '"') return str(n);
    if (c == '{' || c == '[') {
      if (++depth > 64) return false;
      n.t = c == '{' ? 'o' : 'a'; n.a = i++;
      ws();
      const char close = c == '{' ? '}' : ']';
      if (i < t.size() && t[i] == close) { n.b = ++i; depth--; return true; }
      for (;;) {
        std::string k;
        if (n.t == 'o') {
          ws();
          JNode kn;
          if (!str(kn)) return false;
          k = kn.s;
          ws();
          if (i >= t.size() || t[i] != ':') return false;
          i++;
        }
        JNode v;
        if (!val(v)) return false;
        n.kids.push_back({k, std::move(v)});
        ws();
        if (i < t.size() && t[i] == ',') { i++; continue; }
        if (i < t.size() && t[i] == close) { n.b = ++i; depth--; return true; }
        return false;
      }
    }
    size_t j = i;
    while (j < t.size() && (isalnum((unsigned char)t[j]) || t[j] == '-' || t[j] == '+' || t[j] == '.')) j++;
    const std::string w = t.substr(i, j - i);
    if (w == "true" || w == "false") n.t = 'b';
    else if (w == "null") n.t = 'z';
    else if (is_number(w)) n.t = 'n';
    else return false;
    n.s = w; n.a = i; n.b = j; i = j;
    return true;
  }
};

// Every top-level JSON value of the source: one document, or one per line (JSON Lines). False when it is not JSON.
bool parse_json(const std::string& raw, std::vector<JNode>& docs) {
  JParser p{raw};
  for (;;) {
    p.ws();
    if (p.i >= raw.size()) return !docs.empty();
    JNode n;
    if (!p.val(n)) return false;
    docs.push_back(std::move(n));
  }
}

std::string json_pointer(const std::string& base, const std::string& key) {
  std::string k;
  for (char c : key) { if (c == '~') k += "~0"; else if (c == '/') k += "~1"; else k += c; }
  return base + "/" + k;
}
std::string singular(const std::string& w) {
  if (w.size() > 3 && w.compare(w.size() - 3, 3, "ies") == 0) return w.substr(0, w.size() - 3) + "y";
  if (w.size() > 3 && w.back() == 's' && w[w.size() - 2] != 's') return w.substr(0, w.size() - 1);
  return w;
}

struct JWalk {
  Lowering& L;
  struct Ctx { std::string subj, subj_type, prefix, parent; Scope sc; int bound = 0; };
  static int bound_key(const std::string& key) {  // members of "limits", "max", "slo" ... are bounds
    static actor::Lazy<const std::set<std::string>> k_;
    const std::set<std::string>& k = k_([] { return std::set<std::string>{"limits", "limit", "thresholds", "threshold", "max", "maximum", "maximums", "bounds", "quotas",
                                            "quota", "slo", "slos", "sla", "budgets", "budget", "caps", "ceilings"}; });
    static actor::Lazy<const std::set<std::string>> m_;
    const std::set<std::string>& m = m_([] { return std::set<std::string>{"min", "minimum", "minimums", "floors", "floor"}; });
    const std::string j = join(header_words(key), " ");
    return k.count(j) ? -1 : m.count(j) ? 1 : 0;
  }
  static bool container(const std::string& key) {
    static actor::Lazy<const std::set<std::string>> k_;
    const std::set<std::string>& k = k_([] { return std::set<std::string>{"items", "data", "entries", "records", "results", "nodes", "components", "entities",
                                            "resources", "children", "members", "objects", "rows", "elements", "list"}; });
    auto w = header_words(key);
    if (w.empty()) return false;
    return k.count(join(w, " ")) || (w.size() == 1 && singular(w[0]) != w[0] && *type_of_head(expand_abbr(singular(w[0]))));
  }
  static std::string hint(const std::string& key) {  // "services" -> service
    auto w = header_words(key);
    return w.empty() ? "" : type_of_head(expand_abbr(singular(w.back())));
  }
  // The member that names an object: a key column's name with a text value.
  static int name_member(const JNode& o) {
    for (size_t k = 0; k < o.kids.size(); k++)
      if (o.kids[k].second.t == 's' && classify(o.kids[k].first).kind == Col::key && !is_null_value(o.kids[k].second.s)) return (int)k;
    return -1;
  }
  void scalar(const Ctx& c, const std::string& key, const JNode& v, const std::string& path) {
    if (v.t == 'z') return;
    Col col = classify(key);
    if (col.kind == Col::scope) return;
    if (col.kind == Col::key) col.kind = Col::attribute;
    if (col.kind == Col::attribute && c.bound && !col.limit && v.t == 'n') col.limit = c.bound;
    if (!c.prefix.empty() && col.kind == Col::attribute) col.attr = c.prefix + (col.attr.empty() ? col.header : col.attr);
    L.value(c.subj, c.subj_type, col, v.s, v.a, v.b - v.a, v.t != 's' || v.exact, "{\"path\":" + jstr(path) + "}", c.sc);
  }
  void object(const JNode& o, Ctx c, const std::string& path) {
    const int nm = name_member(o);
    if (nm >= 0) {
      c.subj = trim(o.kids[nm].second.s);
      c.subj_type = classify(o.kids[nm].first).type;
      if (c.subj_type.empty()) c.subj_type = hint(c.parent);
      c.prefix.clear();
    }
    for (auto& [k, v] : o.kids) { const Col col = classify(k); if (col.kind == Col::scope && v.t != 'o' && v.t != 'a') add_scope(c.sc, col.dim, v.s); }
    for (size_t i = 0; i < o.kids.size(); i++) {
      if ((int)i == nm) continue;
      const std::string& k = o.kids[i].first;
      const JNode& v = o.kids[i].second;
      const std::string p = json_pointer(path, k);
      if (v.t != 'o' && v.t != 'a') { scalar(c, k, v, p); continue; }
      const Col col = classify(k);
      if (v.t == 'a') {
        for (size_t e = 0; e < v.kids.size(); e++) {
          const JNode& x = v.kids[e].second;
          const std::string pe = p + "/" + std::to_string(e);
          if (x.t == 'o') {
            Ctx cc = c; cc.parent = k;
            if (col.kind == Col::relation && name_member(x) >= 0 && !c.subj.empty()) scalar(c, k, x.kids[name_member(x)].second, pe);
            if (name_member(x) < 0 && !container(k) && !c.subj.empty()) cc.prefix = c.prefix + join(header_words(k), " ") + " ";
            object(x, cc, pe);
          } else if (x.t != 'a') scalar(c, k, x, pe);
        }
        continue;
      }
      // A nested object: named by a member; else its key names it when nothing above does or it sits in a container; else its
      // members are attributes under its key ("limits": {"latency_ms": 300} -> "limits latency").
      Ctx cc = c; cc.parent = k;
      if (name_member(v) >= 0) object(v, cc, p);
      else if (container(k)) {
        for (auto& [kk, vv] : v.kids) {
          const std::string pk = json_pointer(p, kk);
          if (vv.t == 'o') { Ctx ci = c; ci.parent = k; ci.subj = kk; ci.subj_type = hint(k); ci.prefix.clear(); object(vv, ci, pk); }
          else if (vv.t != 'a') scalar(c, kk, vv, pk);
        }
      } else if (c.subj.empty() && col.kind == Col::attribute && col.unit.empty() && !col.limit) {
        cc.subj = k; cc.subj_type = hint(c.parent); cc.prefix.clear();
        object(v, cc, p);
      } else if (bound_key(k)) {
        cc.bound = bound_key(k);
        object(v, cc, p);
      } else {
        cc.prefix = c.prefix + join(header_words(k), " ") + " ";
        object(v, cc, p);
      }
    }
  }
  void top(const JNode& n, const std::string& path) {
    Ctx c;
    if (n.t == 'o') object(n, c, path);
    else if (n.t == 'a') {
      for (size_t e = 0; e < n.kids.size(); e++) {
        const JNode& x = n.kids[e].second;
        if (x.t == 'o' || x.t == 'a') top(x, path + "/" + std::to_string(e));
        else if (x.t == 's') L.prose("", "", x.s, x.a, x.b - x.a, x.exact, "{\"path\":" + jstr(path + "/" + std::to_string(e)) + "}", nullptr);
      }
    } else if (n.t == 's') L.prose("", "", n.s, n.a, n.b - n.a, n.exact, "{\"path\":" + jstr(path) + "}", nullptr);
  }
};

bool lower_json(const std::string& raw, const LineIndex& li, std::vector<Piece>& out, bool& lines) {
  std::vector<JNode> docs;
  if (!parse_json(raw, docs)) return false;
  lines = docs.size() > 1;
  Lowering L{raw, li, out};
  JWalk w{L};
  for (size_t d = 0; d < docs.size(); d++) w.top(docs[d], lines ? "/" + std::to_string(d) : "");
  return true;
}

// ---- logs ----
// "2025-03-01T10:00:00Z ERROR checkout-service: timeout ..." / "[2025-03-01 10:00:00] [WARN] [ledger] slow": the time, the level
// and the component are read off; the message is prose about the component, dated by the line.
const char* log_level(const std::string& w) {
  static const std::pair<const char*, const char*> k[] = {
      {"trace", "TRACE"}, {"debug", "DEBUG"}, {"info", "INFO"}, {"notice", "NOTICE"}, {"warn", "WARN"}, {"warning", "WARN"},
      {"error", "ERROR"}, {"err", "ERROR"}, {"fatal", "FATAL"}, {"critical", "CRITICAL"}, {"crit", "CRITICAL"}, {"severe", "ERROR"}};
  const std::string lo = lower(w);
  for (auto& p : k) if (lo == p.first) return p.second;
  return nullptr;
}
bool log_line_start(const std::string& l) {
  size_t i = 0;
  while (i < l.size() && (l[i] == '[' || l[i] == ' ')) i++;
  return l.size() > i + 10 && isdigit((unsigned char)l[i]) && l[i + 4] == '-' && l[i + 7] == '-' && is_iso_date(l.substr(i, 10));
}
// A log: most lines that are not continuations (indented, "at ...") start with a date or a [date].
bool is_log(const std::string& raw) {
  int starts = 0, n = 0;
  for (size_t p = 0; p < raw.size();) {
    const size_t e = std::min(raw.find('\n', p), raw.size());
    const std::string l = raw.substr(p, e - p);
    p = e + 1;
    if (trim(l).empty() || isspace((unsigned char)l[0]) || lower(trim(l)).rfind("at ", 0) == 0) continue;
    n++;
    if (log_line_start(l)) starts++;
  }
  return starts > 0 && starts * 2 >= n;
}
void lower_log(const std::string& raw, const LineIndex& li, std::vector<Piece>& out) {
  for (size_t p = 0; p <= raw.size();) {
    const size_t e = std::min(raw.find('\n', p), raw.size());
    size_t i = p;
    auto skip_ws = [&]() { while (i < e && isspace((unsigned char)raw[i])) i++; };
    auto token = [&](bool& bracket) {  // the next word, or a [bracketed] one without its brackets
      skip_ws();
      bracket = i < e && raw[i] == '[';
      size_t a = i + (bracket ? 1 : 0), j = a;
      while (j < e && (bracket ? raw[j] != ']' : !isspace((unsigned char)raw[j]))) j++;
      return std::make_pair(a, j);
    };
    std::string date, time, level, comp;
    const std::string whole = raw.substr(p, e - p);
    if (trim(whole).empty()) { p = e + 1; continue; }
    bool br;
    if (log_line_start(whole)) {
      auto [a, b] = token(br);
      std::string ts = raw.substr(a, b - a);
      i = br ? std::min(b + 1, e) : b;
      date = ts.substr(0, 10);
      if (ts.size() == 10) {  // "2025-03-01 10:00:00": the time is the next word
        size_t save = i;
        auto [ta, tb] = token(br);
        std::string t2 = raw.substr(ta, tb - ta);
        if (!br && t2.size() >= 5 && isdigit((unsigned char)t2[0]) && t2[2] == ':') { time = t2; i = tb; } else i = save;
      } else time = ts.substr(11);
    } else if (!whole.empty() && (isspace((unsigned char)whole[0]) || lower(trim(whole)).rfind("at ", 0) == 0)) {
      p = e + 1; continue;  // a continuation line (a stack frame): not a statement of its own
    }
    {
      size_t save = i;
      auto [a, b] = token(br);
      std::string w = raw.substr(a, b - a);
      if (!w.empty() && w.back() == ':') w.pop_back();
      if (const char* lv = log_level(w)) { level = lv; i = br ? std::min(b + 1, e) : b; } else i = save;
    }
    {
      size_t save = i;
      auto [a, b] = token(br);
      std::string w = raw.substr(a, b - a);
      if (br && !w.empty()) { comp = w; i = std::min(b + 1, e); }
      else if (!br && w.size() > 1 && w.back() == ':' && w.find(':') == w.size() - 1) { comp = w.substr(0, w.size() - 1); i = b; }
      else i = save;
    }
    skip_ws();
    size_t me = e;
    while (me > i && isspace((unsigned char)raw[me - 1])) me--;
    if (me > i) {
      Line l = line_from(raw, i, me, li.at(i));
      Sentence s{l.text, l.no, i, me - i};
      Piece pc;
      pc.s = s;
      if (!comp.empty()) { pc.s.text = comp + ": " + s.text; pc.prefix = comp.size() + 2; pc.names.push_back({comp, ""}); }
      if (!date.empty()) { pc.s.text += " (" + date + ")"; pc.scope.time = date; pc.has_scope = true; }
      std::string o;
      if (!date.empty()) o += "\"time\":" + jstr(date + (time.empty() ? "" : "T" + time));
      if (!level.empty()) o += std::string(o.empty() ? "" : ",") + "\"level\":" + jstr(level);
      if (!comp.empty()) o += std::string(o.empty() ? "" : ",") + "\"component\":" + jstr(comp);
      pc.origin = "{" + o + "}";
      out.push_back(pc);
    }
    p = e + 1;
  }
}

// ---- unified diffs ----
bool is_diff(const std::string& raw) {
  bool minus = false, plus = false, hunk = false;
  for (size_t p = 0; p < raw.size();) {
    const size_t e = std::min(raw.find('\n', p), raw.size());
    const std::string l = raw.substr(p, e - p);
    if (l.rfind("diff --git ", 0) == 0) return true;
    if (l.rfind("--- ", 0) == 0) minus = true;
    else if (l.rfind("+++ ", 0) == 0 && minus) plus = true;
    else if (l.rfind("@@ -", 0) == 0) hunk = true;
    p = e + 1;
  }
  return (minus && plus) || (hunk && plus);
}
// A configuration line "key: value" / "key = value" ("  cache_ttl: 30m", "\"timeout_ms\": 500,"): the key and the value's raw
// bytes. Outside a configuration file (by its extension) only a lower-case key with a short value counts, so prose such as
// "Decision: Marcus is shipping a cache." stays prose.
struct KV { std::string key, val; size_t a = 0, b = 0; };
bool config_file(const std::string& file) {
  const size_t dot = file.rfind('.');
  if (dot == std::string::npos) return file.rfind(".env", 0) == 0;
  static actor::Lazy<const std::set<std::string>> ext_;
  const std::set<std::string>& ext = ext_([] { return std::set<std::string>{"yaml", "yml", "json", "toml", "ini", "env", "conf", "cfg", "properties", "tfvars", "hcl"}; });
  return ext.count(lower(file.substr(dot + 1))) > 0;
}
bool parse_kv(const std::string& raw, size_t p, size_t e, bool config, KV& kv) {
  size_t i = p;
  while (i < e && (raw[i] == ' ' || raw[i] == '\t')) i++;
  if (i + 1 < e && raw[i] == '-' && raw[i + 1] == ' ') { i += 2; while (i < e && raw[i] == ' ') i++; }
  if (i < e && raw[i] == '#') return false;
  const char qc = i < e && (raw[i] == '"' || raw[i] == '\'') ? raw[i] : 0;
  if (qc) i++;
  const size_t ks = i;
  while (i < e && (isalnum((unsigned char)raw[i]) || raw[i] == '_' || raw[i] == '-' || raw[i] == '.')) i++;
  const size_t ke = i;
  if (ke == ks) return false;
  if (qc) { if (i >= e || raw[i] != qc) return false; i++; }
  while (i < e && (raw[i] == ' ' || raw[i] == '\t')) i++;
  if (i >= e || (raw[i] != ':' && raw[i] != '=')) return false;
  i++;
  if (i < e && raw[i] == '/') return false;  // a URL ("https://...")
  while (i < e && isspace((unsigned char)raw[i])) i++;
  size_t vs = i, ve = e;
  for (size_t h = vs; h + 1 < ve; h++) if (raw[h] == ' ' && raw[h + 1] == '#') { ve = h; break; }  // a trailing comment
  while (ve > vs && (isspace((unsigned char)raw[ve - 1]) || raw[ve - 1] == ',' || raw[ve - 1] == ';' || raw[ve - 1] == '\r')) ve--;
  if (ve - vs >= 2 && (raw[vs] == '"' || raw[vs] == '\'') && raw[ve - 1] == raw[vs]) { vs++; ve--; }
  if (ve <= vs || raw[vs] == '{' || raw[vs] == '[' || raw[vs] == '|' || raw[vs] == '>') return false;
  kv.key = raw.substr(ks, ke - ks);
  kv.val = raw.substr(vs, ve - vs);
  kv.a = vs; kv.b = ve;
  if (!config) {
    for (char c : kv.key) if (isupper((unsigned char)c)) return false;
    if (std::count(kv.val.begin(), kv.val.end(), ' ') > 3 || strchr(".!?", kv.val.back())) return false;
  }
  return true;
}
// Added and unchanged lines are what the new version says; removed lines are kept apart (section "removed"). Headers state nothing.
// Configuration lines are read as attributes of the file's subject (the value of its key line, "service: Checkout Service"):
// "cache_ttl: 10m" -> "Checkout Service cache ttl is 10m.". A key the diff removes and adds again is an update: the added line
// says so ("is now 10m") and names the removed one it supersedes; a key it only removes is retracted ("is no longer 30m").
struct DiffLine { char m; size_t p, e; std::string origin; bool kv; KV k; };
void lower_diff_file(const std::string& raw, const LineIndex& li, const std::string& file, const std::vector<DiffLine>& ls, std::vector<Piece>& out) {
  std::string subject, subj_type;
  int subj_line = -1;
  for (int pass = 0; pass < 2 && subject.empty(); pass++)  // a key line the new version keeps, else one it removes
    for (size_t i = 0; i < ls.size(); i++)
      if (ls[i].kv && (pass == 1 || ls[i].m != '-') && classify(ls[i].k.key).kind == Col::key && !is_null_value(ls[i].k.val)) {
        subject = trim(ls[i].k.val); subj_type = classify(ls[i].k.key).type; subj_line = (int)i; break;
      }
  // Pair each added key with the removed line of the same key (in order), and each removed key left over is a retraction.
  std::map<std::string, std::vector<size_t>> removed_by_key;
  for (size_t i = 0; i < ls.size(); i++) if (ls[i].kv && ls[i].m == '-') removed_by_key[ls[i].k.key].push_back(i);
  std::map<size_t, size_t> pair_of;  // added line -> removed line
  std::set<size_t> paired;
  for (size_t i = 0; i < ls.size(); i++)
    if (ls[i].kv && ls[i].m == '+') {
      auto it = removed_by_key.find(ls[i].k.key);
      if (it == removed_by_key.end() || it->second.empty()) continue;
      pair_of[i] = it->second.front(); paired.insert(it->second.front()); it->second.erase(it->second.begin());
    }
  Lowering L{raw, li, out};
  std::map<size_t, size_t> piece_of;  // removed line -> its piece
  auto kv_piece = [&](size_t i, const std::string& origin) -> int {
    const DiffLine& d = ls[i];
    Col c = classify(d.k.key);
    if (c.kind == Col::key) c.kind = Col::attribute;
    const size_t before = out.size();
    L.value(subject, subj_type, c, d.k.val, d.k.a, d.k.b - d.k.a, true, origin, Scope{});
    return out.size() > before ? (int)before : -1;
  };
  for (size_t i = 0; i < ls.size(); i++) {
    const DiffLine& d = ls[i];
    if (!d.kv) {
      for (auto& s : sentences({line_from(raw, d.p + 1, d.e, li.at(d.p))})) {
        Piece pc;
        pc.s = s;
        pc.origin = d.origin;
        if (d.m == '-') pc.section = "removed";
        out.push_back(pc);
      }
      continue;
    }
    if ((int)i == subj_line) continue;  // the line that names the subject states nothing about it
    std::string origin = d.origin.substr(0, d.origin.size() - 1) + ",\"key\":" + jstr(d.k.key) + (subject.empty() ? "" : ",\"subject\":" + jstr(subject));
    const auto pr = pair_of.find(i);
    if (d.m == '+' && pr != pair_of.end()) origin += ",\"replaces\":" + jstr(ls[pr->second].k.val);
    if (d.m == '-') origin += std::string(",\"retracted\":") + (paired.count(i) ? "false" : "true");
    const int k = kv_piece(i, origin + "}");
    if (k < 0) continue;
    Piece& pc = out[k];
    if (d.m == '-') {
      pc.section = "removed";
      piece_of[i] = (size_t)k;
      if (!paired.count(i)) {  // removed and not set again: the new version no longer says it
        const size_t is = pc.s.text.find(" is ");
        if (is != std::string::npos) {
          Piece r = pc;
          r.section.clear();
          r.s.text = pc.s.text.substr(0, is) + " is no longer " + pc.s.text.substr(is + 4);
          r.supersedes = k;
          r.change = "retraction";
          out.push_back(r);
        }
      }
    } else if (d.m == '+' && pr != pair_of.end()) {
      const size_t is = pc.s.text.find(" is ");
      if (is != std::string::npos) pc.s.text = pc.s.text.substr(0, is) + " is now " + pc.s.text.substr(is + 4);
      const auto rp = piece_of.find(pr->second);
      if (rp != piece_of.end()) { pc.supersedes = (int)rp->second; pc.change = "override"; }
    }
  }
}
void lower_diff(const std::string& raw, const LineIndex& li, std::vector<Piece>& out) {
  std::string file;
  bool in_hunk = false;
  std::vector<DiffLine> ls;
  auto flush = [&]() { if (!ls.empty()) lower_diff_file(raw, li, file, ls, out); ls.clear(); };
  for (size_t p = 0; p <= raw.size();) {
    const size_t e = std::min(raw.find('\n', p), raw.size());
    const std::string l = raw.substr(p, e - p);
    const size_t next = e + 1;
    if (l.rfind("diff --git ", 0) == 0 || l.rfind("index ", 0) == 0 || l.rfind("new file mode", 0) == 0 ||
        l.rfind("deleted file mode", 0) == 0 || l.rfind("similarity index", 0) == 0 || l.rfind("rename ", 0) == 0 || l.rfind("Binary files", 0) == 0) {
      in_hunk = false; p = next; continue;
    }
    if (!in_hunk && l.rfind("--- ", 0) == 0) { flush(); p = next; continue; }
    if (!in_hunk && l.rfind("+++ ", 0) == 0) {
      file = trim(l.substr(4));
      const size_t tab = file.find('\t');
      if (tab != std::string::npos) file = file.substr(0, tab);
      if (file.rfind("b/", 0) == 0) file = file.substr(2);
      p = next; continue;
    }
    if (l.rfind("@@", 0) == 0) { in_hunk = true; p = next; continue; }
    if (l.empty() || l[0] == '\\') { p = next; continue; }
    const char m = l[0];
    if (in_hunk && (m == '+' || m == '-' || m == ' ')) {
      const char* change = m == '+' ? "added" : m == '-' ? "removed" : "context";
      DiffLine d{m, p, e, "{\"change\":\"" + std::string(change) + "\"" + (file.empty() ? "" : ",\"file\":" + jstr(file)) + "}", false, {}};
      d.kv = parse_kv(raw, p + 1, e, config_file(file), d.k);
      ls.push_back(std::move(d));
    }
    p = next;
  }
  flush();
}
