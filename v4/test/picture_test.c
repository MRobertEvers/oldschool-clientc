/*
 * The picture: `TORIRS_WINDOW_HIDDEN=1 SDL_AUDIODRIVER=dummy make -C v4 test-picture`. Real places,
 * made twice by v3's own WorldBuilder. One is drawn as v3 draws it: its scene, its painter calls,
 * its frame, its renderer. The other goes into Scene, zone by zone, and is drawn by Camera,
 * Painter, the CommandList and v4's renderers. The two pictures must be the same, pixel by pixel,
 * from every place in the list.
 *
 * V4_PICTURES=<directory>: writes some of them there, both and what differs.
 * Under ASan there is no window and no OpenGL: the software half alone, into pixels of the test's
 * own.
 */
#include "bmp.h"
#include "configs/configs.h"
#include "core/trspk_bake.h"
#include "core/trspk_host.h"
#include "engine/asset_cache_loaders.h"
#include "engine/cache_mounts.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/world_builder/scenery_element.h"
#include "engine/world_builder/world_builder.h"
#include "game/camera.h"
#include "game/game_config.h"
#include "game/game_host.h"
#include "game/picture.h"
#include "game/revision_rules.h"
#include "game/scene_loads.h"
#include "library/cache_library.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "painter/world_painter.h"
#include "painters/painters_i.h"
#include "platform/platform_renderer_soft3d.h"
#include "platform/platform_x_io.h"
#include "platform/renderer.h"
#include "platform/vertex_makers.h"
#include "render/torirs_viewport_projection.h"
#include "revconfig/revconfig.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "toridraw.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"
#include "toridraw_scene.h"
#include "toridraw_scene_zones.h"
#include "torirs_viewport_letterbox.h"
#include "varp/varp_manager.h"
#include "world/entity_models.h"
#include "world/map/heightmap.h"

/* v3's "world for a program with no client". */
#include "engine/world_builder/test/world_whole.c"
#include "test/both_kinds.h"
#include "test/run_frame.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define NO_WINDOW 1
#endif
#endif
#ifndef NO_WINDOW
#include "platform/platform_sdl2_renderer_gl3.h"
#include "platform/platform_sdl2_renderer_gl3_internal.h"
#endif

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define WIDTH 765
#define HEIGHT 503
#define PIXELS (WIDTH * HEIGHT)
#define SIDE 104
#define DISTANCE 25
enum
{
    MOVING = 24,
    REMOVED = 12,
    VIEWS_MOST = 64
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

/* ---- no window: the few calls that the software renderer makes ---- */

#ifdef NO_WINDOW
struct PlatformWindow
{
    int width;
    int height;
    int* pixels;
};
struct PlatformWindow*
PlatformWindow_New(void)
{
    return calloc(1, sizeof(struct PlatformWindow));
}
void
PlatformWindow_Free(struct PlatformWindow* w)
{
    free(w->pixels);
    free(w);
}
int
PlatformWindow_Width(struct PlatformWindow* w)
{
    return w->width;
}
int
PlatformWindow_Height(struct PlatformWindow* w)
{
    return w->height;
}
int*
PlatformWindow_Pixels(struct PlatformWindow* w)
{
    return w->pixels;
}
void
PlatformWindow_Present(struct PlatformWindow* w)
{}
void
PlatformWindow_GameAreaPixels(
    struct PlatformWindow* w,
    int* width,
    int* height)
{
    *width = *height = 0; /* not known: the picture is not scaled */
}
bool
PlatformWindow_Resize(
    struct PlatformWindow* w,
    int width,
    int height)
{
    w->pixels = realloc(w->pixels, (size_t)width * (size_t)height * sizeof(int));
    w->width = width;
    w->height = height;
    return true;
}
#include "platform/renderer_models.c"
#include "platform/renderer_soft.c"
#endif

static struct PlatformWindow*
window_open(bool gl)
{
    struct PlatformWindow* const window = PlatformWindow_New();

#ifndef NO_WINDOW
    PlatformWindow_SetWantHighDPI(false); /* v3's picture and v4's are compared pixel by pixel */
    CHECK(
        gl ? PlatformWindow_InitForOpenGL3(window, WIDTH, HEIGHT, "v4")
           : PlatformWindow_Init(window, WIDTH, HEIGHT, "v4"));
#endif
    return window;
}

/* ---- the rig: startup's data ---- */

struct Rig
{
    struct GameCoreScheduler* scheduler;
    struct Background* background;
    struct Revision* revision;
    struct CacheReader* cache_reader;
    struct Configs* configs;
    struct VarPManager varps;
    /* For v3's builder, which asks its App's table of assets. */
    struct CacheMounts mounts;
    struct CacheProvider* v3;
    struct Assets* assets;
    struct CacheLibrary* library;
    struct ToriDraw_Scene* builds_in;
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

/* Until no Load is wanted and no Task is left. */
static void
settle(
    struct Rig* r,
    struct Scene* s)
{
    struct ToriRS_Task* load;

    for( int i = 0; i < 3; i++ )
        do
        {
            while( s && (load = SceneLoads_CreateNextTask(s, Configs_Provider(r->configs))) )
                GameCoreScheduler_StartTask(r->scheduler, load);
            run_frame_alone(r->scheduler, r->background, now_us(NULL) + 1000000);
        } while( GameCoreScheduler_CountTasks(r->scheduler) > 0 );
}

static void
rig_open(struct Rig* r)
{
    struct Startup* const task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));

    memset(r, 0, sizeof(*r));
    VarPManager_Init(&r->varps);
    g_kinds_are_v3s = true;
    r->scheduler = GameCoreScheduler_New(GameHost_ForScheduler(&k_host), false);
    r->background = Background_New(r->scheduler, NULL, false);
    g_kinds_are_v3s = false;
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
    GameCoreScheduler_StartTask(r->scheduler, &task->task);
    settle(r, NULL);

    r->v3 = CacheMounts_OpenDat2BuildCache(&r->mounts);
    CacheProvider_SetProfile(r->v3, &r->revision->cache);
    CacheProvider_SetAssetQueue(r->v3, GameCoreScheduler_GetTaskQueue(r->scheduler));
    CacheProvider_SetTaskWorkers(r->v3, Background_Workers(r->background));
    r->assets = Assets_New(ToriRS_TaskQueue_Triggers(GameCoreScheduler_GetTaskQueue(r->scheduler)));
    Dat2BuildCache_AttachAssets((struct Dat2BuildCache*)r->v3, r->assets);
    AssetCache_RegisterLoaders(r->assets, r->v3);
    r->library =
        CacheLibrary_NewClient(r->v3, &r->builds_in, GameCoreScheduler_GetTaskQueue(r->scheduler));
    TaskWorkers_SetLibrary(Background_Workers(r->background), r->library);
}

static void
rig_close(struct Rig* r)
{
    Assets_Close(r->assets);
    GameCoreScheduler_FreeTasks(r->scheduler);
    Background_Free(r->background);
    r->background = NULL;
    CacheLibrary_Free(r->library);
    CacheMounts_CloseBuildCaches(&r->mounts);
    Assets_Free(r->assets);
    Configs_Free(r->configs);
    CacheReader_Free(r->cache_reader);
    Revision_Free(r->revision);
    VarPManager_Free(&r->varps);
    GameCoreScheduler_Free(r->scheduler);
    free_queue();
}

/* ---- a place, as v3's builder makes it ---- */

struct Place
{
    char const* name;
    int x; /* tiles of the world: the middle */
    int z;
    int stands[3][3]; /* where the player stands: x, z, level */
};

static struct Place const k_places[] = {
    { "lumbridge",        3222, 3218, { { 3222, 3218, 0 }, { 3208, 3214, 0 }, { 3208, 3218, 2 } } },
    { "lumbridge_bridge", 3240, 3226, { { 3240, 3226, 0 }, { 3234, 3225, 0 }, { 3246, 3218, 0 } } },
    { "varrock",          3212, 3424, { { 3212, 3424, 0 }, { 3185, 3438, 0 }, { 3208, 3440, 1 } } },
    { "falador",          2965, 3380, { { 2965, 3380, 0 }, { 2946, 3369, 0 }, { 2972, 3342, 2 } } },
    { "ardougne",         2640, 3300, { { 2640, 3300, 0 }, { 2600, 3294, 0 }, { 2616, 3332, 0 } } },
};
#define PLACES (int)(sizeof(k_places) / sizeof(*k_places))

struct Side
{
    struct ToriDraw_Scene* scene;
    struct World* world;
    struct WorldBuilder* builder;
    struct WorldWhole whole;
    struct PaintersBuffer* list;
};

static void
side_open(
    struct Rig* r,
    struct Side* s,
    struct Place const* place)
{
    int squares[32];
    int count = 0;
    struct WorldAsk ask;

    memset(s, 0, sizeof(*s));
    s->scene = ToriDraw_SceneNew(
        TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_DEPTH_16K | TORIDRAW_SCENE_MODEL_ZBUFFER,
        TORIDRAW_SCRATCH_BUFFER_VERYHIGH_16K);
    r->builds_in = s->scene;
    s->world = World_New();
    World_SetFeatures(s->world, &r->revision->features);
    s->builder = WorldBuilder_New(s->world, r->v3, s->scene, &r->varps);
    s->list = painter_buffer_new();
    for( int x = (place->x - SIDE / 2) >> 6; x <= (place->x + SIDE / 2) >> 6; x++ )
        for( int z = (place->z - SIDE / 2) >> 6; z <= (place->z + SIDE / 2) >> 6; z++ )
        {
            squares[count++] = x;
            squares[count++] = z;
        }
    ask = WorldWhole_Ask(s->builder, squares, count / 2, place->x >> 3, place->z >> 3, SIDE, NULL);
    GameCoreScheduler_StartTask(
        r->scheduler, CreateTask_WorldWhole(r->v3, s->builder, &ask, &s->whole));
    settle(r, NULL);
    CHECK(s->whole.failed == 0);
    CHECK(s->world->load_complete);
}

static void
side_close(struct Side* s)
{
    painter_buffer_free(s->list);
    WorldWhole_Clear(&s->whole, s->scene);
    WorldBuilder_Free(s->builder);
    World_Free(s->world);
    ToriDraw_SceneFree(s->scene);
}

/* ---- what is told may not take long ---- */

static uint64_t g_longest_ns;
static char const* g_longest;

#define TOLD(call)                                                                                 \
    do                                                                                             \
    {                                                                                              \
        uint64_t const from_ = clock_gettime_nsec_np(CLOCK_MONOTONIC);                             \
        call;                                                                                      \
        if( clock_gettime_nsec_np(CLOCK_MONOTONIC) - from_ > g_longest_ns )                        \
        {                                                                                          \
            g_longest_ns = clock_gettime_nsec_np(CLOCK_MONOTONIC) - from_;                         \
            g_longest = #call;                                                                     \
        }                                                                                          \
    } while( 0 )

/* ---- v4's half ---- */

struct Mine
{
    struct Side side; /* `scene` has made the models; Scene has them */
    struct Renderer const* renderer;
    struct PlatformWindow* window;
    void* drawn_by;
    struct Scene* scene;
    struct EntityModels looks;
    struct WorldPainter* painter;
    SceneId* zones; /* by place */
    SceneId* of_element;
    SceneId moving;
    struct Picture picture;
    /* The zone under the player once more, to be put in the place of the first (test_again). */
    int second;
    struct
    {
        SceneId was;
        struct ToriDraw_ModelHandle model;
        struct ToriDraw_Position place;
    } copies[4096];
    int copy_count;
};

/* The renderer that runs, as platform/renderer_run.c has it. */
static struct Mine* g_drawn; /* NULL: none */
static struct SceneCommands* g_commands;
static uint32_t g_begin;

static void
read_commands(void)
{
    struct SceneCommand const* c;

    while( g_drawn && (c = SceneCommands_TakeNext(g_commands)) )
    {
        if( c->kind == SCENE_RESET )
            g_begin = c->u.reset.number;
        g_drawn->renderer->handle_command(g_drawn->drawn_by, c);
    }
}

static bool
do_upload(struct SceneUploadRequest const* part)
{
    if( !part->upload->id )
        return true;
    if( part->step == UPLOAD_PREPARE_CHUNKS || (!part->upload->is_group && part->chunk == 0) )
        part->upload->reset_number = g_begin;
    CHECK(part->upload->reset_number == g_begin);
    return g_drawn->renderer->upload(g_drawn->drawn_by, part);
}

static CommandReader g_reads_commands = read_commands;
static UploadServer g_uploads = do_upload;

static SceneId
scene_id(
    struct Mine const* m,
    int element)
{
    return element < 0 ? 0 : m->of_element[ElementId_Index(ElementId_FromRaw(element))];
}

/* A zone of v3's scene, as a builder of zones for v4 will add it. */
static SceneId
add_zone(
    struct Mine* m,
    ToriDraw_ZoneId zone,
    int zone_x,
    int zone_z)
{
    struct ToriDraw_Scene* const from = m->side.scene;
    int const count = ToriDraw_SceneZoneElementCount(from, zone);
    struct ToriDraw_Position const corner = { .x = zone_x * 1024, .z = zone_z * 1024 };
    SceneId const group = Scene_BeginGroup(m->scene, SCENE_GROUP_STATIC, &corner);

    for( int i = 0; i < count; i++ )
    {
        int const id = ToriDraw_SceneZoneElementAt(from, zone, i);
        struct ToriDraw_SceneElement* const element = ToriDraw_SceneElementGet(from, id);

        if( !element || element->model.kind == TORIDRAWMK_NONE )
            continue;
        m->of_element[ElementId_Index(ElementId_FromRaw(id))] =
            Scene_AddToGroup(m->scene, group, element->model, &element->world_position);
        if( zone == m->side.whole.zones[m->second] )
        {
            CHECK(m->copy_count < 4096);
            m->copies[m->copy_count].was = scene_id(m, id);
            m->copies[m->copy_count].model.kind = TORIDRAWMK_MODEL;
            m->copies[m->copy_count].model.u.model.model =
                ToriDraw_ModelCopy(ToriDraw_ModelRead(element->model));
            m->copies[m->copy_count++].place = element->world_position;
        }
        element->model =
            (struct ToriDraw_ModelHandle){ .kind = TORIDRAWMK_NONE }; /* it is Scene's */
    }
    TOLD(Scene_EndGroup(m->scene, group));
    return group;
}

/* Every name in the grid becomes another. */
static void
rename_grid(
    struct Mine* m,
    SceneId (*name)(
        struct Mine const* m,
        int before))
{
    struct World* const world = m->side.world;
    struct Painter* const grid = m->side.builder->paint->painter;

    for( int i = 0; i < SIDE * SIDE * WORLD_MAP_TERRAIN_LEVELS; i++ )
        world->terrain_element[i] = name(m, world->terrain_element[i]);
    for( int i = 0; i < grid->static_element_count; i++ )
    {
        struct PaintersElement* const e = painter_element_at(grid, i);

        if( e->kind == PNTRELEM_SCENERY )
            e->_scenery.entity = (uint32_t)name(m, (int)e->_scenery.entity);
        else if( e->kind == PNTRELEM_WALL_A || e->kind == PNTRELEM_WALL_B )
            e->_wall.entity = (uint32_t)name(m, (int)e->_wall.entity);
        else if( e->kind == PNTRELEM_WALL_DECOR )
            e->_wall_decor.entity = (uint32_t)name(m, (int)e->_wall_decor.entity);
        else if( e->kind == PNTRELEM_GROUND_DECOR )
            e->_ground_decor.entity = name(m, e->_ground_decor.entity);
        else
            CHECK(e->kind == PNTRELEM_INVALID);
    }
}

static SceneId
of_copy(
    struct Mine const* m,
    int before)
{
    for( int i = 0; i < m->copy_count; i++ )
        if( m->copies[i].was == before )
            return m->of_element[i];
    return before;
}

/* A zone made again takes the place of the first: Scene gives its ids once more, to others. */
static void
replace_zone(
    struct Rig* r,
    struct Mine* m)
{
    int const side = m->side.whole.window.side;
    struct ToriDraw_Position const corner = {
        .x = (m->side.whole.window.base_x + m->second % side) * 1024,
        .z = (m->side.whole.window.base_z + m->second / side) * 1024,
    };
    SceneId const old = m->zones[m->second];
    SceneId group;

    TOLD(Scene_RemoveGroup(m->scene, old));
    group = Scene_BeginGroup(m->scene, SCENE_GROUP_STATIC, &corner);
    for( int i = 0; i < m->copy_count; i++ )
        m->of_element[i] =
            Scene_AddToGroup(m->scene, group, m->copies[i].model, &m->copies[i].place);
    TOLD(Scene_EndGroup(m->scene, group));
    TOLD(Scene_ShowGroup(m->scene, group));
    m->zones[m->second] = group;
    rename_grid(m, of_copy);
    GameCoreScheduler_StartTask(r->scheduler, CreateTask_SceneUpload(m->scene, group));
    settle(r, m->scene);
}

static void
mine_open(
    struct Rig* r,
    struct Mine* m,
    struct Place const* place,
    struct Renderer const* renderer,
    struct Scene* shelf)
{
    int places;

    memset(m, 0, sizeof(*m));
    m->renderer = renderer;
    side_open(r, &m->side, place);
    m->window = window_open(renderer->present == PLATFORM_PRESENT_GL);
    ToriMem_RendererBegin();
    ToriMem_PointTRSPK(ToriMem_Renderer());
    m->drawn_by = renderer->start(m->window, WIDTH, HEIGHT);
    CHECK(m->drawn_by);
    g_drawn = m;
    g_commands = SceneCommands_New();
    m->scene = Scene_New(
        g_commands,
        (struct SceneRendererNeeds){ renderer->features.needs_uploads,
                                     renderer->features.vertex_maker },
        NULL,
        16384,
        0);
    m->painter = WorldPainter_New();
    m->moving = Scene_BeginGroup(m->scene, SCENE_GROUP_DYNAMIC, NULL);
    Scene_EndGroup(m->scene, m->moving);
    Scene_ShowGroup(m->scene, m->moving);

    /* In v3's order here: where a texture is in the GPU's atlas decides about a few pixels at the
     * edges of its texels (13 of 384795 at most). */
    for( int name = 0;
         renderer->present == PLATFORM_PRESENT_GL && name < TORIDRAW_TEXTURE_ID_CAPACITY;
         name++ )
        if( ToriDraw_TextureMapGet(
                &ToriDraw_SceneTexState(Scene_GetToriDrawScene(shelf))->texture_map, name) )
        {
            (void)Scene_LockAsset(m->scene, SCENE_TEXTURE, name);
            settle(r, m->scene);
        }
    places = m->side.whole.window.side * m->side.whole.window.side;
    m->zones = calloc((size_t)places, sizeof(*m->zones));
    m->of_element =
        calloc((size_t)ToriDraw_SceneElementSlotCount(m->side.scene) + 1, sizeof(*m->of_element));
    m->second = places / 2;
    for( int i = 0; i < places; i++ )
        if( m->side.whole.zones[i] != TORIDRAW_ZONE_ID_NONE )
            m->zones[i] = add_zone(
                m,
                m->side.whole.zones[i],
                m->side.whole.window.base_x + i % m->side.whole.window.side,
                m->side.whole.window.base_z + i / m->side.whole.window.side);
    rename_grid(m, scene_id);
}

/* Every zone, by the Task: baked and sent when Scene asks. */
static void
mine_upload(
    struct Rig* r,
    struct Mine* m)
{
    for( int i = 0; i < m->side.whole.window.side * m->side.whole.window.side; i++ )
        if( m->zones[i] )
        {
            TOLD(Scene_ShowGroup(m->scene, m->zones[i]));
            GameCoreScheduler_StartTask(
                r->scheduler, CreateTask_SceneUpload(m->scene, m->zones[i]));
        }
    settle(r, m->scene);
}

static void
mine_close(struct Mine* m)
{
    for( int i = 0; i < m->side.whole.window.side * m->side.whole.window.side; i++ )
        if( m->zones[i] )
            TOLD(Scene_RemoveGroup(m->scene, m->zones[i]));
    EntityModels_Free(&m->looks);
    WorldPainter_Free(m->painter);
    m->renderer->stop(m->drawn_by);
    SceneLoads_FreeScene(m->scene);
    SceneCommands_Free(g_commands);
    g_drawn = NULL;
    ToriMem_PointTRSPK(ToriMem_LibTRSPK());
    ToriMem_RendererEnd();
    PlatformWindow_Free(m->window);
    free(m->zones);
    free(m->of_element);
    side_close(&m->side);
}

/* ---- those who move, in both worlds ---- */

/* Models of locs, for they need no body to be made. */
static int const k_models[] = { 1000, 1007, 1019, 2010, 2030, 2500, 3003, 4400 };

struct Mover
{
    int x; /* fine */
    int z;
    int level;
    int yaw;
    int model;
    int what; /* 0 npc, 1 item, 2 graphic, 3 player */
};

static struct Mover
mover(
    struct Place const* place,
    struct World const* world,
    int i)
{
    int const* const stand = place->stands[i % 3];

    return (struct Mover){
        .x = (stand[0] - world->_base_tile_x + i * 5 % 9 - 4) * 128 + (i % 4 == 3 ? 90 : 64),
        .z = (stand[1] - world->_base_tile_z + i * 7 % 11 - 5) * 128 + 64,
        .level = stand[2],
        .yaw = i * 300 % 2048,
        .model = k_models[i % 8],
        .what = i % 4 == 1   ? 1
                : i % 8 == 2 ? 2
                : i % 8 == 7 ? 3
                             : 0,
    };
}

static void
spawn(
    struct World* world,
    struct Mover const* m,
    int id)
{
    static char const none[5][32] = { { 0 } };
    struct WorldEntityFacet_IdleAnimations still;

    memset(&still, 0xff, sizeof(still)); /* -1: none */
    if( m->what == 0 )
    {
        int const at = World_NpcSpawn(
            world, id, 1, m->level, m->x >> 7, m->z >> 7, m->yaw % 1500 == 0 ? 2 : 1, still);
        struct WorldEntity_NPC* const npc = World_EntityPoolGet(&world->entities.npc, at);

        npc->draw_position.x = (float)m->x;
        npc->draw_position.z = (float)m->z;
        npc->orientation.yaw = m->yaw;
    }
    else if( m->what == 3 )
    {
        int const at = World_PlayerSpawn(world, id, m->level, m->x >> 7, m->z >> 7, still);
        struct WorldEntity_Player* const player = World_EntityPoolGet(&world->entities.player, at);

        player->draw_position.x = (float)m->x;
        player->draw_position.z = (float)m->z;
        player->orientation.yaw = m->yaw;
    }
    else if( m->what == 1 )
        CHECK(
            World_ObjStackAdd(world, id, m->x >> 7, m->z >> 7, m->level, 995, 1, "Coins", none) >=
            0);
    else
    {
        int const at =
            World_SpotanimSpawn(world, id, m->level, m->x >> 7, m->z >> 7, 0, 0, 0, 1000);

        ((struct WorldEntity_Spotanim*)World_EntityPoolGet(&world->entities.spotanim, at))->active =
            true;
    }
}

static struct ToriDraw_Position
place_of(
    struct World const* world,
    struct Mover const* m)
{
    return (struct ToriDraw_Position){
        .x = m->x, .y = World_HeightAt(world, m->x, m->z, m->level), .z = m->z, .yaw = m->yaw
    };
}

/* v4: World has the entity, its look is an asset that is locked; the rest is Paint's. */
static void
mine_spawn(
    struct Mine* m,
    struct Place const* place)
{
    for( int i = 0; i < MOVING; i++ )
    {
        struct Mover const it = mover(place, m->side.world, i);

        spawn(m->side.world, &it, 1000 + i);
        EntityModels_RequestModel(
            &m->looks, 1000 + i, Scene_LockAsset(m->scene, SCENE_MODEL, it.model));
    }
}

/* What game/paint.c does with bodies: each that is seen, posed; and its SceneId into the list. */
static void
pose_seen(
    struct Mine* m,
    struct Place const* place,
    int* out_posed)
{
    struct PaintersBuffer* const list = m->side.list;

    for( int i = 0; i < list->command_count; i++ )
    {
        struct EntityModel* look;
        struct Mover it;
        struct ToriDraw_Position at;
        struct ScenePose const rests = { .action_sequence = -1, .base_sequence = -1 };

        if( list->commands[i]._element_id < 0 ||
            !(list->commands[i]._element_id & WORLD_PAINTER_ENTITY) )
            continue;
        look = EntityModels_FindByNumber(
            &m->looks, list->commands[i]._element_id & ~WORLD_PAINTER_ENTITY);
        CHECK(look->shown_asset);
        it = mover(place, m->side.world, look->entity - 1000);
        at = place_of(m->side.world, &it);
        at.x += m->side.world->_base_tile_x * 128;
        at.z += m->side.world->_base_tile_z * 128;
        if( Scene_GetAsset(m->scene, look->shown_asset) ) /* not while all is told again */
            TOLD(CHECK(Scene_ShowPosedModel(
                m->scene, m->moving, &look->instance, look->shown_asset, &rests, &at)));
        list->commands[i]._element_id = look->instance;
        ++*out_posed;
    }
}

/* v3: an element of its scene for each. */
static void
v3_spawn(
    struct Side* s,
    struct Place const* place,
    struct Scene* shelf)
{
    for( int i = 0; i < MOVING; i++ )
    {
        struct Mover const it = mover(place, s->world, i);
        int const id = ToriDraw_SceneElementAddPool(s->scene, TORIDRAW_SCENE_POOL_DYNAMIC);
        struct ToriDraw_SceneElement* const element = ToriDraw_SceneElementGet(s->scene, id);
        struct ToriDraw_ModelHandle model = { .kind = TORIDRAWMK_MODEL };

        model.u.model.model = ToriDraw_ModelCopy(ToriDraw_ModelRead(
            Scene_GetAsset(shelf, Scene_LockAsset(shelf, SCENE_MODEL, it.model))->model));
        ToriDraw_SceneElementSetModel(s->scene, id, model);
        element->world_position = place_of(s->world, &it);
        element->dynamic = true;
        spawn(s->world, &it, id);
    }
}

/* ---- the views ---- */

struct View
{
    struct WorldPainterView paint;
};

/* The camera behind the player, once it has come to rest there. */
static struct View
view_from(
    struct Rig* r,
    struct World* world,
    int const stand[3],
    int pitch,
    int yaw,
    bool depth)
{
    struct CameraRules const rules = GameCore_MakeCameraRules(&r->revision->profile.camera);
    struct ToriRS_ViewportClamp const clamp = { TORIRS_VIEWPORT_CLAMP_FOV_MIN_UNSET,
                                                TORIRS_VIEWPORT_CLAMP_FOV_MAX_UNSET,
                                                TORIRS_VIEWPORT_CLAMP_ASPECT_MIN_UNSET,
                                                TORIRS_VIEWPORT_CLAMP_ASPECT_MAX_UNSET };
    struct Camera camera;
    struct WorldCameraLimits limits;
    struct ToriDraw_Position before;
    struct View v = { 0 };
    int const x = (stand[0] - world->_base_tile_x) * 128 + 64;
    int const z = (stand[1] - world->_base_tile_z) * 128 + 64;
    struct CameraFocus const focus = { x, z, World_HeightAt(world, x, z, stand[2]) };

    Camera_Reset(&camera, &rules);
    camera.steady.projection_scale = ToriRS_ProjectionForViewport(
                                         TORIRS_ENV_SCALE_AUTO,
                                         -1,
                                         rules.zooms_with_height,
                                         true,
                                         WIDTH,
                                         HEIGHT,
                                         256,
                                         256,
                                         &clamp)
                                         .scale;
    limits = Camera_CalculateLimits(&camera, &rules, 256, 320, HEIGHT);
    for( int i = 0; i < 400; i++ )
    {
        before = camera.eye;
        camera.player.pitch = pitch;
        camera.player.yaw = yaw;
        GameCamera_Step(&camera, &limits, world, stand[2], &focus);
        if( memcmp(&before, &camera.eye, sizeof(before)) == 0 && i > 200 )
            break;
    }
    v.paint.eye = (struct WorldPictureCamera){ camera.steady, camera.eye };
    v.paint.steady_eye = v.paint.eye;
    v.paint.width = WIDTH;
    v.paint.height = HEIGHT;
    v.paint.distance = DISTANCE;
    v.paint.has_player = true;
    v.paint.player_x = x;
    v.paint.player_z = z;
    v.paint.player_level = stand[2];
    v.paint.has_depth_test = depth;
    return v;
}

static int
views_of(
    struct Rig* r,
    struct World* world,
    struct Place const* place,
    bool depth,
    struct View out[VIEWS_MOST])
{
    static int const pitches[] = { 128, 240, 383 };
    int count = 0;

    for( int stand = 0; stand < 3; stand++ )
        for( int p = 0; p < 3; p++ )
            for( int turn = 0; turn < 4; turn++ )
                out[count++] = view_from(
                    r,
                    world,
                    place->stands[stand],
                    pitches[p],
                    turn * 512 + stand * 170 + p * 60,
                    depth);
    return count;
}

/* ---- drawn as v3 does it ---- */

/* src/app/app_world_paint.c: app_world_paint with app_world_roof_check and app_update_painter_cull,
 * without the editor, the boats and the switches of the environment. */
static int
level_of(void* view)
{
    return ((struct View const*)view)->paint.player_level;
}

static void
v3_paint(
    struct Side* s,
    struct View const* v)
{
    struct World* const world = s->world;
    struct Painter* const painter = s->builder->paint->painter;
    struct ToriDraw_Position const pos = v->paint.eye.pos;
    struct ToriDraw_Camera const camera = v->paint.eye.camera;
    int const player_x = v->paint.player_x >> 7;
    int const player_z = v->paint.player_z >> 7;
    int const level = v->paint.player_level;
    int const radius = DISTANCE;
    int cam_sx = pos.x >> 7;
    int cam_sz = pos.z >> 7;
    int const max_tile = world->_scene_size - 1;
    struct PaintersCullSpanParams params = { 0 };
    struct PaintersCullSpan span;
    uint8_t level_mask = 0xF;
    int top = 3;

    if( camera.pitch < 310 )
        top = World_RoofLevelAlongLine(world, level, pos.x >> 7, pos.z >> 7, player_x, player_z);
    if( World_TileFlagGet(world, player_x, player_z, level) & 0x4 )
        top = level;
    cam_sx = cam_sx < 0 ? 0 : cam_sx > max_tile ? max_tile : cam_sx;
    cam_sz = cam_sz < 0 ? 0 : cam_sz > max_tile ? max_tile : cam_sz;
    level_mask &= (uint8_t)((1u << (top + 1)) - 1);

    /* The player himself is not in this World. */
    s->builder->paint->local_plane_fn = level_of;
    s->builder->paint->local_plane_userdata = (void*)v;
    WorldPaint_RegisterDynamics(s->builder->paint);
    painter_set_camera_angles(painter, camera.pitch, camera.yaw);
    painter_set_level_mask(painter, level_mask);
    painter_set_draw_distance(painter, radius);
    painter_set_draw_center(painter, -1, -1);
    params.pitch = camera.pitch;
    params.yaw = camera.yaw & 0x7ff;
    params.eye_height = World_HeightAt(world, pos.x, pos.z, level) - pos.y;
    params.y_lo = PCULL_FRUSTUM_Y_START;
    params.y_hi = PCULL_FRUSTUM_Y_END;
    params.near_clip = camera.near_plane_z;
    params.far_clip = radius * OCCLUDER_FAR_CLIP_PER_TILE;
    params.screen_width = WIDTH;
    params.screen_height = HEIGHT;
    params.projection_mode = camera.projection_mode;
    params.projection_scale = camera.projection_scale;
    params.fov_rpi2048 = camera.fov_rpi2048;
    params.dz_min = (cam_sz - radius) - cam_sz - 2;
    params.dz_max = (cam_sz + radius) - cam_sz + 2;
    painters_cullspan_build(&span, &params);
    painter_set_cullspan(painter, &span);
    if( painter_get_occluders(painter) )
        scene_occluders_select_for_camera(
            painter_get_occluders(painter),
            pos.x,
            pos.y,
            pos.z,
            top,
            painter_get_draw_distance(painter),
            painter_get_cullspan(painter),
            NULL,
            camera.pitch,
            camera.yaw);
    if( v->paint.has_depth_test )
        painter_collect_visible_depth(painter, s->list, cam_sx, cam_sz, 0);
    else
        painter_paint_bucket(painter, s->list, cam_sx, cam_sz, 0);
}

static struct UITreeEmitDesc
everywhere(void)
{
    struct UITreeEmitDesc desc = { .kind = UITREE_EMIT_WORLD, .w = WIDTH, .h = HEIGHT };

    desc.clip.w = WIDTH;
    desc.clip.h = HEIGHT;
    return desc;
}

static void
v3_frame(
    struct Side* s,
    struct View const* v,
    struct UITreeEmitDesc const* desc,
    struct ToriRS_Frame* frame)
{
    ToriRS_FrameInit(frame);
    ToriRS_FrameSetScene(frame, s->scene);
    ToriRS_FrameSetCanvas(frame, WIDTH, HEIGHT);
    ToriRS_FrameSetEmit(frame, desc, 1);
    ToriRS_FrameSetWorld(
        frame,
        s->world,
        s->list,
        &v->paint.eye.camera,
        v->paint.eye.pos.x,
        v->paint.eye.pos.y,
        v->paint.eye.pos.z);
}

struct Took
{
    uint64_t paint_ns;
    uint64_t draw_ns;
    uint64_t longest_paint_ns;
    uint64_t longest_draw_ns;
    int pictures;
};

static void
took(
    struct Took* t,
    uint64_t from,
    uint64_t between,
    uint64_t to)
{
    t->paint_ns += between - from;
    t->draw_ns += to - between;
    t->longest_paint_ns =
        between - from > t->longest_paint_ns ? between - from : t->longest_paint_ns;
    t->longest_draw_ns = to - between > t->longest_draw_ns ? to - between : t->longest_draw_ns;
    t->pictures++;
}

static void
say_took(
    char const* who,
    struct Took const* t)
{
    printf(
        "    %-10s paint %.2f ms (longest %.2f), draw %.2f ms (longest %.2f), %d pictures\n",
        who,
        (double)t->paint_ns / t->pictures / 1e6,
        (double)t->longest_paint_ns / 1e6,
        (double)t->draw_ns / t->pictures / 1e6,
        (double)t->longest_draw_ns / 1e6,
        t->pictures);
}

/* Of this thread's own: showing a picture waits for the screen. */
#define NOW clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)

struct V3Renderer
{
    bool gl;
    struct PlatformWindow* window;
    struct ToriPlatform_Renderer_Soft3D* soft;
    struct ToriPlatformSDL2_Renderer_GL3* gl3;
};

static void
v3_draw(
    struct V3Renderer* v3,
    struct Side* s,
    struct View const* v,
    int* pixels,
    struct Took* t)
{
    struct UITreeEmitDesc const desc = everywhere();
    struct ToriRS_Frame frame;
    uint64_t const from = NOW;
    uint64_t between;

    v3_paint(s, v);
    between = NOW;
    v3_frame(s, v, &desc, &frame);
    if( !v3->gl )
    {
        PlatformWindow_Resize(v3->window, WIDTH, HEIGHT);
        ToriPlatform_Renderer_Soft3D_Init(
            v3->soft, s->scene, PlatformWindow_Pixels(v3->window), WIDTH, HEIGHT);
        ToriPlatform_Renderer_Soft3D_RenderFrame(v3->soft, &frame);
        PlatformWindow_Present(v3->window);
        took(t, from, between, NOW);
        memcpy(pixels, PlatformWindow_Pixels(v3->window), PIXELS * sizeof(int));
        return;
    }
#ifndef NO_WINDOW
    ToriPlatformSDL2_Renderer_GL3_RenderFrame(v3->gl3, &frame);
    PlatformWindow_PresentGL(v3->window);
    took(t, from, between, NOW);
    if( pixels )
        CHECK(ToriPlatformSDL2_Renderer_GL3_ReadPixels(v3->gl3, pixels, WIDTH, HEIGHT));
#endif
}

#ifndef NO_WINDOW
/* As main_renderer_gl3.c and the world stream do it: the scene's events, then each zone's parts. */
static void
v3_upload(
    struct V3Renderer* v3,
    struct Side* s)
{
    struct ToriRS_RenderCommand command;
    int cursor = 0;
    int const side = s->whole.window.side;

    CHECK(ToriPlatformSDL2_Renderer_GL3_Ready(v3->gl3));
    while( ToriRS_SceneNextResourceCommand(s->scene, &cursor, &command) )
        ToriPlatformSDL2_Renderer_GL3_Execute(v3->gl3, &command);
    ToriDraw_SceneFrameEnd(s->scene);
    for( int i = 0; i < side * side; i++ )
    {
        uint32_t const tag =
            s->whole.zones[i] ? ToriDraw_SceneZoneTag(s->scene, s->whole.zones[i]) : 0;
        int const x = s->whole.window.base_x + i % side;
        int const z = s->whole.window.base_z + i / side;
        struct TRSPK_ZonePart const* parts = NULL;
        int const count =
            tag && !trspk_host_zone_held(x, z, tag) ? trspk_host_zone_parts(x, z, tag, &parts) : 0;

        for( int part = 0; part < count; part++ )
        {
            trspk_host_zone_bake(x, z, tag, part, 0, parts[part].vertices);
            CHECK(trspk_host_zone_buffer(x, z, tag, part));
            CHECK(trspk_host_zone_send(x, z, tag, part));
        }
    }
}
#endif

static void
v3_open(
    struct V3Renderer* v3,
    struct Side* s,
    bool gl)
{
    v3->gl = gl;
    v3->window = window_open(gl);
    ToriMem_RendererBegin();
    ToriMem_PointTRSPK(ToriMem_Renderer());
    if( !gl )
    {
        v3->soft = ToriPlatform_Renderer_Soft3D_New();
        return;
    }
#ifndef NO_WINDOW
    v3->gl3 = ToriPlatformSDL2_Renderer_GL3_New(WIDTH, HEIGHT);
    CHECK(ToriPlatformSDL2_Renderer_GL3_Init(
        v3->gl3, PlatformWindow_GLWindow(v3->window), s->scene, true));
    v3_upload(v3, s);
#endif
}

static void
v3_close(struct V3Renderer* v3)
{
    if( !v3->gl )
        ToriPlatform_Renderer_Soft3D_Free(v3->soft);
#ifndef NO_WINDOW
    else
        ToriPlatformSDL2_Renderer_GL3_Free(v3->gl3);
#endif
    ToriMem_PointTRSPK(ToriMem_LibTRSPK());
    ToriMem_RendererEnd();
    PlatformWindow_Free(v3->window);
}

/* ---- drawn as v4 does it ---- */

static int g_posed;

/* As game/paint.c. */
static void
mine_draw(
    struct Mine* m,
    struct Place const* place,
    struct View const* v,
    int* pixels,
    struct Took* t)
{
    struct World* const world = m->side.world;
    struct Picture* const p = &m->picture;
    uint64_t const from = NOW;
    uint64_t between;

    for( SceneId id; (id = Scene_TakeReadyModel(m->scene)); )
        EntityModels_ShowLoaded(
            &m->looks,
            id,
            Scene_GetAsset(m->scene, id)->posable_model.height,
            Scene_GetAsset(m->scene, id)->posable_model.reach);
    WorldPainter_BuildPaintOrder(
        m->painter, world, m->side.builder->paint->painter, &m->looks, &v->paint, m->side.list);
    pose_seen(m, place, &g_posed);
    p->width = WIDTH;
    p->height = HEIGHT;
    p->loading_percent = -1;
    p->world_entry = everywhere();
    ToriRS_FrameInit(&p->v3_frame);
    ToriRS_FrameSetCanvas(&p->v3_frame, WIDTH, HEIGHT);
    ToriRS_FrameSetEmit(&p->v3_frame, &p->world_entry, 1);
    ToriRS_FrameSetWorld(
        &p->v3_frame,
        NULL,
        NULL,
        &v->paint.eye.camera,
        v->paint.eye.pos.x,
        v->paint.eye.pos.y,
        v->paint.eye.pos.z);
    p->world_order = m->side.list;
    p->zone_x = world->_base_tile_x >> 3;
    p->zone_z = world->_base_tile_z >> 3;
    p->zone_count_per_side = SIDE / 8;
    p->player_zone_x = p->zone_x + (v->paint.player_x >> 10);
    p->player_zone_z = p->zone_z + (v->paint.player_z >> 10);
    between = NOW;
    read_commands();
    m->renderer->draw(m->drawn_by, p);
    took(t, from, between, NOW);
    if( pixels )
        CHECK(m->renderer->read_pixels(m->drawn_by, pixels, WIDTH, HEIGHT));
}

/* ---- compared ---- */

static int
different(
    int const* a,
    int const* b)
{
    int count = 0;

    for( int i = 0; i < PIXELS; i++ )
        count += (a[i] & 0xffffff) != (b[i] & 0xffffff);
    return count;
}

/* That are not the background. */
static int
covered(int const* pixels)
{
    int count = 0;

    for( int i = 0; i < PIXELS; i++ )
        count += (pixels[i] & 0xffffff) != (TORIRS_SOFT3D_BG & 0xffffff);
    return count;
}

static void
write_picture(
    char const* place,
    char const* renderer,
    int view,
    char const* what,
    int* pixels)
{
    char const* const directory = getenv("V4_PICTURES");
    char path[512];

    if( !directory )
        return;
    snprintf(path, sizeof(path), "%s/%s_%s_%02d_%s.bmp", directory, place, renderer, view, what);
    bmp_write_file(path, pixels, WIDTH, HEIGHT);
}

/* What a place is in the list for. */
static bool
is_flagged(
    struct World const* world,
    int level,
    int flag)
{
    int count = 0;

    for( int x = 0; x < SIDE; x++ )
        for( int z = 0; z < SIDE; z++ )
            count += (World_TileFlagGet(world, x, z, level) & flag) != 0;
    return count > 0;
}

/* Some locs go, in both worlds, as LOC_DEL has it. */
struct Gone
{
    struct WorldEntityFacet_GridPosition at[REMOVED];
    int loc[REMOVED];
    int angle[REMOVED];
};

/* They are the shelf's. */
static void
v3_forget_textures(struct Side* s)
{
    struct ToriDraw_TextureMap* const map = &ToriDraw_SceneTexState(s->scene)->texture_map;

    memset(map->textures, 0, sizeof(map->textures));
    map->count = 0;
}

static void
v3_remove(
    struct Side* s,
    struct Place const* place,
    struct Gone* gone)
{
    struct World_EntityPool const* const pool = &s->world->entities.scenery;
    int count = 0;

    for( int i = 0; i < pool->count && count < REMOVED; i++ )
    {
        struct WorldEntity_Scenery const* const loc =
            World_EntityPoolIsActive(pool, i) ? World_EntityPoolAt(pool, i) : NULL;
        struct ToriDraw_SceneElement const* const element =
            loc && loc->element_id >= 0 ? ToriDraw_SceneElementGet(s->scene, loc->element_id)
                                        : NULL;

        if( !element || element->model.kind == TORIDRAWMK_NONE || loc->shape != 10 ||
            abs(loc->grid_position.x + s->world->_base_tile_x - place->stands[0][0]) > 14 ||
            abs(loc->grid_position.z + s->world->_base_tile_z - place->stands[0][1]) > 14 )
            continue;
        gone->at[count] = loc->grid_position;
        gone->angle[count] = loc->angle;
        gone->loc[count++] = loc->loc_id;
    }
    CHECK(count == REMOVED);
    for( int i = 0; i < REMOVED; i++ )
        WorldBuilder_ApplyLocChange(
            s->builder, gone->at[i].x, gone->at[i].z, gone->at[i].level, -1, 10, 0);
    for( int i = 0; i < s->world->event_count; i++ )
        if( s->world->events[i].kind == WorldEventKind_EntityRemoved &&
            s->world->events[i].element_id >= 0 )
            ToriDraw_SceneElementRemove(s->scene, s->world->events[i].element_id);
    World_EventsClear(s->world);
}

static int
element_at(
    struct World const* world,
    struct Gone const* gone,
    int which)
{
    struct World_EntityPool const* const pool = &world->entities.scenery;

    for( int i = 0; i < pool->count; i++ )
    {
        struct WorldEntity_Scenery const* const loc =
            World_EntityPoolIsActive(pool, i) ? World_EntityPoolAt(pool, i) : NULL;

        if( loc && loc->shape == 10 && loc->loc_id == gone->loc[which] &&
            loc->angle == gone->angle[which] &&
            memcmp(&loc->grid_position, &gone->at[which], sizeof(loc->grid_position)) == 0 )
            return loc->element_id;
    }
    CHECK(0 && "it stands there");
    return -1;
}

static void
mine_remove(
    struct Mine* m,
    struct Gone const* gone)
{
    for( int i = 0; i < REMOVED; i++ )
    {
        struct WorldEntityFacet_GridPosition const at = gone->at[i];
        SceneId const id = scene_id(m, element_at(m->side.world, gone, i));

        painter_release_scenery(
            m->side.builder->paint->painter,
            at.x,
            at.z,
            World_LocPaintLevel(m->side.world, at.x, at.z, at.level),
            id);
        TOLD(Scene_RemoveInstance(m->scene, id));
        /* Nor is it in the zone when that is made again. */
        for( int copy = 0; copy < m->copy_count; copy++ )
            if( m->copies[copy].was == id )
            {
                ToriDraw_ModelHandleFree(m->copies[copy].model);
                m->copies[copy] = m->copies[--m->copy_count];
            }
    }
}

/* v3's scene is given the textures that its models name. */
static void
v3_textures(
    struct Rig* r,
    struct Side* s,
    struct Scene* shelf)
{
    for( int i = 0; i < ToriDraw_SceneElementSlotCount(s->scene); i++ )
    {
        struct ToriDraw_SceneElement const* const element =
            ToriDraw_SceneElementIsLive(s->scene, i) ? ToriDraw_SceneElementGet(s->scene, i) : NULL;
        struct ToriDraw_Model const* const model = element && element->model.kind != TORIDRAWMK_NONE
                                                       ? ToriDraw_ModelRead(element->model)
                                                       : NULL;

        for( int face = 0; model && model->face_textures && face < model->face_count; face++ )
            if( model->face_textures[face] >= 0 &&
                !ToriDraw_TextureMapGet(
                    &ToriDraw_SceneTexState(Scene_GetToriDrawScene(shelf))->texture_map,
                    model->face_textures[face]) )
            {
                (void)Scene_LockAsset(shelf, SCENE_TEXTURE, model->face_textures[face]);
                settle(r, shelf);
            }
    }
    for( int name = 0; name < TORIDRAW_TEXTURE_ID_CAPACITY; name++ )
        if( ToriDraw_TextureMapGet(
                &ToriDraw_SceneTexState(Scene_GetToriDrawScene(shelf))->texture_map, name) )
            ToriDraw_SceneSetTexture(
                s->scene,
                name,
                ToriDraw_TextureMapGet(
                    &ToriDraw_SceneTexState(Scene_GetToriDrawScene(shelf))->texture_map, name));
}

/* The player's zone made again; then the renderer has lost everything, and is told again. */
static void
test_again(
    struct Rig* r,
    struct Mine* m,
    struct Place const* place,
    struct View const* views,
    int const* pictures,
    int* got)
{
    struct Took t = { 0 };

    replace_zone(r, m);
    for( int i = 0; i < 12; i++ )
    {
        mine_draw(m, place, &views[i], got, &t);
        CHECK(different(got, pictures + (size_t)i * PIXELS) == 0);
    }
    GameCoreScheduler_StartTask(r->scheduler, CreateTask_SceneResend(m->scene));
    mine_draw(m, place, &views[0], got, &t);
    settle(r, m->scene);
    for( int i = 0; i < 12; i++ )
    {
        mine_draw(m, place, &views[i], got, &t);
        CHECK(different(got, pictures + (size_t)i * PIXELS) == 0);
    }
}

/* All the way round, as a player turns it. */
static void
test_turning(
    struct Mine* m,
    struct Place const* place,
    struct View const* from)
{
    struct View view = *from;
    struct Took t = { 0 };

    for( int i = 0; i < 256; i++ )
    {
        view.paint.eye.camera.yaw = view.paint.steady_eye.camera.yaw =
            (from->paint.eye.camera.yaw + i * 8) & 0x7ff;
        mine_draw(m, place, &view, NULL, &t);
    }
    say_took("v4 turning", &t);
}

static void
v3_turning(
    struct V3Renderer* v3,
    struct Side* s,
    struct View const* from,
    int* pixels)
{
    struct View view = *from;
    struct Took t = { 0 };

    for( int i = 0; i < 256; i++ )
    {
        view.paint.eye.camera.yaw = view.paint.steady_eye.camera.yaw =
            (from->paint.eye.camera.yaw + i * 8) & 0x7ff;
        v3_draw(v3, s, &view, v3->gl ? NULL : pixels, &t);
    }
    say_took("v3 turning", &t);
}

static void
test_place(
    struct Rig* r,
    struct Place const* place,
    struct Renderer const* renderer)
{
    static struct View views[VIEWS_MOST];
    static struct Mine mine;
    struct Scene* const shelf = Scene_New(NULL, (struct SceneRendererNeeds){ 0 }, NULL, 16384, 0);
    struct V3Renderer v3 = { 0 };
    struct Side side;
    struct Gone gone;
    struct Took theirs = { 0 };
    struct Took ours = { 0 };
    int* const got = malloc(PIXELS * sizeof(int));
    int* pictures;
    int count;
    int worst = 0;
    int unlike = 0;
    int seen = 0;

    side_open(r, &side, place);
    CHECK(is_flagged(side.world, 1, 0x2)); /* a bridge */
    CHECK(is_flagged(side.world, 0, 0x4)); /* a roof that is taken off */
    for( int i = 0; i < 8; i++ )
        (void)Scene_LockAsset(shelf, SCENE_MODEL, k_models[i]);
    settle(r, shelf);
    v3_textures(r, &side, shelf);
    v3_spawn(&side, place, shelf);
    count = views_of(r, side.world, place, renderer->features.has_depth_test, views);
    pictures = malloc((size_t)count * PIXELS * sizeof(int));
    v3_open(&v3, &side, renderer->present == PLATFORM_PRESENT_GL);
    v3_remove(&side, place, &gone);
#ifndef NO_WINDOW
    if( renderer->present == PLATFORM_PRESENT_GL )
        v3_upload(&v3, &side); /* what is gone, and who came */
#endif
    for( int i = 0; i < count; i++ )
        v3_draw(&v3, &side, &views[i], pictures + (size_t)i * PIXELS, &theirs);
    v3_turning(&v3, &side, &views[4], got);
    v3_close(&v3);

    mine_open(r, &mine, place, renderer, shelf);
    /* Told of, and not one Task has run for a zone: nothing of it is up, and none of it is
     * drawn. */
    mine_draw(&mine, place, &views[0], got, &ours);
    CHECK(covered(got) == 0);
    mine_upload(r, &mine);
    mine_spawn(&mine, place);
    settle(r, mine.scene);
    mine_remove(&mine, &gone);
    ours = (struct Took){ 0 };
    for( int i = 0; i < count; i++ )
    {
        int* const expected = pictures + (size_t)i * PIXELS;
        int unequal;

        mine_draw(&mine, place, &views[i], got, &ours);
        unequal = different(expected, got);
        seen += covered(expected) / count;
        unlike += unequal > 0;
        worst = unequal > worst ? unequal : worst;
        if( i % 7 == 0 || unequal > 0 )
        {
            write_picture(place->name, renderer->name, i, "v3", expected);
            write_picture(place->name, renderer->name, i, "v4", got);
        }
    }
    printf(
        "  %s, %s: %d views, %d differ, at most %d of %d pixels; %d%% is covered; %d posed\n",
        place->name,
        renderer->name,
        count,
        unlike,
        worst,
        PIXELS,
        seen * 100 / PIXELS,
        g_posed);
    say_took("v3", &theirs);
    say_took("v4", &ours);
    CHECK(seen > PIXELS / 2);
    CHECK(unlike == 0);
#ifndef NO_WINDOW
    /* Nothing was baked to stay by a draw: what stands still went up when Scene asked, and what
     * moves is sent with each picture. */
    CHECK(renderer->present != PLATFORM_PRESENT_GL || trspk_bake_host_active()->pose_writes == 0);
#endif
    test_again(r, &mine, place, views, pictures, got);
    CHECK(mine.copy_count > 0);
    test_turning(&mine, place, &views[4]);

    free(pictures);
    free(got);
    mine_close(&mine);
    v3_forget_textures(&side);
    side_close(&side);
    SceneLoads_FreeScene(shelf);
}

int
main(void)
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    struct Rig rig;
    char const* const only = getenv("V4_PLACE");
    int tested = 0;
    intptr_t before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
#ifndef NO_WINDOW
    VertexMakers_InstallAll();
#endif
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("picture: SKIPPED, there is no cache.osrs243\n");
        return 0;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);
    before = ToriMem_LiveTotal();
    rig_open(&rig);
    for( int i = 0; i < PLACES; i++ )
    {
        if( only && strcmp(only, k_places[i].name) != 0 )
            continue;
        tested++;
        test_place(&rig, &k_places[i], &Renderer_Soft);
#ifndef NO_WINDOW
        test_place(&rig, &k_places[i], &Renderer_GL3);
#endif
    }
    if( tested == 0 )
    {
        printf("FAIL no place is called %s\n", only);
        return 1;
    }
    printf("  the longest told call: %.3f ms, %s\n", (double)g_longest_ns / 1e6, g_longest);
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
    printf("picture: PASS\n");
    return 0;
}
