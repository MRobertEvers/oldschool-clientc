/*
 * The telemetry module: the registry, the switches, the one clock, the sinks
 * and the self-meter. @see telemetry/telemetry.h, docs/TELEMETRY.md.
 */
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(__EMSCRIPTEN__)
#if defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#endif
#endif

/* ------------------------------------------------------------------------ */
/* The registry                                                             */
/* ------------------------------------------------------------------------ */

struct ToriTelemetrySourceRow
{
    char const* name;
    enum ToriTelemetryClass klass;
    unsigned platforms;
    unsigned default_on;
    unsigned sinks;
};

static struct ToriTelemetrySourceRow const k_tori_telem_rows[TORI_TELEM_SRC_COUNT] = {
#define TORI_TELEM_ROW(id_, name_, class_, platforms_, default_, sinks_)                           \
    { name_, TORI_TELEM_##class_, (platforms_), (default_), (sinks_) },
    TORI_TELEM_SOURCES(TORI_TELEM_ROW)
#undef TORI_TELEM_ROW
};

static char const* const k_tori_telem_class_names[] = {
    "counter", "scope", "event", "sampler", "watchdog",
};

/*
 * THE ALIASES: the environment variables each mechanism answered to before
 * the module, each read once at Init, each setting its source's bit, its
 * level (the highest any alias gave) and, for a path or a number the source
 * reads, its value. The rule is the mechanism's own, copied from the site it
 * replaced, so a script that set one keeps getting what it got.
 */
enum ToriTelemetryAliasRule
{
    /* Set at all, empty included (getenv != NULL). Level 1. */
    TORI_TELEM_ALIAS_SET = 0,
    /* Set, not empty, and not starting with '0'. Level atoi, at least 1. */
    TORI_TELEM_ALIAS_NOT_ZERO,
    /* atoi(value) != 0. Level atoi. */
    TORI_TELEM_ALIAS_INT,
    /* value[0] == '1'. Level 1. */
    TORI_TELEM_ALIAS_ONE,
    /* Set and not empty; the value is kept (a path, a threshold). Level 1. */
    TORI_TELEM_ALIAS_VALUE,
};

struct ToriTelemetryAlias
{
    char const* env;
    enum ToriTelemetrySource src;
    enum ToriTelemetryAliasRule rule;
};

#if TORIRS_TELEMETRY
/* clang-format off */
static struct ToriTelemetryAlias const k_tori_telem_aliases[] = {
    { "TORIRS_LONG_FRAME_LOG",            TORI_TELEM_SRC_LONG_FRAME,      TORI_TELEM_ALIAS_SET },
    { "TORIRS_BOOT_STATS",                TORI_TELEM_SRC_BOOT,            TORI_TELEM_ALIAS_SET },
    { "TORIRS_TASK_SLOW_MS",              TORI_TELEM_SRC_TASK_PROFILE,    TORI_TELEM_ALIAS_VALUE },
    { "TORIRS_TASKQ_STATS",               TORI_TELEM_SRC_TASK_PROFILE,    TORI_TELEM_ALIAS_VALUE },
    { "TORIRS_QUEUE_CONTRACT_TRACE",      TORI_TELEM_SRC_QUEUE_CONTRACT,  TORI_TELEM_ALIAS_INT },
    { "TORIRS_SCAN_METER_TRACE",          TORI_TELEM_SRC_SCAN_METER,      TORI_TELEM_ALIAS_INT },
    { "TORIRS_PERF",                      TORI_TELEM_SRC_PERF,            TORI_TELEM_ALIAS_NOT_ZERO },
    { "TORIRS_EDITOR_FRAME_STATS",        TORI_TELEM_SRC_EDITOR_FRAMES,   TORI_TELEM_ALIAS_ONE },
    { "TORIRS_PERF_AUDIT",                TORI_TELEM_SRC_PERF_AUDIT,      TORI_TELEM_ALIAS_NOT_ZERO },
    { "TORIRS_REBUILD_TIMING",            TORI_TELEM_SRC_REBUILD_TIMING,  TORI_TELEM_ALIAS_NOT_ZERO },
    { "TORIRS_REBUILD_TIMING",            TORI_TELEM_SRC_GL_CENSUS,       TORI_TELEM_ALIAS_NOT_ZERO },
    { "TORIRS_REBUILD_TIMING",            TORI_TELEM_SRC_IO_BUDGET,       TORI_TELEM_ALIAS_NOT_ZERO },
    { "TORIRS_IO_BUDGET_TRACE",           TORI_TELEM_SRC_IO_BUDGET,       TORI_TELEM_ALIAS_VALUE },
    { "TORIRS_CS2_PROFILE",               TORI_TELEM_SRC_CS2_PROFILE,     TORI_TELEM_ALIAS_SET },
    { "TORIRS_CS2_JIT_STATS",             TORI_TELEM_SRC_CS2_JIT_STATS,   TORI_TELEM_ALIAS_ONE },
    { "TORIRS_PACER_TRACE",               TORI_TELEM_SRC_PACER,           TORI_TELEM_ALIAS_INT },
    { "TORIRS_FPS_REPORT",                TORI_TELEM_SRC_FPS,             TORI_TELEM_ALIAS_SET },
    { "TORIRS_SWAP_DEBUG",                TORI_TELEM_SRC_DRAW_SUMMARY,    TORI_TELEM_ALIAS_SET },
    { "TORIRS_DAMAGE_REPORT",             TORI_TELEM_SRC_DAMAGE,          TORI_TELEM_ALIAS_SET },
    { "TORIRS_TASKWORKER_COUNTS",         TORI_TELEM_SRC_TASKWORKER,      TORI_TELEM_ALIAS_SET },
    { "TORIRS_OD_STATS",                  TORI_TELEM_SRC_ONDEMAND,        TORI_TELEM_ALIAS_SET },
    { "TORIRS_WORLDMAP_STATS",            TORI_TELEM_SRC_WORLDMAP,        TORI_TELEM_ALIAS_SET },
    { "TORIRS_HOTKEY_DEBUG",              TORI_TELEM_SRC_HOTKEY,          TORI_TELEM_ALIAS_NOT_ZERO },
    { "TORIRS_MEM_STATS",                 TORI_TELEM_SRC_MEM,             TORI_TELEM_ALIAS_NOT_ZERO },

};
/* clang-format on */
#endif

/* ------------------------------------------------------------------------ */
/* State                                                                    */
/* ------------------------------------------------------------------------ */

#if TORIRS_TELEMETRY


static void
tori_telem_vline(
    enum ToriTelemetrySource src,
    char const* fmt,
    va_list ap);
static void
tori_telem_vevent(
    enum ToriTelemetrySource src,
    char const* kind,
    char const* fmt,
    va_list ap);

static uint64_t
tori_telem_default_clock(void)
{
#if defined(__EMSCRIPTEN__)
    return (uint64_t)(emscripten_get_now() * 1000.0);
#elif defined(_WIN32)
    LARGE_INTEGER f;
    LARGE_INTEGER c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)(c.QuadPart / f.QuadPart) * 1000000u +
           (uint64_t)(c.QuadPart % f.QuadPart) * 1000000u / (uint64_t)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#endif
}


static struct
{
    int master;
    int master_from_env;
    /* Wanted sources, kept across a master toggle; the effective mask is
     * this and the platform's when the master is on, 0 when it is off. */
    uint64_t wanted;
    unsigned sinks[TORI_TELEM_SRC_COUNT];
    uint64_t frames;
    uint64_t frame_begin_us;
    uint64_t frame_work_end_us;
    uint64_t upload_bytes;
    uint64_t upload_posts;
    struct ToriTelemetryCosts costs;
    /* The ring sink. */
    char ring[TORI_TELEM_RING_LINES][TORI_TELEM_RING_LINE_MAX];
    int ring_src[TORI_TELEM_RING_LINES];
    uint64_t ring_written;
} s_tt;

#if defined(__EMSCRIPTEN__)
/* The page's black box (src/web/torirs_telemetry.js). A page without it --
 * an older cached index.html, or ?telemetry=0 -- is not an error: the event
 * goes nowhere. The host page wraps window.__torirs_tel for the events it
 * acts on, which do not come through here (telemetry.h: WHAT IS NOT HERE). */
// clang-format off
EM_JS(void, tori_telem_web_event, (char const* kind, char const* detail), {
    if( typeof window === 'undefined' || typeof window.__torirs_tel !== 'function' )
        return;
    try
    {
        window.__torirs_tel(UTF8ToString(kind), UTF8ToString(detail));
    }
    catch( e )
    {
    }
});
// clang-format on

/* The black box's posts, counted for the self-meter. */
EMSCRIPTEN_KEEPALIVE void
torirs_telemetry_note_upload(
    double bytes,
    double posts)
{
    ToriTelemetry_NoteUpload(bytes > 0 ? (uint64_t)bytes : 0u, posts > 0 ? (uint64_t)posts : 0u);
}

/* The master, for the page: 0 when the client's telemetry is off. */
EMSCRIPTEN_KEEPALIVE int
torirs_telemetry_master(void)
{
    return ToriTelemetry_Master();
}

/* The self-meter for the page (what the agent API's telemetry verb gives a
 * native client): the master, the mask, frames, the measured costs and every
 * source's cumulative counts, as JSON. malloc'd; the page frees it with _free.
 * Calibrates on the first call. */
EMSCRIPTEN_KEEPALIVE char*
torirs_telemetry_meter_json(void)
{
    struct ToriTelemetrySnapshot snap;
    size_t const cap = 256u + (size_t)TORI_TELEM_SRC_COUNT * 160u;
    /* torimem-bare: the page frees it with _free */
    char* out = malloc(cap);
    size_t used = 0;

    assert(out);
    ToriTelemetry_Calibrate();
    ToriTelemetry_Snapshot(&snap);
    used += (size_t)snprintf(out + used, cap - used,
        "{\"on\":%d,\"mask\":\"0x%016llx\",\"frames\":%llu,\"at_us\":%llu,\"upload_bytes\":%llu,"
        "\"costs_ns\":{\"clock\":%.3f,\"hook\":%.3f,\"byte\":%.3f},\"sources\":[",
        s_tt.master, (unsigned long long)g_tori_telem_mask, (unsigned long long)snap.frames,
        (unsigned long long)snap.at_us, (unsigned long long)snap.upload_bytes, s_tt.costs.clock_ns,
        s_tt.costs.hook_ns, s_tt.costs.byte_ns);
    for( int i = 0, listed = 0; i < TORI_TELEM_SRC_COUNT && used < cap; i++ )
    {
        if( !k_tori_telem_rows[i].platforms )
            continue; /* a retired id */
        used += (size_t)snprintf(out + used, cap - used,
            "%s{\"name\":\"%s\",\"on\":%d,\"hooks\":%llu,\"clock_reads\":%llu,\"bytes\":%llu,\"events\":%llu}",
            listed++ ? "," : "", k_tori_telem_rows[i].name, ToriTelemetry_On((enum ToriTelemetrySource)i),
            (unsigned long long)snap.src[i].hooks, (unsigned long long)snap.src[i].clock_reads,
            (unsigned long long)snap.src[i].bytes, (unsigned long long)snap.src[i].events);
    }
    if( used < cap )
        snprintf(out + used, cap - used, "]}");
    return out;
}
#endif

static uint64_t
tori_telem_here_mask(void)
{
    uint64_t here = 0;
    for( int i = 0; i < TORI_TELEM_SRC_COUNT; i++ )
        if( k_tori_telem_rows[i].platforms & TORI_TELEM_P_THIS )
            here |= (uint64_t)1 << (unsigned)i;
    return here;
}

static void
tori_telem_recompute(void)
{
    g_tori_telem_mask = s_tt.master ? (s_tt.wanted & tori_telem_here_mask()) : 0u;
}

static void
tori_telem_want(
    enum ToriTelemetrySource src,
    int level)
{
    assert(src >= 0);
    assert(src < TORI_TELEM_SRC_COUNT);
    s_tt.wanted |= (uint64_t)1 << (unsigned)src;
    if( level > g_tori_telem_level[src] )
        g_tori_telem_level[src] = level;
}

/* Apply one alias; returns 1 when it turned its source on. */
/* Each alias's value as read at Init (NULL: unset, or its rule refused it). */
static char const* s_tori_telem_alias_value[sizeof(k_tori_telem_aliases) / sizeof(k_tori_telem_aliases[0])];

static int
tori_telem_apply_alias(struct ToriTelemetryAlias const* alias)
{
    char const* v = getenv(alias->env);
    int level = 1;

    if( !v )
        return 0;
    switch( alias->rule )
    {
    case TORI_TELEM_ALIAS_SET:
        break;
    case TORI_TELEM_ALIAS_NOT_ZERO:
        if( !v[0] || v[0] == '0' )
            return 0;
        level = atoi(v) > 1 ? atoi(v) : 1;
        break;
    case TORI_TELEM_ALIAS_INT:
        level = atoi(v);
        if( level == 0 )
            return 0;
        break;
    case TORI_TELEM_ALIAS_ONE:
        if( v[0] != '1' )
            return 0;
        break;
    case TORI_TELEM_ALIAS_VALUE:
        if( !v[0] )
            return 0;
        g_tori_telem_value[alias->src] = v;
        break;
    }
    tori_telem_want(alias->src, level);
    s_tori_telem_alias_value[alias - k_tori_telem_aliases] = v;
    return 1;
}

char const*
ToriTelemetry_AliasValue(char const* env)
{
    assert(env);
    for( size_t i = 0; i < sizeof(k_tori_telem_aliases) / sizeof(k_tori_telem_aliases[0]); i++ )
        if( strcmp(k_tori_telem_aliases[i].env, env) == 0 )
            return ToriTelemetry_On(k_tori_telem_aliases[i].src) ? s_tori_telem_alias_value[i] : NULL;
    assert(!"not an alias in k_tori_telem_aliases");
    return NULL;
}

/* "a,b,c": each name's source, set or cleared. An unknown name is a typo
 * that would silently measure nothing; it is said once. */
static void
tori_telem_apply_list(
    char const* list,
    int on)
{
    char name[48];
    size_t n = 0;

    for( char const* p = list;; p++ )
    {
        if( *p == ',' || *p == '\0' )
        {
            name[n] = '\0';
            if( n > 0 )
            {
                int const src = ToriTelemetry_SourceFind(name);
                if( src < 0 )
                    fprintf(stderr, "telemetry: no source called '%s' (docs/TELEMETRY.md lists them)\n", name);
                else if( on )
                    tori_telem_want((enum ToriTelemetrySource)src, 0);
                else
                {
                    s_tt.wanted &= ~((uint64_t)1 << (unsigned)src);
                    g_tori_telem_level[src] = 0;
                }
            }
            n = 0;
            if( *p == '\0' )
                break;
            continue;
        }
        if( n + 1 < sizeof(name) )
            name[n++] = *p;
    }
}

/*
 * The debug-trace and dump families: no one variable, but every
 * TORIRS_<what>_DEBUG / _TRACE / TORIRS_TRACE_<what> (debug_trace) and
 * TORIRS_DUMP_<what> / TORIRS_EXIT_BMP (exit_dump). One of them set turns its
 * family on, so ToriTelemetry_DebugEnv reads it; none set, a site costs a
 * branch, not a getenv. The aliases above that end in _TRACE are their own
 * sources' and do not count.
 */
#if defined(_WIN32)
#define tori_telem_environ _environ
#else
extern char** environ;
#define tori_telem_environ environ
#endif

static int
tori_telem_is_alias(char const* name, size_t n)
{
    for( size_t i = 0; i < sizeof(k_tori_telem_aliases) / sizeof(k_tori_telem_aliases[0]); i++ )
        if( strlen(k_tori_telem_aliases[i].env) == n && strncmp(k_tori_telem_aliases[i].env, name, n) == 0 )
            return 1;
    return 0;
}

static int
tori_telem_has_suffix(char const* name, size_t n, char const* suffix)
{
    size_t const k = strlen(suffix);
    return n >= k && strncmp(name + n - k, suffix, k) == 0;
}

static void
tori_telem_scan_families(void)
{
    for( char** e = tori_telem_environ; e && *e; e++ )
    {
        char const* name = *e;
        char const* eq = strchr(name, '=');
        size_t const n = eq ? (size_t)(eq - name) : strlen(name);

        if( n < 8 || strncmp(name, "TORIRS_", 7) != 0 || tori_telem_is_alias(name, n) )
            continue;
        if( strncmp(name, "TORIRS_DUMP_", 12) == 0 || (n == 15 && strncmp(name, "TORIRS_EXIT_BMP", 15) == 0) )
            tori_telem_want(TORI_TELEM_SRC_EXIT_DUMP, 0);
        else if( strncmp(name, "TORIRS_TRACE_", 13) == 0 || tori_telem_has_suffix(name, n, "_DEBUG") ||
                 tori_telem_has_suffix(name, n, "_TRACE") )
            tori_telem_want(TORI_TELEM_SRC_DEBUG_TRACE, 0);
    }
}

void
ToriTelemetry_Init(void)
{
    char const* v;

    memset(&s_tt, 0, sizeof(s_tt));
    memset(g_tori_telem_meter, 0, sizeof(g_tori_telem_meter));
    memset(g_tori_telem_level, 0, sizeof(g_tori_telem_level));
    memset(g_tori_telem_value, 0, sizeof(g_tori_telem_value));
    memset(s_tori_telem_alias_value, 0, sizeof(s_tori_telem_alias_value));
    g_tori_telem_clock = tori_telem_default_clock;
    g_tori_telem_vline = tori_telem_vline;
    g_tori_telem_vevent = tori_telem_vevent;
    for( int i = 0; i < TORI_TELEM_SRC_COUNT; i++ )
    {
        s_tt.sinks[i] = k_tori_telem_rows[i].sinks;
        if( k_tori_telem_rows[i].default_on & TORI_TELEM_P_THIS )
            tori_telem_want((enum ToriTelemetrySource)i, 0);
    }
    for( size_t i = 0; i < sizeof(k_tori_telem_aliases) / sizeof(k_tori_telem_aliases[0]); i++ )
        (void)tori_telem_apply_alias(&k_tori_telem_aliases[i]);
    tori_telem_scan_families();
    v = getenv("TORIRS_TELEMETRY_ONLY");
    if( v && v[0] )
    {
        s_tt.wanted = 0;
        memset(g_tori_telem_level, 0, sizeof(g_tori_telem_level));
        tori_telem_apply_list(v, 1);
    }
    v = getenv("TORIRS_TELEMETRY_OFF");
    if( v && v[0] )
        tori_telem_apply_list(v, 0);
    /* The master: on unless TORIRS_TELEMETRY starts with '0' (the web page
     * sets it for ?telemetry=0). */
    v = getenv("TORIRS_TELEMETRY");
    s_tt.master = !(v && v[0] == '0');
    s_tt.master_from_env = v && v[0];
    tori_telem_recompute();
}

void
ToriTelemetry_SetClock(uint64_t (*clock_us)(void))
{
    assert(clock_us);
    g_tori_telem_clock = clock_us;
}

int
ToriTelemetry_Compiled(void)
{
    return 1;
}

int
ToriTelemetry_Master(void)
{
    return s_tt.master;
}

int
ToriTelemetry_MasterFromEnvironment(void)
{
    return s_tt.master_from_env;
}

void
ToriTelemetry_SetMaster(int on)
{
    s_tt.master = on ? 1 : 0;
    tori_telem_recompute();
}

void
ToriTelemetry_SetSource(
    enum ToriTelemetrySource src,
    int on)
{
    assert(src >= 0);
    assert(src < TORI_TELEM_SRC_COUNT);
    if( on )
        tori_telem_want(src, 0);
    else
    {
        s_tt.wanted &= ~((uint64_t)1 << (unsigned)src);
        g_tori_telem_level[src] = 0;
    }
    tori_telem_recompute();
}

int
ToriTelemetry_SourceWanted(enum ToriTelemetrySource src)
{
    assert(src >= 0);
    assert(src < TORI_TELEM_SRC_COUNT);
    return (s_tt.wanted >> (unsigned)src) & 1u;
}

uint64_t
ToriTelemetry_Mask(void)
{
    return g_tori_telem_mask;
}



unsigned
ToriTelemetry_Sinks(enum ToriTelemetrySource src)
{
    assert(src >= 0);
    assert(src < TORI_TELEM_SRC_COUNT);
    return s_tt.sinks[src];
}

void
ToriTelemetry_SetSinks(
    enum ToriTelemetrySource src,
    unsigned sinks)
{
    assert(src >= 0);
    assert(src < TORI_TELEM_SRC_COUNT);
    s_tt.sinks[src] = sinks;
}

/* ------------------------------------------------------------------------ */
/* Output: one vsnprintf path                                               */
/* ------------------------------------------------------------------------ */

static void
tori_telem_ring_put(
    enum ToriTelemetrySource src,
    char const* text)
{
    int const at = (int)(s_tt.ring_written % TORI_TELEM_RING_LINES);
    size_t n = strlen(text);

    /* A line keeps its words, not its newline. */
    if( n > 0 && text[n - 1] == '\n' )
        n--;
    if( n >= TORI_TELEM_RING_LINE_MAX )
        n = TORI_TELEM_RING_LINE_MAX - 1;
    memcpy(s_tt.ring[at], text, n);
    s_tt.ring[at][n] = '\0';
    s_tt.ring_src[at] = (int)src;
    s_tt.ring_written++;
}

static void
tori_telem_vline(
    enum ToriTelemetrySource src,
    char const* fmt,
    va_list ap)
{
    char line[1024];
    unsigned sinks;
    va_list again;
    int n;

    assert(src >= 0);
    assert(src < TORI_TELEM_SRC_COUNT);
    assert(fmt);
    sinks = s_tt.sinks[src];
    if( !sinks )
        return;
    va_copy(again, ap);
    n = vsnprintf(line, sizeof(line), fmt, ap);
    if( n < 0 )
        n = 0;
    g_tori_telem_meter[src].hooks++;
    g_tori_telem_meter[src].bytes += (uint64_t)n;
    g_tori_telem_meter[src].events++;
    if( sinks & TORI_TELEM_SINK_STDERR )
    {
        /* Byte for byte what the mechanism printed: a line longer than the
         * buffer is written by the same format again rather than cut. */
        if( (size_t)n < sizeof(line) )
            fwrite(line, 1, (size_t)n, stderr);
        else
            vfprintf(stderr, fmt, again);
    }
    va_end(again);
    if( sinks & TORI_TELEM_SINK_RING )
        tori_telem_ring_put(src, line);
}

static void
tori_telem_vevent(
    enum ToriTelemetrySource src,
    char const* kind,
    char const* fmt,
    va_list ap)
{
    /* The black box's own cap on a native event's detail: a KB. */
    char detail[1024];
    unsigned sinks;
    int n;

    assert(src >= 0);
    assert(src < TORI_TELEM_SRC_COUNT);
    assert(kind);
    assert(fmt);
    sinks = s_tt.sinks[src];
    if( !sinks )
        return;
    n = vsnprintf(detail, sizeof(detail), fmt, ap);
    if( n < 0 )
        n = 0;
    g_tori_telem_meter[src].hooks++;
    g_tori_telem_meter[src].bytes += (uint64_t)n;
    g_tori_telem_meter[src].events++;
#if defined(__EMSCRIPTEN__)
    if( sinks & TORI_TELEM_SINK_WEB )
        tori_telem_web_event(kind, detail);
#endif
    if( sinks & TORI_TELEM_SINK_EVENT_STDERR )
        fprintf(stderr, "%s: %s\n", kind, detail);
    if( sinks & TORI_TELEM_SINK_RING )
    {
        char line[TORI_TELEM_RING_LINE_MAX];
        snprintf(line, sizeof(line), "%s: %s", kind, detail);
        tori_telem_ring_put(src, line);
    }
}

int
ToriTelemetry_RingCopy(
    char* out,
    int max,
    int* out_src)
{
    uint64_t const held = s_tt.ring_written < TORI_TELEM_RING_LINES ? s_tt.ring_written : TORI_TELEM_RING_LINES;
    int n;

    assert(out);
    assert(max > 0);
    n = (int)held < max ? (int)held : max;
    for( int i = 0; i < n; i++ )
    {
        uint64_t const k = s_tt.ring_written - (uint64_t)n + (uint64_t)i;
        int const at = (int)(k % TORI_TELEM_RING_LINES);
        memcpy(out + (size_t)i * TORI_TELEM_RING_LINE_MAX, s_tt.ring[at], TORI_TELEM_RING_LINE_MAX);
        if( out_src )
            out_src[i] = s_tt.ring_src[at];
    }
    return n;
}

/* ------------------------------------------------------------------------ */
/* The frame clock                                                          */
/* ------------------------------------------------------------------------ */

void
ToriTelemetry_FrameBegin(uint64_t now_us)
{
    s_tt.frame_begin_us = now_us;
    s_tt.frames++;
}

void
ToriTelemetry_FrameWorkEnd(uint64_t now_us)
{
    s_tt.frame_work_end_us = now_us;
}

uint64_t
ToriTelemetry_FrameBeginUs(void)
{
    return s_tt.frame_begin_us;
}

uint64_t
ToriTelemetry_FrameWorkEndUs(void)
{
    return s_tt.frame_work_end_us;
}

/* ------------------------------------------------------------------------ */
/* The self-meter                                                           */
/* ------------------------------------------------------------------------ */

void
ToriTelemetry_Snapshot(struct ToriTelemetrySnapshot* out)
{
    assert(out);
    out->at_us = ToriTelemetry_ClockUs();
    out->frames = s_tt.frames;
    out->upload_bytes = s_tt.upload_bytes;
    out->upload_posts = s_tt.upload_posts;
    memcpy(out->src, g_tori_telem_meter, sizeof(out->src));
}

void
ToriTelemetry_NoteUpload(
    uint64_t bytes,
    uint64_t posts)
{
    s_tt.upload_bytes += bytes;
    s_tt.upload_posts += posts;
}

/* Long enough that a browser's coarsened clock (100 us) is a small error. */
#define TORI_TELEM_CALIBRATE_US 2000u

void
ToriTelemetry_Calibrate(void)
{
    uint64_t t0;
    uint64_t elapsed;
    uint64_t n;
    volatile uint64_t sink = 0;

    if( s_tt.costs.calibrated )
        return;

    /* A clock read. */
    n = 0;
    t0 = ToriTelemetry_ClockUs();
    do
    {
        for( int i = 0; i < 256; i++ )
            sink += ToriTelemetry_ClockUs();
        n += 256;
        elapsed = ToriTelemetry_ClockUs() - t0;
    } while( elapsed < TORI_TELEM_CALIBRATE_US && n < (1u << 22) );
    s_tt.costs.clock_ns = (double)elapsed * 1000.0 / (double)n;

    /* A hook's body: a mask test, a counter and the meter's count. */
    {
        volatile uint64_t mask = (uint64_t)1 << 5;
        volatile uint64_t counter = 0;
        volatile uint64_t meter = 0;
        n = 0;
        t0 = ToriTelemetry_ClockUs();
        do
        {
            for( int i = 0; i < 4096; i++ )
            {
                if( mask & ((uint64_t)1 << 5) )
                {
                    counter += 1;
                    meter += 1;
                }
            }
            n += 4096;
            elapsed = ToriTelemetry_ClockUs() - t0;
        } while( elapsed < TORI_TELEM_CALIBRATE_US && n < (1u << 26) );
        s_tt.costs.hook_ns = (double)elapsed * 1000.0 / (double)n;
        (void)counter;
        (void)meter;
    }

    /* A formatted byte: a line shaped like the ones the sources say. */
    {
        char line[256];
        uint64_t bytes = 0;
        t0 = ToriTelemetry_ClockUs();
        do
        {
            for( int i = 0; i < 64; i++ )
            {
                int const w = snprintf(line, sizeof(line), "rebuild_marks: frame=%d stage=%s ms=%.2f n=%llu\n", i,
                    "commit", (double)i * 0.37, (unsigned long long)sink);
                bytes += w > 0 ? (uint64_t)w : 0u;
            }
            elapsed = ToriTelemetry_ClockUs() - t0;
        } while( elapsed < TORI_TELEM_CALIBRATE_US && bytes < (1u << 26) );
        s_tt.costs.byte_ns = bytes ? (double)elapsed * 1000.0 / (double)bytes : 0.0;
    }
    (void)sink;
    s_tt.costs.calibrated = 1;
}

void
ToriTelemetry_Costs(struct ToriTelemetryCosts* out)
{
    assert(out);
    *out = s_tt.costs;
}

void
ToriTelemetry_SetCosts(struct ToriTelemetryCosts const* costs)
{
    assert(costs);
    s_tt.costs = *costs;
    s_tt.costs.calibrated = 1;
}

#endif /* TORIRS_TELEMETRY */

/* ---- read-only registry and arithmetic: the same in either build -------- */

char const*
ToriTelemetry_SourceName(enum ToriTelemetrySource src)
{
    assert(src >= 0);
    assert(src < TORI_TELEM_SRC_COUNT);
    return k_tori_telem_rows[src].name;
}

enum ToriTelemetryClass
ToriTelemetry_SourceClass(enum ToriTelemetrySource src)
{
    assert(src >= 0);
    assert(src < TORI_TELEM_SRC_COUNT);
    return k_tori_telem_rows[src].klass;
}

char const*
ToriTelemetry_ClassName(enum ToriTelemetryClass klass)
{
    assert((int)klass >= 0);
    assert((size_t)klass < sizeof(k_tori_telem_class_names) / sizeof(k_tori_telem_class_names[0]));
    return k_tori_telem_class_names[klass];
}

int
ToriTelemetry_SourceFind(char const* name)
{
    assert(name);
    for( int i = 0; i < TORI_TELEM_SRC_COUNT; i++ )
        if( k_tori_telem_rows[i].platforms && strcmp(k_tori_telem_rows[i].name, name) == 0 )
            return i;
    return -1;
}

int
ToriTelemetry_SourceRetired(enum ToriTelemetrySource src)
{
    assert(src >= 0);
    assert(src < TORI_TELEM_SRC_COUNT);
    return k_tori_telem_rows[src].platforms == 0;
}

int
ToriTelemetry_SourceHere(enum ToriTelemetrySource src)
{
    assert(src >= 0);
    assert(src < TORI_TELEM_SRC_COUNT);
    return (k_tori_telem_rows[src].platforms & TORI_TELEM_P_THIS) != 0;
}

void
ToriTelemetry_Rates(
    struct ToriTelemetrySnapshot const* before,
    struct ToriTelemetrySnapshot const* after,
    struct ToriTelemetryRates* out)
{
    struct ToriTelemetryCosts costs;
    double minutes;
    double total_bytes = 0;
    double total_events = 0;
    double total_hooks = 0;
    double total_ns = 0;

    assert(before);
    assert(after);
    assert(out);
    memset(out, 0, sizeof(*out));
    ToriTelemetry_Costs(&costs);
    out->frames = after->frames > before->frames ? (double)(after->frames - before->frames) : 0.0;
    out->seconds = after->at_us > before->at_us ? (double)(after->at_us - before->at_us) / 1e6 : 0.0;
    minutes = out->seconds / 60.0;
    for( int i = 0; i < TORI_TELEM_SRC_COUNT; i++ )
    {
        double const hooks = (double)(after->src[i].hooks - before->src[i].hooks);
        double const clocks = (double)(after->src[i].clock_reads - before->src[i].clock_reads);
        double const bytes = (double)(after->src[i].bytes - before->src[i].bytes);
        double const events = (double)(after->src[i].events - before->src[i].events);
        double const ns = hooks * costs.hook_ns + clocks * costs.clock_ns + bytes * costs.byte_ns;

        total_hooks += hooks;
        total_bytes += bytes;
        total_events += events;
        total_ns += ns;
        if( out->frames > 0 )
        {
            out->src[i].us_per_frame = ns / 1000.0 / out->frames;
            out->src[i].hooks_per_frame = hooks / out->frames;
        }
        if( minutes > 0 )
            out->src[i].events_per_min = events / minutes;
    }
    if( out->frames > 0 )
    {
        out->us_per_frame = total_ns / 1000.0 / out->frames;
        out->hooks_per_frame = total_hooks / out->frames;
    }
    if( minutes > 0 )
    {
        out->events_per_min = total_events / minutes;
        out->bytes_per_min = total_bytes / minutes;
        out->upload_bytes_per_min = (double)(after->upload_bytes - before->upload_bytes) / minutes;
    }
}

/*
 * A count in at most four characters: "0.0".."99.9" where `tenths`, else
 * "0".."999", then "1.2k", "12k", "999k", "1.2M" ... "999G", and "999G" for
 * anything larger. A figure that grew a digit used to grow the row with it,
 * and the row past 60 bytes was cut mid-number.
 */
static void
tori_telem_count(
    char* out,
    size_t size,
    double value,
    int tenths)
{
    static char const suffix[] = { 'k', 'M', 'G' };
    int step = -1;

    assert(out);
    assert(size >= 5);
    if( !(value > 0.0) )
        value = 0.0;
    if( tenths && value < 99.95 )
    {
        snprintf(out, size, "%.1f", value);
        return;
    }
    if( value < 999.5 )
    {
        snprintf(out, size, "%.0f", value);
        return;
    }
    while( value >= 999.5 && step < 2 )
    {
        value /= 1000.0;
        step++;
    }
    if( value >= 999.5 )
        value = 999.0;
    if( value < 9.95 )
        snprintf(out, size, "%.1f%c", value, suffix[step]);
    else
        snprintf(out, size, "%.0f%c", value, suffix[step]);
}

/* Bytes the way the Status page says them, in at most seven characters:
 * "1023 B", "1.2 KB", "1023 KB", "9.9 GB", "1023 GB" (and that for more). */
static void
tori_telem_bytes(
    char* out,
    size_t size,
    double bytes)
{
    static char const* const unit[] = { "B", "KB", "MB", "GB" };
    int step = 0;

    assert(out);
    assert(size >= 8);
    if( !(bytes > 0.0) )
        bytes = 0.0;
    while( bytes >= 1023.5 && step < 3 )
    {
        bytes /= 1024.0;
        step++;
    }
    if( bytes >= 1023.5 )
        bytes = 1023.0;
    if( step > 0 && bytes < 9.95 )
        snprintf(out, size, "%.1f %s", bytes, unit[step]);
    else
        snprintf(out, size, "%.0f %s", bytes, unit[step]);
}

/*
 * The Status page's one summary row, inside the chrome's 60 bytes whatever
 * the figures: "12.3 us/f, 41 hooks, 3 ev/min, 1.2 KB/min" (and ", up 0.4 KB"
 * on the web, the black box's posts a minute). Every figure is at most four
 * characters and every size seven, so the longest is 59 bytes -- the web's
 * "99.9 us/f, 999k hooks, 999k ev/min, 1023 KB/min, up 1023 KB".
 */
void
ToriTelemetry_FormatCost(
    struct ToriTelemetryRates const* rates,
    char* out,
    size_t size)
{
    ToriTelemetry_FormatCostAs(rates, TORI_TELEM_P_THIS == TORI_TELEM_P_WEB, out, size);
}

/* The cost row with or without the web's ", up" -- named apart so a test on
 * any platform can hold both spellings to the 60 bytes. */
void
ToriTelemetry_FormatCostAs(
    struct ToriTelemetryRates const* rates,
    int upload,
    char* out,
    size_t size)
{
    char us[8];
    char hooks[8];
    char events[8];
    char b[16];
    char up[16];

    assert(rates);
    assert(out);
    assert(size > 0);
    tori_telem_count(us, sizeof(us), rates->us_per_frame, 1);
    tori_telem_count(hooks, sizeof(hooks), rates->hooks_per_frame, 0);
    tori_telem_count(events, sizeof(events), rates->events_per_min, 0);
    tori_telem_bytes(b, sizeof(b), rates->bytes_per_min);
    if( upload )
    {
        tori_telem_bytes(up, sizeof(up), rates->upload_bytes_per_min);
        snprintf(out, size, "%s us/f, %s hooks, %s ev/min, %s/min, up %s", us, hooks, events, b, up);
    }
    else
        snprintf(out, size, "%s us/f, %s hooks, %s ev/min, %s/min", us, hooks, events, b);
}

/*
 * The heaviest sources by estimated time, as many as fit `size`, heaviest
 * first: "long_frame 0.80, task_runner 0.31 us". "-" when no source cost
 * anything measurable (under 0.005 us a frame).
 */
void
ToriTelemetry_FormatHeaviest(
    struct ToriTelemetryRates const* rates,
    char* out,
    size_t size)
{
    int order[TORI_TELEM_SRC_COUNT];
    int n = 0;
    size_t used = 0;

    assert(rates);
    assert(out);
    assert(size > 4);
    for( int i = 0; i < TORI_TELEM_SRC_COUNT; i++ )
    {
        int j;
        if( rates->src[i].us_per_frame < 0.005 )
            continue;
        j = n++;
        while( j > 0 && rates->src[order[j - 1]].us_per_frame < rates->src[i].us_per_frame )
        {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = i;
    }
    out[0] = '\0';
    for( int k = 0; k < n; k++ )
    {
        char item[64];
        int const w = snprintf(item, sizeof(item), "%s%s %.2f", k ? ", " : "",
            ToriTelemetry_SourceName((enum ToriTelemetrySource)order[k]), rates->src[order[k]].us_per_frame);
        /* Room for the item and the closing " us". */
        if( w < 0 || used + (size_t)w + 3 >= size )
            break;
        memcpy(out + used, item, (size_t)w + 1);
        used += (size_t)w;
    }
    if( used == 0 )
        snprintf(out, size, "-");
    else
        snprintf(out + used, size - used, " us");
}

void
ToriTelemetry_FormatSource(
    struct ToriTelemetryRates const* rates,
    enum ToriTelemetrySource src,
    char* out,
    size_t size)
{
    assert(rates);
    assert(src >= 0);
    assert(src < TORI_TELEM_SRC_COUNT);
    assert(out);
    assert(size > 0);
    snprintf(out, size, "%.2f us, %.1f hooks/frame, %.0f ev/min", rates->src[src].us_per_frame,
        rates->src[src].hooks_per_frame, rates->src[src].events_per_min);
}

#if !TORIRS_TELEMETRY

/* ---- compiled out: every entry answers "off" ---------------------------- */

void
ToriTelemetry_Init(void)
{
}

void
ToriTelemetry_SetClock(uint64_t (*clock_us)(void))
{
    assert(clock_us);
}

int
ToriTelemetry_Compiled(void)
{
    return 0;
}

int
ToriTelemetry_Master(void)
{
    return 0;
}

int
ToriTelemetry_MasterFromEnvironment(void)
{
    return 0;
}

char const*
ToriTelemetry_AliasValue(char const* env)
{
    assert(env);
    return NULL;
}

void
ToriTelemetry_SetMaster(int on)
{
    (void)on;
}

void
ToriTelemetry_SetSource(
    enum ToriTelemetrySource src,
    int on)
{
    (void)src;
    (void)on;
}

int
ToriTelemetry_SourceWanted(enum ToriTelemetrySource src)
{
    (void)src;
    return 0;
}

uint64_t
ToriTelemetry_Mask(void)
{
    return 0;
}



unsigned
ToriTelemetry_Sinks(enum ToriTelemetrySource src)
{
    (void)src;
    return 0;
}

void
ToriTelemetry_SetSinks(
    enum ToriTelemetrySource src,
    unsigned sinks)
{
    (void)src;
    (void)sinks;
}

int
ToriTelemetry_RingCopy(
    char* out,
    int max,
    int* out_src)
{
    assert(out);
    assert(max > 0);
    (void)out_src;
    return 0;
}

void
ToriTelemetry_FrameBegin(uint64_t now_us)
{
    (void)now_us;
}

void
ToriTelemetry_FrameWorkEnd(uint64_t now_us)
{
    (void)now_us;
}

uint64_t
ToriTelemetry_FrameBeginUs(void)
{
    return 0;
}

uint64_t
ToriTelemetry_FrameWorkEndUs(void)
{
    return 0;
}

void
ToriTelemetry_Snapshot(struct ToriTelemetrySnapshot* out)
{
    assert(out);
    memset(out, 0, sizeof(*out));
}

void
ToriTelemetry_Calibrate(void)
{
}

void
ToriTelemetry_Costs(struct ToriTelemetryCosts* out)
{
    assert(out);
    memset(out, 0, sizeof(*out));
}

void
ToriTelemetry_SetCosts(struct ToriTelemetryCosts const* costs)
{
    assert(costs);
}

void
ToriTelemetry_NoteUpload(
    uint64_t bytes,
    uint64_t posts)
{
    (void)bytes;
    (void)posts;
}

#endif /* !TORIRS_TELEMETRY */
