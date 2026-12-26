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

The grammar file holds the dictionary compiled and the parser's tables, both compressed with DEFLATE
(`src/engine/grammar.conforma`). The same dictionary gives the same bytes on every machine.

## What is amended

Where the dictionary costs a common reading more than a rare one, leaves one out, or marks no difference the reader needs, it
is amended. Each amendment is written in `compile.conforma` beside a sentence that shows it, and says how many times the
definition it changes stands in the dictionary: the build stops when a dictionary has another number.

| What | Example |
|---|---|
| A comma of a list of nouns costs nothing, a comma after an adjective a little | "fruits, honey, corn syrup and sugar" |
| Two nouns with only a comma between are rather two names of one thing than a list | "sepsis, a response" |
| A noun after a comma is one of a list before it is another name | "tea, coffee, milk and juice" |
| A list may be as long as it is after a preposition, and "such as" and "including" take all of it | "crops, including almond, peach, and apple" |
| "such as" and "including" hang from a noun, by a link of their own (`Mz`), and from a verb only after a comma | "many sports exist, including tennis" |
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
| The plural of a listed noun that the dictionary knows as a verb alone is a noun too; sciences and materials it lacks are listed ("mechanics", "statistics", "healthcare", …) | "plants, soils and livestock" |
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
| Whom a sentence calls on is the last way to read a noun before a verb | "Enzymes digest food, copy DNA" tells no one to copy |
| "down", "even", "home", "near" and "still" are seldom verbs | "problems, and even many cases" |
| The nouns of its lists of persons are marked: a person (`.n-h`), a man (`.n-m`), a woman (`.n-f`), or a person or a thing (`.n-e`); the words among them that name no person ("computer", "carrier") are not, and persons it lists elsewhere are | "he" may be a guard, "it" no physicist |
| A given name it says may be either's is a man's or a woman's where it is clearly one, and a place where it is that first | "Peter", "Anna", "in Paris" |
| A year after the comma of a date; "hopeful" as "happy"; the adjectives of animals are nouns too | "April 23, 1813", "a cat is a feline" |

The kinds of relation the reader stores are paths of the dictionary's link types (`S O`, `S P MV J`, `M J`, `MX`, …) and the
base forms of the words on those paths. What each link type says is described at
https://www.link.cs.cmu.edu/link/dict/summarize-links.html.
