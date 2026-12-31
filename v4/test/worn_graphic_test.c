/*
 * A graphic round an actor (Entangle's roots, where it strikes), as the software renderer draws it
 * by each word of [features] actor_spotanims (revconfig/README.md): `make -C v4 test-worn_graphic`.
 * In a cache of 2004 (test/cache_2004.h), on a map of Lumbridge.
 *
 * V4_PICTURES=DIR writes the pictures there.
 */
#include "game/entity_model_changes.h"
#include "game/gameframe_changes.h"
#include "game/paint.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/rev/revpacket.h"
#include "painter/world_painter.h"
#include "scene/scene.h"
#include "toridraw_element_id.h"
#include "world/game_world.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

#define GAME_2004_RENDERER "soft"
#include "test/game_2004.h"

enum
{
    TILE = 52, /* where the player stands on the map, east and north */
    PID = 2047,
    ENTANGLE = 179, /* where they strike; the server puts both this high */
    BIND = 181,
    HIGH = 92,
    WIDTH = 765,
    HEIGHT = 503,
    PIXELS = WIDTH * HEIGHT
};

static uint64_t g_now;

static void
run_one_frame(void)
{
    g_now += 20000;
    (void)PlatformX_CollectInput(
        g_px, GameCore_CommandBus(g_core), GameCore_GetNetwork(g_core), GameCore_GetCycle(g_core));
    run_frame(g_core, g_now, g_now + 20000);
}

/* ---- the player ---- */

static uint8_t g_info[64];
static int g_bits;

static void
put_bits(
    int count,
    int value)
{
    for( int i = count - 1; i >= 0; i--, g_bits++ )
        if( value >> i & 1 )
            g_info[g_bits / 8] |= (uint8_t)(0x80 >> g_bits % 8);
}

/* PLAYER_INFO: the local player stands on their tile, a man in the clothes of a new account. */
static void
place_player(void)
{
    static int const k_kits[12] = { -1, -1, -1, -1, 18, -1, 26, 36, 0, 33, 42, 10 };
    int start;

    put_bits(1, 1);
    put_bits(2, 3);
    put_bits(2, 0);
    put_bits(7, TILE);
    put_bits(7, TILE);
    put_bits(1, 1);
    put_bits(1, 1); /* how they look comes behind */
    put_bits(8, 0);
    put_bits(11, 2047);
    g_bits = (g_bits + 7) / 8 * 8;
    put_bits(8, 1);
    start = g_bits / 8;
    put_bits(8, 0);
    put_bits(16, 0);
    for( int i = 0; i < 12; i++ )
        k_kits[i] < 0 ? put_bits(8, 0) : put_bits(16, 256 + k_kits[i]);
    for( int i = 0; i < 5; i++ )
        put_bits(8, 0);
    for( int i = 0; i < 7; i++ )
        put_bits(16, i == 0 ? 808 : 0xffff);
    for( int i = 0; i < 4; i++ )
        put_bits(16, i == 3 ? 1 : 0); /* their name */
    put_bits(8, 3);
    if( strcmp(old_revision(), "289") == 0 )
        put_bits(16, 0);
    g_info[start] = (uint8_t)(g_bits / 8 - start - 1);
    GameCore_ApplyPlayerInfo(g_core, g_info, g_bits / 8);
    CHECK(GameWorld_LocalPlayer(g_core->world));
}

static void
load_map(void)
{
    struct RevPacket packet = { .packet_type = PKT_NAME_REBUILD_NORMAL };
    uint64_t const until = PlatformWindow_Ticks64() + 60000;

    packet._map_rebuild = (struct PktMapRebuild){ .zonex = 402, .zonez = 402 };
    CHECK(GameCore_HandleWorldPacket(g_core, &packet));
    while( !GameWorld_HasMap(g_core->world, WORLDVIEW_ROOT) )
    {
        run_one_frame();
        CHECK(PlatformWindow_Ticks64() < until);
    }
}

static struct WorldEntity_Player*
get_player(void)
{
    return (struct WorldEntity_Player*)GameWorld_LocalPlayer(g_core->world);
}

static void
put_graphic(
    int slot,
    int graphic,
    int height)
{
    GameCore_SetActorSpotanim(
        g_core,
        false,
        &(struct PktEntitySpotanimSpecific){ .index = GameWorld_LocalPid(g_core->world),
                                             .slot = slot,
                                             .id = graphic,
                                             .height = height });
}

/* Until its model and its sequence are here, and it is at this frame. */
static void
run_to_frame(
    int at,
    int frame)
{
    for( int i = 0; get_player()->spotanims.items[at].frame < frame; i++ )
    {
        run_one_frame();
        CHECK(i < 1000);
        CHECK(get_player()->spotanims.items[at].id >= 0);
    }
}

/* ---- pictures of one moment ---- */

static void
set_word(enum ToriRS_ActorSpotanims word)
{
    ((struct Revision*)g_core->revision)->actor_spotanims = word;
}

static int*
draw_picture(char const* name)
{
    int* const pixels = ToriMem_Calloc(ToriMem_Process(), PIXELS, sizeof(*pixels));
    char const* const dir = getenv("V4_PICTURES");

    CHECK(pixels);
    g_core->picture_dirty = true;
    GameCore_PaintPicture(g_core);
    CHECK(g_core->picture.world_order);
    PlatformX_PresentPicture(g_px, GameCore_GetPicture(g_core));
    CHECK(PlatformX_ReadPicture(g_px, pixels, WIDTH, HEIGHT));
    if( dir )
    {
        char path[1024];
        int width;
        int height;

        snprintf(path, sizeof(path), "%s/%s.png", dir, name);
        CHECK(PlatformX_SaveScreenshot(g_px, path, &width, &height));
    }
    return pixels;
}

static uint32_t
get_merge_count(void)
{
    return Scene_GetCounts(g_core->scene).merges;
}

static void
test_picture(void)
{
    struct WorldEntity_Player* const player = get_player();
    int* ground;
    int* body;
    int* separate;
    int* merged;
    int behind = 0;
    int before = 0;
    int beside = 0;

    set_word(TORIRS_ACTOR_SPOTANIMS_SEPARATE);
    put_graphic(0, ENTANGLE, HIGH);
    run_to_frame(0, 8);
    player->hidden = true;
    ground = draw_picture("ground");
    player->hidden = false;
    player->spotanims.count = 0;
    body = draw_picture("body");
    player->spotanims.count = 1;
    separate = draw_picture("separate");
    CHECK(get_merge_count() == 0);
    set_word(TORIRS_ACTOR_SPOTANIMS_MERGED);
    merged = draw_picture("merged");
    CHECK(get_merge_count() == 1);
    for( int i = 0; i < PIXELS; i++ )
    {
        if( body[i] == ground[i] )
        {
            beside += separate[i] != ground[i];
            CHECK(merged[i] == separate[i]);
            continue;
        }
        behind += separate[i] != body[i] && merged[i] == body[i];
        before += merged[i] != body[i];
    }
    printf(
        "     of the graphic %d pixels are beside the body, %d before it, %d behind it\n",
        beside,
        before,
        behind);
    CHECK(beside > 20);
    CHECK(before > 20);
    CHECK(behind > 20);
    printf("ok   merged: the far half is behind the body, and all else is the same\n");

    set_word(TORIRS_ACTOR_SPOTANIMS_SEPARATE_WITH_DEPTH);
    ToriMem_Free(ToriMem_Process(), separate);
    separate = draw_picture("separate_with_depth");
    CHECK(memcmp(separate, merged, PIXELS * sizeof(*merged)) == 0);
    ToriMem_Free(ToriMem_Process(), separate);
    g_core->features.renderer.has_depth_test = true;
    separate = draw_picture("separate_with_depth_tested");
    g_core->features.renderer.has_depth_test = false;
    CHECK(memcmp(separate, merged, PIXELS * sizeof(*merged)) != 0);
    CHECK(get_merge_count() == 1);
    printf("ok   separate_with_depth: merged for who tests no depth, and only for them\n");
    ToriMem_Free(ToriMem_Process(), ground);
    ToriMem_Free(ToriMem_Process(), body);
    ToriMem_Free(ToriMem_Process(), separate);
    ToriMem_Free(ToriMem_Process(), merged);
}

/* ---- how often, and until when ---- */

/* The model that the list names for the player. */
static struct ToriDraw_Model const*
find_listed_model(void)
{
    struct PaintersBuffer const* const list = g_core->picture.world_order;
    struct EntityModel const* const look =
        EntityModels_FindModel(&g_core->world->entity_models, get_player()->element_id);

    CHECK(look);
    for( int i = 0; i < list->command_count; i++ )
    {
        struct PaintersElementCommand const* const at = &list->commands[i];
        struct ToriDraw_ModelHandle model;
        struct ToriDraw_Position place;

        if( at->_bf_kind == PNTR_CMD_ELEMENT &&
            at->_entity._bf_entity_kind == WORLD_PAINTER_ENTITY >> TORIDRAW_ELEMENT_KIND_SHIFT &&
            (int)at->_entity._bf_entity == look->number )
        {
            CHECK(Scene_FindInstance(g_core->scene, at->_element_id, &model, &place));
            return ToriDraw_ModelRead(model);
        }
    }
    CHECK(!"the player is seen");
    return NULL;
}

static int
count_body_vertices(void)
{
    struct EntityModel const* const look =
        EntityModels_FindModel(&g_core->world->entity_models, get_player()->element_id);

    return ToriDraw_ModelRead(Scene_GetAsset(g_core->scene, look->shown_asset)->model)
        ->vertex_count;
}

static void
test_lifetime(void)
{
    int const body = count_body_vertices();
    int const height = GameCore_GetEntityHeight(g_core, get_player()->element_id);
    int one;
    uint32_t merges;

    ToriMem_Free(ToriMem_Process(), draw_picture("again"));
    merges = get_merge_count();
    one = find_listed_model()->vertex_count;
    CHECK(one > body);
    ToriMem_Free(ToriMem_Process(), draw_picture("again"));
    CHECK(get_merge_count() == merges);
    printf("ok   the same moment again: nothing is merged anew\n");

    put_graphic(1, BIND, 6 * HIGH);
    run_to_frame(1, 1);
    ToriMem_Free(ToriMem_Process(), draw_picture("two"));
    if( get_player()->spotanims.items[0].id >= 0 )
        CHECK(find_listed_model()->vertex_count > one);
    CHECK(-find_listed_model()->bounds_cylinder.min_y > height);
    CHECK(GameCore_GetEntityHeight(g_core, get_player()->element_id) <= height + 8);
    printf("ok   a second one, higher up: all are one model, and the body is as high as before\n");

    for( int i = 0; get_player()->spotanims.items[1].id >= 0; i++ )
    {
        run_one_frame();
        CHECK(i < 1000);
    }
    ToriMem_Free(ToriMem_Process(), draw_picture("ended"));
    CHECK(find_listed_model()->vertex_count == body);
    merges = get_merge_count();
    for( int i = 0; i < 100; i++ )
        run_one_frame();
    CHECK(get_merge_count() == merges);
    printf("ok   they have ended: it is the body alone, and nothing is merged any more\n");
}

static void
measure_cost(void)
{
    struct timespec from;
    struct timespec to;
    uint32_t merges;
    uint64_t ns;
    intptr_t bytes;

    put_graphic(0, ENTANGLE, HIGH);
    run_to_frame(0, 2);
    ToriMem_Free(ToriMem_Process(), draw_picture("again"));
    {
        SceneId pair[2] = {
            EntityModels_FindModel(&g_core->world->entity_models, get_player()->element_id)
                ->instance,
            EntityModels_FindModel(
                &g_core->world->entity_models, get_player()->spotanims.items[0].element_id)
                ->instance
        };

        bytes = ToriMem_LiveTotal();
        merges = get_merge_count();
        clock_gettime(CLOCK_MONOTONIC, &from);
        for( int i = 0; i < 2000; i++ )
        {
            (void)Scene_MergePosedInstances(g_core->scene, pair[0], NULL, 0);
            (void)Scene_MergePosedInstances(g_core->scene, pair[0], &pair[1], 1);
        }
        clock_gettime(CLOCK_MONOTONIC, &to);
        /* Nobody has read the commands meanwhile, so none is freed. */
        bytes = ToriMem_LiveTotal() - bytes;
        CHECK(get_merge_count() == merges + 2000);
    }
    ns = (uint64_t)(to.tv_sec - from.tv_sec) * 1000000000u + (uint64_t)to.tv_nsec -
         (uint64_t)from.tv_nsec;
    ToriMem_Free(ToriMem_Process(), draw_picture("again"));
    printf(
        "     %d vertices, %d faces: merged in %.1f us, %d bytes\n",
        find_listed_model()->vertex_count,
        find_listed_model()->face_count,
        (double)ns / 2000 / 1000,
        (int)(bytes / 2000));
}

int
main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("TORIRS_WINDOW_HIDDEN", "1", 1);
    setenv("SDL_AUDIODRIVER", "dummy", 1);
    ToriMem_Init();
    ToriMem_InstallAll();
    start_game();
    CHECK(g_core->revision->actor_spotanims == TORIRS_ACTOR_SPOTANIMS_MERGED);
    g_now = PlatformX_NowUs(g_px);
    Title_Close(&g_core->title);
    GameCore_CreateGameframe(g_core); /* as after a login */
    load_map();
    place_player();
    for( int i = 0; i < 100; i++ )
        run_one_frame();
    test_picture();
    test_lifetime();
    measure_cost();
    end_game();
    printf("worn_graphic: PASS\n");
    return 0;
}
