#include <catch2/catch_test_macros.hpp>

// The NES core (nofrendo and nes.cpp) on a test host, in the firmware
// repo's host simulator (apps_public/tests.cmake lists it).

#include "emu_test_util.hpp"
#include "nes.hpp"
#include "nes_test_host.hpp"

extern "C" size_t nes_bytes_allocated(void);

using HeadlessEmuHost = nes_test::TestHost;

namespace {

// Values written by smoke.nes (make_test_roms.py). nofrendo writes NES color
// numbers into the frame, so tests can check them without knowing the palette.
constexpr uint8_t kBgColor = 0x21;
constexpr uint8_t kBgColorPressed = 0x2A;
constexpr uint8_t kBarColor = 0x16;
// The bar is tile row 8 (NES lines 64-71), columns 8-23. nofrendo shows lines
// 8-231, so the bar is frame rows 56-63, x 64-191.
constexpr size_t kBarX = 100, kBarY = 60;
constexpr size_t kBgX = 10, kBgY = 10;

uint8_t color_at(const HeadlessEmuHost &host, size_t x, size_t y) {
    return host.index_at(x, y) & 0x3F;
}

// run_nes_rom() skips frames (it presents every 3rd), so step the core until
// `count` more frames reach the host.
void run_until_presented(HeadlessEmuHost &host, size_t count) {
    const size_t target = host.frames_presented() + count;
    for (int i = 0; i < 100 && host.frames_presented() < target; i++) {
        run_nes_rom();
    }
    REQUIRE(host.frames_presented() >= target);
}

// The ROM soft-resets at the end of init_nes() and redoes its setup with
// rendering off, so give it a few presented frames to settle.
void start(HeadlessEmuHost &host, std::vector<uint8_t> &rom) {
    REQUIRE(init_nes("smoke.nes", rom.data(), rom.size()));
    run_until_presented(host, 5);
}

} // namespace

TEST_CASE("NES core runs the smoke ROM headless", "[emu][nes]") {
    HeadlessEmuHost host;
    host.install();
    auto rom = read_test_rom("smoke.nes");

    start(host, rom);
    CHECK(host.has_palette());
    CHECK(host.viewport_width() == 256);
    CHECK(host.viewport_height() == 224);
    CHECK(host.audio_sample_rate() == 32768);

    SECTION("renders the background and the tile bar") {
        CHECK(color_at(host, kBgX, kBgY) == kBgColor);
        CHECK(color_at(host, kBarX, kBarY) == kBarColor);
        CHECK(color_at(host, kBarX, 64) == kBgColor); // below the bar
        CHECK(color_at(host, kBarX, 55) == kBgColor); // above the bar
        CHECK(color_at(host, 63, kBarY) == kBgColor);
        CHECK(color_at(host, 64, kBarY) == kBarColor);
        CHECK(color_at(host, 191, kBarY) == kBarColor);
        CHECK(color_at(host, 192, kBarY) == kBgColor);
        // The RGB565 frame uses the palette the core registered.
        CHECK(host.pixel(kBgX, kBgY) != host.pixel(kBarX, kBarY));
    }

    SECTION("background follows the A button") {
        host.set_pad(0, 0x01); // A
        run_until_presented(host, 2);
        CHECK(color_at(host, kBgX, kBgY) == kBgColorPressed);
        CHECK(color_at(host, kBarX, kBarY) == kBarColor);

        host.set_pad(0, 0);
        run_until_presented(host, 2);
        CHECK(color_at(host, kBgX, kBgY) == kBgColor);
    }

    SECTION("produces a tone") {
        CHECK(host.audio().size() > 1000);
        CHECK(has_varying_signal(host.audio()));
    }

    deinit_nes();
    CHECK(host.audio_sample_rate() == 0); // closed
}

// Apps create and destroy the core on every launch. Before deinit_nes() reset
// nofrendo's lazily allocated shared-memory pointers, sessions after the first
// rendered garbage: the live PPU aliased other emulator state.
TEST_CASE("NES core survives repeated init and deinit", "[emu][nes]") {
    HeadlessEmuHost host;
    host.install();
    auto rom = read_test_rom("smoke.nes");
    for (int session = 0; session < 3; session++) {
        CAPTURE(session);
        start(host, rom);
        CHECK(color_at(host, kBgX, kBgY) == kBgColor);
        CHECK(color_at(host, kBarX, kBarY) == kBarColor);
        deinit_nes();
    }
}

// nofrendo's _my_malloc() blocks (nes_memory.c) are all freed at deinit: the
// app is loaded and unloaded many times a session.
TEST_CASE("NES core releases its memory on deinit", "[emu][nes][heap]") {
    HeadlessEmuHost host;
    host.install();
    auto rom = read_test_rom("smoke.nes");
    start(host, rom);
    CHECK(nes_bytes_allocated() > 0);
    deinit_nes();
    CHECK(nes_bytes_allocated() == 0);
}

// A cart nofrendo can't load used to crash in rom_free(), which free()d memory
// from shared memory and the cartridge data. init_nes() now reports the failure
// and leaves the core torn down, so a good cart still loads afterwards.
TEST_CASE("NES core rejects carts it can't load", "[emu][nes]") {
    HeadlessEmuHost host;
    host.install();
    auto rom = read_test_rom("smoke.nes");
    auto bad = rom;

    std::string reason;
    SECTION("bad header") {
        bad[0] = 'X';
        reason = "Not an NES ROM (bad iNES header)";
    }
    SECTION("unsupported mapper") {
        bad[6] = (bad[6] & 0x0F) | 0x60; // mapper 6
        reason = "Unsupported mapper 6";
    }

    CHECK_FALSE(init_nes("bad.nes", bad.data(), bad.size()));
    CHECK(nes_load_error() == reason);
    CHECK(host.audio_sample_rate() == 0);

    start(host, rom);
    CHECK(color_at(host, kBgX, kBgY) == kBgColor);
    deinit_nes();
}
