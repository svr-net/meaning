# The English grammar

The reader (`src/engine/reader.conforma`) reads text by the grammar of English of [Conforma](https://github.com/svr-net/conforma)
(`conforma/grammar/`, in the submodule): definitions of the closed classes, phrases and clauses of English, written there by the
analysis of descriptive grammars, *The Oxford English Grammar* above all, and templates for the words of the open classes. The grammar
holds none of those words: the nouns, verbs, adjectives and adverbs of WordNet and the first names are a file beside it, each stem with
the pattern it fills, which says what links it may make to its left and to its right, and how its endings are written. A sentence is
read by linking its words so that every definition is met. Conforma's `std:links` does the linking; it keeps
every linkage of the least cost that keeps the grammar's rules. Nothing is learned from text and nothing is counted. What the grammar
is made of, what its links are and what it does not read yet is told in `conforma/grammar/README.md`.

Releases up to 8.5.0 read by the English dictionary of the Link Grammar project, with 136 amendments and 13 lists of words written
here. Neither is used any more.

What is here is made into three things when the engine is built, and no program holds a word of English itself:

- `src/engine/words.conforma`, the tables of words the engine goes by, compiled into it;
- `en.grammar`, the grammar: templates, and what tells which word a phrase belongs to. It names its words by the SHA-256 of their file;
- `en.words`, the words: some 105,000 stems and first names, each once, with the forms no ending makes ("women", "took") and what each
  says of a phrase beside it. What a word is a form of is asked of it, by the reader and by every question.

| File | What it is |
|---|---|
| `words.txt` | the words the engine goes by, in lists, tables and rules of endings, each with what it stands for: which words deny, which say that only some are meant, what a plural's ending becomes, what each suffix makes |
| `words.conforma` | makes of it `src/engine/words.conforma`, which the engine's code asks by name (`is_in(w, L_NOT)`) |
| `phrases.txt` | the definitions that tell which of two words a phrase belongs to |
| `types.conforma` | works out what each word says by them, with the types of WordNet |
| `compile.conforma` | makes the two files, `en.grammar` and `en.words`, of the grammar, its words and those answers |

They are made of:

- **The grammar of Conforma's release**, which the submodule pins.
- **WordNet 3.1**, a dictionary of English by its senses, as the npm package `wordnet-db` 3.1.14 carries its database files,
  pinned by the SHA-256 of that package (9b93831ae01771d02f360c1ebf3fe415ed2426a31f2201cb0943025c7403e79a): the words of the open
  classes and what each takes, what sort of thing a noun is, and which nouns are made of verbs. Its license, which allows any use, is
  [below](#the-license-of-wordnet) and goes with every words file, inside it.

  Christiane Fellbaum (ed.). WordNet: An Electronic Lexical Database. MIT Press, 1998.

The grammar file holds the grammar compiled, the parser's tables and the definitions of phrases; the words file the stems compiled for
that grammar and what each says by those definitions. The parts of both are compressed with DEFLATE (`src/engine/grammar.conforma`). The
same sources give the same bytes on every machine. The store keeps both beside the programs they read, each once under its SHA-256.

## Which word a phrase belongs to

The grammar lets a phrase hang from the noun before it and from the verb, and says nothing of which it belongs to: read by it
alone, "The boy ate the cake with a fork" gives both "eat with fork" and "cake with fork". Before 8.2.0 the reader kept both, so
one of the two was wrong. `phrases.txt` holds the definitions that tell them apart, each written by hand: the words that take a
preposition ("access to", "add … to"), and what the types of the words say where no word is listed ("cake with cherries" is food
with food; "cut with a saw" is a doing with a tool). The file explains the order in which they are asked. Where none answers, both
facts stay.

`types.conforma` works out what each word says by them, once, when the grammar is built. WordNet says what sort of thing a noun is:
a fork is cutlery, which is tableware, and so on up. The types the definitions speak of are put in a Conforma space
(`space Types`), each once, a sphere in the sphere of the type it is a sort of, tagged with the prepositions it takes and with the
name the definitions give it. The nearest type a noun lies in, and whether one of the types around it takes a preposition, is read
off the space by what lies in what (`over`). The words file keeps the answers alone, a few bits for each word, so a program that
reads needs neither WordNet nor the space.

Nothing here is learned from text or counted by the engine. WordNet lists the senses of a word with the usual ones first, and its
authors took that order partly from how often each was marked in texts; a noun is of a type by its first two senses, and beside a
word whose type fits by any of them (a cherry is a wood, a tree and a fruit: beside a cake, the fruit).

## The links

The kinds of relation the reader stores are paths of the grammar's link types (`S O`, `S P MV J`, `M J`, `MX`, …) and the
base forms of the words on those paths. What each link type says is described in `conforma/grammar/README.md`.

## The license of WordNet

```
This software and database is being provided to you, the LICENSEE, by
Princeton University under the following license. By obtaining, using
and/or copying this software and database, you agree that you have
read, understood, and will comply with these terms and conditions.:

Permission to use, copy, modify and distribute this software and
database and its documentation for any purpose and without fee or
royalty is hereby granted, provided that you agree to comply with
the following copyright notice and statements, including the disclaimer,
and that the same appear on ALL copies of the software, database and
documentation, including modifications that you make for internal
use or for distribution.

WordNet 3.1 Copyright 2011 by Princeton University. All rights reserved.

THIS SOFTWARE AND DATABASE IS PROVIDED "AS IS" AND PRINCETON
UNIVERSITY MAKES NO REPRESENTATIONS OR WARRANTIES, EXPRESS OR
IMPLIED. BY WAY OF EXAMPLE, BUT NOT LIMITATION, PRINCETON
UNIVERSITY MAKES NO REPRESENTATIONS OR WARRANTIES OF MERCHANT-
ABILITY OR FITNESS FOR ANY PARTICULAR PURPOSE OR THAT THE USE
OF THE LICENSED SOFTWARE, DATABASE OR DOCUMENTATION WILL NOT
INFRINGE ANY THIRD PARTY PATENTS, COPYRIGHTS, TRADEMARKS OR
OTHER RIGHTS.

The name of Princeton University or Princeton may not be used in
advertising or publicity pertaining to distribution of the software
and/or database. Title to copyright in this software, database and
any associated documentation shall at all times remain with
Princeton University and LICENSEE agrees to preserve same.
```
