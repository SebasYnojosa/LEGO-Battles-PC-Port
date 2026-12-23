#include "map/map_loader.hpp"
#include "core/pmoc.hpp"

#include <cstring>

namespace lb {

namespace {

uint16_t read_u16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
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

void parse_markers_and_mines(const std::vector<uint8_t>& dec, size_t after_rret, LoadedMap& out) {
    out.markers.clear();
    out.mines.clear();

    // Parse !MARK: repeated blocks of ['L', group_id, count, (x, y, z)...] until !MINE
    const size_t mark_pos = find_tag(dec, after_rret, "!MARK");
    const size_t mine_pos = find_tag(dec, after_rret, "!MINE");
    const size_t end_pos = find_tag(dec, after_rret, "!PAM");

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

    // Parse !MINE: 4 lists of ['L', count, (x, y)...] until !PAM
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

    out.metatile_ids.resize(grid);
    for (size_t i = 0; i < grid; ++i) {
        out.metatile_ids[i] = read_u16(dec.data() + tile_pos + i * 2);
    }

    parse_markers_and_mines(dec, rret_pos + 4, out);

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

std::vector<uint8_t> render_map_rgba(const LoadedMap& map, int& out_w, int& out_h) {
    out_w = static_cast<int>(map.width) * kTilePixelWidth;
    out_h = static_cast<int>(map.height) * kTilePixelHeight;
    std::vector<uint8_t> rgba(static_cast<size_t>(out_w) * out_h * 4, 0);

    const uint32_t max_8x8 = map.tileset_gfx.tile_count_8x8();

    for (int my = 0; my < map.height; ++my) {
        for (int mx = 0; mx < map.width; ++mx) {
            const uint16_t mt_id = map.metatile_ids[static_cast<size_t>(my) * map.width + mx];
            Metatile3x2 mt{};
            if (!map.get_metatile(mt_id, mt)) {
                continue;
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
