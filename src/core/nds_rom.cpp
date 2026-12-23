#include "core/nds_rom.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <queue>

namespace lb {

namespace {

uint16_t read_u16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t read_u32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

} // namespace

std::string NdsRom::normalize_key(const std::string& path) {
    std::string out;
    out.reserve(path.size());
    for (char c : path) {
        if (c == '\\') c = '/';
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    // Strip leading slash if present
    while (!out.empty() && out.front() == '/') {
        out.erase(out.begin());
    }
    return out;
}

bool NdsRom::open(const std::string& rom_path, std::string* err) {
    std::ifstream f(rom_path, std::ios::binary | std::ios::ate);
    if (!f) {
        if (err) *err = "Failed to open ROM file: " + rom_path;
        return false;
    }

    const std::streamsize size = f.tellg();
    if (size < 0x200) {
        if (err) *err = "ROM file too small (< 512 bytes): " + rom_path;
        return false;
    }

    rom_data_.resize(static_cast<size_t>(size));
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(rom_data_.data()), size)) {
        if (err) *err = "Failed to read ROM contents";
        return false;
    }

    rom_path_ = rom_path;
    title_.assign(reinterpret_cast<const char*>(rom_data_.data()), 12);
    while (!title_.empty() && title_.back() == '\0') title_.pop_back();
    game_code_.assign(reinterpret_cast<const char*>(rom_data_.data() + 0x0C), 4);

    const uint32_t fnt_off = read_u32(rom_data_.data() + 0x40);
    const uint32_t fnt_size = read_u32(rom_data_.data() + 0x44);
    const uint32_t fat_off = read_u32(rom_data_.data() + 0x48);
    const uint32_t fat_size = read_u32(rom_data_.data() + 0x4C);

    if (fnt_off + fnt_size > rom_data_.size() || fat_off + fat_size > rom_data_.size()) {
        if (err) *err = "Invalid FNT/FAT table bounds in NDS header";
        return false;
    }

    const uint32_t fat_count = fat_size / 8;
    const uint16_t dir_count = read_u16(rom_data_.data() + fnt_off + 6);

    std::vector<std::string> dir_paths(dir_count);
    std::queue<uint16_t> q;
    q.push(0);

    files_.clear();
    index_.clear();

    while (!q.empty()) {
        const uint16_t dir_idx = q.front();
        q.pop();

        const uint32_t main_entry = fnt_off + static_cast<uint32_t>(dir_idx) * 8;
        const uint32_t sub_off = read_u32(rom_data_.data() + main_entry);
        uint16_t cur_file_id = read_u16(rom_data_.data() + main_entry + 4);

        size_t pos = fnt_off + sub_off;
        while (pos < rom_data_.size()) {
            const uint8_t type_len = rom_data_[pos++];
            if (type_len == 0) break;

            const bool is_dir = (type_len & 0x80) != 0;
            const uint8_t name_len = type_len & 0x7F;
            if (pos + name_len > rom_data_.size()) break;

            std::string name(reinterpret_cast<const char*>(rom_data_.data() + pos), name_len);
            pos += name_len;

            std::string rel = dir_paths[dir_idx].empty() ? name : (dir_paths[dir_idx] + "/" + name);

            if (is_dir) {
                if (pos + 2 > rom_data_.size()) break;
                const uint16_t sub_dir_id = read_u16(rom_data_.data() + pos);
                pos += 2;
                if (sub_dir_id >= 0xF000) {
                    const uint16_t sub_idx = static_cast<uint16_t>(sub_dir_id - 0xF000);
                    if (sub_idx < dir_count) {
                        dir_paths[sub_idx] = rel;
                        q.push(sub_idx);
                    }
                }
            } else {
                if (cur_file_id < fat_count) {
                    const uint32_t f_start = read_u32(rom_data_.data() + fat_off + cur_file_id * 8);
                    const uint32_t f_end = read_u32(rom_data_.data() + fat_off + cur_file_id * 8 + 4);
                    NitroFileEntry entry;
                    entry.file_id = cur_file_id;
                    entry.path = rel;
                    entry.rom_offset = f_start;
                    entry.size = (f_end >= f_start) ? (f_end - f_start) : 0;

                    index_[normalize_key(rel)] = files_.size();
                    files_.push_back(std::move(entry));
                }
                cur_file_id++;
            }
        }
    }

    return true;
}

bool NdsRom::exists(const std::string& nitro_path) const {
    return index_.find(normalize_key(nitro_path)) != index_.end();
}

bool NdsRom::read_file(const std::string& nitro_path, std::vector<uint8_t>& out, std::string* err) const {
    auto it = index_.find(normalize_key(nitro_path));
    if (it == index_.end()) {
        if (err) *err = "NitroFS file not found: " + nitro_path;
        return false;
    }
    const auto& entry = files_[it->second];
    if (static_cast<size_t>(entry.rom_offset) + entry.size > rom_data_.size()) {
        if (err) *err = "NitroFS file out of ROM bounds: " + nitro_path;
        return false;
    }
    out.assign(rom_data_.begin() + entry.rom_offset,
               rom_data_.begin() + entry.rom_offset + entry.size);
    return true;
}

std::vector<std::string> NdsRom::list_prefix(const std::string& prefix) const {
    const std::string norm_prefix = normalize_key(prefix);
    std::vector<std::string> res;
    for (const auto& f : files_) {
        std::string key = normalize_key(f.path);
        if (key.rfind(norm_prefix, 0) == 0) {
            res.push_back(f.path);
        }
    }
    std::sort(res.begin(), res.end());
    return res;
}

} // namespace lb
