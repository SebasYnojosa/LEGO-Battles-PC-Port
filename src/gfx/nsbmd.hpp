#pragma once

#include "core/nds_rom.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace lb {

// Nintendo DS GX row-major 4x4 matrix (row-vector convention: v_out = v_in * M).
struct RowMat4 {
    float m[4][4] = {
        {1, 0, 0, 0},
        {0, 1, 0, 0},
        {0, 0, 1, 0},
        {0, 0, 0, 1}
    };

    static RowMat4 identity() { return RowMat4{}; }

    static RowMat4 mul(const RowMat4& a, const RowMat4& b) {
        RowMat4 r{};
        for (int row = 0; row < 4; ++row) {
            for (int col = 0; col < 4; ++col) {
                r.m[row][col] =
                    a.m[row][0] * b.m[0][col] +
                    a.m[row][1] * b.m[1][col] +
                    a.m[row][2] * b.m[2][col] +
                    a.m[row][3] * b.m[3][col];
            }
        }
        return r;
    }

    static RowMat4 scale(float sx, float sy, float sz) {
        RowMat4 r{};
        r.m[0][0] = sx;
        r.m[1][1] = sy;
        r.m[2][2] = sz;
        return r;
    }

    static RowMat4 translate(float tx, float ty, float tz) {
        RowMat4 r{};
        r.m[3][0] = tx;
        r.m[3][1] = ty;
        r.m[3][2] = tz;
        return r;
    }

    void transform_point(float ix, float iy, float iz, float& ox, float& oy, float& oz) const {
        ox = ix * m[0][0] + iy * m[1][0] + iz * m[2][0] + m[3][0];
        oy = ix * m[0][1] + iy * m[1][1] + iz * m[2][1] + m[3][1];
        oz = ix * m[0][2] + iy * m[1][2] + iz * m[2][2] + m[3][2];
    }

    void transform_normal(float ix, float iy, float iz, float& ox, float& oy, float& oz) const {
        ox = ix * m[0][0] + iy * m[1][0] + iz * m[2][0];
        oy = ix * m[0][1] + iy * m[1][1] + iz * m[2][1];
        oz = ix * m[0][2] + iy * m[1][2] + iz * m[2][2];
        const float len = std::sqrt(ox * ox + oy * oy + oz * oz);
        if (len > 1e-6f) {
            ox /= len;
            oy /= len;
            oz /= len;
        }
    }
};

struct NsbmdVertex {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float nx = 0.0f, ny = 1.0f, nz = 0.0f;
    float u = 0.0f, v = 0.0f;
};

struct NsbmdTexture {
    std::string name;
    int width = 0;
    int height = 0;
    bool repeat_s = true;
    bool repeat_t = true;
    std::vector<uint8_t> rgba;
    // Per-pixel team color shade tag (0 = fixed color, 1/2/3 = light/mid/dark team shade matching KingFaction.NCLR [12..14])
    std::vector<uint8_t> team_shade;
};

struct NsbmdMesh {
    std::string material_name;
    int texture_index = -1; // Index into NsbmdModel::textures
    std::vector<NsbmdVertex> triangles; // 3 vertices per triangle
};

struct NsbmdShapeSlice {
    size_t dl_off = 0;
    size_t dl_size = 0;
};

struct NsbmdMatUvInfo {
    std::string name;
    int texture_index = -1;
    float inv_tw = 1.0f;
    float inv_th = 1.0f;
};

// Retained skeleton & GX display-list bytecode for fast real-time NSBCA pose evaluation
struct NsbmdRig {
    std::vector<uint8_t> raw_bmd0;
    size_t sbc_begin = 0;
    size_t sbc_end = 0;
    float pos_scale = 1.0f;
    float inv_pos_scale = 1.0f;
    std::vector<RowMat4> node_local_base;
    std::vector<RowMat4> inv_bind;
    std::vector<NsbmdShapeSlice> shapes;
    std::vector<NsbmdMatUvInfo> mat_uvs;
};

struct NsbmdModel {
    std::string nitro_path;
    std::string model_name;
    std::vector<NsbmdTexture> textures;
    std::vector<NsbmdMesh> meshes;
    NsbmdRig rig;

    float bbox_min[3] = {0.0f, 0.0f, 0.0f};
    float bbox_max[3] = {0.0f, 0.0f, 0.0f};
    float center[3] = {0.0f, 0.0f, 0.0f};
    float radius = 1.0f;

    size_t total_triangles() const {
        size_t total = 0;
        for (const auto& m : meshes) total += m.triangles.size() / 3;
        return total;
    }
};

bool load_nsbmd_from_rom(const NdsRom& rom, const std::string& nitro_path, NsbmdModel& out, std::string* err = nullptr);

// Re-evaluate all skinned/rigid triangles of `model` for custom per-node local transforms (from NSBCA).
bool evaluate_nsbmd_pose(const NsbmdModel& model,
                         const std::vector<RowMat4>& node_locals,
                         std::vector<NsbmdMesh>& out_meshes);

} // namespace lb
