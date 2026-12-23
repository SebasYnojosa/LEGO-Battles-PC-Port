#include "map/map_loader.hpp"
#include "core/pmoc.hpp"

#include <algorithm>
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

struct Arm9TreeRange {
    uint32_t start_key = 0;
    std::vector<uint8_t> values;
};

struct Arm9TileTables {
    bool loaded = false;
    bool valid = false;
    std::vector<Arm9TreeRange> tree_ranges;
    std::array<std::array<uint8_t, 6>, 16> wall_odd{};
    std::array<std::array<uint8_t, 6>, 16> wall_even{};
    std::array<uint16_t, 4> wall_color{};

    bool init_from_rom(const NdsRom& rom) {
        if (loaded) return valid;
        loaded = true;
        valid = false;

        std::vector<uint8_t> arm9;
        uint32_t ram_base = 0;
        if (!rom.read_arm9_decompressed(arm9, ram_base)) return false;

        auto in_range = [&](uint32_t addr, size_t len) -> bool {
            return addr >= ram_base &&
                   static_cast<size_t>(addr - ram_base) + len <= arm9.size();
        };
        auto u32_at = [&](uint32_t addr) -> uint32_t {
            return read_u32(arm9.data() + (addr - ram_base));
        };
        auto u16_at = [&](uint32_t addr) -> uint16_t {
            return read_u16(arm9.data() + (addr - ram_base));
        };

        // Read tree auto-tiler tables referenced by FUN_020a41e4 (0x020a4248..0x020a4254)
        constexpr uint32_t kTreeLitBase = 0x020a4248u;
        constexpr size_t kTreeRangeCount = 0xe6u;
        if (!in_range(kTreeLitBase, 16)) return false;
        const uint32_t p_keys = u32_at(kTreeLitBase + 0);
        const uint32_t p_lens = u32_at(kTreeLitBase + 4);
        const uint32_t p_ptrs = u32_at(kTreeLitBase + 8);
        if (!in_range(p_keys, kTreeRangeCount * 4) ||
            !in_range(p_lens, kTreeRangeCount * 2) ||
            !in_range(p_ptrs, kTreeRangeCount * 4)) {
            return false;
        }

        tree_ranges.resize(kTreeRangeCount);
        for (size_t i = 0; i < kTreeRangeCount; ++i) {
            const uint32_t start_key = u32_at(p_keys + static_cast<uint32_t>(i * 4));
            const uint16_t len = u16_at(p_lens + static_cast<uint32_t>(i * 2));
            const uint32_t ptr = u32_at(p_ptrs + static_cast<uint32_t>(i * 4));
            if (!in_range(ptr, len)) return false;
            tree_ranges[i].start_key = start_key;
            tree_ranges[i].values.assign(arm9.begin() + (ptr - ram_base),
                                         arm9.begin() + (ptr - ram_base) + len);
        }

        // Read wall composition tables referenced by FUN_02034b44 (0x02034d78..0x02034d80)
        constexpr uint32_t kWallLitBase = 0x02034d78u;
        if (!in_range(kWallLitBase, 12)) return false;
        const uint32_t p_odd = u32_at(kWallLitBase + 0);
        const uint32_t p_even = u32_at(kWallLitBase + 4);
        const uint32_t p_col = u32_at(kWallLitBase + 8);
        if (!in_range(p_odd, 16 * 6) || !in_range(p_even, 16 * 6) || !in_range(p_col, 4 * 2)) {
            return false;
        }

        for (size_t s = 0; s < 16; ++s) {
            for (size_t k = 0; k < 6; ++k) {
                wall_odd[s][k] = arm9[(p_odd - ram_base) + s * 6 + k];
                wall_even[s][k] = arm9[(p_even - ram_base) + s * 6 + k];
            }
        }
        for (size_t c = 0; c < 4; ++c) {
            wall_color[c] = u16_at(p_col + static_cast<uint32_t>(c * 2));
        }

        valid = true;
        return true;
    }

    // Matches FUN_020a41e4 binary search over 230 ranges. Returns 0xFFFF if unmapped (0xFF).
    uint16_t lookup_tree_metatile(uint32_t hash_val) const {
        if (!valid || tree_ranges.empty()) return 0xFFFFu;
        auto it = std::upper_bound(
            tree_ranges.begin(), tree_ranges.end(), hash_val,
            [](uint32_t val, const Arm9TreeRange& r) { return val < r.start_key; });
        if (it == tree_ranges.begin()) return 0xFFFFu;
        --it;
        const uint32_t off = hash_val - it->start_key;
        if (off >= it->values.size()) return 0xFFFFu;
        const uint8_t v = it->values[off];
        return (v == 0xFFu) ? 0xFFFFu : static_cast<uint16_t>(v);
    }
};

Arm9TileTables& get_arm9_tile_tables(const NdsRom& rom) {
    static Arm9TileTables tables;
    tables.init_from_rom(rom);
    return tables;
}

// Matches FUN_020a3fc0: builds the 18-bit (9 x 2-bit) neighborhood hash for tree auto-tiling.
// On the DS (FUN_020a30c8), trees are stamped into Layer 0 terrain as value 1 only where terrain == 0 (grass).
// FUN_020a3fc0 sets arr[idx9] = 0 ONLY when neighbor effective terrain == 0 (open grass without a tree);
// trees (1), rocky dirt (2), water (3), and cliffs (5) remain 1 (or 2 if flagged in Layer 1).
uint32_t compute_tree_hash(const LoadedMap& map, int x, int y) {
    const int w = map.width;
    const int h = map.height;
    const uint8_t b1 = map.flags_layer[static_cast<size_t>(y) * w + x];
    uint8_t arr[9] = {1, 1, 1, 1, 1, 1, 1, 1, 1};
    int bit = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        const int ny = y + dy;
        for (int dx = -1; dx <= 1; ++dx) {
            const int idx9 = (dy + 1) * 3 + (dx + 1);
            const bool is_neighbor = (dx != 0 || dy != 0);
            if (ny >= 0 && ny < h) {
                if (is_neighbor && ((b1 & (1u << bit)) != 0)) {
                    arr[idx9] = 2;
                } else {
                    const int nx = x + dx;
                    if (nx >= 0 && nx < w) {
                        const size_t nci = static_cast<size_t>(ny) * w + nx;
                        if (map.terrain_layer[nci] == 0 && map.tree_layer[nci] == 0) {
                            arr[idx9] = 0;
                        }
                    }
                }
            }
            if (is_neighbor) bit++;
        }
    }
    uint32_t hv = 0;
    for (int k = 0; k < 9; ++k) {
        hv += static_cast<uint32_t>(arr[k]) << (k * 2);
    }
    return hv;
}

bool parse_tbp(const std::vector<uint8_t>& data, std::vector<Metatile3x2>& out, std::string* err) {
    if (data.size() < 2) {
        if (err) *err = "TBP data too small";
        return false;
    }
    const uint16_t count = read_u16(data.data());
    const size_t needed = 2 + static_cast<size_t>(count) * 6 * 2;
    if (data.size() < needed) {
        if (err) *err = "TBP data truncated";
        return false;
    }
    out.resize(count);
    for (uint16_t i = 0; i < count; ++i) {
        for (int k = 0; k < 6; ++k) {
            out[i][k] = read_u16(data.data() + 2 + (static_cast<size_t>(i) * 6 + k) * 2);
        }
    }
    return true;
}

std::string map_stem_from_path(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string fname = (slash == std::string::npos) ? path : path.substr(slash + 1);
    size_t dot = fname.find_last_of('.');
    return (dot == std::string::npos) ? fname : fname.substr(0, dot);
}

std::string base_tbp_for_tileset(const std::string& tileset_name) {
    // "KingTileset" -> "BP/KingTiles.tbp", "PirateTileset" -> "BP/PirateTiles.tbp", "MarsTileset" -> "BP/MarsTiles.tbp"
    const std::string suffix = "Tileset";
    if (tileset_name.size() > suffix.size() &&
        tileset_name.compare(tileset_name.size() - suffix.size(), suffix.size(), suffix) == 0) {
        return "BP/" + tileset_name.substr(0, tileset_name.size() - suffix.size()) + "Tiles.tbp";
    }
    return "BP/" + tileset_name + ".tbp";
}

size_t find_tag(const std::vector<uint8_t>& buf, size_t start, const char* tag) {
    const size_t tag_len = std::strlen(tag);
    if (buf.size() < start + tag_len) return std::string::npos;
    for (size_t i = start; i + tag_len <= buf.size(); ++i) {
        if (std::memcmp(buf.data() + i, tag, tag_len) == 0) return i;
    }
    return std::string::npos;
}

void parse_map_sections(const std::vector<uint8_t>& dec, size_t after_rret, LoadedMap& out) {
    out.placed_units.clear();
    out.placed_items.clear();
    out.placed_walls.clear();
    out.triggers.clear();
    out.markers.clear();
    out.mines.clear();

    const size_t evnt_pos = find_tag(dec, after_rret, "EVNT");
    const size_t trig_pos = find_tag(dec, after_rret, "!TRIG");
    const size_t mark_pos = find_tag(dec, after_rret, "!MARK");
    const size_t mine_pos = find_tag(dec, after_rret, "!MINE");
    const size_t end_pos = find_tag(dec, after_rret, "!PAM");

    // 1. Parse EVNT (matches FUN_020a3bb0 -> FUN_020a4b70)
    if (evnt_pos != std::string::npos && trig_pos != std::string::npos && trig_pos > evnt_pos + 4) {
        size_t p = evnt_pos + 4;
        while (p < trig_pos && dec[p] != '!') {
            if (p + 3 > trig_pos) break;
            p++; // tag byte ('L')
            const uint8_t group_id = dec[p++];
            const uint8_t n_pos = dec[p++];
            p += static_cast<size_t>(n_pos) * 2;
            if (p >= trig_pos) break;

            const uint8_t has_rect = dec[p++];
            if (has_rect != 0) p += 4;
            if (p >= trig_pos) break;

            const uint8_t n_units = dec[p++];
            for (uint8_t i = 0; i < n_units && p + 9 <= trig_pos; ++i) {
                MapPlacedUnit u;
                u.group_id = group_id;
                u.x = dec[p + 0];
                u.y = dec[p + 1];
                u.player_slot = dec[p + 2];
                u.role_cat = dec[p + 3];
                u.unit_index = dec[p + 4];
                u.param5 = dec[p + 5];
                u.param6 = dec[p + 6];
                u.param7 = dec[p + 7];
                u.param8 = dec[p + 8];
                p += 9;
                out.placed_units.push_back(u);
            }
            if (p >= trig_pos) break;

            const uint8_t n_items = dec[p++];
            for (uint8_t i = 0; i < n_items && p + 8 <= trig_pos; ++i) {
                MapPlacedItem it;
                it.group_id = group_id;
                it.x = dec[p + 0];
                it.y = dec[p + 1];
                it.player_slot = dec[p + 2];
                it.collectible_id = dec[p + 4];
                p += 8;
                out.placed_items.push_back(it);
            }
            if (p >= trig_pos) break;

            const uint8_t n_walls = dec[p++];
            for (uint8_t i = 0; i < n_walls && p + 3 <= trig_pos; ++i) {
                MapPlacedWall w;
                w.group_id = group_id;
                w.x = dec[p + 0];
                w.y = dec[p + 1];
                w.player_slot = dec[p + 2];
                p += 3;
                out.placed_walls.push_back(w);
            }
        }
    }

    // 2. Parse !TRIG (matches FUN_020a3c5c -> FUN_020a5474)
    if (trig_pos != std::string::npos && mark_pos != std::string::npos && mark_pos > trig_pos + 5) {
        size_t p = trig_pos + 5;
        while (p < mark_pos && dec[p] != '!') {
            if (p + 3 > mark_pos) break;
            p++; // tag byte ('L')
            const uint8_t trig_id = dec[p++];
            const uint8_t has_data = dec[p++];
            if (has_data != 0 && p + 10 <= mark_pos) {
                MapTriggerZone tz;
                tz.trigger_id = trig_id;
                tz.x0 = dec[p + 0];
                tz.y0 = dec[p + 1];
                tz.x1 = dec[p + 2];
                tz.y1 = dec[p + 3];
                tz.team = dec[p + 4];
                tz.type = dec[p + 8];
                tz.flags = dec[p + 9];
                p += 10;
                out.triggers.push_back(tz);
            }
        }
    }

    // 3. Parse !MARK (matches FUN_020a3d6c -> FUN_020a475c)
    if (mark_pos != std::string::npos && mine_pos != std::string::npos && mine_pos > mark_pos + 5) {
        size_t p = mark_pos + 5;
        while (p + 3 <= mine_pos && dec[p] == 'L') {
            const uint8_t group_id = dec[p + 1];
            const uint8_t count = dec[p + 2];
            p += 3;
            for (uint8_t i = 0; i < count && p + 3 <= mine_pos; ++i) {
                MapPoint pt;
                pt.group_id = group_id;
                pt.x = dec[p + 0];
                pt.y = dec[p + 1];
                p += 3;
                out.markers.push_back(pt);
            }
        }
    }

    // 4. Parse !MINE (matches FUN_020a3b3c)
    if (mine_pos != std::string::npos && end_pos != std::string::npos && end_pos > mine_pos + 5) {
        size_t p = mine_pos + 5;
        uint8_t slot = 0;
        while (p + 2 <= end_pos && dec[p] == 'L') {
            const uint8_t count = dec[p + 1];
            p += 2;
            for (uint8_t i = 0; i < count && p + 2 <= end_pos; ++i) {
                MapPoint pt;
                pt.group_id = slot;
                pt.x = dec[p + 0];
                pt.y = dec[p + 1];
                p += 2;
                out.mines.push_back(pt);
            }
            slot++;
        }
    }
}

} // namespace

bool LoadedMap::get_metatile(uint16_t metatile_id, Metatile3x2& out) const {
    if (metatile_id < kDetailTileOffset) {
        if (metatile_id < base_metatiles.size()) {
            out = base_metatiles[metatile_id];
            return true;
        }
        return false;
    }
    const size_t detail_idx = static_cast<size_t>(metatile_id - kDetailTileOffset);
    if (detail_idx < detail_metatiles.size()) {
        out = detail_metatiles[detail_idx];
        return true;
    }
    return false;
}

bool load_map_from_rom(const NdsRom& rom, const std::string& map_nitro_path, LoadedMap& out, std::string* err) {
    std::vector<uint8_t> raw, dec;
    if (!rom.read_file(map_nitro_path, raw, err)) return false;
    if (!decompress_pmoc_if_needed(raw, dec, err)) return false;

    if (dec.size() < 43 || std::memcmp(dec.data(), "MAPTERR", 7) != 0) {
        if (err) *err = "Invalid MAPTERR header in " + map_nitro_path;
        return false;
    }

    out = LoadedMap{};
    out.nitro_path = map_nitro_path;
    out.stem = map_stem_from_path(map_nitro_path);
    out.width = dec[7];
    out.height = dec[8];
    out.header_b9 = dec[9];
    out.header_b10 = dec[10];

    char tbuf[33]{};
    std::memcpy(tbuf, dec.data() + 11, 32);
    out.tileset_name = tbuf;

    const size_t grid = static_cast<size_t>(out.width) * out.height;
    const size_t pos_after_layers = 43 + 3 * grid;
    if (pos_after_layers + 2 > dec.size()) {
        if (err) *err = "Truncated MAPTERR terrain layers";
        return false;
    }

    out.terrain_layer.assign(dec.begin() + 43, dec.begin() + 43 + grid);
    out.flags_layer.assign(dec.begin() + 43 + grid, dec.begin() + 43 + 2 * grid);
    out.continent_layer.assign(dec.begin() + 43 + 2 * grid, dec.begin() + 43 + 3 * grid);

    const uint16_t extra_len = read_u16(dec.data() + pos_after_layers);
    const size_t tile_pos = pos_after_layers + 2 + extra_len;
    const size_t rret_pos = tile_pos + 2 * grid;
    if (rret_pos + 4 > dec.size() || std::memcmp(dec.data() + rret_pos, "RRET", 4) != 0) {
        if (err) *err = "Missing RRET terminator after metatile grid in " + map_nitro_path;
        return false;
    }

    // Decode RLE tree/crystal presence layer from extra bytes (matches FUN_020a30c8):
    // alternating (skip_empty, count_trees) byte pairs; trees are placed ONLY on L0 terrain == 0 (grass).
    out.tree_layer.assign(grid, 0);
    out.tree_count = 0;
    {
        const uint8_t* extra = dec.data() + pos_after_layers + 2;
        size_t idx = 0;
        size_t ei = 0;
        while (ei < extra_len) {
            idx += extra[ei++];
            if (ei < extra_len) {
                const uint8_t cnt = extra[ei++];
                for (uint8_t k = 0; k < cnt && idx < grid; ++k) {
                    if (out.terrain_layer[idx] == 0) {
                        out.tree_layer[idx] = 1;
                        out.tree_count++;
                    }
                    idx++;
                }
            }
        }
    }

    out.metatile_ids.resize(grid);
    for (size_t i = 0; i < grid; ++i) {
        out.metatile_ids[i] = read_u16(dec.data() + tile_pos + i * 2);
    }

    // Compute exact auto-tiled tree metatiles & wall lookup tables from ROM ARM9
    out.tree_metatile_ids.assign(grid, 0xFFFFu);
    const Arm9TileTables& arm9_tables = get_arm9_tile_tables(rom);
    if (arm9_tables.valid) {
        out.has_wall_tables = true;
        out.wall_odd_table = arm9_tables.wall_odd;
        out.wall_even_table = arm9_tables.wall_even;
        out.wall_color_base = arm9_tables.wall_color;

        for (int y = 0; y < out.height; ++y) {
            for (int x = 0; x < out.width; ++x) {
                const size_t ci = static_cast<size_t>(y) * out.width + x;
                if (out.tree_layer[ci] != 0) {
                    const uint32_t hv = compute_tree_hash(out, x, y);
                    out.tree_metatile_ids[ci] = arm9_tables.lookup_tree_metatile(hv);
                }
            }
        }
    }

    parse_map_sections(dec, rret_pos + 4, out);

    // Load tileset NCGR + NCLR
    std::vector<uint8_t> ncgr_raw, ncgr_dec, nclr_raw;
    if (!rom.read_file(out.tileset_name + ".NCGR", ncgr_raw, err)) return false;
    if (!decompress_pmoc_if_needed(ncgr_raw, ncgr_dec, err)) return false;
    if (!parse_ncgr(ncgr_dec, out.tileset_gfx, err)) return false;

    if (!rom.read_file(out.tileset_name + ".NCLR", nclr_raw, err)) return false;
    if (!parse_nclr(nclr_raw, out.tileset_pal, err)) return false;

    // Load base metatile table (BP/<Theme>Tiles.tbp)
    std::vector<uint8_t> base_tbp_raw, base_tbp_dec;
    if (!rom.read_file(base_tbp_for_tileset(out.tileset_name), base_tbp_raw, err)) return false;
    if (!decompress_pmoc_if_needed(base_tbp_raw, base_tbp_dec, err)) return false;
    if (!parse_tbp(base_tbp_dec, out.base_metatiles, err)) return false;

    // Load optional per-map DetailTiles_<stem>.tbp (absent only on dev test1 map)
    const std::string detail_path = "BP/DetailTiles_" + out.stem + ".tbp";
    if (rom.exists(detail_path)) {
        std::vector<uint8_t> dt_raw, dt_dec;
        if (!rom.read_file(detail_path, dt_raw, err)) return false;
        if (!decompress_pmoc_if_needed(dt_raw, dt_dec, err)) return false;
        if (!parse_tbp(dt_dec, out.detail_metatiles, err)) return false;
    }

    return true;
}

std::vector<uint8_t> render_map_rgba(const LoadedMap& map, int& out_w, int& out_h,
                                     bool show_trees, bool show_walls) {
    out_w = static_cast<int>(map.width) * kTilePixelWidth;
    out_h = static_cast<int>(map.height) * kTilePixelHeight;
    std::vector<uint8_t> rgba(static_cast<size_t>(out_w) * out_h * 4, 0);

    const uint32_t max_8x8 = map.tileset_gfx.tile_count_8x8();
    const size_t grid = static_cast<size_t>(map.width) * map.height;

    // Build fast grid lookup for placed walls (0xFF = no wall, otherwise player_slot)
    std::vector<uint8_t> wall_grid;
    if (show_walls && map.has_wall_tables && !map.placed_walls.empty()) {
        wall_grid.assign(grid, 0xFFu);
        for (const auto& w : map.placed_walls) {
            if (w.x < map.width && w.y < map.height) {
                wall_grid[static_cast<size_t>(w.y) * map.width + w.x] = w.player_slot;
            }
        }
    }

    // Build fast grid lookup for pre-placed Bridges (role_cat == 17, matches FUN_0200d8a8):
    //   uidx 0/1 = Small (3x2 / 2x3), 2/3 = Medium (6x2 / 2x6), 4/5 = Large (9x2 / 2x9).
    //   Horizontal (h < w): top row = 0xD5 (213), bottom row = 0xDA (218).
    //   Vertical   (w <= h): left col = 0xD0 (208), right col = 0xD1 (209).
    //   Team color offset: +slot * 15 (0=Blue, 1=Red, 2=Green).
    std::vector<uint16_t> bridge_mt_grid;
    if (show_walls) {
        for (const auto& u : map.placed_units) {
            if (u.role_cat != 17) continue;
            if (bridge_mt_grid.empty()) bridge_mt_grid.assign(grid, 0xFFFFu);
            const bool is_horiz = ((u.unit_index & 1u) == 0u);
            int span = 3;
            if (u.unit_index == 2 || u.unit_index == 3) span = 6;
            else if (u.unit_index == 4 || u.unit_index == 5) span = 9;
            const int bw = is_horiz ? span : 2;
            const int bh = is_horiz ? 2 : span;
            const uint16_t color_off = static_cast<uint16_t>((u.player_slot <= 2u ? u.player_slot : 0u) * 15u);

            for (int dy = 0; dy < bh; ++dy) {
                const int by = static_cast<int>(u.y) + dy;
                if (by < 0 || by >= map.height) continue;
                for (int dx = 0; dx < bw; ++dx) {
                    const int bx = static_cast<int>(u.x) + dx;
                    if (bx < 0 || bx >= map.width) continue;
                    const uint16_t base_mt = is_horiz
                                                 ? (dy == 0 ? 0x00D5u : 0x00DAu)
                                                 : (dx == 0 ? 0x00D0u : 0x00D1u);
                    bridge_mt_grid[static_cast<size_t>(by) * map.width + bx] =
                        static_cast<uint16_t>(base_mt + color_off);
                }
            }
        }
    }

    for (int my = 0; my < map.height; ++my) {
        for (int mx = 0; mx < map.width; ++mx) {
            const size_t cell_idx = static_cast<size_t>(my) * map.width + mx;
            uint16_t mt_id = map.metatile_ids[cell_idx];
            if (show_trees && cell_idx < map.tree_metatile_ids.size() &&
                map.tree_layer[cell_idx] != 0 && map.tree_metatile_ids[cell_idx] != 0xFFFFu) {
                mt_id = map.tree_metatile_ids[cell_idx];
            }
            if (!bridge_mt_grid.empty() && bridge_mt_grid[cell_idx] != 0xFFFFu) {
                mt_id = bridge_mt_grid[cell_idx];
            }

            Metatile3x2 mt{};
            if (!map.get_metatile(mt_id, mt)) {
                continue;
            }

            // Overlay connected LEGO wall bricks onto the 3x2 cell (matches FUN_0205dfe0 + FUN_02034b44)
            if (!wall_grid.empty() && wall_grid[cell_idx] != 0xFFu) {
                const uint8_t slot = wall_grid[cell_idx];
                const uint8_t color_slot = (slot <= 2u) ? slot : 0u;
                // 4-bit neighbor bitmask from 0x02127f00: bit0=E(+1,0), bit1=N(0,-1), bit2=W(-1,0), bit3=S(0,+1)
                uint8_t shape = 0;
                if (mx + 1 < map.width  && wall_grid[cell_idx + 1] == slot)          shape |= 1u;
                if (my - 1 >= 0         && wall_grid[cell_idx - map.width] == slot)  shape |= 2u;
                if (mx - 1 >= 0         && wall_grid[cell_idx - 1] == slot)          shape |= 4u;
                if (my + 1 < map.height && wall_grid[cell_idx + map.width] == slot)  shape |= 8u;

                const auto& wt = ((mx & 1) == 0) ? map.wall_even_table[shape] : map.wall_odd_table[shape];
                for (size_t k = 0; k < 6; ++k) {
                    const uint8_t b = wt[k];
                    if (b != 0xFFu) {
                        mt[k] = static_cast<uint16_t>(b + map.wall_color_base[(b & 1u) * color_slot]);
                    }
                }
            }

            for (int sy = 0; sy < 2; ++sy) {
                for (int sx = 0; sx < 3; ++sx) {
                    const uint16_t entry = mt[static_cast<size_t>(sy * 3 + sx)];
                    const uint32_t tid = entry & 0x03FFu;
                    const bool hflip = ((entry >> 10) & 1u) != 0;
                    const bool vflip = ((entry >> 11) & 1u) != 0;
                    if (tid >= max_8x8) continue;

                    const size_t base = static_cast<size_t>(tid) * 64;
                    for (int py = 0; py < 8; ++py) {
                        const int spy = vflip ? (7 - py) : py;
                        for (int px = 0; px < 8; ++px) {
                            const int spx = hflip ? (7 - px) : px;
                            const uint8_t idx = map.tileset_gfx.pixels[base + spy * 8 + spx];
                            const RGBA8 c = (idx < map.tileset_pal.colors.size())
                                                ? map.tileset_pal.colors[idx]
                                                : RGBA8{255, 0, 255, 255};
                            const int dst_x = mx * kTilePixelWidth + sx * 8 + px;
                            const int dst_y = my * kTilePixelHeight + sy * 8 + py;
                            const size_t o = (static_cast<size_t>(dst_y) * out_w + dst_x) * 4;
                            rgba[o + 0] = c.r;
                            rgba[o + 1] = c.g;
                            rgba[o + 2] = c.b;
                            rgba[o + 3] = c.a;
                        }
                    }
                }
            }
        }
    }
    return rgba;
}

} // namespace lb
