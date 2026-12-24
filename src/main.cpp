#include "audio/sdat_audio.hpp"
#include "core/nds_rom.hpp"
#include "core/pmoc.hpp"
#include "data/game_data.hpp"
#include "gfx/model_renderer.hpp"
#include "gfx/nitro_gfx.hpp"
#include "gfx/nsbca.hpp"
#include "gfx/nsbmd.hpp"
#include "gfx/sprite_bank.hpp"
#include "map/map_loader.hpp"
#include "sim/rts_sim.hpp"

#include <SDL.h>
#include <SDL_opengl.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#include <dwmapi.h>
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct GlTexture {
    GLuint id = 0;
    int width = 0;
    int height = 0;

    void destroy() {
        if (id != 0) {
            glDeleteTextures(1, &id);
            id = 0;
        }
        width = 0;
        height = 0;
    }

    void upload_rgba(int w, int h, const std::vector<uint8_t>& rgba) {
        if (id == 0) {
            glGenTextures(1, &id);
        }
        width = w;
        height = h;
        glBindTexture(GL_TEXTURE_2D, id);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        glBindTexture(GL_TEXTURE_2D, 0);
    }
};

std::string u8_to_str(const std::u8string& s) {
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

std::filesystem::path str_to_path(const std::string& s) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

std::filesystem::path get_exe_dir() {
    namespace fs = std::filesystem;
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 4]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len > 0 && len < std::size(buf)) {
        return fs::path(buf).parent_path();
    }
#endif
    std::error_code ec;
    return fs::current_path(ec);
}

std::filesystem::path get_rom_config_path() {
    return get_exe_dir() / "rom_path.txt";
}

std::string load_saved_rom_path() {
    namespace fs = std::filesystem;
    std::ifstream f(get_rom_config_path(), std::ios::binary);
    if (!f) return {};
    std::string line;
    std::getline(f, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
        line.pop_back();
    }
    std::error_code ec;
    if (!line.empty() && fs::is_regular_file(str_to_path(line), ec)) {
        return line;
    }
    return {};
}

void save_rom_path(const std::string& rom_path) {
    std::ofstream f(get_rom_config_path(), std::ios::binary | std::ios::trunc);
    if (f) {
        f << rom_path << "\n";
    }
}

std::string find_default_rom() {
    namespace fs = std::filesystem;

    // 1. Check remembered ROM path from rom_path.txt next to executable
    if (std::string saved = load_saved_rom_path(); !saved.empty()) {
        return saved;
    }

    // 2. Auto-detect any .nds file in working dir, parent dirs, or executable dir
    const fs::path exe_dir = get_exe_dir();
    const std::vector<fs::path> search_dirs = {
        fs::path("."), fs::path(".."), fs::path("../.."), exe_dir, exe_dir.parent_path()
    };
    for (const auto& dir : search_dirs) {
        std::error_code ec;
        if (dir.empty() || !fs::exists(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string ext = u8_to_str(entry.path().extension().u8string());
            for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".nds") {
                return u8_to_str(entry.path().u8string());
            }
        }
    }
    return {};
}

#ifdef _WIN32
std::string pick_rom_file_dialog() {
    wchar_t file_buf[4096]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = L"Nintendo DS ROM (*.nds)\0*.nds\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file_buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(file_buf));
    ofn.lpstrTitle = L"Select LEGO Battles Nintendo DS ROM (.nds)";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, file_buf, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, file_buf, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

void show_error_dialog(const std::string& title, const std::string& msg) {
    auto to_wide = [](const std::string& s) {
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
        std::wstring w(n > 1 ? static_cast<size_t>(n - 1) : 0, L'\0');
        if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
        return w;
    };
    MessageBoxW(nullptr, to_wide(msg).c_str(), to_wide(title).c_str(), MB_OK | MB_ICONERROR);
}
#endif

// Zero-allocation case-insensitive substring match
bool contains_ci(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    if (needle.size() > haystack.size()) return false;
    const size_t limit = haystack.size() - needle.size();
    for (size_t i = 0; i <= limit; ++i) {
        size_t j = 0;
        while (j < needle.size() &&
               std::tolower(static_cast<unsigned char>(haystack[i + j])) ==
                   std::tolower(static_cast<unsigned char>(needle[j]))) {
            ++j;
        }
        if (j == needle.size()) return true;
    }
    return false;
}

const char* terrain_type_name(uint8_t val) {
    switch (val) {
        case 0: return "Grass";
        case 1: return "Tree";
        case 2: return "Dirt";
        case 3: return "Water";
        case 4: return "Special";
        case 5: return "Cliff";
        default: return "Other";
    }
}

ImU32 terrain_debug_color(uint8_t val) {
    switch (val) {
        case 0: return IM_COL32(50, 200, 70, 95);    // Grass (walkable)
        case 1: return IM_COL32(25, 130, 45, 115);   // Tree
        case 2: return IM_COL32(210, 185, 110, 105); // Dirt / Bridge (walkable)
        case 3: return IM_COL32(30, 120, 245, 115);  // Water (ships only)
        case 4: return IM_COL32(150, 60, 220, 115);  // Special
        case 5: return IM_COL32(230, 75, 45, 120);   // Cliff / High plateau (impassable)
        default: {
            const uint8_t r = static_cast<uint8_t>((val * 73) & 255);
            const uint8_t g = static_cast<uint8_t>((val * 151) & 255);
            const uint8_t b = static_cast<uint8_t>((val * 211) & 255);
            return IM_COL32(r, g, b, 115);
        }
    }
}

ImU32 continent_debug_color(uint8_t id) {
    if (id == 0) return IM_COL32(0, 0, 0, 0);
    static const ImU32 palette[] = {
        IM_COL32(255, 80, 80, 100),
        IM_COL32(80, 255, 80, 100),
        IM_COL32(80, 160, 255, 100),
        IM_COL32(255, 220, 60, 100),
        IM_COL32(240, 90, 240, 100),
        IM_COL32(60, 240, 230, 100),
        IM_COL32(255, 150, 60, 100),
        IM_COL32(180, 255, 90, 100),
    };
    return palette[(id - 1) % (sizeof(palette) / sizeof(palette[0]))];
}

ImU32 player_slot_color(uint8_t slot) {
    switch (slot) {
        case 0: return IM_COL32(60, 150, 255, 235);  // Player 1 (Blue)
        case 1: return IM_COL32(235, 70, 70, 235);   // Enemy / Player 2 (Red)
        case 2: return IM_COL32(245, 200, 50, 235);  // Neutral / Player 3 (Gold)
        case 3: return IM_COL32(70, 220, 100, 235);  // Player 4 (Green)
        default: return IM_COL32(200, 200, 200, 220);
    }
}

int run_verify_all(const lb::NdsRom& rom) {
    // 1. ARM9 Nitro BLZ decompression
    std::vector<uint8_t> arm9;
    uint32_t arm9_base = 0;
    std::string arm9_err;
    if (!rom.read_arm9_decompressed(arm9, arm9_base, &arm9_err) || arm9.empty()) {
        std::cerr << "[FAIL] ARM9 BLZ: " << arm9_err << "\n";
        return 1;
    }

    // 2. GameData (LOC, Entities.ebp, Factions.fbp)
    lb::GameData game_data;
    std::string gd_err;
    if (!lb::load_game_data_from_rom(rom, game_data, &gd_err)) {
        std::cerr << "[FAIL] GameData: " << gd_err << "\n";
        return 1;
    }

    // 3. Maps, tilesets, tree auto-tiling, walls, and EVNT entity/asset resolution
    const auto maps = rom.list_prefix("Maps/");
    int passed = 0;
    int failed = 0;
    size_t total_units = 0, total_items = 0, total_trigs = 0, total_trees = 0, total_walls = 0;
    size_t tree_misses = 0;
    size_t resolved_2d = 0, resolved_3d = 0, resolved_bridge_gate = 0, unresolved_units = 0;
    for (const auto& mp : maps) {
        if (mp.size() < 4 || mp.compare(mp.size() - 4, 4, ".map") != 0) continue;
        lb::LoadedMap loaded;
        std::string err;
        if (!lb::load_map_from_rom(rom, mp, loaded, &err)) {
            std::cerr << "[FAIL] " << mp << ": " << err << "\n";
            failed++;
            continue;
        }
        int w = 0, h = 0;
        auto rgba = lb::render_map_rgba(loaded, w, h);
        if (w <= 0 || h <= 0 || rgba.size() != static_cast<size_t>(w) * h * 4) {
            std::cerr << "[FAIL] " << mp << ": render buffer mismatch\n";
            failed++;
            continue;
        }
        for (size_t i = 0; i < loaded.tree_layer.size(); ++i) {
            if (loaded.tree_layer[i] != 0 && loaded.tree_metatile_ids[i] == 0xFFFFu) {
                tree_misses++;
            }
        }
        for (const auto& u : loaded.placed_units) {
            const lb::EntityBlueprint* bp = game_data.find_by_theme_and_role(
                loaded.tileset_name, u.player_slot, u.role_cat, u.unit_index);
            if (!bp) {
                unresolved_units++;
            } else if (u.role_cat == 17 || u.role_cat == 18) {
                resolved_bridge_gate++;
            } else if (bp->asset_path.rfind("Models/", 0) == 0) {
                if (rom.exists(bp->asset_path + ".nsbmd")) resolved_3d++;
                else unresolved_units++;
            } else if (bp->asset_path.rfind("Sprites/", 0) == 0) {
                const bool ok = rom.exists(bp->asset_path + ".NCBR") ||
                                rom.exists(bp->asset_path + "_w0.NCBR") ||
                                rom.exists(bp->asset_path + "_0.NCBR");
                if (ok) resolved_2d++;
                else unresolved_units++;
            } else {
                unresolved_units++;
            }
        }
        total_units += loaded.placed_units.size();
        total_items += loaded.placed_items.size();
        total_trigs += loaded.triggers.size();
        total_trees += loaded.tree_count;
        total_walls += loaded.placed_walls.size();
        passed++;
    }

    // 4. All 2D Sprites/*.NCBR + Sprites/KingFaction.NCLR
    std::vector<uint8_t> pal_raw;
    lb::NitroPalette faction_pal;
    if (!rom.read_file("Sprites/KingFaction.NCLR", pal_raw) || !lb::parse_nclr(pal_raw, faction_pal)) {
        std::cerr << "[FAIL] Sprites/KingFaction.NCLR\n";
        return 1;
    }
    size_t ncbr_total = 0, ncbr_ok = 0;
    for (const auto& p : rom.list_prefix("Sprites/")) {
        if (p.size() < 5) continue;
        std::string tail = p.substr(p.size() - 5);
        for (char& c : tail) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (tail != ".ncbr") continue;
        ncbr_total++;
        std::vector<uint8_t> raw, dec;
        lb::NitroTilesetGfx gfx;
        if (rom.read_file(p, raw) && lb::decompress_pmoc_if_needed(raw, dec) && lb::parse_ncgr(dec, gfx) &&
            gfx.tiles_x > 0 && gfx.tiles_y > 0) {
            ncbr_ok++;
        } else {
            std::cerr << "[FAIL] NCBR " << p << "\n";
        }
    }

    std::cout << "ARM9 BLZ: decompressed " << arm9.size() << " B @ 0x" << std::hex << arm9_base << std::dec << " OK\n"
              << "Verified " << passed << " maps OK, " << failed << " failed (ROM: "
              << rom.title() << " / " << rom.game_code() << ")\n"
              << "GameData: " << game_data.loc_strings.size() << " strings, "
              << game_data.entities.size() << " entities, "
              << game_data.factions.size() << " factions\n"
              << "Map objects: " << total_units << " units/bldgs ("
              << resolved_2d << " 2D, " << resolved_3d << " 3D, " << resolved_bridge_gate
              << " bridges/gates, " << unresolved_units << " unresolved), "
              << total_items << " collectibles, " << total_trigs << " triggers, "
              << total_trees << " trees (" << tree_misses << " misses), " << total_walls << " walls\n"
              << "2D Sprites: " << ncbr_ok << "/" << ncbr_total << " NCBR sheets + KingFaction.NCLR ("
              << faction_pal.colors.size() << " colors) OK\n";

    // 5. Audio SDAT (STRM music + SWAR/SWAV SFX)
    lb::SdatAudioEngine audio;
    std::string aerr;
    if (!audio.load_from_rom(rom, &aerr)) {
        std::cerr << "[FAIL] SDAT: " << aerr << "\n";
        return 1;
    }
    size_t strm_ok = 0, swav_ok = 0;
    std::vector<int16_t> pcm;
    for (size_t i = 0; i < audio.streams().size(); ++i) {
        if (audio.decode_stream_pcm(i, pcm)) strm_ok++;
    }
    for (size_t b = 0; b < audio.wave_banks().size(); ++b) {
        for (uint32_t s = 0; s < audio.wave_banks()[b].swav_count; ++s) {
            if (audio.decode_swav_pcm(b, s, pcm)) swav_ok++;
        }
    }
    std::cout << "Audio SDAT: " << strm_ok << "/" << audio.streams().size() << " music streams, "
              << swav_ok << " SFX waveforms decoded OK\n";

    // 6. 3D NSBMD models & NSBCA skeletal animations
    size_t mdl_total = 0, mdl_ok = 0, mdl_tris = 0, mdl_tex = 0;
    size_t anim_total = 0, anim_ok = 0, anim_frames = 0;
    for (const auto& f : rom.files()) {
        if (f.path.size() >= 6) {
            std::string tail = f.path.substr(f.path.size() - 6);
            for (char& c : tail) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (tail == ".nsbmd") {
                mdl_total++;
                lb::NsbmdModel m;
                std::string merr;
                if (lb::load_nsbmd_from_rom(rom, f.path, m, &merr)) {
                    mdl_ok++;
                    mdl_tris += m.total_triangles();
                    mdl_tex += m.textures.size();
                } else {
                    std::cerr << "[FAIL] NSBMD " << f.path << ": " << merr << "\n";
                }
            } else if (tail == ".nsbca") {
                anim_total++;
                lb::NsbcaAnim a;
                std::string anim_err;
                if (lb::load_nsbca_from_rom(rom, f.path, a, &anim_err)) {
                    anim_ok++;
                    anim_frames += static_cast<size_t>(a.num_frames);
                } else {
                    std::cerr << "[FAIL] NSBCA " << f.path << ": " << anim_err << "\n";
                }
            }
        }
    }
    std::cout << "3D NSBMD: " << mdl_ok << "/" << mdl_total << " models decoded OK ("
              << mdl_tris << " triangles, " << mdl_tex << " textures)\n";
    std::cout << "3D NSBCA: " << anim_ok << "/" << anim_total << " animations decoded OK ("
              << anim_frames << " total frames)\n";
    return (failed == 0 && tree_misses == 0 && unresolved_units == 0 &&
            ncbr_ok == ncbr_total && strm_ok == audio.streams().size() &&
            mdl_ok == mdl_total && anim_ok == anim_total) ? 0 : 1;
}

} // namespace

#ifndef LB_VERSION_STRING
#define LB_VERSION_STRING "0.0.1.4"
#endif

int main(int argc, char** argv) {
    std::string rom_path;
    bool verify_all = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--verify-all") {
            verify_all = true;
        } else if (arg == "--version" || arg == "-v") {
            std::cout << "LEGO Battles PC Port v" << LB_VERSION_STRING << "\n";
            return 0;
        } else {
            rom_path = arg;
        }
    }

    bool rom_from_cli = !rom_path.empty();
    if (rom_path.empty()) {
        rom_path = find_default_rom();
    }

    lb::NdsRom rom;
    std::string err;
    auto is_valid_lego_battles_rom = [&](const lb::NdsRom& r) {
        return r.exists("BP/Entities.ebp") && r.exists("BP/Factions.fbp") && !r.list_prefix("Maps/").empty();
    };

    bool rom_loaded = false;
    if (!rom_path.empty() && rom.open(rom_path, &err) && is_valid_lego_battles_rom(rom)) {
        rom_loaded = true;
    }

#ifdef _WIN32
    if (!rom_loaded && !verify_all) {
        if (rom_from_cli) {
            show_error_dialog("LEGO Battles — Invalid ROM",
                              "Could not load a valid LEGO Battles ROM from:\n" + rom_path +
                              (err.empty() ? "\n\nPlease select your LEGO Battles (.nds) ROM." : ("\n\n" + err)));
        }
        while (!rom_loaded) {
            const std::string picked = pick_rom_file_dialog();
            if (picked.empty()) {
                return 0; // User cancelled the file picker
            }
            err.clear();
            if (rom.open(picked, &err) && is_valid_lego_battles_rom(rom)) {
                rom_path = picked;
                save_rom_path(rom_path);
                rom_loaded = true;
            } else {
                const std::string detail = err.empty()
                    ? "The selected file is not a valid LEGO Battles Nintendo DS ROM."
                    : err;
                show_error_dialog("LEGO Battles — Invalid ROM", detail + "\n\nPlease select a valid LEGO Battles (.nds) ROM.");
            }
        }
    }
#endif

    if (!rom_loaded) {
        std::cerr << "Error opening ROM: " << (err.empty() ? "No valid LEGO Battles .nds ROM found" : err) << "\n";
        return 1;
    }

    if (verify_all) {
        return run_verify_all(rom);
    }

    lb::GameData game_data;
    if (!lb::load_game_data_from_rom(rom, game_data, &err)) {
        std::cerr << "Error loading GameData (LOC/Entities/Factions): " << err << "\n";
        return 1;
    }

    std::vector<std::string> map_paths;
    for (const auto& p : rom.list_prefix("Maps/")) {
        if (p.size() >= 4 && p.compare(p.size() - 4, 4, ".map") == 0) {
            map_paths.push_back(p);
        }
    }
    if (map_paths.empty()) {
        std::cerr << "No .map files found in ROM!\n";
        return 1;
    }

    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER) != 0) {
        std::cerr << "SDL_Init error: " << SDL_GetError() << "\n";
        return 1;
    }

    lb::SdatAudioEngine audio_engine;
    std::string audio_err;
    if (!audio_engine.load_from_rom(rom, &audio_err) || !audio_engine.init_audio_device(&audio_err)) {
        std::cerr << "Warning: Audio disabled (" << audio_err << ")\n";
    }

    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);

    SDL_Rect usable{};
    int init_w = 1280;
    int init_h = 760;
    if (SDL_GetDisplayUsableBounds(0, &usable) == 0) {
        init_w = std::clamp(usable.w - 80, 800, 1280);
        init_h = std::clamp(usable.h - 80, 600, 780);
    }

    SDL_Window* window = SDL_CreateWindow(
        "LEGO Battles PC Port v" LB_VERSION_STRING " - Debugger",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        init_w, init_h,
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI
    );
    if (!window) {
        std::cerr << "SDL_CreateWindow error: " << SDL_GetError() << "\n";
        SDL_Quit();
        return 1;
    }

    SDL_GLContext gl_ctx = SDL_GL_CreateContext(window);
    SDL_GL_MakeCurrent(window, gl_ctx);

    // Sync modes: 0 = Driver VSync (default; optimal with Windows 11 DXGI-layered OpenGL), 1 = DWM Sync, 2 = Uncapped
    int sync_mode = 0;
    auto apply_sync_mode = [&](int mode) {
        sync_mode = mode;
        if (mode == 0) {
            SDL_GL_SetSwapInterval(1);
        } else {
            SDL_GL_SetSwapInterval(0);
        }
    };
    apply_sync_mode(0);

    const char* gl_renderer_c = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const std::string gl_renderer = gl_renderer_c ? gl_renderer_c : "Unknown GPU";

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui_ImplSDL2_InitForOpenGL(window, gl_ctx);
    ImGui_ImplOpenGL3_Init("#version 130");

    lb::SpriteBank sprite_bank;
    if (!sprite_bank.init(rom, &err)) {
        std::cerr << "Warning: SpriteBank init failed: " << err << "\n";
    }

    lb::ModelRenderer3D model_renderer;
    if (!model_renderer.init(rom, &err)) {
        std::cerr << "Warning: ModelRenderer3D init failed: " << err << "\n";
    }

    std::vector<std::string> nsbmd_paths;
    for (const auto& f : rom.files()) {
        if (f.path.size() >= 6) {
            std::string tail = f.path.substr(f.path.size() - 6);
            for (char& c : tail) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (tail == ".nsbmd") nsbmd_paths.push_back(f.path);
        }
    }
    // Sort real Models/*.nsbmd first, leftover root dev copies last
    std::sort(nsbmd_paths.begin(), nsbmd_paths.end(), [](const std::string& a, const std::string& b) {
        const bool am = (a.rfind("Models/", 0) == 0);
        const bool bm = (b.rfind("Models/", 0) == 0);
        if (am != bm) return am > bm;
        return a < b;
    });

    lb::LoadedMap current_map;
    lb::RtsSim sim;
    std::vector<size_t> sim_draw_order;
    bool play_mode = false;
    bool show_sim_paths = true;
    bool box_selecting = false;
    ImVec2 box_start(0.0f, 0.0f);
    GlTexture map_tex;
    GlTexture terrain_tex;
    GlTexture continent_tex;
    GlTexture atlas_tex;
    struct ResolvedUnit {
        const lb::EntityBlueprint* bp = nullptr;
        const char* label = "";
    };
    std::vector<ResolvedUnit> resolved_units;
    std::vector<size_t> sorted_unit_order;
    int selected_map_idx = 0;
    std::string status_msg;

    constexpr float kSidebarWidth = 336.0f;
    float cam_x = 0.0f;
    float cam_y = 0.0f;
    float zoom = 1.0f;
    bool is_fullscreen = false;

    auto toggle_fullscreen = [&]() {
        is_fullscreen = !is_fullscreen;
        SDL_SetWindowFullscreen(window, is_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    };

    auto fit_camera = [&](int win_w, int win_h) {
        const float left_edge = play_mode ? 0.0f : kSidebarWidth;
        const float view_w = std::max(200.0f, static_cast<float>(win_w) - left_edge);
        const float view_h = std::max(200.0f, static_cast<float>(win_h));
        if (map_tex.width > 0 && map_tex.height > 0) {
            const float zx = view_w / static_cast<float>(map_tex.width);
            const float zy = view_h / static_cast<float>(map_tex.height);
            zoom = std::clamp(std::min(zx, zy) * 0.95f, 0.25f, 4.0f);
            cam_x = left_edge + (view_w - map_tex.width * zoom) * 0.5f;
            cam_y = (view_h - map_tex.height * zoom) * 0.5f;
        }
    };

    bool show_trees = true;
    bool show_walls = true;

    auto rebuild_map_texture = [&]() {
        if (current_map.width == 0 || current_map.height == 0) return;
        int w = 0, h = 0;
        auto rgba = lb::render_map_rgba(current_map, w, h, show_trees, show_walls);
        map_tex.upload_rgba(w, h, rgba);
    };

    auto select_map = [&](int idx) {
        if (idx < 0 || idx >= static_cast<int>(map_paths.size())) return;
        std::string load_err;
        lb::LoadedMap next;
        if (!lb::load_map_from_rom(rom, map_paths[idx], next, &load_err)) {
            status_msg = "Load failed: " + load_err;
            return;
        }
        selected_map_idx = idx;
        current_map = std::move(next);
        rebuild_map_texture();

        // Pre-bake Layer 0 (Terrain) and Layer 2 (Continent) debug overlays as tiny 1-quad textures
        const size_t cells = static_cast<size_t>(current_map.width) * current_map.height;
        std::vector<uint8_t> terr_rgba(cells * 4, 0);
        std::vector<uint8_t> cont_rgba(cells * 4, 0);
        for (size_t i = 0; i < cells; ++i) {
            const ImU32 tc = terrain_debug_color(current_map.terrain_layer[i]);
            terr_rgba[i * 4 + 0] = static_cast<uint8_t>((tc >> IM_COL32_R_SHIFT) & 0xFF);
            terr_rgba[i * 4 + 1] = static_cast<uint8_t>((tc >> IM_COL32_G_SHIFT) & 0xFF);
            terr_rgba[i * 4 + 2] = static_cast<uint8_t>((tc >> IM_COL32_B_SHIFT) & 0xFF);
            terr_rgba[i * 4 + 3] = static_cast<uint8_t>((tc >> IM_COL32_A_SHIFT) & 0xFF);

            const ImU32 cc = continent_debug_color(current_map.continent_layer[i]);
            cont_rgba[i * 4 + 0] = static_cast<uint8_t>((cc >> IM_COL32_R_SHIFT) & 0xFF);
            cont_rgba[i * 4 + 1] = static_cast<uint8_t>((cc >> IM_COL32_G_SHIFT) & 0xFF);
            cont_rgba[i * 4 + 2] = static_cast<uint8_t>((cc >> IM_COL32_B_SHIFT) & 0xFF);
            cont_rgba[i * 4 + 3] = static_cast<uint8_t>((cc >> IM_COL32_A_SHIFT) & 0xFF);
        }
        terrain_tex.upload_rgba(current_map.width, current_map.height, terr_rgba);
        continent_tex.upload_rgba(current_map.width, current_map.height, cont_rgba);

        // Pre-resolve blueprint pointers & labels for placed units once (avoids per-frame scans)
        resolved_units.resize(current_map.placed_units.size());
        sorted_unit_order.resize(current_map.placed_units.size());
        for (size_t i = 0; i < current_map.placed_units.size(); ++i) {
            const auto& u = current_map.placed_units[i];
            const lb::EntityBlueprint* bp = game_data.find_by_theme_and_role(current_map.tileset_name, u.player_slot, u.role_cat, u.unit_index);
            resolved_units[i].bp = bp;
            resolved_units[i].label = (bp && !bp->display_name.empty())
                                          ? bp->display_name.c_str()
                                          : lb::GameData::role_category_name(u.role_cat);
            sorted_unit_order[i] = i;
        }
        // Altitude + Y-sort once per map load: Ground/Water/Buildings first, flying Air units (bp->is_air) ALWAYS on top
        // (matches ARM9 FUN_0203b3ac +0xBF depth boost for Air units!)
        std::sort(sorted_unit_order.begin(), sorted_unit_order.end(), [&](size_t a, size_t b) {
            const bool a_air = (resolved_units[a].bp && resolved_units[a].bp->is_air);
            const bool b_air = (resolved_units[b].bp && resolved_units[b].bp->is_air);
            if (a_air != b_air) return !a_air;
            const auto& ua = current_map.placed_units[a];
            const auto& ub = current_map.placed_units[b];
            if (ua.y != ub.y) return ua.y < ub.y;
            return ua.x < ub.x;
        });

        sim.reset_from_map(current_map, game_data);

        int aw = 0, ah = 0;
        auto atlas_rgba = lb::render_tileset_atlas_rgba(current_map.tileset_gfx, current_map.tileset_pal, aw, ah);
        atlas_tex.upload_rgba(aw, ah, atlas_rgba);

        status_msg = "Loaded " + current_map.nitro_path;
        int win_w = 1280, win_h = 760;
        SDL_GetWindowSize(window, &win_w, &win_h);
        fit_camera(win_w, win_h);
    };

    select_map(0);

    bool show_grid = false;
    bool show_terrain_overlay = false;
    bool show_continent_overlay = false;
    bool show_units = true;
    bool show_2d_sprites = true;
    bool animate_sprites = true;
    bool show_unit_labels = false;
    bool show_items = true;
    bool show_triggers = true;
    bool show_markers = false;
    bool show_mines = true;
    // Saved Debugger overlay states when toggling into Play Mode
    bool saved_dbg_grid = false;
    bool saved_dbg_terrain = false;
    bool saved_dbg_continent = false;
    bool saved_dbg_labels = false;
    bool saved_dbg_triggers = true;
    bool saved_dbg_markers = false;
    bool saved_dbg_mines = true;
    bool show_atlas = false;
    bool show_blueprints = false;
    bool show_sprite_viewer = false;
    bool show_jukebox = false;
    bool show_model_viewer = false;
    int sv_selected_idx = 0;
    int sv_team_idx = 1; // 0=Red, 1=Blue, 2=Green, 3=Gold, 4=Purple, 5=White
    int mv_selected_idx = 0;
    int mv_last_model_idx = -1;
    int mv_team_idx = 1; // 0=Red, 1=Blue, 2=Green, 3=Gold, 4=Purple, 5=White
    int mv_clip_idx = 0;
    bool mv_anim_playing = true;
    float mv_anim_frame = 0.0f;
    int mv_speed_idx = 1; // 0=0.5x, 1=1.0x (30fps), 2=1.5x, 3=2.0x
    float mv_yaw = 35.0f;
    float mv_pitch = 22.0f;
    float mv_dist = 3.0f;
    bool mv_autorotate = true;
    bool mv_wireframe = false;
    bool mv_lighting = true;
    int jb_selected_bank = 0;
    bool jb_loop_music = true;
    int jb_music_vol = 70;
    int jb_sfx_vol = 85;
    float anim_time = 0.0f;
    int sim_speed_idx = 0; // 0=1.0x (30Hz DS Nominal), 1=1.33x (40Hz DS Gameplay), 2=2.0x (Red Brick Fast)
    constexpr float kSimSpeedMults[3] = {1.0f, 40.0f / 30.0f, 2.0f};
    int move_style_idx = 0; // 0=Exact DS, 1=Grid-Snapped PC
    char filter_buf[128]{};
    char bp_filter_buf[128]{};
    char sv_filter_buf[128]{};
    char jb_filter_buf[128]{};
    char jb_sfx_filter_buf[128]{};
    char mv_filter_buf[128]{};
    std::string cached_bp_filter = "\x01"; // Force initial filter population
    std::vector<size_t> filtered_entities;
    std::vector<size_t> filtered_factions;

    bool dragging = false;

    auto center_on_player_army = [&](int w_px, int h_px) {
        const lb::SimEntity* focus = nullptr;
        for (const auto& e : sim.entities()) {
            if (!e.alive || e.player_slot != 0) continue;
            if (e.role_cat == 0) { focus = &e; break; } // Prefer Hero
            if (!focus || (!e.is_building && focus->is_building)) focus = &e;
        }
        const float left_edge = play_mode ? 0.0f : kSidebarWidth;
        if (focus) {
            zoom = 2.0f;
            const float view_w = std::max(200.0f, static_cast<float>(w_px) - left_edge);
            const float view_h = std::max(200.0f, static_cast<float>(h_px));
            cam_x = left_edge + view_w * 0.5f - focus->x * lb::kTilePixelWidth * zoom;
            cam_y = view_h * 0.5f - focus->y * lb::kTilePixelHeight * zoom;
        } else {
            fit_camera(w_px, h_px);
        }
    };

    auto set_play_mode = [&](bool enable, int w_px, int h_px) {
        if (play_mode == enable) return;
        play_mode = enable;
        box_selecting = false;
        if (enable) {
            // Save Debugger overlay toggles and deactivate all debug overlays for clean gameplay
            saved_dbg_grid = show_grid;
            saved_dbg_terrain = show_terrain_overlay;
            saved_dbg_continent = show_continent_overlay;
            saved_dbg_labels = show_unit_labels;
            saved_dbg_triggers = show_triggers;
            saved_dbg_markers = show_markers;
            saved_dbg_mines = show_mines;

            show_grid = false;
            show_terrain_overlay = false;
            show_continent_overlay = false;
            show_unit_labels = false;
            show_triggers = false;
            show_markers = false;
            show_mines = false;

            const bool need_rebuild = (!show_trees || !show_walls);
            show_trees = true;
            show_walls = true;
            show_units = true;
            show_items = true;
            show_2d_sprites = true;
            animate_sprites = true;
            if (need_rebuild) rebuild_map_texture();
            center_on_player_army(w_px, h_px);
        } else {
            // Restore previous Debugger overlay toggles
            show_grid = saved_dbg_grid;
            show_terrain_overlay = saved_dbg_terrain;
            show_continent_overlay = saved_dbg_continent;
            show_unit_labels = saved_dbg_labels;
            show_triggers = saved_dbg_triggers;
            show_markers = saved_dbg_markers;
            show_mines = saved_dbg_mines;
            fit_camera(w_px, h_px);
        }
    };

    // Deferred OS window swap (-1 = none, 0 = open Debugger window, 1 = open Play Mode window)
    int pending_window_mode = -1;

    bool running = true;
    uint64_t prev_ticks = SDL_GetPerformanceCounter();
    const double perf_freq = static_cast<double>(SDL_GetPerformanceFrequency());
    float last_cpu_ms = 0.0f;
    float last_swap_ms = 0.0f;

    while (running) {
        // Perform clean OS window switch between frames:
        // create the new mode window, migrate GL context + ImGui SDL2 backend, and close the old window!
        if (pending_window_mode >= 0) {
            const bool enable_play = (pending_window_mode == 1);
            pending_window_mode = -1;
            if (enable_play != play_mode) {
                int cur_x = SDL_WINDOWPOS_CENTERED;
                int cur_y = SDL_WINDOWPOS_CENTERED;
                int cur_w = init_w;
                int cur_h = init_h;
                const Uint32 old_flags = SDL_GetWindowFlags(window);
                const bool was_maximized = (old_flags & SDL_WINDOW_MAXIMIZED) != 0;
                const bool was_fs = is_fullscreen;
                if (!was_fs && !was_maximized) {
                    SDL_GetWindowPosition(window, &cur_x, &cur_y);
                    SDL_GetWindowSize(window, &cur_w, &cur_h);
                }
                Uint32 new_flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
                if (was_fs) new_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
                else if (was_maximized) new_flags |= SDL_WINDOW_MAXIMIZED;

                const std::string new_title = enable_play
                    ? (std::string("LEGO Battles PC Port v" LB_VERSION_STRING " - ") + current_map.stem)
                    : std::string("LEGO Battles PC Port v" LB_VERSION_STRING " - Debugger");

                SDL_Window* new_win = SDL_CreateWindow(new_title.c_str(), cur_x, cur_y, cur_w, cur_h, new_flags);
                if (new_win) {
                    if (SDL_GL_MakeCurrent(new_win, gl_ctx) == 0) {
                        ImGui_ImplSDL2_Shutdown();
                        ImGui_ImplSDL2_InitForOpenGL(new_win, gl_ctx);
                        SDL_Window* old_win = window;
                        window = new_win;
                        SDL_DestroyWindow(old_win);
                        apply_sync_mode(sync_mode);
                        SDL_RaiseWindow(window);
                    } else {
                        SDL_DestroyWindow(new_win);
                        SDL_GL_MakeCurrent(window, gl_ctx);
                        SDL_SetWindowTitle(window, new_title.c_str());
                    }
                }
                int nw = cur_w, nh = cur_h;
                SDL_GetWindowSize(window, &nw, &nh);
                set_play_mode(enable_play, nw, nh);
                prev_ticks = SDL_GetPerformanceCounter();
            }
        }

        const uint64_t frame_start = SDL_GetPerformanceCounter();
        const float dt = std::min(0.05f, static_cast<float>((frame_start - prev_ticks) / perf_freq));
        prev_ticks = frame_start;
        if (animate_sprites) {
            anim_time += dt;
        }
        if (play_mode) {
            sim.update(dt * kSimSpeedMults[sim_speed_idx]);
        }

        SDL_Event ev;
        const Uint32 active_win_id = SDL_GetWindowID(window);
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_WINDOWEVENT && ev.window.windowID != active_win_id) {
                continue; // Ignore stale events from a just-closed mode window
            }
            // Intercept Tab before ImGui whenever not typing in a text filter box, so ImGui never
            // hijacks Tab to focus-cycle sidebar widgets (like opening Zoom slider text input!).
            if ((ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) &&
                ev.key.keysym.sym == SDLK_TAB && !ImGui::GetIO().WantTextInput) {
                if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                    pending_window_mode = play_mode ? 0 : 1;
                }
                continue;
            }

            ImGui_ImplSDL2_ProcessEvent(&ev);
            if (ev.type == SDL_QUIT) {
                running = false;
            } else if (ev.type == SDL_KEYDOWN) {
                if (ev.key.keysym.sym == SDLK_F11 ||
                    (ev.key.keysym.sym == SDLK_RETURN && (ev.key.keysym.mod & KMOD_ALT))) {
                    toggle_fullscreen();
                } else if (ev.key.keysym.sym == SDLK_ESCAPE) {
                    if (is_fullscreen) {
                        toggle_fullscreen();
                    } else if (play_mode && sim.selected_count() > 0) {
                        sim.clear_selection();
                    } else {
                        running = false;
                    }
                }
            }
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

        // Frame-synced camera pan, zoom & Play Mode RTS selection/commands
        ImGuiIO& io = ImGui::GetIO();
        const float cur_cell_w = lb::kTilePixelWidth * zoom;
        const float cur_cell_h = lb::kTilePixelHeight * zoom;
        if (!io.WantCaptureMouse) {
            if (play_mode) {
                // Play Mode: LMB click/drag selects, RMB issues A* move order, MMB drags camera
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
                    dragging = true;
                }
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    box_selecting = true;
                    box_start = io.MousePos;
                }
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && map_tex.width > 0) {
                    const int gx = static_cast<int>(std::floor((io.MousePos.x - cam_x) / cur_cell_w));
                    const int gy = static_cast<int>(std::floor((io.MousePos.y - cam_y) / cur_cell_h));
                    if (gx >= 0 && gx < current_map.width && gy >= 0 && gy < current_map.height) {
                        if (sim.issue_move_order(gx, gy)) {
                            audio_engine.play_sfx_by_name("SE_UI_CLICK1");
                        }
                    }
                }
            } else {
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
                    ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
                    ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
                    dragging = true;
                }
            }
            if (io.MouseWheel != 0.0f) {
                const float old_zoom = zoom;
                const float factor = std::pow(1.15f, io.MouseWheel);
                zoom = std::clamp(zoom * factor, 0.25f, 8.0f);
                const float ratio = zoom / old_zoom;
                cam_x = io.MousePos.x - (io.MousePos.x - cam_x) * ratio;
                cam_y = io.MousePos.y - (io.MousePos.y - cam_y) * ratio;
            }
        }
        if (box_selecting && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            box_selecting = false;
            const float dx = io.MousePos.x - box_start.x;
            const float dy = io.MousePos.y - box_start.y;
            const bool additive = io.KeyShift;
            size_t sel_cnt = 0;
            if (dx * dx + dy * dy < 36.0f) {
                const float tx = (io.MousePos.x - cam_x) / cur_cell_w;
                const float ty = (io.MousePos.y - cam_y) / cur_cell_h;
                sel_cnt = sim.select_at_point(tx, ty, additive, 0);
            } else {
                const float tx0 = (box_start.x - cam_x) / cur_cell_w;
                const float ty0 = (box_start.y - cam_y) / cur_cell_h;
                const float tx1 = (io.MousePos.x - cam_x) / cur_cell_w;
                const float ty1 = (io.MousePos.y - cam_y) / cur_cell_h;
                sel_cnt = sim.select_in_box(tx0, ty0, tx1, ty1, additive, 0);
            }
            if (sel_cnt > 0) {
                if (const lb::SimEntity* prim = sim.primary_selected()) {
                    const std::string sfx = lb::RtsSim::select_sfx_name(*prim);
                    if (!audio_engine.play_sfx_by_name(sfx)) {
                        audio_engine.play_sfx_by_name("SE_UI_ACCEPT");
                    }
                }
            }
        }
        if (play_mode) {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle)) dragging = false;
        } else {
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
                !ImGui::IsMouseDown(ImGuiMouseButton_Right) &&
                !ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
                dragging = false;
            }
        }
        if (dragging) {
            cam_x += io.MouseDelta.x;
            cam_y += io.MouseDelta.y;
        }

        // Keyboard WASD / Arrow panning
        if (!io.WantCaptureKeyboard) {
            const Uint8* keys = SDL_GetKeyboardState(nullptr);
            const float pan_speed = 650.0f * dt;
            if (keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT])  cam_x += pan_speed;
            if (keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT]) cam_x -= pan_speed;
            if (keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP])    cam_y += pan_speed;
            if (keys[SDL_SCANCODE_S] || keys[SDL_SCANCODE_DOWN])  cam_y -= pan_speed;
        }

        int win_w = 0, win_h = 0;
        SDL_GetWindowSize(window, &win_w, &win_h);

        // Draw the rendered map on the background draw list (crisp pixel art!)
        ImDrawList* bg = ImGui::GetBackgroundDrawList();
        const ImVec2 p0(cam_x, cam_y);
        const ImVec2 p1(cam_x + map_tex.width * zoom, cam_y + map_tex.height * zoom);
        if (map_tex.id != 0) {
            bg->AddImage(static_cast<ImTextureID>(map_tex.id), p0, p1);
        }

        const float cell_w = lb::kTilePixelWidth * zoom;
        const float cell_h = lb::kTilePixelHeight * zoom;
        const float view_left = play_mode ? 0.0f : kSidebarWidth;

        // Pre-baked 1-quad Layer 0 / Layer 2 debug overlays (Debugger Mode only!)
        if (!play_mode && show_terrain_overlay && terrain_tex.id != 0) {
            bg->AddImage(static_cast<ImTextureID>(terrain_tex.id), p0, p1);
        }
        if (!play_mode && show_continent_overlay && continent_tex.id != 0) {
            bg->AddImage(static_cast<ImTextureID>(continent_tex.id), p0, p1);
        }

        // Optional tile grid (24x16 cells, Debugger Mode only)
        if (!play_mode && show_grid && zoom >= 0.5f) {
            const ImU32 grid_col = IM_COL32(255, 255, 255, 55);
            const float vis_y0 = std::max(0.0f, p0.y);
            const float vis_y1 = std::min(static_cast<float>(win_h), p1.y);
            const float vis_x0 = std::max(kSidebarWidth, p0.x);
            const float vis_x1 = std::min(static_cast<float>(win_w), p1.x);
            for (int mx = 0; mx <= current_map.width; ++mx) {
                const float x = cam_x + mx * cell_w;
                if (x >= kSidebarWidth && x <= win_w) bg->AddLine(ImVec2(x, vis_y0), ImVec2(x, vis_y1), grid_col);
            }
            for (int my = 0; my <= current_map.height; ++my) {
                const float y = cam_y + my * cell_h;
                if (y >= 0.0f && y <= win_h) bg->AddLine(ImVec2(vis_x0, y), ImVec2(vis_x1, y), grid_col);
            }
        }

        // Optional !TRIG Trigger Zones (Debugger Mode only)
        if (!play_mode && show_triggers) {
            for (const auto& tz : current_map.triggers) {
                const float x0 = cam_x + std::min(tz.x0, tz.x1) * cell_w;
                const float y0 = cam_y + std::min(tz.y0, tz.y1) * cell_h;
                const float x1 = cam_x + (std::max(tz.x0, tz.x1) + 1) * cell_w;
                const float y1 = cam_y + (std::max(tz.y0, tz.y1) + 1) * cell_h;
                if (x1 < kSidebarWidth || x0 > win_w || y1 < 0.0f || y0 > win_h) continue;
                bg->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(60, 235, 190, 45));
                bg->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(60, 245, 200, 210), 0.0f, 0, 2.0f);
                char lbl[24];
                std::snprintf(lbl, sizeof(lbl), "TRIG %u", tz.trigger_id);
                bg->AddText(ImVec2(x0 + 4.0f, y0 + 2.0f), IM_COL32(160, 255, 230, 255), lbl);
            }
        }

        // Optional EVNT Pre-placed Collectibles / Items (viewport-culled, real 16x16 *Items.NCBR sprites!)
        if (show_items) {
            const float r = std::max(4.5f, 4.5f * zoom);
            for (const auto& it : current_map.placed_items) {
                const float cx = cam_x + (it.x + 0.5f) * cell_w;
                const float cy = cam_y + (it.y + 0.5f) * cell_h;
                if (cx + 24.0f * zoom < view_left || cx - 24.0f * zoom > win_w ||
                    cy + 24.0f * zoom < 0.0f || cy - 24.0f * zoom > win_h) continue;

                bool drew_item = false;
                if (show_2d_sprites) {
                    lb::SpriteDrawSpec spec{};
                    const float phase = anim_time + static_cast<float>((it.x * 11 + it.y * 5) & 15) * 0.09f;
                    if (sprite_bank.resolve_collectible_slot_sprite(rom, current_map.tileset_name, it.collectible_id, phase, animate_sprites, spec)) {
                        const float dw = static_cast<float>(spec.src_w) * zoom;
                        const float dh = static_cast<float>(spec.src_h) * zoom;
                        const float x0 = cx - dw * spec.anchor_x;
                        const float y0 = cy - dh * spec.anchor_y;
                        const ImVec2 uv0(static_cast<float>(spec.src_x) / static_cast<float>(spec.tex_w),
                                         static_cast<float>(spec.src_y) / static_cast<float>(spec.tex_h));
                        const ImVec2 uv1(static_cast<float>(spec.src_x + spec.src_w) / static_cast<float>(spec.tex_w),
                                         static_cast<float>(spec.src_y + spec.src_h) / static_cast<float>(spec.tex_h));
                        bg->AddImage(static_cast<ImTextureID>(spec.tex_id), ImVec2(x0, y0), ImVec2(x0 + dw, y0 + dh), uv0, uv1);
                        drew_item = true;
                    }
                }
                if (!drew_item) {
                    const ImVec2 pts[4] = {
                        ImVec2(cx, cy - r), ImVec2(cx + r, cy),
                        ImVec2(cx, cy + r), ImVec2(cx - r, cy)
                    };
                    bg->AddConvexPolyFilled(pts, 4, IM_COL32(220, 90, 255, 225));
                    bg->AddPolyline(pts, 4, IM_COL32(20, 0, 30, 255), ImDrawFlags_Closed, 1.5f);
                }
            }
        }

        // Play Mode: animated move-order ripples & A* path lines
        if (play_mode) {
            for (const auto& fx : sim.move_effects()) {
                const float t = std::clamp(fx.age / fx.duration, 0.0f, 1.0f);
                const float fx_x = cam_x + fx.x * cell_w;
                const float fx_y = cam_y + fx.y * cell_h;
                const float rad = (3.0f + t * 14.0f) * zoom;
                const uint8_t alpha = static_cast<uint8_t>((1.0f - t) * 235.0f);
                bg->AddCircle(ImVec2(fx_x, fx_y), rad, IM_COL32(80, 255, 110, alpha), 20, 2.0f);
            }
            if (show_sim_paths) {
                for (const auto& e : sim.entities()) {
                    if (!e.alive || !e.selected || e.path_idx >= e.path.size()) continue;
                    ImVec2 prev(cam_x + e.x * cell_w, cam_y + e.y * cell_h);
                    for (size_t pi = e.path_idx; pi < e.path.size(); ++pi) {
                        ImVec2 nxt(cam_x + (e.path[pi].first + 0.5f) * cell_w,
                                   cam_y + (e.path[pi].second + 0.5f) * cell_h);
                        bg->AddLine(prev, nxt, IM_COL32(90, 245, 130, 175), 1.8f);
                        prev = nxt;
                    }
                    bg->AddCircleFilled(prev, std::max(2.5f, 2.5f * zoom), IM_COL32(90, 255, 130, 220));
                }
            }
        }

        // Units & Buildings: Play Mode uses live Y-sorted SimEntities; Debugger Mode uses static EVNT placements
        if (show_units && play_mode) {
            const auto& ents = sim.entities();
            sim_draw_order.resize(ents.size());
            for (size_t i = 0; i < ents.size(); ++i) sim_draw_order[i] = i;
            // Exact DS depth layering (ARM9 FUN_0203b3ac +0xBF Z-boost for Air units):
            // Render all Ground/Water units & Buildings first (Y-sorted), then ALL flying Air units ON TOP (Y-sorted)!
            std::sort(sim_draw_order.begin(), sim_draw_order.end(), [&](size_t a, size_t b) {
                const bool a_air = (ents[a].domain == lb::MoveDomain::Air);
                const bool b_air = (ents[b].domain == lb::MoveDomain::Air);
                if (a_air != b_air) return !a_air;
                if (ents[a].y != ents[b].y) return ents[a].y < ents[b].y;
                return ents[a].x < ents[b].x;
            });

            for (size_t idx : sim_draw_order) {
                const auto& e = ents[idx];
                if (!e.alive || (e.is_bridge && show_walls)) continue;
                const float cx = cam_x + e.x * cell_w;
                const float cy = cam_y + e.y * cell_h;
                if (cx + 150.0f * zoom < view_left || cx - 150.0f * zoom > win_w ||
                    cy + 150.0f * zoom < 0.0f || cy - 150.0f * zoom > win_h) {
                    continue;
                }

                // Subtle ground shadow beneath flying Air units so altitude above ground troops is unmistakable
                if (e.domain == lb::MoveDomain::Air) {
                    const float srx = (e.footprint_w >= 2 ? 17.0f : 11.0f) * zoom;
                    const float sry = (e.footprint_w >= 2 ? 9.0f : 6.0f) * zoom;
                    const ImVec2 shc(cx, cy + 12.0f * zoom);
                    ImVec2 sh[20];
                    for (int k = 0; k < 20; ++k) {
                        const float ang = static_cast<float>(k) * (6.2831853f / 20.0f);
                        sh[k] = ImVec2(shc.x + std::cos(ang) * srx, shc.y + std::sin(ang) * sry);
                    }
                    bg->AddConvexPolyFilled(sh, 20, IM_COL32(0, 0, 0, 75));
                }

                // Selection oval under feet
                if (e.selected) {
                    const float rx = (e.is_building ? 20.0f : (e.footprint_w >= 2 ? 18.0f : 11.0f)) * zoom;
                    const float ry = (e.is_building ? 11.0f : (e.footprint_w >= 2 ? 10.0f : 6.0f)) * zoom;
                    const ImVec2 sc(cx, cy + 2.0f * zoom);
                    // Draw crisp ellipse via 24-segment polyline
                    ImVec2 ring[24];
                    for (int k = 0; k < 24; ++k) {
                        const float ang = static_cast<float>(k) * (6.2831853f / 24.0f);
                        ring[k] = ImVec2(sc.x + std::cos(ang) * rx, sc.y + std::sin(ang) * ry);
                    }
                    bg->AddConvexPolyFilled(ring, 24, IM_COL32(255, 245, 70, 55));
                    bg->AddPolyline(ring, 24, IM_COL32(255, 245, 70, 245), ImDrawFlags_Closed, std::max(1.5f, 1.2f * zoom));
                }

                bool drew_sprite = false;
                if (show_2d_sprites && e.bp != nullptr) {
                    lb::SpriteDrawSpec spec{};
                    const int subpal = lb::SpriteBank::subpalette_for_slot(e.player_slot);
                    const bool do_anim_2d = e.is_2d_walk_active();
                    const float anim_sec_2d = e.anim_frame / 15.0f;
                    if (sprite_bank.resolve_entity_sprite(rom, *e.bp, subpal, e.facing_dir, anim_sec_2d, do_anim_2d, spec)) {
                        const float dw = static_cast<float>(spec.src_w) * zoom;
                        const float dh = static_cast<float>(spec.src_h) * zoom;
                        const float x0 = cx - dw * spec.anchor_x;
                        const float y0 = cy - dh * spec.anchor_y;
                        ImVec2 uv0(static_cast<float>(spec.src_x) / static_cast<float>(spec.tex_w),
                                   static_cast<float>(spec.src_y) / static_cast<float>(spec.tex_h));
                        ImVec2 uv1(static_cast<float>(spec.src_x + spec.src_w) / static_cast<float>(spec.tex_w),
                                   static_cast<float>(spec.src_y + spec.src_h) / static_cast<float>(spec.tex_h));
                        if (e.facing_flip_x) std::swap(uv0.x, uv1.x);
                        bg->AddImage(static_cast<ImTextureID>(spec.tex_id), ImVec2(x0, y0), ImVec2(x0 + dw, y0 + dh), uv0, uv1);
                        drew_sprite = true;
                    } else if (e.bp->asset_path.rfind("Models/", 0) == 0) {
                        float draw_px = 72.0f;
                        const GLuint icon = model_renderer.get_entity_map_icon_texture(
                            rom, e.id, e.bp->asset_path, subpal, e.current_3d_frame(),
                            e.visual_yaw_deg, &draw_px);
                        if (icon != 0) {
                            const float sz = draw_px * zoom;
                            const float x0 = cx - sz * 0.5f;
                            const float y0 = cy - sz * 0.53f;
                            bg->AddImage(static_cast<ImTextureID>(icon), ImVec2(x0, y0), ImVec2(x0 + sz, y0 + sz),
                                         ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
                            drew_sprite = true;
                        }
                    }
                }

                if (!drew_sprite) {
                    const ImU32 col = player_slot_color(e.player_slot);
                    if (e.is_building) {
                        const float rx = std::max(6.5f, 8.5f * zoom);
                        const float ry = std::max(5.5f, 6.5f * zoom);
                        bg->AddRectFilled(ImVec2(cx - rx, cy - ry), ImVec2(cx + rx, cy + ry), col, 2.0f);
                        bg->AddRect(ImVec2(cx - rx, cy - ry), ImVec2(cx + rx, cy + ry), IM_COL32(10, 10, 10, 255), 2.0f, 0, 2.0f);
                    } else {
                        const float r = std::max(5.0f, 6.0f * zoom);
                        bg->AddCircleFilled(ImVec2(cx, cy), r, col);
                        bg->AddCircle(ImVec2(cx, cy), r, IM_COL32(10, 10, 10, 255), 0, 2.0f);
                    }
                }

                // DS-style health bar above selected or damaged units (matches ARM9 FUN_0203bed0)
                if (e.selected || e.hp < e.max_hp) {
                    const float bar_w = (e.is_building ? 32.0f : 18.0f) * zoom;
                    const float bar_h = std::max(3.0f, 3.0f * zoom);
                    const float bx0 = cx - bar_w * 0.5f;
                    const float by0 = cy - (e.is_building ? 36.0f : 22.0f) * zoom;
                    const float frac = std::clamp(static_cast<float>(e.hp) / static_cast<float>(std::max(1, e.max_hp)), 0.0f, 1.0f);
                    const ImU32 hp_col = (frac > 0.5f) ? IM_COL32(60, 235, 70, 255)
                                       : (frac > 0.25f) ? IM_COL32(245, 210, 40, 255)
                                                        : IM_COL32(240, 55, 55, 255);
                    bg->AddRectFilled(ImVec2(bx0 - 1.0f, by0 - 1.0f), ImVec2(bx0 + bar_w + 1.0f, by0 + bar_h + 1.0f), IM_COL32(0, 0, 0, 220));
                    bg->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx0 + bar_w * frac, by0 + bar_h), hp_col);
                }

                if (show_unit_labels && zoom >= 0.75f) {
                    bg->AddText(ImVec2(cx + 8.0f, cy - 7.0f), IM_COL32(255, 255, 255, 255), e.display_label.c_str());
                }
            }
        } else if (show_units) {
            for (size_t idx : sorted_unit_order) {
                const auto& u = current_map.placed_units[idx];
                const float cx = cam_x + (u.x + 0.5f) * cell_w;
                const float cy = cam_y + (u.y + 0.5f) * cell_h;
                if (cx + 150.0f * zoom < view_left || cx - 150.0f * zoom > win_w ||
                    cy + 150.0f * zoom < 0.0f || cy - 150.0f * zoom > win_h) {
                    continue;
                }

                const lb::EntityBlueprint* bp = resolved_units[idx].bp;
                bool drew_sprite = (u.role_cat == 17 && show_walls); // Bridges are rendered directly as tileset metatiles
                if (!drew_sprite && show_2d_sprites && bp != nullptr) {
                    lb::SpriteDrawSpec spec{};
                    const int subpal = lb::SpriteBank::subpalette_for_slot(u.player_slot);
                    // Offset each unit's animation phase slightly so armies don't walk in robotic lockstep
                    const float phase = anim_time + static_cast<float>((u.x * 13 + u.y * 7) & 15) * 0.11f;
                    if (sprite_bank.resolve_entity_sprite(rom, *bp, subpal, 4, phase, animate_sprites, spec)) {
                        const float dw = static_cast<float>(spec.src_w) * zoom;
                        const float dh = static_cast<float>(spec.src_h) * zoom;
                        const float x0 = cx - dw * spec.anchor_x;
                        const float y0 = cy - dh * spec.anchor_y;
                        const ImVec2 uv0(static_cast<float>(spec.src_x) / static_cast<float>(spec.tex_w),
                                         static_cast<float>(spec.src_y) / static_cast<float>(spec.tex_h));
                        const ImVec2 uv1(static_cast<float>(spec.src_x + spec.src_w) / static_cast<float>(spec.tex_w),
                                         static_cast<float>(spec.src_y + spec.src_h) / static_cast<float>(spec.tex_h));
                        bg->AddImage(static_cast<ImTextureID>(spec.tex_id), ImVec2(x0, y0), ImVec2(x0 + dw, y0 + dh), uv0, uv1);
                        drew_sprite = true;
                    } else if (bp->asset_path.rfind("Models/", 0) == 0) {
                        float draw_px = 72.0f;
                        const GLuint icon = model_renderer.get_map_icon_texture(
                            rom, bp->asset_path, subpal, anim_time, animate_sprites, &draw_px);
                        if (icon != 0) {
                            const float sz = draw_px * zoom;
                            const float x0 = cx - sz * 0.5f;
                            const float y0 = cy - sz * 0.53f;
                            // Flip V for OpenGL FBO texture
                            bg->AddImage(static_cast<ImTextureID>(icon), ImVec2(x0, y0), ImVec2(x0 + sz, y0 + sz),
                                         ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
                            drew_sprite = true;
                        }
                    }
                }

                if (!drew_sprite) {
                    const ImU32 col = player_slot_color(u.player_slot);
                    const bool is_building = (u.role_cat >= 7);
                    if (is_building) {
                        const float rx = std::max(6.5f, 8.5f * zoom);
                        const float ry = std::max(5.5f, 6.5f * zoom);
                        bg->AddRectFilled(ImVec2(cx - rx, cy - ry), ImVec2(cx + rx, cy + ry), col, 2.0f);
                        bg->AddRect(ImVec2(cx - rx, cy - ry), ImVec2(cx + rx, cy + ry), IM_COL32(10, 10, 10, 255), 2.0f, 0, 2.0f);
                    } else {
                        const float r = std::max(5.0f, 6.0f * zoom);
                        bg->AddCircleFilled(ImVec2(cx, cy), r, col);
                        bg->AddCircle(ImVec2(cx, cy), r, IM_COL32(10, 10, 10, 255), 0, 2.0f);
                    }
                }

                if (show_unit_labels && zoom >= 0.75f) {
                    bg->AddText(ImVec2(cx + 8.0f, cy - 7.0f), IM_COL32(255, 255, 255, 255), resolved_units[idx].label);
                }
            }
        }

        // Optional !MARK and !MINE overlays (Debugger Mode only)
        if (!play_mode && show_markers) {
            const float mr = std::max(4.0f, 4.0f * zoom);
            for (const auto& pt : current_map.markers) {
                const float cx = cam_x + (pt.x + 0.5f) * cell_w;
                const float cy = cam_y + (pt.y + 0.5f) * cell_h;
                if (cx + 40.0f < kSidebarWidth || cx - mr > win_w || cy + mr < 0.0f || cy - mr > win_h) continue;
                bg->AddCircleFilled(ImVec2(cx, cy), mr, IM_COL32(255, 220, 40, 220));
                bg->AddCircle(ImVec2(cx, cy), mr, IM_COL32(20, 20, 20, 255), 0, 1.5f);
                if (zoom >= 0.8f) {
                    char lbl[16];
                    std::snprintf(lbl, sizeof(lbl), "M%u", pt.group_id);
                    bg->AddText(ImVec2(cx + 6.0f, cy - 7.0f), IM_COL32(255, 240, 120, 255), lbl);
                }
            }
        }
        if (!play_mode && show_mines) {
            const float r = std::max(5.0f, 5.5f * zoom);
            for (const auto& pt : current_map.mines) {
                const float cx = cam_x + (pt.x + 0.5f) * cell_w;
                const float cy = cam_y + (pt.y + 0.5f) * cell_h;
                if (cx + 50.0f < kSidebarWidth || cx - r > win_w || cy + r < 0.0f || cy - r > win_h) continue;
                bg->AddRectFilled(ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), IM_COL32(50, 230, 255, 220));
                bg->AddRect(ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), IM_COL32(0, 0, 0, 255), 0.0f, 0, 1.5f);
                if (zoom >= 0.8f) {
                    char lbl[16];
                    std::snprintf(lbl, sizeof(lbl), "MINE%u", pt.group_id);
                    bg->AddText(ImVec2(cx + r + 3.0f, cy - 7.0f), IM_COL32(140, 245, 255, 255), lbl);
                }
            }
        }

        // RTS drag-selection box overlay in Play Mode
        if (play_mode && box_selecting) {
            const ImVec2 b0(std::min(box_start.x, io.MousePos.x), std::min(box_start.y, io.MousePos.y));
            const ImVec2 b1(std::max(box_start.x, io.MousePos.x), std::max(box_start.y, io.MousePos.y));
            bg->AddRectFilled(b0, b1, IM_COL32(70, 235, 110, 40));
            bg->AddRect(b0, b1, IM_COL32(90, 255, 130, 235), 0.0f, 0, 1.5f);
        }

        // Compute hovered cell under mouse cursor
        int hover_x = -1, hover_y = -1;
        if (!ImGui::GetIO().WantCaptureMouse && map_tex.width > 0) {
            const ImVec2 mp = ImGui::GetMousePos();
            const int tx = static_cast<int>(std::floor((mp.x - cam_x) / cell_w));
            const int ty = static_cast<int>(std::floor((mp.y - cam_y) / cell_h));
            if (tx >= 0 && tx < current_map.width && ty >= 0 && ty < current_map.height) {
                hover_x = tx;
                hover_y = ty;
                if (!play_mode) {
                    const float hx0 = cam_x + tx * cell_w;
                    const float hy0 = cam_y + ty * cell_h;
                    bg->AddRect(ImVec2(hx0, hy0), ImVec2(hx0 + cell_w, hy0 + cell_h), IM_COL32(255, 255, 80, 255), 0.0f, 0, 2.0f);
                }
            }
        }

        // Separate UI per OS window mode:
        // - Play Mode window: full-bleed RTS map + compact Top Bar & Bottom-Left Selection Card (no map switcher, no debugger!)
        // - Debugger Mode window: full 336px Debugger sidebar with Overlays, Debug Tools, Inspector, and 122-map selector.
        if (play_mode) {
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(static_cast<float>(win_w), 40.0f), ImGuiCond_Always);
            ImGui::SetNextWindowBgAlpha(0.84f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 7.0f));
            ImGui::Begin("##PlayTopBar", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);

            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.45f, 0.12f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.55f, 0.18f, 1.0f));
            if (ImGui::Button("Debugger [Tab]")) {
                pending_window_mode = 0;
            }
            ImGui::PopStyleColor(2);

            ImGui::SameLine(0.0f, 14.0f);
            ImGui::TextColored(ImVec4(0.95f, 0.90f, 0.45f, 1.0f), "Map: %s", current_map.stem.c_str());

            ImGui::SameLine(0.0f, 14.0f);
            if (ImGui::Button("Reset")) {
                sim.reset_from_map(current_map, game_data);
                center_on_player_army(win_w, win_h);
            }

            ImGui::SameLine(0.0f, 12.0f);
            ImGui::Checkbox("Paths", &show_sim_paths);

            ImGui::SameLine(0.0f, 14.0f);
            const char* sim_speed_items[] = {"1.0x (30Hz)", "1.33x (40Hz DS)", "2.0x (Fast)"};
            ImGui::SetNextItemWidth(135.0f);
            ImGui::Combo("Speed", &sim_speed_idx, sim_speed_items, 3);

            ImGui::SameLine(0.0f, 14.0f);
            const char* move_style_items[] = {"Exact DS", "Grid-Snapped"};
            ImGui::SetNextItemWidth(120.0f);
            if (ImGui::Combo("Move", &move_style_idx, move_style_items, 2)) {
                sim.set_movement_style(move_style_idx == 0 ? lb::MovementStyle::ExactDS
                                                           : lb::MovementStyle::GridSnapped);
            }

            const float fps_x = std::max(ImGui::GetCursorPosX() + 12.0f, static_cast<float>(win_w) - 90.0f);
            ImGui::SameLine(fps_x);
            ImGui::TextDisabled("%.0f FPS", io.Framerate);

            ImGui::End();
            ImGui::PopStyleVar(2);

            // Bottom-left RTS Selection / Controls HUD Card
            const size_t sel_n = sim.selected_count();
            const float card_w = sel_n > 0 ? 320.0f : 490.0f;
            const float card_h = sel_n > 0 ? 74.0f : 34.0f;
            ImGui::SetNextWindowPos(ImVec2(12.0f, static_cast<float>(win_h) - card_h - 12.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(card_w, card_h), ImGuiCond_Always);
            ImGui::SetNextWindowBgAlpha(0.84f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
            ImGui::Begin("##PlayUnitCard", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);
            if (sel_n > 0) {
                if (const lb::SimEntity* prim = sim.primary_selected()) {
                    if (sel_n == 1) {
                        ImGui::TextColored(ImVec4(0.95f, 0.90f, 0.35f, 1.0f), "%s", prim->display_label.c_str());
                    } else {
                        ImGui::TextColored(ImVec4(0.95f, 0.90f, 0.35f, 1.0f), "Squad (%zu) - %s",
                                           sel_n, prim->display_label.c_str());
                    }
                    const char* dom = (prim->domain == lb::MoveDomain::Air) ? "Air"
                                    : (prim->domain == lb::MoveDomain::Water) ? "Water" : "Land";
                    const float hp_frac = prim->max_hp > 0 ? static_cast<float>(prim->hp) / static_cast<float>(prim->max_hp) : 1.0f;
                    char hp_txt[48];
                    std::snprintf(hp_txt, sizeof(hp_txt), "HP %d / %d", prim->hp, prim->max_hp);
                    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.18f, 0.78f, 0.28f, 1.0f));
                    ImGui::ProgressBar(hp_frac, ImVec2(170.0f, 14.0f), hp_txt);
                    ImGui::PopStyleColor();
                    ImGui::SameLine();
                    ImGui::TextDisabled("%.1f t/s | %s", prim->move_speed, dom);
                    ImGui::TextDisabled("RMB: Move | Esc: Deselect | MMB/WASD: Pan");
                }
            } else {
                ImGui::TextDisabled("LMB: Select/Box | RMB: Move | MMB/WASD: Pan | Scroll: Zoom");
            }
            ImGui::End();
            ImGui::PopStyleVar();
        } else {
        // Left Sidebar UI (Debugger Mode window only)
        ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(kSidebarWidth, static_cast<float>(win_h)), ImGuiCond_Always);
        ImGui::Begin("LEGO Battles Debugger###Sidebar", nullptr,
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.58f, 0.26f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.22f, 0.72f, 0.34f, 1.0f));
        if (ImGui::Button("Play Mode (RTS) [Tab]", ImVec2(-1.0f, 28.0f))) {
            pending_window_mode = 1;
        }
        ImGui::PopStyleColor(2);
        ImGui::Separator();

        ImGui::Text("LEGO Battles PC Port v%s", LB_VERSION_STRING);
        ImGui::TextDisabled("ROM: %s (%s)", rom.title().c_str(), rom.game_code().c_str());
        ImGui::TextDisabled("%.0f FPS | CPU %.2fms | Swap %.2fms", io.Framerate, last_cpu_ms, last_swap_ms);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("GPU: %s", gl_renderer.c_str());
        ImGui::PopStyleColor();
        const char* sync_items[] = {"Driver VSync", "DWM Sync", "Uncapped"};
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::Combo("Sync", &sync_mode, sync_items, 3)) {
            apply_sync_mode(sync_mode);
        }
        ImGui::Separator();

        // Map metadata (compact, zero clipping)
        ImGui::Text("Map: %s  (%ux%u | %s)", current_map.stem.c_str(),
                    current_map.width, current_map.height, current_map.tileset_name.c_str());
        ImGui::TextDisabled("Units: %zu | Items: %zu | Trigs: %zu",
                            current_map.placed_units.size(), current_map.placed_items.size(), current_map.triggers.size());
        ImGui::TextDisabled("Trees: %zu | Walls: %zu | Mines: %zu",
                            current_map.tree_count, current_map.placed_walls.size(), current_map.mines.size());

        ImGui::SetNextItemWidth(175.0f);
        ImGui::SliderFloat("Zoom", &zoom, 0.25f, 8.0f, "%.2fx", ImGuiSliderFlags_NoInput);
        if (ImGui::Button("Fit Map")) fit_camera(win_w, win_h);
        ImGui::SameLine();
        if (ImGui::Button("1:1 Pixels")) {
            zoom = 1.0f;
            cam_x = kSidebarWidth + 10.0f;
            cam_y = 10.0f;
        }

        // Map Layers & Overlays (clean 2-column grid, never clips)
        if (ImGui::CollapsingHeader("Map Layers & Overlays", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::BeginTable("LayersTbl", 2, ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableNextColumn();
                if (ImGui::Checkbox("Trees / Crystals", &show_trees)) rebuild_map_texture();
                ImGui::TableNextColumn();
                if (ImGui::Checkbox("Walls & Bridges", &show_walls)) rebuild_map_texture();

                ImGui::TableNextColumn();
                ImGui::Checkbox("Units & Bldgs", &show_units);
                ImGui::TableNextColumn();
                ImGui::Checkbox("Collectibles", &show_items);
                ImGui::EndTable();
            }
            if (show_units) {
                ImGui::Indent(14.0f);
                ImGui::Checkbox("Sprites", &show_2d_sprites);
                ImGui::SameLine();
                ImGui::Checkbox("Animate", &animate_sprites);
                ImGui::SameLine();
                ImGui::Checkbox("Labels", &show_unit_labels);
                ImGui::Unindent(14.0f);
            }
            if (ImGui::BeginTable("OverlaysTbl", 2, ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableNextColumn(); ImGui::Checkbox("Triggers (!TRIG)", &show_triggers);
                ImGui::TableNextColumn(); ImGui::Checkbox("Markers (!MARK)", &show_markers);

                ImGui::TableNextColumn(); ImGui::Checkbox("Mines (!MINE)", &show_mines);
                ImGui::TableNextColumn(); ImGui::Checkbox("Tile Grid (24x16)", &show_grid);

                ImGui::TableNextColumn(); ImGui::Checkbox("Terrain (L0)", &show_terrain_overlay);
                ImGui::TableNextColumn(); ImGui::Checkbox("Continents (L2)", &show_continent_overlay);
                ImGui::EndTable();
            }
        }

        // Floating Asset & Debug Tools (clean 2-column grid)
        if (ImGui::CollapsingHeader("Debug Tools", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::BeginTable("ToolsTbl", 2, ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableNextColumn(); ImGui::Checkbox("Tileset Atlas", &show_atlas);
                ImGui::TableNextColumn(); ImGui::Checkbox("Blueprints DB", &show_blueprints);

                ImGui::TableNextColumn(); ImGui::Checkbox("Sprite Viewer", &show_sprite_viewer);
                ImGui::TableNextColumn();
                ImGui::Checkbox("Audio Jukebox", &show_jukebox);
                if (audio_engine.is_any_audio_playing()) {
                    ImGui::SameLine(0.0f, 5.0f);
                    const ImVec2 icon_pos = ImGui::GetCursorScreenPos();
                    const float h_line = ImGui::GetFrameHeight();
                    const float cy = icon_pos.y + h_line * 0.5f;
                    const float x0 = icon_pos.x;
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    const ImU32 col = IM_COL32(90, 235, 130, 255);
                    // Speaker body + cone
                    dl->AddRectFilled(ImVec2(x0, cy - 2.5f), ImVec2(x0 + 3.5f, cy + 2.5f), col);
                    const ImVec2 cone[4] = {
                        ImVec2(x0 + 3.0f, cy - 2.5f),
                        ImVec2(x0 + 7.5f, cy - 5.5f),
                        ImVec2(x0 + 7.5f, cy + 5.5f),
                        ImVec2(x0 + 3.0f, cy + 2.5f),
                    };
                    dl->AddConvexPolyFilled(cone, 4, col);
                    // Animated sound waves (1..2 arcs pulsing with real time)
                    const int phase = static_cast<int>(SDL_GetTicks() / 220) % 3;
                    if (phase >= 1) {
                        dl->PathArcTo(ImVec2(x0 + 7.5f, cy), 3.2f, -0.85f, 0.85f, 8);
                        dl->PathStroke(col, 0, 1.5f);
                    }
                    if (phase >= 2) {
                        dl->PathArcTo(ImVec2(x0 + 7.5f, cy), 5.8f, -0.85f, 0.85f, 8);
                        dl->PathStroke(col, 0, 1.5f);
                    }
                    ImGui::Dummy(ImVec2(15.0f, h_line));
                    if (ImGui::IsItemHovered()) {
                        const int cur_s = audio_engine.current_stream_index();
                        if (cur_s >= 0 && cur_s < static_cast<int>(audio_engine.streams().size())) {
                            ImGui::SetTooltip("Playing: %s", audio_engine.streams()[static_cast<size_t>(cur_s)].name.c_str());
                        } else {
                            ImGui::SetTooltip("Playing SFX");
                        }
                    }
                }

                ImGui::TableNextColumn(); ImGui::Checkbox("3D Model Viewer", &show_model_viewer);
                ImGui::EndTable();
            }
        }

        // Hover inspector (compact + wrapped, never clips)
        if (ImGui::CollapsingHeader("Tile & Object Inspector", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (hover_x >= 0 && hover_y >= 0) {
                const size_t idx = static_cast<size_t>(hover_y) * current_map.width + hover_x;
                const uint16_t mt_id = current_map.metatile_ids[idx];
                const bool is_detail = mt_id >= lb::kDetailTileOffset;
                const uint8_t l0 = current_map.terrain_layer[idx];
                ImGui::Text("Cell (%d, %d) | MT #%u (%s)", hover_x, hover_y, mt_id, is_detail ? "Detail" : "Base");
                ImGui::Text("L0: %u (%s) | L1: 0x%02X | L2: %u",
                            l0, terrain_type_name(l0),
                            current_map.flags_layer[idx],
                            current_map.continent_layer[idx]);
                if (idx < current_map.tree_layer.size() && current_map.tree_layer[idx] != 0) {
                    ImGui::TextColored(ImVec4(0.45f, 0.92f, 0.45f, 1.0f), "Tree / Crystal (Auto-tile #%u)",
                                       current_map.tree_metatile_ids[idx]);
                }
                for (const auto& w : current_map.placed_walls) {
                    if (w.x == hover_x && w.y == hover_y) {
                        ImGui::TextColored(ImVec4(0.40f, 0.78f, 1.0f, 1.0f), "LEGO Wall (Slot %u, Grp %u)",
                                           w.player_slot, w.group_id);
                    }
                }
                for (size_t i = 0; i < current_map.placed_units.size(); ++i) {
                    const auto& u = current_map.placed_units[i];
                    bool hit = (u.x == hover_x && u.y == hover_y);
                    if (!hit && u.role_cat == 17) {
                        const bool is_horiz = ((u.unit_index & 1u) == 0u);
                        const int span = (u.unit_index == 2 || u.unit_index == 3) ? 6
                                       : (u.unit_index == 4 || u.unit_index == 5) ? 9 : 3;
                        const int bw = is_horiz ? span : 2;
                        const int bh = is_horiz ? 2 : span;
                        hit = (hover_x >= u.x && hover_x < u.x + bw && hover_y >= u.y && hover_y < u.y + bh);
                    }
                    if (hit) {
                        const lb::EntityBlueprint* bp = resolved_units[i].bp;
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.85f, 1.0f, 1.0f));
                        ImGui::TextWrapped("%s (Slot %u, Grp %u)", resolved_units[i].label, u.player_slot, u.group_id);
                        ImGui::PopStyleColor();
                        if (bp) {
                            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                            ImGui::TextWrapped("%s | HP:%u Cost:%u Rng:%u",
                                               bp->internal_name.c_str(), bp->max_hp, bp->cost, bp->attack_range);
                            if (!bp->asset_path.empty()) {
                                ImGui::TextWrapped("Asset: %s", bp->asset_path.c_str());
                            }
                            ImGui::PopStyleColor();
                        }
                    }
                }
                for (const auto& it : current_map.placed_items) {
                    if (it.x == hover_x && it.y == hover_y) {
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.90f, 0.55f, 1.0f, 1.0f));
                        ImGui::TextWrapped("Item #%u: %s (Grp %u)",
                                           it.collectible_id, lb::SpriteBank::collectible_slot_name(it.collectible_id), it.group_id);
                        ImGui::PopStyleColor();
                    }
                }
            } else {
                ImGui::TextDisabled("Hover over map to inspect tile/objects...");
            }
        }

        // Map selector list (Debugger Mode only!)
        ImGui::Separator();
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##filter", "Filter 122 maps (e.g. ck1, mp, pi)...", filter_buf, sizeof(filter_buf));
        const float map_list_h = std::max(120.0f, ImGui::GetContentRegionAvail().y);
        if (ImGui::BeginChild("MapList", ImVec2(0, map_list_h), true)) {
            for (int i = 0; i < static_cast<int>(map_paths.size()); ++i) {
                if (!contains_ci(map_paths[i], filter_buf)) continue;
                const bool is_sel = (i == selected_map_idx);
                if (ImGui::Selectable(map_paths[i].c_str(), is_sel)) {
                    select_map(i);
                }
            }
        }
        ImGui::EndChild();
        ImGui::End();
        } // end Debugger Mode sidebar

        // Optional floating Blueprints & Factions Browser window (Debugger Mode only)
        if (!play_mode && show_blueprints) {
            ImGui::SetNextWindowSize(ImVec2(760, 520), ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Blueprints & Factions Database", &show_blueprints)) {
                ImGui::InputTextWithHint("##bpfilter", "Search entities or factions (e.g. Dragon, Pirate, KCM01)...",
                                         bp_filter_buf, sizeof(bp_filter_buf));

                if (cached_bp_filter != bp_filter_buf) {
                    cached_bp_filter = bp_filter_buf;
                    filtered_entities.clear();
                    for (size_t i = 0; i < game_data.entities.size(); ++i) {
                        const auto& e = game_data.entities[i];
                        if (contains_ci(e.internal_name, cached_bp_filter) ||
                            contains_ci(e.display_name, cached_bp_filter) ||
                            contains_ci(e.asset_path, cached_bp_filter)) {
                            filtered_entities.push_back(i);
                        }
                    }
                    filtered_factions.clear();
                    for (size_t i = 0; i < game_data.factions.size(); ++i) {
                        if (contains_ci(game_data.factions[i].name, cached_bp_filter)) {
                            filtered_factions.push_back(i);
                        }
                    }
                }

                if (ImGui::BeginTabBar("DbTabs")) {
                    if (ImGui::BeginTabItem("Entities (551)")) {
                        if (ImGui::BeginTable("EntTable", 8, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
                            ImGui::TableSetupScrollFreeze(0, 1);
                            ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 36.0f);
                            ImGui::TableSetupColumn("Internal", ImGuiTableColumnFlags_WidthFixed, 145.0f);
                            ImGui::TableSetupColumn("Display Name", ImGuiTableColumnFlags_WidthFixed, 125.0f);
                            ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthFixed, 62.0f);
                            ImGui::TableSetupColumn("HP", ImGuiTableColumnFlags_WidthFixed, 42.0f);
                            ImGui::TableSetupColumn("Cost", ImGuiTableColumnFlags_WidthFixed, 42.0f);
                            ImGui::TableSetupColumn("Rng", ImGuiTableColumnFlags_WidthFixed, 34.0f);
                            ImGui::TableSetupColumn("Asset Path", ImGuiTableColumnFlags_WidthStretch);
                            ImGui::TableHeadersRow();

                            ImGuiListClipper clipper;
                            clipper.Begin(static_cast<int>(filtered_entities.size()));
                            while (clipper.Step()) {
                                for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                                    const auto& e = game_data.entities[filtered_entities[static_cast<size_t>(row)]];
                                    ImGui::TableNextRow();
                                    ImGui::TableNextColumn(); ImGui::Text("%u", e.id);
                                    ImGui::TableNextColumn(); ImGui::TextUnformatted(e.internal_name.c_str());
                                    ImGui::TableNextColumn(); ImGui::TextUnformatted(e.display_name.c_str());
                                    const char* kstr = "Coll";
                                    if (e.kind == lb::EntityKind::Unit) kstr = (e.render_mode == 2) ? "Unit 3D" : "Unit 2D";
                                    else if (e.kind == lb::EntityKind::Building) kstr = "Building";
                                    else if (e.kind == lb::EntityKind::Projectile) kstr = "Proj";
                                    ImGui::TableNextColumn(); ImGui::TextUnformatted(kstr);
                                    ImGui::TableNextColumn(); if (e.raw_type == 0) ImGui::Text("%u", e.max_hp); else ImGui::TextDisabled("-");
                                    ImGui::TableNextColumn(); if (e.raw_type == 0) ImGui::Text("%u", e.cost); else ImGui::TextDisabled("-");
                                    ImGui::TableNextColumn(); if (e.raw_type == 0) ImGui::Text("%u", e.attack_range); else ImGui::TextDisabled("-");
                                    ImGui::TableNextColumn(); ImGui::TextUnformatted(e.asset_path.c_str());
                                }
                            }
                            ImGui::EndTable();
                        }
                        ImGui::EndTabItem();
                    }

                    if (ImGui::BeginTabItem("Factions (130)")) {
                        if (ImGui::BeginChild("FacList")) {
                            for (size_t fi : filtered_factions) {
                                const auto& f = game_data.factions[fi];
                                char hdr[128];
                                std::snprintf(hdr, sizeof(hdr), "#%03u  %s  (%zu blueprints)", f.id, f.name.c_str(), f.roster_bp_ids.size());
                                if (ImGui::TreeNode(hdr)) {
                                    for (uint16_t bid : f.roster_bp_ids) {
                                        const lb::EntityBlueprint* bp = game_data.find_entity(bid);
                                        if (bp) {
                                            ImGui::BulletText("[%u] %s (%s) — HP:%u Cost:%u",
                                                              bp->id, bp->display_name.c_str(), bp->internal_name.c_str(),
                                                              bp->max_hp, bp->cost);
                                        }
                                    }
                                    ImGui::TreePop();
                                }
                            }
                        }
                        ImGui::EndChild();
                        ImGui::EndTabItem();
                    }
                    ImGui::EndTabBar();
                }
            }
            ImGui::End();
        }

        // Optional floating Interactive 3D Model Viewer (Debugger Mode only)
        if (!play_mode && show_model_viewer) {
            ImGui::SetNextWindowSize(ImVec2(840, 560), ImGuiCond_FirstUseEver);
            const ImGuiWindowFlags mv_win_flags = io.KeyCtrl ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoMove;
            if (ImGui::Begin("3D Model Viewer (Models/*.nsbmd)", &show_model_viewer, mv_win_flags)) {
                ImGui::BeginChild("MvLeft", ImVec2(220, 0), true);
                ImGui::InputTextWithHint("##mvfilter", "Filter models...", mv_filter_buf, sizeof(mv_filter_buf));
                ImGui::Separator();
                for (int i = 0; i < static_cast<int>(nsbmd_paths.size()); ++i) {
                    if (!contains_ci(nsbmd_paths[static_cast<size_t>(i)], mv_filter_buf)) continue;
                    if (ImGui::Selectable(nsbmd_paths[static_cast<size_t>(i)].c_str(), i == mv_selected_idx)) {
                        mv_selected_idx = i;
                    }
                }
                ImGui::EndChild();

                ImGui::SameLine();
                ImGui::BeginChild("MvRight", ImVec2(0, 0), false);
                static const char* mv_team_names[] = {"Red (Pal 0)", "Blue (Pal 2)", "Green (Pal 4)", "Gold (Pal 6)", "Purple (Pal 8)", "White (Pal 10)"};
                static const int mv_team_subpals[] = {0, 2, 4, 6, 8, 10};
                ImGui::SetNextItemWidth(135.0f);
                ImGui::Combo("Team", &mv_team_idx, mv_team_names, 6);
                ImGui::SameLine();
                ImGui::Checkbox("Auto-Rotate", &mv_autorotate);
                ImGui::SameLine();
                ImGui::Checkbox("Lighting", &mv_lighting);
                ImGui::SameLine();
                ImGui::Checkbox("Wireframe", &mv_wireframe);
                ImGui::SameLine();
                if (ImGui::Button("Reset Cam")) {
                    mv_yaw = 35.0f;
                    mv_pitch = 22.0f;
                    mv_dist = 3.0f;
                }

                if (mv_autorotate) {
                    mv_yaw += 35.0f * dt;
                    if (mv_yaw >= 360.0f) mv_yaw -= 360.0f;
                }

                if (mv_selected_idx >= 0 && mv_selected_idx < static_cast<int>(nsbmd_paths.size())) {
                    lb::UploadedNsbmd* up = model_renderer.get_model(rom, nsbmd_paths[static_cast<size_t>(mv_selected_idx)]);
                    if (up) {
                        int render_frame = -1;
                        if (up->has_anim && !up->anim.clips.empty()) {
                            if (mv_last_model_idx != mv_selected_idx) {
                                mv_last_model_idx = mv_selected_idx;
                                // Default to Idle if animated, else first animated clip (e.g. Move) so the viewer feels alive
                                mv_clip_idx = 0;
                                if (up->anim.clips[0].frame_count() <= 1) {
                                    for (size_t ci = 1; ci < up->anim.clips.size(); ++ci) {
                                        if (up->anim.clips[ci].frame_count() > 1) {
                                            mv_clip_idx = static_cast<int>(ci);
                                            break;
                                        }
                                    }
                                }
                                mv_anim_frame = static_cast<float>(up->anim.clips[static_cast<size_t>(mv_clip_idx)].start_frame);
                                mv_anim_playing = true;
                            }
                            mv_clip_idx = std::clamp(mv_clip_idx, 0, static_cast<int>(up->anim.clips.size()) - 1);
                            const auto& clip = up->anim.clips[static_cast<size_t>(mv_clip_idx)];

                            static const char* speed_labels[] = {"0.5x", "1x", "1.5x", "2x"};
                            static const float speed_mults[] = {0.5f, 1.0f, 1.5f, 2.0f};

                            char cur_clip_lbl[64];
                            std::snprintf(cur_clip_lbl, sizeof(cur_clip_lbl), "%s (%d-%d)",
                                          clip.name.c_str(), clip.start_frame, clip.end_frame);
                            ImGui::SetNextItemWidth(145.0f);
                            if (ImGui::BeginCombo("Anim", cur_clip_lbl)) {
                                for (int ci = 0; ci < static_cast<int>(up->anim.clips.size()); ++ci) {
                                    const auto& c = up->anim.clips[static_cast<size_t>(ci)];
                                    char item_lbl[64];
                                    std::snprintf(item_lbl, sizeof(item_lbl), "%s (%d-%d)", c.name.c_str(), c.start_frame, c.end_frame);
                                    if (ImGui::Selectable(item_lbl, ci == mv_clip_idx)) {
                                        mv_clip_idx = ci;
                                        mv_anim_frame = static_cast<float>(c.start_frame);
                                    }
                                }
                                ImGui::EndCombo();
                            }

                            const auto& active_clip = up->anim.clips[static_cast<size_t>(mv_clip_idx)];
                            const int clip_len = std::max(1, active_clip.frame_count());
                            if (mv_anim_playing && clip_len > 1) {
                                const float fps = (30.0f / static_cast<float>(std::max(1, active_clip.frame_divisor))) * speed_mults[mv_speed_idx];
                                mv_anim_frame += dt * fps;
                                if (mv_anim_frame > static_cast<float>(active_clip.end_frame) + 0.999f ||
                                    mv_anim_frame < static_cast<float>(active_clip.start_frame)) {
                                    mv_anim_frame = static_cast<float>(active_clip.start_frame);
                                }
                            } else {
                                mv_anim_frame = std::clamp(mv_anim_frame,
                                                           static_cast<float>(active_clip.start_frame),
                                                           static_cast<float>(active_clip.end_frame));
                            }

                            ImGui::SameLine();
                            if (ImGui::Button(mv_anim_playing ? "Pause" : "Play", ImVec2(52.0f, 0.0f))) {
                                mv_anim_playing = !mv_anim_playing;
                            }
                            ImGui::SameLine();
                            if (ImGui::Button("<")) {
                                mv_anim_playing = false;
                                int fi = static_cast<int>(mv_anim_frame) - 1;
                                if (fi < active_clip.start_frame) fi = active_clip.end_frame;
                                mv_anim_frame = static_cast<float>(fi);
                            }
                            ImGui::SameLine();
                            if (ImGui::Button(">")) {
                                mv_anim_playing = false;
                                int fi = static_cast<int>(mv_anim_frame) + 1;
                                if (fi > active_clip.end_frame) fi = active_clip.start_frame;
                                mv_anim_frame = static_cast<float>(fi);
                            }
                            ImGui::SameLine();
                            int frame_int = std::clamp(static_cast<int>(mv_anim_frame), active_clip.start_frame, active_clip.end_frame);
                            ImGui::SetNextItemWidth(115.0f);
                            if (ImGui::SliderInt("##mvframe", &frame_int, active_clip.start_frame, active_clip.end_frame, "Fr %d")) {
                                mv_anim_playing = false;
                                mv_anim_frame = static_cast<float>(frame_int);
                            }
                            ImGui::SameLine();
                            ImGui::SetNextItemWidth(58.0f);
                            ImGui::Combo("##mvspd", &mv_speed_idx, speed_labels, 4);

                            render_frame = frame_int;
                        } else {
                            mv_last_model_idx = mv_selected_idx;
                            ImGui::TextDisabled("No .nsbca skeletal animation for this model");
                        }

                        ImGui::Text("%s  |  %zu triangles  |  %zu textures",
                                    up->model.model_name.c_str(),
                                    up->model.total_triangles(),
                                    up->model.textures.size());
                        ImGui::TextDisabled("Drag: Orbit | Wheel: Zoom | Hold Ctrl: Move Window");
                        const ImVec2 avail = ImGui::GetContentRegionAvail();
                        const int vw = std::max(128, static_cast<int>(avail.x));
                        const int vh = std::max(128, static_cast<int>(avail.y));
                        const GLuint preview_tex = model_renderer.render_preview(
                            *up, vw, vh, mv_yaw, mv_pitch, mv_dist, mv_wireframe, mv_lighting, false,
                            mv_team_subpals[mv_team_idx], render_frame);
                        if (preview_tex != 0) {
                            const ImVec2 vp_pos = ImGui::GetCursorScreenPos();
                            const ImVec2 vp_size(static_cast<float>(vw), static_cast<float>(vh));
                            ImGui::GetWindowDrawList()->AddImage(
                                static_cast<ImTextureID>(preview_tex),
                                vp_pos,
                                ImVec2(vp_pos.x + vp_size.x, vp_pos.y + vp_size.y),
                                ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));

                            if (!io.KeyCtrl) {
                                ImGui::InvisibleButton("##mv_orbit", vp_size, ImGuiButtonFlags_MouseButtonLeft);
                                if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
                                    mv_autorotate = false;
                                    mv_yaw -= io.MouseDelta.x * 0.65f;
                                    mv_pitch = std::clamp(mv_pitch + io.MouseDelta.y * 0.55f, -80.0f, 80.0f);
                                }
                                if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f) {
                                    mv_dist = std::clamp(mv_dist * std::pow(0.9f, io.MouseWheel), 1.3f, 7.5f);
                                }
                            } else {
                                ImGui::Dummy(vp_size);
                            }
                        }
                    } else {
                        ImGui::TextDisabled("Failed to decode %s", nsbmd_paths[static_cast<size_t>(mv_selected_idx)].c_str());
                    }
                }
                ImGui::EndChild();
            }
            ImGui::End();
        }

        // Optional floating Audio Jukebox window (Debugger Mode only)
        if (!play_mode && show_jukebox) {
            ImGui::SetNextWindowSize(ImVec2(540, 480), ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Audio Jukebox (Sound/sound_data.sdat)", &show_jukebox)) {
                if (ImGui::BeginTabBar("AudioTabs")) {
                    if (ImGui::BeginTabItem("Music Tracks (98)")) {
                        const int cur_idx = audio_engine.current_stream_index();
                        if (cur_idx >= 0 && cur_idx < static_cast<int>(audio_engine.streams().size())) {
                            const auto& cur = audio_engine.streams()[static_cast<size_t>(cur_idx)];
                            const float pos_s = audio_engine.music_progress_sec();
                            const float dur_s = std::max(0.01f, audio_engine.music_duration_sec());
                            ImGui::Text("Playing: %s", cur.name.c_str());
                            char overlay[64];
                            std::snprintf(overlay, sizeof(overlay), "%02d:%02d / %02d:%02d",
                                          static_cast<int>(pos_s) / 60, static_cast<int>(pos_s) % 60,
                                          static_cast<int>(dur_s) / 60, static_cast<int>(dur_s) % 60);
                            ImGui::ProgressBar(std::clamp(pos_s / dur_s, 0.0f, 1.0f), ImVec2(-1.0f, 0.0f), overlay);
                        } else {
                            ImGui::TextDisabled("No music playing — click any track below to play");
                        }

                        if (ImGui::Button("Stop Music")) audio_engine.stop_music();
                        ImGui::SameLine();
                        if (ImGui::Checkbox("Loop", &jb_loop_music)) audio_engine.set_music_loop(jb_loop_music);
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(160.0f);
                        if (ImGui::SliderInt("Vol", &jb_music_vol, 0, 100, "%d%%")) {
                            audio_engine.set_music_volume(static_cast<float>(jb_music_vol) / 100.0f);
                        }

                        ImGui::InputTextWithHint("##jbfilter", "Filter tracks (e.g. KING, PIRATE, MARS, BATTLE)...",
                                                 jb_filter_buf, sizeof(jb_filter_buf));
                        if (ImGui::BeginChild("StrmList", ImVec2(0, 0), true)) {
                            const auto& strms = audio_engine.streams();
                            for (size_t i = 0; i < strms.size(); ++i) {
                                if (!contains_ci(strms[i].name, jb_filter_buf)) continue;
                                char row_lbl[128];
                                std::snprintf(row_lbl, sizeof(row_lbl), "[%02zu] %s  (%.1fs, %uHz)",
                                              i, strms[i].name.c_str(), strms[i].duration_sec, strms[i].sample_rate);
                                if (ImGui::Selectable(row_lbl, static_cast<int>(i) == cur_idx)) {
                                    audio_engine.play_stream(i, jb_loop_music);
                                }
                            }
                        }
                        ImGui::EndChild();
                        ImGui::EndTabItem();
                    }

                    if (ImGui::BeginTabItem("SFX Banks (237)")) {
                        ImGui::SetNextItemWidth(160.0f);
                        if (ImGui::SliderInt("SFX Vol", &jb_sfx_vol, 0, 100, "%d%%")) {
                            audio_engine.set_sfx_volume(static_cast<float>(jb_sfx_vol) / 100.0f);
                        }
                        const auto& banks = audio_engine.wave_banks();
                        if (!banks.empty()) {
                            jb_selected_bank = std::clamp(jb_selected_bank, 0, static_cast<int>(banks.size()) - 1);
                            ImGui::SetNextItemWidth(260.0f);
                            if (ImGui::BeginCombo("Wave Bank", banks[static_cast<size_t>(jb_selected_bank)].name.c_str())) {
                                for (int b = 0; b < static_cast<int>(banks.size()); ++b) {
                                    char blbl[96];
                                    std::snprintf(blbl, sizeof(blbl), "%s (%u SFX)",
                                                  banks[static_cast<size_t>(b)].name.c_str(),
                                                  banks[static_cast<size_t>(b)].swav_count);
                                    if (ImGui::Selectable(blbl, b == jb_selected_bank)) jb_selected_bank = b;
                                }
                                ImGui::EndCombo();
                            }
                            ImGui::SetNextItemWidth(-1.0f);
                            ImGui::InputTextWithHint("##jbsfxfilter", "Filter SFX (e.g. KING, SPELL, CLICK, MINIKIT)...",
                                                     jb_sfx_filter_buf, sizeof(jb_sfx_filter_buf));
                            ImGui::Separator();
                            if (ImGui::BeginChild("SfxList", ImVec2(0, 0), true)) {
                                const auto& bank = banks[static_cast<size_t>(jb_selected_bank)];
                                for (uint32_t s = 0; s < bank.swav_count; ++s) {
                                    const std::string& nm = (s < bank.swav_names.size() && !bank.swav_names[s].empty())
                                                                ? bank.swav_names[s]
                                                                : "(unreferenced)";
                                    if (!contains_ci(nm, jb_sfx_filter_buf)) continue;
                                    char row_lbl[256];
                                    std::snprintf(row_lbl, sizeof(row_lbl), "[#%02u] %s", s, nm.c_str());
                                    if (ImGui::Selectable(row_lbl, false)) {
                                        audio_engine.play_sfx(static_cast<size_t>(jb_selected_bank), s);
                                    }
                                }
                            }
                            ImGui::EndChild();
                        }
                        ImGui::EndTabItem();
                    }
                    ImGui::EndTabBar();
                }
            }
            ImGui::End();
        }

        // Optional floating Sprite Sheet Viewer (Debugger Mode only)
        if (!play_mode && show_sprite_viewer) {
            ImGui::SetNextWindowSize(ImVec2(760, 520), ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Sprite Sheet Viewer (Sprites/*.NCBR)", &show_sprite_viewer)) {
                static const char* team_names[] = {"Red (Pal 0)", "Blue (Pal 2)", "Green (Pal 4)", "Gold (Pal 6)", "Purple (Pal 8)", "White (Pal 10)"};
                static const int team_subpals[] = {0, 2, 4, 6, 8, 10};
                ImGui::SetNextItemWidth(160.0f);
                ImGui::Combo("Team Palette", &sv_team_idx, team_names, 6);
                ImGui::SameLine();
                ImGui::InputTextWithHint("##svfilter", "Filter sprites (e.g. k_hrm, bld_mtd, p_mel)...", sv_filter_buf, sizeof(sv_filter_buf));

                const auto& ncbrs = sprite_bank.all_sprite_ncbrs();
                ImGui::BeginChild("SvList", ImVec2(220, 0), true);
                for (int i = 0; i < static_cast<int>(ncbrs.size()); ++i) {
                    if (!contains_ci(ncbrs[static_cast<size_t>(i)], sv_filter_buf)) continue;
                    const bool sel = (i == sv_selected_idx);
                    if (ImGui::Selectable(ncbrs[static_cast<size_t>(i)].c_str(), sel)) {
                        sv_selected_idx = i;
                    }
                }
                ImGui::EndChild();

                ImGui::SameLine();
                ImGui::BeginChild("SvPreview", ImVec2(0, 0), true);
                if (sv_selected_idx >= 0 && sv_selected_idx < static_cast<int>(ncbrs.size())) {
                    const std::string& spath = ncbrs[static_cast<size_t>(sv_selected_idx)];
                    const lb::SpriteTexture* stex = sprite_bank.get_ncbr_texture(rom, spath, team_subpals[sv_team_idx]);
                    if (stex) {
                        ImGui::Text("%s (%dx%d px)", spath.c_str(), stex->width, stex->height);
                        const float scale = (stex->width <= 128) ? 3.0f : 2.0f;
                        ImGui::Image(static_cast<ImTextureID>(stex->gl_id),
                                     ImVec2(stex->width * scale, stex->height * scale));
                    } else {
                        ImGui::TextDisabled("Could not decode %s", spath.c_str());
                    }
                }
                ImGui::EndChild();
            }
            ImGui::End();
        }

        // Optional floating Tileset Atlas window (Debugger Mode only)
        if (!play_mode && show_atlas && atlas_tex.id != 0) {
            ImGui::SetNextWindowSize(ImVec2(320, 600), ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Tileset Atlas (8x8 NCGR)", &show_atlas)) {
                ImGui::Text("%s (%dx%d px, %u tiles)",
                            current_map.tileset_name.c_str(),
                            atlas_tex.width, atlas_tex.height,
                            current_map.tileset_gfx.tile_count_8x8());
                ImGui::Image(static_cast<ImTextureID>(atlas_tex.id),
                             ImVec2(atlas_tex.width * 2.0f, atlas_tex.height * 2.0f));
            }
            ImGui::End();
        }

        ImGui::Render();
        int fb_w = 0, fb_h = 0;
        SDL_GL_GetDrawableSize(window, &fb_w, &fb_h);
        glViewport(0, 0, fb_w, fb_h);
        glClearColor(0.10f, 0.11f, 0.13f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        const uint64_t pre_swap = SDL_GetPerformanceCounter();
        last_cpu_ms = static_cast<float>((pre_swap - frame_start) * 1000.0 / perf_freq);

        SDL_GL_SwapWindow(window);
#ifdef _WIN32
        if (sync_mode == 1) {
            glFinish();
            DwmFlush();
        }
#endif
        const uint64_t post_swap = SDL_GetPerformanceCounter();
        last_swap_ms = static_cast<float>((post_swap - pre_swap) * 1000.0 / perf_freq);
    }

    audio_engine.shutdown_audio_device();
    model_renderer.shutdown();
    sprite_bank.clear_textures();
    map_tex.destroy();
    terrain_tex.destroy();
    continent_tex.destroy();
    atlas_tex.destroy();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(gl_ctx);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
