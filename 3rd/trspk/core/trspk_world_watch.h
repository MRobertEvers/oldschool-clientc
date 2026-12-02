#ifndef TRSPK_WORLD_WATCH_H
#define TRSPK_WORLD_WATCH_H

#include <stdbool.h>
#include <stdint.h>

/*
 * THE BLACK-WORLD WATCH (logs/taskq/world_cpu_copy/BLACK_NOTES.md).
 *
 * A retained renderer whose drawn build is whole -- records, nothing left to
 * bake -- and that opens a world pass frame after frame without one draw of
 * that build is drawing a black world while every log line says all is well:
 * the WebGL1 painter did exactly that for a whole session on an N100
 * (2026-12-02), "es2_world: swap ... unbaked=0" and then nothing. Nothing in a
 * whole build can legitimately draw nothing in a world pass that is not held
 * (the held picture, TORIRS_WORLD_HOLD_DRAW, stands where the world would be):
 * the camera always has terrain under it.
 *
 * Each frame the renderer gives its verdict once, at the frame's end. The
 * watch trips on the TRSPK_WORLD_WATCH_FRAMES'th such frame in a row and once
 * an episode; one world draw ends the episode. What the renderer does on a
 * trip is its own: say so on stderr with what the frame did draw, tell the
 * page's black box, and assert in a debug build.
 */
#define TRSPK_WORLD_WATCH_FRAMES 120u

struct TRSPK_WorldWatch
{
    /* World passes in a row that drew none of a whole build. */
    uint32_t dark_frames;
    /* Episodes tripped since the renderer was made. */
    uint32_t trips;
    bool tripped;
};

/* One frame. `world_pass`: a world pass ran; `held`: it drew the held
 * picture instead (a blanked viewport); `whole`: the drawn build has records
 * and nothing unbaked; `world_draws`: draws of the drawn build this frame.
 * True on the frame the watch trips. */
static inline bool
trspk_world_watch_frame(
    struct TRSPK_WorldWatch* watch,
    bool world_pass,
    bool held,
    bool whole,
    uint32_t world_draws)
{
    if( world_draws > 0u )
    {
        watch->dark_frames = 0u;
        watch->tripped = false;
        return false;
    }
    if( !world_pass || held || !whole )
        return false;
    watch->dark_frames++;
    if( watch->tripped || watch->dark_frames < TRSPK_WORLD_WATCH_FRAMES )
        return false;
    watch->tripped = true;
    watch->trips++;
    return true;
}

#endif
