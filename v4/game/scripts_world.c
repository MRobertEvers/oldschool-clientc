/* What client scripts ask of the world, and what of it they are told. */
#include "configs/configs.h"
#include "duelisteners/due_listeners.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/rs_client_trigger.h"
#include "game/rs_clientop.h"
#include "game/rs_cs2_dispatch.h"
#include "game/rs_cs2_host.h"
#include "game/scripts_changes.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "scripts/scripts.h"
#include "world/effects.h"
#include "world/entities.h"
#include "world/ground.h"
#include "world/wev.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* A step of the game (step.c). */
#define STEP_MS 20

static int
to_world_coord(
    struct World const* world,
    struct WorldEntityFacet_GridPosition at)
{
    return RS_CLIENTOP_COORD(at.level & 3, world->_base_tile_x + at.x, world->_base_tile_z + at.z);
}

/* An actor that waits for its map stands where the server says (World_PlayerPark). */
static int
get_actor_coord(
    struct World const* world,
    struct WorldEntityFacet_GridPosition at,
    struct WorldEntityFacet_ViewPlacement const* place)
{
    return place->parked && place->has_abs
               ? RS_CLIENTOP_COORD(at.level & 3, place->abs_x, place->abs_z)
               : to_world_coord(world, at);
}

static struct RS_ClientOpContext
make_subject(
    enum RS_ClientOpKind kind,
    int coord)
{
    return (struct RS_ClientOpContext){ .kind = (int)kind,
                                        .script_id = -1,
                                        .uid = -1,
                                        .type = -1,
                                        .count = -1,
                                        .layer = -1,
                                        .coord = coord };
}

static struct RS_ClientOpContext
make_player_subject(
    struct GameWorld const* w,
    struct WorldEntity_Player const* player)
{
    struct RS_ClientOpContext it = make_subject(
        RS_CLIENTOP_PLAYER,
        get_actor_coord(GameWorld_GetRootMap(w), player->grid_position, &player->view_placement));

    it.uid = player->server_pid;
    snprintf(it.name, sizeof(it.name), "%s", GameWorld_GetPlayerName(w, player));
    return it;
}

static struct RS_ClientOpContext
make_npc_subject(
    struct GameWorld const* w,
    struct WorldEntity_NPC const* npc)
{
    struct RS_ClientOpContext it = make_subject(
        RS_CLIENTOP_NPC,
        get_actor_coord(GameWorld_GetRootMap(w), npc->grid_position, &npc->view_placement));

    it.uid = npc->server_slot; /* v3's uid of an npc */
    it.type = npc->npc_id;
    snprintf(it.name, sizeof(it.name), "%s", npc->labels->name);
    return it;
}

static struct RS_ClientOpContext
make_loc_subject(
    struct World const* world,
    struct WorldEntity_Scenery const* loc)
{
    struct RS_ClientOpContext it =
        make_subject(RS_CLIENTOP_LOC, to_world_coord(world, loc->grid_position));

    it.type = loc->loc_id;
    it.layer = World_LocShapeToLayer(loc->shape);
    snprintf(it.name, sizeof(it.name), "%s", loc->info->name);
    return it;
}

bool
GameCore_FindScriptSubject(
    struct GameCore* core,
    int kind,
    int entity,
    struct RS_ClientOpContext* out)
{
    struct GameWorld const* const w = core->world;
    void const* it = NULL;
    int view = WORLDVIEW_ROOT;

    assert(entity > 0);
    if( kind == RS_CLIENTOP_NPC && (it = GameWorld_FindNpcByEntityId(w, entity)) )
        *out = make_npc_subject(w, it);
    else if( kind == RS_CLIENTOP_PLAYER && (it = GameWorld_FindPlayerByEntityId(w, entity)) )
        *out = make_player_subject(w, it);
    else if( kind == RS_CLIENTOP_OBJ && (it = GameWorld_FindItemByEntityId(w, entity, &view)) )
    {
        struct WorldEntity_ObjStack const* const item = it;

        *out = make_subject(
            RS_CLIENTOP_OBJ,
            to_world_coord(GameWorld_GetMap(core->world, view), item->grid_position));
        out->type = item->obj_id;
        out->count = item->count;
        snprintf(out->name, sizeof(out->name), "%s", item->name);
    }
    else if( kind == RS_CLIENTOP_LOC && (it = GameCore_FindLoc(core, entity, &view)) )
        *out = make_loc_subject(GameWorld_GetMap(core->world, view), it);
    return it != NULL;
}

/* ---- what v3's ops ask (RS_CS2Host, "the scene") ---- */

static struct World const*
get_root_map(void* core)
{
    return GameWorld_GetRootMap(((struct GameCore*)core)->world);
}

static int
loc_at_coord(
    void* core,
    int coord,
    int type,
    int* out_layer,
    char* out_name,
    int name_cap,
    int* out_size_x,
    int* out_size_z)
{
    struct WorldEntity_Scenery const* loc;
    int x;
    int z;
    int level;

    if( !Ground_FindTile(get_root_map(core), coord, &x, &z, &level) )
        return 0;
    loc = GameWorld_FindLocByTypeOnTile(get_root_map(core), x, z, level, type);
    if( !loc )
        return 0;
    *out_layer = World_LocShapeToLayer(loc->shape);
    snprintf(out_name, (size_t)name_cap, "%s", loc->info->name);
    *out_size_x = *out_layer == 2 && loc->size_x > 0 ? loc->size_x : 1;
    *out_size_z = *out_layer == 2 && loc->size_z > 0 ? loc->size_z : 1;
    return 1;
}

static int
coord_in_scene(
    void* core,
    int coord)
{
    int x;
    int z;
    int level;

    return Ground_FindTile(get_root_map(core), coord, &x, &z, &level);
}

static int
objs_on_coord(
    void* core,
    int coord,
    int index,
    struct RS_CS2GroundObj* out)
{
    struct WorldEntity_ObjStack const* item = NULL;
    int x;
    int z;
    int level;
    int count;

    if( !Ground_FindTile(get_root_map(core), coord, &x, &z, &level) )
        return 0;
    count = GameWorld_CountItemsOnTile(get_root_map(core), x, z, level, index, &item);
    if( item )
        *out = (struct RS_CS2GroundObj){
            .obj_id = item->obj_id,
            .count = item->count,
            .public_clock = item->public_clock,
            .despawn_clock = item->despawn_clock,
            .owner = item->owner,
            .never_becomes_public = item->never_becomes_public,
        };
    return count;
}

/* The tiles that the server has put a player on and he has not walked to; 0 is the newest. */
static int
player_route(
    void* c,
    int pid,
    int index,
    int* out_coord)
{
    struct GameCore* const core = c;
    struct World const* const world = GameWorld_GetRootMap(core->world);
    struct WorldEntity_Player const* const player = GameWorld_FindPlayer(core->world, pid);
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);

    if( !player )
        return -1;
    if( index >= 0 && index < (int)player->pathing.route_length )
        *out_coord = RS_CLIENTOP_COORD(
            (me ? me : player)->grid_position.level & 3,
            world->_base_tile_x + player->pathing.route_x[index],
            world->_base_tile_z + player->pathing.route_z[index]);
    return (int)player->pathing.route_length;
}

static int
player_slot_by_name(
    void* c,
    char const* name)
{
    struct GameCore* const core = c;
    struct WorldEntity_Player const* const player = GameWorld_FindPlayerByName(core->world, name);

    return player ? player->server_pid : -1;
}

static int
npc_by_uid(
    void* core,
    int uid,
    struct RS_ClientOpContext* out)
{
    struct GameWorld const* const w = ((struct GameCore*)core)->world;
    struct WorldEntity_NPC const* const npc = GameWorld_FindNpc(w, uid);

    if( npc )
        *out = make_npc_subject(w, npc);
    return npc != NULL;
}

static char const*
boat_name(
    void* core,
    int id)
{
    struct WevConfigTable const* const boats = Configs_BoatTypes(((struct GameCore*)core)->configs);
    struct WevConfig const* const boat =
        WevConfigTable_Has(boats, id) ? WevConfigTable_Get(boats, id) : NULL;

    return boat && boat->name ? boat->name : "null";
}

void
GameCore_ConnectScriptsToWorld(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;

    host->loc_at_coord = loc_at_coord;
    host->coord_in_scene = coord_in_scene;
    host->objs_on_coord = objs_on_coord;
    host->player_route = player_route;
    host->player_slot_by_name = player_slot_by_name;
    host->npc_by_uid = npc_by_uid;
    host->worldentity_config_name = boat_name;
}

/* Before any script runs, those of a login too: the one that arms the hover text gives up, for the
 * whole session, if the pointer is nowhere at that moment (torirs_mouseover_tooltip_draw). One that
 * has not moved since the start is at 0,0, as in v3. */
void
GameCore_NotifyScriptsPointer(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;

    RS_CS2_SyncMouseState(host, core->device.input);
    /* Over a window of the client's own nothing of the game is under it, but it is there: a script
     * that writes beside it what it is on takes that away only then. */
    if( core->device.blocked_pointer.active )
    {
        host->mouse_x = core->device.blocked_pointer.x;
        host->mouse_y = core->device.blocked_pointer.y;
    }
    else if( core->device.input->curr.mouse_x < 0 )
        host->mouse_x = host->mouse_y = 0;
}

void
GameCore_RefreshScriptInputs(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);

    host->local_coord =
        me ? get_actor_coord(
                 GameWorld_GetRootMap(core->world), me->grid_position, &me->view_placement)
           : -1;
    host->local_pid = me ? me->server_pid : -1;
    core->script_grid = GameWorld_GetInstanceGrid(core->world, WORLDVIEW_ROOT);
    host->instance_grid = &core->script_grid;
    host->viewport_w = core->config.canvas_width;
    host->viewport_h = core->config.canvas_height;
    host->client.now_ms = (int64_t)core->step_count * STEP_MS;
    GameCore_NotifyScriptsPointer(core);
    RS_CS2Host_SetCameraAngles(host, core->camera.player.pitch, core->camera.player.yaw);
}

/* ---- what they are told ---- */

/* The cache binds a script to an event by the hash of its name: for the type, its category, or
 * all. */
static int
find_script_by_name_hash(
    void* provider,
    int hash)
{
    return CacheProvider_ClientScriptIdByNameHash(provider, hash);
}

static void
queue_loc_added_script(
    struct GameCore* core,
    struct World const* world,
    struct WorldEntity_Scenery const* loc,
    int script)
{
    struct RS_ClientOpContext const it = make_loc_subject(world, loc);

    DueListeners_AddScript(core->due_listeners, script, &it);
}

static int
find_trigger_script(
    struct GameCore* core,
    int trigger,
    int type,
    int category)
{
    return RS_ClientTriggerScriptFor(
        trigger, type, category, find_script_by_name_hash, Configs_Provider(core->configs));
}

void
GameCore_NotifyScriptsLocAdded(
    struct GameCore* core,
    struct World const* world,
    struct WorldEntity_Scenery const* loc)
{
    int const script = find_trigger_script(
        core, RS_TRIGGER_LOC_ADD, loc->loc_id, Configs_Loc(core->configs, loc->loc_id)->category);

    if( script > 0 )
        queue_loc_added_script(core, world, loc, script);
}

/* A map has thousands of locs of some hundred types, and a type is asked for by three names: so
 * once each. */
#define TYPES_KEPT 4096

void
GameCore_NotifyScriptsMapChanged(
    struct GameCore* core,
    int view)
{
    struct World const* const world = GameWorld_GetMap(core->world, view);
    struct WorldEntity_Scenery const* loc;
    struct
    {
        int type_plus1;
        int script;
    }* const kept = ToriMem_Calloc(ToriMem_Script(), TYPES_KEPT, sizeof(*kept));

    assert(kept);
    for( int i = -1; (loc = GameWorld_NextLoc(world, &i)); )
    {
        unsigned at = ((unsigned)loc->loc_id * 2654435761u) % TYPES_KEPT;

        while( kept[at].type_plus1 && kept[at].type_plus1 != loc->loc_id + 1 )
            at = (at + 1) % TYPES_KEPT;
        if( !kept[at].type_plus1 )
        {
            kept[at].type_plus1 = loc->loc_id + 1;
            kept[at].script = find_trigger_script(
                core,
                RS_TRIGGER_LOC_ADD,
                loc->loc_id,
                Configs_Loc(core->configs, loc->loc_id)->category);
        }
        if( kept[at].script > 0 )
            queue_loc_added_script(core, world, loc, kept[at].script);
    }
    ToriMem_Free(ToriMem_Script(), kept);
    if( view == WORLDVIEW_ROOT )
        GameCore_InvalidateGroundLabels(core);
}

void
GameCore_NotifyScriptsNpcAdded(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc)
{
    int const script = find_trigger_script(
        core, RS_TRIGGER_NPC_ADD, npc->npc_id, Configs_Npc(core->configs, npc->npc_id)->category);
    struct RS_ClientOpContext const it = make_npc_subject(core->world, npc);

    if( script > 0 )
        DueListeners_AddScript(core->due_listeners, script, &it);
}

/* What scripts hung over it goes with it: nobody tells them. */
void
GameCore_NotifyScriptsNpcRemoved(
    struct GameCore* core,
    int slot)
{
    struct RS_CS2Host* const host = core->cs2;

    for( int i = 0; i < RS_OVERLAY_MAX; i++ )
    {
        struct RS_Overlay const* const over = RS_OverlayGet(&host->tables->overlay, i);

        if( over && over->anchor == RS_OVERLAY_ANCHOR_NPC && over->uid == slot )
            RS_CS2Host_OverlayReap(host, i);
    }
}

void
GameCore_NotifyScriptsPlayerName(
    struct GameCore* core,
    char const* name)
{
    struct RS_CS2Host* const host = core->cs2;

    /* As v3: the chat box's line begins with it. */
    ChatBox_SetPlayerName(&core->chat_box, name);
    snprintf(host->local_player_name, sizeof(host->local_player_name), "%s", name);
}

/* His tile is marked, if he wants it so. */
void
GameCore_NotifyScriptsPlayerMoved(struct GameCore* core)
{
    int const script = core->cs2->script_highlight_current_tile;
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);

    if( me && script > 0 )
    {
        struct RS_ClientOpContext const it = make_player_subject(core->world, me);

        DueListeners_AddScript(core->due_listeners, script, &it);
    }
}

/* ---- the labels of what lies on the ground ----
 * One script for a tile makes its label from what is there, or takes the label away. */

void
GameCore_NotifyScriptsItemsChanged(
    struct GameCore* core,
    int x,
    int z,
    int level)
{
    struct RS_CS2Host* const host = core->cs2;
    struct RS_ClientOpContext const tile =
        make_subject(RS_CLIENTOP_TILE, RS_CLIENTOP_COORD(level & 3, x, z));
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);

    if( host->script_ground_items_overlay <= 0 )
        return;
    if( me )
    {
        struct RS_ClientOpContext const player = make_player_subject(core->world, me);

        RS_ClientOpActiveSet(&host->tables->clientop, RS_CLIENTOP_PLAYER, &player);
    }
    DueListeners_AddScript(core->due_listeners, host->script_ground_items_overlay, &tile);
}

void
GameCore_InvalidateGroundLabels(struct GameCore* core)
{
    core->ground_labels_dirty = true;
}

/* Every pile, and every label whose pile is not there any more: another map, or another setting. */
void
GameCore_QueueAllGroundLabels(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;
    struct World const* const world = GameWorld_GetRootMap(core->world);
    struct WorldEntity_ObjStack const* pile;

    for( int i = -1; (pile = GameWorld_NextItem(world, &i)); )
        GameCore_NotifyScriptsItemsChanged(
            core,
            world->_base_tile_x + pile->grid_position.x,
            world->_base_tile_z + pile->grid_position.z,
            pile->grid_position.level);
    for( int i = 0; i < RS_OVERLAY_MAX; i++ )
    {
        struct RS_Overlay const* const over = RS_OverlayGet(&host->tables->overlay, i);
        struct RS_CS2GroundObj any;

        /* Slot 0 of a tile is that script's own. */
        if( over && over->anchor == RS_OVERLAY_ANCHOR_STATIC &&
            over->static_type == RS_OVERLAY_TYPE_COORD && over->slot == 0 &&
            objs_on_coord(core, over->coord, -1, &any) == 0 )
            GameCore_NotifyScriptsItemsChanged(
                core, over->coord >> 14 & 0x3fff, over->coord & 0x3fff, over->coord >> 28 & 3);
    }
    core->ground_labels_dirty = false;
}

/* ---- a scripted projectile flies as three scripts say: how far it is from 0 to 65536 for how far
 * on it is ---- */

void
GameCore_UpdateScriptedProjectiles(struct GameCore* core)
{
    struct World_ProjectileCurves curves;

    for( int at = -1; GameWorld_NextScriptedProjectile(core->world, &at, &curves); )
    {
        for( int k = 0; k < 3; k++ )
            curves.value[k] = Scripts_CallWithInt(
                &core->scripts,
                CacheProvider_ClientScriptGet(Configs_Provider(core->configs), curves.script[k]),
                curves.progress);
        GameWorld_SetProjectileCurves(core->world, at, &curves);
    }
}
