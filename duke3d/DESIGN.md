# Duke Nukem 3D: the port's plan

Status: implemented; phases 0 to 7 are done: the shareware episode plays on a device (a Viper Proto1) and in the simulator, with its controls on the buttons, saves in the data folder, sound effects, music and haptics, at 22 to 45 frames a second. The license question below is still open. Current as of 2026-12-01.

This plan ports Duke Nukem 3D to Viper as an ELF app on the SD card, the way Doom ([`../doom/`](../doom/)) and Wolfenstein 3D ([`../wolf3d/`](../wolf3d/)) are. It plays the shareware `DUKE3D.GRP` (v1.3D) and the full game's (v1.3D, or Atomic Edition v1.4/v1.5). It doesn't attempt EDuke32's features (Polymost, mods, CON extensions).

## Why it fits

- **The renderer is all software.** Duke3D runs on Ken Silverman's Build engine. It draws an 8-bit palettized screen (320x200 by default) in integer fixed point: walls as columns, floors and ceilings as spans, and sprites. It never used a GPU; the OpenGL renderers came later in source ports. So output works like Doom's: draw into an 8-bit buffer and pass it to `viper_frame_set_indexed()` with the palette.
- **It already runs on a weaker ESP32.** [jkirsons/Duke3D](https://github.com/jkirsons/Duke3D) (2018) runs on an ODROID-GO, which has an original ESP32 (LX6, 240 MHz) and 4 MB of PSRAM. It's Chocolate Duke3D with an SDL stand-in and an ILI9341 driver. [bozont/Duke3D](https://github.com/bozont/Duke3D) is a 2021 fork that adds a Bluetooth keyboard and drops the `IRAM_ATTR`s. Neither one plays music.
- **Doom and Wolfenstein 3D already built most of the platform.** The engine on a thread of its own that hands `loop()` the turn wherever it would wait (Wolfenstein's model), indexed frames, the audio ring on the audio tap, `longjmp()` back to the app on an error, the scratch loan (`viper_memory_scratch()`), and the leak and relaunch boot tests all carry over.

## Where the code comes from

From **jkirsons/Duke3D** at `4118f74` (2018-12-17), not the 3D Realms source release (videogamepreservation/dukenukem3d). That release is DOS code: Watcom inline assembly in `pragmas.h`, `a.asm` for the inner loops, VESA and DOS timer code, and the MACT control library only as a binary `.lib`. Chocolate Duke3D (fabiensanglard/chocolate_duke3D, at `1cfa190` for comparison) already replaced all of that with portable C, and the jkirsons tree adds ESP32 work worth keeping: the big tables marked for PSRAM (`EXT_RAM_ATTR`, no-ops in an app), `tiles[]` allocated rather than static, a tile cache sized to what `malloc()` can give, and the Apogee Sound System's mixer (`audiolib/`, GPL) for sound effects.

What's in `main/` and how it differs from upstream is in [README.md](README.md#layout).

## Memory budget

Done in phase 2; measured on a Viper Proto1 (firmware 30c765d9, 8 MB of PSRAM), which has about 2.3 MB of PSRAM free at the home screen (the plan's earlier figure, 1.2 MB, was older firmware's), plus the 2 MB the scratch loan lends.

As phase 0 built it, the app's static tables alone were 1.8 MB (2.4 MB with the code): the loader allocates them before the app runs, so they can't live in the loan. Now:

| | Phase 0 | Phase 2 |
| --- | --- | --- |
| Code (`.text`), as the loader reports it | 562 KB | 518 KB |
| Static tables (`.bss`) and data | 1,812 KB | 249 KB |
| PSRAM free while E1L1 plays | | 1.4 MB |
| Tile cache | | 375 KB (960 KB from phase 5, from the heap) |
| Engine memory at its peak (arena and heap) | | 3.07 MB |

What got it there, in order:

1. **`MAXXDIM` x `MAXYDIM` 320x240** (was 1600x1200; the screen modes are 320x200 and 320x240): the per-column and per-row tables (`smost`, `umost`, `lwall`, ...) shrank five times. 146 KB.
2. **`MAXTILES` 6144** (Build's own; Chocolate raised it to 9216), with an error if an art file goes past it, and **`MAXCACHEOBJECTS` 2048** (was 9216, one per tile): a cache this size holds a few hundred objects at once.
3. **The big tables come from the arena** (`game/duke_tables.c`, `duke_engine_tables_alloc()` in `engine.c`): `wall`, `sprite`, `hittype`, `sector`, `tsprite`, the sprite lists, `script`, `actorscrptr`, `cac`, `pvWalls`, `slopalookup`, `smost`, `permfifo`, `inputfifo`, `recsync`, `ps`, `SoundOwner`, `fta_quotes`, the interpolation tables and `msx`/`msy`: 1.35 MB. They're pointers now, allocated and zeroed at the top of the engine's thread (the CON compiler borrows `sprite[]` and `sector[]` for its labels, so before that), and the few `sizeof()`s of them (the saves, two `memset()`s, `SCRIPT_IS_REF()`) count elements instead.
4. **The game's logic and the sound mixer are built with `-Os`** (the renderer, `engine/`, keeps `-O2`): 73 KB of code.
5. `MAXPLAYERS` stays 16: maps place up to 16 player starts, and the game stops if it can't record one.

**The arena** (`duke_memory.cpp`) is first fit over the scratch loan, as Doom's zone is, with the heap behind it while 256 KB of PSRAM stays free. Every engine allocation goes through it (`duke_prefix.h` routes `malloc()` and friends), so closing the app frees everything. The tile cache took the arena's largest free block less 192 KB: 375 KB on a device. A shareware level's art is 6.6 MB, and with 375 KB the cache reread 3 to 4 MB of tiles from the SD card every 20 seconds or so, standing still in E1L1 (13 frames a second while it did). Since phase 5 it comes from the heap when that gives more, leaving the system 512 KB of PSRAM, up to 1.5 MB (`duke_memory_cache_alloc()`): 960 KB on a Proto1, with 0.4 MB of PSRAM free while E1L1 plays, and no rereads.

**Internal RAM.** Nothing big goes there. The hottest lookup tables (`ylookup`, the `lookups`/`horizlookup` that `slopevlin` uses, the sine table) can go in `.shared_dram`, as Doom's 40 KB do, chosen from a profile.

## CPU budget

Build costs more per pixel than Doom. Sloped floors use `slopevlin`'s per-pixel divide, mirrors draw the scene twice, rooms over rooms draw more geometry, and there are more sprites, many of them translucent. A 486DX2-66 ran it at about 20 fps at 320x200, and the S3's integer speed is in that range or better. But an ELF app's code runs from PSRAM through the cache, and so do the textures.

- **Start at 320x200 scaled to the screen,** like Doom. Most Viper boards are 320x240, and Build renders 320x240 natively (`getvalidvesamodes()` offers both). Try it once the frame rate is known: it costs 20% more pixels but drops the scaling.
- **Profile on a device** with `viperctl profile`. The jkirsons port's `IRAM_ATTR` list is a good first guess at where the time goes: `draw.c`'s `hline` and vline loops, `wallfront`, `parascan`, `transmaskvline2`, `dorotatesprite`, `displayrooms`, and multivoc's `MV_Mix`.
- **Running from IRAM is opt-in** (`.shared_iram` with the firmware's `CONFIG_ELF_LOADER_SHARED_IRAM`, which turns memory protection off). Use it only if a profile shows a large win, and as a build variant, not the default.
- **Game logic runs at 30 Hz** (`TICSPERFRAME` 4 on a 120 Hz `totalclock`) and rendering is separate, so frames can be dropped while the logic keeps time. `totalclock` comes from the frames' time (`duke_ticks_ms()`), which the simulator's tests drive.
- **Sound mixing** runs on the engine's thread into the ring (below). It was about 11% of the engine's work in a fight while it mixed in software `double`; in `float` (phase 5) it's a few percent.

## Sound

- **Sound effects:** audiolib's multivoc mixes up to 8 voices of the GRP's VOC and WAV sounds into a ring ahead of the audio tap, which reads it at the device's rate, as Wolfenstein's does. Its output driver (`audiolib/dsl.c`) runs the mixer a page at a time when `duke_sound.cpp` asks for samples, on the engine's thread at each turn, and the ring also advances with the clock when nothing reads it, because the game busy-waits for some sounds to end (README.md, "Sound").
- **Music:** the ESP32 ports have none. Duke's songs are standard MIDI files in the GRP, and the original played them on an OPL2 through Apogee's `al_midi.c`, with the instruments in the GRP's `D3DTIMBR.TMB` (the plan expected `gmtimbre.c`, which isn't in this tree; the GRP's bank is the one the game registers). Phase 6 plays them with Doom's OPL MIDI player and that bank (README.md, "How it runs"). Doom, Wolfenstein 3D and this app now each carry dbopl, and Doom and this app the whole player: a reason to make it a library in the SDK.

## Input

Done in phase 3; the table is in README.md ("Playing"). What shaped it:

- **Select can't be a modifier to hold**: the OS closes any app when it's held for 0.8 s, and an ELF app can't stop it. So Select is a chord, pressed with another button briefly (look up, the inventory, the quick kick, the weapons, centering the view), and tapped alone it's the map. Select with R is the OS's screenshot, so R has no chord.
- **Each press sends the keys for what the game is doing then**: playing, a chord, a menu (A is Enter and `Y`, B is Escape and `N`, so the yes/no questions are answered), or typing a saved game's name (A is Enter alone); its release lets go of the same keys. The game's default key bindings stay bound whatever the config says.
- Not done: boards without X and Y (jump, crouch). Wolfenstein 3D's double presses are the model.

## Files, saves and errors

- **Files** go through `duke_libc.c`: the engine reads the GRP with POSIX `open`/`read`/`lseek`, which the firmware doesn't export, so these run over `FILE *`.
- **Saves and config** (`DUKE3D.CFG`, `GAME*.SAV`) go to the save folder, `-save_dir` (`getSaveDir()` in `filesystem.c`), which the app sets to `viper_data_path()`. The game writes its config when it quits, and the app has it do so when it closes too. A new save is named for its level, as there's no keyboard.
- **Errors.** `Error()` and `exit()` go back to the app (`duke_quit()`, a `longjmp()` to the top of the engine's thread), which shows the message and closes on a button press.

## The simulator: 64-bit, names, relaunching

Done in phase 1; README.md has the details ("64-bit", "The simulator"). In short: the renderer's pointer "registers" are `intptr_t`; the CON script keeps offsets (plus a bias) instead of addresses; a generated header prefixes the vendored code's 1,462 globals; the simulator snapshots and restores the engine's variables between launches (Clang only); every allocation and open file is tracked and released at close; and the engine yields when it spins on the clock.

## Phases

Each phase is its own commit, made when it's verified.

0. **Import (done).** The code as described, the app's shell, and the engine building for the device: `make APP=duke3d` builds `app.elf` and `check_app_elf.py` passes (API level 1). The SDL driver became `engine/display.c` on `duke_platform.h`, the libc calls the firmware doesn't export went to `duke_libc.c`, and the sound driver is a stub.
1. **The simulator (done).** 64-bit fixes, the names prefix, relaunching, the tracked allocator, `info.json` and an icon, and `tests/test_duke3d_boot.cpp`: opening without a GRP shows the message; with `VIPER_SIM_DUKE3D_GRP` set, the title screens run to the main menu, New Game starts E1L1, and three launches leave nothing behind. (The shareware's demos are version 0, which the game doesn't play, so there's no demo to watch; README.md.) ASan found three upstream out-of-bounds bugs on the way, fixed. Not done: the `__APPLE__` branches in `global.h` and friends still take their macOS paths in the simulator, harmlessly so far.
2. **Memory (device) (done).** The steps in "Memory budget". On a Viper Proto1 the app loads in 830 ms, compiles the CON script, opens the main menu, starts E1L1 (in about 7 seconds) and walks, with the OS's loop at 24 to 25 frames a second while E1L1 plays (the engine's own frame rate is phase 5's to measure), and closes with nothing left open. Two upstream bugs only a device showed, fixed: `FixFilePath()` wrote a `/` over a name's end when `./` doesn't open (so `DEFS.CON` became `DEFS.CON/`), and `findGRPToUse()` left its directory open. The loader still frees one 58-byte allocation when the app closes; the engine allocates nothing outside the arena, so it's the engine thread's bookkeeping (the firmware doesn't export `pthread_attr_destroy()`).
3. **Input and saves (done).** The button mapping, menu keys, the config and saves in the data folder, checked in the simulator by a test that presses each control, saves, loads, and loads again after a relaunch, and on a device by hand (walking, turning, jumping, firing, saving, loading after a relaunch). The plan's "finish E1L1" was dropped: the test would have to play the level. Fixed on the way: `numplayers` started at 0 once `dummy_multi.c` was gone (phase 1), so every save said it was for the wrong number of players; the save menu's thumbnail was left purgeable, which a small cache reused (garbage, then a crash saving); and two tables sized for `MAXXDIM` were read one past their end (`startumost`, `startdmost`).
4. **Sound effects (done).** multivoc, the ring and the audio tap; checked in the simulator by a test that fires and hears it, and on a device by ear, with play still at 25 frames a second (28 to 32 on later firmware). Found on the way: configs saved by earlier phases said no sound device and sound off (they ran with `/ns`): `config.c` now always asks for a device, but the Sound menu's switch is the player's, so a config that says off stays off (the test device's was edited by hand); the premap's wait for the skill sound to end was an empty loop, which on Viper never ended (it gives the turn now); and once Duke made more than 254 calls into the firmware, the Xtensa linker failed an assertion, fixed by linking with `-z nocombreloc` (README.md, "Building"), which every app with that many calls will need.
5. **Performance (device) (done).** The app logs the engine's own frame rate, its time a frame and the tiles it read, every 5 s, and README.md has the numbers for each E1 level (22 to 45 frames a second; E1L1's opening 31 before this phase, 38 after) and how to profile. What it took:
   - **The drawing loops on locals.** The five hottest (`vlineasm4` for walls, `mvlineasm4` for masked walls, `hlineasm4` for floors and ceilings, `rhlineasm4`/`rmhlineasm4` for rotated tiles) kept their state in globals and stored pixels through a `uint8_t *`, which may alias anything, so every global was reloaded from PSRAM, through the GOT, for every pixel; and each pixel counted down `pixelsAllowed`, a debug counter that never runs out. Copied into locals: E1L1's engine time a frame went from 24.5 to 20.2 ms, with the simulator's screenshots unchanged pixel for pixel.
   - **The tile cache from the heap** (960 KB, "Memory budget"): no rereads mid-level.
   - **The mixer in float.** A fight's profile had the mixer at about 11% of the engine's work, nearly all of it libgcc's software `double`; it mixes in `float` now, on the S3's FPU, and works out a voice's volume once a call (`-fsingle-precision-constant` keeps audiolib's constants float).
   - **The game's clock leaves out reading the GRP** (README.md, "How it runs"): a level's first frames read megabytes of tiles, and the game played those seconds at once.
   - Not done, and why: the hot loops are a few dozen instructions each, so they stay in the instruction cache, and their time goes to texture, palette and screen accesses in PSRAM; running them from IRAM (`.shared_iram`, which needs memory protection off) wouldn't change that. `.shared_dram` for the palette tables is still open, as is 320x240 (the frame rate in E1L3 says not yet: 20% more pixels).
   - Fixed on the way: the tilted view (when the player is hit or dies) draws into a 320x320 tile, and `setviewtotile()` wrote 80 entries past `ylookup[]` (sized for 240 rows since phase 2), over the `sprite[]` pointer: the next frame crashed. `MAXYDIM` is 320 now, and the play test tilts the view (ASan caught the overflow before the fix).
6. **Music (done).** The GRP's MIDI songs on Chocolate Doom's OPL player (`main/music/`, from Viper's Doom), with `D3DTIMBR.TMB` converted to its GENMIDI layout (`audiolib/music.c`, in place of the `nomusic.c` stubs), mixed into the sound effects at 11 kHz. Heard on a Proto1 with sound effects; E1L1's opening 35 to 36 frames a second, from 38. The play test checks the menu's music is heard and E1L1 starts its song. Found on the way: Doom's copy of dbopl keeps its tables in memory Doom's app allocates (`doom_statics.cpp`), so here they're arrays; the player's volume has 16 steps, which put the game's default (64 of 255) at 3, so it takes 0 to 127 now (`I_OPL_SetMusicVolumeFine()`); and configs saved while the app passed `/nm` say music off (the test device's was edited by hand, as for sound in phase 4).
7. **Polish (done).** Haptics for hits and shots, from the player's health and ammo each turn (README.md, "How it runs"; the play test checks the pistol's click); a new icon, drawn by `tools/make_icon.py`; `tools/fetch_shareware.sh`, which fetches and checks the shareware's GRP and demos; and the simulator's screenshots for the PR. Cutscenes: the shareware has none, and the full game's (`animlib`, unchanged) are untested without its GRP.

## Open questions

- **License.** Duke3D's game code is GPLv2, but the Build engine is under Ken Silverman's `BUILDLIC.TXT` (`main/engine/BUILDLIC.txt`), which allows non-commercial use only and requires credit. Every Duke3D port ships this mix. Check that it suits this repo before the app is merged.
- **Game data.** The shareware GRP (about 11 MB) may be shared unmodified but isn't the repo's to carry; phase 7 fetches it. Users bring the full game's GRP.
- **Frame rate.** Unknown until phase 5. If the 30 Hz logic can't run with at least about 15 drawn frames a second in normal rooms, it isn't worth shipping.
