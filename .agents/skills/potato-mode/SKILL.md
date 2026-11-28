---
name: potato-mode
description: >-
  Apple Silicon low-spec ("potato mode") performance preset and CPU/Metal optimization
  workflow for Te Tāone 3000. Use when planning or tuning for base M1, battery life,
  large 512/1024 cities, or measuring software rasterizer, Metal upload, and O(1) dispatch speedups.
---

# Potato Mode Optimization Workflow

Keep low-spec tuning fast, measurable, and free of visual or simulation-pacing regressions.

## Runtime Preset & Levers

Enable the low-spec preset at runtime or in the native settings UI (`SC3K_POTATO=1` or `SC3K_PRESET=potato`, equivalents `low`, `fast`; persisted in `<user_dir>/sc3k_native_settings.ini`):

- `fps_cap = 45` (`SC3K_FPS_CAP=45`, preserving original `32 px/frame` camera pacing while leaving CPU cores mostly asleep — `sc3kre` measured ~77% idle at 60 Hz)
- `retina_scale = 1` (`SC3K_RETINA_SCALE=1`, renders the CPU software viewport at 1× logical size instead of 2× Retina physical pixels — 4× fewer CPU software rasterizer pixels per frame)
- `scale_mode = nearest`, `metalfx_mode = off` (zero GPU reconstruction overhead; crisp isometric pixels)
- Dirty-rect-only `MTLTexture` uploads from guest-memory DirectDraw surfaces (skip upload when surface generation is unchanged)
- Fast CPU paths (verified by A/B toggles): O(1) direct `recomp_lookup` across the dense 9.7 MB layout, selective native `"msvcrt.dll!memcpy"` / `"memset"` overrides via `recomp_pe_bind2`, and `DDSCAPS_SYSTEMMEMORY` guest surfaces (no per-blit GPU stall)

Explicit single-knob env vars (`SC3K_FPS_CAP`, `SC3K_RETINA_SCALE`, `SC3K_SCALE_MODE`, `SC3K_METALFX`, `SC3K_HUD_SCALE`) override individual fields of the preset.

## Required Measurement Protocol

Never land an optimization on guesswork alone:

1. **Baseline vs Candidate (`SC3K_PERF=1`):** capture frame CPU ms, software blit/lock count, dirty-upload KB/frame, GPU ms, and steady-state FPS under identical city save, zoom level, and preset (`SC3K_POTATO=1`).
2. **Visual & Pacing Sanity (`SC3K_DUMP_FRAMES`):** verify 16bpp RGB565 sprites, `0xF81F` color-keyed UI, 8bpp `.fbf` text glyphs, and camera scroll speed remain clean without tearing, palette glitches, or OOB dirty-grid crashes.
3. **Validation Gate:** run:
   - `MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_ERROR_MODE=assert` on the Metal presenter selftest
   - Subsystem selftests (`test_host.sh`, `test_ddraw.sh`, `test_audio_input.sh`)
   - `bash tools/lint_cpp.sh --check --strict-comments ...`
   - `python3 /Users/pradeesh/orca/workspaces/lego-lotr-recomp/staghorn/third_party/pcrecomp/tools/audit_repo.py .`
