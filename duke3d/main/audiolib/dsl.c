/*
 * Viper: the audiolib's output driver (DSL), which was an SDL audio callback
 * in jkirsons' ESP32 port. Phase 0 of ../../DESIGN.md has no sound yet: the
 * driver reports that there's no device, and the game plays on without
 * sound. Phase 4 puts the mixer's buffers through the app's audio ring here.
 */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "dsl.h"
#include "util.h"

static int DSL_ErrorCode = DSL_Ok;

char *DSL_ErrorString( int ErrorNumber )
{
	switch (ErrorNumber) {
		case DSL_Warning:
		case DSL_Error:
			return DSL_ErrorString(DSL_ErrorCode);
		case DSL_Ok:
			return "Sound driver ok.";
		case DSL_SDLInitFailure:
			return "No sound yet.";
		default:
			return "Unknown sound driver error.";
	}
}

int DSL_Init( void )
{
	/* Viper: no sound yet (phase 4) */
	DSL_ErrorCode = DSL_SDLInitFailure;
	return DSL_Error;
}

void DSL_Shutdown( void )
{
	DSL_StopPlayback();
}

int   DSL_BeginBufferedPlayback( char *BufferStart,
      int BufferSize, int NumDivisions, unsigned SampleRate,
      int MixMode, void ( *CallBackFunc )( void ) )
{
	DSL_ErrorCode = DSL_SDLInitFailure;
	return DSL_Error;
}

void DSL_StopPlayback( void )
{
}

unsigned DSL_GetPlaybackRate( void )
{
	return 0;
}

uint32_t DisableInterrupts( void )
{
	return 0;
}

void RestoreInterrupts( uint32_t flags )
{
}
