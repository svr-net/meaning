// Native images (2.0, phase 5): a shard's compiled state as the engine holds it in memory, written once and read back
// instead of being rebuilt. A compiler image is a syn::Grower between commits (its knowledge, ledger, digests, pools,
// circuits and counts) without its program, which git holds beside it: a read is given the program back. A knowledge image
// is the reasoner's KB. Reading one is a bulk copy: no program is replayed, no statement table parsed, no entity resolved
// again. The store keeps them under refs/meaning/native (src/store.cpp).
//
// One field list per type, `fields(a, x)`, both writes and reads it: `a(x.f, x.g, ...)` with an Out archive appends each
// field, with an In archive fills it. Scalars are varints (zigzag when signed), doubles their 8 bytes; strings and
// containers are their size and then their elements; arrays of flat records (Raw<T>: ledger spans, digest rows, hash
// slots) are copied as they lie in memory. Atoms and shared objects (a statement's features, scope, budget) are written
// once and named by number after that, so a read shares them as the original did. Unordered containers are written in
// their iteration order and read back into the same bucket count in reverse, which gives the same iteration order: a
// grower read from its image walks its tables exactly as the one that wrote it, so what it compiles next is byte for byte
// the same.
//
// An image is tied to the build that wrote it: its header carries kAbi (bumped when any field list below changes) and a
// fingerprint of the platform's widths and the flat records' layouts; an image that does not match is refused, and the
// state is rebuilt from the program as before. Its last 8 bytes are a checksum of the rest, so a damaged one is refused
// whole.
namespace {
namespace img {
constexpr uint32_t kAbi = 8;
const char kMagic[8] = {'M', 'N', 'G', 'I', 'M', 'G', '\r', '\n'};

// ---- the archives ----
struct Out {
  static constexpr bool kReading = false;
  std::string b;
  std::unordered_map<const std::string*, uint32_t> atoms;  // an Atom's value -> its number
  std::unordered_map<const void*, uint32_t> objs;          // a shared object -> its number
  void u(uint64_t x) { while (x >= 0x80) { b += (char)(x | 0x80); x >>= 7; } b += (char)x; }
  void raw(const void* p, size_t n) { b.append((const char*)p, n); }
  template <class... T> void operator()(T&... x);
};
struct In {
  static constexpr bool kReading = true;
  const char* p = nullptr;
  const char* e = nullptr;
  bool ok = true;
  std::vector<Atom> atoms;
  std::vector<std::shared_ptr<const void>> objs;
  uint64_t u() {
    uint64_t x = 0;
    for (int s = 0; s < 64; s += 7) {
      if (p >= e) { ok = false; return 0; }
      const uint8_t c = (uint8_t)*p++;
      x |= (uint64_t)(c & 0x7f) << s;
      if (!(c & 0x80)) return x;
    }
    ok = false;
    return 0;
  }
  void raw(void* q, size_t n) {
    if ((size_t)(e - p) < n) { ok = false; memset(q, 0, n); p = e; return; }
    memcpy(q, p, n);
    p += n;
  }
  // A count of elements, each at least `min` bytes: refused (0) when the rest of the image could not hold them.
  size_t count(size_t min = 1) {
    const uint64_t n = u();
    if (!ok || (min && n > (uint64_t)(e - p) / min)) { ok = false; return 0; }
    return (size_t)n;
  }
  template <class... T> void operator()(T&... x);
};

// Flat records, copied as they lie in memory (their layouts are in the image's fingerprint).
template <class T> struct Raw : std::false_type {};
template <> struct Raw<uint8_t> : std::true_type {};
template <> struct Raw<uint32_t> : std::true_type {};
template <> struct Raw<std::pair<uint64_t, int64_t>> : std::true_type {};
template <> struct Raw<syn::Ledger::Span> : std::true_type {};
template <> struct Raw<syn::Digests::Row> : std::true_type {};
template <> struct Raw<syn::HashIndex::E> : std::true_type {};
template <> struct Raw<syn::Counts::E> : std::true_type {};
template <> struct Raw<syn::GroupMemo> : std::true_type {};
template <> struct Raw<syn::LaneMemo> : std::true_type {};

// ---- what is written, type by type (declared first: each one's fields name the others) ----
template <class A> void fields(A& a, Scope& x);
template <class A> void fields(A& a, Skel& x);
template <class A> void fields(A& a, Qty& x);
template <class A> void fields(A& a, Budget& x);
template <class A> void fields(A& a, Tradeoff& x);
template <class A> void fields(A& a, Evidence& x);
template <class A> void fields(A& a, ActorRef& x);
template <class A> void fields(A& a, ProvRef& x);
template <class A> void fields(A& a, Feat& x);
template <class A> void fields(A& a, Fact& x);
template <class A> void fields(A& a, Edge& x);
template <class A> void fields(A& a, ::Item& x);
template <class A> void fields(A& a, Ver& x);
template <class A> void fields(A& a, KB::AliasIdx& x);
template <class A> void fields(A& a, KB& x);
template <class A> void fields(A& a, Key128& x);
template <class A> void fields(A& a, Conf& x);
template <class A> void fields(A& a, Override& x);
template <class A> void fields(A& a, ScanState::Found& x);
template <class A> void fields(A& a, ScanState::Bucket& x);
template <class A> void fields(A& a, ScanState& x);
template <class A> void fields(A& a, mm::Ins& x);
template <class A> void fields(A& a, syn::Item& x);
template <class A> void fields(A& a, syn::Codec& x);
template <class A> void fields(A& a, syn::CodecReq& x);
template <class A> void fields(A& a, syn::Caps& x);
template <class A> void fields(A& a, syn::Opt& x);
template <class A> void fields(A& a, syn::StrPool& x);
template <class A> void fields(A& a, syn::HashIndex& x);
template <class A> void fields(A& a, syn::WCircuits& x);
template <class A> void fields(A& a, syn::WLists& x);
template <class A> void fields(A& a, syn::Writer& x);
template <class A> void fields(A& a, syn::TabCols::Class& x);
template <class A> void fields(A& a, syn::TabCols::Layout& x);
template <class A> void fields(A& a, syn::TabCols& x);
template <class A> void fields(A& a, syn::Digests& x);
template <class A> void fields(A& a, syn::Counts& x);
template <class A> void fields(A& a, syn::Hebb& x);
template <class A> void fields(A& a, syn::Follow& x);
template <class A> void fields(A& a, syn::Shape& x);
template <class A> void fields(A& a, syn::Sizes& x);
template <class A> void fields(A& a, syn::Loc& x);
template <class A> void fields(A& a, syn::Ledger& x);
template <class A> void fields(A& a, syn::Grower& x);

template <class A, class T> void io(A& a, T& x);
template <class A> void io(A& a, std::string& x);
template <class A> void io(A& a, Atom& x);
template <class A> void io(A& a, ScopeRef& x);
template <class A, class T> void io(A& a, std::shared_ptr<const T>& x);
template <class A, class T, class U> void io(A& a, std::pair<T, U>& x);
template <class A, class T, size_t N> void io(A& a, std::array<T, N>& x);
template <class A, class T> void io(A& a, std::vector<T>& x);
template <class A, class T> void io(A& a, std::unique_ptr<T>& x);
template <class A, class K, class V, class C> void io(A& a, std::map<K, V, C>& x);
template <class A, class K, class C> void io(A& a, std::set<K, C>& x);
template <class A, class K, class V, class H, class E> void io(A& a, std::unordered_map<K, V, H, E>& x);
template <class A, class K, class H, class E> void io(A& a, std::unordered_set<K, H, E>& x);

template <class... T> void Out::operator()(T&... x) { (io(*this, x), ...); }
template <class... T> void In::operator()(T&... x) { (io(*this, x), ...); }

// ---- scalars, strings, atoms, shared objects ----
template <class A, class T> void io(A& a, T& x) {
  if constexpr (std::is_same_v<T, bool>) {
    if constexpr (A::kReading) x = a.u() != 0; else a.u(x ? 1 : 0);
  } else if constexpr (std::is_floating_point_v<T>) {
    a.raw(&x, sizeof x);
  } else if constexpr (std::is_enum_v<T>) {
    using U = std::underlying_type_t<T>;
    U v = (U)x;
    io(a, v);
    x = (T)v;
  } else if constexpr (std::is_integral_v<T> && std::is_signed_v<T>) {
    if constexpr (A::kReading) { const uint64_t z = a.u(); x = (T)(int64_t)((z >> 1) ^ (~(z & 1) + 1)); }
    else { const int64_t v = (int64_t)x; a.u(((uint64_t)v << 1) ^ (uint64_t)(v >> 63)); }
  } else if constexpr (std::is_integral_v<T>) {
    if constexpr (A::kReading) x = (T)a.u(); else a.u((uint64_t)x);
  } else {
    fields(a, x);
  }
}
template <class A> void io(A& a, std::string& x) {
  if constexpr (A::kReading) {
    const size_t n = a.count(0);
    if ((size_t)(a.e - a.p) < n) { a.ok = false; x.clear(); return; }
    x.assign(a.p, n);
    a.p += n;
  } else {
    a.u(x.size());
    a.raw(x.data(), x.size());
  }
}
template <class A> void io(A& a, Atom& x) {
  if constexpr (A::kReading) {
    const uint64_t k = a.u();
    if (k == 0) { std::string s; io(a, s); x = s; a.atoms.push_back(x); }
    else if (k - 1 < a.atoms.size()) x = a.atoms[k - 1];
    else a.ok = false;
  } else {
    auto it = a.atoms.find(&x.str());
    if (it != a.atoms.end()) { a.u(it->second + 1); return; }
    a.atoms.emplace(&x.str(), (uint32_t)a.atoms.size());
    a.u(0);
    std::string s = x.str();
    io(a, s);
  }
}
// A shared object: 0 none, 1 a new one (its fields follow; it takes the next number), k + 2 the k-th again.
template <class A, class T> void io(A& a, std::shared_ptr<const T>& x) {
  if constexpr (A::kReading) {
    const uint64_t k = a.u();
    if (k == 0) { x.reset(); return; }
    if (k == 1) {
      const size_t at = a.objs.size();
      a.objs.emplace_back();
      auto v = std::make_shared<T>();
      fields(a, *v);
      x = v;
      a.objs[at] = x;
      return;
    }
    if (k - 2 >= a.objs.size() || !a.objs[k - 2]) { a.ok = false; return; }
    x = std::static_pointer_cast<const T>(a.objs[k - 2]);
  } else {
    if (!x) { a.u(0); return; }
    auto it = a.objs.find(x.get());
    if (it != a.objs.end()) { a.u(it->second + 2); return; }
    a.objs.emplace(x.get(), (uint32_t)a.objs.size());
    a.u(1);
    fields(a, const_cast<T&>(*x));
  }
}
template <class A> void io(A& a, ScopeRef& x) {
  std::shared_ptr<const Scope> p = x.ptr();
  io(a, p);
  if constexpr (A::kReading) x.set_ptr(std::move(p));
}

// ---- containers ----
template <class A, class T, class U> void io(A& a, std::pair<T, U>& x) {
  using K = std::remove_const_t<T>;
  io(a, const_cast<K&>(x.first));
  io(a, x.second);
}
template <class A, class T, size_t N> void io(A& a, std::array<T, N>& x) { for (auto& v : x) io(a, v); }
template <class A, class T> void io(A& a, std::vector<T>& x) {
  if constexpr (Raw<T>::value) {
    if constexpr (A::kReading) { x.resize(a.count(sizeof(T))); if (!x.empty()) a.raw(x.data(), x.size() * sizeof(T)); }
    else { a.u(x.size()); if (!x.empty()) a.raw(x.data(), x.size() * sizeof(T)); }
  } else if constexpr (std::is_same_v<T, bool>) {
    if constexpr (A::kReading) { x.assign(a.count(), false); for (size_t i = 0; i < x.size(); i++) { bool v = false; io(a, v); x[i] = v; } }
    else { a.u(x.size()); for (bool v : x) a.u(v ? 1 : 0); }
  } else {
    if constexpr (A::kReading) { x.clear(); x.resize(a.count()); }
    else a.u(x.size());
    for (auto& v : x) { io(a, v); if constexpr (A::kReading) if (!a.ok) return; }
  }
}
template <class A, class K, class V, class C> void io(A& a, std::map<K, V, C>& x) {
  if constexpr (A::kReading) {
    x.clear();
    const size_t n = a.count();
    for (size_t i = 0; i < n && a.ok; i++) { std::pair<K, V> kv; io(a, kv); x.emplace_hint(x.end(), std::move(kv)); }
  } else {
    a.u(x.size());
    for (auto& kv : x) io(a, kv);
  }
}
template <class A, class K, class C> void io(A& a, std::set<K, C>& x) {
  if constexpr (A::kReading) {
    x.clear();
    const size_t n = a.count();
    for (size_t i = 0; i < n && a.ok; i++) { K k; io(a, k); x.emplace_hint(x.end(), std::move(k)); }
  } else {
    a.u(x.size());
    for (auto& k : x) io(a, const_cast<K&>(k));
  }
}
// In iteration order, then read back into the same bucket count in reverse: each element goes to the front of its bucket
// (or of the list, its bucket empty), which rebuilds the order it was written in.
template <class A, class T> void io(A& a, std::unique_ptr<T>& x) {
  bool has = x != nullptr;
  io(a, has);
  if constexpr (A::kReading) { x.reset(); if (has) { x = std::make_unique<T>(); fields(a, *x); } }
  else if (has) fields(a, *x);
}
template <class A, class K, class V, class H, class E> void io(A& a, std::unordered_map<K, V, H, E>& x) {
  if constexpr (A::kReading) {
    x.clear();
    const size_t buckets = (size_t)a.u(), n = a.count();
    if (!a.ok) return;
    std::vector<std::pair<K, V>> v(n);
    for (auto& kv : v) { io(a, kv.first); io(a, kv.second); if (!a.ok) return; }
    if (buckets != x.bucket_count()) x.rehash(buckets);
    for (size_t i = n; i-- > 0;) x.insert(std::move(v[i]));
  } else {
    a.u(x.bucket_count());
    a.u(x.size());
    for (auto& kv : x) { io(a, const_cast<K&>(kv.first)); io(a, kv.second); }
  }
}
template <class A, class K, class H, class E> void io(A& a, std::unordered_set<K, H, E>& x) {
  if constexpr (A::kReading) {
    x.clear();
    const size_t buckets = (size_t)a.u(), n = a.count();
    if (!a.ok) return;
    std::vector<K> v(n);
    for (auto& k : v) { io(a, k); if (!a.ok) return; }
    if (buckets != x.bucket_count()) x.rehash(buckets);
    for (size_t i = n; i-- > 0;) x.insert(std::move(v[i]));
  } else {
    a.u(x.bucket_count());
    a.u(x.size());
    for (auto& k : x) io(a, const_cast<K&>(k));
  }
}

// ---- the reasoner's knowledge ----
template <class A> void fields(A& a, Scope& x) { a(x.time, x.region, x.env, x.pop, x.cond, x.client, x.phase, x.regime, x.bottleneck); }
template <class A> void fields(A& a, Skel& x) { a(x.key, x.nums, x.neg); }
template <class A> void fields(A& a, Qty& x) { a(x.text, x.unit, x.base_unit, x.cmp, x.about, x.stat, x.value, x.base, x.approx, x.delta); }
template <class A> void fields(A& a, Budget& x) { a(x.kind, x.metric, x.stat, x.qty, x.margin); }
template <class A> void fields(A& a, Tradeoff& x) { a(x.opts, x.affects, x.fidelity, x.basis, x.interaction); }
template <class A> void fields(A& a, Evidence& x) { a(x.kind, x.name, x.claim); }
template <class A> void fields(A& a, ActorRef& x) { a(x.name, x.role); }
template <class A> void fields(A& a, ProvRef& x) { a(x.ref, x.line, x.offset, x.length, x.set); }
template <class A> void fields(A& a, Feat& x) { a(x.sk, x.about, x.quant, x.upd, x.touch, x.gate); }
template <class A> void fields(A& a, Fact& x) {
  a(x.id, x.kind, x.text, x.status, x.valid_from, x.source, x.commit, x.prov, x.ctx, x.modality, x.negation, x.scope, x.conf, x.time, x.seq,
    x.until, x.current, x.ents, x.qty, x.actors, x.standards, x.budget, x.tradeoff, x.evidence, x.sk, x.sk_ok, x.feat, x.fr);
}
// An edge's hop texts are a cache (formatted when first walked): left empty.
template <class A> void fields(A& a, Edge& x) {
  a(x.id, x.subj, x.pred, x.obj, x.source, x.commit, x.prov, x.ctx, x.direction, x.modality, x.negation, x.weight, x.match, x.time, x.seq,
    x.until, x.current);
}
template <class A> void fields(A& a, ::Item& x) { a(x.id, x.text, x.kind, x.fact); }
template <class A> void fields(A& a, Ver& x) { a(x.commit, x.time, x.items, x.seq); }
template <class A> void fields(A& a, KB::AliasIdx& x) {
  a(x.facts, x.edges, x.passes, x.visited, x.fact_at, x.edge_at, x.new_facts, x.new_edges, x.dirty, x.canon_by, x.any_by);
}
// Its graphs and derived caches point into its facts and edges: a KB read back builds them when first asked, as after
// changed().
template <class A> void fields(A& a, KB& x) {
  a(x.textless, x.typed, x.hash_hex, x.seq, x.facts, x.edges, x.diff_links, x.ctx_ws, x.active_ws, x.vers, x.canon, x.any, x.ent_ctx, x.ctx_kind, x.src_ctx, x.cur,
    x.live_facts, x.live_edges, x.types, x.versions, x.typed_bases, x.ai);
  if constexpr (A::kReading) changed(x);
}
// The conflict scan's buckets, as a grower keeps them from commit to commit (src/reason.cpp, scan): each bucket's current
// facts and what its pairs gave. A bucket's conflicts and updates point at facts by their indices (cidx, oidx: the scan
// points them again as it gathers them), and nothing else of theirs points anywhere.
template <class A> void fields(A& a, Key128& x) { a(x.a, x.b); }
template <class A> void fields(A& a, Conf& x) { a(x.ents, x.reason, x.type, x.unresolved, x.diff); }
template <class A> void fields(A& a, Override& x) { a(x.ents, x.reason); }
template <class A> void fields(A& a, ScanState::Found& x) { a(x.confs, x.cidx, x.ovr, x.oidx); }
template <class A> void fields(A& a, ScanState::Bucket& x) { a(x.members, x.found); }
template <class A> void fields(A& a, ScanState& x) { a(x.buckets, x.nfacts, x.retired, x.renamed); }
// A grower's knowledge's scan buckets (a KB's fields leave its derived caches out), if it keeps them.
template <class A> void scan_buckets(A& a, KB& kb) {
  bool has = kb.d.scan_state != nullptr;
  if constexpr (!A::kReading)
    if (has)  // only a bucket's own conflicts and updates, which point nowhere but at facts (by index)
      for (auto& kv : kb.d.scan_state->buckets)
        if (kv.second.found)
          for (auto& c : kv.second.found->confs) if (c.edge || c.edge2 || c.resolved_by) has = false;
  io(a, has);
  if (!has) return;
  if constexpr (A::kReading) kb.d.scan_state = std::make_shared<ScanState>();
  fields(a, *kb.d.scan_state);
}

// ---- the compiler ----
template <class A> void fields(A& a, mm::Ins& x) { a(x.op, x.s, x.n, x.b); }
template <class A> void fields(A& a, syn::Item& x) { a(x.ops); }
template <class A> void fields(A& a, syn::Codec& x) { a(x.single, x.frames, x.rebuild, x.tables); }
template <class A> void fields(A& a, syn::CodecReq& x) { a(x.single, x.frames, x.rebuild, x.tables); }
template <class A> void fields(A& a, syn::Caps& x) { a(x.max_dense_qubits, x.max_pipeline_bytes); }
template <class A> void fields(A& a, syn::Opt& x) {
  a(x.profile, x.deflate, x.answers, x.kernels, x.whatif, x.threshold, x.margin, x.roots, x.caps, x.branch, x.codec, x.version, x.error);
}
template <class A> void fields(A& a, syn::StrPool& x) { x.image(a); }
template <class A> void fields(A& a, syn::HashIndex& x) { x.image(a); }
template <class A> void fields(A& a, syn::WCircuits& x) { a(x.at, x.body); }
template <class A> void fields(A& a, syn::WLists& x) { a(x.at); }
// A writer between segments: its pool, circuits and lists and its counts (the rest is one segment's scratch).
template <class A> void fields(A& a, syn::Writer& x) {
  a(x.codec, x.slot, x.n, x.base, x.circ, x.lists, x.sets, x.derived_entries, x.singles, x.implied_lanes);
}
// Format 6: the tables' columns a grower has met (its classes and their values, its layouts).
template <class A> void fields(A& a, syn::TabCols::Class& x) { a(x.vals, x.prev, x.elem, x.has_elem, x.ents); }
template <class A> void fields(A& a, syn::TabCols::Layout& x) { a(x.cls, x.keys, x.kinds, x.kid); }
template <class A> void fields(A& a, syn::TabCols& x) { a(x.cls, x.cls_ix, x.lays, x.lay_ix); }
template <class A> void fields(A& a, syn::Digests& x) { x.image(a); }
template <class A> void fields(A& a, syn::Counts& x) { x.image(a); }
template <class A> void fields(A& a, syn::Hebb& x) { a(x.lane, x.path); }
template <class A> void fields(A& a, syn::Follow& x) { a(x.ok, x.groups, x.lanes); }
// A grower's counts (its decoded container and state stay empty: only a reader's shape has them).
template <class A> void fields(A& a, syn::Shape& x) {
  a(x.commits, x.branches, x.sources, x.entities, x.synapses, x.relations, x.attenuated, x.supersedes, x.contradicts, x.related, x.meanings,
    x.witnesses, x.current, x.restated, x.corroborated, x.frames, x.statement_witnesses, x.max_witnesses, x.pairs, x.lane_witnesses,
    x.single_witness, x.lanes, x.lane_fuses, x.path_fuses, x.hops, x.checks, x.kernels, x.answers, x.ops,
    x.segment_bytes);
}
template <class A> void fields(A& a, syn::Sizes& x) { a(x.raw, x.records, x.statements); }
// A version's place (its source is only held while its commit is open: none between commits).
template <class A> void fields(A& a, syn::Loc& x) {
  a(x.ordinal, x.index, x.has_source);
  if constexpr (A::kReading) x.source = nullptr;
}
template <class A> void fields(A& a, syn::Ledger& x) { a(x.facts, x.edges, x.at); }
template <class A> void fields(A& a, syn::Grower& x) {
  a(x.opt, x.codec, x.elide, x.wire, x.w, x.ws, x.wt, x.wtc, x.dict, x.sdict, x.tdict, x.prev, x.st, x.cf, x.metas_st, x.counts, x.src_names, x.sha1_of,
    x.caps_total, x.hebb, x.follow, x.ordinal, x.last_commit, x.kb, x.led, x.sz, x.branches, x.ends, x.op_counts,
    x.rebuilt_fuses, x.rebuilt_kernels, x.read_ok, x.versions);
  scan_buckets(a, x.kb);
}

// ---- images ----
// The platform's widths and the flat records' layouts: an image is read only by a build that lays them out the same.
uint64_t fingerprint() {
  const size_t w[] = {sizeof(long), sizeof(size_t), sizeof(void*), sizeof(syn::Ledger::Span), sizeof(syn::Digests::Row), sizeof(syn::HashIndex::E),
                      sizeof(syn::Counts::E), sizeof(std::pair<uint64_t, int64_t>), alignof(int64_t), (size_t)kForever % 65521,
                      sizeof(syn::GroupMemo), sizeof(syn::LaneMemo)};
  std::string s(kAnalyzerVersion);
  s += '/';
  s += std::to_string(syn::kVersion);
  for (size_t x : w) { s += '/'; s += std::to_string(x); }
  return rec::fnv64(s.data(), s.size());
}
// An image's checksum: a 64-bit multiply-xorshift over its 8-byte words (an image is hundreds of megabytes: a byte-wise hash
// would take longer than reading it).
uint64_t checksum(const char* p, size_t n) {
  uint64_t h = 0x9e3779b97f4a7c15ULL ^ n, w = 0;
  size_t i = 0;
  for (; i + 8 <= n; i += 8) { memcpy(&w, p + i, 8); h = (h ^ w) * 0xff51afd7ed558ccdULL; h ^= h >> 29; }
  w = 0;
  memcpy(&w, p + i, n - i);
  h = (h ^ w) * 0xc4ceb9fe1a85ec53ULL;
  return h ^ (h >> 32);
}
// kind: what the image holds ('C' a compiler, 'K' a knowledge base).
std::string header(char kind) {
  Out o;
  o.raw(kMagic, 8);
  o.b += kind;
  o.u(kAbi);
  o.u(fingerprint());
  return o.b;
}
bool check_header(In& in, char kind, std::string& why) {
  char m[8];
  in.raw(m, 8);
  char k = 0;
  in.raw(&k, 1);
  const uint64_t abi = in.u(), fp = in.u();
  if (!in.ok || memcmp(m, kMagic, 8) != 0) { why = "not a native image"; return false; }
  if (k != kind) { why = std::string("a native image of another kind (") + k + ")"; return false; }
  if (abi != kAbi || fp != fingerprint()) { why = "a native image from another build"; return false; }
  return true;
}
// The header, the fields, then the checksum of everything before it (8 bytes): a damaged image is refused whole.
template <class T> std::string save(char kind, const T& x) {
  Out o;
  o.b = header(kind);
  fields(o, const_cast<T&>(x));
  const uint64_t sum = checksum(o.b.data(), o.b.size());
  o.raw(&sum, 8);
  return std::move(o.b);
}
// An image's reader past its header, its checksum checked.
bool open(std::string_view bytes, char kind, In& in, std::string& why) {
  uint64_t sum = 0;
  if (bytes.size() < 8 + 9) { why = "not a native image"; return false; }
  memcpy(&sum, bytes.data() + bytes.size() - 8, 8);
  in.p = bytes.data();
  in.e = bytes.data() + bytes.size() - 8;
  if (!check_header(in, kind, why)) return false;
  if (sum != checksum(bytes.data(), bytes.size() - 8)) { why = "a damaged native image"; return false; }
  return true;
}
template <class T> bool load(char kind, std::string_view bytes, T& x, std::string& why) {
  In in;
  if (!open(bytes, kind, in, why)) return false;
  fields(in, x);
  if (!in.ok || in.p != in.e) { why = "a damaged native image"; return false; }
  return true;
}
// A compiler between commits, without its program (the bytes git holds beside it: the image is the state compiled from
// them; it records only their size). Refused while a commit is open (its stream points into the knowledge being grown).
bool save_grower(const syn::Grower& g, std::string& out, std::string& why) {
  if (g.commit_open()) { why = "a commit is open"; return false; }
  if (g.dry) { why = "a rebuilding grower"; return false; }
  if (!g.st.own_keys()) { why = "its digests name another set's keys"; return false; }
  syn::Grower& m = const_cast<syn::Grower&>(g);
  std::string wire;
  wire.swap(m.wire);
  Out o;
  o.b = header('C');
  o.u(wire.size());
  fields(o, m);
  m.wire.swap(wire);
  const uint64_t sum = checksum(o.b.data(), o.b.size());
  o.raw(&sum, 8);
  out = std::move(o.b);
  return true;
}
// The compiler an image holds, given the program it was compiled from (moved into it).
bool load_grower(std::string_view bytes, std::string&& wire, syn::Grower& g, std::string& why) {
  g = syn::Grower();
  In in;
  if (!open(bytes, 'C', in, why)) return false;
  const uint64_t size = in.u();
  if (in.ok && size != wire.size()) { why = "a native image of another program"; return false; }
  fields(in, g);
  if (!in.ok || in.p != in.e || !g.wire.empty()) { g = syn::Grower(); why = "a damaged native image"; return false; }
  g.wire = std::move(wire);
  return true;
}
std::string save_kb(const KB& kb) { return save('K', kb); }
bool load_kb(std::string_view bytes, KB& kb, std::string& why) {
  kb = KB();
  if (load('K', bytes, kb, why)) return true;
  kb = KB();
  return false;
}
}  // namespace img
}  // namespace
