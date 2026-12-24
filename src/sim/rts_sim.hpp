#pragma once

#include "data/game_data.hpp"
#include "gfx/nsbca.hpp"
#include "map/map_loader.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace lb {

enum class MoveDomain : uint8_t {
    Land = 0,
    Water = 1,
    Air = 2
};

enum class MovementStyle : uint8_t {
    ExactDS = 0,      // Authentic DS: shared clicked goal + DirectVectorSeeker + AlignToTileSeeker [6..17]x[6..9]px
    GridSnapped = 1   // Classic PC RTS: spiral spread formation + exact tile-center stopping (tx+0.5, ty+0.5)
};

// Exact DS AnimationSet state machine (FUN_0200caf4 / FUN_0200cc14 / AnimationInstance::vfunc_02..04)
// enhanced with restored .nsbca Idle->Move and Move->Idle transition clips!
enum class AnimState : uint8_t {
    Idle = 0,
    ToMove = 1,
    Move = 2,
    ToIdle = 3,
    Attack = 4
};

struct SimEntity {
    uint32_t id = 0;
    const EntityBlueprint* bp = nullptr;
    std::string display_label;

    uint8_t player_slot = 0;
    uint8_t role_cat = 0;
    uint8_t unit_index = 0;
    uint8_t group_id = 0;

    bool is_building = false;
    bool is_bridge = false;
    bool alive = true;
    MoveDomain domain = MoveDomain::Land;

    // Position in continuous tile coordinates (cell (tx, ty) center is (tx + 0.5, ty + 0.5))
    float x = 0.0f;
    float y = 0.0f;
    int tile_x = 0;
    int tile_y = 0;
    int footprint_w = 1;
    int footprint_h = 1;

    int hp = 100;
    int max_hp = 100;
    float move_speed = 3.0f; // Tiles per second (from DS speed_fx / 4096 * 30)

    // Facing & animation state (5-row 2D sprites: 0=N, 1=NE/NW, 2=E/W, 3=SE/SW, 4=S)
    int facing_dir = 4;
    bool facing_flip_x = false;
    float yaw_deg = 0.0f;        // Target model Y-rotation in degrees: 0=S, +90=E, 180=N, -90=W (ARM9 FUN_0203cfc4)
    float visual_yaw_deg = 0.0f; // Smoothly interpolated display yaw for fluid 3D turns
    bool is_moving = false;
    float anim_phase = 0.0f;

    // Exact DS AnimationSet cycle-finishing & 3D transition state
    bool is_3d = false;
    NsbcaTimelineSpec anim3d_spec{};
    AnimState anim_state = AnimState::Idle;
    bool anim_finishing = false; // DS AnimationInstance::state == 2 (finish current cycle smoothly before switching)
    float anim_frame = 0.0f;     // Frame offset within current active clip

    int current_3d_frame() const;
    bool is_2d_walk_active() const { return anim_state == AnimState::Move; }

    // Selection & A* movement path
    bool selected = false;
    std::vector<std::pair<int, int>> path;
    size_t path_idx = 0;

    // Exact DS OccupationGrid + WaitForObstacle + SidestepAvoidance state
    int goal_tx = -1;
    int goal_ty = -1;
    int step_from_x = -1;
    int step_from_y = -1;
    int step_to_x = -1;
    int step_to_y = -1;
    bool in_tile_step = false;
    bool aligning_to_tile = false; // Exact DS AlignToTileSeeker phase (FUN_020550d8 / FUN_020559cc)
    float wait_timer = 0.0f;
    int replan_attempts = 0;
};

struct SimMoveEffect {
    float x = 0.0f; // Tile coords
    float y = 0.0f;
    float age = 0.0f;
    float duration = 0.55f;
};

class RtsSim {
public:
    void reset_from_map(const LoadedMap& map, const GameData& game_data);
    void update(float dt);

    // Selection (restricts to player_slot == 0 friendly units/buildings by default)
    void clear_selection();
    size_t select_at_point(float tile_x, float tile_y, bool additive, uint8_t player_slot = 0);
    size_t select_in_box(float x0, float y0, float x1, float y1, bool additive, uint8_t player_slot = 0);

    // Command selected movable units to move to target tile
    bool issue_move_order(int goal_tx, int goal_ty);

    void set_movement_style(MovementStyle style) { movement_style_ = style; }
    MovementStyle movement_style() const { return movement_style_; }

    // Grid & A* pathfinding (8-directional, multi-tile footprint & OccupationGrid avoidance)
    bool is_cell_walkable(int tx, int ty, MoveDomain domain) const;
    bool is_footprint_walkable(int tx, int ty, int fw, int fh, MoveDomain domain) const;
    bool is_cell_free_for(int tx, int ty, const SimEntity& mover) const;
    bool find_path_astar(int sx, int sy, int gx, int gy, MoveDomain domain,
                         std::vector<std::pair<int, int>>& out_path,
                         uint32_t avoid_occupied_for_id = 0,
                         int fw = 1, int fh = 1) const;

    const std::vector<SimEntity>& entities() const { return entities_; }
    const std::vector<SimMoveEffect>& move_effects() const { return move_effects_; }
    const SimEntity* primary_selected() const;
    size_t selected_count() const;

    // Resolve the authentic SDAT SE_*_ONSELECT symbol name for an entity
    static std::string select_sfx_name(const SimEntity& e);

private:
    std::pair<int, int> find_nearest_walkable(int tx, int ty, MoveDomain domain, int max_radius = 8,
                                              uint32_t avoid_occupied_for_id = 0,
                                              int fw = 1, int fh = 1) const;
    std::vector<uint32_t>& occ_grid_for(MoveDomain domain);
    const std::vector<uint32_t>& occ_grid_for(MoveDomain domain) const;
    uint32_t occupant_at(int tx, int ty, MoveDomain domain) const;
    void set_occupant(int tx, int ty, MoveDomain domain, uint32_t id);
    uint32_t footprint_blocker(int tx, int ty, int fw, int fh, MoveDomain domain, uint32_t ignore_id) const;
    void claim_footprint(int tx, int ty, int fw, int fh, MoveDomain domain, uint32_t id);
    void release_footprint(int tx, int ty, int fw, int fh, MoveDomain domain, uint32_t id);
    const SimEntity* find_entity_by_id(uint32_t id) const;
    static MoveDomain infer_move_domain(const EntityBlueprint* bp, uint8_t role_cat);
    static void update_facing_from_delta(SimEntity& e, float dx, float dy);
    static void update_entity_animation(SimEntity& e, float dt);
    static bool is_in_ds_align_box(const SimEntity& e);

    int width_ = 0;
    int height_ = 0;
    MovementStyle movement_style_ = MovementStyle::ExactDS;
    std::vector<uint8_t> eff_terrain_; // 0=Grass, 1=Tree, 2=Dirt/Bridge, 3=Water, 5=Cliff, 9=Wall/Building
    std::vector<uint32_t> occ_land_;   // Battles::Sim::OccupationGrid (0=free, else SimEntity::id)
    std::vector<uint32_t> occ_water_;
    std::vector<uint32_t> occ_air_;
    std::vector<SimEntity> entities_;
    std::vector<SimMoveEffect> move_effects_;
};

} // namespace lb