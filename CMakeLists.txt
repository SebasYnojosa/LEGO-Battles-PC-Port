cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0141 NEW)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(lego_battles_pc VERSION 0.0.1.4 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

# Fetch SDL2 (static build so the executable is self-contained)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    SDL2
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG        release-2.30.11
    GIT_SHALLOW    TRUE
)

# Fetch Dear ImGui
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.91.8
    GIT_SHALLOW    TRUE
)

FetchContent_MakeAvailable(SDL2 imgui)

# Build Dear ImGui static library with SDL2 + OpenGL3 backends
add_library(imgui_lib STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(imgui_lib PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_link_libraries(imgui_lib PUBLIC SDL2::SDL2-static)

find_package(OpenGL REQUIRED)

add_executable(lego_battles_pc
    src/main.cpp
    src/audio/sdat_audio.cpp
    src/core/nds_rom.cpp
    src/core/pmoc.cpp
    src/data/game_data.cpp
    src/gfx/model_renderer.cpp
    src/gfx/nitro_gfx.cpp
    src/gfx/nsbca.cpp
    src/gfx/nsbmd.cpp
    src/gfx/sprite_bank.cpp
    src/map/map_loader.cpp
    src/sim/rts_sim.cpp
)

set_target_properties(lego_battles_pc PROPERTIES
    OUTPUT_NAME "lego-battles-pc-windows"
)
target_include_directories(lego_battles_pc PRIVATE src)
target_compile_definitions(lego_battles_pc PRIVATE
    LB_VERSION_STRING="${PROJECT_VERSION}"
)
if(WIN32)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/src/version.rc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/version.rc"
        @ONLY
    )
    target_sources(lego_battles_pc PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
endif()
target_link_libraries(lego_battles_pc PRIVATE
    SDL2::SDL2main
    SDL2::SDL2-static
    imgui_lib
    OpenGL::GL
    $<$<PLATFORM_ID:Windows>:dwmapi>
    $<$<PLATFORM_ID:Windows>:comdlg32>
)

if(MSVC)
    target_compile_options(lego_battles_pc PRIVATE /W4 /utf-8)
    target_compile_definitions(lego_battles_pc PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()
