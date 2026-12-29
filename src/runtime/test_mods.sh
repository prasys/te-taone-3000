#!/usr/bin/env bash
# Builds and runs selftest_mods (engine mods, GPU glyph records, Modern Camera input) on the SDL-free
# win32hle core, then selftest_autosave and selftest_rewards, checks the lifted-shard hook prelude against
# sc3k_mods.h, and, when work/lifted exists, verifies and compiles every hooked shard for arm64.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
W32="$ROOT/third_party/pcrecomp/runtime/win32hle"
R32="$ROOT/third_party/pcrecomp/runtime/recomp32"
OUT="${SC3K_TEST_OUT:-$ROOT/work/build/selftest_mods}"
CC="${CC:-cc}"
DEFS=(-DRECOMP_X87_RING -DRECOMP_MEM_BASE=0x100000000000ull)
SDL_CFLAGS="$(pkg-config --cflags sdl3)"
SDL_LIBS="$(pkg-config --libs sdl3)"
rm -rf "$OUT"
mkdir -p "$OUT/obj"

# The prototypes sc3k_hooks.py writes into lifted shards must agree with the header.
python3 "$ROOT/tools/sc3k_hooks.py" --print-prelude >"$OUT/prelude.h"
printf '#include <stdint.h>\n#include "sc3k_mods.h"\n#include "prelude.h"\nint main(void) { return 0; }\n' \
    >"$OUT/prelude_check.c"
"$CC" -fsyntax-only -std=c11 -Wall -Wextra -Werror -I"$ROOT/src/runtime" -I"$OUT" "$OUT/prelude_check.c"
echo "prelude matches sc3k_mods.h"

OBJS=()
for f in "$W32"/*.c; do
    case "$(basename "$f")" in
        *_selftest.c | dsound.c | gdidc.c | screen.c | present.c | host.c) continue ;;
    esac
    o="$OUT/obj/$(basename "${f%.c}").o"
    "$CC" -c -O1 -g -fwrapv -fno-strict-aliasing -w "${DEFS[@]}" -I"$R32" -I"$W32" "$f" -o "$o"
    OBJS+=("$o")
done
for f in sc3k_mods sc3k_trains sc3k_rewards sc3k_landmarks sc3k_water sc3k_zoomkeep sc3k_forcespan sc3k_glyphs sc3k_input sc3k_autosave sc3k_win32_ext sc3k_config selftest_mods; do
    "$CC" -c -std=c11 -O1 -g -Wall -Wextra -Werror "${DEFS[@]}" \
        -I"$ROOT/src/runtime" -I"$ROOT/src/metal" -isystem "$W32" -isystem "$R32" $SDL_CFLAGS \
        "$ROOT/src/runtime/$f.c" -o "$OUT/obj/$f.o"
    OBJS+=("$OUT/obj/$f.o")
done
"$CC" "${OBJS[@]}" $SDL_LIBS -lpthread -lm -o "$OUT/selftest_mods"
if otool -L "$OUT/selftest_mods" | grep -Eiq 'SDL2|vulkan|MoltenVK'; then
    echo "FAIL: forbidden library linked" >&2
    exit 1
fi
SDL_VIDEODRIVER=dummy "$OUT/selftest_mods"

# selftest_autosave stubs the edit-focus probe and the viewport, so it links only the modules it drives.
AS_OBJS=()
for o in "${OBJS[@]}"; do
    case "$(basename "$o")" in sc3k_mods.o | sc3k_landmarks.o | sc3k_glyphs.o | selftest_mods.o) continue ;; esac
    AS_OBJS+=("$o")
done
"$CC" -c -std=c11 -O1 -g -Wall -Wextra -Werror "${DEFS[@]}" -I"$ROOT/src/runtime" -isystem "$W32" -isystem "$R32" \
    $SDL_CFLAGS "$ROOT/src/runtime/selftest_autosave.c" -o "$OUT/obj/selftest_autosave.o"
AS_OBJS+=("$OUT/obj/selftest_autosave.o")
"$CC" "${AS_OBJS[@]}" $SDL_LIBS -lpthread -lm -o "$OUT/selftest_autosave"
SDL_VIDEODRIVER=dummy "$OUT/selftest_autosave"

# selftest_rewards fakes the game's classes, so it links only sc3k_rewards and the win32hle core.
RW_OBJS=()
for f in guest_mem host_lite hle_path kernel32 kernel32_ext kernel32_crt sc3k_rewards; do
    RW_OBJS+=("$OUT/obj/$f.o")
done
for f in selftest_rewards; do
    "$CC" -c -std=c11 -O1 -g -Wall -Wextra -Werror "${DEFS[@]}" -I"$ROOT/src/runtime" -isystem "$W32" -isystem "$R32" \
        "$ROOT/src/runtime/$f.c" -o "$OUT/obj/$f.o"
    RW_OBJS+=("$OUT/obj/$f.o")
done
"$CC" "${RW_OBJS[@]}" $SDL_LIBS -lpthread -lm -o "$OUT/selftest_rewards"
"$OUT/selftest_rewards"

LIFTED="${SC3K_LIFTED_DIR:-$ROOT/work/lifted}"
if [[ -f "$LIFTED/dense_layout.json" ]]; then
    python3 "$ROOT/tools/sc3k_hooks.py" --out "$LIFTED" --verify
    mkdir -p "$OUT/lifted"
    python3 "$ROOT/tools/sc3k_hooks.py" --out "$LIFTED" --verify --list >"$OUT/hooked.txt"
    fails=0
    while IFS= read -r shard; do
        o="$OUT/lifted/$(echo "$shard" | tr '/' '_').o"
        if ! clang -c -arch arm64 -O0 -w -DRECOMP_GENERATED_CODE -DRECOMP_LOCAL_REGS -DRECOMP_X87_LOCAL "${DEFS[@]}" \
            -fwrapv -fno-strict-aliasing -I"$R32" -I"$LIFTED" "$shard" -o "$o"; then
            echo "FAIL: $shard" >&2
            fails=$((fails + 1))
        fi
    done <"$OUT/hooked.txt"
    echo "hooked shards compiled for arm64: $(wc -l <"$OUT/hooked.txt" | tr -d ' '), errors: $fails"
    [[ $fails -eq 0 ]]
fi
