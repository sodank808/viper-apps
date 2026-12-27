// The NES app's boot tests: the app running on the whole OS in the sim
// (viper_sim_app_boot_tests; helpers in the firmware repo's
// sim/tests/boot_test_util.hpp). Its link play runs between two sims in
// sim/tests/link_e2e.py (--game nes).

#include "boot_test_util.hpp"

#include <fstream>

// What the tests look at, from nes/main/main.cpp. Mode: -1 not running,
// 0 error, 1 running, 2 paused, 3 link play's lobby.
extern "C" {
int viper_sim_nes_mode(void);
const char *viper_sim_nes_message(void);
uint32_t viper_sim_nes_frames(void);
uint32_t viper_sim_nes_presented(void);
bool viper_sim_nes_pal(void);
}

namespace {
constexpr const char *kBundleId = "app.viper.nes";
enum Mode { kNotRunning = -1, kError = 0, kRunning = 1, kPaused = 2, kLobby = 3 };

bool contains(const std::string &text, const char *part) {
    return text.find(part) != std::string::npos;
}
} // namespace

// The NES opens .nes files, and its icon (no ROM) opens the ROM picker
TEST_CASE("The NES app opens .nes files, and its icon the ROM picker", "[boot][apps][nes]") {
    REQUIRE(boot_to_home().size() == 4);
    auto &apps = app::AppManager::get();
    CHECK(apps.extensionsForScheme("nes") == std::vector<std::string>{".nes"});
    CHECK(apps.urlForFile("/fatfs/roms/SMB.NES") == "nes:///fatfs/roms/SMB.NES");

    REQUIRE(apps.getApps().count(kBundleId)); // on the home screen
    REQUIRE(System::get().launch_app(kBundleId));
    CHECK(current_app_name() == "RomPickerApp");
    CHECK(apps.getCurrentApp()->get_arg(0) == "nes");
    run_frames(5);
    apps.stopCurrentApp();
    run_frames(5);
    CHECK(at_home());
}

// The smoke ROM runs and draws, in NTSC and in forced PAL (50 Hz frames carry
// more samples; the audio buffer once was sized for 60 Hz only)
TEST_CASE("The NES app plays the smoke ROM in NTSC and PAL", "[boot][apps][nes][smoke]") {
    REQUIRE(boot_to_home().size() == 4);
    for (const bool pal : {false, true}) {
        INFO("pal " << pal);
        REQUIRE(System::get().launch_app(pal ? "nes://smoke.nes?pal=1" : "nes://smoke.nes"));
        REQUIRE(run_until([] { return current_app_name() == kBundleId; }, 5s));
        run_frames(1);
        INFO("message: " << viper_sim_nes_message());
        REQUIRE(viper_sim_nes_mode() == kRunning);
        CHECK(viper_sim_nes_pal() == pal);

        const auto before = viper_sim::panel_transfers();
        run_frames(60); // about a second
        CHECK(viper_sim_nes_mode() == kRunning);
        CHECK(viper_sim_nes_frames() > 30);
        CHECK(viper_sim_nes_presented() > 0);
        CHECK(viper_sim::panel_transfers() > before);
        CHECK(distinct_colors(viper_sim::panel_snapshot()) > 1);

        app::AppManager::get().stopCurrentApp();
        run_frames(10);
        CHECK(at_home());
    }
}

// A cart nofrendo rejects once crashed the device, then showed nothing; the
// app says why instead
TEST_CASE("An NES cart that fails to load shows its error", "[boot][apps][nes]") {
    REQUIRE(boot_to_home().size() == 4);
    const auto roms = viper::paths::fatfs() / "roms";
    std::ofstream(roms / "not_a_rom.nes", std::ios::binary) << std::string(64 * 1024, '\x52');

    REQUIRE(System::get().launch_app("nes://not_a_rom.nes"));
    REQUIRE(run_until([] { return current_app_name() == kBundleId; }, 5s));
    run_frames(5);
    CHECK(viper_sim_nes_mode() == kError);
    CHECK(contains(viper_sim_nes_message(), "Not an NES ROM"));
    CHECK(distinct_colors(viper_sim::panel_snapshot()) > 1); // the message is drawn

    app::AppManager::get().stopCurrentApp();
    run_frames(10);
    fs::remove(roms / "not_a_rom.nes"); // later tests list roms/
    CHECK(at_home());
}

// The ROM picker's Play together (link=1) opens the OS's lobby for the ROM;
// B on its first page leaves the app, as the built-in app did
TEST_CASE("The NES app's Play together opens the link play lobby", "[boot][apps][nes][link]") {
    REQUIRE(boot_to_home().size() == 4);
    REQUIRE(System::get().launch_app("nes://smoke.nes?link=1"));
    REQUIRE(run_until([] { return current_app_name() == kBundleId; }, 5s));
    run_frames(10);
    INFO("message: " << viper_sim_nes_message());
    CHECK(viper_sim_nes_mode() == kLobby);
    press(button(GamepadState::Button::B));
    CHECK(run_until([] { return at_home(); }, 3s));
}
