# meaning

Text in, its meaning out. The meaning engine reads text and keeps only what it means: the names of the things it names and
the facts it states between them, each with where it was read (the source's SHA-1 and the offset of its sentence). No
sentence, no word and no wording is kept. What it keeps is one program file per branch holding every fact it read (no limit
is put on its size: 10.7 MB of FineWeb-Edu gives a program of 2.9 MB, 1/3.7 of the text);
running the program works out what follows from them, which is never stored.

The engine is a [Conforma](https://github.com/svr-net/conforma) program (`src/engine/*.conforma`), compiled ahead of time by
the Conforma compiler of the `conforma/` submodule into one native executable, `meaning`, and into a WebAssembly library for
the page. It reads text by Conforma's grammar of English, linked by its `std:links`, with definitions of what goes with what
(`grammar/`); it learns nothing from text and counts nothing. No word of English is in its code: the words it goes by are lists in
`grammar/words.txt`, compiled into it as tables when it is built. The only C++ of its own splits a datasets-server answer into its
texts (`src/bridge.cpp`, through Conforma's `extern`).

Release 8.5.0, program format 6, built with Conforma 3.10.0. Every release passes the quality gate of `tests/quality` (below),
and carries its report.

## How it works

1. **Read.** Each sentence is read by Conforma's grammar of English (`conforma/grammar`, `grammar/README.md`), linked by its
   `std:links`. The grammar is a fixed set of definitions and templates: a placeholder says which links a word may make to its left and
   to its right (a verb wants a subject to its left and may take an object to its right). The words that fill the placeholders,
   WordNet's stems and first names, are a file beside it, and no noun, verb, adjective or name is in the grammar. A sentence is
   read by linking its words so that every definition is met. Where linkages overlap, which one holds has
   an order: the least cost by the grammar, then the shortest links, so that a word hangs from the nearest word it can hang
   from; of those still equal none is put before another, and a fact is what all of them say (of some of a kind, where they differ in
   whether it is of all). A phrase that the grammar lets hang from the verb and from the noun before it is told by what the words
   mean: "The boy ate the cake with a fork" is a boy who eats with a fork, "The boy ate the cake with cherries" a cake with cherries
   (`src/engine/phrases.conforma`). First come the words that take the preposition ("a vaccine against", "add … to"), then the types of
   things that go together (a tool with a doing, food with food), by the nearest type a word lies in. The definitions are written by
   hand and the types are WordNet's (`grammar/README.md`); what each word says by them is worked out when the grammar is built. Where
   nothing tells, both facts stay. The reader
   (`src/engine/reader.conforma`) walks the links in every direction, as deep as they go: left and right along a list, down
   from a verb to its objects and their prepositions, up from what a comma adds to the one that does it ("Music can change
   the nature of routine tasks, facilitating new connections": the music facilitates them) or a clause without a subject says
   ("The village fights drought by creating glaciers": the village creates them), and between levels: quotation
   marks join nothing, an item of a list is a sentence of its own, and what brackets or a pair of dashes hold is read by
   itself. What a list of verbs shares is said of each ("The oceans absorb heat, store carbon and drive the weather": three facts of the
   oceans). A pronoun is read as what it stands for ("Aspirin is a drug. It relieves pain.": aspirin relieves pain) by fixed rules
   (`src/engine/pronouns.conforma`): in its own sentence or the one before in the same paragraph, whoever does what it says comes
   first, by number and by whether the grammar knows a name as a man's, a woman's or a thing's; where two names fit alike it stands
   for none, and an "it" that names nothing ("it rains", "it is clear that") for nothing. The reader takes a fact wherever the links join two names: a noun (a kind of thing, by its base form) or a proper noun (an individual, as
   written), with the words linked to it as parts of one name. Its kind is the grammar's: the link types between the two
   names and the base forms of the words on the way ("Paris is the capital of France": `S O M J`, "be capital of"; "Marie
   Curie was born in Warsaw": `S P MV J`, "be born in"; "sports such as tennis": `M J`, "such as", and so "foods (e.g., bread)", "drugs, for example aspirin" and, of
   some of them, "farmers, especially women"). The engine holds no
   list of relations: each kind is kept once, in the program, as the text gives it. A verb linked to "not", "no longer", "by
   no means" or "without" denies a fact, as "no" or "none of" before its subject does; a modal says it may hold, and so does
   "if", "whether", "unless" or "lest" before its clause ("he asked whether whales are fish": "whale may be fish"), of which
   nothing follows. What is
   said of one thing or a few and not of their whole kind ("some cats eat fish", "not all birds fly", "people who have diabetes
   need insulin", "the event was a success", "values such as life in a town") begins with the link of their determiner, `D`, and is
   told with "some": "some cat eat fish". It is a fact like any other, and says nothing of every cat. The object is marked the same
   way, at the end, where that changes what is said: in a denial ("dogs do not eat meat that is spoiled": "dog not eat some meat")
   and of who does it ("built by some monks"). A number can
   be the object ("Homer died in 1910"), or a figure ("the population of Paris is 2,100,000").
2. **Stream.** A source is read 64 KiB at a time and cut into parts of at most 64 KiB, each ending at a line end or, in a line longer
   than 32 KB, where a sentence ends for certain (not after "Mr.");
   64 parts are read together on every thread (`par_collect`). The SHA-1 of the source's text is worked out as it streams
   by. Every fact read is kept, and memory stays bounded however long the source: past twice `--track-max` facts (16,777,216
   by default; the page holds at most 1,048,576, as its WebAssembly memory stops at 2 GiB) the facts that come first in a
   fixed order are kept. That cap is the only reason a fact is let go.
   Once a sentence says what a short form stands for, by its letters ("the Climate Action Fund (CAF)", "obstructive sleep apnea
   (OSA)"), the facts of the sentences after it name that and not the short form, from one part to the next and to the end of that
   text: of 731 short forms given in 10.7 MB of web pages 43 stand for different things in different pages. The fact that says so
   is kept, and by it a question that asks by the short form asks for what it stands for too, and one by the full name for a short
   form that stands for nothing else. A text that never says what its short form stands for keeps it as a name.
3. **Keep.** A program holds names (each an individual or a kind), facts between names, values or dates, and for each fact
   the place where each text that says it says it first. A fact a text says again is the fact already held: nothing is counted. A
   text is a source, or a row of one read as rows (`ingest --rows`), and the program keeps where in it each starts. Names that differ only in case are
   one name ("INDIA" in a headline, "India" in the text): it is spelled the way, of those read, with the most lower-case
   letters (then the first in byte order), whatever order the text came in, and a question finds it in any case.
4. **Write.** The file is Conforma's binary format: a header, then records of packed values, each framed by a kind, a length
   and a CRC-32; the names and facts are columns compressed with DEFLATE; a SHA-256 digest ends it, and an Ed25519 signature
   when a key is given. It holds every fact read, each with the byte offset of its sentence: no limit is put on its size,
   and none can be asked for, so that meaning and reasoning have all the text said; the file is as small as those facts make
   it. Files that releases before 4.6 held to a size (`--ratio N`) may store the 2^g-byte window a sentence starts in (its
   grain g, at most 12: 4 KiB); they are read, and written again with that grain.
5. **Run.** Running a program places its names in a Conforma space of nested spheres
   (`space Meaning { dim: 16, model: spherical, channels: grade, ... }`). The tree is the kinds. What is stated of
   a whole kind places it ("a poodle is a dog", "Rex, a poodle", "crops such as barley", "barley and other crops"), and so does
   its own name: a "smoke detector" is a detector, where no fact denies it. What is said of one thing or a few of a kind
   (`D`) places nothing. What a text says of a word holds of that text's use of it, as a cell is a phone in one text and a unit of
   life in the next: a name that several texts use has an entry in the space for each of those that says what it is, by itself or by
   what its own name says, and that entry lies in what that text says, as that text uses it (`Nodes` in
   `src/engine/expand.conforma`). A question about a name asks all of its entries. No other kind of fact places a name or makes its object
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
   scanning the space. What holds an entry is therefore what one text says of it, step by step. Two places lie apart when neither holds the other and nothing lies in both, whether or not their
   spheres touch. The spheres go in 4,096 to a message (`fit_caps`) and come out the same way (`remove_all`), and
   the space keeps no graph of neighbours (`M: 0`): no question searches by nearness, so such a graph would only say again what the
   spheres, the tags and the edges say. An entry of a name is called by the name's number in the program, so what a walk through the space
   comes to is the program's record itself, with no list between them. A poodle is a dog, a dog a mammal and a pet, so a poodle is a pet, a mammal and an animal.
   A name that holds nothing is a point where the spheres of what holds it overlap (`fit_caps` with a radius of 0: Conforma
   chooses where by the spheres, not by their order); a name in no tree is a point on the band between the worlds, inside no
   sphere.
6. **Place what is said.** Everything a question asks by lies in that one space (`src/engine/world.conforma`). What is the same in
   every program, the worlds of the kinds of link, of the figures and of the dates, and the suffixes, is worked out ahead of time and
   compiled into the engine as the bytes the space keeps (`src/engine/fixed.conforma`), loaded before anything else goes in. The kinds of
   link have a world of their own, across from the names: each stem a sphere, the verb that tells what is done ("cause") or the
   word that tells what a thing is ("toxic" of "be toxic to"), in it a sphere for each thing said by it that is worded in several ways, and in that a point for
   each wording ("cause", "can cause", "be caused by", denied, of some), tagged with the link types the grammar read it by. What a noun
   made of the stem by a suffix says lies there too, tagged with the suffix: "production of", "production by" and "be producer of"
   with "produce", "toxicity of" with "toxic". Where they lie is worked out from the words alone, so it is the same in every
   program. The suffixes ("-ion", "-er", "-ness", "-ship") are a point each in a sphere of their own, and a noun has an edge to
   what it is made of, tagged with its suffix: "crop production" to "produce" by "-ion", "leadership" to the name "leader" by
   "-ship". That edge says how a word is made and nothing of the world: the words stay apart and nothing follows from it. The
   figures lie along an arc by their size, the dates along another by their day. Every fact is an
   edge, from the one that does it to whom or what it is done to, or to a figure or a date, whichever way the text says it
   ("cholera is caused by bacteria" goes from the bacteria), and the edge's tag is its wording's own entry. A noun stands for the
   end it leaves out: "production of oil" goes from the production to the oil, "production by farmers" from the farmers to the
   production, "toxicity of mercury" from the mercury. So the index
   routes a question from any side: by who, by the wording, the doing or the stem, by a link type or a suffix, by to whom, by all that lies
   in any of these, or by a stretch of figures or years (`edges_within`, `edges_of`, `under`). `path A B` is one question of the
   edges, a pattern (`match`): any number of them, either way, but none that says how a word is made, and by way of no figure or
   date. A fact of names that are told apart by text (below) has one edge more, between the names themselves, for that question.
7. **Hold it all in the space, or expand what is asked.** The space is not stored in the file. The page and `meaning serve`, which
   answer many questions, hold the program in it whole for as long as its file stays as it is (a pinned Conforma actor, `Held`,
   `src/engine/held.conforma`): the first question reads the file and puts every name, wording, figure, date and fact in, and
   from then on a question finds the facts it is about there, by the space's edges and by what lies in what. A command that
   answers one question puts in only what that one needs, picked by lists of the facts by name and by kind, and leaves the space
   empty: putting all of it in takes longer than the answer is worth. `Held` does the same for a program of more than
   524,288 facts, as a page's memory stops at 2 GiB. The answers are the same both ways, which the tests check, as no answer depends on
   what else is in the space or on where anything was placed. What a question needs of the whole program besides (what lies in
   what, what each kind says is done) is compiled from the facts first (`src/engine/compiled.conforma`), the same every time; no
   file holds it. A doing is one doing whichever way the text says it: "bacteria
   cause cholera", "bacteria can cause cholera" and "cholera is caused by bacteria" are one, for the links tell how a sentence
   was built, a modal how sure it is, and a passive with "by" is its verb with the two sides exchanged (`Kind.doing` in
   `src/engine/program.conforma`; the file keeps each fact as it was read). `ask` gives it on one line, with each wording and
   where that is said; `findings` sets "cholera is not caused by bacteria" against it; `impact bacteria` reaches the cholera from
   either; `find ? causes cholera` gives what the facts say causes it, and what follows from what is said of what lies in it,
   with the way, and apart from both, by the same lookup, what the text says by a noun made of the verb ("? produces oil":
   "production of oil", "Bolivia is a producer of oil"; "farmer produces ?": "crop production by farmers") or of the adjective.
   `find ? is toxic` asks for all that is said by "toxic": "chemicals may be toxic to aquatic life", and apart "toxicity of mercury";
   not "more toxic than lead", which need not be toxic, nor "length of the river" for "? is long", which only measures it.
   `ask leadership` says what it is made of, step by step ("leader + -ship, leader = lead + -er"), `ask leader` what is made of it,
   and `ask production` the other words of its family ("producer"). Which words are made of which is told by English's suffixes and the
   words the program has (`made_of` in `src/engine/english.conforma`), and is compiled, not stored. A file holds the facts and nothing worked out from them, so it is as small as they are and never disagrees with
   the release that runs it.
8. **Math.** The engine's math (its 16-dimensional vectors, and every distance, product and fit of the space) is Conforma's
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
| `S` | each source: the SHA-1 of its text, its length, the SHA-256 of the grammar that read it, and where the texts in it that say a fact start (a dataset's rows), as differences |
| `N` | the names in byte order, front-coded, each marked kind or individual |
| `R` | the kinds of fact, each once (the grammar's path and words), in byte order |
| `F` | the facts, each once for every text that says it, as columns: runs of one kind, objects and subjects as differences, flags (denied, hedged), source and offset, values and dates; the objects, subjects and offsets as byte planes (each byte place of the numbers apart, for DEFLATE) |
| `E` | the SHA-256 of every byte before it |
| `K` | (signed versions) the signer's Ed25519 public key and its signature of the digest |

A file that fails a check (a CRC, the digest, the signature, the order of names, a fact written twice, a count) is refused
whole. A file written before 6.0.0 may hold the space its facts expand into (a `G` record before `E`): it is passed over, and
gone when the branch is next written. Files of formats 4 (before 5.2.0) and 5 (before 8.0.0) are read: they hold the first place of each fact alone
and not where the rows of a dataset start, so that all rows count as one text until the source is read again; and the sources of
format 4 name no grammar. Files of formats 1 to 3 hold the relations of a rule reader this release does not have, and are refused with the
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
  find SUBJECT KIND OBJECT [--limit N]
                              the facts that say it, and what follows from what is said of what lies in a name; "?" for
                              any of the three, and a figure, a year or a stretch (1800..1900) for the object
  serve                       questions on standard input, one a line, fields separated by tabs (ask NAME [LIMIT],
                              impact NAME [HOPS [LIMIT]], find S K O [LIMIT], findings [LIMIT], path A B, space [NAME [LIMIT]]), each
                              answered from the program read once and held whole in the space, then a line "."
  branches | branch NAME [FROM] | delete-branch NAME | merge NAME | export [FILE] | import [FILE|-]
  keygen [FILE] | version
```

The store is `--repo` (default `$MEANING_REPO`, else `./.meaning`): one `<branch>.meaning` per branch, the grammars
that read their sources, each once as `<SHA-256>.grammar`, the words each goes with, once as `<SHA-256>.words`, and nothing else. The
program files hold no words and a grammar holds templates; the words of the language are in the words file. Both are kept so that a source
can be read again by the grammar that read it. Each source names its grammar (`sources`, `info`), a grammar its words, and `verify`
checks that the store keeps each that the branch's sources name and that its bytes are what its name says. `MEANING_GRAMMAR` names the
grammar the reader reads with, its words beside it (`en.words` beside `en.grammar`; else `/app/build/en.grammar`, where the Dockerfile
puts them; `make tools` gives them beside the executable; without either, the one the store keeps that read the branch's last
source); `--grammar SHA256` reads with one the store keeps. A question asks the same words what a form is a form of ("grew"). `facts --fields` gives each fact's subject, denial, hedge, kind path, kind words,
object and place, separated by tabs.
`CONFORMA_MATH` (`cpu`, `shared`, `gpu` or `qpu`) is the math backend the engine's kernels run on; a name that is none of
those stops it.
`--threads` is the threads the text is read on (default: one for each processor of the machine). `space` gives the space a question about NAME runs in (every name
without one) as Conforma holds it, in lines of fields separated by tabs: each sphere (its tree, name, or name as one text uses it, "cell in
401a02a01a10:21" for the text that starts there, depth, radius, the spheres the space links it into, the holders it lies in by the stated edge alone, and the
spheres it crosses), the names that hold nothing in each, how many entries and
edges the space holds, and how many spheres lie where two holders or more cross, how many holders are followed by the stated edge alone and how many names found no place;
the page draws it. Findings are: a fact stated and denied; a denial of what follows in
the space; two figures or two dates of one kind for one thing; names on a cycle. What is said of only some of a kind opposes
nothing ("some cats eat fish", "cats do not eat fish"), nor does a denial of only some ("dogs do not eat meat that is spoiled"), as
the ones meant may be others.

```
$ meaning put tests/texts/world.txt
$ meaning ask poodle
poodle (kind)
  stated
    poodle be dog	0289e1ca65ff:235
  follows
    poodle be mammal, by way of dog
    poodle be pet, by way of dog
    poodle be animal, by way of dog, mammal
  is         dog
```

`is` and `holds` give what a fact or a name says; `follows` gives what those say in turn, where one text says
every step, each with the names it goes by way of. What a kind's own name says holds in every text: it needs none to say it.

A word can mean one thing in one text and another in the next, so what would follow by what two texts say of one name is told
apart, with that name in brackets, for the reader to judge. What takes more than one such name is only counted:

```
$ meaning ingest --rows rows.jsonl      # "A neuron is a cell." | "A cell is a phone. A phone is a device." | "A device is a tool."
$ meaning ask neuron
neuron (kind)
  stated
    neuron be cell	401a02a01a10:0
  across texts, if the name in brackets means the same in both
    neuron be phone, by way of [cell]
    neuron be device, by way of [cell], phone
    ... 1 more, if several names do
  is         cell
```

`find` tells the same two apart ("[cholera] be disease": one text says what causes cholera, another that it is a disease), `impact`
starts from what lies in a name by one text, and `findings` holds a denial only against what follows from one.

## The page

`index.html` runs the same Conforma program compiled to WebAssembly (`src/engine/lib.conforma`, `export def` functions)
through `meaning.js`, which only moves strings and bytes across. A source is fed in pieces of a mebibyte; between pieces the
engine keeps what it read, never the text: a small state, a log of the facts of the parts read since its program was last
brought up to date, and that program, brought up to date once the log holds 16 MiB. So a piece takes as long however much
came before it. The page shows how much of a file it has read. A file named `.json` or `.jsonl` is read as rows (the
`"text"` values). Each branch's program file is kept in the browser's IndexedDB. A branch's program is
decoded by its first question and kept for the next ones, until the branch is written again. The page draws the space a question runs in
(`space`): the spheres inside one another by the links Conforma's space keeps;
clicking a sphere shows what holds it (`over`) and what it holds (`under`), and goes on into its own space. Of a branch with
more spheres than can be told apart it draws 60: those that lie inside the most others, each with all that holds it. It draws
the first lines of the example text when it loads. The questions beside that text are asked in a branch of its own, "example". `?math=gpu` (or `shared`, `qpu`) runs the engine's kernels on that math
backend; the version at the foot of the page names the level that took them.

`tandem.html` (Meaning and Conforma in tandem) follows four sentences and three questions through both: what each does, what
passes between them, how long each takes, and what the design does not do. It replays recorded output; `tests/page_test.mjs`
puts the same sentences and questions to the site's engine and fails when a fact, an answer or the file's size differs.

## Measured

Release 8.5.0, the native executable, 4 processors, `ingest --rows`, with nothing else running, and 8.4.0 in turn with it (two runs each of the
first text, one of the others):

| Text | Read and written | 8.4.0 | Peak memory | 8.4.0 | Program bytes | Of the text | Facts kept | Names | Let go |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 14.9 and 15.4 s | 14.2 and 15.8 s | 644 MiB | 613 and 616 MiB | 578,796 | 1/3.5 | 49,687 | 29,106 | 0 |
| 3,068,561 bytes: 6 documents of 449 to 641 KB | 41.9 s | 44.8 s | 821 MiB | 827 MiB | 794,284 | 1/3.9 | 71,749 | 37,940 | 0 |
| 10,700,241 bytes of FineWeb-Edu | 99.0 s | 100.1 s | 810 MiB | 754 MiB | 2,882,099 | 1/3.7 | 265,230 | 124,337 | 0 |

It keeps 2% fewer facts of the same texts than 8.4.0 (50,613, 73,100 and 269,938), as it reads fewer wrongly (below).

| | 8.5.0 | 8.4.0 |
|---|---:|---:|
| The executable, without the grammar | 4,579,344 bytes | 4,513,808 bytes |
| Its start (`meaning version`, the median of 20, three times) | 3.7 to 4.0 ms | 3.3 to 3.4 ms |
| The page's engine (WebAssembly), compressed | 1,358,067 bytes | 1,340,131 bytes |
| The grammar | 3,449,245 bytes | 3,325,685 bytes |

`meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes, both releases on the program
8.5.0 wrote:

| Question to `serve` | 8.5.0 | 8.4.0 |
|---|---:|---:|
| the program read and put in the space, before the first answer | 3.8 to 3.9 s | 3.5 to 4.2 s |
| `ask dog`, `ask bacteria`, `ask city`, `ask leadership` | 2 to 20 ms | 2 to 23 ms |
| `path dog animal`, `path cat animal` | 0.4 to 1.0 ms | 0.4 to 0.7 ms |
| `impact water`, `impact bacteria`, `impact smoking` | 0.4 to 2 ms | 0.3 to 3 ms |
| `find ? cause cancer`, `find bacteria cause ?`, `find ? is toxic`, `find ? produces oil` | 0.3 to 9 ms | 0.2 to 8 ms |
| `findings`, and `findings` again | 651 to 780 ms, then under 1 ms | 683 to 821 ms, then under 1 ms |
| Peak memory | 284 to 302 MiB | 293 to 304 MiB |

A question in a process of its own (`ask water`, `ask dog`, `ask leadership`, `path dog animal`, `impact water`, `find ? cause cancer`,
`find ? is toxic`, `findings`) puts in only its part and takes 0.6 to 1.0 s and 119 to 128 MiB on that program (the median of 3 each;
8.4.0 0.6 to 1.1 s and 118 to 129 MiB). So holding the program pays from about the sixth question on.

In the page's engine (WebAssembly, one thread, under Node.js, one run) the first question to the 10.7 MB program took 5.2 s with 8.4.0, at
326 MiB, and the next ones 0.7 to 30 ms, the first `findings` 0.6 s. A program made up to hold
524,288 facts, the most held whole, took 27 s and 728 MiB with 7.3.0; one of 550,832, asked part by part, 2.7 s for the first question and 12
to 77 ms for the next.

On a program of 1,800,156 facts 6.0.0 took 3.4 to 4.0 s for `ask` and `path` at 492 to 728 MiB; 7.0.0 and later are not measured there.

- **Speed:** 73 to 136 KB/s on the 4 processors, the long documents the slowest, and 68 to 142 for 8.4.0 in turn with it; the machine is shared,
  and 8.4.0 read at 56 to 93 KB/s on it earlier the same day. At those rates of web text 50 GB would take four to seven days. Not run
  beyond 11.8 MB: not verified. The page's engine
  (WebAssembly, one thread, under Node.js) read 1,000,000 bytes in 30.4 to 35.3 s at 571 to 587 MiB, 8.4.0's in 29.2 to 31.6 s at 549 to 561 MiB (four runs each).
- **Long headings:** a table of contents of 231 words, nearly all capitalized, is one sentence no linkage links whole:
  reading it alone takes 8 s and 605 MiB (measured with 6.2.0).

What was measured of earlier releases is in [docs/earlier-releases.md](docs/earlier-releases.md).

## Quality

Every release passes the quality gate, `docker build --target quality` (`tests/quality`, its README says how it is made):
the executable reads three gold sets of FineWeb-Edu sentences, each annotated with the facts it states, 178 constructed
checks of what is read, what follows and what is found, and reads back sentences written from facts with every common noun and verb of
WordNet. CI deploys and releases only after it passes, and the release carries its report (`quality-<version>.md`). It fails when a check
fails or a number falls below `tests/quality/baseline.txt`.

Release 8.5.0 on the three sets. 8.4.0 is scored on the same sentences, with the facts judged for 8.5.0 listed, so that both are scored the
same way:

| Set | Sentences | Precision 8.5.0 | Precision 8.4.0 | Recall 8.5.0 | Recall 8.4.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 70.8% (340 of 480) | 69.5% (338 of 486) | 74.2% (112 of 151) | 71.5% (108 of 151) |
| In whole documents of 449 to 641 KB | 117 | 69.1% (208 of 301) | 67.5% (204 of 302) | 63.5% (47 of 74) | 62.2% (46 of 74) |
| Development | 740 | 59.2% (1,584 of 2,674) | 57.1% (1,559 of 2,730) | 81.9% (596 of 728) | 79.7% (580 of 728) |

- **From facts to sentences and back:** 35 sentence patterns state known facts by how they are made ("Farmers need foods such as {as}, {bs},
  and {cs}."). Filled with the 8,180 common nouns and 2,501 verbs of WordNet, 8.5.0 finds 96.5% of the 296,294 facts they state and 8.4.0 87.1%;
  99.5% and 88.7% of the facts read are stated. The table is in every release's report. 12 of the patterns are new and are the kinds of
  sentence 8.5.0's rules were written for, so this says that those kinds are read whatever the word, not how good the reader is on real text.

  | Pattern | 8.5.0 | 8.4.0 |
  |---|---:|---:|
  | "but not" ("applies to bread but not to milk") and "not ... but" | 98.0 and 97.7% | 49.3 and 49.2% |
  | a role without an article ("John Brown was director of the fund") | 97.4% | 48.7% |
  | "in honor of" | 97.1% | 46.7% |
  | an adverb and a participle ("newly made tiles") | 97.2% | 0% |
  | "according to": of the facts read, those stated | 100% | 50.0% |
  | a verb and a list of three | 89.1% | 90.6% |
  | a list of verbs | 94.3% | 95.0% |
  | the other 27, and "according to" | 93.7 to 98.4% | 93.6 to 98.4% |

  The two that fell are the price of a rule: some 200 nouns the dictionary lists as verbs too are read as nouns ("wireless phones pose
  risks" is no one who phones), so "farmers finger tiles, ..." and 37 more verbs of the backtest are not read where they stand bare in a list.
- **On web text:** of 400 documents that neither release had seen (1.8 MB, from four places far into sample-10BT), 1,610 facts are 8.5.0's alone and
  2,361 8.4.0's alone, by the names they join, of some 42,000. Of 60 drawn at random from each, mixed and judged beside their sentences without
  knowing whose they were, the sentence states 33 of 8.5.0's and 9 of 8.4.0's (a build before its last two rules, on participles with an
  adverb and on who said what).
- **What is still misread:** "middle and high school students" (a noun that two words share), "not only at ... but also in ...", a phrase that
  belongs to the first of two nouns ("the use of drugs in schools"), names with "of" or "for" in them ("Secretary of State"), what
  is called something in quotes, and a clause that says what a noun holds ("the claim that ...").
- **Long documents:** the 117 sentences were drawn at random from six documents (an encyclopedia's articles, lectures, abstracts of
  science, a novel, Darwin's notebooks, scraped pages) and annotated before any reader was run on them; each document is read whole, and
  a sentence is given the facts read where it stands. Reading them found a fault that 8.2.0 mends: in a line longer than 32 KB (these have
  some of 133 and 252 KB) a part could end after "Ms.", in the middle of a sentence. The six give the same facts read in one file as one
  by one, but for one of 73,000 ("her" at the start of a part does not find the name in the sentence before) and the capitals of names
  that two of them write differently.
- **Which word a phrase belongs to:** where the grammar allows both the verb and the noun before it, the definitions tell one of them in
  79% of 113 such places in web text (89), and rightly in 84% of those (75). The places were drawn from texts of FineWeb-Edu and judged when the definitions were
  finished, without seeing what they say, by the one that wrote them; 16 more, where the grammar had linked something else wrongly, are not counted. The weakest step is the
  last, what a preposition mostly does: 11 of 20. Where nothing tells, in 24 of the 113, both facts stay, as before. So facts are lost too where the
  definitions tell wrongly: on the held-out set one that must be found ("repentance mean from sin", which the text says of "turning").
- **Pronouns on web text:** of 57 facts that 45 sentences drawn at random gained by their pronouns 43 are right (a build before the last
  two rules). The wrong ones mostly name the subject where another thing is meant ("The bullet entered near its blow hole", the
  whale's). A pronoun whose name stands further back than the sentence before, or in another paragraph, is left out.
- **Verbs that share an object:** "Farmers grow and sell wheat" gives only that they sell it, as "grow" may stand without an object and
  the grammar puts neither reading first; "The company designs and makes engines" gives both.
- **Of some, not of all:** 90,767 of the 294,573 facts 8.1.0 read of the 10.7 MB are said of only some of a kind (with 7.4.0 85,762 of 275,456). The 40 looked at beside their sentences, drawn at random from marked and unmarked ones, were marked rightly (measured with
  7.4.0).
- **Short names:** of the ends that name a short form after its text gave it, 1,756 in 7.3.0, 59 are left in 7.4.0: 58 in a sentence that
  gives the form itself, which is kept as written, and one after "(CMB, lower left)", which is taken for a remark. 870 are in texts that
  never say what the form stands for, and stay.
- **What a thing is said to be:** the facts 7.4.0 reads of that text are said by 6,695 stems. 11,557 of them say it by one of 2,525 words after "be"
  ("be toxic to"), which `find ? is toxic` finds since 7.2.0, besides the 2,050 a noun says ("toxicity of"); 77 more say by "is a
  producer of" who produces.
- **Contradictions in web text:** on that program 7.3.0 lists 34, most of them one general word for different ones: the people who
  have diabetes and the people who don't, the government of one country and of another. With what is said of only some told apart
  5 were left in 7.4.0. In 3 of them the text says both (black is and is not a color, white too, and a force is and is not required to
  keep a thing in motion: each quotes a view); the other 2 are of different times, and of what is only supposed. 7.6.0 and 8.0.0 list 7.
- **What a thing is:** 40 of 45 answers of `ask`'s `is` line, drawn at random from the 10.7 MB, are right (measured with 6.9.0).
- **What follows, on web text:** half of it is right. A thing follows where one text says every step: of the 10.7 MB as 8.1.0 read it, 2,156 texts, 2,001
  things do. 58,783 more would if one name meant the same in two texts, which `ask` tells apart, and 38,554 if several did, which it
  counts; releases before 8.0.0 gave them all alike as what follows. Of 50 drawn at random from each of the first two, mixed and judged
  without knowing which was which, 24 of what follows are right and 8 of what rests on one name; of 50 that rest on several, looked over
  and not judged one by one, hardly any. No fixed rule was found that tells the right ones of two texts from the wrong. What is wrong of
  what follows is mostly said of one thing and read as said of its kind ("the context is a file"), or misread. In a text that uses its words
  in one sense ("Poodles are dogs. Dogs are mammals.") it holds.
- **One fact in several texts:** 3,247 more places, of 294,573 facts, with 8.1.0: web texts seldom say the same. 3,639 times a text says what a name that
  other texts use too is.
- **Nouns made of verbs:** on the same text 2,456 words that end 14,748 of its kinds are made of 1,750 of its 3,795 verbs; of 100
  drawn at random 97 are. Their "of", "by" and "'s" join 9,127 pairs of a verb and a name, 8,317 of which no fact of the verb
  itself gives. "Of" is taken for what it is done to; in about 10 of 70 it is who does it ("survival of the fittest").
- **Nouns made of adjectives and nouns:** 774 words are made of 747 adjectives and 242 of 216 other kinds. The first list, read
  whole, had 28 false ones among 934 ("hospitality" of "hospital", "waist" of "way"); they were taken out, so how many are false
  on another text is not measured. The nouns of adjectives join 2,006 pairs of an adjective and a name that asking by the
  adjective did not find before, as it is no name. In 72 of 80 drawn at random the thing is so; of the other 8 some were left out since
  ("awareness of history"), and some only measure ("thickness of the sample").
- **What the precisions say:** on the held-out set each fact read was judged against its sentence, but for a few that 6.7.0's
  last rules added and that count as wrong. On the development set a fact that no line lists counts as wrong, right or not,
  so the reader is better than that number.
- **What is missed:** 39 of the 151 required facts, and 132 of the 728 of the development set.

## Build and test

Everything is built and tested through the Dockerfile (`git submodule update --init` first):

```
make test        # docker build --target test: tests/engine (Conforma) and tests/cli.sh
make wasm-test   # docker build --target wasm-test: the WebAssembly library under Node.js
make site        # docker build --target site -o _site
make tools       # the meaning executable, into build/tools
make quality     # docker build --target quality: the quality gate, its report in build/quality/quality.md
make coverage    # docker build --target coverage: which lines of the engine the tests run, build/coverage/coverage.md
```

`make fineweb-cache` downloads the FineWeb-Edu samples (20 documents, 8 of 43 to 108 KB, 6 of 449 to 641 KB) once into `.cache/fineweb`;
the builds pass them in when present, and the quality gate says so when it was not given the six.
`node tests/page_test.mjs _site` opens the built page in Chrome (playwright-core) and uses it as a reader would; CI runs it on
every pull request and on the deployed site.

## Layout

| Path | What it is |
|---|---|
| `src/engine/` | the engine, in Conforma: reader, program, ingest, file, store, the space (expand, world, fixed), compiled, query, main (the executable), lib (the page's library) |
| `src/bridge.*` | the C++ the engine calls through `extern`: the texts of a datasets-server answer |
| `grammar/` | what the engine knows of English: the words it goes by (`words.txt`), which word a phrase belongs to (`phrases.txt`, with WordNet's types, `types.conforma`), how the grammar file and its words file are made of these and Conforma's grammar (`compile.conforma`), and the license of WordNet |
| `conforma/` | the Conforma compiler and runtime (submodule, pinned) |
| `tests/` | `engine/` (the modules), `cli.sh` (the executable), `wasm_test.mjs`, `page_test.mjs`, `quality/` (the quality gate), `texts/` |
| `docs/4.0-conforma.md` | why and how the engine moved onto Conforma, and what was removed |
| `docs/earlier-releases.md` | what was measured of the releases before this one: time, memory, file size and quality |
