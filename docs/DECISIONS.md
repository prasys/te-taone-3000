# Architecture Decisions — Te Tāone 3000 (`te-taone-3000`)

This document records the settled architectural decisions from Phase 0 exploration for the native Apple Silicon (`arm64` macOS + Metal + SDL3) static recompilation of **SimCity 3000 Unlimited (GOG `2.0.949(a)`)**.

---

## ADR-001: 100% Native Metal & SDL3 2D DirectDraw/GDI Presenter
- **Status:** Accepted
- **Decision:** Render and present SimCity 3000 Unlimited natively on `Metal.framework` + `CAMetalLayer` + `SDL3`, strictly forbidding Vulkan, MoltenVK, DXVK, Wine, Rosetta 2, and SDL2 anywhere in code, CMake, or scripts.
- **Rationale:** Binary audit (`docs/EXPLORATION.md`) confirms **0 game binaries** import Direct3D (`D3D*.dll`) or DirectInput (`DINPUT*.dll`). `GZGraphicD.dll` is the sole importer of `DDRAW.dll`, and the engine performs 100% CPU software rendering. Unlike `lego-lotr-recomp` (which needed `dxbc-spirv`/`SPIRV-Cross`/`glslang` for D3D9 SM3 shaders), Te Tāone 3000 needs only a lightweight Metal fullscreen-quad upload/conversion pipeline (`RGB565`/`RGB555`/`8-bit LUT` + color key) with aspect-fit nearest-neighbor and optional MetalFX scaling.

## ADR-002: Multi-DLL Static Recompilation via `pcrecomp` & Dense 9.7 MB Rebase Layout
- **Status:** Accepted
- **Decision:** Rebase and statically lift `SC3U.exe` + 29 GZCOM director DLLs + `MSVCRT.DLL` (and optionally `UV.DLL`) into a single merged dispatch table packed into a **64 KB-aligned dense VA layout** spanning `0x00400000–0x00DB0000` (**9.7 MB**).
- **Consequences:**
  - All 34 runtime modules have full `.reloc` sections (`195,971` `HIGHLOW` fixups), eliminating the 406 overlaps caused by 29 modules sharing `0x10000000`.
  - Staying well under `host_lite.c`'s `32 MB` `RECOMP_DIRECT_MAX_SPAN` keeps **O(1) direct-mapped `recomp_lookup`** active for `RECOMP_ICALL` across GZCOM's virtual-call-heavy architecture, avoiding a 1.87 GB sparse layout that would force binary search on every virtual dispatch.
  - Because MSVC 6.0 `/GR-` disables user RTTI, function recovery seeds from PE exports + `.reloc` targets + `vtable_scan.py` + VC6 `_EH_prolog` sites.

## ADR-003: Multi-DLL `win32hle` Loader & DLL-Scoped `recomp_pe_bind2`
- **Status:** Accepted
- **Decision:** Extend `win32hle` (`module.c`, `pe_loader.c`) to host lifted DLLs natively:
  1. Raise `MAX_MODULES` from `32` to `128`.
  2. Pre-register all rebased lifted modules at fixed dense bases mapped before guest heap allocation.
  3. Implement `LoadLibraryA` / `LoadLibraryExA` (honoring `LOAD_LIBRARY_AS_DATAFILE` / `DONT_RESOLVE_DLL_REFERENCES` for `SC3U+0x7A755`), refcounted `FreeLibrary` (never unmap), `DisableThreadLibraryCalls` (no-op returning `1`), and guest export-directory `GetProcAddress`.
  4. Replace flat `recomp_pe_bind` with `recomp_pe_bind2(dll, name, ord, by_ord)` resolving `"dll!name"` host overrides → lifted module export VAs (both **code and data** exports) → system shims → fatal error on unresolved DATA imports.
  5. Sort `FindFirstFileA`/`FindNextFileA` listings case-insensitively so GZCOM's `*.dll` scan initializes plugins deterministically, and invoke `DllMain(DLL_PROCESS_ATTACH)` in static-import topological order.

## ADR-004: Hybrid MSVC 6.0 CRT — Lift `MSVCRT.DLL`, HLE `MSVCP60`/`MSVCIRT`
- **Status:** Accepted
- **Decision:** Statically lift `MSVCRT.DLL` (with `_adjust_fdiv = 0` and fail-returning stubs for its 24 unused Win9x/console/pipe/wide `KERNEL32` imports, plus optional `"msvcrt.dll!memcpy"`/`"memset"` native overrides), while HLE-shimming only the **6 symbols** actually imported from `MSVCP60.DLL` (`std::bad_alloc` ctor/copy-ctor/dtor) and `MSVCIRT.DLL` (`exception` ctor/copy-ctor/dtor) with 2 guest vtables.
- **Consequences:** Smoke-lift already proved `MSVCRT.DLL` reaches `99.48%` `.text` coverage and compiles `10/10` shards on `arm64` with `0` errors. Lifting `MSVCRT.DLL` guarantees bit-exact MSVC 6.0 `printf`/`sscanf`, x87 math, `_ftol`, LCG `rand()`, `_except_handler3` SEH, `_beginthreadex`, and all 5 CRT DATA globals (`_iob`, `_adjust_fdiv`, `_acmdln`, `_timezone`, `_daylight`) without lifting 400 KB of unused iostream code in `MSVCP60.DLL`.

## ADR-005: MSVC 6.0 C++ EH (`_EH_prolog`), `_setjmp3`, and Multi-Module POSIX EH
- **Status:** Accepted
- **Decision:**
  1. Extend `pcrecomp/tools/lift/eh32.py` to recognize VC6's `mov eax, stub; call [__imp__EH_prolog]` thunk pattern and seed unreferenced `_EH_prolog` function starts (`8,081` frames, `1,158` try-bearing `FuncInfo`s across the 34 modules).
  2. Add `_setjmp3`/`longjmp` landing pads in `drive32` for `GIMEX.DLL` (IJG libjpeg error recovery, `6` sites).
  3. Update `guest_eh_posix.c`'s `in_image()` check from `LEGOLOTR.exe`'s single span to `hle_module_of(va)` across all mapped lifted modules (keeping `fs:[0]` SEH and `fs:[0x18]` TEB self; static `.tls` parsing is unneeded).

## ADR-006: Guest-Memory DirectDraw 16bpp RGB565 Default, Dirty-Rect Metal Upload & Frame Pacing
- **Status:** Accepted
- **Decision:**
  1. Back all DirectDraw surfaces with plain guest memory (`DDSCAPS_SYSTEMMEMORY` semantics, avoiding per-blit VRAM sync bottlenecks), and **default unspecified `CreateSurface` pixel formats to 16bpp `RGB565`** (eliminating the classic Windows 32bpp-desktop inheritance bug documented in `sc3kre`).
  2. Support `RGB565`, `RGB555`, `8bpp` indexed palettes (for `.fbf` font sheets and sprites), magenta `0xF81F` color keying (`DDBLT_KEYSRCOVERRIDE`), `DDBLT_COLORFILL`, and GDI `GetDC`/`ReleaseDC` dirty-rect sync.
  3. Upload dirty rects once per present (`GZGraphicD+0x18c58`) to a Metal texture and convert/composite on GPU.
  4. **Enforce a host frame cap** (default `45`–`60` Hz via `SC3K_FPS_CAP`) because `SC3U.exe` has no internal sleep and moves the camera a fixed `32.0 px/frame`.
  5. Implement physical key-state tracking (`GetAsyncKeyState`/`GetKeyState`) and native `.cur` cursor loading (`LoadCursorFromFileA` across 113 cursors).

## ADR-007: Audio, Video, Image & Offline Network Subsystems
- **Status:** Accepted
- **Decision:**
  - **Audio:** Lift `GZSOUNDD.DLL` + `AUDIO.DLL` so Maxis's EA-XA ADPCM `.XA` decoder and `AUDIO.INI` mixer stay bit-exact, backed by a new **SDL3 CoreAudio `DirectSound` (`DSOUND.dll` `#1/#2`) HLE** (replacing `win32hle`'s SDL2-linked `dsound.c`).
  - **Video (`UV.DLL`):** Replace the 7 imported `uV_*` functions with a native FFmpeg `ea`/`eatgq` decoder for `INTRO.TGQ` (with a clean `uV_Open` fail-skip fallback during early bring-up).
  - **Images (`GIMEX.DLL`):** Lift directly as pure CPU C code (with `_setjmp3` landing pads).
  - **Network (`GZWWWD.DLL` + `SC3U` chat/CityExchange):** Stub `WSOCK32` offline (`connect` → `WSAECONNREFUSED`, `gethostbyname` → `WSAHOST_NOT_FOUND`, `WSAAsyncSelect` no-op) and fail `LoadLibraryA` for `rasapi32.dll`/`ICMP.DLL`.

## ADR-008: macOS Cocoa Main-Thread Marshaling, 64 MB Worker Thread & `QueueUserAPC`
- **Status:** Accepted
- **Decision:** Mirror `lego-lotr-recomp`'s `main_macos.c` threading model: reserve macOS thread 0 exclusively for Cocoa, `SDL_Init`, `SDL_Window`, `CAMetalLayer`, cursors, and `SDL_PollEvent`; execute lifted guest threads on worker pthreads (`64 MB` main game stack, `sigaltstack` + `SIGBUS`/`SIGSEGV` handlers) synchronized by `win32hle`'s cooperative machine lock. Implement real per-thread `QueueUserAPC` queues (drained in alertable `SleepEx`/`WaitForSingleObjectEx` returning `WAIT_IO_COMPLETION`) and cooperative `SuspendThread` for `cGZThread`.

## ADR-009: Clean-Room IP Hygiene, Zero-Asset Git Policy & Reference Boundaries
- **Status:** Accepted & Enforced
- **Decision:** Keep all game installs (`work/game/`), `/Users/pradeesh/Downloads/` (read-only), external clones (`work/refs/`), lifted C shards, catalogs, and build outputs outside Git, gating every commit with `audit_repo.py .`. Use `elishacloud/dxwrapper` and MIT `nanofives/sc3kre` strictly as behavioral/architectural references; NEVER vendor LGPL `sc3k-gzcom-dll` headers, Windows injection code, or GOG `ddraw.dll` binaries.

## ADR-010: Lean C/C++ Engineering (`cpp-lean`), Potato Mode (`potato-mode`) & Agent Routing
- **Status:** Accepted
- **Decision:** Enforce [`.agents/skills/cpp-lean/SKILL.md`](../.agents/skills/cpp-lean/SKILL.md) (`-Wall -Wextra -Werror`, why-only comments, automated selftests, `tools/lint_cpp.sh`) and [`.agents/skills/potato-mode/SKILL.md`](../.agents/skills/potato-mode/SKILL.md) (measurement-backed `SC3K_POTATO=1` tuning) across planning, implementation, and review. Route deep RE/EH/Metal/multi-DLL work to Antigravity / Claude, focused subsystem reviews to Codex, and self-contained grunt tasks to `opencode2` (config default `opencode-go/deepseek-v4.1-flash`, omitting `--model` and `--effort`).

---

## Implemented in Phase 1–2

Measured results are in [ANALYSIS.md](ANALYSIS.md).

## ADR-011: Verified 9.7 MB Dense Rebase Layout (`0x00400000–0x00DA7000`)
- **Status:** Implemented
- **Decision:** The `31` runtime modules sit at fixed 64 KB-aligned bases from `SC3U.exe` at `0x00400000` to `MaxisAddOn.dll` at `0x00DA0000`, ending at `0x00DA7000` with `0` overlaps (`work/lifted/dense_layout.json`). Lifted DLLs are registered at these bases before the guest heap initialises.
- **Consequences:** The span stays under `RECOMP_DIRECT_MAX_SPAN` (`32 MB`), so `recomp_lookup` remains an `O(1)` direct-mapped table for every indirect call and vtable dispatch.

## ADR-012: `IDirectSound3DBuffer` / `IDirectSound3DListener` as Real COM Objects
- **Status:** Implemented
- **Decision:** `sc3k_audio.c` answers `QueryInterface(IID_IDirectSound3DBuffer)` and `QueryInterface(IID_IDirectSound3DListener)` with real guest COM objects (own vtable, refcount, and a reference on the owning buffer), and answers `IKsPropertySet` with `E_NOINTERFACE`.
- **Rationale:** `GZSOUNDD.DLL+0x91F5` uses the 3D buffer pointer without checking the `HRESULT`, so a stubbed failure crashes before the Main Menu. `IKsPropertySet` is checked by the game and can safely be refused.

## ADR-013: Synchronous `WM_SIZE` / `WM_MOVE` from `CreateWindowEx`
- **Status:** Implemented
- **Decision:** `user32.c` `create_window()` sends `WM_SIZE` and `WM_MOVE` synchronously to the new window's procedure (as Windows does) instead of posting them.
- **Rationale:** SC3U records its window geometry from these messages during `CreateWindowEx` and relies on it before its first message pump; posted copies arrive too late.

## ADR-014: Machine-Lock-Free Input Queue + `hle_set_pump_hook`
- **Status:** Implemented
- **Decision:** `sc3k_input.c` receives SDL3 events on the Cocoa main thread into a bounded `512`-event queue guarded only by its own short mutex, so thread 0 never takes the guest machine lock. The guest thread drains it through `hle_set_pump_hook(flush_guest_input)` when its message queue is empty, and before `GetKeyState`/`GetAsyncKeyState`/`GetCursorPos`, turning events into `USER32` messages and physical key state.
- **Rationale:** Thread 0 also serves synchronous cursor and window calls from the guest; taking the machine lock there deadlocks. Draining on the guest thread keeps message order and polled key state consistent.

---

## Implemented in Phase 3

Measured results are in [ANALYSIS.md](ANALYSIS.md) §6.

## ADR-015: Dedicated Triple-Buffered Metal GPU Thread, Sharp-Bilinear + CAS, `.fbf` GPU Glyphs, and `kCGColorSpaceSRGB` ColorSync Layer
- **Status:** Implemented
- **Decision:** Presentation moves to a dedicated `sc3k-gpu` pthread. A mailbox triple buffer connects it to the guest thread, and a 3-slot `dispatch_semaphore_t` ring (with `maximumDrawableCount = 3`) bounds frames in flight. The default scale mode is `sharp` (Sharp-Bilinear + CAS); `integer`, `nearest`, `linear`, and `metalfx` remain. The game's `.fbf` text is redrawn by an instanced Metal glyph pass from per-surface glyph records, and the layer is tagged `kCGColorSpaceSRGB`.
- **Rationale:** Neither the guest thread nor the Cocoa main thread waits on GPU completion. Non-integer HiDPI scaling stays crisp without nearest-neighbour shimmer. Text is rendered at drawable resolution instead of being upscaled from `1024x768`. ColorSync gives correct colour on wide-gamut displays.
- **Consequences:** Glyph state has its own lock (`g_glyph_mx`, ordered before the bridge lock). On thread 0 the glyph path only re-sends records the guest already latched and never touches guest memory. `--no-gpu-thread` and `--no-gpu-glyphs` restore the Phase 2 paths.

## ADR-016: Fail-Closed Post-Lift C Hooks (`tools/sc3k_hooks.py`) for `512–1024` Big Cities & QoL (Replacing Windows Injection)
- **Status:** Implemented
- **Decision:** Big Cities and simulation and camera QoL are applied as source edits to the freshly lifted C shards (`98` hooks in `17` shards), calling into `sc3k_mods.c`. Each hook names its module and RVA and the exact instruction text it expects. A mismatch, a missing site, or a wrong `anchor16` read count (`48`) aborts the run, and `--verify` checks a tree without writing.
- **Rationale:** Windows mods patch bytes through DLL injection and patch caves, which neither exist in nor fit a static recompilation. Editing the lifted C keeps every change reviewable and tied to one guest instruction, and a later re-lift cannot silently drop one.
- **Consequences:** Hook bodies treat all guest data as untrusted: bounded `MEM*` reads (`hle_vm_readable_bytes`), 64-bit extent arithmetic, and size caps, falling back to the game's own value on anything unexpected.

## ADR-017: Clean-Room Modern Camera (With Edit-Box Focus Guard) & Native AppKit `Cmd+,` Settings / Spaces Fullscreen
- **Status:** Implemented
- **Decision:** `W`/`A`/`S`/`D` pan as the arrows, `Q`/`E` rotate as `PageUp`/`PageDown`, middle-mouse drags as the right button, and wheel / trackpad fractions integrate into zoom taps. Sideways wheel or two-finger sideways scroll holds `Left`/`Right` down for a short deadline instead of tapping it, because the camera reads the arrows' polled state rather than the key message (scrolling right pans right, and a live swipe keeps feeding the hold). The guest thread decides each key's meaning: letters stay letters while a `GZWin` edit box has focus, and the held arrow is released when its deadline passes, on focus loss, or when the camera turns off, and the pan only presses an arrow nothing else holds (the A/D and plain-arrow aliases included) and only releases the one it pressed. Focus loss, minimise, or hide releases every held key and the `M3` drag and clears both wheel fractions. The host adds a native menu bar, a `Cmd+,` Settings panel that applies live and persists to `sc3k_native_settings.ini`, and native Spaces fullscreen on `Cmd+Return` / `Alt+Return` / `F11`.
- **Rationale:** The control scheme follows `UncleUncleRj/SC3K-ModernCamera` (GPL-3.0) but was reimplemented clean-room on the HLE input queue, without its code or injection. Only the guest can see edit-box focus, and key releases never arrive after the window loses focus.
- **Consequences:** Host hotkeys never reach the guest. A live Settings change runs `sc3k_mods_apply_config` on thread 0, which re-sends glyphs (ADR-015) and rewrites the five `SIMSPR` `.rdata` scroll-step floats and the drag dead zone in place.

## ADR-018: GNU GPLv3 (`GPL-3.0-or-later`) First-Party Licensing & Original Aotearoa Harbour `.icns` Bundle Icon
- **Status:** Implemented
- **Decision:** First-party Te Tāone 3000 code and the original bundle icon (`assets/TeTaone3000.icns`, built by `tools/make_icns.sh` with `sips` + `iconutil`) are licensed `GPL-3.0-or-later` ([`LICENSE`](../LICENSE)). Vendored `third_party/pcrecomp/` keeps its MIT license.
- **Rationale:** GPLv3 keeps derived builds of the recompilation open and is compatible with the MIT runtime. An original icon avoids shipping any EA/Maxis artwork.
- **Consequences:** `THIRD_PARTY.md` records the split. The icon is optional at build time (`CMakeLists.txt` uses it only if present).

## ADR-019: Vector Re-Rasterized `.fbf` Text (`glyph_mode = vector`) With Bitmap-Ink Erase
- **Status:** Implemented
- **Decision:** The GPU glyph overlay (ADR-015) now redraws text from system vector faces at drawable resolution. Each glyph record carries its character (`SC3K_GLYPH_HAS_CHAR | ch` in `flags`) and each sheet its `.fbf` cell table. `sc3k_vglyph.mm` picks up to three CoreText faces per sheet by fitted soft-IoU against the sheet's ink (for example `Arial-BoldMT` or `Tahoma-Bold` for `main9`/`main10`, `TimesNewRomanPSMT` for `Serif17`, `ComicSansMS` for `title12`). It fits each glyph to its bitmap ink box: a font-wide baseline, cap height and stroke weight, and a per-glyph centre and width. Glyphs are shelf-packed into an `R8` atlas per output scale. A Metal erase pass replaces the game's own bitmap ink under each vector glyph with the nearest clean pixel of the same cell, then the text pass blends coverage. Glyphs no face resembles (placeholder boxes, icons), multicolour sheets (`systemloadsave*.fbf`), and exactly 1:1 output stay bitmaps. The `glyph_mode = vector|bitmap` setting (`SC3K_GLYPH_MODE`, and a checkbox in the Settings panel) defaults to `vector` and applies live.
- **Rationale:** A 9–10 px bitmap font at a non-integer scale such as `1024x768 -> 1440x1080` (`1.40625x`) can only look blocky or soft, which reads as "low resolution". Fitting vector glyphs to the bitmap ink keeps the game's metrics, spacing and clipping, with no EA font data in git. Without the erase pass, the nearest-scaled bitmap shows around the sharper outline.
- **Consequences:** Face matching runs once per registered sheet (tens of milliseconds, before the presenter lock). Present cost is unchanged within noise. Text is drawn in close system faces rather than the original Maxis bitmaps. `bitmap` restores the ADR-015 look.

## ADR-020: Native Sprite Loader, Highway Speed, and Opt-In NOPAUSE Hooks
- **Status:** Implemented; live behavior pending
- **Decision:** Expose sprite loader budget/sleep and highway speed as bounded native settings. NOPAUSE stays off by default and skips only the paired Budget, Preferences, landmark/reward, and city-view pause calls while those windows are counted; Query remains stock because its code holds the city lock.
- **Rationale:** The tuning sites are single lifted instructions with verified source expectations. Keeping Query paused avoids mutating city state while the query dialog reads it.
- **Consequences:** `spr_budget`, `spr_sleep_us`, `hwy_speed`, and `sim_nopause` are persisted in the native settings INI and can be overridden with `SC3K_SPR_BUDGET`, `SC3K_SPR_SLEEP_US`, `SC3K_HWY_SPEED`, and `SC3K_NOPAUSE`. Live rotation, scrolling, and date-advance checks remain required.
