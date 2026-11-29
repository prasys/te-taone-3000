# Packaging: one-command local app

```sh
./tools/package_app.sh --installer ~/Downloads/setup_simcity_3000_unlimited_*.exe [--out ~/Applications] [--jobs N]
```

Prerequisites: Xcode Command Line Tools and `brew install cmake ninja sdl3 innoextract`. The script checks
them first and prints the exact install command for anything missing. Python packages (`requirements.txt`)
go into the gitignored `.venv/`. No ffmpeg, llvm or unicorn is needed.

What it does:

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
that user's Mac only. The script has no upload or distribution step, and none should be added.
