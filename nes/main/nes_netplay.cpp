#include "nes_netplay.hpp"

#include <utility>

#include "nes.hpp"

NesNetplayCore::NesNetplayCore(std::string name, std::span<uint8_t> rom)
    : name_(std::move(name))
    , rom_(rom)
    , content_id_(nes_emu::crc32(rom)) {}

NesNetplayCore::~NesNetplayCore() { power_off(); }

uint16_t NesNetplayCore::pad_bits(uint32_t buttons) const { return nes_pad_bits(buttons); }

uint32_t NesNetplayCore::frame_us(uint8_t region) const {
    switch (region) {
    case kNtsc:
        return nes_frame_us(false);
    case kPal:
        return nes_frame_us(true);
    default:
        return 0;
    }
}

bool NesNetplayCore::power_on(const nes_emu::NetplayPowerOn &p) {
    if (frame_us(p.region) == 0 || (!p.save_ram.empty() && p.save_ram.size() != kSaveRamSize)) {
        return false;
    }
    power_off();
    nes_set_power_on_seed(p.seed);
    nes_set_power_on_save_ram(p.save_ram);
    powered_ = init_nes_with_region(name_, rom_.data(), rom_.size(),
                                    p.region == kPal ? RegionOverride::PAL : RegionOverride::NTSC);
    // Single player after this powers on as before
    nes_set_power_on_seed(0);
    return powered_;
}

void NesNetplayCore::run_frame(std::span<const uint16_t> pads, bool draw) {
    const uint8_t p1 = pads.size() > 0 ? static_cast<uint8_t>(pads[0]) : 0;
    const uint8_t p2 = pads.size() > 1 ? static_cast<uint8_t>(pads[1]) : 0;
    nes_run_frame(p1, p2, draw);
}

uint32_t NesNetplayCore::state_hash() { return nes_state_hash(); }

void NesNetplayCore::power_off() {
    if (powered_) {
        deinit_nes();
        powered_ = false;
    }
}
