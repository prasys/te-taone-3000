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
- **Settings:** native macOS menu bar and a `Cmd+,` Settings panel (tabs Display, Camera, City & Sim, Simulation, Performance, Game, Audio, Content, Photo); changes apply live and persist to `sc3k_native_settings.ini` in the user dir.
- **Game resolution:** choose a startup size in Settings (common presets, Match display, or custom dimensions); it persists as `start_w` / `start_h` and takes effect after restarting. `SC3K_START_W` and `SC3K_START_H` set the same values. `0` / `auto` (the default) is Match display, re-evaluated at every launch from the main screen's fullscreen area (the 16:10 area below a notch). SC3U only switches to a `-r<W>x<H>` that its `EnumDisplayModes` offers; any other request leaves it windowed on a 640x480 primary. So `sc3k_config_start_size()` snaps every request into `640x480`..`3840x2160`, keeping the aspect. `seed_host_env()` then reports that size as the guest desktop, which `hle_dd_modes()` enumerates, and logs `[res] requested AxB -> using CxD`.
- **Smooth ticker:** toggle ticker smoothing live in Settings or set `SC3K_TICKER_SMOOTH=1`.
- **Water colour and zoom keep tool (`sc3k_water.c`, `sc3k_zoomkeep.c`):** `[game] water_colour = original|deep_ocean|clear_blue|river_teal` (default `original`, `SC3K_WATER_COLOUR`) and `[game] zoom_keep_tool = 0|1` (default `1`, `SC3K_ZOOM_KEEP_TOOL`), both applied live through `sc3k_mods_apply_config()` (`sc3k_water_set(0..3)`, `sc3k_zoomkeep_set()`). The Settings City & Sim tab has the **Water colour** popup and the Camera tab the **Keep the tool preview after zooming** checkbox; `selftest_config` covers parsing, names, environment and INI round-trips.
- **Game language:** `[game] language = auto|english|english_uk|french|german|italian|dutch|swedish` (default `auto`, `SC3K_LANGUAGE`), chosen in Settings → Game. Only languages whose `Apps/Res/Text/<folder>/SC3StringsApp.IXF` exists are offered (folder and file names compared case-insensitively); a missing folder falls back to `auto` with one `[lang]` log line. `seed_host_env()` sets `Language` after `hle_reg_load()`: `0x409` for `auto`, else the chosen number. The saved value is always replaced, because the game writes the whole registry back and an earlier choice would otherwise stick. The language numbers come from the lifted `GZServiceD` `0xB450` (`0x0062B450`) jump table — 1 English, 2 English-UK, 3 French, 4 German, 5 Italian, 7 Dutch, 9 Swedish — which `SC3U` `0x00406c06` reads from its `Language` value. Takes effect next game start.
- **Forced spans (`sc3k_forcespan.c`):** the menu bar **Build** menu has checkable, mutually exclusive **Force Tunnel** (`Cmd+Shift+U`) and **Force Bridge** (`Cmd+Shift+B`) items calling `sc3k_forcespan_set()` / `sc3k_forcespan_get()`; choosing the ticked one turns it off. It is a sticky tool mode, never saved. `sc3k_host_hotkey()` does not claim these keys, so the menu item is the only handler and SDL never fires them a second time.
- **Modern Camera (clean-room):** `W`/`A`/`S`/`D` pan, `Q`/`E` rotate, middle-mouse (`M3`) drag, smooth wheel / trackpad zoom, sideways scroll pans. Disabled while an edit box has focus so typing stays typing; every held key, the `M3` drag, and the wheel fraction are released on focus loss, minimise, or hide.
- **Big Cities & QoL:** `512`–`1024` maps, simulation-while-scrolling, clock rate, no-churn, sandbox/gentle abandonment options, disaster scan bounds, per-vehicle siren state, land-value fixes, sprite loader controls, highway speed, and optional no-pause windows, applied by `tools/sc3k_hooks.py` (`176` fail-closed hooks in `33` lifted shards; `run_lift.py` applies them, `--verify` refuses a partial set). Sprite loader defaults are 40 buildings per wake and 1000 µs sleep; highway speed defaults to 1.5×; sandbox and gentle default off.
- **Simulation tuning:** `[mods] sim_sandbox = 0`, `sim_gentle = 0`, and `sim_gentle_share = 25` in `sc3k_native_settings.ini`; override with `SC3K_SIM_SANDBOX`, `SC3K_SIM_GENTLE`, and `SC3K_SIM_GENTLE_SHARE`. Gentle share is clamped to 0–100%; its default 25% means negative demand abandons only in the bottom quarter of the valve range. Sandbox prevents occupied R/C/I abandonment and farm removals, but can leave industrial demand stuck negative, so it is off by default. Set `SC3K_TRACE_ABANDON=1` to log would-abandon and blocked counters once per minute. The Settings panel has a Simulation tab.
- **Modern trains, locked rewards, landmark effects (`sc3k_trains.c`, `sc3k_rewards.c`, `sc3k_landmarks.c`, adapted from sc3kre, MIT):** from the cut-off year the surface train producers read a guest-memory table of trains led by vehicle 89 (subway untouched, the game's own data never written). The Rewards window lists locked entries after the open ones, grey, with what is missing; accepting them is blocked. Landmark effects declare 45 types under Landmarks (18000) and feed their land value, aura, crime, pollution and demand rows to the game's own ini callbacks; the switch is latched when the first city opens, saves stay stock-compatible, and it is off by default because it changes existing cities. `selftest_mods` and `selftest_rewards` cover them.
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
| `SC3K_MODERN_TRAINS=0\|1`, `SC3K_MODERN_TRAIN_YEAR=1900..2200`, `SC3K_REWARDS_LOCKED=0\|1`, `SC3K_REWARDS_SECRET=0\|1`, `SC3K_LANDMARK_EFFECTS=0\|1` | Modern trains (default `1` from `1960`), locked rewards shown (default `1`), secret rewards shown (default `0`, INI/env only), landmark area effects (default `0`, takes effect at next game start) |
| `SC3K_WATER_COLOUR=original\|deep_ocean\|clear_blue\|river_teal`, `SC3K_ZOOM_KEEP_TOOL=0\|1`, `SC3K_LANGUAGE=auto\|english\|english_uk\|french\|german\|italian\|dutch\|swedish` | Water look (default `original`, live), keep the armed tool preview after zooming (default `1`, live), game language (default `auto`, next game start) |
| `SC3K_UPDATE_CHECK=0\|1` | Automatic daily update check (default `0`: opt-in). `SC3K_UPDATE_FEED=<absolute file>` and `SC3K_UPDATE_VERSION=<digits.dots>` are test hooks, see [Update check](#update-check-sc3k_updatec-sc3k_macos_updatemm) |
| `SC3K_PHOTO=0\|1`, `SC3K_PHOTO_DIR=<dir>` | Photo mode (`Cmd+T`, default `1`) and the folder photos go to (default `~/Pictures/Te Tāone 3000`), see [Photo mode](#photo-mode-sc3k_photoc-sc3k_macos_photomm) |
| `SC3K_AUDIO`, `SC3K_AUDIO_VOLUME` | Audio |
| `SC3K_SKIP_INTRO`, `SC3K_HEADLESS`, `SC3K_PERF=1` | Runtime and diagnostics |
| `SC3K_DUMP_FRAMES=<list>`, `SC3K_DUMP_DIR=<dir>` | Frame capture (`all`, `N`, `N-M`, comma separated) |

Defaults (from `src/runtime/sc3k_config.c`): `scale_mode=sharp`, `fps_cap=auto`, `start_w/h=0` (match display), `retina_scale=auto`, `sharpness=0.55`, `glyph_mode=vector`, `modern_camera=1`, `scroll_speed=24`, `drag_divisor=3`, `drag_deadzone=4`, `overscroll=75`, `big_city_enabled=1`, `big_city_size=512`, `sim_clock_ms=50`, `sim_lv_wrap_fix=1`, `sim_siren_fix=0`, `sim_no_churn=0`, `sim_sandbox=0`, `sim_gentle=0`, `sim_gentle_share=25`, `spr_budget=40`, `spr_sleep_us=1000`, `hwy_speed=1.5`, `sim_nopause=0`, `speed_keys=1`, `autosave_minutes=10`, `autosave_slots=3`, `modern_trains=1`, `modern_train_year=1960`, `rewards_show_locked=1`, `rewards_show_secret=0`, `landmark_effects=0`, `water_colour=original`, `zoom_keep_tool=1`, `language=auto`, `audio volume=0.85`, `[updates] check=0`, `[photo] enabled=1`, `dir=` (empty: the Pictures folder).

## Content install (`sc3k_content.c`)

Player-supplied `.sc3` / `.sct` / `.st3` / `.snr` / `.ssc` / `.bld` files are copied into the user overlay (`<user>/overlay/SC3K/{Cities,Cities/Terrains,Cities/StarterTowns,Cities/Scenarios,Scripts/ENGLISH,Buildings}`), which `hle_set_overlay` already serves ahead of the bundled game folder, so the bundle is never written. Three entry points share `sc3k_content_install()`: SDL `SDL_EVENT_DROP_FILE` on the game window (SDL also reports Finder "open with" documents this way; `tools/package_app.sh` declares the document types), the drop well on the Settings **Content** tab, and **File → Add Content…**. It is host-file code only and runs on thread 0; it never reads guest memory.

Inputs are untrusted downloads: files are capped at 256 MB and archives at 512 MB (2 GB unpacked, 4096 entries); the built-in zip reader takes stored and deflated entries, checks CRC-32, refuses Zip64 and encrypted entries, and writes only an entry's whitelisted base name, so no archive path leaves the content folders. Folders are walked four levels deep without following symlinks. A name already used by different bytes in the overlay **or in the bundled game** gets ` (2)`, ` (3)`, … (an overlay file would otherwise shadow a stock city); identical bytes are reported as already installed. `.bld` files are stored only: turning them into in-game buildings is Batch D of [SC3KRE_PORT_PLAN.md](SC3KRE_PORT_PLAN.md).

**Opening a lone city.** When a drop batch (a Finder double-click is one) is exactly one loose `.sc3` file that is now in `Cities` (installed, or already there), `sc3k_content_result_t.city` names it and `drop_complete()` in `main_macos.c` opens it instead of showing the report; zips, folders, several files and other kinds leave `city` empty. Thread 0 only queues the file name with `sc3k_game_open_city(name, replace)`; `sc3k_autosave.c` runs the game's own Load command (CLSID `0x610438A4`, arguments kind `0x83172AD7` = saved city, "ask for a file" `false`, path `C:\SC3K\Cities\<name>`; the recipe of `cWinSC3::DoLoadCity`, SC3U `0x0043E718`) from the pump hook on the game thread, and only in one of two states:

- **Main menu idle** (launch, or no city yet): the main menu object (`[0x004FAA3C]`, vtable `0x004D2C20`) is the window manager's only modal window (`RZ::WM()` `0x004703A7`, GZWIND vtable `+0x2DB80`, modal depth `+0x194 == 1`, modal window `+0x30`). The load runs inside the menu's loop; afterwards `cSC3MainMenu::end_dialog(0x712BF5BD)` (`0x0043B6C3`) ends that loop the way a load picked in the menu does. The startup tip that opens over the new city swallows that message, so it is re-sent each second while the menu is again the idle top window, until `[0x004FAA3C]` clears (`[open] main menu closed`). A failed load leaves the menu up. The request waits through boot and the intro.
- **A city is open:** the Load command replaces it without asking, so thread 0 asks first (`sc3k_macos_ui_ask_open_city`, default button **Not Now**) and only a yes sets `replace`. The load then waits for modal depth 0, city lock 0, no held mouse button and no focused text field, and is dropped after 60 s. A request without `replace` that meets an open city is dropped, never run. `sc3k_game_city_open()` is the game thread's once-a-second published answer; thread 0 never reads guest memory.

No post-lift hook is involved; every guest pointer is checked by vtable and readable size first. Covered by `selftest_autosave` (Load command chain, each wait and refusal), `selftest_content` (`city` / `inputs`) and `selftest_host` (open, ask, report routing). SC3U has no command-line option for a city (`cSC3App::ReadCommandLine`, `0x004077B5`, reads only single-letter switches `r d f w l c x p` plus `restart` and `cheats`).

## Update check (`sc3k_update.c`, `sc3k_macos_update.mm`)

**Opt-in.** `[updates] check` defaults to `0`, so a stock install never contacts the network for updates. **Te Tāone 3000 → Check for Updates…** checks once on request; **Settings → Game → Check for updates automatically** (or `SC3K_UPDATE_CHECK=1`) adds one automatic check per day, four seconds after the window opens. `sc3k_macos_update_start()` returns before any networking object exists when the setting is off, the last attempt is under 24 hours old, the run is headless or `dump_frames` is set, or the bundle has no `CFBundleShortVersionString` (a bare executable). The attempt time is written to `[updates] last_check` *before* the request, so a failing check also waits a day.

**The request.** One `GET https://api.github.com/repos/prasys/te-taone-3000/releases?per_page=10` through an ephemeral `NSURLSession` on its own delegate queue (never thread 0's run loop, never the game thread): no cookies, cache or credential store, `User-Agent: te-taone-3000-update-check`, `Accept-Language: en` so the system locale is not sent, 10 s request / 15 s total timeout, redirects refused, body capped at 1 MB. Automatic checks are silent on every failure; the manual one reports it.

**Policy lives in plain C** (`sc3k_update.c`, no AppKit, covered by `selftest_update`): a strict JSON reader (depth limit, escapes and surrogates validated, known keys type-checked), version rules (`[v]N(.N){0,3}`, numeric compare, missing components are zero so `v0.3` equals `0.3.0`), the once-a-day rule, the skipped-version rule and the release-notes summary (the `## What's new` section, else the first paragraph, as plain text). The response is untrusted: nothing but a digits-and-dots version leaves the parser, and no URL is copied from it. Release page, DMG and `.sha256` URLs are built from the validated tag and must pass `sc3k_update_url_allowed()` (`https://github.com/prasys/te-taone-3000/` plus plain path characters).

**Which releases count.** Drafts are ignored, and so is any tag that is not strictly `v<digits.dots>` (`v0.4-rc1`, `nightly`). GitHub's `prerelease` flag is deliberately **not** a filter: `release.yml` publishes every tag push with `prerelease: true`, so `/releases/latest` is a 404 and filtering on the flag would hide every release the project has. The highest eligible version wins, whatever the array order.

**The prompt** offers Download Installer (only when the release carries both `TeTaone3000-Installer.dmg` and its `.sha256`), View Release Page, Remind Me Later and Skip This Version (stored in `[updates] skipped_version`; it silences automatic prompts up to that version, never the manual check). There is no in-place update and there cannot honestly be one: the game app is built on the player's Mac from their GOG installer and neither app is signed by a Developer ID. Download Installer fetches the `.sha256` (4 KB cap), then the DMG (256 MB cap; redirects allowed only to `https` on `github.com` / `*.githubusercontent.com`) into a hidden partial file in `~/Downloads`, compares SHA-256 (CommonCrypto), deletes the partial on mismatch, otherwise renames it to `TeTaone3000-Installer-<version>.dmg` (`-2`, `-3`, … rather than overwrite), sets the quarantine attribute a browser download would carry so Gatekeeper behaves as usual, and offers Show in Finder. It never mounts, opens or replaces anything. The checksum comes from the same release as the DMG, so it proves an intact download, not who published it.

**Test hooks.** `SC3K_UPDATE_FEED=/abs/path.json` reads the feed from a local file instead of GitHub; it accepts nothing but a local absolute path, so it cannot aim a run at another host. `SC3K_UPDATE_VERSION=0.1` stands in for the running version only when the bundle has none or it is lower than the bundle's (`sc3k_update_effective_version()`), so it can provoke a prompt but never hide one. The installer app has no check of its own: it is opened a handful of times, and the game's prompt already leads to the new installer.

## Photo mode (`sc3k_photo.c`, `sc3k_macos_photo.mm`)

`Cmd+T`, **File → Take Photo** and nothing else: a PNG of the game's own frame in `~/Pictures/Te Tāone 3000/`. The screen is never captured, so macOS has no Screen Recording question to ask.

**What is captured.** The presented picture, not the game-resolution surface: `sc3k_metal_capture_rgba8()` takes `present_mx`, waits for the in-flight ring to drain, and encodes the ordinary present pass (scale mode, sharpening, MetalFX, bitmap and vector glyphs) once more into a private texture sized to the current viewport, then blits that to a shared buffer. A `CAMetalLayer` drawable is framebuffer-only and cannot be read back, and a per-frame copy (what `SC3K_DUMP_PRESENTED=1` does) would tax every frame for a key pressed once an hour. Because the target is the viewport and not the drawable, the photo has no letterbox bars; because nothing is presented, pacing and the frame counters do not move. At a 1:1 drawable the result is the game surface pixel for pixel. `SC3K_DUMP_FRAMES` is unchanged and still writes `.ppm`.

**Threads.** The hotkey and the menu item both run on thread 0, which calls the presenter directly; the presenter serialises against the GPU thread itself (`present_mx`, then `mx`), and neither `g_glyph_mx` nor the bridge lock is taken. The readback costs thread 0 a few milliseconds and the game thread nothing. Ownership of the `malloc`'d RGBA buffer passes to `sc3k_macos_photo_save()`, which encodes with ImageIO (`public.png`, sRGB, alpha dropped) and writes on a serial utility queue. `main()` calls `sc3k_macos_photo_flush()` before leaving so a photo taken just before Quit is not cut short. Thread 0 never reads guest memory for the file name: the game thread latches the open city's file name once a second in `sc3k_autosave_pump()` (`sc3k_game_city_name()`).

**One press, one photo.** With the game window key, AppKit runs the menu item's key equivalent *and* SDL reports the same `Cmd+T` to `handle_hotkey()`; over Settings or About only the menu sees it. Both go through `sc3k_host_photo_key()`, which ignores a second report within 300 ms, and both ignore key repeat. A mouse click on the menu item is not rate-limited. The press and its release are swallowed like the other host hotkeys. With `[photo] enabled = 0`, `sc3k_host_hotkey()` no longer claims the key and `validateMenuItem:` disables the item, so AppKit does not consume the key equivalent and the game gets `Cmd+T` as before.

**Files** (`sc3k_photo.c`, plain C, covered by `selftest_photo`). `<city> 2026-12-01 at 21.30.05.png`, or `Te Tāone 3000 <time>.png` when no city is open or it was never saved. The city is the city's *file* name converted from Windows-1252, with path separators, control characters and a leading dot replaced. The file is created with `O_CREAT | O_EXCL`, so a taken name becomes `… 2.png`, `… 3.png` and an existing photo is never replaced, even by two photos in the same second. If the folder cannot be created or written, the same store is tried in `<user dir>/Photos` and the note says where the photo went and why; if both fail the note carries the error. **Show Photos in Finder** opens the folder the last photo really went to.

**Permissions.** `~/Pictures` is not one of the folders macOS guards with a consent prompt for a non-sandboxed app (those are Desktop, Documents, Downloads, iCloud Drive and removable or network volumes; the Photos *library* is separate and never touched), so `tools/package_app.sh` needs no usage-description key and none was added. The fallback covers a read-only or managed Pictures folder.

**Feedback.** The system's screenshot shutter sound (skipped when `[audio] enabled = 0`), a two-second HUD note in a borderless non-activating child panel of the game window that ignores the mouse and cannot become key, and a `[photo] saved <path> (WxH)` log line.

**Not done: hiding the game's interface.** SC3U composites its toolbar, status bar, minimap and windows into the same primary surface as the city, so there is no interface-free frame to read. Cropping to the world view (`spr.view.world_rect`) is cheap but not honest: the minimap corner and the buttons beside it sit inside that rectangle, as do any open windows. A real version needs guest hooks that skip the window manager's draw for one frame.

**Knobs.** `[photo] enabled = 1`, `dir =` (empty = Pictures); `SC3K_PHOTO=0|1`, `SC3K_PHOTO_DIR=<dir>` (also what live tests use to keep pictures out of the real Pictures folder). Like every environment knob, an override is written to the ini the next time Settings saves.

## Tests

```sh
bash src/runtime/test_config.sh
bash src/host/test_photo.sh            # photo mode: names, never-overwrite store, fallback folder, ImageIO PNG round trip
bash src/runtime/test_update.sh        # update check: versions, feed parsing, once-a-day and skip rules, URL allowlist
bash src/runtime/test_content.sh       # content install: routing, zip safety, name collisions (ASan + UBSan)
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
python3 tools/sc3k_hooks.py --verify      # expect: all 176 hooks applied in 33 shard(s)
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
