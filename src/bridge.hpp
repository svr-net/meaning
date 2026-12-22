// The C++ that the engine (src/engine/*.conforma) calls through Conforma's `extern`: the texts of a datasets-server answer.
// Values cross as the C++ types Conforma has for them (std::string, std::int64_t, std::vector<std::uint8_t>), with no
// conversion; what is given back crosses in Conforma's own packed form, so the engine reads it with `unpack`.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bridge {

// The texts of the rows of a datasets-server answer (FineWeb-Edu's /rows or /filter: {"rows":[{"row":{"text":"..."}}]}),
// read a piece at a time: each "text" whose JSON string ends in `data`, decoded, packed as Conforma packs a `RowTexts`
// (src/engine/ingest.conforma): how many bytes of `data` were used, then the texts. The bytes not used (a text that does not
// end in `data` yet, or the last few, which may start a key) come again at the front of the next piece; `last` says no
// piece follows. Throws on a text that is not a JSON string.
std::vector<std::uint8_t> row_texts(const std::vector<std::uint8_t>& data, bool last);

}  // namespace bridge
