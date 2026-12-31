#ifndef SRC_RENDER_TORIRS_PICK_PASS_H
#define SRC_RENDER_TORIRS_PICK_PASS_H

/*
 * What drawing a frame leaves behind, without the picture: every model of the
 * world stands in this frame's pose, and `hits` holds what is under a point.
 *
 * For a frame nobody sees whose pick something reads. A frame that is drawn
 * picks as it draws, where each model's projection is at hand
 * (render/torirs_pick.h); this walks the same frame's world, in the same
 * order, with the same tests, and projects only the models whose bounds the
 * point is in. No pixels, no renderer, no device.
 */

#include "render/torirs_pick.h"

struct ToriRS_Frame;

/** `frame` as App_BuildFrame made it, not begun; it is begun and ended here.
 *  `point` is in the canvas's pixels, NULL for a frame whose pointer is off
 *  the world: the models are posed and nothing is tested. `hits` is reset. */
void
ToriRS_PickPass(
    struct ToriRS_Frame* frame,
    int const point[2],
    struct ToriRS_PickHits* hits);

#endif
