#ifndef WORLD_WORLD_SET_H
#define WORLD_WORLD_SET_H

/*
 * The worlds a client simulates at once: the root World, the views registered
 * beside it (a boat's deck is a view with a World of its own), and the world
 * entities (hulls) that carry those views about the root.
 *
 * A World that lives in a set reads it directly (World::set) for the two
 * questions that cross views: where an actor aboard a deck stands in the ROOT
 * frame, and what a view's staging base tile is. The App owns the set and
 * keeps it pointing at them.
 *
 * Pure data and arithmetic: nothing here reaches a builder, a painter or the
 * App. The deck transform is world/wev_deck.c's.
 */

#include "world/wev.h"
#include "world/worldview.h"

struct World;
struct WorldEntityFacet_ViewPlacement;

struct WorldSet
{
    struct World* root;
    struct WorldviewRegistry const* views;
    struct Wevs const* wevs;
};

/**
 * Map an actor's draw position into the ROOT frame, for cross-frame geometry
 * (SAILING: facing, projectile ends). An actor ABOARD a world entity carries
 * view-local coordinates and its element yaw is applied in the DECK frame;
 * anything that computes a direction between two actors works in one shared
 * frame and takes the facer's frame yaw back out of the result.
 *
 * Returns 1 and rewrites the fine position into the root frame, with the
 * frame's yaw (the hull's angle) in `out_frame_yaw`, when the placement is
 * aboard a live deck of a root-floating hull. Returns 0 for anything else --
 * a root actor, a dead or nested view -- with the position untouched and the
 * yaw 0. `set` is required: a world in no set has no decks, and its caller
 * says so by not asking.
 */
int
WorldSet_ActorRootFrame(
    struct WorldSet const* set,
    struct WorldEntityFacet_ViewPlacement const* placement,
    int* io_fine_x,
    int* io_fine_z,
    int* out_frame_yaw);

/**
 * Where the hull carrying `view_id` floats, in the ROOT frame's fine units, and
 * the root plane it floats on: the point a height above that deck is measured
 * from (deob Statics.method11489: the root ground under the world entity).
 * Returns 0, the outputs untouched, for the root and for a dead or nested view.
 * `set` is required.
 */
int
WorldSet_HullPlace(
    struct WorldSet const* set,
    int view_id,
    int* out_fine_x,
    int* out_fine_z,
    int* out_level);

/**
 * A view's staging base -- the absolute tile its view-local coordinates are
 * relative to (REBUILD_WORLDENTITY's header). A homed actor's FaceSquare
 * arrives in absolute (staging) coordinates while its own position is
 * view-local, so the square is rebased by this. Returns 0 for the root, a dead
 * view, or a view with no base yet. `set` is required.
 */
int
WorldSet_ViewBase(
    struct WorldSet const* set,
    int view_id,
    int* out_base_tile_x,
    int* out_base_tile_z);

#endif
