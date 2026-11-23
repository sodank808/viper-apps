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

// Milliseconds since the app started
uint32_t duke_ticks_ms(void);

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

// The engine's memory (duke_libc.c): every block the engine allocated is
// listed, and so is every file it opened, so that duke_libc_release() frees
// and closes them all once the engine has stopped, wherever it was
void duke_libc_release(void);
size_t duke_heap_used(void);
size_t duke_heap_peak(void);

#ifdef __cplusplus
}
#endif

#endif
