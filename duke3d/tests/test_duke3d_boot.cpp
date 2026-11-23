// Duke Nukem 3D's boot tests: the app running on the whole OS in the sim
// (viper_sim_app_boot_tests; helpers in sim/tests/boot_test_util.hpp)
//
// The tests install the app themselves (Installed), as `make` would, so they
// run without a build. The game's data isn't the repo's (README.md): the test
// that plays needs the shareware DUKE3D.GRP, from duke3d/assets/ or the file
// VIPER_SIM_DUKE3D_GRP names, and skips without it; the demos beside it
// (DEMO1.DMO, ...) are installed too.
// VIPER_SIM_DUKE3D_SHOTS=<dir> saves its screens.

#include "boot_test_util.hpp"

#include "duke_app.h"
#include "elf_app.hpp"
#include "paths.hpp"

namespace {

constexpr const char *kBundle = "app.viper.duke3d";

// The game's modes (game/duke3d.h)
constexpr int kModeMenu = 1;
constexpr int kModeGame = 4;

fs::path installed() { return viper::paths::fatfs() / "apps" / kBundle; }

void duke_shot(const char *name) {
    if (const char *dir = std::getenv("VIPER_SIM_DUKE3D_SHOTS")) {
        write_ppm(viper_sim::panel_snapshot(),
                  (fs::path(dir) / (std::string(name) + ".ppm")).c_str());
    }
}

// The app's folder in the repo (duke3d/), from this file's
fs::path app_folder() { return fs::path(__FILE__).parent_path().parent_path(); }

// The shareware GRP to install, if there's one
fs::path grp_source() {
    if (const char *from = std::getenv("VIPER_SIM_DUKE3D_GRP")) {
        return from;
    }
    return app_folder() / "assets" / "DUKE3D.GRP";
}

// The app installed on the sim's fatfs, as `make` installs it, with the GRP
// if there's one, for as long as this lives. The sim runs the app's code
// compiled in, so the app.elf is a stand-in. An install that was there already
// (from `make apps`) stays.
class Installed {
  public:
    explicit Installed(bool with_grp = true) {
        const fs::path dir = installed();
        ours_ = !fs::exists(dir / "app.elf");
        fs::create_directories(dir);
        for (const char *f : {"info.json", "icon.png"}) {
            fs::copy_file(app_folder() / f, dir / f, fs::copy_options::overwrite_existing);
        }
        if (ours_) {
            std::ofstream(dir / "app.elf") << "ELF";
        }
        std::error_code ec;
        if (with_grp && fs::exists(grp_source())) {
            fs::copy_file(grp_source(), dir / "DUKE3D.GRP", fs::copy_options::overwrite_existing,
                          ec);
            // The shareware's demos are files of their own, beside the GRP;
            // in lower case, as the game asks for them (demo1.dmo), for hosts
            // whose files' names have case
            for (const auto &e : fs::directory_iterator(grp_source().parent_path(), ec)) {
                std::string name = e.path().filename().string();
                for (auto &c : name) {
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                }
                if (fs::path(name).extension() == ".dmo") {
                    fs::copy_file(e.path(), dir / name, fs::copy_options::overwrite_existing, ec);
                }
            }
        } else {
            fs::remove(dir / "DUKE3D.GRP", ec);
        }
        elf_apps::rescan();
    }
    ~Installed() {
        if (ours_) {
            fs::remove_all(installed());
            elf_apps::rescan();
        }
    }
    Installed(const Installed &) = delete;
    Installed &operator=(const Installed &) = delete;

  private:
    bool ours_ = false;
};

duke3d::Status status() { return duke3d::status(); }

GamepadState pad(GamepadState::Button b) { return button(b); }

// Presses `b`, then gives the engine `frames` frames
void press_and_wait(GamepadState::Button b, int frames) {
    press(pad(b));
    run_frames(frames);
}

} // namespace

TEST_CASE("Duke Nukem 3D without a GRP says where it goes and closes", "[boot][apps][duke3d]") {
    boot_to_home();
    Installed app(false);

    REQUIRE(System::get().launch_app(kBundle));
    run_frames(10);
    REQUIRE(running(kBundle));
    const auto s = status();
    CHECK_FALSE(s.running);
    CHECK(s.message.find("DUKE3D.GRP") != std::string::npos);
    CHECK(s.message.find(installed().string()) != std::string::npos);
    duke_shot("0_no_grp");

    // Any button closes it
    press(pad(GamepadState::Button::A));
    run_frames(10);
    CHECK_FALSE(app_running());
    CHECK(at_home());
}

TEST_CASE("Duke Nukem 3D runs its title screens and starts E1L1",
          "[boot][apps][duke3d][duke3d-play]") {
    using B = GamepadState::Button;
    boot_to_home();
    Installed app;
    if (!fs::exists(installed() / "DUKE3D.GRP")) {
        SKIP("no shareware DUKE3D.GRP: put one in duke3d/assets/, or set VIPER_SIM_DUKE3D_GRP");
    }

    // The first launch sets up what stays (the app's data folder, the OS's
    // caches), so what's measured is the second to the third
    viper_sim::ResourceSnapshot before{};
    for (int round = 0; round < 3; round++) {
        if (round == 1) {
            before = viper_sim::snapshot_resources();
        }
        REQUIRE(System::get().launch_app(kBundle));
        REQUIRE(run_until([] { return status().frames > 0 || !status().message.empty(); }, 60s));
        INFO(status().message);
        REQUIRE(status().running);
        duke_shot("1_start");

        // The title screens go by on their own, to the main menu. (The
        // shareware's demos are a version the game doesn't play, so it shows
        // the menu where it would play the first: README.md.)
        const bool menu = run_until([] { return (status().mode & kModeMenu) != 0; }, 120s);
        INFO("mode " << status().mode << ", frames " << status().frames << ", "
                     << status().message);
        REQUIRE(menu);
        CHECK(status().frames > 100);
        run_frames(30);
        duke_shot("2_menu");

        // New Game, the episode and the skill
        press_and_wait(B::A, 30); // New Game
        duke_shot("3_episode");
        press_and_wait(B::A, 30); // the shareware's one episode
        duke_shot("4_skill");
        press(pad(B::A)); // the skill the menu offers
        REQUIRE(run_until(
            [] {
                const auto s = status();
                return (s.mode & kModeGame) && !(s.mode & kModeMenu) && !s.demo;
            },
            60s));
        CHECK(status().volume == 0);
        CHECK(status().level == 0);
        run_frames(60);
        duke_shot("5_e1l1");

        // Walking changes the view
        const auto here = viper_sim::panel_snapshot();
        viper_sim::set_gamepad_state(pad(B::UP));
        run_frames(60);
        viper_sim::set_gamepad_state({});
        CHECK(viper_sim::panel_snapshot().pixels != here.pixels);
        INFO("heap peak " << status().heap_peak / 1024 << " KB");
        CHECK(status().heap_peak > 0);

        // Holding Select closes the app, wherever the engine is
        viper_sim::set_gamepad_state(pad(B::SELECT));
        REQUIRE(run_until([] { return !app_running(); }, 10s));
        viper_sim::set_gamepad_state({});
        run_frames(10);
        CHECK(status().open == false);
    }
    // Nothing grows. (Something the install's rescan showed can go away
    // meanwhile, so fewer LVGL objects is fine.)
    const auto d = viper_sim::delta(before, viper_sim::snapshot_resources());
    CHECK(d.lv_objects <= 0);
    CHECK(d.lv_timers <= 0);
    CHECK(d.heap_bytes <= 1024);
    CHECK(d.psram_bytes + d.internal_bytes <= 0);
}
