# Duke Nukem 3D: the port's plan

Status: in progress. Phase 0 (the import, building and passing the loader's check) is done; the game hasn't run yet. Current as of 2026-11-22.

This plan ports Duke Nukem 3D to Viper as an ELF app on the SD card, the way Doom ([`../doom/`](../doom/)) and Wolfenstein 3D ([`../wolf3d/`](../wolf3d/)) are. It plays the shareware `DUKE3D.GRP` (v1.3D) and the full game's (v1.3D, or Atomic Edition v1.4/v1.5). It doesn't attempt EDuke32's features (Polymost, mods, CON extensions).

## Why it fits

- **The renderer is all software.** Duke3D runs on Ken Silverman's Build engine. It draws an 8-bit palettized screen (320x200 by default) in integer fixed point: walls as columns, floors and ceilings as spans, and sprites. It never used a GPU; the OpenGL renderers came later in source ports. So output works like Doom's: draw into an 8-bit buffer and pass it to `viper_frame_set_indexed()` with the palette.
- **It already runs on a weaker ESP32.** [jkirsons/Duke3D](https://github.com/jkirsons/Duke3D) (2018) runs on an ODROID-GO, which has an original ESP32 (LX6, 240 MHz) and 4 MB of PSRAM. It's Chocolate Duke3D with an SDL stand-in and an ILI9341 driver. [bozont/Duke3D](https://github.com/bozont/Duke3D) is a 2021 fork that adds a Bluetooth keyboard and drops the `IRAM_ATTR`s. Neither one plays music.
- **Doom and Wolfenstein 3D already built most of the platform.** The engine on a thread of its own that hands `loop()` the turn wherever it would wait (Wolfenstein's model), indexed frames, the audio ring on the audio tap, `longjmp()` back to the app on an error, the scratch loan (`viper_memory_scratch()`), and the leak and relaunch boot tests all carry over.

## Where the code comes from

From **jkirsons/Duke3D** at `4118f74` (2018-12-17), not the 3D Realms source release (videogamepreservation/dukenukem3d). That release is DOS code: Watcom inline assembly in `pragmas.h`, `a.asm` for the inner loops, VESA and DOS timer code, and the MACT control library only as a binary `.lib`. Chocolate Duke3D (fabiensanglard/chocolate_duke3D, at `1cfa190` for comparison) already replaced all of that with portable C, and the jkirsons tree adds ESP32 work worth keeping: the big tables marked for PSRAM (`EXT_RAM_ATTR`, no-ops in an app), `tiles[]` allocated rather than static, a tile cache sized to what `malloc()` can give, and the Apogee Sound System's mixer (`audiolib/`, GPL) for sound effects.

What's in `main/` and how it differs from upstream is in [README.md](README.md#layout).

## Memory budget

Memory is the main risk. A device with 8 MB of PSRAM has about 1.2 MB free at the home screen, plus the 2 MB the scratch loan lends (the emulators' ROM buffer, which nothing else uses while an ELF app runs): about 3.2 MB in all.

Phase 0 measured the app as built (`xtensa-esp32s3-elf-size`):

| | |
| --- | --- |
| Code (`.text`) | 562 KB |
| Read-only data and data | 32 KB |
| **Static tables (`.bss`)** | **1,805 KB** |
| What the loader must allocate | about 2.4 MB |

So the app as it stands doesn't load: its static tables alone are more than the PSRAM free at the home screen, and the loader allocates them before the app runs, so the scratch loan can't hold them. The plan's earlier estimate (about 1 MB of tables) was low. The largest:

| Table | KB | What it is |
| --- | --- | --- |
| `hittype` | 288 | per-sprite game state, `MAXSPRITES` (4096) of them |
| `wall` | 256 | `MAXWALLS` (8192) |
| `sprite` | 176 | `MAXSPRITES` |
| `cac` | 108 | the cache's object list, `MAXCACHEOBJECTS` (9216) |
| `smost` | 100 | sized for `MAXXDIM` x `MAXYDIM` (1600x1200) |
| `script` | 80 | the compiled CON code |
| `pvWalls` | 72 | the potentially visible walls |
| `slopalookup` | 64 | the slopes' shade lookups (`MAXXDIM`) |
| `tsprite`, `sector`, `inputfifo` | 44, 40, 40 | |

Phase 2 fixes it, in this order, measuring after each:

1. **`MAXXDIM` x `MAXYDIM` to 320x240** (from 1600x1200): `smost`, `slopalookup`, `lwall`, `swall` and the other per-column and per-row tables shrink about five times.
2. **One player.** The network and multiplayer tables (`inputfifo`, `recsync`, `permfifo`, the `bak*` packet tables, `ps[]`) are sized for `MAXPLAYERS` (16) and the network. Viper plays alone (link play would be a project of its own), so `MAXPLAYERS` goes to 1 or 2 if the game code allows, or the tables shrink.
3. **The big tables become pointers** (`wall`, `sprite`, `hittype`, `sector`, `cac`, `script`, ...), allocated at startup from the scratch loan, as Doom's `doom_statics.cpp` does for PrBoom. The code indexes them the same way.
4. **Smaller limits** (`MAXWALLS`, `MAXSPRITES`) only if that's not enough: sized from the largest map in the Atomic Edition, with `Error()` saying so when a map goes over.

After that, the tile cache gets the rest of the scratch loan. A shareware level's art won't all fit, so the cache purges and rereads from the SD card, as Doom's zone does. That's fine while a level loads but stutters mid-level, so log every cache miss.

**Internal RAM.** Nothing big goes there. The hottest lookup tables (`ylookup`, the `lookups`/`horizlookup` that `slopevlin` uses, the sine table) can go in `.shared_dram`, as Doom's 40 KB do, chosen from a profile.

## CPU budget

Build costs more per pixel than Doom. Sloped floors use `slopevlin`'s per-pixel divide, mirrors draw the scene twice, rooms over rooms draw more geometry, and there are more sprites, many of them translucent. A 486DX2-66 ran it at about 20 fps at 320x200, and the S3's integer speed is in that range or better. But an ELF app's code runs from PSRAM through the cache, and so do the textures.

- **Start at 320x200 scaled to the screen,** like Doom. Most Viper boards are 320x240, and Build renders 320x240 natively (`getvalidvesamodes()` offers both). Try it once the frame rate is known: it costs 20% more pixels but drops the scaling.
- **Profile on a device** with `viperctl profile`. The jkirsons port's `IRAM_ATTR` list is a good first guess at where the time goes: `draw.c`'s `hline` and vline loops, `wallfront`, `parascan`, `transmaskvline2`, `dorotatesprite`, `displayrooms`, and multivoc's `MV_Mix`.
- **Running from IRAM is opt-in** (`.shared_iram` with the firmware's `CONFIG_ELF_LOADER_SHARED_IRAM`, which turns memory protection off). Use it only if a profile shows a large win, and as a build variant, not the default.
- **Game logic runs at 30 Hz** (`TICSPERFRAME` 4 on a 120 Hz `totalclock`) and rendering is separate, so frames can be dropped while the logic keeps time. `totalclock` comes from the frames' time (`duke_ticks_ms()`), which the simulator's tests drive.
- **Sound mixing** runs on the engine's thread into the ring (below). If it shows up in the profile, move it to a task on the other core.

## Sound

- **Sound effects:** audiolib's multivoc mixes up to 8 voices of the GRP's VOC and WAV sounds into a ring ahead of the audio tap, which reads it at the device's rate, as Wolfenstein's does. Its output driver (`audiolib/dsl.c`) is a stub until phase 4: it reports no device, and the game plays without sound.
- **Music:** the ESP32 ports have none. Duke's songs are standard MIDI files in the GRP, and the original played them on an OPL2 through `al_midi.c` with the General MIDI bank in `gmtimbre.c`. Use Doom's or Wolfenstein's OPL (dbopl) with that bank. Two apps here already carry a copy of dbopl; a third is a reason to share it (a library in the SDK).

## Input

Duke needs more buttons than Doom. Proposed mapping:

| Button | Alone | With Select held |
| --- | --- | --- |
| D-pad up / down | Move | Look up / down |
| D-pad left / right | Turn | Previous / next inventory item |
| L / R | Strafe | |
| A | Fire | Use inventory item |
| B | Open / use | Quick kick |
| X | Jump | Next weapon |
| Y | Crouch | Map |
| Start | Menu | |

Select tapped by itself opens the map. Menus get menu keys, as Wolfenstein's do. Boards without X and Y need double presses as Wolfenstein has. Autorun and auto-aim are on by default. Later: aim up and down by tilting, with the IMU.

## Files, saves and errors

- **Files** go through `duke_libc.c`: the engine reads the GRP with POSIX `open`/`read`/`lseek`, which the firmware doesn't export, so these run over `FILE *`.
- **Saves and config** (`DUKE3D.CFG`, `GAME*.SAV`) go to `viper_data_path()`. Saves store pointers (below), so they need the same offset change to load across launches.
- **Errors.** `Error()` and `exit()` go back to the app (`duke_quit()`, a `longjmp()` to the top of the engine's thread), which shows the message and closes on a button press.

## The simulator: 64-bit, names, relaunching

The simulator compiles every app here into one program for a 64-bit host:

- **Pointers in 32-bit words.** `gamedef.c` stores `(int32_t) scriptptr` in `labelcode[]` and in `script[]` itself, for jumps, states and actions, and actors keep script pointers in `hittype[].temp_data[]` (`T5`, the action). Convert these to offsets from `script` (the fix later ports made), with a helper so every read goes through it. This touches `actors.c`, `gamedef.c`'s `parse()`, `player.c` and saves, so it's the riskiest edit to the game: compare a demo's playback before and after. The engine has more of the same (`FP_OFF()`, `intptr_t` that was 32 bits); GCC 14's `-Wint-conversion` points at them.
- **Names.** The engine's globals (`sprite`, `wall`, `ps`, `Error`, `main`, ...) would collide with other apps' and the firmware's. Wolfenstein's answer carries over: a generated header that gives each a prefix (`tools/gen_names.py`).
- **Globals keep their values** from one launch to the next, where a device loads the app afresh. Wolfenstein copies its engine's sections when it first opens and puts them back (with Clang); the same works here.
- **`__APPLE__` and `PLATFORM_*`.** The code has macOS and Unix branches (`global.h`, `game.c`, `engine.c`) that the simulator's compiler would take. Every one should test `PLATFORM_VIPER` instead.

Until this phase is done the app has no `info.json`, so the simulator doesn't compile it.

## Phases

Each phase is its own commit, made when it's verified.

0. **Import (done).** The code as described, the app's shell, and the engine building for the device: `make APP=duke3d` builds `app.elf` and `check_app_elf.py` passes (API level 1). The SDL driver became `engine/display.c` on `duke_platform.h`, the libc calls the firmware doesn't export went to `duke_libc.c`, and the sound driver is a stub.
1. **The simulator.** 64-bit fixes, the names prefix, relaunching, `PLATFORM_VIPER` branches, `info.json`, and `tests/test_duke3d_boot.cpp`: opening without a GRP shows the message; with `VIPER_SIM_DUKE3D_GRP` set, it plays the first demo, opens the menu and starts E1L1. Done when the all-apps and leak tests pass, the app opens three times without growing, and the title and E1L1 show in the simulator. The simulator is where the game first runs, since it's the fastest loop.
2. **Memory (device).** The steps above, until the app loads on a device with room for the cache. Done when the title, then E1L1, render on a device, with code, table, cache and free PSRAM sizes recorded in the README.
3. **Input and saves.** The button mapping, menu keys, config and saves in the data folder. Done when E1L1 can be finished, saved and loaded in the simulator.
4. **Sound effects.** multivoc, the ring and the audio tap. Done when sound effects play without crackling in the simulator, then on a device.
5. **Performance (device).** Profile, place hot tables in `.shared_dram`, check the IRAM experiment, and try 320x240. Done when the frame rate in E1L1's opening area and in the slowest room found in E1 is recorded, and the cache-miss log shows no rereads mid-level after warm-up.
6. **Music.** MIDI through dbopl with the `gmtimbre` bank. Done when E1's music plays alongside sound effects without frame drops.
7. **Polish.** Haptics (damage and firing, as Doom does), the icon, a way to fetch the shareware GRP (as Wolfenstein's `fetch_shareware.sh` does), and screenshots for the PR. Cutscenes (`animlib`) only if the memory allows.

## Open questions

- **License.** Duke3D's game code is GPLv2, but the Build engine is under Ken Silverman's `BUILDLIC.TXT` (`main/engine/BUILDLIC.txt`), which allows non-commercial use only and requires credit. Every Duke3D port ships this mix. Check that it suits this repo before the app is merged.
- **Game data.** The shareware GRP (about 11 MB) may be shared unmodified but isn't the repo's to carry; phase 7 fetches it. Users bring the full game's GRP.
- **Frame rate.** Unknown until phase 5. If the 30 Hz logic can't run with at least about 15 drawn frames a second in normal rooms, it isn't worth shipping.
