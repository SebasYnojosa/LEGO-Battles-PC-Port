#pragma once

#include "core/nds_rom.hpp"
#include "gfx/nitro_gfx.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace lb {

// Each LEGO Battles map cell renders a 3x2 grid of 8x8 NDS BG tiles (24x16 pixels).
using Metatile3x2 = std::array<uint16_t, 6>;

constexpr uint16_t kDetailTileOffset = 440;
constexpr int kTilePixelWidth = 24;
constexpr int kTilePixelHeight = 16;

struct MapPoint {
    uint8_t group_id = 0;
    uint8_t x = 0;
    uint8_t y = 0;
};

struct MapPlacedUnit {
    uint8_t group_id = 0;
    uint8_t x = 0;
    uint8_t y = 0;
    uint8_t player_slot = 0;
    uint8_t role_cat = 0;
    uint8_t unit_index = 0;
    uint8_t param5 = 0; // Typically 100 (HP % or facing)
    uint8_t param6 = 0;
    uint8_t param7 = 0;
    uint8_t param8 = 0;
};

struct MapPlacedItem {
    uint8_t group_id = 0;
    uint8_t x = 0;
    uint8_t y = 0;
    uint8_t player_slot = 0;
    uint8_t collectible_id = 0;
};

struct MapTriggerZone {
    uint8_t trigger_id = 0;
    uint8_t x0 = 0;
    uint8_t y0 = 0;
    uint8_t x1 = 0;
    uint8_t y1 = 0;
    uint8_t team = 0;
    uint8_t type = 0;
    uint8_t flags = 0;
};

struct LoadedMap {
    std::string nitro_path;
    std::string stem;
    std::string tileset_name;
    uint8_t width = 0;
    uint8_t height = 0;
    uint8_t header_b9 = 0;
    uint8_t header_b10 = 0;

    std::vector<uint8_t> terrain_layer;   // Layer 0: terrain type / height
    std::vector<uint8_t> flags_layer;     // Layer 1: neighbor / passability bitmask
    std::vector<uint8_t> continent_layer; // Layer 2: continent / region ID
    std::vector<uint16_t> metatile_ids;   // Final tile ID per cell (<440 base, >=440 detail)

    std::vector<Metatile3x2> base_metatiles;
    std::vector<Metatile3x2> detail_metatiles;
    NitroTilesetGfx tileset_gfx;
    NitroPalette tileset_pal;

    std::vector<MapPlacedUnit> placed_units; // Parsed from EVNT (units & buildings)
    std::vector<MapPlacedItem> placed_items; // Parsed from EVNT (collectibles/items)
    std::vector<MapTriggerZone> triggers;    // Parsed from !TRIG
    std::vector<MapPoint> markers;           // Parsed from !MARK
    std::vector<MapPoint> mines;             // Parsed from !MINE

    // Look up the 6 NDS BG tile entries for a given cell's metatile ID.
    bool get_metatile(uint16_t metatile_id, Metatile3x2& out) const;
};

// Loads a .map file along with its tileset NCGR/NCLR, base .tbp, and per-map DetailTiles_*.tbp directly from ROM.
bool load_map_from_rom(const NdsRom& rom, const std::string& map_nitro_path, LoadedMap& out, std::string* err = nullptr);

// Renders the complete map into an RGBA8888 pixel buffer (width*24 by height*16).
std::vector<uint8_t> render_map_rgba(const LoadedMap& map, int& out_w, int& out_h);

} // namespace lb
