#include "world/effects.h"

#include <assert.h>

/* The middle of a tile, in fine units of the map in use. */
static int
tile_center(
    int tile,
    int base)
{
    return (tile - base) * 128 + 64;
}

static bool
is_deck_tile(
    struct GameWorld const* w,
    int x,
    int z)
{
    int deck_x;
    int deck_z;

    return WorldviewRegistry_HomeViewForAbsTile(&w->views, x, z, &deck_x, &deck_z) !=
           WORLDVIEW_ROOT;
}

int
GameWorld_AddGroundGraphic(
    struct GameWorld* w,
    struct GameWorldTile at,
    struct GroundGraphic const* g)
{
    struct World* const map = w->views.views[at.view].world;
    int const x = tile_center(at.x, map->_base_tile_x);
    int const z = tile_center(at.z, map->_base_tile_z);
    struct WorldEntity_Spotanim* it;
    int place;

    assert(g);
    place = World_SpotanimSpawn(
        map,
        GameWorld_NewEntityId(w),
        at.level,
        x,
        z,
        World_HeightAt(map, x, z, at.level) - g->height,
        0,
        g->delay,
        g->length);
    it = World_EntityPoolAt(&map->entities.spotanim, place);
    it->spotanim_id = g->graphic;
    it->active_cycle = g->shown;
    return place;
}

int
GameWorld_AddProjectile(
    struct GameWorld* w,
    struct ProjectilePath const* s)
{
    struct World* const root = w->root;
    int const x = tile_center(s->from_x, root->_base_tile_x);
    int const z = tile_center(s->from_z, root->_base_tile_z);
    int const at = World_ProjectileSpawn(
        root,
        GameWorld_NewEntityId(w),
        s->from_level,
        s->to_level,
        x,
        z,
        tile_center(s->to_x, root->_base_tile_x),
        tile_center(s->to_z, root->_base_tile_z),
        World_HeightAt(root, x, z, s->from_level) - s->from_height,
        s->from_height,
        s->to_height,
        s->start,
        s->end,
        s->peak,
        s->arc,
        s->target,
        s->source);

    ((struct WorldEntity_Projectile*)World_EntityPoolAt(&root->entities.projectile, at))
        ->spotanim_id = s->graphic;
    if( is_deck_tile(w, s->from_x, s->from_z) )
        World_ProjectileSourceAboard(root, at, s->from_x, s->from_z);
    if( is_deck_tile(w, s->to_x, s->to_z) )
        World_ProjectileTargetAboard(root, at, s->to_x, s->to_z);
    return at;
}

int
GameWorld_AddScriptedProjectile(
    struct GameWorld* w,
    struct ProjectilePath const* shot,
    struct ProjectileScripts const* scripts)
{
    int at;

    assert(scripts);
    if( World_ProjectileFindScriptedSlot(w->root, scripts->slot) >= 0 )
        return -1;
    at = GameWorld_AddProjectile(w, shot);
    World_ProjectileMakeScripted(
        w->root,
        at,
        scripts->along,
        scripts->across,
        scripts->up,
        scripts->from_offset_x,
        scripts->from_offset_z,
        scripts->to_offset_x,
        scripts->to_offset_z,
        scripts->slot);
    return at;
}

void
GameWorld_RetargetProjectile(
    struct GameWorld* w,
    int slot,
    struct ProjectilePath const* to,
    int offset_x,
    int offset_z)
{
    struct World* const root = w->root;
    int const at = World_ProjectileFindScriptedSlot(root, slot);

    assert(to);
    if( at < 0 )
        return;
    World_ProjectileScriptedRetarget(
        root,
        at,
        tile_center(to->to_x, root->_base_tile_x),
        tile_center(to->to_z, root->_base_tile_z),
        to->to_level,
        offset_x,
        offset_z,
        to->to_height,
        to->target);
    if( is_deck_tile(w, to->to_x, to->to_z) )
        World_ProjectileRetargetAboard(root, at, to->to_x, to->to_z);
}

void
GameWorld_FreezeProjectile(
    struct GameWorld* w,
    int slot,
    int cycles,
    bool then_gone)
{
    int const at = World_ProjectileFindScriptedSlot(w->root, slot);

    if( at >= 0 )
        World_ProjectileScriptedFreeze(w->root, at, cycles, then_gone);
}

bool
GameWorld_NextScriptedProjectile(
    struct GameWorld* w,
    int* index,
    struct World_ProjectileCurves* out)
{
    *index = World_ProjectileCurvesNext(w->root, 1, *index < 0 ? WORLD_ENTITY_NIL : *index, out);
    return *index != WORLD_ENTITY_NIL;
}

void
GameWorld_SetProjectileCurves(
    struct GameWorld* w,
    int index,
    struct World_ProjectileCurves const* path)
{
    World_ProjectileCurvesGive(w->root, index, path);
}

void
GameWorld_SetLocAreaSound(
    struct GameWorld* w,
    int x,
    int z,
    int level,
    struct World_AreaSound const* sound)
{
    (void)World_RemoveAreaSoundAt(w->root, x, z, level);
    if( sound )
        World_AddAreaSound(w->root, sound);
}
