#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace lb {

struct NitroFileEntry {
    uint16_t file_id = 0;
    std::string path;      // Normalized forward-slash path, e.g. "Maps/ck1_1.map"
    uint32_t rom_offset = 0;
    uint32_t size = 0;
};

class NdsRom {
public:
    bool open(const std::string& rom_path, std::string* err = nullptr);

    const std::string& title() const { return title_; }
    const std::string& game_code() const { return game_code_; }
    const std::vector<NitroFileEntry>& files() const { return files_; }

    // Case-insensitive lookup by NitroFS path (e.g. "Maps/ck1_1.map" or "KingTileset.NCGR")
    bool exists(const std::string& nitro_path) const;
    bool read_file(const std::string& nitro_path, std::vector<uint8_t>& out, std::string* err = nullptr) const;

    // List all files whose normalized path starts with prefix (case-insensitive)
    std::vector<std::string> list_prefix(const std::string& prefix) const;

    // Decompress and return the ARM9 binary directly from the loaded NDS ROM (Nitro BLZ).
    bool read_arm9_decompressed(std::vector<uint8_t>& out, uint32_t& out_ram_base, std::string* err = nullptr) const;

private:
    static std::string normalize_key(const std::string& path);

    std::string rom_path_;
    std::string title_;
    std::string game_code_;
    std::vector<uint8_t> rom_data_;
    std::vector<NitroFileEntry> files_;
    std::unordered_map<std::string, size_t> index_;
    mutable std::vector<uint8_t> arm9_decomp_cache_;
    mutable uint32_t arm9_ram_base_ = 0;
};

} // namespace lb
