# Third-Party Components & References

This repository contains native Apple Silicon (`arm64` macOS + `Metal.framework` + `SDL3` + `CAMetalLayer`) tooling, multi-DLL Win32 HLE extensions, and 2D DirectDraw-on-Metal presentation code for **Te Tāone 3000** (`SimCity 3000 Unlimited`, GOG `2.0.949(a)`). **No copyrighted game assets, executable binaries, or lifted game code are stored or distributed in this repository.**

## License

- **Te Tāone 3000 first-party code** (`src/`, `tools/`, host / Metal code, build scripts) and the original bundle icon (`assets/TeTaone3000.icns`) are licensed under the **GNU General Public License v3** ([`LICENSE`](LICENSE), `GPL-3.0-or-later`).
- **Vendored `third_party/pcrecomp/`** remains under its own **MIT** license (`third_party/pcrecomp/LICENSE`), including the local Te Tāone 3000 extensions made inside it.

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

- **`nanofives/sc3kre`** (MIT License, read-only `work/refs/sc3kre/`): Behavior reference for the GZCOM director layout, DirectDraw 16bpp `RGB565` pipeline, font metrics, disaster scan bound, no-churn and per-vehicle siren behavior, sprite loader tuning, highway speed, NOPAUSE, and sprite crash guards; all runtime code here is a clean-room native implementation, with no third-party LGPL headers or Windows patch-cave code.
- **`elishacloud/dxwrapper`** (zlib License, read-only `work/refs/dxwrapper/`): DirectDraw semantic reference only (surfaces, palettes, color keys, blits).
- **`UncleUncleRj/SC3K-ModernCamera`** (GPL-3.0, not vendored): inspiration for the control scheme only (`WASD` pan, `Q`/`E` rotate, middle-mouse drag, wheel zoom). The Modern Camera in `sc3k_input.c` and `sc3k_mods.c` is a clean-room reimplementation on the HLE input queue and post-lift hooks; no code, DLL injection, or patch data was copied.
- **`dege-diosg/dgVoodoo2`** (closed source, not vendored): inspired only the goal of colour-accurate output, realised as a `kCGColorSpaceSRGB`-tagged `CAMetalLayer` under ColorSync. Nothing from it is used, linked, or redistributed.
- **`lego-lotr-recomp`** (read-only local reference): `arm64` `pcrecomp` fixes, macOS Cocoa main-thread pump, `guest_eh_posix.c`, `cpp-lean` / `potato-mode` patterns.
