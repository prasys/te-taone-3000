# sc3kre "sc3mods" gap analysis and native port plan

Analysis only. No code in `src/` or `tools/` was touched. Source of the mod list: `work/refs/sc3kre` (`nanofives/sc3kre`, MIT), HEAD `061bf69`, release `sc3mods-2026-11-27b`. `git fetch` was run and upstream `origin/HEAD` is still `061bf69`, so nothing newer exists. The checkout was not changed.

How to read addresses: sc3kre writes every DLL address as `0x1000xxxx` (each GZCOM DLL links at `0x10000000`), so **RVA = address - `0x10000000`** and our dense VA is **`dense_layout.json[module] + RVA`**. `SC3U.exe` addresses are real VAs and its base (`0x00400000`) is unchanged. Example: `SIMRCI 0x10029503` is `SIMRCI.DLL+0x29503` is `0x00B29503`.

## 0. Findings that change the plan

1. **Byte identity is confirmed.** sc3kre's own patcher accepts GOG `2.0.949` with `SC3U.exe` SHA-256 `42e30ce0...862f4e`, the same hash as `AGENTS.md`. I read the original PE bytes from `work/game/Apps/` and compared them with the expected-byte arrays in sc3kre's harness sources. **Every site I checked matched, with no mismatch** (listed in the appendix): the 9 churn `cmp eax,[abs32]`, 2 siren thresholds, the `SIMSPR+0x4400E` run-while-scrolling bytes, the `SIMRCI+0x1D646/0x1D64C` land-value bytes, the 6 NOPAUSE `call [reg+0x21c/0x220]` return sites, the 6 abandonment roll calls, `AUDIO` divide tails, the SIMSPR sprite-loader budget and sleep, the `SimTransit+0x7158` clear call, and the clock `push 0x3E8`. Both `STRTSIM` highway-speed vtable slots hold `0x1001DDC8`. Our existing hook sites (`SIMSPR 0x4401A`, `0x43DE7`, `STRTSIM 0x198CC/0x1B44C`, `SIMRCI 0x1D650`, `SIMCITY 0x9D98`) already sit at sc3kre's addresses, which confirms the translation rule. Only the DLLs sc3kre names were checked, not every DLL byte-for-byte; the per-hook `expect` text in `sc3k_hooks.py` remains the real gate.
2. **`No building churn` is a stub.** `sim_no_churn` exists in `sc3k_config.c`, the Settings panel and `sc3k_mods.h` (`sc3k_mod_no_churn_enabled`), but `tools/sc3k_hooks.py` has **no** hook at any of the 9 `SIMRCI` anarchy/upgrade/density compare sites, and nothing consumes the accessor. The checkbox currently changes nothing. Treat it as "config only" until Batch A1 lands.
3. **Siren fix is half of sc3kre's fix.** We implement the roll threshold and cooldown (sc3kre parts b and c). Part (a), the per-vehicle state, is missing. That is the real bug: `AUDIO` actor `+0x90` is never initialised and is shared per sound id. On our port guest heap pages come from zero-filled `mmap`, which is sc3kre's "latch 0" case: **no siren ever plays** (their run C0), so the threshold hook may be tuning a roll that never sounds. Needs an in-game check before further siren work.
4. **`DSTR256` is a real gap on Big Cities.** `SIMDSTR 0x1001E2AB` scans the map into a 64 KB bitmap on the stack with `row*0x100+col` but loops over the real map size, so a 512-1024 map overruns the stack when a disaster looks for open ground (sc3kre: crash at `SIMDSTR+0x1E572` on a 1024 city). We lift to a 64 MB guest stack, so this corrupts memory silently instead of faulting. Sites verified in our shard: `0x0097E2E5` (`call [eax+0xA8]`) and `0x0097E2F4` (`call [eax+0xAC]`). Two tiny hooks clamp the result to 256.
5. **`AUDIODIV` is already neutralised by the lifter.** Our lifted `idiv` emits `if (_dv && ...) ... else { eax = 0; edx = 0; }` (seen at `0x0078AE74` and `0x0078AEE8` in `work/lifted/AUDIO.DLL`), which is the exact behaviour sc3kre's stub adds. No hook needed. The same applies to any other divide-by-zero guard sc3kre adds.
6. **Threading mods are not applicable.** `traffic_mt`, the interlocked refcount mods and the sampling profiler assume real concurrent threads. Our guest threads run under `win32hle`'s cooperative machine lock, so they gain nothing here.

## 1. Inventory

Status legend: **HAVE** (implemented and hooked), **PARTIAL** (some of it, or config only), **MISSING** (worth porting), **N/A** (Windows-only, Wine, DDrawCompat, injection loader, or superseded by our Metal/SDL3 host). Mechanism column says how sc3kre does it: **bin-patch** (in-memory byte patch / detour from an injected DLL), **data** (files in `mods\netmod` / `SYS.PAK` / INI), **DLL** (hooks code in a plugin DLL), **asset** (art or building data built from the player's files). sc3kre mods all arrive via `sc3mods.dll`, which `sc3mods_patch.ps1` adds as an import of `SC3U.exe`. That loader is N/A for us (see row L).

### 1.1 Bigger cities, camera, simulation core (sc3bigcity, sc3overscroll, sc3simrun, sc3perf)

| Mod | What it does | sc3kre mechanism | Our status |
|---|---|---|---|
| bigcity: terrain buffers | SIMDIRT vertex buffer sized for 1024 (12 immediates) | bin-patch | HAVE (`dirt.size/stride/corner/depth/river.*`) |
| bigcity: `clamp_z`, `ui.map_size` | Vertical extent clamp, New City size | bin-patch + dialog widgets | HAVE hooks. Size comes from `big_city_size` setting, not a New City slider. |
| bigcity: QFS24 | Save files over 16 MB | bin-patch | HAVE (`rz.qfs24.*`) |
| bigcity: TRAVERSE / ECOCURSOR / SPRJOURNAL / anchor16 / GridB clamp | Zone and eco traversal above 256, 16-bit sprite anchors | bin-patch | HAVE (`rci.traverse`, `eco.*`, `spr.anchor.*`, `spr.journal.*`, `spr.gridb.*`) |
| bigcity: GRIDCAP | Power/water reach scales with map | bin-patch | HAVE (`util.power_cap/water_cap`) |
| bigcity: **DSTR256** | Clamp disaster open-rectangle scan to 256 | bin-patch (2 stubs) | **MISSING**, safety critical (section 0, item 4) |
| bigcity: reglist (count/find) | O(1) registry count and lookup on 369k-building cities | sc3perf LIST_COUNT / LIST_FIND | HAVE (`city.reglist.*`) |
| overscroll: camera past edge, edge slide, arrows kept | Camera can leave the map | bin-patch | HAVE (`spr.cam.overscroll`, `drag_div`, `edge.*`) |
| overscroll: AUDIODIV | Divide-by-zero guard past map edge | bin-patch | N/A (lifter already zeroes, section 0, item 5) |
| simrun: run while scrolling + animated agents | Clock keeps ticking, cars animate while the camera moves | bin-patch (1 byte + 3 `fldz`) | HAVE (`spr.sim.run_scrolling`, `anim_rate.*`) |
| simrun: FREEZE / STRIPS / TICKSTRIP / CARMARGIN | Keep agents frozen on user pause, avoid car churn on camera strips | detours in SC3U and STRTSIM | MISSING, low value, high risk (detours, not single-site) |
| simrun: **CHURN** | Anarchy redevelopment off; upgrade/density rolls configurable | bin-patch (9 operands) | **PARTIAL** (config only, no hook; section 0, item 2) |
| simrun: **SIRENS** | Per-vehicle state, 20% chance, 30 s cooldown | bin-patch + vtable wraps | **PARTIAL** (b and c only; part a missing) |
| simrun: LVWRAP | Land value average capped at 255 (byte wrap bug) | bin-patch (10 bytes) | HAVE (`rci.lvwrap`) |
| simrun: **NOPAUSE** | Sim keeps running with Budget/Prefs/landmark lists open | vtable wrap (city `+0x21C/+0x220`) | **MISSING** |
| simrun: **SANDBOX** | No abandonment of occupied R/C/I (16 sites) | bin-patch (calls) | **MISSING** |
| simrun: **GENTLE** | Negative demand empties buildings only in the bottom share of the bar | bin-patch (same 6 roll calls) | **MISSING** |
| simrun: **HWYSPEED** | Highway cars x1.5 (looks only) | vtable slot swap | **MISSING** |
| simrun: clock burst | 1000 ms clock timer to 50 ms | bin-patch | HAVE (`city.clock_ms`) |
| perf: **SPR budget / sleep / follow** | Faster sprite realisation, spiral follows the camera | bin-patch (operand, immediate, detour) | **MISSING**, high value on big cities |
| perf: TRANSIT_CLEAR | Clear only dirtied pages of the 1 MB visited grid per trip | detour + `GetWriteWatch` | MISSING, measure first (our `memset` is native) |
| perf: SIMBUSY indicator, overlay, profiler, FPS counter | Diagnostics | GDI overlay on the window DC | N/A (we have `SC3K_PERF=1` / perf HUD) |
| perf: frame cap | FPS limit | `Blt` hook | HAVE (`SC3K_FPS_CAP`) |
| perf: FAST_FTOL | `msvcrt!_ftol` via `fisttp` | detour | N/A (we lift `MSVCRT.DLL`; could add a native override of `_ftol` later, see Batch A) |
| perf: traffic_mt, SYSMEM, refcount Interlocked (STRTSIM_REFCOUNT_ALL, RESREF) | Multi-thread traffic and its thread-safety | detours | N/A (cooperative machine lock) |
| perf: **RCZERO / NULLIMG / SPR_IMGREF** | Double-release guard, NULL image guard in `Prepare`/`Unprepare`, stock rotation leak | detours | **MISSING**, cheap and defensive |
| perf: animrot, lot_rect (non-square lots) | Rotated animated buildings, non-square lot drawing | detours in SIMSPR/GZGraphicD | MISSING, needed only with Batch D buildings |
| perf: ALIGN/other resize-time fixes | See 1.2 | | |

### 1.2 Window, scale and HUD (sc3resize core)

| Mod | What it does | sc3kre mechanism | Our status |
|---|---|---|---|
| Resizable window, maximize, Alt+Enter fullscreen | Window size changes the game's render size | 9-step "Init-free" resize, stored-RECT fix, DDraw hooks | PARTIAL: host window is `SDL_WINDOW_RESIZABLE` and scales the 1024x768 guest surface on the GPU. Guest never sees a new size (ADR roadmap Phase 4). |
| Interface scale, sharp text, minimap redraw | HUD grows with window, text re-rastered | HUD reflow detours | PARTIAL: GPU glyphs re-raster text at drawable resolution (`sc3k_glyphs.c`), no HUD reflow. |
| Extra zoom x2/x3 | Two zoom steps past stock | detours | MISSING (depends on guest resize) |
| CELLFIX / DIRTCLIP / REPAINT8 / INITSLACK / ALIGN8 | Round dirty-grid cells up, clamp rects, tile repaint to the edge, pad render target | detours | N/A until the guest renders at non-table sizes; mandatory with it (see Batch E) |
| DIRTGUARD | `__try` around terrain polygon fill | SEH detour | N/A (guest memory writes cannot fault the host the same way; covered by CELLFIX if resize lands) |
| Main-menu scale, hide-UI button, P pause / 1-4 speed keys, language button | Convenience | widgets and key hooks | MISSING (P and 1-4 are trivial host keys, rest depends on resize) |
| Cursors, DPI, DWM8And16Bit, DDrawCompat shims | Windows display workarounds | various | N/A (superseded by Metal/SDL3) |

### 1.3 Building tools and information UI (sc3resize, sc3dataview, sc3restore, sc3undo)

| Mod | What it does | sc3kre mechanism | Our status |
|---|---|---|---|
| **Undo / Redo** (sc3undo) | Ctrl+Z / Ctrl+Y for zoning, networks, plops, bulldozer, terrain | Operation journal around the game's occupant Insert/Remove, zone and terrain writes | MISSING, large |
| **Autosave** (sc3autosave) | 5/10/15/30/60 min rolling saves via the game's Save command, waits for idle | Watcher thread posting a message; game Save command CLSID `0x410438DD` | MISSING, high value |
| **Restore building** (sc3restore) | Pay to make an ageing plant/incinerator new | New birthdate + `Withdraw`, UI button | MISSING |
| **Landfills** (sc3landfill + LFSTALL) | Independent landfills, per-landfill pile, Empty button | Replaces router `SIMECO 0x100094A2`, wraps `UpdateCell` | MISSING, large |
| **Move** button, plop over zoned buildings, **ROADOVER**, **ZONEDEMO** | Relocate rewards, build over/zone over buildings (demolishes) | Wrapped predicates and CanZone/PlaceZone slots | MISSING |
| **TAB rotate when placing** | Quarter-turn plopped buildings | Hooks in the building tool | MISSING |
| **Picker** (Ctrl+F), **placement hints** (Shift), **station warnings**, **Copy ID** | Eyedropper, land-value and transit hints, blinking bad stations | UI widgets plus tool hooks | MISSING |
| Graphs tabs, 5 extra graphs, axis, RCI A/P bars, more data maps (sc3dataview), transit map | Extra information | UI layer + graph series additions | MISSING |
| **Salt water only at sea** (saltfix) | Fixes straight-ray salt generator, optional recalculation button | Wraps terrain generator, rewrites the SIMECO salt bitmap | MISSING, medium |
| Terrain panel "Bosque denso", Natural World, weather switch, forest tool | New City terrain options | UI widgets + data | MISSING, low |
| Reunirse window position, SimDate cheat fix, closex (Alt+F4 quit), query-ID, tool icons, UI polish | Small UI fixes | detours | MISSING / N/A individually; Alt+F4 and window close are host duties (`Cmd+Q`). |

### 1.4 Roads, avenues, highways, rail (sc3netmod and road data)

All of these are one framework: `sc3netmod*.c` (about 15,000 lines across 22 files) plus data under `mods\netmod` built from the player's own game files by the MIT Python tools in `re/tools/netmod`. Status is **MISSING** for all of it. Families by `verify/` directory count: `av*` avenues (22 dirs: `avcore avdiag avdiagbreak avdiamond avdir avends avenues avflag avflow avint avjunc avlanes avmisc avpaint avramp avrbtchain avrbtfix avslope avslow avx avx32 avxroad`), `hw*`/highways (21: `hwcore hwdd hwdx hwlight hwlone hwseam hwt hwtdel hwtee hwtraffic hwtrips hwx hwyscurve hwyspeed onramp ...`), boulevards and diagonals (12: `bv* boulevard bvx dbvx diag* dav`), roundabouts (5: `roundabout1-4 rbt bigrbt avrbt*`), network framework (5: `netbridge netpack netramp netrules netvariant`), plus `lanedensity lanekit markings railgap slopeend xsect orthfix shortarm cyantri`.

| Group | What it does | Mechanism |
|---|---|---|
| CROSS / SAVEBASE / INHERIT / XCROSS | Variant piece ids map to base ids for crossings, saves keep the base id so cities load without mods | DLL detours on SIMNTWRK id lookups |
| OVERLAY / OVMERGE / OVSTALE | Serve patched copies of game files (road tables, `SYS.PAK`, `BUILDFAM.IXF`) | CreateFile redirection plus merge logic |
| RAMPS | Hardcoded on-ramp/tunnel/slope tables made data driven | DLL detours |
| RBT / DAV / avenue lanes / boulevards / diagonal / highway interchange rule packs | Auto-built roundabouts, diagonal avenues and boulevards, 2-lane avenues, interchanges, junction art | DLL (auto-build after each drag) + data rule files + art |
| Traffic: lane density, avenues/highways used more, hwy trips | Routing weights | data (TrBlkAtt tables) + a few detours |
| HWYSPEED | see 1.1 | |

### 1.5 Content (buildings, styles, community)

| Mod | What it does | Mechanism | Our status |
|---|---|---|---|
| Building importer (`bldimport`, `bldbat`, `batconvert`, `batslots`, `bat_growables.ps1`) | 3D models and Building Architect `.bld` files become zoned buildings and rewards | Python/PowerShell tools writing `.DAT`/`.IXF` + INI, plus 16 replaceable slots | MISSING (Batch D) |
| Style mix, style pick, lawns that match | SimCity 4 style behaviour for buildings | data + `sc3netmod_stylepick.c` | MISSING (Batch D) |
| Civic looks, civic buildings in every style, rewards in every style, civic deals | Extra civic/reward variants | UI + game data | MISSING (Batch D) |
| `sc4*` (13 dirs), `artkit`, `artrecover`, `lottex` | Convert SimCity 4 art and formats | tooling for the player's own SC4 install | N/A: needs another EA game's assets; out of scope |
| Community mods (Apache Flyover, Civic Deals + Extra Cheats) | Third-party mods "shipped with the authors' permission" | patchers that edit the player's files | N/A: permission was given to sc3kre, not to us; do not bundle |
| Language tables (7 languages) | Mod UI text | `sc3lang` files | N/A until we add GZ UI widgets |

### 1.6 Infrastructure and platform (all N/A)

Rows `loader`, `loader2`, `importldr`, `lateguard`, `steamsig`, `stcompat`, `lxpatch` (`sc3mods_patch.sh`, Wine/Lutris/CrossOver), `windowed`, `startup_death`, `startcrash`, `sprcrash`, `spr47b70`, `uiaudit`, `fridaprop`: injection loader, Defender workarounds, Wine, Frida tooling, game-file patch scripts and Windows-only startup races. None apply to a static recompilation.

## 2. Mechanism mapping for the missing pieces

Mechanism codes: **H** post-lift hook (`tools/sc3k_hooks.py` + body in `src/runtime/sc3k_mods.c`), **D** data poke at load (like `SPR_SCROLL_STEPS`), **C** config/Settings toggle (`sc3k_config.c` + `sc3k_macos_ui.mm`), **A** asset or data pack read from the user's game dir (never committed), **X** native host feature outside the guest (Cocoa menu, SDL3 timer).

Dense VA = `dense_layout.json[module]` + RVA. Hook counts follow the existing style (one `sub`/`ins` per instruction).

### 2.1 High value, low risk (Batch A candidates)

| Item | Sites (module+RVA = dense VA) | How | Hooks |
|---|---|---|---|
| **DSTR256** | `SIMDSTR+0x1E2E5` = `0x0097E2E5` and `+0x1E2F4` = `0x0097E2F4` (`RECOMP_ICALL(MEM32(eax + 0xA8/0xAC))`) | H: `ins('after', ...)` with `if (eax > 256u) eax = 256u;`. Gate on `big_city_enabled`. Long term, port a map-sized buffer. | 2 |
| **CHURN (finish no-churn)** | `SIMRCI` anarchy `+0x29503/+0x1033B/+0x187CB` = `0x00B29503/0x00B1033B/0x00B187CB`; upgrade `+0x2946E/+0x102A6/+0x18749` = `0x00B2946E/0x00B102A6/0x00B18749`; density `+0x294CF/+0x10307/+0x187A2` = `0x00B294CF/0x00B10307/0x00B187A2`. All `3B 05 <abs32>` (`cmp eax,[global]`), checked. | H: `sub` the `MEM32(<global>)` operand of the lifted compare with `sc3k_mod_churn_value(i, orig)` returning 0 for anarchy when enabled (and `orig` for upgrade/density unless set). Reuse the existing Settings checkbox. Globals are filled from `SC3Tune.INI` at ctor, so a hook (not a data poke) is correct. | 9 |
| **HWYSPEED** | `STRTSIM+0x1DDC8` = `0x00D2DDC8` (`fld [ecx+0x24]; ret`, referenced by exactly two vtables per sc3kre; both slots verified) | H: `entry` hook returning `path+0x24 * factor` when above the `66000e3 * 2.22222e-09` threshold (`fp_push`). No vtable poke needed because we hook the shared getter. Factor in settings (default 1.5, 0.25-4). Looks only: trips and routing do not read it. | 1 |
| **NOPAUSE** | city vtable calls `+0x21C/+0x220`: `SIMMISC+0xC294/+0xC301` = `0x00A6C294/0x00A6C301` (budget), `SIMUI+0x10A84/+0x10B85` = `0x00C20A84/0x00C20B85` (preferences), `SIMUI+0x119C2/+0x11AC9` = `0x00C219C2/0x00C21AC9`, plus the `SIMSPR` hold/release at `+0x490AC/+0x49074` = `0x00BD90AC/0x00BD9074` | H: `sub` the `call [reg+0x21c]` / `call [reg+0x220]` lines to skip the hold/release and keep a counter, as sc3kre does. The SIMSPR hold is skipped only while a counted window hold is active. Off by default (setting). The query window is deliberately excluded (it also takes `Lock`). Return-site bytes verified: `FF 90/92 1C 02 00 00` and `... 20 02 00 00`. | 8 |
| **SIREN part (a)** | `AUDIO` actor vtable `0x100210EC` slots 12, 13, 14, 21 (`0x100134FB`, `0x10013873`, `0x100138A8`, `0x10013B5A`); dense VA = `0x00780000` + RVA (for example `0x100134FB` is `0x007934FB`). Bytes not yet checked | H: entry hooks that maintain a small per-vehicle state table and write `+0x90` from it before each position update (sc3kre `SIR_ENT[256]`). Needs an in-game check first (item 3 of section 0). | 4 |
| **Sprite loader speed** | `SIMSPR+0x8AAF` = `0x00B98AAF` (`D8 9E D4 03 00 00` = `fcomp [esi+0x3d4]`), sleep immediate `SIMSPR+0x8CD5` = `0x00B98CD5` (`68 20 4E 00 00`) | H: `sub` the compare operand to a global float `sc3k_mod_spr_budget` (default 40.0 vs stock 5.0) and the `push 0x4E20` to `sc3k_mod_spr_sleep_us()` (1000). Optional SPR_FOLLOW (re-seed the spiral at the camera centre) is one more `entry`/call-site hook plus ~40 lines. | 2 (+1) |
| **Rotation leak, NULL image guards** | SPR_IMGREF: two `AddRef` calls in `SIMSPR` (jump over, sc3kre `rotleak`); NULLIMG: calls to `SIMSPR 0x100015A8` (Prepare) and `0x100015DA` (Unprepare); RCZERO: `Release` bodies F2/F3 | H: skip or guard. Exact RVAs are in `re/harness/src/sc3perf.c` (`SPR_IMGREF`, `NULLIMG`, `RCZERO`); extract and byte-check before coding. | 5-6 |
| **Pause/speed keys** | none in guest | X: map `P` and `1`-`4` in `sc3k_input.c` to the game's own commands (sc3kre posts GZ messages). Needs the GZ command ids from `re/analysis/` before work starts. | 0 |
| **Land value above 255, clock burst, run-while-scrolling** | already hooked | HAVE | 0 |

### 2.2 Sim features (Batch B candidates)

| Item | How | Notes |
|---|---|---|
| **SANDBOX / GENTLE** | H. Six roll call sites `SIMRCI+0x2951B/+0x10353/+0x18557` (b) and `+0x2939D/+0x101D5/+0x18630` (c) (`E8 rel32` calls to `cRZRandom::RandomUint32Uniform`), checked: dense `0x00B2951B/0x00B10353/0x00B18557/0x00B2939D/0x00B101D5/0x00B18630`. Replace the call result with "miss" when sandbox is on; for gentle, compare the raw valve value from the evaluator frame (offsets in sc3kre `AB_ROLL` table). The 7 `post_state_change` calls and 3 farm removals still have to be extracted from `sc3simrun.c` and byte-checked. | 16 sites, one shared helper. Sandbox leaves demand stuck negative in the industrial valve (sc3kre measured), so ship off by default. |
| **Autosave** | X. Host timer on thread 0 raises a flag; the guest thread, from `hle_set_pump_hook`, runs the game's Save command (CLSID `0x410438DD`, one string argument, recipe at `SC3U 0x004108F3`) between city `vt+0x21C/+0x220` holds, then restores the city file name (city `vt+0x254/+0x258`). Skip while a button is held, a text field is focused (`sc3k_mods_text_field_focused`), lock count `city+0x144` is non-zero, or the city is under 20 s old. Write to `<city> (auto N min).sc3` via temp file and rename. | High user value. Needs a guest call from the host, so design it with the pump hook, not a new thread. Test: save and reload Berlin from the autosave. |
| **Salt water only at sea** | H on the generator vtable (`SIMDIRT 0x10020BE8` slot `+0x28`, `0x10017683`) plus a native flood fill writing the SIMECO salt bitmap through the game's own setter (`SIMECO 0x10008ECD`). Settings button "Recalculate salt water" calls it on the loaded city. | Medium. Core algorithm is documented in `verify/saltfix/RESULTS.md`; reimplement from that text, not from the C. |
| **Restore building** | H/X: Cocoa menu item calling the building's `GetAge/SetBirthdate` and the budget `Withdraw` (`SIMUTIL`/`SIMECO` building vtables, `0x43680CA9` QI). | Needs a way to pick the building under the query tool. |
| **Landfills** | H: replace router `SIMECO 0x100094A2` with a lifted copy that charges the nearest landfill with room, wrap `UpdateCell SIMRCI 0x10019DE1`, include the LFSTALL fix. | Large (about 900 lines in sc3kre). Do after Batch A is proven. Save compatible. |
| **Undo/Redo** | H: journal inside the game's occupant Insert/Remove, zone and terrain writes; `Cmd+Z`/`Cmd+Shift+Z` from the host. | Large (about 1,500 lines). Keep it separate from `spr.journal.*` (different thing, the SIMSPR anchor journal). |
| **Plop over zones, ROADOVER, ZONEDEMO, Move, TAB rotate** | H: wrapped predicates and CanZone/PlaceZone slots. All are "call sites inside the tool" gated by return address. | Medium each, behaviour is destructive (demolishes), so gate behind settings and add undo first. |

### 2.3 Performance (Batch A-B, measure first)

`TRANSIT_CLEAR` (`SimTransit+0x7158` = `0x00D57158`, call to `0x1000A5CB`) only matters on 1024 maps. Our `memset` is native, so measure with `SC3K_PERF=1` on a large save before building anything (potato-mode rules). `FAST_FTOL`: consider a native `msvcrt.dll!_ftol` override in the existing override table instead of a hook.

### 2.4 Roads and content (Batches C and D)

| Piece | Mapping |
|---|---|
| Overlay file serving | A, in `win32hle` file open: look in `SC3K_USER_DIR/overlay/<relative path>` first. This is a prerequisite for both batches and is about 50 lines. It also removes the need for writing into `work/game/`. |
| Data build tools | A: `re/tools/netmod/netpack.py` and friends are MIT Python. Run them against `work/game/Apps` to produce overlay files under `work/user/`. Never commit outputs. Check each script's dependencies before depending on it. |
| `sc3netmod` code (CROSS, SAVEBASE, RAMPS, RBT, DAV, `avx`, `bv`, `dbv`, `hw*`) | H: reimplement as post-lift hooks in `SIMNTWRK`, `SIMSPR`, `SIMGEOM`. Each C block lists its own site table with expected bytes; convert as in the header of this document. Order: CROSS and SAVEBASE first (everything else depends on base-id mapping), then OVERLAY, then rule packs. |
| Buildings | A: `bldimport`/`bat_growables` are Python/PowerShell; port the PowerShell to Python or `sh` on first use. User-supplied models only. |

## 3. Clean-room and licensing

- **sc3kre is MIT.** We may reimplement behaviour and credit it. `THIRD_PARTY.md` already lists it as an analysis reference. When a batch lands, add one line naming the behaviours taken (for example "churn, siren, hwyspeed, nopause, sandbox, autosave behaviour, addresses") and keep the MIT notice text. Hook bodies must be our own code (`sc3k_mods.c`); do not paste sc3kre C. The repo comment rules (`--strict-comments`) already push us to why-only comments.
- **Do not copy** the following. They are the same hazards `AGENTS.md` rule 3 names:
  - Windows injection, detour installers, `VirtualProtect` patch caves, naked `__asm` stubs, `CreateRemoteThread` launchers, version.dll forwarders (`sc3modldr`, `sc3mods`, `sc3launch`, harness `detour installer` blocks). Our equivalent is a post-lift source edit, so nothing here is reusable.
  - `sc3mods_patch.ps1` / `.sh` (they edit `SC3U.exe`).
  - **LGPL `sc3k-gzcom-dll` headers.** sc3kre excludes them from its repo, but its harness sources include `sc3mods_guard.h` and call GZCOM interfaces by hand. Do not vendor any GZCOM interface header from any source. We call guest functions by VA, so we never need one. If a batch needs an interface layout, write our own struct offsets from the verified analysis notes.
  - Any **EA/Maxis content**. sc3kre's `re/analysis/` notes quote offsets and ids but no bytes of game data. Keep it that way: the SC4 art tools (`sc4*`), sample building packs and the "gallery" images derive from EA assets or another EA game, so they stay out of git and out of scope.
  - **Community mods** (Apache Flyover, Civic Deals, Extra Cheats, SC3KU Enhancement Package by thronevintagetech and Null 45). sc3kre ships some with the authors' permission; we do not have it. RCZERO is described as taken "from thronevintagetech's SC3KU Enhancement Package v2026.11.09, MIT"; we should reimplement from the behaviour (a Release that runs at count zero must not free twice) and credit sc3kre, not copy.
- **MIT Python tools** (`re/tools/*`, `re/tools/netmod`) may be vendored under `third_party/` or run from `work/refs`. Prefer running from `work/refs` or a `tools/` rewrite so the audit stays simple. Outputs derived from the player's game files are gitignored (`work/`).
- **Third-party license in sc3kre's own notes:** the ModernCamera reference in ADR-017 is GPL-3.0 and already handled clean-room. Nothing in the sc3kre mods above needs GPL code.
- `python3 third_party/pcrecomp/tools/audit_repo.py .` must stay CLEAN. This document contains no game data, only addresses and the SHA already in `AGENTS.md`.

## 4. Prioritised port plan

Hook counts follow the existing convention (one per instruction). Test approach shorthand: **ST** `selftest_mods` unit test of the helper, **HK** `python3 tools/sc3k_hooks.py --verify` (count rises), **TM** `bash src/runtime/test_mods.sh`, **BL** load and run the Berlin save for N game days, **FD** `SC3K_DUMP_FRAMES` compare with `inspect_frames.py --fail-blank`.

| Batch | Contents | Hooks | Risk | Tests | Agent |
|---|---|---|---|---|---|
| **A0** (do first, small) | DSTR256 clamp; finish **CHURN**; NULLIMG/SPR_IMGREF/RCZERO guards | 2 + 9 + 5-6 = about 17 | Low. Each site is a single instruction with a verified expectation. | HK count +17, ST for `sc3k_mod_churn_value` (default, off, per-key), TM, BL on a 512 map with disaster, rotation soak | **opencode2** for CHURN (mechanical, 9 identical subs) after codex or claude extracts the three guard RVAs; **codex** for the DSTR256 and guard review |
| **A1** | HWYSPEED; NOPAUSE; SIREN part (a) after the in-game siren check; sprite loader budget/sleep (+ SPR_FOLLOW) | about 1 + 8 + 4 + 2-3 = 15-16 | Low-medium. NOPAUSE needs a counter that survives window close; sprite loader changes lock hold time. | ST (counter pairing, factor clamp), HK, BL 30 game days with Budget open and sim date moving, FD at zoom 1-3 on a big city before and after | **claude/sonnet** for NOPAUSE and siren design; **opencode2** for HWYSPEED and sprite constants once addresses are fixed |
| **A2** | SANDBOX and GENTLE (16 sites), plus settings | 16 | Medium. 7 posts and 3 farm removals need byte extraction first; stale-demand side effect (documented). | ST (decision table), HK, BL: count abandonments over one game year with and without, check no crash, farms stay | **codex** to extract and verify every site; **opencode2** to write the repetitive hooks |
| **B1** | Autosave (host timer + pump-hook save), P and 1-4 keys | 0-2 hooks, mostly host code | Medium. Guest call from the host is the risky part. | Save, kill, relaunch, load the autosave; run with an open dialog and with a text field focused; compare file size and no corruption | **claude/sonnet** (design) then **codex** audit |
| **B2** | Salt water only at sea (generator wrap + recalculation); Restore building; Move | about 3-6 | Medium | BL, FD of a 1024 map before and after, reload and compare salt cell count | **claude/sonnet** |
| **B3** | Landfills (independent, empty, LFSTALL) | about 6-10 | High. Replaces a router; sim accounting must stay exact. | ST of the bookkeeping, BL for 5 game years, compare valve room and waiting totals as sc3kre does (`BOOK>` log equivalent) | **claude/sonnet** (design) + **codex** audit |
| **B4** | Plop over zones, ROADOVER, ZONEDEMO, TAB rotate, undo journal | about 25-40 | High: destructive and interacts with the undo journal. Ship undo first. | BL with Berlin and bulldoze counts, save/load round trip, undo/redo exact replay | **claude/sonnet** |
| **C** | Overlay serving in `win32hle`, then the road/avenue/highway/roundabout family via `sc3netmod` ports | overlay about 1 file; hooks 100+ | Very high. Saves must still load without the mods. Data files are built from the player's own game files. | Round-trip: save with new pieces, reload with the batch off; frame dumps of each junction type; compare against `docs/gallery` descriptions | **claude/sonnet** for design and CROSS/SAVEBASE; **codex** for audit; **opencode2** only for table-driven rule-pack ports after the framework works |
| **D** | Building importer pipeline, styles, BA slots, civic looks | tooling plus hooks (about 10) | Medium-high, legal care. Only the player's own models and game files. | Import one sample building, grow it in a test zone, load without mods | **opencode2** for the Python port, **claude/sonnet** for hooks |
| **E** (deferred, planned in ADR Phase 4) | Guest-visible resolution and HUD reflow, zoom x2/x3, CELLFIX/DIRTCLIP/REPAINT8/INITSLACK | about 20 plus reflow | Very high | FD at several window sizes including odd heights; no out-of-surface writes | **claude/sonnet** with **codex** audit |

Why this order: A0-A2 are single-instruction hooks with checked bytes, they exercise the existing `sc3k_hooks.py` machinery, and they fix correctness issues (DSTR256, the stub churn setting, siren) before adding features. B and C add behaviour that changes saves or the sim and should come only after A is green.

## 5. Top 10 recommendations

1. **DSTR256 clamp** (2 hooks): without it, a disaster on a 512-1024 map writes past a 64 KB stack bitmap in guest memory.
2. **Finish No building churn** (9 hooks): the Settings checkbox exists but nothing consumes it, and anarchy rebuilds are the biggest source of rebuilds in a mature city (sc3kre measured 343 residential per 179 days to 0).
3. **Check, then complete, the siren fix**: zero-filled guest heap may mean no siren ever plays, and the per-vehicle state bug (part a) is the real cause.
4. **Sprite loader budget, sleep and follow** (2-3 hooks): buildings stay as footprint boxes after scrolling on big maps because the loader does about 5 buildings per 20 ms.
5. **Autosave** (host timer + pump-hook save): the most requested safety feature, and the Save command recipe is already documented.
6. **NOPAUSE** (8 hooks, setting off by default): the simulation no longer stalls while Budget or Preferences is open.
7. **HWYSPEED** (1 hook): one shared getter gives a visible, low-risk improvement, looks only.
8. **Crash guards** (NULLIMG, SPR_IMGREF, RCZERO, about 6 hooks): cheap, defensive, and sc3kre measured a crash around the 94th view rotation without the leak fix.
9. **SANDBOX and GENTLE** (16 hooks, off by default): requested by players, but extract and verify all 16 sites before coding and keep them behind settings.
10. **Add overlay file serving to `win32hle` early**: roughly 50 lines that make the road family (Batch C) and building packs (Batch D) possible without touching `work/game/`.

## Appendix: verification log

- Tool: `pefile` from the `lego-lotr-recomp` staghorn venv (read only), reading `work/game/Apps/<DLL>` at `RVA = address - 0x10000000`.
- Sites byte-matched: 9 SIMRCI churn operands (`3B 05 <global>` with the expected `0x1005xxxx` globals), `STRTSIM 0x100198CC` (`83 F8 50 73 03 33 C0 C3`), `STRTSIM 0x1001B44C` (`83 F8 50 73 04 33 C0 EB`), `SIMSPR 0x1004400E`, `SIMRCI 0x1001D646` and `0x1001D64C`, six NOPAUSE return sites, six SIMRCI abandonment roll calls (`E8 rel32`), `SIMSPR 0x10008AAF` (`D8 9E D4 03 00 00`) and `0x10008CD5` (`68 20 4E 00 00`), `AUDIO 0x1000AE6C`/`0x1000AEE0` (identical tails), `SimTransit 0x10007158` (`E8 6E 34 00 00`), `SIMCITY 0x10009D98` (`68 E8 03 00 00`), `SIMDSTR 0x1001E2E5/0x1001E2F4` (`FF 90 A8/AC 00 00 00`), and both HWYSPEED vtable slots (`0x1001DDC8`).
- Not yet checked: the 7 post-state-change calls and 3 farm removals for SANDBOX, the SPR_IMGREF/NULLIMG/RCZERO RVAs, the AUDIO actor slot bodies, and every `sc3netmod` table. Those are the first work item of their batches.
- Our own lifted shards in `work/lifted` were used to confirm lifted text for DSTR256 (`RECOMP_ICALL(MEM32(eax + 0xA8))` at `0x0097E2E5`) and the divide guard in AUDIO.
