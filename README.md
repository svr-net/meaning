# meaning

Text in, its meaning out. The meaning engine reads text and keeps only what it means: the names of the things it names and
the facts it states between them, each with where it was read (the source's SHA-1 and the offset of its sentence). No
sentence, no word and no wording is kept. What it keeps is a program: files that hold every fact it read, and only grow by more of them
(no limit is put on their size: 10.7 MB of FineWeb-Edu gives a program of 3.1 MB, 1/3.5 of the text);
running the program works out what follows from them, which is never stored.

The engine is a [Conforma](https://github.com/svr-net/conforma) program (`src/engine/*.conforma`), compiled ahead of time by
the Conforma compiler of the `conforma/` submodule into one native executable, `meaning`, and into a WebAssembly library for
the page. It reads text by Conforma's grammar of English, linked by its `std:links`; it learns nothing from text and counts nothing. It
has no C++ of its own.

**Everything it goes by is an entry of one index**, a Conforma space with its EC-HNSW: every link of the grammar, template, ending,
suffix, list and rule, every stem and first name, and every name, kind of link, figure, date and fact read from a text. All of it is
binary, in the bytes the space keeps; no text of a grammar or a list is kept, and none is in the code. Entries differ only in where their bytes are:

| Where | What | |
|---|---|---|
| Conforma, `conforma/grammar/en.grammar` | what is the same for every text: links, templates, patterns, endings, suffixes, lists of words, rules of phrases | 18,854 entries, 3,447,970 bytes |
| the store, `<SHA-256>.words` | the words that fill the templates: stems, their forms, first names | 92,417 entries, 2,241,283 bytes, once for all branches |
| the store, `<branch>.meaning` and `sections/` | what the texts say | as many as their facts need |

`meaning index` counts every part and looks each entry up again by its name, and `meaning index NAME` shows what the index holds under any
word, link, suffix or name, and where that is kept. `tests/index_test.mjs` reads the files with code of its own and fails when the index
lacks anything that is in them; every release has to pass it.

Release 10.7.0, program format 7, built with Conforma 5.0.0. Every release passes the quality gate of `tests/quality` (below),
and carries its report.

## How it works

1. **Read.** Each sentence is read by Conforma's grammar of English (`conforma/grammar`, `grammar/README.md`), linked by its
   `std:links`. The grammar is a fixed set of definitions and templates: a placeholder says which links a word may make to its left and
   to its right (a verb wants a subject to its left and may take an object to its right). The words that fill the placeholders,
   WordNet's stems and first names, are the store's, and no noun, verb, adjective or name is in the grammar. A sentence is
   read by linking its words so that every definition is met. Where linkages overlap, which one holds has
   an order: the least cost by the grammar, then the shortest links, so that a word hangs from the nearest word it can hang
   from; of those still equal none is put before another, and a fact is what all of them say (of some of a kind, where they differ in
   whether it is of all). A phrase that the grammar lets hang from the verb and from the noun before it is told by what the words
   mean: "The boy ate the cake with a fork" is a boy who eats with a fork, "The boy ate the cake with cherries" a cake with cherries
   (`src/engine/phrases.conforma`). First come the words that take the preposition ("a vaccine against", "add … to"), then the types of
   things that go together (a tool with a doing, food with food), by the nearest type a word lies in. The definitions were written by
   hand and are links of the grammar in the space, the types are WordNet's, and what each word says by them is tags of the word. Where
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
   by. Every fact read is kept, and memory stays bounded however long the source: once it holds 524,288 facts, what was read so far is
   written as a section, a file that is never written again, and memory starts anew with the next text (see "Sections" below).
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
   it. A branch that has sections names them in its own file, which holds what was read after them. Files that releases before 4.6 held to a size (`--ratio N`) may store the 2^g-byte window a sentence starts in (its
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
   (`put` with `in:`), which ones decided by where they lie, never by their order; a holder it cannot be put in is followed by
   the stated edge, so none is lost. Nothing is counted and no holder is ranked above another. The links are
   Conforma's: the space keeps a router channel for each grade, and links each sphere to the smallest spheres that hold it and
   to those it crosses (`meets`, inside and overlaps), so that what is asked of a sphere is asked of all that lies in it (`find`).
   What lies in what is an edge as well: the edge of the fact that says it, told from the rest by its label, or one from a name
   that says it by itself, "smoke detector" to "detector". `ask`, `find`, `impact` and `findings` walk those edges up or down, a
   level in one question of the space (`match`), and so have the way to each name too. What an entry lies in is therefore what one text
   says of it, step by step. The spheres go in 4,096 to a message and come out the same way, and
   the space keeps links between near neighbours, the HNSW of its index, made for all names together, a little at a time
   between questions, so that none waits for them; those of the grammar and the words are made once and stay. `like` searches along those links, or, until they are all there, compares the name with
   every entry, and answers with the names near one of which the texts say something alike, the most said of both first. An entry of a name is called by the name's number in the program, so what a walk through the space
   comes to is the program's record itself, with no list between them. A poodle is a dog, a dog a mammal and a pet, so a poodle is a pet, a mammal and an animal.
   A name that holds nothing is a point where the spheres of what holds it overlap (Conforma
   chooses where by the spheres, not by their order); a name in no tree is a point on the band between the worlds, inside no
   sphere.
6. **Place what is said.** Everything a question asks by lies in that one space (`src/engine/world.conforma`), in which the grammar and
   its words lie from the start (`src/engine/language.conforma`), each in a sphere of its own; they stay when a program is taken out. The kinds of
   link have a world of their own, across from the names: each stem a sphere, the verb that tells what is done ("cause") or the
   word that tells what a thing is ("toxic" of "be toxic to"), in it a sphere for each thing said by it that is worded in several ways, and in that a point for
   each wording ("cause", "can cause", "be caused by", denied, of some), tagged with the link types the grammar read it by. What a noun
   made of the stem by a suffix says lies there too, tagged with the suffix: "production of", "production by" and "be producer of"
   with "produce", "toxicity of" with "toxic". Where they lie is worked out from the words alone, so it is the same in every
   program. The suffixes ("-ion", "-er", "-ness", "-ship") are the grammar's, a point each in a sphere of their own, and a noun has an edge to
   what it is made of, tagged with its suffix: "crop production" to "produce" by "-ion", "leadership" to the name "leader" by
   "-ship". That edge says how a word is made and nothing of the world: the words stay apart and nothing follows from it. The
   figures lie along an arc by their size, the dates along another by their day. Every fact is an
   edge, from the one that does it to whom or what it is done to, or to a figure or a date, whichever way the text says it
   ("cholera is caused by bacteria" goes from the bacteria), and the edge's tag is its wording's own entry. A noun stands for the
   end it leaves out: "production of oil" goes from the production to the oil, "production by farmers" from the farmers to the
   production, "toxicity of mercury" from the mercury. So the index
   routes a question from any side: by who, by the wording, the doing or the stem, by a link type or a suffix, by to whom, by all that lies
   in any of these, or by a stretch of figures or years (`match all`, `under`). `path A B` is one question of the
   edges, a pattern (`match`): any number of them, either way, but none that says how a word is made or what a name says by itself, and
   by way of no figure or date. A fact of names that are told apart by text (below) has one edge more, between the names themselves, for that question.
7. **Hold it all in the space, or expand what is asked.** The space is not stored in the file. The page and `meaning serve`, which
   answer many questions, hold the program in it whole for as long as its file stays as it is (a pinned Conforma actor, `Held`,
   `src/engine/held.conforma`). Every name, wording, figure, date and fact is put in as soon as the file is written, imported or first
   asked, in pieces of some milliseconds while no question waits, the names before the facts. A question does not wait for all of it: what
   it needs goes in before its turn, and the rest after it. `like` waits for the names, as what is near is asked of all of them, and
   `findings` and the drawing of everything for all the facts. A question finds the facts it is about there, by the space's edges and by
   what lies in what, which are edges too. A command that answers one question puts in only what that one needs, picked by lists of the facts by name and by kind, and leaves nothing of it
   in the space: putting all of it in takes longer than the answer is worth. `Held` does the same for a branch in
   sections, of which a question reads the facts that name what it is about. The answers are the same in each of these ways, which the tests check, as no answer
   depends on what else is in the space or on where anything was placed. What a short form stands for, what lies in what, what a word is made of and what is
   made of it, the word the text has for a verb, and which names are on a cycle are asked of the space too: the tables that say what of
   these to put there (`src/engine/compiled.conforma`) are let go once all of the program is in. Which texts use a name in their own way,
   and what each kind says is done, are asked of it as well: a name has an edge to each such use, whose number says which name and which
   text it is, and a wording says itself, by its entry's name and tags. So beside the space are only the program's own records and, while
   a text is read, the numbers Conforma's reader gives the kinds of link and the rules it finds in the space, to link words by. A doing is one doing whichever way the text says it: "bacteria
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
| `H` | 0 (the ratio a file was held to by releases before 4.6); the bytes of text read, the parts, the facts read and let go (0 since 10.0.0); the counts of names, facts and sources; the previous version's digest; the grain of the offsets |
| `S` | each source: the SHA-1 of its text, its length, the SHA-256 of the words that read it (in a file that 10.7.0 or an earlier release wrote, of the grammar), and where the texts in it that say a fact start (a dataset's rows), as differences |
| `N` | the names in byte order, front-coded, each marked kind or individual |
| `R` | the kinds of fact, each once (the grammar's path and words), in byte order |
| `F` | the facts, each once for every text that says it, as columns: runs of one kind, objects and subjects as differences, flags (denied, hedged), source and offset, values and dates; the objects, subjects and offsets as byte planes (each byte place of the numbers apart, for DEFLATE) |
| `P` | (a branch with sections) the files that hold what was read before: the SHA-256 of each section, or of an index of sections, its size and its counts |
| `E` | the SHA-256 of every byte before it |
| `K` | (signed versions) the signer's Ed25519 public key and its signature of the digest |

A file that fails a check (a CRC, the digest, the signature, the order of names, a fact written twice, a count) is refused
whole. A file written before 6.0.0 may hold the space its facts expand into (a `G` record before `E`): it is passed over, and
gone when the branch is next written. A file with a `P` record is of format 7, any other of format 6, which releases from 8.0.0 on read
too. Files of formats 4 (before 5.2.0) and 5 (before 8.0.0) are read: they hold the first place of each fact alone
and not where the rows of a dataset start, so that all rows count as one text until the source is read again; and the sources of
format 4 name no grammar. Files of formats 1 to 3 hold the relations of a rule reader this release does not have, and are refused with the
advice to read their sources again. The SHA-256 is checked once over the whole file; a record's CRC is checked only when it fails. A branch's file is written beside it, forced to the device and renamed over it, so a reader sees one version or the
next; each version names the digest of the one it replaced.

## Sections

A text can be larger than any memory, so a branch is not one file that is read and written whole. What was read first lies in
sections, what was read last in the branch's own file:

- **A section** is a program file like any other, `sections/<first two digits>/<SHA-256>.section`. It holds 524,288 facts or a little more (as
  many as a question's space holds whole), ends where a text ends, and is never written again. A single text that says more than twice as many,
  such as a book of 40 MB or a corpus in one plain file, is cut between two of its sentences.
- **Reading more** adds to the branch's own file, and once that is full it becomes the next section. Nothing written before is read or
  written again, so a branch grows by what is added, however large it is.
- **A question** needs only the facts that name what it asks about, and then, step by step, those that say what that lies in or what lies in
  it, until none says more. An index for each 16 sections says which sections name a thing, and whether they say what it lies in or what lies
  in it, so that a walk up or down opens only the sections where it goes on. An index of 16 indexes takes their place, and so on. The facts
  found are joined to one program, each with the text it is of, and the question is asked of that as of any other.
- **Every section has an actor**, and so has every index. It is there as soon as it is asked: it reads and unpacks its file for the first
  question and answers the next from memory, which stays true, as a section is never written again. A question asks all the sections it
  needs at once, so they are read on all threads, and takes the answers in the order of the sections, so that what it finds does not depend
  on which was first. At most four full sections are being read at once, and at most 128 MiB of them stay unpacked: each says with its
  answer what it holds, and those that answered longest ago are let go when there is no more room.
- **Many machines** can read at once, each its own texts into a branch of its own; `merge` joins such branches by listing their sections.
- **Two branches** that hold the same section share its file, and so do two stores put into one. `tidy` removes the sections that no branch
  names, and nothing else removes one; run it when nothing is being read into the store.
- **`export`** writes the branch's files as one after another, and `import` puts them back.

A question looks into at most 4,096 files for each name it asks about, and joins at most 524,288 facts. When there is more, the answer ends by
saying how many files it looked in and how many more name the thing. `entities`, `findings` and `find` with "?" at both ends go through the
files one by one, each by itself. `like` puts in the space what the files say of the name and the facts that say the same of another, and
looks for the nearest among those names. The line of `ask` that says what a name crosses in the space tells only of names the question came to.

## The executable

```
meaning [--threads N] [--repo DIR] [--branch NAME] [--file FILE] [--key FILE] [--trust KEYS] COMMAND [ARGS]
  put [--words SHA256] [FILE|-]
                              one source into the branch
  ingest [--rows] [--commit-bytes N] [--max-segment N] [--batch N] [--section N] [--words SHA256] [FILE...|-]
                              sources streamed in; with --rows each FILE is a datasets-server answer (FineWeb-Edu's /rows
                              or /filter) or JSON lines, and its source the texts of its rows; with --words, read by the words the
                              store keeps under that SHA-256; --section is the facts a section holds (524,288; tests use fewer)
  info | verify | sources | facts [--fields] [N] | entities [N] | findings [N]
  ask NAME [--limit N] | path A B | impact NAME [HOPS] [--limit N] | like NAME [--limit N] | space [NAME] [--limit N]
  find SUBJECT KIND OBJECT [--limit N]
                              the facts that say it, and what follows from what is said of what lies in a name; "?" for
                              any of the three, and a figure, a year or a stretch (1800..1900) for the object
  index [NAME]                what the index holds under a word, a link, a suffix or a name, and where that is kept; without
                              one, every part of the index counted and looked up
  serve                       questions on standard input, one a line, fields separated by tabs (ask NAME [LIMIT],
                              impact NAME [HOPS [LIMIT]], like NAME [LIMIT], find S K O [LIMIT], findings [LIMIT], path A B, space [NAME [LIMIT]], index [NAME]), each
                              answered from the program read once and held whole in the space, then a line "."
  branches | branch NAME [FROM] | delete-branch NAME | merge NAME | export [FILE] | import [FILE|-]
  tidy                        the sections that no branch of the store names are removed
  keygen [FILE] | version
```

The store is `--repo` (default `$MEANING_REPO`, else `./.meaning`): one `<branch>.meaning` per branch, the sections the branches name in
`sections/`, the words that read their sources, each once as `<SHA-256>.words`, and nothing else. The grammar is not in the store: it is
Conforma's, the same whatever is read, and the words are tagged with the SHA-256 of the grammar whose patterns they fill, so that a source
can be read again as it was. Each source names its words (`sources`, `info`), and `verify` checks that the store keeps those the branch's
sources name and that their bytes are what their name says. `MEANING_GRAMMAR` names the grammar (else `/app/build/en.grammar`, where the
Dockerfile puts it; `make tools` gives it beside the executable). The words are `en.words` beside it, else those the store keeps that read
the branch's last source; `--words SHA256` reads with some the store keeps. A question asks the same words what a form is a form of ("grew"). `facts --fields` gives each fact's subject, denial, hedge, kind path, kind words,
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
through `meaning.js`, which names the engine's functions and cuts a source into the pieces they take: the workers the engine runs
in, its calls as Promises and the store the browser keeps are Conforma's own (`conformaLoad({ workers, keep })`). A source is fed
in pieces of 64 KiB; between pieces the engine keeps what it read, never the text: a small state, a log of the facts of the parts read since its program was last
brought up to date, and that program, brought up to date once the log holds 16 MiB. So a piece takes as long however much
came before it. The page shows how much of a file it has read. A file named `.json` or `.jsonl` is read as rows (the
`"text"` values). The store is kept in the browser's IndexedDB from one visit to the next, each file once: the branches, their
sections, and the words under their SHA-256, as the command's store holds them; the grammar comes with the page. A box takes any word,
link, suffix, name or year and shows its entry in the index and where that is kept (`index`). A kept file is read when a question
needs it, not when the page opens; branches that a release up to 10.0.0 kept are carried over at the first visit. Two pages open at once
each have the store as it was when they loaded: read into a branch from one of them at a time. A branch's program is
put in the space once the branch is written, or by the first question to it, and kept for the next ones until the branch is written again; its links
between near names are made after that, 20 ms at a time while no question waits. The engine uses WebAssembly's vector instructions, which Safari has
since 16.4. The page draws the space a question runs in
(`space`): the spheres inside one another by the links Conforma's space keeps;
clicking a sphere shows what holds it (`over`) and what it holds (`under`), and goes on into its own space. Of a branch with
more spheres than can be told apart it draws 60: those that lie inside the most others, each with all that holds it. It draws
the first lines of the example text when it loads. The questions beside that text are asked in a branch of its own, "example". `?math=gpu` (or `shared`, `qpu`) runs the engine's kernels on that math
backend; the version at the foot of the page names the level that took them.

`tandem.html` (Meaning and Conforma in tandem) follows four sentences and three questions through both: what each does, what
passes between them, how long each takes, and what the design does not do. It replays recorded output; `tests/page_test.mjs`
puts the same sentences and questions to the site's engine and fails when a fact, an answer or the file's size differs.

## Measured

10.7.0 reads as 10.0.0 does and writes the same file. What was new in 10.2.0 is measured below, in turn with 10.0.0, and after it what was
new in 10.3.0 and 10.4.0, the first `like` on the page, in 10.5.0, the first `ask`, in 10.6.0, every question after it, and last how 10.7.0 compares. The table of texts is 10.0.0's.

Release 10.0.0, the native executable, 4 processors, `ingest --rows`, with nothing else running; the times and memory of 9.0.0 were measured
earlier on the same day (two runs each of the first text, one of the others):

| Text | Read and written | 9.0.0 | Peak memory | 9.0.0 | Bytes of the files | Of the text | Facts kept | Names |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 2,021,245 bytes of FineWeb-Edu | 10.8 and 10.9 s | 12.0 and 16.0 s | 392 and 414 MiB | 378 and 405 MiB | 620,492 | 1/3.3 | 53,515 | 30,848 |
| 3,068,571 bytes: 6 documents of 449 to 641 KB | 29.4 s | 26.7 s | 575 MiB | 532 MiB | 848,678 | 1/3.6 | 79,537 | 40,722 |
| 10,700,241 bytes of FineWeb-Edu | 63.4 s | 68.0 s | 726 MiB | 748 MiB | 3,083,142 | 1/3.5 | 283,622 | 131,309 |
| 62,337,678 bytes of FineWeb-Edu: 3 sections and the branch's own file | 391.8 s | not run | 988 MiB | not run | 17,752,221 | 1/3.5 | 1,627,840 | 712,758, counted in each file |

The facts are those of 9.0.0. A few that a text says twice are now placed where it says them first; 9.0.0 placed them at the second.

**Memory does not grow with the text.** It holds the part that is not yet a section, and what the readers of the four threads work with.
With sections of 40,000 facts the same 62.3 MB kept 240 to 394 MiB in use in each of six minutes, by the average of the minute, as much in the fifth as in
the first; the process had some 500 MiB and at most 862. With sections of the usual size it has up to a section's 524,288 facts more.

| | 10.2.0 | 10.0.0 |
|---|---:|---:|
| The executable, without the grammar | 5,214,352 bytes | 5,054,640 bytes |
| The page's engine (WebAssembly), compressed | 1,598,215 bytes | 1,562,186 bytes |
| The grammar | 1,257,124 bytes | the same |
| Its words | 539,043 bytes | the same |

A store keeps the grammar and its words once, 1.8 MB together, however many texts and branches it holds.

**A branch in one file.** `meaning serve` holds the whole program in the space. On the 10.7 MB, each question 6 times, in 3 processes:

| Question to `serve` | 10.2.0 | 10.0.0 |
|---|---:|---:|
| the program read and put in the space, in 10.2.0 with the links between near names, before the first answer | 3.4 to 3.5 s | 2.6 to 2.7 s |
| `ask dog`, `ask bacterium`, `ask city`, `ask leadership` | 1 to 16 ms | 1 to 17 ms |
| `path dog animal`, `path cat animal` | 0.3 to 0.7 ms | 0.3 to 0.6 ms |
| `impact water`, `impact bacterium`, `impact smoking` | 0.1 to 0.8 ms | 0.1 to 0.8 ms |
| `find ? cause cancer`, `find bacterium cause ?`, `find ? is toxic`, `find ? produces oil` | 0.4 to 7 ms | 0.4 to 5 ms |
| `like dog`, `like bacterium`, `like city`, `like leadership` | 9 to 54 ms | |
| `findings`, and `findings` again | 211 to 228 ms, then under 1 ms | 206 to 216 ms, then under 1 ms |
| Peak memory | 419 to 485 MiB | 354 to 367 MiB |

So the links cost 0.8 s when a program of this size is loaded, and some 100 MiB.

A question in a process of its own (`ask water`, `ask dog`, `path dog animal`, `find ? is toxic`, `findings`) puts in only its part and takes
0.8 to 0.9 s and 146 to 160 MiB on that program (the median of 3 each; 10.0.0 0.8 to 1.0 s and 145 to 158 MiB). `like dog` looks for the
nearest among all names, so it puts in the whole program: 3.3 s and 467 MiB.
So holding the program pays from about the fifth question on.

**A branch in sections.** On the 62.3 MB, three runs of twelve questions one after another to `serve`, and of single questions each in a process of
its own:

| Question | To `serve` | In a process of its own | Its peak memory |
|---|---:|---:|---:|
| `ask water`, the first question asked | 1.2 to 1.3 s | 1.2 s | 318 to 319 MiB |
| `ask water` again | 0.5 to 0.6 s | | |
| `ask photosynthesis` | 0.11 to 0.14 s | 0.8 to 0.9 s | 286 to 317 MiB |
| `impact water` | 0.6 s | 1.3 to 1.4 s | 341 to 349 MiB |
| `find ? causes cancer` | 0.3 to 0.4 s | 1.0 to 1.3 s | 321 to 334 MiB |
| `path water cancer` | 0.14 to 0.15 s | 0.8 to 1.0 s | 294 to 309 MiB |
| `ask person`, the slowest of the others | 1.0 s | | |
| `like photosynthesis` (10.2.0) | | 0.8 s | 312 MiB |
| `like water` (10.2.0) | | 2.2 s | 427 MiB |

After the twelve `serve` held 349 to 362 MiB. The three sections are not enough for an index, so each question asks them all. The same text cut into 40
sections of 40,000 facts, 32 of them listed by two indexes, takes 1/3.2 of the text, as a name is held once in each section that says something
of it; the same questions took 0.05 to 1.3 s and at most 282 MiB. How long a question takes on thousands of sections: not verified.

In the page's engine (WebAssembly, one thread, under Node.js, two runs) the first question to the 10.7 MB program takes 5.5 s, at 386 and
392 MiB, and the next ones 3 to 19 ms, the first `findings` 0.2 s. With 10.2.0 it took 5.0 and 5.4 s, at 390 and 395 MiB, and
the first `like` 12 s, as it had the links between near names made. With 10.3.0 the first question took 4.3 s, at 404 and 410 MiB, and the first `like` right
after it 52 and 55 ms, comparing the name with every entry; all links were made 4.9 and 5.0 s after the first question, in steps of at most 30 ms, and `like`
took 11 and 12 ms along them, at 472 and 475 MiB. For 36 names, `like` answered the same to the byte before and after. On the page in Chromium, the program put in as a file,
the first `like` as the first question took 48 and 64 ms when asked 5 s later (a third run, 6 s later, 35 ms), and 4.4 s when asked at once, as the program is put in the space first;
with 10.2.0, asked at once, 14.9 s.

10.4.0 puts the names in first. On the page in Chromium, with the program of the 10.7 MB text put in as a file, a new page for each time:

| The first `like` asked | 10.4.0 | 10.3.0 |
|---|---:|---:|
| at once after loading | 1.13 and 1.16 s | 4.66 s |
| 0.5 s, 1 s and 1.5 s after it | 0.72, 0.32 and 0.17 s | 3.05 s after 1.5 s |
| 2.5 s and 4 s after it | 84 and 88 ms | |

It waits for no more than the piece in hand, 0.15 s at most once the names are in. For 200 names `like` answered the same right after loading as
later. Any other question waited for all of the program: `ask` after two `like` at once took 3.3 and 3.4 s more, which is as long in all as
with 10.3.0. The file is read once, where 10.3.0 read it again for the first question and for `info`.

10.5.0 puts what a question needs in before its turn. The same page and program, a new page for each time:

| The first question asked | 10.5.0 | 10.4.0 |
|---|---:|---:|
| `ask`, at once after loading | 0.37, 0.40 and 0.41 s | 5.7 s |
| 0.2 s and 0.5 s after it | 0.25 and 0.15 s | |
| 1 s after it | 64 and 66 ms | 5.7 s |
| 2 s after it | 0.11 s | |
| `like`, at once after loading | 1.22 s | 1.13 and 1.16 s |
| 1.5 s and 2.5 s after it | 0.38 and 0.12 s | 0.17 s and 84 ms |

What is left at once after loading is reading what the 69,531 kinds of link and the names say, which every question but `like` needs. It is done
first now, each word looked up once, so the names are in a little later and `like` with them. Of 570 questions of five kinds (`ask`, `like`,
`find`, `path`, `impact`) none was answered otherwise before all of the program was in than after. Along the links between near names, once those are
made, 18 of the 200 `like` among them were answered a little otherwise than by comparing every name, as such a search is approximate; with 10.4.0
12 of 200.

10.6.0 asks the space what lies in what, along edges, and no longer copies the program for every question, which 10.5.0 and 10.5.1 did. In the
page's engine (WebAssembly, one thread, under Node.js), with all of the same program in the space, both releases in one process and each
question asked of both in turn, the middle time and the longest, in two runs:

| Question | 10.6.0 | 10.5.1 |
|---|---:|---:|
| `ask`, 107 names | 4.3 and 4.5 ms, at most 61 ms | 26 and 27 ms, at most 70 ms |
| `find`, 121 of them | 13 and 16 ms, at most 93 ms | 29 and 34 ms, at most 113 ms |
| `path`, 53 of them | 1.5 and 1.6 ms, at most 3 ms | 24 and 25 ms, at most 29 ms |
| `findings`, the first time | 0.29 and 0.44 s | 0.25 and 0.37 s |
| The drawing of the whole branch, 60 spheres | 0.67 s | 0.47 s |
| All of it in the space, three runs each | 4.7, 5.5 and 6.5 s | 4.7, 5.3 and 5.8 s |
| The space | 226,653 entries, 401,294 edges | 226,643 entries, 322,128 edges |

`impact`, asked of 100 names in a run of its own, takes 0.7 ms, at most 13 ms. The 79,166 edges more are those of names that
say what they are ("smoke detector", a detector). Of 682 questions asked for all they have to tell, `ask` and `find` gave the same lines, but
for 6 answers that name another way as short, and `impact` the same names after as many steps. Of names told alike `ask` gives what a text
says before what a name says by itself, and each of the two by name, so a list cut short may show others.

On the page in Chromium, three times each, the first `ask` takes 0.34, 0.35 and 0.45 s at once after loading (10.5.1: 0.36, 0.46 and 0.56 s)
and 42 to 57 ms when asked 1 s after it (69 to 94 ms); the first `like` at once 1.2, 1.2 and 1.8 s (1.2, 1.3 and 1.3 s).

10.7.0 is built with Conforma 5.0.0, whose spaces have nineteen calls in place of more than eighty, and does what 10.6.0 does: of 463,123
bytes of FineWeb-Edu both write the same file to the byte. In the page's engine under Node.js, the same program of the 10.7 MB, both in one
process and each question asked of both in turn, 299 of 300 answers are the same; the other is a `like`, whose search is approximate.

| Question, of 50 names each | 10.7.0 | 10.6.0 |
|---|---:|---:|
| `ask` | 3.1 ms, at most 17 ms | 3.4 ms, at most 16 ms |
| `find`, what causes it | 3.7 ms, at most 23 ms | 4.1 ms, at most 24 ms |
| `find`, all it does | 8.9 ms, at most 33 ms | 9.2 ms, at most 34 ms |
| `path` | 1.3 ms, at most 3 ms | 1.2 ms, at most 3 ms |
| `impact` | 0.8 ms, at most 5 ms | 0.8 ms, at most 3 ms |
| `like` | 26 ms, at most 132 ms | 27 ms, at most 128 ms |
| `findings` asked after the first question, so that all goes in, three runs | 4.6, 5.1 and 5.3 s | 4.4, 4.5 and 5.3 s |

The command that answers one `like`, three runs each in turn, took 5.2 to 5.3 s (10.6.0: 4.8 to 5.1 s), a part of it as the kinds of link take
0.1 s longer to go in; the others took as long as before.

In a browser (Chromium, 4 processors, the page and its engine in workers), 10.1.0 and 10.0.0 in turn, two runs each:

| In the page | 10.1.0 | 10.0.0 |
|---|---:|---:|
| 1,000,000 bytes of the long documents read, with 3 workers | 8.8 s | 8.7 and 8.9 s |
| the longest the page stood still meanwhile | 9 and 13 ms | 11 and 15 ms |
| after a reload, the first question to them | 0.5 s | 0.9 s |
| after a reload, the first question to the program of the 10.7 MB | 5.8 and 6.0 s | 6.2 and 6.4 s |
| after a reload, `ask photosynthesis` of the 62.3 MB in sections | 2.1 and 2.2 s | 2.0 and 2.1 s |
| the engine, compressed (meaning-core.wasm, meaning-core.js) | 1,560,680 and 29,861 bytes | 1,562,186 and 25,791 bytes |
| `meaning.js` | 162 lines | 278 lines |

- **Speed:** 104 to 187 KB/s on the 4 processors, the long documents the slowest; 159 KB/s over the 62.3 MB. At that rate 50 GB would take 3.6
  days on such a machine, and 50 TB ten years: a text of that size is read in parts by many machines, and their branches joined by `merge`,
  which takes over the sections as they are. Not run beyond 62.3 MB: not verified. The page's engine (WebAssembly) read 1,000,000 bytes in 20.8 and
  21.0 s at 224 and 229 MiB on one thread under Node.js; in a browser it reads on up to 4 threads more.
- **Long headings:** a table of contents of 231 words, nearly all capitalized, is one sentence no linkage links whole:
  reading it alone takes 8 s and 605 MiB (measured with 6.2.0).

What was measured of earlier releases is in [docs/earlier-releases.md](docs/earlier-releases.md).

## Quality

Every release passes the quality gate, `docker build --target quality` (`tests/quality`, its README says how it is made):
the executable reads three gold sets of FineWeb-Edu sentences, each annotated with the facts it states, 182 constructed
checks of what is read, what follows and what is found, and reads back sentences written from facts with every common noun and verb of
WordNet. CI deploys and releases only after it passes, and the release carries its report (`quality-<version>.md`). It fails when a check
fails or a number falls below `tests/quality/baseline.txt`.

Release 10.7.0 on the three sets. It reads as 9.0.0 to 10.6.0 do, by the same grammar, and its numbers are the same. 8.5.0 is scored on the same
sentences, with the facts judged for 9.0.0 listed, so that both are scored the same way:

| Set | Sentences | Precision 10.7.0 | Precision 8.5.0 | Recall 10.7.0 | Recall 8.5.0 |
|---|---:|---:|---:|---:|---:|
| Held out | 150 | 78.3% (397 of 507) | 75.4% (362 of 480) | 80.1% (121 of 151) | 74.2% (112 of 151) |
| In whole documents of 449 to 641 KB | 117 | 67.0% (234 of 349) | 70.1% (211 of 301) | 67.6% (50 of 74) | 63.5% (47 of 74) |
| Development | 740 | 80.3% (2,252 of 2,804) | 80.6% (2,154 of 2,674) | 83.8% (610 of 728) | 81.9% (596 of 728) |

- **What the precisions say:** every fact that one of the two reads and no line listed was judged against its sentence, without saying whose it
  was: 2,477 facts, by language models, which nobody has checked (`tests/quality/README.md`). Until 8.5.0 the development set counted what no
  line lists as wrong, right or not, so its 59.2% of then is the 80.6% of now.
- **Worse than 8.5.0:** of the facts read in the whole documents more are right (234, not 211) and more are wrong (115, not 90). Four of the
  117 sentences (D088, D097, D100, D112) give 30 of the 115, and gave 3 of the 90. Without the four it is 72.7%, and 69.8% with 8.5.0. What is
  misread in them was not looked at and the grammar was not changed for them, as this set and the held-out one are never used for that.
- **From facts to sentences and back:** 35 sentence patterns state known facts by how they are made ("Farmers need foods such as {as}, {bs},
  and {cs}."). Filled with the 8,180 common nouns and 2,501 verbs of WordNet, 10.7.0 finds 99.0% of the 299,954 facts they state and 8.5.0 96.5%;
  99.8% and 99.5% of the facts read are stated. The weakest pattern is a list of verbs ("Farmers buy bricks, sell tiles, and ..."), 96.0%. The
  table is in every release's report. It says that these kinds of sentence are read whatever the word, not how good the reader is on real
  text.
- **What is still misread:** a noun and a verb that could be one name ("The firm helps people buy cars" gives "firm helps person buy car"), a
  clause after a preposition ("The firm made cars after the war had ended" gives "firm made car after war"), what stands in an unusual
  order ("On the hill stood a castle" gives nothing), "its own" with no noun after it, long lists, and phrases with "of", "for", "in" and
  "to" that could belong to several words.
- **Long documents:** the 117 sentences were drawn at random from six documents (an encyclopedia's articles, lectures, abstracts of
  science, a novel, Darwin's notebooks, scraped pages) and annotated before any reader was run on them; each document is read whole, and
  a sentence is given the facts read where it stands. Reading them found a fault that 8.2.0 mends: in a line longer than 32 KB (these have
  some of 133 and 252 KB) a part could end after "Ms.", in the middle of a sentence. The six give the same facts read in one file as one
  by one, but for one of 73,000 ("her" at the start of a part does not find the name in the sentence before) and the capitals of names
  that two of them write differently.
- **What is missed:** 30 of the 151 required facts of the held-out set, and 118 of the 728 of the development set.

What follows was measured with earlier releases, which read by another grammar, and not again since:

- **Which word a phrase belongs to:** where the grammar allows both the verb and the noun before it, the definitions tell one of them in
  79% of 113 such places in web text (89), and rightly in 84% of those (75). The places were drawn from texts of FineWeb-Edu and judged when the definitions were
  finished, without seeing what they say, by the one that wrote them; 16 more, where the grammar had linked something else wrongly, are not counted. The weakest step is the
  last, what a preposition mostly does: 11 of 20. Where nothing tells, in 24 of the 113, both facts stay, as before. So facts are lost too where the
  definitions tell wrongly: on the held-out set one that must be found ("repentance mean from sin", which the text says of "turning").
- **Pronouns on web text:** of 57 facts that 45 sentences drawn at random gained by their pronouns 43 are right (a build before the last
  two rules). The wrong ones mostly name the subject where another thing is meant ("The bullet entered near its blow hole", the
  whale's). A pronoun whose name stands further back than the sentence before, or in another paragraph, is left out.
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
| `src/engine/` | the engine, in Conforma: reader, program, ingest, file, store, the space (language, expand, world, index), compiled, query, main (the executable), lib (the page's library) |
| `grammar/` | `en.words`, the words that fill the grammar's templates, as a store keeps them; what they are and the license of WordNet, which they come from |
| `conforma/` | the Conforma compiler and runtime (submodule, pinned) |
| `tests/` | `engine/` (the modules), `cli.sh` (the executable), `index_test.mjs` (all of it found through the index), `wasm_test.mjs`, `page_test.mjs`, `quality/` (the quality gate), `texts/` |
| `docs/4.0-conforma.md` | why and how the engine moved onto Conforma, and what was removed |
| `docs/earlier-releases.md` | what was measured of the releases before this one: time, memory, file size and quality |
