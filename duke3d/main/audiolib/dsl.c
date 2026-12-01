/*
 * Viper: the audiolib's output driver (DSL). It was an SDL audio callback in
 * jkirsons' ESP32 port, which SDL called from its own thread to mix the next
 * page. On Viper the mixer runs on the engine's thread instead: the app asks
 * for samples (duke_sound_render(), from ../duke_sound.cpp, each time the
 * engine hands it the turn), and this runs the mixer's callback a page at a
 * time to make them. So the mixer and the game's sound calls are only ever
 * on one thread, and need no locks.
 */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "dsl.h"
#include "util.h"
#include "duke_platform.h"

extern int MV_MixPage; /* multivoc.c: the page the callback just mixed */

static int DSL_ErrorCode = DSL_Ok;

static char *buffer_start;          /* the mixer's pages */
static int page_bytes;              /* one page */
static unsigned sample_rate;
static int mix_mode;
static void (*mix_page)(void);      /* MV_ServiceVoc(): mixes the next page */
static int playing;
static const int16_t *page;         /* the page being handed out */
static int page_left;               /* samples left in it */

char *DSL_ErrorString( int ErrorNumber )
{
	/* (if, not switch: a switch this size becomes a jump table, addresses
	   in .rodata that the device's linker can't relocate in an app) */
	if (ErrorNumber == DSL_Warning || ErrorNumber == DSL_Error)
		return DSL_ErrorString(DSL_ErrorCode);
	if (ErrorNumber == DSL_Ok)
		return "Sound driver ok.";
	if (ErrorNumber == DSL_SDLInitFailure)
		return "Sound driver failed.";
	if (ErrorNumber == DSL_MixerActive)
		return "Sound already playing.";
	if (ErrorNumber == DSL_MixerInitFailure)
		return "The mixer's format isn't 16-bit mono.";
	return "Unknown sound driver error.";
}

int DSL_Init( void )
{
	DSL_ErrorCode = DSL_Ok;
	return DSL_Ok;
}

void DSL_Shutdown( void )
{
	DSL_StopPlayback();
}

int   DSL_BeginBufferedPlayback( char *BufferStart,
      int BufferSize, int NumDivisions, unsigned SampleRate,
      int MixMode, void ( *CallBackFunc )( void ) )
{
	if (playing) {
		DSL_ErrorCode = DSL_MixerActive;
		return DSL_Error;
	}
	/* The game asks for 16-bit mono (config.c forces it); the app's ring
	   takes that */
	if (MixMode != SIXTEEN_BIT) {
		DSL_ErrorCode = DSL_MixerInitFailure;
		return DSL_Error;
	}
	buffer_start = BufferStart;
	page_bytes = BufferSize / NumDivisions;
	sample_rate = SampleRate;
	mix_mode = MixMode;
	mix_page = CallBackFunc;
	page = NULL;
	page_left = 0;
	playing = 1;
	return DSL_Ok;
}

void DSL_StopPlayback( void )
{
	playing = 0;
	mix_page = NULL;
	page = NULL;
	page_left = 0;
}

unsigned DSL_GetPlaybackRate( void )
{
	return sample_rate;
}

uint32_t DisableInterrupts( void )
{
	return 0;
}

void RestoreInterrupts( uint32_t flags )
{
}

/* Viper: the mixer's next `count` samples (16-bit mono, at
   duke_sound_rate()), a page at a time; silence when it isn't playing */
int duke_sound_render(int16_t *mono, int count)
{
	int done = 0;
	if (!playing || mix_page == NULL) {
		memset(mono, 0, count * sizeof(int16_t));
		return 0;
	}
	while (done < count) {
		int n;
		if (page_left == 0) {
			mix_page();
			page = (const int16_t *)(buffer_start + MV_MixPage * page_bytes);
			page_left = page_bytes / (int)sizeof(int16_t);
		}
		n = count - done < page_left ? count - done : page_left;
		memcpy(mono + done, page, n * sizeof(int16_t));
		page += n;
		page_left -= n;
		done += n;
	}
	/* The music, on top (audiolib/music.c) */
	duke_music_render(mono, count, sample_rate);
	return 1;
}

unsigned duke_sound_rate(void)
{
	return playing ? sample_rate : 0;
}
