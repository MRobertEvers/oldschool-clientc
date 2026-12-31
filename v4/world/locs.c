/* What packets and varps do to the locs of a map. */
#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"
#include "world/game_world.h"
#include "world/world_internal.h"

#include <assert.h>
#include <rscache.h>
#include <stdio.h>
#include <string.h>

static struct World*
find_view_world(
    struct GameWorld* w,
    int view)
{
    struct World* const world = WorldviewRegistry_Get(&w->views, view)->world;

    assert(GameWorld_HasMap(w, view));
    return world;
}

/* ---- what it blocks ---- */

/* As v3's builder does it (world_collision.u.c), so that what a change takes away is what was
 * there. */
static void
update_collision(
    struct GameWorld* w,
    struct World* world,
    struct RS_LocChange const* at,
    struct ToriRS_Location const* type,
    bool add)
{
    enum CollisionLocAngle const angle = (enum CollisionLocAngle)(at->angle & 3);
    int const far = type->blocks_projectiles ? 1 : 0;
    /* A bridge's locs are on the level above that which is walked. */
    bool const bridge =
        (World_TileFlagGet(world, at->x, at->z, 1) & RSCACHE_FLOFLAG_LINK_BELOW) != 0;
    int const level = bridge ? at->level - 1 : at->level;
    struct CollisionMap* map;

    if( type->blocks_walk == 0 || level < 0 )
        return;
    map = world->collision_maps[level];
    if( at->shape == RSCACHE_LOC_SHAPE_FLOOR_DECORATION )
    {
        if( type->blocks_walk != 1 || (!type->is_interactive && !w->rules.still_decor_blocks) )
            return;
        (add ? collision_map_add_floor : collision_map_del_floor)(map, at->x, at->z);
    }
    else if( at->shape <= RSCACHE_LOC_SHAPE_WALL_RECT_CORNER )
        (add ? collision_map_add_wall
             : collision_map_del_wall)(map, at->x, at->z, at->shape, angle, far);
    else if( at->shape >= RSCACHE_LOC_SHAPE_WALL_DIAGONAL )
        (add ? collision_map_add_loc
             : collision_map_del_loc)(map, at->x, at->z, type->size_x, type->size_z, angle, far);
}

/* ---- its record ---- */

/* The placement's own options, over its type's. */
static void
set_menu_options(
    struct World* world,
    struct WorldEntity_Scenery* loc,
    struct RS_LocChange const* c)
{
    struct WorldEntity_SceneryInfo info = *loc->info;
    char const* text[5];
    bool clickable = false;

    for( int i = 0; i < 5; i++ )
        text[i] = c->ops[i];
    loc->placement_op_mask = (uint8_t)c->op_flags;
    loc->placement_op_overrides =
        WorldEntity_SceneryApplyPlacementOps(&info, (unsigned)c->op_flags, text, &clickable);
    loc->info = World_SceneryInfoIntern(world, &info);
    if( clickable )
        loc->interactive = 1;
}

/* A place for one more. It is taken off v3's list of free ones here, for World_SceneryRegister,
 * which fills the place it is told, does not; and World_EntityPoolAlloc would have every loc of the
 * map listed anew. */
static int
take_pool_slot(struct World_EntityPool* locs)
{
    int const place = locs->free_head;

    if( place == WORLD_ENTITY_NIL )
        return locs->count;
    locs->free_head = locs->nodes[place].next;
    return place;
}

/* Returns its place, and how many halves the loc has. */
static int
add_loc_to_world(
    struct GameWorld* w,
    struct World* world,
    struct RS_LocChange const* c,
    struct ToriRS_Location const* type,
    int* out_halves)
{
    struct World_EntityPool* const locs = &world->entities.scenery;
    int const angle = c->angle & 3;
    bool const turned = angle & 1;
    /* From which sides it can be reached, turned with it. */
    int const sides = type->force_approach & 0xf;
    char actions[5][32];
    struct WorldEntity_Scenery* loc;
    bool wide;
    int slot;

    for( int i = 0; i < 5; i++ )
        snprintf(actions[i], sizeof(actions[i]), "%s", type->actions[i]);
    World_SceneryInfoMemoInvalidate(world, c->loc_id);
    slot = World_SceneryRegister(
        world,
        take_pool_slot(locs),
        GameWorld_NewEntityId(w),
        c->loc_id,
        c->x,
        c->z,
        c->level,
        turned ? type->size_z : type->size_x,
        turned ? type->size_x : type->size_z,
        c->shape,
        angle,
        sides << angle | sides >> (4 - angle),
        type->name,
        actions,
        type->is_interactive);
    loc = World_EntityPoolGet(locs, slot);
    loc->shown_loc_id = type->id;
    /* The tiles that it is drawn over: what stands at a tile's edge, or hangs there, has one. */
    wide = c->shape == RSCACHE_LOC_SHAPE_SCENERY || c->shape == RSCACHE_LOC_SHAPE_SCENERY_DIAGONAL;
    loc->draw_size_x = (uint8_t)(wide ? loc->size_x : 1);
    loc->draw_size_z = (uint8_t)(wide ? loc->size_z : 1);
    loc->runtime_spawn = 1;
    world->runtime_spawn_count++;
    *out_halves = c->shape == RSCACHE_LOC_SHAPE_WALL_TWO_SIDES ||
                          c->shape == RSCACHE_LOC_SHAPE_WALL_DECOR_DIAGONAL_DOUBLE
                      ? 2
                      : 1;
    set_menu_options(world, loc, c);
    return slot;
}

/* ---- those that varps choose ---- */

static void
track_multiloc(
    struct GameWorldView* v,
    struct RS_LocChange const* c,
    bool turns)
{
    int const layer = World_LocShapeToLayer(c->shape);
    int i = 0;

    while( i < v->multiloc_count && (v->multilocs[i].x != c->x || v->multilocs[i].z != c->z ||
                                     v->multilocs[i].level != c->level ||
                                     World_LocShapeToLayer(v->multilocs[i].shape) != layer) )
        i++;
    if( !turns )
    {
        if( i < v->multiloc_count )
            v->multilocs[i] = v->multilocs[--v->multiloc_count];
        return;
    }
    if( i == v->multiloc_count )
    {
        v->multilocs = ToriMem_Realloc(
            ToriMem_Scene(), v->multilocs, (size_t)++v->multiloc_count * sizeof(*v->multilocs));
        assert(v->multilocs);
    }
    v->multilocs[i] = *c;
}

/* ---- a change ---- */

/* A change there says what stands: it is not away any more. */
static void
remove_hidden_loc_at(
    struct GameWorld* w,
    int view,
    struct RS_LocChange const* c)
{
    struct World const* const world = find_view_world(w, view);

    for( int i = w->hidden_loc_count - 1; i >= 0; i-- )
    {
        struct HiddenLoc const* const m = &w->hidden_locs[i];

        if( m->at.view == view && m->at.x == world->_base_tile_x + c->x &&
            m->at.z == world->_base_tile_z + c->z && m->at.level == c->level &&
            World_LocShapeToLayer(m->shape) == World_LocShapeToLayer(c->shape) )
            w->hidden_locs[i] = w->hidden_locs[--w->hidden_loc_count];
    }
}

struct WorldEntity_Scenery const*
GameWorld_FindLoc(
    struct GameWorld* w,
    int view,
    int x,
    int z,
    int level,
    int shape)
{
    struct World* const world = find_view_world(w, view);
    int const slot = World_SceneryFindAt(world, x, z, level, shape);

    return slot >= 0 ? World_EntityPoolGet(&world->entities.scenery, slot) : NULL;
}

void
GameWorld_RecordLocChange(
    struct GameWorld* w,
    int view,
    struct RS_LocChange const* c,
    int until)
{
    struct World* const world = find_view_world(w, view);
    struct WorldEntity_Scenery const* const old =
        GameWorld_FindLoc(w, view, c->x, c->z, c->level, c->shape);

    if( until < 0 )
        remove_hidden_loc_at(w, view, c);
    World_LocChangePushOps(
        world,
        c->level,
        World_LocShapeToLayer(c->shape),
        c->x,
        c->z,
        old ? old->loc_id : -1,
        old ? old->angle : 0,
        old ? old->shape : -1,
        c->loc_id,
        c->angle,
        c->shape,
        world->cycle,
        until,
        c->op_flags,
        c->ops);
}

void
GameWorld_PlaceLoc(
    struct GameWorld* w,
    int view,
    struct RS_LocChange const* c,
    struct ToriRS_Location const* old_type,
    struct ToriRS_Location const* type,
    bool turns,
    int until,
    struct PlacedLoc* out)
{
    struct World* const world = find_view_world(w, view);
    struct WorldEntity_Scenery const* const old =
        GameWorld_FindLoc(w, view, c->x, c->z, c->level, c->shape);
    int halves = 1;
    int slot;

    assert(!old == !old_type);
    assert(out);
    *out = (struct PlacedLoc){ 0 };
    GameWorld_RecordLocChange(w, view, c, until);
    if( old )
    {
        struct RS_LocChange was = *c;

        was.shape = old->shape;
        was.angle = old->angle;
        update_collision(w, world, &was, old_type, false);
    }
    while( (slot = World_SceneryFindAt(world, c->x, c->z, c->level, c->shape)) >= 0 )
    {
        struct WorldEntity_Scenery const* const loc =
            World_EntityPoolGet(&world->entities.scenery, slot);

        assert(out->removed_count < LOCS_ON_A_TILE);
        out->removed[out->removed_count].pool_index = slot;
        out->removed[out->removed_count].entity = loc->element_id;
        out->removed[out->removed_count++].is_original = !loc->runtime_spawn;
        World_SceneryRemove(world, slot);
    }
    if( type )
    {
        while( out->count < halves )
        {
            out->pool_index[out->count] = add_loc_to_world(w, world, c, type, &halves);
            out->count++;
        }
        update_collision(w, world, c, type, true);
    }
    track_multiloc(w->view[view], c, turns);
}

/* ---- a zone as its map ---- */

static void
remove_hidden_locs_in(
    struct GameWorld* w,
    struct GameWorldZone zone,
    bool whole_view)
{
    int count = 0;

    for( int i = 0; i < w->hidden_loc_count; i++ )
    {
        struct HiddenLoc const m = w->hidden_locs[i];

        if( m.at.view != zone.view ||
            (!whole_view && ((m.at.x & ~7) != zone.x || (m.at.z & ~7) != zone.z)) )
            w->hidden_locs[count++] = m;
    }
    w->hidden_loc_count = count;
}

void
GameWorld_ClearHiddenLocs(
    struct GameWorld* w,
    int view)
{
    remove_hidden_locs_in(w, (struct GameWorldZone){ .view = view }, true);
}

int
GameWorld_ListZoneResets(
    struct GameWorld* w,
    struct GameWorldZone zone,
    struct RS_LocChange out[RS_LOC_ZONE_KEYS])
{
    struct World* const world = find_view_world(w, zone.view);
    int const x = zone.x - world->_base_tile_x;
    int const z = zone.z - world->_base_tile_z;
    int levels[8][8];
    int item;

    remove_hidden_locs_in(w, zone, false);
    for( int dx = 0; dx < 8; dx++ )
        for( int dz = 0; dz < 8; dz++ )
        {
            levels[dx][dz] = World_LocCacheLevel(world, x + dx, z + dz, zone.level);
            while( (item = World_ObjStackFind(world, x + dx, z + dz, zone.level, -1)) >= 0 )
                World_ObjStackDel(world, item);
        }
    return RS_LocZone_ResetRecords(world, x, z, levels, true, out);
}

/* ---- away for a time ---- */

void
GameWorld_HideLoc(
    struct GameWorld* w,
    int view,
    int x,
    int z,
    int level,
    int shape,
    int from,
    int until)
{
    struct World const* const world = find_view_world(w, view);

    remove_hidden_loc_at(
        w, view, &(struct RS_LocChange){ .x = x, .z = z, .level = level, .shape = shape });
    if( w->hidden_loc_count == w->hidden_loc_capacity )
    {
        w->hidden_loc_capacity = w->hidden_loc_capacity ? w->hidden_loc_capacity * 2 : 16;
        w->hidden_locs = ToriMem_Realloc(
            ToriMem_Scene(),
            w->hidden_locs,
            (size_t)w->hidden_loc_capacity * sizeof(*w->hidden_locs));
        assert(w->hidden_locs);
    }
    /* A cycle later than said, as in the real client. */
    w->hidden_locs[w->hidden_loc_count++] = (struct HiddenLoc){
        .at = { view, world->_base_tile_x + x, world->_base_tile_z + z, level },
        .shape = shape,
        .hide_at = w->cycle + (uint64_t)from + 1,
        .show_at = w->cycle + (uint64_t)until + 1,
    };
}

/* What stood there before the first change. */
static void
find_original_loc(
    struct World const* world,
    struct RS_LocChange* c)
{
    static char const none[5][32] = { { 0 } };

    for( int i = 0; i < world->loc_change_count; i++ )
    {
        struct World_LocChange const* const r = &world->loc_changes[i];

        if( r->level == c->level && r->x == c->x && r->z == c->z &&
            r->layer == World_LocShapeToLayer(c->shape) )
        {
            RS_LocChange_Fill(
                c,
                c->x,
                c->z,
                c->level,
                r->old_type,
                r->old_shape >= 0 ? r->old_shape : c->shape,
                r->old_angle,
                0x1f,
                none);
            return;
        }
    }
}

bool
GameWorld_TakeDueHiddenLoc(
    struct GameWorld* w,
    int* out_view,
    struct RS_LocChange* out,
    int* out_until)
{
    static char const none[5][32] = { { 0 } };

    for( int i = 0; i < w->hidden_loc_count; i++ )
    {
        struct HiddenLoc* const m = &w->hidden_locs[i];
        struct World const* const world = find_view_world(w, m->at.view);

        if( w->cycle < (m->hidden ? m->show_at : m->hide_at) )
            continue;
        *out_view = m->at.view;
        RS_LocChange_Fill(
            out,
            m->at.x - world->_base_tile_x,
            m->at.z - world->_base_tile_z,
            m->at.level,
            -1,
            m->shape,
            0,
            0x1f,
            none);
        if( !m->hidden )
        {
            m->hidden = true;
            *out_until = (int)(m->show_at - w->cycle);
            return true;
        }
        find_original_loc(world, out);
        *out_until = -1;
        *m = w->hidden_locs[--w->hidden_loc_count];
        return true;
    }
    return false;
}
