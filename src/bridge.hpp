// The C++ that the engine (src/engine/*.conforma) calls through Conforma's `extern`: the prose reader (src/prose.cpp).
// Values cross as the C++ types Conforma has for them (std::string, std::int64_t, std::vector<std::uint8_t>), with no
// conversion; facts cross in Conforma's own packed form, so the engine reads them with `unpack` and parses nothing.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bridge {

// The facts the prose reader reads in `text`, packed as Conforma packs a `List<Read>` (src/engine/reader.conforma): the
// count, then each fact's subject, relation, object, negation, hedge, year, count and the offset of its sentence in `text`.
std::vector<std::uint8_t> read_facts(const std::string& text);

// The texts of the rows of a datasets-server answer (FineWeb-Edu's /rows or /filter: {"rows":[{"row":{"text":"..."}}]}),
// read a piece at a time: each "text" whose JSON string ends in `data`, decoded, packed as Conforma packs a `RowTexts`
// (src/engine/ingest.conforma): how many bytes of `data` were used, then the texts. The bytes not used (a text that does not
// end in `data` yet, or the last few, which may start a key) come again at the front of the next piece; `last` says no
// piece follows. Throws on a text that is not a JSON string.
std::vector<std::uint8_t> row_texts(const std::vector<std::uint8_t>& data, bool last);

// The reader's schema, so that the engine stores codes and shows names: a relation's name and how it reads from its object
// ("" past the last code), the number of relations, and the names of the units and attributes of values.
std::string relation_name(std::int64_t code);
std::string relation_inverse(std::int64_t code);
std::int64_t relation_count();

// The schema's trees (src/prose.cpp, kTrees): the tree a relation places its subject in and the tree its object follows up
// (0: none); the number of trees (tree 0 is none); a tree's name, the relation that states it, how what holds a name reads,
// and whether names in it that neither holds share nothing.
std::int64_t relation_tree(std::int64_t code);
std::int64_t relation_lift(std::int64_t code);
std::int64_t tree_count();
std::string tree_name(std::int64_t t);
std::int64_t tree_relation(std::int64_t t);
std::string tree_above(std::int64_t t);
bool tree_exclusive(std::int64_t t);
std::string unit_name(std::int64_t code);
std::string attribute_name(std::int64_t code);

}  // namespace bridge
