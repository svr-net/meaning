# Instructions from the project's owner (verbatim; they take precedence over any summary or earlier design)

- "drive substantially higher compression in `.synprog` … especially for `synaptic-compact` on low-repetition corpora"
- "Use docker build"
- "Do not load document into memory. There should be incremental streaming mechanism to ingest and capsulise data."
- "it should be async incremental streaming and incremental ingestion … synprog supposed to be more compresed not less"
- "Keep js and wasm wrappers tiny and tight and delegate to c++ layer with optimised parallelized vector actor agents running on optimised parallelized fused kernels"
- "I presume we use qpu ecga exponential expansion compression"
- "We got it wrong. I want only .synprog and to be in form of qpu circuits."
- "THE PROGRAM MUST BE PRE-COMPILED AND STORED, SO IT IS JUST LOAD AND RUN."
- "No mutex no locks. Only spin-wait and compare-exchange."
- "Given the uploads is going to become larger and larger even 50gb any optimisation is welcomed"
- "This is a blocker and this is not acceptable. Work on it in a way to use exponential expansion compression and incremental without limits."
- "Can we move away from json"
- "I WANT YOU TO WORK ON COMPRESSION OF 1/1000 SO 50 GB OF SOURCE BECOME 50MB OF MEANING. DO NOT ASK ME A QUESTIONS AND WORK UNTIL YOU COMPLETE THE WORK!!!!!!"
- "Remove .syn and .synprog and local conforma and local fused kernels in svr-net/meaning and replace with svr-net/conforma implementation of programming language"
- "Make budget adaptive and the smallest possible which guarantee optimum meaning extraction"
- "Can we make kind links generic and try to delegate to conforma"
- "conforma  should  build graph on grade level router channels in hnsw already"
- "Let's drop enforced compression in order to achieve better quality meaning and reasoning"
- "Do not limit compression rate"
- "Fix all four, open PR and merge on green bit inside quality assessment as mandatory on every release"
- "Go ahead with storing the expanded space"
- "I instructed you to use common fused kernels which shoul be shared by injected backend which could be CPU,GPU or qpu with fallbacks to GPU simulated qpu and CPU simulated gpu"
- "Yes, keep the grammar in the store" (answering: keep each grammar once by its SHA-256 beside the program files, each source naming the grammar that read it; since "static ones live in conforma and dynamic ones live in git store" the store keeps the words, which are tagged with their grammar, and the grammar is Conforma's)
- "That is the problem about extracting meaning which you will never be able to solve if you base whole meaning on grammars 28mb text. The grammar is supose to be general and universal set of definitions which represents the specific language."
- "Yes, go ahead with the rule grammar, but I would recommend to consider conforma programming language then as the translated grammar but in different space where it is used to extract meaning from given source from mapping relationships from source to conforma grammar"
- "Kind of but the words are just placeholders / variables and the program is always one." (answering: the grammar is one fixed program and a sentence's words only fill its placeholders)
- "Remove meaning it's own rule reader and use link-grammar implementation from conforma"
- "Yes, stop storing the expanded space"
- "We need to fix the rest in the holistic way not just case by case at the point of failure"
- "If we need to overlap the links then we need some kind of priority when overlay" (settled as: the least cost by the grammar, then the shortest links; of those still equal, what all of them say)
- "When I mention link-grammar recursion I thought that would apply to all links directions (left, right, up, down)"
- "Another comment from my side. The more stuff we keep out of EC space the more problematic EC-HNSW searches / queries become as stuff out of EC space is not part of any router graded chanels (label types on links for example). We need to consider everything relevant to be part of EC space and therefore part of / routed by EC-HNSW index for complete and consistent implementation"
- "I hope that fairly static nature of link-grammar part of EC space could be  compiled into conformq templates and only dynamic part to present meaning"
- "Generally we should precompile everything we could / need given performance and determinism we get even if it is temporary in some cases" (settled as: what questions need of a whole program is compiled from its facts once per version and held in memory beside it; the file still holds the facts alone)
- "can we consider stem suffixes as another kind to be handled in ec-hnsw space" (settled as: a noun a suffix makes of a verb stays a name of its own, with an edge to the verb's sphere labelled with the suffix's entry; it says how the word is made, so nothing follows from it)
- "add the adjective and noun stems next" (settled as: the same edge from a noun made of an adjective to the adjective, an entry that lies where its word alone says, and from one made of a noun to that noun's own entry)
- "how we can make links, stems and suffixes working seamlessly and the most effectiveluy in ec-hnsw space", then "Watch PR & build 7.2.0" (settled as: one sphere for each stem, the verb or the word after "be"; every wording of it a point in that sphere, a noun's too ("production of", "toxicity of"), tagged with its link types and with the noun's suffix; every fact one edge from who does it or is so, the noun standing for the end it leaves out; what a noun says is still told apart, and nothing follows from a suffix)
- "should e precompile suffixes as well as links into templates run on optimised fused kernels" (settled as: the rules of the suffixes are a fixed table by a word's ending, compiled into the engine, and each kind of link is read in one pass; matching endings is text work and has no arithmetic for a kernel, and placing all the suffixes takes about 1 ms; where a stem or a wording lies is worked out by Conforma's fused kernels as before)
- "Hold it all in the space" (settled as: the page and `meaning serve`, which answer many questions, hold the whole program in the space once per version, so that a question's facts are found there, by the space's edges and what lies in what, and not picked by lists beside it; a command that answers one question still puts in the part it needs, as do both for a program too large for a page's memory; the answers are the same both ways; nothing of it is stored)
- "2^n=exp(n*ln2) exponential expansion should help with memory on qpu circuit instruction as memory compression" (settled as: not done for the space in memory, as a simulated QPU keeps all 2^n amplitudes, 64 MiB for the 3.2 million coordinates of a 10.7 MB text that take 25 MiB as numbers, and n real qubits give back n bits when read; the idea holds where a short rule gives the rest: the file keeps the facts, and what follows is expanded from them)
- "suffixes and links as precompiled templates with balanced stack/heap allocations" (settled as: the rules of the suffixes and of where a stem or a wording lies are compiled into the engine already, and the words they are used on come from the text; measured, working the places out on the stack takes as long as on the heap, 0.3 s of the 7.4 s it takes to hold a 10.7 MB text, and on all threads no less in all, so neither was kept)
- "fix "some" stored as "all" and short names next" (settled as: what a verb says of only some of a kind is marked with the link of
  the determiner, `D`, for who does it and, in a denial or after "by", for whom or what it is done to; it is a part of the wording, as a
  denial is, in the same sphere of what is done, and opposes nothing in the findings; and once a sentence says what a short form stands
  for, the facts of the sentences after it name that to the end of that text, and a question by either name asks for both)
- "Can we make conforma more compact now that we know more about space it operates and fused kernels required. As well make pages more
  compact." (settled as: in Conforma, a compiled program is linked with the parts of the runtime it uses and a space takes less
  memory, with the same answers and files; the pages say the same in fewer words, "Try it" first, details left to the README)
- "consolidate the menu / tabs better and use page spaces more intuitive / inteligent" (settled as: the three pages have one menu of
  five entries; "Try it" is a workbench, the text and what is in the branch at the left, the question and its answer at the right, a kind
  of question showing only what it takes; it opens with a question to the example answered)
- "Fix lists & pronouns" (settled as: of a list of verbs, "-ing" forms or participles each has what stands before and after the list,
  and what it has of its own; "it", "they", "he" and "she", and "its", "their", "his" and "her", are read as the name they stand for, by
  fixed rules, in their own sentence or the one before in the same paragraph; where two names fit alike they stand for none, and what is
  said of them is no fact; the text says who, not a guess)
- "Fix mixed conclusions" (settled as: what a text says of a word holds of that text's use of it, so a thing follows only where one
  text says every step on the way; a fact is kept once for each text that says it, and a name lies in the space once more for each of
  its texts that says what it is; what would follow if a word meant the same in two texts is told apart, with that word in brackets,
  and what takes more such words is only counted)
- "How Graph-level pattern matching could help here?", then "Go ahead" (settled as: `path` asks the space for the whole way in one
  pattern of edges; a fact of names told apart by text has one edge more for it, between the names themselves; of ways as short it
  may give another than before. `impact` stays a walk from name to name: as a pattern it took longer on the usual question and gave
  the names in another order)
- "I want you to work on "The "HNSW" part: facts are found by edges, labels and what lies in what. No question searches by nearness,
  though Conforma builds that graph too." and use all features of the EC-HNSWC in order to address "The grammar can't tell these two
  sentences apart: • "The boy ate the cake with a fork" gives both "eat with fork" and "cake with fork". • "The boy ate the cake with
  cherries" gives both "eat with cherry" and "cake with cherry". One of the two is wrong each time, because nothing tells it that a
  fork is a tool and cherries are food."", then "Maybe we need something like nearest type" (settled as: a phrase the grammar lets hang
  from the verb and from the noun before it goes to the one it fits, by definitions written by hand: which words take a preposition, and
  which types of things go together; the types are WordNet's, put in a space when the grammar is built, and the nearest type a word lies
  in is read off it by what lies in what; the words file keeps what each word says by them, so reading asks no space; where nothing
  tells, both facts stay)
- "Make sure there is no redundancy in the EC-HNSW and if need to consolidate in order to avoid it" (settled as: a fact and a name
  are held once, in the program, and the lists that said again beside the space what it holds are gone. One thing is said twice still: a fact of names told apart by text has an edge between
  the names themselves too, as `path` asks for a whole way in one pattern)
- "We need to make static parts of the EC-HNSW precompiled while the rest should be dynamically available from the knowledge storage"
  (settled as: what is the same in every program, the worlds of the kinds of link, of the figures and of the dates, and the suffixes, is
  compiled into the engine as the bytes the space keeps and loaded first; since "Any binary representation should be referencable by
  ec-hnsw ..." the static part is Conforma's grammar, with the suffixes and all else that is the same for every text in it, loaded as the
  space keeps it; the rest comes from the program's facts when they are asked)
- "So meaning should pass knowledge storage references required by conforma to provide effective focused EC-HNSW walks" (settled as: an
  entry of a name is called by the name's number in the program, so a question that knows the record knows where a walk starts, and what
  the walk comes to is the record; a fact is its number, found by its two ends and its wording)
- "include in testing larger fineweb documents" (settled as: the first six documents of sample-10BT of 100,000 tokens or more, 449 to
  641 KB each, are downloaded once and cached, never committed; the command's tests read them whole, and the quality gate measures 117
  random sentences where they stand in them, annotated before any reader was run on them; a release needs them)
- "would it help to reverse engineer the correct behaviour and try to replicate", then "Start with the lists", then "is it posible to have
  something like self-continues-backtest by reverse engineering from correct behaviour" (settled as: yes, for finding what the
  definitions of English get wrong, not for changing them by itself, as nothing is learned from text; from a fact that is right and
  missed one goes back to the links that would say it and to what the grammar costs more than they do, and a person writes the general
  rule; and the backtest goes from facts to sentences and back: sentence patterns written by hand, whose facts are known by how they
  are made, are filled with every common noun and verb of WordNet, read, and compared, in the quality gate of every release; lists of
  things and lists of examples were done first)
- "work on it The weakest point is still reading quality: nearly one fact in three read from ordinary web sentences is wrong, and about
  three in ten required facts are missed. That's where I'd work next." (settled as: the reader was changed by what 160 fresh web sentences and
  some 12,500 more showed it reads wrongly, each change a general rule of English written by hand and none for one sentence; the held-out
  sentences were looked at only when it was finished, and are the number to trust)
- "Fix what's still misread", then "I do not want any hard coded rules written and specifically not out of conforma." (the rules of
  English that had been written by hand for the first were taken out again, unreleased, and no more are to be written; what becomes of
  those that releases up to 8.5.0 have is not settled)
- "Create our own link-grammar from Oxford English grammar as basis" (settled as: it lives in Conforma, `grammar/`: definitions of the
  closed classes, phrases and clauses written by the analysis of that book, which is under copyright and is not copied, and the words
  of the open classes from WordNet, with what it says each verb takes. Meaning takes it from a released Conforma in place of the Link
  Grammar project's dictionary, and what is written by hand here, the amendments, the phrase lists and the reader's rules of English,
  goes group by group as the grammar does at least as well: since 9.0.0 the dictionary, the 136 amendments and the 13 lists are gone)
- "Do not hardcode anything in the confirms or meaning. They should contain only precompiled templated implementations. The lists must
  go into git store and be referenced from there." (settled as: no word, ending, list or rule of a language stands in the code of either;
  each is an entry of the space, in Conforma's binary grammar or in the store's words, and the code asks the space for it by the list's
  name)
- "As well extracted naming should be in git store and referenced by templates. So meaning should use conforma precompiled templates and
  git store to present meaning" (settled as: the names read from a text are kept once, in the branch's `.meaning` file, and every fact
  refers to them, and to its kind, by number, as it did; no name read from a text is ever in code)
- "test coverage must be 95%" (settled as: of the lines of the engine's own sources, `src/engine/*.conforma`, that its tests run,
  counted by gcov by the program's own lines (`conforma build --lines`); the Dockerfile's
  `coverage` target fails below it, and a release waits for it)
- "introduce caching by precomiled templateing" (settled as: a template of the grammar is opened when a word first needs it, and the
  reader keeps each word it has met with its templates from one part of a text to the next)
- "use virtual actors and fused kernels to improve performance", then "it is more async nature that we would need in order to blocking
  interactions and eventually it will run on gpu simulated qpu with many cores" (settled as: a step that has work goes on while the
  others do. Reading a source is three steps that hand their work on as messages: its text is cut, its parts are read on all threads,
  and their facts are added and versions written; the program is the same to the byte. In a browser the engine runs in a worker, and
  more workers read parts of a text at once, so that the page never stands still and questions are answered while it reads)
- "i thought weare going to convert classic oxford english grammar into our on conforma link-suffix-grammar which programs will use stem
  from meaning storage to extract meaning and reason on them.", then "yes please and follow the idea", then "i want stems and first names
  out of conforma's compiled templated grammar", and "how templates are going to reference them. through ec-hnsw index somehow?" (settled
  as: Conforma's grammar holds templates alone, the closed classes, the endings and the patterns that other words fill, and no noun,
  verb, adjective, adverb or name; the stems and first names are a file of their own, `en.words`, which the store keeps once. Templates
  and stems are entries of the one space: a stem has a link to the pattern it fills, and the pattern names no stem; a word as written
  is found as any entry is, by its name in the index. The engine asks these words for the forms of a word, in reading and in
  questions, and holds none itself)
- "Use full power of EC-HNSW implementation in Conforma and optimised fused kernels in Conforms to make reasoning optimal", then "Should we
  consider multivector structures ?", then "are we actually git storing EC-HNSW index sections as extracted meaning ?" and "which can be
  chained left-right or up-down during reasoning walks", then "the grammar and words files supposed to be static and shared by all
  ingested. and source text can grow to the 50tb so it is mandatory to be scalable and incremental." (the grammar and its words are kept
  once in a store, for every branch and source. Until 9.0.0 the store held the facts of a branch in
  one file, which was rewritten at every version and read whole, and held at most `--track-max` facts, so it did not grow to such a
  text. Done in 10.0.0: the facts are kept in sections, each a file written once under its SHA-256 and never rewritten, so that a text only adds
  to the store, memory is bounded by a section, texts are read on many machines and joined, and a question reads, through indexes by name, the
  facts its walk passes through; no fact is let go any more)
- "in order to make it more responsive consider async parallel virtual actor section retrieval", then "make sure activation/deactivation of
  the visrtual actors is handled properly so we keep memory consumption tight" (settled as: every section and every index has an actor, called by
  its file's path, which unpacks the file when it is first asked and answers from memory after; a question asks all it needs at once and takes
  the answers in the order of the sections. No more is read at once than four full sections, and no more stays unpacked than 128 MiB: each actor
  says with every answer what it holds, so that one that comes back for a waiting question is counted too, and those that answered longest ago
  are let go. And a question gathers the facts that name what it asks about, step by step, not all that their texts say, which was what took
  most of its time and memory)
- "consider to take more into conforma programming language in order to simplify the interface and improve performance by using conforma's
  platform" (settled as: whatever a program that has nothing to do with meaning would use too goes into Conforma, after release 9.0.0 and in
  this order: files kept once under their SHA-256 with sorted runs and their merging as streams, which sections need (done: `std:files` and `std:index` of
  Conforma 4.2.0); a WebAssembly library
  that comes with its workers, its calls as promises and its kept files, so that `meaning.js` only names them (done: `conformaLoad`'s
  `workers` and `keep` of Conforma 4.3.0); JSON read as a stream, so
  that no C++ is left here (done: `JsonStream` of Conforma 4.4.0); and patterns over the links of a sentence, compiled as those over a space are, in place of the walks written out
  in `reader.conforma`. Linking the words, four fifths of the time of reading, is Conforma's already, so that is where speed is to be won)
- "... -> The "HNSW" part: the links between near neighbours are left out since 8.4.0, because no question used them. What remains are
  the spheres, the two channels and the facts.", then "WHAT HAVE YOU DONE?!?!?" (settled as: those links are a part of the EC-HNSW and
  stay in the space; that they were left out in 8.4.0 was never the owner's word, and is undone in 10.2.0)
- "Make the first Like on the page take ms" (settled as: a branch is put in the space as soon as it is written, not at the first question,
  and its links between near neighbours are made in steps of 20 ms while no question waits; `like` goes along them once they are all
  there, and until then compares the name with every entry, which finds the nearest exactly)
- "Make Like right after loading take ms too" (settled as: a program is put in the space in pieces of some ten milliseconds while no
  question waits, its names first, and `like` asks of no more: asked at once after a 10.7 MB text is loaded it takes 1.2 s in place of
  4.7 s, the time its 131,000 names take to be placed, and 0.1 to 0.2 s once they are; every other question waits for all of the
  program, as before)
- "Make the first ask after loading take ms too" (settled as: a question does not wait until all of a program is in the space: what it
  needs goes in before its turn, and the rest after it, with the same answers; and what the kinds of link and the names say is read first,
  each word looked up once. Asked at once after a 10.7 MB text is loaded, `ask` takes 0.4 s in place of 5.7 s, the time that reading takes,
  and about 0.1 s or less from 1 s after loading on; `like` still waits for the names, `findings` and a drawing of everything for all of it)
- "Why we have lists again?!?! ... Everything must be in EC-HNSW!!!!", then "Move them into the space", then "Move it next" of what lies in
  what (settled as: what a short form
  stands for, what a word is made of and what is made of it, the word the text has for a verb, and which names are on a cycle are asked of
  the space, by its edges and tags, and the tables that said so beside it are let go once all of the program is in, as is the list of which
  fact names what; while the page is still loading, and in a command that answers one question, those only choose what to put in, or are
  read where the facts are not in yet. What lies in what is asked of the space as well: the edge of a fact that says it is told from the rest
  by its label, a name that says it by itself ("smoke detector", a detector) has an edge for it, and every question walks these edges, up or
  down; the table is let go too. Which text uses which name in its own way, and what each kind of link says is done and by which noun, are
  asked of the space since the next instruction was built: such a use is an entry with an edge from its name, and its number says which
  name and which text it is; a wording says itself, by its entry's name and tags. No list of any of it stays beside the space)
- "Any file in pure text is a source. If we have binary presentations of grammars, links, suffixes, lists, ... why are we keeping textual
  source?", then "No one is going to change any of the text from the source!!!! The source is only ingested and it is supposed to be presented
  in binary form in ec-hnsw space and static ones would be part of conforma and dynamic one to be in git store.", then "Any binary
  representation should be referencable by ec-hnsw it is just the place it leave. As I said static ones live in conforma and dynamic ones
  live in git store.", then "Build it overnight ..." (settled as: one index holds all of it, and an entry differs from another only in where
  its bytes are kept. Static is `conforma/grammar/en.grammar`: links, templates, patterns, endings, suffixes, the lists of words and the
  rules of phrases. Dynamic is the store: the words, `<SHA-256>.words` (in git as `grammar/en.words`), and what the texts say. No text of
  a grammar, a list or a rule is kept in either project. `tests/index_test.mjs` reads the files by code of its own and asks the index for
  everything in them, and `meaning index` and the page show it; every release has to pass that test)
- "Test 1gb text", then "this is very slow. any quick optimised fused kernel fixes we can do to improve performance" (settled as: four fifths of
  the time is the linking of words in Conforma, which looks things up and does no arithmetic, so that no kernel applies to it; what was
  slow was a table that spread its keys badly, words tried where none can stand, a sentence of many hundred words read in one piece, and
  here a walk along the links that went round between two words and doubled at every turn, which held the 1 GB run for minutes at a
  sentence. The walk is repaired here, and the other three in Conforma, which come here with its next release. Together the facts are the
  same but for sentences of more than 126 tokens, the quality gate gives the same numbers, and ordinary text takes some 5% less time)
- "work on change on storing repeated names and wordings only once" (settled as: a section holds facts alone, by number; the names and
  wordings of up to 16 sections are in the index that lists them, each once, in an order in which "oil price" lies beside "price", so that this
  index also finds the sections a question needs and takes the place of the hash index that did. Sections are still written once and never
  again: one gets an index of its own, and 16 of those are made one. A store that releases 10 and 11 wrote with sections is not read any
  more; its sources are read again)
- "As well we need to think how we can compress git store more without compromising quality by utilising more features of the ecga and
  high-end indexing solutions as well as smarter precompiled templating. Use this 1gb testing as basis to investigate.", then "Build it then
  release" of the facts (settled as: a section says its facts in the order of the text, and a name or a kind by how many places back it stood
  last, as a text names again and again what it is about; by its number only where the section names it first. A branch's own file stays as
  it was, in the order that loads fastest)
- "would it be beneficial to have small compact forward differential neural network on top of ec-hnsw in case when it is required to imply /
  infer grammar, links, suffixes or any kind of relationships used in conforma", then "train it on existing conforma relationships only and use
  enforced conformal orthonormality instead of weights" (tried after release 12.0.0, outside both projects, and not taken in: it learned from what the grammar and its words say
  and from no text, each relationship one orthonormal conformal transformation, what it implies the nearest entry to where that takes a thing;
  it goes in when it chooses the right reading more often than what is there, and it does not. Of 728 places in web text where a phrase may
  belong to the verb or to the noun the definitions decide 569 and 89% of those rightly, the network 529 and 71% after a minute of training,
  65% after 15; where the definitions keep both facts, 63% and 59%, and always the noun 71%. It infers a hidden type of a thing in 61 to 66%,
  a hidden preposition of a noun or a verb in 18 to 24%)
- "Make questions faster" (settled as: a section holds its facts in blocks of up to 4,096, each packed by itself, with a directory of which
  names each block has, and the facts that say what lies in what in blocks of their own; so a question unpacks the blocks that have what it
  asks about, where it unpacked whole sections, and the answers are the same. A store with sections that a release before wrote is not read
  any more; its sources are read again)
- "Try the short pause" (settled as: a thread of Conforma's that has waited for most of a millisecond pauses between looks, a millisecond at
  most, still by spin-wait and compare-exchange alone; so a waiting `serve` takes 2 to 3% of one processor, not all of them. Questions are
  no faster for it, and one asked after a rest takes 0.7 ms more)
- "How we can make conforma and meaning actually one and all is programming language for synaptic", then "Go ahead with one repository
  svr-net/synaptic, then read_into" (settled as: both projects go on in svr-net/synaptic, joined with their histories, with one build, one
  version, one release and one website, and its `CLAUDE.md` is the one that is kept up from here on. Reading a text is a call of the
  language there, `read_into(S, path)`, with the reader that was here. This replaces the border with Conforma agreed below. Nothing more is
  developed in this repository)

The specification these add up to, as confirmed with the owner:

1. One output: the store holds program files, one per branch (`<branch>.meaning`) and one per section of what a branch read before it (`sections/<first two digits>/<SHA-256>.section`, which holds facts by number, with the indexes that list them and hold their names and wordings once, `.index`; the instructions "the grammar and words files supposed to be static ..." and "work on change on storing repeated names ..."), in Conforma's own binary format (packed records, CRC-32, DEFLATE, SHA-256), and the words that read their sources, each once under its SHA-256 (`<SHA-256>.words`; the instruction "i want stems and first names out ..."), and nothing else. The grammar those words fill is static and is Conforma's (`conforma/grammar/en.grammar`; the instruction "Any binary representation should be referencable ...", which replaced "Yes, keep the grammar in the store"). All of these are binary, and everything in them is an entry of the one space. The engine is a Conforma program (svr-net/conforma, the `conforma/` submodule) compiled ahead of time, so a program just loads and runs. No `.syn`, no `.synprog`, no local conformal geometry and no local fused kernels: Conforma's spaces, kernels and runtime are used instead (the instruction "Remove .syn and .synprog ...", which replaced the `.synprog` and QPU-circuit form of this item). The engine's math is Conforma's fused kernels, one description each, run by the math backend the host injects (the instruction "I instructed you to use common fused kernels ..."): `CONFORMA_MATH` for the executable, the page's `math` option, else the CPU's compiled loops; `gpu` takes the host's GPU, else Vulkan, else the GPU simulated on the CPU, and `qpu` the host's QPU, else the QPU simulated on the level `gpu` takes.
2. No text in any form in a program file: no words, no word codes, no sentence hashes, no wording hashes. Only entities' names. Provenance is the source's SHA-1 plus where in it, for each text that says the fact, where a dataset's texts start in it, and the SHA-256 of the words that read it. The grammar holds templates and the closed classes; the words, the stems and first names that fill the templates, are tagged with the SHA-256 of the grammar they go with; both are kept only in their own files, so that a source can be read again as it was. The reader is Conforma's link grammar (`std:links`) with Conforma's own grammar of English (`conforma/grammar`; the instructions "Remove meaning it's own rule reader ...", which replaced the engine's own definitions of English, and "Create our own link-grammar ...", which replaced the Link Grammar project's dictionary): fixed definitions, written once by people as templates, which the words of WordNet fill from a file of their own, so that every word is a placeholder of the links it may make (the instructions "The grammar is supose to be general ..." and "Kind of but the words are just placeholders ..."); nothing is learned from text and nothing is counted. Which of two words a phrase belongs to is told by definitions too, lists and links of the grammar in the space, with the types of things from WordNet; what they say of each word is tags of the word. No word of English stands in code: the words the engine goes by are lists of the grammar, asked of the space by their names (the instruction "Do not hardcode anything ..."), and what a word is a form of is a link of the word, in reading and in questions. What a fact is taken from is the engine's release, so a source is read again the same way by the words that read it, their grammar and the release that read it.
3. No compression is enforced, and no limit can be put on a program's size (the instruction "Let's drop enforced compression ..." replaced the 1/1000 budget and its adaptive form; "Do not limit compression rate" removed the budget that could still be asked for, `--ratio N`): the file holds every fact read, each offset to the byte, so that meaning and reasoning have all the text said. What follows from the facts is still not stored: it is read off the space the facts expand into when the program runs (exponential expansion compression). That space is not stored either (the instruction "Yes, stop storing the expanded space", which replaced "Go ahead with storing the expanded space"): it is expanded in memory, whole for a program that answers many questions and in part for a command that answers one (the instruction "Hold it all in the space"), and the file holds the facts alone. Everything a question asks by is part of that one space and found through its EC-HNSW index (the instruction "Another comment from my side ..."): the names, the kinds of link (each stem, a verb or the word that tells what a thing is, a sphere holding its wordings, tagged with their link types and, where a noun made of the stem says it, with the noun's suffix), the figures and the dates are entries, and every fact is an edge labelled with its wording's entry; the suffixes that make a noun of a verb, an adjective or another noun are entries too, and such a noun has an edge to its stem labelled with its suffix (the instructions "can we consider stem suffixes ..." and "add the adjective and noun stems next"). A name that several texts use has an entry for each that says what it is, so that what follows is what one text says (the instruction "Fix mixed conclusions"). Where a kind of link, a figure or a date lies comes from itself alone, the same in every program; where a name lies comes from the facts. What questions need of the whole program is compiled from the facts once per version and held in memory, never stored (the instruction "Generally we should precompile everything ...").
4. Incremental without limits, in bounded memory: once memory holds a section of facts they are written as a file that is never written again, and no fact is let go. Reading more only adds files, and a question reads the facts that name what it asks about, each section by an actor of its own, of which no more stay unpacked than there is room for.

Working rules:
- The specification comes before keeping existing behaviour or existing tests. Behaviour that conflicts with it is removed and rebuilt; tests that lock in the old behaviour are rewritten to test the specification (never skipped), and each one changed is listed.
- What the owner asked for is not switched off, left out or made optional without the owner's own word. Such a change is said first, in one
  plain sentence, with what it costs either way.
- Report only measured results; say "not verified" for anything not measured. Never claim something about the store without checking it.
- Do not ask the owner questions while doing this work; state decisions and their reasons instead.
- Build and test only through the Dockerfile and docker.
- Every release passes the quality gate (`tests/quality`, the Dockerfile's `quality` target) and has 95 of 100 lines of the engine run by
  its tests (the `coverage` target): CI deploys and releases only after both, and the release carries the gate's report. A change that lowers a number in `tests/quality/baseline.txt` says which
  sentences got worse and why.

The border with Conforma (agreed with the owner):
- Meaning is a program written in Conforma (the `conforma/` submodule). Conforma owns the language, its runtime, compiling to native
  code and WebAssembly, and spaces: spheres, the search graph, grade channels, how entries meet, fitting, saving and loading.
  Meaning owns reading text into facts, names, sources and offsets, the `.meaning` file, branches and merges, what each relation
  means, questions, findings and the quality gate.
- What meaning needs from Conforma goes into Conforma only when a program that has nothing to do with meaning would use it too, and
  Conforma can explain and test it without mentioning meaning. Otherwise it is written here, in Conforma.
- Meaning pins a released Conforma version (a `vX.Y.Z` tag), never a branch or an unreleased commit, so that each is tested and
  released on its own.
