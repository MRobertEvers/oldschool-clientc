/*
 * What a row of the world does: one packet, and with it the mark of the click and the flag on the
 * map: on the tile of a loc and an item, taken down for somebody who moves. The server finds the
 * way there, and puts the flag where that leads. On what a row is comes from the pointer
 * (pointer/world_click.h).
 */
#include "configs/configs.h"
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
#include "world/entities.h"
#include "world/game_world.h"
#include "world/routes.h"
#include "world/world.h"

#include <assert.h>

#define OUT net->rev, net->random_out, buf, sizeof(buf)

static void
mark(
    struct GameCore* core,
    enum UICrossMode mode,
    char const* words,
    int x,
    int y)
{
    Phone_ShowTap(&core->phone, words, x, y);
    UICross_Show(&core->pointer.mark, mode, x, y);
    UITree_HostInputsChanged(&core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_POINTER));
}

/* ---- the way there ---- */

static bool
runs(struct GameCore const* core)
{
    return Device_IsKeyHeld(&core->device, TORIRSK_CTRL);
}

/* A server of 2004 is told each corner of the way. */
static bool
finds_the_way(struct GameCore const* core)
{
    return core->rules.features.pathing_mode == TORIRS_PATHING_CLIENT_BFS;
}

/* False: there is none, and nothing is sent. */
static bool
walk_beside(
    struct GameCore* core,
    struct WorldGoal const* goal)
{
    struct World const* const map = GameWorld_BigMap(core->world);
    struct WorldRoute way;

    if( !GameWorld_FindRoute(core->world, goal, &way) )
        return false;
    SESSION_SEND(
        core->session,
        net_out_move_opclick(
            OUT, map->_base_tile_x, map->_base_tile_z, way.x, way.z, way.count, runs(core)));
    GameCore_SetMapFlag(core, WORLDVIEW_ROOT, way.x[0], way.z[0]);
    return true;
}

void
GameCore_WalkToPlayer(
    struct GameCore* core,
    struct WorldEntity_Player const* player)
{
    struct WorldGoal const goal = GameWorld_PlayerGoal(player);

    if( finds_the_way(core) )
        (void)walk_beside(core, &goal);
}

static void
send_walk(
    struct GameCore* core,
    struct WorldClick const* click,
    struct WorldRoute const* way)
{
    SESSION_SEND(
        core->session,
        net_out_move_gameclick(
            OUT, click->map_x, click->map_z, way->x, way->z, way->count, runs(core)));
}

/* The server knows what is meant by a tile that is clicked from a boat, or on one: at the helm a
 * course, else the rail that is nearest. */
static bool
walk(
    struct GameCore* core,
    struct WorldClick const* click)
{
    bool const is_ashore = Wevs_AboardView(&core->world->boats) == WORLDVIEW_ROOT;
    struct WorldGoal const goal = GameWorld_GroundGoal(click->x, click->z);
    int x = click->x;
    int z = click->z;
    struct WorldRoute way = { .x = &x, .z = &z, .count = 1 };

    if( !is_ashore || click->is_on_deck )
    {
        send_walk(core, click, &way);
        return true;
    }
    if( !WorldClick_CanWalkTo(core->world, x, z) ||
        (finds_the_way(core) && !GameWorld_FindRoute(core->world, &goal, &way)) )
        return false;
    if( !finds_the_way(core) )
        WorldClick_KeepNear(core->world, core->rules.features.ground_click_clamp_tiles, &x, &z);
    send_walk(core, click, &way);
    GameCore_SetMapFlag(core, WORLDVIEW_ROOT, way.x[0], way.z[0]);
    return true;
}

void
GameCore_ClickMiniMap(
    struct GameCore* core,
    int x,
    int y)
{
    struct World const* const map = GameWorld_BigMap(core->world);
    struct MiniMapClick click;
    struct WorldGoal goal;
    struct WorldRoute way;

    if( !WorldClick_ReadMiniMap(core->world, &core->minimap.view, x, y, &click) ||
        !WorldClick_CanWalkTo(core->world, click.x, click.z) )
        return;
    goal = GameWorld_GroundGoal(click.x, click.z);
    way = (struct WorldRoute){ .x = &click.x, .z = &click.z, .count = 1 };
    if( finds_the_way(core) && !GameWorld_FindRoute(core->world, &goal, &way) )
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
            runs(core),
            click.at_x,
            click.at_y,
            click.yaw,
            0,
            0,
            click.from_x,
            click.from_z,
            way.is_near));
    GameCore_SetMapFlag(core, WORLDVIEW_ROOT, way.x[0], way.z[0]);
}

/* He goes there with the same click. Somebody may be elsewhere by the time that he is there: he has
 * no flag. */
static void
go_there(
    struct GameCore* core,
    struct WorldClick const* click)
{
    bool const is_somebody = click->kind == WORLD_CLICK_NPC || click->kind == WORLD_CLICK_PLAYER;

    if( click->is_on_deck && !is_somebody )
        return;
    if( !finds_the_way(core) )
        GameCore_SetMapFlag(
            core,
            WORLDVIEW_ROOT,
            is_somebody ? -1 : click->goal.x,
            is_somebody ? -1 : click->goal.z);
    else if( !walk_beside(core, &click->goal) && click->kind == WORLD_CLICK_ITEM )
        (void)walk_beside(core, &click->beside);
}

/* ---- what is done there: `op` 1 and up, with nothing armed ---- */

static void
send_npc(
    struct GameCore* core,
    struct WorldClick const* c,
    int op)
{
    struct InterfaceCell const* const with = &c->with;

    if( c->armed && with->obj >= 0 )
        SESSION_SEND(
            core->session, net_out_opnpcu(OUT, c->what, with->obj, with->sub, with->component));
    else if( c->armed )
        SESSION_SEND(core->session, net_out_opnpct(OUT, c->what, with->component));
    else
        SESSION_SEND(core->session, net_out_opnpc(OUT, op, c->what));
}

static void
send_player(
    struct GameCore* core,
    struct WorldClick const* c,
    int op)
{
    struct InterfaceCell const* const with = &c->with;

    if( c->armed && with->obj >= 0 )
        SESSION_SEND(
            core->session, net_out_opplayeru(OUT, c->what, with->obj, with->sub, with->component));
    else if( c->armed )
        SESSION_SEND(core->session, net_out_opplayert(OUT, c->what, with->component));
    else
        SESSION_SEND(core->session, net_out_opplayer(OUT, op, c->what));
}

static void
send_loc(
    struct GameCore* core,
    struct WorldClick const* c,
    int op)
{
    struct InterfaceCell const* const with = &c->with;

    if( c->armed && with->obj >= 0 )
        SESSION_SEND(
            core->session,
            net_out_oplocu(OUT, c->x, c->z, c->what, with->obj, with->sub, with->component));
    else if( c->armed )
        SESSION_SEND(core->session, net_out_oploct(OUT, c->x, c->z, c->what, with->component));
    else
        SESSION_SEND(core->session, net_out_oploc(OUT, op, c->x, c->z, c->what));
}

static void
send_item(
    struct GameCore* core,
    struct WorldClick const* c,
    int op)
{
    struct InterfaceCell const* const with = &c->with;

    if( c->armed && with->obj >= 0 )
        SESSION_SEND(
            core->session,
            net_out_opobju(OUT, c->x, c->z, c->what, with->obj, with->sub, with->component));
    else if( c->armed )
        SESSION_SEND(core->session, net_out_opobjt(OUT, c->x, c->z, c->what, with->component));
    else
        SESSION_SEND(core->session, net_out_opobj(OUT, op, c->x, c->z, c->what));
}

/* The cache has a script for each kind of thing that is clicked. */
static void
tell_scripts(
    struct GameCore* core,
    struct UIMinimenuPick const* pick)
{
    struct RS_CS2Host const* const host = core->cs2;
    int const kind = Menu_KindOf(pick);
    int const script = kind == RS_CLIENTOP_NPC      ? host->script_onclick_npc
                       : kind == RS_CLIENTOP_LOC    ? host->script_onclick_loc
                       : kind == RS_CLIENTOP_OBJ    ? host->script_onclick_obj
                       : kind == RS_CLIENTOP_PLAYER ? host->script_onclick_player
                                                    : -1;
    struct RS_ClientOpContext about;

    if( script < 0 || !GameCore_FindScriptSubject(core, kind, pick->id, &about) )
        return;
    about.script_id = script;
    GameCore_QueueScriptAbout(core, script, &about);
}

/* The cache of 2004 has the words for a loc and an npc, too. */
static bool
examine_here(
    struct GameCore* core,
    struct UIMinimenuOption const* row)
{
    int const type = row->pick.secondary_id;

    if( row->action == REVCONFIG_MINIMENU_OPLOC6 )
        GameCore_SayExamined(
            core, Configs_Loc(core->configs, type)->desc, Configs_Loc(core->configs, type)->name);
    else if( row->action == REVCONFIG_MINIMENU_OPNPC6 )
        GameCore_SayExamined(
            core, Configs_Npc(core->configs, type)->desc, Configs_Npc(core->configs, type)->name);
    else
        return false;
    return true;
}

/* Of a loc and an npc the server says it, if it knows the question. */
static bool
examine(
    struct GameCore* core,
    struct UIMinimenuOption const* row)
{
    if( core->revision->protocol->packetout_code(PKTOUT_NAME_OPLOC6) < 0 )
        return examine_here(core, row);
    if( row->action == REVCONFIG_MINIMENU_OPLOC6 )
        SESSION_SEND(core->session, net_out_oploc6(OUT, row->pick.secondary_id));
    else if( row->action == REVCONFIG_MINIMENU_OPNPC6 )
        SESSION_SEND(core->session, net_out_opnpc6(OUT, row->pick.secondary_id));
    else
        return false;
    return true;
}

void
GameCore_RunWorldMenuRow(
    struct GameCore* core,
    struct UIMinimenuOption const* row,
    int x,
    int y)
{
    int const op = row->action_index + 1;
    struct WorldClick click;

    if( !GameWorld_Map(core->world, row->pick.view_id) )
        return; /* the boat went while the menu was open */
    if( examine(core, row) )
        return;
    /* A walk has its mark when it goes. */
    if( row->pick.kind != UI_MINIMENU_PICK_TERRAIN && row->pick.kind != UI_MINIMENU_PICK_HEADING )
    {
        mark(core, UI_CROSS_INTERACT, row->text, x, y);
        tell_scripts(core, &row->pick);
    }
    click = Pointer_ReadWorldRow(&core->pointer, core->interface, core->world, &row->pick);
    switch( click.kind )
    {
    case WORLD_CLICK_NOTHING:
        break;
    case WORLD_CLICK_GROUND:
        if( walk(core, &click) )
            mark(core, UI_CROSS_WALK, "", x, y);
        break;
    case WORLD_CLICK_NPC:
        go_there(core, &click);
        send_npc(core, &click, op);
        break;
    case WORLD_CLICK_PLAYER:
        go_there(core, &click);
        send_player(core, &click, op);
        break;
    case WORLD_CLICK_LOC:
        go_there(core, &click);
        send_loc(core, &click, op);
        break;
    case WORLD_CLICK_ITEM:
        go_there(core, &click);
        send_item(core, &click, op);
        break;
    case WORLD_CLICK_BOAT:
        SESSION_SEND(
            core->session, net_out_opworldentity(OUT, row->pick.secondary_id + 1, click.what));
        break;
    case WORLD_CLICK_HEADING:
        GameCore_SetHeading(core, click.what);
        mark(core, UI_CROSS_WALK, "", x, y);
        break;
    }
}
