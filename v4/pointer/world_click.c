#include "pointer/world_click.h"

#include "game/rs_minimap_state.h"
#include "pointer/pointer.h"
#include "toridraw.h"
#include "ui/minimap_view.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/world.h"

#include <assert.h>
#include <math.h>

/* ---- who and what ---- */

static void
read_npc(
    struct GameWorld* world,
    struct UIMinimenuPick const* pick,
    struct WorldClick* click)
{
    struct WorldEntity_NPC const* const npc = GameWorld_FindNpcByEntityId(world, pick->id);

    if( !npc || npc->server_slot < 0 )
        return;
    click->kind = WORLD_CLICK_NPC;
    click->what = npc->server_slot;
    click->goal = GameWorld_MakeNpcGoal(npc);
}

static void
read_player(
    struct GameWorld* world,
    struct UIMinimenuPick const* pick,
    struct WorldClick* click)
{
    struct WorldEntity_Player const* const player = GameWorld_FindPlayerByEntityId(world, pick->id);

    if( !player || player->server_pid < 0 || player->server_pid == GameWorld_LocalPid(world) )
        return;
    click->kind = WORLD_CLICK_PLAYER;
    click->what = player->server_pid;
    click->goal = GameWorld_MakePlayerGoal(player);
}

/* A loc and an item have their type and their tile in the row. */
static void
read_tile(
    struct UIMinimenuPick const* pick,
    struct WorldClick* click)
{
    click->what = pick->secondary_id;
    click->x = click->map_x + pick->tertiary_id;
    click->z = click->map_z + pick->quaternary_id;
}

static void
read_loc(
    struct Pointer const* p,
    struct GameWorld* world,
    struct UIMinimenuPick const* pick,
    struct WorldClick* click)
{
    int view;
    struct WorldEntity_Scenery const* const loc =
        PointerPicks_FindLoc(&p->picked, world, pick->id, &view);

    if( !loc )
        return;
    click->kind = WORLD_CLICK_LOC;
    read_tile(pick, click);
    click->goal = GameWorld_MakeLocGoal(loc, pick->tertiary_id, pick->quaternary_id);
}

struct WorldClick
Pointer_ResolveWorldRow(
    struct Pointer const* p,
    struct Interface* ui,
    struct GameWorld* world,
    struct UIMinimenuPick const* pick)
{
    struct UITargetSelect const* const armed = &p->armed;
    struct World const* const map = GameWorld_GetMap(world, pick->view_id);
    struct WorldClick click = { .uses_selection = armed->obj.active || armed->target.active,
                                .is_on_deck = pick->view_id != WORLDVIEW_ROOT };

    assert(p);
    assert(map);
    click.map_x = map->_base_tile_x;
    click.map_z = map->_base_tile_z;
    if( armed->obj.active )
        click.selection =
            (struct InterfaceCell){ armed->obj.component_id, armed->obj.slot, armed->obj.obj_id };
    else if( armed->target.active )
        click.selection = Interface_FindItemCell(ui, armed->target.component_id);
    if( pick->kind == UI_MINIMENU_PICK_NPC )
        read_npc(world, pick, &click);
    else if( pick->kind == UI_MINIMENU_PICK_PLAYER )
        read_player(world, pick, &click);
    else if( pick->kind == UI_MINIMENU_PICK_SCENERY )
        read_loc(p, world, pick, &click);
    else if( pick->kind == UI_MINIMENU_PICK_OBJ )
    {
        click.kind = WORLD_CLICK_ITEM;
        read_tile(pick, &click);
        click.goal = GameWorld_MakeItemGoal(pick->tertiary_id, pick->quaternary_id, false);
        click.beside = GameWorld_MakeItemGoal(pick->tertiary_id, pick->quaternary_id, true);
    }
    else if( pick->kind == UI_MINIMENU_PICK_TERRAIN && pick->secondary_id >= 0 )
    {
        click.kind = WORLD_CLICK_GROUND;
        click.x = pick->secondary_id;
        click.z = pick->tertiary_id;
    }
    else if( pick->kind == UI_MINIMENU_PICK_WEV && GameWorld_GetBoat(world, pick->id) )
    {
        click.kind = WORLD_CLICK_BOAT;
        click.what = pick->id;
    }
    else if( pick->kind == UI_MINIMENU_PICK_HEADING )
    {
        click.kind = WORLD_CLICK_HEADING;
        click.what = pick->id;
    }
    return click;
}

/* ---- on foot ---- */

bool
WorldClick_CanWalkTo(
    struct GameWorld* world,
    int x,
    int z)
{
    struct World const* const map = GameWorld_GetRootMap(world);
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(world);
    int const of_server_x = x - map->window_dx;
    int const of_server_z = z - map->window_dz;

    return me && !me->view_placement.parked && of_server_x >= 0 && of_server_z >= 0 &&
           of_server_x < map->_scene_size && of_server_z < map->_scene_size;
}

void
WorldClick_ClampWalkDistance(
    struct GameWorld* world,
    int most,
    int* x,
    int* z)
{
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(world);
    int from_x;
    int from_z;
    int dx;
    int dz;
    int over;

    assert(me);
    assert(x);
    assert(z);
    from_x = (int)me->draw_position.x >> 7;
    from_z = (int)me->draw_position.z >> 7;
    dx = from_x - *x;
    dz = from_z - *z;
    over = (int)sqrt((double)(dx * dx + dz * dz)) - most;
    if( most <= 0 || over <= 0 )
        return;
    *x = (from_x * over + *x * most) / (over + most);
    *z = (from_z * over + *z * most) / (over + most);
}

bool
WorldClick_ReadMiniMapClick(
    struct GameWorld* world,
    struct MinimapView const* view,
    int x,
    int y,
    struct MiniMapClick* click)
{
    int const yaw = MinimapView_Yaw(view);
    struct MinimapRotation const turned = { .sin = ToriDraw_Sin(yaw), .cos = ToriDraw_Cos(yaw) };
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(world);
    int right;
    int down;

    assert(click);
    if( !me || !(RS_MinimapPermissions(MinimapView_ToggleState(view)) & RS_MINIMAP_WALK) ||
        !MinimapView_ClickToFineOffset(
            view, &turned, x, y, &click->at_x, &click->at_y, &right, &down) )
        return false;
    click->yaw = yaw;
    click->from_x = (int)me->draw_position.x;
    click->from_z = (int)me->draw_position.z;
    click->x = (click->from_x + right) >> 7;
    click->z = (click->from_z - down) >> 7;
    return true;
}
