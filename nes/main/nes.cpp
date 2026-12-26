#include "nes.hpp"
#include "nes_shared_memory.h"
extern "C" {
#include <nes_mmc.h>
#include <nes_rom.h>
#include <nesinput.h>
}

#include <cstdio>
#include <cstdlib>
#include <cstring>

static nes_t *console_nes;
static int current_refresh_rate = 60;                         // Default to NTSC
static RegionOverride region_override = RegionOverride::AUTO; // Global region override
static uint8_t *rom_data = nullptr; // handed to nofrendo through osd_getromdata()

#include <algorithm>
#include <string>

#include "nes_emu_host.hpp"
#include "viper_app.h"

extern "C" size_t nes_bytes_allocated(void);

void reset_nes() { nes_reset(SOFT_RESET); }

static uint32_t power_on_seed = 0;
// nes_set_power_on_save_ram(), for the next init only
static std::span<const uint8_t> power_on_save_ram;
static bool power_on_save_ram_set = false;

extern "C" int nes_samples_per_frame(int refresh_rate);
extern "C" int nes_audio_rate();

static uint8_t first_frame = 0;

std::string nes_load_error() { return rom_geterror(); }

bool init_nes(const std::string &rom_filename, uint8_t *romdata, size_t rom_data_size) {
    return init_nes_with_region(rom_filename, romdata, rom_data_size, RegionOverride::AUTO);
}

bool init_nes_with_region(const std::string &rom_filename, uint8_t *romdata, size_t rom_data_size,
                          RegionOverride region_override_param) {
    // Set the global region override
    region_override = region_override_param;
    // One-shot: taken now, so a failed init doesn't leave it for the next
    const bool replace_save_ram = power_on_save_ram_set;
    const std::span<const uint8_t> new_save_ram = power_on_save_ram;
    power_on_save_ram_set = false;
    power_on_save_ram = {};

    rom_data = romdata;
    nes_powerseed = power_on_seed;
    nes_emu::host().open_audio(32768); // NES_AUDIO_RATE in video_audio.cpp
    nes_init_shared_memory();
    event_init();
    osd_init();
    vidinfo_t video;
    osd_getvideoinfo(&video);
    vid_init(video.default_width, video.default_height, video.driver);
    nes_context = nes_create();
    console_nes = nes_context;
    event_set_system(system_nes);

    if (nes_insertcart(rom_filename.c_str(), console_nes) != 0) {
        // Bad header or unsupported mapper. Undo the setup so the caller can show
        // an error and nothing outlives the failed launch.
        std::printf("NES: failed to load cart '%s': %s\n", rom_filename.c_str(), rom_geterror());
        deinit_nes();
        return false;
    }

    // Netplay: every unit starts with the host's battery RAM (or none), not
    // what this unit loaded at insert. Before any frame runs, so the setup
    // frames below see it too.
    if (replace_save_ram) {
        std::span<uint8_t> sram = nes_save_ram();
        std::fill(sram.begin(), sram.end(), 0);
        std::copy_n(new_save_ram.begin(), std::min(new_save_ram.size(), sram.size()), sram.begin());
        constexpr size_t kHeader = 16, kTrainerOffset = 0x1000, kTrainerLength = 0x200;
        if (new_save_ram.empty() && (console_nes->rominfo->flags & ROM_FLAG_TRAINER) &&
            rom_data_size >= kHeader + kTrainerLength &&
            sram.size() >= kTrainerOffset + kTrainerLength) {
            std::copy_n(romdata + kHeader, kTrainerLength, sram.begin() + kTrainerOffset);
        }
    }

    // set native size. Only now that the cart loaded: the display keeps the
    // palette until the app exits, and it would garble the app's error screen.
    nes_emu::host().set_viewport(NES_SCREEN_WIDTH, NES_VISIBLE_HEIGHT);
    nes_emu::host().set_palette(get_nes_palette());

    // Detect region and set refresh rate
    if (console_nes && console_nes->rominfo) {
        region_t effective_region = rom_get_effective_region(console_nes->rominfo);
        current_refresh_rate = rom_get_refresh_rate(effective_region);

        const char *detected_region_str =
            console_nes->rominfo->region == REGION_PAL ? "PAL" : "NTSC";
        const char *effective_region_str = effective_region == REGION_PAL ? "PAL" : "NTSC";

        if (effective_region == console_nes->rominfo->region) {
            std::printf("NES ROM region detected: %s (%dHz)\n", detected_region_str,
                        current_refresh_rate);
        } else {
            std::printf("NES ROM region detected: %s, but using %s (%dHz)\n", detected_region_str,
                        effective_region_str, current_refresh_rate);
        }
        osd_refresh_rate(current_refresh_rate);
    }

    vid_setmode(NES_SCREEN_WIDTH, NES_VISIBLE_HEIGHT);
    // (each drawn frame goes into the buffer the host gives it: nes_begin_frame())
    std::printf("NES: %zu bytes of machine\n", nes_bytes_allocated());
    nes_prep_emulation(nullptr, console_nes);
    nes_reset(SOFT_RESET);
    first_frame = 1;
    return true;
}

// nes_rom.c reads the cartridge from here instead of taking a pointer.
extern "C" uint8_t *osd_getromdata() { return rom_data; }

extern "C" int get_nes_region_override() { return static_cast<int>(region_override); }

uint32_t run_nes_rom(bool draw) {
    // Both controllers, once, at the start of the frame. Player 1 is idle on a
    // single unit.
    nes_setpads(nes_emu::host().pad(0), nes_emu::host().pad(1));
    // The first frame after power-on is always drawn. Drawing changes only
    // what's seen (nes_runframe()).
    if (first_frame) {
        nes_emulateframe(first_frame);
    } else {
        nes_runframe(draw, draw);
    }
    first_frame = 0;
    return 1000 / current_refresh_rate;
}

uint32_t run_nes_rom() {
    nes_setpads(nes_emu::host().pad(0), nes_emu::host().pad(1));
    nes_emulateframe(first_frame);
    first_frame = 0;
    return 1000 / current_refresh_rate;
}

uint8_t nes_pad_bits(uint32_t buttons) {
    uint8_t bits = 0;
    if (buttons & VIPER_BUTTON_A)
        bits |= INP_PAD_A;
    if (buttons & VIPER_BUTTON_B)
        bits |= INP_PAD_B;
    if (buttons & VIPER_BUTTON_SELECT)
        bits |= INP_PAD_SELECT;
    if (buttons & VIPER_BUTTON_START)
        bits |= INP_PAD_START;
    if (buttons & VIPER_BUTTON_UP)
        bits |= INP_PAD_UP;
    if (buttons & VIPER_BUTTON_DOWN)
        bits |= INP_PAD_DOWN;
    if (buttons & VIPER_BUTTON_LEFT)
        bits |= INP_PAD_LEFT;
    if (buttons & VIPER_BUTTON_RIGHT)
        bits |= INP_PAD_RIGHT;
    return bits;
}

void nes_set_power_on_seed(uint32_t seed) { power_on_seed = seed; }

void nes_set_power_on_save_ram(std::span<const uint8_t> data) {
    power_on_save_ram = data;
    power_on_save_ram_set = true;
}

uint32_t nes_frame_us(bool pal) {
    const int64_t samples = nes_samples_per_frame(pal ? 50 : 60);
    const int64_t rate = nes_audio_rate();
    return static_cast<uint32_t>((samples * 1'000'000 + rate / 2) / rate);
}

void nes_run_frame(uint8_t pad1, uint8_t pad2, bool draw) {
    nes_setpads(pad1, pad2);
    nes_runframe(draw, draw);
}

uint32_t nes_state_hash() { return nes_statehash(); }

std::span<uint8_t> nes_save_ram() {
    if (!console_nes || !console_nes->rominfo || !console_nes->rominfo->sram) {
        return {};
    }
    return {console_nes->rominfo->sram,
            static_cast<size_t>(console_nes->rominfo->sram_banks) * 0x400};
}

std::span<const uint8_t> nes_ram() {
    if (!console_nes || !console_nes->cpu) {
        return {};
    }
    return {console_nes->cpu->mem_page[0], 0x800};
}

void deinit_nes() {
    nes_poweroff();
    // nes_destroy() frees nothing in this port because most of the emulator lives
    // in shared memory, but the PPU's render bitmap comes from heap_caps_malloc
    // (bmp_create). Without this, every launch leaked ~66 KB of PSRAM.
    if (nes_context) {
        bmp_destroy(&nes_context->vidbuf);
    }
    nes_emu::host().close_audio();
    // The palette is one of nofrendo's blocks, which nes_free_shared_memory()
    // frees (the host copied it)
    nes_emu::host().set_palette(nullptr);
    nes_free_shared_memory();
    rom_data = nullptr;
}

static NesOverlay overlay_fn = nullptr;
static uint8_t *frame_buffer = nullptr; // the frame being drawn
static void *overlay_ctx = nullptr;

void nes_set_overlay(NesOverlay overlay, void *ctx) {
    overlay_fn = overlay;
    overlay_ctx = ctx;
}

// nes.c calls this between copying the picture to the screen buffer and
// presenting it
extern "C" void nes_draw_overlay(void) {
    if (overlay_fn && frame_buffer) {
        overlay_fn(frame_buffer, NES_SCREEN_WIDTH, NES_VISIBLE_HEIGHT, overlay_ctx);
    }
}

// nes.c calls these around drawing a frame: the buffer it goes in (nullptr:
// nothing is drawn), and presenting it
extern "C" uint8_t *nes_begin_frame(void) {
    frame_buffer = nes_emu::host().begin_frame();
    return frame_buffer;
}

extern "C" void nes_end_frame(void) {
    if (frame_buffer) {
        nes_emu::host().end_frame();
    }
    frame_buffer = nullptr;
}

void nes_copy_picture(uint8_t *out) {
    if (!console_nes || !console_nes->vidbuf) {
        std::memset(out, 0, NES_SCREEN_WIDTH * NES_VISIBLE_HEIGHT);
        return;
    }
    const int top = (NES_SCREEN_HEIGHT - NES_VISIBLE_HEIGHT) / 2;
    for (int y = 0; y < NES_VISIBLE_HEIGHT; y++) {
        std::memcpy(out + y * NES_SCREEN_WIDTH, console_nes->vidbuf->line[top + y],
                    NES_SCREEN_WIDTH);
    }
}

const uint16_t *nes_palette565() { return get_nes_palette(); }

void nes_present() {
    if (console_nes) {
        nes_showframe();
    }
}

NesCartInfo nes_cart_info(std::span<const uint8_t> rom) {
    NesCartInfo info;
    constexpr size_t kHeader = 16;
    if (rom.size() < kHeader || rom[0] != 'N' || rom[1] != 'E' || rom[2] != 'S' || rom[3] != 0x1A) {
        return info;
    }
    info.valid = true;
    info.battery = (rom[6] & 0x02) != 0;
    // As nes_rom.c reads it: the high nybble only from a clean header, and
    // never from one that "DiskDude!" scribbled over
    int mapper = rom[6] >> 4;
    const bool clean =
        std::all_of(rom.begin() + 8, rom.begin() + kHeader, [](uint8_t b) { return b == 0; });
    static constexpr char kDiskDude[] = "iskDude!";
    const bool diskdude =
        rom[7] == 'D' && std::equal(rom.begin() + 8, rom.begin() + kHeader, kDiskDude);
    if (clean || !diskdude) {
        mapper |= rom[7] & 0xF0;
    }
    info.mapper = mapper;
    info.supported = mmc_peek(mapper);
    return info;
}

bool nes_name_is_pal(const std::string &rom_filename) {
    return rom_region_from_name(rom_filename.c_str()) == REGION_PAL;
}

namespace {
// Drawing nowhere, hearing nothing: what the core gets with no host
// registered (a test or app bug), rather than a crash
class NoHost final : public nes_emu::Host {
  public:
    void set_viewport(size_t, size_t) override {}
    void set_palette(const uint16_t *) override {}
    uint8_t *begin_frame() override { return nullptr; }
    void end_frame() override {}
    uint8_t pad(int) override { return 0; }
    void open_audio(uint32_t) override {}
    void play_frame_audio(const int16_t *, size_t) override {}
    void close_audio() override {}
};
NoHost g_no_host;
nes_emu::Host *g_host = nullptr;
} // namespace

void nes_emu::set_host(Host *host) { g_host = host; }

nes_emu::Host &nes_emu::host() {
    if (!g_host) {
        std::printf("NES: no host registered\n");
        return g_no_host;
    }
    return *g_host;
}
