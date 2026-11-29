# Development guide

Developer-facing detail for **Te Tāone 3000** (`te-taone-3000`). Player instructions are in the [README](../README.md); the packer is covered in [`packaging/README.md`](../packaging/README.md).

## Architecture summary

Native Apple Silicon (`arm64` macOS + **Metal** + **SDL3**) static recompilation of **SimCity 3000 Unlimited (GOG `2.0.949(a)`)**.

- **100% Native Metal & SDL3:** 2D DirectDraw/GDI guest-memory surface HLE uploading dirty rects to `Metal.framework` (`CAMetalLayer`), native `.cur` cursors, and SDL3 CoreAudio DirectSound mixing (`GZSOUNDD.DLL` + `AUDIO.DLL`). **Zero Vulkan, zero MoltenVK, zero DXVK, zero Wine, zero Rosetta 2, zero SDL2.**
- **Multi-DLL `pcrecomp` + `win32hle` Architecture:** 31 lifted PE32 runtime modules (`SC3U.exe` + GZCOM director DLLs + `MSVCRT.DLL`), with `MSVCP60.DLL`/`MSVCIRT.DLL`/`UV.DLL` served by HLE, packed into a dense **9.7 MB** virtual address span (`0x00400000–0x00DA7000`) for O(1) indirect dispatch.
- **No Copyrighted Material Checked In:** Bring your own local GOG installer under gitignored `work/`. Nothing from EA/Maxis or lifted C output is ever committed.
- **License:** First-party Te Tāone 3000 code is GNU GPLv3 ([`LICENSE`](../LICENSE), `GPL-3.0-or-later`); vendored `third_party/pcrecomp/` stays MIT. See [THIRD_PARTY.md](../THIRD_PARTY.md).

## Current status

- **Phase 0 (Complete):** Full 36-binary census, `dxwrapper` & `sc3kre` audits, and a 4-module smoke-lift. See [EXPLORATION.md](EXPLORATION.md).
- **Phase 1–2 (Main Menu reached):** `31` modules lifted into a dense `0x00400000–0x00DA7000` span (`95,952` entries, `98.923%` `.text`, `0` lift errors, `291/291` `arm64` compiles, `388/388` difftest), `338/338` system imports resolved, and the game boots natively to its Main Menu at `1024x768` and in Potato Mode at `800x600`. See [ANALYSIS.md](ANALYSIS.md).
- **Phase 3 (Graphics, Text, Camera, Big Cities & QoL):** dedicated triple-buffered Metal GPU thread, GPU `.fbf` HiDPI text, Modern Camera, native macOS menu bar / Settings / Spaces fullscreen, and `512–1024` Big Cities plus simulation QoL through `148` fail-closed post-lift hooks. See [Phase 3 features](#phase-3-features--controls).
- **sc3kre port:** which `sc3kre` behaviours are ported, partial or missing is tracked in [SC3KRE_PORT_PLAN.md](SC3KRE_PORT_PLAN.md).

## Phase 3 features & controls

- **Presenter:** a dedicated GPU thread (`sc3k-gpu`) presents from a mailbox triple buffer through a 3-slot `dispatch_semaphore_t` ring; `--no-gpu-thread` presents from the main loop instead.
- **Scaling (`SC3K_SCALE_MODE`, menu bar or Settings):** `sharp` (default: Sharp-Bilinear + CAS), `integer`, `nearest`, `linear`, `metalfx` (`MTLFXSpatialScaler`).
- **MetalFX UI split:** the scaler reconstructs the city view; the right tool panel, minimap, status bar, and tracked glyph rectangles composite from the original frame with nearest sampling. The retail 1024×768 HUD anchors scale with the guest surface, not the drawable size.
- **MetalFX fallback:** `SC3K_METALFX_UI=nearest` bypasses the scaler for the whole frame and uses nearest sampling, keeping baked text crisp at the cost of MetalFX city upscaling.
- **Text:** the game's `.fbf` glyphs are re-rendered by an instanced Metal glyph pass at drawable resolution (`--no-gpu-glyphs` to disable). With `glyph_mode = vector` (default; `SC3K_GLYPH_MODE=bitmap` or the Settings checkbox switch it live), each glyph is redrawn from a matched system vector face fitted to the bitmap's ink box, and the scaled bitmap ink under it is erased. The layer is tagged `kCGColorSpaceSRGB` so ColorSync maps output to the display.
- **Fullscreen:** native Spaces fullscreen with `Cmd+Return`, `Alt+Return`, or `F11` (no display mode switch).
- **Settings:** native macOS menu bar and a `Cmd+,` Settings panel (tabs Display, Camera, City & Sim, Simulation, Performance, Game, Audio); changes apply live and persist to `sc3k_native_settings.ini` in the user dir.
- **Game resolution:** choose a startup size in Settings (common presets, Match display, or custom dimensions); it persists as `start_w` / `start_h` and takes effect after restarting. `SC3K_START_W` and `SC3K_START_H` set the same values. `0` / `auto` (the default) is Match display, re-evaluated at every launch from the main screen's fullscreen area (the 16:10 area below a notch). SC3U only switches to a `-r<W>x<H>` that its `EnumDisplayModes` offers; any other request leaves it windowed on a 640x480 primary. So `sc3k_config_start_size()` snaps every request into `640x480`..`3840x2160`, keeping the aspect. `seed_host_env()` then reports that size as the guest desktop, which `hle_dd_modes()` enumerates, and logs `[res] requested AxB -> using CxD`.
- **Smooth ticker:** toggle ticker smoothing live in Settings or set `SC3K_TICKER_SMOOTH=1`.
- **Modern Camera (clean-room):** `W`/`A`/`S`/`D` pan, `Q`/`E` rotate, middle-mouse (`M3`) drag, smooth wheel / trackpad zoom, sideways scroll pans. Disabled while an edit box has focus so typing stays typing; every held key, the `M3` drag, and the wheel fraction are released on focus loss, minimise, or hide.
- **Big Cities & QoL:** `512`–`1024` maps, simulation-while-scrolling, clock rate, no-churn, sandbox/gentle abandonment options, disaster scan bounds, per-vehicle siren state, land-value fixes, sprite loader controls, highway speed, and optional no-pause windows, applied by `tools/sc3k_hooks.py` (`148` fail-closed hooks in `26` lifted shards; `run_lift.py` applies them, `--verify` refuses a partial set). Sprite loader defaults are 40 buildings per wake and 1000 µs sleep; highway speed defaults to 1.5×; sandbox and gentle default off.
- **Simulation tuning:** `[mods] sim_sandbox = 0`, `sim_gentle = 0`, and `sim_gentle_share = 25` in `sc3k_native_settings.ini`; override with `SC3K_SIM_SANDBOX`, `SC3K_SIM_GENTLE`, and `SC3K_SIM_GENTLE_SHARE`. Gentle share is clamped to 0–100%; its default 25% means negative demand abandons only in the bottom quarter of the valve range. Sandbox prevents occupied R/C/I abandonment and farm removals, but can leave industrial demand stuck negative, so it is off by default. Set `SC3K_TRACE_ABANDON=1` to log would-abandon and blocked counters once per minute. The Settings panel has a Simulation tab.
- **Pause/speed keys and autosave (`sc3k_autosave.c`, adapted from sc3kre `sc3autosave.c` / `sc3resize.c`, MIT):** `P` toggles pause and `1`–`4` set Turtle/Llama/Cheetah/African Swallow by posting the game's own messages (`0xC2A35D7E`/`0xC2A35D80` pause/resume, `0xC2684065` speed) through its message server; plain presses only, never while a text field has focus, and a handled press is swallowed with its release (the game's hotkey table binds these keys to commands that do nothing for pause or speed). Autosave runs the File menu's Save command (CLSID `0x410438DD`, recipe at SC3U `0x004108F3`) under one city hold (`vt+0x21C`/`+0x220`) to `<city> (auto).tmp.sc3`, puts the city's own file name back (`vt+0x258`), then rotates `<city> (auto 1..N).sc3` (1 newest) or drops a byte-identical save; it never makes the post-save "clean" call, so the game still asks to save on quit. Both run only from the PeekMessage/GetMessage pump hook on the game thread; thread 0 only raises a once-a-second flag. It waits while the city lock (`city+0x144`) is held (dialogs, loads), for 20 s after that lock clears, while a mouse button is held, or while a text field has focus. `[game] speed_keys = 1`, `autosave_minutes = 10` (0 = off, 1–1440; the panel offers Off/5/10/15/30/60), `autosave_slots = 3` (1–9); `SC3K_SPEED_KEYS`, `SC3K_AUTOSAVE_MINUTES`, `SC3K_AUTOSAVE_SLOTS`. Covered by `selftest_autosave` (built and run by `test_mods.sh`).
- **Log file:** when stderr is `/dev/null` (a Finder or Dock launch), the host writes it to `~/Library/Logs/Te Taone 3000/latest.log` and keeps the previous run as `previous.log`; a terminal, pipe or file redirect is left alone.
- **App icon:** `assets/TeTaone3000.icns` (original artwork), rebuilt from a PNG with `bash tools/make_icns.sh <input.png> assets/TeTaone3000.icns`.

## Prerequisites

- Apple Silicon Mac (`arm64`) running macOS 15+ with Xcode / Command Line Tools (`Metal.framework`, `MetalFX.framework`, `Cocoa.framework`, `CoreAudio.framework`, `QuartzCore.framework`)
- Homebrew packages: `cmake`, `ninja`, `sdl3`, `ffmpeg`, `innoextract`, `pkg-config`, `llvm` (for `clang-format` / `clang-tidy`)
- Python 3 venv with `pefile`, `capstone`, and `unicorn`

(The one-command packer only needs the Command Line Tools plus `cmake ninja sdl3 innoextract`; its Python packages are in `packaging/requirements.txt`. No ffmpeg, llvm or unicorn.)

## Build from source

This is the developer flow, which works under the gitignored `work/` directory. Players should use `tools/package_app.sh` instead.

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
```

### Headless frame capture

macOS has no GNU `timeout`: bound the run with a background PID.

```sh
SC3K_HEADLESS=1 SC3K_DUMP_FRAMES="1,2" SC3K_DUMP_DIR="$PWD/work/user/frames" \
  SC3K_GAME_DIR="$PWD/work/game" SC3K_USER_DIR="$PWD/work/user" \
  ./work/build/TeTaone3000.app/Contents/MacOS/TeTaone3000 >work/user/run.log 2>&1 &
PID=$!; sleep 10; kill -TERM $PID; sleep 1; kill -KILL $PID 2>/dev/null
python3 tools/inspect_frames.py --fail-blank work/user/frames/
python3 tools/ppm_to_png.py --grid work/user/frames/sheet.png work/user/frames/*.ppm
```

## Command line and environment reference

Command line (`TeTaone3000 --help` prints it):

```
[--game-dir DIR] [--user-dir DIR] [--manifest TSV] [--headless] [--potato]
[--fps-cap N|auto|display] [--scale-mode sharp|integer|nearest|linear|metalfx] [--sharpness 0..1]
[--fullscreen|--windowed] [--map-size 256..1024] [--modern-camera|--no-modern-camera]
[--no-gpu-glyphs] [--no-gpu-thread] [--dump-frames LIST] [--dump-dir DIR] [--permissive]
```

Environment variables (each overrides the matching `sc3k_native_settings.ini` key; `SC3K_PRESET` is applied first so single knobs can refine it):

| Variable | Meaning |
| --- | --- |
| `SC3K_GAME_DIR`, `SC3K_USER_DIR`, `SC3K_MANIFEST` | Game data, saves/settings, and `modules_manifest.tsv` locations (the packaged app finds its own inside the bundle) |
| `SC3K_PERMISSIVE=1`, `SC3K_TRACE_EH=1`, `SC3K_DDTRACE=1` | Bring-up: run despite unresolved imports; trace C++ EH; trace DirectDraw |
| `SC3K_PRESET=potato\|balanced\|quality`, `SC3K_POTATO=1` | Quality presets (potato = `800x600` at 45 FPS; balanced = defaults; balanced and quality match the display at auto FPS) |
| `SC3K_FPS_CAP=auto\|display\|45\|60\|...` | `auto` = largest divisor of the display refresh `<= 60`. SC3U has no limiter and moves the camera `32 px/frame`, so keep `45`–`60` Hz |
| `SC3K_START_W`, `SC3K_START_H` | Startup game resolution (`0`/`auto` = match display, default; snapped into `640x480`..`3840x2160`; restart required) |
| `SC3K_SCALE_MODE=sharp\|integer\|nearest\|linear\|metalfx` | Scaler (default `sharp`) |
| `SC3K_SHARPNESS`, `SC3K_RETINA_SCALE=1\|2\|auto`, `SC3K_HUD_SCALE=auto\|1.0..3.0` | Sharp scaler strength, drawable scale, HUD scale |
| `SC3K_FULLSCREEN`, `SC3K_GPU_GLYPHS`, `SC3K_GPU_THREAD`, `SC3K_GLYPH_MODE=vector\|bitmap`, `SC3K_TICKER_SMOOTH=0\|1` | Presenter and text options |
| `SC3K_METALFX_UI=nearest` | Skip the MetalFX scaler for the whole frame |
| `SC3K_MODERN_CAMERA`, `SC3K_CAMERA_SPEED`, `SC3K_CAMERA_DRAG_DIV`, `SC3K_CAMERA_DEADZONE`, `SC3K_OVERSCROLL`, `SC3K_EDGE_SLIDE`, `SC3K_ARROWS_KEEP` | Camera |
| `SC3K_BIG_CITY`, `SC3K_MAP_SIZE`, `SC3K_SIM_SCROLL`, `SC3K_SIM_CLOCK_MS`, `SC3K_SIREN_FIX`, `SC3K_LV_FIX`, `SC3K_NO_CHURN`, `SC3K_SPR_BUDGET`, `SC3K_SPR_SLEEP_US`, `SC3K_HWY_SPEED`, `SC3K_NOPAUSE` | City & simulation mods |
| `SC3K_SPEED_KEYS`, `SC3K_AUTOSAVE_MINUTES`, `SC3K_AUTOSAVE_SLOTS` | `P` / `1`–`4` keys, autosave interval (0 = off) and rolling copies |
| `SC3K_AUDIO`, `SC3K_AUDIO_VOLUME` | Audio |
| `SC3K_SKIP_INTRO`, `SC3K_HEADLESS`, `SC3K_PERF=1` | Runtime and diagnostics |
| `SC3K_DUMP_FRAMES=<list>`, `SC3K_DUMP_DIR=<dir>` | Frame capture (`all`, `N`, `N-M`, comma separated) |

Defaults (from `src/runtime/sc3k_config.c`): `scale_mode=sharp`, `fps_cap=auto`, `start_w/h=0` (match display), `retina_scale=auto`, `sharpness=0.55`, `glyph_mode=vector`, `modern_camera=1`, `scroll_speed=24`, `drag_divisor=3`, `drag_deadzone=4`, `overscroll=75`, `big_city_enabled=1`, `big_city_size=512`, `sim_clock_ms=50`, `sim_lv_wrap_fix=1`, `sim_siren_fix=0`, `sim_no_churn=0`, `sim_sandbox=0`, `sim_gentle=0`, `sim_gentle_share=25`, `spr_budget=40`, `spr_sleep_us=1000`, `hwy_speed=1.5`, `sim_nopause=0`, `speed_keys=1`, `autosave_minutes=10`, `autosave_slots=3`, `audio volume=0.85`.

## Tests

```sh
bash src/runtime/test_config.sh
bash src/runtime/test_multidll.sh
bash src/runtime/test_mods.sh          # engine mods, GPU glyphs, Modern Camera; verifies + compiles hooked shards
bash src/host/test_host.sh
MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_ERROR_MODE=assert bash src/metal/test_metal.sh
HLE_MEM_BASE=0x100000000000ull bash third_party/pcrecomp/runtime/win32hle/build_selftests.sh
```

## Verification & hygiene gates

Run these for every code or doc change (see [AGENTS.md](../AGENTS.md)):

```sh
# Architecture guard, clang-format, lean comments, and clang-tidy (zero warnings)
bash tools/lint_cpp.sh --check --strict-comments <files>
bash tools/lint_cpp.sh --check --strict-comments --tidy --build-dir work/build --all

# Linkage: must list no SDL2, Vulkan, MoltenVK, or DXVK
otool -L work/build/TeTaone3000.app/Contents/MacOS/TeTaone3000

# IP / asset hygiene audit (must report CLEAN before every commit)
python3 third_party/pcrecomp/tools/audit_repo.py .

# Every engine hook applied to work/lifted/
python3 tools/sc3k_hooks.py --verify      # expect: all 148 hooks applied in 26 shard(s)
```

## Packaging internals

`tools/package_app.sh` turns a user's own GOG installer into `Te Tāone 3000.app` (prerequisite check, installer hash, extraction, lift + hooks, Release build, bundle assembly, ad-hoc signing). The extraction, the lift (keyed by installer hash plus lifter/hook sources) and the build directory are cached under `~/Library/Caches/te-taone-3000/<installer-sha16>/`. Details, stages and safety rules: [`packaging/README.md`](../packaging/README.md). Known installer hashes: [`packaging/known_installers.sha256`](../packaging/known_installers.sha256).

**Installer and releases.** `tools/build_installer.sh` wraps the packer in `Te Tāone 3000 Installer.app` and `TeTaone3000-Installer.dmg` (bundled cmake, ninja, innoextract, SDL3 and wheels; only Xcode Command Line Tools needed on the player's Mac; `--snapshot <dir>` renders every installer state to PNG). Pushing a `v*` tag runs `.github/workflows/release.yml`, which builds, verifies and publishes the DMG as a GitHub prerelease with notes from `.github/release-notes/<tag>.md`. See [`packaging/README.md`](../packaging/README.md).

## Documentation & skills

- [AGENTS.md](../AGENTS.md) — hard architectural rules, local paths, runtime knobs, and agent/model routing policy
- [EXPLORATION.md](EXPLORATION.md) — Phase 0 feasibility verdict, binary census, smoke-lift proof, and phased roadmap
- [ANALYSIS.md](ANALYSIS.md) — verified Phase 1–3 lift, EH, bridge, presenter, Main Menu, and Phase 3 hook/test results
- [DECISIONS.md](DECISIONS.md) — Architecture Decision Records
- [SC3KRE_PORT_PLAN.md](SC3KRE_PORT_PLAN.md) — `sc3kre` feature port status
- [LICENSE](../LICENSE) — GNU GPLv3 for first-party code; [THIRD_PARTY.md](../THIRD_PARTY.md) — vendored MIT code and clean-room references
- [.agents/skills/cpp-lean/SKILL.md](../.agents/skills/cpp-lean/SKILL.md) — lean C11/C++17/ObjC++ and proven-by-code standards
- [.agents/skills/potato-mode/SKILL.md](../.agents/skills/potato-mode/SKILL.md) — low-spec Apple Silicon & large-city performance workflow
