# Synaptic: smaller programs, and a language that compiles to them (exploration)

Status: an exploration, not a plan of record. Step 1 (assembly) is built; nothing else here is. Numbers are measured on the 2.0 branch at 2ea0c8f, with the same 8 long and 20 shorter FineWeb-Edu documents the suites use.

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

1. **Load the circuits without the tables.** Format 4 already writes each segment's sources in a part of their own. If the store keeps the tables in their own blobs, load and run reads only the circuits (0.35× the text). It fetches the tables only to grow the program, cite, or check a citation. Total bytes don't change, but the "just load and run" path gets three times smaller.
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
| Assembly | `.syna` | yes (step 1) | one op per line; the assembler round-trips it byte for byte |
| Source | `.syn` | no | declarative: entities, statements, relations, rules, budgets, what-ifs, questions |

### A sketch of `.syn`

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
- **Rules, budgets and hypotheses as code.** The page's rule builder would emit `.syn`, and the CLI would compile it.
- **Readable diffs.** A branch's knowledge would show as text diffs in review, not as binary program diffs.
- **A target for agents.** An LLM or a tool writes `.syn`, and the compiler checks it: the entities resolve, the units agree, the bounds parse, and the three strategies agree.
- **Golden sets as programs.** `expect ask …` cases are checked when a program compiles.
- **Smaller programs** for structured knowledge (section 1, lever 2).

### Steps, smallest first
1. **Assembly** (done). `meaning-cli synprog disasm` prints a whole program as `.syna`, and `synprog asm` writes it back to the same bytes; the engine ops are `synprog.disasm` and `synprog.asm`. The assembled program is read and checked as any program is, and an operand the wire can't hold is refused at its line. Tested over the demo in every codec and with branches, formats 1 to 3, undeflated, stress, a store's own program and the 8 long FineWeb-Edu documents.
2. **Split loading.** Store each commit's statement tables in their own blob, so load and run reads only the circuits. Measure the load path's bytes and time.
3. **Leaner tables.** Drop what the witness ledgers hold, write the tables as typed columns, and decide the hash width (48 bits is the narrowest safe at the 1 GiB scale). Target from section 1: about 0.8× the text on long prose.
4. **`.syn` for what people already write:** rules, budgets, what-ifs and questions. The page's builder and the CLI emit and compile it.
5. **Typed predicates and an entity schema.** Statements with structural identity; measure how much of the demo and the FineWeb corpora the analyzer can express this way, and the bytes it saves.
6. **The analyzer emits `.syn`.** Programs keep structural statements wherever they fit, and hashed prose only where they don't.
7. **Tooling:** an editor panel on the page with live parity, and a language server.

### Open questions
- How much prose fits a small predicate vocabulary? It's likely high for engineering text (the demo: services, metrics, budgets) and low for FineWeb-Edu. Step 5 measures it.
- Is a hand-written statement's provenance its `.syn` file and line, with no source text at all? That changes what a citation means.
- Do we version the predicate vocabulary with the analyzer (the `analyzer` and `schema` metas), or per program?
- How far should `.syn` go beyond knowledge, toward kernels and circuits users define themselves?
