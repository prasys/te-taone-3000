#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

OUT_BIN="work/build/selftest_update"
mkdir -p work/build
clang -arch arm64 -std=c11 -O2 -Wall -Wextra -Werror -Isrc/runtime \
    src/runtime/sc3k_update.c src/runtime/selftest_update.c -o "$OUT_BIN"
"$OUT_BIN"
