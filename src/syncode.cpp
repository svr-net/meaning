// The code layer of .syn (docs/synaptic-language.md, step 8): enum, type, fn and kernel declarations, the language the
// reasoner's decisions are written in (src/reason.syn). A kernel is a function of finite inputs; compiled, it is the truth
// table the reasoner reads (qr::decide) and the Reed–Muller circuit the QPU runs (src/qreason.cpp). Included by meaning.cpp
// before formats.cpp, whose .syn parser hands it the code lines; not compiled alone.
//
//   enum NAME = A | B | C [else X]       values, coded 0, 1, 2, ... in ceil(log2 n) bits; a code past the last value reads as X
//                                        (without else, a pattern with such a code is outside the kernel's domain: it decides 0)
//   type NAME = {FIELD: TYPE [= CONST], ...}    a record; a literal (NAME{FIELD: EXPR, ...}) leaves out the fields with defaults
//   fn NAME(PARAMS) -> TYPE              a function, then its body on indented lines
//   kernel NAME(PARAMS) -> TYPE          a decision: its inputs and its result are finite (bool, enums, records, tuples and
//                                        arrays of them), its input bits are its parameters' in order, its output bits its
//                                        result's; it is run on every input pattern and the results are its truth table
// PARAMS: NAME: TYPE, ... (a, b: bool gives both the type). TYPE: bool, int, num, an enum, a record, [TYPE; N], (TYPE, ...) or
// (NAME: TYPE, ...). A body's lines:
//   let NAME = EXPR
//   if EXPR then return EXPR            or `if EXPR` with an indented block, then `else if EXPR` and `else` with theirs
//   return EXPR
//   EXPR                                the body's last line: its result
// EXPR: true, false, 3, 2.5, inf, names, not, and, or, == != < <= > >=, + - * / %, f(x, ...), r.field, a[i], (a, b), [a, b],
// Type{field: v}, Enum.value, if C then A else B, any X in XS: E, all X in XS: E, count X in XS: E, match E {P => V, ...} or a
// line ending in match E with indented P => V lines under it (P: values joined by |, or _). There are no loops but any, all and
// count over arrays, and no recursion: every function returns. # starts a comment. A str is a string ("words"; \" \\ \n \t
// inside), compared with == and !=.
//
// Relations and rules (step 9): what the reasoner's passes are written in. A relation is a set of tuples; a rule derives
// tuples from those of other relations, as in Datalog.
//   rel NAME(FIELD: TYPE, ...)           a relation of bool, int, num, str or enum fields
//   input rel NAME                       one the engine fills from the knowledge (input_rels: relation, statement, names)
//   derive NAME(ARGS) [when CLAUSE, ...] a rule; the lines under it continue it, a line break between clauses a comma
// ARGS: values by position, or FIELD: VALUE (a head gives every field). A CLAUSE is a relation, NAME(ARGS), whose names bind
// to its fields where they are new (a name bound before, a literal or an expression must match; _ or a field left out is any
// value), not NAME(ARGS) (no such tuple: its names bound before it), let NAME = EXPR, or a condition, any bool expression,
// which may call functions and kernels. A rule with no when states its tuple. Rules run stratified (a relation is complete
// before a negation reads it, so a negation inside a recursion is refused) and to a fixed point, semi-naively.
namespace code {

struct Tok { char k; std::string s; size_t a, b; int line = 0; };  // k: 'w' a name, 'n' a number, 's' a string, 'p' punctuation
struct Issue { int line = 0; size_t a = 0, b = 0, ta = 0, tb = 0; std::string msg; };  // a..b the line, ta..tb the token (tb 0: the line)
struct Line { int no; size_t a, e; };  // a line of the source: its number and bytes (from its start, indent included)

bool name_char(unsigned char c) { return isalnum(c) || c == '_'; }
bool decl_word(const std::string& w) { return w == "enum" || w == "type" || w == "fn" || w == "kernel" || w == "rel" || w == "input" || w == "derive" || w == "override"; }

// One line's tokens, up to a # comment. False (err, at: the byte) on a character the language does not use.
bool lex(const std::string& raw, size_t p, size_t e, std::vector<Tok>& out, std::string& err, size_t& at) {
  for (size_t i = p; i < e;) {
    const unsigned char c = (unsigned char)raw[i];
    if (isspace(c)) { i++; continue; }
    if (c == '#') break;
    const size_t a = i;
    if (isalpha(c) || c == '_') {
      while (i < e && name_char((unsigned char)raw[i])) i++;
      out.push_back({'w', raw.substr(a, i - a), a, i});
    } else if (c == '"') {  // a string: \" \\ \n \t inside
      std::string v;
      for (i++; i < e && raw[i] != '"'; i++) {
        if (raw[i] != '\\') { v += raw[i]; continue; }
        if (++i >= e) break;
        const char x = raw[i];
        if (x != '"' && x != '\\' && x != 'n' && x != 't') { err = std::string("unknown escape \\") + x + ": a string escapes \\\" \\\\ \\n and \\t"; at = i - 1; return false; }
        v += x == 'n' ? '\n' : x == 't' ? '\t' : x;
      }
      if (i >= e) { err = "a string is closed with \" on its line"; at = a; return false; }
      i++;
      out.push_back({'s', v, a, i});
    } else if (isdigit(c)) {
      while (i < e && isdigit((unsigned char)raw[i])) i++;
      if (i + 1 < e && raw[i] == '.' && isdigit((unsigned char)raw[i + 1])) for (i++; i < e && isdigit((unsigned char)raw[i]); i++) {}
      out.push_back({'n', raw.substr(a, i - a), a, i});
    } else {
      static const char* two[] = {"==", "!=", "<=", ">=", "->", "=>"};
      std::string pu(1, (char)c);
      for (const char* t : two) if (i + 1 < e && raw[i] == t[0] && raw[i + 1] == t[1]) pu = t;
      if (pu.size() == 1 && !strchr("()[]{},:;.=<>+-*/%|", c)) { err = std::string("unexpected \"") + (char)c + "\""; at = a; return false; }
      i += pu.size();
      out.push_back({'p', pu, a, i});
    }
  }
  return true;
}

// ---------------------------------------------------------------- the module: types, declarations, expressions
enum Kind : uint8_t { BAD, BOOL, INT, NUM, ENUM, REC, ARR, STR };  // STR: a string, by its index in the strings
struct Type { Kind k = BAD; int ref = -1, n = 0; };  // ENUM: enums[ref]; REC: recs[ref]; ARR: n of type ref
struct Enum { std::string name; std::vector<std::string> vals; int other = -1, line = 0; };
struct Field { std::string name; int type = 0, def = -1; };  // def: the default's expression
struct Rec { std::string name; std::vector<Field> fields; int line = 0; };  // no name: a tuple (named fields or 0, 1, ...)
struct Expr {
  // k constant (d) · v a local (slot d) · n a name, until checked · ! not · ~ minus · & and · | or · B a binary op (s) · C a call
  // (fn d, args xs) · . a field (index d) · [ an index · T a tuple (xs) · A an array (xs) · R a record (xs, in field order once
  // checked) · ? if · Q any / all / count (s; slot d over a, body b) · M match (a, arm values xs, patterns pats)
  char op = 0;
  int ty = 0, a = -1, b = -1, c = -1;
  std::vector<int> xs;
  std::vector<std::string> names;                // a record literal's fields, as written
  std::vector<std::vector<double>> pats;         // a match: per arm its codes (wild[i]: _)
  std::vector<std::vector<Tok>> pat_toks;        // the patterns as written, checked against the scrutinee's type
  std::vector<char> wild;
  double d = 0;
  std::string s;
  int line = 0;
  size_t ta = 0, tb = 0;
};
// Relations and rules (step 9). An argument of a rule's relation: w _ (any value) · b a name it binds (slot) · m a name bound
// before (slot; here: earlier in the same relation) · e an expression's value (e).
struct Arg { char k = 'w'; int slot = -1, e = -1; bool here = false; };
struct Lit { int rel = -1; bool neg = false; std::vector<Arg> args; std::vector<int> pos; int line = 0; size_t ta = 0, tb = 0; };  // pos: per field, the arg as written (-1 none)
struct Clause { char k = 0; Lit lit; int e = -1, slot = -1; std::string name; int line = 0; size_t ta = 0, tb = 0; };  // k: a a relation, c a condition, l let
// A relation declared = components(R) has no rules: its tuples are R's strongly connected parts, found once R is complete.
struct Rel {
  std::string name;
  std::vector<std::string> fields;
  std::vector<int> types;
  bool input = false;
  int line = 0;
  size_t ta = 0, tb = 0;
  int from = -1;                    // components(R): R
  std::string from_name;            // as written, until every relation is declared
  size_t fa = 0, fb = 0;            // its token
};
struct Rule { int rel = -1; std::vector<int> head; std::vector<Clause> body; int slots = 0, line = 0; size_t ta = 0, tb = 0; bool ok = true; };  // head: per field, its expression
struct Stratum { std::vector<int> rels, rules; bool recursive = false; int built = -1; };  // built: a components relation, its stratum alone
struct Stmt { char k = 0; int e = -1, slot = -1, line = 0; std::string name; std::vector<int> then_, else_; size_t ta = 0, tb = 0; };  // l let, r return, i if, x the result
struct Fn {
  std::string name;
  bool kernel = false;
  std::vector<std::string> pnames;
  std::vector<int> ptypes;
  int ret = 0, slots = 0, line = 0;
  std::vector<int> body;
  std::vector<int> calls;  // functions its body calls
  size_t ta = 0, tb = 0;
  bool ok = true;
};
struct Module {
  std::vector<Type> types = {{BAD}, {BOOL}, {INT}, {NUM}, {STR}};
  std::vector<Enum> enums;
  std::vector<Rec> recs;
  std::vector<Fn> fns;
  std::vector<Expr> ex;
  std::vector<Stmt> st;
  std::map<std::string, int> type_of;  // a type's name -> its id
  std::map<std::string, int> fn_of;
  std::vector<Rel> rels;
  std::map<std::string, int> rel_of;
  std::vector<Rule> rules;
  std::vector<Stratum> strata;  // the rules in the order they run: each stratum's relations need only those of the strata before it
  std::vector<std::string> strs;  // the strings the code writes: a str value is its index here (or, running rules, in their pool)
  std::map<std::string, int> str_of;
  std::vector<Issue> issues;
  int lib = 0;  // with use reason: the first line read from src/reason.syn (its lines follow the program's), else 0
  bool from_lib(int line) const { return lib && line >= lib; }
  int intern_str(const std::string& v) {
    auto it = str_of.find(v);
    if (it != str_of.end()) return it->second;
    strs.push_back(v);
    return str_of[v] = (int)strs.size() - 1;
  }
  int find_rel(const std::string& n) const { auto it = rel_of.find(n); return it == rel_of.end() ? -1 : it->second; }
  bool ok() const { return issues.empty(); }
  int intern(Type t) {
    for (size_t i = 0; i < types.size(); i++) if (types[i].k == t.k && types[i].ref == t.ref && types[i].n == t.n) return (int)i;
    types.push_back(t);
    return (int)types.size() - 1;
  }
  int tuple(const std::vector<std::string>& names, const std::vector<int>& tys) {  // a tuple type: the same fields, the same type
    for (size_t r = 0; r < recs.size(); r++) {
      if (!recs[r].name.empty() || recs[r].fields.size() != tys.size()) continue;
      bool same = true;
      for (size_t i = 0; i < tys.size() && same; i++) same = recs[r].fields[i].type == tys[i] && recs[r].fields[i].name == names[i];
      if (same) return intern({REC, (int)r});
    }
    Rec x;
    for (size_t i = 0; i < tys.size(); i++) x.fields.push_back({names[i], tys[i]});
    recs.push_back(x);
    return intern({REC, (int)recs.size() - 1});
  }
  std::string name(int t) const {
    const Type& y = types[t];
    switch (y.k) {
      case BOOL: return "bool";
      case INT: return "int";
      case NUM: return "num";
      case STR: return "str";
      case ENUM: return enums[y.ref].name;
      case ARR: return "[" + name(y.ref) + "; " + std::to_string(y.n) + "]";
      case REC: {
        const Rec& r = recs[y.ref];
        if (!r.name.empty()) return r.name;
        std::string o = "(";
        for (size_t i = 0; i < r.fields.size(); i++) o += (i ? ", " : "") + (isdigit((unsigned char)r.fields[i].name[0]) ? "" : r.fields[i].name + ": ") + name(r.fields[i].type);
        return o + ")";
      }
      default: return "?";
    }
  }
  // Bits of a finite type (bool, enums, and records and arrays of them); -1 for int and num.
  int width(int t) const {
    const Type& y = types[t];
    if (y.k == BOOL) return 1;
    if (y.k == ENUM) { int w = 1; while (((size_t)1 << w) < enums[y.ref].vals.size()) w++; return w; }
    if (y.k == ARR) { const int w = width(y.ref); return w < 0 ? -1 : w * y.n; }
    if (y.k == REC) { int s = 0; for (auto& f : recs[y.ref].fields) { const int w = width(f.type); if (w < 0) return -1; s += w; } return s; }
    return -1;
  }
  bool numeric(int t) const { return types[t].k == INT || types[t].k == NUM; }
  // Whether a value of type a is one of type b: the same type, an int for a num, or a tuple with the fields' types in order.
  bool fits(int a, int b) const {
    if (a == b || a == 0 || b == 0) return true;
    const Type &x = types[a], &y = types[b];
    if (x.k == INT && y.k == NUM) return true;
    if (x.k == ARR && y.k == ARR) return x.n == y.n && fits(x.ref, y.ref);
    if (x.k == REC && y.k == REC && (recs[x.ref].name.empty() || recs[y.ref].name.empty())) {
      const auto &f = recs[x.ref].fields, &g = recs[y.ref].fields;
      if (f.size() != g.size()) return false;
      for (size_t i = 0; i < f.size(); i++) if (!fits(f[i].type, g[i].type)) return false;
      return true;
    }
    return false;
  }
  int find_fn(const std::string& n) const { auto it = fn_of.find(n); return it == fn_of.end() ? -1 : it->second; }
};

// The engine's input relations, by name: their fields and kinds, in order (an edge and a statement by their place in the
// knowledge, which is unique where an id is not: a relation's id repeats in each version of its source).
struct InputField { const char* name; Kind k; };
struct InputRel { const char* name; std::vector<InputField> fields; };
const std::vector<InputRel>& input_rels() {
  static actor::Lazy<const std::vector<InputRel>> v;
  return v([] {
    return std::vector<InputRel>{
        {"relation", {{"edge", INT}, {"id", STR}, {"subj", STR}, {"pred", STR}, {"obj", STR}, {"negation", STR}, {"source", STR}, {"ctx", STR}, {"time", INT}, {"seq", INT}, {"current", BOOL}}},
        {"statement", {{"fact", INT}, {"id", STR}, {"kind", STR}, {"modality", STR}, {"status", STR}, {"negation", STR}, {"source", STR}, {"ctx", STR}, {"current", BOOL}}},
        {"names", {{"fact", INT}, {"entity", STR}}},
    };
  });
}

// ---------------------------------------------------------------- the parser
// Lines become a tree by indent; a declaration is a top-level line and the lines under it.
struct Node { int no = 0; size_t a = 0, b = 0; std::vector<Tok> t; std::vector<Node> kids; bool bad = false; };  // a..b: the line without indent or comment; bad: it did not lex (reported)

struct Parser {
  Module& M;
  const std::string& raw;
  struct Cur {
    const std::vector<Tok>* t;
    size_t i = 0;
    const Node* node;
    bool end() const { return i >= t->size(); }
    const Tok* peek(size_t k = 0) const { return i + k < t->size() ? &(*t)[i + k] : nullptr; }
    bool is(const char* s, size_t k = 0) const { const Tok* x = peek(k); return x && (x->k == 'w' || x->k == 'p') && x->s == s; }
    bool eat(const char* s) { if (is(s)) { i++; return true; } return false; }
  };
  bool failed = false;  // the declaration being read has a problem: the first is reported, the rest of it skipped

  // A problem at a token; line: the token's, when a rule's lines are read as one (0: the node's).
  void issue_at(const Node& n, size_t ta, size_t tb, const std::string& m, int line = 0) {
    if (failed) return;
    failed = true;
    if (line && line != n.no) M.issues.push_back({line, 0, 0, ta, tb, m});
    else M.issues.push_back({n.no, n.a, n.b, ta, tb, m});
  }
  bool fail(Cur& c, const std::string& m) {
    const Tok* x = c.peek();
    if (x) issue_at(*c.node, x->a, x->b, m, x->line);
    else if (!c.t->empty() && c.t->back().line && c.t->back().line != c.node->no) issue_at(*c.node, c.t->back().b, c.t->back().b, m, c.t->back().line);
    else issue_at(*c.node, c.node->b, c.node->b, m);
    return false;
  }
  std::string near(const Cur& c) const { return c.end() ? "the end of the line" : "\"" + c.peek()->s + "\""; }
  int add(Expr e) { M.ex.push_back(std::move(e)); return (int)M.ex.size() - 1; }
  Expr at(const Cur& c, size_t from, char op) const {  // an expression's line and tokens (on its first line, if it runs over two)
    Expr e;
    e.op = op;
    e.line = c.node->no;
    e.ta = c.node->b;
    if (from < c.t->size()) { const Tok& f = (*c.t)[from]; e.ta = f.a; if (f.line) e.line = f.line; }
    e.tb = e.ta;
    if (c.i > 0 && c.i - 1 < c.t->size()) {
      const Tok& l = (*c.t)[c.i - 1];
      e.tb = !l.line || l.line == e.line ? l.b : (*c.t)[from].b;
    }
    return e;
  }

  // ---- types
  int type(Cur& c) {
    const size_t from = c.i;
    if (c.eat("[")) {
      const int el = type(c);
      if (!el) return 0;
      if (!c.eat(";")) { fail(c, "expected ; and the array's length after its element type"); return 0; }
      const Tok* n = c.peek();
      if (!n || n->k != 'n' || n->s.find('.') != std::string::npos || atoi(n->s.c_str()) < 1 || atoi(n->s.c_str()) > 64) { fail(c, "expected the array's length, 1 to 64"); return 0; }
      c.i++;
      if (!c.eat("]")) { fail(c, "expected ] after the array's length"); return 0; }
      return M.intern({ARR, el, atoi(n->s.c_str())});
    }
    if (c.eat("(")) {
      std::vector<std::string> names;
      std::vector<int> tys;
      do {
        std::string nm = std::to_string(tys.size());
        if (c.peek() && c.peek()->k == 'w' && c.is(":", 1)) { nm = c.peek()->s; c.i += 2; }
        const int t = type(c);
        if (!t) return 0;
        for (auto& x : names) if (x == nm) { fail(c, "field " + nm + " is named twice"); return 0; }
        names.push_back(nm);
        tys.push_back(t);
      } while (c.eat(","));
      if (!c.eat(")")) { fail(c, "expected , or ) in a tuple type at " + near(c)); return 0; }
      return M.tuple(names, tys);
    }
    const Tok* w = c.peek();
    if (!w || w->k != 'w') { fail(c, "expected a type (bool, int, num, str, an enum, a record, [T; N] or (T, ...)) at " + near(c)); return 0; }
    c.i++;
    if (w->s == "bool") return 1;
    if (w->s == "int") return 2;
    if (w->s == "num") return 3;
    if (w->s == "str") return 4;
    auto it = M.type_of.find(w->s);
    if (it == M.type_of.end()) { c.i = from; fail(c, "unknown type " + w->s + ": declare it with enum or type"); return 0; }
    return it->second;
  }
  // ---- expressions (Pratt): or < and < not < comparison < + - < * / % < unary minus < postfix
  int expr(Cur& c) {
    if (c.is("if")) {
      const size_t from = c.i++;
      const int a = expr(c);
      if (a < 0) return -1;
      if (!c.eat("then")) { fail(c, "expected then after the condition"); return -1; }
      const int b = expr(c);
      if (b < 0) return -1;
      if (!c.eat("else")) { fail(c, "expected else: an if in an expression has both branches"); return -1; }
      const int d = expr(c);
      if (d < 0) return -1;
      Expr e = at(c, from, '?');
      e.a = a; e.b = b; e.c = d;
      return add(e);
    }
    if ((c.is("any") || c.is("all") || c.is("count")) && c.peek(1) && c.peek(1)->k == 'w' && c.is("in", 2)) {
      const size_t from = c.i;
      Expr e;
      e.s = c.peek()->s;
      e.names = {c.peek(1)->s};
      c.i += 3;
      e.a = expr_or(c);
      if (e.a < 0) return -1;
      if (!c.eat(":")) { fail(c, "expected : and the condition after the array"); return -1; }
      e.b = expr(c);
      if (e.b < 0) return -1;
      Expr q = at(c, from, 'Q');
      q.s = e.s; q.names = e.names; q.a = e.a; q.b = e.b;
      return add(q);
    }
    return expr_or(c);
  }
  int expr_or(Cur& c) {
    const size_t from = c.i;
    int l = expr_and(c);
    while (l >= 0 && c.eat("or")) {
      const int r = expr_and(c);
      if (r < 0) return -1;
      Expr e = at(c, from, '|');
      e.a = l; e.b = r;
      l = add(e);
    }
    return l;
  }
  int expr_and(Cur& c) {
    const size_t from = c.i;
    int l = expr_not(c);
    while (l >= 0 && c.eat("and")) {
      const int r = expr_not(c);
      if (r < 0) return -1;
      Expr e = at(c, from, '&');
      e.a = l; e.b = r;
      l = add(e);
    }
    return l;
  }
  int expr_not(Cur& c) {
    if (c.is("not")) {
      const size_t from = c.i++;
      const int a = expr_not(c);
      if (a < 0) return -1;
      Expr e = at(c, from, '!');
      e.a = a;
      return add(e);
    }
    return expr_cmp(c);
  }
  int expr_cmp(Cur& c) {
    const size_t from = c.i;
    const int l = expr_add(c);
    if (l < 0) return -1;
    for (const char* op : {"==", "!=", "<=", ">=", "<", ">"}) {
      if (!c.is(op)) continue;
      c.i++;
      const int r = expr_add(c);
      if (r < 0) return -1;
      Expr e = at(c, from, 'B');
      e.s = op; e.a = l; e.b = r;
      for (const char* op2 : {"==", "!=", "<=", ">=", "<", ">"}) if (c.is(op2)) { fail(c, "comparisons do not chain: join them with and"); return -1; }
      return add(e);
    }
    return l;
  }
  int expr_add(Cur& c) {
    const size_t from = c.i;
    int l = expr_mul(c);
    while (l >= 0 && (c.is("+") || c.is("-"))) {
      const std::string op = c.peek()->s;
      c.i++;
      const int r = expr_mul(c);
      if (r < 0) return -1;
      Expr e = at(c, from, 'B');
      e.s = op; e.a = l; e.b = r;
      l = add(e);
    }
    return l;
  }
  int expr_mul(Cur& c) {
    const size_t from = c.i;
    int l = expr_unary(c);
    while (l >= 0 && (c.is("*") || c.is("/") || c.is("%"))) {
      const std::string op = c.peek()->s;
      c.i++;
      const int r = expr_unary(c);
      if (r < 0) return -1;
      Expr e = at(c, from, 'B');
      e.s = op; e.a = l; e.b = r;
      l = add(e);
    }
    return l;
  }
  int expr_unary(Cur& c) {
    if (c.is("-")) {
      const size_t from = c.i++;
      const int a = expr_unary(c);
      if (a < 0) return -1;
      Expr e = at(c, from, '~');
      e.a = a;
      return add(e);
    }
    return expr_post(c);
  }
  int expr_post(Cur& c) {
    const size_t from = c.i;
    int l = primary(c);
    while (l >= 0) {
      if (c.eat(".")) {
        const Tok* f = c.peek();
        if (!f || f->k != 'w') { fail(c, "expected a field's name after ."); return -1; }
        c.i++;
        Expr e = at(c, from, '.');
        e.a = l; e.s = f->s;
        l = add(e);
      } else if (c.is("[")) {
        c.i++;
        const int ix = expr(c);
        if (ix < 0) return -1;
        if (!c.eat("]")) { fail(c, "expected ] after the index"); return -1; }
        Expr e = at(c, from, '[');
        e.a = l; e.b = ix;
        l = add(e);
      } else break;
    }
    return l;
  }
  bool args(Cur& c, const char* close, std::vector<int>& xs) {
    if (c.eat(close)) return true;
    do {
      const int a = expr(c);
      if (a < 0) return false;
      xs.push_back(a);
    } while (c.eat(","));
    if (!c.eat(close)) return fail(c, std::string("expected , or ") + close + " at " + near(c));
    return true;
  }
  // match E { P => V, ... }, or match E at a line's end with the arms on the lines under it (arms: the node's children).
  int match(Cur& c, const std::vector<Node>* arms_below) {
    const size_t from = c.i++;
    const int s = expr_or(c);
    if (s < 0) return -1;
    Expr e = at(c, from, 'M');
    e.a = s;
    auto arm = [&](Cur& a, const char* stop) -> bool {
      std::vector<Tok> pt;
      bool wild = false;
      do {
        const Tok* p = a.peek();
        if (!p || (p->k == 'p' && p->s != "-")) return fail(a, "expected a pattern (a value, or _) at " + near(a));
        if (p->s == "_") { wild = true; a.i++; continue; }
        if (p->s == "-") {  // a negative number
          const Tok* n = a.peek(1);
          if (!n || n->k != 'n') return fail(a, "expected a number after -");
          pt.push_back({'n', "-" + n->s, p->a, n->b});
          a.i += 2;
          continue;
        }
        pt.push_back(*p);
        a.i++;
        if (a.is(".") && a.peek(1) && a.peek(1)->k == 'w') { pt.back().s += "." + a.peek(1)->s; pt.back().b = a.peek(1)->b; a.i += 2; }
      } while (a.eat("|"));
      if (!a.eat("=>")) return fail(a, "expected => after the pattern");
      const int v = expr(a);
      if (v < 0) return false;
      if (stop && !a.is(stop) && !a.is(",")) return fail(a, std::string("expected , or ") + stop + " after the arm's value");
      e.pat_toks.push_back(pt);
      e.wild.push_back(wild);
      e.xs.push_back(v);
      return true;
    };
    if (c.eat("{")) {
      do { if (!arm(c, "}")) return -1; } while (c.eat(","));
      if (!c.eat("}")) { fail(c, "expected , or } in the match at " + near(c)); return -1; }
    } else {
      if (!c.end()) { fail(c, "expected { after match's value, or the arms on the lines under it"); return -1; }
      if (!arms_below || arms_below->empty()) { fail(c, "expected the match's arms: P => V on the lines under it, or { P => V, ... }"); return -1; }
      below = nullptr;  // an arm's value is one line
      for (auto& n : *arms_below) {
        if (n.bad) { failed = true; return -1; }
        Cur a{&n.t, 0, &n};
        if (!n.kids.empty()) { issue_at(n.kids[0], n.kids[0].a, n.kids[0].b, "an arm is one line: P => V"); return -1; }
        if (!arm(a, nullptr)) return -1;
        if (!a.end()) { fail(a, "unexpected " + near(a) + " after the arm's value"); return -1; }
      }
      arms_below_used = true;
    }
    e.tb = c.i > 0 ? (*c.t)[std::min(c.i, c.t->size()) - 1].b : e.ta;
    return add(e);
  }
  const std::vector<Node>* below = nullptr;  // the children of the line being read, for a match at its end
  bool arms_below_used = false;
  int primary(Cur& c) {
    const Tok* t = c.peek();
    if (!t) { fail(c, "expected a value at the end of the line"); return -1; }
    const size_t from = c.i;
    if (t->k == 'n') {
      c.i++;
      Expr e = at(c, from, 'k');
      e.d = atof(t->s.c_str());
      e.ty = t->s.find('.') == std::string::npos ? 2 : 3;
      return add(e);
    }
    if (t->k == 's') {
      c.i++;
      Expr e = at(c, from, 'k');
      e.d = M.intern_str(t->s);
      e.ty = 4;
      return add(e);
    }
    if (t->k == 'w') {
      if (t->s == "match") return match(c, below);
      static const char* reserved[] = {"if", "then", "else", "and", "or", "not", "let", "return", "in", "enum", "type", "fn", "kernel", "when"};
      for (const char* r : reserved) if (t->s == r) { fail(c, "expected a value, not " + t->s); return -1; }
      c.i++;
      if (t->s == "true" || t->s == "false" || t->s == "inf") {
        Expr e = at(c, from, 'k');
        e.d = t->s == "true" ? 1 : t->s == "false" ? 0 : INFINITY;
        e.ty = t->s == "inf" ? 3 : 1;
        return add(e);
      }
      if (c.is("(")) {  // a call
        c.i++;
        Expr e;
        if (!args(c, ")", e.xs)) return -1;
        Expr x = at(c, from, 'C');
        x.s = t->s; x.xs = e.xs;
        return add(x);
      }
      auto rec = M.type_of.find(t->s);
      if (c.is("{") && rec != M.type_of.end() && M.types[rec->second].k == REC) {  // a record literal (match E { ... } is not one)
        c.i++;
        Expr x;
        if (!c.eat("}")) {
          do {
            const Tok* f = c.peek();
            if (!f || f->k != 'w' || !c.is(":", 1)) { fail(c, "expected FIELD: VALUE in the record at " + near(c)); return -1; }
            c.i += 2;
            const int v = expr(c);
            if (v < 0) return -1;
            x.names.push_back(f->s);
            x.xs.push_back(v);
          } while (c.eat(","));
          if (!c.eat("}")) { fail(c, "expected , or } in the record at " + near(c)); return -1; }
        }
        Expr e = at(c, from, 'R');
        e.s = t->s; e.names = x.names; e.xs = x.xs;
        return add(e);
      }
      Expr e = at(c, from, 'n');
      e.s = t->s;
      return add(e);
    }
    if (t->s == "(") {
      c.i++;
      std::vector<int> xs;
      if (!args(c, ")", xs)) return -1;
      if (xs.empty()) { c.i = from; fail(c, "expected a value inside ( )"); return -1; }
      if (xs.size() == 1) return xs[0];
      Expr e = at(c, from, 'T');
      e.xs = xs;
      return add(e);
    }
    if (t->s == "[") {
      c.i++;
      std::vector<int> xs;
      if (!args(c, "]", xs)) return -1;
      if (xs.empty()) { c.i = from; fail(c, "an array has at least one element"); return -1; }
      Expr e = at(c, from, 'A');
      e.xs = xs;
      return add(e);
    }
    fail(c, "expected a value at " + near(c));
    return -1;
  }
  // A whole line's expression; a match at its end takes the node's children as its arms.
  int line_expr(Cur& c, const Node& n) {
    below = &n.kids;
    arms_below_used = false;
    const int e = expr(c);
    below = nullptr;
    if (e < 0) return -1;
    if (!c.end()) { fail(c, "unexpected " + near(c)); return -1; }
    if (!n.kids.empty() && !arms_below_used) { issue_at(n.kids[0], n.kids[0].a, n.kids[0].b, "this line is indented under a line that opens no block"); return -1; }
    return e;
  }

  // ---- statements
  // An if statement, its condition read: then return V on its line, or the block under it. Its index in M.st, or -1.
  int if_stmt(const Node& n, Cur& c, int cond) {
    Stmt s;
    s.k = 'i'; s.e = cond; s.line = n.no; s.ta = n.a; s.tb = n.b;
    std::vector<int> then_;
    if (c.eat("then")) {
      if (!c.is("return")) { fail(c, "expected return after then (if C then return V), or the block on the lines under the if"); return -1; }
      if (!n.kids.empty()) { issue_at(n.kids[0], n.kids[0].a, n.kids[0].b, "this line is indented under a line that opens no block"); return -1; }
      Node one = n;
      one.t.assign(n.t.begin() + c.i, n.t.end());
      if (!block({one}, then_)) return -1;
    } else {
      if (!c.end()) { fail(c, "expected then or the end of the line after the condition, not " + near(c)); return -1; }
      if (n.kids.empty()) { fail(c, "expected the block on the lines under the if"); return -1; }
      if (!block(n.kids, then_)) return -1;
    }
    s.then_ = then_;
    M.st.push_back(s);
    return (int)M.st.size() - 1;
  }
  // Whether a line that starts with if is a statement (if C then return V, or if C and a block) rather than an if expression.
  bool if_line(const Node& n) {
    Cur c{&n.t, 1, &n};
    const bool was = failed;
    const size_t issues = M.issues.size();
    const size_t exprs = M.ex.size();
    expr_or(c);
    const bool stmt = c.end() || (c.is("then") && c.is("return", 1));
    M.issues.resize(issues);  // read again below, either way
    M.ex.resize(exprs);
    failed = was;
    return stmt;
  }
  bool block(const std::vector<Node>& lines, std::vector<int>& out) {
    for (size_t i = 0; i < lines.size(); i++) {
      const Node& n = lines[i];
      if (n.bad) { failed = true; return false; }  // its problem is reported: no second one
      Cur c{&n.t, 0, &n};
      Stmt s;
      s.line = n.no; s.ta = n.a; s.tb = n.b;
      if (c.eat("let")) {
        const Tok* nm = c.peek();
        if (!nm || nm->k != 'w') return fail(c, "expected a name after let");
        c.i++;
        if (!c.eat("=")) return fail(c, "expected = after let " + nm->s);
        s.k = 'l'; s.name = nm->s; s.ta = nm->a; s.tb = nm->b;
        s.e = line_expr(c, n);
        if (s.e < 0) return false;
      } else if (c.eat("return")) {
        s.k = 'r';
        s.e = line_expr(c, n);
        if (s.e < 0) return false;
      } else if (c.is("if") && if_line(n)) {
        c.i++;
        const int cond = expr_or(c);
        if (cond < 0) return false;
        const int first = if_stmt(n, c, cond);
        if (first < 0) return false;
        int last = first;
        while (i + 1 < lines.size() && !lines[i + 1].t.empty() && lines[i + 1].t[0].k == 'w' && lines[i + 1].t[0].s == "else") {
          const Node& el = lines[++i];
          Cur d{&el.t, 1, &el};
          if (d.eat("if")) {
            const int c2 = expr_or(d);
            if (c2 < 0) return false;
            const int next = if_stmt(el, d, c2);
            if (next < 0) return false;
            M.st[last].else_ = {next};
            last = next;
            continue;
          }
          std::vector<int> b;
          if (d.is("return")) {
            if (!el.kids.empty()) { issue_at(el.kids[0], el.kids[0].a, el.kids[0].b, "this line is indented under a line that opens no block"); return false; }
            Node one = el;
            one.t.assign(el.t.begin() + d.i, el.t.end());
            if (!block({one}, b)) return false;
          } else {
            if (!d.end()) return fail(d, "expected the end of the line after else (its block under it), or else return V");
            if (el.kids.empty()) return fail(d, "expected the else's block on the lines under it");
            if (!block(el.kids, b)) return false;
          }
          M.st[last].else_ = b;
          break;
        }
        out.push_back(first);
        continue;
      } else if (c.is("else")) {
        return fail(c, "else follows an if at the same indent");
      } else {
        s.k = 'x';
        s.e = line_expr(c, n);
        if (s.e < 0) return false;
      }
      M.st.push_back(s);
      out.push_back((int)M.st.size() - 1);
    }
    return true;
  }

  // ---- declarations
  bool params(Cur& c, Fn& f) {
    if (!c.eat("(")) return fail(c, "expected ( and the parameters");
    if (c.eat(")")) return true;
    std::vector<std::string> pending;
    do {
      const Tok* n = c.peek();
      if (!n || n->k != 'w') return fail(c, "expected a parameter's name at " + near(c));
      c.i++;
      for (auto& x : f.pnames) if (x == n->s) { c.i--; return fail(c, "parameter " + n->s + " is named twice"); }
      for (auto& x : pending) if (x == n->s) { c.i--; return fail(c, "parameter " + n->s + " is named twice"); }
      pending.push_back(n->s);
      if (c.eat(":")) {
        const int t = type(c);
        if (!t) return false;
        for (auto& p : pending) { f.pnames.push_back(p); f.ptypes.push_back(t); }
        pending.clear();
      }
    } while (c.eat(","));
    if (!pending.empty()) return fail(c, "expected : and the type of " + pending.back());
    if (!c.eat(")")) return fail(c, "expected , or ) at " + near(c));
    return true;
  }
  // ---- relations and rules (step 9)
  bool scalar(int t) const { const Kind k = M.types[t].k; return k == BOOL || k == INT || k == NUM || k == STR || k == ENUM; }
  // rel NAME(FIELD: TYPE, ...), or input rel NAME [(FIELD: TYPE, ...)]: one of the engine's, its fields as the engine gives them.
  void rel_decl(const Node& n) {
    Cur c{&n.t, 1, &n};
    const bool input = n.t[0].s == "input";
    if (input && !c.eat("rel")) { fail(c, "expected rel after input: input rel NAME"); return; }
    const Tok* nm = c.peek();
    if (!nm || nm->k != 'w') { fail(c, "expected the relation's name"); return; }
    c.i++;
    if (M.rel_of.count(nm->s) || M.fn_of.count(nm->s)) { c.i--; fail(c, (M.rel_of.count(nm->s) ? "relation " : "function ") + nm->s + " is already declared"); return; }
    if (!n.kids.empty()) { issue_at(n.kids[0], n.kids[0].a, n.kids[0].b, "a relation is declared on one line"); return; }
    Rel r;
    r.name = nm->s; r.input = input; r.line = n.no; r.ta = nm->a; r.tb = nm->b;
    const InputRel* in = nullptr;
    if (input) {
      std::string names;
      for (auto& x : input_rels()) { if (nm->s == x.name) in = &x; names += (names.empty() ? "" : ", ") + std::string(x.name); }
      if (!in) { c.i--; fail(c, "the engine gives " + names + ": input rel names one of them"); return; }
    }
    if (c.is("(")) {
      Fn f;
      if (!params(c, f)) return;
      if (f.pnames.empty()) { c.i--; fail(c, "a relation has at least one field"); return; }
      for (size_t i = 0; i < f.ptypes.size(); i++)
        if (!scalar(f.ptypes[i])) { issue_at(n, nm->a, nm->b, "a relation's fields are bool, int, num, str or an enum: " + f.pnames[i] + " is " + M.name(f.ptypes[i])); return; }
      r.fields = f.pnames;
      r.types = f.ptypes;
    } else if (!input) { fail(c, "expected ( and the relation's fields: rel NAME(FIELD: TYPE, ...)"); return; }
    if (!input && c.eat("=")) {  // = components(R): R's strongly connected parts
      if (!c.eat("components")) { fail(c, "expected components(RELATION) after =: a relation's tuples are its rules', or a graph's components"); return; }
      if (!c.eat("(")) { fail(c, "expected ( and the relation whose components it holds: components(RELATION)"); return; }
      const Tok* g = c.peek();
      if (!g || g->k != 'w') { fail(c, "expected the relation whose components it holds: components(RELATION)"); return; }
      r.from_name = g->s; r.fa = g->a; r.fb = g->b;
      c.i++;
      if (!c.eat(")")) { fail(c, "expected ) after components(" + g->s); return; }
      if (r.types.size() != 2 || r.types[0] != r.types[1]) { issue_at(n, nm->a, nm->b, "a components relation has two fields of one type: (member: T, component: T)"); return; }
    }
    if (in) {
      std::vector<std::string> want;
      std::vector<int> wt;
      std::string list;
      for (auto& f : in->fields) {
        want.push_back(f.name);
        wt.push_back(f.k == BOOL ? 1 : f.k == INT ? 2 : f.k == NUM ? 3 : 4);
        list += (list.empty() ? "" : ", ") + std::string(f.name) + ": " + M.name(wt.back());
      }
      if (r.fields.empty()) { r.fields = want; r.types = wt; }
      else if (r.fields != want || r.types != wt) { issue_at(n, nm->a, nm->b, "the engine's " + r.name + " is (" + list + "): write input rel " + r.name + ", or its fields as they are"); return; }
    }
    if (!c.end()) { fail(c, "unexpected " + near(c)); return; }
    M.rels.push_back(r);
    M.rel_of[r.name] = (int)M.rels.size() - 1;
  }
  // A relation's arguments, ( ... ): all by position or all by name (FIELD: VALUE; a field left out is any value). A head gives
  // every field; a body's _ is any value. The checker sorts each argument into a name it binds, one bound before, or a value.
  bool lit(Cur& c, int ri, Lit& L, bool head) {
    const Rel& R = M.rels[ri];
    const size_t nf = R.fields.size();
    L.rel = ri;
    L.args.assign(nf, Arg{});
    std::vector<char> given(nf, 0);
    if (!c.eat("(")) return fail(c, "expected ( and " + R.name + "'s fields");
    bool named = false, positional = false;
    size_t k = 0;
    std::string fields;
    for (size_t j = 0; j < nf; j++) fields += (j ? ", " : "") + R.fields[j];
    if (!c.is(")")) do {
      size_t f = nf;
      if (c.peek() && c.peek()->k == 'w' && c.is(":", 1)) {
        if (positional) return fail(c, "write every field by name (FIELD: VALUE) or none");
        named = true;
        for (size_t j = 0; j < nf; j++) if (R.fields[j] == c.peek()->s) f = j;
        if (f == nf) return fail(c, R.name + " has no field " + c.peek()->s + ": its fields are " + fields);
        if (given[f]) return fail(c, "field " + R.fields[f] + " is given twice");
        c.i += 2;
      } else {
        if (named) return fail(c, "write every field by name (FIELD: VALUE) or none");
        positional = true;
        f = k;
        if (f >= nf) return fail(c, R.name + " has " + std::to_string(nf) + " field" + (nf == 1 ? "" : "s") + " (" + fields + "), not more");
      }
      k++;
      given[f] = 1;
      Arg& a = L.args[f];
      if (c.is("_")) {
        if (head) return fail(c, "a rule's head gives each field a value, not _");
        c.i++;
      } else {
        a.e = expr(c);
        if (a.e < 0) return false;
        a.k = 'e';
      }
    } while (c.eat(","));
    if (!c.eat(")")) return fail(c, "expected , or ) at " + near(c));
    if (positional && k != nf) { c.i--; return fail(c, R.name + " has " + std::to_string(nf) + " field" + (nf == 1 ? "" : "s") + " (" + fields + "): give each, or _, or name the ones you mean"); }
    if (head) for (size_t j = 0; j < nf; j++) if (!given[j]) { c.i--; return fail(c, "the head gives every field: " + R.name + "." + R.fields[j] + " is missing"); }
    return true;
  }
  // One clause of a rule's body: RELATION(...), not RELATION(...), let NAME = VALUE, or a condition (a bool).
  bool clause(Cur& c, Rule& r) {
    const Tok* x = c.peek();
    if (!x) return fail(c, "expected a clause: a relation, not and a relation, let NAME = VALUE, or a condition");
    Clause k;
    k.line = x->line ? x->line : c.node->no; k.ta = x->a; k.tb = x->b;
    const bool neg = c.is("not") && c.peek(1) && c.peek(1)->k == 'w' && M.find_rel(c.peek(1)->s) >= 0 && c.is("(", 2);
    const Tok* nm = c.peek(neg ? 1 : 0);
    if (nm->k == 'w' && M.find_rel(nm->s) >= 0 && c.is("(", neg ? 2 : 1)) {
      c.i += neg ? 2 : 1;
      k.k = 'a';
      k.lit.neg = neg;
      k.lit.line = nm->line ? nm->line : c.node->no; k.lit.ta = nm->a; k.lit.tb = nm->b;
      if (!lit(c, M.find_rel(nm->s), k.lit, false)) return false;
    } else if (c.eat("let")) {
      const Tok* v = c.peek();
      if (!v || v->k != 'w') return fail(c, "expected a name after let");
      c.i++;
      if (!c.eat("=")) return fail(c, "expected = after let " + v->s);
      k.k = 'l'; k.name = v->s; k.ta = v->a; k.tb = v->b;
      k.e = expr(c);
      if (k.e < 0) return false;
    } else {
      k.k = 'c';
      k.e = expr(c);
      if (k.e < 0) return false;
    }
    r.body.push_back(std::move(k));
    return true;
  }
  // derive HEAD [when CLAUSE, ...]. The lines under it continue it: a line break between two clauses stands for a comma (none
  // is added inside brackets, or where a line ends or the next begins with a comma, an operator, when, and or or).
  void derive_decl(const Node& n) {
    std::vector<Tok> t = n.t;
    int depth = 0;
    auto count = [&](const Tok& k) { if (k.k == 'p') depth += (k.s == "(" || k.s == "[" || k.s == "{") - (k.s == ")" || k.s == "]" || k.s == "}"); };
    auto among = [](const Tok& k, std::initializer_list<const char*> p, std::initializer_list<const char*> w) {
      for (const char* x : k.k == 'p' ? p : k.k == 'w' ? w : std::initializer_list<const char*>{}) if (k.s == x) return true;
      return false;
    };
    auto ends_open = [&](const Tok& k) {
      return among(k, {",", "(", "[", "{", "=", "==", "!=", "<", "<=", ">", ">=", "+", "-", "*", "/", "%", "|", "=>", "->", ":"}, {"when", "and", "or", "not", "if", "then", "else", "in"});
    };
    auto starts_on = [&](const Tok& k) {
      return among(k, {",", ")", "]", "}", "==", "!=", "<", "<=", ">", ">=", "+", "*", "/", "%", "|", ".", "=>"}, {"when", "and", "or", "then", "else"});
    };
    for (auto& k : t) count(k);
    bool bad = false;
    std::function<void(const std::vector<Node>&)> more = [&](const std::vector<Node>& kids) {
      for (auto& k : kids) {
        if (k.bad) { bad = true; return; }
        if (!k.t.empty() && depth == 0 && !ends_open(t.back()) && !starts_on(k.t.front())) t.push_back({'p', ",", t.back().b, t.back().b, t.back().line});
        for (auto& x : k.t) { count(x); t.push_back(x); }
        more(k.kids);
        if (bad) return;
      }
    };
    more(n.kids);
    if (bad) { failed = true; return; }  // a line under it did not lex: reported
    Cur c{&t, 1, &n};
    Rule r;
    r.line = n.no;
    const Tok* h = c.peek();
    if (!h || h->k != 'w') { fail(c, "expected the relation the rule derives: derive NAME(...)"); return; }
    const int ri = M.find_rel(h->s);
    if (ri < 0) { fail(c, M.fn_of.count(h->s) ? h->s + " is a function: a rule derives a relation (rel NAME(...))" : "unknown relation " + h->s + ": declare it with rel NAME(FIELD: TYPE, ...)"); return; }
    if (!M.rels[(size_t)ri].from_name.empty()) { fail(c, h->s + " is components(" + M.rels[(size_t)ri].from_name + "): no rule derives it"); return; }
    r.rel = ri; r.ta = h->a; r.tb = h->b;
    c.i++;
    Lit head;
    if (!lit(c, ri, head, true)) return;
    for (auto& a : head.args) r.head.push_back(a.e);
    if (c.eat("when")) {
      do { if (!clause(c, r)) return; } while (c.eat(","));
    }
    if (!c.end()) { fail(c, "expected , and the next clause, or the rule's end, at " + near(c)); return; }
    M.rules.push_back(std::move(r));
  }
  void decl_names(const Node& n) {  // first, the types' names, so each declaration may name any type
    if (n.t.size() < 2 || n.t[1].k != 'w') return;
    const std::string &kw = n.t[0].s, &nm = n.t[1].s;
    if (kw == "enum" || kw == "type") {
      if (M.type_of.count(nm) || nm == "bool" || nm == "int" || nm == "num" || nm == "str") return;  // reported in pass 0
      if (kw == "enum") { M.enums.push_back({nm, {}, -1, n.no}); M.type_of[nm] = M.intern({ENUM, (int)M.enums.size() - 1}); }
      else { Rec r; r.name = nm; r.line = n.no; M.recs.push_back(r); M.type_of[nm] = M.intern({REC, (int)M.recs.size() - 1}); }
    }
  }
  // Pass 0 reads enums and records, pass 1 functions' headers, pass 2 their bodies.
  void decl(const Node& n, int pass) {
    const std::string kw = n.t[0].s;
    const bool ty = kw == "enum" || kw == "type";
    if (ty != (pass == 0) && (ty || pass == 0)) return;
    failed = false;
    if (kw == "derive") { if (pass == 2) derive_decl(n); return; }
    if (kw == "rel" || kw == "input") { if (pass == 1) rel_decl(n); return; }
    if (pass == 2) {
      for (auto& f : M.fns) {
        if (f.line != n.no) continue;
        std::vector<int> body;
        if (!block(n.kids, body)) { f.ok = false; return; }
        f.body = body;
      }
      return;
    }
    Cur c{&n.t, 1, &n};
    const Tok* nm = c.peek();
    if (!nm || nm->k != 'w') { fail(c, "expected the " + kw + "'s name"); return; }
    c.i++;
    if (kw == "enum" || kw == "type") {
      auto it = M.type_of.find(nm->s);
      const bool mine = it != M.type_of.end() && ((kw == "enum" && M.types[it->second].k == ENUM && M.enums[M.types[it->second].ref].line == n.no) ||
                                                  (kw == "type" && M.types[it->second].k == REC && M.recs[M.types[it->second].ref].line == n.no));
      if (!mine) { c.i--; fail(c, nm->s == "bool" || nm->s == "int" || nm->s == "num" || nm->s == "str" ? nm->s + " is a built-in type" : "type " + nm->s + " is already declared"); return; }
      if (!n.kids.empty()) { issue_at(n.kids[0], n.kids[0].a, n.kids[0].b, "a " + kw + " is declared on one line"); return; }
      if (!c.eat("=")) { fail(c, "expected = after " + kw + " " + nm->s); return; }
      if (kw == "enum") {
        Enum& E = M.enums[M.types[it->second].ref];
        do {
          const Tok* v = c.peek();
          if (!v || v->k != 'w') { fail(c, "expected a value's name at " + near(c)); return; }
          for (auto& x : E.vals) if (x == v->s) { fail(c, "value " + v->s + " is listed twice"); return; }
          if (v->s == "true" || v->s == "false" || v->s == "inf" || v->s == "_") { fail(c, v->s + " cannot name a value"); return; }
          E.vals.push_back(v->s);
          c.i++;
        } while (c.eat("|"));
        if (E.vals.size() > 256) { fail(c, "an enum has at most 256 values"); return; }
        if (c.eat("else")) {
          const Tok* v = c.peek();
          if (!v || v->k != 'w') { fail(c, "expected the value a spare code reads as, after else"); return; }
          for (size_t k = 0; k < E.vals.size(); k++) if (E.vals[k] == v->s) E.other = (int)k;
          if (E.other < 0) { fail(c, v->s + " is not one of " + E.name + "'s values"); return; }
          c.i++;
        }
      } else {
        const int ri = M.types[it->second].ref;
        if (!c.eat("{")) { fail(c, "expected { and the record's fields"); return; }
        do {
          const Tok* f = c.peek();
          if (!f || f->k != 'w') { fail(c, "expected a field's name at " + near(c)); return; }
          c.i++;
          for (auto& x : M.recs[ri].fields) if (x.name == f->s) { c.i--; fail(c, "field " + f->s + " is named twice"); return; }
          if (!c.eat(":")) { fail(c, "expected : and the field's type"); return; }
          Field fd{f->s, 0, -1};
          const size_t tfrom = c.i;
          fd.type = type(c);
          if (!fd.type) return;
          if (fd.type == it->second) { c.i = tfrom; fail(c, "a record cannot hold itself"); return; }
          if (c.eat("=")) { fd.def = expr(c); if (fd.def < 0) return; }
          M.recs[ri].fields.push_back(fd);
        } while (c.eat(","));
        if (!c.eat("}")) { fail(c, "expected , or } at " + near(c)); return; }
      }
      if (!c.end()) fail(c, "unexpected " + near(c));
      return;
    }
    // fn or kernel: its header (pass 1)
    {
      Fn f;
      f.name = nm->s; f.kernel = kw == "kernel"; f.line = n.no; f.ta = nm->a; f.tb = nm->b;
      if (M.fn_of.count(nm->s) || M.rel_of.count(nm->s)) { c.i--; fail(c, (M.fn_of.count(nm->s) ? "function " : "relation ") + nm->s + " is already declared"); return; }
      if (!params(c, f)) return;
      if (!c.eat("->")) { fail(c, "expected -> and the result's type"); return; }
      f.ret = type(c);
      if (!f.ret) return;
      if (!c.end()) { fail(c, "unexpected " + near(c) + ": the body goes on the lines under the header"); return; }
      if (n.kids.empty()) { fail(c, "expected the body on the lines under the header"); return; }
      M.fns.push_back(f);
      M.fn_of[f.name] = (int)M.fns.size() - 1;
      return;
    }
  }
};

// ---------------------------------------------------------------- the checker
struct Checker {
  Module& M;
  struct Local { std::string name; int slot, type; };
  std::vector<Local> scope;
  Fn* fn = nullptr;
  bool bad = false;  // a problem in the function being checked: its first is reported
  bool in_rule = false;  // checking a rule: an unknown name is one its body does not bind

  void issue(int e, const std::string& m) {
    if (bad) return;
    bad = true;
    const Expr& x = M.ex[e];
    M.issues.push_back({x.line, 0, 0, x.ta, x.tb, m});
  }
  void issue_st(const Stmt& s, const std::string& m) {
    if (bad) return;
    bad = true;
    M.issues.push_back({s.line, 0, 0, s.ta, s.tb, m});
  }
  const Local* local(const std::string& n) const {
    for (size_t i = scope.size(); i-- > 0;) if (scope[i].name == n) return &scope[i];
    return nullptr;
  }
  int bind(const std::string& n, int type) {
    scope.push_back({n, fn ? fn->slots++ : 0, type});
    return scope.back().slot;
  }
  // An enum value by name: the expected enum's, or the one enum's that has it.
  int value(const std::string& n, int expect, double& code, std::string& why) {
    if (expect && M.types[expect].k == ENUM) {
      const Enum& E = M.enums[M.types[expect].ref];
      for (size_t k = 0; k < E.vals.size(); k++) if (E.vals[k] == n) { code = (double)k; return expect; }
    }
    int found = 0;
    std::string where;
    for (size_t r = 0; r < M.enums.size(); r++)
      for (size_t k = 0; k < M.enums[r].vals.size(); k++)
        if (M.enums[r].vals[k] == n) { found = found ? -1 : M.intern({ENUM, (int)r}); code = (double)k; where += (where.empty() ? "" : " and ") + M.enums[r].name; }
    if (found < 0) why = n + " is a value of " + where + ": write which, as " + where.substr(0, where.find(' ')) + "." + n;
    return found;
  }
  int unify(int e, int a, int b) {  // the type two branches give
    if (!a || !b) return 0;
    if (a == b) return a;
    const bool ab = M.fits(a, b), ba = M.fits(b, a);
    if (ab && ba) return M.types[a].k == REC && M.recs[M.types[a].ref].name.empty() ? b : a;  // a tuple and a record: the record
    if (ab) return b;
    if (ba) return a;
    issue(e, "the branches give " + M.name(a) + " and " + M.name(b));
    return 0;
  }
  int check(int e, int expect) {
    Expr& x = M.ex[e];
    int t = 0;
    switch (x.op) {
      case 'k': t = x.ty; break;
      case 'n': {
        if (const Local* l = local(x.s)) { x.op = 'v'; x.d = l->slot; t = l->type; break; }
        std::string why;
        double code = 0;
        const int et = value(x.s, expect, code, why);
        if (et > 0) { x.op = 'k'; x.d = code; t = et; break; }
        if (et < 0) { issue(e, why); break; }
        if (M.type_of.count(x.s)) { issue(e, x.s + " is a type: a value of it is written " + x.s + "{...} or " + x.s + ".VALUE"); break; }
        if (M.find_fn(x.s) >= 0) { issue(e, x.s + " is a function: call it, " + x.s + "(...)"); break; }
        if (M.find_rel(x.s) >= 0) { issue(e, x.s + " is a relation: a rule's body names it with its fields, " + x.s + "(...)"); break; }
        issue(e, in_rule ? x.s + " is not bound: a rule's names are bound by the relations before it in its body, or by let" : "unknown name " + x.s);
        break;
      }
      case '!': {
        const int a = check(x.a, 1);
        if (a && a != 1) issue(x.a, "not takes a bool, not " + M.name(a));
        t = 1;
        break;
      }
      case '~': {
        const int a = check(x.a, expect);
        if (a && !M.numeric(a)) issue(x.a, "- takes a number, not " + M.name(a));
        t = a;
        break;
      }
      case '&': case '|': {
        const int a = check(x.a, 1), b = check(x.b, 1);
        if (a && a != 1) issue(x.a, std::string(x.op == '&' ? "and" : "or") + " takes bools, not " + M.name(a));
        if (b && b != 1) issue(x.b, std::string(x.op == '&' ? "and" : "or") + " takes bools, not " + M.name(b));
        t = 1;
        break;
      }
      case 'B': {
        const bool cmp = x.s == "==" || x.s == "!=" || x.s == "<" || x.s == "<=" || x.s == ">" || x.s == ">=";
        int a, b;
        if (M.ex[x.a].op == 'n' && !local(M.ex[x.a].s) && M.ex[x.b].op != 'n') { b = check(x.b, 0); a = check(x.a, b); }  // `none == c`: the value from c
        else { a = check(x.a, 0); b = check(x.b, a); }
        if (!a || !b) { t = cmp ? 1 : 0; break; }
        if (x.s == "==" || x.s == "!=") {
          if (!M.fits(a, b) && !M.fits(b, a)) issue(e, x.s + " compares values of one type, not " + M.name(a) + " and " + M.name(b));
          else if (M.types[a].k == REC || M.types[a].k == ARR) issue(e, x.s + " compares bools, numbers and enums: compare the fields");
          t = 1;
        } else {
          if (!M.numeric(a)) issue(x.a, x.s + " takes numbers, not " + M.name(a));
          else if (!M.numeric(b)) issue(x.b, x.s + " takes numbers, not " + M.name(b));
          t = cmp ? 1 : (M.types[a].k == INT && M.types[b].k == INT ? 2 : 3);
        }
        break;
      }
      case 'C': {
        const int f = M.find_fn(x.s);
        if (f < 0 && M.find_rel(x.s) >= 0) { issue(e, x.s + " is a relation: it is a clause of a rule's body of its own, not a value"); break; }
        if (f < 0) { issue(e, "unknown function " + x.s); break; }
        const Fn& g = M.fns[f];
        if (x.xs.size() != g.ptypes.size()) { issue(e, x.s + " takes " + std::to_string(g.ptypes.size()) + " argument" + (g.ptypes.size() == 1 ? "" : "s") + ", not " + std::to_string(x.xs.size())); break; }
        for (size_t i = 0; i < x.xs.size(); i++) {
          const int a = check(x.xs[i], g.ptypes[i]);
          if (a && !M.fits(a, g.ptypes[i])) issue(x.xs[i], x.s + "'s " + g.pnames[i] + " is " + M.name(g.ptypes[i]) + ", not " + M.name(a));
        }
        x.d = f;
        if (fn && std::find(fn->calls.begin(), fn->calls.end(), f) == fn->calls.end()) fn->calls.push_back(f);
        t = g.ret;
        break;
      }
      case '.': {
        const Expr& base = M.ex[x.a];
        if (base.op == 'n' && !local(base.s) && M.type_of.count(base.s) && M.types[M.type_of[base.s]].k == ENUM) {  // Enum.value
          const int et = M.type_of[base.s];
          const Enum& E = M.enums[M.types[et].ref];
          for (size_t k = 0; k < E.vals.size(); k++) if (E.vals[k] == x.s) { x.op = 'k'; x.d = (double)k; t = et; }
          if (!t) issue(e, x.s + " is not one of " + E.name + "'s values");
          break;
        }
        const int a = check(x.a, 0);
        if (!a) break;
        if (M.types[a].k != REC) { issue(e, M.name(a) + " has no fields"); break; }
        const Rec& r = M.recs[M.types[a].ref];
        for (size_t i = 0; i < r.fields.size(); i++) if (r.fields[i].name == x.s) { x.d = (double)i; t = r.fields[i].type; }
        if (!t) issue(e, M.name(a) + " has no field " + x.s);
        break;
      }
      case '[': {
        const int a = check(x.a, 0), b = check(x.b, 2);
        if (a && M.types[a].k != ARR) { issue(x.a, "only an array is indexed, not " + M.name(a)); break; }
        if (b && M.types[b].k != INT) { issue(x.b, "an index is an int, not " + M.name(b)); break; }
        t = a ? M.types[a].ref : 0;
        break;
      }
      case 'T': {
        const int want = expect && M.types[expect].k == REC && M.recs[M.types[expect].ref].fields.size() == x.xs.size() ? M.types[expect].ref : -1;
        std::vector<int> tys;
        std::vector<std::string> names;
        bool ok = true;
        for (size_t i = 0; i < x.xs.size(); i++) {
          const int ft = want >= 0 ? M.recs[want].fields[i].type : 0;
          const int a = check(x.xs[i], ft);
          ok &= a != 0;
          tys.push_back(a);
          names.push_back(std::to_string(i));
        }
        if (!ok) break;
        t = M.tuple(names, tys);
        break;
      }
      case 'A': {
        const int want = expect && M.types[expect].k == ARR ? M.types[expect].ref : 0;
        int el = check(x.xs[0], want);
        for (size_t i = 1; i < x.xs.size() && el; i++) {
          const int a = check(x.xs[i], el);
          if (!a) { el = 0; break; }
          if (M.fits(a, el)) continue;
          if (M.fits(el, a)) { el = a; continue; }
          issue(x.xs[i], "an array's elements share one type: " + M.name(el) + ", not " + M.name(a));
          el = 0;
        }
        if (el) t = M.intern({ARR, el, (int)x.xs.size()});
        break;
      }
      case 'R': {
        auto it = M.type_of.find(x.s);
        if (it == M.type_of.end() || M.types[it->second].k != REC) { issue(e, x.s + " is not a record type"); break; }
        const int ri = M.types[it->second].ref;
        const size_t nf = M.recs[ri].fields.size();
        const std::string rn = M.recs[ri].name;
        std::vector<int> full(nf, -1);
        bool ok = true;
        for (size_t i = 0; i < x.names.size() && ok; i++) {
          int k = -1;
          for (size_t j = 0; j < nf; j++) if (M.recs[ri].fields[j].name == x.names[i]) k = (int)j;
          if (k < 0) { issue(x.xs[i], rn + " has no field " + x.names[i]); ok = false; break; }
          if (full[k] >= 0) { issue(x.xs[i], "field " + x.names[i] + " is given twice"); ok = false; break; }
          const int ft = M.recs[ri].fields[k].type;
          const int a = check(x.xs[i], ft);
          if (a && !M.fits(a, ft)) { issue(x.xs[i], rn + "." + x.names[i] + " is " + M.name(ft) + ", not " + M.name(a)); ok = false; }
          full[k] = x.xs[i];
        }
        for (size_t j = 0; j < nf && ok; j++) {
          if (full[j] >= 0) continue;
          if (M.recs[ri].fields[j].def < 0) { issue(e, rn + "." + M.recs[ri].fields[j].name + " has no default: give it"); ok = false; break; }
          full[j] = M.recs[ri].fields[j].def;
        }
        if (!ok) break;
        x.xs = full;
        t = it->second;
        break;
      }
      case '?': {
        const int c = check(x.a, 1);
        if (c && c != 1) issue(x.a, "if takes a bool condition, not " + M.name(c));
        const int a = check(x.b, expect);
        const int b = check(x.c, expect ? expect : a);
        t = unify(e, a, b);
        break;
      }
      case 'Q': {
        const int a = check(x.a, 0);
        if (a && M.types[a].k != ARR) { issue(x.a, x.s + " goes over an array, not " + M.name(a)); break; }
        if (!a) break;
        if (local(x.names[0])) { issue(e, x.names[0] + " is already defined here"); break; }
        x.d = bind(x.names[0], M.types[a].ref);
        const int b = check(x.b, 1);
        scope.pop_back();
        if (b && b != 1) issue(x.b, x.s + " takes a bool condition, not " + M.name(b));
        t = x.s == "count" ? 2 : 1;
        break;
      }
      case 'M': {
        const int s = check(x.a, 0);
        if (!s) break;
        const Type st = M.types[s];
        if (st.k != ENUM && st.k != BOOL && st.k != INT) { issue(x.a, "match takes an enum, a bool or an int, not " + M.name(s)); break; }
        const std::string en = st.k == ENUM ? M.enums[st.ref].name : "";
        const size_t n = st.k == ENUM ? M.enums[st.ref].vals.size() : st.k == BOOL ? 2 : 0;
        std::set<double> seen;
        bool all = false;
        x.pats.assign(x.xs.size(), {});
        auto pat_issue = [&](const Tok& p, const std::string& m) { if (!bad) { bad = true; M.issues.push_back({x.line, 0, 0, p.a, p.b, m}); } };
        int r = 0;
        for (size_t i = 0; i < x.xs.size() && !bad; i++) {
          if (all) { issue(x.xs[i], "this arm is never reached: an arm above matches everything"); break; }
          for (auto& p : x.pat_toks[i]) {
            double code = -1;
            std::string nm = p.s;
            if (st.k == ENUM) {
              const size_t dot = nm.find('.');
              if (dot != std::string::npos) {
                if (nm.substr(0, dot) != en) { pat_issue(p, nm + " is not a value of " + en); break; }
                nm = nm.substr(dot + 1);
              }
              for (size_t k = 0; k < n; k++) if (M.enums[st.ref].vals[k] == nm) code = (double)k;
              if (code < 0) { pat_issue(p, nm + " is not one of " + en + "'s values"); break; }
            } else if (st.k == BOOL) {
              if (nm != "true" && nm != "false") { pat_issue(p, "a bool's patterns are true and false"); break; }
              code = nm == "true" ? 1 : 0;
            } else {
              if (p.k != 'n' || nm.find('.') != std::string::npos) { pat_issue(p, "an int's patterns are whole numbers"); break; }
              code = atof(nm.c_str());
            }
            if (seen.count(code)) { pat_issue(p, nm + " is already matched by an arm above"); break; }
            seen.insert(code);
            x.pats[i].push_back(code);
          }
          if (bad) break;
          if (x.wild[i]) all = true;
          const int a = check(x.xs[i], expect ? expect : r);
          if (!a) { r = 0; break; }
          r = i == 0 ? a : unify(x.xs[i], r, a);
          if (!r) break;
        }
        if (bad || !r) break;
        if (!all) {
          std::string miss;
          for (size_t k = 0; k < n; k++) if (!seen.count((double)k)) miss += (miss.empty() ? "" : ", ") + (st.k == ENUM ? M.enums[st.ref].vals[k] : std::string(k ? "true" : "false"));
          if (!n) miss = "the other ints";
          if (!miss.empty()) { issue(e, "the match does not cover " + miss + ": add arms, or _ => V"); break; }
        }
        t = r;
        break;
      }
      case 'v': t = x.ty; break;
    }
    x.ty = t;
    return t;
  }
  // A block's statements; true when it always returns.
  bool block(const std::vector<int>& b, bool top) {
    const size_t mark = scope.size();
    bool returns = false;
    for (size_t i = 0; i < b.size(); i++) {
      Stmt& s = M.st[b[i]];
      if (returns) { issue_st(s, "this line is never reached: the lines above always return"); break; }
      if (s.k == 'l') {
        if (local(s.name)) { issue_st(s, s.name + " is already defined here"); break; }
        const int t = check(s.e, 0);
        if (!t) break;
        s.slot = bind(s.name, t);
      } else if (s.k == 'r' || s.k == 'x') {
        if (s.k == 'x' && (!top || i + 1 != b.size())) { issue_st(s, "a value on a line of its own is the body's result: its last line (or return it)"); break; }
        const int t = check(s.e, fn->ret);
        if (t && !M.fits(t, fn->ret)) { issue(s.e, fn->name + " gives " + M.name(fn->ret) + ", not " + M.name(t)); break; }
        returns = true;
      } else if (s.k == 'i') {
        const int c = check(s.e, 1);
        if (c && c != 1) { issue(s.e, "if takes a bool condition, not " + M.name(c)); break; }
        const bool a = block(s.then_, false);
        const bool e = !s.else_.empty() && block(s.else_, false);
        returns = a && e;
      }
    }
    scope.resize(mark);
    return returns;
  }
  // A rule: its clauses in order (a relation binds each name it meets first; a not, a condition and a let read names bound
  // before them), then its head, whose every name the body binds.
  void rule(Rule& r) {
    Fn top;
    top.name = "the rule";
    fn = &top;
    bad = false;
    scope.clear();
    in_rule = true;
    const Rel& H = M.rels[r.rel];
    if (H.input) { bad = true; M.issues.push_back({r.line, 0, 0, r.ta, r.tb, H.name + " is an input: the engine fills it, so a rule derives a relation of its own"}); }
    for (auto& k : r.body) {
      if (bad) break;
      if (k.k == 'c') {
        const int t = check(k.e, 1);
        if (t && t != 1) issue(k.e, "a rule's condition is a bool, not " + M.name(t));
        continue;
      }
      if (k.k == 'l') {
        if (local(k.name)) { bad = true; M.issues.push_back({k.line, 0, 0, k.ta, k.tb, k.name + " is already bound here"}); break; }
        const int t = check(k.e, 0);
        if (!t) break;
        k.slot = bind(k.name, t);
        continue;
      }
      Lit& L = k.lit;
      const Rel& R = M.rels[L.rel];
      std::vector<int> mine;  // the slots this relation binds
      for (size_t f = 0; f < L.args.size() && !bad; f++) {
        Arg& a = L.args[f];
        if (a.k == 'w') continue;
        const int ft = R.types[f];
        Expr& x = M.ex[a.e];
        if (x.op == 'n') {
          double code = 0;
          std::string why;
          if (const Local* l = local(x.s)) {
            if (!M.fits(l->type, ft) && !M.fits(ft, l->type)) { issue(a.e, x.s + " is " + M.name(l->type) + ", but " + R.name + "." + R.fields[f] + " is " + M.name(ft)); break; }
            a.k = 'm'; a.slot = l->slot; a.here = std::find(mine.begin(), mine.end(), l->slot) != mine.end();
            x.op = 'v'; x.d = l->slot; x.ty = l->type;
            continue;
          }
          if (!value(x.s, ft, code, why) && !M.type_of.count(x.s) && M.find_fn(x.s) < 0 && M.find_rel(x.s) < 0) {  // a new name
            if (L.neg) { issue(a.e, x.s + " is not bound before the not: a negated relation tests names bound before it, or _"); break; }
            a.k = 'b'; a.slot = bind(x.s, ft);
            mine.push_back(a.slot);
            x.op = 'v'; x.d = a.slot; x.ty = ft;
            continue;
          }
        }
        a.k = 'e';
        const int t = check(a.e, ft);
        if (t && !M.fits(t, ft)) issue(a.e, R.name + "." + R.fields[f] + " is " + M.name(ft) + ", not " + M.name(t));
      }
    }
    for (size_t f = 0; f < r.head.size() && !bad; f++) {
      const int ft = H.types[f];
      const int t = check(r.head[f], ft);
      if (t && !M.fits(t, ft)) issue(r.head[f], H.name + "." + H.fields[f] + " is " + M.name(ft) + ", not " + M.name(t));
    }
    for (int g : top.calls)
      if (!bad && !M.fns[g].ok) { bad = true; M.issues.push_back({r.line, 0, 0, r.ta, r.tb, "the rule calls " + M.fns[g].name + ", which does not compile"}); }
    in_rule = false;
    r.slots = top.slots;
    r.ok = !bad;
    fn = nullptr;
  }
  void function(Fn& f) {
    fn = &f;
    bad = false;
    scope.clear();
    f.slots = 0;
    for (size_t i = 0; i < f.pnames.size(); i++) bind(f.pnames[i], f.ptypes[i]);
    const bool returns = block(f.body, true);
    if (!bad && !returns) { M.issues.push_back({f.line, 0, 0, f.ta, f.tb, "the body of " + f.name + " can end without a result: end it with return or a value"}); bad = true; }
    if (f.kernel && !bad) {
      int k = 0;
      for (size_t i = 0; i < f.ptypes.size(); i++) {
        const int w = M.width(f.ptypes[i]);
        if (w < 0) { M.issues.push_back({f.line, 0, 0, f.ta, f.tb, "a kernel's inputs are finite (bool, enums, and records and arrays of them): " + f.pnames[i] + " is " + M.name(f.ptypes[i])}); bad = true; break; }
        k += w;
      }
      const int m = M.width(f.ret);
      if (!bad && m < 0) { M.issues.push_back({f.line, 0, 0, f.ta, f.tb, "a kernel's result is finite (bool, enums, and records and arrays of them), not " + M.name(f.ret)}); bad = true; }
      if (!bad && k > 16) { M.issues.push_back({f.line, 0, 0, f.ta, f.tb, "a kernel reads at most 16 bits: " + f.name + "'s inputs take " + std::to_string(k)}); bad = true; }
      if (!bad && m > 31) { M.issues.push_back({f.line, 0, 0, f.ta, f.tb, "a kernel writes at most 31 bits: " + f.name + "'s result takes " + std::to_string(m)}); bad = true; }
    }
    f.ok = f.ok && !bad;
  }
};

// The module's declarations: enums and records first (any may name any other type), then the functions' headers, then their
// bodies, checked; last, no function may reach itself.
Module compile(const std::string& raw, const std::vector<Line>& lines) {
  Module M;
  struct Flat { Node n; size_t col; };
  std::vector<Flat> flat;
  for (auto& ln : lines) {
    size_t f = ln.a, col = 0;
    for (; f < ln.e && (raw[f] == ' ' || raw[f] == '\t'); f++) col += raw[f] == '\t' ? 4 - col % 4 : 1;
    Node n;
    n.no = ln.no;
    std::string err;
    size_t at = 0;
    if (!lex(raw, f, ln.e, n.t, err, at)) {  // kept, so the lines under it stay under it; reported once
      M.issues.push_back({ln.no, f, ln.e, at, at + 1, err});
      n.bad = true;
      n.t.clear();
      n.a = f; n.b = ln.e;
      flat.push_back({n, col});
      continue;
    }
    if (n.t.empty()) continue;
    for (auto& t : n.t) t.line = ln.no;
    n.a = f; n.b = n.t.back().b;
    flat.push_back({n, col});
  }
  // The lines after i deeper than col are i's children; siblings share one indent.
  std::vector<Node> top;
  std::function<void(size_t&, size_t, std::vector<Node>&)> build = [&](size_t& i, size_t col, std::vector<Node>& out) {
    size_t sib = 0;
    while (i < flat.size() && flat[i].col > col) {
      if (!sib) sib = flat[i].col;
      if (flat[i].col != sib) {
        const Node& n = flat[i].n;
        M.issues.push_back({n.no, n.a, n.b, n.a, n.b, "this line's indent matches no line above it"});
        i++;
        continue;
      }
      out.push_back(flat[i].n);
      i++;
      build(i, sib, out.back().kids);
    }
  };
  for (size_t i = 0; i < flat.size();) {
    if (flat[i].col != 0) {
      const Node& n = flat[i].n;
      M.issues.push_back({n.no, n.a, n.b, n.a, n.b, "an indented line belongs to the declaration above it"});
      i++;
      continue;
    }
    top.push_back(flat[i].n);
    i++;
    build(i, 0, top.back().kids);
  }
  Parser P{M, raw};
  for (auto& n : top) {
    if (n.bad) continue;
    if (n.t.empty() || n.t[0].k != 'w' || !decl_word(n.t[0].s)) {
      M.issues.push_back({n.no, n.a, n.b, n.t.empty() ? 0 : n.t[0].a, n.t.empty() ? 0 : n.t[0].b, "a declaration starts with enum, type, fn, kernel, rel, input rel, derive or override"});
      continue;
    }
    // override DECL: the declaration in place of src/reason.syn's of that name (the program's text left the library's out).
    if (n.t[0].s == "override") {
      const Tok o = n.t[0];
      n.t.erase(n.t.begin());
      const std::string k = n.t.empty() || n.t[0].k != 'w' ? "" : n.t[0].s;
      if (k != "enum" && k != "type" && k != "fn" && k != "kernel" && k != "rel") {
        M.issues.push_back({n.no, n.a, n.b, o.a, o.b, k == "derive" ? "a rule is not overridden: override rel NAME replaces the relation with its rules, and a derive adds a rule to it"
                                                     : k == "input" ? "an input relation is the knowledge's: the engine fills it, so it is not overridden"
                                                                    : "override replaces one of src/reason.syn's declarations: override enum, type, fn, kernel or rel NAME"});
        n.t.clear();
        continue;
      }
    }
    P.decl_names(n);
  }
  for (int pass = 0; pass < 3; pass++)
    for (auto& n : top) if (!n.t.empty() && n.t[0].k == 'w' && decl_word(n.t[0].s)) P.decl(n, pass);
  // Records' defaults are constants: checked with nothing in scope.
  Checker C{M};
  for (auto& r : M.recs)
    for (auto& f : r.fields) {
      if (f.def < 0) continue;
      C.bad = false;
      C.fn = nullptr;
      const int t = C.check(f.def, f.type);
      if (t && !M.fits(t, f.type)) C.issue(f.def, r.name + "." + f.name + " is " + M.name(f.type) + ", not " + M.name(t));
      const char op = M.ex[f.def].op;
      if (op != 'k' && !(op == '~' && M.ex[M.ex[f.def].a].op == 'k')) C.issue(f.def, "a default is a constant (a literal, inf, -inf or an enum's value)");
    }
  for (auto& f : M.fns) if (f.ok) C.function(f);
  // No recursion: a function on its own call path.
  std::vector<int> state(M.fns.size(), 0);  // 0 not seen, 1 on the path, 2 done
  std::vector<int> path;
  std::function<bool(int)> visit = [&](int f) -> bool {
    if (state[f] == 2) return false;
    if (state[f] == 1) {
      std::string p;
      for (size_t k = std::find(path.begin(), path.end(), f) - path.begin(); k < path.size(); k++) p += M.fns[path[k]].name + " -> ";
      M.issues.push_back({M.fns[f].line, 0, 0, M.fns[f].ta, M.fns[f].tb, "functions do not recurse, so each one returns: " + p + M.fns[f].name});
      M.fns[f].ok = false;
      return true;
    }
    state[f] = 1;
    path.push_back(f);
    for (int g : M.fns[f].calls) if (visit(g)) { state[f] = 2; path.pop_back(); return true; }
    path.pop_back();
    state[f] = 2;
    return false;
  };
  for (size_t f = 0; f < M.fns.size(); f++) visit((int)f);
  for (auto& f : M.fns) for (int g : f.calls) if (!M.fns[g].ok) f.ok = false;
  // Rules, once the functions they call are checked; then their strata: the relations' strongly connected parts by the rules (a
  // head on the relations of its body), those a stratum needs before it. A negation inside one has no single answer.
  for (auto& r : M.rules) C.rule(r);
  for (auto& r : M.rels) {  // components(R): R a graph's edges, of the components' type
    if (r.from_name.empty()) continue;
    const int g = M.find_rel(r.from_name);
    if (g < 0) { M.issues.push_back({r.line, 0, 0, r.fa, r.fb, "unknown relation " + r.from_name + ": components reads a declared relation of two fields"}); continue; }
    const Rel& G = M.rels[(size_t)g];
    if (G.types.size() != 2 || G.types[0] != G.types[1]) { M.issues.push_back({r.line, 0, 0, r.fa, r.fb, "components reads a graph's edges, a relation of two fields of one type: " + G.name + " has " + std::to_string(G.types.size()) + " field(s)" + (G.types.size() == 2 ? " of two types" : "")}); continue; }
    if (G.types[0] != r.types[0]) { M.issues.push_back({r.line, 0, 0, r.fa, r.fb, r.name + "'s fields are " + M.name(r.types[0]) + ", and " + G.name + "'s " + M.name(G.types[0]) + ": a component's members are its graph's nodes"}); continue; }
    r.from = g;
  }
  {
    const int n = (int)M.rels.size();
    std::vector<std::vector<int>> dep(n);
    for (auto& r : M.rules) if (r.ok) for (auto& k : r.body) if (k.k == 'a') dep[r.rel].push_back(k.lit.rel);
    for (int v = 0; v < n; v++) if (M.rels[(size_t)v].from >= 0) dep[v].push_back(M.rels[(size_t)v].from);
    std::vector<int> index(n, -1), low(n, 0), comp(n, -1), st;
    std::vector<char> on(n, 0);
    std::vector<std::vector<int>> comps;
    int next = 0;
    std::function<void(int)> scc = [&](int v) {
      index[v] = low[v] = next++;
      st.push_back(v);
      on[v] = 1;
      for (int w : dep[v]) {
        if (index[w] < 0) { scc(w); low[v] = std::min(low[v], low[w]); }
        else if (on[w]) low[v] = std::min(low[v], index[w]);
      }
      if (low[v] != index[v]) return;
      std::vector<int> c;
      int w;
      do { w = st.back(); st.pop_back(); on[w] = 0; comp[w] = (int)comps.size(); c.push_back(w); } while (w != v);
      std::sort(c.begin(), c.end());
      comps.push_back(c);
    };
    for (int v = 0; v < n; v++) if (index[v] < 0) scc(v);
    for (size_t ci = 0; ci < comps.size(); ci++) {  // in the order found: each after the parts it reaches
      Stratum s;
      s.rels = comps[ci];
      s.recursive = comps[ci].size() > 1;
      for (int v : comps[ci]) {
        Rel& R = M.rels[(size_t)v];
        if (R.from < 0) continue;
        if (comps[ci].size() > 1) {  // its graph depends on it: components needs the graph complete first
          M.issues.push_back({R.line, 0, 0, R.fa, R.fb, R.name + " is components(" + R.from_name + "), and " + R.from_name + " depends on " + R.name + ": components needs " + R.from_name + " complete before it"});
          R.from = -1;
        } else s.built = v;
      }
      for (size_t ri = 0; ri < M.rules.size(); ri++) {
        Rule& r = M.rules[ri];
        if (!r.ok || comp[r.rel] != (int)ci) continue;
        for (auto& k : r.body) {
          if (k.k != 'a' || comp[k.lit.rel] != (int)ci) continue;
          s.recursive = true;
          if (k.lit.neg && r.ok) {
            M.issues.push_back({k.lit.line, 0, 0, k.lit.ta, k.lit.tb, M.rels[r.rel].name + " depends on not " + M.rels[k.lit.rel].name + ", which depends on " + M.rels[r.rel].name +
                                                                     ": a negation inside a recursion has no single answer"});
            r.ok = false;
          }
        }
        if (r.ok) s.rules.push_back((int)ri);
      }
      if (!s.rules.empty() || s.built >= 0) M.strata.push_back(s);
    }
  }
  // Each problem spans its line (the code lines' bytes, without indent or comment).
  std::map<int, std::pair<size_t, size_t>> span;
  for (auto& ln : lines) {
    size_t f = ln.a;
    while (f < ln.e && isspace((unsigned char)raw[f])) f++;
    std::vector<Tok> t;
    std::string err;
    size_t at = 0;
    lex(raw, f, ln.e, t, err, at);
    span[ln.no] = {f, t.empty() ? ln.e : t.back().b};
  }
  for (auto& is : M.issues) if (!is.a && !is.b && span.count(is.line)) { is.a = span[is.line].first; is.b = span[is.line].second; }
  return M;
}

// ---------------------------------------------------------------- running it
struct Val { double d = 0; std::vector<Val> f; };  // bool, int, num, an enum's code: d; a record, tuple or array: f
bool decode(const Module& M, int t, uint32_t x, int& pos, Val& v);  // below
void encode(const Module& M, int t, const Val& v, int& pos, uint32_t& x);
// A kernel's decision made elsewhere (the reasoner's tables: qr::decide): its input bits in, its output bits out; false runs
// the kernel's body.
using KernelHook = std::function<bool(int fn, uint32_t in, uint32_t& out)>;
struct Run {
  const Module& M;
  std::string err;  // a problem met while running (an index out of range, a division by zero)
  const KernelHook* kernel = nullptr;
  Val call(int fi, std::vector<Val> args) {
    const Fn& f = M.fns[fi];
    if (kernel && f.kernel) {
      uint32_t x = 0, o = 0;
      int pos = 0;
      for (size_t i = 0; i < args.size(); i++) encode(M, f.ptypes[i], args[i], pos, x);
      Val v;
      int at = 0;
      if ((*kernel)(fi, x, o) && decode(M, f.ret, o, at, v)) return v;
    }
    std::vector<Val> slots(std::max<int>(f.slots, (int)args.size()));
    for (size_t i = 0; i < args.size(); i++) slots[i] = std::move(args[i]);
    Val out;
    exec(f.body, slots, out);
    return out;
  }
  bool exec(const std::vector<int>& b, std::vector<Val>& sl, Val& out) {
    for (int si : b) {
      const Stmt& s = M.st[si];
      if (s.k == 'l') sl[s.slot] = eval(s.e, sl);
      else if (s.k == 'r' || s.k == 'x') { out = eval(s.e, sl); return true; }
      else if (s.k == 'i') {
        if (eval(s.e, sl).d != 0) { if (exec(s.then_, sl, out)) return true; }
        else if (exec(s.else_, sl, out)) return true;
      }
      if (!err.empty()) return true;
    }
    return false;
  }
  Val eval(int e, std::vector<Val>& sl) {
    const Expr& x = M.ex[e];
    Val v;
    switch (x.op) {
      case 'k': v.d = x.d; break;
      case 'v': v = sl[(size_t)x.d]; break;
      case '!': v.d = eval(x.a, sl).d == 0; break;
      case '~': v.d = -eval(x.a, sl).d; break;
      case '&': v.d = eval(x.a, sl).d != 0 && eval(x.b, sl).d != 0; break;
      case '|': v.d = eval(x.a, sl).d != 0 || eval(x.b, sl).d != 0; break;
      case 'B': {
        const double a = eval(x.a, sl).d, b = eval(x.b, sl).d;
        const std::string& o = x.s;
        const char o0 = o[0], o1 = o.size() > 1 ? o[1] : 0;  // the operator by its characters: no string compares per value
        if (o0 == '=') v.d = a == b;
        else if (o0 == '!') v.d = a != b;
        else if (o0 == '<') v.d = o1 ? a <= b : a < b;
        else if (o0 == '>') v.d = o1 ? a >= b : a > b;
        else if (o0 == '+') v.d = a + b;
        else if (o0 == '-') v.d = a - b;
        else if (o0 == '*') v.d = a * b;
        else if (o0 == '/' || o0 == '%') {
          const bool ints = M.types[x.ty].k == INT;
          if (ints && b == 0) { if (err.empty()) err = "division by zero (line " + std::to_string(x.line) + ")"; break; }
          v.d = o == "/" ? (ints ? std::trunc(a / b) : a / b) : std::fmod(a, b);
        }
        break;
      }
      case 'C': {
        std::vector<Val> a;
        for (int y : x.xs) a.push_back(eval(y, sl));
        v = call((int)x.d, std::move(a));
        break;
      }
      case '.': { Val r = eval(x.a, sl); v = std::move(r.f[(size_t)x.d]); break; }
      case '[': {
        Val a = eval(x.a, sl);
        const double i = eval(x.b, sl).d;
        if (i < 0 || i >= (double)a.f.size()) { if (err.empty()) err = "index " + std::to_string((long)i) + " out of range (line " + std::to_string(x.line) + ")"; break; }
        v = std::move(a.f[(size_t)i]);
        break;
      }
      case 'T': case 'A': case 'R': for (int y : x.xs) v.f.push_back(eval(y, sl)); break;
      case '?': v = eval(eval(x.a, sl).d != 0 ? x.b : x.c, sl); break;
      case 'Q': {
        Val a = eval(x.a, sl);
        double n = 0;
        const bool any = x.s == "any", all = x.s == "all";
        v.d = all;
        for (auto& el : a.f) {
          sl[(size_t)x.d] = el;
          const bool c = eval(x.b, sl).d != 0;
          if (any && c) { v.d = 1; break; }
          if (all && !c) { v.d = 0; break; }
          n += c;
        }
        if (x.s == "count") v.d = n;
        break;
      }
      case 'M': {
        const double s = eval(x.a, sl).d;
        for (size_t i = 0; i < x.xs.size(); i++)
          if (x.wild[i] || std::find(x.pats[i].begin(), x.pats[i].end(), s) != x.pats[i].end()) { v = eval(x.xs[i], sl); break; }
        break;
      }
    }
    return v;
  }
};

// A finite value from bits (an enum's spare code reads as its else value; without one, the pattern is outside the domain) and
// back.
bool decode(const Module& M, int t, uint32_t x, int& pos, Val& v) {
  const Type& y = M.types[t];
  const int w = M.width(t);
  if (y.k == BOOL || y.k == ENUM) {
    uint32_t c = (x >> pos) & ((1u << w) - 1);
    pos += w;
    if (y.k == ENUM && c >= M.enums[y.ref].vals.size()) {
      if (M.enums[y.ref].other < 0) return false;
      c = (uint32_t)M.enums[y.ref].other;
    }
    v.d = c;
    return true;
  }
  const size_t n = y.k == ARR ? (size_t)y.n : M.recs[y.ref].fields.size();
  v.f.resize(n);
  bool ok = true;
  for (size_t i = 0; i < n; i++) ok &= decode(M, y.k == ARR ? y.ref : M.recs[y.ref].fields[i].type, x, pos, v.f[i]);
  return ok;
}
void encode(const Module& M, int t, const Val& v, int& pos, uint32_t& x) {
  const Type& y = M.types[t];
  if (y.k == BOOL || y.k == ENUM) { x |= (uint32_t)v.d << pos; pos += M.width(t); return; }
  const size_t n = y.k == ARR ? (size_t)y.n : M.recs[y.ref].fields.size();
  for (size_t i = 0; i < n && i < v.f.size(); i++) encode(M, y.k == ARR ? y.ref : M.recs[y.ref].fields[i].type, v.f[i], pos, x);
}
int inputs(const Module& M, const Fn& f) { int k = 0; for (int t : f.ptypes) k += M.width(t); return k; }
// A kernel's truth table: its output bits for every input pattern (0 outside its domain). False (err) on a problem while running.
bool table(const Module& M, int fi, std::vector<uint32_t>& out, std::string& err, size_t* outside = nullptr) {
  const Fn& f = M.fns[fi];
  if (!f.kernel || !f.ok) { err = f.name + " is not a kernel that compiles"; return false; }
  const int k = inputs(M, f);
  out.assign((size_t)1 << k, 0);
  Run R{M, ""};
  size_t n_out = 0;
  for (uint32_t x = 0; x < out.size(); x++) {
    std::vector<Val> args(f.ptypes.size());
    int pos = 0;
    bool in = true;
    for (size_t i = 0; i < f.ptypes.size(); i++) in &= decode(M, f.ptypes[i], x, pos, args[i]);
    if (!in) { n_out++; continue; }
    const Val v = R.call(fi, std::move(args));
    if (!R.err.empty()) { err = f.name + ", input " + std::to_string(x) + ": " + R.err; return false; }
    int p = 0;
    uint32_t o = 0;
    encode(M, f.ret, v, p, o);
    out[x] = o;
  }
  if (outside) *outside = n_out;
  return true;
}
// A kernel's fields, flattened: each input and output with its bits (records and arrays as a.b and a[i]).
struct Bits { std::string name; int bits; std::string type; };
void flatten(const Module& M, int t, const std::string& name, std::vector<Bits>& out) {
  const Type& y = M.types[t];
  if (y.k == BOOL || y.k == ENUM) { out.push_back({name, M.width(t), M.name(t)}); return; }
  if (y.k == ARR) { for (int i = 0; i < y.n; i++) flatten(M, y.ref, name + "[" + std::to_string(i) + "]", out); return; }
  const Rec& r = M.recs[y.ref];
  for (auto& f : r.fields) flatten(M, f.type, name.empty() ? f.name : name + "." + f.name, out);
}

std::string json_str(const std::string& s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
    else if (c == '\n') o += "\\n";
    else if (c == '\t') o += "\\t";
    else if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
    else o += (char)c;
  }
  return o + "\"";
}
// A value as JSON: bools, numbers (inf as the string "inf"), a string, an enum's value by name, a record's fields by name, a
// tuple or an array as a list. pool: the strings a str value indexes (default: the module's own).
std::string to_json(const Module& M, int t, const Val& v, const std::vector<std::string>* pool = nullptr) {
  const Type& y = M.types[t];
  switch (y.k) {
    case BOOL: return v.d != 0 ? "true" : "false";
    case STR: { const auto& P = pool ? *pool : M.strs; return v.d >= 0 && v.d < (double)P.size() ? json_str(P[(size_t)v.d]) : "null"; }
    case INT: case NUM: {
      if (std::isinf(v.d)) return v.d > 0 ? "\"inf\"" : "\"-inf\"";
      if (std::isnan(v.d)) return "null";
      char b[32];
      snprintf(b, sizeof b, "%.15g", v.d);
      return b;
    }
    case ENUM: return v.d < M.enums[y.ref].vals.size() ? "\"" + M.enums[y.ref].vals[(size_t)v.d] + "\"" : "null";
    case ARR: {
      std::string o = "[";
      for (size_t i = 0; i < v.f.size(); i++) o += (i ? "," : "") + to_json(M, y.ref, v.f[i], pool);
      return o + "]";
    }
    case REC: {
      const Rec& r = M.recs[y.ref];
      const bool list = r.name.empty() && !r.fields.empty() && isdigit((unsigned char)r.fields[0].name[0]);
      std::string o = list ? "[" : "{";
      for (size_t i = 0; i < r.fields.size() && i < v.f.size(); i++) o += (i ? "," : "") + (list ? "" : "\"" + r.fields[i].name + "\":") + to_json(M, r.fields[i].type, v.f[i], pool);
      return o + (list ? "]" : "}");
    }
    default: return "null";
  }
}
// One expression run in the module's scope (its functions, enums and records): its value as JSON and its type. False (err) on
// a problem, the expression's own or a function's it calls.
bool run_expr(const Module& base, const std::string& text, std::string& json, std::string& type, std::string& err) {
  Module M = base;
  M.issues.clear();
  Node n;
  n.no = 1;
  size_t at = 0;
  if (!lex(text, 0, text.size(), n.t, err, at)) return false;
  if (n.t.empty()) { err = "expected an expression"; return false; }
  n.a = n.t.front().a;
  n.b = n.t.back().b;
  Parser P{M, text};
  Parser::Cur c{&n.t, 0, &n};
  const int e = P.line_expr(c, n);
  if (e < 0) { err = M.issues.empty() ? "expected an expression" : M.issues[0].msg; return false; }
  Fn top;
  top.name = "the expression";
  Checker C{M};
  C.fn = &top;
  const int t = C.check(e, 0);
  if (!M.issues.empty() || !t) { err = M.issues.empty() ? "the expression has no type" : M.issues[0].msg; return false; }
  for (int g : top.calls) if (!M.fns[g].ok) { err = M.fns[g].name + " does not compile"; return false; }
  Run R{M, ""};
  std::vector<Val> sl(std::max(1, top.slots));
  const Val v = R.eval(e, sl);
  if (!R.err.empty()) { err = R.err; return false; }
  json = to_json(M, t, v);
  type = M.name(t);
  return true;
}
// A finite value from a pattern's bits, as JSON (for a table's rows).
std::string bits_json(const Module& M, int t, uint32_t x, int& pos) {
  Val v;
  int p = pos;
  decode(M, t, x, p, v);
  pos = p;
  return to_json(M, t, v);
}

// ---------------------------------------------------------------- running the rules (step 9)
// A relation is a set of tuples of scalars (a str by its index in the pool). The engine fills the input relations; the strata
// run in order, each to its fixed point, semi-naively: after a first pass on everything, a recursive rule runs again only on
// the tuples the last round added (one relation of its body at a time).
struct VHash {
  size_t operator()(const std::vector<double>& v) const {
    uint64_t h = 1469598103934665603ULL;
    for (double d : v) { uint64_t x; memcpy(&x, &d, 8); h = (h ^ x) * 1099511628211ULL; h ^= h >> 29; }
    return (size_t)h;
  }
};
using Rows = std::vector<std::vector<double>>;
// A run of row places: what a column's index gives for one value.
struct Span {
  const uint32_t *b = nullptr, *e = nullptr;
  size_t size() const { return (size_t)(e - b); }
  bool empty() const { return b == e; }
  const uint32_t* begin() const { return b; }
  const uint32_t* end() const { return e; }
};
// A column's rows by value: an open-addressed table of the values, each with the span of its rows' places in at. Built in two
// passes over the rows, with no allocation per value; built again when its relation has grown since (rows: the rows it holds).
struct Index {
  std::vector<double> key;
  std::vector<uint32_t> start, n, at;  // per slot: where its places start in at, and how many (0: an empty slot)
  size_t rows = (size_t)-1, mask = 0;
  static uint64_t hash(double v) {
    if (v == 0) v = 0;  // -0 and 0 are one value
    uint64_t x;
    memcpy(&x, &v, 8);
    x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33;
    return x;
  }
  size_t slot(double v) const {
    size_t i = (size_t)hash(v) & mask;
    while (n[i] && key[i] != v) i = (i + 1) & mask;
    return i;
  }
  void build(const Rows& R, size_t c) {
    size_t cap = 16;
    while (cap < 2 * R.size()) cap <<= 1;
    mask = cap - 1;
    key.assign(cap, 0); start.assign(cap, 0); n.assign(cap, 0); at.resize(R.size());
    for (auto& row : R) { const size_t i = slot(row[c]); key[i] = row[c]; n[i]++; }
    uint32_t sum = 0;
    for (size_t i = 0; i < cap; i++) { start[i] = sum; sum += n[i]; }
    std::vector<uint32_t> fill(start);
    for (uint32_t k = 0; k < R.size(); k++) at[fill[slot(R[k][c])]++] = k;
    rows = R.size();
  }
  Span find(double v) const {
    const size_t i = slot(v);
    if (!n[i]) return {};
    return {at.data() + start[i], at.data() + start[i] + n[i]};
  }
};
struct Db {
  const Module& M;
  std::vector<std::string> pool;  // the program's own strings first, so a literal's index is the same here
  std::unordered_map<std::string, uint32_t> pid;
  // A row's key in its relation's set: its place among the rows (p null), or a row not kept (p): the set holds no copies.
  struct RowKey { uint32_t i; const std::vector<double>* p; };
  struct RowHash { const Rows* rows; size_t operator()(const RowKey& k) const { return VHash()(k.p ? *k.p : (*rows)[k.i]); } };
  struct RowEq {
    const Rows* rows;
    bool operator()(const RowKey& a, const RowKey& b) const { return (a.p ? *a.p : (*rows)[a.i]) == (b.p ? *b.p : (*rows)[b.i]); }
  };
  struct Table {  // made in place, once per relation, and never moved: its set reads its rows
    Rows rows;
    std::unordered_set<RowKey, RowHash, RowEq> set{0, RowHash{&rows}, RowEq{&rows}};  // a derived relation's rows, by value
    std::vector<Index> idx;  // per column, built on first use
    Table() = default;
    Table(const Table&) = delete;
    Table& operator=(const Table&) = delete;
  };
  std::vector<Table> t;
  size_t rounds = 0, derived = 0, limit = 5000000;
  std::string err;
  const KernelHook* kernel = nullptr;  // where the kernels the rules call decide (null: their bodies)
  std::vector<std::vector<double>> wbuf;  // join's scratch, per body clause: the values a relation's fields must have
  std::vector<std::vector<char>> kbuf;    // and which fields those are
  bool direct = false;                    // a rule outside a recursion: its rows go straight into its relation, which its body never reads
  explicit Db(const Module& m) : M(m), pool(m.strs), t(m.rels.size()) {
    for (size_t i = 0; i < pool.size(); i++) pid[pool[i]] = (uint32_t)i;
    for (size_t r = 0; r < t.size(); r++) t[r].idx.resize(M.rels[r].types.size());
  }
  double str(const std::string& s) {
    auto it = pid.find(s);
    if (it != pid.end()) return it->second;
    pool.push_back(s);
    pid[s] = (uint32_t)pool.size() - 1;
    return (double)(pool.size() - 1);
  }
  // A derived row, kept unless the relation holds it already.
  bool insert(int r, std::vector<double> row) {
    Table& T = t[(size_t)r];
    T.rows.push_back(std::move(row));
    const uint32_t k = (uint32_t)T.rows.size() - 1;
    if (!T.set.insert({k, nullptr}).second) { T.rows.pop_back(); return false; }
    return true;
  }
  bool has(int r, const std::vector<double>& row) const { return t[(size_t)r].set.count({0, &row}) != 0; }
  // A row the caller knows is not in the relation yet (an input's, unique by its place): kept without the set's check. Only a
  // derived relation's rows need the set (insert), since only rules add to it.
  void add(int r, std::vector<double> row) { t[(size_t)r].rows.push_back(std::move(row)); }
  // The fields of relation r a rule reads (an argument other than _ at it): a field none reads may be left out of its rows.
  std::vector<char> read(int r) const {
    std::vector<char> on(M.rels[(size_t)r].fields.size(), 0);
    for (auto& rule : M.rules)
      for (auto& k : rule.body)
        if (k.k == 'a' && k.lit.rel == r)
          for (size_t c = 0; c < k.lit.args.size() && c < on.size(); c++) on[c] |= k.lit.args[c].k != 'w';
    return on;
  }
  // Keeps only the rows of the relations named (and the pool), as a reader of their tuples needs: no sets, no indexes.
  void keep_only(const std::vector<int>& rels) {
    for (size_t r = 0; r < t.size(); r++) {
      Table& T = t[r];
      if (std::find(rels.begin(), rels.end(), (int)r) == rels.end()) Rows().swap(T.rows);
      decltype(T.set)(0, RowHash{&T.rows}, RowEq{&T.rows}).swap(T.set);
      for (auto& x : T.idx) x = Index();
    }
  }
  // The places of relation r's rows whose column c is v. An index is built when first asked, and again once the relation has
  // grown: never in a running join, since no relation a join reads grows under it (see join).
  Span lookup(int r, size_t c, double v) {
    Table& T = t[(size_t)r];
    Index& x = T.idx[c];
    if (x.rows != T.rows.size()) x.build(T.rows, c);
    return x.find(v);
  }
  // One rule from body clause ci on: each complete binding gives the head's tuple. In a recursion it is kept in out (inserted
  // when the rule is done, so no table grows under a running join); outside one (direct), inserted at once. dclause: the clause
  // read from delta (the places of the rows the last round added to its relation), not its whole relation (-1: none).
  void join(const Rule& r, size_t ci, std::vector<Val>& env, int dclause, const std::vector<uint32_t>* delta, Run& R, std::unordered_set<std::vector<double>, VHash>& out) {
    if (!err.empty()) return;
    if (ci == r.body.size()) {
      std::vector<double> row;
      row.reserve(r.head.size());
      for (int e : r.head) row.push_back(R.eval(e, env).d);
      if (!R.err.empty()) { err = R.err; return; }
      if (direct) { if (insert(r.rel, std::move(row))) derived++; }
      else if (!has(r.rel, row)) out.insert(std::move(row));
      if (out.size() + derived > limit) err = "more than " + std::to_string(limit) + " tuples: the rules derive too much";
      return;
    }
    const Clause& k = r.body[ci];
    if (k.k == 'c') {
      const bool ok = R.eval(k.e, env).d != 0;
      if (!R.err.empty()) { err = R.err; return; }
      if (ok) join(r, ci + 1, env, dclause, delta, R, out);
      return;
    }
    if (k.k == 'l') { env[k.slot] = R.eval(k.e, env); join(r, ci + 1, env, dclause, delta, R, out); return; }
    const Lit& a = k.lit;
    const size_t n = a.args.size();
    std::vector<double>& want = wbuf[ci];  // each clause its own (a join goes one clause deeper at a time)
    std::vector<char>& known = kbuf[ci];
    want.assign(n, 0);
    known.assign(n, 0);
    for (size_t c = 0; c < n; c++) {
      const Arg& g = a.args[c];
      if (g.k == 'm' && !g.here) want[c] = env[g.slot].d;
      else if (g.k == 'e') want[c] = R.eval(g.e, env).d;
      else continue;
      known[c] = 1;
    }
    if (!R.err.empty()) { err = R.err; return; }
    auto fits = [&](const std::vector<double>& row) {
      for (size_t c = 0; c < n; c++) {
        const Arg& g = a.args[c];
        if (known[c]) { if (row[c] != want[c]) return false; }
        else if (g.k == 'b') env[g.slot].d = row[c];
        else if (g.k == 'm' && row[c] != env[g.slot].d) return false;  // bound earlier in this relation
      }
      return true;
    };
    if ((int)ci == dclause && !a.neg) {
      const Rows& rows = t[(size_t)a.rel].rows;  // no table grows in a recursion's join
      for (uint32_t i : *delta) if (fits(rows[i])) join(r, ci + 1, env, dclause, delta, R, out);
      return;
    }
    Span cand;  // the smallest index bucket of a known column
    bool any = false;
    for (size_t c = 0; c < n && (!any || !cand.empty()); c++) {
      if (!known[c]) continue;
      const Span b = lookup(a.rel, c, want[c]);
      if (!any || b.size() < cand.size()) cand = b;
      any = true;
    }
    const Rows& rows = t[a.rel].rows;
    if (a.neg) {
      bool found = false;
      if (any) { for (uint32_t i : cand) if (fits(rows[i])) { found = true; break; } }
      else for (auto& row : rows) if (fits(row)) { found = true; break; }
      if (!found) join(r, ci + 1, env, dclause, delta, R, out);
      return;
    }
    if (any) { for (uint32_t i : cand) if (fits(rows[i])) join(r, ci + 1, env, dclause, delta, R, out); }
    else for (size_t i = 0; i < rows.size(); i++) if (fits(rows[i])) join(r, ci + 1, env, dclause, delta, R, out);
  }
  // A components relation's tuples (member, component): its graph's strongly connected parts that hold a cycle (two members or
  // more, or one with an edge to itself), each named by its least member (a str by its text). Tarjan's algorithm, without
  // recursion: linear in the graph's edges.
  void components(int r) {
    const Rel& R = M.rels[(size_t)r];
    const Rows& E = t[(size_t)R.from].rows;
    std::unordered_map<double, int> id;
    id.reserve(2 * E.size());
    std::vector<double> val;
    auto node = [&](double v) {
      auto it = id.emplace(v, (int)val.size());
      if (it.second) val.push_back(v);
      return it.first->second;
    };
    std::vector<std::pair<int, int>> ends;  // each edge's ends, in its rows' order
    ends.reserve(E.size());
    for (auto& e : E) { const int a = node(e[0]); ends.push_back({a, node(e[1])}); }
    std::vector<uint32_t> off(val.size() + 1, 0), to(ends.size());  // the edges from each node, in order (flat)
    for (auto& e : ends) off[(size_t)e.first + 1]++;
    for (size_t i = 0; i < val.size(); i++) off[i + 1] += off[i];
    {
      std::vector<uint32_t> fill(off.begin(), off.end() - 1);
      for (auto& e : ends) to[fill[(size_t)e.first]++] = (uint32_t)e.second;
    }
    const bool text = M.types[(size_t)R.types[0]].k == STR;
    auto less = [&](double a, double b) { return text ? pool[(size_t)a] < pool[(size_t)b] : a < b; };
    const int n = (int)val.size();
    std::vector<int> index((size_t)n, -1), low((size_t)n, 0), st;
    std::vector<char> on((size_t)n, 0);
    int next = 0;
    for (int s0 = 0; s0 < n; s0++) {
      if (index[(size_t)s0] >= 0) continue;
      std::vector<std::pair<int, size_t>> call{{s0, 0}};
      index[(size_t)s0] = low[(size_t)s0] = next++; st.push_back(s0); on[(size_t)s0] = 1;
      while (!call.empty()) {
        const int v = call.back().first;
        size_t& i = call.back().second;
        if (i < off[(size_t)v + 1] - off[(size_t)v]) {
          const int w = (int)to[off[(size_t)v] + i++];
          if (index[(size_t)w] < 0) { index[(size_t)w] = low[(size_t)w] = next++; st.push_back(w); on[(size_t)w] = 1; call.push_back({w, 0}); }
          else if (on[(size_t)w]) low[(size_t)v] = std::min(low[(size_t)v], index[(size_t)w]);
          continue;
        }
        if (low[(size_t)v] == index[(size_t)v]) {
          std::vector<double> comp;
          int w;
          do { w = st.back(); st.pop_back(); on[(size_t)w] = 0; comp.push_back(val[(size_t)w]); } while (w != v);
          const uint32_t *a = to.data() + off[(size_t)v], *z = to.data() + off[(size_t)v + 1];
          if (comp.size() > 1 || std::find(a, z, (uint32_t)v) != z) {
            std::sort(comp.begin(), comp.end(), less);
            for (double m : comp) insert(r, {m, comp[0]});
          }
        }
        call.pop_back();
        if (!call.empty()) low[(size_t)call.back().first] = std::min(low[(size_t)call.back().first], low[(size_t)v]);
      }
    }
    derived += t[(size_t)r].rows.size();
  }
  // The relations the given ones are derived from, them included (all: every relation).
  std::vector<char> needed(const std::vector<int>& want) const {
    std::vector<char> need(M.rels.size(), want.empty());
    std::vector<int> todo;
    for (int r : want) if (r >= 0 && !need[(size_t)r]) { need[(size_t)r] = 1; todo.push_back(r); }
    while (!todo.empty()) {
      const int h = todo.back();
      todo.pop_back();
      for (auto& r : M.rules)
        if (r.rel == h)
          for (auto& k : r.body) if (k.k == 'a' && !need[(size_t)k.lit.rel]) { need[(size_t)k.lit.rel] = 1; todo.push_back(k.lit.rel); }
      const int g = M.rels[(size_t)h].from;
      if (g >= 0 && !need[(size_t)g]) { need[(size_t)g] = 1; todo.push_back(g); }
    }
    return need;
  }
  // The strata in order, each to its fixed point: those the wanted relations need (want empty: all). False (err) on a problem.
  bool run(const std::vector<int>& want = {}) {
    if (!M.ok()) { err = "the program has problems: " + M.issues[0].msg; return false; }
    const std::vector<char> need = needed(want);
    Run R{M, "", kernel};
    for (auto& st : M.strata) {
      bool any = false;
      for (int r : st.rels) any |= need[(size_t)r] != 0;
      if (!any) continue;
      if (st.built >= 0) { components(st.built); rounds++; continue; }
      std::set<int> in(st.rels.begin(), st.rels.end());
      std::map<int, std::vector<uint32_t>> delta;  // per relation, the places of the rows the last round added
      auto fire = [&](const Rule& r, int dclause, const std::vector<uint32_t>* d, std::map<int, std::vector<uint32_t>>& added) {
        std::unordered_set<std::vector<double>, VHash> out;
        std::vector<Val> env(std::max(1, r.slots));
        if (wbuf.size() < r.body.size()) { wbuf.resize(r.body.size()); kbuf.resize(r.body.size()); }
        direct = !st.recursive;
        join(r, 0, env, dclause, d, R, out);
        direct = false;
        std::vector<std::vector<double>> sorted;
        sorted.reserve(out.size());
        while (!out.empty()) sorted.push_back(std::move(out.extract(out.begin()).value()));
        std::sort(sorted.begin(), sorted.end());  // the same order on every run
        for (auto& row : sorted)
          if (insert(r.rel, std::move(row))) { derived++; added[r.rel].push_back((uint32_t)t[(size_t)r.rel].rows.size() - 1); }  // the next round reads these
      };
      for (int ri : st.rules) fire(M.rules[ri], -1, nullptr, delta);
      rounds++;
      while (st.recursive && !delta.empty() && err.empty()) {
        std::map<int, std::vector<uint32_t>> next;
        for (int ri : st.rules) {
          const Rule& r = M.rules[ri];
          for (size_t j = 0; j < r.body.size(); j++) {
            const Clause& k = r.body[j];
            if (k.k != 'a' || k.lit.neg || !in.count(k.lit.rel)) continue;
            auto d = delta.find(k.lit.rel);
            if (d != delta.end() && !d->second.empty()) fire(r, (int)j, &d->second, next);
          }
        }
        delta = std::move(next);
        rounds++;
      }
      if (!err.empty()) return false;
    }
    return true;
  }
  // A relation's tuples as JSON objects by field, sorted.
  std::vector<std::string> rows_json(int r) const {
    std::vector<std::string> o;
    const Rel& R = M.rels[r];
    for (auto& row : t[r].rows) {
      std::string s = "{";
      for (size_t c = 0; c < row.size(); c++) { Val v; v.d = row[c]; s += (c ? ",\"" : "\"") + R.fields[c] + "\":" + to_json(M, R.types[c], v, &pool); }
      o.push_back(s + "}");
    }
    std::sort(o.begin(), o.end());
    return o;
  }
};

}  // namespace code
