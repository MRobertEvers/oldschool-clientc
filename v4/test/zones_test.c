/*
 * The drawn zones: `TORIRS_WINDOW_HIDDEN=1 SDL_AUDIODRIVER=dummy make -C v4 test-zones`. Real
 * windows are wanted of the whole game (GameCore_RequestMap), and v3's own maker makes the
 * same ones. Of every zone every model must be the same, array by array, in the same place, and the
 * grid too, tile by tile.
 *     Moved:      a window that moves by a step keeps what both have, and is the same as one made
 *                 from nothing.
 *     Recordings: instances and decks as a server asked for them; and when a recording ends every
 *     zone is up.
 * What it took is printed: the longest piece, the longest install, a whole window.
 *
 * V4_WORKER=0: without the background thread; 1: with it; N: and it dies in the N-th frame of each
 * window. What it made is the same as what is made here. Not set: all of these.
 *
 * V4_ZONES=<name>: that place alone. V4_RECORDINGS: other files, with ':' between them; "" for
 * none.
 */
#include "configs/configs.h"
#include "core/trspk_vbo.h"
#include "engine/asset_cache_loaders.h"
#include "engine/cache_mounts.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/world_builder/world_builder.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/rs_cs2_host.h"
#include "game/world_changes.h"
#include "library/cache_library.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "modelfacts/modelfacts.h"
#include "painter/painter_map.h"
#include "painter/world_painter.h"
#include "painters/painters_i.h"
#include "platform/platform_worker_thread.h"
#include "platform/platform_x_io.h"
#include "platform/vertex_makers.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "scripts/scripts.h"
#include "session/session.h"
#include "task/workers/task_workers.h"
#include "toridraw.h"
#include "toridraw_element_id.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_wire.h"
#include "varp/varp_manager.h"
#include "worker/vertex_maker.h"
#include "world/game_world.h"
#include "world/map/heightmap.h"
#include "world/pending_models.h"
#include <sys/wait.h>

#include <spawn.h>

/* v3's "world for a program with no client". */
#include "engine/world_builder/test/world_whole.c"
#include "test/both_kinds.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* With the platform there is SDL, and SDL under ASan puts a box on the screen. */
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define NO_PLATFORM 1
#endif
#endif
#ifndef NO_PLATFORM
#include "platform/config.h"
#include "platform/platform_x.h"
#endif
#include "test/run_frame.h"

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define SIDE 104
#define RECORDINGS ".rsprox-index-cache/bin/idx4752.bin:.rsprox-index-cache/bin/idx4732.bin"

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

/* ---- the made-up renderer: what it has read ---- */

struct Thing
{
    int group;
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position place;
};
static struct Thing g_things[400000];
static bool g_known[400000]; /* groups */
static bool g_shown[400000];
static int g_groups;
static int g_begun;
static uint32_t g_begin;
static struct SceneCommands* g_commands;

/* It came with vertices: they are those of the model that came, in its place in the zone. */
static int g_baked;
static void
check_vertices(
    struct ModelInstance const* thing,
    struct ToriDraw_Position const* corner)
{
    static Es3Vertex mine[TRSPK_POSE_MAX_VERTICES];
    struct VertexMaker const* const maker = VertexMaker_GetByNumber(VERTICES_ES3);
    struct ToriDraw_Position place = thing->place;
    size_t const bytes = maker->measure_bytes(thing->model);

    CHECK((bytes > 0) == (thing->vertices != NULL));
    if( bytes == 0 )
        return;
    CHECK(bytes <= sizeof(mine));
    place.x -= corner->x;
    place.z -= corner->z;
    maker->make_vertices(thing->model, &place, mine);
    CHECK(memcmp(mine, thing->vertices, bytes) == 0);
    g_baked++;
}

static void
begin_group(
    SceneId group,
    struct ModelInstance const* things,
    int count)
{
    CHECK(!g_known[group]);
    g_known[group] = true;
    g_shown[group] = false;
    g_groups++;
    g_begun++;
    for( int i = 0; i < count; i++ )
        if( things[i].id )
            g_things[things[i].id] = (struct Thing){ group, things[i].model, things[i].place };
}

static void
read_commands(void)
{
    struct SceneCommand const* c;

    while( (c = SceneCommands_TakeNext(g_commands)) )
        if( c->kind == SCENE_RESET )
        {
            g_begin = c->u.reset.number;
            g_groups = 0;
            memset(g_known, 0, sizeof(g_known));
        }
        else if( c->kind == SCENE_ADD_GROUP )
            begin_group(c->id, c->u.group.instances, c->u.group.instance_count);
        else if( c->kind == SCENE_ADD_INSTANCE )
            g_things[c->id] =
                (struct Thing){ c->u.instance.group, c->u.instance.model, c->u.instance.place };
        else if( c->kind == SCENE_SHOW_GROUP )
            g_shown[c->id] = true;
        else if(
            (c->kind == SCENE_REMOVE_GROUP || c->kind == SCENE_RELEASE_GROUP) && g_known[c->id] )
        {
            g_known[c->id] = false;
            g_groups--;
        }
        else if( c->kind == SCENE_REMOVE )
            g_things[c->id].group = 0;
}

/* The number of what is drawn of a zone (WorldZoneHead.content), by its place in the world. */
struct Numbered
{
    int x;
    int z;
    uint64_t content;
};
static struct Numbered g_numbered[4096];
static int g_numbered_count;

static void
note_number(struct SceneUpload const* zone)
{
    CHECK(zone->content_hash);
    CHECK(g_numbered_count < 4096);
    g_numbered[g_numbered_count++] =
        (struct Numbered){ zone->corner.x >> 10, zone->corner.z >> 10, zone->content_hash };
}

/* It cuts no zone: all of it is one part, for which there is a buffer. */
static bool
do_upload(struct SceneUploadRequest const* part)
{
    struct SceneUpload* const what = part->upload;

    if( !what->id )
        return true;
    what->reset_number = g_begin;
    if( !what->is_group )
        return true;
    if( part->step == UPLOAD_PREPARE_CHUNKS )
    {
        begin_group(what->id, what->instances, what->instance_count);
        note_number(what);
        what->chunk_count = 1;
        what->chunks[0] = (struct SceneUploadChunk){ .kb = 1, .has_buffer = true };
        return true;
    }
    CHECK(part->step == UPLOAD_SEND_CHUNK);
    for( int i = 0; i < what->instance_count; i++ )
        if( what->instances[i].id )
            check_vertices(&what->instances[i], &what->corner);
    return true;
}

static CommandReader g_reads_commands = read_commands;
static UploadServer g_uploads = do_upload;
static struct GameHost g_host = { .now_us = now_us };

static struct Revision* g_revision; /* of all the games here */

/* ---- the game, with nobody to serve it ---- */

static int g_dies_in; /* 0: there is no thread; 1: it lives */
static int g_dead;

static struct GameCore*
game_open(void)
{
    struct GameConfig const config = { .revision = g_revision,
                                       .canvas_width = 765,
                                       .canvas_height = 503 };
    static struct GameConfig kept;
    struct GameCore* core;

    kept = config;
    g_groups = 0;
    g_host.features = (struct PlatformFeatures){
        .density_percent = 100,
        .renderer = { .needs_uploads = true, .vertex_maker = VERTICES_ES3 },
    };
    g_commands = SceneCommands_New();
    g_host.renderer_commands = g_commands;
    if( g_dies_in > 0 )
    {
        (void)ToriMem_Assets();
        g_host.worker = ToriPlatform_WorkerThread_New();
        CHECK(ToriPlatform_WorkerThread_Start(g_host.worker));
        g_host.features.worker =
            (struct WorkerFeatures){ .runs_sealed_tasks = true, .heap_mb = 128 };
    }
    core = GameCore_New(&kept, &g_host);
    while( core->starting )
    {
        run_frame(core, now_us(NULL), now_us(NULL) + 1000000);
    }
    return core;
}

static uint64_t g_longest_turn;

/* It is lost in the middle, for this scheduler for good. */
static void
kill_thread(struct GameCore* core)
{
    struct PlatformFeatures without = core->features;

    if( ToriPlatform_WorkerThread_State(g_host.worker) == PLATFORM_WORKER_DEAD )
        return;
    ToriPlatform_WorkerThread_Kill(g_host.worker);
    without.worker = (struct WorkerFeatures){ 0 };
    GameCore_SetFeatures(core, &without);
    g_dead++;
}

/* On which sides it is the last one of the map. */
static int
edges_at(
    int side,
    int x,
    int z)
{
    return (x == 0) | (x == side - 1) << 1 | (z == 0) << 2 | (z == side - 1) << 3;
}

/* A zone from the edge of the map before lacks what is behind it. */
static bool
ends_early(
    struct GameCore const* core,
    int x,
    int z)
{
    struct MapView const* const map = &core->map_loading.views[0];
    int const side = map->window.side;
    struct MapZone const* const zone =
        x < 0 || z < 0 || x >= side || z >= side ? NULL : &map->zones[x + z * side];

    return zone && zone->shown == MAP_ZONE_SHOWS_PREVIOUS_MAP &&
           (zone->edges & ~edges_at(side, x, z));
}

static int g_seam_pictures;
static uint64_t g_spare = 1000000; /* what a frame has for work after its picture */

/* In every picture: all of those are there or none, and while they are, no new zone is beside one.
 */
static void
watch_seams(struct GameCore const* core)
{
    static struct PainterMap const* map;
    static bool had[64 * 64];
    static int seams;
    struct PainterMap const* const drawn = core->painter_maps[0];
    bool const other = map != drawn;
    int left = 0;

    map = drawn;
    for( int i = 0; drawn && i < drawn->side * drawn->side; i++ )
    {
        int const x = i % drawn->side;
        int const z = i / drawn->side;

        if( other )
            had[i] = drawn->zones[i].group != 0;
        left += ends_early(core, x, z);
        for( int b = 0; b < 9 && !had[i] && drawn->zones[i].group; b++ )
            CHECK(!ends_early(core, x + b % 3 - 1, z + b / 3 - 1));
    }
    CHECK(other || left == 0 || left == seams);
    seams = left;
    g_seam_pictures += left > 0;
}

/* The player's switch, as his settings set it. */
static int g_switches_in;
static int g_switched_off;

static void
turn_switch(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;
    bool const off = RS_CS2Host_GetOption(
                         host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF) != 0;

    if( !off && !TaskWorkers_Busy(Background_Workers(core->background)) )
        return;
    RS_CS2Host_SetOption(
        host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF, off ? 0 : 1);
    run_step(core, now_us(NULL), now_us(NULL) + 1);
    if( !off )
        CHECK(!TaskWorkers_Busy(Background_Workers(core->background)));
    g_switched_off += !off;
}

/* Until no Task is left. */
static void
settle(struct GameCore* core)
{
    int frames = 0;

    do
    {
        uint64_t const began = now_us(NULL);

        if( g_dies_in > 1 && ++frames == g_dies_in )
            kill_thread(core);
        if( g_switches_in > 0 && ++frames % g_switches_in == 0 )
            turn_switch(core);
        /* No spare time before the picture: what is in GameCore_Step is on the main strand. */
        run_step(core, began, began + 1);
        if( now_us(NULL) - began > g_longest_turn )
            g_longest_turn = now_us(NULL) - began;
        end_frame(core, now_us(NULL) + g_spare);
        watch_seams(core);
    } while( GameCoreScheduler_CountTasks(core->scheduler) > 0 );
}

static void
want(
    struct GameCore* core,
    struct WorldAsk const* ask)
{
    struct WorldAsk mine = { 0 };

    WorldAsk_Again(&mine, ask);
    mine.view = WORLDVIEW_ROOT;
    GameCore_RequestMap(core, &mine);
}

/* ---- v3 ---- */

static struct GameHost const k_alone = { .now_us = now_us };

struct Rig
{
    struct GameCoreScheduler* scheduler;
    struct Background* background;
    struct Revision const* revision;
    struct CacheMounts mounts;
    struct CacheProvider* provider;
    struct Assets* assets;
    struct CacheLibrary* library;
    struct VarPManager varps;
    struct ToriDraw_Scene* builds_in;
};

struct Side
{
    struct ToriDraw_Scene* scene;
    struct World* world;
    struct WorldBuilder* builder;
    struct WorldWhole whole;
};

static void
rig_open(
    struct Rig* r,
    struct GameCore* core)
{
    memset(r, 0, sizeof(*r));
    VarPManager_Init(&r->varps);
    r->revision = core->revision;
    g_kinds_are_v3s = true;
    r->scheduler = GameCoreScheduler_New(GameHost_ForScheduler(&k_alone), false);
    r->background = Background_New(r->scheduler, NULL, false);
    g_kinds_are_v3s = false;
    r->provider = CacheMounts_OpenDat2BuildCache(&r->mounts);
    CacheProvider_SetProfile(r->provider, &r->revision->cache);
    CacheProvider_SetAssetQueue(r->provider, GameCoreScheduler_GetTaskQueue(r->scheduler));
    CacheProvider_SetTaskWorkers(r->provider, Background_Workers(r->background));
    r->assets = Assets_New(ToriRS_TaskQueue_Triggers(GameCoreScheduler_GetTaskQueue(r->scheduler)));
    Dat2BuildCache_AttachAssets((struct Dat2BuildCache*)r->provider, r->assets);
    AssetCache_RegisterLoaders(r->assets, r->provider);
    r->library = CacheLibrary_NewClient(
        r->provider, g_px, &r->builds_in, GameCoreScheduler_GetTaskQueue(r->scheduler));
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
    VarPManager_Free(&r->varps);
    GameCoreScheduler_Free(r->scheduler);
}

static void
side_open(
    struct Rig* r,
    struct Side* s,
    struct WorldAsk const* wanted,
    struct CacheProvider* mine)
{
    struct WorldAsk ask;

    memset(s, 0, sizeof(*s));
    /* v3 leaves out a loc whose model has no face, and v4 does not (region_build.c): with v4's word
     * for it v3 has it too. A height that is not the model's stops v3's builder. */
    ModelFacts_Merge(CacheProvider_ModelFacts(r->provider), *CacheProvider_ModelFacts(mine));
    s->scene =
        ToriDraw_SceneNew(TORIDRAW_SCENE_LAZY_TEXTURES, TORIDRAW_SCRATCH_BUFFER_VERYHIGH_16K);
    r->builds_in = s->scene;
    s->world = World_New();
    World_SetFeatures(s->world, &r->revision->features);
    s->builder = WorldBuilder_New(s->world, r->provider, s->scene, &r->varps);
    s->builder->lowmem = r->revision->lowmem;
    s->builder->loc_occluders_off = r->revision->features.loc_occluders_off;
    s->builder->ground_decor_blocks_inactive = r->revision->features.ground_decor_blocks_inactive;
    ask = WorldWhole_Ask(
        s->builder,
        wanted->squares,
        wanted->square_count,
        wanted->zone_x,
        wanted->zone_z,
        wanted->scene_size,
        wanted->kind == WORLD_BUILD_INSTANCE ? wanted->templates : NULL);
    GameCoreScheduler_StartTask(
        r->scheduler, CreateTask_WorldWhole(r->provider, s->builder, &ask, &s->whole));
    do
    {
        run_frame_alone(r->scheduler, r->background, now_us(NULL) + 1000000);
    } while( GameCoreScheduler_CountTasks(r->scheduler) > 0 );
    CHECK(s->world->load_complete);
}

static void
side_close(struct Side* s)
{
    WorldWhole_Clear(&s->whole, s->scene);
    WorldBuilder_Free(s->builder);
    World_Free(s->world);
    ToriDraw_SceneFree(s->scene);
}

/* ---- the same ---- */

struct Tally
{
    int models;
    int moving;  /* locs that play a sequence: no model of the zone */
    int nothing; /* v3 has none either */
    int better;  /* at the edge of this window, and made when what is behind it was there */
    int differ;
};

static size_t
bytes_of(
    struct ToriDraw_Model const* model,
    uint8_t* bytes,
    size_t cap)
{
    struct ToriDraw_WireOut out;

    ToriDraw_WireOutInto(&out, bytes, cap);
    ToriDraw_WireModelPut(&out, model);
    return out.at;
}

static bool
same_model(
    struct ToriDraw_Model const* a,
    struct ToriDraw_Model const* b)
{
    static uint8_t bytes[2][4 << 20];
    size_t const size = bytes_of(a, bytes[0], sizeof(bytes[0]));

    return bytes_of(b, bytes[1], sizeof(bytes[1])) == size && memcmp(bytes[0], bytes[1], size) == 0;
}

static bool
same_place(
    struct ToriDraw_Position const* a,
    struct ToriDraw_Position const* b)
{
    return a->x == b->x && a->y == b->y && a->z == b->z && a->yaw == b->yaw &&
           a->pitch == b->pitch && a->roll == b->roll;
}

/* v3's maker, which starts from nothing, has cut it off at the edge of the map. */
static bool
is_from_inside(
    struct MapView const* map,
    struct ToriDraw_Position const* at)
{
    int const side = map->window.side;
    int const x = (at->x >> 10) - map->window.base_x;
    int const z = (at->z >> 10) - map->window.base_z;

    return (edges_at(side, x, z) & ~map->zones[x + z * side].edges) != 0;
}

/* What the grid says: `mine` a SceneId, or a loc that is posed; `v3` an element of its scene. */
static void
compare_thing(
    struct GameCore* core,
    struct Side const* v3,
    int mine,
    int element,
    struct Tally* t,
    char const* what)
{
    struct ToriDraw_SceneElement const* const e = ToriDraw_SceneElementGet(v3->scene, element);
    struct WorldEntity_Scenery const* loc;
    struct EntityModel const* look;

    if( mine > 0 && (mine & WORLD_PAINTER_ENTITY) )
    {
        look = EntityModels_FindByNumber(&core->world->entity_models, mine & ~WORLD_PAINTER_ENTITY);
        loc = World_EntityPoolGet(&core->world->root->entities.scenery, look->pool_index);
        t->moving++;
        if( look->kind != ENTITY_MODEL_LOC || loc->element_id != look->entity ||
            look->sequence < 0 || !look->requested_asset ||
            look->yaw % 2048 != e->world_position.yaw % 2048 || look->y != e->world_position.y ||
            look->x != e->world_position.x || look->z != e->world_position.z )
        {
            t->differ++;
            printf(
                "     a moving %s: loc %d at %d,%d,%d yaw %d; v3 %d,%d,%d yaw %d kind %d\n",
                what,
                loc->loc_id,
                look->x,
                look->y,
                look->z,
                look->yaw,
                e->world_position.x,
                e->world_position.y,
                e->world_position.z,
                e->world_position.yaw,
                e->model.kind);
        }
        return;
    }
    if( mine <= 0 && e->model.kind == TORIDRAWMK_NONE )
    {
        t->nothing++;
        return;
    }
    t->models++;
    if( mine > 0 && g_things[mine].group && g_shown[g_things[mine].group] &&
        e->model.kind != TORIDRAWMK_NONE && same_place(&g_things[mine].place, &e->world_position) &&
        same_model(ToriDraw_ModelRead(g_things[mine].model), ToriDraw_ModelRead(e->model)) )
        return;
    if( is_from_inside(&core->map_loading.views[0], &e->world_position) )
    {
        t->better++;
        return;
    }
    if( t->differ++ < 5 )
        printf(
            "     %s at %d,%d: id %d, v3 has %s\n",
            what,
            e->world_position.x >> 7,
            e->world_position.z >> 7,
            mine,
            e->model.kind == TORIDRAWMK_NONE ? "none" : "one");
}

static int
drawn_of(struct PaintersElement const* e)
{
    return e->kind == PNTRELEM_SCENERY                                ? (int)e->_scenery.entity
           : e->kind == PNTRELEM_WALL_A || e->kind == PNTRELEM_WALL_B ? (int)e->_wall.entity
           : e->kind == PNTRELEM_WALL_DECOR                           ? (int)e->_wall_decor.entity
                                                                      : e->_ground_decor.entity;
}

/* All but what is drawn. */
static bool
same_element(
    struct PaintersElement a,
    struct PaintersElement b)
{
    if( a.kind != b.kind || a.sx != b.sx || a.sz != b.sz || a.source_level != b.source_level )
        return false;
    if( a.kind == PNTRELEM_SCENERY )
        return a._scenery.size_x == b._scenery.size_x && a._scenery.size_z == b._scenery.size_z &&
               a._scenery.model_height == b._scenery.model_height &&
               a._scenery.flags == b._scenery.flags;
    if( a.kind == PNTRELEM_WALL_A || a.kind == PNTRELEM_WALL_B )
        return a._wall.side == b._wall.side;
    if( a.kind == PNTRELEM_WALL_DECOR )
        return a._wall_decor._bf_side == b._wall_decor._bf_side &&
               a._wall_decor._bf_through_wall_flags == b._wall_decor._bf_through_wall_flags &&
               a._wall_decor.model_height == b._wall_decor.model_height;
    return a.kind == PNTRELEM_GROUND_DECOR;
}

/* What stands on a tile. A picture that was painted has put it in order. */
static uint64_t
chain_of(
    struct Painter const* p,
    int content)
{
    uint64_t sum = 0;

    for( int i = p->grid.contents[content].scenery_head; i >= 0; i = p->scenery_pool[i].next )
        sum += ((uint64_t)p->scenery_pool[i].element_idx << 8 | p->scenery_pool[i].span) *
                   0x9e3779b97f4a7c15ull >>
               7;
    return sum;
}

static void
compare_grids(
    struct Painter const* mine,
    struct Painter const* v3)
{
    struct SceneOccluders const* const a = mine->occluders;
    struct SceneOccluders const* const b = v3->occluders;

    CHECK(mine->grid.tile_count == v3->grid.tile_count);
    CHECK(mine->static_element_count == v3->static_element_count);
    CHECK(mine->grid.static_content_count == v3->grid.static_content_count);
    CHECK(mine->static_scenery_pool_count == v3->static_scenery_pool_count);
    CHECK(
        memcmp(
            mine->grid.cells,
            v3->grid.cells,
            (size_t)v3->grid.tile_count * sizeof(*v3->grid.cells)) == 0);
    CHECK(
        memcmp(
            mine->grid.contents,
            v3->grid.contents,
            (size_t)v3->grid.static_content_count * sizeof(*v3->grid.contents)) == 0);
    for( int i = 1; i < v3->grid.static_content_count; i++ )
        CHECK(chain_of(mine, i) == chain_of(v3, i));
    for( int i = 0; i < v3->static_element_count; i++ )
        CHECK(same_element(mine->elements[i], v3->elements[i]));
    CHECK(a && b);
    for( int level = 0; level < 4; level++ )
    {
        CHECK(a->level_occluder_count[level] == b->level_occluder_count[level]);
        /* What is behind it is written for each picture. */
        for( int i = 0; i < b->level_occluder_count[level]; i++ )
            CHECK(
                memcmp(
                    &a->level_occluders[level][i],
                    &b->level_occluders[level][i],
                    offsetof(struct SceneOccluder, hides)) == 0);
    }
}

/* The map that is in, with v3's. */
static struct Tally
compare(
    struct GameCore* core,
    struct Rig* r,
    struct WorldAsk const* ask)
{
    struct World const* const world = core->world->root;
    struct Painter const* const grid = core->painter_maps[WORLDVIEW_ROOT]->grid;
    int32_t const* const ground = core->painter_maps[WORLDVIEW_ROOT]->ground;
    struct Tally t = { 0 };
    struct Side v3;
    int const size = world->_scene_size;

    side_open(r, &v3, ask, Configs_Provider(core->configs));
    CHECK(v3.world->_scene_size == size);
    CHECK(
        v3.world->_base_tile_x == world->_base_tile_x &&
        v3.world->_base_tile_z == world->_base_tile_z);
    compare_grids(grid, v3.builder->paint->painter);
    CHECK(
        memcmp(
            v3.world->obj_raise,
            world->obj_raise,
            (size_t)(size * size) * 4 * sizeof(*world->obj_raise)) == 0);
    for( int i = 0; i < grid->static_element_count; i++ )
        compare_thing(
            core,
            &v3,
            drawn_of(&grid->elements[i]),
            drawn_of(&v3.builder->paint->painter->elements[i]),
            &t,
            "loc");
    for( int i = 0; i < size * size * WORLD_MAP_TERRAIN_LEVELS; i++ )
    {
        CHECK((ground[i] < 0) == (v3.world->terrain_element[i] < 0));
        if( ground[i] >= 0 )
            compare_thing(core, &v3, ground[i], v3.world->terrain_element[i], &t, "ground");
    }
    side_close(&v3);
    return t;
}

/* ---- places ---- */

struct Place
{
    char const* name;
    int x; /* the middle, in tiles of the world */
    int z;
};

static struct Place const k_places[] = {
    { "lumbridge",         3222, 3218 },
    { "varrock",           3212, 3424 },
    { "falador",           2965, 3380 },
    { "ardougne",          2640, 3300 },
    { "edgeville_dungeon", 3097, 9890 },
    { "taverley_dungeon",  2884, 9800 },
    { "camelot",           2757, 3490 },
    { "karamja_bridges",   2870, 2950 },
    { "canifis",           3494, 3483 },
    { "burthorpe",         2900, 3550 },
    { "god_wars",          2900, 5310 },
    { "prifddinas",        3263, 6080 },
    { "port_sarim_ships",  3040, 3200 },
    { "al_kharid",         3293, 3180 },
};
#define PLACES (int)(sizeof(k_places) / sizeof(*k_places))

static struct WorldAsk
ask_for(
    int x,
    int z)
{
    struct WorldAsk ask = { 0 };
    int squares[32];
    int count = 0;

    for( int map_x = (x - SIDE / 2) >> 6; map_x <= (x + SIDE / 2) >> 6; map_x++ )
        for( int map_z = (z - SIDE / 2) >> 6; map_z <= (z + SIDE / 2) >> 6; map_z++ )
        {
            squares[count++] = map_x;
            squares[count++] = map_z;
        }
    WorldAsk_Centre(&ask, x >> 3, z >> 3, SIDE, squares, count / 2, NULL);
    return ask;
}

static void
say(
    char const* name,
    struct Tally const* t,
    uint64_t us,
    int made,
    double megabytes)
{
    printf(
        "%s %-24s %6d models the same, %4d better, %3d without one, %3d locs move; %3d zones made "
        "in %5.1f ms, "
        "longest GameCore_Step %.2f ms, %.1f MB\n",
        t->differ ? "FAIL" : "ok  ",
        name,
        t->models - t->differ - t->better,
        t->better,
        t->nothing,
        t->moving,
        made,
        (double)us / 1000.0,
        (double)g_longest_turn / 1000.0,
        megabytes);
    CHECK(t->differ == 0);
}

/* The window is brought in, and compared. */
static void
try_window(
    struct GameCore* core,
    struct Rig* r,
    char const* name,
    struct WorldAsk const* ask)
{
    uint64_t const began = now_us(NULL);
    uint64_t took;
    struct Tally t;

    g_longest_turn = 0;
    g_begun = 0;
    g_numbered_count = 0;
    want(core, ask);
    settle(core);
    took = now_us(NULL) - began;
    t = compare(core, r, ask);
    for( int i = 0; i < core->painter_maps[0]->side * core->painter_maps[0]->side; i++ )
        CHECK(
            core->painter_maps[0]->zones[i].group &&
            core->map_loading.views[0].zones[i].shown == MAP_ZONE_SHOWN);
    read_commands();
    /* Those of the map before are gone. And there is the group of what moves. */
    CHECK(g_groups == core->painter_maps[0]->side * core->painter_maps[0]->side + 1);
    say(name, &t, took, g_begun, (double)ToriMem_LiveTotal() / (1024.0 * 1024.0));
}

/* ---- the same zone, made again ---- */

/* From nothing: what the map before had of it is far away. Those zones that were made more than
 * once on the way are at the edge first: the last one counts. */
static int
number_zones(
    struct GameCore* core,
    struct WorldAsk const* ask,
    struct Numbered out[SIDE / 8 * (SIDE / 8)])
{
    struct WorldAsk const far = ask_for(3494, 3483);
    int count = 0;

    g_numbered_count = 0;
    want(core, &far);
    settle(core);
    g_numbered_count = 0;
    want(core, ask);
    settle(core);
    for( int i = 0; i < g_numbered_count; i++ )
    {
        int at = 0;

        while( at < count && (out[at].x != g_numbered[i].x || out[at].z != g_numbered[i].z) )
            at++;
        CHECK(at < SIDE / 8 * (SIDE / 8));
        out[at] = g_numbered[i];
        count += at == count;
    }
    return count;
}

/* It has the same number, whatever was made before it, and by whichever thread: so a renderer that
 * holds it knows it again. */
static void
test_same_number(struct GameCore* core)
{
    enum
    {
        ROUNDS = 6
    };
    static struct Numbered first[SIDE / 8 * (SIDE / 8)];
    static struct Numbered now[SIDE / 8 * (SIDE / 8)];
    struct WorldAsk const ask = ask_for(3280, 3400); /* the east of Varrock */
    struct WorldAsk const near = ask_for(3280 + 8, 3400);
    int const count = number_zones(core, &ask, first);
    int other = 0;

    CHECK(count == SIDE / 8 * (SIDE / 8));
    for( int round = 1; round < ROUNDS; round++ )
    {
        /* What the builder has in its stores is another thing each time. */
        want(core, round % 2 ? &near : &ask);
        settle(core);
        /* And in the end it is made here. */
        if( g_dies_in == 1 && round == ROUNDS / 2 )
            turn_switch(core);
        CHECK(number_zones(core, &ask, now) == count);
        for( int i = 0; i < count; i++ )
            for( int k = 0; k < count; k++ )
                other += first[i].x == now[k].x && first[i].z == now[k].z &&
                         first[i].content != now[k].content;
    }
    if( g_dies_in == 1 )
        turn_switch(core);
    printf(
        "%s %d zones made %d times%s: %d have another number\n",
        other ? "FAIL" : "ok  ",
        count,
        ROUNDS,
        g_dies_in == 1 ? ", on either thread" : "",
        other);
    CHECK(other == 0);
}

/* ---- a loc that is changed ---- */

/* The drawn thing of the loc's place in the grid; 0: none stands there. */
static int
in_grid(
    struct GameCore const* core,
    int at)
{
    int const element = core->painter_maps[0]->loc_elements[at];

    return element < 0 ? 0 : drawn_of(&core->painter_maps[0]->grid->elements[element]);
}

/* Every fourth loc of the map with a model goes, or is another one, which goes again. What is drawn
 * of the map's own stays until the other one's body is there. */
static void
test_changes(struct GameCore* core)
{
    static char const none[5][32] = { { 0 } };
    struct World* const world = core->world->root;
    struct World_EntityPool const* const locs = &world->entities.scenery;
    int const count = core->painter_maps[0]->loc_count;
    int changed = 0;
    int waited = 0;

    for( int i = 0; i < count; i += 4 )
    {
        struct WorldEntity_Scenery const* const loc = World_EntityPoolAt(locs, i);
        struct GameWorldTile at = { .level = 0 };
        int const was = in_grid(core, i);
        int x;
        int z;
        int shape;

        if( !World_EntityPoolIsActive(locs, i) || loc->runtime_spawn || was <= 0 ||
            loc->grid_position.level != 0 ||
            World_LocCacheLevel(world, loc->grid_position.x, loc->grid_position.z, 0) != 0 )
            continue;
        x = loc->grid_position.x;
        z = loc->grid_position.z;
        shape = loc->shape;
        at.x = world->_base_tile_x + x;
        at.z = world->_base_tile_z + z;
        GameCore_PlaceLoc(
            core, at, changed % 2 ? loc->loc_id : -1, shape, (loc->angle + 1) & 3, 0x1f, none);
        if( changed % 2 )
        {
            int const slot = World_SceneryFindAt(world, x, z, 0, shape);
            struct WorldEntity_Scenery const* const now = World_EntityPoolGet(locs, slot);

            CHECK(now->runtime_spawn);
            GameCore_RemoveReplacedLocs(core);
            if( !(was & WORLD_PAINTER_ENTITY) && in_grid(core, i) == was )
                waited++;
            else
                CHECK(
                    (was & WORLD_PAINTER_ENTITY) ||
                    Scene_GetAsset(
                        core->scene,
                        EntityModels_FindModel(&core->world->entity_models, now->element_id)
                            ->requested_asset) ||
                    !EntityModels_FindModel(&core->world->entity_models, now->element_id)
                         ->requested_asset);
        }
        else
            CHECK(in_grid(core, i) == 0);
        changed++;
    }
    settle(core);
    GameCore_RemoveReplacedLocs(core); /* the last bodies came after the last picture */
    CHECK(!GameWorld_GetPendingLoc(core->world, 0));
    CHECK(waited > 0);
    /* Each has its look, or has none to be seen. */
    for( int i = World_EntityPoolHead(locs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(locs, i) )
    {
        struct WorldEntity_Scenery const* const loc = World_EntityPoolGet(locs, i);

        if( loc->runtime_spawn )
            CHECK(EntityModels_FindModel(&core->world->entity_models, loc->element_id));
        else
            CHECK(in_grid(core, i) != 0);
    }
    printf(
        "ok   %d locs changed, %d of them drawn as they were until the new one was there\n",
        changed,
        waited);
}

/* ---- a loc that a packet has play something ---- */

/* One of the map in use whose type plays something by itself, or not, in a zone that is shown, or
 * not. -1: there is none. */
static int
find_loc(
    struct GameCore* core,
    bool moves,
    bool shown,
    int from_x) /* and not west of this tile */
{
    struct World* const world = core->world->root;
    struct World_EntityPool const* const locs = &world->entities.scenery;

    for( int i = 0; i < core->painter_maps[0]->loc_count; i++ )
    {
        struct WorldEntity_Scenery const* const loc = World_EntityPoolAt(locs, i);
        int const x = loc->grid_position.x;
        int const z = loc->grid_position.z;
        struct ToriRS_Location type;

        if( !World_EntityPoolIsActive(locs, i) || core->painter_maps[0]->loc_elements[i] < 0 ||
            loc->grid_position.level != 0 || x < from_x ||
            World_LocCacheLevel(world, x, z, 0) != 0 ||
            World_SceneryFindAt(world, x, z, 0, loc->shape) != i ||
            loc->shape != RSCACHE_LOC_SHAPE_SCENERY )
            continue;
        (void)GameCore_GetShownLocType(core, loc->loc_id, loc->shown_loc_id, &type);
        if( (type.seq_id >= 0) == moves && (moves || !shown || in_grid(core, i) > 0) &&
            MapLoading_IsZoneShown(
                &core->map_loading, 0, (x >> 3) + (z >> 3) * core->painter_maps[0]->side) == shown )
            return i;
    }
    return -1;
}

struct Played
{
    struct GameWorldTile at;
    int shape;
    uint64_t since;
};

static struct Played
have_play(
    struct GameCore* core,
    int loc,
    int sequence)
{
    struct World const* const world = core->world->root;
    struct WorldEntity_Scenery const* const it = World_EntityPoolAt(&world->entities.scenery, loc);
    struct Played const played = {
        .at = { .x = world->_base_tile_x + it->grid_position.x,
               .z = world->_base_tile_z + it->grid_position.z },
        .shape = it->shape,
        .since = core->world->cycle,
    };

    CHECK(loc >= 0);
    GameCore_AnimateLoc(core, played.at, played.shape, sequence, 0);
    return played;
}

/* It plays that since then, and that is what is drawn of it. */
static void
check_plays(
    struct GameCore* core,
    struct Played const* played,
    int sequence)
{
    struct World* const world = core->world->root;
    int const loc = World_SceneryFindAt(
        world,
        played->at.x - world->_base_tile_x,
        played->at.z - world->_base_tile_z,
        0,
        played->shape);
    struct EntityModel const* look;

    CHECK(loc >= 0);
    GameCore_RemoveReplacedLocs(core);
    look = EntityModels_FindModel(
        &core->world->entity_models,
        ((struct WorldEntity_Scenery*)World_EntityPoolGet(&world->entities.scenery, loc))
            ->element_id);
    CHECK(look);
    CHECK(look->sequence == sequence);
    CHECK(look->sequence_start == played->since);
    CHECK(in_grid(core, loc) == (look->number | WORLD_PAINTER_ENTITY));
}

/* The server says once that a loc plays something (LOC_ANIM). So it still does in the next map, if
 * that is on its way already; and so it does if its zone is not made yet when that is said. */
static void
test_played_locs(struct GameCore* core)
{
    struct WorldAsk ask = ask_for(k_places[1].x, k_places[1].z);
    struct Played played[2];
    int sequence;
    int loc;

    want(core, &ask);
    settle(core);
    loc = find_loc(core, true, true, 0);
    CHECK(loc >= 0);
    sequence = Configs_Loc(
                   core->configs,
                   ((struct WorldEntity_Scenery*)World_EntityPoolAt(
                        &core->world->root->entities.scenery, loc))
                       ->shown_loc_id)
                   ->seq_id;
    /* Another one than any of the two has. */
    sequence = sequence == 832 ? 833 : 832;
    ask = ask_for(k_places[1].x + 16, k_places[1].z);
    want(core, &ask);
    played[0] = have_play(core, find_loc(core, false, true, 40), sequence);
    played[1] = have_play(core, find_loc(core, true, true, 40), sequence);
    settle(core);
    check_plays(core, &played[0], sequence);
    check_plays(core, &played[1], sequence);
    ask = ask_for(k_places[0].x, k_places[0].z);
    want(core, &ask);
    while( GameWorld_GetRequestedMap(core->world, WORLDVIEW_ROOT) )
        run_frame(core, now_us(NULL), now_us(NULL) + 1);
    played[0] = have_play(core, find_loc(core, false, false, 0), sequence);
    played[1] = have_play(core, find_loc(core, true, false, 0), sequence);
    settle(core);
    check_plays(core, &played[0], sequence);
    check_plays(core, &played[1], sequence);
    printf(
        "ok   what a packet has a loc play goes on in the next map, and in a zone that is late\n");
}

/* The session ends: nothing of the map is left. */
static void
test_leaving(struct GameCore* core)
{
    intptr_t const held = ToriMem_LiveTotal();

    GameCore_ResetWorld(core);
    settle(core);
    CHECK(!core->painter_maps[0]);
    read_commands();
    CHECK(g_groups == 1); /* of what moves */
    printf(
        "ok   the world is left, and with it %.1f MB\n",
        (double)(held - ToriMem_LiveTotal()) / (1024.0 * 1024.0));
}

/* ---- as servers asked ---- */

struct Asked
{
    struct WorldAsk asks[64];
    int count;
};

#ifndef NO_PLATFORM
static void
note_asks(
    struct GameCore const* core,
    struct Asked* asked)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
    {
        struct WorldAsk const* const ask =
            GameWorld_HasMap(core->world, view) ? &core->world->view[view]->current_map : NULL;
        bool known = !ask || (view == 0 && ask->kind != WORLD_BUILD_INSTANCE);

        for( int i = 0; !known && i < asked->count; i++ )
            known = asked->asks[i].zone_x == ask->zone_x && asked->asks[i].zone_z == ask->zone_z &&
                    memcmp(asked->asks[i].templates, ask->templates, sizeof(ask->templates)) == 0;
        if( !known && asked->count < 64 )
            WorldAsk_Again(&asked->asks[asked->count++], ask);
    }
}

static int
count_zones(struct GameCore const* core)
{
    int zones = 0;

    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        for( int i = 0; core->painter_maps[view] &&
                        i < core->painter_maps[view]->side * core->painter_maps[view]->side;
             i++ )
        {
            CHECK(
                g_shown[core->painter_maps[view]->zones[i].group] &&
                core->map_loading.views[view].zones[i].shown == MAP_ZONE_SHOWN);
            zones++;
        }
    return zones;
}

static void
play(
    char const* path,
    struct Asked* asked)
{
    char* argv[] = { "zones",     "--manifest", MANIFEST, "--replay",
                     (char*)path, "--renderer", "null",   "--digest" };
    static struct PlatformConfig config;
    struct PlatformX* px;
    struct GameCore* core;
    struct GameHost host;
    intptr_t const bytes = ToriMem_Scene()->live_bytes;
    int zones = 0;

    g_groups = 0;
    CHECK(PlatformConfig_ReadCommandLine(&config, (int)(sizeof(argv) / sizeof(argv[0])), argv));
    px = PlatformX_Open(&config);
    CHECK(px);
    host = *PlatformX_GetHost(px);
    g_commands = SceneCommands_New();
    host.renderer_commands = g_commands;
    core = GameCore_New(&config.game, &host);
    while( PlatformX_IsRunning(px) )
    {
        uint64_t const began = PlatformX_CollectInput(
            px, GameCore_CommandBus(core), GameCore_GetNetwork(core), GameCore_GetCycle(core));

        run_frame(core, began, began + 20000);
        note_asks(core, asked);
        /* No Task that can go on is left at the end of a frame of this run. A map that was put in
         * in this one has its zones in the next. */
        if( !core->painter_maps[0] || GameCoreScheduler_CountTasks(core->scheduler) > 0 )
            continue;
        read_commands();
        zones = count_zones(core);
        CHECK(g_groups == zones + 1);
    }
    CHECK(zones > 0);
    free_game(core);
    SceneCommands_Free(g_commands);
    PlatformX_Close(px);
    PlatformConfig_Free(&config);
    CHECK(ToriMem_Scene()->live_bytes == bytes);
    printf(
        "ok   a recording to its end: in every frame all zones are up, at last %d, and every byte "
        "is given back\n",
        zones);
}

static void
play_all(struct Asked* asked)
{
    char const* const from = getenv("V4_RECORDINGS") ? getenv("V4_RECORDINGS") : RECORDINGS;
    char list[1024];
    char path[1200];

    snprintf(list, sizeof(list), "%s", from);
    for( char* file = strtok(list, ":"); file; file = strtok(NULL, ":") )
    {
        FILE* f;

        snprintf(
            path,
            sizeof(path),
            "%s%s%s",
            file[0] == '/' ? "" : getenv("HOME"),
            file[0] == '/' ? "" : "/",
            file);
        if( !(f = fopen(path, "rb")) )
        {
            printf("SKIPPED a recording that is not here\n");
            continue;
        }
        fclose(f);
        play(path, asked);
    }
}
#endif

extern char** environ;

/* Without V4_WORKER: all of them, side by side, in processes of their own. Fresh memory has rubbish
 * in it there, as it has on a phone. */
static int
run_all_ways(char* self)
{
    static struct
    {
        char const* worker;
        char const* switches;
        char const* name;
    } const ways[] = {
        { "0",  "0", "without the thread"                },
        { "1",  "0", "with it"                           },
        { "20", "0", "it dies on the way"                },
        { "1",  "7", "the player switches it off and on" },
    };
    enum
    {
        WAYS = sizeof(ways) / sizeof(ways[0])
    };
    pid_t running[WAYS];
    int wrong = 0;

    setenv("MallocPreScribble", "1", 1);
    for( int i = 0; i < WAYS; i++ )
    {
        char* const args[] = { self, NULL };

        setenv("V4_WORKER", ways[i].worker, 1);
        setenv("V4_SWITCH", ways[i].switches, 1);
        CHECK(posix_spawn(&running[i], self, NULL, NULL, args, environ) == 0);
    }
    for( int i = 0; i < WAYS; i++ )
    {
        int how = 0;

        CHECK(waitpid(running[i], &how, 0) == running[i]);
        printf("zones: %s: %s\n", ways[i].name, how == 0 ? "ok" : "FAILED");
        wrong += how != 0;
    }
    return wrong > 0;
}

int
main(
    int argc,
    char** argv)
{
    char const* const only = getenv("V4_ZONES");
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    struct GameCore* core;
    struct Rig rig;
    static struct Asked asked;
    char name[64];

    setvbuf(stdout, NULL, _IOLBF, 0);
    if( !getenv("V4_WORKER") )
        return run_all_ways(argv[0]);
    VertexMakers_InstallAll();
    g_dies_in = getenv("V4_WORKER") ? atoi(getenv("V4_WORKER")) : 0;
    g_switches_in = getenv("V4_SWITCH") ? atoi(getenv("V4_SWITCH")) : 0;
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("zones: SKIPPED, there is no cache.osrs243\n");
        return 0;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    g_host.v3_io = g_px;
    PlatformX_IO_InitDat2Disk(g_px, disk);
#ifndef NO_PLATFORM
    if( !only || !only[0] )
        play_all(&asked);
#endif
    g_revision = load_revision(MANIFEST);
    core = game_open();
    rig_open(&rig, core);
    for( int i = 0; i < PLACES; i++ )
    {
        struct WorldAsk ask = ask_for(k_places[i].x, k_places[i].z);

        if( only && only[0] && strcmp(only, k_places[i].name) != 0 )
            continue;
        try_window(core, &rig, k_places[i].name, &ask);
        ask = ask_for(k_places[i].x + 16, k_places[i].z - 8);
        snprintf(name, sizeof(name), "%s +2,-1", k_places[i].name);
        g_spare = 1000;
        try_window(core, &rig, name, &ask);
        g_spare = 1000000;
    }
    CHECK(g_seam_pictures > 0);
    printf(
        "ok   %d pictures with an old edge in them, and nothing new beside it\n", g_seam_pictures);
    test_same_number(core);
    test_changes(core);
    test_played_locs(core);
    test_leaving(core);
    for( int i = 0; i < asked.count; i++ )
    {
        snprintf(
            name,
            sizeof(name),
            "%s %d",
            asked.asks[i].kind == WORLD_BUILD_INSTANCE ? "instance" : "deck",
            i);
        try_window(core, &rig, name, &asked.asks[i]);
        WorldAsk_Clear(&asked.asks[i]);
    }
    rig_close(&rig);
    free_game(core);
    Revision_Free(g_revision);
    SceneCommands_Free(g_commands);
    ToriPlatform_WorkerThread_Free(g_host.worker);
    PlatformX_IO_Free(g_px);
    CHECK(g_dies_in <= 1 || g_dead > 0);
    CHECK(g_baked > 1000);
    CHECK(g_switches_in == 0 || g_switched_off > 2);
    printf("zones: ok\n");
    return 0;
}
