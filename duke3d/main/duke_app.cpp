// Duke Nukem 3D (the Build engine and the game, from Chocolate Duke3D by way
// of jkirsons' ESP32 port) as a Viper ELF app.
//
// The game is written as the DOS original was: one long-running main() that
// loops until something happens (a key in a menu, the end of a fade, the
// next tic). So it runs on a thread of its own, and wherever it would wait
// (showing a frame, waiting on the clock or a key) it hands the turn to
// loop() and waits for the next frame (yield_frame()). Only one side runs at
// a time, so the engine needs no locks: loop() gives the engine this frame's
// buttons and time, the engine runs until it waits, and loop() shows what it
// drew.
//
// The picture is the engine's 8-bit screen, handed to the display as an
// indexed frame with the game's palette, which stretches it to the screen.
//
// Everything the engine allocates and opens goes through duke_libc.c's lists,
// so closing the app frees it wherever the engine was. In the simulator,
// which runs the app many times in one program, the engine's variables are
// put back as they were before each start (restart_state()).

#include <dirent.h>
#include <pthread.h>
#include <setjmp.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "duke_app.h"
#include "duke_platform.h"
#include "gfx/font_unscii8.hpp"
#include "gfx/surface.hpp"
#include "gfx/ui.hpp"
#include "viper_app.h"

// The simulator links the app into its own program, so the engine's
// variables keep their values from one launch to the next (a device loads the
// app afresh). The engine's are in sections of their own there
// (engine/duke_prefix.h), which these bound.
#if defined(VIPER_APP_STATIC_NAME) && defined(__clang__)
#define DUKE_RESTART_STATE 1
#ifdef __APPLE__
extern char duke_data_start __asm("section$start$__DATA$__duke_data");
extern char duke_data_end __asm("section$end$__DATA$__duke_data");
extern char duke_bss_start __asm("section$start$__DATA$__duke_bss");
extern char duke_bss_end __asm("section$end$__DATA$__duke_bss");
#else
extern "C" char __start_duke_data, __stop_duke_data, __start_duke_bss, __stop_duke_bss;
#define duke_data_start __start_duke_data
#define duke_data_end __stop_duke_data
#define duke_bss_start __start_duke_bss
#define duke_bss_end __stop_duke_bss
#endif
#endif

namespace {

// The engine thread's stack. The simulator's sanitizers make frames many
// times bigger
#ifdef VIPER_APP_STATIC_NAME
constexpr size_t kEngineStack = 1024 * 1024;
#else
constexpr size_t kEngineStack = 32 * 1024;
#endif
// How long loop() waits for the engine to finish a frame before it returns
// and waits again in the next one (a level loading, say)
#ifdef VIPER_APP_STATIC_NAME
constexpr long kFrameWaitMs = 5000;
#else
constexpr long kFrameWaitMs = 100;
#endif

// The engine waits for time as DOS games did, reading the clock in a loop
// (while (totalclock < t) getpackets(); and the like), where a timer
// interrupt moved it. Here the clock moves only between turns, so when the
// engine reads it this many times in one turn without showing a frame, it's
// waiting, and gets the next frame's time (duke_ticks_ms()). Drawing a frame
// reads it far fewer times (faketimerhandler()); counting reads, not time,
// keeps the simulator's tests on simulated time.
constexpr uint32_t kClockReadsPerWait = 500;

enum class State {
    Running, // the engine is running
    Message, // showing a message (missing data, an error), waiting for a button
};

// A key event for the engine (a DOS scan code)
struct KeyEvent {
    int code;
    bool down;
};

struct Duke {
    State state = State::Running;
    std::string data_dir; // the folder with the GRP
    std::string message;
    bool message_drawn = false;

    // The engine thread, and the turn between it and loop()
    pthread_t thread{};
    bool thread_started = false;
    pthread_mutex_t mutex{}; // made in create(), destroyed in destroy()
    pthread_cond_t cond{};
    bool engine_turn = true; // the engine is running (it starts so)
    bool stop = false;       // destroy() asks the engine to stop
    bool finished = false;   // the engine thread has returned
    jmp_buf engine_exit;     // where duke_quit() goes
    std::string error;       // what the engine quit with

    // Handed from loop() to the engine, under the mutex
    uint32_t in_buttons = 0;
    uint32_t in_now_ms = 0;

    // The engine's, while it runs
    uint32_t start_ms = 0;
    uint32_t ticks = 0;
    uint32_t buttons = 0;     // as of the last frame the engine saw
    uint32_t clock_reads = 0; // this turn (kClockReadsPerWait)
    std::vector<KeyEvent> keys;
    size_t key_read = 0;

    // The screen the engine draws into, and what loop() shows
    std::vector<uint8_t> screen;
    int width = 0;
    int height = 0;
    bool frame_ready = false;
    uint32_t frames = 0;
    uint16_t palette[256] = {};
    bool palette_dirty = true;
};

Duke *g = nullptr;

// ---- messages (missing data, errors) ------------------------------------------

void draw_message(const std::string &text) {
    viper_frame_set_indexed(0, 0, nullptr);
    const int w = static_cast<int>(viper_display_width());
    const int h = static_cast<int>(viper_display_height());
    uint16_t *px = viper_frame_begin();
    if (!px) {
        return;
    }
    gfx::Surface s(px, w, h);
    s.fill(s.bounds(), 0);
    gfx::ui::Theme t = gfx::ui::kSystemTheme;
    t.font = &gfx::kFontUnscii8; // lower case, and the paths' punctuation
    t.scale = w >= 300 ? 2 : 1;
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
    for (size_t i = 0; i < lines.size(); i++) {
        gfx::ui::text_centered(s, t, lines[i], 0, w, y, i == 0 ? t.accent : t.text, t.scale);
        y += pitch;
    }
    viper_frame_end(1);
}

void show_message(const std::string &text) {
    g->message = text;
    g->message_drawn = false;
    g->state = State::Message;
}

// ---- starting the engine again (the simulator) ----------------------------------

#ifdef DUKE_RESTART_STATE
// The engine's initialized variables as the program loaded them. Static, so
// the tests that check an app's launches don't count it as the app's.
char g_initial_data[256 * 1024];
bool g_saved = false;

// Byte by byte, unchecked: the sections hold AddressSanitizer's red zones
// around each variable, which a checked copy would stop at
__attribute__((no_sanitize("address"))) void copy_bytes(volatile char *to,
                                                        const volatile char *from, size_t n) {
    for (size_t i = 0; i < n; i++) {
        to[i] = from[i];
    }
}
#endif

// Puts the engine's variables back as they were before it first ran in this
// program: on a device nothing to do. Returns false where that can't be done
// (a simulator built with GCC) and the engine has run before.
bool restart_state() {
#ifdef DUKE_RESTART_STATE
    const size_t data = &duke_data_end - &duke_data_start;
    const size_t bss = &duke_bss_end - &duke_bss_start;
    if (data > sizeof(g_initial_data)) {
        viper_log("duke3d: the engine's data (%u KB) doesn't fit the copy", unsigned(data / 1024));
        return !g_saved;
    }
    if (!g_saved) {
        copy_bytes(g_initial_data, &duke_data_start, data);
        g_saved = true;
        return true;
    }
    copy_bytes(&duke_data_start, g_initial_data, data);
    std::vector<char> zeros(bss); // (copied too, for the same reason)
    copy_bytes(&duke_bss_start, zeros.data(), bss);
    return true;
#elif defined(VIPER_APP_STATIC_NAME)
    static bool ran = false;
    const bool first = !ran;
    ran = true;
    return first;
#else
    return true;
#endif
}

// ---- the turn between loop() and the engine ------------------------------------

// The engine thread: hands loop() the turn and waits for it back, then takes
// this frame's input. When destroy() asks it to stop, it leaves for
// engine_main() from where it waits; what it allocated and opened is freed
// after (stop_engine()).
void yield_frame() {
    pthread_mutex_lock(&g->mutex);
    g->engine_turn = false;
    pthread_cond_broadcast(&g->cond);
    while (!g->engine_turn && !g->stop) {
        pthread_cond_wait(&g->cond, &g->mutex);
    }
    const bool stop = g->stop;
    const uint32_t buttons = g->in_buttons;
    g->ticks = g->in_now_ms - g->start_ms;
    g->clock_reads = 0;
    pthread_mutex_unlock(&g->mutex);
    if (stop) {
        longjmp(g->engine_exit, 1);
    }

    // Each button's press and release as a key (phase 3 maps them all)
    struct Map {
        uint32_t button;
        int code;
    };
    static const Map kMap[] = {
        {VIPER_BUTTON_UP, 0xE048},    {VIPER_BUTTON_DOWN, 0xE050}, {VIPER_BUTTON_LEFT, 0xE04B},
        {VIPER_BUTTON_RIGHT, 0xE04D}, {VIPER_BUTTON_A, 0x1C},      {VIPER_BUTTON_B, 0x01},
        {VIPER_BUTTON_START, 0x01},
    };
    if (g->key_read >= g->keys.size()) {
        g->keys.clear();
        g->key_read = 0;
    }
    for (const Map &m : kMap) {
        const bool now = buttons & m.button;
        const bool before = g->buttons & m.button;
        if (now != before) {
            g->keys.push_back({m.code, now});
        }
    }
    g->buttons = buttons;
}

void *engine_main(void *) {
    if (setjmp(g->engine_exit) == 0) {
        // The engine's memory: the scratch arena, and its big tables in it
        if (!duke_memory_init()) {
            duke_quit(1, "Not enough memory");
        }
        duke_tables_alloc();

        // The game looks for duke3d*.grp in its -game_dir. No sound or music
        // yet (/ns, /nm): the sound driver is a stub until DESIGN.md's phase 4
        char arg0[] = "duke3d";
        char arg1[] = "-game_dir";
        std::vector<char> dir(g->data_dir.begin(), g->data_dir.end());
        dir.push_back('\0');
        char no_sound[] = "/ns";
        char no_music[] = "/nm";
        char *argv[] = {arg0, arg1, dir.data(), no_sound, no_music, nullptr};
        duke_main(5, argv);
    }
    pthread_mutex_lock(&g->mutex);
    g->finished = true;
    g->engine_turn = false;
    pthread_cond_broadcast(&g->cond);
    pthread_mutex_unlock(&g->mutex);
    return nullptr;
}

// Frees what the engine allocated and closes what it opened, once it has
// stopped
void release_engine() {
    if (duke_heap_peak() > 0) {
        viper_log("duke3d: engine heap peak %u KB", unsigned(duke_heap_peak() / 1024));
    }
    duke_libc_release();
}

// Stops the engine, wherever it is
void stop_engine() {
    if (g->thread_started) {
        pthread_mutex_lock(&g->mutex);
        g->stop = true;
        pthread_cond_broadcast(&g->cond);
        pthread_mutex_unlock(&g->mutex);
        pthread_join(g->thread, nullptr);
        g->thread_started = false;
    }
    release_engine();
}

void show_frame() {
    if (g->palette_dirty) {
        viper_frame_set_indexed(g->width, g->height, g->palette);
        g->palette_dirty = false;
    }
    auto *px = reinterpret_cast<uint8_t *>(viper_frame_begin());
    if (px) {
        std::memcpy(px, g->screen.data(), g->screen.size());
        viper_frame_end(1);
    }
    g->frame_ready = false;
    g->frames++;
}

// ---- the app --------------------------------------------------------------------

// Whether `dir` has a duke3d*.grp (as the game looks for it, in any case)
bool has_grp(const std::string &dir) {
    DIR *d = opendir(dir.c_str());
    if (!d) {
        return false;
    }
    bool found = false;
    while (dirent *e = readdir(d)) {
        const char *n = e->d_name;
        const size_t len = std::strlen(n);
        if (len >= 10 && strncasecmp(n, "duke3d", 6) == 0 && strcasecmp(n + len - 4, ".grp") == 0) {
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
}

void start_engine() {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, kEngineStack);
    g->thread_started = pthread_create(&g->thread, &attr, engine_main, nullptr) == 0;
    if (!g->thread_started) {
        show_message("DUKE NUKEM 3D\n\nCouldn't start");
    }
}

void create(void *) {
    g = new Duke;
    pthread_mutex_init(&g->mutex, nullptr);
    pthread_cond_init(&g->cond, nullptr);
    g->data_dir = viper_app_path() ? viper_app_path() : ".";

    if (!has_grp(g->data_dir)) {
        viper_log("duke3d: no GRP in %s", g->data_dir.c_str());
        show_message("DUKE NUKEM 3D\n\nCopy DUKE3D.GRP into the app's folder:\n" + g->data_dir);
        return;
    }
    if (!restart_state()) {
        show_message("DUKE NUKEM 3D\n\nThis simulator can run the game\nonce: restart it to play "
                     "again\n(or build it with Clang)");
        return;
    }
    start_engine();
}

void destroy() {
    if (!g) {
        return;
    }
    stop_engine();
    pthread_cond_destroy(&g->cond);
    pthread_mutex_destroy(&g->mutex);
    delete g;
    g = nullptr;
}

uint32_t loop(const viper_input_t *now, const viper_input_t *previous) {
    if (g->state == State::Message) {
        if (!g->message_drawn) {
            draw_message(g->message);
            g->message_drawn = true;
        }
        constexpr uint32_t kAny = VIPER_BUTTON_A | VIPER_BUTTON_B | VIPER_BUTTON_START;
        if (viper_button_pressed(now, previous, kAny)) {
            viper_app_exit();
        }
        return 30;
    }

    // The engine's turn, with this frame's buttons and time
    pthread_mutex_lock(&g->mutex);
    if (g->start_ms == 0) {
        g->start_ms = now->now_ms;
    }
    g->in_buttons = now->buttons;
    g->in_now_ms = now->now_ms;
    if (!g->engine_turn && !g->finished) {
        g->engine_turn = true;
        pthread_cond_broadcast(&g->cond);
    }
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += kFrameWaitMs / 1000;
    deadline.tv_nsec += (kFrameWaitMs % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    while (g->engine_turn && !g->finished) {
        if (pthread_cond_timedwait(&g->cond, &g->mutex, &deadline) != 0) {
            break; // still busy: wait again next frame
        }
    }
    const bool waiting = !g->engine_turn || g->finished;
    const bool finished = g->finished;
    pthread_mutex_unlock(&g->mutex);

    if (finished) {
        pthread_join(g->thread, nullptr);
        g->thread_started = false;
        release_engine();
        if (g->error.empty()) {
            viper_app_exit();
        } else {
            viper_log("duke3d: %s", g->error.c_str());
            show_message("DUKE NUKEM 3D\n\n" + g->error);
        }
        return 16;
    }
    if (waiting && g->frame_ready) {
        show_frame();
    }
    return 16;
}

const viper_app_t app = {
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

duke3d::Status duke3d::status() {
    Status s;
    if (!g) {
        return s;
    }
    s.open = true;
    s.running = g->state == State::Running && g->thread_started;
    if (g->state == State::Message) {
        s.message = g->message;
    }
    if (s.running) {
        // (read while the engine waits for its turn, as it does between
        // loop()s, so nothing changes under it)
        s.mode = duke_game_mode();
        s.demo = duke_game_recstat() == 2;
        duke_game_level(&s.volume, &s.level);
    }
    s.frames = g->frames;
    s.heap_used = duke_heap_used();
    s.heap_peak = duke_heap_peak();
    return s;
}

// ---- the platform the engine calls (duke_platform.h) ----------------------------

extern "C" {

uint8_t *duke_video_mode(int width, int height) {
    g->width = width;
    g->height = height;
    g->screen.assign(static_cast<size_t>(width) * height, 0);
    g->palette_dirty = true;
    return g->screen.data();
}

void duke_video_set_palette(const uint8_t rgb[768]) {
    for (int i = 0; i < 256; i++) {
        g->palette[i] = VIPER_RGB565(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]);
    }
    g->palette_dirty = true;
}

void duke_video_present(void) {
    g->frame_ready = true;
    yield_frame();
}

void duke_idle(void) { yield_frame(); }

int duke_next_key(int *code, int *down) {
    if (g->key_read >= g->keys.size()) {
        return 0;
    }
    *code = g->keys[g->key_read].code;
    *down = g->keys[g->key_read].down ? 1 : 0;
    g->key_read++;
    return 1;
}

uint32_t duke_ticks_ms(void) {
    if (!g) {
        return 0;
    }
    if (++g->clock_reads > kClockReadsPerWait) { // (only the engine thread reads it)
        yield_frame();                           // waiting on the clock (kClockReadsPerWait)
    }
    return g->ticks;
}

void duke_quit(int code, const char *message) {
    // An error's message (the game's Error()); a plain exit() has none, and
    // closes the app
    g->error = message && message[0] ? message : "";
    if (code != 0 && g->error.empty()) {
        g->error = "Stopped (code " + std::to_string(code) + ")";
    }
    longjmp(g->engine_exit, 1);
}

} // extern "C"

VIPER_APP(app)
