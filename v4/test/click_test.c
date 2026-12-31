/*
 * What is under the pointer, and what a click there does: `make -C v4 test-click`. A recording's
 * world as it stands after its login; nobody draws it, but the CommandList is the one that a
 * renderer would walk. That the same clicks send the same packets as v3 is
 * v4/tools/compare_clicks.py's.
 */
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/world_part.h"
#include "interface/interface.h"
#include "mem/torirs_mem_libs.h"
#include "painters/painters.h"
#include "platform/platform_x_io.h"
#include "recorded_server.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "toridraw.h"
#include "world/game_world.h"

#include <time.h>

#define STRIDE 16 /* pixels between two pointers */

static struct PlatformX_IO* g_px;
static uint64_t g_now = 1000000;

static uint64_t
now_us(void* user)
{
    return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000u;
}

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static void
use_scene(
    void* user,
    struct ToriDraw_Scene* scene)
{}

static void
frame(
    struct GameCore* core,
    struct Server* server)
{
    serve(server);
    server_give(server, 1 << 20);
    g_now += 20000;
    GameCore_Step(core, g_now, g_now + 20000);
    GameCore_EndFrame(core, g_now + 20000);
}

/* Without a frame: the world stands still. */
static void
point_at(
    struct GameCore* core,
    int x,
    int y)
{
    LibToriRS_Input_PushMouseMove(core->device.input, x, y);
    GameCore_Pick(core);
}

static unsigned long long
sum_of_locs(struct GameCore* core)
{
    struct World_EntityPool* const all = &core->world->root->entities.scenery;
    unsigned long long sum = 14695981039346656037ull;

    for( int i = World_EntityPoolHead(all); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(all, i) )
        sum = (sum ^
               (unsigned)((struct WorldEntity_Scenery*)World_EntityPoolAt(all, i))->element_id) *
              1099511628211ull;
    return sum;
}

static int
far_of(
    struct GameCore* core,
    int x,
    int z)
{
    int const dx = x - (core->picture.frame.cam_x >> 7);
    int const dz = z - (core->picture.frame.cam_z >> 7);

    return dx * dx + dz * dz;
}

struct Counts
{
    int points;
    int ground;
    int locs;
    int npcs;
    int players;
};

/* Each that is found is there, under its own EntityId; and the nearest ground is the last. */
static void
check_picks(
    struct GameCore* core,
    struct Counts* counts)
{
    struct Picked const* const picked = &core->picked;
    struct World_Picked const* ground = NULL;
    int view;

    for( int i = 0; i < picked->set.count; i++ )
    {
        struct World_Picked const* const it = &picked->set.items[i];
        struct WorldEntity_Scenery const* loc;

        switch( it->type )
        {
        case WORLD_PICK_TERRAIN:
            counts->ground++;
            ground = it;
            break;
        case WORLD_PICK_SCENERY:
            counts->locs++;
            CHECK(picked->locs[i] > 0);
            loc = GameCore_FindLoc(core, picked->locs[i], &view);
            CHECK(loc);
            CHECK(loc->element_id == picked->locs[i]);
            CHECK(loc->grid_position.x == it->tile_x);
            CHECK(loc->grid_position.z == it->tile_z);
            CHECK(loc->interactive);
            break;
        case WORLD_PICK_NPC:
            counts->npcs++;
            CHECK(World_NpcGetByElementId(core->world->root, it->element_id, NULL));
            break;
        case WORLD_PICK_PLAYER:
            counts->players++;
            CHECK(World_PlayerGetByElementId(core->world->root, it->element_id));
            break;
        default:
            break;
        }
    }
    CHECK(!ground == !picked->tile.hover_tile_valid);
    if( ground ) /* the menu walks to the last one: every tile has to be in the set */
        CHECK(
            ground->tile_x == picked->tile.hover_tile_x &&
            ground->tile_z == picked->tile.hover_tile_z);
}

static void
test_picks(struct GameCore* core)
{
    struct UITreeEmitDesc const view = core->picture.view;
    unsigned long long const locs = sum_of_locs(core);
    struct Counts counts = { 0 };
    uint64_t took = 0;
    uint64_t longest = 0;

    for( int y = view.y + 1; y < view.y + view.h; y += STRIDE )
        for( int x = view.x + 1; x < view.x + view.w; x += STRIDE )
        {
            uint64_t const from = now_us(NULL);
            uint64_t us;

            point_at(core, x, y);
            us = now_us(NULL) - from;
            took += us;
            longest = us > longest ? us : longest;
            counts.points++;
            check_picks(core, &counts);
        }
    CHECK(counts.points > 100);
    CHECK(counts.ground > counts.points / 4);
    CHECK(counts.locs > 20);
    CHECK(counts.npcs + counts.players > 0);
    CHECK(sum_of_locs(core) == locs); /* what was lent was taken back */
    OK("%d pointers: %d x ground, %d locs, %d npcs, %d players; %.0f us each, %.0f the longest",
       counts.points,
       counts.ground,
       counts.locs,
       counts.npcs,
       counts.players,
       (double)took / counts.points,
       (double)longest);
}

static int
by_number(
    void const* a,
    void const* b)
{
    return *(int const*)a - *(int const*)b;
}

/* A renderer that tests depth has the same list in no order: the same things are found, and the
 * nearest ground is no farther. */
static void
test_no_order(struct GameCore* core)
{
    struct UITreeEmitDesc const view = core->picture.view;
    struct PaintersBuffer* const list = core->listed;
    int compared = 0;

    for( int y = view.y + 5; y < view.y + view.h; y += STRIDE * 3 )
        for( int x = view.x + 5; x < view.x + view.w; x += STRIDE * 3 )
        {
            int in_order[WORLD_PICKSET_MAX];
            int found[WORLD_PICKSET_MAX];
            struct ToriRS_PickResult nearest;
            int count;

            point_at(core, x, y);
            nearest = core->picked.tile;
            count = core->picked.set.count;
            for( int i = 0; i < count; i++ )
                in_order[i] = core->picked.set.items[i].element_id;
            for( int i = 0; i < list->command_count / 2; i++ )
            {
                struct PaintersElementCommand const one = list->commands[i];

                list->commands[i] = list->commands[list->command_count - 1 - i];
                list->commands[list->command_count - 1 - i] = one;
            }
            core->features.renderer.tests_depth = true;
            point_at(core, x, y);
            core->features.renderer.tests_depth = false;
            for( int i = 0; i < list->command_count / 2; i++ )
            {
                struct PaintersElementCommand const one = list->commands[i];

                list->commands[i] = list->commands[list->command_count - 1 - i];
                list->commands[list->command_count - 1 - i] = one;
            }
            CHECK(core->picked.set.count == count);
            for( int i = 0; i < count; i++ )
                found[i] = core->picked.set.items[i].element_id;
            qsort(in_order, (size_t)count, sizeof(int), by_number);
            qsort(found, (size_t)count, sizeof(int), by_number);
            CHECK(memcmp(in_order, found, (size_t)count * sizeof(int)) == 0);
            CHECK(core->picked.tile.hover_tile_valid == nearest.hover_tile_valid);
            if( !nearest.hover_tile_valid )
                continue;
            CHECK(
                far_of(core, core->picked.tile.hover_tile_x, core->picked.tile.hover_tile_z) <=
                far_of(core, nearest.hover_tile_x, nearest.hover_tile_z));
            compared++;
        }
    CHECK(compared > 10);
    OK("the list turned round, as for a renderer that tests depth: %d pointers, the same",
       compared);
}

/* ---- clicks ---- */

static void
button(
    struct GameCore* core,
    struct Server* server,
    int which,
    int x,
    int y)
{
    (void)CmdBus_PushMouseMove(GameCore_CommandBus(core), x, y);
    frame(core, server);
    (void)CmdBus_PushMouseButton(
        GameCore_CommandBus(core), TORIRS_CMD_INPUT_MOUSE_DOWN, (uint8_t)which, x, y);
    frame(core, server);
    (void)CmdBus_PushMouseButton(
        GameCore_CommandBus(core), TORIRS_CMD_INPUT_MOUSE_UP, (uint8_t)which, x, y);
    frame(core, server);
}

/* A place of the world that has ground alone. */
static bool
find_ground(
    struct GameCore* core,
    int* x,
    int* y)
{
    struct UITreeEmitDesc const view = core->picture.view;

    for( *y = view.y + view.h / 2; *y < view.y + view.h; *y += STRIDE )
        for( *x = view.x + 20; *x < view.x + view.w; *x += STRIDE )
        {
            bool alone = GameCore_IsPointerOverWorld(core, *x, *y);

            point_at(core, *x, *y);
            for( int i = 0; i < core->picked.set.count; i++ )
                alone &= core->picked.set.items[i].type == WORLD_PICK_TERRAIN;
            if( alone && core->picked.tile.hover_tile_valid )
                return true;
        }
    return false;
}

static void
test_clicks(
    struct GameCore* core,
    struct Server* server)
{
    struct UIMinimenu const* const menu = &core->pointer.minimenu;
    int sent;
    int x;
    int y;

    CHECK(find_ground(core, &x, &y));
    frame(core, server);
    sent = server->sent_in_game;
    CHECK(!UICross_IsActive(&core->click_mark));
    button(core, server, TORIRSM_LEFT, x, y);
    frame(core, server);
    CHECK(server->sent_in_game - sent >= 7); /* MOVE_GAMECLICK; a keepalive is one byte */
    CHECK(UICross_IsActive(&core->click_mark));
    CHECK(core->click_mark.mode == UI_CROSS_WALK);
    CHECK(core->minimap.view.flag_tile_x >= 0);
    OK("a click on the ground: one packet, its mark, and the flag");

    button(core, server, TORIRSM_RIGHT, x, y);
    CHECK(menu->visible);
    CHECK(menu->option_count >= 2);
    CHECK(strcmp(menu->options[0].text, "Cancel") == 0);
    CHECK(menu->x >= 0);
    CHECK(menu->x + menu->width <= core->config.canvas_width);
    CHECK(menu->y + menu->height <= core->config.canvas_height);
    sent = server->sent_in_game;
    button(
        core,
        server,
        TORIRSM_LEFT,
        menu->x + menu->width / 2,
        UIMinimenu_OptionY(menu, 0)); /* Cancel */
    frame(core, server);
    CHECK(!menu->visible);
    CHECK(server->sent_in_game - sent <= 4);
    button(core, server, TORIRSM_RIGHT, x, y);
    CHECK(menu->visible);
    GameCore_CloseMenu(core);
    CHECK(!menu->visible);
    OK("a right click: the menu, inside the canvas; \"Cancel\" sends nothing");
}

/* An item is there for the hand before it is there for the eye. */
static void
test_unseen_item(
    struct GameCore* core,
    struct Server* server)
{
    struct World* const world = core->world->root;
    struct PktObjAdd const item = { .obj_id = 526, .count = 1 };
    struct Picked const* const picked = &core->picked;
    int before = 0;
    int after = 0;
    int x;
    int y;

    CHECK(find_ground(core, &x, &y));
    for( int i = 0; i < picked->set.count; i++ )
        before += picked->set.items[i].type == WORLD_PICK_OBJSTACK;
    GameCore_AddItem(
        core,
        (struct GameWorldTile){ .view = WORLDVIEW_ROOT,
                                .x = world->_base_tile_x + picked->tile.hover_tile_x,
                                .z = world->_base_tile_z + picked->tile.hover_tile_z,
                                .level = GameWorld_PlayerFloor(core->world) },
        &item,
        0);
    point_at(core, x, y);
    for( int i = 0; i < picked->set.count; i++ )
        after += picked->set.items[i].type == WORLD_PICK_OBJSTACK;
    CHECK(before == 0);
    CHECK(after == 1);
    OK("an item whose picture is not here yet can be taken");
}

int
main(void)
{
    static struct GameConfig const config = { .manifest_path = MANIFEST,
                                              .user = "somebody",
                                              .password = "something",
                                              .canvas_width = 765,
                                              .canvas_height = 503 };
    static struct SceneRenderer const nobody = { 0 };
    static struct GameHost host = {
        .service_io = service_io, .now_us = now_us, .renderer = &nobody, .use_scene = use_scene
    };
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    struct Server server;
    struct GameCore* core;

    (void)send_named; /* recorded_server.h has more than this test needs */
    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk || !recording_open(0) )
    {
        printf("click: FAIL, there is no cache.osrs243 or no recording: nothing was tested\n");
        return 1;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);
    host.store = g_px;
    core = GameCore_New(&config, &host);
    server_start(&server, core->session);
    for( int i = 0; i < 2000 && !server.logged_in_as; i++ )
        frame(core, &server);
    CHECK(server.logged_in_as);
    for( int tick = 0; tick < 12; tick++ )
    {
        send_tick(&server, tick);
        for( int i = 0; i < 30; i++ )
            frame(core, &server);
    }
    CHECK(core->picture.world);
    CHECK(core->picture.view.kind == UITREE_EMIT_WORLD);
    test_picks(core);
    test_no_order(core);
    test_clicks(core, &server);
    test_unseen_item(core, &server);
    GameCore_Free(core);
    server_stop(&server);
    RsproxRecording_Free(&g_rec);
    PlatformX_IO_Free(g_px);
    printf("click: ok\n");
    return 0;
}
