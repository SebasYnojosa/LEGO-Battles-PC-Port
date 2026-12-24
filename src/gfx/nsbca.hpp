#pragma once

#include "core/nds_rom.hpp"
#include "gfx/nsbmd.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace lb {

struct NsbcaClip {
    std::string name;
    int start_frame = 0;
    int end_frame = 0;
    int frame_divisor = 1;

    int frame_count() const {
        return (end_frame >= start_frame) ? (end_frame - start_frame + 1) : 1;
    }
};

// Lightweight 3D animation timeline spec (ARM9 0x02142864 clips + restored .nsbca transition ranges)
struct NsbcaTimelineSpec {
    bool valid = false;
    int idle_s = 0, idle_e = 0, idle_d = 1;
    int move_s = 0, move_e = 0, move_d = 1;
    int atk_s  = 0, atk_e  = 0, atk_d  = 1;
    int to_move_s = -1, to_move_e = -1; // Optional Idle -> Move transition frames in .nsbca
    int to_idle_s = -1, to_idle_e = -1; // Optional Move -> Idle transition frames in .nsbca
};

// Lookup the 3D animation timeline spec by asset path (e.g. "Models/W_Dragon") without loading the .nsbca file
NsbcaTimelineSpec lookup_nsbca_timeline(const std::string& asset_path);

struct NsbcaNodeTrack {
    uint32_t info = 0;
    bool identity = false;

    bool trans_zero = false;
    bool trans_base = false;
    bool trans_const[3] = {true, true, true};
    float trans_val[3] = {0.0f, 0.0f, 0.0f};
    int trans_start[3] = {0, 0, 0};
    std::vector<float> trans_arr[3];

    bool rot_zero = false;
    bool rot_base = false;
    bool rot_const = true;
    RowMat4 rot_val = RowMat4::identity();
    int rot_start = 0;
    std::vector<RowMat4> rot_arr;

    bool scale_one = true;
    bool scale_base = false;
    float scale_val[3] = {1.0f, 1.0f, 1.0f};
};

struct NsbcaAnim {
    std::string nitro_path;
    std::string anim_name;
    int num_frames = 0;
    int num_nodes = 0;
    std::vector<NsbcaNodeTrack> tracks;
    std::vector<NsbcaClip> clips;

    int idle_start = 0;
    int idle_end = 0;
    int idle_divisor = 1;

    bool has_animated_idle() const { return idle_end > idle_start; }

    // Evaluate all node local transforms at `frame` (row-major M_local = S * R * T)
    void evaluate_frame(int frame,
                        const std::vector<RowMat4>& base_locals,
                        std::vector<RowMat4>& out_locals) const;
};

bool load_nsbca_from_rom(const NdsRom& rom, const std::string& nitro_path, NsbcaAnim& out, std::string* err = nullptr);

} // namespace lb
