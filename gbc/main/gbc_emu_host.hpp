#pragma once

// What the Game Boy core reaches the platform through: the frame, the pad, the
// sound. The parts of the firmware's emu::Host (components/emu_host) the core
// used, reshaped for an indexed frame, in a namespace of its own (the host
// simulator links every app into the OS, which has emu:: too). The app
// implements it on viper_app.h (main.cpp); the simulator's tests on memory
// (tests/gbc_test_host.hpp).

#include <cstddef>
#include <cstdint>

namespace gbc_emu {

/// The Game Boy's buttons, as the core reads them each frame
struct Pad {
    bool up = false, down = false, left = false, right = false;
    bool a = false, b = false, start = false, select = false;
};

class Host {
  public:
    virtual ~Host() = default;

    // Video: a frame is 160 x 144 bytes, row by row, each an index into the
    // 256-color palette end_frame() gives.
    /// The buffer this frame is drawn in, or nullptr to skip drawing it.
    /// Asked once at the start of every frame; a drawn frame is then
    /// presented with end_frame().
    virtual uint8_t *begin_frame() = 0;
    /// The frame is drawn; `palette` is 256 RGB565 colors (red in the top 5
    /// bits) for its indexes, valid until the next frame.
    virtual void end_frame(const uint16_t *palette) = 0;

    // Input: read once at the start of every frame
    virtual Pad pad() = 0;

    // Sound: one emulated frame's stereo samples at `rate`, made as the frame
    // runs (skipped frames too).
    virtual void open_audio(uint32_t rate) = 0;
    virtual void play_frame_audio(const int16_t *stereo, size_t frames) = 0;
    virtual void close_audio() = 0;
};

/// Register the host; nullptr unregisters
void set_host(Host *host);
/// The registered host; with none, one that draws and plays nothing
Host &host();

/// Pack 8-bit channels into RGB565, as VIPER_RGB565() does
inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

} // namespace gbc_emu
