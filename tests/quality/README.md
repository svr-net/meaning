# The quality gate

Every release of meaning is measured here, and is not deployed or released unless it passes. The Dockerfile's `quality`
target runs `score.mjs` on the `meaning` executable and writes the report, `quality.md`; the CI job of the same name runs it
on every pull request and every push. Deploy waits for it, and the release attaches its report.

```
docker build --target quality -o out .     # out/quality.md; the build fails when the gate does
node tests/quality/score.mjs build/meaning tests/quality --baseline   # the measured numbers, in baseline.txt's form
```

## What is measured

- **Facts read: precision and recall, on two gold sets.** Each sentence is put alone into a store of its own, and the facts
  it gives (`meaning facts`) are compared with the facts its block lists.
  - A fact is right when the block lists it, as a required fact (`+`, in any of its forms after `|`) or an acceptable one
    (`~`). Any other fact is wrong. Precision is right facts over facts read.
  - A required fact is found when one of its forms was read. Recall is required facts found over required facts.
- **`fineweb.txt`, the development set:** 279 sentences of FineWeb-Edu.
  - P blocks: a random sample of the facts release 4.6.0 read from the first 10 GiB, one sentence each.
  - R blocks: random sentences of random documents.
  - The reader was changed while looking at this set, so its numbers flatter the reader.
- **`heldout.txt`, the held-out set:** 100 sentences of FineWeb-Edu.
  - Annotated before release 4.7.0's reader was run on them, and never used to change it.
  - Half are random sentences of random documents; half random sentences holding a word that the reader's relations start
    from.
  - Its numbers are the ones to trust. When it is used to change the reader, its sentences are moved to the development
    set and new held-out sentences are drawn and annotated first.
- **`checks.txt`, constructed checks:** short texts and the commands run on them (`facts`, `ask`, `path`, `findings`), with
  what their output must and must not hold. They cover:
  - what is read from a sentence;
  - what follows from what is read (derived);
  - what is found against itself (findings).
  Every check must pass.
- **`baseline.txt`:** the numbers a release may not fall below. Raise them when a release does better. Lower one only in a
  pull request that says which sentences got worse and why.

## How the gold sets are annotated

A block lists the facts a careful reader states from the sentence alone, within the reader's relations (`meaning version`
counts them; `src/prose.cpp` names them):

- Names as the text writes them; kinds in the singular, in lower case.
- A fact that holds only of the things the text speaks of ("the drug", "each cell") is not listed.
- Neither is a figure ("is a vehicle to deliver value").
- Neither is anything the sentence does not say.

The annotations are one person's judgment. Some are arguable, and the arguable ones are marked acceptable (`~`), not
required.

## Sources and license

The sentences are quoted from FineWeb-Edu (HuggingFaceFW/fineweb-edu, sample-10BT), released under the Open Data Commons
Attribution License (ODC-By) 1.0 and subject to Common Crawl's terms of use. The number after each id locates the sentence:
- in `fineweb.txt`, its byte offset in the text of the first 10 GiB of sample-10BT (its rows' texts, each after a blank line);
- in `heldout.txt`, the byte offset of its document's line in the JSON lines of the first 225,303 documents.
