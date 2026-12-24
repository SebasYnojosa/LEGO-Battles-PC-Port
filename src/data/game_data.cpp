#include "data/game_data.hpp"
#include "core/pmoc.hpp"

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

std::string read_cstr(const uint8_t* pool, size_t pool_len, size_t off) {
    if (off >= pool_len) return {};
    size_t end = off;
    while (end < pool_len && pool[end] != 0) ++end;
    return std::string(reinterpret_cast<const char*>(pool + off), end - off);
}

bool parse_lng(const std::vector<uint8_t>& data, std::vector<std::string>& out, std::string* err) {
    if (data.size() < 16 || std::memcmp(data.data(), "LANG", 4) != 0) {
        if (err) *err = "Invalid LANG header";
        return false;
    }
    const uint32_t first_off = read_u32(data.data() + 0x0C);
    if (first_off < 0x0C || first_off > data.size()) {
        if (err) *err = "Invalid LANG offset table";
        return false;
    }
    const size_t count = (first_off - 0x0C) / 4;
    out.resize(count);
    for (size_t i = 0; i < count; ++i) {
        const uint32_t off = read_u32(data.data() + 0x0C + i * 4);
        out[i] = read_cstr(data.data(), data.size(), off);
    }
    return true;
}

bool parse_entities_ebp(const std::vector<uint8_t>& dec, const GameData& gd,
                        std::vector<EntityBlueprint>& out, std::vector<size_t>& coll_indices,
                        std::string* err) {
    if (dec.size() < 4 || std::memcmp(dec.data(), "BPNZ", 4) != 0) {
        if (err) *err = "Invalid BPNZ header in Entities.ebp";
        return false;
    }

    // ARM9 loads 551 fixed records (type 0 = 0x7C, type 1 = 0x74, type 2 = 0x70) followed by string pool.
    constexpr size_t kEntityCount = 551;
    struct RecSpan {
        uint8_t type;
        size_t off;
        size_t sz;
    };
    std::vector<RecSpan> spans;
    spans.reserve(kEntityCount);

    size_t pos = 4;
    for (size_t i = 0; i < kEntityCount; ++i) {
        if (pos + 9 > dec.size()) {
            if (err) *err = "Truncated Entities.ebp record table";
            return false;
        }
        const uint8_t rtype = dec[pos + 8];
        size_t sz = 0;
        if (rtype == 0) sz = 0x7C;
        else if (rtype == 1) sz = 0x74;
        else if (rtype == 2) sz = 0x70;
        else {
            if (err) *err = "Unknown entity blueprint record type";
            return false;
        }
        if (pos + sz > dec.size()) {
            if (err) *err = "Truncated entity blueprint record";
            return false;
        }
        spans.push_back({rtype, pos, sz});
        pos += sz;
    }

    const uint8_t* str_pool = dec.data() + pos;
    const size_t str_pool_len = dec.size() - pos;

    out.clear();
    out.reserve(kEntityCount);
    coll_indices.clear();

    for (size_t i = 0; i < spans.size(); ++i) {
        const uint8_t* rec = dec.data() + spans[i].off;
        EntityBlueprint bp;
        bp.raw_type = spans[i].type;
        bp.internal_name = read_cstr(str_pool, str_pool_len, read_u32(rec + 0x00));
        bp.id = read_u16(rec + 0x04);
        const uint16_t loc_id = read_u16(rec + 0x06);
        bp.display_name = gd.loc(loc_id);
        bp.render_mode = rec[0x09];
        bp.speed_fx = read_u32(rec + 0x0C);
        bp.can_walk_land = (rec[0x16] != 0);
        bp.can_cross_water = (rec[0x18] != 0);
        bp.can_cross_cliffs = (rec[0x19] != 0);
        bp.occupies_ground = (rec[0x1A] != 0);
        bp.is_air = (rec[0x1B] != 0);
        bp.footprint_code = rec[0x1D];
        // Exact DS FUN_02001170 footprint size table (1=1x1, 2=2x2, 3=3x3, 4..9=Bridges, 10..11=Gates)
        switch (bp.footprint_code) {
            case 2:  bp.footprint_w = 2; bp.footprint_h = 2; break;
            case 3:  bp.footprint_w = 3; bp.footprint_h = 3; break;
            case 4:  bp.footprint_w = 2; bp.footprint_h = 3; break;
            case 5:  bp.footprint_w = 2; bp.footprint_h = 6; break;
            case 6:  bp.footprint_w = 2; bp.footprint_h = 9; break;
            case 7:  bp.footprint_w = 3; bp.footprint_h = 2; break;
            case 8:  bp.footprint_w = 6; bp.footprint_h = 2; break;
            case 9:  bp.footprint_w = 9; bp.footprint_h = 2; break;
            case 10: bp.footprint_w = 1; bp.footprint_h = 4; break;
            case 11: bp.footprint_w = 4; bp.footprint_h = 1; break;
            default: bp.footprint_w = 1; bp.footprint_h = 1; break;
        }
        bp.asset_path = read_cstr(str_pool, str_pool_len, read_u32(rec + 0x24));

        if (bp.raw_type == 0) {
            bp.kind = (bp.speed_fx == 0xFFFFFFFFu) ? EntityKind::Building : EntityKind::Unit;
            bp.role_cat = rec[0x5C];
            bp.cost = read_u16(rec + 0x5E);
            bp.build_time = read_u16(rec + 0x60);
            bp.max_hp = read_u16(rec + 0x62);
            bp.projectile_id = read_u16(rec + 0x66);
            bp.melee_damage = read_u16(rec + 0x68);
            bp.attack_range = rec[0x6F];
        } else if (bp.raw_type == 1) {
            bp.kind = EntityKind::Projectile;
        } else {
            bp.kind = EntityKind::Collectible;
            bp.role_cat = rec[0x5C];
            bp.collectible_sprite_idx = rec[0x6A];
            coll_indices.push_back(out.size());
        }
        out.push_back(std::move(bp));
    }

    return true;
}

bool parse_factions_fbp(const std::vector<uint8_t>& dec, std::vector<FactionBlueprint>& out, std::string* err) {
    if (dec.size() < 4 || std::memcmp(dec.data(), "FANZ", 4) != 0) {
        if (err) *err = "Invalid FANZ header in Factions.fbp";
        return false;
    }

    constexpr size_t kFactionCount = 130;
    constexpr size_t kFactionSize = 64;
    const size_t pool_off = 4 + kFactionCount * kFactionSize;
    if (pool_off > dec.size()) {
        if (err) *err = "Truncated Factions.fbp";
        return false;
    }

    const uint8_t* pool = dec.data() + pool_off;
    const size_t pool_len = dec.size() - pool_off;

    out.clear();
    out.reserve(kFactionCount);
    for (size_t i = 0; i < kFactionCount; ++i) {
        const uint8_t* rec = dec.data() + 4 + i * kFactionSize;
        FactionBlueprint fb;
        fb.name = read_cstr(pool, pool_len, read_u32(rec + 0x00));
        fb.id = rec[0x04];
        for (size_t s = 0; s < 26; ++s) {
            const uint16_t bp_id = read_u16(rec + 0x0C + s * 2);
            if (bp_id != 0xFFFF) {
                fb.roster_bp_ids.push_back(bp_id);
            }
        }
        out.push_back(std::move(fb));
    }
    return true;
}

} // namespace

const std::string& GameData::loc(uint16_t id) const {
    static const std::string kEmpty;
    return (id < loc_strings.size()) ? loc_strings[id] : kEmpty;
}

const EntityBlueprint* GameData::find_entity(uint16_t bp_id) const {
    if (bp_id < entities.size() && entities[bp_id].id == bp_id) {
        return &entities[bp_id];
    }
    for (const auto& e : entities) {
        if (e.id == bp_id) return &e;
    }
    return nullptr;
}

const EntityBlueprint* GameData::find_collectible(uint8_t coll_idx) const {
    if (coll_idx < collectible_indices.size()) {
        return &entities[collectible_indices[coll_idx]];
    }
    return nullptr;
}

const EntityBlueprint* GameData::find_by_theme_and_role(const std::string& tileset_name, uint8_t player_slot, uint8_t role_cat, uint8_t unit_idx) const {
    // Player slot 2 on maps is the theme's Neutral/Prop faction from BP/Factions.fbp:
    //   #114 CastleNeutral (Cairn, Stonehenge, RuinedCastle, RuinedTower, Church, Wolf)
    //   #117 PirateNeutral (ShipwreckBeach, ShipwreckWater, Hermitage, Shark, Monkey, ...)
    //   #120 MarsNeutral   (CrashedMothership, Meteorite, AncientMarsStructure, Robot, ...)
    if (player_slot == 2) {
        uint8_t neutral_fid = 114; // CastleNeutral
        if (tileset_name.rfind("Pirate", 0) == 0) neutral_fid = 117;
        else if (tileset_name.rfind("Mars", 0) == 0) neutral_fid = 120;

        if (neutral_fid < factions.size()) {
            const EntityBlueprint* nfallback = nullptr;
            uint8_t nmatch = 0;
            for (uint16_t bid : factions[neutral_fid].roster_bp_ids) {
                const EntityBlueprint* bp = find_entity(bid);
                if (!bp || bp->raw_type != 0 || bp->role_cat != role_cat) continue;
                if (!nfallback) nfallback = bp;
                if (nmatch == unit_idx) return bp;
                nmatch++;
                nfallback = bp;
            }
            if (nfallback) return nfallback;
        }
    }

    // Theme factions: Slot 0 = Good (King/Pirate/Earth), Slot 1+ = Rival (Wizard/Imperial/Alien)
    const char* prefix = (player_slot == 1) ? "W_" : "K_";
    if (tileset_name.rfind("Pirate", 0) == 0) {
        prefix = (player_slot == 1) ? "I_" : "P_";
    } else if (tileset_name.rfind("Mars", 0) == 0) {
        prefix = (player_slot == 1) ? "A_" : "E_";
    }

    const EntityBlueprint* fallback = nullptr;
    uint8_t match_count = 0;
    for (const auto& e : entities) {
        if (e.raw_type != 0 || e.role_cat != role_cat) continue;
        if (!fallback) fallback = &e;
        if (e.internal_name.rfind(prefix, 0) == 0) {
            if (match_count == unit_idx) return &e;
            match_count++;
            fallback = &e;
        }
    }
    return fallback;
}

const char* GameData::role_category_name(uint8_t role_cat) {
    switch (role_cat) {
        case 0:  return "Hero";
        case 1:  return "Builder";
        case 2:  return "Melee";
        case 3:  return "Ranged";
        case 4:  return "Mounted";
        case 5:  return "Transport";
        case 6:  return "Siege/Special";
        case 7:  return "Main Base";
        case 8:  return "Lumber Mill";
        case 9:  return "Mine";
        case 10: return "Farm";
        case 11: return "Barracks";
        case 12: return "Special Factory";
        case 13: return "Tower";
        case 14: return "Tower II";
        case 15: return "Tower III";
        case 16: return "Shipyard";
        case 17: return "Bridge";
        default: return "Entity";
    }
}

bool load_game_data_from_rom(const NdsRom& rom, GameData& out, std::string* err) {
    out = GameData{};

    std::vector<uint8_t> lng_raw;
    if (!rom.read_file("LOC/American_English.lng", lng_raw, err)) return false;
    if (!parse_lng(lng_raw, out.loc_strings, err)) return false;

    std::vector<uint8_t> ebp_raw, ebp_dec;
    if (!rom.read_file("BP/Entities.ebp", ebp_raw, err)) return false;
    if (!decompress_pmoc_if_needed(ebp_raw, ebp_dec, err)) return false;
    if (!parse_entities_ebp(ebp_dec, out, out.entities, out.collectible_indices, err)) return false;

    std::vector<uint8_t> fbp_raw, fbp_dec;
    if (!rom.read_file("BP/Factions.fbp", fbp_raw, err)) return false;
    if (!decompress_pmoc_if_needed(fbp_raw, fbp_dec, err)) return false;
    if (!parse_factions_fbp(fbp_dec, out.factions, err)) return false;

    return true;
}

} // namespace lb
