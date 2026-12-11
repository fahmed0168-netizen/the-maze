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
    $ZIG c++ -target x86_64-windows-gnu -O2 -std=c++17 -c src/update.cpp -Ithird_party -Ithird_party/mbedtls/include -o build/update_win.o
    $ZIG cc  -target x86_64-windows-gnu -O2 -c third_party/miniz.c -Ithird_party -o build/miniz_win.o
    $ZIG c++ -target x86_64-windows-gnu -O2 build/main_win.o build/game_win.o build/audio_win.o \
      build/stb_image_impl_win.o build/platform_glfw_win.o build/update_win.o build/miniz_win.o \
      build/gl_win.o build/mbed_win/libmbed_win.a \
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

## The in-game updater (src/update.cpp)

The Windows build updates itself. `src/update.cpp` checks the GitHub releases API for a newer
`v<version>-cpp[-bN]` release, downloads the asset, verifies it against the sha256 GitHub publishes
for it, unpacks it with miniz, validates the exe inside, and then swaps itself through a helper pass
of its own binary (`--apply-update <dir> <pid>`) because a running exe cannot overwrite itself.

Three things to keep straight when cutting a release:

1. **The build label inside the exe must equal the label in the release tag.** `kBuild` in
   `update.cpp` is written into the binary as `MAZEBOUND-BUILD:v<version>-<build>`, and the updater
   refuses to install a package whose exe does not carry the label it downloaded. A mismatch means
   every update fails validation. The packaging script checks this and refuses to build.
2. **Publish three assets per release**: the full zip, a zip containing only `MAZEBOUND.exe`, and
   `assets-<id>.txt` where `<id>` is the asset-set id in the package's `assets.id`. The updater takes
   the small asset when the release's assets id matches the running install, and the full zip
   otherwise. That is the difference between a 1.5 MB and a 36 MB download.
3. `assets.id` in the package root is a hash over every file under `assets/`. Change one asset and it
   changes, which is how the updater knows a full package is needed.

The helper writes every step to `update.log` in the game folder, and leaves `MAZEBOUND.exe.backup-<build>`
and `MAZEBOUND.exe.old-<build>` behind until the new build has run for ten seconds.
