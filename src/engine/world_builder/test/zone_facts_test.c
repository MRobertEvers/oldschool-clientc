/*
 * What two windows' facts say of a zone they both have (WorldZoneFacts_Same), from
 * real builds of a synthetic map: the overlap, a large loc, one at the window's end, a
 * model not resident, a wide contoured model, build options and instance templates.
 *
 *   make -C src test-zone-facts
 */
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/torirs_map_from_rscache.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_wire_parts.h"
#include "mem/torirs_mem.h"
#include "varp/varp_manager.h"
#include "world/world.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <rscache.h>
#include <toridraw.h>
#include <toridraw_scene.h>

static int g_failures;

#define TEST_ASSERT(cond, ...)                                                                     \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                                          \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* An empty in-memory provider stating a cache identity (as
 * world_builder_test_unit.c's). */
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

/* A square whose first `levels` levels author height `h` on every tile. */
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


static struct ToriRS_Model*
zone_facts_model(int half_tiles)
{
    struct ToriRS_Model* model = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*model));
    assert(model);
    model->vertex_count = 3;
    model->face_count = 1;
    model->vertices_x = ToriMem_Calloc(ToriMem_Assets(), 3, sizeof(*model->vertices_x));
    model->vertices_y = ToriMem_Calloc(ToriMem_Assets(), 3, sizeof(*model->vertices_y));
    model->vertices_z = ToriMem_Calloc(ToriMem_Assets(), 3, sizeof(*model->vertices_z));
    model->face_indices_a = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*model->face_indices_a));
    model->face_indices_b = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*model->face_indices_b));
    model->face_indices_c = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*model->face_indices_c));
    model->face_colors = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*model->face_colors));
    model->face_colors_a = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*model->face_colors_a));
    model->face_colors_b = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*model->face_colors_b));
    model->face_colors_c = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*model->face_colors_c));
    assert(model->vertices_x);
    assert(model->vertices_y);
    assert(model->vertices_z);
    assert(model->face_indices_a);
    assert(model->face_indices_b);
    assert(model->face_indices_c);
    assert(model->face_colors);
    assert(model->face_colors_a);
    assert(model->face_colors_b);
    assert(model->face_colors_c);
    model->vertices_x[0] = (gc_vertexint_t)(-half_tiles * 128);
    model->vertices_x[1] = (gc_vertexint_t)(half_tiles * 128);
    model->vertices_z[2] = (gc_vertexint_t)(half_tiles * 128);
    model->face_indices_b[0] = 1;
    model->face_indices_c[0] = 2;
    return model;
}

/* A centrepiece loc `size` tiles square, one model, contoured or not. */
static struct ToriRS_Location*
zone_facts_loc(
    int id,
    int size,
    int model_id,
    int contour)
{
    struct ToriRS_Location* loc = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*loc));
    assert(loc);
    loc->id = id;
    loc->size_x = size;
    loc->size_z = size;
    loc->seq_id = -1;
    loc->transform_varbit = -1;
    loc->transform_varp = -1;
    loc->resize_x = 128;
    loc->resize_height = 128;
    loc->resize_z = 128;
    loc->contour_ground_type = contour;
    loc->models = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*loc->models));
    loc->lengths = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*loc->lengths));
    assert(loc->models);
    assert(loc->lengths);
    loc->models[0] = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(int));
    assert(loc->models[0]);
    loc->models[0][0] = model_id;
    loc->lengths[0] = 1;
    loc->shapes_and_model_count = 1;
    return loc;
}

/* A build at zone centre (cx, 50) of flat squares 4..8 x 4..8, with the
 * square (6, 6) holding `locs`; its facts. */
static struct WorldZoneFacts
zone_facts_build(
    int cx,
    const struct ToriRS_MapLoc* locs,
    int loc_count,
    int lowmem_on,
    const int32_t* instance)
{
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    struct World* world = World_New();
    struct VarPManager varp;
    struct Dat2BuildCache* bc = dat2_buildcache_new();
    struct CacheProvider* provider;
    struct WorldBuilder* builder;
    struct WorldZoneFacts facts;

    VarPManager_Init(&varp);
    provider = unit_test_provider(bc);
    for( int mapx = 4; mapx <= 8; mapx++ )
        for( int mapz = 4; mapz <= 8; mapz++ )
            CacheProvider_MapTerrainAdd(provider, CacheProvider_MapId(mapx, mapz), unit_flat_terrain(mapx, mapz, 1, 50));
    if( loc_count > 0 )
    {
        struct ToriRS_MapLocs* square = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*square));
        assert(square);
        square->chunk_mapx = 6;
        square->chunk_mapz = 6;
        square->locs = ToriMem_Calloc(ToriMem_Assets(), (size_t)loc_count, sizeof(*square->locs));
        assert(square->locs);
        memcpy(square->locs, locs, (size_t)loc_count * sizeof(*locs));
        square->locs_count = loc_count;
        CacheProvider_MapSceneryAdd(provider, CacheProvider_MapId(6, 6), square);
    }
    CacheProvider_LocationAdd(provider, 7000, zone_facts_loc(7000, 8, 7000, 0));
    CacheProvider_ModelAdd(provider, 7000, zone_facts_model(1));
    /* 7001's model is never resident. */
    CacheProvider_LocationAdd(provider, 7001, zone_facts_loc(7001, 1, 7001, 0));
    /* 7002: 1 x 1, contoured, its model 10 tiles wide. */
    CacheProvider_LocationAdd(provider, 7002, zone_facts_loc(7002, 1, 7002, 1));
    CacheProvider_ModelAdd(provider, 7002, zone_facts_model(5));
    /* 7003: 1 x 1, an ordinary loc. */
    CacheProvider_LocationAdd(provider, 7003, zone_facts_loc(7003, 1, 7003, 0));
    CacheProvider_ModelAdd(provider, 7003, zone_facts_model(0));
    builder = WorldBuilder_New(world, provider, scene, &varp);
    builder->lowmem.ground_untextured = (uint8_t)lowmem_on;
    if( instance )
        WorldBuilder_BuildBeginInstance(builder, cx, 50, 104, instance);
    else
        WorldBuilder_BuildBeginCenterzone(builder, cx, 50, 104);
    while( !WorldBuilder_BuildStep(builder, NULL, NULL) )
        ;
    /* What a model reaches is known when its zone is made. */
    for( int zone = 0; zone < builder->zone_facts.size * builder->zone_facts.size; zone++ )
        WorldBuilder_ZoneMake(builder, zone);
    facts = builder->zone_facts;
    WorldBuilder_BuildEnd(builder);
    WorldBuilder_Free(builder);
    World_Free(world);
    VarPManager_Free(&varp);
    dat2_buildcache_free(bc);
    ToriDraw_SceneFree(scene);
    return facts;
}

/* Of window `a`'s zones, those that are the same in window `b`. */
static int
zone_facts_kept(
    const struct WorldZoneFacts* a,
    const struct WorldZoneFacts* b)
{
    int kept = 0;
    for( int zz = 0; zz < 13; zz++ )
        for( int zx = 0; zx < 13; zx++ )
            kept +=
                WorldZoneFacts_Same(a, b, b->base_tile_x / 8 + zx, b->base_tile_z / 8 + zz) ? 1 : 0;
    return kept;
}

static bool
zone_facts_safe(
    const struct WorldZoneFacts* f,
    int zone_x,
    int zone_z)
{
    return f->safe[(zone_x - f->base_tile_x / 8) + (zone_z - f->base_tile_z / 8) * f->size] != 0;
}

static void
test_zone_facts_rules(void)
{
    /* Square (6, 6) is world tiles 384..447. Centre 50: base tile 352 (zone
     * 44), the window zones 44..56. */
    struct ToriRS_MapLoc large = { 7000, 10, 0, 10, 10, 0 };      /* tiles 394..401: zones 49..50 */
    struct ToriRS_MapLoc missing = { 7001, 10, 0, 40, 40, 0 };    /* tile 424: zone 53 */
    struct ToriRS_MapLoc contoured = { 7002, 10, 0, 20, 52, 0 };  /* tile 404, 436: model 10 wide */
    struct ToriRS_MapLoc last = { 7003, 10, 0, 63, 20, 0 };       /* tile 447: zone 55 */
    struct ToriRS_MapLoc ordinary = { 7003, 10, 0, 30, 30, 0 };
    struct WorldZoneFacts a;
    struct WorldZoneFacts b;
    struct WorldZoneFacts c;
    int32_t zones_a[4 * 13 * 13];
    int32_t zones_b[4 * 13 * 13];
    int unsafe = 0;

    ToriDraw_Init();
    printf(
        "TEST: zone facts -- the overlap, a large loc, one at the end, a missing model, a contour, "
        "options, templates\n");
    a = zone_facts_build(50, &ordinary, 1, 0, NULL);
    TEST_ASSERT(a.size == 13 && a.base_tile_x == 352 && a.base_tile_z == 352, "a 13 x 13 window at 352, 352");
    for( int zz = 0; zz < 13; zz++ )
        for( int zx = 0; zx < 13; zx++ )
            TEST_ASSERT(
                a.safe[zx + zz * 13] && !a.edge_bound[zx + zz * 13], "zone %d,%d: safe", zx, zz);
    TEST_ASSERT(
        a.marks.unsafe_large == 0 && a.marks.unsafe_edge == 0 && a.marks.missing_loc == 0,
        "an ordinary loc marks nothing");
    TEST_ASSERT(
        zone_facts_kept(&a, &a) == 169,
        "the same window again: all of it (%d)",
        zone_facts_kept(&a, &a));
    /* One zone east: the overlap. */
    b = zone_facts_build(51, &ordinary, 1, 0, NULL);
    TEST_ASSERT(
        zone_facts_kept(&a, &b) == 156, "one zone east: 12 x 13 (%d)", zone_facts_kept(&a, &b));
    TEST_ASSERT(zone_facts_kept(&b, &a) == 156, "and back (%d)", zone_facts_kept(&b, &a));
    /* Other build options: nothing. */
    c = zone_facts_build(51, &ordinary, 1, 1, NULL);
    TEST_ASSERT(zone_facts_kept(&a, &c) == 0, "low memory on in one build only: nothing kept");
    /* A large loc (8 x 8 at tiles 394..401) makes the zones its reach touches
     * unsafe (392..403: zones 49..50 both ways), in the build that has it --
     * and so in a keep from or to it. */
    c = zone_facts_build(51, &large, 1, 0, NULL);
    TEST_ASSERT(c.marks.unsafe_large == 1, "one large loc marked (%d)", c.marks.unsafe_large);
    TEST_ASSERT(!zone_facts_safe(&c, 49, 49) && !zone_facts_safe(&c, 50, 50) && !zone_facts_safe(&c, 49, 50),
        "its zones are unsafe");
    TEST_ASSERT(zone_facts_safe(&c, 48, 48) && zone_facts_safe(&c, 51, 51), "and no others");
    TEST_ASSERT(
        zone_facts_kept(&a, &c) == 152 && zone_facts_kept(&c, &a) == 152,
        "four fewer kept either way (%d %d)",
        zone_facts_kept(&a, &c),
        zone_facts_kept(&c, &a));
    /* A loc on the window's last tile, in the first window alone : not the same in a later one,
     * and good for one where it stands so. */
    a = zone_facts_build(49, &last, 1, 0, NULL);
    b = zone_facts_build(50, &last, 1, 0, NULL);
    TEST_ASSERT(a.marks.unsafe_edge == 1, "a loc at the end is marked (%d)", a.marks.unsafe_edge);
    TEST_ASSERT(b.marks.unsafe_edge == 0, "and the same one inside is not");
    TEST_ASSERT(!WorldZoneFacts_Same(&a, &b, 55, 50), "its zone is made again when it is inside");
    TEST_ASSERT(WorldZoneFacts_Same(&b, &a, 55, 50), "and stays when it comes to the end");
    /* A model not resident: the zones about it (two tiles and a zone out). */
    c = zone_facts_build(51, &missing, 1, 0, NULL);
    TEST_ASSERT(c.marks.missing_loc == 1, "the missing model is said (%d)", c.marks.missing_loc);
    for( int i = 0; i < 169; i++ )
        unsafe += c.safe[i] ? 0 : 1;
    TEST_ASSERT(!zone_facts_safe(&c, 53, 53) && !zone_facts_safe(&c, 52, 52) && !zone_facts_safe(&c, 54, 54),
        "the zones about it are unsafe (%d unsafe)", unsafe);
    TEST_ASSERT(zone_facts_safe(&c, 50, 50), "a far zone is not");
    /* A contoured loc whose model reaches 5 tiles either side: large. */
    c = zone_facts_build(51, &contoured, 1, 0, NULL);
    TEST_ASSERT(
        c.marks.unsafe_large == 1, "a wide contoured model is large (%d)", c.marks.unsafe_large);
    TEST_ASSERT(!zone_facts_safe(&c, 50, 54) && !zone_facts_safe(&c, 51, 54), "its zones are unsafe");
    /* Instances: the same templates keep; a neighbour's template changed (or
     * made void) refuses the 3 x 3 about it. */
    memset(zones_a, 0, sizeof(zones_a));
    for( int zx = 0; zx < 13; zx++ )
        for( int zz = 0; zz < 13; zz++ )
            zones_a[zx * 13 + zz] = ((48 + zx % 8) << 14) | ((48 + zz % 8) << 3);
    memcpy(zones_b, zones_a, sizeof(zones_b));
    a = zone_facts_build(50, NULL, 0, 0, zones_a);
    b = zone_facts_build(50, NULL, 0, 0, zones_b);
    TEST_ASSERT(a.kind == WORLD_BUILD_INSTANCE, "an instance's facts say so");
    TEST_ASSERT(
        zone_facts_kept(&a, &b) == 169,
        "the same templates: all of it (%d)",
        zone_facts_kept(&a, &b));
    zones_b[6 * 13 + 6] = 0; /* zone (6, 6) of the window void now */
    b = zone_facts_build(50, NULL, 0, 0, zones_b);
    TEST_ASSERT(
        zone_facts_kept(&a, &b) == 160,
        "a zone made void: it and its 8 neighbours refused (%d)",
        zone_facts_kept(&a, &b));
    zones_b[6 * 13 + 6] = zones_a[6 * 13 + 6] | (1 << 1); /* rotated */
    b = zone_facts_build(50, NULL, 0, 0, zones_b);
    TEST_ASSERT(
        zone_facts_kept(&a, &b) == 160, "a zone rotated: likewise (%d)", zone_facts_kept(&a, &b));
    c = zone_facts_build(50, NULL, 0, 0, NULL);
    TEST_ASSERT(zone_facts_kept(&a, &c) == 0, "an instance and a plain build: nothing kept");
}

int
main(void)
{
    test_zone_facts_rules();
    if( g_failures )
    {
        printf("zone_facts_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("zone_facts_test: all passed\n");
    return 0;
}
