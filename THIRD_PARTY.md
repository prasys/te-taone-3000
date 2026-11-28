# Third-Party Components & References

This repository contains native Apple Silicon (`arm64` macOS + `Metal.framework` + `SDL3` + `CAMetalLayer`) tooling, multi-DLL Win32 HLE extensions, and 2D DirectDraw-on-Metal presentation code for **Te Tāone 3000** (`SimCity 3000 Unlimited`, GOG `2.0.949(a)`). **No copyrighted game assets, executable binaries, or lifted game code are stored or distributed in this repository.**

## Vendored Third-Party Sources (`third_party/`)

### 1. `pcrecomp` (`third_party/pcrecomp/`) — MIT License
- **Upstream:** https://github.com/sp00nznet/pcrecomp
- **Baseline commit:** `7c07a0b42059b6dc4313d9b4ebded6f7a72db8f3` (with `arm64` / multi-thread extensions from `lego-lotr-recomp`)
- **License:** MIT (`third_party/pcrecomp/LICENSE`)
- **Role:** x86-32 PE analysis, recursive-descent disassembly, vtable/EH recovery, x86-to-C lifter (`lift32` + `lift32_sse`), Unicorn differential tester, `recomp32` CPU/memory model, and `win32hle` (`HLE_BASED`) Win32 runtime.
- **Local Te Tāone 3000 Extensions (`third_party/pcrecomp/`):**
  - `tools/lift/eh32.py`, `drive32.py`: MSVC 6.0 `mov eax, imm32; call _EH_prolog` frame detection, unreferenced `_EH_prolog` thunk seeding, and `_setjmp3`/`longjmp` landing-pad recovery.
  - `runtime/win32hle/`: Multi-DLL support (`MAX_MODULES 128`, fixed dense rebase registration, topological `DllMain`, `LoadLibraryA`/`ExA`, export-table `GetProcAddress`, `recomp_pe_bind2` for code + data globals, `QueueUserAPC`/`SuspendThread`, 16bpp `RGB565` default surface creation).

## Apple System Frameworks & External Libraries

- **Apple macOS SDK Frameworks:** `Metal.framework`, `MetalFX.framework` (`MTLFXSpatialScaler`, optional), `QuartzCore.framework` (`CAMetalLayer`), `Cocoa.framework`, `AudioToolbox.framework`, `CoreGraphics.framework`, `Foundation.framework`.
- **`SDL3`** (zlib License, Homebrew): Windowing, `SDL_MetalView` / `CAMetalLayer` host integration, audio streaming, cursors, and keyboard/mouse input. ZERO SDL2, ZERO Vulkan, ZERO MoltenVK, ZERO DXVK, ZERO Wine, ZERO Rosetta 2.

## Clean-Room & Architectural References (Not Vendored)

- **`nanofives/sc3kre`** (MIT License, read-only `work/refs/sc3kre/`): Documented GZCOM director layout, DirectDraw 16bpp `RGB565` pipeline, font metrics, and timing findings; zero third-party LGPL headers or Windows patch-cave code.
- **`elishacloud/dxwrapper`** (zlib License, read-only `work/refs/dxwrapper/`): DirectDraw semantic reference only (surfaces, palettes, color keys, blits).
- **`lego-lotr-recomp`** (read-only local reference): `arm64` `pcrecomp` fixes, macOS Cocoa main-thread pump, `guest_eh_posix.c`, `cpp-lean` / `potato-mode` patterns.
