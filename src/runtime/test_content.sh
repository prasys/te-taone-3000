#!/usr/bin/env bash
# Builds and runs selftest_content (drag-and-drop content routing, zip safety, name collisions).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

OUT_BIN="work/build/selftest_content"
mkdir -p work/build
clang -arch arm64 -std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined -Isrc/runtime \
    src/runtime/sc3k_content.c src/runtime/selftest_content.c -lz -o "$OUT_BIN"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/sc3k_content.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
"$OUT_BIN" "$TMP"
