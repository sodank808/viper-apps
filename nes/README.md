# NES

Status: runs in the host simulator, 2026-12-25. Moved out of the Viper firmware, where it was a built-in app; not yet run on a device as an ELF app (see "Untested on hardware").

An NES emulator as an ELF app (`app.viper.nes`, `nes://`, opens `.nes`). The core is nofrendo (Matthew Conte, with Neil Stevens' and others' work; `main/nofrendo/AUTHORS`), as esp-box-emu ported it to the ESP32, vendored in `main/nofrendo/` with Viper's changes. It installs to the SD card (`SDCARD_APPS` in this repo's `Makefile`). It needs firmware with app API level 6.

| URL | |
| --- | --- |
| `nes://game.nes` | plays the ROM: a name in a drive's `roms/` folder or a full path |
| `nes://game.nes?pal=1` / `?ntsc=1` | forces the region (else the REGION setting, whose AUTO lets nofrendo pick from the file name: "(Europe)", "(PAL)", ...) |
| `nes://game.nes?link=1` | Play together (the ROM picker's START): straight to link play's lobby |

The NES icon (`nes://` with no ROM) opens the firmware's ROM picker.

## Controls

| Viper | NES |
| --- | --- |
| D-pad | D-pad |
| A, B | A, B |
| Start | Start |
| Select | Select |
| X, or Start and Select together | the menu: RESUME, PLAY TOGETHER, REGION, SAVE GAME, RESET, QUIT |

Holding Select still closes the app, as in every app. B is the game's, so it doesn't go home while a game runs (it does from an error screen).

## Saves

A cart with battery RAM saves to `<rom>.sav` beside the ROM (`game.nes` saves `game.sav`), 8 KB, the save RAM as the game left it, which is what most other NES emulators read and write. It's read when the game starts, and written when the game changed it: checked every second, and when the menu opens, the region changes, PLAY TOGETHER opens link play, or the app closes. Each write goes to `<rom>.sav.tmp` first and is renamed over the save, so a power cut leaves the old save or the new one. (The built-in app this replaced never wrote saves: nofrendo looked for a file named after the cart in the current folder.) A link play match never writes a save, on either unit.

## Play together

Link play with another unit over `viper_link.h`: the OS runs and draws the lobby, and the match runs in lockstep (`nes_emu::NetplayDriver`, on `viper_link_sync.hpp`'s `game::InputSync`). Both units need the same ROM file, byte for byte; the file name may differ.

- **The lobby.** From the ROM picker's START (`link=1`) or the menu's PLAY TOGETHER. The room's content id is the ROM's CRC-32, so only a unit with the same ROM can join, and its title is the file name without `.nes`.
- **Settings.** The host chooses the region (NTSC 60 Hz or PAL 50 Hz, starting from the URL, the REGION setting or the file name), and for a cart with battery RAM whether the match starts from the host's save or from an empty one. The settings are `NetplaySettings` (version, content id, region, save CRC; 10 bytes) and a byte for the save choice. Both units pace frames by the region's frame length, whatever the lobby's tick.
- **The host's save.** When the match starts from it, the host sends its `<rom>.sav` (as read when the room opened) to the guest as reliable messages of 198 bytes, about a second for 8 KB; the guest answers once it has it all, and the host sends the start time, 400 ms ahead. Both power on with it in memory; the guest's own save isn't touched.
- **The match.** The host is controller 1, the guest controller 2. The picture shows "Player 1" or "Player 2" as it starts, "Waiting for <name>..." while the other unit's inputs are late, and the end: "<name> left the match.", "Lost the connection to <name>.", or "Out of sync at frame N.". A or B on the end screen goes back to the lobby.
- **Leaving.** A lockstep match can't pause, so Select (without Start) asks "Leave the match?"; A leaves (back to the lobby), B carries on.
- The log has what the firmware repo's `sim/tests/link_e2e.py --game nes` compares between two sims: `Netplay: match ...`, `Netplay: frame N hash H` (one a second), `Netplay: battery save sent ...` / `received the host's battery save ...` and `Netplay: ended at frame N: ...`. Keep their format.

## What's here

- `main/nofrendo/`: the core. Viper's changes are marked `Viper:`: frames are drawn into the buffer the app hands out (`nes_begin_frame()`), plain `malloc()`, the netplay determinism fixes (below), and the state hash (`nes/nes_hash.c`).
- `main/nes.{hpp,cpp}`, `video_audio.cpp`, `osd.c`: the glue: power on and off, regions, the pads, the frame, the sound, and the netplay seam.
- `main/nes_memory.c`: nofrendo's allocations, every one freed when the core stops, since the app is loaded and unloaded many times a session.
- `main/nes_emu_host.hpp`: what the core reaches the platform through (the frame, the pads, the sound): the parts of the firmware's `emu::Host` it uses, in namespace `nes_emu`, since the simulator links every app into the OS, which has `emu::` too.
- `main/nes_emu_netplay.{hpp,cpp}`: a copy of the firmware's `emu::NetplayDriver` and `NetplayCore` (`components/emu_host`), in `nes_emu`; keep them in step. `main/nes_netplay.{hpp,cpp}`: `NesNetplayCore`, the core as a `NetplayCore`.
- `main/main.cpp`: the app: the ROM, pacing and frame skip, the indexed frame, saves, the menu, link play.
- `tests/`: `test_nes.cpp` (the core on `smoke.nes`), `test_nes_determinism.cpp` (below; the slow ones are `[long]`), `test_nes_netplay.cpp` (`NesNetplayCore` under the driver, as host and guest, over a clean and an impaired link), all in `viper_sim_app_tests` on a test host (`nes_test_host.hpp`), and `test_nes_boot.cpp` (the app on the booted OS: its icon, the smoke ROM in NTSC and PAL, a bad cart's error, the lobby). The ROMs are generated by the firmware repo's `sim/tests/roms/make_test_roms.py` (`smoke.nes`; `netplay_mmc3.nes`, `netplay_mmc2.nes` and `netplay_battery.nes`, built to be sensitive to everything the determinism rules cover).

## Picture, sound, speed

nofrendo draws 256 x 224 palette indexes (it shows lines 8 to 231) into the frame `viper_frame_set_indexed()` has the display stretch to the screen, which must be at least that big. The palette is nofrendo's, set once.

The APU makes a fixed 546 samples a frame at 32768 Hz (655 in PAL), stereo, handed a frame at a time to `viper_audio_stream_*()`, which plays them at the output's rate. That fixes the frame's length too: 16663 us (60.01 Hz) NTSC, 19989 us PAL.

The core is built at `-O2` with jump tables (the app around it at `-Os`). Frames are paced by the clock, at most two a loop to catch up; when frames take longer than their time the app skips drawing (up to 3 in a row), and the log has a timing line every 300 frames.

## Determinism

Lockstep needs the machine to be a pure function of the ROM, the power-on seed, the region and the pads given each frame. Drawing, frame skip, how frames are bunched, timing and whatever ran before must not change it. The rules the core keeps, and changes to it must too:

1. **Pads are latched once, at the start of every frame** (`nes_setpads()`).
2. **Drawing has no side effects outside the bitmap.** Sprite 0 hit, the sprite overflow flag and the MMC2/MMC4 latches happen the same whether a line is drawn or not.
3. **The APU runs a fixed number of samples a frame** (above), not the output's rate: length counters and DMC IRQs advance per sample.
4. **No `rand()`, clock or timer inside emulation.** Power-on OAM and CHR RAM come from a generator seeded from the power-on seed.
5. **Every static is reset when a game starts.** A new mapper's `init` must reset all of its statics.
6. **Integer timing** for the scanline cycles. The APU's float accumulators only add, subtract and compare, which single precision does the same on the ESP32-S3 and on hosts.

What differs between units by design is settled at the start: the ROM (checked by CRC), the region (the host's) and the save RAM (the host's, or zero, put in before the first frame).

`nes.hpp` has the seam: `nes_set_power_on_seed()`, `nes_set_power_on_save_ram()`, `nes_run_frame(pad1, pad2, draw)`, `nes_state_hash()` (about 15 KB hashed: work RAM, battery RAM, nametables, CHR RAM, the CPU, PPU, APU and mapper state), `nes_frame_us()`, and for the app around a match `nes_set_overlay()`, `nes_present()`, `nes_cart_info()` and `nes_name_is_pal()`.

## Untested on hardware

Everything since the move: the app ran on devices as a built-in app (Play together was played on two units, 2026-11-11), but as an ELF app it's only been run in the simulator. To check on a Proto1:

- speed against the built-in app it replaced (the timing line), and sound;
- saves: written beside the ROM on the SD card, read back on the next launch, not written during a match;
- Play together on two units, with a battery cart (the host's save going over as messages);
- the menu over the game, and that the app frees everything when closed (open and close it a few times, then look at the heap).

## License

nofrendo's files say they're under the GNU Library General Public License, version 2; this app as a whole is GPL-2.0 (`LICENSE`), which the LGPL allows. `main/nofrendo/AUTHORS` lists its authors.
