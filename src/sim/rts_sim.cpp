#include "sim/rts_sim.hpp"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <limits>
#include <queue>

namespace lb {

namespace {

bool contains_icase(const std::string& hay, const char* needle) {
    std::string h = hay;
    std::string n = needle;
    for (char& c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return h.find(n) != std::string::npos;
}

} // namespace

MoveDomain RtsSim::infer_move_domain(const EntityBlueprint* bp, uint8_t role_cat) {
    // Use exact Nintendo DS BP/Entities.ebp flags (verified from ARM9 FUN_0203b3ac & FUN_0207dd94):
    //   0x1B (is_air)           -> Air plane (flies over ground/water/cliffs, collides only on Air plane)
    //   !0x16 && 0x18           -> Water plane (naval ships & Shark)
    //   otherwise               -> Land plane
    if (bp) {
        if (bp->is_air) return MoveDomain::Air;
        if (!bp->can_walk_land && bp->can_cross_water) return MoveDomain::Water;
        return MoveDomain::Land;
    }
    return (role_cat == 5) ? MoveDomain::Water : MoveDomain::Land;
}

void RtsSim::update_facing_from_delta(SimEntity& e, float dx, float dy) {
    if (std::fabs(dx) < 1e-4f && std::fabs(dy) < 1e-4f) return;

    // 2D sprite 8-way direction (verified from k_mel_0.NCBR: 0=N, 1=NE, 2=E, 3=SE, 4=S; flip X for W/NW/SW)
    // Screen/map coords: +X = East, +Y = South.
    const float angle = std::atan2(dy, dx); // radians: 0=E, +pi/2=S, -pi/2=N, +/-pi=W
    const float deg = angle * (180.0f / 3.14159265f);
    // Quantize into 8 octants of 45 deg
    const int oct = static_cast<int>(std::floor((deg + 22.5f + 360.0f) / 45.0f)) & 7;
    // oct: 0=E, 1=SE, 2=S, 3=SW, 4=W, 5=NW, 6=N, 7=NE
    switch (oct) {
        case 6: e.facing_dir = 0; e.facing_flip_x = false; break; // N
        case 7: e.facing_dir = 1; e.facing_flip_x = false; break; // NE
        case 0: e.facing_dir = 2; e.facing_flip_x = false; break; // E
        case 1: e.facing_dir = 3; e.facing_flip_x = false; break; // SE
        case 2: e.facing_dir = 4; e.facing_flip_x = false; break; // S
        case 3: e.facing_dir = 3; e.facing_flip_x = true;  break; // SW
        case 4: e.facing_dir = 2; e.facing_flip_x = true;  break; // W
        case 5: e.facing_dir = 1; e.facing_flip_x = true;  break; // NW
        default: break;
    }

    // 3D model yaw in degrees: default +Z faces South (yaw ~ 0), +X faces East (yaw ~ 90)
    // Match isometric DS camera where yaw=0 faces South (+Y), yaw=90 faces East (+X)
    e.yaw_deg = 90.0f - deg;
}

bool RtsSim::is_in_ds_align_box(const SimEntity& e) {
    // Exact Nintendo DS AlignToTileSeeker tolerance check (verified from ARM9 FUN_020559cc @ 0x020559cc):
    // Within a 24x16 pixel tile (center = (12, 8)), aligned iff sub_x in [6..17] px and sub_y in [6..9] px!
    const float origin_x = static_cast<float>(e.tile_x) + static_cast<float>(e.footprint_w - 1) * 0.5f;
    const float origin_y = static_cast<float>(e.tile_y) + static_cast<float>(e.footprint_h - 1) * 0.5f;
    const float sub_x = (e.x - origin_x) * 24.0f;
    const float sub_y = (e.y - origin_y) * 16.0f;
    return (sub_x >= 6.0f && sub_x <= 17.0f && sub_y >= 6.0f && sub_y <= 9.0f);
}

int SimEntity::current_3d_frame() const {
    if (!anim3d_spec.valid) return 0;
    const int f = std::max(0, static_cast<int>(anim_frame));
    switch (anim_state) {
        case AnimState::ToMove:
            if (anim3d_spec.to_move_s >= 0 && anim3d_spec.to_move_e >= anim3d_spec.to_move_s) {
                return std::clamp(anim3d_spec.to_move_s + f, anim3d_spec.to_move_s, anim3d_spec.to_move_e);
            }
            return anim3d_spec.move_s;
        case AnimState::Move:
            return std::clamp(anim3d_spec.move_s + f, anim3d_spec.move_s, anim3d_spec.move_e);
        case AnimState::ToIdle:
            if (anim3d_spec.to_idle_s >= 0 && anim3d_spec.to_idle_e >= anim3d_spec.to_idle_s) {
                return std::clamp(anim3d_spec.to_idle_s + f, anim3d_spec.to_idle_s, anim3d_spec.to_idle_e);
            }
            return anim3d_spec.idle_s;
        case AnimState::Attack:
            return std::clamp(anim3d_spec.atk_s + f, anim3d_spec.atk_s, anim3d_spec.atk_e);
        case AnimState::Idle:
        default:
            return std::clamp(anim3d_spec.idle_s + f, anim3d_spec.idle_s, anim3d_spec.idle_e);
    }
}

void RtsSim::update_entity_animation(SimEntity& e, float dt) {
    // 1. Smoothly slerp 3D visual yaw toward target yaw along the shortest angular arc
    if (e.is_3d) {
        float diff = std::fmod(e.yaw_deg - e.visual_yaw_deg + 540.0f, 360.0f) - 180.0f;
        const float max_turn = 420.0f * dt; // 45 deg in ~0.11s -> fluid, snappy turn
        if (std::fabs(diff) <= max_turn) {
            e.visual_yaw_deg = e.yaw_deg;
        } else {
            e.visual_yaw_deg += (diff > 0.0f ? max_turn : -max_turn);
        }
    }

    // 2. Exact DS AnimationSet transition state machine (FUN_0200caf4 + FUN_0200cc14 + vfunc_02/03/04):
    //    - Idle interrupts immediately into Move (or authored Idle->Move transition clip for 3D units).
    //    - Stopping Move sets anim_finishing=true so the current cycle finishes smoothly to its end frame
    //      before transitioning (through authored Move->Idle clip if present) back into Idle!
    if (e.is_3d && e.anim3d_spec.valid) {
        const auto& sp = e.anim3d_spec;
        const int idle_len = std::max(1, sp.idle_e - sp.idle_s + 1);
        const int move_len = std::max(1, sp.move_e - sp.move_s + 1);
        const bool has_to_move = (sp.to_move_s >= 0 && sp.to_move_e > sp.to_move_s);
        const bool has_to_idle = (sp.to_idle_s >= 0 && sp.to_idle_e > sp.to_idle_s);
        const int to_move_len = has_to_move ? (sp.to_move_e - sp.to_move_s + 1) : 0;
        const int to_idle_len = has_to_idle ? (sp.to_idle_e - sp.to_idle_s + 1) : 0;
        const bool same_idle_move = (sp.idle_s == sp.move_s && sp.idle_e == sp.move_e);

        switch (e.anim_state) {
            case AnimState::Idle: {
                if (e.is_moving && !same_idle_move) {
                    // Exact DS FUN_0200cc14: Idle (slot 0) interrupts immediately!
                    e.anim_finishing = false;
                    e.anim_frame = 0.0f;
                    e.anim_state = has_to_move ? AnimState::ToMove : AnimState::Move;
                } else if (idle_len > 1) {
                    const float fps = 30.0f / static_cast<float>(std::max(1, sp.idle_d));
                    e.anim_frame = std::fmod(e.anim_frame + dt * fps, static_cast<float>(idle_len));
                } else {
                    e.anim_frame = 0.0f;
                }
                break;
            }
            case AnimState::ToMove: {
                e.anim_frame += dt * 30.0f;
                if (e.anim_frame >= static_cast<float>(to_move_len - 1)) {
                    e.anim_frame = 0.0f;
                    if (e.is_moving) {
                        e.anim_state = AnimState::Move;
                        e.anim_finishing = false;
                    } else {
                        e.anim_state = has_to_idle ? AnimState::ToIdle : AnimState::Idle;
                        e.anim_finishing = false;
                    }
                }
                break;
            }
            case AnimState::Move: {
                if (!e.is_moving) {
                    if (has_to_idle) {
                        // Models with an authored Move->Idle transition clip (Mars/Alien ships, Dragons, Dirigible, Shark)
                        // enter the smooth landing/leveling clip immediately instead of looping Move in place!
                        e.anim_finishing = false;
                        e.anim_frame = 0.0f;
                        e.anim_state = AnimState::ToIdle;
                        break;
                    }
                    e.anim_finishing = true;
                } else {
                    e.anim_finishing = false;
                }
                const float base_fps = 30.0f / static_cast<float>(std::max(1, sp.move_d));
                if (e.anim_finishing) {
                    // Never walk/roll in place for a full 1s+ loop: if very near the start of the cycle,
                    // ease back to frame 0; otherwise finish the stride briskly (<= ~0.25s).
                    if (e.anim_frame <= 6.0f) {
                        e.anim_frame -= dt * base_fps * 1.5f;
                        if (e.anim_frame <= 0.0f) {
                            e.anim_finishing = false;
                            e.anim_frame = 0.0f;
                            e.anim_state = AnimState::Idle;
                        }
                    } else {
                        const float rem = static_cast<float>(move_len) - e.anim_frame;
                        const float speed_boost = (rem > 8.0f) ? 2.5f : 1.5f;
                        e.anim_frame += dt * base_fps * speed_boost;
                        if (e.anim_frame >= static_cast<float>(move_len)) {
                            e.anim_finishing = false;
                            e.anim_frame = 0.0f;
                            e.anim_state = AnimState::Idle;
                        }
                    }
                } else {
                    e.anim_frame += dt * base_fps;
                    if (e.anim_frame >= static_cast<float>(move_len)) {
                        e.anim_frame = std::fmod(e.anim_frame, static_cast<float>(move_len));
                    }
                }
                break;
            }
            case AnimState::ToIdle: {
                if (e.is_moving) {
                    // Immediately re-engage movement smoothly
                    e.anim_frame = 0.0f;
                    e.anim_finishing = false;
                    e.anim_state = has_to_move ? AnimState::ToMove : AnimState::Move;
                    break;
                }
                e.anim_frame += dt * 30.0f;
                if (e.anim_frame >= static_cast<float>(to_idle_len - 1)) {
                    e.anim_frame = 0.0f;
                    e.anim_state = AnimState::Idle;
                }
                break;
            }
            case AnimState::Attack:
            default: {
                e.anim_state = AnimState::Idle;
                e.anim_frame = 0.0f;
                break;
            }
        }
        return;
    }

    // 2D units (exact DS AnimationInstance2D::vfunc_02 @ 0x0200d300 = 15.0 FPS + snappy stride settle)
    const int cycle_len = (e.role_cat == 4) ? 4 : 6; // Mounted=4-step trot {0,1,2,1}; Hero/Infantry=6-frame walk
    if (e.anim_state == AnimState::Idle) {
        if (e.is_moving) {
            e.anim_state = AnimState::Move;
            e.anim_finishing = false;
            e.anim_frame = 0.0f;
        }
    } else if (e.anim_state == AnimState::Move) {
        if (!e.is_moving) {
            // If just starting a new stride (< 1.5 frames in), settle immediately so unit doesn't walk in place
            if (e.anim_frame < 1.5f) {
                e.anim_finishing = false;
                e.anim_frame = 0.0f;
                e.anim_state = AnimState::Idle;
                return;
            }
            e.anim_finishing = true;
        } else {
            e.anim_finishing = false;
        }
        const float fps = e.anim_finishing ? 22.0f : 15.0f;
        e.anim_frame += dt * fps;
        if (e.anim_frame >= static_cast<float>(cycle_len)) {
            if (e.anim_finishing) {
                e.anim_finishing = false;
                e.anim_frame = 0.0f;
                e.anim_state = AnimState::Idle;
            } else {
                e.anim_frame = std::fmod(e.anim_frame, static_cast<float>(cycle_len));
            }
        }
    }
}

void RtsSim::reset_from_map(const LoadedMap& map, const GameData& game_data) {
    width_ = map.width;
    height_ = map.height;
    const size_t grid = static_cast<size_t>(width_) * height_;

    // Build effective terrain grid matching DS runtime:
    //   0 = Grass (walkable), 1 = Tree (blocked), 2 = Dirt/Bridge (walkable),
    //   3 = Water (naval only), 5 = Cliff (blocked), 9 = Wall / Building (blocked)
    eff_terrain_.assign(grid, 0);
    for (size_t i = 0; i < grid; ++i) {
        uint8_t t = (i < map.terrain_layer.size()) ? map.terrain_layer[i] : 0;
        if (t == 0 && i < map.tree_layer.size() && map.tree_layer[i] != 0) {
            t = 1; // Harvestable tree/crystal blocks movement until chopped
        }
        eff_terrain_[i] = t;
    }

    // Stamp pre-placed walls as impassable (9)
    for (const auto& w : map.placed_walls) {
        if (w.x < width_ && w.y < height_) {
            eff_terrain_[static_cast<size_t>(w.y) * width_ + w.x] = 9;
        }
    }

    entities_.clear();
    move_effects_.clear();
    entities_.reserve(map.placed_units.size());
    occ_land_.assign(grid, 0);
    occ_water_.assign(grid, 0);
    occ_air_.assign(grid, 0);

    uint32_t next_id = 1;
    for (const auto& u : map.placed_units) {
        SimEntity e;
        e.id = next_id++;
        e.bp = game_data.find_by_theme_and_role(map.tileset_name, u.player_slot, u.role_cat, u.unit_index);
        e.display_label = (e.bp && !e.bp->display_name.empty())
                              ? e.bp->display_name
                              : GameData::role_category_name(u.role_cat);
        e.player_slot = u.player_slot;
        e.role_cat = u.role_cat;
        e.unit_index = u.unit_index;
        e.group_id = u.group_id;
        e.is_bridge = (u.role_cat == 17);
        e.is_building = (u.role_cat >= 7);
        e.domain = infer_move_domain(e.bp, u.role_cat);

        e.tile_x = u.x;
        e.tile_y = u.y;
        e.footprint_w = (e.bp && e.bp->footprint_w > 0) ? static_cast<int>(e.bp->footprint_w) : 1;
        e.footprint_h = (e.bp && e.bp->footprint_h > 0) ? static_cast<int>(e.bp->footprint_h) : 1;

        if (e.is_bridge) {
            const bool is_horiz = ((u.unit_index & 1u) == 0u);
            const int span = (u.unit_index == 2 || u.unit_index == 3) ? 6
                           : (u.unit_index == 4 || u.unit_index == 5) ? 9 : 3;
            e.footprint_w = is_horiz ? span : 2;
            e.footprint_h = is_horiz ? 2 : span;
            // Built bridges make water cells walkable land (matches ARM9 FUN_020585ec setting terrain = 2!)
            for (int dy = 0; dy < e.footprint_h; ++dy) {
                for (int dx = 0; dx < e.footprint_w; ++dx) {
                    const int bx = e.tile_x + dx;
                    const int by = e.tile_y + dy;
                    if (bx >= 0 && bx < width_ && by >= 0 && by < height_) {
                        eff_terrain_[static_cast<size_t>(by) * width_ + bx] = 2;
                    }
                }
            }
        } else if (e.is_building) {
            // Stamp building footprint cells around EVNT center so ground units walk cleanly around structures
            const int x0 = e.tile_x - (e.footprint_w / 2);
            const int y0 = e.tile_y - (e.footprint_h / 2);
            for (int dy = 0; dy < e.footprint_h; ++dy) {
                for (int dx = 0; dx < e.footprint_w; ++dx) {
                    const int bx = x0 + dx;
                    const int by = y0 + dy;
                    if (bx >= 0 && bx < width_ && by >= 0 && by < height_) {
                        eff_terrain_[static_cast<size_t>(by) * width_ + bx] = 9;
                    }
                }
            }
        }

        // Visual center: for buildings EVNT (x,y) is the draw center; for movable units (1x1 or 2x2)
        // anchor at (tile_x, tile_y) with center at (tile_x + fw*0.5, tile_y + fh*0.5) matching FUN_0203b2cc!
        if (e.is_building || e.is_bridge) {
            e.x = static_cast<float>(u.x) + 0.5f;
            e.y = static_cast<float>(u.y) + 0.5f;
        } else {
            e.tile_x = std::clamp(e.tile_x, 0, std::max(0, width_ - e.footprint_w));
            e.tile_y = std::clamp(e.tile_y, 0, std::max(0, height_ - e.footprint_h));
            e.x = static_cast<float>(e.tile_x) + static_cast<float>(e.footprint_w) * 0.5f;
            e.y = static_cast<float>(e.tile_y) + static_cast<float>(e.footprint_h) * 0.5f;
        }

        e.max_hp = (e.bp && e.bp->max_hp > 0) ? static_cast<int>(e.bp->max_hp) : 100;
        const int hp_pct = (u.param5 > 0 && u.param5 <= 100) ? static_cast<int>(u.param5) : 100;
        e.hp = std::max(1, (e.max_hp * hp_pct) / 100);

        if (!e.is_building && e.bp && e.bp->speed_fx != 0xFFFFFFFFu && e.bp->speed_fx > 0) {
            // Exact DS fixed-point speed: (speed_fx / 4096) tiles per 30fps tick
            e.move_speed = std::clamp((static_cast<float>(e.bp->speed_fx) / 4096.0f) * 30.0f, 1.5f, 9.0f);
        } else {
            e.move_speed = e.is_building ? 0.0f : 3.0f;
        }

        e.anim_phase = static_cast<float>((u.x * 13 + u.y * 7) & 15) * 0.11f;
        e.visual_yaw_deg = e.yaw_deg;
        if (e.bp && e.bp->asset_path.rfind("Models/", 0) == 0) {
            e.is_3d = true;
            e.anim3d_spec = lookup_nsbca_timeline(e.bp->asset_path);
            if (e.anim3d_spec.valid && e.anim3d_spec.idle_e > e.anim3d_spec.idle_s) {
                const int idle_len = e.anim3d_spec.idle_e - e.anim3d_spec.idle_s + 1;
                e.anim_frame = static_cast<float>((u.x * 7 + u.y * 13) % idle_len);
            }
        }
        if (!e.is_building && !e.is_bridge) {
            // Register unit's full footprint (1x1 or 2x2) in Battles::Sim::OccupationGrid (FUN_0207dd94)
            if (footprint_blocker(e.tile_x, e.tile_y, e.footprint_w, e.footprint_h, e.domain, e.id) != 0) {
                auto [fx, fy] = find_nearest_walkable(e.tile_x, e.tile_y, e.domain, 6, e.id, e.footprint_w, e.footprint_h);
                e.tile_x = fx;
                e.tile_y = fy;
                e.x = static_cast<float>(fx) + static_cast<float>(e.footprint_w) * 0.5f;
                e.y = static_cast<float>(fy) + static_cast<float>(e.footprint_h) * 0.5f;
            }
            claim_footprint(e.tile_x, e.tile_y, e.footprint_w, e.footprint_h, e.domain, e.id);
        }
        entities_.push_back(std::move(e));
    }
}

std::vector<uint32_t>& RtsSim::occ_grid_for(MoveDomain domain) {
    if (domain == MoveDomain::Water) return occ_water_;
    if (domain == MoveDomain::Air) return occ_air_;
    return occ_land_;
}

const std::vector<uint32_t>& RtsSim::occ_grid_for(MoveDomain domain) const {
    if (domain == MoveDomain::Water) return occ_water_;
    if (domain == MoveDomain::Air) return occ_air_;
    return occ_land_;
}

uint32_t RtsSim::occupant_at(int tx, int ty, MoveDomain domain) const {
    if (tx < 0 || ty < 0 || tx >= width_ || ty >= height_) return 0xFFFFFFFFu;
    const auto& g = occ_grid_for(domain);
    return g[static_cast<size_t>(ty) * width_ + tx];
}

void RtsSim::set_occupant(int tx, int ty, MoveDomain domain, uint32_t id) {
    if (tx < 0 || ty < 0 || tx >= width_ || ty >= height_) return;
    auto& g = occ_grid_for(domain);
    g[static_cast<size_t>(ty) * width_ + tx] = id;
}

bool RtsSim::is_footprint_walkable(int tx, int ty, int fw, int fh, MoveDomain domain) const {
    for (int dy = 0; dy < fh; ++dy) {
        for (int dx = 0; dx < fw; ++dx) {
            if (!is_cell_walkable(tx + dx, ty + dy, domain)) return false;
        }
    }
    return true;
}

uint32_t RtsSim::footprint_blocker(int tx, int ty, int fw, int fh, MoveDomain domain, uint32_t ignore_id) const {
    for (int dy = 0; dy < fh; ++dy) {
        for (int dx = 0; dx < fw; ++dx) {
            const uint32_t occ = occupant_at(tx + dx, ty + dy, domain);
            if (occ != 0 && occ != ignore_id) return occ;
        }
    }
    return 0;
}

void RtsSim::claim_footprint(int tx, int ty, int fw, int fh, MoveDomain domain, uint32_t id) {
    for (int dy = 0; dy < fh; ++dy) {
        for (int dx = 0; dx < fw; ++dx) {
            set_occupant(tx + dx, ty + dy, domain, id);
        }
    }
}

void RtsSim::release_footprint(int tx, int ty, int fw, int fh, MoveDomain domain, uint32_t id) {
    for (int dy = 0; dy < fh; ++dy) {
        for (int dx = 0; dx < fw; ++dx) {
            if (occupant_at(tx + dx, ty + dy, domain) == id) {
                set_occupant(tx + dx, ty + dy, domain, 0);
            }
        }
    }
}

const SimEntity* RtsSim::find_entity_by_id(uint32_t id) const {
    if (id == 0) return nullptr;
    for (const auto& e : entities_) {
        if (e.id == id && e.alive) return &e;
    }
    return nullptr;
}

bool RtsSim::is_cell_walkable(int tx, int ty, MoveDomain domain) const {
    if (tx < 0 || ty < 0 || tx >= width_ || ty >= height_) return false;
    if (domain == MoveDomain::Air) return true;
    const uint8_t t = eff_terrain_[static_cast<size_t>(ty) * width_ + tx];
    if (domain == MoveDomain::Water) {
        return t == 3;
    }
    // Land: Grass (0) or Dirt/Road/Bridge (2)
    return t == 0 || t == 2;
}

bool RtsSim::is_cell_free_for(int tx, int ty, const SimEntity& mover) const {
    if (!is_footprint_walkable(tx, ty, mover.footprint_w, mover.footprint_h, mover.domain)) return false;
    return footprint_blocker(tx, ty, mover.footprint_w, mover.footprint_h, mover.domain, mover.id) == 0;
}

std::pair<int, int> RtsSim::find_nearest_walkable(int tx, int ty, MoveDomain domain, int max_radius,
                                                  uint32_t avoid_occupied_for_id,
                                                  int fw, int fh) const {
    tx = std::clamp(tx, 0, std::max(0, width_ - fw));
    ty = std::clamp(ty, 0, std::max(0, height_ - fh));
    auto cell_ok = [&](int x, int y) {
        if (!is_footprint_walkable(x, y, fw, fh, domain)) return false;
        if (avoid_occupied_for_id != 0) {
            if (footprint_blocker(x, y, fw, fh, domain, avoid_occupied_for_id) != 0) return false;
        }
        return true;
    };
    if (cell_ok(tx, ty)) return {tx, ty};

    int best_x = tx, best_y = ty;
    int best_d2 = std::numeric_limits<int>::max();
    for (int r = 1; r <= max_radius; ++r) {
        for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
                if (std::abs(dx) != r && std::abs(dy) != r) continue;
                const int nx = tx + dx;
                const int ny = ty + dy;
                if (!cell_ok(nx, ny)) continue;
                const int d2 = dx * dx + dy * dy;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_x = nx;
                    best_y = ny;
                }
            }
        }
        if (best_d2 < std::numeric_limits<int>::max()) {
            return {best_x, best_y};
        }
    }
    return {tx, ty};
}

bool RtsSim::find_path_astar(int sx, int sy, int gx, int gy, MoveDomain domain,
                             std::vector<std::pair<int, int>>& out_path,
                             uint32_t avoid_occupied_for_id,
                             int fw, int fh) const {
    out_path.clear();
    if (width_ <= 0 || height_ <= 0) return false;
    sx = std::clamp(sx, 0, std::max(0, width_ - fw));
    sy = std::clamp(sy, 0, std::max(0, height_ - fh));
    auto [fgx, fgy] = find_nearest_walkable(gx, gy, domain, 10, avoid_occupied_for_id, fw, fh);
    if (!is_footprint_walkable(fgx, fgy, fw, fh, domain)) return false;
    if (sx == fgx && sy == fgy) return true;

    auto passable = [&](int x, int y) {
        if (!is_footprint_walkable(x, y, fw, fh, domain)) return false;
        if (avoid_occupied_for_id != 0 && !(x == sx && y == sy)) {
            if (footprint_blocker(x, y, fw, fh, domain, avoid_occupied_for_id) != 0) return false;
        }
        return true;
    };

    const int n = width_ * height_;
    const int start_i = sy * width_ + sx;
    const int goal_i = fgy * width_ + fgx;

    std::vector<float> g_score(static_cast<size_t>(n), std::numeric_limits<float>::infinity());
    std::vector<int> came_from(static_cast<size_t>(n), -1);
    std::vector<uint8_t> closed(static_cast<size_t>(n), 0);

    struct Node {
        float f;
        int idx;
        bool operator>(const Node& o) const { return f > o.f; }
    };
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;

    auto heuristic = [&](int x, int y) {
        const float dx = static_cast<float>(std::abs(x - fgx));
        const float dy = static_cast<float>(std::abs(y - fgy));
        const float mn = std::min(dx, dy);
        const float mx = std::max(dx, dy);
        return mn * 1.41421356f + (mx - mn);
    };

    g_score[static_cast<size_t>(start_i)] = 0.0f;
    open.push({heuristic(sx, sy), start_i});

    static constexpr int kDirs[8][2] = {
        {1, 0}, {-1, 0}, {0, 1}, {0, -1},
        {1, 1}, {1, -1}, {-1, 1}, {-1, -1}
    };

    int best_node = start_i;
    float best_h = heuristic(sx, sy);
    int expanded = 0;
    constexpr int kMaxExpand = 4096;

    while (!open.empty() && expanded < kMaxExpand) {
        const Node cur = open.top();
        open.pop();
        if (closed[static_cast<size_t>(cur.idx)]) continue;
        closed[static_cast<size_t>(cur.idx)] = 1;
        expanded++;

        if (cur.idx == goal_i) {
            best_node = goal_i;
            break;
        }

        const int cx = cur.idx % width_;
        const int cy = cur.idx / width_;
        const float ch = heuristic(cx, cy);
        if (ch < best_h) {
            best_h = ch;
            best_node = cur.idx;
        }

        for (int d = 0; d < 8; ++d) {
            const int nx = cx + kDirs[d][0];
            const int ny = cy + kDirs[d][1];
            if (!passable(nx, ny)) continue;
            // Prevent diagonal corner cutting through blocked orthogonal walls/trees/units
            if (d >= 4) {
                if (!passable(cx + kDirs[d][0], cy) ||
                    !passable(cx, cy + kDirs[d][1])) {
                    continue;
                }
            }
            const int ni = ny * width_ + nx;
            if (closed[static_cast<size_t>(ni)]) continue;
            const float step_cost = (d < 4) ? 1.0f : 1.41421356f;
            const float ng = g_score[static_cast<size_t>(cur.idx)] + step_cost;
            if (ng < g_score[static_cast<size_t>(ni)]) {
                g_score[static_cast<size_t>(ni)] = ng;
                came_from[static_cast<size_t>(ni)] = cur.idx;
                open.push({ng + heuristic(nx, ny), ni});
            }
        }
    }

    if (best_node == start_i) return false;

    for (int cur = best_node; cur != -1 && cur != start_i; cur = came_from[static_cast<size_t>(cur)]) {
        out_path.push_back({cur % width_, cur / width_});
    }
    std::reverse(out_path.begin(), out_path.end());
    return !out_path.empty();
}

void RtsSim::clear_selection() {
    for (auto& e : entities_) {
        e.selected = false;
    }
}

size_t RtsSim::select_at_point(float tile_x, float tile_y, bool additive, uint8_t player_slot) {
    if (!additive) clear_selection();

    int best_idx = -1;
    bool best_is_air = false;
    float best_dist2 = 1.65f * 1.65f; // Generous click radius in tile units
    for (size_t i = 0; i < entities_.size(); ++i) {
        const auto& e = entities_[i];
        if (!e.alive || e.is_bridge || e.player_slot != player_slot) continue;
        const float dx = e.x - tile_x;
        const float dy = (e.y - 0.25f) - tile_y;
        const float d2 = dx * dx + dy * dy;
        const float rad = e.is_building ? 1.5f : (e.footprint_w >= 2 ? 1.35f : 0.95f);
        if (d2 <= rad * rad) {
            const bool is_air = (e.domain == MoveDomain::Air);
            // Air units render visually on top, so prefer selecting an Air unit if clicked directly over it
            if (best_idx < 0 || (is_air && !best_is_air) || (is_air == best_is_air && d2 < best_dist2)) {
                best_dist2 = d2;
                best_idx = static_cast<int>(i);
                best_is_air = is_air;
            }
        }
    }

    if (best_idx >= 0) {
        if (additive) {
            entities_[static_cast<size_t>(best_idx)].selected = !entities_[static_cast<size_t>(best_idx)].selected;
        } else {
            entities_[static_cast<size_t>(best_idx)].selected = true;
        }
    }
    return selected_count();
}

size_t RtsSim::select_in_box(float x0, float y0, float x1, float y1, bool additive, uint8_t player_slot) {
    if (!additive) clear_selection();
    const float min_x = std::min(x0, x1);
    const float max_x = std::max(x0, x1);
    const float min_y = std::min(y0, y1);
    const float max_y = std::max(y0, y1);

    // Box select prioritizes movable units (classic RTS feel); if none inside box, fall back to buildings
    bool found_unit = false;
    for (auto& e : entities_) {
        if (!e.alive || e.is_building || e.player_slot != player_slot) continue;
        if (e.x >= min_x && e.x <= max_x && e.y >= min_y && e.y <= max_y) {
            e.selected = true;
            found_unit = true;
        }
    }
    if (!found_unit) {
        for (auto& e : entities_) {
            if (!e.alive || !e.is_building || e.is_bridge || e.player_slot != player_slot) continue;
            if (e.x >= min_x && e.x <= max_x && e.y >= min_y && e.y <= max_y) {
                e.selected = true;
            }
        }
    }
    return selected_count();
}

bool RtsSim::issue_move_order(int goal_tx, int goal_ty) {
    std::vector<SimEntity*> movers;
    for (auto& e : entities_) {
        if (e.alive && e.selected && !e.is_building) {
            movers.push_back(&e);
        }
    }
    if (movers.empty()) return false;

    static constexpr int kSpiral[25][2] = {
        {0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1},
        {1, 1}, {-1, 1}, {1, -1}, {-1, -1},
        {2, 0}, {-2, 0}, {0, 2}, {0, -2},
        {2, 1}, {-2, 1}, {2, -1}, {-2, -1},
        {1, 2}, {-1, 2}, {1, -2}, {-1, -2},
        {2, 2}, {-2, 2}, {2, -2}, {-2, -2}
    };

    bool any_moved = false;
    std::vector<std::pair<int, int>> used_goals;
    for (SimEntity* mp : movers) {
        SimEntity& e = *mp;
        int tx = goal_tx;
        int ty = goal_ty;

        if (movement_style_ == MovementStyle::ExactDS) {
            // Exact Nintendo DS behavior (ARM9 FUN_0208488c HandleMoveEntitiesCommand & FUN_02065d94):
            // NO predefined formation — every selected unit receives the exact same clicked tile!
            auto [wx, wy] = find_nearest_walkable(goal_tx, goal_ty, e.domain, 10, 0, e.footprint_w, e.footprint_h);
            tx = wx;
            ty = wy;
        } else {
            // Grid-Snapped PC RTS mode: assign distinct spiral offsets around the clicked tile
            const int step_mult = std::max(1, e.footprint_w);
            for (int s = 0; s < 25; ++s) {
                const int cx = goal_tx + kSpiral[s][0] * step_mult;
                const int cy = goal_ty + kSpiral[s][1] * step_mult;
                if (!is_footprint_walkable(cx, cy, e.footprint_w, e.footprint_h, e.domain)) continue;
                bool taken = false;
                for (const auto& ug : used_goals) {
                    if (std::abs(ug.first - cx) < e.footprint_w && std::abs(ug.second - cy) < e.footprint_h) {
                        taken = true;
                        break;
                    }
                }
                if (!taken) {
                    tx = cx;
                    ty = cy;
                    used_goals.push_back({cx, cy});
                    break;
                }
            }
            if (!is_footprint_walkable(tx, ty, e.footprint_w, e.footprint_h, e.domain)) {
                auto [wx, wy] = find_nearest_walkable(goal_tx, goal_ty, e.domain, 10, 0, e.footprint_w, e.footprint_h);
                tx = wx;
                ty = wy;
            }
        }
        if (!is_footprint_walkable(tx, ty, e.footprint_w, e.footprint_h, e.domain)) continue;

        // Plan from current reserved destination tile if mid-step, else current tile
        const int sx = e.in_tile_step ? e.step_to_x : e.tile_x;
        const int sy = e.in_tile_step ? e.step_to_y : e.tile_y;
        std::vector<std::pair<int, int>> new_path;
        bool ok = false;
        if (movement_style_ == MovementStyle::GridSnapped) {
            ok = find_path_astar(sx, sy, tx, ty, e.domain, new_path, e.id, e.footprint_w, e.footprint_h);
        }
        if (!ok || new_path.empty()) {
            ok = find_path_astar(sx, sy, tx, ty, e.domain, new_path, 0, e.footprint_w, e.footprint_h);
        }
        if (ok && !new_path.empty()) {
            e.path = std::move(new_path);
            e.path_idx = 0;
            e.goal_tx = tx;
            e.goal_ty = ty;
            e.aligning_to_tile = false;
            e.wait_timer = 0.0f;
            e.replan_attempts = 0;
            any_moved = true;
        } else if (sx == tx && sy == ty && !e.in_tile_step) {
            // Already on target tile: trigger AlignToTileSeeker if off-center
            e.path.clear();
            e.path_idx = 0;
            e.aligning_to_tile = (movement_style_ == MovementStyle::ExactDS) ? !is_in_ds_align_box(e) : true;
            any_moved = true;
        }
    }

    if (any_moved) {
        move_effects_.push_back({static_cast<float>(goal_tx) + 0.5f, static_cast<float>(goal_ty) + 0.5f, 0.0f, 0.55f});
    }
    return any_moved;
}

void RtsSim::update(float dt) {
    // Advance move effects
    for (auto it = move_effects_.begin(); it != move_effects_.end();) {
        it->age += dt;
        if (it->age >= it->duration) it = move_effects_.erase(it);
        else ++it;
    }

    // Exact DS tile-by-tile movement with OccupationGrid + WaitForObstacle + SidestepAvoidance + AstarReplan:
    // Units reserve their next tile in OccupationGrid BEFORE stepping into it, so units NEVER phase through each other!
    static constexpr int kDirs[8][2] = {
        {1, 0}, {-1, 0}, {0, 1}, {0, -1},
        {1, 1}, {1, -1}, {-1, 1}, {-1, -1}
    };

    const bool exact_ds = (movement_style_ == MovementStyle::ExactDS);

    for (auto& e : entities_) {
        if (!e.alive || e.is_building) continue;
        e.anim_phase += dt;

        float rem_step = e.move_speed * dt;
        int sub_iters = 0;

        while (sub_iters < 3) {
            sub_iters++;

            // 0. AlignToTileSeeker phase (exact DS MoveActionBase states 2/3/4 -> AlignToTileSeeker FUN_020550d8):
            // Runs when finishing a move or pausing on a tile so a unit never rests straddling a border.
            if (e.aligning_to_tile && !e.in_tile_step) {
                if (exact_ds && is_in_ds_align_box(e)) {
                    // Entered exact DS [6..17]x[6..9] px center tolerance box -> stop immediately!
                    e.aligning_to_tile = false;
                    e.is_moving = false;
                    break;
                }
                const float cx = static_cast<float>(e.tile_x) + static_cast<float>(e.footprint_w) * 0.5f;
                const float cy = static_cast<float>(e.tile_y) + static_cast<float>(e.footprint_h) * 0.5f;
                const float dx = cx - e.x;
                const float dy = cy - e.y;
                const float dist = std::sqrt(dx * dx + dy * dy);
                if (dist <= rem_step || dist < 1e-4f) {
                    // Clamped to exact tile center (matches FUN_0205571c lines 61-67)
                    update_facing_from_delta(e, dx, dy);
                    e.x = cx;
                    e.y = cy;
                    e.aligning_to_tile = false;
                    e.is_moving = false;
                    break;
                }
                update_facing_from_delta(e, dx, dy);
                e.x += (dx / dist) * rem_step;
                e.y += (dy / dist) * rem_step;
                e.is_moving = true;
                if (exact_ds && is_in_ds_align_box(e)) {
                    e.aligning_to_tile = false;
                    e.is_moving = false;
                }
                break;
            }

            // 1. If not currently stepping between two tiles, try to reserve the next footprint in OccupationGrid (FUN_0207dd94)
            if (!e.in_tile_step && e.path_idx < e.path.size()) {
                const int nx = e.path[e.path_idx].first;
                const int ny = e.path[e.path_idx].second;
                const int fw = e.footprint_w;
                const int fh = e.footprint_h;

                // Check diagonal corner blocking against terrain
                bool diag_ok = true;
                const int ddx = nx - e.tile_x;
                const int ddy = ny - e.tile_y;
                if (ddx != 0 && ddy != 0) {
                    if (!is_footprint_walkable(e.tile_x + ddx, e.tile_y, fw, fh, e.domain) ||
                        !is_footprint_walkable(e.tile_x, e.tile_y + ddy, fw, fh, e.domain)) {
                        diag_ok = false;
                    }
                }

                const uint32_t occ = footprint_blocker(nx, ny, fw, fh, e.domain, e.id);
                if (diag_ok && is_footprint_walkable(nx, ny, fw, fh, e.domain) && occ == 0) {
                    // Reserve full destination footprint immediately (hold union of old & new footprint until arrival!)
                    claim_footprint(nx, ny, fw, fh, e.domain, e.id);
                    e.step_from_x = e.tile_x;
                    e.step_from_y = e.tile_y;
                    e.step_to_x = nx;
                    e.step_to_y = ny;
                    e.in_tile_step = true;
                    e.aligning_to_tile = false;
                    e.wait_timer = 0.0f;
                    e.path_idx++;
                } else {
                    // Blocked by another unit (or obstacle):
                    // Exact DS WaitForObstaclePlotter -> CombatMoveEntityCommand FindNearest -> AstarPlotter -> SidestepAvoidance!
                    e.is_moving = false;
                    e.wait_timer += dt;

                    const SimEntity* blocker = find_entity_by_id(occ);
                    const bool blocker_moving = (blocker && (blocker->is_moving || blocker->in_tile_step));

                    // Exact DS FUN_02065d94 / FUN_020f2b04 arrival check:
                    // If we are already adjacent to the shared clicked goal and it's occupied by a stationary unit, settle here!
                    const int dist_goal_cheb = std::max(std::abs(e.tile_x - e.goal_tx), std::abs(e.tile_y - e.goal_ty));
                    if (!blocker_moving && e.goal_tx >= 0 && dist_goal_cheb <= std::max(1, fw) &&
                        footprint_blocker(e.goal_tx, e.goal_ty, fw, fh, e.domain, e.id) != 0) {
                        e.path.clear();
                        e.path_idx = 0;
                        e.wait_timer = 0.0f;
                        e.aligning_to_tile = exact_ds ? !is_in_ds_align_box(e) : true;
                        break;
                    }

                    // Wait briefly if blocker is actively moving out of the way (WaitForObstaclePlotter)
                    const float wait_limit = blocker_moving ? 0.30f : 0.10f;
                    if (e.wait_timer >= wait_limit) {
                        const int cur_manh = std::abs(e.tile_x - e.goal_tx) + std::abs(e.tile_y - e.goal_ty);
                        const int find_r = std::clamp(cur_manh / 4, std::max(2, fw), std::max(4, fw * 2));
                        auto [alt_x, alt_y] = find_nearest_walkable(e.goal_tx, e.goal_ty, e.domain, find_r, e.id, fw, fh);
                        const int alt_manh = std::abs(alt_x - e.goal_tx) + std::abs(alt_y - e.goal_ty);

                        std::vector<std::pair<int, int>> replanned;
                        bool found_route = false;
                        // Try A* around occupied units to the closest free tile around the shared goal (if strictly closer)
                        if (e.replan_attempts < 4 && e.goal_tx >= 0 &&
                            (exact_ds ? (alt_manh < cur_manh) : true) &&
                            !(alt_x == e.tile_x && alt_y == e.tile_y)) {
                            const int tgt_x = exact_ds ? alt_x : e.goal_tx;
                            const int tgt_y = exact_ds ? alt_y : e.goal_ty;
                            if (find_path_astar(e.tile_x, e.tile_y, tgt_x, tgt_y, e.domain, replanned, e.id, fw, fh) &&
                                !replanned.empty()) {
                                e.path = std::move(replanned);
                                e.path_idx = 0;
                                e.wait_timer = 0.0f;
                                e.replan_attempts++;
                                found_route = true;
                            }
                        }

                        if (!found_route) {
                            // Try a single-tile sidestep into the best free neighbor toward goal (SidestepAvoidancePlotter)
                            int best_sx = -1, best_sy = -1;
                            int best_d2 = std::numeric_limits<int>::max();
                            for (int d = 0; d < 8; ++d) {
                                const int sx = e.tile_x + kDirs[d][0];
                                const int sy = e.tile_y + kDirs[d][1];
                                if (sx == nx && sy == ny) continue;
                                if (!is_cell_free_for(sx, sy, e)) continue;
                                if (d >= 4 && (!is_footprint_walkable(e.tile_x + kDirs[d][0], e.tile_y, fw, fh, e.domain) ||
                                               !is_footprint_walkable(e.tile_x, e.tile_y + kDirs[d][1], fw, fh, e.domain))) {
                                    continue;
                                }
                                const int gdx = sx - e.goal_tx;
                                const int gdy = sy - e.goal_ty;
                                const int d2 = gdx * gdx + gdy * gdy;
                                if (d2 < best_d2) {
                                    best_d2 = d2;
                                    best_sx = sx;
                                    best_sy = sy;
                                }
                            }
                            const int cur_d2 = (e.tile_x - e.goal_tx) * (e.tile_x - e.goal_tx) +
                                               (e.tile_y - e.goal_ty) * (e.tile_y - e.goal_ty);
                            if (best_sx >= 0 && best_d2 <= cur_d2 && e.wait_timer < 1.0f) {
                                claim_footprint(best_sx, best_sy, fw, fh, e.domain, e.id);
                                e.step_from_x = e.tile_x;
                                e.step_from_y = e.tile_y;
                                e.step_to_x = best_sx;
                                e.step_to_y = best_sy;
                                e.in_tile_step = true;
                                e.wait_timer = 0.0f;
                                std::vector<std::pair<int, int>> after_side;
                                if (find_path_astar(best_sx, best_sy, e.goal_tx, e.goal_ty, e.domain, after_side, 0, fw, fh)) {
                                    e.path = std::move(after_side);
                                    e.path_idx = 0;
                                }
                            } else if (!blocker_moving || e.wait_timer >= 1.0f) {
                                // Settled around the shared destination cluster -> run AlignToTileSeeker!
                                e.path.clear();
                                e.path_idx = 0;
                                e.wait_timer = 0.0f;
                                e.aligning_to_tile = exact_ds ? !is_in_ds_align_box(e) : true;
                            }
                        }
                    } else if (exact_ds && !is_in_ds_align_box(e)) {
                        // While waiting for a moving blocker, pull neatly into our current tile's center box
                        e.aligning_to_tile = true;
                    }
                    break;
                }
            }

            // 2. Smoothly interpolate along the reserved 1-tile step
            if (e.in_tile_step) {
                const int fw = e.footprint_w;
                const int fh = e.footprint_h;
                const float wx = static_cast<float>(e.step_to_x) + static_cast<float>(fw) * 0.5f;
                const float wy = static_cast<float>(e.step_to_y) + static_cast<float>(fh) * 0.5f;
                const float dx = wx - e.x;
                const float dy = wy - e.y;
                const float dist = std::sqrt(dx * dx + dy * dy);
                e.is_moving = true;

                const bool has_more_steps = (e.path_idx < e.path.size());

                if (dist <= rem_step || dist < 1e-4f) {
                    update_facing_from_delta(e, dx, dy);
                    rem_step = std::max(0.0f, rem_step - dist);
                    e.x = wx;
                    e.y = wy;
                    // Release old footprint and assert new footprint cleanly (handles overlapping cells for 2x2 units!)
                    if (e.step_from_x != e.step_to_x || e.step_from_y != e.step_to_y) {
                        release_footprint(e.step_from_x, e.step_from_y, fw, fh, e.domain, e.id);
                    }
                    e.tile_x = e.step_to_x;
                    e.tile_y = e.step_to_y;
                    claim_footprint(e.tile_x, e.tile_y, fw, fh, e.domain, e.id);
                    e.in_tile_step = false;
                    if (!has_more_steps) {
                        e.path.clear();
                        e.path_idx = 0;
                        e.is_moving = false;
                        break;
                    }
                    if (rem_step <= 1e-4f) break;
                    continue;
                } else {
                    update_facing_from_delta(e, dx, dy);
                    e.x += (dx / dist) * rem_step;
                    e.y += (dy / dist) * rem_step;

                    if (exact_ds) {
                        const int cur_tx = static_cast<int>(std::floor(e.x - static_cast<float>(fw - 1) * 0.5f));
                        const int cur_ty = static_cast<int>(std::floor(e.y - static_cast<float>(fh - 1) * 0.5f));
                        if (cur_tx == e.step_to_x && cur_ty == e.step_to_y) {
                            // Crossed into target integer tile (DirectVectorSeeker FUN_020559cc param_3==0)!
                            if (e.step_from_x != e.step_to_x || e.step_from_y != e.step_to_y) {
                                release_footprint(e.step_from_x, e.step_from_y, fw, fh, e.domain, e.id);
                            }
                            e.tile_x = e.step_to_x;
                            e.tile_y = e.step_to_y;
                            claim_footprint(e.tile_x, e.tile_y, fw, fh, e.domain, e.id);

                            if (has_more_steps) {
                                // Smoothly transition to next waypoint without forcing exact center stop on every tile!
                                e.in_tile_step = false;
                            } else {
                                // Final tile reached -> switch to AlignToTileSeeker ([6..17]x[6..9] px center box!)
                                e.in_tile_step = false;
                                e.path.clear();
                                e.path_idx = 0;
                                if (is_in_ds_align_box(e)) {
                                    e.is_moving = false;
                                } else {
                                    e.aligning_to_tile = true;
                                }
                            }
                        }
                    }
                    break;
                }
            } else {
                e.is_moving = false;
                break;
            }
        }

        // Advance exact DS AnimationSet cycle-finishing & 3D transition state machine!
        update_entity_animation(e, dt);
    }
}

const SimEntity* RtsSim::primary_selected() const {
    for (const auto& e : entities_) {
        if (e.alive && e.selected) return &e;
    }
    return nullptr;
}

size_t RtsSim::selected_count() const {
    size_t c = 0;
    for (const auto& e : entities_) {
        if (e.alive && e.selected) c++;
    }
    return c;
}

std::string RtsSim::select_sfx_name(const SimEntity& e) {
    if (!e.bp) return "SE_UI_CLICK1";
    const std::string& n = e.bp->internal_name;
    // Map prefix -> SDAT faction token
    std::string fac = "KING";
    if (n.rfind("W_", 0) == 0) fac = "WIZARD";
    else if (n.rfind("P_", 0) == 0) fac = "PIRATE";
    else if (n.rfind("I_", 0) == 0) fac = "IMPERIAL";
    else if (n.rfind("E_", 0) == 0) fac = "EARTH";
    else if (n.rfind("A_", 0) == 0) fac = "ALIEN";

    switch (e.role_cat) {
        case 0: return "SE_" + fac + (contains_icase(n, "_F") ? "_HEROF_ONSELECT" : "_HEROM_ONSELECT");
        case 1: return "SE_" + fac + "_BUILDER_ONSELECT";
        case 2: return "SE_" + fac + "_MELEE_ONSELECT";
        case 3: return "SE_" + fac + "_RANGED_ONSELECT";
        case 4: return "SE_" + fac + "_MOUNTED_ONSELECT";
        case 5: return "SE_" + fac + "_TRANSPORT_ONSELECT";
        case 6: return "SE_" + fac + "_SIEGEONE_ONSELECT";
        case 7: return "SE_" + fac + "_BASE_ONSELECT";
        case 8: return "SE_" + fac + "_MILL_ONSELECT";
        case 9: return "SE_" + fac + "_MINE_ONSELECT";
        case 10: return "SE_" + fac + "_FARM_ONSELECT";
        case 11: return "SE_" + fac + "_BARRACKS_ONSELECT";
        case 12: return "SE_" + fac + "_VC_ONSELECT";
        case 13:
        case 14:
        case 15: return "SE_" + fac + "_TOWER_ONSELECT";
        case 16: return "SE_" + fac + "_SHIPYARD_ONSELECT";
        default: return "SE_UI_CLICK1";
    }
}

} // namespace lb