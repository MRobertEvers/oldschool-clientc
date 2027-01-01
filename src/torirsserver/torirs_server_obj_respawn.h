#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_OBJ_RESPAWN_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_OBJ_RESPAWN_H

/*
 * How long a taken map spawn stays away, in ticks on an empty world.
 *
 * It belongs to the spawn point, not to the item: snape grass is back in 7 or 8
 * ticks at 1736,3168, 21 or 22 at 2917,3274 and 23 by Hosidius (RSProx, the
 * interval from obj_del to obj_add on 1,550 sessions). The recorded worlds are
 * busy, so a 100 reads 74 to 92; each rate here is the round number whose 82 in
 * 100 comes nearest. Everything not listed is 100.
 */
struct ToriRSServerObjRespawn
{
    int x;
    int z;
    int level;
    int ticks;
};

enum
{
    TORIRSSERVER_OBJ_RESPAWN_TICKS = 100,
    /* The Varlamore countryside round Civitas illa Fortis: 16 of the 17 spawn
     * points recorded there are back in 23 to 29. */
    TORIRSSERVER_OBJ_RESPAWN_VARLAMORE_TICKS = 30,
    TORIRSSERVER_OBJ_RESPAWN_VARLAMORE_X1 = 1472,
    TORIRSSERVER_OBJ_RESPAWN_VARLAMORE_Z1 = 2944,
    TORIRSSERVER_OBJ_RESPAWN_VARLAMORE_X2 = 1791,
    TORIRSSERVER_OBJ_RESPAWN_VARLAMORE_Z2 = 3135,
};

static const struct ToriRSServerObjRespawn k_ToriRSServer_ObjRespawns[] = {
    { 1376, 3503,  0, 30  }, /* strawberry */
    { 1736, 3168,  0, 10  }, /* snape_grass */
    { 1835, 3638,  0, 30  }, /* snape_grass */
    { 1835, 3640,  0, 30  }, /* snape_grass */
    { 1836, 3638,  0, 30  }, /* snape_grass */
    { 1836, 3643,  0, 30  }, /* snape_grass */
    { 1837, 3642,  0, 30  }, /* snape_grass */
    { 1838, 3644,  0, 30  }, /* snape_grass */
    { 1840, 3644,  0, 30  }, /* snape_grass */
    { 1840, 3645,  0, 30  }, /* snape_grass */
    { 2336, 3316,  0, 30  }, /* red_spiders_eggs */
    { 2338, 3313,  0, 30  }, /* red_spiders_eggs */
    { 2339, 3309,  0, 30  }, /* red_spiders_eggs */
    { 2340, 3312,  0, 30  }, /* red_spiders_eggs */
    { 2343, 3313,  0, 30  }, /* red_spiders_eggs */
    { 2346, 3310,  0, 30  }, /* red_spiders_eggs */
    { 2510, 3090,  0, 8   }, /* jangerberries */
    { 2516, 3086,  0, 8   }, /* jangerberries */
    { 2517, 3082,  0, 8   }, /* jangerberries */
    { 2584, 2966,  0, 150 }, /* tomato */
    { 2713, 4913,  0, 8   }, /* golem_golemkey */
    { 2836, 10226, 0, 8   }, /* dwarf_perfect_right_boot */
    { 2838, 10220, 0, 8   }, /* dwarf_perfect_left_boot */
    { 2893, 3561,  0, 10  }, /* death_cannonball_yellow */
    { 2893, 3562,  0, 10  }, /* death_cannonball_green */
    { 2893, 3563,  0, 10  }, /* death_cannonball_purple */
    { 2893, 3564,  0, 10  }, /* death_cannonball_blue */
    { 2893, 3565,  0, 10  }, /* death_cannonball_red */
    { 2917, 3274,  0, 30  }, /* snape_grass */
    { 2930, 3515,  0, 15  }, /* wine_of_zamorak */
    { 3016, 3229,  0, 8   }, /* piratetreasure_apron */
    { 3018, 10353, 0, 6   }, /* fake_wine_of_zamorak */
    { 3077, 3441,  0, 75  }, /* cooked_meat */
    { 3080, 3443,  0, 75  }, /* cooked_meat */
    { 3097, 3486,  0, 30  }, /* leather_gloves */
    { 3287, 2754,  1, 8   }, /* ics_little_bookofembalming */
    { 3479, 3092,  0, 8   }, /* golem_letter */
    { 3572, 3312,  0, 30  }, /* spade */
};

#endif
