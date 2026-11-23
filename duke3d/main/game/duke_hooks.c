/* Viper: what the app reads of the game's state, for its tests and status
 * (duke_platform.h). The app's C++ can't name the game's globals (they're
 * prefixed, engine/duke_names.h), so these do it on this side. */
#include "duke3d.h"

#include "duke_platform.h"

int duke_game_mode(void)
{
    /* (ps[] is allocated when the engine starts, game/duke_tables.c) */
    return ps ? ps[myconnectindex].gm : 0;
}

int duke_game_recstat(void)
{
    return ud.recstat;
}

void duke_game_level(int *volume, int *level)
{
    *volume = ud.volume_number;
    *level = ud.level_number;
}
