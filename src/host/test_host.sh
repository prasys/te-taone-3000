#!/usr/bin/env bash
# Builds work/build/selftest_host standalone (EH, faults, manifest, host services) and runs it.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$ROOT/work/build"
OBJ="$OUT/obj_host"
HLE="$ROOT/third_party/pcrecomp/runtime"
SDL3_PREFIX="${SDL3_PREFIX:-$(brew --prefix sdl3 2>/dev/null || echo /opt/homebrew/opt/sdl3)}"
mkdir -p "$OBJ"

ARCH=(-arch arm64 -mmacosx-version-min=15.0 -O2 -g -std=c11)
DEFS=(-DRECOMP_X87_RING -DRECOMP_MEM_BASE=0x100000000000ull)
INCS=(-I"$ROOT/src/runtime" -I"$ROOT/src/metal" -isystem "$HLE/win32hle" -isystem "$HLE/recomp32"
    -isystem "$SDL3_PREFIX/include")
WARN=(-Wall -Wextra -Werror)

cc1() { clang "${ARCH[@]}" "${DEFS[@]}" "${INCS[@]}" "$@"; }

cc1 "${WARN[@]}" -c "$ROOT/src/host/guest_eh_posix.c" -o "$OBJ/guest_eh_posix.o"
cc1 "${WARN[@]}" -DSC3K_HOST_NO_MAIN -c "$ROOT/src/host/main_macos.c" -o "$OBJ/main_macos_services.o"
cc1 "${WARN[@]}" -fsyntax-only "$ROOT/src/host/main_macos.c"
echo "[test_host] main_macos.c (full host, boot path included) compiles with -Wall -Wextra -Werror"
cc1 "${WARN[@]}" -c "$ROOT/src/host/selftest_host.c" -o "$OBJ/selftest_host.o"
cc1 "${WARN[@]}" -c "$ROOT/src/runtime/sc3k_config.c" -o "$OBJ/sc3k_config.o"
cc1 "${WARN[@]}" -c "$ROOT/src/runtime/sc3k_content.c" -o "$OBJ/sc3k_content.o"
cc1 -w -fwrapv -fno-strict-aliasing -c "$HLE/win32hle/host_lite.c" -o "$OBJ/host_lite.o"
cc1 -w -fwrapv -fno-strict-aliasing -c "$HLE/win32hle/guest_mem.c" -o "$OBJ/guest_mem.o"
clang -arch arm64 "$OBJ"/{selftest_host,guest_eh_posix,main_macos_services,sc3k_config,sc3k_content,host_lite,guest_mem}.o \
    -L"$SDL3_PREFIX/lib" -lSDL3 -lz -Wl,-rpath,"$SDL3_PREFIX/lib" -Wl,-stack_size,0x4000000 -o "$OUT/selftest_host"

if otool -L "$OUT/selftest_host" | grep -Ei 'vulkan|moltenvk|sdl2'; then
    echo "[test_host] forbidden library linked" >&2
    exit 1
fi

TMP="$(mktemp -d "${TMPDIR:-/tmp}/sc3k_host.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
"$OUT/selftest_host" "$TMP"
