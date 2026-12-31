/*
 * What a row of the world does: one packet, and with it the mark of the click and the flag on the
 * map: on the tile of a loc and an item, taken down for somebody who moves. The server finds the
 * way there, and puts the flag where that leads.
 */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/rs_client_trigger.h"
#include "game/rs_cs2_host.h"
#include "game/rs_minimap_state.h"
#include "interface/cells.h"
#include "interface/interface.h"
#include "net/net_out.h"
#include "net/rev/pktnames.h"
#include "revision/revision.h"
#include "session/session.h"
#include "toridraw.h"
#include "ui/minimap_view.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/routes.h"
#include "world/world.h"

#include <assert.h>
#include <math.h>

#define OUT net->rev, net->random_out, buf, sizeof(buf)

struct Click
{
    struct GameCore* core;
    struct UIMinimenuPick const* pick;
    int op;                    /* 1..: what is done with nothing armed */
    bool armed;                /* an item or a spell is used on it */
    struct InterfaceCell with; /* obj -1: a spell */
    struct World const* map;   /* whose tiles they are: the big one, or a deck's */
};

static void
mark(
    struct GameCore* core,
    enum UICrossMode mode,
    char const* words,
    int x,
    int y)
{
    Phone_ShowTap(&core->phone, words, x, y);
    UICross_Show(&core->click_mark, mode, x, y);
    UITree_HostInputsChanged(&core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_POINTER));
}

/* ---- the way there ---- */

/* The player, if he may be sent to that tile, which counts from the map in use. It has to be one of
 * the map that the server speaks of: while another map is on its way, that one. The round map shows
 * tiles of it that the one in use does not have. */
static struct WorldEntity_Player const*
walker(
    struct GameCore* core,
    int x,
    int z)
{
    struct World const* const world = GameWorld_BigMap(core->world);
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);
    int const of_server_x = x - world->window_dx;
    int const of_server_z = z - world->window_dz;

    return me && !me->view_placement.parked && of_server_x >= 0 && of_server_z >= 0 &&
                   of_server_x < world->_scene_size && of_server_z < world->_scene_size
               ? me
               : NULL;
}

/* No further than the revision lets a click on the ground go. */
static void
keep_near(
    int most,
    struct WorldEntity_Player const* me,
    int* x,
    int* z)
{
    int const from_x = (int)me->draw_position.x >> 7;
    int const from_z = (int)me->draw_position.z >> 7;
    int const dx = from_x - *x;
    int const dz = from_z - *z;
    int const over = (int)sqrt((double)(dx * dx + dz * dz)) - most;

    if( most <= 0 || over <= 0 )
        return;
    *x = (from_x * over + *x * most) / (over + most);
    *z = (from_z * over + *z * most) / (over + most);
}

static void
send_walk(
    struct GameCore* core,
    struct World const* map,
    int x,
    int z)
{
    bool const runs = Device_IsKeyHeld(&core->device, TORIRSK_CTRL);

    SESSION_SEND(
        core->session,
        net_out_move_gameclick(OUT, map->_base_tile_x, map->_base_tile_z, &x, &z, 1, runs));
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
            OUT,
            map->_base_tile_x,
            map->_base_tile_z,
            way.x,
            way.z,
            way.count,
            Device_IsKeyHeld(&core->device, TORIRSK_CTRL)));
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

static bool
walk_own_way(
    struct GameCore* core,
    int x,
    int z)
{
    struct World const* const map = GameWorld_BigMap(core->world);
    struct WorldGoal const goal = GameWorld_GroundGoal(x, z);
    struct WorldRoute way;

    if( !GameWorld_FindRoute(core->world, &goal, &way) )
        return false;
    SESSION_SEND(
        core->session,
        net_out_move_gameclick(
            OUT,
            map->_base_tile_x,
            map->_base_tile_z,
            way.x,
            way.z,
            way.count,
            Device_IsKeyHeld(&core->device, TORIRSK_CTRL)));
    GameCore_SetMapFlag(core, WORLDVIEW_ROOT, way.x[0], way.z[0]);
    return true;
}

static bool
walk(
    struct GameCore* core,
    int x,
    int z)
{
    struct WorldEntity_Player const* const me = walker(core, x, z);

    if( !me )
        return false;
    if( finds_the_way(core) )
        return walk_own_way(core, x, z);
    keep_near(core->rules.features.ground_click_clamp_tiles, me, &x, &z);
    send_walk(core, GameWorld_BigMap(core->world), x, z);
    GameCore_SetMapFlag(core, WORLDVIEW_ROOT, x, z);
    return true;
}

void
GameCore_ClickMiniMap(
    struct GameCore* core,
    int x,
    int y)
{
    struct MinimapView const* const view = &core->minimap.view;
    int const yaw = MinimapView_Yaw(view);
    struct MinimapRotation const turned = { .sin = ToriDraw_Sin(yaw), .cos = ToriDraw_Cos(yaw) };
    struct World const* const world = GameWorld_BigMap(core->world);
    struct WorldEntity_Player const* me = GameWorld_LocalPlayer(core->world);
    int at_x;
    int at_y;
    int right;
    int down;
    int tile_x;
    int tile_z;
    struct WorldGoal goal;
    struct WorldRoute way;

    if( !me || !(RS_MinimapPermissions(MinimapView_ToggleState(view)) & RS_MINIMAP_WALK) ||
        !MinimapView_ClickToFineOffset(view, &turned, x, y, &at_x, &at_y, &right, &down) )
        return;
    tile_x = ((int)me->draw_position.x + right) >> 7;
    tile_z = ((int)me->draw_position.z - down) >> 7;
    me = walker(core, tile_x, tile_z);
    goal = GameWorld_GroundGoal(tile_x, tile_z);
    way = (struct WorldRoute){ .x = &tile_x, .z = &tile_z, .count = 1 };
    if( !me || (finds_the_way(core) && !GameWorld_FindRoute(core->world, &goal, &way)) )
        return;
    SESSION_SEND(
        core->session,
        net_out_move_minimapclick(
            OUT,
            world->_base_tile_x,
            world->_base_tile_z,
            way.x,
            way.z,
            way.count,
            Device_IsKeyHeld(&core->device, TORIRSK_CTRL),
            at_x,
            at_y,
            yaw,
            0,
            0,
            (int)me->draw_position.x,
            (int)me->draw_position.z,
            way.is_near));
    GameCore_SetMapFlag(core, WORLDVIEW_ROOT, way.x[0], way.z[0]);
}

/* ---- what is there ---- */

/* He goes there with the same click. On a deck the server finds the way alone, and says itself
 * where the flag goes. */
static void
go_to_tile(
    struct Click const* c,
    struct WorldGoal const* goal)
{
    if( c->pick->view_id != WORLDVIEW_ROOT )
        return;
    if( finds_the_way(c->core) )
        (void)walk_beside(c->core, goal);
    else
        GameCore_SetMapFlag(c->core, WORLDVIEW_ROOT, goal->x, goal->z);
}

/* Somebody may be elsewhere by the time that he is there. */
static void
go_to_somebody(
    struct Click const* c,
    struct WorldGoal const* goal)
{
    if( finds_the_way(c->core) )
        (void)walk_beside(c->core, goal);
    else
        GameCore_SetMapFlag(c->core, WORLDVIEW_ROOT, -1, -1);
}

static void
on_npc(struct Click const* c)
{
    struct WorldEntity_NPC const* const npc = GameWorld_NpcById(c->core->world, c->pick->id);
    struct WorldGoal goal;

    if( !npc || npc->server_slot < 0 )
        return;
    goal = GameWorld_NpcGoal(npc);
    go_to_somebody(c, &goal);
    if( c->armed && c->with.obj >= 0 )
        SESSION_SEND(
            c->core->session,
            net_out_opnpcu(OUT, npc->server_slot, c->with.obj, c->with.sub, c->with.component));
    else if( c->armed )
        SESSION_SEND(c->core->session, net_out_opnpct(OUT, npc->server_slot, c->with.component));
    else
        SESSION_SEND(c->core->session, net_out_opnpc(OUT, c->op, npc->server_slot));
}

static void
on_player(struct Click const* c)
{
    struct WorldEntity_Player const* const player =
        GameWorld_PlayerById(c->core->world, c->pick->id);
    struct WorldGoal goal;

    if( !player || player->server_pid < 0 ||
        player->server_pid == GameWorld_LocalPid(c->core->world) )
        return;
    goal = GameWorld_PlayerGoal(player);
    go_to_somebody(c, &goal);
    if( c->armed && c->with.obj >= 0 )
        SESSION_SEND(
            c->core->session,
            net_out_opplayeru(
                OUT, player->server_pid, c->with.obj, c->with.sub, c->with.component));
    else if( c->armed )
        SESSION_SEND(
            c->core->session, net_out_opplayert(OUT, player->server_pid, c->with.component));
    else
        SESSION_SEND(c->core->session, net_out_opplayer(OUT, c->op, player->server_pid));
}

static void
on_loc(struct Click const* c)
{
    int const loc = c->pick->secondary_id;
    int const x = c->map->_base_tile_x + c->pick->tertiary_id;
    int const z = c->map->_base_tile_z + c->pick->quaternary_id;
    int view;
    struct WorldEntity_Scenery const* const is = GameCore_FindLoc(c->core, c->pick->id, &view);
    struct WorldGoal goal;

    if( !is )
        return; /* gone since the menu was opened */
    goal = GameWorld_LocGoal(is, c->pick->tertiary_id, c->pick->quaternary_id);
    go_to_tile(c, &goal);
    if( c->armed && c->with.obj >= 0 )
        SESSION_SEND(
            c->core->session,
            net_out_oplocu(OUT, x, z, loc, c->with.obj, c->with.sub, c->with.component));
    else if( c->armed )
        SESSION_SEND(c->core->session, net_out_oploct(OUT, x, z, loc, c->with.component));
    else
        SESSION_SEND(c->core->session, net_out_oploc(OUT, c->op, x, z, loc));
}

static void
go_to_item(struct Click const* c)
{
    int const x = c->pick->tertiary_id;
    int const z = c->pick->quaternary_id;
    struct WorldGoal const on = GameWorld_ItemGoal(x, z, false);
    struct WorldGoal const beside = GameWorld_ItemGoal(x, z, true);

    if( !finds_the_way(c->core) )
        go_to_tile(c, &on);
    else if( !walk_beside(c->core, &on) )
        (void)walk_beside(c->core, &beside);
}

static void
on_item(struct Click const* c)
{
    int const obj = c->pick->secondary_id;
    int const x = c->map->_base_tile_x + c->pick->tertiary_id;
    int const z = c->map->_base_tile_z + c->pick->quaternary_id;

    go_to_item(c);
    if( c->armed && c->with.obj >= 0 )
        SESSION_SEND(
            c->core->session,
            net_out_opobju(OUT, x, z, obj, c->with.obj, c->with.sub, c->with.component));
    else if( c->armed )
        SESSION_SEND(c->core->session, net_out_opobjt(OUT, x, z, obj, c->with.component));
    else
        SESSION_SEND(c->core->session, net_out_opobj(OUT, c->op, x, z, obj));
}

/* The server knows what is meant by it: at the helm a course, else the rail that is nearest. */
static bool
on_ground(struct Click const* c)
{
    int const x = c->pick->secondary_id;
    int const z = c->pick->tertiary_id;

    if( x < 0 )
        return false;
    if( Wevs_AboardView(&c->core->world->boats) == WORLDVIEW_ROOT &&
        c->pick->view_id == WORLDVIEW_ROOT )
        return walk(c->core, x, z);
    send_walk(c->core, c->map, x, z);
    return true;
}

/* The cache has a script for each kind of thing that is clicked. */
static void
tell_scripts(struct Click const* c)
{
    struct RS_CS2Host const* const host = c->core->cs2;
    struct RS_ClientOpContext about;
    int script = -1;
    int kind = RS_CLIENTOP_NPC;

    if( c->pick->kind == UI_MINIMENU_PICK_NPC )
        script = host->script_onclick_npc;
    else if( c->pick->kind == UI_MINIMENU_PICK_SCENERY )
    {
        kind = RS_CLIENTOP_LOC;
        script = host->script_onclick_loc;
    }
    else if( c->pick->kind == UI_MINIMENU_PICK_OBJ )
    {
        kind = RS_CLIENTOP_OBJ;
        script = host->script_onclick_obj;
    }
    else if( c->pick->kind == UI_MINIMENU_PICK_PLAYER )
    {
        kind = RS_CLIENTOP_PLAYER;
        script = host->script_onclick_player;
    }
    if( script < 0 || !GameCore_FindScriptSubject(c->core, kind, c->pick->id, &about) )
        return;
    about.script_id = script;
    GameCore_QueueScriptAbout(c->core, script, &about);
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
    struct UITargetSelect const* const armed = &core->armed;
    struct Click click = { .core = core,
                           .pick = &row->pick,
                           .op = row->action_index + 1,
                           .armed = true,
                           .map = GameWorld_Map(core->world, row->pick.view_id) };

    if( !click.map )
        return; /* the boat went while the menu was open */
    if( examine(core, row) )
        return;
    /* A walk has its mark when it goes. */
    if( row->pick.kind != UI_MINIMENU_PICK_TERRAIN && row->pick.kind != UI_MINIMENU_PICK_HEADING )
    {
        mark(core, UI_CROSS_INTERACT, row->text, x, y);
        tell_scripts(&click);
    }
    if( armed->obj.active )
        click.with =
            (struct InterfaceCell){ armed->obj.component_id, armed->obj.slot, armed->obj.obj_id };
    else if( armed->target.active )
        click.with = Interface_FindItemCell(core->interface, armed->target.component_id);
    else
        click.armed = false;
    switch( row->pick.kind )
    {
    case UI_MINIMENU_PICK_TERRAIN:
        if( on_ground(&click) )
            mark(core, UI_CROSS_WALK, "", x, y);
        break;
    case UI_MINIMENU_PICK_NPC:
        on_npc(&click);
        break;
    case UI_MINIMENU_PICK_PLAYER:
        on_player(&click);
        break;
    case UI_MINIMENU_PICK_SCENERY:
        on_loc(&click);
        break;
    case UI_MINIMENU_PICK_OBJ:
        on_item(&click);
        break;
    case UI_MINIMENU_PICK_WEV: /* a boat, by its view */
        if( Wevs_IsLive(&core->world->boats, row->pick.id) )
            SESSION_SEND(
                core->session,
                net_out_opworldentity(OUT, row->pick.secondary_id + 1, row->pick.id));
        break;
    case UI_MINIMENU_PICK_HEADING:
        GameCore_SetHeading(core, row->pick.id);
        mark(core, UI_CROSS_WALK, "", x, y);
        break;
    default:
        break;
    }
}
