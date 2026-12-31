#ifndef V4_GAME_CACHE_READER_H
#define V4_GAME_CACHE_READER_H

/*
 * Reads the cache: it has v3's build cache (dat1: of 2004; dat2: Old School), which is a provider
 * of decoded records with its loaders. At startup it reads what every type is decoded from, and
 * gives that to Configs, which loads nothing itself.
 */
#include "engine/cache_mounts.h"
#include "engine/cache_provider.h"
#include "game/rs_healthbar.h"
#include "game/rs_hitsplat.h"
#include "game/rs_soundscape.h"
#include "world/wev.h"

#include <stdbool.h>
#include <stdint.h>

struct Configs;
struct Dat1SpriteName;
struct TaskWorkers;
struct ToriRS_LowMem;
struct ToriRS_ComponentPack;

/* How many of each stay in memory that nobody uses now. */
struct CacheLimits
{
    int models;
    int sprites;
    int map_squares;
    int locs;           /* their types */
    size_t scene_bytes; /* of what Scene has loaded and nothing shows */
};

/* Replaces the provider's table of loaders for a cache of 2004, whose files do not say all that
 * v3's loaders have to know: how a sprite that has a number is called (interfaces_2004.c), and in
 * which file a frame of an animation is (animation_files_2004.c). */
struct Dat1Loaders
{
    struct CacheProviderVTable vtable; /* first */
    struct Dat1SpriteName* names;
    int cap;
    uint16_t* frame_files; /* by frame: its file and one more. 0: none has it */
    int frame_cap;
    int animation_loads; /* that run now: the files that they have read stay in memory */
};

struct CacheReader
{
    struct CacheMounts mounts; /* its build cache alone: the disk is the platform's */
    struct CacheProvider* provider;
    /* CreateTask_ReadConfigs has the groups unpacked there while the config store is built here.
     * Off after CacheReader_New: without a thread it is no faster, and takes 4 MB more
     * meanwhile. */
    bool has_worker_thread;
    /* Configs has them lent. Empty: the cache has none, it is of 2004. */
    struct RS_Hitsplats hitsplats;
    struct RS_Healthbars healthbars;
    struct RS_Soundscapes soundscapes;
    struct WevConfigTable boats;
    struct Dat1Loaders dat1_loaders;
    int configs_percent; /* of CreateTask_ReadConfigs. 100: Configs has all */
};

/* `cache` is copied. `loads` (GameCoreScheduler_GetTaskQueue) and `workers` (Background_Workers)
 * are for v3's loaders. Freed before the scheduler, after GameCoreScheduler_FreeTasks and after
 * Configs. */
struct CacheReader*
CacheReader_New(
    struct RSCache const* cache,
    struct CacheLimits limits,
    struct ToriRS_TaskQueue* loads,
    struct TaskWorkers* workers);
void
CacheReader_Free(struct CacheReader* reader); /* NULL is fine */
/* What RevConfig says of textures: how large one is at the most and whether it moves ([detail]),
 * and, for a cache of 2004, that all are unpacked at once and their archive is freed ([memory]
 * keep_texture_archive=0). Before anything is loaded. */
void
CacheReader_SetTextureRules(
    struct CacheReader* reader,
    struct ToriRS_LowMem const* detail,
    bool keeps_archive);

/* An interface as the cache has it: all of them are in memory since startup. NULL: there is none.
 * It is the caller's. */
struct ToriRS_ComponentPack*
CacheReader_ReadInterface(
    struct CacheReader* reader,
    int group);
struct ToriRS_ComponentPack*
CacheReader_ReadDat1Interface(
    struct CacheReader* reader,
    int group);
/* From then on the provider can load a sprite of such an interface again, by its number, and an
 * animation. */
void
CacheReader_InstallDat1Loaders(struct CacheReader* reader);
void
Dat1Loaders_SetFrameFile(
    struct Dat1Loaders* loaders,
    int file,
    int frame);
/* CacheProviderVTable.Task_SequenceLoad. NULL: `scene` has it. */
struct ToriRS_Task*
CreateTask_LoadDat1Animation(
    struct CacheProvider* provider,
    struct ToriDraw_Scene* scene,
    int sequence);

/* All that Configs answers from: once, at startup. */
struct ToriRS_Task*
CreateTask_ReadConfigs(
    struct CacheReader* reader,
    struct Configs* configs);
/* The two that it chooses from, by the cache's format. */
struct ToriRS_Task*
CreateTask_ReadConfigsDat1(
    struct CacheReader* reader,
    struct Configs* configs);
struct ToriRS_Task*
CreateTask_ReadConfigsDat2(
    struct CacheReader* reader,
    struct Configs* configs);
/* At their end: `reader`'s tables are lent. */
void
CacheReader_SetConfigsTables(
    struct CacheReader* reader,
    struct Configs* configs);

#endif
