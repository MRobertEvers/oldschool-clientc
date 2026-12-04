#ifndef SRC_TELEMETRY_TELEMETRY_H
#define SRC_TELEMETRY_TELEMETRY_H

/*
 * THE CLIENT'S TELEMETRY: one module for everything the client measures or
 * says about itself that it would run correctly without (docs/TELEMETRY.md).
 *
 * SOURCES. Every mechanism is a source with a fixed id (telemetry_sources.h):
 * the long-frame judge, the task runner's rows, the UI scan meter's report,
 * the GL census, the world rebuild timings, the page's black box... A call
 * site is one line, and asks nothing by name:
 *
 *     ToriTelemetry_Add(TORI_TELEM_SRC_TASK_RUNNER, &row->runs, 1);
 *     uint64_t const t0 = ToriTelemetry_Now(TORI_TELEM_SRC_REBUILD_TIMING);
 *     ... elapsed = ToriTelemetry_Since(TORI_TELEM_SRC_REBUILD_TIMING, t0);
 *     TORI_TELEM_LINE(SCAN_METER, "uitree: ...\n", ...);
 *     TORI_TELEM_EVENT(WORLD_STUCK, "world_stuck", "{\"s\":%d}", s);
 *     if( TORI_TELEM_ON(FPS) ) { ...a block that only measures... }
 *
 * THREE SWITCHES.
 *   - Compile time: TORIRS_TELEMETRY=0 (make TELEMETRY=0, object suffix
 *     _notelem) compiles the module and every hook to nothing: ToriTelemetry_On
 *     is the constant 0, so every guarded block and every argument of a line
 *     folds away, and the module's state does not exist.
 *   - Run time, the master: TORIRS_TELEMETRY=0 in the environment (the web
 *     page sets it for ?telemetry=0), the Client Settings Status page's
 *     Telemetry toggle, or the agent API's `telemetry on=0`. With it off the
 *     effective mask is 0 and a hook is one load and one predictable branch:
 *     no getenv, no string, no clock, no memset, no allocation.
 *   - Per source: one bit each in one 64-bit mask word. The environment
 *     variables each mechanism answered to before (TORIRS_REBUILD_TIMING,
 *     TORIRS_SCAN_METER_TRACE, TORIRS_FPS_REPORT, ...) are ALIASES that set
 *     bits and levels, read once at ToriTelemetry_Init; TORIRS_TELEMETRY_ONLY=
 *     a,b and TORIRS_TELEMETRY_OFF=a,b name sources directly.
 *
 * ONE CLOCK. The frame's begin and its work end are read once per frame by
 * the frame loop and handed here (ToriTelemetry_FrameBegin / _FrameWorkEnd);
 * the pacer, the frame history and the long-frame judge all read the same two
 * numbers. A scope reads the clock only when its source is on.
 *
 * THE SELF-METER. The module counts itself, per source: hook bodies run,
 * clock reads, bytes formatted, events and lines said. Its cost in time is an
 * ESTIMATE, those counts times per-operation costs calibrated on this machine
 * once (ToriTelemetry_Calibrate) -- not two more clock reads around every
 * hook. The Status page shows it; the agent API's `telemetry` verb returns it.
 *
 * SINKS decide formatting: nothing is formatted unless a sink that wants the
 * source is attached and the source is on. One vsnprintf path
 * (ToriTelemetry_LineOut / _EventOut).
 *
 * WHAT IS NOT HERE. A decision the client acts on is not telemetry even when
 * it was born as a measurement: the stuck-world watchdog's recovery, the
 * black-world watch's verdict and the web host's takedown of a renderer that
 * draws black, the pacer's adaptation, the UI scan meter's assert in a debug
 * or strict build, ToriMem's big-block check, the device score's policy, the
 * frame history the frame-time panel reads. Those keep the counters their
 * decision needs, always on; only what they SAY goes through here.
 */

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef TORIRS_TELEMETRY
#define TORIRS_TELEMETRY 1
#endif

#if TORIRS_TELEMETRY && defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

#include "perf/shared_global.h"

/* Platforms, for the registry's rows. */
#define TORI_TELEM_P_NATIVE 1u
#define TORI_TELEM_P_ANDROID 2u
#define TORI_TELEM_P_WEB 4u
#define TORI_TELEM_P_ALL 7u

#if defined(TORIRS_PLATFORM_WEB) || defined(__EMSCRIPTEN__)
#define TORI_TELEM_P_THIS TORI_TELEM_P_WEB
#elif defined(__ANDROID__)
#define TORI_TELEM_P_THIS TORI_TELEM_P_ANDROID
#else
#define TORI_TELEM_P_THIS TORI_TELEM_P_NATIVE
#endif

/* Sinks. */
#define TORI_TELEM_SINK_STDERR 1u
#define TORI_TELEM_SINK_RING 2u
#define TORI_TELEM_SINK_STATUS 4u
#define TORI_TELEM_SINK_WEB 8u
#define TORI_TELEM_SINK_FILE 16u
/* An EVENT also said on stderr, as "kind: detail" (a line goes to stderr by
 * TORI_TELEM_SINK_STDERR; an event only by this). */
#define TORI_TELEM_SINK_EVENT_STDERR 32u
/* The same, everywhere but the web, whose events have the black box. */
#if defined(TORIRS_PLATFORM_WEB) || defined(__EMSCRIPTEN__)
#define TORI_TELEM_SINK_EVENT_STDERR_NATIVE 0u
#else
#define TORI_TELEM_SINK_EVENT_STDERR_NATIVE TORI_TELEM_SINK_EVENT_STDERR
#endif

enum ToriTelemetryClass
{
    TORI_TELEM_COUNTER = 0,
    TORI_TELEM_SCOPE,
    TORI_TELEM_EVENT,
    TORI_TELEM_SAMPLER,
    TORI_TELEM_WATCHDOG,
};

#include "telemetry/telemetry_sources.h"

enum ToriTelemetrySource
{
#define TORI_TELEM_ENUM_ROW(id_, name_, class_, platforms_, default_, sinks_) TORI_TELEM_SRC_##id_,
    TORI_TELEM_SOURCES(TORI_TELEM_ENUM_ROW)
#undef TORI_TELEM_ENUM_ROW
        TORI_TELEM_SRC_COUNT
};

_Static_assert(TORI_TELEM_SRC_COUNT <= 64, "one bit per source in one mask word");

/** What the self-meter counts, per source. Cumulative since Init; a reader
 *  differences two of them (ToriTelemetry_Rates). */
struct ToriTelemetryMeterRow
{
    /** Hook bodies run: the hook found its source on. */
    uint64_t hooks;
    uint64_t clock_reads;
    /** Bytes vsnprintf produced for this source's lines and events. */
    uint64_t bytes;
    /** Lines and events handed to a sink. */
    uint64_t events;
};

/** The whole meter at one instant. */
struct ToriTelemetrySnapshot
{
    /** Clock (ToriTelemetry_ClockUs) at the snapshot. */
    uint64_t at_us;
    /** Frames begun (ToriTelemetry_FrameBegin) since Init. */
    uint64_t frames;
    /** The page's black box: bytes and posts it sent (web only). */
    uint64_t upload_bytes;
    uint64_t upload_posts;
    struct ToriTelemetryMeterRow src[TORI_TELEM_SRC_COUNT];
};

/** Rates between two snapshots. Times are estimates (see the header). */
struct ToriTelemetryRates
{
    double frames;
    double seconds;
    /** Estimated microseconds of telemetry work per frame, every source. */
    double us_per_frame;
    double hooks_per_frame;
    double events_per_min;
    double bytes_per_min;
    double upload_bytes_per_min;
    struct
    {
        double us_per_frame;
        double hooks_per_frame;
        double events_per_min;
    } src[TORI_TELEM_SRC_COUNT];
};

/** Per-operation costs the estimate multiplies by, in nanoseconds. */
struct ToriTelemetryCosts
{
    double clock_ns;
    double hook_ns;
    double byte_ns;
    int calibrated;
};

#if TORIRS_TELEMETRY

/** The effective mask: a source's bit is set when it is wanted AND the
 *  master is on. Written by the main thread only (Init, the toggle); read
 *  anywhere. A torn or stale read on another thread is a hook that runs or
 *  does not run once around a toggle, which nothing depends on. */
/*
 * Defined HERE, shared (perf/shared_global.h): every unit that includes the
 * header may define them and the program keeps one. So a test or a tool that
 * links a hooked unit (a task runner, a renderer core) without the module's
 * .c links, with the mask 0 -- every source off -- and the clock below.
 */
static inline uint64_t
tori_telem_header_clock(void)
{
#if defined(__EMSCRIPTEN__)
    return (uint64_t)(emscripten_get_now() * 1000.0);
#else
    /* Installed by ToriTelemetry_Init / _SetClock before any source is on;
     * nothing reads the clock while every source is off. */
    return 0;
#endif
}

TORIRS_SHARED_GLOBAL uint64_t g_tori_telem_mask = 0;
TORIRS_SHARED_GLOBAL struct ToriTelemetryMeterRow g_tori_telem_meter[TORI_TELEM_SRC_COUNT] = { { 0, 0, 0, 0 } };
TORIRS_SHARED_GLOBAL uint64_t (*g_tori_telem_clock)(void) = tori_telem_header_clock;
/* Each source's alias level and value (ToriTelemetry_Level / _Value). */
TORIRS_SHARED_GLOBAL int g_tori_telem_level[TORI_TELEM_SRC_COUNT] = { 0 };
TORIRS_SHARED_GLOBAL char const* g_tori_telem_value[TORI_TELEM_SRC_COUNT] = { 0 };

/** Is `src` on? One load, one test. */
static inline int
ToriTelemetry_On(enum ToriTelemetrySource src)
{
    return (g_tori_telem_mask & ((uint64_t)1 << (unsigned)src)) != 0;
}

/** The module's clock, in microseconds: the platform's frame clock
 *  (PlatformWindow_TicksUs, installed by ToriTelemetry_SetClock), so a
 *  telemetry time is comparable with the frame's begin. */
static inline uint64_t
ToriTelemetry_ClockUs(void)
{
#if defined(__EMSCRIPTEN__)
    return (uint64_t)(emscripten_get_now() * 1000.0);
#else
    return g_tori_telem_clock();
#endif
}

/** The level an alias gave a source (TORIRS_SCAN_METER_TRACE=2 -> 2; a
 *  set-only alias gives 1); 0 for a source on only by default or by name, or
 *  off. */
static inline int
ToriTelemetry_Level(enum ToriTelemetrySource src)
{
    return ToriTelemetry_On(src) ? g_tori_telem_level[src] : 0;
}

/** An alias's raw value where it is a path or a number the source reads
 *  (TORIRS_TASKQ_STATS=<file>), or NULL. Read once at Init. */
static inline char const*
ToriTelemetry_Value(enum ToriTelemetrySource src)
{
    return ToriTelemetry_On(src) ? g_tori_telem_value[src] : NULL;
}

/** A debug trace's or a dump's own variable (TORIRS_CHROME_DEBUG,
 *  TORIRS_DUMP_TREE_EXIT, ...): its value when the family's source is on
 *  (debug_trace, exit_dump), NULL without a getenv when it is off. The
 *  families come on at Init when any of their variables is set. */
static inline char const*
ToriTelemetry_DebugEnv(char const* name)
{
    return ToriTelemetry_On(TORI_TELEM_SRC_DEBUG_TRACE) ? getenv(name) : NULL;
}

static inline char const*
ToriTelemetry_DumpEnv(char const* name)
{
    return ToriTelemetry_On(TORI_TELEM_SRC_EXIT_DUMP) ? getenv(name) : NULL;
}

/** A counter: `*counter += by` when `src` is on. */
static inline void
ToriTelemetry_Add(
    enum ToriTelemetrySource src,
    uint64_t* counter,
    uint64_t by)
{
    if( ToriTelemetry_On(src) )
    {
        *counter += by;
        g_tori_telem_meter[src].hooks++;
    }
}

/** A counted hook whose body is the caller's own block: call inside the
 *  block a TORI_TELEM_ON guard opened, once, so the meter sees it. */
static inline void
ToriTelemetry_Hook(enum ToriTelemetrySource src)
{
    g_tori_telem_meter[src].hooks++;
}

/** Hooks and clock reads a source's mechanism counted itself, where it
 *  cannot reach the meter (3rd/trspk's bake profile: the host hands them in
 *  once a frame). */
static inline void
ToriTelemetry_Meter(
    enum ToriTelemetrySource src,
    uint64_t hooks,
    uint64_t clock_reads)
{
    g_tori_telem_meter[src].hooks += hooks;
    g_tori_telem_meter[src].clock_reads += clock_reads;
}

/** The start of a timed span: the clock when `src` is on, 0 when it is
 *  off (and ToriTelemetry_Since then returns 0 without reading it). */
static inline uint64_t
ToriTelemetry_Now(enum ToriTelemetrySource src)
{
    if( !ToriTelemetry_On(src) )
        return 0;
    g_tori_telem_meter[src].hooks++;
    g_tori_telem_meter[src].clock_reads++;
    return ToriTelemetry_ClockUs();
}

/** Microseconds since `t0` (ToriTelemetry_Now); 0 when `src` is off or
 *  `t0` was taken while it was. */
static inline uint64_t
ToriTelemetry_Since(
    enum ToriTelemetrySource src,
    uint64_t t0)
{
    uint64_t now;

    if( !t0 || !ToriTelemetry_On(src) )
        return 0;
    g_tori_telem_meter[src].clock_reads++;
    now = ToriTelemetry_ClockUs();
    return now > t0 ? now - t0 : 0;
}

/*
 * The one output path, reached through two shared pointers that
 * ToriTelemetry_Init points at the module's sinks (telemetry.c). Through a
 * pointer, not a call, so a unit with a hook -- the world builder, a renderer
 * core -- links where the module's .c is not (a worker module, a test): there
 * the mask is 0 and nothing is ever said.
 */
typedef void (*ToriTelemetry_VLineFn)(
    enum ToriTelemetrySource src,
    char const* fmt,
    va_list ap);
typedef void (*ToriTelemetry_VEventFn)(
    enum ToriTelemetrySource src,
    char const* kind,
    char const* fmt,
    va_list ap);

static inline void
tori_telem_header_vline(
    enum ToriTelemetrySource src,
    char const* fmt,
    va_list ap)
{
    (void)src;
    vfprintf(stderr, fmt, ap);
}

static inline void
tori_telem_header_vevent(
    enum ToriTelemetrySource src,
    char const* kind,
    char const* fmt,
    va_list ap)
{
    (void)src;
    (void)kind;
    (void)fmt;
    (void)ap;
}

TORIRS_SHARED_GLOBAL ToriTelemetry_VLineFn g_tori_telem_vline = tori_telem_header_vline;
TORIRS_SHARED_GLOBAL ToriTelemetry_VEventFn g_tori_telem_vevent = tori_telem_header_vevent;

/** A line, said to the source's sinks (stderr: byte for byte). Use
 *  TORI_TELEM_LINE, which tests the source first. */
static inline void
ToriTelemetry_LineOut(
    enum ToriTelemetrySource src,
    char const* fmt,
    ...) __attribute__((format(printf, 2, 3)));

static inline void
ToriTelemetry_LineOut(
    enum ToriTelemetrySource src,
    char const* fmt,
    ...)
{
    va_list ap;
    va_start(ap, fmt);
    g_tori_telem_vline(src, fmt, ap);
    va_end(ap);
}

/** The same with a va_list. */
static inline void
ToriTelemetry_VLineOut(
    enum ToriTelemetrySource src,
    char const* fmt,
    va_list ap)
{
    g_tori_telem_vline(src, fmt, ap);
}

/** An event: `kind` and a JSON detail, to the source's sinks (the black box
 *  on the web; "kind: detail\n" on stderr where that sink is attached). Use
 *  TORI_TELEM_EVENT. */
static inline void
ToriTelemetry_EventOut(
    enum ToriTelemetrySource src,
    char const* kind,
    char const* fmt,
    ...) __attribute__((format(printf, 3, 4)));

static inline void
ToriTelemetry_EventOut(
    enum ToriTelemetrySource src,
    char const* kind,
    char const* fmt,
    ...)
{
    va_list ap;
    va_start(ap, fmt);
    g_tori_telem_vevent(src, kind, fmt, ap);
    va_end(ap);
}

#define TORI_TELEM_ON(id_) ToriTelemetry_On(TORI_TELEM_SRC_##id_)

#define TORI_TELEM_LINE(id_, ...)                                                                   \
    do                                                                                             \
    {                                                                                              \
        if( ToriTelemetry_On(TORI_TELEM_SRC_##id_) )                                               \
            ToriTelemetry_LineOut(TORI_TELEM_SRC_##id_, __VA_ARGS__);                              \
    } while( 0 )

#define TORI_TELEM_EVENT(id_, kind_, ...)                                                           \
    do                                                                                             \
    {                                                                                              \
        if( ToriTelemetry_On(TORI_TELEM_SRC_##id_) )                                               \
            ToriTelemetry_EventOut(TORI_TELEM_SRC_##id_, (kind_), __VA_ARGS__);                    \
    } while( 0 )

#else /* !TORIRS_TELEMETRY: every hook is nothing, every argument unevaluated */

static inline int
ToriTelemetry_On(enum ToriTelemetrySource src)
{
    (void)src;
    return 0;
}

static inline void
ToriTelemetry_Add(
    enum ToriTelemetrySource src,
    uint64_t* counter,
    uint64_t by)
{
    (void)src;
    (void)counter;
    (void)by;
}

static inline void
ToriTelemetry_Hook(enum ToriTelemetrySource src)
{
    (void)src;
}

static inline void
ToriTelemetry_Meter(
    enum ToriTelemetrySource src,
    uint64_t hooks,
    uint64_t clock_reads)
{
    (void)src;
    (void)hooks;
    (void)clock_reads;
}

static inline int
ToriTelemetry_Level(enum ToriTelemetrySource src)
{
    (void)src;
    return 0;
}

/* Compiled out, a debug trace's or a dump's variable is still its own
 * switch: these are developer tools, not the module's sources. */
static inline char const*
ToriTelemetry_DebugEnv(char const* name)
{
    return getenv(name);
}

static inline char const*
ToriTelemetry_DumpEnv(char const* name)
{
    return getenv(name);
}

static inline char const*
ToriTelemetry_Value(enum ToriTelemetrySource src)
{
    (void)src;
    return NULL;
}

static inline uint64_t
ToriTelemetry_Now(enum ToriTelemetrySource src)
{
    (void)src;
    return 0;
}

static inline uint64_t
ToriTelemetry_Since(
    enum ToriTelemetrySource src,
    uint64_t t0)
{
    (void)src;
    (void)t0;
    return 0;
}

#define TORI_TELEM_ON(id_) 0

/* Parsed, so a call cannot rot, and never evaluated (torirs_log.h's trick). */
#define TORI_TELEM_LINE(id_, ...)                                                                   \
    do                                                                                             \
    {                                                                                              \
        if( 0 )                                                                                    \
            (void)sizeof(printf(__VA_ARGS__));                                                     \
    } while( 0 )

#define TORI_TELEM_EVENT(id_, kind_, ...)                                                           \
    do                                                                                             \
    {                                                                                              \
        if( 0 )                                                                                    \
            (void)sizeof(printf(__VA_ARGS__) + sizeof(kind_));                                     \
    } while( 0 )

#endif /* TORIRS_TELEMETRY */

/* ---- the module: compiled either way, so callers need no #if. Compiled out,
 * each answers "off" and does nothing. ---------------------------------- */

/** Read the master, the aliases and TORIRS_TELEMETRY_ONLY / _OFF from the
 *  environment, once; zero the meter. Again on a second main() (Android). */
void
ToriTelemetry_Init(void);

/** The platform's microsecond clock (PlatformWindow_TicksUs). Until it is
 *  installed the module reads CLOCK_MONOTONIC. */
void
ToriTelemetry_SetClock(uint64_t (*clock_us)(void));

/** 1 in a build with the module, 0 in one without (TORIRS_TELEMETRY=0). */
int
ToriTelemetry_Compiled(void);

/** The runtime master. Turning it off stops every source; on, the sources
 *  that were wanted resume. */
int
ToriTelemetry_Master(void);

/** 1 when the environment set the master for this run (TORIRS_TELEMETRY,
 *  the web page's ?telemetry=0): a saved preference does not override it. */
int
ToriTelemetry_MasterFromEnvironment(void);

/** One alias's value as Init read it (TORIRS_TASKQ_STATS's path), when its
 *  source is on; NULL otherwise. A source fed by several valued aliases reads
 *  each by name (once: not for a hot path). */
char const*
ToriTelemetry_AliasValue(char const* env);

void
ToriTelemetry_SetMaster(int on);

/** One source wanted or not (kept across a master toggle). */
void
ToriTelemetry_SetSource(
    enum ToriTelemetrySource src,
    int on);

int
ToriTelemetry_SourceWanted(enum ToriTelemetrySource src);

/** The effective mask. */
uint64_t
ToriTelemetry_Mask(void);


/** The sinks attached to `src` (TORI_TELEM_SINK_*). */
unsigned
ToriTelemetry_Sinks(enum ToriTelemetrySource src);

void
ToriTelemetry_SetSinks(
    enum ToriTelemetrySource src,
    unsigned sinks);

/** The registry. */
char const*
ToriTelemetry_SourceName(enum ToriTelemetrySource src);

enum ToriTelemetryClass
ToriTelemetry_SourceClass(enum ToriTelemetrySource src);

char const*
ToriTelemetry_ClassName(enum ToriTelemetryClass klass);

/** The source called `name`, or -1. Not for a hot path. */
int
ToriTelemetry_SourceFind(char const* name);

/** Compiled for this platform. */
int
ToriTelemetry_SourceHere(enum ToriTelemetrySource src);

/** A retired id (RETIRED_<n>: its mechanism is gone, the row keeps the ids
 *  after it): listed nowhere, never on. */
int
ToriTelemetry_SourceRetired(enum ToriTelemetrySource src);

/* ---- the frame clock --------------------------------------------------- */

/** The frame loop read the clock at the frame's begin (MainPacing_FrameBegin):
 *  every reader of "when did this frame start" reads this. */
void
ToriTelemetry_FrameBegin(uint64_t now_us);

/** ...and at the end of its work, before the pacing wait (frame_post). */
void
ToriTelemetry_FrameWorkEnd(uint64_t now_us);

uint64_t
ToriTelemetry_FrameBeginUs(void);

uint64_t
ToriTelemetry_FrameWorkEndUs(void);

/* ---- the self-meter ---------------------------------------------------- */

void
ToriTelemetry_Snapshot(struct ToriTelemetrySnapshot* out);

/** Measure the per-operation costs on this machine (about 0.1 ms; once). */
void
ToriTelemetry_Calibrate(void);

void
ToriTelemetry_Costs(struct ToriTelemetryCosts* out);

/** Set the costs instead of measuring them (a test's fixed prices). */
void
ToriTelemetry_SetCosts(struct ToriTelemetryCosts const* costs);

/** Rates from `before` to `after`, priced with the calibrated costs. */
void
ToriTelemetry_Rates(
    struct ToriTelemetrySnapshot const* before,
    struct ToriTelemetrySnapshot const* after,
    struct ToriTelemetryRates* out);

/** The page's black box sent `bytes` in `posts` POSTs (web: called from
 *  torirs_telemetry.js through the export torirs_telemetry_note_upload). */
void
ToriTelemetry_NoteUpload(
    uint64_t bytes,
    uint64_t posts);

/* ---- the ring sink: the newest lines, for the agent API ----------------- */

#define TORI_TELEM_RING_LINES 32
#define TORI_TELEM_RING_LINE_MAX 160

/** The newest `max` ring lines, oldest first, each cut to the ring's width;
 *  returns how many. `out` is max * TORI_TELEM_RING_LINE_MAX bytes. */
int
ToriTelemetry_RingCopy(
    char* out,
    int max,
    int* out_src);

/* ---- the Status page and the agent API --------------------------------- */

/** The Status page's summary row from a reading: "12.3 us/f, 41 hooks,
 *  3 ev/min, 1.2 KB/min" (", up 0.4 KB" added on the web). Under 60 bytes
 *  whatever the figures: each is at most four characters ("999k", "1.2M"),
 *  each size seven ("1023 KB"). */
void
ToriTelemetry_FormatCost(
    struct ToriTelemetryRates const* rates,
    char* out,
    size_t size);

/** The same with the web's ", up" (`upload`) or without, on any platform. */
void
ToriTelemetry_FormatCostAs(
    struct ToriTelemetryRates const* rates,
    int upload,
    char* out,
    size_t size);

/** The heaviest sources that fit: "long_frame 0.80, task_runner 0.31 us". */
void
ToriTelemetry_FormatHeaviest(
    struct ToriTelemetryRates const* rates,
    char* out,
    size_t size);

/** One source's row: "0.8 us, 6.0 hooks/frame". */
void
ToriTelemetry_FormatSource(
    struct ToriTelemetryRates const* rates,
    enum ToriTelemetrySource src,
    char* out,
    size_t size);

#endif /* SRC_TELEMETRY_TELEMETRY_H */
