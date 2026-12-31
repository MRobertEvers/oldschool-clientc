/*
 * What a row of the world does: one packet, and with it the mark of the click and the flag on the
 * map: on the tile of a loc and an item, taken down for somebody who moves. The server finds the
 * way there, and puts the flag where that leads. On what a row is comes from the pointer
 * (pointer/world_click.h).
 */
#include "configs/configs.h"
#include "duelisteners/due_listeners.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/rs_client_trigger.h"
#include "game/rs_cs2_host.h"
#include "net/net_out.h"
#include "net/rev/pktnames.h"
#include "pointer/menu.h"
#include "pointer/world_click.h"
#include "revision/revision.h"
#include "session/session.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/routes.h"
#include "world/world.h"

#include <assert.h>

#define OUT net->rev, net->opcode_cipher, buf, sizeof(buf)

static void
show_click_mark(
    struct GameCore* core,
    enum UICrossMode mode,
    char const* words,
    int x,
    int y)
{
    Phone_StartTapMark(&core->phone, words, x, y);
    UICross_Show(&core->pointer.click_mark, mode, x, y);
    UITree_HostInputsChanged(&core->tree_host, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_POINTER));
}

/* ---- the way there ---- */

static bool
is_run_key_held(struct GameCore const* core)
{
    return Device_IsKeyHeld(&core->device, TORIRSK_CTRL);
}

/* A server of 2004 is told each corner of the way. */
static bool
has_client_pathing(struct GameCore const* core)
{
    return core->rules.features.pathing_mode == TORIRS_PATHING_CLIENT_BFS;
}

/* False: there is none, and nothing is sent. */
static bool
send_walk_to_target(
    struct GameCore* core,
    struct WorldGoal const* goal)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    struct WorldRoute way;

    if( !GameWorld_FindRoute(core->world, goal, &way) )
        return false;
    SESSION_SEND(
        core->session,
        net_out_move_opclick(
            OUT,
            map->_base_tile_x,
            map->_base_tile_z,
            way.x,
            way.z,
            way.count,
            is_run_key_held(core)));
    GameCore_SetMapFlag(core, WORLDVIEW_ROOT, way.x[0], way.z[0]);
    return true;
}

void
GameCore_WalkToPlayer2004(
    struct GameCore* core,
    struct WorldEntity_Player const* player)
{
    struct WorldGoal const goal = GameWorld_MakePlayerGoal(player);

    if( has_client_pathing(core) )
        (void)send_walk_to_target(core, &goal);
}

static void
send_walk_to_ground(
    struct GameCore* core,
    struct WorldClick const* click,
    struct WorldRoute const* way)
{
    SESSION_SEND(
        core->session,
        net_out_move_gameclick(
            OUT, click->map_x, click->map_z, way->x, way->z, way->count, is_run_key_held(core)));
}

/* The server knows what is meant by a tile that is clicked from a boat, or on one: at the helm a
 * course, else the rail that is nearest. */
static bool
walk_to_clicked_ground(
    struct GameCore* core,
    struct WorldClick const* click)
{
    bool const is_ashore = GameWorld_GetPlayerBoat(core->world) == WORLDVIEW_ROOT;
    struct WorldGoal const goal = GameWorld_MakeGroundGoal(click->x, click->z);
    int x = click->x;
    int z = click->z;
    struct WorldRoute way = { .x = &x, .z = &z, .count = 1 };

    if( !is_ashore || click->is_on_deck )
    {
        send_walk_to_ground(core, click, &way);
        return true;
    }
    if( !WorldClick_CanWalkTo(core->world, x, z) ||
        (has_client_pathing(core) && !GameWorld_FindRoute(core->world, &goal, &way)) )
        return false;
    if( !has_client_pathing(core) )
        WorldClick_ClampWalkDistance(
            core->world, core->rules.features.ground_click_clamp_tiles, &x, &z);
    send_walk_to_ground(core, click, &way);
    GameCore_SetMapFlag(core, WORLDVIEW_ROOT, way.x[0], way.z[0]);
    return true;
}

void
GameCore_ClickMiniMap(
    struct GameCore* core,
    int x,
    int y)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    struct MiniMapClick click;
    struct WorldGoal goal;
    struct WorldRoute way;

    if( !WorldClick_ReadMiniMapClick(core->world, &core->minimap.view, x, y, &click) ||
        !WorldClick_CanWalkTo(core->world, click.x, click.z) )
        return;
    goal = GameWorld_MakeGroundGoal(click.x, click.z);
    way = (struct WorldRoute){ .x = &click.x, .z = &click.z, .count = 1 };
    if( has_client_pathing(core) && !GameWorld_FindRoute(core->world, &goal, &way) )
        return;
    SESSION_SEND(
        core->session,
        net_out_move_minimapclick(
            OUT,
            map->_base_tile_x,
            map->_base_tile_z,
            way.x,
            way.z,
            way.count,
            is_run_key_held(core),
            click.at_x,
            click.at_y,
            click.yaw,
            0,
            0,
            click.from_x,
            click.from_z,
            way.ends_beside));
    GameCore_SetMapFlag(core, WORLDVIEW_ROOT, way.x[0], way.z[0]);
}

/* The player goes there with the same click. An npc or a player may be elsewhere by then: they have
 * no flag. */
static void
walk_to_target(
    struct GameCore* core,
    struct WorldClick const* click)
{
    bool const is_somebody = click->kind == WORLD_CLICK_NPC || click->kind == WORLD_CLICK_PLAYER;

    if( click->is_on_deck && !is_somebody )
        return;
    if( !has_client_pathing(core) )
        GameCore_SetMapFlag(
            core,
            WORLDVIEW_ROOT,
            is_somebody ? -1 : click->goal.x,
            is_somebody ? -1 : click->goal.z);
    else if( !send_walk_to_target(core, &click->goal) && click->kind == WORLD_CLICK_ITEM )
        (void)send_walk_to_target(core, &click->beside);
}

/* ---- what is done there: `op` 1 and up, with nothing armed ---- */

static void
send_npc_operation(
    struct GameCore* core,
    struct WorldClick const* c,
    int op)
{
    struct InterfaceCell const* const with = &c->selection;

    if( c->uses_selection && with->obj >= 0 )
        SESSION_SEND(
            core->session, net_out_opnpcu(OUT, c->what, with->obj, with->sub, with->component));
    else if( c->uses_selection )
        SESSION_SEND(core->session, net_out_opnpct(OUT, c->what, with->component));
    else
        SESSION_SEND(core->session, net_out_opnpc(OUT, op, c->what));
}

static void
send_player_operation(
    struct GameCore* core,
    struct WorldClick const* c,
    int op)
{
    struct InterfaceCell const* const with = &c->selection;

    if( c->uses_selection && with->obj >= 0 )
        SESSION_SEND(
            core->session, net_out_opplayeru(OUT, c->what, with->obj, with->sub, with->component));
    else if( c->uses_selection )
        SESSION_SEND(core->session, net_out_opplayert(OUT, c->what, with->component));
    else
        SESSION_SEND(core->session, net_out_opplayer(OUT, op, c->what));
}

static void
send_loc_operation(
    struct GameCore* core,
    struct WorldClick const* c,
    int op)
{
    struct InterfaceCell const* const with = &c->selection;

    if( c->uses_selection && with->obj >= 0 )
        SESSION_SEND(
            core->session,
            net_out_oplocu(OUT, c->x, c->z, c->what, with->obj, with->sub, with->component));
    else if( c->uses_selection )
        SESSION_SEND(core->session, net_out_oploct(OUT, c->x, c->z, c->what, with->component));
    else
        SESSION_SEND(core->session, net_out_oploc(OUT, op, c->x, c->z, c->what));
}

static void
send_item_operation(
    struct GameCore* core,
    struct WorldClick const* c,
    int op)
{
    struct InterfaceCell const* const with = &c->selection;

    if( c->uses_selection && with->obj >= 0 )
        SESSION_SEND(
            core->session,
            net_out_opobju(OUT, c->x, c->z, c->what, with->obj, with->sub, with->component));
    else if( c->uses_selection )
        SESSION_SEND(core->session, net_out_opobjt(OUT, c->x, c->z, c->what, with->component));
    else
        SESSION_SEND(core->session, net_out_opobj(OUT, op, c->x, c->z, c->what));
}

/* The cache has a script for each kind of thing that is clicked. */
static void
queue_click_script(
    struct GameCore* core,
    struct UIMinimenuPick const* pick)
{
    struct RS_CS2Host const* const host = core->cs2;
    int const kind = Menu_FindScriptKind(pick);
    int const script = kind == RS_CLIENTOP_NPC      ? host->script_onclick_npc
                       : kind == RS_CLIENTOP_LOC    ? host->script_onclick_loc
                       : kind == RS_CLIENTOP_OBJ    ? host->script_onclick_obj
                       : kind == RS_CLIENTOP_PLAYER ? host->script_onclick_player
                                                    : -1;
    struct RS_ClientOpContext about;

    if( script < 0 || !GameCore_FindScriptSubject(core, kind, pick->id, &about) )
        return;
    about.script_id = script;
    DueListeners_AddScript(core->due_listeners, script, &about);
}

/* The cache of 2004 has the words for a loc and an npc, too. */
static bool
show_examine_text(
    struct GameCore* core,
    struct UIMinimenuOption const* row)
{
    int const type = row->pick.secondary_id;

    if( row->action == REVCONFIG_MINIMENU_OPLOC6 )
        GameCore_AddExamineText(
            core, Configs_Loc(core->configs, type)->desc, Configs_Loc(core->configs, type)->name);
    else if( row->action == REVCONFIG_MINIMENU_OPNPC6 )
        GameCore_AddExamineText(
            core, Configs_Npc(core->configs, type)->desc, Configs_Npc(core->configs, type)->name);
    else
        return false;
    return true;
}

/* Of a loc and an npc the server says it, if it knows the question. */
static bool
send_or_show_examine(
    struct GameCore* core,
    struct UIMinimenuOption const* row)
{
    if( core->protocol->packetout_code(PKTOUT_NAME_OPLOC6) < 0 )
        return show_examine_text(core, row);
    if( row->action == REVCONFIG_MINIMENU_OPLOC6 )
        SESSION_SEND(core->session, net_out_oploc6(OUT, row->pick.secondary_id));
    else if( row->action == REVCONFIG_MINIMENU_OPNPC6 )
        SESSION_SEND(core->session, net_out_opnpc6(OUT, row->pick.secondary_id));
    else
        return false;
    return true;
}

void
GameCore_RunWorldMenuOption(
    struct GameCore* core,
    struct UIMinimenuOption const* row,
    int x,
    int y)
{
    int const op = row->action_index + 1;
    struct WorldClick click;

    if( !GameWorld_GetMap(core->world, row->pick.view_id) )
        return; /* the boat went while the menu was open */
    if( send_or_show_examine(core, row) )
        return;
    /* A walk has its mark when it goes. */
    if( row->pick.kind != UI_MINIMENU_PICK_TERRAIN && row->pick.kind != UI_MINIMENU_PICK_HEADING )
    {
        show_click_mark(core, UI_CROSS_INTERACT, row->text, x, y);
        queue_click_script(core, &row->pick);
    }
    click = Pointer_ResolveWorldRow(&core->pointer, core->interface, core->world, &row->pick);
    switch( click.kind )
    {
    case WORLD_CLICK_NOTHING:
        break;
    case WORLD_CLICK_GROUND:
        if( walk_to_clicked_ground(core, &click) )
            show_click_mark(core, UI_CROSS_WALK, "", x, y);
        break;
    case WORLD_CLICK_NPC:
        walk_to_target(core, &click);
        send_npc_operation(core, &click, op);
        break;
    case WORLD_CLICK_PLAYER:
        walk_to_target(core, &click);
        send_player_operation(core, &click, op);
        break;
    case WORLD_CLICK_LOC:
        walk_to_target(core, &click);
        send_loc_operation(core, &click, op);
        break;
    case WORLD_CLICK_ITEM:
        walk_to_target(core, &click);
        send_item_operation(core, &click, op);
        break;
    case WORLD_CLICK_BOAT:
        SESSION_SEND(
            core->session, net_out_opworldentity(OUT, row->pick.secondary_id + 1, click.what));
        break;
    case WORLD_CLICK_HEADING:
        GameCore_SendHeading(core, click.what);
        show_click_mark(core, UI_CROSS_WALK, "", x, y);
        break;
    }
}
