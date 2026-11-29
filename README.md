# Te Tāone 3000 (`te-taone-3000`)

Native Apple Silicon (`arm64` macOS + **Metal** + **SDL3**) static recompilation of **SimCity 3000 Unlimited (GOG `2.0.949(a)`)**.

- **100% Native Metal & SDL3:** 2D DirectDraw/GDI guest-memory surface HLE uploading dirty rects to `Metal.framework` (`CAMetalLayer`), native `.cur` cursors, and SDL3 CoreAudio DirectSound mixing (`GZSOUNDD.DLL` + `AUDIO.DLL`). **Zero Vulkan, zero MoltenVK, zero DXVK, zero Wine, zero Rosetta 2, zero SDL2.**
- **Multi-DLL `pcrecomp` + `win32hle` Architecture:** 31 lifted PE32 runtime modules (`SC3U.exe` + GZCOM director DLLs + `MSVCRT.DLL`), with `MSVCP60.DLL`/`MSVCIRT.DLL`/`UV.DLL` served by HLE, packed into a dense **9.7 MB** virtual address span (`0x00400000–0x00DA7000`) for O(1) indirect dispatch.
- **No Copyrighted Material Checked In:** Bring your own local GOG installer under gitignored `work/`. Nothing from EA/Maxis or lifted C output is ever committed.
- **License:** First-party Te Tāone 3000 code is GNU GPLv3 ([`LICENSE`](LICENSE), `GPL-3.0-or-later`); vendored `third_party/pcrecomp/` stays MIT. See [THIRD_PARTY.md](THIRD_PARTY.md).

## Current Status

- **Phase 0 (Complete):** Full 36-binary census, `dxwrapper` & `sc3kre` audits, and a 4-module smoke-lift. See [docs/EXPLORATION.md](docs/EXPLORATION.md).
- **Phase 1–2 (Main Menu reached):** `31` modules lifted into a dense `0x00400000–0x00DA7000` span (`95,952` entries, `98.923%` `.text`, `0` lift errors, `291/291` `arm64` compiles, `388/388` difftest), `338/338` system imports resolved, and the game boots natively to its Main Menu at `1024x768` and in Potato Mode at `800x600`. See [docs/ANALYSIS.md](docs/ANALYSIS.md).
- **Phase 3 (Graphics, Text, Camera, Big Cities & QoL):** dedicated triple-buffered Metal GPU thread, GPU `.fbf` HiDPI text, Modern Camera, native macOS menu bar / Settings / Spaces fullscreen, and `512–1024` Big Cities plus simulation QoL through `132` fail-closed post-lift hooks. See [Phase 3 Features & Controls](#phase-3-features--controls).

## Phase 3 Features & Controls

- **Presenter:** a dedicated GPU thread (`sc3k-gpu`) presents from a mailbox triple buffer through a 3-slot `dispatch_semaphore_t` ring; `--no-gpu-thread` presents from the main loop instead.
- **Scaling (`SC3K_SCALE_MODE`, menu bar or Settings):** `sharp` (default: Sharp-Bilinear + CAS), `integer`, `nearest`, `linear`, `metalfx` (`MTLFXSpatialScaler`).
- **MetalFX UI split:** the scaler reconstructs the city view; the right tool panel, minimap, status bar, and tracked glyph rectangles composite from the original frame with nearest sampling. The retail 1024×768 HUD anchors scale with the guest surface, not the drawable size.
- **MetalFX fallback:** `SC3K_METALFX_UI=nearest` bypasses the scaler for the whole frame and uses nearest sampling, keeping baked text crisp at the cost of MetalFX city upscaling.
- **Text:** the game's `.fbf` glyphs are re-rendered by an instanced Metal glyph pass at drawable resolution (`--no-gpu-glyphs` to disable). With `glyph_mode = vector` (default; `SC3K_GLYPH_MODE=bitmap` or the Settings checkbox switch it live), each glyph is redrawn from a matched system vector face fitted to the bitmap's ink box, and the scaled bitmap ink under it is erased. The layer is tagged `kCGColorSpaceSRGB` so ColorSync maps output to the display.
- **Fullscreen:** native Spaces fullscreen with `Cmd+Return`, `Alt+Return`, or `F11` (no display mode switch).
- **Settings:** native macOS menu bar and a `Cmd+,` Settings panel; changes apply live and persist to `sc3k_native_settings.ini` in the user dir.
- **Game resolution:** choose a startup size in Settings (common presets, Match display, or custom dimensions); it persists as `start_w` / `start_h` and takes effect after restarting. `SC3K_START_W` and `SC3K_START_H` set the same values.
- **Smooth ticker:** toggle ticker smoothing live in Settings or set `SC3K_TICKER_SMOOTH=1`.
- **Modern Camera (clean-room):** `W`/`A`/`S`/`D` pan, `Q`/`E` rotate, middle-mouse (`M3`) drag, smooth wheel / trackpad zoom. Disabled while an edit box has focus so typing stays typing; every held key, the `M3` drag, and the wheel fraction are released on focus loss, minimise, or hide.
- **Big Cities & QoL:** `512`–`1024` maps, simulation-while-scrolling, clock rate, no-churn, disaster scan bounds, per-vehicle siren state, land-value fixes, sprite loader controls, highway speed, and optional no-pause windows, applied by `tools/sc3k_hooks.py` (`132` fail-closed hooks in `26` lifted shards; `run_lift.py` applies them, `--verify` refuses a partial set). Sprite loader defaults are 40 buildings per wake and 1000 µs sleep; highway speed defaults to 1.5×; no-pause defaults off.
- **New simulation tuning:** `[mods] spr_budget = 40` (0–200; 0 restores stock), `spr_sleep_us = 1000` (0–20000; 0 restores stock), `hwy_speed = 1.5` (0.25–4), and `sim_nopause = 0` in `sc3k_native_settings.ini`; override with `SC3K_SPR_BUDGET`, `SC3K_SPR_SLEEP_US`, `SC3K_HWY_SPEED`, and `SC3K_NOPAUSE`. The Settings panel has live controls. Query keeps its stock pause because the query window holds the city lock.
- **App icon:** `assets/TeTaone3000.icns` (original artwork), rebuilt from a PNG with `bash tools/make_icns.sh <input.png> assets/TeTaone3000.icns`.

## Prerequisites

- Apple Silicon Mac (`arm64`) running macOS 15+ with Xcode / Command Line Tools (`Metal.framework`, `MetalFX.framework`, `Cocoa.framework`, `CoreAudio.framework`, `QuartzCore.framework`)
- Homebrew packages: `cmake`, `ninja`, `sdl3`, `ffmpeg`, `innoextract`, `pkg-config`, `llvm` (for `clang-format` / `clang-tidy`)
- Python 3 venv with `pefile`, `capstone`, and `unicorn`

## Build

```sh
python3 tools/setup_game.py --installer <your GOG installer>   # extract into work/game/
python3 tools/run_lift.py            # lift the 31 modules into work/lifted/
python3 tools/verify_lift.py         # arm64 compile + Unicorn difftest
cmake -S . -B work/build -G Ninja
cmake --build work/build
```

## Run

```sh
# Windowed
SC3K_GAME_DIR="$PWD/work/game" SC3K_USER_DIR="$PWD/work/user" \
  ./work/build/TeTaone3000.app/Contents/MacOS/TeTaone3000

# Potato Mode (800x600 @ 45 FPS)
SC3K_POTATO=1 SC3K_GAME_DIR="$PWD/work/game" SC3K_USER_DIR="$PWD/work/user" \
  ./work/build/TeTaone3000.app/Contents/MacOS/TeTaone3000

# Headless frame capture (macOS has no GNU timeout: bound with a background PID)
SC3K_HEADLESS=1 SC3K_DUMP_FRAMES="1,2" SC3K_DUMP_DIR="$PWD/work/user/frames" \
  SC3K_GAME_DIR="$PWD/work/game" SC3K_USER_DIR="$PWD/work/user" \
  ./work/build/TeTaone3000.app/Contents/MacOS/TeTaone3000 >work/user/run.log 2>&1 &
PID=$!; sleep 10; kill -TERM $PID; sleep 1; kill -KILL $PID 2>/dev/null
python3 tools/inspect_frames.py --fail-blank work/user/frames/
python3 tools/ppm_to_png.py --grid work/user/frames/sheet.png work/user/frames/*.ppm
```

## Tests

```sh
bash src/runtime/test_config.sh
bash src/runtime/test_multidll.sh
bash src/runtime/test_mods.sh          # engine mods, GPU glyphs, Modern Camera; verifies + compiles hooked shards
bash src/host/test_host.sh
MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_ERROR_MODE=assert bash src/metal/test_metal.sh
HLE_MEM_BASE=0x100000000000ull bash third_party/pcrecomp/runtime/win32hle/build_selftests.sh
```

## Verification & Hygiene Gates

```sh
# Architecture guard, clang-format, lean comments, and clang-tidy (zero warnings)
bash tools/lint_cpp.sh --check --strict-comments --tidy --build-dir work/build --all

# Linkage: must list no SDL2, Vulkan, MoltenVK, or DXVK
otool -L work/build/TeTaone3000.app/Contents/MacOS/TeTaone3000

# IP / asset hygiene audit (must report CLEAN before every commit)
python3 third_party/pcrecomp/tools/audit_repo.py .

# Every engine hook applied to work/lifted/
python3 tools/sc3k_hooks.py --verify
```

## Documentation & Skills

- [AGENTS.md](AGENTS.md) — hard architectural rules, local paths, runtime knobs, and agent/model routing policy
- [docs/EXPLORATION.md](docs/EXPLORATION.md) — Phase 0 feasibility verdict, binary census, smoke-lift proof, and phased roadmap
- [docs/ANALYSIS.md](docs/ANALYSIS.md) — verified Phase 1–3 lift, EH, bridge, presenter, Main Menu, and Phase 3 hook/test results
- [docs/DECISIONS.md](docs/DECISIONS.md) — Architecture Decision Records (`ADR-001`–`ADR-018`)
- [LICENSE](LICENSE) — GNU GPLv3 for first-party code; [THIRD_PARTY.md](THIRD_PARTY.md) — vendored MIT code and clean-room references
- [.agents/skills/cpp-lean/SKILL.md](.agents/skills/cpp-lean/SKILL.md) — lean C11/C++17/ObjC++ and proven-by-code standards
- [.agents/skills/potato-mode/SKILL.md](.agents/skills/potato-mode/SKILL.md) — low-spec Apple Silicon & large-city performance workflow
