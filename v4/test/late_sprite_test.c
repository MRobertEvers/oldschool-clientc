/*
 * A sprite whose file comes late: until it is there the component shows what it had, or nothing if
 * it had nothing. The game as it is, with the real cache, whose answers this test holds back.
 */
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/interface_changes.h"
#include "interface/interface.h"
#include "interface/interface_internal.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_x_io.h"
#include "scene/scene.h"
#include "test/recorded_server.h"
#include "test/run_frame.h"

#include <rscache.h>

/* Graphics that no interface here shows. */
#define FIRST 200
#define SECOND 1100
#define THIRD 1101
#define FOURTH 1102
#define NONE 30000 /* the cache has it not */
#define TOP 548

static struct PlatformX_IO* g_px;
static bool g_holds; /* what is asked for is not answered */
static struct ToriRS_IOItem* g_asked[256];
static int g_asked_count;
static struct GameCore* g_core;
static struct Server g_server;
static int g_frame;

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    if( !g_holds )
        PlatformX_IO_Process(g_px, door);
    for( int i = 0; g_holds && i < door->active_count; i++ )
    {
        CHECK(g_asked_count < 256);
        door->active[i]->pending = 1;
        g_asked[g_asked_count++] = door->active[i];
    }
}

static void
answer(void)
{
    struct ToriRS_IODoor door = { .active = g_asked, .active_count = g_asked_count };

    CHECK(g_asked_count > 0);
    for( int i = 0; i < g_asked_count; i++ )
        g_asked[i]->pending = 0;
    PlatformX_IO_Process(g_px, &door);
    g_asked_count = 0;
    g_holds = false;
}

static uint64_t
no_clock(void* user)
{
    CHECK(!"a frame-locked run reads no clock");
    return 0;
}

static IoServer g_serves = service_io;
static struct GameHost g_host = { .now_us = no_clock };

static struct Revision* g_revision; /* of all the games here */

static void
frames(int count)
{
    for( ; count > 0; count-- )
    {
        uint64_t const at = 1 + (uint64_t)g_frame++ * 20000;

        serve(&g_server);
        server_give(&g_server, server_waiting(&g_server));
        run_frame(g_core, at, at + 20000);
    }
}

static void
log_in(void)
{
    struct GameConfig const config = {
        .revision = g_revision,
        .user = "replay",
        .password = "replay",
        .canvas_width = 1066,
        .canvas_height = 523,
        .frame_locked = true,
    };

    g_core = GameCore_New(&config, &g_host);
    server_start(&g_server, g_core);
    for( int i = 0; i < 400 && !Session_IsInGame(g_core->session); i++ )
        frames(1);
    CHECK(Session_IsInGame(g_core->session));
}

/* A component of the open interface that is a picture and is in the list. */
static int
some_sprite(int nth)
{
    struct UITreeEmitBuffer const* const list = g_core->picture.interface_list;
    struct UITree const* const tree = Interface_GetTree(g_core->interface);

    CHECK(list);
    for( int i = 0; i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_SPRITE &&
            UITree_CompType(tree, list->cmds[i].node_index) == UIELEM_RS_GRAPHIC && nth-- == 0 )
            return list->cmds[i].node_index;
    CHECK(!"no such component");
    return -1;
}

static SceneId
listed(int node)
{
    struct UITreeEmitBuffer const* const list = g_core->picture.interface_list;

    for( int i = 0; i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_SPRITE && list->cmds[i].node_index == node )
            return list->cmds[i].scene_id;
    return -1;
}

static SceneId
put(
    int node,
    int graphic)
{
    int const id = GameCore_LockComponentSprite(g_core, graphic);

    CHECK(UITree_SetGraphicAt(Interface_GetTree(g_core->interface), node, id, 0));
    return id;
}

static bool
there(SceneId id)
{
    return Scene_GetAsset(g_core->scene, id) != NULL;
}

static bool
is_held(SceneId id)
{
    for( int asset = 0; (asset = Interface_NextAsset(g_core->interface, asset)); )
        if( asset == id )
            return true;
    return false;
}

static void
test_late(void)
{
    int const node = some_sprite(0);
    int const other = some_sprite(1);
    SceneId const first = put(node, FIRST);
    SceneId second;
    SceneId third;
    uint32_t lists;

    frames(50);
    CHECK(there(first));
    CHECK(listed(node) == first);

    g_holds = true;
    second = put(node, SECOND);
    frames(5);
    CHECK(!there(second));
    CHECK(listed(node) == first);
    /* The list is made anew while it waits, and what nobody shows is let go. */
    (void)put(other, FIRST);
    g_core->interface->assets.scan_is_due = true;
    lists = g_core->interface->assets.list_count;
    frames(5);
    CHECK(g_core->interface->assets.list_count > lists);
    CHECK(listed(node) == first);
    CHECK(there(first));
    CHECK(is_held(first));
    CHECK(is_held(second));
    OK("a sprite whose file is on its way: the one before it stays");

    /* Another one is wanted before the second has come. */
    third = put(node, THIRD);
    frames(5);
    CHECK(listed(node) == first);
    lists = g_core->interface->assets.list_count;
    answer();
    for( int i = 0; i < 5 && listed(node) != third; i++ )
        frames(1);
    CHECK(there(third));
    CHECK(listed(node) == third);
    CHECK(g_core->interface->assets.list_count == lists);
    CHECK(g_core->interface->assets.pending_count == 0);
    OK("it is there: the picture has it, and no new list was made for that");

    g_core->interface->assets.scan_is_due = true;
    frames(2);
    CHECK(!is_held(second));
    OK("what is not wanted any more is let go");

    second = put(node, NONE);
    frames(50);
    CHECK(Scene_IsMissing(g_core->scene, second));
    CHECK(listed(node) == second);
    CHECK(g_core->interface->assets.pending_count == 0);
    OK("one that the cache has not: nothing, and nobody waits for it");
}

static void
test_nothing_before(void)
{
    int const node = some_sprite(0);
    SceneId fourth;

    CHECK(UITree_SetGraphicAt(Interface_GetTree(g_core->interface), node, -1, 0));
    frames(2);
    CHECK(listed(node) <= 0);
    g_holds = true;
    fourth = put(node, FOURTH);
    frames(5);
    CHECK(!there(fourth));
    CHECK(listed(node) == fourth); /* of which nothing is seen */
    answer();
    frames(50);
    CHECK(there(fourth));
    CHECK(listed(node) == fourth);
    OK("a component that had none shows nothing until it is there");
}

int
main(void)
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    long long before;

    (void)send_named; /* recorded_server.h has more than this test needs */
    (void)send_tick;
    setvbuf(stdout, NULL, _IOLBF, 0);
    setenv("TORIRS_MES", "0", 1);
    ToriMem_Init();
    ToriMem_InstallAll();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("late_sprite: SKIPPED, there is no cache.osrs243\n");
        return 0;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    g_host.v3_io = g_px;
    PlatformX_IO_InitDat2Disk(g_px, disk);
    CHECK(recording_open(0));

    before = (long long)ToriMem_LiveTotal();
    g_revision = load_revision(MANIFEST);
    log_in();
    GameCore_OpenInterface(g_core, -1, TOP, 0);
    frames(50);
    test_late();
    test_nothing_before();
    free_game(g_core);
    server_stop(&g_server);
    Revision_Free(g_revision);
    ToriMem_PagePoolRelease();
    CHECK((long long)ToriMem_LiveTotal() == before);
    OK("every byte is given back");

    RsproxRecording_Free(&g_rec);
    PlatformX_IO_Free(g_px);
    RSCache_Dat2DiskFree(disk);
    ToriMem_Shutdown();
    printf("late_sprite: PASS\n");
    return 0;
}
