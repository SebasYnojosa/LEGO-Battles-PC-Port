#include "gfx/sprite_bank.hpp"
#include "core/pmoc.hpp"

#include <algorithm>
#include <cmath>

namespace lb {

SpriteBank::~SpriteBank() {
    clear_textures();
}

void SpriteBank::clear_textures() {
    for (auto& kv : cache_) {
        if (kv.second.gl_id != 0) {
            glDeleteTextures(1, &kv.second.gl_id);
        }
    }
    cache_.clear();
}

bool SpriteBank::init(const NdsRom& rom, std::string* err) {
    std::vector<uint8_t> pal_raw;
    if (!rom.read_file("Sprites/KingFaction.NCLR", pal_raw, err)) {
        return false;
    }
    if (!parse_nclr(pal_raw, faction_pal_, err)) {
        return false;
    }

    sprite_ncbrs_.clear();
    for (const auto& p : rom.list_prefix("Sprites/")) {
        if (p.size() >= 5) {
            std::string tail = p.substr(p.size() - 5);
            for (char& c : tail) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (tail == ".ncbr") {
                sprite_ncbrs_.push_back(p);
            }
        }
    }
    return true;
}

int SpriteBank::subpalette_for_slot(uint8_t player_slot) {
    switch (player_slot) {
        case 0: return 2;  // Blue (Player 1)
        case 1: return 0;  // Red (Enemy / Player 2)
        case 2: return 6;  // Gold / Yellow (Neutral / Slot 2)
        case 3: return 4;  // Green (Player 4)
        default: return 10; // White
    }
}

const SpriteTexture* SpriteBank::get_ncbr_texture(const NdsRom& rom, const std::string& nitro_path, int subpalette) {
    subpalette = std::clamp(subpalette, 0, 15);
    const std::string key = nitro_path + "#" + std::to_string(subpalette);
    auto it = cache_.find(key);
    if (it != cache_.end()) {
        return (it->second.gl_id != 0) ? &it->second : nullptr;
    }

    SpriteTexture tex{};
    std::vector<uint8_t> raw, dec;
    NitroTilesetGfx gfx;
    if (!rom.read_file(nitro_path, raw) ||
        !decompress_pmoc_if_needed(raw, dec) ||
        !parse_ncgr(dec, gfx)) {
        cache_[key] = tex; // Negative cache so we don't retry missing files every frame
        return nullptr;
    }

    const int w = static_cast<int>(gfx.tiles_x) * 8;
    const int h = static_cast<int>(gfx.tiles_y) * 8;
    if (w <= 0 || h <= 0) {
        cache_[key] = tex;
        return nullptr;
    }

    std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4, 0);
    const size_t pal_base = static_cast<size_t>(subpalette) * 16;

    if (gfx.format == 3 && gfx.tiled == 1) {
        // 4bpp linear bitmap (standard for all Sprites/*.NCBR in LEGO Battles)
        const size_t row_bytes = static_cast<size_t>(w) / 2;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const size_t bi = static_cast<size_t>(y) * row_bytes + (static_cast<size_t>(x) >> 1);
                if (bi >= gfx.pixels.size()) continue;
                const uint8_t b = gfx.pixels[bi];
                const uint8_t idx = (x & 1) ? (b >> 4) : (b & 0x0Fu);
                if (idx == 0) continue; // Palette index 0 is transparent
                const size_t p_idx = pal_base + idx;
                if (p_idx < faction_pal_.colors.size()) {
                    const RGBA8 c = faction_pal_.colors[p_idx];
                    const size_t o = (static_cast<size_t>(y) * w + x) * 4;
                    rgba[o + 0] = c.r;
                    rgba[o + 1] = c.g;
                    rgba[o + 2] = c.b;
                    rgba[o + 3] = 255;
                }
            }
        }
    } else {
        // Fallback: 8x8 tiled 4bpp or 8bpp
        const uint32_t total = gfx.tile_count_8x8();
        const uint32_t max_t = std::min(total, static_cast<uint32_t>(gfx.tiles_x) * gfx.tiles_y);
        for (uint32_t t = 0; t < max_t; ++t) {
            const int gx = static_cast<int>(t % gfx.tiles_x) * 8;
            const int gy = static_cast<int>(t / gfx.tiles_x) * 8;
            for (int py = 0; py < 8; ++py) {
                for (int px = 0; px < 8; ++px) {
                    uint8_t idx = 0;
                    size_t p_idx = 0;
                    if (gfx.format == 3) {
                        const uint8_t b = gfx.pixels[t * 32 + py * 4 + (px >> 1)];
                        idx = (px & 1) ? (b >> 4) : (b & 0x0Fu);
                        p_idx = pal_base + idx;
                    } else {
                        idx = gfx.pixels[t * 64 + py * 8 + px];
                        p_idx = idx;
                    }
                    if (idx == 0 || p_idx >= faction_pal_.colors.size()) continue;
                    const RGBA8 c = faction_pal_.colors[p_idx];
                    const size_t o = (static_cast<size_t>(gy + py) * w + (gx + px)) * 4;
                    rgba[o + 0] = c.r;
                    rgba[o + 1] = c.g;
                    rgba[o + 2] = c.b;
                    rgba[o + 3] = 255;
                }
            }
        }
    }

    glGenTextures(1, &tex.gl_id);
    tex.width = w;
    tex.height = h;
    glBindTexture(GL_TEXTURE_2D, tex.gl_id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);

    auto [ins, _] = cache_.emplace(key, tex);
    return &ins->second;
}

bool SpriteBank::resolve_entity_sprite(const NdsRom& rom, const EntityBlueprint& bp,
                                       int subpalette, int dir, float anim_time_sec, bool animate,
                                       SpriteDrawSpec& out) {
    // Byte 0x09 (render_mode/subtype): 0=Hero, 1=Infantry/Mounted, 3=Tower, 4=Building all use "Sprites/*"
    // while 2=3D Unit uses "Models/*". Check the asset path prefix directly!
    if (bp.asset_path.rfind("Sprites/", 0) != 0) {
        return false;
    }

    dir = std::clamp(dir, 0, 4);
    const std::string& asset = bp.asset_path;

    // Case 1: Building or Mounted sheet (*_bld_mtd -> 256x256)
    if (asset.size() >= 7 && asset.compare(asset.size() - 7, 7, "bld_mtd") == 0) {
        // Neutral prop sheets (d_bld_mtd, l_bld_mtd, s_bld_mtd) use custom rects and Green foliage subpal 4
        const bool is_castle_neutral = (asset == "Sprites/d_bld_mtd");
        const bool is_pirate_neutral = (asset == "Sprites/l_bld_mtd");
        const bool is_mars_neutral = (asset == "Sprites/s_bld_mtd");
        const int use_subpal = (is_castle_neutral || is_pirate_neutral || is_mars_neutral) ? 4 : subpalette;

        const SpriteTexture* tex = get_ncbr_texture(rom, asset + ".NCBR", use_subpal);
        if (!tex) return false;
        out.tex_id = tex->gl_id;
        out.tex_w = tex->width;
        out.tex_h = tex->height;

        if (bp.role_cat == 4) {
            // Mounted unit (Knight, Skeleknight, Horseman, Cavalry, Gripley, Grav Runner):
            // Verified from BP/Animations.abp (role 5) + ARM9 AnimationInstance2D::vfunc_02 (0x0200d300):
            //   Idle (anim=0): col 1 (x=32)
            //   Move (anim=1): cols 0, 1, 2 at 15.0 FPS (1 frame every 2 ticks at 30 Hz!) — cols 3..7 are Attack!
            static constexpr int kMoveCycle[4] = {0, 1, 2, 1};
            const int frame = animate ? kMoveCycle[static_cast<int>(anim_time_sec * 15.0f) & 3] : 1;
            out.src_x = frame * 32;
            out.src_y = 96 + dir * 32;
            out.src_w = 32;
            out.src_h = 32;
            out.anchor_x = 0.5f;
            out.anchor_y = 0.80f;
            return true;
        }

        struct Rect { int x, y, w, h; };
        Rect r{0, 0, 56, 56};
        if (is_castle_neutral) {
            switch (bp.role_cat) {
                case 7:  r = {128, 48, 80, 72}; break; // RuinedCastle
                case 8:  r = {168,  0, 48, 40}; break; // RuinedTower
                case 10: r = {128,  0, 32, 32}; break; // Cairn (Stone Pile)
                case 11: r = { 64, 80, 48, 48}; break; // Stonehenge
                case 12: r = { 64,  0, 48, 72}; break; // Church
                default: return false;
            }
        } else if (is_pirate_neutral) {
            switch (bp.role_cat) {
                case 7:  r = {184,  0, 48, 48}; break; // Hermitage
                case 8:  r = { 48, 64, 48, 40}; break; // AbandonnedImperialOutpost
                case 10: r = {  0,  0, 96, 64}; break; // ShipwreckBeach
                case 11: r = { 96, 64, 56, 40}; break; // ForgottenIslanderTemple
                case 16: r = {184, 64, 48, 56}; break; // ShipwreckWater
                default: return false;
            }
        } else if (is_mars_neutral) {
            switch (bp.role_cat) {
                case 7:  r = {  0, 80, 64, 40}; break; // AncientMarsStructure (Pyramids)
                case 8:  r = { 64, 96, 64, 64}; break; // CrashedAlienTransport
                case 10: r = {  0,  0, 80, 80}; break; // CrashedMothership
                case 11: r = { 80, 56, 80, 40}; break; // Meteorite
                case 12: r = {160, 64, 56, 40}; break; // CrashedEarthSupplyPod
                default: return false;
            }
        } else {
            // Standard 10-building atlas layout shared across the 6 playable faction *_bld_mtd.NCBR sheets
            switch (bp.role_cat) {
                case 7:  r = {  0,  0, 56, 56}; break; // Main Base / Castle
                case 8:  r = {208, 56, 48, 40}; break; // Lumber Mill
                case 9:  r = {144,  0, 48, 40}; break; // Mine
                case 10: r = { 96,  0, 48, 40}; break; // Farm
                case 11: r = {200,  0, 56, 44}; break; // Barracks
                case 12: r = { 64, 56, 56, 40}; break; // Special Factory / Stables
                case 13: r = { 56,  0, 40, 56}; break; // Tower I
                case 14: r = {120, 40, 40, 56}; break; // Tower II
                case 15: r = {160, 40, 40, 56}; break; // Tower III
                case 16: r = {  0, 56, 56, 40}; break; // Shipyard
                default: return false;
            }
        }
        out.src_x = r.x;
        out.src_y = r.y;
        out.src_w = r.w;
        out.src_h = r.h;
        out.anchor_x = 0.5f;
        out.anchor_y = 0.78f;
        return true;
    }

    // Case 2: Hero (*_hrm / *_hrf -> <asset>_w<dir>.NCBR, 6 frames of 24x24 at exact DS 15.0 FPS!)
    const std::string hero_path = asset + "_w" + std::to_string(dir) + ".NCBR";
    if (rom.exists(hero_path)) {
        const SpriteTexture* tex = get_ncbr_texture(rom, hero_path, subpalette);
        if (!tex) return false;
        const int frame = animate ? (static_cast<int>(anim_time_sec * 15.0f) % 6) : 0;
        out.tex_id = tex->gl_id;
        out.tex_w = tex->width;
        out.tex_h = tex->height;
        out.src_x = frame * 24;
        out.src_y = 0;
        out.src_w = 24;
        out.src_h = 24;
        out.anchor_x = 0.5f;
        out.anchor_y = 0.85f;
        return true;
    }

    // Case 3: Infantry (*_eng / *_mel / *_rgd)
    // Verified from BP/Animations.abp (roles 2/3/4) + ARM9 AnimationInstance2D::vfunc_02 (0x0200d300):
    //   6-frame walk cycle at 15.0 FPS (every 2 ticks @ 30 Hz): frames 0..4 in <asset>_1.NCBR + frame 5 in <asset>_0.NCBR!
    const std::string walk_path = asset + "_1.NCBR";
    if (animate && rom.exists(walk_path)) {
        const int step = static_cast<int>(anim_time_sec * 15.0f) % 6;
        if (step < 5) {
            const SpriteTexture* tex = get_ncbr_texture(rom, walk_path, subpalette);
            if (!tex) return false;
            out.tex_id = tex->gl_id;
            out.tex_w = tex->width;
            out.tex_h = tex->height;
            out.src_x = step * 24;
            out.src_y = dir * 24;
            out.src_w = 24;
            out.src_h = 24;
            out.anchor_x = 0.5f;
            out.anchor_y = 0.85f;
            return true;
        }
        // Frame 5 falls through to <asset>_0.NCBR (idle mid-stride pose) matching BP/Animations.abp!
    }

    const std::string idle_path = asset + "_0.NCBR";
    if (rom.exists(idle_path)) {
        const SpriteTexture* tex = get_ncbr_texture(rom, idle_path, subpalette);
        if (!tex) return false;
        out.tex_id = tex->gl_id;
        out.tex_w = tex->width;
        out.tex_h = tex->height;
        out.src_x = dir * 24;
        out.src_y = 0;
        out.src_w = 24;
        out.src_h = 24;
        out.anchor_x = 0.5f;
        out.anchor_y = 0.85f;
        return true;
    }

    return false;
}

const char* SpriteBank::collectible_slot_name(uint8_t item_slot) {
    switch (item_slot) {
        case 0: return "Quest Item #1";
        case 1: return "Quest Item #2";
        case 2: return "Quest Item #3";
        case 3: return "Quest Item #4";
        case 4: return "Quest Item #5";
        case 5: return "Red Brick";
        case 6: return "Minikit (Treasure Chest)";
        case 7: return "Blue Stud";
        case 8: return "Gold Brick (Free Play)";
        default: return "Collectible";
    }
}

bool SpriteBank::resolve_collectible_slot_sprite(const NdsRom& rom, const std::string& tileset_name,
                                                 uint8_t item_slot, float anim_time_sec, bool animate,
                                                 SpriteDrawSpec& out) {
    const char* sheet = "Sprites/CastleItems.NCBR";
    if (tileset_name.rfind("Pirate", 0) == 0) {
        sheet = "Sprites/PiratesItems.NCBR";
    } else if (tileset_name.rfind("Mars", 0) == 0) {
        sheet = "Sprites/MarsItems.NCBR";
    }

    // Verified against *Items.NCBR, Sprites/KingFaction.NCLR (subpalette 13 = Collectibles palette!),
    // ARM9 FUN_020a45f0 -> FUN_020455b0, and item counts across all 122 maps:
    //   0..3 (63 items)    : Mission quest items   -> static cells 1, 5, 2, 3 (subpal 2)
    //   5    (18 items)    : Red Brick (1/act)     -> cells 11..14 (4-frame spinning Red LEGO Brick, subpal 13)
    //   6    (91 items)    : Minikit (1/mission)   -> cells 15..19 (5-frame bouncing Treasure Chest, subpal 2)
    //   7    (4,133 items) : Blue Stud (20+/map)   -> cells 20..31 (12-frame spinning Blue LEGO Stud, subpal 13)
    //   8    (302 items)   : Gold Brick (10/MP map)-> cells 7..10  (4-frame spinning Gold LEGO Brick, subpal 2)
    int subpal = 2;
    int cell = 0;
    switch (item_slot) {
        case 0: cell = 1; break; // Scroll / Cargo Pod
        case 1: cell = 5; break; // Map / Part B
        case 2: cell = 2; break; // Sceptre / Map / Part A
        case 3: cell = 3; break; // Bones / Sea Mine / Crystal
        case 4: cell = 0; break; // Static Chest
        case 5: { // Red Brick (18 total across all 18 campaign acts)
            subpal = 13; // Collectibles palette: glowing red/orange LEGO Brick!
            const int f = animate ? (static_cast<int>(anim_time_sec * 8.0f) & 3) : 0;
            cell = 11 + f;
            break;
        }
        case 6: { // Minikit (1 hidden bouncing Treasure Chest per campaign mission!)
            subpal = 2; // Warm brown LEGO wood & gold lock
            const int f = animate ? (static_cast<int>(anim_time_sec * 7.0f) % 5) : 0;
            cell = 15 + f;
            break;
        }
        case 7: { // Blue Stud (4,133 spinning shiny Blue LEGO Studs across maps!)
            subpal = 13; // Collectibles palette: indices 1..5 are bright metallic blue!
            const int f = animate ? (static_cast<int>(anim_time_sec * 12.0f) % 12) : 0;
            cell = 20 + f;
            break;
        }
        case 8: { // Gold Brick (10 per Free Play / MP map mp01..mp30!)
            subpal = 2;
            const int f = animate ? (static_cast<int>(anim_time_sec * 8.0f) & 3) : 0;
            cell = 7 + f;
            break;
        }
        default: cell = 0; break;
    }

    const SpriteTexture* tex = get_ncbr_texture(rom, sheet, subpal);
    if (!tex) return false;

    out.tex_id = tex->gl_id;
    out.tex_w = tex->width;
    out.tex_h = tex->height;
    out.src_x = (cell % 4) * 16;
    out.src_y = (cell / 4) * 16;
    out.src_w = 16;
    out.src_h = 16;
    out.anchor_x = 0.5f;
    out.anchor_y = 0.65f;
    return true;
}

} // namespace lb
