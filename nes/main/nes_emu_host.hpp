#pragma once

// What the NES core reaches the platform through: the frame, the pads, the
// sound. The parts of the firmware's emu::Host (components/emu_host) the core
// uses, in a namespace of its own (the host simulator links every app into
// the OS, which has emu:: too). The app implements it on viper_app.h
// (main.cpp); the simulator's tests on memory (tests/nes_test_host.hpp).

#include <cstddef>
#include <cstdint>
#include <optional>

namespace nes_emu {

class Host {
  public:
    virtual ~Host() = default;

    // Video: a frame is viewport width x height bytes, each a palette index,
    // at a stride of the width.
    virtual void set_viewport(size_t width, size_t height) = 0;
    /// 256 RGB565 colors (red in the top 5 bits), or nullptr for none. The
    /// host copies them.
    virtual void set_palette(const uint16_t *palette) = 0;
    /// The buffer the next frame is drawn in, or nullptr to draw nothing.
    /// Asked once for each drawn frame, which is then presented with
    /// end_frame().
    virtual uint8_t *begin_frame() = 0;
    virtual void end_frame() = 0;

    // Input: one NES controller (nes_pad_bits()'s layout), 0 or 1. Only
    // single player (run_nes_rom()) asks; netplay passes the pads itself.
    virtual uint8_t pad(int player) = 0;

    // Sound: one emulated frame's stereo samples at `rate`, made as the frame
    // runs (skipped frames too). Opening again changes the rate.
    virtual void open_audio(uint32_t rate) = 0;
    virtual void play_frame_audio(const int16_t *stereo, size_t frames) = 0;
    virtual void close_audio() = 0;
};

/// Register the host; nullptr unregisters
void set_host(Host *host);
/// The registered host; with none, one that draws and plays nothing (and
/// says so in the log)
Host &host();

/// Pack 8-bit channels into RGB565, as VIPER_RGB565() does
inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

} // namespace nes_emu
