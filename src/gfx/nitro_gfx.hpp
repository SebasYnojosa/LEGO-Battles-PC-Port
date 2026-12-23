#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace lb {

struct RGBA8 {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 255;
};

struct NitroPalette {
    uint32_t format = 0; // 3 = 4bpp, 4 = 8bpp
    std::vector<RGBA8> colors;
};

struct NitroTilesetGfx {
    uint16_t tiles_x = 0;
    uint16_t tiles_y = 0;
    uint32_t format = 0;  // 3 = 4bpp, 4 = 8bpp
    uint32_t tiled = 0;   // 0 = 8x8 tiled, 1 = linear
    std::vector<uint8_t> pixels; // Raw pixel data (64 bytes per 8x8 tile for 8bpp, 32 bytes for 4bpp)

    uint32_t tile_count_8x8() const {
        const uint32_t bpt = (format == 3) ? 32u : 64u;
        return bpt ? static_cast<uint32_t>(pixels.size() / bpt) : 0u;
    }
};

bool parse_nclr(const std::vector<uint8_t>& data, NitroPalette& out, std::string* err = nullptr);
bool parse_ncgr(const std::vector<uint8_t>& data, NitroTilesetGfx& out, std::string* err = nullptr);

// Renders all 8x8 tiles of an 8bpp NCGR into a 2D RGBA image (tiles_x*8 by tiles_y*8).
std::vector<uint8_t> render_tileset_atlas_rgba(const NitroTilesetGfx& gfx, const NitroPalette& pal, int& out_w, int& out_h);

} // namespace lb
