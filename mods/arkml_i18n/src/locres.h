// UE4 .locres reader (versions 0 legacy and 1 compact, as UE 4.17 writes them).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace locres {

// namespace + '\x1f' + key  ->  UTF-8 text
using Table = std::unordered_map<std::string, std::string>;

// Parses a whole .locres file. Returns false (and leaves `out` partly filled) if the data is not
// a locres file or is cut short.
bool Parse(const uint8_t* data, size_t size, Table* out);

}  // namespace locres
