#include "gfx/model_renderer.hpp"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace lb {

namespace {

// Minimal OpenGL 3.0 FBO function pointers loaded cleanly via SDL_GL_GetProcAddress
using PFNGLGENFRAMEBUFFERSPROC = void(APIENTRY*)(GLsizei, GLuint*);
using PFNGLDELETEFRAMEBUFFERSPROC = void(APIENTRY*)(GLsizei, const GLuint*);
using PFNGLBINDFRAMEBUFFERPROC = void(APIENTRY*)(GLenum, GLuint);
using PFNGLFRAMEBUFFERTEXTURE2DPROC = void(APIENTRY*)(GLenum, GLenum, GLenum, GLuint, GLint);
using PFNGLGENRENDERBUFFERSPROC = void(APIENTRY*)(GLsizei, GLuint*);
using PFNGLDELETERENDERBUFFERSPROC = void(APIENTRY*)(GLsizei, const GLuint*);
using PFNGLBINDRENDERBUFFERPROC = void(APIENTRY*)(GLenum, GLuint);
using PFNGLRENDERBUFFERSTORAGEPROC = void(APIENTRY*)(GLenum, GLenum, GLsizei, GLsizei);
using PFNGLFRAMEBUFFERRENDERBUFFERPROC = void(APIENTRY*)(GLenum, GLenum, GLenum, GLuint);
using PFNGLCHECKFRAMEBUFFERSTATUSPROC = GLenum(APIENTRY*)(GLenum);
using PFNGLUSEPROGRAMPROC = void(APIENTRY*)(GLuint);

PFNGLGENFRAMEBUFFERSPROC p_glGenFramebuffers = nullptr;
PFNGLDELETEFRAMEBUFFERSPROC p_glDeleteFramebuffers = nullptr;
PFNGLBINDFRAMEBUFFERPROC p_glBindFramebuffer = nullptr;
PFNGLFRAMEBUFFERTEXTURE2DPROC p_glFramebufferTexture2D = nullptr;
PFNGLGENRENDERBUFFERSPROC p_glGenRenderbuffers = nullptr;
PFNGLDELETERENDERBUFFERSPROC p_glDeleteRenderbuffers = nullptr;
PFNGLBINDRENDERBUFFERPROC p_glBindRenderbuffer = nullptr;
PFNGLRENDERBUFFERSTORAGEPROC p_glRenderbufferStorage = nullptr;
PFNGLFRAMEBUFFERRENDERBUFFERPROC p_glFramebufferRenderbuffer = nullptr;
PFNGLCHECKFRAMEBUFFERSTATUSPROC p_glCheckFramebufferStatus = nullptr;
PFNGLUSEPROGRAMPROC p_glUseProgram = nullptr;

constexpr GLenum kGL_FRAMEBUFFER = 0x8D40;
constexpr GLenum kGL_RENDERBUFFER = 0x8D41;
constexpr GLenum kGL_COLOR_ATTACHMENT0 = 0x8CE0;
constexpr GLenum kGL_DEPTH_ATTACHMENT = 0x8D00;
constexpr GLenum kGL_DEPTH_COMPONENT24 = 0x81A6;
constexpr GLenum kGL_FRAMEBUFFER_COMPLETE = 0x8CD5;

void load_perspective(float fovy_deg, float aspect, float znear, float zfar) {
    const float f = 1.0f / std::tan(fovy_deg * 0.5f * 3.14159265f / 180.0f);
    float m[16] = {};
    m[0] = f / aspect;
    m[5] = f;
    m[10] = (zfar + znear) / (znear - zfar);
    m[11] = -1.0f;
    m[14] = (2.0f * zfar * znear) / (znear - zfar);
    glLoadMatrixf(m);
}

void load_lookat(float ex, float ey, float ez, float cx, float cy, float cz, float ux, float uy, float uz) {
    float fx = cx - ex, fy = cy - ey, fz = cz - ez;
    float fl = std::sqrt(fx * fx + fy * fy + fz * fz);
    if (fl > 1e-6f) { fx /= fl; fy /= fl; fz /= fl; }

    float sx = fy * uz - fz * uy;
    float sy = fz * ux - fx * uz;
    float sz = fx * uy - fy * ux;
    float sl = std::sqrt(sx * sx + sy * sy + sz * sz);
    if (sl > 1e-6f) { sx /= sl; sy /= sl; sz /= sl; }

    const float tux = sy * fz - sz * fy;
    const float tuy = sz * fx - sx * fz;
    const float tuz = sx * fy - sy * fx;

    float m[16] = {
        sx,  tux, -fx, 0,
        sy,  tuy, -fy, 0,
        sz,  tuz, -fz, 0,
        0,   0,   0,   1
    };
    glLoadMatrixf(m);
    glTranslatef(-ex, -ey, -ez);
}

} // namespace

ModelRenderer3D::~ModelRenderer3D() {
    shutdown();
}

bool ModelRenderer3D::init(const NdsRom& rom, std::string* err) {
    if (initialized_) return true;

    p_glGenFramebuffers = reinterpret_cast<PFNGLGENFRAMEBUFFERSPROC>(SDL_GL_GetProcAddress("glGenFramebuffers"));
    p_glDeleteFramebuffers = reinterpret_cast<PFNGLDELETEFRAMEBUFFERSPROC>(SDL_GL_GetProcAddress("glDeleteFramebuffers"));
    p_glBindFramebuffer = reinterpret_cast<PFNGLBINDFRAMEBUFFERPROC>(SDL_GL_GetProcAddress("glBindFramebuffer"));
    p_glFramebufferTexture2D = reinterpret_cast<PFNGLFRAMEBUFFERTEXTURE2DPROC>(SDL_GL_GetProcAddress("glFramebufferTexture2D"));
    p_glGenRenderbuffers = reinterpret_cast<PFNGLGENRENDERBUFFERSPROC>(SDL_GL_GetProcAddress("glGenRenderbuffers"));
    p_glDeleteRenderbuffers = reinterpret_cast<PFNGLDELETERENDERBUFFERSPROC>(SDL_GL_GetProcAddress("glDeleteRenderbuffers"));
    p_glBindRenderbuffer = reinterpret_cast<PFNGLBINDRENDERBUFFERPROC>(SDL_GL_GetProcAddress("glBindRenderbuffer"));
    p_glRenderbufferStorage = reinterpret_cast<PFNGLRENDERBUFFERSTORAGEPROC>(SDL_GL_GetProcAddress("glRenderbufferStorage"));
    p_glFramebufferRenderbuffer = reinterpret_cast<PFNGLFRAMEBUFFERRENDERBUFFERPROC>(SDL_GL_GetProcAddress("glFramebufferRenderbuffer"));
    p_glCheckFramebufferStatus = reinterpret_cast<PFNGLCHECKFRAMEBUFFERSTATUSPROC>(SDL_GL_GetProcAddress("glCheckFramebufferStatus"));
    p_glUseProgram = reinterpret_cast<PFNGLUSEPROGRAMPROC>(SDL_GL_GetProcAddress("glUseProgram"));

    if (!p_glGenFramebuffers || !p_glBindFramebuffer || !p_glFramebufferTexture2D ||
        !p_glGenRenderbuffers || !p_glBindRenderbuffer || !p_glRenderbufferStorage ||
        !p_glFramebufferRenderbuffer || !p_glCheckFramebufferStatus) {
        if (err) *err = "OpenGL FBO extensions unavailable";
        return false;
    }

    std::vector<uint8_t> pal_raw;
    if (rom.read_file("Sprites/KingFaction.NCLR", pal_raw) && parse_nclr(pal_raw, faction_pal_)) {
        has_faction_pal_ = true;
    }

    initialized_ = true;
    return true;
}

void ModelRenderer3D::shutdown() {
    if (color_tex_ != 0) { glDeleteTextures(1, &color_tex_); color_tex_ = 0; }
    if (depth_rbo_ != 0 && p_glDeleteRenderbuffers) { p_glDeleteRenderbuffers(1, &depth_rbo_); depth_rbo_ = 0; }
    if (fbo_ != 0 && p_glDeleteFramebuffers) { p_glDeleteFramebuffers(1, &fbo_); fbo_ = 0; }
    fbo_w_ = fbo_h_ = 0;

    if (icon_depth_rbo_ != 0 && p_glDeleteRenderbuffers) { p_glDeleteRenderbuffers(1, &icon_depth_rbo_); icon_depth_rbo_ = 0; }
    if (icon_fbo_ != 0 && p_glDeleteFramebuffers) { p_glDeleteFramebuffers(1, &icon_fbo_); icon_fbo_ = 0; }
    icon_fbo_size_ = 0;

    for (auto& kv : models_) {
        for (auto& tkv : kv.second.gl_textures_by_subpal) {
            for (GLuint t : tkv.second) {
                if (t != 0) glDeleteTextures(1, &t);
            }
        }
    }
    models_.clear();

    for (auto& kv : map_icons_) {
        if (kv.second.tex != 0) glDeleteTextures(1, &kv.second.tex);
    }
    map_icons_.clear();
    initialized_ = false;
}

bool ModelRenderer3D::ensure_fbo(int w, int h) {
    if (!initialized_ || w <= 0 || h <= 0) return false;
    if (fbo_ != 0 && fbo_w_ == w && fbo_h_ == h) return true;

    if (color_tex_ != 0) glDeleteTextures(1, &color_tex_);
    if (depth_rbo_ != 0) p_glDeleteRenderbuffers(1, &depth_rbo_);
    if (fbo_ == 0) p_glGenFramebuffers(1, &fbo_);

    glGenTextures(1, &color_tex_);
    glBindTexture(GL_TEXTURE_2D, color_tex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);

    p_glGenRenderbuffers(1, &depth_rbo_);
    p_glBindRenderbuffer(kGL_RENDERBUFFER, depth_rbo_);
    p_glRenderbufferStorage(kGL_RENDERBUFFER, kGL_DEPTH_COMPONENT24, w, h);
    p_glBindRenderbuffer(kGL_RENDERBUFFER, 0);

    p_glBindFramebuffer(kGL_FRAMEBUFFER, fbo_);
    p_glFramebufferTexture2D(kGL_FRAMEBUFFER, kGL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_tex_, 0);
    p_glFramebufferRenderbuffer(kGL_FRAMEBUFFER, kGL_DEPTH_ATTACHMENT, kGL_RENDERBUFFER, depth_rbo_);
    const bool ok = (p_glCheckFramebufferStatus(kGL_FRAMEBUFFER) == kGL_FRAMEBUFFER_COMPLETE);
    p_glBindFramebuffer(kGL_FRAMEBUFFER, 0);

    fbo_w_ = w;
    fbo_h_ = h;
    return ok;
}

bool ModelRenderer3D::ensure_icon_fbo(int size) {
    if (!initialized_ || size <= 0) return false;
    if (icon_fbo_ != 0 && icon_fbo_size_ == size) return true;

    if (icon_depth_rbo_ != 0) p_glDeleteRenderbuffers(1, &icon_depth_rbo_);
    if (icon_fbo_ == 0) p_glGenFramebuffers(1, &icon_fbo_);

    p_glGenRenderbuffers(1, &icon_depth_rbo_);
    p_glBindRenderbuffer(kGL_RENDERBUFFER, icon_depth_rbo_);
    p_glRenderbufferStorage(kGL_RENDERBUFFER, kGL_DEPTH_COMPONENT24, size, size);
    p_glBindRenderbuffer(kGL_RENDERBUFFER, 0);

    icon_fbo_size_ = size;
    return true;
}

UploadedNsbmd* ModelRenderer3D::get_model(const NdsRom& rom, const std::string& nitro_path) {
    auto it = models_.find(nitro_path);
    if (it != models_.end()) {
        return (it->second.model.total_triangles() > 0) ? &it->second : nullptr;
    }

    UploadedNsbmd up;
    if (!load_nsbmd_from_rom(rom, nitro_path, up.model)) {
        models_.emplace(nitro_path, std::move(up)); // negative cache
        return nullptr;
    }

    // Auto-load companion .nsbca skeletal animation if present
    if (nitro_path.size() > 6) {
        std::string anim_path = nitro_path.substr(0, nitro_path.size() - 6) + ".nsbca";
        if (load_nsbca_from_rom(rom, anim_path, up.anim)) {
            up.has_anim = true;

            auto compute_range_bounds = [&](int f_start, int f_end, float out_c[3], float& out_r) {
                float minv[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
                float maxv[3] = {-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max()};
                bool has_v = false;
                const int span = std::max(1, f_end - f_start + 1);
                const int step = std::max(1, span / 12);
                auto accum_frame = [&](int f) {
                    up.anim.evaluate_frame(f, up.model.rig.node_local_base, scratch_locals_);
                    if (!evaluate_nsbmd_pose(up.model, scratch_locals_, scratch_meshes_)) return;
                    for (const auto& mesh : scratch_meshes_) {
                        for (const auto& v : mesh.triangles) {
                            has_v = true;
                            minv[0] = std::min(minv[0], v.x); maxv[0] = std::max(maxv[0], v.x);
                            minv[1] = std::min(minv[1], v.y); maxv[1] = std::max(maxv[1], v.y);
                            minv[2] = std::min(minv[2], v.z); maxv[2] = std::max(maxv[2], v.z);
                        }
                    }
                };
                for (int f = f_start; f <= f_end; f += step) accum_frame(f);
                accum_frame(f_end);

                if (has_v) {
                    for (int i = 0; i < 3; ++i) out_c[i] = (minv[i] + maxv[i]) * 0.5f;
                    const float dx = maxv[0] - minv[0];
                    const float dy = maxv[1] - minv[1];
                    const float dz = maxv[2] - minv[2];
                    out_r = std::max(0.1f, 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz));
                } else {
                    for (int i = 0; i < 3; ++i) out_c[i] = up.model.center[i];
                    out_r = up.model.radius;
                }
            };

            const int max_f = std::max(0, up.anim.num_frames - 1);
            compute_range_bounds(0, max_f, up.anim_center, up.anim_radius);
            compute_range_bounds(up.anim.idle_start, up.anim.idle_end, up.idle_center, up.idle_radius);
        }
    }

    auto [ins, _] = models_.emplace(nitro_path, std::move(up));
    return &ins->second;
}

const std::vector<GLuint>& ModelRenderer3D::get_or_upload_team_textures(UploadedNsbmd& m, int team_subpalette) {
    team_subpalette = std::clamp(team_subpalette, 0, 15);
    auto it = m.gl_textures_by_subpal.find(team_subpalette);
    if (it != m.gl_textures_by_subpal.end()) return it->second;

    const size_t pal_base = static_cast<size_t>(team_subpalette) * 16;
    const bool can_recolor = has_faction_pal_ && (pal_base + 15 <= faction_pal_.colors.size());

    std::vector<GLuint> tids(m.model.textures.size(), 0);
    for (size_t i = 0; i < m.model.textures.size(); ++i) {
        const auto& t = m.model.textures[i];
        std::vector<uint8_t> rgba = t.rgba;
        if (can_recolor && t.team_shade.size() * 4 == rgba.size()) {
            const RGBA8 c1 = faction_pal_.colors[pal_base + 12];
            const RGBA8 c2 = faction_pal_.colors[pal_base + 13];
            const RGBA8 c3 = faction_pal_.colors[pal_base + 14];
            for (size_t p = 0; p < t.team_shade.size(); ++p) {
                const uint8_t sh = t.team_shade[p];
                if (sh == 1) {
                    rgba[p * 4 + 0] = c1.r; rgba[p * 4 + 1] = c1.g; rgba[p * 4 + 2] = c1.b;
                } else if (sh == 2) {
                    rgba[p * 4 + 0] = c2.r; rgba[p * 4 + 1] = c2.g; rgba[p * 4 + 2] = c2.b;
                } else if (sh == 3) {
                    rgba[p * 4 + 0] = c3.r; rgba[p * 4 + 1] = c3.g; rgba[p * 4 + 2] = c3.b;
                }
            }
        }

        GLuint tid = 0;
        glGenTextures(1, &tid);
        glBindTexture(GL_TEXTURE_2D, tid);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, t.repeat_s ? GL_REPEAT : GL_CLAMP);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, t.repeat_t ? GL_REPEAT : GL_CLAMP);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, t.width, t.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        tids[i] = tid;
    }

    auto [ins, _] = m.gl_textures_by_subpal.emplace(team_subpalette, std::move(tids));
    return ins->second;
}

void ModelRenderer3D::render_into_bound_fbo(UploadedNsbmd& m, int w, int h,
                                            float yaw_deg, float pitch_deg, float dist_mult,
                                            bool wireframe, bool lighting, bool transparent_bg,
                                            int team_subpalette, int anim_frame,
                                            bool ds_ortho_map_mode) {
    if (p_glUseProgram) p_glUseProgram(0); // Ensure fixed-function pipeline is active (not ImGui's shader)
    const auto& gl_textures = get_or_upload_team_textures(m, team_subpalette);

    const std::vector<NsbmdMesh>* meshes_to_draw = &m.model.meshes;
    if (anim_frame >= 0 && m.has_anim) {
        m.anim.evaluate_frame(anim_frame, m.model.rig.node_local_base, scratch_locals_);
        if (evaluate_nsbmd_pose(m.model, scratch_locals_, scratch_meshes_)) {
            meshes_to_draw = &scratch_meshes_;
        }
    }

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glViewport(0, 0, w, h);
    if (transparent_bg) {
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    } else {
        glClearColor(0.14f, 0.16f, 0.20f, 1.0f);
    }
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(GL_GREATER, 0.1f);
    glPolygonMode(GL_FRONT_AND_BACK, wireframe ? GL_LINE : GL_FILL);

    const bool use_anim_bounds = (anim_frame >= 0 && m.has_anim);
    const float* ctr = use_anim_bounds ? (ds_ortho_map_mode ? m.idle_center : m.anim_center) : m.model.center;
    const float rad = std::max(0.2f, use_anim_bounds ? (ds_ortho_map_mode ? m.idle_radius : m.anim_radius) : m.model.radius);

    auto draw_meshes = [&](bool textured) {
        for (const auto& mesh : *meshes_to_draw) {
            if (mesh.triangles.empty()) continue;
            if (textured && !wireframe && mesh.texture_index >= 0 &&
                mesh.texture_index < static_cast<int>(gl_textures.size()) &&
                gl_textures[static_cast<size_t>(mesh.texture_index)] != 0) {
                glEnable(GL_TEXTURE_2D);
                glBindTexture(GL_TEXTURE_2D, gl_textures[static_cast<size_t>(mesh.texture_index)]);
            } else {
                glDisable(GL_TEXTURE_2D);
            }

            glBegin(GL_TRIANGLES);
            for (const auto& v : mesh.triangles) {
                glNormal3f(v.nx, v.ny, v.nz);
                glTexCoord2f(v.u, v.v);
                glVertex3f(v.x, v.y, v.z);
            }
            glEnd();
        }
    };

    const float yaw = yaw_deg * 3.14159265f / 180.0f;
    const float pitch = std::clamp(pitch_deg, -85.0f, 85.0f) * 3.14159265f / 180.0f;

    if (ds_ortho_map_mode) {
        // Exact Nintendo DS map rendering (verified from ARM9 FUN_0203b3ac & FUN_0203cfc4):
        // Fixed 45-degree pitch orthographic camera looking from South (+Z) at 1:1 DS pixel scale,
        // rotating the MODEL around Y (glRotatef(yaw_deg, 0, 1, 0)) so its +Z nose points strictly
        // along the unit's movement direction (matching MTX_RotY33 -> MTX_RotX33) and world lighting
        // stays consistent across all 8 facings.
        const float half = std::max(static_cast<float>(w) * 0.5f, rad + 4.0f);
        const float px_world = (half * 2.0f) / static_cast<float>(std::max(1, w));
        const float dist = half * 2.0f;
        const float ex = ctr[0];
        const float ey = ctr[1] + dist * std::sin(pitch);
        const float ez = ctr[2] + dist * std::cos(pitch);

        glMatrixMode(GL_MODELVIEW);
        glPushMatrix();
        load_lookat(ex, ey, ez, ctr[0], ctr[1], ctr[2], 0.0f, 1.0f, 0.0f);
        // Set world-space light before rotating the model so light direction stays fixed like DS
        if (lighting) {
            glEnable(GL_LIGHTING);
            glEnable(GL_LIGHT0);
            glEnable(GL_COLOR_MATERIAL);
            glEnable(GL_NORMALIZE);
            glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, GL_TRUE);
            const float lpos[4] = {0.4f, 1.0f, 0.6f, 0.0f};
            const float lamb[4] = {0.68f, 0.68f, 0.70f, 1.0f};
            const float ldiff[4] = {0.58f, 0.58f, 0.56f, 1.0f};
            glLightfv(GL_LIGHT0, GL_POSITION, lpos);
            glLightfv(GL_LIGHT0, GL_AMBIENT, lamb);
            glLightfv(GL_LIGHT0, GL_DIFFUSE, ldiff);
        }
        glTranslatef(ctr[0], ctr[1], ctr[2]);
        glRotatef(yaw_deg, 0.0f, 1.0f, 0.0f);
        glTranslatef(-ctr[0], -ctr[1], -ctr[2]);

        // Pass 1: 1-pixel black DS Edge Marking border (4 cardinal pixel offsets, zero readback!)
        glMatrixMode(GL_PROJECTION);
        glPushMatrix();
        glDisable(GL_LIGHTING);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glColor4f(0.0f, 0.0f, 0.0f, 1.0f);
        constexpr float kOffsets[4][2] = {{-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f}};
        for (const auto& off : kOffsets) {
            glLoadIdentity();
            glOrtho(-half - off[0] * px_world, half - off[0] * px_world,
                    -half - off[1] * px_world, half - off[1] * px_world,
                    -512.0, 512.0);
            draw_meshes(false);
        }

        // Pass 2: Full-color lit 3D model centered on top
        glLoadIdentity();
        glOrtho(-half, half, -half, half, -512.0, 512.0);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        if (lighting) {
            glEnable(GL_LIGHTING);
        }
        glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
        draw_meshes(true);

        glBindTexture(GL_TEXTURE_2D, 0);
        glMatrixMode(GL_MODELVIEW);
        glPopMatrix();
        glMatrixMode(GL_PROJECTION);
        glPopMatrix();
        glPopAttrib();
        return;
    }

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    const float aspect = static_cast<float>(w) / static_cast<float>(std::max(1, h));
    load_perspective(38.0f, aspect, rad * 0.05f, rad * 50.0f);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    const float dist = rad * std::clamp(dist_mult, 1.2f, 8.0f);
    const float ex = ctr[0] + dist * std::cos(pitch) * std::sin(yaw);
    const float ey = ctr[1] + dist * std::sin(pitch);
    const float ez = ctr[2] + dist * std::cos(pitch) * std::cos(yaw);
    load_lookat(ex, ey, ez, ctr[0], ctr[1], ctr[2], 0.0f, 1.0f, 0.0f);

    if (lighting && !wireframe) {
        glEnable(GL_LIGHTING);
        glEnable(GL_LIGHT0);
        glEnable(GL_COLOR_MATERIAL);
        glEnable(GL_NORMALIZE);
        glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, GL_TRUE);
        const float lpos[4] = {0.4f, 1.0f, 0.6f, 0.0f};
        const float lamb[4] = {0.65f, 0.65f, 0.68f, 1.0f};
        const float ldiff[4] = {0.60f, 0.60f, 0.58f, 1.0f};
        glLightfv(GL_LIGHT0, GL_POSITION, lpos);
        glLightfv(GL_LIGHT0, GL_AMBIENT, lamb);
        glLightfv(GL_LIGHT0, GL_DIFFUSE, ldiff);
    } else {
        glDisable(GL_LIGHTING);
    }

    glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    draw_meshes(true);

    glBindTexture(GL_TEXTURE_2D, 0);
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();
}

GLuint ModelRenderer3D::render_preview(UploadedNsbmd& m, int w, int h,
                                       float yaw_deg, float pitch_deg, float dist_mult,
                                       bool wireframe, bool lighting, bool transparent_bg,
                                       int team_subpalette, int anim_frame) {
    if (!ensure_fbo(w, h)) return 0;
    p_glBindFramebuffer(kGL_FRAMEBUFFER, fbo_);
    render_into_bound_fbo(m, w, h, yaw_deg, pitch_deg, dist_mult, wireframe, lighting, transparent_bg, team_subpalette, anim_frame);
    p_glBindFramebuffer(kGL_FRAMEBUFFER, 0);
    return color_tex_;
}

GLuint ModelRenderer3D::get_map_icon_texture(const NdsRom& rom, const std::string& asset_base_path,
                                             int team_subpalette, float anim_time_sec, bool animate,
                                             float* out_draw_px,
                                             float yaw_deg, bool moving) {
    if (!initialized_) return 0;
    team_subpalette = std::clamp(team_subpalette, 0, 15);
    // Quantize yaw to 8 directions (45 deg steps) so moving 3D units share cached FBO icons cleanly
    const int yaw_bucket = (static_cast<int>(std::floor((yaw_deg + 22.5f) / 45.0f)) % 8 + 8) % 8;
    const float render_yaw = (std::fabs(yaw_deg - 35.0f) < 0.01f && !moving)
                                 ? 35.0f
                                 : static_cast<float>(yaw_bucket) * 45.0f;
    const std::string key = asset_base_path + "#" + std::to_string(team_subpalette) +
                            "#y" + std::to_string(yaw_bucket) + (moving ? "#m" : "#i");

    const std::string path = asset_base_path + ".nsbmd";
    UploadedNsbmd* up = get_model(rom, path);
    if (!up) {
        map_icons_[key] = CachedMapIcon{};
        return 0;
    }

    // Exact Nintendo DS 1:1 orthographic pixel scale (verified from ARM9 FUN_0203b3ac G3_OrthoW):
    // 128x128 DS-pixel canvas where 1.0 world unit = 1.0 exact DS pixel (matches 24x24 minifigs & 48x48 buildings!).
    constexpr int kIconSize = 128;
    if (out_draw_px) {
        const float world_r = up->has_anim ? up->idle_radius : up->model.radius;
        const float half = std::max(static_cast<float>(kIconSize) * 0.5f, world_r + 4.0f);
        *out_draw_px = half * 2.0f;
    }

    int target_frame = -1;
    if (up->has_anim) {
        int c_start = up->anim.idle_start;
        int c_end = up->anim.idle_end;
        int c_div = up->anim.idle_divisor;
        if (moving) {
            for (const auto& c : up->anim.clips) {
                if (c.name == "Move" && c.frame_count() > 1) {
                    c_start = c.start_frame;
                    c_end = c.end_frame;
                    c_div = c.frame_divisor;
                    break;
                }
            }
        }
        const int len = std::max(1, c_end - c_start + 1);
        if (animate && len > 1) {
            const float fps = 30.0f / static_cast<float>(std::max(1, c_div));
            const int step = static_cast<int>(anim_time_sec * fps);
            target_frame = c_start + (step % len);
        } else {
            target_frame = c_start;
        }
    }

    auto& entry = map_icons_[key];
    if (entry.tex != 0 && entry.last_frame == target_frame) {
        return entry.tex;
    }

    if (!ensure_icon_fbo(kIconSize)) return entry.tex;

    if (entry.tex == 0) {
        glGenTextures(1, &entry.tex);
        glBindTexture(GL_TEXTURE_2D, entry.tex);
        // GL_NEAREST matches the crisp pixel-art look of 2D DS sprites and 1px black edge marking!
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kIconSize, kIconSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    p_glBindFramebuffer(kGL_FRAMEBUFFER, icon_fbo_);
    p_glFramebufferTexture2D(kGL_FRAMEBUFFER, kGL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, entry.tex, 0);
    p_glFramebufferRenderbuffer(kGL_FRAMEBUFFER, kGL_DEPTH_ATTACHMENT, kGL_RENDERBUFFER, icon_depth_rbo_);

    if (p_glCheckFramebufferStatus(kGL_FRAMEBUFFER) == kGL_FRAMEBUFFER_COMPLETE) {
        // Exact 45-degree pitch from ARM9 FUN_0203cfc4 (0xB50 = sin/cos 45 deg)
        render_into_bound_fbo(*up, kIconSize, kIconSize, render_yaw, 45.0f, 1.0f, false, true, true, team_subpalette, target_frame, true);
        entry.last_frame = target_frame;
    }

    p_glBindFramebuffer(kGL_FRAMEBUFFER, 0);
    return entry.tex;
}

GLuint ModelRenderer3D::get_entity_map_icon_texture(const NdsRom& rom, uint32_t entity_id,
                                                    const std::string& asset_base_path,
                                                    int team_subpalette, int target_frame,
                                                    float yaw_deg, float* out_draw_px) {
    if (!initialized_) return 0;
    team_subpalette = std::clamp(team_subpalette, 0, 15);
    // Quantize smooth yaw to 2-degree increments so smooth turning looks fluid while idle units never re-render
    const float q_yaw = std::round(yaw_deg * 0.5f) * 2.0f;
    const std::string key = "@ent#" + std::to_string(entity_id) + "#" + asset_base_path + "#" + std::to_string(team_subpalette);

    const std::string path = asset_base_path + ".nsbmd";
    UploadedNsbmd* up = get_model(rom, path);
    if (!up) {
        map_icons_[key] = CachedMapIcon{};
        return 0;
    }

    constexpr int kIconSize = 128;
    if (out_draw_px) {
        const float world_r = up->has_anim ? up->idle_radius : up->model.radius;
        const float half = std::max(static_cast<float>(kIconSize) * 0.5f, world_r + 4.0f);
        *out_draw_px = half * 2.0f;
    }

    const int frame = up->has_anim ? std::clamp(target_frame, 0, std::max(0, up->anim.num_frames - 1)) : -1;
    auto& entry = map_icons_[key];
    if (entry.tex != 0 && entry.last_frame == frame && std::fabs(entry.last_yaw - q_yaw) < 0.01f) {
        return entry.tex;
    }

    if (!ensure_icon_fbo(kIconSize)) return entry.tex;

    if (entry.tex == 0) {
        glGenTextures(1, &entry.tex);
        glBindTexture(GL_TEXTURE_2D, entry.tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kIconSize, kIconSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    p_glBindFramebuffer(kGL_FRAMEBUFFER, icon_fbo_);
    p_glFramebufferTexture2D(kGL_FRAMEBUFFER, kGL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, entry.tex, 0);
    p_glFramebufferRenderbuffer(kGL_FRAMEBUFFER, kGL_DEPTH_ATTACHMENT, kGL_RENDERBUFFER, icon_depth_rbo_);

    if (p_glCheckFramebufferStatus(kGL_FRAMEBUFFER) == kGL_FRAMEBUFFER_COMPLETE) {
        render_into_bound_fbo(*up, kIconSize, kIconSize, q_yaw, 45.0f, 1.0f, false, true, true, team_subpalette, frame, true);
        entry.last_frame = frame;
        entry.last_yaw = q_yaw;
    }

    p_glBindFramebuffer(kGL_FRAMEBUFFER, 0);
    return entry.tex;
}

} // namespace lb
