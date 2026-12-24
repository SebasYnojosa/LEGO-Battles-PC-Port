#pragma once

#include "core/nds_rom.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace lb {

enum class EntityKind : uint8_t {
    Unit = 0,
    Building = 1,
    Projectile = 2,
    Collectible = 3,
};

struct EntityBlueprint {
    uint16_t id = 0;
    uint8_t raw_type = 0;     // 0 = Unit/Building, 1 = Projectile, 2 = Collectible
    EntityKind kind = EntityKind::Unit;
    uint8_t render_mode = 0;  // 1 = 2D sprite, 2 = 3D NSBMD model
    uint8_t role_cat = 255;   // Offset 0x5C (0=Hero, 1=Builder, 2=Melee, ..., 7=Base, ..., 17=Bridge)

    std::string internal_name;
    std::string display_name;
    std::string asset_path;

    uint32_t speed_fx = 0;    // 0xFFFFFFFF for stationary buildings
    // Exact DS movement & OccupationGrid plane flags from BP/Entities.ebp (0x16..0x1D)
    bool can_walk_land = true;    // 0x16
    bool can_cross_water = false; // 0x18
    bool can_cross_cliffs = false;// 0x19
    bool occupies_ground = true;  // 0x1A (1=Ground/Water plane, 0=Flying Air unit)
    bool is_air = false;          // 0x1B (1=Flying Air plane + +0xBF Z-depth in FUN_0203b3ac)
    uint8_t footprint_code = 1;   // 0x1D (FUN_02001170: 1=1x1, 2=2x2, 3=3x3, 4..9=Bridges, 10..11=Gates)
    uint8_t footprint_w = 1;
    uint8_t footprint_h = 1;

    uint16_t cost = 0;
    uint16_t build_time = 0;
    uint16_t max_hp = 0;
    uint16_t projectile_id = 0xFFFF;
    uint16_t melee_damage = 0;
    uint8_t attack_range = 0;
    uint8_t collectible_sprite_idx = 0; // Offset 0x6A for raw_type == 2 (0..9 into *Items.NCBR)
};

struct FactionBlueprint {
    uint8_t id = 0;
    std::string name;
    std::vector<uint16_t> roster_bp_ids;
};

struct GameData {
    std::vector<std::string> loc_strings;
    std::vector<EntityBlueprint> entities;
    std::vector<size_t> collectible_indices; // Indices into `entities` for raw_type == 2
    std::vector<FactionBlueprint> factions;

    const std::string& loc(uint16_t id) const;
    const EntityBlueprint* find_entity(uint16_t bp_id) const;
    const EntityBlueprint* find_collectible(uint8_t coll_idx) const;
    // Resolve a representative blueprint for a map theme + player slot + role category + sub-index
    const EntityBlueprint* find_by_theme_and_role(const std::string& tileset_name, uint8_t player_slot, uint8_t role_cat, uint8_t unit_idx) const;

    static const char* role_category_name(uint8_t role_cat);
};

bool load_game_data_from_rom(const NdsRom& rom, GameData& out, std::string* err = nullptr);

} // namespace lb
