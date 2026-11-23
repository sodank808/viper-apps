/* Viper: the big tables, allocated from the scratch arena (zeroed, as static
 * tables were) rather than static, so the app's own image fits in the PSRAM a
 * device has free (DESIGN.md, "Memory budget"). The app calls this at the top
 * of the engine's thread, after duke_memory_init(): the CON compiler borrows
 * sprite[] and sector[] for its labels, so they must be there first. */
#include "duke3d.h"

#include "duke_platform.h"

void duke_engine_tables_alloc(void); /* engine.c */

static void *table(size_t count, size_t size, const char *name)
{
    void *p = calloc(count, size);
    if (p == NULL)
        Error(EXIT_FAILURE, "Out of memory for %s (%u KB)\n", name,
              (unsigned)((count * size) >> 10));
    return p;
}

void duke_tables_alloc(void)
{
    duke_engine_tables_alloc();
    hittype = (struct weaponhit *)table(MAXSPRITES, sizeof(struct weaponhit), "hittype[]");
    script = (int32_t *)table(MAXSCRIPTSIZE, sizeof(int32_t), "script[]");
    actorscrptr = (int32_t **)table(MAXTILES, sizeof(int32_t *), "actorscrptr[]");
    inputfifo = (input (*)[MAXPLAYERS])table(MOVEFIFOSIZ, sizeof(*inputfifo), "inputfifo[]");
    recsync = (input *)table(RECSYNCBUFSIZ, sizeof(input), "recsync[]");
    ps = (struct player_struct *)table(MAXPLAYERS, sizeof(struct player_struct), "ps[]");
    SoundOwner = (SOUNDOWNER (*)[4])table(NUM_SOUNDS, sizeof(*SoundOwner), "SoundOwner[]");
    fta_quotes = (char (*)[64])table(NUMOFFIRSTTIMEACTIVE, sizeof(*fta_quotes), "fta_quotes[]");
    oldipos = (int32_t *)table(MAXINTERPOLATIONS, sizeof(int32_t), "oldipos[]");
    bakipos = (int32_t *)table(MAXINTERPOLATIONS, sizeof(int32_t), "bakipos[]");
    msx = (int32_t *)table(2048, sizeof(int32_t), "msx[]");
    msy = (int32_t *)table(2048, sizeof(int32_t), "msy[]");
}
