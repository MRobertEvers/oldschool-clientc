/*
 * Scene over cache.osrs243: `make -C v4 test-scene`. Two made-up renderers: a "GPU" one, which
 * writes down what it is told, holds what it was handed to the rules of scene_host.h, and refuses a
 * buffer now and then; and a "software" one, which cares for nothing. Each asset is compared with
 * what v3's own loaders and its interface bridge make of it. V4_SCENE_EVERY=1: every id of the
 * cache, some minutes.
 */
#include "configs/configs.h"
#include "engine/cache_mounts.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/toridraw_model_from_torirs.h"
#include "engine/torirs_types.h"
#include "engine/uitree_scene_bridge.h"
#include "game/game_config.h"
#include "game/game_host.h"
#include "game/revision_rules.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_x_io.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "toridraw.h"
#include "toridraw_alloc.h"
#include "toridraw_animation.h"
#include "toridraw_font.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"
#include "toridraw_scene.h"
#include "toridraw_sprite.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define NO_SUCH_ID 999999
#define MB ((size_t)1048576)

/* Those that are tested here. Songs and jingles, which come after them: sound_test.c. */
enum
{
    KINDS = SCENE_SOUND + 1
};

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

/* v3's bridge asks its App. */
int
app_tex_trace_enabled(void);
int
app_tex_trace_enabled(void)
{
    return 0;
}

static uint64_t
now_us(void* user)
{
    return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000u;
}

static void
serve(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static struct GameHost const k_host = { .service_io = serve, .now_us = now_us };

/* ---- the made-up GPU ---- */

enum
{
    IDS = 65536,
    LOG = 1 << 20,
    PART_VERTICES = 20000
};

enum What
{
    NOTHING,
    ASSET,
    GROUP,
    THING
};

struct Gpu
{
    struct
    {
        enum What what;
        int kind;
        union SceneData data;
        uint32_t sum;
        int group;
        struct ToriDraw_ModelHandle model;
        struct ToriDraw_Position place;
        bool ended;
        bool shown;
        int sent;
        int part_count;
        struct ScenePart parts[64];
    } ids[IDS];
    int in_order[IDS]; /* things, in the order they were added */
    int in_order_count;

    /* The part that is on its way. */
    int id;
    int part;
    uint32_t baked;
    bool has_buffer;

    bool in_slice;
    int calls;
    int cleared;
    int bakes;
    int buffers;
    int refused;
    int sends;
    char log[LOG]; /* since it was last emptied */
    int log_length;
};

static struct Gpu g_gpu;

/* Of every zone here. */
static struct ToriDraw_Position const k_corner = { .x = 3200 * 128, .z = 3216 * 128 };

static void
note(
    char const* format,
    ...)
{
    va_list args;

    va_start(args, format);
    if( g_gpu.log_length < LOG - 128 )
        g_gpu.log_length += vsnprintf(g_gpu.log + g_gpu.log_length, 128, format, args);
    va_end(args);
    g_gpu.calls++;
}

static void
log_empty(void)
{
    g_gpu.log_length = 0;
    g_gpu.log[0] = 0;
}

static uint32_t
sum_bytes(
    uint32_t sum,
    void const* bytes,
    size_t count)
{
    uint8_t const* const at = bytes;

    for( size_t i = 0; bytes && i < count; i++ )
        sum = (sum ^ at[i]) * 16777619u;
    return sum;
}

static uint32_t
sum_model(struct ToriDraw_ModelHandle handle)
{
    struct ToriDraw_Model const* const m = ToriDraw_ModelRead(handle);
    uint32_t sum =
        sum_bytes(2166136261u, m->vertices_x, (size_t)m->vertex_count * sizeof(*m->vertices_x));

    sum = sum_bytes(sum, m->vertices_y, (size_t)m->vertex_count * sizeof(*m->vertices_y));
    return sum_bytes(sum, m->face_colors_a, (size_t)m->face_count * sizeof(*m->face_colors_a));
}

/* Reads what was handed over: freed memory is found here, by the sum or by ASan. */
static uint32_t
sum_data(
    enum SceneKind kind,
    union SceneData const* data)
{
    uint32_t sum = 2166136261u;

    if( kind == SCENE_MODEL )
        return sum_model(data->model);
    for( int i = 0; kind == SCENE_SPRITE && i < data->sprite.count; i++ )
        sum = sum_bytes(
            sum,
            data->sprite.frames[i]->pixels_argb,
            (size_t)data->sprite.frames[i]->width * (size_t)data->sprite.frames[i]->height * 4);
    if( kind == SCENE_FONT )
        return sum_bytes(sum, data->font->advance, sizeof(data->font->advance));
    if( kind == SCENE_TEXTURE )
        return sum_bytes(
            sum,
            data->texture.pixels->texels,
            (size_t)data->texture.pixels->width * (size_t)data->texture.pixels->height * 4);
    if( kind == SCENE_ANIMATION )
        return sum_bytes(sum, &data->animation->frame_count, sizeof(int));
    if( kind == SCENE_SOUND )
        return sum_bytes(sum, data->sound->samples, (size_t)data->sound->sample_count * 2);
    return sum;
}

static void
gpu_group_begin(
    void* user,
    SceneId group,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner)
{
    CHECK((kind == SCENE_STILL) == (corner != NULL));
    CHECK(!corner || memcmp(corner, &k_corner, sizeof(*corner)) == 0);
    CHECK(g_gpu.ids[group].what == NOTHING);
    memset(&g_gpu.ids[group], 0, sizeof(g_gpu.ids[group]));
    g_gpu.ids[group].what = GROUP;
    g_gpu.ids[group].kind = kind;
    note("begin %d;", group);
}

static void
gpu_group_add(
    void* user,
    SceneId group,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    CHECK(g_gpu.ids[group].what == GROUP);
    CHECK(!g_gpu.ids[group].ended || g_gpu.ids[group].kind == SCENE_MOVING);
    CHECK(g_gpu.ids[id].what == NOTHING);
    memset(&g_gpu.ids[id], 0, sizeof(g_gpu.ids[id]));
    g_gpu.ids[id].what = THING;
    g_gpu.ids[id].group = group;
    g_gpu.ids[id].model = model;
    g_gpu.ids[id].place = *place;
    g_gpu.ids[id].sum = sum_model(model);
    g_gpu.in_order[g_gpu.in_order_count++] = id;
    note("add %d;", id);
}

static void
gpu_group_end(
    void* user,
    SceneId group)
{
    CHECK(g_gpu.ids[group].what == GROUP);
    CHECK(!g_gpu.ids[group].ended);
    g_gpu.ids[group].ended = true;
    note("end %d;", group);
}

static void
gpu_group_show(
    void* user,
    SceneId group)
{
    CHECK(g_gpu.ids[group].what == GROUP);
    CHECK(g_gpu.ids[group].ended);
    CHECK(!g_gpu.ids[group].shown);
    CHECK(g_gpu.ids[group].sent == g_gpu.ids[group].part_count);
    g_gpu.ids[group].shown = true;
    note("show %d;", group);
}

/* `id` is told of no more; what was handed over for it is good still. */
static void
gpu_let_go(int id)
{
    if( g_gpu.ids[id].what == ASSET )
        CHECK(sum_data(g_gpu.ids[id].kind, &g_gpu.ids[id].data) == g_gpu.ids[id].sum);
    if( g_gpu.ids[id].what == THING )
        CHECK(sum_model(g_gpu.ids[id].model) == g_gpu.ids[id].sum);
    g_gpu.ids[id].what = NOTHING;
    if( g_gpu.id == id )
        g_gpu.id = 0;
}

static void
gpu_forget_order(
    int id,
    int group)
{
    int kept = 0;

    for( int i = 0; i < g_gpu.in_order_count; i++ )
        if( g_gpu.in_order[i] != id && (!group || g_gpu.ids[g_gpu.in_order[i]].group != group) )
            g_gpu.in_order[kept++] = g_gpu.in_order[i];
    g_gpu.in_order_count = kept;
}

static void
gpu_group_drop(
    void* user,
    SceneId group)
{
    CHECK(g_gpu.ids[group].what == GROUP);
    for( int i = 0; i < g_gpu.in_order_count; i++ )
        if( g_gpu.ids[g_gpu.in_order[i]].group == group )
            gpu_let_go(g_gpu.in_order[i]);
    gpu_forget_order(0, group);
    gpu_let_go(group);
    note("drop %d;", group);
}

static void
gpu_posed(
    void* user,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    CHECK(g_gpu.ids[id].what == THING);
    CHECK(g_gpu.ids[g_gpu.ids[id].group].kind == SCENE_MOVING);
    /* The one before is there still. */
    if( ToriDraw_ModelRead(model) != ToriDraw_ModelRead(g_gpu.ids[id].model) )
        CHECK(sum_model(g_gpu.ids[id].model) == g_gpu.ids[id].sum);
    g_gpu.ids[id].model = model;
    g_gpu.ids[id].place = *place;
    g_gpu.ids[id].sum = sum_model(model);
    note("posed %d;", id);
}

static void
gpu_added(
    void* user,
    SceneId id,
    enum SceneKind kind,
    union SceneData const* data)
{
    CHECK(kind != SCENE_SOUND);
    CHECK(g_gpu.ids[id].what == NOTHING);
    memset(&g_gpu.ids[id], 0, sizeof(g_gpu.ids[id]));
    g_gpu.ids[id].what = ASSET;
    g_gpu.ids[id].kind = kind;
    g_gpu.ids[id].data = *data;
    g_gpu.ids[id].sum = sum_data(kind, data);
    note("added %d;", id);
}

static void
gpu_removed(
    void* user,
    SceneId id)
{
    CHECK(g_gpu.ids[id].what == ASSET || g_gpu.ids[id].what == THING);
    if( g_gpu.ids[id].what == THING )
        gpu_forget_order(id, 0);
    gpu_let_go(id);
    note("removed %d;", id);
}

static void
gpu_cleared(void* user)
{
    for( int id = 1; id < IDS; id++ )
        gpu_let_go(id);
    g_gpu.in_order_count = 0;
    g_gpu.id = 0;
    g_gpu.cleared++;
    note("cleared;");
}

static void
cut(
    int id,
    uint32_t bytes,
    uint32_t vertices)
{
    CHECK(g_gpu.ids[id].part_count < 64);
    g_gpu.ids[id].parts[g_gpu.ids[id].part_count++] = (struct ScenePart){ bytes, vertices };
}

static int
gpu_parts(
    void* user,
    SceneId id,
    struct ScenePart const** out)
{
    enum What const what = g_gpu.ids[id].what;
    enum SceneKind const kind = g_gpu.ids[id].kind;

    CHECK(g_gpu.in_slice);
    CHECK(what == ASSET || what == GROUP);
    CHECK(what == ASSET || (g_gpu.ids[id].ended && g_gpu.ids[id].kind == SCENE_STILL));
    if( g_gpu.ids[id].part_count == 0 )
    {
        uint32_t vertices = 0;

        for( int i = 0; what == GROUP && i < g_gpu.in_order_count; i++ )
        {
            int const thing = g_gpu.in_order[i];

            if( g_gpu.ids[thing].group != id )
                continue;
            vertices += (uint32_t)ToriDraw_ModelRead(g_gpu.ids[thing].model)->face_count * 3;
            if( vertices > PART_VERTICES )
            {
                cut(id, vertices * 16, vertices);
                vertices = 0;
            }
        }
        if( what == ASSET && kind == SCENE_MODEL )
            vertices = (uint32_t)ToriDraw_ModelRead(g_gpu.ids[id].data.model)->face_count * 3;
        if( vertices > 0 )
            cut(id, vertices * 16, vertices);
        if( what == ASSET && kind != SCENE_MODEL && kind != SCENE_ANIMATION )
            cut(id, 65536, 0);
    }
    *out = g_gpu.ids[id].parts;
    return g_gpu.ids[id].part_count;
}

/* One part at a time, each in its order. */
static void
gpu_goes_on(
    int id,
    int part)
{
    CHECK(g_gpu.in_slice);
    CHECK(g_gpu.ids[id].what == ASSET || g_gpu.ids[id].what == GROUP);
    if( !g_gpu.id )
    {
        CHECK(part == g_gpu.ids[id].sent);
        g_gpu.id = id;
        g_gpu.part = part;
        g_gpu.baked = 0;
        g_gpu.has_buffer = false;
    }
    CHECK(g_gpu.id == id);
    CHECK(g_gpu.part == part);
}

static void
gpu_bake(
    void* user,
    SceneId id,
    int part,
    uint32_t from,
    uint32_t count)
{
    gpu_goes_on(id, part);
    CHECK(from == g_gpu.baked);
    CHECK(count > 0);
    CHECK(count <= 8192);
    g_gpu.baked += count;
    CHECK(g_gpu.baked <= g_gpu.ids[id].parts[part].vertices);
    g_gpu.bakes++;
    note("bake %d.%d;", id, part);
}

static bool
gpu_buffer(
    void* user,
    SceneId id,
    int part)
{
    gpu_goes_on(id, part);
    CHECK(g_gpu.baked == g_gpu.ids[id].parts[part].vertices);
    CHECK(!g_gpu.has_buffer);
    if( ++g_gpu.buffers % 7 == 0 )
    {
        g_gpu.refused++;
        note("no;");
        return false;
    }
    g_gpu.has_buffer = true;
    note("buffer %d.%d;", id, part);
    return true;
}

static bool
gpu_send(
    void* user,
    SceneId id,
    int part)
{
    bool const flat = g_gpu.ids[id].parts[part].vertices == 0;

    CHECK(g_gpu.in_slice);
    CHECK(part == g_gpu.ids[id].sent);
    if( !flat )
    {
        gpu_goes_on(id, part);
        CHECK(g_gpu.has_buffer);
    }
    if( ++g_gpu.sends % 11 == 0 )
    {
        g_gpu.refused++;
        note("no;");
        return false;
    }
    g_gpu.ids[id].sent++;
    if( !flat )
        g_gpu.id = 0;
    note("send %d.%d;", id, part);
    return true;
}

static struct SceneRenderer const k_gpu = {
    .group_begin = gpu_group_begin,
    .group_add = gpu_group_add,
    .group_end = gpu_group_end,
    .group_show = gpu_group_show,
    .group_drop = gpu_group_drop,
    .posed = gpu_posed,
    .added = gpu_added,
    .removed = gpu_removed,
    .cleared = gpu_cleared,
    .parts = gpu_parts,
    .bake = gpu_bake,
    .buffer = gpu_buffer,
    .send = gpu_send,
};
static struct SceneRenderer const k_software = { 0 };

/* All that it holds now, as one number: what was told, of what, in which order the things are. */
static uint32_t
gpu_holds(void)
{
    uint32_t sum = 2166136261u;

    for( int id = 1; id < IDS; id++ )
    {
        int head[7] = { id,
                        g_gpu.ids[id].what,
                        g_gpu.ids[id].kind,
                        (int)g_gpu.ids[id].sum,
                        g_gpu.ids[id].ended,
                        g_gpu.ids[id].shown,
                        g_gpu.ids[id].sent };

        if( g_gpu.ids[id].what == NOTHING )
            continue;
        sum = sum_bytes(sum, head, sizeof(head));
        if( g_gpu.ids[id].what == THING )
            sum = sum_bytes(sum, &g_gpu.ids[id].place, sizeof(struct ToriDraw_Position));
        if( g_gpu.ids[id].what != GROUP )
            continue;
        for( int i = 0; i < g_gpu.in_order_count; i++ )
            if( g_gpu.ids[g_gpu.in_order[i]].group == id )
                sum = sum_bytes(sum, &g_gpu.in_order[i], sizeof(int));
    }
    return sum;
}

/* ---- the made-up mixer ---- */

static struct
{
    char log[4096];
    int length;
    struct ToriDraw_Sound const* sound[IDS];
} g_mix;

static void
mix_samples(
    void* user,
    SceneId id,
    struct ToriDraw_Sound const* data)
{
    CHECK(!g_mix.sound[id]);
    CHECK(data->sample_count > 0);
    g_mix.sound[id] = data;
    g_mix.length += snprintf(g_mix.log + g_mix.length, 32, "samples;");
}

static void
mix_removed(
    void* user,
    SceneId id)
{
    union SceneData const data = { .sound = (struct ToriDraw_Sound*)g_mix.sound[id] };

    CHECK(g_mix.sound[id]);
    (void)sum_data(SCENE_SOUND, &data);
    g_mix.sound[id] = NULL;
    g_mix.length += snprintf(g_mix.log + g_mix.length, 32, "removed;");
}

static void
mix_play(
    void* user,
    int voice,
    struct SceneHow const* how)
{
    CHECK(g_mix.sound[how->sound]);
    g_mix.length += snprintf(g_mix.log + g_mix.length, 32, "play %d;", voice);
}

static void
mix_change(
    void* user,
    int voice,
    struct SceneHow const* how)
{
    g_mix.length += snprintf(g_mix.log + g_mix.length, 32, "change %d %d;", voice, how->volume);
}

static void
mix_stop(
    void* user,
    int voice)
{
    g_mix.length += snprintf(g_mix.log + g_mix.length, 32, "stop %d;", voice);
}

static struct SceneMixer const k_mixer = { .samples = mix_samples,
                                           .removed = mix_removed,
                                           .play = mix_play,
                                           .change = mix_change,
                                           .stop = mix_stop };

/* ---- the rig: the revision, its types, and v3's own way beside them ---- */

struct Rig
{
    struct GameCoreScheduler* scheduler;
    struct Revision* revision;
    struct Configs* configs;

    struct CacheMounts v3_mounts;
    struct CacheProvider* v3;
    struct ToriDraw_Scene* v3_scene;
    struct UITreeSceneBridge v3_bridge;
};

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
    TASK_AWAIT_TASK(self, CreateTask_RevisionStartup(r->revision));
    TASK_AWAIT_TASK(
        self,
        CreateTask_ConfigsStartup(
            r->configs, &r->revision->cache, RevisionRules_ConfigsKeep(&r->revision->profile)));
    PT_END(&self->pt);
}

static void
startup_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable const k_startup = { .step = startup_step, .free = startup_free };

static void
frame(
    struct Rig* r,
    struct Scene* s,
    uint64_t us)
{
    struct ToriRS_Task* load;

    while( s && (load = Scene_NextLoad(s)) )
        GameCoreScheduler_Start(r->scheduler, load);
    GameCoreScheduler_BeginFrame(r->scheduler);
    g_gpu.in_slice = true;
    GameCoreScheduler_RunSlice(r->scheduler, now_us(NULL) + us, true);
    g_gpu.in_slice = false;
}

/* Until no Load is wanted and no Task is left. */
static void
settle(
    struct Rig* r,
    struct Scene* s)
{
    int frames = 0;

    for( int i = 0; i < 3; i++ )
        do
        {
            frame(r, s, 1000000);
            CHECK(++frames < 100000); /* or a Task waits for what never comes */
        } while( GameCoreScheduler_Count(r->scheduler) > 0 );
}

static void
v3_open(struct Rig* r)
{
    r->v3 = CacheMounts_OpenDat2BuildCache(&r->v3_mounts);
    CacheProvider_SetProfile(r->v3, &r->revision->cache);
    CacheProvider_SetAssetQueue(r->v3, GameCoreScheduler_Queue(r->scheduler));
    CacheProvider_SetTaskWorkers(r->v3, GameCoreScheduler_Workers(r->scheduler));
    r->v3_scene = ToriDraw_SceneNew(TORIDRAW_SCENE_SMALL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    UITreeSceneBridge_Init(&r->v3_bridge, r->v3_scene, r->v3);
}

static void
v3_close(struct Rig* r)
{
    /* It is of the other provider (as_v3). */
    ((struct Dat2BuildCache*)r->v3)->reference_tables[RSCACHE_DAT2_TABLE_ANIMAYAS] = NULL;
    UITreeSceneBridge_Free(&r->v3_bridge);
    ToriDraw_SceneFree(r->v3_scene);
    CacheMounts_CloseBuildCaches(&r->v3_mounts);
}

static void
rig_open(struct Rig* r)
{
    struct GameConfig const config = { .manifest_path = MANIFEST };
    struct Startup* const task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));

    memset(r, 0, sizeof(*r));
    r->scheduler = GameCoreScheduler_New(GameHost_ForScheduler(&k_host), false);
    r->revision = Revision_New(GameConfig_RevisionSource(&config));
    r->configs =
        Configs_New(GameCoreScheduler_Queue(r->scheduler), GameCoreScheduler_Workers(r->scheduler));
    task->task.vtable = &k_startup;
    strcpy(task->task.name, "Startup");
    task->rig = r;
    PT_INIT(&task->pt);
    GameCoreScheduler_Start(r->scheduler, &task->task);
    settle(r, NULL);

    v3_open(r);
}

static void
rig_close(struct Rig* r)
{
    GameCoreScheduler_Clear(r->scheduler);
    v3_close(r);
    Configs_Free(r->configs);
    Revision_Free(r->revision);
    GameCoreScheduler_Free(r->scheduler);
}

static struct Scene*
scene_open(
    struct Rig* r,
    struct SceneRenderer const* renderer,
    size_t keep)
{
    memset(&g_gpu, 0, sizeof(g_gpu));
    memset(&g_mix, 0, sizeof(g_mix));
    return Scene_New(
        Configs_Provider(r->configs),
        renderer,
        &k_mixer,
        r->revision->profile.memory.model_scratch,
        keep);
}

/* ---- an id, from lock to gone ---- */

static void
test_lock(struct Rig* r)
{
    struct Scene* const s = scene_open(r, &k_gpu, 0);
    struct ToriRS_Task* load;
    char expect[256];
    SceneId id;
    SceneId other;

    /* Before the load: an id, empty; the same for the same key; one Load for both. */
    id = Scene_Lock(s, SCENE_SPRITE, 0);
    CHECK(id > 0);
    CHECK(!Scene_Get(s, id));
    CHECK(Scene_Lock(s, SCENE_SPRITE, 0) == id);
    other = Scene_Lock(s, SCENE_MODEL, 0);
    CHECK(other != id);
    Scene_Unlock(s, other); /* before it began: it is not loaded at all */
    load = Scene_NextLoad(s);
    CHECK(load);
    CHECK(!Scene_NextLoad(s));
    GameCoreScheduler_Start(r->scheduler, load);

    /* While it runs: the same id still, and no other Load. */
    frame(r, NULL, 0);
    CHECK(!Scene_Get(s, id));
    CHECK(Scene_Lock(s, SCENE_SPRITE, 0) == id);
    CHECK(!Scene_NextLoad(s));
    CHECK(g_gpu.calls == 0);
    while( !Scene_Get(s, id) )
        frame(r, NULL, 0);
    /* Filled with the last send, and not before. */
    snprintf(expect, sizeof(expect), "added %d;send %d.0;", id, id);
    CHECK(strcmp(g_gpu.log, expect) == 0);
    settle(r, s);

    /* After it. */
    CHECK(Scene_Lock(s, SCENE_SPRITE, 0) == id);
    CHECK(Scene_Get(s, id));
    CHECK(!Scene_NextLoad(s));
    log_empty();
    for( int i = 0; i < 3; i++ )
        Scene_Unlock(s, id);
    CHECK(Scene_Get(s, id)); /* one lock is left */
    CHECK(g_gpu.calls == 2);
    Scene_Unlock(s, id); /* nothing unlocked is kept in this scene */
    snprintf(expect, sizeof(expect), "removed %d;", id);
    CHECK(strcmp(g_gpu.log, expect) == 0);

    /* Unlocked by all while it loads: it is loaded, and goes. And again, from the start. */
    for( int turns = 1; turns < 6; turns++ )
    {
        id = Scene_Lock(s, SCENE_MODEL, 1000);
        for( int i = 0; i < turns; i++ )
            frame(r, s, 0);
        Scene_Unlock(s, id);
        settle(r, s);
        CHECK(!g_gpu.ids[id].what);
    }
    /* Unlocked and locked again while it loads: it stays. */
    id = Scene_Lock(s, SCENE_MODEL, 1000);
    frame(r, s, 0);
    Scene_Unlock(s, id);
    CHECK(Scene_Lock(s, SCENE_MODEL, 1000) == id);
    settle(r, s);
    CHECK(Scene_Get(s, id));
    /* Of the models that came, it is the only one that is still there, and it is told once. */
    CHECK(Scene_NextFilledModel(s) == id);
    while( (other = Scene_NextFilledModel(s)) )
        CHECK(other == id);
    Scene_Free(s);
    CHECK(g_gpu.cleared == 1);
}

static void
test_missing(struct Rig* r)
{
    struct Scene* const s = scene_open(r, &k_gpu, 0);
    SceneId ids[KINDS];

    for( int kind = 0; kind < KINDS; kind++ )
        ids[kind] = Scene_Lock(s, kind, NO_SUCH_ID);
    settle(r, s);
    for( int kind = 0; kind < KINDS; kind++ )
    {
        CHECK(!Scene_Get(s, ids[kind]));
        Scene_Unlock(s, ids[kind]);
        CHECK(Scene_Lock(s, kind, NO_SUCH_ID) == ids[kind]);
        Scene_Unlock(s, ids[kind]);
    }
    CHECK(g_gpu.calls == 0);
    /* Nor does one go for want of room. */
    {
        SceneId const here = Scene_Lock(s, SCENE_MODEL, 1000);

        settle(r, s);
        Scene_Unlock(s, here);
        CHECK(!g_gpu.ids[here].what);
    }
    for( int kind = 0; kind < KINDS; kind++ )
        CHECK(Scene_Lock(s, kind, NO_SUCH_ID) == ids[kind]);
    CHECK(!Scene_NextLoad(s)); /* not asked again */
    Scene_Free(s);
}

/* What is unlocked stays, until together it is over the budget: then the oldest goes. */
static void
test_budget(struct Rig* r)
{
    struct Scene* const s = scene_open(r, &k_gpu, MB / 2);
    enum
    {
        MODELS = 300
    };
    SceneId ids[MODELS];
    int left = 0;

    for( int i = 0; i < MODELS; i++ )
        ids[i] = Scene_Lock(s, SCENE_MODEL, 1000 + i);
    settle(r, s);
    CHECK(Scene_Get(s, ids[0]));
    log_empty();
    for( int i = 0; i < MODELS; i++ )
        Scene_Unlock(s, ids[i]);
    for( int i = 0; i < MODELS; i++ )
    {
        bool const stays = g_gpu.ids[ids[i]].what == ASSET;

        CHECK(stays || left == 0); /* the oldest first */
        left += stays;
    }
    CHECK(left > 0);
    CHECK(left < MODELS);
    /* One that stayed is there at once. */
    CHECK(Scene_Lock(s, SCENE_MODEL, 1000 + MODELS - 1) == ids[MODELS - 1]);
    CHECK(Scene_Get(s, ids[MODELS - 1]));
    CHECK(!Scene_NextLoad(s));
    /* And it is not among the unlocked any more, however many of those go. */
    for( int i = 0; i < MODELS; i++ )
        ids[i] = i < MODELS - 1 ? Scene_Lock(s, SCENE_MODEL, 1000 + i) : ids[i];
    settle(r, s);
    for( int i = 0; i < MODELS - 1; i++ )
        Scene_Unlock(s, ids[i]);
    for( int i = 0; i < MODELS - 1; i++ )
        Scene_Unlock(s, Scene_Lock(s, SCENE_MODEL, 1000 + i));
    CHECK(Scene_Get(s, ids[MODELS - 1]));
    settle(r, s);
    printf("scene: a budget of 0.5 MB keeps %d of %d unlocked models\n", left, MODELS);
    Scene_Free(s);
}

/* ---- every kind, compared with v3 ---- */

static bool
same(
    void const* a,
    void const* b,
    int count,
    size_t size)
{
    if( !a || !b )
        return !a == !b;
    return memcmp(a, b, (size_t)count * size) == 0;
}

static bool
same_model(
    struct ToriDraw_Model const* a,
    struct ToriDraw_Model const* b)
{
    int const v = a->vertex_count;
    int const f = a->face_count;
    int const t = a->textured_face_count;

#define SAME(array, count) same(a->array, b->array, count, sizeof(*a->array))
    if( v != b->vertex_count || f != b->face_count || t != b->textured_face_count ||
        a->flags != b->flags || a->model_priority != b->model_priority )
        return false;
    for( int i = 0; i < f; i++ )
        if( a->face_infos.words && b->face_infos.words &&
            (a->face_infos.words[i >> 4] ^ b->face_infos.words[i >> 4]) >> ((i & 15) * 2) & 3u )
            return false;
    return SAME(vertices_x, v) && SAME(vertices_y, v) && SAME(vertices_z, v) &&
           SAME(face_colors_a, f) && SAME(face_colors_b, f) && SAME(face_colors_c, f) &&
           SAME(face_indices_a, f) && SAME(face_indices_b, f) && SAME(face_indices_c, f) &&
           SAME(face_textures, f) && SAME(face_alphas, f) && SAME(face_colors, f) &&
           SAME(face_priorities, (f + 1) / 2) && SAME(textured_p_coordinate, t) &&
           SAME(textured_m_coordinate, t) && SAME(textured_n_coordinate, t) &&
           SAME(face_texture_coords, f) && !a->face_infos.words == !b->face_infos.words &&
           memcmp(&a->bounds_cylinder, &b->bounds_cylinder, sizeof(a->bounds_cylinder)) == 0;
#undef SAME
}

static bool
same_sprite(
    struct ToriDraw_Sprite const* a,
    struct ToriDraw_Sprite const* b)
{
    return a->width == b->width && a->height == b->height && a->crop_x == b->crop_x &&
           a->crop_y == b->crop_y && a->crop_width == b->crop_width &&
           a->crop_height == b->crop_height && a->trim_x == b->trim_x &&
           a->trim_width == b->trim_width && a->trim_y == b->trim_y &&
           a->trim_height == b->trim_height && a->alpha_channel == b->alpha_channel &&
           same(a->pixels_argb, b->pixels_argb, a->width * a->height, 4);
}

static bool
same_font(
    struct ToriDraw_Font const* a,
    struct ToriDraw_Font const* b)
{
    struct ToriDraw_Font x = *a;
    struct ToriDraw_Font y = *b;

    for( int i = 0; i < TORIDRAW_FONT_GLYPH_COUNT; i++ )
        if( !same(a->glyph_alpha[i], b->glyph_alpha[i], a->glyph_width[i] * a->glyph_height[i], 1) )
            return false;
    memset(x.glyph_alpha, 0, sizeof(x.glyph_alpha));
    memset(y.glyph_alpha, 0, sizeof(y.glyph_alpha));
    return memcmp(&x, &y, sizeof(x)) == 0;
}

static bool
same_texture(
    struct ToriDraw_Texture const* a,
    struct ToriDraw_Texture const* b)
{
    return a->width == b->width && a->height == b->height && a->opaque == b->opaque &&
           a->animation_direction == b->animation_direction &&
           a->animation_speed == b->animation_speed &&
           same(a->texels, b->texels, a->width * a->height, sizeof(int));
}

static bool
same_track(
    struct ToriDraw_SkeletalTrack const* a,
    struct ToriDraw_SkeletalTrack const* b)
{
    return a->frame_count == b->frame_count && a->bone_count == b->bone_count &&
           a->pool_count == b->pool_count &&
           same(a->pool, b->pool, a->pool_count * 16, sizeof(float)) &&
           same(a->index, b->index, a->frame_count * a->bone_count, sizeof(*a->index));
}

static bool
same_animation(
    struct ToriDraw_Animation const* a,
    struct ToriDraw_Animation const* b)
{
    if( a->frame_count != b->frame_count || a->frame_step != b->frame_step ||
        a->is_skeletal != b->is_skeletal || a->priority != b->priority ||
        a->max_loops != b->max_loops || a->stretches != b->stretches ||
        a->frame_sounds.count != b->frame_sounds.count || !a->frames != !b->frames ||
        !a->skeletal != !b->skeletal )
        return false;
    for( int i = 0; a->frames && i < a->frame_count; i++ )
    {
        struct ToriDraw_AnimFrame const* const x = &a->frames[i];
        struct ToriDraw_AnimFrame const* const y = &b->frames[i];

        if( x->id != y->id || x->length != y->length || x->delay != y->delay ||
            !same(x->groups, y->groups, x->length, sizeof(*x->groups)) ||
            !same(x->x, y->x, x->length, sizeof(*x->x)) ||
            !same(x->y, y->y, x->length, sizeof(*x->y)) ||
            !same(x->z, y->z, x->length, sizeof(*x->z)) )
            return false;
    }
    return !a->skeletal || (same_track(&a->skeletal->palette, &b->skeletal->palette) &&
                            same_track(&a->skeletal->locals, &b->skeletal->locals));
}

static struct
{
    char const* name;
    int ids;  /* the cache's last, and one */
    int step; /* so many are compared: each `step`th */
} const k_kinds[KINDS] = {
    [SCENE_MODEL] = { "model",     66000, 151 },
    [SCENE_SPRITE] = { "sprite",    8500,  41  },
    [SCENE_FONT] = { "font",      8500,  1   },
    [SCENE_TEXTURE] = { "texture",   300,   1   },
    [SCENE_ANIMATION] = { "animation", 16000, 37  },
    [SCENE_SOUND] = { "sound",     14000, 173 },
};

static struct ToriRS_Task*
v3_load(
    struct Rig* r,
    enum SceneKind kind,
    int id)
{
    return kind == SCENE_MODEL       ? CreateTask_ModelLoad(r->v3, id)
           : kind == SCENE_SPRITE    ? CreateTask_SpriteLoad(r->v3, id)
           : kind == SCENE_FONT      ? CreateTask_FontLoad(r->v3, id)
           : kind == SCENE_TEXTURE   ? CreateTask_TextureLoad(r->v3, id)
           : kind == SCENE_ANIMATION ? CreateTask_SequenceLoad(r->v3, r->v3_scene, id)
                                     : CreateTask_SoundLoad(r->v3, id);
}

static void
v3_run(
    struct Rig* r,
    struct ToriRS_Task* task)
{
    if( task )
        GameCoreScheduler_Start(r->scheduler, task);
    while( GameCoreScheduler_Count(r->scheduler) > 0 )
        frame(r, NULL, 1000000);
}

/* v3's own of the same key is the same; or neither is there. */
static bool
as_v3(
    struct Rig* r,
    enum SceneKind kind,
    int id,
    union SceneData const* ours)
{
    v3_run(r, v3_load(r, kind, id));
    if( kind == SCENE_MODEL )
    {
        int const at = UITreeSceneBridge_EnsureModel(&r->v3_bridge, id);

        return at < 0 ? !ours
                      : ours && same_model(
                                    ToriDraw_ModelRead(ours->model),
                                    ToriDraw_ModelRead(ToriDraw_SceneModelGet(r->v3_scene, at)));
    }
    if( kind == SCENE_SPRITE )
    {
        int count = 0;
        int const at = UITreeSceneBridge_EnsureSprite(&r->v3_bridge, id);
        struct ToriDraw_Sprite** const theirs =
            at < 0 ? NULL : ToriDraw_SceneSpriteGet(r->v3_scene, at, &count);

        if( !theirs || !ours )
            return !theirs == !ours;
        if( count != ours->sprite.count )
            return false;
        for( int i = 0; i < count; i++ )
            if( !same_sprite(ours->sprite.frames[i], theirs[i]) )
                return false;
        return true;
    }
    if( kind == SCENE_FONT )
    {
        int const at = UITreeSceneBridge_EnsureFont(&r->v3_bridge, id);

        return at < 0 ? !ours
                      : ours && same_font(ours->font, ToriDraw_SceneFontGet(r->v3_scene, at));
    }
    if( kind == SCENE_TEXTURE )
    {
        if( UITreeSceneBridge_PublishTextures(&r->v3_bridge, &id, 1) == 0 )
            return !ours;
        return ours && same_texture(
                           ours->texture.pixels,
                           ToriDraw_SceneTexState(r->v3_scene)->texture_map.textures[id]);
    }
    if( kind == SCENE_ANIMATION )
    {
        struct ToriDraw_Animation* const theirs = ToriDraw_SceneAnimationGet(r->v3_scene, id);

        CHECK(theirs);
        if( theirs->is_skeletal )
        {
            /* What v3's App has in its table of loads. */
            if( !dat2_buildcache_reference_table_has(
                    (struct Dat2BuildCache*)r->v3, RSCACHE_DAT2_TABLE_ANIMAYAS) )
            {
                struct Dat2BuildCache* const from =
                    (struct Dat2BuildCache*)Configs_Provider(r->configs);

                ((struct Dat2BuildCache*)r->v3)->reference_tables[RSCACHE_DAT2_TABLE_ANIMAYAS] =
                    from->reference_tables[RSCACHE_DAT2_TABLE_ANIMAYAS];
            }
            v3_run(r, CreateTask_SkeletalLoad(r->v3, r->v3_scene, id));
        }
        if( theirs->frame_count == 0 || (theirs->is_skeletal && !theirs->skeletal) )
            return !ours;
        return ours && same_animation(ours->animation, theirs);
    }
    {
        struct ToriRS_Sound const* const theirs = CacheProvider_SoundGet(r->v3, id);

        if( !theirs || !ours )
            return (!theirs || theirs->sample_count <= 0) && !ours;
        if( theirs->sample_count != ours->sound->sample_count ||
            theirs->sample_rate != ours->sound->sample_rate ||
            theirs->loop_start != ours->sound->loop_start ||
            theirs->loop_end != ours->sound->loop_end ||
            theirs->queue_delay != ours->sound->queue_delay )
            return false;
        for( int i = 0; i < theirs->sample_count; i++ )
            if( ours->sound->samples[i] !=
                (theirs->pcm16 ? theirs->pcm16[i] : (int16_t)(((int)theirs->pcm[i] - 128) * 256)) )
                return false;
        return true;
    }
}

/* One at a time, a turn a frame: so a frame is the longest that one Load has. */
static void
test_kind(
    struct Rig* r,
    struct Scene* s,
    enum SceneKind kind)
{
    int const step = getenv("V4_SCENE_EVERY") ? 1 : k_kinds[kind].step;
    uint32_t longest = 0;
    int longest_id = -1;
    int compared = 0;
    int curves = 0;
    int over = 0;
    int here = 0;

    for( int id = 0; id < k_kinds[kind].ids; id += step )
    {
        SceneId const at = Scene_Lock(s, kind, id);
        uint32_t most = 0;

        do
        {
            frame(r, s, 0);
            if( GameCoreScheduler_FirstTurnsUs(r->scheduler) > most )
                most = GameCoreScheduler_FirstTurnsUs(r->scheduler);
        } while( GameCoreScheduler_Count(r->scheduler) > 0 );
        if( most > 1000 )
        {
            over++;
            printf("scene: %s %d: a turn of %.2f ms\n", k_kinds[kind].name, id, most / 1000.0);
        }
        if( most > longest )
        {
            longest = most;
            longest_id = id;
        }
        here += Scene_Get(s, at) != NULL;
        curves +=
            kind == SCENE_ANIMATION && Scene_Get(s, at) && Scene_Get(s, at)->animation->skeletal;
        if( !as_v3(r, kind, id, Scene_Get(s, at)) )
        {
            printf("FAIL %s %d is not as v3 has it\n", k_kinds[kind].name, id);
            exit(1);
        }
        Scene_Unlock(s, at);
        if( ++compared % 2000 == 0 ) /* v3 keeps all that it has made */
        {
            v3_close(r);
            v3_open(r);
        }
    }
    CHECK(here > 0);
    CHECK(kind != SCENE_ANIMATION || curves > 0);
    CHECK(ToriDraw_SceneEvents(Scene_ToriDraw(s))->count == 0);
    printf(
        "scene: %d %ss as v3 has them; the longest turn of a Load %.2f ms (%s %d), %d Loads had "
        "one over 1 ms\n",
        here,
        k_kinds[kind].name,
        longest / 1000.0,
        k_kinds[kind].name,
        longest_id,
        over);
}

static void
test_kinds(struct Rig* r)
{
    /* The software one: the other sums up all that it is handed, and that is not the Load's
     * time. */
    struct Scene* const s = scene_open(r, &k_software, 4 * MB);

    for( int kind = 0; kind < KINDS; kind++ )
        test_kind(r, s, kind);
    Scene_Free(s);
}

/* A hundred Loads together: all are filled, each has its turn in every frame. */
static void
test_many(struct Rig* r)
{
    struct Scene* const s = scene_open(r, &k_gpu, 0);
    enum
    {
        SPRITES = 400
    };
    SceneId ids[SPRITES];
    uint64_t const began = now_us(NULL);
    uint32_t longest = 0;
    int frames = 0;

    for( int i = 0; i < SPRITES; i++ )
        ids[i] = Scene_Lock(s, SCENE_SPRITE, i);
    do
    {
        frame(r, s, 2000);
        frames++;
        if( GameCoreScheduler_FirstTurnsUs(r->scheduler) > longest )
            longest = GameCoreScheduler_FirstTurnsUs(r->scheduler);
    } while( GameCoreScheduler_Count(r->scheduler) > 0 );
    printf(
        "scene: %d sprites at once in %d frames, %.1f ms; one turn for each took %.1f ms at most\n",
        SPRITES,
        frames,
        (double)(now_us(NULL) - began) / 1000,
        longest / 1000.0);
    CHECK(Scene_Get(s, ids[SPRITES - 1]));
    CHECK(g_gpu.refused > 0);
    Scene_Free(s);
}

/* ---- groups ---- */

/* A model of its own, as a builder of zones makes it. */
static struct ToriDraw_ModelHandle
a_model(
    struct Rig* r,
    int at)
{
    static int const from[] = { 1000, 1007, 1019, 2010, 2030, 2500, 3003, 4400 };
    int const id = from[at % 8];
    struct ToriDraw_ModelHandle handle = { .kind = TORIDRAWMK_MODEL };

    v3_run(r, CreateTask_ModelLoad(r->v3, id));
    handle.u.model.model = ToriDraw_ModelFromToriRS(CacheProvider_ModelGet(r->v3, id));
    CHECK(handle.u.model.model);
    return handle;
}

static struct ToriDraw_Position
a_place(int at)
{
    return (struct ToriDraw_Position){
        .x = 3200 * 128 + at % 8 * 128, .y = -at, .z = 3216 * 128 + at / 8 % 8 * 128, .yaw = at
    };
}

static uint64_t g_longest_told_ns;
static char const* g_longest_told;

/* What a packet calls. */
#define TOLD(call)                                                                                 \
    do                                                                                             \
    {                                                                                              \
        uint64_t const told_at = clock_gettime_nsec_np(CLOCK_MONOTONIC);                           \
        call;                                                                                      \
        if( clock_gettime_nsec_np(CLOCK_MONOTONIC) - told_at > g_longest_told_ns )                 \
        {                                                                                          \
            g_longest_told_ns = clock_gettime_nsec_np(CLOCK_MONOTONIC) - told_at;                  \
            g_longest_told = #call;                                                                \
        }                                                                                          \
    } while( 0 )

static SceneId
a_zone(
    struct Rig* r,
    struct Scene* s,
    int things,
    SceneId* out)
{
    SceneId const zone = Scene_GroupBegin(s, SCENE_STILL, &k_corner);

    for( int i = 0; i < things; i++ )
    {
        struct ToriDraw_ModelHandle const model = a_model(r, i);
        struct ToriDraw_Position const place = a_place(i);

        TOLD(out[i] = Scene_GroupAdd(s, zone, model, &place));
    }
    return zone;
}

static void
test_still(struct Rig* r)
{
    struct Scene* const s = scene_open(r, &k_gpu, 0);
    SceneId few[3];
    SceneId ids[300];
    SceneId const zone = a_zone(r, s, 3, few);
    SceneId const other = a_zone(r, s, 300, ids);
    char expect[512];

    /* Told in one go, at its end; baked, sent and shown by the Task. (The textures are there:
     * test_textures.) */
    CHECK(g_gpu.calls == 0);
    settle(r, s);
    log_empty();
    Scene_GroupEnd(s, zone);
    snprintf(
        expect,
        sizeof(expect),
        "begin %d;add %d;add %d;add %d;end %d;",
        zone,
        few[0],
        few[1],
        few[2],
        zone);
    CHECK(strcmp(g_gpu.log, expect) == 0);
    Scene_GroupShow(s, zone);
    CHECK(strcmp(g_gpu.log, expect) == 0); /* not yet: it is not up */
    log_empty();
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneUpload(s, zone));
    while( !g_gpu.ids[zone].shown )
        frame(r, NULL, 0);
    snprintf(
        expect, sizeof(expect), "bake %d.0;buffer %d.0;send %d.0;show %d;", zone, zone, zone, zone);
    CHECK(strcmp(g_gpu.log, expect) == 0);

    /* A large one: in parts, each baked in pieces. */
    TOLD(Scene_GroupEnd(s, other));
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneUpload(s, other));
    settle(r, NULL);
    CHECK(g_gpu.ids[other].part_count > 1);
    CHECK(g_gpu.bakes > g_gpu.ids[other].part_count);
    CHECK(!g_gpu.ids[other].shown);
    Scene_GroupShow(s, other);
    CHECK(g_gpu.ids[other].shown);

    /* A door goes: its thing alone. Then the old map. */
    log_empty();
    TOLD(Scene_Remove(s, ids[2]));
    snprintf(expect, sizeof(expect), "removed %d;", ids[2]);
    CHECK(strcmp(g_gpu.log, expect) == 0);
    TOLD(Scene_GroupDrop(s, other));
    Scene_GroupDrop(s, zone);
    CHECK(g_gpu.in_order_count == 0);

    /* One that is dropped in the middle of its bake, while another is wanted: that one goes on. */
    {
        SceneId const first = a_zone(r, s, 300, ids);
        SceneId const second = a_zone(r, s, 10, ids);

        Scene_GroupEnd(s, first);
        Scene_GroupEnd(s, second);
        GameCoreScheduler_Start(r->scheduler, CreateTask_SceneUpload(s, first));
        GameCoreScheduler_Start(r->scheduler, CreateTask_SceneUpload(s, second));
        while( g_gpu.id != first )
            frame(r, NULL, 0);
        TOLD(Scene_GroupDrop(s, first));
        settle(r, NULL);
        CHECK(g_gpu.ids[second].sent == 1);
    }
    Scene_Free(s);
}

static void
test_moving(struct Rig* r)
{
    struct Scene* const s = scene_open(r, &k_gpu, 0);
    SceneId const group = Scene_GroupBegin(s, SCENE_MOVING, NULL);
    struct ToriDraw_Position place = a_place(0);
    struct ToriDraw_ModelHandle model = a_model(r, 0);
    SceneId ids[50];
    char expect[256];

    Scene_GroupEnd(s, group);
    Scene_GroupShow(s, group); /* nothing of it is sent before the picture */
    CHECK(g_gpu.ids[group].shown);
    ids[0] = Scene_GroupAdd(s, group, model, &place);
    for( int i = 1; i < 50; i++ )
        ids[i] = Scene_GroupAdd(s, group, a_model(r, i), &place);
    CHECK(g_gpu.in_order_count == 50);

    log_empty();
    /* A new pose, where the model is. */
    model.u.model.model->vertices_y[0] += 5;
    place.x += 128;
    TOLD(Scene_SetPosed(s, ids[0], model, &place));
    CHECK(g_gpu.ids[ids[0]].place.x == place.x);
    /* Another model: the one before is freed after the call (gpu_posed reads it). */
    model = a_model(r, 3);
    TOLD(Scene_SetPosed(s, ids[0], model, &place));
    Scene_Remove(s, ids[0]);
    snprintf(expect, sizeof(expect), "posed %d;posed %d;removed %d;", ids[0], ids[0], ids[0]);
    CHECK(strcmp(g_gpu.log, expect) == 0);
    CHECK(g_gpu.bakes == 0);
    Scene_GroupDrop(s, group);
    Scene_Free(s);
}

/* What two things cover of the ground, as one patch: every face of theirs is on it, unless it
 * stands on its edge, it goes no further than a cell, and lies as low as the lower one. (That it is
 * v3's: the pictures of a harbour with its boats laid flat.) */
static void
test_patch(struct Rig* r)
{
    struct Scene* const s = scene_open(r, &k_gpu, 0);
    SceneId const group = Scene_GroupBegin(s, SCENE_MOVING, NULL);
    struct ToriDraw_Position places[2] = { a_place(1), a_place(5) };
    struct ToriDraw_ModelHandle const models[2] = { a_model(r, 0), a_model(r, 4) };
    struct ToriDraw_ModelHandle handle;
    struct ToriDraw_Position place;
    struct ToriDraw_Model const* patch;
    SceneId ids[2];
    SceneId id;
    int box[2][4] = {
        { INT_MAX, INT_MAX, INT_MIN, INT_MIN },
        { INT_MAX, INT_MAX, INT_MIN, INT_MIN }
    };
    int low = INT_MIN;

    places[0].yaw = places[1].yaw = 0;
    for( int i = 0; i < 2; i++ )
        ids[i] = Scene_GroupAdd(s, group, models[i], &places[i]);
    Scene_GroupEnd(s, group);
    Scene_GroupShow(s, group);
    CHECK(Scene_AddGroundPatch(s, group, ids, 0, 1234) == 0);
    id = Scene_AddGroundPatch(s, group, ids, 2, 1234);
    CHECK(id && Scene_FindThing(s, id, &handle, &place));
    patch = ToriDraw_ModelRead(handle);
    CHECK(patch->face_count > 0 && patch->face_count % 2 == 0);
    for( int f = 0; f < patch->face_count; f++ )
        CHECK(patch->face_colors_a[f] == 1234 && patch->face_colors_c[f] == TORIDRAWHSL16_FLAT);
    for( int v = 0; v < patch->vertex_count; v++ )
    {
        int const x = place.x + patch->vertices_x[v];
        int const z = place.z + patch->vertices_z[v];

        CHECK(patch->vertices_y[v] == 0 && x % 16 == 0 && z % 16 == 0);
        box[0][0] = x < box[0][0] ? x : box[0][0];
        box[0][1] = z < box[0][1] ? z : box[0][1];
        box[0][2] = x > box[0][2] ? x : box[0][2];
        box[0][3] = z > box[0][3] ? z : box[0][3];
    }
    for( int i = 0; i < 2; i++ )
    {
        struct ToriDraw_Model const* const m = models[i].u.model.model;

        for( int f = 0; f < m->face_count * 3; f++ )
        {
            int const corner[3] = { m->face_indices_a[f / 3],
                                    m->face_indices_b[f / 3],
                                    m->face_indices_c[f / 3] };
            int const v = corner[f % 3];
            int const x = places[i].x + m->vertices_x[v];
            int const z = places[i].z + m->vertices_z[v];
            int const y = places[i].y + m->vertices_y[v];
            int const area = (m->vertices_x[corner[1]] - m->vertices_x[corner[0]]) *
                                 (m->vertices_z[corner[2]] - m->vertices_z[corner[0]]) -
                             (m->vertices_z[corner[1]] - m->vertices_z[corner[0]]) *
                                 (m->vertices_x[corner[2]] - m->vertices_x[corner[0]]);
            bool on = false;

            low = y > low ? y : low;
            if( abs(area) < 128 )
                continue; /* it stands on its edge */
            for( int q = 0; q < patch->vertex_count; q += 4 )
                on |= x >= place.x + patch->vertices_x[q] && z >= place.z + patch->vertices_z[q] &&
                      x <= place.x + patch->vertices_x[q + 2] &&
                      z <= place.z + patch->vertices_z[q + 2];
            CHECK(on);
            box[1][0] = x < box[1][0] ? x : box[1][0];
            box[1][1] = z < box[1][1] ? z : box[1][1];
            box[1][2] = x > box[1][2] ? x : box[1][2];
            box[1][3] = z > box[1][3] ? z : box[1][3];
        }
    }
    CHECK(place.y == low);
    for( int i = 0; i < 4; i++ )
        CHECK(abs(box[0][i] - box[1][i]) <= 16);
    Scene_GroupDrop(s, group);
    Scene_Free(s);
}

/* The textures that a model names come by themselves, a model's of an asset as those of a zone. */
static void
test_textures(struct Rig* r)
{
    struct Scene* const s = scene_open(r, &k_gpu, 0);
    int named = 0;
    int here = 0;

    for( int id = 0; id < 4000 && named == 0; id++ )
    {
        struct ToriRS_Model const* model;

        v3_run(r, CreateTask_ModelLoad(r->v3, id));
        model = CacheProvider_ModelGet(r->v3, id);
        for( int i = 0; model && model->face_textures && i < model->face_count; i++ )
            named += model->face_textures[i] >= 0;
        if( named > 0 )
            Scene_Lock(s, SCENE_MODEL, id);
    }
    CHECK(named > 0);
    settle(r, s);
    for( int id = 1; id < IDS; id++ )
        here += g_gpu.ids[id].what == ASSET && g_gpu.ids[id].kind == SCENE_TEXTURE &&
                g_gpu.ids[id].sent == 1;
    CHECK(here > 0);
    CHECK(ToriDraw_SceneTexState(Scene_ToriDraw(s))->texture_map.count > 0);
    Scene_Free(s);
}

/* A zone of one model, all of whose faces have this texture. */
static SceneId
a_textured_zone(
    struct Rig* r,
    struct Scene* s,
    int texture)
{
    struct ToriDraw_ModelHandle const handle = a_model(r, 0);
    struct ToriDraw_Model* const model = handle.u.model.model;
    struct ToriDraw_Position const place = a_place(0);
    SceneId const zone = Scene_GroupBegin(s, SCENE_STILL, &k_corner);

    TORIDRAW_FREE(model->face_textures);
    model->face_textures =
        TORIDRAW_MALLOC((size_t)model->face_count * sizeof(*model->face_textures));
    for( int i = 0; i < model->face_count; i++ )
        model->face_textures[i] = (faceint_t)texture;
    Scene_GroupAdd(s, zone, handle, &place);
    Scene_GroupEnd(s, zone);
    return zone;
}

static SceneId
gpu_texture(int name)
{
    for( int id = 1; id < IDS; id++ )
        if( g_gpu.ids[id].what == ASSET && g_gpu.ids[id].kind == SCENE_TEXTURE &&
            g_gpu.ids[id].data.texture.name == name )
            return id;
    return 0;
}

/* What is baked reads the textures: so a zone is not begun before they are up, or known to be
 * missing. */
static void
test_textures_first(struct Rig* r)
{
    enum
    {
        HERE = 3,
        MISSING = 2000
    };
    struct Scene* const s = scene_open(r, &k_gpu, 0);
    SceneId const late = a_textured_zone(r, s, HERE);
    SceneId const never = a_textured_zone(r, s, MISSING);
    SceneId model;

    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneUpload(s, late));
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneUpload(s, never));
    /* Nobody starts the Loads. The two wait, and have no turn in any frame but the first. */
    for( int i = 0; i < 20; i++ )
        frame(r, NULL, 1000);
    CHECK(g_gpu.bakes == 0);
    CHECK(g_gpu.ids[late].part_count == 0);
    CHECK(GameCoreScheduler_Count(r->scheduler) == 2);
    CHECK(!GameCoreScheduler_HadWork(r->scheduler));
    settle(r, s);
    CHECK(gpu_texture(HERE));
    CHECK(!gpu_texture(MISSING));
    CHECK(g_gpu.ids[late].sent == 1);
    CHECK(g_gpu.ids[never].sent == 1);

    /* After a loss: in the round of everything, and when the zone's own Task is in its middle. */
    for( int own = 0; own < 2; own++ )
    {
        SceneId const third = own ? a_textured_zone(r, s, HERE) : 0;

        if( own )
        {
            GameCoreScheduler_Start(r->scheduler, CreateTask_SceneUpload(s, third));
            while( g_gpu.baked == 0 )
                frame(r, NULL, 0);
        }
        GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
        while( !g_gpu.ids[late].sent || !g_gpu.ids[never].sent || (own && !g_gpu.ids[third].sent) )
        {
            SceneId const texture = gpu_texture(HERE);

            CHECK((texture && g_gpu.ids[texture].sent) || !g_gpu.id || g_gpu.id == texture);
            frame(r, NULL, 0);
        }
        settle(r, s);
    }

    /* A model of the cache too: it has its upload. */
    for( model = 0; model == 0; )
        for( int id = 0; id < 4000 && model == 0; id++ )
        {
            struct ToriRS_Model const* from;

            v3_run(r, CreateTask_ModelLoad(r->v3, id));
            from = CacheProvider_ModelGet(r->v3, id);
            for( int i = 0; from && from->face_textures && i < from->face_count && model == 0; i++ )
                if( from->face_textures[i] >= 0 && from->face_textures[i] != HERE )
                    model = Scene_Lock(s, SCENE_MODEL, id);
        }
    GameCoreScheduler_Start(r->scheduler, Scene_NextLoad(s));
    for( int i = 0; i < 20; i++ )
        frame(r, NULL, 1000);
    CHECK(g_gpu.ids[model].what == ASSET);
    CHECK(!Scene_Get(s, model));
    settle(r, s);
    CHECK(Scene_Get(s, model));
    Scene_Free(s);
}

/* ---- everything told again ---- */

static void
test_again(struct Rig* r)
{
    struct Scene* const s = scene_open(r, &k_gpu, 0);
    SceneId ids[200];
    SceneId things[50];
    SceneId third;
    SceneId zones[4];
    SceneId moving;
    struct ToriDraw_Position place = a_place(9);
    uint32_t before;

    for( int i = 0; i < 200; i++ )
        ids[i] = Scene_Lock(s, i % KINDS, i % KINDS == SCENE_FONT ? 494 : 10 + i);
    for( int i = 0; i < 4; i++ )
    {
        zones[i] = a_zone(r, s, 40 + i, things);
        Scene_GroupEnd(s, zones[i]);
        GameCoreScheduler_Start(r->scheduler, CreateTask_SceneUpload(s, zones[i]));
        if( i > 0 )
            Scene_GroupShow(s, zones[i]);
        settle(r, s);
    }
    moving = Scene_GroupBegin(s, SCENE_MOVING, NULL);
    for( int i = 0; i < 20; i++ )
        third = Scene_GroupAdd(s, moving, a_model(r, i), &place);
    Scene_GroupEnd(s, moving);
    Scene_GroupShow(s, moving);
    place.yaw = 77;
    Scene_SetPosed(s, third, a_model(r, 5), &place);
    settle(r, s);
    before = gpu_holds();
    CHECK(Scene_Get(s, ids[0]));

    /* A piece at a time: a frame has one turn of it, which tells of one id or does one piece. */
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
    CHECK(gpu_holds() != before);
    CHECK(!Scene_Get(s, ids[0])); /* nothing of it is on the GPU */
    log_empty();
    frame(r, NULL, 0);
    frame(r, NULL, 0);
    CHECK(g_gpu.log_length < 40);
    settle(r, NULL);
    CHECK(gpu_holds() == before);
    CHECK(Scene_Get(s, ids[0]));

    /* Lost again in the middle, and with the game going on: what goes meanwhile is told of no more,
     * what comes is told of once. */
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
    while( !g_gpu.id || g_gpu.baked == 0 )
        frame(r, NULL, 0);
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
    Scene_Unlock(s, ids[180]);
    Scene_GroupDrop(s, zones[3]);
    place.yaw = 78;
    Scene_SetPosed(s, third, a_model(r, 6), &place);
    Scene_GroupAdd(s, moving, a_model(r, 2), &place);
    Scene_Lock(s, SCENE_MODEL, 3000);
    settle(r, s);
    before = gpu_holds();
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
    settle(r, s);
    CHECK(gpu_holds() == before);
    CHECK(g_gpu.ids[third].place.yaw == 78);
    Scene_Free(s);
}

/* ---- the software renderer, the mixer ---- */

static void
test_software(struct Rig* r)
{
    struct Scene* const s = scene_open(r, &k_software, 0);
    SceneId const sprite = Scene_Lock(s, SCENE_SPRITE, 0);
    SceneId const font = Scene_Lock(s, SCENE_FONT, 494);
    SceneId const model = Scene_Lock(s, SCENE_MODEL, 1000);
    SceneId things[20];
    SceneId const zone = a_zone(r, s, 20, things);
    int count = 0;

    settle(r, s);
    /* Filled means in memory, and v3's renderer finds it where it always looks. */
    CHECK(Scene_Get(s, model));
    CHECK(
        Scene_Get(s, sprite)->sprite.frames ==
        ToriDraw_SceneSpriteGet(Scene_ToriDraw(s), sprite, &count));
    CHECK(count == Scene_Get(s, sprite)->sprite.count);
    CHECK(Scene_Get(s, font)->font == ToriDraw_SceneFontGet(Scene_ToriDraw(s), font));
    Scene_GroupEnd(s, zone);
    Scene_GroupShow(s, zone);
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneUpload(s, zone));
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
    settle(r, s);
    CHECK(Scene_Get(s, model));
    Scene_Remove(s, things[2]);
    Scene_GroupDrop(s, zone);
    Scene_Unlock(s, sprite);
    CHECK(!ToriDraw_SceneSpriteHas(Scene_ToriDraw(s), sprite));
    CHECK(g_gpu.calls == 0);
    Scene_Free(s);
}

static void
test_mixer(struct Rig* r)
{
    struct Scene* const s = scene_open(r, &k_gpu, 0);
    struct SceneHow how = {
        .sound = Scene_Lock(s, SCENE_SOUND, 10), .volume = 255, .pan = 8192, .rate = 256
    };

    settle(r, s);
    CHECK(Scene_Get(s, how.sound));
    Scene_PlayVoice(s, 1, &how);
    Scene_PlayVoice(s, 2, &how);
    how.volume = 100;
    Scene_ChangeVoice(s, 2, &how);
    /* The renderer's loss is not the mixer's. */
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
    settle(r, s);
    CHECK(Scene_Get(s, how.sound));
    Scene_StopVoice(s, 1);
    Scene_Unlock(s, how.sound);
    CHECK(strcmp(g_mix.log, "samples;play 1;play 2;change 2 100;stop 1;removed;") == 0);
    CHECK(strcmp(g_gpu.log, "cleared;") == 0);
    Scene_Free(s);
}

/* ---- what a packet waits for ---- */

static void
test_quick(struct Rig* r)
{
    struct Scene* const s = scene_open(r, &k_software, 64 * MB);
    enum
    {
        MANY = 2000
    };
    static SceneId ids[MANY];

    g_longest_told_ns = 0;
    for( int i = 0; i < MANY; i++ )
        TOLD(ids[i] = Scene_Lock(s, SCENE_MODEL, 100 + i));
    settle(r, s);
    for( int i = 0; i < MANY; i++ )
        TOLD(ids[i] = Scene_Lock(s, SCENE_MODEL, 100 + i));
    for( int i = 0; i < MANY; i++ )
        TOLD(Scene_Unlock(s, ids[i]));
    for( int zones = 0; zones < 20; zones++ )
    {
        SceneId const zone = a_zone(r, s, 300, ids);

        TOLD(Scene_GroupEnd(s, zone));
        TOLD(Scene_Remove(s, ids[2]));
        TOLD(Scene_GroupDrop(s, zone));
    }
    printf(
        "scene: the longest call that a packet makes: %.0f us, %s\n",
        g_longest_told_ns / 1000.0,
        g_longest_told);
    CHECK(g_longest_told_ns < 5000000);
    Scene_Free(s);
}

int
main(void)
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    struct Rig rig;
    intptr_t before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("scene: SKIPPED, there is no cache.osrs243\n");
        return 0;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);

    before = ToriMem_LiveTotal();
    rig_open(&rig);
    test_lock(&rig);
    test_missing(&rig);
    test_budget(&rig);
    test_kinds(&rig);
    test_many(&rig);
    test_still(&rig);
    test_moving(&rig);
    test_patch(&rig);
    test_textures(&rig);
    test_textures_first(&rig);
    test_again(&rig);
    test_software(&rig);
    test_mixer(&rig);
    test_quick(&rig);

    /* Freed in the middle of its Loads. */
    {
        struct Scene* const s = scene_open(&rig, &k_gpu, 0);

        for( int i = 0; i < 60; i++ )
            Scene_Lock(s, i % KINDS, 20 + i);
        for( int i = 0; i < 3; i++ )
            frame(&rig, s, 0);
        CHECK(GameCoreScheduler_Count(rig.scheduler) > 0);
        GameCoreScheduler_Clear(rig.scheduler);
        Scene_Free(s);
    }
    rig_close(&rig);
    /* What the process keeps for the next model or archive. */
    ToriDraw_NormalsPoolDrain();
    ToriMem_PagePoolRelease();
    if( ToriMem_LiveTotal() != before )
    {
        ToriMem_DumpTree(stdout);
        printf("FAIL %ld bytes are left\n", (long)(ToriMem_LiveTotal() - before));
        return 1;
    }
    PlatformX_IO_Free(g_px);
    RSCache_Dat2DiskFree(disk);
    printf("scene: PASS\n");
    return 0;
}
