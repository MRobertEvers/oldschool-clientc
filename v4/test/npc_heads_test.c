/*
 * The head of an npc on a component: IF_SETNPCHEAD_ACTIVE, and what the server changes of him
 * afterwards. With a recording's world and the real cache: `make -C v4 test-npc_heads`.
 */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "engine/uitree_scene_bridge.h"
#include "game/core.h"
#include "game/entity_looks.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/interface_changes.h"
#include "game/world_part.h"
#include "interface/interface.h"
#include "interface/values.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_x_io.h"
#include "scene/scene.h"
#include "streams/rsprot_info.h"
#include "test/recorded_server.h"
#include "test/run_frame.h"
#include "toridraw.h"
#include "toridraw_scene.h"
#include "world/game_world.h"

#include <rscache.h>

#define HEAD (231 << 16 | 2) /* of whoever speaks, in the chat box */

static struct PlatformX_IO* g_px;
static struct GameCore* g_core;
static struct Server g_server;
static uint64_t g_now = 1000000;

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static IoServer g_serves = service_io;

static uint64_t
now_us(void* user)
{
    return g_now;
}

static void
frame(void)
{
    serve(&g_server);
    server_give(&g_server, 1 << 20);
    g_now += 20000;
    run_frame(g_core, g_now, g_now + 20000);
}

/* What NPC_INFO's HEAD_CUSTOM does. NULL: as his type again. */
static void
change_head(
    int slot,
    struct WorldNpcOverrideIn const* head)
{
    struct RS_EntitySync* const sync = &g_core->world->sync;
    struct RsprotInfoOp ops[2] = { { .kind = RSPROT_OP_SET_EXT },
                                   { .kind = RSPROT_OP_HEAD_CUSTOM } };
    int index;

    CHECK(RS_EntitySync_FindNpc(sync, slot, &index, NULL));
    World_NpcSetHeadCustom(g_core->world->root, index, head);
    for( int i = 0; i < sync->active_npc_count; i++ )
        if( sync->active_npcs[i] == slot )
            ops[0].value = (uint64_t)i;
    GameCore_UpdateChangedNpcModels(g_core, WORLDVIEW_ROOT, ops, 2);
}

/* It is written there, and here. */
static bool
shows(
    int32_t node,
    int name)
{
    for( int i = 0; i < 20; i++ )
        frame();
    return Interface_ShownModel(g_core->interface, node) == name &&
           (name < 0 ||
            ToriDraw_SceneModelGet(Scene_ToriDraw(g_core->scene), name).kind != TORIDRAWMK_NONE);
}

static int
custom_name(int slot)
{
    int index;

    CHECK(RS_EntitySync_FindNpc(&g_core->world->sync, slot, &index, NULL));
    return UITREE_SCENE_NPC_HEAD_CUSTOM_BASE |
           (int)World_NpcHeadCustom(
               g_core->world->root, World_EntityPoolGet(&g_core->world->root->entities.npc, index))
               ->serial;
}

/* Somebody who is here and whose type has a head. */
static struct WorldEntity_NPC const*
somebody(void)
{
    struct World_EntityPool const* const npcs = &g_core->world->root->entities.npc;

    for( int i = World_EntityPoolHead(npcs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(npcs, i) )
    {
        struct WorldEntity_NPC const* const npc = World_EntityPoolGet(npcs, i);

        if( npc->npc_id >= 0 && Configs_Npc(g_core->configs, npc->npc_id)->heads_count > 0 )
            return npc;
    }
    CHECK(!"there is one");
    return NULL;
}

static void
test_active_head(void)
{
    struct WorldEntity_NPC const* const npc = somebody();
    int const slot = npc->server_slot;
    int const of_type = UITREE_SCENE_NPC_HEAD_BASE | npc->npc_id;
    int const other[] = { Configs_Npc(g_core->configs, 0)->models[0] };
    struct WorldNpcOverrideIn const another = { .models_sent = true,
                                                .model_count = 1,
                                                .models = other };
    struct WorldNpcOverrideIn const none = { .models_sent = true };
    struct RevPacket packet = { .packet_type = PKT_NAME_IF_SETNPCHEAD_ACTIVE };
    int32_t const node = GameCore_FindComponent(g_core, HEAD);

    CHECK(node >= 0);
    GameCore_OpenInterface(g_core, 162 << 16 | 566, HEAD >> 16, 0);
    packet._if_setnpchead_active.component_id = HEAD;
    packet._if_setnpchead_active.index = slot;
    CHECK(GameCore_HandleInterfacePacket(g_core, &packet));
    CHECK(shows(node, of_type));
    OK("an npc's head: his type's");

    change_head(slot, &another);
    CHECK(custom_name(slot) != of_type);
    CHECK(shows(node, custom_name(slot)));
    OK("the server gives him another: it is shown there");
    change_head(slot, &none);
    CHECK(shows(node, -1));
    OK("it takes his head: nothing is shown");
    change_head(slot, NULL);
    CHECK(shows(node, of_type));
    OK("and gives it back");

    change_head(slot, &another);
    CHECK(GameCore_HandleInterfacePacket(g_core, &packet));
    CHECK(shows(node, custom_name(slot)));
    OK("one who had it already when the packet came");

    GameCore_ShowModelOnComponent(g_core, node, COMPONENT_SHOWS_MODEL, other[0]);
    change_head(slot, NULL);
    CHECK(shows(node, other[0]));
    OK("something else is put there: it stays, whatever he looks like");
}

int
main(void)
{
    static struct GameConfig const config = { .manifest_path = MANIFEST,
                                              .user = "somebody",
                                              .password = "something",
                                              .canvas_width = 765,
                                              .canvas_height = 503 };
    static struct GameHost host = { .now_us = now_us };
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;

    (void)send_named; /* recorded_server.h has more than this test needs */
    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk || !recording_open(0) )
    {
        printf("npc_heads: FAIL, no cache.osrs243 or no recording: nothing was tested\n");
        return 1;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);
    host.store = g_px;
    g_core = GameCore_New(&config, &host);
    server_start(&g_server, g_core);
    for( int i = 0; i < 2000 && !g_server.logged_in_as; i++ )
        frame();
    CHECK(g_server.logged_in_as);
    for( int tick = 0; tick < 12; tick++ )
    {
        send_tick(&g_server, tick);
        for( int i = 0; i < 30; i++ )
            frame();
    }
    CHECK(g_core->picture.world);
    CHECK(GameWorld_LocalPlayer(g_core->world));
    test_active_head();
    free_game(g_core);
    server_stop(&g_server);
    RsproxRecording_Free(&g_rec);
    PlatformX_IO_Free(g_px);
    printf("npc_heads: ok\n");
    return 0;
}
