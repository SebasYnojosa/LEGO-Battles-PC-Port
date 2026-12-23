#include "gfx/model_renderer.hpp"

#include <SDL.h>

#include <algorithm>
#include <cmath>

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

bool ModelRenderer3D::init(std::string* err) {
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

    initialized_ = true;
    return true;
}

void ModelRenderer3D::shutdown() {
    if (color_tex_ != 0) { glDeleteTextures(1, &color_tex_); color_tex_ = 0; }
    if (depth_rbo_ != 0 && p_glDeleteRenderbuffers) { p_glDeleteRenderbuffers(1, &depth_rbo_); depth_rbo_ = 0; }
    if (fbo_ != 0 && p_glDeleteFramebuffers) { p_glDeleteFramebuffers(1, &fbo_); fbo_ = 0; }
    fbo_w_ = fbo_h_ = 0;

    for (auto& kv : models_) {
        for (GLuint t : kv.second.gl_textures) {
            if (t != 0) glDeleteTextures(1, &t);
        }
    }
    models_.clear();

    for (auto& kv : map_icons_) {
        if (kv.second != 0) glDeleteTextures(1, &kv.second);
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

const UploadedNsbmd* ModelRenderer3D::get_model(const NdsRom& rom, const std::string& nitro_path) {
    auto it = models_.find(nitro_path);
    if (it != models_.end()) {
        return (it->second.model.total_triangles() > 0) ? &it->second : nullptr;
    }

    UploadedNsbmd up;
    if (!load_nsbmd_from_rom(rom, nitro_path, up.model)) {
        models_.emplace(nitro_path, std::move(up)); // negative cache
        return nullptr;
    }

    up.gl_textures.resize(up.model.textures.size(), 0);
    for (size_t i = 0; i < up.model.textures.size(); ++i) {
        const auto& t = up.model.textures[i];
        GLuint tid = 0;
        glGenTextures(1, &tid);
        glBindTexture(GL_TEXTURE_2D, tid);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, t.repeat_s ? GL_REPEAT : GL_CLAMP);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, t.repeat_t ? GL_REPEAT : GL_CLAMP);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, t.width, t.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, t.rgba.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        up.gl_textures[i] = tid;
    }

    auto [ins, _] = models_.emplace(nitro_path, std::move(up));
    return &ins->second;
}

void ModelRenderer3D::render_into_bound_fbo(const UploadedNsbmd& m, int w, int h,
                                            float yaw_deg, float pitch_deg, float dist_mult,
                                            bool wireframe, bool lighting, bool transparent_bg) {
    if (p_glUseProgram) p_glUseProgram(0); // Ensure fixed-function pipeline is active (not ImGui's shader)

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

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    const float aspect = static_cast<float>(w) / static_cast<float>(std::max(1, h));
    const float rad = std::max(0.2f, m.model.radius);
    load_perspective(38.0f, aspect, rad * 0.05f, rad * 50.0f);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    const float yaw = yaw_deg * 3.14159265f / 180.0f;
    const float pitch = std::clamp(pitch_deg, -85.0f, 85.0f) * 3.14159265f / 180.0f;
    const float dist = rad * std::clamp(dist_mult, 1.2f, 8.0f);
    const float ex = m.model.center[0] + dist * std::cos(pitch) * std::sin(yaw);
    const float ey = m.model.center[1] + dist * std::sin(pitch);
    const float ez = m.model.center[2] + dist * std::cos(pitch) * std::cos(yaw);
    load_lookat(ex, ey, ez, m.model.center[0], m.model.center[1], m.model.center[2], 0.0f, 1.0f, 0.0f);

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
    for (const auto& mesh : m.model.meshes) {
        if (mesh.triangles.empty()) continue;
        if (!wireframe && mesh.texture_index >= 0 &&
            mesh.texture_index < static_cast<int>(m.gl_textures.size()) &&
            m.gl_textures[static_cast<size_t>(mesh.texture_index)] != 0) {
            glEnable(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, m.gl_textures[static_cast<size_t>(mesh.texture_index)]);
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

    glBindTexture(GL_TEXTURE_2D, 0);
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();
}

GLuint ModelRenderer3D::render_preview(const UploadedNsbmd& m, int w, int h,
                                       float yaw_deg, float pitch_deg, float dist_mult,
                                       bool wireframe, bool lighting, bool transparent_bg) {
    if (!ensure_fbo(w, h)) return 0;
    p_glBindFramebuffer(kGL_FRAMEBUFFER, fbo_);
    render_into_bound_fbo(m, w, h, yaw_deg, pitch_deg, dist_mult, wireframe, lighting, transparent_bg);
    p_glBindFramebuffer(kGL_FRAMEBUFFER, 0);
    return color_tex_;
}

GLuint ModelRenderer3D::get_map_icon_texture(const NdsRom& rom, const std::string& asset_base_path) {
    auto it = map_icons_.find(asset_base_path);
    if (it != map_icons_.end()) return it->second;

    if (!initialized_) return 0;
    const std::string path = asset_base_path + ".nsbmd";
    const UploadedNsbmd* up = get_model(rom, path);
    if (!up) {
        map_icons_[asset_base_path] = 0;
        return 0;
    }

    // Bake a dedicated 128x128 transparent isometric icon texture once per 3D unit type
    constexpr int kIconSize = 128;
    GLuint icon_tex = 0;
    glGenTextures(1, &icon_tex);
    glBindTexture(GL_TEXTURE_2D, icon_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kIconSize, kIconSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);

    GLuint tmp_fbo = 0, tmp_depth = 0;
    p_glGenFramebuffers(1, &tmp_fbo);
    p_glGenRenderbuffers(1, &tmp_depth);
    p_glBindRenderbuffer(kGL_RENDERBUFFER, tmp_depth);
    p_glRenderbufferStorage(kGL_RENDERBUFFER, kGL_DEPTH_COMPONENT24, kIconSize, kIconSize);
    p_glBindFramebuffer(kGL_FRAMEBUFFER, tmp_fbo);
    p_glFramebufferTexture2D(kGL_FRAMEBUFFER, kGL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, icon_tex, 0);
    p_glFramebufferRenderbuffer(kGL_FRAMEBUFFER, kGL_DEPTH_ATTACHMENT, kGL_RENDERBUFFER, tmp_depth);

    if (p_glCheckFramebufferStatus(kGL_FRAMEBUFFER) == kGL_FRAMEBUFFER_COMPLETE) {
        render_into_bound_fbo(*up, kIconSize, kIconSize, 35.0f, 34.0f, 2.85f, false, true, true);
    }

    p_glBindFramebuffer(kGL_FRAMEBUFFER, 0);
    p_glDeleteRenderbuffers(1, &tmp_depth);
    p_glDeleteFramebuffers(1, &tmp_fbo);

    map_icons_[asset_base_path] = icon_tex;
    return icon_tex;
}

} // namespace lb
