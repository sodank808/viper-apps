#pragma once

// The Game Boy core (gnuboy, gnuboy/) as the app drives it: power on and off,
// one frame at a time, battery RAM, the link cable's serial port and the
// palettes for original Game Boy games. It reaches the platform through
// gbc_emu::host() (gbc_emu_host.hpp).

#include <cstdint>
#include <functional>
#include <span>
#include <string>

#include "gbc_emu_host.hpp"

namespace gbc {
class LinkCable;
class SerialPort;
} // namespace gbc

/// The picture's size
constexpr int kGameboyWidth = 160;
constexpr int kGameboyHeight = 144;
/// Palette indexes the core never draws with, for the app's overlay: the
/// picture's own colors are in 0-191 (up to three banks of 64 a frame)
constexpr uint8_t kGameboyBlack = 0xF0;
constexpr uint8_t kGameboyWhite = 0xF1;
/// The sound's rate (stereo)
constexpr uint32_t kGameboyAudioRate = 32768;
/// A Game Boy frame: 70224 cycles at 4.194304 MHz
constexpr uint32_t kGameboyFrameUs = 16743;

void reset_gameboy();
/// Power on with the ROM at `romdata`, which must stay put until
/// deinit_gameboy(). False when the core can't (out of memory).
bool init_gameboy(uint8_t *romdata, size_t rom_data_size);
/// One frame: the pad, the CPU to the next vertical blank, the sound and,
/// when the host gave a buffer, the picture
void run_gameboy_rom();
void deinit_gameboy();
/// The cartridge's battery-backed RAM (all of its banks), which is what a
/// .sav file holds. Empty when the cartridge has no battery or nothing is
/// loaded.
std::span<uint8_t> get_gameboy_battery_ram();
/// Fills battery RAM from a save, after init_gameboy() and before the first
/// frame. A shorter save fills the start; a longer one (some emulators append
/// clock data) is cut to fit. False when the cartridge has no battery RAM.
bool load_gameboy_battery_ram(std::span<const uint8_t> save);
/// True when the game has written battery RAM since the last call (or since
/// init_gameboy() / load_gameboy_battery_ram()); clears the flag.
bool take_gameboy_battery_ram_dirty();
/// Work RAM, $C000 on (32 KB, the CGB's banks in order). Empty before
/// init_gameboy().
std::span<uint8_t> get_gameboy_wram();

// The link cable (gb_link_cable.hpp). The running Game Boy's serial port, for
// LinkCable's constructor.
gbc::SerialPort &gameboy_serial_port();
/// Plug a cable in (nullptr: unplug) after init_gameboy(), which unplugs it.
/// While one is in, SC writes start timed transfers that the cable finishes,
/// and run_gameboy_rom() services it every scanline; without one SC is the
/// old stub (an instant 0xFF), as in single player.
void set_gameboy_link_cable(gbc::LinkCable *cable);

// ---- Palettes for original (monochrome) Game Boy games ----
//
// Color games set their own colors; these only change how a DMG game looks.

/// Four 0xRRGGBB shades, lightest (color 0) first, for the background and
/// window, and for the two sprite palettes (OBP0, OBP1).
struct GameboyPalette {
    const char *name;
    /// The Game Boy Color's boot ROM picks this palette when this is held
    /// as the game starts ("Up+A"), or nullptr for Viper's own palettes.
    const char *buttons;
    uint32_t bg[4];
    uint32_t obj0[4];
    uint32_t obj1[4];
};

/// Every palette, in the order L and R step through them. Index 0, the
/// original green, is the default.
std::span<const GameboyPalette> gameboy_palettes();
/// Use palette `index` (wrapped into range). Takes effect at once when a DMG
/// game is running, and for the next game otherwise.
void set_gameboy_palette(int index);
int get_gameboy_palette();
/// The palette the Game Boy Color's boot ROM gives a direction held alone or
/// with A or B (Up+A: red, Left+B: gray, ...), or -1 when no direction is
/// held, or more than one.
int gameboy_palette_for_buttons(const gbc_emu::Pad &pad);
/// True while a Game Boy Color game runs (palettes do nothing to it).
bool gameboy_is_color_game();
/// Called with the frame (palette indexes, 160 x 144) just before it's
/// presented, to draw over it (kGameboyBlack and kGameboyWhite are free).
/// Pass nullptr to stop. deinit_gameboy() clears it.
void set_gameboy_frame_overlay(std::function<void(uint8_t *pixels, int width, int height)> overlay);
