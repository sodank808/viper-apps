#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <stdint.h>

extern "C" {
#include <noftypes.h>
#include <bitmap.h>
#include <nofconfig.h>
#include <event.h>
#include <log.h>
#include <nes.h>
#include <nes_pal.h>
#include <nesinput.h>
#include <osd.h>
#include <nes/nesstate.h>
}

#include "nes_emu_host.hpp"

#define  DEFAULT_WIDTH        256
#define  DEFAULT_HEIGHT       NES_VISIBLE_HEIGHT

//Seemingly, this will be called only once. Should call func with a freq of frequency,
extern "C" int osd_installtimer(int frequency, void *func, int funcsize, void *counter, int countersize)
{
  return 0;
}

/*
** Audio
*/
static void (*audio_callback)(void *buffer, int length) = NULL;

// The APU is emulated per output sample (length counters and DMC IRQs advance
// with each one), so the number of samples per frame is part of the emulation.
// It comes from this fixed rate, not from what the host reports: a board whose
// audio engine is missing reports 0, and one that caps the rate would run the
// APU at a different speed. init_nes() asks the host to play at this rate.
static constexpr int NES_AUDIO_RATE = 32768;
static constexpr int num_channels = 2; // apu_process writes each sample twice (L, R)
static int num_samples = 0;           // samples per channel per frame
static int num_bytes = 0;             // bytes per channel per frame
static int16_t *audio_frame = nullptr;
static size_t audio_frame_capacity = 0; // in bytes

// Make sure audio_frame holds one frame of stereo audio at the current
// num_samples. PAL (50 Hz) frames are longer than NTSC (60 Hz) ones, so the
// buffer has to be sized for the longest frame or grown when the rate changes.
static void ensure_audio_frame_capacity() {
  size_t needed = num_samples * num_channels * sizeof(int16_t);
  if (audio_frame != nullptr && audio_frame_capacity >= needed) return;
  free(audio_frame);
  audio_frame = (int16_t*)malloc(needed);
  audio_frame_capacity = audio_frame ? needed : 0;
}

extern "C" void do_audio_frame() {
  if (audio_callback == NULL || audio_frame == nullptr) return;
  audio_callback(audio_frame, num_samples);
  // paced by the host (the firmware's audio stream)
  nes_emu::host().play_frame_audio(audio_frame, num_samples);
}

extern "C" void osd_setsound(void (*playfunc)(void *buffer, int length))
{
  //Indicates we should call playfunc() to get more data.
  audio_callback = playfunc;
}

static void osd_stopsound(void)
{
  free(audio_frame);
  audio_frame = nullptr;
  audio_frame_capacity = 0;
  audio_callback = NULL;
}


static int osd_init_sound(void) {
  num_samples = NES_AUDIO_RATE / NES_REFRESH_RATE;
  num_bytes = num_samples * sizeof(int16_t);
  ensure_audio_frame_capacity();
  audio_callback = NULL;
  return 0;
}

// Samples the APU runs per frame at this refresh rate (nes_frame_us())
extern "C" int nes_samples_per_frame(int refresh_rate) { return NES_AUDIO_RATE / refresh_rate; }
extern "C" int nes_audio_rate() { return NES_AUDIO_RATE; }

extern "C" void osd_getsoundinfo(sndinfo_t *info)
{
  info->sample_rate = NES_AUDIO_RATE;
  info->bps = 16;
}

/*
** Video
*/

static int init(int width, int height);
static void shutdown(void);
static int set_mode(int width, int height);
static void set_palette(rgb_t *pal);
static void clear(uint8 color);
static bitmap_t *lock_write(void);
static void flush(void);
static void free_write(int num_dirties, rect_t *dirty_rects);
static void invalidate_rect(rect_t *dirty_rect);

viddriver_t sdlDriver =
  {
    "Simple DirectMedia Layer",         /* name */
    init,          /* init */
    shutdown,      /* shutdown */
    set_mode,      /* set_mode */
    set_palette,   /* set_palette */
    clear,         /* clear */
    lock_write,    /* lock_write */
    flush,         /* flush */
    free_write,    /* free_write */
    nullptr,   /* custom_blit: disabled*/
    invalidate_rect, /* invalidate_rect */
    false          /* invalidate flag */
  };

bitmap_t *myBitmap;

void osd_getvideoinfo(vidinfo_t *info)
{
  info->default_width = DEFAULT_WIDTH;
  info->default_height = DEFAULT_HEIGHT;
  info->driver = &sdlDriver;
}

/* flip between full screen and windowed */
void osd_togglefullscreen(int code)
{
}

/* initialise video */
static int init(int width, int height)
{
  return 0;
}

static void shutdown(void)
{
}

/* set a video mode */
static int set_mode(int width, int height)
{
  return 0;
}

uint16 *myPalette = nullptr;

/* copy nes palette over to hardware */
static void set_palette(rgb_t *pal)
{
  uint16 c;

  int i;

  myPalette = (uint16_t*)_my_malloc(256 * sizeof(uint16));

  for (i = 0; i < 256; i++)
    {
      c = nes_emu::rgb565(pal[i].r, pal[i].g, pal[i].b);
      myPalette[i]= c;
    }

}

uint16_t* get_nes_palette() {
  return (uint16_t*)myPalette;
}

/* clear all frames to a particular color */
static void clear(uint8 color)
{
}

/* acquire the directbuffer for writing: vid_init() only asks to clear and log
** it (drawn frames go in the host's buffer, nes_begin_frame()), so it's a
** bitmap over one dummy line */
static bitmap_t *lock_write(void)
{
  static uint8 dummy_line[DEFAULT_WIDTH];
  myBitmap = bmp_createhw(dummy_line, DEFAULT_WIDTH, DEFAULT_HEIGHT, 0);
  if (myBitmap) {
    myBitmap->hardware = true; // not ours to free
  }
  return myBitmap;
}

/* release the resource */
static void free_write(int num_dirties, rect_t *dirty_rects)
{
  bmp_destroy(&myBitmap);
}

static void flush(void) {
  nes_end_frame();
}

static void invalidate_rect(rect_t *dirty_rect) {
  (void)dirty_rect; // every drawn frame is presented whole
}

/*
** Input: nes.cpp latches both pads at the start of every frame (nes_setpads).
** The old osd_getinput() turned buttons into nofrendo events from the video
** path, so it ran only on presented frames, and its 16-bit mask left the
** soft- and hard-reset event bits "pressed": the first launch after boot reset
** the console twice during setup and later launches didn't.
*/

// cppcheck-suppress constParameterPointer
extern "C" void osd_getmouse(int *x, int *y, int *button)
{
}

/*
** Shutdown
*/

/* this is at the bottom, to eliminate warnings */
extern "C" void osd_shutdown()
{
  osd_stopsound();
}

static int logprint(const char *string)
{
  return printf("%s", string);
}

/*
** Startup
*/
// Boot state overrides: forceConsoleReset is defined in nofrendo/nes/nes.c. It must
// be defined in C, where nofrendo's bool is a 4-byte enum, not a 1-byte C++ bool.

int osd_init()
{
  log_chain_logfunc(logprint);
  osd_init_sound();
  return 0;
}

extern "C" void osd_refresh_rate(int refresh_rate)
{
  num_samples = NES_AUDIO_RATE / refresh_rate;
  num_bytes = num_samples * sizeof(int16_t);
  ensure_audio_frame_capacity();
}