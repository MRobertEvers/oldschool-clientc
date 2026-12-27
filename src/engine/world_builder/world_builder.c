#include "telemetry/telemetry.h"
#include "world_builder.h"
#include "world/worldview.h"
#include "engine/world_builder/scenery_element.h"
#include "mem/torirs_mem.h"
#include "toridraw_element_id.h"

#include "blendmap.h"
#include "world/map/collision_map.h"
#include "contour_ground_queue.u.c"
#include "decor_buildmap.h"
#include "painters/painters.h"
#include "painters/scene_occluders.h"
#include "flag_map.h"
#include "world/map/heightmap.h"
#include "lightmap.h"
#include "world/map/minimap.h"
#include "occluder_buildmap.h"
#include "overlaymap.h"
#include "shademap.h"
#include "modelfacts/modelfacts.h"
#include "sharelight_map.h"
#include "terrain_shapemap.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_shared_model.h"
#include "toridraw_wire.h"
#include "engine/toridraw_model_from_torirs.h"
#include <rscache.h>

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* The game thread's texture wants table (ToriDraw_ModelNoteTextureWants), for
 * a build that runs where that table is: a world rebuild's worker half builds
 * with it off and its client notes the models it reads. */
static void
world_builder_note_texture_wants(
    struct WorldBuilder const* builder,
    struct ToriDraw_Model const* model)
{
    if( builder->note_texture_wants )
        ToriDraw_ModelNoteTextureWants(model);
}

/* TORIRS_REBUILD_TIMING=1: per-phase wall-clock of a scene rebuild on stderr.
 * The helpers live above the .u.c includes so the scenery pass can charge its
 * model-build time to the same accumulators. */
static double
wb_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* Telemetry's rebuild_timing source (alias TORIRS_REBUILD_TIMING). */
static int
wb_timing_on(void)
{
    return TORI_TELEM_ON(REBUILD_TIMING);
}

/* The same two, for the load task that wraps a rebuild: its span starts at
 * the first map read and ends here, and the two readings belong on one line. */
double
WorldBuilder_TimingNowMs(void)
{
    return wb_now_ms();
}

int
WorldBuilder_TimingOn(void)
{
    return wb_timing_on();
}

/*
 * Scenery model heap census (TORIRS_SCENERY_CENSUS=1, builder->stats.census_*).
 * Splits the scene's model bytes into the part that is irreducible -- one
 * prototype per distinct (id, shape, rotation), plus every placement-dependent
 * model -- and the part that is pure duplication, i.e. the per-placement
 * ToriDraw_ModelCopy of a shareable prototype that nothing ever mutates. `dup`
 * is what refcounting the shareable path would hand back.
 */

/*
 * The one stepped build on THIS thread (WorldBuilder_BuildBegin* until it
 * completes or aborts), NULL when none is: a second may not begin here. Per
 * thread, like the world arenas: the worker's half builds a World, scene and
 * builder of its own beside the game thread's, and they share nothing a build
 * writes, so the rule is "one at a time per thread", and a process-wide
 * pointer written from two threads was itself a race. What keeps the worker
 * to one is the conversation order: a superseded REBUILD's conversation is
 * closed before the next is opened (taskworker_threaded_let_go), and the
 * worker frees its half -- aborting the build -- before it reads the OPEN.
 */
static _Thread_local struct WorldBuilder const* g_wb_build_inflight;

/*
 * The stepped build holding the scene's BUILD IN PLACE open across steps
 * (ToriDraw_SceneWorldBegin .. End), NULL when none is. Every view builds
 * into one shared ToriDraw_Scene, and while a build is open every element
 * model assigned anywhere -- another view's deck, a loc change -- waits for
 * the End instead of loading on its own. So while this is set no other build
 * may run and no loc change may land, and the blocking entry points and
 * WorldBuilder_ApplyLocChange assert it.
 *
 * Only a build into view 0's static pool opens the build
 * (world_builder_batch_begin). A build into any other pool -- a deck, or the
 * background rebuild's staging scene -- never does, and leaves every other
 * builder free to work while it steps: the live scene's loc lane, its varp
 * remorphs and its placeholders keep running against the scene on screen.
 */
static struct WorldBuilder const* g_wb_batch_build;

static int
wb_census_on(void)
{
    static int v = -1;
    if( v < 0 )
    {
        const char* e = getenv("TORIRS_SCENERY_CENSUS");
        v = (e && *e && *e != '0') ? 1 : 0;
    }
    return v;
}

/* Cached env-flag probes for the per-model / per-tile debug hooks below.
 * getenv() in those loops was the single hottest symbol of a whole rebuild
 * (__findenv_locked walks the environment list on every call — ~8k models and
 * ~43k tiles per scene paid it each time). The debug knobs stay usable; they
 * are simply read once per process like TORIRS_ZBUFFER_LOCS already was. */
static int
wb_env_on(
    const char* name,
    int* cache)
{
    if( *cache < 0 )
        *cache = getenv(name) != NULL;
    return *cache;
}

static int g_wb_env_scenery_dbg = -1;
static int g_wb_env_strip_tex = -1;
static int g_wb_env_no_face_clone = -1;

#define WB_ENV_SCENERY_DEBUG() wb_env_on("TORIRS_SCENERY_DEBUG", &g_wb_env_scenery_dbg)
#define WB_ENV_STRIP_TEXTURES() wb_env_on("TORIRS_STRIP_TEXTURES", &g_wb_env_strip_tex)
/* TORIRS_NO_FACE_CLONE=1 puts every half-shared placement back to building its
 * own model before handing the faces over. The A/B the clone was measured
 * with, and the first thing to try if a scene ever looks wrong only when
 * placements repeat. */
#define WB_ENV_NO_FACE_CLONE() wb_env_on("TORIRS_NO_FACE_CLONE", &g_wb_env_no_face_clone)

/* TORIRS_ZBUFFER_LOCS (world_scenery.u.c) and TORIRS_TILEDATA
 * (world_terrain.u.c), read once like the switches above. */
static int g_wb_env_zbuffer_locs = -1;
static int g_wb_env_tiledata_probed;
static char const* g_wb_env_tiledata;

static int
wb_env_zbuffer_locs(void)
{
    if( g_wb_env_zbuffer_locs < 0 )
    {
        char const* env = getenv("TORIRS_ZBUFFER_LOCS");
        g_wb_env_zbuffer_locs = (env && *env && *env != '0') ? 1 : 0;
    }
    return g_wb_env_zbuffer_locs;
}

static char const*
wb_env_tiledata(void)
{
    if( !g_wb_env_tiledata_probed )
    {
        g_wb_env_tiledata = getenv("TORIRS_TILEDATA");
        g_wb_env_tiledata_probed = 1;
    }
    return g_wb_env_tiledata;
}

/*
 * THE LOW-MEMORY BUILD (WorldBuilder::lowmem, the revision's [lowmem] row).
 *
 * A tile's settings byte (the reference's mapl): the build's flag map while it
 * lives, the world's persisted copy after it (the terrain mesh runs after
 * world_builder_end_passes frees the map).
 */
static int
wb_tile_settings(
    struct WorldBuilder* builder,
    int x,
    int z,
    int level)
{
    if( builder->flag_map )
        return flag_map_get(builder->flag_map, x, z, level);
    return World_TileFlagGet(builder->world, x, z, level);
}

int
WorldBuilder_LowmemSkips(
    struct ToriRS_LowMem const* lowmem,
    int level_only,
    int built_level,
    int level,
    uint8_t settings,
    uint8_t settings_level0,
    uint8_t settings_level1,
    int is_loc)
{
    int link_l1;

    assert(lowmem);
    assert(level >= 0);
    assert(level < WORLD_MAP_TERRAIN_LEVELS);
    if( !lowmem->on )
        return 0;
    if( (settings & RSCACHE_FLOFLAG_FORCE_HIGH_DETAIL) != 0 )
    {
        if( is_loc )
        {
            if( lowmem->loc_high_detail_skip )
                return 1;
        }
        else if( lowmem->floor_high_detail == TORIRS_LOWMEM_FLOOR_SKIP )
            return 1;
        else if(
            lowmem->floor_high_detail == TORIRS_LOWMEM_FLOOR_SKIP_UNLESS_BRIDGE &&
            (settings_level0 & RSCACHE_FLOFLAG_LINK_BELOW) == 0 )
            return 1;
    }
    if( level_only )
    {
        /* ClientBuild.getVisBelowLevel: the level the tile draws at. */
        link_l1 = (settings_level1 & RSCACHE_FLOFLAG_LINK_BELOW) != 0;
        if( RSCache_MapFloorVisBelowDrawLevel(settings, level, link_l1) != built_level )
            return 1;
    }
    return 0;
}

/*
 * Whether the floor at (x, z, level) is left unbuilt (WorldBuilder_LowmemSkips):
 *  - a 0x10 ("high detail") tile under floor_high_detail -- 2004 always
 *    (ClientBuild.finishBuild 885), Old School unless level 0 of the column
 *    is a bridge (deob rl4 664 / Statics 31195: flags[0] & 0x2);
 *  - under build_current_level, a tile that does not draw at the player's
 *    level (ClientBuild.finishBuild 885: getVisBelowLevel != minusedlevel).
 */
static int
world_builder_lowmem_skips_floor(
    struct WorldBuilder* builder,
    int x,
    int z,
    int level)
{
    if( !builder->lowmem.on )
        return 0;
    return WorldBuilder_LowmemSkips(
        &builder->lowmem,
        builder->lowmem_level_only,
        builder->lowmem_level,
        level,
        (uint8_t)wb_tile_settings(builder, x, z, level),
        (uint8_t)wb_tile_settings(builder, x, z, 0),
        (uint8_t)wb_tile_settings(builder, x, z, 1),
        0);
}

/*
 * Whether a map loc anchored at (x, z, level) is not placed at all -- no
 * collision, no model (ClientBuild.addLoc 480 returns before either): a 0x10
 * tile under loc_high_detail_skip, or a tile off the player's level under
 * build_current_level. Old School places every loc (deob class454 has no
 * such test). Build-time only: a loc change has its own rule.
 */
static int
world_builder_lowmem_skips_loc(
    struct WorldBuilder* builder,
    int x,
    int z,
    int level)
{
    if( !builder->lowmem.on || builder->scenery_runtime_spawn )
        return 0;
    return WorldBuilder_LowmemSkips(
        &builder->lowmem,
        builder->lowmem_level_only,
        builder->lowmem_level,
        level,
        (uint8_t)wb_tile_settings(builder, x, z, level),
        (uint8_t)wb_tile_settings(builder, x, z, 0),
        (uint8_t)wb_tile_settings(builder, x, z, 1),
        1);
}

/*
 * At a build's start: does build_current_level hold for it? Not when the rule
 * is off, and not when the build covers one of the revision's exempt squares
 * (Client.mapBuild 5913: ClientBuild.lowMem = false for 33,71..73, and
 * World.fillBaseLevel(0)).
 */
static void
world_builder_lowmem_decide(struct WorldBuilder* builder)
{
    struct ToriRS_LowMem const* lm = &builder->lowmem;
    struct World* world = builder->world;

    builder->lowmem_level_only = 0;
    if( !lm->on || !lm->build_current_level )
        return;
    assert(builder->lowmem_level >= 0);
    assert(builder->lowmem_level < WORLD_MAP_TERRAIN_LEVELS);
    for( int i = 0; i < lm->full_build_square_count; i++ )
    {
        int square_x = lm->full_build_squares[i] >> 8;
        int square_z = lm->full_build_squares[i] & 0xFF;
        if( square_x >= world->_chunk_sw_x && square_x <= world->_chunk_ne_x &&
            square_z >= world->_chunk_sw_z && square_z <= world->_chunk_ne_z )
            return;
    }
    builder->lowmem_level_only = 1;
}

int
WorldBuilder_LowmemLevelBuilt(struct WorldBuilder const* builder)
{
    assert(builder);
    return builder->lowmem_level_only ? builder->lowmem_level : -1;
}

#include "edit/world_edit_hooks.h"

// clang-format off
/* Whether the build stands where its locs' placing begins. */
static int
world_builder_before_scenery(struct WorldBuilderBuild const* b)
{
    return b->stage == WORLD_BUILD_STAGE_SCENERY && b->stage_unit == 0;
}

/* The window a stepped build walks, below; the zones ask it too. */
static void
world_builder_build_square(
    struct WorldBuilder const* builder,
    int index,
    int* mapx,
    int* mapz);

static bool
scene_in_bounds(
    struct WorldBuilder* builder,
    int scene_x,
    int scene_z);

#include "world_zone_facts.u.c"
#include "world_terrain.u.c"
#include "world_collision.u.c"
#include "world_scenery.u.c"
#include "world_sharelight.u.c"
#include "world_zone_build.u.c"
#include "log/torirs_log.h"
// clang-format on

/*
 * Placements a multiloc hid (-1): struct WorldBuilderHiddenLoc
 * (world_builder.h) says why they are kept. The live remorph
 * (app_varp_transforms.c) walks the scenery pool, and a placement a -1 rung
 * skipped is not in it, so without this list a statue hidden once stayed gone
 * until the scene rebuilt -- Recruitment Drive's Lady Table room hides one of
 * its twelve while you memorise, and the answer statue never came back.
 *
 * A rebuild forgets them all (the build records its own again), and any loc
 * change on the same tile and layer forgets that one -- a LOC_DEL or a
 * different loc there means the hidden placement is no longer what the scene
 * holds.
 */
static int
world_builder_hidden_find_at(
    struct WorldBuilder const* builder,
    int scene_x,
    int scene_z,
    int level,
    int shape)
{
    int layer = World_LocShapeToLayer(shape);

    assert(builder);
    for( int i = 0; i < builder->hidden_loc_count; i++ )
    {
        struct WorldBuilderHiddenLoc const* r = &builder->hidden_locs[i];
        if( r->scene_x == scene_x && r->scene_z == scene_z && r->level == level &&
            World_LocShapeToLayer(r->shape) == layer )
            return i;
    }
    return -1;
}

static void
world_builder_hidden_clear(struct WorldBuilder* builder)
{
    assert(builder);
    builder->hidden_loc_count = 0;
}

static void
world_builder_hidden_forget_at(
    struct WorldBuilder* builder,
    int scene_x,
    int scene_z,
    int level,
    int shape)
{
    int layer = World_LocShapeToLayer(shape);
    int kept = 0;

    assert(builder);
    for( int i = 0; i < builder->hidden_loc_count; i++ )
    {
        struct WorldBuilderHiddenLoc* r = &builder->hidden_locs[i];
        if( r->scene_x == scene_x && r->scene_z == scene_z && r->level == level &&
            World_LocShapeToLayer(r->shape) == layer )
            continue;
        builder->hidden_locs[kept++] = *r;
    }
    builder->hidden_loc_count = kept;
}

static void
world_builder_hidden_note(
    struct WorldBuilder* builder,
    int scene_x,
    int scene_z,
    int level,
    int loc_id,
    int shape,
    int angle)
{
    struct WorldBuilderHiddenLoc* r;

    assert(builder);
    world_builder_hidden_forget_at(builder, scene_x, scene_z, level, shape);
    if( builder->hidden_loc_count == builder->hidden_loc_capacity )
    {
        int capacity = builder->hidden_loc_capacity ? builder->hidden_loc_capacity * 2 : 32;
        struct WorldBuilderHiddenLoc* items = ToriMem_Realloc(
            ToriMem_Scene(), builder->hidden_locs, (size_t)capacity * sizeof(*items));
        assert(items);
        builder->hidden_locs = items;
        builder->hidden_loc_capacity = capacity;
    }
    r = &builder->hidden_locs[builder->hidden_loc_count++];
    memset(r, 0, sizeof(*r));
    r->scene_x = scene_x;
    r->scene_z = scene_z;
    r->level = level;
    r->loc_id = loc_id;
    r->shape = shape;
    r->angle = angle;
    /* The loctype's own menu until a zone change stamps its pair on it. */
    r->op_flags = 0x1f;
}

static void
world_builder_hidden_release(struct WorldBuilder* builder)
{
    assert(builder);
    ToriMem_Free(ToriMem_Scene(), builder->hidden_locs);
    builder->hidden_locs = NULL;
    builder->hidden_loc_count = 0;
    builder->hidden_loc_capacity = 0;
}

int
WorldBuilder_HiddenLocCount(struct WorldBuilder const* builder)
{
    assert(builder);
    return builder->hidden_loc_count;
}

struct WorldBuilderHiddenLoc const*
WorldBuilder_HiddenLocGet(
    struct WorldBuilder const* builder,
    int index)
{
    assert(builder);
    assert(index >= 0);
    assert(index < builder->hidden_loc_count);
    return &builder->hidden_locs[index];
}

int
WorldBuilder_HiddenLocSetOps(
    struct WorldBuilder* builder,
    int scene_x,
    int scene_z,
    int level,
    int shape,
    int op_flags,
    char const ops[5][WORLD_BUILDER_HIDDEN_LOC_OP_LEN])
{
    int i;
    struct WorldBuilderHiddenLoc* r;

    assert(builder);
    assert(ops);
    i = world_builder_hidden_find_at(builder, scene_x, scene_z, level, shape);
    if( i < 0 )
        return 0;
    r = &builder->hidden_locs[i];
    r->op_flags = op_flags & 0x1f;
    for( int op = 0; op < 5; op++ )
        snprintf(r->ops[op], sizeof(r->ops[op]), "%s", ops[op]);
    return 1;
}

static void
world_builder_free_transient_maps(struct WorldBuilder* builder)
{
    assert(builder);
    if( builder->blendmap )
        blendmap_free(builder->blendmap);
    if( builder->overlaymap )
        overlaymap_free(builder->overlaymap);
    if( builder->terrain_shapemap )
        terrain_shape_map_free(builder->terrain_shapemap);
    if( builder->decor_buildmap )
        decor_buildmap_free(builder->decor_buildmap);
    if( builder->lightmap )
        lightmap_free(builder->lightmap);
    if( builder->sharelight_map )
        sharelight_map_free(builder->sharelight_map);
    if( builder->shademap )
        shademap2_free(builder->shademap);
    if( builder->flag_map )
        flag_map_free(builder->flag_map);
    if( builder->occluder_buildmap )
        occluder_buildmap_free(builder->occluder_buildmap);
    contour_ground_q_free(&builder->contour_ground_queue);
    slh_release(&builder->slh);
    world_zones_release(&builder->zones);
    world_zone_final_release(&builder->zone_final);
    memset(&builder->model_ask, 0, sizeof(builder->model_ask));
    builder->blendmap = NULL;
    builder->overlaymap = NULL;
    builder->terrain_shapemap = NULL;
    builder->decor_buildmap = NULL;
    builder->lightmap = NULL;
    builder->sharelight_map = NULL;
    builder->shademap = NULL;
    builder->flag_map = NULL;
    builder->occluder_buildmap = NULL;
}

/* After ClearPool(STATIC), only DYNAMIC elements should remain. Orphans —
 * DYNAMIC elements whose world entity was released without a drained
 * EntityRemoved — survive ClearPool, stay off the free list, and force the
 * high-water mark up on every denser rebuild until the scene's element
 * space (TORIDRAW_SCENE_MAX_ELEMENTS) is exhausted. Reclaim them before the new static build allocates. */
static void
world_builder_mark_element_keep(
    uint8_t* keep,
    int element_id)
{
    int const index = ToriDraw_ElementIndexOfRaw(element_id);

    if( index >= 0 && index < TORIDRAW_SCENE_MAX_ELEMENTS )
        keep[index] = 1;
}

/*
 * Claim `element_id` for one entity, and break the claim if somebody already
 * holds it.
 *
 * A scene element has exactly one owner. Element ids are RECYCLED, and three
 * subsystems act on the owner's id every frame: the model
 * (EntitySpotanim), the deferred animation bind (AppSeqBindPending) and the
 * POSITION, which is written straight from the owning entity. So two entities
 * holding one id do not merely confuse a lookup -- they fight over the element,
 * and the loser is dragged around wearing the winner's model. That is what
 * "I called my familiar and the Queen's model followed me, and her head moved
 * with me" is: one element, two claimants.
 *
 * Resolved in favour of the FIRST entity seen, because it is the one the
 * element's current contents were built for; the later claimant is reset to
 * "no element", which every consumer already treats as "draw and update
 * nothing" rather than as a wrong target. An entity pointing at an id that is
 * not live is cleared for the same reason -- it can only become a false claim
 * the moment that id is handed out again.
 *
 * Deliberately a repair rather than an assert: this runs on the map rebuild,
 * which is when the client can least afford to die, and a silently wrong owner
 * is far worse than one entity missing its model for a frame. It reports every
 * repair, because a repair here means some producer let the two references
 * diverge and that producer is still the real defect.
 */
static void
world_builder_claim_element(
    struct ToriDraw_Scene* scene,
    int* claimed_by,
    uint8_t* keep,
    int* element_id_field,
    int owner_tag)
{
    int const id = *element_id_field;
    /*
     * claimed_by[] and keep[] are indexed by the SCENE index, and the id
     * carries its kind in the top four bits -- so both the bound test and the
     * two subscripts have to mask. Testing the raw id against the element
     * count instead read every tagged id as out of range, and a player's id is
     * 0x3xxxxxxx: on the first map rebuild every player and npc was declared
     * to reference a dead element and had its element_id cleared, which is
     * "the movers vanished on a rebuild".
     */
    int const index = ToriDraw_ElementIndexOfRaw(id);

    if( id < 0 )
        return;
    if( index >= TORIDRAW_SCENE_MAX_ELEMENTS || !ToriDraw_SceneElementIsLive(scene, id) )
    {
        TORIRS_LOG("world_builder: entity %#x referenced dead element %d - cleared\n",
            owner_tag, id);
        *element_id_field = -1;
        return;
    }
    /* Claimed already: during the claims, keep[] is set only by a claim
     * (the foreign marks come after them), so it says so, and claimed_by[]
     * is read only where a claim wrote it -- the table is not cleared. */
    if( keep[index] )
    {
        TORIRS_LOG("world_builder: element %d claimed by entities %#x and %#x - the second is "
            "cleared (they would fight over its model, animation and position)\n",
            id, claimed_by[index], owner_tag);
        *element_id_field = -1;
        return;
    }
    claimed_by[index] = owner_tag;
    world_builder_mark_element_keep(keep, id);
}

static void
world_builder_reconcile_dynamic_elements(struct WorldBuilder* builder)
{
    struct World* world;
    struct ToriDraw_Scene* scene;
    uint8_t* keep;
    int* claimed_by;
    struct World_EntityPool* pool;
    int id;
    int next;

    assert(builder);
    world = builder->world;
    scene = builder->scene;
    assert(world && scene);

    keep = (uint8_t*)ToriMem_Calloc(ToriMem_Scene(), (size_t)TORIDRAW_SCENE_MAX_ELEMENTS, 1);
    assert(keep && "world_builder_reconcile_dynamic_elements: keep bitmap");
    /* Written by each claim and read only where one wrote it
     * (world_builder_claim_element): no fill of its 131,072 entries in the
     * commit's frame. */
    claimed_by =
        (int*)ToriMem_Alloc(ToriMem_Scene(), (size_t)TORIDRAW_SCENE_MAX_ELEMENTS * sizeof(int));
    assert(claimed_by && "world_builder_reconcile_dynamic_elements: claim map");

    pool = &world->entities.player;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player* p = World_EntityPoolGet(pool, i);
        if( p )
            world_builder_claim_element(scene, claimed_by, keep, &p->element_id, 0x10000 | i);
    }
    pool = &world->entities.npc;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC* n = World_EntityPoolGet(pool, i);
        if( n )
            world_builder_claim_element(scene, claimed_by, keep, &n->element_id, 0x20000 | i);
    }
    pool = &world->entities.obj_stack;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack* s = World_EntityPoolGet(pool, i);
        if( s )
            world_builder_claim_element(scene, claimed_by, keep, &s->element_id, 0x30000 | i);
    }
    pool = &world->entities.projectile;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Projectile* p = World_EntityPoolGet(pool, i);
        if( p )
            world_builder_claim_element(scene, claimed_by, keep, &p->element_id, 0x40000 | i);
    }
    pool = &world->entities.spotanim;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Spotanim* s = World_EntityPoolGet(pool, i);
        if( s )
            world_builder_claim_element(scene, claimed_by, keep, &s->element_id, 0x50000 | i);
    }

    /* Actors standing here whose records live in another world (SAILING_PLAN
     * C5.1: someone is on this deck). Their elements are tagged with this
     * world's dynamic pool so the OTHER world's rebuild leaves them alone —
     * which means this sweep is the one that would otherwise free them, out
     * from under a live player. No claim map for these: two worlds cannot
     * both own the same actor record, so there is nothing here to collide
     * with the loops above. */
    if( builder->foreign_dynamic_claim_fn )
    {
        int* foreign =
            (int*)ToriMem_Alloc(ToriMem_Scene(), (size_t)TORIDRAW_SCENE_MAX_ELEMENTS * sizeof(int));
        int n;
        assert(foreign && "world_builder_reconcile_dynamic_elements: foreign claim list");
        n = builder->foreign_dynamic_claim_fn(
            builder->foreign_dynamic_claim_userdata, world, foreign, TORIDRAW_SCENE_MAX_ELEMENTS);
        assert(n >= 0);
        assert(n <= TORIDRAW_SCENE_MAX_ELEMENTS);
        /* The ids are as their owners hold them: TAGGED, a player's
         * 0x3xxxxxxx and an npc's 0x4xxxxxxx, so a bound test on the raw int
         * reads every actor as out of range. mark_element_keep masks to the
         * scene index, as world_builder_claim_element does above. Testing the
         * raw id here skipped every claim, and a deck rebuild that landed
         * after its rider was routed aboard (the web client's asynchronous
         * loads: RSProx 4407 [325]) freed the rider's element; the deck's
         * next allocation -- the hull loc -- took the slot, and the player
         * was drawn as the hull from then on, ashore too. */
        for( int fi = 0; fi < n; fi++ )
        {
            assert(foreign[fi] >= 0);
            world_builder_mark_element_keep(keep, foreign[fi]);
        }
        ToriMem_Free(ToriMem_Scene(), foreign);
    }

    for( id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL; id = next )
    {
        struct ToriDraw_SceneElement* el;

        next = scene->elements.nodes[id].next;
        el = ToriDraw_SceneElementGet(scene, id);
        if( !el || el->pool != (uint8_t)builder->dynamic_pool )
            continue;
        if( !keep[id] )
            ToriDraw_SceneElementRemove(scene, id);
    }
    ToriMem_Free(ToriMem_Scene(), claimed_by);
    ToriMem_Free(ToriMem_Scene(), keep);
}

struct WorldBuilder*
WorldBuilder_NewWithSource(
    struct World* world,
    struct WorldAssetSource const* assets,
    struct ToriDraw_Scene* scene,
    struct VarPManager* varp)
{
    struct WorldBuilder* builder;

    assert(assets);
    assert(assets->ops);
    builder = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(struct WorldBuilder));
    assert(builder && "Failed to allocate world builder");
    builder->world = world;
    builder->assets = *assets;
    builder->note_texture_wants = 1;
    builder->scene = scene;
    /* The zone reuse rule is the builder's: it is what knows what a build
     * read (world_zone_facts.u.c). */
    ToriDraw_SceneSetZoneReuseRule(scene, WorldZoneFacts_Reusable);
    builder->paint = WorldPaint_New(world, scene);
    builder->varp = varp;
    /* The root view's pair until told otherwise (WorldBuilder_SetSceneView) —
     * the pools a single-world client has always used. */
    builder->static_pool = TORIDRAW_SCENE_POOL_STATIC;
    builder->dynamic_pool = TORIDRAW_SCENE_POOL_DYNAMIC;
    /* The game's layout until told otherwise (WorldBuilder_SetLayout). */
    builder->ops = &g_world_builder_ops_static;
    /* calloc leaves the debug ring at 0, which is a valid element id. */
    for( int i = 0; i < (int)(sizeof(builder->scenery_dbg_element) /
                              sizeof(builder->scenery_dbg_element[0]));
         i++ )
        builder->scenery_dbg_element[i] = -1;
    return builder;
}

int
WorldBuilder_ResolveLocId(
    struct WorldBuilder* builder,
    int loc_id)
{
    struct ToriRS_Location* base;
    struct ToriRS_Location* resolved;

    assert(builder);
    base = WorldAssets_Location(&builder->assets, loc_id);
    if( !base )
        return WORLD_BUILDER_LOC_NOT_RESIDENT;
    resolved = world_builder_resolve_loc(builder, base);
    return resolved ? resolved->id : -1;
}

void
WorldBuilder_Free(struct WorldBuilder* builder)
{
    if( !builder )
        return;
    if( builder->build.active )
        WorldBuilder_BuildAbort(builder);
    world_builder_free_transient_maps(builder);
    world_builder_hidden_release(builder);
    WorldPaint_Free(builder->paint);
    WorldBuilder_SetLayout(builder, WORLD_BUILDER_LAYOUT_STATIC);
    ToriMem_Free(ToriMem_Scene(), builder);
}

void
WorldBuilder_ReleaseView(
    struct WorldviewRegistry* reg,
    int id)
{
    struct Worldview* view;

    assert(reg);
    assert(id > WORLDVIEW_ROOT);
    assert(id < WORLDVIEW_MAX);
    view = &reg->views[id];
    assert(view->live);
    assert(view->owns);
    /* Builder before world: the builder references the world it built. */
    WorldBuilder_Free(view->builder);
    view->builder = NULL;
    WorldviewRegistry_Release(reg, id);
}

void
WorldBuilder_FreeViews(struct WorldviewRegistry* reg)
{
    if( !reg )
        return;
    for( int i = WORLDVIEW_MAX - 1; i > WORLDVIEW_ROOT; i-- )
    {
        if( reg->views[i].live )
            WorldBuilder_ReleaseView(reg, i);
    }
    WorldviewRegistry_Free(reg);
}

void
WorldBuilder_SetForeignDynamicClaimFn(
    struct WorldBuilder* builder,
    WorldBuilder_ForeignDynamicClaimFn fn,
    void* userdata)
{
    assert(builder);
    builder->foreign_dynamic_claim_fn = fn;
    builder->foreign_dynamic_claim_userdata = userdata;
}

void
WorldBuilder_SetSceneView(
    struct WorldBuilder* builder,
    int view_id)
{
    assert(builder);
    assert(view_id >= 0);
    assert(view_id < TORIDRAW_SCENE_POOL_VIEW_MAX);
    builder->static_pool = TORIDRAW_SCENE_POOL_STATIC_VIEW(view_id);
    builder->dynamic_pool = TORIDRAW_SCENE_POOL_DYNAMIC_VIEW(view_id);
}

/*
 * The zones are view 0's static geometry, by WORLD zone coordinate, and only
 * view 0's clear drops them (ToriDraw_SceneClearPool). A boat deck lives in
 * its own pool, with its own scene base, and is unloaded element by element:
 * a deck's elements emit MODEL_LOAD and draw through the per-element route
 * entities already use, which is what a few hundred tiles wants anyway.
 */
static int
world_builder_batch_begin(struct WorldBuilder* builder)
{
    assert(builder);
    if( builder->static_pool != TORIDRAW_SCENE_POOL_STATIC )
        return 0;
    /* The window a retained renderer is sent this scene's static world in:
     * zones are named by world coordinate, from the scene's base. */
    ToriDraw_SceneSetZoneWindow(builder->scene,
        builder->static_pool,
        builder->world->_base_tile_x,
        builder->world->_base_tile_z,
        builder->world->_scene_size);
    ToriDraw_SceneWorldBegin(builder->scene);
    return 1;
}

static void
world_builder_batch_end(struct WorldBuilder* builder)
{
    assert(builder);
    /* What the build read, for the zone reuse rules: before the End, which
     * decides its window's keeps from it. */
    world_zone_facts_publish(builder);
    if( builder->static_pool != TORIDRAW_SCENE_POOL_STATIC )
        return;
    ToriDraw_SceneWorldEnd(builder->scene);
}

/*
 * The reset a REBUILD_NORMAL bake begins with, in three parts: the world's
 * teardown, the scene pool's, then the build maps. The blocking Begin runs them
 * back to back; the stepped build runs them as its first three units.
 */
static void
world_builder_teardown_centerzone(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z,
    int scene_size)
{
    struct World* world = builder->world;
    assert(world && "WorldBuilder_RebuildCenterzoneBegin: world is NULL");

    memset(&builder->stats, 0, sizeof(builder->stats));
    /* The loc-id memo describes THIS build's configs; a morph or a reload
     * between rebuilds changes what a loc is called. */
    World_SceneryInfoMemoClear(world);

    /* Loc configs may have been reloaded (varbit morphs re-resolve per place;
     * the map editor re-seeds the provider) — a prototype baked from the old
     * config must not survive into this build. The scene's shared-model store
     * needs no explicit clear for that: it retains nothing on its own, so the
     * ClearPool below is what empties it. */
    world_builder_free_transient_maps(builder);
    /* Every hidden placement is re-derived by the build that follows. */
    world_builder_hidden_clear(builder);
    World_ResetScene(world, zone_center_x, zone_center_z, scene_size);
    WorldPaint_Reset(builder->paint);
}

/* The scene half of the teardown: the builder's static elements go (and with
 * them the scene's shared models), then orphaned entity elements. */
static void
world_builder_clear_scene_pool(struct WorldBuilder* builder)
{
    /* Static pool only: entity elements (players/npcs/objs) keep their ids
     * across a rebuild — the REBUILD_NORMAL shift relocates them instead. */
    ToriDraw_SceneClearPool(builder->scene, builder->static_pool);
    world_builder_reconcile_dynamic_elements(builder);
}

/* The transient build maps, sized to the scene the teardown just reset; and
 * the new world's arena, for every build, stepped or blocking. Built in place,
 * the old world's models went with the pool just cleared, so its arena ends
 * here and the new world is built in its chunks (World_ArenaEndNow; the debug
 * walk proves nothing of it was left). The editor's builds keep the heap:
 * EDIT keeps maps and captures across bakes. */
static void
world_builder_alloc_build_maps(struct WorldBuilder* builder)
{
    if( !builder->edit )
    {
        World_ArenaEndNow(builder->world);
        World_ArenaBegin(builder->world);
    }
    int scene_size = builder->world->_scene_size;

    builder->blendmap = blendmap_new(scene_size, scene_size, WORLD_MAP_TERRAIN_LEVELS);
    builder->overlaymap = overlaymap_new(scene_size, scene_size, WORLD_MAP_TERRAIN_LEVELS);
    builder->terrain_shapemap =
        terrain_shape_map_new(scene_size, scene_size, WORLD_MAP_TERRAIN_LEVELS);
    builder->decor_buildmap = decor_buildmap_new(scene_size, scene_size, WORLD_MAP_TERRAIN_LEVELS);
    builder->lightmap = lightmap_new(scene_size, scene_size, WORLD_MAP_TERRAIN_LEVELS);
    builder->sharelight_map = sharelight_map_new(scene_size, scene_size, WORLD_MAP_TERRAIN_LEVELS);
    builder->shademap = shademap2_new(scene_size, scene_size, WORLD_MAP_TERRAIN_LEVELS);
    builder->flag_map = flag_map_new(scene_size, scene_size, WORLD_MAP_TERRAIN_LEVELS);
    /* +1 so wall marks at [x+1]/[z+1] stay in range (Client-TS mapo is
     * maxTileX+1 × maxTileZ+1). */
    builder->occluder_buildmap =
        occluder_buildmap_new(scene_size + 1, scene_size + 1, WORLD_MAP_TERRAIN_LEVELS);
    /* Every build's begin comes here, after its window is set. */
    world_builder_lowmem_decide(builder);
}

/* The maps, then EDIT told the window: the second half of a centerzone (and
 * instance) begin. */
static void
world_builder_begin_maps_centerzone(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z)
{
    world_builder_alloc_build_maps(builder);
    world_zone_facts_begin(builder, WORLD_BUILD_CENTERZONE);
    if( builder->edit )
        world_edit_on_bake_begin(builder, zone_center_x, zone_center_z, NULL, 0);
}

static void
world_builder_begin_centerzone(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z,
    int scene_size)
{
    world_builder_teardown_centerzone(builder, zone_center_x, zone_center_z, scene_size);
    world_builder_clear_scene_pool(builder);
    world_builder_begin_maps_centerzone(builder, zone_center_x, zone_center_z);
}

/* A blocking build may start only on a builder with no stepped build of its
 * own, and while no stepped build holds the scene batch (g_wb_batch_build
 * says why). */
static void
world_builder_assert_blocking_ok(struct WorldBuilder const* builder)
{
    (void)builder;
    assert(builder);
    assert(!builder->build.active);
    assert(g_wb_batch_build == NULL);
}

void
WorldBuilder_RebuildCenterzoneBegin(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z,
    int scene_size)
{
    world_builder_assert_blocking_ok(builder);
    world_builder_begin_centerzone(builder, zone_center_x, zone_center_z, scene_size);
}

static inline bool
scene_in_bounds(
    struct WorldBuilder* builder,
    int scene_x,
    int scene_z)
{
    int scene_size = builder->world->_scene_size;
    return scene_x >= 0 && scene_x < scene_size && scene_z >= 0 && scene_z < scene_size;
}

/*
 * One map square's scenery, `per_unit` locs at a time: the blocking
 * ChunkScenery runs it once with no limit, the stepped build a slice per unit.
 * Each loc places against the heights and maps every earlier loc left, in list
 * order either way. The first slice paints the square's minimap walls and
 * mapfunctions, as the whole-square loop always did before its first loc.
 * Returns 1 once the square is done.
 */
static int
world_builder_square_scenery_step(
    struct WorldBuilder* builder,
    int mapx,
    int mapz,
    struct WorldBuildSquareScenery* cur,
    int per_unit)
{
    struct World* world = builder->world;
    int map_id = WorldAssets_MapId(mapx, mapz);
    struct ToriRS_MapLocs* map_locs = WorldAssets_MapScenery(&builder->assets, map_id);
    int end;

    assert(cur);
    assert(per_unit > 0);
    /* Absent square (void/unreleased, or xtea-locked): the loader warned and
     * skipped it, and the terrain pass leaves it flat void. Skip scenery too
     * rather than aborting — an empty square renders as nothing, like the
     * reference client. */
    if( !map_locs )
        return 1;

    if( !cur->started )
    {
        world_builder_minimap_add_chunk_walls(builder, mapx, mapz);
        world_builder_minimap_add_chunk_mapfunctions(builder, mapx, mapz);
        g_scenery_dbg_elements = 0;
        cur->started = 1;
    }

    /* Counters for TORIRS_SCENERY_DEBUG. Each `continue` below silently drops a
     * loc instance, so a square that renders bare terrain looks identical whether
     * the configs are missing, the morph resolved to nothing, or every instance
     * landed out of bounds. Count them apart. */
    memset(&builder->model_ask, 0, sizeof(builder->model_ask));
    end = per_unit > map_locs->locs_count - cur->loc_index ? map_locs->locs_count
                                                            : cur->loc_index + per_unit;
    for( int i = cur->loc_index; i < end; i++ )
    {
        struct ToriRS_MapLoc* map_loc = &map_locs->locs[i];
        struct ToriRS_Location* config_loc = WorldAssets_Location(&builder->assets, map_loc->loc_id);
        cur->dbg_total++;
        /* EDIT records every placement of the square in list order -- the
         * ones that place nothing too -- so a square's i-th loc and its i-th
         * placement handle agree. NULL under STATIC. */
        if( builder->edit )
            world_edit_bake_placement(builder, mapx, mapz, map_loc);
        if( !config_loc )
        {
            cur->dbg_no_config++;
            world_zone_facts_missing(builder,
                World_ToSceneX(world, mapx, map_loc->chunk_pos_x),
                World_ToSceneZ(world, mapz, map_loc->chunk_pos_z),
                WORLD_ZONE_FACTS_MISSING_LOC);
            continue;
        }

        struct ToriRS_Location resolved_loc;
        config_loc = world_builder_resolve_loc_for_place(builder, config_loc, &resolved_loc);
        int scene_x = World_ToSceneX(world, mapx, map_loc->chunk_pos_x);
        int scene_z = World_ToSceneZ(world, mapz, map_loc->chunk_pos_z);
        /* A multiloc child not supplied yet: hidden here, placed by a build
         * that has it. */
        world_zone_facts_take_missing(builder, scene_x, scene_z);
        if( !config_loc )
        {
            /* Hidden by its multiloc, not gone: a varp change re-places it. */
            if( scene_in_bounds(builder, scene_x, scene_z) )
                world_builder_hidden_note(
                    builder,
                    scene_x,
                    scene_z,
                    map_loc->chunk_pos_level,
                    map_loc->loc_id,
                    map_loc->shape_select,
                    map_loc->orientation);
            cur->dbg_no_resolve++;
            continue;
        }

        if( !scene_in_bounds(builder, scene_x, scene_z) )
        {
            cur->dbg_oob++;
            continue;
        }
        cur->dbg_added++;
        if( map_loc->chunk_pos_level >= 0 && map_loc->chunk_pos_level < 8 )
            cur->dbg_level[map_loc->chunk_pos_level]++;
        if( map_loc->shape_select >= 0 && map_loc->shape_select < 32 )
            cur->dbg_shape[map_loc->shape_select]++;

        builder->scenery_mapx = mapx;
        builder->scenery_mapz = mapz;
        builder->scenery_base_loc_id = map_loc->loc_id;

        /* Low memory: ClientBuild.addLoc returns before collision and model. */
        if( world_builder_lowmem_skips_loc(builder, scene_x, scene_z, map_loc->chunk_pos_level) )
            continue;
        world_collision_add_loc(builder, map_loc, config_loc, scene_x, scene_z);
        scenery_add(builder, map_loc, config_loc, scene_x, scene_z);
        /* A model not resident: the loc was skipped. */
        world_zone_facts_take_missing(builder, scene_x, scene_z);
    }
    cur->loc_index = end;
    if( cur->loc_index < map_locs->locs_count )
        return 0;

    if( WB_ENV_SCENERY_DEBUG() )
        TORIRS_LOG("scenery: map=%d,%d instances=%d no_config=%d no_resolve=%d oob=%d added=%d "
            "scene_elements=%d\n",
            mapx,
            mapz,
            cur->dbg_total,
            cur->dbg_no_config,
            cur->dbg_no_resolve,
            cur->dbg_oob,
            cur->dbg_added,
            g_scenery_dbg_elements);

    if( WB_ENV_SCENERY_DEBUG() )
    {
        TORIRS_LOG("  levels:");
        for( int lv = 0; lv < 4; lv++ )
            TORIRS_LOG(" %d:%d", lv, cur->dbg_level[lv]);
        TORIRS_LOG("\n  shapes:");
        for( int sh = 0; sh < 32; sh++ )
            if( cur->dbg_shape[sh] )
                TORIRS_LOG(" %d:%d", sh, cur->dbg_shape[sh]);
        TORIRS_LOG("\n");
    }
    return 1;
}

void
WorldBuilder_RebuildCenterzoneChunkScenery(
    struct WorldBuilder* builder,
    int mapx,
    int mapz)
{
    struct WorldBuildSquareScenery cur;

    memset(&cur, 0, sizeof(cur));
    world_builder_square_scenery_step(builder, mapx, mapz, &cur, INT_MAX);
}

/*
 * One 8x8 zone of an instanced scene's scenery.
 *
 * Walks the *source*'s locs and asks where each goes — the opposite direction
 * from the terrain pass, because a loc is a sparse list entry rather than a grid
 * cell. Three things change per loc and nothing else does: the tile it lands on,
 * its angle (turned by the same quarter-turns), and its level (the destination
 * plane, which need not be the source's).
 *
 * The map-loc is copied rather than mutated. The cache hands out one shared
 * ToriRS_MapLocs per square, and a house can point three zones at that same
 * square with three different rotations — writing the turned angle back would
 * corrupt the second and third.
 *
 * The minimap wall/mapfunction passes the square path runs are still not called
 * here: both take a whole map square and paint it at its own scene offset, which
 * for a copied zone is the wrong place. What IS called is the per-loc half,
 * `world_builder_minimap_add_loc`, from inside the loop below where the copied
 * zone's real scene position and rotated angle are already in hand. Before that
 * split an instanced minimap had terrain colours and nothing else — no wall
 * outlines, no mapscene icons — which is what the Inferno's arena looked like.
 */
void
WorldBuilder_RebuildInstanceZoneScenery(
    struct WorldBuilder* builder,
    int dst_zone_x,
    int dst_zone_z,
    int dst_level,
    int src_zone_x,
    int src_zone_z,
    int src_level,
    int rotation)
{
    int mapx = src_zone_x >> 3;
    int mapz = src_zone_z >> 3;
    int map_id = WorldAssets_MapId(mapx, mapz);
    struct ToriRS_MapLocs* map_locs = WorldAssets_MapScenery(&builder->assets, map_id);
    int src_tile_x = (src_zone_x & 7) * 8;
    int src_tile_z = (src_zone_z & 7) * 8;

    if( !map_locs )
        return;
    memset(&builder->model_ask, 0, sizeof(builder->model_ask));

    for( int i = 0; i < map_locs->locs_count; i++ )
    {
        struct ToriRS_MapLoc placed = map_locs->locs[i];
        struct ToriRS_Location* config_loc;
        struct ToriRS_Location resolved_loc;
        int sx = placed.chunk_pos_x - src_tile_x;
        int sz = placed.chunk_pos_z - src_tile_z;
        int size_x;
        int size_z;
        int dx;
        int dz;
        int scene_x;
        int scene_z;

        if( placed.chunk_pos_level != src_level )
            continue;
        if( sx < 0 || sx > 7 || sz < 0 || sz > 7 )
            continue;

        config_loc = WorldAssets_Location(&builder->assets, placed.loc_id);
        if( !config_loc )
        {
            world_zone_facts_missing(builder, dst_zone_x * 8 + 4, dst_zone_z * 8 + 4, WORLD_ZONE_FACTS_MISSING_LOC);
            continue;
        }
        struct ToriRS_Location* base_loc = config_loc;
        config_loc = world_builder_resolve_loc_for_place(builder, config_loc, &resolved_loc);
        world_zone_facts_take_missing(builder, dst_zone_x * 8 + 4, dst_zone_z * 8 + 4);
        if( !config_loc )
        {
            /* Hidden by its multiloc: remember it where the copied zone puts
             * it. The footprint is the BASE's, as for a resolved placement. */
            size_x = base_loc->size_x > 0 ? base_loc->size_x : 1;
            size_z = base_loc->size_z > 0 ? base_loc->size_z : 1;
            if( (placed.orientation & 1) != 0 )
            {
                int tmp = size_x;
                size_x = size_z;
                size_z = tmp;
            }
            world_instance_rotate_to_dst(rotation, sx, sz, size_x, size_z, &dx, &dz);
            scene_x = dst_zone_x * 8 + dx;
            scene_z = dst_zone_z * 8 + dz;
            if( scene_in_bounds(builder, scene_x, scene_z) )
                world_builder_hidden_note(
                    builder,
                    scene_x,
                    scene_z,
                    dst_level,
                    placed.loc_id,
                    placed.shape_select,
                    (placed.orientation + rotation) & 3);
            continue;
        }

        /* Footprint as placed in the source, which is what the corner correction
         * needs — an odd angle has already swapped the config's own extents. */
        size_x = config_loc->size_x > 0 ? config_loc->size_x : 1;
        size_z = config_loc->size_z > 0 ? config_loc->size_z : 1;
        if( (placed.orientation & 1) != 0 )
        {
            int tmp = size_x;
            size_x = size_z;
            size_z = tmp;
        }

        world_instance_rotate_to_dst(rotation, sx, sz, size_x, size_z, &dx, &dz);
        scene_x = dst_zone_x * 8 + dx;
        scene_z = dst_zone_z * 8 + dz;
        if( !scene_in_bounds(builder, scene_x, scene_z) )
            continue;

        placed.orientation = (placed.orientation + rotation) & 3;
        placed.chunk_pos_level = dst_level;

        builder->scenery_mapx = mapx;
        builder->scenery_mapz = mapz;
        builder->scenery_base_loc_id = placed.loc_id;

        if( world_builder_lowmem_skips_loc(builder, scene_x, scene_z, dst_level) )
            continue;
        world_collision_add_loc(builder, &placed, config_loc, scene_x, scene_z);
        scenery_add(builder, &placed, config_loc, scene_x, scene_z);
        world_zone_facts_take_missing(builder, scene_x, scene_z);
        /* `placed` already carries the rotated angle and the destination level,
         * and `scene_x/scene_z` is the copied zone's real position — everything
         * the minimap registration needs, which is why it belongs here and not
         * in the square-offset walkers the ordinary path uses. */
        world_builder_minimap_add_loc(builder, &placed, config_loc, scene_x, scene_z);
        world_builder_minimap_add_loc_mapfunction(builder, &placed, config_loc, scene_x, scene_z);
        world_builder_add_loc_area_sound(builder, &placed, config_loc, scene_x, scene_z);
    }
}

/*
 * One destination zone of an instanced scene, in pass 0 (terrain) or 1
 * (scenery). Returns 0 for a void zone, which places nothing. The blocking
 * RebuildInstance and the stepped build both walk the grid through this.
 */
/* A vertex west or south of the scene reads 0: the deob's heights carry a
 * 40-tile border there that an instance never fills. */
static int
world_instance_height_or_0(
    struct Heightmap* heightmap,
    int x,
    int z,
    int level)
{
    if( x < 0 || z < 0 )
        return 0;
    return heightmap_get(heightmap, x, z, level);
}

/*
 * A zone the REBUILD_REGION leaves empty (deob rl4.method11033, in the same
 * level / x / z walk as the copied zones, so its west and south neighbours are
 * already final): its corners go to 0, except its first column and row, which
 * continue the zone to the west and to the south, and its south-west corner,
 * which takes the first of those three neighbours that is not 0.
 */
static void
world_builder_instance_void_zone(
    struct WorldBuilder* builder,
    int level,
    int zx,
    int zz)
{
    struct Heightmap* heightmap = builder->world->heightmap;
    int const x0 = zx * 8;
    int const z0 = zz * 8;
    int west, south, south_west;

    for( int dx = 0; dx < 8; dx++ )
    {
        for( int dz = 0; dz < 8; dz++ )
            heightmap_set(heightmap, x0 + dx, z0 + dz, level, 0);
    }
    for( int i = 1; i < 8; i++ )
        heightmap_set(heightmap, x0, z0 + i, level, world_instance_height_or_0(heightmap, x0 - 1, z0 + i, level));
    for( int i = 1; i < 8; i++ )
        heightmap_set(heightmap, x0 + i, z0, level, world_instance_height_or_0(heightmap, x0 + i, z0 - 1, level));
    west = world_instance_height_or_0(heightmap, x0 - 1, z0, level);
    south = world_instance_height_or_0(heightmap, x0, z0 - 1, level);
    south_west = world_instance_height_or_0(heightmap, x0 - 1, z0 - 1, level);
    if( west != 0 )
        heightmap_set(heightmap, x0, z0, level, west);
    else if( south != 0 )
        heightmap_set(heightmap, x0, z0, level, south);
    else if( south_west != 0 )
        heightmap_set(heightmap, x0, z0, level, south_west);
}

/*
 * After all the terrain, a stretch with none of its own -- an instance zone the
 * descriptor leaves empty (8x8), or a map square with no terrain file (64x64)
 * -- gets deob rl4.method11046 (x0, z0, size, size) on level 0: its border
 * corners, both sides of it inclusive, take the height of the corner just
 * outside, and every corner it covers is fully shaded (127). So the ground
 * beside it runs level to its edge instead of sloping down to 0 -- a camera or
 * an actor on the last tile of a copy stands at the copy's height (Enlightened
 * Journey's pan, RSProx 4637 [3004], eyed the copy's last column and sat 180
 * units low). `x0`, `z0` are scene tiles and may lie outside the scene.
 */
static void
world_builder_void_edges(
    struct WorldBuilder* builder,
    int x0,
    int z0,
    int size)
{
    struct Heightmap* heightmap = builder->world->heightmap;
    int const scene_size = builder->world->_scene_size;

    for( int z = z0; z <= z0 + size; z++ )
    {
        for( int x = x0; x <= x0 + size; x++ )
        {
            if( x < 0 || x >= scene_size || z < 0 || z >= scene_size )
                continue;
            shademap2_set(builder->shademap, x, z, 0, 127);
            if( x == x0 && x > 0 )
                heightmap_set(heightmap, x, z, 0, heightmap_get(heightmap, x - 1, z, 0));
            if( x == x0 + size )
                heightmap_set(heightmap, x, z, 0, heightmap_get(heightmap, x + 1, z, 0));
            if( z == z0 && z > 0 )
                heightmap_set(heightmap, x, z, 0, heightmap_get(heightmap, x, z - 1, 0));
            if( z == z0 + size )
                heightmap_set(heightmap, x, z, 0, heightmap_get(heightmap, x, z + 1, 0));
        }
    }
}

/*
 * The ordinary rebuild's half (rl4.java's `field5926[i] == null &&
 * field5930 < 800`): every map square of the window with no terrain file gets
 * world_builder_void_edges over its 64x64, unless the scene's centre zone is at
 * z 800 or above (the instance range, which has no squares beside it to
 * continue). Between the terrain and the locs, like the instance edges.
 */
static void
world_builder_centerzone_void_squares(
    struct WorldBuilder* builder,
    int zone_center_z)
{
    struct World* world = builder->world;

    if( zone_center_z >= 800 )
        return;
    for( int mapx = world->_chunk_sw_x; mapx <= world->_chunk_ne_x; mapx++ )
    {
        for( int mapz = world->_chunk_sw_z; mapz <= world->_chunk_ne_z; mapz++ )
        {
            if( WorldAssets_MapTerrain(&builder->assets, WorldAssets_MapId(mapx, mapz)) )
                continue;
            world_builder_void_edges(
                builder, World_ToSceneX(world, mapx, 0), World_ToSceneZ(world, mapz, 0), WORLD_MAP_TERRAIN_X);
        }
    }
}

/* Every zone of the 13x13 grid that is empty on level 0, through
 * world_builder_void_edges: once, between the terrain and the locs,
 * as the deob's loader runs it. */
static void
world_builder_instance_void_edges_all(
    struct WorldBuilder* builder,
    const int32_t* zones)
{
    for( int zx = 0; zx < WORLD_INSTANCE_ZONES; zx++ )
    {
        for( int zz = 0; zz < WORLD_INSTANCE_ZONES; zz++ )
        {
            if( zones[zx * WORLD_INSTANCE_ZONES + zz] == 0 )
                world_builder_void_edges(builder, zx * 8, zz * 8, 8);
        }
    }
}

static int
world_builder_instance_zone(
    struct WorldBuilder* builder,
    const int32_t* zones,
    int pass,
    int level,
    int zx,
    int zz)
{
    int32_t v = zones[level * WORLD_INSTANCE_ZONES * WORLD_INSTANCE_ZONES +
                      zx * WORLD_INSTANCE_ZONES + zz];
    int rotation;
    int src_zone_z;
    int src_zone_x;
    int src_level;

    if( v == 0 )
    {
        if( pass == 0 )
            world_builder_instance_void_zone(builder, level, zx, zz);
        return 0;
    }
    rotation = (v >> 1) & 0x3;
    src_zone_z = (v >> 3) & 0x7ff;
    src_zone_x = (v >> 14) & 0x3ff;
    src_level = (v >> 24) & 0x3;

    if( pass == 0 )
        WorldBuilder_RebuildInstanceZoneTerrain(
            builder, zx, zz, level, src_zone_x, src_zone_z, src_level, rotation);
    else
        WorldBuilder_RebuildInstanceZoneScenery(
            builder, zx, zz, level, src_zone_x, src_zone_z, src_level, rotation);
    return 1;
}

/*
 * The instanced rebuild, in the same three movements as the ordinary one:
 * everything's terrain, then everything's scenery, then End.
 *
 * The two passes cannot be interleaved per zone even though it would read better:
 * a loc's placement samples the heightmap under its whole footprint, and a
 * footprint can cross into the next zone. Terrain first for the whole scene is
 * what makes a table at a zone boundary sit on the floor.
 */
void
WorldBuilder_RebuildInstance(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z,
    int scene_size,
    const int32_t* zones)
{
    int zone_count = scene_size / 8;
    double t0 = wb_timing_on() ? wb_now_ms() : 0.0;

    world_builder_assert_blocking_ok(builder);
    assert(zones && "WorldBuilder_RebuildInstance: no descriptor grid");
    assert(zone_count <= WORLD_INSTANCE_ZONES);

    WorldBuilder_RebuildCenterzoneBegin(builder, zone_center_x, zone_center_z, scene_size);
    world_zone_facts_instance(builder, zones);
    if( builder->edit )
        world_edit_on_bake_instance(builder);

    world_builder_batch_begin(builder);

    for( int pass = 0; pass < 2; pass++ )
    {
        for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS; level++ )
        {
            for( int zx = 0; zx < zone_count; zx++ )
            {
                for( int zz = 0; zz < zone_count; zz++ )
                    world_builder_instance_zone(builder, zones, pass, level, zx, zz);
            }
        }
        if( pass == 0 )
            world_builder_instance_void_edges_all(builder, zones);
    }

    WorldBuilder_RebuildCenterzoneEnd(builder);

    world_builder_batch_end(builder);

    if( wb_timing_on() )
        TORI_TELEM_LINE(REBUILD_TIMING, "rebuild_timing: instance total=%.1fms\n", wb_now_ms() - t0);
}

/* Minimap sibling to the geometry push-down in RebuildCenterzoneEnd: for each
 * LinkBelow bridge column, shift the baked minimap tiles down a plane so the
 * deck (cache level 1) lands at paint level 0. Mirrors World.pushDown; the
 * land-settings (world->tile_flags) stay raw so the bake's VisBelow composite is
 * unchanged.
 *
 * MUST run AFTER world_build_scene_terrain has set the per-level minimap colours
 * (and after the scenery pass has set minimap walls) — otherwise it shuffles an
 * empty minimap and the deck colour, set later at cache level 1, never reaches
 * paint level 0, leaving the bridge showing the water underneath. Reads the
 * already-persisted world->tile_flags because builder->flag_map is freed earlier
 * in RebuildCenterzoneEnd. */
static void
world_builder_pushdown_minimap(struct WorldBuilder* builder)
{
    struct World* world = builder->world;
    int scene_size = world->_scene_size;
    int plane = scene_size * scene_size;

    if( !world->minimap || !world->tile_flags )
        return;

    for( int x = 0; x < scene_size; x++ )
        for( int z = 0; z < scene_size; z++ )
        {
            /* LinkBelow lives at cache level 1 (index += 1*plane). */
            int idx1 = (x + z * scene_size) + plane;
            if( (world->tile_flags[idx1] & RSCACHE_FLOFLAG_LINK_BELOW) != 0 )
                minimap_push_down_tiles(world->minimap, x, z);
        }
}

/*
 * RebuildCenterzoneEnd, in pieces. The blocking End runs them back to back in
 * this order; the stepped build (WorldBuilder_BuildStep) runs one per unit, and
 * the three long passes between them -- contour, terrain mesh, lighting -- a
 * slice at a time through their cursors.
 */

/* Terrain collision; loc collision was stamped at place time. */
static void
world_builder_end_collision(struct WorldBuilder* builder)
{
    /* Terrain first (place-time LinkBelow shift for BLOCK flags), then End's
     * no-op bridge hook — loc collision already shifted at place time. Geometry
     * push-down below is separate. See docs/archive/2026-08/COLLISION_MAP.md. */
    world_collision_apply_terrain(builder);
    world_collision_apply_bridges(builder);
}

/* Wall-decor offsets, the bridge relevel of the minimap icons and their
 * spread, the painter's bridge push-down and VIS_BELOW draw levels, the
 * persisted tile flags, then the flag map's end and the painter's static
 * count. Everything up to the terrain mesh. */
static void
world_builder_end_passes(struct WorldBuilder* builder)
{
    struct World* world = builder->world;
    int scene_size = world->_scene_size;

    world_builder_apply_wall_decor_offsets(builder);

    /* Bridge decks are LinkBelow: geometry / painter push-down below move a
     * bridge column from cache level 1 to paint level 0. Collision already
     * used place-time level shift when locs/terrain were stamped. Mapfunction
     * icons still carry their raw cache level, so pull each
     * icon on a LinkBelow column to its paint level before the spread — otherwise
     * the spread samples the wrong (pre-push-down) collision map and, at draw
     * time, the icon's level never matches the player's level (app.c minimap icon
     * loop) so bridge icons vanish. Same remap the painter uses: 1→0, 2→1, 3→2,
     * 0→3. */
    if( builder->flag_map )
    {
        for( int i = 0; i < world->mapfunc_count; i++ )
        {
            struct World_MapFunctionIcon* icon = &world->mapfuncs[i];
            if( (flag_map_get(builder->flag_map, icon->x, icon->z, 1) &
                 RSCACHE_FLOFLAG_LINK_BELOW) == 0 )
                continue;
            icon->level =
                (icon->level == 0) ? WORLD_MAP_TERRAIN_LEVELS - 1 : icon->level - 1;
        }

        /* Mapscene icons are baked per level too, so a bridge-deck mapscene must
         * follow the same 1→0 push-down as the tiles (minimap_push_down_tiles)
         * and the mapfunction icons above — otherwise it bakes at cache level 1
         * and never appears on the player's level-0 map. */
        for( int i = 0; i < world->mapscene_count; i++ )
        {
            struct World_MapSceneIcon* icon = &world->mapscenes[i];
            if( (flag_map_get(builder->flag_map, icon->x, icon->z, 1) &
                 RSCACHE_FLOFLAG_LINK_BELOW) == 0 )
                continue;
            icon->level =
                (icon->level == 0) ? WORLD_MAP_TERRAIN_LEVELS - 1 : icon->level - 1;
        }
    }

    world_builder_minimap_spread_mapfunctions(builder);

    if( builder->decor_buildmap )
    {
        decor_buildmap_free(builder->decor_buildmap);
        builder->decor_buildmap = NULL;
    }

    if( builder->paint->painter && builder->flag_map )
    {
        for( int x = 0; x < scene_size; x++ )
        {
            for( int z = 0; z < scene_size; z++ )
            {
                int bridge_flags = flag_map_get(builder->flag_map, x, z, 1);
                if( (bridge_flags & RSCACHE_FLOFLAG_LINK_BELOW) == 0 )
                    continue;
                painter_tile_push_down_column(builder->paint->painter, x, z);
            }
        }

        /*
         * VIS_BELOW lowers a tile's DRAW LEVEL; it does not move geometry.
         *
         * Reference (rev-239 class112): buildScene calls method4195 with
         * Statics.method8418's result, which sets tile flag 0x40; method4161
         * (renderLevel) then answers 0 for such a tile, and the mark pass
         * (method4241: `renderLevel <= field1653`) is the only place the level
         * cull happens. Client-TS is the same shape: setLayer(level, x, z,
         * getVisBelowLevel(...)) stores a cull level on the Square, and
         * draw() gates on `tile.drawLevel <= maxLevel`. In both, the mesh
         * stays on its own plane and pops in its own traversal slot — after
         * the tile below fully retires, so the floor above paints over the
         * walls below it.
         *
         * An earlier session relocated the flagged mesh into the lower
         * level's terrain set instead ("hand the mesh down"). That drew the
         * borrowed floor before the lower tile's walls — the reverse of the
         * reference order — and its motivation (surviving the roof-hide
         * level mask) was already covered: tile_excluded_by_bridge_or_draw_mask
         * tests visible_gte_level, and bit 0 of the mask is always set.
         */
        for( int x = 0; x < scene_size; x++ )
        {
            for( int z = 0; z < scene_size; z++ )
            {
                int link_l1 = (flag_map_get(builder->flag_map, x, z, 1) & RSCACHE_FLOFLAG_LINK_BELOW) != 0;
                for( int g = 0; g < painter_max_levels(builder->paint->painter); g++ )
                {
                    int src = link_l1 ? (g < 3 ? g + 1 : 0) : g;
                    uint8_t st = (uint8_t)flag_map_get(builder->flag_map, x, z, src);
                    int draw = RSCache_MapFloorVisBelowDrawLevel(st, src, link_l1);
                    painter_tile_set_draw_level(builder->paint->painter, x, z, g, draw);
                }
            }
        }
    }

    /* Persist the raw settings bytes (reference mapl) before the flag map
     * dies — the per-frame roof check (Client-TS roofCheck) needs
     * REMOVE_ROOF/LINK_BELOW at play time, not just at build time. */
    if( builder->flag_map && world->tile_flags )
    {
        for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS; level++ )
            for( int x = 0; x < scene_size; x++ )
                for( int z = 0; z < scene_size; z++ )
                    world->tile_flags
                        [x + z * scene_size + level * scene_size * scene_size] =
                        (uint8_t)flag_map_get(builder->flag_map, x, z, level);
    }

    /* EDIT (keep_build_maps) keeps the flag map: a flag edit restamps from
     * it. Everything below reads the persisted tile_flags, not this map. */
    if( builder->flag_map && !builder->keep_build_maps )
    {
        flag_map_free(builder->flag_map);
        builder->flag_map = NULL;
    }

    if( builder->paint->painter )
        painter_mark_static_count(builder->paint->painter);
}

/* After the terrain mesh: drop dead terrain levels from the painter, push the
 * bridge minimap down, merge the occluders. The region is complete: from here
 * on the build writes only what the zones draw. */
static void
world_builder_end_region(struct WorldBuilder* builder)
{
    struct World* world = builder->world;
    int scene_size = world->_scene_size;

    /* A level with no terrain mesh emits nothing. The reference never queues a
     * content-less tile at all (class112.method3940 gates marking on the
     * has-content bit), whereas leaving the default set here emits a terrain
     * command for all four levels of every column and lets the frame drop the
     * dead ones at World_TerrainElementAt() < 0 — the 4x speculative emits of
     * ORANGE_WEDGE.md §9.7(c). Runs after world_build_scene_terrain, the first
     * point the mesh census exists. */
    if( builder->paint->painter )
    {
        for( int x = 0; x < scene_size; x++ )
            for( int z = 0; z < scene_size; z++ )
                for( int g = 0; g < painter_max_levels(builder->paint->painter); g++ )
                {
                    unsigned set = painter_tile_get_terrain_levels(builder->paint->painter, x, z, g);
                    unsigned kept = 0;
                    for( int ml = 0; ml < WORLD_MAP_TERRAIN_LEVELS; ml++ )
                        if( (set & (1u << ml)) != 0 &&
                            World_TerrainElementAt(world, x, z, ml) >= 0 )
                            kept |= 1u << ml;
                    if( kept != set )
                        painter_tile_set_terrain_levels(builder->paint->painter, x, z, g, kept);
                }
    }

    /* Bridge minimap push-down runs HERE, after world_build_scene_terrain has
     * set the per-level minimap colours — shuffling the planes any earlier moves
     * an empty minimap and leaves bridge decks showing the water below (reads the
     * persisted world->tile_flags; builder->flag_map is already freed above). */
    world_builder_pushdown_minimap(builder);

    /* Planar occluders: greedy-merge the mapo marks (walls/roofs marked during
     * scenery, flat floors marked during terrain) into SceneOccluder planes and
     * install them on the painter. Reference order is pushDown then merge; our
     * bridge push-down of painter tiles does not touch the mark bitfield. */
    if( builder->occluder_buildmap && builder->paint->painter )
    {
        struct SceneOccluders* occ = painter_get_occluders(builder->paint->painter);
        if( !occ || occ->width != world->_scene_size || occ->height != world->_scene_size ||
            occ->levels != WORLD_MAP_TERRAIN_LEVELS )
        {
            occ = scene_occluders_new(
                world->_scene_size, world->_scene_size, WORLD_MAP_TERRAIN_LEVELS);
            painter_set_occluders(builder->paint->painter, occ);
        }
        occluder_buildmap_build_occluders(
            builder->occluder_buildmap, world->heightmap, occ);
        occluder_buildmap_free(builder->occluder_buildmap);
        builder->occluder_buildmap = NULL;
    }
    else if( builder->occluder_buildmap )
    {
        occluder_buildmap_free(builder->occluder_buildmap);
        builder->occluder_buildmap = NULL;
    }
    world_zones_list(builder);
    world_region_final_note(builder);
}

/* After the zones: free the build maps the game does not keep. */
static void
world_builder_end_finish(struct WorldBuilder* builder)
{
    if( builder->sharelight_map )
    {
        sharelight_map_free(builder->sharelight_map);
        builder->sharelight_map = NULL;
    }
    if( builder->zones.models_missing > 0 )
        TORIRS_LOG(
            "world_builder: %d locs stand without the model they were to get\n",
            builder->zones.models_missing);
    world_zones_release(&builder->zones);
    /* The terrain build maps die here in the game. EDIT (keep_build_maps)
     * keeps them for the session: a tile edit re-blends, relights and
     * remeshes from them instead of baking the window again. */
    if( !builder->keep_build_maps )
    {
        if( builder->shademap )
        {
            shademap2_free(builder->shademap);
            builder->shademap = NULL;
        }
        if( builder->blendmap )
        {
            blendmap_free(builder->blendmap);
            builder->blendmap = NULL;
        }
        if( builder->overlaymap )
        {
            overlaymap_free(builder->overlaymap);
            builder->overlaymap = NULL;
        }
        if( builder->terrain_shapemap )
        {
            terrain_shape_map_free(builder->terrain_shapemap);
            builder->terrain_shapemap = NULL;
        }
        if( builder->lightmap )
        {
            lightmap_free(builder->lightmap);
            builder->lightmap = NULL;
        }
    }
}

/* TORIRS_REBUILD_TIMING's End line and the census, then the world is loaded
 * and EDIT is told. The split is passed in: the blocking End reads a wall
 * clock, the stepped build sums its units' busy time. */
static void
world_builder_end_report(
    struct WorldBuilder* builder,
    double end_ms,
    double collision_ms,
    double contour_ms,
    double minimap_bridge_ms,
    double terrain_mesh_ms,
    double lighting_ms,
    double occluders_free_ms)
{
    struct World* world = builder->world;

    if( wb_timing_on() )
    {
        TORI_TELEM_LINE(REBUILD_TIMING, "rebuild_timing: end=%.1fms collision=%.1f contour=%.1f minimap_bridge=%.1f "
            "terrain_mesh=%.1f lighting=%.1f occluders_free=%.1f | scenery models: n=%d "
            "srcs=%d convert=%.1fms transform=%.1fms\n",
            end_ms,
            collision_ms,
            contour_ms,
            minimap_bridge_ms,
            terrain_mesh_ms,
            lighting_ms,
            occluders_free_ms,
            builder->stats.model_builds,
            builder->stats.model_srcs,
            builder->stats.model_convert_ms,
            builder->stats.model_transform_ms);
    }

    if( wb_census_on() )
    {
        size_t const kept = builder->stats.census_proto_b + builder->stats.census_unique_b;
        TORIRS_REPORT("scenery_share: cache_hit=%d clone=%d proto_built=%d | not shareable: "
            "contour=%d sharelight=%d seq=%d\n",
            builder->stats.share_hit,
            builder->stats.share_clone,
            builder->stats.share_proto,
            builder->stats.share_no_contour,
            builder->stats.share_no_sharelight,
            builder->stats.share_no_seq);
        TORIRS_REPORT("scenery_census: total=%.2fMB kept=%.2fMB dup=%.2fMB | protos n=%d %.2fMB "
            "| dup_placements n=%d %.2fMB | unique n=%d %.2fMB\n",
            (double)(kept + builder->stats.census_dup_b) / (1024.0 * 1024.0),
            (double)kept / (1024.0 * 1024.0),
            (double)builder->stats.census_dup_b / (1024.0 * 1024.0),
            builder->stats.census_proto_n,
            (double)builder->stats.census_proto_b / (1024.0 * 1024.0),
            builder->stats.census_dup_n,
            (double)builder->stats.census_dup_b / (1024.0 * 1024.0),
            builder->stats.census_unique_n,
            (double)builder->stats.census_unique_b / (1024.0 * 1024.0));
    }

    world_zone_final_check(builder);
    world->load_complete = true;

    if( builder->edit )
        world_edit_on_bake_end(builder);
    /* The source models only this build read are build input, not scene
     * state; the game drops them when the build has landed
     * (App_WorldBuildCachesCleanup), not this. */
}

void
WorldBuilder_RebuildCenterzoneEnd(struct WorldBuilder* builder)
{
    world_builder_assert_blocking_ok(builder);

    double te0 = wb_timing_on() ? wb_now_ms() : 0.0;

    world_builder_end_collision(builder);
    double te_collision = wb_timing_on() ? wb_now_ms() : 0.0;
    world_contour_ground(builder);
    double te_contour = wb_timing_on() ? wb_now_ms() : 0.0;
    world_builder_end_passes(builder);
    double te_mid = wb_timing_on() ? wb_now_ms() : 0.0;
    world_build_scene_terrain(builder);
    double te_terrain_mesh = wb_timing_on() ? wb_now_ms() : 0.0;
    world_builder_end_region(builder);
    double te_region = wb_timing_on() ? wb_now_ms() : 0.0;
    world_build_lighting(builder);
    double te_lighting = wb_timing_on() ? wb_now_ms() : 0.0;
    world_builder_end_finish(builder);
    double te1 = wb_timing_on() ? wb_now_ms() : 0.0;

    world_builder_end_report(
        builder,
        te1 - te0,
        te_collision - te0,
        te_contour - te_collision,
        te_mid - te_contour,
        te_terrain_mesh - te_mid,
        te_lighting - te_region,
        te1 - te_lighting + te_region - te_terrain_mesh);
}

void
WorldBuilder_RebuildCenterzoneChunk(
    struct WorldBuilder* builder,
    int mapx,
    int mapz)
{
    WorldBuilder_RebuildCenterzoneChunkTerrain(builder, mapx, mapz);
    WorldBuilder_RebuildCenterzoneChunkScenery(builder, mapx, mapz);
}

void
WorldBuilder_RebuildCenterzone(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z,
    int scene_size)
{
    double t0 = wb_timing_on() ? wb_now_ms() : 0.0;

    world_builder_assert_blocking_ok(builder);
    WorldBuilder_RebuildCenterzoneBegin(builder, zone_center_x, zone_center_z, scene_size);

    double t_begin = wb_timing_on() ? wb_now_ms() : 0.0;

    world_builder_batch_begin(builder);

    struct World* world = builder->world;
    for( int mapx = world->_chunk_sw_x; mapx <= world->_chunk_ne_x; mapx++ )
    {
        for( int mapz = world->_chunk_sw_z; mapz <= world->_chunk_ne_z; mapz++ )
            WorldBuilder_RebuildCenterzoneChunkTerrain(builder, mapx, mapz);
    }
    world_builder_centerzone_void_squares(builder, zone_center_z);

    double t_terrain = wb_timing_on() ? wb_now_ms() : 0.0;

    for( int mapx = world->_chunk_sw_x; mapx <= world->_chunk_ne_x; mapx++ )
    {
        for( int mapz = world->_chunk_sw_z; mapz <= world->_chunk_ne_z; mapz++ )
            WorldBuilder_RebuildCenterzoneChunkScenery(builder, mapx, mapz);
    }

    double t_scenery = wb_timing_on() ? wb_now_ms() : 0.0;

    WorldBuilder_RebuildCenterzoneEnd(builder);

    double t_end = wb_timing_on() ? wb_now_ms() : 0.0;

    world_builder_batch_end(builder);

    if( wb_timing_on() )
    {
        double t_batch = wb_now_ms();
        TORI_TELEM_LINE(REBUILD_TIMING, "rebuild_timing: total=%.1fms begin=%.1f terrain=%.1f scenery=%.1f end=%.1f "
            "batch_flush=%.1f\n",
            t_batch - t0,
            t_begin - t0,
            t_terrain - t_begin,
            t_scenery - t_terrain,
            t_end - t_scenery,
            t_batch - t_end);
    }
}

/* The explicit-square-list twins of the centerzone halves. */
static void
world_builder_teardown_chunklist(
    struct WorldBuilder* builder,
    const int* chunks_xz,
    int count)
{
    struct World* world = builder->world;
    assert(world && "WorldBuilder_RebuildChunklistBegin: world is NULL");

    world_builder_free_transient_maps(builder);
    world_builder_hidden_clear(builder);
    World_ResetSceneChunkList(world, chunks_xz, count);
    WorldPaint_Reset(builder->paint);
}

static void
world_builder_begin_maps_chunklist(
    struct WorldBuilder* builder,
    const int* chunks_xz,
    int count)
{
    world_builder_alloc_build_maps(builder);
    world_zone_facts_begin(builder, WORLD_BUILD_CHUNKLIST);
    if( builder->edit )
        world_edit_on_bake_begin(builder, -1, -1, chunks_xz, count);
}

static void
world_builder_begin_chunklist(
    struct WorldBuilder* builder,
    const int* chunks_xz,
    int count)
{
    world_builder_teardown_chunklist(builder, chunks_xz, count);
    world_builder_clear_scene_pool(builder);
    world_builder_begin_maps_chunklist(builder, chunks_xz, count);
}

void
WorldBuilder_RebuildChunklistBegin(
    struct WorldBuilder* builder,
    const int* chunks_xz,
    int count)
{
    world_builder_assert_blocking_ok(builder);
    world_builder_begin_chunklist(builder, chunks_xz, count);
}

void
WorldBuilder_RebuildChunklist(
    struct WorldBuilder* builder,
    const int* chunks_xz,
    int count)
{
    world_builder_assert_blocking_ok(builder);
    WorldBuilder_RebuildChunklistBegin(builder, chunks_xz, count);

    world_builder_batch_begin(builder);

    for( int i = 0; i < count; i++ )
    {
        int mapx = chunks_xz[i * 2];
        int mapz = chunks_xz[i * 2 + 1];
        WorldBuilder_RebuildCenterzoneChunkTerrain(builder, mapx, mapz);
    }

    for( int i = 0; i < count; i++ )
    {
        int mapx = chunks_xz[i * 2];
        int mapz = chunks_xz[i * 2 + 1];
        WorldBuilder_RebuildCenterzoneChunkScenery(builder, mapx, mapz);
    }

    WorldBuilder_RebuildCenterzoneEnd(builder);

    world_builder_batch_end(builder);
}

/* ------------------------------------------------------------------ */
/* Stepped build (world_builder.h, "Stepped build")                    */
/* ------------------------------------------------------------------ */

/*
 * The blocking build, re-cut into units around a cursor on the builder. A unit
 * is a call the blocking path makes, or a slice of one of End's three long
 * passes through the same helper the blocking End runs to completion; the
 * units run in the blocking path's order and nothing between two of them reads
 * or writes build state, so where the cuts fall cannot change what is built.
 *
 * A plain function with an explicit cursor, not a protothread: the caller owns
 * the scheduling (WorldBuilder_BuildStep's `spent`).
 */

/* Map locs per unit of a square's scenery. */
#define WORLD_SCENERY_LOCS_PER_UNIT 768

static char const* const k_world_build_stage_names[WORLD_BUILD_STAGE_DONE] = {
    "reset",  "reset_pool",   "reset_maps", "terrain",  "scenery", "collision", "contour",
    "passes", "terrain_mesh", "region",     "lighting", "finish",  "report",    "batch_end",
};

/* TORIRS_REBUILD_TIMING=2 (the rebuild_timing source's level): one line per
 * unit of a stepped build. */
static int
wb_timing_units_on(void)
{
    return ToriTelemetry_Level(TORI_TELEM_SRC_REBUILD_TIMING) >= 2;
}

/* Squares (instance: flattened zones of every level) the window holds. Only
 * meaningful once the reset unit has placed the world. */
static int
world_builder_build_window_count(struct WorldBuilder const* builder)
{
    struct WorldBuilderBuild const* b = &builder->build;
    struct World const* world = builder->world;
    int zone_count;

    if( b->kind == WORLD_BUILD_CHUNKLIST )
        return b->chunk_count;
    if( b->kind == WORLD_BUILD_INSTANCE )
    {
        zone_count = b->scene_size / 8;
        return WORLD_MAP_TERRAIN_LEVELS * zone_count * zone_count;
    }
    assert(b->kind == WORLD_BUILD_CENTERZONE);
    return (world->_chunk_ne_x - world->_chunk_sw_x + 1) *
           (world->_chunk_ne_z - world->_chunk_sw_z + 1);
}

/* Instance: move the cursor past void zones, so a unit always places one. In
 * the terrain stage each void zone passed is filled on the way
 * (world_builder_instance_void_zone), in the blocking path's order. */
static void
world_builder_build_skip_void(struct WorldBuilder* builder)
{
    struct WorldBuilderBuild* b = &builder->build;
    int zone_count = b->scene_size / 8;
    int per_level = zone_count * zone_count;

    assert(b->kind == WORLD_BUILD_INSTANCE);
    while( b->index < b->count )
    {
        int level = b->index / per_level;
        int zx = (b->index / zone_count) % zone_count;
        int zz = b->index % zone_count;
        if( b->zones[level * WORLD_INSTANCE_ZONES * WORLD_INSTANCE_ZONES +
                     zx * WORLD_INSTANCE_ZONES + zz] != 0 )
            return;
        if( b->stage == WORLD_BUILD_STAGE_TERRAIN )
            world_builder_instance_void_zone(builder, level, zx, zz);
        b->index++;
    }
}

/* Put the cursor at the start of `stage`, skipping a window stage with
 * nothing in it. */
static void
world_builder_build_enter(
    struct WorldBuilder* builder,
    enum WorldBuildStage stage)
{
    struct WorldBuilderBuild* b = &builder->build;

    b->stage = stage;
    b->index = 0;
    b->count = 0;
    b->stage_unit = 0;
    memset(&b->square_scenery, 0, sizeof(b->square_scenery));
    switch( stage )
    {
    case WORLD_BUILD_STAGE_TERRAIN:
    case WORLD_BUILD_STAGE_SCENERY:
        b->count = world_builder_build_window_count(builder);
        /* The blocking paths' edge passes, between the terrain and the locs. */
        if( b->kind == WORLD_BUILD_INSTANCE && stage == WORLD_BUILD_STAGE_SCENERY )
            world_builder_instance_void_edges_all(builder, b->zones);
        if( b->kind == WORLD_BUILD_CENTERZONE && stage == WORLD_BUILD_STAGE_SCENERY )
            world_builder_centerzone_void_squares(builder, b->zone_center_z);
        if( b->kind == WORLD_BUILD_INSTANCE )
            world_builder_build_skip_void(builder);
        if( b->index >= b->count )
            world_builder_build_enter(builder, (enum WorldBuildStage)(stage + 1));
        break;
    case WORLD_BUILD_STAGE_END_CONTOUR:
        world_contour_ground_init(builder, &b->contour);
        break;
    case WORLD_BUILD_STAGE_END_TERRAIN_MESH:
        world_build_scene_terrain_init(&b->terrain_mesh);
        break;
    case WORLD_BUILD_STAGE_END_LIGHTING:
        world_build_lighting_init(builder, &b->lighting);
        break;
    default:
        break;
    }
}

/* Square `index` of a window that lists squares (not an instance's zones). */
static void
world_builder_build_square(
    struct WorldBuilder const* builder,
    int index,
    int* mapx,
    int* mapz)
{
    struct WorldBuilderBuild const* b = &builder->build;
    struct World const* world = builder->world;
    int span_z;

    if( b->kind == WORLD_BUILD_CHUNKLIST )
    {
        *mapx = b->chunks_xz[index * 2];
        *mapz = b->chunks_xz[index * 2 + 1];
        return;
    }
    /* RebuildCenterzone's loops: x outer, z inner. */
    span_z = world->_chunk_ne_z - world->_chunk_sw_z + 1;
    *mapx = world->_chunk_sw_x + index / span_z;
    *mapz = world->_chunk_sw_z + index % span_z;
}

/* The square or zone at the cursor, terrain or scenery. */
static void
world_builder_build_window_unit(
    struct WorldBuilder* builder,
    int scenery)
{
    struct WorldBuilderBuild* b = &builder->build;
    int mapx;
    int mapz;

    assert(b->index < b->count);
    if( b->kind == WORLD_BUILD_INSTANCE )
    {
        int zone_count = b->scene_size / 8;
        int per_level = zone_count * zone_count;
        int placed = world_builder_instance_zone(
            builder,
            b->zones,
            scenery,
            b->index / per_level,
            (b->index / zone_count) % zone_count,
            b->index % zone_count);
        assert(placed);
        (void)placed;
        b->index++;
        world_builder_build_skip_void(builder);
        return;
    }

    world_builder_build_square(builder, b->index, &mapx, &mapz);
    if( !scenery )
    {
        WorldBuilder_RebuildCenterzoneChunkTerrain(builder, mapx, mapz);
        b->index++;
        return;
    }
    /* A dense square (Lumbridge's own) is several units. */
    if( world_builder_square_scenery_step(
            builder, mapx, mapz, &b->square_scenery, WORLD_SCENERY_LOCS_PER_UNIT) )
    {
        memset(&b->square_scenery, 0, sizeof(b->square_scenery));
        b->index++;
    }
}

/* The End report's split, from the busy time each End stage has summed. */
static void
world_builder_build_report(struct WorldBuilder* builder)
{
    double const* ms = builder->build.stage_ms;
    double end_ms = 0.0;

    for( int st = WORLD_BUILD_STAGE_END_COLLISION; st <= WORLD_BUILD_STAGE_END_FINISH; st++ )
        end_ms += ms[st];
    world_builder_end_report(
        builder,
        end_ms,
        ms[WORLD_BUILD_STAGE_END_COLLISION],
        ms[WORLD_BUILD_STAGE_END_CONTOUR],
        ms[WORLD_BUILD_STAGE_END_PASSES],
        ms[WORLD_BUILD_STAGE_END_TERRAIN_MESH],
        ms[WORLD_BUILD_STAGE_END_LIGHTING],
        ms[WORLD_BUILD_STAGE_END_REGION] + ms[WORLD_BUILD_STAGE_END_FINISH]);
}

/* The batch this stepped build opened, closed, and the process told. */
static void
world_builder_batch_close(struct WorldBuilder* builder)
{
    assert(builder->build.batch_open);
    assert(g_wb_batch_build == builder);
    world_builder_batch_end(builder);
    builder->build.batch_open = 0;
    g_wb_batch_build = NULL;
}

/* Run the unit at the cursor and advance it. */
static void
world_builder_build_unit(struct WorldBuilder* builder)
{
    struct WorldBuilderBuild* b = &builder->build;

    b->stage_unit++;
    switch( b->stage )
    {
    case WORLD_BUILD_STAGE_RESET:
        if( b->kind == WORLD_BUILD_CHUNKLIST )
            world_builder_teardown_chunklist(builder, b->chunks_xz, b->chunk_count);
        else
            world_builder_teardown_centerzone(
                builder, b->zone_center_x, b->zone_center_z, b->scene_size);
        b->reset_done = 1;
        world_builder_build_enter(builder, WORLD_BUILD_STAGE_RESET_POOL);
        return;

    case WORLD_BUILD_STAGE_RESET_POOL:
        world_builder_clear_scene_pool(builder);
        world_builder_build_enter(builder, WORLD_BUILD_STAGE_RESET_MAPS);
        return;

    case WORLD_BUILD_STAGE_RESET_MAPS:
        if( b->kind == WORLD_BUILD_CHUNKLIST )
            world_builder_begin_maps_chunklist(builder, b->chunks_xz, b->chunk_count);
        else
            world_builder_begin_maps_centerzone(builder, b->zone_center_x, b->zone_center_z);
        if( b->kind == WORLD_BUILD_INSTANCE )
            world_zone_facts_instance(builder, b->zones);
        /* RebuildInstance's order: Begin, the instance hook, the batch. */
        if( b->kind == WORLD_BUILD_INSTANCE && builder->edit )
            world_edit_on_bake_instance(builder);
        b->batch_open = world_builder_batch_begin(builder);
        if( b->batch_open )
        {
            assert(g_wb_batch_build == NULL);
            g_wb_batch_build = builder;
        }
        world_builder_build_enter(builder, WORLD_BUILD_STAGE_TERRAIN);
        return;

    case WORLD_BUILD_STAGE_TERRAIN:
    case WORLD_BUILD_STAGE_SCENERY:
    {
        enum WorldBuildStage stage = b->stage;

        /* The facts of what was brought for the region, before it may go. */
        if( b->models_late && stage == WORLD_BUILD_STAGE_SCENERY && b->stage_unit == 1 )
            world_region_take_facts(builder);
        world_builder_build_window_unit(builder, stage == WORLD_BUILD_STAGE_SCENERY);
        if( b->index >= b->count )
            world_builder_build_enter(builder, (enum WorldBuildStage)(stage + 1));
        return;
    }

    case WORLD_BUILD_STAGE_END_COLLISION:
        world_builder_end_collision(builder);
        world_builder_build_enter(builder, WORLD_BUILD_STAGE_END_CONTOUR);
        return;

    case WORLD_BUILD_STAGE_END_CONTOUR:
        if( world_contour_ground_step(builder, &b->contour, WORLD_CONTOUR_PER_UNIT) )
            world_builder_build_enter(builder, WORLD_BUILD_STAGE_END_PASSES);
        return;

    case WORLD_BUILD_STAGE_END_PASSES:
        world_builder_end_passes(builder);
        world_builder_build_enter(builder, WORLD_BUILD_STAGE_END_TERRAIN_MESH);
        return;

    case WORLD_BUILD_STAGE_END_TERRAIN_MESH:
        if( world_build_scene_terrain_step(builder, &b->terrain_mesh) )
            world_builder_build_enter(builder, WORLD_BUILD_STAGE_END_REGION);
        return;

    case WORLD_BUILD_STAGE_END_REGION:
        world_builder_end_region(builder);
        world_builder_build_enter(builder, WORLD_BUILD_STAGE_END_LIGHTING);
        return;

    case WORLD_BUILD_STAGE_END_LIGHTING:
        if( world_build_lighting_step(builder, &b->lighting) )
            world_builder_build_enter(builder, WORLD_BUILD_STAGE_END_FINISH);
        return;

    case WORLD_BUILD_STAGE_END_FINISH:
        world_builder_end_finish(builder);
        world_builder_build_enter(builder, WORLD_BUILD_STAGE_END_REPORT);
        return;

    case WORLD_BUILD_STAGE_END_REPORT:
        world_builder_build_report(builder);
        world_builder_build_enter(builder, WORLD_BUILD_STAGE_BATCH_END);
        return;

    case WORLD_BUILD_STAGE_BATCH_END:
        if( b->batch_open )
            world_builder_batch_close(builder);
        else
            /* A build into another pool (a stage's, a deck's): its facts all
             * the same, for the stage that sends it. */
            world_zone_facts_publish(builder);
        b->stage = WORLD_BUILD_STAGE_DONE;
        return;

    case WORLD_BUILD_STAGE_DONE:
        break;
    }
    assert(0 && "world_builder_build_unit: no unit at the cursor");
}

/* Back to idle: the window copies freed, the process free for another build. */
static void
world_builder_build_release(struct WorldBuilder* builder)
{
    struct WorldBuilderBuild* b = &builder->build;

    assert(!b->batch_open);
    ToriMem_Free(ToriMem_Scene(), b->chunks_xz);
    ToriMem_Free(ToriMem_Scene(), b->zones);
    memset(b, 0, sizeof(*b));
    assert(g_wb_build_inflight == builder);
    g_wb_build_inflight = NULL;
}

/* The blocking path's closing lines, from busy time, plus the unit census. */
static void
world_builder_build_timing_report(struct WorldBuilder* builder)
{
    struct WorldBuilderBuild const* b = &builder->build;
    double total = 0.0;
    double end_ms = 0.0;

    for( int st = 0; st < WORLD_BUILD_STAGE_DONE; st++ )
        total += b->stage_ms[st];
    for( int st = WORLD_BUILD_STAGE_END_COLLISION; st <= WORLD_BUILD_STAGE_END_REPORT; st++ )
        end_ms += b->stage_ms[st];

    if( b->kind == WORLD_BUILD_CENTERZONE )
        TORI_TELEM_LINE(REBUILD_TIMING, "rebuild_timing: total=%.1fms begin=%.1f terrain=%.1f scenery=%.1f end=%.1f "
            "batch_flush=%.1f\n",
            total,
            b->stage_ms[WORLD_BUILD_STAGE_RESET] + b->stage_ms[WORLD_BUILD_STAGE_RESET_POOL] +
                b->stage_ms[WORLD_BUILD_STAGE_RESET_MAPS],
            b->stage_ms[WORLD_BUILD_STAGE_TERRAIN],
            b->stage_ms[WORLD_BUILD_STAGE_SCENERY],
            end_ms,
            b->stage_ms[WORLD_BUILD_STAGE_BATCH_END]);
    else if( b->kind == WORLD_BUILD_INSTANCE )
        TORI_TELEM_LINE(REBUILD_TIMING, "rebuild_timing: instance total=%.1fms\n", total);
    TORI_TELEM_LINE(REBUILD_TIMING, "rebuild_timing: stepped units=%d busy=%.1fms longest=%s %.2fms\n",
        b->units,
        total,
        b->longest_name,
        b->longest_ms);
}

static void
world_builder_build_begin(
    struct WorldBuilder* builder,
    enum WorldBuildKind kind)
{
    assert(builder);
    assert(builder->world);
    assert(!builder->build.active);
    assert(g_wb_build_inflight == NULL);

    memset(&builder->build, 0, sizeof(builder->build));
    builder->build.active = 1;
    builder->build.kind = kind;
    builder->build.stage = WORLD_BUILD_STAGE_RESET;
    g_wb_build_inflight = builder;
}

void
WorldBuilder_BuildBeginCenterzone(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z,
    int scene_size)
{
    world_builder_build_begin(builder, WORLD_BUILD_CENTERZONE);
    builder->build.zone_center_x = zone_center_x;
    builder->build.zone_center_z = zone_center_z;
    builder->build.scene_size = scene_size;
}

void
WorldBuilder_BuildBeginChunklist(
    struct WorldBuilder* builder,
    const int* chunks_xz,
    int count)
{
    size_t bytes;

    assert(chunks_xz);
    assert(count > 0);
    world_builder_build_begin(builder, WORLD_BUILD_CHUNKLIST);
    bytes = (size_t)count * 2 * sizeof(*chunks_xz);
    builder->build.chunks_xz = ToriMem_Alloc(ToriMem_Scene(), bytes);
    assert(builder->build.chunks_xz);
    memcpy(builder->build.chunks_xz, chunks_xz, bytes);
    builder->build.chunk_count = count;
}

void
WorldBuilder_BuildBeginInstance(
    struct WorldBuilder* builder,
    int zone_center_x,
    int zone_center_z,
    int scene_size,
    const int32_t* zones)
{
    size_t bytes =
        (size_t)WORLD_MAP_TERRAIN_LEVELS * WORLD_INSTANCE_ZONES * WORLD_INSTANCE_ZONES *
        sizeof(*zones);

    assert(zones);
    assert(scene_size / 8 <= WORLD_INSTANCE_ZONES);
    world_builder_build_begin(builder, WORLD_BUILD_INSTANCE);
    builder->build.zone_center_x = zone_center_x;
    builder->build.zone_center_z = zone_center_z;
    builder->build.scene_size = scene_size;
    builder->build.zones = ToriMem_Alloc(ToriMem_Scene(), bytes);
    assert(builder->build.zones);
    memcpy(builder->build.zones, zones, bytes);
}

int
WorldBuilder_BuildStep(
    struct WorldBuilder* builder,
    WorldBuildSpentFn spent,
    void* userdata)
{
    struct WorldBuilderBuild* b;

    assert(builder);
    b = &builder->build;
    assert(b->active);
    assert(g_wb_build_inflight == builder);

    for( ;; )
    {
        enum WorldBuildStage stage = b->stage;
        int stage_unit = b->stage_unit;
        double t0 = wb_timing_on() ? wb_now_ms() : 0.0;

        world_builder_build_unit(builder);
        b->units++;
        if( wb_timing_on() )
        {
            double ms = wb_now_ms() - t0;
            b->stage_ms[stage] += ms;
            if( ms > b->longest_ms )
            {
                b->longest_ms = ms;
                snprintf(
                    b->longest_name,
                    sizeof(b->longest_name),
                    "%s#%d",
                    k_world_build_stage_names[stage],
                    stage_unit);
            }
            if( wb_timing_units_on() )
                TORI_TELEM_LINE(REBUILD_TIMING, "rebuild_timing: unit %s#%d %.3fms\n",
                    k_world_build_stage_names[stage],
                    stage_unit,
                    ms);
        }

        if( b->stage == WORLD_BUILD_STAGE_DONE )
        {
            if( wb_timing_on() )
                world_builder_build_timing_report(builder);
            world_builder_build_release(builder);
            return 1;
        }
        if( spent && spent(userdata) )
            return 0;
        /* Where models may be asked for: before the locs are placed, and
         * before each zone. */
        if( b->models_late &&
            (world_builder_before_scenery(b) || b->stage == WORLD_BUILD_STAGE_END_LIGHTING) )
            return 0;
    }
}

void
WorldBuilder_BuildModelsLate(struct WorldBuilder* builder)
{
    assert(builder);
    assert(builder->build.active);
    assert(!builder->build.reset_done);
    /* EDIT makes a model as it places its loc. */
    assert(!builder->edit);
    builder->build.models_late = 1;
}

int
WorldBuilder_RegionComplete(struct WorldBuilder const* builder)
{
    assert(builder);
    return builder->build.active && builder->build.stage >= WORLD_BUILD_STAGE_END_LIGHTING;
}

int
WorldBuilder_BuildActive(const struct WorldBuilder* builder)
{
    assert(builder);
    return builder->build.active;
}

void
WorldBuilder_BuildAbort(struct WorldBuilder* builder)
{
    struct WorldBuilderBuild* b;

    assert(builder);
    b = &builder->build;
    assert(b->active);
    assert(g_wb_build_inflight == builder);

    /* Past the report the scene is complete and loaded, and EDIT has taken
     * the maps it keeps: only the batch is left to close, so close it rather
     * than tear a finished bake down. */
    if( b->stage == WORLD_BUILD_STAGE_BATCH_END )
    {
        if( b->batch_open )
            world_builder_batch_close(builder);
        world_builder_build_release(builder);
        return;
    }

    /* Left open, every element model assigned anywhere afterwards would be
     * routed into the static batch arena (ToriDraw_SceneElementSetModel). */
    if( b->batch_open )
        world_builder_batch_close(builder);
    /* Before the reset nothing was touched, and an EDIT builder's maps are
     * the last finished bake's: leave them. */
    if( b->reset_done )
        world_builder_free_transient_maps(builder);
    world_builder_build_release(builder);
}

void
WorldBuilder_HotSwap(
    struct WorldBuilder* live,
    struct WorldBuilder* staged)
{
    struct WorldBuilderHiddenLoc* hidden_locs;
    int hidden_count;
    int hidden_capacity;

    assert(live);
    assert(staged);
    assert(live != staged);
    assert(live->scene == staged->scene);
    assert(live->world != staged->world);
    /* Both idle: the staged build complete, the live one not mid-build. */
    assert(!live->build.active);
    assert(!staged->build.active);
    /* The game's layout on both. EDIT keeps build maps resident and ties
     * them to its world's window, which a swap would split from the scene. */
    assert(!live->edit);
    assert(!staged->edit);
    /* A finished STATIC bake keeps no build map. */
    assert(!staged->blendmap);
    assert(!staged->overlaymap);
    assert(!staged->terrain_shapemap);
    assert(!staged->decor_buildmap);
    assert(!staged->lightmap);
    assert(!staged->sharelight_map);
    assert(!staged->shademap);
    assert(!staged->flag_map);
    assert(!staged->occluder_buildmap);
    /* Distinct pools, or the clear below would take the new scene with it. */
    assert(live->static_pool != staged->static_pool);
    assert(live->dynamic_pool != staged->dynamic_pool);

    double const t_swap0 = wb_timing_on() ? wb_now_ms() : 0.0;
    double t_world;
    double t_clear;
    double t_adopt;

    /* The world's scene half... */
    World_SwapScene(live->world, staged->world);
    WorldPaint_SwapScene(live->paint, staged->paint);
    t_world = wb_timing_on() ? wb_now_ms() : 0.0;

    /* ...and the builder state that describes it: the placements its build
     * found hidden behind a -1 multiloc rung. Every other field of a builder
     * is either the build's own scratch (freed above, asserted) or its
     * binding (world, cache, scene, varps, pools), which stays. */
    hidden_locs = live->hidden_locs;
    hidden_count = live->hidden_loc_count;
    hidden_capacity = live->hidden_loc_capacity;
    live->hidden_locs = staged->hidden_locs;
    live->hidden_loc_count = staged->hidden_loc_count;
    live->hidden_loc_capacity = staged->hidden_loc_capacity;
    staged->hidden_locs = hidden_locs;
    staged->hidden_loc_count = hidden_count;
    staged->hidden_loc_capacity = hidden_capacity;
    /* The level the staged build was restricted to (WorldBuilder_LowmemLevelBuilt). */
    live->lowmem_level = staged->lowmem_level;
    live->lowmem_level_only = staged->lowmem_level_only;
    live->loc_occluders_off = staged->loc_occluders_off;
    live->ground_decor_blocks_inactive = staged->ground_decor_blocks_inactive;

    /*
     * The elements. The old scene's static set goes first -- for view 0 that
     * clear is also the retained renderers' ZONE_DROPs of the drawn window
     * and its WORLD_CLEAR -- then the new scene's elements join the live pool
     * under the ids they were built with, which the swapped scenery and
     * terrain records and the swapped painter already name. Their renderer
     * loads were withheld while they were built (ToriDraw_SceneSetDeferredPool)
     * and go out now, for view 0 as its window's zones: a stage's that were
     * not sent yet and its WORLD_PRESENT (ToriDraw_SceneStageBegin), or -- no
     * stage -- every zone of it and the present, as a build in place's (each
     * animated loc's ANIM_LOAD after the zones).
     */
    /* The old scene's ~18k models are freed over the next frames
     * (ToriDraw_SceneGraveyardDrain, app_run_background_floor): both scenes
     * are resident during a background rebuild anyway, and the free was ~2.6 ms
     * of the swap's frame. */
    ToriDraw_SceneClearPoolDeferFree(live->scene, live->static_pool);
    t_clear = wb_timing_on() ? wb_now_ms() : 0.0;
    /* The live pool's zone window is the new scene's from here (the world's
     * base swapped above): the adoption presents it. */
    ToriDraw_SceneSetZoneWindow(live->scene,
        live->static_pool,
        live->world->_base_tile_x,
        live->world->_base_tile_z,
        live->world->_scene_size);
    ToriDraw_SceneAdoptPool(live->scene, staged->static_pool, live->static_pool);
    t_adopt = wb_timing_on() ? wb_now_ms() : 0.0;

    /* The orphan sweep a build in place runs at its reset (RESET_POOL), over
     * the LIVE world's entities and dynamic pool: the staged build ran it over
     * its own, empty ones. Entity records and their element ids are not
     * otherwise touched by the swap. */
    world_builder_reconcile_dynamic_elements(live);
    if( wb_timing_on() )
        TORI_TELEM_LINE(REBUILD_TIMING,
            "rebuild_timing: hotswap world=%.2fms clear_old=%.2fms adopt=%.2fms reconcile=%.2fms\n",
            t_world - t_swap0, t_clear - t_world, t_adopt - t_clear, wb_now_ms() - t_adopt);
}

void
WorldBuilder_WireHiddenPut(
    struct ToriDraw_WireOut* out,
    struct WorldBuilder const* builder)
{
    assert(out);
    assert(builder);
    ToriDraw_WirePutI32(out, builder->hidden_loc_count);
    ToriDraw_WirePut(
        out, builder->hidden_locs, (size_t)builder->hidden_loc_count * sizeof(struct WorldBuilderHiddenLoc));
    /* The build's zone facts: plain data (no address crosses to the web
     * worker's own memory), published by the build that made them. */
    ToriDraw_WirePutI32(out, builder->zone_facts.magic == WORLD_ZONE_FACTS_MAGIC ? 1 : 0);
    if( builder->zone_facts.magic == WORLD_ZONE_FACTS_MAGIC )
        ToriDraw_WirePut(out, &builder->zone_facts, sizeof(builder->zone_facts));
}

void
WorldBuilder_WireHiddenGet(
    struct ToriDraw_WireIn* in,
    struct WorldBuilder* builder)
{
    int count;

    assert(in);
    assert(builder);
    /* A builder that has not built: nothing hidden yet. */
    assert(builder->hidden_loc_count == 0);
    count = ToriDraw_WireGetI32(in);
    assert(count >= 0);
    if( count > 0 )
    {
        builder->hidden_locs = ToriMem_Realloc(
            ToriMem_Scene(), builder->hidden_locs, (size_t)count * sizeof(struct WorldBuilderHiddenLoc));
        assert(builder->hidden_locs);
        builder->hidden_loc_capacity = count;
        ToriDraw_WireGet(in, builder->hidden_locs, (size_t)count * sizeof(struct WorldBuilderHiddenLoc));
        builder->hidden_loc_count = count;
    }
    /* The build's zone facts, given to the scene for this builder's pool as
     * the build's own end would have (world_zone_facts_publish). */
    if( ToriDraw_WireGetI32(in) )
    {
        ToriDraw_WireGet(in, &builder->zone_facts, sizeof(builder->zone_facts));
        assert(builder->zone_facts.magic == WORLD_ZONE_FACTS_MAGIC);
        builder->zone_facts_open = 1;
        world_zone_facts_publish(builder);
    }
}

/* Client-TS locChangeUnchecked (Client.ts:7733): a zone LOC_ADD_CHANGE/LOC_DEL
 * removes the loc in the target layer (scene + collision) and, for a real id,
 * spawns the replacement. torirs keeps every loc layer in one scenery pool, so
 * World_SceneryFindAt filters by the shape's layer; the removed scene element is
 * torn down via the entity-removed event (ToriDraw_SceneElementRemove), and the
 * new loc is flagged runtime_spawn so world_cycle re-registers it with the
 * painter each frame (the baked static set can't take late additions). */
static void
world_builder_apply_loc_change(
    struct WorldBuilder* builder,
    int scene_x,
    int scene_z,
    int level,
    int loc_id,
    int shape,
    int angle)
{
    struct World* world = builder->world;
    int idx;

    assert(builder);

    /* 0. Whatever was hidden in this layer is replaced too (re-noted below
     * when the new loc is itself hidden). */
    world_builder_hidden_forget_at(builder, scene_x, scene_z, level, shape);

    /* 1. Remove the existing loc in this shape's layer (collision + scene).
     * Loop: an L-shaped wall (WALL_TWO_SIDES) and a double diagonal wall decor
     * register two pool entries (one per model half), and all halves must go.
     * The collision del runs once per entry but is an AND-NOT (idempotent). */
    while( (idx = World_SceneryFindAt(world, scene_x, scene_z, level, shape)) >= 0 )
    {
        struct WorldEntity_Scenery* old =
            World_EntityPoolGet(&world->entities.scenery, idx);
        if( old )
        {
            /* Resolve the same way the spawn below does, or the undo reads a
             * different loc than the one that was added: the pool stores the
             * BASE id, so a multiloc's collision/minimap footprint has to be
             * re-derived through the transform to match what was applied. */
            struct ToriRS_Location old_resolved;
            struct ToriRS_Location* old_cfg = world_builder_resolve_loc_for_place(
                builder, WorldAssets_Location(&builder->assets, old->loc_id), &old_resolved);
            if( old_cfg )
            {
                struct ToriRS_MapLoc old_ml = {
                    .loc_id = old->loc_id,
                    .shape_select = old->shape,
                    .orientation = old->angle,
                    .chunk_pos_x = scene_x,
                    .chunk_pos_z = scene_z,
                    .chunk_pos_level = level,
                };
                world_collision_del_loc(builder, &old_ml, old_cfg, scene_x, scene_z);

                /* Erase the old loc's minimap wall/door line (reference
                 * rebuilds the whole minimap buffer from the scene; torirs
                 * edits the baked tile bits and bumps minimap_seq so the app
                 * rebakes the map sprite). */
                if( world->minimap && old_cfg->map_scene_id == -1 )
                {
                    int mm_flags = scenery_minimap_wall_flags(
                        old->shape, old->angle, old_cfg->is_interactive);
                    if( mm_flags != 0 )
                    {
                        minimap_del_tile_wall(
                            world->minimap, scene_x, scene_z, level, mm_flags);
                        world->minimap_seq++;
                    }
                }
            }
            /* Both releases address the PAINT grid, so a bridge column has to
             * make the push-down trip first (World_LocPaintLevel): the deck's
             * baked slot was moved from cache level 1 to paint level 0 when the
             * scene was built, and releasing at the cache level would silently
             * find nothing there. */
            int paint_level = World_LocPaintLevel(world, scene_x, scene_z, level);
            /* A removed WALL loc must also release its exclusive painter tile
             * slot (wall_a/wall_b): the dead static element would otherwise
             * keep the slot claimed, blocking the replacement wall's per-frame
             * registration and leaving a stale reference. */
            if( old->shape >= RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE &&
                old->shape <= RSCACHE_LOC_SHAPE_WALL_RECT_CORNER && builder->paint->painter )
                painter_release_wall(
                    builder->paint->painter, scene_x, scene_z, paint_level, old->element_id);
            /* Same for a centrepiece/decoration: the baked static scenery element
             * has to leave its tile chains, or it keeps drawing whatever scene
             * element id it holds — and that id is handed straight back to the
             * replacement loc below, so the new model draws twice at two
             * different depths. See painter_release_scenery. */
            if( builder->paint->painter )
            {
                painter_release_scenery(
                    builder->paint->painter, scene_x, scene_z, paint_level, old->element_id);
                /* And the decor slots, for the same reason (wall decor and
                 * ground decor are single slots, not chains). */
                painter_release_decor(
                    builder->paint->painter, scene_x, scene_z, paint_level, old->element_id);
            }
        }
        World_SceneryRemove(world, idx);
    }

    /*
     * 1b. Drop the old loc's ambient emitter, if it had one.
     *
     * The emitter list is otherwise only ever built by a full scene walk, so a
     * loc that stops existing keeps sounding until the player walks far enough
     * to force a rebuild -- a switched-off machine that hums until you leave the
     * room. Keyed on the tile rather than the loc id because the id here is the
     * base and the emitter was registered against the resolved multiloc.
     */
    World_RemoveAreaSoundAt(world, scene_x, scene_z, level);

    /* 2. Spawn the replacement loc (LOC_DEL passes loc_id < 0 and stops here). */
    if( loc_id >= 0 )
    {
        /* Resolve the multiloc transform, exactly as the static build does. A
         * zone LOC packet names the BASE id, and a multiloc base commonly
         * carries no model of its own — without this the spawn silently drops
         * (scenery_load_model finds no model ids) or draws the wrong state. */
        struct ToriRS_Location resolved_cfg;
        struct ToriRS_Location* cfg = world_builder_resolve_loc_for_place(
            builder, WorldAssets_Location(&builder->assets, loc_id), &resolved_cfg);
        if( cfg )
        {
            /* The map keeps its base id while a varp changes the child. A
             * per-build memo hit here would restore the old child's actions
             * (e.g. Board after logging in aboard, instead of Disembark). */
            World_SceneryInfoMemoInvalidate(world, loc_id);
            struct ToriRS_MapLoc ml = {
                .loc_id = loc_id,
                .shape_select = shape,
                .orientation = angle,
                .chunk_pos_x = scene_x,
                .chunk_pos_z = scene_z,
                .chunk_pos_level = level,
            };
            /* No build in place: a runtime loc is not the static world. Its
             * elements emit MODEL_LOAD/ANIM_LOAD and leave with MODEL_UNLOAD,
             * which every renderer retains and frees per element. As a build
             * of its own, each spawn's geometry joined the static world and
             * nothing ever cleared it -- only a map rebuild clears it -- so a
             * fight that re-adds locs every round (Ocellus phase 2,
             * 2026-10-22) grew the static world without bound. */
            builder->scenery_runtime_spawn = 1;
            /* Reuse the build path for correct per-shape model/orientation/size,
             * but suppress its single-slot painter registration (it would assert
             * on the baked static slot and be truncated next frame anyway) — the
             * spawned loc is drawn via world_cycle's per-frame scenery pass. The
             * shade/occluder/decor/sharelight accumulators are build-only (freed
             * at build end); world_scenery.u.c's scenery_shade_/scenery_occluder_/
             * scenery_decor_ shims answer for their absence, so those calls are
             * safe no-ops here. */
            painter_set_suppress_slot_registration(builder->paint->painter, 1);
            int contour_from = contour_ground_q_count(&builder->contour_ground_queue);
            scenery_add(builder, &ml, cfg, scene_x, scene_z);
            /* Contoured now, as the reference does on a loc add (deob
             * Statics.method8559 -> class393.method8974: light, then contour
             * to the tile heights). The queue is drained only by a build's
             * End, so a runtime rail or support on a slope drew flat at its
             * centre height (Forgettable Tale's platform mouths), and its
             * entry outlived the element it named. Only this add's entries:
             * a stepped build's own are still waiting for its End. */
            world_contour_ground_range(
                builder, contour_from, contour_ground_q_count(&builder->contour_ground_queue));
            contour_ground_q_truncate(&builder->contour_ground_queue, contour_from);
            painter_set_suppress_slot_registration(builder->paint->painter, 0);
            builder->scenery_runtime_spawn = 0;
            /* Collision only when the spawn registered a pool entry: the entry
             * is what lets the NEXT change on this tile find and undo this
             * collision — adding collision for a loc that failed to spawn (model
             * missing / shape absent) would leave phantom, un-removable flags. */
            if( World_SceneryFindAt(world, scene_x, scene_z, level, shape) >= 0 )
            {
                world_collision_add_loc(builder, &ml, cfg, scene_x, scene_z);
                /* And the new loc's ambient emitter. `cfg` is the resolved
                 * multiloc, which is what decides the sound -- a lever's two
                 * states can name different ones. */
                world_builder_add_loc_area_sound(builder, &ml, cfg, scene_x, scene_z);
                /* Draw the new loc's minimap line (red when interactive — an
                 * open door keeps its red line at the new edge). */
                /* Mapscene locs draw a sprite, not lines (drawDetail skips
                 * the wall branch for them). */
                if( world->minimap && cfg->map_scene_id == -1 )
                {
                    int mm_flags =
                        scenery_minimap_wall_flags(shape, angle, cfg->is_interactive);
                    if( mm_flags != 0 )
                    {
                        minimap_add_tile_wall(
                            world->minimap, scene_x, scene_z, level, mm_flags);
                        world->minimap_seq++;
                    }
                }
            }
        }
        else
        {
            /* The multiloc resolves to -1 right now: nothing to draw, but the
             * placement stands, exactly as the reference keeps its
             * DynamicObject (see WorldBuilderHiddenLoc, world_builder.h). */
            world_builder_hidden_note(builder, scene_x, scene_z, level, loc_id, shape, angle);
        }
    }
}

void
WorldBuilder_ApplyLocChange(
    struct WorldBuilder* builder,
    int scene_x,
    int scene_z,
    int level,
    int loc_id,
    int shape,
    int angle)
{
    struct WorldEditStash stash;

    assert(builder);
    /* Not into a stepped build's own half-built scene and its live build
     * maps; and not while any stepped build holds the scene batch, or its
     * model would load into that batch (g_wb_batch_build). A build that holds
     * no batch -- the background rebuild's staging scene, in its own pools --
     * leaves every OTHER builder's loc changes free to land. */
    assert(!builder->build.active);
    assert(g_wb_batch_build == NULL);

    /* The game's runtime change, under either layout. EDIT's build maps are
     * resident, and this path must neither write a ghost's shadow into them
     * nor be captured as a placement: it runs against the maps the game has
     * after a bake, which is none. */
    if( !builder->edit )
    {
        world_builder_apply_loc_change(builder, scene_x, scene_z, level, loc_id, shape, angle);
        return;
    }
    world_edit_stash_maps(builder, &stash);
    world_builder_apply_loc_change(builder, scene_x, scene_z, level, loc_id, shape, angle);
    world_edit_unstash_maps(builder, &stash);
}

/* The collision half of WorldBuilder_ApplyLocChange, into `maps` -- copies of
 * the world's collision maps -- instead of the world's. See the header. */
int
WorldBuilder_LocChangeCollisionInto(
    struct WorldBuilder* builder,
    struct CollisionMap* const* maps,
    int scene_x,
    int scene_z,
    int level,
    int loc_id,
    int shape,
    int angle)
{
    struct World* world;
    struct World_EntityPool* pool;

    assert(builder);
    assert(maps);
    world = builder->world;
    assert(world);

    /* 1. Undo what stands in the layer now: every pool entry of it (both
     *    halves of an L-shaped wall), each through the rung it was stamped
     *    with, as ApplyLocChange's removal loop does -- in pool order, by the
     *    tile index (the pool does not change in this loop). A shape with no
     *    layer matches nothing, as the walk's layer test did. */
    pool = &world->entities.scenery;
    for( int i = World_LocShapeToLayer(shape) < 0 ? -1 : World_SceneryFindAt(world, scene_x, scene_z, level, shape);
         i >= 0;
         i = World_SceneryFindAtAfter(world, scene_x, scene_z, level, shape, i) )
    {
        struct WorldEntity_Scenery* old = World_EntityPoolAt(pool, i);
        struct ToriRS_Location old_resolved;
        struct ToriRS_Location* old_base;
        struct ToriRS_Location* old_cfg;

        old_base = WorldAssets_Location(&builder->assets, old->loc_id);
        old_cfg = old_base ? world_builder_resolve_loc_for_place(builder, old_base, &old_resolved)
                           : NULL;
        if( old_cfg )
        {
            struct ToriRS_MapLoc old_ml = {
                .loc_id = old->loc_id,
                .shape_select = old->shape,
                .orientation = old->angle,
                .chunk_pos_x = scene_x,
                .chunk_pos_z = scene_z,
                .chunk_pos_level = level,
            };
            world_collision_apply_loc_into(builder, maps, &old_ml, old_cfg, scene_x, scene_z, 0);
        }
    }

    /* 2. Stamp the replacement (LOC_DEL passes loc_id < 0 and stops here). */
    if( loc_id >= 0 )
    {
        struct ToriRS_Location* base = WorldAssets_Location(&builder->assets, loc_id);
        struct ToriRS_Location resolved;
        struct ToriRS_Location* cfg;

        if( !base )
            return 0;
        /* NULL: the rung the varps select is no loc, which stamps nothing --
         * the hidden placement ApplyLocChange keeps. */
        cfg = world_builder_resolve_loc_for_place(builder, base, &resolved);
        if( cfg )
        {
            struct ToriRS_MapLoc ml = {
                .loc_id = loc_id,
                .shape_select = shape,
                .orientation = angle,
                .chunk_pos_x = scene_x,
                .chunk_pos_z = scene_z,
                .chunk_pos_level = level,
            };
            world_collision_apply_loc_into(builder, maps, &ml, cfg, scene_x, scene_z, 1);
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Layouts: the STATIC table, the dispatchers                          */
/* ------------------------------------------------------------------ */

static void
world_builder_static_rebuild_window(
    struct WorldBuilder* builder,
    const struct WorldBuilderWindow* window)
{
    assert(builder);
    assert(window);
    if( window->zone_center_x >= 0 )
    {
        WorldBuilder_RebuildCenterzone(
            builder, window->zone_center_x, window->zone_center_z, window->scene_size);
        return;
    }
    assert(window->chunks_xz);
    assert(window->chunk_count > 0);
    WorldBuilder_RebuildChunklist(builder, window->chunks_xz, window->chunk_count);
}

/* The game's loc change, as a placement. The handle is the scenery pool index
 * the change registered: STATIC has no handle that survives the next change on
 * the tile, and says so in the header. */
static int
world_builder_static_loc_place(
    struct WorldBuilder* builder,
    const struct World_LocPlacement* placement)
{
    assert(builder);
    assert(placement);
    WorldBuilder_ApplyLocChange(
        builder,
        placement->scene_x,
        placement->scene_z,
        placement->level,
        placement->loc_id,
        placement->shape,
        placement->angle);
    return World_SceneryFindAt(
        builder->world, placement->scene_x, placement->scene_z, placement->level, placement->shape);
}

static void
world_builder_static_loc_remove(
    struct WorldBuilder* builder,
    int placement_handle)
{
    struct WorldEntity_Scenery* scenery;

    assert(builder);
    assert(placement_handle >= 0);
    scenery = World_EntityPoolGet(&builder->world->entities.scenery, placement_handle);
    assert(scenery);
    WorldBuilder_ApplyLocChange(
        builder,
        scenery->grid_position.x,
        scenery->grid_position.z,
        scenery->grid_position.level,
        -1,
        scenery->shape,
        scenery->angle);
}

static int
world_builder_static_flush(struct WorldBuilder* builder)
{
    assert(builder);
    (void)builder;
    return WORLD_BUILDER_FLUSH_OK;
}

const struct WorldBuilderOps g_world_builder_ops_static = {
    .name = "static",
    .rebuild_window = world_builder_static_rebuild_window,
    /* None: a STATIC world answers an edit by rebuilding its window. */
    .tile_set = NULL,
    .loc_place = world_builder_static_loc_place,
    .loc_remove = world_builder_static_loc_remove,
    .flush = world_builder_static_flush,
};

int
WorldBuilder_LayoutParse(
    const char* name,
    enum WorldBuilderLayout* out)
{
    assert(name);
    assert(out);
    if( strcmp(name, "static") == 0 )
    {
        *out = WORLD_BUILDER_LAYOUT_STATIC;
        return 1;
    }
    if( strcmp(name, "edit") == 0 )
    {
        *out = WORLD_BUILDER_LAYOUT_EDIT;
        return 1;
    }
    return 0;
}

enum WorldBuilderLayout
WorldBuilder_GetLayout(const struct WorldBuilder* builder)
{
    assert(builder);
    return builder->ops == &g_world_builder_ops_edit ? WORLD_BUILDER_LAYOUT_EDIT
                                                     : WORLD_BUILDER_LAYOUT_STATIC;
}

void
WorldBuilder_RebuildWindow(
    struct WorldBuilder* builder,
    const struct WorldBuilderWindow* window)
{
    assert(builder);
    assert(builder->ops);
    builder->ops->rebuild_window(builder, window);
}

void
WorldBuilder_TileSet(
    struct WorldBuilder* builder,
    int scene_x,
    int scene_z,
    int level,
    const struct ToriRS_MapFloor* floor)
{
    assert(builder);
    assert(builder->ops);
    /* STATIC has no tile-local edit: its caller rebuilds the window. */
    assert(builder->ops->tile_set);
    assert(floor);
    builder->ops->tile_set(builder, scene_x, scene_z, level, floor);
}

int
WorldBuilder_LocPlace(
    struct WorldBuilder* builder,
    const struct World_LocPlacement* placement)
{
    assert(builder);
    assert(builder->ops);
    assert(placement);
    return builder->ops->loc_place(builder, placement);
}

void
WorldBuilder_LocRemove(
    struct WorldBuilder* builder,
    int placement_handle)
{
    assert(builder);
    assert(builder->ops);
    builder->ops->loc_remove(builder, placement_handle);
}

int
WorldBuilder_Flush(struct WorldBuilder* builder)
{
    assert(builder);
    assert(builder->ops);
    return builder->ops->flush(builder);
}

/* The EDIT layout (edit/world_edit.h): a fragment of this translation unit, so
 * it reaches the bake's own helpers and needs no object of its own. */
// clang-format off
#include "edit/world_edit.u.c"
// clang-format on

void
WorldBuilder_PrepareStatics(void)
{
    /* Every switch a build reads from the environment, read here, on the game
     * thread, before a worker thread builds (taskworker_world_rebuild.c): a
     * worker never calls getenv, which races a setenv on another thread. */
    (void)wb_timing_on();
    (void)wb_timing_units_on();
    (void)wb_census_on();
    (void)WB_ENV_SCENERY_DEBUG();
    (void)WB_ENV_STRIP_TEXTURES();
    (void)WB_ENV_NO_FACE_CLONE();
    (void)WB_ENV_ZONE_FINAL_CHECK();
    (void)wb_env_zbuffer_locs();
    (void)wb_env_tiledata();
    (void)WorldBuilder_TimingOn();
    world_decode_tile_prepare();
    World_PrepareStatics();
}
