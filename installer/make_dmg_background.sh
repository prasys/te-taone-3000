#!/usr/bin/env bash
# Render docs/images/dmg-background.png (1x) and docs/images/dmg-background@2x.png from the
# checked-in original vector artwork in installer/dmg_background.m. Needs only Xcode Command Line Tools.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${1:-$ROOT/docs/images}"
BIN="$(mktemp -t te-taone-dmg-background)"
trap 'rm -f "$BIN"' EXIT
xcrun clang -fobjc-arc -Os -mmacosx-version-min=15.0 -Wall -Wextra -Werror \
    -framework AppKit -framework Foundation \
    -o "$BIN" "$ROOT/installer/dmg_background.m"
"$BIN" "$OUT"
printf '[installer] disk-image backdrop: %s/dmg-background.png, %s/dmg-background@2x.png\n' "$OUT" "$OUT"
