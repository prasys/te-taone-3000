# SimCity 3000 Unlimited — Phase 0 Exploration & Feasibility Blueprint

**Target:** SimCity 3000 Unlimited (GOG `2.0.949(a)`)  
**Host Goal:** Native 64-bit Apple Silicon (`arm64` macOS + `SDL3` + `Metal.framework`) static recompilation via `pcrecomp` + `win32hle` (**zero Wine, zero Rosetta 2, zero MoltenVK, zero Vulkan**)  
**Reference Architecture:** [`lego-lotr-recomp`](../) sibling workspace (`staghorn`), [`elishacloud/dxwrapper`](https://github.com/elishacloud/dxwrapper), and [`nanofives/sc3kre`](https://github.com/nanofives/sc3kre)

---

## 1. Executive Feasibility Verdict: **GO (High Feasibility)**

Static recompilation of SimCity 3000 Unlimited to a native 64-bit `arm64` macOS executable is **strongly feasible** and mechanically simpler on the CPU/GPU front than `lego-lotr-recomp`, provided we implement a targeted set of **multi-DLL**, **MSVC 6.0 EH**, and **2D DirectDraw/GDI** extensions in `pcrecomp` / `win32hle`.

### Why It Works Cleanly
1. **Zero DRM, Zero Packers, Zero Obfuscation:** All 36 PE files in `Apps/` are clean, standard 32-bit `i386` `WINDOWS_GUI` executables/DLLs (`0/36` packed or DRM-protected; SafeDisc driver names appear only as inert string-table entries in `SC3U.exe` `.data`).
2. **100% Relocatable Runtime Graph:** Every runtime binary (`SC3U.exe` + 29 GZCOM DLLs + `UV.DLL` + 3 MSVC 6.0 CRT DLLs = **34 modules**, `6.05 MB` of `.text` total) contains a full `.reloc` table (`195,971` `HIGHLOW` fixups). All 34 modules pack into a single **9.7 MB** dense virtual address span (`0x00400000–0x00DB0000`), preserving `win32hle`'s **O(1) direct-mapped `recomp_lookup`** table.
3. **Proven Lifter & Apple Silicon Compile Pipeline:** A live 4-module smoke-lift (`SC3U.exe`, `GZGraphicD.dll`, `SIMCITY.DLL`, `MSVCRT.DLL`) produced **0 lift errors**, **0 `UNIMPLEMENTED` instructions in game code**, **95.4%–99.5% lifted `.text` coverage**, and **59/59 C shards compiling cleanly with `clang -arch arm64` (0 errors)**.
4. **100% 2D Software Renderer (`DDRAW` + `GDI32`):** Despite GOG bundling a modern `ddraw.dll` (`DDrawCompat v0.5.3`) with D3D symbols inside the wrapper, **no game binary imports Direct3D or DirectInput**. The engine renders entirely in software to 16bpp `RGB565` surfaces (`iso+0x74` → `iso+0x4ec`) and presents via one `IDirectDrawSurface::Blt` per frame (`GZGraphicD+0x18c58`). No shader compiler (`dxbc-spirv`/`SPIRV-Cross`/`glslang`) is needed.
5. **Byte-Identical Engine Knowledge from `nanofives/sc3kre`:** Hash verification confirms all **29/29 GZCOM director DLLs** and `UV.DLL` in our GOG `2.0.949(a)` install are **byte-identical** to the April 2000 Maxis build documented in `sc3kre` (MIT-licensed original RE docs), with only an 8-byte resolution-path delta in `SC3U.exe`.

### Main Engineering Challenges (All Bounded & Actionable)
1. **Multi-DLL Guest Runtime (`win32hle`):** `SC3U.exe` dynamically discovers and loads **29 GZCOM plugin DLLs** via `FindFirstFileA("*.dll")` + `LoadLibraryA` + `GetProcAddress("GZDllGetGZCOMDirector")`. Currently `win32hle` caps `MAX_MODULES` at `32`, refuses to execute loaded DLLs, binds imports in a flat name namespace without data exports, and checks a single image range in `guest_eh_posix.c`.
2. **MSVC 6.0 `_EH_prolog` C++ Exception Handling:** The 34 modules contain **8,081 `_EH_prolog` frames** and **1,158 try-bearing `FuncInfo`s** (`1,033` `_CxxThrowException` sites). `pcrecomp/tools/lift/eh32.py` does not yet recognize VC6's `mov eax, stub; call _EH_prolog` IAT-thunk prologue, causing the smoke lift to register only 6/159 catch frames in `SC3U.exe` and 0/18 in `GZGraphicD.dll`.
3. **Host Frame Pacing & Input Semantics:** The original engine has **no frame limiter** (fullscreen relied on `Flip(DDFLIP_WAIT)`) and scrolls the camera **32 px per frame**, while checking physical keys via `GetAsyncKeyState`/`GetKeyState`. Without a host frame cap (~45–60 Hz) and real key-state polling, Apple Silicon execution would run thousands of FPS and become uncontrollable.

---

## 2. Target Binary Architecture & Module Matrix

### 2.1 File Inventory (`work/game/Apps/`, 36 PEs = 12.06 MB)

| Category | Count | Modules | Linker / Timestamp | Scope for Recomp |
|---|---:|---|---|---|
| **Main EXE** | 1 | `SC3U.exe` (`1,155,072` B, `.text` `841,685` B, SHA-256 `42e30ce0...`) | MSVC 6.0 / 2022-11-15 (GOG 2.0.949) | **Lift** (exports `GZDllGetGZCOMDirector`; GZCOM shell) |
| **Gonzo Framework DLLs** | 9 | `GZServiceD.dll`, `GZResourceD.dll`, `GZGraphicD.dll`, `GZWIND.DLL`, `GZTOOLSD.DLL`, `GZSOUNDD.DLL`, `GZWWWD.DLL`, `AUDIO.DLL`, `GIMEX.DLL` | MSVC 6.0 / 2000-04-19 | **Lift** (each exports only `GZDllGetGZCOMDirector`) |
| **Simulation & UI DLLs** | 20 | `SIMUI.DLL`, `SIMBABLD.DLL` (`0x12000000` base), `SIMSPR.DLL`, `SIMRCI.DLL`, `SIMMISC.DLL`, `SIMDSTR.DLL`, `SIMADV.DLL`, `SIMINIT.DLL`, `STRTSIM.DLL`, `SIMNTWRK.DLL`, `SIMGEOM.DLL`, `SIMUTIL.DLL`, `SIMDIRT.DLL`, `SIMSERV.DLL`, `SIMECO.DLL`, `SimTransit.dll`, `SCENARIO.DLL`, `SIMCITY.DLL`, `simvariables.dll`, `MaxisAddOn.dll` | MSVC 6.0 / 2000-04-19 | **Lift** (each exports only `GZDllGetGZCOMDirector`) |
| **Movie Player DLL** | 1 | `UV.DLL` (`140,288` B, `.text` `73,538` B, `IDCT_DAT`/`UVA_DATA` sections, static MSVC 5 CRT) | MSVC 5.10 / 1999-05-20 | **HLE / Replace** (or lift; 14 `uV_*` exports, `SC3U` imports 7) |
| **MSVC 6.0 CRT DLLs** | 3 | `MSVCRT.DLL` (`266,293` B), `MSVCP60.DLL` (`401,462` B), `MSVCIRT.DLL` (`77,878` B) | MSVC 6.0 / 1998–1999 | **Lift `MSVCRT.DLL`**; **HLE `MSVCP60`/`MSVCIRT`** (only 6 symbols used) |
| **Companion Tool** | 1 | `Baapp.exe` (Building Architect Plus, `647,168` B, no `.reloc`) | MSVC 6.0 / 2022-11-15 | **Out of scope** (standalone app, non-relocatable at `0x400000`) |
| **GOG Wrapper** | 1 | `ddraw.dll` (`DDrawCompat v0.5.3`, `2,824,704` B, TLS + SafeSEH + GuardCF) | MSVC 14.40 / 2024-07-02 | **Replace** with native `win32hle` + Metal DirectDraw HLE |

*(Outside `Apps/`: `language_setup.exe` is UPX-packed GOG packaging; `ScenarioCreator/*.mde` are MS Access databases; `SimUtil2.dat` is data.)*

### 2.2 Structural Characteristics & Rebase Plan

- **Metadata absence:** Zero `IMAGE_TLS_DIRECTORY`, zero `LOAD_CONFIG` / SafeSEH / `/GS` security cookies, zero delay-load imports, and zero forwarded exports across all 34 runtime images.
- **RTTI Disabled (`/GR-`):** Running `pcrecomp/tools/cpp/rtti.py` confirms MSVC 6.0 RTTI is off across the game binaries (only 6–9 CRT exception `TypeDescriptor`s and 1 `type_info` COL per module; `SC3U.exe` adds `cFrameworkException` and `cRZExceptionBase`). Function recovery must therefore rely on **PE exports + `.reloc` data/code targets + `vtable_scan.py` + `_EH_prolog` prologue seeds**, not RTTI.
- **Collision & Dense Rebase Layout:** 29/30 game DLLs share the linked base `0x10000000` (`SIMBABLD.DLL` uses `0x12000000`), creating **406 pairwise overlaps**. A naive linked-base-preferred layout spans **1.87 GiB** (`0x00400000–0x78121000`), which breaks `host_lite.c`'s **32 MB `RECOMP_DIRECT_MAX_SPAN`** limit and forces slow `bsearch()` on every `RECOMP_ICALL`. Using a **64 KB-aligned dense layout** (`work/analysis/smoke_lift/dense_layout.json`), all 34 runtime modules fit cleanly inside **9.7 MB** (`0x00400000–0x00DB0000`):
  - `SC3U.exe`: `0x00400000`
  - `MSVCRT.DLL` / `MSVCP60.DLL` / `MSVCIRT.DLL`: `0x00520000` / `0x00560000` / `0x005D0000`
  - `UV.DLL`: `0x005F0000`
  - `GZServiceD`..`GZWWWD`, `AUDIO`, `GIMEX`: `0x00620000–0x007B0000`
  - `SIMCITY`..`MaxisAddOn`: `0x007D0000–0x00DA0000` (ending `< 0x00DB0000`)

### 2.3 GZCOM Star Import Graph & Boot Discovery

- **Static import graph is a star:** Not a single game DLL statically imports another game DLL. Across all 32 Maxis binaries, **92 of 93 internal import edges** target the 3 CRT DLLs; the sole static game-to-game edge is **`SC3U.exe -> UV.DLL`** (7 `uV_*` functions: `uV_Open`, `uV_Close`, `uV_Stop`, `uV_Pause`, `uV_SetAudioVolume`, `uV_is_Playing`, `uV_Play_FromHandle`).
- **Dynamic plugin discovery (`SC3U.exe 0x0040B0D0..0x0048A652`):**
  1. `SC3U.exe` checks `Components\`, else enumerates `<exe_dir>\*.dll` via `FindFirstFileA`/`FindNextFileA`.
  2. Skips SafeDisc filenames (`CLCD16.DLL`, `CLCD32.DLL`, `DPLAYERX.DLL`, `DRVMGT.DLL`).
  3. Calls `LoadLibraryA(path)` → `GetProcAddress(h, "GZDllGetGZCOMDirector")` → invokes director → calls `director->vtbl[3](GZCOM*, path)` to register `GZCLSID -> factory` in a BST (`director+0x14`).
  4. Non-director DLLs (`MSVCRT`, `MSVCP60`, `MSVCIRT`, `UV`, `ddraw`) fail `GetProcAddress` and are cleanly `FreeLibrary`d.
- **Data-only resource probe:** `SC3U+0x0047A755` calls `LoadLibraryExA(name, 0, DONT_RESOLVE_DLL_REFERENCES | LOAD_LIBRARY_AS_DATAFILE)` + `LoadStringA(h, 100000, ...)` (XOR-obfuscated string check).

---

## 3. Live Smoke-Lift & Apple Silicon Compile Proof

Four representative modules (`SC3U.exe`, `GZGraphicD.dll`, `SIMCITY.DLL`, `MSVCRT.DLL`) were rebased via `pcrecomp/tools/pe/rebase.py`, cataloged (`vtable_scan.py` + `disasm32.py` + `drop_garbage`), lifted (`drive32.lift_image`, `split=400`), and compiled using Apple clang 17.0.0 (`-arch arm64 -O2 -g0 -fwrapv -ffp-contract=off -fno-strict-aliasing -DRECOMP_GENERATED_CODE -DRECOMP_LOCAL_REGS -DRECOMP_X87_LOCAL -DRECOMP_X87_RING`):

| Metric | `SC3U.exe` | `GZGraphicD.dll` | `SIMCITY.DLL` | `MSVCRT.DLL` |
|---|---:|---:|---:|---:|
| `.text` bytes | 841,685 | 116,746 | 70,566 | 181,269 |
| Catalog entries (starts + aliases) | 14,668 | 1,611 | 1,461 | 3,323 |
| Dropped non-MSVC garbage | 2 | 0 | 1 | 1 |
| Lift errors (`drive32`) | **0** | **0** | **0** | **0** |
| Lifted `.text` coverage | **95.445%** (95.857% excl. pad) | **98.463%** (98.739% excl. pad) | **99.049%** (99.381% excl. pad) | **99.483%** (99.485% excl. pad) |
| `UNIMPLEMENTED` instructions | **0** | **0** | **0** | 5 (`fnstenv`×2, `fldenv`×2, `aam`×1) |
| Generated C shards + dispatch | 37 + 1 | 5 + 1 | 4 + 1 | 9 + 1 |
| **`clang -arch arm64` pass / fail** | **38 / 0** (21.0 s wall) | **6 / 0** (3.5 s wall) | **5 / 0** (4.1 s wall) | **10 / 0** (5.4 s wall) |
| `catch` frames registered (`eh32`) | 6 *(vs ~159 try-FuncInfos)* | 0 *(vs 18)* | 0 *(vs 20)* | 26 (SEH3) |

- **Instruction set profile:** Pure integer + x87 FPU + string ops (`rep movsd/stos*`) + `cpuid`/`rdtsc` + legacy Win9x CMOS port reads (`out 0x70`/`in 0x71`, safely no-oped in CPU-speed probes). **Zero MMX, SSE, or 3DNow! instructions** in the game binaries.
- **`MSVCRT.DLL` `UNIMPLEMENTED` breakdown:** `fnstenv`/`fldenv` appear only inside dead Pentium FDIV-bug workaround code (`_adj_fdiv*`, never executed when `_adjust_fdiv == 0`); `aam` is a 1-byte misaligned decode artifact inside `scanf` (`_input`).
- **Full 34-module extrapolation:** `6.05 MB` `.text` → ~4 min total disassembly + lift, **~1–1.5 min wall compile** on 10 cores (~220 MB C, ~330 MB `.o`).

---

## 4. Critical Gaps vs `lego-lotr-recomp` & Required Extensions

Unlike `LEGOLOTR.exe` (single MSVC 2010 `/MT` image, static TLS, D3D9 SM3, XAudio2, DirectInput8), SimCity 3000 is a multi-DLL MSVC 6.0 `/MD` + DirectDraw 2D application.

### 4.1 Lifter & Seeding Fixes (`pcrecomp`)
1. **VC6 `_EH_prolog` Recognition (`tools/lift/eh32.py` + seeding):**
   - `eh32.frame()` must accept `[mov eax, imm32; call T]` where `T` is a `jmp [IAT]` thunk resolving to `_EH_prolog` (or matching MSVCRT's `_EH_prolog` byte sequence), returning `_cxx_frame(md, read, handler=imm32, off=4)`.
   - Seed all `mov eax, imm32; call _EH_prolog` locations during cataloging (`SC3U.exe` has 81 unreferenced COMDAT functions with this prologue, accounting for ~28 KB of its remaining 4.3% gap).
2. **`_setjmp3` / `longjmp` Landing Pads (`GIMEX.DLL`):**
   - `GIMEX.DLL` embeds IJG libjpeg 6 with 6 `_setjmp3`/`longjmp` sites. Mark post-`_setjmp3` return addresses as resume labels (`RECOMP_EH_FRAME` pattern) and route `longjmp` through `recomp_eh_resume`.

### 4.2 Multi-DLL `win32hle` & `guest_eh_posix.c`
1. **Raise `MAX_MODULES` (`module.c`):** Increase from `32` to `128` (34 lifted images + ~20 system pseudo-modules + probes).
2. **Lifted-DLL Registry, `LoadLibraryA/ExA`, `GetProcAddress` (`module.c`):**
   - Pre-register all rebased lifted modules (`name, base, span, entry_rva, export_rva, import_rva, part_dispatch`) and map them at fixed dense bases (`0x00400000–0x00DB0000`) before guest heap reservation.
   - `LoadLibraryA` binds IAT and runs `DllMain(base, DLL_PROCESS_ATTACH, 0)` once via `hle_call_guest`. `LoadLibraryExA` with `LOAD_LIBRARY_AS_DATAFILE` / `DONT_RESOLVE_DLL_REFERENCES` returns the mapped base without calling `DllMain`.
   - `GetProcAddress` on a lifted module binary-searches its guest `IMAGE_EXPORT_DIRECTORY` (`AddressOfNames` → `AddressOfNameOrdinals` → `AddressOfFunctions`), checking host `"dll!name"` overrides first.
   - `FreeLibrary` refcounts without unmapping (`SC3U.exe` probes and frees `MSVCRT`/`ddraw`/`UV`). Implement `DisableThreadLibraryCalls` as a returning-1 no-op.
3. **DLL-Scoped IAT Binding & Data Exports (`pe_loader.c`):**
   - Replace flat `recomp_pe_bind(img, resolve(name))` with `recomp_pe_bind2(img, resolve(dll, name, ord, by_ord))` resolving in order: host `"dll!name"` override → lifted-module export VA (handles both **code and data** exports) → system shim → fail-fatal for unresolved DATA imports.
4. **Topological `DllMain` & Merged Dispatch:**
   - Run CRT `DllMain` (`MSVCRT.DLL` at RVA `0x17FD`, initializing `_getptd`, `HeapCreate`, `TlsAlloc`, locale) before `UV.DLL` and `SC3U.exe`; game GZCOM DLLs attach on demand inside `LoadLibraryA`. Concatenate all module dispatch tables into one sorted `recomp_dispatch_table` (within the 32 MB dense span so `host_lite.c`'s O(1) table stays active).
5. **Multi-Module EH Range (`guest_eh_posix.c`):**
   - Replace `LEGOLOTR`'s hard-coded `[0x400000, 0x19E6000)` `in_image()` check with `hle_module_of(va)` (or the dense `[0x400000, 0xDB0000)` span). No static `.tls` parser is needed, though `fs:[0]` (SEH) and `fs:[0x18]` (TEB self) remain mandatory.

### 4.3 MSVC 6.0 CRT Strategy: Lift `MSVCRT.DLL`, HLE `MSVCP60`/`MSVCIRT`
- Across all 30 runtime consumer modules, only **124 distinct CRT symbols** are imported (zero ordinals): **118 from `MSVCRT.DLL`** (including 5 DATA exports: `_iob`, `_adjust_fdiv`, `_acmdln`, `_timezone`, `_daylight`), **3 from `MSVCP60.DLL`** (`std::bad_alloc` ctor/copy-ctor/dtor), and **3 from `MSVCIRT.DLL`** (`exception` ctor/copy-ctor/dtor). No STL containers, iostreams, or user vtables cross DLL boundaries.
- **Decision:**
  - **Lift `MSVCRT.DLL`** (proven 99.48% coverage, 0 compile errors): yields bit-exact VC6 `printf`/`sscanf`, x87 math, `_ftol`, MSVC `rand()` LCG, `_except_handler3`/`__CxxFrameHandler` SEH, `_iob` layout, and `_beginthreadex`, with optional `"msvcrt.dll!memcpy"` native overrides later. Keep `_adjust_fdiv = 0` and bind its 24 unused Win9x/console/pipe/wide `KERNEL32` imports to fail-returning stubs.
  - **HLE `MSVCP60.DLL` + `MSVCIRT.DLL`:** Implement the 6 `__thiscall` exception/bad_alloc methods + 2 guest-memory vtables (`??_7bad_alloc@std@@6B@`, `??_7exception@@6B@`), avoiding lifting a 400 KB C++ iostream DLL for 6 symbols.

### 4.4 External Win32 Surface & Threading Gaps

Across 12 Win32 DLLs (`269` unique OS symbols, `1,409` sites) + `UV.dll` (`7` symbols):
- **Already covered by `win32hle`:** ~246 symbols (including `DSOUND #1/#2`, core `KERNEL32`/`USER32`/`GDI32`/`ADVAPI32`/`WINMM`/`SHELL32`/`VERSION`/`OLE32`).
- **23 missing OS shims to implement:**
  - `KERNEL32` (4): **`QueueUserAPC`** (real per-thread queue drained in alertable `SleepEx`/`WaitForSingleObjectEx` returning `WAIT_IO_COMPLETION = 0xC0`, required by `cGZThread`), cooperative **`SuspendThread`**, `LoadLibraryExA`, `DisableThreadLibraryCalls`.
  - `USER32` (9): **`LoadCursorFromFileA`** (for 113 `.cur` cursors under `Apps/Res/`), `GetDoubleClickTime`, `FindWindowExA`, `SystemParametersInfoA`, `GetScrollPos`/`SetScrollPos`/`GetScrollRange`/`SetScrollRange`/`ShowScrollBar`.
  - `GDI32` (5): **`GetCharWidthA`**, **`GetCharABCWidthsA`**, **`ExtTextOutA`**, `SetMapMode`, `UnrealizeObject`.
  - `IMM32` (1): `ImmGetDefaultIMEWnd` (return 0/stub if IME unused).
  - `WSOCK32` (4 missing from `wsock32.c`): `__WSAFDIsSet`, `accept`, `getpeername`, `shutdown` (offline stubs).
- **Determinism & Registry:** Sort `FindFirstFileA`/`FindNextFileA` results case-insensitively so GZCOM plugin discovery order is deterministic. Seed `HKLM\Software\Electronic Arts\Maxis\SimCity 3000 Unlimited\{InstalledPath, ScenarioCreator, Language=1033}`.

---

## 5. Graphics, Audio, Video, `dxwrapper` & `nanofives/sc3kre` Learnings

### 5.1 Rendering Pipeline & DirectDraw Contract
- **Software-to-Primary Pipeline:** `SIMSPR` / `SIMDIRT` / `SIMUI` draw into 16bpp **RGB565** guest-memory render targets (`iso+0x74` → `iso+0x4ec`), then `GZGraphicD.dll` (`0x10018c58`) calls `IDirectDrawSurface::Blt` once per frame onto the primary surface (`DDBLT_KEYSRCOVERRIDE` magenta `0xF81F`, `DDBLT_COLORFILL`, `DDBLT_WAIT`). `GZServiceD.dll` draws text via 8bpp `.fbf` bitmap font sheets (`0x10006e54`) with 16-entry color ramps and GDI metrics (`GetCharABCWidthsA`).
- **Critical `CreateSurface` Rule:** In the original Windows code (`GZGraphicD+0x19273`), 16bpp `CreateSurface` leaves `ddpfPixelFormat` unspecified (`dwFlags = 7`), inheriting the primary display format (which broke windowed mode on 32bpp Windows desktops). Our DirectDraw HLE must **default unspecified `CreateSurface` calls to 16bpp RGB565** (while supporting RGB555, 8bpp indexed, and explicit 32bpp passthrough).
- **System-Memory Fast Path:** `sc3kre` measured that forcing `DDSCAPS_SYSTEMMEMORY` triples throughput on modern GPUs by avoiding per-blit VRAM syncs; our guest-memory DirectDraw surfaces naturally have zero per-blit GPU round trips and upload only dirty rects once per frame to Metal.

### 5.2 Insights from `elishacloud/dxwrapper` (Reference Only)
- **Adopt conceptually:** `dxwrapper/ddraw/` (`IDirectDrawSurfaceX`) models a clean unified backing surface across COM interfaces v1–v7, tracking format masks, color keys, palette/clipper attachments, lock refcounts, and dirty rects; `PalettePixelShader` / `ColorKeyPixelShader` confirm doing 8-bit LUT + 555/565 + color-key expansion in a simple fragment shader on upload.
- **Do NOT port:** `dxwrapper`'s D3D9 device/swapchain backend, `DdrawWriteToGDI` / `DdrawReadFromGDI` Windows hooks, `D3DKMT` calls, or GOG's `DDrawCompat.ini` AppCompat hacks (`DWM8And16BitMitigation`, `8And16BitAggregateBlts`, `SupportedREsolutions` typo).

### 5.3 Clean-Room Learnings from `nanofives/sc3kre` (MIT)
- **Licensing & Clean-Room Hygiene:** `sc3kre` is MIT-licensed original RE documentation (`re/analysis/`, `verify/`, `functions.csv`) containing zero EA binaries or decompiled code. It explicitly excludes the third-party LGPL `sc3k-gzcom-dll` headers — **we must likewise keep LGPL headers and Windows injection/patch-cave code out of our repo**. All `sc3kre` `0x1000xxxx` addresses must be converted to `module + RVA` + our dense rebase offset.
- **Mandatory Host Rules Discovered in `sc3kre`:**
  1. **Mandatory Frame Limiter:** `SC3U.exe` (`0x0046135a`) has no frame sleep and scrolls **32.0 px/frame**; cap presentation (~45–60 Hz) so camera speed matches the original game.
  2. **Physical Key Polling:** Camera arrow/edge scrolling polls `GetAsyncKeyState`/`GetKeyState` rather than `WM_KEYDOWN` messages; our SDL3 input bridge must update real key-state arrays.
  3. **Latent Engine Bugs to Guard:** `8×8` Grid-B bucket index rounds up to `8` at the far edge (`SIMSPR`), and dirty-grid cell truncation hits a `SIMDIRT` write AV on non-divisible viewport widths (`ceil(extent/count)` + rect clamping fixes both cleanly).
  4. **1000 ms Sim Clock:** `SIMCITY` (`0x10009d98`) polls a 1000 ms timer causing multi-day jumps at speed 4; optional Phase 4 host timer pacing at 50 ms smooths date progression cleanly.

### 5.4 Audio, Video, Image & Network Subsystems
- **Audio (`GZSOUNDD.DLL` + `AUDIO.DLL`):** `Res/Sound/` holds 814 `.XA` (EA-XA ADPCM) + 30 `.WAV` files configured by `AUDIO.INI`. Lifting `GZSOUNDD.DLL` + `AUDIO.DLL` preserves EA-XA decoding bit-exact and drives `DSOUND.dll` (`#1 DirectSoundCreate`, `#2 DirectSoundEnumerateA`), `mmio*`, and `timeSetEvent`. Because `win32hle/dsound.c` links SDL2 (incompatible with `lego-lotr-recomp`'s SDL3 host), we will write a clean **SDL3 CoreAudio DirectSound backend** matching `dsound.c`'s COM ABI.
- **Video (`UV.DLL`):** Only one movie ships (`Res/UI/Shared/MOVIES/INTRO.TGQ`, 25.9 MB EA `SCHl`/`TGQ` container). Replace the 7 `uV_*` imports with an FFmpeg `ea`/`eatgq` native player (or return failure on `uV_Open` during Phase 2 bring-up, which `SC3U.exe` tolerates cleanly).
- **Images (`GIMEX.DLL`):** Pure CPU decoding (libjpeg 6, GIF, BMP, TGA) — lift cleanly once `_setjmp3` is wired.
- **Network (`GZWWWD.DLL` + `SC3U` chat/CityExchange):** Offline-stub `WSOCK32` (`WSAStartup` → 0, `connect` → `WSAECONNREFUSED`, `gethostbyname` → `WSAHOST_NOT_FOUND`, `WSAAsyncSelect` no-op) and fail `LoadLibraryA` for `rasapi32.dll`/`ICMP.DLL`.

---

## 6. Native Apple Silicon (`arm64`) Architecture & Phased Roadmap

Following `lego-lotr-recomp/staghorn` (`src/host/main_macos.c`), **macOS thread 0** owns Cocoa, `SDL_Init`, `SDL_Window`, `CAMetalLayer`, and `SDL_PollEvent`; lifted guest threads run on worker pthreads (64 MB stack, `sigaltstack` + `SIGBUS`/`SIGSEGV` handlers) synchronized by `win32hle`'s cooperative machine lock, marshaling window/cursor calls via `SDL_RunOnMainThread`.

| Phase | Milestone | Key Deliverables | Verification Gate |
|---|---|---|---|
| **Phase 0 (Done)** | Exploration & Feasibility | Binary census, `sc3kre` + `dxwrapper` audit, 4-module smoke-lift & `arm64` compile proof (`docs/EXPLORATION.md`). | `audit_repo.py` CLEAN; 59/59 smoke shards compile. |
| **Phase 1** | Tooling, VC6 EH & Full 32-Module Lift | Vendor `pcrecomp` (from `staghorn`); add VC6 `_EH_prolog` + `_setjmp3` support to `eh32.py`; build `tools/setup_game.py`, `run_rebase.py` (dense `9.7 MB` layout), `run_catalog.py`, `run_lift.py`, `verify_lift.py`. | 100% lift of `SC3U` + 29 GZCOM DLLs + `MSVCRT` (+ `GIMEX`); 0 lift/compile errors; Unicorn difftest pass. |
| **Phase 2** | Multi-DLL Host, CRT & First Boot | Multi-DLL `module.c` + `recomp_pe_bind2` (data exports) + `guest_eh_posix.c` range fix + 6-symbol `MSVCP60`/`MSVCIRT` HLE + `QueueUserAPC` + 23 missing Win32 shims + deterministic `FindFirstFileA` + offline `WSOCK32`; `main_macos.c` SDL3 host. | `SC3U.exe` attaches all 29 GZCOM directors, survives `DllMain`s, and dumps initial main-menu frame (`SC3K_DUMP_FRAMES`). |
| **Phase 3** | Native Metal 2D Presenter, Audio & Playability | Metal 16bpp RGB565/555 + 8bpp palette upload shader (dirty-rect upload, aspect-fit nearest scaling); mandatory 45–60 Hz frame pacing; SDL3 `.cur` cursor loader (113 cursors) + Retina mouse mapping + `GetAsyncKeyState`; SDL3 GDI text/metrics (no SDL2); SDL3 CoreAudio `dsound`; FFmpeg `INTRO.TGQ`. | Boot intro → menu → load/start city → pan/zoom/build/save/load with music & `.XA` SFX cleanly on `arm64` macOS. |
| **Phase 4** | Native macOS Enhancements (`sc3kre` Blueprints) | Resizable Cocoa window (stored-RECT + 9-step Init-free resize + `ceil` dirty-grid fix); crisp Retina HUD + native glyph re-rasterization (`GZServiceD+0x6e54`); extra zoom ×2/×3; 50 ms clock smoothing; optional MetalFX scaling & signed `SimCity3000Metal.app` Game Mode bundle. | Clean resize/Retina rendering, HiDPI `.cur` sizing, `audit_repo.py` CLEAN. |
