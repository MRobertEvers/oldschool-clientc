/*
 * The telemetry module (telemetry/telemetry.h): the switches, the aliases, the
 * one output path and the self-meter.
 *
 * Built twice by `make -C src test-telemetry`: once with the module
 * (TORIRS_TELEMETRY=1) and once without (TORIRS_TELEMETRY=0), where every hook
 * must be nothing -- not run, its arguments not evaluated, no clock read.
 *
 * The rules worth a test:
 *   - the master off means NO hook runs and NO clock is read, whatever the
 *     sources wanted; on again, the wanted sources resume;
 *   - each alias keeps the rule of the site it replaced (TORIRS_REBUILD_TIMING
 *     "0" is off, "2" is level 2 and turns on the GL census and io_budget it
 *     always fed);
 *   - TORIRS_TELEMETRY_ONLY / _OFF name sources, and a name that is not one
 *     is said rather than measuring nothing silently;
 *   - a line reaches stderr byte for byte, a line longer than the buffer
 *     included, and an event as "kind: detail";
 *   - the meter counts hooks, clock reads, bytes and events, and the rates
 *     price them with the costs;
 *   - the Status page's rows are exactly these strings.
 *
 *   make -C src test-telemetry
 */
#include "telemetry/telemetry.h"
#include "task/task_runner_telemetry.h"
#include "perf/long_frame.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_failures;

#define CHECK(condition, ...)                                                                      \
    do                                                                                             \
    {                                                                                              \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static uint64_t g_fake_now = 1000;
static int g_clock_reads;

static uint64_t
fake_clock(void)
{
    g_clock_reads++;
    g_fake_now += 10;
    return g_fake_now;
}

static int g_evaluated;

static int __attribute__((unused))
evaluated(int v)
{
    g_evaluated++;
    return v;
}

static void
clear_env(void)
{
    static char const* const names[] = {
        "TORIRS_TELEMETRY", "TORIRS_TELEMETRY_ONLY", "TORIRS_TELEMETRY_OFF", "TORIRS_REBUILD_TIMING",
        "TORIRS_SCAN_METER_TRACE", "TORIRS_TASKQ_STATS", "TORIRS_LONG_FRAME_LOG", "TORIRS_FPS_REPORT",
        "TORIRS_HOTKEY_DEBUG", "TORIRS_EDITOR_FRAME_STATS", "TORIRS_LONG_FRAME_LOG",
    };
    for( size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++ )
        unsetenv(names[i]);
}

#if TORIRS_TELEMETRY

/* Everything written to stderr while `fn` runs. */
static size_t
capture_stderr(
    void (*fn)(void),
    char* out,
    size_t size)
{
    FILE* f = tmpfile();
    int saved;
    size_t n;

    if( !f )
    {
        CHECK(0, "tmpfile");
        return 0;
    }
    fflush(stderr);
    saved = dup(fileno(stderr));
    dup2(fileno(f), fileno(stderr));
    fn();
    fflush(stderr);
    dup2(saved, fileno(stderr));
    close(saved);
    rewind(f);
    n = fread(out, 1, size - 1, f);
    out[n] = '\0';
    fclose(f);
    return n;
}

static void
say_line(void)
{
    TORI_TELEM_LINE(SCAN_METER, "uitree: steady frames are walking the whole tree %.1f times each (%u scans)\n", 2.5,
        7u);
}

static char g_long_text[3000];

static void
say_long_line(void)
{
    TORI_TELEM_LINE(SCAN_METER, "queue_contract: loop %s\n", g_long_text);
}

static void
say_event(void)
{
    ToriTelemetry_SetSinks(TORI_TELEM_SRC_WORLD_WATCH, TORI_TELEM_SINK_EVENT_STDERR);
    TORI_TELEM_EVENT(WORLD_WATCH, "gpu_frame_black", "{\"frames\":%d}", 10);
}

static void
say_unknown_name(void)
{
    setenv("TORIRS_TELEMETRY_OFF", "fps,no_such_source", 1);
    ToriTelemetry_Init();
    unsetenv("TORIRS_TELEMETRY_OFF");
}

static void
test_defaults(void)
{
    clear_env();
    ToriTelemetry_Init();
    CHECK(ToriTelemetry_Compiled() == 1, "compiled");
    CHECK(ToriTelemetry_Master() == 1, "master on by default");
    CHECK(!ToriTelemetry_MasterFromEnvironment(), "with no variable, a saved preference may set the master");
    CHECK(TORI_TELEM_ON(SELF), "the self-meter is on by default");
    CHECK(TORI_TELEM_ON(SCAN_METER), "the scan meter's report is on by default");
    CHECK(TORI_TELEM_ON(CLIENT_MONITOR), "the client monitor is on by default");
    CHECK(!TORI_TELEM_ON(REBUILD_TIMING), "rebuild timing is off by default");
    CHECK(!TORI_TELEM_ON(FPS), "the fps line is off by default");
#if defined(__EMSCRIPTEN__)
    CHECK(TORI_TELEM_ON(LONG_FRAME), "long_frame on by default on the web");
#else
    CHECK(!TORI_TELEM_ON(LONG_FRAME), "long_frame off by default natively");
    CHECK(!TORI_TELEM_ON(BLACKBOX), "the black box is not compiled natively");
#endif
    CHECK(ToriTelemetry_Level(TORI_TELEM_SRC_SCAN_METER) == 0, "a source on by default has no level: only an alias gives one");
    CHECK(ToriTelemetry_SourceFind("rebuild_timing") == TORI_TELEM_SRC_REBUILD_TIMING, "find by name");
    CHECK(ToriTelemetry_SourceFind("nope") == -1, "an unknown name is -1");
    CHECK(strcmp(ToriTelemetry_SourceName(TORI_TELEM_SRC_GL_CENSUS), "gl_census") == 0, "name");
    CHECK(ToriTelemetry_SourceClass(TORI_TELEM_SRC_WORLD_WATCH) == TORI_TELEM_WATCHDOG, "class");
    CHECK(strcmp(ToriTelemetry_ClassName(TORI_TELEM_SCOPE), "scope") == 0, "class name");
}

static void
test_master_off(void)
{
    uint64_t counter = 0;
    uint64_t t0;

    clear_env();
    setenv("TORIRS_TELEMETRY", "0", 1);
    setenv("TORIRS_REBUILD_TIMING", "1", 1);
    ToriTelemetry_Init();
    ToriTelemetry_SetClock(fake_clock);
    g_clock_reads = 0;
    g_evaluated = 0;
    CHECK(ToriTelemetry_Master() == 0, "TORIRS_TELEMETRY=0 is the master off");
    CHECK(ToriTelemetry_MasterFromEnvironment(), "and the environment wins over a saved preference");
    CHECK(ToriTelemetry_Mask() == 0, "the effective mask is 0 with the master off");
    CHECK(ToriTelemetry_SourceWanted(TORI_TELEM_SRC_REBUILD_TIMING), "the wanted bit is kept");
    ToriTelemetry_Add(TORI_TELEM_SRC_REBUILD_TIMING, &counter, 5);
    t0 = ToriTelemetry_Now(TORI_TELEM_SRC_REBUILD_TIMING);
    CHECK(counter == 0, "a counter does not move with the master off");
    CHECK(t0 == 0, "a scope begins at 0 with the master off");
    CHECK(ToriTelemetry_Since(TORI_TELEM_SRC_REBUILD_TIMING, 12345) == 0, "a scope ends at 0");
    TORI_TELEM_LINE(SCAN_METER, "x %d\n", evaluated(1));
    CHECK(g_clock_reads == 0, "no clock read with the master off (%d)", g_clock_reads);
    CHECK(g_evaluated == 0, "a line's arguments are not evaluated with the master off");
    CHECK(ToriTelemetry_Level(TORI_TELEM_SRC_REBUILD_TIMING) == 0, "no level with the master off");

    /* On again: the wanted sources resume, the alias's level with them. */
    ToriTelemetry_SetMaster(1);
    CHECK(TORI_TELEM_ON(REBUILD_TIMING), "the master on restores the wanted source");
    ToriTelemetry_Add(TORI_TELEM_SRC_REBUILD_TIMING, &counter, 5);
    CHECK(counter == 5, "the counter moves");
    t0 = ToriTelemetry_Now(TORI_TELEM_SRC_REBUILD_TIMING);
    CHECK(t0 != 0 && g_clock_reads == 1, "a scope reads the clock once at its start");
    CHECK(ToriTelemetry_Since(TORI_TELEM_SRC_REBUILD_TIMING, t0) == 10, "and once at its end");
    ToriTelemetry_SetMaster(0);
    CHECK(!TORI_TELEM_ON(REBUILD_TIMING), "the toggle turns it off again");
    clear_env();
}

static void
test_aliases(void)
{
    clear_env();
    setenv("TORIRS_REBUILD_TIMING", "2", 1);
    setenv("TORIRS_SCAN_METER_TRACE", "2", 1);
    setenv("TORIRS_TASKQ_STATS", "/tmp/taskq.tsv", 1);
    setenv("TORIRS_FPS_REPORT", "", 1);
    setenv("TORIRS_HOTKEY_DEBUG", "0", 1);
    ToriTelemetry_Init();
    CHECK(TORI_TELEM_ON(REBUILD_TIMING), "TORIRS_REBUILD_TIMING=2 turns rebuild timing on");
    CHECK(ToriTelemetry_Level(TORI_TELEM_SRC_REBUILD_TIMING) == 2, "at level 2 (the unit timing)");
    CHECK(TORI_TELEM_ON(GL_CENSUS), "and the GL census report it always gated");
    CHECK(TORI_TELEM_ON(IO_BUDGET), "and io_budget");
    CHECK(ToriTelemetry_Level(TORI_TELEM_SRC_SCAN_METER) == 2, "TORIRS_SCAN_METER_TRACE=2 is level 2");
    CHECK(TORI_TELEM_ON(TASK_PROFILE), "TORIRS_TASKQ_STATS turns task profiling on");
    CHECK(ToriTelemetry_Value(TORI_TELEM_SRC_TASK_PROFILE) &&
              strcmp(ToriTelemetry_Value(TORI_TELEM_SRC_TASK_PROFILE), "/tmp/taskq.tsv") == 0,
        "and keeps its path");
    CHECK(TORI_TELEM_ON(FPS), "TORIRS_FPS_REPORT set at all, empty included, is on (getenv != NULL)");
    CHECK(!TORI_TELEM_ON(HOTKEY), "TORIRS_HOTKEY_DEBUG=0 is off");

    /* The debug-trace and dump families: on when one of theirs is set, and a
     * variable of theirs is read only then; an alias ending in _TRACE is its
     * own source's, not the family's. */
    clear_env();
    setenv("TORIRS_PACER_TRACE", "1", 1);
    ToriTelemetry_Init();
    CHECK(!TORI_TELEM_ON(DEBUG_TRACE), "an alias ending in _TRACE does not turn the debug family on");
    setenv("TORIRS_CHROME_DEBUG", "1", 1);
    CHECK(ToriTelemetry_DebugEnv("TORIRS_CHROME_DEBUG") == NULL, "the family off: its variable is not read");
    ToriTelemetry_Init();
    CHECK(TORI_TELEM_ON(DEBUG_TRACE), "TORIRS_CHROME_DEBUG set turns the debug family on");
    CHECK(ToriTelemetry_DebugEnv("TORIRS_CHROME_DEBUG") && ToriTelemetry_DebugEnv("TORIRS_CHROME_DEBUG")[0] == '1',
        "and its value is read");
    CHECK(!TORI_TELEM_ON(EXIT_DUMP), "the dump family stays off");
    setenv("TORIRS_DUMP_TREE_EXIT", "1", 1);
    ToriTelemetry_Init();
    CHECK(TORI_TELEM_ON(EXIT_DUMP) && ToriTelemetry_DumpEnv("TORIRS_DUMP_TREE_EXIT"), "a dump variable turns its family on");
    ToriTelemetry_SetMaster(0);
    CHECK(ToriTelemetry_DebugEnv("TORIRS_CHROME_DEBUG") == NULL, "and the master off reads none");
    unsetenv("TORIRS_CHROME_DEBUG");
    unsetenv("TORIRS_DUMP_TREE_EXIT");
    unsetenv("TORIRS_PACER_TRACE");

    clear_env();
    setenv("TORIRS_REBUILD_TIMING", "0", 1);
    ToriTelemetry_Init();
    CHECK(!TORI_TELEM_ON(REBUILD_TIMING), "TORIRS_REBUILD_TIMING=0 is off");
    CHECK(!TORI_TELEM_ON(GL_CENSUS), "and leaves the census report off");

    clear_env();
    setenv("TORIRS_TELEMETRY_ONLY", "fps,gl_census", 1);
    ToriTelemetry_Init();
    CHECK(TORI_TELEM_ON(FPS) && TORI_TELEM_ON(GL_CENSUS), "ONLY turns the named sources on");
    CHECK(!TORI_TELEM_ON(SCAN_METER) && !TORI_TELEM_ON(SELF), "and nothing else");

    clear_env();
    {
        char said[512];
        capture_stderr(say_unknown_name, said, sizeof(said));
        CHECK(strstr(said, "telemetry: no source called 'no_such_source'") != NULL, "an unknown name is said: %s",
            said);
        CHECK(!TORI_TELEM_ON(FPS), "the known name in the same list still applies");
    }
    clear_env();
}

static void
test_output(void)
{
    char said[4096];
    size_t n;

    clear_env();
    ToriTelemetry_Init();
    n = capture_stderr(say_line, said, sizeof(said));
    CHECK(strcmp(said, "uitree: steady frames are walking the whole tree 2.5 times each (7 scans)\n") == 0,
        "a line is byte for byte: '%s'", said);
    CHECK(g_tori_telem_meter[TORI_TELEM_SRC_SCAN_METER].bytes == n, "its bytes are metered");
    CHECK(g_tori_telem_meter[TORI_TELEM_SRC_SCAN_METER].events == 1, "as one event");

    memset(g_long_text, 'x', sizeof(g_long_text) - 1);
    g_long_text[sizeof(g_long_text) - 1] = '\0';
    n = capture_stderr(say_long_line, said, sizeof(said));
    CHECK(n == strlen("queue_contract: loop \n") + sizeof(g_long_text) - 1, "a long line is written whole (%zu)", n);
    CHECK(said[n - 1] == '\n' && said[n - 2] == 'x', "to its end");

    capture_stderr(say_event, said, sizeof(said));
    CHECK(strcmp(said, "gpu_frame_black: {\"frames\":10}\n") == 0, "an event on stderr: '%s'", said);

    /* No sink, no format. */
    ToriTelemetry_SetSinks(TORI_TELEM_SRC_FPS, 0);
    ToriTelemetry_SetSource(TORI_TELEM_SRC_FPS, 1);
    {
        uint64_t const before = g_tori_telem_meter[TORI_TELEM_SRC_FPS].bytes;
        TORI_TELEM_LINE(FPS, "[fps] %.1f\n", 50.0);
        CHECK(g_tori_telem_meter[TORI_TELEM_SRC_FPS].bytes == before, "a source with no sink formats nothing");
    }

    /* The ring: the newest lines, oldest first, without their newline. */
    ToriTelemetry_SetSinks(TORI_TELEM_SRC_FPS, TORI_TELEM_SINK_RING);
    for( int i = 0; i < TORI_TELEM_RING_LINES + 3; i++ )
        TORI_TELEM_LINE(FPS, "[fps] %d\n", i);
    {
        static char lines[4 * TORI_TELEM_RING_LINE_MAX];
        int srcs[4];
        int const got = ToriTelemetry_RingCopy(lines, 4, srcs);
        CHECK(got == 4, "four asked, four given");
        CHECK(strcmp(lines + 3 * TORI_TELEM_RING_LINE_MAX, "[fps] 34") == 0, "the newest last: '%s'",
            lines + 3 * TORI_TELEM_RING_LINE_MAX);
        CHECK(strcmp(lines, "[fps] 31") == 0, "the oldest of the four first: '%s'", lines);
        CHECK(srcs[0] == TORI_TELEM_SRC_FPS, "with its source");
    }
    clear_env();
}

static void
test_meter(void)
{
    struct ToriTelemetrySnapshot a;
    struct ToriTelemetrySnapshot b;
    struct ToriTelemetryRates r;
    struct ToriTelemetryCosts costs = { .clock_ns = 40.0, .hook_ns = 2.0, .byte_ns = 5.0 };
    uint64_t counter = 0;
    char text[96];

    clear_env();
    ToriTelemetry_Init();
    ToriTelemetry_SetClock(fake_clock);
    ToriTelemetry_SetCosts(&costs);
    ToriTelemetry_SetSinks(TORI_TELEM_SRC_SCAN_METER, TORI_TELEM_SINK_RING);
    ToriTelemetry_Snapshot(&a);
    for( int f = 0; f < 10; f++ )
    {
        ToriTelemetry_FrameBegin(1000u * (uint64_t)f);
        for( int i = 0; i < 4; i++ )
            ToriTelemetry_Add(TORI_TELEM_SRC_TASK_RUNNER, &counter, 1);
        (void)ToriTelemetry_Since(TORI_TELEM_SRC_SCAN_METER, ToriTelemetry_Now(TORI_TELEM_SRC_SCAN_METER));
    }
    TORI_TELEM_LINE(SCAN_METER, "0123456789\n");
    CHECK(ToriTelemetry_FrameBeginUs() == 9000, "the frame's begin is the last one handed");
    g_fake_now = a.at_us + 60u * 1000000u - 10u;
    ToriTelemetry_Snapshot(&b);
    CHECK(b.frames - a.frames == 10, "ten frames");
    CHECK(b.src[TORI_TELEM_SRC_TASK_RUNNER].hooks - a.src[TORI_TELEM_SRC_TASK_RUNNER].hooks == 40, "40 counter hooks");
    CHECK(b.src[TORI_TELEM_SRC_SCAN_METER].clock_reads - a.src[TORI_TELEM_SRC_SCAN_METER].clock_reads == 20,
        "20 clock reads");
    CHECK(b.src[TORI_TELEM_SRC_SCAN_METER].bytes - a.src[TORI_TELEM_SRC_SCAN_METER].bytes == 11, "11 bytes");
    ToriTelemetry_Rates(&a, &b, &r);
    /* task_runner: 40 hooks * 2 ns over 10 frames = 8 ns a frame.
     * scan_meter: 11 hooks (10 scopes, 1 line) * 2 + 20 clocks * 40 + 11
     * bytes * 5 = 877 ns, 87.7 a frame. */
    CHECK(r.frames == 10.0, "rates over ten frames");
    CHECK(r.seconds > 59.9 && r.seconds < 60.1, "over a minute (%f)", r.seconds);
    CHECK(r.src[TORI_TELEM_SRC_TASK_RUNNER].hooks_per_frame == 4.0, "4 hooks a frame");
    CHECK(r.src[TORI_TELEM_SRC_TASK_RUNNER].us_per_frame > 0.0079 &&
              r.src[TORI_TELEM_SRC_TASK_RUNNER].us_per_frame < 0.0081,
        "8 ns a frame (%f us)", r.src[TORI_TELEM_SRC_TASK_RUNNER].us_per_frame);
    CHECK(r.us_per_frame > 0.0956 && r.us_per_frame < 0.0958, "95.7 ns a frame in all (%f)", r.us_per_frame);
    CHECK(r.events_per_min > 0.99 && r.events_per_min < 1.01, "one event a minute (%f)", r.events_per_min);
    ToriTelemetry_FormatCost(&r, text, sizeof(text));
#if defined(__EMSCRIPTEN__)
    CHECK(strcmp(text, "0.1 us/f, 5 hooks, 1 ev/min, 11 B/min, up 0 B") == 0, "cost row: '%s'", text);
#else
    CHECK(strcmp(text, "0.1 us/f, 5 hooks, 1 ev/min, 11 B/min") == 0, "cost row: '%s'", text);
#endif
    /* The row's bounds: whatever the figures, both spellings stay under the
     * chrome's 60 bytes and are never cut mid-number. */
    {
        static double const extreme[] = { 0.0, 0.04, 9.95, 99.94, 99.96, 999.4, 999.6, 1023.6, 12345.0,
            1048575.0, 1.0e9, 1.0e13, 1.0e300 };
        int const n = (int)(sizeof(extreme) / sizeof(extreme[0]));
        struct ToriTelemetryRates big;
        size_t longest = 0;
        for( int i = 0; i < n; i++ )
            for( int upload = 0; upload < 2; upload++ )
            {
                memset(&big, 0, sizeof(big));
                big.us_per_frame = extreme[i];
                big.hooks_per_frame = extreme[(i + 3) % n];
                big.events_per_min = extreme[(i + 5) % n];
                big.bytes_per_min = extreme[(i + 7) % n];
                big.upload_bytes_per_min = extreme[(i + 9) % n];
                ToriTelemetry_FormatCostAs(&big, upload, text, sizeof(text));
                if( strlen(text) > longest )
                    longest = strlen(text);
                /* Whole: it ends on its last unit, not mid-number. */
                CHECK(strlen(text) < 60 && strlen(text) > 4 &&
                          strcmp(text + strlen(text) - (upload ? 1 : 4), upload ? "B" : "/min") == 0 &&
                          (!upload || strstr(text, "/min, up ") != NULL),
                    "cost row in bounds: '%s'", text);
            }
        memset(&big, 0, sizeof(big));
        big.us_per_frame = 1.0e300;
        big.hooks_per_frame = 1.0e300;
        big.events_per_min = 1.0e300;
        big.bytes_per_min = 1.0e300;
        big.upload_bytes_per_min = 1.0e300;
        ToriTelemetry_FormatCostAs(&big, 1, text, sizeof(text));
        CHECK(strcmp(text, "999G us/f, 999G hooks, 999G ev/min, 1023 GB/min, up 1023 GB") == 0,
            "the largest row, 59 bytes: '%s'", text);
        big.us_per_frame = 12.34;
        big.hooks_per_frame = 41.0;
        big.events_per_min = 12345.0;
        big.bytes_per_min = 1229.0;
        big.upload_bytes_per_min = 409.6;
        ToriTelemetry_FormatCostAs(&big, 1, text, sizeof(text));
        CHECK(strcmp(text, "12.3 us/f, 41 hooks, 12k ev/min, 1.2 KB/min, up 410 B") == 0, "compact: '%s'", text);
        CHECK(longest < 60, "longest cost row %zu bytes", longest);
    }
    ToriTelemetry_FormatHeaviest(&r, text, 60);
    CHECK(strcmp(text, "scan_meter 0.09, task_runner 0.01 us") == 0, "heaviest row: '%s'", text);
    ToriTelemetry_FormatHeaviest(&r, text, 24);
    CHECK(strcmp(text, "scan_meter 0.09 us") == 0, "only what fits: '%s'", text);
    ToriTelemetry_FormatSource(&r, TORI_TELEM_SRC_TASK_RUNNER, text, sizeof(text));
    CHECK(strcmp(text, "0.01 us, 4.0 hooks/frame, 0 ev/min") == 0, "source row: '%s'", text);

    /* Calibration measures something positive on this machine. */
    {
        struct ToriTelemetryCosts got;
        clear_env();
        ToriTelemetry_Init();
        ToriTelemetry_Calibrate();
        ToriTelemetry_Costs(&got);
        CHECK(got.calibrated && got.clock_ns > 0.0 && got.byte_ns > 0.0, "calibrated (%f, %f, %f)", got.clock_ns,
            got.hook_ns, got.byte_ns);
    }
    clear_env();
}

/* The task runner's rows (task_runner_telemetry.h): off, nothing is counted
 * and no row is made; on, a task's row is resolved once per task and runner
 * (cached in the task), tasks of one name share a row, and a full table is
 * counted, not asserted. */
static void
test_task_runner_rows(void)
{
    static struct TaskRunnerTelemetry t;
    static struct TaskRunnerTelemetry other;
    static struct ToriRS_Task a;
    static struct ToriRS_Task b;
    static struct ToriRS_Task many[TASK_RUNNER_TELEMETRY_TASKS + 2];
    struct TaskRunnerTaskTelemetry* row;

    clear_env();
    setenv("TORIRS_TELEMETRY", "0", 1);
    ToriTelemetry_Init();
    strcpy(a.name, "AssetLoad");
    CHECK(TaskRunnerTelemetry_Run(&t, &a) == NULL, "off: no row");
    CHECK(t.by_task_count == 0 && a.telem_row == 0, "off: nothing resolved");
    ToriTelemetry_SetMaster(1);
    row = TaskRunnerTelemetry_Run(&t, &a);
    CHECK(row && strcmp(row->name, "AssetLoad") == 0 && row->runs == 1, "on: the row is made and counted");
    CHECK(a.telem_rows == &t && a.telem_row == 1, "and cached in the task");
    strcpy(a.name, "Renamed");
    CHECK(TaskRunnerTelemetry_Run(&t, &a) == row && row->runs == 2, "a second step uses the cache, not the name");
    strcpy(b.name, "AssetLoad");
    CHECK(TaskRunnerTelemetry_Run(&t, &b) == row && row->runs == 3, "another task of the name shares the row");
    CHECK(TaskRunnerTelemetry_Run(&other, &b) == &other.by_task[0], "another runner resolves its own row");
    for( int i = 0; i < TASK_RUNNER_TELEMETRY_TASKS + 2; i++ )
    {
        snprintf(many[i].name, sizeof(many[i].name), "Task%d", i);
        (void)TaskRunnerTelemetry_Run(&other, &many[i]);
    }
    CHECK(other.by_task_count == TASK_RUNNER_TELEMETRY_TASKS, "the table fills");
    CHECK(other.by_task_overflow == 3, "and the rest are counted (%d)", other.by_task_overflow);
    CHECK(TaskRunnerTelemetry_Run(&other, &many[TASK_RUNNER_TELEMETRY_TASKS + 1]) == NULL &&
              other.by_task_overflow == 3,
        "a task past the table is remembered as such, not counted again");
    clear_env();
}

/* long_frame's task steps (perf/long_frame.h): off, no clock and no count;
 * on, one clock read a step -- a step's end is the next sibling's start --
 * with the chain broken by a pass boundary and by nesting, and the frame's
 * time per step what two reads would have said. */
static void
test_long_frame_steps(void)
{
    char const name[LONG_FRAME_TASK_NAME] = "Sibling";
    uint64_t reads0;

    clear_env();
    setenv("TORIRS_TELEMETRY_ONLY", "long_frame", 1);
    ToriTelemetry_Init();
    ToriTelemetry_SetClock(fake_clock);
    ToriTelemetry_SetMaster(0);
    g_clock_reads = 0;
    LongFrame_TaskBegin(name);
    LongFrame_TaskEnd();
    CHECK(g_clock_reads == 0 && g_long_frame.count[LONG_FRAME_TASK_STEPS] == 0, "off: no clock, no count");
    ToriTelemetry_SetMaster(1);
    LongFrame_FrameReset();
    reads0 = g_tori_telem_meter[TORI_TELEM_SRC_LONG_FRAME].clock_reads;
    g_clock_reads = 0;
    LongFrame_TaskChainBreak();                 /* a pass starts */
    LongFrame_TaskBegin(name);                  /* read: 1 */
    LongFrame_TaskEnd();                        /* read: 2, the chain */
    LongFrame_TaskBegin(name);                  /* chained: no read */
    LongFrame_TaskBegin(name);                  /* nested: read 3 */
    LongFrame_TaskEnd();                        /* read 4 (chain at depth 1) */
    LongFrame_TaskEnd();                        /* read 5 */
    LongFrame_TaskChainBreak();                 /* the pass ends */
    LongFrame_TaskBegin(name);                  /* read 6: not chained across passes */
    LongFrame_TaskEnd();                        /* read 7 */
    CHECK(g_clock_reads == 7, "seven reads for four steps, one of them chained (%d)", g_clock_reads);
    CHECK(g_tori_telem_meter[TORI_TELEM_SRC_LONG_FRAME].clock_reads - reads0 == 7, "and the meter says so");
    CHECK(g_long_frame.count[LONG_FRAME_TASK_STEPS] == 4, "four steps counted");
    /* Each read moves the fake clock 10 us: the outermost steps ran
     * 10 + 30 + 10 us, and nothing between the passes is a task's. */
    CHECK(g_long_frame.count[LONG_FRAME_TASK_US] == 50, "outermost steps' time (%llu)",
        (unsigned long long)g_long_frame.count[LONG_FRAME_TASK_US]);
    CHECK(g_long_frame.task_max_us[0] == 30 && g_long_frame.task_max_us[1] == 10, "the longest steps");
    LongFrame_FrameReset();
    CHECK(g_long_frame.count[LONG_FRAME_TASK_STEPS] == 0 && g_long_frame.task_max_us[0] == 0, "reset");
    clear_env();
}

#else /* !TORIRS_TELEMETRY */

static void
test_compiled_out(void)
{
    uint64_t counter = 0;

    clear_env();
    ToriTelemetry_Init();
    ToriTelemetry_SetClock(fake_clock);
    g_clock_reads = 0;
    g_evaluated = 0;
    CHECK(ToriTelemetry_Compiled() == 0, "not compiled");
    CHECK(ToriTelemetry_Master() == 0, "no master");
    CHECK(!TORI_TELEM_ON(SELF), "nothing is on");
    ToriTelemetry_SetMaster(1);
    ToriTelemetry_SetSource(TORI_TELEM_SRC_FPS, 1);
    CHECK(!TORI_TELEM_ON(FPS), "nothing can be turned on");
    ToriTelemetry_Add(TORI_TELEM_SRC_FPS, &counter, 3);
    CHECK(counter == 0, "a counter is nothing");
    CHECK(ToriTelemetry_Now(TORI_TELEM_SRC_FPS) == 0, "a scope is nothing");
    TORI_TELEM_LINE(FPS, "[fps] %d\n", evaluated(1));
    TORI_TELEM_EVENT(WORLD_WATCH, "gpu_frame_black", "{%d}", evaluated(2));
    CHECK(g_evaluated == 0, "no argument evaluated");
    CHECK(g_clock_reads == 0, "no clock read");
    CHECK(ToriTelemetry_SourceFind("fps") == TORI_TELEM_SRC_FPS, "the registry is still readable");
}

#endif /* TORIRS_TELEMETRY */

int
main(void)
{
#if TORIRS_TELEMETRY
    test_defaults();
    test_master_off();
    test_aliases();
    test_output();
    test_meter();
    test_task_runner_rows();
    test_long_frame_steps();
    printf("telemetry_test (module on): %s\n", g_failures ? "FAIL" : "PASS");
#else
    test_compiled_out();
    printf("telemetry_test (compiled out): %s\n", g_failures ? "FAIL" : "PASS");
#endif
    return g_failures ? 1 : 0;
}
