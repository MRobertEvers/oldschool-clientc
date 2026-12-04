#ifndef TRSPK_BAKE_PROFILING_H
#define TRSPK_BAKE_PROFILING_H

/*
 * BAKE PROFILING -- what a renderer spends, frame by frame, on making a new
 * world build drawable, behind ONE compile-time switch. Every renderer that
 * goes through the bake scheduler (trspk_bake.h) gets the same breakdown; the
 * scheduler writes it, and a renderer adds one line around its draw.
 *
 * WHAT IT MEASURES. From the first world event of a rebuild (the stage
 * opening, a swap, or the END of a build in place) until 30 frames after the
 * drawn build is whole, one row per frame:
 *
 *   interval    render start to render start: the frame period
 *   render      the renderer's frame, from its start to the after-frame step
 *   bake        records baked after the frame (time, count) and the budget
 *   up_world    uploads into the DRAWN build's buffer: time, calls, bytes
 *   up_stage    the same into the staged build's buffer
 *   draw        the renderer's draw sequence (the draws after the uploads:
 *               a driver that stalls on a buffer in use stalls here)
 *   held        draws of a pose not baked and uploaded yet, not drawn
 *   unbaked     what is left of the drawn and the staged build
 *   gpu_lag     fences not passed (a renderer that offers backend.gpu_lag)
 *
 * WHERE IT GOES. trspk_bake_prof_json() returns every capture's summary and,
 * with rows, the latest capture's rows (malloc'd, the caller frees it); the
 * web page reads it as Module._torirs_bake_profile_json(1). At the end of each
 * capture the summary goes to backend.report ("bake_profile"): the black box
 * on the web, a log line natively.
 *
 * THE SWITCH. `TORIRS_BAKE_PROFILING` (make: `BAKE_PROFILING=1`, which adds
 * -DTORIRS_BAKE_PROFILING=1 to every unit, its own object directory suffix
 * `_bakeprof`, and exports the page's function). Unset -- the default --
 * every function here is an empty `static inline` and TRSPK_BAKE_PROF() is its
 * statement alone: no clock read, no counter. A clock read on the path of
 * every record baked is why it stays a build of its own.
 *
 * INSIDE THE BUILD it is the host's telemetry source `bake_profile`
 * (docs/TELEMETRY.md), which this library cannot include: the host's
 * backend.prof_on, asked once a frame, says whether the source is on and is
 * handed the hooks and clock reads counted since (the module's self-meter);
 * backend.report is the host's line or event for the source. Off
 * (TORIRS_TELEMETRY_OFF=bake_profile, the master): no clock is read, nothing
 * is recorded and an open capture is dropped. No prof_on (a test): on. The
 * build needs the module: with TORIRS_TELEMETRY=0 it does not compile.
 */

#include <stdint.h>

#ifndef TORIRS_BAKE_PROFILING
#define TORIRS_BAKE_PROFILING 0
#endif
#if TORIRS_BAKE_PROFILING && defined(TORIRS_TELEMETRY) && !TORIRS_TELEMETRY
#error "BAKE_PROFILING=1 is the telemetry source bake_profile: it needs TELEMETRY=1"
#endif

struct TRSPK_Bake;

enum TRSPK_BakeProfPhase
{
    TRSPK_BAKE_PROF_BAKE,
    TRSPK_BAKE_PROF_UP_WORLD,
    TRSPK_BAKE_PROF_UP_STAGE,
    TRSPK_BAKE_PROF_DRAW,
    /* count only */
    TRSPK_BAKE_PROF_HELD,
    TRSPK_BAKE_PROF_PHASE_COUNT
};

#if TORIRS_BAKE_PROFILING

/* A back end's profiling-only hook (backend.gpu_lag), defined only when
 * profiling: NULL otherwise. One line at the init site. */
#define TRSPK_BAKE_PROF_HOOK(fn) (fn)

uint64_t
trspk_bake_prof_clock(void);

void
trspk_bake_prof_add(
    enum TRSPK_BakeProfPhase phase,
    uint64_t t0,
    uint32_t count,
    uint64_t bytes);

/* Time `statement` as `phase`. One line at the call site. */
#define TRSPK_BAKE_PROF(phase, count, bytes, statement)                                            \
    do                                                                                             \
    {                                                                                              \
        uint64_t const trspk_bake_prof_t0_ = trspk_bake_prof_clock();                              \
        statement;                                                                                 \
        trspk_bake_prof_add((phase), trspk_bake_prof_t0_, (count), (bytes));                       \
    } while( 0 )

void
trspk_bake_prof_count(
    enum TRSPK_BakeProfPhase phase,
    uint32_t n);

void
trspk_bake_prof_budget(uint64_t budget_us);

/* The scheduler's: the active one (its clock), the frame's render over, the
 * frame over, and the world events that open and close a capture. */
void
trspk_bake_prof_attach(struct TRSPK_Bake* bake);

void
trspk_bake_prof_rendered(
    struct TRSPK_Bake* bake,
    uint64_t render_start_us);

void
trspk_bake_prof_frame_end(struct TRSPK_Bake* bake);

void
trspk_bake_prof_event(
    struct TRSPK_Bake* bake,
    char const* kind,
    uint32_t records,
    uint32_t unbaked);

/* malloc'd; the caller frees it. */
char*
trspk_bake_prof_json(int with_rows);

/* The GPU pool changed size (a buffer made or deleted): a "bake_pool" report
 * of its counts, for the pool's size over a session. */
void
trspk_bake_prof_pool(struct TRSPK_Bake* bake);

#else

#define TRSPK_BAKE_PROF_HOOK(fn) NULL

#define TRSPK_BAKE_PROF(phase, count, bytes, statement)                                            \
    do                                                                                             \
    {                                                                                              \
        statement;                                                                                 \
    } while( 0 )

static inline void
trspk_bake_prof_count(
    enum TRSPK_BakeProfPhase phase,
    uint32_t n)
{
    (void)phase;
    (void)n;
}

static inline void
trspk_bake_prof_budget(uint64_t budget_us)
{
    (void)budget_us;
}

static inline void
trspk_bake_prof_attach(struct TRSPK_Bake* bake)
{
    (void)bake;
}

static inline void
trspk_bake_prof_rendered(
    struct TRSPK_Bake* bake,
    uint64_t render_start_us)
{
    (void)bake;
    (void)render_start_us;
}

static inline void
trspk_bake_prof_frame_end(struct TRSPK_Bake* bake)
{
    (void)bake;
}

static inline void
trspk_bake_prof_event(
    struct TRSPK_Bake* bake,
    char const* kind,
    uint32_t records,
    uint32_t unbaked)
{
    (void)bake;
    (void)kind;
    (void)records;
    (void)unbaked;
}

static inline void
trspk_bake_prof_pool(struct TRSPK_Bake* bake)
{
    (void)bake;
}

#endif

#endif
