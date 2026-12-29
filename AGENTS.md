# AGENTS.md — Te Tāone 3000 (`te-taone-3000`)

Native Apple Silicon (`arm64` macOS + `Metal.framework` + `SDL3` + `CAMetalLayer`) static recompilation of **SimCity 3000 Unlimited (GOG `2.0.949(a)`)**.

## Hard Architectural Rules

1. **100% Native Metal (`Metal.framework` + `SDL3` + `CAMetalLayer`, optional `MetalFX.framework`):** ZERO Vulkan, ZERO MoltenVK, ZERO DXVK, ZERO Wine, ZERO Rosetta 2, ZERO SDL2 anywhere in code, CMake, or scripts.
2. **No Copyrighted Game Assets or Lifted Code in Git:** `work/`, `.venv/`, `build/`, `build-*/`, `src/lifted/`, `*.exe`, `*.dll`, `*.dat`, `*.ixf`, `*.xa`, `*.sc3`, `*.tga`, `*.bmp`, `*.wav`, `*.cab`, `*.pak`, `*.bin`, `*.ppm`, `*.gputrace`, `*.metallib`, lifted C shards, catalogs, and caches are gitignored and must NEVER be committed. Always audit before committing:
   `python3 third_party/pcrecomp/tools/audit_repo.py .` (in-repo copy of the staghorn tool)
3. **Clean-Room Boundaries (`dxwrapper` & `sc3kre`):**
   - `/Users/pradeesh/Downloads/` is strictly read-only. All extracted game files live in `work/game/`.
   - `work/refs/sc3kre/` (`nanofives/sc3kre`, MIT) may be adapted as an upstream: retain the full MIT notice in `THIRD_PARTY.md` and add `Adapted from nanofives/sc3kre <file> (MIT)` to each file containing adapted code. Translate `0x1000xxxx` addresses to `module + RVA` + our dense rebase base, and express all behavior as native hooks/host code. NEVER copy Windows DLL-injection, patch-cave, Win32 thread/hook code, or vendor third-party LGPL `sc3k-gzcom-dll` headers.
   - `work/refs/dxwrapper/` (`elishacloud/dxwrapper`) is a DirectDraw semantic reference only; NEVER port D3D9 translation layers, Windows GDI hooks, or `DDrawCompat.ini` AppCompat hacks.
4. **Reference Repo Read-Only:** Never modify anything inside `/Users/pradeesh/orca/workspaces/lego-lotr-recomp/`.

## Local Paths on This Machine

- **Workspace root:** `/Users/pradeesh/orca/workspaces/SimCity3000/velvetfish`
- **Gitignored work root:** `work/`
  - `work/game/Apps/` — extracted GOG `2.0.949(a)` binaries (`SC3U.exe`, 29 GZCOM DLLs, `UV.DLL`, 3 CRT DLLs, GOG `ddraw.dll` shim, `Res/`, `Sys/`)
  - `work/analysis/` — Phase 0 census reports (`01_*.md`..`04_*.md`), `pe_census.json`, `rebase_layout.json`, `smoke_lift/`
  - `work/lifted/` — full-graph rebased binaries, lifted C shards (hooked by `tools/sc3k_hooks.py`), `recomp_dispatch.c`, `dense_layout.json`, compiled `.o`
  - `work/user/` — local city saves, `sc3k_native_settings.ini`, frame dumps, logs
  - `work/refs/dxwrapper/` — read-only clone of `elishacloud/dxwrapper`
  - `work/refs/sc3kre/` — read-only clone of `nanofives/sc3kre`
- **Python RE venv (until local `.venv/` is provisioned):** `/Users/pradeesh/orca/workspaces/lego-lotr-recomp/staghorn/.venv/bin/python` (`pefile`, `capstone`, `unicorn`)
- **macOS `pcrecomp` + `win32hle` + SDL3/Metal reference (read-only):** `/Users/pradeesh/orca/workspaces/lego-lotr-recomp/staghorn`
- **Tracked first-party extras:** `LICENSE` (GNU GPLv3, `GPL-3.0-or-later`, first-party code; `third_party/pcrecomp/` stays MIT), `assets/TeTaone3000.icns` (original bundle icon, rebuilt by `tools/make_icns.sh <input.png> <output.icns>`), `tools/sc3k_hooks.py` (`189` fail-closed post-lift hooks in `35` shards, applied by `tools/run_lift.py`), `src/runtime/test_mods.sh` (engine mods, GPU glyphs, Modern Camera, hooked-shard verify + `arm64` compile), `tools/register_bundle.sh` (non-fatal post-build LaunchServices re-registration so the bundle icon shows), `src/runtime/sc3k_cloud_sync.{h,c}` + `src/runtime/test_cloud_sync.sh` (platform-neutral city mirror core, never deletes, never reads guest memory), `src/host/sc3k_cloud.{h,mm}` + `src/host/test_cloud.sh` (worker thread, FSEvents, `SF_DATALESS` guard, `<user>/cloud_sync_manifest.txt`; the open city comes from `sc3k_autosave_open_city()`).

## Target Binary Facts (`work/game/Apps/`)

- **Main EXE (`SC3U.exe`):** SHA-256 `42e30ce0e3188c4b92058d97a3e2ec571aada0b23de4a8797330b82bab862f4e`, PE32 `i386` (`0x014c`), MSVC 6.0 `/MD`, `1,155,072` B (`.text` `841,685` B), full `.reloc` (`26,757` `HIGHLOW`).
- **Runtime Graph:** `34` relocatable modules (`SC3U.exe` + `29` GZCOM director DLLs + `UV.DLL` + `MSVCRT.DLL`/`MSVCP60.DLL`/`MSVCIRT.DLL`), `6.05 MB` `.text` total, `195,971` `HIGHLOW` fixups (`0` DRM/packers, `0` TLS directories, `0` SafeSEH/`/GS`, `0` forwarders). Out of runtime scope: `Baapp.exe` (no `.reloc`) and GOG's `ddraw.dll` (`DDrawCompat v0.5.3`, replaced by HLE).
- **Dense Rebase Span:** `0x00400000–0x00DB0000` (**9.7 MB**, 64 KB-aligned), keeping `host_lite.c`'s **O(1) direct-mapped `recomp_lookup`** active (within the `32 MB` `RECOMP_DIRECT_MAX_SPAN` cap).
- **GZCOM Star Graph:** Every game module exports only `GZDllGetGZCOMDirector`. No game DLL statically imports another game DLL; the sole static game edge is `SC3U.exe -> UV.DLL` (`7` `uV_*` functions). `SC3U.exe` discovers plugins via `FindFirstFileA("*.dll")` + `LoadLibraryA` + `GetProcAddress("GZDllGetGZCOMDirector")`.
- **RTTI & C++ EH:** RTTI is disabled (`/GR-`); use PE exports + `.reloc` targets + `vtable_scan.py` + VC6 `_EH_prolog` prologue seeds. `8,081` VC6 `mov eax, stub; call _EH_prolog` frames and `1,158` try-bearing `FuncInfo`s (`1,033` `_CxxThrowException` sites); `GIMEX.DLL` has `6` `_setjmp3`/`longjmp` sites.
- **CRT Contract:** Consumers import `124` distinct symbols: `118` from `MSVCRT.DLL` (including `5` DATA exports: `_iob`, `_adjust_fdiv`, `_acmdln`, `_timezone`, `_daylight`) + `3` from `MSVCP60.DLL` (`std::bad_alloc`) + `3` from `MSVCIRT.DLL` (`exception`). **Lift `MSVCRT.DLL`**, **HLE `MSVCP60`/`MSVCIRT` (6 symbols)**.
- **Graphics, Audio, Input, Network:**
  - **Graphics:** 100% 2D DirectDraw + CPU software renderer (`GZGraphicD.dll` is sole `DDRAW.dll` importer; no Direct3D, no DirectInput). `16bpp RGB565` render/composite targets (`0xF81F` magenta color key) + `8bpp` `.fbf` font sheets (`GZServiceD+0x6e54`).
  - **Audio:** `GZSOUNDD.DLL` + `AUDIO.DLL` decode `814` `.XA` (EA-XA ADPCM) + `30` `.WAV` files over `DSOUND.dll` (`#1`, `#2`), `mmio*`, and `timeSetEvent`.
  - **Input/Cursors:** Physical key polling (`GetAsyncKeyState`/`GetKeyState`) + `USER32` messages + `113` `.cur` cursors (`LoadCursorFromFileA`).
  - **Video/Net:** `UV.DLL` plays `INTRO.TGQ` (`SCHl`/`TGQ`); `GZWWWD.DLL` + `SC3U` `WSOCK32.dll` (`26` symbols) stubbed offline.

## Planned Runtime Environment Knobs

- **Paths & Bring-Up:** `SC3K_GAME_DIR`, `SC3K_USER_DIR`, `SC3K_PERMISSIVE=1`, `SC3K_TRACE_EH=1`, `SC3K_DDTRACE=1`
- **Frame Pacing, Scaling & Potato Mode:**
  - `SC3K_FPS_CAP=auto|display|45|60|...` (`auto` = largest divisor of the display refresh `<= 60`, e.g. `50` on `100 Hz`; keep `45`–`60` Hz because SC3U has no built-in limiter and moves the camera `32 px/frame`)
  - `SC3K_START_W` / `SC3K_START_H` (startup game resolution; `0`/`auto` = match display, the default, re-evaluated per launch from the fullscreen area below any notch; every request is snapped by `sc3k_config_start_size()` into `640x480`..`3840x2160` keeping aspect, because SC3U only accepts an enumerated `-r<W>x<H>`; restart required)
  - `SC3K_TICKER_SMOOTH=0|1` (smooth ticker updates, live-toggleable in Settings)
  - `SC3K_GLYPH_MODE=vector|bitmap` (default `vector`: `.fbf` text redrawn from matched system faces at drawable resolution; live-toggleable in Settings)
  - `SC3K_SCALE_MODE=nearest|linear|metalfx` (default `nearest` / integer aspect-fit)
  - `SC3K_RETINA_SCALE=1|2|auto`, `SC3K_HUD_SCALE=auto|1.0..3.0`
  - `SC3K_POTATO=1` / `SC3K_PRESET=potato|balanced|quality`
- **Game keys & Autosave:** `SC3K_SPEED_KEYS=0|1` (`P` pause, `1`-`4` speed via the game's own messages), `SC3K_AUTOSAVE_MINUTES=0..1440` (default `10`, `0` off), `SC3K_AUTOSAVE_SLOTS=1..9` (default `3`); `sc3k_autosave.c` runs the game's Save command only from the pump hook on the game thread.
- **Game content options (`[game]`):** `SC3K_MODERN_TRAINS=0|1` (default `1`), `SC3K_MODERN_TRAIN_YEAR=1900..2200` (default `1960`), `SC3K_REWARDS_LOCKED=0|1` (default `1`), `SC3K_REWARDS_SECRET=0|1` (default `0`, INI/env only), `SC3K_LANDMARK_EFFECTS=0|1` (default `0`, takes effect at next game start), `SC3K_WATER_COLOUR=original|deep_ocean|clear_blue|river_teal` (default `original`, live), `SC3K_LANGUAGE=auto|english|english_uk|french|german|italian|dutch|swedish` (default `auto`, takes effect at next game start; the saved registry `Language` is always replaced, and a missing language folder falls back to `auto`)
- **Update check (opt-in):** `SC3K_UPDATE_CHECK=0|1` (default `0`; `1` = one automatic check of the GitHub releases feed per day; unset, the first launch asks the player once, `[updates] asked`, so set it to `0` in live tests; never in headless or frame-dump runs; test hooks `SC3K_UPDATE_FEED=<absolute local file>` and `SC3K_UPDATE_VERSION=<digits.dots>`, which can only lower the running version)
- **Photo mode:** `SC3K_PHOTO=0|1` (default `1`; `Cmd+T` / File → Take Photo saves the presented frame as a PNG, off hands the key back to the game), `SC3K_PHOTO_DIR=<dir>` (default `~/Pictures/Te Tāone 3000`, falling back to `<user dir>/Photos`; use it in live tests so pictures never land in the real Pictures folder)
- **iCloud city sync:** `SC3K_CLOUD_SYNC=0|1` (default `0`, opt-in: it writes the player's cities into their iCloud Drive, live-toggleable in Settings), `SC3K_CLOUD_DIR=<dir>` (override the cloud folder, default `~/Library/Mobile Documents/com~apple~CloudDocs/Te Taone 3000/Cities`; any synced folder, and what tests use; with it set the "iCloud Drive is not available" check is skipped and the directory is created). Never point development runs or tests at the real `~/Library/Mobile Documents`.
- **Diagnostics:** `SC3K_DUMP_FRAMES=<list>`, `SC3K_DUMP_DIR=<dir>`, `SC3K_PERF=1`, `SC3K_GLYPH_TRACE=1|<lines>` (glyph records drawn and the blits that copy them)

## macOS `arm64`, `win32hle` & Multi-DLL Pitfalls

- **16 KB host pages & `SIGBUS`:** Apple Silicon pages are `16 KB`. Faults on `PROT_NONE` reservations raise `SIGBUS` (not `SIGSEGV`) on macOS — install handlers for BOTH `SIGBUS` and `SIGSEGV` with `sigaltstack`.
- **Decommit:** `MADV_DONTNEED` does NOT zero memory on macOS; decommit must remap anonymous `MAP_FIXED` zero pages.
- **Cocoa main thread:** `SDL_Init`, Cocoa event polling, window creation, cursor changes, and `CAMetalLayer` / `SDL_MetalView` setup MUST run on macOS thread 0 (`SDL_RunOnMainThread`). Lifted guest code runs on worker pthreads (`64 MB` stack for main game thread, `-Wl,-stack_size,0x4000000`).
- **Exclude SDL2 files from `win32hle`:** Never compile/link `dsound.c`, `gdidc.c`, `screen.c`, `present.c`, or `*_selftest.c` into SDL3 targets (`otool -L` must never link `SDL2`, `vulkan`, or `MoltenVK`).
- **Matching `RECOMP_X87_RING` & `RECOMP_MEM_BASE` ABI:** Build lifted shards and all runtime register consumers (`host_lite.c`, `guest_eh_posix.c`, bridges) consistently with `-DRECOMP_X87_RING` and `-DRECOMP_MEM_BASE=0x100000000000ull`.
- **`win32hle` `HLE_BASED` ABI:** Guest VAs are 32-bit offsets from `g_mem_base` (`hle_ptr(va)` / `hle_va(ptr)`, `MEM8/16/32/64`). Never pass raw 64-bit host pointers into guest memory. Shims use `A32(i)`/`APTR(i)`/`ASTR(i)` and `RET(eax, argc)`/`RETV(argc)`/`RETP(ptr, argc)`.
- **Multi-DLL extensions required for SC3U:**
  - Raise `MAX_MODULES` (`32 -> 128`); register lifted DLLs at fixed dense bases (`0x00400000–0x00DB0000`) before guest heap initialization.
  - `LoadLibraryA/ExA` (respect `LOAD_LIBRARY_AS_DATAFILE` for `SC3U+0x7A755`) + guest export-table `GetProcAddress` + refcounted `FreeLibrary` (never unmap) + topological `DllMain(DLL_PROCESS_ATTACH)` + `DisableThreadLibraryCalls`.
  - `recomp_pe_bind2(dll, name, ord, by_ord)` resolving overrides → lifted exports (both **code and data** exports) → system shims.
  - `guest_eh_posix.c`: replace single-EXE `IMG_LO/IMG_HI` check with multi-module lookup (`hle_module_of(va)`), keeping `fs:[0]` (SEH) and `fs:[0x18]` (TEB self).
  - `eh32.py`: recognize VC6 `mov eax, stub; call _EH_prolog` thunks + seed unreferenced `_EH_prolog` entries + `_setjmp3`/`longjmp` landing pads (`GIMEX.DLL`).
  - `cGZThread`: real `QueueUserAPC` delivery on alertable `SleepEx`/`WaitForSingleObjectEx` + cooperative `SuspendThread`.
  - **DirectDraw 16bpp default:** `CreateSurface` with unspecified pixel format MUST default to `16bpp RGB565` (never inherit 32bpp desktop format), backed by guest memory.
  - **Deterministic `FindFirstFileA`:** Sort directory listings case-insensitively so GZCOM plugin init order is reproducible.
- **macOS shell timeout:** GNU `timeout` is not installed by default on macOS. Always bound game launch tests with a background PID + `sleep N` + `kill`.

## Bring-Up Pitfalls (Verified Live)

- **Dense layout is `0x00400000–0x00DA7000`:** the 31 lifted modules end at `MaxisAddOn.dll` (`0x00DA0000`); `work/lifted/dense_layout.json` is authoritative over the planned `0x00DB0000` bound.
- **Unchecked `IDirectSound3DBuffer` QI:** `GZSOUNDD.DLL+0x91F5` uses `QueryInterface(IID_IDirectSound3DBuffer)` without checking the `HRESULT`. `sc3k_audio.c` must return real `IDirectSound3DBuffer` / `IDirectSound3DListener` objects; only `IKsPropertySet` may answer `E_NOINTERFACE`.
- **`SC3U+0x00407684` is a bare `ret 8`:** an empty stdcall 2-argument stub shared by many vtable slots. Traces landing there are normal; anything standing in for it must purge exactly 8 bytes.
- **GOG registry + `-r<W>x<H>`:** without the seeded `InstalledPath`/`Language` keys and `-r1024x768` cmdline (`seed_host_env()` in `sc3k_win32_ext.c`), SC3U 2.0.949 calls `SetDisplayMode(0, 0, 16)`.
- **Synchronous `WM_SIZE`/`WM_MOVE`:** `user32.c` `create_window()` must send them synchronously; SC3U records its window geometry from them during `CreateWindowEx`.
- **Input via `hle_set_pump_hook`:** `sc3k_input.c` queues SDL3 events on the main thread behind its own short mutex and never takes the guest machine lock; the guest drains them from the pump hook when its message queue is empty.
- **`ddraw.c` blit & `GetCaps` bounds:** fast 16bpp/8bpp colour-keyed `Blt` paths must start row pointers at the clipped column (`dl + x0`, `sl + x0`), never at a negative `dl`/`sl`. `GetCaps` rejects `dwSize < 4` with `DDERR_INVALIDPARAMS` and writes only fields inside `dwSize`. Both are covered by `selftest_multidll`.
- **Frame tools:** `tools/inspect_frames.py --fail-blank <dir>` gates captures; `tools/ppm_to_png.py --out <png>` converts one frame and `--grid <png>` builds a contact sheet (`--out` takes exactly one input).
- **Post-lift hooks are fail-closed:** `tools/run_lift.py` applies `tools/sc3k_hooks.py` to fresh shards; `python3 tools/sc3k_hooks.py --verify` must report `all 189 hooks applied in 35 shard(s)`. Hook bodies in `sc3k_mods.c` treat guest data as untrusted: bound reads with `hle_vm_readable_bytes`, do extent arithmetic in 64 bits, and fall back to the game's own value.
- **Thread 0 never reads guest memory for glyphs:** `sc3k_glyphs.c` state is guarded by `g_glyph_mx` (ordered before the bridge lock); a live Settings refresh re-sends the primary VA the guest thread latched. TSan cannot run with `RECOMP_MEM_BASE` (its fixed block collides with TSan's shadow), so build TSan selftests without it.
- **`clang-tidy` gate:** run through `tools/lint_cpp.sh --tidy --build-dir work/build` (matches files against `compile_commands.json` by real path, treats every warning as an error, and fails if no requested C file is in the database). Fix code rather than disabling checks in `.clang-tidy`.

## Agent & Model Routing Policy

- **Antigravity (`agy`) / Claude (`claude`):** Use for architecture, binary RE, VC6 EH/SEH, multi-DLL `win32hle`, Metal/SDL3 presenter, audio/input bridges, and bring-up debugging.
- **`codex`:** Use for targeted subsystem audits, design reviews, and focused verification tasks.
- **`opencode2` (config default `opencode-go/deepseek-v4.1-flash`):** Use for well-scoped, self-contained grunt tasks (census/inspection scripts, unit tests, microbenchmarks, mechanical refactors). Spawn via:
  `/Applications/Orca.app/Contents/Resources/bin/orca orchestration worker-start --environment local --worktree current --agent opencode2 --spec-file <path> --json`
  (**Always omit `--model` and `--effort`** — `opencode2` rejects launch-time `--model` and pulls `opencode-go/deepseek-v4.1-flash` from its config.)

## Engineering, Skills & Linting Workflow

- **Always consult repo skills during planning, implementation, optimization, and review:**
  - [`.agents/skills/cpp-lean/SKILL.md`](.agents/skills/cpp-lean/SKILL.md) — lean C11/C++17/ObjC++, `-Wall -Wextra -Werror`, minimal why-only comments, proven-by-code selftests.
  - [`.agents/skills/potato-mode/SKILL.md`](.agents/skills/potato-mode/SKILL.md) — measurable Apple Silicon low-spec & large-city optimization protocol (`SC3K_PERF=1`, `SC3K_DUMP_FRAMES`, `MTL_DEBUG_LAYER=1`).
- **Lint & hygiene gate for every code/doc change:**
  ```sh
  bash tools/lint_cpp.sh --check --strict-comments <files>
  bash tools/lint_cpp.sh --check --strict-comments --tidy --build-dir work/build --all
  python3 third_party/pcrecomp/tools/audit_repo.py .
  python3 tools/sc3k_hooks.py --verify
  bash src/runtime/test_mods.sh
  bash src/runtime/test_cloud_sync.sh
  bash src/host/test_cloud.sh
  ```
