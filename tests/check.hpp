// A small test harness for the C++ suites: TEST blocks, checks that report and go on, and JSON helpers over the engine's own
// reader (J, Parser in src/reason.cpp). Expected values are written as JavaScript-style literals (unquoted keys, single quotes,
// undefined) and compared structurally, the way assert.deepEqual compares parsed JSON. Include it after the engine source.
// The same suites build natively (g++) and to WebAssembly (emcc), where tests/driver runs them in Chromium.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <dirent.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>

namespace check {

// ---- registry and outcome ----
struct Test { const char* name; void (*fn)(); };
inline std::vector<Test>& tests() { static std::vector<Test> v; return v; }
struct Reg { Reg(const char* n, void (*f)()) { tests().push_back({n, f}); } };
inline int& failures() { static int n = 0; return n; }
inline std::string& current() { static std::string s; return s; }

inline void fail(int line, const std::string& what) {
  if (failures()++ < 200) printf("not ok %s\n  line %d: %s\n", current().c_str(), line, what.c_str());
  fflush(stdout);
}

#define CHECK_CAT2(a, b) a##b
#define CHECK_CAT(a, b) CHECK_CAT2(a, b)
#define TEST_AT(id, name) static void id(); static check::Reg CHECK_CAT(id, _reg)(name, id); static void id()
#define TEST(name) TEST_AT(CHECK_CAT(test_, __COUNTER__), name)

// ---- JSON as JSON.stringify writes it (the engine's writer, src/golden.cpp) ----
inline std::string num(double x) { return jnum(x); }
inline std::string quote(const std::string& s) { return jquote(s); }
inline std::string js(const J& j) { return jstr(j); }

// ---- reading ----
inline J parse(const std::string& s) { Parser p(s); J j = p.all(); if (!p.ok) printf("  (output is not well-formed JSON: %.200s)\n", s.c_str()); return j; }

// A JavaScript-style literal (unquoted keys, single quotes, undefined): the engine's reader, src/golden.cpp.
inline J L(const std::string& s) { return jlit(s); }

// Member or element by a dotted path ("claims.0.provenance.line"); a missing step is null.
inline const J& at(const J& j, const std::string& path) {
  static const J none;
  const J* p = &j;
  size_t a = 0;
  while (a <= path.size() && !path.empty()) {
    size_t b = path.find('.', a);
    if (b == std::string::npos) b = path.size();
    std::string k = path.substr(a, b - a);
    if (p->t == 'a') { size_t n = (size_t)atol(k.c_str()); if (k.empty() || !isdigit((unsigned char)k[0]) || n >= p->a.size()) return none; p = &p->a[n]; }
    else if (p->t == 'o') { const J* q = nullptr; for (auto& m : p->o) if (m.first == k) q = &m.second; if (!q) return none; p = q; }
    else return none;
    a = b + 1;
  }
  return *p;
}
inline const std::string& S(const J& j, const std::string& path = "") { return at(j, path).s; }
inline double D(const J& j, const std::string& path = "") { return at(j, path).d; }
inline bool has(const J& j, const std::string& path) { const J& v = at(j, path); return v.t != 'n'; }

// ---- building ----
inline J str(const std::string& s) { J j; j.t = 's'; j.s = s; return j; }
inline J number(double d) { J j; j.t = 'd'; j.d = d; return j; }
inline J boolean(bool b) { J j; j.t = 'b'; j.d = b; return j; }
inline J arr(std::vector<J> v = {}) { J j; j.t = 'a'; j.a = std::move(v); return j; }
inline J jstrs(const std::vector<std::string>& v) { J j; j.t = 'a'; for (auto& s : v) j.a.push_back(str(s)); return j; }
inline J obj(std::vector<std::pair<std::string, J>> v) { J j; j.t = 'o'; j.o = std::move(v); return j; }
inline J cat(std::initializer_list<const J*> parts) { J j; j.t = 'a'; for (auto p : parts) for (auto& x : p->a) j.a.push_back(x); return j; }
template <class F> J map(const J& a, F f) { J j; j.t = 'a'; for (auto& x : a.a) j.a.push_back(f(x)); return j; }
template <class F> J filter(const J& a, F f) { J j; j.t = 'a'; for (auto& x : a.a) if (f(x)) j.a.push_back(x); return j; }
template <class F> const J& find(const J& a, F f) { static const J none; for (auto& x : a.a) if (f(x)) return x; return none; }
template <class F> bool some(const J& a, F f) { for (auto& x : a.a) if (f(x)) return true; return false; }
template <class F> bool every(const J& a, F f) { for (auto& x : a.a) if (!f(x)) return false; return true; }
// A string array's elements, or the names of an object's members.
inline std::vector<std::string> list(const J& j) { std::vector<std::string> v; for (auto& x : j.a) v.push_back(x.s); for (auto& m : j.o) v.push_back(m.first); return v; }
inline bool includes(const J& a, const std::string& s) { for (auto& x : a.a) if (x.t == 's' && x.s == s) return true; return false; }
inline bool starts(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }
inline bool contains(const std::string& s, const std::string& p) { return s.find(p) != std::string::npos; }
inline std::string join(const std::vector<std::string>& v, const std::string& sep) { std::string o; for (size_t i = 0; i < v.size(); i++) o += (i ? sep : "") + v[i]; return o; }

// assert.deepEqual on parsed JSON: arrays in order, objects by member whatever the order, null and a missing member alike.
inline bool same(const J& a, const J& b) {
  if (a.t != b.t) return false;
  switch (a.t) {
    case 's': return a.s == b.s;
    case 'd': case 'b': return a.d == b.d;
    case 'a': if (a.a.size() != b.a.size()) return false; for (size_t i = 0; i < a.a.size(); i++) if (!same(a.a[i], b.a[i])) return false; return true;
    case 'o': {
      size_t na = 0, nb = 0;
      static const J none;
      auto member = [](const J& j, const std::string& k) -> const J& { for (auto& m : j.o) if (m.first == k) return m.second; return none; };
      for (auto& m : a.o) if (m.second.t != 'n') { na++; if (!same(m.second, member(b, m.first))) return false; }
      for (auto& m : b.o) if (m.second.t != 'n') nb++;
      return na == nb;
    }
  }
  return true;
}
inline std::string brief(const std::string& s) { return s.size() > 600 ? s.substr(0, 600) + "..." : s; }
inline void eq(const J& got, const J& want, const char* expr, int line, const std::string& note = "") {
  if (!same(got, want)) fail(line, std::string(expr) + (note.empty() ? "" : " [" + note + "]") + "\n    got:  " + brief(js(got)) + "\n    want: " + brief(js(want)));
}
inline void eqs(const std::string& got, const std::string& want, const char* expr, int line, const std::string& note = "") {
  if (got != want) fail(line, std::string(expr) + (note.empty() ? "" : " [" + note + "]") + "\n    got:  " + brief(quote(got)) + "\n    want: " + brief(quote(want)));
}
inline void eqn(double got, double want, const char* expr, int line, const std::string& note = "") {
  if (got != want) fail(line, std::string(expr) + (note.empty() ? "" : " [" + note + "]") + "\n    got:  " + num(got) + "\n    want: " + num(want));
}
inline void ok(bool c, const char* expr, int line, const std::string& note = "") { if (!c) fail(line, std::string(expr) + (note.empty() ? "" : " [" + note + "]")); }

// ---- SHA-256 (fingerprints of pinned output) ----
inline std::string sha256(const std::string& msg) {
  static const uint32_t K[64] = {0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
    0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,
    0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,
    0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
  uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
  std::string m = msg; uint64_t bits = (uint64_t)msg.size() * 8;
  m += (char)0x80; while (m.size() % 64 != 56) m += (char)0;
  for (int i = 7; i >= 0; i--) m += (char)(bits >> (i * 8));
  auto r = [](uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
  for (size_t c = 0; c < m.size(); c += 64) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)(unsigned char)m[c + 4 * i] << 24 | (uint32_t)(unsigned char)m[c + 4 * i + 1] << 16 | (uint32_t)(unsigned char)m[c + 4 * i + 2] << 8 | (unsigned char)m[c + 4 * i + 3];
    for (int i = 16; i < 64; i++) w[i] = w[i - 16] + (r(w[i - 15], 7) ^ r(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7] + (r(w[i - 2], 17) ^ r(w[i - 2], 19) ^ (w[i - 2] >> 10));
    uint32_t a = h[0], b = h[1], cc = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t t1 = hh + (r(e, 6) ^ r(e, 11) ^ r(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i], t2 = (r(a, 2) ^ r(a, 13) ^ r(a, 22)) + ((a & b) ^ (a & cc) ^ (b & cc));
      hh = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += cc; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
  char o[65]; for (int i = 0; i < 8; i++) snprintf(o + i * 8, 9, "%08x", h[i]);
  return o;
}

// Documents in a directory, sorted by name: (text, file name) for each file ending in ext. Empty when the directory is not there.
inline std::vector<std::pair<std::string, std::string>> read_dir(const std::string& dir, const std::string& ext) {
  std::vector<std::pair<std::string, std::string>> out;
  DIR* d = opendir(dir.c_str());
  if (!d) return out;
  std::vector<std::string> names;
  while (dirent* e = readdir(d)) { std::string n = e->d_name; if (n.size() > ext.size() && n.compare(n.size() - ext.size(), ext.size(), ext) == 0) names.push_back(n); }
  closedir(d);
  std::sort(names.begin(), names.end());
  for (auto& n : names) {
    FILE* f = fopen((dir + "/" + n).c_str(), "rb");
    if (!f) continue;
    std::string s; char b[65536]; size_t k;
    while ((k = fread(b, 1, sizeof b, f)) > 0) s.append(b, k);
    fclose(f);
    out.push_back({s, n});
  }
  return out;
}
inline std::string& data_dir() { static std::string d = getenv("MEANING_TEST_DATA") ? getenv("MEANING_TEST_DATA") : "tests/data"; return d; }
inline std::vector<std::pair<std::string, std::string>> read_fineweb() { return read_dir(data_dir() + "/fineweb-edu", ".txt"); }
// The long FineWeb-Edu documents (8 of 8,000 tokens or more; make fineweb-cache writes them): empty when they were not fetched.
inline std::vector<std::pair<std::string, std::string>> read_fineweb_large() { return read_dir(data_dir() + "/fineweb-edu-large", ".txt"); }

// Runs every test whose name contains one of the arguments (all with none). Exit status: the number of failed checks, capped.
inline int main(int argc, char** argv, const char* suite) {
  int ran = 0, bad = 0;
  for (auto& t : tests()) {
    bool pick = argc < 2;
    for (int i = 1; i < argc; i++) if (strstr(t.name, argv[i])) pick = true;
    if (!pick) continue;
    current() = t.name;
    int before = failures();
    t.fn();
    ran++;
    if (failures() == before) printf("ok %s\n", t.name); else bad++;
    fflush(stdout);
  }
  printf("# %s: %d tests, %d passed, %d failed (%d failed checks)\n", suite, ran, ran - bad, bad, failures());
  fflush(stdout);
  return bad ? 1 : 0;
}

}  // namespace check

#define EQ(got, want, ...) check::eq((got), check::L(want), #got, __LINE__, ##__VA_ARGS__)
#define EQJ(got, want, ...) check::eq((got), (want), #got, __LINE__, ##__VA_ARGS__)
#define EQS(got, want, ...) check::eqs((got), (want), #got, __LINE__, ##__VA_ARGS__)
#define EQN(got, want, ...) check::eqn((double)(got), (double)(want), #got, __LINE__, ##__VA_ARGS__)
#define OK(cond, ...) check::ok((cond), #cond, __LINE__, ##__VA_ARGS__)
