// The Game Boy app's boot tests: the app running on the whole OS in the sim
// (viper_sim_app_boot_tests; helpers in the firmware repo's
// sim/tests/boot_test_util.hpp). They moved here with the app from the
// firmware's sim/tests/test_boot.cpp. Its link cable runs between two sims in
// sim/tests/link_e2e.py (--game gbc).

#include "boot_test_util.hpp"

#include <fstream>
#include <iterator>

// What the tests look at, from gbc/main/main.cpp. Mode: -1 not running,
// 0 error, 1 running, 2 link play's lobby, 3 linked.
extern "C" {
int viper_sim_gbc_mode(void);
const char *viper_sim_gbc_message(void);
uint32_t viper_sim_gbc_frames(void);
uint32_t viper_sim_gbc_presented(void);
const char *viper_sim_gbc_palette(void);
void viper_sim_gbc_set_palette(int index);
}

namespace {
constexpr const char *kBundleId = "app.viper.gbc";
enum Mode { kNotRunning = -1, kError = 0, kRunning = 1, kLobby = 2 };

std::string palette() { return viper_sim_gbc_palette(); }

// A copy of a test ROM in roms/, removed when the test ends (later tests list
// roms/)
struct TestRom {
    explicit TestRom(const char *from, const char *as)
        : path(viper::paths::fatfs() / "roms" / as) {
        fs::copy_file(fs::path(VIPER_SIM_TEST_ROMS) / from, path,
                      fs::copy_options::overwrite_existing);
    }
    ~TestRom() { fs::remove(path); }
    fs::path path;
};

bool launch(const fs::path &rom) {
    return System::get().launch_app("gbc://" + rom.string()) &&
           run_until([] { return current_app_name() == kBundleId; }, 5s);
}

void close_app() {
    app::AppManager::get().stopCurrentApp();
    run_frames(10);
}
} // namespace

// The Game Boy opens .gb and .gbc files, and its icon (no ROM) the ROM picker
TEST_CASE("The Game Boy app opens .gb and .gbc files, and its icon the ROM picker",
          "[boot][apps][gbc]") {
    REQUIRE(boot_to_home().size() == 4);
    auto &apps = app::AppManager::get();
    CHECK(apps.urlForFile("/sdcard/a b/game.gb") == "gbc:///sdcard/a b/game.gb");
    CHECK(apps.urlForFile("/x/game.gbc").rfind("gbc://", 0) == 0);
    CHECK(apps.extensionsForScheme("gbc") == std::vector<std::string>{".gb", ".gbc"});

    REQUIRE(apps.getApps().count(kBundleId)); // on the home screen
    REQUIRE(System::get().launch_app(kBundleId));
    CHECK(current_app_name() == "RomPickerApp");
    CHECK(apps.getCurrentApp()->get_arg(0) == "gbc");
    run_frames(5);
    apps.stopCurrentApp();
    run_frames(5);
    CHECK(at_home());
}

TEST_CASE("The Game Boy app plays the smoke ROM", "[boot][apps][gbc][smoke]") {
    REQUIRE(boot_to_home().size() == 4);
    TestRom rom("smoke.gb", "run_smoke.gb");
    REQUIRE(launch(rom.path));
    run_frames(1);
    INFO("message: " << viper_sim_gbc_message());
    REQUIRE(viper_sim_gbc_mode() == kRunning);
    const auto before = viper_sim::panel_transfers();
    run_frames(60); // about a second
    CHECK(viper_sim_gbc_mode() == kRunning);
    CHECK(viper_sim_gbc_frames() > 30);
    CHECK(viper_sim_gbc_presented() > 0);
    CHECK(viper_sim::panel_transfers() > before);
    CHECK(distinct_colors(viper_sim::panel_snapshot()) > 1);
    close_app();
    CHECK(at_home());
}

TEST_CASE("The Game Boy app picks palettes from held buttons and L and R", "[boot][apps][gbc]") {
    REQUIRE(boot_to_home().size() == 4);
    TestRom rom("smoke.gb", "palette_smoke.gb");

    // Up+A pressed as the game starts: the Game Boy Color's red
    REQUIRE(launch(rom.path));
    run_frames(30);
    GamepadState up_a;
    up_a.up = up_a.a = 1;
    press(up_a);
    CHECK(palette() == "Red");

    // R steps forward, L back
    GamepadState r;
    r.r = 1;
    press(r);
    CHECK(palette() == "Dark brown");
    GamepadState l;
    l.l = 1;
    press(l);
    CHECK(palette() == "Red");

    // Later, a held direction is just the game's input
    run_frames(120);
    GamepadState down;
    down.down = 1;
    press(down);
    CHECK(palette() == "Red");

    // The choice outlasts the app
    close_app();
    viper_sim_gbc_set_palette(0);
    REQUIRE(launch(rom.path));
    CHECK(palette() == "Red");
    close_app();
}

TEST_CASE("The Game Boy app keeps battery RAM in a .sav beside the ROM",
          "[boot][apps][gbc][save]") {
    REQUIRE(boot_to_home().size() == 4);
    // smoke_battery.gb adds one to the first byte of battery RAM at power-on.
    TestRom rom("smoke_battery.gb", "battery_save.gb");
    const auto sav = fs::path(rom.path).replace_extension(".sav");
    fs::remove(sav);
    auto boot_count = [&]() -> int {
        std::ifstream f(sav, std::ios::binary);
        std::vector<char> data((std::istreambuf_iterator<char>(f)), {});
        INFO("save size " << data.size());
        if (data.size() != 8192 || static_cast<uint8_t>(data[0x1FFF]) != 0xA5) {
            return -1;
        }
        return static_cast<uint8_t>(data[0]);
    };

    REQUIRE(launch(rom.path));
    run_frames(30);
    CHECK_FALSE(fs::exists(sav)); // waits for the game to leave it alone
    run_frames(150);
    CHECK(boot_count() == 1); // written while running, before the app closes
    close_app();

    // The next power-on starts from the save
    REQUIRE(launch(rom.path));
    run_frames(10);
    close_app(); // written on exit
    CHECK(boot_count() == 2);
    fs::remove(sav);
}

TEST_CASE("The Game Boy app plays with the touch gamepad, and holding its Select closes it",
          "[boot][touch][touch-gamepad][gbc]") {
    REQUIRE(boot_to_home().size() == 4);
    if (!bsp::Bsp::get().touch_gamepad().enabled()) {
        SKIP("this board has no touch gamepad");
    }
    using B = GamepadState::Button;
    auto point = [](B b) {
        const auto at = bsp::Bsp::get().touch_gamepad().point_for(b);
        REQUIRE(at.has_value());
        return *at;
    };
    auto touch = [](const std::vector<std::pair<int, int>> &fingers, int frames) {
        viper_sim::set_panel_touches(fingers);
        run_frames(frames);
        viper_sim::set_panel_touches({});
        run_frames(4);
    };
    TestRom rom("smoke.gb", "touch_smoke.gb");
    viper_sim_gbc_set_palette(0);

    // As in the palette test, with two thumbs on the touch gamepad: Up+A as
    // the game starts is the red palette, and R steps on from it
    REQUIRE(launch(rom.path));
    run_frames(30);
    touch({point(B::UP), point(B::A)}, 4);
    CHECK(palette() == "Red");
    touch({point(B::R)}, 4);
    CHECK(palette() == "Dark brown");

    // Select held a second closes the game, as the hardware button does
    viper_sim::set_panel_touches({point(B::SELECT)});
    run_frames(70);
    CHECK_FALSE(app_running());
    viper_sim::set_panel_touches({});
    run_frames(10);
    CHECK(at_home());
}
