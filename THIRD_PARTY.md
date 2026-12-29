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

## Bundled in the Installer App (`tools/build_installer.sh`)

`Te Tāone 3000 Installer.app` is built by copying the following components out of the builder's Homebrew,
rewriting their load paths to live inside the bundle, and ad-hoc signing them. The bundle contains no game
data and no lifted game code, only this repository's tracked source snapshot plus these tools. Their license
files ship in `Contents/Resources/licenses/`.

- **cmake** — BSD 3-Clause (`cmake-BSD-3-Clause.txt`), binary plus `share/cmake` modules.
- **ninja** — Apache License 2.0 (`ninja-Apache-2.0.txt`).
- **innoextract** — zlib license (`innoextract-zlib.txt`).
- **Boost** (`libboost_iostreams`, `_filesystem`, `_date_time`, `_program_options`, `_random`, `_atomic`,
  `_container`) — Boost Software License 1.0 (`boost-BSL-1.0.txt`), needed by innoextract.
- **liblzma** (xz) — 0BSD (`xz-liblzma-0BSD.txt`) and **zstd** — BSD 3-Clause (`zstd-BSD-3-Clause.txt`),
  dependencies of Boost.Iostreams.
- **SDL3** — zlib license (`SDL3-zlib.txt`): dylib, headers and CMake package for the build.
- **capstone** — BSD 3-Clause (`capstone-BSD-3-Clause.txt`) and **pefile** — MIT (`pefile-MIT.txt`),
  installed from bundled arm64 wheels.
- **Te Tāone 3000** — GNU GPL v3 or later (`TeTaone3000-GPL-3.0-or-later.txt`).

## Apple System Frameworks & External Libraries

- **Apple macOS SDK Frameworks:** `Metal.framework`, `MetalFX.framework` (`MTLFXSpatialScaler`, optional), `QuartzCore.framework` (`CAMetalLayer`), `Cocoa.framework`, `AudioToolbox.framework`, `CoreGraphics.framework`, `Foundation.framework`.
- **`SDL3`** (zlib License, Homebrew): Windowing, `SDL_MetalView` / `CAMetalLayer` host integration, audio streaming, cursors, and keyboard/mouse input. ZERO SDL2, ZERO Vulkan, ZERO MoltenVK, ZERO DXVK, ZERO Wine, ZERO Rosetta 2.

## Clean-Room & Architectural References (Not Vendored)

- **`nanofives/sc3kre`** (MIT License, read-only upstream at `work/refs/sc3kre/`): upstream for adapted native hooks and host code (`src/runtime/sc3k_autosave.c`: autosave and the `P` / `1`-`4` keys, from `re/harness/src/sc3autosave.c` and `sc3resize.c`; `sc3k_trains.c`: modern trains, from `sc3simrun_modtrain.c`; `sc3k_rewards.c`: locked rewards, from `sc3resize_rewlock.c` and `sc3resize_lmlock.c`; `sc3k_forcebridge.c`: forced bridges over land, from `sc3netmod_forcebridge.c`; `sc3k_forcespan.c` and `sc3k_forcetunnel.c`: forced tunnels and their dialogs, from `sc3netmod_forcespan.c` and `sc3netmod_forcetunnel.c`; `sc3k_water.c`: water colours, from `sc3resize_watersel.c` and `sc3resize_natworld.c`; `sc3k_zoomkeep.c`: tool preview after a zoom, from `sc3resize_zoomkeep.c`; `sc3k_landmarks.c` and `sc3k_landmarks_tab.h`: landmark effects, from `sc3resize_lmbuff.c`, `sc3resize_lmbuff_tab.h`, `sc3mods.c` and `re/tools/lmbuff_pack.py`); no third-party LGPL headers, Windows DLL injection, patch caves, or Win32 thread/hook code.

```text
MIT License

Copyright (c) 2026 nanofives

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
- **`elishacloud/dxwrapper`** (zlib License, read-only `work/refs/dxwrapper/`): DirectDraw semantic reference only (surfaces, palettes, color keys, blits).
- **`UncleUncleRj/SC3K-ModernCamera`** (GPL-3.0, not vendored): inspiration for the control scheme only (`WASD` pan, `Q`/`E` rotate, middle-mouse drag, wheel zoom). The Modern Camera in `sc3k_input.c` and `sc3k_mods.c` is a clean-room reimplementation on the HLE input queue and post-lift hooks; no code, DLL injection, or patch data was copied.
- **`dege-diosg/dgVoodoo2`** (closed source, not vendored): inspired only the goal of colour-accurate output, realised as a `kCGColorSpaceSRGB`-tagged `CAMetalLayer` under ColorSync. Nothing from it is used, linked, or redistributed.
- **`lego-lotr-recomp`** (read-only local reference): `arm64` `pcrecomp` fixes, macOS Cocoa main-thread pump, `guest_eh_posix.c`, `cpp-lean` / `potato-mode` patterns.
