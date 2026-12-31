/*
 * The world map by itself: no GameCore, no cache, no Scene. This test answers what it asks for, as
 * GameCore does, and sees what comes of it. It is linked with worldmap/ alone and what that needs.
 */
#include "mem/torirs_mem.h"
#include "worldmap/worldmap.h"

#include <rscache.h>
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
#define OK(...)                                                                                    \
    do                                                                                             \
    {                                                                                              \
        printf("ok   " __VA_ARGS__);                                                               \
        printf("\n");                                                                              \
    } while( 0 )

/* The map has two squares: 50,50, where Lumbridge castle is, and 51,50, of which the cache has
 * nothing. The numbers are this test's own. */
enum
{
    AREA = 0,
    GRASS = 47, /* an underlay */
    PATH = 9,   /* an overlay */
    BANK = 21,  /* elements: the first is a loc's, the other the area's own */
    QUEST = 13,
    BOOTH = 10583, /* locs */
    DOOR = 1535
};

static struct WorldMap g_map;
static struct RSCache_WorldMapGeography* g_tiles;
static bool g_sprite_is_here; /* of the icons */
static bool g_flashes;
static int g_sprites; /* made and not freed */
static int g_next_sprite = 100;
static int g_asked[WORLDMAP_DRAW_COLUMNS + 1];
static bool g_tiles_lent;
static struct HeatmapPoint g_people[16];
static int g_people_count;
static uint32_t* g_heat; /* a copy of what is made a sprite of */
static int g_heat_width;

static void
answer(struct WorldMapRequest const* asked)
{
    static struct WorldMapIcon const k_icons[] = {
        { QUEST, 3222, 3218 }
    };

    g_asked[asked->kind]++;
    switch( asked->kind )
    {
    case WORLDMAP_FREE_SPRITE:
        CHECK(asked->sprite >= 100);
        g_sprites--;
        break;
    case WORLDMAP_FREE_TILES:
        CHECK(g_tiles_lent);
        g_tiles_lent = false;
        break;
    case WORLDMAP_MAKE_SPRITE:
        CHECK(asked->pixels);
        CHECK(asked->width > 0);
        CHECK(asked->height > 0);
        g_sprites++;
        if( asked->pixels == g_map.heatmap.pixels )
        {
            size_t const size = (size_t)(asked->width * asked->height) * sizeof(*g_heat);

            g_heat_width = asked->width;
            ToriMem_Free(ToriMem_Ui(), g_heat);
            g_heat = ToriMem_Alloc(ToriMem_Ui(), size);
            memcpy(g_heat, asked->pixels, size);
        }
        WorldMap_SetSprite(&g_map, asked, g_next_sprite++);
        break;
    case WORLDMAP_LIST_ICONS:
        WorldMap_SetIcons(&g_map, k_icons, 1);
        break;
    case WORLDMAP_LIST_PLAYERS:
        CHECK(asked->area == AREA);
        WorldMap_SetPlayers(&g_map, g_people, g_people_count);
        break;
    case WORLDMAP_UPDATE_ELEMENT:
        CHECK(asked->sprite == asked->id);
        CHECK(asked->category == asked->id * 2);
        WorldMap_UpdateElement(
            &g_map,
            asked->id,
            true,
            g_flashes,
            g_sprite_is_here ? 15 : 0,
            g_sprite_is_here ? 15 : 0);
        break;
    case WORLDMAP_FIND_ELEMENT:
        WorldMap_SetElement(&g_map, asked->id, asked->id * 2, asked->id);
        break;
    case WORLDMAP_FIND_TILES:
        CHECK(asked->area == AREA);
        g_tiles_lent = asked->x == 50 && asked->y == 50;
        WorldMap_SetTiles(&g_map, asked, g_tiles_lent ? g_tiles : NULL);
        break;
    case WORLDMAP_FIND_UNDERLAY:
        CHECK(asked->id == GRASS);
        WorldMap_SetFloorColour(&g_map, asked, 0x30600a);
        break;
    case WORLDMAP_FIND_OVERLAY:
        CHECK(asked->id == PATH);
        WorldMap_SetFloorColour(&g_map, asked, 0x7a6a50);
        break;
    case WORLDMAP_FIND_LOC:
        WorldMap_AddLocType(
            &g_map,
            &(struct WorldMapLoc){ .element = asked->id == BOOTH ? BANK : -1,
                                   .sprite_index = -1,
                                   .size_x = 1,
                                   .size_z = 1,
                                   .is_door = asked->id == DOOR });
        break;
    case WORLDMAP_DRAW_COLUMNS:
        WorldMap_DrawColumns(&g_map, NULL, 0);
        break;
    }
}

static struct WorldMapView const k_view = { .area = AREA,
                                            .background = 0x0a0a14,
                                            .min_square_x = 50,
                                            .min_square_y = 50,
                                            .max_square_x = 51,
                                            .max_square_y = 50,
                                            .center_x = 3222,
                                            .center_y = 3218,
                                            .scale = 4,
                                            .scale_256 = 4 * 256 };

static void
picture(struct WorldMapView const* view)
{
    struct WorldMapRequest asked;

    WorldMap_BeginFrame(&g_map, view);
    while( WorldMap_NextRequest(&g_map, &asked) && asked.kind < WORLDMAP_FIND_ELEMENT )
        answer(&asked);
    WorldMap_EndFrame(&g_map);
}

/* What GameCore's Task does. */
static void
answer_all(void)
{
    struct WorldMapRequest asked;

    for( int i = 0; WorldMap_NextRequest(&g_map, &asked); i++ )
    {
        CHECK(i < 5000);
        answer(&asked);
    }
}

/* Of the picture: so many with this sprite. */
static int
count_tiles(int sprite)
{
    int count = 0;

    for( int i = 0; i < g_map.tile_count; i++ )
        count += g_map.tiles[i].scene_id == sprite;
    return count;
}

static void
make_tiles(void)
{
    static struct RSCache_WorldMapDecor booth = { BOOTH, RSCACHE_LOC_SHAPE_SCENERY, 0 };
    static struct RSCache_WorldMapDecor door = { DOOR, RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE, 0 };

    g_tiles = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*g_tiles));
    g_tiles->planes = 1;
    for( int i = 0; i < SQUARE_TILES * SQUARE_TILES; i++ )
        g_tiles->underlay[i] = GRASS + 1;
    for( int y = 0; y < SQUARE_TILES; y++ )
        g_tiles->overlay[0][RSCache_WorldMapTileIndex(20, y)] = PATH + 1;
    g_tiles->decor[0][RSCache_WorldMapTileIndex(8, 20)] =
        (struct RSCache_WorldMapDecorList){ &booth, 1, 1 };
    g_tiles->decor[0][RSCache_WorldMapTileIndex(30, 10)] =
        (struct RSCache_WorldMapDecorList){ &door, 1, 1 };
}

static void
test_square(void)
{
    struct WorldMapRequest asked;
    uint32_t const* pixels = NULL;
    int const stride = 64 * 4;

    picture(&k_view);
    CHECK(g_map.tile_count == 0);
    CHECK(g_asked[WORLDMAP_LIST_ICONS] == 1);
    CHECK(WorldMap_NextRequest(&g_map, &asked));
    CHECK(asked.kind == WORLDMAP_FIND_ELEMENT);
    CHECK(asked.id == QUEST);
    CHECK(WorldMap_NextRequest(&g_map, &asked));
    CHECK(asked.kind == WORLDMAP_FIND_ELEMENT);
    OK("a request stays until it is answered");
    while( WorldMap_NextRequest(&g_map, &asked) && asked.kind != WORLDMAP_MAKE_SPRITE )
        answer(&asked);
    pixels = asked.pixels;
    CHECK(asked.width == stride);
    CHECK(asked.height == stride);
    CHECK(pixels[0] == 0xFF30600Au);
    CHECK(pixels[20 * 4] == 0xFF7A6A50u);
    CHECK(pixels[(63 - 10) * 4 * stride + 30 * 4] == 0xFFCC0000u); /* its western edge */
    CHECK(pixels[(63 - 10) * 4 * stride + 30 * 4 + 1] == 0xFF30600Au);
    OK("one square: the grass, a path over it, and a door");
    answer_all();
    CHECK(!g_tiles_lent);
    CHECK(g_asked[WORLDMAP_FIND_UNDERLAY] == 1);
    CHECK(g_asked[WORLDMAP_FIND_OVERLAY] == 1);
    CHECK(g_asked[WORLDMAP_FIND_LOC] == 2);
    CHECK(g_asked[WORLDMAP_FIND_TILES] == 2);
    CHECK(g_asked[WORLDMAP_FREE_TILES] == 1);
    CHECK(g_sprites == 1);
    OK("each thing is asked for once; what the cache has not is no sprite");
}

static void
test_icons(void)
{
    picture(&k_view);
    CHECK(g_map.tile_count == 1);
    CHECK(g_map.tiles[0].scaled);
    CHECK(g_map.tiles[0].w == 256);
    /* Its south-west corner is at tile 3200,3200, and 3222,3218 in the middle of the box. */
    CHECK(g_map.tiles[0].x == 10 + 250 - 22 * 4);
    CHECK(g_map.tiles[0].y == 20 + 150 - (64 - 18) * 4);
    answer_all(); /* the bank's, which came with the square */
    picture(&k_view);
    CHECK(g_map.tile_count == 1);
    g_sprite_is_here = true;
    picture(&k_view);
    CHECK(g_map.tile_count == 3);
    CHECK(g_map.tiles[1].scene_id == BANK);
    CHECK(g_map.tiles[2].scene_id == QUEST);
    CHECK(g_map.tiles[2].x == 10 + 250 - 7);
    CHECK(g_map.tiles[2].y == 20 + 150 - 7);
    OK("the icons come when their sprites are here, each with its middle on its tile");
    CHECK(!g_map.disc_sprite);
    g_flashes = true;
    picture(&k_view);
    CHECK(g_map.disc_sprite);
    CHECK(g_map.tile_count == 5);
    CHECK(count_tiles(g_map.disc_sprite) == 2);
    g_flashes = false;
    OK("one that flashes has the disc behind it, in the same picture");
}

static void
test_hint_and_overview(void)
{
    static uint32_t const k_small[6] = { 1, 2, 3, 4, 5, 6 };
    struct WorldMapView view = k_view;

    WorldMap_SetBoxes(
        &g_map,
        &(struct WorldMapBox){ 10, 20, 500, 300 },
        &(struct WorldMapBox){ 600, 20, 90, 60 });
    view.overview = k_small;
    view.overview_width = 3;
    view.overview_height = 2;
    view.has_hint = true;
    view.hint_x = 3230;
    view.hint_y = 3220;
    picture(&view);
    CHECK(count_tiles(g_map.disc_sprite) == 1);
    CHECK(g_map.overview_sprite);
    CHECK(g_map.overview_tile.scene_id == g_map.overview_sprite);
    CHECK(g_map.overview_tile.w == 90);
    OK("the hint arrow's disc, and the small picture");
}

static uint32_t
heat_at(
    int x,
    int y)
{
    return g_heat[y * g_heat_width + x];
}

/* Where the players are. The colours are the real client's: one alone is dark blue, sixteen on a
 * tile are yellow. */
static void
test_heat(void)
{
    struct WorldMapView view = k_view;
    int const width = g_map.box.width;
    int const height = g_map.box.height;
    int const middle_x = width / 2;
    int const middle_y = height / 2;
    int before;

    g_asked[WORLDMAP_LIST_PLAYERS] = 0;
    g_people[0] = (struct HeatmapPoint){ 3222, 3218 };
    g_people_count = 1;
    view.step = 1000;
    picture(&view);
    CHECK(g_asked[WORLDMAP_LIST_PLAYERS] == 0);
    WorldMap_SetHeatmapOn(&g_map, true);
    picture(&view);
    CHECK(g_asked[WORLDMAP_LIST_PLAYERS] == 1);
    before = g_map.heatmap.sprite;
    CHECK(count_tiles(before) == 1);
    for( int i = 1; i < g_map.tile_count; i++ ) /* over the ground, under the icons */
        CHECK((g_map.tiles[i].scene_id == before) == (i == 1));
    CHECK(g_map.tiles[1].w == width && g_map.tiles[1].h == height);
    CHECK(heat_at(0, 0) == 0xFF000000u);
    CHECK(heat_at(middle_x, middle_y) == 0xFF000026u);
    view.step += 49;
    picture(&view);
    CHECK(g_asked[WORLDMAP_LIST_PLAYERS] == 1);
    for( g_people_count = 0; g_people_count < 16; g_people_count++ )
        g_people[g_people_count] = (struct HeatmapPoint){ 3222 + 10, 3218 + 5 };
    view.step++;
    picture(&view);
    CHECK(g_asked[WORLDMAP_LIST_PLAYERS] == 2);
    CHECK(count_tiles(before) == 0);
    CHECK(heat_at(middle_x, middle_y) != heat_at(middle_x + 40, middle_y - 20));
    CHECK((heat_at(middle_x + 40, middle_y - 20) & 0xFFF0F0F0u) == 0xFFF0F000u);
    view.center_x++;
    picture(&view);
    CHECK(g_asked[WORLDMAP_LIST_PLAYERS] == 3);
    WorldMap_SetHeatmapOn(&g_map, false);
    picture(&view);
    CHECK(count_tiles(g_map.heatmap.sprite) == 0);
    ToriMem_Free(ToriMem_Ui(), g_heat);
    g_heat = NULL;
    OK("where the players are: once a second, and when the map moves; black where nobody is");
}

static void
test_zoom(void)
{
    struct WorldMapView view = k_view;
    int const before = g_map.squares[0].sprite;

    view.scale = 8;
    view.scale_256 = 5 * 256;
    picture(&view);
    CHECK(g_map.tiles[0].scene_id == before);
    CHECK(g_map.tiles[0].w == 64 * 5);
    answer_all();
    view.scale_256 = 8 * 256;
    picture(&view);
    CHECK(g_map.tiles[0].scene_id != before);
    CHECK(g_map.tiles[0].w == 64 * 8);
    OK("after a zoom the old square stays, stretched, until the new one is there");
}

static void
test_mouse(void)
{
    struct WorldMapView view = k_view;
    struct WorldMapMouse mouse = { .x = 260, .y = 170, .pressed = true, .held = true };
    int x;
    int y;

    mouse.is_blocked = true;
    CHECK(WorldMap_HandleMouse(&g_map, &view, &mouse, &x, &y) == WORLDMAP_MOUSE_NOTHING);
    CHECK(!g_map.drag.active);
    mouse.is_blocked = false;
    CHECK(WorldMap_HandleMouse(&g_map, &view, &mouse, &x, &y) == WORLDMAP_MOUSE_NOTHING);
    mouse.pressed = false;
    mouse.x += 41;
    mouse.y += 8;
    CHECK(WorldMap_HandleMouse(&g_map, &view, &mouse, &x, &y) == WORLDMAP_MOUSE_DRAGGED);
    CHECK(x == 3222 - 10);
    CHECK(y == 3218 + 2);
    view.center_x = x;
    view.center_y = y;
    mouse.held = false;
    mouse.released = true;
    CHECK(WorldMap_HandleMouse(&g_map, &view, &mouse, &x, &y) == WORLDMAP_MOUSE_NOTHING);
    mouse = (struct WorldMapMouse){ .x = 300, .y = 150, .pressed = true, .held = true };
    CHECK(WorldMap_HandleMouse(&g_map, &k_view, &mouse, &x, &y) == WORLDMAP_MOUSE_NOTHING);
    mouse = (struct WorldMapMouse){ .x = 300, .y = 150, .released = true };
    CHECK(WorldMap_HandleMouse(&g_map, &k_view, &mouse, &x, &y) == WORLDMAP_MOUSE_CLICKED);
    CHECK(x == 3222 + 10);
    CHECK(y == 3218 + 5);
    OK("it is dragged with the mouse, and a click names its tile");
}

static void
test_close(void)
{
    struct WorldMapRequest asked;
    struct WorldMapView view = k_view;

    /* In the middle of a square: the cache has another file now, say. */
    view.scale = 2;
    picture(&view);
    while( WorldMap_NextRequest(&g_map, &asked) && asked.kind != WORLDMAP_DRAW_COLUMNS )
        answer(&asked);
    WorldMap_Close(&g_map);
    answer(&asked); /* the Task had it in its hands */
    g_tiles_lent = false;
    answer_all();
    CHECK(g_sprites == 0);
    CHECK(!g_map.squares);
    CHECK(!g_map.sprites_to_free);
    picture(&view);
    answer_all();
    picture(&view);
    CHECK(g_map.tiles[0].scaled);
    answer_all();
    OK("closed while a square is drawn, it gives all back, and it comes again");
    WorldMap_SetBoxes(&g_map, NULL, NULL);
    CHECK(!WorldMap_IsShown(&g_map));
    CHECK(!WorldMap_NextRequest(&g_map, &asked));
    WorldMap_Close(&g_map);
    answer_all();
    CHECK(g_sprites == 0);
}

int
main(void)
{
    long long before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    before = (long long)ToriMem_LiveTotal();
    make_tiles();
    WorldMap_SetBoxes(&g_map, &(struct WorldMapBox){ 10, 20, 500, 300 }, NULL);
    test_square();
    test_icons();
    test_hint_and_overview();
    test_heat();
    test_zoom();
    test_mouse();
    test_close();
    ToriMem_Free(ToriMem_Ui(), g_tiles);
    CHECK((long long)ToriMem_LiveTotal() == before);
    OK("every byte is given back");
    ToriMem_Shutdown();
    printf("worldmap_alone: PASS\n");
    return 0;
}
