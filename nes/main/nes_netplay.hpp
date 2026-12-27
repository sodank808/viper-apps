#pragma once

// The NES core as an nes_emu::NetplayCore, over the netplay seam in nes.hpp
// (../README.md, "Netplay"). For lockstep link play through
// nes_emu::NetplayDriver; single player doesn't use it.

#include <cstdint>
#include <span>
#include <string>

#include "nes_emu_netplay.hpp"

class NesNetplayCore final : public nes_emu::NetplayCore {
  public:
    /// Regions (NetplayPowerOn::region): the settings carry one, so a unit's
    /// own region preference and the ROM's file name don't matter.
    static constexpr uint8_t kNtsc = 0;
    static constexpr uint8_t kPal = 1;
    /// nofrendo always maps 8 KB of battery RAM at $6000
    static constexpr size_t kSaveRamSize = 8 * 1024;

    /// `rom` is the iNES file, which must outlive this object (the core runs
    /// from it). `name` is passed to the core as the cart's file name.
    NesNetplayCore(std::string name, std::span<uint8_t> rom);
    /// Powers the core off if it's on
    ~NesNetplayCore() override;

    NesNetplayCore(const NesNetplayCore &) = delete;
    NesNetplayCore &operator=(const NesNetplayCore &) = delete;

    uint32_t content_id() const override { return content_id_; }
    int controllers() const override { return 2; }
    uint16_t pad_bits(uint32_t buttons) const override;
    uint32_t frame_us(uint8_t region) const override;
    size_t save_ram_size() const override { return kSaveRamSize; }
    /// init_nes() with the seed, the region and the save RAM, after powering
    /// off whatever ran before (this core's last match)
    bool power_on(const nes_emu::NetplayPowerOn &p) override;
    void run_frame(std::span<const uint16_t> pads, bool draw) override;
    uint32_t state_hash() override;

    /// deinit_nes(), if powered on
    void power_off();
    bool powered() const { return powered_; }

  private:
    std::string name_;
    std::span<uint8_t> rom_;
    uint32_t content_id_ = 0;
    bool powered_ = false;
};
