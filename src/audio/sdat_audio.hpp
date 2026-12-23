#pragma once

#include "core/nds_rom.hpp"

#include <SDL.h>

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lb {

struct SdatStreamInfo {
    uint32_t index = 0;
    uint16_t file_id = 0;
    std::string name;
    uint32_t file_offset = 0;
    uint32_t file_size = 0;
    uint8_t codec = 0;      // 0 = PCM8, 1 = PCM16, 2 = IMA-ADPCM
    uint8_t channels = 1;
    uint16_t sample_rate = 22050;
    uint32_t num_samples = 0;
    float duration_sec = 0.0f;
};

struct SdatWaveBankInfo {
    uint32_t index = 0;
    uint16_t file_id = 0;
    std::string name;
    uint32_t file_offset = 0;
    uint32_t file_size = 0;
    uint32_t swav_count = 0;
    std::vector<std::string> swav_names; // Resolved from SDAT SYMB SEQARC -> SSAR -> SBNK
};

class SdatAudioEngine {
public:
    ~SdatAudioEngine();

    // Parse SDAT metadata from ROM (can run headless without opening an audio device)
    bool load_from_rom(const NdsRom& rom, std::string* err = nullptr);

    // Open SDL2 audio output device (44100 Hz stereo S16)
    bool init_audio_device(std::string* err = nullptr);
    void shutdown_audio_device();

    const std::vector<SdatStreamInfo>& streams() const { return streams_; }
    const std::vector<SdatWaveBankInfo>& wave_banks() const { return wave_banks_; }

    // Decode a STRM or SWAV to 44100 Hz stereo S16 interleaved PCM
    bool decode_stream_pcm(size_t stream_idx, std::vector<int16_t>& out_stereo_44k) const;
    bool decode_swav_pcm(size_t bank_idx, uint32_t swav_idx, std::vector<int16_t>& out_stereo_44k) const;

    // Playback controls
    bool play_stream(size_t stream_idx, bool loop = true);
    void stop_music();
    bool play_sfx(size_t bank_idx, uint32_t swav_idx);
    bool play_sfx_by_name(const std::string& se_name);

    void set_music_volume(float v);
    void set_sfx_volume(float v);
    void set_music_loop(bool loop);

    bool is_music_playing() const;
    bool is_sfx_playing() const;
    bool is_any_audio_playing() const;
    int current_stream_index() const;
    float music_progress_sec() const;
    float music_duration_sec() const;

private:
    static void SDLCALL audio_callback(void* userdata, Uint8* stream, int len);
    void mix_audio(int16_t* out, size_t stereo_frames);

    struct ActiveVoice {
        std::vector<int16_t> pcm; // 44100 Hz stereo interleaved
        size_t pos = 0;           // In stereo frames (index = pos * 2)
        bool loop = false;
    };

    std::vector<uint8_t> sdat_data_;
    std::vector<SdatStreamInfo> streams_;
    std::vector<SdatWaveBankInfo> wave_banks_;
    std::unordered_map<std::string, std::pair<size_t, uint32_t>> named_sfx_;

    SDL_AudioDeviceID dev_id_ = 0;
    mutable std::mutex mix_mutex_;
    ActiveVoice music_;
    int current_stream_idx_ = -1;
    std::vector<ActiveVoice> sfx_voices_;
    float music_vol_ = 0.7f;
    float sfx_vol_ = 0.85f;
};

} // namespace lb
