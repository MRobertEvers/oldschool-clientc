/* The boats, their decks, and who is on them. */
#include "world/boats.h"

#include "game/rs_scene_frame.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/world_internal.h"

#include <assert.h>

#define DECK_ZONES_MOST 13 /* along a side: PKT_MAP_REBUILD_ZONES */

/* ---- views ---- */

bool
GameWorld_HasView(
    struct GameWorld const* w,
    int view)
{
    assert(w);
    return view >= 0 && view < WORLDVIEW_MAX && WorldviewRegistry_IsLive(&w->views, view);
}

struct Worldview const*
GameWorld_GetView(
    struct GameWorld const* w,
    int view)
{
    assert(GameWorld_HasView(w, view));
    return &w->views.views[view];
}

int
GameWorld_GetPacketView(struct GameWorld const* w)
{
    assert(w);
    return WorldviewRegistry_Active(&w->views);
}

void
GameWorld_SetPacketView(
    struct GameWorld* w,
    int view,
    int level)
{
    assert(GameWorld_HasView(w, view));
    WorldviewRegistry_SetActiveWorld(&w->views, view, level);
}

void
GameWorld_ResetPacketView(struct GameWorld* w)
{
    assert(w);
    WorldviewRegistry_ResetActive(&w->views);
}

int
GameWorld_FindViewOfBoat(
    struct GameWorld const* w,
    int boat_id)
{
    assert(w);
    _Static_assert(WORLDVIEW_SLOT_NONE == -1, "as boats.h says");
    return WorldviewRegistry_SlotForWire(&w->views, boat_id);
}

/* ---- boats ---- */

static struct Wev*
get_live_boat(
    struct GameWorld* w,
    int view)
{
    assert(view > WORLDVIEW_ROOT);
    assert(Wevs_IsLive(&w->boats, view));
    return Wevs_Get(&w->boats, view);
}

struct Wev const*
GameWorld_GetBoat(
    struct GameWorld const* w,
    int view)
{
    assert(w);
    return view > WORLDVIEW_ROOT && view < WORLDVIEW_MAX && Wevs_IsLive(&w->boats, view)
               ? &w->boats.wevs[view]
               : NULL;
}

int
GameWorld_CountBoatsInView(
    struct GameWorld const* w,
    int view)
{
    assert(w);
    return Wevs_ViewListCount((struct Wevs*)&w->boats, view); /* v3 only reads it */
}

struct Wev const*
GameWorld_GetBoatInView(
    struct GameWorld const* w,
    int view,
    int index)
{
    assert(index >= 0);
    return index < GameWorld_CountBoatsInView(w, view)
               ? Wevs_ViewListAt((struct Wevs*)&w->boats, view, index)
               : NULL;
}

int
GameWorld_GetPlayerBoat(struct GameWorld const* w)
{
    assert(w);
    return Wevs_AboardView((struct Wevs*)&w->boats);
}

double
GameWorld_GetBoatClock(struct GameWorld const* w)
{
    assert(w);
    return w->boats.clock;
}

void
GameWorld_MoveBoat(
    struct GameWorld* w,
    int view,
    struct BoatMove const* move)
{
    assert(move);
    Wev_ApplyMove(
        get_live_boat(w, view),
        move->dx,
        move->dy,
        move->dz,
        move->turn,
        move->at_once,
        w->boats.clock);
}

void
GameWorld_SetBoatOps(
    struct GameWorld* w,
    int view,
    int op_mask)
{
    get_live_boat(w, view)->op_mask = (unsigned)op_mask;
}

void
GameWorld_PlayBoatSequence(
    struct GameWorld* w,
    int view,
    int sequence,
    int delay)
{
    struct Wev* const boat = get_live_boat(w, view);

    boat->seq_id = sequence;
    boat->seq_delay = delay;
    boat->seq_start_cycle = w->boats.clock + delay;
}

void
GameWorld_EndBoatSequence(
    struct GameWorld* w,
    int view)
{
    struct Wev* const boat = get_live_boat(w, view);

    boat->seq_id = -1;
    boat->anim_start_cycle = w->boats.clock;
}

void
GameWorld_SetBoatBob(
    struct GameWorld* w,
    int view,
    int height)
{
    get_live_boat(w, view)->bob_y = height;
}

/* ---- which lie flat ---- */

static bool
has_an_option(struct WorldEntity_NPC const* npc)
{
    for( int i = 0; i < 5; i++ )
        if( npc->labels->actions[i].name[0] )
            return true;
    return false;
}

static struct WevActorFootprint
measure_footprint(
    struct GameWorld const* w,
    struct WorldEntityFacet_ViewPlacement const* at,
    struct WorldEntityFacet_DrawPosition const* drawn,
    int size)
{
    int x = (int)drawn->x;
    int z = (int)drawn->z;

    GameWorld_DeckToRootPosition(w, at->view_id, &x, &z);
    return (struct WevActorFootprint){ w->root->_base_tile_x * 128 + x,
                                       w->root->_base_tile_z * 128 + z,
                                       size > 0 ? size : 1 };
}

/* Of everybody whom the player may want to see or click. */
static int
list_footprints(
    struct GameWorld const* w,
    struct WevActorFootprint* out)
{
    struct WorldEntity_Player const* player;
    struct WorldEntity_NPC const* npc;
    int count = 0;

    for( int at = -1; (player = GameWorld_NextPlayer(w, &at)); )
        out[count++] = measure_footprint(w, &player->view_placement, &player->draw_position, 1);
    for( int at = -1; (npc = GameWorld_NextNpc(w, &at)); )
        if( !npc->multinpc_hidden && has_an_option(npc) )
            out[count++] =
                measure_footprint(w, &npc->view_placement, &npc->draw_position, npc->size);
    return count;
}

void
GameWorld_SelectFlatBoats(
    struct GameWorld* w,
    int limit)
{
    int const aboard = GameWorld_GetPlayerBoat(w);
    struct WevActorFootprint* actors = NULL;
    int count = 0;

    if( GameWorld_CountBoatsInView(w, WORLDVIEW_ROOT) == 0 )
        return;
    if( Wevs_ActorOverlapWanted(&w->boats, aboard) )
    {
        size_t const most =
            (size_t)(w->root->entities.player.count + w->root->entities.npc.count + 1);

        actors = ToriMem_Alloc(ToriMem_Scene(), most * sizeof(*actors));
        assert(actors);
        count = list_footprints(w, actors);
    }
    Wevs_SelectRenderStates(&w->boats, aboard, limit, actors, count);
    ToriMem_Free(ToriMem_Scene(), actors);
}

/* ---- they come and go ---- */

/* The view of its deck, which has no map yet. */
static int
add_deck(
    struct GameWorld* w,
    int id,
    int size_x,
    int size_z)
{
    struct WorldBuilder* const stand_in = (struct WorldBuilder*)w; /* game_world.c, begin */
    int const parent = WorldviewRegistry_Active(&w->views);
    int const view = WorldviewRegistry_FreeSlot(&w->views);
    int const side = size_x > size_z ? size_x : size_z;
    struct Worldview* row;

    if( view == WORLDVIEW_SLOT_NONE || id == WORLDVIEW_WIRE_ROOT || size_x <= 0 || size_z <= 0 ||
        side / 8 > DECK_ZONES_MOST )
    {
        TORIRS_LOG("world: boat %d of %d x %d tiles is refused\n", id, size_x, size_z);
        return -1;
    }
    row = WorldviewRegistry_Register(
        &w->views, view, id, World_New(), stand_in, 0, 0, size_x, size_z, parent);
    row->builder = NULL;
    World_SetFeatures(row->world, w->rules.features);
    row->parent_level = w->views.views[parent].level;
    return view;
}

int
GameWorld_AddBoat(
    struct GameWorld* w,
    struct NewBoat const* boat)
{
    int const on = GameWorld_GetPacketView(w);
    int view;
    int base_x;
    int base_z;

    assert(boat);
    assert(boat->type);
    view = add_deck(w, boat->id, boat->size_x, boat->size_z);
    if( view < 0 )
        return -1;
    GameWorld_GetServerBase(w, on, &base_x, &base_z);
    Wevs_Spawn(
        &w->boats,
        view,
        on,
        boat->type,
        boat->type_id,
        base_x * 128 + boat->x,
        base_z * 128 + boat->z,
        boat->angle,
        boat->priority_group,
        (unsigned)boat->op_mask)
        ->parent_level = w->views.views[view].parent_level;
    return view;
}

/* Back on the map, where the boat has him. */
static void
leave_deck(
    struct GameWorld* w,
    struct WorldEntityFacet_ViewPlacement* at,
    int* out_x,
    int* out_z)
{
    int yaw;

    *out_x = 0;
    *out_z = 0;
    at->view_id = at->home_view;
    (void)WorldSet_ActorRootFrame(&w->set, at, out_x, out_z, &yaw);
    at->home_view = WORLDVIEW_ROOT;
    at->view_id = WORLDVIEW_ROOT;
    *out_x >>= 7;
    *out_z >>= 7;
}

void
GameWorld_RemoveBoat(
    struct GameWorld* w,
    int view)
{
    struct World_EntityPool const* const players = &w->root->entities.player;
    int x;
    int z;

    assert(view > WORLDVIEW_ROOT);
    while( Wevs_ViewListCount(&w->boats, view) > 0 )
        GameWorld_RemoveBoat(w, Wevs_ViewListAt(&w->boats, view, 0)->id);
    if( WorldviewRegistry_Active(&w->views) == view )
        WorldviewRegistry_ResetActive(&w->views);
    RS_EntitySync_ClearViewNpcs(&w->sync, w->root, view);
    for( int i = World_EntityPoolHead(players); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(players, i) )
    {
        struct WorldEntity_Player* const p = World_EntityPoolGet(players, i);

        if( p->view_placement.home_view != view )
            continue;
        leave_deck(w, &p->view_placement, &x, &z);
        World_PlayerPathJump(w->root, i, true, x, z);
    }
    Wevs_AboardViewGone(&w->boats, view);
    Wevs_Despawn(&w->boats, view);
    GameWorld_ClearHiddenLocs(w, view);
    GameWorld_ClearPendingLocs(w, view);
    GameWorld_FreeView(w, view);
    GameWorld_ClearEvents(w, w->views.views[view].world);
    GameWorld_DropLocModels(w, w->views.views[view].world);
    WorldviewRegistry_Release(&w->views, view);
}

void
GameWorld_AssignActorsToDecks(struct GameWorld* w)
{
    struct World_EntityPool const* const players = &w->root->entities.player;
    struct RS_SceneFrame frame;

    assert(w);
    GameWorld_FillSceneFrame(w, WORLDVIEW_ROOT, &frame);
    for( int i = World_EntityPoolHead(players); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(players, i) )
    {
        struct WorldEntity_Player* const p = World_EntityPoolGet(players, i);
        int x;
        int z;
        int home;

        if( !p->view_placement.has_abs )
            continue;
        home = WorldviewRegistry_HomeViewForAbsTile(
            &w->views, p->view_placement.abs_x, p->view_placement.abs_z, &x, &z);
        if( home == p->view_placement.home_view )
            continue;
        if( home == WORLDVIEW_ROOT )
        {
            x = RS_SceneFrame_PlaceAbsX(&frame, p->view_placement.abs_x);
            z = RS_SceneFrame_PlaceAbsZ(&frame, p->view_placement.abs_z);
        }
        p->view_placement.home_view = (int16_t)home;
        World_PlayerPathJump(w->root, i, true, x, z);
    }
}

int
GameWorld_GetDeckLevel(
    struct GameWorld const* w,
    int view)
{
    int plane;

    assert(w);
    assert(Wevs_IsLive(&w->boats, view));
    plane = w->boats.wevs[view].config->plane;
    return plane < 0 ? 0 : plane >= COLLISION_LEVELS ? COLLISION_LEVELS - 1 : plane;
}

void
GameWorld_GetDeckBounds(
    struct GameWorld const* w,
    int view,
    struct WevDeckBox* out)
{
    struct Worldview const* const deck = &w->views.views[view];
    struct Wev const* const boat = &w->boats.wevs[view];
    struct World const* const on = w->views.views[boat->parent_view_id].world;

    assert(boat->live);
    Wev_DeckBoxInParent(
        boat, deck->size_x_tiles, deck->size_z_tiles, on->_base_tile_x, on->_base_tile_z, out);
}

void
GameWorld_DeckToRootPosition(
    struct GameWorld const* w,
    int view,
    int* x,
    int* z)
{
    struct WevDeckBox box;

    for( ; view != WORLDVIEW_ROOT; view = w->boats.wevs[view].parent_view_id )
    {
        GameWorld_GetDeckBounds(w, view, &box);
        Wev_ParentFromDeck(&box, *x, *z, x, z);
    }
}

int
GameWorld_GroundHeightAt(
    struct GameWorld const* w,
    int view,
    int x,
    int z,
    int level,
    bool bobs)
{
    int ground = World_HeightAt(w->views.views[view].world, x, z, level);

    for( ; view != WORLDVIEW_ROOT; view = w->boats.wevs[view].parent_view_id )
        ground += w->boats.wevs[view].y + (bobs ? w->boats.wevs[view].bob_y : 0);
    return ground;
}

int
GameWorld_FindActorDeck(
    struct GameWorld const* w,
    int x,
    int z)
{
    struct World_EntityPool const* const players = &w->root->entities.player;
    struct World_EntityPool const* const npcs = &w->root->entities.npc;

    if( Wevs_ViewListCount(&w->boats, WORLDVIEW_ROOT) == 0 )
        return WORLDVIEW_ROOT;
    for( int i = World_EntityPoolHead(players); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(players, i) )
    {
        struct WorldEntity_Player const* const p = World_EntityPoolGet(players, i);

        if( p->view_placement.view_id != WORLDVIEW_ROOT && p->view_placement.x == x &&
            p->view_placement.z == z )
            return p->view_placement.view_id;
    }
    for( int i = World_EntityPoolHead(npcs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(npcs, i) )
    {
        struct WorldEntity_NPC const* const n = World_EntityPoolGet(npcs, i);

        if( n->view_placement.view_id != WORLDVIEW_ROOT && n->view_placement.x == x &&
            n->view_placement.z == z )
            return n->view_placement.view_id;
    }
    return WORLDVIEW_ROOT;
}
