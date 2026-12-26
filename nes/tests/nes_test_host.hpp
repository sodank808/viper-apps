#pragma once

// nes_emu::Host on memory, for running the NES core in the firmware repo's
// host simulator tests: keeps each presented frame (palette indexes and RGB565
// through the core's palette), the pads to give it, and the sound it made.

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "nes_emu_host.hpp"

namespace nes_test {

class TestHost : public nes_emu::Host {
  public:
    TestHost() = default;
    ~TestHost() override {
        if (installed_) {
            nes_emu::set_host(nullptr);
        }
    }
    TestHost(const TestHost &) = delete;
    TestHost &operator=(const TestHost &) = delete;

    /// Register as nes_emu::host(); unregistered when destroyed
    void install() {
        nes_emu::set_host(this);
        installed_ = true;
    }

    // nes_emu::Host
    void set_viewport(size_t width, size_t height) override {
        width_ = width;
        height_ = height;
        drawing_.assign(width * height, 0);
    }
    void set_palette(const uint16_t *palette) override {
        has_palette_ = palette != nullptr;
        if (palette) {
            for (size_t i = 0; i < palette_.size(); i++) {
                palette_[i] = palette[i];
            }
        }
    }
    uint8_t *begin_frame() override { return drawing_.empty() ? nullptr : drawing_.data(); }
    void end_frame() override {
        frame_ = drawing_;
        frames_presented_++;
    }
    uint8_t pad(int player) override { return player >= 0 && player < 2 ? pads_[player] : 0; }
    void open_audio(uint32_t rate) override { sample_rate_ = rate; }
    void play_frame_audio(const int16_t *stereo, size_t frames) override {
        if (audio_.size() < kMaxAudioSamples) {
            audio_.insert(audio_.end(), stereo, stereo + frames * 2);
        }
    }
    void close_audio() override { sample_rate_ = 0; }

    // Test controls: a controller's nes_pad_bits()
    void set_pad(int player, uint8_t bits) { pads_.at(player) = bits; }

    // Results
    size_t frames_presented() const { return frames_presented_; }
    size_t viewport_width() const { return width_; }
    size_t viewport_height() const { return height_; }
    bool has_palette() const { return has_palette_; }
    /// The rate the core's sound is open at, 0 when closed
    uint32_t audio_sample_rate() const { return sample_rate_; }
    /// The last presented frame's palette index at (x, y)
    uint8_t index_at(size_t x, size_t y) const { return frame_.at(y * width_ + x); }
    /// ... and its color through the core's palette
    uint16_t pixel(size_t x, size_t y) const { return palette_[index_at(x, y)]; }
    /// Every sample played (stereo), up to kMaxAudioSamples
    const std::vector<int16_t> &audio() const { return audio_; }
    static constexpr size_t kMaxAudioSamples = 48000 * 2 * 10;

  private:
    size_t width_ = 0, height_ = 0;
    std::vector<uint8_t> drawing_, frame_;
    std::array<uint16_t, 256> palette_{};
    bool has_palette_ = false;
    std::array<uint8_t, 2> pads_{};
    uint32_t sample_rate_ = 0;
    size_t frames_presented_ = 0;
    std::vector<int16_t> audio_;
    bool installed_ = false;
};

} // namespace nes_test
