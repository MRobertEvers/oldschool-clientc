#include "world/actor_changes.h"

#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>

int
GameWorld_AddPlayer(
    struct GameWorld* w,
    int x,
    int z,
    int level,
    struct WorldEntityFacet_IdleAnimations const* walks)
{
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(w);
    int const at = World_PlayerSpawn(w->root, GameWorld_NewEntityId(w), level, x, z, *walks);
    struct WorldEntity_Player* const player = World_EntityPoolAt(&w->root->entities.player, at);

    player->server_pid = -1;
    /* A server of 2004 says how far from him the newcomer is, and no more. While his map loads
     * that is needed as a tile of the whole world, for in the old map there may be none. */
    if( me && me->view_placement.has_abs && me->view_placement.home_view == WORLDVIEW_ROOT )
    {
        player->view_placement.abs_x = me->view_placement.abs_x;
        player->view_placement.abs_z = me->view_placement.abs_z;
        player->view_placement.has_abs = 1;
    }
    return at;
}

int
GameWorld_AddNpc(
    struct GameWorld* w,
    int type,
    int outer,
    int x,
    int z,
    int level,
    int size,
    struct WorldEntityFacet_IdleAnimations const* walks)
{
    int const at =
        World_NpcSpawn(w->root, GameWorld_NewEntityId(w), type, level, x, z, size, *walks);

    if( outer >= 0 )
        ((struct WorldEntity_NPC*)World_EntityPoolAt(&w->root->entities.npc, at))->base_npc_id =
            outer;
    return at;
}

void
GameWorld_SetNpcHidden(
    struct GameWorld* w,
    int at,
    bool hidden)
{
    ((struct WorldEntity_NPC*)World_EntityPoolAt(&w->root->entities.npc, at))->multinpc_hidden =
        hidden;
}

void
GameWorld_PlayPlayerSequence(
    struct GameWorld* w,
    int pid,
    int sequence,
    int delay)
{
    int const at = GameWorld_FindPlayerIndex(w, pid);

    if( at >= 0 )
        World_PlayerSetPrimaryAnimation(w->root, at, sequence, delay);
}

void
GameWorld_PlayNpcSequence(
    struct GameWorld* w,
    int slot,
    int sequence,
    int delay)
{
    int const at = GameWorld_FindNpcIndex(w, slot);

    if( at >= 0 )
        World_NpcSetPrimaryAnimation(w->root, at, sequence, delay);
}

void
GameWorld_StopSequencesInView(
    struct GameWorld* w,
    int view)
{
    struct WorldEntity_Player const* player;
    struct WorldEntity_NPC const* npc;

    for( int at = -1; (player = GameWorld_NextPlayer(w, &at)); )
        if( player->view_placement.home_view == view )
            World_PlayerSetPrimaryAnimation(w->root, at, -1, 0);
    for( int at = -1; (npc = GameWorld_NextNpc(w, &at)); )
        if( npc->view_placement.home_view == view )
            World_NpcSetPrimaryAnimation(w->root, at, -1, 0);
}

void
GameWorld_SetPlayerOverheadText(
    struct GameWorld* w,
    int pid,
    char const* text,
    int colour,
    int effect)
{
    int const at = GameWorld_FindPlayerIndex(w, pid);

    assert(text);
    if( at >= 0 )
        World_PlayerSetChat(w->root, at, text, colour, effect);
}

void
GameWorld_SetPlayerName(
    struct GameWorld* w,
    int pid,
    char const* name)
{
    int const at = GameWorld_FindPlayerIndex(w, pid);

    assert(name);
    if( at >= 0 )
        World_PlayerSetName(w->root, World_EntityPoolAt(&w->root->entities.player, at), name);
}

void
GameWorld_AttachLocToPlayer(
    struct GameWorld* w,
    int pid,
    struct AttachedLoc const* loc)
{
    int const at = GameWorld_FindPlayerIndex(w, pid);
    struct WorldEntity_Player* player;

    assert(loc);
    if( at < 0 )
        return;
    player = World_EntityPoolAt(&w->root->entities.player, at);
    player->loc_start_cycle = w->root->cycle + loc->from;
    player->loc_stop_cycle = w->root->cycle + loc->until;
    player->loc_merge_id = loc->loc;
    player->loc_merge_shape = loc->shape;
    player->loc_merge_angle = loc->angle;
}

void
GameWorld_SetNpcHeadIcons(
    struct GameWorld* w,
    int slot,
    int const group[NPC_HEAD_ICONS],
    int const sprite[NPC_HEAD_ICONS])
{
    int const at = GameWorld_FindNpcIndex(w, slot);

    _Static_assert((int)NPC_HEAD_ICONS == WORLD_NPC_HEADICON_SLOTS, "v3's number of them");
    if( at >= 0 )
        World_NpcSetHeadiconCustom(w->root, at, true, group, sprite);
}

void
GameWorld_RemoveNpcsInView(
    struct GameWorld* w,
    int view)
{
    assert(w);
    if( view != WORLDVIEW_ROOT )
    {
        RS_EntitySync_ClearViewNpcs(&w->sync, w->root, view);
        return;
    }
    for( int i = 0; i < w->sync.active_npc_count; i++ )
        RS_EntitySync_RemoveNpc(&w->sync, w->root, w->sync.active_npcs[i]);
    w->sync.active_npc_count = 0;
}

/* ---- graphics that are worn ---- */

void
GameWorld_AttachGraphicToPlayer(
    struct GameWorld* w,
    int pid,
    struct AttachedGraphic const* g)
{
    int const at = GameWorld_FindPlayerIndex(w, pid);

    assert(g);
    if( at >= 0 )
        World_PlayerSetSpotanim(w->root, at, g->slot, g->id, g->height, g->delay, false);
}

void
GameWorld_AttachGraphicToNpc(
    struct GameWorld* w,
    int slot,
    struct AttachedGraphic const* g)
{
    int const at = GameWorld_FindNpcIndex(w, slot);

    assert(g);
    if( at >= 0 )
        World_NpcSetSpotanim(w->root, at, g->slot, g->id, g->height, g->delay, false);
}

static struct WorldEntityFacet_EntitySpotanims*
get_attached_graphics(
    struct GameWorld* w,
    bool npc,
    int at)
{
    struct World_EntityList* const all = &w->root->entities;

    return npc ? &((struct WorldEntity_NPC*)World_EntityPoolAt(&all->npc, at))->spotanims
               : &((struct WorldEntity_Player*)World_EntityPoolAt(&all->player, at))->spotanims;
}

bool
GameWorld_NextGraphicWithoutEntityId(
    struct GameWorld* w,
    bool npc,
    int at,
    int* worn,
    int* graphic)
{
    struct WorldEntityFacet_EntitySpotanims* const all = get_attached_graphics(w, npc, at);

    for( int i = 0; i < all->count; i++ )
    {
        struct WorldEntityFacet_EntitySpotanim* const it = &all->items[i];

        if( it->id == it->element_spotanim_id )
            continue;
        /* Another graphic is another entity: the old one is not to be seen until the new one is
         * there. */
        if( it->element_id > 0 )
            EntityModels_RemoveModel(&w->entity_models, it->element_id);
        it->element_id = -1;
        it->element_spotanim_id = it->id;
        if( it->id < 0 )
            continue;
        *worn = i;
        *graphic = it->id;
        return true;
    }
    return false;
}

int
GameWorld_AssignGraphicEntityId(
    struct GameWorld* w,
    bool npc,
    int at,
    int worn)
{
    struct WorldEntityFacet_EntitySpotanim* const it =
        &get_attached_graphics(w, npc, at)->items[worn];

    it->element_id = GameWorld_NewEntityId(w);
    (void)World_SeqSpotanim(w->root, it->id); /* asked for now, not when it is due */
    return it->element_id;
}
