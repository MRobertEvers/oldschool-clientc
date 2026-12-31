#include "world/entities.h"

#include "world/game_world.h"

#include <assert.h>

struct World const*
GameWorld_Map(
    struct GameWorld const* w,
    int view)
{
    assert(w);
    assert(view >= 0);
    assert(view < WORLDVIEW_MAX);
    return w->views.views[view].world;
}

struct World const*
GameWorld_BigMap(struct GameWorld const* w)
{
    assert(w);
    return w->root;
}

/* ---- by the server's number ---- */

int
GameWorld_PlaceOfPlayer(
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
GameWorld_PlaceOfNpc(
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
    int const at = GameWorld_PlaceOfPlayer(w, pid);

    return at >= 0 ? GameWorld_GetPlayer(w, at) : NULL;
}

struct WorldEntity_NPC const*
GameWorld_FindNpc(
    struct GameWorld const* w,
    int slot)
{
    int const at = GameWorld_PlaceOfNpc(w, slot);

    return at >= 0 ? GameWorld_GetNpc(w, at) : NULL;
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
GameWorld_PlayerById(
    struct GameWorld const* w,
    int entity)
{
    assert(w);
    return World_PlayerGetByElementId(w->root, entity);
}

struct WorldEntity_NPC const*
GameWorld_NpcById(
    struct GameWorld const* w,
    int entity)
{
    assert(w);
    return World_NpcGetByElementId(w->root, entity, NULL);
}

struct WorldEntity_ObjStack const*
GameWorld_ItemById(
    struct GameWorld const* w,
    int entity,
    int* view)
{
    assert(view);
    for( *view = 0; *view < WORLDVIEW_MAX; ++*view )
    {
        struct World const* const map = GameWorld_Map(w, *view);
        struct WorldEntity_ObjStack const* item;

        for( int at = -1; map && (item = GameWorld_NextItem(map, &at)); )
            if( item->element_id == entity )
                return item;
    }
    return NULL;
}

struct WorldEntity_Scenery const*
GameWorld_LocById(
    struct GameWorld const* w,
    int entity,
    int* view)
{
    assert(view);
    for( *view = 0; *view < WORLDVIEW_MAX; ++*view )
    {
        struct World const* const map = GameWorld_Map(w, *view);
        struct WorldEntity_Scenery const* loc;

        for( int at = -1; map && (loc = GameWorld_NextLoc(map, &at)); )
            if( loc->element_id == entity )
                return loc;
    }
    return NULL;
}

/* ---- by its place, and all of them ---- */

static void const*
next(
    struct World_EntityPool const* pool,
    int* at)
{
    *at = *at < 0 ? World_EntityPoolHead(pool) : World_EntityPoolNext(pool, *at);
    return *at != WORLD_ENTITY_NIL ? World_EntityPoolAt(pool, *at) : NULL;
}

struct WorldEntity_Player const*
GameWorld_GetPlayer(
    struct GameWorld const* w,
    int at)
{
    return World_EntityPoolAt(&w->root->entities.player, at);
}

struct WorldEntity_NPC const*
GameWorld_GetNpc(
    struct GameWorld const* w,
    int at)
{
    return World_EntityPoolAt(&w->root->entities.npc, at);
}

struct WorldEntity_Projectile const*
GameWorld_GetProjectile(
    struct GameWorld const* w,
    int at)
{
    return World_EntityPoolAt(&w->root->entities.projectile, at);
}

struct WorldEntity_ObjStack const*
GameWorld_GetItem(
    struct World const* map,
    int at)
{
    return World_EntityPoolAt(&map->entities.obj_stack, at);
}

struct WorldEntity_Spotanim const*
GameWorld_GetGraphic(
    struct World const* map,
    int at)
{
    return World_EntityPoolAt(&map->entities.spotanim, at);
}

struct WorldEntity_Scenery const*
GameWorld_GetLoc(
    struct World const* map,
    int at)
{
    struct World_EntityPool const* const locs = &map->entities.scenery;

    /* A map may have fewer places than the one before. */
    return at < locs->count && World_EntityPoolIsActive(locs, at) ? World_EntityPoolAt(locs, at)
                                                                  : NULL;
}

void
GameWorld_SetPlayerSize(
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
GameWorld_RenameLoc(
    struct GameWorld* w,
    int view,
    int at,
    int entity,
    int name)
{
    struct World const* const map = GameWorld_Map(w, view);
    struct WorldEntity_Scenery* const loc =
        map ? (struct WorldEntity_Scenery*)GameWorld_GetLoc(map, at) : NULL;

    if( loc && loc->element_id == entity )
        loc->element_id = name;
}

struct WorldEntity_Player const*
GameWorld_NextPlayer(
    struct GameWorld const* w,
    int* at)
{
    return next(&w->root->entities.player, at);
}

struct WorldEntity_NPC const*
GameWorld_NextNpc(
    struct GameWorld const* w,
    int* at)
{
    return next(&w->root->entities.npc, at);
}

struct WorldEntity_Projectile const*
GameWorld_NextProjectile(
    struct GameWorld const* w,
    int* at)
{
    return next(&w->root->entities.projectile, at);
}

struct WorldEntity_Scenery const*
GameWorld_NextLoc(
    struct World const* map,
    int* at)
{
    return next(&map->entities.scenery, at);
}

struct WorldEntity_ObjStack const*
GameWorld_NextItem(
    struct World const* map,
    int* at)
{
    return next(&map->entities.obj_stack, at);
}

struct WorldEntity_Spotanim const*
GameWorld_NextGraphic(
    struct World const* map,
    int* at)
{
    return next(&map->entities.spotanim, at);
}

/* ---- what is said of them ---- */

char const*
GameWorld_PlayerName(
    struct GameWorld const* w,
    struct WorldEntity_Player const* player)
{
    return World_PlayerName(w->root, player);
}

int
GameWorld_Fade(
    struct GameWorld* w,
    struct WorldEntityTransparency const* fade)
{
    return WorldEntityTransparency_Alpha((struct WorldEntityTransparency*)fade, w->root->cycle);
}

char const*
GameWorld_Speech(
    struct GameWorld const* w,
    struct WorldEntityFacet_Chat const* chat)
{
    return World_ChatText(w->root, chat);
}

struct WorldEntityFacet_Animation const*
GameWorld_DrawnAnimation(
    struct WorldEntityFacet_Animation const* animation,
    struct WorldEntityFreeze const* freeze)
{
    return World_EntityDrawnAnimation(animation, freeze);
}

struct WorldNpcOverride const*
GameWorld_NpcBody(
    struct GameWorld const* w,
    struct WorldEntity_NPC const* npc)
{
    return World_NpcBodyCustom(w->root, npc);
}

struct WorldNpcOverride const*
GameWorld_NpcHead(
    struct GameWorld const* w,
    struct WorldEntity_NPC const* npc)
{
    return World_NpcHeadCustom(w->root, npc);
}

/* ---- on a tile. v3's own look only, and would have World to write ---- */

int
GameWorld_ItemsOnTile(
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
GameWorld_LocOfTypeOnTile(
    struct World const* map,
    int x,
    int z,
    int level,
    int type)
{
    return World_SceneryFindByLocId((struct World*)map, x, z, level, type);
}

int
GameWorld_PlaceOfLocAt(
    struct World const* map,
    int x,
    int z,
    int level,
    int shape)
{
    return World_SceneryFindAt((struct World*)map, x, z, level, shape);
}
