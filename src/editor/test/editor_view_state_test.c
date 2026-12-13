/*
 * The shared view state and the collision layers, headless
 * (editor/editor_view_state.h, editor/editor_collision_view.h):
 *
 *   - the view-state field round-trips and refuses what is out of range;
 *   - the level and roof modes' masks, the "as in game" cap included, and
 *     that the active plane is never removed;
 *   - the link: one writer, the publish throttle, its own echo ignored,
 *     another window's adopted, leaving and rejoining the group (the relay
 *     is a stub Editor_StateSet here; test-editor-views runs it through a
 *     real embedded server);
 *   - a raster against the collision map it was read from: walls, locs,
 *     floor and projectile blockers stamped with collision_map.c's own
 *     primitives, each layer's count equal to a direct query of the map
 *     through collision_map.h's masks;
 *   - the inspector: which loc stamps a tile, a wall seen from the far side
 *     of its edge, inactive floor decor, and a bridge column.
 *
 * make -C src test-editor-view-state
 */

#include "editor/editor_collision_view.h"
#include "editor/editor_view_state.h"
#include "game/rs_minimenu_build.h"
#include "torirsmaped/torirs_maped_view.h"
#include "world/map/collision_map.h"

#include <rscache.h>

#include <stdio.h>
#include <string.h>

static int g_checks;
static int g_failed;

static void
check(
    int ok,
    const char* what)
{
    g_checks++;
    if( !ok )
    {
        g_failed++;
        printf("FAIL: %s\n", what);
    }
}

/* ---- the relay stub ------------------------------------------------------ */

static int g_sets;
static uint32_t g_set_key;
static int32_t g_set_values[TORIRSMAPED_STATE_VALUES_MAX];
static int g_set_count;

int
Editor_StateSet(
    struct Editor* editor,
    uint32_t key,
    const int32_t* values,
    int count)
{
    (void)editor;
    g_sets++;
    g_set_key = key;
    g_set_count = count;
    memcpy(g_set_values, values, sizeof(int32_t) * (size_t)count);
    return 1;
}

static void
test_wire(void)
{
    struct EditorViewState a;
    struct EditorViewState b;
    int32_t values[EDITOR_VIEW_STATE_VALUES];
    int32_t writer = 0;

    EditorViewState_Default(&a);
    a.focus_x = 3222;
    a.focus_z = 3218;
    a.footprint_x0 = 400;
    a.footprint_z0 = 399;
    a.footprint_x1 = 406;
    a.footprint_z1 = 405;
    a.active_level = 2;
    a.level_mode = EDITOR_VIEW_LEVEL_ACTIVE_ONLY;
    a.roof_mode = EDITOR_VIEW_ROOF_AS_IN_GAME;
    a.layers |= EDITOR_VIEW_STATE_LAYER_COLLISION | EDITOR_VIEW_STATE_LAYER_COLL_SIGHT;
    a.follow = 0;
    EditorViewState_Encode(&a, 77, values);
    check(EditorViewState_Decode(values, EDITOR_VIEW_STATE_VALUES, &b, &writer), "a state decodes");
    check(EditorViewState_Equal(&a, &b) && writer == 77, "and round-trips with its writer");
    check(!EditorViewState_Decode(values, EDITOR_VIEW_STATE_VALUES - 1, &b, NULL), "a short field is refused");
    values[EDITOR_VIEW_STATE_V_VERSION] = 99;
    check(!EditorViewState_Decode(values, EDITOR_VIEW_STATE_VALUES, &b, NULL), "another version is refused");
    EditorViewState_Encode(&a, 77, values);
    values[EDITOR_VIEW_STATE_V_ACTIVE_LEVEL] = 4;
    check(!EditorViewState_Decode(values, EDITOR_VIEW_STATE_VALUES, &b, NULL), "level 4 is refused");
    EditorViewState_Encode(&a, 77, values);
    values[EDITOR_VIEW_STATE_V_LAYERS] = 1 << 20;
    check(!EditorViewState_Decode(values, EDITOR_VIEW_STATE_VALUES, &b, NULL), "an unknown layer bit is refused");
    check(EditorViewState_LayerByName("coll_sight") == EDITOR_VIEW_STATE_LAYER_COLL_SIGHT
              && EditorViewState_LevelModeByName("as_in_game") == EDITOR_VIEW_LEVEL_AS_IN_GAME
              && EditorViewState_RoofModeByName("hidden_above") == EDITOR_VIEW_ROOF_HIDDEN_ABOVE,
        "names map to bits and modes");
}

static uint8_t
mask_of(
    int level_mode,
    int roof_mode,
    int active,
    int game_top)
{
    struct EditorViewState s;
    EditorViewState_Default(&s);
    s.level_mode = level_mode;
    s.roof_mode = roof_mode;
    s.active_level = active;
    return EditorViewState_LevelMask(&s, game_top);
}

static void
test_masks(void)
{
    check(mask_of(EDITOR_VIEW_LEVEL_ALL, EDITOR_VIEW_ROOF_SHOWN, 0, 0) == 0xF, "all levels, roofs shown: 0..3");
    check(mask_of(EDITOR_VIEW_LEVEL_ACTIVE_ONLY, EDITOR_VIEW_ROOF_SHOWN, 1, 3) == 0x2, "active only: plane 1 alone");
    check(mask_of(EDITOR_VIEW_LEVEL_ACTIVE_AND_BELOW, EDITOR_VIEW_ROOF_SHOWN, 2, 3) == 0x7, "active and below: 0..2");
    check(mask_of(EDITOR_VIEW_LEVEL_ALL, EDITOR_VIEW_ROOF_HIDDEN_ABOVE, 1, 3) == 0x3, "roofs hidden above 1: 0..1");
    /* The game's rule: a remove-roof tile at the focus (game_top = its level)
     * caps the draw there; no roof over it draws everything. */
    check(mask_of(EDITOR_VIEW_LEVEL_AS_IN_GAME, EDITOR_VIEW_ROOF_SHOWN, 0, 0) == 0x1,
        "as in game under a roof on 0: plane 0 only");
    check(mask_of(EDITOR_VIEW_LEVEL_AS_IN_GAME, EDITOR_VIEW_ROOF_SHOWN, 0, 3) == 0xF,
        "as in game in the open: every plane");
    check(mask_of(EDITOR_VIEW_LEVEL_ALL, EDITOR_VIEW_ROOF_AS_IN_GAME, 1, 1) == 0x3,
        "roofs as in game, inside on level 1: 0..1");
    check(mask_of(EDITOR_VIEW_LEVEL_ACTIVE_ONLY, EDITOR_VIEW_ROOF_AS_IN_GAME, 2, 0) == 0x4,
        "a roof cap never removes the active plane");
    check(mask_of(EDITOR_VIEW_LEVEL_ACTIVE_ONLY, EDITOR_VIEW_ROOF_SHOWN, 3, 0) == 0x8,
        "roofs shown ignores the game's cap");
}

static void
test_link(void)
{
    struct EditorViewStateLink a;
    struct EditorViewStateLink b;
    struct EditorViewState next;
    int32_t echo[EDITOR_VIEW_STATE_VALUES];

    EditorViewStateLink_Init(&a, 1);
    EditorViewStateLink_Init(&b, 2);
    check(a.token != b.token && a.token != 0, "two links draw different tokens");
    check(a.grouped && b.grouped, "links start in the group");

    g_sets = 0;
    next = a.state;
    next.layers |= EDITOR_VIEW_STATE_LAYER_COLLISION;
    check(EditorViewStateLink_Set(&a, &next), "Set takes a change");
    check(!EditorViewStateLink_Set(&a, &next), "and not the same state twice");
    check(EditorViewStateLink_Tick(&a, (struct Editor*)&a, 1000) && g_sets == 1
              && g_set_key == TORIRSMAPED_STATE_VIEW_STATE && g_set_count == EDITOR_VIEW_STATE_VALUES,
        "a layer change publishes on the next tick, as the view-state key");
    check(!EditorViewStateLink_Tick(&a, (struct Editor*)&a, 1001), "nothing more to publish");

    /* Camera motion: throttled to EDITOR_VIEW_STATE_FOCUS_MS. */
    next = a.state;
    next.focus_x = 3230;
    EditorViewStateLink_Set(&a, &next);
    check(!EditorViewStateLink_Tick(&a, (struct Editor*)&a, 1000 + EDITOR_VIEW_STATE_FOCUS_MS - 1),
        "a focus move inside the throttle waits");
    check(EditorViewStateLink_Tick(&a, (struct Editor*)&a, 1000 + EDITOR_VIEW_STATE_FOCUS_MS),
        "and goes out once it passes");
    memcpy(echo, g_set_values, sizeof(echo));

    check(EditorViewStateLink_OnFact(&a, TORIRSMAPED_STATE_VIEW_STATE, echo, EDITOR_VIEW_STATE_VALUES)
              && a.adopted == 0,
        "a window ignores its own echo");
    check(EditorViewStateLink_OnFact(&b, TORIRSMAPED_STATE_VIEW_STATE, echo, EDITOR_VIEW_STATE_VALUES)
              && b.adopted == 1 && EditorViewState_Equal(&a.state, &b.state),
        "another window adopts it");
    check(!EditorViewStateLink_OnFact(&b, TORIRSMAPED_STATE_EDIT_LEVEL, echo, 1), "other keys are not consumed");

    /* B leaves: it neither publishes nor adopts; rejoining takes the group's. */
    EditorViewStateLink_SetGrouped(&b, 0);
    next = b.state;
    next.level_mode = EDITOR_VIEW_LEVEL_ACTIVE_ONLY;
    EditorViewStateLink_Set(&b, &next);
    g_sets = 0;
    check(!EditorViewStateLink_Tick(&b, (struct Editor*)&b, 5000) && g_sets == 0, "out of the group nothing goes out");
    next = a.state;
    next.roof_mode = EDITOR_VIEW_ROOF_HIDDEN_ABOVE;
    EditorViewStateLink_Set(&a, &next);
    EditorViewStateLink_Tick(&a, (struct Editor*)&a, 6000);
    memcpy(echo, g_set_values, sizeof(echo));
    EditorViewStateLink_OnFact(&b, TORIRSMAPED_STATE_VIEW_STATE, echo, EDITOR_VIEW_STATE_VALUES);
    check(b.state.level_mode == EDITOR_VIEW_LEVEL_ACTIVE_ONLY && b.state.roof_mode == EDITOR_VIEW_ROOF_SHOWN,
        "and nothing comes in");
    EditorViewStateLink_SetGrouped(&b, 1);
    check(EditorViewState_Equal(&a.state, &b.state), "rejoining adopts the group's latest state");
}

/* The Minimap view leading (editor_minimap.h "WHO OWNS FOCUS"): a viewer
 * window's minimap writes focus through its link; the main window adopts it
 * through the relay, which is what moves its World camera; footprint and
 * follow cross the same way, and the main window's own camera write after
 * that is a change the viewer adopts in turn. */
static void
test_minimap_leads(void)
{
    struct EditorViewStateLink world;
    struct EditorViewStateLink viewer;
    struct EditorViewState next;
    int32_t echo[EDITOR_VIEW_STATE_VALUES];

    EditorViewStateLink_Init(&world, 11);
    EditorViewStateLink_Init(&viewer, 12);
    check(world.state.follow == 1, "follow is on by default");

    /* The World view writes focus and footprint from its camera. */
    next = world.state;
    next.focus_x = 3222;
    next.focus_z = 3218;
    next.footprint_x0 = 400;
    next.footprint_z0 = 399;
    next.footprint_x1 = 405;
    next.footprint_z1 = 404;
    EditorViewStateLink_Set(&world, &next);
    EditorViewStateLink_Tick(&world, (struct Editor*)&world, 10000);
    memcpy(echo, g_set_values, sizeof(echo));
    EditorViewStateLink_OnFact(&viewer, TORIRSMAPED_STATE_VIEW_STATE, echo, EDITOR_VIEW_STATE_VALUES);
    check(viewer.state.footprint_x0 == 400 && viewer.state.footprint_z1 == 404 && viewer.state.focus_x == 3222,
        "a viewer's minimap sees the World view's footprint and focus");

    /* The viewer's minimap: Follow off, then a click leads. */
    next = viewer.state;
    next.follow = 0;
    EditorViewStateLink_Set(&viewer, &next);
    next = viewer.state;
    next.focus_x = 3240;
    next.focus_z = 3200;
    check(EditorViewStateLink_Set(&viewer, &next), "the minimap's click is a change");
    g_sets = 0;
    check(EditorViewStateLink_Tick(&viewer, (struct Editor*)&viewer, 10000 + EDITOR_VIEW_STATE_FOCUS_MS)
              && g_sets == 1,
        "and goes out through the relay");
    memcpy(echo, g_set_values, sizeof(echo));
    check(EditorViewStateLink_OnFact(&world, TORIRSMAPED_STATE_VIEW_STATE, echo, EDITOR_VIEW_STATE_VALUES)
              && world.state.focus_x == 3240 && world.state.focus_z == 3200 && world.state.follow == 0,
        "the World's window adopts the led focus and Follow off");

    /* The World moved its camera there and writes its own reading: one tile
     * off is the World's to write, and the viewer adopts it. */
    next = world.state;
    next.focus_x = 3241;
    next.footprint_x0 = 402;
    EditorViewStateLink_Set(&world, &next);
    EditorViewStateLink_Tick(&world, (struct Editor*)&world, 20000);
    memcpy(echo, g_set_values, sizeof(echo));
    EditorViewStateLink_OnFact(&viewer, TORIRSMAPED_STATE_VIEW_STATE, echo, EDITOR_VIEW_STATE_VALUES);
    check(viewer.state.focus_x == 3241 && viewer.state.footprint_x0 == 402 && viewer.state.follow == 0,
        "the camera's own write comes back to the minimap, Follow still off");
}

/* ---- rasters ------------------------------------------------------------- */

enum
{
    MAP = 64,
};

static int g_flags[MAP * MAP];
static int g_settings[4][MAP * MAP];

static struct CollisionMap
scratch_map(void)
{
    struct CollisionMap cm;
    memset(&cm, 0, sizeof(cm));
    cm.flags = g_flags;
    cm.size_x = MAP;
    cm.size_z = MAP;
    return cm;
}

/** EditorCollTileFn over the scratch map: square 50,50 is the map, level 0. */
static int
tile_fn(
    void* user,
    int abs_x,
    int abs_z,
    int level,
    int* out_flags,
    int* out_settings)
{
    struct CollisionMap* cm = user;
    int const x = abs_x - 50 * 64;
    int const z = abs_z - 50 * 64;
    if( level != 0 || x < 0 || z < 0 || x >= MAP || z >= MAP )
        return 0;
    *out_flags = collision_map_tile(cm, x, z);
    *out_settings = g_settings[0][x * MAP + z];
    return 1;
}

static void
test_raster(void)
{
    static struct EditorCollRaster raster;
    struct CollisionMap cm = scratch_map();
    int direct[EDITOR_COLL_LAYER_COUNT] = { 0 };
    int const proj_walls = COLL_FLAG_WALL_NORTH_WEST_PROJ | COLL_FLAG_WALL_NORTH_PROJ | COLL_FLAG_WALL_NORTH_EAST_PROJ
                           | COLL_FLAG_WALL_EAST_PROJ | COLL_FLAG_WALL_SOUTH_EAST_PROJ | COLL_FLAG_WALL_SOUTH_PROJ
                           | COLL_FLAG_WALL_SOUTH_WEST_PROJ | COLL_FLAG_WALL_WEST_PROJ;
    int const sight = COLL_FLAG_SIGHT_BLOCKED_NORTH | COLL_FLAG_SIGHT_BLOCKED_EAST | COLL_FLAG_SIGHT_BLOCKED_SOUTH
                      | COLL_FLAG_SIGHT_BLOCKED_WEST;

    memset(g_flags, 0, sizeof(g_flags));
    memset(g_settings, 0, sizeof(g_settings));
    /* A building: a straight west wall that blocks projectiles, a north wall
     * that does not, an L corner, a tri corner; a 2x3 table turned a quarter;
     * a range-blocking pillar; floor from a Block setting; settings flags. */
    for( int z = 10; z < 20; z++ )
        collision_map_add_wall(&cm, 10, z, RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE, COLL_ANGLE_WEST, 1);
    for( int x = 10; x < 20; x++ )
        collision_map_add_wall(&cm, x, 19, RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE, COLL_ANGLE_NORTH, 0);
    collision_map_add_wall(&cm, 30, 30, RSCACHE_LOC_SHAPE_WALL_RECT_CORNER, COLL_ANGLE_EAST, 1);
    collision_map_add_wall(&cm, 34, 30, RSCACHE_LOC_SHAPE_WALL_TRI_CORNER, COLL_ANGLE_SOUTH, 0);
    collision_map_add_loc(&cm, 14, 14, 2, 3, COLL_ANGLE_NORTH, 0);
    collision_map_add_loc(&cm, 40, 40, 1, 1, COLL_ANGLE_WEST, 1);
    for( int x = 50; x < 60; x++ )
    {
        g_settings[0][x * MAP + 5] = RSCACHE_FLOFLAG_BLOCK;
        collision_map_add_floor(&cm, x, 5);
        g_settings[0][x * MAP + 6] = RSCACHE_FLOFLAG_REMOVE_ROOF | RSCACHE_FLOFLAG_VIS_BELOW;
    }

    for( int x = 0; x < MAP; x++ )
    {
        for( int z = 0; z < MAP; z++ )
        {
            int const f = collision_map_tile(&cm, x, z);
            direct[EDITOR_COLL_LAYER_WALK_WALLS] += (f & 0xFF) != 0;
            direct[EDITOR_COLL_LAYER_WALK_LOCS] += (f & COLL_FLAG_LOC) != 0;
            direct[EDITOR_COLL_LAYER_WALK_FLOOR] += (f & COLL_FLAG_FLOOR_BLOCKED) != 0;
            direct[EDITOR_COLL_LAYER_PROJ_WALLS] += (f & proj_walls) != 0;
            direct[EDITOR_COLL_LAYER_PROJ_LOCS] += (f & COLL_FLAG_LOC_PROJ_BLOCKER) != 0;
            direct[EDITOR_COLL_LAYER_SIGHT] += (f & sight) != 0;
            direct[EDITOR_COLL_LAYER_TILE_FLAGS] += (g_settings[0][x * MAP + z] & 0xF) != 0;
        }
    }
    EditorCollRaster_Build(&raster, 50, 50, 0, tile_fn, &cm);
    check(raster.loaded == MAP * MAP, "every tile of the square read");
    for( int l = 0; l < EDITOR_COLL_LAYER_COUNT; l++ )
    {
        char what[96];
        snprintf(what, sizeof(what), "layer %s: raster %d == direct %d", EditorColl_LayerName((enum EditorCollLayer)l),
            raster.counts[l], direct[l]);
        check(raster.counts[l] == direct[l], what);
    }
    check(direct[EDITOR_COLL_LAYER_WALK_LOCS] == 7 && direct[EDITOR_COLL_LAYER_PROJ_LOCS] == 1,
        "the table is 3x2 turned, the pillar 1x1 (the stamps this test makes)");
    /* The west wall's two faces: its own tile and the neighbour across. */
    check((raster.cells[10 * 64 + 12] & COLL_FLAG_WALL_WEST) && (raster.cells[9 * 64 + 12] & COLL_FLAG_WALL_EAST),
        "a west wall: WALL_WEST on its tile, WALL_EAST on the one west of it");
    check(((raster.cells[10 * 64 + 12] & EDITOR_COLL_CELL_PROJ_WALLS) >> EDITOR_COLL_CELL_PROJ_WALLS_SHIFT)
              == COLL_FLAG_WALL_WEST,
        "its projectile bit, in the walk layout");
    check((raster.cells[10 * 64 + 12] & EDITOR_COLL_CELL_SIGHT_W) && !(raster.cells[10 * 64 + 12] & EDITOR_COLL_CELL_SIGHT_N),
        "block view reads it through SIGHT_BLOCKED_WEST only");
    check((raster.cells[12 * 64 + 19] & COLL_FLAG_WALL_NORTH) && !(raster.cells[12 * 64 + 19] & EDITOR_COLL_CELL_PROJ_WALLS),
        "a wall without blockrange blocks walking, not projectiles");
    check((raster.cells[40 * 64 + 40] & EDITOR_COLL_CELL_SIGHT) == EDITOR_COLL_CELL_SIGHT,
        "a projectile-blocking loc blocks sight from every side");
    check(((raster.cells[55 * 64 + 6] & EDITOR_COLL_CELL_SETTINGS) >> EDITOR_COLL_CELL_SETTINGS_SHIFT)
              == (RSCACHE_FLOFLAG_REMOVE_ROOF | RSCACHE_FLOFLAG_VIS_BELOW),
        "tile settings ride in the cell");

    {
        struct EditorCollCache* cache = EditorCollCache_Process();
        uint32_t builds;
        EditorCollCache_Init(cache);
        (void)EditorCollCache_Get(cache, 50, 50, 0, tile_fn, &cm);
        builds = cache->builds;
        (void)EditorCollCache_Get(cache, 50, 50, 0, tile_fn, &cm);
        check(cache->builds == builds, "a clean raster is not rebuilt");
        EditorCollCache_MarkSquare(cache, 51, 49);
        (void)EditorCollCache_Get(cache, 50, 50, 0, tile_fn, &cm);
        check(cache->builds == builds + 1, "an edit in a neighbouring square rebuilds it (walls reach across)");
        EditorCollCache_MarkSquare(cache, 52, 50);
        (void)EditorCollCache_Get(cache, 50, 50, 0, tile_fn, &cm);
        check(cache->builds == builds + 1, "one two squares away does not");
    }
}

/* ---- the inspector ------------------------------------------------------- */

static struct EditorCollLocIn
loc_at(
    int id,
    int shape,
    int rotation,
    int level,
    int x,
    int z,
    int sx,
    int sz,
    int walk,
    int range,
    int active)
{
    struct EditorCollLocIn l;
    memset(&l, 0, sizeof(l));
    l.loc_id = id;
    l.shape = shape;
    l.rotation = rotation;
    l.cache_level = level;
    l.x = x;
    l.z = z;
    l.size_x = sx;
    l.size_z = sz;
    l.blockwalk = walk;
    l.blockrange = range;
    l.active = active;
    l.breakroutefinding = -1;
    snprintf(l.name, sizeof(l.name), "loc%d", id);
    return l;
}

static void
test_inspect(void)
{
    struct EditorCollInspect out;
    struct EditorCollLocIn locs[6];
    int const open[4] = { 0, 0, 0, 0 };
    int const bridge[4] = { 0, RSCACHE_FLOFLAG_LINK_BELOW | RSCACHE_FLOFLAG_BLOCK, 0, 0 };

    locs[0] = loc_at(1276, RSCACHE_LOC_SHAPE_SCENERY, 0, 0, 3200, 3200, 2, 2, 1, 1, 1); /* a tree */
    locs[1] = loc_at(1, RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE, COLL_ANGLE_WEST, 0, 3210, 3200, 1, 1, 1, 0, 0);
    locs[2] = loc_at(2, RSCACHE_LOC_SHAPE_FLOOR_DECORATION, 0, 0, 3201, 3201, 1, 1, 1, 0, 0); /* inactive */
    locs[3] = loc_at(3, RSCACHE_LOC_SHAPE_SCENERY, 0, 0, 3190, 3190, 1, 1, 1, 0, 1);         /* far away */
    EditorColl_Inspect(3201, 3201, 0, open, -1, locs, 4, &out);
    check(out.contributor_count == 1 && out.contributors[0].loc.loc_id == 1276
              && out.contributors[0].bits == (COLL_FLAG_LOC | COLL_FLAG_LOC_PROJ_BLOCKER),
        "a 2x2 tree explains its far corner: LOC | LOC_PROJ_BLOCKER");
    EditorColl_Inspect(3209, 3200, 0, open, -1, locs, 4, &out);
    check(out.contributor_count == 1 && out.contributors[0].loc.loc_id == 1
              && out.contributors[0].bits == COLL_FLAG_WALL_EAST,
        "a west wall explains the tile west of it: WALL_EAST");
    EditorColl_Inspect(3205, 3205, 0, open, -1, locs, 4, &out);
    check(out.contributor_count == 0 && out.explained == 0 && out.cache_level == 0, "an open tile: nothing");

    /* A bridge column: the deck (cache 1) is drawn and collides on 0; what
     * cache 0 holds collides nowhere. */
    locs[0] = loc_at(10, RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE, COLL_ANGLE_NORTH, 1, 3220, 3220, 1, 1, 1, 1, 0);
    locs[0].link_below = 1;
    locs[1] = loc_at(11, RSCACHE_LOC_SHAPE_SCENERY, 0, 0, 3220, 3220, 1, 1, 1, 0, 1);
    locs[1].link_below = 1;
    EditorColl_Inspect(3220, 3220, 0, bridge, -1, locs, 2, &out);
    check(out.link_below && out.cache_level == 1 && out.drawn_level[1] == 0 && out.collision_level[1] == 0
              && out.collision_level[0] == -1,
        "a bridge tile: cache 1 is drawn and collides on 0, cache 0 collides nowhere");
    check(out.contributor_count == 1 && out.contributors[0].loc.loc_id == 10 && out.contributors[0].collision_level == 0,
        "the deck's railing stamps level 0; the loc under the bridge stamps nothing");
    check(out.terrain_block_levels == 0x2 && (out.explained & COLL_FLAG_FLOOR),
        "the deck's Block setting lands on level 0");
    EditorColl_Inspect(3220, 3220, 1, bridge, -1, locs, 2, &out);
    check(out.contributor_count == 0 && out.terrain_block_levels == 0, "and nothing of it on level 1");

    /* Every set bit is attributed or shown. A plain wall tile: the world's
     * word is exactly the wall's, nothing left over. */
    locs[0] = loc_at(1, RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE, COLL_ANGLE_WEST, 0, 3210, 3200, 1, 1, 1, 0, 0);
    EditorColl_Inspect(3209, 3200, 0, open, COLL_FLAG_WALL_EAST, locs, 1, &out);
    check(out.unexplained == 0 && out.explained == COLL_FLAG_WALL_EAST, "a wall tile: every bit explained");
    /* A var-driven (multiloc) loc: the shell record says blockwalk 0, the
     * child its vars pick says 1, and the world stamps the child. Read as
     * the shell (what the inspector did), the LOC bits are unexplained --
     * Lumbridge castle's 28 tiles; read as the child (what the App now
     * hands it, resolved_id the child), they are the loc's. */
    locs[0] = loc_at(7000, RSCACHE_LOC_SHAPE_SCENERY, 0, 0, 3230, 3230, 1, 1, 0, 0, 1);
    EditorColl_Inspect(3230, 3230, 0, open, COLL_FLAG_LOC | COLL_FLAG_LOC_PROJ_BLOCKER, locs, 1, &out);
    check(out.contributor_count == 0 && out.unexplained == (COLL_FLAG_LOC | COLL_FLAG_LOC_PROJ_BLOCKER),
        "read as its shell, the multiloc's bits are listed as unexplained, not dropped");
    locs[0].resolved_id = 7001;
    locs[0].blockwalk = 1;
    locs[0].blockrange = 1;
    EditorColl_Inspect(3230, 3230, 0, open, COLL_FLAG_LOC | COLL_FLAG_LOC_PROJ_BLOCKER, locs, 1, &out);
    check(out.contributor_count == 1 && out.contributors[0].loc.resolved_id == 7001 && out.unexplained == 0,
        "read as its resolved child, the multiloc explains them");
}

/* The World view's right-click link rows per selection kind
 * (game/rs_minimenu_build.h RS_Minimenu_MapeditLinks), in menu order. */
static void
test_link_rows(void)
{
    static const struct
    {
        int kind;
        const char* want;
    } k_cases[] = {
        { UI_MINIMENU_PICK_SCENERY, "Open trigger|Add trigger|Open config|Debug this (needs the debugger link)|" },
        { UI_MINIMENU_PICK_NPC,
            "Open trigger|Add trigger|Open config|Open spawn row|Debug this (needs the debugger link)|" },
        { UI_MINIMENU_PICK_OBJ,
            "Open trigger|Add trigger|Open config|Open spawn row|Debug this (needs the debugger link)|" },
        { UI_MINIMENU_PICK_TERRAIN, "Open trigger|Add trigger|What is here|Debug this (needs the debugger link)|" },
    };

    for( size_t c = 0; c < sizeof(k_cases) / sizeof(k_cases[0]); c++ )
    {
        int links[RS_MAPEDIT_LINK_COUNT];
        int const n = RS_Minimenu_MapeditLinks(k_cases[c].kind, links);
        char got[256] = "";
        char what[400];
        for( int i = 0; i < n; i++ )
        {
            strncat(got, RS_Minimenu_MapeditLinkLabel(links[i]), sizeof(got) - strlen(got) - 1);
            strncat(got, "|", sizeof(got) - strlen(got) - 1);
        }
        snprintf(what, sizeof(what), "link rows for pick kind %d: %s", k_cases[c].kind, got);
        check(strcmp(got, k_cases[c].want) == 0, what);
    }
    /* Every row but Debug this runs a Links hotkey action, in the order
     * app_mapeditor_app.c maps them. */
    check(RS_MAPEDIT_LINK_OPEN_TRIGGER == 0 && RS_MAPEDIT_LINK_WHAT_IS_HERE == 4 && RS_MAPEDIT_LINK_DEBUG_THIS == 5,
        "the link rows keep the Links hotkey actions' order");
}

int
main(void)
{
    test_wire();
    test_masks();
    test_link();
    test_minimap_leads();
    test_raster();
    test_inspect();
    test_link_rows();
    printf("editor_view_state_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
