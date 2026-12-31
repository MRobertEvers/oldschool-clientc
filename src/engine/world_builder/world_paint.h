#ifndef ENGINE_WORLD_BUILDER_WORLD_PAINT_H
#define ENGINE_WORLD_BUILDER_WORLD_PAINT_H

/*
 * A World's painter, and the per-cycle pass that puts its dynamic population
 * into it.
 *
 * The World is simulation state and names its scene elements by id; it knows
 * nothing about painters. This is the other side: it owns the painter a
 * World's scene is ordered with (and the cull map installed on it), is reset
 * with each new scene, and once a cycle registers every entity the World holds
 * -- runtime locs, ground items, actors, projectiles, graphics, plugin objects
 * -- over the tiles its element covers. The WorldBuilder that builds a World
 * owns that World's WorldPaint and fills its static set; the App paints it.
 */

#include <stdbool.h>

struct WorldEntityFacet_EntitySpotanims;
struct World;
struct WorldPaint;
struct Painter;
struct PaintersCullMap;
struct ToriDraw_Scene;

/** Fine-unit pad around a mover's draw position when it claims painter tiles
 *  (reference addDynamic's 60). */
#define WORLDPAINT_MOVER_PADDING 60
#define WORLDPAINT_PROJECTILE_PADDING 60

/**
 * Per-frame registration that the paint pass hands to its owner at a fixed
 * point in the order (SAILING_PLAN C3 / C5.1).
 *
 * world_entity: in the runtime-spawn loc tier, every world entity (boat)
 * floating in this world goes in as a pseudo-loc, so a hull sorts against
 * real locs, actors and projectiles exactly like a loc does.
 *
 * foreign_actor: in the actor tier, right after this world's own players and
 * NPCs, the actors that STAND in this world but are OWNED by another one -- a
 * player walking a boat's deck. The deck world holds no entity records of its
 * own; the owner decides, geometrically, whose deck they are on, and says
 * "these elements belong on your painter this frame" through
 * WorldPaint_RegisterForeignActor. A paint with this hook is a deck: its
 * ground items register at their own plane rather than the local one.
 *
 * NULL means nothing of that kind can be here.
 */
typedef void (*WorldPaint_RegisterFn)(void* userdata, struct WorldPaint* paint);

struct WorldPaint
{
    /** The world this paints. Borrowed. */
    struct World* world;
    /** The scene the world's elements live in: model radius, reach and
     *  occlusion height size each footprint. Borrowed. */
    struct ToriDraw_Scene* scene;
    /** NULL until WorldPaint_Reset gives the world's scene a painter. */
    struct Painter* painter;
    /** Installed on `painter`; the App replaces it per frame once the
     *  viewport is known (app_update_painter_cull). */
    struct PaintersCullMap* cullmap;

    WorldPaint_RegisterFn world_entity_register_fn;
    void* world_entity_register_userdata;
    WorldPaint_RegisterFn foreign_actor_register_fn;
    void* foreign_actor_register_userdata;
    /** The local MAP plane (reference minusedlevel). A rider's own grid level
     *  is a DECK plane, and everything registered against "the local level"
     *  -- the projectile paint gate above all -- means the ROOT plane under
     *  the hull. NULL: the local player's own level. */
    int (*local_plane_fn)(void* userdata);
    void* local_plane_userdata;
    /** Flat/skipped views retain scenery but register no dynamic population. */
    bool suppress_dynamic_population;
};

struct WorldPaint*
WorldPaint_New(
    struct World* world,
    struct ToriDraw_Scene* scene);

void
WorldPaint_Free(struct WorldPaint* paint);

/**
 * A new painter (and a no-cull map) sized to the world's current scene. Called
 * right after World_ResetScene / World_ResetSceneChunkList, ahead of the build
 * that fills it.
 */
void
WorldPaint_Reset(struct WorldPaint* paint);

/** Let the painter go, with nothing in its place: another's is about to be
 *  swapped in (WorldPaint_SwapScene). */
void
WorldPaint_Drop(struct WorldPaint* paint);

/** Exchange the painters of a live paint and a staged one, with
 *  World_SwapScene (a staged build swapped in). */
void
WorldPaint_SwapScene(
    struct WorldPaint* live,
    struct WorldPaint* staged);

/**
 * The per-cycle registration pass: every dynamic the world holds, in reference
 * gameDrawMain order, on top of the static set. Does nothing while the world's
 * scene has not landed (no painter grid to register against).
 *
 * The root world's runs right after World_Cycle; a boat deck, which owns no
 * entities and cycles nothing, still needs it every frame, because it is what
 * clears the previous frame's actors off its painter.
 */
void
WorldPaint_RegisterDynamics(struct WorldPaint* paint);

/**
 * Register one actor that another world owns onto this paint's painter, at its
 * world's own scene-local fine coordinates. Meant to be called only from a
 * foreign_actor_register_fn, the point in the pass where the tier is right.
 * The footprint padding, the forward pad and the tile claim are the mover
 * rules a native actor gets: a deck is scenery like any other.
 */
void
WorldPaint_RegisterForeignActor(
    struct WorldPaint* paint,
    int element_id,
    int level,
    int deck_x,
    int deck_z,
    int padding,
    int yaw,
    int forward_padding);

/**
 * Register the graphics an actor wears that are elements of their own, right
 * after the actor and over the actor's own footprint (the same arguments), so
 * the tie on every tile goes to the graphic: it is drawn over the body.
 *
 * The rev-239 client lists each on the actor's centre tile alone and draws it
 * in the last pass over that tile, which waits for the actor. This painter
 * would draw a one-tile object in the middle of a big npc before the npc.
 */
void
WorldPaint_RegisterActorSpotanims(
    struct WorldPaint* paint,
    struct WorldEntityFacet_EntitySpotanims const* spotanims,
    int level,
    int x,
    int z,
    int padding,
    int yaw,
    int forward_padding);

/** Padded mover painter footprint: the tile span (pos±padding)>>7 covers,
 * (Client-TS World.addDynamic). Padding is 60 for size-1 movers/projectiles,
 * 60+(size-1)*64 for larger NPCs. */
struct WorldPaint_Footprint
{
    int sx;
    int sz;
    int size_x;
    int size_z;
};

/** Compute the padded tile span an entity registers over. Returns false (and
 * leaves *out untouched) when any tile of the span falls outside [0,scene_size)
 * — the reference World.setSprite rejects such a sprite wholesale rather than
 * clamping it, so the caller must skip registration (never draw it). Clamping
 * instead would store an out-of-bounds element sx and crash the painter's tile
 * lookup on the next frame.
 *
 * When `forward_padding` is non-zero the span is extended one tile along `yaw`
 * (reference World.addDynamic forwardPadding, driven by
 * ClientEntity.needsForwardDrawPadding): a stretching primary animation reaches
 * into the tile ahead, so it must register there or the painter draws it in
 * front of a wall it should sit behind. `yaw` is a 0..2047 orientation and is
 * ignored when `forward_padding` is 0. */
bool
WorldPaint_EntityFootprint(
    int pos_x,
    int pos_z,
    int draw_padding,
    int yaw,
    int forward_padding,
    int scene_size,
    struct WorldPaint_Footprint* out);

#endif
