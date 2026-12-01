#!/usr/bin/env bash
# Builds work/build/selftest_photo standalone (photo names, never-overwrite store, ImageIO PNG round trip) and runs it.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$ROOT/work/build"
OBJ="$OUT/obj_photo"
mkdir -p "$OBJ"

ARCH=(-arch arm64 -mmacosx-version-min=15.0 -O2 -g)
INCS=(-I"$ROOT/src/runtime")
WARN=(-Wall -Wextra -Werror)

clang "${ARCH[@]}" -std=c11 "${WARN[@]}" "${INCS[@]}" -c "$ROOT/src/runtime/sc3k_photo.c" -o "$OBJ/sc3k_photo.o"
clang "${ARCH[@]}" -std=c11 "${WARN[@]}" "${INCS[@]}" -c "$ROOT/src/runtime/sc3k_config.c" -o "$OBJ/sc3k_config.o"
clang++ "${ARCH[@]}" -std=c++17 -fobjc-arc "${WARN[@]}" "${INCS[@]}" -c "$ROOT/src/host/sc3k_macos_photo.mm" \
    -o "$OBJ/sc3k_macos_photo.o"
clang++ "${ARCH[@]}" -std=c++17 -fobjc-arc "${WARN[@]}" "${INCS[@]}" -c "$ROOT/src/host/selftest_photo.mm" \
    -o "$OBJ/selftest_photo.o"
clang++ "${ARCH[@]}" "$OBJ"/{selftest_photo,sc3k_macos_photo,sc3k_photo,sc3k_config}.o -o "$OUT/selftest_photo" \
    -framework Cocoa -framework ImageIO -framework CoreGraphics

TMP="$(mktemp -d "${TMPDIR:-/tmp}/sc3k_photo.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
"$OUT/selftest_photo" "$TMP"
