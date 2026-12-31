/* The WorldWindow that is wanted, and the map that is put in. */
#include "game/rs_scene_frame.h"
#include "mem/torirs_mem.h"
#include "world/game_world.h"
#include "world/world_internal.h"

#include <assert.h>
#include <string.h>

/* The middle of a map: where v3 takes the player to be before he is here. */
#define TILE_WITHOUT_PLAYER 52

/* ---- which piece of the world a map has where ---- */

/* As an instance's packet names its zones: level, x, z and how it is turned; 0: nothing is there.
 * -1: not in this map. */
static int32_t
find_source_zone(
    struct WorldAsk const* ask,
    int zone_x,
    int zone_z,
    int level)
{
    struct WorldStreamWindow const at = WorldAsk_Window(ask);
    int const x = zone_x - at.base_x;
    int const z = zone_z - at.base_z;

    if( x < 0 || z < 0 || x >= at.side || z >= at.side )
        return -1;
    if( ask->kind == WORLD_BUILD_INSTANCE )
        return ask->templates[(level * 13 + x) * 13 + z];
    return level << 24 | zone_x << 14 | zone_z << 3;
}

static bool
contains_zone(
    struct WorldAsk const* ask,
    struct GameWorldZone zone)
{
    return find_source_zone(ask, zone.x >> 3, zone.z >> 3, 0) >= 0;
}

/* On every level: a bridge's loc is on the one above that which is walked. */
static bool
is_same_zone_in_both(
    struct WorldAsk const* a,
    struct WorldAsk const* b,
    struct GameWorldZone zone)
{
    for( int level = 0; level < 4; level++ )
        if( find_source_zone(a, zone.x >> 3, zone.z >> 3, level) !=
            find_source_zone(b, zone.x >> 3, zone.z >> 3, level) )
            return false;
    return true;
}

/* ---- answers ---- */

static struct GameWorldView*
find_view(
    struct GameWorld const* w,
    int view)
{
    assert(w);
    assert(view >= 0);
    assert(view < WORLDVIEW_MAX);
    return w->view[view];
}

struct WorldAsk const*
GameWorld_GetRequestedMap(
    struct GameWorld const* w,
    int view)
{
    struct GameWorldView const* const v = find_view(w, view);

    return v && v->requested_map.kind != WORLD_BUILD_NONE ? &v->requested_map : NULL;
}

struct WorldAsk const*
GameWorld_GetCurrentMap(
    struct GameWorld const* w,
    int view)
{
    struct GameWorldView const* const v = find_view(w, view);

    return v && v->current_map.kind != WORLD_BUILD_NONE ? &v->current_map : NULL;
}

bool
GameWorld_HasMap(
    struct GameWorld const* w,
    int view)
{
    return GameWorld_GetCurrentMap(w, view) != NULL;
}

uint64_t
GameWorld_GetMapRequestCycle(
    struct GameWorld const* w,
    int view)
{
    struct GameWorldView const* const v = find_view(w, view);

    assert(v);
    return v->requested_cycle;
}

bool
GameWorld_GetMultiloc(
    struct GameWorld const* w,
    int view,
    int index,
    struct RS_LocChange* out)
{
    struct GameWorldView const* const v = find_view(w, view);

    assert(v);
    assert(index >= 0);
    if( index >= v->multiloc_count )
        return false;
    *out = v->multilocs[index];
    return true;
}

int32_t
GameWorld_FindInstanceSource(
    struct GameWorld const* w,
    int view,
    int zone_x,
    int zone_z,
    int level)
{
    struct WorldAsk const* const map = GameWorld_GetCurrentMap(w, view);
    int32_t source;

    if( !map || map->kind != WORLD_BUILD_INSTANCE || level < 0 || level >= 4 )
        return 0;
    source = find_source_zone(map, zone_x, zone_z, level);
    return source > 0 ? source : 0;
}

struct RS_InstanceGrid
GameWorld_GetInstanceGrid(
    struct GameWorld const* w,
    int view)
{
    struct WorldAsk const* const map = GameWorld_GetCurrentMap(w, view);
    struct WorldStreamWindow at;

    if( !map || map->kind != WORLD_BUILD_INSTANCE )
        return (struct RS_InstanceGrid){ 0 };
    at = WorldAsk_Window(map);
    return (struct RS_InstanceGrid){
        .cells = map->templates,
        .zone_x = at.base_x,
        .zone_z = at.base_z,
    };
}

void
GameWorld_GetServerBase(
    struct GameWorld const* w,
    int view,
    int* out_x,
    int* out_z)
{
    struct WorldAsk const* const wanted = GameWorld_GetRequestedMap(w, view);
    struct World const* const world = w->views.views[view].world;

    *out_x = wanted ? WorldAsk_Window(wanted).base_x * 8 : world->_base_tile_x;
    *out_z = wanted ? WorldAsk_Window(wanted).base_z * 8 : world->_base_tile_z;
}

void
GameWorld_FillSceneFrame(
    struct GameWorld const* w,
    int view,
    struct RS_SceneFrame* out)
{
    struct World const* const world = w->views.views[view].world;
    int x;
    int z;

    GameWorld_GetServerBase(w, view, &x, &z);
    RS_SceneFrame_Set(
        out,
        x,
        z,
        world->_base_tile_x,
        world->_base_tile_z,
        GameWorld_GetRequestedMap(w, view) && GameWorld_HasMap(w, view));
}

int
GameWorld_FindDeckAtTile(
    struct GameWorld const* w,
    int x,
    int z,
    int* out_x,
    int* out_z)
{
    assert(w);
    return WorldviewRegistry_HomeViewForAbsTile(&w->views, x, z, out_x, out_z);
}

void
GameWorld_SetNpcInfoOrigin(
    struct GameWorld* w,
    int x,
    int z)
{
    assert(w);
    w->has_npc_info_origin = true;
    w->npc_info_origin_x = x;
    w->npc_info_origin_z = z;
}

void
GameWorld_GetNpcInfoOrigin(
    struct GameWorld* w,
    int view,
    int* x,
    int* z,
    int* level)
{
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(w);
    struct RS_SceneFrame frame;
    int const aboard = me ? me->view_placement.home_view : WORLDVIEW_ROOT;

    GameWorld_FillSceneFrame(w, view, &frame);
    *x = TILE_WITHOUT_PLAYER;
    *z = TILE_WITHOUT_PLAYER;
    *level = view != WORLDVIEW_ROOT ? GameWorld_GetDeckLevel(w, view)
             : me                   ? me->grid_position.level
                                    : 0;
    if( view == WORLDVIEW_ROOT && aboard != WORLDVIEW_ROOT )
        *level = w->boats.wevs[aboard].parent_level;
    if( view != WORLDVIEW_ROOT || w->has_npc_info_origin )
    {
        *x = RS_SceneFrame_PlaceWireX(&frame, w->npc_info_origin_x);
        *z = RS_SceneFrame_PlaceWireZ(&frame, w->npc_info_origin_z);
    }
    else if( me && me->view_placement.has_abs && aboard == WORLDVIEW_ROOT )
    {
        *x = RS_SceneFrame_AbsToDrawnX(&frame, me->view_placement.abs_x);
        *z = RS_SceneFrame_AbsToDrawnZ(&frame, me->view_placement.abs_z);
    }
    else if( me )
    {
        *x = me->pathing.route_x[0];
        *z = me->pathing.route_z[0];
    }
}

/* ---- packets ---- */

bool
GameWorld_CanApplyZonePacket(
    struct GameWorld const* w,
    struct GameWorldZone zone)
{
    struct GameWorldView const* const v = find_view(w, zone.view);

    if( !v || v->current_map.kind == WORLD_BUILD_NONE || !contains_zone(&v->current_map, zone) )
        return false;
    if( v->requested_map.kind == WORLD_BUILD_NONE )
        return true;
    return is_same_zone_in_both(&v->current_map, &v->requested_map, zone);
}

/* ---- wanted ---- */

/* The server tells no more of what is outside the new map, and takes it that the client has
 * forgotten it: were it carried on, it would be there still if the player comes back before this
 * map is in. */
static void
remove_items_outside(
    struct GameWorld* w,
    struct GameWorldView* v,
    int view)
{
    struct World* const world = w->views.views[view].world;
    struct World_EntityPool const* const items = &world->entities.obj_stack;
    int next;
    int count = 0;

    for( int i = World_EntityPoolHead(items); i != WORLD_ENTITY_NIL; i = next )
    {
        struct WorldEntity_ObjStack const* const item = World_EntityPoolGet(items, i);
        struct GameWorldZone const at = { view,
                                          world->_base_tile_x + item->grid_position.x,
                                          world->_base_tile_z + item->grid_position.z,
                                          0 };

        next = World_EntityPoolNext(items, i);
        if( !contains_zone(&v->requested_map, at) )
            World_ObjStackDel(world, i);
    }
    for( int i = 0; i < world->loc_change_count; i++ )
    {
        struct World_LocChange const change = world->loc_changes[i];
        struct GameWorldZone const at = {
            view, world->_base_tile_x + change.x, world->_base_tile_z + change.z, 0
        };

        if( contains_zone(&v->requested_map, at) )
            world->loc_changes[count++] = change;
    }
    world->loc_change_count = count;
    GameWorld_ClearHiddenLocs(w, view);
}

/* A map of nothing, where the wanted one is to be. Time goes on in it: who stands there moves and
 * fights. Whoever stood in one like it before moves with it. */
static void
install_empty_map(
    struct GameWorld* w,
    struct WorldAsk const* ask)
{
    struct World* const world = w->views.views[ask->view].world;
    int const old_x = world->_base_tile_x;
    int const old_z = world->_base_tile_z;

    GameWorld_ClearEvents(w, world);
    GameWorld_DropLocModels(w, world);
    World_ResetScene(world, ask->zone_x, ask->zone_z, ask->scene_size);
    World_SetLoadComplete(world, true);
    if( ask->view != WORLDVIEW_ROOT )
        return;
    World_ShiftEntities(world, world->_base_tile_x - old_x, world->_base_tile_z - old_z);
    (void)World_PlaceParked(world, world->_base_tile_x, world->_base_tile_z);
}

/* The deck is at its place from now on: who has a tile of it stands on it. */
static void
place_deck_view(
    struct GameWorld* w,
    struct GameWorldView* v)
{
    struct Worldview* const row = &w->views.views[v->requested_map.view];
    struct WorldStreamWindow const at = WorldAsk_Window(&v->requested_map);

    row->base_x = at.base_x * 8;
    row->base_z = at.base_z * 8;
    if( row->world->_base_tile_x != row->base_x || row->world->_base_tile_z != row->base_z )
        WorldAsk_Clear(&v->current_map);
}

void
GameWorld_RequestMap(
    struct GameWorld* w,
    struct WorldAsk* ask)
{
    int const view = ask->view;
    struct GameWorldView* v = find_view(w, view);

    if( !v )
    {
        v = w->view[view] = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*v));
        assert(v);
    }
    if( v->requested_map.kind == WORLD_BUILD_NONE )
        v->requested_cycle = w->cycle;
    WorldAsk_Clear(&v->requested_map);
    WorldAsk_Move(&v->requested_map, ask);
    if( view != WORLDVIEW_ROOT )
        place_deck_view(w, v);
    remove_items_outside(w, v, view);
    if( v->current_map.kind == WORLD_BUILD_NONE )
        install_empty_map(w, &v->requested_map);
    if( !GameWorld_HasMap(
            w, view) ) /* a deck that has moved: its map is empty until this one is in */
        GameWorld_ClearPendingLocs(w, view);
    if( view != WORLDVIEW_ROOT )
    {
        GameWorld_AssignActorsToDecks(w);
        return;
    }
    /* v3's rules for movers judge the edge of the map by the one that the server speaks of. */
    w->root->window_dx = WorldAsk_Window(&v->requested_map).base_x * 8 - w->root->_base_tile_x;
    w->root->window_dz = WorldAsk_Window(&v->requested_map).base_z * 8 - w->root->_base_tile_z;
    w->root->window_open = 1;
    w->root->window_effect_mark = w->root->effect_serial;
}

/* ---- installed ---- */

static void
assign_loc_ids(
    struct GameWorld* w,
    struct World* world)
{
    struct World_EntityPool const* const locs = &world->entities.scenery;

    for( int i = World_EntityPoolHead(locs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(locs, i) )
        ((struct WorldEntity_Scenery*)World_EntityPoolAt(locs, i))->element_id =
            GameWorld_NewEntityId(w);
}

/* Who was parked stands on his tile now. v3 puts him there as if he had been set down this moment,
 * which ends what he does; but the server did that earlier, and he has begun something since. */
static void
place_waiting_actors(struct World* root)
{
    struct Doing
    {
        struct WorldEntityFacet_Animation* animation;
        struct WorldEntityFacet_Animation what;
    }* doing;
    struct World_EntityPool const* const players = &root->entities.player;
    struct World_EntityPool const* const npcs = &root->entities.npc;
    int count = 0;

    doing = ToriMem_Alloc(
        ToriMem_Scene(), (size_t)(players->active_count + npcs->active_count + 1) * sizeof(*doing));
    assert(doing);
    for( int i = World_EntityPoolHead(players); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(players, i) )
    {
        struct WorldEntity_Player* const p = World_EntityPoolGet(players, i);

        if( p->view_placement.parked )
            doing[count++] = (struct Doing){ &p->animation, p->animation };
    }
    for( int i = World_EntityPoolHead(npcs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(npcs, i) )
    {
        struct WorldEntity_NPC* const n = World_EntityPoolGet(npcs, i);

        if( n->view_placement.parked )
            doing[count++] = (struct Doing){ &n->animation, n->animation };
    }
    (void)World_PlaceParked(root, root->_base_tile_x, root->_base_tile_z);
    for( int i = 0; i < count; i++ )
        *doing[i].animation = doing[i].what;
    ToriMem_Free(ToriMem_Scene(), doing);
}

static void
shift_entities(
    struct GameWorld* w,
    int dx,
    int dz)
{
    struct World* const root = w->root;

    World_ShiftEntities(root, dx, dz);
    place_waiting_actors(root);
    (void)World_ShiftEffectsSince(root, dx, dz, root->window_effect_mark);
    root->window_dx = 0;
    root->window_dz = 0;
    root->window_open = 0;
}

void
GameWorld_InstallMap(
    struct GameWorld* w,
    int view,
    struct World* made,
    struct RS_LocChange* multilocs,
    int multiloc_count)
{
    struct GameWorldView* const v = find_view(w, view);
    struct World* const world = w->views.views[view].world;
    int const dx = made->_base_tile_x - world->_base_tile_x;
    int const dz = made->_base_tile_z - world->_base_tile_z;

    assert(v);
    assert(v->requested_map.kind != WORLD_BUILD_NONE);
    assert(WorldAsk_Window(&v->requested_map).base_x * 8 == made->_base_tile_x);
    assert(WorldAsk_Window(&v->requested_map).base_z * 8 == made->_base_tile_z);
    GameWorld_ClearEvents(w, world);
    GameWorld_DropLocModels(w, world);
    GameWorld_ClearPendingLocs(w, view);
    assign_loc_ids(w, made);
    World_SwapScene(world, made);
    for( int i = 0; w->rules.route_search_size > 0 && i < COLLISION_LEVELS; i++ )
        collision_map_set_route_window(world->collision_maps[i], w->rules.route_search_size);
    if( view == WORLDVIEW_ROOT )
        shift_entities(w, dx, dz);
    WorldAsk_Clear(&v->current_map);
    WorldAsk_Move(&v->current_map, &v->requested_map);
    ToriMem_Free(ToriMem_Scene(), v->multilocs);
    v->multilocs = multilocs;
    v->multiloc_count = multiloc_count;
    v->carried_changes = ToriMem_Alloc(
        ToriMem_Scene(), ((size_t)world->loc_change_count + 1) * sizeof(*v->carried_changes));
    assert(v->carried_changes);
    v->carried_change_count =
        World_LocChangesTakeStanding(world, v->carried_changes, world->loc_change_count + 1);
}

bool
GameWorld_TakeCarriedLocChange(
    struct GameWorld* w,
    int view,
    struct RS_LocChange* out)
{
    struct GameWorldView* const v = find_view(w, view);
    struct World_LocChange const* s;

    if( v->carried_change_count == 0 )
    {
        ToriMem_Free(ToriMem_Scene(), v->carried_changes);
        v->carried_changes = NULL;
        return false;
    }
    s = &v->carried_changes[--v->carried_change_count];
    RS_LocChange_Fill(
        out, s->x, s->z, s->level, s->new_type, s->new_shape, s->new_angle, s->op_flags, s->ops);
    return true;
}
