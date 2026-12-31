/* The boats, their decks, and who is on them. */
#include "game/rs_scene_frame.h"
#include "log/torirs_log.h"
#include "world/game_world.h"
#include "world/world_internal.h"

#include <assert.h>

#define DECK_ZONES_MOST 13 /* along a side: PKT_MAP_REBUILD_ZONES */

int
GameWorld_AddDeckView(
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
