#pragma once

// gbc_emu::Host on memory, for running the Game Boy core in the firmware
// repo's host simulator tests: keeps each presented frame (palette indexes
// and the frame's palette), the pad to give the core, and the sound it made.

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "gameboy.hpp"
#include "gbc_emu_host.hpp"

namespace gbc_test {

class TestHost : public gbc_emu::Host {
  public:
    TestHost() = default;
    ~TestHost() override {
        if (installed_) {
            gbc_emu::set_host(nullptr);
        }
    }
    TestHost(const TestHost &) = delete;
    TestHost &operator=(const TestHost &) = delete;

    /// Register as gbc_emu::host(); unregistered when destroyed
    void install() {
        gbc_emu::set_host(this);
        installed_ = true;
    }

    // gbc_emu::Host
    uint8_t *begin_frame() override {
        // Every draw_every_-th frame, as the app's frame skip does
        return (frames_begun_++ % draw_every_) == 0 ? drawing_.data() : nullptr;
    }
    void end_frame(const uint16_t *palette) override {
        frame_ = drawing_;
        for (size_t i = 0; i < palette_.size(); i++) {
            palette_[i] = palette[i];
        }
        frames_presented_++;
    }
    gbc_emu::Pad pad() override { return pad_; }
    void open_audio(uint32_t rate) override { sample_rate_ = rate; }
    void play_frame_audio(const int16_t *stereo, size_t frames) override {
        if (audio_.size() < kMaxAudioSamples) {
            audio_.insert(audio_.end(), stereo, stereo + frames * 2);
        }
    }
    void close_audio() override { sample_rate_ = 0; }

    // Test controls
    void set_pad(const gbc_emu::Pad &pad) { pad_ = pad; }
    /// Draw every n-th frame (2, the default: every other)
    void set_draw_every(uint32_t n) { draw_every_ = n ? n : 1; }

    // Results
    size_t frames_presented() const { return frames_presented_; }
    /// The rate the core's sound is open at, 0 when closed
    uint32_t audio_sample_rate() const { return sample_rate_; }
    /// The last presented frame's palette index at (x, y)
    uint8_t index_at(size_t x, size_t y) const { return frame_.at(y * kGameboyWidth + x); }
    /// ... and its color through that frame's palette
    uint16_t pixel(size_t x, size_t y) const { return palette_[index_at(x, y)]; }
    /// Every sample played (stereo), up to kMaxAudioSamples
    const std::vector<int16_t> &audio() const { return audio_; }
    static constexpr size_t kMaxAudioSamples = 48000 * 2 * 10;

  private:
    std::vector<uint8_t> drawing_ = std::vector<uint8_t>(kGameboyWidth * kGameboyHeight, 0);
    std::vector<uint8_t> frame_ = std::vector<uint8_t>(kGameboyWidth * kGameboyHeight, 0);
    std::array<uint16_t, 256> palette_{};
    gbc_emu::Pad pad_{};
    uint32_t draw_every_ = 2;
    uint32_t frames_begun_ = 0;
    uint32_t sample_rate_ = 0;
    size_t frames_presented_ = 0;
    std::vector<int16_t> audio_;
    bool installed_ = false;
};

} // namespace gbc_test
