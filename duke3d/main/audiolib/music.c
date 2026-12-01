/*
 * Viper: Duke's music. It was nomusic.c (stubs: the SDL ports played the
 * songs through SDL_mixer, the ESP32 ports not at all). The songs are MIDI
 * files in the GRP; Chocolate Doom's OPL player (../music/: a MIDI file
 * reader, the OPL voices and dbopl, as Viper's Doom has them) plays them
 * with the instruments Duke's own Adlib driver used, the GRP's
 * D3DTIMBR.TMB, converted to the player's GENMIDI layout. audiolib/dsl.c
 * mixes the player's output in with the sound effects, a page at a time, on
 * the engine's thread, where the game's MUSIC_ calls come from too.
 */
#include <stdlib.h>
#include <string.h>

#include "music.h"
#include "filesystem.h"
#include "oplplayer.h"
#include "duke_platform.h"

/* Shared with the player (../music/music_port.h, which Duke's own headers
   can't sit beside: both define boolean) */
extern const uint8_t *duke_music_genmidi;
void duke_music_fatal(const char *message);

/* ---- the instruments ------------------------------------------------- */

/* Apogee's Adlib timbre (al_midi.c's TIMBRE): an OPL2 voice's registers,
   [0] for the modulator and [1] for the carrier, 13 uint8_ts. The bank is 256
   of them: the 128 General MIDI programs, then the drums by key (128 +
   key) */
typedef struct {
    uint8_t savek[2];   /* 0x20: tremolo, vibrato, sustain, KSR, multiple */
    uint8_t level[2];   /* 0x40: key scale level, total level */
    uint8_t env1[2];    /* 0x60: attack, decay */
    uint8_t env2[2];    /* 0x80: sustain level, release */
    uint8_t wave[2];    /* 0xE0: waveform */
    uint8_t feedback;   /* 0xC0: feedback, connection */
    int8_t transpose;   /* semitones; a drum's key */
    int8_t velocity;    /* (unused here) */
} timbre_t;

enum {
    kTimbreSize = 13,
    kInstruments = 128,
    kDrumFirst = 35, /* GENMIDI's drums: keys 35 to 81 */
    kDrumLast = 81,
    kGenmidiInstrSize = 36,
    kGenmidiSize = 8 + (kInstruments + kDrumLast - kDrumFirst + 1) * kGenmidiInstrSize,
};

static uint8_t genmidi[kGenmidiSize];
const uint8_t *duke_music_genmidi;

/* One GENMIDI instrument: flags, fine tuning, fixed note, then the voice
   (modulator: tremolo, attack, sustain, waveform, scale, level; feedback;
   carrier: the same; unused; the note offset, little-endian), and an
   unused second voice */
static void put_instrument(uint8_t *out, const uint8_t *in, int fixed)
{
    timbre_t t;
    uint8_t *v = out + 4;
    int i;
    memcpy(&t, in, kTimbreSize);
    memset(out, 0, kGenmidiInstrSize);
    out[0] = fixed ? 1 : 0; /* GENMIDI_FLAG_FIXED */
    out[2] = 128;           /* fine tuning: none */
    /* Apogee's driver plays a program's notes at key + transpose and a
       drum at its transpose (each less 12, in notes counted from its block
       0's C, which is MIDI's 12): in MIDI's numbering, that's these */
    out[3] = fixed ? (uint8_t)t.transpose : 0;
    for (i = 0; i < 2; i++) {
        uint8_t *op = v + (i == 0 ? 0 : 7);
        op[0] = t.savek[i];
        op[1] = t.env1[i];
        op[2] = t.env2[i];
        op[3] = t.wave[i];
        op[4] = t.level[i] & 0xc0;
        op[5] = t.level[i] & 0x3f;
    }
    v[6] = t.feedback;
    {
        const int16_t offset = fixed ? 0 : t.transpose;
        v[14] = (uint8_t)(offset & 0xff);
        v[15] = (uint8_t)((offset >> 8) & 0xff);
    }
}

void MUSIC_RegisterTimbreBank(unsigned char *timbres)
{
    int i;
    memcpy(genmidi, "#OPL_II#", 8);
    for (i = 0; i < kInstruments; i++)
        put_instrument(genmidi + 8 + i * kGenmidiInstrSize, timbres + i * kTimbreSize, 0);
    for (i = kDrumFirst; i <= kDrumLast; i++)
        put_instrument(genmidi + 8 + (kInstruments + i - kDrumFirst) * kGenmidiInstrSize,
                       timbres + (128 + i) * kTimbreSize, 1);
    duke_music_genmidi = genmidi;
}

/* ---- the player -------------------------------------------------------- */

static const music_player_t *player = &opl_synth_player;
static unsigned player_rate; /* the rate it was started at; 0 when it isn't */
static int volume = 255;     /* 0 to 255, the game's */
static int looping = 1;
static int paused;
static const void *song;  /* the player's handle */
static uint8_t *song_data; /* the MIDI file, which the song reads */

void duke_music_fatal(const char *message)
{
    printf("%s\n", message);
}

/* Starts the player at the sound effects' rate, once there are instruments */
static int player_ready(unsigned rate)
{
    if (rate == 0 || duke_music_genmidi == NULL)
        return 0;
    if (player_rate == rate)
        return 1;
    if (player_rate != 0) {
        player->shutdown();
        player_rate = 0;
    }
    if (!player->init((int)rate))
        return 0;
    player_rate = rate;
    I_OPL_SetMusicVolumeFine(volume * 127 / 255);
    return 1;
}

static void drop_song(void)
{
    if (song) {
        player->stop();
        player->unregistersong(song);
        song = NULL;
    }
    free(song_data);
    song_data = NULL;
}

/* audiolib/dsl.c: the music's next `count` samples, mono at `rate`, added
   to `mono` */
void duke_music_render(int16_t *mono, int count, unsigned rate)
{
    static int16_t stereo[256 * 2];
    if (song == NULL || paused || volume == 0 || !player_ready(rate))
        return;
    while (count > 0) {
        const int n = count < 256 ? count : 256;
        int i;
        player->render(stereo, (unsigned)n);
        for (i = 0; i < n; i++) {
            /* (an OPL2's left and right are the same) */
            const int v = mono[i] + stereo[i * 2];
            mono[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        mono += n;
        count -= n;
    }
}

/* The game's music: plays `fileName` from the GRP, looping */
void PlayMusic(char *fileName)
{
    int32_t fil, len;
    drop_song();
    if (!player_ready(duke_sound_rate() ? duke_sound_rate() : 11000))
        return;
    fil = TCkopen4load(fileName, 0); /* a loose file beside the GRP, or the GRP's */
    if (fil == -1)
        return;
    len = kfilelength(fil);
    song_data = (uint8_t *)malloc(len > 0 ? (size_t)len : 1);
    if (song_data == NULL || kread(fil, song_data, len) != len) {
        kclose(fil);
        free(song_data);
        song_data = NULL;
        return;
    }
    kclose(fil);
    song = player->registersong(song_data, (unsigned)len);
    if (song == NULL) {
        free(song_data);
        song_data = NULL;
        return;
    }
    paused = 0;
    player->play(song, looping);
}

/* ---- the rest of the game's MUSIC_ calls -------------------------------- */

char *MUSIC_ErrorString(int ErrorNumber)
{
	return ErrorNumber == MUSIC_Ok ? "Music ok." : "Music error.";
}

int MUSIC_Init(int SoundCard, int Address)
{
	return MUSIC_Ok;
}

int MUSIC_Shutdown(void)
{
	drop_song();
	if (player_rate != 0) {
		player->shutdown();
		player_rate = 0;
	}
	return MUSIC_Ok;
}

void MUSIC_SetMaxFMMidiChannel(int channel)
{
}

void MUSIC_SetVolume(int v)
{
	volume = v < 0 ? 0 : v > 255 ? 255 : v;
	if (player_rate != 0)
		I_OPL_SetMusicVolumeFine(volume * 127 / 255);
}

void MUSIC_SetMidiChannelVolume(int channel, int volume)
{
}

void MUSIC_ResetMidiChannelVolumes(void)
{
}

int MUSIC_GetVolume(void)
{
	return volume;
}

void MUSIC_SetLoopFlag(int loopflag)
{
	looping = loopflag;
}

/* For the app's tests: a song is playing (duke_platform.h) */
int duke_music_playing(void)
{
	return song != NULL && !paused && volume > 0;
}

int MUSIC_SongPlaying(void)
{
	return song != NULL && !paused;
}

void MUSIC_Continue(void)
{
	if (song && paused) {
		player->resume();
		paused = 0;
	}
}

void MUSIC_Pause(void)
{
	if (song && !paused) {
		player->pause();
		paused = 1;
	}
}

int MUSIC_StopSong(void)
{
	drop_song();
	paused = 0;
	return MUSIC_Ok;
}

int MUSIC_PlaySong(char *data, int loopflag)
{
	return 0;
}

void MUSIC_SetContext(int context)
{
}

int MUSIC_GetContext(void)
{
	return 0;
}

void MUSIC_SetSongTick(uint32_t PositionInTicks)
{
}

void MUSIC_SetSongTime(uint32_t milliseconds)
{
}

void MUSIC_SetSongPosition(int measure, int beat, int tick)
{
}

void MUSIC_GetSongPosition(songposition *pos)
{
}

void MUSIC_GetSongLength(songposition *pos)
{
}

int MUSIC_FadeVolume(int tovolume, int milliseconds)
{
	return 0;
}

int MUSIC_FadeActive(void)
{
	return 0;
}

void MUSIC_StopFade(void)
{
}

void MUSIC_RerouteMidiChannel(int channel, int cdecl function( int event, int c1, int c2 ))
{
}
