// The Game Boy core's glue: gnuboy (gnuboy/) on gbc_emu::host(). Moved from
// the Viper firmware's components/gbc, where it ran on emu::host() and drew
// RGB565; here the picture is palette indexes, for the ELF app's indexed
// frame (gameboy.hpp).

#include "gameboy.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <utility>

#include "gb_link_cable.hpp"

extern "C" {
#include <gnuboy/cpu.h>
#include <gnuboy/fb.h>
#include <gnuboy/gnuboy.h>
#include <gnuboy/hw.h>
#include <gnuboy/lcd.h>
#include <gnuboy/loader.h>
#include <gnuboy/mem.h>
#include <gnuboy/pcm.h>
#include <gnuboy/regs.h>
#include <gnuboy/rtc.h>
#include <gnuboy/sound.h>
}

// ---- The host ----

namespace gbc_emu {
namespace {
class NullHost final : public Host {
  public:
    uint8_t *begin_frame() override { return nullptr; }
    void end_frame(const uint16_t *) override {}
    Pad pad() override { return {}; }
    void open_audio(uint32_t) override {}
    void play_frame_audio(const int16_t *, size_t) override {}
    void close_audio() override {}
};
NullHost null_host;
Host *current = nullptr;
} // namespace

void set_host(Host *host) { current = host; }
Host &host() {
    if (!current) {
        static bool said = false;
        if (!said) {
            std::printf("gbc: no host registered; drawing and playing nothing\n");
            said = true;
        }
        return null_host;
    }
    return *current;
}
} // namespace gbc_emu

// ---- gnuboy's globals ----

// need to have these here for gnuboy to work
uint32_t frame = 0;
// Whether this frame draws (lcd_refreshline()): 1 when the host gave a
// buffer, else 0. Set at the start of each frame.
extern "C" {
int gb_draw_frame = 0;
}
struct fb fb;
struct pcm pcm;
struct cpu *cpu = nullptr;
extern byte *bgdup; // lcd.c, [256]
extern "C" void gb_lcd_frame_start(void);

// cppcheck-suppress constParameterPointer
extern "C" void die(char *fmt, ...) {
    // do nothing...
}

namespace {

constexpr size_t kVramSize = 16 * 1024; // the CGB's two banks
constexpr size_t kWramSize = 32 * 1024; // its eight
// The frame's samples: about 549 stereo frames, so 3x that, in int16s
constexpr int kAudioSamples = 3328;

// gnuboy's buffers, made at power-on and freed at power-off, since the app is
// loaded and unloaded many times a session (in the firmware they came from
// the emulators' shared pool)
uint8_t *vram = nullptr;
uint8_t *wram = nullptr;
int16_t *audio = nullptr;

void free_memory() {
    std::free(vram);
    std::free(wram);
    std::free(audio);
    std::free(scan);
    std::free(cpu);
    std::free(lcd);
    std::free(bgdup);
    vram = wram = nullptr;
    audio = nullptr;
    scan = nullptr;
    cpu = nullptr;
    lcd = nullptr;
    bgdup = nullptr;
}

bool alloc_memory() {
    vram = static_cast<uint8_t *>(std::calloc(1, kVramSize));
    wram = static_cast<uint8_t *>(std::calloc(1, kWramSize));
    audio = static_cast<int16_t *>(std::calloc(kAudioSamples, sizeof(int16_t)));
    scan = static_cast<struct gbc_scan *>(std::calloc(1, sizeof(struct gbc_scan)));
    cpu = static_cast<struct cpu *>(std::calloc(1, sizeof(struct cpu)));
    lcd = static_cast<struct lcd *>(std::calloc(1, sizeof(struct lcd)));
    bgdup = static_cast<byte *>(std::calloc(1, 256));
    if (!vram || !wram || !audio || !scan || !cpu || !lcd || !bgdup) {
        free_memory();
        return false;
    }
    return true;
}

// ---- The frame's palette: banks of 64 colors (lcd.c) ----

constexpr int kBanks = 3;
uint16_t frame_palette[256];
int banks_used = 1;

void copy_bank(int bank) {
    std::memcpy(frame_palette + bank * 64, scan->pal2, 64 * sizeof(uint16_t));
}

void palette_frame_start() {
    banks_used = 1;
    copy_bank(0);
    gb_lcd_frame_start();
}

} // namespace

// A palette write while lines are drawn: later lines use the next bank, with
// the colors as they are now; past the last bank, it changes in place
extern "C" int gb_palette_changed_mid_frame(void) {
    if (banks_used < kBanks) {
        banks_used++;
    }
    copy_bank(banks_used - 1);
    return (banks_used - 1) * 64;
}

// The link cable, when one is plugged in
static gbc::LinkCable *link_cable = nullptr;

namespace {
class GnuboySerialPort final : public gbc::SerialPort {
  public:
    uint8_t sb() const override { return R_SB; }
    uint8_t sc() const override { return R_SC; }
    bool clock_waiting() const override { return hw.serial < 0; }
    void complete(uint8_t received) override { serial_complete(received); }
};
GnuboySerialPort serial_port;

void on_serial_write(byte sc, byte sb) {
    if (link_cable) {
        link_cable->on_write(sc, sb);
    }
}

inline void service_link() {
    if (link_cable) {
        link_cable->service();
    }
}
} // namespace

gbc::SerialPort &gameboy_serial_port() { return serial_port; }

void set_gameboy_link_cable(gbc::LinkCable *cable) {
    link_cable = cable;
    hw.link = cable != nullptr;
    serial_write_hook = cable ? on_serial_write : nullptr;
    if (!cable) {
        hw.serial = 0;
    }
}

// ---- DMG palettes ----

namespace {

// clang-format off
#define GB_SAME(...) {__VA_ARGS__}, {__VA_ARGS__}, {__VA_ARGS__}

// The twelve the Game Boy Color's boot ROM offers are its own colors (as in
// SameBoy's cgb_boot.asm, MIT, by Lior Halphon), each RGB555 shade widened to
// 8 bits.
constexpr GameboyPalette kPalettes[] = {
    {"Original", nullptr, GB_SAME(0xEFF3D5, 0xA3B67A, 0x37613B, 0x041C16)},
    {"Black & white", nullptr, GB_SAME(0xFFFFFF, 0xAAAAAA, 0x555555, 0x000000)},
    {"Black & white dark", nullptr, GB_SAME(0x000000, 0x555555, 0xAAAAAA, 0xFFFFFF)},
    {"Brown", "Up", GB_SAME(0xFFFFFF, 0xFFAD63, 0x843100, 0x000000)},
    {"Red", "Up+A", {0xFFFFFF, 0xFF8484, 0x943939, 0x000000},
     {0xFFFFFF, 0x7BFF31, 0x008400, 0x000000},
     {0xFFFFFF, 0x63A5FF, 0x0000FF, 0x000000}},
    {"Dark brown", "Up+B", {0xFFE7C6, 0xCE9C84, 0x846B29, 0x5A3108},
     {0xFFFFFF, 0xFFAD63, 0x843100, 0x000000},
     {0xFFFFFF, 0xFFAD63, 0x843100, 0x000000}},
    {"Blue", "Left", {0xFFFFFF, 0x63A5FF, 0x0000FF, 0x000000},
     {0xFFFFFF, 0xFF8484, 0x943939, 0x000000},
     {0xFFFFFF, 0x7BFF31, 0x008400, 0x000000}},
    {"Dark blue", "Left+A", {0xFFFFFF, 0x8C8CDE, 0x52528C, 0x000000},
     {0xFFFFFF, 0xFF8484, 0x943939, 0x000000},
     {0xFFFFFF, 0xFFAD63, 0x843100, 0x000000}},
    {"Gray", "Left+B", GB_SAME(0xFFFFFF, 0xA5A5A5, 0x525252, 0x000000)},
    {"Pastel", "Down", GB_SAME(0xFFFFA5, 0xFF9494, 0x9494FF, 0x000000)},
    {"Orange", "Down+A", GB_SAME(0xFFFFFF, 0xFFFF00, 0xFF0000, 0x000000)},
    {"Yellow", "Down+B", {0xFFFFFF, 0xFFFF00, 0x7B4A00, 0x000000},
     {0xFFFFFF, 0x63A5FF, 0x0000FF, 0x000000},
     {0xFFFFFF, 0x7BFF31, 0x008400, 0x000000}},
    {"Green", "Right", GB_SAME(0xFFFFFF, 0x52FF00, 0xFF4200, 0x000000)},
    {"Dark green", "Right+A", {0xFFFFFF, 0x7BFF31, 0x0063C6, 0x000000},
     {0xFFFFFF, 0xFF8484, 0x943939, 0x000000},
     {0xFFFFFF, 0xFF8484, 0x943939, 0x000000}},
    {"Reverse", "Right+B", GB_SAME(0x000000, 0x008484, 0xFFDE00, 0xFFFFFF)},
};

#undef GB_SAME
// clang-format on

constexpr int kPaletteCount = static_cast<int>(std::size(kPalettes));

int palette_index = 0;
bool gameboy_running = false;
std::function<void(uint8_t *, int, int)> frame_overlay;

// Copy the palette into gnuboy's DMG color maps (0 and 1 are both background)
void load_palette() {
    const GameboyPalette &p = kPalettes[palette_index];
    lcd_set_dmg_palette(0, p.bg);
    lcd_set_dmg_palette(1, p.bg);
    lcd_set_dmg_palette(2, p.obj0);
    lcd_set_dmg_palette(3, p.obj1);
}

} // namespace

std::span<const GameboyPalette> gameboy_palettes() { return kPalettes; }

int get_gameboy_palette() { return palette_index; }

void set_gameboy_palette(int index) {
    palette_index = ((index % kPaletteCount) + kPaletteCount) % kPaletteCount;
    load_palette();
    if (gameboy_running) {
        pal_dirty(); // recolors a DMG game; does nothing to a color one
    }
}

int gameboy_palette_for_buttons(const gbc_emu::Pad &pad) {
    const int directions = pad.up + pad.down + pad.left + pad.right;
    if (directions != 1) {
        return -1;
    }
    const char *dir = pad.up ? "Up" : pad.down ? "Down" : pad.left ? "Left" : "Right";
    // A wins when both are held, as on the Game Boy Color
    const char *button = pad.a ? "+A" : pad.b ? "+B" : "";
    char want[16];
    std::snprintf(want, sizeof(want), "%s%s", dir, button);
    for (int i = 0; i < kPaletteCount; i++) {
        if (kPalettes[i].buttons && std::strcmp(kPalettes[i].buttons, want) == 0) {
            return i;
        }
    }
    return -1;
}

bool gameboy_is_color_game() { return gameboy_running && hw.cgb; }

void set_gameboy_frame_overlay(std::function<void(uint8_t *, int, int)> overlay) {
    frame_overlay = std::move(overlay);
}

// ---- Running ----

namespace {

void run_to_vblank() {
    /* FRAME BEGIN */
    uint8_t *picture = gbc_emu::host().begin_frame();
    gb_draw_frame = picture ? 1 : 0;
    fb.ptr = picture;
    if (picture) {
        palette_frame_start();
    }

    /* FIXME: judging by the time specified this was intended
    to emulate through vblank phase which is handled at the
    end of the loop. */
    cpu_emulate(2280);
    service_link();

    /* FIXME: R_LY >= 0; comparsion to zero can also be removed
    altogether, R_LY is always 0 at this point */
    while (R_LY > 0 && R_LY < kGameboyHeight) {
        emu_step();
        service_link();
    }

    rtc_tick();

    sound_mix();

    // The frame's sound, every frame, so the host sees its real timing
    gbc_emu::host().play_frame_audio(pcm.buf, pcm.pos / 2);
    pcm.pos = 0;

    /* VBLANK BEGIN */
    if (picture) {
        if (!(R_LCDC & 0x80)) {
            // The LCD is off: a blank (white) screen, as the firmware's showed
            std::memset(picture, kGameboyWhite, kGameboyWidth * kGameboyHeight);
        }
        if (frame_overlay) {
            frame_overlay(picture, kGameboyWidth, kGameboyHeight);
        }
        gbc_emu::host().end_frame(frame_palette);
    }
    // The picture went back to the host: draw nothing more this frame. A game
    // that turns the LCD back on below (cpu_emulate() with it off) would point
    // the lines at fb.ptr, now null, while gb_draw_frame still said to draw.
    gb_draw_frame = 0;
    fb.ptr = nullptr;

    if (!(R_LCDC & 0x80)) {
        /* LCDC operation stopped */
        /* FIXME: judging by the time specified, this is
        intended to emulate through visible line scanning
        phase, even though we are already at vblank here */
        cpu_emulate(32832);
    }

    while (R_LY > 0) {
        /* Step through vblank phase */
        emu_step();
        service_link();
    }
    ++frame;
}

} // namespace

void reset_gameboy() { emu_reset(); }

bool init_gameboy(uint8_t *romdata, size_t rom_data_size) {
    if (!alloc_memory()) {
        return false;
    }
    lcd->vbank = vram;
    ram.ibank = wram;

    // The overlay's two colors; the rest of the palette is the frame's
    std::fill(std::begin(frame_palette), std::end(frame_palette), 0);
    frame_palette[kGameboyBlack] = 0x0000;
    frame_palette[kGameboyWhite] = 0xFFFF;

    std::memset(&fb, 0, sizeof(fb));
    fb.w = kGameboyWidth;
    fb.h = kGameboyHeight;
    fb.pelsize = 1;
    fb.pitch = kGameboyWidth;
    fb.indexed = 1;
    fb.ptr = nullptr;
    fb.enabled = 1;
    fb.dirty = 0;

    std::memset(&pcm, 0, sizeof(pcm));
    pcm.hz = kGameboyAudioRate;
    pcm.stereo = 1;
    pcm.len = kAudioSamples;
    pcm.buf = audio;
    pcm.pos = 0;
    gbc_emu::host().open_audio(kGameboyAudioRate);

    sound_reset();

    // Unplugged until the app plugs a cable in again
    set_gameboy_link_cable(nullptr);

    loader_init(romdata, rom_data_size);
    load_palette(); // lcd_reset() in emu_reset() applies it
    emu_reset();
    gameboy_running = true;
    // The loader marks fresh SRAM dirty; only the game's own writes count
    ram.sram_dirty = 0;
    frame = 0;
    return true;
}

void run_gameboy_rom() {
    const gbc_emu::Pad pad = gbc_emu::host().pad();
    pad_set(PAD_UP, pad.up);
    pad_set(PAD_DOWN, pad.down);
    pad_set(PAD_LEFT, pad.left);
    pad_set(PAD_RIGHT, pad.right);
    pad_set(PAD_SELECT, pad.select);
    pad_set(PAD_START, pad.start);
    pad_set(PAD_A, pad.a);
    pad_set(PAD_B, pad.b);
    run_to_vblank();
}

std::span<uint8_t> get_gameboy_wram() {
    if (!ram.ibank) {
        return {};
    }
    return {ram.ibank, kWramSize};
}

std::span<uint8_t> get_gameboy_battery_ram() {
    if (!mbc.batt || !ram.sbank || mbc.ramsize <= 0) {
        return {};
    }
    return {reinterpret_cast<uint8_t *>(ram.sbank), static_cast<size_t>(mbc.ramsize) * 8192};
}

bool load_gameboy_battery_ram(std::span<const uint8_t> save) {
    auto sram = get_gameboy_battery_ram();
    if (sram.empty()) {
        return false;
    }
    std::memcpy(sram.data(), save.data(), std::min(save.size(), sram.size()));
    ram.sram_dirty = 0;
    return true;
}

bool take_gameboy_battery_ram_dirty() {
    if (get_gameboy_battery_ram().empty() || !ram.sram_dirty) {
        return false;
    }
    ram.sram_dirty = 0;
    return true;
}

void deinit_gameboy() {
    if (!gameboy_running) {
        return;
    }
    set_gameboy_link_cable(nullptr);
    gbc_emu::host().close_audio();
    gameboy_running = false;
    frame_overlay = nullptr;
    loader_unload();
    ram.ibank = nullptr;
    free_memory();
    pcm.buf = nullptr;
    fb.ptr = nullptr;
}
