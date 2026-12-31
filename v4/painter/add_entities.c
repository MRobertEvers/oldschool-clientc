/*
 * What moves, into the grid: v3's worldpaint_register, but that how an entity looks is World's
 * Looks, and not an element of v3's scene. The order is the reference's (Client.ts gameDrawMain):
 * of two on one tile the later is drawn over the earlier.
 */
#include "engine/world_builder/world_paint.h"
#include "painter/painter_internal.h"
#include "painter/world_painter.h"
#include "world/entity_models.h"
#include "world/world.h"

#include <assert.h>
#include <rscache.h>
#include <string.h>

#define EACH(pool, i)                                                                              \
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;                                \
         i = World_EntityPoolNext(pool, i) )

/* ---- how it looks ---- */

/* NULL: nothing is to be seen of it, or not yet. */
static struct EntityModel const*
find_shown_model(
    struct PainterPass const* p,
    int entity,
    enum EntityModelKind of,
    int at,
    int worn)
{
    struct EntityModel* const look =
        entity > 0 ? EntityModels_FindModel(p->entity_models, entity) : NULL;

    if( !look || !look->requested_asset )
        return NULL;
    look->kind = of;
    look->pool_index = at;
    look->spotanim_slot = worn;
    look->view = p->view;
    return look->shown_asset ? look : NULL;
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
add_to_tiles(
    struct PainterPass const* p,
    struct EntityModel const* look,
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
add_between_tiles(
    struct PainterPass const* p,
    struct EntityModel const* look,
    int x,
    int z,
    int level,
    int pad,
    int yaw,
    bool stretches)
{
    struct WorldPaint_Footprint on;

    if( WorldPaint_EntityFootprint(x, z, pad, yaw, stretches, p->world->_scene_size, &on) )
        add_to_tiles(p, look, on.sx, on.sz, level, on.size_x, on.size_z, 0);
}

/* ---- players and npcs ---- */

/* A pile of them on one tile is drawn as one: the first that stands in the middle of it. (On a deck
 * v3 draws them all.) */
static bool
is_hidden_in_stack(
    struct PainterPass const* p,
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
add_actor(
    struct PainterPass const* p,
    struct EntityModel const* look,
    struct WorldEntityFacet_EntitySpotanims const* graphics,
    enum EntityModelKind of,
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
        add_between_tiles(p, look, x, z, level, pad, yaw, stretches);
    /* On his tiles, so that they are drawn over him. */
    for( int i = 0; i < graphics->count; i++ )
    {
        struct WorldEntityFacet_EntitySpotanim const* const it = &graphics->items[i];
        /* It has begun, and has not ended. */
        bool const plays = it->id >= 0 && it->frame >= 0 && p->actors->cycle >= it->last_cycle;
        struct EntityModel const* const graphic =
            plays ? find_shown_model(p, it->element_id, of, at, i) : NULL;

        if( graphic )
            add_between_tiles(p, graphic, x, z, level, pad, yaw, stretches);
    }
}

static void
add_players(
    struct PainterPass const* p,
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
            is_hidden_in_stack(
                p, player->grid_position.x, player->grid_position.z, x, z, 1, is_local) )
            continue;
        player->drawn_scene_cycle = world->scene_cycle; /* his name is shown by it */
        add_actor(
            p,
            find_shown_model(p, player->element_id, ENTITY_MODEL_PLAYER, i, -1),
            &player->spotanims,
            ENTITY_MODEL_PLAYER,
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
add_npcs(
    struct PainterPass const* p,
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
            is_hidden_in_stack(p, npc->grid_position.x, npc->grid_position.z, x, z, size, false) )
            continue;
        add_actor(
            p,
            find_shown_model(p, npc->element_id, ENTITY_MODEL_NPC, i, -1),
            &npc->spotanims,
            ENTITY_MODEL_NPC,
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
add_changed_locs(struct PainterPass const* p)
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
        struct EntityModel const* look;
        int level;

        if( !loc->runtime_spawn || !is_on_map(world, x, z) ||
            !(look = find_shown_model(p, loc->element_id, ENTITY_MODEL_LOC, i, -1)) )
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
            add_to_tiles(
                p,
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
WorldPainter_SetLocPlacement(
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
add_items(struct PainterPass const* p)
{
    struct World const* const world = p->world;
    struct World_EntityPool const* const pool = &world->entities.obj_stack;

    EACH(pool, i)
    {
        struct WorldEntity_ObjStack const* const item = World_EntityPoolGet(pool, i);
        int const x = item->grid_position.x;
        int const z = item->grid_position.z;
        struct EntityModel const* look;

        int const level = item->grid_position.level;

        if( (level != p->level && p->view == 0) || !is_on_map(world, x, z) ||
            !(look = find_shown_model(p, item->element_id, ENTITY_MODEL_ITEM, i, -1)) )
            continue;
        add_to_tiles(
            p,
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
add_projectiles(struct PainterPass const* p)
{
    struct World_EntityPool const* const pool = &p->world->entities.projectile;

    EACH(pool, i)
    {
        struct WorldEntity_Projectile const* const shot = World_EntityPoolGet(pool, i);
        struct EntityModel const* look;

        if( shot->cycle < shot->t1 ||
            (shot->level != p->level && !p->view_settings->projectiles_on_all_levels) ||
            !(look = find_shown_model(p, shot->element_id, ENTITY_MODEL_PROJECTILE, i, -1)) )
            continue;
        add_between_tiles(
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
add_spotanims(struct PainterPass const* p)
{
    struct World const* const world = p->world;
    struct World_EntityPool const* const pool = &world->entities.spotanim;

    EACH(pool, i)
    {
        struct WorldEntity_Spotanim const* const graphic = World_EntityPoolGet(pool, i);
        int const x = (int)graphic->draw_position.x;
        int const z = (int)graphic->draw_position.z;
        struct WorldPaint_Footprint on = { x >> 7, z >> 7, 1, 1 };
        struct EntityModel const* look;

        if( !graphic->active || (graphic->level != p->level && p->view == 0) ||
            !is_on_map(world, on.sx, on.sz) ||
            !(look = find_shown_model(p, graphic->element_id, ENTITY_MODEL_SPOTANIM, i, -1)) )
            continue;
        /* A wide one (an explosion of 7 x 7) stands on all that it covers; over the map's edge, on
         * its tile. */
        if( look->radius > WORLDPAINT_PROJECTILE_PADDING )
            (void)WorldPaint_EntityFootprint(x, z, look->radius, 0, 0, world->_scene_size, &on);
        add_to_tiles(p, look, on.sx, on.sz, graphic->level, on.size_x, on.size_z, 0);
    }
}

static void
add_placed_models(
    struct PainterPass const* p,
    struct WorldPainterArrow const* placed,
    int count)
{
    for( int i = 0; i < count; i++ )
    {
        int const x = placed[i].x >> 7;
        int const z = placed[i].z >> 7;
        struct EntityModel const* look;

        if( is_on_map(p->world, x, z) &&
            (look = find_shown_model(p, placed[i].entity, ENTITY_MODEL_ARROW, i, -1)) )
            add_to_tiles(
                p, look, x, z, World_LocPaintLevel(p->world, x, z, placed[i].level), 1, 1, 0);
    }
}

void
WorldPainter_AddEntities(struct PainterPass const* p)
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
    add_changed_locs(p);
    if( p->view == 0 )
    {
        add_placed_models(p, p->view_settings->arrows, p->view_settings->arrow_count);
        add_placed_models(
            p, p->view_settings->plugin_objects, p->view_settings->plugin_object_count);
    }
    if( p->view_settings->boats )
        WorldPainter_AddBoats(p);
    add_items(p);
    add_players(p, true);
    add_npcs(p, true);
    add_players(p, false);
    add_npcs(p, false);
    if( p->view == 0 )
        add_projectiles(p); /* also from deck to deck */
    add_spotanims(p);
    painter_dynamics_commit(p->grid);
}
