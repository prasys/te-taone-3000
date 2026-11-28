#!/usr/bin/env bash
# Builds and runs selftest_multidll standalone: the SDL-free win32hle core
# (dsound/gdidc/screen/present are SDL2 and excluded) + the four SC3K bridges.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
W32="$ROOT/third_party/pcrecomp/runtime/win32hle"
R32="$ROOT/third_party/pcrecomp/runtime/recomp32"
OUT="${SC3K_TEST_OUT:-$ROOT/work/build/selftest_multidll}"
CC="${CC:-cc}"
DEFS=(-DRECOMP_X87_RING -DRECOMP_MEM_BASE=0x100000000000ull)
SDL_CFLAGS="$(pkg-config --cflags sdl3)"
SDL_LIBS="$(pkg-config --libs sdl3)"
rm -rf "$OUT"
mkdir -p "$OUT/obj"

CORE=()
for f in "$W32"/*.c; do
    case "$(basename "$f")" in
        *_selftest.c | dsound.c | gdidc.c | screen.c | present.c) ;;
        *) CORE+=("$f") ;;
    esac
done

# third-party C: -Wno-unused-parameter only; first-party: zero warnings.
OBJS=()
for f in "${CORE[@]}"; do
    o="$OUT/obj/$(basename "${f%.c}").o"
    "$CC" -c -O1 -g -fwrapv -fno-strict-aliasing -w "${DEFS[@]}" -I"$R32" -I"$W32" "$f" -o "$o"
    OBJS+=("$o")
done
for f in "$W32"/{module,pe_loader,host_lite,kernel32_crt,ddraw}.c; do
    "$CC" -fsyntax-only -O1 -Wall -Wextra -Wno-unused-parameter -Werror "${DEFS[@]}" -I"$R32" -I"$W32" "$f"
done
for f in sc3k_win32_ext sc3k_gzcom_hle sc3k_uv_hle sc3k_audio selftest_multidll; do
    "$CC" -c -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -O1 -g -Wall -Wextra -Werror "${DEFS[@]}" \
        -I"$ROOT/src/runtime" -isystem "$W32" -isystem "$R32" $SDL_CFLAGS "$ROOT/src/runtime/$f.c" -o "$OUT/obj/$f.o"
    OBJS+=("$OUT/obj/$f.o")
done
"$CC" "${OBJS[@]}" $SDL_LIBS -lpthread -lm -o "$OUT/selftest_multidll"

if otool -L "$OUT/selftest_multidll" | grep -Eiq 'SDL2|vulkan|MoltenVK'; then
    echo "FAIL: forbidden library linked" >&2
    otool -L "$OUT/selftest_multidll" >&2
    exit 1
fi

ARGS=()
APPS="$ROOT/work/game/Apps"
PY="${SC3K_PY:-/Users/pradeesh/orca/workspaces/lego-lotr-recomp/staghorn/.venv/bin/python}"
if [[ -d "$APPS" && -x "$PY" ]]; then
    "$PY" -I - "$APPS" "$OUT/imports.txt" <<'PY'
import os, sys, pefile
apps, out = sys.argv[1], sys.argv[2]
lifted = {"msvcrt.dll", "uv.dll"}
rows = set()
for f in sorted(os.listdir(apps)):
    if not f.lower().endswith((".dll", ".exe")) or f.lower() in ("baapp.exe", "ddraw.dll"):
        continue
    pe = pefile.PE(os.path.join(apps, f), fast_load=True)
    pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"]])
    for d in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []):
        dll = d.dll.decode().lower()
        if dll in lifted:
            continue
        for i in d.imports:
            rows.add((dll, i.name.decode() if i.name else "#%d" % i.ordinal))
with open(out, "w") as fp:
    for dll, name in sorted(rows):
        fp.write(f"{dll} {name}\n")
PY
    ARGS+=(--imports "$OUT/imports.txt")
fi

SC3K_TEST_ROOT="$OUT/root" SC3K_TEST_SDL_AUDIO=1 SDL_AUDIODRIVER=dummy SDL_VIDEODRIVER=dummy \
    "$OUT/selftest_multidll" "${ARGS[@]}"
