/* What client scripts ask of the world, and what of it they are told. */
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/rs_client_trigger.h"
#include "game/rs_clientop.h"
#include "game/rs_cs2_dispatch.h"
#include "game/rs_cs2_host.h"
#include "game/rs_entity_apply.h"
#include "game/scripts_changes.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "scripts/scripts.h"
#include "world/wev.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* A step of the game (step.c). */
#define STEP_MS 20

static int
coord_at(
    struct World const* world,
    struct WorldEntityFacet_GridPosition at)
{
    return RS_CLIENTOP_COORD(at.level & 3, world->_base_tile_x + at.x, world->_base_tile_z + at.z);
}

/* An actor that waits for its map stands where the server says (World_PlayerPark). */
static int
actor_coord(
    struct World const* world,
    struct WorldEntityFacet_GridPosition at,
    struct WorldEntityFacet_ViewPlacement const* place)
{
    return place->parked && place->has_abs
               ? RS_CLIENTOP_COORD(at.level & 3, place->abs_x, place->abs_z)
               : coord_at(world, at);
}

static struct RS_ClientOpContext
about(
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
about_player(
    struct World const* world,
    struct WorldEntity_Player const* player)
{
    struct RS_ClientOpContext it = about(
        RS_CLIENTOP_PLAYER, actor_coord(world, player->grid_position, &player->view_placement));

    it.uid = player->server_pid;
    snprintf(it.name, sizeof(it.name), "%s", World_PlayerName(world, player));
    return it;
}

static struct RS_ClientOpContext
about_npc(
    struct World const* world,
    struct WorldEntity_NPC const* npc)
{
    struct RS_ClientOpContext it =
        about(RS_CLIENTOP_NPC, actor_coord(world, npc->grid_position, &npc->view_placement));

    it.uid = npc->server_slot; /* v3's uid of an npc */
    it.type = npc->npc_id;
    snprintf(it.name, sizeof(it.name), "%s", npc->labels->name);
    return it;
}

static struct RS_ClientOpContext
about_loc(
    struct World const* world,
    struct WorldEntity_Scenery const* loc)
{
    struct RS_ClientOpContext it = about(RS_CLIENTOP_LOC, coord_at(world, loc->grid_position));

    it.type = loc->loc_id;
    it.layer = World_LocShapeToLayer(loc->shape);
    snprintf(it.name, sizeof(it.name), "%s", loc->info->name);
    return it;
}

/* On the map, or on a deck. */
static struct WorldEntity_ObjStack const*
item_by_id(
    struct GameCore* core,
    int entity,
    int* view)
{
    for( *view = 0; *view < WORLDVIEW_MAX; ++*view )
    {
        struct World* const world = core->world->views.views[*view].world;
        struct WorldEntity_ObjStack const* const item =
            world ? World_ObjStackGetByElementId(world, entity) : NULL;

        if( item )
            return item;
    }
    return NULL;
}

bool
GameCore_FindScriptSubject(
    struct GameCore* core,
    int kind,
    int entity,
    struct RS_ClientOpContext* out)
{
    struct World* const world = core->world->root;
    void const* it = NULL;
    int view = WORLDVIEW_ROOT;

    assert(entity > 0);
    if( kind == RS_CLIENTOP_NPC && (it = World_NpcGetByElementId(world, entity, NULL)) )
        *out = about_npc(world, it);
    else if( kind == RS_CLIENTOP_PLAYER && (it = World_PlayerGetByElementId(world, entity)) )
        *out = about_player(world, it);
    else if( kind == RS_CLIENTOP_OBJ && (it = item_by_id(core, entity, &view)) )
    {
        struct WorldEntity_ObjStack const* const item = it;

        *out = about(
            RS_CLIENTOP_OBJ, coord_at(core->world->views.views[view].world, item->grid_position));
        out->type = item->obj_id;
        out->count = item->count;
        snprintf(out->name, sizeof(out->name), "%s", item->name);
    }
    else if( kind == RS_CLIENTOP_LOC && (it = GameCore_FindLoc(core, entity, &view)) )
        *out = about_loc(core->world->views.views[view].world, it);
    return it != NULL;
}

/* ---- what v3's ops ask (RS_CS2Host, "the scene") ---- */

static struct World*
world_of(void* core)
{
    return ((struct GameCore*)core)->world->root;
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

    if( !World_CoordToSceneTile(world_of(core), coord, &x, &z, &level) )
        return 0;
    loc = World_SceneryFindByLocId(world_of(core), x, z, level, type);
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

    return World_CoordToSceneTile(world_of(core), coord, &x, &z, &level);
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

    if( !World_CoordToSceneTile(world_of(core), coord, &x, &z, &level) )
        return 0;
    count = World_ObjStackCountAt(world_of(core), x, z, level, index, &item);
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
    struct World* const world = core->world->root;
    struct WorldEntity_Player const* const player = World_PlayerGetByServerPid(world, pid);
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
    struct WorldEntity_Player const* const player =
        World_PlayerFindByName(core->world->root, name, GameWorld_LocalPid(core->world));

    return player ? player->server_pid : -1;
}

static int
npc_by_uid(
    void* core,
    int uid,
    struct RS_ClientOpContext* out)
{
    struct WorldEntity_NPC const* const npc =
        uid >= 0 ? World_NpcGetByServerSlot(world_of(core), uid) : NULL;

    if( npc )
        *out = about_npc(world_of(core), npc);
    return npc != NULL;
}

static char const*
boat_name(
    void* core,
    int id)
{
    struct WevConfigTable const* const boats = Configs_Boats(((struct GameCore*)core)->configs);
    struct WevConfig const* const boat =
        WevConfigTable_Has(boats, id) ? WevConfigTable_Get(boats, id) : NULL;

    return boat && boat->name ? boat->name : "null";
}

void
GameCore_SetScriptWorldFields(struct GameCore* core)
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
GameCore_TellScriptsPointer(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;

    RS_CS2_SyncMouseState(host, core->device.input);
    if( core->device.input->curr.mouse_x < 0 && !core->device.hidden_pointer.is )
        host->mouse_x = host->mouse_y = 0;
}

void
GameCore_RefreshScriptInputs(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);

    host->local_coord =
        me ? actor_coord(core->world->root, me->grid_position, &me->view_placement) : -1;
    host->local_pid = me ? me->server_pid : -1;
    host->viewport_w = core->config.canvas_width;
    host->viewport_h = core->config.canvas_height;
    host->client.now_ms = (int64_t)core->steps * STEP_MS;
    GameCore_TellScriptsPointer(core);
    RS_CS2Host_SetCameraAngles(host, core->camera.player.pitch, core->camera.player.yaw);
}

/* ---- what they are told ---- */

/* The cache binds a script to an event by the hash of its name: for the type, its category, or
 * all. */
static int
name_hash_script(
    void* provider,
    int hash)
{
    return CacheProvider_ClientScriptIdByNameHash(provider, hash);
}

static void
loc_came(
    struct GameCore* core,
    struct World const* world,
    struct WorldEntity_Scenery const* loc,
    int script)
{
    struct RS_ClientOpContext const it = about_loc(world, loc);

    GameCore_QueueScriptAbout(core, script, &it);
}

static int
script_of(
    struct GameCore* core,
    int trigger,
    int type,
    int category)
{
    return RS_ClientTriggerScriptFor(
        trigger, type, category, name_hash_script, Configs_Provider(core->configs));
}

void
GameCore_TellScriptsLocChanged(
    struct GameCore* core,
    struct World const* world,
    struct WorldEntity_Scenery const* loc)
{
    int const script = script_of(
        core, RS_TRIGGER_LOC_ADD, loc->loc_id, Configs_Loc(core->configs, loc->loc_id)->category);

    if( script > 0 )
        loc_came(core, world, loc, script);
}

/* A map has thousands of locs of some hundred types, and a type is asked for by three names: so
 * once each. */
#define TYPES_KEPT 4096

void
GameCore_TellScriptsMapChanged(
    struct GameCore* core,
    int view)
{
    struct World* const world = core->world->views.views[view].world;
    struct World_EntityPool* const locs = &world->entities.scenery;
    struct
    {
        int type_plus1;
        int script;
    }* const kept = ToriMem_Calloc(ToriMem_Script(), TYPES_KEPT, sizeof(*kept));

    assert(kept);
    for( int i = World_EntityPoolHead(locs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(locs, i) )
    {
        struct WorldEntity_Scenery const* const loc = World_EntityPoolAt(locs, i);
        unsigned at = ((unsigned)loc->loc_id * 2654435761u) % TYPES_KEPT;

        while( kept[at].type_plus1 && kept[at].type_plus1 != loc->loc_id + 1 )
            at = (at + 1) % TYPES_KEPT;
        if( !kept[at].type_plus1 )
        {
            kept[at].type_plus1 = loc->loc_id + 1;
            kept[at].script = script_of(
                core,
                RS_TRIGGER_LOC_ADD,
                loc->loc_id,
                Configs_Loc(core->configs, loc->loc_id)->category);
        }
        if( kept[at].script > 0 )
            loc_came(core, world, loc, kept[at].script);
    }
    ToriMem_Free(ToriMem_Script(), kept);
    if( view == WORLDVIEW_ROOT )
        GameCore_TellScriptsAllItemsChanged(core);
}

static void
npc_came(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc)
{
    int const script = script_of(
        core, RS_TRIGGER_NPC_ADD, npc->npc_id, Configs_Npc(core->configs, npc->npc_id)->category);
    struct RS_ClientOpContext const it = about_npc(core->world->root, npc);

    if( script > 0 )
        GameCore_QueueScriptAbout(core, script, &it);
}

/* What scripts hung over it goes with it: nobody tells them. */
static void
npc_went(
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
GameCore_TellScriptsNote(
    struct GameCore* core,
    struct RS_EntityNote const* n)
{
    struct World_EntityList* const all = &core->world->root->entities;

    if( n->kind == RS_ENTITY_NOTE_NPC_ADDED )
        npc_came(core, World_EntityPoolGet(&all->npc, n->idx));
    else if( n->kind == RS_ENTITY_NOTE_NPC_GONE )
        npc_went(core, n->slot);
    else if( n->kind == RS_ENTITY_NOTE_CHAT )
    {
        GameCore_HearPlayer(core, n);
        core->cs2->chat_transmit_dirty = 1;
    }
    else if(
        n->kind == RS_ENTITY_NOTE_PLAYER_APPEARANCE && n->pid == GameWorld_LocalPid(core->world) &&
        n->appearance->name[0] )
    {
        /* As v3: the chat box's line begins with it. */
        struct RS_CS2Host* const host = core->cs2;

        snprintf(core->chat.username, sizeof(core->chat.username), "%s", n->appearance->name);
        snprintf(
            host->local_player_name, sizeof(host->local_player_name), "%s", n->appearance->name);
    }
    if( n->kind == RS_ENTITY_NOTE_PLAYER_APPEARANCE )
        GameCore_WritePlayerName(core, n);
}

/* His tile is marked, if he wants it so. */
void
GameCore_TellScriptsPlayerMoved(struct GameCore* core)
{
    int const script = core->cs2->script_highlight_current_tile;
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);

    if( me && script > 0 )
    {
        struct RS_ClientOpContext const it = about_player(core->world->root, me);

        GameCore_QueueScriptAbout(core, script, &it);
    }
}

/* ---- the labels of what lies on the ground ----
 * One script for a tile makes its label from what is there, or takes the label away. */

void
GameCore_TellScriptsItemsChanged(
    struct GameCore* core,
    int x,
    int z,
    int level)
{
    struct RS_CS2Host* const host = core->cs2;
    struct RS_ClientOpContext const tile =
        about(RS_CLIENTOP_TILE, RS_CLIENTOP_COORD(level & 3, x, z));
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);

    if( host->script_ground_items_overlay <= 0 )
        return;
    if( me )
    {
        struct RS_ClientOpContext const player = about_player(core->world->root, me);

        RS_ClientOpActiveSet(&host->tables->clientop, RS_CLIENTOP_PLAYER, &player);
    }
    GameCore_QueueScriptAbout(core, host->script_ground_items_overlay, &tile);
}

void
GameCore_TellScriptsAllItemsChanged(struct GameCore* core)
{
    core->all_piles = true;
}

/* Every pile, and every label whose pile is not there any more: another map, or another setting. */
void
GameCore_RequestAllItems(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;
    struct World* const world = core->world->root;
    struct World_EntityPool* const piles = &world->entities.obj_stack;

    for( int i = World_EntityPoolHead(piles); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(piles, i) )
    {
        struct WorldEntityFacet_GridPosition const at =
            ((struct WorldEntity_ObjStack const*)World_EntityPoolAt(piles, i))->grid_position;

        GameCore_TellScriptsItemsChanged(
            core, world->_base_tile_x + at.x, world->_base_tile_z + at.z, at.level);
    }
    for( int i = 0; i < RS_OVERLAY_MAX; i++ )
    {
        struct RS_Overlay const* const over = RS_OverlayGet(&host->tables->overlay, i);
        struct RS_CS2GroundObj any;

        /* Slot 0 of a tile is that script's own. */
        if( over && over->anchor == RS_OVERLAY_ANCHOR_STATIC &&
            over->static_type == RS_OVERLAY_TYPE_COORD && over->slot == 0 &&
            objs_on_coord(core, over->coord, -1, &any) == 0 )
            GameCore_TellScriptsItemsChanged(
                core, over->coord >> 14 & 0x3fff, over->coord & 0x3fff, over->coord >> 28 & 3);
    }
    core->all_piles = false;
}

/* ---- a scripted projectile flies as three scripts say: how far it is from 0 to 65536 for how far
 * on it is ---- */

void
GameCore_UpdateScriptedPaths(struct GameCore* core)
{
    struct World* const world = core->world->root;
    struct World_ProjectileCurves curves;

    for( int i = World_ProjectileCurvesNext(world, 1, WORLD_ENTITY_NIL, &curves);
         i != WORLD_ENTITY_NIL;
         i = World_ProjectileCurvesNext(world, 1, i, &curves) )
    {
        for( int k = 0; k < 3; k++ )
            curves.value[k] = Scripts_Compute(
                &core->scripts,
                CacheProvider_ClientScriptGet(Configs_Provider(core->configs), curves.script[k]),
                curves.progress);
        World_ProjectileCurvesGive(world, i, &curves);
    }
}
