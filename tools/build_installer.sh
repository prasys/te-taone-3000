#!/usr/bin/env bash
# Build the shareable "Te Tāone 3000 Installer.app" and TeTaone3000-Installer.dmg.
#
#   [SC3K_VERSION=0.1.0] tools/build_installer.sh [--allow-dirty] [--out DIR] [--no-dmg]
#
# The installer bundle carries a clean snapshot of this repository (tracked files only) plus its own
# copies of cmake, ninja, innoextract, SDL3 and the Python wheels, all rewritten to load from inside
# the bundle. A user therefore needs only Xcode Command Line Tools. No game data and no lifted code
# ever enters the bundle: the installer builds the game from the user's own GOG .exe.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP_LABEL="Te Tāone 3000 Installer"
DMG_NAME="TeTaone3000-Installer.dmg"
BUNDLE_ID="nz.tetaone.sc3k.installer"
OUT="$ROOT/dist"
WORK="$ROOT/work/installer"
ALLOW_DIRTY=0
MAKE_DMG=1

die() {
    printf '\nERROR: %s\n' "$*" >&2
    exit 1
}
log() { printf '[installer] %s\n' "$*"; }
step() { printf '\n==> %s\n' "$*"; }

usage() {
    sed -n '2,6p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
    cat <<'EOF'

Options:
  --allow-dirty   build from the working tree of tracked files even when it has changes
  --out DIR       where to write the .app and .dmg (default: dist/)
  --no-dmg        stop after the installer app
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
    --allow-dirty) ALLOW_DIRTY=1; shift ;;
    --out) OUT="${2:-}"; shift 2 ;;
    --out=*) OUT="${1#*=}"; shift ;;
    --no-dmg) MAKE_DMG=0; shift ;;
    -h | --help) usage; exit 0 ;;
    *) usage >&2; die "unknown argument: $1" ;;
    esac
done

# ---------------------------------------------------------------- 1. builder prerequisites
step "builder prerequisites"
[[ "$(uname -s)" == Darwin ]] || die "macOS is required"
[[ "$(uname -m)" == arm64 ]] || die "an Apple Silicon (arm64) Mac is required"
command -v git >/dev/null 2>&1 || die "git is required"
for t in clang install_name_tool otool codesign ditto hdiutil rsync; do
    command -v "$t" >/dev/null 2>&1 || die "$t is missing (Xcode Command Line Tools?)"
done
BREW_PREFIX="$(brew --prefix 2>/dev/null)" || die "Homebrew is required on the builder (https://brew.sh)"
for t in cmake ninja innoextract; do
    command -v "$t" >/dev/null 2>&1 || die "$t is missing: brew install cmake ninja innoextract"
done
for p in "$BREW_PREFIX/opt/sdl3" "$BREW_PREFIX/opt/boost" "$BREW_PREFIX/opt/xz" "$BREW_PREFIX/opt/zstd"; do
    [[ -d "$p" ]] || die "$p is missing: brew install sdl3 boost xz zstd"
done
[[ -f "$BREW_PREFIX/opt/sdl3/LICENSE.txt" ]] || die "SDL3 license missing from $BREW_PREFIX/opt/sdl3"

# ---------------------------------------------------------------- 2. snapshot
step "source snapshot"
COMMIT="$(git -C "$ROOT" rev-parse --short HEAD)"
if [[ -n "$(git -C "$ROOT" status --porcelain --untracked-files=no)" ]]; then
    ((ALLOW_DIRTY)) || die "tracked files have uncommitted changes; commit them or pass --allow-dirty"
    log "working tree has tracked changes; snapshotting them (--allow-dirty)"
fi
if [[ -n "${SC3K_VERSION:-}" ]]; then
    # Release builds (CI) take the version from the tag, e.g. SC3K_VERSION=0.1.0 for v0.1.0.
    [[ "$SC3K_VERSION" =~ ^[0-9]+(\.[0-9]+){1,2}([-+.][0-9A-Za-z.]+)?$ ]] || die "SC3K_VERSION '$SC3K_VERSION' is not a version number"
    APP_VERSION="$SC3K_VERSION"
    VERSION="$APP_VERSION"
else
    APP_VERSION="$(sed -n 's/^APP_VERSION="\([^"]*\)"$/\1/p' "$ROOT/tools/package_app.sh")"
    [[ -n "$APP_VERSION" ]] || die "cannot read APP_VERSION from tools/package_app.sh"
    VERSION="$APP_VERSION+$COMMIT"
fi

rm -rf "$WORK"
mkdir -p "$WORK"
SNAP="$WORK/src"
mkdir -p "$SNAP"
if ((ALLOW_DIRTY)); then
    git -C "$ROOT" ls-files -z | (cd "$ROOT" && rsync -a --files-from=- --from0 ./ "$SNAP/")
else
    git -C "$ROOT" archive HEAD | tar -x -C "$SNAP"
fi
[[ -f "$SNAP/tools/package_app.sh" && -f "$SNAP/CMakeLists.txt" ]] || die "source snapshot is incomplete"
if [[ -n "$(find "$SNAP" \( -name '*.exe' -o -name '*.dll' -o -name 'lifted_sources.cmake' \) -print -quit)" ]]; then
    die "the source snapshot contains game files or lifted code; refusing to build a shareable installer"
fi
if [[ -n "${SC3K_VERSION:-}" ]]; then
    # The game app the installer builds reports the release version too.
    sed -i '' "s/^APP_VERSION=\"[^\"]*\"$/APP_VERSION=\"$APP_VERSION\"/" "$SNAP/tools/package_app.sh"
    grep -q "^APP_VERSION=\"$APP_VERSION\"$" "$SNAP/tools/package_app.sh" || die "could not stamp $APP_VERSION into package_app.sh"
fi
log "snapshot $VERSION from $SNAP"

# ---------------------------------------------------------------- 3. bundle skeleton
step "installer bundle"
APP="$WORK/stage/$APP_LABEL.app"
RES="$APP/Contents/Resources"
TOOLS="$RES/tools"
rm -rf "$WORK/stage"
mkdir -p "$APP/Contents/MacOS" "$RES" "$TOOLS/bin" "$TOOLS/lib"

ditto "$SNAP" "$RES/src"
cp "$ROOT/installer/Info.plist" "$APP/Contents/Info.plist"
cp "$ROOT/assets/TeTaone3000.icns" "$RES/TeTaone3000.icns"
printf '%s\n' "$VERSION" >"$RES/VERSION"
SRC_ID="$({ cd "$RES/src" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 shasum -a 256; } |
    shasum -a 256 | cut -c1-16)"
printf '%s\n' "$SRC_ID" >"$RES/SRC_ID"
log "source id $SRC_ID"

# ---------------------------------------------------------------- 4. relocatable tools
step "bundled tools (relocatable)"
LIB_QUEUE=()
lib_head=0

register_lib() {
    local source="$1" base dest
    base="$(basename "$source")"
    dest="$TOOLS/lib/$base"
    [[ -f "$dest" ]] && return 0
    [[ -f "$source" ]] || die "cannot find library $source"
    cp -L "$source" "$dest"
    chmod 755 "$dest"
    install_name_tool -id "@loader_path/$base" "$dest" 2>/dev/null
    LIB_QUEUE+=("$dest|$source")
}

# Rewrites one copied Mach-O file so every non-system dependency lives in tools/lib.
relocate() {
    local file="$1" prefix="$2" origin="$3" dep candidate
    while IFS= read -r dep; do
        case "$dep" in
        /usr/lib/* | /System/Library/* | /Library/Apple/*) continue ;;
        @executable_path/*) continue ;;
        @loader_path/*) candidate="$(dirname "$origin")/${dep#@loader_path/}" ;;
        @rpath/*)
            candidate=""
            local base="${dep#@rpath/}" rpath
            while IFS= read -r rpath; do
                [[ -z "$rpath" ]] && continue
                if [[ -f "$rpath/$base" ]]; then
                    candidate="$rpath/$base"
                    break
                fi
            done < <(otool -l "$origin" | awk '$1 == "cmd" && $2 == "LC_RPATH" {r = 1} r && $1 == "path" {print $2; r = 0}')
            [[ -n "$candidate" ]] || die "$(basename "$file") links $dep but its rpath does not resolve it"
            ;;
        *)
            candidate="$dep"
            ;;
        esac
        register_lib "$candidate"
        if [[ "$dep" != "@loader_path/$(basename "$candidate")" ]]; then
            install_name_tool -change "$dep" "$prefix/$(basename "$candidate")" "$file" 2>/dev/null ||
                die "could not rewrite $dep in $(basename "$file")"
        fi
    done < <(otool -L "$file" | awk 'NR > 1 {print $1}')
}

for tool in cmake ninja innoextract; do
    source_path="$(command -v "$tool")"
    cp "$source_path" "$TOOLS/bin/$tool"
    chmod 755 "$TOOLS/bin/$tool"
    log "$tool <- $source_path"
done
for tool in cmake ninja innoextract; do
    relocate "$TOOLS/bin/$tool" "@executable_path/../lib" "$(command -v "$tool")"
done
while ((lib_head < ${#LIB_QUEUE[@]})); do
    entry="${LIB_QUEUE[$lib_head]}"
    lib_head=$((lib_head + 1))
    relocate "${entry%%|*}" "@loader_path" "${entry#*|}"
done

CM_VERSION="$(cmake --version | sed -n '1s/^cmake version //p')"
[[ -n "$CM_VERSION" ]] || die "cannot read the cmake version"
mkdir -p "$TOOLS/share"
cp -RL "$BREW_PREFIX/share/cmake" "$TOOLS/share/cmake"
[[ -d "$TOOLS/share/cmake/Modules" ]] || die "the cmake module directory was not copied"
log "cmake $CM_VERSION modules in tools/share/cmake"

for f in "$TOOLS"/bin/* "$TOOLS"/lib/*.dylib; do
    bad="$(otool -L "$f" | awk 'NR > 1 {print $1}' | grep -Ev '^(/usr/lib/|/System/Library/|/Library/Apple/|@loader_path/|@executable_path/)' || true)"
    [[ -z "$bad" ]] || die "$(basename "$f") still links $bad"
    codesign --force --sign - "$f" >/dev/null 2>&1 || die "could not sign $(basename "$f")"
done
env -i PATH=/usr/bin:/bin "$TOOLS/bin/cmake" --version >/dev/null || die "the bundled cmake does not run"
env -i PATH=/usr/bin:/bin "$TOOLS/bin/ninja" --version >/dev/null || die "the bundled ninja does not run"
env -i PATH=/usr/bin:/bin "$TOOLS/bin/innoextract" --version >/dev/null || die "the bundled innoextract does not run"

PROBE="$WORK/cmake-probe"
mkdir -p "$PROBE"
printf 'cmake_minimum_required(VERSION 3.24)\nproject(probe LANGUAGES C)\n' >"$PROBE/CMakeLists.txt"
env -i PATH="$TOOLS/bin:/usr/bin:/bin" HOME="$HOME" "$TOOLS/bin/cmake" -S "$PROBE" -B "$PROBE/build" \
    -G Ninja -DCMAKE_MAKE_PROGRAM="$TOOLS/bin/ninja" >"$PROBE/configure.log" 2>&1 || { tail -20 "$PROBE/configure.log" >&2; die "the bundled cmake cannot configure"; }
[[ -f "$PROBE/build/CMakeCache.txt" ]] || die "the bundled cmake produced no CMakeCache.txt"
log "bundled cmake configures a project with ninja"

# ---------------------------------------------------------------- 5. SDL3
step "bundled SDL3"
SDL_SRC="$BREW_PREFIX/opt/sdl3"
mkdir -p "$RES/sdl3/lib/cmake" "$RES/sdl3/include"
cp -L "$SDL_SRC/lib/libSDL3.0.dylib" "$RES/sdl3/lib/libSDL3.0.dylib"
cp -L "$SDL_SRC/lib/libSDL3_test.a" "$RES/sdl3/lib/libSDL3_test.a"
chmod 755 "$RES/sdl3/lib/libSDL3.0.dylib"
install_name_tool -id "@rpath/libSDL3.0.dylib" "$RES/sdl3/lib/libSDL3.0.dylib"
ditto "$SDL_SRC/include/SDL3" "$RES/sdl3/include/SDL3"
ditto "$SDL_SRC/lib/cmake/SDL3" "$RES/sdl3/lib/cmake/SDL3"
bad="$(otool -L "$RES/sdl3/lib/libSDL3.0.dylib" | awk 'NR > 1 {print $1}' |
    grep -Ev '^(/usr/lib/|/System/Library/|/Library/Apple/|@rpath/)' || true)"
[[ -z "$bad" ]] || die "the bundled SDL3 links $bad"
codesign --force --sign - "$RES/sdl3/lib/libSDL3.0.dylib" >/dev/null 2>&1
log "SDL3 $(sed -n 's/^set(PACKAGE_VERSION "\(.*\)")$/\1/p' "$RES/sdl3/lib/cmake/SDL3/SDL3ConfigVersion.cmake" | head -1)"

# ---------------------------------------------------------------- 6. wheels
step "bundled Python wheels"
mkdir -p "$RES/wheels"
/usr/bin/python3 -m pip download --quiet --disable-pip-version-check \
    --only-binary=:all: --platform macosx_11_0_arm64 --python-version 3.9 \
    --dest "$RES/wheels" -r "$SNAP/packaging/requirements.txt" ||
    die "pip download failed (the builder needs network access for the wheelhouse)"
compgen -G "$RES/wheels/*.whl" >/dev/null || die "no wheels were downloaded"
log "$(cd "$RES/wheels" && printf '%s ' *.whl)"

# ---------------------------------------------------------------- 7. licenses
step "licenses"
LIC="$RES/licenses"
mkdir -p "$LIC"
cp "$ROOT/LICENSE" "$LIC/TeTaone3000-GPL-3.0-or-later.txt"
cp "$ROOT/THIRD_PARTY.md" "$LIC/THIRD_PARTY.md"
cp "$BREW_PREFIX/opt/cmake/LICENSE.rst" "$LIC/cmake-BSD-3-Clause.txt"
cp "$BREW_PREFIX/opt/ninja/COPYING" "$LIC/ninja-Apache-2.0.txt"
cp "$BREW_PREFIX/opt/innoextract/LICENSE" "$LIC/innoextract-zlib.txt"
cp "$BREW_PREFIX/opt/xz/COPYING" "$LIC/xz-liblzma-0BSD.txt"
cp "$BREW_PREFIX/opt/zstd/LICENSE" "$LIC/zstd-BSD-3-Clause.txt"
cp "$BREW_PREFIX/opt/sdl3/LICENSE.txt" "$LIC/SDL3-zlib.txt"
cp "$ROOT/installer/licenses/boost-1.0.txt" "$LIC/boost-BSL-1.0.txt"
unzip -p "$RES/wheels"/capstone-*.whl 'capstone-*.dist-info/LICENSE.TXT' >"$LIC/capstone-BSD-3-Clause.txt"
unzip -p "$RES/wheels"/pefile-*.whl 'pefile-*.dist-info/LICENSE' >"$LIC/pefile-MIT.txt"
for f in "$LIC"/capstone-*.txt "$LIC"/pefile-*.txt; do
    [[ -s "$f" ]] || die "could not extract $(basename "$f") from the wheel"
done
cat >"$LIC/README.txt" <<'EOF'
Bundled third-party components and their licenses:

  cmake-*.txt            cmake, BSD 3-Clause
  ninja-*.txt            ninja, Apache License 2.0
  innoextract-*.txt      innoextract, zlib license
  boost-*.txt            Boost libraries, Boost Software License 1.0
  xz-liblzma-*.txt       liblzma (xz), 0BSD
  zstd-*.txt             zstd, BSD 3-Clause
  SDL3-*.txt             SDL3, zlib license
  capstone-*.txt         capstone (via the capstone Python wheel), BSD 3-Clause
  pefile-*.txt           pefile (Python wheel), MIT
  TeTaone3000-*.txt      this project's own code, GNU GPL v3 or later
  THIRD_PARTY.md         the repository's full third-party inventory

The installer contains no game data and no translated game code.
EOF
log "$(find "$LIC" -maxdepth 1 -type f | wc -l | tr -d ' ') license files"

# ---------------------------------------------------------------- 8. build the installer app
step "compile installer"
xcrun clang -fobjc-arc -Os -mmacosx-version-min=15.0 -Wall -Wextra -Werror \
    -framework AppKit -framework Foundation -framework UniformTypeIdentifiers \
    -o "$APP/Contents/MacOS/TeTaoneInstaller" "$ROOT/installer/TeTaoneInstaller.m" ||
    die "the installer did not compile"
chmod 755 "$APP/Contents/MacOS/TeTaoneInstaller"

PLIST="$APP/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $APP_VERSION" "$PLIST" >/dev/null
/usr/libexec/PlistBuddy -c "Set :CFBundleVersion $APP_VERSION" "$PLIST" >/dev/null
/usr/libexec/PlistBuddy -c "Set :CFBundleIdentifier $BUNDLE_ID" "$PLIST" >/dev/null
plutil -lint "$PLIST" >/dev/null || die "Info.plist is invalid"

# ---------------------------------------------------------------- 9. sign and check
step "sign and verify"
codesign --force --sign - "$APP" >/dev/null 2>&1 || die "signing the installer failed"
codesign --verify --deep --strict "$APP" || die "codesign verification failed"
for f in "$APP/Contents/MacOS/TeTaoneInstaller" "$TOOLS"/bin/* "$TOOLS"/lib/* "$RES"/sdl3/lib/*.dylib; do
    if otool -L "$f" 2>/dev/null | grep -qE '/(opt/homebrew|usr/local)/'; then
        die "$(basename "$f") still references Homebrew or /usr/local"
    fi
done

# ---------------------------------------------------------------- 10. publish
step "publish"
mkdir -p "$OUT"
rm -rf "$OUT/$APP_LABEL.app"
ditto "$APP" "$OUT/$APP_LABEL.app"
APP_SIZE="$(du -sh "$OUT/$APP_LABEL.app" | cut -f1)"
log "installer app: $OUT/$APP_LABEL.app ($APP_SIZE)"

if ((MAKE_DMG)); then
    step "disk image"
    bash "$ROOT/installer/make_dmg_background.sh" "$ROOT/docs/images" ||
        die "the disk-image backdrop did not render"
    DMGROOT="$WORK/dmg"
    rm -rf "$DMGROOT"
    mkdir -p "$DMGROOT/.background"
    ditto "$OUT/$APP_LABEL.app" "$DMGROOT/$APP_LABEL.app"
    ln -s /Applications "$DMGROOT/Applications"
    cp "$ROOT/installer/ReadMeFirst.txt" "$DMGROOT/Read me first.txt"
    cp "$ROOT/docs/images/dmg-background.png" "$DMGROOT/.background/dmg-background.png"
    cp "$ROOT/docs/images/dmg-background@2x.png" "$DMGROOT/.background/dmg-background@2x.png"

    # Build a writable image first so Finder can store the icon layout, then compress it.
    RW_DMG="$WORK/TeTaone3000-Installer-rw.dmg"
    rm -f "$RW_DMG"
    hdiutil create -quiet -volname "$APP_LABEL" -srcfolder "$DMGROOT" -ov -format UDRW "$RW_DMG" >/dev/null ||
        die "hdiutil could not create the writable disk image"
    # Attach under /Volumes so Finder sees the real volume name (a custom mount point becomes the name).
    ATTACH_OUT=$(hdiutil attach -readwrite -noverify -noautoopen "$RW_DMG") ||
        die "hdiutil could not attach the writable disk image"
    MOUNT=$(printf '%s\n' "$ATTACH_OUT" | awk -F '\t' '/\/Volumes\// {print $NF; exit}')
    [[ -n "$MOUNT" && -d "$MOUNT" ]] || die "hdiutil did not report a mount point"

    LAYOUT_OK=0
    DISK_NAME="$(basename "$MOUNT")"
    LAYOUT_SCRIPT=$(cat <<EOF
tell application "Finder"
  tell disk "$DISK_NAME"
    open
    set current view of container window to icon view
    set toolbar visible of container window to false
    set statusbar visible of container window to false
    set the bounds of container window to {200, 140, 1120, 650}
    set viewOptions to the icon view options of container window
    set arrangement of viewOptions to not arranged
    set icon size of viewOptions to 128
    set text size of viewOptions to 12
    set background picture of viewOptions to file ".background:dmg-background.png"
    set position of item "$APP_LABEL.app" of container window to {220, 155}
    set position of item "Applications" of container window to {700, 155}
    set position of item "Read me first.txt" of container window to {220, 400}
    update without registering applications
    delay 1
    close
  end tell
end tell
EOF
)
    if command -v osascript >/dev/null 2>&1; then
        # Bound the Finder call: automation permissions or a missing WindowServer must not hang CI.
        osascript -e "$LAYOUT_SCRIPT" >/dev/null 2>&1 &
        OSA_PID=$!
        for _ in $(seq 1 45); do
            kill -0 "$OSA_PID" 2>/dev/null || break
            sleep 1
        done
        if kill -0 "$OSA_PID" 2>/dev/null; then
            kill "$OSA_PID" 2>/dev/null || true
            wait "$OSA_PID" 2>/dev/null || true
            log "Finder layout timed out; building a plain disk image instead"
        elif wait "$OSA_PID"; then
            LAYOUT_OK=1
        else
            log "Finder layout unavailable here; building a plain disk image instead"
        fi
    fi

    sync
    hdiutil detach -quiet "$MOUNT" -force >/dev/null 2>&1 || hdiutil detach "$MOUNT" -force >/dev/null 2>&1 || true
    rm -f "$OUT/$DMG_NAME"
    if ((LAYOUT_OK)); then
        hdiutil convert -quiet "$RW_DMG" -format UDZO -imagekey zlib-level=9 -o "$OUT/$DMG_NAME" >/dev/null ||
            die "hdiutil could not compress the disk image"
    else
        hdiutil create -quiet -volname "$APP_LABEL" -srcfolder "$DMGROOT" -ov -format UDZO "$OUT/$DMG_NAME" >/dev/null ||
            die "hdiutil could not create the disk image"
    fi
    rm -f "$RW_DMG"
    DMG_SIZE="$(du -h "$OUT/$DMG_NAME" | cut -f1)"
    log "disk image: $OUT/$DMG_NAME ($DMG_SIZE)$([[ $LAYOUT_OK == 1 ]] && echo ' with Finder layout' || echo ' without Finder layout')"
fi

printf '\n==> Done: %s (%s)\n' "$OUT/$APP_LABEL.app" "$APP_SIZE"
if ((MAKE_DMG)); then
    printf '          %s (%s)\n' "$OUT/$DMG_NAME" "$DMG_SIZE"
fi
printf '  version   %s\n' "$VERSION"
printf '  shareable yes: source snapshot, tools and licenses only, no game data\n'
