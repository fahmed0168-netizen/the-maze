# THE MAZE — v3.0.3

A single-file 3D horror maze that runs in the browser. Double-click `index.html` (or open the
GitHub Pages link) and play. No install, no server, no plugins.

## What's new in v3.0

- **A much bigger maze.** The map is 81 x 81 cells (6,561 cells, about ten times the old floor
  area). It is generated fresh for every run, with loops and rooms carved into it.
- **New objective: find the keys.** Keys are scattered across the whole maze, spread out so no
  two are close together. Collect every key the difficulty asks for, then reach the exit door.
  The door no longer needs a code.
- **New main menu.** PLAY opens two modes: **FIND KEYS** (the game) and **UNDER CONSTRUCTION**
  (a placeholder for the next mode).
- **Six difficulties.** PRACTICE (no monster, 8 keys), EASY (1 monster, 8 keys), NORMAL
  (1 faster monster, 12 keys), HARD (1 very fast monster, 18 keys), NIGHTMARE (2 monsters,
  18 keys), HELL (2 monsters faster than your sprint, 24 keys).
- **A preview of the actual maze** before you enter it: a generated top-down plan with your
  start, the hunter start(s), every key and the exit.
- **Vents instead of closets.** The wooden closets are gone; hiding spots are metal wall vents
  you slide into. The drawers are gone too.
- **A hidden torch.** The torch is no longer drawn in front of the camera. What you see is a
  soft round pool of light that lags slightly behind your look and drifts as you walk.
- **Smarter hunters.** They patrol the keys and the exit, sweep outward from where they lost
  you, cut corners when they can see you, wind up speed the longer a chase lasts, and re-plan
  when a path stops moving them.
- **Full GUI remake** across the menus, difficulty screen, HUD and end screens.
- **Fixed:** going back to the main menu now really stops the run. No audio, no world, no
  hunters ticking on underneath the menu.


## What's new in v3.0.3 (frustum and occlusion culling, measured)

- **Walls are now culled per block, not per maze.** The whole maze used to be one instanced
  mesh, and three.js culls per object, so nothing was ever skipped: every wall instance was
  submitted every frame. Walls are now split into 8x8-cell chunks (121 of them on an 81x81
  map), each with its own bounds, so the camera frustum rejects the ones behind it.
- **Occlusion culling from the maze grid.** Whenever the camera changes cell, a line-of-sight
  walk over the grid (stopping at the first wall) marks the cells that can actually be seen,
  out to the fog distance. Only wall chunks holding a visible cell are submitted, and keys,
  batteries, vents, puzzle props, the exit door and the hunters are shown only when their cell
  (or a neighbour) is in that set. A hunter behind a wall is not drawn, and it comes back the
  moment it steps into view. The torch, the key beacons and the sky are untouched.
- **Measured at one camera position on an 81x81 map, NORMAL difficulty:**
  culling on: 11 draw calls, 2,020 triangles, 4 of 121 wall chunks submitted.
  culling off: 154 draw calls, 37,220 triangles, all 121 chunks.
  The two frames render identically (screenshots compared), so nothing pops or disappears.
- Key beacons stay drawn through walls on purpose: that is what makes a key findable in the
  dark. They are only 24 points in one draw call.

## What's new in v3.0.2 (file:// start-up crash)

- **Start-up crash fixed.** If an older version of the game had ever been played from a
  `file://` file on the same machine, the menu read a saved best time under a difficulty name
  that no longer exists (`best_medium` from v2) and threw `Cannot read properties of undefined
  (reading 'label')`. That killed the boot and left the error panel up. The best-times line now
  walks only the difficulties that exist and ignores anything stale or malformed in saved data.
- **Saved data can no longer stop the game.** Storage denied entirely (some `file://` setups),
  empty, or full of leftovers from an older build: the game boots either way.
- **The menu is set before optional work runs.** The boot flag is set as soon as WebGL and the
  menu are ready, so a failure in settings, best times or the difficulty preview can never
  trigger the "could not start" panel again.
- **Better error panel.** It now shows the boot step and whether saved data is available, and
  has RELOAD THE GAME and COPY DIAGNOSTICS buttons.

Verified from the published zip, extracted into a plain folder and opened over `file://` in
Chrome: clean first run, a reload with v2 leftovers in storage, storage denied, and an 8x
CPU-throttled load. The menu appears and a run starts in every case.

## What's new in v3.0.1 (fixes and his list)

- **Black screen fixed.** The game is one self-contained HTML file: no external scripts, no
  fetch, no modules, so it runs when you double-click it from a folder with no server and no
  internet. Verified by extracting the release zip and opening the file over `file://` in a real
  browser. If it ever cannot start, it now says why on screen instead of showing black.
- **Boot splash + error panel.** A "LOADING" screen appears immediately, and any start-up
  failure prints the reason, the WebGL status and the browser on screen.
- **The torch lights the floor.** The floor was one huge plane with per-vertex lighting, so a
  spotlight only ever lit its four corners and the ground stayed black. Floor, ceiling and walls
  are lit per pixel now, and the beam is a soft round pool that sways as you walk.
- **Pause fixed.** Esc pauses, Esc unpauses, Resume returns to the same run with keys, position
  and timer intact. Leaving the pause screen no longer leaves the main menu drawn over the game.
- **Night sky.** The maze is open to the sky now: a gradient dome, ~1000 stars and a moon with a
  halo, plus a cheap directional moonlight fill. No ceiling mesh, so it is also slightly cheaper.
- **Controls.** Left click interacts (prompts say so), F is the torch, Shift sprint, Ctrl crouch,
  Q/E lean, G throw a can, Esc pause. All rebindable in SETTINGS.
- **Peek is a real lean.** The camera moves out up to ~0.9 m and rolls, it will not push through
  a wall, and a cue shows which way you are leaning.
- **Key beacons.** Every key has a floating marker above it, drawn through walls, in one draw
  call for all keys, and it disappears when you take the key.
- **HUD cleaned up.** The control hints that duplicated SETTINGS are gone; the HUD keeps keys,
  objective, torch battery, noise and a timer.
- **Layout.** Every screen checked at 1366x768, 1280x720, 1024x768 and 900x620: no overflow,
  nothing off-screen, the difficulty buttons stay on screen on short windows.

## Not in this build

Items 13 and 14 of the update list (models and sounds downloaded from the internet) are not in
v3.0.0. Everything you see and hear is generated in code: geometry is built at runtime, textures
are drawn to canvases, audio is synthesised with WebAudio. A pass with freely licensed (CC0)
models and sounds is the next version.

## Controls

- WASD move, mouse look (click to lock), Shift sprint, Ctrl crouch
- F interact / take a key / enter a vent
- L torch on and off (it drains the battery)
- G throw a can (it makes a noise somewhere else)
- Space jump, Q / E peek, Esc pause
- Rebindable in SETTINGS, along with graphics and audio options.

## Assets and licences

- three.js r127, MIT licence, embedded in `index.html`.
- All textures, geometry and audio in the game are generated procedurally by the game's own
  code. There is no third-party art or audio in this build.
- `lite.html` is the older mobile (WebGL1) build and is unchanged by this update.

## Android build

There is a native Android build of the desktop game (not the browser one). It is a separate,
pre-release download:

**https://github.com/fahmed0168-netizen/the-maze/releases/tag/v3.19.31-mobile-10**

To install:

1. Open that link on the phone.
2. Download `mazebound-debug.apk`.
3. Android will warn that the file is from an unknown source. Allow install from this source.
4. Tap the downloaded file, install, then open **MAZEBOUND** from the app list.

Requires Android 5.0 or newer on an armeabi-v7a device. The first start pauses for a few seconds
while the game unpacks its assets. If the game cannot start, it shows a red error screen with a
code instead of closing silently; the file `mazebound-log.txt` next to the app's data holds the
details.

The browser build above is unchanged and still needs no install.
