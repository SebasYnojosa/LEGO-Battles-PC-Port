#pragma once

#include "core/nds_rom.hpp"
#include "data/game_data.hpp"
#include "gfx/nitro_gfx.hpp"

#include <SDL_opengl.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace lb {

struct SpriteTexture {
    GLuint gl_id = 0;
    int width = 0;
    int height = 0;
};

struct SpriteDrawSpec {
    GLuint tex_id = 0;
    int tex_w = 0;
    int tex_h = 0;
    // Source pixel rectangle inside the texture
    int src_x = 0;
    int src_y = 0;
    int src_w = 0;
    int src_h = 0;
    // Pixel offset from bottom-center anchor
    float anchor_x = 0.5f;
    float anchor_y = 0.85f;
};

class SpriteBank {
public:
    ~SpriteBank();

    bool init(const NdsRom& rom, std::string* err = nullptr);
    void clear_textures();

    // Map player slot (0..3) to KingFaction.NCLR sub-palette row (0=Red, 2=Blue, 4=Green, 6=Gold, 8=Purple, 10=White)
    static int subpalette_for_slot(uint8_t player_slot);

    // Fetch (or lazily load & upload) a 4bpp NCBR sprite sheet tinted with `subpalette` (0..15).
    const SpriteTexture* get_ncbr_texture(const NdsRom& rom, const std::string& nitro_path, int subpalette);

    // Resolve the exact texture + source rectangle for a 2D EntityBlueprint at a given animation time & direction (0..4).
    // Returns false for 3D models or blueprints without a 2D sprite asset.
    bool resolve_entity_sprite(const NdsRom& rom, const EntityBlueprint& bp,
                               int subpalette, int dir, float anim_time_sec, bool animate,
                               SpriteDrawSpec& out);

    // Resolve the exact 16x16 sprite (from CastleItems/PiratesItems/MarsItems.NCBR) for an EVNT mission collectible slot (0..8).
    bool resolve_collectible_slot_sprite(const NdsRom& rom, const std::string& tileset_name,
                                         uint8_t item_slot, float anim_time_sec, bool animate,
                                         SpriteDrawSpec& out);

    // Human-readable name for an EVNT mission collectible slot (0..8)
    static const char* collectible_slot_name(uint8_t item_slot);

    // All .NCBR files found in Sprites/ (for the Sprite Viewer window)
    const std::vector<std::string>& all_sprite_ncbrs() const { return sprite_ncbrs_; }

private:
    NitroPalette faction_pal_;
    std::unordered_map<std::string, SpriteTexture> cache_;
    std::vector<std::string> sprite_ncbrs_;
};

} // namespace lb
