// Synaptic micro-programs (.synprog): a branch's knowledge grouped by meaning first, then compiled to compact bytecode as an
// append-only, commit-anchored synaptic network, grown one segment per commit. Included by meaning.cpp after progcore.cpp (it
// reuses that file's DEFLATE codec, CRC-32, symbol pool and the per-source derivation); not compiled alone.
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
//                  ledger: one WITNESS_APPEND per occurrence (the source it is in, the statement's id, its line, byte span
//                  and the span's hash, its confidence, the version that retired it). Groups sharing (context, entities,
//                  frame, scope) form a semantic slot frame (their keys are adjacent); corroboration and source diversity
//                  are read off the ledgers.
//   sources        one soma per stored version (GROUP_INIT, kind source: its register): its header, its sparse ECGA
//                  multivector (BASIS, BLADE_ADD) and (format 4) its statement table. Witnesses point into it
//                  (raw_bytes_ref).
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
//   header   "SYNP", version (5; 1 to 4 are still read), profile (1 synaptic-compact; 0 was lossless-full, removed in 2.x: it
//            kept its sources' text, and is refused), flags (1 deflate), the codec (format 3; 0 before), CRC-32 of those 8
//   segment  0x53 'S', kind (0 commit, 1 branch), the body's length and the payload's (LEB128), the chain digest (FNV-1a 64
//            of the previous segment's digest, or the header's, then the body), the payload (raw DEFLATE of the body with
//            the previous bodies' last 32 KiB as its dictionary, when flag 1), CRC-32 of the segment's bytes before it.
//            Format 4 adds its sources part (its registers, blades and statement tables: own pool and dictionary); format 5
//            keeps its statement tables in a frame of their own after it ('T', checked by the SHA-256 the segment carries:
//            see segment5), so the circuits are read without them.
//   body     the strings the segment adds to the symbol pool (count, then each: LEB128 length·2, +1 when hex packed to half;
//            1 a derived meaning_id; 3 a frame token's eight bytes; 40-hex ids packed to 20 bytes), then ops
//            until the body ends: one opcode byte and its operands (pool slots and integers as LEB128, signed ones zigzag;
//            times, offsets, blade masks and state indices as deltas; doubles as their shortest exact decimal in the pool;
//            commit and record ids as 20 raw bytes; digests as 8). SET_GROUP, SET_SCOPE and SET_PRED set registers that the
//            next ops' group, scope and predicate operands then omit. Not written, the reader derives them: a meaning_id
//            its segment's item hashes to; a lane's circuit digest (D 0), or its whole body when the program wrote that
//            circuit before (D 2 and the circuit's index: circuits are numbered as lanes written in full first give them);
//            a meaning's own blade (meaning_blade), when its GROUP_INIT says so with kind 3 on the wire.
// The profile: synaptic-compact. No source or record text: sources keep their registers, blades and statement tables;
// meanings, witnesses (ids, spans, text hashes), exact bounds and the executable program are kept once per meaning. A
// citation names its register, statement and span, not text.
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
constexpr int kDirVersion = 4;  // a store's directory's header (its frames are format 4's; it does not follow the programs' format)
enum : uint8_t { COMPACT = 1 };  // the header's profile byte (0 was lossless-full: refused; 2 is a store's directory)
enum : uint8_t { F_DEFLATE = 1 };
enum : uint8_t { SEG_COMMIT = 0, SEG_BRANCH = 1 };
const char* profile_name(int p) { return p == COMPACT ? "synaptic-compact" : p == 0 ? "lossless-full" : "unknown"; }
// The codec (format 3): how a program writes its ops, in its header's last byte, so every option it was written with is
// part of the bytes the header's CRC and every chain digest cover. A format 2 or 1 program's codec is implied.
//   single   compact_single_witness: a meaning with one witness, that no finding or fuse names, is one record (its head, its
//            witness, its blade and n_eff implied); group_all writes every meaning as its group and ledger
//   frames   keep_frames (a frame's words), intern_templates (a long frame as its 64-bit template token, each template once
//            in the branch's pool), drop_frames (no frame: meaning_ids are stored and verified as they are, not re-derived)
//   rebuild  derived ops rebuilt on load: its fused hot paths, decision kernels and the lane of each single-witness meaning
//            (SYN_DERIVED holds the full ops' digest and count)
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
// A format 1 or 2 program's codec: it interns its templates; nothing else.
Codec implied_codec() { return Codec(); }
// What a caller asked for (-1: the default).
struct CodecReq {
  int single = -1, frames = -1, rebuild = -1, tables = -1;
  bool any() const { return single >= 0 || frames >= 0 || rebuild >= 0 || tables >= 0; }
};
// The codec a new program is written with: everything on, intern_templates, unless asked otherwise.
Codec effective_codec(const CodecReq& r) {
  Codec c;
  c.rebuild = r.rebuild != 0;
  c.frames = r.frames >= 0 ? r.frames : FR_INTERN;
  c.single = r.single != 0;
  c.tables = r.tables != 0;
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
  GROUP_INIT = 0x10, BASIS = 0x13,  // 0x11 and 0x12 were lossless-full's source text and record
  BLADE_ADD = 0x14, BOUND = 0x15, WITNESS_APPEND = 0x16,
  WITNESS_REF = 0x17, WITNESS_PAIR = 0x18,
  STMTS = 0x19,  // format 4: a source's statement table, its text-free record (the reasoner's knowledge without the text)
  SYN_LINK = 0x20, SYN_SUPERSEDE = 0x21, CONFLICT_TAG = 0x22, SYN_RELATED = 0x23,
  CHK_BOUND = 0x28, LANE = 0x29, SYN_MODULATE = 0x2a, FUSE_ROT = 0x2b, SCALE_EXP2 = 0x2c, IMPACT_HOP = 0x2d,
  WHATIF = 0x30, WHATIF_TAG = 0x31, SYN_FUSE = 0x32,
  RM_KERNEL = 0x38, RM_TERM = 0x39, SIN2_AMP = 0x3a,
  META = 0x40, ANSWER = 0x41,
  SYN_DERIVED = 0x42,  // rebuild (format 3): the digest and count of the segment's full ops, its derived ops rebuilt on load
};
enum : int64_t { G_SOURCE = 0, G_ENTITY = 1, G_MEANING = 2 };   // GROUP_INIT kinds
constexpr int64_t G_REGISTER = 5;       // format 4's source head: a source register (G_SOURCE, 1.x's source head, before it)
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
    {GROUP_INIT, "GROUP_INIT", "u"}, {BASIS, "BASIS", "Luus"}, {BLADE_ADD, "BLADE_ADD", "mzz"},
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
      if (is_source(head)) return op == BASIS || op == BLADE_ADD || (op == STMTS && is_register(head));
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
std::string pad(int64_t v, int w) {  // as %0*lld
  if (v < 0) { char b[32]; snprintf(b, sizeof b, "%0*lld", w, (long long)v); return b; }
  char d[20];
  int n = 0;
  do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v);
  std::string s(w > n ? (size_t)(w - n) : 0, '0');
  while (n) s += d[--n];
  return s;
}
// A meaning's semantic slot frame: (scope, predicate template, target entities) as 16 hex digits, the first 8 the scope's
// and template's. Its groups' keys start with it: a frame's groups are adjacent (its corroborations, conflicts and
// supersessions side by side), and so are the frames sharing a scope and template (they share the registers).
// A wording frame as a meaning_id hashes it: '#' and the first 16 hex digits of the frame's SHA-1 (a frame's words never are
// that: numbers in it are masked as '#'). A program holds whichever of the words and the token is shorter (keep_frames: the
// words), so it keeps no sentence's words and a short template stays readable.
bool is_frame_token(const std::string& f) {
  if (f.size() != 17 || f[0] != '#') return false;
  for (size_t i = 1; i < 17; i++) if (!((f[i] >= '0' && f[i] <= '9') || (f[i] >= 'a' && f[i] <= 'f'))) return false;
  return true;
}
std::string frame_key(const std::string& f) { return is_frame_token(f) ? f : "#" + rec::sha1_hex(f).substr(0, 16); }
std::string frame_compact(const std::string& f) { return f.size() <= 17 ? f : frame_key(f); }
std::string frame_id(const Ins& h) {
  std::string k;
  for (size_t i = 0; i < (size_t)h.n[1]; i++) k += h.s[6 + i] + "\x1f";
  return rec::sha1_hex(h.s[2] + "\x1f" + frame_key(h.s[3])).substr(0, 8) + rec::sha1_hex(k).substr(0, 8);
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
  static size_t hash(std::string_view x) { return (size_t)rec::fnv64(x.data(), x.size()); }
  void insert(uint32_t i) {
    size_t h = hash(str(i)) & (table_.size() - 1);
    while (table_[h] != kEmpty) h = (h + 1) & (table_.size() - 1);
    table_[h] = i;
  }
};
// A statement table as the writer writes it: its lex tree, when writing the tree back gives its bytes (else its bytes).
struct ParsedTable { rec::Lex lx; rec::LNode root; bool ok = false; };
void parse_table(const std::string& b, ParsedTable& q) {
  rec::LParser ps(b, q.lx);
  q.ok = ps.all(q.root);
  if (q.ok) { std::string back; rec::lwrite(q.root, q.lx, back); q.ok = back == b; }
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
  rec::Out o;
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
  bool log = false;                // format 5 (the circuits' writer): each slot it takes is logged in fresh
  std::vector<std::string> fresh;  // this segment's slots, in order, for the tables' writer
  void str(const std::string& x) {
    if (counting) { const long c = uses.find(x); uses.set(x, c < 0 ? 1u : (uint32_t)c + 1); return; }
    if (!codec.tables) { o.u(slot.at(x)); return; }
    // Interned tables: a slot is 2·k; a string the pool does not have yet enters it here (odd: 1 a derived meaning_id, 3 a
    // frame token's eight bytes, 5 a packed hex string, 2·(len+3)+1 the bytes).
    const long it = slot.find(x);
    if (it >= 0) { o.u(2 * (uint64_t)it); return; }
    slot.set(x, (uint32_t)n++);
    if (log) fresh.push_back(x);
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
  void tree(const rec::LNode& n, const rec::Lex& lx) {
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
        case 'L': case 'E': list(x, si, x.n[ni++], *p == 'E'); break;
        case 'R': {
          if (auto q = parsed.find(&x); q != parsed.end()) {
            if (q->second->ok) tree(q->second->root, q->second->lx);
            else { o.b += (char)7; o.bytes(x.b); }
            break;
          }
          rec::Lex lx;
          rec::LNode root;
          rec::LParser ps(x.b, lx);
          bool tree_ok = ps.all(root);
          if (tree_ok) { std::string back; rec::lwrite(root, lx, back); tree_ok = back == x.b; }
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
      const bool set = !slot.count(s.key(i));
      if (set) slot.set(s.key(i), (uint32_t)n);
      if (log) fresh.emplace_back(s.key(i));
      n++;
    }
  }
  // Format 5: the strings another writer's pool took this segment (its `fresh`, every slot in order, a string it already had
  // included), adopted in that order: the tables frame names the circuits' strings by their slots, as the reader appends
  // them (a string this pool already has keeps its slot, as a program read back to grow gives it).
  void adopt_fresh(const std::vector<std::string>& f) {
    for (auto& x : f) {
      if (!slot.count(x)) slot.set(x, (uint32_t)n);
      n++;
    }
  }
  // A segment's body: the strings it adds to the pool (most used first), then its ops. With interned tables, its ops alone
  // (each string enters the pool where it is first used).
  std::string body(const std::vector<Ins>& v) {
    std::string b = write_body(v);
    // The segment's scratch: none of it is read once its body is written, and a long branch would carry the largest one.
    o = rec::Out();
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
      o = rec::Out();
      rg = Regs();
      sets = 0;
      ins_all(v);
      return std::move(o.b);
    }
    counting = true;
    uses = StrPool();
    rg = Regs();
    o = rec::Out();
    ins_all(v);
    std::vector<std::pair<std::string_view, uint32_t>> own;  // the segment's new strings (views into uses)
    for (size_t i = 0; i < uses.size(); i++) if (!slot.count(uses.key(i))) own.push_back({uses.key(i), uses.value(i)});
    std::sort(own.begin(), own.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    base = n;
    added.clear();
    for (auto& kv : own) { slot.set(kv.first, (uint32_t)n++); added.emplace_back(kv.first); if (log) fresh.emplace_back(kv.first); }
    own = {};
    uses = StrPool();
    counting = false;
    o = rec::Out();
    rg = Regs();
    sets = 0;
    rec::Out h;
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
  int version = 0;                // the header's format: 4 heads a source with its register, 1 to 3 with 1.x's source head
  std::vector<std::string> pool;  // every segment's strings so far
  Regs rg;
  rec::In* in = nullptr;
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
          { why = version >= 4 ? "a 1.x source head in a format " + std::to_string(version) + " program (its sources are headed by registers)" : "a source register in a format " + std::to_string(version) + " program"; return false; }
        if (!operands(x, ks)) return false;
      }
      if (is_ref(x) && ref_index(x) < rg.idx) { why = "state references out of order"; return false; }
      rg.after(x);
      return true;
    }
  }
  // A segment's body: its strings join the pool, then its ops.
  bool body(const std::string& b, std::vector<Ins>& out) {
    rec::In i(b);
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
  rec::Out o;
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
  rec::Out o;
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
// Format 5's frames: each segment's statement tables (its registers' STMTS) in a frame of their own after it, so a reader
// loads the circuits and the registers without them. The segment's frame ('S') is format 4's with, after its sources part's
// sizes, the number of tables it has (0: no tables frame follows) and, after its chain digest, the SHA-256 of its tables
// frame (when it has one); the chain digest covers that SHA-256 after both bodies, so the circuits name the tables they go
// with. The tables frame: 'T', its body's and payload's sizes, then the payload, with its own DEFLATE dictionary (the
// earlier tables bodies' tail). Its pool is the circuits' (each segment's new strings, adopted in their slots' order) and
// its own after them: the tables name a statement id or an entity the circuits hold by its slot, and the circuits name
// nothing of the tables, so the circuits are read alone and the tables only with them. It has no CRC: the SHA-256 its
// segment carries checks it. A program read without its tables frames is its circuits: it runs, reasons, answers and
// cites; growing it, or reading a source's table, needs them.
uint64_t chain5(uint64_t prev, const std::string& body, const std::string& sbody, const std::string& tsha) {
  const uint64_t d = chain4(prev, body, sbody);
  return tsha.empty() ? d : chain(d, tsha);
}
std::string tables_frame(const std::string& tbody, const std::string& tpayload) {
  rec::Out o;
  o.b += (char)0x54;
  o.u(tbody.size());
  o.u(tpayload.size());
  o.b += tpayload;
  return o.b;
}
// A format 5 segment's frame from its parts as stored; tsha: its tables frame's SHA-256 (empty: it has no tables).
std::string segment5_of(int kind, const std::string& body, const std::string& payload, const std::string& sbody, const std::string& spayload, size_t splice,
                        size_t tables, const std::string& tsha, uint64_t digest) {
  rec::Out o;
  o.b += (char)0x53;
  o.b += (char)kind;
  o.u(body.size());
  o.u(payload.size());
  o.u(splice);
  o.u(sbody.size());
  o.u(spayload.size());
  o.u(tables);
  put64(o.b, digest);
  if (tables) o.b += tsha;
  o.b.reserve(o.b.size() + payload.size() + spayload.size() + 4);
  o.b += payload;
  o.b += spayload;
  put32(o.b, mm::crc32(o.b, o.b.size()));
  return o.b;
}
// A format 5 segment and its tables frame, from their bodies; digest: its chain digest.
std::string segment5(int kind, const std::string& body, const std::string& sbody, const std::string& tbody, size_t tables, size_t splice, uint64_t prev,
                     bool deflate, const std::string& dict, const std::string& sdict, const std::string& tdict, uint64_t& digest) {
  const std::string payload = deflate ? mm::z::deflate_dict(dict, body) : body;
  const std::string spayload = sbody.empty() ? std::string() : deflate ? mm::z::deflate_dict(sdict, sbody) : sbody;
  const std::string tframe = tables ? tables_frame(tbody, deflate ? mm::z::deflate_dict(tdict, tbody) : tbody) : std::string();
  const std::string tsha = tables ? crypto::sha256(tframe) : std::string();
  digest = chain5(prev, body, sbody, tsha);
  return segment5_of(kind, body, payload, sbody, spayload, splice, tables, tsha, digest) + tframe;
}
// Where a format 4, 5 or 6 segment's frames end, from its header alone (nothing inflated, nothing checked): its frame's end, and
// for format 5 its tables frame's end (the frame's own end when it has no tables, or when they are not here).
bool frame_ends(const std::string& w, size_t at, int version, size_t& send, size_t& tend, std::string& why) {
  const std::string n = "the frame at byte " + std::to_string(at);
  if (at + 2 > w.size() || (unsigned char)w[at] != 0x53) { why = n + ": bad segment tag"; return false; }
  rec::In in(w, at + 2);
  const uint64_t blen = in.u(), plen = in.u(), splice = in.u(), sblen = in.u(), splen = in.u(), tables = version >= 5 ? in.u() : 0;
  (void)blen; (void)splice; (void)sblen;
  if (!in.ok || plen > (uint64_t)256 << 20 || splen > (uint64_t)256 << 20) { why = n + ": truncated segment header"; return false; }
  const uint64_t end = in.i + 8 + (tables ? 32 : 0) + plen + splen + 4;
  if (end > w.size()) { why = n + ": truncated segment"; return false; }
  send = tend = (size_t)end;
  if (tables && send < w.size() && (unsigned char)w[send] == 0x54) {
    rec::In t(w, send + 1);
    const uint64_t tblen = t.u(), tplen = t.u();
    (void)tblen;
    if (!t.ok || tplen > (uint64_t)256 << 20 || t.i + tplen > w.size()) { why = "truncated synaptic program (" + n + ": its tables frame)"; return false; }
    tend = t.i + (size_t)tplen;
  }
  return true;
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
  rec::Out o;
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
  rec::Out o;
  o.u(r.block.sig.empty() ? 0 : 1);
  if (!r.block.sig.empty()) o.b += r.block.signer + r.block.sig;
  return b + o.b;
}
// What a run's signature signs.
std::string dir_signed(const DirRun& r) { return "meaning directory run\n" + crypto::sha256(dir_content(r)); }
bool dir_run_of(const std::string& body, DirRun& r) {
  rec::In in(body);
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
  if ((unsigned char)w[5] != KEYS || (unsigned char)w[4] != kDirVersion) { why = "not a store directory (profile " + std::to_string((unsigned char)w[5]) + ")"; return false; }
  for (size_t at = 12; at < w.size();) {
    const std::string n = "directory run " + std::to_string(at);
    if ((unsigned char)w[at] != 0x53 || at + 2 > w.size() || (unsigned char)w[at + 1] != SEG_KEYS) { why = n + ": bad run tag"; return false; }
    rec::In in(w, at + 2);
    const uint64_t blen = in.u(), plen = in.u(), splice = in.u(), sblen = in.u(), splen = in.u();
    if (!in.ok || splice || sblen || splen || blen > (uint64_t)256 << 20 || in.i + 8 + plen + 4 > w.size()) { why = n + ": bad run header"; return false; }
    const size_t end = in.i + 8 + (size_t)plen + 4;
    if (get32(w, end - 4) != mm::crc32(w.substr(at, end - 4 - at), end - 4 - at)) { why = n + ": checksum mismatch (CRC-32): the directory is damaged"; return false; }
    if (!each(w.substr(in.i + 8, (size_t)plen), blen, get64(w, in.i))) return false;
    at = end;
  }
  return true;
}
// Appends a run to a directory's bytes (an empty one is begun with its header). `prev` is the chain digest of its last run,
// kept for the next append (0: not known, read from the runs), so a writer that appends run after run reads none of them.
bool dir_append(std::string& w, const DirRun& r, uint64_t& prev, std::string& why) {
  if (w.empty()) { w = header(KEYS, F_DEFLATE, kDirVersion, 0); prev = 0; }
  if (!prev) {
    prev = fnv(w.substr(0, 12));
    if (!dir_frames(w, why, [&](const std::string&, uint64_t, uint64_t d) { prev = d; return true; })) { prev = 0; return false; }
  }
  const std::string body = dir_body(r);
  const uint64_t d = chain4(prev, body, std::string());
  w += segment4_of(SEG_KEYS, body, mm::z::deflate_dict(std::string(), body), std::string(), std::string(), 0, d);
  prev = d;
  return true;
}
bool dir_append(std::string& w, const DirRun& r, std::string& why) { uint64_t prev = 0; return dir_append(w, r, prev, why); }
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
// Format 5: a segment's statement tables apart from its sources part: each register's STMTS, in register order. Each
// register has one, as its last op (tables_placed checks it before a program is written: the reader puts each back there).
void split_tables(std::vector<Ins>& src, std::vector<Ins>& tabs) {
  tabs.clear();
  size_t w = 0;
  for (size_t i = 0; i < src.size(); i++) {
    if (src[i].op == STMTS) tabs.push_back(std::move(src[i]));
    else { if (w != i) src[w] = std::move(src[i]); w++; }
  }
  src.resize(w);
}
// Whether a format 5 segment's sources each hold their statement table where the reader puts it back: one per register, as
// its last op. Else why, and (at) the op's index in src.
bool tables_placed(const std::vector<Ins>& src, std::string& why, size_t& at) {
  size_t head = 0, have = 0;
  bool reg = false;
  auto close = [&](size_t i) {
    if (!reg || have == 1) return true;
    at = head;
    why = have ? "a register with " + std::to_string(have) + " statement tables (format 5 keeps one per register)" : "a register without its statement table (format 5 keeps one per register)";
    (void)i;
    return false;
  };
  for (size_t i = 0; i < src.size(); i++) {
    const Ins& x = src[i];
    if (is_head(x)) { if (!close(i)) return false; head = i; have = 0; reg = is_register(x); continue; }
    if (x.op != STMTS) continue;
    size_t j = i + 1, more = 1;  // the item's ops after it, and its tables
    for (; j < src.size() && !is_head(src[j]); j++) more += src[j].op == STMTS;
    if (more > 1) { at = head; why = "a register with " + std::to_string(have + more) + " statement tables (format 5 keeps one per register)"; return false; }
    if (j != i + 1) { at = i; why = "a statement table that is not its register's last op (format 5 puts it back there)"; return false; }
    have++;
  }
  return close(src.size());
}
// Format 5: a segment's sources, their tables put back (read: its tables frame was read; else they are not here). ntab: the
// tables its frame names, one per register.
bool attach_tables(std::vector<Ins>& src, std::vector<Ins>& tabs, std::string& why);
bool tables_back(std::vector<Ins>& src, size_t ntab, std::vector<Ins>& tabs, bool read, std::string& why) {
  size_t regs = 0;
  for (auto& x : src) {
    if (x.op == STMTS) { why = "a statement table in its sources part (format 5 keeps them in its tables frame)"; return false; }
    regs += is_register(x);
  }
  if (regs != ntab) { why = "its frame names " + std::to_string(ntab) + " statement tables for its " + std::to_string(regs) + " registers"; return false; }
  if (!read) return true;
  if (tabs.size() != ntab) { why = "its tables frame holds " + std::to_string(tabs.size()) + " statement tables, its frame names " + std::to_string(ntab); return false; }
  return attach_tables(src, tabs, why);
}
// Format 5: each register's statement table put back as its last op (tabs in register order, as split_tables took them).
bool attach_tables(std::vector<Ins>& src, std::vector<Ins>& tabs, std::string& why) {
  size_t regs = 0;
  for (auto& x : src) {
    if (x.op == STMTS) { why = "a statement table in its sources part (format 5 keeps them in its tables frame)"; return false; }
    regs += is_register(x);
  }
  for (auto& t : tabs) if (t.op != STMTS) { why = std::string("its tables frame holds ") + def_of(t.op)->name + ", not a statement table"; return false; }
  if (regs != tabs.size()) { why = "its tables frame holds " + std::to_string(tabs.size()) + " statement tables for its " + std::to_string(regs) + " registers"; return false; }
  if (tabs.empty()) return true;
  std::vector<Ins> out;
  out.reserve(src.size() + tabs.size());
  size_t j = 0;
  bool reg = false;
  for (size_t i = 0; i < src.size(); i++) {
    if (is_head(src[i])) {
      if (reg) out.push_back(std::move(tabs[j++]));
      reg = is_register(src[i]);
    }
    out.push_back(std::move(src[i]));
  }
  if (reg) out.push_back(std::move(tabs[j++]));
  src = std::move(out);
  tabs.clear();
  return true;
}
// ---------------------------------------------------------------- format 6: statement tables as typed columns
// Format 6 writes a segment's tables frame as typed columns, not as format 5's tree of pool strings. A table is walked as
// its lexemes stand (it reads back byte for byte), and each value goes to the column of its class: where it stands in a
// table, by the names of the members above it (a section's statements share one class: claims, decisions, caveats and
// removed). The frame's body is its columns, each a stream:
//   layouts   each object's member names and the kinds of their values: the index of the same layout met before, or it
//   lengths   each array's length; kinds: each of its items' kind
//   classes   one stream per class: a value met before in its class by its index; an integer as its difference from the
//             class's last one; else a string the circuits hold by its slot, a hash (16 or 12 hex digits, bare or after
//             '#') as its bytes in the hashes stream, or its bytes
//   witnesses each statement as one of the witnesses its segment gives its source, by its place among them in span order:
//             its id, its span (provenance line, offset and length) and its confidence are its witness's, so the hits
//             stream says only that they are (a value that is not is written in its class); its provenance's source_ref
//             is its table's source
//   entities  a statement's entity_ids as the places of their entities in its table (whose entities are read first)
// The layouts, classes and values run on through the program, so each is written once: a grower keeps them (TabCols), as
// the reader does. A table the lexeme parser does not read back exactly goes as its bytes.
uint64_t zz64(int64_t v) { return ((uint64_t)v << 1) ^ (uint64_t)(v >> 63); }
int64_t unzz64(uint64_t v) { return (int64_t)(v >> 1) ^ -(int64_t)(v & 1); }
struct TabCols {
  struct Class { StrPool vals; int64_t prev = 0; uint32_t elem = 0; bool has_elem = false, ents = false; };
  struct Layout { uint32_t cls = 0; std::vector<std::string> keys; std::string kinds; std::vector<uint32_t> kid; };
  std::vector<Class> cls = std::vector<Class>(1);  // 0: a table
  StrPool cls_ix;                                  // "<parent>\x1f<key>" -> class
  std::vector<Layout> lays;
  StrPool lay_ix;  // a layout's text -> its index
  static bool statements(const std::string& k) { return k == "claims" || k == "decisions" || k == "caveats" || k == "removed"; }
  uint32_t class_of(uint32_t parent, const std::string& key) {
    const std::string k = std::to_string(parent) + '\x1f' + key;
    const long at = cls_ix.find(k);
    if (at >= 0) return (uint32_t)at;
    const uint32_t c = (uint32_t)cls.size();
    cls.emplace_back();
    cls.back().ents = key == "entity_ids";
    cls_ix.set(k, c);
    return c;
  }
  uint32_t elem_of(uint32_t c) {
    if (!cls[c].has_elem) { const uint32_t e = class_of(c, "[]"); cls[c].elem = e; cls[c].has_elem = true; }
    return cls[c].elem;
  }
  static std::string layout_text(uint32_t c, const std::vector<std::string>& keys, const std::string& kinds) {
    std::string t = std::to_string(c);
    for (size_t i = 0; i < keys.size(); i++) { t += '\x1e'; t += keys[i]; t += '\x1f'; t += kinds[i]; }
    return t;
  }
  size_t add_layout(uint32_t c, std::vector<std::string> keys, std::string kinds, const std::string& text) {
    Layout l;
    l.cls = c;
    for (auto& k : keys) l.kid.push_back(class_of(c, c == 0 && statements(k) ? std::string("\x01statements") : k));
    l.keys = std::move(keys);
    l.kinds = std::move(kinds);
    lays.push_back(std::move(l));
    lay_ix.set(text, (uint32_t)lays.size() - 1);
    return lays.size() - 1;
  }
  size_t bytes() const {
    size_t n = cls_ix.bytes() + lay_ix.bytes();
    for (auto& c : cls) n += c.vals.bytes() + sizeof c;
    for (auto& l : lays) { n += sizeof l + l.kinds.capacity() + l.kid.capacity() * 4; for (auto& k : l.keys) n += k.capacity() + sizeof k; }
    return n;
  }
};
// Format 7: a statement whose text is its term's canonical sentence (the sentence the rule builder and .syn word it, read
// off its own table: its entity's name, its quantity's words, its scope) keeps its term in its table entry ("term"), and the
// tables frame leaves out the claim's wording token and the features that sentence gives back. The term is a code: "rel" (its
// one relation: subject, verb or denial, object) or "<kind>|<quantity>|<metric as worded>", kind one of value, max, min, below,
// above, decide, budget or floor. A code is kept only when its sentence is the text.
namespace t7 {
// What a table's canonical sentences read besides the statement: its entities' names by id, its relations by statement id.
struct Ctx {
  std::unordered_map<std::string, std::string> names;
  std::unordered_map<std::string, std::vector<const J*>> rels;
};
Ctx ctx_of(const J& table) {
  Ctx cx;
  for (auto& e : table.at("entities").a) if (e.t == 'o') cx.names[e.at("id").s] = e.at("name").s;
  for (auto& x : table.at("relationships").a) if (x.t == 'o') cx.rels[x.at("id").s].push_back(&x);
  return cx;
}
// Its entity as its text names it: its first entity's name (schema 2) or its first tag (schema 1).
std::string entity_of(const J& c, const Ctx& cx) {
  const J& ids = c.at("entity_ids");
  if (!ids.a.empty()) { auto it = cx.names.find(ids.a[0].s); return it != cx.names.end() ? it->second : ids.a[0].s; }
  return c.at("tags").a.empty() ? std::string() : c.at("tags").a[0].s;
}
// Its scope as the canonical sentence words it; false: a dimension the sentence has no words for.
bool scope_of(const J& c, std::string& sc) {
  const J& s = c.at("scope");
  for (const char* k : {"time_window", "population", "condition", "regime", "bottleneck"}) if (!s.at(k).s.empty()) return false;
  sc = scope_words(s.at("region").s, s.at("environment").s, s.at("phase").s, s.at("client").s);
  return true;
}
const char* verb_of(const std::string& kind) {
  return kind == "value" ? " is " : kind == "max" ? " must not exceed " : kind == "min" ? " must be at least " : kind == "below" ? " must stay below "
       : kind == "above" ? " must stay above " : nullptr;
}
std::string headroom_of(const J& c) {
  const J& m = c.at("budget").at("margin_pct");
  return m.t == 'd' && m.d >= 0 ? " with " + num(m.d) + "% headroom" : std::string();
}
// The sentence a code gives a statement entry; "" when it gives none.
std::string sentence(const std::string& code, const J& c, const Ctx& cx) {
  std::string sc;
  if (!scope_of(c, sc)) return "";
  if (code == "rel") {
    auto it = cx.rels.find(c.at("id").s);
    if (it == cx.rels.end() || it->second.size() != 1) return "";
    const J& r = *it->second[0];
    const SynRel* v = syn_rel(predicate_of(r.at("predicate").s));
    if (!v) return "";
    return r.at("subject").s + " " + (r.at("polarity").s == "negative" ? v->denied : v->verb) + " " + r.at("object").s + sc + ".";
  }
  const size_t a = code.find('|'), b = a == std::string::npos ? a : code.find('|', a + 1);
  if (b == std::string::npos) return "";
  const std::string kind = code.substr(0, a), qi = code.substr(a + 1, b - a - 1), m = code.substr(b + 1);
  if (qi.empty() || qi.size() > 4 || qi.find_first_not_of("0123456789") != std::string::npos || (qi.size() > 1 && qi[0] == '0')) return "";
  const J& qs = c.at("quantities");
  const size_t i = (size_t)atoi(qi.c_str());
  const std::string E = entity_of(c, cx);
  if (i >= qs.a.size() || E.empty()) return "";
  const std::string Q = qs.a[i].at("text").s;
  if (const char* verb = verb_of(kind)) {
    if (!m.empty()) return metric_subject(m) + " of " + E + verb + Q + sc + ".";
    return kind == "value" ? std::string() : E + verb + Q + sc + ".";
  }
  if (m.empty()) return "";
  if (kind == "decide") return "We decided to set the " + m + " of " + E + " to " + Q + sc + ".";
  if (kind == "budget") return "The " + m + " budget for " + E + " is " + Q + headroom_of(c) + sc + ".";
  if (kind == "floor") return "The minimum " + m + " for " + E + " is " + Q + sc + ".";
  return "";
}
// The code whose sentence is the statement's text; "".
std::string code_for(const std::string& x, const J& c, const Ctx& cx) {
  std::string sc;
  if (x.empty() || !scope_of(c, sc)) return "";
  auto ok = [&](const std::string& code) { return sentence(code, c, cx) == x; };
  auto ends = [&](const std::string& tail) { return x.size() > tail.size() && x.compare(x.size() - tail.size(), tail.size(), tail) == 0; };
  if (!ends(sc + ".")) return "";
  if (cx.rels.count(c.at("id").s) && ok("rel")) return "rel";
  const std::string E = entity_of(c, cx);
  const J& qs = c.at("quantities");
  if (E.empty()) return "";
  for (size_t i = 0; i < qs.a.size() && i < 10000; i++) {
    const std::string Q = qs.a[i].at("text").s, I = std::to_string(i);
    if (Q.empty() || !ends(Q + sc + ".")) continue;
    for (const char* kind : {"value", "max", "min", "below", "above"}) {
      const std::string tail = std::string(" of ") + E + verb_of(kind) + Q + sc + ".";
      if (ends(tail)) {  // "Latency" -> latency, "The p99 TTFT" -> p99 TTFT
        const std::string subj = x.substr(0, x.size() - tail.size());
        std::vector<std::string> cands;
        if (subj.rfind("The ", 0) == 0) cands.push_back(subj.substr(4));
        if (!subj.empty()) { std::string m = subj; m[0] = (char)tolower((unsigned char)m[0]); cands.push_back(m); }
        for (auto& m : cands) if (!m.empty() && m.find('|') == std::string::npos && ok(kind + ("|" + I + "|") + m)) return kind + ("|" + I + "|") + m;
      }
      if (std::string(kind) != "value" && ok(kind + ("|" + I + "|"))) return kind + ("|" + I + "|");
    }
    auto between = [&](const char* kind, const std::string& pre, const std::string& post) {
      if (x.rfind(pre, 0) != 0 || !ends(post) || x.size() <= pre.size() + post.size()) return std::string();
      const std::string code = kind + ("|" + I + "|") + x.substr(pre.size(), x.size() - pre.size() - post.size());
      return ok(code) ? code : std::string();
    };
    for (const std::string& code : {between("decide", "We decided to set the ", " of " + E + " to " + Q + sc + "."),
                                    between("budget", "The ", " budget for " + E + " is " + Q + headroom_of(c) + sc + "."),
                                    between("floor", "The minimum ", " for " + E + " is " + Q + sc + ".")})
      if (!code.empty()) return code;
  }
  return "";
}
bool statements(const std::string& k) { return k == "claims" || k == "decisions" || k == "caveats" || k == "removed"; }
// Whether a statement names entities (what its features' about-words depend on).
bool named(const J& c) { return !c.at("entity_ids").a.empty() || !c.at("tags").a.empty(); }
J str(const std::string& v) { J j; j.t = 's'; j.s = v; return j; }
// A table as the frame carries it: each entry whose term gives back its wording token and features (12 hex digits wide)
// without them, its claim "". The table itself when nothing folds, or when unfolding would not give it back byte for byte.
std::string unfold(const std::string& t);
std::string fold(const std::string& t) {
  if (t.find("\"term\":") == std::string::npos) return t;
  Parser p(t);
  J r = p.all();
  if (!p.ok || r.t != 'o') return t;
  const Ctx cx = ctx_of(r);
  size_t n = 0;
  for (auto& sec : r.o) {
    if (!statements(sec.first)) continue;
    for (auto& c : sec.second.a) {
      if (c.t != 'o' || c.o.size() < 2 || c.o.back().first != "term" || c.o[c.o.size() - 2].first != "features") continue;
      J* claim = nullptr;
      for (auto& kv : c.o) if (kv.first == "claim") claim = &kv.second;
      if (!claim || claim->t != 's' || c.o.back().second.t != 's') continue;
      const std::string x = sentence(c.o.back().second.s, c, cx);
      if (x.empty() || claim->s != wording_token(x, 12) || jstr(c.o[c.o.size() - 2].second) != jstr(statement_features(x, scope_of_json(c.at("scope")), named(c), 12))) continue;
      claim->s.clear();
      c.o.erase(c.o.end() - 2);
      n++;
    }
  }
  if (!n) return t;
  std::string f = jstr(r);
  return unfold(f) == t ? f : t;
}
// A table as it was before the frame folded it.
std::string unfold(const std::string& t) {
  if (t.find("\"claim\":\"\"") == std::string::npos) return t;
  Parser p(t);
  J r = p.all();
  if (!p.ok || r.t != 'o') return t;
  const Ctx cx = ctx_of(r);
  size_t n = 0;
  for (auto& sec : r.o) {
    if (!statements(sec.first)) continue;
    for (auto& c : sec.second.a) {
      if (c.t != 'o' || c.o.empty() || c.o.back().first != "term" || c.o.back().second.t != 's' || c.at("features").t != 'n') continue;
      J* claim = nullptr;
      for (auto& kv : c.o) if (kv.first == "claim") claim = &kv.second;
      if (!claim || claim->t != 's' || !claim->s.empty()) continue;
      const std::string x = sentence(c.o.back().second.s, c, cx);
      if (x.empty()) continue;
      claim->s = wording_token(x, 12);
      c.o.insert(c.o.end() - 1, {"features", statement_features(x, scope_of_json(c.at("scope")), named(c), 12)});
      n++;
    }
  }
  return n ? jstr(r) : t;
}
}  // namespace t7
// ---------------------------------------------------------------- typed records from a table's tree
// A statement table read off its tree straight into the typed record the knowledge reads (KRec, src/reason.cpp), each member as
// a JSON reader would give it, without writing the table as JSON. A table with an entry format 7 folded (its term in place of
// its wording token and features) is unfolded as JSON first, then read: such entries are few.
namespace kt {
const rec::LNode* m(const rec::LNode* n, const rec::Lex& lx, const char* k) { return rec::member(n, lx, k); }
std::string str(const rec::LNode* n, const rec::Lex& lx) {
  if (!n || n->t != 's') return std::string();
  const std::string& raw = lx.v[n->lex];
  if (raw.find('\\') == std::string::npos) return raw;
  const std::string quoted = "\"" + raw + "\"";
  Parser p(quoted);
  return p.str();
}
double num(const rec::LNode* n, const rec::Lex& lx) {
  if (!n) return 0;
  if (n->t == 'd') return strtod(lx.v[n->lex].c_str(), nullptr);
  return n->t == 'T' ? 1 : 0;
}
bool truth(const rec::LNode* n) { return n && n->t == 'T'; }
bool isstr(const rec::LNode* n) { return n && n->t == 's'; }
template <class F> void each(const rec::LNode* n, F f) { if (n && n->t == 'a') for (auto& x : n->kids) f(x); }
void strs(const rec::LNode* n, const rec::Lex& lx, std::vector<std::string>& out) { each(n, [&](const rec::LNode& x) { out.push_back(str(&x, lx)); }); }
KProv prov(const rec::LNode* p, const rec::Lex& lx) {
  KProv r;
  r.has_ref = isstr(m(p, lx, "source_ref"));
  r.source_ref = str(m(p, lx, "source_ref"), lx);
  r.line = num(m(p, lx, "line"), lx); r.offset = num(m(p, lx, "offset"), lx); r.length = num(m(p, lx, "length"), lx);
  return r;
}
KStmt stmt(const rec::LNode& cn, const rec::Lex& lx) {
  const rec::LNode* c = &cn;
  auto S = [&](const rec::LNode* n, const char* k) { return str(m(n, lx, k), lx); };
  auto obj = [&](const rec::LNode* n) { return n && n->t == 'o'; };
  KStmt k;
  k.id = S(c, "id"); k.claim = S(c, "claim"); k.confidence = num(m(c, lx, "confidence"), lx); k.status = S(c, "status");
  if (const rec::LNode* x = m(c, lx, "features"); obj(x)) {
    auto fp = std::make_shared<Feat>();
    fp->sk.key = S(x, "sk"); fp->sk.nums = S(x, "nums"); fp->sk.neg = truth(m(x, lx, "neg"));
    fp->quant = truth(m(x, lx, "quant")); fp->upd = truth(m(x, lx, "upd"));
    each(m(x, lx, "touch"), [&](const rec::LNode& t) { if (t.t == 's') fp->touch.push_back(str(&t, lx)); });
    fp->gate = S(x, "gate");
    each(m(x, lx, "about"), [&](const rec::LNode& w) {
      if (w.t == 's') { const std::string v = str(&w, lx); fp->about.push_back({v, v}); }
      else if (w.t == 'a' && w.kids.size() == 2) fp->about.push_back({str(&w.kids[0], lx), str(&w.kids[1], lx)});
    });
    k.feat = fp;
  }
  k.valid_from = S(c, "valid_from");
  k.prov = prov(m(c, lx, "provenance"), lx);
  k.modality = S(c, "modality");
  const rec::LNode* sc = m(c, lx, "scope");
  k.scope = {S(sc, "time_window"), S(sc, "region"), S(sc, "environment"), S(sc, "population"), S(sc, "condition"), S(sc, "client"),
             S(sc, "phase"), S(sc, "regime"), S(sc, "bottleneck")};
  if (const rec::LNode* b = m(c, lx, "budget"); obj(b)) {
    const rec::LNode* mp = m(b, lx, "margin_pct");
    k.budget = kbudget(S(b, "kind"), S(b, "metric"), S(b, "stat"), S(b, "quantity"), mp && mp->t == 'd', num(mp, lx));
  }
  if (const rec::LNode* t = m(c, lx, "tradeoff"); obj(t)) {
    auto tp = std::make_shared<Tradeoff>();
    strs(m(t, lx, "optimizations"), lx, tp->opts);
    strs(m(t, lx, "affects"), lx, tp->affects);
    tp->fidelity = S(t, "fidelity_impact"); tp->basis = S(t, "fidelity_basis"); tp->interaction = S(t, "interaction");
    k.tradeoff = tp;
  }
  if (const rec::LNode* x = m(c, lx, "evidence"); obj(x)) k.evidence = std::make_shared<Evidence>(Evidence{S(x, "kind"), S(x, "name"), S(x, "claim")});
  k.polarity = S(c, "polarity"); k.negation = S(c, "negation");
  each(m(c, lx, "quantities"), [&](const rec::LNode& xn) {
    const rec::LNode* x = &xn;
    Qty qy;
    qy.text = S(x, "text"); qy.unit = S(x, "unit"); qy.base_unit = S(x, "base_unit"); qy.about = S(x, "about"); qy.stat = S(x, "stat");
    const std::string cmp = S(x, "comparator");
    if (!cmp.empty()) qy.cmp = cmp;
    qy.value = num(m(x, lx, "value"), lx); qy.base = num(m(x, lx, "base_value"), lx);
    qy.approx = truth(m(x, lx, "approx")); qy.delta = truth(m(x, lx, "delta"));
    k.qty.push_back(qy);
  });
  each(m(c, lx, "actors"), [&](const rec::LNode& x) { k.actors.push_back({S(&x, "id"), S(&x, "name"), S(&x, "role")}); });
  strs(m(c, lx, "standards"), lx, k.standards);
  const rec::LNode* ids = m(c, lx, "entity_ids");
  strs(ids && ids->t == 'a' && !ids->kids.empty() ? ids : m(c, lx, "tags"), lx, k.names);
  k.has_supersedes = isstr(m(c, lx, "supersedes"));
  k.supersedes = S(c, "supersedes");
  return k;
}
// Whether a table holds an entry format 7 folded: a statement whose last member is its term, with no features and its claim "".
bool folded(const rec::LNode& root, const rec::Lex& lx) {
  for (const char* sec : {"removed", "claims", "decisions", "caveats"}) {
    bool any = false;
    each(m(&root, lx, sec), [&](const rec::LNode& c) {
      if (any || c.t != 'o' || c.keys.empty() || lx.v[c.keys.back()] != "term" || c.kids.back().t != 's') return;
      if (const rec::LNode* f = m(&c, lx, "features"); f && f->t != 'n') return;
      const rec::LNode* claim = m(&c, lx, "claim");
      any = claim && claim->t == 's' && lx.v[claim->lex].empty();
    });
    if (any) return true;
  }
  return false;
}
}  // namespace kt
// A statement table's tree as a typed record (fold: format 7, whose entries may be folded).
KRec krec_of(const rec::LNode& root, const rec::Lex& lx, bool fold) {
  using namespace kt;
  if (fold && folded(root, lx)) {
    std::string t;
    rec::lwrite(root, lx, t);
    const std::string u = t7::unfold(t);  // (the parser holds a reference: the text must outlive it)
    Parser p(u);
    return ::krec_of(p.all());
  }
  KRec k;
  const rec::LNode* r = &root;
  const rec::LNode* src = m(r, lx, "source");
  k.ref = str(m(src, lx, "ref"), lx); k.applies = str(m(src, lx, "applies"), lx);
  const rec::LNode* cx = m(src, lx, "context");
  k.ctx_name = str(m(cx, lx, "name"), lx); k.ctx_kind = str(m(cx, lx, "kind"), lx);
  k.workspace = str(m(src, lx, "workspace"), lx);
  each(m(r, lx, "entities"), [&](const rec::LNode& e) {
    KEnt x;
    x.obj = e.t == 'o';
    if (x.obj) {
      x.id = str(m(&e, lx, "id"), lx); x.name = str(m(&e, lx, "name"), lx); x.type = str(m(&e, lx, "type"), lx);
      strs(m(&e, lx, "aliases"), lx, x.aliases);
      strs(m(&e, lx, "versions"), lx, x.versions);
    }
    k.entities.push_back(std::move(x));
  });
  static const char* const secs[4] = {"removed", "claims", "decisions", "caveats"};
  for (int i = 0; i < 4; i++) each(m(r, lx, secs[i]), [&](const rec::LNode& c) { k.sec[i].push_back(stmt(c, lx)); });
  each(m(r, lx, "relationships"), [&](const rec::LNode& xn) {
    const rec::LNode* x = &xn;
    KRel e;
    e.id = str(m(x, lx, "id"), lx); e.subject = str(m(x, lx, "subject"), lx); e.predicate = str(m(x, lx, "predicate"), lx); e.object = str(m(x, lx, "object"), lx);
    e.prov = prov(m(x, lx, "provenance"), lx);
    const rec::LNode* w = m(x, lx, "weight");
    e.has_weight = w && w->t == 'd'; e.weight = num(w, lx);
    e.direction = str(m(x, lx, "direction"), lx); e.modality = str(m(x, lx, "modality"), lx); e.polarity = str(m(x, lx, "polarity"), lx);
    e.negation = str(m(x, lx, "negation"), lx);
    strs(m(x, lx, "match"), lx, e.match);
    k.rels.push_back(std::move(e));
  });
  return k;
}
// While set (by the knowledge's load), each format 6 table decoded is read into a typed record here, and its STMTS op holds
// "\x01" and the record's index in place of the table's JSON (kTyped). Nothing else reads a state decoded while it is set.
thread_local std::vector<KRec>* g_typed_tables = nullptr;
constexpr char kTyped = '\x01';
namespace t6 {
enum : uint32_t { LAYOUT, LEN, KIND, WIT, HIT, TABLE, HASH, ENT, CLASS0 };
// A canonical integer lexeme (an optional '-', at most 17 digits, no leading zero): written as a difference.
bool int_lexeme(const std::string& s, int64_t& v) {
  const size_t a = !s.empty() && s[0] == '-';
  const size_t n = s.size() - a;
  if (n == 0 || n > 17 || (s[a] == '0' && (n > 1 || a))) return false;
  for (size_t i = a; i < s.size(); i++) if (s[i] < '0' || s[i] > '9') return false;
  v = atoll(s.c_str());
  return true;
}
// A hash: 16 or 12 lowercase hex digits, bare or after '#'. Its code (2: 16 bare, 3: 16 after '#', 4 and 5: 12), or 0.
int hash_code(const std::string& s) {
  const size_t a = !s.empty() && s[0] == '#', n = s.size() - a;
  if (n != 16 && n != 12) return 0;
  for (size_t i = a; i < s.size(); i++) if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
  return 2 + (int)a + (n == 12 ? 2 : 0);
}
// Members in the order they are walked: the table's source and entities first (its statements name them).
std::vector<size_t> walk_order(const std::vector<std::string>& keys, bool top) {
  std::vector<size_t> o(keys.size());
  for (size_t i = 0; i < o.size(); i++) o[i] = i;
  if (top)
    std::stable_sort(o.begin(), o.end(), [&](size_t a, size_t b) {
      auto r = [](const std::string& k) { return k == "source" ? 0 : k == "entities" ? 1 : 2; };
      return r(keys[a]) < r(keys[b]);
    });
  return o;
}
bool section(const std::string& k) { return TabCols::statements(k) || k == "relationships"; }
// A table's source (its source's ref), the source_ref its statements' provenance is predicted to name.
bool source_ref(const rec::LNode& root, const rec::Lex& lx, std::string& out) {
  const rec::LNode* r = rec::member(rec::member(&root, lx, "source"), lx, "ref");
  if (!r || r->t != 's') return false;
  out = lx.v[r->lex];
  return true;
}
void local_entities(const rec::LNode& root, const rec::Lex& lx, StrPool& ix, std::vector<std::string>& v) {
  const rec::LNode* e = rec::member(&root, lx, "entities");
  if (!e || e->t != 'a') return;
  for (auto& x : e->kids) {
    const rec::LNode* id = rec::member(&x, lx, "id");
    if (id && id->t == 's' && !ix.count(lx.v[id->lex])) { ix.set(lx.v[id->lex], (uint32_t)v.size()); v.push_back(lx.v[id->lex]); }
  }
}
// A witness op whole (its fields all there).
bool wit_ok(const Ins& x) { return x.op == WITNESS_APPEND && !x.n.empty() && x.s.size() >= 2 && x.n.size() >= (x.n[0] == W_REF ? 10u : 9u); }
std::vector<Wit> witnesses(const std::vector<Ins>& ops) {
  std::vector<Wit> w;
  for (auto& x : ops) if (wit_ok(x)) w.push_back(wit_of(x));
  return w;
}
// The witnesses a segment gives each source ((ordinal, index): its register), in span order.
using Group = std::vector<const Wit*>;
std::map<std::pair<int64_t, int64_t>, Group> groups(const std::vector<Wit>& wits) {
  std::map<std::pair<int64_t, int64_t>, Group> g;
  for (auto& w : wits) g[{w.ordinal, w.index}].push_back(&w);
  for (auto& kv : g)
    std::sort(kv.second.begin(), kv.second.end(), [](const Wit* a, const Wit* b) {
      return std::tie(a->off, a->len, a->line, a->id, a->strength, a->flags, a->hash, a->until) < std::tie(b->off, b->len, b->line, b->id, b->strength, b->flags, b->hash, b->until);
    });
  return g;
}
// What a statement's member is predicted to be: role 1, the statement; 2, its provenance.
const std::string* predicted(const std::string& key, char t, int role, const Wit* w, const std::string* src, std::string& tmp) {
  if (role == 1 && w) {
    if (key == "id" && t == 's') return &w->id;
    if ((key == "confidence" || key == "weight") && t == 'd') return &w->strength;
  }
  if (role == 2) {
    if (key == "source_ref" && t == 's') return src;
    if (!w || t != 'd') return nullptr;
    if (key == "line") tmp = std::to_string(w->line);
    else if (key == "offset") tmp = std::to_string(w->off);
    else if (key == "length") tmp = std::to_string(w->len);
    else return nullptr;
    return &tmp;
  }
  return nullptr;
}
struct Writer6 {
  TabCols& tc;
  const StrPool& pool;  // the circuits' strings, by slot
  std::vector<rec::Out> st;
  const rec::Lex* lx = nullptr;
  StrPool ents;
  std::vector<std::string> ent_ids;
  std::string src;
  bool has_src = false;
  const Group* mine = nullptr;
  std::unordered_map<std::string, std::vector<size_t>> by_id;
  std::vector<bool> used;
  int64_t prev_rank = -1;
  Writer6(TabCols& t, const StrPool& p) : tc(t), pool(p) {}
  rec::Out& s(uint32_t i) { if (st.size() <= i) st.resize(i + 1); return st[i]; }
  void put(uint32_t c, char t, const std::string& v) {
    rec::Out& o = s(CLASS0 + c);
    if (t == 'd') {
      int64_t x;
      if (int_lexeme(v, x)) { o.u(zz64(x - tc.cls[c].prev) << 1); tc.cls[c].prev = x; return; }
      const long i = tc.cls[c].vals.find(v);
      if (i >= 0) { o.u(((uint64_t)i + 1) << 1 | 1); return; }
      o.u(1);
      o.bytes(v);
    } else {
      const long i = tc.cls[c].vals.find(v);
      if (i >= 0) { o.u(6 + (uint64_t)i); return; }
      const long sl = pool.find(v);
      const int h = sl < 0 ? hash_code(v) : 0;
      if (sl >= 0) { o.u(1); o.u((uint64_t)sl); }
      else if (h) { o.u((uint64_t)h); s(HASH).b += mm::unhex(v.substr(h & 1)); }
      else { o.u(0); o.bytes(v); }
    }
    tc.cls[c].vals.set(v, (uint32_t)tc.cls[c].vals.size());
  }
  void value(const rec::LNode& n, uint32_t c) {
    if (n.t == 'd' || n.t == 's') put(c, n.t, lx->v[n.lex]);
    else if (n.t == 'o') object(n, c, 0, nullptr);
    else if (n.t == 'a') array(n, c, false);
  }
  // Which witness a statement is: the first unused one with its id and span, else with its id; its place written.
  const Wit* witness(const rec::LNode& x) {
    if (!mine) return nullptr;
    const rec::LNode* id = rec::member(&x, *lx, "id");
    long r = -1;
    if (id && id->t == 's') {
      auto it = by_id.find(lx->v[id->lex]);
      if (it != by_id.end()) {
        const rec::LNode* p = rec::member(&x, *lx, "provenance");
        int64_t line = -1, off = -1, len = -1;
        const rec::LNode *a = rec::member(p, *lx, "line"), *b = rec::member(p, *lx, "offset"), *c = rec::member(p, *lx, "length");
        const bool span = a && b && c && a->t == 'd' && b->t == 'd' && c->t == 'd' && int_lexeme(lx->v[a->lex], line) && int_lexeme(lx->v[b->lex], off) && int_lexeme(lx->v[c->lex], len);
        for (size_t j : it->second)
          if (!used[j] && span && (*mine)[j]->line == line && (*mine)[j]->off == off && (*mine)[j]->len == len) { r = (long)j; break; }
        if (r < 0) for (size_t j : it->second) if (!used[j]) { r = (long)j; break; }
      }
    }
    if (r < 0) { s(WIT).u(0); return nullptr; }
    used[(size_t)r] = true;
    s(WIT).u(1 + zz64(r - (prev_rank + 1)));
    prev_rank = r;
    return (*mine)[(size_t)r];
  }
  void array(const rec::LNode& n, uint32_t c, bool sec) {
    s(LEN).u(n.kids.size());
    const uint32_t e = tc.elem_of(c);
    const bool local = tc.cls[c].ents;
    for (auto& k : n.kids) {
      s(KIND).b += k.t;
      if (sec && k.t == 'o') { const Wit* w = witness(k); object(k, e, 1, w); continue; }
      if (local && k.t == 's') {
        const long i = ents.find(lx->v[k.lex]);
        s(ENT).u(i < 0 ? 0 : (uint64_t)i + 1);
        if (i >= 0) continue;
      }
      value(k, e);
    }
  }
  void object(const rec::LNode& n, uint32_t c, int role, const Wit* w) {
    std::vector<std::string> keys;
    std::string kinds;
    for (size_t i = 0; i < n.keys.size(); i++) { keys.push_back(lx->v[n.keys[i]]); kinds += n.kids[i].t; }
    const std::string text = TabCols::layout_text(c, keys, kinds);
    const long at = tc.lay_ix.find(text);
    size_t L = 0;
    if (at >= 0) { L = (size_t)at; s(LAYOUT).u((uint64_t)L + 1); }
    else {
      rec::Out& o = s(LAYOUT);
      o.u(0);
      o.u(keys.size());
      for (size_t i = 0; i < keys.size(); i++) { o.bytes(keys[i]); o.b += kinds[i]; }
      L = tc.add_layout(c, keys, kinds, text);
    }
    const bool top = c == 0;
    std::string tmp;
    for (size_t i : walk_order(keys, top)) {
      const rec::LNode& v = n.kids[i];
      const uint32_t kc = tc.lays[L].kid[i];
      if (v.t == 'd' || v.t == 's') {
        const std::string& lexeme = lx->v[v.lex];
        if (const std::string* p = predicted(keys[i], v.t, role, w, has_src ? &src : nullptr, tmp)) {
          s(HIT).b += (char)(*p == lexeme);
          if (*p == lexeme) continue;
        }
        put(kc, v.t, lexeme);
      } else if (v.t == 'o') object(v, kc, role == 1 && keys[i] == "provenance" ? 2 : 0, role == 1 ? w : nullptr);
      else if (v.t == 'a') array(v, kc, top && section(keys[i]));
      if (top && keys[i] == "source") has_src = source_ref(n, *lx, src);
      if (top && keys[i] == "entities") local_entities(n, *lx, ents, ent_ids);
    }
  }
};
// A segment's tables frame body (format 6): tabs, its registers' STMTS in order; wits, the witnesses of its ops; pool, the
// circuits' strings by slot. tc runs on.
// fold (format 7): each table as t7::fold carries it.
std::string body(const std::vector<Ins>& tabs, const std::vector<Wit>& wits, TabCols& tc, const StrPool& pool, bool fold = false) {
  Writer6 W(tc, pool);
  const auto g = groups(wits);
  for (auto& tab : tabs) {
    const std::string folded = fold ? t7::fold(tab.b) : std::string();
    const std::string& tb = fold ? folded : tab.b;
    rec::Lex lx;
    rec::LNode root;
    rec::LParser ps(tb, lx);
    bool ok = ps.all(root);
    if (ok) { std::string back; rec::lwrite(root, lx, back); ok = back == tb && root.t == 'o'; }
    if (!ok) { W.s(TABLE).u(0); W.s(TABLE).bytes(tb); continue; }
    W.lx = &lx;
    W.has_src = false;
    W.ents = StrPool();
    W.ent_ids.clear();
    W.mine = nullptr;
    W.by_id.clear();
    W.prev_rank = -1;
    // Its source's witnesses: the (ordinal, index) most of its statements' ids are witnessed under.
    std::unordered_set<std::string> ids;
    for (size_t i = 0; i < root.keys.size(); i++)
      if (section(lx.v[root.keys[i]]) && root.kids[i].t == 'a')
        for (auto& x : root.kids[i].kids) if (const rec::LNode* id = rec::member(&x, lx, "id")) if (id->t == 's') ids.insert(lx.v[id->lex]);
    const std::pair<int64_t, int64_t>* best = nullptr;
    size_t votes = 0;
    for (auto& kv : g) {
      size_t v = 0;
      for (const Wit* w : kv.second) v += ids.count(w->id);
      if (v > votes) { votes = v; best = &kv.first; }
    }
    if (best) {
      W.s(TABLE).u(2);
      W.s(TABLE).u((uint64_t)best->first);
      W.s(TABLE).u((uint64_t)best->second);
      W.mine = &g.at(*best);
      W.used.assign(W.mine->size(), false);
      for (size_t j = 0; j < W.mine->size(); j++) W.by_id[(*W.mine)[j]->id].push_back(j);
    } else W.s(TABLE).u(1);
    W.object(root, 0, 0, nullptr);
  }
  rec::Out o;
  size_t n = 0;
  for (auto& x : W.st) n += !x.b.empty();
  o.u(n);
  for (size_t i = 0; i < W.st.size(); i++) if (!W.st[i].b.empty()) { o.u(i); o.u(W.st[i].b.size()); }
  for (auto& x : W.st) o.b += x.b;
  return o.b;
}
// What a reader met: the sections' entries (statements and relations), those that are a witness, and their members
// predicted from it (hits: as predicted; misses: written).
struct Stats { size_t entries = 0, witnessed = 0, hits = 0, misses = 0; };
struct Reader6 {
  TabCols& tc;
  Stats st;
  const std::vector<std::string>& pool;
  std::vector<std::unique_ptr<std::string>> bytes;  // each column's (held still: its reader names them)
  std::vector<std::unique_ptr<rec::In>> in;
  std::string why;
  rec::Lex* lx = nullptr;
  StrPool ents;
  std::vector<std::string> ent_ids;
  std::string src;
  bool has_src = false;
  const Group* mine = nullptr;
  int64_t prev_rank = -1;
  int depth = 0;
  Reader6(TabCols& t, const std::vector<std::string>& p) : tc(t), pool(p) {}
  rec::In& s(uint32_t i) {
    if (bytes.size() <= i) bytes.resize(i + 1);
    if (!bytes[i]) bytes[i].reset(new std::string());
    if (in.size() <= i) in.resize(i + 1);
    if (!in[i]) in[i].reset(new rec::In(*bytes[i]));
    return *in[i];
  }
  bool fail(const std::string& w) { if (why.empty()) why = w; return false; }
  uint64_t u(uint32_t i, const char* what) {
    rec::In& x = s(i);
    const uint64_t v = x.u();
    if (!x.ok) fail(std::string("its ") + what + " run out");
    return v;
  }
  bool get(uint32_t c, char t, std::string& v) {
    const char* what = "values";
    const uint64_t k = u(CLASS0 + c, what);
    if (!why.empty()) return false;
    rec::In& o = s(CLASS0 + c);
    TabCols::Class& cl = tc.cls[c];
    if (t == 'd') {
      if (!(k & 1)) {
        if ((k >> 1) > (uint64_t)1 << 60) return fail("an integer out of range");
        const int64_t x = cl.prev + unzz64(k >> 1);
        if (x <= -100000000000000000LL || x >= 100000000000000000LL) return fail("an integer out of range");
        cl.prev = x;
        v = std::to_string(x);
        return true;
      }
      if (k > 1) {
        if ((k >> 1) - 1 >= cl.vals.size()) return fail("a value it has not met");
        v = std::string(cl.vals.key((size_t)(k >> 1) - 1));
        return true;
      }
      v = o.bytes();
      if (!o.ok) return fail("its values run out");
      int64_t x;
      if (int_lexeme(v, x)) return fail("an integer written as its bytes");
    } else {
      if (k >= 6) {
        if (k - 6 >= cl.vals.size()) return fail("a value it has not met");
        v = std::string(cl.vals.key((size_t)k - 6));
        return true;
      }
      if (k == 1) {
        const uint64_t sl = o.u();
        if (!o.ok || sl >= pool.size()) return fail("a circuits' string it does not have");
        v = pool[sl];
      } else if (k >= 2) {
        const size_t n = k >= 4 ? 6 : 8;
        rec::In& h = s(HASH);
        if (h.i + n > h.b.size()) return fail("its hashes run out");
        v = (k & 1 ? "#" : "") + mm::tohex(h.b.substr(h.i, n));
        h.i += n;
      } else {
        v = o.bytes();
        if (!o.ok) return fail("its values run out");
      }
    }
    if (cl.vals.count(v)) return fail("a value it has met written again");
    cl.vals.set(v, (uint32_t)cl.vals.size());
    return true;
  }
  bool leaf(rec::LNode& n, char t, uint32_t c) {
    std::string v;
    if (!get(c, t, v)) return false;
    n.t = t;
    n.lex = lx->id(v);
    return true;
  }
  bool value(rec::LNode& n, char t, uint32_t c) {
    n.t = t;
    if (t == 'd' || t == 's') return leaf(n, t, c);
    if (t == 'o') return object(n, c, 0, nullptr);
    if (t == 'a') return array(n, c, false);
    return true;
  }
  const Wit* witness() {
    if (!mine) return nullptr;
    const uint64_t k = u(WIT, "witnesses");
    if (!why.empty() || k == 0) return nullptr;
    const int64_t r = prev_rank + 1 + unzz64(k - 1);
    if (r < 0 || r >= (int64_t)mine->size()) { fail("a witness its source does not have"); return nullptr; }
    prev_rank = r;
    return (*mine)[(size_t)r];
  }
  bool array(rec::LNode& n, uint32_t c, bool sec) {
    if (++depth > 512) return fail("nested too deep");
    n.t = 'a';
    const uint64_t len = u(LEN, "lengths");
    rec::In& kinds = s(KIND);
    if (!why.empty() || len > kinds.b.size() - kinds.i) return fail("its kinds run out");
    const uint32_t e = tc.elem_of(c);
    const bool local = tc.cls[c].ents;
    n.kids.resize((size_t)len);
    for (auto& k : n.kids) {
      const char t = (char)kinds.byte();
      if (!strchr("nTFdsao", t) || !t) return fail("an item of an unknown kind");
      if (sec && t == 'o') {
        const Wit* w = witness();
        st.entries++;
        st.witnessed += w != nullptr;
        if (!why.empty() || !object(k, e, 1, w)) return false;
        continue;
      }
      if (local && t == 's') {
        const uint64_t i = u(ENT, "entities");
        if (!why.empty()) return false;
        if (i) {
          if (i > ent_ids.size()) return fail("an entity its table does not list");
          k.t = 's';
          k.lex = lx->id(ent_ids[(size_t)i - 1]);
          continue;
        }
      }
      if (!value(k, t, e)) return false;
    }
    depth--;
    return true;
  }
  bool object(rec::LNode& n, uint32_t c, int role, const Wit* w) {
    if (++depth > 512) return fail("nested too deep");
    n.t = 'o';
    const uint64_t k = u(LAYOUT, "layouts");
    if (!why.empty()) return false;
    size_t L = 0;
    if (k) {
      if (k - 1 >= tc.lays.size() || tc.lays[(size_t)k - 1].cls != c) return fail("a layout it has not met");
      L = (size_t)k - 1;
    } else {
      rec::In& o = s(LAYOUT);
      const uint64_t m = o.u();
      if (!o.ok || m > o.b.size() - o.i) return fail("its layouts run out");
      std::vector<std::string> keys;
      std::string kinds;
      for (uint64_t i = 0; i < m; i++) {
        keys.push_back(o.bytes());
        const char t = (char)o.byte();
        if (!o.ok) return fail("its layouts run out");
        if (!t || !strchr("nTFdsao", t)) return fail("a member of an unknown kind");
        kinds += t;
      }
      const std::string text = TabCols::layout_text(c, keys, kinds);
      if (tc.lay_ix.count(text)) return fail("a layout it has met written again");
      L = tc.add_layout(c, keys, kinds, text);
    }
    // The layout is named by its index (a nested object may add layouts as it is read).
    const size_t m = tc.lays[L].keys.size();
    const bool top = c == 0;
    n.keys.resize(m);
    n.kids.resize(m);
    for (size_t i = 0; i < m; i++) { n.keys[i] = lx->id(tc.lays[L].keys[i]); n.kids[i].t = tc.lays[L].kinds[i]; }
    std::string tmp;
    for (size_t i : walk_order(tc.lays[L].keys, top)) {
      rec::LNode& v = n.kids[i];
      const char t = tc.lays[L].kinds[i];
      const std::string& key = tc.lays[L].keys[i];
      const uint32_t kc = tc.lays[L].kid[i];
      if (t == 'd' || t == 's') {
        if (const std::string* p = predicted(key, t, role, w, has_src ? &src : nullptr, tmp)) {
          rec::In& h = s(HIT);
          const uint8_t b = h.byte();
          if (!h.ok || b > 1) return fail("its hits run out");
          (b ? st.hits : st.misses)++;
          if (b) { v.t = t; v.lex = lx->id(*p); continue; }
        }
        if (!leaf(v, t, kc)) return false;
      } else if (t == 'o') { if (!object(v, kc, role == 1 && key == "provenance" ? 2 : 0, role == 1 ? w : nullptr)) return false; }
      else if (t == 'a') { if (!array(v, kc, top && section(key))) return false; }
      if (top && key == "source") has_src = source_ref(n, *lx, src);
      if (top && key == "entities") local_entities(n, *lx, ents, ent_ids);
    }
    depth--;
    return true;
  }
};
// A segment's tables (format 6) from its tables frame's body: ntab STMTS, in register order. ops: the segment's (its
// witnesses); pool: the circuits' strings by slot. tc runs on.
// fold (format 7): each table unfolded (t7::unfold) as it is read.
bool read(const std::string& b, size_t ntab, const std::vector<Ins>& ops, TabCols& tc, const std::vector<std::string>& pool, std::vector<Ins>& tabs, std::string& why,
          Stats* stats = nullptr, bool fold = false) {
  Reader6 R(tc, pool);
  rec::In hd(b);
  const uint64_t n = hd.u();
  if (!hd.ok || n > 4096) { why = "bad columns header"; return false; }
  std::vector<std::pair<uint64_t, uint64_t>> cols;
  uint64_t total = 0;
  for (uint64_t i = 0; i < n; i++) {
    const uint64_t id = hd.u(), len = hd.u();
    if (!hd.ok || id >= (uint64_t)1 << 24 || (!cols.empty() && id <= cols.back().first) || len > b.size()) { why = "bad columns header"; return false; }
    cols.push_back({id, len});
    total += len;
  }
  if (total != b.size() - hd.i) { why = "its columns hold " + std::to_string(b.size() - hd.i) + " bytes, its header says " + std::to_string(total); return false; }
  size_t at = hd.i;
  for (auto& c : cols) {
    if (R.bytes.size() <= c.first) R.bytes.resize((size_t)c.first + 1);
    R.bytes[(size_t)c.first].reset(new std::string(b.substr(at, (size_t)c.second)));
    at += (size_t)c.second;
  }
  const std::vector<Wit> wits = witnesses(ops);
  const auto g = groups(wits);
  for (size_t t = 0; t < ntab; t++) {
    const uint64_t form = R.u(TABLE, "tables");
    if (!R.why.empty()) { why = R.why; return false; }
    if (form == 0) {
      std::string raw = R.s(TABLE).bytes();
      if (!R.s(TABLE).ok) { why = "its tables run out"; return false; }
      tabs.push_back(mk(STMTS, {}, {}, fold ? t7::unfold(raw) : std::move(raw)));
      continue;
    }
    if (form > 2) { why = "a table of an unknown form"; return false; }
    rec::Lex lx;
    rec::LNode root;
    R.lx = &lx;
    R.has_src = false;
    R.ents = StrPool();
    R.ent_ids.clear();
    R.mine = nullptr;
    R.prev_rank = -1;
    R.depth = 0;
    if (form == 2) {
      const uint64_t ord = R.u(TABLE, "tables"), idx = R.u(TABLE, "tables");
      if (!R.why.empty()) { why = R.why; return false; }
      auto it = g.find({(int64_t)ord, (int64_t)idx});
      if (it == g.end()) { why = "a table whose source has no witnesses in its segment"; return false; }
      R.mine = &it->second;
    }
    if (!R.object(root, 0, 0, nullptr)) { why = R.why.empty() ? "a damaged table" : R.why; return false; }
    if (g_typed_tables) {
      g_typed_tables->push_back(krec_of(root, lx, fold));
      tabs.push_back(mk(STMTS, {}, {}, std::string(1, kTyped) + std::to_string(g_typed_tables->size() - 1)));
      continue;
    }
    std::string out;
    rec::lwrite(root, lx, out);
    tabs.push_back(mk(STMTS, {}, {}, fold ? t7::unfold(out) : std::move(out)));
  }
  if (stats) { stats->entries += R.st.entries; stats->witnessed += R.st.witnessed; stats->hits += R.st.hits; stats->misses += R.st.misses; }
  static const char* const names[] = {"layouts", "lengths", "kinds", "witnesses", "hits", "tables", "hashes", "entities"};
  for (size_t i = 0; i < R.bytes.size(); i++) {
    const size_t have = R.bytes[i] ? R.bytes[i]->size() : 0, used = i < R.in.size() && R.in[i] ? R.in[i]->i : 0;
    if (used != have)
      { why = std::to_string(have - used) + " bytes of its " + (i < CLASS0 ? std::string(names[i]) : "class " + std::to_string(i - CLASS0) + " values") + " column unread"; return false; }
  }
  return true;
}
}  // namespace t6
// A segment: its ops (a derived segment's as the reader rebuilt them) and, for a derived segment, the ops it stores (its head,
// its sources and SYN_DERIVED).
// Format 4: sbody, the segment's sources part (its own pool and DEFLATE dictionary), and splice, where its ops stand among
// the others'.
// Format 5: tbody, its tables frame's body (each register's statement table; its own pool and DEFLATE dictionary), tables
// their count and tsha the frame's SHA-256, as its segment carries them; tbytes, the frame's bytes (0: not here).
struct Seg {
  int kind = 0;
  std::string body, sbody, tbody, tsha;
  uint64_t digest = 0;
  size_t at = 0, bytes = 0, splice = 0, tables = 0, tbytes = 0;
  size_t tframe = 0;  // format 5: its tables frame's bytes when it is here, read or passed over (bytes - tframe: its own frame's)
  std::vector<Ins> ops, stored;
  bool derived = false;
};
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
  std::vector<std::string> tpool;  // format 5: the tables frames' own pool
  TabCols tcols;                   // format 6: the tables' columns, as its tables frames met them
  t6::Stats tstats;                // format 6: their entries, and what of them their witnesses gave
  size_t tables_frames = 0, tables_bytes = 0;  // format 5: the tables frames read, and their bytes
  size_t apart = 0;  // format 5: the segments whose tables were not read (a program's circuits, or read without them)
  size_t bytes = 0;
  size_t sets = 0, derived = 0, derived_segments = 0, circuit_refs = 0, implied_blades = 0;
  size_t singles = 0, groups = 0, implied_lanes = 0, list_refs = 0, inlined = 0, rebuilt_fuses = 0, rebuilt_kernels = 0;
};
const std::vector<Ins>& stored_ops(const Seg& s) { return s.derived ? s.stored : s.ops; }
// Rebuilds each derived segment's ops from the ops it stores, its fused hot paths and decision kernels rebuilt (defined with
// the compiler below).
bool underive_compact(Container& c, const std::string& w, std::string& why);
std::string tail(const std::string& s, size_t n) { return s.size() <= n ? s : s.substr(s.size() - n); }
// Reads and checks the whole container: the header, then each segment's length, CRC, inflation, chain digest and ops; then
// (expand) rebuilds the ops of derived segments and checks them against the digests they store. keep false: each segment's
// body and ops are dropped once read and checked (its digest, size and the reader's counts stay), so a program of any size
// is checked in the memory of its largest segment and its pool; nothing is expanded.
// each: called with every segment as it is decoded (before it is let go when !keep); false stops the read.
// tables (format 5): its tables frames read, each checked by the SHA-256 its segment carries and its tables put back in
// their registers; false: passed over (not hashed, not inflated). A program without them (its circuits) reads either way:
// its registers have no tables, and c.apart counts the segments whose tables were not read. Some segments' tables here and
// others' not is refused.
bool unframe(const std::string& w, Container& c, std::string& why, bool expand = true, bool keep = true,
             const std::function<bool(Seg&)>* each = nullptr, bool sources_only = false, bool tables = true) {
  c = Container();
  if (w.size() < 4 || w.compare(0, 4, "SYNP") != 0) { why = "not a synaptic micro-program (bad magic: want \"SYNP\")"; return false; }
  if (w.size() < 12) { why = "truncated synaptic program (" + std::to_string(w.size()) + " bytes, shorter than its header)"; return false; }
  c.version = (unsigned char)w[4]; c.profile = (unsigned char)w[5]; c.flags = (unsigned char)w[6];
  if (get32(w, 8) != mm::crc32(w, 8)) { why = "header checksum mismatch: the program is damaged"; return false; }
  if (c.version < 1 || c.version > kVersion) { why = "synaptic program version " + std::to_string(c.version) + " is not supported (this build reads 1 to " + std::to_string(kVersion) + ")"; return false; }
  if (c.profile == 2) { why = "a store's directory (its key index), not a program of meanings"; return false; }
  if (c.profile == 0) { why = "a lossless-full program: this build reads only synaptic-compact programs (lossless-full, which kept its sources' text, was removed in 2.x)"; return false; }
  if (c.profile > COMPACT) { why = "unknown synaptic profile " + std::to_string(c.profile); return false; }
  if (c.flags & ~F_DEFLATE || (c.version < 3 && w[7] != 0)) { why = "bad synaptic header (unknown flags)"; return false; }
  if (c.version < 3) c.codec = implied_codec();
  else if (!Codec::of((uint8_t)w[7], c.codec)) { why = "bad synaptic header (unknown codec bits 0x" + hex16((uint8_t)w[7]).substr(14) + ")"; return false; }
  uint64_t prev = fnv(w.substr(0, 12));
  std::string dict, sdict, tdict;
  const bool two = c.version >= 4;  // each segment's sources in a part of their own
  const bool three = c.version >= 5;  // and its statement tables in a frame of their own
  Reader rd, rs, rt;
  rd.codec = rs.codec = rt.codec = c.codec;
  rd.version = rs.version = rt.version = c.version;
  size_t here = 0, missing = 0;  // format 5: segments with statement tables whose tables frame is here, and is not
  rd.sources_only = sources_only && !two;
  // Format 5's tables name the circuits' strings by their slots: reading them decodes every segment's body too (a
  // sources-only read with its tables decodes the bodies, and keeps only the sources).
  const bool bodies = !sources_only || (three && tables);
  // Where SYN_DERIVED may stand (checked once every segment is read, or as each is read when its ops are not kept).
  auto derived_ok = [&](size_t k, Seg& s) {
    for (size_t i = 0; i < s.ops.size(); i++) {
      if (s.ops[i].op != SYN_DERIVED) continue;
      const std::string n = "segment " + std::to_string(k + 1);
      if (i + 1 != s.ops.size()) { why = n + ": SYN_DERIVED does not end its segment"; return false; }
      if (c.version < 3) { why = n + ": a derived segment in a version " + std::to_string(c.version) + " program"; return false; }
      if (!c.codec.rebuild) { why = n + ": a derived segment in a program that writes its ops in full (derived: materialize)"; return false; }
      s.derived = true;
      c.derived_segments++;
    }
    if (c.codec.rebuild) {
      // rebuild: its fuses and kernels are rebuilt, every segment derived, none of them stored.
      const std::string n = "segment " + std::to_string(k + 1);
      if (!s.derived) { why = n + ": a program that rebuilds its derived ops ends every segment with SYN_DERIVED"; return false; }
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
    rec::In in(w, at + 2);
    const uint64_t blen = in.u(), plen = in.u();
    uint64_t splice = 0, sblen = 0, splen = 0, ntab = 0;
    if (two) { splice = in.u(); sblen = in.u(); splen = in.u(); }
    if (three) ntab = in.u();
    if (!in.ok) { why = n + ": truncated segment header"; return false; }
    if (blen > (uint64_t)256 << 20 || plen > (uint64_t)256 << 20 || sblen > (uint64_t)256 << 20 || splen > (uint64_t)256 << 20 || ntab > (uint64_t)1 << 32) { why = n + ": bad segment header (a body over 256 MiB)"; return false; }
    const size_t shalen = ntab ? 32 : 0;
    const uint64_t end = in.i + 8 + shalen + plen + splen + 4;
    if (end > w.size()) { why = "truncated synaptic program (" + n + " needs " + std::to_string(end - at) + " bytes, " + std::to_string(w.size() - at) + " remain)"; return false; }
    if (get32(w, (size_t)end - 4) != mm::crc32(w.substr(at, (size_t)end - 4 - at), (size_t)end - 4 - at)) { why = n + ": checksum mismatch (CRC-32): the program is damaged"; return false; }
    if (s.kind > SEG_BRANCH) { why = n + ": unknown segment kind " + std::to_string(s.kind); return false; }  // after the checksum: a damaged byte says so
    const uint64_t dg = get64(w, in.i);
    const size_t p0 = in.i + 8 + shalen, s0 = p0 + (size_t)plen;
    s.tables = (size_t)ntab;
    if (ntab) s.tsha = w.substr(in.i + 8, 32);
    // Format 5: its tables frame, when it is here (read, or passed over).
    std::vector<Ins> tabs;
    size_t tend = (size_t)end;
    const bool present = ntab && end < w.size() && (unsigned char)w[(size_t)end] == 0x54;
    if (ntab) (present ? here : missing)++;
    if (here && missing) {
      if (!present && end == w.size()) why = "truncated synaptic program (" + n + " ends without its tables frame, and the earlier segments have theirs)";
      else why = n + ": its statement tables are " + (present ? "here and an earlier segment's are not" : "not here and an earlier segment's are") + ": a program has every segment's tables frame or none";
      return false;
    }
    if (ntab && (!present || !tables)) c.apart++;  // loaded without them
    if (present) {
      rec::In t(w, (size_t)end + 1);
      const uint64_t tblen = t.u(), tplen = t.u();
      if (!t.ok) { why = "truncated synaptic program (" + n + "'s tables frame header)"; return false; }
      if (tblen > (uint64_t)256 << 20 || tplen > (uint64_t)256 << 20) { why = n + ": bad tables frame header (a body over 256 MiB)"; return false; }
      if (t.i + tplen > w.size()) { why = "truncated synaptic program (" + n + "'s tables frame needs " + std::to_string(t.i + tplen - (size_t)end) + " bytes, " + std::to_string(w.size() - (size_t)end) + " remain)"; return false; }
      tend = t.i + (size_t)tplen;
      s.tframe = tend - (size_t)end;
      if (tables) {
        if (crypto::sha256(w.data() + end, tend - (size_t)end) != s.tsha) { why = n + ": checksum mismatch (its tables frame is not the one its segment names by SHA-256): the program is damaged"; return false; }
        const std::string tpayload = w.substr(t.i, (size_t)tplen);
        if (c.flags & F_DEFLATE) { if (!mm::z::inflate_dict(tpayload, tdict, s.tbody, (size_t)tblen, why)) { why = n + ": its tables frame: " + why; return false; } }
        else s.tbody = tpayload;
        if (s.tbody.size() != tblen) { why = n + ": its tables frame has " + std::to_string(s.tbody.size()) + " of the " + std::to_string(tblen) + " bytes its header says"; return false; }
        s.tbytes = tend - (size_t)end;
        c.tables_frames++;
        c.tables_bytes += s.tbytes;
        tdict = tail(tdict + s.tbody, kDictBytes);
      }
    }
    if (two && splen) {
      const std::string spayload = w.substr(s0, (size_t)splen);
      if (c.flags & F_DEFLATE) { if (!mm::z::inflate_dict(spayload, sdict, s.sbody, (size_t)sblen, why)) { why = n + ": its sources part: " + why; return false; } }
      else s.sbody = spayload;
    }
    if (s.sbody.size() != sblen) { why = n + ": its sources part has " + std::to_string(s.sbody.size()) + " of the " + std::to_string(sblen) + " bytes its header says"; return false; }
    s.splice = (size_t)splice;
    // Format 5: the strings this segment's circuits took (from rd.pool's slot dfrom), adopted by its tables' pool, then its
    // tables decoded.
    // Format 6: its tables as typed columns, read with the segment's witnesses (ops).
    auto read_tables = [&](size_t dfrom, const std::vector<Ins>& ops) {
      rt.pool.insert(rt.pool.end(), rd.pool.begin() + (long)dfrom, rd.pool.end());
      if (!s.tbytes) return true;
      if (c.version >= 6) {
        if (!t6::read(s.tbody, s.tables, ops, c.tcols, rt.pool, tabs, why, &c.tstats, c.version >= 7)) { why = n + ": its tables frame: " + why; return false; }
        return true;
      }
      if (!rt.body(s.tbody, tabs)) { why = n + ": its tables frame: " + rt.why; return false; }
      return true;
    };
    if (two && !bodies) {
      // Only the sources part: the rest is neither inflated nor decoded (the CRC-32 covers the whole frame; the chain
      // digest, which needs the rest, is checked by every full read).
      if (!rs.body(s.sbody, s.ops)) { why = n + ": its sources part: " + rs.why; return false; }
      if (!sources_apart(s.ops, nullptr, s.splice, why)) { why = n + ": " + why; return false; }
      if (three && !tables_back(s.ops, s.tables, tabs, false, why)) { why = n + ": " + why; return false; }
    } else if (two && sources_only) {
      // Format 5, its sources with their tables: the body is decoded for the strings the tables name, and let go.
      const std::string payload = w.substr(p0, (size_t)plen);
      if (c.flags & F_DEFLATE) { if (!mm::z::inflate_dict(payload, dict, s.body, (size_t)blen, why)) { why = n + ": " + why; return false; } }
      else s.body = payload;
      if (s.body.size() != blen) { why = n + ": its body has " + std::to_string(s.body.size()) + " of the " + std::to_string(blen) + " bytes its header says"; return false; }
      const size_t from = rs.pool.size(), dfrom = rd.pool.size();
      if (!rs.body(s.sbody, s.ops)) { why = n + ": its sources part: " + rs.why; return false; }
      rd.pool.insert(rd.pool.end(), rs.pool.begin() + (long)from, rs.pool.end());
      std::vector<Ins> rest;
      if (!rd.body(s.body, rest)) { why = n + ": " + rd.why; return false; }
      if (!sources_apart(s.ops, &rest, s.splice, why)) { why = n + ": " + why; return false; }
      if (!read_tables(dfrom, rest)) return false;
      if (!tables_back(s.ops, s.tables, tabs, s.tbytes != 0, why)) { why = n + ": " + why; return false; }
      dict = tail(dict + s.body, kDictBytes);
    } else {
      const std::string payload = w.substr(p0, (size_t)plen);
      if (c.flags & F_DEFLATE) { if (!mm::z::inflate_dict(payload, dict, s.body, (size_t)blen, why)) { why = n + ": " + why; return false; } }
      else s.body = payload;
      if (s.body.size() != blen) { why = n + ": its body has " + std::to_string(s.body.size()) + " of the " + std::to_string(blen) + " bytes its header says"; return false; }
      if ((three ? chain5(prev, s.body, s.sbody, s.tsha) : two ? chain4(prev, s.body, s.sbody) : chain(prev, s.body)) != dg) { why = n + ": chain digest mismatch (the segment is not the one after its predecessor)"; return false; }
      std::vector<Ins> src;
      const size_t dfrom = rd.pool.size();
      if (two) {  // its sources part first: the rest names the strings it added (appended to its pool) by their slots
        const size_t from = rs.pool.size();
        if (!rs.body(s.sbody, src)) { why = n + ": its sources part: " + rs.why; return false; }
        rd.pool.insert(rd.pool.end(), rs.pool.begin() + (long)from, rs.pool.end());
      }
      if (!rd.body(s.body, s.ops)) { why = n + ": " + rd.why; return false; }
      if (three && tables && !read_tables(dfrom, s.ops)) return false;
      if (three && !tables_back(src, s.tables, tabs, s.tbytes != 0, why)) { why = n + ": " + why; return false; }
      if (two) {
        if (!sources_apart(src, &s.ops, s.splice, why)) { why = n + ": " + why; return false; }
        s.ops.insert(s.ops.begin() + (long)(src.empty() ? 0 : s.splice), std::make_move_iterator(src.begin()), std::make_move_iterator(src.end()));
      }
      dict = tail(dict + s.body, kDictBytes);
    }
    s.digest = dg;
    s.bytes = tend - at;
    prev = dg;
    if (two) sdict = tail(sdict + s.sbody, kDictBytes);
    if (each && !(*each)(s)) return false;
    if (!keep) {
      if (!sources_only && !derived_ok(k, s)) return false;
      s.ops = std::vector<Ins>();
      std::string().swap(s.body);  // freed (assigning an empty string would keep the buffer, and the segment would carry it)
      std::string().swap(s.sbody);
      std::string().swap(s.tbody);
    }
    c.segs.push_back(std::move(s));
    at = tend;
  }
  c.pool = rd.pool;
  c.spool = std::move(rs.pool);
  c.scirc = std::move(rs.circ);
  c.slists = std::move(rs.lists);
  c.tpool = std::move(rt.pool);
  c.sets = rd.sets + rs.sets + rt.sets;
  c.derived = rd.derived;
  c.circuit_refs = rd.circuit_refs;
  c.implied_blades = rd.implied_blades;
  c.singles = rd.singles;
  c.groups = rd.groups;
  c.implied_lanes = rd.implied_lanes;
  c.list_refs = rd.list_refs;
  c.inlined = rd.inlined + rs.inlined + rt.inlined;
  c.circ = std::move(rd.circ);
  c.lists = std::move(rd.lists);
  c.bytes = w.size();
  if (keep)
    for (size_t k = 0; k < c.segs.size(); k++)
      if (!derived_ok(k, c.segs[k])) return false;
  if (!c.derived_segments || !expand || !keep) return true;
  return underive_compact(c, w, why);
}
uint64_t program_digest(const std::string& w) {  // the last segment's chain digest (the header's when there is none)
  Container c;
  std::string why;
  if (!unframe(w, c, why, false, false, nullptr, false, false)) return 0;
  return c.segs.empty() ? fnv(w.substr(0, 12)) : c.segs.back().digest;
}
// How a format 5 program's bytes divide, from its frames' headers (nothing inflated): its segments, those that name tables,
// the tables frames here and their bytes. Formats 1 to 4 keep their tables in their sources parts: no frames.
struct Split { int version = 0; size_t segs = 0, named = 0, frames = 0, tbytes = 0; };
bool split_of(const std::string& w, Split& s, std::string& why) {
  s = Split();
  if (w.size() < 12 || w.compare(0, 4, "SYNP") != 0) { why = "not a synaptic micro-program (bad magic: want \"SYNP\")"; return false; }
  s.version = (unsigned char)w[4];
  if (s.version < 4) { s.segs = 0; return true; }
  for (size_t at = 12; at < w.size();) {
    size_t send = 0, tend = 0;
    if (!frame_ends(w, at, s.version, send, tend, why)) return false;
    rec::In in(w, at + 2);
    for (int k = 0; k < 5; k++) in.u();
    const uint64_t ntab = s.version >= 5 ? in.u() : 0;
    s.segs++;
    s.named += ntab != 0;
    if (tend > send) { s.frames++; s.tbytes += tend - send; }
    at = tend;
  }
  return true;
}
// A format 5 program's circuits: its header and segments without their tables frames, cut from its bytes (nothing written
// again: every chain digest and CRC holds). It runs, reasons, answers and cites as the whole program does; growing it, or
// reading a source's table, needs the whole program. Checked first, as the reader checks any program.
bool circuits_of(const std::string& w, std::string& out, std::string& why) {
  Container c;
  if (!unframe(w, c, why, false, false, nullptr, false, true)) return false;
  if (c.version < 5) { why = "a format " + std::to_string(c.version) + " program keeps its statement tables in its sources parts: only format 5 and later set them apart"; return false; }
  out = w.substr(0, 12);
  for (size_t at = 12; at < w.size();) {
    size_t send = 0, tend = 0;
    if (!frame_ends(w, at, c.version, send, tend, why)) return false;
    out.append(w, at, send - at);
    at = tend;
  }
  return true;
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
double dec_value(const rec::Dec& d) {
  static const double p10[23] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
  if (d.e >= 0 && d.e <= 22) return (double)d.m * p10[d.e];
  if (d.e < 0 && d.e >= -22) return (double)d.m / p10[-d.e];
  return strtod((std::to_string(d.m) + "e" + std::to_string(d.e)).c_str(), nullptr);
}
struct SourceParams { int n_raw = 0, n_eff = 2, alpha = 0, routing = R_DENSE; uint64_t active = 0; };
SourceParams source_params(const rec::MV& mv, const Caps& caps) {
  SourceParams p;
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
// A source's sparse ECGA multivector, as the program stores it: BASIS, then each BLADE_ADD (ascending masks).
std::vector<Ins> source_blades(const rec::Analysis& a) {
  const rec::MV& mv = a.mv;
  std::vector<Ins> v;
  Ins basis = mk(BASIS);
  basis.n.push_back((int64_t)(mv.basis.empty() ? 0 : mv.basis.size() - 1));
  for (size_t i = 1; i < mv.basis.size(); i++) basis.s.push_back(mv.basis[i]);
  basis.n.push_back(mv.truncated);
  basis.n.push_back(mv.inexact);
  basis.s.push_back(a.hash);
  v.push_back(basis);
  for (auto& t : mv.terms) v.push_back(mk(BLADE_ADD, {}, {(int64_t)t.mask, t.c.m, t.c.e}));
  return v;
}
// A statement's span hash (what its witness holds of its text): FNV-1a 32 of the span's bytes.
int64_t span_hash(const std::string& source, bool has_source, int64_t off, int64_t len) {
  if (!has_source || off < 0 || len < 0 || (size_t)(off + len) > source.size()) return 0;
  return (int64_t)mm::fnv32(source.substr((size_t)off, (size_t)len));
}
// A source version's head. Format 4 writes its register: where it is (ref, commit, time, workspace), the source's SHA-1 (zeros
// when the program is compiled from a record alone), the analyzer and schema that read it, its circuit's parameters, and the
// source's bytes and lines (the record's own count). Formats 1 to 3 wrote 1.x's source head, with the record's git blob id.
const std::string kNoSha1(40, '0');
Ins source_head(const rec::Analysis& a, const std::string& commit, long long time, const std::string& sha1, const std::string& record, int version, const Caps& caps) {
  const SourceParams p = source_params(a.mv, caps);
  if (version < 4) return mk(GROUP_INIT, {a.source, commit, a.workspace, rec::git_blob_id(record), a.analyzer, a.schema}, {G_SOURCE, time, p.n_raw, p.n_eff, p.alpha, p.routing});
  int64_t bytes = a.bytes, lines = a.lines;
  if (!a.parsed) {  // what the lexeme reader does not take (the JSON reader is laxer)
    Parser pr(record);
    const J r = pr.all();
    bytes = (int64_t)r.at("source").at("bytes").d;
    lines = (int64_t)r.at("source").at("lines").d;
  }
  return mk(GROUP_INIT, {a.source, commit, a.workspace, sha1, a.analyzer, a.schema}, {G_REGISTER, time, p.n_raw, p.n_eff, p.alpha, p.routing, bytes, lines});
}
// A register's id: its place in the history and the source it read (1.x's source id was the record's).
std::string register_id(const std::string& commit, long long time, const std::string& ws, const std::string& ref, const std::string& sha1) {
  return rec::sha1_hex("register\n" + commit + "\n" + std::to_string(time) + "\n" + ws + "\n" + ref + "\n" + sha1).substr(0, 16);
}
// The width of a statement table's hashes in a format: 48 bits (12 hex digits) from format 6, 64 before it. Over 1 GiB of
// FineWeb-Edu text (10,273,310 statements) two of 48 bits are expected to collide about 0.19 times (at 40 bits, 48 times); the
// knowledge compares hashes at 48 bits either way (mm::kHashHex).
size_t hash_hex(int version) { return version >= 6 ? 12 : 16; }
// A source's statement table (format 4, synaptic-compact): its record without the statements' text (mm::textless_record),
// written as the record codec writes it, so it goes on the wire as a tree of pool lexemes. Its hashes are `hex` digits wide:
// 16 before format 6, 12 in format 6 (hash_hex). terms (format 7): each statement whose text is its term's canonical sentence
// keeps the term (t7::code_for), last in its entry.
// The record is read once: the table, what the knowledge reads of it and the skeleton keys all come from the same tree.
// typed (optional): the table as the knowledge reads it (what the compiler adds to its knowledge).
// keys (optional): its statements' skeleton keys from their text (text_keys), with keys_ok set once they are.
std::vector<std::string> tree_keys(const J& r);
std::string statement_table(const std::string& record, size_t hex = 16, bool terms = false, KRec* typed = nullptr, bool* typed_ok = nullptr,
                            std::vector<std::string>* keys = nullptr, bool* keys_ok = nullptr) {
  Parser p(record);
  J r = p.all();
  if (!p.ok || r.t != 'o') return record;
  if (keys) { *keys = tree_keys(r); if (keys_ok) *keys_ok = true; }
  std::vector<std::string> texts;
  textless_tree(r, hex, terms ? &texts : nullptr);
  const t7::Ctx cx = terms ? t7::ctx_of(r) : t7::Ctx();
  size_t ti = 0;
  // What the knowledge base never reads of a statement: its review flag, its kind (its section's) and, once it names its
  // entities by id, their display names.
  for (auto& sec : r.o) {
    if (sec.first != "claims" && sec.first != "decisions" && sec.first != "caveats" && sec.first != "removed") continue;
    for (auto& c : sec.second.a) {
      if (c.t != 'o') continue;
      const bool ids = !c.at("entity_ids").a.empty();
      c.o.erase(std::remove_if(c.o.begin(), c.o.end(), [&](const std::pair<std::string, J>& kv) {
        return kv.first == "review_needed" || kv.first == "kind" || (kv.first == "tags" && (ids || kv.second.a.empty())); }), c.o.end());
      if (!terms || ti >= texts.size()) continue;
      const std::string code = c.o.empty() || c.o.back().first != "features" ? std::string() : t7::code_for(texts[ti], c, cx);
      ti++;
      if (!code.empty()) c.o.push_back({"term", t7::str(code)});
    }
  }
  // Written compact, as the record codec writes it (the codec reads it back byte for byte).
  if (typed) { *typed = ::krec_of(r); if (typed_ok) *typed_ok = true; }
  return jstr(r);
}
// The skeleton keys of a record's statements, in the order the knowledge adds them (what a diff removed, then the claims,
// decisions and caveats): what a statement's wording frame is made of, read from its text before the text is let go.
std::vector<std::string> tree_keys(const J& r) {
  std::vector<std::string> keys;
  for (auto sec : {"removed", "claims", "decisions", "caveats"})
    for (auto& c : r.at(sec).a) {
      const J& sc = c.at("scope");
      keys.push_back(skeleton(c.at("claim").s, Scope{sc.at("time_window").s, sc.at("region").s, sc.at("environment").s, sc.at("population").s, sc.at("condition").s,
                                                     sc.at("client").s, sc.at("phase").s, sc.at("regime").s, sc.at("bottleneck").s}).key);
    }
  return keys;
}
std::vector<std::string> text_keys(const std::string& record) {
  Parser p(record);
  return tree_keys(p.all());
}
struct Opt {
  int profile = COMPACT;  // the only profile
  bool deflate = true, answers = true, kernels = true, whatif = true;
  double threshold = 0.5, margin = 1e-3;
  size_t roots = 16;
  Caps caps;
  std::string branch;
  CodecReq codec;     // the codec options asked for (the defaults otherwise)
  int version = kVersion;  // the format written: a program grows in the format it was written in
  std::string error;  // an option given a value it does not take
};
// One version as its source item (its head, blades and, from format 4, statement table) and the record the knowledge base
// is built from.
// From format 4 the knowledge is the records' statement tables (no text), as a program read back without its text states it.
// prepared: what the knowledge reads of it, parsed off the caller (its statement table or record, and from format 4 its
// statements' skeleton keys), so adding it is all that runs in order.
struct SourceIn {
  Item item;
  std::string record, table;
  size_t statements = 0;
  bool prepared = false;
  KRec known;              // what the knowledge reads of it, typed
  bool known_ok = false;   // known holds it (false: its table or record is not an object, and adds nothing)
  std::vector<std::string> keys;  // its statements' skeleton keys (format 4)
  bool keys_ok = false;           // keys holds them (making the table read them)
};
// A record or table's text as a typed record (its JSON read once, as a lexeme tree; what that cannot read, by the JSON reader).
bool krec_of_text(const std::string& text, KRec& out) {
  rec::Lex lx;
  rec::LNode root;
  rec::LParser ps(text, lx);
  if (ps.all(root) && root.t == 'o') { out = krec_of(root, lx, false); return true; }
  Parser p(text);
  const J j = p.all();
  if (j.t != 'o') return false;
  out = ::krec_of(j);
  return true;
}
SourceIn source_in(const mm::Version& x, const Opt& opt) {
  SourceIn k;
  k.record = x.record.empty() && x.has_source ? analyze_impl(x.source, x.ref) : x.record;
  const rec::Analysis a = rec::analysis_of(k.record);
  k.statements = a.prov.size();
  if (opt.version >= 4) k.table = statement_table(k.record, hash_hex(opt.version), opt.version >= 7, &k.known, &k.known_ok, &k.keys, &k.keys_ok);
  k.item.ops.push_back(source_head(a, x.commit, x.time, x.has_source ? rec::sha1_hex(x.source) : kNoSha1, k.record, opt.version, opt.caps));
  for (auto& y : source_blades(a)) k.item.ops.push_back(std::move(y));
  if (opt.version >= 4) k.item.ops.push_back(mk(STMTS, {}, {}, k.table));
  return k;
}
// A stored source item's head and body: where it is, what read it and its id (a register, format 4: the source's SHA-1,
// bytes and lines; 1.x's source head, formats 1 to 3: its record id), its statement table, and its blades (body).
struct SourceHead {
  std::string ref, commit, workspace, analyzer, record_id, sha1, reg_id;  // reg_id: the register's id (formats 1 to 3: the id 1.x gave the source)
  std::string table;  // its statement table (format 4)
  long long time = 0;
  int64_t bytes = -1, lines = -1;
  bool reg = false;
};
void read_source(const Item& it, SourceHead& r, std::vector<Ins>& body) {
  const Ins& h = it.ops[0];
  r = SourceHead();
  r.reg = is_register(h);
  r.ref = mm::unlex(h.s[0]); r.commit = h.s[1]; r.workspace = h.s[2]; r.analyzer = h.s[4]; r.time = h.n[1];
  if (r.reg) { r.sha1 = h.s[3]; r.bytes = h.n[6]; r.lines = h.n[7]; r.reg_id = register_id(h.s[1], h.n[1], h.s[2], h.s[0], h.s[3]); }
  else { r.record_id = h.s[3]; r.reg_id = mm::v1_source_id(h.s[1], h.n[1], h.s[2], h.s[0], h.s[3]); }
  body.clear();
  for (size_t j = 1; j < it.ops.size(); j++) {
    const Ins& x = it.ops[j];
    if (x.op == STMTS) r.table = x.b;
    else body.push_back(x);
  }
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
  m.id = rec::sha1_hex(ir_text(m));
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
    return rec::sha1_hex(ir_text(ir_of(it)));
  }
  if (h.op == SYN_LINK && !h.n.empty() && h.s.size() == 7 + (size_t)h.n[0]) return rec::sha1_hex(relation_ir(h));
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
uint64_t id_hash(const std::string& s) { return rec::fnv64(s.data(), s.size()); }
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
  return rec::sha1_hex("unmapped/1\n" + id);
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
    const std::string t = relation_ir(kb.edges[i]), id = rec::sha1_hex(t);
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
    if (rec::sha1_hex(ir_text(ir_of(it))) != h.s[0]) { why = "meaning " + h.s[0] + ": its meaning_id is not the hash of its invariants"; return false; }
  } else if (h.op == SYN_LINK) {
    if (h.n.empty() || h.s.size() != 7 + (size_t)h.n[0]) { why = "a relation's head is malformed"; return false; }
    if (rec::sha1_hex(relation_ir(h)) != h.s[0]) { why = "relation " + h.s[0] + ": its meaning_id is not the hash of its invariants"; return false; }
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
// mod: given, the keys of every item it touched (removed, replaced, its ledger grown) or added (in no order).
bool apply(State& st, const std::vector<Ins>& ops, size_t from, int64_t ordinal, std::string& why, const Codec& codec = Codec(), std::vector<std::string>* mod = nullptr) {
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
    if (mod) mod->push_back(k);
    st.emplace(k, std::move(it));
  }
  if (mod) for (auto& kv : touched) mod->push_back(kv.first);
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
  bool lanes_read = false;                             // made with its lanes (what-if statements map to their meanings)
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
  v.lanes_read = lanes;
  std::vector<std::pair<const std::string*, const Item*>> lane_items;  // read in one fused launch once the rest is indexed
  for (auto& kv : st) {
    const Ins& h = kv.second.ops[0];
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
    else if (h.op == LANE && lanes) lane_items.push_back({&kv.first, &kv.second});
  }
  // Each lane read, tiered and given its fuse: it reads its own item and what the walk indexed (threshold, flags, fuses),
  // and writes only its own place (the lanes in key order, as the walk met them).
  v.lanes.resize(lane_items.size());
  actor::parallel_for(lane_items.size(), 256, [&](size_t b, size_t e) {
    for (size_t i = b; i < e; i++) {
      LaneV& l = v.lanes[i];
      l = lane_view(*lane_items[i].first, *lane_items[i].second);
      lane_tier(v, l);
      auto f = v.fuses.find("CF\t0\t" + l.mid + "\t" + l.circuit);
      if (f != v.fuses.end()) l.fuse = f->second;
    }
  });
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
struct SomaTask {
  std::string workspace, reg_id;  // a source's register id, or a meaning_id
  bool meaning = false;
  int n_eff = 0;  // a meaning's (its invariants'); a source's is its active blades'
  int64_t order = 0;
  int n_raw = 0, alpha = 0, routing = R_DENSE;
  std::vector<std::pair<uint64_t, double>> terms;  // blade mask, coefficient
  uint64_t bytes = 0;
};
struct Dispatch {
  size_t sources = 0, meanings = 0, chunks = 0, dense = 0, sparse = 0, forced = 0, f64 = 0, mask_diff = 0;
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
Dispatch dispatch(std::vector<SomaTask>& ts, const Caps& caps, bool on_qpu) {
  Dispatch D;
  D.cap_bytes = caps.max_pipeline_bytes;
  std::sort(ts.begin(), ts.end(), [](const SomaTask& a, const SomaTask& b) { return std::tie(a.workspace, a.order, a.reg_id) < std::tie(b.workspace, b.order, b.reg_id); });
  for (auto& t : ts) { t.routing = routing_of(t.n_raw, t.terms.size(), caps); t.bytes = task_bytes(t.n_raw, t.terms.size(), t.routing); }
  for (auto& t : ts) (t.meaning ? D.meanings : D.sources)++;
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
          const SomaTask& t = ts[ch.first + k];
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
  for (size_t i = 0; i < ts.size(); i++) s += ts[i].reg_id + "\t" + std::to_string(D.masks[i]) + "\n";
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
  if (v.lanes_read && !v.whatif_ids.empty()) {  // each what-if statement's meaning: the one of its latest occurrence
    std::unordered_map<std::string, std::pair<std::pair<int64_t, int64_t>, const std::string*>> latest;
    for (auto& kv : st) {
      const Ins& h = kv.second.ops[0];
      if (!has_ledger(h)) continue;
      for (auto& x : kv.second.ops) {
        if (x.op != WITNESS_APPEND) continue;
        const Wit w = wit_of(x);
        if (!v.whatif_ids.count(w.id)) continue;
        auto it = latest.find(w.id);
        if (it != latest.end() && it->second.first >= std::make_pair(w.ordinal, w.index)) continue;
        latest[w.id] = {{w.ordinal, w.index}, &h.s[0]};
      }
    }
    for (auto& id : v.whatif_ids) { auto m = latest.find(id); if (m != latest.end()) p.mask[*m->second.second] |= M_WHATIF; }
  }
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
struct Sizes { uint64_t raw = 0, records = 0, statements = 0; };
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
  size_t commits = 0, branches = 0, sources = 0, entities = 0, synapses = 0, relations = 0, attenuated = 0, supersedes = 0, contradicts = 0, related = 0;
  size_t meanings = 0, witnesses = 0, current = 0, restated = 0, corroborated = 0, frames = 0, statement_witnesses = 0, max_witnesses = 0, pairs = 0, lane_witnesses = 0, single_witness = 0;
  size_t lanes = 0, lane_fuses = 0, path_fuses = 0, hops = 0, checks = 0, kernels = 0, answers = 0;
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
      if (is_source(h)) s.sources++;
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
    // Each row with its key's first eight bytes as a big-endian number (zeros past a short key's end): most comparisons
    // are one of those; equal ones compare the keys. Two keys named in a sorted base (laid out there in key order) compare
    // as their offsets: most of a commit's rows are its last commit's.
    std::vector<std::pair<uint64_t, uint32_t>> by(rows_.size());
    for (size_t i = 0; i < by.size(); i++) {
      const std::string_view k = key(i);
      uint64_t p = 0;
      for (size_t j = 0; j < 8; j++) p = p << 8 | (j < k.size() ? (unsigned char)k[j] : 0u);
      by[i] = {p, (uint32_t)i};
    }
    const bool in_order = base_ && base_->sorted_;
    std::sort(by.begin(), by.end(), [&](const std::pair<uint64_t, uint32_t>& x, const std::pair<uint64_t, uint32_t>& y) {
      if (x.first != y.first) return x.first < y.first;
      const uint32_t a = rows_[x.second].koff, b = rows_[y.second].koff;
      if (in_order && (a & b & kInBase)) return a < b;
      return key(x.second) < key(y.second);
    });
    std::vector<uint32_t> ord(by.size());
    for (size_t i = 0; i < by.size(); i++) ord[i] = by[i].second;
    std::vector<std::pair<uint64_t, uint32_t>>().swap(by);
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
  // A row after every row there is, its key after theirs (a state's items as its map holds them): the set stays sorted,
  // with no table and no sort.
  void push_sorted(std::string_view k, const Dig& d) {
    Row r;
    r.klen = (uint32_t)k.size();
    r.koff = (uint32_t)keys_.size();
    keys_.append(k.data(), k.size());
    r.a = d.a; r.b = d.b; r.rest = d.rest; r.kind = d.kind;
    r.woff = (uint32_t)wits_.size(); r.nw = (uint32_t)d.wits.size();
    wits_.insert(wits_.end(), d.wits.begin(), d.wits.end());
    rows_.push_back(r);
  }
  // Row i of src, pushed as push_sorted pushes a row (its key and witnesses copied).
  void push_from(const Digests& src, size_t i) {
    const Row& s = src.rows_[i];
    const std::string_view k = src.key(i);
    Row r = s;
    r.koff = (uint32_t)keys_.size();
    keys_.append(k.data(), k.size());
    r.woff = (uint32_t)wits_.size();
    wits_.insert(wits_.end(), src.wits_.begin() + s.woff, src.wits_.begin() + s.woff + s.nw);
    rows_.push_back(r);
  }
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
  static size_t hash(std::string_view k) { return (size_t)rec::fnv64(k.data(), k.size()); }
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
// ---------------------------------------------------------------- derived ops (rebuild, format 3)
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
// Format 5 leaves the statement tables out (they are its tables frames', which the chain covers by their SHA-256), so a
// program read without them checks its rebuilt ops alike.
uint64_t ops_digest(const std::vector<Ins>& ops, int version) {
  Writer x;
  if (version < 5) return fnv(x.body(ops));
  std::vector<Ins> v;
  v.reserve(ops.size());
  for (auto& o : ops) if (o.op != STMTS) v.push_back(o);
  return fnv(x.body(v));
}
size_t ops_count(const std::vector<Ins>& ops, int version) {
  if (version < 5) return ops.size();
  size_t n = 0;
  for (auto& o : ops) n += o.op != STMTS;
  return n;
}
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
  bool elide = false;   // rebuild: each segment stores its ops but its fuses and kernels, and the digest of them all
  bool dry = false;     // rebuilding a program's ops: nothing is written, each segment's ops are kept in `last`
  std::vector<Ins> last;
  std::string wire;    // the header and every segment so far
  Writer w;            // the pool so far
  Writer ws;           // format 4: the sources parts' own pool
  Writer wt;           // format 5: the tables frames' own pool
  TabCols wtc;         // format 6: the tables' columns so far
  std::string dict;    // the DEFLATE dictionary: the bodies' tail
  std::string sdict;   // format 4: the sources parts' (their bodies' tail)
  std::string tdict;   // format 5: the tables frames' (their bodies' tail)
  uint64_t prev = 0;   // the last chain digest
  Digests st;          // the state after the last commit, as digests (every item's, the sources' included)
  State cf;            // its fuses, whole (the next commit's consolidation reads them)
  State metas_st;      // its metadata items
  Shape counts;        // what its network holds (the sources aside: they are counted below)
  std::unordered_map<std::string, std::string> src_names;  // every source's name by its key
  std::unordered_map<std::string, std::string> sha1_of;    // each source's latest register's SHA-1, by its ref (format 4)
  size_t caps_total = 0;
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
    wt = Writer();
    wtc = TabCols();
    hebb = Hebb();
    std::string().swap(dict);
    std::string().swap(sdict);
    std::string().swap(tdict);
    decltype(src_names)().swap(src_names);
    release_memory();
  }
  void begin(const Opt& o) {
    bounded_heap();
    opt = o;
    codec = effective_codec(o.codec);
    elide = codec.rebuild;
    w.codec = ws.codec = wt.codec = codec;
    wire = header(o.profile, o.deflate ? F_DEFLATE : 0, o.version, codec.bits());
    prev = fnv(wire);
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
    if (elide) {
      const uint64_t dg = ops_digest(ops, opt.version);
      const size_t n = ops_count(ops, opt.version);
      v = elided_ops(st, std::move(ops));
      v.push_back(mk(SYN_DERIVED, {opts_text(opt), hex16(dg)}, {(int64_t)n}));
    } else v = std::move(ops);
    std::vector<Ins>().swap(ops);  // written: only the bodies are read below
    if (opt.version >= 4) {  // its sources in a part of their own (format 5: their statement tables in a frame of their own)
      std::vector<Ins> src, tabs;
      size_t splice = 0;
      split_sources(v, src, splice);
      if (opt.version >= 5) split_tables(src, tabs);
      const size_t ntab = tabs.size();
      const size_t from = ws.n;
      const std::string sbody = ws.body(src);
      std::vector<Ins>().swap(src);
      // The sources part is deflated by the helper actors while the rest of the segment is written on this thread.
      std::unique_ptr<mm::z::DeflateLater> sz_later(opt.deflate && !sbody.empty() ? new mm::z::DeflateLater(sdict, sbody) : nullptr);
      w.log = opt.version >= 5;
      w.adopt(ws.slot, from);  // the rest of the segment names the sources' strings by their slots
      const std::vector<Wit> wits = opt.version >= 6 && ntab ? t6::witnesses(v) : std::vector<Wit>();  // format 6: the tables name them
      const std::string body = w.body(v);
      std::vector<Ins>().swap(v);
      // Format 5: the tables name the circuits' strings (the sources part's and the rest's) by their slots, so they hold
      // none of them again; the circuits name nothing of the tables. Deflated by the helper actors too.
      std::string tbody;
      if (opt.version >= 5) {
        wt.adopt_fresh(w.fresh);
        std::vector<std::string>().swap(w.fresh);
        if (ntab) tbody = opt.version >= 6 ? t6::body(tabs, wits, wtc, wt.slot, opt.version >= 7) : wt.body(tabs);
        std::vector<Ins>().swap(tabs);
      }
      std::unique_ptr<mm::z::DeflateLater> tz_later(opt.deflate && ntab ? new mm::z::DeflateLater(tdict, tbody) : nullptr);
      const std::string payload = opt.deflate ? mm::z::deflate_dict(dict, body) : body;
      const std::string spayload = sz_later ? sz_later->take() : sbody;
      sz_later.reset();
      if (opt.version >= 5) {
        const std::string tframe = ntab ? tables_frame(tbody, tz_later ? tz_later->take() : tbody) : std::string();
        tz_later.reset();
        const std::string tsha = ntab ? crypto::sha256(tframe) : std::string();
        const uint64_t digest = chain5(prev, body, sbody, tsha);
        wire += segment5_of(kind, body, payload, sbody, spayload, splice, ntab, tsha, digest);
        wire += tframe;
        prev = digest;
        if (ntab) tdict = tbody.size() >= kDictBytes ? tbody.substr(tbody.size() - kDictBytes) : tail(tdict + tbody, kDictBytes);
      } else {
        const uint64_t digest = chain4(prev, body, sbody);
        wire += segment4_of(kind, body, payload, sbody, spayload, splice, digest);
        prev = digest;
      }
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
        {"statements", std::to_string(sz.statements)},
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
  void know(KB& k, const SourceIn& in, const std::string& commit, long time, std::vector<std::string>& keys) const {
    if (!in.prepared) {
      if (in.known_ok && opt.version >= 4) add_record(k, in.known, commit, time);
      else if (KRec r; krec_of_text(opt.version >= 4 ? in.table : in.record, r)) add_record(k, r, commit, time);
      if (opt.version >= 4 && in.keys_ok) keys.insert(keys.end(), in.keys.begin(), in.keys.end());
      else if (opt.version >= 4) for (auto& x : text_keys(in.record)) keys.push_back(std::move(x));
      return;
    }
    if (in.known_ok) add_record(k, in.known, commit, time);
    keys.insert(keys.end(), in.keys.begin(), in.keys.end());
  }
  // What know reads, read ahead (in a kernel: it reads only the version's own bytes): its table (its record before format 4)
  // as a typed record, unless making the table gave it already.
  void prepare(SourceIn& in) const {
    if (!in.known_ok || opt.version < 4) in.known_ok = krec_of_text(opt.version >= 4 ? in.table : in.record, in.known);
    if (opt.version >= 4 && !in.keys_ok) in.keys = text_keys(in.record);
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
    // One pipelined launch: each version's source item and statement table, the sizes its records would have had as JSON, and
    // what the stream makes of its item, made in parallel; the knowledge, the ledger and the stream take them in order as
    // they are done (the knowledge grows from one version while the next ones are analyzed).
    std::vector<std::string> keys(group.size());
    std::vector<Stream::Ready> rs(group.size());
    std::vector<SourceIn> ins(group.size());
    const size_t n0 = open_n;
    auto analyze = [&](size_t b, size_t e) {
      for (size_t i = b; i < e; i++) {
        SourceIn k = source_in(*group[i], opt);
        prepare(k);
        keys[i] = key_of(k.item.ops[0], ordinal, n0 + i);
        rs[i] = out.ready(keys[i], k.item);
        ins[i] = std::move(k);
      }
    };
    actor::ordered_for(group.size(), 1, analyze, [&](size_t i) {
      const mm::Version& v = *group[i];
      sz.raw += v.has_source ? v.source.size() : 0;
      sz.records += ins[i].record.size();
      sz.statements += ins[i].statements;
      led.at[kb.seq + 1] = {ordinal, (int64_t)(open_n + i), &v.source, v.has_source};
      know(kb, ins[i], v.commit, (long)v.time, open_keys);
      led.grow(kb);
      if (!out.nb.has(keys[i])) out.put_ready(keys[i], std::move(ins[i].item), std::move(rs[i]));
      ins[i] = SourceIn();  // taken: its tables, record and item are dropped as the next ones are made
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
        for (const char* sec : {"claims", "decisions", "caveats", "removed"}) sz.statements += j.at(sec).a.size();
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
    }
  }
  // A whole state to grow from (a program read back to resume it).
  void take(State full) {
    src_names.clear();
    caps_total = 0;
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
  // that commit's state (its source keyed one past the commit). The history is left as it is. The hypothesis's time, as
  // the reasoner's counterfactual gives it: a day after the latest version.
  void branch(const std::string& name, mm::Version hyp) {
    long t = 0;
    for (auto& kv : kb.vers) for (auto& ver : kv.second) t = std::max(t, ver.time);
    hyp.commit = "hypothesis";
    hyp.time = t + 86400;
    Collect out;  // the hypothesis's source and the network reasoned on the fork (the earlier sources stay in st)
    State& next = out.next;
    SourceIn ci = source_in(hyp, opt);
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
// The last program rebuilt: its bytes, its segments' ops, and the fuses and kernels rebuilt. Published whole (actor::Latest:
// no lock), so a reader takes its ops while another thread rebuilds another program.
struct Rebuilt { std::string wire; std::vector<std::vector<Ins>> ops; size_t fuses = 0, kernels = 0, apart = 0; };
actor::Latest<Rebuilt> g_last_compact;
// The last program rebuilt, when it is this one: its ops taken into c (nothing rebuilt).
bool rebuilt_cached(Container& c, const std::string& w) {
  return g_last_compact.read([&](const Rebuilt* l) {
    if (!l || l->wire != w || l->ops.size() != c.segs.size() || l->apart != c.apart) return false;
    for (size_t k = 0; k < c.segs.size(); k++)
      if (c.segs[k].derived) { c.segs[k].stored = std::move(c.segs[k].ops); c.segs[k].ops = l->ops[k]; }
    c.rebuilt_fuses = l->fuses;
    c.rebuilt_kernels = l->kernels;
    return true;
  });
}
// Whether ops without the items a reader rebuilds (on prev: its n items, the r-th one's key key_at(r)) are exactly the
// first m of stored: the same as elided_ops(prev, ops) == stored[0, m), without copying them.
template <class K> bool elided_equal(size_t n, K key_at, const std::vector<Ins>& ops, const std::vector<Ins>& stored, size_t m) {
  size_t w = 0;
  for (auto [a, b] : elided_runs(n, key_at, ops))
    for (size_t k = a; k < b; k++, w++) if (w >= m || !(ops[k] == stored[w])) return false;
  return w == m;
}
// The items with keys starting with p (a run of the map) erased.
void erase_prefix(State& st, const char* p) {
  const size_t n = strlen(p);
  auto a = st.lower_bound(p), b = a;
  while (b != st.end() && b->first.compare(0, n, p) == 0) ++b;
  st.erase(a, b);
}
// Every item's digest (sorted), the items hashed in one fused launch (each reads only its own ops).
Digests state_digests(const State& x) {
  std::vector<const std::pair<const std::string, Item>*> items;
  items.reserve(x.size());
  for (auto& kv : x) items.push_back(&kv);
  const std::vector<Dig> ds = actor::parallel_map<Dig>(items.size(), 256, [&](size_t i) { return dig_of(items[i]->second); });
  Digests d;
  for (size_t i = 0; i < items.size(); i++) d.push_sorted(items[i]->first, ds[i]);
  return d;
}
// A segment's rebuilt ops' digest, computed by a helper actor while the next segment is rebuilt: its ops are only read
// (by it and by the replay) until it is joined.
struct DigestJob {
  const std::vector<Ins>* ops = nullptr;
  int version = 0;
  uint64_t* out = nullptr;
  void operator()(size_t, size_t) const { *out = ops_digest(*ops, version); }
};
// A program's derived ops rebuilt a segment at a time (rebuild): each segment's stored ops applied to the state before it,
// its kernels set from the options and its fuses from the passes (observe at a commit, still_valid on a branch, as the
// compiler does); its ops are then the diff, and must have the count and digest it stores, and the ops it stores must be
// exactly them without the fuses and kernels. A step applies the segment in place and diffs as the compiler does, by the
// items' digests (the state before it is not copied: only its digests and the items that changed are kept), and gives the
// segment's view, so a replay applies and views every segment once (fused with the rebuild). The digests of the segments'
// ops are checked by helper actors meanwhile, and joined by finish(), which keeps the program rebuilt (the last one).
struct Underive {
  Container& c;
  const std::string& w;
  std::string first;  // the program's options (every segment's)
  std::vector<Item> kernels;
  size_t fuses = 0, kerns = 0, done = 0;
  std::vector<uint64_t> digests;
  std::vector<std::unique_ptr<actor::Background<DigestJob>>> jobs;
  Underive(Container& c_, const std::string& w_) : c(c_), w(w_) {}
  ~Underive() { jobs.clear(); }  // joined before the segments they read go
  static std::string bad(size_t k) { return "segment " + std::to_string(k + 1) + ": its ops rebuilt (its fused hot paths and kernels) are not the ones its digest names"; }
  bool begin(std::string& why) {
    first = c.segs.empty() ? std::string() : c.segs[0].ops.back().s[0];
    Opt o;
    if (!opts_of(first, o)) { why = "a derived segment's options are not readable: " + first; return false; }
    if (o.kernels) kernels = kernel_items();
    digests.assign(c.segs.size(), 0);
    jobs.resize(c.segs.size());
    return true;
  }
  bool opts_ok(size_t k, std::string& why) const {
    if (c.segs[k].ops.back().s[0] == first) return true;
    why = "segment " + std::to_string(k + 1) + ": its options differ from the program's";
    return false;
  }
  // The digests of segments [0, k) joined: false (why: the first) when one is not the one its segment names.
  bool joined(size_t k, std::string& why) {
    for (size_t j = 0; j < k && j < jobs.size(); j++) {
      if (!jobs[j]) continue;
      jobs[j]->join();
      if (hex16(digests[j]) != c.segs[j].stored.back().s[1]) { why = bad(j); return false; }
    }
    return true;
  }
  bool fail(size_t k, std::string& why) {  // a failure at segment k: an earlier segment's digest failure first
    std::string first_bad;
    if (!joined(k, first_bad)) why = first_bad;
    return false;
  }
  // Segment k with ordinal ord on st, the state before it (a branch's: a copy of its base commit's), whose digests are a:
  // st becomes its state, v its view and nb its digests. hebb: a commit's passes (null: a branch keeps its base's fuses
  // that still hold). Its ops become the ones rebuilt, the ops it stores kept in stored.
  bool step(size_t k, State& st, const Digests& a, int64_t ord, Hebb* hebb, View& v, Digests& nb, std::string& why) {
    Seg& s = c.segs[k];
    std::map<std::string, Item> had_items;  // the fuses before it (the passes compare with them)
    for (auto it = st.lower_bound("CF\t"); it != st.end() && it->first.compare(0, 3, "CF\t") == 0; ++it) had_items.emplace_hint(had_items.end(), *it);
    std::map<std::string, const Item*> had;
    for (auto& kv : had_items) had.emplace_hint(had.end(), kv.first, &kv.second);
    Ins d = std::move(s.ops.back());
    s.ops.pop_back();
    std::vector<std::string> mod;
    const bool applied = apply(st, s.ops, 1, ord, why, c.codec, &mod);
    s.ops.push_back(std::move(d));
    if (!applied) { why = "segment " + std::to_string(k + 1) + ": " + why; return fail(k, why); }
    erase_prefix(st, "2K\t");
    erase_prefix(st, "CF\t");
    for (auto& kr : kernels) st.emplace(key_of(kr.ops[0], 0, 0), kr);
    v = view_of(st);
    set_fuses(st, hebb ? observe(*hebb, v, had) : still_valid(v, had));
    // The view with its fuses: the lanes' fused paths (nothing else in it reads a fuse).
    v.fuses = fuses_of(st);
    for (auto& l : v.lanes) { auto f = v.fuses.find("CF\t0\t" + l.mid + "\t" + l.circuit); l.fuse = f == v.fuses.end() ? nullptr : f->second; }
    // Its digests, in one walk: the last ones' rows, but the items the segment touched or added, its fuses and its kernels
    // hashed again; those that changed or are new (by their digests, as the compiler's diff tells them) copied for the diff.
    std::sort(mod.begin(), mod.end());
    State changed;
    nb = Digests();
    {
      size_t i = 0, m = 0;
      for (auto& kv : st) {
        const std::string& key = kv.first;
        while (i < a.size() && a.key(i) < key) i++;
        while (m < mod.size() && mod[m] < key) m++;
        const bool in_a = i < a.size() && a.key(i) == key;
        // A row kept: an item the segment did not touch (a kernel too: the same item set again), or a fuse as it was.
        bool kept = in_a && !(m < mod.size() && mod[m] == key);
        if (kept && key.compare(0, 3, "CF\t") == 0) { auto h = had_items.find(key); kept = h != had_items.end() && h->second.ops == kv.second.ops; }
        if (kept) { nb.push_from(a, i); continue; }
        const Dig dg = dig_of(kv.second);
        nb.push_sorted(key, dg);
        if (!in_a || !a.same(i, dg)) changed.emplace_hint(changed.end(), key, kv.second);
      }
    }
    std::vector<Ins> full = {s.ops[0]};
    diff_into(full, a, nb, changed, c.codec.tables);
    if ((int64_t)ops_count(full, c.version) != s.ops.back().n[0] ||
        !elided_equal(a.size(), [&](size_t r) { return a.key(r); }, full, s.ops, s.ops.size() - 1)) { why = bad(k); return fail(k, why); }
    for (auto& y : full) { fuses += y.op == SYN_FUSE; kerns += y.op == RM_KERNEL; }
    s.stored = std::move(s.ops);
    s.ops = std::move(full);
    jobs[k] = std::make_unique<actor::Background<DigestJob>>(1, 1, DigestJob{&s.ops, c.version, &digests[k]});
    done = k + 1;
    return true;
  }
  // Every digest joined and checked; the program kept as the last one rebuilt.
  bool finish(std::string& why) {
    if (!joined(c.segs.size(), why)) return false;
    jobs.clear();
    std::vector<std::vector<Ins>> ops(c.segs.size());
    for (size_t k = 0; k < c.segs.size(); k++) ops[k] = c.segs[k].ops;
    g_last_compact.publish(new Rebuilt{w, std::move(ops), fuses, kerns, c.apart});
    c.rebuilt_fuses = fuses;
    c.rebuilt_kernels = kerns;
    return true;
  }
  void undo() {  // a failure: the segments rebuilt so far hold their stored ops again
    jobs.clear();
    for (size_t k = 0; k < done; k++) if (!c.segs[k].stored.empty()) { c.segs[k].ops = std::move(c.segs[k].stored); c.segs[k].stored.clear(); }
  }
};
// A whole program's derived ops rebuilt (the last program rebuilt is kept).
bool underive_compact(Container& c, const std::string& w, std::string& why) {
  if (rebuilt_cached(c, w)) return true;
  Underive U(c, w);
  if (!U.begin(why)) return false;
  std::set<int64_t> bases;
  for (auto& s : c.segs) if (s.kind == SEG_BRANCH && s.ops[0].op == SYN_BRANCH_FORK) bases.insert(s.ops[0].n[0]);
  std::map<int64_t, State> at;  // states that branches start from
  if (bases.count(0)) at[0] = State();
  State st;
  Digests dg;  // st's
  Hebb hebb;
  for (size_t k = 0; k < c.segs.size(); k++) {
    const Seg& s = c.segs[k];
    const std::string n = "segment " + std::to_string(k + 1);
    if (!U.opts_ok(k, why)) { U.undo(); return false; }
    const Ins& h = s.ops[0];
    View v;
    Digests nb;
    if (s.kind == SEG_COMMIT) {
      if (h.op != DIFF_BASE) { why = n + ": a commit segment starts with DIFF_BASE"; U.undo(); return false; }
      const int64_t ord = h.n[1];
      if (!U.step(k, st, dg, ord, &hebb, v, nb, why)) { U.undo(); return false; }
      dg = std::move(nb);
      if (bases.count(ord)) at[ord] = st;
    } else {
      if (h.op != SYN_BRANCH_FORK) { why = n + ": a branch segment starts with SYN_BRANCH_FORK"; U.undo(); return false; }
      auto b = at.find(h.n[0]);
      if (b == at.end()) { why = n + ": its base commit " + std::to_string(h.n[0]) + " is not one before it"; U.undo(); return false; }
      State fs = b->second;
      if (!U.step(k, fs, state_digests(b->second), h.n[0] + 1, nullptr, v, nb, why)) { U.undo(); return false; }
    }
  }
  if (!U.finish(why)) { U.undo(); return false; }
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
// tables (format 5): false passes its statement tables over (a run reads none of them).
template <class F>
bool replay(const std::string& wire, Replay& R, std::string& why, F on_state, bool tables = true) {
  R = Replay();
  if (!unframe(wire, R.c, why, false, true, nullptr, false, tables)) return false;
  // A program that rebuilds its derived ops is rebuilt here, fused with its replay: each segment applied and viewed once
  // (its fuses are the passes' by construction, so the replay's check of them is the rebuild's), its digest checked by a
  // helper actor meanwhile. The last program rebuilt is taken as it is.
  std::unique_ptr<Underive> U;
  Digests main_dg;  // R.st's, when it is rebuilt here
  if (R.c.derived_segments && !rebuilt_cached(R.c, wire)) {
    U = std::make_unique<Underive>(R.c, wire);
    if (!U->begin(why)) return false;
  }
  std::set<int64_t> bases;
  for (auto& s : R.c.segs) if (s.kind == SEG_BRANCH && !s.ops.empty() && s.ops[0].op == SYN_BRANCH_FORK) bases.insert(s.ops[0].n[0]);
  std::map<int64_t, State> at;  // states that branches start from
  if (bases.count(0)) at[0] = State();
  for (size_t k = 0; k < R.c.segs.size(); k++) {
    const Seg& s = R.c.segs[k];
    const std::string n = "segment " + std::to_string(k + 1);
    if (s.ops.empty()) { why = n + ": no head"; return false; }
    if (U && !U->opts_ok(k, why)) return false;
    const Ins& h = s.ops[0];
    if (s.kind == SEG_COMMIT) {
      if (h.op != DIFF_BASE) { why = n + ": a commit segment starts with DIFF_BASE"; return false; }
      if (h.n[1] != R.ordinal + 1) { why = n + ": commit " + std::to_string(h.n[1]) + " follows commit " + std::to_string(R.ordinal); return false; }
      if (h.s[0] != R.last_commit) { why = n + ": its parent is " + (h.s[0].empty() ? "none" : h.s[0]) + ", not the previous commit " + (R.last_commit.empty() ? "(none)" : R.last_commit); return false; }
      if (U) {
        const int64_t ord = h.n[1];
        const std::string commit = h.s[1];
        View v;
        Digests nb;
        if (!U->step(k, R.st, main_dg, ord, &R.hebb, v, nb, why)) return false;
        main_dg = std::move(nb);
        R.ordinal = ord;
        R.last_commit = commit;
        R.commits.push_back(commit);
        R.fuse_checks++;
        if (bases.count(R.ordinal)) at[R.ordinal] = R.st;
        if (!on_state(R.c.segs[k], R.st, v, false)) return false;
        continue;
      }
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
      if (U) {
        State fs = b->second;
        View v;
        Digests nb;
        if (!U->step(k, fs, state_digests(b->second), b->first + 1, nullptr, v, nb, why)) return false;
        if (!on_state(R.c.segs[k], fs, v, true)) return false;
        continue;
      }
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
  return !U || U->finish(why);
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
    if (!is_register(h)) { why = "its sources have 1.x heads, without registers (format 3 or before): it has no statement tables"; return false; }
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
    if (!is_register(h)) { why = "its sources have 1.x heads, without registers (format 3 or before): it has no statement tables"; return false; }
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
bool load_sources(const std::string& wire, State& srcs, std::string& why, bool tables = true) {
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
  return unframe(wire, c, why, false, false, &each, true, tables);
}
// Resumes growing an existing program: replays it (no reasoning is redone for its commits), checks that its commits are
// the first of the branch's, rebuilds the knowledge from their records, then adds the rest with the options it was compiled
// with. The branch's versions are streamed a commit at a time. Branch segments stay where they are. With `tables`, the
// knowledge is rebuilt from the program's own statement tables, without text, and every commit `each` gives is new.
bool resume_impl(Grower& g, const std::string& wire, const mm::Each& each, const Opt& opt, size_t& added, std::string& why, bool tables) {
  Replay R;
  if (!replay(wire, R, why, [](const Seg&, const State&, const View&, bool) { return true; })) return false;
  if (R.c.apart) { why = "the program is its circuits without its statement tables (format 5 keeps them in frames of their own): it grows only with them"; return false; }
  // It grows with the codec it was written with (a version 1 or 2 program's, its profile's): options asked for that
  // differ are refused.
  const Codec want = effective_codec(opt.codec), had = R.c.codec;
  if ((opt.codec.single >= 0 && want.single != had.single) || (opt.codec.frames >= 0 && want.frames != had.frames) ||
      (opt.codec.rebuild >= 0 && want.rebuild != had.rebuild) || (opt.codec.tables >= 0 && want.tables != had.tables)) {
    why = "the program was written with " + codec_json(had) + ": it grows only with the options it was written with";
    return false;
  }
  g = Grower();
  g.opt = opt_of(R.st, opt);
  g.opt.profile = R.c.profile;
  g.opt.version = R.c.version;  // a format 3 program grows with 1.x's source heads
  g.opt.deflate = R.c.flags & F_DEFLATE;
  g.codec = had;
  g.w.codec = had;
  g.elide = had.rebuild;  // a version 1 or 2 program grows as it was written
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
  g.wt.codec = had;  // format 5: its tables frames' own
  for (size_t i = 0; i < R.c.tpool.size(); i++)  // a string the circuits and the tables both took: its first slot, as the writer kept it
    if (!g.wt.slot.count(R.c.tpool[i])) g.wt.slot.set(R.c.tpool[i], (uint32_t)i);
  g.wt.n = R.c.tpool.size();
  g.wtc = R.c.tcols;  // format 6: the tables' columns as its frames met them
  for (auto& s : R.c.segs) {
    g.dict = tail(g.dict + s.body, kDictBytes);
    g.sdict = tail(g.sdict + s.sbody, kDictBytes);
    g.tdict = tail(g.tdict + s.tbody, kDictBytes);
    for (auto& x : s.ops) g.op_counts[def_of(x.op)->name]++;
  }
  g.rebuilt_fuses = R.c.rebuilt_fuses;
  g.rebuilt_kernels = R.c.rebuilt_kernels;
  g.prev = R.c.segs.empty() ? fnv(wire.substr(0, 12)) : R.c.segs.back().digest;
  if (tables && !knowledge_from_tables(R.st, g, why)) return false;
  g.take(std::move(R.st));
  g.hebb = std::move(R.hebb);
  g.ordinal = R.ordinal;
  g.last_commit = R.last_commit;
  for (auto& s : R.c.segs) g.branches += s.kind == SEG_BRANCH;
  R.c = Container();
  auto num = [&](const std::string& k) { auto it = g.metas_st.find("0M\t" + k); return it == g.metas_st.end() ? 0ULL : (uint64_t)atoll(it->second.ops[0].s[1].c_str()); };
  g.sz.raw = num("raw_source_bytes"); g.sz.records = num("record_bytes"); g.sz.statements = num("statements");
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
      std::vector<SourceIn> ins = actor::parallel_map<SourceIn>(vs.size(), 1, [&](size_t i) {
        SourceIn c;
        c.record = vs[i].record.empty() && vs[i].has_source ? analyze_impl(vs[i].source, vs[i].ref) : vs[i].record;
        if (g.opt.version >= 4) c.table = statement_table(c.record, hash_hex(g.opt.version), g.opt.version >= 7, &c.known, &c.known_ok, &c.keys, &c.keys_ok);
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
struct SourceX { std::string key; SourceHead r; std::vector<Ins> body; };
// Every source of a state: its head and its body (its blades).
std::vector<SourceX> expand(const State& st) {
  std::vector<const std::pair<const std::string, Item>*> cs;
  for (auto it = st.lower_bound("4C\t"); it != st.end() && it->first.compare(0, 3, "4C\t") == 0; ++it) cs.push_back(&*it);
  return actor::parallel_map<SourceX>(cs.size(), 1, [&](size_t i) {
    SourceX c;
    c.key = cs[i]->first;
    read_source(cs[i]->second, c.r, c.body);
    return c;
  });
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
    if (drop ? !(m.frame.empty() && mm::is_hex40(m.id)) : rec::sha1_hex(ir_text(m)) != m.id)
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
std::vector<SomaTask> tasks_of(const std::vector<SourceX>& xs, const State& st, std::vector<std::string>& problems, const Caps& compiled, bool drop = false) {
  std::vector<SomaTask> ts;
  for (auto& x : xs) {
    const Ins& h = st.at(x.key).ops[0];
    SomaTask t;
    t.workspace = x.r.workspace; t.reg_id = x.r.reg_id; t.order = atoll(x.key.substr(3, 8).c_str()) * 1000000 + atoll(x.key.substr(11, 6).c_str());
    rec::MV mv;
    for (auto& b : x.body) {
      if (b.op == BASIS) { mv.basis.assign(1, "e0"); for (int64_t i = 0; i < b.n[0]; i++) mv.basis.push_back(b.s[(size_t)i]); }
      else if (b.op == BLADE_ADD) { rec::Term tm; tm.mask = (uint64_t)b.n[0]; tm.c.m = b.n[1]; tm.c.e = (int32_t)b.n[2]; mv.terms.push_back(tm); t.terms.push_back({tm.mask, dec_value(tm.c)}); }
    }
    const SourceParams p = source_params(mv, compiled);
    t.n_raw = p.n_raw; t.alpha = p.alpha;
    if (h.n[2] != p.n_raw || h.n[3] != p.n_eff || h.n[4] != p.alpha || h.n[5] != p.routing) problems.push_back("register " + x.r.reg_id + ": its parameters are not the ones its multivector gives");
    ts.push_back(std::move(t));
  }
  // Meaning groups: one blade over e0 and the group's entities, its coefficient the group's corroboration.
  for (auto& g : groups_of(st, problems, drop)) {
    SomaTask t;
    t.meaning = true;
    t.workspace = g.workspace; t.reg_id = g.mid; t.order = g.order;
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
  const bool ok = replay(wire, P, why, [&](const Seg& s, const State& st, const View& v, bool branch) {  // its passes read no statement table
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
  }, false);
  if (!ok) return R;
  R.fuse_checks = P.fuse_checks;
  R.head_view = hv;
  // The head's somata in the QPU space (or classically): sources and meanings dispatched in chunks under the memory cap.
  std::vector<SourceX> xs = expand(head);
  Caps compiled = caps;
  auto mq = head.find("0M\tmax_dense_qubits");
  if (mq != head.end()) compiled.max_dense_qubits = atoi(mq->second.ops[0].s[1].c_str());
  std::vector<SomaTask> ts = tasks_of(xs, head, R.problems, compiled, P.c.codec.frames == FR_DROP);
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
bool shape_of(const std::string& wire, Shape& s, std::string& why, bool tables = true) {
  Replay R;
  if (!replay(wire, R, why, [&](const Seg& g, const State&, const View&, bool branch) { (branch ? s.branches : s.commits)++; s.segment_bytes.push_back(g.bytes); return true; }, tables)) return false;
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
  s.sources = g.caps_total;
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
  const size_t raw = (size_t)atoll(meta_of(s.st, "raw_source_bytes").c_str()), recs = (size_t)atoll(meta_of(s.st, "record_bytes").c_str());
  const size_t somata = s.sources + s.entities + s.meanings;
  const size_t stmts = (size_t)atoll(meta_of(s.st, "statements").c_str());
  std::string segs = "[";
  for (size_t i = 0; i < s.segment_bytes.size(); i++) segs += (i ? "," : "") + std::to_string(s.segment_bytes[i]);
  std::string ops = "{";
  for (auto& kv : s.ops) ops += (ops.size() > 1 ? "," : "") + jquote(kv.first) + ":" + std::to_string(kv.second);
  std::string o = "{\"profile\":" + jquote(profile_name(s.c.profile)) + ",\"raw_source_bytes\":" + std::to_string(raw) + ",\"synaptic_bytes\":" + std::to_string(wire.size()) +
                  ",\"ratio_vs_raw\":" + (raw ? ratio((double)wire.size() / raw) : "null") + ",\"record_bytes\":" + std::to_string(recs) +
                  ",\"savings_vs_records_pct\":" + (recs ? pct(100.0 * (1.0 - (double)wire.size() / recs)) : "null") + ",\"meaning_group_count\":" + std::to_string(s.meanings) +
                  ",\"witness_count\":" + std::to_string(s.witnesses) + ",\"soma_count\":" + std::to_string(somata) +
                  ",\"somata\":{\"sources\":" + std::to_string(s.sources) + ",\"meanings\":" + std::to_string(s.meanings) + ",\"entities\":" + std::to_string(s.entities) + "}" +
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
                  ",\"answers\":" + std::to_string(s.answers) +
                  ",\"format_version\":" + std::to_string(s.c.version) + ",\"derived_segments\":" + std::to_string(s.c.derived_segments) + ",\"circuit_refs\":" + std::to_string(s.c.circuit_refs) + ",\"implied_blades\":" + std::to_string(s.c.implied_blades) + ",\"dictionary_entries\":" + std::to_string(s.c.pool.size()) + ",\"register_sets\":" + std::to_string(s.c.sets) + ",\"deflate\":" + (s.c.flags & F_DEFLATE ? "true" : "false") +
                  ",\"digest\":\"" + hex16(s.c.segs.empty() ? 0 : s.c.segs.back().digest) + "\",\"ops\":" + ops + "}" +
                  ",\"codec\":" + codec_json(s.c.codec) + ",\"raw_bytes\":" + std::to_string(raw) + ",\"program_bytes\":" + std::to_string(wire.size()) +
                  ",\"records\":{\"meaning_groups\":" + std::to_string(s.c.groups) + ",\"single_witness\":" + std::to_string(s.c.singles) + "}" +
                  ",\"meanings_by_witnesses\":{\"single\":" + std::to_string(s.single_witness) + ",\"multi\":" + std::to_string(s.restated) + "}" +
                  ",\"implied_lanes\":" + std::to_string(s.c.implied_lanes) + ",\"interned_lists\":" + std::to_string(s.c.lists.v.size()) + ",\"list_refs\":" + std::to_string(s.c.list_refs) +
                  ",\"inline_strings\":" + std::to_string(s.c.inlined) + ",\"rebuilt\":{\"fuses\":" + std::to_string(s.c.rebuilt_fuses) + ",\"kernels\":" + std::to_string(s.c.rebuilt_kernels) + "}";
  // Format 5: the statement tables' frames and the circuits' bytes (the program without them).
  Split sp;
  std::string spwhy;
  if (split_of(wire, sp, spwhy) && sp.version >= 5)
    o += ",\"tables\":{\"segments\":" + std::to_string(sp.named) + ",\"frames\":" + std::to_string(sp.frames) + ",\"bytes\":" + std::to_string(sp.tbytes) +
         ",\"here\":" + (sp.frames == sp.named ? "true" : "false") +
         // Format 6: the entries its tables frames read, those that are a witness, and their members the witnesses gave or not.
         (sp.version >= 6 && sp.frames == sp.named ? ",\"entries\":" + std::to_string(s.c.tstats.entries) + ",\"witnessed\":" + std::to_string(s.c.tstats.witnessed) +
                                                         ",\"from_witnesses\":" + std::to_string(s.c.tstats.hits) + ",\"written\":" + std::to_string(s.c.tstats.misses) : std::string()) +
         "},\"circuits_bytes\":" + std::to_string(wire.size() - sp.tbytes);
  if (r) {
    o += ",\"n_eff\":" + hist(r->neff) + ",\"alpha_eff\":" + hist(r->alpha) + ",\"tiers\":" + hist(r->tiers) + ",\"f64_escalations\":" + std::to_string(r->f64) +
         ",\"routing\":{\"dense\":" + std::to_string(r->dispatch.dense) + ",\"sparse\":" + std::to_string(r->dispatch.sparse) + ",\"forced\":" + std::to_string(r->dispatch.forced) + "}" +
         ",\"dispatched\":{\"sources\":" + std::to_string(r->dispatch.sources) + ",\"meanings\":" + std::to_string(r->dispatch.meanings) + "}" +
         ",\"chunks\":" + std::to_string(r->dispatch.chunks) + ",\"cpu_fallback\":" + std::to_string(r->dispatch.fallback) + ",\"peak_bytes\":" + std::to_string(r->dispatch.peak_bytes) + ",\"max_pipeline_bytes\":" + std::to_string(r->dispatch.cap_bytes);
  }
  return o + "}";
}
std::string envelope(const std::string& wire, const std::string& tel, int profile) {
  return "{\"format\":\"meaning-synprog\",\"version\":" + std::to_string(wire.size() > 4 ? (int)(unsigned char)wire[4] : kVersion) + ",\"profile\":" + jquote(profile_name(profile)) + ",\"encoding\":\"base64\",\"bytes\":" +
         std::to_string(wire.size()) + ",\"digest\":\"" + hex16(program_digest(wire)) + "\",\"telemetry\":" + tel + ",\"program\":\"" + rec::b64(wire) + "\"}";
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
    if (j.at("program").t != 's' || !rec::unb64(j.at("program").s, wire)) { why = "the envelope's program is not base64"; return false; }
    if ((size_t)j.at("bytes").d != wire.size()) { why = "truncated synaptic program (the envelope says " + jstr(j.at("bytes")) + " bytes, its program has " + std::to_string(wire.size()) + ")"; return false; }
    return true;
  }
  std::string t;
  for (char c : in) if (!isspace((unsigned char)c)) t += c;
  if (!t.empty() && rec::unb64(t, wire) && wire.compare(0, 4, "SYNP") == 0) return true;
  why = "not a synaptic micro-program (want .synprog bytes, their base64, or a JSON envelope)";
  return false;
}
Opt options_of(const J& j) {
  Opt o;
  if (j.at("profile").t == 's' && j.at("profile").s != "synaptic-compact" && j.at("profile").s != "compact" && !j.at("profile").s.empty())
    o.error = j.at("profile").s == "lossless-full" ? "the lossless-full profile was removed in 2.x (it kept the sources' text): programs are synaptic-compact"
                                                   : "profile is synaptic-compact";
  if (j.at("deflate").t == 'b') o.deflate = j.at("deflate").d != 0;
  if (j.at("answers").t == 'b') o.answers = j.at("answers").d != 0;
  if (j.at("kernels").t == 'b') o.kernels = j.at("kernels").d != 0;
  if (j.at("whatif").t == 'b') o.whatif = j.at("whatif").d != 0;
  if (j.at("threshold").t == 'd') o.threshold = j.at("threshold").d;
  if (j.at("roots").t == 'd') o.roots = (size_t)j.at("roots").d;
  if (j.at("max_dense_qubits").t == 'd') o.caps.max_dense_qubits = std::max(2, std::min(24, (int)j.at("max_dense_qubits").d));
  if (j.at("max_pipeline_bytes").t == 'd') o.caps.max_pipeline_bytes = (uint64_t)std::max(4096.0, j.at("max_pipeline_bytes").d);
  // The codec (format 3): each option by name, or its default.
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
  g.w.codec = g.ws.codec = g.wt.codec = codec;
  g.wire = header(c.profile, flags, c.version, codec.bits());
  g.prev = fnv(g.wire);
  return g;
}
bool reencode(const std::string& wire, std::string& out, std::string& why) {
  Container c;
  if (!unframe(wire, c, why)) return false;
  if (c.apart) { why = "the program is its circuits without its statement tables: it is written again only whole"; return false; }
  Grower g = framer(c, c.flags, c.codec);
  for (auto& s : c.segs) g.emit(s.kind, stored_ops(s));
  out = g.wire;
  return true;
}

// ---------------------------------------------------------------- assembly (.syna): a program as text
// A program's assembly is its header and each segment's ops as the segment stores them, one op per line, every operand in
// full:
//   ; comment
//   .program format=6 profile=synaptic-compact deflate=true single_witness=… frames=… derived=… tables=…
//   .segment commit                     (or branch)
//     DIFF_BASE "" "48626e4d…" 1797077289 1
//     GROUP_INIT meaning "…" …           (a kinded op names its kind: source, entity, meaning, register; body, ref; lane, path)
//       BLADE_ADD 1 e["Checkout Service"]^e["Payment Gateway"]   (an item's body ops indented under its head)
//       STMTS {"claims":[…],…}           (a statement table: its JSON to the end of the line, or a quoted string)
// Operands follow the op's schema: a string quoted as JSON, a number in decimal, a list as ["…",…]. They are the ops' own
// values, not the wire's deltas, pool slots or implied records: assembling the text writes them through the program's own
// writer (the codec in .program), so a program's assembly gives back its bytes exactly, and the program assembled is read
// and checked as any program is (a hand-edited op is refused for what the reader refuses).
// Blades are named: a source's and a meaning's multivector (elliptic, Cl(n,0)) is written as its terms, each a decimal times
// a blade of the item's basis vectors (below), and the assembler checks the multivector's geometry at each line.
namespace asmx {
// An operand's place in an Ins: 0 a string, 1 a number, 2 a list (its count among the numbers, its strings among the
// strings), 3 the op's bytes.
int operand_class(char c) {
  switch (c) {
    case 's': case 'x': case 'G': case 'C': case 'P': case 'h': case '8': case 'D': case 'c': return 0;
    case 'L': case 'E': return 2;
    case 'R': return 3;
    default: return 1;
  }
}
const char* kind_name(uint8_t op, int64_t k) {
  if (op == GROUP_INIT) return k == G_SOURCE ? "source" : k == G_ENTITY ? "entity" : k == G_MEANING ? "meaning" : k == G_REGISTER ? "register" : nullptr;
  if (op == WITNESS_APPEND) return k == W_BODY ? "body" : k == W_REF ? "ref" : nullptr;
  if (op == SYN_FUSE) return k == F_LANE ? "lane" : k == F_PATH ? "path" : nullptr;
  return nullptr;
}
bool kind_of(uint8_t op, const std::string& name, int64_t& k) {
  for (int64_t c : {0, 1, 2, 5})  // every kind's value (GROUP_INIT's; WITNESS_APPEND's and SYN_FUSE's are 0 and 1)
    if (const char* n = kind_name(op, c)) if (name == n) { k = c; return true; }
  return false;
}
// A statement table on its line: its JSON as it is when it is one line of JSON text, else quoted.
std::string bytes_text(const std::string& b) {
  const bool raw = !b.empty() && (b[0] == '{' || b[0] == '[') && b.find_first_of("\r\n") == std::string::npos;
  return raw ? b : jquote(b);
}
bool line_of(const Ins& x, std::string& o, std::string& why) {
  const OpDef* d = def_of(x.op);
  if (!d) { why = "unknown op 0x" + hex16(x.op).substr(14); return false; }
  o += d->name;
  size_t si = 0, ni = 0;
  bool bytes = false;
  auto walk = [&](const char* p) {
    for (; *p; p++) {
      switch (operand_class(*p)) {
        case 0: if (si >= x.s.size()) return false; o += ' '; o += jquote(x.s[si++]); break;
        case 1: if (ni >= x.n.size()) return false; o += ' '; o += std::to_string(x.n[ni++]); break;
        case 2: {
          if (ni >= x.n.size()) return false;
          const int64_t k = x.n[ni++];
          if (k < 0 || si + (size_t)k > x.s.size()) return false;
          o += " [";
          for (int64_t j = 0; j < k; j++) { if (j) o += ','; o += jquote(x.s[si++]); }
          o += ']';
          break;
        }
        default: o += ' '; o += bytes_text(x.b); bytes = true;
      }
    }
    return true;
  };
  bool ok;
  if (kinded(x.op)) {
    const char* ks = x.n.empty() ? nullptr : kind_schema(x.op, x.n[0]);
    if (ks) { const char* kn = kind_name(x.op, x.n[0]); o += ' '; o += kn ? kn : std::to_string(x.n[0]); ni = 1; }
    ok = ks && walk(ks);
  } else ok = walk(d->schema);
  if (!ok || si != x.s.size() || ni != x.n.size() || (!bytes && !x.b.empty())) { why = std::string(d->name) + ": its operands are not its schema's"; return false; }
  return true;
}
// ---- named blades
// A blade in an item with a basis (a source: its BASIS; a meaning: its entities, on wires 1 to k) is written by its basis
// vectors' names and its coefficient as an exact decimal: BLADE_ADD 2.4 e[checkout-service], BLADE_ADD -1 e[a]^e[b], and the
// scalar term BLADE_ADD 1. Bit 0 is e0; bit b is the item's b-th name, e[name] (quoted as JSON unless it is a plain word), or
// eB when it has none (past the basis, or a name the basis holds twice). The factors may come in any order: e_b^e_a is
// -e_a^e_b, and a vector twice is refused (e^e = 0). A coefficient that no decimal gives back exactly (trailing zeros in its
// mantissa) is written raw, BLADE_ADD MASK M E, which reads anywhere.
struct BladeNames {
  int kind = 0;                               // 0: not in an item with blades; 1: a source; 2: a meaning
  std::vector<std::string> names;             // bit b's name: names[b - 1]
  std::unordered_map<std::string, int> bit;   // a name the basis holds once: its bit
  void reset(int k) { kind = k; names.clear(); bit.clear(); }
  void set(std::vector<std::string> v) {
    names = std::move(v);
    bit.clear();
    std::unordered_map<std::string, int> seen;
    for (size_t i = 0; i < names.size() && i < 63; i++) seen[names[i]]++;
    for (size_t i = 0; i < names.size() && i < 63; i++)
      if (!names[i].empty() && seen[names[i]] == 1) bit[names[i]] = (int)i + 1;
  }
  const std::string* name_of(int b) const {
    if (b < 1 || (size_t)b > names.size()) return nullptr;
    auto it = bit.find(names[(size_t)b - 1]);
    return it != bit.end() && it->second == b ? &names[(size_t)b - 1] : nullptr;
  }
  // The names an item's head or BASIS gives: a meaning's entities (its E list), a BASIS's ids.
  static std::vector<std::string> of(const Ins& x) {
    std::vector<std::string> v;
    const size_t at = x.op == BASIS ? 0 : 6, k = x.op == BASIS ? (size_t)x.n[0] : (size_t)x.n[1];
    for (size_t i = 0; i < k && at + i < x.s.size(); i++) v.push_back(x.s[at + i]);
    return v;
  }
};
bool plain_name(const std::string& s) {
  if (s.empty()) return false;
  for (unsigned char c : s)
    if (!(isalnum(c) || c == '-' || c == '_' || c == '.' || c == ':' || c == '/' || c == '@' || c == '+')) return false;
  return true;
}
std::string vector_text(int b, const BladeNames& nm) {
  const std::string* n = b ? nm.name_of(b) : nullptr;
  return n ? "e[" + (plain_name(*n) ? *n : jquote(*n)) + "]" : "e" + std::to_string(b);
}
std::string blade_text(uint64_t mask, const BladeNames& nm) {
  std::string o;
  for (int b = 0; b < 64; b++)
    if (mask >> b & 1) { if (!o.empty()) o += '^'; o += vector_text(b, nm); }
  return o.empty() ? "1" : o;
}
// The coefficient m·10^e as a decimal that reads back to the same m and e; false when none does.
bool coef_text(int64_t m, int64_t e, std::string& out) {
  if (e < INT32_MIN || e > INT32_MAX) return false;
  const rec::Dec d{m, (int32_t)e};
  if (!(rec::norm(d) == d)) return false;
  rec::Dec back;
  const std::string s = rec::dec_str(d);
  if (!rec::dec_parse(s, back) || !(back == d)) return false;
  out = s;
  return true;
}
// A term as text: its decimal and its blade (none for the scalar), or "" when its coefficient has no exact decimal.
std::string term_text(uint64_t mask, int64_t m, int64_t e, const BladeNames& nm) {
  std::string c;
  if (!coef_text(m, e, c)) return "";
  return mask ? c + " " + blade_text(mask, nm) : c;
}
// A BLADE_ADD's named line (false: its coefficient has no exact decimal; it is written raw).
bool blade_line(const Ins& x, const BladeNames& nm, std::string& o) {
  if (x.n.size() != 3) return false;
  const std::string t = term_text((uint64_t)x.n[0], x.n[1], x.n[2], nm);
  if (t.empty()) return false;
  o += "BLADE_ADD " + t;
  return true;
}
// A JSON string at t[i] (i at its opening quote) into out; i past its closing quote.
bool unquote(const std::string& t, size_t& i, std::string& out) {
  if (i >= t.size() || t[i] != '"') return false;
  out.clear();
  for (i++; i < t.size(); i++) {
    const char c = t[i];
    if (c == '"') { i++; return true; }
    if (c != '\\') { out += c; continue; }
    if (++i >= t.size()) return false;
    switch (t[i]) {
      case '"': out += '"'; break;
      case '\\': out += '\\'; break;
      case '/': out += '/'; break;
      case 'n': out += '\n'; break;
      case 'r': out += '\r'; break;
      case 't': out += '\t'; break;
      case 'b': out += '\b'; break;
      case 'f': out += '\f'; break;
      case 'u': {
        auto hex4 = [&](size_t at, uint32_t& v) {
          if (at + 4 > t.size()) return false;
          v = 0;
          for (size_t k = at; k < at + 4; k++) {
            const char h = t[k];
            v = v * 16 + (uint32_t)(h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : 99);
            if (v >= 0x10000) return false;
          }
          return true;
        };
        uint32_t cp;
        if (!hex4(i + 1, cp)) return false;
        i += 4;
        if (cp >= 0xd800 && cp < 0xdc00) {  // a surrogate pair
          uint32_t lo;
          if (i + 2 >= t.size() || t[i + 1] != '\\' || t[i + 2] != 'u' || !hex4(i + 3, lo) || lo < 0xdc00 || lo >= 0xe000) return false;
          i += 6;
          cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
        }
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) { out += (char)(0xc0 | cp >> 6); out += (char)(0x80 | (cp & 0x3f)); }
        else if (cp < 0x10000) { out += (char)(0xe0 | cp >> 12); out += (char)(0x80 | (cp >> 6 & 0x3f)); out += (char)(0x80 | (cp & 0x3f)); }
        else { out += (char)(0xf0 | cp >> 18); out += (char)(0x80 | (cp >> 12 & 0x3f)); out += (char)(0x80 | (cp >> 6 & 0x3f)); out += (char)(0x80 | (cp & 0x3f)); }
        break;
      }
      default: return false;
    }
  }
  return false;
}
// A named BLADE_ADD's operands (t from i: a decimal, then its blade, none for the scalar) into x.
bool named_blade(const std::string& t, size_t& i, Ins& x, std::string& why, const BladeNames* nm) {
  auto at = [&] { return " at column " + std::to_string(i + 1); };
  const size_t c0 = i;
  while (i < t.size() && t[i] != ' ' && t[i] != '\t') i++;
  const std::string cs = t.substr(c0, i - c0);
  rec::Dec d;
  if (!rec::dec_parse(cs, d)) { why = "BLADE_ADD: want its coefficient as an exact decimal (or MASK M E), not " + jquote(cs); return false; }
  while (i < t.size() && (t[i] == ' ' || t[i] == '\t')) i++;
  uint64_t mask = 0;
  if (i < t.size() && t[i] != ';' && !(t[i] == '1' && (i + 1 == t.size() || t[i + 1] == ' ' || t[i + 1] == '\t'))) {
    std::vector<int> bits;
    for (;;) {
      if (i >= t.size() || t[i] != 'e') { why = "BLADE_ADD: want a basis vector (e0, eN or e[name])" + at(); return false; }
      i++;
      int b = -1;
      if (i < t.size() && t[i] == '[') {
        i++;
        std::string name;
        if (i < t.size() && t[i] == '"') { if (!unquote(t, i, name)) { why = "BLADE_ADD: a bad quoted name" + at(); return false; } }
        else { const size_t a = i; while (i < t.size() && t[i] != ']') i++; name = t.substr(a, i - a); }
        if (i >= t.size() || t[i] != ']') { why = "BLADE_ADD: a basis vector's name without its ]" + at(); return false; }
        i++;
        if (!nm || nm->kind == 0) { why = "BLADE_ADD: e[" + name + "] names a basis vector outside a source's or a meaning's item"; return false; }
        auto it = nm->bit.find(name);
        if (it == nm->bit.end()) { why = "BLADE_ADD: no basis vector named " + jquote(name) + (nm->kind == 1 ? " in the item's BASIS" : " among the meaning's entities"); return false; }
        b = it->second;
      } else {
        const size_t a = i;
        while (i < t.size() && isdigit((unsigned char)t[i])) i++;
        if (i > a && i - a <= 2 && !(i - a == 2 && t[a] == '0')) b = atoi(t.substr(a, i - a).c_str());
        if (b < 0 || b > 63) { why = "BLADE_ADD: a basis vector is e0 to e63 or e[name], not e" + t.substr(a, i - a); return false; }
      }
      bits.push_back(b);
      if (i < t.size() && t[i] == '^') { i++; continue; }
      break;
    }
    // In ascending order: e_b^e_a = -e_a^e_b, so the sign is the permutation's; e^e = 0.
    int swaps = 0;
    for (size_t a = 0; a < bits.size(); a++) {
      if (mask >> bits[a] & 1) { why = "BLADE_ADD: " + vector_text(bits[a], nm ? *nm : BladeNames()) + " twice in one blade (e^e = 0)"; return false; }
      for (size_t b = 0; b < a; b++) swaps += bits[b] > bits[a];
      mask |= 1ULL << bits[a];
    }
    if (swaps & 1) d = rec::dec_neg(d);
  } else if (i < t.size() && t[i] == '1') i++;
  x.n = {(int64_t)mask, d.m, d.e};
  return true;
}
// Whether a BLADE_ADD's operands (t from i) are its raw form: three whole numbers (before a comment).
bool raw_blade(const std::string& t, size_t i) {
  int words = 0;
  while (i < t.size() && t[i] != ';') {
    if (t[i] == ' ' || t[i] == '\t') { i++; continue; }
    const size_t a = i;
    while (i < t.size() && t[i] != ' ' && t[i] != '\t' && t[i] != ';') i++;
    const size_t d0 = t[a] == '-' ? a + 1 : a;
    if (d0 >= i || t.find_first_not_of("0123456789", d0) < i) return false;
    words++;
  }
  return words == 3;
}
// One op's line (its indentation skipped) into x. nm: the names of the item's basis, for a named BLADE_ADD.
bool op_of(const std::string& t, Ins& x, std::string& why, const BladeNames* nm = nullptr) {
  static actor::Lazy<const std::unordered_map<std::string, uint8_t>> names_;
  const auto& names = names_([] { std::unordered_map<std::string, uint8_t> m; for (auto& d : kOps) m[d.name] = d.op; return m; });
  size_t i = 0;
  auto space = [&] { while (i < t.size() && (t[i] == ' ' || t[i] == '\t')) i++; };
  auto word = [&] { const size_t a = i; while (i < t.size() && t[i] != ' ' && t[i] != '\t' && t[i] != '[' && t[i] != '"' && t[i] != ';') i++; return t.substr(a, i - a); };
  space();
  const std::string name = word();
  auto it = names.find(name);
  if (it == names.end()) { why = "unknown op " + jquote(name); return false; }
  x = Ins();
  x.op = it->second;
  const OpDef* d = def_of(x.op);
  auto end = [&] {  // the line's end, or a comment
    space();
    if (i < t.size() && t[i] != ';') { why = std::string(d->name) + ": more than its schema at column " + std::to_string(i + 1) + ": " + jquote(t.substr(i, 40)); return false; }
    return true;
  };
  if (x.op == BLADE_ADD && !raw_blade(t, i)) { space(); return named_blade(t, i, x, why, nm) && end(); }
  auto operand = [&](char c) {
    space();
    switch (operand_class(c)) {
      case 0: {
        std::string s;
        if (!unquote(t, i, s)) { why = std::string(d->name) + ": want a quoted string at column " + std::to_string(i + 1); return false; }
        x.s.push_back(std::move(s));
        return true;
      }
      case 1: {
        const std::string w = word();
        // A whole number that fits 64 bits: digits after an optional sign, at most 19 of them, read without overflow.
        const size_t d0 = !w.empty() && w[0] == '-' ? 1 : 0;
        bool digits = w.size() > d0 && w.size() - d0 <= 19 && w.find_first_not_of("0123456789", d0) == std::string::npos;
        const long long v = digits ? strtoll(w.c_str(), nullptr, 10) : 0;
        digits = digits && std::to_string(v) == (w.size() > d0 + 1 && w[d0] == '0' ? std::string() : w);
        if (!digits) { why = std::string(d->name) + ": want a whole number, not " + jquote(w); return false; }
        x.n.push_back(v);
        return true;
      }
      case 2: {
        if (i >= t.size() || t[i] != '[') { why = std::string(d->name) + ": want a list [\"…\", …] at column " + std::to_string(i + 1); return false; }
        i++;
        int64_t k = 0;
        for (space(); i < t.size() && t[i] != ']'; k++) {
          if (k) { if (t[i] != ',') { why = std::string(d->name) + ": want , or ] in a list at column " + std::to_string(i + 1); return false; } i++; space(); }
          std::string s;
          if (!unquote(t, i, s)) { why = std::string(d->name) + ": want a quoted string in a list at column " + std::to_string(i + 1); return false; }
          x.s.push_back(std::move(s));
          space();
        }
        if (i >= t.size()) { why = std::string(d->name) + ": a list without its ]"; return false; }
        i++;
        x.n.push_back(k);
        return true;
      }
      default:
        if (i < t.size() && t[i] == '"') {
          if (!unquote(t, i, x.b)) { why = std::string(d->name) + ": a bad quoted string at column " + std::to_string(i + 1); return false; }
          return true;
        }
        x.b = t.substr(i);  // its JSON, to the end of the line
        i = t.size();
        return true;
    }
  };
  const char* p = d->schema;
  if (kinded(x.op)) {
    space();
    const std::string k = word();
    int64_t kind = 0;
    if (!kind_of(x.op, k, kind)) {
      char* e = nullptr;
      kind = k.empty() ? -1 : strtoll(k.c_str(), &e, 10);
      if (k.empty() || *e) { why = std::string(d->name) + ": unknown kind " + jquote(k); return false; }
    }
    x.n.push_back(kind);
    p = kind_schema(x.op, kind);
    if (!p) { why = std::string(d->name) + ": unknown kind " + k; return false; }
  }
  for (; *p; p++) if (!operand(*p)) return false;
  return end();
}
const char* frames_names[] = {"intern_templates", "keep_frames", "drop_frames"};  // by FR_*
}  // namespace asmx

// The circuit of the item ops[a, b) as comments (defined with the program's circuits, below): a summary of its circuit after
// its head (`head`: whole comment lines), and the gate a body op is (a blade's phase, a monomial's) on that op's line
// (trailing[i - a]). False for an item that carries no gates.
bool circuit_notes(const std::vector<Ins>& ops, size_t a, size_t b, std::string& head, std::vector<std::string>& trailing);
// raw: the text before blades were named (every op flush at two spaces, blades as MASK M E); circuits: each item's circuit
// as comments.
struct DisasmOpt { bool raw = false, circuits = false; };
// A program's assembly: its header and every segment's stored ops (checked as the reader checks any program first). An
// item's body ops are indented under its head; a source's or a meaning's blades are named by its basis.
bool disassemble(const std::string& wire, std::string& text, std::string& why, const DisasmOpt& o = DisasmOpt()) {
  Container c;
  if (!unframe(wire, c, why)) return false;
  if (c.apart) { why = "the program is its circuits without its statement tables: disasm reads a whole program (its tables frames name what it writes back)"; return false; }
  text = "; synaptic assembly: meaning-cli synprog asm writes it back to the same bytes\n";
  text += ".program format=" + std::to_string(c.version) + " profile=" + profile_name(c.profile) + " deflate=" + (c.flags & F_DEFLATE ? "true" : "false") +
          " single_witness=" + (c.codec.single ? "compact_single_witness" : "group_all") + " frames=" + asmx::frames_names[c.codec.frames] +
          " derived=" + (c.codec.rebuild ? "rebuild" : "materialize") + " tables=" + (c.codec.tables ? "interned" : "inline") + "\n";
  for (auto& s : c.segs) {
    text += s.kind == SEG_BRANCH ? ".segment branch\n" : ".segment commit\n";
    const std::vector<Ins>& ops = stored_ops(s);
    asmx::BladeNames nm;
    size_t head = SIZE_MAX, end = 0;
    std::string notes;
    std::vector<std::string> trailing;
    for (size_t i = 0; i < ops.size(); i++) {
      const Ins& x = ops[i];
      const bool body = head != SIZE_MAX && i < end;
      if (!body) {
        head = SIZE_MAX;
        nm.reset(0);
        notes.clear();
        trailing.clear();
        if (is_head(x)) {
          head = i;
          for (end = i + 1; end < ops.size() && !is_head(ops[end]) && body_ok(x, ops[end]); end++) {}
          nm.reset(is_source(x) ? 1 : is_meaning(x) ? 2 : 0);
          if (nm.kind == 2) nm.set(asmx::BladeNames::of(x));
          if (o.circuits && !circuit_notes(ops, i, end, notes, trailing)) { notes.clear(); trailing.clear(); }
        }
      }
      if (body && x.op == BASIS && nm.kind == 1) nm.set(asmx::BladeNames::of(x));
      text += o.raw || !body ? "  " : "    ";
      if (o.raw || x.op != BLADE_ADD || !body || !nm.kind || !asmx::blade_line(x, nm, text))
        if (!asmx::line_of(x, text, why)) { why = "segment " + std::to_string(&s - c.segs.data() + 1) + ": " + why; return false; }
      if (head != SIZE_MAX && i - head < trailing.size() && !trailing[i - head].empty()) text += "  ; " + trailing[i - head];
      text += '\n';
      if (i == head) text += notes;
    }
  }
  return true;
}
// The program an assembly states: its ops written with its codec, then read and checked as any program is.
bool assemble(const std::string& text, std::string& wire, std::string& why) {
  Container c;
  int flags = 0;
  bool program = false;
  std::vector<std::pair<int, std::vector<Ins>>> segs;
  std::vector<std::vector<size_t>> lines;  // each op's line
  size_t ln = 0;
  // The item an op line is in, for its named blades and its multivector's geometry, checked at each line:
  //   a source's blades: no zero term, masks ascending, inside its basis, of grade 0 to 2 (1, e_i, e0^e_i, e_s^e_o)
  //   a meaning's one blade: its entities on wires 1 to k, signed by its polarity
  //   a register's BASIS and blades: the multivector its statement table states (rec::analysis_of), term for term
  struct Geo {
    bool on = false;
    Ins head;
    size_t head_line = 0, basis_line = 0;
    int64_t basis = -1, last = -1;
    std::vector<std::string> basis_names;
    int64_t truncated = 0, inexact = 0;
    std::vector<std::pair<Ins, size_t>> blades;  // each blade and its line
  } geo;
  asmx::BladeNames nm;
  auto close = [&]() {  // the item ends: a meaning without its blade
    if (geo.on && is_meaning(geo.head) && geo.blades.empty()) {
      const Ins w = meaning_blade(geo.head);
      why = "line " + std::to_string(geo.head_line) + ": GROUP_INIT: a meaning has its blade (its entities, signed by its polarity): want BLADE_ADD " + asmx::term_text((uint64_t)w.n[0], w.n[1], w.n[2], nm);
      return false;
    }
    geo = Geo();
    nm.reset(0);
    return true;
  };
  auto geometry = [&](const Ins& x, size_t ln, const std::string& at) {
    auto blade = [&](uint64_t m) { return asmx::blade_text(m, nm); };
    if (x.op == BASIS && is_source(geo.head)) {
      geo.basis = x.n[0]; geo.basis_line = ln; geo.basis_names = asmx::BladeNames::of(x); geo.truncated = x.n[1]; geo.inexact = x.n[2];
      return true;
    }
    if (x.op == BLADE_ADD) {
      const uint64_t m = (uint64_t)x.n[0];
      if (is_meaning(geo.head)) {
        const Ins w = meaning_blade(geo.head);
        if (!geo.blades.empty()) { why = at + "BLADE_ADD: a meaning has one blade"; return false; }
        if (!(x == w)) {
          why = at + "BLADE_ADD: a meaning's blade is its " + std::to_string(geo.head.n[1]) + " entities on wires 1 to " + std::to_string(std::min<int64_t>(geo.head.n[1], 62)) +
                ", signed by its polarity: want BLADE_ADD " + asmx::term_text((uint64_t)w.n[0], w.n[1], w.n[2], nm);
          return false;
        }
      } else {
        if (x.n[1] == 0) { why = at + "BLADE_ADD: a term's coefficient is not 0 (the multivector leaves out a zero term)"; return false; }
        if (geo.last >= 0 && m <= (uint64_t)geo.last) { why = at + "BLADE_ADD: " + blade(m) + (m == (uint64_t)geo.last ? " twice in the item" : " after " + blade((uint64_t)geo.last) + ": an item's blades ascend"); return false; }
        if (geo.basis >= 0 && geo.basis < 63 && (m >> (geo.basis + 1))) {
          why = at + "BLADE_ADD: e" + std::to_string(63 - __builtin_clzll(m)) + " is past the item's basis (e0 and " + std::to_string(geo.basis) + " vectors)";
          return false;
        }
        if (__builtin_popcountll(m) > 2) { why = at + "BLADE_ADD: a source's blades have grade 0 to 2 (1, e_i, e0^e_i, e_s^e_o); " + blade(m) + " has grade " + std::to_string(__builtin_popcountll(m)); return false; }
        geo.last = (int64_t)m;
      }
      geo.blades.push_back({x, ln});
      return true;
    }
    if (x.op == STMTS && is_register(geo.head)) {  // its last op: the multivector its statements state
      rec::Lex lx;
      rec::LNode root;
      rec::LParser lp(x.b, lx);
      if (!lp.all(root) || root.t != 'o') return true;  // not JSON: the reader says what it is
      const rec::MV mv = rec::analysis_of(x.b).mv;
      const std::vector<std::string> want(mv.basis.begin() + (mv.basis.empty() ? 0 : 1), mv.basis.end());
      if (geo.basis < 0 || geo.basis_names != want || geo.truncated != mv.truncated || geo.inexact != mv.inexact) {
        std::string l = "[";
        for (size_t i = 0; i < want.size(); i++) l += (i ? "," : "") + jquote(want[i]);
        why = "line " + std::to_string(geo.basis < 0 ? ln : geo.basis_line) + ": BASIS: its statement table names the basis " + l + "] " + std::to_string(mv.truncated) + " " + std::to_string(mv.inexact);
        return false;
      }
      for (size_t k = 0; k < std::max(geo.blades.size(), mv.terms.size()); k++) {
        const bool has_b = k < geo.blades.size(), has_t = k < mv.terms.size();
        const uint64_t bm = has_b ? (uint64_t)geo.blades[k].first.n[0] : 0, tm = has_t ? mv.terms[k].mask : 0;
        const std::string tt = has_t ? asmx::term_text(tm, mv.terms[k].c.m, mv.terms[k].c.e, nm) : "";
        if (has_b && (!has_t || bm < tm)) { why = "line " + std::to_string(geo.blades[k].second) + ": BLADE_ADD: its statement table states no " + blade(bm) + " term"; return false; }
        if (!has_b || tm < bm) { why = "line " + std::to_string(has_b ? geo.blades[k].second : ln) + ": BLADE_ADD: its statement table states " + tt + (has_b ? " before this term" : " after the last BLADE_ADD"); return false; }
        if (geo.blades[k].first.n[1] != mv.terms[k].c.m || geo.blades[k].first.n[2] != mv.terms[k].c.e) {
          why = "line " + std::to_string(geo.blades[k].second) + ": BLADE_ADD: its statement table states " + tt + " here";
          return false;
        }
      }
    }
    return true;
  };
  for (size_t a = 0; a <= text.size();) {
    size_t e = text.find('\n', a);
    if (e == std::string::npos) e = text.size();
    std::string line = text.substr(a, e - a);
    a = e + 1;
    ln++;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t f = line.find_first_not_of(" \t");
    if (f == std::string::npos || line[f] == ';') { if (e == text.size()) break; continue; }
    const std::string at = "line " + std::to_string(ln) + ": ";
    if (line.compare(f, 9, ".program ") == 0) {
      if (program) { why = at + "a second .program"; return false; }
      program = true;
      std::map<std::string, std::string> kv;
      std::vector<std::string> words;
      for (size_t b = f + 9; b < line.size();) {
        const size_t s = line.find_first_not_of(" \t", b);
        if (s == std::string::npos) break;
        const size_t t = std::min(line.find_first_of(" \t", s), line.size());
        words.push_back(line.substr(s, t - s));
        b = t;
      }
      for (const std::string& w : words) {
        const size_t eq = w.find('=');
        if (eq == std::string::npos || !kv.emplace(w.substr(0, eq), w.substr(eq + 1)).second) { why = at + "want key=value once each, not " + jquote(w); return false; }
      }
      auto take = [&](const std::string& k, std::initializer_list<const char*> vals, int& out) {
        auto it = kv.find(k);
        if (it == kv.end()) { why = at + ".program without " + k; return false; }
        int i = 0;
        for (const char* v : vals) { if (it->second == v) { out = i; kv.erase(it); return true; } i++; }
        why = at + k + "=" + it->second + " is not one of its values";
        return false;
      };
      int version = 0, profile = 0, deflate = 0, single = 0, frames = 0, rebuild = 0, tables = 0;
      if (!take("format", {"1", "2", "3", "4", "5", "6", "7"}, version) || !take("profile", {"synaptic-compact"}, profile) || !take("deflate", {"false", "true"}, deflate) ||
          !take("single_witness", {"group_all", "compact_single_witness"}, single) || !take("frames", {"intern_templates", "keep_frames", "drop_frames"}, frames) ||
          !take("derived", {"materialize", "rebuild"}, rebuild) || !take("tables", {"inline", "interned"}, tables))
        return false;
      if (!kv.empty()) { why = at + "unknown .program key " + kv.begin()->first; return false; }
      if (version + 1 > kVersion) { why = at + "format " + std::to_string(version + 1) + " is newer than this build writes"; return false; }
      c.version = version + 1;
      c.profile = COMPACT;
      flags = deflate ? F_DEFLATE : 0;
      c.codec.single = single; c.codec.frames = frames; c.codec.rebuild = rebuild; c.codec.tables = tables;
      if (c.version < 3 && c.codec != implied_codec()) { why = at + "a format " + std::to_string(c.version) + " program's codec is implied: " + codec_json(implied_codec()); return false; }
      continue;
    }
    if (line.compare(f, 9, ".segment ") == 0) {
      if (!program) { why = at + ".segment before .program"; return false; }
      std::string k = line.substr(f + 9);
      while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
      if (k != "commit" && k != "branch") { why = at + "a segment is a commit or a branch, not " + jquote(k); return false; }
      if (!close()) return false;
      segs.push_back({k == "branch" ? SEG_BRANCH : SEG_COMMIT, {}});
      lines.emplace_back();
      continue;
    }
    if (line[f] == '.') { why = at + "unknown directive " + jquote(line.substr(f, line.find_first_of(" \t", f) - f)); return false; }
    if (segs.empty()) { why = at + "an op before the first .segment"; return false; }
    Ins x;
    const bool blade = line.compare(f, 9, "BLADE_ADD") == 0 && (line.size() == f + 9 || line[f + 9] == ' ' || line[f + 9] == '\t');
    if (!asmx::op_of(line, x, why, blade && geo.on && body_ok(geo.head, mk(BLADE_ADD)) ? &nm : nullptr)) { why = at + why; return false; }
    if (is_head(x)) {
      if (!close()) return false;
      geo.on = true;
      geo.head = x;
      geo.head_line = ln;
      nm.reset(is_source(x) ? 1 : is_meaning(x) ? 2 : 0);
      if (nm.kind == 2) nm.set(asmx::BladeNames::of(x));
    } else if (geo.on && body_ok(geo.head, x)) {
      if (x.op == BASIS && nm.kind == 1) nm.set(asmx::BladeNames::of(x));
      if (!geometry(x, ln, at)) return false;
    } else if (!close()) return false;
    segs.back().second.push_back(std::move(x));
    lines.back().push_back(ln);
  }
  if (!close()) return false;
  if (!program) { why = "no .program line"; return false; }
  if (segs.empty()) { why = "a program without segments"; return false; }
  for (size_t k = 0; k < segs.size(); k++)
    if (segs[k].second.empty()) { why = "segment " + std::to_string(k + 1) + " has no ops"; return false; }
  if (c.version >= 5)  // each register's table where the reader puts it back (its tables frame keeps them in register order)
    for (size_t k = 0; k < segs.size(); k++) {
      std::vector<Ins> v = segs[k].second, src;
      size_t splice = 0, at = 0;
      split_sources(v, src, splice);
      if (!tables_placed(src, why, at)) { why = "line " + std::to_string(lines[k][splice + at]) + ": " + why; return false; }
    }
  Grower g = framer(c, flags, c.codec);
  for (auto& s : segs) g.emit(s.first, s.second);
  Container back;
  if (!unframe(g.wire, back, why)) { why = "the program assembled does not read: " + why; return false; }
  // Every op reads back as it was written: an operand the wire cannot hold (a number past its width, a digest that is not
  // hex, an op the codec writes as another) is refused at its line, not changed.
  for (size_t k = 0; k < segs.size(); k++) {
    const std::vector<Ins>& got = stored_ops(back.segs[k]);
    const std::vector<Ins>& want = segs[k].second;
    for (size_t i = 0; i < want.size(); i++)
      if (i >= got.size() || !(got[i] == want[i])) {
        std::string was;
        if (i < got.size()) asmx::line_of(got[i], was, why);
        why = "line " + std::to_string(lines[k][i]) + ": " + def_of(want[i].op)->name + " does not read back as written" + (was.empty() ? "" : " (it reads as " + was.substr(0, 160) + ")");
        return false;
      }
    if (got.size() != want.size()) { why = "segment " + std::to_string(k + 1) + ": reads back with " + std::to_string(got.size()) + " ops, not " + std::to_string(want.size()); return false; }
  }
  wire = std::move(g.wire);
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
           ",\"soma_mask_diff\":" + std::to_string(caps_diff) + ",\"max_abs_err\":{\"lanes\":" + sci(r.max_abs_err) + ",\"source_energies\":" + sci(r.dispatch.max_abs_err) + "}" +
           ",\"identical\":" + (same ? "true" : "false") + "}";
    }
    std::string mm_ = "[";
    for (size_t i = 0; i < r.mismatches.size(); i++) mm_ += (i ? "," : "") + jquote(r.mismatches[i]);
    std::string pr = "[";
    for (size_t i = 0; i < r.problems.size() && i < 5; i++) pr += (i ? "," : "") + jquote(r.problems[i]);
    all_ok = all_ok && ok;
    const Dispatch& d = r.dispatch;
    out += std::string(mi ? "," : "") + "{\"mode\":" + jquote(m) + ",\"commits\":" + std::to_string(r.commits) + ",\"branches\":" + std::to_string(r.branches) +
           ",\"answers\":" + std::to_string(r.answers) + ",\"identical\":" + std::to_string(r.answers_same) + ",\"fuse_checks\":" + std::to_string(r.fuse_checks) +
           ",\"evolution_digest\":\"" + hex16(fnv(ev)) + "\",\"mask_digest\":\"" + hex16(r.head.mask_digest()) + "\",\"somata_flagged\":" + std::to_string(r.head.mask.size()) +
           ",\"lanes\":{\"count\":" + std::to_string(r.head.lanes.size()) + ",\"tiers\":" + hist(r.tiers) + ",\"paths\":" + hist(r.paths) + ",\"f64\":" + std::to_string(r.f64) +
           ",\"fuses_used\":" + std::to_string(r.lane_fuses_used) + "},\"impact\":{\"roots\":" + std::to_string(r.head_view.roots.size()) + ",\"path_shortcuts\":" + std::to_string(r.shortcuts) + "}" +
           ",\"bounds\":{\"rechecked\":" + std::to_string(r.head.bounds_checked) + ",\"ranges\":" + std::to_string(r.head.bounds_range) + ",\"f64\":" + std::to_string(r.head.bounds_f64) + "}" +
           ",\"dispatch\":{\"sources\":" + std::to_string(d.sources) + ",\"meanings\":" + std::to_string(d.meanings) + ",\"chunks\":" + std::to_string(d.chunks) + ",\"dense\":" + std::to_string(d.dense) + ",\"sparse\":" + std::to_string(d.sparse) +
           ",\"forced\":" + std::to_string(d.forced) + ",\"f64\":" + std::to_string(d.f64) + ",\"peak_bytes\":" + std::to_string(d.peak_bytes) + ",\"max_pipeline_bytes\":" + std::to_string(d.cap_bytes) +
           ",\"under_cap\":" + (d.peak_bytes <= d.cap_bytes ? "true" : "false") + ",\"cpu_fallback\":" + std::to_string(d.fallback) + ",\"mask_digest\":\"" + hex16(d.digest) + "\"}" +
           ",\"parity\":" + pj + ",\"mismatches\":" + mm_ + "],\"problems\":" + pr + "],\"ok\":" + (ok ? "true" : "false") + "}";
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
         ",\"branches\":" + std::to_string(sh.branches) + ",\"sources\":" + std::to_string(sh.sources) + ",\"meaning_groups\":" + std::to_string(sh.meanings) + ",\"witnesses\":" + std::to_string(sh.witnesses) + "},\"modes\":" + out +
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
    v.commit = rec::sha1_hex("stress commit " + std::to_string(k));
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
    v.commit = rec::sha1_hex("phrasings " + std::to_string(i));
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
  std::string out = hdr, dict, sdict, tdict;
  uint64_t prev = fnv(hdr);
  const int to = (unsigned char)hdr[4];
  const bool deflate = (unsigned char)hdr[6] & F_DEFLATE, two = to >= 4, three = to >= 5;
  // Across the format 4 line (its sources in a part of their own) or the format 5 line (its tables in a frame of their own)
  // each segment's ops (as stored: not expanded) are written again, with the program's codec.
  // Format 6's tables frames are typed columns: across the format 6 line the tables are written again too.
  const int parts = to >= 6 ? 4 : to >= 5 ? 3 : to >= 4 ? 2 : 1, had = c.version >= 6 ? 4 : c.version >= 5 ? 3 : c.version >= 4 ? 2 : 1;
  Writer one, ones, onet;
  TabCols tcw;
  one.codec = ones.codec = onet.codec = c.codec;
  one.log = three;
  for (auto& s : c.segs) {
    std::string body = s.body, sbody = s.sbody, tbody = s.tbody;
    size_t splice = s.splice, ntab = s.tables;
    if (parts != had) {
      std::vector<Ins> v = s.ops, src, tabs;
      if (two) {
        split_sources(v, src, splice);
        if (three) split_tables(src, tabs);
        ntab = tabs.size();
        const size_t from = ones.n;
        sbody = ones.body(src);
        one.adopt(ones.slot, from);
      } else { sbody.clear(); tbody.clear(); ntab = 0; }
      body = one.body(v);
      if (three) {
        onet.adopt_fresh(one.fresh);
        one.fresh.clear();
        tbody = !ntab ? std::string() : to >= 6 ? t6::body(tabs, t6::witnesses(v), tcw, onet.slot, to >= 7) : onet.body(tabs);
      }
    }
    if (three) {
      uint64_t d = 0;
      out += segment5(s.kind, body, sbody, tbody, ntab, splice, prev, deflate, dict, sdict, tdict, d);
      prev = d;
      sdict = tail(sdict + sbody, kDictBytes);
      if (ntab) tdict = tail(tdict + tbody, kDictBytes);
    } else if (two) {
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
  std::string out = wire.substr(0, 12), dict, sdict, tdict;
  uint64_t prev = fnv(out);
  Writer one, ones, onet;
  TabCols tcw;
  one.codec = ones.codec = onet.codec = c.codec;
  one.log = c.version >= 5;
  for (auto& s : c.segs) {
    std::vector<Ins> v = s.ops, src, tabs;
    size_t splice = 0;
    if (how == 1) { src.swap(v); splice = 1; }
    else if (how == 2) { split_sources(v, src, splice); if (!src.empty()) splice = v.size() + 5; }
    if (c.version >= 5) split_tables(src, tabs);  // format 5: the tables part of the sources part, framed apart
    const size_t from = ones.n;
    const std::string sbody = ones.body(src);
    one.adopt(ones.slot, from);
    const std::string body = one.body(v);
    onet.adopt_fresh(one.fresh);
    one.fresh.clear();
    const std::string tbody = tabs.empty() ? std::string() : c.version >= 6 ? t6::body(tabs, t6::witnesses(v), tcw, onet.slot, c.version >= 7) : onet.body(tabs);
    if (c.version >= 5) {
      uint64_t d = 0;
      out += segment5(s.kind, body, sbody, tbody, tabs.size(), splice, prev, c.flags & F_DEFLATE, dict, sdict, tdict, d);
      prev = d;
      if (!tabs.empty()) tdict = tail(tdict + tbody, kDictBytes);
    } else {
      out += segment4(s.kind, body, sbody, splice, prev, c.flags & F_DEFLATE, dict, sdict);
      prev = chain4(prev, body, sbody);
    }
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
// The codec's refusals (format 3), on the demo's program C (and G, written group_all with inline tables, its ops rebuilt): a
// header with codec bits this build does not know, a lossless-full header (the profile 2.x removed), bodies under a header
// naming other options, a rebuilt segment's digest or stored ops forged, a truncated program.
template <class F>
std::string codec_refusals(const std::string& C, const std::string& G, F refused) {
  std::string unknown = C, lossless = C;
  unknown[7] |= 0x40;
  lossless[5] = 0;
  const uint8_t cb = (uint8_t)C[7];
  const int flags = (unsigned char)C[6];
  const std::string fused = restored(C, [](std::vector<std::vector<Ins>>& ss) {  // a fuse stored in the first segment
    if (ss.empty()) return;
    std::vector<Ins>& o = ss[0];
    o.insert(o.end() - 1, mk(SYN_FUSE, {"x", "0000000000000000", "1"}, {F_LANE, 0, 0}));
  });
  return refused(with_crc(unknown), "unknown codec bits", "unknown codec bits") + "," +
         refused(with_crc(lossless), "a lossless-full program", "a lossless-full program") + "," +
         refused(rechained(C, header(COMPACT, flags, kVersion, cb & ~C_SINGLE)), "a single-witness record in a program written group_all", "single-witness records under group_all") + "," +
         refused(rechained(G, header(COMPACT, flags, kVersion, (uint8_t)G[7] & ~C_REBUILD)), "writes its ops in full", "rebuilt segments under materialize") + "," +
         refused(restored(C, [](std::vector<std::vector<Ins>>& ss) { ss[0].back().s[1] = hex16(0); }), "not the ones its digest names", "a forged digest of rebuilt ops") + "," +
         refused(fused, "stored in a program that rebuilds", "a fuse stored where fuses are rebuilt") + "," +
         refused(C.substr(0, C.size() - 9), "truncated synaptic program", "a truncated compact program");
}
std::string demo_json(bool rerun) {
  const std::vector<mm::Version> vs = mm::demo_versions();
  const Opt co;
  Grower C = compile(vs, co);
  const std::string Ch = C.wire;  // the history alone
  const std::vector<size_t> ends = C.ends;
  const size_t nbranch = add_preset_branches(C);
  std::string why;
  // Round trip: every segment's ops encoded again give the same bytes. No text: the sources are registers, blades and
  // statement tables.
  std::string back;
  const bool rt = reencode(C.wire, back, why) && back == C.wire;
  Shape sc;
  const bool shaped = shape_of(C.wire, sc, why);
  size_t tables = 0, blades = 0;
  for (auto& x : shaped ? expand(sc.st) : std::vector<SourceX>()) { tables += !x.r.table.empty(); blades += !x.body.empty(); }
  // Growth. The program's bytes after k commits are the first bytes of the program after k+1 (nothing is rewritten); the
  // first half compiled alone is that prefix; resuming it with the whole history gives the whole program; appending the
  // history it already has adds nothing. A meaning first written as a single-witness record and witnessed again later is
  // promoted by the later segment's witnesses alone (WITNESS_APPEND onto it): its record is never written again.
  const auto groups = by_commit(vs);
  const size_t hk = std::max<size_t>(1, groups.size() / 2);
  size_t hv = 0;
  for (size_t i = 0; i < hk; i++) hv += groups[i].size();
  const Grower H = compile(std::vector<mm::Version>(vs.begin(), vs.begin() + hv), co);
  const bool prefix = H.wire == Ch.substr(0, ends[hk - 1]);
  Grower R1, R2;
  size_t added1 = 0, added2 = 0;
  const bool resumed = resume(R1, Ch.substr(0, ends[hk - 1]), vs, co, added1, why) && R1.wire == Ch && added1 == groups.size() - hk;
  const bool idem = resume(R2, Ch, vs, co, added2, why) && added2 == 0 && R2.wire == Ch;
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
    if (resume(B, h.wire, vs, co, added3, why) && unframe(B.wire, a, w) && unframe(Ch, b, w)) {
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
  const std::string U = undeflated(Ch.substr(0, ends[hk - 1]));  // no DEFLATE: its segments can be moved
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
  std::string ver = Ch, flags = Ch, hdr = Ch, flip = Ch;
  ver[4] = 9; flags[6] |= 0x10; hdr[5] ^= 1; flip[flip.size() / 2] ^= 0x40;
  const std::string early = forge(Ch, [](std::vector<Seg>& ss) {  // the first fuse moved into the first commit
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
  const std::string errs = "[" + refused("SYNX" + Ch.substr(4), "bad magic", "bad magic") + "," + refused(with_crc(ver), "version 9 is not supported", "unsupported version") + "," +
                           refused(with_crc(flags), "unknown flags", "unknown flags") + "," + refused(hdr, "header checksum", "damaged header") + "," +
                           refused(Ch.substr(0, 10), "shorter than its header", "truncated header") + "," + refused(Ch.substr(0, Ch.size() - 9), "truncated synaptic program", "truncated segment") + "," +
                           refused(Ch + "x", "bad segment tag", "trailing bytes") + "," + refused(flip, "checksum mismatch", "damaged byte") + "," +
                           refused(swapped, "chain digest mismatch", "segments out of order") + "," +
                           refused(forge(Ch, [](std::vector<Seg>& ss) { ss[1].ops[0].n[1] = 3; }), "follows commit", "commit ordinal skipped") + "," +
                           refused(forge(Ch, [](std::vector<Seg>& ss) { ss[1].ops[0].s[0] = std::string(40, '0'); }), "its parent is", "wrong parent commit") + "," +
                           refused(forge(Ch, [](std::vector<Seg>& ss) { ss.erase(ss.begin() + 1); }), "follows commit", "commit removed") + "," +
                           refused(forge(Ch, [](std::vector<Seg>& ss) { ss[1].ops.push_back(mk(DROP_OP, {}, {9999999})); }), "past the state's end", "reference past the state") + "," +
                           refused(forge(Ch, [](std::vector<Seg>& ss) { ss[1].ops.insert(ss[1].ops.begin() + 1, mk(SYN_ATTENUATE, {}, {0, 0, 5})); }), "without a witness ledger", "attenuating an item without a ledger") + "," +
                           refused(forge(Ch, [](std::vector<Seg>& ss) { ss[1].ops.insert(ss[1].ops.begin() + 1, mk(WITNESS_APPEND, {"x", "1"}, {W_REF, 0, 1, 0, 1, 0, 1, 0, 0, 0})); }), "without a witness ledger", "a witness onto an item without a ledger") + "," +
                           refused(forge(Ch, [](std::vector<Seg>& ss) {
                                     for (auto& x : ss[0].ops) if (is_meaning(x)) { x.s[0] = rec::sha1_hex("forged"); return; }
                                   }), "not the hash of its invariants", "a forged meaning_id") + "," +
                           refused(forge(Ch, [](std::vector<Seg>& ss) {
                                     for (auto& x : ss[0].ops) if (x.op == BOUND) { x.s[3] = x.s[3] + "1"; return; }
                                   }), "not the hash of its invariants", "a changed bound under the same meaning_id") + "," +
                           refused(early, "fused hot paths", "a fuse before it is due") + "," +
                           refused(reframed4(Ch, 0), "a source outside its sources part", "format 4: a source among the other ops") + "," +
                           refused(reframed4(Ch, 1), "not a source's op", "format 4: other ops in the sources part") + "," +
                           refused(reframed4(Ch, 2), "its sources stand outside its ops", "format 4: sources spliced past the ops") + "," +
                           codec_refusals(Ch, compile(vs, [] { Opt g; g.codec = {0, FR_INTERN, 1, 0}; return g; }()).wire, refused) + "]";
  const bool errs_ok = errs.find("\"ok\":false") == std::string::npos;
  // Adaptive parameters at their edges.
  const bool params_ok = n_eff_of(0) == 2 && n_eff_of(4) == 2 && n_eff_of(5) == 3 && n_eff_of(1 << 13) == 13 && n_eff_of(100000) == 14 && alpha_of(1) == 0 && alpha_of(0.75) == 0 &&
                         alpha_of(0.25) == 1 && alpha_of(std::ldexp(1.0, -30)) == 20 && routing_of(11, 100, Caps()) == R_SPARSE && routing_of(11, 103, Caps()) == R_DENSE &&
                         routing_of(15, 2000, Caps()) == R_FORCED && routing_of(10, 1, Caps()) == R_DENSE;
  std::string runs = "null";
  bool run_ok = true;
  if (rerun) {
    runs = run_json("all", C.wire, Caps());
    const std::string e = "\"match\":true}";
    run_ok = runs.size() >= e.size() && runs.compare(runs.size() - e.size(), e.size(), e) == 0;
  }
  const bool ok = rt && shaped && tables == vs.size() && blades == vs.size() && prefix && resumed && idem && branch_kept && rewritten == 0 && errs_ok && params_ok && run_ok && nbranch > 0;
  return "{\"versions\":" + std::to_string(vs.size()) + ",\"commits\":" + std::to_string(groups.size()) + ",\"branches\":" + std::to_string(nbranch) +
         ",\"telemetry\":" + (shaped ? telemetry(C.wire, sc, nullptr) : "null") +
         ",\"history_bytes\":{\"deflated\":" + std::to_string(Ch.size()) + ",\"without_deflate\":" + std::to_string(undeflated(Ch).size()) + "}" +
         ",\"round_trip\":" + (rt ? "true" : "false") + ",\"statement_tables\":" + std::to_string(tables) + ",\"sources_with_blades\":" + std::to_string(blades) +
         ",\"growth\":{\"commits\":" + growth + ",\"prefix_compiled_alone\":" + (prefix ? "true" : "false") + ",\"resumed_from_half\":" + (resumed ? "true" : "false") +
         ",\"appended\":" + std::to_string(added1) + ",\"reimport_noop\":" + (idem ? "true" : "false") + ",\"branch_keeps_history\":" + (branch_kept ? "true" : "false") +
         ",\"promoted\":" + std::to_string(promoted) + ",\"records_rewritten\":" + std::to_string(rewritten) + ",\"witnesses_appended\":" + std::to_string(appended_witnesses) + "}" +
         ",\"errors\":" + errs + ",\"params\":" + (params_ok ? "true" : "false") + ",\"runs\":" + runs + ",\"ok\":" + (ok ? "true" : "false") + "}";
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
    return "{\"sources\":" + std::to_string(d.sources) + ",\"chunks\":" + std::to_string(d.chunks) + ",\"dense\":" + std::to_string(d.dense) + ",\"sparse\":" + std::to_string(d.sparse) +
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
struct Variant { const char* name; CodecReq req; };
// The options compared: the codec as format 2 wrote it, then each option added, then the default with each frame mode.
const std::vector<Variant>& variants() {
  static actor::Lazy<const std::vector<Variant>> v;
  return v([] { return std::vector<Variant>{
      {"synaptic-compact format-2", {0, FR_INTERN, 0, 0}},
      {"synaptic-compact single", {1, FR_INTERN, 0, 0}},
      {"synaptic-compact single interned", {1, FR_INTERN, 0, 1}},
      {"synaptic-compact group_all rebuild interned", {0, FR_INTERN, 1, 1}},
      {"synaptic-compact", {-1, -1, -1, -1}},
      {"synaptic-compact keep_frames", {-1, FR_KEEP, -1, -1}},
      {"synaptic-compact drop_frames", {-1, FR_DROP, -1, -1}},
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
           ",\"max_abs_err\":{\"lanes\":" + sci(q.max_abs_err) + ",\"source_energies\":" + sci(q.dispatch.max_abs_err) + "},\"ok\":" + b(runs_ok) + "}";
    }
    all_ok = all_ok && ok;
    const size_t w = wire.size();
    out += std::string(n++ ? "," : "") + "{\"variant\":" + jquote(vr.name) + ",\"profile\":" + jquote(profile_name(o.profile)) + ",\"codec\":" + codec_json(codec) +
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
// reasoner adds a record. A program whose sources have 1.x heads (format 3 and before) has no tables.
using Recs = std::vector<std::pair<std::string, std::pair<std::string, long long>>>;  // table, (commit, time)
// With `only`, the registers of those versions alone.
bool knowledge_records(const State& st, Recs& recs, std::string& why, const std::unordered_set<std::string>* only = nullptr) {
  for (auto it = st.lower_bound("4C\t"); it != st.end() && it->first.compare(0, 3, "4C\t") == 0; ++it) {
    if (!is_register(it->second.ops[0])) { why = "its sources have 1.x heads, without registers (format 3 or before): it has no statement tables"; return false; }
    if (only && !only->count(it->second.ops[0].s[1])) continue;
    SourceHead x;
    std::vector<Ins> body;
    read_source(it->second, x, body);
    if (x.table.empty()) { why = "register " + x.reg_id + " (" + x.ref + "): no statement table"; return false; }
    recs.push_back({std::move(x.table), {x.commit, x.time}});
  }
  return true;
}
// The registers' records in history order, typed (what the knowledge's load adds): a table decoded while g_typed_tables was
// set is taken from `typed`, any other read from its JSON (ok: false when that is not an object, which adds nothing).
struct TRec { KRec k; bool ok = true; std::string commit; long long time = 0; };
bool knowledge_typed(const State& st, std::vector<KRec>& typed, std::vector<TRec>& out, std::string& why, const std::unordered_set<std::string>* only = nullptr) {
  for (auto it = st.lower_bound("4C\t"); it != st.end() && it->first.compare(0, 3, "4C\t") == 0; ++it) {
    const Ins& h = it->second.ops[0];
    if (!is_register(h)) { why = "its sources have 1.x heads, without registers (format 3 or before): it has no statement tables"; return false; }
    if (only && !only->count(h.s[1])) continue;
    const std::string* table = nullptr;
    for (size_t j = 1; j < it->second.ops.size(); j++) if (it->second.ops[j].op == STMTS) table = &it->second.ops[j].b;
    if (!table || table->empty()) { why = "register " + register_id(h.s[1], h.n[1], h.s[2], h.s[0], h.s[3]) + " (" + mm::unlex(h.s[0]) + "): no statement table"; return false; }
    TRec r;
    r.commit = h.s[1]; r.time = h.n[1];
    if ((*table)[0] == kTyped) {
      const size_t i = (size_t)atoll(table->c_str() + 1);
      if (i >= typed.size()) { why = "a typed table out of range"; return false; }
      r.k = std::move(typed[i]);
    } else {
      Parser p(*table);
      const J j = p.all();
      r.ok = j.t == 'o';
      if (r.ok) r.k = ::krec_of(j);
    }
    out.push_back(std::move(r));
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
std::string knowledge_json(const State& st, const J& opts) {
  Recs recs;
  std::string why;
  if (!knowledge_records(st, recs, why)) return "{\"error\":" + jquote(why) + "}";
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

// ---------------------------------------------------------------- the program's knowledge as .syn
// A source version's statement table as a .syn program (synprog syn): each statement that keeps its term (format 7) as its
// typed line, or, when that line would not read back as the same statement, as its sentence on a text line; each other
// statement as a comment with its wording token and what its table says of it (its kind, confidence, entities, figures and
// scope), its words not being in the program. The program is read back: its typed and text lines give the same statements.
struct Decompiled { std::string ref, commit, workspace, syn; long long time = 0; int statements = 0, typed = 0, text = 0, without = 0, verified = 0, readings = 0; };
bool decompile(const std::string& table, const std::string& commit, long long time, Decompiled& d, std::string& why) {
  Parser p(table);
  J r = p.all();
  if (!p.ok || r.t != 'o') { why = "a statement table that is not JSON"; return false; }
  d.ref = r.at("source").at("ref").s;
  d.workspace = r.at("source").at("workspace").s.empty() ? "main" : r.at("source").at("workspace").s;
  d.commit = commit;
  d.time = time;
  // Each statement that keeps its term gets its sentence back as its claim, as the analyzer wrote it.
  const t7::Ctx cx = t7::ctx_of(r);
  for (auto& sec : r.o) {
    if (!t7::statements(sec.first)) continue;
    for (auto& c : sec.second.a) {
      if (c.t != 'o' || c.at("term").t != 's') continue;
      const std::string x = t7::sentence(c.at("term").s, c, cx);
      if (x.empty()) continue;
      for (auto& kv : c.o) if (kv.first == "claim") kv.second = t7::str(x);
      c.o.erase(std::remove_if(c.o.begin(), c.o.end(), [](const std::pair<std::string, J>& kv) { return kv.first == "features"; }), c.o.end());
    }
  }
  KB k;
  add_record(k, r, commit, (long)time);
  const ::term::EdgesOf eo = ::term::edges_of(k);
  std::map<std::string, std::string> names;  // entity id -> name, for the comments
  for (auto& e : r.at("entities").a) if (e.t == 'o') names[e.at("id").s] = e.at("name").s;
  std::vector<::emit::Stmt> st;
  for (auto& f : k.facts) {
    if (!f.current) continue;
    ::emit::Stmt s;
    s.line = (int)f.prov.line;
    s.offset = f.prov.offset;
    if (!f.feat) {
      s.f = &f;
      std::vector<std::string> rest;
      s.tier = ::term::tier_of(f, eo, s.t, rest);
      if (s.tier != "exact") s.form = 1;  // its sentence, on a text line
      st.push_back(s);
      continue;
    }
    const std::string usual = f.kind == "decision" ? "decided" : f.kind == "caveat" ? "caveat" : "observed";  // its kind's modality
    std::string n = "line " + std::to_string(s.line) + ": " + f.text + ", a " + f.kind + (f.modality == usual ? std::string() : " (" + f.modality + ")") + ", conf " +
                    ::emit::shortest(f.conf);
    if (!f.ents.empty()) { n += ", about "; for (size_t i = 0; i < f.ents.size(); i++) n += (i ? ", " : "") + f.ents[i]; }
    for (size_t i = 0; i < f.qty.size(); i++) n += (i ? ", " : "; ") + f.qty[i].text;
    const std::string sc = ::term::scope_of(f.scope);
    if (!sc.empty()) n += "; " + sc;
    for (char& ch : n) if (ch == '\n' || ch == '\r') ch = ' ';
    s.note = n;
    st.push_back(s);
  }
  std::stable_sort(st.begin(), st.end(), [](const ::emit::Stmt& a, const ::emit::Stmt& b) { return a.line != b.line ? a.line < b.line : a.offset < b.offset; });
  const std::string syn_ref = d.ref + ".syn";
  const ::emit::Written w = ::emit::write(d.ref + " at " + commit + " as .syn (synprog syn)", ::emit::program_name(d.ref), r.at("source").at("applies").s, k, st, syn_ref, true);
  d.syn = w.text;
  d.typed = w.typed;
  d.text = w.prose;
  d.without = w.notes;
  d.statements = w.typed + w.prose + w.notes;
  d.verified = w.verified;
  d.readings = w.passes;
  return true;
}
// synprog.syn {ref, all}: the knowledge a program states as .syn, a program per source version: each ref's last version, or
// with all every version; with ref only that ref's.
std::string syn_json(const State& st, const J& opts) {
  Recs recs;
  std::string why;
  if (!knowledge_records(st, recs, why)) return "{\"error\":" + jquote(why) + "}";
  const std::string only = opts.at("ref").s;
  const bool all = opts.at("all").t == 'b' && opts.at("all").d;
  std::vector<Decompiled> ds;
  std::map<std::string, size_t> last;  // workspace and ref -> its place in ds
  for (auto& x : recs) {
    Decompiled d;
    if (!decompile(x.first, x.second.first, x.second.second, d, why)) return "{\"error\":" + jquote(why) + "}";
    if (!only.empty() && d.ref != only) continue;
    const std::string key = d.workspace + "\t" + d.ref;
    auto it = last.find(key);
    if (all || it == last.end()) { last[key] = ds.size(); ds.push_back(std::move(d)); }
    else ds[it->second] = std::move(d);
  }
  if (!only.empty() && ds.empty()) return "{\"error\":" + jquote("the program has no source " + only) + "}";
  std::string out = "{\"sources\":[";
  int n[5] = {0, 0, 0, 0, 0};
  for (size_t i = 0; i < ds.size(); i++) {
    const Decompiled& d = ds[i];
    n[0] += d.statements; n[1] += d.typed; n[2] += d.text; n[3] += d.without; n[4] += d.verified;
    out += std::string(i ? "," : "") + "{\"ref\":" + jquote(d.ref) + ",\"commit\":" + jquote(d.commit) + ",\"time\":" + std::to_string(d.time) + ",\"workspace\":" + jquote(d.workspace) +
           ",\"syn\":" + jquote(d.syn) + ",\"statements\":" + std::to_string(d.statements) + ",\"typed\":" + std::to_string(d.typed) + ",\"text\":" + std::to_string(d.text) +
           ",\"without_words\":" + std::to_string(d.without) + ",\"verified\":" + std::to_string(d.verified) + ",\"readings\":" + std::to_string(d.readings) + "}";
  }
  return out + "],\"summary\":{\"sources\":" + std::to_string(ds.size()) + ",\"statements\":" + std::to_string(n[0]) + ",\"typed\":" + std::to_string(n[1]) +
         ",\"text\":" + std::to_string(n[2]) + ",\"without_words\":" + std::to_string(n[3]) + ",\"verified\":" + std::to_string(n[4]) + "}}";
}

// ---------------------------------------------------------------- the program as circuits
// Every item of a state that carries gates, as QPU circuits with the QPU's exact angles. Its ops are the gates; the H and X
// layers around them are implied by the item's kind.
//   source     a source register (1.x's source head before format 4): H on every wire, each BLADE_ADD (mask, m, e) an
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
qpu::Circuit blade_circuit(const char* name, int n, const std::vector<std::pair<uint64_t, rec::Dec>>& terms, const std::string& params) {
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
// takes (0: kCircuitWires); a wider blade folds basis vector b onto wire b mod fold, as 1.x's circuits did.
bool circuit_of(const std::string& key, const Item& it, int fold, ItemCircuit& out, bool analytic = true) {
  const Ins& h = it.ops[0];
  out = ItemCircuit();
  out.key = key;
  if (fold <= 0 || fold > kCircuitWires) fold = kCircuitWires;
  if (is_source(h)) {
    std::vector<std::pair<uint64_t, rec::Dec>> terms;
    int basis = 0;
    auto read = [&](const std::vector<Ins>& ops) {
      for (auto& x : ops) {
        if (x.op == BASIS) basis = (int)x.n[0] + 1;
        else if (x.op == BLADE_ADD) { rec::Dec d; d.m = x.n[1]; d.e = (int32_t)x.n[2]; terms.push_back({(uint64_t)x.n[0], d}); }
      }
    };
    read(it.ops);
    if (terms.empty()) return false;
    out.kind = "source";
    out.natural = std::max(1, basis ? basis : (int)h.n[2]);
    const int n = std::min(out.natural, fold);
    const std::string id = is_register(h) ? register_id(h.s[1], h.n[1], h.s[2], h.s[0], h.s[3]) : std::string();
    const std::string params = "{\"source_id\":" + jquote(h.s[0]) + ",\"commit_sha\":" + jquote(h.s[1]) + (is_register(h) ? ",\"register_id\":\"" + id + "\",\"source_sha1\":\"" + h.s[3] + "\"" : ",\"record_id\":\"" + h.s[3] + "\"") +
                               ",\"terms\":" + std::to_string(terms.size()) + ",\"wires\":" + std::to_string(out.natural) + ",\"angle\":\"pi*coefficient\"}";
    out.c.push_back(blade_circuit("source", n, terms, params));
    if (analytic) out.analytic.push_back(qpu::analytic_walsh(out.c.back()));
    return true;
  }
  if (is_meaning(h)) {
    uint64_t mask = 0;
    int64_t sign = 1;
    bool blade = false;
    rec::Dec coef;
    bool exact = true;
    for (auto& x : it.ops) {
      if (x.op == BLADE_ADD) { mask = (uint64_t)x.n[0]; sign = x.n[1]; blade = true; }
      if (x.op != WITNESS_APPEND) continue;
      const Wit w = wit_of(x);
      rec::Dec d, s;
      if (w.until != 0) continue;
      if (!rec::dec_parse(w.strength, d) || !rec::dec_add(coef, d, s)) { exact = false; continue; }
      coef = s;
    }
    if (!blade || !exact) return false;
    if (sign < 0) coef = rec::dec_neg(coef);
    out.kind = "meaning";
    out.natural = 64 - __builtin_clzll(mask | 1);
    const int n = std::min(out.natural, fold);
    const std::string params = "{\"meaning_id\":" + jquote(h.s[0]) + ",\"kind\":" + jquote(h.s[1]) + ",\"corroboration\":" + jquote(rec::dec_str(coef)) + ",\"wires\":" + std::to_string(out.natural) +
                               ",\"angle\":\"pi*corroboration\"}";
    out.c.push_back(blade_circuit("meaning", n, {{mask, coef}}, params));
    if (analytic) out.analytic.push_back(qpu::analytic_walsh(out.c.back()));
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

// An item's circuit as the assembly's comments (declared with the disassembler): a summary after its head (its kind, wires,
// gates and the passes the QPU fuses them into, and the layers its kind implies), and each gate a body op is on its line: a
// blade's phase (π times its coefficient; a meaning's, π times its corroboration) on the blade's wires, a monomial's MCP(π)
// on its inputs and output. A lane's chunks, and a threshold's rotation, are listed after the head.
bool circuit_notes(const std::vector<Ins>& ops, size_t a, size_t b, std::string& head, std::vector<std::string>& trailing) {
  Item it;
  it.ops.assign(ops.begin() + (std::ptrdiff_t)a, ops.begin() + (std::ptrdiff_t)b);
  ItemCircuit ic;
  if (!circuit_of(key_of(it.ops[0], 0, 0), it, 0, ic, false) || ic.c.empty()) return false;
  trailing.assign(b - a, std::string());
  auto wires = [](uint64_t m) {
    std::string o;
    for (int w = 0; w < 64; w++) if (m >> w & 1) o += (o.empty() ? "" : ",") + std::to_string(w);
    return o;
  };
  auto gate = [&](const qpu::Gate& g) {
    std::string o = qpu::kGateNames[g.k];
    if (g.k == qpu::MCP || g.k == qpu::GPH) {
      std::string ang = g.a.exact();
      if (g.a.kind == 'p' && g.a.q == 1 && g.a.k2 == 0) {  // π times a decimal: pi, -pi, pi*2.4, -pi*0.8
        const std::string c = rec::dec_str(rec::Dec{g.a.p, g.a.k10});
        const bool neg = !c.empty() && c[0] == '-';
        const std::string mag = neg ? c.substr(1) : c;
        ang = (neg ? "-pi" : "pi") + (mag == "1" ? std::string() : "*" + mag);
      }
      o += "(" + ang + ")";
      if (g.k == qpu::MCP) o += " on " + wires(g.mask);
      return o;
    }
    if (g.k == qpu::RX || g.k == qpu::RY || g.k == qpu::RZ || g.k == qpu::P) o += "(" + g.a.exact() + ")";
    return o + " on " + std::to_string(g.q);
  };
  size_t gates = 0, passes = 0;
  int widest = 0;
  for (auto& c : ic.c) { gates += c.g.size(); passes += qpu::compile(c, true).steps.size(); widest = std::max(widest, c.n); }
  head = "    ; circuit: " + ic.kind + ", " + std::to_string(widest) + (widest == 1 ? " wire, " : " wires, ") + std::to_string(gates) + (gates == 1 ? " gate, " : " gates, ") + std::to_string(passes) +
         (passes == 1 ? " fused pass" : " fused passes") + (ic.natural > widest ? ", folded from " + std::to_string(ic.natural) + " wires" : std::string());
  const qpu::Circuit& c0 = ic.c[0];
  if (ic.kind == "source" || ic.kind == "meaning") {
    head += "; h on every wire before and after its phases";
    if (ic.kind == "meaning") head += "; its angle pi times its corroboration";
    size_t k = (size_t)c0.n;
    for (size_t i = 0; i < it.ops.size(); i++)
      if (it.ops[i].op == BLADE_ADD && k < c0.g.size() - (size_t)c0.n) trailing[i] = gate(c0.g[k++]);
    if (ic.kind == "meaning")  // its one gate, on its last blade
      for (size_t i = it.ops.size(); i-- > 0;) if (it.ops[i].op == BLADE_ADD) { trailing.assign(b - a, std::string()); trailing[i] = gate(c0.g[(size_t)c0.n]); break; }
  } else if (ic.kind == "kernel") {
    head += "; h on its inputs and outputs, x on the inputs its polarity complements";
    std::vector<const qpu::Gate*> mcp;
    for (auto& g : c0.g) if (g.k == qpu::MCP) mcp.push_back(&g);
    size_t k = 0;
    for (size_t i = 0; i < it.ops.size(); i++) if (it.ops[i].op == RM_TERM && k < mcp.size()) trailing[i] = gate(*mcp[k++]);
  } else if (ic.kind == "threshold") {
    head += ": " + gate(c0.g[0]);
  }
  head += '\n';
  if (ic.kind == "lane")
    for (size_t k = 0; k < ic.c.size(); k++) {
      head += "    ;   chunk " + std::to_string(k) + ":";
      for (size_t g = 0; g < ic.c[k].g.size(); g++) head += (g ? ", " : " ") + gate(ic.c[k].g[g]);
      head += '\n';
    }
  return true;
}
// An assembled program checked for its meaning, not only its bytes (asm with check): run in Classical, QPU Space and Parity
// (the VM's checks of every meaning_id, n_eff, blade and register's parameters, and the modes' agreement), and every circuit of
// its head run to its analytic state, each lane's chunks to its classical product, each kernel to the analyzer's table.
std::string asm_check_json(const std::string& wire) {
  const std::string run = run_json("all", wire, Caps());
  Parser pr(run);
  const J r = pr.all();
  const bool run_ok = pr.ok && r.at("match").t == 'b' && r.at("match").d != 0;
  std::vector<std::string> problems;
  for (auto& m : r.at("modes").a)
    for (auto& x : m.at("problems").a)
      if (x.t == 's' && std::find(problems.begin(), problems.end(), x.s) == problems.end()) problems.push_back(x.s);
  if (r.at("error").t == 's') problems.push_back(r.at("error").s);
  std::string why, circ = "null";
  bool circ_ok = false;
  Shape sh;
  if (shape_of(wire, sh, why)) {
    CircuitsOpt co;
    co.list = 0;
    circ = circuits_json(sh.st, co);
    Parser pc(circ);
    const J c = pc.all();
    circ_ok = pc.ok && c.at("pass").t == 'b' && c.at("pass").d != 0;
  } else problems.push_back(why);
  std::string pl = "[";
  for (size_t i = 0; i < problems.size(); i++) pl += (i ? "," : "") + jquote(problems[i]);
  return "{\"run\":" + std::string(run_ok ? "true" : "false") + ",\"problems\":" + pl + "],\"circuits\":" + circ + ",\"ok\":" + (run_ok && circ_ok ? "true" : "false") + "}";
}

// ---------------------------------------------------------------- citations by register
// A statement as the register of its source at a version states it, in a program (the store's branch, read once per `key`
// through `load`): the register's id and its source's SHA-1, the statement's section, line and span and its figures, from the
// register's statement table. `verified`: the table states the statement with the wording token `token`. False when the
// program has no register of `ref` at `version`.
// Registers by ref and version, as citations read them.
typedef std::map<std::string, SourceHead> RegIndex;
bool cite_in(const RegIndex& regs, const std::string& ref, const std::string& version, const std::string& id, const std::string& token, std::string& json, bool& verified);
bool register_cite(const std::string& key, const std::function<bool(std::string&)>& load, const std::string& ref, const std::string& version,
                   const std::string& id, const std::string& token, std::string& json, bool& verified) {
  struct Index { std::string key; RegIndex regs; };
  static actor::Lazy<Index> ix_;
  Index& ix = ix_([] { return Index(); });
  if (ix.key != key) {
    ix = Index();
    ix.key = key;
    std::string wire, why;
    State srcs;
    if (load(wire) && !wire.empty() && load_sources(wire, srcs, why))
      for (auto it = srcs.begin(); it != srcs.end(); ++it) {
        SourceHead x;
        std::vector<Ins> body;
        read_source(it->second, x, body);
        if (x.reg) ix.regs.emplace(x.ref + "\x1f" + x.commit, std::move(x));
      }
  }
  return cite_in(ix.regs, ref, version, id, token, json, verified);
}
// The demo's registers, as its program holds them (each version's source item, as the compiler writes it), made without
// compiling: a citation can come in the middle of a pass over the knowledge, which a compile would disturb.
const RegIndex& demo_registers() {
  static actor::Lazy<const RegIndex> ix;
  return ix([] {
    RegIndex r;
    Opt o;
    o.profile = COMPACT;
    for (auto& v : mm::demo_versions()) {
      SourceHead x;
      std::vector<Ins> body;
      std::string why;
      read_source(source_in(v, o).item, x, body);
      if (x.reg) r.emplace(x.ref + "\x1f" + x.commit, std::move(x));
    }
    return r;
  });
}
// The same wording token at either width ('#' and 16 or 12 hex digits): its first 48 bits.
bool same_token(const std::string& a, const std::string& b) {
  return a.size() > 1 && b.size() > 1 && a[0] == '#' && b[0] == '#' ? same_hash(a.substr(1), b.substr(1)) : a == b;
}
bool cite_in(const RegIndex& regs, const std::string& ref, const std::string& version, const std::string& id, const std::string& token, std::string& json, bool& verified) {
  auto it = regs.find(ref + "\x1f" + version);
  if (it == regs.end()) return false;
  const SourceHead& x = it->second;
  Parser p(x.table);
  const J t = p.all();
  const J* s = nullptr;
  std::string section;
  for (const char* sec : {"claims", "decisions", "caveats"})
    for (auto& c : t.at(sec).a) if (!s && c.at("id").t == 's' && c.at("id").s == id) { s = &c; section = sec; }
  verified = s && s->at("claim").t == 's' && same_token(s->at("claim").s, token);
  std::string bounds = "[";
  if (s)
    for (auto& qy : s->at("quantities").a)
      bounds += std::string(bounds.size() > 1 ? "," : "") + "{\"about\":" + jquote(qy.at("about").s) + ",\"comparator\":" + jquote(qy.at("comparator").s) + ",\"value\":" + jstr(qy.at("value")) +
                ",\"unit\":" + jquote(qy.at("unit").s) + ",\"base\":" + jstr(qy.at("base_value")) + ",\"base_unit\":" + jquote(qy.at("base_unit").s) + "}";
  const J& pv = s ? s->at("provenance") : t.at("none");
  json = "{\"register_id\":" + jquote(x.reg_id) + ",\"source_sha1\":" + jquote(x.sha1) + ",\"section\":" + (s ? jquote(section) : std::string("null")) +
         ",\"line\":" + jstr(pv.at("line")) + ",\"offset\":" + jstr(pv.at("offset")) + ",\"length\":" + jstr(pv.at("length")) + ",\"bounds\":" + bounds + "],\"verified\":" + (verified ? "true" : "false") + "}";
  return true;
}

// The demo's program, compiled once: what the QPU's program circuits run when no program is resident.
const std::string& demo_program() {
  static actor::Lazy<const std::string> w;
  return w([] { Opt o; o.profile = COMPACT; return compile(mm::demo_versions(), o).wire; });
}
const State& demo_head() {
  static actor::Lazy<const State> h;
  return h([] { Shape sh; std::string why; return shape_of(demo_program(), sh, why) ? sh.st : State(); });
}

// ---------------------------------------------------------------- the resident program (the page's Reasoning, Ask, What if)
struct Resident {
  std::string wire;
  State head;
  int profile = COMPACT;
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
  std::string t = telemetry(wire, sh, nullptr);
  r.head = std::move(sh.st);  // after the telemetry, which reads it (a state is not copied)
  return t;
}
// Each witness of the head's ledgers as a citation: its meaning, witness id, source, register, commit, span and the span's
// hash (the program keeps no text).
const std::map<std::string, std::string>& citations() {
  Resident& r = resident();
  if (r.cited) return r.cites;
  r.cited = true;
  std::map<std::string, SourceHead> srcs;
  for (auto it = r.head.lower_bound("4C\t"); it != r.head.end() && it->first.compare(0, 3, "4C\t") == 0; ++it) {
    SourceHead x;
    std::vector<Ins> body;
    read_source(it->second, x, body);
    srcs.emplace(it->first, std::move(x));
  }
  for (auto& kv : r.head) {
    const Ins& h = kv.second.ops[0];
    if (!has_ledger(h)) continue;
    for (auto& op : kv.second.ops) {
      if (op.op != WITNESS_APPEND) continue;
      const Wit w = wit_of(op);
      auto s = srcs.find(source_key(w.ordinal, w.index));
      if (s == srcs.end()) continue;
      const SourceHead& x = s->second;
      const std::string c = "{\"meaning_id\":\"" + h.s[0] + "\",\"witness_id\":\"" + rec::sha1_hex(x.reg_id + "\t" + w.id) + "\",\"statement\":" + jquote(w.id) +
                            ",\"kind\":" + jquote(h.op == SYN_LINK ? "relation" : h.s[1]) + ",\"source_id\":" + jquote(x.ref) + (x.reg ? ",\"source_sha1\":\"" + x.sha1 : ",\"record_id\":\"" + x.record_id) + "\",\"commit_sha\":" + jquote(x.commit) +
                             ",\"register_id\":\"" + x.reg_id + "\",\"line\":" + std::to_string(w.line) + ",\"byte_offset\":" + std::to_string(w.off) + ",\"byte_length\":" + std::to_string(w.len) +
                            ",\"text_hash\":\"" + hex16((uint32_t)w.hash).substr(8) + "\",\"strength\":" + w.strength + ",\"current\":" + (w.until == 0 ? "true" : "false") + "}";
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
// against the head, in the mode. The hypothesis is reasoned against the program's knowledge, rebuilt from its statement
// tables (format 4), without text.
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
  if (!grow(g, r.wire, std::vector<mm::Version>(), Opt(), added, why))
    return "{\"error\":" + jquote("a program is branched from its statement tables: " + why) + "}";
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

namespace qr {
bool demo_register_cite(const std::string& ref, const std::string& version, const std::string& id, const std::string& token, std::string& json, bool& verified) {
  return syn::cite_in(syn::demo_registers(), ref, version, id, token, json, verified);
}
}  // namespace qr

namespace qpu {
// The resident program's circuits of one kind, the first sp.batch of them (0: all, at most 4096), each on the widest one's
// wires: a circuit's analytic state is placed at the same indices, the extra wires idle at |0⟩.
std::vector<Item> program_items(const Spec& sp) {
  std::vector<Item> v;
  const syn::Resident& r = syn::resident();
  const syn::State& head = r.wire.empty() || sp.program == "demo" ? syn::demo_head() : r.head;
  const size_t want = sp.batch ? (size_t)sp.batch : 4096;
  for (auto& kv : head) {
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

// ---------------------------------------------------------------- reasoner ops (synprog.*)
//   synprog.compile  {"source":"demo"|"text"|"stress", "profile":"synaptic-compact" (the only one), "deflate",
//                    "answers", "kernels", "whatif", "branches", "max_dense_qubits", "max_pipeline_bytes", the codec:
//                    "single_witness":"group_all"|"compact_single_witness", "frames":"keep_frames"|"intern_templates"|
//                    "drop_frames", "derived":"materialize"|"rebuild", "tables":"inline"|"interned", "compare", ...}
//                    -> the JSON envelope (the program as base64, with its telemetry; with compare, its bytes against the
//                    raw text of the same versions); the program becomes resident
//   synprog.inspect  program            -> header, segments, telemetry, the first ops disassembled
//   synprog.disasm   program            -> its assembly (.syna): the header and every segment's stored ops, one per line
//   synprog.asm      assembly           -> the program it states (its own bytes again for a program's assembly), checked
//                                          as any program is read; the program becomes resident
//   synprog.strip    program            -> (format 5) the program without its statement tables: its circuits, cut from
//                                          its bytes; it runs, reasons, answers and cites alike, and becomes resident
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
  auto versions_for = [&](const J& j) {
    const std::string src = j.at("source").s;
    std::vector<mm::Version> vs;
    if (src == "text") {
      mm::Version v; v.ref = j.at("ref").s; v.source = j.at("text").s; v.has_source = true; v.record = analyze_impl(v.source, v.ref);
      vs.push_back(v);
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
  // Options first, as a JSON object and a tab, when given: {"raw", "circuits"} for disasm (a program is never such an
  // object), {"check"} for asm.
  std::string opt_text;  // named: a Parser keeps a reference to its input
  auto options = [&](std::string& rest) {
    J j;
    const size_t tab = arg.find('\t');
    if (arg.empty() || arg[0] != '{' || tab == std::string::npos) { rest = arg; return j; }
    opt_text = arg.substr(0, tab);
    Parser p(opt_text);
    j = p.all();
    if (!p.ok || j.t != 'o' || j.at("format").t == 's') { rest = arg; return J(); }
    rest = arg.substr(tab + 1);
    return j;
  };
  if (op == "synprog.disasm") {
    std::string wire, why, text, rest;
    const J o = options(rest);
    DisasmOpt d;
    d.raw = o.at("raw").t == 'b' && o.at("raw").d != 0;
    d.circuits = o.at("circuits").t == 'b' && o.at("circuits").d != 0;
    if (!read_any(rest, wire, why) || !disassemble(wire, text, why, d)) return "{\"error\":" + jquote(why) + "}";
    return "{\"bytes\":" + std::to_string(wire.size()) + ",\"lines\":" + std::to_string(std::count(text.begin(), text.end(), '\n')) + ",\"assembly\":" + jquote(text) + "}";
  }
  if (op == "synprog.asm") {
    std::string wire, why, rest;
    const J o = options(rest);
    if (!assemble(rest, wire, why)) return "{\"error\":" + jquote(why) + "}";
    std::string env = resident_env(wire);
    if (o.at("check").t != 'b' || o.at("check").d == 0 || env.compare(0, 9, "{\"error\":") == 0) return env;
    return env.substr(0, env.size() - 1) + ",\"check\":" + asm_check_json(wire) + "}";
  }
  if (op == "synprog.strip") {
    std::string wire, why, out;
    if (!read_any(arg, wire, why) || !circuits_of(wire, out, why)) return "{\"error\":" + jquote(why) + "}";
    const std::string env = resident_env(out);
    if (env.compare(0, 9, "{\"error\":") == 0) return env;
    return env.substr(0, env.size() - 1) + ",\"whole_bytes\":" + std::to_string(wire.size()) + ",\"stripped_bytes\":" + std::to_string(wire.size() - out.size()) + "}";
  }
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
    if (j.at("source").s == "stress") vs = stress_versions(j.at("entities").t == 'd' ? (int)j.at("entities").d : 1000, j.at("commits").t == 'd' ? (int)j.at("commits").d : 4);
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
      return knowledge_json(sh.st, j);
    }
    const Resident& r = resident();
    if (r.wire.empty()) return "{\"error\":\"no synaptic program is resident\"}";
    return knowledge_json(r.head, j);
  }
  if (op == "synprog.syn") {  // options, then (after a tab) a program; without one, the resident program
    auto v = split(arg, 2);
    const std::string spec = v[0].empty() ? "{}" : v[0];
    Parser ps(spec);
    const J j = ps.all();
    if (!ps.ok || j.t != 'o') return "{\"error\":\"synprog.syn takes a JSON object, then a tab and a program\"}";
    if (v.size() > 1 && !v[1].empty()) {
      std::string wire, why;
      Shape sh;
      if (!read_any(v[1], wire, why) || !shape_of(wire, sh, why)) return "{\"error\":" + jquote(why) + "}";
      return syn_json(sh.st, j);
    }
    const Resident& r = resident();
    if (r.wire.empty()) return "{\"error\":\"no synaptic program is resident\"}";
    return syn_json(r.head, j);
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
