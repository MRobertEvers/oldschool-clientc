/* PluginExec, of the world: who and what is there, what is under the pointer, and what scripts
 * highlight. What is read is pluginsnapshots/world_snapshots.h's and highlight_snapshots.h's; here
 * they get what other modules know. */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/plugin_changes.h"
#include "game/rs_cs2_host.h"
#include "game/rs_healthbar.h"
#include "game/rs_hint_arrow.h"
#include "plugins/plugins.h"
#include "pluginsnapshots/highlight_snapshots.h"
#include "pluginsnapshots/world_snapshots.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>

static bool
has_root_map(struct GameCore const* core)
{
    return GameWorld_HasMap(core->world, WORLDVIEW_ROOT);
}

/* ---- actors ---- */

/* The tile that the local player walks to: the flag on the minimap. False: there is none. */
static bool
find_walk_target(
    struct GameCore const* core,
    struct WalkTarget* target)
{
    struct MinimapView const* const minimap = &core->minimap.view;
    struct World const* map;

    if( !MinimapView_HasFlag(minimap) || !GameWorld_HasView(core->world, minimap->flag_view) )
        return false;
    map = GameWorld_GetView(core->world, minimap->flag_view)->world;
    *target = (struct WalkTarget){ map->_base_tile_x + minimap->flag_tile_x,
                                   map->_base_tile_z + minimap->flag_tile_z };
    return true;
}

static void
fill_player(
    struct GameCore* core,
    struct WorldEntity_Player const* player,
    struct ToriRS_PlayerSnapshot* out)
{
    struct WalkTarget target;
    bool const has_target =
        player == GameWorld_LocalPlayer(core->world) && find_walk_target(core, &target);

    PluginSnapshots_FillPlayer(core->world, player, has_target ? &target : NULL, out);
}

void
GameCore_FillPluginNpc(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc,
    struct ToriRS_NpcSnapshot* out)
{
    int const healthbar = npc->combat.healthbar_type;
    int width = RS_HEALTHBAR_DEFAULT_WIDTH;

    if( healthbar >= 0 )
        width = RS_Healthbars_TypeFor(Configs_Healthbars(core->configs), healthbar)->width;
    PluginSnapshots_FillNpc(core->world, npc, width > 0 ? width : RS_HEALTHBAR_DEFAULT_WIDTH, out);
}

void
GameCore_FillPluginGroundItem(
    struct GameCore* core,
    struct WorldEntity_ObjStack const* item,
    struct ToriRS_GroundItemSnapshot* out)
{
    PluginSnapshots_FillGroundItem(
        core->world,
        item,
        item->obj_id >= 0 ? Configs_Obj(core->configs, item->obj_id)->cost : 0,
        out);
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
        GameCore_FillPluginNpc(core, npc, out);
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
        GameCore_FillPluginNpc(core, npc, out);
    return npc != NULL;
}

/* ---- items, locs ---- */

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
        GameCore_FillPluginGroundItem(core, item, out);
    return iterator;
}

static int
loc_next(
    void* user,
    int iterator,
    struct ToriRS_ScenerySnapshot* out)
{
    return PluginSnapshots_NextLoc(
        GameWorld_GetRootMap(((struct GameCore*)user)->world), iterator, out);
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
    return PluginSnapshots_FillInstanceZone(
        GameWorld_FindInstanceSource(
            ((struct GameCore*)user)->world, WORLDVIEW_ROOT, zone_x, zone_z, level),
        out);
}

static int
boat_next(
    void* user,
    int iterator,
    struct ToriRS_WorldEntitySnapshot* out)
{
    return PluginSnapshots_NextBoat(((struct GameCore*)user)->world, iterator, out);
}

static int
boat_loc_next(
    void* user,
    int view,
    int iterator,
    struct ToriRS_ScenerySnapshot* out)
{
    struct World const* const map =
        PluginSnapshots_FindBoatMap(((struct GameCore*)user)->world, view);

    return map ? PluginSnapshots_NextLoc(map, iterator, out) : -1;
}

static int
boat_to_main(
    void* user,
    int view,
    int deck_x,
    int deck_z,
    int* out_x,
    int* out_z)
{
    return PluginSnapshots_ConvertDeckToRoot(
        ((struct GameCore*)user)->world, view, deck_x, deck_z, out_x, out_z);
}

/* ---- under the pointer, as the last picture was (pick.c) ---- */

static int
hover_tile(
    void* user,
    int* out_x,
    int* out_z,
    int* out_level)
{
    struct GameCore* const core = user;

    return PluginSnapshots_ReadHoveredTile(
        core->world, &core->pointer.picked.tile, out_x, out_z, out_level);
}

static int
hover_entity(
    void* user,
    struct ToriRS_HoverTarget* out)
{
    struct GameCore* const core = user;
    struct PointerPicks const* const picked = &core->pointer.picked;

    return PluginSnapshots_ReadHoveredEntity(core->world, &picked->set, picked->locs, out);
}

/* ---- what scripts highlight ---- */

static struct RS_HighlightState const*
get_highlights(struct GameCore const* core)
{
    return &core->cs2->tables->highlight;
}

/* v3's plugin asks for all of it once a picture, from the first on. */
static int
highlight_next(
    void* user,
    int iterator,
    struct ToriRS_HighlightItem* out)
{
    struct GameCore* const core = user;
    struct HighlightList const* const all = &core->highlights.all;
    int const next = iterator < 0 ? 0 : iterator + 1;

    if( iterator < 0 )
        HighlightSnapshots_Update(&core->highlights, get_highlights(core), core->world);
    if( next >= all->count )
        return -1;
    *out = all->items[next];
    out->overhead_height =
        out->element_id > 0 ? GameCore_GetEntityHeight(core, out->element_id) : 0;
    return next;
}

void
GameCore_NoteHighlightChange(struct GameCore* core)
{
    if( !core->plugins ) /* the plugin that draws them looks for itself */
        HighlightSnapshots_NoteScriptChange(&core->highlights, get_highlights(core));
}

void
GameCore_LoadPluginForHighlights(struct GameCore* core)
{
    if( !core->plugins &&
        HighlightSnapshots_NeedsPlugin(&core->highlights, get_highlights(core), core->world) )
        GameCore_LoadBuiltInPlugins(core);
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
    return PluginSnapshots_FillHintArrow(&((struct GameCore*)user)->overlays.hint, out);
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
    t->highlight_next = highlight_next;
}
