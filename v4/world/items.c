#include "world/items.h"

#include "world/entities.h"

#include <assert.h>

/* The map, and the tile in it. */
static struct World*
find_tile(
    struct GameWorld const* w,
    struct GameWorldTile at,
    int* x,
    int* z)
{
    struct World* const map = w->views.views[at.view].world;

    assert(map);
    *x = at.x - map->_base_tile_x;
    *z = at.z - map->_base_tile_z;
    return map;
}

static struct World*
get_map(
    struct GameWorld* w,
    int view)
{
    return (struct World*)GameWorld_GetMap(w, view);
}

int
GameWorld_AddItem(
    struct GameWorld* w,
    struct GameWorldTile at,
    struct GroundItem const* item)
{
    int x;
    int z;
    struct World* const map = find_tile(w, at, &x, &z);
    int place;

    assert(item);
    place = World_ObjStackAdd(
        map,
        GameWorld_NewEntityId(w),
        x,
        z,
        at.level,
        item->obj,
        item->count,
        item->name,
        item->actions);
    World_ObjStackSetOwnership(
        map, place, item->public_at, item->removed_at, item->owner, item->stays_private);
    return place;
}

int
GameWorld_FindItemIndex(
    struct GameWorld const* w,
    struct GameWorldTile at,
    int obj,
    int count)
{
    int x;
    int z;
    struct World* const map = find_tile(w, at, &x, &z);

    return count < 0 ? World_ObjStackFind(map, x, z, at.level, obj)
                     : World_ObjStackFindExact(map, x, z, at.level, obj, count);
}

void
GameWorld_RemoveItem(
    struct GameWorld* w,
    int view,
    int item)
{
    World_ObjStackDel(get_map(w, view), item);
}

void
GameWorld_SetItemCount(
    struct GameWorld* w,
    int view,
    int item,
    int count)
{
    World_ObjStackSetCount(get_map(w, view), item, count);
}

void
GameWorld_SetItemOps(
    struct GameWorld* w,
    int view,
    int item,
    int ops,
    char const* name,
    char const actions[5][32])
{
    World_ObjStackSetEnabledOps(get_map(w, view), item, ops);
    World_ObjStackSetMenu(get_map(w, view), item, name, actions);
}

void
GameWorld_SetItemAppearance(
    struct GameWorld* w,
    int view,
    int item,
    struct WorldEntity_ObjCustomise const* as)
{
    struct WorldEntity_ObjStack* const it =
        World_EntityPoolAt(&get_map(w, view)->entities.obj_stack, item);

    it->customised = as != NULL;
    if( !as )
    {
        it->custom_model = -1;
        it->custom_tint = -1;
        it->custom_recol_mask = 0;
        it->custom_retex_mask = 0;
        return;
    }
    if( as->model > -1 )
        it->custom_model = as->model;
    it->custom_tint = as->tint;
    for( int i = 0; i < as->recol_count; i++ )
        if( as->recol_index[i] >= 0 && as->recol_index[i] < WORLD_OBJSTACK_CUSTOM_SLOTS )
        {
            it->custom_recol[as->recol_index[i]] = (int16_t)as->recol_value[i];
            it->custom_recol_mask |= 1u << as->recol_index[i];
        }
    for( int i = 0; i < as->retex_count; i++ )
        if( as->retex_index[i] >= 0 && as->retex_index[i] < WORLD_OBJSTACK_CUSTOM_SLOTS )
        {
            it->custom_retex[as->retex_index[i]] = (int16_t)as->retex_value[i];
            it->custom_retex_mask |= 1u << as->retex_index[i];
        }
}
