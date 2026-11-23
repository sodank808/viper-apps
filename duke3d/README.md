# Duke Nukem 3D

Status: work in progress, not playable. The engine builds for the device and passes the loader's check, but the game hasn't run anywhere yet, and as built it's too big to load on a device. Current as of 2026-11-22.

Duke Nukem 3D as an ELF app: the Build engine and the game from [Chocolate Duke3D](https://github.com/fabiensanglard/chocolate_duke3D), by way of [jkirsons' ESP32 port](https://github.com/jkirsons/Duke3D), with Viper's platform in place of SDL. It's meant to play the shareware `DUKE3D.GRP` (v1.3D) and the full game's (v1.3D, or Atomic Edition v1.4/v1.5).

[DESIGN.md](DESIGN.md) is the plan: what's left, in phases, and the memory and speed budgets.

## The game's data

3D Realms released the code, not the game's data. Copy a `DUKE3D.GRP` into the app's folder on the device (`apps/app.viper.duke3d/`); without one, the app says where it goes. The shareware GRP may be shared unmodified, but it isn't in this repo.

## Layout

- `main/engine/`: the Build engine, from jkirsons/Duke3D at 4118f74 (2018-12-17). Every change is marked `Viper:`.
  - `display.c` was the SDL driver; it now keeps only the engine's side (the video mode's variables, the 2D line drawing, Ken's timer) and asks the app for the screen, palette, keys and clock through `../duke_platform.h`.
  - `viper_compat.h` is the platform header (`platform.h` includes it), in place of the ESP32 port's `esp32_compat.h`. `duke_attr.h` stands in for ESP-IDF's `esp_attr.h`, `duke_sdl.h` for the few SDL calls left in the game, and `duke_libc.h` routes the C library calls the firmware doesn't export to `../duke_libc.c`.
  - `mmulti.c` and `network.c` are the network play the game links against; Viper plays alone.
- `main/game/`: the game (Chocolate Duke3D's, with jkirsons' changes).
- `main/audiolib/`: the Apogee Sound System's mixer (multivoc), for sound effects. `dsl.c`, its output driver, is a stub that reports no sound device.
- `main/duke_app.cpp`: the app (`viper_app_t`), the engine's thread and the turn between it and `loop()`, video and input.
- `main/duke_libc.c`: POSIX files over `FILE *`, `rand()`, the clock, `atof()`, and `exit()`, which returns to the app.

## Building

The vendored C is built as its 2018 ESP-IDF 3 build had it (`main/CMakeLists.txt`): GCC 14's errors for mixing pointers and integers are warnings again, header-defined variables are merged (`-fcommon`), and `int32_t` is `int` rather than ESP-IDF 5's `long`, since the code declares the same functions with both. These flags apply to the engine's files only; the app's own code builds as usual.

## License

- The game (`main/game/`) is under the GNU General Public License, version 2 (`main/game/LICENSE`), as 3D Realms released it. Fabien Sanglard's Chocolate Duke3D changes have his permission to use (chocolate_duke3D issue 48).
- The Build engine (`main/engine/`) is under Ken Silverman's Build license (`main/engine/BUILDLIC.txt`): free for non-commercial use, with credit. "Build Engine & Tools" Copyright (c) 1993-1997 Ken Silverman.
- The Apogee Sound System (`main/audiolib/`) is under the GNU General Public License, version 2 (`main/audiolib/LICENSE`).
- The app's own files (`main/duke_*`) are under the GNU General Public License, version 2, as the game they run.

"Duke Nukem" is a registered trademark of Gearbox Software; "Duke Nukem 3D" is copyright 3D Realms.

## Untested

Everything at run time: nothing here has run on a device or in the simulator yet.
