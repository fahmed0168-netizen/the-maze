#!/bin/sh
# Builds the mbedTLS subset MAZEBOUND uses (TLS client, x509, crypto) as three static libs.
# Run from the repo root: sh third_party/mbedtls/build_linux.sh
set -e
SRC=third_party/mbedtls
OUT=build/mbed
mkdir -p "$OUT"
ls "$SRC"/library/*.c | xargs -P 8 -I{} sh -c 'f="$1"; o="'"$OUT"'/$(basename "$f" .c).o"; gcc -O2 -w -I'"$SRC"'/include -c "$f" -o "$o"' _ {}
ar rcs "$OUT/libmbed.a" "$OUT"/*.o
ls -l "$OUT/libmbed.a"
