# LEGO Battles — Port Nativo para PC (`v0.0.1.3`)

Un port nativo para PC en C++20 guiado por descompilación de **LEGO Battles** (Nintendo DS, USA `C5SE`).

Todos los recursos del juego (mapas, tilesets, paletas, blueprints, sprites, modelos 3D y audio) se cargan **directamente en tiempo de ejecución desde tu propia ROM `.nds`** — en este repositorio no se almacena ningún dato con derechos de autor ni recursos extraídos de la ROM.

---

## Estado Actual y Hoja de Ruta

- [x] **Hito 1 — Cargadores Base y Debugger Nativo Interactivo**
  - Lector directo de ROM `.nds` / NitroFS (`src/core/nds_rom.*`)
  - Decodificador de compresión `PMOC` (Nintendo LZ11 por bloques + bloques sin comprimir) (`src/core/pmoc.*`)
  - Decodificadores de paletas Nitro `NCLR` (`RLCN`/`TTLP`) y gráficos de tiles `NCGR` (`RGCN`/`RAHC`) (`src/gfx/nitro_gfx.*`)
  - Cargador de mapas `Maps/*.map` (`MAPTERR` … `RRET` … `!MARK`/`!MINE`) y metatiles 3×2 `.tbp` (`src/map/map_loader.*`)
  - **Debugger** e Inspector de Tiles nativo para Windows en SDL2 + OpenGL + Dear ImGui verificado en **los 122 mapas**
- [x] **Hito 2 — Ingeniería Inversa de ARM9 (Ghidra + RTTI)**
  - [x] Escáner automatizado de RTTI de C++ en ARM9 (`tools/scan_rtti.py`): recuperadas **512 clases**, **511 vtables** y **3,828 slots de métodos virtuales**
  - [x] Proyecto de Ghidra e importación de ARM9 (`tools/setup_ghidra.ps1`, `tools/ghidra_scripts/InitNdsArm9.java`): `ARM:LE:32:v5t` @ `0x02000000`, regiones de memoria de DS (`ITCM`, `DTCM`, `HW_IO`, `VRAM`, `OAM`, `MAIN_RAM_BSS_HEAP`), punto de entrada `_start @ 0x02000800`
  - [x] Etiquetado automático de **511 clases de C++**, **511 vtables** y **2,458 métodos virtuales únicos** (1,240 recién descubiertos) dentro de Ghidra (`tools/apply_ghidra_rtti.ps1`, `tools/ghidra_scripts/ApplyRttiVtables.java`)
  - [x] Descompilador headless reutilizable (`tools/decompile_refs.ps1`, `tools/ghidra_scripts/DecompileRefs.java`) y decodificación del despachador de secciones de mapa (`TERR`/`EVNT`/`TRIG`/`MINE`/`MARK`) + estructura de registros de `BP/Entities.ebp` (Unidad `0x7C` B, Estructura `0x74` B, Coleccionable `0x70` B)
- [x] **Hito 3 — Blueprints, Sprites, Modelos 3D y Audio**
  - [x] Decodificación de `LOC/*.lng` (`3,064` cadenas localizadas), `BP/Entities.ebp` (`551` blueprints: `90` unidades, `92` edificios, `27` proyectiles y `342` coleccionables con HP, costo, tiempo de construcción, alcance, velocidad, ID de proyectil y rutas de sprite/modelo) y `BP/Factions.fbp` (`130` facciones de 64 B cada una) (`tools/dump_blueprints.py`)
  - [x] Cargadores nativos en C++ (`src/data/game_data.*`, `src/map/map_loader.*`) para `LOC`, `Entities.ebp`, `Factions.fbp`, tablas de tiles ARM9 comprimidas con Nitro BLZ (`NdsRom::read_arm9_decompressed`) y secciones `.map` `EVNT`/`!TRIG`/árboles RLE — renderiza **125,346 árboles/cristales con auto-tiling**, **828 muros LEGO conectados por color de equipo**, **19 puentes precolocados**, **4,216 unidades/edificios** (incluidos elementos neutrales del mapa), **4,607 coleccionables** y **154 zonas trigger** en los 122 mapas, además de una ventana interactiva de **Base de Datos de Blueprints y Facciones**
  - [x] Renderizador de sprites 2D y animaciones LEGO (`src/gfx/sprite_bank.*`): decodifica todas las hojas lineales de 4bpp `Sprites/*.NCBR` con las 6 paletas de equipo de `Sprites/KingFaction.NCLR`, renderizando minifiguras animadas ordenadas en Y, los 10 tipos de edificios y coleccionables animados (`CastleItems`/`PiratesItems`/`MarsItems.NCBR`: ladrillos rojos/azules/dorados, Minikits, cofres del tesoro y objetos de misión) directamente en los mapas + un **Visor de Hojas de Sprites** flotante
  - [x] Motor de audio SDAT nativo (`src/audio/sdat_audio.*`): decodifica y reproduce las **98 pistas de música `STRM`** (PCM8/PCM16/IMA-ADPCM planar) y **237 efectos de sonido `SWAV`** distribuidos en 8 bancos de ondas mediante mezclador SDL2 + una ventana de **Rockola de Audio (Audio Jukebox)**
  - [x] Motor nativo 3D `NSBMD` (`BMD0`/`MDL0`/`TEX0`/`SBC`) y animaciones esqueléticas `NSBCA` (`BCA0`/`JNT0`) + renderizador OpenGL FBO (`src/gfx/nsbmd.*`, `src/gfx/nsbca.*`, `src/gfx/model_renderer.*`): decodifica los **39 modelos 3D** (`6,151` triángulos, `39` texturas) y **39 animaciones esqueléticas** (clips `Idle`/`Move`/`Attack` desde ARM9 `0x02142864`) con recoloreado auténtico de los 6 equipos desde `KingFaction.NCLR`, un **Visor de Modelos 3D y Reproductor de Animaciones** interactivo, y unidades 3D isométricas animadas a escala 1:1 de DS en los mapas
- [ ] **Hito 4 — Simulación RTS Nativa Jugable (`Battles::Sim`)** *(En progreso — `v0.0.1.3`)*
  - [x] **Paso 4.1 — Modo Play en Ventana Independiente, Selección, Movimiento Exacto de DS y Colisiones** (`src/sim/rts_sim.*`): cambio limpio entre ventanas del sistema operativo **Play Mode (`Tab`)** y **Debugger** (sin herramientas ni overlays de depuración ni cambio de mapa en Play Mode), generación de entidades vivas desde `EVNT`, selección por clic y caja de arrastre con voces/SFX reales de SDAT (`SE_*_ONSELECT`), órdenes de movimiento con clic derecho, pathfinding A\* de 8 direcciones (`Land`/`Water`/`Air`, cruzando puentes LEGO y esquivando árboles/muros/acantilados), sistema exacto de colisión y reserva de celdas de DS (`OccupationGrid` + `WaitForObstacle` + `SidestepAvoidance` + `AlignToTileSeeker`), selector de modo de movimiento (`Exact DS` vs `Grid-Snapped`) y velocidad (`1.0x 30Hz` / `1.33x 40Hz DS` / `2.0x`), animaciones 2D exactas a `15 FPS` (6 fotogramas desde `Animations.abp`), animaciones 3D de 8 direcciones y barras de vida estilo DS
  - [ ] **Paso 4.2 — Combate, Proyectiles y Muerte** (`Projectiles.NCBR`, ataques cuerpo a cuerpo/distancia y destrucción)
  - [ ] **Paso 4.3 — Recursos, Tala de Árboles, Construcción y Entrenamiento** (recolección de ladrillos, edificios, producción y Niebla de Guerra)
  - [ ] **Paso 4.4 — IA Enemiga y Scripts de Misión** (`!TRIG`, `!MARK` y objetivos de campaña)

---

## Cómo Funciona

1. **Carga Directa desde la ROM**: Al iniciar, `lego-battles-pc-windows.exe` localiza tu archivo `.nds` (o abre un selector de archivos de Windows), analiza las tablas FNT/FAT de Nintendo DS en memoria y lee los archivos de NitroFS bajo demanda sin necesidad de tener archivos extraídos en disco.
2. **Descompresión `PMOC`**: Casi 2,200 recursos (`.ncgr`, `.ncbr`, `.map`, `.tbp`, `.ebp`, `.fbp`, `.abp`) están envueltos en el contenedor `PMOC` de Hellbent Games: una cabecera seguida de bloques de 4 KB comprimidos con Nintendo LZ11 estándar (`0x11`), o almacenados sin comprimir cuando el tamaño con signo de 32 bits del bloque es negativo.
3. **Renderizado de Mapas y Metatiles**:
   - Cada archivo `.map` (`MAPTERR`) define una cuadrícula de `48×48`, `64×64` o `96×96` celdas con 3 capas de bytes (tipo de terreno, máscara de vecinos/pasabilidad, ID de continente), una **capa de árboles/cristales** codificada en RLE (pares `(saltar, cantidad)`), una cuadrícula de metatiles `u16` y secciones de objetos `EVNT`/`!TRIG`/`!MARK`/`!MINE` (incluidos **Muros LEGO** precolocados).
   - Cada celda del mapa dibuja una **cuadrícula de 3×2 tiles BG de NDS de 8×8 (`24×16` píxeles)** con banderas de volteo H/V.
   - Los IDs de metatile `< 440` consultan la tabla base del tema (`BP/KingTiles.tbp`, `BP/PirateTiles.tbp` o `BP/MarsTiles.tbp`); los IDs `>= 440` consultan la tabla de detalles propia del mapa (`BP/DetailTiles_<mapa>.tbp`).
   - Los árboles (Pinos, Palmeras, Cristales de Marte) se auto-conectan usando el hash de vecindad 3×3 y las tablas descomprimidas en tiempo de ejecución desde ARM9 (`FUN_020a3fc0` / `FUN_020a41e4`); los Muros LEGO (`FUN_0205dfe0` / `FUN_02034b44`) y los Puentes (`FUN_0200d8a8`, metatiles `0xD0`/`0xD1`/`0xD5`/`0xDA` + `slot * 15`) se componen directamente sobre el mapa con sus colores de equipo.

---

## Estructura del Proyecto

```text
lego-battles/
├── CMakeLists.txt           # Compilación C++20 (descarga SDL2 y Dear ImGui automáticamente)
├── DEBUGGER_MANUAL.md       # Manual completo de usuario del Debugger
├── src/
│   ├── audio/
│   │   └── sdat_audio.hpp/.cpp # Decodificador SDAT (música STRM y SFX SWAR/SWAV IMA-ADPCM) y mezclador SDL2
│   ├── core/
│   │   ├── nds_rom.hpp/.cpp # Lector de cabecera NDS, NitroFS y descompresión ARM9 BLZ
│   │   └── pmoc.hpp/.cpp    # Descompresor PMOC y Nintendo LZ11
│   ├── data/
│   │   └── game_data.hpp/.cpp # Cargadores de LOC/*.lng, BP/Entities.ebp y BP/Factions.fbp
│   ├── gfx/
│   │   ├── model_renderer.hpp/.cpp # Visor orbital 3D OpenGL FBO y renderizador isométrico para mapas
│   │   ├── nitro_gfx.hpp/.cpp      # Decodificadores de paletas NCLR y tiles NCGR
│   │   ├── nsbca.hpp/.cpp          # Decodificador de animaciones esqueléticas BCA0/JNT0 y clips ARM9
│   │   ├── nsbmd.hpp/.cpp          # Analizador 3D Nintendo DS BMD0 (MDL0/TEX0/SBC/GX DL)
│   │   └── sprite_bank.hpp/.cpp    # Cargador de sprites NCBR 4bpp, paletas de equipo y animaciones
│   ├── map/
│   │   └── map_loader.hpp/.cpp # Cargador y renderizador de MAPTERR, .tbp, árboles, muros, puentes y EVNT
│   ├── sim/
│   │   └── rts_sim.hpp/.cpp # Simulación RTS (OccupationGrid, A*, WaitForObstacle, Sidestep, AlignToTile)
│   ├── version.rc.in        # Plantilla de metadatos de versión de Windows (.exe Properties -> Details)
│   └── main.cpp             # Aplicación principal SDL2 + OpenGL + Dear ImGui (ventanas Debugger y Play Mode)
└── tools/
    ├── build.ps1            # Script de compilación en Windows (MSVC + CMake + Ninja)
    ├── unpack_nds.ps1       # Extrae NitroFS, ARM9/ARM7 y overlays para ingeniería inversa
    ├── scan_rtti.py         # Escanea ARM9 descomprimido en busca de RTTI y vtables de C++
    ├── dump_blueprints.py   # Volcado de cadenas LOC, 551 entidades y 130 facciones
    ├── setup_ghidra.ps1     # Crea el proyecto en Ghidra e importa arm9_decomp.bin
    ├── apply_ghidra_rtti.ps1 # Aplica clases RTTI, vtables y métodos virtuales en Ghidra
    ├── decompile_refs.ps1   # Descompila funciones en modo headless por cadena, símbolo o dirección
    └── ghidra_scripts/
        ├── InitNdsArm9.java       # Configura regiones de memoria NDS y _start @ 0x02000800
        ├── ApplyRttiVtables.java  # Etiqueta 511 clases C++, vtables y 2,458 métodos virtuales
        └── DecompileRefs.java     # Genera pseudocódigo C desde Ghidra para las consultas indicadas
```

---

## Requisitos Previos (Windows)

- **Visual Studio 2022 Build Tools** (carga de trabajo `Desktop development with C++` / `VCTools`)
- **CMake** (3.25+)
- **Ninja**
- **Git** (usado por CMake `FetchContent` para descargar SDL2 y Dear ImGui automáticamente)
- *(Para ingeniería inversa)* **Python 3.12+**, **OpenJDK 25+** (para Ghidra 12.2+) y **Ghidra**

Instalación rápida con `winget`:
```powershell
winget install -e --id Git.Git
winget install -e --id Kitware.CMake
winget install -e --id Ninja-build.Ninja
winget install -e --id Microsoft.VisualStudio.2022.BuildTools --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
```

---

## Compilación y Ejecución

Coloca tu copia legal de la ROM de **LEGO Battles** en la raíz del repositorio (está ignorada en `.gitignore`), o simplemente ejecuta `build\lego-battles-pc-windows.exe` y elige tu archivo `.nds` desde el selector de archivos integrado de Windows (la ruta elegida se recuerda localmente en `rom_path.txt`).

### Primera Configuración y Compilación
```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1
```

### Recompilación Rápida Incremental (después de editar archivos `.cpp`/`.hpp`)
```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -BuildOnly
```

### Compilación en Modo Debug
```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -BuildType Debug
```

### Ejecutar la Aplicación
```powershell
.\build\lego-battles-pc-windows.exe
```
También puedes pasar una ruta personalizada a la ROM o ejecutar la prueba automática sin interfaz sobre todos los módulos y los 122 mapas:
```powershell
.\build\lego-battles-pc-windows.exe "ruta\a\tu\rom.nds"
.\build\lego-battles-pc-windows.exe --verify-all
```

### Controles del Debugger y Manual Completo
Consulta **[DEBUGGER_MANUAL.md](DEBUGGER_MANUAL.md)** para la guía detallada de cada capa, superposición, dato del inspector, atajo de teclado y ventana flotante (Atlas de Tileset, Base de Datos de Blueprints, Visor de Sprites, Rockola de Audio y Visor de Modelos 3D / Animaciones).

Referencia rápida:
- **Mover cámara (Pan)**: Arrastra con cualquier botón del ratón, o usa **WASD / Flechas**.
- **Zoom**: **Rueda del ratón** (hace zoom hacia el cursor) o usa el deslizador `Zoom` / `Fit Map` / `1:1 Pixels`.
- **Pantalla completa**: **`F11`** o **`Alt+Enter`** (`Esc` sale de pantalla completa, o cierra la aplicación en modo ventana).
- **Visor de Modelos 3D**: Clic izquierdo y arrastrar para orbitar, rueda para acercar/alejar, **mantén presionado `Ctrl`** para mover la ventana.
- **Inspeccionar celda**: Pasa el ratón sobre cualquier celda del mapa para ver sus coordenadas, ID de metatile, capas de terreno/banderas/continente, árboles, muros, puentes, unidades, edificios y coleccionables.

---

## Scripts Auxiliares de Ingeniería Inversa

```powershell
# Desempaquetar binarios de la ROM, overlays y NitroFS en extracted/ (ignorado por git)
powershell -ExecutionPolicy Bypass -File tools\unpack_nds.ps1

# Escanear ARM9 descomprimido para recuperar RTTI, herencia y vtables de C++
python tools\scan_rtti.py

# Crear el proyecto de Ghidra (ghidra_proj/lego_battles) e importar arm9_decomp.bin
powershell -ExecutionPolicy Bypass -File tools\setup_ghidra.ps1

# Aplicar las 511 clases C++, vtables y 2,458 métodos virtuales en Ghidra
powershell -ExecutionPolicy Bypass -File tools\apply_ghidra_rtti.ps1

# Descompilar funciones de ARM9 por referencia de cadena, nombre de clase/función o dirección hex
powershell -ExecutionPolicy Bypass -File tools\decompile_refs.ps1 -OutFile extracted\decomp\out.c -Queries "str:entities.ebp","fn:AstarPlotter","addr:0x020a3944"

# Volcar todas las cadenas localizadas, 551 blueprints de entidades y 130 facciones
python tools\dump_blueprints.py
```

---

## Aviso Legal

Este es un proyecto independiente de ingeniería inversa y preservación realizado desde cero. No está afiliado ni respaldado por The LEGO Group, Warner Bros. Interactive Entertainment, Hellbent Games ni Nintendo. Debes aportar tu propia copia obtenida legalmente de la ROM del juego.
