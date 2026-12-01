/* Viper: what the music player took from prboom. These files are Chocolate
 * Doom's OPL MIDI player, as Viper's Doom app has them
 * (../../../doom/main/prboom/: opl*, dbopl*, midifile*, oplplayer*), with
 * their prboom headers replaced by this one; their other changes for Duke
 * are marked "Viper:". The player's instruments come from the GRP's
 * D3DTIMBR.TMB, converted (audiolib/music.c), in place of Doom's GENMIDI.
 * (Doom, Wolfenstein 3D and this app each carry dbopl now: a reason to make
 * it a library in the SDK.) */
#ifndef MUSIC_PORT_H
#define MUSIC_PORT_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef uint8_t byte;
typedef int boolean;

/* prboom's log, quiet here: the player only warns about odd songs */
#define LO_WARN 0
#define LO_ERROR 1
#define LO_INFO 2
#define lprintf(level, ...) ((void)(level))

/* A fatal error in the player: the music stops, the game goes on
   (audiolib/music.c) */
void duke_music_fatal(const char *message);
#define I_Error(...) duke_music_fatal("OPL music error")

/* The GRP's files are little-endian, as the S3 and the simulator's hosts */
#define doom_htows(x) (x)

/* The instruments, in GENMIDI's layout ("#OPL_II#" and 175 of them), made
   from D3DTIMBR.TMB by MUSIC_RegisterTimbreBank(); NULL until then */
extern const byte *duke_music_genmidi;

#endif
