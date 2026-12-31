/*
 * Scene over cache.osrs243: `make -C v4 test-scene`. Three platforms are made up. One with a GPU
 * reads the commands and does the uploads, writes down what it was told, and holds what it was
 * handed to the rules of scene/commands.h: it reads it once more when it is told that it goes. A
 * software one only reads. And one has nobody who draws. Each asset is compared with what v3's own
 * loaders and its interface bridge make of it. V4_SCENE_EVERY=1: every id of the cache, some
 * minutes. V4_LATE_IO=1: nothing is answered in the turn that sees it first.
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
#include "game/scene_loads.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_x_io.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "test/run_frame.h"
#include "toridraw.h"
#include "toridraw_alloc.h"
#include "toridraw_animation.h"
#include "toridraw_font.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"
#include "toridraw_scene.h"
#include "toridraw_sprite.h"
#include "worker/vertex_maker.h"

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

static IoServer g_serves = serve;

static struct GameHost const k_host = { .now_us = now_us };

/* ---- the made-up renderer: a GPU, and what it has read ---- */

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
        bool shown;
        int sent;
        int part_count;
        bool has_buffer[64];
    } ids[IDS];
    int in_order[IDS]; /* things, in the order in which they came */
    int in_order_count;

    uint64_t held[64]; /* the contents of zones that were let go */
    int held_count;
    uint64_t contents[IDS]; /* of groups */

    uint32_t begin; /* the last SCENE_BEGIN */
    int calls;      /* all that it was told and asked */
    int uploads;
    int refused;
    int vertices; /* things that came with some */
    bool refuses;
    char log[LOG]; /* since it was last emptied */
    int log_length;
};

static struct Gpu g_gpu;
static struct SceneCommands* g_commands; /* NULL: nobody draws */
static struct MixerCommands* g_mixer_commands;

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
    if( kind == SCENE_SOUND )
        return sum_bytes(sum, data->sound->samples, (size_t)data->sound->sample_count * 2);
    return sum;
}

/* ---- two formats of vertices ---- */

static void
make_vertices(
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place,
    int32_t* out,
    int words)
{
    struct ToriDraw_Model const* const m = ToriDraw_ModelRead(model);

    for( int face = 0; face < m->face_count; face++ )
        for( int i = 0; i < words; i++ )
            *out++ = i == 0   ? m->vertices_x[m->face_indices_a[face]] + place->x
                     : i == 1 ? m->vertices_z[m->face_indices_b[face]] + place->z
                              : m->face_colors_a[face] + i + place->yaw;
}

static size_t
faces_of(struct ToriDraw_ModelHandle model)
{
    return (size_t)ToriDraw_ModelRead(model)->face_count;
}

static size_t
bytes_a(struct ToriDraw_ModelHandle model)
{
    return faces_of(model) * 12;
}

static void
make_a(
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place,
    void* out)
{
    make_vertices(model, place, out, 3);
}

static size_t
bytes_b(struct ToriDraw_ModelHandle model)
{
    return faces_of(model) * 24;
}

static void
make_b(
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place,
    void* out)
{
    make_vertices(model, place, out, 6);
}

static struct VertexMaker const k_makers[] = {
    [1] = { .face_bytes = 12, .bytes = bytes_a, .make = make_a },
    [2] = { .face_bytes = 24, .bytes = bytes_b, .make = make_b },
};
static int g_maker; /* that the renderer wants */

static void
check_vertices(
    struct SceneThing const* thing,
    struct ToriDraw_Position const* corner)
{
    static int32_t mine[1 << 20];
    struct ToriDraw_Position place = thing->place;
    size_t const bytes = k_makers[g_maker].bytes(thing->model);

    CHECK(bytes <= sizeof(mine));
    place.x -= corner->x;
    place.z -= corner->z;
    k_makers[g_maker].make(thing->model, &place, mine);
    CHECK((bytes > 0) == (thing->vertices != NULL));
    CHECK(bytes == 0 || memcmp(mine, thing->vertices, bytes) == 0);
    g_gpu.vertices += bytes > 0;
}

/* ---- commands ---- */

static void
gpu_add_thing(
    SceneId group,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place)
{
    CHECK(g_gpu.ids[group].what == GROUP);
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
gpu_add_group(
    SceneId group,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner,
    struct SceneThing const* things,
    int count)
{
    CHECK(kind == SCENE_MOVING || memcmp(corner, &k_corner, sizeof(*corner)) == 0);
    CHECK(g_gpu.ids[group].what == NOTHING);
    memset(&g_gpu.ids[group], 0, sizeof(g_gpu.ids[group]));
    g_gpu.ids[group].what = GROUP;
    g_gpu.ids[group].kind = kind;
    note("group %d;", group);
    for( int i = 0; i < count; i++ )
        if( things[i].id )
            gpu_add_thing(group, things[i].id, things[i].model, &things[i].place);
}

/* `id` is known no more; what was handed over for it is good still. */
static void
gpu_let_go(int id)
{
    if( g_gpu.ids[id].what == ASSET )
        CHECK(sum_data(g_gpu.ids[id].kind, &g_gpu.ids[id].data) == g_gpu.ids[id].sum);
    if( g_gpu.ids[id].what == THING )
        CHECK(sum_model(g_gpu.ids[id].model) == g_gpu.ids[id].sum);
    g_gpu.ids[id].what = NOTHING;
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
gpu_drop(SceneId group)
{
    if( g_gpu.ids[group].what == NOTHING )
        return; /* its upload was taken back before it was begun */
    CHECK(g_gpu.ids[group].what == GROUP);
    for( int i = 0; i < g_gpu.in_order_count; i++ )
        if( g_gpu.ids[g_gpu.in_order[i]].group == group )
            gpu_let_go(g_gpu.in_order[i]);
    gpu_forget_order(0, group);
    gpu_let_go(group);
    note("drop %d;", group);
}

static void
gpu_pose(struct SceneCommand const* c)
{
    SceneId const id = c->id;

    CHECK(g_gpu.ids[id].what == THING);
    CHECK(g_gpu.ids[g_gpu.ids[id].group].kind == SCENE_MOVING);
    /* The one before is there still. */
    if( ToriDraw_ModelRead(c->u.thing.model) != ToriDraw_ModelRead(g_gpu.ids[id].model) )
        CHECK(sum_model(g_gpu.ids[id].model) == g_gpu.ids[id].sum);
    g_gpu.ids[id].model = c->u.thing.model;
    g_gpu.ids[id].place = c->u.thing.place;
    g_gpu.ids[id].sum = sum_model(c->u.thing.model);
    note("pose %d;", id);
}

static void
gpu_remove(SceneId id)
{
    if( g_gpu.ids[id].what == NOTHING )
        return;
    if( g_gpu.ids[id].what == THING )
        gpu_forget_order(id, 0);
    gpu_let_go(id);
    note("remove %d;", id);
}

static void
gpu_add_asset(
    SceneId id,
    enum SceneKind kind,
    union SceneData const* data)
{
    CHECK(kind == SCENE_SPRITE || kind == SCENE_FONT || kind == SCENE_TEXTURE);
    CHECK(g_gpu.ids[id].what == NOTHING);
    memset(&g_gpu.ids[id], 0, sizeof(g_gpu.ids[id]));
    g_gpu.ids[id].what = ASSET;
    g_gpu.ids[id].kind = kind;
    g_gpu.ids[id].data = *data;
    g_gpu.ids[id].sum = sum_data(kind, data);
    g_gpu.ids[id].part_count = kind == SCENE_SPRITE ? data->sprite.count : 1;
}

static void
gpu_begin(uint32_t number)
{
    /* What it had is not read again: it may be gone. */
    for( int id = 1; id < IDS; id++ )
        g_gpu.ids[id].what = NOTHING;
    g_gpu.in_order_count = 0;
    g_gpu.held_count = 0;
    CHECK(number > g_gpu.begin);
    g_gpu.begin = number;
    note("begin;");
}

static void
gpu_show(SceneId group)
{
    CHECK(g_gpu.ids[group].what == GROUP);
    CHECK(!g_gpu.ids[group].shown);
    CHECK(g_gpu.ids[group].sent == g_gpu.ids[group].part_count);
    g_gpu.ids[group].shown = true;
    note("show %d;", group);
}

/* All that Scene has written. */
static void
gpu_read(void)
{
    struct SceneCommand const* c;

    while( g_commands && (c = SceneCommands_Next(g_commands)) )
        if( c->kind == SCENE_BEGIN )
            gpu_begin(c->u.begin.number);
        else if( c->kind == SCENE_ADD )
        {
            gpu_add_asset(c->id, c->u.add.kind, &c->u.add.data);
            note("made %d;", c->id);
        }
        else if( c->kind == SCENE_GROUP )
            gpu_add_group(
                c->id,
                c->u.group.kind,
                &c->u.group.corner,
                c->u.group.things,
                c->u.group.thing_count);
        else if( c->kind == SCENE_THING )
        {
            CHECK(g_gpu.ids[c->u.thing.group].kind == SCENE_MOVING);
            gpu_add_thing(c->u.thing.group, c->id, c->u.thing.model, &c->u.thing.place);
        }
        else if( c->kind == SCENE_SHOW )
            gpu_show(c->id);
        else if( c->kind == SCENE_DROP )
            gpu_drop(c->id);
        else if( c->kind == SCENE_LET_GO )
        {
            CHECK(g_gpu.ids[c->id].what == GROUP);
            CHECK(g_gpu.ids[c->id].sent == g_gpu.ids[c->id].part_count);
            CHECK(g_gpu.contents[c->id]);
            g_gpu.held[g_gpu.held_count++] = g_gpu.contents[c->id];
            note("hold;");
            gpu_drop(c->id);
        }
        else if( c->kind == SCENE_POSE )
            gpu_pose(c);
        else
            gpu_remove(c->id);
}

/* ---- uploads ---- */

/* Some of its parts find a buffer that is free. */
static void
gpu_open(struct SceneUpload* what)
{
    uint32_t vertices = 0;
    int parts = 0;

    if( g_gpu.ids[what->id].what == GROUP )
        gpu_drop(what->id); /* a Task that has ended has left it */
    gpu_add_group(what->id, SCENE_STILL, &what->corner, what->things, what->thing_count);
    g_gpu.contents[what->id] = what->content;
    what->part_count = 0;
    for( int i = 0; i < g_gpu.held_count && what->content; i++ )
        if( g_gpu.held[i] == what->content )
        {
            g_gpu.held[i] = 0;
            what->held = true;
            note("held;");
            return;
        }
    for( int i = 0; i < what->thing_count; i++ )
    {
        if( !what->things[i].id )
            continue;
        vertices += (uint32_t)faces_of(what->things[i].model) * 3;
        if( parts > 0 && vertices <= PART_VERTICES )
            continue;
        CHECK(parts < 64);
        what->parts[parts].kb = 100;
        what->parts[parts].has_buffer = g_gpu.ids[what->id].has_buffer[parts] = parts % 3 == 1;
        parts++;
        vertices = 0;
    }
    g_gpu.ids[what->id].part_count = what->part_count = parts;
}

static bool
gpu_upload(struct SceneUploadPart const* part)
{
    struct SceneUpload* const what = part->of;
    SceneId const id = what->id;

    if( !id || g_maker == 0 || (what->is_group && what->vertex_maker != g_maker) )
        return true;
    if( g_gpu.refuses && ++g_gpu.uploads % 7 == 0 )
    {
        g_gpu.refused++;
        return false;
    }
    if( part->step == UPLOAD_OPEN || (!what->is_group && part->part == 0) )
        what->begin = g_gpu.begin;
    if( what->begin != g_gpu.begin )
        return true;
    if( part->step == UPLOAD_OPEN )
    {
        gpu_open(what);
        return true;
    }
    if( !what->is_group && part->part == 0 )
        gpu_add_asset(id, what->kind, &what->data);
    CHECK(part->part < g_gpu.ids[id].part_count);
    if( part->step == UPLOAD_MAKE_BUFFER )
    {
        CHECK(!g_gpu.ids[id].has_buffer[part->part]);
        g_gpu.ids[id].has_buffer[part->part] = true;
        note("buffer %d.%d;", id, part->part);
        return true;
    }
    CHECK(part->part == g_gpu.ids[id].sent); /* in their order */
    CHECK(!what->is_group || g_gpu.ids[id].has_buffer[part->part]);
    for( int i = 0; what->is_group && part->part == 0 && i < what->thing_count; i++ )
        if( what->things[i].id )
            check_vertices(&what->things[i], &what->corner);
    g_gpu.ids[id].sent++;
    note("send %d.%d;", id, part->part);
    return true;
}

static UploadServer g_uploads = gpu_upload;

/* All that it holds now, as one number: of what, and in which order the things are. */
static uint32_t
gpu_holds(void)
{
    uint32_t sum = 2166136261u;

    for( int id = 1; id < IDS; id++ )
    {
        int head[6] = { id,
                        g_gpu.ids[id].what,
                        g_gpu.ids[id].kind,
                        (int)g_gpu.ids[id].sum,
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
mix_read(void)
{
    struct MixerCommand const* c;

    while( g_mixer_commands && (c = MixerCommands_Next(g_mixer_commands)) )
    {
        char* const to = g_mix.log + g_mix.length;

        if( c->kind == MIXER_SAMPLES )
        {
            CHECK(!g_mix.sound[c->id]);
            CHECK(c->u.samples->sample_count > 0);
            g_mix.sound[c->id] = c->u.samples;
            g_mix.length += snprintf(to, 32, "samples;");
        }
        else if( c->kind == MIXER_REMOVE )
        {
            union SceneData const data = { .sound = (struct ToriDraw_Sound*)g_mix.sound[c->id] };

            CHECK(g_mix.sound[c->id]);
            (void)sum_data(SCENE_SOUND, &data);
            g_mix.sound[c->id] = NULL;
            g_mix.length += snprintf(to, 32, "removed;");
        }
        else if( c->kind == MIXER_PLAY )
        {
            CHECK(g_mix.sound[c->u.how.sound]);
            g_mix.length += snprintf(to, 32, "play %d;", c->voice);
        }
        else if( c->kind == MIXER_CHANGE )
            g_mix.length += snprintf(to, 32, "change %d %d;", c->voice, c->u.how.volume);
        else if( c->kind == MIXER_STOP )
            g_mix.length += snprintf(to, 32, "stop %d;", c->voice);
    }
}

static void
read_all(void)
{
    gpu_read();
    mix_read();
}

static CommandReader g_reads_commands = read_all;

/* ---- the rig: the revision, its types, and v3's own way beside them ---- */

struct Rig
{
    struct GameCoreScheduler* scheduler;
    struct Background* background;
    struct Revision* revision;
    struct CacheReader* cache_reader;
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
    TASK_AWAIT_TASK(self, CreateTask_ReadConfigs(r->cache_reader, r->configs));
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

    while( s && (load = SceneLoads_CreateNextTask(s, Configs_Provider(r->configs))) )
        GameCoreScheduler_Start(r->scheduler, load);
    run_frame_alone(r->scheduler, r->background, now_us(NULL) + us);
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
    CacheProvider_SetTaskWorkers(r->v3, Background_Workers(r->background));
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
    struct Startup* const task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));

    memset(r, 0, sizeof(*r));
    r->scheduler = GameCoreScheduler_New(GameHost_ForScheduler(&k_host), false);
    r->background = Background_New(r->scheduler, NULL, false);
    r->revision = load_revision(MANIFEST);
    r->cache_reader = CacheReader_New(
        &r->revision->cache,
        RevisionRules_CacheLimits(&r->revision->profile),
        GameCoreScheduler_Queue(r->scheduler),
        Background_Workers(r->background));
    r->configs = Configs_New(r->cache_reader->provider);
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
    Background_Free(r->background);
    r->background = NULL;
    v3_close(r);
    Configs_Free(r->configs);
    CacheReader_Free(r->cache_reader);
    Revision_Free(r->revision);
    GameCoreScheduler_Free(r->scheduler);
    free_queue();
}

enum Drawn
{
    BY_GPU,
    BY_SOFTWARE,
    BY_NOBODY
};

static struct Scene*
scene_open(
    struct Rig* r,
    enum Drawn drawn,
    size_t keep)
{
    struct SceneNeeds const needs = { drawn == BY_GPU, drawn == BY_GPU ? 1 : 0 };
    struct Scene* s;

    memset(&g_gpu, 0, sizeof(g_gpu));
    memset(&g_mix, 0, sizeof(g_mix));
    g_maker = needs.vertex_maker;
    g_gpu.refuses = true;
    g_commands = drawn == BY_NOBODY ? NULL : SceneCommands_New();
    g_mixer_commands = drawn == BY_NOBODY ? NULL : MixerCommands_New();
    s = Scene_New(
        g_commands, needs, g_mixer_commands, r->revision->profile.memory.model_scratch, keep);
    read_all();
    CHECK(drawn == BY_NOBODY || strcmp(g_gpu.log, "begin;") == 0);
    log_empty();
    g_gpu.calls = 0;
    return s;
}

/* What is unread, nobody reads any more. */
static void
scene_close(struct Scene* s)
{
    SceneLoads_FreeScene(s);
    SceneCommands_Free(g_commands);
    MixerCommands_Free(g_mixer_commands);
    g_commands = NULL;
    g_mixer_commands = NULL;
}

/* ---- an id, from lock to gone ---- */

static void
test_lock(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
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
    load = SceneLoads_CreateNextTask(s, Configs_Provider(r->configs));
    CHECK(load);
    CHECK(!SceneLoads_CreateNextTask(s, Configs_Provider(r->configs)));
    GameCoreScheduler_Start(r->scheduler, load);

    /* While it runs: the same id still, and no other Load. */
    frame(r, NULL, 0);
    CHECK(!Scene_Get(s, id));
    CHECK(Scene_Lock(s, SCENE_SPRITE, 0) == id);
    CHECK(!SceneLoads_CreateNextTask(s, Configs_Provider(r->configs)));
    CHECK(g_gpu.calls == 0);
    while( !Scene_Get(s, id) )
        frame(r, NULL, 0);
    /* Filled when the last part is up, and not before. */
    snprintf(expect, sizeof(expect), "send %d.0;", id);
    CHECK(strcmp(g_gpu.log, expect) == 0);
    settle(r, s);

    /* After it. */
    CHECK(Scene_Lock(s, SCENE_SPRITE, 0) == id);
    CHECK(Scene_Get(s, id));
    CHECK(!SceneLoads_CreateNextTask(s, Configs_Provider(r->configs)));
    log_empty();
    for( int i = 0; i < 3; i++ )
        Scene_Unlock(s, id);
    CHECK(Scene_Get(s, id)); /* one lock is left */
    read_all();
    CHECK(g_gpu.calls == 1);
    Scene_Unlock(s, id); /* nothing unlocked is kept in this scene */
    read_all();
    snprintf(expect, sizeof(expect), "remove %d;", id);
    CHECK(strcmp(g_gpu.log, expect) == 0);

    /* Unlocked by all while it loads: it is loaded, and goes. And again, from the start. */
    for( int turns = 1; turns < 6; turns++ )
    {
        id = Scene_Lock(s, SCENE_SPRITE, 7);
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
    scene_close(s);
}

static void
test_missing(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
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
        CHECK(Scene_Get(s, here));
        Scene_Unlock(s, here);
    }
    for( int kind = 0; kind < KINDS; kind++ )
        CHECK(Scene_Lock(s, kind, NO_SUCH_ID) == ids[kind]);
    CHECK(!SceneLoads_CreateNextTask(s, Configs_Provider(r->configs))); /* not asked again */
    scene_close(s);
}

/* What is unlocked stays, until together it is over the budget: then the oldest goes. */
static void
test_budget(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, MB / 8);
    enum
    {
        SPRITES = 300
    };
    SceneId ids[SPRITES];
    int left = 0;

    for( int i = 0; i < SPRITES; i++ )
        ids[i] = Scene_Lock(s, SCENE_SPRITE, i);
    settle(r, s);
    CHECK(Scene_Get(s, ids[0]));
    log_empty();
    for( int i = 0; i < SPRITES; i++ )
        Scene_Unlock(s, ids[i]);
    read_all();
    settle(r, s); /* what went is freed */
    for( int i = 0; i < SPRITES; i++ )
    {
        bool const stays = g_gpu.ids[ids[i]].what == ASSET;

        CHECK(stays || left == 0); /* the oldest first */
        left += stays;
    }
    CHECK(left > 0);
    CHECK(left < SPRITES);
    /* One that stayed is there at once. */
    CHECK(Scene_Lock(s, SCENE_SPRITE, SPRITES - 1) == ids[SPRITES - 1]);
    CHECK(Scene_Get(s, ids[SPRITES - 1]));
    CHECK(!SceneLoads_CreateNextTask(s, Configs_Provider(r->configs)));
    /* And it is not among the unlocked any more, however many of those go. */
    for( int i = 0; i < SPRITES; i++ )
        ids[i] = i < SPRITES - 1 ? Scene_Lock(s, SCENE_SPRITE, i) : ids[i];
    settle(r, s);
    for( int i = 0; i < SPRITES - 1; i++ )
        Scene_Unlock(s, ids[i]);
    for( int i = 0; i < SPRITES - 1; i++ )
        Scene_Unlock(s, Scene_Lock(s, SCENE_SPRITE, i));
    CHECK(Scene_Get(s, ids[SPRITES - 1]));
    settle(r, s);
    printf("scene: a budget of 128 KB keeps %d of %d unlocked sprites\n", left, SPRITES);
    scene_close(s);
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
    /* Nobody draws: the GPU sums up all that it is handed, and that is not the Load's time. */
    struct Scene* const s = scene_open(r, BY_NOBODY, 4 * MB);

    for( int kind = 0; kind < KINDS; kind++ )
        test_kind(r, s, kind);
    scene_close(s);
}

/* Many Loads together: all are filled, each has its turn in every frame, and a sequence that is
 * wanted last does not wait for them. */
static void
test_many(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
    enum
    {
        SPRITES = 400
    };
    SceneId ids[SPRITES];
    uint64_t const began = now_us(NULL);
    uint32_t longest = 0;
    int frames = 0;
    int sequence_after = 0;
    SceneId sequence;

    for( int i = 0; i < SPRITES; i++ )
        ids[i] = Scene_Lock(s, SCENE_SPRITE, i);
    sequence = Scene_Lock(s, SCENE_ANIMATION, 1979);
    do
    {
        frame(r, s, 2000);
        frames++;
        if( !sequence_after && Scene_Get(s, sequence) )
            sequence_after = frames;
        if( GameCoreScheduler_FirstTurnsUs(r->scheduler) > longest )
            longest = GameCoreScheduler_FirstTurnsUs(r->scheduler);
    } while( GameCoreScheduler_Count(r->scheduler) > 0 );
    printf(
        "scene: %d sprites at once in %d frames, %.1f ms; one turn for each took %.1f ms at most; "
        "a "
        "sequence behind them after %d\n",
        SPRITES,
        frames,
        (double)(now_us(NULL) - began) / 1000,
        longest / 1000.0,
        sequence_after);
    CHECK(Scene_Get(s, ids[SPRITES - 1]));
    CHECK(sequence_after > 0);
    CHECK(sequence_after < 10);
    CHECK(sequence_after < frames / 4);
    CHECK(g_gpu.refused > 0);
    scene_close(s);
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
start_upload(
    struct Rig* r,
    struct Scene* s,
    SceneId group)
{
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneUpload(s, group));
}

static void
run_frames(
    struct Rig* r,
    struct Scene* s,
    int count)
{
    for( int i = 0; i < count; i++ )
        frame(r, s, 0);
}

static void
test_still(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
    SceneId few[3];
    SceneId ids[300];
    SceneId const zone = a_zone(r, s, 3, few);
    SceneId const other = a_zone(r, s, 300, ids);
    char expect[512];
    int sends = 0;

    /* Nothing of it is told before its upload: then it is opened, the vertices are made, buffers
     * are made for those parts that have none, the parts are sent, and it is shown. (The textures
     * are there: test_textures.) */
    CHECK(g_gpu.calls == 0);
    settle(r, s);
    log_empty();
    Scene_GroupEnd(s, zone);
    Scene_GroupShow(s, zone);
    read_all();
    CHECK(g_gpu.log_length == 0);
    start_upload(r, s, zone);
    while( !g_gpu.ids[zone].shown )
        frame(r, NULL, 0);
    snprintf(
        expect,
        sizeof(expect),
        "group %d;add %d;add %d;add %d;buffer %d.0;send %d.0;show %d;",
        zone,
        few[0],
        few[1],
        few[2],
        zone,
        zone,
        zone);
    CHECK(strcmp(g_gpu.log, expect) == 0);
    CHECK(g_gpu.vertices == 3);

    /* A large one: its vertices in pieces, and in parts, of which some find a buffer. */
    log_empty();
    TOLD(Scene_GroupEnd(s, other));
    start_upload(r, s, other);
    settle(r, NULL);
    CHECK(Scene_GetCounts(s).bakes > 3);
    CHECK(g_gpu.ids[other].part_count > 2);
    CHECK(g_gpu.ids[other].sent == g_gpu.ids[other].part_count);
    for( char const* at = g_gpu.log; (at = strstr(at, "send")); at++ )
        sends++;
    CHECK(sends == g_gpu.ids[other].part_count);
    CHECK(!g_gpu.ids[other].shown);
    Scene_GroupShow(s, other);
    read_all();
    CHECK(g_gpu.ids[other].shown);

    /* A door goes: its thing alone. Then the old map. */
    log_empty();
    TOLD(Scene_Remove(s, ids[2]));
    read_all();
    snprintf(expect, sizeof(expect), "remove %d;", ids[2]);
    CHECK(strcmp(g_gpu.log, expect) == 0);
    settle(r, s);
    TOLD(Scene_GroupDrop(s, other));
    Scene_GroupDrop(s, zone);
    CHECK(Scene_GetCounts(s).waiting == 2); /* until the renderer has read it */
    read_all();
    CHECK(g_gpu.in_order_count == 0);
    settle(r, s);
    CHECK(Scene_GetCounts(s).waiting == 0);
    scene_close(s);
}

/* A zone up, of so many things, with this number. */
static SceneId
put_up(
    struct Rig* r,
    struct Scene* s,
    uint64_t content,
    SceneId* ids)
{
    SceneId const zone = a_zone(r, s, 100, ids);

    settle(r, s);
    Scene_SetContent(s, zone, content);
    TOLD(Scene_GroupEnd(s, zone));
    Scene_GroupShow(s, zone);
    log_empty();
    start_upload(r, s, zone);
    settle(r, s);
    CHECK(g_gpu.ids[zone].shown);
    return zone;
}

/* A zone that was let go is asked for before anything is made for it. */
static void
test_held(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
    SceneId ids[100];
    SceneId zone = put_up(r, s, 7, ids);
    struct SceneCounts const first = Scene_GetCounts(s);

    CHECK(first.bakes > 0);
    CHECK(first.held == 0);
    CHECK(strstr(g_gpu.log, "send"));

    /* It comes again: under other ids. */
    TOLD(Scene_GroupLetGo(s, zone));
    settle(r, s);
    zone = put_up(r, s, 7, ids);
    CHECK(strstr(g_gpu.log, "held;"));
    CHECK(!strstr(g_gpu.log, "send") && !strstr(g_gpu.log, "buffer"));
    CHECK(Scene_GetCounts(s).bakes == first.bakes);
    CHECK(Scene_GetCounts(s).uploads == first.uploads + 1);
    CHECK(Scene_GetCounts(s).held == 1);

    /* Another one stands there now. */
    Scene_GroupLetGo(s, zone);
    settle(r, s);
    zone = put_up(r, s, 8, ids);
    CHECK(!strstr(g_gpu.log, "held;"));
    CHECK(Scene_GetCounts(s).bakes > first.bakes);

    /* A loc of it has gone: it is not what comes again. */
    Scene_Remove(s, ids[5]);
    log_empty();
    Scene_GroupLetGo(s, zone);
    settle(r, s);
    CHECK(strstr(g_gpu.log, "drop") && !strstr(g_gpu.log, "hold;"));

    /* A newer one has taken its place. And one whose number nobody knows. */
    zone = put_up(r, s, 9, ids);
    log_empty();
    Scene_GroupDrop(s, zone);
    settle(r, s);
    CHECK(!strstr(g_gpu.log, "hold;"));
    zone = put_up(r, s, 0, ids);
    log_empty();
    Scene_GroupLetGo(s, zone);
    settle(r, s);
    CHECK(!strstr(g_gpu.log, "hold;"));

    /* It is held, and of the new one a loc goes in each state of its upload. */
    for( int turns = 0; turns < 12; turns++ )
    {
        zone = put_up(r, s, 100 + (uint64_t)turns, ids);
        Scene_GroupLetGo(s, zone);
        settle(r, s);
        zone = a_zone(r, s, 100, ids);
        settle(r, s);
        Scene_SetContent(s, zone, 100 + (uint64_t)turns);
        Scene_GroupEnd(s, zone);
        start_upload(r, s, zone);
        run_frames(r, NULL, turns);
        Scene_Remove(s, ids[3]);
        settle(r, s);
        CHECK(g_gpu.ids[ids[3]].what == NOTHING);
        CHECK(g_gpu.ids[ids[4]].what == THING);
        CHECK(g_gpu.ids[zone].sent == g_gpu.ids[zone].part_count);
        Scene_GroupDrop(s, zone);
        settle(r, s);
    }

    /* The GPU is lost. */
    zone = put_up(r, s, 10, ids);
    Scene_GroupLetGo(s, zone);
    settle(r, s);
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
    settle(r, s);
    zone = put_up(r, s, 10, ids);
    CHECK(strstr(g_gpu.log, "send"));
    scene_close(s);
}

/* What goes while its upload is on its way: in each state that it can be in. */
static void
test_taken_back(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
    int with_parts = 0;
    int unknown = 0;

    for( int turns = 0; turns < 40; turns++ )
    {
        SceneId ids[300];
        SceneId const first = a_zone(r, s, 200, ids);
        SceneId const second = a_zone(r, s, 10, ids);

        settle(r, s);
        Scene_GroupEnd(s, first);
        Scene_GroupEnd(s, second);
        start_upload(r, s, first);
        start_upload(r, s, second);
        run_frames(r, NULL, turns);
        with_parts +=
            g_gpu.ids[first].what == GROUP && g_gpu.ids[first].sent < g_gpu.ids[first].part_count;
        unknown += g_gpu.ids[first].what == NOTHING;
        TOLD(Scene_GroupDrop(s, first));
        /* The other one goes on. */
        settle(r, s);
        CHECK(g_gpu.ids[first].what == NOTHING);
        CHECK(g_gpu.ids[second].sent > 0);
        CHECK(g_gpu.ids[second].sent == g_gpu.ids[second].part_count);
        Scene_GroupDrop(s, second);
        settle(r, s);
        CHECK(Scene_GetCounts(s).waiting == 0);
    }
    CHECK(unknown > 0);
    CHECK(with_parts > 0);

    /* A door of a zone that is on its way: before it was opened, and after. */
    for( int turns = 0; turns < 30; turns++ )
    {
        SceneId ids[200];
        SceneId const zone = a_zone(r, s, 200, ids);

        settle(r, s);
        Scene_GroupEnd(s, zone);
        start_upload(r, s, zone);
        run_frames(r, NULL, turns);
        Scene_Remove(s, ids[150]);
        Scene_Remove(s, ids[3]);
        settle(r, s);
        CHECK(g_gpu.ids[ids[150]].what == NOTHING);
        CHECK(g_gpu.ids[ids[3]].what == NOTHING);
        CHECK(g_gpu.ids[ids[4]].what == THING);
        CHECK(g_gpu.ids[zone].sent == g_gpu.ids[zone].part_count);
        CHECK(g_gpu.in_order_count == 198);
        Scene_GroupDrop(s, zone);
        settle(r, s);
    }
    /* Its Task alone ends (that of a map that is dropped does), and then it goes. */
    for( int turns = 0; turns < 30; turns++ )
    {
        SceneId ids[200];
        SceneId const zone = a_zone(r, s, 200, ids);
        struct ToriRS_Task* task;

        settle(r, s);
        Scene_GroupEnd(s, zone);
        task = CreateTask_SceneUpload(s, zone);
        GameCoreScheduler_Start(r->scheduler, task);
        for( int i = 0; i < turns && GameCoreScheduler_Count(r->scheduler) > 0; i++ )
            frame(r, NULL, 0);
        if( GameCoreScheduler_Count(r->scheduler) > 0 )
            GameCoreScheduler_Cancel(r->scheduler, task);
        /* Or it is asked for once more. */
        if( turns % 2 )
        {
            start_upload(r, s, zone);
            settle(r, s);
            CHECK(g_gpu.ids[zone].sent > 0);
            CHECK(g_gpu.ids[zone].sent == g_gpu.ids[zone].part_count);
        }
        Scene_GroupDrop(s, zone);
        settle(r, s);
        CHECK(g_gpu.ids[zone].what == NOTHING);
    }
    scene_close(s);
}

/* The vertices come with its things, as from the background thread. If they are not of the format
 * that the renderer wants now, they are made again. */
static void
test_vertices(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
    enum
    {
        THINGS = 40
    };

    for( int other = 0; other < 2; other++ )
    {
        SceneId const zone = Scene_GroupBegin(s, SCENE_STILL, &k_corner);
        void* vertices[THINGS];
        uint32_t const bakes = Scene_GetCounts(s).bakes;

        for( int i = 0; i < THINGS; i++ )
        {
            struct ToriDraw_ModelHandle const model = a_model(r, i);
            struct ToriDraw_Position const place = a_place(i);
            struct ToriDraw_Position in_zone = place;
            SceneId const id = Scene_GroupAdd(s, zone, model, &place);

            in_zone.x -= k_corner.x;
            in_zone.z -= k_corner.z;
            vertices[i] = malloc(bytes_a(model));
            make_a(model, &in_zone, vertices[i]);
            Scene_SetVertices(s, id, 1, vertices[i]);
        }
        settle(r, s);
        Scene_GroupEnd(s, zone);
        if( other )
        {
            g_maker = 2;
            Scene_SetNeeds(s, (struct SceneNeeds){ true, 2 });
        }
        start_upload(r, s, zone);
        settle(r, s);
        for( int i = 0; i < THINGS; i++ )
            free(vertices[i]);
        CHECK(g_gpu.ids[zone].sent > 0);
        CHECK(g_gpu.ids[zone].sent == g_gpu.ids[zone].part_count);
        CHECK((Scene_GetCounts(s).bakes > bakes) == (other == 1));
    }
    CHECK(g_gpu.vertices == 2 * THINGS);
    scene_close(s);
}

static void
test_moving(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
    SceneId const group = Scene_GroupBegin(s, SCENE_MOVING, NULL);
    struct ToriDraw_Position place = a_place(0);
    struct ToriDraw_ModelHandle model = a_model(r, 0);
    SceneId ids[50];
    char expect[256];

    Scene_GroupEnd(s, group);
    Scene_GroupShow(s, group); /* nothing of it is sent before the picture */
    read_all();
    CHECK(g_gpu.ids[group].shown);
    ids[0] = Scene_GroupAdd(s, group, model, &place);
    for( int i = 1; i < 50; i++ )
        ids[i] = Scene_GroupAdd(s, group, a_model(r, i), &place);
    settle(r, s);
    CHECK(g_gpu.in_order_count == 50);
    CHECK(Scene_GetCounts(s).waiting == 0);
    {
        struct SceneCounts const counts = Scene_GetCounts(s);

        /* Its textures went up, and nothing else. */
        CHECK(counts.bakes == 0);
        CHECK((int)counts.uploads == g_gpu.calls - 52);
    }

    log_empty();
    /* A new pose, where the model is. */
    model.u.model.model->vertices_y[0] += 5;
    place.x += 128;
    TOLD(Scene_SetPosed(s, ids[0], model, &place));
    read_all();
    CHECK(g_gpu.ids[ids[0]].place.x == place.x);
    /* Another model: the one before is freed when this is read (gpu_pose reads it). */
    model = a_model(r, 3);
    TOLD(Scene_SetPosed(s, ids[0], model, &place));
    Scene_Remove(s, ids[0]);
    CHECK(Scene_GetCounts(s).waiting == 2);
    read_all();
    snprintf(expect, sizeof(expect), "pose %d;pose %d;remove %d;", ids[0], ids[0], ids[0]);
    CHECK(strcmp(g_gpu.log, expect) == 0);
    Scene_GroupDrop(s, group);
    scene_close(s);
}

/* What two things cover of the ground, as one patch: every face of theirs is on it, unless it
 * stands on its edge, it goes no further than a cell, and lies as low as the lower one. (That it is
 * v3's: the pictures of a harbour with its boats laid flat.) */
static void
test_patch(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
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
    scene_close(s);
}

/* The textures that a model names come by themselves, a model's of an asset as those of a zone. */
static void
test_textures(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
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
    scene_close(s);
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
    struct Scene* const s = scene_open(r, BY_GPU, 0);
    SceneId const late = a_textured_zone(r, s, HERE);
    SceneId const never = a_textured_zone(r, s, MISSING);
    SceneId model;

    start_upload(r, s, late);
    start_upload(r, s, never);
    /* Nobody starts the Loads. The two wait, and have no turn in any frame but the first. */
    for( int i = 0; i < 20; i++ )
        frame(r, NULL, 1000);
    CHECK(Scene_GetCounts(s).bakes == 0);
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
            start_upload(r, s, third);
            while( g_gpu.ids[third].what == NOTHING )
                frame(r, NULL, 0);
        }
        GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
        read_all();
        while( !g_gpu.ids[late].sent || !g_gpu.ids[never].sent || (own && !g_gpu.ids[third].sent) )
        {
            SceneId const texture = gpu_texture(HERE);

            /* No zone is there without it. */
            CHECK(
                (texture && g_gpu.ids[texture].sent) ||
                (g_gpu.ids[late].what == NOTHING && g_gpu.ids[never].what == NOTHING));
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
    GameCoreScheduler_Start(
        r->scheduler, SceneLoads_CreateNextTask(s, Configs_Provider(r->configs)));
    for( int i = 0; i < 20; i++ )
        frame(r, NULL, 1000);
    CHECK(!Scene_Get(s, model));
    settle(r, s);
    CHECK(Scene_Get(s, model));
    scene_close(s);
}

/* ---- everything told again ---- */

static void
test_again(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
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
        start_upload(r, s, zones[i]);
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
    CHECK(Scene_Get(s, ids[SCENE_SPRITE]));

    /* A piece at a time: a frame has one turn of it, which tells of one id or does one piece. */
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
    read_all();
    CHECK(gpu_holds() != before);
    CHECK(Scene_Get(s, ids[SCENE_MODEL]));   /* that is on no GPU */
    CHECK(!Scene_Get(s, ids[SCENE_SPRITE])); /* nothing of it is there */
    log_empty();
    run_frames(r, NULL, 2);
    CHECK(g_gpu.log_length < 40);
    settle(r, NULL);
    CHECK(gpu_holds() == before);
    CHECK(Scene_Get(s, ids[SCENE_SPRITE]));

    /* Lost again in the middle, and with the game going on: what goes meanwhile is told of no more,
     * what comes is told of once. */
    for( int turns = 0; turns < 60; turns += 3 )
    {
        SceneId const more = Scene_GroupAdd(s, moving, a_model(r, 2), &place);
        struct ToriDraw_ModelHandle const other = a_model(r, 6);

        GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
        run_frames(r, NULL, turns);
        GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
        if( turns == 30 )
        {
            Scene_Unlock(s, ids[180 + SCENE_SPRITE]);
            Scene_GroupDrop(s, zones[3]);
        }
        place.yaw = 78 + turns;
        Scene_SetPosed(s, third, other, &place);
        Scene_Lock(s, SCENE_SPRITE, 3000 + turns);
        settle(r, s);
        before = gpu_holds();
        GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
        settle(r, s);
        CHECK(gpu_holds() == before);
        CHECK(g_gpu.ids[third].place.yaw == 78 + turns);
        Scene_Remove(s, more);
    }
    settle(r, s);
    CHECK(Scene_GetCounts(s).waiting == 0);
    scene_close(s);
}

/* The renderer is changed while all sorts of things are on their way: from one format to another,
 * to a software one, and back. */
static void
test_change(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
    enum
    {
        ZONES = 8,
        SPRITES = 20
    };

    for( int turn = 0; turn < 40; turn++ )
    {
        int const maker = turn % 4 == 1 ? 2 : turn % 4 == 3 ? 0 : 1;
        SceneId zones[ZONES];
        SceneId things[60];
        SceneId sprites[SPRITES];

        for( int i = 0; i < ZONES; i++ )
            zones[i] = a_zone(r, s, 60, things);
        for( int i = 0; i < SPRITES; i++ )
            sprites[i] = Scene_Lock(s, SCENE_SPRITE, turn * SPRITES + i);
        for( int i = 0; i < ZONES; i++ )
        {
            Scene_GroupEnd(s, zones[i]);
            start_upload(r, s, zones[i]);
            Scene_GroupShow(s, zones[i]);
        }
        run_frames(r, s, turn);
        read_all();
        /* Another one runs, and knows nothing. */
        for( int id = 1; id < IDS; id++ )
            g_gpu.ids[id].what = NOTHING;
        g_gpu.in_order_count = 0;
        g_maker = maker;
        Scene_SetNeeds(s, (struct SceneNeeds){ maker > 0, maker });
        GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
        settle(r, s);
        for( int i = 0; i < ZONES; i++ )
        {
            CHECK(g_gpu.ids[zones[i]].shown);
            CHECK(maker == 0 || g_gpu.ids[zones[i]].sent > 0);
            Scene_GroupDrop(s, zones[i]);
        }
        for( int i = 0; i < SPRITES; i++ )
        {
            CHECK(Scene_Get(s, sprites[i]));
            CHECK((g_gpu.ids[sprites[i]].what == ASSET) == (maker > 0));
            Scene_Unlock(s, sprites[i]);
        }
        settle(r, s);
        CHECK(g_gpu.in_order_count == 0);
        CHECK(Scene_GetCounts(s).waiting == 0);
    }
    scene_close(s);
}

/* ---- a reader that stops ---- */

/* For a minute of fifty pictures a second nobody reads, while two hundred walk, each has another
 * model once a second, and twice a second a zone goes and another one comes. Then somebody reads
 * again. */
static void
test_nobody_reads(
    struct Rig* r,
    enum Drawn drawn)
{
    enum
    {
        WALKERS = 200,
        MINUTE = 60 * 50,
        THINGS = 20
    };
    struct Scene* const s = scene_open(r, drawn, 0);
    SceneId const moving = Scene_GroupBegin(s, SCENE_MOVING, NULL);
    struct ToriDraw_Position place = a_place(0);
    struct ToriDraw_ModelHandle models[WALKERS];
    SceneId walkers[WALKERS];
    SceneId things[THINGS];
    SceneId zone = 0;
    int most_waiting = 0;
    int most_unread = 0;
    uint32_t held;

    Scene_GroupEnd(s, moving);
    Scene_GroupShow(s, moving);
    for( int i = 0; i < WALKERS; i++ )
    {
        models[i] = a_model(r, i);
        walkers[i] = Scene_GroupAdd(s, moving, models[i], &place);
    }
    settle(r, s);
    g_reads_commands = NULL;
    for( int at = 0; at < MINUTE; at++ )
    {
        int const waiting = Scene_GetCounts(s).waiting;
        int const unread = CommandBuffer_Unread(&g_commands->buffer);

        place.x = 3200 * 128 + at % 1024;
        for( int i = 0; i < WALKERS; i++ )
        {
            if( at % 50 == i % 50 )
                models[i] = a_model(r, at + i);
            Scene_SetPosed(s, walkers[i], models[i], &place);
        }
        if( at % 25 == 0 )
        {
            if( zone )
                Scene_GroupDrop(s, zone);
            zone = a_zone(r, s, THINGS, things);
            Scene_GroupEnd(s, zone);
            Scene_GroupShow(s, zone);
        }
        frame(r, s, 1000);
        most_waiting = waiting > most_waiting ? waiting : most_waiting;
        most_unread = unread > most_unread ? unread : most_unread;
    }
    printf(
        "scene: a minute without a reader: at most %d commands were unread and %d things waited to "
        "be freed; at its end %d and %d\n",
        most_unread,
        most_waiting,
        CommandBuffer_Unread(&g_commands->buffer),
        Scene_GetCounts(s).waiting);
    CHECK(most_unread <= SCENE_UNREAD_MOST);
    CHECK(most_waiting < 2000);
    CHECK(CommandBuffer_Unread(&g_commands->buffer) == 1);
    CHECK(Scene_GetCounts(s).waiting == 0);

    /* All is as if it had always read. */
    g_reads_commands = read_all;
    if( drawn == BY_GPU )
        start_upload(r, s, zone);
    settle(r, s);
    CHECK(g_gpu.in_order_count == WALKERS + THINGS);
    CHECK(g_gpu.ids[zone].shown);
    CHECK(g_gpu.ids[walkers[7]].place.x == place.x);
    held = gpu_holds();
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
    settle(r, s);
    CHECK(gpu_holds() == held);
    scene_close(s);
}

/* ---- the software renderer, the mixer ---- */

static void
test_software(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_SOFTWARE, 0);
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
    /* It is told at once: there is nothing to wait for. */
    read_all();
    CHECK(g_gpu.ids[zone].shown);
    CHECK(g_gpu.in_order_count == 20);
    start_upload(r, s, zone);
    settle(r, s);
    GameCoreScheduler_Start(r->scheduler, CreateTask_SceneResend(s));
    CHECK(Scene_Get(s, sprite));
    settle(r, s);
    CHECK(g_gpu.ids[zone].shown);
    CHECK(Scene_Get(s, model));
    Scene_Remove(s, things[2]);
    Scene_GroupDrop(s, zone);
    Scene_Unlock(s, sprite);
    CHECK(!ToriDraw_SceneSpriteHas(Scene_ToriDraw(s), sprite));
    read_all();
    CHECK(g_gpu.in_order_count == 0);
    /* No vertices are made for it, and nothing is asked for. */
    CHECK(Scene_GetCounts(s).bakes == 0);
    CHECK(Scene_GetCounts(s).uploads == 0);
    scene_close(s);
}

static void
test_mixer(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_GPU, 0);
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
    CHECK(Scene_GetCounts(s).waiting == 1); /* the device plays from it until it has read that */
    read_all();
    CHECK(strcmp(g_mix.log, "samples;play 1;play 2;change 2 100;stop 1;removed;") == 0);
    CHECK(strcmp(g_gpu.log, "begin;") == 0);
    scene_close(s);
}

/* ---- what a packet waits for ---- */

static void
test_quick(struct Rig* r)
{
    struct Scene* const s = scene_open(r, BY_NOBODY, 64 * MB);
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
    CHECK(Scene_GetCounts(s).waiting == 0);
    scene_close(s);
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
    VertexMakers_Set(k_makers, 3);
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
    test_held(&rig);
    test_taken_back(&rig);
    test_vertices(&rig);
    test_moving(&rig);
    test_patch(&rig);
    test_textures(&rig);
    test_textures_first(&rig);
    test_again(&rig);
    test_change(&rig);
    test_nobody_reads(&rig, BY_SOFTWARE);
    test_nobody_reads(&rig, BY_GPU);
    test_software(&rig);
    test_mixer(&rig);
    test_quick(&rig);

    /* Freed in the middle of its Loads. */
    {
        struct Scene* const s = scene_open(&rig, BY_GPU, 0);

        for( int i = 0; i < 60; i++ )
            Scene_Lock(s, i % KINDS, 20 + i);
        for( int i = 0; i < 3; i++ )
            frame(&rig, s, 0);
        CHECK(GameCoreScheduler_Count(rig.scheduler) > 0);
        GameCoreScheduler_Clear(rig.scheduler);
        Background_Free(rig.background);
        rig.background = NULL;
        scene_close(s);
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
