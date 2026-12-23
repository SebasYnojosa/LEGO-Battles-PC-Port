#pragma once

#include "core/nds_rom.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace lb {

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
};

struct NsbmdMesh {
    std::string material_name;
    int texture_index = -1; // Index into NsbmdModel::textures
    std::vector<NsbmdVertex> triangles; // 3 vertices per triangle
};

struct NsbmdModel {
    std::string nitro_path;
    std::string model_name;
    std::vector<NsbmdTexture> textures;
    std::vector<NsbmdMesh> meshes;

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

} // namespace lb
