// What the engine needs from the app: the screen, the palette, the keys and
// the clock. The engine's driver (engine/display.c, in place of SDL) calls
// these, and the app (duke_app.cpp) implements them.
#ifndef DUKE_PLATFORM_H
#define DUKE_PLATFORM_H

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

#ifdef __cplusplus
}
#endif

#endif
