#ifndef TORIBENCH_WORLD_H
#define TORIBENCH_WORLD_H

/*
 * World ordering: which tile, wall and model is drawn before which.
 *
 * This is the painter in painter/, the benchmark's own copy of the project's
 * src/painters. Ordering is a stage of its own: a painter frame pays for it, a
 * depth-buffered one needs only the unordered visible list.
 */

#include "tb_scene.h"

enum TbTraversal
{
    /** What the live client runs. */
    TB_TRAVERSAL_BUCKET,
    /** The reference order. */
    TB_TRAVERSAL_WORLD3D,
    TB_TRAVERSAL_PAINT3,
    TB_TRAVERSAL_PAINT4,
    /** Visible, but in no order: for depth-buffered worlds. */
    TB_TRAVERSAL_VISIBLE,
    TB_TRAVERSAL_COUNT,
};

struct TbWorld;

const char*
tb_traversal_name(enum TbTraversal traversal);

struct TbWorld*
tb_world_new(const struct TbScene* scene);

void
tb_world_free(struct TbWorld* world);

void
tb_world_set_camera(
    struct TbWorld* world, const struct TbCamera* camera, int projection_scale, int width,
    int height);

/** Put every mover back, as the client does each frame. */
void
tb_world_refresh_movers(struct TbWorld* world);

void
tb_world_order(struct TbWorld* world, enum TbTraversal traversal);

/** Decode the last order into item indices. Returns how many. */
int
tb_world_read(const struct TbWorld* world, int* items, int capacity);

#endif
