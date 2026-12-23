#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace lb {

// Decompresses a Nintendo LZ11 (type 0x11) stream.
bool decompress_lz11(const uint8_t* src, size_t len, std::vector<uint8_t>& out, std::string* err = nullptr);

// If data begins with "PMOC", decompresses all chunks (both LZ11-compressed and raw negative-size chunks).
// Otherwise copies data directly into out.
bool decompress_pmoc_if_needed(const std::vector<uint8_t>& src, std::vector<uint8_t>& out, std::string* err = nullptr);

} // namespace lb
