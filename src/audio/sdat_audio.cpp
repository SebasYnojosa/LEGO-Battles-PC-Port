#include "audio/sdat_audio.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace lb {

namespace {

constexpr int kOutSampleRate = 44100;

constexpr int8_t kImaIndexTable[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

constexpr int16_t kImaStepTable[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
    724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024,
    3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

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

std::string read_cstr(const std::vector<uint8_t>& buf, size_t off) {
    if (off >= buf.size()) return {};
    size_t end = off;
    while (end < buf.size() && buf[end] != 0) ++end;
    return std::string(reinterpret_cast<const char*>(buf.data() + off), end - off);
}

int16_t decode_ima_nibble(uint8_t nibble, int32_t& pred, int32_t& idx) {
    const int32_t step = kImaStepTable[idx];
    int32_t diff = step >> 3;
    if (nibble & 1) diff += step >> 2;
    if (nibble & 2) diff += step >> 1;
    if (nibble & 4) diff += step;
    if (nibble & 8) pred -= diff;
    else pred += diff;

    pred = std::clamp(pred, -32768, 32767);
    idx = std::clamp(idx + static_cast<int32_t>(kImaIndexTable[nibble & 7]), 0, 88);
    return static_cast<int16_t>(pred);
}

void decode_channel_block(uint8_t codec, const uint8_t* src, size_t src_bytes,
                          std::vector<int16_t>& out, size_t max_samples) {
    if (codec == 0) {
        // Signed 8-bit PCM
        const size_t n = std::min(src_bytes, max_samples);
        for (size_t i = 0; i < n; ++i) {
            const int8_t s = static_cast<int8_t>(src[i]);
            out.push_back(static_cast<int16_t>(s) << 8);
        }
    } else if (codec == 1) {
        // Signed 16-bit PCM
        const size_t n = std::min(src_bytes / 2, max_samples);
        for (size_t i = 0; i < n; ++i) {
            out.push_back(read_i16(src + i * 2));
        }
    } else if (codec == 2) {
        // NDS IMA-ADPCM: 4-byte header (i16 initial_sample, u8 initial_index, u8 pad) + nibbles
        if (src_bytes < 4) return;
        int32_t pred = read_i16(src);
        int32_t idx = std::clamp<int32_t>(src[2], 0, 88);
        size_t written = 0;
        for (size_t i = 4; i < src_bytes && written < max_samples; ++i) {
            const uint8_t b = src[i];
            out.push_back(decode_ima_nibble(b & 0x0Fu, pred, idx));
            written++;
            if (written < max_samples) {
                out.push_back(decode_ima_nibble((b >> 4) & 0x0Fu, pred, idx));
                written++;
            }
        }
    }
}

// Linear-interpolation resample from arbitrary NDS rate (mono or stereo interleaved) to 44100 Hz stereo S16
void resample_to_stereo_44k(const std::vector<int16_t>& left, const std::vector<int16_t>& right,
                            int src_rate, std::vector<int16_t>& out_stereo) {
    out_stereo.clear();
    if (left.empty() || src_rate <= 0) return;
    const std::vector<int16_t>& r_ch = right.empty() ? left : right;
    const size_t src_frames = std::min(left.size(), r_ch.size());
    const double ratio = static_cast<double>(src_rate) / static_cast<double>(kOutSampleRate);
    const size_t dst_frames = static_cast<size_t>(std::ceil(static_cast<double>(src_frames) / ratio));
    out_stereo.resize(dst_frames * 2);

    for (size_t i = 0; i < dst_frames; ++i) {
        const double src_pos = static_cast<double>(i) * ratio;
        const size_t i0 = std::min(static_cast<size_t>(src_pos), src_frames - 1);
        const size_t i1 = std::min(i0 + 1, src_frames - 1);
        const float frac = static_cast<float>(src_pos - static_cast<double>(i0));

        const float l = static_cast<float>(left[i0]) * (1.0f - frac) + static_cast<float>(left[i1]) * frac;
        const float r = static_cast<float>(r_ch[i0]) * (1.0f - frac) + static_cast<float>(r_ch[i1]) * frac;
        out_stereo[i * 2 + 0] = static_cast<int16_t>(std::clamp(static_cast<int>(l), -32768, 32767));
        out_stereo[i * 2 + 1] = static_cast<int16_t>(std::clamp(static_cast<int>(r), -32768, 32767));
    }
}

} // namespace

SdatAudioEngine::~SdatAudioEngine() {
    shutdown_audio_device();
}

bool SdatAudioEngine::load_from_rom(const NdsRom& rom, std::string* err) {
    streams_.clear();
    wave_banks_.clear();
    named_sfx_.clear();
    if (!rom.read_file("Sound/sound_data.sdat", sdat_data_, err)) {
        return false;
    }
    if (sdat_data_.size() < 0x40 || std::memcmp(sdat_data_.data(), "SDAT", 4) != 0) {
        if (err) *err = "Invalid SDAT header";
        return false;
    }

    const uint32_t symb_off = read_u32(sdat_data_.data() + 0x10);
    const uint32_t symb_sz = read_u32(sdat_data_.data() + 0x14);
    const uint32_t info_off = read_u32(sdat_data_.data() + 0x18);
    const uint32_t fat_off = read_u32(sdat_data_.data() + 0x20);

    auto get_fat = [&](uint16_t fid, uint32_t& out_off, uint32_t& out_sz) -> bool {
        const size_t entry = static_cast<size_t>(fat_off) + 12 + static_cast<size_t>(fid) * 16;
        if (entry + 8 > sdat_data_.size()) return false;
        out_off = read_u32(sdat_data_.data() + entry);
        out_sz = read_u32(sdat_data_.data() + entry + 4);
        return out_off + out_sz <= sdat_data_.size();
    };

    // 1. Parse STRM table (record index 7 in INFO & SYMB)
    const uint32_t strm_info_rel = read_u32(sdat_data_.data() + info_off + 8 + 7 * 4);
    const uint32_t strm_symb_rel = (symb_sz > 0) ? read_u32(sdat_data_.data() + symb_off + 8 + 7 * 4) : 0;
    if (strm_info_rel != 0) {
        const size_t base = static_cast<size_t>(info_off) + strm_info_rel;
        const uint32_t count = read_u32(sdat_data_.data() + base);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t eoff = read_u32(sdat_data_.data() + base + 4 + i * 4);
            if (eoff == 0) continue;
            const uint16_t fid = read_u16(sdat_data_.data() + info_off + eoff);
            uint32_t foff = 0, fsz = 0;
            if (!get_fat(fid, foff, fsz) || fsz < 0x60) continue;

            SdatStreamInfo si;
            si.index = i;
            si.file_id = fid;
            si.file_offset = foff;
            si.file_size = fsz;
            si.codec = sdat_data_[foff + 24];
            si.channels = sdat_data_[foff + 26];
            si.sample_rate = read_u16(sdat_data_.data() + foff + 28);
            si.num_samples = read_u32(sdat_data_.data() + foff + 36);
            si.duration_sec = (si.sample_rate > 0)
                                  ? static_cast<float>(si.num_samples) / static_cast<float>(si.sample_rate)
                                  : 0.0f;

            if (strm_symb_rel != 0) {
                const uint32_t soff = read_u32(sdat_data_.data() + symb_off + strm_symb_rel + 4 + i * 4);
                if (soff != 0) si.name = read_cstr(sdat_data_, symb_off + soff);
            }
            if (si.name.empty()) si.name = "STRM_" + std::to_string(i);
            streams_.push_back(std::move(si));
        }
    }

    // 2. Parse WAVEARC table (record index 3 in INFO & SYMB)
    const uint32_t wa_info_rel = read_u32(sdat_data_.data() + info_off + 8 + 3 * 4);
    const uint32_t wa_symb_rel = (symb_sz > 0) ? read_u32(sdat_data_.data() + symb_off + 8 + 3 * 4) : 0;
    if (wa_info_rel != 0) {
        const size_t base = static_cast<size_t>(info_off) + wa_info_rel;
        const uint32_t count = read_u32(sdat_data_.data() + base);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t eoff = read_u32(sdat_data_.data() + base + 4 + i * 4);
            if (eoff == 0) continue;
            const uint16_t fid = read_u16(sdat_data_.data() + info_off + eoff);
            uint32_t foff = 0, fsz = 0;
            if (!get_fat(fid, foff, fsz) || fsz < 60) continue;

            SdatWaveBankInfo wb;
            wb.index = i;
            wb.file_id = fid;
            wb.file_offset = foff;
            wb.file_size = fsz;
            wb.swav_count = read_u32(sdat_data_.data() + foff + 56);
            if (wa_symb_rel != 0) {
                const uint32_t soff = read_u32(sdat_data_.data() + symb_off + wa_symb_rel + 4 + i * 4);
                if (soff != 0) wb.name = read_cstr(sdat_data_, symb_off + soff);
            }
            if (wb.name.empty()) wb.name = "WAVEARC_" + std::to_string(i);
            wb.swav_names.resize(wb.swav_count);
            wave_banks_.push_back(std::move(wb));
        }
    }

    // 3. Resolve SEQARC (SSAR) + BANK (SBNK) symbol names onto each SWAV waveform
    if (symb_sz > 0 && !wave_banks_.empty()) {
        struct BankInfo {
            uint16_t swars[4] = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
            std::vector<std::vector<std::pair<uint16_t, uint16_t>>> inst_swavs; // (swar_slot, swav_id)
        };
        std::vector<BankInfo> banks;
        const uint32_t bk_info_rel = read_u32(sdat_data_.data() + info_off + 8 + 2 * 4);
        if (bk_info_rel != 0) {
            const size_t base = static_cast<size_t>(info_off) + bk_info_rel;
            const uint32_t bk_cnt = read_u32(sdat_data_.data() + base);
            banks.resize(bk_cnt);
            for (uint32_t b = 0; b < bk_cnt; ++b) {
                const uint32_t eoff = read_u32(sdat_data_.data() + base + 4 + b * 4);
                if (eoff == 0 || info_off + eoff + 12 > sdat_data_.size()) continue;
                const uint16_t fid = read_u16(sdat_data_.data() + info_off + eoff);
                for (int s = 0; s < 4; ++s) {
                    banks[b].swars[s] = read_u16(sdat_data_.data() + info_off + eoff + 4 + s * 2);
                }
                uint32_t foff = 0, fsz = 0;
                if (!get_fat(fid, foff, fsz) || fsz < 0x3C) continue;
                const uint32_t n_inst = read_u32(sdat_data_.data() + foff + 0x38);
                if (0x3C + static_cast<size_t>(n_inst) * 4 > fsz) continue;
                banks[b].inst_swavs.resize(n_inst);
                for (uint32_t ii = 0; ii < n_inst; ++ii) {
                    const uint8_t itype = sdat_data_[foff + 0x3C + ii * 4];
                    const uint16_t ioff = read_u16(sdat_data_.data() + foff + 0x3C + ii * 4 + 1);
                    if (itype == 1 && static_cast<size_t>(ioff) + 4 <= fsz) {
                        const uint16_t swav_id = read_u16(sdat_data_.data() + foff + ioff);
                        const uint16_t swar_slot = read_u16(sdat_data_.data() + foff + ioff + 2);
                        banks[b].inst_swavs[ii].push_back({swar_slot, swav_id});
                    } else if (itype == 16 && static_cast<size_t>(ioff) + 2 <= fsz) {
                        const uint8_t lo = sdat_data_[foff + ioff];
                        const uint8_t hi = sdat_data_[foff + ioff + 1];
                        for (uint32_t n = 0; lo <= hi && n <= static_cast<uint32_t>(hi - lo); ++n) {
                            const size_t rec = static_cast<size_t>(ioff) + 2 + n * 12;
                            if (rec + 6 > fsz) break;
                            if (sdat_data_[foff + rec] == 1) {
                                banks[b].inst_swavs[ii].push_back({
                                    read_u16(sdat_data_.data() + foff + rec + 4),
                                    read_u16(sdat_data_.data() + foff + rec + 2)});
                            }
                        }
                    } else if (itype == 17 && static_cast<size_t>(ioff) + 8 <= fsz) {
                        size_t n_reg = 0;
                        for (int r = 0; r < 8; ++r) {
                            if (sdat_data_[foff + ioff + r] != 0) n_reg++;
                        }
                        for (size_t n = 0; n < n_reg; ++n) {
                            const size_t rec = static_cast<size_t>(ioff) + 8 + n * 12;
                            if (rec + 6 > fsz) break;
                            if (sdat_data_[foff + rec] == 1) {
                                banks[b].inst_swavs[ii].push_back({
                                    read_u16(sdat_data_.data() + foff + rec + 4),
                                    read_u16(sdat_data_.data() + foff + rec + 2)});
                            }
                        }
                    }
                }
            }
        }

        // Map wavearc index -> wave_banks_ vector index
        std::unordered_map<uint32_t, size_t> wa_to_vec;
        for (size_t i = 0; i < wave_banks_.size(); ++i) {
            wa_to_vec[wave_banks_[i].index] = i;
        }
        std::vector<std::vector<std::vector<std::string>>> collected(wave_banks_.size());
        for (size_t i = 0; i < wave_banks_.size(); ++i) {
            collected[i].resize(wave_banks_[i].swav_count);
        }

        const uint32_t sa_info_rel = read_u32(sdat_data_.data() + info_off + 8 + 1 * 4);
        const uint32_t sa_symb_rel = read_u32(sdat_data_.data() + symb_off + 8 + 1 * 4);
        if (sa_info_rel != 0 && sa_symb_rel != 0) {
            const size_t info_base = static_cast<size_t>(info_off) + sa_info_rel;
            const size_t symb_base = static_cast<size_t>(symb_off) + sa_symb_rel;
            const uint32_t info_cnt = read_u32(sdat_data_.data() + info_base);
            const uint32_t symb_cnt = read_u32(sdat_data_.data() + symb_base);
            const uint32_t sa_cnt = std::min(info_cnt, symb_cnt);

            for (uint32_t k = 0; k < sa_cnt; ++k) {
                const uint32_t eoff = read_u32(sdat_data_.data() + info_base + 4 + k * 4);
                if (eoff == 0 || info_off + eoff + 2 > sdat_data_.size()) continue;
                const uint16_t fid = read_u16(sdat_data_.data() + info_off + eoff);
                uint32_t foff = 0, fsz = 0;
                if (!get_fat(fid, foff, fsz) || fsz < 0x20) continue;

                const uint32_t sub_symb_rel = read_u32(sdat_data_.data() + symb_base + 4 + k * 8 + 4);
                const uint32_t sub_symb_cnt = (sub_symb_rel != 0 && symb_off + sub_symb_rel + 4 <= sdat_data_.size())
                                                  ? read_u32(sdat_data_.data() + symb_off + sub_symb_rel)
                                                  : 0;

                const uint32_t data_base = read_u32(sdat_data_.data() + foff + 0x18);
                const uint32_t n_sub = read_u32(sdat_data_.data() + foff + 0x1C);
                for (uint32_t si = 0; si < n_sub; ++si) {
                    const size_t ent = 0x20 + static_cast<size_t>(si) * 12;
                    if (ent + 6 > fsz) break;
                    const uint32_t seq_off = read_u32(sdat_data_.data() + foff + ent);
                    const uint16_t bank_id = read_u16(sdat_data_.data() + foff + ent + 4);
                    if (seq_off == 0xFFFFFFFFu || bank_id >= banks.size()) continue;

                    const size_t seq_pos = static_cast<size_t>(data_base) + seq_off;
                    if (seq_pos >= fsz || sdat_data_[foff + seq_pos] == 0xFFu) continue; // Empty/silent SE slot

                    std::string se_name;
                    if (sub_symb_rel != 0 && si < sub_symb_cnt) {
                        const uint32_t soff = read_u32(sdat_data_.data() + symb_off + sub_symb_rel + 4 + si * 4);
                        if (soff != 0) se_name = read_cstr(sdat_data_, symb_off + soff);
                    }
                    if (se_name.empty()) continue;

                    // Decode initial SSEQ program change (0x81 <vlq>) before first note/end
                    uint32_t prog = 0;
                    size_t p = seq_pos;
                    const size_t end = std::min(static_cast<size_t>(fsz), seq_pos + 64);
                    while (p < end) {
                        const uint8_t op = sdat_data_[foff + p++];
                        if (op == 0xFFu || op < 0x80u) break;
                        if (op == 0x80u || op == 0x81u) {
                            uint32_t v = 0;
                            while (p < end) {
                                const uint8_t b = sdat_data_[foff + p++];
                                v = (v << 7) | (b & 0x7Fu);
                                if ((b & 0x80u) == 0) break;
                            }
                            if (op == 0x81u) prog = v;
                        } else if (op >= 0xC0u && op <= 0xD6u) {
                            p += 1;
                        } else if (op == 0xE0u || op == 0xE1u || op == 0xE3u || op == 0xFEu) {
                            p += 2;
                        } else if (op == 0x94u || op == 0x95u) {
                            p += 3;
                        } else if (op == 0x93u) {
                            p += 4;
                        } else {
                            break;
                        }
                    }

                    const auto& bk = banks[bank_id];
                    if (prog >= bk.inst_swavs.size()) continue;
                    for (const auto& [swar_slot, swav_id] : bk.inst_swavs[prog]) {
                        if (swar_slot >= 4) continue;
                        const uint16_t wa_id = bk.swars[swar_slot];
                        auto it = wa_to_vec.find(wa_id);
                        if (it == wa_to_vec.end()) continue;
                        const size_t b_vec = it->second;
                        if (swav_id >= wave_banks_[b_vec].swav_count) continue;

                        named_sfx_.emplace(se_name, std::make_pair(b_vec, static_cast<uint32_t>(swav_id)));
                        auto& list = collected[b_vec][swav_id];
                        if (std::find(list.begin(), list.end(), se_name) == list.end()) {
                            list.push_back(se_name);
                        }
                    }
                }
            }
        }

        // Format readable label for each SWAV in each wave bank
        for (size_t bi = 0; bi < wave_banks_.size(); ++bi) {
            for (uint32_t sw = 0; sw < wave_banks_[bi].swav_count; ++sw) {
                const auto& list = collected[bi][sw];
                if (list.empty()) {
                    wave_banks_[bi].swav_names[sw] = "(unreferenced)";
                } else if (list.size() == 1) {
                    wave_banks_[bi].swav_names[sw] = list[0];
                } else if (list.size() == 2) {
                    wave_banks_[bi].swav_names[sw] = list[0] + " / " + list[1];
                } else {
                    wave_banks_[bi].swav_names[sw] = list[0] + " (+" + std::to_string(list.size() - 1) + " more)";
                }
            }
        }
    }

    return true;
}

bool SdatAudioEngine::init_audio_device(std::string* err) {
    if (dev_id_ != 0) return true;

    SDL_AudioSpec want{}, have{};
    want.freq = kOutSampleRate;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = &SdatAudioEngine::audio_callback;
    want.userdata = this;

    dev_id_ = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (dev_id_ == 0) {
        if (err) *err = std::string("SDL_OpenAudioDevice failed: ") + SDL_GetError();
        return false;
    }
    SDL_PauseAudioDevice(dev_id_, 0);
    return true;
}

void SdatAudioEngine::shutdown_audio_device() {
    if (dev_id_ != 0) {
        SDL_CloseAudioDevice(dev_id_);
        dev_id_ = 0;
    }
}

bool SdatAudioEngine::decode_stream_pcm(size_t stream_idx, std::vector<int16_t>& out_stereo_44k) const {
    if (stream_idx >= streams_.size()) return false;
    const auto& si = streams_[stream_idx];
    const size_t foff = si.file_offset;
    const size_t fend = foff + si.file_size;
    if (foff + 64 > sdat_data_.size() || fend > sdat_data_.size()) return false;

    const uint32_t data_off = read_u32(sdat_data_.data() + foff + 40);
    const uint32_t num_blocks = read_u32(sdat_data_.data() + foff + 44);
    const uint32_t block_len = read_u32(sdat_data_.data() + foff + 48);
    const uint32_t block_samples = read_u32(sdat_data_.data() + foff + 52);
    const uint32_t last_block_len = read_u32(sdat_data_.data() + foff + 56);
    const uint32_t last_block_samples = read_u32(sdat_data_.data() + foff + 60);

    size_t pos = foff + data_off;
    std::vector<int16_t> left, right;
    left.reserve(si.num_samples);
    if (si.channels >= 2) right.reserve(si.num_samples);

    for (uint32_t b = 0; b < num_blocks; ++b) {
        const bool is_last = (b + 1 == num_blocks);
        const uint32_t blen = is_last ? last_block_len : block_len;
        const uint32_t bsamp = is_last ? last_block_samples : block_samples;

        for (uint8_t ch = 0; ch < si.channels; ++ch) {
            if (pos + blen > fend) break;
            if (ch == 0) {
                decode_channel_block(si.codec, sdat_data_.data() + pos, blen, left, bsamp);
            } else if (ch == 1) {
                decode_channel_block(si.codec, sdat_data_.data() + pos, blen, right, bsamp);
            }
            pos += blen;
        }
    }

    resample_to_stereo_44k(left, right, si.sample_rate, out_stereo_44k);
    return !out_stereo_44k.empty();
}

bool SdatAudioEngine::decode_swav_pcm(size_t bank_idx, uint32_t swav_idx, std::vector<int16_t>& out_stereo_44k) const {
    if (bank_idx >= wave_banks_.size()) return false;
    const auto& wb = wave_banks_[bank_idx];
    if (swav_idx >= wb.swav_count) return false;

    const size_t foff = wb.file_offset;
    const size_t fend = foff + wb.file_size;
    const uint32_t rel_off = read_u32(sdat_data_.data() + foff + 60 + swav_idx * 4);
    const size_t swav_off = foff + rel_off;
    if (swav_off + 12 > fend) return false;

    const uint8_t codec = sdat_data_[swav_off + 0];
    const uint16_t sr = read_u16(sdat_data_.data() + swav_off + 2);
    const uint16_t loop_off_words = read_u16(sdat_data_.data() + swav_off + 6);
    const uint32_t nonloop_words = read_u32(sdat_data_.data() + swav_off + 8);
    const size_t data_bytes = (static_cast<size_t>(loop_off_words) + nonloop_words) * 4;
    const size_t data_start = swav_off + 12;
    if (data_start >= fend) return false;
    const size_t avail = std::min(data_bytes, fend - data_start);

    std::vector<int16_t> mono;
    const size_t max_samp = (codec == 2) ? (avail * 2) : avail;
    mono.reserve(max_samp);
    decode_channel_block(codec, sdat_data_.data() + data_start, avail, mono, max_samp);

    std::vector<int16_t> empty_right;
    resample_to_stereo_44k(mono, empty_right, sr, out_stereo_44k);
    return !out_stereo_44k.empty();
}

bool SdatAudioEngine::play_stream(size_t stream_idx, bool loop) {
    std::vector<int16_t> pcm;
    if (!decode_stream_pcm(stream_idx, pcm)) return false;

    std::lock_guard<std::mutex> lock(mix_mutex_);
    music_.pcm = std::move(pcm);
    music_.pos = 0;
    music_.loop = loop;
    current_stream_idx_ = static_cast<int>(stream_idx);
    return true;
}

void SdatAudioEngine::stop_music() {
    std::lock_guard<std::mutex> lock(mix_mutex_);
    music_.pcm.clear();
    music_.pos = 0;
    current_stream_idx_ = -1;
}

bool SdatAudioEngine::play_sfx(size_t bank_idx, uint32_t swav_idx) {
    std::vector<int16_t> pcm;
    if (!decode_swav_pcm(bank_idx, swav_idx, pcm)) return false;

    std::lock_guard<std::mutex> lock(mix_mutex_);
    if (sfx_voices_.size() >= 12) {
        sfx_voices_.erase(sfx_voices_.begin());
    }
    ActiveVoice v;
    v.pcm = std::move(pcm);
    v.pos = 0;
    v.loop = false;
    sfx_voices_.push_back(std::move(v));
    return true;
}

bool SdatAudioEngine::play_sfx_by_name(const std::string& se_name) {
    auto it = named_sfx_.find(se_name);
    if (it == named_sfx_.end()) return false;
    return play_sfx(it->second.first, it->second.second);
}

void SdatAudioEngine::set_music_volume(float v) {
    std::lock_guard<std::mutex> lock(mix_mutex_);
    music_vol_ = std::clamp(v, 0.0f, 1.0f);
}

void SdatAudioEngine::set_sfx_volume(float v) {
    std::lock_guard<std::mutex> lock(mix_mutex_);
    sfx_vol_ = std::clamp(v, 0.0f, 1.0f);
}

void SdatAudioEngine::set_music_loop(bool loop) {
    std::lock_guard<std::mutex> lock(mix_mutex_);
    music_.loop = loop;
}

bool SdatAudioEngine::is_music_playing() const {
    std::lock_guard<std::mutex> lock(mix_mutex_);
    return !music_.pcm.empty() && current_stream_idx_ >= 0;
}

bool SdatAudioEngine::is_sfx_playing() const {
    std::lock_guard<std::mutex> lock(mix_mutex_);
    return !sfx_voices_.empty();
}

bool SdatAudioEngine::is_any_audio_playing() const {
    std::lock_guard<std::mutex> lock(mix_mutex_);
    return (!music_.pcm.empty() && current_stream_idx_ >= 0) || !sfx_voices_.empty();
}

int SdatAudioEngine::current_stream_index() const {
    std::lock_guard<std::mutex> lock(mix_mutex_);
    return current_stream_idx_;
}

float SdatAudioEngine::music_progress_sec() const {
    std::lock_guard<std::mutex> lock(mix_mutex_);
    return static_cast<float>(music_.pos) / static_cast<float>(kOutSampleRate);
}

float SdatAudioEngine::music_duration_sec() const {
    std::lock_guard<std::mutex> lock(mix_mutex_);
    return static_cast<float>(music_.pcm.size() / 2) / static_cast<float>(kOutSampleRate);
}

void SDLCALL SdatAudioEngine::audio_callback(void* userdata, Uint8* stream, int len) {
    auto* self = static_cast<SdatAudioEngine*>(userdata);
    const size_t stereo_frames = static_cast<size_t>(len) / (sizeof(int16_t) * 2);
    self->mix_audio(reinterpret_cast<int16_t*>(stream), stereo_frames);
}

void SdatAudioEngine::mix_audio(int16_t* out, size_t stereo_frames) {
    std::lock_guard<std::mutex> lock(mix_mutex_);
    std::memset(out, 0, stereo_frames * 2 * sizeof(int16_t));

    // Mix music stream
    if (!music_.pcm.empty()) {
        const size_t total_frames = music_.pcm.size() / 2;
        for (size_t i = 0; i < stereo_frames; ++i) {
            if (music_.pos >= total_frames) {
                if (music_.loop && total_frames > 0) {
                    music_.pos = 0;
                } else {
                    music_.pcm.clear();
                    current_stream_idx_ = -1;
                    break;
                }
            }
            const int32_t l = static_cast<int32_t>(music_.pcm[music_.pos * 2 + 0] * music_vol_);
            const int32_t r = static_cast<int32_t>(music_.pcm[music_.pos * 2 + 1] * music_vol_);
            out[i * 2 + 0] = static_cast<int16_t>(std::clamp(l, -32768, 32767));
            out[i * 2 + 1] = static_cast<int16_t>(std::clamp(r, -32768, 32767));
            music_.pos++;
        }
    }

    // Mix active SFX voices
    for (auto it = sfx_voices_.begin(); it != sfx_voices_.end();) {
        const size_t total_frames = it->pcm.size() / 2;
        for (size_t i = 0; i < stereo_frames && it->pos < total_frames; ++i) {
            const int32_t l = static_cast<int32_t>(out[i * 2 + 0]) +
                              static_cast<int32_t>(it->pcm[it->pos * 2 + 0] * sfx_vol_);
            const int32_t r = static_cast<int32_t>(out[i * 2 + 1]) +
                              static_cast<int32_t>(it->pcm[it->pos * 2 + 1] * sfx_vol_);
            out[i * 2 + 0] = static_cast<int16_t>(std::clamp(l, -32768, 32767));
            out[i * 2 + 1] = static_cast<int16_t>(std::clamp(r, -32768, 32767));
            it->pos++;
        }
        if (it->pos >= total_frames) {
            it = sfx_voices_.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace lb
