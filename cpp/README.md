# THE MAZE - native C++ build

Windows rebuild of the browser game. Ships as `THE-MAZE-v3.1.1-win64.zip` on the
[v3.1.1-cpp release](https://github.com/fahmed0168-netizen/the-maze/releases/tag/v3.1.1-cpp).

## Source layout

- `src/main.cpp` - entry point, argument parsing, headless screenshot mode
- `src/game.cpp` - maze generation, world build, culling, lighting, gameplay, HUD
- `src/math3d.h` - vectors, matrices, frustum
- `src/ui.h` - 2D quad + bitmap text batch
- `src/audio.h`, `src/audio.cpp` - synthesised audio (miniaudio)
- `src/stb_image_impl.cpp` - single TU for the stb_image implementation
- `src/platform.h` - platform interface
- `src/platform_glfw.cpp` - Windows / GLFW window, OpenGL context, screenshots
- `src/platform_egl.cpp` - headless Linux EGL (software GL) for automated screenshots

## Dependencies (vendored in the release build, fetch them here)

| Dependency | Version used | Where |
| --- | --- | --- |
| GLFW | 3.3.9, static | https://www.glfw.org/download.html |
| glad | OpenGL 3.3 core loader, generated | https://gen.glad.sh/ |
| stb_image, stb_image_write, stb_easy_font | current master | https://github.com/nothings/stb |
| miniaudio | current master | https://github.com/mackron/miniaudio |

Place them under `third_party/` as `glad/`, `glfw/`, `stb_image.h`, `stb_image_write.h`,
`stb_easy_font.h`, `miniaudio.h`.

## Build (Windows, cross-compiled from Linux with zig)

    zig cc -target x86_64-windows-gnu -O2 -c third_party/src/gl.c -Ithird_party -o gl_win.o
    zig c++ -target x86_64-windows-gnu -O2 -std=c++17 src/main.cpp src/game.cpp src/audio.cpp \
        src/stb_image_impl.cpp src/platform_glfw.cpp gl_win.o -Ithird_party -Ithird_party/glfw \
        -Lthird_party/glfw -lglfw3 -lopengl32 -lgdi32 -luser32 -lshell32 -lole32 -luuid -lwinmm \
        -Wl,--subsystem,windows -o THE-MAZE.exe

The exe loads `assets/textures/*.jpg` from the folder next to it and falls back to
generated textures if they are missing. Textures are CC0 (ambientCG Concrete034, Tiles074,
Metal032); the licence table is in the release zip README.

## Build (Linux, headless screenshots)

    g++ -std=c++17 -O2 -c src/platform_egl.cpp -Ithird_party -Ithird_party/glad_egl -o platform_egl.o
    g++ -std=c++17 -O2 src/main.cpp src/game.cpp src/audio.cpp src/stb_image_impl.cpp \
        platform_egl.o third_party/src/gl.c third_party/src/egl.c -Ithird_party -ldl -l:libEGL.so.1 \
        -lpthread -lm -o maze_linux
    EGL_PLATFORM=surfaceless ./maze_linux --run --diff 2 --frames 6 --shot run.png

Flags: `--run`, `--diff N`, `--shot PATH`, `--frames N`, `--near-key`, `--at-vent`,
`--look-down`, `--pause`, `--diff-screen`.
