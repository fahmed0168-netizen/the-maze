# THE MAZE - Windows build v3.11.0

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

### How the maze is generated

Three passes, all on the same 81x81 grid:

1. A randomised Prim growth on the odd cells. This is what makes the maze branch: it grows many
   short passages instead of a few long snakes.
2. A light braid (12% of the walls that sit between two parallel corridors) so the maze keeps some
   loops - you can double back around a hunter instead of being trapped in a tree.
3. Branch stubs: 45% of the walls that dead-end into a corridor are opened, so corridors sprout
   side passages instead of running straight.

Spawn is (1,1), the exit is the cell farthest from it by path distance, keys are spread over floor
cells more than 6 steps in, and the hunters start past 20 steps.

Measured over 40 seeds, same metrics before and after the change (`--maze-stats`):

| Metric (per maze) | v3.9.0 | v3.10.0 |
| --- | --- | --- |
| Dead ends (branch passages) | 149.8 | 455.4 |
| Junction cells (3+ open sides) | 1008.0 | 755.6 |
| Cycles (loops) | 483.9 | 214.9 |
| Longest straight corridor | 14.3 cells | 8.6 cells |
| Mean straight corridor run | 2.22 cells | 1.46 cells |

Dead ends are three times as common and the straights are about 40% shorter, so the maze turns far
more often. Junctions and loops are lower because the old braid was knocking out walls at random
until corridors merged into wide open rooms; those rooms counted as junctions but they were not
branches you could take. Run `THE-MAZE.exe --maze-stats` to print these numbers yourself.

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
| `assets/models/key.obj` | Key - low poly, https://opengameart.org/content/key-low-poly | codeinfernogames | CC0 1.0 |
| `assets/models/door.obj` | vault door, https://opengameart.org/content/vault-door (door only, decimated to 1599 faces) | tbbk | CC0 1.0 |
| `assets/models/can.obj` | Cans_1, https://opengameart.org/content/cans1 (one can of the set) | loafbrr_1 | CC0 1.0 |
| `assets/models/battery.obj` | AA Battery, https://grab3d.com/models/electronics/aa-battery/ | Grab3D | CC0 1.0 |
| `assets/models/grate.obj` | Dungeon floor grate, https://grab3d.com/dl/dungeon-floor-grate/dungeon-floor-grate.glb | Grab3D | CC0 1.0 |
| `assets/models/keypad.obj` | Sci-fi terminal, https://grab3d.com/models/sci-fi/sci-fi-terminal/ | Grab3D | CC0 1.0 |
| `assets/models/note.obj` | Newspaper, https://grab3d.com/models/props/newspaper/ | Grab3D | CC0 1.0 |
| `assets/models/hunter.skel` | CreepCreature from the Ultimate Monsters pack, https://quaternius.com/packs/ultimatemonsters.html (file fetched from the CC0 mirror https://raw.githubusercontent.com/511action/descent-3d-assets/HEAD/models/CreepCreature.glb), converted offline to a skinned binary (mesh, 55-joint rig, Idle1/Walk1/Walk2 at 20 fps) | Quaternius (quaternius.com) | CC0 1.0 |
| `assets/models/hunter.png` | the same pack's base colour texture for that creature, resized 1024 to 256 | Quaternius (quaternius.com) | CC0 1.0 |
| `assets/models/bat.skel` | Bat, https://poly.pizza/m/hNO9XvjlKa - the same model from Quaternius' LowPoly Animated Monsters pack, https://quaternius.itch.io/lowpoly-animated-monsters, converted offline to a skinned binary (23 joints, Bat_Flying) | Quaternius (quaternius.com) | CC0 1.0 |
| `assets/models/slime.skel` | Slime, https://poly.pizza/m/LyjSUKHKnh - same pack, converted offline (12 joints, Slime_Idle and Slime_Walk) | Quaternius (quaternius.com) | CC0 1.0 |

The pack's own licence text ships alongside them as `assets/models/LICENSE-Quaternius.txt`.
The KayKit pack's licence text ships as `assets/models/LICENSE-KayKit.txt`, and the hunter's own provenance note as `assets/models/LICENCE-hunter.txt`.

All three monsters are real skinned meshes, skinned on the CPU and drawn through the same shader as
everything else, at 24 fps:

- Hunter: 9142 vertices, 15852 triangles, 55-joint rig, clips Idle1 / Walk1 / Walk2 at 20 fps,
  textured with the pack's 256x256 base colour map. (Before v3.19.5 this was the KayKit skeleton
  at 6117 vertices and 5934 triangles.)
- Bat: 2330 vertices, 1046 triangles, 23-joint rig, clip Bat_Flying. Flat colour, no texture.
- Slime: 2912 vertices, 1440 triangles, 12-joint rig, clips Slime_Idle and Slime_Walk. Flat colour,
  no texture.

The bat and the slime carry their material colours as vertex colours (body, eyes, belly, nose), so
they are flat-shaded colours rather than painted surfaces. Their source pack has no textures.

The prop models (key, door, can, battery, grate, keypad, note) are all CC0 and all static meshes;
their motion is procedural too: keys spin and bob, the door swings on a hinge, the vent grate lifts
and tilts, the battery turns on the spot. The door's frame around the vault leaf is plain geometry
built in code, not an asset. Meshes were recentred and stood on y=0 before shipping; nothing is
downloaded at run time.

### Sound

Every cue is a recorded clip. Nothing in the game is synthesised any more; a cue only falls
back to the old code synthesiser if its file is missing, so the game still runs with no
`assets/` folder at all.

Footsteps are the six stone steps of the Fantozzi pack, picked at random per step so a walk
never repeats itself. Walk plays them as recorded, run plays them at 1.12x and louder, and
crouch plays them at 0.90x, low-passed and about 5x quieter.

| File | Source | Author | Licence |
| --- | --- | --- | --- |
| `assets/audio/steps/step_L1..L3.wav`, `step_R1..R3.wav` | Fantozzi's Footsteps (Grass/Sand & Stone), https://opengameart.org/content/fantozzis-footsteps-grasssand-stone | Fantozzi, uploaded by qubodup | CC0 1.0 |
| `assets/audio/sfx-monster.wav` (the hunter growl) | 80 CC0 creature SFX, https://opengameart.org/content/80-cc0-creature-sfx | rubberduck | CC0 1.0 |
| `assets/audio/sfx-breath.wav` | 80 CC0 creature SFX, same pack | rubberduck | CC0 1.0 |
| `assets/audio/sfx-heartbeat.wav` | Heartbeat sounds, https://opengameart.org/content/heartbeat-sounds | bart | CC0 1.0 |
| `assets/audio/sfx-door.wav` | 100 CC0 SFX, https://opengameart.org/content/100-cc0-sfx | rubberduck | CC0 1.0 |
| `assets/audio/sfx-creak.wav` | 100 CC0 SFX, same pack | rubberduck | CC0 1.0 |
| `assets/audio/sfx-drip.wav` | 100 CC0 SFX, same pack | rubberduck | CC0 1.0 |
| `assets/audio/sfx-ambience.wav` (the low room tone, loops) | 30 CC0 SFX loops, https://opengameart.org/content/30-cc0-sfx-loops | rubberduck | CC0 1.0 |
| `assets/audio/sfx-footstep.wav` | Jay The Doggo - Sound Effects, https://opengameart.org/content/jay-the-doggo-sound-effects | Spring Spring | CC0 1.0 |
| `assets/audio/sfx-collect_wpn.wav` | same pack | Spring Spring | CC0 1.0 |
| `assets/audio/sfx-enemyhit.wav` | same pack | Spring Spring | CC0 1.0 |
| `assets/audio/sfx-1up.wav` | same pack | Spring Spring | CC0 1.0 |
| `assets/audio/sfx-death_jingle.wav` | same pack | Spring Spring | CC0 1.0 |

All clips were converted to mono 22050 Hz 16-bit PCM and trimmed, to keep the download small.
`--dump-steps <file>` renders three walk, three run and three crouch steps to a wav, and
`--dump-cues <file>` renders one hit of every other cue and prints where each one came from.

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

## The GUI

The interface is a port of the browser build's GUI, element by element, from its HTML and CSS.

Screens: the loading splash with the sliding amber bar, the main menu, mode select, the difficulty
screen, settings, controls, pause, game over and victory.

HUD: the vignette, the red danger vignette that thickens as a hunter closes in, the crosshair with
its amber hot state, the keys card with one pip per key, the objective card with its amber edge,
the time card, the exit-code card, the flashlight card with a percentage and a bar that turns amber
then red, the blinking warning mark when the lamp is nearly out, the noise card with six bars, the
prompt bar, the toast, the peek cue, and the breathing overlay with its two meters.

Overlays: the paper map, the keypad with its dot display and CLEAR/ENTER keys, and the note on its
paper.

Styling: the cold-concrete and amber palette, the drifting screen glows, the scanline overlay, the
title with its amber glow and diamond rule, the primary/ghost buttons with the shine that sweeps
across on hover, the panels and tabs, the sliders with amber thumbs, the toggles, the key cells with
the rebind pulse, the mode cards with the SOON ribbon, the difficulty cards and the stat chips.

Not carried over: the touch controls and the rotate-your-phone screen (there is no touch input on
Windows), the browser's background blur and its gradient-clipped title text (both approximated with
the flat 2D layer), and the puzzle overlay, which belongs to the mode that is still under
construction.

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
