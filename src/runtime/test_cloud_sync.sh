#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

# SC3K_SANITIZE=1 rebuilds with AddressSanitizer + UBSan.
OUT_BIN="work/build/selftest_cloud_sync"
SAN=()
if [[ "${SC3K_SANITIZE:-0}" == 1 ]]; then
    OUT_BIN="work/build/selftest_cloud_sync_san"
    SAN=(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
fi
mkdir -p work/build
clang -arch arm64 -std=c11 -O2 -Wall -Wextra -Werror "${SAN[@]}" -Isrc/runtime \
    src/runtime/sc3k_cloud_sync.c src/runtime/selftest_cloud_sync.c -o "$OUT_BIN"
"$OUT_BIN"
