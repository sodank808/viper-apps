#include <catch2/catch_test_macros.hpp>

// The Game Boy core (gnuboy and gameboy.cpp) on a test host, in the firmware
// repo's host simulator (apps_public/tests.cmake lists it).

#include "emu_test_util.hpp"
#include "gameboy.hpp"
#include "gb_link_cable.hpp"
#include "gbc_test_host.hpp"

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

using HeadlessEmuHost = gbc_test::TestHost;

namespace {

// smoke.gb (make_test_roms.py) draws a bar of color-3 tiles on tile row 8
// (y 64-71), columns 2-17 (x 16-143), over color 0. Holding A inverts BGP, so
// color 0 takes the shade color 3 had.
constexpr size_t kBarX = 50, kBarY = 66;
constexpr size_t kBgX = 5, kBgY = 5;

void run_frames(int n) {
    for (int i = 0; i < n; i++) {
        run_gameboy_rom();
    }
}

} // namespace

TEST_CASE("Game Boy core runs the smoke ROM headless", "[emu][gbc]") {
    HeadlessEmuHost host;
    host.install();
    auto rom = read_test_rom("smoke.gb");

    REQUIRE(init_gameboy(rom.data(), rom.size()));
    CHECK(host.audio_sample_rate() == kGameboyAudioRate);

    run_frames(12);
    REQUIRE(host.frames_presented() >= 5); // the host draws every other frame

    const uint16_t bg = host.pixel(kBgX, kBgY);
    const uint16_t bar = host.pixel(kBarX, kBarY);

    SECTION("renders the background and the tile bar") {
        CHECK(bg != bar);
        CHECK(host.pixel(kBarX, 72) == bg); // below the bar
        CHECK(host.pixel(15, kBarY) == bg); // left of the bar
        CHECK(host.pixel(16, kBarY) == bar);
        CHECK(host.pixel(143, kBarY) == bar);
        CHECK(host.pixel(144, kBarY) == bg);
    }

    SECTION("background palette follows the A button") {
        gbc_emu::Pad pressed;
        pressed.a = true;
        host.set_pad(pressed);
        run_frames(6);
        CHECK(host.pixel(kBgX, kBgY) == bar);
        CHECK(host.pixel(kBarX, kBarY) == bg);

        host.set_pad({});
        run_frames(6);
        CHECK(host.pixel(kBgX, kBgY) == bg);
    }

    SECTION("produces a tone") {
        CHECK(host.audio().size() > 1000);
        CHECK(has_varying_signal(host.audio()));
    }

    deinit_gameboy();
    CHECK(host.audio_sample_rate() == 0); // the sound is closed
    CHECK(get_gameboy_wram().empty());    // and the memory gone
}

TEST_CASE("Game Boy core survives repeated init and deinit", "[emu][gbc]") {
    HeadlessEmuHost host;
    host.install();
    auto rom = read_test_rom("smoke.gb");
    for (int session = 0; session < 3; session++) {
        CAPTURE(session);
        REQUIRE(init_gameboy(rom.data(), rom.size()));
        run_frames(12);
        CHECK(host.pixel(kBgX, kBgY) != host.pixel(kBarX, kBarY));
        deinit_gameboy();
    }
}

TEST_CASE("Game Boy core exposes battery RAM for saves", "[emu][gbc][save]") {
    HeadlessEmuHost host;
    host.install();

    SECTION("a cartridge without a battery has none") {
        auto rom = read_test_rom("smoke.gb");
        REQUIRE(init_gameboy(rom.data(), rom.size()));
        run_frames(4);
        CHECK(get_gameboy_battery_ram().empty());
        CHECK_FALSE(take_gameboy_battery_ram_dirty());
        CHECK_FALSE(load_gameboy_battery_ram(std::vector<uint8_t>(8192, 1)));
        deinit_gameboy();
    }

    SECTION("the boot counter carries over through a save") {
        // smoke_battery.gb adds one to $A000 at power-on and writes $A5 to $BFFF
        auto rom = read_test_rom("smoke_battery.gb");
        REQUIRE(init_gameboy(rom.data(), rom.size()));
        REQUIRE(get_gameboy_battery_ram().size() == 8192);
        CHECK_FALSE(take_gameboy_battery_ram_dirty()); // nothing written yet
        run_frames(4);
        CHECK(take_gameboy_battery_ram_dirty());
        CHECK_FALSE(take_gameboy_battery_ram_dirty()); // taking it clears it
        auto ram = get_gameboy_battery_ram();
        CHECK(ram[0] == 1);
        CHECK(ram[0x1FFF] == 0xA5);
        std::vector<uint8_t> save(ram.begin(), ram.end());
        deinit_gameboy();

        REQUIRE(init_gameboy(rom.data(), rom.size()));
        REQUIRE(load_gameboy_battery_ram(save));
        CHECK_FALSE(take_gameboy_battery_ram_dirty()); // loading isn't a change
        run_frames(4);
        CHECK(get_gameboy_battery_ram()[0] == 2);

        // A save with extra bytes on the end (clock data) still loads
        save.resize(save.size() + 48, 0xEE);
        save[0] = 7;
        deinit_gameboy();
        REQUIRE(init_gameboy(rom.data(), rom.size()));
        REQUIRE(load_gameboy_battery_ram(save));
        run_frames(4);
        CHECK(get_gameboy_battery_ram()[0] == 8);
        deinit_gameboy();
    }
}

// gnuboy allocated the SRAM buffer once, sized for the first cartridge, and
// reused it: a later cartridge with more SRAM (8 KiB -> 32 KiB here) wrote past
// its end. ASan reports the overflow if the buffer is reused again.
TEST_CASE("Game Boy core sizes SRAM for each cartridge", "[emu][gbc][heap]") {
    HeadlessEmuHost host;
    host.install();
    auto small = read_test_rom("smoke.gb");
    auto large = read_test_rom("smoke_sram32k.gb");

    REQUIRE(init_gameboy(small.data(), small.size()));
    run_frames(4);
    deinit_gameboy();

    REQUIRE(init_gameboy(large.data(), large.size()));
    run_frames(12);
    CHECK(host.pixel(kBgX, kBgY) != host.pixel(kBarX, kBarY));
    deinit_gameboy();
}

// The link cable with the real core on one end: link_cable.gb
// (make_test_roms.py) clocks its counter out while A is held and otherwise
// waits on the other side's clock. The other end is gb_link_cable's fake
// serial port model, armed again after every byte, joined to the core's
// cable directly (no delay: messages are handed over as they're sent).
namespace {

int64_t g_link_now = 0;
int64_t link_now() { return g_link_now; }

struct FarEnd final : gbc::SerialPort {
    uint8_t sb_ = 0, sc_ = 0;
    std::vector<uint8_t> received;
    uint8_t sb() const override { return sb_; }
    uint8_t sc() const override { return sc_; }
    bool clock_waiting() const override { return false; } // only ever the slave here
    void complete(uint8_t b) override {
        sb_ = b;
        sc_ &= 0x7F;
        received.push_back(b);
    }
};

} // namespace

TEST_CASE("Game Boy link cable: the core clocks bytes out and in", "[emu][gbc][link-cable]") {
    HeadlessEmuHost host;
    host.install();
    auto rom = read_test_rom("link_cable.gb");
    REQUIRE(init_gameboy(rom.data(), rom.size()));
    g_link_now = 1'000'000;

    FarEnd far;
    gbc::LinkCable *near_cable = nullptr;
    gbc::LinkCable far_cable(
        far, [&](std::span<const uint8_t> m) { near_cable->receive(m); }, link_now);
    // The far end's answers: 0x80 on, never 0xFF (which link_cable.gb counts
    // as no answer)
    std::vector<uint8_t> answers;
    auto arm_far = [&] {
        if (!(far.sc_ & 0x80)) {
            far.sb_ = static_cast<uint8_t>(0x80 + answers.size() % 0x7F);
            answers.push_back(far.sb_);
            far.sc_ = 0x80;
            far_cable.on_write(far.sc_, far.sb_);
        }
    };
    gbc::LinkCable cable(
        gameboy_serial_port(), [&](std::span<const uint8_t> m) { far_cable.receive(m); }, link_now,
        [&] {
            far_cable.service();
            arm_far();
        });
    near_cable = &cable;
    set_gameboy_link_cable(&cable);
    arm_far();

    auto frames = [&](int n) {
        for (int i = 0; i < n; ++i) {
            g_link_now += 16'743;
            cable.begin_frame();
            far_cable.service();
            arm_far();
            run_gameboy_rom();
        }
    };
    auto wram = get_gameboy_wram();
    REQUIRE(wram.size() == 32 * 1024);

    SECTION("as the master: each byte it clocks gets the far end's") {
        gbc_emu::Pad pressed;
        pressed.a = true;
        host.set_pad(pressed);
        frames(60);
        const size_t n = far.received.size();
        CAPTURE(n, cable.stats().clocked, cable.stats().unanswered);
        // Many a frame: the core hears each answer by pumping the link (before
        // taking a byte, or held) instead of waiting for the next frame's poll
        CHECK(n > 600);
        CHECK(cable.stats().hold_misses == 0);
        CHECK(cable.stats().clocked >= n);
        CHECK(cable.stats().unanswered == 0);
        // The far end got the counter in order
        for (size_t i = 0; i < n; ++i) {
            CHECK(far.received[i] == static_cast<uint8_t>(i));
        }
        const uint32_t clocked = cable.stats().clocked;
        CHECK(wram[0] == static_cast<uint8_t>(clocked)); // the counter
        CHECK(wram[1] == 0);                             // no 0xFF
        REQUIRE(answers.size() >= clocked);
        CHECK(wram[2] == answers[clocked - 1]); // the far end's last
    }

    SECTION("as the slave: it waits and takes the far end's clocks") {
        host.set_pad({});
        frames(5);
        REQUIRE(far_cable.peer_ready()); // the core armed
        // Waiting, with the bar drawn in the starting shades
        CHECK(host.pixel(kBarX, kBarY) != host.pixel(kBgX, kBgY));
        // The far end clocks three bytes, one a frame
        for (uint8_t b : {0x11, 0x22, 0x33}) {
            far.sb_ = b;
            far.sc_ = 0x81;
            far_cable.on_write(far.sc_, far.sb_);
            // FarEnd never reports clock_waiting, so hand the exchange over as
            // LinkCable would: it clocks the core's ready byte
            REQUIRE(far_cable.peer_ready());
            const uint8_t msg[3] = {gbc::LinkCable::kClock, b, far_cable.peer_arm()};
            cable.receive(msg);
            far.sc_ = 0;
            frames(2);
        }
        CHECK(cable.stats().clocked_in == 3);
        CHECK(wram[2] == 0x33);
        CHECK(wram[0] == 3);
    }

    SECTION("unplugged, SC is the old stub again") {
        set_gameboy_link_cable(nullptr);
        gbc_emu::Pad pressed;
        pressed.a = true;
        host.set_pad(pressed);
        frames(5);
        CHECK(wram[1] > 10); // every transfer read 0xFF at once
    }

    set_gameboy_link_cable(nullptr);
    deinit_gameboy();
}

namespace {

int palette_named(std::string_view name) {
    const auto palettes = gameboy_palettes();
    for (size_t i = 0; i < palettes.size(); i++) {
        if (name == palettes[i].name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

uint16_t shade(int palette, int color) {
    // gnuboy keeps 5 bits a channel (as the Game Boy Color does)
    const uint32_t c = gameboy_palettes()[palette].bg[color];
    return gbc_emu::rgb565((c >> 16) & 0xF8, (c >> 8) & 0xF8, c & 0xF8);
}

enum class B { UP, DOWN, LEFT, RIGHT, A, B };

gbc_emu::Pad buttons(std::initializer_list<B> held) {
    gbc_emu::Pad p;
    for (auto b : held) {
        switch (b) {
        case B::UP:
            p.up = true;
            break;
        case B::DOWN:
            p.down = true;
            break;
        case B::LEFT:
            p.left = true;
            break;
        case B::RIGHT:
            p.right = true;
            break;
        case B::A:
            p.a = true;
            break;
        case B::B:
            p.b = true;
            break;
        }
    }
    return p;
}

} // namespace

TEST_CASE("Game Boy palettes color an original Game Boy game", "[emu][gbc][palette]") {
    HeadlessEmuHost host;
    host.install();
    auto rom = read_test_rom("smoke.gb");
    const int bw = palette_named("Black & white");
    const int dark = palette_named("Black & white dark");
    REQUIRE(bw > 0);
    REQUIRE(dark > 0);

    SECTION("the default is the original green") {
        set_gameboy_palette(0);
        REQUIRE(init_gameboy(rom.data(), rom.size()));
        run_frames(12);
        CHECK(host.pixel(kBgX, kBgY) == shade(0, 0));
        CHECK(host.pixel(kBarX, kBarY) == shade(0, 3));
    }

    SECTION("a palette chosen before the game starts") {
        set_gameboy_palette(bw);
        REQUIRE(init_gameboy(rom.data(), rom.size()));
        run_frames(12);
        CHECK(host.pixel(kBgX, kBgY) == shade(bw, 0));
        CHECK(host.pixel(kBarX, kBarY) == shade(bw, 3));
        CHECK(shade(bw, 3) == 0x0000);
    }

    SECTION("changing the palette recolors the running game") {
        set_gameboy_palette(0);
        REQUIRE(init_gameboy(rom.data(), rom.size()));
        run_frames(12);
        set_gameboy_palette(dark);
        run_frames(2);
        CHECK(host.pixel(kBgX, kBgY) == 0x0000);
        CHECK(host.pixel(kBarX, kBarY) == shade(bw, 0));
        CHECK_FALSE(gameboy_is_color_game());
    }

    deinit_gameboy();
    set_gameboy_palette(0);
}

TEST_CASE("Game Boy palette index wraps", "[emu][gbc][palette]") {
    const int count = static_cast<int>(gameboy_palettes().size());
    REQUIRE(count == 15);
    set_gameboy_palette(-1);
    CHECK(get_gameboy_palette() == count - 1);
    set_gameboy_palette(count);
    CHECK(get_gameboy_palette() == 0);
}

TEST_CASE("Held buttons pick the Game Boy Color's palettes", "[emu][gbc][palette]") {
    auto name = [](int index) -> std::string {
        return index < 0 ? "none" : gameboy_palettes()[index].name;
    };
    CHECK(name(gameboy_palette_for_buttons(buttons({B::UP}))) == "Brown");
    CHECK(name(gameboy_palette_for_buttons(buttons({B::UP, B::A}))) == "Red");
    CHECK(name(gameboy_palette_for_buttons(buttons({B::UP, B::B}))) == "Dark brown");
    CHECK(name(gameboy_palette_for_buttons(buttons({B::LEFT}))) == "Blue");
    CHECK(name(gameboy_palette_for_buttons(buttons({B::LEFT, B::A}))) == "Dark blue");
    CHECK(name(gameboy_palette_for_buttons(buttons({B::LEFT, B::B}))) == "Gray");
    CHECK(name(gameboy_palette_for_buttons(buttons({B::DOWN}))) == "Pastel");
    CHECK(name(gameboy_palette_for_buttons(buttons({B::DOWN, B::A}))) == "Orange");
    CHECK(name(gameboy_palette_for_buttons(buttons({B::DOWN, B::B}))) == "Yellow");
    CHECK(name(gameboy_palette_for_buttons(buttons({B::RIGHT}))) == "Green");
    CHECK(name(gameboy_palette_for_buttons(buttons({B::RIGHT, B::A}))) == "Dark green");
    CHECK(name(gameboy_palette_for_buttons(buttons({B::RIGHT, B::B}))) == "Reverse");
    // Nothing for no direction, or two
    CHECK(gameboy_palette_for_buttons(buttons({})) == -1);
    CHECK(gameboy_palette_for_buttons(buttons({B::A})) == -1);
    CHECK(gameboy_palette_for_buttons(buttons({B::UP, B::LEFT})) == -1);
}

TEST_CASE("The Game Boy core lets the app draw over each frame", "[emu][gbc][palette]") {
    HeadlessEmuHost host;
    host.install();
    auto rom = read_test_rom("smoke.gb");
    set_gameboy_palette(0);
    REQUIRE(init_gameboy(rom.data(), rom.size()));
    int calls = 0;
    set_gameboy_frame_overlay([&](uint8_t *pixels, int width, int height) {
        CHECK(width == 160);
        CHECK(height == 144);
        pixels[0] = kGameboyWhite;
        pixels[1] = kGameboyBlack;
        calls++;
    });
    run_frames(4);
    CHECK(calls == 2); // every presented frame
    CHECK(host.pixel(0, 0) == 0xFFFF);
    CHECK(host.pixel(1, 0) == 0x0000);
    deinit_gameboy(); // drops the overlay
    REQUIRE(init_gameboy(rom.data(), rom.size()));
    run_frames(4);
    CHECK(calls == 2);
    deinit_gameboy();
}
