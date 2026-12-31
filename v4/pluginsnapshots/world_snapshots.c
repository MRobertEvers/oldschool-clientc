#include "pluginsnapshots/world_snapshots.h"

#include "game/rs_hint_arrow.h"
#include "net/jbase37.h"
#include "render/torirs_pick.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/ground.h"
#include "world/world_pickset.h"

#include <assert.h>
#include <stdio.h>

enum
{
    ANGLE_MASK = 2047, /* 2048 is a full turn */
    ZONE_TILES = 8,
    LOC_OPTIONS = 5
};

/* ---- actors ---- */

static int
get_action_sequence(struct WorldEntityFacet_Animation const* animation)
{
    return animation->primary.anim_id > 0 ? animation->primary.anim_id : -1;
}

static int
get_faced_entity(struct WorldEntityFacet_Facing const* facing)
{
    return facing->entity_id < 0 ? -1 : facing->entity_id;
}

/* The tile on which the server has the actor: it counts a step that is still to be walked. */
static void
find_server_tile(
    struct WorldEntityFacet_Pathing const* pathing,
    struct WorldEntityFacet_GridPosition const* grid,
    int base_x,
    int base_z,
    int* tile_x,
    int* tile_z)
{
    bool const is_walking = pathing->route_length > 0;

    *tile_x = base_x + (is_walking ? pathing->route_x[0] : grid->x);
    *tile_z = base_z + (is_walking ? pathing->route_z[0] : grid->z);
}

/* Of a player on a boat the server's tiles count from the deck's map. */
static void
find_player_base(
    struct GameWorld const* world,
    int home_view,
    int* base_x,
    int* base_z)
{
    struct World const* const root = GameWorld_GetRootMap(world);

    if( home_view != WORLDVIEW_ROOT && GameWorld_HasView(world, home_view) )
    {
        *base_x = GameWorld_GetView(world, home_view)->base_x;
        *base_z = GameWorld_GetView(world, home_view)->base_z;
        return;
    }
    *base_x = root->_base_tile_x;
    *base_z = root->_base_tile_z;
}

void
PluginSnapshots_FillPlayer(
    struct GameWorld* world,
    struct WorldEntity_Player const* player,
    struct WalkTarget const* walk_target,
    struct ToriRS_PlayerSnapshot* out)
{
    char const* const name = GameWorld_GetPlayerName(world, player);
    int base_x;
    int base_z;

    assert(player);
    assert(out);
    *out = (struct ToriRS_PlayerSnapshot){
        .level = player->grid_position.level,
        .fine_x = (int)player->draw_position.x,
        .fine_z = (int)player->draw_position.z,
        .flag_x = walk_target ? walk_target->tile_x : -1,
        .flag_z = walk_target ? walk_target->tile_z : -1,
        .server_pid = player->server_pid,
        .element_id = player->element_id,
        .combat_level = player->combat_level,
        .gender = player->gender,
        .orientation = player->orientation.yaw & ANGLE_MASK,
        .anim_id = get_action_sequence(&player->animation),
        .interacting = get_faced_entity(&player->facing),
    };
    find_player_base(world, player->view_placement.home_view, &base_x, &base_z);
    find_server_tile(
        &player->pathing, &player->grid_position, base_x, base_z, &out->true_x, &out->true_z);
    out->dest_x = walk_target ? walk_target->tile_x : out->true_x;
    out->dest_z = walk_target ? walk_target->tile_z : out->true_z;
    if( !Base37_IsInvalidName(name) )
        snprintf(out->name, sizeof(out->name), "%s", name);
}

void
PluginSnapshots_FillNpc(
    struct GameWorld* world,
    struct WorldEntity_NPC const* npc,
    int healthbar_width,
    struct ToriRS_NpcSnapshot* out)
{
    struct World const* const root = GameWorld_GetRootMap(world);
    bool const has_healthbar = npc->combat.healthbar_type >= 0;

    assert(out);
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
        .health_ratio = has_healthbar ? npc->combat.healthbar_end_fill : -1,
        .health_scale = has_healthbar ? healthbar_width : -1,
        .orientation = npc->orientation.yaw & ANGLE_MASK,
        .anim_id = get_action_sequence(&npc->animation),
        .interacting = get_faced_entity(&npc->facing),
    };
    find_server_tile(
        &npc->pathing,
        &npc->grid_position,
        root->_base_tile_x,
        root->_base_tile_z,
        &out->true_x,
        &out->true_z);
    snprintf(out->name, sizeof(out->name), "%s", npc->labels->name);
}

/* ---- what lies and stands on a map ---- */

void
PluginSnapshots_FillGroundItem(
    struct GameWorld* world,
    struct WorldEntity_ObjStack const* item,
    int cost,
    struct ToriRS_GroundItemSnapshot* out)
{
    struct World const* const root = GameWorld_GetRootMap(world);

    assert(item);
    assert(out);
    *out = (struct ToriRS_GroundItemSnapshot){
        .obj_id = item->obj_id,
        .count = item->count,
        .cost = cost,
        .tile_x = root->_base_tile_x + item->grid_position.x,
        .tile_z = root->_base_tile_z + item->grid_position.z,
        .level = item->grid_position.level,
        .element_id = item->element_id,
    };
    snprintf(out->name, sizeof(out->name), "%s", item->name);
}

int
PluginSnapshots_NextLoc(
    struct World const* map,
    int iterator,
    struct ToriRS_ScenerySnapshot* out)
{
    struct WorldEntity_Scenery const* const loc = GameWorld_NextLoc(map, &iterator);

    assert(out);
    if( !loc )
        return -1;
    *out = (struct ToriRS_ScenerySnapshot){
        .loc_id = loc->loc_id,
        .tile_x = map->_base_tile_x + loc->grid_position.x,
        .tile_z = map->_base_tile_z + loc->grid_position.z,
        .level = loc->grid_position.level,
        .size_x = loc->size_x > 0 ? loc->size_x : 1,
        .size_z = loc->size_z > 0 ? loc->size_z : 1,
        .shape = loc->shape,
        .angle = loc->angle,
        .element_id = loc->element_id,
        .interactive = loc->interactive,
    };
    snprintf(out->name, sizeof(out->name), "%s", loc->info->name);
    for( int i = 0; i < LOC_OPTIONS; i++ )
        if( loc->info->actions[i].name[0] )
            out->visible_ops |= (uint8_t)(1u << i);
    return iterator;
}

bool
PluginSnapshots_FillInstanceZone(
    int32_t packed,
    struct ToriRS_InstanceZone* out)
{
    assert(out);
    if( packed == 0 )
        return false;
    *out = (struct ToriRS_InstanceZone){
        .template_tile_x = (packed >> 14 & 0x3ff) * ZONE_TILES,
        .template_tile_z = (packed >> 3 & 0x7ff) * ZONE_TILES,
        .template_level = packed >> 24 & 3,
        .rotation = packed >> 1 & 3,
    };
    return true;
}

/* ---- boats ---- */

/* NULL: there is none on that view. */
static struct Wev const*
find_boat(
    struct GameWorld* world,
    int view)
{
    struct Wev const* const boat =
        GameWorld_HasView(world, view) ? GameWorld_GetBoat(world, view) : NULL;

    return boat && boat->config ? boat : NULL;
}

int
PluginSnapshots_NextBoat(
    struct GameWorld* world,
    int iterator,
    struct ToriRS_WorldEntitySnapshot* out)
{
    assert(world);
    assert(out);
    for( int view = iterator < 1 ? 1 : iterator + 1; view < WORLDVIEW_MAX; view++ )
    {
        struct Wev const* const boat = find_boat(world, view);
        struct Worldview const* deck;

        if( !boat )
            continue;
        deck = GameWorld_GetView(world, view);
        *out = (struct ToriRS_WorldEntitySnapshot){
            .id = view,
            .parent_view = boat->parent_view_id,
            .config_id = boat->config_id,
            .fine_x = boat->x,
            .fine_z = boat->z,
            .angle = boat->angle & ANGLE_MASK,
            .level = boat->parent_level,
            .deck_level = GameWorld_GetDeckLevel(world, view),
            .base_x = deck->base_x,
            .base_z = deck->base_z,
            .size_x = deck->size_x_tiles,
            .size_z = deck->size_z_tiles,
        };
        return view;
    }
    return -1;
}

struct World const*
PluginSnapshots_FindBoatMap(
    struct GameWorld* world,
    int view)
{
    return find_boat(world, view) ? GameWorld_GetMap(world, view) : NULL;
}

bool
PluginSnapshots_ConvertDeckToRoot(
    struct GameWorld* world,
    int view,
    int deck_x,
    int deck_z,
    int* root_x,
    int* root_z)
{
    struct World const* root;

    assert(root_x);
    assert(root_z);
    if( !find_boat(world, view) || !GameWorld_HasMap(world, WORLDVIEW_ROOT) )
        return false;
    root = GameWorld_GetRootMap(world);
    GameWorld_DeckToRootPosition(world, view, &deck_x, &deck_z);
    *root_x = deck_x + root->_base_tile_x * 128;
    *root_z = deck_z + root->_base_tile_z * 128;
    return true;
}

/* ---- under the pointer ---- */

bool
PluginSnapshots_ReadHoveredTile(
    struct GameWorld* world,
    struct ToriRS_PickResult const* picked,
    int* tile_x,
    int* tile_z,
    int* level)
{
    bool const is_on_deck =
        picked->hover_view_valid && GameWorld_HasView(world, picked->hover_view);
    struct World const* const map =
        GameWorld_GetMap(world, is_on_deck ? picked->hover_view : WORLDVIEW_ROOT);
    int const x = is_on_deck ? picked->hover_view_x : picked->hover_tile_x;
    int const z = is_on_deck ? picked->hover_view_z : picked->hover_tile_z;
    int const seen_level = is_on_deck ? picked->hover_view_level : picked->hover_tile_level;

    if( !is_on_deck && !picked->hover_tile_valid )
        return false;
    *tile_x = map->_base_tile_x + x;
    *tile_z = map->_base_tile_z + z;
    *level = Ground_GetWalkedLevel(map, x, z, seen_level);
    return true;
}

static int
get_hover_kind(enum World_PickType type)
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

bool
PluginSnapshots_ReadHoveredEntity(
    struct GameWorld* world,
    struct World_PickSet const* picked,
    int const* loc_ids,
    struct ToriRS_HoverTarget* out)
{
    struct World const* const root = GameWorld_GetRootMap(world);

    assert(picked);
    assert(loc_ids);
    assert(out);
    for( int i = 0; i < picked->count; i++ )
    {
        struct World_Picked const* const hit = &picked->items[i];
        int const kind = get_hover_kind(hit->type);

        if( kind == TORIRS_HOVER_NONE )
            continue;
        *out = (struct ToriRS_HoverTarget){
            .kind = kind,
            .element_id = kind == TORIRS_HOVER_SCENERY ? loc_ids[i] : hit->element_id,
            .tile_x = root->_base_tile_x + hit->tile_x,
            .tile_z = root->_base_tile_z + hit->tile_z,
            .level = Ground_GetWalkedLevel(root, hit->tile_x, hit->tile_z, hit->tile_level),
        };
        return true;
    }
    return false;
}

/* ---- the hint arrow ---- */

bool
PluginSnapshots_FillHintArrow(
    struct RS_HintArrow const* arrow,
    struct ToriRS_HintArrowInfo* out)
{
    assert(arrow);
    assert(out);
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
        return false;
    return true;
}
