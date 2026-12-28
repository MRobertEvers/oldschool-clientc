#include "coop/bridge/coop_bridge.h"
#include "test_harness.h"
#include <assert.h>

#include "asyncio.h"
#include "engine/asset_cache_loaders.h"
#include "engine/cache_provider.h"
#include "engine/asset_requests.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_types.h"
#include "world/map/collision_map.h"
#include "world/map/heightmap.h"
#include "world/map/minimap.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_wire_parts.h"
#include "painters/painters.h"
#include "painters/scene_occluders.h"
#include "platform/platform_x_io.h"
#include "task_runner.h"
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
    struct ToriRS_IOBatch* io,
    struct PlatformX_IO* px,
    struct ToriRS_Task* task)
{
    /* The runner, not the bare queue: ToriRS_TaskQueue_Run steps only the
     * head, so a task that fans out children behind itself and waits on their
     * residency (Task_WorldLoad) would spin its wait budget without a child
     * ever running. TaskRunner_Step walks the whole queue and hands the reads
     * to the platform, which is what the client does per frame. BLOCKED is
     * the residency wait itself; stepping again is the next frame. */
    struct TaskRunner runner = {
        .queue = queue,
        .io = io,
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

        struct ToriDraw_Position rel = el->world_position;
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
    const char* cache_dir = getenv("CACHE_DIR");
    if( !cache_dir )
        cache_dir = DEFAULT_CACHE_DIR;

    struct stat st;
    if( stat(cache_dir, &st) != 0 || !S_ISDIR(st.st_mode) )
    {
        printf("SKIP: cache dir not found: %s\n", cache_dir);
        return;
    }

    struct ToriRS_IOBatch* io = ToriRS_IOBatch_New();
    struct ToriRS_TaskQueue* queue = ToriRS_TaskQueue_New();
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider = dat2_buildcache_as_provider(bc);
    CacheProvider_SetAssetQueue(provider, queue);
    struct CoopBridge* const coop = CoopBridge_New(queue, queue, NULL);
    CacheProvider_SetCoop(provider, coop);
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
        CoopBridge_Free(coop);
        ToriRS_IOBatch_Free(io);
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
        CoopBridge_Free(coop);
        ToriRS_IOBatch_Free(io);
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
    run_task(queue, io, px, CreateTask_MapTerrainLoad(provider, MAP_X, MAP_Z));
    run_task(queue, io, px, CreateTask_MapSceneryLoad(provider, MAP_X, MAP_Z));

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
            run_task(queue, io, px, CreateTask_UnderlayLoad(provider, underlays.items[i]));
    }
    for( int i = 0; i < overlays.count; i++ )
    {
        if( !CacheProvider_FlotypeHas(provider, overlays.items[i]) )
            run_task(queue, io, px, CreateTask_FlotypeLoad(provider, overlays.items[i]));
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
            run_task(queue, io, px, CreateTask_TextureLoad(provider, textures.items[i]));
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
            run_task(queue, io, px, CreateTask_LocLoad(provider, locs.items[i]));
    }

    for( int i = 0; i < locs.count; i++ )
    {
        struct ToriRS_Location* loc = CacheProvider_LocationGet(provider, locs.items[i]);
        collect_loc_models(loc, &models);
    }

    for( int i = 0; i < models.count; i++ )
    {
        if( !CacheProvider_ModelHas(provider, models.items[i]) )
            run_task(queue, io, px, CreateTask_ModelLoad(provider, models.items[i]));
    }

    printf(
        "preloaded: %d underlays, %d overlays, %d textures, %d locs, %d models\n",
        underlays.count,
        overlays.count,
        textures.count,
        locs.count,
        models.count);

    /* --- rebuild the single chunk --- */
    {
        int chunks[] = { MAP_X, MAP_Z };
        WorldBuilder_RebuildChunklist(builder, chunks, 1);
    }
    World_SetLoadComplete(world, true);

    TEST_ASSERT(builder->paint->painter != NULL, "rebuild allocated painter");
    TEST_ASSERT(
        World_TerrainCount(world) > 0 || world->entities.scenery.active_count > 0,
        "rebuild produced terrain or scenery elements");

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
    WorldBuilder_Free(builder);
    World_Free(world);
    /* ToriDraw_SceneFree pulls in ToriDraw_FontFree, which is not part of the current
     * toridraw build; the scene is reclaimed at process exit. */
    VarPManager_Free(&varp);
    PlatformX_IO_Free(px);
    RSCache_Dat2DiskFree(disk);
    ToriRS_TaskQueue_Free(queue);
    CoopBridge_Free(coop);
    ToriRS_IOBatch_Free(io);
    dat2_buildcache_free(bc);
    Assets_Free(assets);
}

/* ------------------------------------------------------------------ */
/* Rebuild stutter bench (WB_BENCH=1)                                  */
/* ------------------------------------------------------------------ */

#include "engine/world_builder/task_world_load.h"

#include <time.h>

#if defined(__APPLE__)
#include <malloc/malloc.h>
static size_t
heap_in_use(void)
{
    struct mstats ms = mstats();
    return ms.bytes_used;
}
#else
#include <malloc.h>
static size_t
heap_in_use(void)
{
    struct mallinfo mi = mallinfo();
    return (size_t)mi.uordblks;
}
#endif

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
        for( int f = 0; f < dm->face_count; f++ )
        {
            unsigned long long v =
                ((unsigned long long)(uint16_t)dm->face_colors_a[f] << 32) ^
                ((unsigned long long)(uint16_t)dm->face_colors_b[f] << 16) ^
                (unsigned long long)(uint16_t)dm->face_colors_c[f];
            v ^= (unsigned long long)ToriDraw_FaceInfosTypeAt(dm->face_infos, f) << 48;
            sum = (sum ^ v) * 1099511628211ull;
        }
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
 * without changing the scene.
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
    struct ToriDraw_Scene* scene)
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
        h = wb_fold(h, (unsigned long long)spool->active_count);
        for( int i = World_EntityPoolHead(spool); i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(spool, i) )
        {
            struct WorldEntity_Scenery* sc = World_EntityPoolGet(spool, i);
            if( !sc )
                continue;
            h = wb_fold(h, (unsigned long long)(uint32_t)sc->loc_id);
            h = wb_fold(h, (unsigned long long)(uint32_t)sc->shape);
            h = wb_fold(h, (unsigned long long)(uint32_t)sc->angle);
            h = wb_fold(h, (unsigned long long)(uint32_t)sc->grid_position.x);
            h = wb_fold(h, (unsigned long long)(uint32_t)sc->grid_position.z);
            h = wb_fold(h, (unsigned long long)(uint32_t)sc->grid_position.level);
            h = wb_fold(h, (unsigned long long)sc->runtime_spawn);
            struct ToriDraw_SceneElement* el = ToriDraw_SceneElementGet(scene, sc->element_id);
            h = wb_fold(h, el ? 1u : 0u);
            if( !el )
                continue;
            h = wb_fold(h, (unsigned long long)(uint32_t)el->world_position.x);
            h = wb_fold(h, (unsigned long long)(uint32_t)el->world_position.y);
            h = wb_fold(h, (unsigned long long)(uint32_t)el->world_position.z);
            h = wb_fold(h, (unsigned long long)(uint32_t)el->world_position.yaw);
            if( ToriDraw_ModelKindIsFull(el->model.kind) && el->model.u.model.model )
                h = wb_fold_model(h, el->model.u.model.model);
        }
    }

    WB_SUM_MARK(WB_SUM_SCENERY);
    for( int l = 0; l < WORLD_MAP_TERRAIN_LEVELS; l++ )
        for( int z = 0; z < n; z++ )
            for( int x = 0; x < n; x++ )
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
    st.total = wb_state_checksum(builder, world, scene);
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
 * Times the live REBUILD_NORMAL path: one Task_WorldLoad (IO prefetch + the
 * synchronous WorldBuilder_RebuildCenterzone) over the 3x3 map squares around
 * Lumbridge, then warm re-runs of the rebuild alone — the warm number is the
 * per-teleport stutter with every asset already resident, which is the common
 * in-game case (walking across a zone boundary re-uses almost everything).
 * Run with TORIRS_REBUILD_TIMING=1 for the per-phase split.
 */
void
test_world_builder_bench(void)
{
    const char* cache_dir = getenv("CACHE_DIR");
    if( !cache_dir )
        cache_dir = DEFAULT_CACHE_DIR;

    struct stat st;
    if( stat(cache_dir, &st) != 0 || !S_ISDIR(st.st_mode) )
    {
        printf("SKIP: cache dir not found: %s\n", cache_dir);
        return;
    }

    struct ToriRS_IOBatch* io = ToriRS_IOBatch_New();
    struct ToriRS_TaskQueue* queue = ToriRS_TaskQueue_New();
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider = dat2_buildcache_as_provider(bc);
    CacheProvider_SetAssetQueue(provider, queue);
    struct CoopBridge* const coop = CoopBridge_New(queue, queue, NULL);
    CacheProvider_SetCoop(provider, coop);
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
        CoopBridge_Free(coop);
        ToriRS_IOBatch_Free(io);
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
        CoopBridge_Free(coop);
        ToriRS_IOBatch_Free(io);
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
    run_task(
        queue, io, px,
        CreateTask_WorldLoad(
            provider, builder, queue, chunks, count, zone_x, zone_z, 104, NULL, NULL, NULL));
    double t1 = bench_now_ms();
    printf("bench: cold WorldLoad (IO + rebuild) = %.1f ms\n", t1 - t0);

    int bench_iters = atoi(getenv("WB_BENCH")) > 1 ? atoi(getenv("WB_BENCH")) : 4;
    for( int iter = 0; iter < bench_iters; iter++ )
    {
        double w0 = bench_now_ms();
        WorldBuilder_RebuildCenterzone(builder, zone_x, zone_z, 104);
        double w1 = bench_now_ms();
        printf("bench: warm rebuild %d = %.1f ms\n", iter, w1 - w0);
    }

    /*
     * Walk mode (WB_WALK=laps): the leak probe. Each lap runs the full
     * REBUILD_NORMAL path (Task_WorldLoad: trim, IO, rebuild) around a ring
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
                run_task(
                    queue, io, px,
                    CreateTask_WorldLoad(
                        provider, builder, queue, wchunks, wc, zx, zz, 104, NULL, NULL, NULL));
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

    /* The same rebuild stepped one unit per call: what the stepping costs
     * (TORIRS_REBUILD_TIMING=1 adds the unit count and the longest unit). */
    for( int iter = 0; iter < 2; iter++ )
    {
        int steps = 0;
        double s0 = bench_now_ms();
        WorldBuilder_BuildBeginCenterzone(builder, zone_x, zone_z, 104);
        while( !WorldBuilder_BuildStep(builder, wb_spent_always, &steps) )
        {
        }
        double s1 = bench_now_ms();
        printf("bench: stepped rebuild %d = %.1f ms (%d steps)\n", iter, s1 - s0, steps + 1);
    }
    printf("bench: stepped lighting checksum = %llx\n", wb_lighting_checksum(world, scene));

    WorldBuilder_Free(builder);
    World_Free(world);
    VarPManager_Free(&varp);
    PlatformX_IO_Free(px);
    RSCache_Dat2DiskFree(disk);
    ToriRS_TaskQueue_Free(queue);
    CoopBridge_Free(coop);
    ToriRS_IOBatch_Free(io);
    dat2_buildcache_free(bc);
    Assets_Free(assets);
}

/* ------------------------------------------------------------------ */
/* Stepped build vs the blocking build                                 */
/* ------------------------------------------------------------------ */

/*
 * The minimap's mapfunction spread is a rand() walk
 * (world_builder_minimap_spread_mapfunctions), so no two builds agree on the
 * icons unless the generator starts each one in the same place. Every build
 * this test compares is seeded first; the build calls rand() in the same order
 * either way.
 */
#define WB_TEST_SEED 0x5eed

/* Run a stepped build one unit per call; returns the number of units. */
static int
wb_step_to_completion(struct WorldBuilder* builder)
{
    int spent_calls = 0;
    int steps = 1;
    while( !WorldBuilder_BuildStep(builder, wb_spent_always, &spent_calls) )
        steps++;
    TEST_ASSERT(!WorldBuilder_BuildActive(builder), "a completed stepped build leaves the builder idle");
    /* One unit per call: every call but the last asked `spent` once. */
    TEST_ASSERT(spent_calls == steps - 1, "a spent slice stops after exactly one unit");
    return steps;
}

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

/*
 * The stepped build (WorldBuilder_BuildStep) against the blocking one on
 * Lumbridge: centerzone, chunk list and an instance grid, each stepped one
 * unit per call, must leave exactly the blocking build's state. Then aborts at
 * points across every stage, each followed by a complete stepped build: same
 * state again, the world never left marked loaded by an abort, and no heap
 * growth across the repeats.
 */
void
test_world_builder_stepped(void)
{
    const char* cache_dir = getenv("CACHE_DIR");
    if( !cache_dir )
        cache_dir = DEFAULT_CACHE_DIR;

    struct stat st;
    if( stat(cache_dir, &st) != 0 || !S_ISDIR(st.st_mode) )
    {
        printf("SKIP: stepped build: cache dir not found: %s\n", cache_dir);
        return;
    }

    struct ToriRS_IOBatch* io = ToriRS_IOBatch_New();
    struct ToriRS_TaskQueue* queue = ToriRS_TaskQueue_New();
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider = dat2_buildcache_as_provider(bc);
    CacheProvider_SetAssetQueue(provider, queue);
    struct CoopBridge* const coop = CoopBridge_New(queue, queue, NULL);
    CacheProvider_SetCoop(provider, coop);
    /* Every load goes through an assets table, as the client's does. */
    /* An assets table, attached to the build cache as App_AssetsInit does
     * (the map loads await their reference tables through it). */
    struct Assets* assets = Assets_New(ToriRS_TaskQueue_Triggers(queue));
    Dat2BuildCache_AttachAssets(bc, assets);
    AssetCache_RegisterLoaders(assets, provider);
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewFromDirectory(cache_dir);
    if( !disk )
    {
        printf("SKIP: stepped build: could not open dat2 disk cache at %s\n", cache_dir);
        ToriRS_TaskQueue_Free(queue);
        CoopBridge_Free(coop);
        ToriRS_IOBatch_Free(io);
        dat2_buildcache_free(bc);
        Assets_Free(assets);
        return;
    }

    struct RSCache profile;
    const char* profile_name = profile_name_for_cache_dir(cache_dir);
    if( !profile_name || !RSCache_ProfileByName(profile_name, &profile) )
    {
        printf("SKIP: stepped build: cache dir %s has no labelled profile\n", cache_dir);
        RSCache_Dat2DiskFree(disk);
        ToriRS_TaskQueue_Free(queue);
        CoopBridge_Free(coop);
        ToriRS_IOBatch_Free(io);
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

    /* Lumbridge's 3x3, every asset made resident by the load task (whose own
     * rebuild is the blocking one). */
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
    run_task(
        queue, io, px,
        CreateTask_WorldLoad(
            provider, builder, queue, chunks, count, zone_x, zone_z, 104, NULL, NULL, NULL));

    /* --- centerzone --- */
    srand(WB_TEST_SEED);
    WorldBuilder_RebuildCenterzone(builder, zone_x, zone_z, 104);
    struct WbState cz_blocking = wb_state(builder, world, scene);
    unsigned long long cz_light = wb_lighting_checksum(world, scene);
    TEST_ASSERT(world->load_complete, "blocking centerzone build is loaded");

    srand(WB_TEST_SEED);
    WorldBuilder_BuildBeginCenterzone(builder, zone_x, zone_z, 104);
    TEST_ASSERT(WorldBuilder_BuildActive(builder), "BuildBegin opens a build");
    TEST_ASSERT(world->load_complete, "BuildBegin only records: the world is untouched");
    int cz_units = wb_step_to_completion(builder);
    struct WbState cz_stepped = wb_state(builder, world, scene);
    TEST_ASSERT(world->load_complete, "stepped centerzone build is loaded");
    TEST_ASSERT(wb_state_same(&cz_stepped, &cz_blocking, "centerzone"), "stepped centerzone == blocking centerzone");
    TEST_ASSERT(
        wb_lighting_checksum(world, scene) == cz_light, "stepped lighting == blocking lighting");
    /* The pre-change blocking build's value on this cache (the bench prints
     * it): the refactor that the stepper shares must not have moved it. */
    if( strcmp(profile_name, "osrs239") == 0 )
        TEST_ASSERT(cz_light == 0x92f3c81632830f69ull, "blocking lighting == pre-change baseline");
    printf(
        "stepped: centerzone %d units, state %llx (blocking %llx), lighting %llx\n",
        cz_units,
        cz_stepped.total,
        cz_blocking.total,
        cz_light);

    /* NULL spent: one call runs the whole build. */
    srand(WB_TEST_SEED);
    WorldBuilder_BuildBeginCenterzone(builder, zone_x, zone_z, 104);
    TEST_ASSERT(WorldBuilder_BuildStep(builder, NULL, NULL) == 1, "NULL spent runs to completion");
    {
        struct WbState unsliced = wb_state(builder, world, scene);
        TEST_ASSERT(wb_state_same(&unsliced, &cz_blocking, "unsliced"), "unsliced step == blocking");
    }

    /* --- chunk list --- */
    srand(WB_TEST_SEED);
    WorldBuilder_RebuildChunklist(builder, chunks, count);
    struct WbState cl_blocking = wb_state(builder, world, scene);
    {
        /* The list is copied at Begin: scribbling over the caller's array
         * between steps must not reach the build. */
        int scratch[18];
        memcpy(scratch, chunks, sizeof(scratch));
        srand(WB_TEST_SEED);
        WorldBuilder_BuildBeginChunklist(builder, scratch, count);
        memset(scratch, 0xff, sizeof(scratch));
    }
    int cl_units = wb_step_to_completion(builder);
    struct WbState cl_stepped = wb_state(builder, world, scene);
    TEST_ASSERT(wb_state_same(&cl_stepped, &cl_blocking, "chunklist"), "stepped chunklist == blocking chunklist");
    TEST_ASSERT(cl_blocking.total != cz_blocking.total, "chunklist and centerzone windows differ");
    printf("stepped: chunklist %d units, state %llx (blocking %llx)\n", cl_units, cl_stepped.total,
        cl_blocking.total);

    /* --- instance --- */
    {
        int32_t zones[WORLD_MAP_TERRAIN_LEVELS * WORLD_INSTANCE_ZONES * WORLD_INSTANCE_ZONES];
        int32_t scratch[WORLD_MAP_TERRAIN_LEVELS * WORLD_INSTANCE_ZONES * WORLD_INSTANCE_ZONES];
        wb_test_instance_grid(zones);
        srand(WB_TEST_SEED);
        WorldBuilder_RebuildInstance(builder, zone_x, zone_z, 104, zones);
        struct WbState in_blocking = wb_state(builder, world, scene);
        TEST_ASSERT(world->entities.scenery.active_count > 0, "instance grid placed scenery");
        memcpy(scratch, zones, sizeof(scratch));
        srand(WB_TEST_SEED);
        WorldBuilder_BuildBeginInstance(builder, zone_x, zone_z, 104, scratch);
        memset(scratch, 0, sizeof(scratch));
        int in_units = wb_step_to_completion(builder);
        struct WbState in_stepped = wb_state(builder, world, scene);
        TEST_ASSERT(wb_state_same(&in_stepped, &in_blocking, "instance"), "stepped instance == blocking instance");
        printf("stepped: instance %d units, state %llx (blocking %llx)\n", in_units, in_stepped.total,
            in_blocking.total);
    }

    /* --- abort --- */
    {
        /* Points across every stage: before the first step, after the reset,
         * in terrain, in scenery, in End's early passes, in the mesh, in the
         * lighting, and on the last unit before the batch closes. */
        int const abort_at[] = { 0, 1, 4, 12, 20, 26, 34, cz_units - 1 };
        int const abort_count = (int)(sizeof(abort_at) / sizeof(abort_at[0]));
        size_t heap_after_first = 0;

        srand(WB_TEST_SEED);
        WorldBuilder_RebuildCenterzone(builder, zone_x, zone_z, 104);
        for( int rep = 0; rep < 4; rep++ )
        {
            for( int a = 0; a < abort_count; a++ )
            {
                int spent_calls = 0;
                int ran = 0;
                srand(WB_TEST_SEED);
                WorldBuilder_BuildBeginCenterzone(builder, zone_x, zone_z, 104);
                while( ran < abort_at[a] )
                {
                    int done = WorldBuilder_BuildStep(builder, wb_spent_always, &spent_calls);
                    ran++;
                    TEST_ASSERT(!done, "abort point lies inside the build");
                    if( done )
                        break;
                }
                if( !WorldBuilder_BuildActive(builder) )
                    continue;
                WorldBuilder_BuildAbort(builder);
                TEST_ASSERT(!WorldBuilder_BuildActive(builder), "abort leaves the builder idle");
                if( abort_at[a] > 0 && abort_at[a] < cz_units - 1 )
                    TEST_ASSERT(!world->load_complete, "a half-built world is not loaded");
                if( abort_at[a] == 0 )
                {
                    struct WbState untouched = wb_state(builder, world, scene);
                    TEST_ASSERT(
                        wb_state_same(&untouched, &cz_blocking, "abort at 0"),
                        "abort before the first step touches nothing");
                }

                srand(WB_TEST_SEED);
                WorldBuilder_BuildBeginCenterzone(builder, zone_x, zone_z, 104);
                wb_step_to_completion(builder);
                {
                    struct WbState rebuilt = wb_state(builder, world, scene);
                    TEST_ASSERT(
                        wb_state_same(&rebuilt, &cz_blocking, "after abort"),
                        "abort, then a complete build == blocking");
                }
                TEST_ASSERT(world->load_complete, "the build after an abort is loaded");
                /* The frame's end, as the client's: the renderer has read the
                 * build's zones (the static world's events are queued past
                 * the cap, and a kept zone's entries live until here). */
                ToriDraw_SceneFrameEnd(scene);
            }
            if( rep == 0 )
                heap_after_first = heap_in_use();
        }
        {
            size_t heap_end = heap_in_use();
            long growth_kb = (long)(heap_end - heap_after_first) / 1024;
            printf("stepped: abort repeats heap growth = %ld KB\n", growth_kb);
            /* Three further repeats of eight abort+rebuild pairs each; an
             * abort that leaked a build map (~1 MB a set) or the window copy
             * would show here many times over. */
            TEST_ASSERT(growth_kb < 256, "abort + rebuild repeats do not grow the heap");
        }
    }

    WorldBuilder_Free(builder);
    World_Free(world);
    VarPManager_Free(&varp);
    PlatformX_IO_Free(px);
    RSCache_Dat2DiskFree(disk);
    ToriRS_TaskQueue_Free(queue);
    CoopBridge_Free(coop);
    ToriRS_IOBatch_Free(io);
    dat2_buildcache_free(bc);
    Assets_Free(assets);
}

/* ------------------------------------------------------------------ */
/* Hot swap: a scene built beside the live one, then swapped in        */
/* ------------------------------------------------------------------ */

/* The scene view whose pool pair the staging builder takes: the background
 * rebuild's (app_world_job.c, APP_WORLD_STAGE_VIEW). */
#define WB_TEST_STAGE_VIEW (TORIDRAW_SCENE_POOL_VIEW_MAX - 1)

/* The static world as the scene's queue tells a retained renderer
 * (render/torirs_render.h): the zone events, and the per-element model loads
 * that must not be there. */
struct WbZoneStream
{
    int clears;
    int begins;
    int adds;
    int ends;
    int keeps;
    int drops;
    int presents;
    int model_loads;
    /* Every add inside its zone's BEGIN .. END, every BEGIN closed by an END
     * of the same zone before the next BEGIN. */
    bool whole;
};

/* Read the queue into `out`, and count in `seen` (one counter per element
 * slot, `seen_count` of them) every element a zone record names: an add, or
 * a kept zone's entry. */
static void
wb_zone_stream_read(
    struct ToriDraw_Scene* scene,
    struct WbZoneStream* out,
    unsigned char* seen,
    int seen_count)
{
    struct ToriDraw_EventQueue* eq = ToriDraw_SceneEvents(scene);
    bool open = false;
    int open_x = 0;
    int open_z = 0;
    uint32_t open_tag = 0u;

    memset(out, 0, sizeof(*out));
    out->whole = true;
    for( int i = 0; i < eq->count; i++ )
    {
        const struct ToriDraw_Event* ev = &eq->events[i];
        if( ev->kind == TORIDRAW_EVENT_WORLD_CLEAR )
            out->clears++;
        else if( ev->kind == TORIDRAW_EVENT_ZONE_BEGIN )
        {
            if( open )
                out->whole = false;
            open = true;
            open_x = ev->zone.x;
            open_z = ev->zone.z;
            open_tag = ev->zone.tag;
            out->begins++;
        }
        else if( ev->kind == TORIDRAW_EVENT_ZONE_MODEL_ADD )
        {
            if( !open || ev->zone.x != open_x || ev->zone.z != open_z || ev->zone.tag != open_tag )
                out->whole = false;
            out->adds++;
            if( ev->element_id >= 0 && ev->element_id < seen_count && seen[ev->element_id] < 255 )
                seen[ev->element_id]++;
        }
        else if( ev->kind == TORIDRAW_EVENT_ZONE_END )
        {
            if( !open || ev->zone.x != open_x || ev->zone.z != open_z || ev->zone.tag != open_tag )
                out->whole = false;
            open = false;
            out->ends++;
        }
        else if( ev->kind == TORIDRAW_EVENT_ZONE_KEEP )
        {
            struct ToriDraw_ZoneKeepEntry* entries = ToriDraw_SceneZoneKeepEntries(scene, ev);
            out->keeps++;
            for( int k = 0; k < ev->zone.keep_count; k++ )
            {
                int const id = entries[k].element_id;
                if( id >= 0 && id < seen_count && seen[id] < 255 )
                    seen[id]++;
            }
        }
        else if( ev->kind == TORIDRAW_EVENT_ZONE_DROP )
            out->drops++;
        else if( ev->kind == TORIDRAW_EVENT_WORLD_PRESENT )
            out->presents++;
        else if( ev->kind == TORIDRAW_EVENT_MODEL_LOAD )
            out->model_loads++;
    }
    if( open )
        out->whole = false;
}

/* Every live static element with a model is named by exactly one zone record
 * in `seen`, and no other element is. Returns the elements that are not so. */
static int
wb_zone_records_wrong(
    struct ToriDraw_Scene* scene,
    const unsigned char* seen,
    int seen_count,
    int* out_full)
{
    int wrong = 0;
    int full = 0;
    for( int id = 0; id < seen_count; id++ )
    {
        bool want = false;
        if( ToriDraw_SceneElementIsLive(scene, id) )
        {
            struct ToriDraw_SceneElement* el = ToriDraw_SceneElementGet(scene, id);
            want = el->pool == TORIDRAW_SCENE_POOL_STATIC && el->model.kind != TORIDRAWMK_NONE;
        }
        full += want ? 1 : 0;
        if( seen[id] != (want ? 1 : 0) )
            wrong++;
    }
    *out_full = full;
    return wrong;
}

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

/* Take one centrepiece in 90 out of the world, as LOC_DELs would. */
static void
wb_take_away(
    struct WorldBuilder* builder,
    int* count)
{
    enum
    {
        MAX = 64
    };
    struct World_EntityPool* pool = &builder->world->entities.scenery;
    struct WorldEntityFacet_GridPosition at[MAX];
    int seen = 0;
    int n = 0;

    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL && n < MAX;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery const* sc = World_EntityPoolGet(pool, i);

        if( sc->shape == 10 && seen++ % 90 == 7 )
            at[n++] = sc->grid_position;
    }
    for( int i = 0; i < n; i++ )
        WorldBuilder_ApplyLocChange(builder, at[i].x, at[i].z, at[i].level, -1, 10, 0);
    wb_drain_removed(builder->world, builder->scene);
    *count = n;
}

/* The renderer of a stream: the zones it was sent and has not yet up. */
struct WbStreamRenderer
{
    struct
    {
        int x;
        int z;
        uint32_t tag;
    } baking[256];
    int count;
};

/* Is any of zone `zone`'s ground still to come (its loc-less tiles too)? */
static bool
wb_stream_zone_waits(
    struct ToriDraw_Scene* scene,
    struct World* world,
    int zone,
    int size)
{
    for( int z = zone / size * 8; z < zone / size * 8 + 8; z++ )
        for( int x = zone % size * 8; x < zone % size * 8 + 8; x++ )
        {
            int const id = World_TerrainElementAt(world, x, z, 0);

            if( id >= 0 )
                return ToriDraw_SceneElementWaits(scene, id);
        }
    return false;
}

/*
 * Step `stage` to its end behind `builder`'s live world, land each zone as it is
 * finished, and be its renderer: some zones are up at once, others several turns
 * later. Between turns, what must hold on every frame of it.
 */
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

/* Zone `zone` of `maker`, made, as bytes, and read onto the live scene. */
static void
wb_zone_over(
    struct WorldBuilder* maker,
    struct WorldBuilder* builder,
    struct WorldRegionReader const* reader,
    int zone)
{
    struct ToriDraw_WireOut out;
    struct ToriDraw_WireIn in;

    WorldBuilder_ZoneMake(maker, zone);
    ToriDraw_WireOutGrow(&out, 1u << 16);
    WorldBuilder_ZonePut(maker, zone, &out);
    WorldBuilder_ZonePutDone(maker, zone);
    ToriDraw_WireIn(&in, out.base, out.at);
    WorldBuilder_ZoneGet(builder, &in, reader->map, reader->map_limit);
    ToriDraw_WireOutFree(&out);
}

static void
wb_stream_run(
    struct ToriDraw_Scene* scene,
    struct WorldBuilder* builder,
    struct WorldBuilder* maker,
    struct WorldRegionReader const* reader,
    struct WorldZoneQueue const* queue,
    int x_zones,
    int keep_old,
    int rep)
{
    enum
    {
        SIDE = 13,
        ZONES = SIDE * SIDE
    };
    struct World* world = builder->world;
    struct WbStreamRenderer renderer = { 0 };
    struct WbZoneStream sum = { 0 };
    bool older[ZONES];
    bool edge[ZONES];
    int const slots = TORIDRAW_SCENE_MAX_ELEMENTS;
    unsigned char* seen = calloc((size_t)slots, 1);
    int edges = 0;
    int seams = 0;
    int torn = 0;
    int undrawn = 0;
    int turns = 0;
    int building = 1;
    int made = 0;
    int full = 0;
    uint32_t dice = 0x9E3779B9u * (uint32_t)(rep + 1);

    assert(seen);
    sum.whole = true;
    for( int i = 0; i < ZONES; i++ )
    {
        int const x = i % SIDE * 8 + 4;
        int const z = i / SIDE * 8 + 4;
        int const id = World_TerrainElementAt(world, x, z, 0);

        edge[i] = ToriDraw_SceneStreamZoneIsEdge(scene, i);
        older[i] = id >= 0 && ToriDraw_SceneElementShown(scene, id) >= 0;
        edges += edge[i];
    }
    TEST_ASSERT(keep_old ? edges > 0 : edges == 0, "a moved window has the old one's edge in it");
    for( ; !ToriDraw_SceneStreamTurn(scene, SIDE / 2, SIDE / 2, 700) && turns < 4000; turns++ )
    {
        struct ToriDraw_EventQueue const* eq;
        struct WbZoneStream now;
        int left = 0;

        for( int i = 0; i < ZONES; i++ )
            left += ToriDraw_SceneStreamZoneIsEdge(scene, i);
        if( left != 0 && left != edges )
            torn++;
        for( int i = 0; i < ZONES; i++ )
        {
            if( older[i] && wb_stream_zone_waits(scene, world, i, SIDE) )
            {
                int const id = World_TerrainElementAt(world, i % SIDE * 8 + 4, i / SIDE * 8 + 4, 0);

                undrawn += id >= 0 && ToriDraw_SceneElementShown(scene, id) < 0;
            }
            if( left == 0 || older[i] || wb_stream_zone_waits(scene, world, i, SIDE) )
                continue;
            for( int n = 0; n < 9; n++ )
            {
                int const x = i % SIDE + n % 3 - 1;
                int const z = i / SIDE + n / 3 - 1;

                if( x >= 0 && z >= 0 && x < SIDE && z < SIDE && edge[x + z * SIDE] )
                    seams++;
            }
        }
        if( building )
            wb_zone_over(maker, builder, reader, queue->zones[made++]);
        building = made < queue->count;
        wb_zone_stream_read(scene, &now, seen, slots);
        sum.clears += now.clears;
        sum.begins += now.begins;
        sum.ends += now.ends;
        sum.keeps += now.keeps;
        sum.drops += now.drops;
        sum.presents += now.presents;
        sum.model_loads += now.model_loads;
        sum.whole = sum.whole && now.whole;
        eq = ToriDraw_SceneEvents(scene);
        for( int i = 0; i < eq->count; i++ )
        {
            struct ToriDraw_Event const* ev = &eq->events[i];

            if( ev->kind != TORIDRAW_EVENT_ZONE_END )
                continue;
            TEST_ASSERT(ev->zone.size == 1, "a zone sent into the drawn window says so");
            assert(renderer.count < 256);
            renderer.baking[renderer.count].x = ev->zone.x;
            renderer.baking[renderer.count].z = ev->zone.z;
            renderer.baking[renderer.count++].tag = ev->zone.tag;
        }
        for( int i = renderer.count - 1; i >= 0; i-- )
        {
            dice = dice * 1664525u + 1013904223u;
            if( building && (dice >> 24) % 5 != 0 )
                continue;
            ToriDraw_SceneStreamZoneUp(
                scene, renderer.baking[i].x, renderer.baking[i].z, renderer.baking[i].tag);
            renderer.baking[i] = renderer.baking[--renderer.count];
        }
        ToriDraw_SceneFrameEnd(scene);
    }
    {
        /* The last zones shown sent the last old ones away. */
        struct WbZoneStream last;

        wb_zone_stream_read(scene, &last, seen, slots);
        sum.drops += last.drops;
    }
    TEST_ASSERT(turns < 4000, "the stream comes to its end");
    TEST_ASSERT(torn == 0, "the old edge zones are replaced in one step");
    TEST_ASSERT(seams == 0, "no new zone is shown beside an old edge");
    TEST_ASSERT(undrawn == 0, "where an old zone stood there is always something drawn");
    TEST_ASSERT(sum.whole && sum.begins == sum.ends, "every zone is sent whole");
    TEST_ASSERT(sum.begins + sum.keeps == ZONES, "and each once, or kept");
    TEST_ASSERT(sum.model_loads == 0, "nothing is loaded the per-element way");
    TEST_ASSERT(
        sum.clears == (keep_old ? 0 : 1), "nothing of a walk's old window is cleared wholesale");
    TEST_ASSERT(sum.presents == 1, "the window moves once");
    TEST_ASSERT(
        sum.drops + sum.keeps == x_zones, "every zone of the old window is kept or dropped");
    TEST_ASSERT(keep_old ? sum.keeps > 0 : sum.keeps == 0, "zones the same in both are kept");
    if( rep < 2 )
    {
        TEST_ASSERT(
            wb_zone_records_wrong(scene, seen, slots, &full) == 0,
            "every new static element with a model is one zone record, sent or kept");
        TEST_ASSERT(full > 0, "the new scene has static elements with models");
        printf(
            "region swap (%s): %d turns, zones sent=%d kept=%d carried=%d, old edge zones=%d, old "
            "window %d zones\n",
            keep_old ? "beside" : "in place",
            turns,
            sum.begins,
            sum.keeps,
            ToriDraw_SceneStreamLast(scene).carried,
            edges,
            x_zones);
    }
    free(seen);
}

/*
 * WorldBuilder_RegionSwap on Lumbridge. World 1 holds scene X, built in place,
 * plus a player and an npc with their own dynamic elements. The region of Y is
 * built in a World and pools of its own -- world 1 unchanged between every unit
 * -- and swapped into world 1; Y's zones are then made and shown one by one,
 * with the test as the renderer that keeps zones (wb_stream_run). The end must be
 * what a build of Y in place leaves, the entities untouched, the old scene's
 * elements gone, and repeats must not grow the heap. The repeats alternate
 * between a region built beside, the old window's zones standing in, and one built
 * in the live world, with nothing left of the old; all but the first two take locs
 * away before their zones are made.
 */
void
test_world_builder_region_swap(void)
{
    const char* cache_dir = getenv("CACHE_DIR");
    if( !cache_dir )
        cache_dir = DEFAULT_CACHE_DIR;

    struct stat st;
    if( stat(cache_dir, &st) != 0 || !S_ISDIR(st.st_mode) )
    {
        printf("SKIP: region swap: cache dir not found: %s\n", cache_dir);
        return;
    }

    struct ToriRS_IOBatch* io = ToriRS_IOBatch_New();
    struct ToriRS_TaskQueue* queue = ToriRS_TaskQueue_New();
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider = dat2_buildcache_as_provider(bc);
    CacheProvider_SetAssetQueue(provider, queue);
    struct CoopBridge* const coop = CoopBridge_New(queue, queue, NULL);
    CacheProvider_SetCoop(provider, coop);
    /* Every load goes through an assets table, as the client's does. */
    /* An assets table, attached to the build cache as App_AssetsInit does
     * (the map loads await their reference tables through it). */
    struct Assets* assets = Assets_New(ToriRS_TaskQueue_Triggers(queue));
    Dat2BuildCache_AttachAssets(bc, assets);
    AssetCache_RegisterLoaders(assets, provider);
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewFromDirectory(cache_dir);
    if( !disk )
    {
        printf("SKIP: region swap: could not open dat2 disk cache at %s\n", cache_dir);
        ToriRS_TaskQueue_Free(queue);
        CoopBridge_Free(coop);
        ToriRS_IOBatch_Free(io);
        dat2_buildcache_free(bc);
        Assets_Free(assets);
        return;
    }

    struct RSCache profile;
    const char* profile_name = profile_name_for_cache_dir(cache_dir);
    if( !profile_name || !RSCache_ProfileByName(profile_name, &profile) )
    {
        printf("SKIP: region swap: cache dir %s has no labelled profile\n", cache_dir);
        RSCache_Dat2DiskFree(disk);
        ToriRS_TaskQueue_Free(queue);
        CoopBridge_Free(coop);
        ToriRS_IOBatch_Free(io);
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
    run_task(
        queue, io, px,
        CreateTask_WorldLoad(
            provider, builder, queue, chunks, count, zone_x, zone_z, 104, NULL, NULL, NULL));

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
    unsigned long long const entities = wb_entity_checksum(world);

    /* The reference: Y built in place, by the stepped build the swap uses. */
    srand(WB_TEST_SEED);
    WorldBuilder_BuildBeginCenterzone(builder, zone_y_x, zone_z, 104);
    wb_step_to_completion(builder);
    struct WbState const y_in_place = wb_state(builder, world, scene);
    unsigned long long const y_light = wb_lighting_checksum(world, scene);
    int const live_one_scene = ToriDraw_SceneElementLiveCount(scene);
    int const y_static = ToriDraw_ScenePoolCount(scene, TORIDRAW_SCENE_POOL_STATIC);
    int const y_scenery = world->entities.scenery.active_count;
    /* And the blocking build of Y, which must agree with the stepped one. */
    srand(WB_TEST_SEED);
    WorldBuilder_RebuildCenterzone(builder, zone_y_x, zone_z, 104);
    {
        struct WbState const y_blocking = wb_state(builder, world, scene);
        TEST_ASSERT(wb_state_same(&y_blocking, &y_in_place, "Y blocking"), "Y: blocking == stepped");
    }

    size_t heap_after_first = 0;
    for( int rep = 0; rep < 10; rep++ )
    {
        int const keep_old = (rep % 2) == 0;
        int taken_count = 0;
        int x_zones;

        /* X in place in world 1: the zones it sends or keeps are the drawn
         * window the swap must retire. */
        ToriDraw_SceneFrameEnd(scene);
        srand(WB_TEST_SEED);
        WorldBuilder_RebuildCenterzone(builder, zone_x, zone_z, 104);
        struct WbState const x_state = wb_state(builder, world, scene);
        TEST_ASSERT(x_state.total != y_in_place.total, "X and Y are different scenes");
        int const live_x = ToriDraw_SceneElementLiveCount(scene);
        {
            struct WbZoneStream xs;
            wb_zone_stream_read(scene, &xs, NULL, 0);
            x_zones = xs.begins + xs.keeps;
            TEST_ASSERT(xs.presents == 1, "X in place: one window presented");
            TEST_ASSERT(xs.whole && xs.begins == xs.ends, "X in place: every zone sent whole");
            TEST_ASSERT(x_zones > 0, "X in place: its window has zones");
        }

        /* Y's region in a World and a scene of its own, as bytes, read beside
         * what is drawn of X, or once that is gone. */
        struct ToriDraw_Scene* maker_scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
        struct World* maker_world = World_New();
        struct WorldBuilder* maker = WorldBuilder_New(maker_world, provider, maker_scene, &varp);
        struct World* stage_world = World_New();
        struct WorldBuilder* stage = WorldBuilder_New(stage_world, provider, scene, &varp);
        struct WorldRegionReader reader = { 0 };
        struct WorldZoneQueue queue_y = { 0 };
        struct ToriDraw_WireOut region;
        WorldBuilder_SetSceneView(maker, WB_TEST_STAGE_VIEW);
        ToriDraw_SceneSetDeferredPool(maker_scene, maker->static_pool);
        /* The sequences the live scene has. */
        wb_same_animations(maker_scene, scene);
        WorldBuilder_SetSceneView(stage, WB_TEST_STAGE_VIEW);
        ToriDraw_SceneSetDeferredPool(scene, stage->static_pool);
        ToriDraw_SceneFrameEnd(scene);
        if( !keep_old )
            WorldBuilder_PictureDrop(builder);
        srand(WB_TEST_SEED);
        WorldBuilder_BuildBeginCenterzone(maker, zone_y_x, zone_z, 104);
        WorldBuilder_BuildModelsLate(maker);
        WorldBuilder_BuildApart(maker);
        {
            int spent_calls = 0;
            int units = 0;
            int live_unchanged = 1;
            while( !WorldBuilder_RegionComplete(maker) )
            {
                int const ended = WorldBuilder_BuildStep(maker, wb_spent_always, &spent_calls);

                TEST_ASSERT(!ended, "the region is complete before the build is");
                if( ++units % 16 == 0 && keep_old )
                {
                    struct WbState const now = wb_state(builder, world, scene);
                    if( now.total != x_state.total || wb_entity_checksum(world) != entities )
                        live_unchanged = 0;
                }
            }
            ToriDraw_WireOutGrow(&region, 1u << 20);
            WorldBuilder_RegionPut(maker, &region);
            WorldRegionReader_Begin(&reader, stage, region.base, region.at);
            while( WorldRegionReader_Next(&reader) != WORLD_REGION_READ_DONE )
            {
                WorldRegionReader_Step(&reader, 1000);
                if( keep_old )
                {
                    struct WbState const now = wb_state(builder, world, scene);
                    if( now.total != x_state.total || wb_entity_checksum(world) != entities )
                        live_unchanged = 0;
                }
            }
            ToriDraw_WireOutFree(&region);
            TEST_ASSERT(
                live_unchanged, "the live world is untouched while the region is built and read");
        }
        {
            struct WbZoneStream ds;
            wb_zone_stream_read(scene, &ds, NULL, 0);
            TEST_ASSERT(
                ds.begins == 0 && ds.adds == 0 && ds.keeps == 0 && ds.presents == 0 &&
                    ds.model_loads == 0,
                "the renderer hears nothing of a region being built");
            TEST_ASSERT(
                ds.clears == !keep_old, "but that its old picture goes, where it is to go first");
        }

        WorldBuilder_RegionSwap(builder, stage, &queue_y);
        ToriDraw_SceneSetDeferredPool(scene, -1);
        TEST_ASSERT(world->load_complete, "the live world is loaded as soon as its region is in");
        TEST_ASSERT(
            wb_entity_checksum(world) == entities, "the entity pools are untouched by the swap");
        TEST_ASSERT(
            ToriDraw_SceneElementIsLive(scene, player_element), "the player's element survived");
        TEST_ASSERT(ToriDraw_SceneElementIsLive(scene, npc_element), "the npc's element survived");
        TEST_ASSERT(
            world->entities.scenery.active_count == y_scenery,
            "every record of Y is there before any zone is");
        /* The game changes the world before its zones are made: what it takes
         * away is still what lights the locs beside it. */
        if( rep >= 2 )
            wb_take_away(builder, &taken_count);

        wb_stream_run(scene, builder, maker, &reader, &queue_y, x_zones, keep_old, rep);
        ToriMem_Free(ToriMem_Scene(), queue_y.zones);
        WorldRegionReader_End(&reader);
        WorldBuilder_BuildAbort(maker);
        WorldBuilder_Free(maker);
        World_Free(maker_world);
        ToriDraw_SceneFree(maker_scene);

        TEST_ASSERT(!ToriDraw_SceneStreamOpen(scene), "the stream ends when every zone is shown");
        while( ToriDraw_SceneGraveyardDrain(scene, 4096) > 0 )
            ;
        TEST_ASSERT(
            ToriDraw_ScenePoolCount(scene, stage->static_pool) == 0,
            "nothing of it is left on its way");
        WorldBuilder_Free(stage);
        World_Free(stage_world);
        if( rep < 2 )
        {
            struct WbState const swapped = wb_state(builder, world, scene);
            TEST_ASSERT(
                wb_state_same(&swapped, &y_in_place, "streamed"), "streamed Y == Y built in place");
            TEST_ASSERT(
                wb_lighting_checksum(world, scene) == y_light, "streamed lighting == in place");
            TEST_ASSERT(
                ToriDraw_SceneElementLiveCount(scene) == live_one_scene,
                "the old scene's elements are gone: one scene's worth resident");
            TEST_ASSERT(
                ToriDraw_ScenePoolCount(scene, TORIDRAW_SCENE_POOL_STATIC) == y_static,
                "the live static pool holds exactly the new scene");
        }
        else
        {
            /* The same taken from Y built in place. */
            struct WbState const changed = wb_state(builder, world, scene);
            unsigned long long const changed_light = wb_lighting_checksum(world, scene);
            int again = 0;

            srand(WB_TEST_SEED);
            WorldBuilder_RebuildCenterzone(builder, zone_y_x, zone_z, 104);
            wb_take_away(builder, &again);
            {
                struct WbState const in_place = wb_state(builder, world, scene);

                TEST_ASSERT(taken_count > 0 && again == taken_count, "locs were taken away");
                TEST_ASSERT(
                    wb_state_same(&changed, &in_place, "changed"),
                    "taken before its zone == taken after");
                TEST_ASSERT(
                    wb_lighting_checksum(world, scene) == changed_light,
                    "and nothing beside it is lit otherwise");
            }
        }
        ToriDraw_SceneFrameEnd(scene);
        /* As the client does when a world is whole (app_world_stream.c). */
        ToriMem_PoolTrim(ToriMem_Worlds(), 0);
        /* After each kind, more than twice: a loc's record is at its element's index, and
         * by then both windows have been at both ends of the ids. */
        if( rep == 7 )
            heap_after_first = heap_in_use();
    }
    {
        long const growth_kb = (long)(heap_in_use() - heap_after_first) / 1024;
        printf("region swap: repeats heap growth = %ld KB\n", growth_kb);
        TEST_ASSERT(growth_kb < 256, "build X, stream Y in: repeats do not grow the heap");
    }

    /* Abort mid-build: the staging pool's elements go with it, and the live
     * scene is still X. */
    {
        srand(WB_TEST_SEED);
        WorldBuilder_RebuildCenterzone(builder, zone_x, zone_z, 104);
        struct WbState const x_state = wb_state(builder, world, scene);
        int const live_x = ToriDraw_SceneElementLiveCount(scene);
        struct World* stage_world = World_New();
        struct WorldBuilder* stage = WorldBuilder_New(stage_world, provider, scene, &varp);
        int spent_calls = 0;
        WorldBuilder_SetSceneView(stage, WB_TEST_STAGE_VIEW);
        ToriDraw_SceneSetDeferredPool(scene, stage->static_pool);
        WorldBuilder_BuildBeginCenterzone(stage, zone_y_x, zone_z, 104);
        for( int u = 0; u < 40; u++ )
            (void)WorldBuilder_BuildStep(stage, wb_spent_always, &spent_calls);
        TEST_ASSERT(ToriDraw_ScenePoolCount(scene, stage->static_pool) > 0, "mid-build, the staging pool holds elements");
        /* While a staging build is open, the live builder's loc changes land:
         * its build holds no scene batch (g_wb_batch_build). */
        WorldBuilder_ApplyLocChange(builder, 10, 10, 0, -1, 10, 0);
        WorldBuilder_BuildAbort(stage);
        ToriDraw_SceneClearPool(scene, stage->static_pool);
        ToriDraw_SceneClearPool(scene, stage->dynamic_pool);
        ToriDraw_SceneSetDeferredPool(scene, -1);
        WorldBuilder_Free(stage);
        World_Free(stage_world);
        TEST_ASSERT(ToriDraw_SceneElementLiveCount(scene) <= live_x, "an aborted staging build leaves no element behind");
        (void)x_state;
    }

    WorldBuilder_Free(builder);
    World_Free(world);
    VarPManager_Free(&varp);
    PlatformX_IO_Free(px);
    RSCache_Dat2DiskFree(disk);
    ToriRS_TaskQueue_Free(queue);
    CoopBridge_Free(coop);
    ToriRS_IOBatch_Free(io);
    dat2_buildcache_free(bc);
    Assets_Free(assets);
}
