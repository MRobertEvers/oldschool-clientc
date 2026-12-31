/*
 * A World's painter and its per-cycle dynamic registration. See world_paint.h.
 *
 * Moved here from world/world_cycle.c: the World names its scene elements and
 * holds where every entity is; this is what turns that into painter tiles.
 */
#include "telemetry/telemetry.h"
#include "engine/world_builder/world_paint.h"

#include "features/features.h"
#include "mem/torirs_mem.h"
#include "painters/painters.h"
#include "toridraw_scene.h"
#include "world/world.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct WorldPaint*
WorldPaint_New(
    struct World* world,
    struct ToriDraw_Scene* scene)
{
    struct WorldPaint* paint;

    assert(world);
    paint = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*paint));
    assert(paint);
    paint->world = world;
    paint->scene = scene;
    return paint;
}

void
WorldPaint_Free(struct WorldPaint* paint)
{
    if( !paint )
        return;
    if( paint->cullmap )
        painters_cullmap_free(paint->cullmap);
    if( paint->painter )
        painter_free(paint->painter);
    ToriMem_Free(ToriMem_Scene(), paint);
}

void
WorldPaint_Drop(struct WorldPaint* paint)
{
    assert(paint);
    if( paint->cullmap )
    {
        painters_cullmap_free(paint->cullmap);
        paint->cullmap = NULL;
    }
    if( paint->painter )
    {
        painter_free(paint->painter);
        paint->painter = NULL;
    }
}

void
WorldPaint_Reset(struct WorldPaint* paint)
{
    int scene_size;

    assert(paint);
    assert(paint->world);
    scene_size = paint->world->_scene_size;
    assert(scene_size > 0);
    WorldPaint_Drop(paint);
    /* The bucket drain is the frame's painter. The reference cascade's
     * scratch (PAINTER_NEW_CTX_WORLD3D, 12 B a tile) is made by
     * painter_paint_world3d the first time something asks for it
     * (TORIRS_PAINTER_W3D, the ALT pair), never for a client that does not. */
    paint->painter = painter_new(
        scene_size,
        scene_size,
        WORLD_MAP_TERRAIN_LEVELS,
        PAINTER_NEW_CTX_BUCKET);
    assert(paint->painter);
    /* World_ResetScene* made this scene's planes first (every caller resets
     * the world, then the paint): the painter reads its terrain ids and
     * heights in place. */
    assert(paint->world->terrain_element);
    assert(paint->world->heightmap);
    painter_bind_terrain(
        paint->painter,
        paint->world->terrain_element,
        paint->world->heightmap->heights,
        paint->world->heightmap->size_x,
        paint->world->heightmap->size_z);
    /* Default nocull; the client installs a per-frame analytic span cull once
     * the world viewport is known (app_update_painter_cull). TORIRS_PAINTER_NOCULL=1
     * keeps this stub; TORIRS_PAINTER_CULL=baked restores the CPU-baked table. */
    paint->cullmap = painters_cullmap_new_nocull();
    assert(paint->cullmap);
    painter_set_cullmap(paint->painter, paint->cullmap);
}

void
WorldPaint_SwapScene(
    struct WorldPaint* live,
    struct WorldPaint* staged)
{
    struct Painter* painter;
    struct PaintersCullMap* cullmap;

    assert(live);
    assert(staged);
    assert(live != staged);
    assert(live->scene == staged->scene);
    /* The painter carries its cull map and occluders, so the two go together. */
    painter = live->painter;
    cullmap = live->cullmap;
    live->painter = staged->painter;
    live->cullmap = staged->cullmap;
    staged->painter = painter;
    staged->cullmap = cullmap;
}

/* A mover draws between tiles, so it registers over the tile span its
 * padded fine position covers rather than a single grid cell (Client-TS
 * World.addDynamic: (x±padding)>>7; padding 60 for size-1 movers,
 * 60+(size-1)*64 for larger NPCs).
 *
 * The reference World.setSprite rejects the whole sprite when any tile of the
 * padded span is out of [0,scene_size): a large entity straddling the scene
 * edge simply is not drawn. We do the same (return false) instead of clamping
 * the span — clamping can leave sx == scene_size (a size-2 NPC on the last
 * in-scene tile centres its draw position past the edge, so x0 rounds up to
 * scene_size while x1 clamps below it), and that out-of-bounds sx later trips
 * the painter's tile lookup assert on reset/paint. */
bool
WorldPaint_EntityFootprint(
    int pos_x,
    int pos_z,
    int draw_padding,
    int yaw,
    int forward_padding,
    int scene_size,
    struct WorldPaint_Footprint* out)
{
    int x0 = pos_x - draw_padding;
    int z0 = pos_z - draw_padding;
    int x1 = pos_x + draw_padding;
    int z1 = pos_z + draw_padding;

    /* Extend the fine-position span one tile forward along yaw before the
     * >>7 to tiles (reference World.addDynamic forwardPadding). Each axis edge
     * moves out when yaw points into that half-turn, so a diagonal facing
     * grows both a +x/-x and a +z/-z edge. */
    if( forward_padding )
    {
        if( yaw > 640 && yaw < 1408 )
            z1 += 128;
        if( yaw > 1152 && yaw < 1920 )
            x1 += 128;
        if( yaw > 1664 || yaw < 384 )
            z0 -= 128;
        if( yaw > 128 && yaw < 896 )
            x0 -= 128;
    }

    x0 /= 128;
    z0 /= 128;
    x1 /= 128;
    z1 /= 128;

    if( x0 < 0 || z0 < 0 || x1 >= scene_size || z1 >= scene_size )
        return false;

    out->sx = x0;
    out->sz = z0;
    out->size_x = x1 - x0 + 1;
    out->size_z = z1 - z0 + 1;
    return true;
}

/* One-entity-per-tile dedup (reference Client.tileLastOccupiedCycle).
 *
 * A stationary size-1 entity sits exactly tile-centred: fine draw coord ==
 * tile*128 + 64, i.e. (draw & 0x7f) == 64 on both axes. The reference records
 * the first such entity to claim a tile in a frame and skips every later one,
 * so a pile of players/NPCs on one square renders as a single model instead of
 * z-fighting. Movers (between tiles) and larger NPCs are never deduped — they
 * always draw. `force` is set for the local player, which the reference never
 * skips (its `i != -1` guard); it still claims the tile so others stacked on it
 * are hidden. Returns true when the caller should skip registering the entity. */
static bool
world_dyn_tile_claim(
    struct World* world, int grid_x, int grid_z, int draw_x, int draw_z, int size, bool force)
{
    if( size != 1 || (draw_x & 0x7f) != 64 || (draw_z & 0x7f) != 64 )
        return false; /* mover / multi-tile: exempt from the dedup entirely */

    int idx = grid_x + grid_z * world->_scene_size;
    uint16_t const stamp = (uint16_t)world->scene_cycle;
    if( !force && world->tile_last_occupied_cycle[idx] == stamp )
        return true;

    world->tile_last_occupied_cycle[idx] = stamp;
    return false;
}

/* Local player's map plane (reference Client.minusedlevel). Movers have no
 * independent plane on the wire — gameDrawMain always addDynamic(minusedlevel). */
static int
world_local_level(struct WorldPaint* paint)
{
    struct World* world = paint->world;

    /* The hook answers the MAP plane when a rider's own grid level is a deck
     * plane — reference minusedlevel is the plane of the map the client
     * holds, and aboard that is the hull's root plane. Without it a level-0
     * projectile is unlinked against the rider's plane-1 and never draws. */
    if( paint->local_plane_fn )
        return paint->local_plane_fn(paint->local_plane_userdata);
    if( world->local_pid < 0 )
        return 0;
    struct World_EntityPool* pool = &world->entities.player;
    for( int pi = World_EntityPoolHead(pool); pi != WORLD_ENTITY_NIL;
         pi = World_EntityPoolNext(pool, pi) )
    {
        struct WorldEntity_Player* player = World_EntityPoolGet(pool, pi);
        if( player && player->server_pid == world->local_pid )
            return player->grid_position.level;
    }
    return 0;
}

/* Register one player/NPC element with the painter over its padded footprint
 * (mover span, reference World.addDynamic). */
static void
world_dyn_register_mover(
    struct WorldPaint* paint,
    int element_id,
    int grid_level,
    int draw_x,
    int draw_z,
    int padding,
    int yaw,
    int forward_padding)
{
    struct WorldPaint_Footprint footprint;
    /* TORIRS_MOVER_FOOTPRINT_DEBUG=1: the span the entity's SIZE claims beside
     * the reach its MODEL actually has. A span short of its model is invisible
     * except as an intermittent floor-over-npc seam, and a screenshot cannot
     * say which of the two numbers is the wrong one -- so the first question a
     * report of one gets asked is answered here rather than guessed at.
     * `radius` is the cylinder's CORNER diagonal and over-states a square model
     * by 41%; `reach` is the axis-aligned pair. Read once. */
    static int footprint_debug = -1;

    if( footprint_debug < 0 )
        footprint_debug = ToriTelemetry_DebugEnv("TORIRS_MOVER_FOOTPRINT_DEBUG") != NULL;

    if( !WorldPaint_EntityFootprint(
            draw_x, draw_z, padding, yaw, forward_padding, paint->world->_scene_size, &footprint) )
        return; /* padded span pokes off the scene edge: reference draws nothing */
    if( footprint_debug )
    {
        int reach_x = 0;
        int reach_z = 0;

        if( paint->scene )
            ToriDraw_SceneElementModelReachXZ(paint->scene, element_id, &reach_x, &reach_z);
        fprintf(
            stderr,
            "mover footprint: el=%d at %d,%d pad=%d radius=%d reach=%d,%d span=%d,%d+%dx%d\n",
            element_id,
            draw_x,
            draw_z,
            padding,
            paint->scene ? ToriDraw_SceneElementModelRadius(paint->scene, element_id) : 0,
            reach_x,
            reach_z,
            footprint.sx,
            footprint.sz,
            footprint.size_x,
            footprint.size_z);
    }
    painter_add_normal_scenery(
        paint->painter,
        footprint.sx,
        footprint.sz,
        grid_level,
        element_id,
        footprint.size_x,
        footprint.size_z,
        (paint->scene ? ToriDraw_SceneElementOcclusionHeight(paint->scene, element_id) : 0));
}

/* Register every player in the pool except the local one (registered first by
 * the caller). `only_local` flips the sense: register just the local player.
 * `local_level` is reference minusedlevel — all movers stamp onto that plane. */
static void
world_dyn_register_players(struct WorldPaint* paint, bool only_local, int local_level)
{
    struct World* world = paint->world;
    struct World_EntityPool* pool = &world->entities.player;
    for( int pi = World_EntityPoolHead(pool); pi != WORLD_ENTITY_NIL;
         pi = World_EntityPoolNext(pool, pi) )
    {
        struct WorldEntity_Player* player = World_EntityPoolGet(pool, pi);
        if( !player || player->element_id < 0 )
            continue;
        /* The appearance's hidden flag (deob class60.field551): the player is
         * not put in the scene at all, the local player included
         * (Statics.method10053 returns before its tile claim), so it claims
         * no tile either. */
        if( player->hidden )
            continue;
        bool is_local = world->local_pid >= 0 && player->server_pid == world->local_pid;
        if( is_local != only_local )
            continue;
        /* Aboard a boat (SAILING_PLAN C5.1): this world owns the record, but
         * the view under their feet draws them. That view's own registration
         * pass picks them up through the foreign_actor_register_fn, at
         * deck-local coordinates the descent transform carries back here. */
        if( player->view_placement.view_id != 0 )
            continue;
        int grid_x = player->grid_position.x;
        int grid_z = player->grid_position.z;
        if( grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
            grid_z >= world->_scene_size )
            continue;
        if( world_dyn_tile_claim(
                world,
                grid_x,
                grid_z,
                (int)player->draw_position.x,
                (int)player->draw_position.z,
                1,
                is_local) )
            continue;
        /* deob field1463 = the cycle, between the tile claim and the scene
         * add: what an overhead name asks ("was it put in the scene"). */
        player->drawn_scene_cycle = world->scene_cycle;
        world_dyn_register_mover(
            paint,
            player->element_id,
            local_level,
            (int)player->draw_position.x,
            (int)player->draw_position.z,
            WORLDPAINT_MOVER_PADDING,
            player->orientation.yaw,
            player->animation.needs_forward_draw_padding);
        WorldPaint_RegisterActorSpotanims(
            paint,
            &player->spotanims,
            local_level,
            (int)player->draw_position.x,
            (int)player->draw_position.z,
            WORLDPAINT_MOVER_PADDING,
            player->orientation.yaw,
            player->animation.needs_forward_draw_padding);
    }
}

/* Register NPCs of one draw tier: `alwaysontop` NPCs first (added ahead of
 * other players in the reference), then the rest. */
static void
world_dyn_register_npcs(struct WorldPaint* paint, bool alwaysontop, int local_level)
{
    struct World* world = paint->world;
    struct World_EntityPool* pool = &world->entities.npc;
    for( int ni = World_EntityPoolHead(pool); ni != WORLD_ENTITY_NIL;
         ni = World_EntityPoolNext(pool, ni) )
    {
        struct WorldEntity_NPC* npc = World_EntityPoolGet(pool, ni);
        if( !npc || npc->multinpc_hidden || npc->element_id < 0 )
            continue;
        if( npc->alwaysontop != alwaysontop )
            continue;
        /* @see the same skip in world_dyn_register_players. */
        if( npc->view_placement.view_id != 0 )
            continue;
        int size = npc->size > 0 ? npc->size : 1;
        int grid_x = npc->grid_position.x;
        int grid_z = npc->grid_position.z;
        if( grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
            grid_z >= world->_scene_size )
            continue;
        if( world_dyn_tile_claim(
                world,
                grid_x,
                grid_z,
                (int)npc->draw_position.x,
                (int)npc->draw_position.z,
                size,
                false) )
            continue;
        world_dyn_register_mover(
            paint,
            npc->element_id,
            local_level,
            (int)npc->draw_position.x,
            (int)npc->draw_position.z,
            WORLDPAINT_MOVER_PADDING + (size - 1) * 64,
            npc->orientation.yaw,
            npc->animation.needs_forward_draw_padding);
        WorldPaint_RegisterActorSpotanims(
            paint,
            &npc->spotanims,
            local_level,
            (int)npc->draw_position.x,
            (int)npc->draw_position.z,
            WORLDPAINT_MOVER_PADDING + (size - 1) * 64,
            npc->orientation.yaw,
            npc->animation.needs_forward_draw_padding);
    }
}

/* Dynamic entities re-register with the painter every cycle on top of the
 * static terrain/scenery set; without this pass they never produce
 * PNTR_CMD_ELEMENT commands and never draw (v1 world_cycle).
 *
 * Registration order = reference gameDrawMain (Client.ts:4409): ground objects
 * (part of the static tile in the reference, so behind everything dynamic),
 * then self, alwaysontop NPCs, other players, normal NPCs, projectiles,
 * spotanims. Same-tile ties draw in insertion order (painter walks
 * scenery_head->next), so earlier tiers sit behind later ones; combined with
 * the tile-claim dedup this reproduces which single entity wins a stacked
 * tile. */
static void
worldpaint_register(struct WorldPaint* paint)
{
    struct World* world = paint->world;
    struct World_EntityPool* pool;
    int local_level = world_local_level(paint);

    /* The registrations below are journaled: painter_dynamics_commit at the
     * end tears down and rebuilds only when this cycle's list differs from the
     * last one (TORIRS_PAINTER_DYN_SKIP), else the tiles keep what they hold. */
    painter_dynamics_begin(paint->painter);
    world->scene_cycle++;
    /* The tile stamps are the counter's low 16 bits. When those wrap, every
     * stamp is cleared and 0 skipped, so a stamp from 65,536 passes ago never
     * reads as this pass's claim (the clear is one 21 KB memset every ~18
     * minutes at 60 passes a second). */
    if( (uint16_t)world->scene_cycle == 0 )
    {
        memset(
            world->tile_last_occupied_cycle,
            0,
            (size_t)world->_scene_size * (size_t)world->_scene_size * sizeof(uint16_t));
        world->scene_cycle++;
    }

    /* Runtime-spawned locs (zone LOC_ADD_CHANGE, e.g. an open door). The painter
     * static set is baked at build time, so these live in the scenery pool but
     * must be re-registered every cycle. Registered before the dynamics below so
     * they draw with the scenery (behind players/NPCs), matching a normal loc. */
    pool = &world->entities.scenery;
    /* The pool holds every static loc of the scene as well; walking it to
     * find the runtime spawns is paid only while there are any. @see
     * World::runtime_spawn_count. */
    for( int si = world->runtime_spawn_count > 0 ? World_EntityPoolHead(pool) : WORLD_ENTITY_NIL;
         si != WORLD_ENTITY_NIL;
         si = World_EntityPoolNext(pool, si) )
    {
        struct WorldEntity_Scenery* sc = World_EntityPoolGet(pool, si);
        if( !sc || !sc->runtime_spawn || sc->element_id < 0 )
            continue;
        int grid_x = sc->grid_position.x;
        int grid_z = sc->grid_position.z;
        int paint_level;
        if( grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
            grid_z >= world->_scene_size )
            continue;
        /* The scenery pool holds cache levels; the painter wants the level the
         * build's bridge push-down parked that tile on, which is the one the
         * static locs beside this one ended up in. */
        paint_level = World_LocPaintLevel(world, grid_x, grid_z, sc->grid_position.level);
        /* Wall locs re-register with their recorded wallside so the painter
         * orders them like a built wall (drawn on the correct side of the
         * tile); the removal path released the tile slot and reset_to_static
         * frees dynamic wall slots each frame, so the exclusive-slot claim is
         * safe. Everything else draws as normal scenery. */
        if( sc->painter_wall_ab >= 0 )
            painter_add_wall(
                paint->painter, grid_x, grid_z, paint_level, sc->element_id,
                sc->painter_wall_ab, sc->painter_wall_side);
        /* Ground decor (shape 22) belongs in the tile's exclusive decor slot,
         * not in its scenery chain. The slot is emitted in the tile's BASE
         * step, ahead of every scenery element whose footprint covers the
         * tile — which is the whole difference for a puddle spawned under a
         * 5x5 boss: as scenery it sorted against him and won on any tile
         * nearer the camera than his anchor. */
        else if( sc->painter_ground_decor )
            painter_add_ground_decor_dynamic(
                paint->painter, grid_x, grid_z, paint_level, sc->element_id);
        else
            painter_add_normal_scenery(
                paint->painter,
                grid_x,
                grid_z,
                paint_level,
                sc->element_id,
                sc->size_x > 0 ? sc->size_x : 1,
                sc->size_z > 0 ? sc->size_z : 1,
                (paint->scene ? ToriDraw_SceneElementOcclusionHeight(paint->scene, sc->element_id) : 0));
    }

    if( paint->suppress_dynamic_population )
    {
        painter_dynamics_commit(paint->painter);
        return;
    }

    /* World entities (boats) go in with the runtime-spawn locs: the reference
     * inserts each one as a temporary radius-60 GameObject in the parent scene,
     * so it is a loc for ordering purposes and must land in the loc tier, ahead
     * of ground items and actors. */
    if( paint->world_entity_register_fn )
        paint->world_entity_register_fn(paint->world_entity_register_userdata, paint);

    /* Ground items render below entities (reference tile.groundObject draws in
     * the tile's base step, before any dynamic sprite). Only the local plane —
     * reference keeps objStacks[minusedlevel] only. Registered first so
     * insertion-order ties keep them behind stacked players/NPCs. */
    pool = &world->entities.obj_stack;
    for( int oi = World_EntityPoolHead(pool); oi != WORLD_ENTITY_NIL;
         oi = World_EntityPoolNext(pool, oi) )
    {
        struct WorldEntity_ObjStack* stack = World_EntityPoolGet(pool, oi);
        if( !stack || stack->element_id < 0 )
            continue;
        /* A DECK world (its actors are borrowed from the carrier: the only
         * worlds with a foreign-actor hook) has no minusedlevel of its own —
         * world_local_level answers 0 there, while a drop lands on the plane
         * the rider walks, the deck's config plane (1 on the Pandemonium).
         * The deck painter draws every plane (level mask 0xF, like its locs
         * and its borrowed actors, each at their own plane), so its ground
         * items register at their own plane too. Filtering them against 0
         * made every deck drop invisible and so unpickable (seam18 C). */
        int obj_level = paint->foreign_actor_register_fn ? stack->grid_position.level
                                                          : local_level;
        if( stack->grid_position.level != obj_level )
            continue;
        int grid_x = stack->grid_position.x;
        int grid_z = stack->grid_position.z;
        if( grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
            grid_z >= world->_scene_size )
            continue;
        painter_add_normal_scenery_ex(
            paint->painter,
            grid_x,
            grid_z,
            obj_level,
            stack->element_id,
            1,
            1,
            (paint->scene ? ToriDraw_SceneElementOcclusionHeight(paint->scene, stack->element_id) : 0),
            World_ObjRaiseGet(world, grid_x, grid_z, obj_level) > 0 ? (uint8_t)PNTR_SCENERY_RAISED
                                                                   : 0);
    }

    world_dyn_register_players(paint, /*only_local=*/true, local_level);
    world_dyn_register_npcs(paint, /*alwaysontop=*/true, local_level);
    world_dyn_register_players(paint, /*only_local=*/false, local_level);
    world_dyn_register_npcs(paint, /*alwaysontop=*/false, local_level);

    /* Actors standing on THIS world that another world owns the records for —
     * i.e. this world is a boat deck and someone has boarded it. Last of the
     * actor tier and ahead of projectiles, so a deck player sorts against deck
     * locs and deck graphics exactly as a mainland player sorts on land. */
    if( paint->foreign_actor_register_fn )
        paint->foreign_actor_register_fn(paint->foreign_actor_register_userdata, paint);

    pool = &world->entities.projectile;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Projectile* p = World_EntityPoolGet(pool, i);
        /* TORIRS_PROJ_DEBUG=1: narrate the paint gate — the difference between
         * "no projectile exists" and "one exists and is being culled" is
         * invisible on screen and has burned a session each way. */
        {
            static int proj_debug = -1;

            if( proj_debug < 0 )
                proj_debug = ToriTelemetry_DebugEnv("TORIRS_PROJ_DEBUG") != NULL;
            if( proj_debug && p && p->element_id >= 0 )
                fprintf(stderr,
                        "proj paint: el=%d cycle=%d t1=%d t2=%d level=%d local=%d at %d,%d "
                        "y=%d\n",
                        p->element_id, p->cycle, p->t1, p->t2, p->level, local_level,
                        (int)p->x >> 7, (int)p->z >> 7, (int)p->y);
        }
        if( !p || p->element_id < 0 || p->cycle < p->t1 )
            continue;
        /* rev 239 adds every projectile, on its own plane (Statics.method4319,
         * field374): a shot fired from a deck flies on the deck's plane, over a
         * sea whose player stands on another. The classic addProjectiles unlinks
         * one whose level is not minusedlevel. */
        int const proj_level =
            World_ProjectileModel(world) == TORIRS_PROJECTILE_MODEL_REV239 ? p->level : local_level;
        if( p->level != proj_level )
            continue;
        struct WorldPaint_Footprint footprint;
        if( !WorldPaint_EntityFootprint(
                (int)p->x,
                (int)p->z,
                WORLDPAINT_PROJECTILE_PADDING,
                /*yaw=*/0,
                /*forward_padding=*/0, /* reference addDynamic passes false for projectiles */
                world->_scene_size,
                &footprint) )
            continue; /* off-edge padded span: reference draws nothing */
        painter_add_normal_scenery(
            paint->painter,
            footprint.sx,
            footprint.sz,
            proj_level,
            p->element_id,
            footprint.size_x,
            footprint.size_z,
            (paint->scene ? ToriDraw_SceneElementOcclusionHeight(paint->scene, p->element_id) : 0));
    }

    pool = &world->entities.spotanim;
    for( int si = World_EntityPoolHead(pool); si != WORLD_ENTITY_NIL;
         si = World_EntityPoolNext(pool, si) )
    {
        struct WorldEntity_Spotanim* s = World_EntityPoolGet(pool, si);
        if( !s || s->element_id < 0 || !s->active )
            continue;
        /* Reference addMapAnim: unlink when level !== minusedlevel. A deck has
         * none (as for its ground items above): its graphics draw at their own
         * plane, which World_CycleDeckGraphics keeps to the view's. */
        int const spot_level = paint->foreign_actor_register_fn ? s->level : local_level;
        if( s->level != spot_level )
            continue;
        int grid_x = (int)(s->draw_position.x >> 7);
        int grid_z = (int)(s->draw_position.z >> 7);
        if( grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
            grid_z >= world->_scene_size )
            continue;
        {
            /*
             * The graphic's SPAN is its model's reach, not one tile.
             *
             * The reference adds a map anim with addDynamic's 60-unit pad,
             * which is one tile for a tile-centred graphic -- right for a
             * splash, and wrong for anything wider: the Great Olm's crystal
             * bomb explodes over a 7x7, and registered on its own tile it was
             * drawn before every nearer tile, whose ground and scenery then
             * painted over the half of the explosion that reached across
             * them. A graphic whose posed model reaches past the pad gets a
             * footprint over the tiles it actually covers, so the painter
             * draws it after them. The cylinder test first: the vertex walk
             * is only paid for a graphic that is wide at all.
             */
            int sx = grid_x;
            int sz = grid_z;
            int size_x = 1;
            int size_z = 1;
            int const radius =
                paint->scene ? ToriDraw_SceneElementModelRadius(paint->scene, s->element_id) : 0;

            if( radius > WORLDPAINT_PROJECTILE_PADDING )
            {
                struct WorldPaint_Footprint footprint;
                int reach_x = 0;
                int reach_z = 0;
                int pad;

                ToriDraw_SceneElementModelReachXZ(paint->scene, s->element_id, &reach_x, &reach_z);
                pad = reach_x > reach_z ? reach_x : reach_z;
                if( pad < WORLDPAINT_PROJECTILE_PADDING )
                    pad = WORLDPAINT_PROJECTILE_PADDING;
                if( WorldPaint_EntityFootprint(
                        (int)s->draw_position.x,
                        (int)s->draw_position.z,
                        pad,
                        /*yaw=*/0,
                        /*forward_padding=*/0,
                        world->_scene_size,
                        &footprint) )
                {
                    sx = footprint.sx;
                    sz = footprint.sz;
                    size_x = footprint.size_x;
                    size_z = footprint.size_z;
                }
            }
            painter_add_normal_scenery(
                paint->painter,
                sx,
                sz,
                spot_level,
                s->element_id,
                size_x,
                size_z,
                (paint->scene ? ToriDraw_SceneElementOcclusionHeight(paint->scene, s->element_id)
                              : 0));
        }
    }

    /* Plugin-owned objects, last, so a plugin's marker sits in front of a
     * graphic sharing its tile rather than behind one -- the same reason
     * spotanims are registered after projectiles. They are ordinary scenery to
     * the painter, which is the whole point of putting them here instead of on
     * the overlay: they sort against the world and are hidden by what stands
     * in front of them.
     *
     * Level-gated like every other dynamic: the reference draws nothing from a
     * plane the camera is not on. */
    pool = &world->entities.plugin_object;
    for( int pi = World_EntityPoolHead(pool); pi != WORLD_ENTITY_NIL;
         pi = World_EntityPoolNext(pool, pi) )
    {
        struct WorldEntity_PluginObject* obj = World_EntityPoolGet(pool, pi);
        if( !obj || obj->element_id < 0 || !obj->active || obj->level != local_level )
            continue;
        int grid_x = (int)(obj->draw_position.x >> 7);
        int grid_z = (int)(obj->draw_position.z >> 7);
        if( grid_x < 0 || grid_z < 0 || grid_x >= world->_scene_size ||
            grid_z >= world->_scene_size )
            continue;
        painter_add_normal_scenery(
            paint->painter,
            grid_x,
            grid_z,
            local_level,
            obj->element_id,
            obj->size_x > 0 ? obj->size_x : 1,
            obj->size_z > 0 ? obj->size_z : 1,
            (paint->scene ? ToriDraw_SceneElementOcclusionHeight(paint->scene, obj->element_id)
                          : 0));
    }

    painter_dynamics_commit(paint->painter);
}

void
WorldPaint_RegisterDynamics(struct WorldPaint* paint)
{
    assert(paint);
    /* A world whose scene has not landed has no painter grid to register
     * against. */
    if( !paint->world->load_complete )
        return;
    assert(paint->painter);
    worldpaint_register(paint);
}

void
WorldPaint_RegisterActorSpotanims(
    struct WorldPaint* paint,
    struct WorldEntityFacet_EntitySpotanims const* spotanims,
    int level,
    int x,
    int z,
    int padding,
    int yaw,
    int forward_padding)
{
    assert(paint);
    assert(spotanims);
    for( int i = 0; i < spotanims->count; i++ )
        if( spotanims->items[i].element_id >= 0 )
            world_dyn_register_mover(
                paint, spotanims->items[i].element_id, level, x, z, padding, yaw, forward_padding);
}

void
WorldPaint_RegisterForeignActor(
    struct WorldPaint* paint,
    int element_id,
    int level,
    int deck_x,
    int deck_z,
    int padding,
    int yaw,
    int forward_padding)
{
    assert(paint);
    assert(element_id >= 0);
    world_dyn_register_mover(
        paint, element_id, level, deck_x, deck_z, padding, yaw, forward_padding);
}
