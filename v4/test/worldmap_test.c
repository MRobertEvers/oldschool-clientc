/*
 * The world map: each square of it is as v3 draws it, at every zoom, in many areas and places; what
 * is seen is whole after a while, and stays while it is moved; and closed it holds nothing. The
 * game as it is, with the real cache; nobody logs in.
 */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/rs_cs2_host.h"
#include "game/rs_worldmap.h"
#include "game/rs_worldmap_render.c" /* its worldmap_bake_region is static */
#include "game/rs_worldmap_view.h"
#include "interface/interface.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_x_io.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "scripts/scripts.h"
#include "test/run_frame.h"
#include "ui/uitree_layout.h"
#include "worldmap/worldmap.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )
#define OK(...)                                                                                    \
    do                                                                                             \
    {                                                                                              \
        printf("ok   " __VA_ARGS__);                                                               \
        printf("\n");                                                                              \
    } while( 0 )

#define TOP 165 /* the old frame: a map laid over it is as large as the canvas */
#define WORLD_MAP 595

static struct PlatformX_IO* g_px;
static struct GameCore* g_core;
static int g_frame;
static int g_compared;
static double g_longest_ms;
static int g_pieces;
static int g_long_pieces; /* over 1 ms */

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static IoServer g_serves = service_io;

static uint64_t
no_clock(void* user)
{
    CHECK(!"a frame-locked run reads no clock");
    return 0;
}

static struct GameHost g_host = { .now_us = no_clock };

/* The picture is painted; the Tasks have not had the rest of the frame. */
static void
half_frame(void)
{
    uint64_t const at = 1 + (uint64_t)g_frame * 20000;

    run_step(g_core, at, at + 20000);
}

static void
rest_of_frame(void)
{
    end_frame(g_core, 1 + (uint64_t)++g_frame * 20000);
}

static void
frame(void)
{
    half_frame();
    rest_of_frame();
}

static struct WorldMap*
map(void)
{
    return &g_core->world_map;
}

static struct RS_WorldMapState*
said(void)
{
    return g_core->cs2->worldmap;
}

static bool
is_whole(void)
{
    struct WorldMapRequest asked;

    return !WorldMap_NextRequest(map(), &asked);
}

static void
frames_until_whole(void)
{
    int count = 0;

    frame();
    while( g_core->world_map_task || !is_whole() )
    {
        CHECK(count++ < 3000);
        frame();
    }
    for( int i = 0; i < 5; i++ ) /* the icons' sprites */
        frame();
}

static double
now_ms(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

/* Again, for its tiles are let go once it is drawn. */
static struct RSCache_WorldMapGeography const*
tiles_of(struct WorldMapSquare const* square)
{
    struct CacheProvider* const provider = Configs_Provider(g_core->configs);
    int const key = CacheProvider_WorldMapGeographyKey(square->area, square->x, square->y);
    struct ToriRS_WorldMapRegionSource sources[64];
    int const count = RS_WorldMapRender_RegionSources(
        RS_WorldMap_CurrentArea(said()), square->x, square->y, sources, 64);
    struct ToriRS_Task* const load =
        CreateTask_WorldMapGeographyLoad(provider, key, sources, count);

    if( load )
        GameCoreScheduler_StartTask(g_core->scheduler, load);
    for( int i = 0; load && i < 100 && !CacheProvider_WorldMapGeographyHas(provider, key); i++ )
        frame();
    return count ? CacheProvider_WorldMapGeographyGet(provider, key) : NULL;
}

/* The square alone, by a map of its own that is drawn in here at once: for the time of its pieces,
 * and to see that nobody else has a hand in it. Its pixels. */
static uint32_t*
draw_alone(
    struct WorldMapSquare const* square,
    struct RSCache_WorldMapGeography const* tiles)
{
    struct SquareDrawing d = { 0 };
    struct Configs* const configs = g_core->configs;
    struct ToriRS_Location const* loc;
    uint32_t* pixels;
    bool overlay;
    bool more = true;
    int id;

    SquareDrawing_Begin(&d, tiles, square->scale, map()->view.background);
    /* The map has asked for the colours: it was drawn. */
    while( SquareDrawing_NextMissingFloor(&d, &overlay, &id) )
    {
        struct FloorColours const* const known =
            overlay ? &map()->drawing.overlays : &map()->drawing.underlays;

        CHECK(id < known->count);
        SquareDrawing_SetFloorColour(&d, overlay, id, known->rgb[id]);
    }
    while( more )
    {
        double from = now_ms();

        while( (id = SquareDrawing_NextMissingLoc(&d)) >= 0 )
        {
            loc = Configs_Loc(configs, id);
            SquareDrawing_AddLocType(
                &d,
                &(struct WorldMapLoc){ loc->map_function_id,
                                       loc->map_scene_id,
                                       loc->size_x,
                                       loc->size_z,
                                       loc->is_interactive });
        }
        more = SquareDrawing_DrawColumns(
            &d, g_core->minimap.loc_sprites, g_core->minimap.loc_sprite_count);
        from = now_ms() - from;
        g_longest_ms = from > g_longest_ms ? from : g_longest_ms;
        g_pieces++;
        g_long_pieces += from > 1;
    }
    pixels = d.pixels;
    d.pixels = NULL;
    SquareDrawing_Free(&d);
    return pixels;
}

static void
is_as_v3(struct WorldMapSquare const* square)
{
    static struct RS_WorldMapRegionSlot v3;
    static uint32_t v3_pixels[512 * 512];
    struct CacheProvider* const provider = Configs_Provider(g_core->configs);
    struct RSCache_WorldMapGeography const* const tiles = tiles_of(square);
    int const side = square->scale * SQUARE_TILES;
    struct ToriDraw_Sprite const* ours;
    uint32_t* again;

    CHECK(!tiles == !square->sprite);
    if( !tiles )
        return;
    CHECK(Scene_GetAsset(g_core->scene, square->sprite));
    ours = Scene_GetAsset(g_core->scene, square->sprite)->sprite.frames[0];
    CHECK(ours->width == side);
    CHECK(ours->height == side);
    v3.icon_count = 0;
    worldmap_bake_region(
        provider,
        tiles,
        map()->view.background,
        square->scale,
        v3_pixels,
        &v3,
        g_core->minimap.loc_sprites,
        g_core->minimap.loc_sprite_count);
    if( memcmp(v3_pixels, ours->pixels_argb, (size_t)side * (size_t)side * 4) != 0 )
    {
        printf(
            "FAIL area %d, square %d,%d at %d pixels a tile is not as v3 has it\n",
            square->area,
            square->x,
            square->y,
            square->scale);
        exit(1);
    }
    CHECK(square->mark_count >= v3.icon_count);
    for( int i = 0; i < v3.icon_count; i++ )
    {
        CHECK(square->marks[i].element == v3.icons[i].element_id);
        CHECK(square->marks[i].x == v3.icons[i].tile_x);
        CHECK(square->marks[i].y == v3.icons[i].tile_y);
    }
    again = draw_alone(square, tiles);
    CHECK(memcmp(v3_pixels, again, (size_t)side * (size_t)side * 4) == 0);
    ToriMem_Free(ToriMem_Ui(), again);
    CacheProvider_WorldMapGeographyRelease(
        provider, CacheProvider_WorldMapGeographyKey(square->area, square->x, square->y));
    g_compared++;
}

/* All that is seen now. */
static void
compare_seen(void)
{
    for( int i = 0; i < map()->visible_places->count; i++ )
    {
        CHECK(map()->visible_squares[i] >= 0);
        CHECK(
            map()->squares[map()->visible_squares[i]].scale == map()->view.scale ||
            !map()->squares[map()->visible_squares[i]].sprite);
    }
    for( int i = 0; i < map()->square_count; i++ )
        if( map()->squares[i].scale == map()->view.scale &&
            map()->squares[i].area == map()->view.area )
            is_as_v3(&map()->squares[i]);
}

static struct UITreeEmitDesc const*
entry(void)
{
    return g_core->entries.world_map;
}

/* A button does that. */
static void
show_overview(void)
{
    struct UITree* const tree = Interface_GetTree(g_core->interface);
    int32_t node = UITree_LiveFirst(tree);

    while( node >= 0 && UITree_CompType(tree, node) != UIELEM_BUILTIN_WORLDMAP_OVERVIEW )
        node = UITree_LiveNext(tree, node);
    CHECK(node >= 0);
    for( ; node >= 0; node = UITree_CompParent(tree, node) )
        (void)UITree_SetHideAt(tree, node, false);
}

static void
test_open(void)
{
    int sprites = 0;

    GameCore_OpenInterface(g_core, -1, WORLD_MAP, 0);
    half_frame();
    CHECK(entry());
    CHECK(entry()->w > 100);
    CHECK(map()->has_area);
    CHECK(map()->icon_count > 0);
    CHECK(!is_whole());
    CHECK(g_core->world_map_task);
    rest_of_frame();
    OK("the world map is open, %d x %d, and has nothing yet", entry()->w, entry()->h);
    frames_until_whole();
    CHECK(entry()->worldmap_tiles);
    for( int i = 0; i < entry()->worldmap_tile_count; i++ )
    {
        CHECK(entry()->worldmap_tiles[i].scene_id > 0);
        CHECK(Scene_GetAsset(g_core->scene, entry()->worldmap_tiles[i].scene_id));
        sprites += entry()->worldmap_tiles[i].scaled;
    }
    CHECK(sprites > 0);
    CHECK(entry()->worldmap_tile_count > sprites);
    OK("%d squares and %d icons", sprites, entry()->worldmap_tile_count - sprites);
    show_overview();
    frame();
    CHECK(g_core->entries.world_map_overview);
    CHECK(g_core->entries.world_map_overview->worldmap_tile_count == 1);
    CHECK(Scene_GetAsset(g_core->scene, map()->overview_sprite));
    OK("and the small picture of all of it");
}

static void
test_as_v3(void)
{
    static int const k_zooms[] = { 25, 37, 50, 75, 100, 200 };
    struct ToriRS_WorldMapAreas const* const areas =
        CacheProvider_WorldMapGet(Configs_Provider(g_core->configs));
    int before;

    for( int i = 0; i < 6; i++ )
    {
        RS_WorldMap_SetZoomInstant(said(), k_zooms[i]);
        RS_WorldMap_SetDisplayPosition(said(), 3222, 3218 + 64 * i);
        frames_until_whole();
        compare_seen();
    }
    before = g_compared;
    CHECK(before > 100);
    OK("%d squares round Lumbridge at 6 zooms are as v3 draws them, their icons too", before);
    for( int i = 0; i < areas->count; i++ )
    {
        RS_WorldMap_SetCurrentMapId(said(), areas->areas[i].id);
        RS_WorldMap_SetZoomInstant(said(), k_zooms[i % 6]);
        frames_until_whole();
        compare_seen();
    }
    CHECK(g_compared > before + areas->count);
    OK("%d squares of %d areas, too; of %d pieces %d took over 1 ms, the longest %.2f ms",
       g_compared - before,
       areas->count,
       g_pieces,
       g_long_pieces,
       g_longest_ms);
}

/* A GPU's renderer has one sheet of 2048 x 2048 pixels for all sprites of a picture: the rest of
 * the interface is not drawn if the map takes all of it. */
static void
check_sheet_share(void)
{
    int pixels = 0;

    for( int i = 0; i < entry()->worldmap_tile_count; i++ )
        if( entry()->worldmap_tiles[i].scaled )
        {
            struct UITreeWorldMapTile const* const tile = &entry()->worldmap_tiles[i];
            struct ToriDraw_Sprite const* const sprite =
                Scene_GetAsset(g_core->scene, tile->scene_id)->sprite.frames[0];

            pixels += sprite->width * sprite->height;
            CHECK(tile->x < entry()->x + entry()->w && tile->x + tile->w > entry()->x);
            CHECK(tile->y < entry()->y + entry()->h && tile->y + tile->h > entry()->y);
        }
    CHECK(pixels > 0);
    CHECK(pixels <= 2048 * 2048 * 3 / 4);
}

/* Another zoom: what was there is there still, larger. */
static void
test_old_ones(void)
{
    int squares = 0;

    RS_WorldMap_Init(said());
    RS_WorldMap_SetZoomInstant(said(), 50);
    RS_WorldMap_SetDisplayPosition(said(), 3222, 3218);
    frames_until_whole();
    RS_WorldMap_SetZoomInstant(said(), 100);
    half_frame();
    CHECK(!is_whole());
    for( int i = 0; i < map()->visible_places->count; i++ )
        CHECK(map()->visible_squares[i] >= 0);
    for( int i = 0; i < entry()->worldmap_tile_count; i++ )
        if( entry()->worldmap_tiles[i].scaled )
        {
            CHECK(entry()->worldmap_tiles[i].w == map()->square_size);
            squares++;
        }
    CHECK(squares > 0);
    check_sheet_share();
    rest_of_frame();
    OK("after a zoom the old squares stay, stretched, until the new ones are there");
    /* A square of a megabyte each, all over the world: those that are far away go. */
    RS_WorldMap_SetZoomInstant(said(), 200);
    for( int i = 0; i < 30; i++ )
    {
        RS_WorldMap_SetDisplayPosition(said(), 1600 + 80 * i, 3300);
        frames_until_whole();
        check_sheet_share();
    }
    frame();
    CHECK(map()->squares_bytes <= 24u << 20);
    OK("after a long way %.1f MB of squares are held", (double)map()->squares_bytes / 1048576.0);
}

static void
test_close(void)
{
    /* In the middle of it. */
    RS_WorldMap_SetZoomInstant(said(), 75);
    half_frame();
    CHECK(!is_whole());
    CHECK(g_core->world_map_task);
    GameCore_OpenInterface(g_core, -1, TOP, 0);
    for( int i = 0; i < 20; i++ )
        frame();
    CHECK(!g_core->world_map_task);
    CHECK(map()->square_count == 0);
    CHECK(map()->squares_bytes == 0);
    CHECK(!map()->squares);
    CHECK(!map()->visible_places);
    CHECK(!map()->elements);
    CHECK(!map()->sprites_to_free);
    CHECK(!map()->overview_sprite);
    OK("closed while it is being made, it holds nothing");
    GameCore_OpenInterface(g_core, -1, WORLD_MAP, 0);
    frames_until_whole();
    CHECK(entry()->worldmap_tile_count > 0);
    OK("and it opens again");
}

int
main(void)
{
    struct GameConfig config = {
        .user = "somebody", /* or the title is there, over all */
        .password = "something",
        .canvas_width = 1066,
        .canvas_height = 523,
        .frame_locked = true,
    };
    struct Revision* revision;
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    long long before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("TORIRS_MES", "0", 1);
    ToriMem_Init();
    ToriMem_InstallAll();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("worldmap: SKIPPED, there is no cache.osrs243\n");
        return 0;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    g_host.v3_io = g_px;
    PlatformX_IO_InitDat2Disk(g_px, disk);
    before = (long long)ToriMem_LiveTotal();
    revision = load_revision("manifests/manifest_osrs243_replay.ini");
    config.revision = revision;
    g_core = GameCore_New(&config, &g_host);
    for( int i = 0; i < 400 && (i == 0 || g_core->starting); i++ )
        frame();
    CHECK(!g_core->starting);
    test_open();
    test_as_v3();
    test_old_ones();
    test_close();
    free_game(g_core);
    Revision_Free(revision);
    ToriMem_PagePoolRelease();
    CHECK((long long)ToriMem_LiveTotal() == before);
    OK("every byte is given back");

    PlatformX_IO_Free(g_px);
    RSCache_Dat2DiskFree(disk);
    ToriMem_Shutdown();
    printf("worldmap: PASS\n");
    return 0;
}
