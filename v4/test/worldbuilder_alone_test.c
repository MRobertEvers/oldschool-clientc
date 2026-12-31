/*
 * A map read from its bytes, with nothing linked but worldbuilder/, the reader of a zone's models,
 * and v3's World: `make -C v4 test-worldbuilder_alone`. The bytes are written here by hand, a small
 * map with three locs; those that v3's builder makes of real maps are in zones_test.c.
 */
#include "engine/world_builder/world_wire_parts.h"
#include "mapmaking/world_kind.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "toridraw.h"
#include "toridraw_alloc.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "world/world.h"
#include "world/world_wire.h"
#include "worldbuilder/region_build.h"
#include "worldbuilder/zone_build.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

enum
{
    ZONE_X = 402, /* the middle */
    ZONE_Z = 402,
    TILES = 104,
    SIDE = TILES / 8,
    ZONE = 5 + 6 * SIDE,
    LOCS = 3,
    GROUND = 77, /* its number in the grid */
    TILE = 2 + 3 * 8,
    GRID_WORD = 0x12345678
};

/* The first stands still, the second plays a sequence, of the third the cache has no model. */
static struct BuiltLoc const k_locs[LOCS] = {
    { .place = { .x = 100, .y = -5, .z = 200, .yaw = 512 },
     .placement_hash = 11,
     .number = 40,
     .sequence = -1 },
    { .place = { .x = 300, .z = 400 },
     .placement_hash = 22,
     .number = 41,
     .sequence = 808,
     .second = 1 },
    { .placement_hash = 33, .number = 42, .sequence = -1 },
};
static struct RS_LocChange const k_multiloc = { .x = 7, .z = 8, .level = 1, .loc_id = 999 };

/* ---- the bytes, as mapmaking/ writes them ---- */

static void
put_world(
    struct ToriDraw_WireOut* out,
    struct World const* world)
{
    int const grid = GRID_WORD;

    World_WireScenePut(out, world);
    World_WireProvenancePut(out, world);
    ToriDraw_WirePut(out, &grid, sizeof(grid)); /* the Painter's: nobody reads it here */
}

static struct TaskParcel*
region_parcel(void)
{
    struct World* const world = World_New();
    struct BuiltRegion head = { .zone_x = ZONE_X,
                                .zone_z = ZONE_Z,
                                .scene_size = TILES,
                                .side = SIDE,
                                .loc_count = LOCS,
                                .multiloc_count = 1 };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct ToriDraw_WireOut out;
    struct TaskParcel* parcel;

    World_ResetScene(world, ZONE_X, ZONE_Z, TILES);
    World_TerrainSet(
        world, GROUND, ZONE % SIDE * 8 + TILE % 8, ZONE / SIDE * 8 + TILE / 8, TILE / 64);
    World_SetLoadComplete(world, true);
    head.facts.magic = 1;
    head.facts.kind = WORLD_BUILD_INSTANCE;
    head.facts.size = SIDE;
    head.facts.base_tile_x = world->_base_tile_x;
    head.facts.base_tile_z = world->_base_tile_z;
    memset(head.facts.safe, 1, sizeof(head.facts.safe));
    ToriDraw_WireOutCount(&out);
    put_world(&out, world);
    head.bytes_size = (int32_t)out.at;
    head.zone_first = TaskLayout_Add(&layout, (SIDE * SIDE + 1) * sizeof(int32_t));
    head.locs = TaskLayout_Add(&layout, sizeof(k_locs));
    head.multilocs = TaskLayout_Add(&layout, sizeof(k_multiloc));
    head.bytes = TaskLayout_Add(&layout, out.at);
    parcel = TaskParcel_New(&layout);
    TaskParcel_Write(parcel, at, &head, sizeof(head));
    for( int zone = 0; zone <= SIDE * SIDE; zone++ )
        TASK_PARCEL_AT(parcel, head.zone_first, int32_t)[zone] = zone > ZONE ? LOCS : 0;
    TaskParcel_Write(parcel, head.locs, k_locs, sizeof(k_locs));
    TaskParcel_Write(parcel, head.multilocs, &k_multiloc, sizeof(k_multiloc));
    ToriDraw_WireOutInto(
        &out, TASK_PARCEL_AT(parcel, head.bytes, uint8_t), (size_t)head.bytes_size);
    put_world(&out, world);
    World_Free(world);
    return parcel;
}

/* One face, `width` wide. */
static struct ToriDraw_Model*
made_model(int width)
{
    struct ToriDraw_Model* const m = ToriDraw_ModelNew(3, 1, 0);

    m->vertices_x = TORIDRAW_CALLOC(3, sizeof(*m->vertices_x));
    m->vertices_y = TORIDRAW_CALLOC(3, sizeof(*m->vertices_y));
    m->vertices_z = TORIDRAW_CALLOC(3, sizeof(*m->vertices_z));
    m->face_indices_a = TORIDRAW_CALLOC(1, sizeof(*m->face_indices_a));
    m->face_indices_b = TORIDRAW_CALLOC(1, sizeof(*m->face_indices_b));
    m->face_indices_c = TORIDRAW_CALLOC(1, sizeof(*m->face_indices_c));
    m->face_colors_a = TORIDRAW_CALLOC(1, sizeof(*m->face_colors_a));
    m->face_colors_b = TORIDRAW_CALLOC(1, sizeof(*m->face_colors_b));
    m->face_colors_c = TORIDRAW_CALLOC(1, sizeof(*m->face_colors_c));
    m->vertices_x[1] = (vertexint_t)width;
    m->vertices_z[2] = (vertexint_t)width;
    m->face_indices_b[0] = 1;
    m->face_indices_c[0] = 2;
    ToriDraw_ModelSetBoundsCylinder(m);
    return m;
}

/* `width` 0: there is no model. */
static void
put_model(
    struct ToriDraw_WireOut* out,
    int sequence,
    int width)
{
    struct ToriDraw_Model* model;

    ToriDraw_WirePutI32(out, sequence);
    ToriDraw_WirePutI32(out, width ? 1 : 0); /* one of its own (mapmaking/zone_models.c) */
    if( !width )
        return;
    model = made_model(width);
    ToriDraw_WireModelPut(out, model);
    ToriDraw_ModelFree(model);
}

static void
put_zone(struct ToriDraw_WireOut* out)
{
    struct WorldZoneHead const head = {
        .content = 4711, .zone = ZONE, .models = LOCS + 1, .faces = 3
    };
    int32_t const nowhere[LOCS + 1] = { 0 }; /* v3's reader has a use for these, and v4 none */

    ToriDraw_WirePut(out, &head, sizeof(head));
    ToriDraw_WirePut(out, nowhere, sizeof(nowhere));
    put_model(out, -1, 10);
    put_model(out, 808, 20);
    put_model(out, -1, 0);
    put_model(out, -1, 128);
}

static struct TaskParcel*
zone_parcel(
    struct WorldZoneFacts const* facts,
    bool baked)
{
    static int32_t const k_from[LOCS + 2] = { 0, 4, 4, 4, 8 };
    struct BuiltZone head = { .facts = *facts, .content = 4711 };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct ToriDraw_WireOut out;
    struct TaskParcel* parcel;

    head.facts.safe[ZONE] = 0;
    head.facts.edge_bound[ZONE + 1] = 1;
    ToriDraw_WireOutCount(&out);
    put_zone(&out);
    head.bytes_size = (int32_t)out.at;
    head.bytes = TaskLayout_Add(&layout, out.at);
    if( baked )
    {
        head.vertices_from = TaskLayout_Add(&layout, sizeof(k_from));
        head.vertices = TaskLayout_Add(&layout, 8);
    }
    parcel = TaskParcel_New(&layout);
    TaskParcel_Write(parcel, at, &head, sizeof(head));
    ToriDraw_WireOutInto(
        &out, TASK_PARCEL_AT(parcel, head.bytes, uint8_t), (size_t)head.bytes_size);
    put_zone(&out);
    if( baked )
    {
        TaskParcel_Write(parcel, head.vertices_from, k_from, sizeof(k_from));
        TaskParcel_Write(parcel, head.vertices, "locAgnd", 8);
    }
    return parcel;
}

/* ---- read ---- */

static void
check_region(struct RegionBuild* b)
{
    struct ToriDraw_WireIn grid;
    struct RS_LocChange* multilocs;
    struct World* world;
    struct AnimatedLoc moving;
    int count;
    int steps = 1;

    while( !RegionBuild_Step(b) )
        steps++;
    CHECK(steps > 2); /* in pieces */
    world = RegionBuild_World(b);
    CHECK(world->_scene_size == TILES);
    CHECK(world->_base_tile_x == (ZONE_X - SIDE / 2) * 8);
    CHECK(World_TerrainElementAt(world, 5 * 8 + 2, 6 * 8 + 3, 0) == GROUND);
    CHECK(World_TerrainElementAt(world, 5 * 8 + 3, 6 * 8 + 3, 0) < 0);
    grid = RegionBuild_PainterGrid(b);
    CHECK(ToriDraw_WireGetI32(&grid) == GRID_WORD && grid.at == grid.size);
    multilocs = RegionBuild_TakeMultilocs(b, &count);
    CHECK(count == 1 && memcmp(multilocs, &k_multiloc, sizeof(k_multiloc)) == 0);
    ToriMem_Free(ToriMem_Scene(), multilocs);
    CHECK(RegionBuild_CountLocs(b, ZONE) == LOCS);
    CHECK(RegionBuild_CountLocs(b, ZONE - 1) == 0 && RegionBuild_CountLocs(b, ZONE + 1) == 0);
    CHECK(
        RegionBuild_GetLocPoolIndex(b, ZONE, 2) == 42 && RegionBuild_GetLocHash(b, ZONE, 1) == 22);
    CHECK(!RegionBuild_GetAnimatedLoc(b, ZONE, 0, &moving));
    CHECK(RegionBuild_GetAnimatedLoc(b, ZONE, 1, &moving));
    CHECK(moving.sequence == 808 && moving.second && moving.place.z == 400);
}

/* The same squares, seen from another window; and other ones. */
static void
check_same_zone(struct RegionBuild const* b)
{
    static struct WorldZoneFacts before;
    int const x = ZONE_X;

    before = *RegionBuild_GetZoneFacts(b);
    before.base_tile_x -= 8;
    CHECK(RegionBuild_IsSameZone(b, &before, x, ZONE_Z));
    before.templates[2][x - before.base_tile_x / 8 + (ZONE_Z - before.base_tile_z / 8) * SIDE] = 5;
    CHECK(!RegionBuild_IsSameZone(b, &before, x, ZONE_Z));
    before.kind = WORLD_BUILD_NONE;
    CHECK(!RegionBuild_IsSameZone(b, &before, x + 1, ZONE_Z));
}

static void
check_zone(
    struct RegionBuild* b,
    struct ToriDraw_Scene* drawn,
    bool baked)
{
    struct ZoneModel things[ZONE_MODELS_PER_STEP];
    int count;

    RegionBuild_BeginZone(b, ZONE, zone_parcel(RegionBuild_GetZoneFacts(b), baked));
    CHECK(RegionBuild_GetZoneHash(b) == 4711);
    /* What it lacks is said of the map from now on. */
    CHECK(!RegionBuild_GetZoneFacts(b)->safe[ZONE] && RegionBuild_GetZoneFacts(b)->safe[ZONE + 1]);
    CHECK(RegionBuild_GetZoneFacts(b)->edge_bound[ZONE + 1]);
    count = RegionBuild_NextZoneModels(b, drawn, things);
    /* No thing for the one that plays, and none for the one without a model. */
    CHECK(count == 2);
    CHECK(things[0].loc == 0 && things[0].tile == -1);
    CHECK(memcmp(&things[0].place, &k_locs[0].place, sizeof(things[0].place)) == 0);
    CHECK(ToriDraw_ModelRead(things[0].model)->vertices_x[1] == 10);
    CHECK(things[1].loc == -1 && things[1].tile == TILE);
    CHECK(things[1].place.x == ((ZONE_X - SIDE / 2) * 8 + 5 * 8 + 2) * 128);
    CHECK(ToriDraw_ModelRead(things[1].model)->vertices_z[2] == 128);
    CHECK(!baked || memcmp(things[0].vertices, "locA", 4) == 0);
    CHECK(!baked || memcmp(things[1].vertices, "gnd", 4) == 0);
    CHECK(baked || (!things[0].vertices && !things[1].vertices));
    for( int i = 0; i < count; i++ )
        ToriDraw_ModelHandleFree(things[i].model);
    CHECK(RegionBuild_NextZoneModels(b, drawn, things) == -1);
}

int
main(void)
{
    struct ToriDraw_Scene* drawn;
    struct World* live;
    struct RegionBuild* b;
    intptr_t before;

    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    before = ToriMem_LiveTotal();
    drawn = ToriDraw_SceneNew(TORIDRAW_SCENE_SMALL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    live = World_New();
    b = RegionBuild_New(region_parcel());
    check_region(b);
    check_same_zone(b);
    World_SwapScene(live, RegionBuild_World(b));
    RegionBuild_SetInstalled(b, live);
    RegionBuild_FreePreviousMap(b);
    for( int baked = 0; baked < 2; baked++ )
        check_zone(b, drawn, baked);
    RegionBuild_Free(b);
    /* Let go before it was read, and in the middle. */
    RegionBuild_Free(RegionBuild_New(region_parcel()));
    b = RegionBuild_New(region_parcel());
    (void)RegionBuild_Step(b);
    (void)RegionBuild_Step(b);
    RegionBuild_Free(b);
    RegionBuild_Free(NULL);
    World_Free(live);
    ToriDraw_SceneFree(drawn);
    ToriMem_PagePoolRelease();
    if( ToriMem_LiveTotal() != before )
        ToriMem_DumpTree(stdout);
    CHECK(ToriMem_LiveTotal() == before);
    printf("worldbuilder: OK\n");
    return 0;
}
