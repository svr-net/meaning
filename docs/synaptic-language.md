# Synaptic: smaller programs, and a language that compiles to them (exploration)

Status: an exploration, not a plan of record. Steps 1 (assembly), 2 (split loading, format 5) and 3 (leaner tables, format 6) are built; nothing else here is. Section 1's numbers are measured on the 2.0 branch at 2ea0c8f, with the same 8 long and 20 shorter FineWeb-Edu documents the suites use; step 2's are measured on format 5 and step 3's on format 6, with the same documents.

## 1. Why a program is about the size of its text

A format 4 program holds two things:
- **Its circuits:** registers, blades, meaning groups, witness ledgers, lanes, synapses and kernels. This is what Classical, QPU Space and Parity run.
- **Each source's statement table:** the record without its text, so the program can grow and reason with no text.

Over the 8 long documents (463,109 B of text, 3,957 statements):

| | Bytes | Of the text |
|---|---|---|
| Program (format 4, default codec) | 494,701 | 1.07× |
| The same program without tables (format 3) | 162,356 | 0.35× |
| Tables' share | ~332,345 | 0.72× |

So the circuits are about a third of the text. The tables are two thirds of the program.

### Where the tables' bytes go

The bytes saved by leaving out each field. The baseline is the 8 tables' JSON deflated together: 509,681 B. The program's own codec writes the same tables in about 332 KB. Fields share redundancy, so the rows don't add up to the total.

| Field | Saved | What it is |
|---|---|---|
| `features.about` | 221,405 (43%) | 64-bit hashes of the words each statement is about, with abbreviations |
| `claim` | 51,923 | the wording token: FNV-1a 64 of the statement's text |
| `id` | 51,211 | the analyzer's statement id: a 64-bit hash of source and text |
| `features.sk` | 48,179 | the wording skeleton's hash |
| `provenance` | 46,871 | ref, line, offset, length |
| `entities` | 45,071 | the record's entities: ids, names, types |
| `entity_ids` | 32,308 | each statement's entities, as slugs |
| `scope` | 13,420 | |
| everything else | ~32,000 | confidence, status, modality, polarity, figures, flags |

The tables hold 41,614 hashes, 19,191 of them distinct: 153 KB of entropy at 8 bytes each. That's the floor for any encoding that keeps 64-bit text hashes.

### What re-encoding can win

These are simulated: the tables written as typed columns, deflated, plus the format 3 part. Columnar means:
- binary hashes;
- one program-wide vocabulary of about-words, with statements holding small indices;
- entity indices instead of slugs;
- delta-coded spans;
- interned low-entropy columns.

| Change | Long (8) | Short (20) |
|---|---|---|
| Today | 494,701 (1.07×) | 98,449 (1.35×) |
| Columnar tables | ~435,700 (0.94×) | ~92,500 (1.27×) |
| Columnar, without what the witness ledgers already hold | ~383,300 (0.83×) | ~80,700 (1.11×) |
| The same, with 48-bit hashes | ~352,400 (0.76×) | ~74,400 (1.02×) |

Notes:
- **Ledger duplicates.** A statement's id, span and confidence are already in its meaning's witness ledger, and its scope, figures, modality and polarity in the meaning's invariants. These duplicates are 25% of the deflated tables (126,513 B on the long documents). docs/2.0.md already notes this; the cost is that a reader rebuilds each statement from its meaning.
- **Hash width.** At the 1 GiB scale (10,273,310 statements), the expected number of colliding statement ids is about 0.19 at 48 bits and 48 at 40 bits. So 48 is the narrowest safe width, and 40 is not.
- **Re-encoding alone isn't enough.** It reaches about 0.8× the text, not 0.3×. What remains is hash entropy, which a text-free program needs as long as a statement's identity is a hash of its words.

### The two structural levers

1. **Load the circuits without the tables.** Format 4 already writes each segment's sources in a part of their own. If the store keeps the tables in their own blobs, load and run reads only the circuits (0.35× the text). It fetches the tables only to grow the program, cite, or check a citation. Total bytes don't change, but the "just load and run" path gets three times smaller. Built in step 2; see "Split loading, measured" below.
2. **Identity by structure, not by text hash.** The id, wording token and skeleton hash are ~150 KB because a prose statement's only exact identity is its words. A statement whose structure is explicit has an identity made of small integers: a predicate, its entities, its figures and units, its scope. That form costs a few bytes and needs no hash, and it is what a programming language for this program would let people write.

## 2. Synaptic as a language

### What exists already
- **A binary format** (`.synprog`) with 36 opcodes, typed operands and a codec. Each op is a step of a circuit or the ledger around one:
  - groups and registers: `GROUP_INIT`, `BASIS`, `BLADE_ADD`;
  - witnesses: `WITNESS_*`;
  - relations: `SYN_LINK`, `SYN_SUPERSEDE`, `CONFLICT_TAG`;
  - bounds and checks: `BOUND`, `CHK_BOUND`;
  - lanes: `LANE`, `FUSE_ROT`, `SCALE_EXP2`;
  - what-ifs: `WHATIF`, `SYN_BRANCH_FORK`;
  - kernels: `RM_KERNEL`, `RM_TERM`;
  - recorded answers: `ANSWER`.
- **A disassembler.** `meaning-cli synprog inspect` prints ops as text, for example `DIFF_BASE "" "4862…" 1797077289 1` and `RM_KERNEL "bound" 11 3 1416`.
- **A compiler** from records to ops (`syn::compile`, `Grower`), incremental by commit.
- **A front end** for prose: the analyzer.
- **A runtime** with three evaluation strategies that must agree: Classical, QPU Space and Parity.
- **A module system, in effect:** branches, shards, merges and what-if forks of programs in git.

What's missing:
- a source form people write and review;
- an assembler that reads the text form back;
- a way to state knowledge directly instead of through prose.

### Three layers

| Layer | File | Exists | Role |
|---|---|---|---|
| Binary | `.synprog` | yes | what the store keeps and the runtime loads |
| Assembly | `.syna` | yes (steps 1, 1b) | one op per line, items by indentation, blades named by their item's basis; the assembler round-trips it byte for byte and checks the geometry at each line |
| Source | `.syn` | yes (step 4) | declarative: entities, statements, relations, rules, budgets, what-ifs, questions, expects |

### A sketch of `.syn`

The sketch that led to step 4. What was built is in [`.syn`, built](#syn-built-step-4); it has no `source … @ commit` blocks yet.

```
program checkout @ main

entity checkout_service : service  "Checkout Service"
entity payment_gateway  : service  "Payment Gateway"
entity ledger_db        : database "Ledger DB"

source demo/review2 @ c8
  claim  depends_on(checkout_service, payment_gateway)          line 1
  rule   latency(checkout_service) <= 300 ms                     line 2  conf 0.9
  decide cache_ttl(checkout_service) = 30 min                    line 3
  caveat error_rate(payment_gateway) = 5% where region = US      line 5

source demo/review3 @ c9
  decide cache_ttl(checkout_service) = 10 min                    # supersedes c8's decision: same predicate, same subject

budget p99 ttft(llama_server) <= 200 ms headroom 10%

whatif raise_ttl from main
  decide cache_ttl(checkout_service) = 30 min

ask impact(ledger_db, hops: 5)
ask violations
expect ask impact(ledger_db) has payment_gateway >= 0.6        # a golden case, checked at compile time
```

### How it lowers to the existing ops (roughly)

| `.syn` | Ops |
|---|---|
| `entity` | an entity group (`GROUP_INIT`) and its blade (`BASIS`, `BLADE_ADD`) |
| `source … @ commit` | a register (`GROUP_INIT`, register kind), its blades, `DIFF_BASE` for the commit |
| `claim` / `decide` / `caveat` / `rule` | a meaning group, its witness (`WITNESS_APPEND`), its bounds (`BOUND`), its lane (`LANE`, `FUSE_ROT`, `SCALE_EXP2`) |
| a relation predicate (`depends_on`) | `SYN_LINK` |
| a later statement of the same predicate and subject | `SYN_SUPERSEDE`, or `CONFLICT_TAG` when the sources disagree |
| `budget`, `rule` checks | `CHK_BOUND` |
| `whatif` | `SYN_BRANCH_FORK`, `WHATIF`, `WHATIF_TAG` |
| `ask` | `ANSWER` (with its digest) |
| reasoning kernels | `RM_KERNEL`, `RM_TERM` (already implied: the demo program is no smaller without them) |

### Semantics the language inherits

- **Values are multivectors.** An entity or a meaning is a blade set; confidence is an amplitude (`SIN2_AMP`); a lane is a circuit of rotations. Types come from the algebra, not from strings.
- **Every program has three evaluation strategies,** Classical, QPU Space and Parity, and they must agree. Parity is the language's correctness contract: a compiler change that breaks it is a bug, as the suites check today.
- **Text-free by construction.** A `.syn` statement is its structure. It needs no wording token, skeleton hash or about-words, so the 150 KB of hashes in section 1 don't exist for knowledge written this way.
- **Prose stays a front end.** The analyzer compiles a document to `.syn` statements. Where a sentence fits a known predicate, it gets structural identity. Free prose that fits none keeps today's hashed skeleton, as a `text#hash` predicate.

### What it gives the product
- **Rules, budgets and hypotheses as code.** The page's rule builder emits `.syn`, and the CLI compiles and checks it (step 4).
- **Readable diffs.** A branch's knowledge would show as text diffs in review, not as binary program diffs.
- **A target for agents.** An LLM or a tool writes `.syn`, and the compiler checks it: the entities resolve, the units agree, the bounds parse, and the three strategies agree.
- **Golden sets as programs.** `expect ask …` cases are checked when a program compiles.
- **Smaller programs** for structured knowledge (section 1, lever 2).

### Steps, smallest first
1. **Assembly** (done). `meaning-cli synprog disasm` prints a whole program as `.syna`, and `synprog asm` writes it back to the same bytes; the engine ops are `synprog.disasm` and `synprog.asm`. The assembled program is read and checked as any program is, and an operand the wire can't hold is refused at its line. Tested over the demo in every codec and with branches, formats 1 to 3, undeflated, stress, a store's own program and the 8 long FineWeb-Edu documents.
1b. **Named blades** (done). The assembly writes each multivector in its own algebra: blades named by the item's basis, exact decimals, items indented, the geometry checked at its line, each item's circuit as comments (`disasm --circuits`) and the program run on assembly (`asm --check`). Described below.
2. **Split loading** (done). Format 5 writes each segment's statement tables in a frame of their own after it, and the store keeps that frame as a blob of its own (`synprog/<seq>.tab` beside `<seq>.seg`), so load and run reads only the circuits. Measured below.
3. **Leaner tables** (done). Format 6 writes each tables frame as typed columns, reads each statement's id, span and confidence from its witness, and writes every hash 48 bits wide. The long documents' program is 0.77× the text (target: about 0.8×). Measured below.
4. **`.syn` for what people already write** (done): rules, budgets, what-ifs and questions. The page's builder and the CLI emit, compile and check it. Described below.
5. **Typed predicates and an entity schema** (done). A statement's term: its predicate and arguments, and keys made of them. Measured on the demo and FineWeb-Edu, with the bytes it would save. Measured below.
6. **The analyzer emits `.syn`** (done). `syn emit` writes a document as `.syn`: a typed line where a statement's term fits, a text line where none does. Format 7 stores an exact statement's term in place of its hashes, and `synprog syn` prints a program's knowledge as `.syn` without its text. Measured below.
7. **Tooling** (done). One op, `syn.edit`, gives an editor what it shows as a program is typed. The page's `.syn` editor uses it with live parity across Classical, QPU and WebGPU, and `meaning-cli syn lsp` is a language server over it. Described below.
8. **Code, and the reasoner's decisions written in it** (done). `.syn` declares enums, records, functions and kernels. A kernel compiles to the truth table the reasoner reads and the circuit the QPU runs. The reasoner's nine decisions are written in `src/reason.syn`, and the engine runs them. Described below.
9. **Relations and rules** (done). `.syn` declares relations (`rel`), reads the engine's (`input rel`: relations, statements and the entities they name) and derives new ones with rules (`derive … when …`). Rules can join, compare, negate a lower stratum, recurse to a fixed point and call kernels. The reasoner's walks are written as rules in `src/reason.syn`: retractions and clashes, walkable relations, supersessions, stale entities and dependencies, and dependency cycles. Each is checked against the C++ pass on a constructed knowledge, the demo, FineWeb-Edu and 15,172 synthetic relations. Described below.
10. **The engine runs the reasoner written in `.syn`** (done). `judged`, `supersessions`, `stale_deps`, `walkable` and the dependency cycles read `src/reason.syn`'s relations, and the kernels the rules call decide through `qr::decide`. Cycles are `components(depends)`, a built-in that is linear in the edges. The C++ stays as the parity reference (`qr::native`). A program runs its own rules on the knowledge with `syn.query`.
11. **A program's own reasoner** (done). `use reason` brings `src/reason.syn` into a program's scope, and `override` replaces one of its kernels or relations for the program's own checks: `syn.check` runs the reasoner with the program's library in place of the built-in one. Described below.

### Named blades, built (step 1b)

Step 1's text held the multivectors as the wire does: `BLADE_ADD 24 -1 0` is a mask, a mantissa and an exponent. It was exact, but a reader had to decode the mask against the basis by hand, and the assembler accepted any mask. In ECGA terms a source's register is a sparse multivector in Cl(n,0) and a meaning is one blade, so the text now writes them in that algebra.

**Blades by name.** A term is an exact decimal, then its blade: `BLADE_ADD -1 e[checkout-service]^e[metrics-pipeline]`, or `BLADE_ADD 1` for the scalar.
- **Names.** A register's basis names its vectors (its `BASIS` ids, bit b for the id at b−1), a meaning's entities name wires 1 to k, and `e0` is the rule vector. A name is a plain word or JSON-quoted. A vector the basis can't name (past it, or an id it holds twice) is `eN`.
- **Sign.** Factors come in any order: the sign is the permutation's parity, so `e[b]^e[a]` is `-1 e[a]^e[b]` and a relation's direction is its sign. A vector twice is refused (`e^e = 0`).
- **Decimals.** The coefficient is the record's normalized decimal, written only if parsing it gives back the same mantissa and exponent. `2.4`, `24e-1` and `2.40` all read as `24 -1`. When no decimal does, the term stays raw (`MASK M E`), which reads anywhere; `disasm --raw` writes the whole text that way.

**Items.** An item's body ops are indented under its head, so a register (`BASIS`, its blades, `STMTS`), a meaning (its blade and witnesses), a lane and a kernel each read as a block. Indentation is not read back; the op's position decides, as on the wire.

**Geometry, checked at its line.** The VM already found a wrong blade or register parameter when it ran the program. The assembler now refuses it at the line that made it, with what the geometry wants:
- **A source's terms:** a zero coefficient (the multivector leaves zero terms out), masks out of ascending order or twice, a vector past `e0` and the basis, a grade above 2.
- **A meaning's blade:** exactly one, its k entities on wires 1 to k, negative when its polarity is set.
- **A register against its statement table:** the table's analysis (`rec::analysis_of`) gives the basis and every term. A `BASIS` that disagrees is refused at its line, and each term that is missing, extra, out of place or another coefficient is refused at its own.

So an edited relation's sign, a confidence that doesn't sum, or a dropped entity is refused before any byte is written.

**Circuits as comments.** `disasm --circuits` compiles each item's circuit as the QPU does and writes it as comments: after the head, its kind, wires, gates and fused passes (a lane's chunks too); on each gate's op, its gate (`; mcp(-pi) on 1,3`, a meaning's `mcp(pi*0.8)`, a kernel monomial's `mcp(pi)`). The assembler passes over comments, so the commented text gives the same bytes.

**Checked by running.** `asm --check` runs the assembled program in Classical, QPU Space and Parity. That applies the VM's own checks: every meaning_id, n_eff, blade and register parameter. It also runs every circuit to its analytic state, each lane to its classical product and each kernel to the analyzer's table. A register's n_eff edited by hand assembles, since it is a plain operand, and the check names it: "its parameters are not the ones its multivector gives".

**Bytes and time** (default codec; the text is the assembly, not the program):

| | Named text | Raw text (`--raw`) | Blades | Program |
|---|---|---|---|---|
| Demo (16 commits) | 163,670 B | 158,642 B (−3.1%) | 212 (184 led by a named vector, 24 scalar, 4 rule terms) | same bytes back |
| 8 long FineWeb-Edu | 4,220,455 B in 37,724 lines | 4,109,895 B (−2.6%) | 4,383 (2,834 led by a named vector, 1,535 scalar, 14 rule terms), checked against 8 statement tables | 358,305 B, same bytes back |

The names cost about 3% of the text, because an id written once in `BASIS` is written again in each blade. No term of either needed a vector by number or the raw form. Assembling the long documents' text, with every geometric check, takes 254 ms in the engine (313 ms in a run beside the store suite).

### Split loading, measured (step 2)

**The format.** A format 5 segment is format 4's frame with two additions: the count of its registers' statement tables, and the SHA-256 of its tables frame, which the chain digest covers. The tables frame (`'T'`, its lengths, then DEFLATE with a dictionary of its own) follows the segment. A program read without its tables frames is its circuits. They run in Classical, QPU Space and Parity, reason, answer and cite as the whole program does: citations come from the witness ledgers and registers, not from the tables. They do not grow, disassemble or re-encode; each says so. A program holds every segment's tables frame or none: a missing, extra or swapped frame is refused with its reason.

**Strings.** A first cut gave the tables a string pool of their own: 533,764 B on the 8 long documents (+7.9% on format 4), because the statement and entity ids were written twice. The tables' pool now adopts every string the segment's circuits took, in slot order, and names them by slot. So the tables hold none of the circuits' strings again, and reading them needs the circuits' bodies (not the other way round).

**Bytes, in the engine** (8 long documents, 463,109 B of text, default codec):

| | Bytes | Of the text |
|---|---|---|
| Format 4 program | 494,701 | 1.07× |
| Format 5 program | 493,070 | 1.06× |
| its circuits | 162,999 | 0.35× |
| its 8 tables frames | 330,071 | 0.71× |

On a small program the frames cost more than they save: the demo's 16 commits are 17,667 B in format 5 and 17,175 B in format 4 (+2.9%: a 32-byte SHA-256 and a frame header per segment).

**The store's load path.** A fresh store per corpus, its program imported (synaptic-compact, `materialize`, as the store writes it); read from git with native libgit2, the shard's SHA-256 chain checked on every read; median of 5, in Docker on a 4-core container. "Load" is `synprog.load` (the reasoner's resident program); "run" is every commit's passes in Parity.

| Corpus | Text | Whole: bytes read | Circuits: bytes read | Read + load, whole | Read + load, circuits | Run (Parity), whole / circuits |
|---|---|---|---|---|---|---|
| Demo (16 commits) | 3,518 | 18,226 | 10,192 (0.56×) | 6.6 ms | 5.9 ms | 28.6 / 28.8 ms |
| 20 short FineWeb-Edu | 72,973 | 104,434 (1.43× the text) | 43,161 (0.59× the text) | 39.0 ms | 36.9 ms | 187 / 179 ms |
| 8 long FineWeb-Edu | 463,109 | 519,095 (1.12× the text) | 189,059 (0.41× the text) | 194.9 ms | 178.4 ms | 774 / 791 ms |

So the load path reads 2.4 to 2.7 times fewer bytes, as section 1 predicted. It is only 5 to 10% faster: loading replays every op of the circuits, and that replay, not reading or inflating the tables, is most of the time. The run is the same either way, since a run never decoded the tables. The exported envelope (base64) shrinks alike: 694,313 B to 254,250 B on the long documents. The bytes are what changes where the program travels: a page or a reader fetching a branch's program to run it fetches about 0.4× the text in place of 1.1×.

### Leaner tables, measured (step 3)

**The format.** A format 6 segment is format 5's; only its tables frame changes. Its body is a header (how many columns, each one's id and length) and then the columns:
- **Layouts and kinds.** Each object's members, by a layout the program has met or one it adds; each value's kind (string, number, true, false, null, object, list).
- **Values by class.** A value's class is its member path (`claims[].scope.region`; the four statement lists share one). Each class has a dictionary that runs program-wide: a string is a code into it, a literal the first time, a slot of the circuits' string pool, or a hash. An integer is a zigzag delta from the class's previous one.
- **Hashes as bytes.** A wording token, skeleton or about-word is 6 raw bytes in a column of its own.
- **Entities by index.** A statement names its entities by their index in its table's entities.
- **What the witnesses give.** A table says whether the segment's witnesses give its statements' ledger fields (its form). Each statement and relation then names its witness by its rank among the segment's witnesses of the table's source (delta-coded; 0: none). Its id, confidence or weight, and its span's line, offset and length are its witness's, and its provenance's source is its table's. A hit column says, per member, whether the witness gave it or its value is written. The witnesses are those of the segment's ledgers, so reading a frame needs its segment, as format 5's does.

A table that does not read back to its own bytes (its JSON not as the codec writes it) is written as its bytes. The reader refuses a column it does not use whole, a value or layout it has not met, a witness its source does not have, and every run-out, each with its reason.

**The hash width.** 48 bits. Over 1 GiB of FineWeb-Edu text (10,273,310 statements) two 48-bit hashes are expected to collide about 0.19 times; at 40 bits, 48 times. A collision is not silent damage. Two wording tokens that collide name two statements alike in an answer. Two skeletons that collide share a conflict bucket, and are compared, only when they also share a context. The about-words' vocabulary is small. The knowledge compares every hash by its first 48 bits, whichever width a table wrote it in: a store whose older shards are format 4 or 5 (64 bits) and whose new ones are format 6 reasons as one width does, and what it is asked (a what-if's hypothesis) is made text-free at the width of its tables.

**Bytes, in the engine** (default codec):

| | Demo (16 commits) | 20 short FineWeb-Edu | 8 long FineWeb-Edu |
|---|---|---|---|
| Text | 3,518 | 72,973 | 463,109 |
| Format 4 | 17,175 | 98,434 (1.35×) | 494,701 (1.07×) |
| Format 5 | 17,667 | 99,338 (1.36×) | 493,070 (1.06×) |
| its tables frames | 8,049 | 61,273 | 330,071 |
| Format 6 | 16,104 | 76,950 (1.05×) | 358,305 (0.77×) |
| its tables frames | 6,484 | 38,889 | 195,331 |
| its circuits | 9,620 | 38,061 | 162,974 |

The tables frames are 41% smaller on the long documents and 37% on the short ones; the circuits are unchanged. Typed columns with 64-bit hashes gave 389,707 B on the long documents (0.84×): the 48-bit width saves the last 8%. Every one of the 3,966 statements and relations is a witness of its segment; 23,794 values are read from the witnesses and 2 are written where the witness differs. Reading the columns costs about what format 5's tables did: reading the long documents' whole program (one run) took 241 ms in format 6 and 236 ms in format 5.

Section 1 simulated ~352,400 B for the long documents with these changes; format 6 is 358,305 B, 1.7% more.

### `.syn`, built (step 4)

`.syn` is a source format the analyzer reads, as it reads Markdown, YAML or a CSV. A ref ending in `.syn`, or a first line `program NAME`, makes a source `.syn`. Each knowledge line becomes one statement:
- **Its reading** is the sentence the rule builder would write: `rule latency("Checkout Service") <= 300 ms` reads *Latency of Checkout Service must not exceed 300 ms.*
- **Its provenance** is the line: the source's ref, the line number, and the offset and length of its bytes (indent and comment left out).
- **Its parts** come from the line, not from parsing the reading: entities, metric, bound, scope (`where`), relation, confidence (0.9 unless `conf` says otherwise; a `text` line 0.8, as prose) and an origin `{"syn": KIND}`.

A line the compiler refuses states nothing. The record warns at that line (`syn_error`).

```
program checkout                   # @ WORKSPACE (or a `workspace` line) puts it in a workspace; main by default
rule cache_TTL("Checkout Service") <= 20 minutes
rule latency("Checkout Service") <= 300 ms

whatif raise_ttl "Raise the reviewed TTL"
  decide cache_TTL("Checkout Service") = 30 minutes
whatif tighter "A 15-minute cap"
  rule cache_TTL("Checkout Service") <= 15 minutes      # replaces the 20-minute cap: same kind, metric, entity, scope
whatif no_cap
  drop rule cache_TTL("Checkout Service") <= 20 minutes
whatif marcus30
  edit demo/cache "a 10-minute Redis cache" -> "a 30-minute Redis cache"

ask "What depends on Ledger DB?"
ask impact("Ledger DB").*.entity
expect program blocked
expect whatif raise_ttl blocked
expect whatif no_cap mergeable
expect whatif tighter.resolved.length = 1
expect impact("Ledger DB").*.entity has ['Payment Gateway', "Checkout Service"]
expect "What depends on Ledger DB?" has "Archive Job"
expect rule_violations().count >= 4
```

**The lines.**

| Line | States |
|---|---|
| `program NAME [@ WS]`, `workspace WS`, `date D` | the program's name, its workspace, the date its statements apply from |
| `entity ID [: TYPE] "Name"` | a name later lines can use by its ID, with its type |
| `rule M(E) <= \| >= \| < \| > QTY [where k = v, ...] [conf C]` | a cap or a floor (`rule E <= QTY` for no metric). The scope keys are region, env, phase and client |
| `budget M(E) <= QTY [headroom H%]`, `floor M(E) >= QTY` | a budget, a minimum |
| `claim M(E) = QTY`, `decide M(E) = QTY` | a figure, a decision |
| `claim [not] PRED(A, B) [where k = v, ...]` | a relation: depends_on, uses, calls, part_of, feeds and 9 more |
| `text "A sentence." [conf C]` | a statement in prose (step 6): read as a document's sentence is, its entities and relation from its words, cited at its line |
| `whatif NAME ["label"]` and its indented lines | a hypothesis: lines added (a line with the same kind, metric, entity and scope replaces the program's), `drop LINE`, `edit REF "FROM" -> "TO"` |
| `ask TARGET` | a question: `"..."` (op ask), an op `OP(args)` from a read-only allowlist, `whatif NAME` or `program`, each with a path (fields, `*`, indices, `length`) |
| `expect [ask] TARGET CMP VALUE`, `expect whatif NAME mergeable\|blocked`, `expect program mergeable\|blocked` | a check: `= != < <= > >= has lacks` against a JSON or JS literal |

**Checking a program** (op `syn.check`, `meaning-cli syn check`) runs it on a copy of the knowledge, in its workspace, and stores nothing:
- **The program as a source.** It is added as a version of its ref, and the merge gate says what it would introduce or resolve.
- **Each bound.** What it breaks (definite or possible) and what holds within it.
- **Each what-if.** It runs on a fork of that copy, with the program's text rewritten by its lines and its edits made to the sources' texts. It gets the gate's verdict and the version's changes. The store keeps no text, so an `edit` needs its source's text from the caller (`--source REF=FILE`; the page passes the demo's).
- **Each question** is answered, and each expect is compared.

A program is ok when it has no problem and every expect holds; the CLI exits 1 otherwise. `syn.compile` (`meaning-cli syn compile FILE`) reads a program without the knowledge: each line's reading, and every problem as `FILE:LINE: message`.

**Where it is written.**
- **The rule builder** writes its rule as a `.syn` line (`rule.build` returns it as `syn`) and stores it at `rules/<slug>.syn`. Every template has its program (`rule.templates`, `meaning-cli syn templates`).
- **The page** shows the line under the builder's preview and follows it in a `.syn` editor, where a program can also be written by hand, checked and stored.
- **The hypotheses.** Each one-click hypothesis is a `whatif` that edits a demo source, with the verdict the gate gives (`presets`). *Hypotheses as .syn* checks all seven at once. The golden set's Language group checks a cap and the seven hypotheses.

**Tested.**
- **Engine** (7 tests). The lowering (readings, provenance, scope, relations, workspace, date); detection; 23 problems in a 26-line program, each at its line; every template and quoting case round-tripping through the builder; a check on the demo (10 expects pass, the one written to fail fails); the hypotheses against the counterfactual op; and questions answered in the program's workspace, outside an engine session's routing.
- **Store and CLI.** A program stored with `put` and cited at its lines; its rule in `rule_violations`; `syn compile`, `syn check` before and after `put`, with and without `--source`, and `syn templates`.
- **Page.** The builder's line, a problem at its line, and the seven hypotheses' expects.

**Not yet** (in step 4). A `.syn` statement was stored as its reading's wording token, text-free only as prose is. Step 5 gave it a term and keys, and format 7 (step 6) stores the term in place of the hashes it gives back.

### Typed terms, measured (step 5)

**A term** is a statement typed by its structure. It is one of two shapes:
- **A figure** is `value`, `decide`, `max`, `below`, `min`, `above`, `budget` or `floor`. Its parts are its attribute (the analyzer's `about`) and statistic (`p99`), the entity it is about, its value in base units and its comparator, its scope, and a budget's headroom.
- **A relation** is its predicate and its two entities, with `not` if it is denied.

The entity schema is the entities' types. The predicate schema is each attribute's base units: two units for one attribute is a clash.

**Its keys** are made of its parts, not of its words:

| Key | Made of | Two statements with one key |
|---|---|---|
| `id` | every part | say the same thing, however they are worded |
| `slot` | the bound class, attribute, statistic, entity and scope (a relation: its predicate and ends) | disagree when they assert different values |
| `about` | its entities, sorted | are about the same things |

A part is hashed 8 bytes at a time, and a key mixes its parts' hashes. Both use only 64-bit multiplies, because wasm has no fast 128-bit one. A key is written 48 bits wide, the width the knowledge compares hashes at. The seed is the vocabulary's version: a change to the vocabulary changes every key, and a test pins one.

**Its tier** says how much of the text the term covers:
- **exact:** the text is the term's canonical sentence, the one the rule builder and `.syn` write. Its wording token, skeleton and about-words follow from the term.
- **typed:** the term says every word the statement is about.
- **partial:** a term, plus words it does not say (`rest`).
- **prose:** no term.
- **unknown:** the statement was read without its text, from a text-free table.

`Latency of Checkout Service is 200 ms.` is exact. `Checkout Service latency is 200 ms.` is typed, with the same id. `... is 250 ms.` has another id in the same slot. `claim depends_on("Checkout Service", "Payment Gateway")` and the prose sentence it reads as share an id; the denial has another id in the same slot.

**The ops.**
- **`syn.terms {text, ref}`** (`meaning-cli syn terms FILE`, no store) types each statement of a text's analysis. It returns the statement's tier, term, keys and `rest`, and a summary.
- **`syn.schema`** (`meaning-cli syn schema`) types the knowledge in the active workspace. It returns the entities by type, the attributes by unit (with clashes), the tiers, and the slots whose assertions disagree. Each disagreement says whether the conflict scan, which meets statements by their wording, finds it.

**How much fits.** Every version of the demo, read as text, and the FineWeb-Edu documents:

| | Statements | Exact | Typed | Partial | Prose |
|---|---|---|---|---|---|
| Demo, all 16 versions | 64 | 30 | 5 | 15 | 14 |
| Demo, the knowledge at HEAD | 33 | 17 | 3 | 5 | 8 |
| 20 short FineWeb-Edu | 666 | 0 | 0 | 1 | 665 |
| 8 long FineWeb-Edu | 3,957 | 0 | 0 | 15 | 3,942 |

Engineering text fits: 55% of the demo's statements are exact or typed, and 78% have a term. FineWeb-Edu does not fit: 16 of its 4,623 statements have a term, and none is exact or typed. Its prose keeps its text hashes.

**What structure finds.** Four wordings of one figure, all with different values, are six disagreeing pairs. The conflict scan finds one of them, because it meets statements by their wording; the slot finds all six. On the demo, the one disagreeing figure is worded alike, so the scan finds it too. On the 3-line `.syn` file in the store test, a `.syn` cap and a prose figure for one latency disagree, and only the slot finds it (`found_by_structure_only: 1`).

(Since step 6 a relation may carry scope words, so one more demo statement is exact than step 5 measured: 29 and 16 then.)

**Bytes.** An exact statement's wording token, skeleton and about-words follow from its term, so its table could drop them. On the demo's statement tables (deflated), that is 8,505 B down to 7,569 B, 11.0% less. On FineWeb-Edu it is 0%, since nothing is exact. Step 5 did not store implied hashes. Format 7 (step 6) does.

**Keys, timed** (the demo's 50 statements with a term, 47 bytes of text each):

| Key | Per statement |
|---|---|
| FNV-1a 64 of the text (what a wording token costs) | 26–29 ns |
| A key from the term's parts | 55–62 ns |
| A key from interned parts (each part hashed once) | 15 ns |

Tested: three engine tests (the tiers, ids, slots, scopes, relations, budgets, floors and `rest`; the schema on the demo, four wordings, and a unit clash; the bytes and key timings), the FineWeb-Edu tiers in the large suite, and `syn terms` and `syn schema` in the store suite.

### `.syn` from text, and back (step 6)

**A text line** is a statement in prose: `text "Checkout Service depends on Payment Gateway."`. It is read as a document's sentence is: its entities and relations come from its words, its confidence is 0.8 as prose's is (unless `conf` says otherwise), and it is cited at its line. A relation line now takes `where` too: `claim depends_on(review_service, payment_gateway) where client = iOS` reads *Review Service depends on Payment Gateway on iOS clients.*

**`syn emit FILE [OUT]`** (op `syn.emit {text, ref}`, no store) writes a document as `.syn`. Each statement of its analysis becomes one line, in the text's order:
- **A typed line** when its term fits one (an exact or typed tier, and a scope `where` can say): `claim latency(checkout_service) = 200 ms conf 0.8`.
- **A text line** otherwise, with the sentence in quotes.
- **An ask line** for each of the document's questions.

The program declares the entities its typed lines name (with their types) and the date its statements apply from. Then it is read back: each typed line must give the same term id and confidence, each text line the same text and confidence. A line that does not is written again as a text line, then with its confidence, in at most 3 readings. The CLI exits 1 unless every line was read back.

| | Statements | Typed lines | Text lines | Read back |
|---|---|---|---|---|
| Demo, all 16 versions | 64 | 34 | 30 | 64 |
| 20 short FineWeb-Edu | 666 | 0 | 666 | 666 |
| 8 long FineWeb-Edu | 3,957 | 0 | 3,957 | 3,957, in one reading |

On the demo, one exact or typed statement has no typed line: its scope is a time (*in H1 2025*), and `where` has no key for time, population, condition, regime or bottleneck. A long FineWeb-Edu document emits in 30–55 ms.

**Format 7** stores an exact statement as its term. A statement whose text is its term's canonical sentence keeps a term code in its statement table, `"term"`: `rel` (its one relation) or `KIND|QUANTITY|METRIC` (for example `value|0|latency` or `floor|0|eval score`). The sentence is read off the table itself: the entity's name, the quantity's words, the scope. A code is kept only when its sentence is the text.

The tables frame then leaves out what the sentence gives back: the claim's wording token and its features (skeleton, numbers, negation, about-words, figures, updates, touched conditions, gate). The reader computes them from the sentence and puts them back, so every table reads back byte for byte. A table is folded only when unfolding gives it back exactly, and a term whose sentence is not the text leaves its entry whole.

| Demo (16 versions) | Format 6 | Format 7 |
|---|---|---|
| Statements that keep their term | – | 31 of 64 (21 relations) |
| Tables frames | 6,484 B | 5,876 B (−9.4%) |
| Program | 16,103 B | 15,495 B |

Every answer is unchanged (346 of 346 in `synprog demo`, the same evolution and mask digests). FineWeb-Edu has no exact statement, so its programs are unchanged: the 8 long documents are still 358,305 B. Formats 4 to 6 are still read, and grow as they were written. A format 6 program re-encoded as format 7 keeps its hashes, since its text is gone.

**`synprog syn [--ref REF] [--all] FILE [OUT]`** (op `synprog.syn {ref, all}`) prints the knowledge a program states as `.syn`, a program per source version: each source's last version, every version with `--all`, or one source's with `--ref`. Its lines:
- **A typed line** for each statement that keeps its term.
- **Its sentence on a text line**, when the typed line would not read back as the same statement: on the demo, *Checkout Service must not exceed 300 ms.*, a bound with no metric.
- **A comment** for every other statement. Its words are not in the program, so the comment gives its wording token and what its table says of it: kind, confidence, entities, figures and scope (`# line 2: #6e732ca4b6aa, a claim, conf 0.8, about Checkout Service; 250 ms`).

The program is read back as `emit` reads back, and each typed and text line must also give the same text, so it compiles to the same wording tokens. On the demo at HEAD: 15 sources, 58 statements, 24 typed lines, 1 text line, 33 comments, every line read back. A document emitted with `syn emit` and stored comes back from its tables with its typed lines as they were.

**What fits.** Engineering text fits: about half the demo's statements become typed lines and keep their terms. FineWeb-Edu does not: all of its statements are prose, so its programs keep their hashes, and `synprog syn` prints them as comments.

**Tested.**
- **Engine.** `syn emit` on the demo (the arch program exactly, each line's form and tier, the round trip by term id, relation scope, a rule, a budget, a floor, text and ask lines) and on the 20 short FineWeb-Edu documents; text lines (relations, confidence, problems at their lines); format 7 (its ops are format 6's but for the terms, the frame folded and unfolded table by table, a wrong term left whole, growth, assembly); `synprog.syn` (the demo's counts, demo/arch's program exactly, the wording tokens read back, every version, one source, format 6).
- **Large.** `syn emit` over the 8 long documents.
- **Store and CLI.** `syn emit` to stdout and to a file, compiled back; an emitted program stored, exported and printed back by `synprog syn`, with `--ref`, OUT and refusals.

### Tooling, built (step 7)

**One op for an editor.** `syn.edit {text, ref, at}` reads a program as it stands, mid-edit, and returns what an editor shows. It stores nothing and reasons nothing.
- **Each line:** its kind, its reading, and, for a statement, its term and tier from the analyzer, with the words the term does not say (`rest`).
- **The problems,** each at the token at fault: `rule latency(svc) <= 3 ms` marks `svc` (columns 13 to 16), not the whole line. These are the problems `syn.compile` reports, with columns added.
- **The symbols:** every entity and what-if, where it is defined, and each place it is used (an entity by its ID or its quoted name; a what-if in `ask whatif NAME` and `expect whatif NAME`).
- **At a cursor** (`at: {line, character}`): the word there, its hover, its definition, and the completions that fit, with the span they replace.
  - **Hover:** an entity's type and name, its uses here, and how many of the knowledge's statements name it. A what-if's lines added, dropped and edited. A statement's reading and tier, and the program line a what-if's line replaces (or a `drop` drops), where the definition jumps. A relation's verb and its denial, an op, a scope key, a keyword's syntax.
  - **Completions** follow the grammar. At the start of a line they are the keywords (inside a what-if, its own). Inside `M(`, the declared entities and the knowledge's entities by name. After the term, the comparators that kind takes, then units (the program's own first), `where`, `conf` and `headroom`. After `where`, the scope keys, then the knowledge's values for that key. After `ask` and `expect`, the read-only ops, `whatif` with the program's what-ifs, and `program`. After `drop`, the program's statements. After `edit`, the knowledge's sources.

Lines count from 1, and columns are UTF-16 code units, as an editor's are. A line with an emoji before the error still marks the right token.

**Parity, line by line.** `syn.check` takes `strategies` (`true` for all three, or their names). It checks the program again under each one, on a copy of the knowledge, and compares each line's result. A strategy is how the knowledge's decisions are computed:
- **classical:** the CPU's own guardrail and path code.
- **qpu:** every decision from the kernels' tables, as the CPU's run of their circuits decodes them, and every guardrail and path product read off an amplitude.
- **webgpu:** the same, from the tables the GPU's run decoded.

The lines compared are the program as a source, each bound, each what-if, each question (its answer's digest) and each expect. A strategy that cannot run says why. WebGPU cannot run until the GPU's tables are installed, and its entry lists the 9 kernel specs that install them. The result says whether all the strategies that ran agree, how many lines were compared and which differ. The check's own result is unchanged.

**The page's editor.** As a program is typed (120 ms after the last key), the editor shows each line with its tier and reading, the problem's token underlined, and a summary (statements by tier, problems). A bar shows the caret's hover, a button that jumps to the definition, and completion chips that insert. With *Live parity* on, a program that reads cleanly is checked under every strategy half a second later. The table shows each line under Classical, QPU and WebGPU, with ✓ where they agree. If WebGPU is missing only its tables and the page has a GPU, the page runs the 9 kernels on it once, installs their tables and checks again, so the third column fills in.

**The language server.** `meaning-cli syn lsp` speaks the Language Server Protocol over stdio (JSON-RPC, `Content-Length` frames), and every answer comes from `syn.edit`:
- **Text sync:** the whole document on each change. Each change publishes the problems as diagnostics at their tokens.
- **Features:** hover, completion (with the span it replaces), go to definition, find references, and document symbols, with a what-if's lines nested under it.
- **On save or open,** when the store has knowledge, it checks the program as `syn check --strategies classical,qpu` would. A failed expect or a definite breach is an error. A possible breach is a warning. A line the strategies disagree on is also an error. The sources its what-ifs edit are read from the files at those paths, relative to the directory the server runs in, since the store keeps no text.
- **The store:** it opens the store only if one exists, and never creates one. Without a store it has no knowledge, so it completes only the program's own entities.
- **Lifecycle:** `shutdown`, then `exit`, exits 0; `exit` without `shutdown` exits 1. A request it does not serve gets −32601.

**`syn check --strategies`** checks a program under the classical and QPU strategies too, and exits 1 if they disagree. WebGPU needs the page's GPU.

**Measured.** The language server re-reads the whole program on every request. The 8 long FineWeb-Edu documents emitted as `.syn` (`syn emit`, text lines) take this long per request (median, no store):

| Program | Lines | Bytes | Open | Change | Hover | Completion | Symbols |
|---|---|---|---|---|---|---|---|
| doc03 | 342 | 47,054 | 14.4 ms | 12.6 ms | 12.3 ms | 12.5 ms | 14.4 ms |
| doc00 | 426 | 72,765 | 23.8 ms | 19.4 ms | 19.1 ms | 18.4 ms | 20.0 ms |
| doc05 | 831 | 123,028 | 38.6 ms | 35.9 ms | 35.0 ms | 42.4 ms | 46.6 ms |

The cost is the analyzer's reading of every line, so it grows with the text, about 0.3 ms per KB. That is fast enough to run on every keystroke for programs of this size. On the page (wasm, in the page test), `syn.edit` reads a 3-line program in 1.1 ms. Live parity checks its 4 lines under Classical and QPU in 4.4 and 3.8 ms on the first run, and in 0.8 to 0.85 ms each once warm, WebGPU included.

**Tested.**
- **Engine** (3 tests). `syn.edit` on a 14-line program with an emoji, a calls relation and two problems: the tiers, the problems' columns (equal to `syn.compile`'s problems), the symbols and their uses, a what-if's last line, and the summary. At cursors on the demo: hovers, definitions and completions (keywords in and out of a what-if, entities from the knowledge, comparators, units, scope keys and values, ops, what-ifs, statements to drop, sources to edit). `syn.check` under every strategy: classical and QPU agree on 7 lines, WebGPU lists its 9 specs, a named list with an unknown strategy, and the knowledge unchanged after.
- **Store and CLI.** A scripted language-server session over a store with knowledge, checking every response: hover, completion, definition, references, symbols, a didChange diagnostic at its token, a didSave warning for an expect the store's knowledge fails, −32601, shutdown and exit codes. Also a session with no store, which completes only the program's entities and creates no store, and `syn check --strategies`.
- **Page.** The live view (the problem at its token, the tier, the summary), the hover and definition at the caret, completions that insert, and live parity (classical and QPU agree; WebGPU unavailable without a GPU). On WebGPU, all three strategies agree.

### Code, built (step 8)

A `.syn` source may declare code beside its knowledge. A declaration starts a line with `enum`, `type`, `fn` or `kernel`. Its body is on the indented lines under it. Code states no knowledge: `lower_syn` never sees it, and a problem in it leaves the knowledge lines as they are.

```
enum Cmp = none | eq | lt | le | gt | ge | other else other
type Interval = {lo: num = -inf, hi: num = inf, lo_open: bool = false, hi_open: bool = false}

fn flip(c: Cmp) -> Cmp            # "not over 300 ms" is <= 300 ms
  match c
    gt => le
    ge => lt
    lt => ge
    le => gt
    _ => none

kernel gate(same_statement, both_name_attribute, same_attribute, rule_names_entities, shares_entity, scopes_meet: bool) -> bool
  if same_statement or (both_name_attribute and not same_attribute) then return false
  if (rule_names_entities or not both_name_attribute) and not shares_entity then return false
  scopes_meet
```

**The language** (`src/syncode.cpp`):
- **Types:** `bool`, `int`, `num` (with `inf`), enums, records with defaults, tuples (named or not) and arrays `[T; N]`.
- **Expressions:** `not`, `and` and `or`, comparisons and arithmetic (ints divide to an int), calls, fields, indexes, record and array literals, `Enum.value`, `if C then A else B`, `any`, `all` and `count X in XS: E`. `match` can be inline, `match E {P => V, ...}`, or a line ending in `match E` with its `P => V` arms on the lines under it. A pattern is values joined by `|`, or `_`.
- **Bodies:** `let`, `return`, `if C then return V` or `if` / `else if` / `else` with blocks, and the result on the last line.
- **Checking:** the checker is bidirectional, so a bare value (`nothing`, `conflict`) takes the enum the context expects. A value two enums share elsewhere must be written as `A.x`. A match must cover every value. Every path through a function returns, and no function recurses, so every function returns. There are no loops but `any`, `all` and `count` over arrays.
- **Kernels:** a kernel's inputs and result are finite: bools, enums, and records, tuples and arrays of them. It reads at most 16 bits and writes at most 31.

**A kernel is a table.** The input bits are the parameters' in order: a bool is 1 bit, an enum of n values is ceil(log2 n) bits, and a record or array is its parts in order. The output bits are the result's, laid out the same way. Compiling runs the body on every input pattern. An enum's spare codes read as its `else` value; without one, the pattern is outside the kernel's domain and decides 0. The table gives the circuit as every kernel's is given: a fixed-polarity Reed–Muller form, with the polarity chosen greedily.

**The reasoner's decisions are written in it.** `src/reason.syn` holds the nine kernels in its first 123 lines: `pair`, `classify`, `status`, `edge`, `owner`, `delta`, `gate`, `bound` and `cf`. `bound` is written with the interval functions it needs (`flip`, `interval`, `below`, `disjoint`, `inside`). The build embeds the file as `src/reason_syn.h`, which make writes from it. On first use the engine compiles it and tables every kernel: 6,888 patterns in 5.7 ms.
- **What reads the tables:** `qr::decide`, and the kernels' circuits (`qr::synth`).
- **The C++ reference:** the `*_rule` functions stay as the reference. `qr::native` makes `decide` run them instead.
- **The checks:** `tests/qreason_test.cpp` checks three things. Each kernel's fields are the register's, by name and width. Its table equals the reference's on every input pattern. And the whole reasoner answers every probe alike either way (every mode, workspace and proof chain), with the golden set passing both ways.
- **Matching the reference's spare codes:** `Cmp` and `Order` read their spare codes by `else`, as the C++ does. `cf`'s kind has five values in three bits, so its 96 patterns with codes 5 to 7 decide 0, also as the C++ does. The circuits are the same as before.

**Tooling.**
- **`syn.compile`** lists a source's declarations (`code`: enums with their bits, records, functions, and each kernel's input and output fields with k and m).
- **`syn.run`** `{text, expr}` runs an expression in the source's scope and gives its value and type. `bound(le, false, eq, false, above, false)` gives `{bounded: true, holds: false, definite: true}`.
- **`syn.table`** `{text, kernel, rows}` gives a kernel's table, the patterns outside its domain, its circuit (qubits, polarity, monomials) and, with rows, each pattern decoded.
- **The editor:** `syn.edit`, and so the language server and the page's editor, read code lines as the parser does. Each problem is at its token (`unknown name stop`, `the match does not cover amber, green`, `functions do not recurse, so each one returns: f -> g -> f`). Each declaration is a symbol with its uses. Hover shows a declaration's signature, a value's enum and a keyword's form. Completions offer the declared names, the enums' values and the keywords.
- **The CLI:** `meaning-cli syn run FILE EXPR` and `syn table FILE KERNEL`.

### Relations and rules, built (steps 9 and 10)

A `.syn` source may declare relations and the rules that derive them, beside its code and its knowledge:

```
input rel relation                 # the engine fills it: every relation in the knowledge, by its place
rel judged(positive: int, negative: int, judgment: Judgment)
derive judged(p, n, edge(ps == ns, g == "no_longer", if nt != pt then nt > pt else nq > pq, false)) when
    relation(edge: n, subj: s, pred: r, obj: o, negation: g, source: ns, time: nt, seq: nq, current: true), g != ""
    relation(edge: p, subj: s, pred: r, obj: o, negation: "", source: ps, time: pt, seq: pq, current: true)
rel retracted(edge: int)
derive retracted(p) when judged(p, _, retraction)
rel walkable(edge: int)
derive walkable(e) when relation(edge: e, negation: "", current: true), not retracted(e)
rel depends(a: str, b: str)
derive depends(a, b) when relation(edge: e, subj: a, pred: "depends_on", obj: b), walkable(e)
rel cycle(member: str, component: str) = components(depends)
```

**The language** (`src/syncode.cpp`):
- **`str`:** a type, with string literals (`"no_longer"`, with the escapes `\" \\ \n \t`).
- **`rel NAME(field: T, ...)`:** a relation, a set of tuples. Each field is a `bool`, `int`, `num`, `str` or an enum.
- **`input rel NAME`:** one of the engine's relations. A rule reads it and no rule derives it. Its fields are the engine's:
  - `relation(edge: int, id, subj, pred, obj, negation, source, ctx: str, time: int, seq: int, current: bool)`;
  - `statement(fact: int, id, kind, modality, status, negation, source, ctx: str, current: bool)`;
  - `names(fact: int, entity: str)`.

  An edge and a statement are named by their place in the knowledge.
- **`rel NAME(member: T, component: T) = components(R)`:** the cycles of the graph R, a relation of two fields of one type T. Each member of a strongly connected part with two members or more, or with an edge to itself, is a tuple with the part's least member (by value; a `str` by its text). No rule derives it. It is built once R is complete, in a stratum of its own, by Tarjan's algorithm over a flat adjacency: linear in R's tuples. Its problems are told at their token: a graph that is not two fields of one type, fields that are not the graph's, a graph that depends on its own components.
- **`derive HEAD(args) [when CLAUSES]`:**
  - **Clauses** are separated by commas or by continuation lines. A clause is a relation, `not` a relation, `let x = E`, or a bool condition.
  - **Arguments** are positional or named (`subj: s`), and `_` matches any value. A name binds where it first appears and matches after that. An enum's value names that value (`judged(p, _, retraction)`).
  - **The head** gives every field, as expressions over the names its body binds: a function's or a kernel's call (`edge(…)`), `if`, arithmetic.
  - **A rule with no body** is a fact.
- **Evaluation:**
  - **Strata.** Relations are put in strata by their dependencies (Tarjan's components, dependencies first). A `not` reads a relation that a lower stratum has finished. A negation inside a recursion is an error at its atom (`r depends on not r, which depends on r: a negation inside a recursion has no single answer`).
  - **Semi-naive runs.** Each stratum runs to its fixed point. After the first pass, a recursive rule runs again only on the tuples the last round added. A join starts from the smallest index bucket among the fields it knows.
  - **A bound.** A run stops at 5 million tuples, with an error that says so.
- **Checking:** every problem is shown at its token, for example:
  - `x is not bound: a rule's names are bound by the relations before it in its body, or by let`;
  - `names is an input: the engine fills it, so a rule derives a relation of its own`;
  - `unknown relation nope: declare it with rel NAME(FIELD: TYPE, ...)`.

  Fields, arities and types are checked as a function's arguments are.

**The reasoner's walks are written in it.** `src/reason.syn` (170 lines) adds 10 relations and 10 rules over its 3 inputs, after the nine kernels:
- **`judged`:** a current denial and a current positive relation with the same subject, predicate and object, judged by the `edge` kernel. From it come `retracted` and `clashes`.
- **`walkable`:** a current positive relation that no denial retracts.
- **`supersession`, `stale_from` and `stale`:** a walkable `supersedes` makes its object stale, and so does a current deprecated statement, for every entity it names. `stale_dependency` is a walkable `depends_on` whose object is stale.
- **`depends` and `cycle`:** the dependency cycles, `components(depends)`.

**What the engine runs.** `judged`, `supersessions`, `stale_deps`, `walkable` and `dep_cycles` (`src/reason.cpp`) read `judged`, `walkable`, `supersession`, `stale_from`, `stale_dependency` and `cycle`:
- **One run per knowledge.** All three passes read one run of the rules. It runs only the strata those six relations need, and is kept with the knowledge's other derived structures until the knowledge changes (`kb.d.passes`). It names edges and statements by place, so it holds no pointers.
- **A lean fill.** The fill leaves out the fields no rule reads, so ids and workspaces are not interned. After the run, it keeps only the six relations' rows, and `walkable` as a bitmap by edge.
- **Kernels.** The `edge` calls go through `qr::decide`, as the C++ pass's calls do, so the QPU's and the GPU's tables decide them where they are in place.
- **The reference.** Under `qr::native`, or if the library's rules did not compile, the C++ passes run.
- **Cycles from `components(depends)`.** Before it, `cycle` came from a recursive `reaches`, which holds a pair for every member another one reaches: quadratic in a component's size, 140,800 tuples on the synthetic knowledge below. The built-in holds one tuple per member.
- **The evaluator.** Each relation's rows are a flat array with a hash set of row keys; a join's index on a field is open-addressed and built in two passes over the rows, and rebuilt only when the relation grows. A non-recursive stratum inserts into its relation directly; a recursive one keeps each round's new rows apart, as places in the relation.

**Checked** (`tests/synlang_test.cpp`) in two ways:
- **Every relation against the C++ pass:** retracted, clashes, walkable, stale entities, stale dependencies and cycles.
- **The engine's own passes from the rules against the C++:** the same members, in the same order (the retractions, the clashes, the stale entities, the stale dependencies and the cycles).

The knowledges:
- **A constructed one with every case:** a later "no longer" from another source retracts; one from the same source, an older one, or one not current does not; a time tie goes to the later version; a plain denial clashes; cycles of three and of one; a retracted supersession; a deprecated statement.
- **The demo.**
- **The demo with a program's own claims.**
- **FineWeb-Edu (20 documents).**
- **15,172 synthetic relations:** 2,000 rings of 5, 500 chains of 10, denials and supersessions.

`tests/qreason_test.cpp` answers every probe, and the golden set, alike under `qr::native` and from `src/reason.syn`.

**Measured** (one run on the build host; the engine's passes are `judged`, `walkable` for every relation, `supersessions`, `stale_deps` and the cycles, from a knowledge with no derived structures yet):

| Knowledge | Relations | Statements | From the rules | In C++ |
|---|---|---|---|---|
| Constructed | 23 | 2 | 0.06 ms | 0.03 ms |
| Demo | 26 | 64 | 0.09 ms | 0.03 ms |
| Demo with a program's claims | 32 | 70 | 0.11 ms | 0.03 ms |
| FineWeb-Edu (20) | 1 | 666 | 0.31 ms | 0.01 ms |
| Synthetic | 15,172 | 0 | 24.89 ms | 13.27 ms |

The engine's passes now include the cycles, which the C++ column finds by Tarjan's algorithm and the rules by `components(depends)`. All of `src/reason.syn`'s rules on the synthetic knowledge derive 38,310 tuples in 10 rounds in 25.6 ms. With `cycle` from a recursive `reaches`, they derived 140,800 tuples in 19 rounds in 126.5 ms, and the engine's passes (without the cycles) took 17.3 ms. The evaluator's flat indexes, its row-key set and direct inserts in a non-recursive stratum took the passes with the cycles from 46 ms to their time here.

**Tooling.**
- **`syn.query`** `{text, rel, limit}` runs a source's rules on the knowledge, with the source's own statements added as `syn.check` adds them. It gives each relation's count, the rules, strata, rounds and tuples derived, and the fill's and the run's times. With `rel`, it also gives that relation's fields and tuples, up to `limit` (default 1,000), and whether they were cut.
- **`syn.compile`** lists the relations (fields, input or not, rule count), the rules (stratum, clauses) and the strata.
- **The editor:** relations are symbols with their signatures. Hover, completions (the relations, `rel`, `input rel`, `derive`, `when`, `str`) and the language server read them.
- **The CLI:** `meaning-cli syn query FILE [REL]`. Without REL it prints a line per relation (`NAME<TAB>COUNT`) and the rules' summary; with REL, its tuples, one line each (`FIELD=VALUE<TAB>...`). `syn compile` lists each relation as `rel NAME(…) · N rules`.

### A program's own reasoner, built (step 11)

A program can replace one of the reasoner's decisions or walks for its own checks:

```
program denials
use reason
override kernel edge(same_source, no_longer, denial_later, never_together: bool) -> Judgment
  if same_source or never_together then nothing else clash
expect impact("Ledger DB").*.entity has ["Checkout Service"]
```

Here a later "no longer" from another source clashes with the relation it denies instead of retracting it, so the relation is still walked, and `impact` reaches through it.

**The language** (`src/formats.cpp`, `src/syncode.cpp`):
- **`use reason`** puts `src/reason.syn`'s declarations in the program's scope: its nine kernels, its enums and records, its input relations and its relations with their rules. The library's lines are read after the program's; a problem on one of them is told at the `use` line, by its line in `src/reason.syn`.
- **`override enum | type | fn | kernel | rel NAME …`** declares NAME in place of the library's. The library's declaration is left out, and with `override rel` so are its rules: the program gives its own. Every library rule that reads the name reads the program's.
- **A `derive` for a library relation adds a rule to it**, without `override`.
- **Problems**, each at its token:
  - `override replaces one of src/reason.syn's declarations: write use reason first`;
  - `src/reason.syn declares no kernel nope: there is nothing to override (declare it without override)`;
  - `edge is a kernel in src/reason.syn: write override kernel edge`;
  - `edge is declared by src/reason.syn (use reason): write override kernel edge to replace it`;
  - `relation is the knowledge's input: the engine fills it, so a program reads it as src/reason.syn declares it`;
  - `a rule is not overridden: override rel NAME replaces the relation with its rules, and a derive adds a rule to it`.

**The library a program makes** is checked as `src/reason.syn`'s is (`qr::make_library`): each kernel's bits against those the reasoner gives and reads, the six relations the engine reads by their fields and types, and `Judgment`'s `retraction` and `clash`. A problem is told at the override of the declaration it is about (`kernel owner reads 2 bits and writes 2; the reasoner gives it 3 and reads 2`; `the engine reads relation stale_dependency(edge: int), not (d: int)`), else at the `use` line.

**`syn.check` with `use reason`:**
- **The program's library in place.** While the check runs, `qr::active` points at it: `qr::decide` reads its kernels' tables, and the engine's passes run its rules (the shared run is rebuilt for a library that is not the one it was made with). The check runs on a copy of the knowledge with no derived structures, so the session's knowledge and caches are left as they were, and the built-in library is back when it ends.
- **What it reports** (`library`): each override, and for a kernel the input patterns whose answer is not `src/reason.syn`'s (`edge`: 2 of 16 above); the engine's six relations counted on the knowledge under each library (`walkable`: one more above); and the library's compile and table time.
- **Under the strategies:** the QPU reads, for each kernel the program overrides, the table decoded from that kernel's own circuit (its Reed–Muller form synthesized from its table, run on the fused CPU executor), and the built-in circuits' tables for the others. It agrees with the classical run line by line. WebGPU does not run: the GPU's tables are the built-in kernels', and it says so.
- **`syn.compile`** gives `use` (its line and the overrides) and marks each library declaration with `"from": "src/reason.syn"` and its line there. **`syn.query`** runs the library's rules with the program's: `syn query FILE cycle` lists the knowledge's dependency cycles. The CLI's `syn compile` prints the `use` line and the program's own declarations only.
- **The editor:** `use` and `override` have hovers and completions. A library declaration a program's line names is a symbol at the `use` line, its hover giving its line in `src/reason.syn`.

**Checked** (`tests/synlang_test.cpp`, `tests/store_test.cpp`): every problem above at its token; a library rule broken by an override, told at the `use` line; the compile's overrides and library lines; the library's `retracted` and `clashes` through `syn.query`; on a relation and a later denial of it from another source, `use reason` alone giving the built-in answers, the overriding `edge` (2 patterns of 16) and an overriding `walkable` each walking the denied relation, and a `derive` that narrows `walkable` again; the strategies (classical and QPU agree, WebGPU says why not); and afterwards the session's answers as before and `qr::active` empty. The CLI compiles a `use reason` file and queries its `cycle`.

**Measured:** making a program's library (compiling `src/reason.syn` with the program and tabling its nine kernels) takes 6.1 ms; the check above, with its library, 8.3 ms.

### Replaying a derived program, faster (with step 5)

A store loads its program by replaying its segments. When a segment holds derived state (fuses and kernels the compiler writes as ops), the loader used to rebuild that state and then apply the whole op list again, to check that it matched. Now the loader applies each segment once, in place, and checks it by digests, as the compiler does:
- **Incremental digests.** `apply` reports the keys it changed. The loader re-hashes only those items and reuses every other digest, including a fuse whose ops are unchanged.
- **The digest check runs on a helper actor.** Each segment's ops digest is checked by a background actor, and the load joins them all at the end. The check is off the critical path.
- **Lanes in parallel.** A view's lanes are built in a `parallel_for`. The what-if map is built only for the ids a what-if names.
- **Actors.** An idle helper reads the ready list before it writes it. Stats counters are relaxed and each on its own cache line, as are a launch's shared counters. Spin counts are summed locally and added once.
- **Hashing and formatting.** SHA-1 keeps its message schedule in a 16-word ring. Hex, padding and JSON integers are written without `snprintf`. Digests sort by an 8-byte key prefix first.

A check build compared the fused path with the old one over every segment of the full engine suite: the state, view and digests were equal. The program's bytes are unchanged.

**Measured** (a program of 3,000 entities over 8 commits; instruction counts on 1 thread):

| | Before | After |
|---|---|---|
| Instructions, loading 1,000 entities | 5.22 G | 3.13 G (−40%) |
| Instructions, compiling | 14.60 G | 13.68 G (−6%) |
| Cold load | 3,356–4,025 ms | 1,576–1,781 ms |
| 4 loads, one process | 1,946 ms | 1,429 ms |
| 4 loads, materialized | 1,330 ms | 981 ms |
| Load, 1 thread | 3,435 ms | 2,398 ms |
| Compile | 5,912–6,184 ms | 4,799–4,956 ms (−19%) |

The rest of compile's time goes to: building each statement table (18%, a JSON round trip), reason digests (14%), sorting digests (about 7%) and `snprintf` (5%).

### Open questions
- ~~How much prose fits a small predicate vocabulary?~~ Measured (step 5): 55% of the demo's statements are exact or typed, and 78% have a term. Of FineWeb-Edu's 4,623 statements, 16 have a term and none is exact or typed.
- ~~Is a hand-written statement's provenance its `.syn` file and line?~~ Yes (step 4): a citation names the program's ref and the line that states it, with that line's offset and length.
- Do we version the predicate vocabulary with the analyzer (the `analyzer` and `schema` metas), or per program? Today the key seed is its version (1).
- Should a typed statement whose sentence is not its text keep its term too (a budget scoped to a phase, *Checkout Service latency is 200 ms.*)? It would need the words its sentence lacks beside the term. On the demo that is 5 statements; on FineWeb-Edu, none.
- ~~How far should `.syn` go beyond knowledge, toward kernels and circuits users define themselves?~~ Step 8 makes kernels code (`kernel`), compiled to tables and circuits, and the reasoner's own nine are written that way. Steps 9 and 10 add relations and rules, and the engine runs its walks from them.
- ~~Should a program redefine one of the reasoner's decisions or walks for its own checks?~~ Yes (step 11): `use reason` and `override`; `syn.check` runs the reasoner with the program's library in place.
- ~~Cycles from the rules need a component relation that is not quadratic.~~ Done (step 11): `= components(R)`, linear in R; the engine reads its cycles from it.
