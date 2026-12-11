# THE MAZE - C++ / Windows build

Sources for the native build. Release `v3.1.2-cpp` is the current one.

Build (zig as a cross-compiler for Windows). zig comes from `pip install ziglang`; the binary is at
`<site-packages>/ziglang/zig`. glfw3 import lib is in `third_party/glfw`, mbedTLS built for Windows is
in `build/mbed_win/libmbed_win.a`:

    ZIG=~/.../site-packages/ziglang/zig
    $ZIG c++ -target x86_64-windows-gnu -O2 -std=c++17 -c src/game.cpp -Ithird_party -Ithird_party/mbedtls/include -o build/game_win.o
    $ZIG c++ -target x86_64-windows-gnu -O2 -std=c++17 -c src/audio.cpp -Ithird_party -o build/audio_win.o
    $ZIG c++ -target x86_64-windows-gnu -O2 -std=c++17 -c src/main.cpp -Ithird_party -o build/main_win.o
    $ZIG c++ -target x86_64-windows-gnu -O2 -std=c++17 -c src/stb_image_impl.cpp -Ithird_party -o build/stb_image_impl_win.o
    $ZIG c++ -target x86_64-windows-gnu -O2 -std=c++17 -c src/platform_glfw.cpp -Ithird_party -Ithird_party/glfw -o build/platform_glfw_win.o
    $ZIG c++ -target x86_64-windows-gnu -O2 build/main_win.o build/game_win.o build/audio_win.o \
      build/stb_image_impl_win.o build/platform_glfw_win.o build/gl_win.o build/mbed_win/libmbed_win.a \
      third_party/glfw/libglfw3.a -lopengl32 -lgdi32 -luser32 -lshell32 -lole32 -luuid -lwinmm \
      -lbcrypt -lws2_32 -ladvapi32 -static -o build/MAZEBOUND.exe

`build/gl_win.o` is glad's `third_party/src/gl.c` built with `zig cc -target x86_64-windows-gnu`.

**Rebuild every object whenever `src/platform.h` changes.** `Input` is embedded inside the platform
object, so an object compiled against an older header writes past the end of it at runtime, and the
crash looks like a rendering bug. `-lbcrypt` is needed by mbedTLS's entropy poll on Windows.

The Android build is `build_android.sh` with the NDK, then the APK is assembled with aapt2 and signed
with the debug keystore. See `build_android.sh`.

Headless Linux build (used for screenshots) uses `src/platform_egl.cpp` with EGL surfaceless.

Files:
- `game.cpp` - renderer, HUD, menus, settings/controls screens, gameplay
- `settings.h` - settings struct, key bindings, save/load to `settings.cfg`
- `audio.cpp/.h` - audio buses (master / effects / monster)
- `objmodel.h` - tiny OBJ loader
