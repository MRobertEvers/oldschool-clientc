/*
 * What a frame was doing, kept cheaply on every frame so that a LONG one can
 * say it (main/main_long_frame.c judges each frame and builds the
 * `long_frame` telemetry event; src/web/torirs_telemetry.js adds what only
 * the page can see).
 *
 * Plain integers and one clock read per mark and per task step, bumped where
 * the work already happens, one line a site:
 *
 *     LongFrame_Count(LONG_FRAME_PACKETS, 1);
 *     LongFrame_Asset(key.kind);
 *     uint64_t const lf_t0 = LongFrame_Now(); ... LongFrame_Archive(bytes, lf_t0);
 *     LongFrame_Mark("tick_pump");
 *     LongFrame_TaskBegin(task->name); ... LongFrame_TaskEnd();
 *
 * Nothing here allocates, formats or walks anything. The counts are zeroed
 * at the top of every frame (LongFrame_FrameReset) after the previous frame
 * was judged, so anything that runs between two frames -- a promise the page
 * resolved, a read that landed -- is charged to the frame before it, whose
 * interval it fell in.
 *
 * Telemetry's long_frame source (src/telemetry/telemetry.h): on by default
 * on the web lane, where the event has the page's black box to go to, and
 * off elsewhere, where TORIRS_LONG_FRAME_LOG=1 turns it on and prints the
 * event to stderr. Off, every function below is one load and a branch: no
 * clock, no memset. Compiled with the module (TORIRS_TELEMETRY); LONG_FRAME=0
 * still compiles it out alone, for the overhead comparison. Its clock is the
 * module's, and the frame's begin the one the frame loop read
 * (ToriTelemetry_FrameBeginUs).
 *
 * The state is thread-local: an IO thread that decompresses or steps a task
 * on a native lane counts into its own copy, which nobody reads -- the
 * question is what the GAME thread did. Weak, so the header is the whole
 * module (as perf/frame_stats.h): every link line that carries a counted
 * site would otherwise have to carry a .c too.
 */
#ifndef TORIRS_LONG_FRAME_H
#define TORIRS_LONG_FRAME_H

#include "telemetry/telemetry.h"

#ifndef TORIRS_LONG_FRAME
#define TORIRS_LONG_FRAME TORIRS_TELEMETRY
#endif

#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "perf/shared_global.h"

/* What a frame counts. Names: main_long_frame.c (k_long_frame_count_keys). */
enum LongFrameCount
{
    LONG_FRAME_PACKETS = 0,     /* server packets executed */
    LONG_FRAME_CS2_RUNS,        /* client scripts started */
    LONG_FRAME_CS2_OPS,         /* client script instructions run */
    LONG_FRAME_ARCHIVES,        /* cache archives decompressed on this thread */
    LONG_FRAME_ARCHIVE_BYTES,   /* ...their decompressed bytes */
    LONG_FRAME_RESIDENT,        /* ...of them, from a resident table (Dat2Resident_Decode) */
    LONG_FRAME_REF_TABLES,      /* reference tables decoded */
    LONG_FRAME_TASK_STEPS,      /* task steps, every queue, nested ones too */
    LONG_FRAME_IO_ITEMS,        /* cache reads the IO executor answered (platform_io_budget.h) */
    LONG_FRAME_IO_HELD,         /* ...the most it held for a later window */
    /* Microseconds, where a count alone cannot say what the work cost: */
    LONG_FRAME_CS2_US,          /* in client script runs */
    LONG_FRAME_ARCHIVE_US,      /* decompressing archives */
    LONG_FRAME_REF_TABLE_US,    /* decoding reference tables */
    LONG_FRAME_TASK_US,         /* in outermost task steps */
    LONG_FRAME_IO_US,           /* the IO executor answering those reads */
    LONG_FRAME_IO_CALL_US,      /* ...its longest single call */
    LONG_FRAME_COUNT_MAX
};

/* enum AssetKind fits (asset_requests.c asserts it). */
#define LONG_FRAME_ASSET_KINDS 32
/* A frame's marks; past this the last slot is overwritten, so the tail of a
 * frame with more is one merged span under the latest name. */
#define LONG_FRAME_MARKS 48
/* Task steps nest (a task steps its own queue); deeper ones are counted,
 * not timed. */
#define LONG_FRAME_TASK_DEPTH 8
#define LONG_FRAME_TASK_NAME 32

struct LongFrameNow
{
    uint64_t count[LONG_FRAME_COUNT_MAX];
    uint32_t assets[LONG_FRAME_ASSET_KINDS];
    /* Each mark ends a span named by it; the first span starts at the
     * frame's start. Names are string literals: kept as pointers. */
    int marks;
    int marks_overflowed;
    char const* mark_name[LONG_FRAME_MARKS];
    uint64_t mark_us[LONG_FRAME_MARKS];
    /* The step in progress at each depth, and the longest outermost step
     * ([0]) and nested step ([1]) this frame. A task that finishes is freed
     * by its run, so its name is copied before the run. */
    int task_depth;
    uint64_t task_t0[LONG_FRAME_TASK_DEPTH];
    char task_name[LONG_FRAME_TASK_DEPTH][LONG_FRAME_TASK_NAME];
    uint64_t task_max_us[2];
    char task_max_name[2][LONG_FRAME_TASK_NAME];
    /* The web tab was hidden during this frame (main_hidden_skip_draw). */
    int hidden;
    /* One clock read per task step, not two: a step that ends at depth d
     * leaves its end here, and the next step to begin at that depth in the
     * same pass starts from it (LongFrame_TaskBegin). Broken -- 0 -- by a
     * pass's start and end and by a mark, so what lies between passes is
     * never charged to a task. */
    uint64_t chain_us;
    int chain_depth;
};

#if TORIRS_LONG_FRAME

TORIRS_SHARED_GLOBAL _Thread_local struct LongFrameNow g_long_frame = { 0 };
/* When the client reached the game (LongFrame_NoteLogin); 0 before. */
TORIRS_SHARED_GLOBAL uint64_t g_long_frame_login_us = 0;

static inline int
LongFrame_On(void)
{
    return TORI_TELEM_ON(LONG_FRAME);
}

/** The start of a timed piece of work (LongFrame_Archive, _RefTable,
 *  _Cs2Run); 0 when the source is off, so the site's local costs nothing. */
static inline uint64_t
LongFrame_Now(void)
{
    return ToriTelemetry_Now(TORI_TELEM_SRC_LONG_FRAME);
}

static inline void
LongFrame_Count(
    enum LongFrameCount which,
    uint64_t by)
{
    assert(which >= 0);
    assert(which < LONG_FRAME_COUNT_MAX);
    if( !LongFrame_On() )
        return;
    ToriTelemetry_Hook(TORI_TELEM_SRC_LONG_FRAME);
    g_long_frame.count[which] += by;
}

/** Keep the larger of the count and `v` (a longest, a most). */
static inline void
LongFrame_Max(
    enum LongFrameCount which,
    uint64_t v)
{
    assert(which >= 0);
    assert(which < LONG_FRAME_COUNT_MAX);
    if( !LongFrame_On() )
        return;
    ToriTelemetry_Hook(TORI_TELEM_SRC_LONG_FRAME);
    if( v > g_long_frame.count[which] )
        g_long_frame.count[which] = v;
}

/** A cache archive was decompressed here, to `bytes`, from `t0`
 *  (LongFrame_Now). */
static inline void
LongFrame_Archive(
    uint64_t bytes,
    uint64_t t0)
{
    if( !LongFrame_On() )
        return;
    g_long_frame.count[LONG_FRAME_ARCHIVES]++;
    g_long_frame.count[LONG_FRAME_ARCHIVE_BYTES] += bytes;
    g_long_frame.count[LONG_FRAME_ARCHIVE_US] += ToriTelemetry_Since(TORI_TELEM_SRC_LONG_FRAME, t0);
}

/** The same, from a table kept resident (Dat2Resident_Decode): counted
 *  with the rest, and on its own so the two sources can be told apart. */
static inline void
LongFrame_ArchiveResident(
    uint64_t bytes,
    uint64_t t0)
{
    if( !LongFrame_On() )
        return;
    g_long_frame.count[LONG_FRAME_RESIDENT]++;
    LongFrame_Archive(bytes, t0);
}

/** A client script ran (one resume of its thread) from `t0`. */
static inline void
LongFrame_Cs2Run(uint64_t t0)
{
    if( !LongFrame_On() )
        return;
    g_long_frame.count[LONG_FRAME_CS2_US] += ToriTelemetry_Since(TORI_TELEM_SRC_LONG_FRAME, t0);
}

/** An asset load landed; `kind` is an enum AssetKind. */
static inline void
LongFrame_Asset(int kind)
{
    assert(kind >= 0);
    assert(kind < LONG_FRAME_ASSET_KINDS);
    if( !LongFrame_On() )
        return;
    ToriTelemetry_Hook(TORI_TELEM_SRC_LONG_FRAME);
    g_long_frame.assets[kind]++;
}

/** The span since the previous mark (or the frame's start) was `name`. */
static inline void
LongFrame_Mark(char const* name)
{
    int i;

    assert(name);
    if( !LongFrame_On() )
        return;
    i = g_long_frame.marks;
    if( i == LONG_FRAME_MARKS )
    {
        i--;
        g_long_frame.marks_overflowed = 1;
    }
    else
        g_long_frame.marks++;
    g_long_frame.mark_name[i] = name;
    g_long_frame.mark_us[i] = ToriTelemetry_Now(TORI_TELEM_SRC_LONG_FRAME);
    g_long_frame.chain_us = 0;
}

static inline void
LongFrame_TaskBegin(char const name[LONG_FRAME_TASK_NAME])
{
    int d;

    assert(name);
    if( !LongFrame_On() )
        return;
    d = g_long_frame.task_depth++;
    g_long_frame.count[LONG_FRAME_TASK_STEPS]++;
    if( d >= LONG_FRAME_TASK_DEPTH )
        return;
    memcpy(g_long_frame.task_name[d], name, LONG_FRAME_TASK_NAME);
    g_long_frame.task_name[d][LONG_FRAME_TASK_NAME - 1] = '\0';
    if( g_long_frame.chain_us && g_long_frame.chain_depth == d )
    {
        /* The step before it at this depth, in this pass, ended a moment
         * ago: the runner's choice of the next task is all that lies
         * between, far under the event's tenth of a millisecond. */
        ToriTelemetry_Hook(TORI_TELEM_SRC_LONG_FRAME);
        g_long_frame.task_t0[d] = g_long_frame.chain_us;
    }
    else
        g_long_frame.task_t0[d] = ToriTelemetry_Now(TORI_TELEM_SRC_LONG_FRAME);
    g_long_frame.chain_us = 0;
}

/** A runner's pass starts or ends: the next step's start is read, not
 *  chained (what ran between passes -- the IO processing -- is no task's). */
static inline void
LongFrame_TaskChainBreak(void)
{
    if( !LongFrame_On() )
        return;
    g_long_frame.chain_us = 0;
}

/* A step that began while the source was off ends with nothing to close:
 * the depth says (it was not counted up). */
static inline void
LongFrame_TaskEnd(void)
{
    int d;
    int slot;
    uint64_t us;

    if( !LongFrame_On() || g_long_frame.task_depth == 0 )
        return;
    d = --g_long_frame.task_depth;
    if( d >= LONG_FRAME_TASK_DEPTH )
        return;
    {
        /* One read: the step's end, and the next sibling's start. */
        uint64_t const now = ToriTelemetry_Now(TORI_TELEM_SRC_LONG_FRAME);
        uint64_t const t0 = g_long_frame.task_t0[d];
        us = now > t0 && t0 ? now - t0 : 0;
        g_long_frame.chain_us = now;
        g_long_frame.chain_depth = d;
    }
    if( d == 0 )
        g_long_frame.count[LONG_FRAME_TASK_US] += us;
    slot = d == 0 ? 0 : 1;
    if( us <= g_long_frame.task_max_us[slot] )
        return;
    g_long_frame.task_max_us[slot] = us;
    memcpy(g_long_frame.task_max_name[slot], g_long_frame.task_name[d], LONG_FRAME_TASK_NAME);
}

static inline void
LongFrame_NoteHidden(int hidden)
{
    if( !LongFrame_On() )
        return;
    g_long_frame.hidden |= hidden ? 1 : 0;
}

/** The game interface was rooted; `already_in_game`: it was already (a new
 *  top, not a login), which keeps the login's time. Kept whether or not the
 *  source is on, so a long_frame turned on later still says login_s. */
static inline void
LongFrame_NoteLogin(int already_in_game)
{
    if( !already_in_game )
        g_long_frame_login_us = ToriTelemetry_ClockUs();
}

/** A reference table was decoded here, from `t0` (LongFrame_Now). */
static inline void
LongFrame_RefTable(uint64_t t0)
{
    if( !LongFrame_On() )
        return;
    g_long_frame.count[LONG_FRAME_REF_TABLES]++;
    g_long_frame.count[LONG_FRAME_REF_TABLE_US] += ToriTelemetry_Since(TORI_TELEM_SRC_LONG_FRAME, t0);
}

/** The frame was judged: start the next one's counts. A task step cannot be
 *  in progress here (the frame loop is not inside one). */
static inline void
LongFrame_FrameReset(void)
{
    assert(g_long_frame.task_depth == 0);
    /* What the next frame reads before it writes: the counts and the
     * scalars. The marks' and tasks' arrays are written before they are
     * read (a mark below `marks`, a name with its max), so they are not
     * zeroed -- a quarter of the 1.6 KB a whole memset was. */
    memset(g_long_frame.count, 0, sizeof(g_long_frame.count));
    memset(g_long_frame.assets, 0, sizeof(g_long_frame.assets));
    g_long_frame.marks = 0;
    g_long_frame.marks_overflowed = 0;
    g_long_frame.task_max_us[0] = 0;
    g_long_frame.task_max_us[1] = 0;
    g_long_frame.hidden = 0;
    g_long_frame.chain_us = 0;
}

#else /* !TORIRS_LONG_FRAME: every site compiles to nothing */

static inline void
LongFrame_Count(
    enum LongFrameCount which,
    uint64_t by)
{
    (void)which;
    (void)by;
}

static inline void
LongFrame_Max(
    enum LongFrameCount which,
    uint64_t v)
{
    (void)which;
    (void)v;
}

static inline uint64_t
LongFrame_Now(void)
{
    return 0;
}

static inline void
LongFrame_Archive(
    uint64_t bytes,
    uint64_t t0)
{
    (void)bytes;
    (void)t0;
}

static inline void
LongFrame_ArchiveResident(
    uint64_t bytes,
    uint64_t t0)
{
    (void)bytes;
    (void)t0;
}

static inline void
LongFrame_Cs2Run(uint64_t t0)
{
    (void)t0;
}

static inline void
LongFrame_Asset(int kind)
{
    (void)kind;
}

static inline void
LongFrame_RefTable(uint64_t t0)
{
    (void)t0;
}

static inline void
LongFrame_Mark(char const* name)
{
    (void)name;
}

static inline void
LongFrame_TaskBegin(char const* name)
{
    (void)name;
}

static inline void
LongFrame_TaskEnd(void)
{
}

static inline void
LongFrame_TaskChainBreak(void)
{
}

static inline void
LongFrame_NoteHidden(int hidden)
{
    (void)hidden;
}

static inline void
LongFrame_NoteLogin(int already_in_game)
{
    (void)already_in_game;
}

#endif /* TORIRS_LONG_FRAME */

#endif /* TORIRS_LONG_FRAME_H */
