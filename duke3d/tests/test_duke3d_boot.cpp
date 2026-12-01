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

#include "app_storage.hpp"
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

// The loudest sample the audio engine mixes over `frames` frames, pulled as
// the host's audio device would
int hear(int frames) {
    int loudest = 0;
    int16_t block[2 * 400];
    for (int i = 0; i < frames; i++) {
        run_frames(1);
        viper_sim::audio_pull(block, 400);
        for (int16_t v : block) {
            loudest = std::max(loudest, std::abs(static_cast<int>(v)));
        }
    }
    return loudest;
}

// Whether that's sound: the boards without any are silent throughout
bool sounds(int loudest) {
    int16_t probe[2];
    return !viper_sim::audio_pull(probe, 1) || loudest > 500;
}

// Holds `buttons` for `frames` frames, then lets go
void hold(GamepadState buttons, int frames) {
    viper_sim::set_gamepad_state(buttons);
    run_frames(frames);
    viper_sim::set_gamepad_state({});
    run_frames(2);
}

GamepadState both(GamepadState::Button a, GamepadState::Button b) {
    GamepadState s = pad(a);
    s.buttons |= pad(b).buttons;
    return s;
}

// Opens the app and waits for the title screens to give way to the main menu.
// (The shareware's demos are a version the game doesn't play, so it shows
// the menu where it would play the first: README.md.)
void open_to_menu() {
    REQUIRE(System::get().launch_app(kBundle));
    REQUIRE(run_until([] { return status().frames > 0 || !status().message.empty(); }, 60s));
    INFO(status().message);
    REQUIRE(status().running);
    duke_shot("1_start");
    const bool menu = run_until([] { return (status().mode & kModeMenu) != 0; }, 120s);
    INFO("mode " << status().mode << ", frames " << status().frames << ", " << status().message);
    REQUIRE(menu);
    CHECK(status().frames > 100);
    run_frames(30);
}

// Playing, with no menu open
bool playing() {
    const auto s = status();
    return (s.mode & kModeGame) && !(s.mode & kModeMenu) && !s.demo;
}

// From the main menu: New Game, the episode and the skill
void start_e1l1() {
    using B = GamepadState::Button;
    duke_shot("2_menu");
    press_and_wait(B::A, 30); // New Game
    duke_shot("3_episode");
    press_and_wait(B::A, 30); // the shareware's one episode
    duke_shot("4_skill");
    press(pad(B::A)); // the skill the menu offers
    REQUIRE(run_until(playing, 60s));
    CHECK(status().volume == 0);
    CHECK(status().level == 0);
    run_frames(60);
}

// Moves the open menu's highlight down to item `choice`
void choose(int choice) {
    for (int i = 0; i < 12 && status().choice != choice; i++) {
        press_and_wait(GamepadState::Button::DOWN, 10);
    }
    REQUIRE(status().choice == choice);
}

// Closes the app as the OS does when Select is held, wherever the engine is
void close_app() {
    viper_sim::set_gamepad_state(pad(GamepadState::Button::SELECT));
    REQUIRE(run_until([] { return !app_running(); }, 10s));
    viper_sim::set_gamepad_state({});
    run_frames(10);
    CHECK(status().open == false);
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
        open_to_menu();
        start_e1l1();
        duke_shot("5_e1l1");

        // Walking changes the view
        const auto here = viper_sim::panel_snapshot();
        viper_sim::set_gamepad_state(pad(B::UP));
        run_frames(60);
        viper_sim::set_gamepad_state({});
        CHECK(viper_sim::panel_snapshot().pixels != here.pixels);
        INFO("heap peak " << status().heap_peak / 1024 << " KB");
        CHECK(status().heap_peak > 0);

        close_app();
    }
    // Nothing grows. (Something the install's rescan showed can go away
    // meanwhile, so fewer LVGL objects is fine.)
    const auto d = viper_sim::delta(before, viper_sim::snapshot_resources());
    CHECK(d.lv_objects <= 0);
    CHECK(d.lv_timers <= 0);
    CHECK(d.heap_bytes <= 1024);
    CHECK(d.psram_bytes + d.internal_bytes <= 0);
}

TEST_CASE("Duke Nukem 3D's buttons play, and it saves and loads",
          "[boot][apps][duke3d][duke3d-play]") {
    using B = GamepadState::Button;
    boot_to_home();
    Installed app;
    if (!fs::exists(installed() / "DUKE3D.GRP")) {
        SKIP("no shareware DUKE3D.GRP: put one in duke3d/assets/, or set VIPER_SIM_DUKE3D_GRP");
    }
    REQUIRE(app_storage::erase_app_data(kBundle));
    open_to_menu();
    // The menu has music (the GRP's MIDI on the emulated OPL2, with its
    // D3DTIMBR.TMB instruments), and nothing else makes a sound there: at
    // the game's default volume (64 of 255) it's quiet, but not silence
    CHECK(status().music);
    const int menu_music = hear(60);
    INFO("the menu's loudest " << menu_music);
    CHECK(menu_music > 50);
    start_e1l1();
    const auto start = status();
    INFO("at " << start.x << "," << start.y << "," << start.z << " facing " << start.ang);
    CHECK(start.weapon == 1); // the pistol
    CHECK(start.music);       // the level's song
    CHECK(start.health == 100);

    // Up walks, Left turns, L strafes
    hold(pad(B::UP), 30);
    auto s = status();
    CHECK((s.x != start.x || s.y != start.y));
    CHECK(s.ang == start.ang);
    hold(pad(B::LEFT), 20);
    CHECK(status().ang != s.ang);
    s = status();
    hold(pad(B::L), 20);
    CHECK((status().x != s.x || status().y != s.y));
    CHECK(status().ang == s.ang);
    duke_shot("6_moved");

    // A fires, and the shot is heard
    const int ammo = status().ammo;
    hear(30); // (what was playing before)
    viper_sim::take_haptic_effects();
    viper_sim::set_gamepad_state(pad(B::A));
    const int shot = hear(4);
    viper_sim::set_gamepad_state({});
    const int after = hear(30);
    CHECK(status().ammo < ammo);
    INFO("loudest " << std::max(shot, after));
    CHECK(sounds(std::max(shot, after)));
    // and felt: the pistol's sharp click (viper_haptic())
    bool clicked = false;
    for (const auto &h : viper_sim::take_haptic_effects()) {
        clicked = clicked || h.effect == 4; // VIPER_HAPTIC_SHARP_CLICK
    }
    CHECK(clicked);

    // A hit tilts the view, which draws into a 320x320 tile (this wrote
    // past ylookup[] once, over the sprite[] pointer)
    duke3d::tilt_view(256);
    run_frames(20);
    CHECK(status().running);
    CHECK(status().health == 100);
    duke_shot("6_tilted");

    // X jumps: up (z smaller), then down again
    const int32_t floor_z = status().z;
    int32_t top = floor_z;
    viper_sim::set_gamepad_state(pad(B::X));
    for (int i = 0; i < 30; i++) {
        run_frames(1);
        top = std::min(top, status().z);
    }
    viper_sim::set_gamepad_state({});
    run_frames(60);
    CHECK(top < floor_z - 2048);
    CHECK(std::abs(status().z - floor_z) < 256); // (the view bobs a little)

    // Select tapped shows the map; taps go through its two views and back
    hold(pad(B::SELECT), 5);
    run_frames(10);
    CHECK(status().map != 0);
    duke_shot("7_map");
    for (int i = 0; i < 3 && status().map != 0; i++) {
        hold(pad(B::SELECT), 5);
        run_frames(10);
    }
    CHECK(status().map == 0);

    // Select with Up looks up (briefly: holding Select closes the app), and
    // with L centers the view again
    const int horiz = status().horiz;
    hold(both(B::SELECT, B::UP), 20);
    CHECK(status().horiz != horiz);
    hold(both(B::SELECT, B::L), 5);
    run_frames(60);
    CHECK(status().horiz == horiz);
    CHECK(status().map == 0); // a chord isn't a tap

    // Save: Start, Save Game, the first slot, and A for the name it offers
    press(pad(B::START));
    REQUIRE(run_until([] { return (status().mode & kModeMenu) != 0; }, 10s));
    run_frames(20);
    choose(1);
    duke_shot("8_menu");
    press_and_wait(B::A, 30);
    press_and_wait(B::A, 30);
    INFO("menu " << status().menu);
    CHECK((status().menu >= 360 && status().menu <= 369));
    duke_shot("9_save_name");
    press(pad(B::A));
    REQUIRE(run_until(playing, 10s));
    const auto saved = status();
    REQUIRE_FALSE(saved.save_dir.empty());
    CHECK(fs::exists(fs::path(saved.save_dir) / "game0.sav"));

    // Walk on, then load: Start, Load Game, the first slot, and yes
    hold(pad(B::UP), 40);
    CHECK((status().x != saved.x || status().y != saved.y));
    press(pad(B::START));
    REQUIRE(run_until([] { return (status().mode & kModeMenu) != 0; }, 10s));
    run_frames(20);
    choose(2);
    press_and_wait(B::A, 30);
    press_and_wait(B::A, 30);
    duke_shot("10_load");
    press(pad(B::A));
    REQUIRE(run_until(playing, 30s));
    run_frames(10);
    CHECK(status().x == saved.x);
    CHECK(status().y == saved.y);
    CHECK(status().ang == saved.ang);
    close_app();

    // And after closing the app: from the title's menu, Load Game (its third
    // item), the slot, and yes
    CHECK(fs::exists(fs::path(saved.save_dir) / "duke3d.cfg"));
    open_to_menu();
    choose(2);
    press_and_wait(B::A, 30);
    press_and_wait(B::A, 30);
    press(pad(B::A));
    REQUIRE(run_until(playing, 30s));
    run_frames(10);
    CHECK(status().x == saved.x);
    CHECK(status().y == saved.y);
    duke_shot("11_loaded");
    close_app();
}
