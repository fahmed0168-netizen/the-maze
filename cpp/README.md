# THE MAZE - C++ / Windows build

Sources for the native build. Release `v3.1.2-cpp` is the current one.

Build (zig as a cross-compiler for Windows, glfw3 import lib in `third_party/glfw`):

    zig c++ -target x86_64-windows-gnu -O2 -std=c++17 \
      src/main.cpp src/game.cpp src/audio.cpp src/stb_image_impl.cpp src/platform_glfw.cpp \
      build/gl_win.o -Ithird_party -Ithird_party/glfw -Lthird_party/glfw \
      -lglfw3 -lopengl32 -lgdi32 -luser32 -lshell32 -lole32 -luuid -lwinmm \
      -Wl,--subsystem,windows -o THE-MAZE.exe

Headless Linux build (used for screenshots) uses `src/platform_egl.cpp` with EGL surfaceless.

Files:
- `game.cpp` - renderer, HUD, menus, settings/controls screens, gameplay
- `settings.h` - settings struct, key bindings, save/load to `settings.cfg`
- `audio.cpp/.h` - audio buses (master / effects / monster)
- `objmodel.h` - tiny OBJ loader
