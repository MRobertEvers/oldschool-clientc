#include "world/game_world.h"

#include "mem/torirs_mem.h"
#include "world/boats.h"
#include "world/world_internal.h"

#include <assert.h>
#include <string.h>

/* Where the local player is filed until UPDATE_PID says another pid. Newer revisions never say
 * one. */
#define LOCAL_PID_UNSAID 2047

int
GameWorld_NewEntityId(struct GameWorld* w)
{
    assert(w);
    assert(w->last_entity_id < INT32_MAX);
    return ++w->last_entity_id;
}

void
GameWorld_ClearEvents(
    struct GameWorld* w,
    struct World* world)
{
    assert(w);
    for( int i = 0; i < World_EventsCount(world); i++ )
    {
        struct World_Event const* const event = World_EventsPeek(world, i);

        if( event->kind == WorldEventKind_EntityRemoved )
            EntityModels_RemoveModel(&w->entity_models, event->element_id);
    }
    World_EventsClear(world);
}

bool
GameWorld_NextEvent(
    struct GameWorld* w,
    struct GameWorldEvent* out)
{
    struct World* const root = w->root;
    int const* graphics;

    assert(out);
    while( w->graphics_left < 0 && w->events_read < World_EventsCount(root) )
    {
        struct World_Event const* const event = World_EventsPeek(root, w->events_read++);

        if( event->kind == WorldEventKind_SeqWanted )
            *out = (struct GameWorldEvent){ .kind = WORLD_NEEDS_SEQUENCE, .id = event->seq_id };
        else if( event->kind == WorldEventKind_EntityRemoved && event->removed_npc )
            *out = (struct GameWorldEvent){ .kind = WORLD_NPC_REMOVED, .npc = event->removed_npc };
        else if( event->kind == WorldEventKind_AnimFrameSound )
            *out = (struct GameWorldEvent){ .kind = WORLD_SEQUENCE_SOUND_DUE,
                                            .id = event->seq_id,
                                            .frame = event->frame,
                                            .view = GameWorld_FindActorDeck(w, event->x, event->z),
                                            .x = event->x,
                                            .z = event->z };
        else
            continue;
        return true;
    }
    if( w->graphics_left < 0 )
    {
        GameWorld_ClearEvents(w, root);
        w->events_read = 0;
        w->graphics_left = World_SeqTableSpotanimPending(root, &graphics);
    }
    /* From the last: the answer takes it off the list. */
    if( w->graphics_left > 0 )
    {
        (void)World_SeqTableSpotanimPending(root, &graphics);
        *out = (struct GameWorldEvent){ .kind = WORLD_NEEDS_GRAPHIC,
                                        .id = graphics[--w->graphics_left] };
        return true;
    }
    w->graphics_left = -1;
    return false;
}

void
GameWorld_SetSequenceInfo(
    struct GameWorld* w,
    int sequence,
    struct World_SeqInfo const* info)
{
    World_SeqTableSet(w->root, sequence, info);
}

void
GameWorld_SetGraphicSequence(
    struct GameWorld* w,
    int graphic,
    int sequence)
{
    World_SeqTableSetSpotanim(w->root, graphic, sequence >= 0 ? sequence : WORLD_SPOTANIM_SEQ_NONE);
}

void
GameWorld_EnableSoundEvents(struct GameWorld* w)
{
    w->sound_events_enabled = true;
    World_SetFrameSoundEvents(w->root, true);
}

void
GameWorld_DropLocModels(
    struct GameWorld* w,
    struct World const* world)
{
    struct World_EntityPool const* const locs = &world->entities.scenery;

    for( int i = World_EntityPoolHead(locs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(locs, i) )
        EntityModels_RemoveModel(
            &w->entity_models,
            ((struct WorldEntity_Scenery const*)World_EntityPoolAt(locs, i))->element_id);
}

/* Of a session: its World, and what is known by it. */
static void
init_session_state(struct GameWorld* w)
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
    World_SetFrameSoundEvents(w->root, w->sound_events_enabled);
    World_SetFeatures(w->root, w->rules.features);
    w->events_read = 0;
    w->graphics_left = -1;
    w->has_npc_info_origin = false;
    w->root->local_pid = GameWorld_LocalPid(w); /* for v3: GameWorld_SetLocalPid */
}

void
GameWorld_FreeView(
    struct GameWorld* w,
    int view)
{
    struct GameWorldView* const v = w->view[view];

    w->view[view] = NULL;
    if( !v )
        return;
    WorldAsk_Clear(&v->current_map);
    WorldAsk_Clear(&v->requested_map);
    ToriMem_Free(ToriMem_Scene(), v->multilocs);
    ToriMem_Free(ToriMem_Scene(), v->carried_changes);
    ToriMem_Free(ToriMem_Scene(), v);
}

static void
free_session_state(struct GameWorld* w)
{
    for( int view = WORLDVIEW_MAX - 1; view > WORLDVIEW_ROOT; view-- )
        if( WorldviewRegistry_IsLive(&w->views, view) )
            GameWorld_RemoveBoat(w, view);
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        GameWorld_FreeView(w, view);
    RS_EntitySync_Clear(&w->sync, w->root);
    WorldviewRegistry_Free(&w->views);
    World_Free(w->root);
    w->root = NULL;
    w->hidden_loc_count = 0;
    w->pending.loc_count = 0;
    w->pending.hand_item_count = 0;
    /* One at a time: what they had of Scene's is handed back. */
    for( int i = 0; i < w->entity_models.row_count; i++ )
        while( w->entity_models.rows[i].entity )
            EntityModels_RemoveModel(&w->entity_models, w->entity_models.rows[i].entity);
}

struct GameWorld*
GameWorld_New(void)
{
    struct GameWorld* const w = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*w));

    assert(w);
    RS_EntitySync_Init(&w->sync);
    init_session_state(w);
    return w;
}

void
GameWorld_SetRules(
    struct GameWorld* w,
    struct GameWorldRules rules)
{
    assert(w);
    w->rules = rules;
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        if( w->views.views[view].world )
            World_SetFeatures(w->views.views[view].world, rules.features);
}

void
GameWorld_Free(struct GameWorld* w)
{
    if( !w )
        return;
    free_session_state(w);
    RS_EntitySync_Free(&w->sync);
    EntityModels_Free(&w->entity_models);
    PendingModels_Free(&w->pending);
    ToriMem_Free(ToriMem_Scene(), w->hidden_locs);
    ToriMem_Free(ToriMem_Scene(), w->route);
    ToriMem_Free(ToriMem_Scene(), w);
}

void
GameWorld_Reset(struct GameWorld* w)
{
    assert(w);
    assert(w->pending.graphic_count == 0); /* their locks are the caller's */
    free_session_state(w);
    w->sync.local_pid = -1;
    init_session_state(w);
}

struct V3World
GameWorld_GetV3World(struct GameWorld* w)
{
    assert(w);
    return (struct V3World){ w->root, &w->views, &w->boats, &w->sync };
}

/* ---- who the player is ---- */

void
GameWorld_SetLocalPid(
    struct GameWorld* w,
    int pid)
{
    assert(w);
    w->sync.local_pid = pid;
    w->root->local_pid = GameWorld_LocalPid(w);
}

int const*
GameWorld_GetTrackedPlayers(
    struct GameWorld const* w,
    int* count)
{
    assert(w);
    assert(count);
    *count = w->sync.active_player_count;
    return w->sync.active_players;
}

int
GameWorld_LocalPid(struct GameWorld const* w)
{
    assert(w);
    return w->sync.local_pid >= 0 ? w->sync.local_pid : LOCAL_PID_UNSAID;
}

bool
GameWorld_MayBeLocalPid(
    struct GameWorld const* w,
    int pid)
{
    assert(w);
    return w->sync.local_pid < 0 || w->sync.local_pid == pid;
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
GameWorld_GetPlayerLevel(struct GameWorld* w)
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
place_on_deck(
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

        place_on_deck(&p->view_placement, &p->draw_position);
        if( p->loc_merge_id >= 0 &&
            (w->root->cycle < p->loc_start_cycle || w->root->cycle >= p->loc_stop_cycle) )
            p->loc_merge_id = -1;
    }
    for( int i = World_EntityPoolHead(npcs); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(npcs, i) )
    {
        struct WorldEntity_NPC* const n = World_EntityPoolGet(npcs, i);

        place_on_deck(&n->view_placement, &n->draw_position);
    }
    me = GameWorld_LocalPlayer(w);
    Wevs_SetAboardView(&w->boats, me ? me->view_placement.view_id : WORLDVIEW_ROOT);
    World_Cycle(w->root, 1);
    for( int view = 1; view < WORLDVIEW_MAX; view++ )
        if( WorldviewRegistry_IsLive(&w->views, view) )
        {
            World_CycleDeckGraphics(w->views.views[view].world, w->views.views[view].level, 1);
            GameWorld_ClearEvents(w, w->views.views[view].world);
        }
}
