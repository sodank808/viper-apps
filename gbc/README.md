# Game Boy

Status: runs in the host simulator, 2026-12-25. Moved out of the Viper firmware, where it was a built-in app; not yet run on a device as an ELF app (see "Untested on hardware").

A Game Boy and Game Boy Color emulator as an ELF app (`app.viper.gbc`, `gbc://`, opens `.gb` and `.gbc`). The core is gnuboy (Laguna and Gilgamesh, with later work by others), as esp-box-emu ported it to the ESP32, vendored in `main/gnuboy/` with Viper's changes. It installs to the SD card (`SDCARD_APPS` in this repo's `Makefile`). It needs firmware with app API level 15 (`viper_link_update()`).

| URL | |
| --- | --- |
| `gbc://game.gb` | plays the ROM: a name in a drive's `roms/` folder or a full path |
| `gbc://game.gb?link=1` | Play together (the ROM picker's START): a link cable to another unit (below) |

The Game Boy icon (`gbc://` with no ROM) opens the firmware's ROM picker.

## Controls

| Viper | Game Boy |
| --- | --- |
| D-pad | D-pad |
| A, B | A, B |
| Start | Start |
| Select | Select |
| L, R | the previous or next palette (original Game Boy games) |

Holding Select closes the app, as in every app. B is the game's, so it doesn't go home while a game runs (it does from an error screen and in the lobby).

## Saves

A cart with battery RAM saves to `<rom>.sav` beside the ROM (`game.gb` saves `game.sav`), as the built-in app did. It's read when the game starts and written once the game has left it alone for about 2 seconds (at most 10 seconds after the first change), and when the app closes. Each write goes to `<rom>.sav.tmp` first and is renamed over the save, so a power cut leaves the old save or the new one. In Play together each unit keeps its own save, as in single player, so a trade or a battle's result is kept on both sides.

## Palettes

For original Game Boy games, L and R step through palettes, and a direction with A or B in the first two seconds picks the one the Game Boy Color would (Up+A red, ...). The choice is kept in the app's settings (`viper_prefs_*`, key `palette`).

## Play together: the link cable

Design: the firmware repo's `docs/plans/gbc_link_cable.md`.

1. **Pick the ROM, then START** ("START:2P" in the picker's hints).
2. **The lobby** is the OS's (`viper_link_lobby()`): Host a room or Find rooms. Rooms are two slots and take any game (content id 0): a cable joins two Game Boys whatever is in them, so different ROMs can play together (Pokémon Red with Blue). The room's title is the host's game.
3. **Start.** Both units power on their own game from the start, with the cable plugged in (`set_gameboy_link_cable()`). Each plays at its own pace; only the serial port's bytes cross (`gbc::LinkCable`, as reliable messages of type 1). While an exchange waits on the other unit's byte, the cable pumps the radio mid-frame with `viper_link_update()`.
4. **The other unit leaving** (or the connection going) unplugs the cable at its end: "<name> unplugged the cable" shows over the game for three seconds, and the game goes on. A transfer this side clocks then reads `$FF`, as with no cable. To play together again, leave and start over.
5. **Leaving:** holding Select closes the app, as in single player; link play closes with it.

The room's protocol number is 4.

### The log

```
GbcLink: cable in as slot <n>, <name> at the other end, playing <rom>
GbcLink: clocked <n>, clocked in <n>, no answer <n>, dropped <n>, out <hash>, in <hash>, stale <n>, pumps <n> (<us> us), fast <n>, holds <n> (<n> missed, <ms> ms, longest <ms> ms), paces <n> (<n> missed, <ms> ms), waits <n> (<n> missed, <ms> ms, longest <ms> ms)   (once a second)
GbcLink: <name> left; the cable is unplugged
GbcLink: a transfer went wrong (no answer <n>, dropped <n>); the last <n> events:
GbcLink: bytes stopped crossing (no answer <n>, dropped <n>); the last <n> events:
GbcLink trace:   -12.345 ms clock-dropped  sc 81 a 3c b 17   (one per event, oldest first)
```

`clocked`: transfers this Game Boy drove that got the other's byte; `clocked in`: transfers the other drove into this one; `no answer`: this side drove one with no one ready (read `$FF`); `dropped`: a clock that arrived after this side disarmed. `out` and `in` hash the bytes given and got, in order: one unit's `out` equals the other's `in` when every byte crossed. `stale`: readies for a wait this side already clocked, ignored. `pumps`: how often the cable polled the link mid-frame while waiting, and the time that took. `fast`: transfers clocked on the Color's fast clock. `holds`: times emulation stopped to wait for the other's byte during an exchange (up to 40 ms). `paces` (fast clock only): frames this side waited (up to 25 ms) for the other's clock before running. `waits` (fast clock only): times this side, just armed mid-exchange, stopped emulating until the other's clock came.

The firmware repo's `sim/tests/link_e2e.py --game gbc` compares the first six fields between two sims; keep the format.

## What's here

- `main/gnuboy/`: the core. Viper's changes are marked `Viper:`: lines are written as palette indexes straight into the frame the app hands out, with a palette bank per change of palette mid-frame (`lcd.c`), plain `malloc()`, no ESP-IDF headers (`gb_attr.h`), and `IS_LITTLE_ENDIAN` set in `defs.h` (the simulator doesn't take an app's compile definitions).
- `main/gameboy.{hpp,cpp}`: the glue: power on and off, the pads, the frame and its palette, the sound, battery RAM, palettes, the serial port.
- `main/gb_link_cable.{hpp,cpp}`: the link cable between two serial ports over a message link, with a delay.
- `main/gbc_emu_host.hpp`: what the core reaches the platform through (the frame, the pads, the sound): the parts of the firmware's `emu::Host` it uses, in namespace `gbc_emu`, since the simulator links every app into the OS, which has `emu::` too.
- `main/main.cpp`: the app: the ROM, pacing and frame skip, the indexed frame, saves, palettes, link play.
- `tests/`: `test_gbc.cpp` (the core on `smoke.gb` and `link_cable.gb`, as master, slave and unplugged) and `test_gb_link_cable.cpp` (the cable between two models of the serial port), both in `viper_sim_app_tests` on a test host (`gbc_test_host.hpp`), and `test_gbc_boot.cpp` (the app on the booted OS: its icon, the smoke ROM running, palettes, saves, the touch gamepad). The ROMs are generated by the firmware repo's `sim/tests/roms/make_test_roms.py`.

## Picture, sound, speed

gnuboy draws 160 x 144 palette indexes into the frame `viper_frame_set_indexed()` has the display scale to the screen. A frame has 256 palette entries: three banks of 64 for the game's colors (a game that changes its palette mid-frame gets a new bank, up to three a frame; more than that shows the last bank's colors for the rest of the frame), and two (`kGameboyBlack`, `kGameboyWhite`) for the messages drawn over the game. The palette is handed to the display only when it changed.

The sound is 32768 Hz stereo, handed a frame at a time to `viper_audio_stream_*()`, which plays it at the output's rate. A frame is 16743 us (59.73 Hz).

The core is built at `-O2` with jump tables (the app around it at `-Os`). Frames are paced by the clock, at most two a loop to catch up; when frames take longer than their time the app skips drawing (up to 3 in a row), and the log has a timing line every 300 frames.

## Untested on hardware

Everything since the move: the app ran on devices as a built-in app (Tetris versus over the cable on two Proto1s, 2026-11-26), but as an ELF app it's only been run in the simulator. To check on a Proto1:

- speed against the built-in app it replaced (the timing line), and sound;
- saves: written beside the ROM on the SD card, read back on the next launch;
- colors: original Game Boy palettes, a Color game, and a game that changes its palette mid-frame;
- the link cable on two units: Tetris, and a fast-clock game (Mario Tennis, which didn't work as a built-in app either), watching `holds`, `paces` and `waits`;
- that the app frees everything when closed (open and close it a few times, then look at the heap).

## License

GPL-2.0 (`LICENSE`), gnuboy's license. gnuboy's files carry no license headers; upstream gnuboy is distributed under the GNU General Public License, version 2.
