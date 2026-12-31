/*
 * What the server changes of how an npc looks: his head on a component (IF_SETNPCHEAD_ACTIVE, and
 * HEAD_CUSTOM afterwards), and his body in the world, by the bytes of an NPC_INFO of revision 243
 * (BODY_CUSTOMISATION_V4, TRANSFORMATION). With a recording's world and the real cache: `make -C v4
 * test-npc_heads`.
 */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "engine/uitree_scene_bridge.h"
#include "game/core.h"
#include "game/entity_model_changes.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/interface_changes.h"
#include "game/world_changes.h"
#include "interface/component_values.h"
#include "interface/interface.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_x_io.h"
#include "rsprot_buf.h"
#include "scene/scene.h"
#include "test/recorded_server.h"
#include "test/run_frame.h"
#include "toridraw.h"
#include "toridraw_scene.h"
#include "world/entities.h"
#include "world/entity_models.h"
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

/* What NPC_INFO's HEAD_CUSTOM does (that it is noted: actors_test.c). NULL: as his type again. */
static void
change_head(
    int slot,
    struct WorldNpcOverrideIn const* head)
{
    struct RS_EntitySync* const sync = &g_core->world->sync;
    int index;

    CHECK(RS_EntitySync_FindNpc(sync, slot, &index, NULL));
    World_NpcSetHeadCustom(g_core->world->root, index, head);
    GameCore_UpdateActiveNpcHeads(g_core, GameWorld_FindNpc(g_core->world, slot));
}

/* It is written there, and here. */
static bool
shows(
    int32_t node,
    int name)
{
    for( int i = 0; i < 20; i++ )
        frame();
    return Interface_GetModel(g_core->interface, node) == name &&
           (name < 0 || ToriDraw_SceneModelGet(Scene_GetToriDrawScene(g_core->scene), name).kind !=
                            TORIDRAWMK_NONE);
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

    GameCore_ShowModelOnComponent(g_core, node, COMPONENT_MODEL_CACHE, other[0]);
    change_head(slot, NULL);
    CHECK(shows(node, other[0]));
    OK("something else is put there: it stays, whatever he looks like");
}

/* ---- the body ---- */

enum
{
    FLAGS_GO_ON = 0x4, /* the next byte has more of them */
    FLAGS_GO_ON_AGAIN = 0x2000,
    NPC_TRANSFORMATION = 0x1,
    NPC_BODY_CUSTOMISATION_V4 = 0x4000,
    BODY_RESET = 0x1,
    BODY_HAS_COLOURS = 0x4,
    COLOUR_OF_ALL = 1234,
    COLOUR_OF_LIST = 4321
};

/* All that we see of an NPC_INFO which keeps every npc where he is, and says something of one:
 * his blocks are to follow. */
static void
begin_npc_info(
    RsprotBuf* out,
    uint8_t* bytes,
    int size,
    int slot,
    int flags)
{
    int const all = flags | (flags > 0xff ? FLAGS_GO_ON : 0);
    int count = 0;
    int bit = 8;
    int at = -1;

    memset(bytes, 0, (size_t)size);
    while( GameWorld_GetTrackedNpcSlot(g_core->world, WORLDVIEW_ROOT, count) >= 0 )
    {
        if( GameWorld_GetTrackedNpcSlot(g_core->world, WORLDVIEW_ROOT, count) == slot )
            at = count;
        count++;
    }
    CHECK(at >= 0);
    CHECK(count < 256);
    bytes[0] = (uint8_t)count;
    for( int i = 0; i < count; i++, bit++ )
        if( i == at )
        {
            bytes[bit / 8] |= (uint8_t)(0x80 >> bit % 8);
            bit += 2; /* he does not walk */
        }
    for( int i = 0; i < 16; i++, bit++ ) /* nobody is added */
        bytes[bit / 8] |= (uint8_t)(0x80 >> bit % 8);
    rsprot_buf_wrap(out, bytes + (bit + 7) / 8, size - (bit + 7) / 8);
    rsprot_p1(out, all & 0xff);
    if( all > 0xff )
        rsprot_p1(out, all >> 8);
}

static void
send_npc_info(
    uint8_t const* bytes,
    RsprotBuf const* blocks)
{
    int const opcode = g_core->protocol->packetin_wire(PKT_NAME_NPC_INFO);

    CHECK(blocks->err == 0);
    send_packet(&g_server, opcode, bytes, (int)(blocks->data - bytes) + (int)blocks->wpos);
    for( int i = 0; i < 20; i++ )
        frame();
}

/* `colour_of_all`: 65535 is none, and then the list follows. */
static void
send_body_colours(
    int slot,
    int colour_of_all)
{
    uint8_t bytes[128];
    RsprotBuf b;

    begin_npc_info(&b, bytes, sizeof(bytes), slot, NPC_BODY_CUSTOMISATION_V4);
    rsprot_p1_sub128(&b, BODY_HAS_COLOURS);
    rsprot_p1_neg(&b, 1);
    rsprot_p2_21(&b, colour_of_all);
    if( colour_of_all == 65535 )
    {
        rsprot_p1_neg(&b, 1);
        rsprot_p2_21_add128(&b, COLOUR_OF_LIST);
    }
    send_npc_info(bytes, &b);
}

static void
send_body_reset(int slot)
{
    uint8_t bytes[128];
    RsprotBuf b;

    begin_npc_info(&b, bytes, sizeof(bytes), slot, NPC_BODY_CUSTOMISATION_V4);
    rsprot_p1_sub128(&b, BODY_RESET);
    send_npc_info(bytes, &b);
}

static void
send_transformation(
    int slot,
    int type)
{
    uint8_t bytes[128];
    RsprotBuf b;

    begin_npc_info(&b, bytes, sizeof(bytes), slot, NPC_TRANSFORMATION);
    rsprot_p2_21(&b, type);
    send_npc_info(bytes, &b);
}

static struct ToriDraw_Model const*
get_body(int slot)
{
    struct WorldEntity_NPC const* const npc = GameWorld_FindNpc(g_core->world, slot);
    struct EntityModel const* const model =
        npc ? EntityModels_FindModel(&g_core->world->entity_models, npc->element_id) : NULL;

    CHECK(model);
    CHECK(model->requested_asset == model->shown_asset);
    CHECK(Scene_GetAsset(g_core->scene, model->shown_asset)->model.kind == TORIDRAWMK_MODEL);
    return Scene_GetAsset(g_core->scene, model->shown_asset)->model.u.model.model;
}

static int
count_faces(
    int slot,
    int colour)
{
    struct ToriDraw_Model const* const body = get_body(slot);
    int count = 0;

    for( int i = 0; i < body->face_count; i++ )
        count += body->face_colors[i] == colour;
    return count;
}

/* A type of which the cache recolours something, and which no varp makes another. */
static int
find_recoloured_type(int from)
{
    for( int id = from;; id++ )
    {
        struct ToriRS_Npctype const* const type = Configs_Npc(g_core->configs, id);

        CHECK(id < 16000);
        if( type->recolor_count > 0 && type->models_count > 0 && type->transform_count == 0 &&
            !type->has_recolor_all && type->recolors_to[0] != type->recolors_from[0] )
            return id;
    }
}

/* One that is another as soon as its varbit or varp is 1, and which is shown at 0 too. */
static int
find_type_of_varp(void)
{
    for( int id = 0;; id++ )
    {
        struct ToriRS_Npctype const* const type = Configs_Npc(g_core->configs, id);

        CHECK(id < 16000);
        if( type->transform_count > 2 && type->transform_varp >= 0 && type->transform_varbit < 0 &&
            type->transforms[0] >= 0 && type->transforms[1] >= 0 &&
            type->transforms[0] != type->transforms[1] &&
            Configs_Npc(g_core->configs, type->transforms[0])->models_count > 0 &&
            Configs_Npc(g_core->configs, type->transforms[1])->models_count > 0 )
            return id;
    }
}

static void
test_body(void)
{
    int const slot = somebody()->server_slot;
    int const first = find_recoloured_type(0);
    int const second = find_recoloured_type(first + 1);
    int const of_varp = find_type_of_varp();
    struct ToriRS_Npctype const* type = Configs_Npc(g_core->configs, first);
    struct ToriDraw_Model const* plain;
    int face_count;
    int recoloured;

    send_transformation(slot, first);
    CHECK(GameWorld_FindNpc(g_core->world, slot)->npc_id == first);
    plain = get_body(slot);
    face_count = plain->face_count;
    recoloured = count_faces(slot, type->recolors_to[0]);
    CHECK(recoloured > 0);
    OK("an npc becomes one whose type changes a colour");

    send_body_colours(slot, 65535);
    CHECK(count_faces(slot, COLOUR_OF_LIST) >= recoloured);
    CHECK(count_faces(slot, COLOUR_OF_LIST) < face_count);
    OK("the server gives him another in its place: his body has it");
    send_body_colours(slot, COLOUR_OF_ALL);
    CHECK(count_faces(slot, COLOUR_OF_ALL) == face_count);
    OK("one colour for all of him");

    send_transformation(slot, second);
    CHECK(GameWorld_FindNpc(g_core->world, slot)->npc_id == second);
    CHECK(get_body(slot) != plain);
    CHECK(count_faces(slot, COLOUR_OF_ALL) == get_body(slot)->face_count);
    OK("he becomes another: that one has the server's colour too");
    send_body_reset(slot);
    CHECK(count_faces(slot, COLOUR_OF_ALL) == 0);
    CHECK(count_faces(slot, Configs_Npc(g_core->configs, second)->recolors_to[0]) > 0);
    OK("the server takes it back: he looks like his type");
    send_transformation(slot, first);
    CHECK(count_faces(slot, type->recolors_to[0]) == recoloured);
    CHECK(count_faces(slot, COLOUR_OF_LIST) == 0);
    OK("and so does the one that he was at first");

    type = Configs_Npc(g_core->configs, of_varp);
    GameCore_SetVarp(g_core, type->transform_varp, 0);
    send_transformation(slot, of_varp);
    send_body_colours(slot, COLOUR_OF_ALL);
    CHECK(GameWorld_FindNpc(g_core->world, slot)->npc_id == type->transforms[0]);
    GameCore_SetVarp(g_core, type->transform_varp, 1);
    for( int i = 0; i < 20; i++ )
        frame();
    CHECK(GameWorld_FindNpc(g_core->world, slot)->npc_id == type->transforms[1]);
    CHECK(count_faces(slot, COLOUR_OF_ALL) == get_body(slot)->face_count);
    OK("a varp makes him another: that one has the server's colour as well");
}

int
main(void)
{
    struct GameConfig config = {
        .user = "somebody", .password = "something", .canvas_width = 765, .canvas_height = 503
    };
    struct Revision* revision;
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
    revision = load_revision(MANIFEST);
    config.revision = revision;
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
    CHECK(g_core->picture.world_order);
    CHECK(GameWorld_LocalPlayer(g_core->world));
    test_active_head();
    test_body();
    free_game(g_core);
    Revision_Free(revision);
    server_stop(&g_server);
    RsproxRecording_Free(&g_rec);
    PlatformX_IO_Free(g_px);
    printf("npc_heads: ok\n");
    return 0;
}
