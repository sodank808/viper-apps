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

int duke_game_menu(void)
{
    return current_menu;
}

int duke_game_menu_choice(void)
{
    return probey;
}

void duke_game_player(duke_player_t *out)
{
    struct player_struct *p;
    memset(out, 0, sizeof(*out));
    if (ps == NULL || sprite == NULL)
        return;
    p = &ps[myconnectindex];
    out->x = p->posx;
    out->y = p->posy;
    out->z = p->posz;
    out->ang = p->ang;
    out->horiz = p->horiz + p->horizoff;
    out->weapon = p->curr_weapon;
    out->ammo = p->ammo_amount[p->curr_weapon];
    out->health = p->i >= 0 ? sprite[p->i].extra : 0;
    out->map = ud.overhead_on;
}

void duke_game_save_config(void)
{
    /* What the game's own Quit does last (ShutDown()), for the app's close */
    CONFIG_WriteSetup();
}

void duke_game_tilt_view(int ang)
{
    /* What a hit or a death does to the view (rotscrnang, which the game
       then eases back to 0), for the tests: the tilted screen is drawn into
       a 320x320 tile (displayrooms()) */
    if (ps != NULL)
        ps[myconnectindex].rotscrnang = (short)ang;
}
