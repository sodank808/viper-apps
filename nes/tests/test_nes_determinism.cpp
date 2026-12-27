// NES core determinism: emulated state is a pure function of the ROM, the
// power-on seed and the pads given to each frame (../README.md, "Determinism";
// the firmware's docs/design/multiplayer.md, "Emulator netplay"). Lockstep
// netplay depends on it.
//
// nofrendo keeps the machine in globals, so two cores can't run side by side
// in one process. Each test runs the core several times in a row and compares
// the hash recorded after every frame. The ROMs (make_test_roms.py) are built
// to be sensitive: they time sprite 0 hit by counting loop iterations, read
// the sprite overflow flag, both pads, APU length counters, a frame IRQ, a
// scanline IRQ (mapper 4) or the MMC2 latch (mapper 9), and keep it all in RAM.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "emu_test_util.hpp"
#include "nes.hpp"
#include "nes_test_host.hpp"

using HeadlessEmuHost = nes_test::TestHost;

namespace {

constexpr uint8_t kPadA = 0x01, kPadB = 0x02, kPadSelect = 0x04, kPadStart = 0x08;
constexpr uint8_t kPadUp = 0x10, kPadDown = 0x20, kPadLeft = 0x40, kPadRight = 0x80;

// Values the netplay ROMs write (make_test_roms.py).
constexpr uint8_t kBgColor = 0x21, kP1Color = 0x2A, kP2Color = 0x27;
constexpr uint16_t kHitLoopsLo = 0x20, kHitLoopsHi = 0x21, kNoHitFrames = 0x22;
constexpr uint16_t kIrqCount = 0x14, kOverflowSum = 0x1D, kChrSignature = 0x17;

struct Pads {
    uint8_t p1 = 0;
    uint8_t p2 = 0;
};

// A deterministic input script: both players hold buttons for a few frames at
// a time, like someone playing. Different seeds give different scripts.
class Script {
  public:
    explicit Script(uint32_t seed)
        : state_(seed ? seed : 1) {}
    Pads at(int frame) {
        while (static_cast<int>(pads_.size()) <= frame) {
            if (hold_ == 0) {
                current_ = {next_pad(), next_pad()};
                hold_ = 1 + static_cast<int>(next() % 12);
            }
            hold_--;
            pads_.push_back(current_);
        }
        return pads_[frame];
    }

  private:
    uint32_t next() {
        state_ ^= state_ << 13;
        state_ ^= state_ >> 17;
        state_ ^= state_ << 5;
        return state_;
    }
    uint8_t next_pad() {
        // Mostly directions, A and B; Start and Select rarely.
        uint8_t pad = static_cast<uint8_t>(
            next() & (kPadA | kPadB | kPadUp | kPadDown | kPadLeft | kPadRight));
        if (next() % 50 == 0)
            pad |= kPadStart;
        if (next() % 80 == 0)
            pad |= kPadSelect;
        return pad;
    }
    uint32_t state_;
    int hold_ = 0;
    Pads current_;
    std::vector<Pads> pads_;
};

enum class Draw { Always, Never, SkipPattern, Alternate };

struct RunOptions {
    std::string rom = "netplay_mmc3.nes";
    int frames = 3000;
    uint32_t seed = 0;
    Draw draw = Draw::Always;
    // Step frames in bursts of 1 to 3 per "host frame" (catch-up), drawing
    // only the last of each burst.
    bool bursts = false;
    // Change: frame -> pads, applied on top of the script.
    std::function<Pads(int, Pads)> tweak;
};

struct RunResult {
    uint32_t power_on_hash = 0;
    std::vector<uint32_t> hashes; // after every frame
    size_t frames_presented = 0;
    std::vector<uint8_t> ram; // at the end
};

RunResult run(HeadlessEmuHost &host, const RunOptions &options, uint32_t script_seed = 1) {
    auto rom = read_test_rom(options.rom);
    nes_set_power_on_seed(options.seed);
    REQUIRE(init_nes(options.rom, rom.data(), rom.size()));
    nes_set_power_on_seed(0);
    RunResult result;
    result.power_on_hash = nes_state_hash();
    const size_t presented_before = host.frames_presented();

    Script script(script_seed);
    int burst_left = 0;
    uint32_t burst_rng = 12345;
    for (int frame = 0; frame < options.frames; frame++) {
        Pads pads = script.at(frame);
        if (options.tweak) {
            pads = options.tweak(frame, pads);
        }

        if (options.draw == Draw::SkipPattern) {
            // The single-player path: pads from the host, the core's own
            // frame-skip pattern.
            host.set_pad(0, pads.p1);
            host.set_pad(1, pads.p2);
            run_nes_rom();
        } else {
            bool draw =
                options.draw == Draw::Always || (options.draw == Draw::Alternate && frame % 2 == 0);
            if (options.bursts) {
                if (burst_left == 0) {
                    burst_rng = burst_rng * 1103515245 + 12345;
                    burst_left = 1 + static_cast<int>((burst_rng >> 16) % 3);
                }
                burst_left--;
                draw = burst_left == 0;
            }
            nes_run_frame(pads.p1, pads.p2, draw);
        }
        result.hashes.push_back(nes_state_hash());
    }
    result.frames_presented = host.frames_presented() - presented_before;
    auto ram = nes_ram();
    result.ram.assign(ram.begin(), ram.end());
    host.set_pad(0, 0);
    host.set_pad(1, 0);
    deinit_nes();
    return result;
}

// The first frame where two hash sequences differ, or -1.
int first_difference(const std::vector<uint32_t> &a, const std::vector<uint32_t> &b) {
    REQUIRE(a.size() == b.size());
    for (size_t i = 0; i < a.size(); i++) {
        if (a[i] != b[i]) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

uint8_t backdrop(const HeadlessEmuHost &host) { return host.index_at(4, 4) & 0x3F; }

} // namespace

TEST_CASE("NES netplay ROMs exercise what the determinism tests rely on",
          "[emu][nes][determinism]") {
    HeadlessEmuHost host;
    host.install();

    SECTION("mapper 4: sprite 0 hit, overflow, scanline and frame IRQs") {
        auto r = run(host, {.rom = "netplay_mmc3.nes", .frames = 600});
        const int hit_loops = r.ram[kHitLoopsLo] | (r.ram[kHitLoopsHi] << 8);
        CHECK(hit_loops > 0);
        CHECK(r.ram[kNoHitFrames] < 200); // most of 600 frames see a hit (counter is a byte)
        CHECK(r.ram[kIrqCount] > 0);
        CHECK(r.ram[kOverflowSum] != 0); // the overflow flag was seen set
    }
    SECTION("mapper 9: the latch switches the CHR bank the ROM reads back") {
        auto r = run(host, {.rom = "netplay_mmc2.nes", .frames = 600});
        CHECK(r.ram[kChrSignature] != 0);
        CHECK(r.ram[kIrqCount] > 0);
    }
}

// Two runs of a ROM on the same inputs, frame by frame. One test per ROM so
// they run in parallel: each is tens of seconds under ASan.
void check_runs_agree(const std::string &rom) {
    HeadlessEmuHost host;
    host.install();
    auto a = run(host, {.rom = rom, .frames = 5000});
    auto b = run(host, {.rom = rom, .frames = 5000});
    CHECK(a.power_on_hash == b.power_on_hash);
    CHECK(first_difference(a.hashes, b.hashes) == -1);
    CHECK(a.ram == b.ram);
}

TEST_CASE("NES runs given the same inputs agree on every frame (MMC3)",
          "[emu][nes][determinism][long]") {
    check_runs_agree("netplay_mmc3.nes");
}

TEST_CASE("NES runs given the same inputs agree on every frame (MMC2)",
          "[emu][nes][determinism][long]") {
    check_runs_agree("netplay_mmc2.nes");
}

TEST_CASE("NES runs given the same inputs agree on every frame (smoke.nes)",
          "[emu][nes][determinism][long]") {
    check_runs_agree("smoke.nes");
}

TEST_CASE("NES state doesn't depend on drawing or frame skip", "[emu][nes][determinism][long]") {
    HeadlessEmuHost host;
    host.install();
    const std::string rom = GENERATE("netplay_mmc3.nes", "netplay_mmc2.nes");
    CAPTURE(rom);

    auto always = run(host, {.rom = rom, .draw = Draw::Always});
    auto never = run(host, {.rom = rom, .draw = Draw::Never});
    auto alternate = run(host, {.rom = rom, .draw = Draw::Alternate});
    auto skip_pattern = run(host, {.rom = rom, .draw = Draw::SkipPattern});

    // What's drawn differs...
    CHECK(always.frames_presented == 3000);
    CHECK(never.frames_presented == 0);
    CHECK(skip_pattern.frames_presented < 3000);
    CHECK(skip_pattern.frames_presented > 0);
    // ...the machine doesn't.
    CHECK(first_difference(always.hashes, never.hashes) == -1);
    CHECK(first_difference(always.hashes, alternate.hashes) == -1);
    CHECK(first_difference(always.hashes, skip_pattern.hashes) == -1);
}

TEST_CASE("NES state doesn't depend on how frames are bunched", "[emu][nes][determinism][long]") {
    HeadlessEmuHost host;
    host.install();
    const std::string rom = GENERATE("netplay_mmc3.nes", "netplay_mmc2.nes");
    CAPTURE(rom);

    auto steady = run(host, {.rom = rom});
    auto bursts = run(host, {.rom = rom, .bursts = true});
    CHECK(bursts.frames_presented < steady.frames_presented);
    CHECK(first_difference(steady.hashes, bursts.hashes) == -1);
}

TEST_CASE("NES state hash notices a different input", "[emu][nes][determinism][long]") {
    HeadlessEmuHost host;
    host.install();
    const std::string rom = GENERATE("netplay_mmc3.nes", "netplay_mmc2.nes");
    CAPTURE(rom);
    constexpr int kChangedFrame = 1000;

    auto base = run(host, {.rom = rom, .frames = 1100});

    SECTION("one button on player 1 for one frame") {
        auto changed = run(host, {.rom = rom, .frames = 1100, .tweak = [](int frame, Pads p) {
                                      if (frame == kChangedFrame)
                                          p.p1 ^= kPadB;
                                      return p;
                                  }});
        CHECK(first_difference(base.hashes, changed.hashes) == kChangedFrame);
    }
    SECTION("one button on player 2 for one frame") {
        auto changed = run(host, {.rom = rom, .frames = 1100, .tweak = [](int frame, Pads p) {
                                      if (frame == kChangedFrame)
                                          p.p2 ^= kPadDown;
                                      return p;
                                  }});
        CHECK(first_difference(base.hashes, changed.hashes) == kChangedFrame);
    }
    SECTION("a different script") {
        RunOptions options{.rom = rom, .frames = 1100};
        auto other = run(host, options, /*script_seed=*/2);
        CHECK(first_difference(base.hashes, other.hashes) != -1);
        CHECK(base.hashes.back() != other.hashes.back());
    }
}

TEST_CASE("NES power-on state is the same every launch", "[emu][nes][determinism][long]") {
    HeadlessEmuHost host;
    host.install();

    auto first = run(host, {.rom = "netplay_mmc2.nes", .frames = 1000});
    // Other carts in between leave statics behind (mapper registers, input
    // state, the noise table, ...); none of it may reach the next launch.
    run(host, {.rom = "netplay_mmc3.nes", .frames = 300});
    run(host, {.rom = "smoke.nes", .frames = 300});
    auto again = run(host, {.rom = "netplay_mmc2.nes", .frames = 1000});
    CHECK(first.power_on_hash == again.power_on_hash);
    CHECK(first_difference(first.hashes, again.hashes) == -1);

    SECTION("the power-on seed decides CHR RAM and OAM contents") {
        auto seed7 = run(host, {.rom = "netplay_mmc3.nes", .frames = 300, .seed = 7});
        auto seed7_again = run(host, {.rom = "netplay_mmc3.nes", .frames = 300, .seed = 7});
        auto seed8 = run(host, {.rom = "netplay_mmc3.nes", .frames = 300, .seed = 8});
        CHECK(seed7.power_on_hash == seed7_again.power_on_hash);
        CHECK(first_difference(seed7.hashes, seed7_again.hashes) == -1);
        CHECK(seed7.power_on_hash != seed8.power_on_hash);
    }
}

TEST_CASE("NES controller 2 reaches the game", "[emu][nes][determinism]") {
    HeadlessEmuHost host;
    host.install();
    auto rom = read_test_rom("netplay_mmc3.nes");
    REQUIRE(init_nes("netplay_mmc3.nes", rom.data(), rom.size()));
    for (int i = 0; i < 10; i++)
        nes_run_frame(0, 0, true);
    CHECK(backdrop(host) == kBgColor);

    SECTION("through nes_run_frame") {
        // The ROM reads the pads in one frame and shows them the next.
        for (int i = 0; i < 3; i++)
            nes_run_frame(0, kPadA, true);
        CHECK(backdrop(host) == kP2Color);
        for (int i = 0; i < 3; i++)
            nes_run_frame(kPadA, 0, true);
        CHECK(backdrop(host) == kP1Color);
        for (int i = 0; i < 3; i++)
            nes_run_frame(0, 0, true);
        CHECK(backdrop(host) == kBgColor);
    }
    SECTION("through the host's player 1, as on a device with a second pad") {
        host.set_pad(1, kPadA);
        const size_t target = host.frames_presented() + 3;
        for (int i = 0; i < 20 && host.frames_presented() < target; i++)
            run_nes_rom();
        CHECK(backdrop(host) == kP2Color);
        host.set_pad(1, 0);
    }
    SECTION("player 0 is controller 1") {
        host.set_pad(0, kPadA);
        const size_t target = host.frames_presented() + 3;
        for (int i = 0; i < 20 && host.frames_presented() < target; i++)
            run_nes_rom();
        CHECK(backdrop(host) == kP1Color);
        host.set_pad(0, 0);
    }
    deinit_nes();
}

// A local soak against real carts, which must never be committed. Hidden; run
// with NES_SOAK_DIR=<dir with .nes files> [NES_SOAK_FRAMES=N]:
//   ./build-sim/tests/viper_sim_tests "[nes-soak]"
// Prints one line per cart with its mapper number only.
TEST_CASE("NES determinism soak on local carts", "[.][nes-soak]") {
    const char *dir = std::getenv("NES_SOAK_DIR");
    if (!dir) {
        SKIP("NES_SOAK_DIR not set");
    }
    const char *frames_env = std::getenv("NES_SOAK_FRAMES");
    const int frames = frames_env ? std::atoi(frames_env) : 10000;
    HeadlessEmuHost host;
    host.install();

    std::vector<std::filesystem::path> carts;
    for (const auto &entry : std::filesystem::directory_iterator(dir)) {
        auto ext = entry.path().extension().string();
        if (ext == ".nes" || ext == ".NES")
            carts.push_back(entry.path());
    }
    std::sort(carts.begin(), carts.end());

    int index = 0;
    for (const auto &path : carts) {
        std::ifstream in(path, std::ios::binary);
        std::vector<uint8_t> rom{std::istreambuf_iterator<char>(in),
                                 std::istreambuf_iterator<char>()};
        if (rom.size() < 16)
            continue;
        const int mapper = (rom[6] >> 4) | (rom[7] & 0xF0);
        // Each run gets its own copy: the core may write to the cart image.
        auto run_cart = [&](Draw draw, bool bursts) {
            auto copy = rom;
            std::vector<uint32_t> hashes;
            // A name no file has, so nofrendo finds no battery RAM file.
            if (!init_nes("nes-soak-cart.nes", copy.data(), copy.size()))
                return hashes;
            Script script(99);
            for (int f = 0; f < frames; f++) {
                Pads p = script.at(f);
                // Press Start now and then so games leave their title screens.
                if (f % 300 < 5)
                    p.p1 |= kPadStart;
                bool d = draw == Draw::Always || (draw == Draw::Alternate && f % 3 == 0);
                if (bursts)
                    d = f % 2 == 1;
                nes_run_frame(p.p1, p.p2, d);
                if (f % 10 == 9)
                    hashes.push_back(nes_state_hash());
            }
            deinit_nes();
            return hashes;
        };
        auto a = run_cart(Draw::Always, false);
        if (a.empty()) {
            std::printf("cart %d: mapper %d: not loaded\n", index++, mapper);
            continue;
        }
        auto b = run_cart(Draw::Never, false);
        auto c = run_cart(Draw::Alternate, true);
        const int ab = first_difference(a, b), ac = first_difference(a, c);
        auto frame = [](int i) { return i < 0 ? -1 : i * 10 + 9; };
        std::printf("cart %d: mapper %d: %s over %d frames (first difference: never drawn %d, "
                    "bursts %d)\n",
                    index++, mapper, ab == -1 && ac == -1 ? "same" : "DIFFERENT", frames, frame(ab),
                    frame(ac));
        CHECK(ab == -1);
        CHECK(ac == -1);
    }
}
