// The NES core under nes_emu::NetplayDriver (NesNetplayCore, nes_netplay.hpp).
//
// nofrendo's machine is global, so two NES cores can't run side by side in
// one process. The lockstep test therefore runs twice, one core at a time:
//
//   1. Record. Driver A runs a real NES core as the host (controller 1)
//      against a live peer, a plain InputSync with its own pad script, over
//      FakeMedium, clean or impaired. Every frame's pads and the core's state
//      hash after it are logged.
//   2. Replay. A fresh core under driver B joins as the guest (controller 2),
//      with B's own pads the peer's from run 1. Its peer replays A's side of
//      the traffic: InputSync packets carrying A's pads for each frame and
//      A's state hashes, crafted from the log. B must run every frame with
//      the same pads and reach the same state hash after every frame, and
//      InputSync's own hash check must agree.
//
// That covers both roles (host and guest), the slot to controller mapping,
// the power-on from the Start (seed, region, zeroed save RAM), and packets
// lost, late, duplicated and reordered on the way. It doesn't cover two
// cores running at once (the second process the end-to-end test will add),
// or anything about the device: timing, CPU headroom, the radio.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cstring>
#include <vector>

#include "emu_test_util.hpp"
#include "nes.hpp"
#include "nes_netplay.hpp"
#include "nes_test_host.hpp"
#include "netplay_test_util.hpp"
#include "viper_app.h"

using nes_emu::NetplayDriver;
using nes_emu::NetplayRefusal;
using nes_emu::NetplaySettings;
using nes_emu::NetplayStatus;
using netplay_test::Rig;
using netplay_test::Unit;
using HeadlessEmuHost = nes_test::TestHost;

namespace {

/// Passes everything to a core and logs every frame's pads and the state hash
/// after it.
struct Recorder final : nes_emu::NetplayCore {
    nes_emu::NetplayCore &inner;
    std::vector<std::array<uint16_t, 2>> pads;
    std::vector<uint32_t> hashes;
    std::vector<bool> draws;

    explicit Recorder(nes_emu::NetplayCore &c)
        : inner(c) {}
    uint32_t content_id() const override { return inner.content_id(); }
    int controllers() const override { return inner.controllers(); }
    uint16_t pad_bits(uint32_t buttons) const override { return inner.pad_bits(buttons); }
    uint32_t frame_us(uint8_t region) const override { return inner.frame_us(region); }
    size_t save_ram_size() const override { return inner.save_ram_size(); }
    bool power_on(const nes_emu::NetplayPowerOn &p) override {
        pads.clear();
        hashes.clear();
        draws.clear();
        return inner.power_on(p);
    }
    void run_frame(std::span<const uint16_t> p, bool draw) override {
        REQUIRE(p.size() == 2);
        inner.run_frame(p, draw);
        pads.push_back({p[0], p[1]});
        hashes.push_back(inner.state_hash());
        draws.push_back(draw);
    }
    uint32_t state_hash() override { return inner.state_hash(); }
};

/// The settings' bytes, as the lobby carries them (netplay_test::encode() is
/// for the firmware's emu::NetplaySettings)
std::vector<uint8_t> encode(const NetplaySettings &s) {
    std::vector<uint8_t> b(NetplaySettings::kEncodedSize);
    REQUIRE(s.encode(b) == b.size());
    return b;
}

struct Log {
    std::vector<std::array<uint16_t, 2>> pads;
    std::vector<uint32_t> hashes;
};

/// NES controller bytes: mostly directions, A and B, held a few frames
struct NesPads {
    sync_test::PadScript script;
    explicit NesPads(uint32_t seed)
        : script(seed) {}
    uint16_t next() { return script.next() & 0xF3; } // no Start or Select: no pausing
};

void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        p[i] = static_cast<uint8_t>(v >> (8 * i));
    }
}

uint32_t get32(const uint8_t *p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

struct Case {
    const char *name;
    viper::link::Impairment imp;
    uint8_t region;
};

constexpr uint32_t kFrames = 1200;

/// Run 1: NES as the host against a live InputSync peer
Log record(const std::string &rom_name, const Case &c, uint32_t seed) {
    auto rom = read_test_rom(rom_name);
    Rig rig(seed);
    auto units = rig.room(2);
    rig.medium.set_impairment(c.imp);

    NesNetplayCore nes(rom_name, rom);
    Recorder rec(nes);
    NetplayDriver a(rec);
    game::InputSync peer;
    NesPads pads_a(11), pads_p(22);
    int max_frames = 0;

    units[0]->on_packet = [&](uint8_t from, std::span<const uint8_t> p) { a.receive(from, p); };
    units[0]->frame = [&]() -> int64_t {
        if (!a.started()) {
            return 16'000;
        }
        const auto &f = a.step(pads_a.next());
        max_frames = std::max<int>(max_frames, f.frames);
        return f.interval_us;
    };
    units[1]->on_packet = [&](uint8_t from, std::span<const uint8_t> p) { peer.receive(from, p); };
    units[1]->frame = [&]() -> int64_t {
        if (!peer.started()) {
            return 16'000;
        }
        return peer.advance(pads_p.next()).interval_us; // runs nothing, hashes nothing
    };

    const game::SyncStart sync = netplay_test::sync_start(units, nes.frame_us(c.region), 0x5EED);
    const auto settings = encode(NetplaySettings::for_core(nes, c.region));
    REQUIRE(a.start(*units[0]->port, sync, settings) == NetplayRefusal::None);
    REQUIRE(peer.start(*units[1]->port, sync));
    REQUIRE(rig.run_until([&] { return rec.pads.size() >= kFrames; }, 60'000));
    CHECK(a.status() != NetplayStatus::Desynced);
    CHECK(a.local_controller() == 0);
    // Both controllers moved, so the replay checks both
    CHECK(std::count_if(rec.pads.begin(), rec.pads.end(), [](auto &p) { return p[0] != 0; }) > 100);
    CHECK(std::count_if(rec.pads.begin(), rec.pads.end(), [](auto &p) { return p[1] != 0; }) > 100);
    if (c.imp.loss_pct > 0) {
        CHECK(max_frames == 2); // it stalled and caught up
    }
    return {rec.pads, rec.hashes};
}

/// Run 2: a fresh NES as the guest against a peer replaying the host's side
void replay(const std::string &rom_name, const Case &c, uint32_t seed, const Log &log) {
    auto rom = read_test_rom(rom_name);
    Rig rig(seed + 1000);
    auto units = rig.room(2);
    rig.medium.set_impairment(c.imp);

    NesNetplayCore nes(rom_name, rom);
    Recorder rec(nes);
    NetplayDriver b(rec);
    const game::SyncStart sync = netplay_test::sync_start(units, nes.frame_us(c.region), 0x5EED);
    const uint8_t delay = sync.input_delay;
    const uint32_t n = static_cast<uint32_t>(log.pads.size());
    int max_frames = 0;

    // B's own pads are the peer's from run 1. Frames run one at a time here
    // (checked below), so the pad given to step() is the one for frame
    // next_frame() + D.
    units[1]->on_packet = [&](uint8_t from, std::span<const uint8_t> p) { b.receive(from, p); };
    units[1]->frame = [&]() -> int64_t {
        if (!b.started()) {
            return 16'000;
        }
        const uint32_t target = b.next_frame() + delay;
        const auto &f = b.step(target < n ? log.pads[target][1] : 0);
        max_frames = std::max<int>(max_frames, f.frames);
        return f.interval_us;
    };

    // The replaying host: each frame, A's pads from a little before the due
    // frame to 13 past it (so no frame waits on them, however the link
    // treats a packet), and A's latest hash for a frame B has run.
    uint32_t b_next = 0;
    units[0]->on_packet = [&](uint8_t, std::span<const uint8_t> p) {
        if (p.size() >= game::InputSync::kHeaderSize) {
            b_next = std::max(b_next, get32(&p[6]));
        }
    };
    units[0]->frame = [&]() -> int64_t {
        const int64_t now = units[0]->s().now_us();
        if (now < sync.start_us) {
            return 4'000;
        }
        const uint32_t due = static_cast<uint32_t>((now - sync.start_us) / sync.tick_us);
        const uint32_t first = due > 2 ? due - 2 : 0;
        const uint32_t last = std::min(due + 13, n - 1);
        if (first > last) {
            return sync.tick_us;
        }
        std::array<uint8_t, game::InputSync::kMaxPacket> pk{};
        pk[0] = game::InputSync::kPacketVersion;
        put32(&pk[2], sync.match_id());
        put32(&pk[6], due + 1);
        put32(&pk[10], 0xFFFFFFFFu); // acks everything: B needn't resend
        // shift (8 bytes) stays 0
        put32(&pk[22], first);
        const uint8_t count = static_cast<uint8_t>(last - first + 1);
        pk[26] = count;
        size_t at = game::InputSync::kHeaderSize;
        for (uint32_t t = first; t <= last; ++t) {
            pk[at++] = static_cast<uint8_t>(log.pads[t][0]);
            pk[at++] = static_cast<uint8_t>(log.pads[t][0] >> 8);
        }
        const uint32_t k = game::InputSync::kHashInterval;
        if (b_next >= k) {
            const uint32_t h = (b_next / k) * k - 1; // the latest hash tick B has run
            if (h < log.hashes.size()) {
                pk[1] = game::InputSync::kFlagHash;
                put32(&pk[at], h);
                put32(&pk[at + 4], log.hashes[h]);
                at += 8;
            }
        }
        units[0]->messenger->send(units[1]->slot(), viper::link::Channel::Unreliable,
                                  game::InputSync::kMessageType, std::span(pk.data(), at));
        return sync.tick_us;
    };

    const auto settings = encode(NetplaySettings::for_core(nes, c.region));
    REQUIRE(b.start(*units[1]->port, sync, settings) == NetplayRefusal::None);
    CHECK(b.local_controller() == 1);
    const size_t want = n - delay - 16;
    REQUIRE(rig.run_until([&] { return rec.pads.size() >= want; }, 60'000));
    REQUIRE(max_frames == 1); // so B's pads went to the frames meant
    CHECK(b.status() == NetplayStatus::Running);
    CHECK(b.sync().stats().hashes_compared >= want / game::InputSync::kHashInterval - 1);

    size_t first_diff = SIZE_MAX;
    for (size_t t = 0; t < rec.pads.size() && t < n; ++t) {
        if (rec.pads[t] != log.pads[t] || rec.hashes[t] != log.hashes[t]) {
            first_diff = t;
            break;
        }
    }
    CAPTURE(first_diff);
    CHECK(first_diff == SIZE_MAX);
    // Drawn: every frame here (one per step), as on the host
    CHECK(std::all_of(rec.draws.begin(), rec.draws.end(), [](bool d) { return d; }));
}

} // namespace

TEST_CASE("NES netplay: a core's basics", "[emu][nes][netplay]") {
    HeadlessEmuHost host;
    host.install();
    auto rom = read_test_rom("netplay_mmc3.nes");
    NesNetplayCore nes("netplay_mmc3.nes", rom);
    CHECK(nes.content_id() == nes_emu::crc32(rom));
    CHECK(nes.controllers() == 2);
    CHECK(nes.frame_us(NesNetplayCore::kNtsc) == 16'663); // 546 samples at 32768 Hz
    CHECK(nes.frame_us(NesNetplayCore::kPal) == 19'989);  // 655
    CHECK(nes.frame_us(2) == 0);
    CHECK(nes.pad_bits(VIPER_BUTTON_A | VIPER_BUTTON_RIGHT) == 0x81);

    auto hash_after = [&](const nes_emu::NetplayPowerOn &p, int frames) {
        REQUIRE(nes.power_on(p));
        const std::array<uint16_t, 2> pads{0x01, 0x80};
        for (int i = 0; i < frames; ++i) {
            nes.run_frame(pads, i % 2 == 0);
        }
        return nes.state_hash();
    };
    const uint32_t base = hash_after({.seed = 1}, 120);
    CHECK(nes.powered());
    // A rematch powers on the same machine again
    CHECK(hash_after({.seed = 1}, 120) == base);
    CHECK(hash_after({.seed = 2}, 120) != base);
    CHECK(hash_after({.seed = 1, .region = NesNetplayCore::kPal}, 120) != base);

    SECTION("save RAM is the given bytes, from before the first frame") {
        std::vector<uint8_t> save(NesNetplayCore::kSaveRamSize);
        for (size_t i = 0; i < save.size(); ++i) {
            save[i] = static_cast<uint8_t>(i * 13 + 5);
        }
        REQUIRE(nes.power_on({.seed = 1, .save_ram = save}));
        // The ROM writes only the first 256 bytes
        auto sram = nes_save_ram();
        REQUIRE(sram.size() == save.size());
        CHECK(std::equal(sram.begin() + 0x100, sram.end(), save.begin() + 0x100));
        CHECK(hash_after({.seed = 1, .save_ram = save}, 120) != base);
        // Zeroed again
        REQUIRE(nes.power_on({.seed = 1}));
        sram = nes_save_ram();
        CHECK(std::all_of(sram.begin() + 0x100, sram.end(), [](uint8_t b) { return b == 0; }));
        CHECK_FALSE(nes.power_on({.seed = 1, .save_ram = std::span(save).first(100)}));
        CHECK_FALSE(nes.power_on({.seed = 1, .region = 7}));
    }
    nes.power_off();
    CHECK_FALSE(nes.powered());
}

TEST_CASE("NES netplay: a guest replaying the host's side matches it frame for frame",
          "[emu][nes][netplay][long]") {
    HeadlessEmuHost host;
    host.install();
    using netplay_test::impairment;
    const std::string rom = GENERATE(as<std::string>{}, "netplay_mmc3.nes", "netplay_mmc2.nes");
    const Case c = GENERATE_COPY(
        Case{"clean", {}, NesNetplayCore::kNtsc},
        Case{"impaired", impairment(10, 5'000, 15'000, 5, 10), NesNetplayCore::kNtsc},
        Case{"impaired-pal", impairment(10, 5'000, 15'000, 5, 10), NesNetplayCore::kPal});
    CAPTURE(rom, c.name);
    const Log log = record(rom, c, 31);
    replay(rom, c, 31, log);
}

TEST_CASE("NES netplay: a different ROM is refused", "[emu][nes][netplay]") {
    HeadlessEmuHost host;
    host.install();
    auto mmc3 = read_test_rom("netplay_mmc3.nes");
    auto mmc2 = read_test_rom("netplay_mmc2.nes");
    NesNetplayCore host_core("netplay_mmc3.nes", mmc3);
    NesNetplayCore guest_core("netplay_mmc2.nes", mmc2);
    Rig rig;
    auto units = rig.room(2);
    NetplayDriver guest(guest_core);
    const auto sync = netplay_test::sync_start(units, host_core.frame_us(0));
    const auto settings = encode(NetplaySettings::for_core(host_core, 0));
    CHECK(guest.start(*units[1]->port, sync, settings) == NetplayRefusal::ContentMismatch);
    CHECK_FALSE(guest_core.powered());
}

TEST_CASE("NES netplay: the battery ROM plays differently from another save",
          "[emu][nes][netplay]") {
    // netplay_battery.nes seeds its LFSR ($12-$13) and scroll ($19) from
    // battery RAM at reset, so the two-process test can tell whether both
    // units powered on with the host's save: with any other, the game itself
    // (not only the hashed battery RAM) goes another way
    HeadlessEmuHost host;
    host.install();
    auto rom = read_test_rom("netplay_battery.nes");
    REQUIRE((rom[6] & 0x02) != 0); // the battery flag
    NesNetplayCore nes("netplay_battery.nes", rom);
    auto save_with = [](uint8_t a, uint8_t b, uint8_t c) {
        std::vector<uint8_t> s(NesNetplayCore::kSaveRamSize);
        s[0x1FF0] = a;
        s[0x1FF1] = b;
        s[0x1FF2] = c;
        return s;
    };
    auto ram_after = [&](const std::vector<uint8_t> &save) {
        REQUIRE(nes.power_on({.seed = 1, .save_ram = save}));
        const std::array<uint16_t, 2> pads{0, 0};
        for (int i = 0; i < 60; ++i) {
            nes.run_frame(pads, false);
        }
        const auto ram = nes_ram();
        return std::vector<uint8_t>(ram.begin(), ram.begin() + 0x30); // zero page state
    };
    const auto a = ram_after(save_with(0x5A, 0xC3, 0x40));
    const auto a2 = ram_after(save_with(0x5A, 0xC3, 0x40));
    const auto b = ram_after(save_with(0x11, 0x22, 0x33));
    CHECK(a == a2);
    CHECK(a[0x12] != b[0x12]); // the LFSR
    CHECK(a[0x19] != b[0x19]); // the scroll
    nes.power_off();
}
