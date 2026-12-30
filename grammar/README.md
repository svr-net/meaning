# The words of English

`en.words` is the words a text is read by: 92,416 stems, forms of stems and first names, 2,241,283 bytes. It is a part of a Conforma space
in the bytes the space keeps ("Parts" in `conforma/docs/language.md`), loaded as it is into the space where the names and the facts lie, and a
store keeps it once, as `<SHA-256>.words`. There is no text it is made from any more.

The grammar whose templates these words fill is Conforma's, `conforma/grammar/en.grammar`: links, templates, patterns, endings, suffixes,
and the lists and rules the reader and the questions go by. What is in it, what its links say and what it does not read yet is told in
`conforma/grammar/README.md`. It holds no noun, verb, adjective, adverb or name; a stem names the pattern it fills, and no pattern
names a stem. `en.words` is tagged with the SHA-256 of the grammar it goes with, and another grammar is refused.

## What an entry holds

```
$ meaning index took
s:took
  is         a stem, a form of one or a name
  kept in    the store
  lies in    words
  link       s:took -[v1145 past]-> s:take
$ meaning index fork
s:fork
  is         a stem, a form of one or a name
  kept in    the store
  lies in    words
  tags       near:from, near:against, is:doing, is:kind-act, may:kind-act, is:kind-event, may:kind-event, may:tool and 1 more
  link       s:fork -[fills]-> p:n1
  link       s:fork -[fills]-> p:v431
```

- **A link to the pattern it fills** (`fills`), which says what links the word may make to its left and to its right and how its endings are
  written, so that "cities" is read as "city" with the ending `many`.
- **A link from each form no ending makes to its stem**: "women" to "woman" (`many`), "took" to "take" (`past`).
- **Tags for what it says of the phrases beside it**: which prepositions it takes, and which sort of thing it is.

## Which word a phrase belongs to

The grammar lets a phrase hang from the noun before it and from the verb, and says nothing of which it belongs to: read by it
alone, "The boy ate the cake with a fork" gives both "eat with fork" and "cake with fork". The definitions that tell them apart were each
written by hand and are lists and links of the grammar in the space (`=word:…`, `=phrase:…`, `y:food`): the words that take a preposition
("access to", "add … to"), and what the types of the words say where no word is listed ("cake with cherries" is food with food; "cut with a
saw" is a doing with a tool). `src/engine/phrases.conforma` tells the order in which they are asked. Where none answers, both facts stay.

What sort of thing a noun is was taken from WordNet: a fork is cutlery, which is tableware, and so on up; a noun is of a type by its first two
senses, and beside a word whose type fits by any of them (a cherry is a wood, a tree and a fruit: beside a cake, the fruit). WordNet lists
the senses of a word with the usual ones first, and its authors took that order partly from how often each was marked in texts. Nothing here is
learned from text or counted by the engine.

## Changing it

A word is an entry: it is put, linked or removed in the space, and the part is saved again (`save(Meaning, "en.words", in: "words")`).
`links_words` of `std:links` makes entries of a list of stems by pattern. A changed file has another SHA-256, and a store that has sources
read by the old one keeps both.

## The links

The kinds of relation the reader stores are paths of the grammar's link types (`S O`, `S P MV J`, `M J`, `MX`, …) and the
base forms of the words on those paths. What each link type says is described in `conforma/grammar/README.md`.

## Where the words come from

WordNet 3.1, a dictionary of English by its senses: the words of the open classes, what each takes, what sort of thing a noun is, and which
nouns are made of verbs. Its license, which allows any use, is below, and goes with every file of words as a tag of the sphere `words`
(`notice:`). The first names are Conforma's list up to its release 5.0.0.

Christiane Fellbaum (ed.). WordNet: An Electronic Lexical Database. MIT Press, 1998.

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
