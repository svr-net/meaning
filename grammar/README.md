# The English grammar

The reader (`src/engine/reader.conforma`) reads text by the English dictionary of the Link Grammar project. The dictionary is
a fixed set of definitions, written by people: each word is a placeholder of the links it may make to its left and to its
right, and a sentence is read by linking its words so that every definition is met. Conforma's `std:links` does the linking;
it keeps every linkage of the least cost that keeps the dictionary's rules. Nothing is learned from text and nothing is
counted.

The dictionary is compiled when the engine is built (the Dockerfile's `grammar` stage), by `compile.conforma`, from:

- **The English dictionary of the Link Grammar project**, release 5.12.5 (`data/en/` of
  https://github.com/opencog/link-grammar, tag `link-grammar-5.12.5`), pinned by the SHA-256 of its source archive
  (04d04c6017a99f38e1cef1fee8238d2c444fffc90989951cfd64331f156d0340). It is licensed under the GNU Lesser General
  Public License, version 2.1 (https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html). The compiled grammar
  (`en.grammar`, shipped with the executable and the page, and kept in each store under its SHA-256) is a work based on
  it and is under the same license.

  Daniel Sleator and Davy Temperley. Parsing English with a Link Grammar. Third International Workshop on Parsing
  Technologies, 1993.

- **WordNet 3.1**, a dictionary of English by its senses, as the npm package `wordnet-db` 3.1.14 carries its database files,
  pinned by the SHA-256 of that package (9b93831ae01771d02f360c1ebf3fe415ed2426a31f2201cb0943025c7403e79a): what sort of thing
  a noun is, and which nouns are made of verbs (see [Which word a phrase belongs to](#which-word-a-phrase-belongs-to)). Its
  license, which allows any use, is [below](#the-license-of-wordnet) and goes with every grammar file, inside it.

  Christiane Fellbaum (ed.). WordNet: An Electronic Lexical Database. MIT Press, 1998.

The grammar file holds the dictionary compiled, the parser's tables and what words say of the phrases beside them, all compressed
with DEFLATE (`src/engine/grammar.conforma`). The same sources give the same bytes on every machine.

## Which word a phrase belongs to

The dictionary lets a phrase hang from the noun before it and from the verb, and says nothing of which it belongs to: read by it
alone, "The boy ate the cake with a fork" gives both "eat with fork" and "cake with fork". Before 8.2.0 the reader kept both, so
one of the two was wrong. `phrases.txt` holds the definitions that tell them apart, each written by hand: the words that take a
preposition ("access to", "add … to"), and what the types of the words say where no word is listed ("cake with cherries" is food
with food; "cut with a saw" is a doing with a tool). The file explains the order in which they are asked. Where none answers, both
facts stay.

`types.conforma` works out what each word says by them, once, when the grammar is built. WordNet says what sort of thing a noun is:
a fork is cutlery, which is tableware, and so on up. The types the definitions speak of are put in a Conforma space
(`space Types`), each once, a sphere in the sphere of the type it is a sort of, tagged with the prepositions it takes and with the
name the definitions give it. The nearest type a noun lies in, and whether one of the types around it takes a preposition, is read
off the space by what lies in what (`over`). The grammar file keeps the answers alone, a few bits for each word, so a program that
reads needs neither WordNet nor the space.

Nothing here is learned from text or counted by the engine. WordNet lists the senses of a word with the usual ones first, and its
authors took that order partly from how often each was marked in texts; a noun is of a type by its first two senses, and beside a
word whose type fits by any of them (a cherry is a wood, a tree and a fruit: beside a cake, the fruit).

## What is amended

Where the dictionary costs a common reading more than a rare one, leaves one out, or marks no difference the reader needs, it
is amended. Each amendment is written in `compile.conforma` beside a sentence that shows it, and says how many times the
definition it changes stands in the dictionary: the build stops when a dictionary has another number.

| What | Example |
|---|---|
| A comma of a list of nouns costs nothing, a comma after an adjective a little | "fruits, honey, corn syrup and sugar" |
| Two nouns with only a comma between are rather two names of one thing than a list | "sepsis, a response" |
| A noun after a comma is one of a list before it is another name, a plural above all | "tea, coffee, milk and juice" |
| A list may be as long as it is after a preposition, and "such as" and "including" take all of it | "crops, including almond, peach, and apple" |
| "such as" and "including" hang from a noun, by a link of their own (`Mz`), and from a verb rather after a comma | "many sports exist, including tennis", "changes can occur such as bone loss" |
| "for example", "for instance", "e.g.", "especially", "particularly" and "notably" say what sorts there are, as "such as" does; the last three of some of a sort only | "foods (e.g., bread and cheese)", "farmers, especially women" |
| A phrase before a list takes the list; what stands in it after its first may have a phrase, a participle or a clause of its own | "foods like bread, cheese, and milk are cheap", "bread, tiles made in Rome, and milk" |
| "various other", "numerous other", "certain other" and "countless other" count a noun as "most other" does | "and various other islands" |
| A name in a list may have another in brackets; between commas "or" gives another name | "insulin resistance (IR), …", "CMYK, or 4-color printing, is used" |
| A colon after a noun says what sorts it has, as "such as" does, and holds its list by a link of its own (`ZL`) | "three things: flour, sugar and butter" |
| "or" joins the objects of a verb as "and" does | "can cause dryness or ulcerations" |
| After a comma "which" says more of the noun before it, before it asks a question | "arteries, which supply blood" |
| What a clause takes its object from is the participle, not "had" | "the drugs, which doctors had prescribed" |
| A clause without "that" after a noun is the last way to read one noun before another | "a pressure increase", but "the bread you ate" |
| "only about", "only around" and "only some" count as "just over" does | "only about 100,000 homes" |
| "is" and "was" before an "-ing" are its verb's | "California was constructing homes" |
| "his or her" is one determiner, "he or she" and "him or her" one pronoun | "each student read his or her book" |
| A comma before "and" opens a clause before it joins a verb | "It is a game, and prices rise and fall" |
| An adjective before a compound noun costs what the compound does | "general farm activities" |
| A verb's "-ing" form stands before a noun as a noun does | "imaging spaces" |
| A heading's noun has what follows it as any other noun has | "Tropical areas including India and Burma." |
| "and even" and "or rather" join what follows a preposition | "such as fever, chills and even a cough" |
| "etc." ends a list as its last word | "butter, cheese, etc. are sold" |
| A noun may stand without its determiner | "used for tennis elbow" |
| Nouns it knows as verbs alone are listed; the plural of a listed noun that it knows as a verb alone is a noun too; sciences and materials it lacks are listed ("mechanics", "statistics", "healthcare", …) | "blood tests and brain scans", "plants, soils and livestock" |
| A word it does not list is one thing when it ends in -is, and says what a thing is like when it is two words ending in -ing | "sepsis", "life-altering" |
| "of" between two proper names makes them one name | "Journal of Medical Ethics" |
| A word that may be a preposition is one before it is part of the verb | "the report calls on governments" |
| "because of" is one preposition; "ran" and "drove" are no participles; a name is no verb | "a spur of the track ran into the river" |
| What is done to a thing may end in "of" | "disposed of in the garbage" |
| An "-ing" after a comma hangs from the verb before it hangs from the noun before the comma | "Music changes the nature of routine tasks, facilitating connections" |
| "using" says how something is done before it says anything of the noun before it | "The wall was built using bricks" |
| "to" stands before a noun when no object follows the word as a verb | "Torah is compared to water" |
| What someone is stands before a given name as before any other; a proper name may have "the" | "worker Joseph May", "the Bakken" |
| A day or a year belongs to the verb before it belongs to the name between | "born in Warsaw in 1867" |
| A word the dictionary does not list is seldom a verb | |
| Only "as" holds a participle that stands alone, by a link of its own (`EY`): so what "not" denies is the verb | "as expected"; "cholera is not caused by bacteria" |
| "by no means" and "in no way" deny as "no longer" does, and "no longer" denies before "longer" says how long a thing is | "Dogs are no longer wolves" |
| "No" says none of what stands right after it before it answers a question | "No company sells cars", but "No, it does not" |
| A question that begins with a name has a comma after it | "Scientists are hopeful" is no question |
| A list of verbs ends in "and" or "or" and costs as little as one of nouns; each comma holds the verb before it and, by a link of its own (`VL`), the comma or the "and" after it, and two verbs with only a comma between seldom share an object | "The oceans absorb heat, store carbon and drive the weather" |
| "-ing" forms and participles join with "and" as verbs do, each with what it has of its own, by a link of their own (`VG`); "are" joins as "is" does | "made by melting sand and adding soda", "built by the Romans and destroyed in 1204" |
| A participle between commas is one of a list before it says how something is done | "washed, dried in ovens, and shipped to Europe" |
| Two things for each of two are rarer than two verbs with an object each | "teaching music and writing songs" |
| A noun right after a verb is its object before it is a quality | "Smoke blocks light" |
| Whom a sentence calls on is the last way to read a noun before or after a verb, and what follows a comma is seldom told to anyone | "Enzymes digest food, copy DNA" tells no one to copy |
| What a verb is said of is one kind of thing before it is two things: a noun before a noun is a part of its name; a person's name is seldom | "make glass bottles", "offer health services", but "gave Mary flowers" |
| A list of three verbs costs more than one of three nouns | "They sell shoes, used cars, and frames" |
| Verbs of its lists that always have an object have none before the preposition `phrases.txt` gives them | "they guard against attacks", "the oil morphs into gas", "they begged for bread" |
| What measures or gathers is a noun by itself; "are" may follow what gathers many; tens and thousands are things too | "one breed", "the team are ready", "units, tens, hundreds and thousands" |
| A name or an abbreviation stands before a noun nearly as easily as a noun does | "MRI and CAT scans" |
| "down", "even", "home", "near" and "still" are seldom verbs, nor are some 200 nouns the dictionary lists as verbs too ("phone", "finger", "disorder"), said of one or of many | "problems, and even many cases", "wireless phones pose risks" |
| The nouns of its lists of persons are marked: a person (`.n-h`), a man (`.n-m`), a woman (`.n-f`), or a person or a thing (`.n-e`); the words among them that name no person ("computer", "carrier") are not, and persons it lists elsewhere are | "he" may be a guard, "it" no physicist |
| A given name it says may be either's is a man's or a woman's where it is clearly one, and a place where it is that first | "Peter", "Anna", "in Paris" |
| A year after the comma of a date; "hopeful" as "happy"; the adjectives of animals are nouns too | "April 23, 1813", "a cat is a feline" |

| "in terms of", "in honor of", "on behalf of", "in addition to" and some 50 more are one preposition each, and "in order to" is a "to" that says what for | "consider the family in terms of its use" |
| "regarding" and "concerning" say what something is about | "a dispute regarding the role of trade" |
| "but" joins two phrases before it is a preposition or opens a clause, and may have "not" before the first or after itself | "not to books but to maps", "in a house but not in a garden", "But not every metal is a magnet" |
| "help" has what it helps do after it before it has a thing | "helps fund transplants" |
| Two verbs that share an object have none of their own | "to detect and monitor resistance" |
| A participle of these verbs says what a thing is like too, and so do "increasing", "underlying" and others that say how a thing is changing or lies | "specialized tools", "increasing attention" |
| A participle with an adverb, before a noun, says what the thing is like before it is a verb | "Farmers need highly trained workers", "newly made houses" |
| Who said it comes after a comma, a full stop or a quotation | "They need newly discovered drugs": the drugs discovered nothing |
| An activity with nothing after it has the kind of it before it | "flash flooding", but "athletes training for a race" |
| "will" and "can" before a verb are its verb's | "the veterinarian will use a wash" names no "will use" |
| Few nouns of what is not counted say what there is to be done; those that do are listed | "the ability to read", but "uses data to make predictions" |
| What someone is ("director", "author", "co-founder") stands after the name without a determiner, also at the end of a sentence; a degree between belongs to neither | "John Brown, MD, director of the fund" |
| "said" says of no one what they are like | "..., said John Brown" |
| Where a thing lies has "the" before it | "in the north of Spain", but "west of the river" |
| A heading may be a noun and what hangs from it | "A look at old gardens", "Fossils from Kenya" |
| "A" at the start is seldom a letter's name; "about" before a number says how near it is; a noun before "'s" may do without a determiner; "cause" is no misspelt "because" | "A circumscribed melanosis", "about 300 hits", "at arm's length", "the cause of the fire" |
| Two words with a long dash between them are two | "a group—within a multitude" |

The kinds of relation the reader stores are paths of the dictionary's link types (`S O`, `S P MV J`, `M J`, `MX`, …) and the
base forms of the words on those paths. What each link type says is described at
https://www.link.cs.cmu.edu/link/dict/summarize-links.html.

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
