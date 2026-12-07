# THE MAZE - Windows build v3.4.0

Native C++ rebuild of the browser game. Single executable, no installer, no internet.

## Run it

1. Extract the whole folder somewhere (keep `THE-MAZE.exe` next to `assets/`).
2. Double-click `THE-MAZE.exe`.

Requirements: Windows 10 or newer, 64-bit, a GPU with OpenGL 3.3 (a GeForce GT 210 is enough).
If the graphics driver is older than OpenGL 3.3 the game exits with an error instead of starting.

## Controls

| Key | Action |
| --- | --- |
| W A S D | Move |
| Mouse | Look |
| Shift | Sprint (uses stamina) |
| Q / E | Lean left / right |
| F | Flashlight on/off (battery drains, recharges when off) |
| Space | Hide in a floor vent / leave the vent |
| M | Mute audio |
| Tab | Fold the map open or shut - you keep walking and the hunters keep moving |
| Left click | Use what the crosshair is on (note, keypad, vent) |
| F11 / Alt+Enter | Fullscreen |
| Esc | Pause |
| Enter | Confirm / resume |

## The game

Find every key, then reach the exit door. Hunters patrol the maze; they see and hear you,
and hiding in a vent breaks their line of sight. Six difficulties:

| Difficulty | Keys | Hunters | Hunter model |
| --- | --- | --- | --- |
| Practice | 8 | 0 | - |
| Easy | 8 | 1 | slime |
| Normal | 12 | 1 | skeleton |
| Hard | 18 | 1 | skeleton |
| Nightmare | 18 | 2 | bat |
| Hell | 24 | 2 | bat |

The maze is 81x81 cells, regenerated for every run. Walls are drawn in 8x8 chunks with frustum
culling plus a grid line-of-sight test, so the GPU only sees what the corridor can actually show.

## Assets and licences

Every third-party file in this build is CC0. Nothing is downloaded at run time and nothing is
hot-linked; the files ship in `assets/` and are loaded from disk next to the exe.

### Textures

| File | Source | Author | Licence |
| --- | --- | --- | --- |
| `assets/textures/wall.jpg` | Concrete034, https://ambientcg.com/view?id=Concrete034 | ambientCG | CC0 1.0 |
| `assets/textures/floor.jpg` | Tiles074, https://ambientcg.com/view?id=Tiles074 | ambientCG | CC0 1.0 |
| `assets/textures/metal.jpg` | Metal032, https://ambientcg.com/view?id=Metal032 | ambientCG | CC0 1.0 |

### Models

| File | Source | Author | Licence |
| --- | --- | --- | --- |
| `assets/models/skeleton.obj` | Animated Monster Pack | Quaternius (quaternius.com) | CC0 1.0 |
| `assets/models/bat.obj` | Animated Monster Pack | Quaternius (quaternius.com) | CC0 1.0 |
| `assets/models/slime.obj` | Animated Monster Pack | Quaternius (quaternius.com) | CC0 1.0 |

The pack's own licence text ships alongside them as `assets/models/LICENSE-Quaternius.txt`.
Only the static OBJ meshes are used: the hunters bob and turn as they walk (procedural motion),
they are not skinned to the pack's animation clips.

### Sound

| File | Source | Author | Licence |
| --- | --- | --- | --- |
| `assets/audio/sfx-footstep.wav` | Jay The Doggo - Sound Effects, https://opengameart.org/content/jay-the-doggo-sound-effects | Spring Spring | CC0 1.0 |
| `assets/audio/sfx-collect_wpn.wav` | same pack | Spring Spring | CC0 1.0 |
| `assets/audio/sfx-enemyhit.wav` | same pack (played slowed as the hunter growl) | Spring Spring | CC0 1.0 |
| `assets/audio/sfx-1up.wav` | same pack | Spring Spring | CC0 1.0 |
| `assets/audio/sfx-death_jingle.wav` | same pack | Spring Spring | CC0 1.0 |

Heartbeat, door rumble and the low ambience bed are synthesised in `src/audio.cpp`. Every cue
falls back to a synthesised version if its file is missing, and the game still runs with no
`assets/` folder at all.

### Font

| File | Source | Licence |
| --- | --- | --- |
| `assets/font.ttf` | Liberation Sans Regular 2.00.1, https://github.com/liberationfonts/liberation-fonts | Liberation Fonts project (Red Hat), SIL Open Font License 1.1 |

The full licence text ships as `assets/LICENSE-font.txt`. The UI rasterises this font with
stb_truetype; the old built-in bitmap font is only used if the file is missing.

### Code libraries

| Library | Licence |
| --- | --- |
| GLFW | zlib/libpng |
| glad (OpenGL loader) | MIT / public domain generated code |
| stb_image, stb_image_write, stb_easy_font, stb_truetype | MIT / public domain |
| miniaudio | public domain (or MIT-0) |

## Build

Source lives in the repo under `cpp/`. Windows cross-build from Linux with zig:

    zig cc -target x86_64-windows-gnu -O2 -c third_party/src/gl.c -Ithird_party -o gl_win.o
    zig c++ -target x86_64-windows-gnu -O2 -std=c++17 src/main.cpp src/game.cpp src/audio.cpp \
        src/stb_image_impl.cpp src/platform_glfw.cpp gl_win.o -Ithird_party -Ithird_party/glfw \
        -Lthird_party/glfw -lglfw3 -lopengl32 -lgdi32 -luser32 -lshell32 -lole32 -luuid -lwinmm \
        -Wl,--subsystem,windows -o THE-MAZE.exe

## What was verified, and what was not

Verified here: the build runs and renders on software OpenGL (Mesa llvmpipe, headless EGL);
screenshots of the menu, difficulty screen, a run, the torch pool on the floor, the night sky,
key beacons, the vent prompt, the pause screen and each hunter model were inspected; the exe was
checked to import only system DLLs (no mingw runtime DLLs to ship); and every asset file was
confirmed loaded at run time, with the sound files reporting their decoded frame counts.

Not verified here: actual execution on Windows hardware, real GPU drivers, and sound output
through a real sound card. There was no Windows machine or sound card in the build environment.

The browser version at https://fahmed0168-netizen.github.io/the-maze/ is untouched and still runs.
