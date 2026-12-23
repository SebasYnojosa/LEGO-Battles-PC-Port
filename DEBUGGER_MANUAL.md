# LEGO Battles PC Port — Debugger Manual

The **LEGO Battles Debugger** (`lego_battles_pc.exe`) is a native C++20 inspection and development tool that reads every map, tileset, blueprint, 2D sprite sheet, 3D model, skeletal animation, music track, and sound effect **directly from your Nintendo DS `.nds` ROM** at runtime.

In Milestone 4 and beyond, this same application will stay as the toggleable **Dev / Debugger mode** alongside the playable RTS game.

---

## 1. Launching the Debugger

From the repository root:

```powershell
# Launch with the default ROM in the repository folder
.\build\lego_battles_pc.exe

# Launch with a specific .nds ROM file path
.\build\lego_battles_pc.exe "C:\path\to\LEGO Battles.nds"

# Run the headless end-to-end verification suite (no window opens)
.\build\lego_battles_pc.exe --verify-all
```

### What `--verify-all` checks
Running with `--verify-all` tests every engine subsystem against the ROM and exits with code `0` if everything passes:
- **ARM9 Nitro BLZ decompression** (`1,379,128` B @ `0x02000000`)
- **All 122 maps** (terrain layers, metatiles, `125,346` auto-tiled trees with `0` unmapped misses, `828` connected walls, `19` bridges, `4,216` units/buildings, `4,607` collectibles, `154` trigger zones)
- **Blueprints & localization** (`3,064` strings, `551` entities, `130` factions)
- **2D sprites** (`346/346` `Sprites/*.NCBR` sheets + `KingFaction.NCLR`)
- **Audio** (`98/98` `STRM` music tracks + `237` `SWAV` SFX waveforms)
- **3D assets** (`39/39` `.nsbmd` models + `39/39` `.nsbca` skeletal animations)

---

## 2. Main Viewport & Navigation Controls

The right side of the window renders the currently selected map at crisp, pixel-accurate Nintendo DS resolution (`24×16` pixels per grid cell).

| Input | Action |
|---|---|
| **Left / Middle / Right Drag** (on map) | Pan the camera |
| **W / A / S / D** or **Arrow Keys** | Smooth keyboard camera pan |
| **Mouse Wheel** | Zoom in/out (`0.25x` to `8.0x`) centered on the cursor |
| **Hover mouse over any cell** | Highlight the cell in yellow and display all its data in the **Tile & Object Inspector** |
| **`F11`** or **`Alt + Enter`** | Toggle borderless fullscreen |
| **`Esc`** | Exit fullscreen (if fullscreen), or close the Debugger (if windowed) |

---

## 3. Left Sidebar Reference

### 3.1 ROM, Performance & Sync Header
- **ROM**: Shows the Nintendo DS cartridge title and 4-character game code (`LEGO BATTLES (C5SE)`).
- **FPS / CPU / Swap**: Live frame rate, CPU render time (`ms`), and OpenGL buffer-swap wait time (`ms`).
- **GPU**: Active OpenGL graphics adapter (automatically requests the dedicated GPU on dual-GPU laptops).
- **Sync Mode**:
  - **Driver VSync** *(default)* — Smooth, stutter-free presentation through the GPU driver's vertical sync (recommended for Windows 11).
  - **DWM Sync** — Disables driver VSync and synchronizes via Windows Desktop Window Manager (`DwmFlush`).
  - **Uncapped** — Disables VSync completely for raw CPU/GPU benchmarking.

### 3.2 Map Info & Camera Buttons
- **Map / Size / Tileset**: Map stem (e.g. `ck1_1`), cell dimensions (`48×48`, `64×64`, or `96×96`), pixel dimensions, and active theme (`KingTileset`, `PirateTileset`, or `MarsTileset`).
- **Counts**: Total `EVNT` units/buildings, collectibles, `!TRIG` trigger zones, auto-tiled trees/crystals, pre-placed walls, and `!MINE` resource spots.
- **Zoom Slider**: Fine zoom adjustment (`0.25x`–`6.0x`).
- **Fit Map**: Centers and scales the entire map to fit the viewport.
- **1:1 Pixels**: Resets zoom to native `1.0x` DS pixel scale.

---

## 4. Map Layers & Overlays

| Checkbox | What It Shows / Does |
|---|---|
| **Trees / Crystals** | Toggles the RLE-decoded, 3×3 auto-tiled harvestable forest layer (`King` Pine Trees, `Pirate` Palm Trees, `Mars` Green Crystals). Turn off to inspect the underlying grass tiles revealed when Builders chop trees. |
| **Walls & Bridges** | Toggles pre-placed team-colored LEGO **Walls** (`EVNT` 3-byte wall list, 4-neighbor auto-connected alternating Grey/Team studs) and **Bridges** (`role_cat == 17`, `3×2`/`6×2`/`9×2` or `2×3`/`2×6`/`2×9` LEGO bridge metatiles). |
| **Units & Buildings (EVNT)** | Master toggle for all pre-placed armies, heroes, buildings, and neutral map props (ruins, shipwrecks, stone piles, alien pods). |
| ↳ **2D LEGO Sprites** | Renders real decoded 2D sprites (`Sprites/*.NCBR`) and 1:1 DS-scale isometric 3D models (`Models/*.nsbmd` with black hardware-style edge outlines). Uncheck to show color-coded team circles/squares instead. |
| ↳ **Animate** | Plays authentic idle/walk animations on both 2D units, 3D units (using ARM9 `0x02142864` idle clip ranges), and spinning/bouncing collectibles. |
| ↳ **Unit Labels** | Draws each unit or building's localized English name next to it when zoomed in (`>= 0.75x`). |
| **Collectibles (EVNT)** | Renders all pre-placed mission collectibles (`CastleItems` / `PiratesItems` / `MarsItems.NCBR`): spinning **Blue Studs** (slot 7), **Red Bricks** (slot 5), bouncing **Minikit Treasure Chests** (slot 6), **Gold Bricks** (slot 8), and campaign quest items (slots 0–3). |
| **Triggers (`!TRIG`)** | Draws cyan rectangles for scripted campaign trigger zones (`TRIG <id>`), used by mission scripts to trigger cutscenes, ambushes, or objectives when units enter. |
| **Markers (`!MARK`)** | Draws yellow dots (`M<group>`) marking scripted waypoint coordinates, patrol points, or spawn markers used by campaign AI and bridge endpoints. |
| **Mines (`!MINE`)** | Draws cyan squares (`MINE<slot>`) marking valid **Brick Mine** placement locations on the map. |
| **Tile Grid (`24x16`)** | Overlays the exact `24×16`-pixel simulation cell grid (visible when zoom `>= 0.5x`). |
| **Terrain Overlay (`L0`)** | Tints every cell by its **Layer 0** terrain type: **Green** (`0` = Grass / walkable), **Grey/Brown** (`2` = Rocky dirt / walkable), **Blue** (`3` = Water / ships only), **Orange** (`5` = High plateau / cliff, impassable). |
| **Continents (`L2`)** | Tints every cell by its **Layer 2** continent / island region ID, which the DS pathfinder and AI use to tell whether two tiles are reachable on foot or require a transport ship / bridge. |

---

## 5. Tile & Object Inspector

Hovering over any map cell updates the **Tile & Object Inspector** in real time:
- **Cell & Metatile**: `(x, y)` grid coordinates, ground metatile ID, and whether it comes from the theme's **Base** table (`< 440`, `BP/*Tiles.tbp`) or the per-map **Detail** table (`>= 440`, `BP/DetailTiles_<map>.tbp`).
- **Layers**:
  - `L0 Terrain`: Ground terrain class (`0`, `2`, `3`, `5`).
  - `L1 Flags`: 8-bit hex neighbor/cliff transition bitmask (`0x00`–`0xFF`) used by the tree auto-tiler and terrain checks.
  - `L2 Cont`: Continent / landmass ID.
- **Tree / Crystal**: Shown if the cell contains a harvestable tree/crystal, along with its computed auto-tile metatile ID.
- **LEGO Wall**: Shown if a pre-placed wall occupies the cell (`Slot` = team color, `Grp` = EVNT group).
- **Unit / Building / Bridge**: Shows display name, team slot (`0` Blue, `1` Red, `2` Neutral/Green, `3` Green), EVNT group, internal blueprint name, `HP`, `Cost`, `Attack Range`, and ROM asset path. Hovering any tile of a multi-cell Bridge inspects it.
- **Collectible Item**: Shows the EVNT collectible slot (`#0`–`#8`), item type name, and EVNT group.

---

## 6. Map Selector List

At the bottom of the left sidebar is a searchable list of all **122 maps** in `Maps/*.map`. Type any substring into the filter box to narrow the list:
- `ck` — Castle: King campaign (`ck1_1`–`ck3_4`)
- `cw` — Castle: Wizard campaign (`cw1_1`–`cw3_4`)
- `pp` — Pirates: Pirate campaign (`pp1_1`–`pp3_6`)
- `pi` — Pirates: Imperial campaign (`pi1_1`–`pi3_6`)
- `mh` — Mars: Space / Human campaign (`mh1_1`–`mh3_6`)
- `ma` — Mars: Alien campaign (`ma1_1`–`ma3_6`)
- `mp` — Free Play & Multiplayer maps (`mp01`–`mp30`)
- `test1` — Unused developer test map

---

## 7. Floating Asset & Debug Tools

Five checkboxes in the sidebar open independent, resizable floating windows:

### 7.1 Tileset Atlas (`8x8 NCGR`)
Displays the raw decoded `128×512`-pixel `8×8` tile atlas (`1,024` tiles at `2x` scale) for the currently loaded map's theme (`KingTileset.NCGR`, `PirateTileset.NCGR`, or `MarsTileset.NCGR`), including terrain, trees, stumps, Fog of War clouds, bridges, and intact/damaged LEGO wall bricks.

### 7.2 Blueprints & Factions Database
Live searchable browser for `BP/Entities.ebp` and `BP/Factions.fbp`:
- **Search bar**: Filters both tabs simultaneously by internal name, localized display name, or asset path (e.g., `Dragon`, `Pirate`, `KCM01`, `CastleNeutral`).
- **Entities (551) tab**: Lists every unit (2D & 3D), building, projectile, and collectible with ID, internal name, English name, kind, HP, brick cost, attack range, and sprite/model path.
- **Factions (130) tab**: Expandable tree of all 130 campaign, skirmish, and neutral factions showing every blueprint ID in each faction's roster.

### 7.3 Sprite Sheet Viewer (`Sprites/*.NCBR`)
Browse all **346** 2D LEGO sprite sheets in the ROM:
- **Team Palette dropdown**: Live-recolor any 4bpp sheet using the 6 official team palettes from `Sprites/KingFaction.NCLR` (**Red**, **Blue**, **Green**, **Gold**, **Purple**, **White**).
- **Filter box**: Search by filename (e.g. `k_hrm` for King Hero, `bld_mtd` for buildings & mounted units, `CastleItems` for collectibles, `Projectiles` for arrows/cannonballs/lasers).

### 7.4 Audio Jukebox (`Sound/sound_data.sdat`)
Full native SDAT audio player:
- **Music Tracks (98) tab**: Click any track to stream it immediately, view real-time playback progress (`MM:SS`), toggle **Loop**, adjust **Vol** (`0%`–`100%`), stop playback, or filter by name (`KING`, `PIRATE`, `MARS`, `BATTLE`, `VICTORY`, etc.).
- **SFX Banks (237) tab**: Select any of the 8 `SWAR` wave banks and click any `SFX #` button to audition sound effects (multiple SFX mix simultaneously on top of music) with an independent **SFX Vol** slider.

### 7.5 3D Model Viewer & Animation Player (`Models/*.nsbmd`)
Interactive OpenGL 3D viewport for all **39** `.nsbmd` models and their paired `.nsbca` skeletal animations (real `Models/*.nsbmd` gameplay units are listed first; leftover root dev copies are sorted at the bottom):
- **Orbit Camera**: **Left-drag** inside the 3D viewport to orbit around the model; **Mouse Wheel** to zoom in/out; click **Reset Cam** to restore the default angle.
- **Moving the Window**: To prevent accidentally dragging the window while rotating a model, window dragging is locked unless you **hold `Ctrl`** while dragging the title bar.
- **Team Dropdown**: Recolor the 3D model's team-accent palette slots across all 6 official faction colors (**Red**, **Blue**, **Green**, **Gold**, **Purple**, **White**).
- **Display Toggles**: **Auto-Rotate**, **Lighting** (directional + ambient shading), and **Wireframe** (triangle mesh inspection).
- **Animation Player** *(shown whenever a matching `.nsbca` exists)*:
  - **Anim dropdown**: Switch between the model's exact ARM9 animation clips (**Idle**, **Move**, **Attack**, etc.) with their frame ranges.
  - **Play / Pause**, **`<` / `>`** single-frame stepping, **Frame Scrubber slider**, and **Playback Speed** (`0.5x`, `1x`, `1.5x`, `2x`, based on the DS `30 FPS / frame_divisor` timing).
