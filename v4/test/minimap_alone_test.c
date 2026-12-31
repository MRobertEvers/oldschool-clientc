/*
 * The round map by itself: no GameCore, no cache, no Scene, no World. This test answers what it
 * asks for, as GameCore does. It is linked with minimap/ alone and what that needs.
 */
#include "mem/torirs_mem.h"
#include "minimap/minimap.h"
#include "toridraw_alloc.h"
#include "toridraw_sprite.h"
#include "ui/uitree_emit.h"
#include "world/map/minimap.h"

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

enum
{
    SIZE = 32, /* the map's side, in tiles */
    BANK = 7,  /* elements, and here the numbers of their sprites too */
    ALTAR = 8,
    WORD = 9 /* has no sprite */
};

static struct MiniMap g_map;
static struct MiniMapGround g_ground;
static uint8_t g_flags[4 * SIZE * SIZE];
static struct ToriDraw_Sprite* g_held; /* the sprite that is shown, as Scene has it */
static int g_held_id;
static int g_next = 100;
static int g_things; /* asked for so often */
static int g_pieces;
static int g_found;
static int g_measured;
static bool g_icons_are_here;

static void
answer(struct MiniMapRequest const* asked)
{
    switch( asked->kind )
    {
    case MINIMAP_FREE_SPRITE:
        CHECK(asked->sprite == g_held_id);
        ToriDraw_SpriteFree(g_held);
        g_held = NULL;
        g_held_id = 0;
        break;
    case MINIMAP_MAKE_SPRITE:
        CHECK(!g_held);
        CHECK(asked->width == SIZE * 4);
        CHECK(asked->height == SIZE * 4);
        g_held = ToriDraw_SpriteNewFromArgbOwned(asked->pixels, asked->width, asked->height);
        g_held_id = g_next++;
        MiniMap_SetImage(&g_map, g_held_id);
        break;
    case MINIMAP_MEASURE_SPRITE:
        CHECK(asked->sprite == BANK || asked->sprite == ALTAR);
        g_measured++;
        MiniMap_SetIconSize(&g_map, g_icons_are_here ? 15 : 0, g_icons_are_here ? 13 : 0);
        break;
    case MINIMAP_DRAW_COLUMNS:
        g_pieces++;
        MiniMap_DrawColumns(&g_map, &g_ground);
        break;
    case MINIMAP_DRAW_LOCS:
        g_things++;
        MiniMap_FinishImage(&g_map);
        break;
    case MINIMAP_FIND_ICON:
        g_found++;
        MiniMap_SetIconSprite(&g_map, asked->id, asked->id == WORD ? 0 : asked->id);
        break;
    }
}

static void
answer_quick(void)
{
    struct MiniMapRequest asked;

    while( MiniMap_NextRequest(&g_map, &asked) && asked.kind < MINIMAP_DRAW_COLUMNS )
        answer(&asked);
}

static void
answer_all(void)
{
    struct MiniMapRequest asked;

    for( int i = 0; MiniMap_NextRequest(&g_map, &asked); i++ )
    {
        CHECK(i < 1000);
        answer(&asked);
    }
}

/* What the entry of the list has: the marks of a picture whose middle is the tile 16,16. */
static struct UITreeEmitDesc
picture(void)
{
    struct UITreeEmitDesc entry = {
        .kind = UITREE_EMIT_MINIMAP, .x = 10, .y = 10, .w = 150, .h = 150
    };

    MiniMap_BeginDots(&g_map, 16 * 128 + 64, 16 * 128 + 64, 0);
    answer_quick();
    MiniMap_AddIconDots(&g_map, 0);
    MiniMap_FillDrawEntry(&g_map, &entry);
    return entry;
}

static uint32_t
pixel(
    int x,
    int z)
{
    return g_held->pixels_argb[(SIZE - z) * 4 * SIZE * 4 + x * 4] & 0xFFFFFF;
}

static void
test_picture(void)
{
    struct MiniMapRequest asked;
    struct UITreeEmitDesc entry;

    MiniMap_MoveToMap(&g_map, 0, 0, SIZE);
    MiniMap_AddIcon(&g_map, BANK, 20, 16, 0);
    MiniMap_AddIcon(&g_map, WORD, 12, 16, 0);
    MiniMap_AddIcon(&g_map, BANK, 16, 20, 1);
    MiniMap_AddIcon(&g_map, -1, 1, 1, 0);
    MiniMap_AddIcon(&g_map, ALTAR, 16, 12, 0);
    MiniMap_BeginImage(&g_map, &g_ground, 0);
    CHECK(MiniMap_NextRequest(&g_map, &asked));
    CHECK(asked.kind == MINIMAP_DRAW_COLUMNS);
    CHECK(MiniMap_NextRequest(&g_map, &asked));
    CHECK(asked.kind == MINIMAP_DRAW_COLUMNS);
    entry = picture();
    CHECK(entry.scene_id == 0);
    answer_all();
    CHECK(g_pieces == SIZE / 8);
    CHECK(g_things == 1);
    CHECK(g_found == 3);
    CHECK(g_map.image_sprite == g_held_id);
    CHECK(pixel(3, 3) == 0x305010);
    OK("a picture in %d pieces, and each of three elements is asked for once", g_pieces);
    CHECK(g_measured == 0);
    entry = picture();
    CHECK(entry.scene_id == g_held_id);
    CHECK(entry.minimap_dot_count == 0);
    CHECK(g_measured == 3);
    g_icons_are_here = true;
    entry = picture();
    CHECK(entry.minimap_dot_count == 2);
    CHECK(entry.minimap_dots[0].scene_id == BANK);
    CHECK(entry.minimap_dots[0].w == 15);
    CHECK(entry.minimap_dots[1].scene_id == ALTAR);
    g_measured = 0;
    (void)picture();
    CHECK(g_measured == 0);
    OK("the icons of this floor are there once their sprites are, and are measured once");
}

static void
test_door(void)
{
    struct MiniMapWall const door = { RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE, 0, true };
    int const picture_before = g_map.image_sprite;
    struct MiniMapRequest asked;

    MiniMap_ReplaceWall(&g_ground, 5, 6, 0, NULL, &door);
    CHECK(MiniMap_DrawChangedTiles(&g_map, &g_ground));
    MiniMap_ClearChangedTiles(&g_ground);
    CHECK(pixel(5, 6) != 0x305010);
    MiniMap_ReplaceWall(&g_ground, 5, 6, 0, &door, NULL);
    CHECK(MiniMap_DrawChangedTiles(&g_map, &g_ground));
    MiniMap_ClearChangedTiles(&g_ground);
    CHECK(pixel(5, 6) == 0x305010);
    CHECK(g_map.image_sprite == picture_before);
    CHECK(!MiniMap_NextRequest(&g_map, &asked));
    OK("a door's line comes and goes in the picture that is shown");
}

static void
test_another_map(void)
{
    int const before = g_map.image_sprite;
    struct MiniMapRequest asked;

    /* Two maps, one after the other: the first is never whole. */
    MiniMap_MoveToMap(&g_map, 8, 0, SIZE);
    MiniMap_AddIcon(&g_map, ALTAR, 16, 16, 0);
    MiniMap_BeginImage(&g_map, &g_ground, 0);
    CHECK(MiniMap_NextRequest(&g_map, &asked));
    answer(&asked);
    CHECK(picture().scene_id == before);
    CHECK(picture().minimap_dot_count == 0);
    MiniMap_MoveToMap(&g_map, 8, 0, SIZE);
    CHECK(g_map.image_tile_x == -16);
    MiniMap_AddIcon(&g_map, BANK, 16, 16, 0);
    MiniMap_BeginImage(&g_map, &g_ground, 0);
    MiniMap_SetIconSprite(
        &g_map, ALTAR, ALTAR); /* was asked for, and nobody waits for it any more */
    answer_all();
    CHECK(g_map.image_sprite != before);
    CHECK(g_map.image_tile_x == 0);
    CHECK(picture().minimap_dot_count == 1);
    OK("on another map the old picture stays until the new one is whole");
    MiniMap_Reset(&g_map);
    answer_all();
    CHECK(!g_held);
    CHECK(!g_map.image_sprite);
    CHECK(picture().scene_id == 0);
    OK("a session ends: nothing is left of it");
}

int
main(void)
{
    long long before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    before = (long long)ToriMem_LiveTotal();
    MiniMap_Reset(&g_map);
    g_ground = (struct MiniMapGround){ minimap_new(SIZE, SIZE), g_flags, SIZE };
    for( int x = 0; x < SIZE; x++ )
        for( int z = 0; z < SIZE; z++ )
            minimap_set_tile_color(g_ground.walls, x, z, 0, 0x305010, MINIMAP_BACKGROUND);
    test_picture();
    test_door();
    test_another_map();
    MiniMap_Free(&g_map);
    minimap_free(g_ground.walls);
    CHECK((long long)ToriMem_LiveTotal() == before);
    OK("every byte is given back");
    ToriMem_Shutdown();
    printf("minimap_alone: PASS\n");
    return 0;
}
