/* PluginExec, of the world: who and what is there, and what is under the pointer. Tiles are
 * absolute; fine units count from the corner of the map in use, a tile is 128. */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/plugin_changes.h"
#include "game/rs_healthbar.h"
#include "game/rs_hint_arrow.h"
#include "net/jbase37.h"
#include "plugins/plugins.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/ground.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static bool
has_root_map(struct GameCore const* core)
{
    return GameWorld_HasMap(core->world, WORLDVIEW_ROOT);
}

/* ---- actors ---- */

static int
get_action_sequence(struct WorldEntityFacet_Animation const* animation)
{
    return animation->primary.anim_id > 0 ? animation->primary.anim_id : -1;
}

/* The tile that the server has him on: a step that he has still to walk counts. */
static void
get_server_tile(
    struct WorldEntityFacet_Pathing const* pathing,
    struct WorldEntityFacet_GridPosition const* grid,
    int base_x,
    int base_z,
    int* out_x,
    int* out_z)
{
    *out_x = base_x + (pathing->route_length > 0 ? pathing->route_x[0] : grid->x);
    *out_z = base_z + (pathing->route_length > 0 ? pathing->route_z[0] : grid->z);
}

/* The tile that the player walks to, absolute. */
static bool
get_walk_target(
    struct GameCore* core,
    int* out_x,
    int* out_z)
{
    struct MinimapView const* const map = &core->minimap.view;
    struct Worldview const* view;

    if( !MinimapView_HasFlag(map) ||
        !WorldviewRegistry_IsLive(&core->world->views, map->flag_view) )
        return false;
    view = &core->world->views.views[map->flag_view];
    *out_x = view->world->_base_tile_x + map->flag_tile_x;
    *out_z = view->world->_base_tile_z + map->flag_tile_z;
    return true;
}

static void
fill_player(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    struct ToriRS_PlayerSnapshot* out)
{
    struct World const* const root = GameWorld_GetRootMap(core->world);
    int const home = player->view_placement.home_view;
    struct Worldview const* const deck =
        home != WORLDVIEW_ROOT && WorldviewRegistry_IsLive(&core->world->views, home)
            ? &core->world->views.views[home]
            : NULL;
    char const* const name = GameWorld_GetPlayerName(core->world, player);

    *out = (struct ToriRS_PlayerSnapshot){
        .level = player->grid_position.level,
        .fine_x = (int)player->draw_position.x,
        .fine_z = (int)player->draw_position.z,
        .flag_x = -1,
        .flag_z = -1,
        .server_pid = player->server_pid,
        .element_id = player->element_id,
        .combat_level = player->combat_level,
        .gender = player->gender,
        .orientation = player->orientation.yaw & 2047,
        .anim_id = get_action_sequence(&player->animation),
        .interacting = player->facing.entity_id < 0 ? -1 : player->facing.entity_id,
    };
    get_server_tile(
        &player->pathing,
        &player->grid_position,
        deck ? deck->base_x : root->_base_tile_x,
        deck ? deck->base_z : root->_base_tile_z,
        &out->true_x,
        &out->true_z);
    out->dest_x = out->true_x;
    out->dest_z = out->true_z;
    if( player == GameWorld_LocalPlayer(core->world) &&
        get_walk_target(core, &out->flag_x, &out->flag_z) )
    {
        out->dest_x = out->flag_x;
        out->dest_z = out->flag_z;
    }
    if( !Base37_IsInvalidName(name) )
        snprintf(out->name, sizeof(out->name), "%s", name);
}

void
GameCore_FillNpcSnapshot(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc,
    struct ToriRS_NpcSnapshot* out)
{
    struct World const* const world = GameWorld_GetRootMap(core->world);
    int const bar = npc->combat.healthbar_type;

    *out = (struct ToriRS_NpcSnapshot){
        .server_slot = npc->server_slot,
        .npc_id = npc->npc_id,
        .base_npc_id = npc->base_npc_id,
        .combat_level = npc->combat_level,
        .size = npc->size > 0 ? npc->size : 1,
        .level = npc->grid_position.level,
        .fine_x = (int)npc->draw_position.x,
        .fine_z = (int)npc->draw_position.z,
        .element_id = npc->element_id,
        .visible_ops = npc->visible_ops,
        .health_ratio = -1,
        .health_scale = -1,
        .orientation = npc->orientation.yaw & 2047,
        .anim_id = get_action_sequence(&npc->animation),
        .interacting = npc->facing.entity_id < 0 ? -1 : npc->facing.entity_id,
    };
    get_server_tile(
        &npc->pathing,
        &npc->grid_position,
        world->_base_tile_x,
        world->_base_tile_z,
        &out->true_x,
        &out->true_z);
    if( bar >= 0 )
    {
        struct RS_HealthbarType const* const type =
            RS_Healthbars_TypeFor(Configs_Healthbars(core->configs), bar);

        out->health_ratio = npc->combat.healthbar_end_fill;
        out->health_scale = type->width > 0 ? type->width : RS_HEALTHBAR_DEFAULT_WIDTH;
    }
    snprintf(out->name, sizeof(out->name), "%s", npc->labels->name);
}

static int
local_player(
    void* core,
    struct ToriRS_PlayerSnapshot* out)
{
    struct WorldEntity_Player const* const player =
        GameWorld_LocalPlayer(((struct GameCore*)core)->world);

    if( !player || !has_root_map(core) )
        return 0;
    fill_player(core, player, out);
    return 1;
}

static int
player_next(
    void* user,
    int iterator,
    struct ToriRS_PlayerSnapshot* out)
{
    struct GameCore* const core = user;
    struct WorldEntity_Player const* const player = GameWorld_NextPlayer(core->world, &iterator);

    if( player )
        fill_player(core, player, out);
    return iterator;
}

static int
npc_next(
    void* user,
    int iterator,
    struct ToriRS_NpcSnapshot* out)
{
    struct GameCore* const core = user;
    struct WorldEntity_NPC const* const npc = GameWorld_NextNpc(core->world, &iterator);

    if( npc )
        GameCore_FillNpcSnapshot(core, npc, out);
    return iterator;
}

static int
npc_by_slot(
    void* user,
    int slot,
    struct ToriRS_NpcSnapshot* out)
{
    struct GameCore* const core = user;
    struct WorldEntity_NPC const* const npc = GameWorld_FindNpc(core->world, slot);

    if( npc )
        GameCore_FillNpcSnapshot(core, npc, out);
    return npc != NULL;
}

/* ---- items, locs ---- */

void
GameCore_FillItemSnapshot(
    struct GameCore* core,
    struct WorldEntity_ObjStack const* item,
    struct ToriRS_GroundItemSnapshot* out)
{
    struct World const* const world = GameWorld_GetRootMap(core->world);

    *out = (struct ToriRS_GroundItemSnapshot){
        .obj_id = item->obj_id,
        .count = item->count,
        .cost = item->obj_id >= 0 ? Configs_Obj(core->configs, item->obj_id)->cost : 0,
        .tile_x = world->_base_tile_x + item->grid_position.x,
        .tile_z = world->_base_tile_z + item->grid_position.z,
        .level = item->grid_position.level,
        .element_id = item->element_id,
    };
    snprintf(out->name, sizeof(out->name), "%s", item->name);
}

static int
item_next(
    void* user,
    int iterator,
    struct ToriRS_GroundItemSnapshot* out)
{
    struct GameCore* const core = user;
    struct WorldEntity_ObjStack const* const item =
        GameWorld_NextItem(GameWorld_GetRootMap(core->world), &iterator);

    if( item )
        GameCore_FillItemSnapshot(core, item, out);
    return iterator;
}

static int
next_loc_snapshot(
    struct World const* world,
    int iterator,
    struct ToriRS_ScenerySnapshot* out)
{
    struct WorldEntity_Scenery const* const loc = GameWorld_NextLoc(world, &iterator);

    if( !loc )
        return -1;
    *out = (struct ToriRS_ScenerySnapshot){
        .loc_id = loc->loc_id,
        .tile_x = world->_base_tile_x + loc->grid_position.x,
        .tile_z = world->_base_tile_z + loc->grid_position.z,
        .level = loc->grid_position.level,
        .size_x = loc->size_x > 0 ? loc->size_x : 1,
        .size_z = loc->size_z > 0 ? loc->size_z : 1,
        .shape = loc->shape,
        .angle = loc->angle,
        .element_id = loc->element_id,
        .interactive = loc->interactive,
    };
    snprintf(out->name, sizeof(out->name), "%s", loc->info->name);
    for( int i = 0; i < 5; i++ )
        if( loc->info->actions[i].name[0] )
            out->visible_ops |= (uint8_t)(1u << i);
    return iterator;
}

static int
loc_next(
    void* user,
    int iterator,
    struct ToriRS_ScenerySnapshot* out)
{
    return next_loc_snapshot(GameWorld_GetRootMap(((struct GameCore*)user)->world), iterator, out);
}

static int
loc_anim_next(
    void* user,
    int iterator,
    struct ToriRS_LocAnimSnapshot* out)
{
    struct Plugins const* const p = ((struct GameCore*)user)->plugins;
    int const at = iterator < 0 ? 0 : iterator;

    if( at >= p->loc_anim_count )
        return -1;
    *out = p->loc_anims[at];
    return at + 1;
}

/* ---- the map, and boats on it ---- */

static bool
scene_origin(
    void* user,
    int* x,
    int* z)
{
    struct GameCore const* const core = user;

    if( !has_root_map(core) )
        return false;
    *x = GameWorld_GetRootMap(core->world)->_base_tile_x;
    *z = GameWorld_GetRootMap(core->world)->_base_tile_z;
    return true;
}

static bool
instance_zone(
    void* user,
    int level,
    int zone_x,
    int zone_z,
    struct ToriRS_InstanceZone* out)
{
    int32_t const packed = GameWorld_FindInstanceSource(
        ((struct GameCore*)user)->world, WORLDVIEW_ROOT, zone_x, zone_z, level);

    if( packed == 0 )
        return false;
    *out = (struct ToriRS_InstanceZone){
        .template_tile_x = (packed >> 14 & 0x3ff) * 8,
        .template_tile_z = (packed >> 3 & 0x7ff) * 8,
        .template_level = packed >> 24 & 3,
        .rotation = packed >> 1 & 3,
    };
    return true;
}

/* NULL: there is no such boat. */
static struct Wev const*
get_boat(
    struct GameWorld* w,
    int view)
{
    if( view <= WORLDVIEW_ROOT || view >= WORLDVIEW_MAX || !Wevs_IsLive(&w->boats, view) ||
        !WorldviewRegistry_IsLive(&w->views, view) )
        return NULL;
    return Wevs_Get(&w->boats, view)->config ? Wevs_Get(&w->boats, view) : NULL;
}

static int
boat_next(
    void* user,
    int iterator,
    struct ToriRS_WorldEntitySnapshot* out)
{
    struct GameWorld* const w = ((struct GameCore*)user)->world;

    for( int view = iterator < 1 ? 1 : iterator + 1; view < WORLDVIEW_MAX; view++ )
    {
        struct Wev const* const boat = get_boat(w, view);
        struct Worldview const* const deck = &w->views.views[view];

        if( !boat )
            continue;
        *out = (struct ToriRS_WorldEntitySnapshot){
            .id = view,
            .parent_view = boat->parent_view_id,
            .config_id = boat->config_id,
            .fine_x = boat->x,
            .fine_z = boat->z,
            .angle = boat->angle & 2047,
            .level = boat->parent_level,
            .deck_level = GameWorld_GetDeckLevel(w, view),
            .base_x = deck->base_x,
            .base_z = deck->base_z,
            .size_x = deck->size_x_tiles,
            .size_z = deck->size_z_tiles,
        };
        return view;
    }
    return -1;
}

static int
boat_loc_next(
    void* user,
    int view,
    int iterator,
    struct ToriRS_ScenerySnapshot* out)
{
    struct GameWorld* const w = ((struct GameCore*)user)->world;

    return get_boat(w, view) && GameWorld_GetMap(w, view)
               ? next_loc_snapshot(GameWorld_GetMap(w, view), iterator, out)
               : -1;
}

/* A place of the deck's map, in fine units from its corner, becomes one of the big map,
 * absolute. */
static int
boat_to_main(
    void* user,
    int view,
    int deck_x,
    int deck_z,
    int* out_x,
    int* out_z)
{
    struct GameWorld* const w = ((struct GameCore*)user)->world;

    if( !get_boat(w, view) || !GameWorld_HasMap(w, WORLDVIEW_ROOT) )
        return 0;
    GameWorld_DeckToRootPosition(w, view, &deck_x, &deck_z);
    *out_x = deck_x + w->root->_base_tile_x * 128;
    *out_z = deck_z + w->root->_base_tile_z * 128;
    return 1;
}

/* ---- under the pointer, as the last picture was (pick.c) ---- */

/* A deck's tile is nearer than the water under it. */
static int
hover_tile(
    void* user,
    int* out_x,
    int* out_z,
    int* out_level)
{
    struct GameCore* const core = user;
    struct ToriRS_PickResult const* const at = &core->pointer.picked.tile;
    bool const deck =
        at->hover_view_valid && WorldviewRegistry_IsLive(&core->world->views, at->hover_view);
    struct World const* const world =
        GameWorld_GetMap(core->world, deck ? at->hover_view : WORLDVIEW_ROOT);
    int const x = deck ? at->hover_view_x : at->hover_tile_x;
    int const z = deck ? at->hover_view_z : at->hover_tile_z;

    if( !deck && !at->hover_tile_valid )
        return 0;
    *out_x = world->_base_tile_x + x;
    *out_z = world->_base_tile_z + z;
    *out_level =
        Ground_GetWalkedLevel(world, x, z, deck ? at->hover_view_level : at->hover_tile_level);
    return 1;
}

static int
hover_kind(enum World_PickType type)
{
    switch( type )
    {
    case WORLD_PICK_SCENERY:
        return TORIRS_HOVER_SCENERY;
    case WORLD_PICK_NPC:
        return TORIRS_HOVER_NPC;
    case WORLD_PICK_PLAYER:
        return TORIRS_HOVER_PLAYER;
    case WORLD_PICK_OBJSTACK:
        return TORIRS_HOVER_OBJ;
    default:
        return TORIRS_HOVER_NONE;
    }
}

static int
hover_entity(
    void* user,
    struct ToriRS_HoverTarget* out)
{
    struct GameCore* const core = user;
    struct World const* const root = GameWorld_GetRootMap(core->world);

    for( int i = 0; i < core->pointer.picked.set.count; i++ )
    {
        struct World_Picked const* const hit = &core->pointer.picked.set.items[i];
        int const kind = hover_kind(hit->type);

        if( kind == TORIRS_HOVER_NONE )
            continue;
        *out = (struct ToriRS_HoverTarget){
            .kind = kind,
            .element_id =
                kind == TORIRS_HOVER_SCENERY ? core->pointer.picked.locs[i] : hit->element_id,
            .tile_x = root->_base_tile_x + hit->tile_x,
            .tile_z = root->_base_tile_z + hit->tile_z,
            .level = Ground_GetWalkedLevel(root, hit->tile_x, hit->tile_z, hit->tile_level),
        };
        return 1;
    }
    return 0;
}

/* ---- the hint arrow ---- */

static int
hint_arrow_set(
    void* user,
    int kind,
    int a,
    int b)
{
    struct GameCore* const core = user;
    struct RS_HintArrow* const arrow = &core->overlays.hint;

    core->picture_dirty = true;
    if( kind == TORIRS_HINT_ARROW_NONE )
        RS_HintArrow_Set(arrow, RS_HINT_ARROW_WIRE_CLEAR, 0, 0, 0);
    else if( kind == TORIRS_HINT_ARROW_TILE )
        RS_HintArrow_Set(arrow, RS_HINT_ARROW_COORD, a, b, arrow->height);
    else
    {
        assert(kind == TORIRS_HINT_ARROW_NPC);
        if( !GameWorld_FindNpc(core->world, a) )
            return 0;
        RS_HintArrow_Set(arrow, RS_HINT_ARROW_NPC, a, 0, 0);
    }
    return 1;
}

static int
hint_arrow_get(
    void* user,
    struct ToriRS_HintArrowInfo* out)
{
    struct RS_HintArrow const* const arrow = &((struct GameCore*)user)->overlays.hint;

    if( arrow->type == RS_HINT_ARROW_NPC )
    {
        out->kind = TORIRS_HINT_ARROW_NPC;
        out->npc_slot = arrow->target;
    }
    else if( arrow->type == RS_HINT_ARROW_COORD )
    {
        out->kind = TORIRS_HINT_ARROW_TILE;
        out->tile_x = arrow->target;
        out->tile_z = arrow->tile_z;
    }
    else if( arrow->type == RS_HINT_ARROW_PLAYER )
    {
        out->kind = TORIRS_HINT_ARROW_PLAYER;
        out->player_pid = arrow->target;
    }
    else
        return 0;
    return 1;
}

void
PluginExec_World(struct ToriRS_PluginEngine* t)
{
    t->local_player = local_player;
    t->player_next = player_next;
    t->npc_next = npc_next;
    t->npc_by_slot = npc_by_slot;
    t->obj_next = item_next;
    t->loc_next = loc_next;
    t->loc_anim_next = loc_anim_next;
    t->scene_origin = scene_origin;
    t->instance_zone = instance_zone;
    t->world_entity_next = boat_next;
    t->world_entity_loc_next = boat_loc_next;
    t->world_entity_to_main = boat_to_main;
    t->hover_tile = hover_tile;
    t->hover_entity = hover_entity;
    t->hint_arrow_set = hint_arrow_set;
    t->hint_arrow_get = hint_arrow_get;
}
