#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Region override options
enum class RegionOverride {
    AUTO = 0, // Use ROM detection
    NTSC = 1, // Force NTSC (60Hz)
    PAL = 2   // Force PAL (50Hz)
};

void reset_nes();
// Returns false if the cartridge can't be loaded (bad header, unsupported
// mapper); the core is left deinitialized.
bool init_nes(const std::string &rom_filename, uint8_t *romdata, size_t rom_data_size);
bool init_nes_with_region(const std::string &rom_filename, uint8_t *romdata, size_t rom_data_size,
                          RegionOverride region_override);
// Why the last init_nes() failed, e.g. "Unsupported mapper 6".
std::string nes_load_error();
// One single-player frame with the host's pads. draw: render and present it
// (the first frame after power-on always is). The other runs the port's
// fixed skip pattern (renders every 2nd frame, presents every 3rd), for
// tests. Both return the frame's length in ms.
uint32_t run_nes_rom(bool draw);
uint32_t run_nes_rom();
void deinit_nes();

// --- Deterministic stepping, the seam nes_emu::NetplayCore sits on --------
// (the firmware's docs/design/multiplayer.md, "Emulator netplay"; rules in
// ../README.md). Emulated state is a pure function of the ROM, the power-on seed,
// the region, and the pads given to each frame. Drawing, frame skip, how
// frames are bunched (catch-up), and host timing change only what's seen and
// heard.

// One NES controller as the console reads it: bit 0 A, 1 B, 2 Select,
// 3 Start, 4 Up, 5 Down, 6 Left, 7 Right. From VIPER_BUTTON_* bits.
uint8_t nes_pad_bits(uint32_t buttons);

// Seed for the power-on contents of OAM and CHR RAM, used by the next
// init_nes(). Defaults to 0; netplay passes the session seed so every unit
// powers on the same machine.
void nes_set_power_on_seed(uint32_t seed);

// Battery RAM for the next init_nes() only, written right after the cart is
// inserted and before any frame runs, in place of whatever was loaded then
// (nofrendo reads a file named after the cart, which differs between units).
// Shorter than the battery RAM: the rest is zero. Empty: all zero, except a
// trainer at $7000, which is copied from the ROM again. `data` is read during
// init_nes(); it needn't outlive it. Single player never calls this.
void nes_set_power_on_save_ram(std::span<const uint8_t> data);

// One emulated frame in microseconds, pal or not: the APU's samples per
// frame at its fixed rate (32768 Hz), 546 or 655, so playing a frame's audio
// takes exactly one frame. 16663 (60.01 Hz) and 19989 (50.03 Hz).
uint32_t nes_frame_us(bool pal);

// Run exactly one emulated frame with these pads (controller 1 and 2).
// draw: render and present the frame; false skips both. run_nes_rom() is this
// with the host's pads.
void nes_run_frame(uint8_t pad1, uint8_t pad2, bool draw);

// Hash of the emulated state (CPU, RAM, PPU, APU, mapper, battery RAM, pads).
// About 15 KB hashed per call; meant for every N frames, not every frame.
uint32_t nes_state_hash();

// The cartridge's battery RAM (8 KB, mapped at $6000), for syncing a save
// before a match. Valid between init_nes() and deinit_nes().
std::span<uint8_t> nes_save_ram();

// The console's 2 KB of work RAM, for tests and desync reports.
std::span<const uint8_t> nes_ram();

// --- For the app around a netplay match -----------------------------------
// Output only: none of this touches emulated state.

// Drawn over the picture before each frame is presented: `pixels` is the
// frame as the screen gets it, one NES palette index (0-63) per pixel,
// `width` x `height` at a stride of `width`. nullptr: no overlay. The
// picture under it is drawn again from scratch on the next drawn frame.
using NesOverlay = void (*)(uint8_t *pixels, int width, int height, void *ctx);
void nes_set_overlay(NesOverlay overlay, void *ctx);

// The last drawn picture, 256 x 224 palette indexes (out holds 57344 bytes),
// and the palette (256 RGB565 colors); for the pause menu. Valid between
// init and deinit.
void nes_copy_picture(uint8_t *out);
const uint16_t *nes_palette565();

// Present the last drawn picture again, with the overlay, when no frame runs
// (netplay waiting, or a match that ended). Valid between init and deinit.
void nes_present();

// What a cart's iNES header says, without loading it
struct NesCartInfo {
    bool valid = false; // an iNES header
    int mapper = -1;
    bool supported = false; // the core has the mapper
    bool battery = false;   // battery-backed RAM: the game saves
};
NesCartInfo nes_cart_info(std::span<const uint8_t> rom);

// Whether nofrendo's region detection would pick PAL for this file name
// ("(Europe)", "(PAL)", ...), which is all it goes by
bool nes_name_is_pal(const std::string &rom_filename);
