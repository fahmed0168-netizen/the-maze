#!/bin/sh
# Builds the Android target: one armv7a shared library, ES 2.0 path, no desktop code.
set -e
NDK=/tmp/ndk/android-ndk-r26d
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
CC=$TC/armv7a-linux-androideabi21-clang
CXX=$TC/armv7a-linux-androideabi21-clang++
OUT=build/android
mkdir -p $OUT
FLAGS="-std=c++17 -O2 -fPIC -DMAZE_GLES2 -DANDROID -Ithird_party -Ithird_party/mbedtls/include -I$NDK/sources/android/native_app_glue"
$CXX $FLAGS -c src/game.cpp -o $OUT/game.o
$CXX $FLAGS -c src/platform_android.cpp -o $OUT/platform_android.o
$CXX $FLAGS -c src/gles2_gl.cpp -o $OUT/gles2_gl.o
$CXX $FLAGS -c src/audio.cpp -o $OUT/audio.o
$CXX $FLAGS -c src/stb_image_impl.cpp -o $OUT/stbimg.o
$CC -O2 -fPIC -Ithird_party -c third_party/src/gl.c -o $OUT/gl.o
$CC -O2 -fPIC -Ithird_party -Ithird_party/glad_egl -c third_party/src/egl.c -o $OUT/egl.o
$CC -O2 -fPIC -c $NDK/sources/android/native_app_glue/android_native_app_glue.c -o $OUT/app_glue.o
$CXX -shared -o $OUT/libmaze.so $OUT/game.o $OUT/platform_android.o $OUT/gles2_gl.o $OUT/audio.o $OUT/stbimg.o $OUT/gl.o $OUT/egl.o $OUT/app_glue.o $OUT/libmbed_arm.a -static-libstdc++ -landroid -llog -lEGL -lGLESv2 -lOpenSLES -lm -ldl
echo "objects built, $OUT/libmaze.so linked"
