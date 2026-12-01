// What the engine needs from the app: the screen, the palette, the keys and
// the clock. The engine's driver (engine/display.c, in place of SDL) calls
// these, and the app (duke_app.cpp) implements them.
#ifndef DUKE_PLATFORM_H
#define DUKE_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The 8-bit screen the engine draws into, width x height, one byte a pixel
// and no padding between rows; NULL when the app can't show that size
uint8_t *duke_video_mode(int width, int height);
// The palette: 256 colors, 8-bit red, green and blue
void duke_video_set_palette(const uint8_t rgb[768]);
// The engine has finished a frame: the app shows it, and the engine waits
// for the next one
void duke_video_present(void);
// The engine is waiting (for a key, the clock, a fade): the app's turn
void duke_idle(void);

// The next key event, as a DOS scan code (0xE0xx for an extended key) and
// whether it went down or up; 0 when there are none left this frame
int duke_next_key(int *code, int *down);

// Milliseconds since the app started, less the time spent reading the GRP
// (the game's clock: duke_read_time())
uint32_t duke_ticks_ms(void);
// Microseconds, for timing (viper_time_us())
uint64_t duke_time_us(void);
// Time spent reading the GRP, which the game's clock leaves out
// (engine/filesystem.c's kread())
void duke_read_time(uint64_t us);

// Tiles read from the GRP into the cache, ever, and their bytes
// (engine/tiles.c's loadtile(), for the app's performance log)
extern uint32_t duke_tile_loads;
extern uint32_t duke_tile_load_bytes;
// Files the game opened by name (TCkopen4load()), ever, and the time it took
extern uint32_t duke_file_opens;
extern uint64_t duke_file_open_us;

// Leaves the engine for the app: an error's message (or NULL), back to the
// top of the engine's thread (duke_app.cpp). The game's Error() and exit()
// come here.
void duke_quit(int code, const char *message) __attribute__((noreturn));

// ---- the other way: what the app asks of the engine's side --------------------

// The game's main(), which the app runs on the engine's thread
int duke_main(int argc, char **argv);

// The game's state (game/duke_hooks.c): its mode (MODE_MENU 1, MODE_DEMO 2,
// MODE_GAME 4, ... in game/duke3d.h), whether it's recording or playing a
// demo (ud.recstat: 2 plays one), and the episode and level, from 0
int duke_game_mode(void);
int duke_game_recstat(void);
void duke_game_level(int *volume, int *level);
// The menu that's open (menues.c's current_menu): 360 to 369 type a saved
// game's name
int duke_game_menu(void);
// The menu's highlighted item, from 0 (probey)
int duke_game_menu_choice(void);
// The player, for the tests: where and which way it is, what it holds
typedef struct {
    int32_t x, y, z; // posx, posy, posz
    int ang;         // 0 to 2047
    int horiz;       // where it looks, up and down (horiz + horizoff)
    int weapon;      // curr_weapon (1 is the pistol)
    int ammo;        // for that weapon
    int health;
    int map; // ud.overhead_on: the map is showing
} duke_player_t;
void duke_game_player(duke_player_t *out);
// Tilts the player's view by `ang` (out of 2048), as a hit does; the game
// eases it back. For the tests
void duke_game_tilt_view(int ang);
// Writes the config (settings changed in the menus), as the game's Quit does;
// the app calls it on the engine's thread when it closes
void duke_game_save_config(void);

// The engine's memory (duke_memory.cpp): an arena over the firmware's
// scratch loan, with the heap behind it. duke_memory_init() sets it up before
// the engine starts; duke_libc_release() (duke_libc.c) frees every block and
// closes every file the engine opened, once it has stopped, wherever it was.
int duke_memory_init(void);
void duke_memory_shutdown(void);
void duke_libc_release(void);
// What the tile cache can take: the arena's largest free block, less some
// room for what's allocated after it (engine/tiles.c)
// The tile cache's block: the bigger of the arena's (as above) and one from
// the heap that leaves the system enough, at most `most` bytes; its size in
// *size. NULL when there's no room. Freed with the rest at shutdown
void *duke_memory_cache_alloc(size_t *size, size_t most);
size_t duke_memory_cache_size(void);
size_t duke_heap_used(void);
size_t duke_heap_peak(void);
typedef struct {
    size_t arena_size; // the arena (0 without one)
    size_t arena_used;
    size_t arena_peak;
    size_t heap_used; // blocks from the heap, when the arena was full
    size_t heap_peak;
    int arena_borrowed; // the firmware's scratch loan (else malloc()'s)
} duke_memory_stats_t;
void duke_memory_stats(duke_memory_stats_t *stats);

// Sound (audiolib/dsl.c, the mixer's driver): the mixer's next samples,
// 16-bit mono at duke_sound_rate() (0 until the game starts its sound)
int duke_sound_render(int16_t *mono, int count);
unsigned duke_sound_rate(void);
// The music's next `count` samples at `rate`, added to `mono` (audiolib/
// music.c: the game's MIDI songs on an emulated OPL2); duke_sound_render()
// calls it
void duke_music_render(int16_t *mono, int count, unsigned rate);
// Whether a song is playing (and not paused or silent), for the tests
int duke_music_playing(void);
// The ring the audio tap reads (duke_sound.cpp): set up with the app, filled
// on the engine's thread each time it hands loop() the turn
void duke_sound_start(void);
void duke_sound_stop(void);
void duke_sound_fill(void);

// The big tables (wall[], sprite[], hittype[], ...), from the arena, zeroed
// (game/duke_tables.c); after duke_memory_init()
void duke_tables_alloc(void);

#ifdef __cplusplus
}
#endif

#endif
