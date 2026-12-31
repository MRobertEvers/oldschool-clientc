/*
 * The animations of a cache of 2004, each loaded by game/animation_files_2004.c, which reads its
 * files for it and frees them again: `make -C v4 test-animation_files_2004`. Every sequence has to
 * be the one that v3's loader makes while it has every file in memory. No file may stay after a
 * load.
 *
 * The cache: test/cache_2004.h.
 */
#include "datatypes/dat1_config_seq.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat1/dat1_tasks.h"
#include "game/cache_reader.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "scheduler/game_core_scheduler.h"
#include "toridraw_animation.h"
#include "toridraw_scene.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

#include "test/game_2004.h"

typedef struct ToriRS_Task* (*CreateLoad)(
    struct CacheProvider* provider,
    struct ToriDraw_Scene* scene,
    int sequence);

static void
load_all(
    CreateLoad create_load,
    struct ToriDraw_Scene* scene,
    int count,
    int loaded_together)
{
    for( int first = 0; first < count; first += loaded_together )
    {
        for( int i = first; i < count && i < first + loaded_together; i++ )
        {
            struct ToriRS_Task* const load = create_load(g_core->cache_reader->provider, scene, i);

            CHECK(load);
            GameCoreScheduler_StartTask(g_core->scheduler, load);
        }
        while( !ToriDraw_SceneAnimationHas(scene, first) ||
               GameCoreScheduler_CountTasks(g_core->scheduler) > 0 )
        {
            uint64_t const began = PlatformX_CollectInput(
                g_px,
                GameCore_CommandBus(g_core),
                GameCore_GetNetwork(g_core),
                GameCore_GetCycle(g_core));

            run_frame(g_core, began, began + 20000);
        }
    }
}

static bool
is_same_frame(
    struct ToriDraw_AnimFrame const* a,
    struct ToriDraw_AnimFrame const* b)
{
    size_t const bytes = (size_t)a->length * sizeof(*a->x);

    return a->id == b->id && a->length == b->length && a->delay == b->delay &&
           (a->length == 0 ||
            (memcmp(a->groups, b->groups, bytes) == 0 && memcmp(a->x, b->x, bytes) == 0 &&
             memcmp(a->y, b->y, bytes) == 0 && memcmp(a->z, b->z, bytes) == 0));
}

static bool
is_same_base(
    struct ToriDraw_AnimBase const* a,
    struct ToriDraw_AnimBase const* b)
{
    if( !a || !b )
        return a == b;
    if( a->length != b->length || memcmp(a->types, b->types, (size_t)a->length) != 0 )
        return false;
    for( int i = 0; i < a->length; i++ )
        if( a->bone_group_lengths[i] != b->bone_group_lengths[i] ||
            (a->bone_group_lengths[i] > 0 &&
             memcmp(a->bone_groups[i], b->bone_groups[i], a->bone_group_lengths[i]) != 0) )
            return false;
    return true;
}

static int
count_same_animations(
    struct ToriDraw_Scene* ours,
    struct ToriDraw_Scene* v3s,
    int count)
{
    int with_frames = 0;

    for( int i = 0; i < count; i++ )
    {
        struct ToriDraw_Animation const* const a = ToriDraw_SceneAnimationGet(ours, i);
        struct ToriDraw_Animation const* const b = ToriDraw_SceneAnimationGet(v3s, i);

        CHECK(a);
        CHECK(b);
        CHECK(a->frame_count == b->frame_count);
        CHECK(a->frame_step == b->frame_step);
        CHECK(a->priority == b->priority);
        CHECK(is_same_base(a->base, b->base));
        for( int k = 0; k < a->frame_count; k++ )
            CHECK(is_same_frame(&a->frames[k], &b->frames[k]));
        with_frames += a->frame_count > 0;
    }
    return with_frames;
}

static int
count_files_in_memory(struct Dat1BuildCache* cache)
{
    int versions = 0;
    int files = 0;

    (void)dat1_buildcache_get_anim_versions(cache, &versions);
    for( int i = 0; i < versions; i++ )
        files += dat1_buildcache_animbaseframes_get(cache, i) != NULL;
    return files;
}

int
main(void)
{
    struct ToriDraw_Scene* ours;
    struct ToriDraw_Scene* v3s;
    struct Dat1BuildCache* cache;
    int count;
    int with_frames;

    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("TORIRS_WINDOW_HIDDEN", "1", 1);
    setenv("SDL_AUDIODRIVER", "dummy", 1);
    ToriMem_Init();
    ToriMem_InstallAll();
    start_game();
    cache = g_core->cache_reader->mounts.dat1_bc;
    count = dat1_buildcache_get_seq_list(cache)->seqs_count;
    ours = ToriDraw_SceneNew(TORIDRAW_SCENE_SMALL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    v3s = ToriDraw_SceneNew(TORIDRAW_SCENE_SMALL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);

    CHECK(count_files_in_memory(cache) == 0); /* startup has read them all */
    load_all(CreateTask_LoadDat1Animation, ours, count, 40);
    CHECK(count_files_in_memory(cache) == 0);
    printf("ok   %d sequences are loaded, and no file stays\n", count);
    /* One at a time: two of them would read the same file, and free what the other has of it. */
    load_all(CreateTask_Dat1SequenceLoad, v3s, count, 1);
    CHECK(count_files_in_memory(cache) > 0);
    with_frames = count_same_animations(ours, v3s, count);
    CHECK(with_frames > count / 2);
    printf("ok   each is v3's, frame by frame: %d have frames\n", with_frames);
    ToriDraw_SceneFree(ours);
    ToriDraw_SceneFree(v3s);
    end_game();
    printf("animation_files_2004: PASS\n");
    return 0;
}
