#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

find_llvm_tool() {
    local name="$1"
    if [[ -x "/opt/homebrew/opt/llvm/bin/$name" ]]; then
        printf '%s\n' "/opt/homebrew/opt/llvm/bin/$name"
        return 0
    fi
    if command -v "$name" >/dev/null 2>&1; then
        command -v "$name"
        return 0
    fi
    return 1
}

MODE="check"
RUN_TIDY=0
STRICT_COMMENTS=0
BUILD_DIR="work/build"
SCAN_ALL=0
TARGETS=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        --check) MODE="check"; shift ;;
        --fix) MODE="fix"; shift ;;
        --tidy) RUN_TIDY=1; shift ;;
        --strict-comments) STRICT_COMMENTS=1; shift ;;
        --build-dir) BUILD_DIR="$2"; shift 2 ;;
        --build-dir=*) BUILD_DIR="${1#*=}"; shift ;;
        --all) SCAN_ALL=1; shift ;;
        -h|--help)
            cat <<'EOF'
Usage: tools/lint_cpp.sh [--check|--fix] [--tidy] [--strict-comments] [--build-dir DIR] [--all | FILE...]
EOF
            exit 0
            ;;
        --) shift; TARGETS+=("$@"); break ;;
        -*) echo "lint_cpp.sh: unknown flag: $1" >&2; exit 2 ;;
        *) TARGETS+=("$1"); shift ;;
    esac
done

if [[ $SCAN_ALL -eq 1 || ${#TARGETS[@]} -eq 0 ]]; then
    for dir in src tools; do
        [[ -d "$dir" ]] || continue
        while IFS= read -r f; do
            TARGETS+=("$f")
        done < <(find "$dir" \( -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.h' -o -name '*.hpp' -o -name '*.m' -o -name '*.mm' \) | sort)
    done
fi

STATUS=0

# 1. Hard architecture guard: zero Vulkan, MoltenVK, DXVK, or SDL2 in first-party source/CMake
if python3 - "$ROOT" <<'PY'
import pathlib, re, sys

root = pathlib.Path(sys.argv[1])
hits = []

c_exts = {".c", ".cc", ".cpp", ".h", ".hpp", ".m", ".mm"}
inc_re = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]')
forbidden_inc = re.compile(r'(vulkan|MoltenVK|dxvk|SDL2/SDL\.h)', re.I)

for base in ("src", "tools"):
    p = root / base
    if not p.exists():
        continue
    for f in sorted(p.rglob("*")):
        if f.suffix not in c_exts or not f.is_file():
            continue
        for ln, line in enumerate(f.read_text(errors="replace").splitlines(), 1):
            m = inc_re.match(line)
            if m and forbidden_inc.search(m.group(1)):
                hits.append(f"{f.relative_to(root)}:{ln}: forbidden include {m.group(1)}")

cmake_re = re.compile(r'(find_package|target_link_libraries|find_library|pkg_check_modules|-l|-framework)', re.I)
forbidden_cmake = re.compile(r'(MoltenVK|libvulkan|vulkan|VK_ICD|dxvk|\bSDL2\b)', re.I)
cmake_files = []
if (root / "CMakeLists.txt").is_file():
    cmake_files.append(root / "CMakeLists.txt")
if (root / "src").is_dir():
    cmake_files.extend(sorted((root / "src").rglob("CMakeLists.txt")))

for cm in cmake_files:
    for ln, raw in enumerate(cm.read_text(errors="replace").splitlines(), 1):
        line = raw.split("#", 1)[0]
        if cmake_re.search(line) and forbidden_cmake.search(line):
            hits.append(f"{cm.relative_to(root)}:{ln}: forbidden CMake dep: {line.strip()}")

if hits:
    print("\n".join(hits), file=sys.stderr)
    sys.exit(1)
PY
then
    echo "[lint] architecture guard: OK (zero Vulkan/MoltenVK/DXVK/SDL2)"
else
    echo "[lint] architecture guard: FAILED" >&2
    STATUS=1
fi

# 2. Formatting check / fix
FMT_TARGETS=()
if [[ ${#TARGETS[@]} -gt 0 ]]; then
    for f in "${TARGETS[@]}"; do
        [[ -f "$f" ]] && FMT_TARGETS+=("$f")
    done
fi

if [[ ${#FMT_TARGETS[@]} -gt 0 ]]; then
    CLANG_FORMAT="$(find_llvm_tool clang-format || true)"
    if [[ -z "$CLANG_FORMAT" ]]; then
        echo "lint_cpp.sh: clang-format not found" >&2
        exit 1
    fi
    if [[ "$MODE" == "fix" ]]; then
        "$CLANG_FORMAT" -i "${FMT_TARGETS[@]}"
        echo "[lint] clang-format -i: updated ${#FMT_TARGETS[@]} file(s)"
    else
        if "$CLANG_FORMAT" --dry-run --Werror "${FMT_TARGETS[@]}"; then
            echo "[lint] clang-format --check: OK (${#FMT_TARGETS[@]} file(s))"
        else
            echo "[lint] clang-format --check: FAILED" >&2
            STATUS=1
        fi
    fi
else
    echo "[lint] clang-format --check: OK (0 C/C++ files)"
fi

# 3. Strict comment bloat check (--strict-comments)
if [[ $STRICT_COMMENTS -eq 1 && ${#FMT_TARGETS[@]} -gt 0 ]]; then
    if python3 - "${FMT_TARGETS[@]}" <<'PY'
import re, sys

fails = []
for path in sys.argv[1:]:
    text = open(path, encoding="utf-8", errors="replace").read()
    lines = text.splitlines()
    comment_lines = 0
    code_lines = 0
    consec_comment = 0
    max_consec = 0
    in_block = False

    for ln, raw in enumerate(lines, 1):
        s = raw.strip()
        if not s:
            consec_comment = 0
            continue
        is_c = False
        if in_block:
            is_c = True
            if "*/" in s:
                in_block = False
        elif s.startswith("//"):
            is_c = True
        elif s.startswith("/*"):
            is_c = True
            if "*/" not in s[2:]:
                in_block = True
        if is_c:
            comment_lines += 1
            if not s.startswith("/*") and not s.endswith("*/"):
                consec_comment += 1
            elif s.startswith("//"):
                consec_comment += 1
            else:
                consec_comment = 0
            if re.search(r'\b(TODO|FIXME)\b', raw):
                fails.append(f"{path}:{ln}: leftover TODO/FIXME comment")
        else:
            code_lines += 1
            consec_comment = 0
            if "/*" in s and "*/" not in s.split("/*", 1)[1]:
                in_block = True
        if consec_comment > max_consec:
            max_consec = consec_comment

    total_non_empty = comment_lines + code_lines
    ratio = (comment_lines / total_non_empty) if total_non_empty else 0.0
    if max_consec >= 6:
        fails.append(f"{path}: block of {max_consec} consecutive comment lines (>= 6)")
    if total_non_empty >= 20 and ratio > 0.35:
        fails.append(f"{path}: comment ratio {ratio:.0%} exceeds 35% ({comment_lines}/{total_non_empty})")

if fails:
    print("\n".join(fails), file=sys.stderr)
    sys.exit(1)
PY
    then
        echo "[lint] strict-comments: OK (${#FMT_TARGETS[@]} file(s))"
    else
        echo "[lint] strict-comments: FAILED" >&2
        STATUS=1
    fi
fi

# 4. clang-tidy (--tidy)
if [[ $RUN_TIDY -eq 1 && ${#FMT_TARGETS[@]} -gt 0 ]]; then
    CLANG_TIDY="$(find_llvm_tool clang-tidy || true)"
    if [[ -z "$CLANG_TIDY" ]]; then
        echo "[lint] clang-tidy not found" >&2
        STATUS=1
    elif [[ ! -f "$BUILD_DIR/compile_commands.json" ]]; then
        echo "[lint] clang-tidy: FAILED ($BUILD_DIR/compile_commands.json missing; configure with CMake first)" >&2
        STATUS=1
    else
        TIDY_FILES=()
        TIDY_WANTED=0
        while IFS=$'\t' read -r verdict f; do
            case "$verdict" in
                tidy) TIDY_FILES+=("$f"); TIDY_WANTED=$((TIDY_WANTED + 1)) ;;
                objc) echo "[lint] note: skipping ObjC/ObjC++ $f in clang-tidy" ;;
                missing)
                    echo "[lint] note: $f not in $BUILD_DIR/compile_commands.json; skipping tidy"
                    case "$(basename "$f")" in
                        selftest_multidll.c|selftest_config.c) ;;
                        *) TIDY_WANTED=$((TIDY_WANTED + 1)) ;;
                    esac
                    ;;
            esac
        done < <(python3 - "$BUILD_DIR/compile_commands.json" "${FMT_TARGETS[@]}" <<'PY'
import json, os, sys

db = json.load(open(sys.argv[1]))
known = set()
for e in db:
    f = e["file"]
    known.add(os.path.realpath(f if os.path.isabs(f) else os.path.join(e.get("directory", ""), f)))
for f in sys.argv[2:]:
    ext = os.path.splitext(f)[1]
    if ext in (".m", ".mm"):
        print(f"objc\t{f}")
    elif ext in (".c", ".cc", ".cpp"):
        print(f"{'tidy' if os.path.realpath(f) in known else 'missing'}\t{f}")
PY
        )
        if [[ ${#TIDY_FILES[@]} -gt 0 ]]; then
            if "$CLANG_TIDY" -p "$BUILD_DIR" --quiet --warnings-as-errors='*' "${TIDY_FILES[@]}"; then
                echo "[lint] clang-tidy: OK (${#TIDY_FILES[@]} file(s))"
            else
                echo "[lint] clang-tidy: FAILED" >&2
                STATUS=1
            fi
        elif [[ $TIDY_WANTED -gt 0 ]]; then
            echo "[lint] clang-tidy: FAILED (no requested C/C++ file is in $BUILD_DIR/compile_commands.json)" >&2
            STATUS=1
        fi
    fi
fi

exit "$STATUS"
