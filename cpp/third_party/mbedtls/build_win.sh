#!/bin/sh
# Windows build of the same mbedTLS subset, with the zig toolchain the game already uses.
set -e
SRC=third_party/mbedtls
OUT=build/mbed_win
ZIG=${ZIG:-/home/sandbox/.local/lib/python3.10/site-packages/ziglang/zig}
mkdir -p "$OUT"
ls "$SRC"/library/*.c | xargs -P 8 -I{} sh -c '"'"$ZIG"'" c++ -target x86_64-windows-gnu -O2 -w -I"'"$SRC"'"/include -c "$1" -o "'"$OUT"'/$(basename "$1" .c).o"' _ {}
"$ZIG" ar rcs "$OUT/libmbed_win.a" "$OUT"/*.o
ls -l "$OUT/libmbed_win.a"
