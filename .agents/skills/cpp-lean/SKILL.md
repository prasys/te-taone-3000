---
name: cpp-lean
description: >-
  Lean C11/C++17/ObjC++ coding standards, minimal-comment discipline, and test-proven
  delivery rules for Te Tāone 3000. Use when planning, writing, reviewing, or refactoring
  native runtime, multi-DLL win32hle, and Metal/SDL3 backend code under src/ or tools/.
---

# Lean C/C++ Engineering & Proven-by-Code Rules

Every line in `src/` and `tools/` must justify its existence.

## Code Discipline

- **Small, direct, flat:** prefer early returns, small single-purpose helpers, and data tables over deep nesting or duplicate `if`/`else` chains.
- **No speculative code:** no unused parameters/variables, dead fallback branches, or premature abstraction layers.
- **Minimal, high-signal comments:** state *why* a non-obvious hardware quirk, ABI invariant, `HLE_BASED` pointer rule, or lock order exists. Never narrate obvious *what*; never leave commented-out code or `TODO`/`FIXME` placeholders.
- **Modern C++17 / C11 hygiene:** use RAII (`std::lock_guard`, `std::vector`, `std::unique_ptr`), fixed-width `<cstdint>` types, `constexpr`/`enum`, and `std::memcpy` for type-punning (strict-aliasing safe). New or edited C/C++ translation units must compile cleanly with `-Wall -Wextra -Werror` (excluding `third_party/` and generated lifted code).

## Proven by Code for Code

No feature, shim, preset, parser, or optimization is complete until code proves it:

1. **Automated test coverage:** ship or extend an executable selftest (`selftest_*.c`/`.cpp`/`.mm` + `test_*.sh`) asserting happy paths, boundary clamping, invalid inputs, and state round-trips.
2. **Static lint & architecture gate:**
   ```sh
   bash tools/lint_cpp.sh --check --strict-comments <touched files>
   python3 /Users/pradeesh/orca/workspaces/lego-lotr-recomp/staghorn/third_party/pcrecomp/tools/audit_repo.py .
   ```
   Verify `otool -L` on built macOS binaries contains **zero** `Vulkan`, `MoltenVK`, or `SDL2` links when touching engine or CMake targets.
