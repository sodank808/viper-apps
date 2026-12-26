// The NES app: runs nofrendo (nes.hpp) as an ELF app. See ../README.md.
//
// `nes://<rom>` plays a .nes cartridge: the firmware looks a bare name up in
// the roms/ folders and hands the app the path as its first argument. The
// home screen icon (`nes://` with no ROM) opens the ROM picker. More
// arguments: `pal=1` or `ntsc=1` force the region for this launch, `link=1`
// (START in the ROM picker, "Play together") opens link play's lobby.
//
// The pad maps one to one (A, B, Select, Start, the D-pad). Start and Select
// together, or X, open the pause menu (holding Select still closes the app,
// as everywhere).
//
// The core draws palette indexes straight into the frame, which
// viper_frame_set_indexed() has the display stretch to the screen. The sound
// (32768 Hz stereo) goes to the firmware's audio stream, which resamples it
// to the output's rate and paces it. A cartridge with battery RAM keeps it in
// `<rom>.sav` beside the ROM, written whenever the game changes it.
//
// Link play: two units in lockstep over viper_link.h, both running the same
// ROM from power-on with both pads every frame (nes_netplay.hpp and
// nes_emu_netplay.hpp, the firmware's emu::NetplayDriver). The host can bring
// its battery save; it's sent to the guest after Start, and neither unit
// writes a save file during link play.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "gfx/font.hpp"
#include "gfx/font_unscii8.hpp"
#include "gfx/surface.hpp"
#include "gfx/ui.hpp"
#include "nes.hpp"
#include "nes_emu_host.hpp"
#include "nes_emu_netplay.hpp"
#include "nes_netplay.hpp"
#include "viper_app.h"
#include "viper_link.h"
#include "viper_link_sync.hpp"

namespace {

constexpr int kWidth = 256;  // the NES picture
constexpr int kHeight = 224; // its visible lines
// The most frames skipped for each one drawn (single player)
constexpr uint32_t kMaxFrameSkip = 3;
// A match draws at most every this many frames (NetplayDriver's draw
// interval), about 20 pictures a second, which leaves the radio headroom
constexpr uint8_t kMatchDrawInterval = 3;
// Single player looks for battery RAM changes this often, in frames
constexpr uint32_t kSaveCheckFrames = 60;

// Link play: rooms are this app's (the OS takes the app id from the bundle
// id); units with another protocol number can't join. 3: link play over
// viper_link.h (the built-in app's were 1 and 2).
constexpr uint16_t kLinkProtocol = 3;
// The settings: NetplaySettings (10 bytes), then whether the match uses the
// host's battery save (a lobby row the host changes)
constexpr uint8_t kSettingRegion = 5; // NetplaySettings' region byte
constexpr uint8_t kSettingUseSave = nes_emu::NetplaySettings::kEncodedSize;
constexpr uint8_t kSettingsSize = kSettingUseSave + 1;
// Messages before the match starts: the host's battery save in pieces, the
// guest's answer, and the host's go with the time frame 0 is due
constexpr uint8_t kMsgSaveChunk = 1; // u16 offset, then the bytes
constexpr uint8_t kMsgSaveGot = 2;   // u8 1: arrived whole and matches
constexpr uint8_t kMsgGo = 3;        // i64 start_us on the session clock
constexpr size_t kChunk = VIPER_LINK_MAX_MESSAGE - 2;
// Frame 0 is due this long after the go is sent, for it to arrive
constexpr int64_t kGoLeadUs = 400000;

constexpr const char *kRegionNames[] = {"AUTO", "NTSC", "PAL"};

// NES palette indexes for the netplay overlay (the picture is palette indexes)
constexpr uint8_t kBlack = 0x0F;
constexpr uint8_t kWhite = 0x30;
constexpr uint8_t kGrey = 0x10;

enum class Mode { Error, Running, Paused, Lobby, SaveTransfer, Match, MatchOver };
enum MenuRow { kResume, kTogether, kRegion, kSave, kReset, kQuit, kRows };

// The menu's look: the system theme, twice the size on screens wide enough
gfx::ui::Theme theme_for(int screen_width) {
    gfx::ui::Theme t = gfx::ui::kSystemTheme;
    t.scale = screen_width >= 300 ? 2 : 1;
    return t;
}

// Half as bright
inline uint16_t dim(uint16_t c) { return (c >> 1) & 0x7BEF; }

void put16(uint8_t *p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
}
uint16_t get16(const uint8_t *p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) {
        p[i] = static_cast<uint8_t>(v >> (8 * i));
    }
}
uint64_t get64(const uint8_t *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        v |= static_cast<uint64_t>(p[i]) << (8 * i);
    }
    return v;
}

class NesApp : public nes_emu::Host {
  public:
    void create();
    void destroy();
    uint32_t loop(const viper_input_t *now, const viper_input_t *previous);

    // For the simulator's tests
    Mode mode() const { return mode_; }
    const std::string &message() const { return message_; }
    uint32_t frames() const { return frames_; }
    uint32_t presented() const { return presented_; }
    bool pal() const { return pal_; }
    bool battery() const { return battery_; }
    const std::string &save_path() const { return save_path_; }
    uint32_t saves_written() const { return saves_written_; }
    uint32_t match_frames() const { return frames_run_; }
    uint32_t last_hash() const { return last_hash_; }
    const std::string &overlay() const { return overlay_; }

    // nes_emu::Host
    void set_viewport(size_t width, size_t height) override;
    void set_palette(const uint16_t *palette) override;
    uint8_t *begin_frame() override;
    void end_frame() override;
    uint8_t pad(int player) override;
    void open_audio(uint32_t rate) override;
    void play_frame_audio(const int16_t *stereo, size_t frames) override;
    void close_audio() override;

  private:
    // ---- Single player ----
    bool read_rom(const char *path);
    bool power_on_solo();
    void power_off_solo();
    void read_save_file(std::vector<uint8_t> &out) const;
    void write_save_if_changed();
    void attach_display();
    void detach_display();
    uint32_t run_frame();
    void adjust_frame_skip(uint32_t frame_us, bool drawn);
    void log_timing(uint32_t frame_us, bool drawn);
    void show_error(const std::string &text);
    void draw_message(const std::string &text, uint16_t color);

    void open_menu();
    void close_menu();
    bool menu_loop(const viper_input_t *now, const viper_input_t *previous);
    void draw_menu();

    // ---- Link play ----
    void open_link();
    uint32_t lobby_loop(const viper_input_t *now, const viper_input_t *previous);
    void begin_match();
    uint32_t transfer_loop(const viper_input_t *now, const viper_input_t *previous);
    void start_driver(int64_t start_us);
    uint32_t match_loop(const viper_input_t *now, const viper_input_t *previous);
    // Drains the link's events: who left, the room ending
    void poll_link();
    void end_match(const std::string &text);
    void back_to_lobby();
    void leave_link();
    std::string player_name(uint8_t slot) const;
    static void draw_overlay(uint8_t *pixels, int width, int height, void *ctx);

    // The core under the driver, logging each hash the driver asks for
    // ("Netplay: frame N hash H"), which the two-process test compares
    class LoggedCore final : public nes_emu::NetplayCore {
      public:
        LoggedCore(NesApp &app, nes_emu::NetplayCore &core)
            : app_(app)
            , core_(core) {}
        uint32_t content_id() const override { return core_.content_id(); }
        int controllers() const override { return core_.controllers(); }
        uint16_t pad_bits(uint32_t b) const override { return core_.pad_bits(b); }
        uint32_t frame_us(uint8_t region) const override { return core_.frame_us(region); }
        size_t save_ram_size() const override { return core_.save_ram_size(); }
        bool power_on(const nes_emu::NetplayPowerOn &p) override {
            app_.frames_run_ = 0;
            app_.last_hash_ = 0;
            return core_.power_on(p);
        }
        void run_frame(std::span<const uint16_t> pads, bool draw) override {
            core_.run_frame(pads, draw);
            ++app_.frames_run_;
        }
        uint32_t state_hash() override {
            const uint32_t h = core_.state_hash();
            app_.last_hash_ = h;
            viper_log("Netplay: frame %u hash %08x", static_cast<unsigned>(app_.frames_run_ - 1),
                      static_cast<unsigned>(h));
            return h;
        }

      private:
        NesApp &app_;
        nes_emu::NetplayCore &core_;
    };

    Mode mode_ = Mode::Error;
    std::string message_;
    std::string rom_path_;
    std::string rom_name_; // the file's name
    uint8_t *rom_ = nullptr;
    size_t rom_size_ = 0;
    bool rom_in_scratch_ = false; // else malloc()ed
    bool battery_ = false;
    std::string save_path_;      // <rom>.sav
    std::vector<uint8_t> saved_; // battery RAM as last written
    uint32_t saves_written_ = 0;
    uint32_t frames_since_save_check_ = 0;
    int region_choice_ = 0; // kRegionNames, the menu's (and the pref's)
    RegionOverride url_region_ = RegionOverride::AUTO;
    bool link_launch_ = false; // link=1: B in the lobby closes the app
    bool solo_on_ = false;     // the core runs single player
    bool pal_ = false;

    // The display, as the core set it
    int width_ = kWidth, height_ = kHeight;
    uint16_t palette_[256] = {};
    bool indexed_ = false; // viper_frame_set_indexed() is on
    bool sound_ = false;

    // Input
    uint32_t buttons_ = 0;
    uint32_t ignored_ = 0; // held since a menu closed or the game opened

    // Single player pacing and frame skip
    uint32_t frames_ = 0;
    uint32_t presented_ = 0;
    uint64_t next_frame_us_ = 0;
    uint32_t frame_us_ = 16639;
    uint32_t frame_skip_ = 1;
    uint32_t skipped_ = 0;
    uint32_t drawn_us_ = 0;
    uint32_t skipped_us_ = 0;
    uint32_t frames_until_skip_check_ = 0;
    struct Timing {
        uint32_t frames = 0, drawn = 0;
        uint64_t drawn_us = 0, skipped_us = 0;
        uint32_t slowest_us = 0;
        uint64_t first_us = 0;
    } timing_;

    // The pause menu, drawn in RGB565 over a dimmed copy of the last picture
    std::vector<uint8_t> paused_frame_;
    gfx::ui::Menu menu_;
    gfx::ui::Item items_[kRows];
    int menu_region_ = 0;

    // Link play
    std::unique_ptr<NesNetplayCore> core_;
    std::unique_ptr<LoggedCore> logged_core_;
    std::unique_ptr<nes_emu::NetplayDriver> driver_;
    std::unique_ptr<viper_link::SyncPort> port_;
    bool link_open_ = false;
    bool host_save_ = false;        // this unit's save file is in save_buf_ (host half)
    std::vector<uint8_t> save_buf_; // 2 x the save: the host's file, what a guest got
    viper_link_start_t start_{};
    std::vector<uint8_t> settings_; // the match's, as the driver checks them
    bool use_save_ = false;
    uint8_t local_slot_ = 0;
    // The save transfer
    size_t sent_ = 0;       // host: bytes handed to the link
    size_t received_ = 0;   // guest: bytes arrived
    bool save_ok_ = false;  // guest: arrived whole and matches the settings
    bool answered_ = false; // guest: told the host; host: heard
    uint64_t transfer_start_us_ = 0;
    uint8_t room_end_reason_ = VIPER_LINK_REASON_NONE;
    uint8_t left_slot_ = VIPER_LINK_NO_SLOT;
    std::string opponent_;
    std::string overlay_;
    bool leave_asking_ = false;
    uint32_t frames_run_ = 0;
    uint32_t last_hash_ = 0;
    uint64_t end_shown_us_ = 0;
};

NesApp *g_app = nullptr;

// ---- nes_emu::Host on viper_app.h ----

void NesApp::set_viewport(size_t width, size_t height) {
    width_ = static_cast<int>(width);
    height_ = static_cast<int>(height);
}

void NesApp::set_palette(const uint16_t *palette) {
    if (!palette) {
        return; // the core is closing; the app sets the display itself
    }
    std::memcpy(palette_, palette, sizeof palette_);
    attach_display();
}

// Back to the plain RGB565 framebuffer (the menu, messages, the OS's lobby)
void NesApp::detach_display() {
    if (indexed_) {
        viper_frame_set_swap(0);
        viper_frame_set_indexed(0, 0, nullptr);
        indexed_ = false;
    }
}

void NesApp::attach_display() {
    viper_frame_set_indexed(width_, height_, palette_);
    // Every drawn frame writes every pixel, so the display can send one buffer
    // while the next frame goes in the other, instead of a copy each frame
    viper_frame_set_swap(1);
    indexed_ = true;
}

uint8_t *NesApp::begin_frame() {
    // Only while the game has the screen (not the menu or the lobby)
    if (!indexed_) {
        return nullptr;
    }
    return reinterpret_cast<uint8_t *>(viper_frame_begin());
}

void NesApp::end_frame() {
    viper_frame_end(1);
    presented_++;
}

uint8_t NesApp::pad(int player) { return player == 0 ? nes_pad_bits(buttons_ & ~ignored_) : 0; }

void NesApp::open_audio(uint32_t rate) { sound_ = viper_audio_stream_open(rate, 2); }

void NesApp::play_frame_audio(const int16_t *stereo, size_t frames) {
    if (sound_ && frames) {
        viper_audio_stream_frame(stereo, static_cast<uint32_t>(frames));
    }
}

void NesApp::close_audio() {
    if (sound_) {
        viper_audio_stream_close();
        sound_ = false;
    }
}

// ---- Single player ----

void NesApp::create() {
    nes_emu::set_host(this);
    int32_t region = 0;
    if (viper_prefs_get_int("region", &region)) {
        region_choice_ = std::clamp<int32_t>(region, 0, 2);
    }
    menu_region_ = region_choice_;
    items_[kResume] = gfx::ui::Item::action("RESUME");
    items_[kTogether] = gfx::ui::Item::action("PLAY TOGETHER");
    items_[kRegion] = gfx::ui::Item::choice("REGION", menu_region_, kRegionNames);
    items_[kSave] = gfx::ui::Item::action("SAVE GAME");
    items_[kReset] = gfx::ui::Item::action("RESET");
    items_[kQuit] = gfx::ui::Item::action("QUIT");
    items_[kQuit].gap_before = true;

    const char *rom = viper_app_arg(0);
    if (!rom || !*rom) {
        show_error("No ROM given.\nOpen a .nes file\nfrom the ROM picker or Files.");
        return;
    }
    for (int i = 1; i < viper_app_argc(); i++) {
        const std::string_view a = viper_app_arg(i);
        if (a == "pal=1") {
            url_region_ = RegionOverride::PAL;
        } else if (a == "ntsc=1") {
            url_region_ = RegionOverride::NTSC;
        } else if (a == "link=1") {
            link_launch_ = true;
        }
    }
    if (viper_display_width() < kWidth || viper_display_height() < kHeight) {
        show_error("This screen is smaller\nthan the NES picture\n(256 x 224).");
        return;
    }
    if (!read_rom(rom)) {
        return;
    }
    const NesCartInfo info = nes_cart_info({rom_, rom_size_});
    if (!info.valid || !info.supported) {
        show_error(rom_name_ + "\n" +
                   (info.valid ? "Unsupported mapper " + std::to_string(info.mapper)
                               : std::string("Not an NES ROM")));
        return;
    }
    battery_ = info.battery;
    if (battery_) {
        const size_t dot = rom_path_.rfind('.');
        const size_t slash = rom_path_.rfind('/');
        save_path_ = (dot != std::string::npos && (slash == std::string::npos || dot > slash)
                          ? rom_path_.substr(0, dot)
                          : rom_path_) +
                     ".sav";
    }
    // The button that picked the ROM is still down
    ignored_ = ~0u;
    if (link_launch_) {
        open_link();
        return;
    }
    if (power_on_solo()) {
        mode_ = Mode::Running;
    }
}

bool NesApp::read_rom(const char *path) {
    rom_path_ = path;
    const char *slash = std::strrchr(path, '/');
    rom_name_ = slash ? slash + 1 : path;
    FILE *f = std::fopen(path, "rb");
    if (!f) {
        show_error("ROM not found:\n" + rom_name_);
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    // iNES: a 16-byte header, then at least 16 KB of program
    constexpr long kMaxRom = 4 * 1024 * 1024;
    if (size < 16 || size > kMaxRom) {
        std::fclose(f);
        show_error(size < 16 ? "Couldn't read\n" + rom_name_
                             : rom_name_ + ":\ntoo big for an NES ROM");
        return false;
    }
    // The firmware's emulator ROM buffer when the ROM fits, else the heap
    size_t scratch_size = 0;
    uint8_t *scratch = static_cast<uint8_t *>(viper_memory_scratch(&scratch_size));
    if (scratch && static_cast<size_t>(size) <= scratch_size) {
        rom_ = scratch;
        rom_in_scratch_ = true;
    } else {
        rom_ = static_cast<uint8_t *>(std::malloc(static_cast<size_t>(size)));
        rom_in_scratch_ = false;
    }
    if (!rom_) {
        std::fclose(f);
        show_error(rom_name_ + ":\nnot enough memory\nfor a ROM this big");
        return false;
    }
    const bool read =
        std::fread(rom_, 1, static_cast<size_t>(size), f) == static_cast<size_t>(size);
    std::fclose(f);
    if (!read) {
        show_error("Couldn't read\n" + rom_name_);
        return false;
    }
    rom_size_ = static_cast<size_t>(size);
    return true;
}

void NesApp::read_save_file(std::vector<uint8_t> &out) const {
    out.clear();
    FILE *f = save_path_.empty() ? nullptr : std::fopen(save_path_.c_str(), "rb");
    if (!f) {
        return;
    }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    // A save from another emulator may be shorter; the rest is zero. A
    // bigger one isn't nofrendo's 8 KB of battery RAM: don't guess.
    if (size > 0 && static_cast<size_t>(size) <= NesNetplayCore::kSaveRamSize) {
        out.assign(NesNetplayCore::kSaveRamSize, 0);
        if (std::fread(out.data(), 1, static_cast<size_t>(size), f) != static_cast<size_t>(size)) {
            out.clear();
        }
    } else {
        viper_log("NES: battery save %s is %ld bytes, not up to %u: not used", save_path_.c_str(),
                  size, static_cast<unsigned>(NesNetplayCore::kSaveRamSize));
    }
    std::fclose(f);
}

bool NesApp::power_on_solo() {
    RegionOverride region = url_region_;
    if (region == RegionOverride::AUTO) {
        region = region_choice_ == 1   ? RegionOverride::NTSC
                 : region_choice_ == 2 ? RegionOverride::PAL
                                       : RegionOverride::AUTO;
    }
    // Battery RAM: the save beside the ROM, or empty
    std::vector<uint8_t> save;
    if (battery_) {
        read_save_file(save);
        nes_set_power_on_save_ram(save);
    }
    nes_set_power_on_seed(0);
    if (!init_nes_with_region(rom_name_, rom_, rom_size_, region)) {
        show_error(rom_name_ + "\n" + nes_load_error());
        return false;
    }
    solo_on_ = true;
    pal_ = region == RegionOverride::PAL ||
           (region == RegionOverride::AUTO && nes_name_is_pal(rom_name_));
    frame_us_ = nes_frame_us(pal_);
    if (battery_) {
        const auto sram = nes_save_ram();
        saved_.assign(sram.begin(), sram.end());
    }
    frames_since_save_check_ = 0;
    next_frame_us_ = 0;
    viper_app_handle_back(1); // B is the NES B
    viper_log("NES: playing %s, %u bytes, %s%s%s", rom_path_.c_str(),
              static_cast<unsigned>(rom_size_), pal_ ? "PAL" : "NTSC",
              battery_ ? ", battery save " : "",
              battery_ ? (save.empty() ? "(none yet)" : save_path_.c_str()) : "");
    return true;
}

void NesApp::power_off_solo() {
    if (!solo_on_) {
        return;
    }
    write_save_if_changed();
    deinit_nes();
    solo_on_ = false;
    detach_display();
}

void NesApp::write_save_if_changed() {
    if (!battery_ || !solo_on_ || save_path_.empty()) {
        return;
    }
    const auto sram = nes_save_ram();
    if (sram.empty() ||
        (saved_.size() == sram.size() && std::equal(sram.begin(), sram.end(), saved_.begin()))) {
        return;
    }
    // Written beside it, then put in its place, so a power cut leaves the old
    // save or the new one
    const std::string tmp = save_path_ + ".tmp";
    FILE *f = std::fopen(tmp.c_str(), "wb");
    bool ok = f && std::fwrite(sram.data(), 1, sram.size(), f) == sram.size();
    if (f) {
        ok = (std::fclose(f) == 0) && ok;
    }
    if (ok) {
        std::remove(save_path_.c_str());
        ok = std::rename(tmp.c_str(), save_path_.c_str()) == 0;
    } else {
        std::remove(tmp.c_str());
    }
    if (ok) {
        saved_.assign(sram.begin(), sram.end());
        saves_written_++;
    }
    viper_log("NES: %s %s", ok ? "saved the battery RAM to" : "couldn't save the battery RAM to",
              save_path_.c_str());
}

void NesApp::destroy() {
    nes_set_overlay(nullptr, nullptr);
    if (driver_ && port_) {
        driver_->stop();
    }
    port_.reset();
    driver_.reset();
    logged_core_.reset();
    core_.reset(); // powers the core off if a match left it on
    if (link_open_) {
        viper_link_close();
        link_open_ = false;
    }
    if (solo_on_) {
        viper_log("NES: ran %u frames, drew %u", static_cast<unsigned>(frames_),
                  static_cast<unsigned>(presented_));
    }
    power_off_solo();
    close_audio();
    if (rom_ && !rom_in_scratch_) {
        std::free(rom_);
    }
    rom_ = nullptr;
    std::vector<uint8_t>().swap(paused_frame_);
    std::vector<uint8_t>().swap(saved_);
    std::vector<uint8_t>().swap(save_buf_);
    nes_emu::set_host(nullptr);
}

uint32_t NesApp::loop(const viper_input_t *now, const viper_input_t *previous) {
    buttons_ = now->buttons;
    ignored_ &= buttons_; // released buttons count again
    switch (mode_) {
    case Mode::Error:
        draw_message(message_, VIPER_RGB565(0xff, 0x60, 0x60));
        return 100; // B closes the app
    case Mode::Paused:
        if (!menu_loop(now, previous)) {
            return 16; // closing
        }
        if (mode_ == Mode::Paused) {
            draw_menu();
        }
        return 16;
    case Mode::Lobby:
        return lobby_loop(now, previous);
    case Mode::SaveTransfer:
        return transfer_loop(now, previous);
    case Mode::Match:
        return match_loop(now, previous);
    case Mode::MatchOver:
        poll_link();
        // A second first, so a player still pressing buttons reads it
        if (viper_time_us() > end_shown_us_ + 1000000 &&
            (viper_button_pressed(now, previous, VIPER_BUTTON_A) ||
             viper_button_pressed(now, previous, VIPER_BUTTON_B))) {
            back_to_lobby();
        }
        return 50;
    case Mode::Running:
        break;
    }
    const bool chord =
        (now->buttons & VIPER_BUTTON_START) && (now->buttons & VIPER_BUTTON_SELECT) &&
        !((previous->buttons & VIPER_BUTTON_START) && (previous->buttons & VIPER_BUTTON_SELECT));
    if (chord || viper_button_pressed(now, previous, VIPER_BUTTON_X)) {
        open_menu();
        draw_menu();
        return 16;
    }
    // Paced by the clock: the frames that are due, at most two at a time, and
    // start over when far behind (the first frame, or after the menu)
    uint64_t t = viper_time_us();
    if (next_frame_us_ == 0 || t > next_frame_us_ + 4 * frame_us_) {
        next_frame_us_ = t;
    }
    for (int i = 0; i < 2 && t >= next_frame_us_; i++) {
        run_frame();
        next_frame_us_ += frame_us_;
        t = viper_time_us();
    }
    if (++frames_since_save_check_ >= kSaveCheckFrames) {
        frames_since_save_check_ = 0;
        write_save_if_changed();
    }
    const uint32_t wait_us = next_frame_us_ > t ? static_cast<uint32_t>(next_frame_us_ - t) : 0;
    return std::clamp<uint32_t>(wait_us / 1000, 1, 16);
}

uint32_t NesApp::run_frame() {
    const uint64_t start_us = viper_time_us();
    const bool draw = skipped_ >= frame_skip_;
    const uint32_t before = presented_;
    run_nes_rom(draw);
    const bool drawn = presented_ != before;
    skipped_ = drawn ? 0 : skipped_ + 1;
    frames_++;
    const uint32_t frame_us = static_cast<uint32_t>(viper_time_us() - start_us);
    adjust_frame_skip(frame_us, drawn);
    log_timing(frame_us, drawn);
    return frame_us;
}

void NesApp::adjust_frame_skip(uint32_t frame_us, bool drawn) {
    // As the Genesis app does: running averages of a drawn frame and of a
    // skipped one; each second, the fewest frames skipped whose predicted
    // average fits in 95% of the frame's length; a level is left only when
    // it's past 100%, so it doesn't flap. It starts at 1 (30 pictures a
    // second) and drawing every frame is tried once a skipped frame's cost
    // is known.
    uint32_t &average = drawn ? drawn_us_ : skipped_us_;
    average = average ? (average * 7 + frame_us) / 8 : frame_us;
    if (++frames_until_skip_check_ < 60 || !drawn_us_ || !skipped_us_) {
        return;
    }
    frames_until_skip_check_ = 0;
    auto predicted = [&](uint32_t skip) { return (drawn_us_ + skip * skipped_us_) / (skip + 1); };
    const uint32_t budget = frame_us_ * 19 / 20;
    uint32_t skip = 0;
    while (skip < kMaxFrameSkip && predicted(skip) > budget) {
        skip++;
    }
    if (skip == frame_skip_ ||
        (skip > frame_skip_ && predicted(frame_skip_) <= budget + frame_us_ / 20)) {
        return;
    }
    frame_skip_ = skip;
    viper_log("NES: frame skip %u (drawn frames take %u us, skipped %u us)",
              static_cast<unsigned>(frame_skip_), static_cast<unsigned>(drawn_us_),
              static_cast<unsigned>(skipped_us_));
}

void NesApp::log_timing(uint32_t frame_us, bool drawn) {
    // Where the time goes, over 300 frames (~5 seconds)
    Timing &t = timing_;
    if (t.frames == 0) {
        t.first_us = viper_time_us() - frame_us;
    }
    t.frames++;
    if (drawn) {
        t.drawn++;
        t.drawn_us += frame_us;
    } else {
        t.skipped_us += frame_us;
    }
    t.slowest_us = std::max(t.slowest_us, frame_us);
    if (t.frames < 300) {
        return;
    }
    const uint32_t span_us = static_cast<uint32_t>(viper_time_us() - t.first_us);
    const unsigned fps10 = span_us ? t.frames * 10000000u / span_us : 0;
    const uint32_t skipped = t.frames - t.drawn;
    viper_log("NES: %u.%u fps; %u us a drawn frame (%u of %u), %u us a skipped one; slowest %u "
              "us; frame skip %u; sound stretched %u%%",
              fps10 / 10, fps10 % 10,
              static_cast<unsigned>(t.drawn ? static_cast<uint32_t>(t.drawn_us) / t.drawn : 0),
              static_cast<unsigned>(t.drawn), static_cast<unsigned>(t.frames),
              static_cast<unsigned>(skipped ? static_cast<uint32_t>(t.skipped_us) / skipped : 0),
              static_cast<unsigned>(t.slowest_us), static_cast<unsigned>(frame_skip_),
              static_cast<unsigned>(viper_audio_stream_stretch() * 100.0f + 0.5f));
    t = {};
}

void NesApp::show_error(const std::string &text) {
    viper_log("NES: %s", text.c_str());
    message_ = text;
    mode_ = Mode::Error;
    viper_app_handle_back(0); // B goes home
}

void NesApp::draw_message(const std::string &text, uint16_t color) {
    if (indexed_) {
        detach_display();
    }
    const int w = static_cast<int>(viper_display_width());
    const int h = static_cast<int>(viper_display_height());
    uint16_t *px = viper_frame_begin();
    if (!px) {
        return;
    }
    gfx::Surface s(px, w, h);
    s.fill(s.bounds(), 0);
    gfx::ui::Theme t = theme_for(w);
    // One centered line per '\n'
    std::vector<std::string> lines(1);
    for (char c : text) {
        if (c == '\n') {
            lines.emplace_back();
        } else {
            lines.back() += c;
        }
    }
    while (t.scale > 1 && std::any_of(lines.begin(), lines.end(), [&](const std::string &l) {
               return gfx::text_width(*t.font, l, t.scale) > w - 16;
           })) {
        t.scale--;
    }
    const int pitch = gfx::ui::Menu::pitch(t, t.scale);
    int y = (h - pitch * static_cast<int>(lines.size())) / 2;
    for (const auto &line : lines) {
        gfx::ui::text_centered(s, t, line, 0, w, y, color, t.scale);
        y += pitch;
    }
    viper_frame_end(1);
}

void NesApp::open_menu() {
    write_save_if_changed();
    paused_frame_.resize(kWidth * kHeight);
    nes_copy_picture(paused_frame_.data());
    menu_.selected = kResume;
    menu_region_ = region_choice_;
    mode_ = Mode::Paused;
    // The menu draws in RGB565 over the whole screen
    detach_display();
    viper_log("NES: paused");
}

void NesApp::close_menu() {
    std::vector<uint8_t>().swap(paused_frame_);
    attach_display();
    ignored_ = ~0u; // the button that closed the menu isn't the game's
    next_frame_us_ = 0;
    mode_ = Mode::Running;
}

bool NesApp::menu_loop(const viper_input_t *now, const viper_input_t *previous) {
    auto pressed = [&](uint32_t b) { return viper_button_pressed(now, previous, b) != 0; };
    gfx::ui::Keys keys;
    keys.up = pressed(VIPER_BUTTON_UP);
    keys.down = pressed(VIPER_BUTTON_DOWN);
    keys.left = pressed(VIPER_BUTTON_LEFT);
    keys.right = pressed(VIPER_BUTTON_RIGHT);
    keys.a = pressed(VIPER_BUTTON_A);
    keys.b = pressed(VIPER_BUTTON_B) || pressed(VIPER_BUTTON_X);
    const gfx::ui::Result r = menu_.update(items_, keys);
    if (menu_region_ != region_choice_) {
        // A new region powers the machine on again (the save is kept)
        region_choice_ = menu_region_;
        viper_prefs_set_int("region", region_choice_);
        url_region_ = RegionOverride::AUTO;
        power_off_solo();
        if (!power_on_solo()) {
            return true;
        }
        paused_frame_.assign(kWidth * kHeight, 0);
        detach_display(); // the menu stays up
        viper_log("NES: region %s", kRegionNames[region_choice_]);
    }
    switch (r.what) {
    case gfx::ui::Result::Back:
        close_menu();
        break;
    case gfx::ui::Result::Chosen:
        if (r.item == kResume) {
            close_menu();
        } else if (r.item == kTogether) {
            std::vector<uint8_t>().swap(paused_frame_);
            power_off_solo();
            open_link();
        } else if (r.item == kSave) {
            if (battery_) {
                write_save_if_changed();
                viper_haptic(VIPER_HAPTIC_SHARP_CLICK);
            } else {
                viper_haptic(VIPER_HAPTIC_DOUBLE_CLICK); // the cartridge doesn't save
            }
            close_menu();
        } else if (r.item == kReset) {
            reset_nes();
            viper_log("NES: reset");
            close_menu();
        } else if (r.item == kQuit) {
            viper_app_exit(); // destroy() runs once loop() returns
            return false;
        }
        break;
    default:
        break;
    }
    return true;
}

void NesApp::draw_menu() {
    const int w = static_cast<int>(viper_display_width());
    const int h = static_cast<int>(viper_display_height());
    uint16_t *px = viper_frame_begin();
    if (!px || paused_frame_.empty()) {
        return;
    }
    // The picture stretched to the screen as scan-out shows it, half as bright
    for (int y = 0; y < h; y++) {
        const uint8_t *src = paused_frame_.data() + (y * kHeight / h) * kWidth;
        uint16_t *dst = px + y * w;
        for (int x = 0; x < w; x++) {
            dst[x] = dim(palette_[src[x * kWidth / w]]);
        }
    }
    gfx::Surface s(px, w, h);
    const gfx::ui::Theme t = theme_for(w);
    int text_w = gfx::text_width(*t.font, "PAUSED", t.scale);
    char buf[16];
    for (const auto &item : items_) {
        std::string line = std::string("> ") + item.label;
        if (const char *v = gfx::ui::Menu::value_text(item, buf); *v) {
            line += std::string(" ") + v;
        }
        text_w = std::max(text_w, gfx::text_width(*t.font, line, t.scale));
    }
    const int box_w = std::min(w - 8, text_w + 16 * t.scale);
    const int box_h = gfx::ui::dialog_height(t, &menu_, items_);
    const gfx::Rect r{(w - box_w) / 2, (h - box_h) / 2, box_w, box_h};
    gfx::ui::dialog(s, r, t, "PAUSED", &menu_, items_);
    viper_frame_end(1);
}

// ---- Link play: the lobby ----
//
// Both units must have the same ROM file (the room carries its CRC-32 as the
// content id, so another ROM can't join). The host's region and whether the
// match uses its battery save go in the settings, as lobby rows the host
// changes; both units power on the same machine from them.

void NesApp::open_link() {
    if (!core_) {
        core_ = std::make_unique<NesNetplayCore>(rom_name_, std::span<uint8_t>(rom_, rom_size_));
        logged_core_ = std::make_unique<LoggedCore>(*this, *core_);
        driver_ = std::make_unique<nes_emu::NetplayDriver>(*logged_core_);
        driver_->set_draw_interval(kMatchDrawInterval);
    }
    // The host's region: the URL's (pal=1 / ntsc=1) if any, else the menu's,
    // else what nofrendo would pick from the file name
    const bool pal = url_region_ == RegionOverride::PAL ||
                     (url_region_ == RegionOverride::AUTO &&
                      (region_choice_ == 2 || (region_choice_ == 0 && nes_name_is_pal(rom_name_))));
    const uint8_t region = pal ? NesNetplayCore::kPal : NesNetplayCore::kNtsc;
    // The host's battery save, if it has one: its CRC goes in the settings,
    // so a guest knows what to expect and the driver checks both power on
    // with it
    host_save_ = false;
    save_buf_.assign(2 * NesNetplayCore::kSaveRamSize, 0);
    if (battery_) {
        std::vector<uint8_t> save;
        read_save_file(save);
        if (!save.empty()) {
            std::copy(save.begin(), save.end(), save_buf_.begin());
            host_save_ = true;
        }
    }
    const std::span<const uint8_t> host_save(save_buf_.data(), NesNetplayCore::kSaveRamSize);
    viper_link_config_t c = {};
    c.size = sizeof c;
    c.content_id = core_->content_id();
    c.app_protocol = kLinkProtocol;
    c.min_players = 2;
    c.max_players = 2;
    // The OS's tick is the NTSC frame; a PAL match runs at its own
    // (begin_match()), which every unit works out the same from the settings
    c.tick_us = core_->frame_us(NesNetplayCore::kNtsc);
    c.input_size = 2;
    c.settings_size = kSettingsSize;
    nes_emu::NetplaySettings::for_core(*core_, region,
                                       host_save_ ? host_save : std::span<const uint8_t>{})
        .encode(std::span<uint8_t>(c.settings, nes_emu::NetplaySettings::kEncodedSize));
    c.settings[kSettingUseSave] = host_save_ ? 1 : 0;
    c.setting_count = battery_ ? 2 : 1;
    viper_link_setting_t &r = c.setting_rows[0];
    std::snprintf(r.name, sizeof r.name, "Region");
    std::snprintf(r.labels, sizeof r.labels, "NTSC (60 Hz)|PAL (50 Hz)");
    r.offset = kSettingRegion;
    r.min = NesNetplayCore::kNtsc;
    r.max = NesNetplayCore::kPal;
    if (battery_) {
        viper_link_setting_t &s = c.setting_rows[1];
        std::snprintf(s.name, sizeof s.name, "Battery save");
        std::snprintf(s.labels, sizeof s.labels, "Starts empty|The host's");
        s.offset = kSettingUseSave;
        s.min = 0;
        s.max = 1;
    }
    if (viper_link_open(&c) != VIPER_LINK_OK) {
        viper_log("Netplay: couldn't open link play");
        leave_link();
        return;
    }
    link_open_ = true;
    if (indexed_) {
        detach_display();
    }
    viper_app_handle_back(0); // the lobby's while it's up
    viper_log("Netplay: %s is %08x%s", rom_name_.c_str(), static_cast<unsigned>(c.content_id),
              battery_ ? (host_save_ ? ", battery save" : ", battery cart, no save") : "");
    mode_ = Mode::Lobby;
}

uint32_t NesApp::lobby_loop(const viper_input_t *now, const viper_input_t *previous) {
    switch (viper_link_lobby(now, previous)) {
    case VIPER_LINK_LOBBY_PLAYING:
        begin_match();
        return 1;
    case VIPER_LINK_LOBBY_SHOWN:
        return 16;
    case VIPER_LINK_LOBBY_EXIT:
    default: // B on the lobby's first page, or link play isn't open
        leave_link();
        return 16;
    }
}

std::string NesApp::player_name(uint8_t slot) const {
    viper_link_status_t st = {};
    st.size = sizeof st;
    if (viper_link_status(&st) == VIPER_LINK_OK) {
        for (int i = 0; i < st.player_count; i++) {
            if (st.players[i].slot == slot && st.players[i].name[0]) {
                return st.players[i].name;
            }
        }
    }
    return "The other player";
}

void NesApp::begin_match() {
    start_ = {};
    start_.size = sizeof start_;
    nes_emu::NetplaySettings s;
    if (viper_link_start(&start_) != VIPER_LINK_OK || start_.settings_size < kSettingsSize ||
        !nes_emu::NetplaySettings::decode(
            std::span<const uint8_t>(start_.settings, start_.settings_size), s)) {
        viper_log("Netplay: couldn't start the match");
        end_match("The match couldn't start.");
        return;
    }
    local_slot_ = start_.local_slot;
    opponent_ = player_name(local_slot_ == 0 ? 1 : 0);
    room_end_reason_ = VIPER_LINK_REASON_NONE;
    left_slot_ = VIPER_LINK_NO_SLOT;
    leave_asking_ = false;
    overlay_.clear();
    // The settings the driver checks: without the host's save (its row off,
    // or none), the match starts with battery RAM zeroed, so no CRC
    settings_.assign(start_.settings, start_.settings + nes_emu::NetplaySettings::kEncodedSize);
    use_save_ = start_.settings[kSettingUseSave] != 0 && s.save_ram_crc != 0;
    if (!use_save_) {
        s.save_ram_crc = 0;
        s.encode(settings_);
    }
    if (!use_save_) {
        start_driver(start_.start_us);
        return;
    }
    // The host's battery save first, then both start at the time the host
    // picks once the guest has it
    sent_ = 0;
    received_ = 0;
    save_ok_ = false;
    answered_ = false;
    transfer_start_us_ = viper_time_us();
    mode_ = Mode::SaveTransfer;
    viper_log("Netplay: %s the battery save", local_slot_ == 0 ? "sending" : "receiving");
}

void NesApp::poll_link() {
    viper_link_event_t e = {};
    e.size = sizeof e;
    while (viper_link_poll(&e) == 1) {
        if (e.type == VIPER_LINK_EVENT_ENDED) {
            room_end_reason_ = e.reason;
        } else if (e.type == VIPER_LINK_EVENT_PLAYER_LEFT) {
            left_slot_ = e.slot;
        } else if (e.type == VIPER_LINK_EVENT_MESSAGE && mode_ == Mode::SaveTransfer) {
            const uint8_t *b = e.body;
            const size_t n = e.body_size;
            const size_t size = NesNetplayCore::kSaveRamSize;
            if (e.message_type == kMsgSaveChunk && local_slot_ != 0 && n >= 2) {
                const size_t at = get16(b);
                if (at < size && n - 2 <= size - at) {
                    std::memcpy(save_buf_.data() + size + at, b + 2, n - 2);
                    received_ += n - 2;
                }
            } else if (e.message_type == kMsgSaveGot && local_slot_ == 0 && n >= 1) {
                answered_ = true;
                save_ok_ = b[0] == 1;
            } else if (e.message_type == kMsgGo && local_slot_ != 0 && n >= 8) {
                start_driver(static_cast<int64_t>(get64(b)));
            }
        }
        e = {};
        e.size = sizeof e;
    }
}

uint32_t NesApp::transfer_loop(const viper_input_t *now, const viper_input_t *previous) {
    poll_link();
    if (mode_ != Mode::SaveTransfer) {
        return 1; // the go arrived: the match is on
    }
    if (room_end_reason_ != VIPER_LINK_REASON_NONE || left_slot_ != VIPER_LINK_NO_SLOT) {
        end_match(opponent_ + "\nleft the match.");
        return 16;
    }
    if (viper_button_pressed(now, previous, VIPER_BUTTON_B)) {
        viper_log("Netplay: ended at frame 0: left here");
        back_to_lobby();
        return 16;
    }
    const size_t size = NesNetplayCore::kSaveRamSize;
    const uint8_t other = local_slot_ == 0 ? 1 : 0;
    std::string text;
    if (local_slot_ == 0) {
        // Host: the pieces, as many as the link takes (8 waiting at most)
        while (sent_ < size) {
            uint8_t body[VIPER_LINK_MAX_MESSAGE];
            const size_t n = std::min(kChunk, size - sent_);
            put16(body, static_cast<uint16_t>(sent_));
            std::memcpy(body + 2, save_buf_.data() + sent_, n);
            if (viper_link_send(other, VIPER_LINK_RELIABLE, kMsgSaveChunk, body, n + 2) !=
                VIPER_LINK_OK) {
                break;
            }
            sent_ += n;
        }
        if (answered_) {
            if (!save_ok_) {
                viper_log("Netplay: battery save not sent: it didn't arrive whole");
                end_match("The save didn't arrive.");
                return 16;
            }
            viper_log("Netplay: battery save sent in %u ms",
                      static_cast<unsigned>((viper_time_us() - transfer_start_us_) / 1000));
            uint8_t body[8];
            const int64_t start_us = viper_link_now_us() + kGoLeadUs;
            put64(body, static_cast<uint64_t>(start_us));
            if (viper_link_send(other, VIPER_LINK_RELIABLE, kMsgGo, body, sizeof body) !=
                VIPER_LINK_OK) {
                end_match("Lost the connection to\n" + opponent_ + ".");
                return 16;
            }
            start_driver(start_us);
            return 1;
        }
        text =
            "Sending the save to\n" + opponent_ + "... " + std::to_string(sent_ * 100 / size) + "%";
    } else {
        if (received_ >= size && !answered_) {
            nes_emu::NetplaySettings s;
            nes_emu::NetplaySettings::decode(settings_, s);
            const std::span<const uint8_t> got(save_buf_.data() + size, size);
            const uint32_t crc = nes_emu::crc32(got);
            save_ok_ = crc == s.save_ram_crc;
            const uint8_t ok = save_ok_ ? 1 : 0;
            if (viper_link_send(other, VIPER_LINK_RELIABLE, kMsgSaveGot, &ok, 1) == VIPER_LINK_OK) {
                answered_ = true;
                viper_log("Netplay: received the host's battery save (crc %08x) in %u ms",
                          static_cast<unsigned>(crc),
                          static_cast<unsigned>((viper_time_us() - transfer_start_us_) / 1000));
            }
        }
        text = "Receiving " + opponent_ + "'s save... " +
               std::to_string(std::min(received_, size) * 100 / size) + "%";
    }
    draw_message(text + "\nB: Leave", VIPER_RGB565(0xff, 0xff, 0xff));
    return 16;
}

void NesApp::start_driver(int64_t start_us) {
    nes_emu::NetplaySettings s;
    nes_emu::NetplaySettings::decode(settings_, s);
    // Every unit works these out the same from the start: the time frame 0
    // is due (the host's go, after a save), and the tick, which is the
    // region's frame
    game::SyncStart sync = viper_link::sync_start(start_);
    sync.start_us = start_us;
    sync.tick_us = core_->frame_us(s.region);
    port_ = std::make_unique<viper_link::SyncPort>(driver_->sync());
    // Save RAM: the host plays its own file's bytes, a guest what the host
    // sent; empty (zeroed) without. In memory only: a match never writes
    // battery RAM anywhere.
    std::span<const uint8_t> save_ram;
    if (use_save_) {
        save_ram = std::span<const uint8_t>(
            save_buf_.data() + (local_slot_ == 0 ? 0 : NesNetplayCore::kSaveRamSize),
            NesNetplayCore::kSaveRamSize);
    }
    // (packets left from an earlier match are told apart by its match id)
    port_->pump();
    const nes_emu::NetplayRefusal refusal = driver_->start(*port_, sync, settings_, save_ram);
    if (refusal != nes_emu::NetplayRefusal::None) {
        viper_log("Netplay: refused: %s", nes_emu::to_string(refusal));
        port_.reset();
        end_match(std::string("The match couldn't start:\n") + nes_emu::to_string(refusal));
        return;
    }
    // The match log: the same lines on every unit (but the slot)
    viper_log("Netplay: match %08x as slot %u, seed %u, input delay %u, region %s, content %08x, "
              "save %08x",
              static_cast<unsigned>(driver_->sync().params().match_id()),
              static_cast<unsigned>(local_slot_), static_cast<unsigned>(sync.seed),
              static_cast<unsigned>(sync.input_delay),
              s.region == NesNetplayCore::kPal ? "PAL" : "NTSC",
              static_cast<unsigned>(s.content_id), static_cast<unsigned>(s.save_ram_crc));
    nes_set_overlay(&NesApp::draw_overlay, this);
    overlay_ = driver_->local_controller() == 0 ? "Player 1" : "Player 2";
    viper_app_handle_back(1); // B is the NES B
    ignored_ = ~0u;
    mode_ = Mode::Match;
}

uint32_t NesApp::match_loop(const viper_input_t *now, const viper_input_t *previous) {
    using nes_emu::NetplayStatus;
    poll_link();
    // Select asks to leave; A leaves, B stays. The match keeps running
    // meanwhile (the other unit is waiting on this one's pads), with this
    // unit's pad released.
    if (leave_asking_) {
        if (viper_button_pressed(now, previous, VIPER_BUTTON_A)) {
            viper_log("Netplay: ended at frame %u: left here",
                      static_cast<unsigned>(driver_->next_frame()));
            back_to_lobby();
            return 16;
        }
        if (viper_button_pressed(now, previous, VIPER_BUTTON_B)) {
            leave_asking_ = false;
            ignored_ = ~0u;
        }
    } else if (viper_button_pressed(now, previous, VIPER_BUTTON_SELECT) &&
               !(now->buttons & VIPER_BUTTON_START)) {
        leave_asking_ = true;
    }
    const uint16_t pad = leave_asking_ ? 0 : core_->pad_bits(buttons_ & ~ignored_);
    port_->pump();
    const nes_emu::NetplayFrame &f = driver_->step(pad);
    if (f.over()) {
        std::string text;
        switch (f.status) {
        case NetplayStatus::Desynced:
            text = "Out of sync at frame " + std::to_string(f.desync_frame) +
                   ".\nThe match was stopped.";
            break;
        case NetplayStatus::PeerLeft:
            text = opponent_ + "\nleft the match."; // or went silent for 3 s
            break;
        case NetplayStatus::HostLost:
            text = room_end_reason_ == VIPER_LINK_REASON_HOST_LEFT
                       ? opponent_ + "\nleft the match."
                       : "Lost the connection to\n" + opponent_ + ".";
            break;
        default:
            text = "The match ended.";
            break;
        }
        end_match(text);
        return 16;
    }
    std::string text;
    if (leave_asking_) {
        text = "Leave the match?\nA: Leave    B: Stay";
    } else if (f.status == NetplayStatus::Lagging) {
        text = "Waiting for " + opponent_ + "...";
    } else if (f.status == NetplayStatus::Starting) {
        text = driver_->local_controller() == 0 ? "Player 1" : "Player 2";
    }
    const bool changed = text != overlay_;
    overlay_ = std::move(text);
    if (changed && !f.drew) {
        nes_present(); // nothing new was drawn: show the overlay on the last picture
    }
    return std::clamp<uint32_t>(f.interval_ms(), 1, 50);
}

void NesApp::end_match(const std::string &text) {
    std::string why = text;
    std::replace(why.begin(), why.end(), '\n', ' ');
    viper_log("Netplay: ended at frame %u: %s",
              static_cast<unsigned>(driver_ ? driver_->next_frame() : 0), why.c_str());
    // Tell the other unit now: one that finds a desync stops without a word
    if (driver_ && port_) {
        driver_->stop();
    }
    port_.reset();
    nes_set_overlay(nullptr, nullptr);
    if (core_) {
        core_->power_off();
    }
    detach_display();
    message_ = text + "\nA: OK";
    end_shown_us_ = viper_time_us();
    viper_app_handle_back(1); // B is the end screen's
    mode_ = Mode::MatchOver;
    draw_message(message_, VIPER_RGB565(0xff, 0xff, 0xff));
}

void NesApp::back_to_lobby() {
    // Out of the match and its room, back to the lobby's first page
    if (driver_ && port_) {
        driver_->stop(); // the other unit hears at once
    }
    port_.reset();
    nes_set_overlay(nullptr, nullptr);
    overlay_.clear();
    leave_asking_ = false;
    if (core_) {
        core_->power_off();
    }
    detach_display();
    if (link_open_) {
        viper_link_close();
        link_open_ = false;
    }
    open_link();
}

void NesApp::leave_link() {
    port_.reset();
    if (link_open_) {
        viper_link_close();
        link_open_ = false;
    }
    if (core_) {
        core_->power_off();
    }
    if (link_launch_) {
        viper_app_exit(); // opened for link play: B in the lobby goes home
        return;
    }
    // Back to the game as the player left it: power on again with their save
    if (power_on_solo()) {
        ignored_ = ~0u;
        mode_ = Mode::Running;
    }
}

// A box in the middle of the picture with the overlay's lines, in the NES's
// own palette (the picture is palette indexes)
void NesApp::draw_overlay(uint8_t *pixels, int width, int height, void *ctx) {
    const auto &text = static_cast<NesApp *>(ctx)->overlay_;
    if (text.empty() || !pixels) {
        return;
    }
    std::vector<std::string> lines(1);
    for (char c : text) {
        if (c == '\n') {
            lines.emplace_back();
        } else {
            lines.back() += c;
        }
    }
    const gfx::Font &font = gfx::kFontUnscii8; // has lower case
    constexpr int kLineH = 11, kPad = 6;
    auto width_of = [&](const std::string &l) {
        int w = 0;
        for (char c : l) {
            w += gfx::advance(font, c);
        }
        return w;
    };
    int text_w = 0;
    for (const auto &l : lines) {
        text_w = std::max(text_w, width_of(l));
    }
    const int box_w = std::min(width, text_w + 2 * kPad);
    const int box_h = std::min(height, static_cast<int>(lines.size()) * kLineH + 2 * kPad - 3);
    const int x0 = (width - box_w) / 2, y0 = (height - box_h) / 2;
    for (int y = y0; y < y0 + box_h; ++y) {
        uint8_t *row = pixels + y * width;
        const bool edge_row = y == y0 || y == y0 + box_h - 1;
        for (int x = x0; x < x0 + box_w; ++x) {
            row[x] = (edge_row || x == x0 || x == x0 + box_w - 1) ? kWhite : kBlack;
        }
    }
    for (size_t i = 0; i < lines.size(); ++i) {
        const int w = width_of(lines[i]);
        const int ty = y0 + kPad + static_cast<int>(i) * kLineH;
        // The last line of a question is the buttons: dimmer
        const uint8_t color =
            (i > 0 && i + 1 == lines.size() && lines[i].find(':') != std::string::npos) ? kGrey
                                                                                        : kWhite;
        gfx::text_pixels(font, lines[i], (width - w) / 2, ty, [&](int x, int y) {
            if (x >= 0 && y >= 0 && x < width && y < height) {
                pixels[y * width + x] = color;
            }
        });
    }
}

void create(void *) {
    // Globals outlive a run in the simulator: start from nothing
    g_app = new NesApp();
    g_app->create();
}

void destroy() {
    if (g_app) {
        g_app->destroy();
        delete g_app;
        g_app = nullptr;
    }
}

uint32_t loop(const viper_input_t *now, const viper_input_t *previous) {
    return g_app ? g_app->loop(now, previous) : 16;
}

const viper_app_t kApp = {
    .magic = VIPER_APP_MAGIC,
    .abi_version = VIPER_APP_ABI_VERSION,
    .render_engine = VIPER_RENDER_VIDEO_BLIT,
    .create = create,
    .resume = nullptr,
    .pause = nullptr,
    .destroy = destroy,
    .loop = loop,
};

} // namespace

VIPER_APP(kApp)

#ifdef VIPER_APP_STATIC_NAME
// What the simulator's boot tests look at (tests/test_nes_boot.cpp). The
// simulator links apps into one program, so these are plain functions.
// mode: -1 not running, else the Mode (0 error, 1 running, 2 paused, 3
// lobby, 4 save transfer, 5 match, 6 match over).
extern "C" int viper_sim_nes_mode(void) { return g_app ? static_cast<int>(g_app->mode()) : -1; }
extern "C" const char *viper_sim_nes_message(void) { return g_app ? g_app->message().c_str() : ""; }
extern "C" uint32_t viper_sim_nes_frames(void) { return g_app ? g_app->frames() : 0; }
extern "C" uint32_t viper_sim_nes_presented(void) { return g_app ? g_app->presented() : 0; }
extern "C" bool viper_sim_nes_pal(void) { return g_app && g_app->pal(); }
extern "C" uint32_t viper_sim_nes_saves_written(void) { return g_app ? g_app->saves_written() : 0; }
extern "C" uint32_t viper_sim_nes_match_frames(void) { return g_app ? g_app->match_frames() : 0; }
#endif
