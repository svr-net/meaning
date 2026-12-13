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
  double conf = -1;         // a .syn line's own confidence ("conf 0.7"); -1 the format's
  bool prose = false;       // a .syn text line: prose, whose confidence starts where a document's sentence's does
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
  m(into.phase, from.phase);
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

// ---- .syn: rules, budgets, figures, what-ifs and questions written as source (docs/synaptic-language.md, step 4) ----
// A .syn source is read a line at a time. Each knowledge line is one statement: read as the sentence the rule builder would
// word (its reading) and tied to the line's bytes (provenance: the .syn file and line), its entities named by the line (a
// declared ID or a "quoted name"), its scope from its where clause. What-ifs, questions and checks state nothing: syn.check
// runs them (src/synlang.cpp).
//
//   program NAME [@ WORKSPACE]         the program's name; @ puts its statements in a workspace, as `workspace` does
//   workspace WORKSPACE
//   date YYYY-MM-DD                     when its statements apply
//   entity ID [: TYPE] "Name"           an entity the lines name by ID
//   rule   METRIC(ENTITY) <= | >= | < | > QTY [where KEY = VALUE, ...] [conf C]    must not exceed, be at least, stay below, above
//   rule   ENTITY <= QTY ...            a bound that names no metric ("Checkout Service must not exceed 300 ms.")
//   budget METRIC(ENTITY) <= QTY [headroom H%] [where ...] [conf C]                 a cap worded as a budget
//   floor  METRIC(ENTITY) >= QTY [where ...] [conf C]                               "The minimum METRIC for ENTITY is QTY."
//   claim  METRIC(ENTITY) = QTY [where ...] [conf C]                                a figure
//   claim  [not] PREDICATE(SUBJECT, OBJECT) [where ...] [conf C]                    a relation: depends_on, uses, feeds, ...
//   decide METRIC(ENTITY) = QTY [where ...] [conf C]                                a decision that sets a figure
//   text   "A sentence." [conf C]       a statement in prose: read as its words, as a document's sentence is (what syn emit
//                                       writes where a statement fits no term)
//   whatif NAME ["label"]               then indented lines: statements (one of the same kind, metric, entity and scope as
//     ...                               a program line replaces it), drop STATEMENT, and edit REF "FROM" -> "TO"
//   ask TARGET                          TARGET: "a question?", OP or OP(ARG, ...): a reasoning op that reads, never writes
//   expect TARGET[.PATH] CMP VALUE      CMP: = != < <= > >= has lacks; VALUE a literal (3, "text", true, ["a", "b"])
//   expect whatif NAME mergeable | blocked     expect program mergeable | blocked
// METRIC is a word (cache_TTL reads "cache TTL") or "quoted"; QTY a number and its unit (300 ms, 99.9%, 1,000 tokens/s); KEY
// region, env, phase or client. A TARGET's PATH picks a part of its answer (.answer, .introduced.length, .*.entity); whatif
// NAME is that what-if's report, program the program's own. # starts a comment.
struct SynTok { char k; std::string s; size_t a, b; };  // k: 'w' word, 's' "string", 'n' number, 'p' punctuation
struct SynStmt {
  std::string kind, metric, pred, ent, obj, op, value, unit, headroom;
  Scope scope;
  bool neg = false;
  double conf = -1;
  int line = 0;
  size_t a = 0, b = 0;  // the statement's bytes: its line without indent or comment
  std::string text, reading, key;
  std::vector<std::pair<std::string, std::string>> names;  // display name, declared type
};
struct SynEdit { std::string ref, from, to; int line = 0; };
struct SynWhatif { std::string name, label; int line = 0; std::vector<SynStmt> adds, drops; std::vector<SynEdit> edits; };
// What an ask or an expect looks at: 'q' a question (op ask), 'o' a reasoning op and its tab-separated arguments, 'w' a what-if's
// report, 'p' the program's own; path picks a part of the answer.
struct SynTarget { char kind = 0; std::string op, arg, name; std::vector<std::string> path; };
struct SynAsk { SynTarget t; int line = 0; std::string text; };
struct SynExpect { SynTarget t; std::string cmp, want; int line = 0; std::string text; };
struct SynIssue { int line = 0; size_t a = 0, b = 0; std::string msg; size_t ta = 0, tb = 0; };  // ta..tb: the token at fault (tb 0: the line)
struct SynProgram {
  std::string name, workspace, date;
  std::shared_ptr<const code::Module> code;  // its enum, type, fn and kernel declarations (src/syncode.cpp), if any
  std::map<std::string, std::pair<std::string, std::string>> ents;  // ID -> display name, type
  std::vector<std::string> head;  // the program, entity, workspace and date lines, as written
  std::vector<SynStmt> stmts;
  std::vector<SynWhatif> whatifs;
  std::vector<SynAsk> asks;
  std::vector<SynExpect> expects;
  std::vector<SynIssue> issues;
  // use reason: src/reason.syn's declarations in the program's scope (its lines read after the program's); each override, a
  // declaration of the program's in place of the library's of that name, for the program's own checks.
  int use_line = 0;
  size_t use_a = 0, use_b = 0;
  struct Override { std::string kind, name; int line = 0; };
  std::vector<Override> overrides;
};

// A bound in fields (the rule builder's), and the sentence the analyzer reads it from. bound: max (must not exceed), min (must be
// at least), below (must stay below), above (must stay above), budget (a cap worded as a budget, with optional headroom) or
// floor (a minimum, as "The minimum eval score for ... is ...").
struct Bound { std::string entity, metric, bound, value, unit, region, env, phase, client, headroom; };
std::string qty_words(const std::string& value, const std::string& unit) { return value + (unit.empty() ? "" : unit == "%" ? "%" : " " + unit); }
std::string scope_words(const std::string& region, const std::string& env, const std::string& phase, const std::string& client) {
  std::string s;
  if (!region.empty()) s += " in " + region;
  if (!env.empty()) s += " in " + env;
  if (!phase.empty()) s += " during " + phase;
  if (!client.empty()) s += " on " + client + " clients";
  return s;
}
// A metric as a sentence's subject: "Latency", or "The p99 TTFT" when it leads with a statistic or an acronym (it keeps its case).
std::string metric_subject(const std::string& metric) {
  std::string m = metric.empty() ? "value" : metric, M = m;
  if (!M.empty()) M[0] = (char)toupper((unsigned char)M[0]);
  const bool lead = !metric.empty() && (islower((unsigned char)metric[0]) == 0 || (metric.size() > 1 && isdigit((unsigned char)metric[1])));
  return lead ? "The " + m : M;
}
std::string bound_sentence(const Bound& b, std::vector<std::string>& issues) {
  const std::string bound = b.bound.empty() ? "max" : b.bound;
  if (b.entity.empty()) issues.push_back("Name the entity the rule bounds.");
  if (b.metric.empty()) issues.push_back("Name the metric (latency, error rate, cache TTL, ...): without one the rule binds any figure in its unit, and only as a possible breach.");
  if (b.value.empty() || b.value.find_first_of("0123456789") == std::string::npos) issues.push_back("Give the bound's value.");
  const std::string qty = qty_words(b.value, b.unit), scope = scope_words(b.region, b.env, b.phase, b.client), m = b.metric.empty() ? "value" : b.metric;
  if (bound == "budget") return "The " + m + " budget for " + b.entity + " is " + qty + (b.headroom.empty() ? "" : " with " + b.headroom + "% headroom") + scope + ".";
  if (bound == "floor") return "The minimum " + m + " for " + b.entity + " is " + qty + scope + ".";
  const char* verb = bound == "min" ? "must be at least" : bound == "below" ? "must stay below" : bound == "above" ? "must stay above" : "must not exceed";
  if (bound != "max" && bound != "min" && bound != "below" && bound != "above") issues.push_back("Unknown bound \"" + bound + "\": using max (must not exceed).");
  return (b.metric.empty() ? b.entity : metric_subject(b.metric) + " of " + b.entity) + " " + verb + " " + qty + scope + ".";
}

// The relations a .syn claim can state, with the words its reading uses (and their denial).
struct SynRel { const char *pred, *verb, *denied; };
const SynRel kSynRels[] = {
    {"depends_on", "depends on", "does not depend on"}, {"supersedes", "supersedes", "does not supersede"}, {"part_of", "is part of", "is not part of"},
    {"uses", "uses", "does not use"}, {"owns", "owns", "does not own"}, {"calls", "calls", "does not call"}, {"blocks", "blocks", "does not block"},
    {"mitigates", "mitigates", "does not mitigate"}, {"constrains", "constrains", "does not constrain"}, {"contradicts", "contradicts", "does not contradict"},
    {"measures", "measures", "does not measure"}, {"feeds", "feeds", "does not feed"},
    {"reuses_state_from", "reuses state from", "does not reuse state from"}, {"invalidates_cache_of", "invalidates the cache of", "does not invalidate the cache of"}};
const SynRel* syn_rel(const std::string& p) { for (auto& r : kSynRels) if (p == r.pred) return &r; return nullptr; }

bool syn_word_char(unsigned char c) { return isalnum(c) || c == '_' || c == '-' || c == '.' || c == '/' || c >= 0x80; }
// One line's tokens, up to a # outside a string. False (and err) on a string left open.
bool syn_lex(const std::string& raw, size_t p, size_t e, std::vector<SynTok>& out, std::string& err, size_t& end) {
  size_t i = p;
  end = p;
  while (i < e) {
    const unsigned char c = (unsigned char)raw[i];
    if (isspace(c)) { i++; continue; }
    if (c == '#') break;
    const size_t a = i;
    if (c == '"' || c == '\'') {  // "a string", or 'one' as an expect's literal may write it
      std::string s;
      bool closed = false;
      for (i++; i < e;) {
        const char d = raw[i++];
        if (d == '\\' && i < e) { const char x = raw[i++]; s += x == 'n' ? '\n' : x == 't' ? '\t' : x; continue; }
        if (d == (char)c) { closed = true; break; }
        s += d;
      }
      if (!closed) { err = "a string is not closed"; return false; }
      out.push_back({'s', s, a, i});
    } else if (isdigit(c) || (c == '-' && i + 1 < e && isdigit((unsigned char)raw[i + 1]))) {
      for (i++; i < e; i++) {
        if (isdigit((unsigned char)raw[i])) continue;
        if (raw[i] == '.' && i + 1 < e && isdigit((unsigned char)raw[i + 1])) continue;
        // a thousands separator: a comma and three digits ("1,000"), not an argument list's "3,4"
        if (raw[i] == ',' && i + 3 < e && isdigit((unsigned char)raw[i + 1]) && isdigit((unsigned char)raw[i + 2]) && isdigit((unsigned char)raw[i + 3]) &&
            (i + 4 >= e || !isdigit((unsigned char)raw[i + 4]))) { i += 3; continue; }
        break;
      }
      out.push_back({'n', raw.substr(a, i - a), a, i});
    } else if (isalpha(c) || c == '_' || c >= 0x80) {
      while (i < e && syn_word_char((unsigned char)raw[i])) i++;
      out.push_back({'w', raw.substr(a, i - a), a, i});
    } else {
      static const char* two[] = {"<=", ">=", "!=", "==", "->"};
      std::string pu(1, (char)c);
      for (const char* t : two) if (i + 1 < e && raw[i] == t[0] && raw[i + 1] == t[1]) pu = t;
      if (pu.size() == 1 && !strchr("(),:=<>@%*.[]{}", c)) { err = std::string("unexpected \"") + (char)c + "\""; return false; }
      i += pu.size();
      out.push_back({'p', pu, a, i});
    }
    end = i;
  }
  return true;
}

// A .syn source: a ref ending in .syn, or text whose first line (past comments) is a `program` line.
bool syn_source(const std::string& raw, const std::string& ref) {
  if (ref.size() > 4 && ref.compare(ref.size() - 4, 4, ".syn") == 0) return true;
  for (size_t p = 0; p < raw.size();) {
    const size_t e = std::min(raw.find('\n', p), raw.size());
    size_t i = p;
    while (i < e && isspace((unsigned char)raw[i])) i++;
    if (i < e && raw[i] != '#') {
      std::vector<SynTok> t;
      std::string err;
      size_t end;
      return raw.compare(i, 8, "program ") == 0 && syn_lex(raw, i, e, t, err, end) && t.size() >= 2 && (t[1].k == 'w' || t[1].k == 's') &&
             (t.size() == 2 || (t.size() == 4 && t[2].s == "@" && (t[3].k == 'w' || t[3].k == 's')));
    }
    p = e + 1;
  }
  return false;
}

namespace synparse {
struct Cur {
  const std::vector<SynTok>& t;
  size_t i = 0;
  std::string err;
  size_t at = (size_t)-1;  // the token the first problem is at (t.size(): the end of the line)
  bool end() const { return i >= t.size(); }
  const SynTok* peek() const { return end() ? nullptr : &t[i]; }
  bool punct(const char* p) { if (!end() && t[i].k == 'p' && t[i].s == p) { i++; return true; } return false; }
  bool word(const char* w) { if (!end() && t[i].k == 'w' && t[i].s == w) { i++; return true; } return false; }
  bool fail(const std::string& m) { return fail_at(i, m); }
  bool fail_at(size_t k, const std::string& m) { if (err.empty()) { err = m; at = k; } return false; }
  std::string near() const { return end() ? "the end of the line" : "\"" + t[i].s + "\""; }
};
bool keyword(const std::string& w) { return w == "where" || w == "headroom" || w == "conf"; }
std::string metric_name(const std::string& w) { std::string m = w; for (auto& c : m) if (c == '_') c = ' '; return m; }
// An entity: a declared ID, or a "quoted name".
bool entity(Cur& c, const SynProgram& P, std::string& name, std::string& type) {
  const SynTok* k = c.peek();
  if (!k || (k->k != 'w' && k->k != 's')) return c.fail("expected an entity (a declared ID or a \"quoted name\") at " + c.near());
  c.i++;
  if (k->k == 's') { name = trim(k->s); type = ""; if (name.empty()) return c.fail_at(c.i - 1, "an entity's name is empty"); return true; }
  auto it = P.ents.find(k->s);
  if (it == P.ents.end()) return c.fail_at(c.i - 1, "unknown entity " + k->s + ": declare it (entity " + k->s + " \"Name\") or write its name in quotes");
  name = it->second.first; type = it->second.second;
  return true;
}
std::string norm_ws(std::string v) { v = lower(trim(v)); for (auto& ch : v) if (isspace((unsigned char)ch) || ch == ':') ch = '-'; return v; }
// A statement line (its keyword already read): rule, budget, floor, claim or decide.
bool statement(Cur& c, const SynProgram& P, SynStmt& s) {
  if (s.kind == "claim" && c.word("not")) s.neg = true;
  const SynTok* n = c.peek();
  if (!n || (n->k != 'w' && n->k != 's')) return c.fail("expected a metric and its entity, as latency(checkout_service), at " + c.near());
  std::vector<std::pair<std::string, std::string>> args;
  if (c.i + 1 < c.t.size() && c.t[c.i + 1].k == 'p' && c.t[c.i + 1].s == "(") {
    c.i += 2;
    const std::string name = n->k == 's' ? trim(n->s) : n->s;
    for (;;) {
      std::string en, ty;
      if (!entity(c, P, en, ty)) return false;
      args.push_back({en, ty});
      if (c.punct(",")) continue;
      if (c.punct(")")) break;
      return c.fail("expected , or ) at " + c.near());
    }
    if (args.size() == 2) {
      const SynRel* r = syn_rel(name);
      if (s.kind != "claim") return c.fail("a relation is stated with claim, not " + s.kind);
      if (!r) {
        std::string known;
        for (auto& x : kSynRels) known += std::string(known.empty() ? "" : ", ") + x.pred;
        return c.fail("unknown relation " + name + " (" + known + ")");
      }
      s.pred = r->pred; s.ent = args[0].first; s.obj = args[1].first;
      s.names = args;
    } else if (args.size() == 1) {
      if (s.neg) return c.fail("not denies a relation (claim not depends_on(a, b)); a figure is stated as it is");
      s.metric = n->k == 's' ? name : metric_name(name);
      if (s.metric.empty()) return c.fail("the metric is empty");
      s.ent = args[0].first;
      s.names = args;
    } else return c.fail("a metric names one entity, a relation two");
  } else {
    // A rule with no metric: "rule checkout_service <= 300 ms".
    if (s.kind != "rule") return c.fail("expected METRIC(ENTITY) after " + s.kind + " at " + c.near());
    std::string en, ty;
    if (!entity(c, P, en, ty)) return false;
    s.ent = en;
    s.names = {{en, ty}};
  }
  if (!s.pred.empty()) {
    if (!c.end() && !(c.peek()->k == 'w' && (c.peek()->s == "conf" || c.peek()->s == "where"))) return c.fail("a relation takes no value: unexpected " + c.near());
  } else {
    const SynTok* o = c.peek();
    if (!o || o->k != 'p' || (o->s != "<=" && o->s != ">=" && o->s != "<" && o->s != ">" && o->s != "=" && o->s != "=="))
      return c.fail("expected a comparison (<=, >=, <, >, =) at " + c.near());
    s.op = o->s == "==" ? "=" : o->s;
    c.i++;
    if (s.kind == "rule" && s.op == "=") return c.fail("a rule bounds a figure: write <=, >=, < or >");
    if (s.kind == "budget" && s.op != "<=") return c.fail("a budget is a cap: write <=");
    if (s.kind == "floor" && s.op != ">=") return c.fail("a floor is a minimum: write >=");
    if ((s.kind == "claim" || s.kind == "decide") && s.op != "=") return c.fail(s.kind + " states a figure: write =, or state a bound with rule");
    const SynTok* v = c.peek();
    if (!v || v->k != 'n') return c.fail("expected a number at " + c.near());
    s.value = v->s;
    c.i++;
    if (c.punct("%")) s.unit = "%";
    else if (!c.end() && c.peek()->k == 's') { s.unit = trim(c.peek()->s); c.i++; }
    else {
      std::string u;
      while (!c.end() && c.peek()->k == 'w' && !keyword(c.peek()->s)) { u += (u.empty() ? "" : " ") + c.peek()->s; c.i++; }
      s.unit = u;
    }
  }
  while (!c.end()) {
    if (c.word("headroom")) {
      if (s.kind != "budget") return c.fail("headroom belongs to a budget");
      const SynTok* v = c.peek();
      if (!v || v->k != 'n') return c.fail("expected the headroom's percent, as headroom 10%");
      s.headroom = v->s;
      c.i++;
      c.punct("%");
    } else if (c.word("where")) {
      for (;;) {
        const SynTok* k = c.peek();
        if (!k || k->k != 'w') return c.fail("expected a scope key (region, env, phase or client) at " + c.near());
        const std::string key = k->s;
        c.i++;
        if (!c.punct("=") && !c.punct("==")) return c.fail("expected = after " + key);
        const SynTok* v = c.peek();
        if (!v || (v->k != 'w' && v->k != 's' && v->k != 'n')) return c.fail("expected a value for " + key);
        c.i++;
        const std::string val = trim(v->s);
        if (key == "region") s.scope.region = val;
        else if (key == "env") s.scope.env = val;
        else if (key == "phase") s.scope.phase = val;
        else if (key == "client") s.scope.client = val;
        else return c.fail("unknown scope key " + key + " (region, env, phase or client)");
        if (!c.punct(",")) break;
      }
    } else if (c.word("conf")) {
      const SynTok* v = c.peek();
      if (!v || v->k != 'n') return c.fail("expected a confidence from 0 to 1");
      s.conf = atof(v->s.c_str());
      c.i++;
      if (s.conf < 0 || s.conf > 1) return c.fail("a confidence is from 0 to 1");
    } else return c.fail("unexpected " + c.near());
  }
  // The reading, worded as the rule builder words it, and the key a what-if's line replaces it by.
  const std::string sc = scope_words(s.scope.region, s.scope.env, s.scope.phase, s.scope.client);
  if (!s.pred.empty()) {
    const SynRel* r = syn_rel(s.pred);
    s.reading = s.ent + " " + (s.neg ? r->denied : r->verb) + " " + s.obj + sc + ".";
    s.key = "rel|" + s.pred + "|" + lower(s.ent) + "|" + lower(s.obj) + "|" + lower(s.scope.region) + "|" + lower(s.scope.env) + "|" + lower(s.scope.phase) + "|" + lower(s.scope.client);
  } else {
    std::vector<std::string> ignored;
    if (s.kind == "claim") s.reading = metric_subject(s.metric) + " of " + s.ent + " is " + qty_words(s.value, s.unit) + sc + ".";
    else if (s.kind == "decide") s.reading = "We decided to set the " + s.metric + " of " + s.ent + " to " + qty_words(s.value, s.unit) + sc + ".";
    else {
      Bound b{s.ent, s.metric, s.kind == "budget" ? "budget" : s.kind == "floor" ? "floor" : s.op == "<=" ? "max" : s.op == ">=" ? "min" : s.op == "<" ? "below" : "above",
              s.value, s.unit, s.scope.region, s.scope.env, s.scope.phase, s.scope.client, s.headroom};
      s.reading = bound_sentence(b, ignored);
    }
    const char* cls = s.kind == "claim" || s.kind == "decide" ? "value" : s.kind == "floor" || s.op == ">=" || s.op == ">" ? "floor" : "cap";
    s.key = std::string(cls) + "|" + lower(s.metric) + "|" + lower(s.ent) + "|" + lower(s.scope.region) + "|" + lower(s.scope.env) + "|" + lower(s.scope.phase) + "|" + lower(s.scope.client);
  }
  return true;
}
// An ask's or an expect's target, and the path into its answer.
bool path(Cur& c, std::vector<std::string>& out) {
  while (c.punct(".")) {
    const SynTok* k = c.peek();
    if (!k || (k->k != 'w' && k->k != 'n' && !(k->k == 'p' && k->s == "*"))) return c.fail("expected a field after .");
    c.i++;
    size_t a = 0;
    const std::string w = k->s;
    for (size_t b; (b = w.find('.', a)) != std::string::npos; a = b + 1) out.push_back(w.substr(a, b - a));
    out.push_back(w.substr(a));
  }
  return true;
}
bool target(Cur& c, const SynProgram& P, SynTarget& t) {
  const SynTok* k = c.peek();
  if (!k) return c.fail("expected a question, an op or a what-if");
  if (k->k == 's') {
    c.i++;
    t.kind = 'q'; t.op = "ask"; t.arg = k->s;
    if (trim(k->s).empty()) return c.fail("the question is empty");
    return path(c, t.path);
  }
  if (k->k != 'w') return c.fail("expected a question, an op or a what-if at " + c.near());
  c.i++;
  auto split_path = [&](const std::string& w, std::string& head) {
    const size_t d = w.find('.');
    head = w.substr(0, d);
    for (size_t a = d; a != std::string::npos;) {
      const size_t b = w.find('.', a + 1);
      t.path.push_back(w.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1));
      a = b;
    }
  };
  if (k->s == "whatif") {
    const SynTok* n = c.peek();
    if (!n || n->k != 'w') return c.fail("expected a what-if's name after whatif");
    c.i++;
    t.kind = 'w';
    split_path(n->s, t.name);
    return path(c, t.path);
  }
  if (k->s == "program" || k->s.rfind("program.", 0) == 0) {
    std::string h;
    t.kind = 'p';
    split_path(k->s, h);
    return path(c, t.path);
  }
  t.kind = 'o'; t.op = k->s;
  if (!c.punct("(")) return true;  // a bare op: no arguments, no path
  std::vector<std::string> args;
  if (!c.punct(")"))
    for (;;) {
      const SynTok* a = c.peek();
      if (!a) return c.fail("expected an argument or )");
      if (a->k == 'w') { std::string en, ty; if (!entity(c, P, en, ty)) return false; args.push_back(en); }
      else if (a->k == 's' || a->k == 'n') { args.push_back(a->s); c.i++; }
      else return c.fail("expected an argument at " + c.near());
      if (c.punct(",")) continue;
      if (c.punct(")")) break;
      return c.fail("expected , or ) at " + c.near());
    }
  for (size_t i = 0; i < args.size(); i++) t.arg += (i ? "\t" : "") + args[i];
  return path(c, t.path);
}
}  // namespace synparse

// The whole program: every line read, every problem kept with its line (a line with a problem states nothing).
namespace qr { const char* library_text(); }  // src/reason.syn as built in (src/reason.cpp)
// A top-level code line: its declaration's word (enum, type, fn, kernel, rel, input, derive), the name it declares (a rule's: the
// relation it derives), whether it is written override, and the name's bytes.
struct SynDecl { std::string kind, name; bool over = false; size_t a = 0, b = 0; };
SynDecl syn_decl(const std::string& s, size_t p, size_t e) {
  SynDecl d;
  auto word = [&]() {
    while (p < e && (s[p] == ' ' || s[p] == '\t')) p++;
    const size_t a = p;
    while (p < e && code::name_char((unsigned char)s[p])) p++;
    d.a = a; d.b = p;
    return s.substr(a, p - a);
  };
  d.kind = word();
  if (d.kind == "override") { d.over = true; d.kind = word(); }
  if (d.kind == "input") word();  // input rel NAME
  d.name = word();
  return d;
}
// Types (enum, type) have names of their own; functions, kernels and relations share theirs.
bool syn_type_word(const std::string& k) { return k == "enum" || k == "type"; }
// use reason: the program's code lines, then src/reason.syn's declarations (each block: its line and the lines under it) but
// those the program declares itself: an override's, and a relation's rules with it. The library's lines are numbered after the
// program's n (all: the program's text, a newline, the library's), so a problem in one is told at the use line. Returns the
// first library line (0 without use reason). Problems: an override without use reason, or of a name the library does not
// declare as that kind; a library name declared without override.
int syn_use_reason(const std::string& raw, int n, SynProgram& P, std::vector<code::Line>& lines, std::string& all) {
  struct Block { SynDecl d; std::vector<code::Line> lines; };
  std::vector<Block> lib;
  const std::string text = P.use_line ? qr::library_text() : "";
  const size_t off = raw.size() + 1;
  int no = 0;
  for (size_t p = 0; P.use_line && p <= text.size(); p++) {
    const size_t e = std::min(text.find('\n', p), text.size());
    no++;
    size_t f = p;
    while (f < e && isspace((unsigned char)text[f])) f++;
    if (f < e && text[f] != '#') {
      if (f == p) lib.push_back({syn_decl(text, p, e), {}});
      if (!lib.empty()) lib.back().lines.push_back({n + no, off + p, off + e});
    }
    p = e;
  }
  auto key = [](const SynDecl& d) { return (syn_type_word(d.kind) ? "t:" : "v:") + d.name; };
  std::map<std::string, const SynDecl*> has;  // the library's declarations (not its rules), by name
  for (auto& b : lib) if (b.d.kind != "derive") has[key(b.d)] = &b.d;
  std::set<std::string> mine;  // the names the program declares in the library's place
  std::set<int> drop;          // the lines of the program's declarations left out
  for (auto& l : lines) {
    if (l.a < raw.size() && isspace((unsigned char)raw[l.a])) continue;
    const SynDecl d = syn_decl(raw, l.a, l.e);
    auto issue = [&](const std::string& m) { P.issues.push_back({l.no, l.a, l.e, m, d.a, d.b}); };
    if (d.kind == "derive") continue;  // a rule of the program's: it may add to a library relation
    auto it = P.use_line ? has.find(key(d)) : has.end();
    if (d.over) {
      if (d.kind == "input" || d.name.empty()) continue;  // the code layer tells why
      if (!P.use_line) { issue("override replaces one of src/reason.syn's declarations: write use reason first"); continue; }
      if (it == has.end()) { issue("src/reason.syn declares no " + d.kind + " " + d.name + ": there is nothing to override (declare it without override)"); continue; }
      const std::string lk = it->second->kind == "input" ? "input rel" : it->second->kind;
      if (lk == "input rel") { issue(d.name + " is the knowledge's input: the engine fills it, so a program reads it as src/reason.syn declares it"); drop.insert(l.no); continue; }
      if (lk != d.kind) issue(d.name + " is a " + lk + " in src/reason.syn: write override " + lk + " " + d.name);
      else P.overrides.push_back({d.kind, d.name, l.no});
      mine.insert(key(d));
    } else if (it != has.end()) {
      const std::string lk = it->second->kind == "input" ? "input rel" : it->second->kind;
      if (lk == "input rel") { issue(d.name + " is declared by src/reason.syn (use reason): the knowledge's input, a program reads it as declared"); drop.insert(l.no); continue; }
      issue(d.name + " is declared by src/reason.syn (use reason): write override " + lk + " " + d.name + " to replace it");
      mine.insert(key(d));
    }
  }
  if (!P.use_line) return 0;
  // A block in the library's input's place is left out (the library's stays); its lines with it.
  if (!drop.empty()) {
    std::vector<code::Line> kept;
    int at = 0;
    for (auto& l : lines) { if (!isspace((unsigned char)raw[l.a])) at = l.no; if (!drop.count(at)) kept.push_back(l); }
    lines.swap(kept);
  }
  all = raw + "\n" + text;
  for (auto& b : lib) {
    if (mine.count(key(b.d)) || (b.d.kind == "derive" && mine.count("v:" + b.d.name))) continue;
    lines.insert(lines.end(), b.lines.begin(), b.lines.end());
  }
  return n + 1;
}
SynProgram syn_parse(const std::string& raw) {
  using namespace synparse;
  SynProgram P;
  SynWhatif* block = nullptr;
  int no = 0;
  std::vector<code::Line> code_lines;  // a declaration (enum, type, fn, kernel, rel, input rel, derive) and the lines under it: the code layer reads them
  bool in_code = false;
  for (size_t p = 0; p <= raw.size(); p++) {
    const size_t e = std::min(raw.find('\n', p), raw.size());
    no++;
    const size_t line_start = p;
    p = e;
    {
      size_t f = line_start;
      while (f < e && isspace((unsigned char)raw[f])) f++;
      if (f < e && raw[f] != '#') {
        if (f == line_start) {
          size_t w = f;
          while (w < e && code::name_char((unsigned char)raw[w])) w++;
          in_code = code::decl_word(raw.substr(f, w - f)) && (w == e || isspace((unsigned char)raw[w]));
          if (in_code) block = nullptr;
        }
        if (in_code) { code_lines.push_back({no, line_start, e}); continue; }
      } else if (in_code) continue;
    }
    std::vector<SynTok> t;
    std::string err;
    size_t end = line_start;
    const bool lexed = syn_lex(raw, line_start, e, t, err, end);
    size_t first = line_start;
    while (first < e && isspace((unsigned char)raw[first])) first++;
    // A problem spans its line (indent and comment left out); `tok` names the token at fault, t.size() the line's end.
    auto issue = [&](const std::string& m, size_t tok = (size_t)-1) {
      SynIssue is{no, first, std::max(first, lexed ? end : e), m};
      if (tok < t.size()) { is.ta = t[tok].a; is.tb = t[tok].b; }
      else if (tok == t.size() && tok > 0) is.ta = is.tb = t.back().b;
      P.issues.push_back(is);
    };
    if (!lexed) { issue(err); continue; }
    if (t.empty()) continue;  // blank or a comment
    const bool indented = first > line_start && (raw[line_start] == ' ' || raw[line_start] == '\t');
    if (!indented) block = nullptr;
    const std::string text = raw.substr(first, end - first);
    const std::string kw = t[0].k == 'w' ? t[0].s : "";
    Cur c{t, 1, ""};
    auto done = [&]() { if (c.err.empty() && !c.end()) c.fail("unexpected " + c.near()); if (!c.err.empty()) { issue(c.err, c.at); return false; } return true; };
    if (indented && !block) { issue("an indented line belongs to a whatif block"); continue; }
    if (block) {
      if (kw == "edit") {
        SynEdit ed;
        ed.line = no;
        const SynTok* r = c.peek();
        if (!r || (r->k != 'w' && r->k != 's')) { issue("expected a source ref after edit"); continue; }
        ed.ref = r->s; c.i++;
        const SynTok* f = c.peek();
        if (!f || f->k != 's' || f->s.empty()) { issue("expected the \"text\" to replace"); continue; }
        ed.from = f->s; c.i++;
        if (!c.punct("->")) { issue("expected -> after the text to replace"); continue; }
        const SynTok* to = c.peek();
        if (!to || to->k != 's') { issue("expected the \"text\" to put in its place (\"\" removes it)"); continue; }
        ed.to = to->s; c.i++;
        if (done()) block->edits.push_back(ed);
        continue;
      }
      const bool drop = kw == "drop";
      std::string k = kw;
      if (drop) { const SynTok* x = c.peek(); k = x && x->k == 'w' ? x->s : ""; c.i++; }
      if (k != "rule" && k != "budget" && k != "floor" && k != "claim" && k != "decide") {
        issue(drop ? "drop takes a statement, as written in the program" : "a whatif line is a statement, drop STATEMENT or edit REF \"FROM\" -> \"TO\"");
        continue;
      }
      SynStmt s;
      s.kind = k; s.line = no; s.a = first; s.b = end; s.text = drop ? trim(raw.substr(t[1].a, end - t[1].a)) : text;
      statement(c, P, s);
      if (done()) (drop ? block->drops : block->adds).push_back(s);
      continue;
    }
    if (kw == "program") {
      const SynTok* n = c.peek();
      if (!n || (n->k != 'w' && n->k != 's')) { issue("expected the program's name"); continue; }
      if (!P.name.empty()) { issue("a source has one program line"); continue; }
      c.i++;
      P.name = n->s;
      if (c.punct("@")) {
        const SynTok* w = c.peek();
        if (!w || (w->k != 'w' && w->k != 's')) { issue("expected a workspace after @"); continue; }
        c.i++;
        P.workspace = norm_ws(w->s);
      }
      if (done()) P.head.push_back(text);
    } else if (kw == "use") {
      if (!c.word("reason")) { issue("use reads src/reason.syn, the reasoner's own declarations: use reason", c.i); continue; }
      if (P.use_line) { issue("use reason is written on line " + std::to_string(P.use_line), 0); continue; }
      if (done()) { P.use_line = no; P.use_a = first; P.use_b = end; }
    } else if (kw == "workspace") {
      const SynTok* w = c.peek();
      if (!w || (w->k != 'w' && w->k != 's')) { issue("expected a workspace name"); continue; }
      c.i++;
      P.workspace = norm_ws(w->s);
      if (done()) P.head.push_back(text);
    } else if (kw == "date") {
      std::string d = trim(raw.substr(t[0].b, end - t[0].b));
      if (d.size() >= 2 && d.front() == '"' && d.back() == '"') d = d.substr(1, d.size() - 2);
      if (d.empty()) { issue("expected a date, as date 2025-03-01"); continue; }
      P.date = d;
      P.head.push_back(text);
    } else if (kw == "entity") {
      const SynTok* id = c.peek();
      if (!id || id->k != 'w') { issue("expected an entity ID"); continue; }
      c.i++;
      std::string type;
      if (c.punct(":")) {
        const SynTok* ty = c.peek();
        if (!ty || ty->k != 'w') { issue("expected a type after :"); continue; }
        type = ty->s; c.i++;
      }
      const SynTok* nm = c.peek();
      if (!nm || nm->k != 's' || trim(nm->s).empty()) { issue("expected the entity's \"Name\""); continue; }
      c.i++;
      if (P.ents.count(id->s)) { issue("entity " + id->s + " is already declared", 1); continue; }
      if (done()) { P.ents[id->s] = {trim(nm->s), type}; P.head.push_back(text); }
    } else if (kw == "rule" || kw == "budget" || kw == "floor" || kw == "claim" || kw == "decide") {
      SynStmt s;
      s.kind = kw; s.line = no; s.a = first; s.b = end; s.text = text;
      statement(c, P, s);
      if (done()) P.stmts.push_back(s);
    } else if (kw == "text") {
      SynStmt s;
      s.kind = kw; s.line = no; s.a = first; s.b = end; s.text = text;
      const SynTok* x = c.peek();
      if (!x || x->k != 's' || trim(x->s).empty()) { issue("expected the statement's \"words\" after text"); continue; }
      c.i++;
      s.reading = trim(x->s);
      if (s.reading.find('\n') != std::string::npos) { issue("a text line states one sentence: no line break in it"); continue; }
      if (c.word("conf")) {
        const SynTok* v = c.peek();
        if (!v || v->k != 'n') { issue("expected a confidence from 0 to 1"); continue; }
        s.conf = atof(v->s.c_str());
        c.i++;
        if (s.conf < 0 || s.conf > 1) { issue("a confidence is from 0 to 1"); continue; }
      }
      s.key = "text|" + lower(s.reading);
      if (done()) P.stmts.push_back(s);
    } else if (kw == "whatif") {
      const SynTok* n = c.peek();
      if (!n || n->k != 'w') { issue("expected the what-if's name"); continue; }
      c.i++;
      SynWhatif w;
      w.name = n->s; w.line = no;
      if (w.name.find('.') != std::string::npos) { issue("a what-if's name has no ."); continue; }
      if (!c.end() && c.peek()->k == 's') { w.label = c.peek()->s; c.i++; }
      bool dup = false;
      for (auto& x : P.whatifs) dup |= x.name == w.name;
      if (dup) { issue("whatif " + w.name + " is already defined", 1); continue; }
      if (!done()) continue;
      P.whatifs.push_back(w);
      block = &P.whatifs.back();
    } else if (kw == "ask") {
      SynAsk a;
      a.line = no; a.text = text;
      target(c, P, a.t);
      if (done()) P.asks.push_back(a);
    } else if (kw == "expect") {
      SynExpect x;
      x.line = no; x.text = text;
      c.word("ask");
      if (!target(c, P, x.t)) { done(); continue; }
      if ((x.t.kind == 'w' || x.t.kind == 'p') && x.t.path.empty() && (c.word("mergeable") || c.word("blocked"))) {
        x.t.path = {"mergeable"}; x.cmp = "="; x.want = t[c.i - 1].s == "mergeable" ? "true" : "false";
        if (done()) P.expects.push_back(x);
        continue;
      }
      const SynTok* k = c.peek();
      if (!k || !((k->k == 'p' && (k->s == "=" || k->s == "==" || k->s == "!=" || k->s == "<" || k->s == "<=" || k->s == ">" || k->s == ">=")) ||
                  (k->k == 'w' && (k->s == "has" || k->s == "lacks")))) {
        issue("expected a comparison (= != < <= > >= has lacks) at " + c.near(), c.i);
        continue;
      }
      x.cmp = k->s == "==" ? "=" : k->s;
      c.i++;
      if (c.end()) { issue("expected the value to compare with"); continue; }
      x.want = trim(raw.substr(t[c.i].a, end - t[c.i].a));
      P.expects.push_back(x);
    } else issue("unknown line: a .syn line starts with program, workspace, date, use, entity, rule, budget, floor, claim, decide, text, whatif, ask or expect, or a declaration: enum, type, fn, kernel, rel, input rel, derive or override", 0);
  }
  if (P.use_line || !code_lines.empty()) {
    std::string all;
    const int lib = syn_use_reason(raw, no, P, code_lines, all);
    auto m = std::make_shared<code::Module>(code::compile(lib ? all : raw, code_lines));
    m->lib = lib;
    for (auto& i : m->issues) {
      if (m->from_lib(i.line)) P.issues.push_back({P.use_line, P.use_a, P.use_b, "src/reason.syn:" + std::to_string(i.line - lib + 1) + ": " + i.msg});
      else P.issues.push_back({i.line, i.a, i.b, i.msg, i.ta, i.tb});
    }
    P.code = m;
  }
  return P;
}

// The program's statements, for the analyzer: each line's reading tied to its bytes, its entities and scope from the line.
void lower_syn(const SynProgram& P, std::vector<Piece>& out) {
  for (auto& s : P.stmts) {
    Piece pc;
    pc.s = Sentence{s.reading, s.line, s.a, s.b - s.a};
    pc.origin = "{\"syn\":" + jstr(s.kind) + "}";
    if (s.kind == "text") {  // prose: its entities, figures and relation are read from its words
      pc.conf = s.conf;
      pc.prose = true;
      out.push_back(pc);
      continue;
    }
    pc.names = s.names;
    pc.structural = true;
    if (!s.pred.empty()) {
      for (auto& r : RELS) if (r.pred == s.pred && !r.passive) { pc.rel.rel = &r; break; }
      if (!pc.rel.rel) for (auto& r : RELS) if (r.pred == s.pred) { pc.rel.rel = &r; break; }
      pc.rel.subj = s.ent; pc.rel.obj = s.obj;
      pc.rel.negation = s.neg ? negation_of(lower(s.reading)) : nullptr;
      if (s.neg && !pc.rel.negation) pc.rel.negation = "not";
    }
    pc.scope = s.scope;
    pc.has_scope = !s.scope.region.empty() || !s.scope.env.empty() || !s.scope.phase.empty() || !s.scope.client.empty();
    pc.conf = s.conf;
    out.push_back(pc);
  }
}

// ---- .syn written from fields (the rule builder's, a preset's) ----
std::string syn_quote(const std::string& s) {
  std::string o = "\"";
  for (char c : s) {
    if (c == '\n') { o += "\\n"; continue; }
    if (c == '\t') { o += "\\t"; continue; }
    if (c == '"' || c == '\\') o += '\\';
    o += c;
  }
  return o + "\"";
}
// A value as one word when it reads back as one (EU, decode, demo/cache), else "quoted".
std::string syn_word(const std::string& s) {
  bool ok = !s.empty() && (isalpha((unsigned char)s[0]) || s[0] == '_' || (unsigned char)s[0] >= 0x80);
  for (unsigned char c : s) ok = ok && syn_word_char(c);
  return ok && !synparse::keyword(s) ? s : syn_quote(s);
}
// A metric: its words joined by underscores ("cache TTL" is cache_TTL), "quoted" when that would not read back the same.
std::string syn_metric(const std::string& m) {
  std::string w = m;
  for (auto& c : w) if (c == ' ') c = '_';
  const bool plain = m.find('_') == std::string::npos && m.find("  ") == std::string::npos && !m.empty() && m.front() != ' ' && m.back() != ' ';
  const std::string word = syn_word(w);
  return plain && word == w ? w : syn_quote(m);
}
std::string syn_qty(const std::string& value, const std::string& unit) {
  if (unit.empty()) return value;
  if (unit == "%") return value + "%";
  bool words = true;
  size_t a = 0;
  for (size_t b; a <= unit.size(); a = b + 1) {
    b = std::min(unit.find(' ', a), unit.size());
    const std::string w = unit.substr(a, b - a);
    words = words && !w.empty() && syn_word(w) == w;
  }
  return value + " " + (words ? unit : syn_quote(unit));
}
// A bound's .syn line: rule, budget or floor, with its scope and headroom.
std::string bound_syn(const Bound& b) {
  const std::string bound = b.bound.empty() ? "max" : b.bound;
  const std::string kind = bound == "budget" ? "budget" : bound == "floor" ? "floor" : "rule";
  const char* op = bound == "min" || bound == "floor" ? ">=" : bound == "below" ? "<" : bound == "above" ? ">" : "<=";
  const std::string metric = b.metric.empty() && kind != "rule" ? "value" : b.metric;
  std::string o = kind + " " + (metric.empty() ? syn_quote(b.entity) : syn_metric(metric) + "(" + syn_quote(b.entity) + ")") + " " + op + " " + syn_qty(b.value, b.unit);
  if (kind == "budget" && !b.headroom.empty()) o += " headroom " + b.headroom + "%";
  std::string w;
  for (auto [k, v] : {std::pair<const char*, const std::string*>{"region", &b.region}, {"env", &b.env}, {"phase", &b.phase}, {"client", &b.client}})
    if (!v->empty()) w += std::string(w.empty() ? " where " : ", ") + k + " = " + syn_word(*v);
  return o + w;
}
// A program of one bound: its workspace line (outside main), then the bound.
std::string bound_program(const Bound& b, const std::string& ws) { return (ws.empty() || ws == "main" ? "" : "workspace " + syn_word(ws) + "\n") + bound_syn(b) + "\n"; }
