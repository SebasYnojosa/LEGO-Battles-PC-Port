#include "gfx/nsbca.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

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

// Decode a 6-byte Nitro JNT0 Rot3 pivot rotation entry into a row-major 4x4 matrix
RowMat4 decode_rot3(const uint8_t* p) {
    const uint16_t fl = read_u16(p + 0);
    const float a = fx16(read_i16(p + 2));
    const float b = fx16(read_i16(p + 4));
    const uint32_t pidx = fl & 0x0Fu;
    const bool neg = ((fl >> 4) & 1u) != 0;
    const bool sign_c = ((fl >> 5) & 1u) != 0;
    const bool sign_d = ((fl >> 6) & 1u) != 0;
    const float c = sign_c ? -b : b;
    const float d = sign_d ? -a : a;
    const float one = neg ? -1.0f : 1.0f;

    float m3[3][3]{};
    const int pr = static_cast<int>(pidx / 3);
    const int pc = static_cast<int>(pidx % 3);
    if (pr < 3 && pc < 3) {
        m3[pr][pc] = one;
        int rs[2], cs[2];
        int ri = 0, ci = 0;
        for (int k = 0; k < 3; ++k) {
            if (k != pr) rs[ri++] = k;
            if (k != pc) cs[ci++] = k;
        }
        m3[rs[0]][cs[0]] = a;
        m3[rs[0]][cs[1]] = b;
        m3[rs[1]][cs[0]] = c;
        m3[rs[1]][cs[1]] = d;
    }

    RowMat4 r = RowMat4::identity();
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            r.m[row][col] = m3[row][col];
        }
    }
    return r;
}

// Decode a 10-byte Nitro JNT0 Rot5 packed 3x3 rotation entry into a row-major 4x4 matrix.
// Verified across all 3,129 Rot5 entries in all 39 .nsbca files (max error < 0.0005).
RowMat4 decode_rot5(const uint8_t* p) {
    int16_t w[5];
    for (int i = 0; i < 5; ++i) w[i] = read_i16(p + i * 2);

    const float r0x = static_cast<float>(w[0] >> 3) / 4096.0f;
    const float r0y = static_cast<float>(w[1] >> 3) / 4096.0f;
    const float r0z = static_cast<float>(w[2] >> 3) / 4096.0f;

    const uint16_t u5 = static_cast<uint16_t>(
        ((w[0] & 7) << 12) |
        ((w[1] & 7) <<  9) |
        ((w[2] & 7) <<  6) |
        ((w[3] & 7) <<  3) |
        ((w[4] & 6) <<  0) |
        ((w[4] & 1) << 15)
    );
    const int16_t s5 = static_cast<int16_t>(u5);
    const float r1x = static_cast<float>(w[3] >> 3) / 4096.0f;
    const float r1y = static_cast<float>(w[4] >> 3) / 4096.0f;
    const float r1z = static_cast<float>(s5 >> 3) / 4096.0f;

    const float r2x = r0y * r1z - r0z * r1y;
    const float r2y = r0z * r1x - r0x * r1z;
    const float r2z = r0x * r1y - r0y * r1x;

    RowMat4 r = RowMat4::identity();
    r.m[0][0] = r0x; r.m[0][1] = r0y; r.m[0][2] = r0z;
    r.m[1][0] = r1x; r.m[1][1] = r1y; r.m[1][2] = r1z;
    r.m[2][0] = r2x; r.m[2][1] = r2y; r.m[2][2] = r2z;
    return r;
}

RowMat4 decode_rot_index(const std::vector<uint8_t>& data, size_t rot3_base, size_t rot5_base, uint32_t rv) {
    const uint32_t idx = rv & 0x7FFFu;
    if ((rv & 0x8000u) != 0) {
        const size_t off = rot3_base + static_cast<size_t>(idx) * 6;
        if (off + 6 <= data.size()) return decode_rot3(data.data() + off);
    } else {
        const size_t off = rot5_base + static_cast<size_t>(idx) * 10;
        if (off + 10 <= data.size()) return decode_rot5(data.data() + off);
    }
    return RowMat4::identity();
}

// Exact 5-slot 3D unit animation clip ranges recovered from ARM9 0x02142864 (FUN_0200ce5c / FUN_0200d170),
// plus the authored Idle->Move and Move->Idle transition frame ranges baked into the .nsbca files.
struct ClipDef {
    const char* stem_lower;
    int idle_s, idle_e, idle_d;
    int move_s, move_e, move_d;
    int atk_s,  atk_e,  atk_d;
    int s3_s,   s3_e,   s3_d;   // ARM9 Slot 3 (unused in shipping DS; -1 = duplicate/empty)
    int s4_s,   s4_e,   s4_d;   // ARM9 Slot 4 (unused in shipping DS; -1 = duplicate/empty)
    int to_move_s, to_move_e;   // Authored Idle -> Move transition frames (-1 = none)
    int to_idle_s, to_idle_e;   // Authored Move -> Idle transition frames (-1 = none)
};

constexpr ClipDef kArm9Clips[] = {
    {"k_ballista",       0,  0, 1,   0, 30, 1,  60, 60, 1,  30, 60, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"k_catapult",       0,  0, 1,   0, 25, 1,  50, 75, 1,  25, 50, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"k_dragon",        50, 88, 1,   0, 40, 1,  50, 88, 1,  -1, -1, 1,  -1, -1, 1,  88, 98,  40, 50},
    {"k_transportship",  0, 40, 1,   0, 40, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"w_ballista",       0,  0, 1,   0, 25, 1,   0,  0, 1,  -1, -1, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"w_giant",          0,  0, 1,  32, 62, 1,  63,100, 1,  -1, -1, 1, 101,131, 1,  -1, -1,  -1, -1},
    {"w_dragon",        50, 88, 1,   0, 40, 1,  50, 88, 1,  -1, -1, 1,  -1, -1, 1,  88, 98,  40, 50},
    {"w_transportship",  0, 40, 1,   0, 40, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"p_transport",      0, 40, 1,   0, 40, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"p_clipper",        0, 40, 1,   0, 40, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"p_battleship",     0, 40, 1,   0, 40, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"p_flagship",       0, 40, 1,   0, 40, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"i_transport",      0, 40, 1,   0, 40, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"i_clipper",        0, 40, 1,   0, 40, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"i_battleship",     0, 40, 1,   0, 40, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"i_flagship",       0, 40, 1,   0, 40, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"e_eaglebase",      0, 40, 1,  55, 95, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  40, 55,  95,110},
    {"e_clawtank",       0, 25, 1,  50, 75, 1,  25, 50, 1,  75,100, 1,  -1, -1, 1,  25, 50,  75,100},
    {"e_heroship",       0, 40, 1,  50, 90, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  40, 50,  90,100},
    {"e_reconship",      0, 40, 1,  60,100, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  40, 60, 100,120},
    {"a_ship",           0, 40, 1,  55, 95, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  40, 55,  95,110},
    {"a_scout",          0, 40, 1,  50, 90, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  40, 50,  90,100},
    {"a_fighter",        0, 40, 1,  55, 95, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  40, 55,  95,110},
    {"a_transport",      0, 50, 1,  70,120, 1,   0, 50, 1,  -1, -1, 1,  -1, -1, 1,  50, 70, 120,140},
    {"d_flymachine",     0, 40, 1,  55, 80, 1,  40, 55, 1,  95,110, 1,  -1, -1, 1,  40, 55,  -1, -1},
    {"t_dirigible",      0, 40, 1,  55, 95, 1,  40, 55, 1,  95,110, 1,  -1, -1, 1,  40, 55,  95,110},
    {"c_hotrod",         0, 30, 1,  40, 70, 1,   0, 30, 1,  -1, -1, 1,  -1, -1, 1,  30, 40,  70, 80},
    {"s_cruiser",        0, 40, 1,  50, 90, 1,   0, 40, 1,  -1, -1, 1,  -1, -1, 1,  40, 50,  90,100},
    {"l_golem",         61, 61, 1,   0, 31, 1,  31, 61, 1,  -1, -1, 1,  -1, -1, 1,  -1, -1,  -1, -1},
    {"n_airship",        0, 30, 1,  40, 70, 1,   0, 30, 1,  -1, -1, 1,  -1, -1, 1,  30, 40,  -1, -1},
    {"p_shark",          0, 40, 1,  55, 81, 1, 110,130, 1,  85,100, 1,  -1, -1, 1,  40, 55,  85,100},
};

std::string extract_stem_lower(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? path : path.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    for (char& c : base) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return base;
}

} // namespace

NsbcaTimelineSpec lookup_nsbca_timeline(const std::string& asset_path) {
    NsbcaTimelineSpec spec;
    const std::string stem = extract_stem_lower(asset_path);
    for (const auto& cd : kArm9Clips) {
        if (stem == cd.stem_lower) {
            spec.valid = true;
            spec.idle_s = cd.idle_s; spec.idle_e = cd.idle_e; spec.idle_d = std::max(1, cd.idle_d);
            spec.move_s = cd.move_s; spec.move_e = cd.move_e; spec.move_d = std::max(1, cd.move_d);
            spec.atk_s  = cd.atk_s;  spec.atk_e  = cd.atk_e;  spec.atk_d  = std::max(1, cd.atk_d);
            spec.to_move_s = cd.to_move_s; spec.to_move_e = cd.to_move_e;
            spec.to_idle_s = cd.to_idle_s; spec.to_idle_e = cd.to_idle_e;
            return spec;
        }
    }
    return spec;
}

void NsbcaAnim::evaluate_frame(int frame,
                               const std::vector<RowMat4>& base_locals,
                               std::vector<RowMat4>& out_locals) const {
    const size_t n = std::max(base_locals.size(), tracks.size());
    out_locals.resize(n, RowMat4::identity());
    const int f = (num_frames > 0) ? std::clamp(frame, 0, num_frames - 1) : 0;

    for (size_t i = 0; i < n; ++i) {
        const RowMat4& base = (i < base_locals.size()) ? base_locals[i] : RowMat4::identity();
        if (i >= tracks.size()) {
            out_locals[i] = base;
            continue;
        }
        const auto& tr = tracks[i];
        if (tr.identity) {
            out_locals[i] = RowMat4::identity();
            continue;
        }

        // Translation
        RowMat4 t = RowMat4::identity();
        if (tr.trans_base) {
            t.m[3][0] = base.m[3][0];
            t.m[3][1] = base.m[3][1];
            t.m[3][2] = base.m[3][2];
        } else if (!tr.trans_zero) {
            float tv[3] = {0.0f, 0.0f, 0.0f};
            for (int c = 0; c < 3; ++c) {
                if (tr.trans_const[c] || tr.trans_arr[c].empty()) {
                    tv[c] = tr.trans_val[c];
                } else {
                    const int idx = std::clamp(f - tr.trans_start[c], 0, static_cast<int>(tr.trans_arr[c].size()) - 1);
                    tv[c] = tr.trans_arr[c][static_cast<size_t>(idx)];
                }
            }
            t = RowMat4::translate(tv[0], tv[1], tv[2]);
        }

        // Rotation
        RowMat4 r = RowMat4::identity();
        if (tr.rot_base) {
            for (int row = 0; row < 3; ++row) {
                for (int col = 0; col < 3; ++col) r.m[row][col] = base.m[row][col];
            }
        } else if (!tr.rot_zero) {
            if (tr.rot_const || tr.rot_arr.empty()) {
                r = tr.rot_val;
            } else {
                const int idx = std::clamp(f - tr.rot_start, 0, static_cast<int>(tr.rot_arr.size()) - 1);
                r = tr.rot_arr[static_cast<size_t>(idx)];
            }
        }

        // Scale
        RowMat4 s = RowMat4::identity();
        if (!tr.scale_one && !tr.scale_base) {
            s = RowMat4::scale(tr.scale_val[0], tr.scale_val[1], tr.scale_val[2]);
        }

        out_locals[i] = RowMat4::mul(RowMat4::mul(s, r), t);
    }
}

bool load_nsbca_from_rom(const NdsRom& rom, const std::string& nitro_path, NsbcaAnim& out, std::string* err) {
    std::vector<uint8_t> data;
    if (!rom.read_file(nitro_path, data, err)) return false;

    if (data.size() < 20 || std::memcmp(data.data(), "BCA0", 4) != 0) {
        if (err) *err = "Invalid BCA0 header: " + nitro_path;
        return false;
    }

    const uint16_t header_sz = read_u16(data.data() + 12);
    const uint16_t nblocks = read_u16(data.data() + 14);
    if (header_sz + nblocks * 4 > data.size()) {
        if (err) *err = "Truncated BCA0 block table";
        return false;
    }

    size_t jnt0_off = 0;
    for (uint16_t b = 0; b < nblocks; ++b) {
        const uint32_t boff = read_u32(data.data() + header_sz + b * 4);
        if (boff + 8 <= data.size() && std::memcmp(data.data() + boff, "JNT0", 4) == 0) {
            jnt0_off = boff;
            break;
        }
    }
    if (jnt0_off == 0) {
        if (err) *err = "Missing JNT0 block in " + nitro_path;
        return false;
    }

    std::vector<DictEntry> anims;
    if (!parse_dict(data, jnt0_off + 8, anims) || anims.empty()) {
        if (err) *err = "No animations in JNT0";
        return false;
    }

    const size_t aoff = jnt0_off + read_u32(anims[0].data);
    if (aoff + 20 > data.size()) {
        if (err) *err = "Truncated JNT0 animation header";
        return false;
    }

    out = NsbcaAnim{};
    out.nitro_path = nitro_path;
    out.anim_name = anims[0].name;
    out.num_frames = read_u16(data.data() + aoff + 4);
    out.num_nodes = read_u16(data.data() + aoff + 6);
    const uint32_t ofs_rot3 = read_u32(data.data() + aoff + 12);
    const uint32_t ofs_rot5 = read_u32(data.data() + aoff + 16);

    if (aoff + 20 + static_cast<size_t>(out.num_nodes) * 2 > data.size()) {
        if (err) *err = "Truncated JNT0 node tag table";
        return false;
    }

    const size_t rot3_base = aoff + ofs_rot3;
    const size_t rot5_base = aoff + ofs_rot5;
    out.tracks.resize(static_cast<size_t>(out.num_nodes));

    for (int ni = 0; ni < out.num_nodes; ++ni) {
        const uint16_t tag_rel = read_u16(data.data() + aoff + 20 + static_cast<size_t>(ni) * 2);
        size_t p = aoff + tag_rel;
        if (p + 4 > data.size()) break;

        auto& tr = out.tracks[static_cast<size_t>(ni)];
        const uint32_t info = read_u32(data.data() + p);
        p += 4;
        tr.info = info;
        if ((info & 0x0001u) != 0) {
            tr.identity = true;
            continue;
        }

        // Translation
        tr.trans_zero = ((info & 0x0002u) != 0);
        tr.trans_base = ((info & 0x0004u) != 0);
        if (!tr.trans_zero && !tr.trans_base) {
            constexpr uint32_t kTransConstBits[3] = {0x0008u, 0x0010u, 0x0020u};
            for (int c = 0; c < 3; ++c) {
                if ((info & kTransConstBits[c]) != 0) {
                    tr.trans_const[c] = true;
                    if (p + 4 <= data.size()) tr.trans_val[c] = fx32(read_i32(data.data() + p));
                    p += 4;
                } else {
                    tr.trans_const[c] = false;
                    if (p + 8 <= data.size()) {
                        const uint32_t ti = read_u32(data.data() + p + 0);
                        const uint32_t to = read_u32(data.data() + p + 4);
                        const int start_f = static_cast<int>(ti & 0xFFFFu);
                        const int end_f = static_cast<int>((ti >> 16) & 0x1FFFu);
                        const bool is_fx16 = ((ti >> 29) & 1u) != 0;
                        const int step_shift = static_cast<int>((ti >> 30) & 3u);
                        const int step = 1 << step_shift;
                        const int count = std::max(1, (end_f - start_f + step - 1) / step);
                        tr.trans_start[c] = start_f;
                        tr.trans_arr[c].resize(static_cast<size_t>(std::max(1, end_f - start_f)), 0.0f);
                        const size_t arr_base = aoff + to;
                        for (int k = 0; k < count; ++k) {
                            float val = 0.0f;
                            if (is_fx16) {
                                const size_t o = arr_base + static_cast<size_t>(k) * 2;
                                if (o + 2 <= data.size()) val = fx16(read_i16(data.data() + o));
                            } else {
                                const size_t o = arr_base + static_cast<size_t>(k) * 4;
                                if (o + 4 <= data.size()) val = fx32(read_i32(data.data() + o));
                            }
                            for (int s = 0; s < step; ++s) {
                                const int fi = k * step + s;
                                if (fi < static_cast<int>(tr.trans_arr[c].size())) {
                                    tr.trans_arr[c][static_cast<size_t>(fi)] = val;
                                }
                            }
                        }
                    }
                    p += 8;
                }
            }
        }

        // Rotation
        tr.rot_zero = ((info & 0x0040u) != 0);
        tr.rot_base = ((info & 0x0080u) != 0);
        if (!tr.rot_zero && !tr.rot_base) {
            if ((info & 0x0100u) != 0) {
                tr.rot_const = true;
                if (p + 4 <= data.size()) {
                    const uint32_t rv = read_u32(data.data() + p);
                    tr.rot_val = decode_rot_index(data, rot3_base, rot5_base, rv);
                }
                p += 4;
            } else {
                tr.rot_const = false;
                if (p + 8 <= data.size()) {
                    const uint32_t ri = read_u32(data.data() + p + 0);
                    const uint32_t ro = read_u32(data.data() + p + 4);
                    const int start_f = static_cast<int>(ri & 0xFFFFu);
                    const int end_f = static_cast<int>((ri >> 16) & 0x1FFFu);
                    const int step_shift = static_cast<int>((ri >> 30) & 3u);
                    const int step = 1 << step_shift;
                    const int count = std::max(1, (end_f - start_f + step - 1) / step);
                    tr.rot_start = start_f;
                    tr.rot_arr.resize(static_cast<size_t>(std::max(1, end_f - start_f)), RowMat4::identity());
                    const size_t arr_base = aoff + ro;
                    for (int k = 0; k < count; ++k) {
                        RowMat4 rm = RowMat4::identity();
                        const size_t o = arr_base + static_cast<size_t>(k) * 2;
                        if (o + 2 <= data.size()) {
                            rm = decode_rot_index(data, rot3_base, rot5_base, read_u16(data.data() + o));
                        }
                        for (int s = 0; s < step; ++s) {
                            const int fi = k * step + s;
                            if (fi < static_cast<int>(tr.rot_arr.size())) {
                                tr.rot_arr[static_cast<size_t>(fi)] = rm;
                            }
                        }
                    }
                }
                p += 8;
            }
        }

        // Scale (constant pairs of (s, inv_s) across all 39 ROM files)
        tr.scale_one = ((info & 0x0200u) != 0);
        tr.scale_base = ((info & 0x0400u) != 0);
        if (!tr.scale_one && !tr.scale_base) {
            constexpr uint32_t kScaleConstBits[3] = {0x0800u, 0x1000u, 0x2000u};
            for (int c = 0; c < 3; ++c) {
                if ((info & kScaleConstBits[c]) != 0) {
                    if (p + 4 <= data.size()) tr.scale_val[c] = fx32(read_i32(data.data() + p));
                }
                p += 8;
            }
        }
    }

    // Populate authentic Idle / Move / Attack clips from ARM9 0x02142864
    const int max_f = std::max(0, out.num_frames - 1);
    const std::string stem = extract_stem_lower(nitro_path);
    const ClipDef* matched = nullptr;
    for (const auto& cd : kArm9Clips) {
        if (stem == cd.stem_lower) {
            matched = &cd;
            break;
        }
    }

    if (matched) {
        auto clamp_f = [max_f](int f) { return std::clamp(f, 0, max_f); };
        auto add_unique = [&](const std::string& label, int s, int e, int d) {
            if (s < 0 || e < 0 || s > max_f) return;
            s = clamp_f(s);
            e = clamp_f(e);
            if (e < s) return;
            for (const auto& c : out.clips) {
                if (c.start_frame == s && c.end_frame == e) return;
            }
            out.clips.push_back({label, s, e, std::max(1, d)});
        };

        out.idle_start = clamp_f(matched->idle_s);
        out.idle_end = clamp_f(matched->idle_e);
        out.idle_divisor = std::max(1, matched->idle_d);

        add_unique("Idle", out.idle_start, out.idle_end, out.idle_divisor);
        add_unique("Move", matched->move_s, matched->move_e, matched->move_d);
        add_unique("Attack", matched->atk_s, matched->atk_e, matched->atk_d);
        if (matched->s3_s >= 0 && matched->s3_s <= max_f) {
            add_unique("ARM9 Slot 3 (Unused)", matched->s3_s, matched->s3_e, matched->s3_d);
        }
        if (matched->s4_s >= 0 && matched->s4_s <= max_f) {
            add_unique("ARM9 Slot 4 (Unused)", matched->s4_s, matched->s4_e, matched->s4_d);
        }

        // Detect any remaining uncovered transition/gap ranges baked inside the .nsbca timeline!
        std::vector<uint8_t> covered(static_cast<size_t>(out.num_frames), 0);
        for (const auto& c : out.clips) {
            for (int f = c.start_frame; f <= c.end_frame && f < out.num_frames; ++f) {
                covered[static_cast<size_t>(f)] = 1;
            }
        }
        int g_idx = 1;
        int f = 0;
        while (f < out.num_frames) {
            if (covered[static_cast<size_t>(f)]) {
                f++;
                continue;
            }
            const int gs = f;
            while (f < out.num_frames && !covered[static_cast<size_t>(f)]) f++;
            const int ge = f - 1;
            if (ge - gs + 1 >= 3) {
                // Include 1 boundary frame on the left if adjacent to a clip so the transition pose connects smoothly
                const int cs = (gs > 0) ? (gs - 1) : gs;
                const int ce = (ge < max_f) ? (ge + 1) : ge;
                add_unique("Transition / Gap #" + std::to_string(g_idx++), cs, ce, 1);
            }
        }
    } else {
        out.idle_start = 0;
        out.idle_end = max_f;
        out.idle_divisor = 1;
    }

    // Always include "All Frames" for full inspection in the 3D viewer
    if (out.clips.empty() || out.clips[0].start_frame != 0 || out.clips[0].end_frame != max_f) {
        out.clips.push_back({"All Frames", 0, max_f, 1});
    }

    return out.num_frames > 0;
}

} // namespace lb
