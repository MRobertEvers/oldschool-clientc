#ifndef TRSPK_PREP_H
#define TRSPK_PREP_H

#include <stdint.h>

/*
 * THE AFTER-FRAME BUDGET: how much of a frame the bake scheduler
 * (trspk_bake.h) may spend baking and uploading the static world's zones
 * once the frame is drawn.
 *
 * The bake fills the frame up to prep_target_us of work (TORIRS_PREP_TARGET_US,
 * else the lane's default), never more than prep_slice_us
 * (TORIRS_PREP_SLICE_US, else the lane's default) and never less than
 * prep_floor_us (2000), so a frame that is already long still moves the bake
 * forward. While the presented window has holes it gets prep_inplace_us
 * (10 ms): what it lacks is missing from the screen. The floor was 500 us: a
 * rebuild's frames carry the background job's slices, so on a slower machine
 * every one of them was "already long" and the bake crawled at 0.5 ms a
 * frame (2026-12-01). frame_elapsed_us: the host's work before the render,
 * told to the lane each frame (its SetFrameElapsed).
 */
struct TRSPK_PrepBudget
{
    uint64_t prep_target_us;
    uint64_t prep_slice_us;
    uint64_t prep_floor_us;
    /* The presented window has holes: nothing else can be drawn in their
     * place, so the bake takes this much of the frame. */
    uint64_t prep_inplace_us;
    /* A SENT stage is all a swap waits for, on a frame whose own work is
     * already twice prep_target_us (a slow device): the bake takes this much
     * of the frame (trspk_prep_stage_wait_slice_us). */
    uint64_t prep_stage_wait_us;
    uint64_t frame_elapsed_us;
};

/*
 * The budget a lane passes as its default (prep_target_us, prep_slice_us):
 *   - TRSPK_PREP_*_US (6 ms of frame work, 4 ms of bake): every lane but
 *     WebGL2. A native frame's work is on screen as it is: at 12/10 the GL3
 *     walk's longest frame went 10.5 -> 17.2 ms (os241tfa, 3 reps,
 *     logs/taskq/rebuild_worker_stage) -- a 10 ms bake slice landed in it;
 *     back at 6/4 it is 10.3 against v3's 10.6 (10 reps, logs/taskq/arena_pool).
 *   - TRSPK_PREP_*_US_WEBGL2 (12 ms, 10 ms): WebGL2. Its frames are paced by
 *     the page's requestAnimationFrame; at 12/10 a stage was baked in 2-3
 *     frames where 6/4 took 5, and the longest frame interval did not move
 *     (desktop Chrome, 10 alternated reps against v3, logs/taskq/arena_pool).
 * What the frame already spent comes off the target, so a slow device's
 * frame is not lengthened past it.
 */
#define TRSPK_PREP_TARGET_US 6000u
#define TRSPK_PREP_SLICE_US 4000u
#define TRSPK_PREP_TARGET_US_WEBGL2 12000u
#define TRSPK_PREP_SLICE_US_WEBGL2 10000u

/* `prep_target_us` / `prep_slice_us`: the environment's strings, NULL or
 * empty for the lane's defaults `default_target_us` / `default_slice_us`. */
void
trspk_prep_budget_init(
    struct TRSPK_PrepBudget* budget,
    const char* prep_target_us,
    const char* prep_slice_us,
    uint64_t default_target_us,
    uint64_t default_slice_us);

/* The bake's slice for a frame whose render has taken `render_us` so far:
 * what the frame has left of prep_target_us, clamped to the floor and the
 * slice. */
uint64_t
trspk_prep_slice_us(
    const struct TRSPK_PrepBudget* budget,
    uint64_t render_us);

/*
 * The slice for a frame on which a SENT stage -- every zone arrived, the
 * job's tasks done -- is all the swap waits for: trspk_prep_slice_us, but on
 * a frame whose own work is already twice prep_target_us, at least
 * prep_stage_wait_us (25 ms).
 *
 * On such a device the plain slice is the 2 ms floor, and the floor cannot
 * bake a region before the job's swap deadline: the Moto X (Krait, GLES2)
 * bakes ~60 records a ms (19,461 in 351 ms, BAKE_PROFILING), so a staged
 * region of 17,800-31,400 records wanted 150-260 frames of 2 ms at ~20 fps,
 * and 14 of 14 staged swaps took the 3 s deadline unprepared and finished
 * on the replace path (2026-12-03, logcat_A5/A6). With 25 ms the same stages
 * were prepared 0.5-0.9 s after their tasks ended. A fast device never has
 * such a frame, so its frames are untouched; on a slow one the frames of
 * the wait grow by the slice, instead of the new region waiting out the
 * deadline and then baking in place.
 */
uint64_t
trspk_prep_stage_wait_slice_us(
    const struct TRSPK_PrepBudget* budget,
    uint64_t render_us);

#endif
