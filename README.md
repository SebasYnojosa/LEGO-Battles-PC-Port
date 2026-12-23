# LEGO Battles — Native PC Port (WIP)

A decomp-guided native C++20 PC port of **LEGO Battles** (Nintendo DS, USA `C5SE`).

All game assets (maps, tilesets, palettes, blueprints, sprites, 3D models, audio) are loaded **directly at runtime from your own `.nds` ROM** — no copyrighted ROM data or extracted assets are stored in this repository.

---

## Current Status & Roadmap

- [x] **Milestone 1 — Core Loaders & Interactive Native Debugger**
  - Direct `.nds` ROM / NitroFS reader (`src/core/nds_rom.*`)
  - `PMOC` compression decoder (chunked Nintendo LZ11 + raw uncompressed chunks) (`src/core/pmoc.*`)
  - Nitro `NCLR` (`RLCN`/`TTLP`) palette & `NCGR` (`RGCN`/`RAHC`) character graphics decoders (`src/gfx/nitro_gfx.*`)
  - `Maps/*.map` (`MAPTERR` … `RRET` … `!MARK`/`!MINE`) and `.tbp` 3×2 metatile loader (`src/map/map_loader.*`)
  - Native Windows SDL2 + OpenGL + Dear ImGui **Debugger** & Tile Inspector verified across **all 122 maps**
- [x] **Milestone 2 — ARM9 Reverse Engineering (Ghidra + RTTI)**
  - [x] Automated ARM9 C++ RTTI scanner (`tools/scan_rtti.py`): recovered **512 classes**, **511 vtables**, and **3,828 virtual method slots**
  - [x] Ghidra project & ARM9 import (`tools/setup_ghidra.ps1`, `tools/ghidra_scripts/InitNdsArm9.java`): `ARM:LE:32:v5t` @ `0x02000000`, DS memory regions (`ITCM`, `DTCM`, `HW_IO`, `VRAM`, `OAM`, `MAIN_RAM_BSS_HEAP`), entry `_start @ 0x02000800`
  - [x] Auto-labeled **511 C++ classes**, **511 vtables**, and **2,458 unique virtual methods** (1,240 newly discovered) inside Ghidra (`tools/apply_ghidra_rtti.ps1`, `tools/ghidra_scripts/ApplyRttiVtables.java`)
  - [x] Reusable headless decompiler (`tools/decompile_refs.ps1`, `tools/ghidra_scripts/DecompileRefs.java`) & decoded map section dispatch (`TERR`/`EVNT`/`TRIG`/`MINE`/`MARK`) + `BP/Entities.ebp` record layout (Unit `0x7C` B, Structure `0x74` B, Collectible `0x70` B)
- [x] **Milestone 3 — Blueprints, Sprites, 3D Models & Audio**
  - [x] Decoded `LOC/*.lng` (`3,064` localized strings), `BP/Entities.ebp` (`551` blueprints: `90` units, `92` buildings, `27` projectiles, `342` collectibles with HP, cost, build time, range, speed, projectile ID, and sprite/model paths), and `BP/Factions.fbp` (`130` factions, 64 B each) (`tools/dump_blueprints.py`)
  - [x] Native C++ loaders (`src/data/game_data.*`, `src/map/map_loader.*`) for `LOC`, `Entities.ebp`, `Factions.fbp`, ARM9 Nitro BLZ tile tables (`NdsRom::read_arm9_decompressed`), and `.map` `EVNT`/`!TRIG`/RLE trees — renders **125,346 auto-tiled trees/crystals**, **828 connected team-colored LEGO walls**, **4,216 pre-placed units/buildings** (including neutral map props), **4,607 collectibles**, and **154 trigger zones** across all 122 maps, plus an interactive **Blueprints & Factions DB** window
  - [x] 2D LEGO sprite & animation renderer (`src/gfx/sprite_bank.*`): decodes all 4bpp linear `Sprites/*.NCBR` sheets with `Sprites/KingFaction.NCLR` 6-color team palettes, rendering Y-sorted animated minifigs, all 10 building types, and animated collectibles (`CastleItems`/`PiratesItems`/`MarsItems.NCBR`: Red/Blue/Gold Bricks, Minikit canisters, Treasure Chests, and quest items) directly on maps + a floating **Sprite Sheet Viewer**
  - [x] Native SDAT audio engine (`src/audio/sdat_audio.*`): decodes & plays all **98 `STRM` music tracks** (planar PCM8/PCM16/IMA-ADPCM) and **237 `SWAV` sound effects** across 8 wave banks via SDL2 audio mixer + an **Audio Jukebox** window
  - [x] Native 3D `NSBMD` (`BMD0`/`MDL0`/`TEX0`/`SBC`) & `NSBCA` (`BCA0`/`JNT0`) skeletal animation engine + OpenGL FBO renderer (`src/gfx/nsbmd.*`, `src/gfx/nsbca.*`, `src/gfx/model_renderer.*`): decodes all **39 3D unit models** (`6,151` triangles, `39` textures) and **39 skeletal animations** (`Idle`/`Move`/`Attack` clips from ARM9 `0x02142864`) with authentic `KingFaction.NCLR` 6-color team palette recoloring, an interactive **3D Model Viewer & Animation Player**, and live animated isometric 3D units on the maps
- [ ] **Milestone 4 — Playable Native RTS Simulation (`Battles::Sim`)**
  - Pathfinding (`AstarPlotter`), unit commands, combat, economy, spells, and mission scripts

---

## How It Works

1. **Direct ROM Loading**: At startup, `lego_battles_pc.exe` locates your `.nds` file, parses the Nintendo DS FNT/FAT tables in memory, and reads NitroFS files on demand without needing pre-extracted files on disk.
2. **`PMOC` Decompression**: Nearly 2,200 assets (`.ncgr`, `.ncbr`, `.map`, `.tbp`, `.ebp`, `.fbp`, `.abp`) are wrapped in Hellbent Games' `PMOC` container: a header followed by 4 KB chunks compressed with standard Nintendo LZ11 (`0x11`), or stored raw when a chunk's signed 32-bit size is negative.
3. **Map & Metatile Rendering**:
   - Each `.map` (`MAPTERR`) defines a `48×48`, `64×64`, or `96×96` grid with 3 byte layers (terrain type, neighbor/passability flags, continent ID), an RLE-encoded **tree/crystal layer** (`(skip, count)` pairs), a `u16` metatile grid, and `EVNT`/`!TRIG`/`!MARK`/`!MINE` object sections (including pre-placed **LEGO Walls**).
   - Every map cell renders a **3×2 grid of 8×8 NDS BG tiles (`24×16` pixels)** with H/V flip flags.
   - Metatile IDs `< 440` look up into the theme's base table (`BP/KingTiles.tbp`, `BP/PirateTiles.tbp`, or `BP/MarsTiles.tbp`); IDs `>= 440` look up into the map's per-level detail table (`BP/DetailTiles_<map>.tbp`).
   - Trees (Pine Trees, Palm Trees, Mars Crystals) are auto-tiled using the exact 3×3 neighborhood hash & lookup tables decompressed at runtime from ARM9 (`FUN_020a3fc0` / `FUN_020a41e4`); pre-placed LEGO Walls (`FUN_0205dfe0` / `FUN_02034b44`) and Bridges (`FUN_0200d8a8`, metatiles `0xD0`/`0xD1`/`0xD5`/`0xDA` + `slot * 15`) are composited directly onto the tilemap in team colors.

---

## Project Structure

```text
lego-battles/
├── CMakeLists.txt           # C++20 build (auto-fetches SDL2 + Dear ImGui)
├── src/
│   ├── audio/
│   │   └── sdat_audio.hpp/.cpp # SDAT (STRM music & SWAR/SWAV IMA-ADPCM SFX) decoder & SDL2 mixer
│   ├── core/
│   │   ├── nds_rom.hpp/.cpp # NDS header & NitroFS reader
│   │   └── pmoc.hpp/.cpp    # PMOC & Nintendo LZ11 decompressor
│   ├── data/
│   │   └── game_data.hpp/.cpp # LOC/*.lng, BP/Entities.ebp, and BP/Factions.fbp loaders
│   ├── gfx/
│   │   ├── model_renderer.hpp/.cpp # OpenGL FBO 3D orbit viewer & animated isometric map icon baker
│   │   ├── nitro_gfx.hpp/.cpp      # NCLR palette & NCGR tile decoders
│   │   ├── nsbca.hpp/.cpp          # Nintendo DS BCA0/JNT0 3D skeletal animation & ARM9 clip decoder
│   │   ├── nsbmd.hpp/.cpp          # Nintendo DS BMD0 (MDL0/TEX0/SBC/GX DL) 3D model parser & rigger
│   │   └── sprite_bank.hpp/.cpp    # 4bpp NCBR sprite sheet loader, team palettes & animations
│   ├── map/
│   │   └── map_loader.hpp/.cpp # MAPTERR, .tbp metatiles, EVNT/!TRIG/!MARK/!MINE loader & renderer
│   └── main.cpp             # SDL2 + OpenGL + Dear ImGui application
└── tools/
    ├── build.ps1            # Windows MSVC + CMake + Ninja build helper
    ├── unpack_nds.ps1       # Extracts NitroFS, ARM9/ARM7, and overlays for RE
    ├── scan_rtti.py         # Scans decompressed ARM9 for C++ RTTI & vtables
    ├── dump_blueprints.py   # Decodes LOC/*.lng, BP/Entities.ebp, and BP/Factions.fbp
    ├── setup_ghidra.ps1     # Imports arm9_decomp.bin into Ghidra and runs auto-analysis
    ├── apply_ghidra_rtti.ps1 # Applies RTTI classes, vtables, and virtual methods to Ghidra
    ├── decompile_refs.ps1   # Headlessly decompiles functions by string, symbol, or address
    └── ghidra_scripts/
        ├── InitNdsArm9.java       # Configures NDS memory regions & _start @ 0x02000800
        ├── ApplyRttiVtables.java  # Labels 511 C++ classes, vtables, and 2,458 virtual methods
        └── DecompileRefs.java     # Dumps Ghidra C pseudocode for queried references/addresses
```

---

## Prerequisites (Windows)

- **Visual Studio 2022 Build Tools** (`Desktop development with C++` / `VCTools` workload)
- **CMake** (3.25+)
- **Ninja**
- **Git** (used by CMake `FetchContent` to download SDL2 and Dear ImGui automatically)
- *(For reverse engineering)* **Python 3.12+**, **OpenJDK 25+** (for Ghidra 12.2+), and **Ghidra**

Quick install with `winget`:
```powershell
winget install -e --id Git.Git
winget install -e --id Kitware.CMake
winget install -e --id Ninja-build.Ninja
winget install -e --id Microsoft.VisualStudio.2022.BuildTools --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
```

---

## Building & Running

Place your legally dumped **LEGO Battles** ROM in the repository root (it is ignored by `.gitignore`).

### First-Time Configure & Build
```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1
```

### Fast Incremental Rebuild (after editing `.cpp`/`.hpp` files)
```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -BuildOnly
```

### Debug Build
```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -BuildType Debug
```

### Run the App
```powershell
.\build\lego_battles_pc.exe
```
You can also pass a custom ROM path, or run the headless 122-map verification test:
```powershell
.\build\lego_battles_pc.exe "path\to\rom.nds"
.\build\lego_battles_pc.exe --verify-all
```

### Debugger Controls & Full Manual
See **[DEBUGGER_MANUAL.md](DEBUGGER_MANUAL.md)** for the complete guide to every overlay, inspector readout, keyboard shortcut, and floating tool window (Tileset Atlas, Blueprints DB, Sprite Sheet Viewer, Audio Jukebox, and 3D Model Viewer & Animation Player).

Quick reference:
- **Pan**: Drag with any mouse button, or use **WASD / Arrow keys**.
- **Zoom**: **Mouse wheel** (zooms toward cursor) or the sidebar Zoom slider / `Fit Map` / `1:1 Pixels`.
- **Fullscreen**: **`F11`** or **`Alt+Enter`** (`Esc` exits fullscreen, or closes the app when windowed).
- **3D Model Viewer**: Left-drag to orbit, wheel to zoom, **hold `Ctrl`** to move the window.
- **Inspect Tile**: Hover over any map cell to inspect its coordinates, metatile ID, terrain/flags/continent layers, trees, walls, bridges, units, buildings, and collectibles.

---

## Reverse-Engineering Helper Scripts

```powershell
# Unpack ROM binaries, overlays, and NitroFS into extracted/ (git-ignored)
powershell -ExecutionPolicy Bypass -File tools\unpack_nds.ps1

# Scan decompressed ARM9 for C++ RTTI typeinfo, inheritance, and vtables
python tools\scan_rtti.py

# Create the Ghidra project (ghidra_proj/lego_battles) and import arm9_decomp.bin
powershell -ExecutionPolicy Bypass -File tools\setup_ghidra.ps1

# Apply all 511 recovered C++ classes, vtables, and 2,458 virtual methods inside Ghidra
powershell -ExecutionPolicy Bypass -File tools\apply_ghidra_rtti.ps1

# Decompile any ARM9 function(s) by string reference, class/function name, or hex address
powershell -ExecutionPolicy Bypass -File tools\decompile_refs.ps1 -OutFile extracted\decomp\out.c -Queries "str:entities.ebp","fn:AstarPlotter","addr:0x020a3944"

# Dump all decoded localized strings, 551 entity blueprints, and 130 factions
python tools\dump_blueprints.py
```

---

## Disclaimer

This is an independent, clean-room reverse-engineering and preservation project. It is not affiliated with or endorsed by The LEGO Group, Warner Bros. Interactive Entertainment, Hellbent Games, or Nintendo. You must supply your own legally obtained copy of the game ROM.
