#pragma once

#include "gfx/nitro_gfx.hpp"
#include "gfx/nsbca.hpp"
#include "gfx/nsbmd.hpp"

#include <SDL_opengl.h>

#include <string>
#include <unordered_map>
#include <vector>

namespace lb {

struct UploadedNsbmd {
    NsbmdModel model;
    bool has_anim = false;
    NsbcaAnim anim;
    // Full-animation bounding sphere (for 3D Model Viewer across Idle/Move/Attack)
    float anim_center[3] = {0.0f, 0.0f, 0.0f};
    float anim_radius = 1.0f;
    // Tight Idle-clip bounding sphere (for crisp, properly scaled map icons)
    float idle_center[3] = {0.0f, 0.0f, 0.0f};
    float idle_radius = 1.0f;
    // OpenGL texture arrays keyed by KingFaction.NCLR subpalette index (0=Red, 2=Blue, 4=Green, 6=Gold, 8=Purple, 10=White)
    std::unordered_map<int, std::vector<GLuint>> gl_textures_by_subpal;
};

struct CachedMapIcon {
    GLuint tex = 0;
    int last_frame = -999;
    float last_yaw = -999.0f;
};

// Offscreen OpenGL FBO renderer for interactive 3D model previewing and animated isometric map icon baking.
class ModelRenderer3D {
public:
    ~ModelRenderer3D();

    bool init(const NdsRom& rom, std::string* err = nullptr);
    void shutdown();

    // Load & cache an NSBMD model (plus its companion NSBCA animation if present) from ROM
    UploadedNsbmd* get_model(const NdsRom& rom, const std::string& nitro_path);

    // Render `model` into an offscreen FBO texture (size w x h) with orbit camera angles (yaw/pitch in degrees),
    // team recoloring via `Sprites/KingFaction.NCLR` subpalette index, and optional NSBCA animation frame (-1 = rest pose).
    GLuint render_preview(UploadedNsbmd& m, int w, int h,
                          float yaw_deg, float pitch_deg, float dist_mult,
                          bool wireframe, bool lighting, bool transparent_bg,
                          int team_subpalette = 2, int anim_frame = -1);

    // Bake/update an authentic Nintendo DS 1:1 pixel orthographic sprite of a 3D unit (Debugger Mode)
    GLuint get_map_icon_texture(const NdsRom& rom, const std::string& asset_base_path,
                                int team_subpalette, float anim_time_sec, bool animate,
                                float* out_draw_px = nullptr,
                                float yaw_deg = 35.0f, bool moving = false);

    // Per-entity Play Mode icon baker: renders an exact NSBCA frame and continuous yaw into a dedicated
    // FBO texture keyed by `entity_id`, so sibling 3D units never overwrite each other's animation frame!
    GLuint get_entity_map_icon_texture(const NdsRom& rom, uint32_t entity_id,
                                       const std::string& asset_base_path,
                                       int team_subpalette, int target_frame,
                                       float yaw_deg, float* out_draw_px = nullptr);

private:
    bool ensure_fbo(int w, int h);
    bool ensure_icon_fbo(int size);
    const std::vector<GLuint>& get_or_upload_team_textures(UploadedNsbmd& m, int team_subpalette);
    void render_into_bound_fbo(UploadedNsbmd& m, int w, int h,
                               float yaw_deg, float pitch_deg, float dist_mult,
                               bool wireframe, bool lighting, bool transparent_bg,
                               int team_subpalette, int anim_frame,
                               bool ds_ortho_map_mode = false);

    bool initialized_ = false;
    bool has_faction_pal_ = false;
    NitroPalette faction_pal_;

    GLuint fbo_ = 0;
    GLuint color_tex_ = 0;
    GLuint depth_rbo_ = 0;
    int fbo_w_ = 0;
    int fbo_h_ = 0;

    GLuint icon_fbo_ = 0;
    GLuint icon_depth_rbo_ = 0;
    int icon_fbo_size_ = 0;

    std::vector<RowMat4> scratch_locals_;
    std::vector<NsbmdMesh> scratch_meshes_;

    std::unordered_map<std::string, UploadedNsbmd> models_;
    std::unordered_map<std::string, CachedMapIcon> map_icons_;
};

} // namespace lb
