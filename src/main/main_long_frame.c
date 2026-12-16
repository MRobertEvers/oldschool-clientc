/*
 * The `long_frame` telemetry event: a frame that took too long, and what it
 * was doing (perf/long_frame.h keeps the counts; this judges each frame and
 * says the long ones).
 *
 * A frame is judged at the top of the NEXT one, because only then is its
 * interval known: frame i's interval runs from its start to frame i+1's
 * start, and holds the client's own work (`app`) and what the page did
 * after it -- the browser's present and compositing, a garbage collection,
 * a promise that called back into the module (`outside`).
 *
 * Long means either is over the threshold: more than two display periods
 * (the rAF cadence, MainHost::pacing.display_period), and never less than
 * 25 ms. A frame paced by a timer (the boot's drain, a hidden tab) is
 * expected to take the timer's period, so its interval is held to twice
 * that instead. A frame during which the tab was hidden is not judged on
 * its interval at all (the browser held it back), only on its work.
 *
 * Telemetry's long_frame source (perf/long_frame.h). Cost on an ordinary
 * frame with it on: no clock read of its own at the top (the frame's begin is
 * the frame loop's, ToriTelemetry_FrameBeginUs), one at the end, two
 * compares, a 1.4 KB memset and one call into the page (so it can start its
 * own per-frame tallies). Off: a branch.
 * The event -- the only string built -- is made on a long frame only, at
 * most LONG_FRAME_BURST in a row and LONG_FRAME_PER_S a second after that,
 * and LONG_FRAME_CAP a session; every one not sent is counted in the next
 * one's `dropped`. A stall (LONG_FRAME_STALL_US) is sent whatever the rate
 * and the cap say, up to LONG_FRAME_STALL_CAP of them.
 *
 * A WORLD REBUILD'S WINDOW (the background job's frames from its start to
 * its present, and LONG_FRAME_RB_AFTER after): every frame whose own work is
 * over a 60 Hz frame (LONG_FRAME_RB_OVER_US, 16.7 ms) is sent, on a budget of
 * its own (LONG_FRAME_RB_SENT a window, LONG_FRAME_RB_SESSION a session),
 * with `rbw` saying where it fell (before | commit | after). When the window
 * ends, ONE `world_job_summary` event says the rebuild: how it was decided
 * (staged or in place and the gate, threaded or why not), its frames to the
 * present, the frames over 16.7 ms, the worst with its top phase, and the
 * tracked heap's and the GPU world's start and peak (main_rebuild_summary).
 * TORIRS_LONG_FRAME_OVER_MS=<ms> sends every frame over that much work
 * anywhere (a loc-change burst), at the ordinary rate; a measurement switch.
 */
#include "main/main_internal.h"

#include "engine/world_builder/world_rebuild_job.h"
#include "mem/torirs_mem.h"
#include "perf/long_frame.h"
#include "toridraw_scene.h"
#include "platform/platform_web_telemetry.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if TORIRS_LONG_FRAME

/* The events a session may send, and the rate after a burst. */
#define LONG_FRAME_CAP 300
#define LONG_FRAME_BURST 20
#define LONG_FRAME_PER_S 4
/* A stall: a frame this long is what a player calls lag, and the page's own
 * `stall` event (torirs_telemetry.js STALL_RECORD_MS) says only that it
 * happened. Its long_frame is the one that names the phase, so it is sent
 * past the session cap and the rate, on a budget of its own. The cap had
 * been spent five minutes before the seven 427..458 ms stalls of the live
 * world's iPhone session of 2026-12-13 (1d23692197ead745: 300 sent, 167
 * dropped), and none of them said what it was doing. */
#define LONG_FRAME_STALL_US 250000u
#define LONG_FRAME_STALL_CAP 100
/* The floor and the multiple of the display period. */
#define LONG_FRAME_FLOOR_US 25000u
#define LONG_FRAME_PERIODS 2u
/* How many phases and asset kinds an event names. */
#define LONG_FRAME_TOP_PHASES 6
/* A rebuild's window: over a 60 Hz frame of work is a dropped frame; the
 * events a window and a session may send for it; the frames after the
 * present the window still counts. */
#define LONG_FRAME_RB_OVER_US 16667u
#define LONG_FRAME_RB_SENT 40
#define LONG_FRAME_RB_SESSION 600
#define LONG_FRAME_RB_AFTER 10

/* JSON keys of enum LongFrameCount, in order. */
static char const* const k_long_frame_count_keys[] = {
    "pk", "cs2", "cs2_ops", "arc", "arc_kb", "arc_res", "ref", "steps", "io", "io_held", "cs2_ms", "arc_ms", "ref_ms",
    "steps_ms", "io_ms", "io_call_ms",
};

struct MainLongFrame
{
    uint64_t boot_us;
    uint64_t start_us;    /* the frame being kept */
    uint64_t work_end_us; /* ...and the end of its callback, 0 if it never got there */
    int sent;
    /* Of `sent`, the stalls sent on their own budget (LONG_FRAME_STALL_CAP). */
    int stall_sent;
    /* Long frames not sent (the rate or the cap), this session. */
    int dropped;
    int dropped_said;
    uint64_t dropped_said_us;
    uint64_t tokens_at_us;
    int tokens;
    long frames;
    char line[1024];
    struct MainHost* host;
    /* The job was pending at the end of the frame being kept, and of the one
     * before it (the frame a job ends in is pending at its start). */
    int pending_end;
    int pending_before;
    /* TORIRS_LONG_FRAME_OVER_MS, in us (0: not set). */
    uint64_t over_us;
    /* Rebuild-window events sent this session. */
    int rb_session_sent;
    struct MainRebuildWindow
    {
        int open;
        int after_left;
        int frames;          /* job start to present, the commit frame included */
        int after_frames;
        int over;            /* frames over LONG_FRAME_RB_OVER_US, all of the window */
        int over_before;
        int over_after;
        int sent;
        int restarts;        /* another job began inside the window */
        uint64_t start_us;
        uint64_t present_us;
        uint64_t worst_us;
        char const* worst_at;
        char worst_ph[32];
        uint64_t worst_ph_us;
        uint64_t heap_start;
        uint64_t heap_peak;
        uint64_t gpu_start;
        uint64_t gpu_peak;
        uint64_t commit_us;  /* the commit frame's work */
    } rb;
};

static struct MainLongFrame g_main_long_frame;

_Static_assert(ASSET_KIND_COUNT <= LONG_FRAME_ASSET_KINDS, "LongFrameNow::assets holds every AssetKind");
_Static_assert(sizeof(k_long_frame_count_keys) / sizeof(k_long_frame_count_keys[0]) == LONG_FRAME_COUNT_MAX,
    "a JSON key for every LongFrameCount");

#if defined(TORIRS_PLATFORM_WEB)
/* torirs_telemetry.js: the page's own per-frame tallies (GL uploads, the
 * store's writes) start again here. No allocation on the JS side either. */
// clang-format off
EM_JS(void, long_frame_page_begin, (void), {
    if( typeof window !== 'undefined' && typeof window.__torirs_lf_begin === 'function' )
        window.__torirs_lf_begin();
});
// clang-format on
#endif

static int
long_frame_take_token(
    struct MainLongFrame* lf,
    uint64_t now_us)
{
    uint64_t const per_us = 1000000u / LONG_FRAME_PER_S;

    if( lf->sent - lf->stall_sent - lf->rb_session_sent >= LONG_FRAME_CAP )
        return 0;
    if( lf->tokens_at_us == 0 )
    {
        lf->tokens = LONG_FRAME_BURST;
        lf->tokens_at_us = now_us;
    }
    while( lf->tokens < LONG_FRAME_BURST && now_us - lf->tokens_at_us >= per_us )
    {
        lf->tokens++;
        lf->tokens_at_us += per_us;
    }
    if( lf->tokens >= LONG_FRAME_BURST )
        lf->tokens_at_us = now_us;
    if( lf->tokens == 0 )
        return 0;
    lf->tokens--;
    return 1;
}

struct LongFramePhase
{
    char const* name;
    uint64_t us;
};

/* The frame's spans by name (a name marked twice, a second tick's
 * tick_pump, is summed), longest first. Returns how many. */
static int
long_frame_phases(
    struct LongFrameNow const* now,
    uint64_t start_us,
    struct LongFramePhase* out,
    int out_max)
{
    int n = 0;
    uint64_t prev = start_us;

    for( int i = 0; i < now->marks; i++ )
    {
        uint64_t const at = now->mark_us[i];
        uint64_t const us = at > prev ? at - prev : 0;
        int j;

        prev = at;
        for( j = 0; j < n; j++ )
        {
            if( out[j].name == now->mark_name[i] || strcmp(out[j].name, now->mark_name[i]) == 0 )
                break;
        }
        if( j == n )
        {
            if( n == out_max )
                continue;
            out[n].name = now->mark_name[i];
            out[n].us = 0;
            n++;
        }
        out[j].us += us;
    }
    /* Insertion sort: a few dozen at most, once per long frame. */
    for( int i = 1; i < n; i++ )
    {
        struct LongFramePhase const p = out[i];
        int j = i - 1;
        while( j >= 0 && out[j].us < p.us )
        {
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = p;
    }
    return n;
}

static char const*
long_frame_rebuild(struct App const* app)
{
    if( !WorldRebuildJob_Pending(&app->world_job) )
        return NULL;
    switch( WorldRebuildJob_Phase(&app->world_job) )
    {
    case WORLD_REBUILD_JOB_GATHER:
        return "gather";
    case WORLD_REBUILD_JOB_STAGE:
        return "stage";
    default:
        return "pending";
    }
}

/* To the source's sinks: the page's black box on the web, "kind: line" on
 * stderr elsewhere (TORIRS_LONG_FRAME_LOG). */
static void
long_frame_emit(
    char const* kind,
    char const* line)
{
    ToriTelemetry_EventOut(TORI_TELEM_SRC_LONG_FRAME, kind, "%s", line);
}

#define LF_PUT(...)                                                                                \
    do                                                                                             \
    {                                                                                              \
        if( used < cap )                                                                           \
            used += (size_t)snprintf(lf->line + used, cap - used, __VA_ARGS__);                    \
    } while( 0 )

static void
long_frame_send(
    struct MainHost* host,
    struct MainLongFrame* lf,
    uint64_t now_us,
    uint64_t interval_us,
    uint64_t app_us,
    uint64_t threshold_us,
    uint64_t period_us,
    int paced_timer_ms,
    int hidden,
    char const* rbw)
{
    struct LongFrameNow const* now = &g_long_frame;
    struct LongFramePhase phases[LONG_FRAME_MARKS];
    size_t const cap = sizeof(lf->line);
    size_t used = 0;
    int phase_count;
    char const* rebuild;

    phase_count = long_frame_phases(now, lf->start_us, phases, LONG_FRAME_MARKS);
    LF_PUT("{\"n\":%d,\"t0\":%.1f,\"iv\":%.1f,\"app\":%.1f,\"out\":%.1f,\"thr\":%.1f,\"per\":%.1f",
        lf->sent + 1, (double)lf->start_us / 1000.0, (double)interval_us / 1000.0, (double)app_us / 1000.0,
        (double)(interval_us > app_us ? interval_us - app_us : 0) / 1000.0, (double)threshold_us / 1000.0,
        (double)period_us / 1000.0);
    if( paced_timer_ms > 0 )
        LF_PUT(",\"timer\":%d", paced_timer_ms);
    if( hidden )
        LF_PUT(",\"hidden\":1");
    /* Phases: every span of 0.1 ms or more, up to six, longest first. */
    LF_PUT(",\"ph\":{");
    for( int i = 0, put = 0; i < phase_count && put < LONG_FRAME_TOP_PHASES; i++ )
    {
        if( phases[i].us < 100 )
            break;
        LF_PUT("%s\"%s\":%.1f", put ? "," : "", phases[i].name, (double)phases[i].us / 1000.0);
        put++;
    }
    LF_PUT("}");
    if( now->marks_overflowed )
        LF_PUT(",\"marks_cut\":1");
    for( int c = 0; c < LONG_FRAME_COUNT_MAX; c++ )
    {
        uint64_t v = now->count[c];
        if( c >= LONG_FRAME_CS2_US )
        {
            /* Times: in ms, and only from a tenth of one. */
            if( v >= 100 )
                LF_PUT(",\"%s\":%.1f", k_long_frame_count_keys[c], (double)v / 1000.0);
            continue;
        }
        if( c == LONG_FRAME_ARCHIVE_BYTES )
            v /= 1024u;
        if( v )
            LF_PUT(",\"%s\":%llu", k_long_frame_count_keys[c], (unsigned long long)v);
    }
    {
        int any = 0;
        for( int k = 0; k < LONG_FRAME_ASSET_KINDS && k < ASSET_KIND_COUNT; k++ )
        {
            if( !now->assets[k] )
                continue;
            LF_PUT("%s\"%s\":%u", any ? "," : ",\"ld\":{", Assets_Policy((enum AssetKind)k)->name,
                (unsigned)now->assets[k]);
            any = 1;
        }
        if( any )
            LF_PUT("}");
    }
    if( now->task_max_us[0] )
        LF_PUT(",\"task\":\"%s\",\"task_ms\":%.1f", now->task_max_name[0][0] ? now->task_max_name[0] : "?",
            (double)now->task_max_us[0] / 1000.0);
    if( now->task_max_us[1] >= 1000 )
        LF_PUT(",\"inner\":\"%s\",\"inner_ms\":%.1f", now->task_max_name[1][0] ? now->task_max_name[1] : "?",
            (double)now->task_max_us[1] / 1000.0);
    rebuild = long_frame_rebuild(&host->app);
    if( rebuild )
        LF_PUT(",\"rb\":\"%s\"", rebuild);
    if( rbw )
        LF_PUT(",\"rbw\":\"%s\"", rbw);
    LF_PUT(",\"up_s\":%.1f", (double)(now_us - lf->boot_us) / 1e6);
    if( g_long_frame_login_us )
        LF_PUT(",\"login_s\":%.1f", (double)(now_us - g_long_frame_login_us) / 1e6);
    if( lf->dropped )
        LF_PUT(",\"dropped\":%d", lf->dropped);
    lf->dropped_said = lf->dropped;
    LF_PUT("}");
    if( used >= cap )
    {
        /* Never expected (about 600 bytes at most); a cut line is not JSON,
         * so say only that it happened. */
        snprintf(lf->line, cap, "{\"n\":%d,\"iv\":%.1f,\"app\":%.1f,\"cut\":1}", lf->sent + 1,
            (double)interval_us / 1000.0, (double)app_us / 1000.0);
    }
    lf->sent++;
    long_frame_emit("long_frame", lf->line);
}

/* Past the cap nothing more is sent, but how many were left out is: at most
 * once a minute, and only when it changed. */
static void
long_frame_say_dropped(
    struct MainLongFrame* lf,
    uint64_t now_us)
{
    char line[64];

    if( lf->sent - lf->stall_sent - lf->rb_session_sent < LONG_FRAME_CAP || lf->dropped == lf->dropped_said )
        return;
    if( lf->dropped_said_us != 0 && now_us - lf->dropped_said_us < 60000000u )
        return;
    lf->dropped_said = lf->dropped;
    lf->dropped_said_us = now_us;
    snprintf(line, sizeof(line), "{\"dropped\":%d,\"cap\":%d}", lf->dropped, LONG_FRAME_CAP);
    long_frame_emit("long_frame_dropped", line);
}

/* The tracked heap and the GPU world now (the memory tree's process total;
 * the drawn and staged zones' filled bytes, as the renderer last said). */
static void
main_rebuild_sample(
    struct MainHost* host,
    uint64_t* out_heap,
    uint64_t* out_gpu)
{
    intptr_t const live = ToriMem_LiveTotal();
    uint64_t cap;

    *out_heap = live > 0 ? (uint64_t)live : 0u;
    *out_gpu = 0u;
    if( host->app.scene )
        ToriDraw_SceneStageGpu(host->app.scene, out_gpu, &cap);
}

/* The rebuild's one line (world_job_summary), as its window ends. */
static void
main_rebuild_summary(
    struct MainHost* host,
    struct MainLongFrame* lf)
{
    struct MainRebuildWindow const* rb = &lf->rb;
    struct WorldRebuildJob const* job = &host->app.world_job;
    char line[900];
    char const* end = job->ended == WORLD_REBUILD_JOB_ENDED_COMMITTED   ? "committed"
                      : job->ended == WORLD_REBUILD_JOB_ENDED_CANCELLED ? "cancelled"
                                                                         : "pending";
    char const* gate = WorldRebuildJob_StageGateName((enum WorldRebuildStageGate)job->stage_gate);

    /* Built in place for a reason no gate names: the worker refused the
     * scene's size, the store lacked a record. */
    if( job->stage_crowded && job->stage_gate == WORLD_REBUILD_STAGE_FITS )
        gate = "other";
    snprintf(line, sizeof(line),
        "{\"zone\":\"%d,%d\",\"end\":\"%s\",\"outcome\":\"%s\",\"gate\":\"%s\",\"threaded\":%d,"
        "\"thread_why\":\"%s\",\"swap\":\"%s\",\"prep_frames\":%d,\"frames\":%d,\"ms\":%.1f,\"after\":%d,"
        "\"over16\":%d,\"over16_before\":%d,\"over16_after\":%d,\"commit_ms\":%.1f,\"worst_ms\":%.1f,"
        "\"worst_at\":\"%s\",\"worst_ph\":\"%s\",\"worst_ph_ms\":%.1f,\"heap_start_mb\":%.1f,"
        "\"heap_peak_mb\":%.1f,\"gpu_start_mb\":%.1f,\"gpu_peak_mb\":%.1f,\"restarts\":%d,\"sent\":%d}",
        job->zone_x, job->zone_z, end, job->stage_crowded ? "in_place" : "staged",
        job->stage_crowded ? gate : "fits", job->threaded && !job->thread_abandoned ? 1 : 0,
        job->thread_why ? job->thread_why : "",
        WorldRebuildJob_SwapName((enum WorldRebuildSwap)host->app.rebuild_window.swap), job->prep_frames,
        rb->frames, rb->present_us > rb->start_us ? (double)(rb->present_us - rb->start_us) / 1000.0 : 0.0,
        rb->after_frames, rb->over, rb->over_before, rb->over_after, (double)rb->commit_us / 1000.0,
        (double)rb->worst_us / 1000.0, rb->worst_at ? rb->worst_at : "", rb->worst_ph,
        (double)rb->worst_ph_us / 1000.0, (double)rb->heap_start / 1048576.0, (double)rb->heap_peak / 1048576.0,
        (double)rb->gpu_start / 1048576.0, (double)rb->gpu_peak / 1048576.0, rb->restarts, rb->sent);
    long_frame_emit("world_job_summary", line);
}

/* Where the frame being judged falls in a rebuild's window: "before" (the
 * job pending at its end: the frame it started in and every one to the
 * commit), "commit" (pending at its start, not at its end: the swap and the
 * finish, or a cancel), "after" (the window's frames after the present), or
 * NULL outside a window. Opens, advances and closes the window. */
static char const*
main_rebuild_window_frame(
    struct MainHost* host,
    struct MainLongFrame* lf,
    uint64_t app_us)
{
    struct MainRebuildWindow* rb = &lf->rb;
    struct WorldRebuildJob const* job = &host->app.world_job;
    char const* at;

    if( lf->pending_end )
    {
        at = "before";
        if( rb->open && rb->after_left > 0 )
        {
            /* A new job inside the frames after the last one's present: that
             * one is said as far as it got, and this one opens. */
            main_rebuild_summary(host, lf);
            rb->open = 0;
        }
        if( !rb->open )
        {
            memset(rb, 0, sizeof(*rb));
            rb->open = 1;
            rb->start_us = lf->start_us;
            main_rebuild_sample(host, &rb->heap_start, &rb->gpu_start);
            if( job->heap_at_start )
                rb->heap_start = job->heap_at_start;
            rb->heap_peak = rb->heap_start;
            rb->gpu_peak = rb->gpu_start;
        }
        else if( !lf->pending_before )
            rb->restarts++;
        rb->frames++;
    }
    else if( lf->pending_before && rb->open )
    {
        at = "commit";
        rb->frames++;
        rb->present_us = lf->start_us + app_us;
        rb->commit_us = app_us;
        rb->after_left = LONG_FRAME_RB_AFTER;
        if( job->heap_both > rb->heap_peak )
            rb->heap_peak = job->heap_both;
    }
    else if( rb->open && rb->after_left > 0 )
    {
        at = "after";
        rb->after_frames++;
        rb->after_left--;
    }
    else
        return NULL;
    if( app_us > LONG_FRAME_RB_OVER_US )
    {
        rb->over++;
        rb->over_before += at[0] == 'b' ? 1 : 0;
        rb->over_after += at[0] == 'a' ? 1 : 0;
    }
    if( app_us > rb->worst_us )
    {
        struct LongFramePhase phases[LONG_FRAME_MARKS];
        int const n = long_frame_phases(&g_long_frame, lf->start_us, phases, LONG_FRAME_MARKS);

        rb->worst_us = app_us;
        rb->worst_at = at;
        rb->worst_ph[0] = '\0';
        rb->worst_ph_us = 0;
        if( n > 0 )
        {
            snprintf(rb->worst_ph, sizeof(rb->worst_ph), "%s", phases[0].name);
            rb->worst_ph_us = phases[0].us;
        }
    }
    return at;
}

/* After the window's frame was judged: the window's last frame says it. */
static void
main_rebuild_window_close(
    struct MainHost* host,
    struct MainLongFrame* lf,
    char const* at)
{
    if( at && at[0] == 'a' && lf->rb.after_left == 0 )
    {
        main_rebuild_summary(host, lf);
        lf->rb.open = 0;
    }
}

void
MainLongFrame_Begin(struct MainHost* host)
{
    struct MainLongFrame* lf = &g_main_long_frame;
    uint64_t now_us;
    uint64_t period_us = 16667u;
    int paced_timer_ms = 0;

    assert(host);
    if( !LongFrame_On() )
    {
        /* Turned on later: its first frame is not judged against this one. */
        lf->start_us = 0;
        lf->work_end_us = 0;
        return;
    }
    /* The frame's begin, as the frame loop read it (MainPacing_FrameBegin). */
    now_us = ToriTelemetry_FrameBeginUs();
#if defined(TORIRS_PLATFORM_WEB)
    if( host->pacing.display_period.estimate_us )
        period_us = host->pacing.display_period.estimate_us;
    if( host->pacing.paced_mode != EM_TIMING_RAF )
        paced_timer_ms = host->pacing.paced_value > 0 ? host->pacing.paced_value : 0;
#endif
    if( lf->boot_us == 0 )
    {
        char const* over = getenv("TORIRS_LONG_FRAME_OVER_MS");

        lf->boot_us = now_us;
        lf->over_us = over && over[0] ? (uint64_t)(atof(over) * 1000.0) : 0u;
    }
    lf->host = host;
    lf->frames++;
    if( lf->start_us != 0 && now_us > lf->start_us )
    {
        uint64_t const interval_us = now_us - lf->start_us;
        uint64_t const end_us = lf->work_end_us ? lf->work_end_us : now_us;
        uint64_t const app_us = end_us > lf->start_us ? end_us - lf->start_us : 0;
        uint64_t threshold_us = LONG_FRAME_PERIODS * period_us;
        uint64_t interval_threshold_us;
        int const hidden = g_long_frame.hidden;
        char const* const rbw = main_rebuild_window_frame(host, lf, app_us);
        int const over = lf->over_us > 0u && app_us > lf->over_us;

        if( threshold_us < LONG_FRAME_FLOOR_US )
            threshold_us = LONG_FRAME_FLOOR_US;
        interval_threshold_us = threshold_us;
        /* The callback that ends this interval was scheduled by the mode the
         * last frame left (MainPacing_WebPaceNextFrame), read before this
         * frame changes it. */
        if( paced_timer_ms > 0 && (uint64_t)paced_timer_ms * 1000u * LONG_FRAME_PERIODS > threshold_us )
            interval_threshold_us = (uint64_t)paced_timer_ms * 1000u * LONG_FRAME_PERIODS;
        if( app_us > threshold_us || (!hidden && interval_us > interval_threshold_us) || over )
        {
            /* A hidden tab's interval is the browser's, not a stall. */
            int const stall = !hidden && (app_us >= LONG_FRAME_STALL_US || interval_us >= LONG_FRAME_STALL_US) &&
                              lf->stall_sent < LONG_FRAME_STALL_CAP;

            if( stall )
            {
                lf->stall_sent++;
                long_frame_send(host, lf, now_us, interval_us, app_us, threshold_us, period_us, paced_timer_ms,
                    hidden, rbw);
            }
            else if( long_frame_take_token(lf, now_us) )
                long_frame_send(host, lf, now_us, interval_us, app_us, threshold_us, period_us, paced_timer_ms,
                    hidden, rbw);
            else
            {
                lf->dropped++;
                long_frame_say_dropped(lf, now_us);
            }
        }
        else if( rbw && app_us > LONG_FRAME_RB_OVER_US && lf->rb.sent < LONG_FRAME_RB_SENT &&
                 lf->rb_session_sent < LONG_FRAME_RB_SESSION )
        {
            /* Over a 60 Hz frame inside a rebuild's window: sent on the
             * window's own budget. */
            lf->rb.sent++;
            lf->rb_session_sent++;
            long_frame_send(host, lf, now_us, interval_us, app_us, threshold_us, period_us, paced_timer_ms, hidden,
                rbw);
        }
        main_rebuild_window_close(host, lf, rbw);
    }
    LongFrame_FrameReset();
#if defined(TORIRS_PLATFORM_WEB)
    long_frame_page_begin();
#endif
    lf->start_us = now_us;
    lf->work_end_us = 0;
}

void
MainLongFrame_End(void)
{
    struct MainLongFrame* lf = &g_main_long_frame;

    if( !LongFrame_On() )
        return;
    lf->work_end_us = ToriTelemetry_Now(TORI_TELEM_SRC_LONG_FRAME);
    if( !lf->host )
        return;
    lf->pending_before = lf->pending_end;
    lf->pending_end = WorldRebuildJob_Pending(&lf->host->app.world_job);
    /* The window's memory, at each of its frames' ends (the commit's
     * two-scene moment is the job's own reading, heap_both). */
    if( lf->pending_end || lf->rb.open )
    {
        uint64_t heap;
        uint64_t gpu;

        main_rebuild_sample(lf->host, &heap, &gpu);
        if( heap > lf->rb.heap_peak )
            lf->rb.heap_peak = heap;
        if( gpu > lf->rb.gpu_peak )
            lf->rb.gpu_peak = gpu;
    }
}

#endif /* TORIRS_LONG_FRAME */
