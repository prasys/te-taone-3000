<p align="center"><img src="docs/images/TeTaone3000-256.png" width="128" alt="Te Tāone 3000 icon"></p>

# Te Tāone 3000

SimCity 3000 Unlimited, running natively on Apple Silicon Macs.

Te Tāone 3000 turns your own copy of the GOG release of SimCity 3000 Unlimited into a Mac app. It draws with Metal, so you don't need Wine, Rosetta or an emulator. On top of the original game you get sharp text, a modern camera, bigger maps, autosave and a settings panel.

This is an unofficial fan project, not affiliated with or endorsed by EA or Maxis. The repository has no game files in it. You bring the game, and the app is built on your own Mac.

## Quick start

1. Install the tools: `xcode-select --install`, then `brew install cmake ninja sdl3 innoextract`.
2. In this folder, run the packer on your GOG installer:

   ```sh
   ./tools/package_app.sh --installer ~/Downloads/setup_simcity_3000_unlimited_2.0.949\(a\)_*.exe
   ```

3. Open **Te Tāone 3000** from `~/Applications`. If macOS blocks it the first time, right-click it and choose Open.

The rest of this page goes through each step in more detail.

## About the name

Te Tāone is te reo Māori for "the town" or "the city", and the project is made in Aotearoa New Zealand. The icon is an isometric city block with a tall needle tower on a harbour full of sailboats. Auckland (Tāmaki Makaurau), the City of Sails, and its Sky Tower were the inspiration.

## What you need

- A Mac with Apple Silicon (M1 or newer) on macOS 15 or later.
- Your own copy of SimCity 3000 Unlimited from [GOG](https://www.gog.com), version 2.0.949(a). You need the offline installer, a file named something like `setup_simcity_3000_unlimited_2.0.949(a)_…exe`. To get it, sign in to GOG, open your Library, click the game, open Extras / Downloads and download the offline backup game installer.
- Xcode Command Line Tools: `xcode-select --install`
- [Homebrew](https://brew.sh), then `brew install cmake ninja sdl3 innoextract`
- About 5 GB of free disk space and about 3 minutes for the first build. The space covers the installer, a build cache of roughly 1.8 GB and the 754 MB app.

## Install

First get this repository. Clone it (`git clone https://github.com/prasys/te-taone-3000.git`) or download the ZIP and unpack it, then open Terminal in that folder.

Next, build the app by pointing the packer at your installer:

```sh
./tools/package_app.sh --installer ~/Downloads/setup_simcity_3000_unlimited_2.0.949\(a\)_*.exe
```

The script checks your tools before it starts. If one is missing, it prints the command that installs it. The first run takes about 3 minutes and leaves **Te Tāone 3000.app** in `~/Applications`. Add `--out DIR` to put it somewhere else. Run `./tools/package_app.sh --help` to see the other options.

Then double-click **Te Tāone 3000** in `~/Applications`. The app is only signed on your own Mac (an "ad-hoc" signature), so macOS may stop it the first time. You can either right-click the app, choose Open and click Open again, or go to System Settings > Privacy & Security, scroll down and click Open Anyway. You only need to do this once.

Your saved cities and settings live in `~/Library/Application Support/Te Taone 3000/`.

### Updating or rebuilding

Pull the latest version of this repository and run the same command again. If the game data hasn't changed, it finishes in about 11 seconds because the packer reuses its cache in `~/Library/Caches/te-taone-3000/`. Add `--clean` to throw the cache away and start fresh. Your saves stay put either way.

### Keep the app to yourself

The app you build has your own game files inside it, so please keep it on your own Mac. Don't upload it, share it or send it to anyone. The packer has no upload step, and none should be added.

## Playing

The game plays as it always did, with a few extra keys.

| Action | How |
| --- | --- |
| Pan the map | `W` `A` `S` `D`, the arrow keys, or drag with the middle mouse button |
| Rotate the view | `Q` and `E` |
| Zoom | Mouse wheel or trackpad scroll |
| Pan sideways | Scroll sideways (trackpad swipe or tilt wheel) |
| Fullscreen | `Cmd`+`Return`, `Alt`+`Return` or `F11` |
| Pause and resume | `P` |
| Game speed | `1` Turtle, `2` Llama, `3` Cheetah, `4` African Swallow |
| Settings | `Cmd`+`,` |

While you're typing in a text box, the camera keys and `P` and `1` to `4` leave you alone, so naming a city works as normal.

Autosave is on by default. Every 10 minutes the game saves a copy of your city next to the original as `<city> (auto 1).sc3`, with older copies moving down to `(auto 2)` and `(auto 3)`. Your own city file is never overwritten. To go back to an autosave, open it with Load City like any other city. You can change how often it saves, or turn it off, on the Game tab in Settings.

## Settings

Press `Cmd`+`,` or choose Settings… from the app menu. Most changes apply straight away. The ones that need a restart say so in the panel. Everything saves itself, and Restore Defaults puts it all back.

### Display

Preset sets several options at once: Potato, Balanced or Quality. It switches to Custom as soon as you change something yourself. Restore Defaults gives you Balanced, which uses Match display, Auto frame cap and Auto Retina.

Scaling is how the game picture gets enlarged. Sharp (Recommended) is clean and crisp, and Sharpness fine-tunes it (0.55 is the default and suits most screens). MetalFX uses Apple's upscaler on the city view only, which looks nicer in very large windows while the side panels and text stay crisp. Nearest, Integer and Linear are there too.

Leave Retina on Auto unless you have a reason not to. It needs a restart.

Leave Frame cap (fps) on Auto (match display). The game has no speed limit of its own and moves the camera a fixed distance every frame, so Auto picks a smooth rate of 60 or less that suits your screen.

Game resolution is the size the game itself runs at. Match display is the default and gives the sharpest text. It checks your screen each time the game starts, so on a MacBook with a notch it picks the area below the notch (1728 × 1080 on a 16-inch), and on a 1920 × 1080 monitor it picks 1920 × 1080. You can also pick a preset size, or choose Custom and type a size into Custom W × H. The game accepts sizes from 640 × 480 to 3840 × 2160, so a size outside that range is scaled to fit, keeping its shape. The note under the setting shows the size the game will actually start at. This one needs a restart.

GPU HiDPI text and Vector text (redrawn at display resolution) redraw the game's text at your screen's full sharpness. Keep both on, or turn off Vector text if you'd like the original bitmap look. A change to GPU HiDPI text takes effect on the next launch.

Smooth ticker makes the news ticker scroll smoothly, and Fullscreen (⌘↩) puts the game in its own Space. Leave Dedicated GPU presentation thread on (it needs a restart if you change it). [PERF] frame statistics on stderr is only for troubleshooting.

### Camera

Modern camera turns on the `WASD`, `Q`/`E`, middle-drag and smooth zoom controls from the table above. Scroll speed, Drag divisor, Drag dead zone and Overscroll control how fast and how far the camera moves. Edge slide lets the camera slide along the edge of the map. With Arrow keys keep scrolling while dragging, you can use the keys and the mouse together.

### City & Sim

Big Cities and Map size let you start larger maps, 512 to 1024 tiles wide, where 256 (stock) is the original size. Map size only affects new cities, and very large cities need a strong Mac.

Keep simulating while scrolling keeps the city running while you move the camera. Sim clock sets how often the simulation clock ticks, and 0 means the stock timing. Siren threshold fix and Land value wrap fix repair two old bugs, one with emergency sirens and one where land value wrapped around. No building churn stops buildings being abandoned and rebuilt over and over.

Keep simulation running under Budget and Preferences stops the city pausing while those windows are open. The Query window still pauses it.

### Simulation

Sandbox stops occupied residential, commercial and industrial buildings from being abandoned, and it keeps farms too. It can leave industrial demand stuck negative, which is why it's off by default.

Gentle demand abandonment is a milder option. Negative demand can only abandon a building while the demand bar sits in its bottom 25%.

### Performance

Sprite loader budget and Sprite loader sleep (µs) decide how quickly buildings and sprites load in. The defaults (40 and 1000) are tuned for speed, and setting either to 0 brings back the stock behaviour. Highway car speed sets how fast cars drive on highways (1.5× by default).

### Game

P pauses; 1–4 set speed (Turtle, Llama, Cheetah, African Swallow) turns the pause and speed keys on or off. Untick it to hand those keys back to the game.

Autosave can run every 5, 10, 15, 30 or 60 minutes, or be Off. Ten minutes is the default. It uses the game's own Save, and it waits while a dialog is open, while you hold a mouse button or type, and for 20 seconds after a city loads. The game pauses for about a second while it writes. Autosave files kept sets how many copies to keep (3 by default), and the oldest one is replaced when a new one is written. Last autosave tells you what the most recent autosave did.

### Audio

Sound enabled and Volume.

## Troubleshooting

### The text looks blurry

Open Settings > Display, set Game resolution to Match display and restart. Check that Vector text is ticked.

### Scrolling feels choppy or too fast

Set Frame cap (fps) to Auto (match display).

### macOS says the app can't be opened

Right-click the app and choose Open, or go to System Settings > Privacy & Security and click Open Anyway. There's more about this under Install.

### The packer doesn't recognise my installer

It needs the GOG offline installer for version 2.0.949(a), and other versions fail the check. The known good installers and their SHA-256 hashes are in [`packaging/known_installers.sha256`](packaging/known_installers.sha256). A hash that isn't on the list only prints a warning. What really decides it is a check on the game files inside.

### The packer says a tool is missing

Run the command it prints, usually `brew install cmake ninja sdl3 innoextract` or `xcode-select --install`, and run the packer again.

### Where are the logs?

If you open the app from Finder or the Dock, it writes its messages to `~/Library/Logs/Te Taone 3000/latest.log`, and keeps the run before as `previous.log`. If you start it from Terminal with `~/Applications/"Te Tāone 3000.app"/Contents/MacOS/TeTaone3000`, the messages print there instead. Set `SC3K_PERF=1` to add frame statistics.

### How do I reset my settings?

Use Restore Defaults in Settings. Or quit the game and delete `~/Library/Application Support/Te Taone 3000/sc3k_native_settings.ini`. Your saved cities aren't touched.

There's more about the packer in [`packaging/README.md`](packaging/README.md).

## Credits and license

Te Tāone 3000's own code is under the GNU GPL v3 or later (see [`LICENSE`](LICENSE)). The bundled `third_party/pcrecomp/` is MIT licensed.

It's built on [pcrecomp](https://github.com/sp00nznet/pcrecomp), [SDL3](https://libsdl.org) and Apple's Metal. Several of the quality-of-life options were studied from [nanofives/sc3kre](https://github.com/nanofives/sc3kre) (MIT), and the Modern Camera controls are inspired by SC3K-ModernCamera. All the code here is a clean-room reimplementation. [`THIRD_PARTY.md`](THIRD_PARTY.md) has the details.

SimCity 3000 is a trademark of Electronic Arts. No EA or Maxis assets are in this repository.

If you'd like to work on the code, start with [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md).
