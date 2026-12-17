// Conforma: a small language of conformal spaces, run on a meaning program (src/sketch.cpp) once the program has run.
//
// The owner's design sketch (docs/conforma.md quotes it) asks for a spatial, scale-aware language: values that live in
// curved spaces, proximity beside equality, layered hops, and blocks that keep angles. This file is that language over what the
// engine already holds, and nothing it reads is new: a program's three conformal spaces (KIND, PLACE, NAME), their spheres and
// points, and the containments its certain gates placed. Every operation is exact and gives the same answer whatever ran
// where: no random draw, no learned vector, no count of how often anything was said.
//
//   space K = KIND                    a declared space: one of the engine's three, with a curvature that sets its distance
//   space E = KIND elliptic           (hyperbolic, the default; elliptic; flat). Values of two declared spaces never mix.
//   space W = KIND placed             its scopes the radii as the engine placed them: its distances are the walk's own
//   let d = K.dog                     a value: the entity of that name where it has a sphere or a point in the space
//   show K.beagle ~ K.poodle          dist(a, b): the geodesic distance, up to a sphere that holds both and down again
//   show cdist(K.beagle, K.whale)     the conformal distance: the containments crossed on such a way (no scale changes it)
//   show nearest 5 to d               the nearest values by dist, found layer by layer: up through the spheres that hold d,
//   show nearest 5 to d hops 1        down into what they hold. `hops N` searches only N layers up and says whether the
//   show within 2.5 of d              answer is exact all the same, or up to which distance it is complete.
//   show within 2 hops of d           a conformal radius: everything at most two containments away
//   show hop up d, hop down d 2       one layer up (its containers), two layers down (what lies in it and in those)
//   show arc(K.beagle, K.whale)       the way itself: each containment on it, its gate and its length
//   show K.beagle in K.mammal         in, holds, crosses (something lies in both), apart; meet(a, b) names which
//   show layer(d), scope(d), omega(d), count(S), top(S, 3), K
//   show layer(K, 3)                  the spheres of one layer of the space (the coarse ones route, the fine ones resolve)
//   rule family on K { in mammal => "mammal"; in fish => "fish"; else => "other" }
//   show family(K.beagle)             layered dispatch: the arm of the nearest sphere, upward, that holds the value
//   zoom K.dog depth 1 { ... }        a conformal block: the statements see only dog's region (one layer of it), measured by
//                                     dog's own radius (an elliptic or a flat distance grows; a hyperbolic one has no scale
//                                     to grow by). The frame's map, a translation and a dilation, is applied to every
//                                     containment in it: the cosine of the angle the two spheres meet at must not change
//   conformal zoom K.dog { ... }      the same block under the name the idea gives it
//   zoom out K { ... }                inside a zoom: the statements see K as the frame around saw it
//   expect K.wheat in K.crop          a check: the run fails when it does not hold
//
// Scope and layer. A value's layer is the longest chain of spheres it holds, over every containment the program's certain
// gates placed; its scope is 2·3^layer (the engine's radius rule: 2, and thrice the largest held). The engine's own radii
// follow the same rule over the spheres first placed in each, with a lens (whose radii its layout chose) around a sphere held
// by two things; `placed` reads those instead. A point has no scope: it lies at its sphere.
//
// Distance. A containment's length is the difference of a scale function F at the scope that holds and the scope held:
// F(ρ) = ln ρ (hyperbolic: the walk's scope gap, src/sketch.cpp scope_gap()), F(ρ) = 2·atan(ρ/R) with R the largest scope of
// the space (elliptic: all of it within π/2, one hemisphere, so no two values are antipodes), or F(ρ) = ρ/R (flat). All
// three are the same half-space over the engine's coordinates with another conformal factor Ω(ρ) on its scale axis: 1/ρ,
// 2R/(R² + ρ²), 1/R. Only scopes enter, never where in its container a sphere was placed: release 3.5 measured that a
// distance of positions is layout, not meaning. A point's containment has length 0, as in the walk, and stands only at an
// end of a way: what x's own sphere holds does not lie where x's point lies. dist(a, b) is the least sum of lengths from a
// up to a sphere that holds both and down to b: twice F at the narrowest sphere that holds both, less F at a and at b;
// where no sphere of the space holds both there is none. Everything is integers: lengths in 2^-32 of a nat, a radian or R.
#include <atomic>
#include <queue>
#include <tuple>

namespace {
namespace cfm {
using sk::Geo;
using sk::PFact;
using sk::Program;

constexpr uint64_t kInf = UINT64_MAX;
constexpr uint32_t kNone = UINT32_MAX;
enum : uint8_t { B_KIND = 0, B_PLACE = 1, B_NAME = 2 };
enum : uint8_t { C_HYP = 0, C_ELL = 1, C_FLAT = 2 };
const char* const kBase[] = {"KIND", "PLACE", "NAME"};
const char* const kCurv[] = {"hyperbolic", "elliptic", "flat"};
const char* const kUnit[] = {"in nat", "in rad", "as parts of R"};
const char* const kOmega[] = {"1/\xCF\x81", "2R/(R\xC2\xB2+\xCF\x81\xC2\xB2)", "1/R"};  // 1/ρ, 2R/(R²+ρ²), 1/R

// atan(2^-i) in 2^-48 rad, i = 0..47 (rounded to nearest).
const uint64_t kAtan48[48] = {
    221069929750889ull, 130505199945453ull, 68955363498242ull, 35002819193903ull, 17569333089919ull, 8793231387230ull,
    4397688649582ull,   2198978517948ull,   1099506035422ull,  549755114839ull,   274877819563ull,   137438942549ull,
    68719475371ull,     34359738197ull,     17179869163ull,    8589934589ull,     4294967296ull,     2147483648ull,
    1073741824ull,      536870912ull,       268435456ull,      134217728ull,      67108864ull,       33554432ull,
    16777216ull,        8388608ull,         4194304ull,        2097152ull,        1048576ull,        524288ull,
    262144ull,          131072ull,          65536ull,          32768ull,          16384ull,          8192ull,
    4096ull,            2048ull,            1024ull,           512ull,            256ull,            128ull,
    64ull,              32ull,              16ull,             8ull,              4ull,              2ull};
// atan(y / x) for 0 ≤ y ≤ x, x > 0, in 2^-48 rad: a CORDIC rotation to the axis, in integers only, so every build gives the
// same value (as the walk's fixed-point log does).
inline uint64_t atan48(int64_t yy, int64_t xx) {
  __int128 x = (__int128)xx << 40, y = (__int128)yy << 40;
  int64_t z = 0;
  for (int i = 0; i < 48 && y != 0; i++) {
    if (y > 0) { const __int128 nx = x + y / ((__int128)1 << i); y -= x / ((__int128)1 << i); x = nx; z += (int64_t)kAtan48[i]; }
    else { const __int128 nx = x - y / ((__int128)1 << i); y += x / ((__int128)1 << i); x = nx; z -= (int64_t)kAtan48[i]; }
  }
  return z < 0 ? 0 : (uint64_t)z;
}
// A sphere's scale level: radius 2·3^k and up, below 2·3^(k+1). A point: 0.
inline int level_of(int64_t r) {
  int k = 0;
  for (int64_t x = 2; x * 3 <= r; x *= 3) k++;
  return k;
}
// "1 sphere", "2 spheres".
std::string cnt(uint64_t n, const char* one) { return std::to_string(n) + " " + one + (n == 1 ? "" : "s"); }
// A length (2^-32 units) to `dec` decimals, rounded to nearest: for hyperbolic lengths and 3 decimals, sk::dist_str's digits.
std::string fx_str(uint64_t d, int dec) {
  if (d == kInf) return "none";
  uint64_t p10 = 1;
  for (int i = 0; i < dec; i++) p10 *= 10;
  const uint64_t m = (uint64_t)(((unsigned __int128)d * p10 + ((unsigned __int128)1 << 31)) >> 32);
  std::string f = std::to_string(m % p10);
  return std::to_string(m / p10) + "." + std::string((size_t)dec - f.size(), '0') + f;
}

// ---------------------------------------------------------------- a declared space's index over a run program
// One containment the space reads: x lies in `to` (a sphere of x's in a sphere of to's, or x's point in to's sphere), by a
// stored gate that is certain (not negated, not hedged) or, in NAME, by x's name. ri, ro: the radius held and the radius
// holding (a point: 0 and its sphere's).
struct Edge { uint32_t to = 0, gate = 0; uint64_t len = 0; int64_t ri = 0, ro = 0; bool mark = false; };
constexpr int kMaxLayer = 38;  // 2·3^38 is held in 64 bits
struct Ix {
  uint8_t base = 0, curv = 0;
  bool placed = false;              // scopes: the radii as the engine placed them (not the layers of every containment)
  uint64_t unranked = 0;
  const Geo* g = nullptr;
  int sp = 0;
  int64_t top = 1;                  // the largest scope of the space, R
  std::vector<uint32_t> uoff, doff; // by wire: its containments up (uoff) and what lies in it (doff)
  std::vector<Edge> up, down;
  std::vector<int64_t> rad;         // by wire: the scope of its own sphere (0: a point, or not in the space)
  std::vector<uint8_t> has;         // 1: a sphere of its own, 2: a point only, 0: not in the space
  uint64_t spheres = 0, points = 0;
  std::vector<uint64_t> levels;     // own spheres by layer
  int dec() const { return curv == C_HYP ? 3 : 6; }
  static uint64_t ell(int64_t rho, int64_t R) { return atan48(std::min(rho, R), R) >> 15; }  // 2·atan(ρ/R) in 2^-32 rad
  // A containment's length where the space is measured by the radius R (the space's largest; in a zoom's block, its frame's).
  uint64_t length(int64_t ri, int64_t ro, uint32_t hyp, bool mark, int64_t R) const {
    if (mark) return 0;
    if (curv == C_HYP) return (uint64_t)hyp << 16;
    if (curv == C_ELL) { const uint64_t a = ell(ro, R), b = ell(ri, R); return a > b ? a - b : 0; }
    return ro > ri ? (uint64_t)((((unsigned __int128)(ro - ri)) << 32) / (unsigned __int128)R) : 0;
  }
  // The conformal factor Ω at the scale ρ, in 2^-32: 1/ρ, 2R/(R² + ρ²), 1/R.
  uint64_t omega(int64_t rho, int64_t R) const {
    if (rho < 1) rho = 1;
    if (curv == C_HYP) return (uint64_t)(((unsigned __int128)1 << 32) / (unsigned __int128)rho);
    if (curv == C_ELL) return (uint64_t)((((unsigned __int128)2 * R) << 32) / ((unsigned __int128)R * R + (unsigned __int128)rho * rho));
    return (uint64_t)(((unsigned __int128)1 << 32) / (unsigned __int128)R);
  }
  const Edge* ub(uint32_t x) const { return up.data() + uoff[x]; }
  const Edge* ue(uint32_t x) const { return up.data() + uoff[x + 1]; }
  const Edge* db(uint32_t x) const { return down.data() + doff[x]; }
  const Edge* de(uint32_t x) const { return down.data() + doff[x + 1]; }
};

Ix make_ix(const Program& p, uint8_t base, uint8_t curv, bool placed) {
  Ix ix;
  ix.base = base; ix.curv = curv; ix.placed = placed;
  ix.g = base == B_NAME ? &p.ngeo : &p.geo;
  ix.sp = base == B_PLACE ? sk::SP_PLACE : sk::SP_KIND;
  const Geo& g = *ix.g;
  const int sp = ix.sp;
  const size_t N = p.names.size();
  ix.rad.assign(N, 0);
  ix.has.assign(N, 0);
  for (const Geo::Node& n : g.nodes[sp]) {
    ix.top = std::max(ix.top, n.r);
    if (n.meet || n.ent >= N) continue;
    ix.rad[n.ent] = n.r;
    ix.has[n.ent] = 1;
    ix.spheres++;
    const size_t k = (size_t)level_of(n.r);
    if (ix.levels.size() <= k) ix.levels.resize(k + 1, 0);
    ix.levels[k]++;
  }
  std::unordered_map<uint32_t, uint32_t> mark_of;  // gate -> its point (certain ones)
  for (uint32_t m = 0; m < g.marks[sp].size(); m++) {
    const Geo::Mark& k = g.marks[sp][m];
    if (k.hedged || k.ent >= N) continue;
    mark_of.emplace(k.gate, m);
    ix.points++;
    if (!ix.has[k.ent]) ix.has[k.ent] = 2;
  }
  struct Raw { uint32_t x, z, gate; int64_t ri, ro; bool mark; uint32_t hyp; };
  std::vector<Raw> raw;
  if (base == B_NAME) {
    // the space of names: a kind's own sphere in the sphere of the kind its name narrows (its first container's own sphere,
    // and each sphere of its lens that its own gate reaches)
    for (uint32_t n = 0; n < g.nodes[sp].size(); n++) {
      const Geo::Node& o = g.nodes[sp][n];
      if (o.meet || o.ent >= N) continue;
      if (o.gate != Geo::NONE && o.hop != Geo::NONE && o.hop < N && o.hop != o.ent) {
        const uint32_t a = g.above(sp, n, o.hop);
        if (a != Geo::NONE) raw.push_back({o.ent, o.hop, o.gate, o.r, g.nodes[sp][a].r, false, sk::scope_gap(g.nodes[sp][a].r, o.r)});
      }
      for (uint32_t a = o.parent; a != Geo::NONE; a = g.nodes[sp][a].parent) {
        const Geo::Node& s = g.nodes[sp][a];
        if (!s.meet || s.around != o.ent) break;
        if (s.hop == s.ent && s.ent < N && s.ent != o.ent) raw.push_back({o.ent, s.ent, s.gate, o.r, s.r, false, sk::scope_gap(s.r, o.r)});
      }
    }
  } else {
    // the gates the geometry placed, as the walk reads them: a sphere in a sphere, or a point in one
    for (uint32_t f = 0; f < p.stored && f < p.placed.size(); f++) {
      const PFact& pf = p.facts[f];
      if (!sk::is_row(pf.s)) continue;
      const sk::Rl& r = pf.s.r[0];
      if (r.neg || pf.hedged() || r.s == r.o || r.s >= N || r.o >= N) continue;
      const int d = g.def(r.pred >> 1);
      if (d < 0 || g.defs[d].space != sp) continue;
      if (p.placed[f] == Geo::G_REGION) {
        const uint32_t o = g.own(sp, r.s), a = o == Geo::NONE ? Geo::NONE : g.above(sp, o, r.o);
        if (a == Geo::NONE) continue;
        raw.push_back({r.s, r.o, f, g.nodes[sp][o].r, g.nodes[sp][a].r, false, pf.dist == sk::kNoDist ? 0 : pf.dist});
      } else if (p.placed[f] == Geo::G_MARK) {
        const auto it = mark_of.find(f);
        if (it == mark_of.end()) continue;
        raw.push_back({r.s, r.o, f, 0, g.nodes[sp][g.marks[sp][it->second].node].r, true, 0});
      }
    }
  }
  // one containment per pair (two gates may say the same of two things): a sphere's before a point's (it says more: what
  // the sphere holds lies there too), then the lower gate
  std::sort(raw.begin(), raw.end(), [](const Raw& a, const Raw& b) {
    if (a.x != b.x) return a.x < b.x;
    if (a.z != b.z) return a.z < b.z;
    return a.mark != b.mark ? b.mark : a.gate < b.gate;
  });
  raw.erase(std::unique(raw.begin(), raw.end(), [](const Raw& a, const Raw& b) { return a.x == b.x && a.z == b.z; }), raw.end());
  ix.uoff.assign(N + 1, 0);
  ix.doff.assign(N + 1, 0);
  for (const Raw& e : raw) { ix.uoff[e.x + 1]++; ix.doff[e.z + 1]++; }
  for (size_t i = 0; i < N; i++) { ix.uoff[i + 1] += ix.uoff[i]; ix.doff[i + 1] += ix.doff[i]; }
  if (!placed) {
    // Scope over every containment. The engine gives a sphere that holds none the radius 2, and one that holds spheres
    // thrice the largest it holds: but it counts only the spheres first placed in it, and a sphere held by two things lies
    // in a lens whose radii the layout chose. Here the same rule is taken over every containment: a value's layer is the
    // longest chain of spheres it holds, its scope 2·3^layer. So a containment always leads to a higher layer, a way up
    // measures the same whichever spheres it passes, and nothing of the layout enters. Where each thing lies in one sphere
    // only, these are the engine's radii. (raw is by subject: a value's containments are raw[uoff[x] .. uoff[x + 1]).)
    std::vector<uint32_t> left(N, 0), ready;
    std::vector<uint8_t> h(N, 0);
    for (const Raw& e : raw) if (!e.mark) left[e.z]++;
    for (uint32_t w = 0; w < N; w++) if (ix.has[w] == 1 && !left[w]) ready.push_back(w);
    size_t ranked = 0;
    for (size_t i = 0; i < ready.size(); i++) {
      const uint32_t x = ready[i];
      ranked++;
      for (uint32_t k = ix.uoff[x]; k < ix.uoff[x + 1]; k++) {
        const Raw& e = raw[k];
        if (e.mark) continue;
        h[e.z] = std::max<uint8_t>(h[e.z], (uint8_t)std::min<int>(h[x] + 1, kMaxLayer));
        if (!--left[e.z]) ready.push_back(e.z);
      }
    }
    ix.unranked = ix.spheres - std::min<uint64_t>(ix.spheres, ranked);  // spheres in a circle of containments: the geometry places none
    ix.top = 2;
    ix.levels.clear();
    for (uint32_t w = 0; w < N; w++) {
      if (ix.has[w] != 1) continue;
      int64_t r = 2;
      for (int k = 0; k < h[w]; k++) r *= 3;
      ix.rad[w] = r;
      ix.top = std::max(ix.top, r);
      if (ix.levels.size() <= h[w]) ix.levels.resize((size_t)h[w] + 1, 0);
      ix.levels[h[w]]++;
    }
    for (Raw& e : raw) {
      e.ri = e.mark ? 0 : ix.rad[e.x];
      e.ro = ix.rad[e.z];
      e.hyp = e.mark || e.ro <= e.ri ? 0 : sk::scope_gap(e.ro, e.ri);
    }
  }
  ix.up.resize(raw.size());
  ix.down.resize(raw.size());
  {
    std::vector<uint32_t> ua(ix.uoff.begin(), ix.uoff.end() - 1), da(ix.doff.begin(), ix.doff.end() - 1);
    for (const Raw& e : raw) {
      const uint64_t len = ix.length(e.ri, e.ro, e.hyp, e.mark, ix.top);
      ix.up[ua[e.x]++] = {e.z, e.gate, len, e.ri, e.ro, e.mark};
      ix.down[da[e.z]++] = {e.x, e.gate, len, e.ri, e.ro, e.mark};
    }
  }
  // each wire's lists in an order of their own: by length, then by name (never by which gate came first)
  auto order = [&](std::vector<Edge>& es, const std::vector<uint32_t>& off) {
    actor::parallel_for(N, 2048, [&](size_t b, size_t e) {
      for (size_t x = b; x < e; x++)
        std::sort(es.begin() + off[x], es.begin() + off[x + 1], [&](const Edge& u, const Edge& v) {
          if (u.len != v.len) return u.len < v.len;
          const int c = p.names[u.to].compare(p.names[v.to]);
          return c != 0 ? c < 0 : u.to < v.to;
        });
    });
  };
  order(ix.up, ix.uoff);
  order(ix.down, ix.doff);
  return ix;
}

// ---------------------------------------------------------------- reading a space: closures and the layered search
// A conformal block's frame: the values a zoom leaves visible in its space, and the radius the space is measured by in it
// (its root's: zooming in stretches what the whole space held small; the hyperbolic factor 1/ρ has no scale to stretch).
// outer: the frame its space had when it was entered. A zoom out is a marker: under it the space is seen by `under` (the
// frame around the innermost one, or the whole space).
struct Frame { int space = -1; uint32_t root = kNone; int64_t top = 1; std::unordered_set<uint32_t> vis; const Frame *outer = nullptr, *under = nullptr; bool out = false; };
inline bool visible(const Frame* f, uint32_t w) { return !f || f->vis.count(w); }
inline uint64_t len_of(const Ix& ix, const Frame* f, const Edge& e) {
  return !f || ix.curv == C_HYP || e.mark ? e.len : ix.length(e.ri, e.ro, 0, false, f->top);
}

struct Reach { uint64_t d = 0; uint32_t hops = 0, from = kNone, gate = kNone; uint64_t len = 0; };
using Reached = std::unordered_map<uint32_t, Reach>;
// Everything above a (down: everything in it), each with its least way: by length then steps, or (by_hops) by steps then
// length. a itself is in it, at 0. At most max_hops steps away.
// A point's containment begins a way up and ends a way down, and is never in the middle of one: where x's point lies, what
// x's own sphere holds does not lie (iron in hemoglobin, hemoglobin's point in blood: the geometry holds no iron in blood, and
// the walk derives none). So only a's own point starts a climb, and a value reached as a point is not descended into.
Reached closure(const Ix& ix, uint32_t a, const Frame* fr, bool down, bool by_hops, uint32_t max_hops = UINT32_MAX) {
  std::unordered_map<uint64_t, Reach> m;  // (wire, reached as a point)
  m[(uint64_t)a << 1] = Reach();
  using Q = std::tuple<uint64_t, uint64_t, uint64_t>;
  std::priority_queue<Q, std::vector<Q>, std::greater<Q>> q;
  q.push(Q(0, 0, (uint64_t)a << 1));
  while (!q.empty()) {
    const Q t = q.top();
    q.pop();
    const uint64_t st = std::get<2>(t);
    const uint32_t x = (uint32_t)(st >> 1);
    const Reach cur = m[st];
    if (std::get<0>(t) != (by_hops ? cur.hops : cur.d) || std::get<1>(t) != (by_hops ? cur.d : cur.hops)) continue;
    if (cur.hops >= max_hops || (st & 1)) continue;
    const Edge *b = down ? ix.db(x) : ix.ub(x), *e = down ? ix.de(x) : ix.ue(x);
    for (; b != e; b++) {
      if (!visible(fr, b->to) || (b->mark && !down && x != a)) continue;
      const uint64_t nst = (uint64_t)b->to << 1 | (down && b->mark ? 1 : 0);
      const uint64_t bl = len_of(ix, fr, *b), nd = cur.d + bl;
      const uint32_t nh = cur.hops + 1;
      const uint64_t n1 = by_hops ? nh : nd, n2 = by_hops ? nd : nh;
      const auto it = m.find(nst);
      if (it != m.end()) {
        const uint64_t o1 = by_hops ? it->second.hops : it->second.d, o2 = by_hops ? it->second.d : it->second.hops;
        if (o1 < n1 || (o1 == n1 && o2 <= n2)) continue;
      }
      Reach r;
      r.d = nd; r.hops = nh; r.from = x; r.gate = b->gate; r.len = bl;
      m[nst] = r;
      q.push(Q(n1, n2, nst));
    }
  }
  Reached out;  // by wire: the nearer of its two ways in
  for (const auto& kv : m) {
    const auto ins = out.emplace((uint32_t)(kv.first >> 1), kv.second);
    if (ins.second) continue;
    const Reach &o = ins.first->second, &n = kv.second;
    const uint64_t o1 = by_hops ? o.hops : o.d, o2 = by_hops ? o.d : o.hops, n1 = by_hops ? n.hops : n.d, n2 = by_hops ? n.d : n.hops;
    if (n1 < o1 || (n1 == o1 && n2 < o2)) ins.first->second = n;
  }
  return out;
}

struct Hit { uint32_t w = 0; uint64_t d = 0; uint32_t hops = 0; };
struct Found { std::vector<Hit> hits; bool exact = true; uint64_t cut = kInf; size_t more = 0; };  // more: left out by the cut to k, as near as its last
// The layered search from a: up through the spheres that hold it (at most up_hops layers), and from each down into what it
// holds; values come out nearest first. k > 0: the k nearest (every value as near as the k-th is weighed before the cut to
// k, so the answer does not depend on which was met first). k = 0: every value within `radius`. by_hops: steps are the
// measure (a conformal radius), lengths break ties. With a bound on the layers, `cut` is the least measure at which
// something beyond them could first lie: the answer is exact where it ends below it, and says so.
Found search(const Program& p, const Ix& ix, uint32_t a, const Frame* fr, size_t k, uint64_t radius, bool by_hops, uint32_t up_hops) {
  Found out;
  std::unordered_set<uint32_t> layer;  // the spheres the search may climb to
  const bool bounded = up_hops != UINT32_MAX;
  if (bounded) for (const auto& kv : closure(ix, a, fr, false, true, up_hops)) layer.insert(kv.first);
  struct St { uint64_t d; uint32_t hops; };
  std::unordered_map<uint64_t, St> best;  // (wire, phase): phase 0 climbing, 1 descending, 2 reached as a point (a way's end)
  using Q = std::tuple<uint64_t, uint64_t, uint64_t>;
  std::priority_queue<Q, std::vector<Q>, std::greater<Q>> q;
  auto relax = [&](uint64_t st, uint64_t d, uint32_t hops) {
    const uint64_t n1 = by_hops ? hops : d, n2 = by_hops ? d : hops;
    const auto it = best.find(st);
    if (it != best.end()) {
      const uint64_t o1 = by_hops ? it->second.hops : it->second.d, o2 = by_hops ? it->second.d : it->second.hops;
      if (o1 < n1 || (o1 == n1 && o2 <= n2)) return;
    }
    best[st] = {d, hops};
    q.push(Q(n1, n2, st));
  };
  relax((uint64_t)a << 2, 0, 0);
  std::unordered_set<uint32_t> got;
  uint64_t kth = kInf;
  while (!q.empty()) {
    const Q t = q.top();
    q.pop();
    const uint64_t st = std::get<2>(t);
    const St cur = best[st];
    if (std::get<0>(t) != (by_hops ? cur.hops : cur.d) || std::get<1>(t) != (by_hops ? cur.d : cur.hops)) continue;
    const uint64_t k1 = std::get<0>(t);
    if (k ? (out.hits.size() >= k && k1 > kth) : k1 > radius) break;
    const uint32_t y = (uint32_t)(st >> 2);
    const unsigned ph = (unsigned)(st & 3);
    if (y != a && got.insert(y).second) {
      out.hits.push_back({y, cur.d, cur.hops});
      if (k && out.hits.size() == k) kth = k1;
    }
    if (ph == 2) continue;  // a point: what its own sphere holds does not lie here (see closure)
    if (ph == 0) {
      for (const Edge* e = ix.ub(y); e != ix.ue(y); e++) {
        if (!visible(fr, e->to) || (e->mark && y != a)) continue;
        const uint64_t el = len_of(ix, fr, *e);
        if (bounded && !layer.count(e->to)) { out.cut = std::min(out.cut, by_hops ? (uint64_t)cur.hops + 1 : cur.d + el); continue; }
        relax((uint64_t)e->to << 2, cur.d + el, cur.hops + 1);
      }
    }
    for (const Edge* e = ix.db(y); e != ix.de(y); e++)
      if (visible(fr, e->to)) relax((uint64_t)e->to << 2 | (e->mark ? 2 : 1), cur.d + len_of(ix, fr, *e), cur.hops + 1);
  }
  std::sort(out.hits.begin(), out.hits.end(), [&](const Hit& u, const Hit& v) {
    const uint64_t u1 = by_hops ? u.hops : u.d, v1 = by_hops ? v.hops : v.d, u2 = by_hops ? u.d : u.hops, v2 = by_hops ? v.d : v.hops;
    if (u1 != v1) return u1 < v1;
    if (u2 != v2) return u2 < v2;
    const int c = p.names[u.w].compare(p.names[v.w]);
    return c != 0 ? c < 0 : u.w < v.w;
  });
  const uint64_t last = out.hits.empty() ? 0 : (by_hops ? out.hits[std::min(out.hits.size(), k ? k : out.hits.size()) - 1].hops : out.hits[std::min(out.hits.size(), k ? k : out.hits.size()) - 1].d);
  if (k) out.exact = out.hits.size() >= k ? last < out.cut : out.cut == kInf;
  else out.exact = radius < out.cut;
  if (k && out.hits.size() > k) {
    for (size_t i = k; i < out.hits.size() && (by_hops ? out.hits[i].hops : out.hits[i].d) == last; i++) out.more++;
    out.hits.resize(k);
  }
  return out;
}

// ---------------------------------------------------------------- the language: tokens, tree, parser
struct Tok { char k = 'e'; std::string s; int line = 1; size_t b = 0, e = 0; };  // i ident, n number, s string, p punct, l line end, e end
std::vector<Tok> lex(const std::string& src, std::vector<std::string>& errs) {
  std::vector<Tok> ts;
  int line = 1;
  size_t i = 0;
  const size_t n = src.size();
  auto push = [&](char k, std::string s, size_t b, size_t e) { Tok t; t.k = k; t.s = std::move(s); t.line = line; t.b = b; t.e = e; ts.push_back(std::move(t)); };
  while (i < n) {
    const unsigned char c = (unsigned char)src[i];
    if (c == '\n') { push('l', "", i, i + 1); line++; i++; continue; }
    if (c == ' ' || c == '\t' || c == '\r') { i++; continue; }
    if (c == '#') { while (i < n && src[i] != '\n') i++; continue; }
    if (std::isalpha(c) || c == '_') {
      size_t j = i;
      while (j < n && (std::isalnum((unsigned char)src[j]) || src[j] == '_')) j++;
      push('i', src.substr(i, j - i), i, j);
      i = j;
      continue;
    }
    if (std::isdigit(c)) {
      size_t j = i;
      while (j < n && std::isdigit((unsigned char)src[j])) j++;
      if (j + 1 < n && src[j] == '.' && std::isdigit((unsigned char)src[j + 1])) { j++; while (j < n && std::isdigit((unsigned char)src[j])) j++; }
      push('n', src.substr(i, j - i), i, j);
      i = j;
      continue;
    }
    if (c == '"') {
      std::string s;
      size_t j = i + 1;
      while (j < n && src[j] != '"' && src[j] != '\n') { if (src[j] == '\\' && j + 1 < n) j++; s += src[j++]; }
      if (j >= n || src[j] != '"') { errs.push_back("line " + std::to_string(line) + ": a string is not closed"); i = j; continue; }
      push('s', s, i, j + 1);
      i = j + 1;
      continue;
    }
    static const char* const two[] = {"==", "!=", "<=", ">=", "=>"};
    bool did = false;
    for (const char* w : two)
      if (src.compare(i, 2, w) == 0) { push('p', w, i, i + 2); i += 2; did = true; break; }
    if (did) continue;
    if (std::strchr(".,(){}=<>~+-;", c)) { push('p', std::string(1, (char)c), i, i + 1); i++; continue; }
    errs.push_back("line " + std::to_string(line) + ": a character that is not Conforma's: " + src.substr(i, 1));
    i++;
  }
  push('l', "", n, n);
  push('e', "", n, n);
  return ts;
}

enum Ty : uint8_t { T_VOID, T_SPACE, T_VALUE, T_SET, T_DIST, T_INT, T_NUM, T_BOOL, T_STR, T_WAY, T_LIST };
const char* const kTy[] = {"nothing", "a space", "a value", "a set", "a distance", "a whole number", "a number", "true or false", "a string", "a way", "a list"};
enum Ek : uint8_t { E_NUM, E_STR, E_BOOL, E_VAR, E_IT, E_ENT, E_NEAREST, E_WITHIN, E_HOP, E_CALL, E_BIN, E_NOT };
struct Expr {
  Ek k = E_NUM;
  int line = 0;
  std::string s, op;      // E_ENT: the space's name, the entity's; E_CALL: the function; E_BIN: the operator; E_VAR: the name
  int64_t i = 0;          // a whole number's value; E_HOP: how many layers
  uint64_t fx = 0;        // a number in 2^-32
  bool whole = false, flag = false;  // E_NUM: no fraction; E_HOP: up; E_WITHIN: a radius in hops; E_BOOL: its value
  std::vector<std::unique_ptr<Expr>> c;
  Ty t = T_VOID, of = T_VOID;  // its type once checked (of: a list's items)
  int sp = -1;                 // the declared space of a value, a set, a distance or a way
  uint32_t w = kNone;          // E_ENT: its wire
  int ref = -1;                // E_VAR: the variable; E_CALL: the rule
};
using EP = std::unique_ptr<Expr>;
enum Sk : uint8_t { S_SPACE, S_LET, S_SHOW, S_EXPECT, S_RULE, S_ZOOM };
struct Arm { std::string name; uint32_t w = kNone; EP e; int line = 0; };
struct Stmt {
  Sk k = S_SHOW;
  int line = 0;
  std::string name, base, curv;  // S_SPACE: its name, the engine's space, the curvature; S_LET, S_RULE: the name; S_RULE base: its space
  std::vector<EP> es;
  std::vector<std::pair<size_t, size_t>> at;  // each expression's place in the source
  std::vector<Arm> arms;
  EP other;
  std::vector<Stmt> body;
  int64_t depth = -1;
  bool placed = false, out = false;  // S_SPACE: radii as placed; S_ZOOM: a zoom out (name: the space)
  int sp = -1, ref = -1;
};

const char* const kWords[] = {"space", "let", "show", "expect", "rule", "on", "in", "else", "zoom", "conformal", "out", "depth", "nearest", "to", "hops", "within", "of",
                              "hop", "up", "down", "and", "or", "not", "holds", "crosses", "apart", "true", "false", "it"};
inline bool reserved(const std::string& s) { for (const char* w : kWords) if (s == w) return true; return false; }

struct Parser {
  std::vector<Tok> t;
  std::vector<std::string>& errs;
  size_t i = 0;
  Parser(std::vector<Tok> ts, std::vector<std::string>& e) : t(std::move(ts)), errs(e) {}
  const Tok& cur() const { return t[i]; }
  bool word(const char* w) const { return cur().k == 'i' && cur().s == w; }
  bool punct(const char* w) const { return cur().k == 'p' && cur().s == w; }
  bool take_word(const char* w) { if (!word(w)) return false; i++; return true; }
  bool take(const char* w) { if (!punct(w)) return false; i++; return true; }
  void err(const std::string& m) { errs.push_back("line " + std::to_string(cur().line) + ": " + m); }
  // past a statement that went wrong: to the line's end or the } that closes the block around it, and through a block of its own
  void skip_line() {
    for (int depth = 0; cur().k != 'e' && (depth > 0 || (cur().k != 'l' && !punct("}"))); i++) {
      if (punct("{")) depth++;
      else if (punct("}")) depth--;
    }
  }
  void lines() { while (cur().k == 'l' || punct(";")) i++; }
  EP node(Ek k) { EP e(new Expr()); e->k = k; e->line = cur().line; return e; }
  static uint64_t to_fx(const std::string& s, bool& whole, int64_t& iv) {
    const size_t dot = s.find('.');
    whole = dot == std::string::npos;
    unsigned __int128 ip = 0;
    for (size_t k = 0; k < (whole ? s.size() : dot); k++) ip = std::min<unsigned __int128>(ip * 10 + (unsigned)(s[k] - '0'), (unsigned __int128)1 << 31);
    iv = (int64_t)ip;
    uint64_t fr = 0;
    if (!whole) {
      unsigned __int128 num = 0, den = 1;
      for (size_t k = dot + 1; k < s.size() && k < dot + 19; k++) { num = num * 10 + (unsigned)(s[k] - '0'); den *= 10; }
      fr = (uint64_t)((num << 32) / den);
    }
    return (uint64_t)(ip << 32) + fr;
  }
  EP primary() {
    const Tok& k = cur();
    if (k.k == 'n') { EP e = node(E_NUM); e->fx = to_fx(k.s, e->whole, e->i); i++; return e; }
    if (k.k == 's') { EP e = node(E_STR); e->s = k.s; i++; return e; }
    if (take("(")) { EP e = expr(); if (!take(")")) err("a ) is missing"); return e; }
    if (k.k != 'i') { err("an expression is expected here"); return node(E_NUM); }
    if (word("true") || word("false")) { EP e = node(E_BOOL); e->flag = k.s == "true"; i++; return e; }
    if (take_word("it")) { EP e = node(E_IT); e->line = k.line; return e; }
    if (word("nearest")) {
      EP e = node(E_NEAREST);
      i++;
      e->c.push_back(add());
      if (!take_word("to")) err("nearest N to a value: `to` is missing");
      e->c.push_back(primary());
      if (take_word("hops")) e->c.push_back(add());
      return e;
    }
    if (word("within")) {
      EP e = node(E_WITHIN);
      i++;
      e->c.push_back(add());
      e->flag = take_word("hops");
      if (!take_word("of")) err("within R of a value: `of` is missing");
      e->c.push_back(primary());
      return e;
    }
    if (word("hop")) {
      EP e = node(E_HOP);
      i++;
      if (take_word("up")) e->flag = true;
      else if (!take_word("down")) err("hop up or hop down");
      e->c.push_back(primary());
      e->i = 1;
      if (cur().k == 'n' && cur().s.find('.') == std::string::npos) { bool w; to_fx(cur().s, w, e->i); i++; }
      return e;
    }
    if (reserved(k.s)) { err("`" + k.s + "` cannot stand here"); i++; return node(E_NUM); }
    const std::string name = k.s;
    const int line = k.line;
    i++;
    if (take(".")) {
      EP e = node(E_ENT);
      e->line = line;
      e->s = name;
      if (cur().k == 'i' || cur().k == 's' || cur().k == 'n') { e->op = cur().s; i++; }
      else err("after " + name + ". comes an entity's name (in quotes when it has spaces or marks)");
      return e;
    }
    if (take("(")) {
      EP e = node(E_CALL);
      e->line = line;
      e->s = name;
      if (!take(")")) {
        do e->c.push_back(expr()); while (take(","));
        if (!take(")")) err("a ) is missing after " + name + "'s arguments");
      }
      return e;
    }
    EP e = node(E_VAR);
    e->line = line;
    e->s = name;
    return e;
  }
  EP bin(const std::string& op, EP a, EP b, int line) { EP e(new Expr()); e->k = E_BIN; e->line = line; e->op = op; e->c.push_back(std::move(a)); e->c.push_back(std::move(b)); return e; }
  EP add() {
    EP a = primary();
    while (punct("+") || punct("-")) { const std::string op = cur().s; const int line = cur().line; i++; a = bin(op, std::move(a), primary(), line); }
    return a;
  }
  EP prox() {
    EP a = add();
    if (punct("~")) { const int line = cur().line; i++; a = bin("~", std::move(a), add(), line); }
    return a;
  }
  EP cmp() {
    EP a = prox();
    static const char* const ps[] = {"==", "!=", "<=", ">=", "<", ">"};
    static const char* const ws[] = {"in", "holds", "crosses", "apart"};
    for (const char* o : ps)
      if (punct(o)) { const int line = cur().line; i++; return bin(o, std::move(a), prox(), line); }
    for (const char* o : ws)
      if (word(o)) { const int line = cur().line; i++; return bin(o, std::move(a), prox(), line); }
    return a;
  }
  EP not_() {
    if (word("not")) { EP e = node(E_NOT); i++; e->c.push_back(not_()); return e; }
    return cmp();
  }
  EP and_() {
    EP a = not_();
    while (word("and")) { const int line = cur().line; i++; a = bin("and", std::move(a), not_(), line); }
    return a;
  }
  EP expr() {
    EP a = and_();
    while (word("or")) { const int line = cur().line; i++; a = bin("or", std::move(a), and_(), line); }
    return a;
  }
  void spanned(Stmt& s) {
    const size_t b = cur().b;
    s.es.push_back(expr());
    s.at.push_back({b, i ? t[i - 1].e : b});
  }
  std::string ident(const char* what) {
    if (cur().k != 'i' || reserved(cur().s)) { err(std::string(what) + " is expected here"); return ""; }
    return t[i++].s;
  }
  void block(std::vector<Stmt>& out) {
    lines();
    while (cur().k != 'e' && !punct("}")) {
      const size_t at = i;
      Stmt s;
      s.line = cur().line;
      bool ok = true;
      if (take_word("space")) {
        s.k = S_SPACE;
        s.name = ident("the space's name");
        if (!take("=")) { err("space NAME = KIND, PLACE or NAME"); ok = false; }
        if (ok && cur().k == 'i') {
          s.base = t[i++].s;
          while (cur().k == 'i') {
            if (cur().s == "placed") s.placed = true;
            else if (s.curv.empty()) s.curv = cur().s;
            else err("a space has one curvature: " + s.curv + " or " + cur().s);
            i++;
          }
        }
      } else if (take_word("let")) {
        s.k = S_LET;
        s.name = ident("the name");
        if (!take("=")) { err("let NAME = an expression"); ok = false; }
        if (ok) spanned(s);
      } else if (take_word("show")) {
        s.k = S_SHOW;
        do spanned(s); while (take(","));
      } else if (take_word("expect")) {
        s.k = S_EXPECT;
        spanned(s);
      } else if (take_word("rule")) {
        s.k = S_RULE;
        s.name = ident("the rule's name");
        if (!take_word("on")) { err("rule NAME on SPACE { in NAME => ... }"); ok = false; }
        if (ok) s.base = ident("the rule's space");
        if (ok && !take("{")) { err("a { opens the rule's arms"); ok = false; }
        while (ok) {
          lines();
          if (take("}")) break;
          if (cur().k == 'e') { err("the rule " + s.name + " is not closed"); break; }
          if (take_word("else")) {
            if (!take("=>")) err("else => an expression");
            s.other = expr();
          } else if (take_word("in")) {
            Arm a;
            a.line = cur().line;
            if (cur().k == 'i' || cur().k == 's' || cur().k == 'n') a.name = t[i++].s;
            else err("in NAME => ...: the name of an entity of the rule's space");
            if (!take("=>")) err("in " + a.name + " => an expression");
            a.e = expr();
            s.arms.push_back(std::move(a));
          } else { err("a rule's arm begins with `in NAME =>` or `else =>`"); skip_line(); }
        }
      } else if (word("zoom") || word("conformal")) {  // zoom VALUE [depth N] { ... } | zoom out SPACE { ... }, each also after `conformal`
        s.k = S_ZOOM;
        if (take_word("conformal") && !word("zoom")) { err("conformal zoom VALUE { ... }: `zoom` is missing"); ok = false; }
        else i++;
        if (ok && take_word("out")) { s.out = true; s.name = ident("the space to zoom out of"); }
        else if (ok) {
          spanned(s);
          if (take_word("depth")) {
            if (cur().k == 'n' && cur().s.find('.') == std::string::npos) { bool w; Parser::to_fx(cur().s, w, s.depth); i++; }
            else err("depth N: a whole number of layers");
          }
        }
        if (ok && !take("{")) { err("a { opens the zoom's block"); ok = false; }
        if (ok) { block(s.body); if (!take("}")) err("the zoom's block is not closed"); }
      } else {
        err("a statement begins with space, let, show, expect, rule, zoom or conformal");
        ok = false;
      }
      if (!ok || (cur().k != 'l' && cur().k != 'e' && !punct(";") && !punct("}"))) {
        if (ok) err("the statement should end here");
        skip_line();
      }
      if (i == at) i++;
      out.push_back(std::move(s));
      lines();
    }
  }
};

// ---------------------------------------------------------------- checking: every value in its space
struct Space { std::string name; uint8_t base = 0, curv = 0; bool placed = false; int line = 0; };
struct Var { std::string name; Ty t = T_VOID, of = T_VOID; int sp = -1; };
struct Rule { std::string name; int sp = -1; Ty t = T_VOID; const Stmt* s = nullptr; };
struct Checker {
  const Program* p;  // none: the names are not looked up
  std::vector<std::string>& errs;
  std::vector<Space> spaces;
  std::vector<Var> vars;
  std::vector<Rule> rules;
  std::vector<Ix> ix;  // by declared space (when there is a program)
  int it_sp = -1;      // inside a rule's arm: its space
  std::vector<int> zoomed;  // by declared space: how many zooms in are open here
  Checker(const Program* pp, std::vector<std::string>& e) : p(pp), errs(e) {}
  void err(int line, const std::string& m) { errs.push_back("line " + std::to_string(line) + ": " + m); }
  int space(const std::string& n) const { for (size_t i = 0; i < spaces.size(); i++) if (spaces[i].name == n) return (int)i; return -1; }
  int var(const std::string& n) const { for (size_t i = 0; i < vars.size(); i++) if (vars[i].name == n) return (int)i; return -1; }
  int rule(const std::string& n) const { for (size_t i = 0; i < rules.size(); i++) if (rules[i].name == n) return (int)i; return -1; }
  bool taken(const std::string& n) const { return space(n) >= 0 || var(n) >= 0 || rule(n) >= 0; }
  std::string sp_text(int s) const { return s < 0 ? "no space" : spaces[s].name + " (" + kBase[spaces[s].base] + ", " + kCurv[spaces[s].curv] + (spaces[s].placed ? ", placed)" : ")"); }
  uint32_t wire(int s, const std::string& name, int line) {
    if (!p || s < 0) return kNone;
    const uint32_t w = p->wire_of(name);
    if (w == UINT32_MAX) { err(line, "the program holds no entity named " + name); return kNone; }
    if (!ix[s].has[w]) { err(line, p->names[w] + " has no sphere and no point in " + sp_text(s)); return kNone; }
    return w;
  }
  // two operands of one space, both of type t
  bool same(Expr& e, Ty t, const char* what) {
    Expr &a = *e.c[0], &b = *e.c[1];
    if (a.t == T_VOID || b.t == T_VOID) return false;
    if (a.t != t || b.t != t) { err(e.line, std::string(what) + " needs two " + (t == T_VALUE ? "values" : "of a kind") + ": it has " + kTy[a.t] + " and " + kTy[b.t]); return false; }
    if (a.sp != b.sp) { err(e.line, std::string(what) + " needs one space: the first is of " + sp_text(a.sp) + ", the second of " + sp_text(b.sp)); return false; }
    return true;
  }
  static bool numeric(Ty t) { return t == T_INT || t == T_NUM; }
  void check(Expr& e) {
    for (auto& c : e.c) check(*c);
    switch (e.k) {
      case E_NUM: e.t = e.whole ? T_INT : T_NUM; break;
      case E_STR: e.t = T_STR; break;
      case E_BOOL: e.t = T_BOOL; break;
      case E_IT:
        if (it_sp < 0) err(e.line, "`it` is the value a rule is deciding: it has a meaning only in a rule's arm");
        else { e.t = T_VALUE; e.sp = it_sp; }
        break;
      case E_VAR: {
        const int s = space(e.s);
        if (s >= 0) { e.t = T_SPACE; e.sp = s; break; }
        e.ref = var(e.s);
        if (e.ref < 0) { err(e.line, e.s + " is not declared"); break; }
        e.t = vars[e.ref].t; e.of = vars[e.ref].of; e.sp = vars[e.ref].sp;
        break;
      }
      case E_ENT: {
        e.sp = space(e.s);
        if (e.sp < 0) { err(e.line, e.s + " is not a declared space (space " + e.s + " = KIND, PLACE or NAME)"); break; }
        e.t = T_VALUE;
        e.w = wire(e.sp, e.op, e.line);
        break;
      }
      case E_NEAREST:
        if (e.c[0]->t != T_VOID && e.c[0]->t != T_INT) err(e.line, "nearest N: N is a whole number, not " + std::string(kTy[e.c[0]->t]));
        if (e.c[1]->t != T_VOID && e.c[1]->t != T_VALUE) { err(e.line, "nearest N to a value, not to " + std::string(kTy[e.c[1]->t])); break; }
        if (e.c.size() > 2 && e.c[2]->t != T_VOID && e.c[2]->t != T_INT) err(e.line, "hops N: a whole number of layers");
        e.t = T_SET; e.sp = e.c[1]->sp;
        break;
      case E_WITHIN: {
        const Expr &r = *e.c[0], &x = *e.c[1];
        if (x.t != T_VOID && x.t != T_VALUE) { err(e.line, "within R of a value, not of " + std::string(kTy[x.t])); break; }
        if (e.flag) { if (r.t != T_VOID && r.t != T_INT) err(e.line, "within N hops: N is a whole number"); }
        else if (r.t == T_DIST) { if (r.sp != x.sp) err(e.line, "within a distance of " + sp_text(r.sp) + " of a value of " + sp_text(x.sp) + ": one space's distance does not measure another"); }
        else if (r.t != T_VOID && !numeric(r.t)) err(e.line, "within R: R is a distance or a number, not " + std::string(kTy[r.t]));
        e.t = T_SET; e.sp = x.sp;
        break;
      }
      case E_HOP:
        if (e.c[0]->t != T_VOID && e.c[0]->t != T_VALUE) { err(e.line, "hop up or down from a value, not from " + std::string(kTy[e.c[0]->t])); break; }
        e.t = T_SET; e.sp = e.c[0]->sp;
        break;
      case E_NOT:
        if (e.c[0]->t != T_VOID && e.c[0]->t != T_BOOL) err(e.line, "not needs true or false, not " + std::string(kTy[e.c[0]->t]));
        e.t = T_BOOL;
        break;
      case E_CALL: call(e); break;
      case E_BIN: binary(e); break;
    }
  }
  bool args(Expr& e, size_t n) {
    if (e.c.size() == n) return true;
    err(e.line, e.s + " takes " + std::to_string(n) + (n == 1 ? " argument" : " arguments"));
    return false;
  }
  void call(Expr& e) {
    const std::string& f = e.s;
    if (f == "dist" || f == "cdist" || f == "arc" || f == "meet") {
      if (!args(e, 2) || !same(e, T_VALUE, f.c_str())) return;
      e.sp = e.c[0]->sp;
      e.t = f == "dist" ? T_DIST : f == "cdist" ? T_INT : f == "arc" ? T_WAY : T_STR;
      return;
    }
    if (f == "layer" && e.c.size() == 2) {  // layer(SPACE, N): the spheres of one layer
      if (e.c[0]->t != T_VOID && e.c[0]->t != T_SPACE) { err(e.line, "layer(SPACE, N): the first is a declared space, not " + std::string(kTy[e.c[0]->t])); return; }
      if (e.c[1]->t != T_VOID && e.c[1]->t != T_INT) { err(e.line, "layer(SPACE, N): N is a whole number"); return; }
      e.t = T_SET; e.sp = e.c[0]->sp;
      return;
    }
    if (f == "layer" || f == "scope" || f == "omega") {
      if (!args(e, 1)) return;
      if (e.c[0]->t != T_VOID && e.c[0]->t != T_VALUE) { err(e.line, f + " of a value, not of " + kTy[e.c[0]->t]); return; }
      e.t = f == "omega" ? T_NUM : T_INT;
      return;
    }
    if (f == "count") {
      if (!args(e, 1)) return;
      if (e.c[0]->t != T_VOID && e.c[0]->t != T_SET && e.c[0]->t != T_LIST) { err(e.line, "count of a set or a list, not of " + std::string(kTy[e.c[0]->t])); return; }
      e.t = T_INT;
      return;
    }
    if (f == "top") {
      if (!args(e, 2)) return;
      if (e.c[0]->t != T_VOID && e.c[0]->t != T_SET) { err(e.line, "top(S, N): S is a set, not " + std::string(kTy[e.c[0]->t])); return; }
      if (e.c[1]->t != T_VOID && e.c[1]->t != T_INT) { err(e.line, "top(S, N): N is a whole number"); return; }
      e.t = T_SET; e.sp = e.c[0]->sp;
      return;
    }
    e.ref = rule(f);
    if (e.ref < 0) { err(e.line, f + " is not a function of Conforma's and not a declared rule"); return; }
    if (!args(e, 1)) return;
    const Expr& a = *e.c[0];
    if (a.t == T_VOID) return;
    if (a.t != T_VALUE && a.t != T_SET) { err(e.line, "the rule " + f + " decides a value or each value of a set, not " + kTy[a.t]); return; }
    if (a.sp != rules[e.ref].sp) { err(e.line, "the rule " + f + " is on " + sp_text(rules[e.ref].sp) + ": it cannot decide a value of " + sp_text(a.sp)); return; }
    if (a.t == T_VALUE) e.t = rules[e.ref].t;
    else { e.t = T_LIST; e.of = rules[e.ref].t; e.sp = a.sp; }
  }
  void binary(Expr& e) {
    const std::string& op = e.op;
    Expr &a = *e.c[0], &b = *e.c[1];
    if (a.t == T_VOID || b.t == T_VOID) { e.t = op == "~" ? T_DIST : (op == "+" || op == "-") ? T_INT : T_BOOL; return; }
    if (op == "and" || op == "or") {
      if (a.t != T_BOOL || b.t != T_BOOL) err(e.line, op + " joins true-or-false, not " + kTy[a.t] + " and " + kTy[b.t]);
      e.t = T_BOOL;
      return;
    }
    if (op == "~") { e.t = T_DIST; if (same(e, T_VALUE, "~")) e.sp = a.sp; return; }
    if (op == "in" || op == "holds" || op == "crosses" || op == "apart") { e.t = T_BOOL; same(e, T_VALUE, op.c_str()); return; }
    if (op == "+" || op == "-") {
      if (a.t == T_DIST && b.t == T_DIST) {
        if (a.sp != b.sp) err(e.line, "distances of " + sp_text(a.sp) + " and of " + sp_text(b.sp) + " do not add: each space measures in its own way");
        e.t = T_DIST; e.sp = a.sp;
      } else if (numeric(a.t) && numeric(b.t)) e.t = a.t == T_INT && b.t == T_INT ? T_INT : T_NUM;
      else if ((a.t == T_DIST && numeric(b.t)) || (numeric(a.t) && b.t == T_DIST)) { e.t = T_DIST; e.sp = a.t == T_DIST ? a.sp : b.sp; }
      else err(e.line, op + " does not join " + kTy[a.t] + " and " + kTy[b.t]);
      return;
    }
    e.t = T_BOOL;  // a comparison
    if (a.t == T_DIST && b.t == T_DIST) {
      if (a.sp != b.sp) err(e.line, "distances of " + sp_text(a.sp) + " and of " + sp_text(b.sp) + " do not compare: each space measures in its own way");
      return;
    }
    if ((a.t == T_DIST || numeric(a.t)) && (b.t == T_DIST || numeric(b.t))) return;
    const bool eq = op == "==" || op == "!=";
    if (eq && a.t == T_VALUE && b.t == T_VALUE) {
      if (a.sp != b.sp) err(e.line, "a value of " + sp_text(a.sp) + " and a value of " + sp_text(b.sp) + " are not compared: they live in different spaces");
      return;
    }
    if (eq && a.t == b.t && (a.t == T_STR || a.t == T_BOOL)) return;
    err(e.line, op + " does not compare " + kTy[a.t] + " and " + kTy[b.t]);
  }
  void stmts(std::vector<Stmt>& ss) {
    for (Stmt& s : ss) {
      switch (s.k) {
        case S_SPACE: {
          Space d;
          d.name = s.name; d.line = s.line;
          int b = -1, c = s.curv.empty() ? 0 : -1;
          for (int i = 0; i < 3; i++) { if (s.base == kBase[i]) b = i; if (s.curv == kCurv[i]) c = i; }
          if (b < 0) { err(s.line, "a space is KIND, PLACE or NAME (the engine's three), not " + (s.base.empty() ? std::string("nothing") : s.base)); b = 0; }
          if (c < 0) { err(s.line, "a space's curvature is hyperbolic, elliptic or flat, not " + s.curv); c = 0; }
          if (!s.name.empty() && taken(s.name)) { err(s.line, s.name + " is declared already"); break; }
          d.base = (uint8_t)b; d.curv = (uint8_t)c; d.placed = s.placed;
          s.sp = (int)spaces.size();
          spaces.push_back(d);
          if (p) ix.push_back(make_ix(*p, d.base, d.curv, d.placed));
          break;
        }
        case S_LET: {
          if (!s.es.empty()) check(*s.es[0]);
          if (!s.name.empty() && taken(s.name)) { err(s.line, s.name + " is declared already"); break; }
          Var v;
          v.name = s.name;
          if (!s.es.empty()) { v.t = s.es[0]->t; v.of = s.es[0]->of; v.sp = s.es[0]->sp; }
          if (v.t == T_SPACE) { err(s.line, "a space is declared with `space`, not held in a `let`"); v.t = T_VOID; }
          s.ref = (int)vars.size();
          vars.push_back(v);
          break;
        }
        case S_SHOW:
          for (auto& e : s.es) check(*e);
          break;
        case S_EXPECT:
          check(*s.es[0]);
          if (s.es[0]->t != T_VOID && s.es[0]->t != T_BOOL) err(s.line, "expect needs true or false, not " + std::string(kTy[s.es[0]->t]));
          break;
        case S_RULE: {
          Rule r;
          r.name = s.name; r.s = &s;
          r.sp = space(s.base);
          if (r.sp < 0) err(s.line, s.base + " is not a declared space");
          it_sp = r.sp;
          auto arm = [&](Expr& e, int line) {
            check(e);
            if (e.t == T_VOID) return;
            if (e.t == T_SET || e.t == T_LIST || e.t == T_WAY || e.t == T_SPACE) { err(line, "a rule's arm gives one thing (a string, a number, true or false, a value or a distance), not " + std::string(kTy[e.t])); return; }
            if (r.t == T_VOID) r.t = e.t;
            else if (r.t != e.t) err(line, "the arms of " + s.name + " give " + kTy[r.t] + " and " + kTy[e.t] + ": a rule gives one kind of answer");
          };
          for (Arm& a : s.arms) {
            if (r.sp >= 0) a.w = wire(r.sp, a.name, a.line);
            if (a.e) arm(*a.e, a.line);
          }
          if (s.other) arm(*s.other, s.line);
          it_sp = -1;
          if (s.arms.empty()) err(s.line, "the rule " + s.name + " has no arm");
          if (!s.name.empty() && taken(s.name)) { err(s.line, s.name + " is declared already"); break; }
          s.ref = (int)rules.size();
          rules.push_back(r);
          break;
        }
        case S_ZOOM: {
          if (s.out) {
            s.sp = space(s.name);
            if (s.sp < 0) err(s.line, s.name + " is not a declared space");
          } else {
            check(*s.es[0]);
            if (s.es[0]->t != T_VOID && s.es[0]->t != T_VALUE) err(s.line, "zoom to a value (its region), not to " + std::string(kTy[s.es[0]->t]));
            s.sp = s.es[0]->sp;
          }
          if (s.sp >= 0 && zoomed.size() <= (size_t)s.sp) zoomed.resize((size_t)s.sp + 1, 0);
          if (s.out && s.sp >= 0 && !zoomed[s.sp]) err(s.line, s.name + " is not zoomed in here: there is nothing to zoom out of");
          const int step = s.out ? -1 : 1;
          if (s.sp >= 0) zoomed[s.sp] += step;
          stmts(s.body);
          if (s.sp >= 0) zoomed[s.sp] -= step;
          break;
        }
      }
    }
  }
};

// ---------------------------------------------------------------- running
struct Step { uint32_t from = 0, to = 0, gate = 0; uint64_t len = 0; bool up = true; };
struct Val {
  Ty t = T_VOID;
  int sp = -1;
  uint32_t w = kNone;
  uint64_t d = 0;      // a distance or a number, in 2^-32
  int64_t i = 0;
  bool b = false;
  std::string s;
  std::vector<Hit> set;
  bool exact = true, bounded = false, by_hops = false, plain = false;  // plain: a set with no value it is measured from
  uint64_t cut = kInf;
  size_t more = 0;
  std::vector<Step> way;
  uint32_t via = kNone, hops = 0;
  std::vector<std::pair<uint32_t, std::string>> list;
};

// The first problem of one evaluation (the run's, or one value's under a rule over a set), and what an expression is evaluated
// with: the value a rule's arm is deciding, and where its problem goes.
struct Sink { bool bad = false; std::string text; };
struct Cx { const Val* it = nullptr; Sink* er = nullptr; };

struct Machine {
  const Program& p;
  const std::string& src;
  Checker& ck;
  std::vector<Val> vars;
  std::vector<const Frame*> frames;
  std::atomic<uint64_t> tests{0}, failed{0};
  Sink sink;                  // the run's own: the problem that stops it
  const Cx top{nullptr, &sink};
  std::string out;
  uint64_t shown = 0, expects = 0, expects_failed = 0;
  Machine(const Program& pp, const std::string& s, Checker& c) : p(pp), src(s), ck(c) { vars.resize(c.vars.size()); }
  static Val fail(Sink& er, int line, const std::string& m) {
    if (!er.bad) { er.bad = true; er.text = "line " + std::to_string(line) + ": " + m; }
    return Val();
  }
  const Ix& ix(int sp) const { return ck.ix[sp]; }
  const Frame* frame(int sp) const {
    for (size_t i = frames.size(); i-- > 0;) if (frames[i]->space == sp) return frames[i]->out ? frames[i]->under : frames[i];
    return nullptr;
  }
  const std::string& name(uint32_t w) const { return p.names[w]; }
  bool in_frame(int sp, uint32_t w, int line, Sink& er) const {
    const Frame* f = frame(sp);
    if (visible(f, w)) return true;
    fail(er, line, name(w) + " is not in the frame of " + name(f->root) + ": a zoom's block sees only its region");
    return false;
  }
  // The two spheres (or the point and the sphere) of a containment, as the engine placed them.
  bool placed(const Ix& x, uint32_t from, const Edge& e, Geo::Vec& ca, int64_t& ra, Geo::Vec& cb, int64_t& rb) const {
    const Geo& g = *x.g;
    const int sp = x.sp;
    if (e.mark) {
      const auto it = g.marks_of[sp].find(from);
      if (it == g.marks_of[sp].end()) return false;
      for (uint32_t m : it->second) {
        const Geo::Mark& k = g.marks[sp][m];
        if (k.gate != e.gate) continue;
        g.point(sp, k, ca);
        ra = 0;
        g.sphere(sp, k.node, cb, rb);
        return true;
      }
      return false;
    }
    const uint32_t o = g.own(sp, from), a = o == Geo::NONE ? Geo::NONE : g.above(sp, o, e.to);
    if (a == Geo::NONE) return false;
    g.sphere(sp, o, ca, ra);
    g.sphere(sp, a, cb, rb);
    return true;
  }
  // A containment confirmed by the conformal inner product (as the walk confirms a way of gates).
  bool confirm(const Ix& x, uint32_t from, const Edge& e) {
    Geo::Vec ca, cb;
    int64_t ra = 0, rb = 0;
    tests.fetch_add(1, std::memory_order_relaxed);
    if (placed(x, from, e, ca, ra, cb, rb) && Geo::within(ca, ra, cb, rb)) return true;
    failed.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  const Edge* edge(const Ix& x, uint32_t from, uint32_t to) const {
    for (const Edge* e = x.ub(from); e != x.ue(from); e++) if (e->to == to) return e;
    return nullptr;
  }
  // The way from a to b through the sphere that holds both with the least sum (then the fewest steps, then its name), or none.
  bool join(const Ix& x, const Frame* fr, uint32_t a, uint32_t b, bool by_hops, Val& v, bool steps) const {
    const Reached ua = closure(x, a, fr, false, by_hops), ub = closure(x, b, fr, false, by_hops);
    uint32_t best = kNone;
    uint64_t b1 = 0, b2 = 0;
    for (const auto& kv : ua) {
      const auto it = ub.find(kv.first);
      if (it == ub.end()) continue;
      const uint64_t d = kv.second.d + it->second.d, h = (uint64_t)kv.second.hops + it->second.hops;
      const uint64_t k1 = by_hops ? h : d, k2 = by_hops ? d : h;
      if (best == kNone || k1 < b1 || (k1 == b1 && (k2 < b2 || (k2 == b2 && name(kv.first) < name(best))))) { best = kv.first; b1 = k1; b2 = k2; }
    }
    if (best == kNone) { v.d = kInf; v.hops = 0; v.via = kNone; return false; }
    v.d = by_hops ? b2 : b1;
    v.hops = (uint32_t)(by_hops ? b1 : b2);
    v.via = best;
    if (steps) {
      std::vector<Step> down;
      for (uint32_t c = best; c != a;) { const Reach& r = ua.at(c); v.way.push_back({r.from, c, r.gate, r.len, true}); c = r.from; }
      std::reverse(v.way.begin(), v.way.end());
      for (uint32_t c = best; c != b;) { const Reach& r = ub.at(c); down.push_back({c, r.from, r.gate, r.len, false}); c = r.from; }
      v.way.insert(v.way.end(), down.begin(), down.end());
    }
    return true;
  }
  bool lies_in(const Ix& x, const Frame* fr, uint32_t a, uint32_t b) {
    if (a == b) return false;
    const Reached ua = closure(x, a, fr, false, false);
    if (!ua.count(b)) return false;
    for (uint32_t c = b; c != a;) {  // each containment on the way, by the inner product
      const Reach& r = ua.at(c);
      if (const Edge* e = edge(x, r.from, c)) confirm(x, r.from, *e);
      c = r.from;
    }
    return true;
  }
  // What lies in both, nearest: the fewest steps down from the two, then its name; none: kNone.
  uint32_t shared(const Ix& x, const Frame* fr, uint32_t a, uint32_t b) const {
    const Reached da = closure(x, a, fr, true, true), db = closure(x, b, fr, true, true);
    uint32_t best = kNone;
    uint64_t bh = 0;
    for (const auto& kv : da) {
      const auto it = db.find(kv.first);
      if (it == db.end()) continue;
      const uint64_t h = (uint64_t)kv.second.hops + it->second.hops;
      if (best == kNone || h < bh || (h == bh && name(kv.first) < name(best))) { best = kv.first; bh = h; }
    }
    return best;
  }
  int meet_of(const Ix& x, const Frame* fr, uint32_t a, uint32_t b, uint32_t& at) {  // Geo::Meet's names
    at = kNone;
    if (a == b) return Geo::M_SAME;
    if (lies_in(x, fr, a, b)) return Geo::M_IN;
    if (lies_in(x, fr, b, a)) return Geo::M_HOLDS;
    at = shared(x, fr, a, b);
    if (at == kNone) return Geo::M_APART;
    lies_in(x, fr, at, a);  // what lies in both: its way up to each, every containment by the inner product
    lies_in(x, fr, at, b);
    return Geo::M_CROSS;
  }
  static uint64_t num(const Val& v) { return v.t == T_INT ? (v.i < 0 ? 0 : (uint64_t)v.i << 32) : v.d; }
  Val set_of(int sp, Found f, bool bounded, bool by_hops) const {
    Val v;
    v.t = T_SET; v.sp = sp; v.set = std::move(f.hits); v.exact = f.exact; v.cut = f.cut; v.bounded = bounded; v.by_hops = by_hops; v.more = f.more;
    return v;
  }
  Val eval(const Expr& e, const Cx& cx) {
    if (cx.er->bad) return Val();
    Val v;
    v.t = e.t; v.sp = e.sp;
    switch (e.k) {
      case E_NUM: v.d = e.fx; v.i = e.i; return v;
      case E_STR: v.s = e.s; return v;
      case E_BOOL: v.b = e.flag; return v;
      case E_IT: return *cx.it;
      case E_VAR: {
        if (e.t == T_SPACE) return v;
        const Val& x = vars[e.ref];  // a value or a set from outside a zoom's block is seen in it only where it lies in the frame
        if (x.t == T_VALUE && !in_frame(x.sp, x.w, e.line, *cx.er)) return Val();
        if (x.t == T_SET && frame(x.sp))
          for (const Hit& h : x.set) if (!in_frame(x.sp, h.w, e.line, *cx.er)) return Val();
        return x;
      }
      case E_ENT:
        v.w = e.w;
        if (!in_frame(e.sp, e.w, e.line, *cx.er)) return Val();
        return v;
      case E_NEAREST: {
        const Val n = eval(*e.c[0], cx), x = eval(*e.c[1], cx);
        const Val h = e.c.size() > 2 ? eval(*e.c[2], cx) : Val();
        if (cx.er->bad) return Val();
        if (n.i < 1) return fail(*cx.er, e.line, "nearest N: N is at least 1");
        const bool bounded = e.c.size() > 2;
        return set_of(e.sp, search(p, ix(e.sp), x.w, frame(e.sp), (size_t)n.i, kInf, false, bounded ? (uint32_t)std::max<int64_t>(h.i, 0) : UINT32_MAX), bounded, false);
      }
      case E_WITHIN: {
        const Val r = eval(*e.c[0], cx), x = eval(*e.c[1], cx);
        if (cx.er->bad) return Val();
        return set_of(e.sp, search(p, ix(e.sp), x.w, frame(e.sp), 0, e.flag ? (uint64_t)std::max<int64_t>(r.i, 0) : num(r), e.flag, UINT32_MAX), false, e.flag);
      }
      case E_HOP: {
        const Val x = eval(*e.c[0], cx);
        if (cx.er->bad) return Val();
        Found f;
        for (const auto& kv : closure(ix(e.sp), x.w, frame(e.sp), !e.flag, true, (uint32_t)std::max<int64_t>(e.i, 0)))
          if (kv.first != x.w) f.hits.push_back({kv.first, kv.second.d, kv.second.hops});
        std::sort(f.hits.begin(), f.hits.end(), [&](const Hit& a, const Hit& b) {
          if (a.hops != b.hops) return a.hops < b.hops;
          if (a.d != b.d) return a.d < b.d;
          const int c = name(a.w).compare(name(b.w));
          return c != 0 ? c < 0 : a.w < b.w;
        });
        return set_of(e.sp, std::move(f), false, true);
      }
      case E_NOT: { const Val a = eval(*e.c[0], cx); v.b = !a.b; return v; }
      case E_CALL: return call(e, cx);
      case E_BIN: return binary(e, cx);
    }
    return v;
  }
  Val call(const Expr& e, const Cx& cx) {
    Val v;
    v.t = e.t; v.sp = e.sp;
    const std::string& f = e.s;
    if (e.ref >= 0) return apply(e, cx);
    std::vector<Val> a;
    for (auto& c : e.c) a.push_back(eval(*c, cx));
    if (cx.er->bad) return Val();
    if (f == "dist") { join(ix(e.sp), frame(e.sp), a[0].w, a[1].w, false, v, false); return v; }
    if (f == "cdist") { Val j; v.i = join(ix(e.sp), frame(e.sp), a[0].w, a[1].w, true, j, false) ? (int64_t)j.hops : -1; return v; }
    if (f == "arc") { v.w = a[0].w; v.i = a[1].w; join(ix(e.sp), frame(e.sp), a[0].w, a[1].w, false, v, true); return v; }
    if (f == "meet") {
      uint32_t at = kNone;
      const int m = meet_of(ix(e.sp), frame(e.sp), a[0].w, a[1].w, at);
      v.s = m == Geo::M_CROSS ? "cross at " + name(at) : sk::kMeet[m];
      return v;
    }
    if (f == "layer" && a.size() == 2) {  // every sphere of that layer the frame shows, by name
      const Ix& x = ix(e.sp);
      const Frame* fr = frame(e.sp);
      for (uint32_t w = 0; w < x.has.size(); w++)
        if (x.has[w] == 1 && level_of(x.rad[w]) == a[1].i && visible(fr, w)) v.set.push_back({w, 0, 0});
      std::sort(v.set.begin(), v.set.end(), [&](const Hit& p1, const Hit& p2) { const int c = name(p1.w).compare(name(p2.w)); return c != 0 ? c < 0 : p1.w < p2.w; });
      v.by_hops = true; v.plain = true;
      return v;
    }
    if (f == "layer") { v.i = level_of(ix(a[0].sp).rad[a[0].w]); return v; }  // a scope is 2·3^layer; as placed, the layer its radius reaches
    if (f == "scope") { v.i = ix(a[0].sp).rad[a[0].w]; return v; }
    if (f == "omega") { const Ix& x = ix(a[0].sp); const Frame* fr = frame(a[0].sp); v.d = x.omega(x.rad[a[0].w], fr ? fr->top : x.top); return v; }
    if (f == "count") { v.i = (int64_t)(a[0].t == T_LIST ? a[0].list.size() : a[0].set.size()); return v; }
    if (f == "top") { v = a[0]; v.more = 0; if ((size_t)std::max<int64_t>(a[1].i, 0) < v.set.size()) v.set.resize((size_t)std::max<int64_t>(a[1].i, 0)); return v; }
    return fail(*cx.er, e.line, f + " is not a function");
  }
  // Layered dispatch: from the value up, the arm of the nearest sphere that holds it (the value itself counts); among
  // equally near, the fewer steps, then the name.
  Val decide(const Rule& r, uint32_t w, int line, Sink& er) {
    const Ix& x = ix(r.sp);
    const Reached up = closure(x, w, frame(r.sp), false, false);
    const Arm* best = nullptr;
    const Reach* br = nullptr;
    for (const Arm& a : r.s->arms) {
      const auto it = up.find(a.w);
      if (it == up.end()) continue;
      const Reach& h = it->second;
      if (!best || h.d < br->d || (h.d == br->d && (h.hops < br->hops || (h.hops == br->hops && name(a.w) < name(best->w))))) { best = &a; br = &h; }
    }
    Val self;
    self.t = T_VALUE; self.sp = r.sp; self.w = w;
    const Cx arm{&self, &er};
    if (best) return eval(*best->e, arm);
    if (r.s->other) return eval(*r.s->other, arm);
    return fail(er, line, "the rule " + r.name + " has no arm for " + name(w) + " and no else");
  }
  Val apply(const Expr& e, const Cx& cx) {
    const Rule& r = ck.rules[e.ref];
    const Val a = eval(*e.c[0], cx);
    if (cx.er->bad) return Val();
    if (a.t == T_VALUE) return decide(r, a.w, e.line, *cx.er);
    // each value of the set an actor of its own: it reads the space and writes only its own slot, its problem too. The
    // problem kept is the first in the set's order, whichever actor met one first.
    Val v;
    v.t = T_LIST; v.sp = e.sp;
    v.list.resize(a.set.size());
    std::vector<Sink> sinks(a.set.size());
    actor::parallel_for(a.set.size(), 16, [&](size_t b, size_t en) {
      for (size_t i = b; i < en; i++) v.list[i] = {a.set[i].w, text(decide(r, a.set[i].w, e.line, sinks[i]))};
    });
    for (const Sink& k : sinks)
      if (k.bad) { if (!cx.er->bad) *cx.er = k; return Val(); }
    return v;
  }
  Val binary(const Expr& e, const Cx& cx) {
    Val v;
    v.t = e.t; v.sp = e.sp;
    const std::string& op = e.op;
    const Val a = eval(*e.c[0], cx);
    if (op == "and" && !a.b) { v.b = false; return v; }
    if (op == "or" && a.b) { v.b = true; return v; }
    const Val b = eval(*e.c[1], cx);
    if (cx.er->bad) return Val();
    if (op == "and" || op == "or") { v.b = b.b; return v; }
    if (op == "~") { join(ix(e.sp), frame(e.sp), a.w, b.w, false, v, false); return v; }
    if (op == "in" || op == "holds" || op == "crosses" || op == "apart") {
      uint32_t at = kNone;
      const int m = meet_of(ix(a.sp), frame(a.sp), a.w, b.w, at);
      v.b = op == "in" ? m == Geo::M_IN : op == "holds" ? m == Geo::M_HOLDS : op == "crosses" ? m == Geo::M_CROSS : m == Geo::M_APART;
      return v;
    }
    if (op == "+" || op == "-") {
      if (e.t == T_INT) { v.i = op == "+" ? a.i + b.i : a.i - b.i; return v; }
      const uint64_t x = a.t == T_DIST ? a.d : num(a), y = b.t == T_DIST ? b.d : num(b);
      if (x == kInf || y == kInf) { v.d = kInf; return v; }
      v.d = op == "+" ? x + y : (x > y ? x - y : 0);
      return v;
    }
    if (a.t == T_VALUE) { v.b = (a.w == b.w) == (op == "=="); return v; }
    if (a.t == T_STR) { v.b = (a.s == b.s) == (op == "=="); return v; }
    if (a.t == T_BOOL) { v.b = (a.b == b.b) == (op == "=="); return v; }
    // numbers and distances, in 2^-32 (a distance that is none is beyond every number); whole numbers as they are
    if (a.t == T_INT && b.t == T_INT) { v.b = op == "==" ? a.i == b.i : op == "!=" ? a.i != b.i : op == "<" ? a.i < b.i : op == "<=" ? a.i <= b.i : op == ">" ? a.i > b.i : a.i >= b.i; return v; }
    const uint64_t x = a.t == T_DIST ? a.d : num(a), y = b.t == T_DIST ? b.d : num(b);
    v.b = op == "==" ? x == y : op == "!=" ? x != y : op == "<" ? x < y : op == "<=" ? x <= y : op == ">" ? x > y : x >= y;
    return v;
  }
  std::string gate_text(const Ix& x, const Step& s) const {
    const uint32_t lo = s.up ? s.from : s.to, hi = s.up ? s.to : s.from;
    if (x.base == B_NAME) return name(lo) + " in " + name(hi) + " by name";
    const PFact& f = p.facts[s.gate];
    return name(lo) + " " + sk::val_str(p.names, f.s.r[0].pred) + " " + name(hi);
  }
  // One line for a value that is one thing.
  std::string text(const Val& v) const {
    switch (v.t) {
      case T_VALUE: return name(v.w);
      case T_DIST: return fx_str(v.d, ix(v.sp).dec());
      case T_INT: return std::to_string(v.i);
      case T_NUM: return fx_str(v.d, 6);
      case T_BOOL: return v.b ? "true" : "false";
      case T_STR: return v.s;
      default: return "";
    }
  }
  std::string space_text(int s) const {
    const Ix& x = ix(s);
    std::string o = ck.spaces[s].name + " = " + kBase[x.base] + ", " + kCurv[x.curv] + (x.placed ? ", radii as placed: " : ": ") + cnt(x.spheres, "sphere") + ", " + cnt(x.points, "certain point") + ", " +
                    cnt(x.up.size(), "containment") + ", largest scope R = " + std::to_string(x.top) + ", scale factor " + kOmega[x.curv] + ", distances " + kUnit[x.curv] +
                    (x.unranked ? ", " + cnt(x.unranked, "sphere") + " in a circle of containments" : "") + "\n";
    for (size_t k = 0; k < x.levels.size(); k++) o += "  layer " + std::to_string(k) + ": " + cnt(x.levels[k], "sphere") + "\n";
    return o;
  }
  void show(const Val& v, const std::string& what) {
    shown++;
    if (v.t == T_SPACE) { out += space_text(v.sp); return; }
    out += what;
    if (v.t == T_VALUE) {
      const Ix& x = ix(v.sp);
      out += " = " + name(v.w) + ": " + (x.has[v.w] == 1 ? "a sphere of scope " + std::to_string(x.rad[v.w]) + ", layer " + std::to_string(level_of(x.rad[v.w])) : std::string("a point")) + " of " +
             ck.spaces[v.sp].name + "; lies in " + std::to_string(x.uoff[v.w + 1] - x.uoff[v.w]) + ", holds " + std::to_string(x.doff[v.w + 1] - x.doff[v.w]) + "\n";
      return;
    }
    if (v.t == T_SET) {
      const int dec = ix(v.sp).dec();
      out += ": " + cnt(v.set.size(), "value");
      if (v.bounded) out += v.exact ? ", exact: the layers left out hold nothing nearer" : ", bounded: complete below " + (v.by_hops ? std::to_string(v.cut) + " hops" : fx_str(v.cut, dec));
      out += "\n";
      for (const Hit& h : v.set) out += "  " + name(h.w) + (v.plain ? "" : "  " + fx_str(h.d, dec) + "  " + cnt(h.hops, "hop")) + "\n";
      if (v.more) out += "  (" + std::to_string(v.more) + " more as near as the last: among equals the order is by name)\n";
      return;
    }
    if (v.t == T_WAY) {
      const Ix& x = ix(v.sp);
      if (v.d == kInf) { out += " = none: no sphere of " + ck.spaces[v.sp].name + " holds both\n"; return; }
      out += " = " + fx_str(v.d, x.dec()) + " over " + cnt(v.hops, "hop") + ", through " + name(v.via) + "\n";
      for (const Step& s : v.way) out += std::string("  ") + (s.up ? "up" : "down") + " to " + name(s.to) + "  " + fx_str(s.len, x.dec()) + "  " + gate_text(x, s) + "\n";
      return;
    }
    if (v.t == T_LIST) {
      out += ": " + cnt(v.list.size(), "value") + "\n";
      for (const auto& kv : v.list) out += "  " + name(kv.first) + "  " + kv.second + "\n";
      return;
    }
    out += " = " + text(v) + "\n";
  }
  std::string source(const std::pair<size_t, size_t>& at) const { return at.second > at.first && at.second <= src.size() ? src.substr(at.first, at.second - at.first) : ""; }
  // A conformal block. The frame: the value and what lies in it (to `depth` layers), measured by the value's own radius.
  // Its map takes the root's centre to the origin and dilates by 3; every containment in the frame is tested by the
  // conformal inner product as placed, and as mapped its κ (the cosine of the angle the two spheres meet at) must be the
  // same number: angles are what a conformal map keeps.
  void zoom(const Stmt& s) {
    if (s.out) {  // back to the frame around the innermost one: what the zoom in stretched is held small again
      const Frame* cur = frame(s.sp);
      if (!cur) { fail(sink, s.line, s.name + " is not zoomed in here: there is nothing to zoom out of"); return; }
      Frame mark;
      mark.space = s.sp; mark.out = true; mark.under = cur->outer;
      out += "zoom out " + s.name + ": R " + std::to_string(cur->top) + " -> " + std::to_string(cur->outer ? cur->outer->top : ix(s.sp).top) + "\n";
      frames.push_back(&mark);
      run(s.body);
      frames.pop_back();
      return;
    }
    const Val r = eval(*s.es[0], top);
    if (sink.bad) return;
    const Ix& x = ix(r.sp);
    Frame fr;
    fr.space = r.sp; fr.root = r.w; fr.top = std::max<int64_t>(x.rad[r.w], 1); fr.outer = frame(r.sp);
    const Reached in = closure(x, r.w, frame(r.sp), true, true, s.depth < 0 ? UINT32_MAX : (uint32_t)s.depth);
    std::vector<uint32_t> ws;
    uint32_t deep = 0;
    for (const auto& kv : in) { fr.vis.insert(kv.first); ws.push_back(kv.first); deep = std::max(deep, kv.second.hops); }
    std::sort(ws.begin(), ws.end());
    Geo::Vec c0;
    int64_t r0 = 0;
    const uint32_t o0 = x.g->own(x.sp, r.w);
    if (o0 != Geo::NONE) x.g->sphere(x.sp, o0, c0, r0);
    // each value an actor's own slot: its containments in the frame, the tests on them, the tests failed (a launch cuts its
    // range as it sees fit, so nothing is kept per chunk)
    struct Tally { uint32_t edges = 0, tests = 0, failed = 0; };
    std::vector<Tally> tally(ws.size());
    actor::parallel_for(ws.size(), 64, [&](size_t b, size_t en) {
      Geo::Vec ca, cb;
      for (size_t i = b; i < en; i++) {
        Tally& t = tally[i];
        for (const Edge* e = x.ub(ws[i]); e != x.ue(ws[i]); e++) {
          if (!fr.vis.count(e->to)) continue;
          t.edges++;
          int64_t ra = 0, rb = 0;
          t.tests += 2;
          if (!placed(x, ws[i], *e, ca, ra, cb, rb)) { t.failed += 2; continue; }
          const __int128 before = Geo::ip2(ca, ra, cb, rb);
          if (!Geo::within(ca, ra, cb, rb)) t.failed++;
          for (Geo::Vec* c : {&ca, &cb}) {  // T(−c0), then D(3)
            for (const auto& ax : c0) Geo::add_axis(*c, ax.first, -ax.second);
            for (auto& ax : *c) ax.second *= 3;
          }
          // κ = 2σa·σb / 2ρaρb, the cosine of the angle the two meet at, is the same number: both its terms grew ninefold
          if (Geo::ip2(ca, ra * 3, cb, rb * 3) != before * 9 || !Geo::within(ca, ra * 3, cb, rb * 3)) t.failed++;
        }
      }
    });
    uint64_t edges = 0, ts = 0, fs = 0;
    for (const Tally& t : tally) { edges += t.edges; ts += t.tests; fs += t.failed; }
    tests.fetch_add(ts, std::memory_order_relaxed);
    failed.fetch_add(fs, std::memory_order_relaxed);
    out += "zoom " + source(s.at[0]) + (s.depth >= 0 ? " depth " + std::to_string(s.depth) : "") + ": " + cnt(ws.size(), "value") + ", " + cnt(deep, "hop") + " deep, R " +
           std::to_string(frame(r.sp) ? frame(r.sp)->top : x.top) + " -> " + std::to_string(fr.top) + ", " + cnt(edges, "containment") + ", " + cnt(ts, "conformal test") + ", " + std::to_string(fs) + " failed\n";
    frames.push_back(&fr);
    run(s.body);
    frames.pop_back();
  }
  void run(const std::vector<Stmt>& ss) {
    for (const Stmt& s : ss) {
      if (sink.bad) return;
      switch (s.k) {
        case S_SPACE: case S_RULE: break;
        case S_LET: vars[s.ref] = eval(*s.es[0], top); break;
        case S_SHOW:
          for (size_t i = 0; i < s.es.size() && !sink.bad; i++) { const Val v = eval(*s.es[i], top); if (!sink.bad) show(v, source(s.at[i])); }
          break;
        case S_EXPECT: {
          const Val v = eval(*s.es[0], top);
          if (sink.bad) break;
          expects++;
          if (!v.b) expects_failed++;
          out += "expect " + source(s.at[0]) + ": " + (v.b ? "ok\n" : "FAILED (line " + std::to_string(s.line) + ")\n");
          break;
        }
        case S_ZOOM: zoom(s); break;
      }
    }
  }
};

// Checks a Conforma source (against a program: its names too). The problems, one a line; empty: none.
std::string check(const Program* p, const std::string& src) {
  std::vector<std::string> errs;
  Parser ps(lex(src, errs), errs);
  std::vector<Stmt> prog;
  ps.block(prog);
  if (ps.cur().k != 'e') ps.err("a } with no block to close");
  Checker ck(p, errs);
  if (errs.empty()) ck.stmts(prog);
  std::string o;
  for (const std::string& e : errs) o += e + "\n";
  return o;
}
// Runs a Conforma source on a program that has been run. out: what it shows, or its problems (nothing runs when it has
// any). False when it has problems, stops on one, or an expect fails.
bool run(const Program& p, const std::string& src, std::string& out) {
  std::vector<std::string> errs;
  Parser ps(lex(src, errs), errs);
  std::vector<Stmt> prog;
  ps.block(prog);
  if (ps.cur().k != 'e') ps.err("a } with no block to close");
  Checker ck(&p, errs);
  if (errs.empty()) ck.stmts(prog);
  if (!errs.empty()) {
    out.clear();
    for (const std::string& e : errs) out += e + "\n";
    return false;
  }
  Machine m(p, src, ck);
  m.run(prog);
  out = std::move(m.out);
  if (m.sink.bad) { out += m.sink.text + "\n"; return false; }
  out += "conforma: " + std::to_string(m.shown) + " shown, " + std::to_string(m.expects) + " expected, " + std::to_string(m.expects_failed) + " failed; " +
         cnt(m.tests.load(), "conformal test") + ", " + std::to_string(m.failed.load()) + " failed\n";
  return m.expects_failed == 0 && m.failed.load() == 0;
}

}  // namespace cfm
}  // namespace
