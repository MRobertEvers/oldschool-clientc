#ifndef ES3_BAKE_PROFILING_H
#define ES3_BAKE_PROFILING_H

/*
 * ES3 BAKE PROFILING -- what the WebGL2 renderer spends, frame by frame, on
 * making a new world build drawable, behind ONE compile-time switch.
 *
 * WHAT IT MEASURES. From the first world event of a rebuild (the stage
 * opening, a swap, or the END of a build in place) until 30 frames after the
 * drawn build is whole, one row per frame:
 *
 *   interval    render start to render start: the browser's frame period
 *   render      the renderer's frame, from its start to the after-frame bake
 *   on_draw     records baked inside the draw, time and count
 *   prefill     records baked after the frame, time and count, and the
 *               budget the frame gave it
 *   up_world    glBufferSubData into the DRAWN build's buffer: time, calls,
 *               bytes (a call that blocks shows here)
 *   up_stage    the same into the staged build's buffer
 *   up_groups   the same for the retained groups (static/dynamic arenas)
 *   draw        the frame's GL draw sequence (the draws after the uploads:
 *               a driver that stalls on a buffer in use stalls here)
 *   held        draws of a record not baked and uploaded yet, not drawn
 *   unbaked     what is left of the drawn and the staged build
 *   gpu_lag     fences not yet signalled at the end of the frame: how many
 *               frames the GPU is behind the page
 *
 * WHERE IT GOES. In the page, `Module._torirs_bake_profile_json(1)` (a
 * malloc'd string the caller frees with `_free`) returns every capture's
 * summary and the latest capture's rows (0: the summaries alone). At the end of each capture one
 * `bake_profile` event goes to the black box (platform_web_telemetry.h) with
 * the summary, so a deployed profiling build reports it from a player's own
 * session. The rows and the summary are written in es3_bake_profiling.u.c.
 *
 * THE SWITCH. `TORIRS_BAKE_PROFILING` (make: `BAKE_PROFILING=1`, which adds
 * -DTORIRS_BAKE_PROFILING=1 to every unit, its own object directory suffix
 * `_bakeprof`, and exports the page's function). Unset -- the default --
 * every function here is an empty `static inline` and ES3_BAKE_PROF() is its
 * statement alone: no clock read, no counter, no GL fence.
 */

#include <stdint.h>

#ifndef TORIRS_BAKE_PROFILING
#define TORIRS_BAKE_PROFILING 0
#endif

struct TRSPK_Renderer_ES3;

enum ES3BakeProfPhase
{
    ES3_BAKE_PROF_ON_DRAW,
    ES3_BAKE_PROF_PREFILL,
    ES3_BAKE_PROF_UP_WORLD,
    ES3_BAKE_PROF_UP_STAGE,
    ES3_BAKE_PROF_UP_GROUPS,
    ES3_BAKE_PROF_DRAW,
    /* count only: draws held back because their record was not baked and
     * uploaded yet (es3_world_pending_on_draw) */
    ES3_BAKE_PROF_HELD,
    ES3_BAKE_PROF_PHASE_COUNT
};

#if TORIRS_BAKE_PROFILING

uint64_t
es3_bake_prof_clock(void);

/* `phase` took from `t0` to now, over `count` units (records, calls) and
 * `bytes`. */
void
es3_bake_prof_add(
    enum ES3BakeProfPhase phase,
    uint64_t t0,
    uint32_t count,
    uint64_t bytes);

/* Time `statement` as `phase`. One line at the call site. */
#define ES3_BAKE_PROF(phase, count, bytes, statement)                                              \
    do                                                                                             \
    {                                                                                              \
        uint64_t const es3_bake_prof_t0_ = es3_bake_prof_clock();                                  \
        statement;                                                                                 \
        es3_bake_prof_add((phase), es3_bake_prof_t0_, (count), (bytes));                           \
    } while( 0 )

/* `n` more of a count-only phase this frame. */
void
ES3_BakeProfCount(
    enum ES3BakeProfPhase phase,
    uint32_t n);

/* The after-frame bake was given `budget_us` this frame. */
void
ES3_BakeProfBudget(uint64_t budget_us);

/* The frame's render is over (the after-frame bake begins). */
void
ES3_BakeProfRendered(uint64_t render_start_us);

/* The frame is over: its row is written. */
void
ES3_BakeProfFrameEnd(struct TRSPK_Renderer_ES3* renderer);

/* A world event: "stage_begin", "swap", "end", "prepared", "baked". The
 * first three open a capture when none is open; "baked" closes it 30 frames
 * later. */
void
ES3_BakeProfWorldEvent(
    char const* kind,
    uint32_t records,
    uint32_t unbaked);

#else

#define ES3_BAKE_PROF(phase, count, bytes, statement)                                              \
    do                                                                                             \
    {                                                                                              \
        statement;                                                                                 \
    } while( 0 )

static inline void
ES3_BakeProfCount(
    enum ES3BakeProfPhase phase,
    uint32_t n)
{
    (void)phase;
    (void)n;
}

static inline void
ES3_BakeProfBudget(uint64_t budget_us)
{
    (void)budget_us;
}

static inline void
ES3_BakeProfRendered(uint64_t render_start_us)
{
    (void)render_start_us;
}

static inline void
ES3_BakeProfFrameEnd(struct TRSPK_Renderer_ES3* renderer)
{
    (void)renderer;
}

static inline void
ES3_BakeProfWorldEvent(
    char const* kind,
    uint32_t records,
    uint32_t unbaked)
{
    (void)kind;
    (void)records;
    (void)unbaked;
}

#endif

#endif
