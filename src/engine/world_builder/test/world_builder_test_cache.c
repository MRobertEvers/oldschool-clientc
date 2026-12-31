#include "task/workers/task_workers.h"
#include "test_harness.h"
#include <assert.h>

#include "task/asyncio.h"
#include "engine/asset_cache_loaders.h"
#include "engine/cache_provider.h"
#include "engine/asset_requests.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_types.h"
#include "world/map/collision_map.h"
#include "world/map/heightmap.h"
#include "world/map/minimap.h"
#include "engine/world_builder/world_gather.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_wire_parts.h"
#include "painters/painters.h"
#include "painters/scene_occluders.h"
#include "platform/platform_x_io.h"
#include "task/task_runner.h"
#include "varp/varp_manager.h"
#include "world/world.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* MinGW's mkdir takes no mode argument — the same portability seam
 * editor_host_local.c and rs2012_material_bake.c already carry. */
#ifdef _WIN32
#include <direct.h>
#define test_mkdir(path) _mkdir(path)
#else
#define test_mkdir(path) mkdir(path, 0755)
#endif

#include <bmp.h>
#include <rscache.h>
#include <toridraw.h>
#include <toridraw_scene.h>
#include <toridraw_element_id.h>
#include <toridraw_shared_model.h>
#include <toridraw_alloc.h>
#include <toridraw_animation.h>

/* The current revision's cache, beside src/ where the target runs it. It
 * was an absolute path to cache.jan2026, which no checkout has and whose name
 * maps to no profile, so the test SKIPped everywhere and rotted unseen. */
#define DEFAULT_CACHE_DIR "../cache.osrs243"

#define MAP_X 50
#define MAP_Z 50

static const char*
profile_name_for_cache_dir(const char* cache_dir)
{
    const char* base = strrchr(cache_dir, '/');
    base = base ? base + 1 : cache_dir;

    if( strcmp(base, "cache.kronos") == 0 )
        return "kronos";
    /* Kronos-shaped locs (3rd/rscache/EXCEPTIONS.md D9); "osrs184" names the
     * stock build. */
    if( strcmp(base, "cache.osrs184") == 0 )
        return "kronos";
    if( strcmp(base, "cache.osrs230") == 0 )
        return "osrs230";
    if( strcmp(base, "cache.osrs239") == 0 )
        return "osrs239";
    if( strcmp(base, "cache.osrs242") == 0 )
        return "osrs242";
    if( strcmp(base, "cache.osrs243") == 0 )
        return "osrs243";
    if( strcmp(base, "cache.643") == 0 || strcmp(base, "cache.rs643") == 0 )
        return "643";
    return NULL;
}

#define FB_W 512
#define FB_H 384

/* -------- small sorted-array int set for uniqueness -------- */

struct IntSet
{
    int* items;
    int count;
    int cap;
};

static void
intset_init(struct IntSet* s)
{
    s->items = NULL;
    s->count = 0;
    s->cap = 0;
}

static void
intset_free(struct IntSet* s)
{
    free(s->items);
    s->items = NULL;
    s->count = 0;
    s->cap = 0;
}

/* Returns true if v was newly inserted. */
static bool
intset_add(
    struct IntSet* s,
    int v)
{
    int lo = 0;
    int hi = s->count;
    while( lo < hi )
    {
        int mid = (lo + hi) / 2;
        if( s->items[mid] < v )
            lo = mid + 1;
        else
            hi = mid;
    }
    if( lo < s->count && s->items[lo] == v )
        return false;

    if( s->count == s->cap )
    {
        s->cap = s->cap ? s->cap * 2 : 64;
        s->items = realloc(s->items, (size_t)s->cap * sizeof(int));
    }
    memmove(&s->items[lo + 1], &s->items[lo], (size_t)(s->count - lo) * sizeof(int));
    s->items[lo] = v;
    s->count++;
    return true;
}

/* -------- task runner -------- */

static void
run_task(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Pass* pass,
    struct PlatformX_IO* px,
    struct ToriRS_Task* task)
{
    /* The runner, not the bare queue: ToriRS_TaskQueue_Run steps only the
     * head, so a task that fans out children behind itself and waits on their
     * residency (a gather) would spin its wait budget without a child
     * ever running. TaskRunner_Step walks the whole queue and hands the reads
     * to the platform, which is what the client does per frame. BLOCKED is
     * the residency wait itself; stepping again is the next frame. */
    struct TaskRunner runner = {
        .queue = queue,
        .pass = pass,
        .px = px,
        /* The client's asset runner is parallel; serial steps the head only,
         * which is the same starvation one level up. */
        .parallel = 1,
    };
    enum TaskRunnerStat stat;

    assert(task);
    ToriRS_TaskQueue_Add(queue, task);
    do
    {
        stat = TaskRunner_Step(&runner);
    } while( stat != TASK_RUNNER_IDLE );
}

/* Everything the window is made of, into the provider. */
static void
bring_window(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Pass* pass,
    struct PlatformX_IO* px,
    struct CacheProvider* provider,
    int const* chunks,
    int count)
{
    struct WorldGatherOut out = { 0 };

    run_task(queue, pass, px, CreateTask_WorldGather(provider, chunks, count, &out));
    TEST_ASSERT(out.done, "the gather ended");
    WorldGatherOut_Reset(&out);
}

/* The window a build is of. */
struct WbWindow
{
    enum WorldBuildKind kind;
    int zone_x;
    int zone_z;
    int const* chunks;
    int count;
    int32_t const* zones;
};

struct WbRegion;

/* `window` whole into `live`, its zones in the order of their places; what `before` had
 * there goes, and it is freed (NULL: nothing was). */
static struct WbRegion*
wb_whole(
    struct WorldBuilder* live,
    struct CacheProvider* provider,
    struct WbWindow const* window,
    struct WbRegion* before);

static void
wb_whole_free(struct WbRegion* region);

/* -------- rendering -------- */

static int
count_nonzero(
    const int* pixels,
    int n)
{
    int nonzero = 0;
    for( int i = 0; i < n; i++ )
        if( (pixels[i] & 0x00FFFFFF) != 0 )
            nonzero++;
    return nonzero;
}

/* CacheProvider textures now include texels, but this test does not upload them
 * into ToriDraw_TextureMap. Strip face texture ids so soft-raster uses
 * flat/gouraud paths instead of asserting on a missing scene texture. */
static void
strip_scene_face_textures(struct ToriDraw_Scene* scene)
{
    int slot_count = ToriDraw_SceneElementSlotCount(scene);
    for( int element_id = 0; element_id < slot_count; element_id++ )
    {
        if( !ToriDraw_SceneElementIsLive(scene, element_id) )
            continue;
        struct ToriDraw_SceneElement* el = ToriDraw_SceneElementGet(scene, element_id);
        if( !el || !ToriDraw_ModelKindIsFull(el->model.kind) || !el->model.u.model.model )
            continue;
        struct ToriDraw_Model* model = el->model.u.model.model;
        if( !model->face_textures )
            continue;
        for( int f = 0; f < model->face_count; f++ )
            model->face_textures[f] = (faceint_t)-1;
    }
}

static int
render_scene(
    struct World* world,
    struct ToriDraw_Scene* scene,
    struct PaintersBuffer* pbuf,
    int* pixels,
    int cam_x,
    int cam_y,
    int cam_z,
    int pitch,
    int yaw,
    int* out_drawn)
{
    memset(pixels, 0, (size_t)FB_W * FB_H * sizeof(int));

    struct ToriDraw_Camera camera = {
        .projection_mode = TORIDRAW_PROJECTION_MODE_SCALE,
        .projection_scale = TORIDRAW_PROJECTION_SCALE_DEFAULT,
        .near_plane_z = 50,
        .pitch = pitch,
        .yaw = yaw,
        .roll = 0,
    };
    struct ToriDraw_ViewPort vp = {
        .width = FB_W,
        .height = FB_H,
        .stride = FB_W,
        .x_center = FB_W / 2,
        .y_center = FB_H / 2,
        .clip_left = 0,
        .clip_top = 0,
        .clip_right = FB_W,
        .clip_bottom = FB_H,
    };

    int drawn = 0;
    for( int i = 0; i < pbuf->command_count; i++ )
    {
        struct PaintersElementCommand* cmd = &pbuf->commands[i];
        int element_id = -1;

        if( cmd->_bf_kind == PNTR_CMD_ELEMENT )
        {
            element_id = painter_command_element_id(cmd);
        }
        else if( cmd->_bf_kind == PNTR_CMD_TERRAIN )
        {
            element_id = World_TerrainElementAt(
                world,
                (int)cmd->_terrain._bf_terrain_x,
                (int)cmd->_terrain._bf_terrain_z,
                (int)cmd->_terrain._bf_terrain_y);
        }

        if( element_id < 0 || !ToriDraw_SceneElementIsLive(scene, element_id) )
            continue;

        struct ToriDraw_SceneElement* el = ToriDraw_SceneElementGet(scene, element_id);
        if( !el || el->model.kind == TORIDRAWMK_NONE )
            continue;

        struct ToriDraw_Position rel = ToriDraw_SceneElementPlace(scene, el);
        rel.x -= cam_x;
        rel.y -= cam_y;
        rel.z -= cam_z;

        if( ToriDraw_RenderModel1Project(el->model, scene, &rel, &vp, &camera) !=
            TORIDRAW_CULL_VISIBLE )
            continue;
        if( ToriDraw_RenderModel2SortFaces(el->model, scene) <= 0 )
            continue;
        ToriDraw_RenderModel3Raster(scene, &vp, &camera, pixels, false);
        drawn++;
    }

    *out_drawn = drawn;
    return count_nonzero(pixels, FB_W * FB_H);
}

/* -------- config preload helpers -------- */

static void
collect_loc_models(
    struct ToriRS_Location* loc,
    struct IntSet* models)
{
    assert(loc);

    if( !loc->shapes )
    {
        int count = loc->lengths ? loc->lengths[0] : 0;
        for( int j = 0; j < count && loc->models && loc->models[0]; j++ )
            intset_add(models, loc->models[0][j]);
        return;
    }

    for( int i = 0; i < loc->shapes_and_model_count; i++ )
    {
        int count = loc->lengths ? loc->lengths[i] : 0;
        for( int j = 0; j < count && loc->models && loc->models[i]; j++ )
            intset_add(models, loc->models[i][j]);
    }
}

void
test_world_builder_cache_render(void)
{
    struct WbRegion* whole = NULL;
    const char* cache_dir = getenv("CACHE_DIR");
    if( !cache_dir )
        cache_dir = DEFAULT_CACHE_DIR;

    struct stat st;
    if( stat(cache_dir, &st) != 0 || !S_ISDIR(st.st_mode) )
    {
        printf("SKIP: cache dir not found: %s\n", cache_dir);
        return;
    }

    struct ToriRS_Pass* pass = ToriRS_Pass_New();
    struct ToriRS_TaskQueue* queue = ToriRS_TaskQueue_New();
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider = dat2_buildcache_as_provider(bc);
    CacheProvider_SetAssetQueue(provider, queue);
    struct TaskWorkers* const task_workers = TaskWorkers_New(queue, queue, NULL);
    CacheProvider_SetTaskWorkers(provider, task_workers);
    /* Every load goes through an assets table, as the client's does. */
    /* An assets table, attached to the build cache as App_AssetsInit does
     * (the map loads await their reference tables through it). */
    struct Assets* assets = Assets_New(ToriRS_TaskQueue_Triggers(queue));
    Dat2BuildCache_AttachAssets(bc, assets);
    AssetCache_RegisterLoaders(assets, provider);
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewFromDirectory(cache_dir);
    if( !disk )
    {
        printf("SKIP: could not open dat2 disk cache at %s\n", cache_dir);
        ToriRS_TaskQueue_Free(queue);
        TaskWorkers_Free(task_workers);
        ToriRS_Pass_Free(pass);
        dat2_buildcache_free(bc);
        Assets_Free(assets);
        return;
    }

    struct RSCache profile;
    const char* profile_name = profile_name_for_cache_dir(cache_dir);
    if( !profile_name || !RSCache_ProfileByName(profile_name, &profile) )
    {
        printf(
            "SKIP: cache dir %s has no labelled profile (set CACHE_DIR to cache.osrs230, etc.)\n",
            cache_dir);
        RSCache_Dat2DiskFree(disk);
        ToriRS_TaskQueue_Free(queue);
        TaskWorkers_Free(task_workers);
        ToriRS_Pass_Free(pass);
        dat2_buildcache_free(bc);
        Assets_Free(assets);
        return;
    }
    RSCache_Dat2DiskSetProfile(disk, &profile);
    /* The disk gets the profile, but the provider needs it too:
     * CacheProvider_Profile asserts the identity is stated, and the config
     * decoders go through it. Without this the test aborts on its first loc
     * decode — invisible while the cache dir is absent and the test skips. */
    CacheProvider_SetProfile(provider, &profile);

    if( RSCache_MapLocsEncrypted(&profile) )
    {
        char xtea_path[1024];
        snprintf(xtea_path, sizeof(xtea_path), "%s/xteas.json", cache_dir);
        int xtea_n = RSCache_XteaConfigLoadKeys(xtea_path);
        if( xtea_n <= 0 )
            printf("warning: no xtea keys loaded from %s\n", xtea_path);
        else
            printf("loaded %d xtea keys\n", xtea_n);
    }

    struct PlatformX_IO* px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(px, disk);

    ToriDraw_Init();
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    struct World* world = World_New();
    struct VarPManager varp;
    VarPManager_Init(&varp);
    struct WorldBuilder* builder = WorldBuilder_New(world, provider, scene, &varp);

    int map_id = CacheProvider_MapId(MAP_X, MAP_Z);

    /* --- load the map square (terrain + scenery) --- */
    run_task(queue, pass, px, CreateTask_MapTerrainLoad(provider, MAP_X, MAP_Z));
    run_task(queue, pass, px, CreateTask_MapSceneryLoad(provider, MAP_X, MAP_Z));

    TEST_ASSERT(CacheProvider_MapTerrainHas(provider, map_id), "map terrain loaded");
    TEST_ASSERT(CacheProvider_MapSceneryHas(provider, map_id), "map scenery loaded");

    if( !CacheProvider_MapTerrainHas(provider, map_id) ||
        !CacheProvider_MapSceneryHas(provider, map_id) )
    {
        printf("map %d,%d not available (xtea/missing); aborting cache test cleanly\n", MAP_X, MAP_Z);
        goto cleanup;
    }

    /* --- preload terrain configs (underlays / overlays / textures) --- */
    struct IntSet underlays;
    struct IntSet overlays;
    struct IntSet textures;
    struct IntSet locs;
    struct IntSet models;
    intset_init(&underlays);
    intset_init(&overlays);
    intset_init(&textures);
    intset_init(&locs);
    intset_init(&models);

    struct ToriRS_MapTerrain* terrain = CacheProvider_MapTerrainGet(provider, map_id);
    if( terrain )
    {
        for( int level = 0; level < TORIRS_MAP_TERRAIN_LEVELS; level++ )
        {
            const struct ToriRS_MapTerrainLevel* stored = terrain->levels[level];
            if( !stored )
                continue;
            for( int i = 0; i < stored->tile_count; i++ )
            {
                const struct ToriRS_MapTile* t = &stored->tiles[i];
                if( t->underlay_id > 0 )
                    intset_add(&underlays, t->underlay_id - 1);
                if( t->overlay_id > 0 )
                    intset_add(&overlays, t->overlay_id - 1);
            }
        }
    }

    for( int i = 0; i < underlays.count; i++ )
    {
        if( !CacheProvider_UnderlayHas(provider, underlays.items[i]) )
            run_task(queue, pass, px, CreateTask_UnderlayLoad(provider, underlays.items[i]));
    }
    for( int i = 0; i < overlays.count; i++ )
    {
        if( !CacheProvider_FlotypeHas(provider, overlays.items[i]) )
            run_task(queue, pass, px, CreateTask_FlotypeLoad(provider, overlays.items[i]));
    }
    /* textures referenced by loaded overlay flotypes */
    for( int i = 0; i < overlays.count; i++ )
    {
        struct ToriRS_Flotype* flo = CacheProvider_FlotypeGet(provider, overlays.items[i]);
        if( flo && flo->texture >= 0 )
            intset_add(&textures, flo->texture);
    }
    for( int i = 0; i < textures.count; i++ )
    {
        if( !CacheProvider_TextureHas(provider, textures.items[i]) )
            run_task(queue, pass, px, CreateTask_TextureLoad(provider, textures.items[i]));
    }

    /* --- preload scenery locs, then their models --- */
    struct ToriRS_MapLocs* map_locs = CacheProvider_MapSceneryGet(provider, map_id);
    if( map_locs )
    {
        for( int i = 0; i < map_locs->locs_count; i++ )
            intset_add(&locs, map_locs->locs[i].loc_id);
    }

    for( int i = 0; i < locs.count; i++ )
    {
        if( !CacheProvider_LocationHas(provider, locs.items[i]) )
            run_task(queue, pass, px, CreateTask_LocLoad(provider, locs.items[i]));
    }

    for( int i = 0; i < locs.count; i++ )
    {
        struct ToriRS_Location* loc = CacheProvider_LocationGet(provider, locs.items[i]);
        collect_loc_models(loc, &models);
    }

    for( int i = 0; i < models.count; i++ )
    {
        if( !CacheProvider_ModelHas(provider, models.items[i]) )
            run_task(queue, pass, px, CreateTask_ModelLoad(provider, models.items[i]));
    }

    printf(
        "preloaded: %d underlays, %d overlays, %d textures, %d locs, %d models\n",
        underlays.count,
        overlays.count,
        textures.count,
        locs.count,
        models.count);

    /* --- build the single chunk --- */
    {
        int chunks[] = { MAP_X, MAP_Z };
        struct WbWindow const window = { .kind = WORLD_BUILD_CHUNKLIST, .chunks = chunks, .count = 1 };
        whole = wb_whole(builder, provider, &window, NULL);
    }

    TEST_ASSERT(builder->paint->painter != NULL, "the build allocated a painter");
    TEST_ASSERT(
        World_TerrainCount(world) > 0 || world->entities.scenery.active_count > 0,
        "the build produced terrain or scenery elements");

    strip_scene_face_textures(scene);

    /* --- paint --- */
    struct PaintersBuffer* pbuf = painter_buffer_new();
    painter_set_camera_angles(builder->paint->painter, 128, 0);
    painter_set_level_mask(builder->paint->painter, 0xF);

    int cam_sx = world->_scene_size / 2;
    int cam_sz = world->_scene_size / 2;
    painter_paint_bucket(builder->paint->painter, pbuf, cam_sx, cam_sz, 0);
    TEST_ASSERT(pbuf->command_count > 0, "paint commands");

    /* --- raster: sweep a few camera setups, keep the best coverage --- */
    int* pixels = calloc((size_t)FB_W * FB_H, sizeof(int));

    int cam_x = cam_sx * 128 + 64;
    int cam_z = cam_sz * 128 + 64;
    int ground = 0;
    if( world->heightmap )
        ground = heightmap_get(world->heightmap, cam_sx, cam_sz, 0);

    const int pitches[] = { 128, 200, 256, 320, 384 };
    const int offsets[] = { 200, 400, 700, 1000, 1500 };

    int best_nonzero = 0;
    int best_drawn = 0;
    int best_pitch = pitches[0];
    int best_off = offsets[0];

    for( size_t pi = 0; pi < sizeof(pitches) / sizeof(pitches[0]); pi++ )
    {
        for( size_t oi = 0; oi < sizeof(offsets) / sizeof(offsets[0]); oi++ )
        {
            int cam_y = ground - offsets[oi];
            int drawn = 0;
            int nonzero = render_scene(
                world, scene, pbuf, pixels, cam_x, cam_y, cam_z, pitches[pi], 0, &drawn);
            if( nonzero > best_nonzero )
            {
                best_nonzero = nonzero;
                best_drawn = drawn;
                best_pitch = pitches[pi];
                best_off = offsets[oi];
            }
        }
    }

    /* final render with the best setup so the BMP matches the asserted coverage */
    int final_drawn = 0;
    int final_nonzero = render_scene(
        world, scene, pbuf, pixels, cam_x, ground - best_off, cam_z, best_pitch, 0, &final_drawn);

    TEST_ASSERT(final_drawn > 0 || final_nonzero > 100, "rendered something");
    TEST_ASSERT(final_nonzero > 100, "framebuffer not empty");

    test_mkdir("build");
    bmp_write_file("build/world_builder_cache_render.bmp", pixels, FB_W, FB_H);
    printf(
        "wrote build/world_builder_cache_render.bmp (%d cmds, %d drawn, %d px; pitch=%d off=%d)\n",
        pbuf->command_count,
        final_drawn,
        final_nonzero,
        best_pitch,
        best_off);
    (void)best_nonzero;
    (void)best_drawn;

    /* --- runtime loc change (zone LOC_DEL / LOC_ADD_CHANGE) regression ---
     * Pick a blocking straight wall from the built scene, delete it, and
     * re-add it: the pool entry and the collision flags on its tile must
     * round-trip exactly, and the respawn must be flagged for the per-frame
     * painter pass (runtime_spawn). Exercises WorldBuilder_ApplyLocChange
     * outside a build (transient maps freed, painter static set baked). */
    {
        struct World_EntityPool* spool = &world->entities.scenery;
        struct WorldEntity_Scenery wall = { 0 };
        int wall_found = 0;
        for( int i = World_EntityPoolHead(spool); i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(spool, i) )
        {
            struct WorldEntity_Scenery* sc = World_EntityPoolGet(spool, i);
            if( !sc || sc->grid_position.level != 0 )
                continue;
            if( sc->shape != RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE )
                continue;
            struct ToriRS_Location* cfg = CacheProvider_LocationGet(provider, sc->loc_id);
            /* map_scene_id == -1: mapscene walls draw a sprite, not a minimap
             * line, so they would skip the minimap round-trip asserted below. */
            if( cfg && cfg->blocks_walk && cfg->map_scene_id == -1 )
            {
                wall = *sc;
                wall_found = 1;
                break;
            }
        }
        if( wall_found )
        {
            struct CollisionMap* cmap = world->collision_maps[0];
            int wx = wall.grid_position.x;
            int wz = wall.grid_position.z;
            int tile_idx = collision_map_index_at(cmap, wx, wz);
            int flags_with = cmap->flags[tile_idx];
            int mm_with = world->minimap ? minimap_tile_wall(world->minimap, wx, wz, 0) : 0;
            unsigned mm_seq = world->minimap_seq;

            WorldBuilder_ApplyLocChange(builder, wx, wz, 0, -1, wall.shape, wall.angle);
            TEST_ASSERT(
                World_SceneryFindAt(world, wx, wz, 0, wall.shape) < 0,
                "LOC_DEL removed the wall pool entry");
            TEST_ASSERT(
                cmap->flags[tile_idx] != flags_with, "LOC_DEL cleared the wall collision");
            if( world->minimap )
            {
                TEST_ASSERT(
                    minimap_tile_wall(world->minimap, wx, wz, 0) != mm_with,
                    "LOC_DEL cleared the minimap wall line");
                TEST_ASSERT(
                    world->minimap_seq != mm_seq, "LOC_DEL bumped minimap_seq (rebake)");
            }

            WorldBuilder_ApplyLocChange(builder, wx, wz, 0, wall.loc_id, wall.shape, wall.angle);
            int re_idx = World_SceneryFindAt(world, wx, wz, 0, wall.shape);
            TEST_ASSERT(re_idx >= 0, "LOC_ADD_CHANGE re-spawned the wall");
            TEST_ASSERT(
                cmap->flags[tile_idx] == flags_with,
                "LOC_ADD_CHANGE restored the collision flags exactly");
            if( world->minimap )
                TEST_ASSERT(
                    minimap_tile_wall(world->minimap, wx, wz, 0) == mm_with,
                    "LOC_ADD_CHANGE restored the minimap wall line");
            {
                struct WorldEntity_Scenery* re = World_EntityPoolGet(spool, re_idx);
                TEST_ASSERT(re && re->runtime_spawn, "respawned loc flagged runtime_spawn");
                TEST_ASSERT(re && re->angle == wall.angle, "respawned loc kept the map angle");
                /* Wallside recorded for the per-frame painter re-registration:
                 * a straight wall re-adds as WALL_A on its build wallside, not
                 * as centre scenery. */
                TEST_ASSERT(
                    re && re->painter_wall_ab == WALL_A,
                    "respawned wall recorded painter WALL_A");

                /* The runtime spawn must be LIT: the sharelight accumulator is
                 * build-only, so scenery_register_sharelight lights the model
                 * synchronously — unlit face_colors_a stay all-zero (black). */
                if( re )
                {
                    struct ToriDraw_SceneElement* el =
                        ToriDraw_SceneElementGet(scene, re->element_id);
                    int lit = 0;
                    TEST_ASSERT(
                        el && ToriDraw_ModelKindIsFull(el->model.kind) && el->model.u.model.model,
                        "respawned loc has a scene model");
                    if( el && ToriDraw_ModelKindIsFull(el->model.kind) && el->model.u.model.model )
                    {
                        struct ToriDraw_Model* dm = el->model.u.model.model;
                        for( int f = 0; f < dm->face_count && !lit; f++ )
                            if( dm->face_colors_a && dm->face_colors_a[f] != 0 )
                                lit = 1;
                    }
                    TEST_ASSERT(lit, "respawned loc model is lit (face colours non-zero)");
                }
            }
        }
        else
            printf("no blocking straight wall on level 0; loc-change test skipped\n");
    }

    /* --- a runtime spawn of a lent placement lights colours of its own ---
     * A loc contoured or lit from a neighbour is placed as a clone of its face
     * set, and a clone's colours start as the set's template block. A runtime
     * LOC_ADD_CHANGE spawn lit that block in place: the template every later
     * clone starts from took this placement's lighting, and two spawns of the
     * loc drew with whichever was lit last. Delete and re-add such a loc: the
     * respawn's colours are interned (a block of their own or an identical
     * one), and the template reads as it did before. */
    {
        struct World_EntityPool* spool = &world->entities.scenery;
        struct ToriDraw_SharedFacesStore* faces = ToriDraw_SceneSharedFaces(scene);
        struct WorldEntity_Scenery loc = { 0 };
        int64_t key = 0;
        int found = 0;

        for( int i = World_EntityPoolHead(spool); i != WORLD_ENTITY_NIL && !found;
             i = World_EntityPoolNext(spool, i) )
        {
            struct WorldEntity_Scenery* sc = World_EntityPoolGet(spool, i);
            struct ToriDraw_SceneElement* el;
            struct ToriDraw_ModelHandle probe;

            if( !sc || sc->runtime_spawn )
                continue;
            el = ToriDraw_SceneElementGet(scene, sc->element_id);
            if( !el || el->model.kind != TORIDRAWMK_MODEL_LENT_FACES ||
                !ToriDraw_ModelIsLightable(&el->model.u.lent->base) )
                continue;
            key = ToriDraw_ModelLentFacesKey(el->model.u.lent);
            probe = ToriDraw_SharedFacesStoreClone(faces, key, false);
            if( probe.kind == TORIDRAWMK_NONE )
                continue;
            ToriDraw_ModelHandleFree(probe);
            loc = *sc;
            found = 1;
        }
        if( found )
        {
            struct ToriDraw_ModelHandle before = ToriDraw_SharedFacesStoreClone(faces, key, false);
            struct ToriDraw_ModelHandle after;
            int const fc = before.u.lent->base.face_count;
            hsl16_t* template_a = malloc((size_t)fc * sizeof(hsl16_t));
            int re_idx;

            assert(template_a);
            memcpy(template_a, before.u.lent->base.face_colors_a, (size_t)fc * sizeof(hsl16_t));
            ToriDraw_ModelHandleFree(before);

            WorldBuilder_ApplyLocChange(
                builder, loc.grid_position.x, loc.grid_position.z, loc.grid_position.level, -1, loc.shape,
                loc.angle);
            WorldBuilder_ApplyLocChange(
                builder, loc.grid_position.x, loc.grid_position.z, loc.grid_position.level, loc.loc_id,
                loc.shape, loc.angle);
            re_idx = World_SceneryFindAt(world, loc.grid_position.x, loc.grid_position.z,
                loc.grid_position.level, loc.shape);
            TEST_ASSERT(re_idx >= 0, "the lent loc respawned");
            if( re_idx >= 0 )
            {
                struct WorldEntity_Scenery* re = World_EntityPoolGet(spool, re_idx);
                struct ToriDraw_SceneElement* el = ToriDraw_SceneElementGet(scene, re->element_id);

                TEST_ASSERT(el && el->model.kind == TORIDRAWMK_MODEL_LENT_FACES, "as a clone of its face set");
                if( el && el->model.kind == TORIDRAWMK_MODEL_LENT_FACES )
                {
                    after = ToriDraw_SharedFacesStoreClone(faces, key, false);
                    TEST_ASSERT(ToriDraw_LitColoursIsInterned(el->model), "the respawn's lit colours are interned");
                    TEST_ASSERT(after.kind != TORIDRAWMK_NONE &&
                                    el->model.u.lent->base.face_colors_a != after.u.lent->base.face_colors_a,
                        "and are not the template block a new clone reads");
                    TEST_ASSERT(after.kind != TORIDRAWMK_NONE &&
                                    memcmp(after.u.lent->base.face_colors_a, template_a,
                                        (size_t)fc * sizeof(hsl16_t)) == 0,
                        "the template's colours are as they were before the spawn");
                    if( after.kind != TORIDRAWMK_NONE )
                        ToriDraw_ModelHandleFree(after);
                }
            }
            free(template_a);
        }
        else
            printf("no lent placement with a template; runtime-spawn lighting test skipped\n");
    }

    free(pixels);
    painter_buffer_free(pbuf);

    intset_free(&underlays);
    intset_free(&overlays);
    intset_free(&textures);
    intset_free(&locs);
    intset_free(&models);

cleanup:
    wb_whole_free(whole);
    WorldBuilder_Free(builder);
    World_Free(world);
    /* ToriDraw_SceneFree pulls in ToriDraw_FontFree, which is not part of the current
     * toridraw build; the scene is reclaimed at process exit. */
    VarPManager_Free(&varp);
    PlatformX_IO_Free(px);
    RSCache_Dat2DiskFree(disk);
    ToriRS_TaskQueue_Free(queue);
    TaskWorkers_Free(task_workers);
    ToriRS_Pass_Free(pass);
    dat2_buildcache_free(bc);
    Assets_Free(assets);
}

/* ------------------------------------------------------------------ */
/* Rebuild stutter bench (WB_BENCH=1)                                  */
/* ------------------------------------------------------------------ */


#include <time.h>

/* What is allocated, by the client's own count (every allocation is in a group). Not the
 * system allocator's, which also counts what it keeps for the next one: 1,152 KB more or
 * less from run to run. */
static size_t
heap_in_use(void)
{
    return (size_t)ToriMem_LiveTotal();
}

static double
bench_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* FNV-1a over 64-bit words. */
static unsigned long long
wb_fold(
    unsigned long long h,
    unsigned long long v)
{
    return (h ^ v) * 1099511628211ull;
}

static unsigned long long
wb_fold_model(
    unsigned long long h,
    struct ToriDraw_Model const* dm)
{
    h = wb_fold(h, (unsigned long long)dm->vertex_count);
    h = wb_fold(h, (unsigned long long)dm->face_count);
    for( int v = 0; v < dm->vertex_count; v++ )
    {
        h = wb_fold(h, (unsigned long long)(uint32_t)dm->vertices_x[v]);
        h = wb_fold(h, (unsigned long long)(uint32_t)dm->vertices_y[v]);
        h = wb_fold(h, (unsigned long long)(uint32_t)dm->vertices_z[v]);
    }
    for( int f = 0; f < dm->face_count; f++ )
    {
        if( dm->face_colors_a )
            h = wb_fold(
                h,
                ((unsigned long long)(uint16_t)dm->face_colors_a[f] << 32) ^
                    ((unsigned long long)(uint16_t)dm->face_colors_b[f] << 16) ^
                    (unsigned long long)(uint16_t)dm->face_colors_c[f]);
        /* Absent words and all-zero ones draw the same. */
        h = wb_fold(h, (unsigned long long)(uint32_t)ToriDraw_FaceInfosTypeAt(dm->face_infos, f));
    }
    return h;
}

/* The bench's lighting checksum: every scenery model's lit face colours. */
static unsigned long long
wb_lighting_checksum(
    struct World* world,
    struct ToriDraw_Scene* scene)
{
    unsigned long long sum = 1469598103934665603ull;
    struct World_EntityPool* spool = &world->entities.scenery;
    for( int i = World_EntityPoolHead(spool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(spool, i) )
    {
        struct WorldEntity_Scenery* sc = World_EntityPoolGet(spool, i);
        if( !sc )
            continue;
        struct ToriDraw_SceneElement* el = ToriDraw_SceneElementGet(scene, sc->element_id);
        if( !el || !ToriDraw_ModelKindIsFull(el->model.kind) || !el->model.u.model.model )
            continue;
        struct ToriDraw_Model* dm = el->model.u.model.model;
        /* A record is at its element's index: the order says nothing. */
        unsigned long long one = 1469598103934665603ull;
        for( int f = 0; f < dm->face_count; f++ )
        {
            unsigned long long v =
                ((unsigned long long)(uint16_t)dm->face_colors_a[f] << 32) ^
                ((unsigned long long)(uint16_t)dm->face_colors_b[f] << 16) ^
                (unsigned long long)(uint16_t)dm->face_colors_c[f];
            v ^= (unsigned long long)ToriDraw_FaceInfosTypeAt(dm->face_infos, f) << 48;
            one = (one ^ v) * 1099511628211ull;
        }
        sum += one;
    }
    return sum;
}

/*
 * Everything a bake leaves behind that the game reads: the window, heights,
 * collision on every level, the persisted tile flags, the scenery pool (ids,
 * shapes, angles, tiles and each model's geometry and lit colours), which
 * terrain tiles exist and their models, the painter's per-tile terrain sets,
 * the minimap tiles, mapfunction / mapscene icons, area sounds, occluder
 * planes and the hidden multiloc placements. Element ids are left out: they
 * are allocation order, which an aborted build before this one may change
 * without changing the scene. What stands within `margin` tiles of the edge is left
 * out, and its ground.
 */
/* Sections of wb_state_checksum, so a mismatch names what differs. */
enum
{
    WB_SUM_WINDOW,
    WB_SUM_HEIGHTS,
    WB_SUM_COLLISION,
    WB_SUM_TILE_FLAGS,
    WB_SUM_SCENERY,
    WB_SUM_TERRAIN,
    WB_SUM_PAINTER,
    WB_SUM_MINIMAP,
    WB_SUM_ICONS,
    WB_SUM_OCCLUDERS,
    WB_SUM_HIDDEN,
    WB_SUM_COUNT,
};
static char const* const k_wb_sum_names[WB_SUM_COUNT] = {
    "window", "heights", "collision", "tile_flags", "scenery", "terrain",
    "painter", "minimap", "icons", "occluders", "hidden",
};
static unsigned long long g_wb_sum_parts[WB_SUM_COUNT];
#define WB_SUM_MARK(section) (g_wb_sum_parts[section] = h)

static unsigned long long
wb_state_checksum(
    struct WorldBuilder* builder,
    struct World* world,
    struct ToriDraw_Scene* scene,
    int margin)
{
    unsigned long long h = 1469598103934665603ull;
    int n = world->_scene_size;

    h = wb_fold(h, (unsigned long long)n);
    h = wb_fold(h, (unsigned long long)(uint32_t)world->_base_tile_x);
    h = wb_fold(h, (unsigned long long)(uint32_t)world->_base_tile_z);
    h = wb_fold(h, (unsigned long long)(uint32_t)world->_chunk_sw_x);
    h = wb_fold(h, (unsigned long long)(uint32_t)world->_chunk_sw_z);
    h = wb_fold(h, (unsigned long long)(uint32_t)world->_chunk_ne_x);
    h = wb_fold(h, (unsigned long long)(uint32_t)world->_chunk_ne_z);
    h = wb_fold(h, (unsigned long long)world->load_complete);

    WB_SUM_MARK(WB_SUM_WINDOW);
    {
        struct Heightmap* hm = world->heightmap;
        int cells = hm->size_x * hm->size_z * hm->levels;
        for( int i = 0; i < cells; i++ )
            h = wb_fold(h, (unsigned long long)(uint16_t)hm->heights[i]);
    }
    WB_SUM_MARK(WB_SUM_HEIGHTS);
    for( int l = 0; l < COLLISION_LEVELS; l++ )
    {
        struct CollisionMap* cm = world->collision_maps[l];
        h = wb_fold(h, cm ? 1u : 0u);
        if( !cm )
            continue;
        for( int i = 0; i < cm->size_x * cm->size_z; i++ )
            h = wb_fold(h, (unsigned long long)(uint32_t)cm->flags[i]);
    }
    WB_SUM_MARK(WB_SUM_COLLISION);
    for( int i = 0; i < n * n * WORLD_MAP_TERRAIN_LEVELS; i++ )
        h = wb_fold(h, world->tile_flags[i]);

    WB_SUM_MARK(WB_SUM_TILE_FLAGS);
    {
        struct World_EntityPool* spool = &world->entities.scenery;
        /* A record is at its element's index: the order says nothing. */
        unsigned long long all = 0;
        for( int i = World_EntityPoolHead(spool); i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(spool, i) )
        {
            struct WorldEntity_Scenery* sc = World_EntityPoolGet(spool, i);
            unsigned long long r = 1469598103934665603ull;

            if( sc->grid_position.x < margin || sc->grid_position.x >= n - margin ||
                sc->grid_position.z < margin || sc->grid_position.z >= n - margin )
                continue;
            r = wb_fold(r, (unsigned long long)(uint32_t)sc->loc_id);
            r = wb_fold(r, (unsigned long long)(uint32_t)sc->shape);
            r = wb_fold(r, (unsigned long long)(uint32_t)sc->angle);
            r = wb_fold(r, (unsigned long long)(uint32_t)sc->grid_position.x);
            r = wb_fold(r, (unsigned long long)(uint32_t)sc->grid_position.z);
            r = wb_fold(r, (unsigned long long)(uint32_t)sc->grid_position.level);
            r = wb_fold(r, (unsigned long long)sc->runtime_spawn);
            struct ToriDraw_SceneElement* el = ToriDraw_SceneElementGet(scene, sc->element_id);
            assert(el);
            struct ToriDraw_Position const place = ToriDraw_SceneElementPlace(scene, el);
            r = wb_fold(r, (unsigned long long)(uint32_t)place.x);
            r = wb_fold(r, (unsigned long long)(uint32_t)place.y);
            r = wb_fold(r, (unsigned long long)(uint32_t)place.z);
            r = wb_fold(r, (unsigned long long)(uint32_t)place.yaw);
            if( ToriDraw_ModelKindIsFull(el->model.kind) && el->model.u.model.model )
                r = wb_fold_model(r, el->model.u.model.model);
            all += r;
        }
        h = wb_fold(h, all);
    }

    WB_SUM_MARK(WB_SUM_SCENERY);
    for( int l = 0; l < WORLD_MAP_TERRAIN_LEVELS; l++ )
        for( int z = margin; z < n - margin; z++ )
            for( int x = margin; x < n - margin; x++ )
            {
                int id = World_TerrainElementAt(world, x, z, l);
                struct ToriDraw_SceneElement* el =
                    id >= 0 ? ToriDraw_SceneElementGet(scene, id) : NULL;
                h = wb_fold(h, id >= 0 ? 1u : 0u);
                if( el && ToriDraw_ModelKindIsFull(el->model.kind) && el->model.u.model.model )
                    h = wb_fold_model(h, el->model.u.model.model);
            }

    WB_SUM_MARK(WB_SUM_TERRAIN);
    if( builder->paint->painter )
        for( int x = 0; x < n; x++ )
            for( int z = 0; z < n; z++ )
                for( int g = 0; g < painter_max_levels(builder->paint->painter); g++ )
                    h = wb_fold(h, painter_tile_get_terrain_levels(builder->paint->painter, x, z, g));

    WB_SUM_MARK(WB_SUM_PAINTER);
    if( world->minimap )
    {
        struct Minimap* mm = world->minimap;
        for( int l = 0; l < mm->levels; l++ )
            for( int z = 0; z < mm->height; z++ )
                for( int x = 0; x < mm->width; x++ )
                {
                    h = wb_fold(h, (uint32_t)minimap_tile_rgb(mm, x, z, l, MINIMAP_BACKGROUND));
                    h = wb_fold(h, (uint32_t)minimap_tile_rgb(mm, x, z, l, MINIMAP_FOREGROUND));
                    h = wb_fold(h, (uint32_t)minimap_tile_wall(mm, x, z, l));
                    h = wb_fold(h, ((unsigned long long)minimap_tile_shape(mm, x, z, l) << 16) |
                                       ((unsigned long long)minimap_tile_rotation(mm, x, z, l) << 8));
                }
    }

    WB_SUM_MARK(WB_SUM_MINIMAP);
    h = wb_fold(h, (unsigned long long)world->mapfunc_count);
    for( int i = 0; i < world->mapfunc_count; i++ )
    {
        struct World_MapFunctionIcon const* ic = &world->mapfuncs[i];
        h = wb_fold(h, (unsigned long long)(uint32_t)ic->x);
        h = wb_fold(h, (unsigned long long)(uint32_t)ic->z);
        h = wb_fold(h, (unsigned long long)(uint32_t)ic->level);
        h = wb_fold(h, (unsigned long long)(uint32_t)ic->func);
    }
    h = wb_fold(h, (unsigned long long)world->mapscene_count);
    for( int i = 0; i < world->mapscene_count; i++ )
    {
        struct World_MapSceneIcon const* ic = &world->mapscenes[i];
        h = wb_fold(h, (unsigned long long)(uint32_t)ic->x);
        h = wb_fold(h, (unsigned long long)(uint32_t)ic->z);
        h = wb_fold(h, (unsigned long long)(uint32_t)ic->level);
        h = wb_fold(h, (unsigned long long)(uint32_t)ic->mapscene);
        h = wb_fold(h, (unsigned long long)(uint32_t)ic->width);
        h = wb_fold(h, (unsigned long long)(uint32_t)ic->length);
    }
    h = wb_fold(h, (unsigned long long)world->area_sound_count);

    WB_SUM_MARK(WB_SUM_ICONS);
    {
        struct SceneOccluders* occ = builder->paint->painter ? painter_get_occluders(builder->paint->painter) : NULL;
        h = wb_fold(h, occ ? 1u : 0u);
        if( occ )
            for( int l = 0; l < occ->levels && l < 4; l++ )
            {
                h = wb_fold(h, (unsigned long long)occ->level_occluder_count[l]);
                for( int i = 0; i < occ->level_occluder_count[l]; i++ )
                {
                    struct SceneOccluder const* o = &occ->level_occluders[l][i];
                    h = wb_fold(h, (unsigned long long)(uint32_t)o->min_x);
                    h = wb_fold(h, (unsigned long long)(uint32_t)o->max_x);
                    h = wb_fold(h, (unsigned long long)(uint32_t)o->min_y);
                    h = wb_fold(h, (unsigned long long)(uint32_t)o->max_y);
                    h = wb_fold(h, (unsigned long long)(uint32_t)o->min_z);
                    h = wb_fold(h, (unsigned long long)(uint32_t)o->max_z);
                    h = wb_fold(h, ((unsigned long long)(uint16_t)o->tile_min_x << 48) |
                                       ((unsigned long long)(uint16_t)o->tile_max_x << 32) |
                                       ((unsigned long long)(uint16_t)o->tile_min_z << 16) |
                                       (unsigned long long)(uint16_t)o->tile_max_z);
                    h = wb_fold(h, o->plane);
                }
            }
    }

    WB_SUM_MARK(WB_SUM_OCCLUDERS);
    h = wb_fold(h, (unsigned long long)WorldBuilder_HiddenLocCount(builder));
    for( int i = 0; i < WorldBuilder_HiddenLocCount(builder); i++ )
    {
        struct WorldBuilderHiddenLoc const* r = WorldBuilder_HiddenLocGet(builder, i);
        h = wb_fold(h, (unsigned long long)(uint32_t)r->scene_x);
        h = wb_fold(h, (unsigned long long)(uint32_t)r->scene_z);
        h = wb_fold(h, (unsigned long long)(uint32_t)r->level);
        h = wb_fold(h, (unsigned long long)(uint32_t)r->loc_id);
        h = wb_fold(h, (unsigned long long)(uint32_t)r->shape);
        h = wb_fold(h, (unsigned long long)(uint32_t)r->angle);
    }
    WB_SUM_MARK(WB_SUM_HIDDEN);
    return h;
}

/* A state checksum and its cumulative sections. */
struct WbState
{
    unsigned long long total;
    unsigned long long parts[WB_SUM_COUNT];
};

static struct WbState
wb_state(
    struct WorldBuilder* builder,
    struct World* world,
    struct ToriDraw_Scene* scene)
{
    struct WbState st;
    st.total = wb_state_checksum(builder, world, scene, 0);
    memcpy(st.parts, g_wb_sum_parts, sizeof(st.parts));
    return st;
}

/* The same, but for what stands in the outermost zones. */
static struct WbState
wb_state_inside(
    struct WorldBuilder* builder,
    struct World* world,
    struct ToriDraw_Scene* scene)
{
    struct WbState st;
    st.total = wb_state_checksum(builder, world, scene, 8);
    memcpy(st.parts, g_wb_sum_parts, sizeof(st.parts));
    return st;
}

/* Equal, or say which section first differs (the sections are cumulative). */
static int
wb_state_same(
    struct WbState const* a,
    struct WbState const* b,
    char const* what)
{
    if( a->total == b->total )
        return 1;
    for( int i = 0; i < WB_SUM_COUNT; i++ )
        if( a->parts[i] != b->parts[i] )
        {
            fprintf(stderr, "  %s: first difference in section '%s'\n", what, k_wb_sum_names[i]);
            break;
        }
    return 0;
}

/* A slice that is always over: one unit per WorldBuilder_BuildStep. */
static int
wb_spent_always(void* userdata)
{
    (*(int*)userdata)++;
    return 1;
}

/*
 * What a window costs its builder: the 3x3 map squares around Lumbridge brought and
 * made, then made again with every asset resident, in one go and a unit a call. Run
 * with TORIRS_REBUILD_TIMING=1 for the per-phase split.
 */
void
test_world_builder_bench(void)
{
    struct WbRegion* whole = NULL;
    const char* cache_dir = getenv("CACHE_DIR");
    if( !cache_dir )
        cache_dir = DEFAULT_CACHE_DIR;

    struct stat st;
    if( stat(cache_dir, &st) != 0 || !S_ISDIR(st.st_mode) )
    {
        printf("SKIP: cache dir not found: %s\n", cache_dir);
        return;
    }

    struct ToriRS_Pass* pass = ToriRS_Pass_New();
    struct ToriRS_TaskQueue* queue = ToriRS_TaskQueue_New();
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider = dat2_buildcache_as_provider(bc);
    CacheProvider_SetAssetQueue(provider, queue);
    struct TaskWorkers* const task_workers = TaskWorkers_New(queue, queue, NULL);
    CacheProvider_SetTaskWorkers(provider, task_workers);
    /* Every load goes through an assets table, as the client's does. */
    /* An assets table, attached to the build cache as App_AssetsInit does
     * (the map loads await their reference tables through it). */
    struct Assets* assets = Assets_New(ToriRS_TaskQueue_Triggers(queue));
    Dat2BuildCache_AttachAssets(bc, assets);
    AssetCache_RegisterLoaders(assets, provider);
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewFromDirectory(cache_dir);
    if( !disk )
    {
        printf("SKIP: could not open dat2 disk cache at %s\n", cache_dir);
        ToriRS_TaskQueue_Free(queue);
        TaskWorkers_Free(task_workers);
        ToriRS_Pass_Free(pass);
        dat2_buildcache_free(bc);
        Assets_Free(assets);
        return;
    }

    struct RSCache profile;
    const char* profile_name = profile_name_for_cache_dir(cache_dir);
    if( !profile_name || !RSCache_ProfileByName(profile_name, &profile) )
    {
        printf("SKIP: cache dir %s has no labelled profile\n", cache_dir);
        RSCache_Dat2DiskFree(disk);
        ToriRS_TaskQueue_Free(queue);
        TaskWorkers_Free(task_workers);
        ToriRS_Pass_Free(pass);
        dat2_buildcache_free(bc);
        Assets_Free(assets);
        return;
    }
    RSCache_Dat2DiskSetProfile(disk, &profile);
    CacheProvider_SetProfile(provider, &profile);

    if( RSCache_MapLocsEncrypted(&profile) )
    {
        char xtea_path[1024];
        snprintf(xtea_path, sizeof(xtea_path), "%s/xteas.json", cache_dir);
        RSCache_XteaConfigLoadKeys(xtea_path);
    }

    struct PlatformX_IO* px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(px, disk);

    ToriDraw_Init();
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    struct World* world = World_New();
    struct VarPManager varp;
    VarPManager_Init(&varp);
    struct WorldBuilder* builder = WorldBuilder_New(world, provider, scene, &varp);

    /* Lumbridge: map square (50,50); the player's tile centre is
     * (50*64+32) -> zone 404. Prefetch the full 3x3 the classic 104x104
     * scene can touch. WB_SQUARE=x,z: another square. */
    int square_x = 50;
    int square_z = 50;
    if( getenv("WB_SQUARE") && sscanf(getenv("WB_SQUARE"), "%d,%d", &square_x, &square_z) != 2 )
        abort();
    int chunks[18];
    int count = 0;
    for( int mx = square_x - 1; mx <= square_x + 1; mx++ )
        for( int mz = square_z - 1; mz <= square_z + 1; mz++ )
        {
            chunks[count * 2] = mx;
            chunks[count * 2 + 1] = mz;
            count++;
        }
    int zone_x = (square_x * 64 + 32) / 8;
    int zone_z = (square_z * 64 + 32) / 8;

    double t0 = bench_now_ms();
    bring_window(queue, pass, px, provider, chunks, count);
    double t1 = bench_now_ms();
    printf("bench: the window brought = %.1f ms\n", t1 - t0);

    int bench_iters = atoi(getenv("WB_BENCH")) > 1 ? atoi(getenv("WB_BENCH")) : 4;
    for( int iter = 0; iter < bench_iters; iter++ )
    {
        double w0 = bench_now_ms();
        struct WbWindow const window = { WORLD_BUILD_CENTERZONE, zone_x, zone_z, NULL, 0, NULL };
        whole = wb_whole(builder, provider, &window, whole);
        double w1 = bench_now_ms();
        printf("bench: made %d = %.1f ms\n", iter, w1 - w0);
    }

    /*
     * Walk mode (WB_WALK=laps): the leak probe. Each lap brings and makes a ring
     * of eight map-square centres and ends back on Lumbridge, so lap-over-lap
     * heap growth with every asset already resident is memory a rebuild
     * failed to give back. The first lap pays for the squares and models it
     * visits; from the second lap on the growth must be ~0.
     */
    int walk_laps = getenv("WB_WALK") ? atoi(getenv("WB_WALK")) : 0;
    if( walk_laps > 0 )
    {
        static const int ring[8][2] = {
            { 51, 50 }, { 52, 50 }, { 52, 51 }, { 52, 52 },
            { 51, 52 }, { 50, 52 }, { 50, 51 }, { 50, 50 },
        };
        size_t lap_start = heap_in_use();
        printf("walk: heap in use before = %zu KB\n", lap_start / 1024);
        for( int lap = 0; lap < walk_laps; lap++ )
        {
            for( int s = 0; s < 8; s++ )
            {
                int cx = ring[s][0];
                int cz = ring[s][1];
                int wchunks[18];
                int wc = 0;
                for( int mx = cx - 1; mx <= cx + 1; mx++ )
                    for( int mz = cz - 1; mz <= cz + 1; mz++ )
                    {
                        wchunks[wc * 2] = mx;
                        wchunks[wc * 2 + 1] = mz;
                        wc++;
                    }
                int zx = (cx * 64 + 32) / 8;
                int zz = (cz * 64 + 32) / 8;
                bring_window(queue, pass, px, provider, wchunks, wc);
                struct WbWindow const window = { WORLD_BUILD_CENTERZONE, zx, zz, NULL, 0, NULL };
                whole = wb_whole(builder, provider, &window, whole);
                printf(
                    "walk: lap %d step %d centre %d,%d heap in use = %zu KB\n",
                    lap, s, cx, cz, heap_in_use() / 1024);
            }
            size_t now = heap_in_use();
            printf("walk: lap %d growth = %ld KB\n", lap, (long)(now - lap_start) / 1024);
            lap_start = now;
        }
    }

    printf(
        "bench: scene elements terrain=%d scenery=%d\n",
        World_TerrainCount(world),
        world->entities.scenery.active_count);

    /* Lighting checksum over every scenery model's lit face colours: any
     * change to the sharelight merge/apply pipeline must keep this stable. */
    printf("bench: lighting checksum = %llx\n", wb_lighting_checksum(world, scene));

    wb_whole_free(whole);
    WorldBuilder_Free(builder);
    World_Free(world);
    VarPManager_Free(&varp);
    PlatformX_IO_Free(px);
    RSCache_Dat2DiskFree(disk);
    ToriRS_TaskQueue_Free(queue);
    TaskWorkers_Free(task_workers);
    ToriRS_Pass_Free(pass);
    dat2_buildcache_free(bc);
    Assets_Free(assets);
}

/*
 * The minimap's mapfunction spread is a rand() walk
 * (world_builder_minimap_spread_mapfunctions), so no two builds agree on the
 * icons unless the generator starts each one in the same place. Every build
 * this test compares is seeded first; the build calls rand() in the same order
 * either way.
 */
#define WB_TEST_SEED 0x5eed

/* cache.osrs239's Lumbridge, all its lit faces (wb_lighting_checksum). */
#define WB_LIGHT_OSRS239 0x3166376c28d1ef96ull

/*
 * A REBUILD_REGION grid over Lumbridge's squares, every zone turned by its own
 * rotation, a few void and a few planes copied onto another: enough to walk
 * every branch of the instance path (void skip, rotations, plane remap).
 */
static void
wb_test_instance_grid(int32_t* zones)
{
    memset(zones, 0, sizeof(int32_t) * WORLD_MAP_TERRAIN_LEVELS * WORLD_INSTANCE_ZONES *
                         WORLD_INSTANCE_ZONES);
    for( int level = 0; level < 2; level++ )
        for( int zx = 0; zx < WORLD_INSTANCE_ZONES; zx++ )
            for( int zz = 0; zz < WORLD_INSTANCE_ZONES; zz++ )
            {
                int src_zone_x = 50 * 8 + ((zx * 3 + level) % 8);
                int src_zone_z = 50 * 8 + ((zz * 5 + level) % 8);
                int rotation = (zx + zz * 2 + level) & 3;
                int src_level = level == 1 && (zx & 1) ? 0 : level;
                if( (zx * 7 + zz) % 11 == 0 )
                    continue;
                if( level == 1 && zz > 8 )
                    continue;
                zones[level * WORLD_INSTANCE_ZONES * WORLD_INSTANCE_ZONES +
                      zx * WORLD_INSTANCE_ZONES + zz] =
                    (rotation << 1) | ((src_zone_z & 0x7ff) << 3) | ((src_zone_x & 0x3ff) << 14) |
                    ((src_level & 3) << 24);
            }
}

/* ------------------------------------------------------------------ */
/* A window read beside the one in use, zone by zone                    */
/* ------------------------------------------------------------------ */

/* What the entity pools hold: every record's slot, element id and tile. */
static unsigned long long
wb_entity_checksum(struct World* world)
{
    unsigned long long h = 1469598103934665603ull;
    struct World_EntityPool* pool = &world->entities.player;

    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player* p = World_EntityPoolGet(pool, i);
        h = wb_fold(h, (unsigned long long)i);
        h = wb_fold(h, (unsigned long long)(uint32_t)p->element_id);
        h = wb_fold(h, (unsigned long long)(uint32_t)p->grid_position.x);
        h = wb_fold(h, (unsigned long long)(uint32_t)p->grid_position.z);
    }
    pool = &world->entities.npc;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC* n = World_EntityPoolGet(pool, i);
        h = wb_fold(h, (unsigned long long)i);
        h = wb_fold(h, (unsigned long long)(uint32_t)n->element_id);
        h = wb_fold(h, (unsigned long long)(uint32_t)n->grid_position.x);
        h = wb_fold(h, (unsigned long long)(uint32_t)n->grid_position.z);
    }
    return h;
}

/* What the client does with a world's removals (App_WorldDrainEntityRemoved). */
static void
wb_drain_removed(
    struct World* world,
    struct ToriDraw_Scene* scene)
{
    for( int i = 0; i < world->event_count; i++ )
        if( world->events[i].kind == WorldEventKind_EntityRemoved &&
            world->events[i].element_id >= 0 )
            ToriDraw_SceneElementRemove(scene, world->events[i].element_id);
    world->event_count = 0;
}

/* The centrepieces taken out of a world, as LOC_DELs would. */
struct WbTaken
{
    struct WorldEntityFacet_GridPosition at[256];
    int count;
    /* Of them, while their zone was being read. */
    int between;
};

static void
wb_take(
    struct WorldBuilder* builder,
    struct WorldEntityFacet_GridPosition at)
{
    WorldBuilder_ApplyLocChange(builder, at.x, at.z, at.level, -1, 10, 0);
}

/* How many centrepieces show what `sc` does, in its zone or in the others. The first of
 * its zone is where the zone's bytes give the model; `first` is whether that is `sc`. */
static int
wb_alike(
    struct WorldBuilder* builder,
    struct WorldEntity_Scenery const* sc,
    bool in_zone,
    bool* first)
{
    struct World_EntityPool* const pool = &builder->world->entities.scenery;
    int alike = 0;

    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery const* o = World_EntityPoolGet(pool, i);
        bool const same_zone = o->grid_position.x / 8 == sc->grid_position.x / 8 &&
                               o->grid_position.z / 8 == sc->grid_position.z / 8;

        if( o->shape != 10 || o->loc_id != sc->loc_id || o->angle != sc->angle || same_zone != in_zone )
            continue;
        if( o == sc )
            *first = alike == 0;
        alike++;
    }
    return alike;
}

/* Between a region and its zones: one centrepiece in 90, those that bring a model for one
 * other in their zone, and those that are alone in theirs and have one like them in
 * another. */
static void
wb_take_away(
    struct WorldBuilder* builder,
    struct WbTaken* taken)
{
    struct World_EntityPool* const pool = &builder->world->entities.scenery;
    int const from = taken->count;
    int seen = 0;
    int here = 0;
    int elsewhere = 0;

    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery const* const sc = World_EntityPoolGet(pool, i);
        bool first = false;
        int in_zone;
        int take;

        if( sc->shape != 10 || taken->count - from >= 160 )
            continue;
        take = seen++ % 90 == 7;
        in_zone = wb_alike(builder, sc, true, &first);
        if( !take && first && in_zone == 2 && here < 40 )
        {
            take = 1;
            here++;
        }
        else if( !take && in_zone == 1 && elsewhere < 40 && wb_alike(builder, sc, false, &first) == 1 )
        {
            take = 1;
            elsewhere++;
        }
        if( take )
            taken->at[taken->count++] = sc->grid_position;
    }
    TEST_ASSERT(here > 0 && elsewhere > 0, "some that go brought another's model");
    for( int i = from; i < taken->count; i++ )
        wb_take(builder, taken->at[i]);
    wb_drain_removed(builder->world, builder->scene);
}

/* Between two steps of `zone`'s reading: one of its locs that has been read, with one like
 * it that has not. */
static void
wb_take_read(
    struct WorldBuilder* builder,
    ToriDraw_ZoneId zone,
    struct WbTaken* taken)
{
    struct World_EntityPool* const pool = &builder->world->entities.scenery;
    struct WorldEntity_Scenery const* brought = NULL;

    if( taken->between >= 40 )
        return;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL && !brought;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery const* const sc = World_EntityPoolGet(pool, i);
        int unread = 0;
        int read = 0;

        if( sc->shape != 10 || ToriDraw_SceneElementZone(builder->scene, sc->element_id) != zone ||
            ToriDraw_SceneElementGet(builder->scene, sc->element_id)->model.kind == TORIDRAWMK_NONE )
            continue;
        for( int k = World_EntityPoolHead(pool); k != WORLD_ENTITY_NIL; k = World_EntityPoolNext(pool, k) )
        {
            struct WorldEntity_Scenery const* const o = World_EntityPoolGet(pool, k);

            if( o->shape != 10 || o->loc_id != sc->loc_id || o->angle != sc->angle )
                continue;
            if( ToriDraw_SceneElementGet(builder->scene, o->element_id)->model.kind != TORIDRAWMK_NONE )
                read++;
            else if( ToriDraw_SceneElementZone(builder->scene, o->element_id) == zone )
                unread++;
        }
        if( read == 1 && unread > 0 )
            brought = sc;
    }
    if( !brought )
        return;
    taken->at[taken->count++] = brought->grid_position;
    taken->between++;
    wb_take(builder, brought->grid_position);
    wb_drain_removed(builder->world, builder->scene);
}

/* The sequences `from` has, as `to` has to see them to bind the same: a build
 * reads how many frames there are, and none of them (world_maker.c). */
static void
wb_same_animations(
    struct ToriDraw_Scene* to,
    struct ToriDraw_Scene* from)
{
    for( int id = 0; id < 1 << 16; id++ )
    {
        struct ToriDraw_Animation const* const has = ToriDraw_SceneAnimationGet(from, id);
        struct ToriDraw_Animation* anim;

        if( !has || has->frame_count <= 0 )
            continue;
        anim = TORIDRAW_CALLOC(1, sizeof(*anim));
        assert(anim);
        anim->frame_count = has->frame_count;
        if( has->skeletal )
            anim->skeletal = TORIDRAW_CALLOC(1, sizeof(*anim->skeletal));
        else
        {
            anim->frames = TORIDRAW_CALLOC((size_t)has->frame_count, sizeof(*anim->frames));
            anim->base = TORIDRAW_CALLOC(1, sizeof(*anim->base));
        }
        ToriDraw_SceneAnimationAdd(to, id, anim);
    }
}

/* A view whose pool pair is not the live one's. */
#define WB_TEST_STAGE_VIEW (TORIDRAW_SCENE_POOL_VIEW_MAX - 1)

/* A window made in a World and a scene of its own, and what this side has of it. */
struct WbRegion
{
    struct ToriDraw_Scene* scene;
    struct World* world;
    struct WorldBuilder* maker;
    struct ToriDraw_WireOut bytes;
    struct WorldRegionReader reader;
    /* By place: the zone of the window before that it has, or NONE. */
    ToriDraw_ZoneId* carried;
    int places;
    int carried_count;
    /* The corner of its window. */
    int base_x;
    int base_z;
    /* The calls its region took. */
    int steps;
};

static void
wb_begin(
    struct WorldBuilder* maker,
    struct WbWindow const* window)
{
    if( window->kind == WORLD_BUILD_CHUNKLIST )
        WorldBuilder_BuildBeginChunklist(maker, window->chunks, window->count);
    else if( window->kind == WORLD_BUILD_INSTANCE )
        WorldBuilder_BuildBeginInstance(
            maker, window->zone_x, window->zone_z, 104, window->zones);
    else
        WorldBuilder_BuildBeginCenterzone(maker, window->zone_x, window->zone_z, 104);
}

/* A World, a scene and a builder of its own for `window`, begun. */
static void
wb_maker_open(
    struct WbRegion* self,
    struct WorldBuilder* live,
    struct CacheProvider* provider,
    struct WbWindow const* window)
{
    memset(self, 0, sizeof(*self));
    self->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    self->world = World_New();
    self->maker = WorldBuilder_New(self->world, provider, self->scene, live->varp);
    wb_same_animations(self->scene, live->scene);
    srand(WB_TEST_SEED);
    WorldBuilder_SetSceneView(self->maker, WB_TEST_STAGE_VIEW);
    self->maker->lowmem = live->lowmem;
    self->maker->lowmem_level = live->lowmem_level;
    wb_begin(self->maker, window);
}

static void
wb_maker_free(struct WbRegion* self)
{
    WorldBuilder_BuildEnd(self->maker);
    WorldBuilder_Free(self->maker);
    World_Free(self->world);
    ToriDraw_SceneFree(self->scene);
}

/* The region of what was opened, a unit a call or as many as go, and its bytes. */
static void
wb_region_finish(
    struct WbRegion* self,
    bool by_units)
{
    int spent_calls = 0;

    self->steps = 1;
    while( !WorldBuilder_BuildStep(
        self->maker, by_units ? wb_spent_always : NULL, &spent_calls) )
        self->steps++;
    if( by_units )
        TEST_ASSERT(spent_calls == self->steps - 1, "a spent slice stops after exactly one unit");
    TEST_ASSERT(WorldBuilder_RegionComplete(self->maker), "the region is complete");
    ToriDraw_WireOutGrow(&self->bytes, 1u << 20);
    WorldBuilder_RegionPut(self->maker, &self->bytes);
}

static void
wb_region_make(
    struct WbRegion* self,
    struct WorldBuilder* live,
    struct CacheProvider* provider,
    struct WbWindow const* window)
{
    wb_maker_open(self, live, provider, window);
    wb_region_finish(self, true);
    WorldRegionReader_Begin(&self->reader, self->bytes.base, self->bytes.at);
    self->places = self->reader.side * self->reader.side;
    self->base_x = window->zone_x - self->reader.side / 2;
    self->base_z = window->zone_z - self->reader.side / 2;
    self->carried = calloc((size_t)self->places, sizeof(*self->carried));
    assert(self->carried);
}

/* The zone `region` has where place `place` of `other` is, or NONE. */
static ToriDraw_ZoneId
wb_region_zone(
    struct WbRegion const* region,
    struct WbRegion const* other,
    int place)
{
    int const side = region->reader.side;
    int const x = other->base_x + place % side - region->base_x;
    int const z = other->base_z + place / side - region->base_z;

    if( x < 0 || z < 0 || x >= side || z >= side )
        return TORIDRAW_ZONE_ID_NONE;
    return region->reader.zones[x + z * side];
}

static bool
wb_region_at_edge(
    struct WbRegion const* region,
    int zone_x,
    int zone_z)
{
    int const x = zone_x - region->base_x;
    int const z = zone_z - region->base_z;

    return x == 0 || z == 0 || x == region->reader.side - 1 || z == region->reader.side - 1;
}

/* What `self` takes of `before` as it is: a zone that stood at its edge is made again
 * (src/worldstream, SEAMS). */
static void
wb_region_carry(
    struct WbRegion* self,
    struct WbRegion const* before,
    struct ToriDraw_Scene* scene)
{
    for( int i = 0; i < self->places; i++ )
    {
        int const x = self->base_x + i % self->reader.side;
        int const z = self->base_z + i / self->reader.side;
        ToriDraw_ZoneId const zone = wb_region_zone(before, self, i);

        if( zone == TORIDRAW_ZONE_ID_NONE || wb_region_at_edge(before, x, z) ||
            ToriDraw_SceneZoneChanged(scene, zone) ||
            !WorldZoneFacts_Same(&before->reader.facts, &self->reader.facts, x, z) ||
            !WorldRegionReader_ZoneIs(&self->reader, scene, i, zone) )
            continue;
        self->carried[i] = zone;
        self->carried_count++;
    }
}

/* What is drawn of `before` stands in for what `self` is still to have there. */
static void
wb_region_pair(
    struct WbRegion const* self,
    struct WbRegion const* before,
    struct ToriDraw_Scene* scene)
{
    for( int i = 0; i < self->places; i++ )
    {
        ToriDraw_ZoneId const drawn = wb_region_zone(before, self, i);

        if( drawn == TORIDRAW_ZONE_ID_NONE || self->carried[i] != TORIDRAW_ZONE_ID_NONE )
            continue;
        ToriDraw_SceneZonePair(scene, self->reader.zones[i], drawn);
        ToriDraw_SceneZoneStandIn(scene, self->reader.zones[i], drawn);
    }
}

static void
wb_region_free(struct WbRegion* self)
{
    WorldRegionReader_End(&self->reader);
    ToriDraw_WireOutFree(&self->bytes);
    wb_maker_free(self);
    free(self->carried);
}

/* Place `place` of `self`, made, read a KB at a time and shown. */
static void
wb_zone_over(
    struct WbRegion* self,
    struct WorldBuilder* live,
    int place,
    ToriDraw_ZoneId instead_of,
    struct WbTaken* taken)
{
    ToriDraw_ZoneId const zone = self->reader.zones[place];
    struct ToriDraw_WireOut out;
    struct WorldZoneReader reader;

    if( self->reader.zone_first[place] < self->reader.zone_first[place + 1] )
    {
        WorldBuilder_ZoneMake(self->maker, place);
        ToriDraw_WireOutGrow(&out, 1u << 16);
        WorldBuilder_ZonePut(self->maker, place, &out);
        WorldBuilder_ZonePutDone(self->maker, place);
        WorldZoneReader_Begin(&reader, out.base, out.at);
        TEST_ASSERT(reader.head.zone == place, "a zone says which it is");
        for( size_t to = 1024; !WorldZoneReader_Read(&reader, live, &self->reader, to); )
        {
            to += 1024;
            if( taken )
                wb_take_read(live, zone, taken);
        }
        WorldZoneReader_End(&reader);
        ToriDraw_WireOutFree(&out);
    }
    ToriDraw_SceneZoneLanded(live->scene, zone, 0);
    ToriDraw_SceneZoneShow(live->scene, zone, instead_of);
}

/* Locs of `before` that were drawn, and where now nothing is. */
static int
wb_undrawn(
    struct WbRegion const* self,
    struct WbRegion const* before,
    struct ToriDraw_Scene* scene)
{
    int undrawn = 0;

    for( int i = 0; i < self->places; i++ )
    {
        ToriDraw_ZoneId const zone = self->reader.zones[i];
        ToriDraw_ZoneId const old = wb_region_zone(before, self, i);

        if( old == TORIDRAW_ZONE_ID_NONE )
            continue;
        for( int e = 0; e < ToriDraw_SceneZoneElementCount(scene, zone); e++ )
            if( ToriDraw_SceneElementWaits(scene, ToriDraw_SceneZoneElementAt(scene, zone, e)) &&
                ToriDraw_SceneZoneElementCount(scene, old) ==
                    ToriDraw_SceneZoneElementCount(scene, zone) )
                undrawn += ToriDraw_SceneElementShown(
                               scene, ToriDraw_SceneZoneElementAt(scene, zone, e)) < 0;
    }
    return undrawn;
}

/*
 * The window after `before` (one of no places: the first), from its bytes to its last
 * zone, in another order at each `seed`; at 0 in the places' order, with nothing taken
 * over from the one before. `taken`: locs are taken from the world between the region and
 * its zones, and while those are read; none if it is NULL.
 */
static void
wb_region_over(
    struct WbRegion* self,
    struct WbRegion* before,
    struct WorldBuilder* live,
    struct CacheProvider* provider,
    uint32_t seed,
    struct WbTaken* taken)
{
    struct ToriDraw_Scene* const scene = live->scene;
    struct World* const world = live->world;
    unsigned long long const entities = wb_entity_checksum(world);
    struct WbState const was =
        before->places > 0 ? wb_state(live, world, scene) : (struct WbState){ 0 };
    struct World* const staged_world = World_New();
    struct WorldBuilder* const staged = WorldBuilder_New(staged_world, provider, scene, live->varp);
    int* const order = calloc((size_t)self->places, sizeof(*order));

    assert(order);
    if( before->places > 0 && seed != 0 )
        wb_region_carry(self, before, scene);
    for( uint32_t at = 0; at < WorldRegionReader_Units(&self->reader); at += 1000 )
        WorldRegionReader_Read(&self->reader, staged, self->carried, 1000);
    if( before->places > 0 && seed != 0 )
        wb_region_pair(self, before, scene);
    {
        TEST_ASSERT(
            before->places == 0 || wb_state(live, world, scene).total == was.total,
            "the world in use is untouched while the next is made and read");
        TEST_ASSERT(wb_entity_checksum(world) == entities, "and who is in it");
    }
    wb_drain_removed(world, scene);
    WorldBuilder_RegionSwap(live, staged);
    WorldBuilder_Free(staged);
    World_Free(staged_world);
    TEST_ASSERT(world->load_complete, "the world is loaded as soon as its region is in");
    TEST_ASSERT(wb_entity_checksum(world) == entities, "the entity pools are untouched by it");
    if( before->places > 0 && seed != 0 )
        TEST_ASSERT(
            wb_undrawn(self, before, scene) == 0, "where a like zone stood its locs are drawn");
    if( taken )
        wb_take_away(live, taken);
    for( int i = 0; i < self->places; i++ )
        order[i] = i;
    for( int i = self->places - 1; i > 0 && seed != 0; i-- )
    {
        int const place = order[i];
        int at;

        seed = seed * 1664525u + 1013904223u;
        at = (int)((seed >> 8) % (uint32_t)(i + 1));
        order[i] = order[at];
        order[at] = place;
    }
    for( int i = 0; i < self->places; i++ )
        if( self->carried[order[i]] == TORIDRAW_ZONE_ID_NONE )
            wb_zone_over(
                self,
                live,
                order[i],
                before->places > 0 && seed != 0 ? wb_region_zone(before, self, order[i])
                                                : TORIDRAW_ZONE_ID_NONE,
                taken);
    /* The old window's go, but what the new one has of them. */
    for( int i = 0; i < before->places; i++ )
        if( seed == 0 || wb_region_zone(self, before, i) != before->reader.zones[i] )
            while( !ToriDraw_SceneZoneFree(scene, before->reader.zones[i], 16) )
                ;
    WorldBuilder_ReconcileElements(live);
    ToriDraw_SceneFrameEnd(scene);
    free(order);
}

static struct WbRegion*
wb_whole(
    struct WorldBuilder* live,
    struct CacheProvider* provider,
    struct WbWindow const* window,
    struct WbRegion* before)
{
    struct WbRegion none = { 0 };
    struct WbRegion* const self = calloc(1, sizeof(*self));

    assert(self);
    wb_region_make(self, live, provider, window);
    wb_region_over(self, before ? before : &none, live, provider, 0, NULL);
    wb_whole_free(before);
    return self;
}

static void
wb_whole_free(struct WbRegion* region)
{
    if( !region )
        return;
    wb_region_free(region);
    free(region);
}

/* `window`'s region with a unit a call, what the caller gave scribbled over once the
 * build is begun, is byte for byte the one made in as few calls as go. */
static void
wb_steps_alike(
    struct WorldBuilder* live,
    struct CacheProvider* provider,
    struct WbWindow const* window,
    char const* what)
{
    struct WbRegion whole;
    struct WbRegion units;
    struct WbWindow lent = *window;
    int chunks[18];
    int32_t zones[WORLD_MAP_TERRAIN_LEVELS * WORLD_INSTANCE_ZONES * WORLD_INSTANCE_ZONES];

    wb_maker_open(&whole, live, provider, window);
    wb_region_finish(&whole, false);
    if( window->chunks )
    {
        memcpy(chunks, window->chunks, (size_t)window->count * 2 * sizeof(*chunks));
        lent.chunks = chunks;
    }
    if( window->zones )
    {
        memcpy(zones, window->zones, sizeof(zones));
        lent.zones = zones;
    }
    wb_maker_open(&units, live, provider, &lent);
    memset(chunks, 0xff, sizeof(chunks));
    memset(zones, 0, sizeof(zones));
    wb_region_finish(&units, true);
    TEST_ASSERT(units.steps > whole.steps, "a unit a call takes more calls");
    TEST_ASSERT(
        units.bytes.at == whole.bytes.at &&
            memcmp(units.bytes.base, whole.bytes.base, whole.bytes.at) == 0,
        "where the cuts fall changes nothing");
    printf("steps: %s: %d units, %zu bytes of region\n", what, units.steps, units.bytes.at);
    ToriDraw_WireOutFree(&whole.bytes);
    ToriDraw_WireOutFree(&units.bytes);
    wb_maker_free(&whole);
    wb_maker_free(&units);
}

/*
 * Lumbridge as a centerzone, a chunk list and an instance grid: each region a unit a
 * call is the one made in one go. Given up at points across every stage nothing is left
 * of a build. And the whole window's light is this cache's committed value.
 */
void
test_world_builder_steps(void)
{
    const char* cache_dir = getenv("CACHE_DIR");
    if( !cache_dir )
        cache_dir = DEFAULT_CACHE_DIR;

    struct stat st;
    if( stat(cache_dir, &st) != 0 || !S_ISDIR(st.st_mode) )
    {
        printf("SKIP: build in steps: cache dir not found: %s\n", cache_dir);
        return;
    }

    struct ToriRS_Pass* pass = ToriRS_Pass_New();
    struct ToriRS_TaskQueue* queue = ToriRS_TaskQueue_New();
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider = dat2_buildcache_as_provider(bc);
    CacheProvider_SetAssetQueue(provider, queue);
    struct TaskWorkers* const task_workers = TaskWorkers_New(queue, queue, NULL);
    CacheProvider_SetTaskWorkers(provider, task_workers);
    /* Every load goes through an assets table, as the client's does. */
    /* An assets table, attached to the build cache as App_AssetsInit does
     * (the map loads await their reference tables through it). */
    struct Assets* assets = Assets_New(ToriRS_TaskQueue_Triggers(queue));
    Dat2BuildCache_AttachAssets(bc, assets);
    AssetCache_RegisterLoaders(assets, provider);
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewFromDirectory(cache_dir);
    if( !disk )
    {
        printf("SKIP: build in steps: could not open dat2 disk cache at %s\n", cache_dir);
        ToriRS_TaskQueue_Free(queue);
        TaskWorkers_Free(task_workers);
        ToriRS_Pass_Free(pass);
        dat2_buildcache_free(bc);
        Assets_Free(assets);
        return;
    }

    struct RSCache profile;
    const char* profile_name = profile_name_for_cache_dir(cache_dir);
    if( !profile_name || !RSCache_ProfileByName(profile_name, &profile) )
    {
        printf("SKIP: build in steps: cache dir %s has no labelled profile\n", cache_dir);
        RSCache_Dat2DiskFree(disk);
        ToriRS_TaskQueue_Free(queue);
        TaskWorkers_Free(task_workers);
        ToriRS_Pass_Free(pass);
        dat2_buildcache_free(bc);
        Assets_Free(assets);
        return;
    }
    RSCache_Dat2DiskSetProfile(disk, &profile);
    CacheProvider_SetProfile(provider, &profile);
    if( RSCache_MapLocsEncrypted(&profile) )
    {
        char xtea_path[1024];
        snprintf(xtea_path, sizeof(xtea_path), "%s/xteas.json", cache_dir);
        RSCache_XteaConfigLoadKeys(xtea_path);
    }

    struct PlatformX_IO* px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(px, disk);

    ToriDraw_Init();
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    struct World* world = World_New();
    struct VarPManager varp;
    VarPManager_Init(&varp);
    struct WorldBuilder* builder = WorldBuilder_New(world, provider, scene, &varp);

    /* Lumbridge's 3x3, every asset made resident by the load task. */
    int chunks[18];
    int count = 0;
    for( int mx = 49; mx <= 51; mx++ )
        for( int mz = 49; mz <= 51; mz++ )
        {
            chunks[count * 2] = mx;
            chunks[count * 2 + 1] = mz;
            count++;
        }
    int zone_x = (50 * 64 + 32) / 8;
    int zone_z = (50 * 64 + 32) / 8;
    bring_window(queue, pass, px, provider, chunks, count);

    {
        int32_t zones[WORLD_MAP_TERRAIN_LEVELS * WORLD_INSTANCE_ZONES * WORLD_INSTANCE_ZONES];
        struct WbWindow const centre = { WORLD_BUILD_CENTERZONE, zone_x, zone_z, NULL, 0, NULL };
        struct WbWindow const list = { WORLD_BUILD_CHUNKLIST, 0, 0, chunks, count, NULL };
        struct WbWindow const instance = { WORLD_BUILD_INSTANCE, zone_x, zone_z, NULL, 0, zones };
        int const given_up_at[] = { 0, 1, 3, 12, 20, 26 };
        struct WbRegion* whole;
        size_t heap_after_first = 0;

        wb_test_instance_grid(zones);
        wb_steps_alike(builder, provider, &centre, "centerzone");
        wb_steps_alike(builder, provider, &list, "chunk list");
        wb_steps_alike(builder, provider, &instance, "instance");

        whole = wb_whole(builder, provider, &centre, NULL);
        TEST_ASSERT(world->load_complete, "a whole window is loaded");
        printf("steps: lighting %llx\n", wb_lighting_checksum(world, scene));
        if( strcmp(profile_name, "osrs239") == 0 )
            TEST_ASSERT(
                wb_lighting_checksum(world, scene) == WB_LIGHT_OSRS239,
                "lighting == the committed value");
        whole = wb_whole(builder, provider, &instance, whole);
        TEST_ASSERT(world->entities.scenery.active_count > 0, "instance grid placed scenery");
        wb_whole_free(whole);

        for( int rep = 0; rep < 4; rep++ )
        {
            for( size_t a = 0; a < sizeof(given_up_at) / sizeof(given_up_at[0]); a++ )
            {
                struct WbRegion half;
                int spent_calls = 0;

                wb_maker_open(&half, builder, provider, &centre);
                for( int ran = 0; ran < given_up_at[a]; ran++ )
                    TEST_ASSERT(
                        !WorldBuilder_BuildStep(half.maker, wb_spent_always, &spent_calls),
                        "it is given up before its region is complete");
                TEST_ASSERT(!half.world->load_complete, "a half-built world is not loaded");
                wb_maker_free(&half);
            }
            ToriMem_PoolTrim(ToriMem_Worlds(), 0);
            if( rep == 0 )
                heap_after_first = heap_in_use();
        }
        {
            long const growth_kb = (long)(heap_in_use() - heap_after_first) / 1024;

            printf("steps: given up %d times, heap growth = %ld KB\n", 24, growth_kb);
            TEST_ASSERT(growth_kb < 256, "a build given up leaves nothing");
        }
    }

    WorldBuilder_Free(builder);
    World_Free(world);
    VarPManager_Free(&varp);
    PlatformX_IO_Free(px);
    RSCache_Dat2DiskFree(disk);
    ToriRS_TaskQueue_Free(queue);
    TaskWorkers_Free(task_workers);
    ToriRS_Pass_Free(pass);
    dat2_buildcache_free(bc);
    Assets_Free(assets);
}


/*
 * Two windows of Lumbridge in turn, two zones apart, each made in a World and a scene
 * of its own, read beside the one in use with a player and an npc in it, taken into
 * use at once, and its zones shown one by one in a shuffled order. The end of each must
 * be what the window made alone leaves, nothing before it and its zones in order, its locs
 * taken away before their zones are made or after; the entities untouched; the zones the same in both carried; the old scene's
 * elements gone; and no repeat may grow the heap.
 */
void
test_world_builder_by_zones(void)
{
    const char* cache_dir = getenv("CACHE_DIR");
    if( !cache_dir )
        cache_dir = DEFAULT_CACHE_DIR;

    struct stat st;
    if( stat(cache_dir, &st) != 0 || !S_ISDIR(st.st_mode) )
    {
        printf("SKIP: world by zones: cache dir not found: %s\n", cache_dir);
        return;
    }

    struct ToriRS_Pass* pass = ToriRS_Pass_New();
    struct ToriRS_TaskQueue* queue = ToriRS_TaskQueue_New();
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider = dat2_buildcache_as_provider(bc);
    CacheProvider_SetAssetQueue(provider, queue);
    struct TaskWorkers* const task_workers = TaskWorkers_New(queue, queue, NULL);
    CacheProvider_SetTaskWorkers(provider, task_workers);
    /* Every load goes through an assets table, as the client's does. */
    /* An assets table, attached to the build cache as App_AssetsInit does
     * (the map loads await their reference tables through it). */
    struct Assets* assets = Assets_New(ToriRS_TaskQueue_Triggers(queue));
    Dat2BuildCache_AttachAssets(bc, assets);
    AssetCache_RegisterLoaders(assets, provider);
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewFromDirectory(cache_dir);
    if( !disk )
    {
        printf("SKIP: world by zones: could not open dat2 disk cache at %s\n", cache_dir);
        ToriRS_TaskQueue_Free(queue);
        TaskWorkers_Free(task_workers);
        ToriRS_Pass_Free(pass);
        dat2_buildcache_free(bc);
        Assets_Free(assets);
        return;
    }

    struct RSCache profile;
    const char* profile_name = profile_name_for_cache_dir(cache_dir);
    if( !profile_name || !RSCache_ProfileByName(profile_name, &profile) )
    {
        printf("SKIP: world by zones: cache dir %s has no labelled profile\n", cache_dir);
        RSCache_Dat2DiskFree(disk);
        ToriRS_TaskQueue_Free(queue);
        TaskWorkers_Free(task_workers);
        ToriRS_Pass_Free(pass);
        dat2_buildcache_free(bc);
        Assets_Free(assets);
        return;
    }
    RSCache_Dat2DiskSetProfile(disk, &profile);
    CacheProvider_SetProfile(provider, &profile);
    if( RSCache_MapLocsEncrypted(&profile) )
    {
        char xtea_path[1024];
        snprintf(xtea_path, sizeof(xtea_path), "%s/xteas.json", cache_dir);
        RSCache_XteaConfigLoadKeys(xtea_path);
    }

    struct PlatformX_IO* px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(px, disk);

    ToriDraw_Init();
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    struct World* world = World_New();
    struct VarPManager varp;
    VarPManager_Init(&varp);
    struct WorldBuilder* builder = WorldBuilder_New(world, provider, scene, &varp);

    /* Lumbridge's 3x3, which holds both windows: X centred on the square,
     * Y two zones (16 tiles) east of it. */
    int chunks[18];
    int count = 0;
    for( int mx = 49; mx <= 51; mx++ )
        for( int mz = 49; mz <= 51; mz++ )
        {
            chunks[count * 2] = mx;
            chunks[count * 2 + 1] = mz;
            count++;
        }
    int const zone_x = (50 * 64 + 32) / 8;
    int const zone_z = (50 * 64 + 32) / 8;
    int const zone_y_x = zone_x + 2;
    bring_window(queue, pass, px, provider, chunks, count);

    /* The entities: one player, one npc, each holding a tagged dynamic
     * element, as app_world_scene_element_create makes them. */
    int const player_element = ElementId_Raw(ElementId_Make(
        TORIDRAW_ELEMENT_KIND_PLAYER, ToriDraw_SceneElementAddPool(scene, TORIDRAW_SCENE_POOL_DYNAMIC)));
    int const npc_element = ElementId_Raw(ElementId_Make(
        TORIDRAW_ELEMENT_KIND_NPC, ToriDraw_SceneElementAddPool(scene, TORIDRAW_SCENE_POOL_DYNAMIC)));
    {
        int const ps = World_EntityPoolAlloc(&world->entities.player);
        int const ns = World_EntityPoolAlloc(&world->entities.npc);
        struct WorldEntity_Player* p = World_EntityPoolGet(&world->entities.player, ps);
        struct WorldEntity_NPC* n = World_EntityPoolGet(&world->entities.npc, ns);
        p->element_id = player_element;
        p->grid_position.x = 52;
        p->grid_position.z = 51;
        n->element_id = npc_element;
        n->grid_position.x = 40;
        n->grid_position.z = 61;
    }
    int const live_entities = ToriDraw_ScenePoolCount(scene, TORIDRAW_SCENE_POOL_DYNAMIC);

    /* The same made alone, in a world of its own. */
    struct ToriDraw_Scene* place_scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    struct World* place_world = World_New();
    struct WorldBuilder* place = WorldBuilder_New(place_world, provider, place_scene, &varp);
    wb_same_animations(place_scene, scene);

    size_t heap_after_first = 0;
    struct WbRegion before = { 0 };
    struct WbRegion* alone = NULL;
    int carried = 0;
    for( int rep = 0; rep < 10; rep++ )
    {
        int const x = rep % 2 ? zone_y_x : zone_x;
        int const take = rep >= 4;
        struct WbTaken taken = { .count = 0 };
        int elements = 0;
        struct WbWindow const window = { WORLD_BUILD_CENTERZONE, x, zone_z, NULL, 0, NULL };
        struct WbRegion now;

        wb_region_make(&now, builder, provider, &window);
        wb_region_over(&now, &before, builder, provider, (uint32_t)rep + 1u, take ? &taken : NULL);
        carried += now.carried_count;
        TEST_ASSERT(
            ToriDraw_SceneElementIsLive(scene, player_element), "the player's element survived");
        TEST_ASSERT(ToriDraw_SceneElementIsLive(scene, npc_element), "the npc's element survived");
        for( int i = 0; i < now.places; i++ )
            elements += ToriDraw_SceneZoneElementCount(scene, now.reader.zones[i]);
        TEST_ASSERT(
            ToriDraw_ScenePoolCount(scene, builder->static_pool) == elements,
            "the static pool holds the new window's zones and no more");
        TEST_ASSERT(
            ToriDraw_ScenePoolCount(scene, TORIDRAW_SCENE_POOL_DYNAMIC) == live_entities,
            "and the dynamic one the entities");

        alone = wb_whole(place, provider, &window, alone);
        if( take )
        {
            for( int i = 0; i < taken.count; i++ )
                wb_take(place, taken.at[i]);
            wb_drain_removed(place_world, place_scene);
            TEST_ASSERT(taken.between > 0, "locs were taken away while their zones were read");
        }
        {
            struct WbState const got = wb_state_inside(builder, world, scene);
            struct WbState const want = wb_state_inside(place, place_world, place_scene);

            TEST_ASSERT(wb_state_same(&got, &want, "by zones"), "over another == alone");
        }
        ToriDraw_SceneFrameEnd(place_scene);
        if( before.places > 0 )
            wb_region_free(&before);
        before = now;
        ToriMem_PoolTrim(ToriMem_Worlds(), 0);
        /* Both windows more than twice: a loc's record is at its element's index, and by
         * then both have been at both ends of the ids. */
        if( rep == 7 )
            heap_after_first = heap_in_use();
    }
    TEST_ASSERT(carried > 0, "zones the same in both windows are carried");
    {
        long const growth_kb = (long)(heap_in_use() - heap_after_first) / 1024;

        printf(
            "world by zones: %d zones carried in 9 windows, repeats heap growth = %ld KB\n",
            carried,
            growth_kb);
        TEST_ASSERT(growth_kb < 256, "repeats do not grow the heap");
    }

    /* One given up when it is half read; of level 1 alone, which is said to its reader
     * (the 2004 low-memory mode builds again when the player leaves that level). */
    {
        struct WbState const was = wb_state(builder, world, scene);
        int const live = ToriDraw_SceneElementLiveCount(scene);
        struct World* const half_world = World_New();
        struct WorldBuilder* const half = WorldBuilder_New(half_world, provider, scene, &varp);
        struct WbRegion given_up;
        ToriDraw_ZoneId* zones;

        struct WbWindow const window = { WORLD_BUILD_CENTERZONE, zone_x, zone_z, NULL, 0, NULL };

        TEST_ASSERT(WorldBuilder_LowmemLevelBuilt(builder) == -1, "every level is in use");
        builder->lowmem.build_current_level = 1;
        builder->lowmem_level = 1;
        /* As WorldAsk_Rules leaves the client's own. */
        half->lowmem_level = 1;
        wb_region_make(&given_up, builder, provider, &window);
        builder->lowmem.build_current_level = 0;
        builder->lowmem_level = 0;
        WorldRegionReader_Read(
            &given_up.reader,
            half,
            given_up.carried,
            WorldRegionReader_Units(&given_up.reader) / 2);
        TEST_ASSERT(ToriDraw_SceneElementLiveCount(scene) > live, "half of it has elements");
        TEST_ASSERT(WorldBuilder_LowmemLevelBuilt(half) == 1, "it knows which level it is");
        zones = given_up.reader.zones;
        for( int i = 0; i < given_up.places; i++ )
            if( zones[i] != TORIDRAW_ZONE_ID_NONE )
                while( !ToriDraw_SceneZoneFree(scene, zones[i], 16) )
                    ;
        wb_region_free(&given_up);
        WorldBuilder_Free(half);
        World_Free(half_world);
        TEST_ASSERT(ToriDraw_SceneElementLiveCount(scene) == live, "and none of it is left");
        {
            struct WbState const now = wb_state(builder, world, scene);

            TEST_ASSERT(wb_state_same(&now, &was, "given up"), "the world in use is as it was");
        }
    }
    wb_region_free(&before);
    wb_whole_free(alone);
    WorldBuilder_Free(place);
    World_Free(place_world);
    ToriDraw_SceneFree(place_scene);

    WorldBuilder_Free(builder);
    World_Free(world);
    VarPManager_Free(&varp);
    PlatformX_IO_Free(px);
    RSCache_Dat2DiskFree(disk);
    ToriRS_TaskQueue_Free(queue);
    TaskWorkers_Free(task_workers);
    ToriRS_Pass_Free(pass);
    dat2_buildcache_free(bc);
    Assets_Free(assets);
}
