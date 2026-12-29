#!/usr/bin/env bash
# Builds and runs selftest_zoomkeep on the SDL-free win32hle core.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
W32="$ROOT/third_party/pcrecomp/runtime/win32hle"
R32="$ROOT/third_party/pcrecomp/runtime/recomp32"
OUT="${SC3K_TEST_OUT:-$ROOT/work/build/selftest_zoomkeep}"
CC="${CC:-cc}"
DEFS=(-DRECOMP_X87_RING -DRECOMP_MEM_BASE=0x100000000000ull)
SDL_CFLAGS="$(pkg-config --cflags sdl3)"
SDL_LIBS="$(pkg-config --libs sdl3)"
rm -rf "$OUT"
mkdir -p "$OUT/obj"

OBJS=()
for f in guest_mem host_lite hle_path kernel32 kernel32_ext kernel32_crt; do
    "$CC" -c -O1 -g -fwrapv -fno-strict-aliasing -w "${DEFS[@]}" -I"$R32" -I"$W32" "$W32/$f.c" -o "$OUT/obj/$f.o"
    OBJS+=("$OUT/obj/$f.o")
done
for f in sc3k_zoomkeep selftest_zoomkeep; do
    "$CC" -c -std=c11 -O1 -g -Wall -Wextra -Werror "${DEFS[@]}" -I"$ROOT/src/runtime" -isystem "$W32" -isystem "$R32" \
        $SDL_CFLAGS "$ROOT/src/runtime/$f.c" -o "$OUT/obj/$f.o"
    OBJS+=("$OUT/obj/$f.o")
done
"$CC" "${OBJS[@]}" $SDL_LIBS -lpthread -lm -o "$OUT/selftest_zoomkeep"
"$OUT/selftest_zoomkeep"
