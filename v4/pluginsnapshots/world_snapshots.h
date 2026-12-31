#ifndef V4_PLUGINSNAPSHOTS_WORLD_SNAPSHOTS_H
#define V4_PLUGINSNAPSHOTS_WORLD_SNAPSHOTS_H

/*
 * WHAT A PLUGIN READS OF THE WORLD: players, npcs, items on the ground, locs, boats, and what is
 * under the pointer, in the words of v3's contract with plugins (plugin/torirs_plugin_types.h).
 * Tiles are absolute; fine units count from the corner of the root map, 128 to a tile. An
 * `element_id` is World's EntityId.
 *
 * An iterator is World's: -1 before the first, and -1 behind the last.
 */
#include "plugin/torirs_plugin_api.h"
#include "plugin/torirs_plugin_types.h"

#include <stdbool.h>
#include <stdint.h>

struct GameWorld;
struct RS_HintArrow;
struct ToriRS_PickResult;
struct World;
struct World_PickSet;
struct WorldEntity_NPC;
struct WorldEntity_ObjStack;
struct WorldEntity_Player;

struct WalkTarget
{
    int tile_x;
    int tile_z;
};
/* `walk_target`: the flag on the minimap, which only the local player has. NULL: none is set. */
void
PluginSnapshots_FillPlayer(
    struct GameWorld* world,
    struct WorldEntity_Player const* player,
    struct WalkTarget const* walk_target,
    struct ToriRS_PlayerSnapshot* out);
/* `healthbar_width`: of the type of healthbar that the npc has over it. It has none: any. */
void
PluginSnapshots_FillNpc(
    struct GameWorld* world,
    struct WorldEntity_NPC const* npc,
    int healthbar_width,
    struct ToriRS_NpcSnapshot* out);
/* On the root map. `cost`: of its type. */
void
PluginSnapshots_FillGroundItem(
    struct GameWorld* world,
    struct WorldEntity_ObjStack const* item,
    int cost,
    struct ToriRS_GroundItemSnapshot* out);
/* The next loc of that map. Returns its iterator. */
int
PluginSnapshots_NextLoc(
    struct World const* map,
    int iterator,
    struct ToriRS_ScenerySnapshot* out);

/* Where a zone of an instance is copied from. `packed`: the server's word for it. False: from
 * nowhere, it is empty. */
bool
PluginSnapshots_FillInstanceZone(
    int32_t packed,
    struct ToriRS_InstanceZone* out);

/* ---- boats ---- */

/* The next one; the iterator is the view of its deck. */
int
PluginSnapshots_NextBoat(
    struct GameWorld* world,
    int iterator,
    struct ToriRS_WorldEntitySnapshot* out);
/* NULL: there is no such boat, or its map is not here. */
struct World const*
PluginSnapshots_FindBoatMap(
    struct GameWorld* world,
    int view);
/* A place on the deck, in fine units from the corner of its map, becomes one of the root map in
 * absolute fine units. False: there is no such boat, or no root map. */
bool
PluginSnapshots_ConvertDeckToRoot(
    struct GameWorld* world,
    int view,
    int deck_x,
    int deck_z,
    int* root_x,
    int* root_z);

/* ---- under the pointer, as the last picture was ---- */

/* A tile of a deck is nearer than the water under it. False: the pointer is on no ground. */
bool
PluginSnapshots_ReadHoveredTile(
    struct GameWorld* world,
    struct ToriRS_PickResult const* picked,
    int* tile_x,
    int* tile_z,
    int* level);
/* The first in the set that is no ground. `loc_ids`: the EntityId of each that is a loc, by its
 * place in the set. False: there is none. */
bool
PluginSnapshots_ReadHoveredEntity(
    struct GameWorld* world,
    struct World_PickSet const* picked,
    int const* loc_ids,
    struct ToriRS_HoverTarget* out);

/* False: the arrow points to nothing. */
bool
PluginSnapshots_FillHintArrow(
    struct RS_HintArrow const* arrow,
    struct ToriRS_HintArrowInfo* out);

#endif
