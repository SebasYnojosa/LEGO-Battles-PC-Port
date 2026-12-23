#pragma once

#include "gfx/nsbmd.hpp"

#include <SDL_opengl.h>

#include <string>
#include <unordered_map>
#include <vector>

namespace lb {

struct UploadedNsbmd {
    NsbmdModel model;
    std::vector<GLuint> gl_textures;
};

// Offscreen OpenGL FBO renderer for interactive 3D model previewing and isometric map sprite baking.
class ModelRenderer3D {
public:
    ~ModelRenderer3D();

    bool init(std::string* err = nullptr);
    void shutdown();

    // Load & cache an NSBMD model (and its OpenGL textures) from ROM
    const UploadedNsbmd* get_model(const NdsRom& rom, const std::string& nitro_path);

    // Render `model` into an offscreen FBO texture (size w x h) with orbit camera angles (yaw/pitch in degrees)
    GLuint render_preview(const UploadedNsbmd& m, int w, int h,
                          float yaw_deg, float pitch_deg, float dist_mult,
                          bool wireframe, bool lighting, bool transparent_bg);

    // Bake & cache a crisp isometric 64x64 transparent sprite of a 3D unit for rendering directly on the 2D map!
    GLuint get_map_icon_texture(const NdsRom& rom, const std::string& asset_base_path);

private:
    bool ensure_fbo(int w, int h);
    void render_into_bound_fbo(const UploadedNsbmd& m, int w, int h,
                               float yaw_deg, float pitch_deg, float dist_mult,
                               bool wireframe, bool lighting, bool transparent_bg);

    bool initialized_ = false;
    GLuint fbo_ = 0;
    GLuint color_tex_ = 0;
    GLuint depth_rbo_ = 0;
    int fbo_w_ = 0;
    int fbo_h_ = 0;

    std::unordered_map<std::string, UploadedNsbmd> models_;
    std::unordered_map<std::string, GLuint> map_icons_;
};

} // namespace lb
