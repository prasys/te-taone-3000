#!/usr/bin/env bash
# Turn the user's own GOG SimCity 3000 Unlimited installer into a self-contained "Te Tāone 3000.app".
#
#   ./tools/package_app.sh --installer ~/Downloads/setup_simcity_3000_unlimited_*.exe [--out ~/Applications]
#                          [--jobs N] [--cache DIR] [--clean] [--force-install]
#
# Stages: prerequisites, .venv, installer check, extraction, catalog + lift + hooks, Release build,
# bundle assembly (SDL3 embedded, game data in Resources), ad-hoc signing, install.
# The extraction and lift are cached under --cache, keyed by the installer SHA-256 and a hash of the
# lift toolchain; the build directory is reused incrementally. Nothing is uploaded or shared.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP_NAME="Te Tāone 3000"
BUNDLE_ID="nz.tetaone.sc3k"
EXE_NAME="TeTaone3000"
# The one release number: CMakeLists.txt reads this line for the app and its dev bundle.
APP_VERSION="0.3.0"
USER_DATA="$HOME/Library/Application Support/Te Taone 3000"

INSTALLER=""
OUT_DIR="$HOME/Applications"
JOBS="$(sysctl -n hw.ncpu 2>/dev/null || echo 8)"
CACHE="$HOME/Library/Caches/te-taone-3000"
CLEAN=0
FORCE_INSTALL=0

die() {
    printf '\nERROR: %s\n' "$*" >&2
    printf '##error %s\n' "$*"
    exit 1
}
log() { printf '[package] %s\n' "$*"; }

usage() {
    sed -n '2,10p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
    cat <<EOF

Options:
  --installer PATH   GOG offline installer (read-only; never modified)
  --out DIR          where to install the app (default: ~/Applications); a staging
                     directory works too, the app is just assembled there
  --jobs N           parallel lift/compile jobs (default: $JOBS)
  --cache DIR        staging/cache root (default: ~/Library/Caches/te-taone-3000)
  --clean            discard this installer's cached extraction, lift and build first
  --force-install    replace an existing app at the destination even if it is not ours

Environment (used by the self-contained installer; Homebrew is not needed then):
  SC3K_TOOLS_DIR     prefix with bin/{cmake,ninja,innoextract} + lib/
  SC3K_SDL3_DIR      SDL3 prefix (lib/libSDL3.0.dylib, lib/cmake/SDL3)
  SC3K_WHEELS_DIR    wheelhouse for packaging/requirements.txt (pip --no-index)
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
    --installer) INSTALLER="${2:-}"; shift 2 ;;
    --installer=*) INSTALLER="${1#*=}"; shift ;;
    --out) OUT_DIR="${2:-}"; shift 2 ;;
    --out=*) OUT_DIR="${1#*=}"; shift ;;
    --jobs | -j) JOBS="${2:-}"; shift 2 ;;
    --jobs=*) JOBS="${1#*=}"; shift ;;
    --cache) CACHE="${2:-}"; shift 2 ;;
    --cache=*) CACHE="${1#*=}"; shift ;;
    --clean) CLEAN=1; shift ;;
    --force-install) FORCE_INSTALL=1; shift ;;
    -h | --help) usage; exit 0 ;;
    *) usage >&2; die "unknown argument: $1" ;;
    esac
done
[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || die "--jobs needs a positive integer (got '$JOBS')"

# ---------------------------------------------------------------- timing
STAGE_NAMES=()
STAGE_SECS=()
STAGE_T0=0
STAGE_CUR=""
STAGE_INDEX=0
STAGE_TOTAL=9
stage() {
    stage_end
    STAGE_CUR="$1"
    STAGE_T0=$SECONDS
    STAGE_INDEX=$((STAGE_INDEX + 1))
    printf '\n==> %s\n' "$1"
    printf '##stage %d/%d %s\n' "$STAGE_INDEX" "$STAGE_TOTAL" "$1"
}
stage_end() {
    if [[ -n "$STAGE_CUR" ]]; then
        STAGE_NAMES+=("$STAGE_CUR")
        STAGE_SECS+=($((SECONDS - STAGE_T0)))
        STAGE_CUR=""
    fi
}

abspath() {
    local p="$1"
    [[ "$p" == "~"* ]] && p="$HOME${p:1}"
    if [[ -d "$p" ]]; then
        (cd "$p" && pwd -P)
    else
        local d
        d="$(cd "$(dirname "$p")" 2>/dev/null && pwd -P)" || return 1
        printf '%s/%s\n' "$d" "$(basename "$p")"
    fi
}

# Refuse locations inside Downloads, the installer's folder, or a tracked part of the repo.
guard_dir() {
    local what="$1" p="$2" dl
    dl="$(abspath "$HOME/Downloads" 2>/dev/null || echo "$HOME/Downloads")"
    [[ "$p" == "/" || "$p" == "$HOME" ]] && die "refusing to use $p as the $what directory"
    [[ "$p" == "$dl" || "$p" == "$dl/"* ]] && die "refusing to write the $what into $dl (Downloads stays read-only)"
    [[ -n "${INSTALLER_DIR:-}" && ("$p" == "$INSTALLER_DIR" || "$p" == "$INSTALLER_DIR/"*) ]] &&
        die "refusing to write the $what next to the installer ($INSTALLER_DIR)"
    if [[ "$p" == "$ROOT" || "$p" == "$ROOT/"* ]] && [[ "$p" != "$ROOT/work" && "$p" != "$ROOT/work/"* ]]; then
        die "refusing to write the $what into the repository ($p); use work/ or a path outside the repo"
    fi
}

# ---------------------------------------------------------------- 1. prerequisites
stage "prerequisites"
[[ "$(uname -s)" == Darwin ]] || die "macOS is required"
[[ "$(uname -m)" == arm64 ]] || die "an Apple Silicon (arm64) Mac is required (Rosetta shells are not supported)"
macos_major="$(sw_vers -productVersion | cut -d. -f1)"
((macos_major >= 15)) || die "macOS 15 or later is required (found $(sw_vers -productVersion))"

need_clt=0
xcode-select -p >/dev/null 2>&1 && xcrun -f clang >/dev/null 2>&1 || need_clt=1
for t in codesign install_name_tool otool ditto; do
    command -v "$t" >/dev/null 2>&1 || need_clt=1
done
[[ -x /usr/libexec/PlistBuddy ]] || die "/usr/libexec/PlistBuddy is missing"

# SC3K_TOOLS_DIR points at the installer's self-contained cmake/ninja/innoextract; Homebrew is then
# not needed (and deliberately not on PATH). Without it the developer's Homebrew toolchain is used.
BUNDLED=0
if [[ -n "${SC3K_TOOLS_DIR:-}" ]]; then
    BUNDLED=1
    [[ -d "$SC3K_TOOLS_DIR/bin" ]] || die "SC3K_TOOLS_DIR=$SC3K_TOOLS_DIR has no bin/ directory"
    export PATH="$SC3K_TOOLS_DIR/bin:$PATH"
fi
BREW_BIN=""
BREW_PREFIX="/opt/homebrew"
if ((!BUNDLED)); then
    BREW_BIN="$(command -v brew || true)"
    [[ -n "$BREW_BIN" ]] && BREW_PREFIX="$("$BREW_BIN" --prefix)"
    export PATH="$BREW_PREFIX/bin:$PATH"
fi
missing=()
for t in cmake ninja innoextract; do command -v "$t" >/dev/null 2>&1 || missing+=("$t"); done
SDL3_PREFIX="${SC3K_SDL3_DIR:-$BREW_PREFIX/opt/sdl3}"
SDL3_DYLIB="$SDL3_PREFIX/lib/libSDL3.0.dylib"
SDL3_CMAKE_DIR="$SDL3_PREFIX/lib/cmake/SDL3"
[[ -f "$SDL3_DYLIB" && -d "$SDL3_CMAKE_DIR" ]] || missing+=(sdl3)

HOST_PY=""
py_cands=(/usr/bin/python3 python3)
((!BUNDLED)) && py_cands=("$BREW_PREFIX/bin/python3" "${py_cands[@]}")
for cand in "${py_cands[@]}"; do
    if command -v "$cand" >/dev/null 2>&1 &&
        "$cand" -c 'import sys, venv; sys.exit(sys.version_info < (3, 9))' >/dev/null 2>&1; then
        HOST_PY="$(command -v "$cand")"
        break
    fi
done
[[ -n "$HOST_PY" ]] || need_clt=1

if ((need_clt)) || ((${#missing[@]})); then
    printf '\nMissing prerequisites:\n' >&2
    ((need_clt)) && printf '  - Xcode Command Line Tools (clang, codesign, python3):  xcode-select --install\n' >&2
    if ((${#missing[@]})); then
        if ((BUNDLED)); then
            printf '  - the bundled build tools are incomplete (%s)\n' "${missing[*]}" >&2
        else
            [[ -z "$BREW_BIN" ]] && printf '  - Homebrew:  see https://brew.sh\n' >&2
            printf '  - Homebrew packages (%s):  brew install %s\n' "${missing[*]}" "${missing[*]}" >&2
        fi
    fi
    if ((BUNDLED)); then
        die "the installer bundle is incomplete; rebuild it with tools/build_installer.sh"
    fi
    printf '\nAll at once:  xcode-select --install; brew install cmake ninja sdl3 innoextract\n' >&2
    exit 1
fi
if xcrun -sdk macosx -f metal >/dev/null 2>&1; then
    log "Metal compiler found: shaders are precompiled into sc3k_shaders.metallib"
else
    log "note: no offline Metal compiler; the app compiles its embedded shaders at launch instead"
fi
log "clang $(xcrun clang --version | sed -n 's/.*clang version \([^ ]*\).*/\1/p' | head -1), $(cmake --version | head -1), ninja $(ninja --version), $(innoextract --version 2>/dev/null | head -1)"
log "SDL3 $SDL3_DYLIB, python $("$HOST_PY" -V 2>&1) ($HOST_PY)"

# ---------------------------------------------------------------- 2. python venv
stage "python venv"
VENV="$ROOT/.venv"
REQ="$ROOT/packaging/requirements.txt"
req_sha="$(shasum -a 256 "$REQ" | cut -d' ' -f1)"
if [[ ! -x "$VENV/bin/python" || "$(cat "$VENV/.sc3k-requirements" 2>/dev/null)" != "$req_sha" ]] ||
    ! "$VENV/bin/python" -c 'import pefile, capstone' >/dev/null 2>&1; then
    log "creating $VENV ($("$HOST_PY" -V 2>&1))"
    rm -rf "$VENV"
    "$HOST_PY" -m venv "$VENV"
    if [[ -n "${SC3K_WHEELS_DIR:-}" ]]; then
        log "installing wheels offline from $SC3K_WHEELS_DIR"
        "$VENV/bin/python" -m pip install --quiet --disable-pip-version-check \
            --no-index --find-links "$SC3K_WHEELS_DIR" -r "$REQ" ||
            die "pip could not install $REQ from $SC3K_WHEELS_DIR (wheels are missing or for another Python)"
    else
        "$VENV/bin/python" -m pip install --quiet --disable-pip-version-check -r "$REQ" ||
            die "pip could not install $REQ (network needed once)"
    fi
    printf '%s\n' "$req_sha" >"$VENV/.sc3k-requirements"
else
    log "reusing $VENV"
fi
PY="$VENV/bin/python"
log "$("$PY" -c 'import pefile, capstone, sys; print("pefile %s, capstone %s, python %s" % (pefile.__version__, capstone.__version__, sys.version.split()[0]))')"

# ---------------------------------------------------------------- 3. installer
stage "installer check"
if [[ -z "$INSTALLER" ]]; then
    found=()
    for f in "$HOME"/Downloads/setup_simcity_3000_unlimited_*.exe; do [[ -f "$f" ]] && found+=("$f"); done
    ((${#found[@]})) || die "pass --installer <GOG setup_simcity_3000_unlimited_*.exe>"
    INSTALLER="${found[0]}"
    log "no --installer given; using $INSTALLER"
fi
INSTALLER="$(abspath "$INSTALLER")" || die "installer not found: $INSTALLER"
[[ -f "$INSTALLER" && -r "$INSTALLER" ]] || die "installer not found or unreadable: $INSTALLER"
INSTALLER_DIR="$(dirname "$INSTALLER")"
[[ "$(head -c 2 "$INSTALLER")" == MZ ]] || die "$INSTALLER is not a Windows installer (.exe)"
inst_size="$(stat -f %z "$INSTALLER")"
log "hashing $(basename "$INSTALLER") ($((inst_size / 1048576)) MB, read-only)"
INST_SHA="$(shasum -a 256 "$INSTALLER" | cut -d' ' -f1)"
if grep -q "^$INST_SHA " "$ROOT/packaging/known_installers.sha256"; then
    log "installer SHA-256 $INST_SHA: known GOG 2.0.949(a) build"
else
    log "warning: installer SHA-256 $INST_SHA is not in packaging/known_installers.sha256;"
    log "         continuing, the extracted SC3U.exe hash decides"
fi

OUT_DIR="$(abspath "$OUT_DIR" 2>/dev/null || { mkdir -p "$OUT_DIR" && abspath "$OUT_DIR"; })"
CACHE="$(abspath "$CACHE" 2>/dev/null || { mkdir -p "$CACHE" && abspath "$CACHE"; })"
guard_dir "cache" "$CACHE"
mkdir -p "$CACHE"
guard_dir "app" "$OUT_DIR"

KEY_DIR="$CACHE/${INST_SHA:0:16}"
if ((CLEAN)) && [[ -d "$KEY_DIR" ]]; then
    log "--clean: removing $KEY_DIR"
    rm -rf "$KEY_DIR"
fi
mkdir -p "$KEY_DIR"
GAME="$KEY_DIR/game"

# ---------------------------------------------------------------- 4. extraction
stage "extract game"
EXE_SHA="$(sed -n 's/^EXPECTED_EXE_SHA256 = "\([0-9a-f]*\)"$/\1/p' "$ROOT/tools/setup_game.py")"
[[ ${#EXE_SHA} -eq 64 ]] || die "cannot read EXPECTED_EXE_SHA256 from tools/setup_game.py"
if [[ "$(cat "$GAME/.sc3k-extract.ok" 2>/dev/null)" == "$INST_SHA $EXE_SHA" ]] &&
    "$PY" "$ROOT/packaging/verify_game.py" "$GAME"; then
    log "reusing verified extraction in $GAME"
else
    rm -rf "$GAME"
    listing="$(innoextract --list -s "$INSTALLER" 2>/dev/null)" || die "innoextract cannot read $INSTALLER"
    grep -qix 'Apps/SC3U\.exe' <<<"$listing" ||
        die "$INSTALLER does not contain Apps/SC3U.exe (not a SimCity 3000 Unlimited GOG installer?)"
    "$PY" "$ROOT/tools/setup_game.py" --installer "$INSTALLER" --out "$GAME" --force ||
        die "extraction failed (see above)"
    "$PY" "$ROOT/packaging/verify_game.py" "$GAME" || die "the extracted game is not GOG 2.0.949(a)"
    printf '%s %s\n' "$INST_SHA" "$EXE_SHA" >"$GAME/.sc3k-extract.ok"
fi

# ---------------------------------------------------------------- 5. lift
stage "catalog + lift + hooks"
# The lift depends only on the game binaries and the lifter, so key it on their content, not the commit.
COMMIT="$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo nogit)"
DIRTY=""
[[ -n "$(git -C "$ROOT" status --porcelain --untracked-files=no 2>/dev/null)" ]] && DIRTY="+dirty"
LIFT_KEY="$(
    {
        printf '%s %s\n' "$INST_SHA" "$req_sha"
        "$PY" -V 2>&1
        cd "$ROOT" && find tools/run_catalog.py tools/run_lift.py tools/sc3k_hooks.py third_party/pcrecomp/tools \
            -name '*.py' -type f | LC_ALL=C sort | xargs shasum -a 256
    } | shasum -a 256 | cut -c1-12
)"
LIFT="$KEY_DIR/lift-$LIFT_KEY"
if [[ -f "$LIFT/.sc3k-lift.ok" ]] && "$PY" "$ROOT/tools/sc3k_hooks.py" --out "$LIFT" --verify; then
    log "reusing verified lift $LIFT"
else
    for old in "$KEY_DIR"/lift-*; do [[ -d "$old" && "$old" != "$LIFT" ]] && rm -rf "$old"; done
    rm -rf "$LIFT"
    mkdir -p "$LIFT"
    t=$SECONDS
    "$PY" "$ROOT/tools/run_catalog.py" --game "$GAME/Apps" --out "$LIFT" --jobs "$JOBS" || die "catalog failed"
    log "catalog: $((SECONDS - t)) s"
    t=$SECONDS
    "$PY" "$ROOT/tools/run_lift.py" --out "$LIFT" --jobs "$JOBS" || die "lift failed (errors, unimplemented game instructions or a hook mismatch)"
    log "lift + hooks: $((SECONDS - t)) s"
    "$PY" "$ROOT/tools/sc3k_hooks.py" --out "$LIFT" --verify || die "post-lift hooks are not all applied (fail-closed)"
    [[ -f "$LIFT/modules_manifest.tsv" && -f "$LIFT/lifted_sources.cmake" ]] || die "lift produced no manifest"
    printf '%s %s%s\n' "$LIFT_KEY" "$COMMIT" "$DIRTY" >"$LIFT/.sc3k-lift.ok"
fi
nmods="$(grep -c . "$LIFT/modules_manifest.tsv")"
[[ "$nmods" -eq 31 ]] || die "expected 31 lifted modules in the manifest, found $nmods"

# ---------------------------------------------------------------- 6. build
stage "release build"
BUILD="$KEY_DIR/build"
if [[ -f "$BUILD/CMakeCache.txt" ]]; then
    cached_src="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$BUILD/CMakeCache.txt")"
    if [[ -n "$cached_src" && "$cached_src" != "$ROOT" ]]; then
        log "cached build belongs to $cached_src; configuring a fresh build"
        rm -rf "$BUILD"
    fi
fi
cmake -S "$ROOT" -B "$BUILD" -G Ninja -Wno-dev \
    -DCMAKE_BUILD_TYPE=Release \
    -DHOMEBREW_PREFIX="$BREW_PREFIX" \
    -DSDL3_DIR="$SDL3_CMAKE_DIR" \
    -DCMAKE_PREFIX_PATH="$SDL3_PREFIX" \
    -DSC3K_LIFTED_DIR="$LIFT" \
    -DSC3K_BUILD_SELFTESTS=OFF >"$KEY_DIR/cmake-configure.log" 2>&1 ||
    { tail -40 "$KEY_DIR/cmake-configure.log" >&2; die "cmake configure failed (log: $KEY_DIR/cmake-configure.log)"; }
cmake --build "$BUILD" --target TeTaone3000 --parallel "$JOBS" || die "build failed"
BUILT_APP="$BUILD/TeTaone3000.app"
[[ -x "$BUILT_APP/Contents/MacOS/$EXE_NAME" ]] || die "build produced no $BUILT_APP"

# ---------------------------------------------------------------- 7. assemble
stage "assemble bundle"
STAGE_ROOT="$KEY_DIR/stage"
APP="$STAGE_ROOT/$APP_NAME.app"
rm -rf "$STAGE_ROOT"
mkdir -p "$STAGE_ROOT"
ditto "$BUILT_APP" "$APP"
BIN="$APP/Contents/MacOS/$EXE_NAME"
RES="$APP/Contents/Resources"
FW="$APP/Contents/Frameworks"

mkdir -p "$FW"
cp -L "$SDL3_DYLIB" "$FW/libSDL3.0.dylib"
chmod 755 "$FW/libSDL3.0.dylib"
install_name_tool -id "@rpath/libSDL3.0.dylib" "$FW/libSDL3.0.dylib" 2>/dev/null
while read -r dep; do
    install_name_tool -change "$dep" "@rpath/libSDL3.0.dylib" "$BIN" 2>/dev/null
done < <(otool -L "$BIN" | awk 'NR > 1 && $1 ~ /libSDL3/ && $1 !~ /^@rpath/ {print $1}')
has_fw_rpath=0
while read -r rp; do
    case "$rp" in
    @executable_path/../Frameworks) has_fw_rpath=1 ;;
    @*) ;;
    *) install_name_tool -delete_rpath "$rp" "$BIN" 2>/dev/null ;;
    esac
done < <(otool -l "$BIN" | sed -n 's/^ *path \(.*\) (offset [0-9]*)$/\1/p')
((has_fw_rpath)) || install_name_tool -add_rpath "@executable_path/../Frameworks" "$BIN" 2>/dev/null
for f in "$BIN" "$FW/libSDL3.0.dylib"; do
    bad="$(otool -L "$f" | awk 'NR > 1 {print $1}' | grep -Ev '^(/usr/lib/|/System/Library/|@rpath/)' || true)"
    [[ -z "$bad" ]] || die "$(basename "$f") still links non-system libraries: $bad"
done
rpaths="$(otool -l "$BIN" | grep -A2 LC_RPATH || true)"
[[ "$rpaths" != *"$BREW_PREFIX"* ]] || die "a Homebrew rpath is left in $BIN"

cp "$LIFT/modules_manifest.tsv" "$RES/modules_manifest.tsv"
ditto "$LIFT/pe" "$RES/pe"
mkdir -p "$RES/game"
# Installer-only payload (redistributables, setup UI, GOG metadata) stays out of the bundle.
for entry in "$GAME"/* "$GAME"/.[!.]*; do
    [[ -e "$entry" ]] || continue
    name="$(basename "$entry")"
    case "$name" in
    __redist | tmp | commonappdata | language_setup.* | goggame-* | .sc3k-*) continue ;;
    esac
    ditto "$entry" "$RES/game/$name"
done
"$PY" "$ROOT/packaging/verify_game.py" "$RES/game" >/dev/null || die "the bundled game data does not verify"

PLIST="$APP/Contents/Info.plist"
pl() { /usr/libexec/PlistBuddy -c "$1" "$PLIST" >/dev/null 2>&1; }
plset() { pl "Set :$1 \"$3\"" || pl "Add :$1 $2 \"$3\""; }
plset CFBundleName string "$APP_NAME"
plset CFBundleDisplayName string "$APP_NAME"
plset CFBundleIdentifier string "$BUNDLE_ID"
plset CFBundleExecutable string "$EXE_NAME"
plset CFBundleIconFile string "TeTaone3000.icns"
plset CFBundleShortVersionString string "$APP_VERSION"
plset CFBundleVersion string "$APP_VERSION"
plset CFBundleLongVersionString string "$APP_VERSION (${COMMIT}${DIRTY})"
plset CFBundleGetInfoString string "$APP_NAME $APP_VERSION (${COMMIT}${DIRTY})"
plset LSMinimumSystemVersion string "15.0"
plset LSApplicationCategoryType string "public.app-category.simulation-games"
plset NSHighResolutionCapable bool true
pl "Delete :LSArchitecturePriority" || true
pl "Add :LSArchitecturePriority array"
pl "Add :LSArchitecturePriority:0 string arm64"
plset NSHumanReadableCopyright string "Built locally from your own GOG copy. For this Mac only. Do not distribute."
# Double-clicking a city (or terrain, scenario, building) in Finder hands it to the app, which installs it.
pl "Delete :CFBundleDocumentTypes" || true
pl "Delete :UTExportedTypeDeclarations" || true
pl "Add :CFBundleDocumentTypes array"
pl "Add :UTExportedTypeDeclarations array"
doc_i=0
while IFS='|' read -r doc_ext doc_id doc_name; do
    d=":CFBundleDocumentTypes:$doc_i" u=":UTExportedTypeDeclarations:$doc_i"
    pl "Add $d dict"
    pl "Add $d:CFBundleTypeName string \"$doc_name\""
    pl "Add $d:CFBundleTypeRole string Viewer"
    pl "Add $d:LSHandlerRank string Owner"
    pl "Add $d:CFBundleTypeIconFile string TeTaone3000.icns"
    pl "Add $d:LSItemContentTypes array"
    pl "Add $d:LSItemContentTypes:0 string $BUNDLE_ID.$doc_id"
    pl "Add $u dict"
    pl "Add $u:UTTypeIdentifier string $BUNDLE_ID.$doc_id"
    pl "Add $u:UTTypeDescription string \"$doc_name\""
    pl "Add $u:UTTypeConformsTo array"
    pl "Add $u:UTTypeConformsTo:0 string public.data"
    pl "Add $u:UTTypeTagSpecification dict"
    pl "Add $u:UTTypeTagSpecification:public.filename-extension array"
    pl "Add $u:UTTypeTagSpecification:public.filename-extension:0 string $doc_ext"
    doc_i=$((doc_i + 1))
done <<'DOCS'
sc3|city|SimCity 3000 City
sct|terrain|SimCity 3000 Terrain
st3|starter-town|SimCity 3000 Starter Town
snr|scenario|SimCity 3000 Scenario
bld|building|SimCity 3000 Building
DOCS
plutil -lint "$PLIST" >/dev/null || die "Info.plist is invalid"
for need in "$RES/TeTaone3000.icns" "$RES/modules_manifest.tsv"; do
    [[ -f "$need" ]] || die "bundle is missing $need"
done
[[ -f "$RES/sc3k_shaders.metallib" ]] || log "note: no sc3k_shaders.metallib in the bundle (runtime shader compile)"

# ---------------------------------------------------------------- 8. sign
stage "codesign"
xattr -cr "$APP" 2>/dev/null || true
codesign --force --sign - "$FW/libSDL3.0.dylib"
codesign --force --deep --sign - "$APP"
codesign --verify --deep --strict "$APP" || die "codesign verification failed"

# ---------------------------------------------------------------- 9. install
stage "install"
mkdir -p "$OUT_DIR"
DEST="$OUT_DIR/$APP_NAME.app"
if [[ -e "$DEST" ]]; then
    old_id="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$DEST/Contents/Info.plist" 2>/dev/null || true)"
    if [[ "$old_id" != "$BUNDLE_ID" ]] && ((!FORCE_INSTALL)); then
        die "$DEST exists and is not a Te Tāone 3000 build (bundle id '$old_id'); pass --force-install to replace it"
    fi
fi
TMP_DEST="$OUT_DIR/.$APP_NAME.app.installing"
rm -rf "$TMP_DEST"
ditto "$APP" "$TMP_DEST"
rm -rf "$DEST"
mv "$TMP_DEST" "$DEST"
rm -rf "$STAGE_ROOT"
mkdir -p "$USER_DATA"
"$ROOT/tools/register_bundle.sh" "$DEST"
stage_end

# ---------------------------------------------------------------- summary
app_size="$(du -sh "$DEST" | cut -f1)"
printf '\n==> Done: %s (%s)\n' "$DEST" "$app_size"
printf '  version     %s (%s%s)\n' "$APP_VERSION" "$COMMIT" "$DIRTY"
printf '  installer   %s  sha256 %s\n' "$(basename "$INSTALLER")" "$INST_SHA"
printf '  SC3U.exe    sha256 %s (GOG 2.0.949(a))\n' "$EXE_SHA"
printf '  lift cache  %s\n' "$LIFT"
printf '  saves/ini   %s\n' "$USER_DATA"
printf '  stages     '
for i in "${!STAGE_NAMES[@]}"; do printf ' %s %ss;' "${STAGE_NAMES[$i]}" "${STAGE_SECS[$i]}"; done
printf '\n\n'
printf '##done %s\n' "$DEST"
cat <<EOF
This app contains code translated from, and data copied out of, YOUR copy of SimCity 3000 Unlimited.
It is for this Mac only: do not share, upload or redistribute it. Delete the cache with
  rm -rf '$CACHE'
when you no longer want to rebuild quickly.

  open '$DEST'
EOF
