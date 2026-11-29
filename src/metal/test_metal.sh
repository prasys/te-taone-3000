#!/usr/bin/env bash
# Builds work/build/selftest_metal standalone and runs it under the Metal validation layer.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$ROOT/work/build"
GEN="$OUT/gen"
OBJ="$OUT/obj_metal"
HLE="$ROOT/third_party/pcrecomp/runtime"
mkdir -p "$GEN" "$OBJ"

{
    printf 'static const char k_sc3k_shaders_msl[] = R"SC3KMSL(\n'
    cat "$ROOT/src/metal/sc3k_shaders.metal"
    printf ')SC3KMSL";\n'
} >"$GEN/sc3k_shaders_msl.h"

if xcrun -f metal >/dev/null 2>&1; then
    xcrun -sdk macosx metal -std=metal3.0 -Werror -c "$ROOT/src/metal/sc3k_shaders.metal" -o "$OBJ/sc3k_shaders.air"
    xcrun -sdk macosx metallib "$OBJ/sc3k_shaders.air" -o "$OUT/sc3k_shaders.metallib"
    echo "[test_metal] offline MSL compile: OK"
fi

WARN=(-Wall -Wextra -Werror)
DEFS=(-DRECOMP_X87_RING -DRECOMP_MEM_BASE=0x100000000000ull)
INCS=(-I"$ROOT/src/metal" -I"$ROOT/src/runtime" -I"$GEN" -isystem "$HLE/win32hle" -isystem "$HLE/recomp32")
ARCH=(-arch arm64 -mmacosx-version-min=15.0 -O2 -g)

clang++ "${ARCH[@]}" -std=c++17 -fobjc-arc "${WARN[@]}" "${INCS[@]}" -c "$ROOT/src/metal/sc3k_metal.mm" -o "$OBJ/sc3k_metal.o"
clang++ "${ARCH[@]}" -std=c++17 -fobjc-arc "${WARN[@]}" "${INCS[@]}" -c "$ROOT/src/metal/sc3k_vglyph.mm" -o "$OBJ/sc3k_vglyph.o"
clang++ "${ARCH[@]}" -std=c++17 -fobjc-arc "${WARN[@]}" "${INCS[@]}" -c "$ROOT/src/metal/selftest_metal.mm" -o "$OBJ/selftest_metal.o"
clang "${ARCH[@]}" -std=c11 "${WARN[@]}" "${DEFS[@]}" "${INCS[@]}" -c "$ROOT/src/metal/sc3k_ddraw_bridge.c" -o "$OBJ/sc3k_ddraw_bridge.o"
clang "${ARCH[@]}" -std=c11 "${WARN[@]}" "${INCS[@]}" -c "$ROOT/src/runtime/sc3k_config.c" -o "$OBJ/sc3k_config.o"
clang++ "${ARCH[@]}" "$OBJ"/{selftest_metal,sc3k_metal,sc3k_vglyph,sc3k_ddraw_bridge,sc3k_config}.o -o "$OUT/selftest_metal" \
    -framework Foundation -framework Metal -framework QuartzCore -framework CoreGraphics -framework CoreText -weak_framework MetalFX

if otool -L "$OUT/selftest_metal" | grep -Ei 'vulkan|moltenvk|sdl2'; then
    echo "[test_metal] forbidden library linked" >&2
    exit 1
fi

TMP="$(mktemp -d "${TMPDIR:-/tmp}/sc3k_metal.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_ERROR_MODE=assert MTL_DEBUG_LAYER_WARNING_MODE=assert \
    "$OUT/selftest_metal" "$TMP"
