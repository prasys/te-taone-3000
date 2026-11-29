# Te Tāone 3000

**SimCity 3000 Unlimited, running natively on Apple Silicon Macs.**

Te Tāone 3000 turns your own copy of the GOG release of SimCity 3000 Unlimited into a Mac app. It draws with Metal, so there is no Wine, no Rosetta and no emulator. It adds sharp text, a modern camera, bigger cities and a settings panel.

This is an unofficial fan project. It is not affiliated with or endorsed by EA or Maxis. The repository contains no game files. You supply the game, and the app is built on your own Mac.

## What you need

- A Mac with Apple Silicon (M1 or newer) running macOS 15 or later.
- Your own copy of **SimCity 3000 Unlimited** from [GOG](https://www.gog.com), version **2.0.949(a)**. You need the offline installer, a file named like `setup_simcity_3000_unlimited_2.0.949(a)_…exe`.
  - To get it: sign in to GOG, open your Library, click the game, then open **Extras / Downloads** and download the **offline backup game installer**.
- Xcode Command Line Tools: `xcode-select --install`
- [Homebrew](https://brew.sh), then: `brew install cmake ninja sdl3 innoextract`
- About 5 GB of free disk space (the installer, a build cache of roughly 1.8 GB, and the 754 MB app) and about 3 minutes the first time.

## Install

1. **Get this repository.** Clone it (`git clone <this repo's URL>`) or download it as a ZIP and unpack it. Then open Terminal in that folder.
2. **Build the app.** Point the packer at your installer:

   ```sh
   ./tools/package_app.sh --installer ~/Downloads/setup_simcity_3000_unlimited_2.0.949\(a\)_*.exe
   ```

   The script checks your tools first. If something is missing, it prints the exact command to install it. The first run takes about 3 minutes. It leaves **Te Tāone 3000.app** in `~/Applications`. Use `--out DIR` to install somewhere else.
3. **Open it.** Double-click **Te Tāone 3000** in `~/Applications`. The app is signed only on your own Mac (an "ad-hoc" signature), so macOS may warn you the first time. If it does, do one of these:
   - Right-click the app and choose **Open**, then click **Open**.
   - Or open **System Settings → Privacy & Security**, scroll down and click **Open Anyway**.

Your saved cities and settings are in `~/Library/Application Support/Te Taone 3000/`.

### Updating or rebuilding

Pull the latest version of this repository and run the same command again. When nothing in the game data has changed, this takes about 11 seconds, because the packer reuses its cache (`~/Library/Caches/te-taone-3000/`). Add `--clean` to throw the cache away and start from scratch. Your saves are not touched either way.

### Keep the app to yourself

The app you build **contains your own game files**. Use it on your own Mac only. Do not upload it, share it or send it to anyone. The packer has no upload step, and none should be added.

## Playing

The game plays as it always did, with a few extra controls.

| Action | How |
| --- | --- |
| Pan the map | `W` `A` `S` `D`, the arrow keys, or drag with the **middle mouse button** |
| Rotate the view | `Q` and `E` |
| Zoom | Mouse wheel or trackpad scroll |
| Pan sideways | Scroll sideways (trackpad swipe or tilt wheel) |
| Fullscreen | `Cmd`+`Return`, `Alt`+`Return` or `F11` |
| Pause / resume | `P` |
| Game speed | `1` Turtle, `2` Llama, `3` Cheetah, `4` African Swallow |
| Settings | `Cmd`+`,` |

The keyboard camera and the `P` / `1`–`4` keys are switched off while you type in a text box, so typing a city name works as normal.

### Settings tour

Press `Cmd`+`,`, or choose **Settings…** in the app menu. Changes apply straight away unless a note says "restart". They are saved automatically. **Restore Defaults** puts everything back.

**Display**

- **Preset:** **Potato**, **Balanced** or **Quality**. They set several options at once. It reads **Custom** once you change something yourself.
- **Scaling:** how the game picture is enlarged. **Sharp (Recommended)** is clean and crisp. **MetalFX** uses Apple's upscaler on the city view only. It is nicer on very large windows, and it keeps the side panels and text crisp.
- **Sharpness:** how crisp **Sharp** scaling looks. The default (0.55) is fine.
- **Retina:** **Auto** is right for most people. Restart after changing it.
- **Frame cap (fps):** leave it on **Auto (match display)**. The game has no built-in speed limit, so Auto picks a smooth rate of 60 or less that fits your screen.
- **Game resolution:** the size the game itself runs at. Pick **Match display** for the sharpest text. Or choose a preset size, or **Custom** and enter a **Custom W × H**. Needs a restart.
- **Smooth ticker:** makes the news ticker scroll smoothly.
- **Fullscreen (⌘↩):** full screen in its own Space.
- **GPU HiDPI text** and **Vector text (redrawn at display resolution):** these redraw the game's text at your screen's full sharpness. Keep both on. Turn off vector text for the original bitmap look.
- **Dedicated GPU presentation thread:** leave it on. Restart after changing it.
- **[PERF] frame statistics on stderr:** for troubleshooting only.

**Camera**

- **Modern camera:** the `WASD`, `Q`/`E`, middle-drag and smooth zoom controls above.
- **Scroll speed**, **Drag divisor**, **Drag dead zone** and **Overscroll:** how fast and how far the camera moves.
- **Edge slide:** the camera slides along the map edge.
- **Arrow keys keep scrolling while dragging:** you can combine keys and mouse.

**City & Sim**

- **Big Cities** and **Map size:** lets you start larger maps (512, 640, 768, 896 or 1024 tiles wide; **256 (stock)** is the original size). It applies to newly created cities. Very large cities need a strong Mac.
- **Keep simulating while scrolling:** the city keeps running while you move the camera.
- **Sim clock:** how often the simulation clock ticks (0 is the stock timing).
- **Siren threshold fix** and **Land value wrap fix:** bug fixes for emergency sirens and for land value that wrapped around.
- **No building churn:** stops buildings being abandoned and rebuilt over and over.
- **Keep simulation running under Budget and Preferences:** the city no longer pauses while those windows are open. The Query window still pauses the game.

**Simulation**

- **Sandbox:** prevents occupied residential, commercial and industrial buildings from abandoning; farms are preserved too. Sandbox can leave industrial demand stuck negative, so it is off by default.
- **Gentle demand abandonment:** negative demand can abandon a building only while the demand bar is in its bottom share. The default share is 25%.

**Performance**

- **Sprite loader budget** and **Sprite loader sleep (µs):** how quickly buildings and sprites load in. The defaults (40 and 1000) are tuned for speed. Setting either to 0 restores the stock behaviour.
- **Highway car speed:** how fast cars drive on highways (default 1.5×).

**Game**

- **P pauses; 1–4 set speed (Turtle, Llama, Cheetah, African Swallow):** the pause and speed keys above. Untick it to give the keys back to the game.
- **Autosave:** saves your city every 5, 10 (default), 15, 30 or 60 minutes, or **Off**. It uses the game's own Save and never overwrites your city file: the copies are named `<city> (auto 1).sc3` (newest), `(auto 2)` and so on, next to your city, and you load them with **Load City** like any other city. An autosave waits while a dialog is open, a mouse button is held or you are typing, and for 20 seconds after a city loads. The game pauses for about a second while it writes.
- **Autosave files kept:** how many rolling copies to keep (default 3); the oldest is replaced.
- **Last autosave:** what the last autosave did.

**Audio**

- **Sound enabled** and **Volume**.

## Troubleshooting

**The text looks blurry.** Open Settings → Display, set **Game resolution** to **Match display** (then restart), and make sure **Vector text** is ticked.

**Scrolling feels choppy or too fast.** Set **Frame cap (fps)** to **Auto (match display)**.

**macOS says the app can't be opened.** See step 3 under Install. Right-click → **Open**, or **System Settings → Privacy & Security → Open Anyway**.

**The packer doesn't recognise my installer.** It needs the GOG offline installer for version 2.0.949(a). A different version will fail the check. The known good installers are listed with their SHA-256 hashes in [`packaging/known_installers.sha256`](packaging/known_installers.sha256). An unlisted hash only prints a warning. The check that decides is on the game files inside.

**The packer says a tool is missing.** Run the command it prints, usually `brew install cmake ninja sdl3 innoextract` or `xcode-select --install`, then run the packer again.

**Where are the logs?** When you open the app from Finder or the Dock, it writes its messages to `~/Library/Logs/Te Taone 3000/latest.log`; the run before is kept as `previous.log`. Started from Terminal (`~/Applications/"Te Tāone 3000.app"/Contents/MacOS/TeTaone3000`), it prints them there instead. Setting `SC3K_PERF=1` adds frame statistics.

**How do I reset my settings?** Quit the game and delete `~/Library/Application Support/Te Taone 3000/sc3k_native_settings.ini`. Or use **Restore Defaults** in Settings. Your saved cities are kept.

More on the packer: [`packaging/README.md`](packaging/README.md).

## Credits and license

- Te Tāone 3000's own code is under the **GNU GPL v3 or later** ([`LICENSE`](LICENSE)). The bundled `third_party/pcrecomp/` is MIT licensed.
- Built on [pcrecomp](https://github.com/sp00nznet/pcrecomp), [SDL3](https://libsdl.org) and Apple's Metal.
- Behaviour of several quality-of-life options was studied from [nanofives/sc3kre](https://github.com/nanofives/sc3kre) (MIT). The Modern Camera control scheme is inspired by SC3K-ModernCamera. All code here is a clean-room reimplementation. See [`THIRD_PARTY.md`](THIRD_PARTY.md).
- SimCity 3000 is a trademark of Electronic Arts. No EA or Maxis assets are in this repository.

Want to hack on it? See [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md).
