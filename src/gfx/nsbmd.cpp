#include "gfx/nsbmd.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace lb {

namespace {

uint16_t read_u16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

int16_t read_i16(const uint8_t* p) {
    return static_cast<int16_t>(read_u16(p));
}

uint32_t read_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

int32_t read_i32(const uint8_t* p) {
    return static_cast<int32_t>(read_u32(p));
}

float fx32(int32_t v) { return static_cast<float>(v) / 4096.0f; }
float fx16(int16_t v) { return static_cast<float>(v) / 4096.0f; }

int32_t sign_extend_10(uint32_t v) {
    v &= 0x3FFu;
    return (v & 0x200u) ? static_cast<int32_t>(v | 0xFFFFFC00u) : static_cast<int32_t>(v);
}

// Nintendo DS GX row-major 4x4 matrix (row-vector convention: v_out = v_in * M).
// Verified against K_Dragon inverse bind matrices: inv_bind[i] * world[i] == I (< 0.006 error).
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

struct DictEntry {
    std::string name;
    const uint8_t* data = nullptr;
    uint16_t data_size = 0;
};

bool parse_dict(const std::vector<uint8_t>& buf, size_t off, std::vector<DictEntry>& out) {
    out.clear();
    if (off + 8 > buf.size()) return false;
    const uint8_t count = buf[off + 1];
    size_t cur = off + 8 + (static_cast<size_t>(count) + 1) * 4;
    if (cur + 4 > buf.size()) return false;
    const uint16_t elem_sz = read_u16(buf.data() + cur);
    cur += 4;
    const size_t names_off = cur + static_cast<size_t>(count) * elem_sz;
    if (names_off + static_cast<size_t>(count) * 16 > buf.size()) return false;

    out.resize(count);
    for (uint8_t i = 0; i < count; ++i) {
        out[i].data = buf.data() + cur + static_cast<size_t>(i) * elem_sz;
        out[i].data_size = elem_sz;
        char nbuf[17]{};
        std::memcpy(nbuf, buf.data() + names_off + static_cast<size_t>(i) * 16, 16);
        out[i].name = nbuf;
    }
    return true;
}

// Parse a Nitro MDL0 NODE local transform in row-major order: M_local = S * R * T
RowMat4 parse_node_matrix(const uint8_t* p) {
    const uint16_t flags = read_u16(p);
    size_t cur = 4;

    RowMat4 t = RowMat4::identity();
    if ((flags & 0x01) == 0) {
        const float tx = fx32(read_i32(p + cur + 0));
        const float ty = fx32(read_i32(p + cur + 4));
        const float tz = fx32(read_i32(p + cur + 8));
        t = RowMat4::translate(tx, ty, tz);
        cur += 12;
    }

    RowMat4 r = RowMat4::identity();
    if ((flags & 0x08) != 0) {
        const uint32_t pivot_idx = (flags >> 4) & 0x0Fu;
        const bool neg = ((flags >> 8) & 1u) != 0;
        const bool sign_c = ((flags >> 9) & 1u) != 0;
        const bool sign_d = ((flags >> 10) & 1u) != 0;
        const float a = fx16(read_i16(p + cur + 0));
        const float b = fx16(read_i16(p + cur + 2));
        cur += 4;
        const float c = sign_c ? -b : b;
        const float d = sign_d ? -a : a;
        const float one = neg ? -1.0f : 1.0f;

        float m3[3][3]{};
        const int pr = static_cast<int>(pivot_idx / 3);
        const int pc = static_cast<int>(pivot_idx % 3);
        m3[pr][pc] = one;
        int r_idx[2], c_idx[2];
        int ri = 0, ci = 0;
        for (int k = 0; k < 3; ++k) {
            if (k != pr) r_idx[ri++] = k;
            if (k != pc) c_idx[ci++] = k;
        }
        m3[r_idx[0]][c_idx[0]] = a;
        m3[r_idx[0]][c_idx[1]] = b;
        m3[r_idx[1]][c_idx[0]] = c;
        m3[r_idx[1]][c_idx[1]] = d;

        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) {
                r.m[row][col] = m3[row][col];
            }
        }
    } else if ((flags & 0x02) == 0) {
        float vals[9]{};
        vals[0] = fx16(read_i16(p + 2));
        for (int i = 1; i < 9; ++i) {
            vals[i] = fx16(read_i16(p + cur + (i - 1) * 2));
        }
        cur += 16;
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) {
                r.m[row][col] = vals[row * 3 + col];
            }
        }
    }

    RowMat4 s = RowMat4::identity();
    if ((flags & 0x04) == 0) {
        const float sx = fx32(read_i32(p + cur + 0));
        const float sy = fx32(read_i32(p + cur + 4));
        const float sz = fx32(read_i32(p + cur + 8));
        s = RowMat4::scale(sx, sy, sz);
    }

    return RowMat4::mul(RowMat4::mul(s, r), t);
}

int gx_param_count(uint8_t cmd) {
    switch (cmd) {
        case 0x00: case 0x11: case 0x15: case 0x41: return 0;
        case 0x10: case 0x12: case 0x13: case 0x14:
        case 0x20: case 0x21: case 0x22: case 0x24:
        case 0x25: case 0x26: case 0x27: case 0x28:
        case 0x29: case 0x2A: case 0x2B:
        case 0x30: case 0x31: case 0x32: case 0x33:
        case 0x40: case 0x50: case 0x60: case 0x72: return 1;
        case 0x23: case 0x71: return 2;
        case 0x1B: case 0x1C: case 0x70: return 3;
        case 0x1A: return 9;
        case 0x17: case 0x19: return 12;
        case 0x16: case 0x18: return 16;
        case 0x34: return 32;
        default: return -1;
    }
}

struct TexRawInfo {
    int width = 0;
    int height = 0;
    int format = 0;
    bool col0_trans = false;
    uint32_t offset = 0;
};

struct PalRawInfo {
    uint32_t offset = 0;
};

bool decode_tex0_rgba(const std::vector<uint8_t>& buf, size_t tex_data_base, size_t pal_data_base,
                      const TexRawInfo& ti, const PalRawInfo& pi, std::vector<uint8_t>& out_rgba) {
    if (ti.width <= 0 || ti.height <= 0) return false;
    const size_t pixel_count = static_cast<size_t>(ti.width) * ti.height;
    out_rgba.assign(pixel_count * 4, 255);

    const size_t tstart = tex_data_base + ti.offset;
    const size_t pstart = pal_data_base + pi.offset;

    auto read_pal = [&](uint32_t idx, uint8_t& r, uint8_t& g, uint8_t& b, uint8_t& a) {
        if (idx == 0 && ti.col0_trans) {
            r = g = b = a = 0;
            return;
        }
        const size_t po = pstart + static_cast<size_t>(idx) * 2;
        if (po + 2 > buf.size()) {
            r = 255; g = 0; b = 255; a = 255;
            return;
        }
        const uint16_t c = read_u16(buf.data() + po);
        r = static_cast<uint8_t>(((c >> 0) & 31u) * 255u / 31u);
        g = static_cast<uint8_t>(((c >> 5) & 31u) * 255u / 31u);
        b = static_cast<uint8_t>(((c >> 10) & 31u) * 255u / 31u);
        a = 255;
    };

    if (ti.format == 3) {
        for (size_t i = 0; i < pixel_count; ++i) {
            const size_t bi = tstart + (i >> 1);
            if (bi >= buf.size()) break;
            const uint8_t byte = buf[bi];
            const uint8_t idx = (i & 1) ? (byte >> 4) : (byte & 0x0Fu);
            read_pal(idx, out_rgba[i * 4 + 0], out_rgba[i * 4 + 1], out_rgba[i * 4 + 2], out_rgba[i * 4 + 3]);
        }
        return true;
    } else if (ti.format == 4) {
        for (size_t i = 0; i < pixel_count; ++i) {
            const size_t bi = tstart + i;
            if (bi >= buf.size()) break;
            read_pal(buf[bi], out_rgba[i * 4 + 0], out_rgba[i * 4 + 1], out_rgba[i * 4 + 2], out_rgba[i * 4 + 3]);
        }
        return true;
    } else if (ti.format == 2) {
        for (size_t i = 0; i < pixel_count; ++i) {
            const size_t bi = tstart + (i >> 2);
            if (bi >= buf.size()) break;
            const uint8_t idx = (buf[bi] >> ((i & 3) * 2)) & 3u;
            read_pal(idx, out_rgba[i * 4 + 0], out_rgba[i * 4 + 1], out_rgba[i * 4 + 2], out_rgba[i * 4 + 3]);
        }
        return true;
    }
    return false;
}

} // namespace

bool load_nsbmd_from_rom(const NdsRom& rom, const std::string& nitro_path, NsbmdModel& out, std::string* err) {
    std::vector<uint8_t> data;
    if (!rom.read_file(nitro_path, data, err)) return false;

    if (data.size() < 20 || std::memcmp(data.data(), "BMD0", 4) != 0) {
        if (err) *err = "Invalid BMD0 header: " + nitro_path;
        return false;
    }

    const uint16_t header_sz = read_u16(data.data() + 12);
    const uint16_t nblocks = read_u16(data.data() + 14);
    if (header_sz + nblocks * 4 > data.size()) {
        if (err) *err = "Truncated BMD0 block table";
        return false;
    }

    size_t mdl0_off = 0;
    size_t tex0_off = 0;
    for (uint16_t b = 0; b < nblocks; ++b) {
        const uint32_t boff = read_u32(data.data() + header_sz + b * 4);
        if (boff + 8 > data.size()) continue;
        if (std::memcmp(data.data() + boff, "MDL0", 4) == 0) mdl0_off = boff;
        else if (std::memcmp(data.data() + boff, "TEX0", 4) == 0) tex0_off = boff;
    }
    if (mdl0_off == 0) {
        if (err) *err = "Missing MDL0 block in " + nitro_path;
        return false;
    }

    out = NsbmdModel{};
    out.nitro_path = nitro_path;

    // 1. Parse TEX0 dictionaries (if embedded)
    std::unordered_map<std::string, TexRawInfo> tex_map;
    std::unordered_map<std::string, PalRawInfo> pal_map;
    size_t tex_data_base = 0;
    size_t pal_data_base = 0;
    if (tex0_off != 0 && tex0_off + 60 <= data.size()) {
        const uint16_t tex_dict_rel = read_u16(data.data() + tex0_off + 14);
        const uint32_t tex_data_rel = read_u32(data.data() + tex0_off + 20);
        const uint16_t pal_dict_rel = read_u16(data.data() + tex0_off + 52);
        const uint32_t pal_data_rel = read_u32(data.data() + tex0_off + 56);
        tex_data_base = tex0_off + tex_data_rel;
        pal_data_base = tex0_off + pal_data_rel;

        std::vector<DictEntry> tdict, pdict;
        if (parse_dict(data, tex0_off + tex_dict_rel, tdict)) {
            for (const auto& te : tdict) {
                if (te.data_size < 4) continue;
                const uint32_t ip = read_u32(te.data);
                TexRawInfo ti;
                ti.offset = (ip & 0xFFFFu) << 3;
                ti.width = 8 << ((ip >> 20) & 7u);
                ti.height = 8 << ((ip >> 23) & 7u);
                ti.format = static_cast<int>((ip >> 26) & 7u);
                ti.col0_trans = ((ip >> 29) & 1u) != 0;
                tex_map[te.name] = ti;
            }
        }
        if (parse_dict(data, tex0_off + pal_dict_rel, pdict)) {
            for (const auto& pe : pdict) {
                if (pe.data_size < 2) continue;
                PalRawInfo pi;
                pi.offset = static_cast<uint32_t>(read_u16(pe.data)) << 3;
                pal_map[pe.name] = pi;
            }
        }
    }

    // 2. Parse first model in MDL0
    std::vector<DictEntry> models;
    if (!parse_dict(data, mdl0_off + 8, models) || models.empty()) {
        if (err) *err = "No models in MDL0";
        return false;
    }
    out.model_name = models[0].name;
    const size_t moff = mdl0_off + read_u32(models[0].data);
    if (moff + 64 > data.size()) {
        if (err) *err = "Truncated MDL0 model header";
        return false;
    }

    const uint32_t msize = read_u32(data.data() + moff + 0);
    const uint32_t sbc_rel = read_u32(data.data() + moff + 4);
    const uint32_t mat_rel = read_u32(data.data() + moff + 8);
    const uint32_t shp_rel = read_u32(data.data() + moff + 12);
    const uint32_t evp_rel = read_u32(data.data() + moff + 16);
    const float pos_scale = fx32(read_i32(data.data() + moff + 28));
    const float inv_pos_scale = fx32(read_i32(data.data() + moff + 32));

    // 3. Parse Nodes (local bone transforms in row-major order)
    std::vector<DictEntry> node_dict;
    parse_dict(data, moff + 64, node_dict);
    std::vector<RowMat4> node_local(node_dict.size(), RowMat4::identity());
    for (size_t i = 0; i < node_dict.size(); ++i) {
        const size_t noff = moff + 64 + read_u32(node_dict[i].data);
        if (noff + 4 <= data.size()) {
            node_local[i] = parse_node_matrix(data.data() + noff);
        }
    }

    // 4. Parse Inverse Bind Matrices (evp_rel) in row-major 4x3 format (84 bytes per node)
    std::vector<RowMat4> inv_bind;
    if (evp_rel > 0 && evp_rel < msize && moff + evp_rel < data.size()) {
        const size_t evp_off = moff + evp_rel;
        const size_t avail = std::min(static_cast<size_t>(msize - evp_rel), data.size() - evp_off);
        const size_t max_env = std::min<size_t>(node_dict.size(), avail / 84);
        inv_bind.resize(max_env, RowMat4::identity());
        for (size_t i = 0; i < max_env; ++i) {
            const uint8_t* ep = data.data() + evp_off + i * 84;
            RowMat4 m = RowMat4::identity();
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 3; ++c) {
                    m.m[r][c] = fx32(read_i32(ep + (r * 3 + c) * 4));
                }
            }
            inv_bind[i] = m;
        }
    }

    // 5. Parse MAT0 (verified NNSG3dResMatData offsets: texParam @ +0x14, origW @ +0x20, origH @ +0x22)
    const size_t mbase = moff + mat_rel;
    const uint16_t t2m_rel = read_u16(data.data() + mbase + 0);
    const uint16_t p2m_rel = read_u16(data.data() + mbase + 2);

    std::vector<DictEntry> mat_dict, t2m_dict, p2m_dict;
    parse_dict(data, mbase + 4, mat_dict);
    parse_dict(data, mbase + t2m_rel, t2m_dict);
    parse_dict(data, mbase + p2m_rel, p2m_dict);

    struct MatInfo {
        std::string name;
        std::string tex_name;
        std::string pal_name;
        int tex_w = 0;
        int tex_h = 0;
        bool repeat_s = true;
        bool repeat_t = true;
        int out_tex_idx = -1;
    };
    std::vector<MatInfo> mats(mat_dict.size());
    for (size_t i = 0; i < mat_dict.size(); ++i) {
        mats[i].name = mat_dict[i].name;
        const size_t mo = mbase + read_u32(mat_dict[i].data);
        if (mo + 0x24 <= data.size()) {
            const uint32_t tex_param = read_u32(data.data() + mo + 0x14);
            mats[i].repeat_s = ((tex_param >> 16) & 1u) != 0;
            mats[i].repeat_t = ((tex_param >> 17) & 1u) != 0;
            mats[i].tex_w = read_u16(data.data() + mo + 0x20);
            mats[i].tex_h = read_u16(data.data() + mo + 0x22);
        }
    }

    for (const auto& tm : t2m_dict) {
        if (tm.data_size < 4) continue;
        const uint16_t idx_off = read_u16(tm.data);
        const uint8_t cnt = tm.data[2];
        for (uint8_t k = 0; k < cnt; ++k) {
            const size_t pos = mbase + idx_off + k;
            if (pos < data.size() && data[pos] < mats.size()) {
                mats[data[pos]].tex_name = tm.name;
            }
        }
    }
    for (const auto& pm : p2m_dict) {
        if (pm.data_size < 4) continue;
        const uint16_t idx_off = read_u16(pm.data);
        const uint8_t cnt = pm.data[2];
        for (uint8_t k = 0; k < cnt; ++k) {
            const size_t pos = mbase + idx_off + k;
            if (pos < data.size() && data[pos] < mats.size()) {
                mats[data[pos]].pal_name = pm.name;
            }
        }
    }

    for (auto& m : mats) {
        auto tit = tex_map.find(m.tex_name);
        auto pit = pal_map.find(m.pal_name);
        if (tit != tex_map.end() && pit != pal_map.end()) {
            NsbmdTexture nt;
            nt.name = m.tex_name;
            nt.width = tit->second.width;
            nt.height = tit->second.height;
            nt.repeat_s = m.repeat_s;
            nt.repeat_t = m.repeat_t;
            if (decode_tex0_rgba(data, tex_data_base, pal_data_base, tit->second, pit->second, nt.rgba)) {
                m.out_tex_idx = static_cast<int>(out.textures.size());
                // Use decoded texture dimensions as authoritative UV denominator
                if (m.tex_w <= 0) m.tex_w = nt.width;
                if (m.tex_h <= 0) m.tex_h = nt.height;
                out.textures.push_back(std::move(nt));
            }
        }
    }

    out.meshes.resize(mats.size());
    for (size_t i = 0; i < mats.size(); ++i) {
        out.meshes[i].material_name = mats[i].name;
        out.meshes[i].texture_index = mats[i].out_tex_idx;
    }

    // 6. Parse SHP0 display list slices
    const size_t sbase = moff + shp_rel;
    std::vector<DictEntry> shp_dict;
    parse_dict(data, sbase, shp_dict);
    struct ShpInfo {
        size_t dl_off = 0;
        size_t dl_size = 0;
    };
    std::vector<ShpInfo> shps(shp_dict.size());
    for (size_t i = 0; i < shp_dict.size(); ++i) {
        const size_t so = sbase + read_u32(shp_dict[i].data);
        if (so + 16 <= data.size()) {
            shps[i].dl_off = so + read_u32(data.data() + so + 8);
            shps[i].dl_size = read_u32(data.data() + so + 12);
        }
    }

    // 7. Execute SBC bytecode in row-major order and emit triangles
    RowMat4 mtx_stack[32];
    for (auto& m : mtx_stack) m = RowMat4::identity();
    RowMat4 cur_mtx = RowMat4::identity();
    int cur_mat = 0;

    auto draw_shape = [&](size_t shp_id) {
        if (shp_id >= shps.size() || cur_mat < 0 || cur_mat >= static_cast<int>(out.meshes.size())) return;
        const auto& sh = shps[shp_id];
        if (sh.dl_off + sh.dl_size > data.size()) return;

        auto& tris = out.meshes[cur_mat].triangles;
        const float inv_tw = (mats[cur_mat].tex_w > 0) ? (1.0f / static_cast<float>(mats[cur_mat].tex_w)) : 1.0f;
        const float inv_th = (mats[cur_mat].tex_h > 0) ? (1.0f / static_cast<float>(mats[cur_mat].tex_h)) : 1.0f;

        RowMat4 dl_mtx = cur_mtx;
        float vx = 0, vy = 0, vz = 0;
        float nx = 0, ny = 1, nz = 0;
        float u = 0, v = 0;
        int prim_type = -1;
        std::vector<NsbmdVertex> prim_verts;

        auto emit_vertex = [&]() {
            NsbmdVertex vert;
            dl_mtx.transform_point(vx, vy, vz, vert.x, vert.y, vert.z);
            dl_mtx.transform_normal(nx, ny, nz, vert.nx, vert.ny, vert.nz);
            vert.u = u;
            vert.v = v;
            prim_verts.push_back(vert);
        };

        auto flush_prim = [&]() {
            const size_t n = prim_verts.size();
            if (prim_type == 0) { // TRIANGLES
                for (size_t i = 0; i + 2 < n; i += 3) {
                    tris.push_back(prim_verts[i]);
                    tris.push_back(prim_verts[i + 1]);
                    tris.push_back(prim_verts[i + 2]);
                }
            } else if (prim_type == 1) { // QUADS
                for (size_t i = 0; i + 3 < n; i += 4) {
                    tris.push_back(prim_verts[i]);
                    tris.push_back(prim_verts[i + 1]);
                    tris.push_back(prim_verts[i + 2]);
                    tris.push_back(prim_verts[i]);
                    tris.push_back(prim_verts[i + 2]);
                    tris.push_back(prim_verts[i + 3]);
                }
            } else if (prim_type == 2) { // TRIANGLE_STRIP
                for (size_t i = 0; i + 2 < n; ++i) {
                    if ((i & 1) == 0) {
                        tris.push_back(prim_verts[i]);
                        tris.push_back(prim_verts[i + 1]);
                        tris.push_back(prim_verts[i + 2]);
                    } else {
                        tris.push_back(prim_verts[i + 1]);
                        tris.push_back(prim_verts[i]);
                        tris.push_back(prim_verts[i + 2]);
                    }
                }
            } else if (prim_type == 3) { // QUAD_STRIP
                for (size_t i = 0; i + 3 < n; i += 2) {
                    tris.push_back(prim_verts[i]);
                    tris.push_back(prim_verts[i + 1]);
                    tris.push_back(prim_verts[i + 3]);
                    tris.push_back(prim_verts[i]);
                    tris.push_back(prim_verts[i + 3]);
                    tris.push_back(prim_verts[i + 2]);
                }
            }
            prim_verts.clear();
        };

        size_t p = sh.dl_off;
        const size_t end = sh.dl_off + sh.dl_size;
        while (p + 4 <= end) {
            const uint8_t cmds[4] = {data[p], data[p + 1], data[p + 2], data[p + 3]};
            p += 4;
            for (int ci = 0; ci < 4; ++ci) {
                const uint8_t cmd = cmds[ci];
                const int pc = gx_param_count(cmd);
                if (pc < 0 || p + static_cast<size_t>(pc) * 4 > end) {
                    p = end;
                    break;
                }
                const uint8_t* par = data.data() + p;
                p += static_cast<size_t>(pc) * 4;

                switch (cmd) {
                    case 0x14: { // MTX_RESTORE
                        const uint32_t slot = read_u32(par) & 31u;
                        dl_mtx = mtx_stack[slot];
                        break;
                    }
                    case 0x1B: { // MTX_SCALE (row-major: M = S * M)
                        const float sx = fx32(read_i32(par + 0));
                        const float sy = fx32(read_i32(par + 4));
                        const float sz = fx32(read_i32(par + 8));
                        dl_mtx = RowMat4::mul(RowMat4::scale(sx, sy, sz), dl_mtx);
                        break;
                    }
                    case 0x21: { // NORMAL
                        const uint32_t w = read_u32(par);
                        nx = static_cast<float>(sign_extend_10(w)) / 512.0f;
                        ny = static_cast<float>(sign_extend_10(w >> 10)) / 512.0f;
                        nz = static_cast<float>(sign_extend_10(w >> 20)) / 512.0f;
                        break;
                    }
                    case 0x22: { // TEXCOORD
                        const int16_t s = read_i16(par + 0);
                        const int16_t t = read_i16(par + 2);
                        u = (static_cast<float>(s) / 16.0f) * inv_tw;
                        v = (static_cast<float>(t) / 16.0f) * inv_th;
                        break;
                    }
                    case 0x23: { // VTX_16
                        vx = fx16(read_i16(par + 0));
                        vy = fx16(read_i16(par + 2));
                        vz = fx16(read_i16(par + 4));
                        emit_vertex();
                        break;
                    }
                    case 0x24: { // VTX_10
                        const uint32_t w = read_u32(par);
                        vx = static_cast<float>(sign_extend_10(w)) / 64.0f;
                        vy = static_cast<float>(sign_extend_10(w >> 10)) / 64.0f;
                        vz = static_cast<float>(sign_extend_10(w >> 20)) / 64.0f;
                        emit_vertex();
                        break;
                    }
                    case 0x25: { // VTX_XY
                        vx = fx16(read_i16(par + 0));
                        vy = fx16(read_i16(par + 2));
                        emit_vertex();
                        break;
                    }
                    case 0x26: { // VTX_XZ
                        vx = fx16(read_i16(par + 0));
                        vz = fx16(read_i16(par + 2));
                        emit_vertex();
                        break;
                    }
                    case 0x27: { // VTX_YZ
                        vy = fx16(read_i16(par + 0));
                        vz = fx16(read_i16(par + 2));
                        emit_vertex();
                        break;
                    }
                    case 0x28: { // VTX_DIFF
                        const uint32_t w = read_u32(par);
                        vx += static_cast<float>(sign_extend_10(w)) / 4096.0f;
                        vy += static_cast<float>(sign_extend_10(w >> 10)) / 4096.0f;
                        vz += static_cast<float>(sign_extend_10(w >> 20)) / 4096.0f;
                        emit_vertex();
                        break;
                    }
                    case 0x40: { // BEGIN_VTXS
                        flush_prim();
                        prim_type = static_cast<int>(read_u32(par) & 3u);
                        break;
                    }
                    case 0x41: { // END_VTXS
                        flush_prim();
                        prim_type = -1;
                        break;
                    }
                    default: break;
                }
            }
        }
        flush_prim();
    };

    size_t sp = moff + sbc_rel;
    const size_t send = moff + mat_rel;
    while (sp < send) {
        const uint8_t op = data[sp];
        const uint8_t cmd = op & 0x1Fu;
        const uint8_t fl = op >> 5;

        if (cmd == 0x00) {
            sp += 1;
        } else if (cmd == 0x01) { // RET
            break;
        } else if (cmd == 0x02) { // NODE
            sp += 3;
        } else if (cmd == 0x03) { // MTX
            const uint8_t slot = data[sp + 1] & 31u;
            cur_mtx = mtx_stack[slot];
            sp += 2;
        } else if (cmd == 0x04) { // MAT
            cur_mat = data[sp + 1];
            sp += 2;
        } else if (cmd == 0x05) { // SHP
            draw_shape(data[sp + 1]);
            sp += 2;
        } else if (cmd == 0x06) { // NODEDESC (row-major: cur = local * parent)
            const uint8_t node_id = data[sp + 1];
            size_t adv = 4;
            int dest_idx = -1;
            int src_idx = -1;
            if (fl == 1) {
                dest_idx = data[sp + 4] & 31;
                adv = 5;
            } else if (fl == 2) {
                src_idx = data[sp + 4] & 31;
                adv = 5;
            } else if (fl == 3) {
                dest_idx = data[sp + 4] & 31;
                src_idx = data[sp + 5] & 31;
                adv = 6;
            }
            if (src_idx >= 0) cur_mtx = mtx_stack[src_idx];
            if (node_id < node_local.size()) {
                cur_mtx = RowMat4::mul(node_local[node_id], cur_mtx);
            }
            if (dest_idx >= 0) mtx_stack[dest_idx] = cur_mtx;
            sp += adv;
        } else if (cmd == 0x09) { // SKIN: blend sum_k w_k * (inv_bind[inv_k] * mtx_stack[src_k])
            const uint8_t dest_idx = data[sp + 1] & 31u;
            const uint8_t cnt = data[sp + 2];
            RowMat4 blended{};
            std::memset(blended.m, 0, sizeof(blended.m));
            for (uint8_t k = 0; k < cnt; ++k) {
                const uint8_t src_slot = data[sp + 3 + k * 3 + 0] & 31u;
                const uint8_t inv_idx = data[sp + 3 + k * 3 + 1];
                const float w = static_cast<float>(data[sp + 3 + k * 3 + 2]) / 256.0f;
                RowMat4 term = mtx_stack[src_slot];
                if (inv_idx < inv_bind.size()) {
                    term = RowMat4::mul(inv_bind[inv_idx], term);
                }
                for (int r = 0; r < 4; ++r) {
                    for (int c = 0; c < 4; ++c) {
                        blended.m[r][c] += term.m[r][c] * w;
                    }
                }
            }
            blended.m[3][3] = 1.0f;
            mtx_stack[dest_idx] = blended;
            cur_mtx = blended;
            sp += 3 + static_cast<size_t>(cnt) * 3;
        } else if (cmd == 0x0B) { // SCALE: multiply current matrix by pos_scale / inv_pos_scale
            const float sc = (fl == 1) ? inv_pos_scale : pos_scale;
            cur_mtx = RowMat4::mul(RowMat4::scale(sc, sc, sc), cur_mtx);
            sp += 1;
        } else {
            break;
        }
    }

    // 8. Compute 3D bounding box & radius
    float minv[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    float maxv[3] = {-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max()};
    bool has_v = false;
    for (const auto& m : out.meshes) {
        for (const auto& v : m.triangles) {
            has_v = true;
            minv[0] = std::min(minv[0], v.x); maxv[0] = std::max(maxv[0], v.x);
            minv[1] = std::min(minv[1], v.y); maxv[1] = std::max(maxv[1], v.y);
            minv[2] = std::min(minv[2], v.z); maxv[2] = std::max(maxv[2], v.z);
        }
    }
    if (has_v) {
        for (int i = 0; i < 3; ++i) {
            out.bbox_min[i] = minv[i];
            out.bbox_max[i] = maxv[i];
            out.center[i] = (minv[i] + maxv[i]) * 0.5f;
        }
        const float dx = maxv[0] - minv[0];
        const float dy = maxv[1] - minv[1];
        const float dz = maxv[2] - minv[2];
        out.radius = std::max(0.1f, 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz));
    }

    return out.total_triangles() > 0;
}

} // namespace lb
