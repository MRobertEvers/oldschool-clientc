#include "world/entities.h"

#include "world/game_world.h"

#include <assert.h>

struct World const*
GameWorld_GetMap(
    struct GameWorld const* w,
    int view)
{
    assert(w);
    assert(view >= 0);
    assert(view < WORLDVIEW_MAX);
    return w->views.views[view].world;
}

struct World const*
GameWorld_GetRootMap(struct GameWorld const* w)
{
    assert(w);
    return w->root;
}

/* ---- by the server's number ---- */

int
GameWorld_FindPlayerIndex(
    struct GameWorld const* w,
    int pid)
{
    struct World_EntityRecord const* record;

    assert(w);
    if( pid < 0 )
        return -1;
    record = World_EntityRegistryFindConst(
        &w->sync.registry, WORLD_ENTITY_ID(WORLD_ENTITY_KIND_PLAYER, pid));
    return record ? record->world_index : -1;
}

int
GameWorld_FindNpcIndex(
    struct GameWorld const* w,
    int slot)
{
    struct World_EntityRecord const* record;

    assert(w);
    if( slot < 0 )
        return -1;
    record = World_EntityRegistryFindConst(
        &w->sync.registry, WORLD_ENTITY_ID(WORLD_ENTITY_KIND_NPC, slot));
    return record ? record->world_index : -1;
}

struct WorldEntity_Player const*
GameWorld_FindPlayer(
    struct GameWorld const* w,
    int pid)
{
    int const index = GameWorld_FindPlayerIndex(w, pid);

    return index >= 0 ? GameWorld_GetPlayer(w, index) : NULL;
}

struct WorldEntity_NPC const*
GameWorld_FindNpc(
    struct GameWorld const* w,
    int slot)
{
    int const index = GameWorld_FindNpcIndex(w, slot);

    return index >= 0 ? GameWorld_GetNpc(w, index) : NULL;
}

int
GameWorld_GetTrackedNpcSlot(
    struct GameWorld const* w,
    int view,
    int index)
{
    int* list;
    int* count;
    int most;

    assert(w);
    assert(index >= 0);
    RS_EntitySync_NpcList((struct RS_EntitySync*)&w->sync, view, &list, &count, &most);
    return index < *count ? list[index] : -1;
}

struct WorldEntity_Player const*
GameWorld_FindPlayerByName(
    struct GameWorld const* w,
    char const* name)
{
    return World_PlayerFindByName(w->root, name, GameWorld_LocalPid(w));
}

/* ---- by EntityId ---- */

struct WorldEntity_Player const*
GameWorld_FindPlayerByEntityId(
    struct GameWorld const* w,
    int entity)
{
    assert(w);
    return World_PlayerGetByElementId(w->root, entity);
}

struct WorldEntity_NPC const*
GameWorld_FindNpcByEntityId(
    struct GameWorld const* w,
    int entity)
{
    assert(w);
    return World_NpcGetByElementId(w->root, entity, NULL);
}

struct WorldEntity_ObjStack const*
GameWorld_FindItemByEntityId(
    struct GameWorld const* w,
    int entity,
    int* view)
{
    assert(view);
    for( *view = 0; *view < WORLDVIEW_MAX; ++*view )
    {
        struct World const* const map = GameWorld_GetMap(w, *view);
        struct WorldEntity_ObjStack const* item;

        for( int index = -1; map && (item = GameWorld_NextItem(map, &index)); )
            if( item->element_id == entity )
                return item;
    }
    return NULL;
}

struct WorldEntity_Scenery const*
GameWorld_FindLocByEntityId(
    struct GameWorld const* w,
    int entity,
    int* view)
{
    assert(view);
    for( *view = 0; *view < WORLDVIEW_MAX; ++*view )
    {
        struct World const* const map = GameWorld_GetMap(w, *view);
        struct WorldEntity_Scenery const* loc;

        for( int index = -1; map && (loc = GameWorld_NextLoc(map, &index)); )
            if( loc->element_id == entity )
                return loc;
    }
    return NULL;
}

/* ---- by its place, and all of them ---- */

static void const*
next_entity(
    struct World_EntityPool const* pool,
    int* index)
{
    *index = *index < 0 ? World_EntityPoolHead(pool) : World_EntityPoolNext(pool, *index);
    return *index != WORLD_ENTITY_NIL ? World_EntityPoolAt(pool, *index) : NULL;
}

int
GameWorld_CountPlayers(struct GameWorld const* w)
{
    assert(w);
    return w->root->entities.player.active_count;
}

struct WorldEntity_Player const*
GameWorld_GetPlayer(
    struct GameWorld const* w,
    int index)
{
    return World_EntityPoolAt(&w->root->entities.player, index);
}

struct WorldEntity_NPC const*
GameWorld_GetNpc(
    struct GameWorld const* w,
    int index)
{
    return World_EntityPoolAt(&w->root->entities.npc, index);
}

struct WorldEntity_Projectile const*
GameWorld_GetProjectile(
    struct GameWorld const* w,
    int index)
{
    return World_EntityPoolAt(&w->root->entities.projectile, index);
}

struct WorldEntity_ObjStack const*
GameWorld_GetItem(
    struct World const* map,
    int index)
{
    return World_EntityPoolAt(&map->entities.obj_stack, index);
}

struct WorldEntity_Spotanim const*
GameWorld_GetGraphic(
    struct World const* map,
    int index)
{
    return World_EntityPoolAt(&map->entities.spotanim, index);
}

struct WorldEntity_Scenery const*
GameWorld_GetLoc(
    struct World const* map,
    int index)
{
    struct World_EntityPool const* const locs = &map->entities.scenery;

    /* A map may have fewer places than the one before. */
    return index < locs->count && World_EntityPoolIsActive(locs, index)
               ? World_EntityPoolAt(locs, index)
               : NULL;
}

void
GameWorld_SetPlayerFootprint(
    struct GameWorld* w,
    int entity,
    int tiles)
{
    struct WorldEntity_Player* const player = World_PlayerGetByElementId(w->root, entity);

    assert(player);
    assert(tiles > 0);
    player->transmog_size = (uint8_t)tiles;
}

void
GameWorld_ReplaceLocEntityId(
    struct GameWorld* w,
    int view,
    int index,
    int entity,
    int name)
{
    struct World const* const map = GameWorld_GetMap(w, view);
    struct WorldEntity_Scenery* const loc =
        map ? (struct WorldEntity_Scenery*)GameWorld_GetLoc(map, index) : NULL;

    if( loc && loc->element_id == entity )
        loc->element_id = name;
}

struct WorldEntity_Player const*
GameWorld_NextPlayer(
    struct GameWorld const* w,
    int* index)
{
    return next_entity(&w->root->entities.player, index);
}

struct WorldEntity_NPC const*
GameWorld_NextNpc(
    struct GameWorld const* w,
    int* index)
{
    return next_entity(&w->root->entities.npc, index);
}

struct WorldEntity_Projectile const*
GameWorld_NextProjectile(
    struct GameWorld const* w,
    int* index)
{
    return next_entity(&w->root->entities.projectile, index);
}

struct WorldEntity_Scenery const*
GameWorld_NextLoc(
    struct World const* map,
    int* index)
{
    return next_entity(&map->entities.scenery, index);
}

struct WorldEntity_ObjStack const*
GameWorld_NextItem(
    struct World const* map,
    int* index)
{
    return next_entity(&map->entities.obj_stack, index);
}

struct WorldEntity_Spotanim const*
GameWorld_NextGraphic(
    struct World const* map,
    int* index)
{
    return next_entity(&map->entities.spotanim, index);
}

/* ---- what is said of them ---- */

char const*
GameWorld_GetPlayerName(
    struct GameWorld const* w,
    struct WorldEntity_Player const* player)
{
    return World_PlayerName(w->root, player);
}

int
GameWorld_UpdateTransparency(
    struct GameWorld* w,
    struct WorldEntityTransparency const* fade)
{
    return WorldEntityTransparency_Alpha((struct WorldEntityTransparency*)fade, w->root->cycle);
}

char const*
GameWorld_GetOverheadText(
    struct GameWorld const* w,
    struct WorldEntityFacet_Chat const* chat)
{
    return World_ChatText(w->root, chat);
}

bool
GameWorld_IsActionPlaying(struct WorldEntityFacet_Animation const* animation)
{
    assert(animation);
    return animation->primary.anim_id > 0 && animation->primary.delay == 0;
}

bool
GameWorld_IsWornGraphicPlaying(
    struct WorldEntityFacet_EntitySpotanim const* graphic,
    int cycle)
{
    assert(graphic);
    return graphic->id >= 0 && graphic->frame >= 0 && cycle >= graphic->last_cycle;
}

struct WorldEntityFacet_Animation const*
GameWorld_GetDrawnAnimation(
    struct WorldEntityFacet_Animation const* animation,
    struct WorldEntityFreeze const* freeze)
{
    return World_EntityDrawnAnimation(animation, freeze);
}

struct WorldNpcOverride const*
GameWorld_GetNpcBodyOverride(
    struct GameWorld const* w,
    struct WorldEntity_NPC const* npc)
{
    return World_NpcBodyCustom(w->root, npc);
}

struct WorldNpcOverride const*
GameWorld_GetNpcHeadOverride(
    struct GameWorld const* w,
    struct WorldEntity_NPC const* npc)
{
    return World_NpcHeadCustom(w->root, npc);
}

/* ---- on a tile. v3's own look only, and would have World to write ---- */

int
GameWorld_CountItemsOnTile(
    struct World const* map,
    int x,
    int z,
    int level,
    int index,
    struct WorldEntity_ObjStack const** out)
{
    return World_ObjStackCountAt((struct World*)map, x, z, level, index, out);
}

struct WorldEntity_Scenery const*
GameWorld_FindLocByTypeOnTile(
    struct World const* map,
    int x,
    int z,
    int level,
    int type)
{
    return World_SceneryFindByLocId((struct World*)map, x, z, level, type);
}

int
GameWorld_FindLocIndex(
    struct World const* map,
    int x,
    int z,
    int level,
    int shape)
{
    return World_SceneryFindAt((struct World*)map, x, z, level, shape);
}
