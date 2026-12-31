#include "world/game_world.h"

#include "mem/torirs_mem.h"
#include "world/world_parts.h"

#include <assert.h>
#include <string.h>

/* Where the local player is filed until UPDATE_PID says another pid. Newer revisions never say
 * one. */
#define LOCAL_PID_UNSAID 2047

int
GameWorld_NewId(struct GameWorld* w)
{
    assert(w);
    assert(w->last_id < INT32_MAX);
    return ++w->last_id;
}

void
GameWorld_EventsRead(
    struct GameWorld* w,
    struct World* world)
{
    assert(w);
    for( int i = 0; i < World_EventsCount(world); i++ )
    {
        struct World_Event const* const event = World_EventsPeek(world, i);

        if( event->kind == WorldEventKind_EntityRemoved )
            Looks_Remove(&w->looks, event->element_id);
    }
    World_EventsClear(world);
}

void
GameWorld_EndLocLooks(
    struct GameWorld* w,
    struct World const* world)
{
    struct World_EntityPool const* const locs = &world->entities.scenery;

    for( int i = World_EntityPoolHead(locs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(locs, i) )
        Looks_Remove(
            &w->looks,
            ((struct WorldEntity_Scenery const*)World_EntityPoolAt(locs, i))->element_id);
}

/* Of a session: its World, and what is known by it. */
static void
begin(struct GameWorld* w)
{
    /* v3's registry wants the view's builder too. There is none here: the WorldWindow Task has its
     * own. */
    struct WorldBuilder* const stand_in = (struct WorldBuilder*)w;

    WorldviewRegistry_Init(&w->views);
    Wevs_Init(&w->boats);
    w->root = World_New();
    WorldviewRegistry_RegisterRoot(&w->views, w->root, stand_in)->builder = NULL;
    w->set = (struct WorldSet){ w->root, &w->views, &w->boats };
    World_SetWorldSet(w->root, &w->set);
    World_SetProjectileTerrainHeights(w->root, true);
    /* It says which sequences it needs, and GameCore gives them (World_SeqTableSet). */
    World_SeqTableAttach(w->root);
    World_SetSeqWantEvents(w->root, true);
}

void
GameWorld_EndView(
    struct GameWorld* w,
    int view)
{
    struct GameWorldView* const v = w->view[view];

    w->view[view] = NULL;
    if( !v )
        return;
    WorldAsk_Clear(&v->in_use);
    WorldAsk_Clear(&v->wanted);
    ToriMem_Free(ToriMem_Scene(), v->multilocs);
    ToriMem_Free(ToriMem_Scene(), v->standing);
    ToriMem_Free(ToriMem_Scene(), v);
}

static void
end(struct GameWorld* w)
{
    for( int view = WORLDVIEW_MAX - 1; view > WORLDVIEW_ROOT; view-- )
        if( WorldviewRegistry_IsLive(&w->views, view) )
            GameWorld_RemoveBoat(w, view);
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        GameWorld_EndView(w, view);
    RS_EntitySync_Clear(&w->sync, w->root);
    WorldviewRegistry_Free(&w->views);
    World_Free(w->root);
    w->root = NULL;
    w->merge_count = 0;
    /* One at a time: what they had of Scene's is handed back. */
    for( int i = 0; i < w->looks.row_count; i++ )
        while( w->looks.rows[i].entity )
            Looks_Remove(&w->looks, w->looks.rows[i].entity);
}

struct GameWorld*
GameWorld_New(void)
{
    struct GameWorld* const w = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*w));

    assert(w);
    RS_EntitySync_Init(&w->sync);
    begin(w);
    return w;
}

void
GameWorld_SetRules(
    struct GameWorld* w,
    struct GameWorldRules rules)
{
    assert(w);
    w->rules = rules;
}

void
GameWorld_Free(struct GameWorld* w)
{
    if( !w )
        return;
    end(w);
    RS_EntitySync_Free(&w->sync);
    Looks_Free(&w->looks);
    ToriMem_Free(ToriMem_Scene(), w->merges);
    ToriMem_Free(ToriMem_Scene(), w->route);
    ToriMem_Free(ToriMem_Scene(), w);
}

void
GameWorld_Clear(struct GameWorld* w)
{
    assert(w);
    end(w);
    w->sync.local_pid = -1;
    begin(w);
}

/* ---- who the player is ---- */

int
GameWorld_LocalPid(struct GameWorld const* w)
{
    assert(w);
    return w->sync.local_pid >= 0 ? w->sync.local_pid : LOCAL_PID_UNSAID;
}

struct WorldEntity_Player*
GameWorld_LocalPlayer(struct GameWorld* w)
{
    int index;

    assert(w);
    if( !RS_EntitySync_FindPlayer(&w->sync, GameWorld_LocalPid(w), &index, NULL) )
        return NULL;
    return World_EntityPoolGet(&w->root->entities.player, index);
}

int
GameWorld_PlayerFloor(struct GameWorld* w)
{
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(w);

    if( Wevs_AboardView(&w->boats) != WORLDVIEW_ROOT )
        return w->views.views[WORLDVIEW_ROOT].level;
    return player ? player->grid_position.level : 0;
}

/* ---- 20 ms ---- */

/* Where he stands on the deck he is on: World reads it when one turns to another across two
 * views. */
static void
stand_on_deck(
    struct WorldEntityFacet_ViewPlacement* at,
    struct WorldEntityFacet_DrawPosition const* drawn)
{
    at->view_id = at->home_view;
    at->x = (int)drawn->x;
    at->z = (int)drawn->z;
}

void
GameWorld_Step(struct GameWorld* w)
{
    struct World_EntityPool const* players;
    struct World_EntityPool const* npcs;
    struct WorldEntity_Player const* me;

    assert(w);
    w->cycle++;
    Wevs_Frame(&w->boats, 1.0, &w->views);
    if( !w->root->load_complete )
        return; /* no window was ever wanted */
    /* step 5: a picture between two steps moves them by a part of one */
    World_MoversAdvance(w->root, 1.0f);
    players = &w->root->entities.player;
    npcs = &w->root->entities.npc;
    for( int i = World_EntityPoolHead(players); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(players, i) )
    {
        struct WorldEntity_Player* const p = World_EntityPoolGet(players, i);

        stand_on_deck(&p->view_placement, &p->draw_position);
        if( p->loc_merge_id >= 0 &&
            (w->root->cycle < p->loc_start_cycle || w->root->cycle >= p->loc_stop_cycle) )
            p->loc_merge_id = -1;
    }
    for( int i = World_EntityPoolHead(npcs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(npcs, i) )
    {
        struct WorldEntity_NPC* const n = World_EntityPoolGet(npcs, i);

        stand_on_deck(&n->view_placement, &n->draw_position);
    }
    me = GameWorld_LocalPlayer(w);
    Wevs_SetAboardView(&w->boats, me ? me->view_placement.view_id : WORLDVIEW_ROOT);
    World_Cycle(w->root, 1);
    for( int view = 1; view < WORLDVIEW_MAX; view++ )
        if( WorldviewRegistry_IsLive(&w->views, view) )
        {
            World_CycleDeckGraphics(w->views.views[view].world, w->views.views[view].level, 1);
            GameWorld_EventsRead(w, w->views.views[view].world);
        }
}
