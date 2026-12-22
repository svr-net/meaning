# The English grammar

The reader (`src/engine/reader.conforma`) reads text with a grammar of English: each sentence into words, each with its
part of speech, its base form and the word it depends on by which relation. The grammar is learned by Conforma
(`std:grammar`, `grammar_learn`) when the engine is built (the Dockerfile's `grammar` stage), by `learn.conforma`, from:

- **UD_English-EWT**, release 2.15: the English Web Treebank of Universal Dependencies, the training sentences
  (`en_ewt-ud-train.conllu`, 12,544 sentences), pinned by their SHA-256
  (a049fc40822e21593ff89ccd0a4b081443f09fae71b61f813c624aa598f6c566).
  https://github.com/UniversalDependencies/UD_English-EWT, licensed under CC BY-SA 4.0
  (https://creativecommons.org/licenses/by-sa/4.0/). The grammar learned from it (`en.grammar`, shipped with the
  executable and the page) is a work adapted from it and is under the same license.

  Natalia Silveira, Timothy Dozat, Marie-Catherine de Marneffe, Samuel Bowman, Miriam Connor, John Bauer and Christopher
  D. Manning. A Gold Standard Dependency Corpus for English. Proceedings of the Ninth International Conference on Language
  Resources and Evaluation (LREC 2014).

The relations the grammar gives are those of Universal Dependencies (https://universaldependencies.org/u/dep/): the
kinds of relation the reader stores are paths of them and the base forms of the words on those paths, not a list of this
project's.
