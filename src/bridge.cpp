// The prose reader for the engine: see bridge.hpp. Compiled with the engine's program by `conforma build` (natively and by
// em++ for the page), which names it in the program's `extern` block (src/engine/reader.conforma).
#include "bridge.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "prose.cpp"

namespace bridge {
namespace {

// Conforma's packed form (docs/language.md of Conforma, "Packed records"): an unsigned number is a varint of seven bits a
// byte, low bits first, in its shortest form; a signed one is the varint of its zigzag form; a Bool or a U8 is one byte; a
// Float is its eight bytes, low byte first; a String is its length, then its bytes; an enum is the number of its variant,
// then what the variant holds; a struct is its fields in order; a list is its count, then its items.
void put_u(std::vector<std::uint8_t>& o, std::uint64_t v) {
  while (v >= 0x80) {
    o.push_back(static_cast<std::uint8_t>(v | 0x80));
    v >>= 7;
  }
  o.push_back(static_cast<std::uint8_t>(v));
}
void put_i(std::vector<std::uint8_t>& o, std::int64_t v) {
  put_u(o, (static_cast<std::uint64_t>(v) << 1) ^ static_cast<std::uint64_t>(v >> 63));
}
void put_s(std::vector<std::uint8_t>& o, const std::string& s) {
  put_u(o, s.size());
  o.insert(o.end(), s.begin(), s.end());
}
void put_f(std::vector<std::uint8_t>& o, double v) {
  std::uint64_t bits;
  std::memcpy(&bits, &v, 8);
  for (int k = 0; k < 8; k++) o.push_back(static_cast<std::uint8_t>(bits >> (8 * k)));
}
// An end of a fact, as the enum `End` of src/engine/reader.conforma: Nothing, Name(name, names a kind), Value(value, unit,
// attribute), Day(year, month, day). Only what the reader hands on as meaning crosses: not how it told a name from a word.
void put_end(std::vector<std::uint8_t>& o, const pr::Arg& a) {
  switch (a.kind) {
    case pr::A_NAME:
      put_u(o, 1);
      put_s(o, a.name);
      o.push_back(a.kind_name ? 1 : 0);
      break;
    case pr::A_VALUE:
      put_u(o, 2);
      put_f(o, a.value);
      o.push_back(a.unit);
      o.push_back(a.attr);
      break;
    case pr::A_DATE:
      put_u(o, 3);
      put_i(o, a.year);
      o.push_back(a.month);
      o.push_back(a.day);
      break;
    default:
      put_u(o, 0);
  }
}

// The UTF-8 bytes of a code point.
void put_utf8(std::string& o, std::uint32_t c) {
  if (c < 0x80) {
    o += static_cast<char>(c);
  } else if (c < 0x800) {
    o += static_cast<char>(0xc0 | (c >> 6));
    o += static_cast<char>(0x80 | (c & 0x3f));
  } else if (c < 0x10000) {
    o += static_cast<char>(0xe0 | (c >> 12));
    o += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
    o += static_cast<char>(0x80 | (c & 0x3f));
  } else {
    o += static_cast<char>(0xf0 | (c >> 18));
    o += static_cast<char>(0x80 | ((c >> 12) & 0x3f));
    o += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
    o += static_cast<char>(0x80 | (c & 0x3f));
  }
}

int hex_digit(std::uint8_t c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Four hexadecimal digits at d[i..i+4), or -1.
long hex4(const std::vector<std::uint8_t>& d, std::size_t i) {
  if (i + 4 > d.size()) return -1;
  long v = 0;
  for (std::size_t k = 0; k < 4; k++) {
    const int h = hex_digit(d[i + k]);
    if (h < 0) return -1;
    v = v * 16 + h;
  }
  return v;
}

// The JSON string whose opening quote is at d[i], decoded into `out`. Gives the position after its closing quote, 0 when
// the string does not end in `d`, and -1 when it is not a JSON string.
long json_string(const std::vector<std::uint8_t>& d, std::size_t i, std::string& out) {
  std::size_t k = i + 1;
  while (k < d.size()) {
    const std::uint8_t c = d[k];
    if (c == '"') return static_cast<long>(k + 1);
    if (c != '\\') {
      out += static_cast<char>(c);
      k++;
      continue;
    }
    if (k + 1 >= d.size()) return 0;
    const std::uint8_t e = d[k + 1];
    k += 2;
    switch (e) {
      case '"': out += '"'; break;
      case '\\': out += '\\'; break;
      case '/': out += '/'; break;
      case 'b': out += '\b'; break;
      case 'f': out += '\f'; break;
      case 'n': out += '\n'; break;
      case 'r': out += '\r'; break;
      case 't': out += '\t'; break;
      case 'u': {
        if (k + 4 > d.size()) return 0;
        long c1 = hex4(d, k);
        if (c1 < 0) return -1;
        k += 4;
        if (c1 >= 0xd800 && c1 < 0xdc00) {  // a surrogate pair: the second half follows as \uXXXX
          if (k + 6 > d.size()) return 0;
          const long c2 = d[k] == '\\' && d[k + 1] == 'u' ? hex4(d, k + 2) : -1;
          if (c2 >= 0xdc00 && c2 < 0xe000) {
            c1 = 0x10000 + ((c1 - 0xd800) << 10) + (c2 - 0xdc00);
            k += 6;
          } else {
            c1 = 0xfffd;
          }
        } else if (c1 >= 0xdc00 && c1 < 0xe000) {
          c1 = 0xfffd;
        }
        put_utf8(out, static_cast<std::uint32_t>(c1));
        break;
      }
      default:
        return -1;
    }
  }
  return 0;
}

}  // namespace

std::vector<std::uint8_t> row_texts(const std::vector<std::uint8_t>& d, bool last) {
  static const char key[] = "\"text\"";
  std::vector<std::string> texts;
  std::size_t used = 0, i = 0;
  bool whole = true;  // every "text" key up to `i` was read
  while (i + 6 <= d.size()) {
    if (std::memcmp(&d[i], key, 6) != 0 || (i > 0 && d[i - 1] == '\\')) {
      i++;
      continue;
    }
    std::size_t k = i + 6;
    while (k < d.size() && (d[k] == ' ' || d[k] == '\n' || d[k] == '\r' || d[k] == '\t')) k++;
    if (k < d.size() && d[k] != ':') {  // "text" as a value (a column's name), not as a key
      i = k;
      continue;
    }
    while (k + 1 < d.size() && (d[k + 1] == ' ' || d[k + 1] == '\n' || d[k + 1] == '\r' || d[k + 1] == '\t')) k++;
    if (k + 1 >= d.size()) {
      whole = false;
      break;
    }
    if (d[k + 1] != '"') {  // a key "text" whose value is not a string: not a document
      i = k + 1;
      continue;
    }
    std::string t;
    const long end = json_string(d, k + 1, t);
    if (end == 0) {
      whole = false;
      break;
    }
    if (end < 0) throw std::runtime_error("a row's text is not a JSON string (byte " + std::to_string(k + 1) + " of the piece)");
    texts.push_back(std::move(t));
    i = static_cast<std::size_t>(end);
    used = i;
  }
  if (whole) used = last ? d.size() : std::max(used, d.size() > 6 ? d.size() - 6 : std::size_t{0});
  else used = i;
  std::vector<std::uint8_t> o;
  put_i(o, static_cast<std::int64_t>(used));
  put_u(o, texts.size());
  for (const std::string& t : texts) put_s(o, t);
  return o;
}

std::vector<std::uint8_t> read_facts(const std::string& text) {
  const std::vector<pr::Fact> facts = pr::extract(text);
  std::vector<std::uint8_t> o;
  o.reserve(facts.size() * 32 + 8);
  put_u(o, facts.size());
  for (const pr::Fact& f : facts) {
    put_end(o, f.s);
    put_u(o, f.rel);
    put_end(o, f.o);
    o.push_back(f.neg ? 1 : 0);
    o.push_back(f.hedged ? 1 : 0);
    put_i(o, f.year);
    put_u(o, f.count);
    put_u(o, f.off);
  }
  return o;
}

std::string relation_name(std::int64_t code) { return code > 0 && code < pr::kRelN ? pr::kRels[code].name : ""; }
std::string relation_inverse(std::int64_t code) { return code > 0 && code < pr::kRelN ? pr::kRels[code].inverse : ""; }
std::int64_t relation_count() { return pr::kRelN; }
std::int64_t relation_tree(std::int64_t code) { return code > 0 && code < pr::kRelN ? pr::rel_places_in(code) : 0; }
std::int64_t relation_lift(std::int64_t code) { return code > 0 && code < pr::kRelN ? pr::rel_lifts_in(code) : 0; }
std::int64_t tree_count() { return pr::kTreeN; }
std::string tree_name(std::int64_t t) { return t > 0 && t < pr::kTreeN ? pr::kTrees[t].name : ""; }
std::int64_t tree_relation(std::int64_t t) { return t > 0 && t < pr::kTreeN ? pr::kTrees[t].rel : 0; }
std::string tree_above(std::int64_t t) { return t > 0 && t < pr::kTreeN ? pr::kTrees[t].above : ""; }
bool tree_exclusive(std::int64_t t) { return t > 0 && t < pr::kTreeN && pr::kTrees[t].exclusive; }
std::string unit_name(std::int64_t code) { return code > 0 && code < pr::kUnitN ? pr::kUnits[code] : ""; }
std::string attribute_name(std::int64_t code) { return code > 0 && code < pr::kAttrN ? pr::kAttrs[code] : ""; }

}  // namespace bridge
