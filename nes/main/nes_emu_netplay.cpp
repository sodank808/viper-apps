// The NES app's copy of the firmware's emu_netplay.cpp (nes_emu_netplay.hpp)

#include "nes_emu_netplay.hpp"

#include <algorithm>
#include <array>

namespace nes_emu {

namespace {

constexpr std::array<uint32_t, 256> make_crc_table() {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        t[i] = c;
    }
    return t;
}

constexpr std::array<uint32_t, 256> kCrcTable = make_crc_table();

void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        p[i] = static_cast<uint8_t>(v >> (8 * i));
    }
}

uint32_t get32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

} // namespace

uint32_t crc32(std::span<const uint8_t> data, uint32_t crc) {
    crc = ~crc;
    for (uint8_t b : data) {
        crc = kCrcTable[(crc ^ b) & 0xFF] ^ (crc >> 8);
    }
    return ~crc;
}

// --- NetplaySettings -------------------------------------------------------

NetplaySettings NetplaySettings::for_core(const NetplayCore &core, uint8_t region,
                                          std::span<const uint8_t> save_ram) {
    NetplaySettings s;
    s.content_id = core.content_id();
    s.region = region;
    s.save_ram_crc = save_ram.empty() ? 0 : crc32(save_ram);
    return s;
}

size_t NetplaySettings::encode(std::span<uint8_t> out) const {
    if (out.size() < kEncodedSize) {
        return 0;
    }
    out[0] = kVersion;
    put32(&out[1], content_id);
    out[5] = region;
    put32(&out[6], save_ram_crc);
    return kEncodedSize;
}

bool NetplaySettings::decode(std::span<const uint8_t> in, NetplaySettings &out) {
    if (in.size() < kEncodedSize || in[0] != kVersion) {
        return false;
    }
    out.content_id = get32(&in[1]);
    out.region = in[5];
    out.save_ram_crc = get32(&in[6]);
    return true;
}

// --- Names -----------------------------------------------------------------

const char *to_string(NetplayRefusal r) {
    switch (r) {
    case NetplayRefusal::None:
        return "none";
    case NetplayRefusal::BadStart:
        return "bad start parameters";
    case NetplayRefusal::NotAPlayer:
        return "not one of the players";
    case NetplayRefusal::TooManyPlayers:
        return "more players than controllers";
    case NetplayRefusal::InputSize:
        return "wrong input size";
    case NetplayRefusal::BadSettings:
        return "bad settings";
    case NetplayRefusal::ContentMismatch:
        return "a different game";
    case NetplayRefusal::BadRegion:
        return "unknown region";
    case NetplayRefusal::TickMismatch:
        return "frame rate doesn't match";
    case NetplayRefusal::SaveRamMismatch:
        return "save RAM doesn't match";
    case NetplayRefusal::PowerOnFailed:
        return "the game couldn't start";
    }
    return "?";
}

const char *to_string(NetplayStatus s) {
    switch (s) {
    case NetplayStatus::Idle:
        return "idle";
    case NetplayStatus::Starting:
        return "starting";
    case NetplayStatus::Running:
        return "running";
    case NetplayStatus::Waiting:
        return "waiting";
    case NetplayStatus::Lagging:
        return "lagging";
    case NetplayStatus::PeerLeft:
        return "peer left";
    case NetplayStatus::HostLost:
        return "host lost";
    case NetplayStatus::Stopped:
        return "stopped";
    case NetplayStatus::Desynced:
        return "desynced";
    }
    return "?";
}

// --- NetplayDriver ---------------------------------------------------------

NetplayRefusal NetplayDriver::start(game::SyncPort &port, const game::SyncStart &sync,
                                    std::span<const uint8_t> settings,
                                    std::span<const uint8_t> save_ram) {
    if (!sync.valid()) {
        return NetplayRefusal::BadStart;
    }
    const uint8_t local = port.local_slot();
    if (local >= game::kSyncMaxPlayers || !((sync.players >> local) & 1)) {
        return NetplayRefusal::NotAPlayer;
    }
    if (sync.player_count() > core_.controllers()) {
        return NetplayRefusal::TooManyPlayers;
    }
    if (sync.input_size != 2) {
        return NetplayRefusal::InputSize;
    }
    NetplaySettings s;
    if (!NetplaySettings::decode(settings, s)) {
        return NetplayRefusal::BadSettings;
    }
    if (s.content_id != core_.content_id()) {
        return NetplayRefusal::ContentMismatch;
    }
    const uint32_t frame_us = core_.frame_us(s.region);
    if (frame_us == 0) {
        return NetplayRefusal::BadRegion;
    }
    if (sync.tick_us != frame_us) {
        return NetplayRefusal::TickMismatch;
    }
    if (save_ram.empty()
            ? s.save_ram_crc != 0
            : (save_ram.size() != core_.save_ram_size() || crc32(save_ram) != s.save_ram_crc)) {
        return NetplayRefusal::SaveRamMismatch;
    }

    // A rematch: InputSync::start() drops the last match without telling
    // anyone (they're starting the new one too)
    if (!core_.power_on({.seed = sync.seed, .region = s.region, .save_ram = save_ram})) {
        return NetplayRefusal::PowerOnFailed;
    }
    if (!sync_.start(port, sync)) {
        // Checked above; only a port whose slot changed under us gets here
        return NetplayRefusal::NotAPlayer;
    }
    settings_ = s;
    controllers_ = 0;
    local_controller_ = -1;
    for (uint8_t slot = 0; slot < game::kSyncMaxPlayers; ++slot) {
        if ((sync.players >> slot) & 1) {
            if (slot == local) {
                local_controller_ = controllers_;
            }
            slot_of_[controllers_++] = slot;
        }
    }
    since_draw_ = 0;
    frame_ = NetplayFrame{};
    frame_.status = NetplayStatus::Starting;
    return NetplayRefusal::None;
}

int NetplayDriver::controller_of(uint8_t slot) const {
    for (uint8_t i = 0; i < controllers_; ++i) {
        if (slot_of_[i] == slot) {
            return i;
        }
    }
    return -1;
}

const NetplayFrame &NetplayDriver::step(uint16_t local_pad) {
    const game::SyncFrame &f = sync_.advance(static_cast<uint16_t>(local_pad & kNetplayButtonMask));
    frame_.frames = 0;
    frame_.drew = false;
    frame_.first_frame = f.ticks > 0 ? f.tick[0].number : sync_.next_tick();

    // Every controller the core reads; ones nobody plays stay zero
    uint16_t pads[kNetplayMaxControllers] = {};
    const int n = std::min(core_.controllers(), kNetplayMaxControllers);
    for (uint8_t i = 0; i < f.ticks; ++i) {
        const game::SyncTick &t = f.tick[i];
        for (uint8_t c = 0; c < controllers_; ++c) {
            pads[c] = static_cast<uint16_t>(t.pad(slot_of_[c]) & kNetplayButtonMask);
        }
        ++since_draw_;
        const bool last = i + 1 == f.ticks;
        const bool draw = last && since_draw_ >= draw_interval_;
        core_.run_frame(std::span<const uint16_t>(pads, n), draw);
        if (draw) {
            since_draw_ = 0;
            frame_.drew = true;
        }
        if (t.hash_due) {
            sync_.report_hash(t.number, core_.state_hash());
        }
        ++frame_.frames;
    }

    frame_.waiting_for = f.waiting_for;
    frame_.lagging = f.lagging;
    frame_.interval_us = f.interval_us;
    frame_.end = f.end;
    frame_.slot = game::kSyncNoSlot;
    switch (f.status) {
    case game::SyncStatus::Idle:
        frame_.status = NetplayStatus::Idle;
        break;
    case game::SyncStatus::Starting:
        frame_.status = NetplayStatus::Starting;
        break;
    case game::SyncStatus::Running:
        frame_.status = NetplayStatus::Running;
        break;
    case game::SyncStatus::Waiting:
        frame_.status = NetplayStatus::Waiting;
        break;
    case game::SyncStatus::Lagging:
        frame_.status = NetplayStatus::Lagging;
        break;
    case game::SyncStatus::Desynced:
        frame_.status = NetplayStatus::Desynced;
        frame_.desync_frame = f.desync_tick;
        frame_.slot = f.desync_slot;
        break;
    case game::SyncStatus::Ended:
        switch (f.end) {
        case game::SyncEnd::SessionEnded:
            frame_.status = NetplayStatus::HostLost;
            break;
        case game::SyncEnd::Stopped:
            frame_.status = NetplayStatus::Stopped;
            break;
        default: // PeerLeft, PeerQuit
            frame_.status = NetplayStatus::PeerLeft;
            frame_.slot = f.end_slot;
            break;
        }
        break;
    }
    return frame_;
}

void NetplayDriver::stop() {
    if (!sync_.started()) {
        return;
    }
    sync_.stop();
    // Over states keep their reason (Desynced, PeerLeft); a running match is Stopped
    if (!frame_.over()) {
        frame_.status = NetplayStatus::Stopped;
        frame_.end = game::SyncEnd::Stopped;
        frame_.frames = 0;
        frame_.drew = false;
    }
}

} // namespace nes_emu
