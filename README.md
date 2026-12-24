# meaning

Text in, its meaning out. The meaning engine reads text and keeps only what it means: the names of the things it names and
the facts it states between them, each with where it was first read (the source's SHA-1 and the offset of its sentence). No
sentence, no word and no wording is kept. What it keeps is one program file per branch holding every fact it read (no limit
is put on its size: 10.7 MB of FineWeb-Edu gives a program of 2.2 MB, 1/5.0 of the text);
running the program works out what follows from them, which is never stored.

The engine is a [Conforma](https://github.com/svr-net/conforma) program (`src/engine/*.conforma`), compiled ahead of time by
the Conforma compiler of the `conforma/` submodule into one native executable, `meaning`, and into a WebAssembly library for
the page. It reads text by a link grammar: the Link Grammar project's English dictionary (`grammar/`), linked by Conforma's
`std:links`; nothing is learned and nothing is counted. The only C++ of its own splits a datasets-server answer into its
texts (`src/bridge.cpp`, through Conforma's `extern`).

Release 6.5.0, program format 5, built with Conforma 3.3.0. Every release passes the quality gate of `tests/quality` (below),
and carries its report.

## How it works

1. **Read.** Each sentence is read by the English dictionary of the Link Grammar project (`grammar/README.md`), linked by
   Conforma's `std:links`. The dictionary is a fixed set of definitions written by people: a word is a placeholder of the
   links it may make to its left and to its right (a verb wants a subject to its left and may take an object to its right),
   and a sentence is read by linking its words so that every definition is met. Every linkage of the least cost is kept,
   and none is put before another: a fact is what all of them say. The reader (`src/engine/reader.conforma`) takes a fact
   wherever the links join two names: a noun (a kind of thing, by its base form) or a proper noun (an individual, as
   written), with the words linked to it as parts of one name. Its kind is the grammar's: the link types between the two
   names and the base forms of the words on the way ("Paris is the capital of France": `S O M J`, "be capital of"; "Marie
   Curie was born in Warsaw": `S P MV J`, "be born in"; "sports such as tennis": `M J`, "such as"). The engine holds no
   list of relations: each kind is kept once, in the program, as the text gives it. A verb linked to "not" denies a fact;
   a modal says it may hold. A number can be the object ("Homer died in 1910"), or a figure ("the population of Paris is
   2,100,000").
2. **Stream.** A source is read 64 KiB at a time and cut into parts of at most 64 KiB, each ending at a line or sentence end;
   64 parts are read together on every thread (`par_collect`). The SHA-1 of the source's text is worked out as it streams
   by. Every fact read is kept, and memory stays bounded however long the source: past twice `--track-max` facts (16,777,216
   by default; the page holds at most 1,048,576, as its WebAssembly memory stops at 2 GiB) the facts that come first in a
   fixed order are kept. That cap is the only reason a fact is let go.
3. **Keep.** A program holds names (each an individual or a kind), facts between names, values or dates, and the place each
   fact was first read. A fact read again is the fact already held: nothing is counted. Names that differ only in case are
   one name ("INDIA" in a headline, "India" in the text): it is spelled the way, of those read, with the most lower-case
   letters (then the first in byte order), whatever order the text came in, and a question finds it in any case.
4. **Write.** The file is Conforma's binary format: a header, then records of packed values, each framed by a kind, a length
   and a CRC-32; the names and facts are columns compressed with DEFLATE; a SHA-256 digest ends it, and an Ed25519 signature
   when a key is given. It holds every fact read, each with the byte offset of its sentence: no limit is put on its size,
   and none can be asked for, so that meaning and reasoning have all the text said; the file is as small as those facts make
   it. Files that releases before 4.6 held to a size (`--ratio N`) may store the 2^g-byte window a sentence starts in (its
   grain g, at most 12: 4 KiB); they are read, and written again with that grain.
5. **Run.** Running a program places its names in a Conforma space of nested spheres
   (`space Meaning { dim: 16, model: spherical, channels: grade, ... }`). The tree is the kinds: stated by the grammar's
   copula and apposition ("a poodle is a dog", "Rex, a poodle"). No other kind of fact places a name or makes its object
   follow up: which kinds do (as "be located in" holds of what holds a place) is to be found from the facts, not listed by
   the engine; until then such a fact is stated, asked and walked by `path`, and places nothing. The tree lies in a world
   sphere on its own axis; whatever holds something is one
   sphere. A name with one holder is proposed inside it, siblings in directions at least 45 degrees apart; a name with
   more has no first holder: it is proposed among them all. A conformal map cannot keep every pair of spheres nested or
   apart, so spheres may cross: a sphere leans toward the nearest of the spheres it shares a member with (mammal and
   pet share dog), and Conforma puts a name with two holders or more where as many of them as can cross
   (`fit_caps`), which ones decided by where they lie, never by their order; a holder it cannot be put in is followed by
   the stated edge, so none is lost. Nothing is counted and no holder is ranked above another. The links are
   Conforma's: the space keeps a router channel for each grade, links each sphere to the smallest spheres that hold it and
   to those it crosses (`meets`, inside and overlaps), and `over` and `under` walk those links up and down without
   scanning the space. Two places lie apart when neither holds the other and nothing lies in both, whether or not their
   spheres touch. The spheres go in 4,096 to a message (`fit_caps`) and come out the same way (`remove_all`), and
   the space keeps the smallest search graph Conforma allows (`M: 2, ef_construction: 2`): nothing searches it by nearness. A poodle is a dog, a dog a mammal and a pet, so a poodle is a pet, a mammal and an animal.
   When the whole program is placed (`space` with no name), every name is an entry of the space and every fact between two
   names is an edge of it. A name that holds nothing is a point where the spheres of what holds it overlap (`fit_caps`
   with a radius of 0: Conforma chooses where by the spheres, not by their order); a name in no tree is a point on the
   band between the worlds, inside no sphere. Each fact between two names is an edge from its subject's entry to its
   object's, tagged with its kind (and whether it is denied or only possible), found from either end (`edges_of`).
6. **Expand what is asked.** The space is not stored: a question places the names it needs, those that hold what it names and
   those they hold, walks the space, and leaves it empty for the next. `path` and `impact` follow the facts between names
   from the program itself. A file holds the facts and nothing worked out from them, so it is as small as they are and
   never disagrees with the release that runs it. The page and `meaning serve` keep a program decoded between questions (a
   pinned Conforma actor, `Held`): only the first question reads the file.
7. **Math.** The engine's math (its 16-dimensional vectors, and every distance, product and fit of the space) is Conforma's
   fused kernels: each is one description that every math backend reads alike, and the host injects the backend.
   `CONFORMA_MATH=gpu meaning ...` chooses it for the executable, and the page takes `?math=gpu` (`loadMeaning({ math })`);
   without a choice, Conforma's compiled loops run on the CPU. `gpu` takes the host's GPU device, else a Vulkan GPU (in a
   Conforma built with it), else the browser's WebGPU (on the page), else the GPU simulated on the CPU; `qpu` takes the host's QPU device, else the QPU simulated on
   the level `gpu` took. `version` ends with the level that ran (`math qpu simulated on the gpu simulated on the CPU`). Every
   level of `gpu` gives the CPU's digits, so the program file and the answers are the CPU's, byte for byte. The QPU's
   circuit gives a dot product digits of its own (a few units of 2^-52), so a space differs in its last digits: the file is the
   CPU's, and the tests check that the answers are too.

## The file

| Record | Holds |
|---|---|
| `CFMEANING`, format | the header |
| `H` | 0 (the ratio a file was held to by releases before 4.6); the bytes of text read, the parts, the facts read and let go; the counts of names, facts and sources; the previous version's digest; the grain of the offsets |
| `S` | each source: the SHA-1 of its text, its length and the SHA-256 of the grammar that read it |
| `N` | the names in byte order, front-coded, each marked kind or individual |
| `R` | the kinds of fact, each once (the grammar's path and words), in byte order |
| `F` | the facts as columns: runs of one kind, objects and subjects as differences, flags (denied, hedged), source and offset, values and dates; the objects, subjects and offsets as byte planes (each byte place of the numbers apart, for DEFLATE) |
| `E` | the SHA-256 of every byte before it |
| `K` | (signed versions) the signer's Ed25519 public key and its signature of the digest |

A file that fails a check (a CRC, the digest, the signature, the order of names, a fact written twice, a count) is refused
whole. A file written before 6.0.0 may hold the space its facts expand into (a `G` record before `E`): it is passed over, and
gone when the branch is next written. A file of format 4 is read: its sources name no
grammar. Files of formats 1 to 3 hold the relations of a rule reader this release does not have, and are refused with the
advice to read their sources again. The SHA-256 is checked once over the whole file; a record's CRC is checked only when it fails. A branch's file is written beside it, forced to the device and renamed over it, so a reader sees one version or the
next; each version names the digest of the one it replaced.

## The executable

```
meaning [--threads N] [--repo DIR] [--branch NAME] [--file FILE] [--key FILE] [--trust KEYS] COMMAND [ARGS]
  put [--grammar SHA256] [FILE|-]
                              one source into the branch
  ingest [--rows] [--commit-bytes N] [--max-segment N] [--batch N] [--track-max N] [--grammar SHA256] [FILE...|-]
                              sources streamed in; with --rows each FILE is a datasets-server answer (FineWeb-Edu's /rows
                              or /filter) and its source the texts of its rows; with --grammar, read by the grammar the
                              store keeps under that SHA-256
  info | verify | sources | facts [--fields] [N] | entities [N] | findings [N]
  ask NAME [--limit N] | path A B | impact NAME [HOPS] [--limit N] | space [NAME] [--limit N]
  serve                       questions on standard input, one a line, fields separated by tabs (ask NAME [LIMIT],
                              impact NAME [HOPS [LIMIT]], findings [LIMIT], path A B, space [NAME [LIMIT]]), each
                              answered from the program read once, then a line "."
  branches | branch NAME [FROM] | delete-branch NAME | merge NAME | export [FILE] | import [FILE|-]
  keygen [FILE] | version
```

The store is `--repo` (default `$MEANING_REPO`, else `./.meaning`): one `<branch>.meaning` per branch, and the grammars
that read their sources, each once as `<SHA-256>.grammar`, and nothing else. The program files hold no words; a grammar
does, and is kept so that a source can be read again by the grammar that read it. Each source names its grammar (`sources`,
`info`), and `verify` checks that the store keeps each grammar the branch's sources name and that its bytes are what its
name says. `MEANING_GRAMMAR` names the grammar the reader reads with (else `/app/build/en.grammar`, where the Dockerfile
puts it; `make tools` gives it beside the executable; without either, the one the store keeps that read the branch's last
source); `--grammar SHA256` reads with one the store keeps. `facts --fields` gives each fact's subject, denial, hedge, kind path, kind words,
object and place, separated by tabs.
`CONFORMA_MATH` (`cpu`, `shared`, `gpu` or `qpu`) is the math backend the engine's kernels run on; a name that is none of
those stops it.
`--threads` is the threads the text is read on (default: one for each processor of the machine). `space` gives the space a question about NAME runs in (every name
without one) as Conforma holds it, in lines of fields separated by tabs: each sphere (its tree, name, depth, radius, top
layer of the search graph, the spheres the space links it into, the holders it lies in by the stated edge alone, and the
spheres it crosses), the names that hold nothing in each, the search graph's links on each layer, how many entries and
edges the space holds, and how many spheres lie where two holders or more cross, how many holders are followed by the stated edge alone and how many names found no place;
the page draws it. Findings are: a fact stated and denied; a denial of what follows in
the space; two figures or two dates of one kind for one thing; names on a cycle.

```
$ meaning put tests/texts/world.txt
$ meaning ask poodle
poodle (kind)
  stated
    poodle be dog	0289e1ca65ff:235
  follows
    poodle be mammal
    poodle be animal
    poodle be pet
  is         dog, mammal, animal, pet
```

## The page

`index.html` runs the same Conforma program compiled to WebAssembly (`src/engine/lib.conforma`, `export def` functions)
through `meaning.js`, which only moves strings and bytes across. A source is fed in pieces of a mebibyte; between pieces the
engine keeps what it read, never the text: a small state, a log of the facts of the parts read since its program was last
brought up to date, and that program, brought up to date once the log holds 16 MiB. So a piece takes as long however much
came before it. The page shows how much of a file it has read. A file named `.json` or `.jsonl` is read as rows (the
`"text"` values). Each branch's program file is kept in the browser's IndexedDB. A branch's program is
decoded by its first question and kept for the next ones, until the branch is written again. The page draws the space a question runs in
(`space`): the spheres inside one another by the links Conforma's space keeps, and its search graph a band for each layer;
clicking a sphere shows what holds it (`over`) and what it holds (`under`). It draws the example text when it loads. `?math=gpu` (or `shared`, `qpu`) runs the engine's kernels on that math
backend; the version at the foot of the page names the level that took them.

## Measured

Release 6.5.0, the native executable, 4 processors, `ingest --rows`, one run each with nothing else running:

| Text | Read and written | Peak memory | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 17.8 s | 605 MiB | 484,790 | 1/4.2 | 42,860 | 26,573 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 103.7 s | 753 MiB | 2,394,972 | 1/4.5 | 227,367 | 113,373 | 0 |

A question in a process of its own (`ask water`, `ask dog`, `path dog animal`, `impact water`, `findings`) takes 0.4 to 0.8 s
and 100 to 134 MiB on the 10.7 MB program. Release 6.0.0 stopped storing the space a program's facts expand into; what that
does to a question was measured with it, on the program it read from the same 10.7 MB and on one of 1,800,156 facts read by 5.3.0's reader from
99,291,292 bytes (131,142,370 bytes with its space, 16,619,508 without):

| Program | With the space stored | Without |
|---|---:|---:|
| 200,568 facts, every question | 1.6 to 1.8 s, 328 to 342 MiB | 0.4 to 1.0 s, 94 to 119 MiB |
| 1,800,156 facts, `ask` and `path` | 11.2 to 14.0 s, 2,234 to 2,236 MiB | 3.4 to 4.0 s, 492 to 728 MiB |
| 1,800,156 facts, `impact`, `findings` | not measured | 4.6 s, 17.2 s |

- **What is lost:** speed on a large program when one process answers many questions. With `meaning serve` on the 1,800,156
  facts the first question took 9.8 s with the space and 3.4 s without, but each `ask`, `path` or `impact` after it 0.6 to
  1.5 s with and 1.2 to 2.5 s without, and `findings` 6.3 s with and 14.9 s without. On the 200,568 facts the questions after
  the first took 0.08 to 0.22 s with and 0.09 to 0.58 s without.
- **The answers are the same:** `ask` of eight names with no limit, `path`, `impact` and `findings` gave the same lines as
  a build of the same reader that stored the space, on a file it wrote; `ask` lists some in another order.
- **Speed:** about 100 KB/s on the 4 processors (6.0.0 read 60 KB/s). At that rate
  50 GB would take about six days. Not run beyond 10.7 MB: not verified. The page's engine (WebAssembly, one thread, under
  Node.js) read 1,000,000 bytes in 40.7 s at 521 MiB.
- **Long headings:** a table of contents of 231 words, nearly all capitalized, is one sentence no linkage links whole:
  reading it alone takes 8 s and 605 MiB (measured with 6.2.0).

Release 5.0.0, which reads with the grammar: the 1 GiB of FineWeb-Edu below (`ingest --rows`, the native executable, 4
processors, `--threads 8`) took 1,159 s and gave a program of 128,482,600 bytes (1/8 of the text): 15,513,228 facts kept of
20,427,246 read, none let go, 3,015,042 names (1,827,639 kinds, 1,187,403 individuals). Release 4.3 read the same text in
51.5 s into 183,677 facts (1/538). Of 2,000,000 of the facts, 945,783 are a noun's prepositional phrase (`nmod`: "of" 381,109,
"in" 116,438, "for" 66,671), 251,894 a verb's object, 215,721 appositions and 383,318 a verb's other phrases. The container
held 1.89 GiB when looked at 18 minutes in; its peak was not measured. A program of more than 2,097,152 facts is written
without its space, so this one is. Not measured: the page's engine at this size, and the 10 GiB.

Release 5.1.0, which stores every name as an entry of the space and every fact between two names as an edge of it: the first
99,291,292 bytes of the same text (`ingest --rows --commit-bytes 2000000000`, so the program is compiled once, at the end),
the executable, 4 processors, one run each. 1,660,970 facts, 437,699 names; the answers of `ask student`, `ask dog`,
`path dog student`, `path water plant`, `impact water` and `impact child` are the same from both releases.

| Release | Read and compiled | Peak memory | Program bytes | Entries of the space | A question | Its peak memory |
|---|---:|---:|---:|---:|---:|---:|
| 5.0.0 | 150.5 s | 1,238 MiB | 30,154,340 | 89,404 (the spheres) | 2.4 to 5.0 s | 484 to 739 MiB |
| 5.1.0 | 160.4 s | 2,129 MiB | 89,576,415 | 438,150 (every name) | 7.6 to 9.0 s | 1,598 MiB |

A question in 5.1.0 loads the whole space, edges and all, where 5.0.0 loaded the spheres and read the facts it needed; of the
149 MB the space and its trees take unpacked, the entries are 87 MB (198 bytes each) and the edges 21 MB. Not measured: the
page's engine, and the 1 GiB.

Release 5.2.0, which keeps the grammar in the store: the same 99,291,292 bytes, one run, read and compiled in 184.5 s at a
peak of 2,184 MiB, into a program of 89,576,450 bytes (35 more than 5.1.0's: the source names its grammar) with the same
1,660,970 facts and 437,699 names, and the grammar, 24,315,256 bytes, kept once beside it. Hashing and keeping the grammar
added 0.25 to 0.31 s to a `put` of a small text (462 and 512 ms in 5.1.0, 715 and 820 ms in 5.2.0, two runs each).

Release 5.3.0, which reads by the English definitions (`src/engine/english.conforma`) and the Link Grammar dictionary's word
classes instead of the grammar learned from the treebank, the executable, 4 processors, one run each:

| Text | Read and compiled | Peak memory | Program bytes | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|
| the first 99,291,292 bytes, compiled with its space | 89.8 s | 2,548 MiB | 131,142,370 | 1,800,156 | 686,827 | 0 |
| 1 GiB (1,073,743,240 bytes), without its space | 364.9 s | 5,454 MiB | 81,738,202 | 9,553,237 | 2,140,457 | 8,388,750 |

- **Speed:** the 1 GiB is read in 365 s, where 5.0's grammar took 1,159 s; the definitions alone read 1.52 MB/s on one
  thread (11,909,887 bytes in 7.8 s).
- **Facts let go:** the 1 GiB gives 20,893,325 facts read, about 17.9 million of them different, more than twice
  `--track-max` (8,388,608): past that, the facts that come first in a fixed order are kept and the rest let go, as item 2 of
  "How it works" says. Raise `--track-max` to keep them, with the memory that takes; not measured.
- **Questions on the 99 MB:** `ask student`, `ask dog`, `path dog student` and `impact water` took 8.6 to 10.8 s each, at
  2,232 MiB, loading the whole space.

Native build (`docker build --target tools`), a machine of 4 processors. Release 4.0, with the 1/1000 budget it enforced:

| Text | Text bytes | Program bytes | Facts kept | Time | Peak memory |
|---|---:|---:|---:|---:|---:|
| synthetic, dense with distinct facts | 52,428,828 | 52,411 | 6,165 | 8.0 s | 171 MB |
| synthetic, tests/cli.sh | 9,980,298 | 9,952 | - | - | - |
| FineWeb-Edu samples (28 documents) | 536,134 | 1,228 | 54 | - | - |

Reading 10 MiB of the dense text took 3.2 s on no extra thread and 2.3 s with `--threads 8`. Peak memory grows with the facts
held (at most twice `--track-max`), not with the text. Larger inputs (50 GB) were not run: not
verified.

1 GiB of FineWeb-Edu (the first 225,303 documents of sample-10BT, 1,073,743,240 bytes of text as JSON lines, `--rows`), the
same machine: a program of 1,073,737 bytes (1/1000), 83,977 facts kept of 213,746 read, 91,346 names; the same file on every
run below.

| Path | Time | Time per 16 MiB | Memory |
|---|---:|---:|---:|
| executable, 4.0.0 | 44.9 s | - | 356 MiB at most |
| executable, read into the branch's program | 44.8 s | - | 295 MiB at most |
| executable, columns written item by item | 44.5 s, 42.6 s | - | 114 MiB, 116 MiB at most |
| page's engine under Node.js, 4.0.0 | 805.9 s | 1.5 s rising to 22.7 s | 839 MiB at the end |
| page's engine under Node.js, the log | 86.2 s | 1.3 s throughout | 340 MiB at the end |
| page's engine under Node.js, columns item by item | 84.3 s | 1.2-1.3 s throughout | 225 MiB at the end |

For the executable, the most memory the process held (getrusage); for the page's engine, the memory of the Node.js process
when the source was in (a WebAssembly memory only grows, so it holds the engine's most). The names' and facts' columns are
written and read item by item, in the bytes `pack` gives them: Conforma's `pack` makes a value of every item first, about 50
bytes of memory for each byte written (the facts' columns, 2.1 MB here, took 110 MB). Loading the 1 MB program (`verify`)
took 78 MiB and 0.4 s with `unpack`, 56 MiB and 0.2 s now. The runs above are before release 4.1.

Release 4.1: the facts held follow the budget, and the facts kept first are those that add no name. FineWeb-Edu as above
(1 GiB) and its first 2,247,425 documents (shards 0000-0003, 10,737,421,946 bytes of text, 10 GiB), the same machine:

| Text, path | Program bytes | Facts kept of distinct | Names | Time | Memory |
|---|---:|---:|---:|---:|---:|
| 1 GiB, executable | 1,072,498 (1/1001) | 115,420 of 183,677 | 65,613 | 52.1 s | 114 MiB at most |
| 10 GiB, executable | 10,737,250 (1/1000) | 1,184,744 of 1,576,916 | 502,608 | 564.4 s | 299 MiB reading, 782 MiB at most (writing) |
| 10 GiB, page's engine under Node.js | the same file | the same | the same | 1,098.5 s (1.2-1.9 s per 16 MiB) | 1,109 MiB at the end |

Before 4.1 the 1 GiB gave 83,977 facts and 91,346 names in 1,073,737 bytes, and the 10 GiB 133,705 facts and 118,194 names
in 1,578,155 bytes (1/6803): the facts held were bound at 131,072 whatever the text, and the order kept first what places
something, so the budget went on names said once. Against a program of every fact read from the 10 GiB (`--ratio 1`,
16,378,279 bytes), the 4.1 program holds 81-100% of the facts about each of 15 common names (water, dog, cancer, DNA, Paris
and others; median 90%); a program of the same bytes in the 4.0 order held 51-89% (median 59%).

Release 4.2: the trees from the reader's schema, the links Conforma's space keeps (`channels: grade`, `over`, `under`), the
spheres put in 4,096 to a message (`insert_caps`) and the smallest search graph. Questions on the 10 GiB program, the native
build on the same machine, each answer the same as 4.1's line for line:

| Question | 4.1 | 4.2 | Memory (4.2) |
|---|---:|---:|---:|
| `ask water` | 42.6 s | 13.6 s | 542 MiB at most |
| `ask dog` | 16.4 s | 8.2 s | 492 MiB at most |
| `ask Paris` | 6.8 s | 6.0 s | 472 MiB at most |
| `impact water` | 11.6 s | 5.8 s | 412 MiB at most |
| `path dog animal` | 2.4-2.8 s | 2.6-3.4 s | 412 MiB at most |
| `findings` | 2,858.5 s | 228.1 s | 774 MiB at most |

4.1's `findings` ran for part of its time beside other runs on the same 4 processors. With the default search graph
(`ef_construction` 200), stack samples of `ask water` were mostly the space building that graph for each sphere, which no
question searches (56.3 s, one sphere a message); with the smallest graph and batches, mostly Conforma linking each sphere
to the smallest spheres that hold it.

Release 4.3: no budget unless one is asked for (`--ratio N`), so every fact read is kept; the facts held in memory are capped
at 8,388,608 by the executable (a fact is let go only past twice that) and 1,048,576 by the page. The file is format 2: the
columns of objects, subjects and offsets stored a byte plane at a time, and offsets made coarser (`grain`) only when a budget
needs it. FineWeb-Edu as above, the same machine, built on Conforma 0.10.0:

| Text | Program bytes | Facts kept | Names | Let go | Time | Memory |
|---|---:|---:|---:|---:|---:|---:|
| 1 GiB, executable | 1,994,850 (1/538) | 183,677 | 157,639 | 0 | 51.5 s | 114 MiB at most |
| 10 GiB, executable | 16,057,321 (1/668.7) | 1,576,916 | 1,003,531 | 0 | 513.3 s | 294 MiB reading, 730 MiB at most (writing) |
| 10 GiB re-fit with `import --ratio 1000` | 10,737,406 (1/1000) | 1,366,254 | 689,089 | 210,662 | 74.7 s | 1,148 MiB at most |

Every fact of the 10 GiB took 16,378,279 bytes in format 1 (4.1, `--ratio 1`) and takes 16,057,321 in format 2. Held to
1/1000, 4.3 keeps 1,366,254 facts where 4.2 kept 1,184,744 in the same bytes, the offsets of provenance made coarser to a
4 KiB window (grain 12) before any fact was let go. The page's engine was not run on the 10 GiB for 4.3: not verified; past
1,048,576 different facts the page lets some go.

Questions on the 10 GiB program of every fact (1,576,916 facts, 1,003,531 names; 4.2's held 1,184,744 and 502,608), built
on Conforma 0.11.0, the same machine:

| Question | 4.2 | 4.3 | Memory (4.3) |
|---|---:|---:|---:|
| `ask water` | 13.6 s | 12.2 s | 676 MiB at most |
| `ask dog` | 8.2 s | 8.6 s | 606 MiB at most |
| `ask Paris` | 6.0 s | 8.8 s | 583 MiB at most |
| `impact water` | 5.8 s | 7.6 s | 583 MiB at most |
| `path dog animal` | 2.6-3.4 s | 4.2 s | 583 MiB at most |
| `findings` | 228.1 s | 162.5-181.6 s (three runs) | 955 MiB at most |

The answers differ from 4.2's: the program holds a third more facts. Built on Conforma 0.10.0, `findings` on this program
did its work and never exited: an actor of the space gave up its turn as a message came in and left it unrun (fixed in
Conforma 0.11.0). The asks gave the same answers line for line on both; on 0.11.0, `ask water` took 9.6-11.0 s where it took
16.4-17.8 s on 0.10.0 (three runs each, taking turns), a new sphere looking for what it holds from the sphere that holds it.

Release 4.4: one sphere for each name that holds something, built on Conforma 0.12.0. A name with two holders lies where
they cross (`fit_caps`) and a holder it does not lie in is followed by the stated edge; through 4.3 it was placed again
under each holder, and past some limits not at all. The same program of every fact of the 10 GiB, the same machine:

| | 4.3 | 4.4 |
|---|---:|---:|
| Spheres | 622,647 (copies counted) | 194,190 |
| Names in the lens of their holders | - | 1,797 |
| Holders followed by the stated edge | - | 33,455 |
| Names that found no place (answered by their stated edges) | - | 828 |
| Every sphere placed (`space`) | - | 23.6-24.0 s, 853 MiB at most |

| Question | 4.3 | 4.4 | Memory (4.4) |
|---|---:|---:|---:|
| `ask water` | 12.2 s | 7.4 s | 624 MiB at most |
| `ask dog` | 8.6 s | 6.2 s | 592 MiB at most |
| `ask Paris` | 8.8 s | 7.6 s | 583 MiB at most |
| `impact water` | 7.6 s | 5.2 s | 583 MiB at most |
| `path dog animal` | 4.2 s | 3.2 s | 583 MiB at most |
| `findings` | 162.5-181.6 s | 65.6 s | 745 MiB at most |

What follows is now whole: `ask water` gives 651 lines where 4.3 gave 343 (312 new, 4 gone), each new one through stated
facts (water found_in Africa: water found_in food, food located_in Korea, Korea located_in Asia, and on to Africa through
places the reader misread). `findings` gives 7,753 where 4.3 gave 8,602: 860 fewer "placed apart", whose two places share
another name (Asia and South Asia share 814), 3 more, and 8 more "denied, yet follows". With Conforma 0.12.0's first walk
(from the spheres nothing holds, 450 directions) placing every sphere took 118.1 s. The 828 names that found no place each
lie in a sphere that a larger sphere, placed later and crossing it, almost covers.

Release 4.4.1, built on Conforma 0.12.1: every name finds its place. Conforma's `fit_caps` puts a sphere where it crosses
no sphere past its centre (neither holds the centre of the other), so a sphere crossed by a larger one placed later keeps
room for what it holds. The same program, the same machine:

| | 4.4.0 | 4.4.1 |
|---|---:|---:|
| Spheres | 194,190 | 195,018 |
| Names that found no place | 828 | 0 |
| Names in the lens of their holders | 1,797 | 1,728 |
| Holders followed by the stated edge | 33,455 | 39,006 |
| Every sphere placed (`space`) | 23.6-24.0 s, 853 MiB at most | 19.2 s, 839 MiB at most |

| Question (one run each) | 4.4.0 | 4.4.1 | Memory (4.4.1) |
|---|---:|---:|---:|
| `ask water` | 7.4 s | 6.6 s | 620 MiB at most |
| `ask dog` | 6.2 s | 5.8 s | 592 MiB at most |
| `ask Paris` | 7.6 s | 6.6 s | 583 MiB at most |
| `impact water` | 5.2 s | 4.4 s | 583 MiB at most |
| `path dog animal` | 3.2 s | 3.2 s | 583 MiB at most |
| `findings` | 65.6 s | 62.0 s | 756 MiB at most |

The answers hold the same facts as 4.4.0's: `ask water`, `ask Paris`, `impact water`, `path dog animal` and every one of
the 7,753 findings are the same line for line, and `ask dog` gives the same lines in another order (what follows is listed
in the order of the spheres). The 828 names were answered through their stated edges before; now their spheres carry
them. More holders are followed by the stated edge (39,006 where 4.4.0 had 33,455): a sphere that may not cross another
past its centre fits in the lens of fewer of its holders.

Release 4.5.0, built on Conforma 0.13.0: no holder comes first. A name with one holder is proposed inside it; a name with
more has none first, and is proposed among them all, in the sphere of theirs it lies deepest in. A sphere leans toward the
nearest of the spheres it shares a member with. Conforma's `fit_caps` takes the spheres a name is to lie in as a set: it
puts the name where as many of them as can cross, the one left out first being the one that meets the fewest of the
rest, so which holders the name lies in is decided by where they lie, never by their order. Before, a name had to lie in
its first holder in alphabetical order (whale lay in "adult", of its 25 kinds). Nothing is counted and no holder is ranked
above another. The same program, the same machine, the two releases in turns:

| | 4.4.1 | 4.5.0 |
|---|---:|---:|
| Spheres | 195,018 | 195,018 |
| Names that found no place | 0 | 0 |
| Names in the lens of their holders | 1,728 | 4,131 |
| Holders followed by the stated edge | 39,006 | 32,905 |
| Every sphere placed (`space`) | 20.8 s, 849 MiB at most | 23.2 s, 901 MiB at most |

| Question (one run each) | 4.4.1 | 4.5.0 | Memory (4.5.0) |
|---|---:|---:|---:|
| `ask water` | 7.0 s | 7.4 s | 629 MiB at most |
| `ask dog` | 6.6 s | 6.6 s | 593 MiB at most |
| `ask Paris` | 7.6 s | 7.4 s | 583 MiB at most |
| `impact water` | 4.8 s | 4.8 s | 584 MiB at most |
| `path dog animal` | 3.4 s | 3.6 s | 583 MiB at most |
| `findings` | 67.3 s | 70.6 s | 759 MiB at most |

The answers hold the same facts as 4.4.1's: every fact line of `ask water`, `ask dog`, `ask Paris` and `path dog animal`,
every one of the 83,283 lines of `impact water --limit 100000` and every one of the 7,754 findings. What follows is
listed in the order of the spheres, so the lines come in another order, and the summary lines of `ask` (the first 20 of
what a name is, lies in, holds and crosses) and the first 50 of `impact` show others of the same facts. 6,101 more of
the holders (15.6%) are now carried by the space; the rest are followed by their stated edges, as before.

Release 4.6.0: no limit on a program's size. The option that held a file to a size (`--ratio N`, at most 1/N of the text
read) is gone, so no fact is ever let go to make a file smaller, and no offset is made coarser: a file holds every fact read,
each with the byte offset of its sentence, and is as small as those facts make it (1/668.7 of the text at 10 GiB, as
measured for 4.3: what is read and written is unchanged since). Memory's bound while reading (`--track-max`) is the only
reason a fact is let go; at 10 GiB it let none go. A file an earlier release held to a size is still read.

Release 4.7.0: the four fixes of the quality assessment, and the quality gate. The reader no longer turns a statement about
one thing ("the drug is a powerful muscle relaxant", "each cell", a relative clause) or a figure ("a vehicle to deliver",
"a melting pot") into a statement about a whole kind, nor "used as" into a kind; it reads lists after "like" and
"countless other", "Xs of the Z, including", a role before a name ("telegraph worker Joseph May") and names written with
particles, capitals or a possessive ("Cirque du Monde", "CMYK", "Lincoln's"). Places hold individuals only. Two dates of
one name in the same year, one written more fully, agree; two more than 125 years apart are "dates a lifetime apart", two
people of one name. Names that differ only in case are one name. The same 10 GiB of FineWeb-Edu, one run each:

| | 4.6.0 | 4.7.0 |
|---|---:|---:|
| Program | 16,057,321 bytes (1/668.7) | 18,425,716 bytes (1/582.7) |
| Facts | 1,576,916 | 1,831,210 |
| Names | 1,003,531 | 1,165,597 |
| Names that differ only in case from another | 10,636 | 28 |
| Ingest | 513.3 s (measured for 4.3) | 775.0 s, 849.7 MiB at most |
| Kinds on the is_a cycle | 1,610 | 1,513 |
| Names on the located_in cycle | 74 | 10 |
| Findings | 7,753 | 6,180 |
| of which "dates differ" | 3,220 | 1,320, and 283 "dates a lifetime apart" |

The 1 GiB, read today twice by each: 69.1-71.5 s for 4.6.0, 72.3-77.1 s for 4.7.0 (and 72.3-83.9 s for 4.7.0 without
names in any case): the machine was slower than when 4.3 was measured, and the two releases read at about one speed.
The 28 names left are capitals that are not ASCII ("BRONTË", "Brontë"): Conforma's `lower` folds ASCII only.

What follows changed most for kinds. `ask water` on 4.6.0 gave 621 lines of what follows; 503 of them are gone, all of
them a kind placed in a place ("water located_in consistency", "water found_in Alcohol Awareness Month"): of 50 drawn
at random, 11 are true only as water is found everywhere ("water found_in France") and 39 are false or mean nothing.
What follows by is_a is still mostly wrong, from figures the reader takes at their word ("treatment is a blunt weapon",
"molecules are lazy creatures") and the cycle of 1,513 kinds they make: of 40 drawn from what water is, 3 are right.

| Question (one run each, this machine today) | 4.6.0 | 4.7.0 | Memory (4.7.0) |
|---|---:|---:|---:|
| `ask water` | 9.4 s | 12.6 s | 836 MiB at most |
| `ask dog` | 7.4 s | 13.6 s | 768 MiB at most |
| `ask Paris` | 7.8 s | 10.6 s | 803 MiB at most |
| `impact water` | 5.6 s | 8.2 s | 717 MiB at most |
| `path dog animal` | 3.6 s | 5.2 s | 717 MiB at most |
| `findings` | 87.6 s | 90.9 s | 899 MiB at most |

A question costs more: the program holds 16% more facts and names, and every question still decodes the whole program
and builds its trees before it places the spheres it needs.

Release 4.8.0: the space stored with the program (format 3). A program is placed when it is written, and its space saved
in the file's `G` record; a question loads it and walks it. The page and `meaning serve` keep the program and its space
loaded between questions. Two costs every question paid are gone too: a question sorts only the facts of the names it
asks about (it sorted every fact), and code that read a tree's spheres no longer copies them (`findings` copied the whole
program's spheres for each denial it checked). The same 10 GiB program (4.7.0's facts, 1,831,210), one run each:

| | 4.7.0 | 4.8.0 |
|---|---:|---:|
| Program file | 18,425,716 bytes | 41,609,606 bytes (23,183,890 of them the space) |
| Writing it (`import` of the 4.7.0 file) | 21.6 s, 1,197 MiB at most | 68.4 s, 2,961 MiB at most |

| Question, a process each (this machine today) | 4.8.0, space stored | 4.8.0, 4.7.0's file (placed on demand) | Memory (stored) |
|---|---:|---:|---:|
| `ask water` | 7.0 s | 7.2 s | 1,588 MiB at most |
| `ask dog` | 7.2 s | 7.2 s | 1,588 MiB at most |
| `ask Paris` | 6.6 s | 6.6 s | 1,588 MiB at most |
| `impact water` | 7.2 s | 6.0 s | 1,588 MiB at most |
| `path dog animal` | 4.2 s | 3.8 s | 771 MiB at most |
| `findings` | 16.4 s | 20.8 s | 1,708 MiB at most |

(4.7.0 took 12.6, 13.6, 10.6, 8.2, 5.2 and 90.9 s for these on another day, in the table above.) A question in a process
of its own gains little from the stored space: it reads the whole space (about 4 s) where placing the part it names costs
about as much. The stored space pays when it stays loaded. `meaning serve`, the same program, one process:

| Question, in order | Time |
|---|---:|
| `ask water` (the program read and its space loaded) | 6.59 s |
| `ask water` | 0.59 s |
| `ask dog` | 0.50 s |
| `ask Paris` | 0.59 s |
| `impact water` | 0.64 s |
| `path dog animal` | 1.06 s |
| `findings` | 6.62 s |
| `ask water` | 0.46 s |
| `space water 20` (a space made for the name) | 5.44 s |

2,162 MiB at most. Every fact line of these answers is the one a process of its own gives. Against placing on demand,
`impact`, `path` and `findings` are the same lines, and `ask` gives every stated and following fact the same with no
limit (3,005 lines for water); its summary lines (the first 20 of what a name is, holds and crosses) can show others:
the order of the spheres, and which ones a sphere crosses, depend on what else is placed.

The page compiles a program of up to 1,048,576 facts. Its engine (`meaning.js` over the WebAssembly module, under Node),
fed FineWeb-Edu a mebibyte at a time:

| Text | Facts | Program | Time | Memory |
|---|---:|---:|---:|---:|
| 5,659,429,277 bytes | 1,025,364 | 23,685,753 bytes, with its space | 481.8 s (about 23 s to place and write) | 1,359 MiB after it |
| 5,970,175,135 bytes | 1,076,244 (past the bound) | 11,002,429 bytes, no space | 495.5 s | 955 MiB after it |

Reading took 1.3 s for every 16 MiB from the first to the last. WebAssembly memory never shrinks, so the memory after is
about the most the page reached; its limit is 2 GiB. On the compiled program the first question (`ask water`) took 3.6 s
and the next (`ask dog`) 0.3 s. Not verified: a page in a browser tab at these sizes, and 50 GB.

Release 4.10.0, built on Conforma 1.1.0: the page on the browser's WebGPU. With `?math=gpu` (or `qpu`), in a browser
that has WebGPU, the engine's kernels run on the browser's GPU; WGSL has no 64-bit float, so Conforma works out each
double `+`, `-`, `*` and `/` exactly on 32-bit integers, and the digits are the CPU's. Every call of `meaning.js` then
gives a Promise (`meaning.gpu` is `true`), and the page awaits each. In Chromium's headless shell on its software GPU
(SwiftShader), the page with `?math=gpu` named its level `gpu (WebGPU: google swiftshader)`, checked itself, and `ask`
gave the CPU's answer character for character. Not verified: a hardware GPU, and the time against the CPU.

## Quality

Every release passes the quality gate, `docker build --target quality` (`tests/quality`, its README says how it is made):
the executable reads two gold sets of FineWeb-Edu sentences, each annotated with the facts it states, and 67 constructed
checks of what is read, what follows and what is found. CI deploys and releases only after it passes, and the release
carries its report (`quality-<version>.md`). It fails when a check fails or a number falls below `tests/quality/baseline.txt`.

Releases 6.5.0 and 6.4.0 on the same two sets, as they stand in this release, scored the same way:

| Set | Sentences | Precision 6.5.0 | Precision 6.4.0 | Recall 6.5.0 | Recall 6.4.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 68.4% (290 of 424) | 68.5% (281 of 410) | 64.0% (96 of 150) | 64.0% (96 of 150) |
| Development | 579 | 44.4% (878 of 1,978) | 42.9% (813 of 1,897) | 79.9% (440 of 551) | 78.4% (432 of 551) |

- **Held out:** neither release was written with these sentences. Both find the same 96 of the 150 facts required, and one
  fact read in three is wrong. So what 6.5.0 adds shows on the sentences it was written with and in how many facts it reads
  elsewhere, not in the facts this set requires: each construction below is rare, and 150 facts hold few of them.
- **100 new sentences**, annotated before any reader saw them: 6.4.0 found 44 of their 85 required facts (51.8%). They were then used
  to write 6.5.0, which finds 52, and are now in the development set.
- **What the precisions say:** on the held-out set each fact read was judged against its sentence. On the development set a
  fact that no line lists counts as wrong, right or not, so the reader is better than that number. The facts that only one
  of the two readers gave and no line listed were judged, shuffled and without the reader's name: 47 of 105 on the
  development set and 4 of 9 on the held-out set are stated, and are listed as acceptable.
- **What 6.5.0 reads that 6.4.0 did not:**
  - what a clause after "that" or "which" takes from it ("the drugs, which doctors had prescribed"), and where or in which
    something happens ("Rome, where Caesar died");
  - a list after a colon ("three things: flour, sugar and butter");
  - what someone is bidden, let or helped to do, said of them: "the law requires companies to publish reports" gives
    "company be required to publish report", and no longer "law require to publish report";
  - an activity as the subject ("eating fruit reduces the risk of cancer");
  - a species' name in brackets ("the wolf (Canis lupus)").
- **What it reads otherwise:**
  - Where a preposition may hang from several nouns and from no verb, it hangs from the nearest: "the accumulation of plaques
    in the brains" says that the plaques are in the brains.
  - A noun before a noun is no clause without "that": "a clear job analysis", "citizen initiatives".
- **What is missed:** sentences that are not grammatical, and what no linkage of a sentence says for sure: of several readings
  that cost the same, only the facts all of them agree on are kept.

Release 6.0.0 reads by link grammar. Both readers below read the same two sets, as they stood in that release, and were
scored the same way:

| Set | Sentences | Precision 6.0.0 | The rules of 5.3.0 | Recall 6.0.0 | The rules of 5.3.0 |
|---|---:|---:|---:|---:|---:|
| Development | 379 | 30.2% (417 of 1,379) | 32.8% (405 of 1,234) | 75.3% (275 of 365) | 67.1% (245 of 365) |
| Held out | 100 | 67.5% (139 of 206) | 68.4% (141 of 206) | 42.6% (43 of 101) | 42.6% (43 of 101) |

- **On sentences neither has seen, the two read about as well:** 43 of the 101 facts required, and one fact read in three
  is wrong. Link grammar reads what a dictionary people wrote defines, and its kinds are link types rather than the engine's
  own relations; it does not yet find more of what ordinary sentences state.
- **Held out:** a new set. The reader was written with the one before, whose 100 sentences are now in the development set;
  the new 100 were drawn at random and annotated before any reader saw them. It asks for 101 facts where the old one asked
  for 28, so its recall is not to be compared with that of releases before (71.4%), and the baseline's is lowered to it.
  Its precision is a judgment: the 270 facts the two readers gave that no line listed were judged one by one, without
  knowing which reader gave them; 143 are stated and were added as acceptable, 127 are not.
- **Development:** its gold lists only some of what a sentence states, so every other fact read counts as wrong. Its
  recall is what the sentences the reader was written with give, not what others will.

| Set | Sentences | Precision 4.6.0 | Precision 4.7.0 | Recall 4.6.0 | Recall 4.7.0 |
|---|---:|---:|---:|---:|---:|
| Development (sentences with a fact, chosen to annotate) | 279 | 82.0% (277 of 338) | 85.6% (297 of 347) | 70.6% (238 of 337) | 76.0% (256 of 337) |
| Held out (100 drawn at random, annotated blind) | 100 | 0 of 2 | 14.3% (1 of 7) | 0 of 28 | 3.6% (1 of 28) |

The development set was used to make the fixes; the held-out set was not, and its recall shows how little of what
ordinary sentences state the reader finds. On it, 4.7.0 reads one wrong list ("various other islands" after a list of
countries gives five countries as islands, 5 of its 6 wrong facts), left as it is: the set is not fixed against.

Release 5.0.0 reads with the grammar, and its scores compare the two names a fact joins (and whether it is denied), as its
kinds are the grammar's words and not the old relations the gold sets were written in:

| Set | Sentences | Precision 5.0.0 | Recall 5.0.0 |
|---|---:|---:|---:|
| Development | 279 | 15.7% (153 of 976) | 39.5% (133 of 337) |
| Held out | 100 | 75.9% (198 of 261) | 39.3% (11 of 28) |

- **Held out:** 11 of the 28 facts annotated before any reader saw the sentences are found, where 4.7.0 to 4.10.0 found 1.
  Its precision is a judgment: each of the 261 facts 5.0.0 read was judged against its sentence, and the 198 it states were
  added to the set as acceptable (`~`). The 63 judged wrong are mostly parses the grammar gets wrong (a word taken for a
  noun, "Wake" cut from "Wake Forest Universities") and lists read past their end.
- **Development:** its gold lists only facts of the old reader's relations, and that reader was tuned on these sentences;
  every other fact the grammar joins counts as wrong. Of the 200 required facts not found, 57 join the same names but for a
  modifier the reader leaves out of a kind's name ("hybrid seed" read as "seed", "solid waste" as "waste"), 110 share one
  of their two names with a fact read, and 33 share neither.

Release 5.3.0 reads by the English definitions and the dictionary's word classes:

| Set | Sentences | Precision 5.3.0 | Recall 5.3.0 |
|---|---:|---:|---:|
| Development | 279 | 23.9% (240 of 1,004) | 59.9% (202 of 337) |
| Held out | 100 | 60.9% (140 of 230) | 71.4% (20 of 28) |

- **Held out:** 20 of the 28 facts annotated before any reader saw the sentences are found, where 5.0.0 to 5.2.0 found 11.
  Its precision fell from 75.9% to 60.9%: of the 147 facts 5.3.0 read that no line listed, 57 were judged stated and added as
  acceptable, and 90 not (`tests/quality/README.md`). They are idioms read as facts ("in terms of" gives "term of ..."), names
  cut short ("Joseph" for "Joseph May"), and misreadings ("power switch be tool"). The baseline's held-out precision is
  lowered to 0.608 for them; the other three numbers are raised.
- **Checks:** all 22 pass. Six were rewritten for the new reader, which gives the verb's base form and keeps a name whole:
  `including` ("major religion include Islam"), `role-before-names` ("Rick Mastracchio be astronaut", where the old one put
  the kind inside the person), `one-case` ("Berlin have commercial airport"), `whole-name` ("social circus program be
  created by Cirque du Soleil"), `title-before-names` ("Brett Kavanaugh write separate dissent") and `capitals-first`
  ("EADIS will use virtual work environment").

## Build and test

Everything is built and tested through the Dockerfile (`git submodule update --init` first):

```
make test        # docker build --target test: tests/engine (Conforma) and tests/cli.sh
make wasm-test   # docker build --target wasm-test: the WebAssembly library under Node.js
make site        # docker build --target site -o _site
make tools       # the meaning executable, into build/tools
make quality     # docker build --target quality: the quality gate, its report in build/quality/quality.md
```

`make fineweb-cache` downloads the FineWeb-Edu samples once into `.cache/fineweb`; the builds pass them in when present.
`node tests/page_test.mjs _site` opens the built page in Chrome (playwright-core) and uses it as a reader would; CI runs it on
every pull request and on the deployed site.

## Layout

| Path | What it is |
|---|---|
| `src/engine/` | the engine, in Conforma: reader, program, ingest, file, store, expand, query, main (the executable), lib (the page's library) |
| `src/bridge.*` | the C++ the engine calls through `extern`: the texts of a datasets-server answer |
| `grammar/` | the English grammar: the link grammar's dictionary, what is amended in it, how it is compiled (`compile.conforma`), and its license |
| `conforma/` | the Conforma compiler and runtime (submodule, pinned) |
| `tests/` | `engine/` (the modules), `cli.sh` (the executable), `wasm_test.mjs`, `page_test.mjs`, `quality/` (the quality gate), `texts/` |
| `docs/4.0-conforma.md` | why and how the engine moved onto Conforma, and what was removed |
