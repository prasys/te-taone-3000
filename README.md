<p align="center"><img src="docs/images/TeTaone3000-256.png" width="128" alt="Te Tāone 3000 icon"></p>

# Te Tāone 3000

SimCity 3000 Unlimited, running natively on Apple Silicon Macs.

Te Tāone 3000 turns your own copy of the GOG release of SimCity 3000 Unlimited into a Mac app.  On top of the original game, you get some quality of life improvements such as Retina Display support, a modern camera, bigger maps, autosave and a settings panel.

This is an unofficial fan project, not affiliated with or endorsed by EA or Maxis. The repository has no game files in it. You bring the game, and the app is built on your own Mac (much like other recomps)

## Quick start

**Easiest way.** Download `TeTaone3000-Installer.dmg` from the [latest release](https://github.com/prasys/te-taone-3000/releases/latest) (or build it yourself with `bash tools/build_installer.sh`), open it and drag **Te Tāone 3000 Installer** into Applications. Open it, drop your GOG SimCity 3000 Unlimited installer `.exe` on the window and click Build. The installer brings its own cmake, ninja, innoextract, SDL3 and Python wheels; it only needs Apple's Xcode Command Line Tools and offers to install them for you.

**With Terminal.** Install the tools (`xcode-select --install`, then `brew install cmake ninja sdl3 innoextract`) and run the packer on your GOG installer:

```sh
./tools/package_app.sh --installer ~/Downloads/setup_simcity_3000_unlimited_2.0.949\(a\)_*.exe
```

Either way you end up with **Te Tāone 3000** in Applications. The installer and the game aren't signed by Apple, so macOS will block each of them the first time. See [If macOS blocks it](#if-macos-blocks-it).

The rest of this page goes through each step in more detail.

## About the name

Te Tāone is te reo Māori for "the town" or "the city", and the project is made in Aotearoa New Zealand. The icon is an isometric city block with a tall needle tower on a harbour full of sailboats. Auckland (Tāmaki Makaurau), the City of Sails, and its Sky Tower were the inspiration.

## What you need

- A Mac with Apple Silicon (No Intel support yet) on macOS 15
- Your own copy of SimCity 3000 Unlimited from [GOG](https://www.gog.com), version 2.0.949(a). You need the offline installer
- Xcode Command Line Tools: `xcode-select --install` (the installer app offers this for you)
- Homebrew, only if you build with the Terminal method below: `brew install cmake ninja sdl3 innoextract`
- About 5 GB of free disk space and about 3 minutes for the first build. The space covers the installer, a build cache of roughly 1.8 GB and the 754 MB app.

## Install Te Tāone 3000

**Bring your own GOG copy. Build and play on this Mac.**

### Three steps to your first city

1. **Open the installer.** Download `TeTaone3000-Installer.dmg` from the [latest release](https://github.com/prasys/te-taone-3000/releases/latest), open it, then drag **Te Tāone 3000 Installer** to Applications. Open it. The first time, macOS will block it because it isn't signed by Apple; see [If macOS blocks it](#if-macos-blocks-it).
2. **Choose your GOG copy.** Drop the SimCity 3000 Unlimited offline installer (the `.exe` from your GOG library) on the window, or choose it in the app. It checks the file before starting and tells you if it's a different game or build.
3. **Build and open.** Choose **Build**. Allow about 3 minutes and 5 GB the first time; then open the finished app. **Move to Applications** keeps it with your other apps, and later builds reuse the cache in `~/Library/Caches/te-taone-3000/`.

The installer app carries its own cmake, ninja, innoextract, SDL3 and Python wheels. It needs Apple's free Xcode Command Line Tools and offers to install them; you don't need the full Xcode app, Homebrew or a Terminal setup.

### Before you play

- **⌘ Return** — Fullscreen
- **⌘ ,** — Settings: resolution, scaling, text, camera, water colour, game language, autosave, speed keys and simulation options
- **⌘ T** — Take a photo of the game, saved in your Pictures folder
- **Te Tāone 3000 → About Te Tāone 3000** — the version you are running, credits and licence
- **P** — Pause or resume
- **1–4** — Set game speed
- **W A S D** — Move the camera
- **Q E** — Turn the camera

**If macOS blocks the game:** right-click it and choose **Open**, or go to System Settings → Privacy & Security → Open Anyway. You only need to do this once.

Your built app contains your game files. Keep it on this Mac; don't share or upload it. Saves and settings stay in your user folder.

If something goes wrong, the installer shows a plain-English message, copies the full log for you and points at `~/Library/Logs/Te Taone 3000/installer.log`.

### If macOS blocks it

Neither the installer nor the game app is signed or notarised by Apple, so the first time you open each one, macOS says it can't check it for malicious software. That's expected for a free fan project. To open it anyway:

1. Right-click (or Control-click) the app, choose **Open**, then click **Open** again.
2. If there's no Open button, go to **System Settings → Privacy & Security**, scroll down to the message about the app and click **Open Anyway**, then confirm with Touch ID or your password.
3. If it still won't open, run this in Terminal and try again:

   ```sh
   xattr -dr com.apple.quarantine "/Applications/Te Tāone 3000 Installer.app"
   xattr -dr com.apple.quarantine "/Applications/Te Tāone 3000.app"
   ```

You only need to do this once for each app.

### With Terminal

First get this repository. Clone it (`git clone https://github.com/prasys/te-taone-3000.git`) or download the ZIP and unpack it, then open Terminal in that folder.

Next, build the app by pointing the packer at your installer:

```sh
./tools/package_app.sh --installer ~/Downloads/setup_simcity_3000_unlimited_2.0.949\(a\)_*.exe
```

The script checks your tools before it starts. If one is missing, it prints the command that installs it. The first run takes about 3 minutes and leaves **Te Tāone 3000.app** in `~/Applications`. Add `--out DIR` to put it somewhere else. Run `./tools/package_app.sh --help` to see the other options.

Then double-click **Te Tāone 3000** in `~/Applications`. The app is only signed on your own Mac (an "ad-hoc" signature), so macOS may stop it the first time. You can either right-click the app, choose Open and click Open again, or go to System Settings > Privacy & Security, scroll down and click Open Anyway. You only need to do this once.

Your saved cities and settings live in `~/Library/Application Support/Te Taone 3000/`.

### Updating or rebuilding

Pull the latest version of this repository and run the same command again. If the game data hasn't changed, it finishes in about 11 seconds because the packer reuses its cache in `~/Library/Caches/te-taone-3000/`. Add `--clean` to throw the cache away and start fresh. Your saves stay put either way. With the installer app, download (or build) the new version and run it again; it rebuilds into the same cache and replaces the app it made earlier.

### Checking for updates

The game does not look for updates unless you say so. The first time it starts it asks once whether it may check automatically; until you agree, it makes no network request for this at all.

- **Te Tāone 3000 → Check for Updates…** asks GitHub once, right now, which release is newest, and tells you whether you are up to date.
- **Settings → Game → Check for updates automatically** (off unless you agreed to the question) does the same check by itself, at most once a day, a few seconds after the game starts. It stays quiet when you are offline or the check fails.

What is sent: one plain web request to `api.github.com` for this project's public list of releases. It carries no identifier and nothing about you, your Mac or your cities; like any web request it shows GitHub your IP address.

When a newer release exists you are shown its version and what changed, with these choices: **Download Installer**, **View Release Page**, **Remind Me Later** and **Skip This Version**. Download Installer saves the installer disk image into your Downloads folder, checks it against the SHA-256 checksum published with the release, and deletes it if they differ. Nothing is installed, opened or replaced for you: the game is built on your Mac from your own GOG installer, so to update you open the new installer and click Build again. That reuses the cache and your cities and settings are kept.

To switch the automatic check off again, untick the box in Settings, or launch with `SC3K_UPDATE_CHECK=0`.

### Keep the app to yourself

The app you build has your own game files inside it, so please keep it on your own Mac. Don't upload it, share it or send it to anyone. The packer has no upload step, and none should be added.

## Playing

The game plays as it always did, with a few extra keys.


| Action           | How                                                                   |
| ---------------- | --------------------------------------------------------------------- |
| Pan the map      | `W` `A` `S` `D`, the arrow keys, or drag with the middle mouse button |
| Rotate the view  | `Q` and `E`                                                           |
| Zoom             | Mouse wheel or trackpad scroll                                        |
| Pan sideways     | Scroll sideways (trackpad swipe or tilt wheel)                        |
| Fullscreen       | `Cmd`+`Return`, `Alt`+`Return` or `F11`                               |
| Pause and resume | `P`                                                                   |
| Game speed       | `1` Turtle, `2` Llama, `3` Cheetah, `4` African Swallow               |
| Settings         | `Cmd`+`,`                                                             |
| Take a photo     | `Cmd`+`T`                                                             |
| Force tunnel     | `Cmd`+`Shift`+`U` or **Build → Force Tunnel**                          |
| Force bridge     | `Cmd`+`Shift`+`B` or **Build → Force Bridge**                          |


While you're typing in a text box, the camera keys and `P` and `1` to `4` leave you alone, so naming a city works as normal.

The **Build** menu has **Force Tunnel** and **Force Bridge**. With one ticked, a road or rail drag builds a tunnel or bridge where the game normally wouldn't. They cancel each other out, and choosing the ticked one again turns it off. This is a tool mode rather than a setting: it is never saved and starts off each time you open the game.

Autosave is on by default. Every 10 minutes the game saves a copy of your city next to the original as `<city> (auto 1).sc3`, with older copies moving down to `(auto 2)` and `(auto 3)`. Your own city file is never overwritten. To go back to an autosave, open it with Load City like any other city. You can change how often it saves, or turn it off, on the Game tab in Settings.

**Photos.** Press `Cmd`+`T` (or choose **File → Take Photo**) to save a picture of the game as a PNG in `Pictures/Te Tāone 3000`. You hear the camera shutter and a small note names the file; the game keeps running and keeps the keyboard. The picture is the game exactly as the window shows it, with the scaling and sharp text you've chosen and without the black bars around it, so a bigger window or fullscreen gives a bigger photo. Files are named after the city and the time, such as `Wellington 2026-12-01 at 21.30.05.png`, and a photo is never overwritten. **File → Show Photos in Finder** opens the folder. The toolbar and status bar are part of the picture: the game draws them into the same image as the city, so there is no way to hide them yet. If macOS won't let the game write to Pictures, the photo goes to `~/Library/Application Support/Te Taone 3000/Photos` instead and the note says so. Photo mode can be switched off on the Photo tab in Settings.

## Adding cities, terrains and scenarios

You can add cities and other files you've downloaded (for example from [Simtropolis](https://community.simtropolis.com/files/category/41-simcity-3000-files/), which the globe button in the city toolbar opens) without touching the app:

- **Drop them on the game window**, or
- open **Settings → Content** and drop them on the box there, or click **Add Content…** (also in the File menu), or
- **double-click a city** in Finder (apps built with this version register the file types).

**Double-clicking one city opens it.** The game starts (if it isn't running) and goes straight into that city, with no need to find it in Load City. Dropping a single `.sc3` on the game window does the same. If you are already playing a city, the game asks first, because opening another one closes yours and anything you haven't saved is lost; choose **Not Now** and the new city simply waits in Load City. Several files at once, folders, zips and anything that isn't a city are only added, as described below.

It takes single files, whole folders and `.zip` downloads, and sorts each file into the right place:

| File | What it is |
| ---- | ---------- |
| `.sc3` | City (shows up in Load City) |
| `.sct` | Terrain |
| `.st3` | Starter town |
| `.snr`, with its `.ssc` script | Scenario |
| `.bld` | Building Architect building. Kept in the Buildings folder; the game can't place these in cities yet |

Files are copied, so your downloads stay where they are. Nothing is ever overwritten: if a different city with the same name is already there, the new one is added as `Name (2).sc3`. New cities show up the next time you open the Load City window.

**File → Show Cities in Finder** opens the folder with your saved and added cities (`~/Library/Application Support/Te Taone 3000/overlay/SC3K/Cities/`). The cities that came with the game stay inside the app.
### Keep your cities in iCloud Drive

If you play on more than one Mac, Te Tāone 3000 can keep your cities in step through iCloud Drive. It is off until you turn it on: open Settings, go to the Game tab and tick **Sync cities with iCloud Drive**. It starts straight away and needs no restart.

Your cities are copied to `iCloud Drive/Te Taone 3000/Cities`, and cities saved on your other Macs are brought in. Install and turn it on the same way on each Mac. The line under the tick box tells you what it last did.

A few things to know:

- Autosave copies (`<city> (auto 1).sc3` and so on) stay on the Mac that made them.
- If two Macs change the same city before they have caught up, nothing is lost. The newer one keeps the city's name and the other is kept beside it as `<city> (older copy <date>).sc3`.
- The city you have open is never replaced underneath you. A newer version from another Mac waits until you close it.
- Deleting a city on one Mac does not delete it on the other, at least in this version. Delete it on each Mac, and in the iCloud Drive folder, if you want it gone everywhere.
- Cities saved with Big Cities only open in Te Tāone 3000, so a Mac that is running the original game can't open them.
- If iCloud Drive is switched off or you're signed out, the line says so and the game carries on as normal. Sync is only for saved cities; settings stay on each Mac.

## Settings

Press `Cmd`+`,` or choose Settings… from the app menu. Most changes apply straight away. The ones that need a restart say so in the panel. Everything saves itself, and Restore Defaults puts it all back.

### Display

Preset sets several options at once: Potato, Balanced or Quality. It switches to Custom as soon as you change something yourself. Restore Defaults gives you Balanced, which uses Match display, Auto frame cap and Auto Retina.

Scaling is how the game picture gets enlarged. Sharp (Recommended) is clean and crisp, and Sharpness fine-tunes it (0.55 is the default and suits most screens). MetalFX uses Apple's upscaler on the city view only, which looks nicer in very large windows while the side panels and text stay crisp. Nearest, Integer and Linear are there too.

Leave Retina on Auto unless you have a reason not to.!!!!

Leave Frame cap (fps) on Auto (match display). The game has no speed limit of its own and moves the camera a fixed distance every frame

Game resolution is the size the game itself runs at. Match display is the default and gives the sharpest text. It checks your screen each time the game starts!

GPU HiDPI text and Vector text (redrawn at display resolution) redraw the game's text at your screen's full sharpness. Keep both on, or turn off Vector text if you'd like the original  look. 

Smooth ticker makes the news ticker scroll smoothly, and Fullscreen (⌘↩) puts the game in its own Space. Leave Dedicated GPU presentation thread on (it needs a restart if you change it). [PERF] frame statistics on stderr is only for troubleshooting.

### Camera

Modern camera turns on the `WASD`, `Q`/`E`, middle-drag and smooth zoom controls from the table above. Scroll speed, Drag divisor, Drag dead zone and Overscroll control how fast and how far the camera moves. Edge slide lets the camera slide along the edge of the map. With Arrow keys keep scrolling while dragging, you can use the keys and the mouse together.

### City & Sim

Big Cities and Map size let you start larger maps, 512 to 1024 tiles wide, where 256 (stock) is the original size. Map size only affects new cities, and very large cities need a strong Mac.

Keep simulating while scrolling keeps the city running while you move the camera. Sim clock sets how often the simulation clock ticks, and 0 means the stock timing. Siren threshold fix and Land value wrap fix repair two old bugs, one with emergency sirens and one where land value wrapped around. No building churn stops buildings being abandoned and rebuilt over and over.

Keep simulation running under Budget and Preferences stops the city pausing while those windows are open. The Query window still pauses it.

Water colour changes how the water looks: Original, Deep ocean, Clear blue or River teal. It changes straight away and doesn't affect your cities.

"Modern trains from" replaces the steam trains with electric and newer freight trains once your city reaches that year (1960 by default). Untick it to keep steam.

"Show locked rewards and what they need" adds the rewards you can't build yet to the Rewards & Opportunities window, in grey, with what each one is waiting for. Secret rewards stay hidden unless you set `rewards_show_secret = 1` in the settings file.

"Landmarks affect the city around them" lets landmarks change land value, crime, pollution and demand nearby. It's off by default because it changes the balance of cities you already have, and it needs a restart.

### Simulation

Sandbox stops occupied residential, commercial and industrial buildings from being abandoned, and it keeps farms too. It can leave industrial demand stuck negative, which is why it's off by default.

Gentle demand abandonment is a milder option. Negative demand can only abandon a building while the demand bar sits in its bottom 25%.

### Performance

Sprite loader budget and Sprite loader sleep (µs) decide how quickly buildings and sprites load in. The defaults (40 and 1000) are tuned for speed, and setting either to 0 brings back the stock behaviour. Highway car speed sets how fast cars drive on highways (1.5× by default).

### Game

P pauses; 1–4 set speed (Turtle, Llama, Cheetah, African Swallow) turns the pause and speed keys on or off. Untick it to hand those keys back to the game.

Game language lets you play the game in another language. Automatic is the default and means English. The list only shows the languages whose text files are present, and the change takes effect next time the game starts.

Autosave can run every 5, 10, 15, 30 or 60 minutes, or be Off. Ten minutes is the default. It uses the game's own Save, and it waits while a dialog is open, while you hold a mouse button or type, and for 20 seconds after a city loads. The game pauses for about a second while it writes. Autosave files kept sets how many copies to keep (3 by default), and the oldest one is replaced when a new one is written. Last autosave tells you what the most recent autosave did. Sync cities with iCloud Drive turns on the city sync described above, and City sync shows how it is going.

Check for updates automatically is off unless you agree when the game asks on its first start. Turn it on to have the game ask GitHub once a day whether a newer release exists; see [Checking for updates](#checking-for-updates) for what is sent.

### Audio

Sound enabled and Volume.

### Photo

Photo mode: ⌘T saves a picture of the game is on by default. Untick it to hand `Cmd`+`T` back to the game; File → Take Photo is greyed out while it is off. Saved in shows where photos go, and Show Photos in Finder opens that folder.

## Troubleshooting

### The text looks blurry

Open Settings > Display, set Game resolution to Match display and restart. Check that Vector text is ticked.

### Scrolling feels choppy or too fast

Set Frame cap (fps) to Auto (match display).

### macOS says the app can't be opened

Right-click the app and choose Open, or go to System Settings > Privacy & Security and click Open Anyway. If that doesn't work, use the Terminal command in [If macOS blocks it](#if-macos-blocks-it).

### The packer doesn't recognise my installer

It needs the GOG offline installer for version 2.0.949(a), and other versions fail the check

### The packer says a tool is missing

Run the command it prints, usually `brew install cmake ninja sdl3 innoextract` or `xcode-select --install`, and run the packer again.

### Where are the logs?

If you open the app from Finder or the Dock, it writes its messages to `~/Library/Logs/Te Taone 3000/latest.log`, and keeps the run before as `previous.log`. If you start it from Terminal with `~/Applications/"Te Tāone 3000.app"/Contents/MacOS/TeTaone3000`, the messages print there instead. Set `SC3K_PERF=1` to add frame statistics.

### How do I reset my settings?

Use Restore Defaults in Settings. Or quit the game and delete `~/Library/Application Support/Te Taone 3000/sc3k_native_settings.ini`. Your saved cities aren't touched.

There's more about the packer in [`packaging/README.md`](packaging/README.md).

## How this was made

I used AI tools to build this: OpenAI's Codex, Anthropic's Claude and Google's Antigravity. They did most of the heavy lifting on the decompilation and reverse-engineering work and on the individual coding tasks. My job was orchestrating them: deciding what to build, splitting the work up, reviewing what came back and making sure they kept to the project's constraints. That means no game files or translated game code in the repository, native Metal only, every game patch checked against the original bytes, and tests passing before anything is merged.

None of it would exist without other people's open-source work. The projects listed under [Credits and license](#credits-and-license), and nanofives' sc3kre in particular, made it possible.

## Thank you, nanofives

A big thank you to [nanofives](https://github.com/nanofives) for [sc3kre](https://github.com/nanofives/sc3kre), their reverse-engineering work and mods for SimCity 3000 Unlimited. Their notes, verified addresses and fixes gave this port its head start. Big Cities, the simulation fixes, the sprite loader and crash guards, Sandbox and Gentle, the pause and speed keys and autosave all build on what they worked out. sc3kre is MIT licensed, and the parts we adapted keep its notice.

If you play SimCity 3000 on Windows, their mods are well worth a look.

## Credits and license

Te Tāone 3000's own code is under the GNU GPL v3 or later (see [`LICENSE`](LICENSE)). The bundled `third_party/pcrecomp/` is MIT licensed.

It's built on [pcrecomp](https://github.com/sp00nznet/pcrecomp), [SDL3](https://libsdl.org) and Apple's Metal. The Modern Camera controls are inspired by SC3K-ModernCamera. Code adapted from sc3kre carries an "Adapted from nanofives/sc3kre" header and its MIT notice. [`THIRD_PARTY.md`](THIRD_PARTY.md) has the details.

SimCity 3000 is a trademark of Electronic Arts. No EA or Maxis assets are in this repository.

If you'd like to work on the code, start with [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md).

<p align="center">Made with ❤️ in Aotearoa New Zealand</p>
