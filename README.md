# Te Tāone 3000 (`te-taone-3000`)

Native Apple Silicon (`arm64` macOS + **Metal** + **SDL3**) static recompilation of **SimCity 3000 Unlimited (GOG `2.0.949(a)`)**.

- **100% Native Metal & SDL3:** 2D DirectDraw/GDI guest-memory surface HLE uploading dirty rects to `Metal.framework` (`CAMetalLayer`), native `.cur` cursors, and SDL3 CoreAudio DirectSound mixing (`GZSOUNDD.DLL` + `AUDIO.DLL`). **Zero Vulkan, zero MoltenVK, zero DXVK, zero Wine, zero Rosetta 2, zero SDL2.**
- **Multi-DLL `pcrecomp` + `win32hle` Architecture:** 34 relocatable PE32 runtime modules (`SC3U.exe` + 29 GZCOM director DLLs + `MSVCRT.DLL` + `MSVCP60.DLL`/`MSVCIRT.DLL` HLE + `UV.DLL` video bridge) packed into a dense **9.7 MB** virtual address span (`0x00400000–0x00DB0000`) for O(1) indirect dispatch.
- **No Copyrighted Material Checked In:** Bring your own local GOG installer under gitignored `work/`. Nothing from EA/Maxis or lifted C output is ever committed.

## Current Status

- **Phase 0 (Complete):** Full 36-binary census, `elishacloud/dxwrapper` & MIT `nanofives/sc3kre` architectural audits, and a live 4-module smoke-lift (`SC3U.exe`, `GZGraphicD.dll`, `SIMCITY.DLL`, `MSVCRT.DLL`) yielding **0 lift errors** and **59/59** C shards compiling cleanly with `clang -arch arm64` (`0` errors). See [docs/EXPLORATION.md](docs/EXPLORATION.md).

## Prerequisites

- Apple Silicon Mac (`arm64`) running macOS 14+ with Xcode / Command Line Tools (`Metal.framework`, `MetalFX.framework`, `Cocoa.framework`, `CoreAudio.framework`, `QuartzCore.framework`)
- Homebrew packages: `cmake`, `ninja`, `sdl3`, `ffmpeg`, `innoextract`, `pkg-config`, `llvm` (for `clang-format` / `clang-tidy`)
- Python 3 venv with `pefile`, `capstone`, and `unicorn`

## Verification & Hygiene Gates

```sh
# 1. Architecture & formatting guard (zero Vulkan/MoltenVK/DXVK/SDL2, lean comments)
bash tools/lint_cpp.sh --check --strict-comments --all

# 2. IP / asset hygiene audit (must report CLEAN before every commit)
python3 /Users/pradeesh/orca/workspaces/lego-lotr-recomp/staghorn/third_party/pcrecomp/tools/audit_repo.py .
```

## Documentation & Skills

- [AGENTS.md](AGENTS.md) — hard architectural rules, local paths, runtime knobs, and agent/model routing policy
- [docs/EXPLORATION.md](docs/EXPLORATION.md) — Phase 0 feasibility verdict, binary census, smoke-lift proof, and phased roadmap
- [docs/DECISIONS.md](docs/DECISIONS.md) — Architecture Decision Records (`ADR-001`–`ADR-010`)
- [.agents/skills/cpp-lean/SKILL.md](.agents/skills/cpp-lean/SKILL.md) — lean C11/C++17/ObjC++ and proven-by-code standards
- [.agents/skills/potato-mode/SKILL.md](.agents/skills/potato-mode/SKILL.md) — low-spec Apple Silicon & large-city performance workflow
