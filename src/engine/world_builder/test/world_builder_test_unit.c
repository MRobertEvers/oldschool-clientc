#include "painters/test/painters_test_planes.h"
#include "test_harness.h"

#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/torirs_map_from_rscache.h"
#include "world/map/heightmap.h"
#include "render/minimap_bake.h"
#include "mem/torirs_mem.h"
#include "engine/world_builder/world_builder.h"
#include "features/features.h"
#include "world/map/collision_map.h"
#include "painters/painters.h"
#include "varp/varp_manager.h"
#include "world/entity_pool.h"
#include "world/world.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rscache.h>
#include <toridraw.h>
#include <toridraw_element_id.h>
#include <toridraw_scene.h>

void
test_painters_smoke(void)
{
    struct Painter* painter = painter_new(32, 32, 4, PAINTER_NEW_CTX_BUCKET);
    painters_test_bind_planes(painter, 32);
    TEST_ASSERT(painter != NULL, "painter_new");
    if( !painter )
        return;

    /* A couple of scenery elements and a wall around the center of the grid. */
    painter_add_normal_scenery(painter, 16, 16, 0, 1, 1, 1, 0);
    painter_add_normal_scenery(painter, 15, 16, 0, 2, 1, 1, 0);
    painter_add_normal_scenery(painter, 17, 15, 0, 3, 2, 1, 0);
    painter_add_wall(painter, 16, 15, 0, 4, WALL_A, WALL_SIDE_NORTH);

    painter_mark_static_count(painter);

    painter_set_level_mask(painter, 0xF);
    painter_set_camera_angles(painter, 128, 0);

    struct PaintersBuffer* buffer = painter_buffer_new();
    TEST_ASSERT(buffer != NULL, "painter_buffer_new");

    painter_paint_bucket(painter, buffer, 16, 16, 0);
    TEST_ASSERT(buffer->command_count > 0, "painter_paint_bucket emitted commands");

    painter_buffer_free(buffer);
    painter_free(painter);
}

/* Index of the first PNTR_CMD_ELEMENT command carrying `entity`, or -1. */
static int
command_index_of_entity(
    const struct PaintersBuffer* buffer,
    int entity)
{
    for( int i = 0; i < buffer->command_count; i++ )
    {
        const struct PaintersElementCommand* cmd = &buffer->commands[i];
        if( cmd->_bf_kind == PNTR_CMD_ELEMENT && painter_command_element_id(cmd) == entity )
            return i;
    }
    return -1;
}

/*
 * Locs sharing a tile must draw in the order they were added -- the reference client walks the
 * tile's loc array 0..count-1, and the map file's loc order is what decides which loc sits on top.
 * Regression guard for the prepend-linked-list scenery chain, which reversed this.
 */
void
test_painters_tile_order(void)
{
    struct Painter* painter = painter_new(32, 32, 4, PAINTER_NEW_CTX_BUCKET);
    painters_test_bind_planes(painter, 32);
    TEST_ASSERT(painter != NULL, "painter_new (tile order)");
    if( !painter )
        return;

    /* Three 1x1 statics on the same tile, added in ascending entity order. */
    painter_add_normal_scenery(painter, 16, 16, 0, 101, 1, 1, 0);
    painter_add_normal_scenery(painter, 16, 16, 0, 102, 1, 1, 0);
    painter_add_normal_scenery(painter, 16, 16, 0, 103, 1, 1, 0);

    painter_mark_static_count(painter);

    painter_set_level_mask(painter, 0xF);
    painter_set_camera_angles(painter, 128, 0);

    struct PaintersBuffer* buffer = painter_buffer_new();
    TEST_ASSERT(buffer != NULL, "painter_buffer_new (tile order)");
    if( !buffer )
    {
        painter_free(painter);
        return;
    }

    painter_paint_bucket(painter, buffer, 16, 16, 0);

    int i101 = command_index_of_entity(buffer, 101);
    int i102 = command_index_of_entity(buffer, 102);
    int i103 = command_index_of_entity(buffer, 103);

    TEST_ASSERT(i101 >= 0 && i102 >= 0 && i103 >= 0, "all same-tile statics emitted");
    TEST_ASSERT(i101 < i102 && i102 < i103, "same-tile statics draw in add order");

    /* Dynamics (players/npcs) re-register every cycle after painter_reset_to_static; they must
     * land after the tile's statics, not in front of them. */
    painter_reset_to_static(painter);
    painter_add_normal_scenery(painter, 16, 16, 0, 900, 1, 1, 0);
    painter_paint_bucket(painter, buffer, 16, 16, 0);

    int i900 = command_index_of_entity(buffer, 900);
    i103 = command_index_of_entity(buffer, 103);
    TEST_ASSERT(i900 >= 0 && i103 >= 0, "dynamic and static both emitted");
    TEST_ASSERT(i103 < i900, "dynamic scenery draws after the tile's statics");

    painter_buffer_free(buffer);
    painter_free(painter);
}

/* Bridge minimap fix: a LinkBelow column's baked minimap tiles are shifted down
 * a plane (World.pushDown mirror) so the deck at cache level 1 lands on paint
 * level 0. Assert the exact plane remap the painter uses: 0←1, 1←2, 2←3, 3←old0. */
void
test_minimap_push_down(void)
{
    struct Minimap* mm = minimap_new(4, 4);
    TEST_ASSERT(mm != NULL, "minimap_new (push down)");
    if( !mm )
        return;

    const int sx = 1, sz = 2;
    /* Tag each level with a distinct background colour so we can track it. */
    const uint32_t c0 = 0xFF000010u, c1 = 0xFF000011u, c2 = 0xFF000012u, c3 = 0xFF000013u;
    minimap_set_tile_color(mm, sx, sz, 0, c0, MINIMAP_BACKGROUND);
    minimap_set_tile_color(mm, sx, sz, 1, c1, MINIMAP_BACKGROUND);
    minimap_set_tile_color(mm, sx, sz, 2, c2, MINIMAP_BACKGROUND);
    minimap_set_tile_color(mm, sx, sz, 3, c3, MINIMAP_BACKGROUND);
    /* A neighbouring column must be untouched by the shift. */
    minimap_set_tile_color(mm, sx + 1, sz, 0, 0xFF00FF00u, MINIMAP_BACKGROUND);

    minimap_push_down_tiles(mm, sx, sz);

    TEST_ASSERT(
        (uint32_t)minimap_tile_rgb(mm, sx, sz, 0, MINIMAP_BACKGROUND) == c1,
        "push down: level 0 takes former deck (cache level 1)");
    TEST_ASSERT(
        (uint32_t)minimap_tile_rgb(mm, sx, sz, 1, MINIMAP_BACKGROUND) == c2,
        "push down: level 1 takes former cache level 2");
    TEST_ASSERT(
        (uint32_t)minimap_tile_rgb(mm, sx, sz, 2, MINIMAP_BACKGROUND) == c3,
        "push down: level 2 takes former cache level 3");
    TEST_ASSERT(
        (uint32_t)minimap_tile_rgb(mm, sx, sz, 3, MINIMAP_BACKGROUND) == c0,
        "push down: former underpass (cache level 0) wraps to top plane");
    TEST_ASSERT(
        (uint32_t)minimap_tile_rgb(mm, sx + 1, sz, 0, MINIMAP_BACKGROUND) == 0xFF00FF00u,
        "push down: neighbouring column untouched");

    minimap_free(mm);
}

/* Port Sarim's piers: the deck states no floor of its own (level 1 is the
 * 0xFF00FF hole flo, the planks are locs), so the plain shift moves an empty
 * tile onto the paint level and the sea underneath wraps out of sight — every
 * pier baked as a black hole. The displaced colour is kept instead, the way the
 * reference hangs it off the new square as `linkedSquare`. */
void
test_minimap_push_down_colourless_deck(void)
{
    struct Minimap* mm = minimap_new(4, 4);
    TEST_ASSERT(mm != NULL, "minimap_new (colourless deck)");
    if( !mm )
        return;

    const int sx = 1, sz = 2;
    const uint32_t water = 0xFF687DAAu;

    /* Level 0 is the sea; level 1 (the deck) states nothing at all. */
    minimap_set_tile_color(mm, sx, sz, 0, water, MINIMAP_FOREGROUND);
    minimap_set_tile_shape(mm, sx, sz, 0, MINIMAP_TILE_SHAPE_DIAGONAL, 0);
    /* The railing wall the deck does carry must still come down with it. */
    minimap_add_tile_wall(mm, sx, sz, 1, MINIMAP_WALL_NORTH);

    minimap_push_down_tiles(mm, sx, sz);

    TEST_ASSERT(
        (uint32_t)minimap_tile_rgb(mm, sx, sz, 0, MINIMAP_FOREGROUND) == water,
        "colourless deck: paint level keeps the underpass colour");
    TEST_ASSERT(
        minimap_tile_shape(mm, sx, sz, 0) == MINIMAP_TILE_SHAPE_DIAGONAL,
        "colourless deck: the kept colour keeps its shape");
    TEST_ASSERT(
        (minimap_tile_wall(mm, sx, sz, 0) & MINIMAP_WALL_NORTH) != 0,
        "colourless deck: the deck's own wall still shifted down");

    minimap_free(mm);
}

/* A rect-corner wall (shape 3) is one pixel in its tile's corner (rev239
 * drawObject: rotation 0 NW, 1 NE, 2 SE, 3 SW). Without it every corner where
 * two straight walls meet baked open. A door corner draws the same pixel red. */
void
test_minimap_wall_corner_pixel(void)
{
    struct Minimap* mm = minimap_new(4, 4);
    TEST_ASSERT(mm != NULL, "minimap_new (corner pixel)");
    if( !mm )
        return;

    const int sx = 1, sz = 2;
    minimap_add_tile_wall(mm, sx, sz, 0, MINIMAP_WALL_CORNER_NORTHEAST);
    minimap_add_tile_wall(mm, sx, sz, 0, MINIMAP_DOOR_CORNER_SOUTHWEST);

    int pw = 0, ph = 0;
    uint32_t* px = minimap_bake_argb(mm, 0, NULL, &pw, &ph);
    TEST_ASSERT(px != NULL, "corner pixel: bake");
    if( px )
    {
        int x = sx * 4;
        int y = (4 - sz) * 4;
        TEST_ASSERT(px[y * pw + x + 3] == 0xFFFFFFFFu, "corner pixel: NE corner white");
        TEST_ASSERT(px[(y + 3) * pw + x] == 0xFFEE0000u, "corner pixel: SW door corner red");
        TEST_ASSERT(px[y * pw + x] == 0xFF000000u, "corner pixel: NW corner untouched");
        TEST_ASSERT(px[(y + 3) * pw + x + 3] == 0xFF000000u, "corner pixel: SE corner untouched");
        TEST_ASSERT(px[y * pw + x + 2] == 0xFF000000u, "corner pixel: no north line");
        free(px);
    }

    minimap_free(mm);
}

/* The level above shows through wherever its floor is VisBelow, and its 4x4
 * ground fill must go down before this level's walls (reference
 * minimapBuildBuffer: every render2DGround, then every drawDetail). Baked tile
 * by tile, the overhang's fill erased the wall under it — ToB Maiden's L-wall
 * corners at the corridor junctions. */
void
test_minimap_vis_below_keeps_walls(void)
{
    struct Minimap* mm = minimap_new(4, 4);
    const int sx = 1, sz = 2;
    const uint32_t grey = 0xFF333333u;
    uint8_t flags[4 * 4 * MINIMAP_LEVELS] = { 0 };

    minimap_add_tile_wall(mm, sx, sz, 0, MINIMAP_WALL_WEST | MINIMAP_WALL_NORTH);
    minimap_set_tile_color(mm, sx, sz, 1, grey, MINIMAP_BACKGROUND);
    flags[sx + sz * 4 + 1 * 16] = MINIMAP_FLAG_VIS_BELOW;

    int pw = 0, ph = 0;
    uint32_t* px = minimap_bake_argb(mm, 0, flags, &pw, &ph);
    int x = sx * 4;
    int y = (4 - sz) * 4;
    TEST_ASSERT(px[y * pw + x + 2] == 0xFFFFFFFFu, "vis below: north line survives the overhang");
    TEST_ASSERT(px[(y + 2) * pw + x] == 0xFFFFFFFFu, "vis below: west line survives the overhang");
    TEST_ASSERT(px[(y + 2) * pw + x + 2] == grey, "vis below: overhang ground drawn");
    free(px);

    minimap_free(mm);
}

/* A door opening redraws its tile alone (minimap_bake_redraw_tile): the
 * map it leaves must be the map a full bake of the changed tiles draws, the
 * VisBelow layer above included, and no neighbour may move. */
void
test_minimap_redraw_tile_matches_bake(void)
{
    struct Minimap* mm = minimap_new(6, 6);
    uint8_t flags[6 * 6 * MINIMAP_LEVELS] = { 0 };
    int pw = 0, ph = 0, pw2 = 0, ph2 = 0;
    uint32_t* before;
    uint32_t* after;

    for( int x = 0; x < 6; x++ )
        for( int z = 0; z < 6; z++ )
        {
            minimap_set_tile_color(mm, x, z, 0, 0x206020u + (uint32_t)(x * 8 + z), MINIMAP_BACKGROUND);
            if( (x + z) % 3 == 0 )
            {
                minimap_set_tile_color(mm, x, z, 0, 0x808080u, MINIMAP_FOREGROUND);
                minimap_set_tile_shape(mm, x, z, 0, 3, (x + z) & 3);
            }
        }
    minimap_add_tile_wall(mm, 2, 3, 0, MINIMAP_WALL_NORTH | MINIMAP_WALL_WEST);
    minimap_add_tile_wall(mm, 3, 3, 0, MINIMAP_DOOR_NORTH);
    minimap_set_tile_color(mm, 3, 2, 1, 0x333333u, MINIMAP_BACKGROUND);
    minimap_add_tile_wall(mm, 3, 2, 1, MINIMAP_WALL_EAST);
    flags[3 + 2 * 6 + 1 * 36] = MINIMAP_FLAG_VIS_BELOW;

    before = minimap_bake_argb(mm, 0, flags, &pw, &ph);
    minimap_dirty_clear(mm);
    TEST_ASSERT(minimap_dirty_count(mm) == 0, "redraw tile: a bake leaves nothing outstanding");

    /* The door opens: its line leaves the north edge for the west one, and
     * the overhang's own wall goes. */
    minimap_del_tile_wall(mm, 3, 3, 0, MINIMAP_DOOR_NORTH);
    minimap_add_tile_wall(mm, 3, 3, 0, MINIMAP_DOOR_WEST);
    minimap_del_tile_wall(mm, 3, 2, 1, MINIMAP_WALL_EAST);
    TEST_ASSERT(minimap_dirty_count(mm) == 2, "redraw tile: two columns changed");
    for( int i = 0; i < mm->dirty_count; i++ )
        minimap_bake_redraw_tile(mm, before, pw, ph, 0, flags, mm->dirty_x[i], mm->dirty_z[i]);

    after = minimap_bake_argb(mm, 0, flags, &pw2, &ph2);
    TEST_ASSERT(pw == pw2 && ph == ph2, "redraw tile: same size");
    TEST_ASSERT(
        memcmp(before, after, (size_t)pw * (size_t)ph * sizeof(uint32_t)) == 0,
        "redraw tile: the redrawn map is the full bake's");
    free(before);
    free(after);

    /* A build changes far more than a runtime change: the list overflows and
     * says "bake". */
    for( int x = 0; x < 6; x++ )
        for( int z = 0; z < 6; z++ )
            minimap_add_tile_wall(mm, x, z, 2, MINIMAP_WALL_SOUTH);
    TEST_ASSERT(minimap_dirty_count(mm) < 0, "redraw tile: past the list a full bake is asked for");
    minimap_free(mm);
}

/*
 * An empty in-memory provider that states a cache identity. End's mapfunction
 * spread asks the profile (dat1 or dat2 numbering) whether or not any icon
 * exists, and CacheProvider_Profile asserts the identity is stated -- an
 * unstated one aborted these tests whenever they ran with asserts on (OPT=0).
 */
static struct CacheProvider*
unit_test_provider(struct Dat2BuildCache* bc)
{
    struct CacheProvider* provider = dat2_buildcache_as_provider(bc);
    struct RSCache profile;
    int found;

    assert(provider);
    found = RSCache_ProfileByName("osrs239", &profile);
    assert(found);
    (void)found;
    CacheProvider_SetProfile(provider, &profile);
    return provider;
}

/* A square whose first `levels` levels author height `h` on every tile (the
 * rest absent). Level 0 then resolves to -h*8, each level above it h*8 lower. */
static struct ToriRS_MapTerrain*
unit_flat_terrain(
    int map_x,
    int map_z,
    int levels,
    int h)
{
    struct ToriRS_MapTerrain* terrain = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*terrain));
    struct ToriRS_MapTile* plane =
        ToriMem_Calloc(ToriMem_Assets(), TORIRS_MAP_TERRAIN_X * TORIRS_MAP_TERRAIN_Z, sizeof(*plane));

    assert(terrain);
    assert(plane);
    terrain->map_x = map_x;
    terrain->map_z = map_z;
    for( int i = 0; i < TORIRS_MAP_TERRAIN_X * TORIRS_MAP_TERRAIN_Z; i++ )
    {
        plane[i].flags = TORIRS_MAP_TILE_AUTHORED_HEIGHT;
        plane[i].authored_height = (uint8_t)h;
    }
    for( int level = 0; level < levels; level++ )
        ToriRS_MapTerrainSetLevel(terrain, level, plane);
    ToriMem_Free(ToriMem_Assets(), plane);
    return terrain;
}

void
test_builder_lifecycle(void)
{
    ToriDraw_Init();

    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    TEST_ASSERT(scene != NULL, "ToriDraw_SceneNew");

    struct World* world = World_New();
    TEST_ASSERT(world != NULL, "World_New");

    struct VarPManager varp;
    VarPManager_Init(&varp);

    /* Empty in-memory provider (no disk backing). */
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider = unit_test_provider(bc);
    TEST_ASSERT(provider != NULL, "dat2_buildcache_as_provider");

    struct WorldBuilder* builder = WorldBuilder_New(world, provider, scene, &varp);
    TEST_ASSERT(builder != NULL, "WorldBuilder_New");

    WorldBuilder_RebuildCenterzoneBegin(builder, 50, 50, 104);
    TEST_ASSERT(builder->paint->painter != NULL, "RebuildCenterzoneBegin allocated painter");
    TEST_ASSERT(world->heightmap != NULL, "RebuildCenterzoneBegin allocated heightmap");
    TEST_ASSERT(world->_scene_size == 104, "scene size set to 104");

    /* No maps loaded: End builds an (empty) terrain pass without touching ChunkTerrain,
     * which would assert on missing map data. */
    WorldBuilder_RebuildCenterzoneEnd(builder);

    WorldBuilder_Free(builder);
    World_Free(world);
    /* ToriDraw_SceneFree pulls in ToriDraw_FontFree, which is not part of the current
     * toridraw build; the scene is reclaimed at process exit. */
    VarPManager_Free(&varp);
    dat2_buildcache_free(bc);
}

/*
 * A ground decoration (shape 22) that blocks walking (interact type 1, config
 * opcode 27) but is NOT active: the CoX wall tops (raids_wall_top_*, active=0),
 * the wilderness ditch's ground pieces, the fairy rings' mushrooms. The Old
 * School client stamps the floor-decoration bit on interact type 1 alone (deob
 * class85.method6698: `if (field2179 == 1) collision.method5102(x, z)`); the
 * 2004 one also asks for active (ClientBuild.java 307/508). The era table says
 * which (ToriRS_FeatureTable::ground_decor_blocks_inactive), and the server's
 * apply_loc_collision reads the same field (test-collision-ground-decor).
 */
void
test_ground_decor_blocks_per_era(void)
{
    enum
    {
        LOC_INACTIVE = 4242,
        LOC_ACTIVE = 4243,
        LOC_PLAIN = 4244,
    };
    ToriDraw_Init();

    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    struct World* world = World_New();
    struct VarPManager varp;
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider;
    struct WorldBuilder* builder;
    struct CollisionMap* maps[COLLISION_LEVELS];
    int const ids[3] = { LOC_INACTIVE, LOC_ACTIVE, LOC_PLAIN };

    VarPManager_Init(&varp);
    provider = unit_test_provider(bc);
    for( int i = 0; i < 3; i++ )
    {
        /* The provider owns it and frees it as the loader's own. */
        struct ToriRS_Location* loc = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*loc));

        assert(loc);
        loc->id = ids[i];
        loc->size_x = 1;
        loc->size_z = 1;
        loc->seq_id = -1;
        /* raids_wall_top_plane: blockwalk=1 (opcode 27), active=0; the active
         * twin; and a decoration with the default interact type 2, which no
         * era stamps for shape 22. */
        loc->blocks_walk = ids[i] == LOC_PLAIN ? 2 : 1;
        loc->blocks_projectiles = 1;
        loc->is_interactive = ids[i] == LOC_ACTIVE;
        CacheProvider_LocationAdd(provider, ids[i], loc);
    }
    builder = WorldBuilder_New(world, provider, scene, &varp);
    WorldBuilder_RebuildCenterzoneBegin(builder, 50, 50, 104);
    WorldBuilder_RebuildCenterzoneEnd(builder);
    for( int level = 0; level < COLLISION_LEVELS; level++ )
        maps[level] = collision_map_new(ToriMem_Scene(), 104, 104);

    for( int era = 0; era < 2; era++ )
    {
        /* 0: the 2004 / osrs1 rule; 1: Old School's. */
        builder->ground_decor_blocks_inactive = era;
        for( int level = 0; level < COLLISION_LEVELS; level++ )
            collision_map_reset(maps[level]);
        for( int i = 0; i < 3; i++ )
            WorldBuilder_LocChangeCollisionInto(builder, maps, 40 + i, 40, 0, ids[i],
                                                RSCACHE_LOC_SHAPE_FLOOR_DECORATION, 0);

        int inactive = (maps[0]->flags[collision_map_index_at(maps[0], 40, 40)] & COLL_FLAG_FLOOR) != 0;
        int active = (maps[0]->flags[collision_map_index_at(maps[0], 41, 40)] & COLL_FLAG_FLOOR) != 0;
        int plain = (maps[0]->flags[collision_map_index_at(maps[0], 42, 40)] & COLL_FLAG_FLOOR) != 0;

        TEST_ASSERT(active, "an active blockwalk ground decoration blocks in every era");
        TEST_ASSERT(!plain, "a ground decoration of interact type 2 blocks in no era");
        if( era )
            TEST_ASSERT(inactive, "Old School: an INACTIVE blockwalk ground decoration blocks");
        else
            TEST_ASSERT(!inactive, "2004 / osrs1: an inactive ground decoration does not block");
    }
    TEST_ASSERT(ToriRS_Features_OSRS()->ground_decor_blocks_inactive == 1,
                "the osrs era table states the Old School rule");
    TEST_ASSERT(ToriRS_Features_OSRS1()->ground_decor_blocks_inactive == 0,
                "the osrs1 era table keeps the launch build's rule");
    TEST_ASSERT(ToriRS_Features_LostCity()->ground_decor_blocks_inactive == 0,
                "the lostcity era table keeps the 2004 rule");

    for( int level = 0; level < COLLISION_LEVELS; level++ )
        collision_map_free(maps[level]);
    WorldBuilder_Free(builder);
    World_Free(world);
    VarPManager_Free(&varp);
    dat2_buildcache_free(bc);
}

/*
 * A map square with no terrain file (deob rl4.java, `field5926[i] == null &&
 * field5930 < 800` -> method11046(x, z, 64, 64)): the ground beside it runs
 * level to its border instead of sloping down to 0. Squares 5 and 7 here are
 * flat at -400 and square 6 between them has nothing; the scene (zone 50,50)
 * puts square 6 at scene x 32..96.
 */
void
test_missing_square_edges_continue_the_ground(void)
{
    ToriDraw_Init();

    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    struct World* world = World_New();
    struct VarPManager varp;
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider;
    struct WorldBuilder* builder;

    VarPManager_Init(&varp);
    provider = unit_test_provider(bc);
    /* Level 0 authored flat at -400; nothing above (-640 there, unauthored). */
    for( int mapx = 5; mapx <= 7; mapx += 2 )
    {
        for( int mapz = 5; mapz <= 7; mapz++ )
            CacheProvider_MapTerrainAdd(
                provider, CacheProvider_MapId(mapx, mapz), unit_flat_terrain(mapx, mapz, 1, 50));
    }
    builder = WorldBuilder_New(world, provider, scene, &varp);
    WorldBuilder_RebuildCenterzone(builder, 50, 50, 104);

    TEST_ASSERT(heightmap_get(world->heightmap, 31, 40, 0) == -400, "square 5's last corner is its own");
    TEST_ASSERT(heightmap_get(world->heightmap, 32, 40, 0) == -400,
        "the missing square's west border continues square 5 (was 0)");
    TEST_ASSERT(heightmap_get(world->heightmap, 96, 40, 0) == -400, "its east border continues square 7");
    TEST_ASSERT(heightmap_get(world->heightmap, 60, 40, 0) == 0, "its inside stays 0");

    WorldBuilder_Free(builder);
    World_Free(world);
    VarPManager_Free(&varp);
    dat2_buildcache_free(bc);
}

/*
 * An instance zone the REBUILD_REGION leaves empty (deob rl4.method11033 per
 * zone, then method11046 over the level-0 ones): the copied ground beside it
 * runs level to its border, in the blocking build (replays) and the stepped one
 * (the live client's background job) alike. Zones x 0..6 copy a square flat at
 * authored height 50 (-400); zones x 7..12 are empty.
 */
static int
instance_void_border_height(
    int stepped,
    int vertex_x)
{
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    struct World* world = World_New();
    struct VarPManager varp;
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider;
    struct WorldBuilder* builder;
    struct ToriRS_MapTerrain* terrain;
    int32_t zones[WORLD_MAP_TERRAIN_LEVELS * WORLD_INSTANCE_ZONES * WORLD_INSTANCE_ZONES] = { 0 };
    int height;

    VarPManager_Init(&varp);
    provider = unit_test_provider(bc);
    terrain = unit_flat_terrain(5, 5, WORLD_MAP_TERRAIN_LEVELS, 50);
    CacheProvider_MapTerrainAdd(provider, CacheProvider_MapId(5, 5), terrain);
    for( int zx = 0; zx < 7; zx++ )
    {
        for( int zz = 0; zz < WORLD_INSTANCE_ZONES; zz++ )
            zones[zx * WORLD_INSTANCE_ZONES + zz] = ((40 + zx) << 14) | ((40 + zz % 8) << 3);
    }
    builder = WorldBuilder_New(world, provider, scene, &varp);
    if( stepped )
    {
        WorldBuilder_BuildBeginInstance(builder, 50, 50, 104, zones);
        TEST_ASSERT(WorldBuilder_BuildStep(builder, NULL, NULL) == 1, "the stepped build runs to completion");
    }
    else
    {
        WorldBuilder_RebuildInstance(builder, 50, 50, 104, zones);
    }
    height = heightmap_get(world->heightmap, vertex_x, 40, 0);

    WorldBuilder_Free(builder);
    World_Free(world);
    VarPManager_Free(&varp);
    dat2_buildcache_free(bc);
    return height;
}

void
test_instance_void_zone_edges_continue_the_ground(void)
{
    ToriDraw_Init();
    for( int stepped = 0; stepped < 2; stepped++ )
    {
        TEST_ASSERT(instance_void_border_height(stepped, 55) == -400, "the copy's last corner is its own");
        TEST_ASSERT(instance_void_border_height(stepped, 56) == -400,
            stepped ? "stepped: the empty zone's west border continues the copy (was 0)"
                    : "blocking: the empty zone's west border continues the copy (was 0)");
        TEST_ASSERT(instance_void_border_height(stepped, 60) == 0, "the empty zone's inside stays 0");
    }
}

/*
 * A map rebuild must not disown the movers' scene elements.
 *
 * The rebuild clears the STATIC pool and then re-claims every entity's element
 * (world_builder_reconcile_dynamic_elements), so a DYNAMIC element survives
 * only if its owner is found holding it. Element ids carry their kind in the
 * top four bits, and the claim tested the RAW id against the scene's element
 * count -- which every tagged id exceeds. So the reconcile declared every
 * player and npc to be pointing at a dead element, cleared their element_id
 * and then swept the elements themselves: the movers vanished on the first
 * REBUILD_NORMAL and never came back.
 *
 * The whole point is that the id here is TAGGED, so build it exactly the way
 * app_world_scene_element_create does rather than using a bare index.
 */
void
test_rebuild_keeps_tagged_entity_elements(void)
{
    ToriDraw_Init();

    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    TEST_ASSERT(scene != NULL, "ToriDraw_SceneNew");

    struct World* world = World_New();
    TEST_ASSERT(world != NULL, "World_New");

    struct VarPManager varp;
    VarPManager_Init(&varp);

    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider = unit_test_provider(bc);
    TEST_ASSERT(provider != NULL, "dat2_buildcache_as_provider");

    struct WorldBuilder* builder = WorldBuilder_New(world, provider, scene, &varp);
    TEST_ASSERT(builder != NULL, "WorldBuilder_New");

    int const player_element = ElementId_Raw(ElementId_Make(
        TORIDRAW_ELEMENT_KIND_PLAYER,
        ToriDraw_SceneElementAddPool(scene, TORIDRAW_SCENE_POOL_DYNAMIC)));
    int const npc_element = ElementId_Raw(ElementId_Make(
        TORIDRAW_ELEMENT_KIND_NPC,
        ToriDraw_SceneElementAddPool(scene, TORIDRAW_SCENE_POOL_DYNAMIC)));

    /* If these ever stop being tagged the test still passes but proves
     * nothing, so say what it is relying on. */
    TEST_ASSERT(
        player_element >= TORIDRAW_SCENE_MAX_ELEMENTS,
        "the player element id carries its kind above the scene index");
    TEST_ASSERT(
        npc_element >= TORIDRAW_SCENE_MAX_ELEMENTS,
        "the npc element id carries its kind above the scene index");

    int const player_slot = World_EntityPoolAlloc(&world->entities.player);
    struct WorldEntity_Player* player = World_EntityPoolGet(&world->entities.player, player_slot);
    TEST_ASSERT(player != NULL, "player slot");
    if( player )
        player->element_id = player_element;

    int const npc_slot = World_EntityPoolAlloc(&world->entities.npc);
    struct WorldEntity_NPC* npc = World_EntityPoolGet(&world->entities.npc, npc_slot);
    TEST_ASSERT(npc != NULL, "npc slot");
    if( npc )
        npc->element_id = npc_element;

    WorldBuilder_RebuildCenterzoneBegin(builder, 50, 50, 104);

    TEST_ASSERT(
        player && player->element_id == player_element,
        "the rebuild left the player holding its element");
    TEST_ASSERT(
        npc && npc->element_id == npc_element,
        "the rebuild left the npc holding its element");
    TEST_ASSERT(
        ToriDraw_SceneElementIsLive(scene, player_element),
        "the player's element survived the rebuild's sweep");
    TEST_ASSERT(
        ToriDraw_SceneElementIsLive(scene, npc_element),
        "the npc's element survived the rebuild's sweep");

    WorldBuilder_RebuildCenterzoneEnd(builder);

    WorldBuilder_Free(builder);
    World_Free(world);
    /* Same as test_builder_lifecycle: ToriDraw_SceneFree is not linked here,
     * so the scene is reclaimed at process exit. */
    VarPManager_Free(&varp);
    dat2_buildcache_free(bc);
}

/*
 * world_builder_prerotate_placement: applying a loc's resize/offset BEFORE n
 * quarter turns must equal applying them AFTER.
 *
 * This exists because nothing else can catch a sign error here — the port only
 * defers a rotation for animated locs, and no loc in the shipped caches has an
 * animation together with a non-uniform resize or an x/z offset, so the
 * compensation is a no-op on every asset available to test against. The
 * equivalence is asserted directly instead: rotate a probe point by hand with
 * the same rule ToriDraw_ModelOrient uses (x' = z, z' = -x) and check that both
 * orderings land on the same coordinate.
 */
static void
prerotate_reference(
    int quarter_turns,
    int* x,
    int* z)
{
    for( int i = 0; i < (quarter_turns & 3); i++ )
    {
        int const tmp = *x;
        *x = *z;
        *z = -tmp;
    }
}

void
test_prerotate_placement(void)
{
    /* Deliberately asymmetric so a swapped axis or a flipped sign cannot pass. */
    int const probe_x = 17;
    int const probe_z = -40;
    int const resize_x = 200;
    int const resize_z = 50;
    int const offset_x = 11;
    int const offset_z = -29;

    for( int angle = 0; angle < 4; angle++ )
    {
        /* Reference order: rotate the vertex, THEN resize and translate. */
        int ref_x = probe_x;
        int ref_z = probe_z;
        prerotate_reference(angle, &ref_x, &ref_z);
        ref_x = ref_x * resize_x / 128 + offset_x;
        ref_z = ref_z * resize_z / 128 + offset_z;

        /* Port order: resize and translate with pre-rotated values, THEN let
         * the deferred draw-time yaw rotate the result. */
        int pre_rx = resize_x;
        int pre_rz = resize_z;
        int pre_ox = offset_x;
        int pre_oz = offset_z;
        world_builder_prerotate_placement(angle, &pre_rx, &pre_rz, &pre_ox, &pre_oz);

        int got_x = probe_x * pre_rx / 128 + pre_ox;
        int got_z = probe_z * pre_rz / 128 + pre_oz;
        prerotate_reference(angle, &got_x, &got_z);

        TEST_ASSERT(got_x == ref_x, "prerotate x matches rotate-then-place");
        TEST_ASSERT(got_z == ref_z, "prerotate z matches rotate-then-place");
        if( got_x != ref_x || got_z != ref_z )
            printf(
                "  angle %d: got (%d,%d) want (%d,%d)\n", angle, got_x, got_z, ref_x, ref_z);
    }
}

/*
 * An instanced zone turns the way the reference's loader turns it: source
 * (x, z) lands on (z, 7-x) at r=1 (class133.method3118/class147.method3210),
 * clockwise -- the same direction a loc's angle gains +r in the scenery pass.
 * Both twins were once mirrored at r=1 and r=3, which kept server collision and
 * client geometry agreeing with each other while every turned room's walls
 * faced out of it.
 */
void
test_instance_rotation_is_clockwise(void)
{
    int bad = 0;

    for( int r = 0; r < 4; r++ )
    {
        for( int sx = 0; sx < 8; sx++ )
        {
            for( int sz = 0; sz < 8; sz++ )
            {
                int ref_x = r == 0 ? sx : r == 1 ? sz : r == 2 ? 7 - sx : 7 - sz;
                int ref_z = r == 0 ? sz : r == 1 ? 7 - sx : r == 2 ? 7 - sz : sx;
                int dx;
                int dz;
                int back_x;
                int back_z;

                world_instance_rotate_to_dst(r, sx, sz, 1, 1, &dx, &dz);
                world_instance_rotate_to_src(r, dx, dz, &back_x, &back_z);
                if( dx != ref_x || dz != ref_z || back_x != sx || back_z != sz )
                {
                    if( bad < 4 )
                        printf("  r=%d src (%d,%d): dst (%d,%d) want (%d,%d), back (%d,%d)\n",
                               r, sx, sz, dx, dz, ref_x, ref_z, back_x, back_z);
                    bad++;
                }
            }
        }
    }
    TEST_ASSERT(bad == 0, "instance zone rotation matches the reference, both directions");
}

/*
 * The low-memory build's tile rule (WorldBuilder_LowmemSkips), per era.
 *
 * 2004 (ClientBuild.addLoc 480 / finishBuild 885): a 0x10 tile has no floor
 * and no locs, and with build_current_level only tiles whose VisBelow level
 * is the player's are built -- a bridge deck on level 1 draws at 0, a VisBelow
 * tile on any level draws at 0. Old School (deob rl4 664): a 0x10 floor is
 * kept on a level-0 bridge column, every loc is placed, every level built.
 */
void
test_lowmem_tile_rule(void)
{
    struct ToriRS_LowMem rs2;
    struct ToriRS_LowMem osrs;
    struct ToriRS_LowMem off;

    memset(&off, 0, sizeof(off));
    off.texture_size_max = 128;
    memset(&rs2, 0, sizeof(rs2));
    rs2.on = 1;
    rs2.floor_high_detail = TORIRS_LOWMEM_FLOOR_SKIP;
    rs2.loc_high_detail_skip = 1;
    rs2.build_current_level = 1;
    memset(&osrs, 0, sizeof(osrs));
    osrs.on = 1;
    osrs.floor_high_detail = TORIRS_LOWMEM_FLOOR_SKIP_UNLESS_BRIDGE;

    /* Off: nothing skipped, whatever the flags. */
    TEST_ASSERT(!WorldBuilder_LowmemSkips(&off, 1, 0, 2, 0x10, 0, 0, 0), "off: floor built");
    TEST_ASSERT(!WorldBuilder_LowmemSkips(&off, 1, 0, 2, 0x10, 0, 0, 1), "off: loc placed");

    /* 2004 on level 0. */
    TEST_ASSERT(!WorldBuilder_LowmemSkips(&rs2, 1, 0, 0, 0, 0, 0, 0), "2004: ground floor built");
    TEST_ASSERT(WorldBuilder_LowmemSkips(&rs2, 1, 0, 1, 0, 0, 0, 0), "2004: upper floor skipped");
    TEST_ASSERT(WorldBuilder_LowmemSkips(&rs2, 1, 0, 1, 0, 0, 0, 1), "2004: upper loc skipped");
    TEST_ASSERT(
        !WorldBuilder_LowmemSkips(&rs2, 1, 0, 1, 0x2, 0, 0x2, 0), "2004: a bridge deck draws at 0");
    TEST_ASSERT(
        !WorldBuilder_LowmemSkips(&rs2, 1, 0, 2, 0x8, 0, 0, 1), "2004: a VisBelow tile draws at 0");
    TEST_ASSERT(WorldBuilder_LowmemSkips(&rs2, 1, 0, 0, 0x10, 0, 0, 0), "2004: high-detail floor skipped");
    TEST_ASSERT(WorldBuilder_LowmemSkips(&rs2, 1, 0, 0, 0x10, 0, 0, 1), "2004: high-detail loc skipped");
    /* 2004 on level 1: the ground is not built at all. */
    TEST_ASSERT(WorldBuilder_LowmemSkips(&rs2, 1, 1, 0, 0, 0, 0, 0), "2004 at 1: ground skipped");
    TEST_ASSERT(!WorldBuilder_LowmemSkips(&rs2, 1, 1, 1, 0, 0, 0, 0), "2004 at 1: its floor built");
    /* An exempt square's build (level_only 0) builds every level. */
    TEST_ASSERT(!WorldBuilder_LowmemSkips(&rs2, 0, 0, 3, 0, 0, 0, 1), "2004 exempt: every level");

    /* Old School. */
    TEST_ASSERT(!WorldBuilder_LowmemSkips(&osrs, 0, 0, 2, 0, 0, 0, 0), "OSRS: upper floor built");
    TEST_ASSERT(WorldBuilder_LowmemSkips(&osrs, 0, 0, 1, 0x10, 0, 0, 0), "OSRS: high-detail floor skipped");
    TEST_ASSERT(
        !WorldBuilder_LowmemSkips(&osrs, 0, 0, 1, 0x10, 0x2, 0, 0),
        "OSRS: high-detail floor kept on a bridge column");
    TEST_ASSERT(!WorldBuilder_LowmemSkips(&osrs, 0, 0, 1, 0x10, 0, 0, 1), "OSRS: its loc placed");
}
