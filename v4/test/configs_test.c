/*
 * Configs over cache.osrs243: `make -C v4 test-configs`. Every record is compared with what v3's
 * own loaders make of it, and recordings of 243 are read with it. $V4_RECORDINGS names other files,
 * with ':' between them; one that does not begin with '/' is under $HOME.
 * `<build>/test/configs npc loc`: the records of these kinds alone (npc obj loc spotanim idk seq).
 */
#include "cfgstore/cfgstore.h"
#include "configs/configs.h"
#include "datatypes/dat2_config_sequence.h"
#include "engine/cache_mounts.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/dat2/task_dat2_sequence_load.h"
#include "game/entity_info_scratch.h"
#include "game/game_config.h"
#include "game/game_host.h"
#include "game/revision_rules.h"
#include "game/rs_entity_apply.h"
#include "game/rs_healthbar.h"
#include "game/rs_hitsplat.h"
#include "game/rs_soundscape.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rsprox_recording.h"
#include "platform/platform_x_io.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "streams/rsprot_info.h"
#include "test/run_frame.h"
#include "toridraw.h"
#include "toridraw_animation.h"
#include "toridraw_scene.h"
#include "varp/varp_manager.h"
#include "world/wev.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define RECORDINGS                                                                                 \
    ".rsprox-index-cache/bin/idx4737.bin:.rsprox-index-cache/bin/idx4727.bin:"                     \
    ".rsprox-index-cache/bin/idx4694.bin"
/* Past every table of the cache. */
#define NO_SUCH_ID 999999
#define LOADS_AT_ONCE 64

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static struct PlatformX_IO* g_px;
static int g_reads;

static uint64_t
now_us(void* user)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static double
now_ns(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e9 + (double)t.tv_nsec;
}

static double
mb(intptr_t bytes)
{
    return (double)bytes / 1048576.0;
}

static void
serve(
    void* user,
    struct ToriRS_IODoor* door)
{
    g_reads += door->active_count;
    PlatformX_IO_Process(g_px, door);
}

static IoServer g_serves = serve;

static struct GameHost const k_host = { .now_us = now_us };

/* ---- startup ---- */

struct Rig
{
    struct GameCoreScheduler* scheduler;
    struct Background* background;
    struct Strand* strand;
    struct Revision* revision;
    struct CacheReader* cache_reader;
    struct Configs* configs;
    struct VarPManager varps;
};

/* As GameCore's startup: the types, which the revision says how to read. */
struct Startup
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Rig* rig;
};

static enum ToriRS_TaskStep
startup_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Startup* const self = (struct Startup*)task;
    struct Rig* const r = self->rig;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self, CreateTask_ReadConfigs(r->cache_reader, r->configs));
    TASK_AWAIT_TASK(self, CreateTask_Dat2VarpLoad(Configs_Provider(r->configs), &r->varps));
    TASK_AWAIT_TASK(self, CreateTask_Dat2VarbitLoad(Configs_Provider(r->configs), &r->varps));
    PT_END(&self->pt);
}

static void
startup_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable const k_startup = { .step = startup_step, .free = startup_free };

static void
rig_open(struct Rig* r)
{
    struct Startup* const task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));

    memset(r, 0, sizeof(*r));
    VarPManager_Init(&r->varps);
    r->scheduler = GameCoreScheduler_New(GameHost_ForScheduler(&k_host), false);
    r->background = Background_New(r->scheduler, NULL, false);
    r->strand = Strand_New(r->scheduler, "startup", STRAND_NO_GUARANTEE);
    r->revision = load_revision(MANIFEST);
    r->cache_reader = CacheReader_New(
        &r->revision->cache,
        RevisionRules_CacheLimits(&r->revision->profile),
        GameCoreScheduler_GetTaskQueue(r->scheduler),
        Background_Workers(r->background));
    r->configs = Configs_New(r->cache_reader->provider);
    task->task.vtable = &k_startup;
    strcpy(task->task.name, "Startup");
    task->rig = r;
    PT_INIT(&task->pt);
    Strand_PostTask(r->strand, &task->task);
}

static void
rig_close(struct Rig* r)
{
    GameCoreScheduler_FreeTasks(r->scheduler);
    Background_Free(r->background);
    r->background = NULL;
    Strand_Free(r->strand);
    Configs_Free(r->configs);
    CacheReader_Free(r->cache_reader);
    Revision_Free(r->revision);
    VarPManager_Free(&r->varps);
    GameCoreScheduler_Free(r->scheduler);
    free_queue();
}

static void
frame(
    struct Rig* r,
    uint64_t us)
{
    run_frame_alone(r->scheduler, r->background, now_us(NULL) + us);
}

/* Until the scheduler has nothing: for v3's loaders, which the test compares with. */
static void
settle(struct Rig* r)
{
    while( GameCoreScheduler_CountTasks(r->scheduler) > 0 )
        frame(r, 1000000);
}

static void
test_startup(struct Rig* r)
{
    enum
    {
        SLICE_US = 4000
    };
    intptr_t const before = ToriMem_LiveTotal();
    intptr_t peak = before;
    uint64_t const began = now_us(NULL);
    uint64_t longest = 0;
    int longest_at = 0;
    int percent = 0;
    int moves = 0;
    int frames = 0;

    while( Strand_CountTasks(r->strand) > 0 )
    {
        uint64_t const at = now_us(NULL);
        uint64_t took;

        frame(r, SLICE_US);
        took = now_us(NULL) - at;
        if( took > longest )
        {
            longest = took;
            longest_at = percent;
        }
        CHECK(r->cache_reader->configs_percent >= percent);
        moves += r->cache_reader->configs_percent > percent;
        percent = r->cache_reader->configs_percent;
        if( ToriMem_LiveTotal() > peak )
            peak = ToriMem_LiveTotal();
        frames++;
    }
    CHECK(percent == 100);
    CHECK(moves > 10);
    printf(
        "configs: startup %.0f ms in %d frames of %d ms, the longest %.1f ms (at %d%%); the bar "
        "moved %d times\n",
        (double)(now_us(NULL) - began) / 1000,
        frames,
        SLICE_US / 1000,
        (double)longest / 1000,
        longest_at,
        moves);
    printf(
        "configs: %.1f MB after it, %.1f MB at most meanwhile\n",
        mb(ToriMem_LiveTotal() - before),
        mb(peak - before));
}

/* ---- compared with v3's loaders ---- */

/* Two arrays of a record; NULL is only the same as NULL. */
static bool
same(
    void const* a,
    void const* b,
    int count,
    size_t size)
{
    if( !a || !b || count <= 0 )
        return !a == !b;
    return memcmp(a, b, (size_t)count * size) == 0;
}

static bool
same_ints(
    int const* a,
    int const* b,
    int count)
{
    return same(a, b, count, sizeof(int));
}

static bool
same_params(
    struct ToriRS_Param const* a,
    struct ToriRS_Param const* b,
    int count)
{
    for( int i = 0; i < count; i++ )
        if( a[i].key != b[i].key || a[i].int_value != b[i].int_value ||
            !a[i].string_value != !b[i].string_value ||
            (a[i].string_value && strcmp(a[i].string_value, b[i].string_value) != 0) )
            return false;
    return true;
}

static bool
same_lists(
    int** a,
    int** b,
    int const* lengths,
    int count)
{
    for( int i = 0; i < count; i++ )
        if( !same_ints(a[i], b[i], lengths[i]) )
            return false;
    return true;
}

/* All that is in the struct itself, then what it points to: every field there is. */
static bool
same_npc(
    struct ToriRS_Npctype const* a,
    struct ToriRS_Npctype const* b)
{
    struct ToriRS_Npctype x = *a;
    struct ToriRS_Npctype y = *b;

    x.models = x.heads = x.recolors_from = x.recolors_to = x.retextures_from = x.retextures_to =
        x.transforms = NULL;
    y.models = y.heads = y.recolors_from = y.recolors_to = y.retextures_from = y.retextures_to =
        y.transforms = NULL;
    x.params = y.params = NULL;
    return memcmp(&x, &y, sizeof(x)) == 0 && same_ints(a->models, b->models, a->models_count) &&
           same_ints(a->heads, b->heads, a->heads_count) &&
           same_ints(a->recolors_from, b->recolors_from, a->recolor_count) &&
           same_ints(a->recolors_to, b->recolors_to, a->recolor_count) &&
           same_ints(a->retextures_from, b->retextures_from, a->retexture_count) &&
           same_ints(a->retextures_to, b->retextures_to, a->retexture_count) &&
           same_ints(a->transforms, b->transforms, a->transform_count) &&
           same_params(a->params, b->params, a->param_count);
}

static bool
same_obj(
    struct ToriRS_Objtype const* a,
    struct ToriRS_Objtype const* b)
{
    struct ToriRS_Objtype x = *a;
    struct ToriRS_Objtype y = *b;

    x.recolors_from = x.recolors_to = x.retextures_from = x.retextures_to = NULL;
    y.recolors_from = y.recolors_to = y.retextures_from = y.retextures_to = NULL;
    x.params = y.params = NULL;
    /* v3 calls it "null" (test_store has the right one). */
    if( x.bought_template >= 0 )
        memcpy(x.name, y.name, sizeof(x.name));
    return memcmp(&x, &y, sizeof(x)) == 0 &&
           same_ints(a->recolors_from, b->recolors_from, a->recolor_count) &&
           same_ints(a->recolors_to, b->recolors_to, a->recolor_count) &&
           same_ints(a->retextures_from, b->retextures_from, a->retexture_count) &&
           same_ints(a->retextures_to, b->retextures_to, a->retexture_count) &&
           same_params(a->params, b->params, a->param_count);
}

static bool
same_loc(
    struct ToriRS_Location const* a,
    struct ToriRS_Location const* b)
{
    struct ToriRS_Location x = *a;
    struct ToriRS_Location y = *b;

    x.shapes = x.lengths = x.recolors_from = x.recolors_to = x.retextures_from = x.retextures_to =
        x.transforms = NULL;
    y.shapes = y.lengths = y.recolors_from = y.recolors_to = y.retextures_from = y.retextures_to =
        y.transforms = NULL;
    x.models = y.models = x.low_detail.models = y.low_detail.models = NULL;
    x.low_detail.shapes = x.low_detail.lengths = y.low_detail.shapes = y.low_detail.lengths = NULL;
    x.ambient_sound_ids = y.ambient_sound_ids = NULL;
    x.params = y.params = NULL;
    return memcmp(&x, &y, sizeof(x)) == 0 &&
           same_ints(a->shapes, b->shapes, a->shapes_and_model_count) &&
           same_ints(a->lengths, b->lengths, a->shapes_and_model_count) &&
           same_lists(a->models, b->models, a->lengths, a->shapes_and_model_count) &&
           same_ints(a->low_detail.shapes, b->low_detail.shapes, a->low_detail.count) &&
           same_ints(a->low_detail.lengths, b->low_detail.lengths, a->low_detail.count) &&
           same_lists(
               a->low_detail.models,
               b->low_detail.models,
               a->low_detail.lengths,
               a->low_detail.count) &&
           same_ints(a->recolors_from, b->recolors_from, a->recolor_count) &&
           same_ints(a->recolors_to, b->recolors_to, a->recolor_count) &&
           same_ints(a->retextures_from, b->retextures_from, a->retexture_count) &&
           same_ints(a->retextures_to, b->retextures_to, a->retexture_count) &&
           same_ints(a->transforms, b->transforms, a->transform_count) &&
           same_ints(a->ambient_sound_ids, b->ambient_sound_ids, a->ambient_sound_id_count) &&
           same_params(a->params, b->params, a->param_count);
}

static bool
same_spotanim(
    struct ToriRS_Spotanimtype const* a,
    struct ToriRS_Spotanimtype const* b)
{
    struct ToriRS_Spotanimtype x = *a;
    struct ToriRS_Spotanimtype y = *b;

    x.recol_s = x.recol_d = x.retex_s = x.retex_d = NULL;
    y.recol_s = y.recol_d = y.retex_s = y.retex_d = NULL;
    return memcmp(&x, &y, sizeof(x)) == 0 && same_ints(a->recol_s, b->recol_s, a->recol_count) &&
           same_ints(a->recol_d, b->recol_d, a->recol_count) &&
           same_ints(a->retex_s, b->retex_s, a->retex_count) &&
           same_ints(a->retex_d, b->retex_d, a->retex_count);
}

static bool
same_idk(
    struct ToriRS_Idk const* a,
    struct ToriRS_Idk const* b)
{
    struct ToriRS_Idk x = *a;
    struct ToriRS_Idk y = *b;

    x.model_ids = y.model_ids = NULL;
    return memcmp(&x, &y, sizeof(x)) == 0 &&
           same_ints(a->model_ids, b->model_ids, a->model_ids_count);
}

enum Kind
{
    NPC,
    OBJ,
    LOC,
    SPOTANIM,
    IDK,
    KINDS
};

static struct
{
    char const* name;
    int ids; /* the cache's last, and one */
    int records;
} const k_kinds[KINDS] = {
    { "npc",      17004, 17004 },
    { "obj",      35077, 35077 },
    { "loc",      63926, 63926 },
    { "spotanim", 4479,  4478  },
    { "idk",      307,   307   },
};

static void const*
ask(
    struct Configs* c,
    enum Kind kind,
    int id)
{
    return kind == NPC        ? (void const*)Configs_Npc(c, id)
           : kind == OBJ      ? (void const*)Configs_Obj(c, id)
           : kind == LOC      ? (void const*)Configs_Loc(c, id)
           : kind == SPOTANIM ? (void const*)Configs_Spotanim(c, id)
                              : (void const*)Configs_Idk(c, id);
}

static struct ToriRS_Task*
v3_load(
    struct CacheProvider* v3,
    enum Kind kind,
    int id)
{
    return kind == NPC        ? CreateTask_Dat2NpcLoad(v3, id)
           : kind == OBJ      ? CreateTask_Dat2ObjLoad(v3, id)
           : kind == LOC      ? CreateTask_Dat2LocLoad(v3, id)
           : kind == SPOTANIM ? CreateTask_Dat2SpotanimLoad(v3, id)
                              : CreateTask_Dat2IdkLoad(v3, id);
}

static bool
same_as_v3(
    struct Configs* c,
    struct CacheProvider* v3,
    enum Kind kind,
    int id,
    bool* here)
{
    void const* const ours = ask(c, kind, id);
    void const* const theirs = kind == NPC        ? (void*)CacheProvider_NpctypeGet(v3, id)
                               : kind == OBJ      ? (void*)CacheProvider_ObjtypeGet(v3, id)
                               : kind == LOC      ? (void*)CacheProvider_LocationGet(v3, id)
                               : kind == SPOTANIM ? (void*)CacheProvider_SpotanimtypeGet(v3, id)
                                                  : (void*)CacheProvider_IdkGet(v3, id);

    *here = theirs != NULL;
    return !theirs || (kind == NPC        ? same_npc(ours, theirs)
                       : kind == OBJ      ? same_obj(ours, theirs)
                       : kind == LOC      ? same_loc(ours, theirs)
                       : kind == SPOTANIM ? same_spotanim(ours, theirs)
                                          : same_idk(ours, theirs));
}

/* A second provider, filled by v3's own Tasks. */
static struct CacheProvider*
open_v3(
    struct Rig* r,
    struct CacheMounts* mounts)
{
    struct CacheProvider* const v3 = CacheMounts_OpenDat2BuildCache(mounts);

    CacheProvider_SetProfile(v3, &r->revision->cache);
    CacheProvider_SetAssetQueue(v3, GameCoreScheduler_GetTaskQueue(r->scheduler));
    CacheProvider_SetTaskWorkers(v3, Background_Workers(r->background));
    return v3;
}

/* Every id a first time and again, then compared. */
static void
test_every_record(
    struct Rig* r,
    struct CacheProvider* v3,
    enum Kind kind)
{
    intptr_t const before = ToriMem_LiveTotal();
    int const ids = k_kinds[kind].ids;
    int const reads = g_reads;
    double began = now_ns();
    double first;
    double longest = 0;
    uintptr_t used = 0;
    int here = 0;

    for( int id = 0; id < ids; id++ )
    {
        double const at = now_ns();

        (void)ask(r->configs, kind, id);
        if( now_ns() - at > longest )
            longest = now_ns() - at;
    }
    first = now_ns() - began;
    printf(
        "configs: %-8s a first ask %.2f us (the longest %.0f), %5.1f MB with all %d;",
        k_kinds[kind].name,
        first / ids / 1000,
        longest / 1000,
        mb(ToriMem_LiveTotal() - before),
        ids);
    began = now_ns();
    for( int id = 0; id < ids; id++ )
        used += (uintptr_t)ask(r->configs, kind, id * 7919 % ids);
    printf(" a later one %.0f ns%s", (now_ns() - began) / ids, used ? "\n" : "");
    CHECK(g_reads == reads);

    /* Not all at once: v3's queue looks through what waits in it for each Task that goes on. */
    for( int from = 0; from < ids; from += LOADS_AT_ONCE )
    {
        for( int id = from; id < ids && id < from + LOADS_AT_ONCE; id++ )
            GameCoreScheduler_StartTask(r->scheduler, v3_load(v3, kind, id));
        settle(r);
    }
    for( int id = 0; id < ids; id++ )
    {
        bool is_here;

        if( !same_as_v3(r->configs, v3, kind, id, &is_here) )
        {
            printf("FAIL %s %d is not what v3 has\n", k_kinds[kind].name, id);
            exit(1);
        }
        here += is_here;
    }
    CHECK(here == k_kinds[kind].records);
    printf(
        "configs: %d %ss are what v3's loaders make of them, field by field\n",
        here,
        k_kinds[kind].name);
}

static bool
same_seq(
    struct ConfigsSeq const* a,
    struct ToriDraw_Animation const* b)
{
    struct World_SeqInfo const* const i = &a->info;

    for( int f = 0; b->frames && f < b->frame_count; f++ )
        if( i->frame_delays[f] != (b->frames[f].delay > 0 ? b->frames[f].delay : 1) )
            return false;
    for( int s = 0; s < b->frame_sounds.count; s++ )
        if( i->sound_frames[s] != b->frame_sounds.frame_indices[s] ||
            a->sounds[s].id != b->frame_sounds.sounds[s].id ||
            a->sounds[s].loops != b->frame_sounds.sounds[s].loops ||
            a->sounds[s].location != b->frame_sounds.sounds[s].radius ||
            a->sounds[s].weight != b->frame_sounds.sounds[s].weight )
            return false;
    return i->frame_count == b->frame_count && !i->frame_delays == !b->frames &&
           i->frame_step == b->frame_step &&
           i->max_loops == (b->max_loops > 0 ? b->max_loops : 99) && i->priority == b->priority &&
           i->duplicate_behavior == b->duplicate_behavior && i->preanim_move == b->preanim_move &&
           i->postanim_move == b->postanim_move && i->stretches == b->stretches &&
           i->sound_frame_count == b->frame_sounds.count && a->held_left == b->replaceheldleft &&
           a->held_right == b->replaceheldright && a->vertical_offset == b->vertical_offset;
}

static void
test_every_seq(
    struct Rig* r,
    struct CacheProvider* v3)
{
    enum
    {
        SEQS = 15295,
        AT_ONCE = 665
    };
    intptr_t const before = ToriMem_LiveTotal();
    int const reads = g_reads;
    double const began = now_ns();
    double at;
    int64_t used = 0;
    int skeletal = 0;
    int unmade = 0;
    int here = 0;

    for( int id = 0; id < SEQS; id++ )
        (void)Configs_Seq(r->configs, id);
    at = now_ns();
    for( int id = 0; id < SEQS; id++ )
        used += Configs_Seq(r->configs, id * 7919 % SEQS)->info.frame_count;
    printf(
        "configs: seq      a first ask %.2f us, %.1f MB with all; a later one %.0f ns%s",
        (at - began) / SEQS / 1000,
        mb(ToriMem_LiveTotal() - before),
        (now_ns() - at) / SEQS,
        used ? "\n" : "");
    CHECK(g_reads == reads);

    /* v3 has them in a scene, with their frames: not all at once. */
    for( int from = 0; from < SEQS; from += AT_ONCE )
    {
        struct ToriDraw_Scene* const scene =
            ToriDraw_SceneNew(TORIDRAW_SCENE_SMALL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);

        for( int id = from; id < from + AT_ONCE; id++ )
            GameCoreScheduler_StartTask(r->scheduler, CreateTask_Dat2SequenceLoad(v3, scene, id));
        settle(r);
        for( int id = from; id < from + AT_ONCE; id++ )
        {
            struct ToriDraw_Animation const* const theirs = ToriDraw_SceneAnimationGet(scene, id);
            struct ConfigsSeq const* const ours = Configs_Seq(r->configs, id);

            /* It has none for an id that is not there, nor for one that names no frames or lost
             * ones. */
            if( theirs->frame_count == 0 )
            {
                unmade += ours->info.frame_count > 0;
                continue;
            }
            if( !same_seq(ours, theirs) )
            {
                printf("FAIL seq %d is not what v3 has\n", id);
                exit(1);
            }
            here++;
            skeletal += theirs->is_skeletal;
        }
        ToriDraw_SceneFree(scene);
    }
    CHECK(here > 15000);
    CHECK(skeletal > 100);
    printf(
        "configs: %d seqs are what v3's loader makes of them, %d of them skeletal; %d with frames "
        "that v3 cannot make\n",
        here,
        skeletal,
        unmade);
}

/* What scripts are told is what packets are told. */
static void
test_store(struct Rig* r)
{
    struct CfgStore const* const store = Configs_RecordStore(r->configs);

    for( int id = 0; id < (int)store->npc_count; id++ )
    {
        struct ToriRS_Npctype const* const npc = Configs_Npc(r->configs, id);

        CHECK(CfgStore_NpcCombatLevel(store, id) == npc->combat_level);
        /* One without a name: NULL to a script, which is told "null". */
        CHECK(
            strcmp(CfgStore_NpcName(store, id) ? CfgStore_NpcName(store, id) : "", npc->name) == 0);
    }
    for( int id = 0; id < (int)store->obj_count; id++ )
    {
        struct ToriRS_Objtype const* const obj = Configs_Obj(r->configs, id);
        char const* const name = CfgStore_ObjName(store, id);

        /* The placeholder of one that has an empty name: v3's provider keeps "null". */
        if( id == 30873 && name[0] == '\0' )
            continue;
        if( strcmp(name, obj->name) != 0 )
        {
            printf("FAIL obj %d is '%s' to a script and '%s' to a packet\n", id, name, obj->name);
            exit(1);
        }
    }
    printf("configs: scripts and packets are told the same names\n");
}

/* The reference's constructors (rev-239 class405, class393, class371). */
static void
test_unknown_ids(struct Rig* r)
{
    struct ToriRS_Npctype const* const npc = Configs_Npc(r->configs, NO_SUCH_ID);
    struct ToriRS_Objtype const* const obj = Configs_Obj(r->configs, NO_SUCH_ID);
    struct ToriRS_Location const* const loc = Configs_Loc(r->configs, NO_SUCH_ID);
    struct ConfigsSeq const* const seq = Configs_Seq(r->configs, NO_SUCH_ID);

    CHECK(npc->id == NO_SUCH_ID);
    CHECK(npc->name[0] == '\0');
    CHECK(npc->size == 1);
    CHECK(npc->turn_speed == 32);
    CHECK(npc->combat_level == -1);
    CHECK(npc->recolor_count == 0);
    CHECK(npc->retexture_count == 0);
    CHECK(npc->models_count == 0);
    CHECK(npc->readyanim == -1);
    CHECK(npc->walkanim == -1);
    CHECK(npc->minimap_visible);
    CHECK(npc->interactable);
    CHECK(Configs_Npc(r->configs, NO_SUCH_ID) == npc);
    CHECK(strcmp(obj->name, "null") == 0);
    CHECK(obj->cost == 1);
    CHECK(obj->stackable == 0);
    CHECK(obj->cert_template == -1);
    CHECK(loc->size_x == 1);
    CHECK(loc->size_z == 1);
    CHECK(loc->name[0] == '\0');
    CHECK(loc->seq_id == -1);
    CHECK(loc->shapes_and_model_count == 0);
    CHECK(seq->info.frame_count == 0);
    CHECK(seq->info.max_loops == 99);
    CHECK(seq->info.priority == 5);
    CHECK(seq->held_left == -1);
    CHECK(seq->held_right == -1);
    CHECK(Configs_Seq(r->configs, NO_SUCH_ID + 1) == seq);
    CHECK(Configs_Spotanim(r->configs, NO_SUCH_ID)->seq == -1);
    CHECK(Configs_Idk(r->configs, NO_SUCH_ID)->body_part_id == -1);
    printf("configs: an id that the cache has not is the type of defaults\n");
}

static void
test_tables(struct Rig* r)
{
    CHECK(strcmp(Configs_Npc(r->configs, 3105)->name, "Hans") == 0);
    CHECK(strcmp(Configs_Obj(r->configs, 995)->name, "Coins") == 0);
    CHECK(Configs_Hitsplats(r->configs)->count == 83);
    CHECK(Configs_Healthbars(r->configs)->count == 90);
    CHECK(Configs_Soundscapes(r->configs)->count == 27);
    CHECK(WevConfigTable_Has(Configs_BoatTypes(r->configs), 1));
    CHECK(Configs_VarClanTypes(r->configs)->count > 100);
    CHECK(Configs_GroupTypes(r->configs)->count >= 0);
    CHECK(r->varps.varp_type_count > 6000);
    CHECK(r->varps.varbit_count > 20000);
    /* The first five are single bits of varp 318. */
    CHECK(r->varps.varbit_types[4].basevar == 318);
    CHECK(r->varps.varbit_types[4].startbit == r->varps.varbit_types[4].endbit);
    /* A note: the name of what it stands for, and it stacks. */
    CHECK(strcmp(Configs_Obj(r->configs, 1512)->name, "Logs") == 0);
    CHECK(Configs_Obj(r->configs, 1512)->stackable);
}

/* ---- recordings ---- */

struct Asked
{
    struct Configs* configs;
    int types; /* asked for in the middle of a packet */
    int old;   /* of an npc from an earlier packet, which this test does not follow */
};

/* v3's question in the middle of an NPC_INFO: how many colours of this type follow. */
static int
type_lengths(
    void* ctx,
    int old,
    int npc_type,
    int head,
    int* recolours,
    int* retextures)
{
    struct Asked* const asked = ctx;
    struct ToriRS_Npctype const* npc;

    *recolours = 0;
    *retextures = 0;
    if( npc_type < 0 )
    {
        asked->old += old >= 0;
        return old < 0;
    }
    npc = Configs_Npc(asked->configs, npc_type);
    *recolours = npc->recolor_count;
    *retextures = npc->retexture_count;
    asked->types++;
    return 1;
}

static void
read_recording(
    struct Rig* r,
    char const* path)
{
    static uint8_t seen[65536];
    struct RsproxRecording recording;
    struct GameProtoRevTable const* rev;
    struct EntityInfoScratchSlot slot = { 0 };
    struct RsprotInfoList list = { 0 };
    struct Asked asked = { .configs = r->configs };
    struct EntityInfoReader reader = { .lengths = type_lengths, .lengths_ctx = &asked };
    int const reads = g_reads;
    char why[256];
    int packets = 0;
    int stopped = 0;
    int types = 0;
    double longest = 0;

    memset(seen, 0, sizeof(seen));
    if( RsproxRecording_OpenFile(&recording, path, why, sizeof(why)) != 0 )
    {
        printf("configs: SKIPPED a recording that is not there\n");
        return;
    }
    CHECK(recording.revision == 243);
    rev = RsproxRecording_Rev(&recording);
    CHECK(rev);
    CHECK(RsproxRecording_Index(&recording, rev, why, sizeof(why)) == 0);
    EntityInfoScratch_Borrow(&slot, &list);
    for( int i = 0; i < recording.frame_count; i++ )
    {
        struct RsproxRecordingFrame const* const f = &recording.frames[i];
        enum GameProtoPktName const name = f->opcode >= RSPROX_RECORDING_PACKET_GROUP_END
                                               ? PKT_NAME_NONE
                                               : rev->packetin_code(f->opcode);
        int found[4096];
        int ops;
        int count;

        if( name != PKT_NAME_NPC_INFO && name != PKT_NAME_NPC_INFO_LARGE )
            continue;
        reader.npc_read = name == PKT_NAME_NPC_INFO ? rev->npc_info_read : rev->npc_info_read_large;
        ops = EntityInfoScratch_Read(
            &slot, &list, &reader, recording.data + f->offset, (int)f->length);
        packets++;
        stopped += list.stopped != 0;
        count = RS_EntityApply_NpcTypes(list.ops, ops, found, 4096);
        for( int t = 0; t < count; t++ )
        {
            double const at = now_ns();
            struct ToriRS_Npctype const* const npc =
                found[t] < 0 ? NULL : Configs_Npc(r->configs, found[t]);

            if( now_ns() - at > longest )
                longest = now_ns() - at;
            if( !npc || seen[found[t] & 65535] )
                continue;
            seen[found[t] & 65535] = 1;
            types++;
            CHECK(npc->id == found[t]);
            CHECK(npc->size >= 1);
        }
    }
    EntityInfoScratch_Release(&slot, &list);
    ToriMem_Free(ToriMem_Session(), slot.ops);
    ToriMem_Free(ToriMem_Session(), slot.bytes);
    RsproxRecording_Free(&recording);
    CHECK(g_reads == reads);
    CHECK(packets > 0);
    CHECK(types > 0);
    CHECK(stopped == asked.old);
    printf(
        "configs: a recording: %d npc packets, %d npc types, %d asked for within a packet, no "
        "read, the longest answer %.0f us\n",
        packets,
        types,
        asked.types,
        longest / 1000);
}

static void
test_recordings(struct Rig* r)
{
    char const* const named = getenv("V4_RECORDINGS");
    char paths[4096];

    snprintf(paths, sizeof(paths), "%s", named ? named : RECORDINGS);
    for( char* path = strtok(paths, ":"); path; path = strtok(NULL, ":") )
    {
        char full[4096];

        snprintf(
            full,
            sizeof(full),
            "%s%s%s",
            path[0] == '/' ? "" : getenv("HOME"),
            path[0] == '/' ? "" : "/",
            path);
        read_recording(r, full);
    }
}

/* The name of a kind: is it one of the arguments? Without any all are. */
static bool
is_asked_for(
    int argc,
    char** argv,
    char const* kind)
{
    for( int i = 1; i < argc; i++ )
        if( strcmp(argv[i], kind) == 0 )
            return true;
    return argc == 1;
}

static void
check_arguments(
    int argc,
    char** argv)
{
    for( int i = 1; i < argc; i++ )
    {
        bool known = strcmp(argv[i], "seq") == 0;

        for( int kind = 0; kind < KINDS; kind++ )
            known |= strcmp(argv[i], k_kinds[kind].name) == 0;
        if( known )
            continue;
        printf("FAIL there is no kind '%s'\n", argv[i]);
        exit(1);
    }
}

int
main(
    int argc,
    char** argv)
{
    struct RSCache_Dat2Disk* disk;
    struct CacheMounts mounts = { 0 };
    struct RSCache profile;
    struct CacheProvider* v3;
    struct Rig rig;
    intptr_t before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    check_arguments(argc, argv);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("configs: SKIPPED, there is no cache.osrs243\n");
        return 0;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);

    /* Freed in the middle: in the first read, in the store's build, among the groups. */
    for( int frames = 3; frames < 400; frames *= 5 )
    {
        before = ToriMem_LiveTotal();
        rig_open(&rig);
        for( int i = 0; i < frames; i++ )
            frame(&rig, 0);
        CHECK(rig.cache_reader->configs_percent < 100);
        rig_close(&rig);
        CHECK(ToriMem_LiveTotal() == before);
    }

    before = ToriMem_LiveTotal();
    rig_open(&rig);
    test_startup(&rig);
    test_tables(&rig);
    if( argc == 1 )
        test_recordings(&rig);
    v3 = open_v3(&rig, &mounts);
    for( int kind = 0; kind < KINDS; kind++ )
        if( is_asked_for(argc, argv, k_kinds[kind].name) )
            test_every_record(&rig, v3, (enum Kind)kind);
    if( is_asked_for(argc, argv, "seq") )
        test_every_seq(&rig, v3);
    if( argc == 1 )
        test_store(&rig);
    test_unknown_ids(&rig);
    CacheMounts_CloseBuildCaches(&mounts);
    rig_close(&rig);
    ToriMem_PagePoolRelease();
    if( ToriMem_LiveTotal() != before )
    {
        ToriMem_DumpTree(stdout);
        printf("FAIL %ld bytes are left\n", (long)(ToriMem_LiveTotal() - before));
        return 1;
    }
    PlatformX_IO_Free(g_px);
    RSCache_Dat2DiskFree(disk);
    printf("configs: PASS\n");
    return 0;
}
