// The Game Boy app: runs gnuboy (gameboy.hpp) as an ELF app. See ../README.md.
//
// `gbc://<rom>` plays a .gb or .gbc cartridge: the firmware looks a bare name
// up in the roms/ folders and hands the app the path as its first argument.
// The home screen icon (`gbc://` with no ROM) opens the ROM picker. `link=1`
// (START in the ROM picker, "Play together") plugs a link cable into another
// unit: the OS's lobby, then each unit plays its own game with the serial
// port carried over link play (gbc::LinkCable over viper_link.h).
//
// The pad maps one to one (A, B, Select, Start, the D-pad); B is the game's,
// and holding Select closes the app, as everywhere. For original Game Boy
// games L and R step through palettes, and a direction (with A or B) pressed
// in the game's first two seconds picks the one the Game Boy Color would.
//
// The core draws palette indexes into the frame, which
// viper_frame_set_indexed() has the display stretch to the screen. The sound
// (32768 Hz stereo) goes to the firmware's audio stream, which resamples it
// and paces it. Battery RAM is kept in `<rom>.sav` beside the ROM.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

#include "gameboy.hpp"
#include "gb_link_cable.hpp"
#include "gbc_emu_host.hpp"
#include "gfx/font.hpp"
#include "gfx/font_unscii8.hpp"
#include "gfx/surface.hpp"
#include "gfx/ui.hpp"
#include "viper_app.h"
#include "viper_link.h"

namespace {

// The most frames skipped for each one drawn
constexpr uint32_t kMaxFrameSkip = 3;
// The palette chosen last time, for original Game Boy games
constexpr const char *kPaletteKey = "palette";
// Write the save once the game has left battery RAM alone this long (about
// 2 s), and at most this long (about 10 s) after the first unsaved change
// (LSDj writes its working song there on every edit)
constexpr uint32_t kSaveSettleFrames = 120;
constexpr uint32_t kMaxSaveDelayFrames = 600;
// How long after power-on a held direction picks a palette, and how long the
// new palette's name shows
constexpr uint32_t kChordFrames = 120;
constexpr int kPaletteNameFrames = 90;

// Link play: rooms are this app's (the OS takes the app id from the bundle
// id), and take any game (content id 0): a cable joins two Game Boys whatever
// is in them, so Pokémon Red can trade with Blue. 4: the cable over
// viper_link.h (the built-in app's were 1 to 3, with the cable's messages as
// the firmware's reserved type 0xE2).
constexpr uint16_t kLinkProtocol = 4;
// The cable's messages (gbc::LinkCable, 3 bytes), reliable, to the other unit
constexpr uint8_t kMsgCable = 1;
// Frames between "GbcLink:" stats lines in the log
constexpr uint32_t kStatsEvery = 60;
// How long "<name> unplugged the cable" stays over the game
constexpr uint32_t kUnpluggedFrames = 180;
// Bytes were crossing and stopped this many frames ago: the trace goes to the log
constexpr int kStallFrames = 60;

enum class Mode { Error, Running, Lobby, Linked };

// The messages' look: the system theme, twice the size on screens wide enough
gfx::ui::Theme theme_for(int screen_width) {
    gfx::ui::Theme t = gfx::ui::kSystemTheme;
    t.scale = screen_width >= 300 ? 2 : 1;
    return t;
}

int64_t cable_clock() { return static_cast<int64_t>(viper_time_us()); }

gbc_emu::Pad pad_from(uint32_t b) {
    gbc_emu::Pad p;
    p.up = b & VIPER_BUTTON_UP;
    p.down = b & VIPER_BUTTON_DOWN;
    p.left = b & VIPER_BUTTON_LEFT;
    p.right = b & VIPER_BUTTON_RIGHT;
    p.a = b & VIPER_BUTTON_A;
    p.b = b & VIPER_BUTTON_B;
    p.start = b & VIPER_BUTTON_START;
    p.select = b & VIPER_BUTTON_SELECT;
    return p;
}

class GbcApp : public gbc_emu::Host {
  public:
    void create();
    void destroy();
    uint32_t loop(const viper_input_t *now, const viper_input_t *previous);

    // For the simulator's tests
    Mode mode() const { return mode_; }
    const std::string &message() const { return message_; }
    uint32_t frames() const { return frames_; }
    uint32_t presented() const { return presented_; }
    const std::string &save_path() const { return save_path_; }
    uint32_t saves_written() const { return saves_written_; }
    const gbc::LinkCable *cable() const { return cable_.get(); }
    const std::string &overlay() const { return overlay_; }

    // gbc_emu::Host
    uint8_t *begin_frame() override;
    void end_frame(const uint16_t *palette) override;
    gbc_emu::Pad pad() override { return pad_from(buttons_ & ~ignored_); }
    void open_audio(uint32_t rate) override;
    void play_frame_audio(const int16_t *stereo, size_t frames) override;
    void close_audio() override;

  private:
    bool read_rom(const char *path);
    bool power_on();
    void power_off();
    void attach_display();
    void detach_display();
    uint32_t run_frames(bool linked);
    void run_frame();
    void adjust_frame_skip(uint32_t frame_us, bool drawn);
    void log_timing(uint32_t frame_us, bool drawn);
    void show_error(const std::string &text);
    void draw_message(const std::string &text, uint16_t color);

    // Battery saves, single player and linked alike (each unit keeps its
    // own, as two Game Boys on a cable do)
    void load_save();
    void flush_save(bool force);

    // Palettes
    void update_palette(const viper_input_t *now, const viper_input_t *previous);
    void choose_palette(int index);
    void draw_overlay(uint8_t *pixels, int width, int height) const;
    void draw_palette_name(uint8_t *pixels, int width, int height) const;
    void draw_link_note(uint8_t *pixels, int width, int height) const;

    // Link play
    void open_link();
    uint32_t lobby_loop(const viper_input_t *now, const viper_input_t *previous);
    void begin_linked();
    /// Receive now (the cable pumps it while it waits on the other unit, as
    /// well as once a frame): the cable's messages go to it, the other unit
    /// leaving is noted for linked_events()
    void pump(bool update);
    void linked_events();
    void unplugged(const std::string &why);
    void send_cable(std::span<const uint8_t> msg);
    void log_stats() const;
    void dump_trace_if_new();
    void dump_trace(const char *why);
    std::string player_name(uint8_t slot) const;

    Mode mode_ = Mode::Error;
    std::string message_;
    std::string rom_path_;
    std::string rom_name_; // the file's name
    uint8_t *rom_ = nullptr;
    size_t rom_size_ = 0;
    bool rom_in_scratch_ = false; // else malloc()ed
    bool link_launch_ = false;    // link=1
    bool on_ = false;             // the core is powered on

    // The display
    bool indexed_ = false; // viper_frame_set_indexed() is on
    uint16_t shown_palette_[256] = {};
    bool palette_set_ = false;
    bool sound_ = false;

    // Input
    uint32_t buttons_ = 0;
    uint32_t ignored_ = 0; // held since the game opened

    // Pacing and frame skip
    uint32_t frames_ = 0;    // since power-on
    uint32_t presented_ = 0; // drawn
    uint64_t next_frame_us_ = 0;
    uint32_t frame_skip_ = 1;
    uint32_t skipped_ = 0;
    bool draw_this_ = false;
    uint32_t drawn_us_ = 0;
    uint32_t skipped_us_ = 0;
    uint32_t frames_until_skip_check_ = 0;
    struct Timing {
        uint32_t frames = 0, drawn = 0;
        uint64_t drawn_us = 0, skipped_us = 0;
        uint32_t slowest_us = 0;
        uint64_t first_us = 0;
    } timing_;

    // Saves
    std::string save_path_;
    bool save_pending_ = false;
    bool save_failed_ = false; // stop retrying a save that can't be written
    uint32_t frames_since_save_change_ = 0;
    uint32_t frames_since_first_change_ = 0;
    uint32_t saves_written_ = 0;

    // Palettes
    int saved_palette_ = 0;
    int palette_name_frames_ = 0;

    // Link play
    bool link_open_ = false;
    std::unique_ptr<gbc::LinkCable> cable_;
    uint8_t peer_ = VIPER_LINK_NO_SLOT;
    std::string peer_name_;
    std::string unplug_why_; // the other unit left (pump()): unplug next frame
    uint32_t send_failures_ = 0;
    uint32_t anomalies_dumped_ = 0;
    uint32_t transfers_seen_ = 0;
    int frames_since_transfer_ = 0;
    bool stall_dumped_ = true;
    uint32_t overlay_until_ = 0;
    std::string overlay_;
};

GbcApp *g_app = nullptr;

// ---- gbc_emu::Host on viper_app.h ----

void GbcApp::attach_display() {
    if (!palette_set_) {
        // Black until the first frame brings its colors
        std::fill(std::begin(shown_palette_), std::end(shown_palette_), 0);
    }
    viper_frame_set_indexed(kGameboyWidth, kGameboyHeight, shown_palette_);
    // Every drawn frame writes every pixel, so the display can send one buffer
    // while the next frame goes in the other, instead of a copy each frame
    viper_frame_set_swap(1);
    indexed_ = true;
}

// Back to the plain RGB565 framebuffer (messages, the OS's lobby, which
// draws RGB565 into the frame and would overflow an indexed one)
void GbcApp::detach_display() {
    if (indexed_) {
        viper_frame_set_swap(0);
        viper_frame_set_indexed(0, 0, nullptr);
        indexed_ = false;
    }
}

uint8_t *GbcApp::begin_frame() {
    if (!indexed_ || !draw_this_) {
        return nullptr;
    }
    return reinterpret_cast<uint8_t *>(viper_frame_begin());
}

void GbcApp::end_frame(const uint16_t *palette) {
    if (!palette_set_ || std::memcmp(palette, shown_palette_, sizeof shown_palette_) != 0) {
        std::memcpy(shown_palette_, palette, sizeof shown_palette_);
        palette_set_ = true;
        viper_frame_set_indexed(kGameboyWidth, kGameboyHeight, shown_palette_);
    }
    viper_frame_end(1);
    presented_++;
}

void GbcApp::open_audio(uint32_t rate) { sound_ = viper_audio_stream_open(rate, 2); }

void GbcApp::play_frame_audio(const int16_t *stereo, size_t frames) {
    if (sound_ && frames) {
        viper_audio_stream_frame(stereo, static_cast<uint32_t>(frames));
    }
}

void GbcApp::close_audio() {
    if (sound_) {
        viper_audio_stream_close();
        sound_ = false;
    }
}

// ---- The app ----

void GbcApp::create() {
    gbc_emu::set_host(this);
    const char *rom = viper_app_arg(0);
    if (!rom || !*rom) {
        show_error("No ROM given.\nOpen a .gb or .gbc file\nfrom the ROM picker or Files.");
        return;
    }
    for (int i = 1; i < viper_app_argc(); i++) {
        if (std::string_view(viper_app_arg(i)) == "link=1") {
            link_launch_ = true; // Play together
        }
    }
    if (viper_display_width() < kGameboyWidth || viper_display_height() < kGameboyHeight) {
        show_error("This screen is smaller\nthan the Game Boy's\n(160 x 144).");
        return;
    }
    if (!read_rom(rom)) {
        return;
    }
    ignored_ = ~0u;
    if (link_launch_) {
        open_link();
        return;
    }
    if (power_on()) {
        mode_ = Mode::Running;
    }
}

bool GbcApp::read_rom(const char *path) {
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
    constexpr long kMaxRom = 8 * 1024 * 1024; // MBC5's most
    if (size < 0x150 || size > kMaxRom) {
        std::fclose(f);
        show_error(size < 0x150 ? "Couldn't read\n" + rom_name_
                                : rom_name_ + ":\ntoo big for a Game Boy ROM");
        return false;
    }
    // gnuboy reads whole 16 KB banks: round the buffer up to one
    const size_t buffer_size = (static_cast<size_t>(size) + 0x3FFF) & ~static_cast<size_t>(0x3FFF);
    size_t scratch_size = 0;
    uint8_t *scratch = static_cast<uint8_t *>(viper_memory_scratch(&scratch_size));
    if (scratch && buffer_size <= scratch_size) {
        rom_ = scratch;
        rom_in_scratch_ = true;
    } else {
        rom_ = static_cast<uint8_t *>(std::malloc(buffer_size));
        rom_in_scratch_ = false;
    }
    if (!rom_) {
        std::fclose(f);
        show_error(rom_name_ + ":\nnot enough memory\nfor a ROM this big");
        return false;
    }
    std::memset(rom_ + size, 0xFF, buffer_size - static_cast<size_t>(size));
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

bool GbcApp::power_on() {
    int32_t palette = 0;
    viper_prefs_get_int(kPaletteKey, &palette);
    saved_palette_ = palette;
    set_gameboy_palette(saved_palette_);
    palette_set_ = false;
    attach_display();
    if (!init_gameboy(rom_, rom_size_)) {
        show_error(rom_name_ + ":\nnot enough memory\nto run it");
        return false;
    }
    on_ = true;
    frames_ = 0;
    next_frame_us_ = 0;
    skipped_ = frame_skip_; // draw the first frame
    set_gameboy_frame_overlay(
        [this](uint8_t *pixels, int width, int height) { draw_overlay(pixels, width, height); });
    load_save();
    viper_app_handle_back(1); // B is the Game Boy's
    viper_log("GBC: playing %s, %u bytes, %s%s%s", rom_path_.c_str(),
              static_cast<unsigned>(rom_size_), gameboy_is_color_game() ? "color" : "original",
              save_path_.empty() ? "" : ", battery save ", save_path_.c_str());
    return true;
}

void GbcApp::power_off() {
    if (!on_) {
        return;
    }
    flush_save(true);
    if (get_gameboy_palette() != saved_palette_) {
        viper_prefs_set_int(kPaletteKey, get_gameboy_palette());
        saved_palette_ = get_gameboy_palette();
    }
    viper_log("GBC: ran %u frames, drew %u", static_cast<unsigned>(frames_),
              static_cast<unsigned>(presented_));
    deinit_gameboy(); // drops the frame overlay
    on_ = false;
    detach_display();
}

void GbcApp::destroy() {
    if (cable_) {
        log_stats();
    }
    set_gameboy_link_cable(nullptr);
    cable_.reset();
    if (link_open_) {
        viper_link_close();
        link_open_ = false;
    }
    power_off();
    close_audio();
    if (rom_ && !rom_in_scratch_) {
        std::free(rom_);
    }
    rom_ = nullptr;
    gbc_emu::set_host(nullptr);
}

uint32_t GbcApp::loop(const viper_input_t *now, const viper_input_t *previous) {
    buttons_ = now->buttons;
    ignored_ &= buttons_; // released buttons count again
    switch (mode_) {
    case Mode::Error:
        draw_message(message_, VIPER_RGB565(0xff, 0x60, 0x60));
        return 100; // B closes the app
    case Mode::Lobby:
        return lobby_loop(now, previous);
    case Mode::Linked:
        linked_events();
        update_palette(now, previous);
        return run_frames(true);
    case Mode::Running:
        update_palette(now, previous);
        return run_frames(false);
    }
    return 16;
}

// Frames paced by the clock, at most two a loop to catch up
uint32_t GbcApp::run_frames(bool linked) {
    uint64_t t = viper_time_us();
    if (next_frame_us_ == 0 || t > next_frame_us_ + 4 * kGameboyFrameUs) {
        next_frame_us_ = t;
    }
    for (int i = 0; i < 2 && t >= next_frame_us_; i++) {
        if (linked && cable_) {
            cable_->pace_frame(); // no faster than the other side mid-exchange
        }
        run_frame();
        next_frame_us_ += kGameboyFrameUs;
        if (linked) {
            dump_trace_if_new();
            if (frames_ % kStatsEvery == 0) {
                log_stats();
            }
        }
        t = viper_time_us();
    }
    const uint32_t wait_us = next_frame_us_ > t ? static_cast<uint32_t>(next_frame_us_ - t) : 0;
    return std::clamp<uint32_t>(wait_us / 1000, 1, 16);
}

void GbcApp::run_frame() {
    const uint64_t start_us = viper_time_us();
    draw_this_ = skipped_ >= frame_skip_;
    const uint32_t before = presented_;
    run_gameboy_rom();
    const bool drawn = presented_ != before;
    skipped_ = drawn ? 0 : skipped_ + 1;
    frames_++;
    if (palette_name_frames_ > 0) {
        palette_name_frames_--;
    }
    flush_save(false);
    const uint32_t frame_us = static_cast<uint32_t>(viper_time_us() - start_us);
    adjust_frame_skip(frame_us, drawn);
    log_timing(frame_us, drawn);
}

// Skip drawing as many frames as it takes for the frames between two drawn
// ones to fit their time, from how long drawn and skipped frames take
void GbcApp::adjust_frame_skip(uint32_t frame_us, bool drawn) {
    uint32_t &average = drawn ? drawn_us_ : skipped_us_;
    average = average ? (average * 7 + frame_us) / 8 : frame_us;
    if (++frames_until_skip_check_ < 60 || !drawn_us_ || !skipped_us_) {
        return;
    }
    frames_until_skip_check_ = 0;
    auto predicted = [&](uint32_t skip) { return (drawn_us_ + skip * skipped_us_) / (skip + 1); };
    const uint32_t budget = kGameboyFrameUs * 19 / 20;
    uint32_t skip = 0;
    while (skip < kMaxFrameSkip && predicted(skip) > budget) {
        skip++;
    }
    // Skip more only when the current setting is clearly over
    if (skip == frame_skip_ ||
        (skip > frame_skip_ && predicted(frame_skip_) <= budget + kGameboyFrameUs / 20)) {
        return;
    }
    frame_skip_ = skip;
    viper_log("GBC: frame skip %u (drawn frames take %u us, skipped %u us)",
              static_cast<unsigned>(frame_skip_), static_cast<unsigned>(drawn_us_),
              static_cast<unsigned>(skipped_us_));
}

void GbcApp::log_timing(uint32_t frame_us, bool drawn) {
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
    viper_log("GBC: %u.%u fps; %u us a drawn frame (%u of %u), %u us a skipped one; slowest %u "
              "us; frame skip %u; sound stretched %u%%",
              fps10 / 10, fps10 % 10,
              static_cast<unsigned>(t.drawn ? static_cast<uint32_t>(t.drawn_us) / t.drawn : 0),
              static_cast<unsigned>(t.drawn), static_cast<unsigned>(t.frames),
              static_cast<unsigned>(skipped ? static_cast<uint32_t>(t.skipped_us) / skipped : 0),
              static_cast<unsigned>(t.slowest_us), static_cast<unsigned>(frame_skip_),
              static_cast<unsigned>(viper_audio_stream_stretch() * 100.0f + 0.5f));
    t = {};
}

void GbcApp::show_error(const std::string &text) {
    viper_log("GBC: %s", text.c_str());
    message_ = text;
    mode_ = Mode::Error;
    viper_app_handle_back(0); // B goes home
}

void GbcApp::draw_message(const std::string &text, uint16_t color) {
    detach_display();
    const int w = static_cast<int>(viper_display_width());
    const int h = static_cast<int>(viper_display_height());
    uint16_t *px = viper_frame_begin();
    if (!px) {
        return;
    }
    gfx::Surface s(px, w, h);
    s.fill(s.bounds(), 0);
    gfx::ui::Theme t = theme_for(w);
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

// ---- Battery saves ----

void GbcApp::load_save() {
    save_path_.clear();
    save_pending_ = false;
    save_failed_ = false;
    frames_since_save_change_ = frames_since_first_change_ = 0;
    if (get_gameboy_battery_ram().empty()) {
        return; // no battery on this cartridge
    }
    const size_t dot = rom_path_.rfind('.');
    const size_t slash = rom_path_.rfind('/');
    save_path_ = (dot != std::string::npos && (slash == std::string::npos || dot > slash)
                      ? rom_path_.substr(0, dot)
                      : rom_path_) +
                 ".sav";
    FILE *f = std::fopen(save_path_.c_str(), "rb");
    if (!f) {
        return;
    }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    // A save may carry clock data on the end (load_gameboy_battery_ram() cuts it)
    if (size > 0 && size <= 256 * 1024) {
        std::vector<uint8_t> save(static_cast<size_t>(size));
        if (std::fread(save.data(), 1, save.size(), f) == save.size()) {
            load_gameboy_battery_ram(save);
            viper_log("GBC: loaded save %s (%ld bytes)", save_path_.c_str(), size);
        }
    }
    std::fclose(f);
}

void GbcApp::flush_save(bool force) {
    if (save_path_.empty() || save_failed_ || !on_) {
        return;
    }
    if (take_gameboy_battery_ram_dirty()) {
        save_pending_ = true;
        frames_since_save_change_ = 0;
    }
    if (!save_pending_) {
        return;
    }
    ++frames_since_save_change_;
    ++frames_since_first_change_;
    if (!force && frames_since_save_change_ < kSaveSettleFrames &&
        frames_since_first_change_ < kMaxSaveDelayFrames) {
        return;
    }
    // To <rom>.sav.tmp first, renamed over the save, so a power cut leaves
    // the old save or the new one
    const auto sram = get_gameboy_battery_ram();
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
        saves_written_++;
        viper_log("GBC: wrote save %s", save_path_.c_str());
    } else {
        // e.g. a ROM on read-only littlefs; the game keeps running unsaved
        viper_log("GBC: couldn't write save %s", save_path_.c_str());
        save_failed_ = true;
    }
    save_pending_ = false;
    frames_since_save_change_ = 0;
    frames_since_first_change_ = 0;
}

// ---- Palettes for original Game Boy games ----

void GbcApp::update_palette(const viper_input_t *now, const viper_input_t *previous) {
    if (!on_ || gameboy_is_color_game()) {
        return; // color games choose their own colors
    }
    if (frames_ < kChordFrames) {
        const int chord = gameboy_palette_for_buttons(pad_from(now->buttons & ~ignored_));
        if (chord >= 0 && chord != get_gameboy_palette()) {
            choose_palette(chord);
        }
    }
    if (viper_button_pressed(now, previous, VIPER_BUTTON_L)) {
        choose_palette(get_gameboy_palette() - 1);
    }
    if (viper_button_pressed(now, previous, VIPER_BUTTON_R)) {
        choose_palette(get_gameboy_palette() + 1);
    }
}

void GbcApp::choose_palette(int index) {
    set_gameboy_palette(index);
    palette_name_frames_ = kPaletteNameFrames;
    viper_log("GBC: palette %s", gameboy_palettes()[get_gameboy_palette()].name);
}

void GbcApp::draw_overlay(uint8_t *pixels, int width, int height) const {
    draw_palette_name(pixels, width, height);
    draw_link_note(pixels, width, height);
}

void GbcApp::draw_palette_name(uint8_t *pixels, int width, int height) const {
    if (palette_name_frames_ <= 0) {
        return;
    }
    const GameboyPalette &palette = gameboy_palettes()[get_gameboy_palette()];
    const gfx::Font &font = gfx::kFontUnscii8;
    std::string label = palette.name;
    if (palette.buttons) {
        std::string with_buttons = label + " (" + palette.buttons + ")";
        if (gfx::text_width(font, with_buttons) <= width - 4) {
            label = std::move(with_buttons);
        }
    }
    const int band = font.height + 4;
    for (int y = height - band; y < height; ++y) {
        std::memset(pixels + y * width, kGameboyBlack, static_cast<size_t>(width));
    }
    const int x0 = (width - gfx::text_width(font, label)) / 2;
    gfx::text_pixels(font, label, x0, height - band + 2, [&](int x, int y) {
        if (x >= 0 && y >= 0 && x < width && y < height) {
            pixels[y * width + x] = kGameboyWhite;
        }
    });
}

// A box in the middle of the picture with the note's lines
void GbcApp::draw_link_note(uint8_t *pixels, int width, int height) const {
    const auto &text = overlay_;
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
    const gfx::Font &font = gfx::kFontUnscii8;
    constexpr int kLineH = 11, kPad = 5;
    int text_w = 0;
    for (const auto &l : lines) {
        text_w = std::max(text_w, gfx::text_width(font, l));
    }
    const int box_w = std::min(width, text_w + 2 * kPad);
    const int box_h = std::min(height, static_cast<int>(lines.size()) * kLineH + 2 * kPad - 3);
    const int x0 = (width - box_w) / 2, y0 = (height - box_h) / 2;
    for (int y = y0; y < y0 + box_h; ++y) {
        uint8_t *row = pixels + y * width;
        const bool edge_row = y == y0 || y == y0 + box_h - 1;
        for (int x = x0; x < x0 + box_w; ++x) {
            row[x] = (edge_row || x == x0 || x == x0 + box_w - 1) ? kGameboyWhite : kGameboyBlack;
        }
    }
    for (size_t i = 0; i < lines.size(); ++i) {
        const int w = gfx::text_width(font, lines[i]);
        const int ty = y0 + kPad + static_cast<int>(i) * kLineH;
        gfx::text_pixels(font, lines[i], (width - w) / 2, ty, [&](int x, int y) {
            if (x >= 0 && y >= 0 && x < width && y < height) {
                pixels[y * width + x] = kGameboyWhite;
            }
        });
    }
}

// ---- Link play: the lobby ----

void GbcApp::open_link() {
    viper_link_config_t c = {};
    c.size = sizeof c;
    c.content_id = 0; // any game: different ROMs can play together
    c.app_protocol = kLinkProtocol;
    c.min_players = 2;
    c.max_players = 2;
    if (viper_link_open(&c) != VIPER_LINK_OK) {
        show_error("Couldn't open link play.");
        return;
    }
    link_open_ = true;
    detach_display();         // the lobby draws RGB565
    viper_app_handle_back(0); // the lobby's while it's up
    viper_log("GbcLink: lobby for %s", rom_name_.c_str());
    mode_ = Mode::Lobby;
}

uint32_t GbcApp::lobby_loop(const viper_input_t *now, const viper_input_t *previous) {
    switch (viper_link_lobby(now, previous)) {
    case VIPER_LINK_LOBBY_PLAYING:
        begin_linked();
        return 1;
    case VIPER_LINK_LOBBY_SHOWN:
        return 16;
    case VIPER_LINK_LOBBY_EXIT:
    default: // B on the lobby's first page, or link play isn't open
        link_open_ = false;
        viper_app_exit(); // opened for link play: B in the lobby goes home
        return 16;
    }
}

std::string GbcApp::player_name(uint8_t slot) const {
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

// ---- Link play: the cable. Each unit plays its own game from power-on;
// only the serial port's bytes cross (gbc::LinkCable). The other unit leaving
// pulls the cable out at its end: this game goes on, as on hardware. ----

void GbcApp::begin_linked() {
    viper_link_start_t start = {};
    start.size = sizeof start;
    if (viper_link_start(&start) != VIPER_LINK_OK) {
        show_error("Link play couldn't start.");
        return;
    }
    peer_ = start.local_slot == 0 ? 1 : 0;
    peer_name_ = player_name(peer_);
    unplug_why_.clear();
    if (!power_on()) {
        return;
    }
    cable_ = std::make_unique<gbc::LinkCable>(
        gameboy_serial_port(), [this](std::span<const uint8_t> m) { send_cable(m); }, cable_clock,
        [this] { pump(true); },
        // Between a hold's pumps: a tick for the radio's task
        [] { usleep(1000); });
    set_gameboy_link_cable(cable_.get());
    overlay_.clear();
    viper_log("GbcLink: cable in as slot %u, %s at the other end, playing %s",
              static_cast<unsigned>(start.local_slot), peer_name_.c_str(), rom_name_.c_str());
    mode_ = Mode::Linked;
}

void GbcApp::send_cable(std::span<const uint8_t> msg) {
    if (peer_ == VIPER_LINK_NO_SLOT) {
        return; // unplugged: nobody to tell
    }
    if (viper_link_send(peer_, VIPER_LINK_RELIABLE, kMsgCable, msg.data(), msg.size()) !=
        VIPER_LINK_OK) {
        ++send_failures_;
    }
}

void GbcApp::pump(bool update) {
    if (!link_open_) {
        return;
    }
    if (update) {
        viper_link_update(); // what arrived since the last frame
    }
    viper_link_event_t e = {};
    e.size = sizeof e;
    while (viper_link_poll(&e) == 1) {
        if (e.type == VIPER_LINK_EVENT_MESSAGE && e.message_type == kMsgCable && e.slot == peer_ &&
            cable_) {
            cable_->receive(std::span<const uint8_t>(e.body, e.body_size));
        } else if (e.type == VIPER_LINK_EVENT_PLAYER_LEFT && e.slot == peer_) {
            unplug_why_ = "left";
        } else if (e.type == VIPER_LINK_EVENT_ENDED) {
            // A guest's host left or was lost
            unplug_why_ = e.reason == VIPER_LINK_REASON_HOST_LEFT ? "left" : "lost the connection";
        }
        e = {};
        e.size = sizeof e;
    }
}

void GbcApp::linked_events() {
    pump(false); // the OS received what arrived since the last frame
    if (!unplug_why_.empty()) {
        unplugged(unplug_why_);
        unplug_why_.clear();
    }
    if (!overlay_.empty() && frames_ >= overlay_until_) {
        overlay_.clear();
    }
}

void GbcApp::unplugged(const std::string &why) {
    if (peer_ == VIPER_LINK_NO_SLOT) {
        return; // already
    }
    viper_log("GbcLink: %s %s; the cable is unplugged", peer_name_.c_str(), why.c_str());
    log_stats();
    peer_ = VIPER_LINK_NO_SLOT;
    if (cable_) {
        cable_->unplug(); // a transfer clocked here reads 0xFF, as with no cable
    }
    // Nobody's left to play with: give the radio back
    viper_link_close();
    link_open_ = false;
    overlay_ = peer_name_ + "\nunplugged the cable";
    overlay_until_ = frames_ + kUnpluggedFrames;
}

void GbcApp::log_stats() const {
    if (!cable_) {
        return;
    }
    const auto &s = cable_->stats();
    // link_e2e.py compares one unit's out with the other's in: keep the format
    viper_log("GbcLink: clocked %u, clocked in %u, no answer %u, dropped %u, out %08x, in %08x, "
              "stale %u, pumps %u (%lld us), fast %u, holds %u (%u missed, %lld ms, longest %lld "
              "ms), paces %u (%u missed, %lld ms), waits %u (%u missed, %lld ms, longest %lld ms)",
              static_cast<unsigned>(s.clocked), static_cast<unsigned>(s.clocked_in),
              static_cast<unsigned>(s.unanswered), static_cast<unsigned>(s.dropped),
              static_cast<unsigned>(s.out_hash), static_cast<unsigned>(s.in_hash),
              static_cast<unsigned>(s.stale), static_cast<unsigned>(s.pumps),
              static_cast<long long>(s.pump_us), static_cast<unsigned>(s.fast),
              static_cast<unsigned>(s.holds), static_cast<unsigned>(s.hold_misses),
              static_cast<long long>(s.hold_us / 1000),
              static_cast<long long>(s.hold_max_us / 1000), static_cast<unsigned>(s.paces),
              static_cast<unsigned>(s.pace_misses), static_cast<long long>(s.pace_us / 1000),
              static_cast<unsigned>(s.waits), static_cast<unsigned>(s.wait_misses),
              static_cast<long long>(s.wait_us / 1000),
              static_cast<long long>(s.wait_max_us / 1000));
}

void GbcApp::dump_trace_if_new() {
    if (!cable_) {
        return;
    }
    const auto &s = cable_->stats();
    if (cable_->anomalies() != anomalies_dumped_) {
        anomalies_dumped_ = cable_->anomalies();
        dump_trace("a transfer went wrong");
    }
    // Bytes were crossing and stopped: a game that gave up shows how here
    const uint32_t transfers = s.clocked + s.clocked_in;
    if (transfers != transfers_seen_) {
        transfers_seen_ = transfers;
        frames_since_transfer_ = 0;
        stall_dumped_ = false;
    } else if (!stall_dumped_ && ++frames_since_transfer_ >= kStallFrames) {
        stall_dumped_ = true;
        dump_trace("bytes stopped crossing");
    }
}

void GbcApp::dump_trace(const char *why) {
    std::array<gbc::LinkCable::TraceEvent, gbc::LinkCable::kTraceDepth> ev{};
    const size_t n = cable_->trace(ev);
    const int64_t now = cable_clock();
    const auto &s = cable_->stats();
    viper_log("GbcLink: %s (no answer %u, dropped %u); the last %u events:", why,
              static_cast<unsigned>(s.unanswered), static_cast<unsigned>(s.dropped),
              static_cast<unsigned>(n));
    for (size_t i = 0; i < n; ++i) {
        viper_log("GbcLink trace: %9.3f ms %-13s sc %02x a %02x b %02x",
                  static_cast<double>(ev[i].t_us - now) / 1000.0,
                  gbc::LinkCable::to_string(ev[i].event), ev[i].sc, ev[i].a, ev[i].b);
    }
}

void create(void *) {
    // Globals outlive a run in the simulator: start from nothing
    g_app = new GbcApp();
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
// What the simulator's boot tests look at (tests/test_gbc_boot.cpp). The
// simulator links apps into one program, so these are plain functions.
// mode: -1 not running, else the Mode (0 error, 1 running, 2 lobby, 3 linked).
extern "C" int viper_sim_gbc_mode(void) { return g_app ? static_cast<int>(g_app->mode()) : -1; }
extern "C" const char *viper_sim_gbc_message(void) { return g_app ? g_app->message().c_str() : ""; }
extern "C" uint32_t viper_sim_gbc_frames(void) { return g_app ? g_app->frames() : 0; }
extern "C" uint32_t viper_sim_gbc_presented(void) { return g_app ? g_app->presented() : 0; }
extern "C" uint32_t viper_sim_gbc_saves_written(void) { return g_app ? g_app->saves_written() : 0; }
extern "C" const char *viper_sim_gbc_palette(void) {
    return gameboy_palettes()[get_gameboy_palette()].name;
}
extern "C" void viper_sim_gbc_set_palette(int index) { set_gameboy_palette(index); }
#endif
