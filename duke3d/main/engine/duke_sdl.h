/* Viper: the little of SDL the game still names, in place of <SDL.h>. The
 * engine's driver (display.c) talks to the app through duke_platform.h; these
 * are the calls left in the game's code, which do nothing on Viper. */
#ifndef DUKE_SDL_H
#define DUKE_SDL_H

#include <stdint.h>

typedef uint8_t Uint8;
typedef uint16_t Uint16;
typedef uint32_t Uint32;
typedef int16_t Sint16;
typedef int32_t Sint32;

typedef struct SDL_Surface SDL_Surface;

#define SDL_INIT_VIDEO 0x00000020u
#define SDL_GRAB_QUERY (-1)
#define SDL_GRAB_OFF 0
#define SDL_GRAB_ON 1

/* The ESP32 port's lock around the SD card's SPI bus, shared with its LCD */
static inline void SDL_LockDisplay(void) {}
static inline void SDL_UnlockDisplay(void) {}

static inline int SDL_WM_GrabInput(int mode) { (void)mode; return SDL_GRAB_OFF; }
static inline int SDL_ShowCursor(int toggle) { (void)toggle; return 0; }
static inline void SDL_QuitSubSystem(Uint32 flags) { (void)flags; }
static inline void SDL_Quit(void) {}

/* The audiolib's reverb lock. Viper mixes on the engine's thread, which is
 * the only one that touches the mixer, so there's nothing to lock. */
typedef struct SDL_mutex SDL_mutex;
static inline SDL_mutex *SDL_CreateMutex(void) { return (SDL_mutex *)0; }
static inline void SDL_DestroyMutex(SDL_mutex *m) { (void)m; }
static inline int SDL_mutexP(SDL_mutex *m) { (void)m; return 0; }
static inline int SDL_mutexV(SDL_mutex *m) { (void)m; return 0; }

#endif
