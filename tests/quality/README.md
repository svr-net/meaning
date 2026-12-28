# The quality gate

Every release of meaning is measured here, and is not deployed or released unless it passes. The Dockerfile's `quality`
target runs `score.mjs` on the `meaning` executable and writes the report, `quality.md`; the CI job of the same name runs it
on every pull request and every push. Deploy waits for it, and the release attaches its report.

```
make quality     # docker build --target quality, with the whole documents: build/quality/quality.md; fails when the gate does
node tests/quality/score.mjs build/meaning tests/quality .cache/fineweb/larger.json WORDNET --baseline   # the numbers, in baseline.txt's form
node tests/quality/backtest.mjs build/meaning WORDNET --missed 20   # the backtest alone, with 20 missed sentences of each pattern
```

WORDNET is a directory with WordNet's `index.noun`, `index.verb`, `data.noun` and `data.verb`; the Dockerfile takes them from the same
package as the grammar does.

## What is measured

- **Facts read: precision and recall, on three gold sets.** Each sentence is put alone into a store of its own (those of
  `documents.txt` are read where they stand in their documents), and the facts it gives (`meaning facts --fields`) are compared
  with the facts its block lists, by the two names a fact joins and whether it is denied, not by its kind: the kinds are the
  grammar's words, which the gold sets written before release 5.0 do not use.
  - A fact is right when the block lists a fact joining the same two names (in either order), denied as it is, as a required
    fact (`+`, in any of its forms after `|`) or an acceptable one (`~`). Any other fact is wrong. Precision is right facts
    over facts read.
  - A required fact is found when a fact read joins the names of one of its forms. Recall is required facts found over
    required facts.
- **`fineweb.txt`, the development set:** 740 sentences of FineWeb-Edu.
  - P blocks: a random sample of the facts release 4.6.0 read from the first 10 GiB, one sentence each.
  - R blocks: random sentences of random documents.
  - H blocks: the held-out set of releases 4.7.0 to 5.3.0, moved here when release 6.0.0's reader was written with it.
  - N blocks: the held-out set of releases 6.0.0 and 6.1.0, moved here when its sentences were looked at while release 6.2.0
    was measured.
  - T blocks: 100 random sentences of random documents, drawn and annotated before any reader was run on them, and then
    used to write release 6.5.0's. Release 6.4.0, which had not seen them, found 44 of their 85 required facts (51.8%).
  - W blocks: 160 random sentences of random documents, one a document, drawn for release 8.5.0. Their required facts were annotated before
    any reader was run on them, and the facts 8.4.0's reader gave were judged, before anything was changed. Release 8.4.0, which had
    not seen them, found 117 of their 175 required facts (66.9%), and 351 of the 481 facts it read were right (73.0%). They were then used to
    write release 8.5.0's reader.
  - S071, a sentence of the held-out set until release 6.8.0, which showed that "no longer" was not read as a denial.
  - Release 9.0.0's reader reads by another grammar, so it reads many facts that no line listed. Every fact that it or 8.5.0's reads here and
    no line listed was judged ([below](#the-judging-for-release-900)), 1,939 in all: the sentences state 917, which are listed. Until then
    the gold of the P and R blocks listed only facts of the relations of the reader before 5.0, and the precision measured here counted
    every other fact as wrong, right or not: 59.2% for 8.5.0, which is 80.6% now.
  - The readers were changed while looking at this set. The 105 facts that only one of the
    readers of 6.4.0 and 6.5.0 gave and no line listed were judged one by one, shuffled and without the reader's name: the
    47 the sentence states are listed. Release 6.6.0's were judged the same way: of 44 facts that only its reader or only
    6.5.0's gave, the 33 the sentence states are listed. So were release
    6.7.0's: of 414 facts that only its reader or only 6.6.0's gave, the sentences state 179, which are listed. The 25 its last
    rules added after that were judged knowing whose they were: 16 are listed.
    Release 7.6.0's reader, which reads lists of actions and pronouns, was judged the same way against 7.5.0's: the sentences state 66 of
    the 108 facts that only it gave and 5 of the 28 that only 7.5.0's gave, and all 71 are listed.
    Release 8.3.0's reader, which reads lists of examples and of things with something of their own, was judged the same way against
    8.2.0's: the sentences state 29 of the 77 facts that only it gave and 6 of the 64 that only 8.2.0's gave, and all 35 are listed.
    Release 8.5.0's reader, written on this set and on other web sentences, was judged the same way against 8.4.0's: the sentences state 53
    of the 101 facts that only it gave and 19 of the 154 that only 8.4.0's gave, and all 72 are listed. Three required facts got one more form
    of a name: "highly specialized dental treatment" beside "dental treatment" (P040, two facts) and "John Jernigan MD" (W158).
    Its last two rules, on a participle with an adverb and on who said what, were written after that, as P040 had lost its facts; what they
    added was not judged and counts as wrong where no line lists it.
- **`heldout.txt`, the held-out set:** 150 sentences of FineWeb-Edu, 149 drawn for release 6.2.0 and S150 for release 6.8.0,
  in place of S071.
  - Random sentences of random documents of the first 10 GiB; none was left out for what it says. 84 of them state a fact
    between two names that a reader must find (151 required facts); the others state none.
  - Its required facts (`+`) were annotated before any reader was run on its sentences: recall on it is the number to trust.
  - Its acceptable facts (`~`) were added by judging, one by one and without seeing which reader gave each, the 210 facts
    that no line listed and that release 6.1.0's reader or release 6.2.0's read: the 48 the sentence states are listed, the
    other 162 are not. When release 6.3.0's reader was finished, the 32 facts that only it or only 6.2.0's gave were judged
    the same way: the 6 the sentence states are listed. Release 6.4.0's reader gave no fact here that 6.3.0's had not.
    When release 6.5.0's was finished, the 9 facts that only it or only 6.4.0's gave were judged: 4 are listed. Of the
    5 judged for release 6.6.0 the sentence states none. When release 6.7.0's was finished but for its
    last rules, the 96 facts that only it or only 6.6.0's gave were judged: 11 are listed. Its rule for what a comma adds was
    written after that, on the development set and on other sentences; of the 4 facts the rule added here, judged knowing whose
    they were, 3 are listed. Of
    the facts read from S150 (the same by 6.7.0's reader and by 6.8.0's) 2 more are stated and listed. When release 7.6.0's reader was
    finished, 36 were judged: of the 24 facts that only it gave the sentences state 4, which are listed, of the 12 that only 7.5.0's
    gave none. So its precision is that judgment, and a later release's new facts
    count as wrong until judged.
  - Release 8.2.0's reader, which tells the verb's phrases from the noun's, gives no fact here that 8.1.0's had not and no line lists, and
    62 fewer. Its recall is one fact lower, 107 of 151, and so is the baseline: in S097, "Repentance means turning from sin to the
    finished work of Christ by faith", "from sin" is told to be of "turning", which is no name, where 8.1.0 gave "repentance mean from
    sin" too. That was seen after the reader was finished, and nothing was changed for it.
  - When release 8.3.0's reader was finished, the 11 facts that only it gave and the 14 that only 8.2.0's gave were judged, without the
    reader's name: the sentences state 2 of the 11 and none of the 14, and the 2 are listed.
  - When release 8.5.0's reader was finished, the 4 facts that only it gave and the 13 that only 8.4.0's gave were judged the same way:
    the sentences state 1 of the 13 and none of the 4, and the 1 is listed.
  - When release 9.0.0's reader was finished, every fact it or 8.5.0's reads here and no line listed was judged
    ([below](#the-judging-for-release-900)), 288 in all: the sentences state 64, which are listed.
  - It is never used to change the reader. When it is, its sentences are moved to the development set and new held-out
    sentences are drawn and annotated first.
- **`documents.txt`, sentences in whole documents:** 117 random sentences of the first six documents of sample-10BT of 100,000
  tokens or more, 449 to 641 KB each: an encyclopedia's articles on Ireland, lectures, abstracts of science, a novel, Darwin's notebooks
  with a commentary, and scraped pages with lines of 133 and 252 KB.
  - Each document is read whole, all six into one store, and a sentence is given the facts read at a place in it. So this set
    also measures what only a long text has: how it is cut into parts, short forms given far before, and places.
    A fact is kept at the first place that says it, so a required fact is also found when its document said it before, there
    in the same words too.
  - 20 sentences were drawn of each document, those of 20 characters or more, before any was looked at. Three, all of one passage, are
    left out: they run together with the next with no space, so that they are not sentences.
  - All was annotated before any reader was run on them: 74 required facts in 52 of the sentences. Then the facts that no line
    listed, of 8.1.0's reader and of 8.2.0's, were judged one by one, without the reader's name: the 55 the sentences state are
    listed as acceptable. Three required facts got one more form of a name (as "non-tuberculous mycobacteria" for "NTM", which
    the text says it stands for); without them 43 of the 74 would be found, not 46.
  - No reader was changed by its sentences. One of its documents showed, by being read alone and in one file, that a long line
    could be cut after "Ms."; that is mended in 8.2.0 and changed no fact of the 117 sentences.
  - Of the 5 facts that only 8.3.0's reader gave and the 4 that only 8.2.0's gave the sentences state 2 of the 5, which are listed: D112
    offers what ranges "from trellis rings" as it does "from jewelry engraving", which was listed before. Of the 6 that only 8.5.0's
    gave and the 9 that only 8.4.0's gave they state 2 of the 6, which are listed. Of the 250 judged for 9.0.0
    ([below](#the-judging-for-release-900)) they state 36, which are listed.
  - The documents are not in the repository: `make fineweb-cache` downloads them (3 MB, `.cache/fineweb/larger.json`), and the
    set names each by its text's SHA-1. Without them the report says that this set was not measured; the CI job fails.
- **`checks.txt`, constructed checks:** short texts, or several texts each a row of one file, and the commands run on them (`facts`,
  `ask`, `find`, `path`, `impact`, `findings`), with what their output must and must not hold. They cover:
  - what is read from a sentence;
  - what follows from what is read, by one text, and what only two would give (derived);
  - what is found against itself (findings).
  Every check must pass.
- **`backtest.mjs`, from facts to sentences and back:** a sentence pattern written by hand states known facts by how it is made:
  "Farmers need foods such as {as}, {bs}, and {cs}." says that three things are foods. Every pattern is filled with every common noun of
  WordNet that fits (8,180) or every transitive verb (2,501), all are read, and the facts read are compared with the facts the pattern
  states.
  - A noun or a verb is one that WordNet's texts use (a tag count above 0); a noun has no capital in it and a regular plural; a verb is
    one that WordNet says something does to something.
  - It needs nobody's judgment and covers each word in each place, so it finds what gold sets of some hundred sentences cannot:
    the words the grammar knows wrongly, and the kinds of sentence it cannot read. The report lists the words missed in most patterns, and
    some missed sentences of each.
  - It says nothing of how good the reader is on real text, whose sentences are longer and mixed: the gold sets measure that.
  - It changes nothing by itself. A person reads what is missed and mends the definitions it comes from: Conforma's grammar of English, or `grammar/phrases.txt`.
  - The patterns' numbers have floors in `baseline.txt` as the sets' have: the share of the stated facts found for each pattern, and the
    share of all facts read that are stated.
- **`baseline.txt`:** the numbers a release may not fall below. Raise them when a release does better. Lower one only in a
  pull request that says which sentences got worse and why.

## How the gold sets are annotated

A block lists the facts a careful reader states from the sentence alone. The facts written before release 5.0 are in the rule
reader's relations ("Marie Curie born_in Warsaw"); those written since, in the grammar's form ("Marie Curie -- be born in --
Warsaw"). Both are compared by the names they join:

- Names as the text writes them; kinds in the singular, in lower case.
- A fact that holds only of the things the text speaks of ("the drug", "each cell") is not listed.
- Neither is a figure ("is a vehicle to deliver value").
- Neither is anything the sentence does not say.

The annotations are the judgment of one annotator, the one that wrote the reader, and nobody else has checked them. Some are arguable, and the arguable ones are marked acceptable (`~`), not
required.

## The judging for release 9.0.0

Release 9.0.0 reads by Conforma's own grammar of English. Every fact that it or 8.5.0 reads from the three sets and that no line listed
was judged, 2,477 in all, and the 1,017 the sentences state are listed as acceptable (`~`). The judges were language models that were
given the sentence, the facts mixed, and nothing of which reader gave each or what this project is; one judged each fact of the development
set, two each fact of the other sets, where both had to say yes (they agreed on 519 of 538). No person has checked them. They were asked
whether someone who reads the fact alone would take it as something the sentence says. The grammar was not changed by what they said, and
nobody who changed it has read the held-out sentences or those of the documents; it was still changed between the first round of judging and
the second, by the development set.

## Sources and license

The sentences are quoted from FineWeb-Edu (HuggingFaceFW/fineweb-edu, sample-10BT), released under the Open Data Commons
Attribution License (ODC-By) 1.0 and subject to Common Crawl's terms of use. The number after each id locates the sentence:
- in `fineweb.txt`, its byte offset in the text of the first 10 GiB of sample-10BT (its rows' texts, each after a blank line);
  an H block's is the byte offset of its document's line in the JSON lines of the first 225,303 documents, an N block's
  the byte offset of its document's line in the JSON lines of the first 10 GiB, and a W block's, its document, by the first 12
  digits of its text's SHA-1, and its byte offset in that text;
- in `heldout.txt`, the byte offset of its document's line in the JSON lines of the first 10 GiB;
- in `documents.txt`, its document, by the first 12 digits of its text's SHA-1, and its byte offset in that text.
