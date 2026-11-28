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
