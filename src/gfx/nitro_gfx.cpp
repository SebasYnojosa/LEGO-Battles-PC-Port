#include "gfx/nitro_gfx.hpp"

#include <cstring>

namespace lb {

namespace {

uint16_t read_u16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t read_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

RGBA8 bgr555_to_rgba(uint16_t c) {
    RGBA8 out;
    out.r = static_cast<uint8_t>(((c >> 0) & 31u) * 255u / 31u);
    out.g = static_cast<uint8_t>(((c >> 5) & 31u) * 255u / 31u);
    out.b = static_cast<uint8_t>(((c >> 10) & 31u) * 255u / 31u);
    out.a = 255;
    return out;
}

} // namespace

bool parse_nclr(const std::vector<uint8_t>& data, NitroPalette& out, std::string* err) {
    if (data.size() < 16 || std::memcmp(data.data(), "RLCN", 4) != 0) {
        if (err) *err = "Invalid NCLR header (expected RLCN)";
        return false;
    }

    const uint16_t header_size = read_u16(data.data() + 12);
    if (static_cast<size_t>(header_size) + 24 > data.size() ||
        std::memcmp(data.data() + header_size, "TTLP", 4) != 0) {
        if (err) *err = "Missing TTLP section in NCLR";
        return false;
    }

    const uint8_t* sec = data.data() + header_size;
    out.format = read_u32(sec + 8);
    const uint32_t pal_size = read_u32(sec + 16);
    const uint32_t pal_off = read_u32(sec + 20);
    const size_t start = static_cast<size_t>(header_size) + 8 + pal_off;

    if (start + pal_size > data.size()) {
        if (err) *err = "NCLR palette data out of bounds";
        return false;
    }

    const size_t count = pal_size / 2;
    out.colors.resize(count);
    for (size_t i = 0; i < count; ++i) {
        out.colors[i] = bgr555_to_rgba(read_u16(data.data() + start + i * 2));
    }
    return true;
}

bool parse_ncgr(const std::vector<uint8_t>& data, NitroTilesetGfx& out, std::string* err) {
    if (data.size() < 16 || std::memcmp(data.data(), "RGCN", 4) != 0) {
        if (err) *err = "Invalid NCGR header (expected RGCN)";
        return false;
    }

    const uint16_t header_size = read_u16(data.data() + 12);
    if (static_cast<size_t>(header_size) + 32 > data.size() ||
        std::memcmp(data.data() + header_size, "RAHC", 4) != 0) {
        if (err) *err = "Missing RAHC section in NCGR";
        return false;
    }

    const uint8_t* sec = data.data() + header_size;
    out.tiles_y = read_u16(sec + 8);
    out.tiles_x = read_u16(sec + 10);
    out.format = read_u32(sec + 12);
    // sec + 16 = mapping mode
    out.tiled = read_u32(sec + 20);
    const uint32_t data_size = read_u32(sec + 24);
    const uint32_t data_off = read_u32(sec + 28);
    const size_t start = static_cast<size_t>(header_size) + 8 + data_off;

    if (start + data_size > data.size()) {
        if (err) *err = "NCGR pixel data out of bounds";
        return false;
    }

    out.pixels.assign(data.begin() + start, data.begin() + start + data_size);
    return true;
}

std::vector<uint8_t> render_tileset_atlas_rgba(const NitroTilesetGfx& gfx, const NitroPalette& pal, int& out_w, int& out_h) {
    out_w = static_cast<int>(gfx.tiles_x) * 8;
    out_h = static_cast<int>(gfx.tiles_y) * 8;
    std::vector<uint8_t> rgba(static_cast<size_t>(out_w) * out_h * 4, 0);

    const uint32_t total = gfx.tile_count_8x8();
    const uint32_t grid_total = static_cast<uint32_t>(gfx.tiles_x) * gfx.tiles_y;
    const uint32_t count = (total < grid_total) ? total : grid_total;

    for (uint32_t t = 0; t < count; ++t) {
        const uint32_t gx = t % gfx.tiles_x;
        const uint32_t gy = t / gfx.tiles_x;
        for (int py = 0; py < 8; ++py) {
            for (int px = 0; px < 8; ++px) {
                uint8_t idx = 0;
                if (gfx.format == 4) {
                    idx = gfx.pixels[t * 64 + py * 8 + px];
                } else {
                    const uint8_t b = gfx.pixels[t * 32 + py * 4 + (px >> 1)];
                    idx = (px & 1) ? (b >> 4) : (b & 0x0Fu);
                }
                const RGBA8 c = (idx < pal.colors.size()) ? pal.colors[idx] : RGBA8{255, 0, 255, 255};
                const size_t o = ((gy * 8 + py) * out_w + (gx * 8 + px)) * 4;
                rgba[o + 0] = c.r;
                rgba[o + 1] = c.g;
                rgba[o + 2] = c.b;
                rgba[o + 3] = c.a;
            }
        }
    }
    return rgba;
}

} // namespace lb
