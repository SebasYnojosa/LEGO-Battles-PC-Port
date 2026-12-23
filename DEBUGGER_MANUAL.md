# LEGO Battles Port para PC — Manual del Debugger

El **LEGO Battles Debugger** (`lego-battles-pc-windows.exe`) es una herramienta nativa en C++20 de inspección y desarrollo que lee todos los mapas, tilesets, blueprints, hojas de sprites 2D, modelos 3D, animaciones esqueléticas, pistas musicales y efectos de sonido **directamente desde tu ROM `.nds` de Nintendo DS** en tiempo de ejecución.

A partir del Hito 4, esta misma aplicación se mantendrá como el modo **Desarrollador / Debugger** activable junto al juego RTS jugable.

---

## 1. Cómo Iniciar el Debugger

Desde la raíz del repositorio (o haciendo doble clic en `build\lego-battles-pc-windows.exe` desde el Explorador de Windows):

```powershell
# Iniciar detectando la ROM automáticamente (o abrir el selector de archivos de Windows si no encuentra ninguna)
.\build\lego-battles-pc-windows.exe

# Iniciar con una ruta específica a una ROM .nds
.\build\lego-battles-pc-windows.exe "C:\ruta\a\LEGO Battles.nds"

# Ejecutar la verificación completa sin interfaz gráfica (no abre ventana)
.\build\lego-battles-pc-windows.exe --verify-all
```

### Detección Automática de ROM y Selector de Archivos
Al iniciar sin indicar una ruta por línea de comandos, el Debugger busca tu ROM en este orden:
1. La ruta guardada en `rom_path.txt` (ubicado junto a `lego-battles-pc-windows.exe`, ignorado por git).
2. Cualquier archivo `.nds` en la carpeta actual, carpetas padre o en la carpeta del ejecutable.
3. Si no encuentra ninguno, abre automáticamente un **Selector de Archivos de Windows** (`Select LEGO Battles Nintendo DS ROM (.nds)`). Al elegir una ROM válida de LEGO Battles, su ruta se guarda en `rom_path.txt` para que en futuros inicios se abra directamente sin volver a preguntar.

### Qué verifica `--verify-all`
Al ejecutar con `--verify-all`, se prueban todos los subsistemas del motor contra la ROM y el programa finaliza con código `0` si todo está correcto:
- **Descompresión ARM9 Nitro BLZ** (`1,379,128` B @ `0x02000000`)
- **Los 122 mapas** (capas de terreno, metatiles, `125,346` árboles con `0` fallos de tabla, `828` muros conectados, `19` puentes, `4,216` unidades/edificios, `4,607` coleccionables y `154` zonas trigger)
- **Blueprints y localización** (`3,064` cadenas, `551` entidades, `130` facciones)
- **Sprites 2D** (`346/346` hojas `Sprites/*.NCBR` + `KingFaction.NCLR`)
- **Audio** (`98/98` pistas musicales `STRM` + `237` efectos de sonido `SWAV`)
- **Recursos 3D** (`39/39` modelos `.nsbmd` + `39/39` animaciones esqueléticas `.nsbca`)

---

## 2. Vista Principal y Controles de Navegación

El área principal a la derecha dibuja el mapa seleccionado con píxeles nítidos a resolución exacta de Nintendo DS (`24×16` píxeles por celda de la cuadrícula).

| Entrada | Acción |
|---|---|
| **Arrastrar con clic Izquierdo / Central / Derecho** (sobre el mapa) | Desplazar la cámara (Pan) |
| **W / A / S / D** o **Flechas del teclado** | Desplazamiento suave de la cámara |
| **Rueda del ratón** | Acercar o alejar (`0.25x` a `8.0x`) centrado en el cursor |
| **Pasar el ratón sobre cualquier celda** | Resalta la celda en amarillo y muestra todos sus datos en el **Inspector de Tiles y Objetos** |
| **`F11`** o **`Alt + Enter`** | Activar o desactivar pantalla completa sin bordes |
| **`Esc`** | Salir de pantalla completa (si está activa) o cerrar el Debugger (en modo ventana) |

---

## 3. Referencia de la Barra Lateral Izquierda

### 3.1 Encabezado de ROM, Rendimiento y Sincronización
- **ROM**: Muestra el título del cartucho de Nintendo DS y su código de 4 caracteres (`LEGO BATTLES (C5SE)`).
- **FPS / CPU / Swap**: Fotogramas por segundo en vivo, tiempo de CPU por fotograma (`ms`) y tiempo de espera del intercambio de buffers OpenGL (`ms`).
- **GPU**: Tarjeta gráfica OpenGL activa (en portátiles con GPU dual solicita automáticamente la GPU dedicada).
- **Sync** *(modo de sincronización)*:
  - **Driver VSync** *(predeterminado)* — Presentación fluida y sin tirones mediante el VSync del controlador gráfico (recomendado en Windows 11).
  - **DWM Sync** — Desactiva el VSync del controlador y sincroniza mediante el Desktop Window Manager de Windows (`DwmFlush`).
  - **Uncapped** — Desactiva el VSync por completo para pruebas de rendimiento bruto.

### 3.2 Información del Mapa y Botones de Cámara
- **Map**: Nombre interno del mapa (ej. `ck1_1`), tamaño en celdas (`48×48`, `64×64` o `96×96`) y tileset activo (`KingTileset`, `PirateTileset` o `MarsTileset`).
- **Contadores**: Total de unidades/edificios `EVNT`, coleccionables, zonas `!TRIG`, árboles/cristales, muros precolocados y puntos de mina `!MINE`.
- **Zoom**: Deslizador de ajuste fino (`0.25x`–`8.0x`).
- **Fit Map**: Centra y ajusta todo el mapa dentro de la ventana.
- **1:1 Pixels**: Restaura el zoom a escala nativa `1.0x` de Nintendo DS.

---

## 4. Capas y Superposiciones del Mapa (`Map Layers & Overlays`)

| Casilla (etiqueta en pantalla) | Función |
|---|---|
| **Trees / Crystals** | Activa o desactiva la capa de bosque recolectable decodificada en RLE con auto-tiling 3×3 (Pinos en Castle, Palmeras en Pirates, Cristales Verdes en Mars). Desactívala para ver el pasto base que queda al talarlos. |
| **Walls & Bridges** | Activa o desactiva los **Muros LEGO** precolocados (lista de muros `EVNT`, conectados en 4 direcciones con bloques alternados Gris/Equipo) y los **Puentes** (`role_cat == 17`, metatiles LEGO de `3×2`/`6×2`/`9×2` o `2×3`/`2×6`/`2×9`). |
| **Units & Bldgs** | Interruptor maestro para todos los ejércitos, héroes, edificios y estructuras neutrales precolocadas (ruinas, barcos encallados, montones de piedra, cápsulas alienígenas). |
| ↳ **Sprites** | Dibuja los sprites 2D reales (`Sprites/*.NCBR`) y los modelos 3D isométricos a escala 1:1 de DS (`Models/*.nsbmd` con borde negro estilo hardware). Desactívala para mostrar círculos/cuadrados de colores por equipo. |
| ↳ **Animate** | Reproduce las animaciones reales de reposo/movimiento en unidades 2D, unidades 3D (usando los clips Idle de ARM9 `0x02142864`) y los coleccionables giratorios/rebotantes. |
| ↳ **Labels** | Muestra el nombre de cada unidad o edificio junto a él cuando el zoom es `>= 0.75x`. |
| **Collectibles** | Dibuja todos los objetos coleccionables precolocados (`CastleItems` / `PiratesItems` / `MarsItems.NCBR`): **Studs Azules** giratorios (slot 7), **Ladrillos Rojos** (slot 5), **Cofres Minikit** rebotantes (slot 6), **Ladrillos Dorados** (slot 8) y objetos de misión (slots 0–3). |
| **Triggers (`!TRIG`)** | Dibuja rectángulos cian para las zonas de disparo de eventos de campaña (`TRIG <id>`), usadas por los scripts de misión para activar diálogos, emboscadas u objetivos al entrar unidades. |
| **Markers (`!MARK`)** | Dibuja puntos amarillos (`M<grupo>`) que marcan coordenadas de ruta, patrullas, puntos de aparición o extremos de puente usados por la IA y los scripts. |
| **Mines (`!MINE`)** | Dibuja cuadrados cian (`MINE<slot>`) que indican las ubicaciones válidas donde se puede construir una **Mina de Ladrillos**. |
| **Tile Grid (`24x16`)** | Superpone la cuadrícula exacta de celdas de simulación de `24×16` píxeles (visible con zoom `>= 0.5x`). |
| **Terrain (`L0`)** | Colorea cada celda según su tipo de terreno de la **Capa 0**: **Verde** (`0` = Pasto / transitable), **Arena/Beige** (`2` = Tierra rocosa o puente / transitable), **Azul** (`3` = Agua / solo barcos), **Rojo/Naranja** (`5` = Acantilado o meseta alta / intransitable). |
| **Continents (`L2`)** | Colorea cada celda según su ID de continente/isla de la **Capa 2**, usado por el pathfinding y la IA de DS para saber si dos puntos se conectan a pie o requieren barco de transporte / puente. |

---

## 5. Inspector de Tiles y Objetos (`Tile & Object Inspector`)

Al pasar el cursor sobre cualquier celda del mapa, esta sección se actualiza en tiempo real:
- **Cell / MT**: Coordenadas `(x, y)` de la celda, ID del metatile base y si proviene de la tabla **Base** del tema (`< 440`, `BP/*Tiles.tbp`) o de la tabla **Detail** propia del mapa (`>= 440`, `BP/DetailTiles_<mapa>.tbp`).
- **Capas (`L0`, `L1`, `L2`)**:
  - `L0`: Tipo de terreno (`0 Grass`, `2 Dirt`, `3 Water`, `5 Cliff`).
  - `L1`: Máscara hexadecimal de 8 bits de vecinos/bordes de acantilado (`0x00`–`0xFF`) usada por el auto-tiler de árboles.
  - `L2`: ID de continente o isla.
- **Tree / Crystal**: Aparece si la celda tiene un árbol o cristal recolectable, mostrando su ID de metatile auto-calculado.
- **LEGO Wall**: Aparece si hay un muro LEGO precolocado en la celda (`Slot` = color de equipo, `Grp` = grupo EVNT).
- **Unidad / Edificio / Puente**: Muestra el nombre, slot de equipo (`0` Azul, `1` Rojo, `2` Neutral/Verde, `3` Verde), grupo EVNT, nombre interno del blueprint, `HP`, `Cost` (costo en ladrillos), `Rng` (alcance de ataque) y ruta del recurso en la ROM. Pasar el ratón sobre cualquier celda de un Puente multi-celda lo inspecciona.
- **Item (Coleccionable)**: Muestra el número de slot del coleccionable (`#0`–`#8`), su tipo y grupo EVNT.

---

## 6. Selector de Mapas

En la parte inferior de la barra lateral aparece la lista filtrable de los **122 mapas** en `Maps/*.map`. Escribe cualquier texto para filtrar por campaña o prefijo:
- `ck` — Castle: Campaña del Rey (`ck1_1`–`ck3_4`)
- `cw` — Castle: Campaña del Mago (`cw1_1`–`cw3_4`)
- `pp` — Pirates: Campaña Pirata (`pp1_1`–`pp3_6`)
- `pi` — Pirates: Campaña Imperial (`pi1_1`–`pi3_6`)
- `mh` — Mars: Campaña Espacial / Humana (`mh1_1`–`mh3_6`)
- `ma` — Mars: Campaña Alienígena (`ma1_1`–`ma3_6`)
- `mp` — Mapas de Juego Libre y Multijugador (`mp01`–`mp30`)
- `test1` — Mapa de pruebas de los desarrolladores (sin usar en el juego final)

---

## 7. Herramientas Flotantes de Depuración (`Debug Tools`)

Las cinco casillas de **Debug Tools** abren ventanas flotantes independientes y redimensionables:

### 7.1 Atlas de Tileset (`Tileset Atlas`)
Muestra el atlas completo de `128×512` píxeles (`1,024` tiles de `8×8` a escala `2x`) del tema del mapa actual (`KingTileset.NCGR`, `PirateTileset.NCGR` o `MarsTileset.NCGR`), incluyendo terreno, árboles, tocones, nubes de Niebla de Guerra, puentes y ladrillos de muros intactos y dañados.

### 7.2 Base de Datos de Blueprints y Facciones (`Blueprints DB`)
Explorador con búsqueda en vivo para `BP/Entities.ebp` y `BP/Factions.fbp`:
- **Barra de búsqueda**: Filtra ambas pestañas al instante por nombre interno, nombre mostrado o ruta de recurso (ej. `Dragon`, `Pirate`, `KCM01`, `CastleNeutral`).
- **Pestaña `Entities (551)`**: Lista cada unidad (2D y 3D), edificio, proyectil y coleccionable con ID, nombre interno, nombre en pantalla, tipo, HP, costo, alcance y ruta de sprite/modelo.
- **Pestaña `Factions (130)`**: Árbol desplegable de las 130 facciones de campaña, escaramuza y neutrales mostrando todas las unidades y edificios de cada roster.

### 7.3 Visor de Hojas de Sprites (`Sprite Viewer`)
Permite inspeccionar las **346** hojas de sprites 2D (`Sprites/*.NCBR`) de la ROM:
- **Team Palette**: Recolorea cualquier hoja 4bpp en tiempo real usando las 6 paletas oficiales de `Sprites/KingFaction.NCLR` (**Red**, **Blue**, **Green**, **Gold**, **Purple**, **White**).
- **Filtro**: Busca por nombre de archivo (ej. `k_hrm` para el Rey, `bld_mtd` para edificios y unidades montadas, `CastleItems` para coleccionables, `Projectiles` para flechas/balas de cañón/láseres).

### 7.4 Rockola de Audio (`Audio Jukebox`)
Reproductor nativo completo de `Sound/sound_data.sdat`:
- **Pestaña `Music Tracks (98)`**: Haz clic en cualquier pista para reproducirla al instante, ver la barra de progreso (`MM:SS`), activar/desactivar **Loop**, ajustar el volumen **Vol** (`0%`–`100%`), detener la música o filtrar por nombre (`KING`, `PIRATE`, `MARS`, `BATTLE`, `VICTORY`, etc.).
- **Pestaña `SFX Banks (237)`**: Elige cualquiera de los 8 bancos `SWAR`, filtra por nombre (`KING`, `SPELL`, `CLICK`, `MINIKIT`, etc.) y haz clic en cualquier efecto de la lista (etiquetados con sus nombres oficiales `SE_*` extraídos de `SEQARC`/`SBNK`) para escucharlo sobre la música, con control independiente **SFX Vol**.

### 7.5 Visor de Modelos 3D y Reproductor de Animaciones (`3D Model Viewer`)
Visor OpenGL 3D interactivo para los **39** modelos `.nsbmd` y sus animaciones esqueléticas `.nsbca` (los modelos reales de `Models/*.nsbmd` aparecen primero; las copias sobrantes de desarrollo en la raíz aparecen al final):
- **Cámara orbital**: **Clic izquierdo y arrastrar** dentro del área 3D para rotar el modelo; **Rueda del ratón** para acercar/alejar; botón **Reset Cam** para restablecer la vista.
- **Mover la ventana**: Para evitar mover la ventana accidentalmente al rotar el modelo, el arrastre de ventana está bloqueado salvo que **mantengas presionado `Ctrl`** mientras arrastras la barra de título.
- **Selector `Team`**: Cambia los colores de acento del modelo 3D entre las 6 facciones oficiales (**Red**, **Blue**, **Green**, **Gold**, **Purple**, **White**).
- **Opciones visuales**: **Auto-Rotate** (giro automático), **Lighting** (iluminación direccional + ambiental) y **Wireframe** (malla de triángulos).
- **Reproductor de Animaciones** *(visible cuando el modelo tiene `.nsbca`)*:
  - **Selector `Anim`**: Cambia entre los clips exactos de ARM9 del modelo (**Idle**, **Move**, **Attack**, etc.) junto con su rango de fotogramas.
  - **Play / Pause**, botones **`<` / `>`** para avanzar o retroceder un solo fotograma, deslizador de fotograma (`Fr`) y selector de **Velocidad** (`0.5x`, `1x`, `1.5x`, `2x`, basado en la cadencia original de DS `30 FPS / frame_divisor`).
