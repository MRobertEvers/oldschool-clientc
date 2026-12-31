/*
 * What moves, into the grid: v3's worldpaint_register, but that how an entity looks is World's
 * Looks, and not an element of v3's scene. The order is the reference's (Client.ts gameDrawMain):
 * of two on one tile the later is drawn over the earlier.
 */
#include "engine/world_builder/world_paint.h"
#include "painter/painter_internal.h"
#include "painter/world_painter.h"
#include "scene/scene.h"
#include "world/looks.h"
#include "world/world.h"

#include <assert.h>
#include <rscache.h>
#include <string.h>

#define EACH(pool, i)                                                                              \
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;                                \
         i = World_EntityPoolNext(pool, i) )

/* ---- how it looks ---- */

/* NULL: nothing is to be seen of it, or not yet. */
static struct WorldLook const*
look_of(
    struct Put const* p,
    int entity,
    enum LookOf of,
    int at,
    int worn)
{
    struct WorldLook* const look = entity > 0 ? Looks_Find(p->looks, entity) : NULL;
    union SceneData const* filled;

    if( !look || !look->wanted )
        return NULL;
    if( look->wanted != look->shown && (filled = Scene_Get(p->scene, look->wanted)) )
        Looks_SetShown(p->looks, look, filled->body.height, filled->body.reach);
    look->of = of;
    look->at = at;
    look->worn = worn;
    look->view = p->view;
    return look->shown ? look : NULL;
}

/* ---- where it stands ---- */

static bool
is_on_map(
    struct World const* world,
    int x,
    int z)
{
    return x >= 0 && z >= 0 && x < world->_scene_size && z < world->_scene_size;
}

static void
put(
    struct Put const* p,
    struct WorldLook const* look,
    int x,
    int z,
    int level,
    int size_x,
    int size_z,
    int flags)
{
    painter_add_normal_scenery_ex(
        p->grid,
        x,
        z,
        level,
        look->number | WORLD_PAINTER_ENTITY,
        size_x,
        size_z,
        look->height,
        (uint8_t)flags);
}

/* Between tiles it stands on all that it touches. One that reaches over the map's edge is not
 * drawn. */
static void
put_fine(
    struct Put const* p,
    struct WorldLook const* look,
    int x,
    int z,
    int level,
    int pad,
    int yaw,
    bool stretches)
{
    struct WorldPaint_Footprint on;

    if( WorldPaint_EntityFootprint(x, z, pad, yaw, stretches, p->world->_scene_size, &on) )
        put(p, look, on.sx, on.sz, level, on.size_x, on.size_z, 0);
}

/* ---- players and npcs ---- */

/* A pile of them on one tile is drawn as one: the first that stands in the middle of it. (On a deck
 * v3 draws them all.) */
static bool
is_under_another(
    struct Put const* p,
    int tile_x,
    int tile_z,
    int x,
    int z,
    int size,
    bool always)
{
    struct World* const world = p->world;
    uint16_t const now = (uint16_t)world->scene_cycle;
    uint16_t* last;

    if( p->view != 0 || size != 1 || (x & 0x7f) != 64 || (z & 0x7f) != 64 )
        return false;
    last = &world->tile_last_occupied_cycle[tile_x + tile_z * world->_scene_size];
    if( *last == now && !always )
        return true;
    *last = now;
    return false;
}

/* `look` NULL: nothing is to be seen but what he wears. */
static void
put_actor(
    struct Put const* p,
    struct WorldLook const* look,
    struct WorldEntityFacet_EntitySpotanims const* graphics,
    enum LookOf of,
    int at,
    int x,
    int z,
    int level,
    int size,
    int yaw,
    bool stretches)
{
    int const pad = WORLDPAINT_MOVER_PADDING + (size - 1) * 64;

    if( look )
        put_fine(p, look, x, z, level, pad, yaw, stretches);
    /* On his tiles, so that they are drawn over him. */
    for( int i = 0; i < graphics->count; i++ )
    {
        struct WorldEntityFacet_EntitySpotanim const* const it = &graphics->items[i];
        /* It has begun, and has not ended. */
        bool const plays = it->id >= 0 && it->frame >= 0 && p->actors->cycle >= it->last_cycle;
        struct WorldLook const* const graphic =
            plays ? look_of(p, it->element_id, of, at, i) : NULL;

        if( graphic )
            put_fine(p, graphic, x, z, level, pad, yaw, stretches);
    }
}

static void
put_players(
    struct Put const* p,
    bool local)
{
    struct World* const world = p->actors;
    struct World_EntityPool const* const pool = &world->entities.player;

    EACH(pool, i)
    {
        struct WorldEntity_Player* const player = World_EntityPoolGet(pool, i);
        bool const is_local = world->local_pid >= 0 && player->server_pid == world->local_pid;
        int const x = (int)player->draw_position.x;
        int const z = (int)player->draw_position.z;

        if( is_local != local || player->hidden || player->view_placement.view_id != p->view ||
            !is_on_map(p->world, player->grid_position.x, player->grid_position.z) ||
            is_under_another(
                p, player->grid_position.x, player->grid_position.z, x, z, 1, is_local) )
            continue;
        player->drawn_scene_cycle = world->scene_cycle; /* his name is shown by it */
        put_actor(
            p,
            look_of(p, player->element_id, LOOK_OF_PLAYER, i, -1),
            &player->spotanims,
            LOOK_OF_PLAYER,
            i,
            x,
            z,
            p->view ? player->grid_position.level : p->level,
            1,
            player->orientation.yaw,
            player->animation.needs_forward_draw_padding);
    }
}

static void
put_npcs(
    struct Put const* p,
    bool on_top)
{
    struct World_EntityPool const* const pool = &p->actors->entities.npc;

    EACH(pool, i)
    {
        struct WorldEntity_NPC const* const npc = World_EntityPoolGet(pool, i);
        int const x = (int)npc->draw_position.x;
        int const z = (int)npc->draw_position.z;
        int const size = npc->size > 0 ? npc->size : 1;

        if( npc->alwaysontop != on_top || npc->multinpc_hidden ||
            npc->view_placement.view_id != p->view ||
            !is_on_map(p->world, npc->grid_position.x, npc->grid_position.z) ||
            is_under_another(p, npc->grid_position.x, npc->grid_position.z, x, z, size, false) )
            continue;
        put_actor(
            p,
            look_of(p, npc->element_id, LOOK_OF_NPC, i, -1),
            &npc->spotanims,
            LOOK_OF_NPC,
            i,
            x,
            z,
            p->view ? p->deck_level : p->level,
            size,
            npc->orientation.yaw,
            npc->animation.needs_forward_draw_padding);
    }
}

/* ---- the others ---- */

/* That are not of the map as it was made. */
static void
put_locs(struct Put const* p)
{
    struct World const* const world = p->world;
    struct World_EntityPool const* const pool = &world->entities.scenery;

    if( world->runtime_spawn_count == 0 )
        return; /* the pool has every loc of the map */
    EACH(pool, i)
    {
        struct WorldEntity_Scenery const* const loc = World_EntityPoolGet(pool, i);
        int const x = loc->grid_position.x;
        int const z = loc->grid_position.z;
        struct WorldLook const* look;
        int level;

        if( !loc->runtime_spawn || !is_on_map(world, x, z) ||
            !(look = look_of(p, loc->element_id, LOOK_OF_LOC, i, -1)) )
            continue;
        level = World_LocPaintLevel(world, x, z, loc->grid_position.level);
        if( loc->painter_wall_ab >= 0 )
            painter_add_wall(
                p->grid,
                x,
                z,
                level,
                look->number | WORLD_PAINTER_ENTITY,
                loc->painter_wall_ab,
                loc->painter_wall_side);
        else if( loc->painter_ground_decor )
            painter_add_ground_decor_dynamic(
                p->grid, x, z, level, look->number | WORLD_PAINTER_ENTITY);
        else
            put(p,
                look,
                x,
                z,
                level,
                loc->size_x > 0 ? loc->size_x : 1,
                loc->size_z > 0 ? loc->size_z : 1,
                0);
    }
}

void
WorldPainter_SetRule(
    struct World* world,
    int at,
    int half)
{
    struct WorldEntity_Scenery* const loc = World_EntityPoolGet(&world->entities.scenery, at);
    int const shape = loc->shape;
    bool const wide =
        shape == RSCACHE_LOC_SHAPE_SCENERY || shape == RSCACHE_LOC_SHAPE_SCENERY_DIAGONAL;

    loc->draw_size_x = (uint8_t)(wide ? loc->size_x : 1);
    loc->draw_size_z = (uint8_t)(wide ? loc->size_z : 1);
    loc->painter_ground_decor = shape == RSCACHE_LOC_SHAPE_FLOOR_DECORATION;
    if( shape <= RSCACHE_LOC_SHAPE_WALL_RECT_CORNER )
    {
        bool const corner = shape == RSCACHE_LOC_SHAPE_WALL_TRI_CORNER ||
                            shape == RSCACHE_LOC_SHAPE_WALL_RECT_CORNER;

        loc->painter_wall_ab = half ? WALL_B : WALL_A;
        loc->painter_wall_side = (corner ? WALL_CORNER_NORTHWEST : WALL_SIDE_WEST)
                                 << ((loc->angle + half) & 3);
    }
}

static void
put_items(struct Put const* p)
{
    struct World const* const world = p->world;
    struct World_EntityPool const* const pool = &world->entities.obj_stack;

    EACH(pool, i)
    {
        struct WorldEntity_ObjStack const* const item = World_EntityPoolGet(pool, i);
        int const x = item->grid_position.x;
        int const z = item->grid_position.z;
        struct WorldLook const* look;

        int const level = item->grid_position.level;

        if( (level != p->level && p->view == 0) || !is_on_map(world, x, z) ||
            !(look = look_of(p, item->element_id, LOOK_OF_ITEM, i, -1)) )
            continue;
        put(p,
            look,
            x,
            z,
            level,
            1,
            1,
            World_ObjRaiseGet(world, x, z, level) > 0 ? PNTR_SCENERY_RAISED : 0);
    }
}

static void
put_projectiles(struct Put const* p)
{
    struct World_EntityPool const* const pool = &p->world->entities.projectile;

    EACH(pool, i)
    {
        struct WorldEntity_Projectile const* const shot = World_EntityPoolGet(pool, i);
        struct WorldLook const* look;

        if( shot->cycle < shot->t1 ||
            (shot->level != p->level && !p->picture->shots_of_all_levels) ||
            !(look = look_of(p, shot->element_id, LOOK_OF_PROJECTILE, i, -1)) )
            continue;
        put_fine(
            p,
            look,
            (int)shot->x,
            (int)shot->z,
            shot->level,
            WORLDPAINT_PROJECTILE_PADDING,
            0,
            false);
    }
}

static void
put_graphics(struct Put const* p)
{
    struct World const* const world = p->world;
    struct World_EntityPool const* const pool = &world->entities.spotanim;

    EACH(pool, i)
    {
        struct WorldEntity_Spotanim const* const graphic = World_EntityPoolGet(pool, i);
        int const x = (int)graphic->draw_position.x;
        int const z = (int)graphic->draw_position.z;
        struct WorldPaint_Footprint on = { x >> 7, z >> 7, 1, 1 };
        struct WorldLook const* look;

        if( !graphic->active || (graphic->level != p->level && p->view == 0) ||
            !is_on_map(world, on.sx, on.sz) ||
            !(look = look_of(p, graphic->element_id, LOOK_OF_GRAPHIC, i, -1)) )
            continue;
        /* A wide one (an explosion of 7 x 7) stands on all that it covers; over the map's edge, on
         * its tile. */
        if( look->reach > WORLDPAINT_PROJECTILE_PADDING )
            (void)WorldPaint_EntityFootprint(x, z, look->reach, 0, 0, world->_scene_size, &on);
        put(p, look, on.sx, on.sz, graphic->level, on.size_x, on.size_z, 0);
    }
}

static void
put_placed(
    struct Put const* p,
    struct WorldPainterArrow const* placed,
    int count)
{
    for( int i = 0; i < count; i++ )
    {
        int const x = placed[i].x >> 7;
        int const z = placed[i].z >> 7;
        struct WorldLook const* look;

        if( is_on_map(p->world, x, z) &&
            (look = look_of(p, placed[i].entity, LOOK_OF_ARROW, i, -1)) )
            put(p, look, x, z, World_LocPaintLevel(p->world, x, z, placed[i].level), 1, 1, 0);
    }
}

void
WorldPainter_PutEntities(struct Put const* p)
{
    struct World* const world = p->world;

    painter_dynamics_begin(p->grid);
    /* The tiles remember its low 16 bits, and 0 is a tile nobody stood on. */
    if( (uint16_t)++world->scene_cycle == 0 )
    {
        size_t const tiles = (size_t)world->_scene_size * (size_t)world->_scene_size;

        memset(
            world->tile_last_occupied_cycle, 0, tiles * sizeof(*world->tile_last_occupied_cycle));
        world->scene_cycle++;
    }
    put_locs(p);
    if( p->view == 0 )
    {
        put_placed(p, p->picture->arrows, p->picture->arrow_count);
        put_placed(p, p->picture->objects, p->picture->object_count);
    }
    if( p->picture->boats )
        WorldPainter_PutBoats(p);
    put_items(p);
    put_players(p, true);
    put_npcs(p, true);
    put_players(p, false);
    put_npcs(p, false);
    if( p->view == 0 )
        put_projectiles(p); /* also from deck to deck */
    put_graphics(p);
    painter_dynamics_commit(p->grid);
}
