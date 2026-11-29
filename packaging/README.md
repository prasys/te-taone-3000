# Packaging: one-command local app

```sh
./tools/package_app.sh --installer ~/Downloads/setup_simcity_3000_unlimited_*.exe [--out ~/Applications] [--jobs N]
```

Prerequisites: Xcode Command Line Tools and `brew install cmake ninja sdl3 innoextract`. The script checks
them first and prints the exact install command for anything missing. Python packages (`requirements.txt`)
go into the gitignored `.venv/`. No ffmpeg, llvm or unicorn is needed.

## The shareable installer (for people without Homebrew)

```sh
./tools/build_installer.sh [--allow-dirty] [--out dist]
```

This builds `dist/Te Tāone 3000 Installer.app` and `dist/TeTaone3000-Installer.dmg`. The bundle carries a
snapshot of this repository (tracked files only, via `git archive HEAD`), so it contains no `work/`, no game
files and no lifted code, and it can be shared. The builder refuses to run with tracked local changes unless
`--allow-dirty` is given, in which case it snapshots the working tree of tracked files.

### Releases (CI)

`.github/workflows/release.yml` builds the installer DMG on a GitHub `macos-15` (arm64) runner. It needs no
game files: it installs the Homebrew tools, runs `audit_repo.py`, runs `tools/build_installer.sh` and checks
the result (no Homebrew paths in any Mach-O, `codesign --verify --deep --strict`, `hdiutil verify`, the
version in `Info.plist`, no `.exe`/`.dll`/lifted code inside). The version comes from the tag through
`SC3K_VERSION` (`v0.1` and `v0.1.0` both give `0.1.0`); without it the script keeps `APP_VERSION+<commit>`.

```sh
git tag v0.1 && git push origin v0.1     # builds, then publishes a prerelease with the DMG and its .sha256
```

Release notes come from `.github/release-notes/<tag>.md` (fallback `generic.md`); `{{SHA256}}` and
`{{VERSION}}` are filled in. Run the workflow by hand (Actions, Release installer, Run workflow) to get the
DMG as an artifact; its `publish` input can also make a draft or prerelease.

What goes inside `Contents/Resources/`:

- `src/` — the repository snapshot. The installer copies it to
  `~/Library/Application Support/Te Taone 3000/installer-src/<version>/` and builds there, because the app
  bundle itself is read-only. A `SRC_ID` content hash means a rebuilt installer never reuses stale sources.
- `tools/` — `bin/{cmake,ninja,innoextract}` plus `lib/` (the boost, liblzma and libzstd dylibs they need)
  and `share/cmake`. Every non-system dependency is copied and rewritten to `@executable_path/../lib` or
  `@loader_path`, ad-hoc signed, and checked with `otool -L` so nothing points at Homebrew.
- `sdl3/` — `lib/libSDL3.0.dylib`, the headers and `lib/cmake/SDL3`, so CMake finds SDL3 inside the bundle.
- `wheels/` — `capstone` and `pefile` wheels for arm64, installed offline with
  `pip install --no-index --find-links`.
- `licenses/` — every bundled component's license, this project's `LICENSE` and `THIRD_PARTY.md`.

`package_app.sh` learns about the bundle through three environment variables: `SC3K_TOOLS_DIR` (prepends
`bin/` and skips Homebrew), `SC3K_SDL3_DIR` and `SC3K_WHEELS_DIR`. It also prints machine-readable stage
markers (`##stage n/9 name`, `##done <app>`, `##error <message>`) that drive the installer's progress bar,
and it treats `--out DIR` as a plain destination, which lets the installer assemble into a staging folder.

The installer app is native AppKit, compiled from `installer/TeTaoneInstaller.m` with the Command Line Tools
`clang`. It also has a headless mode used by the packaging tests:

```sh
"dist/Te Tāone 3000 Installer.app/Contents/MacOS/TeTaoneInstaller" \
    --cli --installer ~/Downloads/setup_simcity_3000_unlimited_*.exe --out /tmp/app [--cache DIR]
```

That mode runs exactly the same bundled pipeline with a scrubbed `PATH`, so it proves that only the Command
Line Tools are required.

What `package_app.sh` does:

1. Hashes the installer (read-only) and compares it with `known_installers.sha256` (an unknown hash only warns).
2. Extracts with `tools/setup_game.py` into `~/Library/Caches/te-taone-3000/<installer-sha16>/game` and runs
   `verify_game.py` (all 34 runtime modules, `Res/`, `Sys/`, pinned `SC3U.exe` SHA-256).
3. Runs `run_catalog.py`, `run_lift.py`, and `sc3k_hooks.py --verify` (fail-closed). The lift is cached under
   `lift-<key>`, where the key hashes the installer, the Python toolchain and every lifter/hook source.
4. Builds Release `arm64` in the cache (`build/`, incremental).
5. Assembles `Te Tāone 3000.app`: SDL3 goes in `Contents/Frameworks` (`@rpath`, no Homebrew paths), the
   manifest and rebased PEs go in `Resources/{modules_manifest.tsv,pe/}`, the game data in
   `Resources/game` (without installer-only files), and version keys in `Info.plist`.
6. Ad-hoc signs the bundle (`codesign --force --deep -s -`), installs it atomically into `--out`, and
   re-registers it with LaunchServices.

The app finds its manifest and game data inside the bundle, so a Finder double-click needs no environment.
Saves and settings live in `~/Library/Application Support/Te Taone 3000/`. `SC3K_GAME_DIR`, `SC3K_USER_DIR`,
`SC3K_MANIFEST` and the command line still override these locations.

Re-running reuses the verified extraction and lift (about 10 s when nothing changed). `--clean` discards this
installer's cache first. The script refuses to write into `~/Downloads`, the installer's folder, or a tracked
part of the repository.

The app contains code translated from, and data copied out of, the user's own copy of the game. It is for
that user's Mac only. The script has no upload or distribution step, and none should be added. The installer
app built by `tools/build_installer.sh` is different: it holds only this repository's source snapshot, the
relocatable tools and their licenses, so it can be shared. The game app it produces still contains the user's
own game files and must stay on their Mac.
