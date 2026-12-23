#include "core/nds_rom.hpp"
#include "gfx/nitro_gfx.hpp"
#include "map/map_loader.hpp"

#include <SDL.h>
#include <SDL_opengl.h>

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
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

std::string find_default_rom() {
    namespace fs = std::filesystem;
    const std::vector<std::string> search_dirs = {".", "..", "../.."};
    for (const auto& dir : search_dirs) {
        std::error_code ec;
        if (!fs::exists(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.is_regular_file() && entry.path().extension() == ".nds") {
                return entry.path().string();
            }
        }
    }
    return "LEGO Battles (USA) (En,Fr,Es).nds";
}

bool contains_ci(const std::string& haystack, const char* needle) {
    if (!needle || needle[0] == '\0') return true;
    std::string h = haystack;
    std::string n = needle;
    for (char& c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return h.find(n) != std::string::npos;
}

ImU32 terrain_debug_color(uint8_t val) {
    switch (val) {
        case 0: return IM_COL32(30, 110, 240, 110);  // Water
        case 1: return IM_COL32(220, 200, 90, 110);  // Sand / shallow
        case 2: return IM_COL32(50, 200, 70, 90);    // Passable ground
        case 3: return IM_COL32(210, 120, 40, 120);  // Cliff / wall
        case 4: return IM_COL32(150, 60, 220, 120);  // Special
        case 5: return IM_COL32(230, 50, 50, 120);   // Impassable / high plateau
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

int run_verify_all(const lb::NdsRom& rom) {
    const auto maps = rom.list_prefix("Maps/");
    int passed = 0;
    int failed = 0;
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
        passed++;
    }
    std::cout << "Verified " << passed << " maps OK, " << failed << " failed (ROM: "
              << rom.title() << " / " << rom.game_code() << ")\n";
    return failed == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    std::string rom_path;
    bool verify_all = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--verify-all") {
            verify_all = true;
        } else {
            rom_path = arg;
        }
    }

    if (rom_path.empty()) {
        rom_path = find_default_rom();
    }

    lb::NdsRom rom;
    std::string err;
    if (!rom.open(rom_path, &err)) {
        std::cerr << "Error opening ROM: " << err << "\n";
        return 1;
    }

    if (verify_all) {
        return run_verify_all(rom);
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

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        std::cerr << "SDL_Init error: " << SDL_GetError() << "\n";
        return 1;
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
        "LEGO Battles PC Port — Map Viewer",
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
    SDL_GL_SetSwapInterval(1); // VSync

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui_ImplSDL2_InitForOpenGL(window, gl_ctx);
    ImGui_ImplOpenGL3_Init("#version 130");

    lb::LoadedMap current_map;
    GlTexture map_tex;
    GlTexture atlas_tex;
    int selected_map_idx = 0;
    std::string status_msg;

    float cam_x = 0.0f;
    float cam_y = 0.0f;
    float zoom = 1.0f;
    bool is_fullscreen = false;

    auto toggle_fullscreen = [&]() {
        is_fullscreen = !is_fullscreen;
        SDL_SetWindowFullscreen(window, is_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    };

    auto fit_camera = [&](int win_w, int win_h) {
        const float sidebar_w = 300.0f;
        const float view_w = std::max(200.0f, static_cast<float>(win_w) - sidebar_w);
        const float view_h = std::max(200.0f, static_cast<float>(win_h));
        if (map_tex.width > 0 && map_tex.height > 0) {
            const float zx = view_w / static_cast<float>(map_tex.width);
            const float zy = view_h / static_cast<float>(map_tex.height);
            zoom = std::clamp(std::min(zx, zy) * 0.95f, 0.25f, 4.0f);
            cam_x = sidebar_w + (view_w - map_tex.width * zoom) * 0.5f;
            cam_y = (view_h - map_tex.height * zoom) * 0.5f;
        }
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
        int w = 0, h = 0;
        auto rgba = lb::render_map_rgba(current_map, w, h);
        map_tex.upload_rgba(w, h, rgba);

        int aw = 0, ah = 0;
        auto atlas_rgba = lb::render_tileset_atlas_rgba(current_map.tileset_gfx, current_map.tileset_pal, aw, ah);
        atlas_tex.upload_rgba(aw, ah, atlas_rgba);

        status_msg = "Loaded " + current_map.nitro_path;
        int win_w = 1440, win_h = 900;
        SDL_GetWindowSize(window, &win_w, &win_h);
        fit_camera(win_w, win_h);
    };

    select_map(0);

    bool show_grid = false;
    bool show_terrain_overlay = false;
    bool show_continent_overlay = false;
    bool show_markers = true;
    bool show_mines = true;
    bool show_atlas = false;
    char filter_buf[128]{};

    bool dragging = false;
    int last_mouse_x = 0;
    int last_mouse_y = 0;

    bool running = true;
    uint64_t prev_ticks = SDL_GetPerformanceCounter();
    const double perf_freq = static_cast<double>(SDL_GetPerformanceFrequency());

    while (running) {
        const uint64_t now_ticks = SDL_GetPerformanceCounter();
        const float dt = static_cast<float>((now_ticks - prev_ticks) / perf_freq);
        prev_ticks = now_ticks;

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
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
                    } else {
                        running = false;
                    }
                }
            }

            const bool want_mouse = ImGui::GetIO().WantCaptureMouse;
            if (!want_mouse) {
                if (ev.type == SDL_MOUSEBUTTONDOWN &&
                    (ev.button.button == SDL_BUTTON_LEFT || ev.button.button == SDL_BUTTON_RIGHT || ev.button.button == SDL_BUTTON_MIDDLE)) {
                    dragging = true;
                    last_mouse_x = ev.button.x;
                    last_mouse_y = ev.button.y;
                } else if (ev.type == SDL_MOUSEBUTTONUP) {
                    dragging = false;
                } else if (ev.type == SDL_MOUSEMOTION && dragging) {
                    cam_x += static_cast<float>(ev.motion.x - last_mouse_x);
                    cam_y += static_cast<float>(ev.motion.y - last_mouse_y);
                    last_mouse_x = ev.motion.x;
                    last_mouse_y = ev.motion.y;
                } else if (ev.type == SDL_MOUSEWHEEL) {
                    int mx = 0, my = 0;
                    SDL_GetMouseState(&mx, &my);
                    const float old_zoom = zoom;
                    const float factor = (ev.wheel.y > 0) ? 1.15f : (1.0f / 1.15f);
                    zoom = std::clamp(zoom * factor, 0.25f, 8.0f);
                    const float ratio = zoom / old_zoom;
                    cam_x = static_cast<float>(mx) - (static_cast<float>(mx) - cam_x) * ratio;
                    cam_y = static_cast<float>(my) - (static_cast<float>(my) - cam_y) * ratio;
                }
            } else if (ev.type == SDL_MOUSEBUTTONUP) {
                dragging = false;
            }
        }

        // Keyboard WASD / Arrow panning
        if (!ImGui::GetIO().WantCaptureKeyboard) {
            const Uint8* keys = SDL_GetKeyboardState(nullptr);
            const float pan_speed = 650.0f * dt;
            if (keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT])  cam_x += pan_speed;
            if (keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT]) cam_x -= pan_speed;
            if (keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP])    cam_y += pan_speed;
            if (keys[SDL_SCANCODE_S] || keys[SDL_SCANCODE_DOWN])  cam_y -= pan_speed;
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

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

        // Optional Layer 0 / Layer 2 debug overlays
        if (show_terrain_overlay || show_continent_overlay) {
            for (int my = 0; my < current_map.height; ++my) {
                const float y0 = cam_y + my * cell_h;
                const float y1 = y0 + cell_h;
                if (y1 < 0 || y0 > win_h) continue;
                for (int mx = 0; mx < current_map.width; ++mx) {
                    const float x0 = cam_x + mx * cell_w;
                    const float x1 = x0 + cell_w;
                    if (x1 < 0 || x0 > win_w) continue;
                    const size_t idx = static_cast<size_t>(my) * current_map.width + mx;
                    if (show_terrain_overlay) {
                        bg->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), terrain_debug_color(current_map.terrain_layer[idx]));
                    }
                    if (show_continent_overlay) {
                        ImU32 col = continent_debug_color(current_map.continent_layer[idx]);
                        if (col != 0) bg->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), col);
                    }
                }
            }
        }

        // Optional tile grid (24x16 cells)
        if (show_grid && zoom >= 0.5f) {
            const ImU32 grid_col = IM_COL32(255, 255, 255, 55);
            for (int mx = 0; mx <= current_map.width; ++mx) {
                const float x = cam_x + mx * cell_w;
                bg->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), grid_col);
            }
            for (int my = 0; my <= current_map.height; ++my) {
                const float y = cam_y + my * cell_h;
                bg->AddLine(ImVec2(p0.x, y), ImVec2(p1.x, y), grid_col);
            }
        }

        // Optional !MARK and !MINE overlays
        if (show_markers) {
            for (const auto& pt : current_map.markers) {
                const float cx = cam_x + (pt.x + 0.5f) * cell_w;
                const float cy = cam_y + (pt.y + 0.5f) * cell_h;
                bg->AddCircleFilled(ImVec2(cx, cy), std::max(4.0f, 4.0f * zoom), IM_COL32(255, 220, 40, 220));
                bg->AddCircle(ImVec2(cx, cy), std::max(4.0f, 4.0f * zoom), IM_COL32(20, 20, 20, 255), 0, 1.5f);
                if (zoom >= 0.8f) {
                    char lbl[16];
                    std::snprintf(lbl, sizeof(lbl), "M%u", pt.group_id);
                    bg->AddText(ImVec2(cx + 6.0f, cy - 7.0f), IM_COL32(255, 240, 120, 255), lbl);
                }
            }
        }
        if (show_mines) {
            for (const auto& pt : current_map.mines) {
                const float cx = cam_x + (pt.x + 0.5f) * cell_w;
                const float cy = cam_y + (pt.y + 0.5f) * cell_h;
                const float r = std::max(5.0f, 5.5f * zoom);
                bg->AddRectFilled(ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), IM_COL32(50, 230, 255, 220));
                bg->AddRect(ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), IM_COL32(0, 0, 0, 255), 0.0f, 0, 1.5f);
                if (zoom >= 0.8f) {
                    char lbl[16];
                    std::snprintf(lbl, sizeof(lbl), "MINE%u", pt.group_id);
                    bg->AddText(ImVec2(cx + r + 3.0f, cy - 7.0f), IM_COL32(140, 245, 255, 255), lbl);
                }
            }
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
                const float hx0 = cam_x + tx * cell_w;
                const float hy0 = cam_y + ty * cell_h;
                bg->AddRect(ImVec2(hx0, hy0), ImVec2(hx0 + cell_w, hy0 + cell_h), IM_COL32(255, 255, 80, 255), 0.0f, 0, 2.0f);
            }
        }

        // Left Sidebar UI
        ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(300.0f, static_cast<float>(win_h)), ImGuiCond_Always);
        ImGui::Begin("LEGO Battles Map Viewer", nullptr,
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);

        ImGui::Text("ROM: %s (%s)", rom.title().c_str(), rom.game_code().c_str());
        ImGui::TextDisabled("NitroFS: %zu files | %zu maps", rom.files().size(), map_paths.size());
        ImGui::Separator();

        // Map metadata
        ImGui::Text("Map: %s", current_map.stem.c_str());
        ImGui::Text("Size: %ux%u cells (%dx%d px)", current_map.width, current_map.height, map_tex.width, map_tex.height);
        ImGui::Text("Tileset: %s", current_map.tileset_name.c_str());
        ImGui::Text("Detail tiles: %zu | Markers: %zu | Mines: %zu",
                    current_map.detail_metatiles.size(), current_map.markers.size(), current_map.mines.size());

        ImGui::Separator();
        ImGui::SliderFloat("Zoom", &zoom, 0.25f, 6.0f, "%.2fx");
        if (ImGui::Button("Fit Map")) fit_camera(win_w, win_h);
        ImGui::SameLine();
        if (ImGui::Button("1:1 Pixels")) {
            zoom = 1.0f;
            cam_x = 310.0f;
            cam_y = 10.0f;
        }

        ImGui::Checkbox("Tile Grid (24x16)", &show_grid);
        ImGui::Checkbox("Terrain Overlay (Layer 0)", &show_terrain_overlay);
        ImGui::Checkbox("Continent Overlay (Layer 2)", &show_continent_overlay);
        ImGui::Checkbox("Markers (!MARK)", &show_markers);
        ImGui::SameLine();
        ImGui::Checkbox("Mines (!MINE)", &show_mines);
        ImGui::Checkbox("Show Tileset Atlas", &show_atlas);

        // Hover inspector
        ImGui::Separator();
        ImGui::Text("Tile Inspector");
        if (hover_x >= 0 && hover_y >= 0) {
            const size_t idx = static_cast<size_t>(hover_y) * current_map.width + hover_x;
            const uint16_t mt_id = current_map.metatile_ids[idx];
            const bool is_detail = mt_id >= lb::kDetailTileOffset;
            ImGui::Text("Cell: (%d, %d)", hover_x, hover_y);
            ImGui::Text("Metatile: %u (%s %u)", mt_id,
                        is_detail ? "Detail" : "Base",
                        is_detail ? (mt_id - lb::kDetailTileOffset) : mt_id);
            ImGui::Text("L0 Terrain: %u | L1 Flags: 0x%02X | L2 Cont: %u",
                        current_map.terrain_layer[idx],
                        current_map.flags_layer[idx],
                        current_map.continent_layer[idx]);
            lb::Metatile3x2 mt{};
            if (current_map.get_metatile(mt_id, mt)) {
                ImGui::TextDisabled("8x8: [%u,%u,%u / %u,%u,%u]",
                                    mt[0] & 0x3FF, mt[1] & 0x3FF, mt[2] & 0x3FF,
                                    mt[3] & 0x3FF, mt[4] & 0x3FF, mt[5] & 0x3FF);
            }
        } else {
            ImGui::TextDisabled("Hover over map to inspect tile...");
        }

        // Map selector list
        ImGui::Separator();
        ImGui::InputTextWithHint("##filter", "Filter maps (e.g. ck1, mp, pi)...", filter_buf, sizeof(filter_buf));
        if (ImGui::BeginChild("MapList", ImVec2(0, 0), true)) {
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

        // Optional floating Tileset Atlas window
        if (show_atlas && atlas_tex.id != 0) {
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
        glViewport(0, 0, win_w, win_h);
        glClearColor(0.10f, 0.11f, 0.13f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window);
    }

    map_tex.destroy();
    atlas_tex.destroy();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(gl_ctx);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
