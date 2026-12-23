#include "core/pmoc.hpp"

#include <cstring>

namespace lb {

namespace {

uint32_t read_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

int32_t read_i32(const uint8_t* p) {
    return static_cast<int32_t>(read_u32(p));
}

} // namespace

bool decompress_lz11(const uint8_t* src, size_t len, std::vector<uint8_t>& out, std::string* err) {
    if (len < 4 || src[0] != 0x11) {
        if (err) *err = "Invalid LZ11 header (expected 0x11)";
        return false;
    }

    uint32_t decomp_size = static_cast<uint32_t>(src[1]) |
                           (static_cast<uint32_t>(src[2]) << 8) |
                           (static_cast<uint32_t>(src[3]) << 16);
    size_t pos = 4;
    if (decomp_size == 0) {
        if (len < 8) {
            if (err) *err = "Truncated extended LZ11 size header";
            return false;
        }
        decomp_size = read_u32(src + 4);
        pos = 8;
    }

    out.resize(decomp_size);
    size_t out_pos = 0;

    while (out_pos < decomp_size && pos < len) {
        const uint8_t flags = src[pos++];
        for (int bit = 7; bit >= 0 && out_pos < decomp_size; --bit) {
            if ((flags & (1u << bit)) == 0) {
                if (pos >= len) {
                    if (err) *err = "Unexpected EOF in LZ11 literal";
                    return false;
                }
                out[out_pos++] = src[pos++];
            } else {
                if (pos >= len) {
                    if (err) *err = "Unexpected EOF in LZ11 backreference";
                    return false;
                }
                const uint32_t b1 = src[pos++];
                const uint32_t top = b1 >> 4;
                uint32_t length = 0;
                uint32_t disp = 0;

                if (top == 0) {
                    if (pos + 2 > len) return false;
                    const uint32_t b2 = src[pos++];
                    const uint32_t b3 = src[pos++];
                    length = (((b1 & 0xFu) << 4) | (b2 >> 4)) + 0x11u;
                    disp = (((b2 & 0xFu) << 8) | b3) + 1u;
                } else if (top == 1) {
                    if (pos + 3 > len) return false;
                    const uint32_t b2 = src[pos++];
                    const uint32_t b3 = src[pos++];
                    const uint32_t b4 = src[pos++];
                    length = (((b1 & 0xFu) << 12) | (b2 << 4) | (b3 >> 4)) + 0x111u;
                    disp = (((b3 & 0xFu) << 8) | b4) + 1u;
                } else {
                    if (pos + 1 > len) return false;
                    const uint32_t b2 = src[pos++];
                    length = top + 1u;
                    disp = (((b1 & 0xFu) << 8) | b2) + 1u;
                }

                if (disp > out_pos) {
                    if (err) *err = "LZ11 displacement out of bounds";
                    return false;
                }

                for (uint32_t i = 0; i < length && out_pos < decomp_size; ++i) {
                    out[out_pos] = out[out_pos - disp];
                    out_pos++;
                }
            }
        }
    }

    return out_pos == decomp_size;
}

bool decompress_pmoc_if_needed(const std::vector<uint8_t>& src, std::vector<uint8_t>& out, std::string* err) {
    if (src.size() < 16 || std::memcmp(src.data(), "PMOC", 4) != 0) {
        out = src;
        return true;
    }

    const uint32_t total_size = read_u32(src.data() + 4);
    const uint32_t chunk_count = read_u32(src.data() + 8);
    // Offset 12 is max_chunk_comp_size (buffer allocation hint on DS)

    const size_t table_end = 16 + static_cast<size_t>(chunk_count) * 4;
    if (table_end > src.size()) {
        if (err) *err = "Truncated PMOC chunk table";
        return false;
    }

    out.clear();
    out.reserve(total_size);

    size_t pos = table_end;
    std::vector<uint8_t> chunk_buf;

    for (uint32_t c = 0; c < chunk_count; ++c) {
        const int32_t signed_sz = read_i32(src.data() + 16 + c * 4);
        if (signed_sz < 0) {
            // Negative size indicates an uncompressed raw chunk
            const size_t raw_sz = static_cast<size_t>(-signed_sz);
            if (pos + raw_sz > src.size()) {
                if (err) *err = "Truncated raw PMOC chunk";
                return false;
            }
            out.insert(out.end(), src.begin() + pos, src.begin() + pos + raw_sz);
            pos += raw_sz;
        } else {
            const size_t comp_sz = static_cast<size_t>(signed_sz);
            if (pos + comp_sz > src.size()) {
                if (err) *err = "Truncated compressed PMOC chunk";
                return false;
            }
            if (!decompress_lz11(src.data() + pos, comp_sz, chunk_buf, err)) {
                return false;
            }
            out.insert(out.end(), chunk_buf.begin(), chunk_buf.end());
            pos += comp_sz;
        }
    }

    return true;
}

} // namespace lb
