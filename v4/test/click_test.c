/*
 * What is under the pointer, and what a click there does: `make -C v4 test-click`. A recording's
 * world as it stands after its login; nobody draws it, but the CommandList is the one that a
 * renderer would walk. That the same clicks send the same packets as v3 is
 * v4/tools/compare_clicks.py's.
 */
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/paint.h"
#include "game/rs_attack_option.h"
#include "game/rs_cs2_host.h"
#include "game/rs_player_ops.h"
#include "game/world_changes.h"
#include "input/torirs_keymap.h"
#include "interface/component_roles.h"
#include "interface/component_values.h"
#include "interface/interface.h"
#include "interface/item_cells.h"
#include "interface/nodes.h"
#include "mem/torirs_mem_libs.h"
#include "painters/painters.h"
#include "platform/platform_x_io.h"
#include "playerdata/menu_options.h"
#include "playerdata/variables.h"
#include "recorded_server.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "test/run_frame.h"
#include "toridraw.h"
#include "ui/uitree_obj_cell.h"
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

static IoServer g_serves = service_io;

static void
frame(
    struct GameCore* core,
    struct Server* server)
{
    serve(server);
    server_give(server, 1 << 20);
    g_now += 20000;
    run_frame(core, g_now, g_now + 20000);
}

/* Without a frame: the world stands still. */
static void
point_at(
    struct GameCore* core,
    int x,
    int y)
{
    LibToriRS_Input_PushMouseMove(core->device.input, x, y);
    GameCore_PickUnderPointer(core);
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
    int const dx = x - (core->picture.v3_frame.cam_x >> 7);
    int const dz = z - (core->picture.v3_frame.cam_z >> 7);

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
    struct PointerPicks const* const picked = &core->pointer.picked;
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
    struct UITreeEmitDesc const view = core->picture.world_entry;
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
    struct UITreeEmitDesc const view = core->picture.world_entry;
    struct PaintersBuffer* const list = core->world_paint_order;
    int compared = 0;

    for( int y = view.y + 5; y < view.y + view.h; y += STRIDE * 3 )
        for( int x = view.x + 5; x < view.x + view.w; x += STRIDE * 3 )
        {
            int in_order[WORLD_PICKSET_MAX];
            int found[WORLD_PICKSET_MAX];
            struct ToriRS_PickResult nearest;
            int count;

            point_at(core, x, y);
            nearest = core->pointer.picked.tile;
            count = core->pointer.picked.set.count;
            for( int i = 0; i < count; i++ )
                in_order[i] = core->pointer.picked.set.items[i].element_id;
            for( int i = 0; i < list->command_count / 2; i++ )
            {
                struct PaintersElementCommand const one = list->commands[i];

                list->commands[i] = list->commands[list->command_count - 1 - i];
                list->commands[list->command_count - 1 - i] = one;
            }
            core->features.renderer.has_depth_test = true;
            point_at(core, x, y);
            core->features.renderer.has_depth_test = false;
            for( int i = 0; i < list->command_count / 2; i++ )
            {
                struct PaintersElementCommand const one = list->commands[i];

                list->commands[i] = list->commands[list->command_count - 1 - i];
                list->commands[list->command_count - 1 - i] = one;
            }
            CHECK(core->pointer.picked.set.count == count);
            for( int i = 0; i < count; i++ )
                found[i] = core->pointer.picked.set.items[i].element_id;
            qsort(in_order, (size_t)count, sizeof(int), by_number);
            qsort(found, (size_t)count, sizeof(int), by_number);
            CHECK(memcmp(in_order, found, (size_t)count * sizeof(int)) == 0);
            CHECK(core->pointer.picked.tile.hover_tile_valid == nearest.hover_tile_valid);
            if( !nearest.hover_tile_valid )
                continue;
            CHECK(
                far_of(
                    core,
                    core->pointer.picked.tile.hover_tile_x,
                    core->pointer.picked.tile.hover_tile_z) <=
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
    struct UITreeEmitDesc const view = core->picture.world_entry;

    for( *y = view.y + view.h / 2; *y < view.y + view.h; *y += STRIDE )
        for( *x = view.x + 20; *x < view.x + view.w; *x += STRIDE )
        {
            bool alone = GameCore_IsPointerOverWorld(core, *x, *y);

            point_at(core, *x, *y);
            for( int i = 0; i < core->pointer.picked.set.count; i++ )
                alone &= core->pointer.picked.set.items[i].type == WORLD_PICK_TERRAIN;
            if( alone && core->pointer.picked.tile.hover_tile_valid )
                return true;
        }
    return false;
}

/* RESET_ANIMS. */
static void
test_actions_stop(struct GameCore* core)
{
    struct World* const world = core->world->root;
    struct World_EntityPool const* const npcs = &world->entities.npc;
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);
    struct WorldEntity_NPC const* npc;
    struct RevPacket packet = { .packet_type = PKT_NAME_RESET_ANIMS };

    CHECK(World_EntityPoolHead(npcs) != WORLD_ENTITY_NIL);
    npc = World_EntityPoolGet(npcs, World_EntityPoolHead(npcs));
    GameCore_AnimateNpc(core, npc->server_slot, 808, 0);
    GameCore_AnimatePlayer(core, me->server_pid, 808, 0);
    CHECK(npc->animation.primary.anim_id == 808 && me->animation.primary.anim_id == 808);
    CHECK(GameCore_HandleWorldPacket(core, &packet));
    CHECK(npc->animation.primary.anim_id == -1 && me->animation.primary.anim_id == -1);
    OK("RESET_ANIMS: nobody acts any more");
}

/* The mouse goes on in the same step in which the button went down. */
static void
test_menu_of_press(
    struct GameCore* core,
    struct Server* server,
    int x,
    int y)
{
    struct UIMinimenu const* const menu = &core->pointer.interaction.minimenu;
    char words[UITREE_MINIMENU_MAX_OPTIONS][sizeof(menu->options[0].text)];
    int count;
    int left;
    int top;

    button(core, server, TORIRSM_RIGHT, x, y);
    CHECK(menu->visible);
    count = menu->option_count;
    left = menu->x;
    top = menu->y;
    for( int i = 0; i < count; i++ )
        snprintf(words[i], sizeof(words[i]), "%s", menu->options[i].text);
    GameCore_CloseMenu(core);
    frame(core, server);
    (void)CmdBus_PushMouseButton(
        GameCore_CommandBus(core),
        TORIRS_CMD_INPUT_MOUSE_DOWN,
        TORIRSM_RIGHT,
        (int16_t)x,
        (int16_t)y);
    (void)CmdBus_PushMouseMove(GameCore_CommandBus(core), 2, 2);
    frame(core, server);
    CHECK(menu->visible);
    CHECK(menu->x == left);
    CHECK(menu->y == top);
    CHECK(menu->option_count == count);
    for( int i = 0; i < count; i++ )
        CHECK(strcmp(menu->options[i].text, words[i]) == 0);
    (void)CmdBus_PushMouseButton(
        GameCore_CommandBus(core), TORIRS_CMD_INPUT_MOUSE_UP, TORIRSM_RIGHT, 2, 2);
    GameCore_CloseMenu(core);
    frame(core, server);
    OK("the menu is of where the button went down, not of where the mouse is by then: %d rows",
       count);
}

static void
test_clicks(
    struct GameCore* core,
    struct Server* server)
{
    struct UIMinimenu const* const menu = &core->pointer.interaction.minimenu;
    int sent;
    int x;
    int y;

    CHECK(find_ground(core, &x, &y));
    frame(core, server);
    sent = server->sent_in_game;
    CHECK(!UICross_IsActive(&core->pointer.click_mark));
    button(core, server, TORIRSM_LEFT, x, y);
    frame(core, server);
    CHECK(server->sent_in_game - sent >= 7); /* MOVE_GAMECLICK; a keepalive is one byte */
    CHECK(UICross_IsActive(&core->pointer.click_mark));
    CHECK(core->pointer.click_mark.mode == UI_CROSS_WALK);
    CHECK(core->minimap.view.flag_tile_x >= 0);
    OK("a click on the ground: one packet, its mark, and the flag");

    /* On the round map, five tiles to the east of a player who stands at the eastern edge: that is
     * a tile of the map that is on its way, if there is one. */
    {
        struct World* const world = core->world->root;
        struct MinimapView* const map = &core->minimap.view;
        struct WorldEntity_Player* const me = GameWorld_LocalPlayer(core->world);
        int const was = (int)me->draw_position.x;
        int const east = map->x + map->w / 2 + (ToriDraw_Cos(MinimapView_Yaw(map)) * 21 >> 16);
        int const down = map->y + map->h / 2 + (ToriDraw_Sin(MinimapView_Yaw(map)) * 21 >> 16);

        int const state = MinimapView_ToggleState(map);

        CHECK(map->valid);
        (void)MinimapView_SetToggleState(map, 0); /* he may walk by it */
        me->draw_position.x = (world->_scene_size - 2) * 128;
        sent = server->sent_in_game;
        GameCore_ClickMiniMap(core, east, down);
        CHECK(server->sent_in_game == sent);
        world->window_dx = 40;
        GameCore_ClickMiniMap(core, east, down);
        frame(core, server);
        CHECK(server->sent_in_game - sent >= 7);
        world->window_dx = 0;
        (void)MinimapView_SetToggleState(map, state);
        me->draw_position.x = was;
    }
    OK("a click on the round map goes as far as the map that is on its way");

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
    test_menu_of_press(core, server, x, y);
}

/* An item is there for the hand before it is there for the eye. */
static void
test_unseen_item(
    struct GameCore* core,
    struct Server* server)
{
    struct World* const world = core->world->root;
    struct PktObjAdd const item = { .obj_id = 526, .count = 1 };
    struct PointerPicks const* const picked = &core->pointer.picked;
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
                                .level = GameWorld_GetPlayerLevel(core->world) },
        &item,
        0);
    point_at(core, x, y);
    for( int i = 0; i < picked->set.count; i++ )
        after += picked->set.items[i].type == WORLD_PICK_OBJSTACK;
    CHECK(before == 0);
    CHECK(after == 1);
    OK("an item whose picture is not here yet can be taken");
}

/* All of the interface but what moves by itself. */
static unsigned long long
sum_of_interface(struct GameCore* core)
{
    struct UITreeEmitBuffer const* const list = core->picture.interface_list;
    unsigned long long sum = 14695981039346656037ull;

    CHECK(list);
    for( int i = 0; i < list->count; i++ )
    {
        struct UITreeEmitDesc const* const it = &list->cmds[i];
        int const numbers[] = { it->kind, it->x, it->y, it->w, it->h, it->scene_id, it->color };

        if( it->kind == UITREE_EMIT_WORLD || it->kind == UITREE_EMIT_ENTITY_OVERLAY ||
            it->kind == UITREE_EMIT_MINIMAP )
            continue;
        for( int k = 0; k < (int)(sizeof(numbers) / sizeof(numbers[0])); k++ )
            sum = (sum ^ (unsigned)numbers[k]) * 1099511628211ull;
        for( char const* c = it->kind == UITREE_EMIT_TEXT ? it->text : NULL; c && *c; c++ )
            sum = (sum ^ (unsigned char)*c) * 1099511628211ull;
    }
    return sum;
}

static bool
says(
    struct GameCore const* core,
    char const* words)
{
    struct UITreeEmitBuffer const* const list = core->picture.interface_list;

    for( int i = 0; list && i < list->count; i++ )
        if( list->cmds[i].kind == UITREE_EMIT_TEXT && list->cmds[i].text &&
            strstr(list->cmds[i].text, words) )
            return true;
    return false;
}

/* "Chop down Tree / 6 more options" at the top left, by a script of the cache. It is armed at the
 * login, when the pointer has not been anywhere yet: the first thing that is done here is to move
 * it. */
static void
test_hover_text(
    struct GameCore* core,
    struct Server* server)
{
    struct UITreeEmitDesc const view = core->picture.world_entry;
    struct RS_ClientOpState const* const told = &core->cs2->tables->clientop;
    char words[64];
    int x = 0;
    int y = 0;

    for( int at = 0; at < view.w * view.h && told->mouseover_opcount < 3; at += 40 )
    {
        x = view.x + at % view.w;
        y = view.y + at / view.w * 24;
        CHECK(y < view.y + view.h);
        (void)CmdBus_PushMouseMove(GameCore_CommandBus(core), (int16_t)x, (int16_t)y);
        frame(core, server);
    }
    CHECK(told->mouseover_opcount >= 3);
    snprintf(words, sizeof(words), "%d more options", told->mouseover_opcount - 1);
    for( int i = 0; i < 4; i++ )
        frame(core, server);
    CHECK(says(core, words));
    (void)CmdBus_PushMouseButton(
        GameCore_CommandBus(core),
        TORIRS_CMD_INPUT_MOUSE_DOWN,
        TORIRSM_RIGHT,
        (int16_t)x,
        (int16_t)y);
    (void)CmdBus_PushMouseButton(
        GameCore_CommandBus(core),
        TORIRS_CMD_INPUT_MOUSE_UP,
        TORIRSM_RIGHT,
        (int16_t)x,
        (int16_t)y);
    for( int i = 0; i < 4; i++ )
        frame(core, server);
    CHECK(core->pointer.interaction.minimenu.visible);
    CHECK(!says(core, words)); /* the menu says it all */
    GameCore_CloseMenu(core);
    frame(core, server);
    OK("the pointer on something says what a click does: \"... / %s\"", words);
}

/* The first picture of a tab has what its listeners put there, not what it showed when it was open
 * last. */
static void
test_tabs(
    struct GameCore* core,
    struct Server* server)
{
    static int const tabs[][2] = {
        { 711, 484 }, /* emotes */
        { 578, 186 }, /* skills */
        { 645, 484 }, /* logout */
        { 645, 186 }, /* the inventory */
    };

    for( int i = 0; i < 4; i++ )
    {
        unsigned long long before;
        unsigned long long first;

        (void)CmdBus_PushMouseMove(GameCore_CommandBus(core), tabs[i][0], tabs[i][1]);
        for( int k = 0; k < 5; k++ )
            frame(core, server);
        before = sum_of_interface(core);
        (void)CmdBus_PushMouseButton(
            GameCore_CommandBus(core),
            TORIRS_CMD_INPUT_MOUSE_DOWN,
            TORIRSM_LEFT,
            tabs[i][0],
            tabs[i][1]);
        frame(core, server);
        first = sum_of_interface(core);
        CHECK(first != before);
        frame(core, server);
        CHECK(sum_of_interface(core) == first);
        (void)CmdBus_PushMouseButton(
            GameCore_CommandBus(core),
            TORIRS_CMD_INPUT_MOUSE_UP,
            TORIRSM_LEFT,
            tabs[i][0],
            tabs[i][1]);
        frame(core, server);
    }
    OK("a tab that is opened is whole in its first picture");
}

static char const*
get_chat_line(struct GameCore* core)
{
    int32_t const node = Interface_FindRegion(core->interface, "chat_input");

    CHECK(node >= 0);
    return Interface_GetText(core->interface, node);
}

/* A character, or with `key` one of the keys that have none. */
static void
type_key(
    struct GameCore* core,
    struct Server* server,
    int key,
    int character)
{
    (void)CmdBus_PushKeyEvent(GameCore_CommandBus(core), key, character, 0);
    for( int i = 0; i < 3; i++ )
        frame(core, server);
}

/* In a browser: F1 to F12 are its own. */
static void
test_enter_to_chat(
    struct GameCore* core,
    struct Server* server)
{
    char const* const prompt = "Click here or press Enter to chat...";
    unsigned long long before;

    type_key(core, server, -1, 'z');
    CHECK(strstr(get_chat_line(core), ">z<"));
    CHECK(!strstr(get_chat_line(core), prompt));
    core->features.keeps_function_keys = true;
    type_key(core, server, -1, 'y');
    CHECK(strstr(get_chat_line(core), prompt));
    before = sum_of_interface(core);
    type_key(core, server, -1, '2'); /* the skills */
    CHECK(sum_of_interface(core) != before);
    type_key(core, server, -1, '4'); /* the inventory again */
    CHECK(strstr(get_chat_line(core), prompt));

    type_key(core, server, TORIRS_OSRSKEY_ENTER, 0);
    CHECK(strstr(get_chat_line(core), ">z<"));
    type_key(core, server, -1, '2');
    CHECK(strstr(get_chat_line(core), ">z2<"));
    type_key(core, server, TORIRS_OSRSKEY_ESCAPE, 0);
    CHECK(strstr(get_chat_line(core), prompt));
    type_key(core, server, TORIRS_OSRSKEY_ENTER, 0);
    type_key(core, server, TORIRS_OSRSKEY_ENTER, 0); /* it is sent */
    CHECK(strstr(get_chat_line(core), prompt));
    type_key(core, server, TORIRS_OSRSKEY_ENTER, 0);
    CHECK(!strstr(get_chat_line(core), prompt));
    CHECK(!strstr(get_chat_line(core), "z2"));
    core->features.keeps_function_keys = false;
    OK("in a browser the digits open the tabs, until Enter opens the chat's line");
}

/* An arrow turns the camera, but not while a field of an interface has the keys. */
static void
test_camera_while_typing(
    struct GameCore* core,
    struct Server* server)
{
    enum
    {
        VARC_FIELD_HAS_KEYS = 11
    };
    int const was = PlayerData_GetVarc(core->player_data, VARC_FIELD_HAS_KEYS);
    int yaw = core->camera.player.yaw;

    PlayerData_SetVarc(core->player_data, VARC_FIELD_HAS_KEYS, 1);
    (void)CmdBus_PushKey(GameCore_CommandBus(core), TORIRS_CMD_INPUT_KEY_DOWN, TORIRSK_LEFT);
    for( int i = 0; i < 10; i++ )
        frame(core, server);
    CHECK(core->camera.player.yaw == yaw);
    PlayerData_SetVarc(core->player_data, VARC_FIELD_HAS_KEYS, was);
    for( int i = 0; i < 10; i++ )
        frame(core, server);
    CHECK(core->camera.player.yaw != yaw);
    (void)CmdBus_PushKey(GameCore_CommandBus(core), TORIRS_CMD_INPUT_KEY_UP, TORIRSK_LEFT);
    for( int i = 0; i < 40; i++ )
        frame(core, server);
    OK("an arrow turns the camera, but not while a search field is typed into");
}

/* The varp that the client reads as one of its settings. */
static int
varp_with_code(
    struct GameCore* core,
    int code)
{
    for( int id = 0; id < 10000; id++ )
        if( PlayerData_GetVarpClientCode(core->player_data, id) == code )
            return id;
    CHECK(!"the cache has it");
    return -1;
}

/* Settings, Controls: "NPC 'Attack' options" and the player's. Without the server's word there is
 * no row, as in the real client (game/rs_attack_option.h). */
static void
test_attack_options(struct GameCore* core)
{
    static char const* const attack[5] = { "", "Attack", "", "", "" };
    struct World* const world = core->world->root;
    struct UITreeEmitDesc const view = core->picture.world_entry;
    struct UIMinimenu const* const menu = &core->pointer.left_click;
    int const of_npcs = varp_with_code(core, 22);
    int const of_players = varp_with_code(core, 18);
    int entity = -1;
    int x;
    int y;

    for( y = view.y + 1; y < view.y + view.h && entity < 0; y += 4 )
        for( x = view.x + 1; x < view.x + view.w && entity < 0; x += 4 )
        {
            point_at(core, x, y);
            for( int i = 0; i < core->pointer.picked.set.count; i++ )
                if( core->pointer.picked.set.items[i].type == WORLD_PICK_NPC )
                    entity = core->pointer.picked.set.items[i].element_id;
        }
    CHECK(entity > 0);
    x -= 4;
    y -= 4;
    World_NpcSetTypeLabels(world, World_NpcGetByElementId(world, entity, NULL), "Rat", attack);
    for( int option = RS_ATTACK_OPTION_DEPENDS; option <= RS_ATTACK_OPTION_HIDDEN; option++ )
    {
        int attack_at = -1;
        int walk_at = -1;

        GameCore_SetVarp(core, of_npcs, option);
        GameCore_SetVarp(core, of_players, option);
        CHECK(PlayerData_GetPlayerOptions(core->player_data)->player_attack_option == option);
        point_at(core, x, y);
        GameCore_BuildHoverText(core, x, y, true);
        for( int i = 0; i < menu->option_count; i++ )
        {
            attack_at = strncmp(menu->options[i].text, "Attack", 6) == 0 ? i : attack_at;
            walk_at = strncmp(menu->options[i].text, "Walk", 4) == 0 ? i : walk_at;
        }
        CHECK(walk_at > 0);
        CHECK((attack_at >= 0) == (option != RS_ATTACK_OPTION_HIDDEN));
        /* A row that is no left click is behind "Walk here". */
        CHECK(
            (attack_at > walk_at) ==
            (option == RS_ATTACK_OPTION_LEFTCLICK || option == RS_ATTACK_OPTION_DEPENDS));
    }
    GameCore_ResetMenuOptions(core);
    CHECK(
        PlayerData_GetPlayerOptions(core->player_data)->npc_attack_option ==
        RS_ATTACK_OPTION_HIDDEN);
    GameCore_SetVarp(core, of_npcs, 3);
    GameCore_SetVarp(core, of_npcs, 0);
    CHECK(
        PlayerData_GetPlayerOptions(core->player_data)->npc_attack_option ==
        RS_ATTACK_OPTION_DEPENDS);
    OK("the attack options: a left click, a row of the menu, or no row");
}

/* A button whose script sends something: the server has that when it hears of the click ("Look up
 * name" sends the name, and was deaf to the first click). Any component serves: the script is the
 * real button's. */
static void
test_script_sends_before_button(
    struct GameCore* core,
    struct Server* server,
    struct UIMinimenuOption const* row)
{
    enum
    {
        COMMIT_NAME = 4146, /* torirs_search_commit_hook: it sends the name that was typed */
        TYPED_NAME = 436,
        LAST_NAME = 437
    };
    static char const k_name[] = "zorblax";
    int const id = row->pick.id;
    int const arguments[6] = { id, id, id, id, id, 1 };
    char sent[sizeof(server->sent) + 1] = { 0 };
    char const* name = NULL;
    int from;
    int count;

    CHECK(UITree_ApplyRuntimeHook(
        Interface_GetTree(core->interface),
        id,
        UITREE_HOOK_ON_OP,
        COMMIT_NAME,
        arguments,
        6,
        0,
        NULL,
        0));
    PlayerData_SetVarcText(core->player_data, LAST_NAME, "");
    PlayerData_SetVarcText(core->player_data, TYPED_NAME, k_name);
    frame(core, server);
    from = server->sent_in_game;
    GameCore_RunMenuOption(core, row, 0, 0);
    frame(core, server);
    count = server->sent_in_game - from;
    CHECK(count > (int)sizeof(k_name) && count < (int)sizeof(server->sent));
    for( int i = 0; i < count; i++ )
        sent[i] = (char)server->sent[(size_t)(from + i) % sizeof(server->sent)];
    for( int i = 0; i + (int)sizeof(k_name) <= count && !name; i++ )
        name = memcmp(sent + i, k_name, sizeof(k_name)) == 0 ? sent + i : NULL;
    CHECK(name);
    CHECK(name - sent < 9);                             /* no IF_BUTTONX before it */
    CHECK(sent + count - (name + sizeof(k_name)) >= 9); /* but behind it */
    OK("what a button's script sends goes before the button");
}

/* A plugin clicks a component by its number (if_click): there was no menu, so no row says what the
 * server let one do when it was opened. */
static void
test_click_by_number(
    struct GameCore* core,
    struct Server* server)
{
    struct UITree const* const tree = Interface_GetTree(core->interface);
    struct UIMinimenuOption row = {
        .action = REVCONFIG_MINIMENU_IF_BUTTON,
        .pick = { .kind = UI_MINIMENU_PICK_UI, .has_node_identity = 1, .allow_plugin_hidden = 1 }
    };
    int32_t node = -1;
    int sent;

    for( int32_t i = 0; i < (int32_t)tree->component_count && node < 0; i++ )
        if( !UITree_CompFreed(tree, i) && UITree_CompComponentId(tree, i) >= 0 &&
            !UITree_CompDynamic(tree, i) && Interface_IsNodeShown(core->interface, i) &&
            (Interface_GetEvents(core->interface, UITree_CompComponentId(tree, i)) & (1u << 1)) )
            node = i;
    CHECK(node >= 0);
    row.pick.id = UITree_CompComponentId(tree, node);
    row.pick.node_index = node;
    row.pick.node_incarnation = Interface_NodeRef(core->interface, node).incarnation;
    CHECK(Interface_IsMenuOptionValid(core->interface, &core->tree_host, &row.pick));
    frame(core, server);
    sent = server->sent_in_game;
    GameCore_RunMenuOption(core, &row, 0, 0);
    frame(core, server);
    CHECK(server->sent_in_game - sent >= 9); /* IF_BUTTONX */
    test_script_sends_before_button(core, server, &row);
    row.pick.has_native_events = 1; /* a menu that was opened when he might do nothing */
    CHECK(!Interface_IsMenuOptionValid(core->interface, &core->tree_host, &row.pick));
    OK("a component that is clicked by its number");
}

/* An item in a cell that is shown. The server lets him move it. */
static int32_t
find_item(struct GameCore* core)
{
    struct UITree const* const tree = Interface_GetTree(core->interface);

    for( int32_t i = 0; i < (int32_t)tree->component_count; i++ )
    {
        struct UITreeObjCell cell;
        int x;
        int y;
        int width;
        int height;

        if( !UITree_CompFreed(tree, i) && UITree_CompDynamic(tree, i) &&
            UITree_CompItemId(tree, i) > 0 && Interface_IsNodeShown(core->interface, i) &&
            UITree_NodeDrawnBounds(tree, i, &x, &y, &width, &height) &&
            Interface_FindItemAt(
                core->interface, &core->tree_host, x + width / 2, y + height / 2, &cell) &&
            cell.node_index == i )
        {
            GameCore_SetComponentEvents(
                core,
                cell.component_id,
                cell.slot,
                cell.slot,
                1 << UITREE_FLAG_DRAG_DEPTH_SHIFT | UITREE_FLAG_DRAG_ON);
            return i;
        }
    }
    return -1;
}

/* What the menu is about goes while it is open: it closes, or he would choose a row that does
 * nothing. */
static void
test_stale_menu(
    struct GameCore* core,
    struct Server* server)
{
    struct UITree const* const tree = Interface_GetTree(core->interface);
    struct UIMinimenu const* const menu = &core->pointer.interaction.minimenu;
    int32_t const node = find_item(core);
    int obj;
    int x;
    int y;
    int width;
    int height;

    CHECK(node >= 0);
    obj = UITree_CompItemId(tree, node);
    CHECK(UITree_NodeDrawnBounds(tree, node, &x, &y, &width, &height));
    button(core, server, TORIRSM_RIGHT, x + width / 2, y + height / 2);
    CHECK(menu->visible);
    CHECK(menu->option_count > 1);
    for( int i = 0; i < 20; i++ )
        frame(core, server);
    CHECK(menu->visible);
    GameCore_SetComponentObj(core, node, obj == 995 ? 526 : 995, 1, 0);
    frame(core, server);
    CHECK(!menu->visible);
    GameCore_SetComponentObj(core, node, obj, 1, 0);
    OK("a menu about an item that is gone closes");
}

/* The server takes the item that is held, and gives another one into the same cell. */
static void
test_held_item_goes(
    struct GameCore* core,
    struct Server* server)
{
    struct UITree const* const tree = Interface_GetTree(core->interface);
    int32_t const node = find_item(core);
    int obj;
    int x;
    int y;
    int width;
    int height;

    CHECK(node >= 0);
    obj = UITree_CompItemId(tree, node);
    CHECK(UITree_NodeDrawnBounds(tree, node, &x, &y, &width, &height));
    x += width / 2;
    y += height / 2;
    (void)CmdBus_PushMouseMove(GameCore_CommandBus(core), x, y);
    frame(core, server);
    (void)CmdBus_PushMouseButton(
        GameCore_CommandBus(core), TORIRS_CMD_INPUT_MOUSE_DOWN, TORIRSM_LEFT, x, y);
    for( int i = 0; i < 10; i++ )
    {
        (void)CmdBus_PushMouseMove(GameCore_CommandBus(core), x + 2 * i, y);
        frame(core, server);
    }
    CHECK(UIInvDrag_Promoted(&core->pointer.held));
    CHECK(core->pointer.held.dx != 0);
    GameCore_SetComponentObj(core, node, obj == 995 ? 526 : 995, 1, 0);
    frame(core, server);
    CHECK(!UIInvDrag_Armed(&core->pointer.held));
    GameCore_SetComponentObj(core, node, obj, 1, 0);
    frame(core, server);
    CHECK(!UIInvDrag_Armed(&core->pointer.held)); /* although the button is down still */
    (void)CmdBus_PushMouseButton(
        GameCore_CommandBus(core), TORIRS_CMD_INPUT_MOUSE_UP, TORIRSM_LEFT, x + 20, y);
    frame(core, server);
    OK("an item that goes while it is held is held no more");
}

/* CAM_MODE 1: he looks round without walking, and Escape ends it. */
static void
test_free_camera(
    struct GameCore* core,
    struct Server* server)
{
    struct Camera const* const camera = &core->camera;
    struct RevPacket packet = { .packet_type = PKT_NAME_CAM_MODE, ._int_value = { .value = 1 } };
    float from_x;
    float from_z;

    CHECK(GameCore_HandleCameraPacket(core, &packet));
    CHECK(CamScript_FreeCamera(&camera->server));
    frame(core, server);
    from_x = camera->player.anchor_x;
    from_z = camera->player.anchor_z;
    (void)CmdBus_PushKey(GameCore_CommandBus(core), TORIRS_CMD_INPUT_KEY_DOWN, TORIRSK_W);
    for( int i = 0; i < 20; i++ )
        frame(core, server);
    (void)CmdBus_PushKey(GameCore_CommandBus(core), TORIRS_CMD_INPUT_KEY_UP, TORIRSK_W);
    CHECK(camera->player.anchor_x != from_x || camera->player.anchor_z != from_z);
    (void)CmdBus_PushKey(GameCore_CommandBus(core), TORIRS_CMD_INPUT_KEY_DOWN, TORIRSK_ESCAPE);
    frame(core, server);
    (void)CmdBus_PushKey(GameCore_CommandBus(core), TORIRS_CMD_INPUT_KEY_UP, TORIRSK_ESCAPE);
    frame(core, server);
    CHECK(!CamScript_FreeCamera(&camera->server));
    OK("the free camera: W moves it, and Escape gives it back");
}

/* The world stays in the picture until the session goes on, and then it comes anew. */
static void
test_lost_link(
    struct GameCore* core,
    struct Server* server)
{
    int seen = 0;

    link_status(server, TORIRS_NET_STATUS_DISCONNECTED);
    for( int i = 0; i < 3; i++ )
        frame(core, server);
    CHECK(Session_IsReconnecting(core->session));
    for( int i = 0; i < 200 && !Session_IsInGame(core->session); i++ )
    {
        CHECK(core->picture.world_order);
        CHECK(GameWorld_LocalPlayer(core->world));
        seen++;
        frame(core, server);
    }
    CHECK(Session_IsInGame(core->session));
    CHECK(seen > 0);
    frame(core, server);
    CHECK(!GameWorld_HasMap(core->world, WORLDVIEW_ROOT));
    CHECK(!GameWorld_LocalPlayer(core->world));
    OK("a lost link: the world is seen for the %d frames without one", seen);
}

static int
no_tick_end(int name)
{
    return name == PKT_NAME_SERVER_TICK_END ? -1 : 1;
}

/* A server of 2004 does not say when its tick ends: the PLAYER_INFO is counted. */
static void
test_ticks_without_end(struct GameCore* core)
{
    struct GameProtoRevTable const* const now = core->protocol;
    struct GameProtoRevTable older = *now;
    struct RevPacket packet = { .packet_type = PKT_NAME_PLAYER_INFO };
    int const ticks = GameCore_ServerTickCount(core);

    CHECK(GameCore_HandleWorldPacket(core, &packet));
    CHECK(GameCore_ServerTickCount(core) == ticks);
    older.packetin_wire = no_tick_end;
    core->protocol = &older;
    CHECK(GameCore_HandleWorldPacket(core, &packet));
    core->protocol = now;
    CHECK(GameCore_ServerTickCount(core) == ticks + 1);
    OK("a tick of a server that does not say its end");
}

/* Nobody at it for a while: the client says so, and the server closes the link. That is a logout.
 * What was of the session goes with it. Last, for he is at the title then. */
static void
test_idle(
    struct GameCore* core,
    struct Server* server)
{
    int const connects = server->connects;

    GameCore_SetSky(core, 1000);
    core->cs2->client.idle_timeout_ms = 1000;
    for( int i = 0; i < 60; i++ )
        frame(core, server);
    CHECK(Session_IsInGame(core->session));
    link_status(server, TORIRS_NET_STATUS_DISCONNECTED);
    for( int i = 0; i < 200; i++ )
        frame(core, server);
    CHECK(!Session_IsInGame(core->session));
    CHECK(server->connects == connects);
    CHECK(Title_IsOpen(&core->title));
    OK("he was away: logged out, and not dialled again");
    CHECK(core->requested_sky == 0);
    OK("the sky of the last session is gone");
}

int
main(void)
{
    struct GameConfig config = {
        .user = "somebody", .password = "something", .canvas_width = 807, .canvas_height = 503
    };
    static struct GameHost host = { .now_us = now_us };
    struct Revision* revision;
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
    revision = load_revision(MANIFEST);
    config.revision = revision;
    core = GameCore_New(&config, &host);
    server_start(&server, core);
    for( int i = 0; i < 2000 && !server.logged_in_as; i++ )
        frame(core, &server);
    CHECK(server.logged_in_as);
    for( int tick = 0; tick < 12; tick++ )
    {
        send_tick(&server, tick);
        for( int i = 0; i < 30; i++ )
            frame(core, &server);
    }
    CHECK(core->picture.world_order);
    CHECK(core->picture.world_entry.kind == UITREE_EMIT_WORLD);
    test_hover_text(core, &server);
    test_picks(core);
    test_no_order(core);
    test_actions_stop(core);
    test_clicks(core, &server);
    test_unseen_item(core, &server);
    test_attack_options(core);
    test_tabs(core, &server);
    test_enter_to_chat(core, &server);
    test_camera_while_typing(core, &server);
    test_stale_menu(core, &server);
    test_held_item_goes(core, &server);
    test_click_by_number(core, &server);
    test_free_camera(core, &server);
    test_lost_link(core, &server);
    test_ticks_without_end(core);
    test_idle(core, &server);
    free_game(core);
    Revision_Free(revision);
    server_stop(&server);
    RsproxRecording_Free(&g_rec);
    PlatformX_IO_Free(g_px);
    printf("click: ok\n");
    return 0;
}
