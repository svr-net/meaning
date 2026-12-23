# The English grammar

The reader (`src/engine/reader.conforma`) reads text by the English definitions of `src/engine/english.conforma`: fixed
rules, written once, for how English puts words together (noun phrases, verb groups, clauses, lists, appositions, relative
clauses, prepositional phrases), in which each word is a placeholder of its classes. A word's classes (noun, verb,
adjective, adverb, name; past or participle, gerund) are those a dictionary people wrote gives it. Nothing is learned and
nothing is counted.

The dictionary is compiled by Conforma (`std:links`, `links_compile`) when the engine is built (the Dockerfile's `grammar`
stage), by `compile.conforma`, from:

- **The English dictionary of the Link Grammar project**, release 5.12.5 (`data/en/` of
  https://github.com/opencog/link-grammar, tag `link-grammar-5.12.5`), pinned by the SHA-256 of its source archive
  (04d04c6017a99f38e1cef1fee8238d2c444fffc90989951cfd64331f156d0340). It is licensed under the GNU Lesser General
  Public License, version 2.1 (https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html). The compiled grammar
  (`en.grammar`, shipped with the executable and the page, and kept in each store under its SHA-256) is a work based on
  it and is under the same license.

  Daniel Sleator and Davy Temperley. Parsing English with a Link Grammar. Third International Workshop on Parsing
  Technologies, 1993.

The relations the reader gives are those of Universal Dependencies (https://universaldependencies.org/u/dep/): the kinds
of relation the reader stores are paths of them and the base forms of the words on those paths, not a list of this
project's.
