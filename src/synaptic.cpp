// Synaptic micro-programs (.synprog): a branch's knowledge grouped by meaning first, then compiled to compact bytecode as an
// append-only, commit-anchored synaptic network, grown one segment per commit. Included by meaning.cpp after progcore.cpp (it
// reuses that file's DEFLATE codec, CRC-32, symbol pool and the per-capsule derivation); not compiled alone.
//
// Meaning first. A statement is never keyed on its surface (its record id hashes its source and text). Its meaning_id is
// the SHA-1 of its canonical invariants (meaning_ir below): the statement's kind and context; its wording frame (the words
// left once its entity mentions are their places in its sorted entities (@0, @1: a template other entities' statements
// share), its quantities, scope, time, negation and modal words are taken
// out and the rest is lightly stemmed; in sentence order when two or more entities give it roles, sorted otherwise; hashed as
// its token, '#' and 16 hex digits of its SHA-1, so synaptic-compact can hold the token and keep the same ids); its
// quantities as (about, comparator, statistic, base value, base unit, approx/delta); its canonical scope; its polarity (the
// negation kind) and modality; its budget, trade-off, evidence, standards and actors; and its entities as a sorted blade.
// Bounds, units, polarities and scopes that differ give different meaning_ids: nuance never collides. "Checkout Service
// latency is 250 ms." and "The latency of checkout-service is 0.25 s." are one meaning; 300 ms, "in EU", "is not" or "must
// not exceed" are four others. Near matches (the same entities and frame, another scope, value, polarity or modality) are
// weighted related_to synapses, never merged.
//
// The network
//   MeaningGroups  one soma per meaning_id (GROUP_INIT, kind meaning): its invariants, its quantity slots (BOUND), its
//                  canonical blade (BLADE_ADD over e0 and its sorted entities, signed by polarity), n_eff, and its witness
//                  ledger: one WITNESS_APPEND per occurrence (the capsule it is in, the statement's id, its line, byte span
//                  and the span's hash, its confidence, the version that retired it). Groups sharing (context, entities,
//                  frame, scope) form a semantic slot frame (their keys are adjacent); corroboration and source diversity
//                  are read off the ledgers.
//   sources        one soma per stored version (GROUP_INIT, kind source: the capsule): its header, in lossless-full its
//                  raw source bytes (and its record when re-analysis would not give it), in synaptic-compact its sparse
//                  ECGA multivector (BASIS, BLADE_ADD). Witnesses point into it (raw_bytes_ref).
//   entities       one soma per entity (name, context, type).
//   synapses       SYN_LINK: a relation as a meaning (context, subject, predicate, object, polarity, modality, match) between
//                  entity somata, with its own witness ledger (every occurrence, its weight and direction); SYN_SUPERSEDE
//                  and CONFLICT_TAG between meaning_ids (the reasoner's hard supersessions and conflicts, each with the
//                  statement pairs it holds: WITNESS_PAIR); SYN_RELATED (related_to, weighted by the invariants shared).
//   reasoning      CHK_BOUND (rule meaning against statement meaning, rechecked in exact decimals), guardrail lanes (one
//                  circuit per meaning and distinct confidence and factors, the statements sharing it as WITNESS_REFs:
//                  equal circuits are not repeated), impact hops, what-if findings, the decision kernels' Reed–Muller terms,
//                  and the digests of the reasoner's answers.
//   fused          SYN_FUSE: a hot path consolidated (below), with pointers to every op it stands for.
//
// Growth. The program is a sequence of segments, one per commit, in history order. The state after a commit is a map from
// item keys to items (a head op and its body ops); segment k turns state k-1 into state k: DROP_OP, SYN_RETRACT (a synapse
// gone), SYN_ATTENUATE (a witness its source's next version retired: kept, aged softly), WITNESS_APPEND (a new occurrence of
// a meaning the program has: the group is not emitted again), PATCH_OP (an item replaced), each by its index in state k-1
// (ascending, delta coded), then the new items in key order. Earlier segments are never rewritten: appending a commit adds
// bytes at the end, and the program compiled from scratch over the same commits is the same bytes. Re-importing commits a
// store already has is a no-op. A SYN_BRANCH_FORK segment is a branch (a what-if preview): it applies to the state at its
// base commit and leaves the history as it is.
//
// Hebbian consolidation. Every commit's guardrail pass traverses each lane and its impact pass each breadth-first path from
// a root; a lane or a path of at least two hops traversed unchanged at kFuseAfter consecutive commits is consolidated into
// SYN_FUSE: a lane's whole product as one exact rotation (its mantissa and exponent), a path as one shortcut of its length.
// The fused descriptor keeps pointers to the atomic ops (the lane's factors and witnesses, the path's nodes); a lane or path
// that changes is unfused in the same segment. The VM recounts and checks that the fuses are exactly the due ones, and
// running with or without them gives the same reasoning masks.
//
// Adaptive parameters, computed before dispatch and checked by the VM:
//   n_eff     = max(2, min(14, ceil(log2(max(2, K))))): K the active blades (source), the entities, quantity slots, scope
//               keys and predicate (meaning), or the wires (lane: confidence and factors)
//   alpha_eff = min(20, max(0, -e)) for a value m·2^e (m in [0.5, 1)): the largest coefficient (source, meaning: its
//               corroboration, the sum of its current witnesses' signed confidences) or the product (lane, its exponent
//               the sum of its D factors'), so 2^alpha·w = exp(alpha ln 2)·w is a normal f32 in [0.5, 1)
//   tier      0 exact (categorical: every value 0 or 1), 1 coarse fused (relative distance from the boundary over 0.15 and
//             over the 12-bit tables' error bound: one quantized phase per factor), 2 high sensitivity (within 0.15, in an
//             open conflict or a what-if finding: f32 trigonometry per factor, escalated to the f64 simulator under 1e-4);
//             a meaning's tier is its lanes' highest
//   routing   dense (2^n_raw amplitudes, n_raw <= max_dense_qubits) or the sparse subspace kernel ((compact_idx,
//             blade_mask) tuples) when n_raw > 10 and active / 2^n_raw < 0.05, or forced sparse past max_dense_qubits
// Dispatch. Somata (sources and meanings) run in chunks: sorted by (workspace, commit order, id), packed while the chunk's
// buffer stays under max_pipeline_bytes (128 MiB by default); each chunk is one upload buffer and one reasoning-mask readback.
//
// Wire format (little endian)
//   header   "SYNP", version (4; 1 to 3 are still read), profile (0 lossless-full, 1 synaptic-compact), flags (1 deflate), 0, CRC-32
//            of those 8
//   segment  0x53 'S', kind (0 commit, 1 branch), the body's length and the payload's (LEB128), the chain digest (FNV-1a 64
//            of the previous segment's digest, or the header's, then the body), the payload (raw DEFLATE of the body with
//            the previous bodies' last 32 KiB as its dictionary, when flag 1), CRC-32 of the segment's bytes before it.
//   body     the strings the segment adds to the symbol pool (count, then each: LEB128 length·2, +1 when hex packed to half;
//            1 a derived meaning_id; 3 a frame token's eight bytes; 40-hex ids packed to 20 bytes), then ops
//            until the body ends: one opcode byte and its operands (pool slots and integers as LEB128, signed ones zigzag;
//            times, offsets, blade masks and state indices as deltas; doubles as their shortest exact decimal in the pool;
//            commit and record ids as 20 raw bytes; digests as 8). SET_GROUP, SET_SCOPE and SET_PRED set registers that the
//            next ops' group, scope and predicate operands then omit. Not written, the reader derives them: a meaning_id
//            its segment's item hashes to; a lane's circuit digest (D 0), or its whole body when the program wrote that
//            circuit before (D 2 and the circuit's index: circuits are numbered as lanes written in full first give them);
//            a meaning's own blade (meaning_blade), when its GROUP_INIT says so with kind 3 on the wire.
// Profiles
//   lossless-full     format 2: each segment stores its head, the sources it adds (their raw bytes, and a record only when
//                     re-analysis would not give it) and SYN_DERIVED (the options, the digest of the segment's ops and their
//                     count); the reader runs the compiler again over the stored sources and each segment's rebuilt ops
//                     must have that digest and count (underive). Its statements and blades are derived on load and checked
//                     against the witness ledgers, so every source and record rehydrates byte for byte. A format 1 program
//                     writes every op, and grows as it was written.
//   synaptic-compact  no source or record text: sources keep their blades; meanings, witnesses (ids, spans, text hashes),
//                     exact bounds and the executable program are kept once per meaning. Labelled as compact semantic mode
//                     everywhere; it rehydrates citations, not text.
#include <deque>
#include <unordered_set>

namespace {
namespace syn {

using mm::Ins;
using mm::mk;
using mm::dbl;
using mm::num_of;
using mm::hex16;
using mm::fnv;

constexpr int kVersion = kSynprogVersion;
enum : uint8_t { LOSSLESS = 0, COMPACT = 1 };
enum : uint8_t { F_DEFLATE = 1 };
enum : uint8_t { SEG_COMMIT = 0, SEG_BRANCH = 1 };
const char* profile_name(int p) { return p == COMPACT ? "synaptic-compact" : "lossless-full"; }
// The codec (format 3): how a program writes its ops, in its header's last byte, so every option it was written with is
// part of the bytes the header's CRC and every chain digest cover. A format 2 or 1 program's codec is implied by its profile.
//   single   compact_single_witness: a meaning with one witness, that no finding or fuse names, is one record (its head, its
//            witness, its blade and n_eff implied); group_all writes every meaning as its group and ledger
//   frames   keep_frames (a frame's words), intern_templates (a long frame as its 64-bit template token, each template once
//            in the branch's pool), drop_frames (no frame: meaning_ids are stored and verified as they are, not re-derived)
//   rebuild  derived ops rebuilt on load: lossless-full from its sources (SYN_DERIVED); synaptic-compact its fused hot paths,
//            decision kernels and the lane of each single-witness meaning (SYN_DERIVED holds the full ops' digest and count)
//   tables   interned: strings enter the pool where first used, entity lists are interned branch-wide, a segment's new
//            meanings are written in source order and their spans as deltas; inline: the pool's strings head each segment
enum : uint8_t { C_SINGLE = 1, C_FRAMES = 6, C_REBUILD = 8, C_TABLES = 16 };
enum : int { FR_INTERN = 0, FR_KEEP = 1, FR_DROP = 2 };
struct Codec {
  bool single = false;
  int frames = FR_INTERN;
  bool rebuild = false;
  bool tables = false;
  uint8_t bits() const { return (uint8_t)((single ? C_SINGLE : 0) | (frames << 1) | (rebuild ? C_REBUILD : 0) | (tables ? C_TABLES : 0)); }
  static bool of(uint8_t b, Codec& c) {
    if ((b & ~(C_SINGLE | C_FRAMES | C_REBUILD | C_TABLES)) || ((b & C_FRAMES) >> 1) > FR_DROP) return false;
    c.single = b & C_SINGLE; c.frames = (b & C_FRAMES) >> 1; c.rebuild = b & C_REBUILD; c.tables = b & C_TABLES;
    return true;
  }
  bool operator==(const Codec& o) const { return bits() == o.bits(); }
  bool operator!=(const Codec& o) const { return bits() != o.bits(); }
};
const char* frames_name(int f) { return f == FR_KEEP ? "keep_frames" : f == FR_DROP ? "drop_frames" : "intern_templates"; }
// A format 1 or 2 program's codec: lossless-full keeps its frames (format 2 rebuilds its ops from its sources), synaptic-compact
// interns its templates; nothing else.
Codec implied_codec(int version, int profile) {
  Codec c;
  if (profile == LOSSLESS) { c.frames = FR_KEEP; c.rebuild = version >= 2; }
  return c;
}
// What a caller asked for (-1: the profile's default).
struct CodecReq {
  int single = -1, frames = -1, rebuild = -1, tables = -1;
  bool any() const { return single >= 0 || frames >= 0 || rebuild >= 0 || tables >= 0; }
};
// The codec a new program is written with. synaptic-compact: everything on, intern_templates. lossless-full: rebuilt from its
// sources (what it stores is its sources: the other options have nothing to act on, and its frames are its words); written
// out in full on request (materialize), with single-witness records and interned tables unless asked otherwise.
Codec effective_codec(int profile, const CodecReq& r) {
  Codec c;
  c.rebuild = r.rebuild != 0;
  if (profile == LOSSLESS) {
    c.frames = FR_KEEP;
    c.single = !c.rebuild && r.single != 0;
    c.tables = !c.rebuild && r.tables != 0;
  } else {
    c.frames = r.frames >= 0 ? r.frames : FR_INTERN;
    c.single = r.single != 0;
    c.tables = r.tables != 0;
  }
  return c;
}
std::string codec_json(const Codec& c) {
  return std::string("{\"single_witness\":\"") + (c.single ? "compact_single_witness" : "group_all") + "\",\"frames\":\"" + frames_name(c.frames) + "\",\"derived\":\"" +
         (c.rebuild ? "rebuild" : "materialize") + "\",\"tables\":\"" + (c.tables ? "interned" : "inline") + "\",\"bits\":" + std::to_string(c.bits()) + "}";
}
constexpr int kFuseAfter = 3;            // consecutive commits a lane or path is traversed unchanged before it is fused
constexpr size_t kNewPathFuses = 64;     // path fuses a segment adds at most (the first by key)
constexpr size_t kDictBytes = 32768;     // the DEFLATE dictionary: the previous bodies' tail

// ---------------------------------------------------------------- ops
enum : uint8_t {
  SET_GROUP = 0x01, SET_SCOPE = 0x02, SET_PRED = 0x03,                          // registers (wire only)
  DIFF_BASE = 0x08, SYN_BRANCH_FORK = 0x09,                                     // segment heads
  PATCH_OP = 0x0a, DROP_OP = 0x0b, SYN_RETRACT = 0x0c, SYN_ATTENUATE = 0x0d,    // references into the previous state
  GROUP_INIT = 0x10, SRC = 0x11, REC = 0x12, BASIS = 0x13, BLADE_ADD = 0x14, BOUND = 0x15, WITNESS_APPEND = 0x16,
  WITNESS_REF = 0x17, WITNESS_PAIR = 0x18,
  STMTS = 0x19,  // format 4: a source's statement table, its text-free record (the reasoner's knowledge without the text)
  SYN_LINK = 0x20, SYN_SUPERSEDE = 0x21, CONFLICT_TAG = 0x22, SYN_RELATED = 0x23,
  CHK_BOUND = 0x28, LANE = 0x29, SYN_MODULATE = 0x2a, FUSE_ROT = 0x2b, SCALE_EXP2 = 0x2c, IMPACT_HOP = 0x2d,
  WHATIF = 0x30, WHATIF_TAG = 0x31, SYN_FUSE = 0x32,
  RM_KERNEL = 0x38, RM_TERM = 0x39, SIN2_AMP = 0x3a,
  META = 0x40, ANSWER = 0x41,
  SYN_DERIVED = 0x42,  // lossless-full: the segment's ops are rebuilt from its sources (format 2)
};
enum : int64_t { G_SOURCE = 0, G_ENTITY = 1, G_MEANING = 2 };   // GROUP_INIT kinds
constexpr int64_t G_REGISTER = 5;       // format 4's source head: a source register (G_SOURCE, a capsule's head, before it)
constexpr int64_t G_MEANING_BLADE = 3;  // on the wire only: a meaning whose own blade (meaning_blade) is implied, not written
constexpr int64_t G_MEANING_1 = 4;      // on the wire only: a single-witness record (its head and witness; blade and n_eff implied)
enum : int64_t { W_BODY = 0, W_REF = 1 };                       // WITNESS_APPEND kinds: in an item, or onto an item of the state
enum : int64_t { WF_REVERSE = 1, WF_REMOVED = 2 };              // witness flags: a passive relation; a diff's removed line
enum : int64_t { F_LANE = 0, F_PATH = 1 };                      // SYN_FUSE kinds
// Operand schemas: s a pool slot, x a double (its shortest decimal, a slot), u LEB128, z zigzag, t a time (zigzag delta from
// the previous source's), o an offset (zigzag delta from the item's previous witness's), m a blade mask (LEB128 delta from
// the item's previous blade), r a monomial (zigzag delta from the kernel's previous term of the same output), i a state
// index (LEB128 delta from the segment's previous reference), c a commit (0 and a slot, or 1 and 20 raw bytes), h 20 raw
// bytes, 8 eight raw bytes, D a digest its item derives (0; or 1 and eight raw bytes when it is not the derived one), 4
// four raw bytes, b bytes, R a record (a tree of pool lexemes), L a list of slots, E a meaning's entities (a list; with
// interned tables 2·count and its slots, or 2·k+1 for the k-th list the program interned), and the registers G
// (group: a meaning_id), C (scope), P (predicate). GROUP_INIT, WITNESS_APPEND and SYN_FUSE take their kind first; the rest
// of their schema follows it.
//   witness (W): the source's commit ordinal (w: u; with interned tables zigzag from the segment's) and its place in that
//   commit (u), the statement's id (s), line (l: u; interned, a zigzag delta from the previous witness's when it is in the
//   same source), byte offset (o: a zigzag delta from the item's previous witness's; interned, from where the previous
//   witness's span ended when it is in the same source) and length (u), the span's FNV-1a 32 (4), its confidence or weight
//   (x), the version that retired it (u, 0: current) and flags (u).
#define SYN_W "wusl" "ou4xuu"
struct OpDef { uint8_t op; const char* name; const char* schema; };
const OpDef kOps[] = {
    {SET_GROUP, "SET_GROUP", "s"}, {SET_SCOPE, "SET_SCOPE", "s"}, {SET_PRED, "SET_PRED", "s"},
    {DIFF_BASE, "DIFF_BASE", "cctu"}, {SYN_BRANCH_FORK, "SYN_BRANCH_FORK", "scu"},
    {PATCH_OP, "PATCH_OP", "i"}, {DROP_OP, "DROP_OP", "i"}, {SYN_RETRACT, "SYN_RETRACT", "i"}, {SYN_ATTENUATE, "SYN_ATTENUATE", "iuu"},
    {GROUP_INIT, "GROUP_INIT", "u"}, {SRC, "SRC", "b"}, {REC, "REC", "R"}, {BASIS, "BASIS", "Luus"}, {BLADE_ADD, "BLADE_ADD", "mzz"},
    {BOUND, "BOUND", "sssxsu"}, {WITNESS_APPEND, "WITNESS_APPEND", "u"}, {WITNESS_REF, "WITNESS_REF", "s"}, {WITNESS_PAIR, "WITNESS_PAIR", "ss"}, {STMTS, "STMTS", "R"},
    {SYN_LINK, "SYN_LINK", "sPssCssL"}, {SYN_SUPERSEDE, "SYN_SUPERSEDE", "Gssc"}, {CONFLICT_TAG, "CONFLICT_TAG", "Gssss"}, {SYN_RELATED, "SYN_RELATED", "Gsuu"},
    {CHK_BOUND, "CHK_BOUND", "Gssssssss"}, {LANE, "LANE", "GDx"}, {SYN_MODULATE, "SYN_MODULATE", "sxxu"}, {FUSE_ROT, "FUSE_ROT", "uu"},
    {SCALE_EXP2, "SCALE_EXP2", "zuu"}, {IMPACT_HOP, "IMPACT_HOP", "ss"},
    {WHATIF, "WHATIF", "suu"}, {WHATIF_TAG, "WHATIF_TAG", "sss"}, {SYN_FUSE, "SYN_FUSE", "u"},
    {RM_KERNEL, "RM_KERNEL", "suuu"}, {RM_TERM, "RM_TERM", "ur"}, {SIN2_AMP, "SIN2_AMP", "xx"},
    {META, "META", "ss"}, {ANSWER, "ANSWER", "sss88"}, {SYN_DERIVED, "SYN_DERIVED", "s8u"},
};
const OpDef* def_of(uint8_t op) {
  static const OpDef* t[256] = {nullptr};
  static actor::Once once;
  once.run([] { for (auto& d : kOps) t[d.op] = &d; });
  return t[op];
}
bool kinded(uint8_t op) { return op == GROUP_INIT || op == WITNESS_APPEND || op == SYN_FUSE; }
// The schema after a kind operand.
const char* kind_schema(uint8_t op, int64_t kind) {
  if (op == GROUP_INIT) return kind == G_SOURCE ? "sctshssuuuu" : kind == G_REGISTER ? "sctshssuuuuuu" : kind == G_ENTITY ? "sss" : kind == G_MEANING || kind == G_MEANING_BLADE ? "ssCPssELu" : nullptr;
  if (op == WITNESS_APPEND) return kind == W_BODY ? SYN_W : kind == W_REF ? "i" SYN_W : nullptr;
  if (op == SYN_FUSE) return kind == F_LANE ? "G8xzu" : kind == F_PATH ? "ssuL" : nullptr;
  return "";
}
bool is_ref(const Ins& x) {
  return x.op == PATCH_OP || x.op == DROP_OP || x.op == SYN_RETRACT || x.op == SYN_ATTENUATE || (x.op == WITNESS_APPEND && !x.n.empty() && x.n[0] == W_REF);
}
int64_t ref_index(const Ins& x) { return x.op == WITNESS_APPEND ? x.n[1] : x.n[0]; }
bool is_head(const Ins& x) {
  switch (x.op) {
    case META: case SIN2_AMP: case RM_KERNEL: case SYN_LINK: case SYN_SUPERSEDE: case CONFLICT_TAG: case SYN_RELATED: case CHK_BOUND: case LANE:
    case IMPACT_HOP: case WHATIF: case SYN_FUSE: case ANSWER: case GROUP_INIT: case SYN_DERIVED: return true;
    default: return false;
  }
}
bool is_synapse(const Ins& h) { return h.op == SYN_LINK || h.op == SYN_SUPERSEDE || h.op == CONFLICT_TAG || h.op == SYN_RELATED; }
bool has_ledger(const Ins& h) { return (h.op == GROUP_INIT && h.n[0] == G_MEANING) || h.op == SYN_LINK; }
bool is_meaning(const Ins& h) { return h.op == GROUP_INIT && h.n[0] == G_MEANING; }
bool is_source(const Ins& h) { return h.op == GROUP_INIT && (h.n[0] == G_SOURCE || h.n[0] == G_REGISTER); }
bool is_register(const Ins& h) { return h.op == GROUP_INIT && h.n[0] == G_REGISTER; }
// Which body ops a head takes.
bool body_ok(const Ins& head, const Ins& x) {
  const uint8_t op = x.op;
  switch (head.op) {
    case GROUP_INIT:
      if (is_source(head)) return op == SRC || op == REC || op == BASIS || op == BLADE_ADD || (op == STMTS && is_register(head));
      if (head.n[0] == G_MEANING) return op == BOUND || op == BLADE_ADD || (op == WITNESS_APPEND && x.n[0] == W_BODY);
      return false;
    case SYN_LINK: return op == WITNESS_APPEND && x.n[0] == W_BODY;
    case SYN_SUPERSEDE: case CONFLICT_TAG: case CHK_BOUND: return op == WITNESS_PAIR;
    case LANE: return op == FUSE_ROT || op == SYN_MODULATE || op == SCALE_EXP2 || op == WITNESS_REF;
    case WHATIF: return op == WHATIF_TAG;
    case RM_KERNEL: return op == RM_TERM;
    default: return false;
  }
}

// ---------------------------------------------------------------- items and states
struct Item { std::vector<Ins> ops; };  // ops[0] is the head
using State = std::map<std::string, Item>;
// An item as bytes, the way a commit keeps the items that changed until its segment is written: per op its code, then its
// strings, numbers (zigzag) and blob, each counted (LEB128). Several times smaller than the ops themselves.
void pack_u(std::string& o, uint64_t x) {
  while (x >= 0x80) { o += (char)(x | 0x80); x >>= 7; }
  o += (char)x;
}
uint64_t unpack_u(std::string_view s, size_t& i) {
  uint64_t x = 0;
  for (int sh = 0; i < s.size() && sh < 64; sh += 7) {
    const uint8_t c = (uint8_t)s[i++];
    x |= uint64_t(c & 0x7f) << sh;
    if (!(c & 0x80)) break;
  }
  return x;
}
std::string pack_ops(const std::vector<Ins>& ops) {
  std::string o;
  pack_u(o, ops.size());
  for (auto& x : ops) {
    o += (char)x.op;
    pack_u(o, x.s.size());
    for (auto& t : x.s) { pack_u(o, t.size()); o += t; }
    pack_u(o, x.n.size());
    for (int64_t n : x.n) pack_u(o, ((uint64_t)n << 1) ^ (uint64_t)(n >> 63));
    pack_u(o, x.b.size());
    o += x.b;
  }
  return o;
}
std::string pack(const Item& it) { return pack_ops(it.ops); }
Item unpack(std::string_view s) {
  Item it;
  size_t i = 0;
  auto str = [&]() { const size_t n = (size_t)unpack_u(s, i); std::string t(s.substr(i, n)); i += n; return t; };
  it.ops.resize((size_t)unpack_u(s, i));
  for (auto& x : it.ops) {
    x.op = (uint8_t)s[i++];
    x.s.resize((size_t)unpack_u(s, i));
    for (auto& t : x.s) t = str();
    x.n.resize((size_t)unpack_u(s, i));
    for (auto& n : x.n) { const uint64_t z = unpack_u(s, i); n = (int64_t)(z >> 1) ^ -(int64_t)(z & 1); }
    x.b = str();
  }
  return it;
}
std::string pad(int64_t v, int w) { char b[32]; snprintf(b, sizeof b, "%0*lld", w, (long long)v); return b; }
// A meaning's semantic slot frame: (scope, predicate template, target entities) as 16 hex digits, the first 8 the scope's
// and template's. Its groups' keys start with it: a frame's groups are adjacent (its corroborations, conflicts and
// supersessions side by side), and so are the frames sharing a scope and template (they share the registers).
// A wording frame as a meaning_id hashes it: '#' and the first 16 hex digits of the frame's SHA-1 (a frame's words never are
// that: numbers in it are masked as '#'). lossless-full holds the words (rebuilt from the source); synaptic-compact holds
// whichever of the words and the token is shorter, so it keeps no sentence's words and a short template stays readable.
bool is_frame_token(const std::string& f) {
  if (f.size() != 17 || f[0] != '#') return false;
  for (size_t i = 1; i < 17; i++) if (!((f[i] >= '0' && f[i] <= '9') || (f[i] >= 'a' && f[i] <= 'f'))) return false;
  return true;
}
std::string frame_key(const std::string& f) { return is_frame_token(f) ? f : "#" + cap::sha1_hex(f).substr(0, 16); }
std::string frame_compact(const std::string& f) { return f.size() <= 17 ? f : frame_key(f); }
std::string frame_id(const Ins& h) {
  std::string k;
  for (size_t i = 0; i < (size_t)h.n[1]; i++) k += h.s[6 + i] + "\x1f";
  return cap::sha1_hex(h.s[2] + "\x1f" + frame_key(h.s[3])).substr(0, 8) + cap::sha1_hex(k).substr(0, 8);
}
// An item's key: what it is, so the same thing at the next commit has the same key. Sources are keyed by the commit that
// added them (ordinal, then their place in it), so the state's order is the history's.
std::string key_of(const Ins& h, int64_t ordinal, size_t index) {
  auto j = [](std::initializer_list<std::string> xs) { std::string k; for (auto& x : xs) { k += x; k += '\t'; } return k; };
  switch (h.op) {
    case META: return "0M\t" + h.s[0];
    case SIN2_AMP: return "1T";
    case RM_KERNEL: return "2K\t" + h.s[0];
    case GROUP_INIT:
      if (h.n[0] == G_ENTITY) return "3E\t" + h.s[0];
      if (h.n[0] == G_MEANING) return "3G\t" + frame_id(h) + "\t" + h.s[0];
      return "4C\t" + pad(ordinal, 8) + pad((int64_t)index, 6);
    case SYN_LINK: return "5Y\t" + h.s[1] + "\t" + h.s[0];
    case SYN_RELATED: return "5R\t" + h.s[0] + "\t" + h.s[1];
    case SYN_SUPERSEDE: return "6S\t" + j({h.s[0], h.s[1], h.s[2], h.s[3]});
    case CONFLICT_TAG: return "7X\t" + j({h.s[0], h.s[1], h.s[2], h.s[3], h.s[4]});
    case CHK_BOUND: { std::string k = "8B\t"; for (auto& s : h.s) { k += s; k += '\t'; } return k; }
    case LANE: return "9L\t" + h.s[0] + "\t" + h.s[1];
    case IMPACT_HOP: return "AH\t" + h.s[0] + "\t" + h.s[1];
    case WHATIF: return "BW\t" + h.s[0];
    case SYN_FUSE: return "CF\t" + std::to_string(h.n[0]) + "\t" + h.s[0] + "\t" + h.s[1];
    case ANSWER: return "DA\t" + j({h.s[0], h.s[1], h.s[2]});
  }
  return "";
}
// A witness op's fields, by name.
struct Wit {
  int64_t ordinal = 0, index = 0, line = 0, off = 0, len = 0, hash = 0, until = 0, flags = 0;
  std::string id, strength;
};
Wit wit_of(const Ins& w) {  // a WITNESS_APPEND (in an item: kind 0; onto one: kind 1, its index first)
  const size_t a = w.n[0] == W_REF ? 2 : 1;
  Wit x;
  x.ordinal = w.n[a]; x.index = w.n[a + 1]; x.line = w.n[a + 2]; x.off = w.n[a + 3]; x.len = w.n[a + 4]; x.hash = w.n[a + 5]; x.until = w.n[a + 6]; x.flags = w.n[a + 7];
  x.id = w.s[0]; x.strength = w.s[1];
  return x;
}
Ins witness_op(const Wit& x) { return mk(WITNESS_APPEND, {x.id, x.strength}, {W_BODY, x.ordinal, x.index, x.line, x.off, x.len, x.hash, x.until, x.flags}); }

// ---------------------------------------------------------------- the codec: one segment's body
// Registers and deltas a segment's ops are coded against; every segment starts from zero, so it decodes with the pool alone.
struct Regs {
  std::string group, scope, pred;
  bool has_group = false, has_scope = false, has_pred = false;
  int64_t time = 0, off = 0, mask = 0, mono = 0, out = -1, idx = 0;
  // Interned tables: the segment's commit ordinal, and the last witness's source (ordinal, place), where its span ended and
  // its line (they run on across items).
  int64_t seg = 0, word = -1, widx = -1, wend = 0, wline = 0;
  void after(const Ins& x) {
    if (is_source(x)) time = x.n[1];
    else if (x.op == DIFF_BASE) { time = x.n[0]; seg = x.n[1]; }
    else if (x.op == SYN_BRANCH_FORK) seg = x.n[0] + 1;
    if (is_head(x)) { off = 0; mask = 0; }
    if (x.op == WITNESS_APPEND) {
      const size_t a = x.n[0] == W_REF ? 2 : 1;
      off = x.n[a + 3];
      word = x.n[a]; widx = x.n[a + 1]; wline = x.n[a + 2]; wend = x.n[a + 3] + x.n[a + 4];
    }
    else if (x.op == BLADE_ADD) mask = x.n[0];
    else if (x.op == RM_KERNEL) { mono = 0; out = -1; }
    else if (x.op == RM_TERM) { out = x.n[0]; mono = x.n[1]; }
    if (is_ref(x)) idx = ref_index(x);
  }
  bool same_src(int64_t ordinal, int64_t index) const { return word == ordinal && widx == index; }
};
// A segment's new items begin after its references (and the items PATCH_OPs replace them with): the index of the first.
size_t new_region(const std::vector<Ins>& v) {
  size_t at = v.empty() ? 0 : 1;
  for (size_t i = at; i < v.size();) {
    if (!is_ref(v[i])) { i++; continue; }
    size_t j = i + 1;
    if (v[i].op == PATCH_OP && j < v.size()) { j++; while (j < v.size() && !is_head(v[j]) && !is_ref(v[j])) j++; }
    at = i = j;
  }
  return at;
}
// A 128-bit digest of bytes, strings and ops (two 64-bit mixes): what a run compares items, invariants and families by.
struct H128 {
  uint64_t a = 1469598103934665603ULL, b = 0x6a09e667f3bcc909ULL;
  void bytes(const char* p, size_t n) {
    for (size_t i = 0; i < n; i++) {
      const unsigned char c = (unsigned char)p[i];
      a = (a ^ c) * 1099511628211ULL;
      b = (b + c + 1) * 0xff51afd7ed558ccdULL;
      b ^= b >> 31;
    }
  }
  void num(uint64_t x) { char t[8]; for (int i = 0; i < 8; i++) t[i] = (char)(x >> (8 * i)); bytes(t, 8); }
  void str(const std::string& x) { num(x.size()); bytes(x.data(), x.size()); }
  void op(const Ins& x, bool clear_until = false) {
    num((uint64_t)x.op);
    num(x.s.size());
    for (auto& t : x.s) str(t);
    num(x.n.size());
    for (size_t i = 0; i < x.n.size(); i++) num(clear_until && i == 7 ? 0 : (uint64_t)x.n[i]);
    str(x.b);
  }
  std::pair<uint64_t, uint64_t> get() const { return {a, b}; }
};
// A string -> number index by the strings' 128-bit hashes, no key strings kept: numbers are given in order (0, 1, ...). The
// writer looks its interned tables up by it (the reader, which needs their contents, keeps them whole).
class HashIndex {
 public:
  long find(std::string_view k) const {
    if (t_.empty()) return -1;
    const auto h = hash(k);
    for (size_t i = h.first & (t_.size() - 1);; i = (i + 1) & (t_.size() - 1)) {
      if (!t_[i].used) return -1;
      if (t_[i].k1 == h.first && t_[i].k2 == h.second) return (long)t_[i].v;
    }
  }
  bool add(std::string_view k) {  // false: k has its number already
    if (find(k) >= 0) return false;
    if (4 * (n_ + 1) > 3 * t_.size()) grow();
    const auto h = hash(k);
    slot(h.first, h.second) = {h.first, h.second, (uint32_t)n_++, 1};
    return true;
  }
  size_t size() const { return n_; }
  struct E { uint64_t k1 = 0, k2 = 0; uint32_t v = 0, used = 0; };
  template <class A> void image(A& a) { a(t_, n_); }  // its native image (src/image.cpp)
 private:
  std::vector<E> t_;
  size_t n_ = 0;
  static std::pair<uint64_t, uint64_t> hash(std::string_view k) { H128 h; h.num(k.size()); h.bytes(k.data(), k.size()); return h.get(); }
  E& slot(uint64_t k1, uint64_t k2) {
    for (size_t i = k1 & (t_.size() - 1);; i = (i + 1) & (t_.size() - 1))
      if (!t_[i].used || (t_[i].k1 == k1 && t_[i].k2 == k2)) return t_[i];
  }
  void grow() {
    std::vector<E> old(std::max<size_t>(64, t_.size() * 2));
    old.swap(t_);
    for (auto& e : old) if (e.used) slot(e.k1, e.k2) = e;
  }
};
// Interned entity lists (interned tables): each distinct list once, numbered as the program first writes them.
std::string list_key(const std::vector<std::string>& l) { std::string k; for (auto& x : l) { k += x; k += '\x1f'; } return k; }
struct Lists {
  std::unordered_map<std::string, size_t> at;
  std::vector<std::vector<std::string>> v;
  void learn(const std::vector<std::string>& l) {
    if (l.empty()) return;
    const std::string k = list_key(l);
    if (at.count(k)) return;
    at[k] = v.size();
    v.push_back(l);
  }
};
// The items of an op list: [head, end) for each head (its body: the ops up to the next head or reference).
std::vector<std::pair<size_t, size_t>> item_spans(const std::vector<Ins>& v) {
  std::vector<std::pair<size_t, size_t>> o;
  for (size_t i = 0; i < v.size();) {
    if (!is_head(v[i])) { i++; continue; }
    size_t j = i + 1;
    while (j < v.size() && !is_head(v[j]) && !is_ref(v[j])) j++;
    o.push_back({i, j});
    i = j;
  }
  return o;
}
// A meaning group's or relation's meaning_id, from its item's ops [a, b) (defined with meaning_ir below).
std::string derived_id(const std::vector<Ins>& ops, size_t a, size_t b);
bool derives_id(const Ins& h) { return (is_meaning(h) || h.op == SYN_LINK) && !h.s.empty(); }
// A lane's circuit: the digest of its confidence and factors (its LANE head's base, its SYN_MODULATEs), from its item's ops
// [a, b). Lanes of one meaning with the same circuit are one item.
uint64_t lane_circuit_hash(const std::vector<Ins>& ops, size_t a, size_t b) {
  std::string sig = ops[a].s.size() > 2 ? ops[a].s[2] : "";
  for (size_t i = a + 1; i < b; i++)
    if (ops[i].op == SYN_MODULATE) sig += "\x1f" + ops[i].s[0] + "," + ops[i].s[1] + "," + std::to_string(ops[i].n[0]) + "," + ops[i].s[2];
  return fnv(sig);
}
std::string lane_circuit(const std::vector<Ins>& ops, size_t a, size_t b) { return hex16(lane_circuit_hash(ops, a, b)); }
const std::string kDerivedDigest("\0\x02", 2);
// A lane whose circuit the program defined before is written as its head (D: 2 and the circuit's index) and its
// WITNESS_REFs: the reader gives it that circuit's body. A marker stands for the index until the segment's ops are read.
std::string circuit_ref(size_t k) { return std::string("\0\x03", 2) + std::to_string(k); }
bool is_circuit_ref(const std::string& s) { return s.size() > 2 && s[0] == 0 && s[1] == 3; }
// A lane's circuit body: its ops but the head and the WITNESS_REFs (its chunks, factors and scale).
std::vector<Ins> circuit_body(const std::vector<Ins>& ops, size_t a, size_t b) {
  std::vector<Ins> v;
  for (size_t i = a + 1; i < b; i++) if (ops[i].op != WITNESS_REF) v.push_back(ops[i]);
  return v;
}
// The program's circuits in the order they were first written: a lane written in full whose digest is its derived one
// defines the circuit of that digest, if the program has none yet.
struct Circuits {
  std::unordered_map<std::string, size_t> at;
  std::vector<std::string> key;
  std::vector<std::vector<Ins>> body;
  void learn(const std::vector<Ins>& ops, size_t a, size_t b) {
    const std::string& d = ops[a].s[1];
    if (at.count(d)) return;
    at[d] = key.size();
    key.push_back(d);
    body.push_back(circuit_body(ops, a, b));
  }
};
// The same tables as the writer needs them: a circuit's number by its digest and its body as bytes (to tell whether a
// lane's body is the circuit's), an entity list's number by its key. A program read back to resume gives them in order.
struct WCircuits {
  HashIndex at;
  std::vector<std::string> body;
  long find(const std::string& d) const { return at.find(d); }
  void learn(const std::vector<Ins>& ops, size_t a, size_t b) { if (at.add(ops[a].s[1])) body.push_back(pack_ops(circuit_body(ops, a, b))); }
  std::vector<Ins> body_of(size_t i) const { return unpack(body[i]).ops; }
  bool is_body(size_t i, const std::vector<Ins>& ops, size_t a, size_t b) const { return pack_ops(circuit_body(ops, a, b)) == body[i]; }
  static WCircuits of(const Circuits& c) {
    WCircuits w;
    for (size_t i = 0; i < c.key.size(); i++) { w.at.add(c.key[i]); w.body.push_back(pack_ops(c.body[i])); }
    return w;
  }
};
struct WLists {
  HashIndex at;
  long find(const std::vector<std::string>& l) const { return l.empty() ? -1 : at.find(list_key(l)); }
  void learn(const std::vector<std::string>& l) { if (!l.empty()) at.add(list_key(l)); }
  static WLists of(const Lists& x) {
    WLists w;
    for (auto& l : x.v) w.learn(l);
    return w;
  }
};
// A meaning's own blade: its entities as one blade, signed by its polarity. Implied on the wire when the item's first op
// after its bounds is that.
Ins meaning_blade(const Ins& h) {
  const size_t k = std::min<size_t>((size_t)h.n[1], 62);
  return mk(BLADE_ADD, {}, {k ? (int64_t)(((1ULL << k) - 1) << 1) : 0, h.s[4].empty() ? 1 : -1, 0});
}
// The op after a meaning's head and bounds (its blade's place), or b.
size_t blade_at(const std::vector<Ins>& ops, size_t a, size_t b) {
  size_t j = a + 1;
  while (j < b && ops[j].op == BOUND) j++;
  return j;
}
// A frame token in the pool: 3 and its eight bytes.
bool packed_token(const std::string& s) { return is_frame_token(s); }
// Derived pool entries: a meaning_id the segment's own item hashes to is not written (one byte: 1); the reader computes
// it from that item. A placeholder stands for it until the segment's ops are read.
std::string placeholder(size_t k) { return std::string("\0\x01", 2) + std::to_string(k); }
bool is_placeholder(const std::string& s) { return s.size() > 2 && s[0] == 0 && s[1] == 1; }
// A meaning item's n_eff as its invariants give it, from its ops [a, b) (defined with meaning_ir below).
int64_t meaning_neff(const std::vector<Ins>& ops, size_t a, size_t b);
// A single-witness record (compact_single_witness): its witness, and the circuit of the lane it implies (-1: none).
struct Single { const Ins* wit = nullptr; int64_t lane = -1; };
// The fields of a single-witness record's witness after its strings: index, retired and flags packed in one integer.
bool single_witness_ok(const Ins& w) { return w.op == WITNESS_APPEND && w.n.size() == 9 && w.n[0] == W_BODY && w.n[2] >= 0 && w.n[7] >= 0 && w.n[8] >= 0 && w.n[8] <= 3; }
// The strings a writer has pooled, each with its slot: their bytes in one buffer, found by an open-addressing table (about
// 16 bytes a string beside its bytes, where a hash map of strings takes over 100). The same lookups as a map from string to
// slot: find, count, at, set (insert or overwrite) and size (the distinct strings).
class StrPool {
 public:
  size_t size() const { return val_.size(); }
  long find(std::string_view x) const {
    if (table_.empty()) return -1;
    for (size_t h = hash(x) & (table_.size() - 1);; h = (h + 1) & (table_.size() - 1)) {
      if (table_[h] == kEmpty) return -1;
      if (str(table_[h]) == x) return (long)val_[table_[h]];
    }
  }
  size_t count(std::string_view x) const { return find(x) >= 0 ? 1 : 0; }
  uint32_t at(std::string_view x) const { const long v = find(x); if (v < 0) { fprintf(stderr, "StrPool::at: no such string\n"); std::abort(); } return (uint32_t)v; }
  void set(std::string_view x, uint32_t v) {
    if (!table_.empty())
      for (size_t h = hash(x) & (table_.size() - 1); table_[h] != kEmpty; h = (h + 1) & (table_.size() - 1))
        if (str(table_[h]) == x) { val_[table_[h]] = v; return; }
    if (2 * (val_.size() + 1) > table_.size()) {
      table_.assign(std::max<size_t>(1024, table_.size() * 2), kEmpty);
      for (uint32_t i = 0; i < val_.size(); i++) insert(i);
    }
    off_.push_back((uint32_t)bytes_.size());
    bytes_.append(x.data(), x.size());
    val_.push_back(v);
    insert((uint32_t)val_.size() - 1);
  }
  size_t bytes() const { return bytes_.capacity() + off_.capacity() * 4 + val_.capacity() * 4 + table_.capacity() * 4; }
  std::string_view key(size_t i) const { return str((uint32_t)i); }  // the i-th string set, and its value
  uint32_t value(size_t i) const { return val_[i]; }
  template <class A> void image(A& a) { a(bytes_, off_, val_, table_); }  // its native image (src/image.cpp)

 private:
  static constexpr uint32_t kEmpty = UINT32_MAX;
  std::string bytes_;
  std::vector<uint32_t> off_, val_, table_;
  std::string_view str(uint32_t i) const {
    const size_t a = off_[i], b = i + 1 < off_.size() ? off_[i + 1] : bytes_.size();
    return std::string_view(bytes_.data() + a, b - a);
  }
  static size_t hash(std::string_view x) { return (size_t)cap::fnv64(x.data(), x.size()); }
  void insert(uint32_t i) {
    size_t h = hash(str(i)) & (table_.size() - 1);
    while (table_[h] != kEmpty) h = (h + 1) & (table_.size() - 1);
    table_[h] = i;
  }
};
// A statement table as the writer writes it: its lex tree, when writing the tree back gives its bytes (else its bytes).
struct ParsedTable { cap::Lex lx; cap::LNode root; bool ok = false; };
void parse_table(const std::string& b, ParsedTable& q) {
  cap::LParser ps(b, q.lx);
  q.ok = ps.all(q.root);
  if (q.ok) { std::string back; cap::lwrite(q.root, q.lx, back); q.ok = back == b; }
}
bool tabled(const Ins& x) {  // an op with a statement table among its operands
  const OpDef* d = def_of(x.op);
  if (strchr(d->schema, 'R')) return true;
  const char* ks = kinded(x.op) ? kind_schema(x.op, x.n[0]) : nullptr;
  return ks && strchr(ks, 'R');
}
struct Writer {
  Codec codec;                                      // how the ops are written
  StrPool slot;                                     // the pool so far: string -> slot
  size_t n = 0;                                     // its slots (a string adopted twice takes two: the first is used)
  size_t base = 0;                                  // slots before this segment
  std::vector<std::string> added;                   // the segment's own strings, in slot order
  StrPool uses;                                     // counting: each string's uses in the segment
  bool counting = true;
  Regs rg;
  cap::Out o;
  size_t sets = 0;  // register ops written
  size_t derived_entries = 0;  // meaning_ids not written
  std::unordered_set<std::string> derived;   // the segment's derived meaning_ids
  std::unordered_set<const Ins*> derivable;  // lane heads whose circuit their body gives
  WCircuits circ;                            // the circuits written so far
  WLists lists;                              // the entity lists interned so far (interned tables)
  std::unordered_map<const Ins*, size_t> circ_ref;  // lane heads written as a reference to a circuit
  std::unordered_set<const Ins*> implied;    // meaning heads whose own blade is implied
  std::unordered_map<const Ins*, Single> single;  // meaning heads written as single-witness records
  std::unordered_set<const Ins*> skip;       // ops not written: those circuits' bodies, those blades, those witnesses and lanes
  std::unordered_map<const Ins*, const ParsedTable*> parsed;  // the statement tables of the ops about to be written, parsed ahead
  size_t singles = 0, implied_lanes = 0;
  void str(const std::string& x) {
    if (counting) { const long c = uses.find(x); uses.set(x, c < 0 ? 1u : (uint32_t)c + 1); return; }
    if (!codec.tables) { o.u(slot.at(x)); return; }
    // Interned tables: a slot is 2·k; a string the pool does not have yet enters it here (odd: 1 a derived meaning_id, 3 a
    // frame token's eight bytes, 5 a packed hex string, 2·(len+3)+1 the bytes).
    const long it = slot.find(x);
    if (it >= 0) { o.u(2 * (uint64_t)it); return; }
    slot.set(x, (uint32_t)n++);
    added.push_back(x);
    if (derived.count(x)) { o.u(1); derived_entries++; }
    else if (packed_token(x)) { o.u(3); o.b += mm::unhex(x.substr(1)); }
    else if (mm::packable(x)) { o.u(5); o.u(x.size() / 2); o.b += mm::unhex(x); }
    else { o.u(2 * ((uint64_t)x.size() + 3) + 1); o.b += x; }
  }
  void reg(uint8_t op, std::string& cur, bool& has, const std::string& v) {
    if (has && cur == v) return;
    if (!counting) { o.b += (char)op; sets++; }
    str(v);
    cur = v; has = true;
  }
  void tree(const cap::LNode& n, const cap::Lex& lx) {
    switch (n.t) {
      case 'n': o.b += (char)0; return;
      case 'T': o.b += (char)1; return;
      case 'F': o.b += (char)2; return;
      case 'd': o.b += (char)3; str(lx.v[n.lex]); return;
      case 's': o.b += (char)4; str(lx.v[n.lex]); return;
      case 'a': o.b += (char)5; o.u(n.kids.size()); for (auto& k : n.kids) tree(k, lx); return;
      default: o.b += (char)6; o.u(n.kids.size()); for (size_t k = 0; k < n.kids.size(); k++) { str(lx.v[n.keys[k]]); tree(n.kids[k], lx); }
    }
  }
  // A list of k strings from x.s[si]; a meaning's entities (interned) as the index of the same list written before.
  void list(const Ins& x, size_t& si, int64_t k, bool ents) {
    if (ents && codec.tables) {
      const std::vector<std::string> l(x.s.begin() + (long)si, x.s.begin() + (long)si + k);
      const long at = lists.find(l);
      if (at >= 0) { o.u(2 * (uint64_t)at + 1); si += (size_t)k; return; }
      o.u(2 * (uint64_t)k);
      for (int64_t j = 0; j < k; j++) str(x.s[si++]);
      if (!counting) lists.learn(l);
      return;
    }
    o.u((uint64_t)k);
    for (int64_t j = 0; j < k; j++) str(x.s[si++]);
  }
  void operands(const Ins& x, const char* p, size_t& si, size_t& ni) {
    for (; *p; p++) {
      switch (*p) {
        case 's': case 'x': str(x.s[si++]); break;
        case 'G': si++; break;  // written as SET_GROUP before the op
        case 'C': si++; break;
        case 'P': si++; break;
        case 'u': o.u((uint64_t)x.n[ni++]); break;
        case 'z': o.z(x.n[ni++]); break;
        case 't': o.z(x.n[ni++] - rg.time); break;
        case 'w': if (codec.tables) o.z(x.n[ni++] - rg.seg); else o.u((uint64_t)x.n[ni++]); break;
        case 'l': if (codec.tables) { o.z(x.n[ni] - (rg.same_src(x.n[ni - 2], x.n[ni - 1]) ? rg.wline : 0)); ni++; } else o.u((uint64_t)x.n[ni++]); break;
        case 'o': if (codec.tables) { o.z(x.n[ni] - (rg.same_src(x.n[ni - 3], x.n[ni - 2]) ? rg.wend : 0)); ni++; } else o.z(x.n[ni++] - rg.off); break;
        case 'm': o.z(x.n[ni++] - rg.mask); break;
        case 'r': o.z(x.n[ni] - (x.n[0] == rg.out ? rg.mono : 0)); ni++; break;
        case 'i': o.u((uint64_t)(x.n[ni++] - rg.idx)); break;
        case '4': { const uint32_t v = (uint32_t)x.n[ni++]; for (int k = 0; k < 4; k++) o.b += (char)(v >> (8 * k) & 0xff); break; }
        case 'h': o.b += mm::unhex(x.s[si++]); break;
        case '8': { const uint64_t v = mm::u64_of(x.s[si++]); for (int k = 0; k < 8; k++) o.b += (char)(v >> (8 * k) & 0xff); break; }
        case 'D': {
          if (auto r = circ_ref.find(&x); r != circ_ref.end()) { o.u(2); o.u(r->second); si++; break; }
          if (derivable.count(&x)) { o.u(0); si++; break; }
          o.u(1);
          const uint64_t v = mm::u64_of(x.s[si++]);
          for (int k = 0; k < 8; k++) o.b += (char)(v >> (8 * k) & 0xff);
          break;
        }
        case 'c': { const std::string& c = x.s[si++]; if (mm::is_hex40(c)) { o.u(1); o.b += mm::unhex(c); } else { o.u(0); str(c); } break; }
        case 'b': o.bytes(x.b); break;
        case 'L': case 'E': list(x, si, x.n[ni++], *p == 'E'); break;
        case 'R': {
          if (auto q = parsed.find(&x); q != parsed.end()) {
            if (q->second->ok) tree(q->second->root, q->second->lx);
            else { o.b += (char)7; o.bytes(x.b); }
            break;
          }
          cap::Lex lx;
          cap::LNode root;
          cap::LParser ps(x.b, lx);
          bool tree_ok = ps.all(root);
          if (tree_ok) { std::string back; cap::lwrite(root, lx, back); tree_ok = back == x.b; }
          if (tree_ok) tree(root, lx);
          else { o.b += (char)7; o.bytes(x.b); }
          break;
        }
      }
    }
  }
  // The registers an op's schema names, set before it.
  void registers(const Ins& x, const char* p, size_t si) {
    for (; *p; p++) {
      if (*p == 'G') reg(SET_GROUP, rg.group, rg.has_group, x.s[si]);
      else if (*p == 'C') reg(SET_SCOPE, rg.scope, rg.has_scope, x.s[si]);
      else if (*p == 'P') reg(SET_PRED, rg.pred, rg.has_pred, x.s[si]);
      if (*p == 's' || *p == 'x' || *p == 'G' || *p == 'C' || *p == 'P' || *p == 'h' || *p == '8' || *p == 'D' || *p == 'c') si++;
      else if (*p == 'L' || *p == 'E') si += 0;  // a list's strings follow its count; lists never precede a register in a schema
    }
  }
  // A single-witness record: GROUP_INIT kind 4, the meaning's invariants but n_eff (ssCPssEL), then its witness: ordinal
  // (w), index·8 + 4 if retired + flags (u), the version that retired it (u, when retired), id (s), line (l), offset (o),
  // length (u), hash (4), strength (x); then, when the program rebuilds its lanes, the lane it implies (u: 0 none, k+1 the
  // k-th circuit; the lane's base is the witness's strength, its statement the witness's).
  void single_record(const Ins& h, const Single& sg) {
    const Ins& w = *sg.wit;
    reg(SET_SCOPE, rg.scope, rg.has_scope, h.s[2]);
    reg(SET_PRED, rg.pred, rg.has_pred, h.s[3]);
    const size_t keep = o.b.size();  // counting writes nothing: what it appends is cut off again (Out only appends)
    if (!counting) { o.b += (char)GROUP_INIT; o.u(G_MEANING_1); }
    size_t si = 0;
    str(h.s[0]); str(h.s[1]); str(h.s[4]); str(h.s[5]);
    si = 6;
    list(h, si, h.n[1], true);
    list(h, si, h.n[2], false);
    const Wit x = wit_of(w);
    if (codec.tables) o.z(x.ordinal - rg.seg); else o.u((uint64_t)x.ordinal);
    o.u((uint64_t)(x.index * 8 + (x.until ? 4 : 0) + x.flags));
    if (x.until) o.u((uint64_t)x.until);
    str(x.id);
    const bool same = rg.same_src(x.ordinal, x.index);
    if (codec.tables) { o.z(x.line - (same ? rg.wline : 0)); o.z(x.off - (same ? rg.wend : 0)); }
    else { o.u((uint64_t)x.line); o.z(x.off); }
    o.u((uint64_t)x.len);
    for (int k = 0; k < 4; k++) o.b += (char)((uint32_t)x.hash >> (8 * k) & 0xff);
    str(x.strength);
    if (codec.rebuild) o.u((uint64_t)(sg.lane + 1));
    if (counting) o.b.resize(keep);
    rg.after(h);
    rg.after(w);
  }
  void ins(const Ins& op) {
    if (skip.count(&op)) return;
    if (auto sg = single.find(&op); sg != single.end()) { single_record(op, sg->second); return; }
    Ins wire_kind;
    const bool imp = implied.count(&op);
    if (imp) { wire_kind = op; wire_kind.n[0] = G_MEANING_BLADE; }
    const Ins& x = imp ? wire_kind : op;
    const OpDef* d = def_of(x.op);
    const char* ks = kinded(x.op) ? kind_schema(x.op, x.n[0]) : nullptr;
    registers(x, d->schema, 0);
    if (ks) registers(x, ks, 0);
    if (!counting) o.b += (char)x.op;
    size_t si = 0, ni = 0;
    if (counting) {  // only the strings matter
      const size_t keep = o.b.size();  // not a copy of the segment so far: that made a large segment quadratic
      operands(op, d->schema, si, ni);
      if (ks) operands(op, ks, si, ni);
      o.b.resize(keep);
    } else if (imp) {
      operands(x, d->schema, si, ni);
      if (ks) operands(x, ks, si, ni);
    } else {
      operands(op, d->schema, si, ni);
      if (ks) operands(op, ks, si, ni);
    }
    rg.after(op);
  }
  // What plan and the derived ids read of each item [a, b) of a body: each reads only the item's own ops (and the pool as it
  // is before the body is written), so every item's is found at once, in one fused launch.
  struct SpanInfo {
    size_t blade_at = 0;
    bool blade = false;    // a meaning whose first op after its bounds is its own blade
    bool single = false;   // ... and whose item is a single-witness record but for the findings and fuses naming it
    bool lane = false;     // a lane whose circuit is its head's
    bool derived = false;  // a meaning_id the pool does not have and the item hashes to
  };
  std::vector<std::pair<size_t, size_t>> spans;
  std::vector<SpanInfo> info;
  void survey(const std::vector<Ins>& v) {
    spans = item_spans(v);
    info = actor::parallel_map<SpanInfo>(spans.size(), 64, [&](size_t k) {
      const size_t a = spans[k].first, b = spans[k].second;
      const Ins& h = v[a];
      SpanInfo x;
      if (is_meaning(h)) {
        x.blade_at = blade_at(v, a, b);
        x.blade = x.blade_at < b && v[x.blade_at] == meaning_blade(h);
        const size_t j = x.blade_at;
        x.single = codec.single && x.blade && j + 2 == b && single_witness_ok(v[j + 1]) && h.n.size() == 4 &&
                   h.s.size() == 6 + (size_t)h.n[1] + (size_t)h.n[2] && meaning_neff(v, a, b) == h.n[3];
      }
      x.lane = h.op == LANE && lane_circuit(v, a, b) == h.s[1];
      x.derived = derives_id(h) && !slot.count(h.s[0]) && derived_id(v, a, b) == h.s[0];
      return x;
    });
  }
  // What the segment's ops leave unwritten: a lane's body when its circuit was written before (the program's circuits
  // grow here, in op order: the reader learns them in the same order), a meaning's own blade; with compact_single_witness,
  // each single-witness meaning that no finding or fuse of the segment names is one record, and (rebuild) its lane, when
  // the segment adds it and it is exactly a circuit the program has with that witness, is implied by the record.
  void plan(const std::vector<Ins>& v) {
    circ_ref.clear();
    implied.clear();
    skip.clear();
    single.clear();
    const size_t fresh = new_region(v);
    std::unordered_set<std::string> named;  // meanings a finding or a fuse names
    if (codec.single)
      for (auto& x : v)
        if (x.op == CONFLICT_TAG || x.op == SYN_SUPERSEDE || x.op == CHK_BOUND || (x.op == SYN_FUSE && x.n[0] == F_LANE)) {
          named.insert(x.s[0]);
          if (x.op != SYN_FUSE) named.insert(x.s[1]);
        }
    std::unordered_map<std::string, const Ins*> fresh_single;  // the segment's new single-witness records, by meaning_id
    for (size_t k = 0; k < spans.size(); k++) {
      const auto& sp = spans[k];
      const Ins& h = v[sp.first];
      if (is_meaning(h)) {
        const size_t j = info[k].blade_at;
        const bool blade = info[k].blade;
        if (info[k].single && !named.count(h.s[0])) {
          single[&h] = {&v[j + 1], -1};
          skip.insert(&v[j]);
          skip.insert(&v[j + 1]);
          singles++;
          if (sp.first >= fresh) fresh_single[h.s[0]] = &h;
          continue;
        }
        if (blade) { implied.insert(&h); skip.insert(&v[j]); }
        continue;
      }
      if (h.op != LANE || !info[k].lane) continue;
      const long ci = circ.find(h.s[1]);
      if (codec.single && codec.rebuild && ci >= 0 && sp.first >= fresh) {
        auto m = fresh_single.find(h.s[0]);
        if (m != fresh_single.end()) {
          Single& sg = single[m->second];
          const std::vector<Ins> cb = circ.body_of((size_t)ci);
          bool same = sg.lane < 0 && sp.second == sp.first + cb.size() + 2 && v[sp.second - 1].op == WITNESS_REF && v[sp.second - 1].s.size() == 1 &&
                      v[sp.second - 1].s[0] == sg.wit->s[0] && h.s.size() == 3 && h.s[2] == sg.wit->s[1];
          for (size_t i = 0; same && i < cb.size(); i++) same = v[sp.first + 1 + i] == cb[i];
          if (same) {
            sg.lane = (int64_t)ci;
            for (size_t i = sp.first; i < sp.second; i++) skip.insert(&v[i]);
            implied_lanes++;
            continue;
          }
        }
      }
      if (ci < 0) { circ.learn(v, sp.first, sp.second); continue; }
      size_t refs = sp.second;  // its WITNESS_REFs must close the item: the reader puts the body back before them
      while (refs > sp.first + 1 && v[refs - 1].op == WITNESS_REF) refs--;
      bool trailing = true;
      for (size_t i = sp.first + 1; i < refs; i++) trailing = trailing && v[i].op != WITNESS_REF;
      if (!trailing || !circ.is_body((size_t)ci, v, sp.first, sp.second)) continue;  // written in full
      circ_ref[&h] = (size_t)ci;
      for (size_t i = sp.first + 1; i < refs; i++) skip.insert(&v[i]);
    }
  }
  // Format 4: the strings a segment's sources part added (its own writer's, from slot `from`), adopted in their order before
  // the rest of the segment is written: they take the next slots, as the reader appends them (a string this pool already
  // has keeps its slot, and the new one goes unused).
  void adopt(const StrPool& s, size_t from) {
    for (size_t i = from; i < s.size(); i++) {
      if (!slot.count(s.key(i))) slot.set(s.key(i), (uint32_t)n);
      n++;
    }
  }
  // A segment's body: the strings it adds to the pool (most used first), then its ops. With interned tables, its ops alone
  // (each string enters the pool where it is first used).
  std::string body(const std::vector<Ins>& v) {
    std::string b = write_body(v);
    // The segment's scratch: none of it is read once its body is written, and a long branch would carry the largest one.
    o = cap::Out();
    rg = Regs();
    std::vector<std::string>().swap(added);
    uses = StrPool();
    decltype(derived)().swap(derived);
    decltype(derivable)().swap(derivable);
    decltype(circ_ref)().swap(circ_ref);
    decltype(implied)().swap(implied);
    decltype(single)().swap(single);
    decltype(skip)().swap(skip);
    return b;
  }
  std::string write_body(const std::vector<Ins>& v) {
    survey(v);
    plan(v);
    derived.clear();
    derivable.clear();
    for (size_t k = 0; k < spans.size(); k++) {
      const Ins& h = v[spans[k].first];
      if (info[k].derived) derived.insert(h.s[0]);
      if (info[k].lane) derivable.insert(&h);
    }
    std::vector<std::pair<size_t, size_t>>().swap(spans);
    std::vector<SpanInfo>().swap(info);
    if (codec.tables) {
      base = n;
      added.clear();
      counting = false;
      o = cap::Out();
      rg = Regs();
      sets = 0;
      ins_all(v);
      return std::move(o.b);
    }
    counting = true;
    uses = StrPool();
    rg = Regs();
    o = cap::Out();
    ins_all(v);
    std::vector<std::pair<std::string_view, uint32_t>> own;  // the segment's new strings (views into uses)
    for (size_t i = 0; i < uses.size(); i++) if (!slot.count(uses.key(i))) own.push_back({uses.key(i), uses.value(i)});
    std::sort(own.begin(), own.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    base = n;
    added.clear();
    for (auto& kv : own) { slot.set(kv.first, (uint32_t)n++); added.emplace_back(kv.first); }
    own = {};
    uses = StrPool();
    counting = false;
    o = cap::Out();
    rg = Regs();
    sets = 0;
    cap::Out h;
    h.u(added.size());
    for (auto& s : added) {
      if (derived.count(s)) { h.u(1); derived_entries++; }
      else if (packed_token(s)) { h.u(3); h.b += mm::unhex(s.substr(1)); }
      else mm::pool_put(h, s);
    }
    ins_all(v);
    return h.b + o.b;
  }
  // Every op of v, in order. Writing is sequential (a string enters the pool where it is first used), but a statement
  // table's parse reads only its own bytes: the next tables are parsed ahead, a window at a time, in one fused launch, and
  // the writer only walks their trees.
  void ins_all(const std::vector<Ins>& v) {
    const size_t kAhead = 64, kWindow = (size_t)1 << 16;
    std::vector<size_t> at;
    for (size_t a = 0; a < v.size();) {
      size_t b = a;
      at.clear();
      while (b < v.size() && at.size() < kAhead && b - a < kWindow) { if (tabled(v[b])) at.push_back(b); b++; }
      std::vector<ParsedTable> ps(at.size());
      actor::parallel_for(at.size(), 1, [&](size_t s, size_t e) { for (size_t k = s; k < e; k++) parse_table(v[at[k]].b, ps[k]); });
      for (size_t k = 0; k < at.size(); k++) parsed[&v[at[k]]] = &ps[k];
      for (size_t i = a; i < b; i++) ins(v[i]);
      parsed.clear();
      a = b;
    }
  }
};

struct Reader {
  Codec codec;                    // how the ops are written (the header's)
  int version = 0;                // the header's format: 4 heads a source with its register, 1 to 3 with a capsule's head
  std::vector<std::string> pool;  // every segment's strings so far
  Regs rg;
  cap::In* in = nullptr;
  std::string why;
  size_t sets = 0, derived = 0;
  Circuits circ;         // the program's circuits so far
  Lists lists;           // its interned entity lists (interned tables)
  bool sources_only = false;  // keep only the segment's head and its sources' ops, unexpanded (load_sources)
  bool implied = false;  // the op just read is a meaning whose own blade is implied
  Single single;         // the op just read is a single-witness record: its witness (held until its item ends) and lane
  Ins single_wit;
  std::vector<size_t> pend;  // the segment's derived pool entries
  size_t circuit_refs = 0, implied_blades = 0, singles = 0, groups = 0, implied_lanes = 0, list_refs = 0, inlined = 0;
  bool str(std::string& out) {
    const uint64_t k = in->u();
    if (!in->ok) { why = "truncated segment"; return false; }
    if (!codec.tables) {
      if (k >= pool.size()) { why = "bad pool slot"; return false; }
      out = pool[k];
      return true;
    }
    if (!(k & 1)) {
      if ((k >> 1) >= pool.size()) { why = "bad pool slot"; return false; }
      out = pool[k >> 1];
      return true;
    }
    const uint64_t t = k >> 1;  // a string entering the pool here
    if (t == 0) { pend.push_back(pool.size()); out = placeholder(pool.size()); }
    else if (t == 1) {
      if (in->i + 8 > in->b.size()) { in->ok = false; why = "truncated segment"; return false; }
      out = "#" + mm::tohex(in->b.substr(in->i, 8));
      in->i += 8;
    } else {
      const uint64_t n = t == 2 ? in->u() : t - 3;
      if (!in->ok || n > in->b.size() - in->i || (t == 2 && n == 0)) { in->ok = false; why = "truncated segment"; return false; }
      out = in->b.substr(in->i, (size_t)n);
      in->i += (size_t)n;
      if (t == 2) out = mm::tohex(out);
    }
    pool.push_back(out);
    inlined++;
    return true;
  }
  bool tree(std::string& o, int depth = 0) {
    if (depth > 512) return false;
    const uint8_t t = in->byte();
    std::string x;
    switch (t) {
      case 0: o += "null"; return in->ok;
      case 1: o += "true"; return in->ok;
      case 2: o += "false"; return in->ok;
      case 3: if (!str(x)) return false; o += x; return true;
      case 4: if (!str(x)) return false; o += '"'; o += x; o += '"'; return true;
      case 5: case 6: {
        const uint64_t n = in->u();
        if (!in->ok || n > in->b.size()) return false;
        o += t == 5 ? '[' : '{';
        for (uint64_t k = 0; k < n; k++) {
          if (k) o += ',';
          if (t == 6) { if (!str(x)) return false; o += '"'; o += x; o += "\":"; }
          if (!tree(o, depth + 1)) return false;
        }
        o += t == 5 ? ']' : '}';
        return true;
      }
    }
    return false;
  }
  // A list (its count, then its slots); a meaning's entities (interned) may name a list the program interned before.
  bool list(Ins& x, bool ents) {
    std::string t;
    const uint64_t c = in->u();
    if (!in->ok) { why = "truncated segment"; return false; }
    if (ents && codec.tables) {
      if (c & 1) {
        if ((c >> 1) >= lists.v.size()) { why = "an entity list the program has not interned"; return false; }
        const auto& l = lists.v[(size_t)(c >> 1)];
        x.n.push_back((int64_t)l.size());
        for (auto& e : l) x.s.push_back(e);
        list_refs++;
        return true;
      }
      const uint64_t k = c >> 1;
      if (k > in->b.size()) { in->ok = false; why = "truncated segment"; return false; }
      std::vector<std::string> l;
      for (uint64_t j = 0; j < k; j++) { if (!str(t)) return false; l.push_back(t); }
      x.n.push_back((int64_t)k);
      for (auto& e : l) x.s.push_back(e);
      lists.learn(l);
      return true;
    }
    if (c > in->b.size()) { in->ok = false; why = "truncated segment"; return false; }
    x.n.push_back((int64_t)c);
    for (uint64_t j = 0; j < c; j++) { if (!str(t)) return false; x.s.push_back(t); }
    return true;
  }
  uint32_t raw32() {
    if (in->i + 4 > in->b.size()) { in->ok = false; return 0; }
    uint32_t v = 0;
    for (int k = 0; k < 4; k++) v |= (uint32_t)(unsigned char)in->b[in->i + k] << (8 * k);
    in->i += 4;
    return v;
  }
  bool operands(Ins& x, const char* p) {
    std::string t;
    for (; *p; p++) {
      switch (*p) {
        case 's': case 'x': if (!str(t)) return false; x.s.push_back(t); break;
        case 'G': if (!rg.has_group) { why = "an op names the group register before SET_GROUP"; return false; } x.s.push_back(rg.group); break;
        case 'C': if (!rg.has_scope) { why = "an op names the scope register before SET_SCOPE"; return false; } x.s.push_back(rg.scope); break;
        case 'P': if (!rg.has_pred) { why = "an op names the predicate register before SET_PRED"; return false; } x.s.push_back(rg.pred); break;
        case 'u': x.n.push_back((int64_t)in->u()); break;
        case 'z': x.n.push_back(in->z()); break;
        case 't': x.n.push_back(rg.time + in->z()); break;
        case 'w': x.n.push_back(codec.tables ? rg.seg + in->z() : (int64_t)in->u()); break;
        case 'l': {
          const size_t n = x.n.size();
          if (codec.tables) x.n.push_back(in->z() + (n >= 2 && rg.same_src(x.n[n - 2], x.n[n - 1]) ? rg.wline : 0));
          else x.n.push_back((int64_t)in->u());
          break;
        }
        case 'o': {
          const size_t n = x.n.size();
          if (codec.tables) x.n.push_back(in->z() + (n >= 3 && rg.same_src(x.n[n - 3], x.n[n - 2]) ? rg.wend : 0));
          else x.n.push_back(rg.off + in->z());
          break;
        }
        case 'm': x.n.push_back(rg.mask + in->z()); break;
        case 'r': { const int64_t d = in->z(); x.n.push_back(d + (!x.n.empty() && x.n[0] == rg.out ? rg.mono : 0)); break; }
        case 'i': x.n.push_back(rg.idx + (int64_t)in->u()); break;
        case '4': x.n.push_back(raw32()); break;
        case 'h': { if (in->i + 20 > in->b.size()) { in->ok = false; break; } x.s.push_back(mm::tohex(in->b.substr(in->i, 20))); in->i += 20; break; }
        case '8': {
          if (in->i + 8 > in->b.size()) { in->ok = false; break; }
          uint64_t v = 0;
          for (int k = 0; k < 8; k++) v |= (uint64_t)(unsigned char)in->b[in->i + k] << (8 * k);
          in->i += 8;
          x.s.push_back(hex16(v));
          break;
        }
        case 'D': {
          const uint64_t tag = in->u();
          if (tag == 0) { x.s.push_back(kDerivedDigest); break; }
          if (tag == 2) { const uint64_t k = in->u(); if (!in->ok || k > (uint64_t)1 << 40) { in->ok = false; break; } x.s.push_back(circuit_ref((size_t)k)); break; }  // checked once the segment is read
          if (tag != 1 || in->i + 8 > in->b.size()) { in->ok = false; break; }
          uint64_t v = 0;
          for (int k = 0; k < 8; k++) v |= (uint64_t)(unsigned char)in->b[in->i + k] << (8 * k);
          in->i += 8;
          x.s.push_back(hex16(v));
          break;
        }
        case 'c': {
          const uint64_t tag = in->u();
          if (tag == 1) { if (in->i + 20 > in->b.size()) { in->ok = false; break; } x.s.push_back(mm::tohex(in->b.substr(in->i, 20))); in->i += 20; }
          else if (tag == 0) { if (!str(t)) return false; x.s.push_back(t); }
          else { why = "bad commit operand"; return false; }
          break;
        }
        case 'b': x.b = in->bytes(); break;
        case 'L': case 'E': if (!list(x, *p == 'E')) return false; break;
        case 'R': {
          if (!in->ok || in->i >= in->b.size()) { in->ok = false; break; }
          if ((uint8_t)in->b[in->i] == 7) { in->i++; x.b = in->bytes(); break; }
          if (!tree(x.b)) { if (why.empty()) why = "bad record tree"; return false; }
          break;
        }
      }
      if (!in->ok) { why = "truncated segment"; return false; }
    }
    return true;
  }
  // A single-witness record after its kind: the meaning's head (n_eff: 0 until its item ends) and its witness.
  bool single_record(Ins& x) {
    if (!codec.single) { why = "a single-witness record in a program written group_all"; return false; }
    std::string t;
    for (int k = 0; k < 2; k++) { if (!str(t)) return false; x.s.push_back(t); }
    if (!rg.has_scope || !rg.has_pred) { why = "a single-witness record before SET_SCOPE and SET_PRED"; return false; }
    x.s.push_back(rg.scope);
    x.s.push_back(rg.pred);
    for (int k = 0; k < 2; k++) { if (!str(t)) return false; x.s.push_back(t); }
    Ins lists_of;  // the entities and extras, then moved behind the six invariants
    if (!list(lists_of, true) || !list(lists_of, false)) return false;
    for (auto& e : lists_of.s) x.s.push_back(e);
    x.n[0] = G_MEANING;
    x.n.push_back(lists_of.n[0]);
    x.n.push_back(lists_of.n[1]);
    x.n.push_back(0);
    Wit w;
    w.ordinal = codec.tables ? rg.seg + in->z() : (int64_t)in->u();
    const uint64_t pack = in->u();
    w.index = (int64_t)(pack >> 3);
    w.flags = (int64_t)(pack & 3);
    if (pack & 4) { w.until = (int64_t)in->u(); if (in->ok && w.until <= 0) { why = "a single-witness record retired at version 0"; return false; } }
    if (!str(w.id)) return false;
    const bool same = rg.same_src(w.ordinal, w.index);
    if (codec.tables) { w.line = in->z() + (same ? rg.wline : 0); w.off = in->z() + (same ? rg.wend : 0); }
    else { w.line = (int64_t)in->u(); w.off = in->z(); }
    w.len = (int64_t)in->u();
    w.hash = raw32();
    if (!str(w.strength)) return false;
    single = Single();
    if (codec.rebuild) single.lane = (int64_t)in->u() - 1;
    if (!in->ok) { why = "truncated segment"; return false; }
    single_wit = witness_op(w);
    single.wit = &single_wit;
    singles++;
    return true;
  }
  // The next canonical op (register ops are applied and skipped); false at the body's end (why empty) or on an error.
  bool ins(Ins& x) {
    for (;;) {
      if (in->i >= in->b.size()) return false;
      x = Ins();
      x.op = in->byte();
      const OpDef* d = def_of(x.op);
      if (!d) { why = "unknown opcode 0x" + hex16(x.op).substr(14); return false; }
      if (x.op == SET_GROUP || x.op == SET_SCOPE || x.op == SET_PRED) {
        std::string v;
        if (!str(v)) return false;
        (x.op == SET_GROUP ? rg.group : x.op == SET_SCOPE ? rg.scope : rg.pred) = v;
        (x.op == SET_GROUP ? rg.has_group : x.op == SET_SCOPE ? rg.has_scope : rg.has_pred) = true;
        sets++;
        continue;
      }
      if (!operands(x, d->schema)) return false;
      implied = false;
      single.wit = nullptr;
      if (kinded(x.op)) {
        if (x.op == GROUP_INIT && x.n[0] == G_MEANING_1) {
          if (!single_record(x)) return false;
          rg.after(x);
          rg.after(single_wit);
          return true;
        }
        if (x.op == GROUP_INIT && x.n[0] == G_MEANING_BLADE) { x.n[0] = G_MEANING; implied = true; }
        if (x.op == GROUP_INIT && x.n[0] == G_MEANING) groups++;
        const char* ks = kind_schema(x.op, x.n[0]);
        if (!ks) { why = std::string("unknown ") + d->name + " kind " + std::to_string(x.n[0]); return false; }
        if (x.op == GROUP_INIT && (x.n[0] == G_SOURCE || x.n[0] == G_REGISTER) && (x.n[0] == G_REGISTER) != (version >= 4))
          { why = version >= 4 ? "a capsule's head in a format " + std::to_string(version) + " program (its sources are headed by registers)" : "a source register in a format " + std::to_string(version) + " program"; return false; }
        if (!operands(x, ks)) return false;
      }
      if (is_ref(x) && ref_index(x) < rg.idx) { why = "state references out of order"; return false; }
      rg.after(x);
      return true;
    }
  }
  // A segment's body: its strings join the pool, then its ops.
  bool body(const std::string& b, std::vector<Ins>& out) {
    cap::In i(b);
    in = &i;
    rg = Regs();
    pend.clear();
    if (!codec.tables) {
      const uint64_t np = i.u();
      if (!i.ok || np > b.size()) { why = "truncated segment"; return false; }
      for (uint64_t k = 0; k < np && i.ok; k++) {
        const uint64_t l = i.u();
        if (!i.ok) break;
        if (l == 1) { pend.push_back(pool.size()); pool.push_back(placeholder(pool.size())); continue; }
        if (l == 3) {  // a frame token
          if (i.i + 8 > b.size()) { i.ok = false; break; }
          pool.push_back("#" + mm::tohex(b.substr(i.i, 8)));
          i.i += 8;
          continue;
        }
        if ((l >> 1) > b.size() - i.i) { i.ok = false; break; }
        std::string t = b.substr(i.i, (size_t)(l >> 1));
        i.i += (size_t)(l >> 1);
        pool.push_back(l & 1 ? mm::tohex(t) : t);
      }
      if (!i.ok) { why = "truncated segment"; return false; }
    }
    out.clear();
    Ins x;
    if (sources_only) {
      // Formats 1 to 3 (format 4 frames its sources apart and reads only them). Every op is read (the pool and the
      // interned lists learn every string in order, so later segments decode alike), and only the sources' are kept. Nothing is expanded: a source's ops are written in full. The meaning_ids this
      // segment derives stay placeholders in the pool; only meanings, lanes and synapses name them, and none is kept.
      bool keep = false;  // the segment's head (DIFF_BASE: not an item's) is not kept
      while (ins(x)) {
        if (is_head(x) || is_ref(x)) keep = is_head(x) && is_source(x);
        if (keep) out.push_back(std::move(x));
      }
      return why.empty();
    }
    std::vector<char> imp;
    std::vector<Single> singles_at;  // per op: a single-witness record's lane (and witness, kept below)
    std::vector<Ins> wits;
    while (ins(x)) {
      out.push_back(std::move(x));
      imp.push_back(implied || single.wit);
      Single s = single;
      if (single.wit) { s.wit = nullptr; wits.push_back(single_wit); s.lane = single.lane; singles_at.push_back(s); singles_at.back().wit = reinterpret_cast<const Ins*>(wits.size()); }
      else singles_at.push_back(Single());
    }
    if (!why.empty()) return false;
    // What the writer left out, in op order: each implied blade (and a single-witness record's witness, and n_eff); each
    // lane's derived digest (its circuit, from its body: a lane written in full defines it if the program has none) or the
    // body of the circuit it names.
    std::vector<Ins> full;
    full.reserve(out.size());
    std::vector<std::pair<size_t, int64_t>> lanes;  // single-witness records (their place in full) whose lane is implied
    size_t at = 0;
    for (auto& sp : item_spans(out)) {
      for (; at < sp.first; at++) full.push_back(std::move(out[at]));
      Ins& h = out[sp.first];
      if (imp[sp.first]) {
        const size_t j = blade_at(out, sp.first, sp.second);
        const size_t head_at = full.size();
        for (; at < j; at++) full.push_back(std::move(out[at]));
        full.push_back(meaning_blade(full[head_at]));
        implied_blades++;
        if (singles_at[sp.first].wit) {
          if (j != sp.second) { why = "a single-witness record holds more than its bounds"; return false; }
          full.push_back(wits[(size_t)reinterpret_cast<uintptr_t>(singles_at[sp.first].wit) - 1]);
          full[head_at].n[3] = meaning_neff(full, head_at, full.size());
          if (singles_at[sp.first].lane >= 0) lanes.push_back({head_at, singles_at[sp.first].lane});
        }
      } else if (h.op == LANE && h.s[1] == kDerivedDigest) {
        h.s[1] = lane_circuit(out, sp.first, sp.second);
        circ.learn(out, sp.first, sp.second);
      } else if (h.op == LANE && is_circuit_ref(h.s[1])) {
        const size_t k = (size_t)atoll(h.s[1].c_str() + 2);
        if (k >= circ.key.size()) { why = "a lane names a circuit the program has not defined"; return false; }
        for (size_t i = sp.first + 1; i < sp.second; i++)
          if (out[i].op != WITNESS_REF) { why = "a lane that names its circuit holds more than its witnesses"; return false; }
        h.s[1] = circ.key[k];
        full.push_back(std::move(h));
        for (auto& y : circ.body[k]) full.push_back(y);
        at = sp.first + 1;
        circuit_refs++;
      }
      for (; at < sp.second; at++) full.push_back(std::move(out[at]));
    }
    for (; at < out.size(); at++) full.push_back(std::move(out[at]));
    out = std::move(full);
    if (!pend.empty()) {
      // The derived entries: each the meaning_id of the one item of this segment that names it.
      std::unordered_map<std::string, std::string> to;
      for (auto& sp : item_spans(out)) {
        const Ins& h = out[sp.first];
        if (!derives_id(h) || !is_placeholder(h.s[0])) continue;
        if (to.count(h.s[0])) { why = "two items derive one meaning_id"; return false; }
        to[h.s[0]] = derived_id(out, sp.first, sp.second);
      }
      for (size_t k : pend) {
        auto it = to.find(pool[k]);
        if (it == to.end()) { why = "a derived meaning_id that no item of its segment derives"; return false; }
        pool[k] = it->second;
      }
      derived += pend.size();
      for (auto& y : out) for (auto& t : y.s) if (is_placeholder(t)) { auto it = to.find(t); if (it == to.end()) { why = "a derived meaning_id that no item of its segment derives"; return false; } t = it->second; }
      if (is_placeholder(rg.group)) rg.group = to[rg.group];
    }
    if (lanes.empty()) return true;
    // Implied lanes (rebuild): each single-witness record's lane, its circuit's body and the record's statement, among the
    // segment's new items where its key puts it.
    std::vector<std::pair<std::string, std::vector<Ins>>> add;
    for (auto& l : lanes) {
      if ((size_t)l.second >= circ.key.size()) { why = "a single-witness record implies a lane on a circuit the program has not defined"; return false; }
      const Ins& h = out[l.first];
      const Ins& w = out[l.first + (size_t)blade_at(out, l.first, out.size()) - l.first + 1];
      std::vector<Ins> it = {mk(LANE, {h.s[0], circ.key[(size_t)l.second], w.s[1]})};
      for (auto& y : circ.body[(size_t)l.second]) it.push_back(y);
      it.push_back(mk(WITNESS_REF, {w.s[0]}));
      add.push_back({key_of(it[0], 0, 0), std::move(it)});
      implied_lanes++;
    }
    std::sort(add.begin(), add.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const size_t fresh = new_region(out);
    std::vector<Ins> merged(out.begin(), out.begin() + (long)fresh);
    size_t k = 0;
    for (auto& sp : item_spans(out)) {
      if (sp.first < fresh) continue;
      const Ins& h = out[sp.first];
      const std::string key = h.op == SYN_DERIVED ? std::string("\x7f") : key_of(h, 0, 0);
      for (; k < add.size() && add[k].first < key; k++) for (auto& y : add[k].second) merged.push_back(std::move(y));
      for (size_t i = sp.first; i < sp.second; i++) merged.push_back(std::move(out[i]));
    }
    for (; k < add.size(); k++) for (auto& y : add[k].second) merged.push_back(std::move(y));
    out = std::move(merged);
    return true;
  }
};

// ---------------------------------------------------------------- the container: header and segments
void put32(std::string& o, uint32_t v) { for (int k = 0; k < 4; k++) o += (char)(v >> (8 * k) & 0xff); }
void put64(std::string& o, uint64_t v) { for (int k = 0; k < 8; k++) o += (char)(v >> (8 * k) & 0xff); }
uint32_t get32(const std::string& s, size_t a) { uint32_t v = 0; for (int k = 0; k < 4; k++) v |= (uint32_t)(unsigned char)s[a + k] << (8 * k); return v; }
uint64_t get64(const std::string& s, size_t a) { uint64_t v = 0; for (int k = 0; k < 8; k++) v |= (uint64_t)(unsigned char)s[a + k] << (8 * k); return v; }
// The header: magic, version, profile, flags and (format 3) the codec, then their CRC-32. Every segment's chain digest
// starts from the header's, so none of them can be read under other options.
std::string header(int profile, int flags, int version = kVersion, uint8_t codec = 0) {
  std::string h = "SYNP";
  h += (char)version; h += (char)profile; h += (char)flags; h += (char)(version >= 3 ? codec : 0);
  put32(h, mm::crc32(h, 8));
  return h;
}
uint64_t chain(uint64_t prev, const std::string& body) { std::string s; put64(s, prev); return fnv(s + body); }
// One segment's frame. dict: the previous bodies' tail (the DEFLATE dictionary).
std::string segment(int kind, const std::string& body, uint64_t prev, bool deflate, const std::string& dict) {
  const std::string payload = deflate ? mm::z::deflate_dict(dict, body) : body;
  cap::Out o;
  o.b += (char)0x53;
  o.b += (char)kind;
  o.u(body.size());
  o.u(payload.size());
  put64(o.b, chain(prev, body));
  o.b += payload;
  put32(o.b, mm::crc32(o.b, o.b.size()));
  return o.b;
}
// Format 4's frame: the segment's sources in a part of their own, so a reader takes them without inflating or decoding the
// rest. 'S', kind, the body's and its payload's sizes, splice (where the sources' ops stand among the others), the sources
// body's and payload's sizes, the chain digest (of the body, then the sources body), the payload, the sources payload (its
// own DEFLATE dictionary: the earlier sources bodies' tail; none when it is empty) and the CRC-32 of all of it.
uint64_t chain4(uint64_t prev, const std::string& body, const std::string& sbody) { return chain(chain(prev, body), sbody); }
// A format 4 segment from its parts as stored (payload, spayload: the bodies, deflated or not) and its chain digest.
std::string segment4_of(int kind, const std::string& body, const std::string& payload, const std::string& sbody, const std::string& spayload, size_t splice,
                        uint64_t digest) {
  cap::Out o;
  o.b += (char)0x53;
  o.b += (char)kind;
  o.u(body.size());
  o.u(payload.size());
  o.u(splice);
  o.u(sbody.size());
  o.u(spayload.size());
  put64(o.b, digest);
  o.b.reserve(o.b.size() + payload.size() + spayload.size() + 4);
  o.b += payload;
  o.b += spayload;
  put32(o.b, mm::crc32(o.b, o.b.size()));
  return o.b;
}
std::string segment4(int kind, const std::string& body, const std::string& sbody, size_t splice, uint64_t prev, bool deflate, const std::string& dict,
                     const std::string& sdict) {
  const std::string payload = deflate ? mm::z::deflate_dict(dict, body) : body;
  const std::string spayload = sbody.empty() ? std::string() : deflate ? mm::z::deflate_dict(sdict, sbody) : sbody;
  return segment4_of(kind, body, payload, sbody, spayload, splice, chain4(prev, body, sbody));
}
// ---------------------------------------------------------------- a store's directory: a key index program
// A store keeps its knowledge in shards (each a program of its own) and a directory (synprog/index): a program of profile
// KEYS whose segments are key runs. Each commit appends one run: the version it made, then each source it stored, with its
// SHA-1, the shard it went to and its bytes. Read in order, the runs give each source's latest SHA-1 and shard, each shard's
// fill and the order of the versions, without reading a shard. A run is framed as a format 4 segment (tag, kind SEG_KEYS,
// sizes, chain digest, payload, CRC-32) and deflated on its own (no dictionary), so it is read or skipped alone.
enum : uint8_t { KEYS = 2 };      // the directory's profile
enum : uint8_t { SEG_KEYS = 2 };  // its segments' kind
struct DirEntry { std::string ref, sha1; uint32_t shard = 0; uint64_t bytes = 0; };
// The chain (a run's block): every run since the chain began links to the run before it by SHA-256 and records the chain
// digest of each shard its commit added to, so the latest run's link covers every byte of every shard and every earlier run.
// A shard's chain digest is SHA-256 over its blobs in order (shard_start, shard_next in src/store.cpp). The chain's first
// block (genesis) records every shard, and links to every run written before the chain began.
struct DirShard { uint32_t shard = 0; uint64_t segs = 0; std::string digest; };  // after the commit: its segments, its chain digest (32 bytes)
struct DirBlock {
  bool has = false;      // a block of the chain (runs written before it have none)
  bool genesis = false;  // the chain's first block: it records every shard
  std::string prev;      // 32 bytes: the run before's link (genesis: SHA-256 of every earlier run's link; zeros when there is none)
  std::vector<DirShard> shards;
  std::string signer, sig;  // Ed25519: the writer's public key and its signature of the run (empty: unsigned)
};
struct DirRun {
  std::string version;
  std::vector<DirEntry> entries;
  DirBlock block;
  std::string link;  // read: SHA-256 of the run's body (what the next block's prev is)
};
// The run's body without its signature: what the signature covers.
std::string dir_content(const DirRun& r) {
  cap::Out o;
  o.bytes(r.version);
  o.u(r.entries.size());
  for (auto& e : r.entries) {
    o.bytes(e.ref);
    if (mm::is_hex40(e.sha1)) { o.u(1); o.b += mm::unhex(e.sha1); }
    else { o.u(0); o.bytes(e.sha1); }
    o.u(e.shard);
    o.u(e.bytes);
  }
  if (r.block.has) {
    o.u(r.block.genesis ? 2 : 1);
    o.b += r.block.prev;
    o.u(r.block.shards.size());
    for (auto& s : r.block.shards) { o.u(s.shard); o.u(s.segs); o.b += s.digest; }
  }
  return o.b;
}
std::string dir_body(const DirRun& r) {
  std::string b = dir_content(r);
  if (!r.block.has) return b;
  cap::Out o;
  o.u(r.block.sig.empty() ? 0 : 1);
  if (!r.block.sig.empty()) o.b += r.block.signer + r.block.sig;
  return b + o.b;
}
// What a run's signature signs.
std::string dir_signed(const DirRun& r) { return "meaning directory run\n" + crypto::sha256(dir_content(r)); }
bool dir_run_of(const std::string& body, DirRun& r) {
  cap::In in(body);
  r = DirRun();
  r.version = in.bytes();
  const uint64_t n = in.u();
  for (uint64_t k = 0; in.ok && k < n && in.i < body.size(); k++) {
    DirEntry e;
    e.ref = in.bytes();
    const uint64_t hex = in.u();
    if (hex == 1) {
      if (in.i + 20 > body.size()) return false;
      e.sha1 = mm::tohex(body.substr(in.i, 20));
      in.i += 20;
    } else e.sha1 = in.bytes();
    e.shard = (uint32_t)in.u();
    e.bytes = in.u();
    r.entries.push_back(std::move(e));
  }
  if (!in.ok || r.entries.size() != n) return false;
  if (in.i < body.size()) {
    DirBlock& b = r.block;
    const uint64_t kind = in.u();
    if (!in.ok || (kind != 1 && kind != 2) || in.i + 32 > body.size()) return false;
    b.has = true;
    b.genesis = kind == 2;
    b.prev = body.substr(in.i, 32);
    in.i += 32;
    const uint64_t m = in.u();
    for (uint64_t k = 0; in.ok && k < m; k++) {
      DirShard s;
      s.shard = (uint32_t)in.u();
      s.segs = in.u();
      if (!in.ok || in.i + 32 > body.size()) return false;
      s.digest = body.substr(in.i, 32);
      in.i += 32;
      b.shards.push_back(std::move(s));
    }
    const uint64_t signed_ = in.u();
    if (!in.ok || signed_ > 1) return false;
    if (signed_) {
      if (in.i + 96 > body.size()) return false;
      b.signer = body.substr(in.i, 32);
      b.sig = body.substr(in.i + 32, 64);
      in.i += 96;
    }
  }
  return in.ok && in.i == body.size();
}
// A genesis block's prev: SHA-256 of the links of the runs before it (zeros when there are none).
std::string genesis_prev(const std::vector<std::string>& links) {
  if (links.empty()) return std::string(32, '\0');
  std::string s;
  for (auto& l : links) s += l;
  return crypto::sha256("meaning directory genesis\n" + s);
}
// Walks a directory's frames: each run's payload (and its chain digest), checked by its CRC-32. false: not a directory.
bool dir_frames(const std::string& w, std::string& why, const std::function<bool(const std::string& payload, uint64_t blen, uint64_t digest)>& each) {
  if (w.size() < 12 || w.compare(0, 4, "SYNP") != 0 || get32(w, 8) != mm::crc32(w, 8)) { why = "not a store directory (bad header)"; return false; }
  if ((unsigned char)w[5] != KEYS || (unsigned char)w[4] != kVersion) { why = "not a store directory (profile " + std::to_string((unsigned char)w[5]) + ")"; return false; }
  for (size_t at = 12; at < w.size();) {
    const std::string n = "directory run " + std::to_string(at);
    if ((unsigned char)w[at] != 0x53 || at + 2 > w.size() || (unsigned char)w[at + 1] != SEG_KEYS) { why = n + ": bad run tag"; return false; }
    cap::In in(w, at + 2);
    const uint64_t blen = in.u(), plen = in.u(), splice = in.u(), sblen = in.u(), splen = in.u();
    if (!in.ok || splice || sblen || splen || blen > (uint64_t)256 << 20 || in.i + 8 + plen + 4 > w.size()) { why = n + ": bad run header"; return false; }
    const size_t end = in.i + 8 + (size_t)plen + 4;
    if (get32(w, end - 4) != mm::crc32(w.substr(at, end - 4 - at), end - 4 - at)) { why = n + ": checksum mismatch (CRC-32): the directory is damaged"; return false; }
    if (!each(w.substr(in.i + 8, (size_t)plen), blen, get64(w, in.i))) return false;
    at = end;
  }
  return true;
}
// Appends a run to a directory's bytes (an empty one is begun with its header).
bool dir_append(std::string& w, const DirRun& r, std::string& why) {
  if (w.empty()) w = header(KEYS, F_DEFLATE, kVersion, 0);
  uint64_t prev = fnv(w.substr(0, 12));
  if (!dir_frames(w, why, [&](const std::string&, uint64_t, uint64_t d) { prev = d; return true; })) return false;
  const std::string body = dir_body(r);
  w += segment4_of(SEG_KEYS, body, mm::z::deflate_dict(std::string(), body), std::string(), std::string(), 0, chain4(prev, body, std::string()));
  return true;
}
// Every run of a directory, in order, each inflated, its chain digest checked and decoded; then the chain: each block links
// to the run before it (a genesis to every run before it), no run after the chain began is outside it, and there is one
// genesis. The signatures are checked by whoever asks who wrote the runs (store_chain_verify), not on every read.
bool dir_read(const std::string& w, std::vector<DirRun>& runs, std::string& why) {
  runs.clear();
  if (w.empty()) return true;
  uint64_t prev = fnv(w.substr(0, 12));
  std::vector<std::string> links;
  bool chained = false;
  return dir_frames(w, why, [&](const std::string& payload, uint64_t blen, uint64_t d) {
    std::string body;
    const std::string n = "directory run " + std::to_string(runs.size() + 1);
    if (!mm::z::inflate_dict(payload, std::string(), body, (size_t)blen, why)) { why = n + ": " + why; return false; }
    if (body.size() != blen || chain4(prev, body, std::string()) != d) { why = n + ": chain digest mismatch"; return false; }
    prev = d;
    runs.emplace_back();
    DirRun& r = runs.back();
    if (!dir_run_of(body, r)) { why = n + ": bad entries"; return false; }
    r.link = crypto::sha256(body);
    if (!r.block.has) {
      if (chained) { why = n + ": outside the chain, after it began (the directory was changed)"; return false; }
    } else if (r.block.genesis) {
      if (chained) { why = n + ": a second genesis (the directory was changed)"; return false; }
      if (r.block.prev != genesis_prev(links)) { why = n + ": the chain's genesis does not link to the runs before it (the directory was changed)"; return false; }
      chained = true;
    } else {
      if (!chained) { why = n + ": a block before the chain's genesis"; return false; }
      if (r.block.prev != links.back()) { why = n + ": its link to the run before it is broken (the directory was changed)"; return false; }
    }
    links.push_back(r.link);
    return true;
  });
}
// Format 4: a segment's sources apart from its other ops. They are one run of new items (their keys sort together); splice:
// where they stood.
void split_sources(std::vector<Ins>& v, std::vector<Ins>& src, size_t& splice) {
  src.clear();
  splice = 0;
  size_t a = 1;
  while (a < v.size() && !(is_head(v[a]) && is_source(v[a]))) a++;
  if (a >= v.size()) return;
  size_t b = a + 1;
  while (b < v.size() && !is_ref(v[b]) && v[b].op != SYN_DERIVED && (!is_head(v[b]) || is_source(v[b]))) b++;
  src.assign(std::make_move_iterator(v.begin() + (long)a), std::make_move_iterator(v.begin() + (long)b));
  v.erase(v.begin() + (long)a, v.begin() + (long)b);
  splice = a;
}
// A format 4 segment's sources part holds source items only, and its other part (net; null: not read) none.
bool sources_apart(const std::vector<Ins>& src, const std::vector<Ins>* net, size_t splice, std::string& why) {
  for (size_t i = 0; i < src.size(); i++)
    if (is_ref(src[i]) || src[i].op == SYN_DERIVED || (i == 0 && !is_head(src[i])) || (is_head(src[i]) && !is_source(src[i]))) {
      why = std::string("its sources part holds ") + def_of(src[i].op)->name + ", not a source's op";
      return false;
    }
  if (net)
    for (auto& x : *net) if (is_head(x) && is_source(x)) { why = "a source outside its sources part"; return false; }
  if (!src.empty() && (splice < 1 || (net && splice > net->size()))) { why = "its sources stand outside its ops (splice " + std::to_string(splice) + ")"; return false; }
  return true;
}
// A segment: its ops (a derived segment's as the reader rebuilt them) and, for a derived segment, the ops it stores (its head,
// its sources and SYN_DERIVED).
// Format 4: sbody, the segment's sources part (its own pool and DEFLATE dictionary), and splice, where its ops stand among
// the others'.
struct Seg { int kind = 0; std::string body, sbody; uint64_t digest = 0; size_t at = 0, bytes = 0, splice = 0; std::vector<Ins> ops, stored; bool derived = false; };
struct Container {
  int version = 0, profile = 0, flags = 0;
  Codec codec;
  std::vector<Seg> segs;
  std::vector<std::string> pool;
  Circuits circ;  // the circuits and entity lists the segments defined, in the order the writer learned them
  Lists lists;
  std::vector<std::string> spool;  // format 4: the sources parts' own pool, circuits and lists
  Circuits scirc;
  Lists slists;
  size_t bytes = 0;
  size_t sets = 0, derived = 0, derived_segments = 0, circuit_refs = 0, implied_blades = 0;
  size_t singles = 0, groups = 0, implied_lanes = 0, list_refs = 0, inlined = 0, rebuilt_fuses = 0, rebuilt_kernels = 0;
};
const std::vector<Ins>& stored_ops(const Seg& s) { return s.derived ? s.stored : s.ops; }
// Rebuilds each derived segment's ops: lossless-full's from the sources the program stores, synaptic-compact's from the
// ops it stores, its fused hot paths and decision kernels rebuilt (defined with the compiler below).
bool underive(Container& c, const std::string& w, std::string& why);
bool underive_compact(Container& c, const std::string& w, std::string& why);
std::string tail(const std::string& s, size_t n) { return s.size() <= n ? s : s.substr(s.size() - n); }
// Reads and checks the whole container: the header, then each segment's length, CRC, inflation, chain digest and ops; then
// (expand) rebuilds the ops of derived segments and checks them against the digests they store. keep false: each segment's
// body and ops are dropped once read and checked (its digest, size and the reader's counts stay), so a program of any size
// is checked in the memory of its largest segment and its pool; nothing is expanded.
// each: called with every segment as it is decoded (before it is let go when !keep); false stops the read.
bool unframe(const std::string& w, Container& c, std::string& why, bool expand = true, bool keep = true,
             const std::function<bool(Seg&)>* each = nullptr, bool sources_only = false) {
  c = Container();
  if (w.size() < 4 || w.compare(0, 4, "SYNP") != 0) { why = "not a synaptic micro-program (bad magic: want \"SYNP\")"; return false; }
  if (w.size() < 12) { why = "truncated synaptic program (" + std::to_string(w.size()) + " bytes, shorter than its header)"; return false; }
  c.version = (unsigned char)w[4]; c.profile = (unsigned char)w[5]; c.flags = (unsigned char)w[6];
  if (get32(w, 8) != mm::crc32(w, 8)) { why = "header checksum mismatch: the program is damaged"; return false; }
  if (c.version < 1 || c.version > kVersion) { why = "synaptic program version " + std::to_string(c.version) + " is not supported (this build reads 1 to " + std::to_string(kVersion) + ")"; return false; }
  if (c.profile == 2) { why = "a store's directory (its key index), not a program of meanings"; return false; }
  if (c.profile > COMPACT) { why = "unknown synaptic profile " + std::to_string(c.profile); return false; }
  if (c.flags & ~F_DEFLATE || (c.version < 3 && w[7] != 0)) { why = "bad synaptic header (unknown flags)"; return false; }
  if (c.version < 3) c.codec = implied_codec(c.version, c.profile);
  else if (!Codec::of((uint8_t)w[7], c.codec)) { why = "bad synaptic header (unknown codec bits 0x" + hex16((uint8_t)w[7]).substr(14) + ")"; return false; }
  if (c.profile == LOSSLESS && c.codec.frames != FR_KEEP) { why = "bad synaptic header (a lossless-full program keeps its wording frames)"; return false; }
  if (c.profile == LOSSLESS && c.codec.rebuild && (c.codec.single || c.codec.tables)) { why = "bad synaptic header (a lossless-full program rebuilt from its sources stores no single-witness records or interned tables)"; return false; }
  uint64_t prev = fnv(w.substr(0, 12));
  std::string dict, sdict;
  const bool two = c.version >= 4;  // each segment's sources in a part of their own
  Reader rd, rs;
  rd.codec = rs.codec = c.codec;
  rd.version = rs.version = c.version;
  rd.sources_only = sources_only;
  // Where SYN_DERIVED may stand (checked once every segment is read, or as each is read when its ops are not kept).
  auto derived_ok = [&](size_t k, Seg& s) {
    for (size_t i = 0; i < s.ops.size(); i++) {
      if (s.ops[i].op != SYN_DERIVED) continue;
      const std::string n = "segment " + std::to_string(k + 1);
      if (i + 1 != s.ops.size()) { why = n + ": SYN_DERIVED does not end its segment"; return false; }
      if (c.version < 2) { why = n + ": a derived segment in a version 1 program"; return false; }
      if (c.version < 3 && c.profile != LOSSLESS) { why = n + ": a derived segment in a synaptic-compact program (only lossless-full rebuilds its ops from its sources)"; return false; }
      if (!c.codec.rebuild) { why = n + ": a derived segment in a program that writes its ops in full (derived: materialize)"; return false; }
      s.derived = true;
      c.derived_segments++;
    }
    if (c.profile == COMPACT && c.codec.rebuild) {
      // synaptic-compact rebuilds its fuses and kernels: every segment derived, none of them stored.
      const std::string n = "segment " + std::to_string(k + 1);
      if (!s.derived) { why = n + ": a synaptic-compact program that rebuilds its derived ops ends every segment with SYN_DERIVED"; return false; }
      for (auto& x : s.ops)
        if (x.op == SYN_FUSE || x.op == RM_KERNEL) { why = n + ": " + def_of(x.op)->name + " stored in a program that rebuilds its fused hot paths and kernels"; return false; }
    }
    return true;
  };
  for (size_t at = 12; at < w.size();) {
    const size_t k = c.segs.size();
    const std::string n = "segment " + std::to_string(k + 1);
    if ((unsigned char)w[at] != 0x53) { why = n + ": bad segment tag"; return false; }
    if (at + 2 > w.size()) { why = n + ": truncated segment header"; return false; }
    Seg s;
    s.at = at;
    s.kind = (unsigned char)w[at + 1];
    cap::In in(w, at + 2);
    const uint64_t blen = in.u(), plen = in.u();
    uint64_t splice = 0, sblen = 0, splen = 0;
    if (two) { splice = in.u(); sblen = in.u(); splen = in.u(); }
    if (!in.ok) { why = n + ": truncated segment header"; return false; }
    if (blen > (uint64_t)256 << 20 || plen > (uint64_t)256 << 20 || sblen > (uint64_t)256 << 20 || splen > (uint64_t)256 << 20) { why = n + ": bad segment header (a body over 256 MiB)"; return false; }
    const uint64_t end = in.i + 8 + plen + splen + 4;
    if (end > w.size()) { why = "truncated synaptic program (" + n + " needs " + std::to_string(end - at) + " bytes, " + std::to_string(w.size() - at) + " remain)"; return false; }
    if (get32(w, (size_t)end - 4) != mm::crc32(w.substr(at, (size_t)end - 4 - at), (size_t)end - 4 - at)) { why = n + ": checksum mismatch (CRC-32): the program is damaged"; return false; }
    if (s.kind > SEG_BRANCH) { why = n + ": unknown segment kind " + std::to_string(s.kind); return false; }  // after the checksum: a damaged byte says so
    const uint64_t dg = get64(w, in.i);
    const size_t p0 = in.i + 8, s0 = p0 + (size_t)plen;
    if (two && splen) {
      const std::string spayload = w.substr(s0, (size_t)splen);
      if (c.flags & F_DEFLATE) { if (!mm::z::inflate_dict(spayload, sdict, s.sbody, (size_t)sblen, why)) { why = n + ": its sources part: " + why; return false; } }
      else s.sbody = spayload;
    }
    if (s.sbody.size() != sblen) { why = n + ": its sources part has " + std::to_string(s.sbody.size()) + " of the " + std::to_string(sblen) + " bytes its header says"; return false; }
    s.splice = (size_t)splice;
    if (two && sources_only) {
      // Only the sources part: the rest is neither inflated nor decoded (the CRC-32 covers the whole frame; the chain
      // digest, which needs the rest, is checked by every full read).
      if (!rs.body(s.sbody, s.ops)) { why = n + ": its sources part: " + rs.why; return false; }
      if (!sources_apart(s.ops, nullptr, s.splice, why)) { why = n + ": " + why; return false; }
    } else {
      const std::string payload = w.substr(p0, (size_t)plen);
      if (c.flags & F_DEFLATE) { if (!mm::z::inflate_dict(payload, dict, s.body, (size_t)blen, why)) { why = n + ": " + why; return false; } }
      else s.body = payload;
      if (s.body.size() != blen) { why = n + ": its body has " + std::to_string(s.body.size()) + " of the " + std::to_string(blen) + " bytes its header says"; return false; }
      if ((two ? chain4(prev, s.body, s.sbody) : chain(prev, s.body)) != dg) { why = n + ": chain digest mismatch (the segment is not the one after its predecessor)"; return false; }
      std::vector<Ins> src;
      if (two) {  // its sources part first: the rest names the strings it added (appended to its pool) by their slots
        const size_t from = rs.pool.size();
        if (!rs.body(s.sbody, src)) { why = n + ": its sources part: " + rs.why; return false; }
        rd.pool.insert(rd.pool.end(), rs.pool.begin() + (long)from, rs.pool.end());
      }
      if (!rd.body(s.body, s.ops)) { why = n + ": " + rd.why; return false; }
      if (two) {
        if (!sources_apart(src, &s.ops, s.splice, why)) { why = n + ": " + why; return false; }
        s.ops.insert(s.ops.begin() + (long)(src.empty() ? 0 : s.splice), std::make_move_iterator(src.begin()), std::make_move_iterator(src.end()));
      }
      dict = tail(dict + s.body, kDictBytes);
    }
    s.digest = dg;
    s.bytes = (size_t)end - at;
    prev = dg;
    if (two) sdict = tail(sdict + s.sbody, kDictBytes);
    if (each && !(*each)(s)) return false;
    if (!keep) {
      if (!sources_only && !derived_ok(k, s)) return false;
      s.ops = std::vector<Ins>();
      std::string().swap(s.body);  // freed (assigning an empty string would keep the buffer, and the segment would carry it)
      std::string().swap(s.sbody);
    }
    c.segs.push_back(std::move(s));
    at = (size_t)end;
  }
  c.pool = rd.pool;
  c.spool = std::move(rs.pool);
  c.scirc = std::move(rs.circ);
  c.slists = std::move(rs.lists);
  c.sets = rd.sets + rs.sets;
  c.derived = rd.derived;
  c.circuit_refs = rd.circuit_refs;
  c.implied_blades = rd.implied_blades;
  c.singles = rd.singles;
  c.groups = rd.groups;
  c.implied_lanes = rd.implied_lanes;
  c.list_refs = rd.list_refs;
  c.inlined = rd.inlined + rs.inlined;
  c.circ = std::move(rd.circ);
  c.lists = std::move(rd.lists);
  c.bytes = w.size();
  if (keep)
    for (size_t k = 0; k < c.segs.size(); k++)
      if (!derived_ok(k, c.segs[k])) return false;
  if (!c.derived_segments || !expand || !keep) return true;
  return c.profile == LOSSLESS ? underive(c, w, why) : underive_compact(c, w, why);
}
uint64_t program_digest(const std::string& w) {  // the last segment's chain digest (the header's when there is none)
  Container c;
  std::string why;
  if (!unframe(w, c, why, false, false)) return 0;
  return c.segs.empty() ? fnv(w.substr(0, 12)) : c.segs.back().digest;
}

// ---------------------------------------------------------------- adaptive parameters
enum : int { R_DENSE = 0, R_SPARSE = 1, R_FORCED = 2 };
struct Caps { int max_dense_qubits = 14; uint64_t max_pipeline_bytes = (uint64_t)128 << 20; };
int n_eff_of(uint64_t K) {
  const uint64_t k = std::max<uint64_t>(2, K);
  int n = 0;
  while (n < 63 && (1ULL << n) < k) n++;  // ceil(log2 k)
  return std::max(2, std::min(14, n));
}
// 2^alpha·v in [0.5, 1): the binary exponent a normal f32 needs, at most 20.
int alpha_of(double v) {
  if (!(v > 0) || !std::isfinite(v)) return 0;
  int e = 0;
  std::frexp(v, &e);
  return std::min(20, std::max(0, -e));
}
int routing_of(int n_raw, uint64_t active, const Caps& caps) {
  if (n_raw > 10 && (double)active < 0.05 * std::ldexp(1.0, n_raw)) return R_SPARSE;
  return n_raw > caps.max_dense_qubits ? R_FORCED : R_DENSE;
}
// An exact decimal as the nearest double (IEEE division and multiplication by exact powers of ten round once, the same on
// every platform).
double dec_value(const cap::Dec& d) {
  static const double p10[23] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
  if (d.e >= 0 && d.e <= 22) return (double)d.m * p10[d.e];
  if (d.e < 0 && d.e >= -22) return (double)d.m / p10[-d.e];
  return strtod((std::to_string(d.m) + "e" + std::to_string(d.e)).c_str(), nullptr);
}
struct CapsuleParams { int n_raw = 0, n_eff = 2, alpha = 0, routing = R_DENSE; uint64_t active = 0; };
CapsuleParams capsule_params(const cap::MV& mv, const Caps& caps) {
  CapsuleParams p;
  p.n_raw = (int)mv.basis.size();
  p.active = mv.terms.size();
  p.n_eff = n_eff_of(p.active);
  double mx = 0;
  for (auto& t : mv.terms) mx = std::max(mx, std::fabs(dec_value(t.c)));
  p.alpha = alpha_of(mx);
  p.routing = routing_of(p.n_raw, p.active, caps);
  return p;
}


// ---------------------------------------------------------------- sources: the stored item and its derived body
// A source's sparse ECGA multivector (what synaptic-compact stores and lossless-full derives on load): BASIS, then each
// BLADE_ADD (ascending masks).
std::vector<Ins> source_blades(const cap::MV& mv, const std::string& record) {
  std::vector<Ins> v;
  cap::Lex lx;
  cap::LNode root;
  cap::LParser p(record, lx);
  const bool ok = p.all(root) && root.t == 'o';
  Ins basis = mk(BASIS);
  basis.n.push_back((int64_t)(mv.basis.empty() ? 0 : mv.basis.size() - 1));
  for (size_t i = 1; i < mv.basis.size(); i++) basis.s.push_back(mv.basis[i]);
  basis.n.push_back(mv.truncated);
  basis.n.push_back(mv.inexact);
  basis.s.push_back(ok ? cap::lexeme(cap::member(cap::member(&root, lx, "source"), lx, "hash"), lx) : "");
  v.push_back(basis);
  for (auto& t : mv.terms) v.push_back(mk(BLADE_ADD, {}, {(int64_t)t.mask, t.c.m, t.c.e}));
  return v;
}
// The statements a source's record states, as the occurrences they are (id, line, byte span, the span's hash): what a
// lossless-full program's witness ledgers are checked against, and what its citations quote.
struct Stmt {
  std::string id, section;
  int64_t line = 0, off = 0, len = 0, hash = 0;
  bool operator<(const Stmt& o) const { return std::tie(id, line, off, len, hash) < std::tie(o.id, o.line, o.off, o.len, o.hash); }
  bool operator==(const Stmt& o) const { return std::tie(id, line, off, len, hash) == std::tie(o.id, o.line, o.off, o.len, o.hash); }
};
int64_t span_hash(const std::string& source, bool has_source, int64_t off, int64_t len) {
  if (!has_source || off < 0 || len < 0 || (size_t)(off + len) > source.size()) return 0;
  return (int64_t)mm::fnv32(source.substr((size_t)off, (size_t)len));
}
std::vector<Stmt> source_statements(const std::vector<cap::Prov>& prov, const std::string& source, bool has_source) {
  std::vector<Stmt> v;
  for (auto& pv : prov) {
    Stmt s;
    s.id = pv.id; s.section = pv.section;
    s.line = atoll(pv.line.c_str()); s.off = atoll(pv.offset.c_str()); s.len = atoll(pv.length.c_str());
    s.hash = pv.offset.empty() || pv.length.empty() ? 0 : span_hash(source, has_source, s.off, s.len);
    v.push_back(s);
  }
  return v;
}
// A source version's head. Format 4 writes its register: where it is (ref, commit, time, workspace), the source's SHA-1 (zeros
// when the program is compiled from a record alone), the analyzer and schema that read it, its circuit's parameters, and the
// source's bytes and lines (the record's own count). Formats 1 to 3 wrote a capsule's head, with the record's git blob id.
const std::string kNoSha1(40, '0');
Ins source_head(const cap::Analysis& a, const std::string& commit, long long time, const std::string& sha1, const std::string& record, int version, const Caps& caps) {
  const CapsuleParams p = capsule_params(a.mv, caps);
  if (version < 4) return mk(GROUP_INIT, {a.source, commit, a.workspace, cap::git_blob_id(record), a.analyzer, a.schema}, {G_SOURCE, time, p.n_raw, p.n_eff, p.alpha, p.routing});
  Parser pr(record);
  const J r = pr.all();
  const J& src = r.at("source");
  return mk(GROUP_INIT, {a.source, commit, a.workspace, sha1, a.analyzer, a.schema},
            {G_REGISTER, time, p.n_raw, p.n_eff, p.alpha, p.routing, (int64_t)src.at("bytes").d, (int64_t)src.at("lines").d});
}
// A register's id: its place in the history and the source it read (a capsule's id was the record's).
std::string register_id(const std::string& commit, long long time, const std::string& ws, const std::string& ref, const std::string& sha1) {
  return cap::sha1_hex("register\n" + commit + "\n" + std::to_string(time) + "\n" + ws + "\n" + ref + "\n" + sha1).substr(0, 16);
}
// A source's statement table (format 4, synaptic-compact): its record without the statements' text (mm::textless_record),
// written as the record codec writes it, so it goes on the wire as a tree of pool lexemes.
std::string statement_table(const std::string& record) {
  const std::string free = textless_record(record);
  Parser p(free);
  J r = p.all();
  if (!p.ok || r.t != 'o') return free;
  // What the knowledge base never reads of a statement: its review flag, its kind (its section's) and, once it names its
  // entities by id, their display names.
  for (auto& sec : r.o) {
    if (sec.first != "claims" && sec.first != "decisions" && sec.first != "caveats" && sec.first != "removed") continue;
    for (auto& c : sec.second.a) {
      if (c.t != 'o') continue;
      const bool ids = !c.at("entity_ids").a.empty();
      c.o.erase(std::remove_if(c.o.begin(), c.o.end(), [&](const std::pair<std::string, J>& kv) {
        return kv.first == "review_needed" || kv.first == "kind" || (kv.first == "tags" && (ids || kv.second.a.empty())); }), c.o.end());
    }
  }
  const std::string t = jstr(r);
  std::string back;
  cap::Lex lx;
  cap::LNode root;
  cap::LParser ps(t, lx);
  if (ps.all(root)) { cap::lwrite(root, lx, back); return back; }
  return t;
}
// The skeleton keys of a record's statements, in the order the knowledge adds them (what a diff removed, then the claims,
// decisions and caveats): what a statement's wording frame is made of, read from its text before the text is let go.
std::vector<std::string> text_keys(const std::string& record) {
  std::vector<std::string> keys;
  Parser p(record);
  const J r = p.all();
  for (auto sec : {"removed", "claims", "decisions", "caveats"})
    for (auto& c : r.at(sec).a) {
      const J& sc = c.at("scope");
      keys.push_back(skeleton(c.at("claim").s, Scope{sc.at("time_window").s, sc.at("region").s, sc.at("environment").s, sc.at("population").s, sc.at("condition").s,
                                                     sc.at("client").s, sc.at("phase").s, sc.at("regime").s, sc.at("bottleneck").s}).key);
    }
  return keys;
}
struct Opt {
  int profile = LOSSLESS;
  bool deflate = true, answers = true, kernels = true, whatif = true;
  double threshold = 0.5, margin = 1e-3;
  size_t roots = 16;
  Caps caps;
  std::string branch;
  CodecReq codec;     // the codec options asked for (the profile's defaults otherwise)
  int version = kVersion;  // the format written: a program grows in the format it was written in
  std::string error;  // an option given a value it does not take
};
// One version as its source item (the stored form for the profile) and the record the knowledge base is built from.
// From format 4 the knowledge is the records' statement tables (no text), as a program read back without its text states it.
// prepared: what the knowledge reads of it, parsed off the caller (its statement table or record, and from format 4 its
// statements' skeleton keys), so adding it is all that runs in order.
struct CapsuleIn {
  Item item;
  std::string record, table;
  size_t json = 0, wire = 0, statements = 0;
  bool prepared = false;
  J known;
  std::vector<std::string> keys;
};
CapsuleIn capsule_in(const mm::Version& x, const Opt& opt) {
  CapsuleIn k;
  const std::string again = x.has_source && (opt.profile == LOSSLESS || x.record.empty()) ? analyze_impl(x.source, x.ref) : "";
  k.record = x.record.empty() ? again : x.record;
  const cap::Analysis a = cap::analysis_of(k.record);
  if (opt.version >= 4) k.table = statement_table(k.record);
  k.item.ops.push_back(source_head(a, x.commit, x.time, x.has_source ? cap::sha1_hex(x.source) : kNoSha1, k.record, opt.version, opt.caps));
  if (opt.profile == LOSSLESS) {
    if (x.has_source) k.item.ops.push_back(mk(SRC, {}, {}, x.source));
    if (!x.has_source || again != k.record) k.item.ops.push_back(mk(REC, {}, {}, k.record));  // re-analysis would not give its bytes
  } else {
    for (auto& y : source_blades(a.mv, k.record)) k.item.ops.push_back(std::move(y));
    if (opt.version >= 4) k.item.ops.push_back(mk(STMTS, {}, {}, k.table));
  }
  return k;
}
// A stored source item back to its source, record and blades (lossless-full: re-analysed, checked and its statements
// derived). A register (format 4) is checked by its source's SHA-1, bytes and lines; a capsule's head (formats 1 to 3) by its
// record id.
struct Rehydrated {
  std::string ref, commit, workspace, analyzer, record_id, sha1, capsule_id, source, record;  // capsule_id: the register's id (format 4)
  std::string table;  // its statement table (format 4, synaptic-compact; lossless-full: made from its record)
  long long time = 0;
  int64_t bytes = -1, lines = -1;
  bool has_source = false, has_record = false, reg = false;
  std::vector<Stmt> stmts;
};
bool rehydrate(const Item& it, Rehydrated& r, std::vector<Ins>& body, bool lossless, std::string& why) {
  const Ins& h = it.ops[0];
  r = Rehydrated();
  r.reg = is_register(h);
  r.ref = mm::unlex(h.s[0]); r.commit = h.s[1]; r.workspace = h.s[2]; r.analyzer = h.s[4]; r.time = h.n[1];
  if (r.reg) { r.sha1 = h.s[3]; r.bytes = h.n[6]; r.lines = h.n[7]; r.capsule_id = register_id(h.s[1], h.n[1], h.s[2], h.s[0], h.s[3]); }
  else { r.record_id = h.s[3]; r.capsule_id = mm::capsule_id(h.s[1], h.n[1], h.s[2], h.s[0], h.s[3]); }
  bool stored_record = false;
  body.clear();
  for (size_t j = 1; j < it.ops.size(); j++) {
    const Ins& x = it.ops[j];
    if (x.op == SRC) { r.source = x.b; r.has_source = true; }
    else if (x.op == REC) { r.record = x.b; r.has_record = stored_record = true; }
    else if (x.op == STMTS) r.table = x.b;
    else body.push_back(x);
  }
  if (!lossless) return true;
  const std::string what = (r.reg ? "register " : "capsule ") + r.capsule_id + " (" + r.ref + ")";
  if (r.reg && r.has_source && cap::sha1_hex(r.source) != r.sha1) { why = what + ": its source does not match its SHA-1"; return false; }
  if (!r.has_record && r.has_source) { r.record = analyze_impl(r.source, r.ref); r.has_record = true; }
  if (!r.has_record) { why = what + ": it has neither source nor record"; return false; }
  if (!r.reg && cap::git_blob_id(r.record) != r.record_id) {
    why = what + ": " + (stored_record ? "its record does not match its record_id" :
          "re-analysing its source does not give its record (record_id " + r.record_id + "); this build's analyzer is " + kAnalyzerVersion);
    return false;
  }
  const cap::Analysis a = cap::analysis_of(r.record);
  if (r.reg && !stored_record && a.analyzer != h.s[4]) {
    why = what + ": re-analysing its source does not give its record (it was read by analyzer " + h.s[4] + "); this build's analyzer is " + kAnalyzerVersion;
    return false;
  }
  bool same = a.source == h.s[0] && a.workspace == h.s[2] && a.analyzer == h.s[4] && a.schema == h.s[5];
  if (same && r.reg) {
    Parser pr(r.record);
    const J src = pr.all().at("source");
    same = (int64_t)src.at("bytes").d == r.bytes && (int64_t)src.at("lines").d == r.lines;
  }
  if (!same) { why = what + ": its header differs from its record"; return false; }
  body = source_blades(a.mv, r.record);
  r.stmts = source_statements(a.prov, r.source, r.has_source);
  return true;
}

// ---------------------------------------------------------------- meaning first: canonical invariants and meaning_ids
const std::set<std::string>& stop_words() {
  static actor::Lazy<const std::set<std::string>> s_;
  const std::set<std::string>& s = s_([] { return std::set<std::string>{"a", "an", "the", "is", "are", "was", "were", "be", "been", "being", "am", "of", "to", "in", "on", "for", "at", "with", "and",
                                          "or", "that", "this", "these", "those", "it", "its", "as", "from", "has", "have", "had", "there", "their", "which", "who", "whose",
                                          "then", "so", "also", "into", "onto", "we", "our", "us", "they", "them", "do", "does", "did", "currently", "now"}; });
  return s;
}
// Words that say a statement's modality (it is compared on its own): rules, proposals, hedges.
const std::set<std::string>& modal_words() {
  static actor::Lazy<const std::set<std::string>> s_;
  const std::set<std::string>& s = s_([] { return std::set<std::string>{"will", "would", "should", "could", "can", "may", "might", "must", "shall", "likely", "probably", "possibly", "perhaps", "maybe",
                                          "plan", "plans", "planned", "propose", "proposes", "proposed", "need", "needs", "required", "requires", "decision", "decided",
                                          "expect", "expected", "expects", "always", "reportedly", "apparently", "allegedly", "supposedly",
                                          "seemingly", "reported", "rumored", "likelihood"}; });
  return s;
}
// Words that say a quantity's comparator or approximation (compared in its slot), when the statement has quantities.
const std::set<std::string>& comparator_words() {
  static actor::Lazy<const std::set<std::string>> s_;
  const std::set<std::string>& s = s_([] { return std::set<std::string>{"exceed", "exceeds", "exceeded", "exceeding", "most", "least", "under", "over", "above", "below", "up", "more", "less", "than",
                                          "maximum", "minimum", "max", "min", "within", "beyond", "greater", "lower", "higher", "fewer", "equal", "equals", "around",
                                          "about", "approximately", "roughly", "nearly", "almost", "only", "limit", "cap", "capped", "budget", "stay", "stays", "keep"}; });
  return s;
}
std::string stem(const std::string& w) {
  const size_t n = w.size();
  auto ends = [&](const char* x) { const size_t k = strlen(x); return n > k && w.compare(n - k, k, x) == 0; };
  if (n > 4 && ends("ies")) return w.substr(0, n - 3) + "y";
  if (n > 4 && (ends("sses") || ends("xes") || ends("ches") || ends("shes"))) return w.substr(0, n - 2);
  if (n > 3 && w[n - 1] == 's' && w[n - 2] != 's' && w[n - 2] != 'u' && w[n - 2] != 'i') return w.substr(0, n - 1);
  return w;
}
std::string join_with(const std::vector<std::string>& v, const char* sep) { std::string o; for (size_t i = 0; i < v.size(); i++) { if (i) o += sep; o += v[i]; } return o; }
// The canonical scope: its keys in a fixed order, the empty ones left out.
std::vector<std::string> scope_keys(const Scope& s) {
  std::vector<std::string> v;
  const std::pair<const char*, const std::string*> ks[] = {{"time", &s.time}, {"region", &s.region}, {"env", &s.env}, {"client", &s.client}, {"pop", &s.pop},
                                                           {"cond", &s.cond}, {"phase", &s.phase}, {"regime", &s.regime}, {"bottleneck", &s.bottleneck}};
  for (auto& k : ks) if (!k.second->empty()) v.push_back(std::string(k.first) + "=" + *k.second);
  return v;
}
struct MeaningIR {
  std::string kind, cs, frame, neg, modality;  // cs: context and canonical scope
  std::vector<std::string> ents, extras, scope;
  std::vector<std::array<std::string, 6>> qty;  // about, comparator, statistic, base value, base unit, flags
  std::string id;                                // SHA-1 of the invariants (40 hex)
  int n_eff = 2;
};
std::string ir_text(const MeaningIR& m) {
  std::vector<std::string> q;
  for (auto& x : m.qty) q.push_back(x[0] + "," + x[1] + "," + x[2] + "," + x[3] + "," + x[4] + "," + x[5]);
  return "meaning/2\n" + m.kind + "\n" + m.cs + "\n" + frame_key(m.frame) + "\n" + m.neg + "\n" + m.modality + "\n" + join_with(m.ents, "\x1f") + "\n" + join_with(q, "\x1f") + "\n" + join_with(m.extras, "\x1f");
}
// The entity an n-gram of normalized words names in a context: an alias of one, or the base of exactly one typed entity.
const std::string* entity_named(const KB& kb, const std::string& ctx, const std::string& g) {
  auto it = kb.canon.find(ck(ctx, g));
  if (it != kb.canon.end()) return &it->second;
  auto t = kb.typed_bases.find(ck(ctx, g));
  if (t != kb.typed_bases.end() && t->second.size() == 1) return &*t->second.begin();
  return nullptr;
}
// The wording frame: the reasoner's same-wording skeleton (scope, time and negation words out, numbers masked), entity
// mentions as their canonical names, then modal, comparator, quantity and function words out and the rest stemmed. It reads
// the statement's words, so a program fixes it when it compiles the statement's version (Fact::fr): a later commit's
// entities do not re-read an earlier statement, and a program grown from its own statement tables, without the text, is the
// program compiled from the text.
// key: the skeleton key of the statement's text, for a statement read without it.
std::string wording_frame(const KB& kb, const Fact& f, const std::string* key = nullptr) {
  Skel own;  // the reasoner's, when its conflict scan has made it (the same words: a skeleton is its text's and scope's)
  const std::string& k = key ? *key : (f.sk_ok ? f.sk : (own = skel_of(f))).key;
  std::vector<std::string> w;
  for (size_t a = 0, e; a < k.size(); a = e + 1) { e = k.find(' ', a); if (e == std::string::npos) e = k.size(); if (e > a) w.push_back(k.substr(a, e - a)); }
  std::set<std::string> qwords;
  for (auto& q : f.qty) for (auto& x : words(q.text)) qwords.insert(x);
  // Entity mentions become their places in the statement's sorted entities (@0, @1): the frame is a template that the
  // same wording about other entities shares; an entity it names that the statement does not list keeps its name.
  const std::set<std::string> es(f.ents.begin(), f.ents.end());
  const std::vector<std::string> ents(es.begin(), es.end());
  auto place = [&](const std::string& e) {
    auto it = std::lower_bound(ents.begin(), ents.end(), e);
    return it != ents.end() && *it == e ? "@" + std::to_string(it - ents.begin()) : "@" + e;
  };
  std::vector<std::string> toks;
  std::set<std::string> named;
  std::vector<std::string> ww;
  for (auto& x : w) if (!is_version(x)) ww.push_back(x);
  for (size_t i = 0; i < ww.size();) {
    size_t took = 0;
    for (size_t n = std::min<size_t>(6, ww.size() - i); n >= 1 && !took; n--) {
      std::string g;
      for (size_t k = 0; k < n; k++) g += (k ? " " : "") + ww[i + k];
      if (g.find('#') != std::string::npos) continue;
      if (const std::string* e = entity_named(kb, f.ctx, g)) { toks.push_back(place(*e)); named.insert(*e); took = n; }
    }
    if (took) { i += took; continue; }
    const std::string& x = ww[i++];
    if (x == "#" || stop_words().count(x) || modal_words().count(x) || qwords.count(x)) continue;
    if (!f.qty.empty() && comparator_words().count(x)) continue;
    if (f.negation == "no_longer" && (x == "longer" || x == "anymore")) continue;
    toks.push_back(stem(x));
  }
  if (named.size() < 2) std::sort(toks.begin(), toks.end());  // roles only between two or more entities
  return join_with(toks, " ");
}
MeaningIR meaning_ir(const KB& kb, const Fact& f) {
  MeaningIR m;
  m.kind = f.kind;
  m.scope = scope_keys(f.scope);
  m.cs = f.ctx + "|" + join_with(m.scope, ";");
  m.neg = f.negation;
  m.modality = f.modality;
  const std::set<std::string> es(f.ents.begin(), f.ents.end());
  m.ents.assign(es.begin(), es.end());
  m.frame = f.fr.empty() ? wording_frame(kb, f) : f.fr;
  for (auto& q : f.qty) m.qty.push_back({q.about, q.cmp, q.stat, dbl(q.base), q.base_unit, std::to_string((q.approx ? 1 : 0) | (q.delta ? 2 : 0))});
  std::sort(m.qty.begin(), m.qty.end());
  if (f.budget) m.extras.push_back("budget:" + f.budget->kind + "," + f.budget->metric + "," + f.budget->stat + "," + (f.budget->margin >= 0 ? dbl(f.budget->margin) : ""));
  if (f.tradeoff) {
    std::vector<std::string> o = f.tradeoff->opts, a = f.tradeoff->affects;
    std::sort(o.begin(), o.end()); std::sort(a.begin(), a.end());
    m.extras.push_back("tradeoff:" + join_with(o, "+") + "," + f.tradeoff->fidelity + "," + f.tradeoff->basis + "," + join_with(a, "+") + "," + f.tradeoff->interaction);
  }
  if (f.evidence) m.extras.push_back("evidence:" + f.evidence->kind + "," + f.evidence->claim + "," + f.evidence->name);
  for (auto& s : f.standards) m.extras.push_back("standard:" + s);
  for (auto& a : f.actors) m.extras.push_back("actor:" + a.role + ":" + a.name);
  std::sort(m.extras.begin(), m.extras.end());
  m.extras.erase(std::unique(m.extras.begin(), m.extras.end()), m.extras.end());
  m.n_eff = n_eff_of(m.ents.size() + m.qty.size() + m.scope.size() + 1);
  m.id = cap::sha1_hex(ir_text(m));
  return m;
}
// The same invariants read back from a GROUP_INIT (kind meaning) and its BOUNDs: what the VM rehashes.
MeaningIR ir_of(const Item& it) {
  const Ins& h = it.ops[0];
  MeaningIR m;
  m.id = h.s[0]; m.kind = h.s[1]; m.cs = h.s[2]; m.frame = h.s[3]; m.neg = h.s[4]; m.modality = h.s[5];
  const size_t ne = (size_t)h.n[1], nx = (size_t)h.n[2];
  for (size_t i = 0; i < ne; i++) m.ents.push_back(h.s[6 + i]);
  for (size_t i = 0; i < nx; i++) m.extras.push_back(h.s[6 + ne + i]);
  m.n_eff = (int)h.n[3];
  for (size_t j = 1; j < it.ops.size(); j++)
    if (it.ops[j].op == BOUND) { const Ins& b = it.ops[j]; m.qty.push_back({b.s[0], b.s[1], b.s[2], b.s[3], b.s[4], std::to_string(b.n[0])}); }
  const size_t bar = m.cs.find('|');
  const std::string sc = bar == std::string::npos ? "" : m.cs.substr(bar + 1);
  for (size_t a = 0, e; a < sc.size(); a = e + 1) { e = sc.find(';', a); if (e == std::string::npos) e = sc.size(); if (e > a) m.scope.push_back(sc.substr(a, e - a)); }
  return m;
}
int64_t meaning_neff(const std::vector<Ins>& ops, size_t a, size_t b) {
  const Ins& h = ops[a];
  if (h.n.size() < 4 || h.s.size() != 6 + (size_t)h.n[1] + (size_t)h.n[2]) return -1;
  Item it;
  it.ops.assign(ops.begin() + (long)a, ops.begin() + (long)b);
  const MeaningIR m = ir_of(it);
  return n_eff_of(m.ents.size() + m.qty.size() + m.scope.size() + 1);
}
std::string relation_ir(const Edge& e) {
  std::vector<std::string> mt = e.match;
  std::sort(mt.begin(), mt.end());
  return "relation/1\n" + e.ctx + "\n" + e.subj + "\n" + e.pred + "\n" + e.obj + "\n" + e.negation + "\n" + e.modality + "\n" + join_with(mt, "\x1f");
}
std::string relation_ir(const Ins& h) {  // from a SYN_LINK
  std::vector<std::string> mt(h.s.begin() + 7, h.s.begin() + 7 + h.n[0]);
  return "relation/1\n" + h.s[4] + "\n" + h.s[2] + "\n" + h.s[1] + "\n" + h.s[3] + "\n" + h.s[5] + "\n" + h.s[6] + "\n" + join_with(mt, "\x1f");
}
std::string derived_id(const std::vector<Ins>& ops, size_t a, size_t b) {
  const Ins& h = ops[a];
  if (is_meaning(h)) {
    if (h.n.size() < 4 || h.s.size() != 6 + (size_t)h.n[1] + (size_t)h.n[2]) return "";
    Item it;
    it.ops.assign(ops.begin() + (long)a, ops.begin() + (long)b);
    return cap::sha1_hex(ir_text(ir_of(it)));
  }
  if (h.op == SYN_LINK && !h.n.empty() && h.s.size() == 7 + (size_t)h.n[0]) return cap::sha1_hex(relation_ir(h));
  return "";
}
// Two different invariants with one SHA-1 meaning_id: never seen, and never merged. The engine is built without exceptions
// (wasm), so this stops it rather than group two meanings.
[[noreturn]] void collision(const std::string& id) {
  fprintf(stderr, "meaning_id collision: %s\n", id.c_str());
  std::abort();
}
// The features two meanings of one family (context, entities, frame) are compared on for related_to.
std::set<std::string> features(const MeaningIR& m) {
  std::set<std::string> f(m.scope.begin(), m.scope.end());
  for (auto& q : m.qty) f.insert("qty:" + q[0] + "," + q[1] + "," + q[2] + "," + q[3] + "," + q[4] + "," + q[5]);
  f.insert("neg:" + m.neg); f.insert("mod:" + m.modality); f.insert("kind:" + m.kind);
  for (auto& x : m.extras) f.insert(x);
  return f;
}
std::string family_of_ir(const MeaningIR& m) { return m.cs.substr(0, m.cs.find('|')) + "\x1f" + join_with(m.ents, "\x1e") + "\x1f" + frame_key(m.frame); }

// ---------------------------------------------------------------- witnesses: where each occurrence is
// A version's place in the program (the commit's ordinal, its place in that commit) and its source bytes.
struct Loc { int64_t ordinal = 0, index = 0; const std::string* source = nullptr; bool has_source = false; };
Wit occurrence(const std::string& id, const std::string& prov, const Loc& l, const std::string& strength, int64_t flags) {
  Wit w;
  w.ordinal = l.ordinal; w.index = l.index; w.id = id; w.strength = strength; w.flags = flags;
  Parser p(prov);
  const J j = p.all();
  w.line = (int64_t)j.at("line").d; w.off = (int64_t)j.at("offset").d; w.len = (int64_t)j.at("length").d;
  w.hash = l.source ? span_hash(*l.source, l.has_source, w.off, w.len) : 0;
  return w;
}
Wit occurrence(const std::string& id, const ProvRef& prov, const Loc& l, const std::string& strength, int64_t flags) {
  Wit w;
  w.ordinal = l.ordinal; w.index = l.index; w.id = id; w.strength = strength; w.flags = flags;
  w.line = (int64_t)prov.line; w.off = (int64_t)prov.offset; w.len = (int64_t)prov.length;
  w.hash = l.source ? span_hash(*l.source, l.has_source, w.off, w.len) : 0;
  return w;
}
// The ledgers' static parts, one per fact and edge of the knowledge (a version's facts are numbered when it is added). Only
// what needs the source is kept (the span: its line, offset, length and hash); the rest is the fact's or edge's, read when a
// witness is made (none of it changes once added).
struct Ledger {
  struct Span { int64_t hash = 0, off = 0; int32_t line = 0, len = 0; };
  std::vector<Span> facts, edges;
  std::map<long, Loc> at;  // version (KB seq) -> where it is
  static Span span_of(const Wit& w) { return {w.hash, w.off, (int32_t)w.line, (int32_t)w.len}; }
  Wit wit(const std::string& id, const Span& s, long seq, const std::string& strength, int64_t flags) const {
    Wit w;
    auto l = at.find(seq);
    if (l != at.end()) { w.ordinal = l->second.ordinal; w.index = l->second.index; }
    w.id = id; w.strength = strength; w.flags = flags;
    w.line = s.line; w.off = s.off; w.len = s.len; w.hash = s.hash;
    return w;
  }
  Wit fact(const KB& kb, size_t i) const { const Fact& f = kb.facts[i]; return wit(f.id, facts[i], f.seq, dbl(f.conf), f.status == "removed" ? WF_REMOVED : 0); }
  Wit edge(const KB& kb, size_t i) const { const Edge& e = kb.edges[i]; return wit(e.id, edges[i], e.seq, dbl(e.weight), e.direction == "reverse" ? WF_REVERSE : 0); }
  // The occurrences of the versions added since the last call (their sources must still be alive).
  void grow(const KB& kb) {
    for (size_t i = facts.size(); i < kb.facts.size(); i++) {
      const Fact& f = kb.facts[i];
      facts.push_back(span_of(occurrence(f.id, f.prov, at[f.seq], "", 0)));  // the statement's span, as its provenance numbers it
    }
    for (size_t i = edges.size(); i < kb.edges.size(); i++) {
      const Edge& e = kb.edges[i];
      edges.push_back(span_of(occurrence(e.id, e.prov, at[e.seq], "", 0)));
    }
    for (auto& kv : at) kv.second.source = nullptr;
  }
};

// ---------------------------------------------------------------- the network at one commit (on g_kb)
// Meaning ids by statement (and relation) id: a statement id names its source and text, so the same id in two versions is
// the same occurrence restated; the latest occurrence's meaning stands for the id in the reasoner's findings.
// The meaning network's ids, as reasoning_items reads them: each meaning group's id, each fact's group, each relation's id,
// and the statement ids they answer for (an edge's over a fact's with the same id, a later fact's over an earlier one's),
// found by a hash of the id and checked against the statement itself, so no id is held twice.
struct Meanings {
  const KB* kb = nullptr;
  std::vector<std::string> ids;  // group -> meaning_id
  std::vector<uint32_t> fact;    // fact index -> group
  std::vector<std::string> edge; // edge index -> relation id
  std::vector<std::pair<uint64_t, uint32_t>> fact_ids, edge_ids;  // (hash of the statement id, index), sorted
  const std::string& of_fact(size_t i) const { return ids[fact[i]]; }
};
uint64_t id_hash(const std::string& s) { return cap::fnv64(s.data(), s.size()); }
std::string mid_of(const Meanings& m, const std::string& id) {
  const uint64_t h = id_hash(id);
  auto last = [&](const std::vector<std::pair<uint64_t, uint32_t>>& v, auto same) -> long {
    auto e = std::upper_bound(v.begin(), v.end(), std::make_pair(h, UINT32_MAX));
    for (auto it = e; it != v.begin();) { --it; if (it->first != h) break; if (same(it->second)) return (long)it->second; }
    return -1;
  };
  const long e = last(m.edge_ids, [&](uint32_t i) { return m.kb->edges[i].id == id; });
  if (e >= 0) return m.edge[(size_t)e];
  const long f = last(m.fact_ids, [&](uint32_t i) { return m.kb->facts[i].id == id; });
  if (f >= 0) return m.of_fact((size_t)f);
  return cap::sha1_hex("unmapped/1\n" + id);
}
struct Reasoning {
  std::vector<std::string> roots;
};
// Where items go as they are made (a grower digests each one as it comes, keeping few whole).
using Emit = std::function<void(Item&&)>;
// A meaning_id's 40 hex digits as 20 bytes (the same order: hex digits sort as their bytes do).
using Mid = std::array<uint8_t, 20>;
Mid mid_bytes(const std::string& hex) {
  Mid m{};
  auto nib = [](char c) { return (uint8_t)(c <= '9' ? c - '0' : c - 'a' + 10); };
  for (size_t i = 0; i < 20 && 2 * i + 1 < hex.size(); i++) m[i] = (uint8_t)(nib(hex[2 * i]) << 4 | nib(hex[2 * i + 1]));
  return m;
}
Mid mid_bytes(std::string_view hex) { return mid_bytes(std::string(hex)); }
struct MidHash { size_t operator()(const Mid& m) const { uint64_t x; memcpy(&x, m.data(), 8); return (size_t)x; } };

// ---------------------------------------------------------------- reasoning that follows the commit
// A commit's reasoning makes every meaning group and lane again, though most are as the last commit made them. A grower
// keeps, beside each one's digest, a fingerprint of what it is made from: a group's invariants and, for each of its
// statements, everything its witness reads (its place, span, confidence, status and until); a lane's first statement's
// circuit and the statements that share it. One whose fingerprint is the last commit's is carried: its digest, its counts
// and (a lane) its Hebbian pass are taken from what was kept, and it is not made. Only the others are made, so the
// segment is byte for byte the one the whole reasoning writes (g_follow false makes every item, as a check).
bool g_follow = true;
std::atomic<size_t> g_carried_groups{0}, g_carried_lanes{0}, g_made_groups{0}, g_made_lanes{0};  // over every commit (checks read them)
// Commits whose conflict scan went on from the last commit's buckets, and those that had none to go on from (followed only).
std::atomic<size_t> g_scans_followed{0}, g_scans_whole{0};
struct GroupMemo {  // a meaning group: 48 bytes, no padding (an image copies them as they lie)
  uint64_t fp_a = 0, fp_b = 0;    // the fingerprint of what it is made from
  uint64_t fam_a = 0, fam_b = 0;  // its family's digest (related_to)
  uint32_t w = 0, cur = 0;        // its witnesses, the current ones
  uint32_t corr = 0, pad = 0;     // 1: its witnesses are in more than one source
};
struct LaneMemo {  // a lane: 48 bytes, no padding
  uint64_t fp_a = 0, fp_b = 0;  // the fingerprint of what it is made from
  uint64_t sig = 0;             // its circuit's signature (the Hebbian counts')
  double m = 0;                 // its classical product: m·2^e
  int32_t e = 0;
  uint32_t n = 0;               // the statements that share it
  uint32_t nrs = 0;             // its factors
  uint32_t cat = 0;             // 1: its confidence and factors are all 0 or 1
};
// What a grower keeps of its last commit: one memo per row of its digests' "3G" and "9L" ranges, in key order (ok false:
// none; the next commit makes every item and keeps them).
struct Follow {
  bool ok = false;
  std::vector<GroupMemo> groups;
  std::vector<LaneMemo> lanes;
};
// One commit's reasoning that follows it: the last commit's groups (by meaning_id) and lanes (in key order), each with its
// row in the last commit's digests and its memo; where a carried one goes; and, made by the reasoning, the memos of this
// commit's groups (in meaning_id order) and lanes (in key order).
struct FollowIn {
  struct OldGroup { Mid mid; long row; const GroupMemo* m; };
  struct OldLane { std::string_view key; long row; const LaneMemo* m; };
  std::vector<OldGroup> groups;  // sorted by mid
  std::vector<OldLane> lanes;    // in key order
  std::function<void()> sync;  // hands over the items made so far (the view holds the findings and what-ifs after it)
  // Carried items, in bulk: their rows and memos (a lane's flagged: in an open conflict or a what-if finding).
  std::function<void(const std::vector<long>&, const std::vector<const GroupMemo*>&)> carry_groups;
  std::function<void(const std::vector<long>&, const std::vector<const LaneMemo*>&, const std::vector<char>&)> carry_lanes;
  const std::set<std::string>* open_ids = nullptr;
  const std::set<std::string>* whatif_ids = nullptr;
  std::function<const std::string*(const std::string&)> src_name;  // a source's name by its key
  std::vector<Mid> group_mids;
  std::vector<GroupMemo> group_memos;
  std::vector<LaneMemo> lane_memos;
  size_t carried_groups = 0, carried_lanes = 0;
};
std::string source_key(int64_t ordinal, int64_t index);  // below: where a witness points
bool categorical(double x);                               // below: a confidence or factor that is 0 or 1
// A lane's signature: its circuit, the statements sharing it aside (the Hebbian counts compare it from commit to commit).
uint64_t lane_sig(const Item& it) {
  uint64_t sig = 1469598103934665603ULL;
  for (auto& x : it.ops) if (x.op != WITNESS_REF) sig = (sig ^ mm::dif::hash(x)) * 1099511628211ULL;
  return sig;
}
// The somata and synapses of the knowledge in kb: entities, meaning groups with their ledgers, relations, related_to.
// A fact's invariants are made a block at a time and dropped: the first pass keeps each fact's group (and a digest of the
// group's invariants, to tell a meaning_id collision); a group's item is made again from its first fact, a block at a time,
// in meaning_id order; a family with more than one meaning is read again from its members.
// fo (a grower's commit): a group whose fingerprint is the last commit's is carried, not made; every group's memo is kept.
Meanings meaning_items(const KB& kb, const Ledger& led, const Emit& v, FollowIn* fo = nullptr) {
  Meanings M;
  M.kb = &kb;
  for (auto& kv : kb.ent_ctx) {
    auto t = kb.types.find(kv.first);
    Item it; it.ops.push_back(mk(GROUP_INIT, {kv.first, kv.second, t == kb.types.end() ? "" : t->second}, {G_ENTITY}));
    v(std::move(it));
  }
  const size_t nf = kb.facts.size(), kBlock = 4096;
  struct Seen { Mid id; std::pair<uint64_t, uint64_t> inv; };  // a fact's meaning_id and the digest of its invariants
  std::unordered_map<Mid, uint32_t, MidHash> group;
  std::vector<uint32_t> first;                               // group -> its first fact
  std::vector<std::pair<uint64_t, uint64_t>> inv;            // group -> its invariants' digest
  M.fact.resize(nf);
  for (size_t b = 0; b < nf; b += kBlock) {
    const size_t e = std::min(nf, b + kBlock);
    const std::vector<Seen> seen = actor::parallel_map<Seen>(e - b, 16, [&](size_t k) {
      const MeaningIR m = meaning_ir(kb, kb.facts[b + k]);
      H128 h; h.str(ir_text(m)); h.str(m.frame);
      return Seen{mid_bytes(m.id), h.get()};
    });
    for (size_t k = 0; k < seen.size(); k++) {
      auto it = group.emplace(seen[k].id, (uint32_t)first.size());
      if (it.second) { first.push_back((uint32_t)(b + k)); inv.push_back(seen[k].inv); }
      else if (inv[it.first->second] != seen[k].inv) collision(meaning_ir(kb, kb.facts[b + k]).id);
      M.fact[b + k] = it.first->second;
    }
  }
  const size_t ng = first.size();
  std::vector<uint32_t> order(ng);  // groups in meaning_id order
  {
    std::vector<std::pair<Mid, uint32_t>> by;
    by.reserve(ng);
    for (auto& kv : group) by.push_back(kv);
    std::unordered_map<Mid, uint32_t, MidHash>().swap(group);
    std::sort(by.begin(), by.end());
    for (size_t i = 0; i < ng; i++) order[i] = by[i].second;
    if (fo) { fo->group_mids.resize(ng); for (size_t i = 0; i < ng; i++) fo->group_mids[i] = by[i].first; }
  }
  if (!fo) std::vector<std::pair<uint64_t, uint64_t>>().swap(inv);
  // Each group's facts, in fact order: off[g] .. off[g + 1] in members.
  std::vector<uint32_t> off(ng + 1, 0), members(nf);
  for (size_t i = 0; i < nf; i++) off[M.fact[i] + 1]++;
  for (size_t g = 0; g < ng; g++) off[g + 1] += off[g];
  {
    std::vector<uint32_t> at(off.begin(), off.end() - 1);
    for (size_t i = 0; i < nf; i++) members[at[M.fact[i]]++] = (uint32_t)i;
  }
  auto witnesses = [&](size_t g) { return (size_t)(off[g + 1] - off[g]); };
  M.ids.resize(ng);
  struct Fam { std::pair<uint64_t, uint64_t> h; uint32_t group; };  // a meaning's family, as a digest of its key
  std::vector<Fam> fams;
  fams.reserve(ng);
  // Following the commit: each group's fingerprint (in meaning_id order), and its row and memo in the last commit's, if
  // it had the group (both lists are in meaning_id order).
  std::vector<std::pair<uint64_t, uint64_t>> fps;
  std::vector<const FollowIn::OldGroup*> was;
  if (fo) {
    fps.resize(ng);
    actor::parallel_for(ng, 256, [&](size_t b, size_t e) {
      for (size_t k = b; k < e; k++) {
        const uint32_t g = order[k];
        H128 h;
        h.num(inv[g].first); h.num(inv[g].second);
        h.num(off[g + 1] - off[g]);
        for (size_t j = off[g]; j < off[g + 1]; j++) {
          const size_t i = members[j];
          const Fact& f = kb.facts[i];
          const Ledger::Span& sp = led.facts[i];
          auto at = led.at.find(f.seq);
          uint64_t conf;
          memcpy(&conf, &f.conf, 8);
          h.num(i); h.str(f.id);
          h.num((uint64_t)sp.hash); h.num((uint64_t)sp.off); h.num((uint64_t)(int64_t)sp.line); h.num((uint64_t)(int64_t)sp.len);
          h.num((uint64_t)f.seq);
          h.num(at == led.at.end() ? 0 : 1);
          if (at != led.at.end()) { h.num((uint64_t)at->second.ordinal); h.num((uint64_t)at->second.index); }
          h.num(conf); h.num(f.status == "removed" ? 1 : 0);
          h.num((uint64_t)(f.current ? 0 : (int64_t)f.until));
        }
        fps[k] = h.get();
      }
    });
    std::vector<std::pair<uint64_t, uint64_t>>().swap(inv);
    was.assign(ng, nullptr);
    for (size_t k = 0, j = 0; k < ng && j < fo->groups.size();) {
      const Mid& a = fo->group_mids[k];
      const Mid& b = fo->groups[j].mid;
      if (a < b) k++;
      else if (b < a) j++;
      else { was[k] = &fo->groups[j]; k++; j++; }
    }
    fo->group_memos.assign(ng, GroupMemo());
  }
  auto carried = [&](size_t k) { return fo && was[k] && was[k]->m->fp_a == fps[k].first && was[k]->m->fp_b == fps[k].second; };
  struct Made { Item it; std::pair<uint64_t, uint64_t> fam; GroupMemo gm; std::string id; };
  std::vector<long> carry_rows;
  std::vector<const GroupMemo*> carry_memos;
  for (size_t b = 0; b < ng; b += kBlock) {
    const size_t e = std::min(ng, b + kBlock);
    std::vector<Made> made = actor::parallel_map<Made>(e - b, 16, [&](size_t k) {
      if (carried(b + k)) {  // its meaning_id, from its 20 bytes
        static const char* const hx = "0123456789abcdef";
        Made d;
        d.id.assign(40, '0');
        for (size_t i = 0; i < 20; i++) { d.id[2 * i] = hx[fo->group_mids[b + k][i] >> 4]; d.id[2 * i + 1] = hx[fo->group_mids[b + k][i] & 15]; }
        return d;
      }
      const uint32_t g = order[b + k];
      const MeaningIR m = meaning_ir(kb, kb.facts[first[g]]);
      std::vector<std::string> s = {m.id, m.kind, m.cs, m.frame, m.neg, m.modality};
      for (auto& x : m.ents) s.push_back(x);
      for (auto& x : m.extras) s.push_back(x);
      Made d;
      d.it.ops.push_back(mk(GROUP_INIT, s, {G_MEANING, (int64_t)m.ents.size(), (int64_t)m.extras.size(), m.n_eff}));
      for (auto& q : m.qty) d.it.ops.push_back(mk(BOUND, {q[0], q[1], q[2], q[3], q[4]}, {atoll(q[5].c_str())}));
      d.it.ops.push_back(meaning_blade(d.it.ops[0]));
      for (size_t j = off[g]; j < off[g + 1]; j++) {
        const size_t i = members[j];
        Wit w = led.fact(kb, i);
        const Fact& f = kb.facts[i];
        w.until = f.current ? 0 : (int64_t)f.until;
        d.it.ops.push_back(witness_op(w));
      }
      H128 h; h.str(family_of_ir(m));
      d.fam = h.get();
      if (fo) {
        // Its memo: the fingerprint, the family, and the counts its witnesses add (as count_item counts them).
        GroupMemo& gm = d.gm;
        gm.fp_a = fps[b + k].first; gm.fp_b = fps[b + k].second;
        gm.fam_a = d.fam.first; gm.fam_b = d.fam.second;
        std::set<std::string> refs;
        for (auto& x : d.it.ops) {
          if (x.op != WITNESS_APPEND) continue;
          const Wit y = wit_of(x);
          gm.w++;
          gm.cur += y.until == 0;
          if (const std::string* n = fo->src_name(source_key(y.ordinal, y.index))) refs.insert(*n);
        }
        gm.corr = refs.size() > 1;
      }
      return d;
    });
    for (size_t k = 0; k < made.size(); k++) {
      const uint32_t g = order[b + k];
      if (carried(b + k)) {
        // As the last commit made it: its digest and counts are carried, its meaning_id and family read from what was kept.
        const GroupMemo& gm = *was[b + k]->m;
        M.ids[g] = std::move(made[k].id);
        fams.push_back({{gm.fam_a, gm.fam_b}, g});
        fo->group_memos[b + k] = gm;
        carry_rows.push_back(was[b + k]->row);
        carry_memos.push_back(&gm);
        fo->carried_groups++;
        continue;
      }
      M.ids[g] = made[k].it.ops[0].s[0];
      fams.push_back({made[k].fam, g});
      if (fo) fo->group_memos[b + k] = made[k].gm;
      v(std::move(made[k].it));
    }
  }
  if (fo) fo->carry_groups(carry_rows, carry_memos);
  std::vector<long>().swap(carry_rows);
  std::vector<const GroupMemo*>().swap(carry_memos);
  // Relations as meaning-level synapses between entity somata, each with its ledger.
  std::map<std::string, std::pair<size_t, std::vector<size_t>>> rels;
  M.edge.resize(kb.edges.size());
  for (size_t i = 0; i < kb.edges.size(); i++) {
    const std::string t = relation_ir(kb.edges[i]), id = cap::sha1_hex(t);
    M.edge[i] = id;
    auto& g = rels[id];
    if (g.second.empty()) g.first = i;
    else if (relation_ir(kb.edges[g.first]) != t) collision(id);
    g.second.push_back(i);
  }
  for (auto& kv : rels) {
    const Edge& e = kb.edges[kv.second.first];
    std::vector<std::string> mt = e.match;
    std::sort(mt.begin(), mt.end());
    std::vector<std::string> s = {kv.first, e.pred, e.subj, e.obj, e.ctx, e.negation, e.modality};
    for (auto& x : mt) s.push_back(x);
    Item it;
    it.ops.push_back(mk(SYN_LINK, s, {(int64_t)mt.size()}));
    for (size_t i : kv.second.second) {
      Wit w = led.edge(kb, i);
      w.until = kb.edges[i].current ? 0 : (int64_t)kb.edges[i].until;
      it.ops.push_back(witness_op(w));
    }
    v(std::move(it));
  }
  // The statement ids the findings name, by hash.
  M.fact_ids.resize(nf);
  for (size_t i = 0; i < nf; i++) M.fact_ids[i] = {id_hash(kb.facts[i].id), (uint32_t)i};
  std::sort(M.fact_ids.begin(), M.fact_ids.end());
  M.edge_ids.resize(kb.edges.size());
  for (size_t i = 0; i < kb.edges.size(); i++) M.edge_ids[i] = {id_hash(kb.edges[i].id), (uint32_t)i};
  std::sort(M.edge_ids.begin(), M.edge_ids.end());
  // related_to: within a family (context, entities, frame), each meaning to the family's most witnessed one (the smallest
  // meaning_id among equals), weighted by the invariants they share (scope keys, quantity slots, polarity, modality, kind,
  // budget and the like): shared / all, both kept exact. The families of more than one meaning are read again, in family
  // order, their members in meaning_id order.
  std::sort(fams.begin(), fams.end(), [&](const Fam& x, const Fam& y) { return x.h != y.h ? x.h < y.h : M.ids[x.group] < M.ids[y.group]; });
  std::vector<std::vector<uint32_t>> runs;  // the groups of each family digest shared by more than one meaning
  for (size_t a = 0, z; a < fams.size(); a = z) {
    for (z = a + 1; z < fams.size() && fams[z].h == fams[a].h;) z++;
    if (z - a < 2) continue;
    std::vector<uint32_t> r;
    for (size_t i = a; i < z; i++) r.push_back(fams[i].group);
    runs.push_back(std::move(r));
  }
  std::vector<Fam>().swap(fams);
  std::map<std::string, std::vector<std::pair<uint32_t, MeaningIR>>> families;
  for (auto& r : runs) {
    std::vector<MeaningIR> irs = actor::parallel_map<MeaningIR>(r.size(), 16, [&](size_t k) { return meaning_ir(kb, kb.facts[first[r[k]]]); });
    for (size_t k = 0; k < r.size(); k++) { std::string key = family_of_ir(irs[k]); families[key].push_back({r[k], std::move(irs[k])}); }
    for (auto& kv : families) {
      auto& ms = kv.second;
      if (ms.size() < 2) continue;
      size_t a = 0;
      for (size_t k = 1; k < ms.size(); k++) {
        const size_t wk = witnesses(ms[k].first), wa = witnesses(ms[a].first);
        if (wk > wa || (wk == wa && ms[k].second.id < ms[a].second.id)) a = k;
      }
      const std::set<std::string> fa = features(ms[a].second);
      for (size_t k = 0; k < ms.size(); k++) {
        if (k == a) continue;
        const std::set<std::string> fb = features(ms[k].second);
        size_t shared = 0;
        for (auto& x : fb) shared += fa.count(x);
        Item it; it.ops.push_back(mk(SYN_RELATED, {ms[a].second.id, ms[k].second.id}, {(int64_t)shared, (int64_t)(fa.size() + fb.size() - shared)}));
        v(std::move(it));
      }
    }
    families.clear();
  }
  return M;
}
// A finding's statement pairs, grouped by the meanings they join.
struct Pairs { std::map<std::string, Item> items; };
void add_pair(Pairs& P, Ins head, const std::string& a, const std::string& b) {
  const std::string k = key_of(head, 0, 0);
  auto it = P.items.find(k);
  if (it == P.items.end()) { Item x; x.ops.push_back(std::move(head)); it = P.items.emplace(k, std::move(x)).first; }
  it->second.ops.push_back(mk(WITNESS_PAIR, {a, b}));
}
void sort_pairs(Pairs& P, const Emit& v) {
  for (auto& kv : P.items) { std::sort(kv.second.ops.begin() + 1, kv.second.ops.end(), [](const Ins& x, const Ins& y) { return x.s < y.s; }); v(std::move(kv.second)); }
}
// Every reasoning item of the knowledge in g_kb, over its meanings: supersessions, conflicts and rule checks between
// meaning_ids (with the statement pairs they hold), lanes (one per meaning and circuit, with the statements sharing it),
// impact hops, what-ifs, kernels, the threshold, the answers.
// The decision kernels (one per decision rule, its Reed-Muller terms): the same at every commit of a program compiled
// with them, so a program that rebuilds its derived ops stores none.
std::vector<Item> kernel_items() {
  std::vector<Item> v;
  for (auto& d : qr::defs()) {
    const qr::Synth& s = qr::synth(d);
    Item it;
    it.ops.push_back(mk(RM_KERNEL, {d.name}, {d.k, d.m, s.pol}));
    for (int j = 0; j < d.m; j++) for (uint32_t y : s.mono[j]) it.ops.push_back(mk(RM_TERM, {}, {j, y}));
    v.push_back(std::move(it));
  }
  return v;
}
// The items go to v as they are made: the findings, the threshold, the impact graph and the what-ifs before the lanes (a
// lane's tier reads the open conflicts and what-if findings), then the kernels and answers. The meanings are dropped once the
// lanes are made: the kernels and answers do not read them.
// fo (a grower's commit): a lane whose fingerprint is the last commit's is carried, not made; every lane's memo is kept.
Reasoning reasoning_items(const Opt& opt, Meanings&& M, const Emit& v, FollowIn* fo = nullptr) {
  Reasoning R;
  // The reasoner's answers are read an element at a time and dropped once read; an answer op records only their digests
  // (an op the items and an answer both read is asked once).
  mm::Asked asked;
  const double t = opt.threshold, bnd = eng::below_boundary(t);
  {
    Pairs P;
    asked.supersessions([&](const J& h) {
      const std::string a = mm::idof(h.at("older")), b = mm::idof(h.at("newer"));
      add_pair(P, mk(SYN_SUPERSEDE, {mid_of(M, a), mid_of(M, b), h.at("kind").s, h.at("superseding_commit").s}), a, b);
    });
    sort_pairs(P, v);
  }
  {
    Pairs P;
    mm::json_each(asked.ask("conflicts", "conflicts", ""), "", [&](const J& c) {
      const std::string a = mm::idof(c.at("a")), b = mm::idof(c.at("b"));
      add_pair(P, mk(CONFLICT_TAG, {mid_of(M, a), mid_of(M, b), c.at("type").s, c.at("status").s, c.at("reason").s}), a, b);
    });
    sort_pairs(P, v);
  }
  {
    Pairs P;
    mm::json_each(asked.ask("rule_bounds", "rule_violations", ""), "violations", [&](const J& x) {
      const std::string a = mm::idof(x.at("rule")), b = mm::idof(x.at("statement"));
      add_pair(P, mk(CHK_BOUND, {mid_of(M, a), mid_of(M, b), x.at("certainty").s, x.at("about").s, x.at("allowed").at("comparator").s, jstr(x.at("allowed").at("base_value")),
                                 jstr(x.at("quantity").at("base_value")), x.at("allowed").at("base_unit").s, x.at("quantity").at("comparator").s}), a, b);
    });
    sort_pairs(P, v);
  }
  release_memory();  // the findings' scratch, before the guardrail tables
  { Item it; it.ops.push_back(mk(SIN2_AMP, {dbl(t), dbl(bnd)})); v(std::move(it)); }
  // The impact walk's graph, and its roots (the first by name of the nodes with a hop).
  {
    std::set<std::string> want;
    for (size_t a = 0, e; a <= strlen(kImpactPreds); a = e + 1) { e = std::string(kImpactPreds).find(',', a); if (e == std::string::npos) e = strlen(kImpactPreds); want.insert(predicate_of(std::string(kImpactPreds).substr(a, e - a))); }
    const Graph& g = graph(g_kb, want, "affected");
    std::set<std::pair<std::string, std::string>> hops;
    std::set<std::string> roots;
    for (size_t n = 0; n < g.names.size(); n++)
      for (auto it = g.begin((int)n); it != g.end((int)n); ++it) { hops.insert({g.names[n], g.names[it->second]}); roots.insert(g.names[n]); }
    for (auto& h : hops) { Item it; it.ops.push_back(mk(IMPACT_HOP, {h.first, h.second})); v(std::move(it)); }
    for (auto& r : roots) { if (R.roots.size() >= opt.roots) break; R.roots.push_back(r); }
  }
  std::vector<std::string> presets;
  if (opt.whatif)
    for (auto& pr : kPresets) {
      if (!g_kb.vers.count(pr.ref)) continue;
      const std::string r = asked.ask("what_if", "counterfactual", std::string("preset:") + pr.id);
      if (mm::json_field(r, "error").t == 's') continue;
      presets.push_back(pr.id);
      Item it;
      for (const char* dir : {"introduced", "resolved"})
        mm::json_each(r, dir, [&](const J& x) { it.ops.push_back(mk(WHATIF_TAG, {dir, x.at("type").s, mm::key_of(x)})); });
      it.ops.insert(it.ops.begin(), mk(WHATIF, {pr.id}, {mm::json_field(r, "mergeable").d ? 1 : 0, (int64_t)it.ops.size()}));
      v(std::move(it));
    }
  {
    // Guardrail lanes: every current statement of the active workspace, its confidence and guardrail factors; a meaning's
    // statements with the same confidence and factors share one circuit. Each lane's statements are found first (by its
    // key), then each lane is made from its first statement, with every statement that shares it, and handed over. The
    // qualifications are computed once (qualified) and only read here, so both passes run in parallel.
    const Guards& g = qualified(g_kb);
    auto lane_of = [&](size_t i, bool head_only = false, LaneMemo* lm = nullptr) {
      const Fact& f = g_kb.facts[i];
      const Qual& q = qualify(g, f);
      int e2 = 0;
      const auto ch = mm::chunks_of(f.conf, q.reasons, bnd, opt.margin, e2);
      Item x;
      x.ops.push_back(mk(LANE, {M.of_fact(i), "", dbl(f.conf)}));
      size_t j = 0;
      for (auto& c : ch) {
        x.ops.push_back(mk(FUSE_ROT, {}, {(int64_t)c.k, c.fused ? 1 : 0}));
        for (size_t k2 = 0; k2 < c.k; k2++, j++) {
          const Reason& r = q.reasons[j];
          x.ops.push_back(mk(SYN_MODULATE, {r.type, dbl(r.factor), dbl(r.hops > 0 ? r.strength : 0)}, {r.hops}));
        }
      }
      if (head_only) return x;  // the circuit is all the caller reads
      double m = 0; int e = 0;
      mm::Lane ml; ml.base = f.conf; ml.rs = q.reasons;
      mm::product_classical(ml, m, e);
      x.ops.push_back(mk(SCALE_EXP2, {}, {e2, n_eff_of(1 + q.reasons.size()), alpha_of(mm::value_of(m, e))}));
      x.ops[0].s[1] = lane_circuit(x.ops, 0, x.ops.size());
      if (lm) {  // what the lane's pass reads of it (as lane_view and lane_tier read the item)
        lm->m = m; lm->e = e; lm->nrs = (uint32_t)q.reasons.size();
        bool cat = categorical(f.conf);
        for (auto& r : q.reasons) cat = cat && categorical(r.factor);
        lm->cat = cat ? 1 : 0;
      }
      return x;
    };
    // A lane's key is (its meaning, its circuit): per statement 24 bytes, computed in parallel and sorted as the keys sort
    // ("9L", the meaning_id, a tab, the circuit's 16 hex digits); a lane is a run of equal keys, its statements in fact order.
    struct At { const std::string* mid; uint64_t circuit; uint32_t fact; uint64_t ha, hb; };  // ha, hb: its circuit's ops' digest (following)
    std::vector<uint32_t> cur;
    for (size_t i = 0; i < g_kb.facts.size(); i++) {
      const Fact& f = g_kb.facts[i];
      if (f.current && in_ws(g_kb, f.ctx)) cur.push_back((uint32_t)i);
    }
    std::vector<At> at(cur.size());
    actor::parallel_for(cur.size(), 256, [&](size_t b, size_t e) {
      for (size_t k = b; k < e; k++) {
        const Item x = lane_of(cur[k], true);
        at[k] = {&M.of_fact(cur[k]), lane_circuit_hash(x.ops, 0, x.ops.size()), cur[k], 0, 0};
        if (fo) { H128 h; for (auto& y : x.ops) h.op(y); at[k].ha = h.a; at[k].hb = h.b; }
      }
    });
    std::vector<uint32_t>().swap(cur);
    std::sort(at.begin(), at.end(), [](const At& x, const At& y) {
      if (x.mid != y.mid) { const int c = x.mid->compare(*y.mid); if (c) return c < 0; }
      return x.circuit != y.circuit ? x.circuit < y.circuit : x.fact < y.fact;
    });
    std::vector<std::pair<uint32_t, uint32_t>> runs;  // [begin, end) in at
    for (size_t a = 0, b; a < at.size(); a = b) {
      for (b = a + 1; b < at.size() && at[b].circuit == at[a].circuit && *at[b].mid == *at[a].mid;) b++;
      runs.push_back({(uint32_t)a, (uint32_t)b});
    }
    // The lanes in blocks: made in parallel, handed over in key order.
    // Following the commit: each lane's fingerprint (its first statement's circuit and the statements sharing it), and its
    // row and memo in the last commit's, if it had the lane (both lists are in key order).
    std::vector<const FollowIn::OldLane*> was;
    std::vector<std::pair<uint64_t, uint64_t>> fps;
    if (fo) {
      fps.resize(runs.size());
      actor::parallel_for(runs.size(), 256, [&](size_t b0, size_t e0) {
        for (size_t r = b0; r < e0; r++) {
          const auto [a, b] = runs[r];
          H128 h;
          h.num(at[a].ha); h.num(at[a].hb); h.num(b - a);
          for (size_t j = a; j < b; j++) { h.num(at[j].fact); h.str(g_kb.facts[at[j].fact].id); }
          fps[r] = h.get();
        }
      });
      was.assign(runs.size(), nullptr);
      // A run's key ("9L", its meaning_id, a tab, its circuit's 16 hex digits), compared without making it.
      auto cmp = [&](size_t r, std::string_view k) {  // the run's key against k: <0, 0, >0
        static const char* const hx = "0123456789abcdef";
        char c[16];
        const uint64_t x = at[runs[r].first].circuit;
        for (int i = 0; i < 16; i++) c[i] = hx[(x >> (60 - 4 * i)) & 15];
        const std::string& mid = *at[runs[r].first].mid;
        const std::string_view parts[] = {"9L\t", mid, "\t", std::string_view(c, 16)};
        size_t p = 0;
        for (auto& part : parts) {
          const std::string_view kk = k.substr(std::min(p, k.size()), part.size());
          const int d = part.compare(0, part.size(), kk);
          if (d) return d;
          p += part.size();
        }
        return p < k.size() ? -1 : 0;
      };
      bool ordered = true;
      for (size_t r = 1; r < runs.size() && ordered; r++) {
        const auto [a0, b0] = runs[r - 1];
        const auto [a1, b1] = runs[r];
        const int c = at[a0].mid->compare(*at[a1].mid);
        ordered = c < 0 || (c == 0 && at[a0].circuit < at[a1].circuit);
      }
      // The lanes are made in key order (both lists are): else nothing is carried.
      for (size_t r = 0, j = 0; ordered && r < runs.size(); r++) {
        while (j < fo->lanes.size() && cmp(r, fo->lanes[j].key) > 0) j++;
        if (j < fo->lanes.size() && cmp(r, fo->lanes[j].key) == 0) was[r] = &fo->lanes[j];
      }
      fo->lane_memos.assign(runs.size(), LaneMemo());
      fo->sync();  // the findings and what-ifs are in the view: a carried lane's tier reads them
    }
    auto carried = [&](size_t r) { return fo && was[r] && was[r]->m->fp_a == fps[r].first && was[r]->m->fp_b == fps[r].second; };
    // Whether a lane is in an open conflict or a what-if finding: its meaning or any of its statements (as flagged reads it).
    auto flagged_run = [&](size_t r) {
      const auto& open = *fo->open_ids;
      const auto& wi = *fo->whatif_ids;
      if (open.empty() && wi.empty()) return false;
      const auto [a, b] = runs[r];
      if (open.count(*at[a].mid)) return true;
      for (size_t j = a; j < b; j++) { const std::string& id = g_kb.facts[at[j].fact].id; if (open.count(id) || wi.count(id)) return true; }
      return false;
    };
    const size_t kBlock = 1024;
    std::vector<long> carry_rows;
    std::vector<const LaneMemo*> carry_memos;
    std::vector<char> carry_flags;
    for (size_t r0 = 0; r0 < runs.size(); r0 += kBlock) {
      const size_t r1 = std::min(runs.size(), r0 + kBlock);
      struct Made { Item it; LaneMemo lm; bool flag = false; };
      std::vector<Made> items = actor::parallel_map<Made>(r1 - r0, 64, [&](size_t k) {
        Made d;
        if (carried(r0 + k)) { d.flag = !was[r0 + k]->m->cat && flagged_run(r0 + k); return d; }
        const auto [a, b] = runs[r0 + k];
        d.it = lane_of(at[a].fact, false, fo ? &d.lm : nullptr);
        for (size_t j = a; j < b; j++) d.it.ops.push_back(mk(WITNESS_REF, {g_kb.facts[at[j].fact].id}));
        if (fo) { d.lm.fp_a = fps[r0 + k].first; d.lm.fp_b = fps[r0 + k].second; d.lm.sig = lane_sig(d.it); d.lm.n = (uint32_t)(b - a); }
        return d;
      });
      for (size_t k = 0; k < items.size(); k++) {
        if (carried(r0 + k)) {
          const LaneMemo& lm = *was[r0 + k]->m;
          fo->lane_memos[r0 + k] = lm;
          carry_rows.push_back(was[r0 + k]->row);
          carry_memos.push_back(&lm);
          carry_flags.push_back(items[k].flag);
          fo->carried_lanes++;
          continue;
        }
        if (fo) fo->lane_memos[r0 + k] = items[k].lm;
        v(std::move(items[k].it));
      }
    }
    if (fo) fo->carry_lanes(carry_rows, carry_memos, carry_flags);
  }
  M = Meanings();
  release_memory();  // the meanings and the lanes' keys, before the answers
  if (opt.kernels)
    for (auto& it : kernel_items()) v(std::move(it));
  if (opt.answers)
    for (auto& a : mm::answer_ops(R.roots, presets, t)) {
      const mm::AnswerDigest d = asked.of(a);
      Item it; it.ops.push_back(mk(ANSWER, {a.family, a.op, a.arg, hex16(d.text), hex16(d.proj)})); v(std::move(it));
    }
  return R;
}

// ---------------------------------------------------------------- states: diff and apply
// A meaning group's or relation's id is the hash of the invariants it holds: what apply checks of every item it adds or
// replaces, so a meaning_id can never name other invariants.
// A program that drops its wording frames (drop_frames) stores its meaning_ids as they are: a meaning's frame is empty and
// its meaning_id 40 hex digits, verified directly (the segment's chain digest and CRC cover it), not rehashed.
bool invariants_ok(const Item& it, std::string& why, bool drop = false) {
  const Ins& h = it.ops[0];
  if (is_meaning(h)) {
    if (h.n.size() < 4 || h.s.size() != 6 + (size_t)h.n[1] + (size_t)h.n[2]) { why = "a meaning group's head is malformed"; return false; }
    if (drop) {
      if (!h.s[3].empty()) { why = "meaning " + h.s[0] + ": a wording frame in a program that drops its frames"; return false; }
      if (!mm::is_hex40(h.s[0])) { why = "meaning " + h.s[0] + ": its stored meaning_id is not 40 hex digits"; return false; }
      return true;
    }
    if (cap::sha1_hex(ir_text(ir_of(it))) != h.s[0]) { why = "meaning " + h.s[0] + ": its meaning_id is not the hash of its invariants"; return false; }
  } else if (h.op == SYN_LINK) {
    if (h.n.empty() || h.s.size() != 7 + (size_t)h.n[0]) { why = "a relation's head is malformed"; return false; }
    if (cap::sha1_hex(relation_ir(h)) != h.s[0]) { why = "relation " + h.s[0] + ": its meaning_id is not the hash of its invariants"; return false; }
  }
  return true;
}
std::vector<Ins> witnesses_in(const Item& it) { std::vector<Ins> w; for (auto& x : it.ops) if (x.op == WITNESS_APPEND) w.push_back(x); return w; }
std::vector<Ins> rest_of(const Item& it) { std::vector<Ins> w; for (auto& x : it.ops) if (x.op != WITNESS_APPEND) w.push_back(x); return w; }
// How a ledger item grew: its other ops the same, its witnesses the same but for ones retired since (until set), then new
// ones at the end. False if it changed any other way.
bool ledger_grew(const Item& a, const Item& b, int64_t i, std::vector<Ins>& out) {
  if (!has_ledger(a.ops[0]) || rest_of(a) != rest_of(b)) return false;
  const std::vector<Ins> wa = witnesses_in(a), wb = witnesses_in(b);
  if (wb.size() < wa.size()) return false;
  std::vector<Ins> o;
  for (size_t j = 0; j < wa.size(); j++) {
    if (wa[j] == wb[j]) continue;
    Ins z = wa[j];
    z.n[7] = wb[j].n[7];
    if (wa[j].n[7] != 0 || wb[j].n[7] <= 0 || !(z == wb[j])) return false;
    o.push_back(mk(SYN_ATTENUATE, {}, {i, (int64_t)j, wb[j].n[7]}));
  }
  for (size_t j = wa.size(); j < wb.size(); j++) {
    Ins x = wb[j];
    x.n[0] = W_REF;
    x.n.insert(x.n.begin() + 1, i);
    o.push_back(std::move(x));
  }
  for (auto& x : o) out.push_back(std::move(x));
  return true;
}
// The order a segment's new items are written in: by key; with interned tables, a meaning group by its first witness (its
// source, then the span's place), so consecutive witnesses are mostly in one source and their spans deltas.
std::string emit_key(const std::string& key, const Item& it, bool by_witness) {
  if (!by_witness || key.compare(0, 3, "3G\t") != 0) return key;
  for (auto& x : it.ops)
    if (x.op == WITNESS_APPEND && x.n.size() == 9) {
      const Wit w = wit_of(x);
      if (w.ordinal < 0 || w.index < 0 || w.off < 0 || w.len < 0) break;
      return "3G\t" + pad(w.ordinal, 10) + pad(w.index, 8) + pad(w.off, 12) + pad(w.len, 10) + "\t" + key;
    }
  return "3G\t~" + key;
}
// Segment ops turning a into b: references into a by index (ascending), then b's new items by key (by_witness: in emit
// order).
std::vector<Ins> diff(const State& a, const State& b, bool by_witness = false) {
  std::vector<Ins> v;
  int64_t i = 0;
  for (auto& kv : a) {
    auto it = b.find(kv.first);
    if (it == b.end()) v.push_back(mk(is_synapse(kv.second.ops[0]) ? SYN_RETRACT : DROP_OP, {}, {i}));
    else if (!(it->second.ops == kv.second.ops) && !ledger_grew(kv.second, it->second, i, v)) {
      v.push_back(mk(PATCH_OP, {}, {i}));
      for (auto& y2 : it->second.ops) v.push_back(y2);
    }
    i++;
  }
  std::vector<std::pair<std::string, const Item*>> fresh;
  for (auto& kv : b) if (!a.count(kv.first)) fresh.push_back({emit_key(kv.first, kv.second, by_witness), &kv.second});
  if (by_witness) std::sort(fresh.begin(), fresh.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
  for (auto& f : fresh) for (auto& y : f.second->ops) v.push_back(y);
  return v;
}
// Applies a segment's ops (after its head) to st. ordinal: the segment's, for the keys of the sources it adds.
// codec: the program's (its frames dropped, its new meanings in witness order).
bool apply(State& st, const std::vector<Ins>& ops, size_t from, int64_t ordinal, std::string& why, const Codec& codec = Codec()) {
  const bool drop = codec.frames == FR_DROP, by_witness = codec.tables;
  std::vector<std::string> keys;
  keys.reserve(st.size());
  for (auto& kv : st) keys.push_back(kv.first);
  std::map<std::string, int> touched;  // 1: replaced or removed; 2: witnesses retired (the last one's place + 3); appended: -1
  size_t sources = 0;
  std::string last_add;
  for (size_t i = from; i < ops.size();) {
    const Ins& x = ops[i];
    if (is_ref(x)) {
      const int64_t r = ref_index(x);
      if (r < 0 || (size_t)r >= keys.size()) { why = "a reference past the state's end"; return false; }
      if (!last_add.empty()) { why = "a reference after the new items"; return false; }
      const std::string& k = keys[(size_t)r];
      auto tk = touched.find(k);
      const bool ledger_op = x.op == SYN_ATTENUATE || x.op == WITNESS_APPEND;
      if (tk != touched.end() && (!ledger_op || tk->second == 1)) { why = "two references to one item"; return false; }
      auto cit = st.find(k);
      if (cit == st.end()) { why = "a reference to an item already removed"; return false; }
      Item& cur = cit->second;
      if (x.op == DROP_OP || x.op == SYN_RETRACT) {
        if ((x.op == SYN_RETRACT) != is_synapse(cur.ops[0])) { why = x.op == SYN_RETRACT ? "SYN_RETRACT of an item that is not a synapse" : "DROP_OP of a synapse"; return false; }
        if (is_source(cur.ops[0])) { why = "DROP_OP of a source (a source, once added, stays: its later versions are new sources)"; return false; }
        touched[k] = 1;
        st.erase(cit);
        i++;
      } else if (x.op == SYN_ATTENUATE) {
        if (!has_ledger(cur.ops[0])) { why = "SYN_ATTENUATE of an item without a witness ledger"; return false; }
        const int64_t w = x.n[1];
        if (tk != touched.end() && (tk->second < 0 || w + 3 <= tk->second)) { why = "SYN_ATTENUATE out of order"; return false; }
        size_t seen = 0;
        Ins* wit = nullptr;
        for (auto& y : cur.ops) if (y.op == WITNESS_APPEND && (int64_t)seen++ == w) wit = &y;
        if (!wit || wit->n[7] != 0 || x.n[2] <= 0) { why = "SYN_ATTENUATE of a witness that is not current"; return false; }
        wit->n[7] = x.n[2];
        touched[k] = (int)(w + 3);
        i++;
      } else if (x.op == WITNESS_APPEND) {
        if (!has_ledger(cur.ops[0])) { why = "WITNESS_APPEND onto an item without a witness ledger"; return false; }
        Ins y = x;
        y.n.erase(y.n.begin() + 1);
        y.n[0] = W_BODY;
        cur.ops.push_back(std::move(y));
        touched[k] = -1;
        i++;
      } else {  // PATCH_OP: the next item replaces it
        if (tk != touched.end()) { why = "two references to one item"; return false; }
        i++;
        if (i >= ops.size() || !is_head(ops[i])) { why = "PATCH_OP without an item"; return false; }
        Item it;
        it.ops.push_back(ops[i++]);
        while (i < ops.size() && !is_head(ops[i]) && !is_ref(ops[i])) {
          if (!body_ok(it.ops[0], ops[i])) { why = std::string("op ") + def_of(ops[i].op)->name + " does not belong to " + def_of(it.ops[0].op)->name; return false; }
          it.ops.push_back(ops[i++]);
        }
        if (is_source(it.ops[0]) || key_of(it.ops[0], ordinal, 0) != k) { why = "PATCH_OP replaces an item with another"; return false; }
        if (!invariants_ok(it, why, drop)) return false;
        cur = std::move(it);
        touched[k] = 1;
      }
      continue;
    }
    if (!is_head(x)) { why = std::string("op ") + def_of(x.op)->name + " outside an item"; return false; }
    Item it;
    it.ops.push_back(x);
    i++;
    while (i < ops.size() && !is_head(ops[i]) && !is_ref(ops[i])) {
      if (!body_ok(it.ops[0], ops[i])) { why = std::string("op ") + def_of(ops[i].op)->name + " does not belong to " + def_of(it.ops[0].op)->name; return false; }
      it.ops.push_back(ops[i++]);
    }
    if (!invariants_ok(it, why, drop)) return false;
    const bool src = is_source(x);
    const std::string k = key_of(x, ordinal, src ? sources++ : 0);
    const std::string ek = emit_key(k, it, by_witness);
    if (!last_add.empty() && ek <= last_add) { why = "new items out of order"; return false; }
    if (st.count(k)) { why = "a new item that the state already has (" + std::string(def_of(x.op)->name) + ")"; return false; }
    last_add = ek;
    st.emplace(k, std::move(it));
  }
  return true;
}

// ---------------------------------------------------------------- a state, indexed for the passes
uint64_t item_hash(const Item& it) { uint64_t h = 1469598103934665603ULL; for (auto& x : it.ops) h = (h ^ mm::dif::hash(x)) * 1099511628211ULL; return h; }
struct LaneV {
  std::string key, mid, circuit;    // its meaning and circuit (confidence and factors)
  std::vector<std::string> ids;     // the statements that share it (its witnesses)
  bool circuit_ok = true;           // its circuit is the digest of its confidence and factors
  double base = 0;
  std::vector<Reason> rs;
  std::vector<mm::Chunk> ch;
  int e2 = 0, n_eff = 0, alpha = 0;
  uint64_t sig = 0;
  double m = 0;  // the classical product: m·2^e
  int e = 0;
  int tier = 1;
  bool f64 = false;
  double delta = 0;  // relative distance from the boundary
  const Item* fuse = nullptr;
};
struct View {
  double t = 0.5, bnd = 0;
  std::vector<LaneV> lanes;
  std::map<std::string, std::vector<std::string>> adj;  // impact hops, each node's in key order
  std::vector<std::string> roots;                      // the impact answers' roots
  std::set<std::string> open_ids, whatif_ids;          // statements (and meanings) in an open conflict, in a what-if finding
  std::map<std::string, const Item*> fuses;            // SYN_FUSE items by key
  std::unordered_map<std::string, std::string> mid_by_id;  // statement id -> the meaning of its latest occurrence
};
bool categorical(double x) { return x == 0 || x == 1; }
bool flagged(const View& v, const LaneV& l) {  // in an open conflict or a what-if finding: its meaning or any statement
  if (v.open_ids.count(l.mid)) return true;
  for (auto& id : l.ids) if (v.open_ids.count(id) || v.whatif_ids.count(id)) return true;
  return false;
}
// Tier 1's error bound: each factor's angle on a 4096-step grid over [0, pi/2] moves its sin^2 by at most (pi/2)/8192, and
// each table entry is an f32; a product of factors in [0, 1] moves by at most the sum.
double coarse_bound(size_t wires) { return (double)wires * (1.5707963267948966 / 8192 + 1e-7); }
// Tier 2's f32 bound (relative): asinf, sqrtf, sinf, a square and a product per factor, a few ulps each.
double f32_bound(size_t wires) { return (double)(6 * wires + 4) * 5.960464477539063e-8; }
// A lane item as the passes read it (its circuit's signature: the item without the statements sharing it).
LaneV lane_view(const std::string& key, const Item& it) {
  const Ins& h = it.ops[0];
  LaneV l;
  l.key = key; l.mid = h.s[0]; l.circuit = h.s[1]; l.base = num_of(h.s[2]);
  for (size_t i = 1; i < it.ops.size(); i++) {
    const Ins& x = it.ops[i];
    if (x.op == FUSE_ROT) l.ch.push_back({(size_t)x.n[0], x.n[1] != 0});
    else if (x.op == SYN_MODULATE) { Reason r; r.type = x.s[0]; r.factor = num_of(x.s[1]); r.hops = (int)x.n[0]; r.strength = r.hops > 0 ? num_of(x.s[2]) : 1; l.rs.push_back(r); }
    else if (x.op == SCALE_EXP2) { l.e2 = (int)x.n[0]; l.n_eff = (int)x.n[1]; l.alpha = (int)x.n[2]; }
    else if (x.op == WITNESS_REF) l.ids.push_back(x.s[0]);
  }
  l.circuit_ok = lane_circuit(it.ops, 0, it.ops.size()) == l.circuit;
  l.sig = lane_sig(it);
  return l;
}
// A lane's classical product, its parameters and tier, once the view's threshold and flags are known.
// The tier itself: 0 categorical; 2 flagged (only asked when not categorical) or near the boundary; else 1.
template <class Flag> int tier_of(const View& v, bool cat, double c, size_t nrs, const Flag& flag) {
  const double gap = v.bnd > 0 ? std::fabs(c - v.bnd) : INFINITY;
  const double delta = v.bnd > 0 ? gap / v.bnd : INFINITY;
  if (cat) return 0;
  if (flag() || delta <= 0.15 || gap <= 2 * coarse_bound(1 + nrs)) return 2;
  return 1;
}
void lane_tier(const View& v, LaneV& l) {
  mm::Lane ml; ml.base = l.base; ml.rs = l.rs;
  mm::product_classical(ml, l.m, l.e);
  const double c = mm::value_of(l.m, l.e);
  bool cat = categorical(l.base);
  for (auto& r : l.rs) cat = cat && categorical(r.factor);
  const double gap = v.bnd > 0 ? std::fabs(c - v.bnd) : INFINITY;
  l.delta = v.bnd > 0 ? gap / v.bnd : INFINITY;
  l.tier = tier_of(v, cat, c, l.rs.size(), [&] { return flagged(v, l); });
  l.f64 = l.tier == 2 && (l.delta < 1e-4 || gap <= 2 * f32_bound(1 + l.rs.size()) * std::max(c, v.bnd));
}
// The state indexed for the passes. lanes false: all but its lanes and where each statement is (a grower reads the lanes
// one at a time instead, see observe_state).
View view_of(const State& st, bool lanes = true) {
  View v;
  std::unordered_map<std::string, std::pair<int64_t, int64_t>> latest;
  for (auto& kv : st) {
    const Ins& h = kv.second.ops[0];
    if (lanes && has_ledger(h))
      for (auto& x : kv.second.ops) {
        if (x.op != WITNESS_APPEND) continue;
        const Wit w = wit_of(x);
        auto it = latest.find(w.id);
        if (it != latest.end() && it->second >= std::make_pair(w.ordinal, w.index)) continue;
        latest[w.id] = {w.ordinal, w.index};
        v.mid_by_id[w.id] = h.s[0];
      }
    if (h.op == SIN2_AMP) { v.t = num_of(h.s[0]); v.bnd = num_of(h.s[1]); }
    else if (h.op == CONFLICT_TAG && h.s[3] == "open") {
      v.open_ids.insert(h.s[0]); v.open_ids.insert(h.s[1]);
      for (size_t i = 1; i < kv.second.ops.size(); i++) { v.open_ids.insert(kv.second.ops[i].s[0]); v.open_ids.insert(kv.second.ops[i].s[1]); }
    }
    else if (h.op == WHATIF)
      for (size_t i = 1; i < kv.second.ops.size(); i++) {
        const std::string& k = kv.second.ops[i].s[2];
        for (size_t a = 0, b; a <= k.size(); a = b + 1) { b = k.find_first_of("|,", a); if (b == std::string::npos) b = k.size(); if (b > a) v.whatif_ids.insert(k.substr(a, b - a)); }
      }
    else if (h.op == IMPACT_HOP) v.adj[h.s[0]].push_back(h.s[1]);
    else if (h.op == ANSWER && h.s[0] == "impact") v.roots.push_back(h.s[2]);
    else if (h.op == SYN_FUSE) v.fuses[kv.first] = &kv.second;
    else if (h.op == LANE && lanes) v.lanes.push_back(lane_view(kv.first, kv.second));
  }
  for (auto& l : v.lanes) {
    lane_tier(v, l);
    auto f = v.fuses.find("CF\t0\t" + l.mid + "\t" + l.circuit);
    if (f != v.fuses.end()) l.fuse = f->second;
  }
  for (auto& kv : v.adj) std::sort(kv.second.begin(), kv.second.end());
  return v;
}

// ---------------------------------------------------------------- Hebbian consolidation
// The Hebbian counts: per lane or path (by the 128-bit hash of its key), the signature it last had and for how many commits
// in a row it had it. Only looked up by key, so a flat open-addressed table of 32-byte slots, no key strings.
class Counts {
 public:
  struct E { uint64_t k1 = 0, k2 = 0, sig = 0; int32_t n = 0; uint32_t used = 0; };
  using Key = std::pair<uint64_t, uint64_t>;  // a key's hash: what the table holds of it
  static Key key(std::string_view k) { H128 h; h.num(k.size()); h.bytes(k.data(), k.size()); return h.get(); }
  const E* find(const std::string& k) const { return find(key(k)); }
  const E* find(const Key& h) const {
    if (t_.empty()) return nullptr;
    for (size_t i = h.first & (t_.size() - 1);; i = (i + 1) & (t_.size() - 1)) {
      if (!t_[i].used) return nullptr;
      if (t_[i].k1 == h.first && t_[i].k2 == h.second) return &t_[i];
    }
  }
  bool count(const std::string& k) const { return find(k) != nullptr; }
  void set(const std::string& k, uint64_t sig, int n) { set(key(k), sig, n); }
  void set(const Key& h, uint64_t sig, int n) {
    if (4 * (n_ + 1) > 3 * t_.size()) grow();  // at most three quarters full
    E& e = slot(h.first, h.second);
    if (!e.used) { e.used = 1; e.k1 = h.first; e.k2 = h.second; n_++; }
    e.sig = sig; e.n = n;
  }
  size_t size() const { return n_; }
  template <class A> void image(A& a) { a(t_, n_); }  // its native image (src/image.cpp)
 private:
  std::vector<E> t_;
  size_t n_ = 0;
  E& slot(uint64_t k1, uint64_t k2) {
    for (size_t i = k1 & (t_.size() - 1);; i = (i + 1) & (t_.size() - 1))
      if (!t_[i].used || (t_[i].k1 == k1 && t_[i].k2 == k2)) return t_[i];
  }
  void grow() {
    std::vector<E> old(std::max<size_t>(64, t_.size() * 2));
    old.swap(t_);
    for (auto& e : old) if (e.used) slot(e.k1, e.k2) = e;
  }
};
struct Hebb { Counts lane, path; };
struct Tree { std::map<std::string, int> depth; std::map<std::string, std::string> parent; };
Tree bfs(const View& v, const std::string& root, int max_hops = 5) {
  Tree t;
  t.depth[root] = 0;
  std::vector<std::string> fr{root};
  for (int d = 1; d <= max_hops && !fr.empty(); d++) {
    std::vector<std::string> nx;
    for (auto& n : fr) {
      auto a = v.adj.find(n);
      if (a == v.adj.end()) continue;
      for (auto& m : a->second) if (!t.depth.count(m)) { t.depth[m] = d; t.parent[m] = n; nx.push_back(m); }
    }
    fr = nx;
  }
  return t;
}
std::vector<std::string> inner_path(const Tree& t, const std::string& node) {  // the nodes between root and node
  std::vector<std::string> p;
  for (auto it = t.parent.find(node); it != t.parent.end(); it = t.parent.find(it->second)) { if (t.parent.count(it->second)) p.push_back(it->second); }
  std::reverse(p.begin(), p.end());
  return p;
}
bool lane_fusable(size_t nrs, int tier) { return nrs >= 2 && tier != 2; }
bool lane_fusable(const LaneV& l) { return lane_fusable(l.rs.size(), l.tier); }
Item lane_fuse(const std::string& mid, const std::string& circuit, double m, int e, size_t nrs) {
  Item it;
  it.ops.push_back(mk(SYN_FUSE, {mid, circuit, dbl(m)}, {F_LANE, e, (int64_t)nrs}));
  return it;
}
Item lane_fuse(const LaneV& l) { return lane_fuse(l.mid, l.circuit, l.m, l.e, l.rs.size()); }
Item path_fuse(const std::string& root, const std::string& node, int depth, const std::vector<std::string>& inner) {
  Item it;
  std::vector<std::string> s = {root, node};
  for (auto& x : inner) s.push_back(x);
  it.ops.push_back(mk(SYN_FUSE, s, {F_PATH, depth, (int64_t)inner.size()}));
  return it;
}
// One commit's passes: counts each lane and path traversed (unchanged since the last commit: one more; else one), and
// returns the fuses due: every fused lane or path still due, and new ones (lanes all, paths at most kNewPathFuses by key).
// One lane's pass: its count (one more when it is unchanged since the last commit, else one), and its fuse if it is due.
int observe_count(const Hebb& h, const Counts::Key& key, uint64_t sig, Counts& lane) {
  const Counts::E* was = h.lane.find(key);
  const int n = was && was->sig == sig ? was->n + 1 : 1;
  lane.set(key, sig, n);
  return n;
}
void observe_lane(const Hebb& h, const LaneV& l, Counts& lane, std::map<std::string, Item>& due) {
  const int n = observe_count(h, Counts::key(l.key), l.sig, lane);
  if (n >= kFuseAfter && lane_fusable(l)) { Item f = lane_fuse(l); due.emplace(key_of(f.ops[0], 0, 0), std::move(f)); }
}
std::map<std::string, Item> observe_paths(Hebb& h, const View& v, const std::map<std::string, const Item*>& had, Counts lane, std::map<std::string, Item> due);
std::map<std::string, Item> observe(Hebb& h, const View& v, const std::map<std::string, const Item*>& had) {
  std::map<std::string, Item> due;
  Counts lane;
  for (auto& l : v.lanes) observe_lane(h, l, lane, due);
  return observe_paths(h, v, had, std::move(lane), std::move(due));
}
// The same passes over a state, its lanes read one at a time (a grower's commit holds no view of every lane).
std::map<std::string, Item> observe_state(Hebb& h, const State& st, const std::map<std::string, const Item*>& had) {
  const View v = view_of(st, false);
  std::map<std::string, Item> due;
  Counts lane;
  for (auto it = st.lower_bound("9L\t"); it != st.end() && it->first.compare(0, 3, "9L\t") == 0; ++it) {
    if (it->second.ops[0].op != LANE) continue;
    LaneV l = lane_view(it->first, it->second);
    lane_tier(v, l);
    observe_lane(h, l, lane, due);
  }
  return observe_paths(h, v, had, std::move(lane), std::move(due));
}
// The paths' passes, after the lanes': the fuses due (every fused path still due, new ones at most kNewPathFuses by key).
std::map<std::string, Item> observe_paths(Hebb& h, const View& v, const std::map<std::string, const Item*>& had, Counts lane, std::map<std::string, Item> due) {
  Counts path;
  std::map<std::string, Item> fresh;
  for (auto& r : v.roots) {
    const Tree t = bfs(v, r);
    for (auto& kv : t.depth) {
      if (kv.second < 2) continue;
      const std::vector<std::string> inner = inner_path(t, kv.first);
      std::string sig = r;
      for (auto& x : inner) sig += "\x1f" + x;
      const uint64_t hs = fnv(sig + "\x1e" + kv.first);
      const std::string pk = r + "\t" + kv.first;
      if (path.count(pk)) continue;  // a root listed twice
      const Counts::E* seen = h.path.find(pk);
      const int n = seen && seen->sig == hs ? seen->n + 1 : 1;
      path.set(pk, hs, n);
      if (n < kFuseAfter) continue;
      Item f = path_fuse(r, kv.first, kv.second, inner);
      const std::string k = key_of(f.ops[0], 0, 0);
      auto was = had.find(k);
      if (was != had.end() && was->second->ops == f.ops) due.emplace(k, std::move(f));
      else fresh.emplace(k, std::move(f));
    }
  }
  size_t added = 0;
  for (auto& kv : fresh) { if (added++ >= kNewPathFuses) break; due.emplace(kv.first, std::move(kv.second)); }
  h.lane = std::move(lane);
  h.path = std::move(path);
  return due;
}
// A branch keeps the fuses of its base that still hold in it (no new consolidation on a preview).
std::map<std::string, Item> still_valid(const View& v, const std::map<std::string, const Item*>& had) {
  std::map<std::string, Item> out;
  std::map<std::string, const LaneV*> lanes;
  for (auto& l : v.lanes) lanes[l.key] = &l;
  std::map<std::string, Tree> trees;
  for (auto& kv : had) {
    const Ins& f = kv.second->ops[0];
    if (f.n[0] == F_LANE) {
      auto l = lanes.find("9L\t" + f.s[0] + "\t" + f.s[1]);
      if (l != lanes.end() && lane_fusable(*l->second) && lane_fuse(*l->second).ops == kv.second->ops) out.emplace(kv.first, *kv.second);
    } else {
      if (std::find(v.roots.begin(), v.roots.end(), f.s[0]) == v.roots.end()) continue;
      auto t = trees.find(f.s[0]);
      if (t == trees.end()) t = trees.emplace(f.s[0], bfs(v, f.s[0])).first;
      auto d = t->second.depth.find(f.s[1]);
      if (d != t->second.depth.end() && path_fuse(f.s[0], f.s[1], d->second, inner_path(t->second, f.s[1])).ops == kv.second->ops) out.emplace(kv.first, *kv.second);
    }
  }
  return out;
}
std::map<std::string, const Item*> fuses_of(const State& st) {
  std::map<std::string, const Item*> m;
  for (auto it = st.lower_bound("CF\t"); it != st.end() && it->first.compare(0, 3, "CF\t") == 0; ++it) m[it->first] = &it->second;
  return m;
}
void set_fuses(State& st, std::map<std::string, Item> fs) {
  for (auto it = st.lower_bound("CF\t"); it != st.end() && it->first.compare(0, 3, "CF\t") == 0;) it = st.erase(it);
  for (auto& kv : fs) st.emplace(kv.first, std::move(kv.second));
}

// ---------------------------------------------------------------- evaluating lanes: classical, or in the QPU space by tier
// 12-bit phase tables: sin^2 of 4097 angles over [0, pi/2], as f32.
std::vector<float> g_sin2;
actor::Once g_sin2_once;
const std::vector<float>& sin2_table() {
  std::vector<float>& t = g_sin2;
  g_sin2_once.run([&] { t.resize(4097); for (int q = 0; q <= 4096; q++) { const double s = std::sin(q * (1.5707963267948966 / 4096)); t[q] = (float)(s * s); } });
  return t;
}
float coarse(double f) {  // a factor through the table: its angle rounded to the grid
  const double x = std::min(1.0, std::max(0.0, f));
  const int q = (int)std::lround(std::asin(std::sqrt(x)) / 1.5707963267948966 * 4096);
  return sin2_table()[std::min(4096, std::max(0, q))];
}
float fine(double f) {  // a factor's rotation in f32: sin^2(asin(sqrt f))
  const float x = (float)std::min(1.0, std::max(0.0, f));
  const float s = sinf(asinf(sqrtf(x)));
  return s * s;
}
struct LaneOut { bool below = false; double c = 0; int path = 0; };  // path: 0 classical, 1 exact, 2 coarse, 3 fine f32, 4 f64 escalation
// A product of f32 factors carried as mantissa and exponent (2^alpha normalization at every step), as a double.
double f32_product(double base, const std::vector<float>& fs, bool base_through = true) {
  int e = 0;
  float m = std::frexp((float)base, &e);
  (void)base_through;
  for (float f : fs) { int x = 0; m = std::frexp(m * f, &x); e += x; }
  return m == 0 ? 0 : std::ldexp((double)m, e);
}
LaneOut eval_lane(const LaneV& l, const View& v, bool on_qpu, bool use_fuse) {
  LaneOut o;
  const double c64 = mm::value_of(l.m, l.e);
  if (!on_qpu) { o.c = c64; o.below = mm::round3(c64) < v.t; return o; }
  const bool fused = use_fuse && l.fuse && l.tier != 2;
  double fm = l.m; int fe = l.e;
  if (fused) { fm = num_of(l.fuse->ops[0].s[2]); fe = (int)l.fuse->ops[0].n[1]; }
  if (l.tier == 0) {  // exact phases: every factor 0 or 1
    double c = l.base;
    for (auto& r : l.rs) c *= r.factor;
    o.c = c; o.path = 1;
  } else if (l.tier == 1) {  // the 12-bit tables: one phase per factor, or the fused product as one
    std::vector<float> fs;
    if (fused) { o.c = (double)coarse(mm::value_of(fm, fe)); o.path = 2; o.below = mm::round3(o.c) < v.t; return o; }
    for (auto& r : l.rs) fs.push_back(coarse(r.factor));
    o.c = f32_product((double)coarse(l.base), fs);
    o.path = 2;
  } else if (!l.f64) {  // f32 trigonometry per factor
    std::vector<float> fs;
    for (auto& r : l.rs) fs.push_back(fine(r.factor));
    o.c = f32_product((double)fine(l.base), fs);
    o.path = 3;
  } else {  // f64: the simulator's product states, then the boundary verified on the f64 product
    mm::Lane ml; ml.base = l.base; ml.rs = l.rs; ml.ch = l.ch;
    double qm = 0; int qe = 0;
    size_t in_chunks = 0;
    for (auto& c : l.ch) in_chunks += c.k;
    if (in_chunks == l.rs.size()) mm::product_qpu(ml, qm, qe); else { qm = l.m; qe = l.e; }
    o.c = mm::value_of(qm, qe);
    o.path = 4;
    o.below = mm::round3(c64) < v.t;  // the verification decides
    return o;
  }
  o.below = mm::round3(o.c) < v.t;
  return o;
}

// ---------------------------------------------------------------- impact: breadth first, or as bitset frontiers
std::vector<std::string> impact_lines(const View& v, const std::string& root, bool on_qpu, bool use_fuse, size_t& shortcuts) {
  std::map<std::string, int> depth;
  if (!on_qpu) {
    depth[root] = 0;
    std::vector<std::string> fr{root};
    std::vector<std::vector<std::string>> seeded(6);  // fused paths: their node, at their depth (a shortcut)
    if (use_fuse)
      for (auto& kv : v.fuses) { const Ins& f = kv.second->ops[0]; if (f.n[0] == F_PATH && f.s[0] == root && f.n[1] >= 1 && f.n[1] <= 5) seeded[(size_t)f.n[1]].push_back(f.s[1]); }
    for (int d = 1; d <= 5; d++) {
      std::vector<std::string> nx;
      for (auto& n : seeded[(size_t)d]) if (!depth.count(n)) { depth[n] = d; nx.push_back(n); shortcuts++; }
      for (auto& n : fr) {
        auto a = v.adj.find(n);
        if (a == v.adj.end()) continue;
        for (auto& m : a->second) if (!depth.count(m)) { depth[m] = d; nx.push_back(m); }
      }
      if (nx.empty()) break;
      fr = nx;
    }
  } else {
    // Every node a bit; frontier and visited as words; a level ORs the frontier's rows (exact {0, pi} phases: no floats).
    std::map<std::string, int> id;
    std::vector<std::string> names;
    auto idx = [&](const std::string& n) { auto it = id.find(n); if (it != id.end()) return it->second; id[n] = (int)names.size(); names.push_back(n); return (int)names.size() - 1; };
    idx(root);
    for (auto& kv : v.adj) { idx(kv.first); for (auto& m : kv.second) idx(m); }
    const size_t W = (names.size() + 63) / 64;
    std::vector<std::vector<uint64_t>> row(names.size(), std::vector<uint64_t>(W, 0));
    for (auto& kv : v.adj) for (auto& m : kv.second) { const int b = id[m]; row[id[kv.first]][b / 64] |= 1ULL << (b % 64); }
    std::vector<uint64_t> seen(W, 0), fr(W, 0);
    const int r = id[root];
    seen[r / 64] |= 1ULL << (r % 64); fr = seen;
    depth[root] = 0;
    for (int d = 1; d <= 5; d++) {
      std::vector<uint64_t> nx(W, 0);
      for (size_t w = 0; w < W; w++)
        for (uint64_t b = fr[w]; b; b &= b - 1) { const size_t n = w * 64 + __builtin_ctzll(b); for (size_t k = 0; k < W; k++) nx[k] |= row[n][k]; }
      if (use_fuse)
        for (auto& kv : v.fuses) { const Ins& f = kv.second->ops[0]; if (f.n[0] == F_PATH && f.s[0] == root && f.n[1] == d) { auto it = id.find(f.s[1]); if (it != id.end()) { nx[it->second / 64] |= 1ULL << (it->second % 64); shortcuts++; } } }
      bool any = false;
      for (size_t k = 0; k < W; k++) { nx[k] &= ~seen[k]; seen[k] |= nx[k]; any |= nx[k] != 0; }
      for (size_t w = 0; w < W; w++) for (uint64_t b = nx[w]; b; b &= b - 1) depth[names[w * 64 + __builtin_ctzll(b)]] = d;
      if (!any) break;
      fr = nx;
    }
  }
  std::vector<std::string> lines;
  for (auto& kv : depth) if (kv.first != root) lines.push_back("I|" + root + "|" + kv.first + "|" + std::to_string(kv.second));
  return lines;
}

// ---------------------------------------------------------------- somata in the QPU space: dense or sparse, in chunks
// Each soma (a source's multivector, or a meaning group's blade over e0 and its entities, its coefficient the group's
// corroboration) runs a kernel that reads its entity activations: E_i = sum of c_b^2 over the blades b holding e_i; its
// reasoning mask has bit i when E_i > 0. Classical: exact decimals (the OR of the nonzero blades' masks) and f64 energies.
// QPU space: the coefficients scaled by 2^alpha into f32 amplitudes, either a dense register of 2^n_raw amplitudes (complex
// f32, every basis state visited) or the sparse subspace (compact index -> blade mask, amplitude) of its active blades.
struct CapTask {
  std::string workspace, capsule_id;  // a source's capsule id, or a meaning_id
  bool meaning = false;
  int n_eff = 0;  // a meaning's (its invariants'); a source's is its active blades'
  int64_t order = 0;
  int n_raw = 0, alpha = 0, routing = R_DENSE;
  std::vector<std::pair<uint64_t, double>> terms;  // blade mask, coefficient
  uint64_t bytes = 0;
};
struct Dispatch {
  size_t capsules = 0, meanings = 0, chunks = 0, dense = 0, sparse = 0, forced = 0, f64 = 0, mask_diff = 0;
  size_t fallback = 0;  // somata larger than max_pipeline_bytes alone: run on the CPU (f64), outside the chunks
  int max_n_raw = 0;
  uint64_t peak_bytes = 0, total_bytes = 0, cap_bytes = 0;
  double max_abs_err = 0;  // normalized energies against f64
  std::vector<uint64_t> masks;  // in task order
  uint64_t digest = 0;
};
uint64_t task_bytes(int n_raw, size_t active, int routing) {
  return (routing == R_DENSE ? ((uint64_t)1 << n_raw) * 8 : (uint64_t)active * 16) + 8;  // amplitudes or tuples, and the readback
}
Dispatch dispatch(std::vector<CapTask>& ts, const Caps& caps, bool on_qpu) {
  Dispatch D;
  D.cap_bytes = caps.max_pipeline_bytes;
  std::sort(ts.begin(), ts.end(), [](const CapTask& a, const CapTask& b) { return std::tie(a.workspace, a.order, a.capsule_id) < std::tie(b.workspace, b.order, b.capsule_id); });
  for (auto& t : ts) { t.routing = routing_of(t.n_raw, t.terms.size(), caps); t.bytes = task_bytes(t.n_raw, t.terms.size(), t.routing); }
  for (auto& t : ts) (t.meaning ? D.meanings : D.capsules)++;
  D.masks.assign(ts.size(), 0);
  std::vector<double> err(ts.size(), 0);
  std::vector<char> esc(ts.size(), 0);
  // Classical masks (the reference), and the chunks: consecutive tasks while the chunk's bytes stay within the cap.
  std::vector<uint64_t> ref(ts.size(), 0);
  for (size_t i = 0; i < ts.size(); i++) for (auto& tm : ts[i].terms) if (tm.second != 0) ref[i] |= tm.first;
  // A soma whose buffer alone is over the cap never goes up: the CPU fallback reasons it in f64 (its mask is the classical
  // one), and the chunks hold the rest, in order.
  std::vector<char> cpu(ts.size(), 0);
  for (size_t i = 0; i < ts.size(); i++) if (ts[i].bytes > caps.max_pipeline_bytes) { cpu[i] = 1; D.fallback++; }
  std::vector<std::pair<size_t, size_t>> chunks;
  for (size_t a = 0; a < ts.size();) {
    if (cpu[a]) { a++; continue; }
    size_t b = a;
    uint64_t sum = 0;
    while (b < ts.size() && !cpu[b] && sum + ts[b].bytes <= caps.max_pipeline_bytes) sum += ts[b++].bytes;
    chunks.push_back({a, b});
    D.peak_bytes = std::max(D.peak_bytes, sum);
    D.total_bytes += sum;
    a = b;
  }
  D.chunks = chunks.size();
  for (auto& t : ts) { (t.routing == R_DENSE ? D.dense : t.routing == R_SPARSE ? D.sparse : D.forced)++; D.max_n_raw = std::max(D.max_n_raw, t.n_raw); }
  if (!on_qpu) { D.masks = ref; }
  else {
    for (size_t i = 0; i < ts.size(); i++) if (cpu[i]) D.masks[i] = ref[i];
    for (auto& ch : chunks) {
      // One upload: every task's amplitudes (dense) or tuples (sparse) in one buffer; one readback: a mask per task.
      std::vector<uint64_t> off(ch.second - ch.first + 1, 0);
      for (size_t i = ch.first; i < ch.second; i++) off[i - ch.first + 1] = off[i - ch.first] + ts[i].bytes - 8;
      std::vector<unsigned char> upload((size_t)off.back());
      std::vector<uint64_t> readback(ch.second - ch.first, 0);
      actor::parallel_for(ch.second - ch.first, 1, [&](size_t b, size_t e) {
        for (size_t k = b; k < e; k++) {
          const CapTask& t = ts[ch.first + k];
          unsigned char* buf = upload.data() + off[k];
          const float scale = (float)std::ldexp(1.0, t.alpha);
          double norm64 = 0;
          std::vector<double> E64(t.n_raw, 0);
          for (auto& tm : t.terms) { norm64 += tm.second * tm.second; for (int i = 0; i < t.n_raw; i++) if (tm.first >> i & 1) E64[i] += tm.second * tm.second; }
          bool underflow = false;
          for (auto& tm : t.terms) if (tm.second != 0 && (float)(tm.second * scale) == 0) underflow = true;
          if (underflow) { esc[ch.first + k] = 1; readback[k] = ref[ch.first + k]; continue; }  // f64: an amplitude f32 cannot hold
          std::vector<float> E(t.n_raw, 0);
          if (t.routing == R_DENSE) {
            float* amp = (float*)buf;  // (re, im) per basis state
            std::fill(amp, amp + ((size_t)2 << t.n_raw), 0.0f);
            for (auto& tm : t.terms) amp[2 * tm.first] = (float)(tm.second * scale);
            for (uint64_t x = 0; x < ((uint64_t)1 << t.n_raw); x++) {
              const float a = amp[2 * x], p = a * a + amp[2 * x + 1] * amp[2 * x + 1];
              if (p == 0) continue;
              for (uint64_t b2 = x; b2; b2 &= b2 - 1) E[__builtin_ctzll(b2)] += p;
            }
          } else {
            struct Tup { uint32_t idx; float amp; uint64_t mask; };
            Tup* tp = (Tup*)buf;
            for (size_t j = 0; j < t.terms.size(); j++) tp[j] = {(uint32_t)j, (float)(t.terms[j].second * scale), t.terms[j].first};
            for (size_t j = 0; j < t.terms.size(); j++) {
              const float p = tp[j].amp * tp[j].amp;
              for (uint64_t b2 = tp[j].mask; b2; b2 &= b2 - 1) E[__builtin_ctzll(b2)] += p;
            }
          }
          uint64_t m = 0;
          double e = 0;
          const double unscale = std::ldexp(1.0, -2 * t.alpha);
          for (int i = 0; i < t.n_raw; i++) {
            if (E[i] > 0) m |= 1ULL << i;
            if (norm64 > 0) e = std::max(e, std::fabs((double)E[i] * unscale - E64[i]) / norm64);
          }
          readback[k] = m;
          err[ch.first + k] = e;
        }
      });
      for (size_t i = ch.first; i < ch.second; i++) D.masks[i] = readback[i - ch.first];
    }
  }
  for (size_t i = 0; i < ts.size(); i++) { D.mask_diff += D.masks[i] != ref[i]; D.max_abs_err = std::max(D.max_abs_err, err[i]); D.f64 += esc[i]; }
  std::string s;
  for (size_t i = 0; i < ts.size(); i++) s += ts[i].capsule_id + "\t" + std::to_string(D.masks[i]) + "\n";
  D.digest = fnv(s);
  return D;
}

// ---------------------------------------------------------------- the passes at one state
// Family lines (as src/progcore.cpp projects the reasoner's answers) and each soma's reasoning mask.
enum : uint32_t { M_SUPERSEDED = 1, M_CONFLICT = 2, M_GUARDRAIL = 4, M_IMPACT = 8, M_BOUND = 16, M_WHATIF = 32 };
struct Pass {
  std::map<std::string, std::vector<std::string>> fam;
  std::map<std::string, uint32_t> mask;  // soma id -> reasoning mask
  std::vector<LaneOut> lanes;
  size_t shortcuts = 0, lane_fuses_used = 0;
  std::map<int, size_t> paths;  // lane evaluation paths
  size_t bounds_checked = 0, bounds_range = 0, bounds_disagree = 0, bounds_f64 = 0;
  std::vector<std::string> problems;
  uint64_t mask_digest() const { std::string s; for (auto& kv : mask) s += kv.first + "\t" + std::to_string(kv.second) + "\n"; return fnv(s); }
};
Pass passes(const State& st, const View& v, bool on_qpu, bool use_fuse) {
  Pass p;
  auto fk = mm::fkey;
  for (auto& kv : st) {
    const Ins& h = kv.second.ops[0];
    const auto& ops = kv.second.ops;
    // Between meanings: the family lines are the statement pairs each holds (the answers' projections), the masks the
    // meanings'.
    if (h.op == SYN_SUPERSEDE) {
      for (size_t i = 1; i < ops.size(); i++) p.fam[fk("supersessions", "")].push_back("S|" + h.s[2] + "|" + ops[i].s[0] + "|" + ops[i].s[1] + "|" + h.s[3]);
      p.mask[h.s[0]] |= M_SUPERSEDED;
    } else if (h.op == CONFLICT_TAG) {
      for (size_t i = 1; i < ops.size(); i++) p.fam[fk("conflicts", "")].push_back("C|" + h.s[2] + "|" + h.s[3] + "|" + h.s[4] + "|" + ops[i].s[0] + "|" + ops[i].s[1]);
      p.mask[h.s[0]] |= M_CONFLICT; p.mask[h.s[1]] |= M_CONFLICT;
    } else if (h.op == CHK_BOUND) {
      // s: rule meaning, statement meaning, certainty, about, cmp, allowed, observed, unit, quantity comparator
      for (size_t i = 1; i < ops.size(); i++)
        p.fam[fk("rule_bounds", "")].push_back("B|" + h.s[2] + "|" + ops[i].s[0] + "|" + ops[i].s[1] + "|" + h.s[3] + "|" + h.s[4] + "|" + h.s[5] + "|" + h.s[6] + "|" + h.s[7]);
      p.mask[h.s[0]] |= M_BOUND; p.mask[h.s[1]] |= M_BOUND;
      if (h.s[8] == "=" || h.s[8].empty()) {  // a point value: exact decimals (tier 0); near the bound also checked in f64 (tier 2)
        bool ok = false, known = false;
        const int c = mm::dec_cmp(h.s[6], h.s[5], ok);
        const bool holds = mm::holds(c, h.s[4], known);
        if (!ok || !known) p.bounds_range++;
        else {
          p.bounds_checked++;
          if (holds) { p.bounds_disagree++; p.problems.push_back("bound " + h.s[0] + " holds for " + h.s[1] + " in exact decimals"); }
          const double a = num_of(h.s[5]), o = num_of(h.s[6]);
          if (on_qpu && std::fabs(o - a) <= 0.15 * std::max(std::fabs(a), 1e-300)) {
            p.bounds_f64++;
            const int c64 = o < a ? -1 : o > a ? 1 : 0;
            if (c64 != c && std::fabs(o - a) > 1e-12 * std::fabs(a)) p.problems.push_back("bound " + h.s[0] + ": f64 and exact decimals disagree beyond rounding");
          }
        }
      } else p.bounds_range++;
    } else if (h.op == WHATIF) {
      const std::string k = fk("what_if", h.s[0]);
      p.fam[k].push_back("W|" + h.s[0] + "|mergeable|" + (h.n[0] ? "true" : "false"));
      for (size_t i = 1; i < kv.second.ops.size(); i++) {
        const Ins& t = kv.second.ops[i];
        p.fam[k].push_back("W|" + h.s[0] + "|" + t.s[0] + "|" + t.s[1] + "|" + t.s[2]);
      }
    }
  }
  for (auto& id : v.whatif_ids) { auto m = v.mid_by_id.find(id); if (m != v.mid_by_id.end()) p.mask[m->second] |= M_WHATIF; }
  // Guardrails: each lane in its tier, one actor kernel over the lanes.
  p.lanes.resize(v.lanes.size());
  actor::parallel_for(v.lanes.size(), 4, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) p.lanes[i] = eval_lane(v.lanes[i], v, on_qpu, use_fuse); });
  for (size_t i = 0; i < v.lanes.size(); i++) {
    const LaneV& l = v.lanes[i];
    if (p.lanes[i].below) { for (auto& id : l.ids) p.fam[fk("guardrails", "")].push_back("G|" + id); p.mask[l.mid] |= M_GUARDRAIL; }
    p.paths[p.lanes[i].path]++;
    if (on_qpu && use_fuse && l.fuse && l.tier != 2) p.lane_fuses_used++;
    if (l.n_eff != n_eff_of(1 + l.rs.size())) p.problems.push_back("lane " + l.key.substr(3) + ": n_eff is not the one its wires give");
    if (l.alpha != alpha_of(mm::value_of(l.m, l.e))) p.problems.push_back("lane " + l.key.substr(3) + ": alpha_eff is not the one its product gives");
    if (l.e2 != l.e && l.m != 0) p.problems.push_back("lane " + l.key.substr(3) + ": its product's exponent is not its SCALE_EXP2");
    size_t in_chunks = 0;
    for (auto& c : l.ch) in_chunks += c.k;
    if (in_chunks != l.rs.size()) p.problems.push_back("lane " + l.key.substr(3) + ": its chunks do not cover its factors");
    if (!l.circuit_ok) p.problems.push_back("lane " + l.key.substr(3) + ": its circuit is not the digest of its confidence and factors");
  }
  // Impact from each root.
  for (auto& r : v.roots) {
    auto lines = impact_lines(v, r, on_qpu, use_fuse, p.shortcuts);
    for (auto& ln : lines) { const size_t a = ln.find('|', 2) + 1, b = ln.rfind('|'); p.mask[ln.substr(a, b - a)] |= M_IMPACT; }
    p.fam[fk("impact", r)] = std::move(lines);
  }
  for (auto& kv : p.fam) std::sort(kv.second.begin(), kv.second.end());
  return p;
}
// The answers whose projections the passes recompute.
struct Checked { size_t answers = 0, same = 0; std::vector<std::string> mismatches; };
Checked check_answers(const State& st, const Pass& p) {
  Checked c;
  const std::vector<std::string> none;
  for (auto it = st.lower_bound("DA\t"); it != st.end() && it->first.compare(0, 3, "DA\t") == 0; ++it) {
    const Ins& a = it->second.ops[0];
    if (a.s[4] == hex16(0)) continue;
    const std::string arg = a.s[0] == "what_if" ? a.s[2].substr(7) : a.s[0] == "impact" ? a.s[2] : "";
    auto f = p.fam.find(mm::fkey(a.s[0], arg));
    c.answers++;
    if (hex16(mm::lines_digest(f == p.fam.end() ? none : f->second)) == a.s[4]) c.same++;
    else if (c.mismatches.size() < 8) c.mismatches.push_back(a.s[0] + " " + a.s[1] + (a.s[2].empty() ? "" : " " + a.s[2]));
  }
  return c;
}

// ---------------------------------------------------------------- growing a program, one commit at a time
struct Sizes { uint64_t raw = 0, records = 0, json = 0, wire = 0, statements = 0; };
// The versions in history order, one group per commit.
std::vector<std::vector<const mm::Version*>> by_commit(const std::vector<mm::Version>& vs) {
  std::vector<std::vector<const mm::Version*>> g;
  for (auto& v : vs) { if (g.empty() || g.back().front()->commit != v.commit || v.commit.empty()) g.push_back({}); g.back().push_back(&v); }
  return g;
}
// Where a witness points: its source's key in the state.
std::string source_key(int64_t ordinal, int64_t index) { return "4C\t" + pad(ordinal, 8) + pad(index, 6); }
struct Shape {  // what a decoded program holds, without running it
  Container c;
  State st;
  size_t commits = 0, branches = 0, capsules = 0, entities = 0, synapses = 0, relations = 0, attenuated = 0, supersedes = 0, contradicts = 0, related = 0;
  size_t meanings = 0, witnesses = 0, current = 0, restated = 0, corroborated = 0, frames = 0, statement_witnesses = 0, max_witnesses = 0, pairs = 0, lane_witnesses = 0, single_witness = 0;
  size_t lanes = 0, lane_fuses = 0, path_fuses = 0, hops = 0, checks = 0, kernels = 0, answers = 0, sources = 0, source_bytes = 0;
  std::map<std::string, size_t> ops;
  std::vector<size_t> segment_bytes;
};
using SrcName = std::function<const std::string*(const std::string&)>;  // a source's name by its key (null: unknown)
// What one item of a state adds to its counts (its frame aside: see count_state). src_name: where its witnesses' sources
// are named.
void count_item(const Item& it, Shape& s, const SrcName& src_name) {
  const Ins& h = it.ops[0];
  size_t w = 0;
  std::set<std::string> refs;
  for (auto& x : it.ops)
    if (x.op == WITNESS_APPEND) {
      const Wit y = wit_of(x);
      w++;
      s.current += y.until == 0;
      s.attenuated += y.until != 0;
      if (const std::string* n = src_name(source_key(y.ordinal, y.index))) refs.insert(*n);
    } else if (x.op == WITNESS_PAIR) s.pairs++;
    else if (x.op == WITNESS_REF) s.lane_witnesses++;
  s.witnesses += w;
  switch (h.op) {
    case GROUP_INIT:
      if (is_source(h)) { s.capsules++; for (auto& x : it.ops) if (x.op == SRC) { s.sources++; s.source_bytes += x.b.size(); } }
      else if (h.n[0] == G_ENTITY) s.entities++;
      else {
        s.meanings++;
        s.statement_witnesses += w;
        s.restated += w > 1;
        s.single_witness += w == 1;
        s.corroborated += refs.size() > 1;
        s.max_witnesses = std::max(s.max_witnesses, w);
      }
      break;
    case SYN_LINK: s.synapses++; s.relations++; break;
    case SYN_SUPERSEDE: s.synapses++; s.supersedes++; break;
    case CONFLICT_TAG: s.synapses++; s.contradicts++; break;
    case SYN_RELATED: s.synapses++; s.related++; break;
    case LANE: s.lanes++; break;
    case SYN_FUSE: (h.n[0] == F_LANE ? s.lane_fuses : s.path_fuses)++; break;
    case IMPACT_HOP: s.hops++; break;
    case CHK_BOUND: s.checks++; break;
    case RM_KERNEL: s.kernels++; break;
    case ANSWER: s.answers++; break;
    default: break;
  }
}
// The distinct slot frames among keys in order: a meaning's key starts with its frame's id, so one frame's are together.
template <class S> size_t frames_of(const S& keys) {
  size_t n = 0;
  std::string last;
  for (auto it = keys.lower_bound("3G\t"); it != keys.end() && it->first.compare(0, 3, "3G\t") == 0; ++it) {
    const size_t e = it->first.find('\t', 3);
    const std::string f = it->first.substr(3, e == std::string::npos ? std::string::npos : e - 3);
    if (n == 0 || f != last) { n++; last = f; }
  }
  return n;
}
// What a state holds, counted into s (its network, ledgers and reasoning). src_name: a source's name by its key, for one
// the state does not hold.
void count_state(const State& st, Shape& s, const SrcName& src_name = nullptr) {
  const SrcName names = [&](const std::string& k) -> const std::string* {
    auto it = st.find(k);
    if (it != st.end()) return &it->second.ops[0].s[0];
    return src_name ? src_name(k) : nullptr;
  };
  for (auto& kv : st) count_item(kv.second, s, names);
  s.frames = frames_of(st);
}
// ---------------------------------------------------------------- what a grower keeps of the network it wrote
// A grower diffs each commit's network against the last commit's, but it need not keep that network to do so: an item's
// digest says whether it changed; a ledger item's digests (of its other ops, and of each witness with its until cleared,
// with that until) say how it grew; the keys say where each item is. So it keeps those, a few words an item, and the last
// commit's fuses whole (the next commit's consolidation reads them). Digests are 128 bits, compared within one run only.
struct Dig {
  uint64_t a = 0, b = 0;  // the item's digest
  uint64_t rest = 0;      // a ledger item's ops but its witnesses
  uint8_t kind = 0;       // 1: a synapse; 2: an item with a witness ledger
  std::vector<std::pair<uint64_t, int64_t>> wits;  // a ledger item's witnesses: each one's digest (its until cleared) and until
};
// Every item's digest, by key: the keys' bytes in one buffer, a 48-byte row per item and the ledger items' witnesses in one
// array (no allocation per item). While a commit is made, rows come in any order and are found by an open-addressing table
// of row numbers; sort() puts them in key order (keys and witnesses repacked in that order, the table dropped) for the diff's
// walk and binary search. About half what a map of strings to digests takes. A commit's digests are made beside the last
// commit's, which hold most of the same keys: a row may name its key in those (put's `in`) instead of copying it, until
// sort() repacks every key into its own buffer.
class Digests {
 public:
  struct Row {  // 40 bytes: the witness count and the kind share a word
    uint64_t a = 0, b = 0, rest = 0;
    uint32_t koff = 0, klen = 0, woff = 0;
    uint32_t nw : 24, kind : 8;
    Row() : nw(0), kind(0) {}
  };
  size_t size() const { return rows_.size(); }
  std::string_view key(size_t i) const {
    const Row& r = rows_[i];
    const char* buf = r.koff & kInBase ? base_->keys_.data() : keys_.data();
    return std::string_view(buf + (r.koff & ~kInBase), r.klen);
  }
  const Row& row(size_t i) const { return rows_[i]; }
  bool same(size_t i, const Dig& d) const { return rows_[i].a == d.a && rows_[i].b == d.b; }
  Dig dig(size_t i) const {
    const Row& r = rows_[i];
    Dig d;
    d.a = r.a; d.b = r.b; d.rest = r.rest; d.kind = r.kind;
    d.wits.assign(wits_.begin() + r.woff, wits_.begin() + r.woff + r.nw);
    return d;
  }
  // The row with key k, or -1.
  long find(std::string_view k) const {
    if (sorted_) {
      const size_t i = lower_bound(k);
      return i < rows_.size() && key(i) == k ? (long)i : -1;
    }
    if (table_.empty()) return -1;
    for (size_t h = hash(k) & (table_.size() - 1);; h = (h + 1) & (table_.size() - 1)) {
      if (table_[h] == kEmpty) return -1;
      if (key(table_[h]) == k) return (long)table_[h];
    }
  }
  bool has(std::string_view k) const { return find(k) >= 0; }
  // k's digest: a new row, or the one k has replaced. `in`: k's row in `base`, a sorted set that outlives this one until
  // sort(), whose key bytes the row may name instead of copying them (-1: none).
  void put(std::string_view k, const Dig& d, const Digests* base = nullptr, long in = -1) {
    if (sorted_) { sorted_ = false; rebuild(); }
    long i = find(k);
    if (i < 0) {
      if (2 * (rows_.size() + 1) > table_.size()) { table_.assign(std::max<size_t>(1024, table_.size() * 2), kEmpty); index_all(); }
      Row r;
      r.klen = (uint32_t)k.size();
      if (base && in >= 0 && !(base->rows_[(size_t)in].koff & kInBase) && (!base_ || base_ == base)) {
        base_ = base;
        r.koff = base->rows_[(size_t)in].koff | kInBase;
      } else {
        r.koff = (uint32_t)keys_.size();
        keys_.append(k.data(), k.size());
      }
      i = (long)rows_.size();
      rows_.push_back(r);
      insert((uint32_t)i);
    }
    Row& r = rows_[(size_t)i];
    r.a = d.a; r.b = d.b; r.rest = d.rest; r.kind = d.kind;
    r.woff = (uint32_t)wits_.size(); r.nw = (uint32_t)d.wits.size();
    wits_.insert(wits_.end(), d.wits.begin(), d.wits.end());
  }
  // Rows of base (sorted, its keys its own), each as put(key, base's digest, &base, row) adds it: in bulk, the keys hashed
  // in parallel. A key this set already has is replaced, as put replaces it.
  void put_rows(const Digests& base, const std::vector<long>& rows) {
    if (rows.empty()) return;
    if (sorted_) { sorted_ = false; rebuild(); }
    std::vector<size_t> hs(rows.size());
    actor::parallel_for(rows.size(), 1024, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) hs[i] = hash(base.key((size_t)rows[i])); });
    if (2 * (rows_.size() + rows.size()) > table_.size()) {
      size_t t = std::max<size_t>(1024, table_.size());
      while (2 * (rows_.size() + rows.size()) > t) t *= 2;
      table_.assign(t, kEmpty);
      index_all();
    }
    size_t nw = 0;
    for (long r : rows) nw += base.rows_[(size_t)r].nw;
    wits_.reserve(wits_.size() + nw);
    rows_.reserve(rows_.size() + rows.size());
    for (size_t i = 0; i < rows.size(); i++) {
      const Row& from = base.rows_[(size_t)rows[i]];
      const std::string_view k = base.key((size_t)rows[i]);
      // Its slot: an empty one, or the row that has its key.
      size_t h = hs[i] & (table_.size() - 1);
      while (table_[h] != kEmpty && key(table_[h]) != k) h = (h + 1) & (table_.size() - 1);
      Row r = from;
      r.woff = (uint32_t)wits_.size();
      wits_.insert(wits_.end(), base.wits_.begin() + from.woff, base.wits_.begin() + from.woff + from.nw);
      if (table_[h] != kEmpty) {  // replaced: its key stays where it is
        Row& old = rows_[table_[h]];
        old.a = r.a; old.b = r.b; old.rest = r.rest; old.kind = r.kind; old.woff = r.woff; old.nw = r.nw;
        continue;
      }
      if (!(from.koff & kInBase) && (!base_ || base_ == &base)) {
        base_ = &base;
        r.koff = from.koff | kInBase;
      } else {
        r.koff = (uint32_t)keys_.size();
        keys_.append(k.data(), k.size());
      }
      table_[h] = (uint32_t)rows_.size();
      rows_.push_back(r);
    }
  }
  // Key order: the table dropped, the keys (the base's too, so that the base need not outlive this set) and witnesses
  // copied in that order, then the rows permuted in place and their offsets renumbered. Besides the new keys and
  // witnesses, it holds only the order (4 bytes a row) and a mark per row.
  void sort() {
    if (sorted_) return;
    std::vector<uint32_t>().swap(table_);
    std::vector<uint32_t> ord(rows_.size());
    for (size_t i = 0; i < ord.size(); i++) ord[i] = (uint32_t)i;
    // Two keys named in a sorted base (laid out there in key order) compare as their offsets: most of a commit's rows are
    // its last commit's.
    const bool in_order = base_ && base_->sorted_;
    std::sort(ord.begin(), ord.end(), [&](uint32_t x, uint32_t y) {
      const uint32_t a = rows_[x].koff, b = rows_[y].koff;
      if (in_order && (a & b & kInBase)) return a < b;
      return key(x) < key(y);
    });
    {
      std::string keys;
      std::vector<std::pair<uint64_t, int64_t>> wits;
      size_t kn = 0, wn = 0;
      for (const Row& r : rows_) { kn += r.klen; wn += r.nw; }
      keys.reserve(kn); wits.reserve(wn);
      for (uint32_t i : ord) {
        const std::string_view k = key(i);
        keys.append(k.data(), k.size());
        wits.insert(wits.end(), wits_.begin() + rows_[i].woff, wits_.begin() + rows_[i].woff + rows_[i].nw);
      }
      keys_.swap(keys); wits_.swap(wits);
    }
    // Row j becomes the old row ord[j]: each cycle of the permutation is followed once.
    std::vector<char> done(rows_.size(), 0);
    for (size_t i = 0; i < rows_.size(); i++) {
      if (done[i]) continue;
      const Row first = rows_[i];
      for (size_t j = i;;) {
        const size_t k = ord[j];
        done[j] = 1;
        if (k == i) { rows_[j] = first; break; }
        rows_[j] = rows_[k];
        j = k;
      }
    }
    uint32_t ko = 0, wo = 0;
    for (Row& r : rows_) { r.koff = ko; ko += r.klen; r.woff = wo; wo += r.nw; }
    base_ = nullptr;
    sorted_ = true;
  }
  // The first row whose key is not less than k (sorted).
  size_t lower_bound(std::string_view k) const {
    size_t lo = 0, hi = rows_.size();
    while (lo < hi) { const size_t m = (lo + hi) / 2; if (key(m) < k) lo = m + 1; else hi = m; }
    return lo;
  }
  bool sorted() const { return sorted_; }
  size_t key_bytes() const { return keys_.size(); }
  // Room for about n rows with kb bytes of keys (a commit's digests are about as many as the last commit's).
  void reserve(size_t n, size_t kb) {
    if (!rows_.empty() || !n) return;
    n += n / 8;
    rows_.reserve(n);
    keys_.reserve(kb / 8);  // the new keys' (the others are named in the last commit's)
    size_t t = 1024;
    while (t < 2 * n) t *= 2;
    table_.assign(t, kEmpty);
    sorted_ = false;
  }
  size_t bytes() const { return keys_.capacity() + wits_.capacity() * sizeof(wits_[0]) + rows_.capacity() * sizeof(Row) + table_.capacity() * 4; }
  // Its native image (src/image.cpp): a set whose keys are all its own (sorted, or never given a base), whole.
  bool own_keys() const { for (const Row& r : rows_) if (r.koff & kInBase) return false; return true; }
  template <class A> void image(A& a) { a(keys_, wits_, rows_, table_, sorted_); if constexpr (A::kReading) base_ = nullptr; }

 private:
  static constexpr uint32_t kEmpty = UINT32_MAX;
  std::string keys_;
  std::vector<std::pair<uint64_t, int64_t>> wits_;
  std::vector<Row> rows_;
  std::vector<uint32_t> table_;
  bool sorted_ = true;  // an empty set is in order
  static constexpr uint32_t kInBase = 0x80000000u;  // koff names a key in base_'s buffer
  const Digests* base_ = nullptr;
  static size_t hash(std::string_view k) { return (size_t)cap::fnv64(k.data(), k.size()); }
  void insert(uint32_t i) {
    size_t h = hash(key(i)) & (table_.size() - 1);
    while (table_[h] != kEmpty) h = (h + 1) & (table_.size() - 1);
    table_[h] = i;
  }
  void index_all() { for (uint32_t i = 0; i < rows_.size(); i++) insert(i); }
  void rebuild() {
    size_t n = 1024;
    while (n < 2 * (rows_.size() + 1)) n *= 2;
    table_.assign(n, kEmpty);
    index_all();
  }
};
size_t frames_of(const Digests& d) {  // sorted
  size_t n = 0;
  std::string_view last;
  for (size_t i = d.lower_bound("3G\t"); i < d.size() && d.key(i).compare(0, 3, "3G\t") == 0; i++) {
    const std::string_view k = d.key(i);
    const size_t e = k.find('\t', 3);
    const std::string_view f = k.substr(3, e == std::string_view::npos ? std::string_view::npos : e - 3);
    if (n == 0 || f != last) { n++; last = f; }
  }
  return n;
}
Dig dig_of(const Item& it) {
  Dig d;
  const Ins& h = it.ops[0];
  const bool ledger = has_ledger(h);
  d.kind = (is_synapse(h) ? 1 : 0) | (ledger ? 2 : 0);
  H128 all, rest;
  all.num(it.ops.size());
  size_t nrest = 0;
  for (auto& x : it.ops) {
    all.op(x);
    if (!ledger) continue;
    if (x.op == WITNESS_APPEND && x.n.size() > 7) {
      H128 w;
      w.op(x, true);
      d.wits.push_back({w.a ^ (w.b * 0x9e3779b97f4a7c15ULL), x.n[7]});
    } else { rest.op(x); nrest++; }
  }
  d.a = all.a; d.b = all.b;
  if (ledger) { rest.num(nrest); d.rest = rest.a ^ (rest.b * 0x9e3779b97f4a7c15ULL); }
  return d;
}
// How a ledger item grew, from the digests of what it was (a) and is (d) and what it is (b): as ledger_grew decides it.
bool ledger_grew(const Dig& a, const Dig& d, const Item& b, int64_t i, std::vector<Ins>& out) {
  if (!(a.kind & 2) || !(d.kind & 2) || a.rest != d.rest || d.wits.size() < a.wits.size()) return false;
  std::vector<Ins> o;
  for (size_t j = 0; j < a.wits.size(); j++) {
    if (a.wits[j] == d.wits[j]) continue;
    if (a.wits[j].second != 0 || d.wits[j].second <= 0 || a.wits[j].first != d.wits[j].first) return false;
    o.push_back(mk(SYN_ATTENUATE, {}, {i, (int64_t)j, d.wits[j].second}));
  }
  size_t j = 0;
  for (auto& x : b.ops) {
    if (x.op != WITNESS_APPEND || j++ < a.wits.size()) continue;
    Ins y = x;
    y.n[0] = W_REF;
    y.n.insert(y.n.begin() + 1, i);
    o.push_back(std::move(y));
  }
  for (auto& x : o) out.push_back(std::move(x));
  return true;
}
// A grower's segment ops: the last commit's items (their digests `a`) turned into `b` (digests `nb`), as diff gives them. A
// source stays from the commit that added it: b holds only the sources its commit adds, and one it lacks is not dropped.
// Its items' ops are moved into the segment's: b is spent.
// A commit's changed items as it keeps them: by key, each with the key it is written in (emit_key; empty when the same) and
// its bytes.
struct Packed { std::string ek, bytes; };
using Kept = std::map<std::string, Packed>;
Item take(Item& it) { return std::move(it); }
Item take(Packed& p) {
  Item it = unpack(p.bytes);
  std::string().swap(p.bytes);
  return it;
}
std::string written_key(const std::string& k, const Item& it, bool by_witness) { return emit_key(k, it, by_witness); }
std::string written_key(const std::string& k, const Packed& p, bool) { return p.ek.empty() ? k : p.ek; }
// b: the items that changed and the new ones, whole (State) or as bytes (Kept); each is taken as it is written.
// Appended to v.
size_t op_count(const Item& it) { return it.ops.size(); }
size_t op_count(const Packed& p) { size_t i = 0; return (size_t)unpack_u(p.bytes, i); }
template <class B> void diff_into(std::vector<Ins>& v, const Digests& a, const Digests& nb, B& b, bool by_witness) {  // a and nb sorted
  {
    // The ops' room, reserved once: each drop one op, each changed or new item its ops and a reference (a growing vector
    // would hold up to twice that while it moves).
    size_t n = v.size(), j = 0;
    for (size_t i = 0; i < a.size(); i++) {
      const std::string_view k = a.key(i);
      while (j < nb.size() && nb.key(j) < k) j++;
      n += j == nb.size() || nb.key(j) != k;
    }
    for (auto& kv : b) n += op_count(kv.second) + 1;
    v.reserve(n);
  }
  size_t j = 0;
  for (size_t i = 0; i < a.size(); i++) {
    const std::string_view k = a.key(i);
    while (j < nb.size() && nb.key(j) < k) j++;
    if (j == nb.size() || nb.key(j) != k) {
      if (k.compare(0, 3, "4C\t") != 0) v.push_back(mk(a.row(i).kind & 1 ? SYN_RETRACT : DROP_OP, {}, {(int64_t)i}));
    } else if (!(nb.row(j).a == a.row(i).a && nb.row(j).b == a.row(i).b)) {
      Item it = take(b.at(std::string(k)));
      if (!ledger_grew(a.dig(i), nb.dig(j), it, (int64_t)i, v)) {
        v.push_back(mk(PATCH_OP, {}, {(int64_t)i}));
        for (auto& y : it.ops) v.push_back(std::move(y));
      }
    }
  }
  std::vector<std::pair<std::string, typename B::mapped_type*>> fresh;
  for (auto& kv : b) if (!a.has(kv.first)) fresh.push_back({written_key(kv.first, kv.second, by_witness), &kv.second});
  if (by_witness) std::sort(fresh.begin(), fresh.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
  // The new items unpacked a block at a time in one fused launch (each reads only its own bytes), appended in order.
  const size_t kBlock = 4096;
  for (size_t f0 = 0; f0 < fresh.size(); f0 += kBlock) {
    const size_t f1 = std::min(fresh.size(), f0 + kBlock);
    std::vector<Item> its = actor::parallel_map<Item>(f1 - f0, 64, [&](size_t k) { return take(*fresh[f0 + k].second); });
    for (auto& it : its)
      for (auto& y : it.ops) v.push_back(std::move(y));
  }
}
// ---------------------------------------------------------------- derived segments (lossless-full, format 2)
// The options a derived segment is rebuilt with: everything in Opt that changes the ops (not the cap on pipeline bytes, a
// run-time setting). The branch name is last: it may hold any character.
std::string opts_text(const Opt& o) {
  return std::string("answers=") + (o.answers ? "1" : "0") + ";kernels=" + (o.kernels ? "1" : "0") + ";whatif=" + (o.whatif ? "1" : "0") + ";threshold=" + dbl(o.threshold) +
         ";margin=" + dbl(o.margin) + ";roots=" + std::to_string(o.roots) + ";max_dense_qubits=" + std::to_string(o.caps.max_dense_qubits) + ";branch=" + o.branch;
}
bool opts_of(const std::string& t, Opt& o) {
  const size_t b = t.find(";branch=");
  if (b == std::string::npos) return false;
  o.branch = t.substr(b + 8);
  std::map<std::string, std::string> kv;
  for (size_t a = 0, e; a < b; a = e + 1) {
    e = t.find(';', a);
    if (e == std::string::npos || e > b) e = b;
    const size_t eq = t.find('=', a);
    if (eq == std::string::npos || eq > e) return false;
    kv[t.substr(a, eq - a)] = t.substr(eq + 1, e - eq - 1);
  }
  for (const char* k : {"answers", "kernels", "whatif", "threshold", "margin", "roots", "max_dense_qubits"}) if (!kv.count(k)) return false;
  o.answers = kv["answers"] == "1"; o.kernels = kv["kernels"] == "1"; o.whatif = kv["whatif"] == "1";
  o.threshold = num_of(kv["threshold"]); o.margin = num_of(kv["margin"]); o.roots = (size_t)atoll(kv["roots"].c_str());
  o.caps.max_dense_qubits = atoi(kv["max_dense_qubits"].c_str());
  return opts_text(o) == t;
}
// A segment's ops as one digest: their encoding from an empty pool (the same ops, the same bytes, wherever they are).
uint64_t ops_digest(const std::vector<Ins>& ops) { Writer x; return fnv(x.body(ops)); }
// The items a synaptic-compact program that rebuilds its derived ops does not store: its fused hot paths and its decision
// kernels (rebuilt on load: the fuses from the commits' passes, as the replay checks them; the kernels from the options).
bool rebuilt_key(std::string_view k) { return k.compare(0, 3, "CF\t") == 0 || k.compare(0, 3, "2K\t") == 0; }
// A segment's ops on `prev` (n items, the r-th one's key key_at(r)) without those items, or the references to them.
// The runs [i, j) of ops an elided segment keeps (the head's run first).
template <class K> std::vector<std::pair<size_t, size_t>> elided_runs(size_t n, K key_at, const std::vector<Ins>& ops) {
  std::vector<std::pair<size_t, size_t>> v = {{0, 1}};
  for (size_t i = 1; i < ops.size();) {
    const Ins& x = ops[i];
    size_t j = i + 1;
    bool out = false;
    if (is_ref(x)) {
      const int64_t r = ref_index(x);
      out = r >= 0 && (size_t)r < n && rebuilt_key(key_at((size_t)r));
      if (x.op == PATCH_OP) while (j < ops.size() && (j == i + 1 || (!is_head(ops[j]) && !is_ref(ops[j])))) j++;
    } else if (is_head(x)) {
      while (j < ops.size() && !is_head(ops[j]) && !is_ref(ops[j])) j++;
      out = x.op == SYN_FUSE || x.op == RM_KERNEL;
    }
    if (!out) v.push_back({i, j});
    i = j;
  }
  return v;
}
template <class K> std::vector<Ins> elided_ops(size_t n, K key_at, const std::vector<Ins>& ops) {
  std::vector<Ins> v;
  for (auto [a, b] : elided_runs(n, key_at, ops)) for (size_t k = a; k < b; k++) v.push_back(ops[k]);
  return v;
}
std::vector<Ins> elided_ops(const State& prev, const std::vector<Ins>& ops) {
  std::vector<const std::string*> keys;
  keys.reserve(prev.size());
  for (auto& kv : prev) keys.push_back(&kv.first);
  return elided_ops(keys.size(), [&](size_t r) { return std::string_view(*keys[r]); }, ops);
}
std::vector<Ins> elided_ops(const Digests& prev, const std::vector<Ins>& ops) {  // sorted
  return elided_ops(prev.size(), [&](size_t r) { return prev.key(r); }, ops);
}
// The same, in place: the kept runs (in order) moved to the front of ops, the rest dropped.
std::vector<Ins> elided_ops(const Digests& prev, std::vector<Ins>&& ops) {  // sorted
  size_t w = 0;
  for (auto [a, b] : elided_runs(prev.size(), [&](size_t r) { return prev.key(r); }, ops))
    for (size_t k = a; k < b; k++, w++) if (w != k) ops[w] = std::move(ops[k]);
  ops.resize(w);
  return std::move(ops);
}
struct Grower {
  Opt opt;
  Codec codec;          // how the program writes its ops (the header's)
  bool derive = false;  // lossless-full, format 2: each segment stores its sources and the digest of its ops
  bool elide = false;   // synaptic-compact, rebuild: each segment stores its ops but its fuses and kernels, and that digest
  bool dry = false;     // rebuilding a program's ops: nothing is written, each segment's ops are kept in `last`
  std::vector<Ins> last;
  std::string wire;    // the header and every segment so far
  Writer w;            // the pool so far
  Writer ws;           // format 4: the sources parts' own pool
  std::string dict;    // the DEFLATE dictionary: the bodies' tail
  std::string sdict;   // format 4: the sources parts' (their bodies' tail)
  uint64_t prev = 0;   // the last chain digest
  Digests st;          // the state after the last commit, as digests (every item's, the sources' included)
  State cf;            // its fuses, whole (the next commit's consolidation reads them)
  State metas_st;      // its metadata items
  Shape counts;        // what its network holds (the sources aside: they are counted below)
  std::unordered_map<std::string, std::string> src_names;  // every source's name by its key
  std::unordered_map<std::string, std::string> sha1_of;    // each source's latest register's SHA-1, by its ref (format 4)
  size_t caps_total = 0, srcs_total = 0, src_bytes_total = 0;
  Hebb hebb;
  Follow follow;                       // what the next commit's reasoning reads of this one's groups and lanes
  std::shared_ptr<FollowIn> followed;  // (while a commit closes) what its reasoning kept
  int64_t ordinal = 0;
  std::string last_commit;
  KB kb;               // the knowledge so far
  Ledger led;          // its statements' and relations' occurrences
  Sizes sz;
  size_t branches = 0;
  std::vector<size_t> ends;  // the program's size after each commit this grower added
  std::map<std::string, size_t> op_counts;  // every segment's full ops by name (what a reader rebuilds), for its telemetry
  size_t rebuilt_fuses = 0, rebuilt_kernels = 0;  // of them, the fuses and kernels a synaptic-compact reader rebuilds
  bool read_ok = true;  // false: the versions could not be read (the stream said so)
  size_t versions = 0;  // the versions its commits added
  // Once the program is written: frees what only growing it needs (the knowledge and its occurrences, the digests, the
  // writer's tables, the Hebbian counts, the fuses), so reading the program back for its telemetry adds to nothing. The
  // wire, the counts and the metadata stay.
  void finish() {
    kb = KB();
    led = Ledger();
    st = Digests();
    follow = Follow();
    cf.clear();
    w = Writer();
    ws = Writer();
    hebb = Hebb();
    std::string().swap(dict);
    std::string().swap(sdict);
    decltype(src_names)().swap(src_names);
    release_memory();
  }
  void begin(const Opt& o) {
    bounded_heap();
    opt = o;
    codec = effective_codec(o.profile, o.codec);
    derive = o.profile == LOSSLESS && codec.rebuild;
    elide = o.profile == COMPACT && codec.rebuild;
    w.codec = ws.codec = codec;
    wire = header(o.profile, o.deflate ? F_DEFLATE : 0, o.version, codec.bits());
    prev = fnv(wire);
  }
  // What a derived segment stores: its head, the source items it adds (their raw bytes, and a record re-analysis would not
  // give), and SYN_DERIVED (the options, the digest of every op and their count). The reader rebuilds the rest.
  std::vector<Ins> stored_form(const std::vector<Ins>& ops) const {
    std::vector<Ins> v = {ops[0]};
    for (size_t i = 1; i < ops.size(); i++) {
      if (!is_head(ops[i]) || !is_source(ops[i])) continue;
      v.push_back(ops[i]);
      for (size_t j = i + 1; j < ops.size() && !is_head(ops[j]) && !is_ref(ops[j]); j++) v.push_back(ops[j]);
    }
    v.push_back(mk(SYN_DERIVED, {opts_text(opt), hex16(ops_digest(ops))}, {(int64_t)ops.size()}));
    return v;
  }
  // One segment's ops on the state `st` (the last commit's, or a branch's base).
  // ops are taken: a segment's ops are let go as they are written.
  void emit(int kind, std::vector<Ins> ops) {
    if (dry) { last = std::move(ops); return; }
    for (auto& x : ops) {
      op_counts[def_of(x.op)->name]++;
      if (elide) { rebuilt_fuses += x.op == SYN_FUSE; rebuilt_kernels += x.op == RM_KERNEL; }
    }
    std::vector<Ins> v;  // what the segment stores
    if (derive) v = stored_form(ops);
    else if (elide) {
      const uint64_t dg = ops_digest(ops);
      const size_t n = ops.size();
      v = elided_ops(st, std::move(ops));
      v.push_back(mk(SYN_DERIVED, {opts_text(opt), hex16(dg)}, {(int64_t)n}));
    } else v = std::move(ops);
    std::vector<Ins>().swap(ops);  // written: only the bodies are read below
    if (opt.version >= 4) {  // its sources in a part of their own
      std::vector<Ins> src;
      size_t splice = 0;
      split_sources(v, src, splice);
      const size_t from = ws.n;
      const std::string sbody = ws.body(src);
      std::vector<Ins>().swap(src);
      // The sources part is deflated by the helper actors while the rest of the segment is written on this thread.
      std::unique_ptr<mm::z::DeflateLater> sz_later(opt.deflate && !sbody.empty() ? new mm::z::DeflateLater(sdict, sbody) : nullptr);
      w.adopt(ws.slot, from);  // the rest of the segment names the sources' strings by their slots
      const std::string body = w.body(v);
      std::vector<Ins>().swap(v);
      const std::string payload = opt.deflate ? mm::z::deflate_dict(dict, body) : body;
      const std::string spayload = sz_later ? sz_later->take() : sbody;
      sz_later.reset();
      const uint64_t digest = chain4(prev, body, sbody);
      wire += segment4_of(kind, body, payload, sbody, spayload, splice, digest);
      prev = digest;
      dict = body.size() >= kDictBytes ? body.substr(body.size() - kDictBytes) : tail(dict + body, kDictBytes);
      sdict = sbody.size() >= kDictBytes ? sbody.substr(sbody.size() - kDictBytes) : tail(sdict + sbody, kDictBytes);
      return;
    }
    const std::string body = w.body(v);
    std::vector<Ins>().swap(v);
    wire += segment(kind, body, prev, opt.deflate, dict);
    prev = chain(prev, body);
    dict = body.size() >= kDictBytes ? body.substr(body.size() - kDictBytes) : tail(dict + body, kDictBytes);
  }
  std::vector<Item> metas() const {
    std::vector<std::pair<std::string, std::string>> m = {
        {"release", kReleaseVersion}, {"analyzer", kAnalyzerVersion}, {"schema", kSchemaVersion}, {"profile", profile_name(opt.profile)},
        {"max_dense_qubits", std::to_string(opt.caps.max_dense_qubits)}, {"raw_source_bytes", std::to_string(sz.raw)}, {"record_bytes", std::to_string(sz.records)},
        {"capsule_json_bytes", std::to_string(sz.json)}, {"capsule_wire_bytes", std::to_string(sz.wire)}, {"statements", std::to_string(sz.statements)},
        {"threshold", dbl(opt.threshold)}, {"margin", dbl(opt.margin)}, {"roots", std::to_string(opt.roots)}, {"answers", opt.answers ? "1" : "0"},
        {"kernels", opt.kernels ? "1" : "0"}, {"whatif", opt.whatif ? "1" : "0"}};
    if (!opt.branch.empty()) m.push_back({"branch", opt.branch});
    std::vector<Item> v;
    for (auto& kv : m) { Item it; it.ops.push_back(mk(META, {kv.first, kv.second})); v.push_back(std::move(it)); }
    return v;
  }
  // Where a commit's items go as they are made: put(key, item). An item whose key was already put is dropped, as an
  // emplace would drop it, unless it replaces (the metadata).
  struct Sink {
    virtual ~Sink() = default;
    virtual void put(const std::string& key, Item&& it, bool replace = false) = 0;
    // A block of items in order, as put takes them one at a time; first(key, item) is run on each before (it reads only
    // the item and fills in its key).
    using First = std::function<void(std::string&, Item&)>;
    virtual void put_all(std::vector<std::pair<std::string, Item>>& v, const First& first) {
      for (auto& kv : v) { first(kv.first, kv.second); put(kv.first, std::move(kv.second)); }
      v.clear();
    }
  };
  // Every item, whole (a what-if branch's network).
  struct Collect : Sink {
    State next;
    void put(const std::string& key, Item&& it, bool replace = false) override {
      if (replace) next[key] = std::move(it);
      else next.emplace(key, std::move(it));
    }
  };
  // A commit's items, each counted, observed (a lane's pass) and digested as it comes; only those that differ from the last
  // commit's, and the new ones, are kept whole: the segment's ops are written from them. So a commit never holds its whole
  // network, only what changed in it.
  struct Stream : Sink {
    Grower& g;
    Kept keep;     // the items that changed, as bytes
    Digests nb;    // every item's digest
    Shape counts;  // what the network holds (its frames are counted from the keys)
    State cf;      // its fuses
    View v;        // what the lanes' tiers read (threshold, open conflicts, what-ifs) and the impact graph
    std::vector<std::pair<std::string, std::string>> roots;  // the impact answers' roots, by their keys
    Counts lane;
    std::map<std::string, Item> due;
    explicit Stream(Grower& gr) : g(gr) { nb.reserve(g.st.size(), g.st.key_bytes()); }
    // What put makes of an item before it touches the stream: its digest, its row in the last commit's network and, when it
    // differs from that, its bytes. It only reads, so a block of items is made ready in one fused launch, then put in order.
    struct Ready { Dig d; long old = -1; bool same = false; std::string ek, bytes; };
    Ready ready(const std::string& key, const Item& it) const {
      Ready r;
      r.d = dig_of(it);
      r.old = g.st.find(key);
      r.same = r.old >= 0 && g.st.same((size_t)r.old, r.d);
      if (r.same) return r;
      r.ek = emit_key(key, it, g.codec.tables);
      if (r.ek == key) r.ek.clear();
      r.bytes = pack(it);
      return r;
    }
    void put(const std::string& key, Item&& it, bool replace = false) override {
      if (!replace && nb.has(key)) return;
      Ready r = ready(key, it);
      put_ready(key, std::move(it), std::move(r));
    }
    void put_all(std::vector<std::pair<std::string, Item>>& v, const First& first) override {
      std::vector<Ready> rs = actor::parallel_map<Ready>(v.size(), 16, [&](size_t i) {
        first(v[i].first, v[i].second);
        return ready(v[i].first, v[i].second);
      });
      for (size_t i = 0; i < v.size(); i++)
        if (!nb.has(v[i].first)) put_ready(v[i].first, std::move(v[i].second), std::move(rs[i]));
      v.clear();
    }
    // A new item (its key not put yet), made ready.
    void put_ready(const std::string& key, Item&& it, Ready&& r) {
      const Ins& h = it.ops[0];
      if (is_source(h)) {
        g.src_names[key] = h.s[0];
        if (is_register(h)) g.sha1_of[mm::unlex(h.s[0])] = h.s[3];
        g.caps_total++;
        for (auto& y : it.ops) if (y.op == SRC) { g.srcs_total++; g.src_bytes_total += y.b.size(); }
      }
      count_item(it, counts, [&](const std::string& k) -> const std::string* { auto n = g.src_names.find(k); return n == g.src_names.end() ? nullptr : &n->second; });
      if (h.op == SIN2_AMP) { v.t = num_of(h.s[0]); v.bnd = num_of(h.s[1]); }
      else if (h.op == CONFLICT_TAG && h.s[3] == "open") {
        v.open_ids.insert(h.s[0]); v.open_ids.insert(h.s[1]);
        for (size_t i = 1; i < it.ops.size(); i++) { v.open_ids.insert(it.ops[i].s[0]); v.open_ids.insert(it.ops[i].s[1]); }
      } else if (h.op == WHATIF)
        for (size_t i = 1; i < it.ops.size(); i++) {
          const std::string& k = it.ops[i].s[2];
          for (size_t a = 0, b; a <= k.size(); a = b + 1) { b = k.find_first_of("|,", a); if (b == std::string::npos) b = k.size(); if (b > a) v.whatif_ids.insert(k.substr(a, b - a)); }
        }
      else if (h.op == IMPACT_HOP) v.adj[h.s[0]].push_back(h.s[1]);
      else if (h.op == ANSWER && h.s[0] == "impact") roots.push_back({key, h.s[2]});
      else if (h.op == LANE) { LaneV l = lane_view(key, it); lane_tier(v, l); observe_lane(g.hebb, l, lane, due); }
      else if (h.op == META) g.metas_st[key] = it;
      else if (h.op == SYN_FUSE) cf[key] = it;
      nb.put(key, r.d, &g.st, r.old);
      if (r.same) { keep.erase(key); return; }
      Packed& p = keep[key];
      p.ek = std::move(r.ek);
      p.bytes = std::move(r.bytes);
    }
    // An item carried from the last commit (row in its digests): as put would take it, its digest the last commit's and
    // its counts and pass from what was kept of it.
    void carry_groups(const std::vector<long>& rows, const std::vector<const GroupMemo*>& ms) {
      for (const GroupMemo* m : ms) {
        counts.witnesses += m->w;
        counts.current += m->cur;
        counts.attenuated += m->w - m->cur;
        counts.meanings++;
        counts.statement_witnesses += m->w;
        counts.restated += m->w > 1;
        counts.single_witness += m->w == 1;
        counts.corroborated += m->corr;
        counts.max_witnesses = std::max(counts.max_witnesses, (size_t)m->w);
      }
      nb.put_rows(g.st, rows);
    }
    // Lanes: each one's tier and pass (its key hashed in parallel), and its fuse when one is due (made in parallel).
    void carry_lanes(const std::vector<long>& rows, const std::vector<const LaneMemo*>& ms, const std::vector<char>& flags) {
      const size_t n = rows.size();
      std::vector<Counts::Key> hs(n);
      actor::parallel_for(n, 1024, [&](size_t b, size_t e) { for (size_t i = b; i < e; i++) hs[i] = Counts::key(g.st.key((size_t)rows[i])); });
      std::vector<uint32_t> fuse;  // the ones a fuse is due for
      for (size_t i = 0; i < n; i++) {
        const LaneMemo& m = *ms[i];
        counts.lanes++;
        counts.lane_witnesses += m.n;
        const int tier = tier_of(v, m.cat != 0, mm::value_of(m.m, m.e), m.nrs, [&] { return flags[i] != 0; });
        if (observe_count(g.hebb, hs[i], m.sig, lane) >= kFuseAfter && lane_fusable(m.nrs, tier)) fuse.push_back((uint32_t)i);
      }
      std::vector<std::pair<std::string, Item>> fs = actor::parallel_map<std::pair<std::string, Item>>(fuse.size(), 256, [&](size_t k) {
        const size_t i = fuse[k];
        const std::string_view key = g.st.key((size_t)rows[i]);
        const size_t t = key.find('\t', 3);
        Item f = lane_fuse(std::string(key.substr(3, t - 3)), std::string(key.substr(t + 1)), ms[i]->m, ms[i]->e, ms[i]->nrs);
        std::string fk = key_of(f.ops[0], 0, 0);
        return std::make_pair(std::move(fk), std::move(f));
      });
      for (auto& kv : fs) due.emplace(std::move(kv.first), std::move(kv.second));
      nb.put_rows(g.st, rows);
    }
    // The paths' passes once every item is in, and the fuses due (put as items).
    void consolidate(const State& had) {
      for (auto& kv : v.adj) std::sort(kv.second.begin(), kv.second.end());
      std::sort(roots.begin(), roots.end());
      for (auto& r : roots) v.roots.push_back(r.second);
      for (auto& kv : observe_paths(g.hebb, v, fuses_of(had), std::move(lane), std::move(due))) put(kv.first, std::move(kv.second));
      nb.sort();
      counts.frames = frames_of(nb);
    }
  };
  // The wording frames of the statements added since `from`, fixed as this commit reads them (Fact::fr): the words where the
  // program keeps them, otherwise the form it writes (the words, or their token where that is shorter).
  // keys: the statements' skeleton keys from their text, when the knowledge holds them without it (format 4).
  void fix_frames(KB& k, size_t from, const std::vector<std::string>& keys = {}) const {
    if (from >= k.facts.size()) return;
    const bool words = codec.frames == FR_KEEP;
    const std::vector<std::string> fr = actor::parallel_map<std::string>(k.facts.size() - from, 64, [&](size_t i) {
      const Fact& f = k.facts[from + i];
      if (!f.fr.empty()) return f.fr;
      const std::string w = wording_frame(k, f, i < keys.size() ? &keys[i] : nullptr);
      return words ? w : frame_compact(w);
    });
    for (size_t i = 0; i < fr.size(); i++) k.facts[from + i].fr = fr[i];
  }
  // A version into the knowledge: its statement table from format 4 (its statements' skeleton keys from the text into
  // keys, in the knowledge's order), its record before.
  void know(KB& k, const CapsuleIn& in, const std::string& commit, long time, std::vector<std::string>& keys) const {
    if (in.prepared) {
      if (in.known.t == 'o') add_record(k, in.known, commit, time);
      keys.insert(keys.end(), in.keys.begin(), in.keys.end());
      return;
    }
    Parser p(opt.version >= 4 ? in.table : in.record);
    const J j = p.all();
    if (j.t == 'o') add_record(k, j, commit, time);
    if (opt.version >= 4) for (auto& x : text_keys(in.record)) keys.push_back(std::move(x));
  }
  // What know reads, parsed ahead (in a kernel: it reads only the version's own bytes).
  void prepare(CapsuleIn& in) const {
    Parser p(opt.version >= 4 ? in.table : in.record);
    in.known = p.all();
    if (opt.version >= 4) in.keys = text_keys(in.record);
    in.prepared = true;
  }
  // The meaning network and reasoning items of the knowledge in kb, then the metadata, into out.
  // follow (a commit's stream): the reasoning follows the commit (see FollowIn); what it keeps goes to followed.
  void reason_into(Sink& out, KB& k, const Ledger& l, Stream* follow_out = nullptr) {
    mm::own_workspace(k);
    // Following the commit, the conflict scan does too: its buckets stay from commit to commit (see with_kb).
    const bool keep_scan = follow_out && g_follow;
    changed(k, !keep_scan);
    std::unique_ptr<FollowIn> fo;
    if (follow_out && g_follow) {
      fo.reset(new FollowIn());
      // The last commit's groups and lanes, if what was kept of them is for its digests (one memo a row).
      const size_t g0 = st.lower_bound("3G\t"), l0 = st.lower_bound("9L\t");
      size_t g1 = g0, l1 = l0;
      while (g1 < st.size() && st.key(g1).compare(0, 3, "3G\t") == 0) g1++;
      while (l1 < st.size() && st.key(l1).compare(0, 3, "9L\t") == 0) l1++;
      if (follow.ok && st.sorted() && follow.groups.size() == g1 - g0 && follow.lanes.size() == l1 - l0) {
        fo->groups.reserve(g1 - g0);
        for (size_t r = g0; r < g1; r++) {
          const std::string_view key = st.key(r);
          if (key.size() < 43) { fo->groups.clear(); break; }
          fo->groups.push_back({mid_bytes(key.substr(key.size() - 40)), (long)r, &follow.groups[r - g0]});
        }
        std::sort(fo->groups.begin(), fo->groups.end(), [](const FollowIn::OldGroup& a, const FollowIn::OldGroup& b) { return a.mid < b.mid; });
        fo->lanes.reserve(l1 - l0);
        for (size_t r = l0; r < l1; r++) fo->lanes.push_back({st.key(r), (long)r, &follow.lanes[r - l0]});
      }
      fo->carry_groups = [follow_out](const std::vector<long>& r, const std::vector<const GroupMemo*>& m) { follow_out->carry_groups(r, m); };
      fo->carry_lanes = [follow_out](const std::vector<long>& r, const std::vector<const LaneMemo*>& m, const std::vector<char>& f) { follow_out->carry_lanes(r, m, f); };
      fo->open_ids = &follow_out->v.open_ids;
      fo->whatif_ids = &follow_out->v.whatif_ids;
      fo->src_name = [this](const std::string& key) -> const std::string* { auto n = src_names.find(key); return n == src_names.end() ? nullptr : &n->second; };
    }
    followed.reset();
    const ScanState* had = k.d.scan_state.get();
    mm::with_kb(k, [&] {
      // No sentence's words in a compact program: a long frame is its token, or there is no frame.
      const bool frames = opt.profile == COMPACT && codec.frames != FR_KEEP;
      // The items go to out a block at a time: each one's frame and key, and what out makes of it, in one fused launch.
      const Sink::First first = [&](std::string& key, Item& it) {
        if (frames && is_meaning(it.ops[0])) it.ops[0].s[3] = codec.frames == FR_DROP ? std::string() : frame_compact(it.ops[0].s[3]);
        key = key_of(it.ops[0], ordinal, 0);
      };
      std::vector<std::pair<std::string, Item>> block;
      const Emit put = [&](Item&& it) {
        block.emplace_back(std::string(), std::move(it));
        if (block.size() >= 4096) out.put_all(block, first);
      };
      if (fo) fo->sync = [&] { if (!block.empty()) out.put_all(block, first); };
      Meanings M = meaning_items(g_kb, l, put, fo.get());
      release_memory();  // the grouping's scratch
      reasoning_items(opt, std::move(M), put, fo.get());
      out.put_all(block, first);
      if (fo) {
        g_carried_groups += fo->carried_groups; g_made_groups += fo->group_memos.size() - fo->carried_groups;
        g_carried_lanes += fo->carried_lanes; g_made_lanes += fo->lane_memos.size() - fo->carried_lanes;
        fo->sync = nullptr;
        followed = std::move(fo);
      }
    }, keep_scan);
    if (keep_scan) (had && k.d.scan_state.get() == had ? g_scans_followed : g_scans_whole)++;
    changed(k, !keep_scan);  // the reasoner's caches (guardrails, the conflict scan, graphs) are rebuilt by the next commit's reasoning
    for (auto& it : metas()) { const std::string key = key_of(it.ops[0], ordinal, 0); out.put(key, std::move(it), true); }
  }
  // A source version taken from another program (a merge, without text): its register item (the register, its blades
  // and its statement table) and where that program has its statements and relations: each one's span hash (and a
  // statement's frame) by its id and span.
  struct RegIn {
    using Span = std::tuple<std::string, int64_t, int64_t, int64_t>;  // id, line, offset, length
    Item item;
    std::map<Span, std::pair<int64_t, std::string>> stmts;  // span hash, frame
    std::map<Span, int64_t> rels;                            // span hash
  };
  // One commit: its versions become source items, the knowledge grows, the reasoning is redone on it, and the segment holds
  // only what changed. It is made a piece at a time: open_commit, then its versions as they come (add_versions) and the
  // registers it takes from another program (add_registers), then close_commit. add() is the three for a whole commit.
  std::shared_ptr<Stream> open_;  // (a grower is copied only between commits) the commit's network as it is made: the sources it adds (the earlier ones stay in st), then the rest
  size_t open_f0 = 0, open_n = 0;  // the knowledge's facts before the commit; the versions it has
  std::string open_id;
  long long open_time = 0;
  std::vector<std::string> open_keys;  // its statements' skeleton keys from their text (format 4), in the knowledge's order
  void open_commit(const std::string& commit, long long time) {
    ordinal++;
    metas_st.clear();
    open_.reset(new Stream(*this));
    open_f0 = kb.facts.size();
    open_n = 0;
    open_id = commit;
    open_time = time;
    open_keys.clear();
  }
  bool commit_open() const { return (bool)open_; }
  // Versions into the open commit. consume: the caller drops them after this (a stream), so their sources and records are
  // given back once they are in the knowledge and the ledger.
  void add_versions(const std::vector<const mm::Version*>& group, bool consume = false) {
    Stream& out = *open_;
    versions += group.size();
    // One pipelined launch: each version's source item and statement table, the sizes its 1.x capsule would have had, and
    // what the stream makes of its item, made in parallel; the knowledge, the ledger and the stream take them in order as
    // they are done (the knowledge grows from one version while the next ones are analyzed).
    std::vector<std::string> keys(group.size());
    std::vector<Stream::Ready> rs(group.size());
    std::vector<CapsuleIn> ins(group.size());
    const size_t n0 = open_n;
    auto analyze = [&](size_t b, size_t e) {
      for (size_t i = b; i < e; i++) {
        CapsuleIn k = capsule_in(*group[i], opt);
        prepare(k);
        const cap::Capsule c = cap::build(group[i]->commit, group[i]->time, k.record);
        k.json = cap::to_json(c).size() + 1;
        k.wire = cap::to_wire(c).size();
        k.statements = c.prov.size();
        keys[i] = key_of(k.item.ops[0], ordinal, n0 + i);
        rs[i] = out.ready(keys[i], k.item);
        ins[i] = std::move(k);
      }
    };
    actor::ordered_for(group.size(), 1, analyze, [&](size_t i) {
      const mm::Version& v = *group[i];
      sz.raw += v.has_source ? v.source.size() : 0;
      sz.records += ins[i].record.size();
      sz.json += ins[i].json;
      sz.wire += ins[i].wire;
      sz.statements += ins[i].statements;
      led.at[kb.seq + 1] = {ordinal, (int64_t)(open_n + i), &v.source, v.has_source};
      know(kb, ins[i], v.commit, (long)v.time, open_keys);
      led.grow(kb);
      if (!out.nb.has(keys[i])) out.put_ready(keys[i], std::move(ins[i].item), std::move(rs[i]));
      ins[i] = CapsuleIn();  // taken: its tables, record and item are dropped as the next ones are made
      rs[i] = Stream::Ready();
    });
    open_n += group.size();
    ins.clear();
    if (consume)
      for (const mm::Version* v : group) {
        mm::Version& m = const_cast<mm::Version&>(*v);  // the stream's own, not read again
        std::string().swap(m.record);
        std::string().swap(m.source);
      }
  }
  // Registers into the open commit, each as of the commit (its commit and time). Their statements keep the span hashes and
  // frames they have where they come from: a frame is fixed when its version is first compiled. False (why) when one of
  // its statements or relations is not where it says it is.
  bool add_registers(std::vector<RegIn>& rs, std::string& why) {
    Stream& out = *open_;
    for (size_t i = 0; i < rs.size(); i++) {
      RegIn& r = rs[i];
      Ins& h = r.item.ops[0];
      const std::string* table = nullptr;
      for (auto& x : r.item.ops) if (x.op == STMTS) table = &x.b;
      if (!is_register(h) || !table) { why = "a merge takes format 4 registers with their statement tables"; return false; }
      h.s[1] = open_id;
      h.n[1] = open_time;
      const size_t fa = kb.facts.size(), ea = kb.edges.size();
      led.at[kb.seq + 1] = {ordinal, (int64_t)(open_n + i), nullptr, false};
      {
        Parser p(*table);
        const J j = p.all();
        if (j.t == 'o') add_record(kb, j, open_id, (long)open_time);
        for (const char* sec : {"claims", "decisions", "caveats", "removed"}) sz.statements += j.at(sec).a.size();  // as a capsule counts them
      }
      led.grow(kb);
      for (size_t k = fa; k < kb.facts.size(); k++) {
        Fact& f = kb.facts[k];
        const Ledger::Span& sp = led.facts[k];
        auto o = r.stmts.find(RegIn::Span{f.id, sp.line, sp.off, sp.len});
        if (o == r.stmts.end()) { why = "statement " + f.id + " of " + f.source + " is in no meaning's ledger of the program it comes from"; return false; }
        led.facts[k].hash = o->second.first;
        f.fr = o->second.second;
      }
      for (size_t k = ea; k < kb.edges.size(); k++) {
        const Ledger::Span& sp = led.edges[k];
        auto o = r.rels.find(RegIn::Span{kb.edges[k].id, sp.line, sp.off, sp.len});
        if (o == r.rels.end()) { why = "relation " + kb.edges[k].id + " of " + kb.edges[k].source + " is in no ledger of the program it comes from"; return false; }
        led.edges[k].hash = o->second;
      }
      open_keys.resize(open_keys.size() + (kb.facts.size() - fa));  // their frames are set: no keys are read for them
      sz.raw += (uint64_t)std::max<int64_t>(h.n[6], 0);
      sz.records += table->size();
      versions++;
      const std::string key = key_of(h, ordinal, open_n + i);
      out.put(key, std::move(r.item));
    }
    open_n += rs.size();
    return true;
  }
  // Reasons on the open commit and writes its segment.
  void close_commit() {
    Stream& out = *open_;
    fix_frames(kb, open_f0, open_keys);
    std::vector<std::string>().swap(open_keys);
    kb.facts.shrink_to_fit();  // the knowledge's spare room: it is kept through the reasoning
    release_memory();  // the analysis's scratch, before the reasoning grows
    reason_into(out, kb, led, &out);
    release_memory();  // the reasoner's caches, before the segment is written
    out.consolidate(cf);
    std::vector<Ins> ops = {mk(DIFF_BASE, {last_commit, open_id}, {open_time, ordinal})};
    diff_into(ops, st, out.nb, out.keep, codec.tables);
    out.keep.clear();
    emit(SEG_COMMIT, std::move(ops));
    ends.push_back(wire.size());
    // What the grower keeps: the counts, the fuses and the digests (the earlier sources' carried over).
    counts = std::move(out.counts);
    cf = std::move(out.cf);
    for (size_t i = st.lower_bound("4C\t"); i < st.size() && st.key(i).compare(0, 3, "4C\t") == 0; i++)
      if (!out.nb.has(st.key(i))) out.nb.put(st.key(i), st.dig(i), &st, (long)i);
    out.nb.sort();
    st = std::move(out.nb);
    keep_followed();
    last_commit = open_id;
    open_.reset();
  }
  // What the next commit's reasoning reads of this one's groups and lanes: their memos, one per row of the digests' "3G"
  // and "9L" ranges in key order (the groups were made in meaning_id order, the lanes in key order).
  void keep_followed() {
    follow = Follow();
    if (!followed) return;
    std::shared_ptr<FollowIn> fo = std::move(followed);
    const size_t g0 = st.lower_bound("3G\t"), l0 = st.lower_bound("9L\t");
    Follow f;
    for (size_t r = g0; r < st.size() && st.key(r).compare(0, 3, "3G\t") == 0; r++) {
      const std::string_view key = st.key(r);
      if (key.size() < 43) return;
      const Mid m = mid_bytes(key.substr(key.size() - 40));
      auto it = std::lower_bound(fo->group_mids.begin(), fo->group_mids.end(), m);
      if (it == fo->group_mids.end() || *it != m) return;
      f.groups.push_back(fo->group_memos[(size_t)(it - fo->group_mids.begin())]);
    }
    size_t nl = 0;
    for (size_t r = l0; r < st.size() && st.key(r).compare(0, 3, "9L\t") == 0; r++) nl++;
    if (f.groups.size() != fo->group_mids.size() || nl != fo->lane_memos.size()) return;
    f.lanes = std::move(fo->lane_memos);
    f.ok = true;
    follow = std::move(f);
  }
  void add(const std::vector<const mm::Version*>& group, bool consume = false) {
    open_commit(group.front()->commit, group.front()->time);
    add_versions(group, consume);
    close_commit();
  }
  static Digests digests_of(const State& x) {
    Digests d;
    for (auto& kv : x) d.put(kv.first, dig_of(kv.second));
    d.sort();
    return d;
  }
  // The sources a state adds: their names and totals.
  void note_sources(const State& x) {
    for (auto it = x.lower_bound("4C\t"); it != x.end() && it->first.compare(0, 3, "4C\t") == 0; ++it) {
      src_names[it->first] = it->second.ops[0].s[0];
      if (is_register(it->second.ops[0])) sha1_of[mm::unlex(it->second.ops[0].s[0])] = it->second.ops[0].s[3];
      caps_total++;
      for (auto& y : it->second.ops) if (y.op == SRC) { srcs_total++; src_bytes_total += y.b.size(); }
    }
  }
  // A whole state to grow from (a program read back to resume it).
  void take(State full) {
    src_names.clear();
    caps_total = srcs_total = src_bytes_total = 0;
    note_sources(full);
    counts = Shape();
    count_state(full, counts);
    metas_st.clear();
    for (auto it = full.lower_bound("0M\t"); it != full.end() && it->first.compare(0, 3, "0M\t") == 0; ++it) metas_st.insert(*it);
    cf.clear();
    for (auto it = full.lower_bound("CF\t"); it != full.end() && it->first.compare(0, 3, "CF\t") == 0; ++it) cf.insert(*it);
    st = digests_of(full);
    follow = Follow();
  }
  // A branch (a what-if preview): the hypothesis `hyp` stored on a fork of the knowledge at the last commit, as a segment on
  // that commit's state (its capsule keyed one past the commit). The history is left as it is. The hypothesis's time, as
  // the reasoner's counterfactual gives it: a day after the latest version.
  void branch(const std::string& name, mm::Version hyp) {
    long t = 0;
    for (auto& kv : kb.vers) for (auto& ver : kv.second) t = std::max(t, ver.time);
    hyp.commit = "hypothesis";
    hyp.time = t + 86400;
    Collect out;  // the hypothesis's source and the network reasoned on the fork (the earlier sources stay in st)
    State& next = out.next;
    CapsuleIn ci = capsule_in(hyp, opt);
    KB fork = kb;
    Ledger fl = led;
    fl.at[fork.seq + 1] = {ordinal + 1, 0, &hyp.source, hyp.has_source};
    const size_t f0 = fork.facts.size();
    std::vector<std::string> keys;
    know(fork, ci, hyp.commit, (long)hyp.time, keys);
    fl.grow(fork);
    fix_frames(fork, f0, keys);
    next.emplace(key_of(ci.item.ops[0], ordinal + 1, 0), std::move(ci.item));
    reason_into(out, fork, fl);
    set_fuses(next, still_valid(view_of(next), fuses_of(cf)));
    std::vector<Ins> ops = {mk(SYN_BRANCH_FORK, {name, last_commit}, {ordinal})};
    diff_into(ops, st, digests_of(next), next, codec.tables);
    emit(SEG_BRANCH, std::move(ops));
    branches++;
  }
};
// The branch compiled commit by commit as the stream hands each one over: a commit's versions live while it is added, and
// the memory it needed is given back before the next (read_ok is false if the stream could not be read).
Grower compile(const mm::Each& each, const Opt& opt) {
  Grower g;
  g.begin(opt);
  mm::Classical classical;
  g.read_ok = each([&](std::vector<mm::Version>& vs) {
    std::vector<const mm::Version*> grp;
    for (auto& v : vs) grp.push_back(&v);
    g.add(grp, true);
    vs.clear();
    release_memory();
    return true;
  });
  return g;
}
Grower compile(const std::vector<mm::Version>& vs, const Opt& opt) {
  Grower g;
  g.begin(opt);
  mm::Classical classical;
  for (auto& grp : by_commit(vs)) g.add(grp);
  return g;
}
// A derived program's ops: the compiler run again over the sources its segments store, with the options they name; each
// derived segment's rebuilt ops must have the digest and count it stores. The last program rebuilt is kept (reading it
// again, to inspect, run or verify it, does not compile it again).
// The last program each rebuilt: its bytes, its segments' ops, and (compact) the fuses and kernels rebuilt. Published whole
// (actor::Latest: no lock), so a reader takes its ops while another thread rebuilds another program.
struct Rebuilt { std::string wire; std::vector<std::vector<Ins>> ops; size_t fuses = 0, kernels = 0; };
actor::Latest<Rebuilt> g_last_underive, g_last_compact;
bool underive(Container& c, const std::string& w, std::string& why) {
  auto take = [&](const std::vector<std::vector<Ins>>& rebuilt) {
    for (size_t k = 0; k < c.segs.size(); k++)
      if (c.segs[k].derived) { c.segs[k].stored = std::move(c.segs[k].ops); c.segs[k].ops = rebuilt[k]; }
  };
  if (g_last_underive.read([&](const Rebuilt* l) { if (!l || l->wire != w || l->ops.size() != c.segs.size()) return false; take(l->ops); return true; })) return true;
  std::string first;
  for (auto& s : c.segs) if (s.derived) { first = s.ops.back().s[0]; break; }
  Opt o;
  if (!opts_of(first, o)) { why = "a derived segment's options are not readable: " + first; return false; }
  o.profile = LOSSLESS;
  o.deflate = c.flags & F_DEFLATE;
  o.version = c.version;  // rebuilt with the heads its format wrote
  Grower g;
  g.begin(o);
  g.dry = true;
  std::deque<mm::Version> keep;  // the sources, where the grower's ledger points
  std::vector<std::vector<Ins>> rebuilt(c.segs.size());
  mm::Classical classical;
  for (size_t k = 0; k < c.segs.size(); k++) {
    const Seg& s = c.segs[k];
    const std::string n = "segment " + std::to_string(k + 1);
    if (s.ops.empty()) { why = n + ": no head"; return false; }
    if (s.derived && s.ops.back().s[0] != first) { why = n + ": its options differ from the program's"; return false; }
    std::vector<const mm::Version*> group;
    for (size_t i = 1; i < s.ops.size(); i++) {
      const Ins& h = s.ops[i];
      if (!is_head(h) || !is_source(h)) continue;
      mm::Version v;
      v.ref = mm::unlex(h.s[0]); v.commit = h.s[1]; v.time = h.n[1];
      for (size_t j = i + 1; j < s.ops.size() && !is_head(s.ops[j]) && !is_ref(s.ops[j]); j++) {
        if (s.ops[j].op == SRC) { v.source = s.ops[j].b; v.has_source = true; }
        else if (s.ops[j].op == REC) v.record = s.ops[j].b;
      }
      keep.push_back(std::move(v));
      group.push_back(&keep.back());
    }
    const Ins& h = s.ops[0];
    if (s.kind == SEG_COMMIT) {
      if (h.op != DIFF_BASE || group.empty()) { why = n + ": a commit segment without its sources"; return false; }
      g.add(group);
    } else {
      if (h.op != SYN_BRANCH_FORK) { why = n + ": a branch segment starts with SYN_BRANCH_FORK"; return false; }
      if (!s.derived) continue;  // a branch leaves the history as it is
      if (group.size() != 1) { why = n + ": a derived branch holds its one hypothesis"; return false; }
      g.branch(h.s[0], *group[0]);
    }
    if (!s.derived) continue;
    const Ins& d = s.ops.back();
    if (g.last.empty() || !(g.last[0] == h) || hex16(ops_digest(g.last)) != d.s[1] || (int64_t)g.last.size() != d.n[0]) {
      why = n + ": its ops rebuilt from its sources are not the ones its digest names (a changed source, or a program from another build: this one's analyzer is " +
            std::string(kAnalyzerVersion) + ")";
      return false;
    }
    rebuilt[k] = std::move(g.last);
    g.last.clear();
  }
  g_last_underive.publish(new Rebuilt{w, rebuilt, 0, 0});
  take(rebuilt);
  return true;
}

// A synaptic-compact program's derived ops (rebuild): each segment's stored ops applied to the state before it, its kernels
// set from the options and its fuses from the passes (observe at a commit, still_valid on a branch, as the compiler does);
// its ops are then the diff, and must have the digest and count it stores, and the ops it stores must be exactly them
// without the fuses and kernels. The last program rebuilt is kept.
bool underive_compact(Container& c, const std::string& w, std::string& why) {
  auto take = [&](const std::vector<std::vector<Ins>>& rebuilt) {
    for (size_t k = 0; k < c.segs.size(); k++)
      if (c.segs[k].derived) { c.segs[k].stored = std::move(c.segs[k].ops); c.segs[k].ops = rebuilt[k]; }
  };
  if (g_last_compact.read([&](const Rebuilt* l) {
        if (!l || l->wire != w || l->ops.size() != c.segs.size()) return false;
        take(l->ops);
        c.rebuilt_fuses = l->fuses;
        c.rebuilt_kernels = l->kernels;
        return true;
      }))
    return true;
  const std::string first = c.segs.empty() ? std::string() : c.segs[0].ops.back().s[0];
  Opt o;
  if (!opts_of(first, o)) { why = "a derived segment's options are not readable: " + first; return false; }
  const std::vector<Item> kernels = o.kernels ? kernel_items() : std::vector<Item>();
  std::set<int64_t> bases;
  for (auto& s : c.segs) if (s.kind == SEG_BRANCH && s.ops[0].op == SYN_BRANCH_FORK) bases.insert(s.ops[0].n[0]);
  std::map<int64_t, State> at;  // states that branches start from
  if (bases.count(0)) at[0] = State();
  State st;
  Hebb hebb;
  std::vector<std::vector<Ins>> rebuilt(c.segs.size());
  size_t fuses = 0, kerns = 0;
  for (size_t k = 0; k < c.segs.size(); k++) {
    const Seg& s = c.segs[k];
    const std::string n = "segment " + std::to_string(k + 1);
    const Ins& h = s.ops[0];
    const Ins& d = s.ops.back();
    if (d.s[0] != first) { why = n + ": its options differ from the program's"; return false; }
    const State* base = &st;
    int64_t ord = 0;
    if (s.kind == SEG_COMMIT) {
      if (h.op != DIFF_BASE) { why = n + ": a commit segment starts with DIFF_BASE"; return false; }
      ord = h.n[1];
    } else {
      if (h.op != SYN_BRANCH_FORK) { why = n + ": a branch segment starts with SYN_BRANCH_FORK"; return false; }
      auto b = at.find(h.n[0]);
      if (b == at.end()) { why = n + ": its base commit " + std::to_string(h.n[0]) + " is not one before it"; return false; }
      base = &b->second;
      ord = h.n[0] + 1;
    }
    const std::vector<Ins> stored(s.ops.begin(), s.ops.end() - 1);
    State next = *base;
    if (!apply(next, stored, 1, ord, why, c.codec)) { why = n + ": " + why; return false; }
    for (auto it = next.begin(); it != next.end();) { if (rebuilt_key(it->first)) it = next.erase(it); else ++it; }
    for (auto& kr : kernels) next.emplace(key_of(kr.ops[0], 0, 0), kr);
    {
      const View v = view_of(next);
      set_fuses(next, s.kind == SEG_COMMIT ? observe(hebb, v, fuses_of(*base)) : still_valid(v, fuses_of(*base)));
    }
    std::vector<Ins> full = {h};
    for (auto& y : diff(*base, next, c.codec.tables)) full.push_back(std::move(y));
    if ((int64_t)full.size() != d.n[0] || hex16(ops_digest(full)) != d.s[1] || !(elided_ops(*base, full) == stored)) {
      why = n + ": its ops rebuilt (its fused hot paths and kernels) are not the ones its digest names";
      return false;
    }
    for (auto& y : full) { fuses += y.op == SYN_FUSE; kerns += y.op == RM_KERNEL; }
    rebuilt[k] = std::move(full);
    if (s.kind == SEG_COMMIT) {
      if (bases.count(ord)) at[ord] = next;
      st = std::move(next);
    }
  }
  g_last_compact.publish(new Rebuilt{w, rebuilt, fuses, kerns});
  take(rebuilt);
  c.rebuilt_fuses = fuses;
  c.rebuilt_kernels = kerns;
  return true;
}

// ---------------------------------------------------------------- replaying a program
// Each main segment's state in turn (and each branch's, on the state at its base), with the checks every replay makes: the
// segments chain in commit order, every reference and item is well formed, and the fuses are exactly the ones due.
struct Replay {
  Container c;
  State st;            // after the last commit
  int64_t ordinal = 0;
  std::string last_commit;
  Hebb hebb;
  std::vector<std::string> commits;
  size_t fuse_checks = 0;
};
template <class F>
bool replay(const std::string& wire, Replay& R, std::string& why, F on_state) {
  R = Replay();
  if (!unframe(wire, R.c, why)) return false;
  std::set<int64_t> bases;
  for (auto& s : R.c.segs) if (s.kind == SEG_BRANCH && !s.ops.empty() && s.ops[0].op == SYN_BRANCH_FORK) bases.insert(s.ops[0].n[0]);
  std::map<int64_t, State> at;  // states that branches start from
  if (bases.count(0)) at[0] = State();
  for (size_t k = 0; k < R.c.segs.size(); k++) {
    const Seg& s = R.c.segs[k];
    const std::string n = "segment " + std::to_string(k + 1);
    if (s.ops.empty()) { why = n + ": no head"; return false; }
    const Ins& h = s.ops[0];
    if (s.kind == SEG_COMMIT) {
      if (h.op != DIFF_BASE) { why = n + ": a commit segment starts with DIFF_BASE"; return false; }
      if (h.n[1] != R.ordinal + 1) { why = n + ": commit " + std::to_string(h.n[1]) + " follows commit " + std::to_string(R.ordinal); return false; }
      if (h.s[0] != R.last_commit) { why = n + ": its parent is " + (h.s[0].empty() ? "none" : h.s[0]) + ", not the previous commit " + (R.last_commit.empty() ? "(none)" : R.last_commit); return false; }
      const auto had_fuses = fuses_of(R.st);
      std::map<std::string, Item> had;
      for (auto& kv : had_fuses) had.emplace(kv.first, *kv.second);
      std::map<std::string, const Item*> had_ptr;
      for (auto& kv : had) had_ptr[kv.first] = &kv.second;
      if (!apply(R.st, s.ops, 1, h.n[1], why, R.c.codec)) { why = n + ": " + why; return false; }
      R.ordinal = h.n[1];
      R.last_commit = h.s[1];
      R.commits.push_back(h.s[1]);
      const View v = view_of(R.st);
      const auto due = observe(R.hebb, v, had_ptr);
      const auto now = fuses_of(R.st);
      R.fuse_checks++;
      bool same = due.size() == now.size();
      for (auto& kv : due) { auto it = now.find(kv.first); same = same && it != now.end() && it->second->ops == kv.second.ops; }
      if (!same) { why = n + ": its fused hot paths are not the ones its commits' passes make due"; return false; }
      if (bases.count(R.ordinal)) at[R.ordinal] = R.st;
      if (!on_state(s, R.st, v, false)) return false;
    } else {
      if (h.op != SYN_BRANCH_FORK) { why = n + ": a branch segment starts with SYN_BRANCH_FORK"; return false; }
      auto b = at.find(h.n[0]);
      if (b == at.end() || h.n[0] > R.ordinal) { why = n + ": its base commit " + std::to_string(h.n[0]) + " is not one before it"; return false; }
      State fs = b->second;
      if (!apply(fs, s.ops, 1, b->first + 1, why, R.c.codec)) { why = n + ": " + why; return false; }
      const View v = view_of(fs);
      const auto keep = still_valid(v, fuses_of(b->second));
      const auto now = fuses_of(fs);
      bool same = keep.size() == now.size();
      for (auto& kv : keep) { auto it = now.find(kv.first); same = same && it != now.end() && it->second->ops == kv.second.ops; }
      if (!same) { why = n + ": a branch keeps exactly its base's fuses that still hold"; return false; }
      if (!on_state(s, fs, v, true)) return false;
    }
  }
  return true;
}
// The options a program was compiled with (its metadata), over `base` (caps the caller gives stay the caller's).
Opt opt_of(const State& st, Opt o) {
  auto m = [&](const char* k) { auto it = st.find(std::string("0M\t") + k); return it == st.end() ? std::string() : it->second.ops[0].s[1]; };
  if (!m("threshold").empty()) o.threshold = num_of(m("threshold"));
  if (!m("margin").empty()) o.margin = num_of(m("margin"));
  if (!m("roots").empty()) o.roots = (size_t)atoll(m("roots").c_str());
  if (!m("answers").empty()) o.answers = m("answers") == "1";
  if (!m("kernels").empty()) o.kernels = m("kernels") == "1";
  if (!m("whatif").empty()) o.whatif = m("whatif") == "1";
  if (!m("max_dense_qubits").empty()) o.caps.max_dense_qubits = atoi(m("max_dense_qubits").c_str());
  if (!m("branch").empty()) o.branch = m("branch");
  return o;
}
// The knowledge a program states, rebuilt from its own statement tables into g (no text): its versions in history order,
// each occurrence's span hash and each statement's wording frame as the program's ledgers and meanings hold them.
bool knowledge_from_tables(const State& st, Grower& g, std::string& why) {
  if (g.codec.frames == FR_DROP) { why = "the program was written with drop_frames: without its text, its statements' frames are not in it"; return false; }
  // Every occurrence the program witnesses, by (commit ordinal, place in the commit, statement id, line, offset, length):
  // a statement's in its meaning's ledger (its span hash and the meaning's frame), a relation's in its synapse's (a relation
  // a sentence states has the sentence's id and span).
  using OccKey = std::tuple<int64_t, int64_t, std::string, int64_t, int64_t, int64_t>;
  struct Occ { int64_t hash = 0; const std::string* frame = nullptr; };
  std::map<OccKey, Occ> stmts, rels;
  for (auto& kv : st) {
    const Ins& h = kv.second.ops[0];
    if (!has_ledger(h)) continue;
    auto& occ = is_meaning(h) ? stmts : rels;
    for (auto& x : kv.second.ops)
      if (x.op == WITNESS_APPEND) {
        const Wit w = wit_of(x);
        occ[OccKey{w.ordinal, w.index, w.id, w.line, w.off, w.len}] = {w.hash, is_meaning(h) ? &h.s[3] : nullptr};
      }
  }
  auto find = [&](const std::map<OccKey, Occ>& occ, int64_t ord, int64_t idx, const std::string& id, const Ledger::Span& sp) -> const Occ* {
    auto it = occ.find(OccKey{ord, idx, id, sp.line, sp.off, sp.len});
    return it == occ.end() ? nullptr : &it->second;
  };
  for (auto it = st.lower_bound("4C\t"); it != st.end() && it->first.compare(0, 3, "4C\t") == 0; ++it) {
    const Ins& h = it->second.ops[0];
    if (!is_register(h)) { why = "its sources are headed by capsules (format 3 or before): it has no statement tables"; return false; }
    const std::string* table = nullptr;
    for (auto& x : it->second.ops) if (x.op == STMTS) table = &x.b;
    const int64_t ord = atoll(it->first.substr(3, 8).c_str()), idx = atoll(it->first.substr(11, 6).c_str());
    if (!table) { why = "register " + register_id(h.s[1], h.n[1], h.s[2], h.s[0], h.s[3]) + " (" + mm::unlex(h.s[0]) + "): no statement table"; return false; }
    Parser p(*table);
    const J j = p.all();
    const size_t f0 = g.kb.facts.size(), e0 = g.kb.edges.size();
    g.led.at[g.kb.seq + 1] = {ord, idx, nullptr, false};
    if (j.t == 'o') add_record(g.kb, j, h.s[1], (long)h.n[1]);
    g.led.grow(g.kb);
    for (size_t i = f0; i < g.kb.facts.size(); i++) {
      Fact& f = g.kb.facts[i];
      const Occ* o = find(stmts, ord, idx, f.id, g.led.facts[i]);
      if (!o) { why = "statement " + f.id + " of " + f.source + " is in no meaning's ledger"; return false; }
      g.led.facts[i].hash = o->hash;
      f.fr = *o->frame;
    }
    for (size_t i = e0; i < g.kb.edges.size(); i++) {
      const Occ* o = find(rels, ord, idx, g.kb.edges[i].id, g.led.edges[i]);
      if (!o) { why = "relation " + g.kb.edges[i].id + " of " + g.kb.edges[i].source + " is in no ledger"; return false; }
      g.led.edges[i].hash = o->hash;
    }
  }
  return true;
}
// The registers of a program's state that `pick` takes (by key and head), in key order, as a merge takes them: each with its
// blades and statement table, and where the program has its statements and relations (span hashes, and frames).
bool registers_of(const State& st, const std::function<bool(const std::string&, const Ins&)>& pick, std::vector<Grower::RegIn>& out, std::string& why) {
  std::map<std::pair<int64_t, int64_t>, size_t> at;  // (commit ordinal, place in the commit) -> its place in out
  for (auto it = st.lower_bound("4C\t"); it != st.end() && it->first.compare(0, 3, "4C\t") == 0; ++it) {
    const Ins& h = it->second.ops[0];
    if (!pick(it->first, h)) continue;
    if (!is_register(h)) { why = "its sources are headed by capsules (format 3 or before): it has no statement tables"; return false; }
    at[{atoll(it->first.substr(3, 8).c_str()), atoll(it->first.substr(11, 6).c_str())}] = out.size();
    Grower::RegIn r;
    r.item = it->second;
    out.push_back(std::move(r));
  }
  if (out.empty()) return true;
  for (auto& kv : st) {
    const Ins& h = kv.second.ops[0];
    if (!has_ledger(h)) continue;
    const bool meaning = is_meaning(h);
    for (auto& x : kv.second.ops) {
      if (x.op != WITNESS_APPEND) continue;
      const Wit w = wit_of(x);
      auto a = at.find({w.ordinal, w.index});
      if (a == at.end()) continue;
      Grower::RegIn& r = out[a->second];
      const Grower::RegIn::Span sp{w.id, w.line, w.off, w.len};
      if (meaning) r.stmts[sp] = {w.hash, h.s[3]};
      else r.rels[sp] = w.hash;
    }
  }
  return true;
}
// The sources (format 4: registers, with their statement tables) of a compiled program, loaded as they were compiled: format
// 4 frames each segment's sources apart, and only those parts are inflated and decoded (formats 1 to 3: each segment is
// decoded in turn and only its sources kept), keyed as a replay keys them. Nothing is rebuilt or re-derived; each segment's
// CRC-32 is checked. A source, once added, is never replaced or
// dropped (apply refuses both), so these are the sources a replay leaves. For the store's own programs, which a replay
// checked when they were written or imported. False (why) for a program with branch segments: read it by replaying it.
bool load_sources(const std::string& wire, State& srcs, std::string& why) {
  srcs.clear();
  Container c;
  int64_t ordinal = 0;
  // Each segment's sources only (format 4: its sources part, the rest neither inflated nor decoded), in commit order.
  const std::function<bool(Seg&)> each = [&](Seg& s) {
    if (s.kind != SEG_COMMIT) { why = "a program with branch segments is read by replaying it"; return false; }
    ordinal++;
    size_t sources = 0;
    for (size_t i = 0; i < s.ops.size();) {
      const Ins& x = s.ops[i];
      size_t j = i + 1;
      if (x.op == PATCH_OP) j++;  // the item that replaces it (never a source)
      while (j < s.ops.size() && !is_head(s.ops[j]) && !is_ref(s.ops[j])) j++;
      if (is_head(x) && is_source(x)) {
        Item it;
        it.ops.assign(std::make_move_iterator(s.ops.begin() + (long)i), std::make_move_iterator(s.ops.begin() + (long)j));
        const std::string k = key_of(it.ops[0], ordinal, sources++);
        srcs.emplace(k, std::move(it));
      }
      i = j;
    }
    return true;
  };
  return unframe(wire, c, why, false, false, &each, true);
}
// Resumes growing an existing program: replays it (no reasoning is redone for its commits), checks that its commits are
// the first of the branch's, rebuilds the knowledge from their records, then adds the rest with the options it was compiled
// with. The branch's versions are streamed a commit at a time. Branch segments stay where they are. With `tables`, the
// knowledge is rebuilt from the program's own statement tables, without text, and every commit `each` gives is new.
bool resume_impl(Grower& g, const std::string& wire, const mm::Each& each, const Opt& opt, size_t& added, std::string& why, bool tables) {
  Replay R;
  if (!replay(wire, R, why, [](const Seg&, const State&, const View&, bool) { return true; })) return false;
  // It grows with the codec it was written with (a version 1 or 2 program's, its profile's): options asked for that
  // differ are refused.
  const Codec want = effective_codec(R.c.profile, opt.codec), had = R.c.codec;
  if ((opt.codec.single >= 0 && want.single != had.single) || (opt.codec.frames >= 0 && want.frames != had.frames) ||
      (opt.codec.rebuild >= 0 && want.rebuild != had.rebuild) || (opt.codec.tables >= 0 && want.tables != had.tables)) {
    why = "the program was written with " + codec_json(had) + ": it grows only with the options it was written with";
    return false;
  }
  g = Grower();
  g.opt = opt_of(R.st, opt);
  g.opt.profile = R.c.profile;
  g.opt.version = R.c.version;  // a format 3 program grows with capsules' heads
  g.opt.deflate = R.c.flags & F_DEFLATE;
  g.codec = had;
  g.w.codec = had;
  g.derive = R.c.profile == LOSSLESS && had.rebuild;  // a version 1 program grows as it was written
  g.elide = R.c.profile == COMPACT && had.rebuild;
  g.wire = wire;
  for (size_t i = 0; i < R.c.pool.size(); i++)  // a string adopted twice: its first slot, as the writer kept it
    if (!g.w.slot.count(R.c.pool[i])) g.w.slot.set(R.c.pool[i], (uint32_t)i);
  g.w.n = R.c.pool.size();
  g.w.circ = WCircuits::of(R.c.circ);  // the circuits and entity lists its segments defined, in the order the writer learned them
  g.w.lists = WLists::of(R.c.lists);
  g.ws.codec = had;  // format 4: its sources parts' own
  for (size_t i = 0; i < R.c.spool.size(); i++) g.ws.slot.set(R.c.spool[i], (uint32_t)i);
  g.ws.n = R.c.spool.size();
  g.ws.circ = WCircuits::of(R.c.scirc);
  g.ws.lists = WLists::of(R.c.slists);
  for (auto& s : R.c.segs) {
    g.dict = tail(g.dict + s.body, kDictBytes);
    g.sdict = tail(g.sdict + s.sbody, kDictBytes);
    for (auto& x : s.ops) g.op_counts[def_of(x.op)->name]++;
  }
  g.rebuilt_fuses = R.c.rebuilt_fuses;
  g.rebuilt_kernels = R.c.rebuilt_kernels;
  g.prev = R.c.segs.empty() ? fnv(wire.substr(0, 12)) : R.c.segs.back().digest;
  if (tables) {
    if (R.c.profile != COMPACT) { why = "a lossless-full program grows from its sources: give the branch's versions"; return false; }
    if (!knowledge_from_tables(R.st, g, why)) return false;
  }
  g.take(std::move(R.st));
  g.hebb = std::move(R.hebb);
  g.ordinal = R.ordinal;
  g.last_commit = R.last_commit;
  for (auto& s : R.c.segs) g.branches += s.kind == SEG_BRANCH;
  R.c = Container();
  auto num = [&](const std::string& k) { auto it = g.metas_st.find("0M\t" + k); return it == g.metas_st.end() ? 0ULL : (uint64_t)atoll(it->second.ops[0].s[1].c_str()); };
  g.sz.raw = num("raw_source_bytes"); g.sz.records = num("record_bytes"); g.sz.json = num("capsule_json_bytes"); g.sz.wire = num("capsule_wire_bytes"); g.sz.statements = num("statements");
  mm::Classical classical;
  added = 0;
  size_t gi = tables ? R.commits.size() : 0;
  std::string other;  // the branch is not the program's history: how it differs
  const bool read = each([&](std::vector<mm::Version>& vs) {
    if (gi < R.commits.size()) {
      if (vs.front().commit != R.commits[gi]) {
        other = "the program's commit " + std::to_string(gi + 1) + " is " + R.commits[gi] + ", the branch's " + vs.front().commit + ": not the same history";
        return false;
      }
      // A commit the program has: only its records, into the knowledge (and where its statements are).
      std::vector<CapsuleIn> ins = actor::parallel_map<CapsuleIn>(vs.size(), 1, [&](size_t i) {
        CapsuleIn c;
        c.record = vs[i].record.empty() && vs[i].has_source ? analyze_impl(vs[i].source, vs[i].ref) : vs[i].record;
        if (g.opt.version >= 4) c.table = statement_table(c.record);
        g.prepare(c);
        return c;
      });
      const size_t f0 = g.kb.facts.size();
      std::vector<std::string> keys;
      for (size_t k = 0; k < vs.size(); k++) {
        g.led.at[g.kb.seq + 1] = {(int64_t)gi + 1, (int64_t)k, &vs[k].source, vs[k].has_source};
        g.know(g.kb, ins[k], vs[k].commit, (long)vs[k].time, keys);
        g.led.grow(g.kb);
      }
      g.fix_frames(g.kb, f0, keys);
    } else {
      std::vector<const mm::Version*> grp;
      for (auto& v : vs) grp.push_back(&v);
      g.add(grp, true);
      added++;
    }
    gi++;
    vs.clear();
    release_memory();
    return true;
  });
  if (!other.empty()) { why = other; return false; }
  if (!read) { g.read_ok = false; why = "the branch's versions could not be read"; return false; }
  if (R.commits.size() > gi) { why = "the program has " + std::to_string(R.commits.size()) + " commits, the branch " + std::to_string(gi) + ": not the same history"; return false; }
  return true;
}
bool resume(Grower& g, const std::string& wire, const mm::Each& each, const Opt& opt, size_t& added, std::string& why) {
  return resume_impl(g, wire, each, opt, added, why, false);
}
bool resume(Grower& g, const std::string& wire, const std::vector<mm::Version>& vs, const Opt& opt, size_t& added, std::string& why) {
  return resume(g, wire, mm::each_of(vs), opt, added, why);
}
// Grows a synaptic-compact program by the commits `more` gives, without the text of the commits it has: its knowledge is
// rebuilt from its statement tables. The program grown is the one compiled from the text of every commit.
bool grow(Grower& g, const std::string& wire, const mm::Each& more, const Opt& opt, size_t& added, std::string& why) {
  return resume_impl(g, wire, more, opt, added, why, true);
}
bool grow(Grower& g, const std::string& wire, const std::vector<mm::Version>& more, const Opt& opt, size_t& added, std::string& why) {
  return grow(g, wire, mm::each_of(more), opt, added, why);
}

// ---------------------------------------------------------------- running a program: every commit's passes, in a mode
struct CapsuleX { std::string key; Rehydrated r; std::vector<Ins> body; bool ok = true; std::string why; };
// lossless-full: every witness is one of the statements its source states (id, line, span and the span's hash), each
// statement witnessed at most once per meaning ledger it is in.
bool check_ledgers(const State& st, const std::vector<CapsuleX>& xs, std::string& why) {
  std::map<std::string, std::vector<Stmt>> want;
  for (auto& c : xs) { auto& v = want[c.key]; v = c.r.stmts; std::sort(v.begin(), v.end()); }
  std::map<std::string, std::vector<Stmt>> got;
  for (auto& kv : st) {
    if (!has_ledger(kv.second.ops[0])) continue;
    for (auto& x : kv.second.ops) {
      if (x.op != WITNESS_APPEND) continue;
      const Wit w = wit_of(x);
      Stmt s;
      s.id = w.id; s.line = w.line; s.off = w.off; s.len = w.len; s.hash = w.hash;
      got[source_key(w.ordinal, w.index)].push_back(s);
    }
  }
  for (auto& kv : got) {
    auto it = want.find(kv.first);
    if (it == want.end()) { why = "a witness points at no source (" + kv.first.substr(3) + ")"; return false; }
    std::sort(kv.second.begin(), kv.second.end());
    if (!std::includes(it->second.begin(), it->second.end(), kv.second.begin(), kv.second.end())) {
      std::vector<Stmt> extra;
      std::set_difference(kv.second.begin(), kv.second.end(), it->second.begin(), it->second.end(), std::back_inserter(extra));
      why = "witness " + (extra.empty() ? std::string("?") : extra[0].id) + " is not a statement of its source (" + kv.first.substr(3) + "): the ledger and the raw bytes disagree";
      return false;
    }
  }
  return true;
}
// Every source of a state, with its body derived (lossless-full: re-analysed and checked against its record id).
std::vector<CapsuleX> expand(const State& st, bool lossless, std::string& why) {
  std::vector<const std::pair<const std::string, Item>*> cs;
  for (auto it = st.lower_bound("4C\t"); it != st.end() && it->first.compare(0, 3, "4C\t") == 0; ++it) cs.push_back(&*it);
  std::vector<CapsuleX> x = actor::parallel_map<CapsuleX>(cs.size(), 1, [&](size_t i) {
    CapsuleX c;
    c.key = cs[i]->first;
    c.ok = rehydrate(cs[i]->second, c.r, c.body, lossless, c.why);
    return c;
  });
  for (auto& c : x) if (!c.ok) { why = c.why; return {}; }
  if (lossless && !check_ledgers(st, x, why)) return {};
  return x;
}
// A meaning group's checks (its meaning_id is the hash of its invariants, its n_eff and blade the ones they give) and its
// corroboration: the sum of its current witnesses' strengths, signed by its polarity.
struct GroupX { std::string key, mid, workspace; int64_t order = 0; size_t witnesses = 0, current = 0, sources = 0; double coef = 0; uint64_t mask = 0; int n_raw = 0, n_eff = 2; };
std::vector<GroupX> groups_of(const State& st, std::vector<std::string>& problems, bool drop = false) {
  std::vector<GroupX> gs;
  for (auto it = st.lower_bound("3G\t"); it != st.end() && it->first.compare(0, 3, "3G\t") == 0; ++it) {
    const Item& item = it->second;
    const Ins& h = item.ops[0];
    GroupX g;
    g.key = it->first; g.mid = h.s[0];
    const MeaningIR m = ir_of(item);
    if (drop ? !(m.frame.empty() && mm::is_hex40(m.id)) : cap::sha1_hex(ir_text(m)) != m.id)
      if (problems.size() < 64) problems.push_back("meaning " + m.id + ": its meaning_id is not the hash of its invariants");
    if (n_eff_of(m.ents.size() + m.qty.size() + m.scope.size() + 1) != m.n_eff && problems.size() < 64) problems.push_back("meaning " + m.id + ": its n_eff is not the one its invariants give");
    int64_t sign = 0;
    std::set<std::string> srcs;
    std::pair<int64_t, int64_t> first{INT64_MAX, INT64_MAX};
    for (auto& x : item.ops) {
      if (x.op == BLADE_ADD) { g.mask = (uint64_t)x.n[0]; sign = x.n[1]; }
      if (x.op != WITNESS_APPEND) continue;
      const Wit w = wit_of(x);
      g.witnesses++;
      first = std::min(first, std::make_pair(w.ordinal, w.index));
      auto s = st.find(source_key(w.ordinal, w.index));
      if (s != st.end()) srcs.insert(s->second.ops[0].s[0]);
      if (w.until == 0) { g.current++; g.coef += num_of(w.strength); }
    }
    const size_t k = std::min<size_t>(m.ents.size(), 62);
    if (g.mask != (k ? ((1ULL << k) - 1) << 1 : 0) || sign != (m.neg.empty() ? 1 : -1)) problems.push_back("meaning " + m.id + ": its blade is not the one its entities and polarity give");
    g.coef *= (double)sign;
    g.sources = srcs.size();
    g.n_raw = (int)k + 1;
    g.n_eff = m.n_eff;
    auto s = st.find(source_key(first.first, first.second));
    g.workspace = s != st.end() ? s->second.ops[0].s[2] : "";
    g.order = first.first * 1000000 + first.second;
    gs.push_back(std::move(g));
  }
  return gs;
}
std::vector<CapTask> tasks_of(const std::vector<CapsuleX>& xs, const State& st, std::vector<std::string>& problems, const Caps& compiled, bool drop = false) {
  std::vector<CapTask> ts;
  for (auto& x : xs) {
    const Ins& h = st.at(x.key).ops[0];
    CapTask t;
    t.workspace = x.r.workspace; t.capsule_id = x.r.capsule_id; t.order = atoll(x.key.substr(3, 8).c_str()) * 1000000 + atoll(x.key.substr(11, 6).c_str());
    cap::MV mv;
    for (auto& b : x.body) {
      if (b.op == BASIS) { mv.basis.assign(1, "e0"); for (int64_t i = 0; i < b.n[0]; i++) mv.basis.push_back(b.s[(size_t)i]); }
      else if (b.op == BLADE_ADD) { cap::Term tm; tm.mask = (uint64_t)b.n[0]; tm.c.m = b.n[1]; tm.c.e = (int32_t)b.n[2]; mv.terms.push_back(tm); t.terms.push_back({tm.mask, dec_value(tm.c)}); }
    }
    const CapsuleParams p = capsule_params(mv, compiled);
    t.n_raw = p.n_raw; t.alpha = p.alpha;
    if (h.n[2] != p.n_raw || h.n[3] != p.n_eff || h.n[4] != p.alpha || h.n[5] != p.routing) problems.push_back("capsule " + x.r.capsule_id + ": its parameters are not the ones its multivector gives");
    ts.push_back(std::move(t));
  }
  // Meaning groups: one blade over e0 and the group's entities, its coefficient the group's corroboration.
  for (auto& g : groups_of(st, problems, drop)) {
    CapTask t;
    t.meaning = true;
    t.workspace = g.workspace; t.capsule_id = g.mid; t.order = g.order;
    t.n_raw = g.n_raw; t.n_eff = g.n_eff;
    t.terms.push_back({g.mask, g.coef});
    t.alpha = alpha_of(std::fabs(g.coef));
    ts.push_back(std::move(t));
  }
  return ts;
}
struct Run {
  std::string mode;
  size_t commits = 0, branches = 0, answers = 0, answers_same = 0, fuse_checks = 0;
  std::vector<std::string> mismatches, problems;
  std::vector<std::pair<std::string, uint64_t>> evolution;  // each commit's reasoning-mask digest
  std::vector<std::pair<std::string, uint64_t>> branch_masks;
  Pass head;                                                // the passes at the last commit
  View head_view;
  Dispatch dispatch;
  double max_abs_err = 0;                                   // lanes: QPU space against f64
  std::map<int, size_t> tiers, paths, neff, alpha, routing;
  size_t f64 = 0, lane_fuses = 0, path_fuses = 0, shortcuts = 0, lane_fuses_used = 0;
  bool ok() const { return problems.empty() && answers == answers_same; }
};
Run run(const std::string& wire, bool on_qpu, bool use_fuse, const Caps& caps, std::string& why) {
  Run R;
  R.mode = on_qpu ? "qpu" : "classical";
  Replay P;
  State head;
  View hv;
  const bool ok = replay(wire, P, why, [&](const Seg& s, const State& st, const View& v, bool branch) {
    Pass p = passes(st, v, on_qpu, use_fuse);
    const Checked c = check_answers(st, p);
    R.answers += c.answers; R.answers_same += c.same;
    for (auto& m : c.mismatches) if (R.mismatches.size() < 8) R.mismatches.push_back((branch ? "branch " + s.ops[0].s[0] : "commit " + s.ops[0].s[1]) + ": " + m);
    for (auto& pr : p.problems) if (R.problems.size() < 8) R.problems.push_back(pr);
    if (branch) { R.branches++; R.branch_masks.push_back({s.ops[0].s[0], p.mask_digest()}); return true; }
    R.commits++;
    R.evolution.push_back({s.ops[0].s[1], p.mask_digest()});
    R.shortcuts += p.shortcuts;
    R.lane_fuses_used += p.lane_fuses_used;
    if (on_qpu) for (size_t i = 0; i < v.lanes.size(); i++) R.max_abs_err = std::max(R.max_abs_err, std::fabs(p.lanes[i].c - mm::value_of(v.lanes[i].m, v.lanes[i].e)));
    R.head = std::move(p);
    hv = v;
    head = st;
    return true;
  });
  if (!ok) return R;
  R.fuse_checks = P.fuse_checks;
  R.head_view = hv;
  // The head's somata in the QPU space (or classically): capsules dispatched in chunks under the memory cap.
  std::vector<CapsuleX> xs = expand(head, P.c.profile == LOSSLESS, why);
  if (!why.empty()) return R;
  Caps compiled = caps;
  auto mq = head.find("0M\tmax_dense_qubits");
  if (mq != head.end()) compiled.max_dense_qubits = atoi(mq->second.ops[0].s[1].c_str());
  std::vector<CapTask> ts = tasks_of(xs, head, R.problems, compiled, P.c.codec.frames == FR_DROP);
  for (auto& t : ts) { R.neff[t.meaning ? t.n_eff : n_eff_of(t.terms.size())]++; R.alpha[t.alpha]++; }
  R.dispatch = dispatch(ts, caps, on_qpu);
  for (auto& t : ts) R.routing[t.routing]++;
  for (auto& l : hv.lanes) { R.tiers[l.tier]++; R.f64 += l.f64; R.neff[l.n_eff]++; R.alpha[l.alpha]++; }
  for (auto& kv : R.head.paths) R.paths[kv.first] = kv.second;
  for (auto& kv : hv.fuses) (kv.second->ops[0].n[0] == F_LANE ? R.lane_fuses : R.path_fuses)++;
  if (R.dispatch.mask_diff) R.problems.push_back(std::to_string(R.dispatch.mask_diff) + " soma(ta) whose QPU-space reasoning mask is not the classical one");
  if (R.dispatch.peak_bytes > caps.max_pipeline_bytes) R.problems.push_back("a chunk over max_pipeline_bytes");
  return R;
}

// ---------------------------------------------------------------- telemetry, envelopes, reading any form
std::string pct(double x) { char b[32]; snprintf(b, sizeof b, "%.1f", x); return b; }
std::string ratio(double x) { char b[32]; snprintf(b, sizeof b, "%.3f", x); return b; }
std::string sci(double x) { char b[32]; snprintf(b, sizeof b, "%.3g", x); return b; }
std::string key_str(const std::string& s) { return s; }
template <class T> std::string key_str(T v) { return std::to_string(v); }
template <class M> std::string hist(const M& m) { std::string o = "{"; for (auto& kv : m) o += (o.size() > 1 ? "," : "") + jquote(key_str(kv.first)) + ":" + std::to_string(kv.second); return o + "}"; }
bool shape_of(const std::string& wire, Shape& s, std::string& why) {
  Replay R;
  if (!replay(wire, R, why, [&](const Seg& g, const State&, const View&, bool branch) { (branch ? s.branches : s.commits)++; s.segment_bytes.push_back(g.bytes); return true; })) return false;
  s.c = std::move(R.c);
  s.st = std::move(R.st);
  for (auto& g : s.c.segs) for (auto& x : g.ops) s.ops[def_of(x.op)->name]++;
  count_state(s.st, s);
  return true;
}
// The shape of the program a grower has just written, from what the grower holds: its state, the ops it emitted (a reader's
// rebuilt ops) and the program read back without keeping its ops (header, checksums, chain digests and the reader's counts).
// Nothing is rebuilt, so it costs a read of the bytes, not a second compile. s.st holds the program's metadata only.
bool shape_from(const Grower& g, Shape& s, std::string& why) {
  s = g.counts;
  s.capsules = g.caps_total;
  s.sources = g.srcs_total;
  s.source_bytes = g.src_bytes_total;
  s.st = g.metas_st;
  if (!unframe(g.wire, s.c, why, false, false)) return false;
  for (auto& sg : s.c.segs) { (sg.kind == SEG_BRANCH ? s.branches : s.commits)++; s.segment_bytes.push_back(sg.bytes); }
  s.c.rebuilt_fuses = g.rebuilt_fuses;
  s.c.rebuilt_kernels = g.rebuilt_kernels;
  s.ops = g.op_counts;
  return true;
}
std::string meta_of(const State& st, const std::string& k) { auto it = st.find("0M\t" + k); return it == st.end() ? "" : it->second.ops[0].s[1]; }
std::string telemetry(const std::string& wire, const Shape& s, const Run* r) {
  const size_t raw = (size_t)atoll(meta_of(s.st, "raw_source_bytes").c_str()), js = (size_t)atoll(meta_of(s.st, "capsule_json_bytes").c_str());
  const size_t somata = s.capsules + s.entities + s.meanings;
  const size_t stmts = (size_t)atoll(meta_of(s.st, "statements").c_str());
  std::string segs = "[";
  for (size_t i = 0; i < s.segment_bytes.size(); i++) segs += (i ? "," : "") + std::to_string(s.segment_bytes[i]);
  std::string ops = "{";
  for (auto& kv : s.ops) ops += (ops.size() > 1 ? "," : "") + jquote(kv.first) + ":" + std::to_string(kv.second);
  std::string o = "{\"profile\":" + jquote(profile_name(s.c.profile)) + ",\"mode_label\":" + jquote(s.c.profile == COMPACT ? "compact semantic mode: no verbatim text" : "lossless: every source and record byte for byte") +
                  ",\"verbatim_text\":" + (s.c.profile == LOSSLESS ? "true" : "false") + ",\"raw_source_bytes\":" + std::to_string(raw) + ",\"synaptic_bytes\":" + std::to_string(wire.size()) +
                  ",\"ratio_vs_raw\":" + (raw ? ratio((double)wire.size() / raw) : "null") + ",\"capsule_json_bytes\":" + std::to_string(js) +
                  ",\"savings_vs_json_pct\":" + (js ? pct(100.0 * (1.0 - (double)wire.size() / js)) : "null") + ",\"meaning_group_count\":" + std::to_string(s.meanings) +
                  ",\"witness_count\":" + std::to_string(s.witnesses) + ",\"soma_count\":" + std::to_string(somata) +
                  ",\"somata\":{\"sources\":" + std::to_string(s.capsules) + ",\"meanings\":" + std::to_string(s.meanings) + ",\"entities\":" + std::to_string(s.entities) + "}" +
                  ",\"grouping\":{\"statements\":" + std::to_string(stmts) + ",\"statement_witnesses\":" + std::to_string(s.statement_witnesses) +
                  ",\"meaning_groups\":" + std::to_string(s.meanings) + ",\"witnesses_per_group\":" + (s.meanings ? ratio((double)s.statement_witnesses / s.meanings) : "null") +
                  ",\"restated\":" + std::to_string(s.restated) + ",\"corroborated\":" + std::to_string(s.corroborated) + ",\"max_witnesses\":" + std::to_string(s.max_witnesses) +
                  ",\"slot_frames\":" + std::to_string(s.frames) + ",\"current_witnesses\":" + std::to_string(s.current) + ",\"attenuated_witnesses\":" + std::to_string(s.attenuated) +
                  ",\"finding_pairs\":" + std::to_string(s.pairs) + ",\"lane_witnesses\":" + std::to_string(s.lane_witnesses) + "}" +
                  ",\"synapse_count\":" + std::to_string(s.synapses) + ",\"synapses\":{\"relations\":" + std::to_string(s.relations) +
                  ",\"supersedes\":" + std::to_string(s.supersedes) + ",\"contradicts\":" + std::to_string(s.contradicts) + ",\"related_to\":" + std::to_string(s.related) + "}" +
                  ",\"fused_hot_paths\":" + std::to_string(s.lane_fuses + s.path_fuses) + ",\"fused\":{\"lanes\":" + std::to_string(s.lane_fuses) + ",\"paths\":" + std::to_string(s.path_fuses) + "}" +
                  ",\"delta_commits\":" + std::to_string(s.commits) + ",\"branches\":" + std::to_string(s.branches) + ",\"segment_bytes\":" + segs + "]" +
                  ",\"lanes\":" + std::to_string(s.lanes) + ",\"rule_checks\":" + std::to_string(s.checks) + ",\"impact_hops\":" + std::to_string(s.hops) + ",\"kernels\":" + std::to_string(s.kernels) +
                  ",\"answers\":" + std::to_string(s.answers) + ",\"sources\":" + std::to_string(s.sources) + ",\"source_bytes\":" + std::to_string(s.source_bytes) +
                  ",\"format_version\":" + std::to_string(s.c.version) + ",\"derived_segments\":" + std::to_string(s.c.derived_segments) + ",\"circuit_refs\":" + std::to_string(s.c.circuit_refs) + ",\"implied_blades\":" + std::to_string(s.c.implied_blades) + ",\"dictionary_entries\":" + std::to_string(s.c.pool.size()) + ",\"register_sets\":" + std::to_string(s.c.sets) + ",\"deflate\":" + (s.c.flags & F_DEFLATE ? "true" : "false") +
                  ",\"digest\":\"" + hex16(s.c.segs.empty() ? 0 : s.c.segs.back().digest) + "\",\"ops\":" + ops + "}" +
                  ",\"codec\":" + codec_json(s.c.codec) + ",\"raw_bytes\":" + std::to_string(raw) + ",\"program_bytes\":" + std::to_string(wire.size()) +
                  ",\"records\":{\"meaning_groups\":" + std::to_string(s.c.groups) + ",\"single_witness\":" + std::to_string(s.c.singles) + "}" +
                  ",\"meanings_by_witnesses\":{\"single\":" + std::to_string(s.single_witness) + ",\"multi\":" + std::to_string(s.restated) + "}" +
                  ",\"implied_lanes\":" + std::to_string(s.c.implied_lanes) + ",\"interned_lists\":" + std::to_string(s.c.lists.v.size()) + ",\"list_refs\":" + std::to_string(s.c.list_refs) +
                  ",\"inline_strings\":" + std::to_string(s.c.inlined) + ",\"rebuilt\":{\"fuses\":" + std::to_string(s.c.rebuilt_fuses) + ",\"kernels\":" + std::to_string(s.c.rebuilt_kernels) + "}";
  if (r) {
    o += ",\"n_eff\":" + hist(r->neff) + ",\"alpha_eff\":" + hist(r->alpha) + ",\"tiers\":" + hist(r->tiers) + ",\"f64_escalations\":" + std::to_string(r->f64) +
         ",\"routing\":{\"dense\":" + std::to_string(r->dispatch.dense) + ",\"sparse\":" + std::to_string(r->dispatch.sparse) + ",\"forced\":" + std::to_string(r->dispatch.forced) + "}" +
         ",\"dispatched\":{\"sources\":" + std::to_string(r->dispatch.capsules) + ",\"meanings\":" + std::to_string(r->dispatch.meanings) + "}" +
         ",\"chunks\":" + std::to_string(r->dispatch.chunks) + ",\"cpu_fallback\":" + std::to_string(r->dispatch.fallback) + ",\"peak_bytes\":" + std::to_string(r->dispatch.peak_bytes) + ",\"max_pipeline_bytes\":" + std::to_string(r->dispatch.cap_bytes);
  }
  return o + "}";
}
std::string envelope(const std::string& wire, const std::string& tel, int profile) {
  return "{\"format\":\"meaning-synprog\",\"version\":" + std::to_string(wire.size() > 4 ? (int)(unsigned char)wire[4] : kVersion) + ",\"profile\":" + jquote(profile_name(profile)) + ",\"encoding\":\"base64\",\"bytes\":" +
         std::to_string(wire.size()) + ",\"digest\":\"" + hex16(program_digest(wire)) + "\",\"telemetry\":" + tel + ",\"program\":\"" + cap::b64(wire) + "\"}";
}
bool read_any(const std::string& in, std::string& wire, std::string& why) {
  if (in.compare(0, 4, "SYNP") == 0) { wire = in; return true; }
  size_t a = 0;
  while (a < in.size() && isspace((unsigned char)in[a])) a++;
  if (a < in.size() && in[a] == '{') {
    Parser p(in);
    const J j = p.all();
    if (!p.ok || j.t != 'o' || j.at("format").s != "meaning-synprog") { why = "not a synaptic micro-program (a JSON envelope has \"format\":\"meaning-synprog\")"; return false; }
    if (j.at("version").d < 1 || j.at("version").d > kVersion) { why = "synaptic envelope version " + jstr(j.at("version")) + " is not supported (this build reads 1 to " + std::to_string(kVersion) + ")"; return false; }
    if (j.at("program").t != 's' || !cap::unb64(j.at("program").s, wire)) { why = "the envelope's program is not base64"; return false; }
    if ((size_t)j.at("bytes").d != wire.size()) { why = "truncated synaptic program (the envelope says " + jstr(j.at("bytes")) + " bytes, its program has " + std::to_string(wire.size()) + ")"; return false; }
    return true;
  }
  std::string t;
  for (char c : in) if (!isspace((unsigned char)c)) t += c;
  if (!t.empty() && cap::unb64(t, wire) && wire.compare(0, 4, "SYNP") == 0) return true;
  why = "not a synaptic micro-program (want .synprog bytes, their base64, or a JSON envelope)";
  return false;
}
Opt options_of(const J& j) {
  Opt o;
  if (j.at("profile").s == "synaptic-compact" || j.at("profile").s == "compact") o.profile = COMPACT;
  if (j.at("deflate").t == 'b') o.deflate = j.at("deflate").d != 0;
  if (j.at("answers").t == 'b') o.answers = j.at("answers").d != 0;
  if (j.at("kernels").t == 'b') o.kernels = j.at("kernels").d != 0;
  if (j.at("whatif").t == 'b') o.whatif = j.at("whatif").d != 0;
  if (j.at("threshold").t == 'd') o.threshold = j.at("threshold").d;
  if (j.at("roots").t == 'd') o.roots = (size_t)j.at("roots").d;
  if (j.at("max_dense_qubits").t == 'd') o.caps.max_dense_qubits = std::max(2, std::min(24, (int)j.at("max_dense_qubits").d));
  if (j.at("max_pipeline_bytes").t == 'd') o.caps.max_pipeline_bytes = (uint64_t)std::max(4096.0, j.at("max_pipeline_bytes").d);
  // The codec (format 3): each option by name, or the profile's default.
  auto pick = [&](const char* key, std::initializer_list<std::pair<const char*, int>> names, int& to) {
    const J& v = j.at(key);
    if (v.t == 'n' || (v.t == 's' && v.s.empty())) return;
    if (v.t == 's') for (auto& nm : names) if (v.s == nm.first) { to = nm.second; return; }
    std::string want;
    for (auto& nm : names) want += std::string(want.empty() ? "" : ", ") + nm.first;
    if (o.error.empty()) o.error = std::string(key) + " is one of " + want;
  };
  pick("single_witness", {{"group_all", 0}, {"compact_single_witness", 1}}, o.codec.single);
  pick("frames", {{"intern_templates", FR_INTERN}, {"keep_frames", FR_KEEP}, {"drop_frames", FR_DROP}}, o.codec.frames);
  pick("derived", {{"materialize", 0}, {"rebuild", 1}}, o.codec.rebuild);
  pick("tables", {{"inline", 0}, {"interned", 1}}, o.codec.tables);
  if (o.error.empty() && o.profile == LOSSLESS && o.codec.frames >= 0 && o.codec.frames != FR_KEEP) o.error = "a lossless-full program keeps its wording frames (frames: keep_frames)";
  return o;
}
Caps caps_of(const J& j) { return options_of(j).caps; }

// ---------------------------------------------------------------- re-encoding (round trips)
// Each segment's ops encoded again from the pool so far: the same bytes, or the program is not canonical.
// A grower that frames segments as they are given (nothing compiled): the container's profile and version, with these
// flags and this codec.
Grower framer(const Container& c, int flags, const Codec& codec) {
  Grower g;
  g.opt.profile = c.profile;
  g.opt.deflate = flags & F_DEFLATE;
  g.opt.version = c.version;
  g.codec = codec;
  g.w.codec = g.ws.codec = codec;
  g.wire = header(c.profile, flags, c.version, codec.bits());
  g.prev = fnv(g.wire);
  return g;
}
bool reencode(const std::string& wire, std::string& out, std::string& why) {
  Container c;
  if (!unframe(wire, c, why)) return false;
  Grower g = framer(c, c.flags, c.codec);
  for (auto& s : c.segs) g.emit(s.kind, stored_ops(s));
  out = g.wire;
  return true;
}

// ---------------------------------------------------------------- run, inspect and the self-check as JSON
std::string run_json(const std::string& mode, const std::string& text, const Caps& caps) {
  std::string wire, why;
  if (!read_any(text, wire, why)) return "{\"error\":" + jquote(why) + "}";
  std::vector<std::string> modes = mode == "all" || mode.empty() ? std::vector<std::string>{"classical", "qpu", "parity"} : std::vector<std::string>{mode};
  for (auto& m : modes) if (m != "classical" && m != "qpu" && m != "parity") return "{\"error\":\"mode is classical, qpu, parity or all\"}";
  mm::Classical classical;
  std::unique_ptr<Run> rc, rq;
  auto get = [&](bool q) -> Run& {
    std::unique_ptr<Run>& r = q ? rq : rc;
    if (!r) { r.reset(new Run(run(wire, q, true, caps, why))); }
    return *r;
  };
  Shape sh;
  if (!shape_of(wire, sh, why)) return "{\"error\":" + jquote(why) + "}";
  // The head's records, for the reasoner's own re-run (lossless-full).
  mm::Expanded x;
  std::vector<Ins> answers;
  const bool lossless = sh.c.profile == LOSSLESS;
  if (lossless) {
    std::vector<CapsuleX> xs = expand(sh.st, true, why);
    if (!why.empty()) return "{\"error\":" + jquote(why) + "}";
    for (auto& c : xs) { mm::Rehydrated r; r.ref = c.r.ref; r.commit = c.r.commit; r.time = c.r.time; r.record = c.r.reg ? statement_table(c.r.record) : c.r.record; r.has_record = true; x.caps.push_back(r); }
    for (auto it = sh.st.lower_bound("DA\t"); it != sh.st.end() && it->first.compare(0, 3, "DA\t") == 0; ++it) answers.push_back(it->second.ops[0]);
  }
  bool all_ok = true;
  std::string out = "[";
  for (size_t mi = 0; mi < modes.size(); mi++) {
    const std::string& m = modes[mi];
    const Run& r = get(m != "classical");
    if (!why.empty()) return "{\"error\":" + jquote(why) + "}";
    bool ok = r.ok();
    std::string ev;
    for (auto& e : r.evolution) ev += e.first + ":" + hex16(e.second) + "\n";
    std::string pj = "null";
    if (m == "parity") {
      const Run& c = get(false);
      size_t commits_diff = 0, lanes_diff = 0;
      for (size_t i = 0; i < c.evolution.size() && i < r.evolution.size(); i++) commits_diff += c.evolution[i].second != r.evolution[i].second;
      for (size_t i = 0; i < c.head.lanes.size() && i < r.head.lanes.size(); i++) lanes_diff += c.head.lanes[i].below != r.head.lanes[i].below;
      const bool fam_same = c.head.fam == r.head.fam, branch_same = c.branch_masks == r.branch_masks;
      const size_t caps_diff = r.dispatch.mask_diff;
      const bool same = !commits_diff && !lanes_diff && fam_same && branch_same && !caps_diff && c.dispatch.digest == r.dispatch.digest;
      ok = ok && c.ok() && same;
      pj = "{\"commits_compared\":" + std::to_string(c.evolution.size()) + ",\"commits_diff\":" + std::to_string(commits_diff) + ",\"lanes_compared\":" + std::to_string(c.head.lanes.size()) +
           ",\"lane_mask_diff\":" + std::to_string(lanes_diff) + ",\"families_identical\":" + (fam_same ? "true" : "false") + ",\"branches_identical\":" + (branch_same ? "true" : "false") +
           ",\"soma_mask_diff\":" + std::to_string(caps_diff) + ",\"max_abs_err\":{\"lanes\":" + sci(r.max_abs_err) + ",\"capsule_energies\":" + sci(r.dispatch.max_abs_err) + "}" +
           ",\"identical\":" + (same ? "true" : "false") + "}";
    }
    std::string mm_ = "[";
    for (size_t i = 0; i < r.mismatches.size(); i++) mm_ += (i ? "," : "") + jquote(r.mismatches[i]);
    std::string pr = "[";
    for (size_t i = 0; i < r.problems.size() && i < 5; i++) pr += (i ? "," : "") + jquote(r.problems[i]);
    std::string rj = "null";
    if (lossless && !answers.empty()) {
      const mm::ModeRun e = mm::reexec(x, answers, m);
      const bool r_ok = e.identical == e.answers && e.projections_identical == e.projections && e.engine_match;
      ok = ok && r_ok;
      rj = "{\"answers\":" + std::to_string(e.answers) + ",\"identical\":" + std::to_string(e.identical) + ",\"backend\":" + jquote(e.backend) +
           ",\"engine_match\":" + (m == "parity" ? (e.engine_match ? "true" : "false") : "null") + ",\"ok\":" + (r_ok ? "true" : "false") + "}";
    }
    all_ok = all_ok && ok;
    const Dispatch& d = r.dispatch;
    out += std::string(mi ? "," : "") + "{\"mode\":" + jquote(m) + ",\"commits\":" + std::to_string(r.commits) + ",\"branches\":" + std::to_string(r.branches) +
           ",\"answers\":" + std::to_string(r.answers) + ",\"identical\":" + std::to_string(r.answers_same) + ",\"fuse_checks\":" + std::to_string(r.fuse_checks) +
           ",\"evolution_digest\":\"" + hex16(fnv(ev)) + "\",\"mask_digest\":\"" + hex16(r.head.mask_digest()) + "\",\"somata_flagged\":" + std::to_string(r.head.mask.size()) +
           ",\"lanes\":{\"count\":" + std::to_string(r.head.lanes.size()) + ",\"tiers\":" + hist(r.tiers) + ",\"paths\":" + hist(r.paths) + ",\"f64\":" + std::to_string(r.f64) +
           ",\"fuses_used\":" + std::to_string(r.lane_fuses_used) + "},\"impact\":{\"roots\":" + std::to_string(r.head_view.roots.size()) + ",\"path_shortcuts\":" + std::to_string(r.shortcuts) + "}" +
           ",\"bounds\":{\"rechecked\":" + std::to_string(r.head.bounds_checked) + ",\"ranges\":" + std::to_string(r.head.bounds_range) + ",\"f64\":" + std::to_string(r.head.bounds_f64) + "}" +
           ",\"dispatch\":{\"capsules\":" + std::to_string(d.capsules) + ",\"meanings\":" + std::to_string(d.meanings) + ",\"chunks\":" + std::to_string(d.chunks) + ",\"dense\":" + std::to_string(d.dense) + ",\"sparse\":" + std::to_string(d.sparse) +
           ",\"forced\":" + std::to_string(d.forced) + ",\"f64\":" + std::to_string(d.f64) + ",\"peak_bytes\":" + std::to_string(d.peak_bytes) + ",\"max_pipeline_bytes\":" + std::to_string(d.cap_bytes) +
           ",\"under_cap\":" + (d.peak_bytes <= d.cap_bytes ? "true" : "false") + ",\"cpu_fallback\":" + std::to_string(d.fallback) + ",\"mask_digest\":\"" + hex16(d.digest) + "\"}" +
           ",\"parity\":" + pj + ",\"reasoner\":" + rj + ",\"mismatches\":" + mm_ + "],\"problems\":" + pr + "],\"ok\":" + (ok ? "true" : "false") + "}";
  }
  out += "]";
  // Fusion changes nothing: the same masks at every commit without the fused descriptors.
  const Run& with = get(modes.back() != "classical");
  const Run without = run(wire, modes.back() != "classical", false, caps, why);
  std::string ev1, ev2;
  for (auto& e : with.evolution) ev1 += hex16(e.second);
  for (auto& e : without.evolution) ev2 += hex16(e.second);
  const bool fuse_same = ev1 == ev2 && with.head.fam == without.head.fam;
  all_ok = all_ok && fuse_same;
  return "{\"program\":{\"digest\":\"" + hex16(program_digest(wire)) + "\",\"profile\":" + jquote(profile_name(sh.c.profile)) + ",\"commits\":" + std::to_string(sh.commits) +
         ",\"branches\":" + std::to_string(sh.branches) + ",\"capsules\":" + std::to_string(sh.capsules) + ",\"meaning_groups\":" + std::to_string(sh.meanings) + ",\"witnesses\":" + std::to_string(sh.witnesses) + ",\"records\":" + (lossless ? "true" : "false") + "},\"modes\":" + out +
         ",\"fusion\":{\"lane_fuses\":" + std::to_string(with.lane_fuses) + ",\"path_fuses\":" + std::to_string(with.path_fuses) + ",\"same_without\":" + (fuse_same ? "true" : "false") + "}" +
         ",\"telemetry\":" + telemetry(wire, sh, &with) + ",\"match\":" + (all_ok ? "true" : "false") + "}";
}
std::string op_text(const Ins& x) {
  const OpDef* d = def_of(x.op);
  std::string o = d->name;
  for (auto& s : x.s) o += " " + jquote(s.size() > 40 ? s.substr(0, 37) + "..." : s);
  for (auto n : x.n) o += " " + std::to_string(n);
  if (!x.b.empty()) o += " <" + std::to_string(x.b.size()) + " bytes>";
  return o;
}
std::string inspect_json(const std::string& text, size_t max_ops) {
  std::string wire, why;
  if (!read_any(text, wire, why)) return "{\"error\":" + jquote(why) + "}";
  Shape sh;
  if (!shape_of(wire, sh, why)) return "{\"error\":" + jquote(why) + "}";
  std::string segs = "[", ops = "[";
  size_t shown = 0;
  for (size_t i = 0; i < sh.c.segs.size(); i++) {
    const Seg& s = sh.c.segs[i];
    const Ins& h = s.ops[0];
    segs += std::string(i ? "," : "") + "{\"kind\":" + jquote(s.kind == SEG_BRANCH ? "branch" : "commit") + ",\"commit\":" + jquote(h.op == DIFF_BASE ? h.s[1] : h.s[1]) +
            (s.kind == SEG_BRANCH ? ",\"branch\":" + jquote(h.s[0]) : "") + ",\"bytes\":" + std::to_string(s.bytes) + ",\"body_bytes\":" + std::to_string(s.body.size() + s.sbody.size()) +
            ",\"ops\":" + std::to_string(s.ops.size()) + ",\"derived\":" + (s.derived ? "true" : "false") + ",\"stored_ops\":" + std::to_string(stored_ops(s).size()) + ",\"digest\":\"" + hex16(s.digest) + "\"}";
    for (auto& x : s.ops) if (shown < max_ops) ops += std::string(shown++ ? "," : "") + jquote(op_text(x));
  }
  return "{\"header\":{\"magic\":\"SYNP\",\"version\":" + std::to_string(sh.c.version) + ",\"profile\":" + jquote(profile_name(sh.c.profile)) + ",\"deflate\":" + (sh.c.flags & F_DEFLATE ? "true" : "false") +
         ",\"codec\":" + codec_json(sh.c.codec) +
         ",\"bytes\":" + std::to_string(sh.c.bytes) + "},\"segments\":" + segs + "],\"telemetry\":" + telemetry(wire, sh, nullptr) + ",\"ops\":" + ops + "]}";
}

// ---------------------------------------------------------------- sources: hypotheses, the stress workload
// A branch per hypothesis preset whose source the knowledge has (the What if tab's presets).
size_t add_preset_branches(Grower& g) {
  size_t n = 0;
  for (auto& pr : kPresets) {
    if (!g.kb.vers.count(pr.ref)) continue;
    mm::Version h;
    if (!preset_source(pr.id, h.ref, h.source)) continue;
    h.has_source = true;
    h.record = analyze_impl(h.source, h.ref);
    g.branch(pr.id, h);
    n++;
  }
  return n;
}
// The stress workload's sources (src/reason.cpp), `commits` commits of them in turn.
std::vector<mm::Version> stress_versions(int entities, int commits) {
  const std::vector<std::string> texts = stress_texts(entities, 100);
  commits = std::max(1, std::min((int)texts.size(), commits));
  return actor::parallel_map<mm::Version>(texts.size(), 1, [&](size_t i) {
    const int k = (int)(i * (size_t)commits / texts.size());
    mm::Version v;
    v.ref = "stress/" + std::to_string(i);
    v.commit = cap::sha1_hex("stress commit " + std::to_string(k));
    v.time = 1735689600LL + k * 86400LL;
    v.source = texts[i];
    v.has_source = true;
    v.record = analyze_impl(v.source, v.ref);
    return v;
  });
}
// Meaning first, in four commits: one meaning in several phrasings (word order, a plural, 0.25 s for 250 ms) across three
// sources, its nuances apart (another value, a region, a negation, an approximation, another service, a rule), a relation
// restated, and a source's next version restating it in other words (the old occurrence attenuated, a witness appended).
std::vector<mm::Version> phrasing_versions() {
  const char* docs[][2] = {
      {"notes/perf-a.md", "Checkout Service latency is 250 ms.\nCheckout Service depends on Payment Gateway.\nThe Checkout Service must not exceed 300 ms p99 latency.\n"},
      {"notes/perf-b.md", "The latency of Checkout Service is 250 ms.\nThe Checkout Service depends on the Payment Gateway.\nCheckout Service latency is 0.25 s.\n"
                          "Checkout Service latency is 300 ms.\nCheckout Service latency in EU is 250 ms.\nCheckout Service latency is not 250 ms.\n"},
      {"notes/perf-c.md", "Checkout Service latencies are 250 ms.\nCheckout Service latency is about 250 ms.\nPayment Gateway latency is 250 ms.\n"},
      {"notes/perf-a.md", "Checkout Service depends on Payment Gateway.\nThe Checkout Service must not exceed 300 ms p99 latency.\nThe latency of the Checkout Service is 0.25 s.\n"},
  };
  std::vector<mm::Version> vs;
  for (size_t i = 0; i < 4; i++) {
    mm::Version v;
    v.ref = docs[i][0];
    v.source = docs[i][1];
    v.has_source = true;
    v.commit = cap::sha1_hex("phrasings " + std::to_string(i));
    v.time = 1767225600LL + (long long)i * 86400;
    v.record = analyze_impl(v.source, v.ref);
    vs.push_back(std::move(v));
  }
  return vs;
}
// What the phrasings' program groups: each meaning group (its wording frame, value, scope, polarity, modality) with its
// witnesses (source, current or attenuated), and what its last segment emits for the source's restated version.
std::string grouping_json() {
  const std::vector<mm::Version> vs = phrasing_versions();
  Grower g = compile(vs, Opt());
  std::string why;
  Shape sh;
  if (!shape_of(g.wire, sh, why)) return "{\"error\":" + jquote(why) + "}";
  // Groups in the order they were first witnessed (commit, source, line), not in meaning_id order: a hash says nothing about the statements.
  std::vector<std::pair<std::array<int64_t, 3>, std::string>> order;
  for (auto it = sh.st.lower_bound("3G\t"); it != sh.st.end() && it->first.compare(0, 3, "3G\t") == 0; ++it) {
    std::array<int64_t, 3> first = {INT64_MAX, INT64_MAX, INT64_MAX};
    for (auto& x : it->second.ops)
      if (x.op == WITNESS_APPEND) { const Wit w = wit_of(x); first = std::min(first, std::array<int64_t, 3>{w.ordinal, w.index, w.line}); }
    order.push_back({first, it->first});
  }
  std::sort(order.begin(), order.end());
  std::string gs = "[";
  size_t n = 0;
  for (auto& o : order) {
    const auto it = sh.st.find(o.second);
    const MeaningIR m = ir_of(it->second);
    std::string ws = "[";
    size_t k = 0, cur = 0;
    std::set<std::string> srcs;
    for (auto& x : it->second.ops) {
      if (x.op != WITNESS_APPEND) continue;
      const Wit w = wit_of(x);
      auto s = sh.st.find(source_key(w.ordinal, w.index));
      const std::string ref = s == sh.st.end() ? "" : mm::unlex(s->second.ops[0].s[0]);
      srcs.insert(ref);
      cur += w.until == 0;
      ws += std::string(k++ ? "," : "") + "{\"source\":" + jquote(ref) + ",\"commit\":" + std::to_string(w.ordinal) + ",\"line\":" + std::to_string(w.line) +
            ",\"current\":" + (w.until == 0 ? "true" : "false") + "}";
    }
    std::string q = m.qty.empty() ? "null" : jquote(m.qty[0][1] + " " + m.qty[0][3] + " " + m.qty[0][4] + (m.qty[0][5] != "0" ? " ~" : ""));
    gs += std::string(n++ ? "," : "") + "{\"meaning_id\":\"" + m.id + "\",\"frame\":" + jquote(m.frame) + ",\"entities\":" + jquote(join_with(m.ents, ", ")) +
          ",\"bound\":" + q + ",\"scope\":" + jquote(m.cs) + ",\"polarity\":" + jquote(m.neg.empty() ? "asserted" : m.neg) + ",\"modality\":" + jquote(m.modality) +
          ",\"witnesses\":" + std::to_string(k) + ",\"current\":" + std::to_string(cur) + ",\"sources\":" + std::to_string(srcs.size()) + ",\"ledger\":" + ws + "]}";
  }
  // The last segment: the restated source's ops.
  std::map<std::string, size_t> last;
  for (auto& x : sh.c.segs.back().ops) last[def_of(x.op)->name + std::string(x.op == WITNESS_APPEND ? (x.n[0] == W_REF ? ":ref" : ":body") : x.op == GROUP_INIT ? ":" + std::to_string(x.n[0]) : "")]++;
  // related_to, the closest first (most invariants shared), then by their meaning_ids.
  std::vector<const Ins*> rs;
  for (auto it = sh.st.lower_bound("5R\t"); it != sh.st.end() && it->first.compare(0, 3, "5R\t") == 0; ++it) rs.push_back(&it->second.ops[0]);
  std::stable_sort(rs.begin(), rs.end(), [](const Ins* a, const Ins* b) { return a->n[0] * b->n[1] > b->n[0] * a->n[1]; });
  std::string rel = "[";
  size_t r = 0;
  for (const Ins* hp : rs) {
    const Ins& h = *hp;
    rel += std::string(r++ ? "," : "") + "{\"anchor\":\"" + h.s[0] + "\",\"other\":\"" + h.s[1] + "\",\"shared\":" + std::to_string(h.n[0]) + ",\"total\":" + std::to_string(h.n[1]) + "}";
  }
  return "{\"statements\":" + meta_of(sh.st, "statements") + ",\"meaning_groups\":" + std::to_string(sh.meanings) + ",\"relations\":" + std::to_string(sh.relations) +
         ",\"witnesses\":" + std::to_string(sh.witnesses) + ",\"slot_frames\":" + std::to_string(sh.frames) + ",\"groups\":" + gs + "],\"related_to\":" + rel +
         "],\"last_segment\":" + hist(last) + ",\"telemetry\":" + telemetry(g.wire, sh, nullptr) + "}";
}
// Every capsule of a lossless-full state as the version it was compiled from (its records rebuild the knowledge).
bool versions_of(const State& st, std::vector<mm::Version>& vs, std::string& why) {
  std::vector<CapsuleX> xs = expand(st, true, why);
  if (!why.empty()) return false;
  for (auto& c : xs) {
    mm::Version v;
    v.ref = c.r.ref; v.commit = c.r.commit; v.time = c.r.time; v.source = c.r.source; v.has_source = c.r.has_source; v.record = c.r.record;
    vs.push_back(std::move(v));
  }
  return true;
}

// ---------------------------------------------------------------- forged programs (the self-check's semantic refusals)
// The program's segments decoded, changed by f, and framed again (checksums, chain and pool right): what only the replay's
// own checks can catch.
template <class F>
std::string forge(const std::string& wire, F f) {
  Container c;
  std::string why;
  if (!unframe(wire, c, why)) return "";
  f(c.segs);
  Codec full = c.codec;  // every segment written out in full: a forged op is what the replay sees
  full.rebuild = false;
  Grower g = framer(c, c.flags, full);
  for (auto& s : c.segs) g.emit(s.kind, std::move(s.ops));
  return g.wire;
}
// The same segments without DEFLATE.
std::string undeflated(const std::string& wire) {
  Container c;
  std::string why;
  if (!unframe(wire, c, why)) return "";
  Grower g = framer(c, 0, c.codec);
  for (auto& s : c.segs) g.emit(s.kind, stored_ops(s));
  return g.wire;
}
// The program's stored ops changed by f, framed again with its own codec: what only the rebuild's checks can catch.
template <class F>
std::string restored(const std::string& wire, F f) {
  Container c;
  std::string why;
  if (!unframe(wire, c, why)) return "";
  std::vector<std::vector<Ins>> ops;
  for (auto& s : c.segs) ops.push_back(stored_ops(s));
  f(ops);
  Grower g = framer(c, c.flags, c.codec);
  for (size_t k = 0; k < c.segs.size(); k++) g.emit(c.segs[k].kind, std::move(ops[k]));
  return g.wire;
}
// The segments' bodies framed again under another header (their chain digests and checksums right): a stream whose header
// names options its bodies were not written with.
std::string rechained(const std::string& wire, const std::string& hdr) {
  Container c;
  std::string why;
  if (!unframe(wire, c, why, false)) return "";
  std::string out = hdr, dict, sdict;
  uint64_t prev = fnv(hdr);
  const bool deflate = (unsigned char)hdr[6] & F_DEFLATE, two = (unsigned char)hdr[4] >= 4;
  // Across the format 4 line (its sources in a part of their own) each segment's ops (as stored: not expanded) are written
  // again, with the program's codec.
  Writer one, ones;
  one.codec = ones.codec = c.codec;
  for (auto& s : c.segs) {
    std::string body = s.body, sbody = s.sbody;
    size_t splice = s.splice;
    if (two != (c.version >= 4)) {
      std::vector<Ins> v = s.ops, src;
      if (two) {
        split_sources(v, src, splice);
        const size_t from = ones.n;
        sbody = ones.body(src);
        one.adopt(ones.slot, from);
      } else sbody.clear();
      body = one.body(v);
    }
    if (two) {
      out += segment4(s.kind, body, sbody, splice, prev, deflate, dict, sdict);
      prev = chain4(prev, body, sbody);
      sdict = tail(sdict + sbody, kDictBytes);
    } else {
      out += segment(s.kind, body, prev, deflate, dict);
      prev = chain(prev, body);
    }
    dict = tail(dict + body, kDictBytes);
  }
  return out;
}
// A format 4 program's segments framed again with their sources misplaced (tests): how 0, left among the other ops; 1, every
// op in the sources part; 2, the sources spliced past the other ops' end.
std::string reframed4(const std::string& wire, int how) {
  Container c;
  std::string why;
  if (!unframe(wire, c, why, false) || c.version < 4) return "";
  std::string out = wire.substr(0, 12), dict, sdict;
  uint64_t prev = fnv(out);
  Writer one, ones;
  one.codec = ones.codec = c.codec;
  for (auto& s : c.segs) {
    std::vector<Ins> v = s.ops, src;
    size_t splice = 0;
    if (how == 1) { src.swap(v); splice = 1; }
    else if (how == 2) { split_sources(v, src, splice); if (!src.empty()) splice = v.size() + 5; }
    const size_t from = ones.n;
    const std::string sbody = ones.body(src);
    one.adopt(ones.slot, from);
    const std::string body = one.body(v);
    out += segment4(s.kind, body, sbody, splice, prev, c.flags & F_DEFLATE, dict, sdict);
    prev = chain4(prev, body, sbody);
    dict = tail(dict + body, kDictBytes);
    sdict = tail(sdict + sbody, kDictBytes);
  }
  return out;
}
std::string with_crc(std::string w) {  // the header's checksum made right again (a header changed on purpose)
  const std::string h = w.substr(0, 8);
  std::string c;
  put32(c, mm::crc32(h, 8));
  return h + c + w.substr(12);
}

// ---------------------------------------------------------------- the self-check over the demo
// The codec's refusals (format 3), on the demo's lossless-full program L and synaptic-compact program C: a header with codec
// bits this build does not know, a lossless-full header with templates, bodies under a header naming other options, a
// rebuilt segment's digest or stored ops forged, a truncated compact program.
template <class F>
std::string codec_refusals(const std::string& L, const std::string& C, F refused) {
  std::string unknown = C, templ = L;
  unknown[7] |= 0x40;
  templ[7] = (char)((unsigned char)templ[7] & ~C_FRAMES);
  const uint8_t cb = (uint8_t)C[7];
  const int flags = (unsigned char)C[6];
  const std::string fused = restored(C, [](std::vector<std::vector<Ins>>& ss) {  // a fuse stored in the first segment
    if (ss.empty()) return;
    std::vector<Ins>& o = ss[0];
    o.insert(o.end() - 1, mk(SYN_FUSE, {"x", "0000000000000000", "1"}, {F_LANE, 0, 0}));
  });
  return refused(with_crc(unknown), "unknown codec bits", "unknown codec bits") + "," +
         refused(with_crc(templ), "keeps its wording frames", "a lossless-full header with templates") + "," +
         refused(rechained(C, header(COMPACT, flags, kVersion, cb & ~C_SINGLE)), "a single-witness record in a program written group_all", "single-witness records under group_all") + "," +
         refused(rechained(L, header(LOSSLESS, (unsigned char)L[6], kVersion, (uint8_t)L[7] & ~C_REBUILD)), "writes its ops in full", "rebuilt segments under materialize") + "," +
         refused(restored(C, [](std::vector<std::vector<Ins>>& ss) { ss[0].back().s[1] = hex16(0); }), "not the ones its digest names", "a forged digest of rebuilt ops") + "," +
         refused(fused, "stored in a program that rebuilds", "a fuse stored where fuses are rebuilt") + "," +
         refused(C.substr(0, C.size() - 9), "truncated synaptic program", "a truncated compact program");
}
std::string demo_json(bool rerun) {
  const std::vector<mm::Version> vs = mm::demo_versions();
  Opt lo, co;
  co.profile = COMPACT;
  Grower L = compile(vs, lo), C = compile(vs, co);
  const std::string Lh = L.wire, Ch = C.wire;  // the history alone
  const std::vector<size_t> ends = L.ends, cends = C.ends;
  const size_t nbranch = add_preset_branches(L);
  add_preset_branches(C);
  std::string why;
  // Round trips: every segment's ops encoded again give the same bytes.
  std::string back_l, back_c;
  const bool rt_l = reencode(L.wire, back_l, why) && back_l == L.wire, rt_c = reencode(C.wire, back_c, why) && back_c == C.wire;
  // Sources and records back byte for byte (lossless-full); no text at all (synaptic-compact); the same blades and statements.
  Shape sl, sc;
  const bool shaped = shape_of(L.wire, sl, why) && shape_of(C.wire, sc, why);
  std::string why_x;
  const std::vector<CapsuleX> xl = shaped ? expand(sl.st, true, why_x) : std::vector<CapsuleX>(), xc = shaped ? expand(sc.st, false, why_x) : std::vector<CapsuleX>();
  size_t same_src = 0, same_rec = 0, same_body = 0;
  for (size_t i = 0; i < xl.size() && i < vs.size(); i++) { same_src += xl[i].r.source == vs[i].source; same_rec += xl[i].r.record == vs[i].record; }
  for (size_t i = 0; i < xl.size() && i < xc.size(); i++) same_body += xl[i].body == xc[i].body;
  // Growth. The program's bytes after k commits are the first bytes of the program after k+1 (nothing is rewritten); the
  // first half compiled alone is that prefix; resuming it with the whole history gives the whole program; appending the
  // history it already has adds nothing.
  const auto groups = by_commit(vs);
  const size_t hk = std::max<size_t>(1, groups.size() / 2);
  size_t hv = 0;
  for (size_t i = 0; i < hk; i++) hv += groups[i].size();
  const Grower H = compile(std::vector<mm::Version>(vs.begin(), vs.begin() + hv), lo);
  const bool prefix = H.wire == Lh.substr(0, ends[hk - 1]);
  Grower R1, R2;
  size_t added1 = 0, added2 = 0;
  const bool resumed = resume(R1, Lh.substr(0, ends[hk - 1]), vs, lo, added1, why) && R1.wire == Lh && added1 == groups.size() - hk;
  const bool idem = resume(R2, Lh, vs, lo, added2, why) && added2 == 0 && R2.wire == Lh;
  // synaptic-compact grows the same way: the first half compiled alone is its prefix, resuming it gives the whole program.
  // A meaning first written as a single-witness record and witnessed again later is promoted by the later segment's
  // witnesses alone (WITNESS_APPEND onto it): its record is never written again.
  const Grower HC = compile(std::vector<mm::Version>(vs.begin(), vs.begin() + hv), co);
  const bool prefix_c = HC.wire == Ch.substr(0, cends[hk - 1]);
  Grower R3;
  size_t added_c = 0;
  const bool resumed_c = resume(R3, Ch.substr(0, cends[hk - 1]), vs, co, added_c, why) && R3.wire == Ch && added_c == groups.size() - hk;
  size_t promoted = 0, rewritten = 0, appended_witnesses = 0;
  {
    Replay RP;
    std::string y;
    std::set<std::string> was_single, counted;
    replay(Ch, RP, y, [&](const Seg& s, const State& st, const View&, bool branch) {
      if (branch) return true;
      for (auto& x : s.ops) {
        if (is_meaning(x) && was_single.count(x.s[0])) rewritten++;
        if (x.op == WITNESS_APPEND && x.n[0] == W_REF) appended_witnesses++;
      }
      for (auto it = st.lower_bound("3G\t"); it != st.end() && it->first.compare(0, 3, "3G\t") == 0; ++it) {
        size_t w = 0;
        for (auto& x : it->second.ops) w += x.op == WITNESS_APPEND;
        const std::string& mid = it->second.ops[0].s[0];
        if (w == 1) was_single.insert(mid);
        else if (was_single.count(mid) && counted.insert(mid).second) promoted++;
      }
      return true;
    });
  }
  // A branch leaves the history as it is: appending after it gives the same commit segments' ops.
  Grower B;
  size_t added3 = 0;
  bool branch_kept = false;
  {
    Grower h = H;
    add_preset_branches(h);
    Container a, b;
    std::string w;
    if (resume(B, h.wire, vs, lo, added3, why) && unframe(B.wire, a, w) && unframe(Lh, b, w)) {
      std::vector<std::vector<Ins>> ca, cb;
      for (auto& s : a.segs) if (s.kind == SEG_COMMIT) ca.push_back(s.ops);
      for (auto& s : b.segs) if (s.kind == SEG_COMMIT) cb.push_back(s.ops);
      branch_kept = ca == cb && B.wire.compare(0, h.wire.size(), h.wire) == 0;
    }
  }
  std::string growth = "[";
  for (size_t k = 0; k < ends.size(); k++)
    growth += std::string(k ? "," : "") + "{\"commit\":" + jquote(groups[k].front()->commit) + ",\"versions\":" + std::to_string(groups[k].size()) +
              ",\"segment_bytes\":" + std::to_string(ends[k] - (k ? ends[k - 1] : 12)) + ",\"program_bytes\":" + std::to_string(ends[k]) + "}";
  growth += "]";
  // Refusals: the frame's (magic, version, flags, checksums, lengths, chain) and the replay's (order, parents, references,
  // attenuation, fuses that are not due).
  const std::string U = undeflated(Lh.substr(0, ends[hk - 1]));  // no DEFLATE: its segments can be moved
  auto refused = [&](const std::string& w, const char* want, const char* label) {
    Replay R;
    std::string y;
    const bool bad = !replay(w, R, y, [](const Seg&, const State&, const View&, bool) { return true; });
    return std::string("{\"case\":") + jquote(label) + ",\"refused\":" + (bad ? "true" : "false") + ",\"error\":" + jquote(y) + ",\"ok\":" + (bad && y.find(want) != std::string::npos ? "true" : "false") + "}";
  };
  Container uc;
  unframe(U, uc, why);
  std::string swapped;
  if (uc.segs.size() >= 3) {
    const Seg &a = uc.segs[1], &b = uc.segs[2];
    swapped = U.substr(0, a.at) + U.substr(b.at, b.bytes) + U.substr(a.at, a.bytes) + U.substr(b.at + b.bytes);
  }
  std::string ver = Lh, flags = Lh, hdr = Lh, flip = Lh;
  ver[4] = 9; flags[6] |= 0x10; hdr[5] ^= 1; flip[flip.size() / 2] ^= 0x40;
  const std::string early = forge(Lh, [](std::vector<Seg>& ss) {  // the first fuse moved into the first commit
    for (size_t k = 1; k < ss.size(); k++)
      for (auto& x : ss[k].ops)
        if (x.op == SYN_FUSE) {
          auto& o = ss[0].ops;
          size_t at = 1;
          while (at < o.size() && !(is_head(o[at]) && key_of(o[at], 1, 0) > key_of(x, 1, 0))) at++;
          o.insert(o.begin() + (long)at, x);
          return;
        }
  });
  const std::string errs = "[" + refused("SYNX" + Lh.substr(4), "bad magic", "bad magic") + "," + refused(with_crc(ver), "version 9 is not supported", "unsupported version") + "," +
                           refused(with_crc(flags), "unknown flags", "unknown flags") + "," + refused(hdr, "header checksum", "damaged header") + "," +
                           refused(Lh.substr(0, 10), "shorter than its header", "truncated header") + "," + refused(Lh.substr(0, Lh.size() - 9), "truncated synaptic program", "truncated segment") + "," +
                           refused(Lh + "x", "bad segment tag", "trailing bytes") + "," + refused(flip, "checksum mismatch", "damaged byte") + "," +
                           refused(swapped, "chain digest mismatch", "segments out of order") + "," +
                           refused(forge(Lh, [](std::vector<Seg>& ss) { ss[1].ops[0].n[1] = 3; }), "follows commit", "commit ordinal skipped") + "," +
                           refused(forge(Lh, [](std::vector<Seg>& ss) { ss[1].ops[0].s[0] = std::string(40, '0'); }), "its parent is", "wrong parent commit") + "," +
                           refused(forge(Lh, [](std::vector<Seg>& ss) { ss.erase(ss.begin() + 1); }), "follows commit", "commit removed") + "," +
                           refused(forge(Lh, [](std::vector<Seg>& ss) { ss[1].ops.push_back(mk(DROP_OP, {}, {9999999})); }), "past the state's end", "reference past the state") + "," +
                           refused(forge(Lh, [](std::vector<Seg>& ss) { ss[1].ops.insert(ss[1].ops.begin() + 1, mk(SYN_ATTENUATE, {}, {0, 0, 5})); }), "without a witness ledger", "attenuating an item without a ledger") + "," +
                           refused(forge(Lh, [](std::vector<Seg>& ss) { ss[1].ops.insert(ss[1].ops.begin() + 1, mk(WITNESS_APPEND, {"x", "1"}, {W_REF, 0, 1, 0, 1, 0, 1, 0, 0, 0})); }), "without a witness ledger", "a witness onto an item without a ledger") + "," +
                           refused(forge(Lh, [](std::vector<Seg>& ss) {
                                     for (auto& x : ss[0].ops) if (is_meaning(x)) { x.s[0] = cap::sha1_hex("forged"); return; }
                                   }), "not the hash of its invariants", "a forged meaning_id") + "," +
                           refused(forge(Lh, [](std::vector<Seg>& ss) {
                                     for (auto& x : ss[0].ops) if (x.op == BOUND) { x.s[3] = x.s[3] + "1"; return; }
                                   }), "not the hash of its invariants", "a changed bound under the same meaning_id") + "," +
                           refused(early, "fused hot paths", "a fuse before it is due") + "," +
                           refused(reframed4(Lh, 0), "a source outside its sources part", "format 4: a source among the other ops") + "," +
                           refused(reframed4(Lh, 1), "not a source's op", "format 4: other ops in the sources part") + "," +
                           refused(reframed4(Lh, 2), "its sources stand outside its ops", "format 4: sources spliced past the ops") + "," +
                           codec_refusals(Lh, Ch, refused) + "]";
  const bool errs_ok = errs.find("\"ok\":false") == std::string::npos;
  // Adaptive parameters at their edges.
  const bool params_ok = n_eff_of(0) == 2 && n_eff_of(4) == 2 && n_eff_of(5) == 3 && n_eff_of(1 << 13) == 13 && n_eff_of(100000) == 14 && alpha_of(1) == 0 && alpha_of(0.75) == 0 &&
                         alpha_of(0.25) == 1 && alpha_of(std::ldexp(1.0, -30)) == 20 && routing_of(11, 100, Caps()) == R_SPARSE && routing_of(11, 103, Caps()) == R_DENSE &&
                         routing_of(15, 2000, Caps()) == R_FORCED && routing_of(10, 1, Caps()) == R_DENSE;
  std::string runs = "null";
  bool run_ok = true, profiles_alike = true;
  if (rerun) {
    const std::string rl = run_json("all", L.wire, Caps()), rc = run_json("all", C.wire, Caps());
    auto matched = [](const std::string& r) { const std::string e = "\"match\":true}"; return r.size() >= e.size() && r.compare(r.size() - e.size(), e.size(), e) == 0; };
    run_ok = matched(rl) && matched(rc);
    std::string w;
    const Run ql = run(L.wire, true, true, Caps(), w), qc = run(C.wire, true, true, Caps(), w);
    profiles_alike = ql.evolution == qc.evolution && ql.branch_masks == qc.branch_masks && ql.dispatch.digest == qc.dispatch.digest;
    runs = "{\"lossless-full\":" + rl + ",\"synaptic-compact\":" + rc + "}";
  }
  const bool ok = rt_l && rt_c && shaped && same_src == vs.size() && same_rec == vs.size() && same_body == xl.size() && sc.sources == 0 && prefix && resumed && idem && branch_kept &&
                  prefix_c && resumed_c && rewritten == 0 &&
                  errs_ok && params_ok && run_ok && profiles_alike && nbranch > 0;
  return "{\"versions\":" + std::to_string(vs.size()) + ",\"commits\":" + std::to_string(groups.size()) + ",\"branches\":" + std::to_string(nbranch) +
         ",\"lossless-full\":" + (shaped ? telemetry(L.wire, sl, nullptr) : "null") + ",\"synaptic-compact\":" + (shaped ? telemetry(C.wire, sc, nullptr) : "null") +
         ",\"history_bytes\":{\"lossless-full\":" + std::to_string(Lh.size()) + ",\"synaptic-compact\":" + std::to_string(Ch.size()) + ",\"lossless_without_deflate\":" + std::to_string(undeflated(Lh).size()) + "}" +
         ",\"round_trip\":{\"lossless-full\":" + (rt_l ? "true" : "false") + ",\"synaptic-compact\":" + (rt_c ? "true" : "false") + "}" +
         ",\"sources_identical\":" + std::to_string(same_src) + ",\"records_identical\":" + std::to_string(same_rec) + ",\"bodies_identical\":" + std::to_string(same_body) +
         ",\"growth\":{\"commits\":" + growth + ",\"prefix_compiled_alone\":" + (prefix ? "true" : "false") + ",\"resumed_from_half\":" + (resumed ? "true" : "false") +
         ",\"appended\":" + std::to_string(added1) + ",\"reimport_noop\":" + (idem ? "true" : "false") + ",\"branch_keeps_history\":" + (branch_kept ? "true" : "false") +
         ",\"compact\":{\"prefix_compiled_alone\":" + (prefix_c ? "true" : "false") + ",\"resumed_from_half\":" + (resumed_c ? "true" : "false") + ",\"appended\":" + std::to_string(added_c) +
         ",\"promoted\":" + std::to_string(promoted) + ",\"records_rewritten\":" + std::to_string(rewritten) + ",\"witnesses_appended\":" + std::to_string(appended_witnesses) + "}}" +
         ",\"errors\":" + errs + ",\"params\":" + (params_ok ? "true" : "false") + ",\"profiles_reason_alike\":" + (rerun ? (profiles_alike ? "true" : "false") : "null") +
         ",\"runs\":" + runs + (why_x.empty() ? "" : ",\"expand_error\":" + jquote(why_x)) + ",\"ok\":" + (ok ? "true" : "false") + "}";
}

// ---------------------------------------------------------------- the stress workload: bounded dispatch at scale
std::string stress_json(const J& j) {
  const int ents = std::max(110, std::min(10000, j.at("entities").t == 'd' ? (int)j.at("entities").d : 1000));
  const int commits = j.at("commits").t == 'd' ? (int)j.at("commits").d : 4;
  Opt o = options_of(j);
  if (!o.error.empty()) return "{\"error\":" + jquote(o.error) + "}";
  if (j.at("answers").t != 'b') o.answers = false;  // the reasoner's own answers at every commit: not what this measures
  const uint64_t small = j.at("small_cap").t == 'd' ? (uint64_t)j.at("small_cap").d : 65536;
  const auto t0 = std::chrono::steady_clock::now();
  const std::vector<mm::Version> vs = stress_versions(ents, commits);
  const Grower g = compile(vs, o);
  const auto t1 = std::chrono::steady_clock::now();
  std::string why;
  Shape sh;
  if (!shape_of(g.wire, sh, why)) return "{\"error\":" + jquote(why) + "}";
  Caps tight = o.caps;
  tight.max_pipeline_bytes = small;
  const Run q = run(g.wire, true, true, o.caps, why), c = run(g.wire, false, true, o.caps, why), qt = run(g.wire, true, true, tight, why);
  const auto t2 = std::chrono::steady_clock::now();
  if (!why.empty()) return "{\"error\":" + jquote(why) + "}";
  auto ms = [](std::chrono::steady_clock::time_point a, std::chrono::steady_clock::time_point b) { return std::to_string((long long)std::chrono::duration<double, std::milli>(b - a).count()); };
  auto disp = [](const Dispatch& d) {
    return "{\"capsules\":" + std::to_string(d.capsules) + ",\"chunks\":" + std::to_string(d.chunks) + ",\"dense\":" + std::to_string(d.dense) + ",\"sparse\":" + std::to_string(d.sparse) +
           ",\"forced\":" + std::to_string(d.forced) + ",\"peak_bytes\":" + std::to_string(d.peak_bytes) + ",\"total_bytes\":" + std::to_string(d.total_bytes) +
           ",\"max_pipeline_bytes\":" + std::to_string(d.cap_bytes) + ",\"under_cap\":" + (d.peak_bytes <= d.cap_bytes ? "true" : "false") + ",\"cpu_fallback\":" + std::to_string(d.fallback) + ",\"max_n_raw\":" + std::to_string(d.max_n_raw) +
           ",\"mask_digest\":\"" + hex16(d.digest) + "\"}";
  };
  const bool same = q.evolution == c.evolution && q.head.fam == c.head.fam && q.dispatch.digest == c.dispatch.digest && qt.dispatch.digest == q.dispatch.digest && qt.evolution == q.evolution;
  const bool ok = same && q.ok() && c.ok() && qt.ok() && q.dispatch.peak_bytes <= q.dispatch.cap_bytes && qt.dispatch.peak_bytes <= qt.dispatch.cap_bytes && qt.dispatch.chunks > 1 && q.dispatch.sparse > 0;
  return "{\"entities\":" + std::to_string(sh.entities) + ",\"statements\":" + meta_of(sh.st, "statements") + ",\"relations\":" + std::to_string(sh.relations) +
         ",\"sources\":" + std::to_string(vs.size()) + ",\"commits\":" + std::to_string(sh.commits) + ",\"telemetry\":" + telemetry(g.wire, sh, &q) +
         ",\"dispatch\":" + disp(q.dispatch) + ",\"tight\":" + disp(qt.dispatch) + ",\"backend\":\"cpu\",\"classical_qpu_identical\":" + (same ? "true" : "false") +
         ",\"max_abs_err\":" + sci(std::max(q.max_abs_err, q.dispatch.max_abs_err)) + ",\"problems\":" + std::to_string(q.problems.size() + c.problems.size() + qt.problems.size()) +
         ",\"compile_ms\":" + ms(t0, t1) + ",\"run_ms\":" + ms(t1, t2) + ",\"ok\":" + (ok ? "true" : "false") + "}";
}

// ---------------------------------------------------------------- the codec variants side by side
// The ledgers of a state as two digests: every witness (its statement, span and strength: what a citation shows) and every
// bound, by meaning. Programs written with different codecs hold the same.
std::pair<uint64_t, uint64_t> ledger_digests(const State& st) {
  std::vector<std::string> wl, bl;
  for (auto& kv : st) {
    const Ins& h = kv.second.ops[0];
    if (!has_ledger(h)) continue;
    for (auto& x : kv.second.ops)
      if (x.op == WITNESS_APPEND) {
        const Wit w = wit_of(x);
        wl.push_back(h.s[0] + "\t" + w.id + "\t" + std::to_string(w.ordinal) + "\t" + std::to_string(w.index) + "\t" + std::to_string(w.line) + "\t" + std::to_string(w.off) + "\t" +
                     std::to_string(w.len) + "\t" + std::to_string(w.hash) + "\t" + w.strength + "\t" + std::to_string(w.until) + "\t" + std::to_string(w.flags));
      } else if (x.op == BOUND) bl.push_back(h.s[0] + "\t" + join_with(x.s, "\t") + "\t" + std::to_string(x.n[0]));
  }
  std::sort(wl.begin(), wl.end());
  std::sort(bl.begin(), bl.end());
  return {fnv(join_with(wl, "\n")), fnv(join_with(bl, "\n"))};
}
// What a program's bytes are compared against: the raw text of its versions.
struct Baseline {
  size_t raw = 0;
  std::string ratios(size_t w) const { return std::string("\"ratio_vs_raw\":") + (raw ? ratio((double)w / raw) : "null"); }
  std::string sizes() const { return "\"raw_bytes\":" + std::to_string(raw); }
};
// The raw text of the same versions (streamed, one commit at a time).
Baseline baseline_of(const mm::Each& each, const Opt&) {
  Baseline b;
  each([&](std::vector<mm::Version>& g) { for (auto& v : g) b.raw += v.has_source ? v.source.size() : 0; return true; });
  return b;
}
Baseline baseline_of(const std::vector<mm::Version>& vs, const Opt& base) { return baseline_of(mm::each_of(vs), base); }
// A program's bytes against its baseline, as a telemetry field (meaning-cli synprog export --compare).
std::string compare_json(const Baseline& b, size_t program_bytes) {
  return "{" + b.sizes() + ",\"program_bytes\":" + std::to_string(program_bytes) + "," + b.ratios(program_bytes) + "}";
}
struct Variant { const char* name; int profile; CodecReq req; };
// The options compared: lossless-full rebuilt from its sources (the default) or written in full; synaptic-compact as format
// 2 wrote it, then each option added, then its default with each frame mode.
const std::vector<Variant>& variants() {
  static actor::Lazy<const std::vector<Variant>> v;
  return v([] { return std::vector<Variant>{
      {"lossless-full", LOSSLESS, {-1, -1, -1, -1}},
      {"lossless-full materialize", LOSSLESS, {0, -1, 0, 0}},
      {"lossless-full materialize single interned", LOSSLESS, {1, -1, 0, 1}},
      {"synaptic-compact format-2", COMPACT, {0, FR_INTERN, 0, 0}},
      {"synaptic-compact single", COMPACT, {1, FR_INTERN, 0, 0}},
      {"synaptic-compact single interned", COMPACT, {1, FR_INTERN, 0, 1}},
      {"synaptic-compact group_all rebuild interned", COMPACT, {0, FR_INTERN, 1, 1}},
      {"synaptic-compact", COMPACT, {-1, -1, -1, -1}},
      {"synaptic-compact keep_frames", COMPACT, {-1, FR_KEEP, -1, -1}},
      {"synaptic-compact drop_frames", COMPACT, {-1, FR_DROP, -1, -1}},
  }; });
}
// Each variant compiled over the same versions: its bytes against the raw text, its records, a round trip, and (runs) its passes in Classical and QPU Space (also under a tight
// pipeline cap), compared with the first variant's: masks at every commit and branch, families, dispatch, citations and
// bounds. names: only these variants (all when empty).
std::string codecs_json(const mm::Each& each, const Opt& base, bool branches, bool runs, const std::vector<std::string>& names) {
  const Baseline bl = baseline_of(each, base);
  size_t versions = 0;
  Caps tight = base.caps;
  tight.max_pipeline_bytes = 65536;
  std::unique_ptr<Run> ref;
  std::pair<uint64_t, uint64_t> ref_ledgers;
  uint64_t ref_ids = 0;
  bool all_ok = true;
  std::string out = "[";
  size_t n = 0;
  for (auto& vr : variants()) {
    if (!names.empty() && std::find(names.begin(), names.end(), vr.name) == names.end()) continue;
    Opt o = base;
    o.profile = vr.profile;
    o.codec = vr.req;
    std::string wire;
    Codec codec;
    {
      // The variant compiled as the versions stream (the compiler freed before its program is read back, so the peak is
      // the larger of the two, not their sum).
      Grower g = compile(each, o);
      if (branches) add_preset_branches(g);
      if (!n) versions = g.versions;
      codec = g.codec;
      wire = std::move(g.wire);
    }
    release_memory();
    std::string why, back;
    Shape sh;
    const bool shaped = shape_of(wire, sh, why);
    const bool rt = shaped && reencode(wire, back, why) && back == wire;
    // The same meaning_ids whatever the codec: it never changes how they are made.
    std::vector<std::string> ids;
    for (auto it = sh.st.lower_bound("3G\t"); it != sh.st.end() && it->first.compare(0, 3, "3G\t") == 0; ++it) ids.push_back(it->second.ops[0].s[0]);
    std::sort(ids.begin(), ids.end());
    const uint64_t id_digest = fnv(join_with(ids, "\n"));
    if (!n) ref_ids = id_digest;
    bool ok = shaped && rt && id_digest == ref_ids;
    std::string pj = "null";
    if (runs && shaped) {
      const Run q = run(wire, true, true, base.caps, why), c = run(wire, false, true, base.caps, why), qt = run(wire, true, true, tight, why);
      const auto led = ledger_digests(sh.st);
      const bool modes_same = q.evolution == c.evolution && q.head.fam == c.head.fam && q.dispatch.digest == c.dispatch.digest && q.branch_masks == c.branch_masks &&
                              qt.evolution == q.evolution && qt.dispatch.digest == q.dispatch.digest;
      if (!ref) { ref.reset(new Run(q)); ref_ledgers = led; }
      const bool masks = q.evolution == ref->evolution && q.branch_masks == ref->branch_masks, fams = q.head.fam == ref->head.fam, disp = q.dispatch.digest == ref->dispatch.digest;
      const bool cites = led.first == ref_ledgers.first, bounds = led.second == ref_ledgers.second;
      const bool runs_ok = q.ok() && c.ok() && qt.ok() && why.empty() && qt.dispatch.peak_bytes <= qt.dispatch.cap_bytes;
      ok = ok && modes_same && masks && fams && disp && cites && bounds && runs_ok;
      auto b = [](bool x) { return x ? "true" : "false"; };
      pj = std::string("{\"classical_qpu_identical\":") + b(modes_same) + ",\"masks_identical\":" + b(masks) + ",\"families_identical\":" + b(fams) + ",\"dispatch_identical\":" + b(disp) +
           ",\"citations_identical\":" + b(cites) + ",\"bounds_identical\":" + b(bounds) + ",\"answers\":" + std::to_string(q.answers) + ",\"answers_identical\":" + std::to_string(q.answers_same) +
           ",\"tight_chunks\":" + std::to_string(qt.dispatch.chunks) + ",\"tight_peak_bytes\":" + std::to_string(qt.dispatch.peak_bytes) +
           ",\"max_abs_err\":{\"lanes\":" + sci(q.max_abs_err) + ",\"capsule_energies\":" + sci(q.dispatch.max_abs_err) + "},\"ok\":" + b(runs_ok) + "}";
    }
    all_ok = all_ok && ok;
    const size_t w = wire.size();
    out += std::string(n++ ? "," : "") + "{\"variant\":" + jquote(vr.name) + ",\"profile\":" + jquote(profile_name(vr.profile)) + ",\"codec\":" + codec_json(codec) +
           ",\"program_bytes\":" + std::to_string(w) + "," + bl.ratios(w) + ",\"meaning_groups\":" + std::to_string(sh.meanings) +
           ",\"meaning_ids_digest\":\"" + hex16(id_digest) + "\",\"meaning_ids_identical\":" + (id_digest == ref_ids ? "true" : "false") +
           ",\"records\":{\"meaning_groups\":" + std::to_string(sh.c.groups) + ",\"single_witness\":" + std::to_string(sh.c.singles) + "}" +
           ",\"meanings_by_witnesses\":{\"single\":" + std::to_string(sh.single_witness) + ",\"multi\":" + std::to_string(sh.restated) + "}" +
           ",\"implied_lanes\":" + std::to_string(sh.c.implied_lanes) + ",\"interned_lists\":" + std::to_string(sh.c.lists.v.size()) + ",\"rebuilt\":{\"fuses\":" + std::to_string(sh.c.rebuilt_fuses) +
           ",\"kernels\":" + std::to_string(sh.c.rebuilt_kernels) + "},\"round_trip\":" + (rt ? "true" : "false") + ",\"parity\":" + pj + (why.empty() ? "" : ",\"error\":" + jquote(why)) +
           ",\"ok\":" + (ok ? "true" : "false") + "}";
  }
  return "{\"versions\":" + std::to_string(versions) + "," + bl.sizes() + ",\"variants\":" + out + "],\"ok\":" + (all_ok ? "true" : "false") + "}";
}
std::string codecs_json(const std::vector<mm::Version>& vs, const Opt& base, bool branches, bool runs, const std::vector<std::string>& names) {
  return codecs_json(mm::each_of(vs), base, branches, runs, names);
}

// ---------------------------------------------------------------- the reasoner's knowledge from the program
// The knowledge base a program states without any text: each source register's statement table in history order, added as the
// reasoner adds a record. A lossless-full program's tables are made from its records as they are rebuilt. A program whose
// sources are capsules' heads (format 3 and before) has no tables.
using Recs = std::vector<std::pair<std::string, std::pair<std::string, long long>>>;  // table, (commit, time)
// With `only`, the registers of those versions alone.
bool knowledge_records(const State& st, bool lossless, Recs& recs, std::string& why, const std::unordered_set<std::string>* only = nullptr) {
  for (auto it = st.lower_bound("4C\t"); it != st.end() && it->first.compare(0, 3, "4C\t") == 0; ++it) {
    if (!is_register(it->second.ops[0])) { why = "its sources are headed by capsules (format 3 or before): it has no statement tables"; return false; }
    if (only && !only->count(it->second.ops[0].s[1])) continue;
    Rehydrated x;
    std::vector<Ins> body;
    if (!rehydrate(it->second, x, body, lossless, why)) return false;
    std::string t = !x.table.empty() ? x.table : x.has_record ? statement_table(x.record) : "";
    if (t.empty()) { why = "register " + x.capsule_id + " (" + x.ref + "): no statement table"; return false; }
    recs.push_back({std::move(t), {x.commit, x.time}});
  }
  return true;
}
// A register as the store lists it: where its source is (ref, commit, time, workspace), what read it, the source's SHA-1,
// bytes and lines, the register's id, how many statements its table holds (claims, decisions and caveats) and, with
// with_table, the table itself.
std::string register_json(const Item& it, bool with_table) {
  const Ins& h = it.ops[0];
  const std::string* table = nullptr;
  for (auto& x : it.ops) if (x.op == STMTS) table = &x.b;
  size_t n = 0;
  if (table) {
    Parser p(*table);
    const J j = p.all();
    for (const char* sec : {"claims", "decisions", "caveats"}) n += j.at(sec).a.size();
  }
  const std::string ref = mm::unlex(h.s[0]);
  return "{\"ref\":" + jquote(ref) + ",\"commit\":" + jquote(h.s[1]) + ",\"time\":" + std::to_string(h.n[1]) + ",\"workspace\":" + jquote(h.s[2]) +
         ",\"analyzer\":" + jquote(h.s[4]) + ",\"schema\":" + jquote(h.s[5]) + ",\"sha1\":" + jquote(h.s[3]) + ",\"bytes\":" + std::to_string(h.n[6]) +
         ",\"lines\":" + std::to_string(h.n[7]) + ",\"register\":" + jquote(register_id(h.s[1], h.n[1], h.s[2], h.s[0], h.s[3])) +
         ",\"statements\":" + std::to_string(n) + (with_table ? ",\"table\":" + (table ? *table : std::string("null")) : std::string()) + "}";
}
// The reasoner's ops over the knowledge a program states, each answer's digest (and the answers, up to `show`): by default the
// ops the program recorded its answers for.
std::string knowledge_json(const State& st, int profile, const J& opts) {
  Recs recs;
  std::string why;
  if (!knowledge_records(st, profile == LOSSLESS, recs, why)) return "{\"error\":" + jquote(why) + "}";
  KB kb = mm::kb_of(recs);
  size_t facts = kb.facts.size(), edges = kb.edges.size(), tokens = 0;
  for (auto& f : kb.facts) tokens += f.feat != nullptr;
  std::vector<std::pair<std::string, std::string>> ops;
  for (auto& o : opts.at("ops").a) if (o.t == 'a' && o.a.size() == 2) ops.push_back({o.a[0].s, o.a[1].s});
  if (opts.at("ops").t != 'a')
    for (auto& kv : st) if (kv.second.ops[0].op == ANSWER) ops.push_back({kv.second.ops[0].s[1], kv.second.ops[0].s[2]});
  const size_t show = opts.at("show").t == 'd' ? (size_t)std::max(0.0, opts.at("show").d) : 0;
  std::string out = "{\"sources\":" + std::to_string(recs.size()) + ",\"statements\":" + std::to_string(facts) + ",\"relations\":" + std::to_string(edges) +
                    ",\"text_free\":" + std::to_string(tokens) + ",\"answers\":[";
  mm::Classical classical;
  mm::with_kb(kb, [&] {
    for (size_t i = 0; i < ops.size(); i++) {
      const std::string a = reason_impl(ops[i].first, ops[i].second);
      out += std::string(i ? "," : "") + "{\"op\":" + jquote(ops[i].first) + ",\"arg\":" + jquote(ops[i].second) + ",\"digest\":\"" + hex16(fnv(a)) + "\",\"bytes\":" +
             std::to_string(a.size()) + (i < show ? ",\"answer\":" + (a.empty() || (a[0] != '{' && a[0] != '[') ? jquote(a) : a) : std::string()) + "}";
    }
  });
  return out + "]}";
}

// ---------------------------------------------------------------- the program as circuits
// Every item of a state that carries gates, as QPU circuits with the QPU's exact angles. Its ops are the gates; the H and X
// layers around them are implied by the item's kind.
//   source     a source register (a capsule's head before format 4): H on every wire, each BLADE_ADD (mask, m, e) an
//              MCP(π·m·10^e) on its blade's wires (basis vector b on wire b mod n; the empty blade a global phase), H again
//   meaning    the same over its own blade (its entities on wires 1 to k, signed by its polarity), the angle π times its
//              corroboration (the sum of its current witnesses' strengths, an exact decimal)
//   lane       a product state per chunk (FUSE_ROT): wire 0 the confidence, Ry(2·asin√c) in the first chunk and X after it;
//              a wire per factor, Ry(2·asin√(1 − factor)) (inherited: 2·asin√(0.2·exp(−h·ln 2)·s)), or, for a fused chunk,
//              one Ry(2·acos√(product)); |⟨0…01|ψ⟩|² is the chunk's product, its exponent carried between chunks (SCALE_EXP2)
//   kernel     RM_KERNEL (k inputs, m outputs, polarity) and its RM_TERMs: H on the inputs, X on the complemented ones, H on
//              the outputs, an MCP(π) per monomial on its inputs and its output, H on the outputs, X again
//   threshold  SIN2_AMP: Ry(2·asin√t) on one wire
// Bounds, relations, conflicts, supersessions, impact hops, what-ifs and answers carry no gates: they are the circuits' exact
// section (ids, spans, decimals and lexemes), read as they are.
struct ItemCircuit {
  std::string key, kind;
  std::vector<qpu::Circuit> c;
  std::vector<qpu::State> analytic;  // each circuit's state, computed without running it
  int natural = 0;                   // the item's own wires (a source's basis, a meaning's entities and e0), before folding
};
const int kCircuitWires = 20;  // qpu::kMaxQubits
qpu::Circuit blade_circuit(const char* name, int n, const std::vector<std::pair<uint64_t, cap::Dec>>& terms, const std::string& params) {
  qpu::Circuit c;
  c.name = name;
  c.n = n;
  for (int j = 0; j < n; j++) c.g.push_back(qpu::G1(qpu::H, j));
  for (auto& t : terms) {
    uint64_t m = 0;
    for (int b = 0; b < 64; b++) if (t.first >> b & 1) m |= 1ULL << (b % n);
    qpu::Gate g;
    g.k = t.first ? qpu::MCP : qpu::GPH;
    g.mask = m;
    g.a.p = t.second.m; g.a.k10 = t.second.e;  // π·m·10^e, exactly
    c.g.push_back(g);
  }
  for (int j = 0; j < n; j++) c.g.push_back(qpu::G1(qpu::H, j));
  c.params = params;
  return c;
}
// A product state's amplitudes: each wire's Ry on |0⟩ (after an X when the circuit starts with one on it).
qpu::State product_state(const qpu::Circuit& c) {
  std::vector<double> a0(c.n, 1), a1(c.n, 0);
  for (auto& g : c.g) {
    if (g.k == qpu::X) { std::swap(a0[g.q], a1[g.q]); continue; }
    const double h = g.a.value() / 2, cs = std::cos(h), sn = std::sin(h);
    const double x0 = a0[g.q], x1 = a1[g.q];
    a0[g.q] = cs * x0 - sn * x1; a1[g.q] = sn * x0 + cs * x1;
  }
  qpu::State s((size_t)1 << c.n);
  for (size_t x = 0; x < s.size(); x++) {
    double v = 1;
    for (int w = 0; w < c.n && v != 0; w++) v *= x >> w & 1 ? a1[w] : a0[w];
    s[x] = v;
  }
  return s;
}
// A kernel's truth table from its terms alone: output j of x is the parity of the monomials y of j that (x ^ polarity) covers.
std::vector<uint32_t> kernel_truth(int k, int m, uint32_t pol, const std::vector<std::pair<int, uint32_t>>& terms) {
  std::vector<uint32_t> t((size_t)1 << k, 0);
  for (uint32_t x = 0; x < t.size(); x++)
    for (auto& tm : terms) if (((x ^ pol) & tm.second) == tm.second) t[x] ^= 1u << tm.first;
  return t;
}
qpu::State kernel_state(int k, int m, const std::vector<uint32_t>& truth) {  // Σx 2^(−k/2)|x⟩|f(x)⟩
  qpu::State st((size_t)1 << (k + m));
  const double a = std::exp(-0.5 * k * qpu::kLn2);
  for (uint32_t x = 0; x < truth.size(); x++) st[x | (size_t)truth[x] << k] = a;
  return st;
}
// The circuits of one item (none for an item that carries no gates). fold: the most wires a source's or meaning's circuit
// takes (0: kCircuitWires); a wider blade folds basis vector b onto wire b mod fold, as the capsule circuits did.
bool circuit_of(const std::string& key, const Item& it, int fold, ItemCircuit& out, bool analytic = true) {
  const Ins& h = it.ops[0];
  out = ItemCircuit();
  out.key = key;
  if (fold <= 0 || fold > kCircuitWires) fold = kCircuitWires;
  if (is_source(h)) {
    std::vector<std::pair<uint64_t, cap::Dec>> terms;
    int basis = 0;
    auto read = [&](const std::vector<Ins>& ops) {
      for (auto& x : ops) {
        if (x.op == BASIS) basis = (int)x.n[0] + 1;
        else if (x.op == BLADE_ADD) { cap::Dec d; d.m = x.n[1]; d.e = (int32_t)x.n[2]; terms.push_back({(uint64_t)x.n[0], d}); }
      }
    };
    read(it.ops);
    if (terms.empty()) {  // lossless-full keeps a source's text, not its blades: they are its analysis's
      Rehydrated x;
      std::vector<Ins> body;
      std::string why;
      if (!rehydrate(it, x, body, true, why)) return false;
      read(body);
    }
    if (terms.empty()) return false;
    out.kind = "source";
    out.natural = std::max(1, basis ? basis : (int)h.n[2]);
    const int n = std::min(out.natural, fold);
    const std::string id = is_register(h) ? register_id(h.s[1], h.n[1], h.s[2], h.s[0], h.s[3]) : std::string();
    const std::string params = "{\"source_id\":" + jquote(h.s[0]) + ",\"commit_sha\":" + jquote(h.s[1]) + (is_register(h) ? ",\"register_id\":\"" + id + "\",\"source_sha1\":\"" + h.s[3] + "\"" : ",\"record_id\":\"" + h.s[3] + "\"") +
                               ",\"terms\":" + std::to_string(terms.size()) + ",\"wires\":" + std::to_string(out.natural) + ",\"angle\":\"pi*coefficient\"}";
    out.c.push_back(blade_circuit("source", n, terms, params));
    if (analytic) out.analytic.push_back(qpu::analytic_capsule(out.c.back()));
    return true;
  }
  if (is_meaning(h)) {
    uint64_t mask = 0;
    int64_t sign = 1;
    bool blade = false;
    cap::Dec coef;
    bool exact = true;
    for (auto& x : it.ops) {
      if (x.op == BLADE_ADD) { mask = (uint64_t)x.n[0]; sign = x.n[1]; blade = true; }
      if (x.op != WITNESS_APPEND) continue;
      const Wit w = wit_of(x);
      cap::Dec d, s;
      if (w.until != 0) continue;
      if (!cap::dec_parse(w.strength, d) || !cap::dec_add(coef, d, s)) { exact = false; continue; }
      coef = s;
    }
    if (!blade || !exact) return false;
    if (sign < 0) coef = cap::dec_neg(coef);
    out.kind = "meaning";
    out.natural = 64 - __builtin_clzll(mask | 1);
    const int n = std::min(out.natural, fold);
    const std::string params = "{\"meaning_id\":" + jquote(h.s[0]) + ",\"kind\":" + jquote(h.s[1]) + ",\"corroboration\":" + jquote(cap::dec_str(coef)) + ",\"wires\":" + std::to_string(out.natural) +
                               ",\"angle\":\"pi*corroboration\"}";
    out.c.push_back(blade_circuit("meaning", n, {{mask, coef}}, params));
    if (analytic) out.analytic.push_back(qpu::analytic_capsule(out.c.back()));
    return true;
  }
  if (h.op == LANE) {
    const LaneV l = lane_view(key, it);
    std::vector<mm::Chunk> ch = l.ch;
    if (ch.empty()) ch.push_back({l.rs.size(), false});
    out.kind = "lane";
    size_t i = 0;
    for (size_t k = 0; k < ch.size(); k++) {
      const bool first = k == 0;
      std::vector<qpu::Angle> a;
      if (first) a.push_back(qr::sine_angle(l.base));
      if (ch[k].fused) {
        double prod = 1;
        for (size_t t = 0; t < ch[k].k && i + t < l.rs.size(); t++) prod *= l.rs[i + t].factor;
        qpu::Angle f;
        f.kind = 'c'; f.p = 1; f.q = 1; f.w = prod;
        a.push_back(f);
      } else
        for (size_t t = 0; t < ch[k].k && i + t < l.rs.size(); t++) a.push_back(qr::discount_angle(l.rs[i + t]));
      i += ch[k].k;
      qpu::Circuit c;
      c.name = "lane";
      c.n = (int)a.size() + (first ? 0 : 1);
      if (!first) c.g.push_back(qpu::G1(qpu::X, 0));
      for (size_t w = 0; w < a.size(); w++) c.g.push_back(qpu::GA(qpu::RY, (int)w + (first ? 0 : 1), a[w]));
      c.params = "{\"meaning_id\":" + jquote(l.mid) + ",\"circuit\":" + jquote(l.circuit) + ",\"chunk\":" + std::to_string(k) + ",\"factors\":" + std::to_string(ch[k].k) +
                 ",\"fused\":" + (ch[k].fused ? "true" : "false") + ",\"read\":1}";
      if (analytic) out.analytic.push_back(product_state(c));
      out.c.push_back(std::move(c));
    }
    out.natural = 0;
    for (auto& c : out.c) out.natural = std::max(out.natural, c.n);
    return true;
  }
  if (h.op == RM_KERNEL) {
    const int k = (int)h.n[0], m = (int)h.n[1];
    const uint32_t pol = (uint32_t)h.n[2];
    if (k < 1 || m < 1 || k + m > kCircuitWires) return false;
    std::vector<std::pair<int, uint32_t>> terms;
    for (size_t i = 1; i < it.ops.size(); i++) if (it.ops[i].op == RM_TERM) terms.push_back({(int)it.ops[i].n[0], (uint32_t)it.ops[i].n[1]});
    qpu::Circuit c;
    c.name = "kernel";
    c.n = k + m;
    char p[16];
    snprintf(p, sizeof p, "0x%x", pol);
    c.params = "{\"kernel\":" + jquote(h.s[0]) + ",\"inputs\":" + std::to_string(k) + ",\"outputs\":" + std::to_string(m) + ",\"polarity\":\"" + p + "\",\"monomials\":" + std::to_string(terms.size()) + "}";
    for (int i = 0; i < k; i++) c.g.push_back(qpu::G1(qpu::H, i));
    for (int i = 0; i < k; i++) if (pol >> i & 1) c.g.push_back(qpu::G1(qpu::X, i));
    for (int j = 0; j < m; j++) c.g.push_back(qpu::G1(qpu::H, k + j));
    for (auto& t : terms) { qpu::Gate g; g.k = qpu::MCP; g.q = k + t.first; g.mask = (uint64_t)t.second | (1ULL << (k + t.first)); g.a = qr::pi_angle(); c.g.push_back(g); }
    for (int j = 0; j < m; j++) c.g.push_back(qpu::G1(qpu::H, k + j));
    for (int i = 0; i < k; i++) if (pol >> i & 1) c.g.push_back(qpu::G1(qpu::X, i));
    out.kind = "kernel";
    out.natural = c.n;
    if (analytic) out.analytic.push_back(kernel_state(k, m, kernel_truth(k, m, pol, terms)));
    out.c.push_back(std::move(c));
    return true;
  }
  if (h.op == SIN2_AMP) {
    qpu::Circuit c;
    c.name = "threshold";
    c.n = 1;
    c.g.push_back(qpu::GA(qpu::RY, 0, qr::sine_angle(num_of(h.s[0]))));
    c.params = "{\"threshold\":" + jquote(h.s[0]) + ",\"boundary\":" + jquote(h.s[1]) + "}";
    out.kind = "threshold";
    out.natural = 1;
    if (analytic) out.analytic.push_back(product_state(c));
    out.c.push_back(std::move(c));
    return true;
  }
  return false;
}
std::string gate_json(const qpu::Gate& g) {
  std::string o = "[\"" + std::string(qpu::kGateNames[g.k]) + "\"";
  if (g.k == qpu::MCP || g.k == qpu::GPH) { char b[24]; snprintf(b, sizeof b, "\"0x%llx\"", (unsigned long long)g.mask); o += std::string(",") + b; }
  else o += "," + std::to_string(g.q);
  if (g.k == qpu::CP || g.k == qpu::CX || g.k == qpu::CZ || g.k == qpu::SWAP) o += "," + std::to_string(g.r);
  if (g.k == qpu::RX || g.k == qpu::RY || g.k == qpu::RZ || g.k == qpu::P || g.k == qpu::CP || g.k == qpu::MCP || g.k == qpu::GPH) o += "," + jquote(g.a.exact());
  return o + "]";
}
std::string circuit_json(const qpu::Circuit& c) {
  std::string o = "{\"name\":" + jquote(c.name) + ",\"qubits\":" + std::to_string(c.n) + ",\"params\":" + c.params + ",\"gates\":[";
  for (size_t i = 0; i < c.g.size(); i++) o += (i ? "," : "") + gate_json(c.g[i]);
  return o + "]}";
}
// Every circuit of a state, with each kind's checks: each circuit run gate by gate (f64) against its analytic state (blade
// circuits up to `simulate` wires); each lane's chunks read as amplitudes, their product against the classical product of
// its confidence and factors; each kernel's decoded table against the table its terms give and the analyzer's kernel.
struct CircuitsOpt { std::string kind = "all"; size_t list = 8; int fold = 0, simulate = 14; bool check = true; };
struct CircStats {
  std::map<std::string, size_t> items;
  size_t exact = 0, circuits = 0, gates = 0, folded = 0;
  int widest = 0;
  std::map<std::string, size_t> gate_kinds;
  std::map<std::string, std::array<double, 4>> by;  // per kind: runs, max error, kernel mismatches, lanes off by a rounding
  void merge(const CircStats& o) {
    for (auto& kv : o.items) items[kv.first] += kv.second;
    exact += o.exact; circuits += o.circuits; gates += o.gates; folded += o.folded; widest = std::max(widest, o.widest);
    for (auto& kv : o.gate_kinds) gate_kinds[kv.first] += kv.second;
    for (auto& kv : o.by) { auto& a = by[kv.first]; a[0] += kv.second[0]; a[1] = std::max(a[1], kv.second[1]); a[2] += kv.second[2]; a[3] += kv.second[3]; }
  }
};
// One item's checks: [ran, max error, kernel mismatch, lane rounding differs].
std::array<double, 4> check_circuit(const ItemCircuit& ic, const Item& it, int simulate) {
  std::array<double, 4> r{0, 0, 0, 0};
  if (ic.kind == "lane") {
    double m = 0.5;
    int ex = 1;
    for (size_t k = 0; k < ic.c.size(); k++) {
      const qpu::State s = qpu::run_fused(qpu::compile(ic.c[k], true), false);
      r[1] = std::max(r[1], qpu::max_err(s, ic.analytic[k]));
      const double v = s[1].real();
      int x = 0;
      m = std::frexp(m * v * v, &x);
      ex += x;
    }
    const LaneV l = lane_view(ic.key, it);
    mm::Lane ml; ml.base = l.base; ml.rs = l.rs;
    double cm = 0; int ce = 0;
    mm::product_classical(ml, cm, ce);
    const double q = mm::value_of(m, ex), c = mm::value_of(cm, ce);
    r[1] = std::max(r[1], std::fabs(q - c));
    r[3] = mm::round3(q) != mm::round3(c);
    r[0] = 1;
  } else if (ic.kind == "kernel") {
    const qpu::State s = qpu::run_fused(qpu::compile(ic.c[0], true), false);
    r[1] = qpu::max_err(s, ic.analytic[0]);
    const Ins& h = it.ops[0];
    const qr::Def* d = qr::def_named(h.s[0]);
    bool bad = !d || d->k != (int)h.n[0] || d->m != (int)h.n[1];
    for (uint32_t x = 0; !bad && x < (1u << d->k); x++) {
      uint32_t best = 0;
      double bm = -1;
      for (uint32_t y = 0; y < (1u << d->m); y++) { const double v = std::abs(s[x | (size_t)y << d->k]); if (v > bm) { bm = v; best = y; } }
      bad = best != qr::synth(*d).truth[x];
    }
    r[2] = bad;
    r[0] = 1;
  } else if (ic.c[0].n <= simulate) {
    for (size_t k = 0; k < ic.c.size(); k++) r[1] = std::max(r[1], qpu::max_err(qpu::run_ref(ic.c[k]), ic.analytic[k]));
    r[0] = 1;
  }
  return r;
}
// Every circuit of a state, with each kind's checks: each circuit run (f64) against its analytic state (blade circuits up to
// `simulate` wires, gate by gate); each lane's chunks read as amplitudes, their product against the classical product of its
// confidence and factors; each kernel's decoded table against the analyzer's. Items are made, checked and dropped a range at a
// time; the first `list` are listed gate by gate.
std::string circuits_json(const State& st, const CircuitsOpt& o) {
  std::vector<std::pair<const std::string*, const Item*>> its;
  its.reserve(st.size());
  for (auto& kv : st) its.push_back({&kv.first, &kv.second});
  // Each block of 64 items is counted into its own slot (no lock), and the slots are merged in order.
  const size_t kBlock = 64, blocks = (its.size() + kBlock - 1) / kBlock;
  std::vector<CircStats> part(blocks);
  actor::parallel_for(blocks, 1, [&](size_t b0, size_t e0) {
    for (size_t blk = b0; blk < e0; blk++) {
      CircStats& loc = part[blk];
      for (size_t i = blk * kBlock, e = std::min(its.size(), i + kBlock); i < e; i++) {
        ItemCircuit ic;
        if (!circuit_of(*its[i].first, *its[i].second, o.fold, ic, o.check)) { loc.exact++; continue; }
        if (o.kind != "all" && ic.kind != o.kind) continue;
        loc.items[ic.kind]++;
        if (ic.natural > ic.c[0].n) loc.folded++;
        for (auto& c : ic.c) { loc.circuits++; loc.gates += c.g.size(); loc.widest = std::max(loc.widest, c.n); for (auto& g : c.g) loc.gate_kinds[qpu::kGateNames[g.k]]++; }
        if (!o.check) continue;
        const auto r = check_circuit(ic, *its[i].second, o.simulate);
        if (!r[0]) continue;
        auto& a = loc.by[ic.kind];
        a[0]++; a[1] = std::max(a[1], r[1]); a[2] += r[2]; a[3] += r[3];
      }
    }
  });
  CircStats all;
  for (auto& p : part) all.merge(p);
  std::vector<CircStats>().swap(part);
  auto obj = [](const std::map<std::string, size_t>& m) {
    std::string s = "{";
    for (auto& kv : m) s += (s.size() > 1 ? "," : "") + jquote(kv.first) + ":" + std::to_string(kv.second);
    return s + "}";
  };
  std::string out = "{\"kind\":" + jquote(o.kind) + ",\"items\":" + obj(all.items) + ",\"exact_items\":" + std::to_string(all.exact) + ",\"circuits\":" + std::to_string(all.circuits) +
                    ",\"gates\":" + std::to_string(all.gates) + ",\"gate_kinds\":" + obj(all.gate_kinds) + ",\"widest\":" + std::to_string(all.widest) + ",\"folded\":" + std::to_string(all.folded);
  if (o.check) {
    bool pass = true;
    out += ",\"checks\":{";
    bool first = true;
    for (auto& kv : all.by) {
      const auto& a = kv.second;
      const bool ok = a[1] <= qpu::kTolF64 && a[2] == 0 && a[3] == 0;
      pass = pass && ok;
      out += std::string(first ? "" : ",") + jquote(kv.first) + ":{\"runs\":" + std::to_string((size_t)a[0]) + ",\"max_abs_err\":" + qpu::enum_(a[1]) +
             (kv.first == "kernel" ? ",\"mismatches\":" + std::to_string((size_t)a[2]) : std::string()) + (kv.first == "lane" ? ",\"rounding_differs\":" + std::to_string((size_t)a[3]) : std::string()) +
             ",\"pass\":" + (ok ? "true" : "false") + "}";
      first = false;
    }
    out += std::string("},\"pass\":") + (pass ? "true" : "false");
  }
  out += ",\"list\":[";
  size_t listed = 0;
  for (auto& kv : st) {
    if (listed >= o.list) break;
    ItemCircuit ic;
    if (!circuit_of(kv.first, kv.second, o.fold, ic, false) || (o.kind != "all" && ic.kind != o.kind)) continue;
    out += std::string(listed ? "," : "") + "{\"key\":" + jquote(ic.key) + ",\"kind\":" + jquote(ic.kind) + ",\"circuits\":[";
    for (size_t k = 0; k < ic.c.size(); k++) out += (k ? "," : "") + circuit_json(ic.c[k]);
    out += "]}";
    listed++;
  }
  return out + "]}";
}

// ---------------------------------------------------------------- citations by register
// A statement as the register of its source at a version states it, in a program (the store's branch, read once per `key`
// through `load`): the register's id and its source's SHA-1, the statement's section, line and span and its figures, from the
// register's statement table. `verified`: the table states the statement with the wording token `token`. False when the
// program has no register of `ref` at `version`.
bool register_cite(const std::string& key, const std::function<bool(std::string&)>& load, const std::string& ref, const std::string& version,
                   const std::string& id, const std::string& token, std::string& json, bool& verified) {
  struct Index { std::string key; std::map<std::string, Rehydrated> regs; };
  static actor::Lazy<Index> ix_;
  Index& ix = ix_([] { return Index(); });
  if (ix.key != key) {
    ix = Index();
    ix.key = key;
    std::string wire, why;
    State srcs;
    if (load(wire) && !wire.empty() && load_sources(wire, srcs, why))
      for (auto it = srcs.begin(); it != srcs.end(); ++it) {
        Rehydrated x;
        std::vector<Ins> body;
        if (rehydrate(it->second, x, body, false, why) && x.reg) ix.regs.emplace(x.ref + "\x1f" + x.commit, std::move(x));
      }
  }
  auto it = ix.regs.find(ref + "\x1f" + version);
  if (it == ix.regs.end()) return false;
  const Rehydrated& x = it->second;
  Parser p(x.table);
  const J t = p.all();
  const J* s = nullptr;
  std::string section;
  for (const char* sec : {"claims", "decisions", "caveats"})
    for (auto& c : t.at(sec).a) if (!s && c.at("id").t == 's' && c.at("id").s == id) { s = &c; section = sec; }
  verified = s && s->at("claim").t == 's' && s->at("claim").s == token;
  std::string bounds = "[";
  if (s)
    for (auto& qy : s->at("quantities").a)
      bounds += std::string(bounds.size() > 1 ? "," : "") + "{\"about\":" + jquote(qy.at("about").s) + ",\"comparator\":" + jquote(qy.at("comparator").s) + ",\"value\":" + jstr(qy.at("value")) +
                ",\"unit\":" + jquote(qy.at("unit").s) + ",\"base\":" + jstr(qy.at("base_value")) + ",\"base_unit\":" + jquote(qy.at("base_unit").s) + "}";
  const J& pv = s ? s->at("provenance") : t.at("none");
  json = "{\"register_id\":" + jquote(x.capsule_id) + ",\"source_sha1\":" + jquote(x.sha1) + ",\"section\":" + (s ? jquote(section) : std::string("null")) +
         ",\"line\":" + jstr(pv.at("line")) + ",\"offset\":" + jstr(pv.at("offset")) + ",\"length\":" + jstr(pv.at("length")) + ",\"bounds\":" + bounds + "],\"verified\":" + (verified ? "true" : "false") + "}";
  return true;
}

// ---------------------------------------------------------------- the resident program (the page's Reasoning, Ask, What if)
struct Resident {
  std::string wire;
  State head;
  int profile = LOSSLESS;
  std::map<std::string, std::string> cites;   // statement id -> its citations (JSON array), built on first use
  std::map<std::string, std::string> groups;  // meaning_id -> its witnesses' citations
  bool cited = false;
};
Resident& resident() {
  static actor::Lazy<Resident> r;
  return r([] { return Resident(); });
}
std::string set_resident(const std::string& wire, std::string& why) {
  Shape sh;
  if (!shape_of(wire, sh, why)) return "";
  Resident& r = resident();
  r = Resident();
  r.wire = wire;
  r.profile = sh.c.profile;
  r.head = sh.st;
  return telemetry(wire, sh, nullptr);
}
// Each witness of the head's ledgers as a citation: its meaning, witness id, source, record, commit and span, and (lossless-full)
// the span's text, checked against the hash the witness holds.
const std::map<std::string, std::string>& citations() {
  Resident& r = resident();
  if (r.cited) return r.cites;
  r.cited = true;
  std::string why;
  const bool lossless = r.profile == LOSSLESS;
  std::map<std::string, Rehydrated> srcs;
  for (auto it = r.head.lower_bound("4C\t"); it != r.head.end() && it->first.compare(0, 3, "4C\t") == 0; ++it) {
    Rehydrated x;
    std::vector<Ins> body;
    if (rehydrate(it->second, x, body, lossless, why)) srcs.emplace(it->first, std::move(x));
  }
  for (auto& kv : r.head) {
    const Ins& h = kv.second.ops[0];
    if (!has_ledger(h)) continue;
    for (auto& op : kv.second.ops) {
      if (op.op != WITNESS_APPEND) continue;
      const Wit w = wit_of(op);
      auto s = srcs.find(source_key(w.ordinal, w.index));
      if (s == srcs.end()) continue;
      const Rehydrated& x = s->second;
      std::string text = "null";
      bool verified = false;
      if (x.has_source && w.off >= 0 && w.len >= 0 && (size_t)(w.off + w.len) <= x.source.size()) {
        const std::string t = x.source.substr((size_t)w.off, (size_t)w.len);
        verified = mm::fnv32(t) == (uint32_t)w.hash;
        text = jquote(t);
      }
      const std::string c = "{\"meaning_id\":\"" + h.s[0] + "\",\"witness_id\":\"" + cap::sha1_hex(x.capsule_id + "\t" + w.id) + "\",\"statement\":" + jquote(w.id) +
                            ",\"kind\":" + jquote(h.op == SYN_LINK ? "relation" : h.s[1]) + ",\"source_id\":" + jquote(x.ref) + (x.reg ? ",\"source_sha1\":\"" + x.sha1 : ",\"record_id\":\"" + x.record_id) + "\",\"commit_sha\":" + jquote(x.commit) +
                            (x.reg ? ",\"register_id\":\"" : ",\"capsule_id\":\"") + x.capsule_id + "\",\"line\":" + std::to_string(w.line) + ",\"byte_offset\":" + std::to_string(w.off) + ",\"byte_length\":" + std::to_string(w.len) +
                            ",\"text_hash\":\"" + hex16((uint32_t)w.hash).substr(8) + "\",\"strength\":" + w.strength + ",\"current\":" + (w.until == 0 ? "true" : "false") +
                            ",\"text\":" + text + ",\"text_verified\":" + (verified ? "true" : "false") + "}";
      std::string& a = r.cites[w.id];
      a += (a.empty() ? "" : ",") + c;
      std::string& g = r.groups[h.s[0]];
      g += (g.empty() ? "" : ",") + c;
    }
  }
  return r.cites;
}
// A statement's citations, or (given a meaning_id) every witness of that meaning.
std::string cite_of(const std::string& id) {
  const auto& c = citations();
  auto it = c.find(id);
  if (it != c.end()) return "[" + it->second + "]";
  auto g = resident().groups.find(id);
  return g == resident().groups.end() ? "[]" : "[" + g->second + "]";
}
// The state at the head, or at the last branch segment named `branch`.
bool state_of(const std::string& wire, const std::string& branch, State& st, std::string& why) {
  Replay R;
  State b;
  bool found = branch.empty();
  if (!replay(wire, R, why, [&](const Seg& s, const State& x, const View&, bool br) { if (br && s.ops[0].s[0] == branch) { b = x; found = true; } return true; })) return false;
  if (!found) { why = "the program has no branch " + branch; return false; }
  st = branch.empty() ? std::move(R.st) : std::move(b);
  return true;
}
const char* kFamilies[] = {"supersessions", "conflicts", "guardrails", "impact", "rule_bounds", "what_if"};
std::string family_of(const std::string& key) { return key.substr(0, key.find('\t')); }
// The passes over a state in a mode (parity: both, compared).
struct ModePass { Pass p; bool parity = false, identical = true; size_t compared = 0; };
ModePass mode_pass(const State& st, const std::string& mode) {
  ModePass m;
  const View v = view_of(st);
  m.p = passes(st, v, mode != "classical", true);
  if (mode == "parity") {
    const Pass c = passes(st, v, false, true);
    m.parity = true;
    m.compared = c.fam.size();
    m.identical = c.fam == m.p.fam && c.mask == m.p.mask;
  }
  return m;
}
std::string masks_json(const Pass& p) {
  size_t n[6] = {0};
  for (auto& kv : p.mask) for (int b = 0; b < 6; b++) n[b] += (kv.second >> b) & 1;
  return "{\"superseded\":" + std::to_string(n[0]) + ",\"conflict\":" + std::to_string(n[1]) + ",\"guardrail\":" + std::to_string(n[2]) + ",\"impact\":" + std::to_string(n[3]) +
         ",\"bound\":" + std::to_string(n[4]) + ",\"what_if\":" + std::to_string(n[5]) + "}";
}
std::string reason_json(const std::string& mode) {
  Resident& r = resident();
  if (r.wire.empty()) return "{\"error\":\"no synaptic program is resident: compile, export or import one first\"}";
  const ModePass m = mode_pass(r.head, mode);
  std::map<std::string, size_t> fams;
  for (auto& f : kFamilies) fams[f] = 0;
  for (auto& kv : m.p.fam) fams[family_of(kv.first)] += kv.second.size();
  const Checked c = check_answers(r.head, m.p);
  return "{\"mode\":" + jquote(mode) + ",\"profile\":" + jquote(profile_name(r.profile)) + ",\"digest\":\"" + hex16(program_digest(r.wire)) + "\",\"families\":" + hist(fams) +
         ",\"masks\":" + masks_json(m.p) + ",\"somata_flagged\":" + std::to_string(m.p.mask.size()) + ",\"mask_digest\":\"" + hex16(m.p.mask_digest()) + "\"" +
         ",\"lanes\":{\"count\":" + std::to_string(m.p.lanes.size()) + ",\"paths\":" + hist(m.p.paths) + ",\"fuses_used\":" + std::to_string(m.p.lane_fuses_used) + "}" +
         ",\"impact_shortcuts\":" + std::to_string(m.p.shortcuts) + ",\"answers\":{\"checked\":" + std::to_string(c.answers) + ",\"identical\":" + std::to_string(c.same) + "}" +
         ",\"parity\":" + (m.parity ? "{\"families\":" + std::to_string(m.compared) + ",\"identical\":" + (m.identical ? "true" : "false") + "}" : "null") +
         ",\"ok\":" + (m.p.problems.empty() && c.same == c.answers && m.identical ? "true" : "false") + "}";
}
// One family's findings at the head (or a branch) with the citations of the statements they name.
std::string query_json(const J& j) {
  Resident& r = resident();
  if (r.wire.empty()) return "{\"error\":\"no synaptic program is resident: compile, export or import one first\"}";
  const std::string family = j.at("family").s, arg = j.at("arg").s, mode = j.at("mode").s.empty() ? "classical" : j.at("mode").s;
  if (std::find(std::begin(kFamilies), std::end(kFamilies), family) == std::end(kFamilies)) return "{\"error\":\"family is supersessions, conflicts, guardrails, impact, rule_bounds or what_if\"}";
  const size_t limit = j.at("limit").t == 'd' ? (size_t)j.at("limit").d : 20;
  const ModePass m = mode_pass(r.head, mode);
  std::vector<std::string> lines;
  for (auto& kv : m.p.fam) if (family_of(kv.first) == family && (arg.empty() || kv.first == mm::fkey(family, arg))) lines.insert(lines.end(), kv.second.begin(), kv.second.end());
  const auto& cites = citations();
  std::string out = "[";
  for (size_t i = 0; i < lines.size() && i < limit; i++) {
    std::string cs = "[";
    std::set<std::string> seen;
    for (size_t a = 0, e; a <= lines[i].size(); a = e + 1) {
      e = lines[i].find('|', a);
      if (e == std::string::npos) e = lines[i].size();
      const std::string part = lines[i].substr(a, e - a);
      auto it = cites.find(part);
      if (it != cites.end() && seen.insert(part).second) cs += std::string(cs.size() > 1 ? "," : "") + "{\"statement\":" + jquote(part) + ",\"citations\":[" + it->second + "]}";
      else if (it == cites.end() && part.size() == 40 && resident().groups.count(part) && seen.insert(part).second)
        cs += std::string(cs.size() > 1 ? "," : "") + "{\"meaning_id\":" + jquote(part) + ",\"citations\":[" + resident().groups.at(part) + "]}";
    }
    out += std::string(i ? "," : "") + "{\"finding\":" + jquote(lines[i]) + ",\"somata\":" + cs + "]}";
  }
  return "{\"family\":" + jquote(family) + ",\"arg\":" + jquote(arg) + ",\"mode\":" + jquote(mode) + ",\"profile\":" + jquote(profile_name(r.profile)) + ",\"count\":" + std::to_string(lines.size()) +
         ",\"findings\":" + out + "],\"cut\":" + (lines.size() > limit ? "true" : "false") + ",\"parity\":" + (m.parity ? (m.identical ? "true" : "false") : "null") + "}";
}
// A what-if branch on the resident program: the hypothesis's segment appended (the history as it is), and what it changes
// against the head, in the mode. The hypothesis is reasoned against the program's knowledge: rebuilt from its sources
// (lossless-full) or from its statement tables (synaptic-compact, format 4), without text.
std::string fork_json(const J& j) {
  Resident& r = resident();
  if (r.wire.empty()) return "{\"error\":\"no synaptic program is resident: compile, export or import one first\"}";
  mm::Version h;
  std::string name = j.at("name").s;
  if (j.at("preset").t == 's') {
    if (!preset_source(j.at("preset").s, h.ref, h.source)) return "{\"error\":\"unknown preset\"}";
    if (name.empty()) name = j.at("preset").s;
  } else { h.ref = j.at("ref").s; h.source = j.at("text").s; }
  if (h.ref.empty()) return "{\"error\":\"synprog.fork takes a preset, or a ref and its text\"}";
  if (name.empty()) name = h.ref;
  h.has_source = true;
  h.record = analyze_impl(h.source, h.ref);
  const std::string mode = j.at("mode").s.empty() ? "classical" : j.at("mode").s;
  std::string why;
  Grower g;
  size_t added = 0;
  mm::Classical classical;
  if (r.profile == LOSSLESS) {
    std::vector<mm::Version> vs;
    if (!versions_of(r.head, vs, why) || !resume(g, r.wire, vs, Opt(), added, why)) return "{\"error\":" + jquote(why) + "}";
  } else if (!grow(g, r.wire, std::vector<mm::Version>(), Opt(), added, why))
    return "{\"error\":" + jquote("a synaptic-compact program is branched from its statement tables: " + why) + "}";
  const size_t before = g.wire.size();
  g.branch(name, h);
  State b;
  if (!state_of(g.wire, name, b, why)) return "{\"error\":" + jquote(why) + "}";
  const ModePass mh = mode_pass(r.head, mode), mb = mode_pass(b, mode);
  std::string intro = "[", res = "[";
  size_t ni = 0, nr = 0;
  std::map<std::string, std::vector<std::string>> keys;
  for (auto& kv : mh.p.fam) keys[kv.first];
  for (auto& kv : mb.p.fam) keys[kv.first];
  const std::vector<std::string> none;
  for (auto& kv : keys) {
    if (family_of(kv.first) == "what_if") continue;  // the presets' own findings, reasoned again on the fork
    auto a = mh.p.fam.find(kv.first), c = mb.p.fam.find(kv.first);
    const auto &A = a == mh.p.fam.end() ? none : a->second, &C = c == mb.p.fam.end() ? none : c->second;
    std::vector<std::string> in, out;
    std::set_difference(C.begin(), C.end(), A.begin(), A.end(), std::back_inserter(in));
    std::set_difference(A.begin(), A.end(), C.begin(), C.end(), std::back_inserter(out));
    for (auto& x : in) if (ni++ < 50) intro += std::string(ni > 1 ? "," : "") + jquote(x);
    for (auto& x : out) if (nr++ < 50) res += std::string(nr > 1 ? "," : "") + jquote(x);
  }
  size_t changed_masks = 0;
  for (auto& kv : mb.p.mask) { auto it = mh.p.mask.find(kv.first); changed_masks += it == mh.p.mask.end() || it->second != kv.second; }
  for (auto& kv : mh.p.mask) changed_masks += !mb.p.mask.count(kv.first);
  const std::string tel = set_resident(g.wire, why);
  return "{\"branch\":" + jquote(name) + ",\"mode\":" + jquote(mode) + ",\"segment_bytes\":" + std::to_string(g.wire.size() - before) + ",\"introduced\":" + intro + "],\"introduced_count\":" + std::to_string(ni) +
         ",\"resolved\":" + res + "],\"resolved_count\":" + std::to_string(nr) + ",\"mergeable\":" + (ni == 0 ? "true" : "false") + ",\"somata_changed\":" + std::to_string(changed_masks) +
         ",\"parity\":" + (mb.parity ? (mb.identical && mh.identical ? "true" : "false") : "null") + ",\"telemetry\":" + (tel.empty() ? "null" : tel) + "}";
}
}  // namespace syn

namespace qpu {
// The resident program's circuits of one kind, the first sp.batch of them (0: all, at most 4096), each on the widest one's
// wires: a circuit's analytic state is placed at the same indices, the extra wires idle at |0⟩.
std::vector<Item> program_items(const Spec& sp) {
  std::vector<Item> v;
  const syn::Resident& r = syn::resident();
  const size_t want = sp.batch ? (size_t)sp.batch : 4096;
  for (auto& kv : r.head) {
    if (v.size() >= want) break;
    syn::ItemCircuit ic;
    if (!syn::circuit_of(kv.first, kv.second, sp.n, ic) || ic.kind != sp.items) continue;
    for (size_t k = 0; k < ic.c.size() && v.size() < want; k++) { Item it; it.c = std::move(ic.c[k]); it.analytic = std::move(ic.analytic[k]); v.push_back(std::move(it)); }
  }
  int n = 0;
  for (auto& it : v) n = std::max(n, it.c.n);
  for (auto& it : v)
    if (it.c.n < n) { it.c.n = n; it.analytic.resize((size_t)1 << n); }  // idle wires: the state's indices are unchanged
  return v;
}
}  // namespace qpu

// ---------------------------------------------------------------- Synlang: the human-readable source of a program
//   commit ID [time N]      opens a commit segment (versions up to the next `commit` belong to it)
//   source REF              names the source the following lines belong to (REF defaults to "synlang")
//   # text                  a comment; blank lines are ignored
//   any other line          a statement of the current source (rules, relations, scopes and whatifs are written as sentences
//                           and canonicalised into meaning_id groups by the analyzer; exact bounds stay exact decimals)
// Each (commit, source) becomes one version, compiled by the Grower like any other.
namespace synlang {
bool parse(const std::string& text, std::vector<mm::Version>& out, std::string& why) {
  std::string commit = "c1", ref = "synlang";
  std::map<std::pair<std::string, std::string>, size_t> at;
  std::map<std::string, long long> times;
  std::vector<std::string> bodies;
  std::vector<std::pair<std::string, std::string>> keys;
  size_t ln = 0;
  for (size_t b = 0; b <= text.size();) {
    size_t e = text.find('\n', b);
    if (e == std::string::npos) e = text.size();
    std::string l = text.substr(b, e - b);
    b = e + 1;
    ln++;
    while (!l.empty() && (l.back() == '\r' || l.back() == ' ' || l.back() == '\t')) l.pop_back();
    size_t f = l.find_first_not_of(" \t");
    if (f == std::string::npos || l[f] == '#') continue;
    l = l.substr(f);
    auto word = [&](const char* w) { const size_t n = strlen(w); return l.compare(0, n, w) == 0 && (l.size() == n || l[n] == ' ' || l[n] == '\t'); };
    if (word("commit")) {
      std::istringstream is(l.substr(6));
      std::string id, kw, t;
      is >> id >> kw >> t;
      if (id.empty() || (!kw.empty() && (kw != "time" || t.empty() || t.find_first_not_of("0123456789") != std::string::npos))) { why = "line " + std::to_string(ln) + ": commit takes an id and optionally time N"; return false; }
      commit = id; times[id] = kw.empty() ? 0 : atoll(t.c_str()); ref = "synlang";
    } else if (word("source")) {
      const size_t p = l.find_first_not_of(" \t", 6);
      if (p == std::string::npos) { why = "line " + std::to_string(ln) + ": source takes a ref"; return false; }
      ref = l.substr(p);
    } else {
      const auto k = std::make_pair(commit, ref);
      auto it = at.find(k);
      if (it == at.end()) { it = at.emplace(k, bodies.size()).first; bodies.emplace_back(); keys.push_back(k); }
      bodies[it->second] += l + "\n";
    }
  }
  if (bodies.empty()) { why = "the program has no statements"; return false; }
  for (size_t i = 0; i < bodies.size(); i++) {
    mm::Version v;
    v.ref = keys[i].second; v.commit = keys[i].first; v.source = bodies[i]; v.has_source = true;
    v.time = times.count(v.commit) ? times[v.commit] : 0;
    v.record = analyze_impl(v.source, v.ref);
    out.push_back(std::move(v));
  }
  return true;
}
}  // namespace synlang

// ---------------------------------------------------------------- reasoner ops (synprog.*)
//   synprog.compile  {"source":"demo"|"capsules"|"text"|"stress", "profile":"lossless-full"|"synaptic-compact", "deflate",
//                    "answers", "kernels", "whatif", "branches", "max_dense_qubits", "max_pipeline_bytes", the codec:
//                    "single_witness":"group_all"|"compact_single_witness", "frames":"keep_frames"|"intern_templates"|
//                    "drop_frames", "derived":"materialize"|"rebuild", "tables":"inline"|"interned", "compare", ...}
//                    -> the JSON envelope (the program as base64, with its telemetry; with compare, its bytes against the
//                    raw text of the same versions); the program becomes resident
//                    "source":"synlang" compiles the Synlang program in "text" (see namespace synlang)
//   synprog.inspect  program            -> header, segments, telemetry, the first ops disassembled
//   synprog.run      mode \t program [\t caps]  -> every commit's passes in classical | qpu | parity | all, checked
//   synprog.append   program \t spec    -> the program grown by the commits of spec's source it does not have yet
//   synprog.codecs   {"source", "variants":[names], "runs", "branches", ...} -> every codec variant over the same versions:
//                                          bytes and ratio to the raw text, records, round trip, parity
//   synprog.demo     [norun]            -> the self-check over the demo's versions
//   synprog.grouping                    -> meaning-first grouping over phrasing_versions(): the groups and their ledgers
//   synprog.stress   {"entities","commits","small_cap"}  -> bounded dispatch at scale
//   synprog.load     program            -> makes it resident (checked); synprog.status -> the resident program's telemetry
//   synprog.reason   mode               -> the resident head's passes; synprog.query {family, arg, mode, limit} -> findings
//                                          with citations; synprog.cite id -> a statement's (or a meaning_id's) witnesses
//   synprog.fork     {"preset"|"ref","text", "name", "mode"} -> a what-if branch on the resident program and its diff
// A program is .synprog bytes, base64, or a JSON envelope.
std::string synprog_op(const std::string& op, const std::string& arg) {
  using namespace syn;
  auto obj = [&](J& j) {
    const std::string spec = arg.empty() ? "{}" : arg;
    Parser ps(spec);
    j = ps.all();
    return ps.ok && j.t == 'o';
  };
  auto resident_env = [&](const std::string& wire, const std::string& compare = "") {
    std::string why;
    std::string tel = set_resident(wire, why);
    if (tel.empty()) return "{\"error\":" + jquote(why) + "}";
    if (!compare.empty()) tel = tel.substr(0, tel.size() - 1) + ",\"compare\":" + compare + "}";
    return envelope(wire, tel, resident().profile);
  };
  std::string synlang_error;
  auto versions_for = [&](const J& j) {
    const std::string src = j.at("source").s;
    std::vector<mm::Version> vs;
    if (src == "text") {
      mm::Version v; v.ref = j.at("ref").s; v.source = j.at("text").s; v.has_source = true; v.record = analyze_impl(v.source, v.ref);
      vs.push_back(v);
    } else if (src == "capsules") {
      for (auto& c : cap::working_set()) { mm::Version v; Parser pr(c.record); const J r = pr.all(); v.ref = r.at("source").at("ref").s; v.commit = c.commit; v.time = c.time; v.record = c.record; vs.push_back(v); }
    } else if (src == "synlang") {
      std::string why;
      if (!synlang::parse(j.at("text").s, vs, why)) { vs.clear(); synlang_error = why; }
    } else if (src == "stress") vs = stress_versions(j.at("entities").t == 'd' ? (int)j.at("entities").d : 1000, j.at("commits").t == 'd' ? (int)j.at("commits").d : 4);
    else vs = mm::demo_versions();
    return vs;
  };
  if (op == "synprog.compile") {
    J j;
    if (!obj(j)) return "{\"error\":\"synprog.compile takes a JSON object\"}";
    const Opt o = options_of(j);
    if (!o.error.empty()) return "{\"error\":" + jquote(o.error) + "}";
    const std::string src = j.at("source").s;
    const std::vector<mm::Version> vs = versions_for(j);
    if (!synlang_error.empty()) return "{\"error\":" + jquote("synlang: " + synlang_error) + "}";
    mm::Classical classical;
    Grower g = compile(vs, o);
    if (j.at("branches").t == 'b' ? j.at("branches").d != 0 : src.empty() || src == "demo") add_preset_branches(g);
    const bool compare = j.at("compare").t == 'b' && j.at("compare").d != 0;
    return resident_env(g.wire, compare ? compare_json(baseline_of(vs, o), g.wire.size()) : "");
  }
  if (op == "synprog.codecs") {
    J j;
    if (!obj(j)) return "{\"error\":\"synprog.codecs takes a JSON object\"}";
    Opt o = options_of(j);
    if (j.at("answers").t != 'b' && j.at("source").s == "stress") o.answers = false;  // as synprog.stress
    const std::string src = j.at("source").s;
    std::vector<std::string> names;
    for (auto& x : j.at("variants").a) names.push_back(x.s);
    for (auto& nm : names) {
      bool known = false;
      for (auto& vr : variants()) known = known || nm == vr.name;
      if (!known) return "{\"error\":" + jquote("unknown codec variant " + nm) + "}";
    }
    return codecs_json(versions_for(j), o, j.at("branches").t == 'b' ? j.at("branches").d != 0 : src.empty() || src == "demo", j.at("runs").t == 'b' ? j.at("runs").d != 0 : true, names);
  }
  if (op == "synprog.inspect") return inspect_json(arg, 64);
  if (op == "synprog.run") {
    auto v = split(arg, 3);
    if (v.size() < 2) return "{\"error\":\"want a mode, then a program\"}";
    Caps caps;
    if (v.size() > 2 && !v[2].empty()) { Parser p(v[2]); const J j = p.all(); if (p.ok && j.t == 'o') caps = caps_of(j); }
    return run_json(v[0], v[1], caps);
  }
  if (op == "synprog.append") {
    auto v = split(arg, 2);
    std::string wire, why;
    if (!read_any(v[0], wire, why)) return "{\"error\":" + jquote(why) + "}";
    const std::string spec = v.size() > 1 && !v[1].empty() ? v[1] : "{}";
    Parser ps(spec);
    const J j = ps.all();
    std::vector<mm::Version> vs;
    if (j.at("source").s == "capsules")
      for (auto& c : cap::working_set()) { mm::Version x; Parser pr(c.record); const J r = pr.all(); x.ref = r.at("source").at("ref").s; x.commit = c.commit; x.time = c.time; x.record = c.record; vs.push_back(x); }
    else if (j.at("source").s == "stress") vs = stress_versions(j.at("entities").t == 'd' ? (int)j.at("entities").d : 1000, j.at("commits").t == 'd' ? (int)j.at("commits").d : 4);
    else vs = mm::demo_versions();
    Grower g;
    size_t added = 0;
    mm::Classical classical;
    const Opt ao = options_of(j);
    if (!ao.error.empty()) return "{\"error\":" + jquote(ao.error) + "}";
    if (!resume(g, wire, vs, ao, added, why)) return "{\"error\":" + jquote(why) + "}";
    const std::string env = resident_env(g.wire);
    if (env.compare(0, 9, "{\"error\":") == 0) return env;
    return env.substr(0, env.size() - 1) + ",\"added_commits\":" + std::to_string(added) + ",\"appended_bytes\":" + std::to_string(g.wire.size() - wire.size()) +
           ",\"prefix_kept\":" + (g.wire.compare(0, wire.size(), wire) == 0 ? "true" : "false") + "}";
  }
  if (op == "synprog.demo") return demo_json(arg != "norun");
  if (op == "synprog.grouping") return grouping_json();
  if (op == "synprog.stress") { J j; if (!obj(j)) return "{\"error\":\"synprog.stress takes a JSON object\"}"; return stress_json(j); }
  if (op == "synprog.load") {
    std::string wire, why;
    if (!read_any(arg, wire, why)) return "{\"error\":" + jquote(why) + "}";
    const std::string tel = set_resident(wire, why);
    if (tel.empty()) return "{\"error\":" + jquote(why) + "}";
    return "{\"resident\":true,\"digest\":\"" + hex16(program_digest(wire)) + "\",\"telemetry\":" + tel + "}";
  }
  if (op == "synprog.status") {
    const Resident& r = resident();
    if (r.wire.empty()) return "{\"resident\":false}";
    std::string why;
    Shape sh;
    shape_of(r.wire, sh, why);
    return "{\"resident\":true,\"digest\":\"" + hex16(program_digest(r.wire)) + "\",\"telemetry\":" + telemetry(r.wire, sh, nullptr) + "}";
  }
  if (op == "synprog.export") {  // the resident program as an envelope
    const Resident& r = resident();
    if (r.wire.empty()) return "{\"error\":\"no synaptic program is resident\"}";
    std::string why;
    Shape sh;
    shape_of(r.wire, sh, why);
    return envelope(r.wire, telemetry(r.wire, sh, nullptr), r.profile);
  }
  if (op == "synprog.reason") return reason_json(arg.empty() ? "classical" : arg);
  if (op == "synprog.query") { J j; if (!obj(j)) return "{\"error\":\"synprog.query takes a JSON object\"}"; return query_json(j); }
  if (op == "synprog.cite") {
    if (resident().wire.empty()) return "{\"error\":\"no synaptic program is resident\"}";
    const std::string c = cite_of(arg);
    return "{\"" + std::string(citations().count(arg) ? "statement" : "meaning_id") + "\":" + jquote(arg) + ",\"profile\":" + jquote(profile_name(resident().profile)) + ",\"citations\":" + c + "}";
  }
  if (op == "synprog.fork") { J j; if (!obj(j)) return "{\"error\":\"synprog.fork takes a JSON object\"}"; return fork_json(j); }
  if (op == "synprog.knowledge") {  // options, then (after a tab) a program; without one, the resident program
    auto v = split(arg, 2);
    const std::string spec = v[0].empty() ? "{}" : v[0];  // named: a Parser keeps a reference to its input
    Parser ps(spec);
    const J j = ps.all();
    if (!ps.ok || j.t != 'o') return "{\"error\":\"synprog.knowledge takes a JSON object, then a tab and a program\"}";
    if (v.size() > 1 && !v[1].empty()) {
      std::string wire, why;
      Shape sh;
      if (!read_any(v[1], wire, why) || !shape_of(wire, sh, why)) return "{\"error\":" + jquote(why) + "}";
      return knowledge_json(sh.st, sh.c.profile, j);
    }
    const Resident& r = resident();
    if (r.wire.empty()) return "{\"error\":\"no synaptic program is resident\"}";
    return knowledge_json(r.head, r.profile, j);
  }
  if (op == "synprog.circuits") {  // options, then (after a tab) a program; without one, the resident program
    auto v = split(arg, 2);
    const std::string spec = v[0].empty() ? "{}" : v[0];  // named: a Parser keeps a reference to its input
    Parser ps(spec);
    const J j = ps.all();
    if (!ps.ok || j.t != 'o') return "{\"error\":\"synprog.circuits takes a JSON object, then a tab and a program\"}";
    CircuitsOpt co;
    if (j.at("kind").t == 's') co.kind = j.at("kind").s;
    if (co.kind != "all" && co.kind != "source" && co.kind != "meaning" && co.kind != "lane" && co.kind != "kernel" && co.kind != "threshold")
      return "{\"error\":\"kind is all, source, meaning, lane, kernel or threshold\"}";
    if (j.at("list").t == 'd') co.list = (size_t)std::max(0.0, j.at("list").d);
    if (j.at("fold").t == 'd') co.fold = (int)j.at("fold").d;
    if (j.at("simulate").t == 'd') co.simulate = std::min(kCircuitWires, (int)j.at("simulate").d);
    if (j.at("check").t == 'b') co.check = j.at("check").d != 0;
    if (v.size() > 1 && !v[1].empty()) {
      std::string wire, why;
      Shape sh;
      if (!read_any(v[1], wire, why) || !shape_of(wire, sh, why)) return "{\"error\":" + jquote(why) + "}";
      const std::string o = circuits_json(sh.st, co);
      return "{\"program\":\"" + hex16(program_digest(wire)) + "\",\"format\":" + std::to_string(sh.c.version) + "," + o.substr(1);
    }
    const Resident& r = resident();
    if (r.wire.empty()) return "{\"error\":\"no synaptic program is resident\"}";
    const std::string o = circuits_json(r.head, co);
    return "{\"program\":\"" + hex16(program_digest(r.wire)) + "\",\"resident\":true," + o.substr(1);
  }
  return "{\"error\":\"unknown op\"}";
}
}  // namespace
