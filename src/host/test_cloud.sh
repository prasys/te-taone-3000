#!/usr/bin/env bash
# Builds the cloud sync service with a tiny test main (no window, no game) and runs it over two temp directories.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"
OUT="work/build"
OBJ="$OUT/obj_cloud"
mkdir -p "$OBJ"

ARCH=(-arch arm64 -mmacosx-version-min=15.0 -O2 -g)
INCS=(-Isrc/runtime -Isrc/host)
WARN=(-Wall -Wextra -Werror)

clang "${ARCH[@]}" -std=c11 "${WARN[@]}" "${INCS[@]}" -c src/runtime/sc3k_cloud_sync.c -o "$OBJ/sc3k_cloud_sync.o"
clang "${ARCH[@]}" -std=c11 "${WARN[@]}" "${INCS[@]}" -c src/runtime/sc3k_config.c -o "$OBJ/sc3k_config.o"
clang "${ARCH[@]}" -std=c11 "${WARN[@]}" "${INCS[@]}" -c src/host/selftest_cloud.c -o "$OBJ/selftest_cloud.o"
clang++ "${ARCH[@]}" -std=c++17 -fobjc-arc "${WARN[@]}" "${INCS[@]}" -x objective-c++ \
    -c src/host/sc3k_cloud.mm -o "$OBJ/sc3k_cloud.o"
clang++ "${ARCH[@]}" "$OBJ"/{sc3k_cloud_sync,sc3k_config,selftest_cloud,sc3k_cloud}.o \
    -framework Foundation -framework CoreServices -lm -o "$OUT/selftest_cloud"

if otool -L "$OUT/selftest_cloud" | grep -Ei 'vulkan|moltenvk|sdl'; then
    echo "[test_cloud] forbidden library linked" >&2
    exit 1
fi

# No GNU timeout on macOS: a watchdog kills a hung run.
"$OUT/selftest_cloud" &
PID=$!
( sleep 240; kill -9 "$PID" ) >/dev/null 2>&1 &
DOG=$!
set +e
wait "$PID"
RC=$?
set -e
kill "$DOG" 2>/dev/null || true
exit "$RC"
