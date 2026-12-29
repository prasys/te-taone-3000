#!/usr/bin/env bash
# Builds and runs selftest_forcetunnel (force tunnel and the forced spans' dialog) on the win32hle core.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
W32="$ROOT/third_party/pcrecomp/runtime/win32hle"
R32="$ROOT/third_party/pcrecomp/runtime/recomp32"
OUT="${SC3K_TEST_OUT:-$ROOT/work/build/selftest_forcetunnel}"
CC="${CC:-cc}"
DEFS=(-DRECOMP_X87_RING -DRECOMP_MEM_BASE=0x100000000000ull)
rm -rf "$OUT"
mkdir -p "$OUT/obj"

OBJS=()
for f in guest_mem host_lite hle_path kernel32 kernel32_ext kernel32_crt; do
    o="$OUT/obj/$f.o"
    "$CC" -c -O1 -g -fwrapv -fno-strict-aliasing -w "${DEFS[@]}" -I"$R32" -I"$W32" "$W32/$f.c" -o "$o"
    OBJS+=("$o")
done
for f in sc3k_forcespan sc3k_forcetunnel selftest_forcetunnel; do
    "$CC" -c -std=c11 -O1 -g -Wall -Wextra -Werror "${DEFS[@]}" -I"$ROOT/src/runtime" -isystem "$W32" -isystem "$R32" \
        "$ROOT/src/runtime/$f.c" -o "$OUT/obj/$f.o"
    OBJS+=("$OUT/obj/$f.o")
done
"$CC" "${OBJS[@]}" -lpthread -lm -o "$OUT/selftest_forcetunnel"
"$OUT/selftest_forcetunnel"
