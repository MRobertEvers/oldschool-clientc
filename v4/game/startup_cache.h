#ifndef V4_GAME_STARTUP_CACHE_H
#define V4_GAME_STARTUP_CACHE_H

/* What startup reads of the cache once the configs are there, for each format of cache. startup.c
 * does all else. */

struct GameCore;
struct ToriRS_Task;

/* Of the rest: GameCore.final_startup_percent. */
enum
{
    STARTUP_FONTS_LOADED = 50,
    STARTUP_MAP_LOADED = 80
};

/* The types of the variables, and all that is not waited for afterwards: interfaces, scripts,
 * fonts. startup_dat1.c: 2004; startup_dat2.c: Old School. */
struct ToriRS_Task*
CreateTask_ReadDat1(struct GameCore* core);
struct ToriRS_Task*
CreateTask_ReadDat2(struct GameCore* core);
int
GameCore_GetDat1InterfacesPercent(struct GameCore const* core);
int
GameCore_GetDat2InterfacesPercent(struct GameCore const* core);

/* What the bar says meanwhile: the archives' names in the revision's [preload:] rows. */
struct StartupWords
{
    char const* configs;
    char const* interfaces;
    char const* fonts;
    char const* map;
    char const* sprites;
};
extern struct StartupWords const k_words_dat1;
extern struct StartupWords const k_words_dat2;

#endif
