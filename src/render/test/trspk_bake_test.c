/*
 * The bake (3rd/trspk/core/trspk_bake.h) beside its zones (those are
 * test-trspk-zone's): the host's step, when a window is said to be whole, and the
 * retained group's page pool. A fake back end: a clock the bakes advance, buffers
 * that are only numbered. No GL.
 *
 *   make -C src test-trspk-bake            (and, BAKE_PROFILING,
 *   make -C src test-trspk-bake-profile     its reports well-formed)
 */
#include "core/trspk_bake.h"
#include "core/trspk_bake_profiling.h"
#include "core/trspk_host.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                                          \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

#if TORIRS_BAKE_PROFILING
/* The bake profile's reports, every test's: how many, and whether each is one
 * JSON object (balanced braces, no stray quote). */
static int g_reports;
static int g_reports_bad;
static int g_profiles;
static int g_profiles_whole;

static bool
fake_prof_on(
    void* ctx,
    uint32_t hooks,
    uint32_t clock_reads)
{
    (void)ctx;
    (void)hooks;
    (void)clock_reads;
    return true;
}

static void
fake_report(
    void* ctx,
    char const* kind,
    char const* json)
{
    int depth = 0;
    int quotes = 0;
    (void)ctx;
    g_reports++;
    for( char const* c = json; *c; c++ )
    {
        depth += *c == '{' ? 1 : *c == '}' ? -1 : 0;
        quotes += *c == '"' ? 1 : 0;
    }
    if( json[0] != '{' || depth != 0 || quotes % 2 != 0 )
    {
        g_reports_bad++;
        printf("  bad report %s %s\n", kind, json);
    }
    if( strcmp(kind, "bake_profile") == 0 )
    {
        g_profiles++;
        g_profiles_whole += strstr(json, "\"to_whole_ms\":-1.0") == NULL ? 1 : 0;
    }
}
#endif

#define FAKE_BUFFERS 4096

struct Fake
{
    struct TRSPK_Bake bake;
    struct ToriDraw_Scene* scene;
    uint64_t now;
    int now_calls;
    /* The fake's bake costs this many microseconds a vertex. */
    uint64_t us_per_vertex;
    uint32_t next_buffer;
    bool buffer_page[FAKE_BUFFERS];
    bool buffer_deleted[FAKE_BUFFERS];
    int pages_made;
    int zones_made;
    int buffers_deleted;
    int records_baked;
    int wholes;
};

static uint64_t
fake_now(void* ctx)
{
    struct Fake* f = (struct Fake*)ctx;
    f->now_calls++;
    return f->now;
}

static uint32_t
fake_buffer_create(
    void* ctx,
    uint32_t vertices,
    bool zone)
{
    struct Fake* f = (struct Fake*)ctx;
    uint32_t const buffer = ++f->next_buffer;
    (void)vertices;
    assert(buffer < FAKE_BUFFERS);
    f->buffer_page[buffer] = !zone;
    if( zone )
        f->zones_made++;
    else
        f->pages_made++;
    return buffer;
}

static void
fake_buffer_delete(
    void* ctx,
    uint32_t buffer)
{
    struct Fake* f = (struct Fake*)ctx;
    assert(buffer < FAKE_BUFFERS);
    CHECK(!f->buffer_deleted[buffer], "buffer %u deleted twice", buffer);
    f->buffer_deleted[buffer] = true;
    f->buffers_deleted++;
}

static void
fake_zone_bake(
    void* ctx,
    uint32_t zone,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    struct Fake* f = (struct Fake*)ctx;
    struct TRSPK_ZoneRecord const* r = trspk_zone_record(f->bake.zones, record);
    (void)zone;
    (void)vbo;
    (void)triangles;
    (void)vertex_base;
    f->records_baked++;
    /* Read directly, not through the back end's clock: the fake's cost. */
    f->now += (uint64_t)r->vertex_count * f->us_per_vertex;
}

static bool
fake_zone_upload(
    void* ctx,
    uint32_t buffer,
    const struct TRSPK_VBO* vbo,
    uint32_t first,
    uint32_t end)
{
    (void)ctx;
    (void)buffer;
    (void)vbo;
    (void)first;
    (void)end;
    return true;
}

static void
fake_zone_window(
    void* ctx,
    char const* what,
    const struct TRSPK_ZoneWindowStats* stats)
{
    (void)stats;
    if( strcmp(what, "whole") == 0 )
        ((struct Fake*)ctx)->wholes++;
}

/* The frame's ledger, on the fake's clock. */
#define PERIOD_US 16667u
static struct Ledger g_ledger;

static void
host_step(
    struct Fake* f,
    bool can_upload)
{
    g_ledger.now_ud = f;
    Ledger_Open(&g_ledger, f->now, PERIOD_US);
    Ledger_Drawn(&g_ledger, 0u);
    trspk_bake_host_step(&g_ledger, can_upload);
}

static void
fake_init(
    struct Fake* f,
    uint64_t gpu_world_cap_bytes)
{
    struct TRSPK_BakeBackend backend;
    struct TRSPK_BakeCaps caps;
    memset(f, 0, sizeof(*f));
    f->now = 1000000u;
    Ledger_Init(&g_ledger, fake_now, f);
    f->us_per_vertex = 1u;
    f->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(f->scene);
    memset(&backend, 0, sizeof(backend));
    backend.ctx = f;
    backend.now_us = fake_now;
    backend.buffer_create = fake_buffer_create;
    backend.buffer_delete = fake_buffer_delete;
    backend.zone_bake = fake_zone_bake;
    backend.zone_upload = fake_zone_upload;
    backend.zone_window = fake_zone_window;
#if TORIRS_BAKE_PROFILING
    backend.prof_on = fake_prof_on;
    backend.report = fake_report;
#endif
    memset(&caps, 0, sizeof(caps));
    caps.vertex_bytes = 52u;
    caps.layout = "fake";
    caps.gpu_world_cap_bytes = gpu_world_cap_bytes;
    caps.zone_format = TRSPK_VERTEX_FORMAT_ES3_OS241TFA;
    trspk_bake_init(&f->bake, &backend, caps);
}

static void
fake_free(struct Fake* f)
{
    trspk_bake_pool_release(&f->bake);
    trspk_bake_free(&f->bake);
    ToriDraw_SceneFree(f->scene);
    f->scene = NULL;
}

/* A window of `size` x `size` zones of four records, sent. */
static void
send_window(
    struct Fake* f,
    int size)
{
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    trspk_zone_present(&f->bake, 0, 0, size);
    for( int i = 0; i < size * size; i++ )
    {
        trspk_zone_begin(&f->bake, i % size, i / size, 1u);
        for( int r = 0; r < 4; r++ )
            trspk_zone_add(&f->bake, i % size, i / size, i * 4 + r, 0, 0, 900u, model, &position);
        trspk_zone_end(&f->bake, i % size, i / size);
    }
}

static void
bring_up(
    struct Fake* f,
    int x,
    int z)
{
    struct TRSPK_ZonePart const* parts;
    int const count = trspk_host_zone_parts(x, z, 1u, &parts);
    (void)f;
    for( int p = 0; p < count; p++ )
    {
        trspk_host_zone_bake(x, z, 1u, p, 0u, parts[p].vertices);
        CHECK(trspk_host_zone_buffer(x, z, 1u, p) && trspk_host_zone_send(x, z, 1u, p), "sent");
    }
}

/* A frame, and its step. */
static void
frame(struct Fake* f)
{
    trspk_bake_host_use(&f->bake);
    trspk_bake_drawn(&f->bake, f->now);
    host_step(f, true);
    f->now += PERIOD_US;
}

/* ---- the tests ------------------------------------------------------------ */

/* "whole" is said once a window, when all of it has been up for a while. */
static void
test_whole_is_said_once(void)
{
    struct Fake f;
    printf("TEST: a window is said to be whole once, when nothing more came for a while\n");
    fake_init(&f, 0u);
    frame(&f);
    send_window(&f, 2);
    for( int i = 0; i < 3; i++ )
    {
        bring_up(&f, i % 2, i / 2);
        for( int k = 0; k < 50; k++ )
            frame(&f);
        CHECK(f.wholes == 0, "one is missing");
    }
    bring_up(&f, 1, 1);
    for( uint32_t k = 1u; k < TRSPK_ZONE_WHOLE_FRAMES; k++ )
        frame(&f);
    CHECK(f.wholes == 0, "not yet");
    for( int k = 0; k < 100; k++ )
        frame(&f);
    CHECK(f.wholes == 1, "once (%d)", f.wholes);
    trspk_zone_present(&f.bake, 1, 0, 2);
    for( int k = 0; k < 100; k++ )
        frame(&f);
    CHECK(f.wholes == 2, "and of the next window (%d)", f.wholes);
    fake_free(&f);
}

static void
test_step_without_a_surface(void)
{
    struct Fake f;
    uint32_t before;
    printf("TEST: a frame that was not drawn is stepped; one without a surface, or a renderer, is not\n");
    fake_init(&f, 0u);
    host_step(&f, true);
    CHECK(f.bake.frame_serial == 0u, "the host does not use it yet");
    trspk_bake_host_use(&f.bake);
    host_step(&f, true);
    CHECK(f.bake.frame_serial == 1u, "used, and never drawn: stepped");
    frame(&f);
    before = f.bake.frame_serial;
    host_step(&f, true);
    CHECK(f.bake.frame_serial == before + 1u, "a skipped frame is stepped");
    host_step(&f, false);
    CHECK(f.bake.frame_serial == before + 1u, "no surface: not");
    fake_free(&f);
    /* Freed: nothing is stepped. */
    host_step(&f, true);
}

static void
test_pose_pages_never_written_in_flight(void)
{
    struct Fake f;
    uint32_t drawn_step[64];
    uint32_t previous = 0u;
    bool fresh = false;
    uint32_t first;
    printf("TEST: pose pages -- a page a frame in flight may read is written into another buffer\n");
    fake_init(&f, 0u);
    memset(drawn_step, 0, sizeof(drawn_step));
    first = trspk_bake_page_write(&f.bake, 0u, &previous, &fresh);
    CHECK(first != 0u && fresh && previous == 0u, "a new page: buffer %u fresh %d previous %u", first, fresh, previous);
    CHECK(f.buffer_page[first], "a page buffer is made as a page, not a zone's");
    /* Drawn this frame, then written before the frame's draws are issued:
     * nothing earlier drew it, so the same buffer. */
    trspk_bake_page_drawn(&f.bake, 0u);
    CHECK(trspk_bake_page_write(&f.bake, 0u, &previous, &fresh) == first && !fresh && previous == 0u,
        "a page only this frame draws was renamed");
    /* Drawn and written every frame: each write goes to a buffer no frame in
     * flight reads, the old one held; a small ring of buffers serves it. */
    for( int i = 0; i < 60; i++ )
    {
        uint32_t buffer;
        frame(&f);
        trspk_bake_page_drawn(&f.bake, 0u);
        buffer = trspk_bake_page_write(&f.bake, 0u, &previous, &fresh);
        CHECK(buffer != 0u && buffer < 64u, "frame %d: buffer %u", i, buffer);
        if( buffer == 0u || buffer >= 64u )
            break;
        CHECK(!fresh, "frame %d: an existing page called fresh", i);
        CHECK(previous != 0u, "frame %d: a page drawn last frame written in place", i);
        CHECK(drawn_step[buffer] == 0u || f.bake.frame_serial + 1u - drawn_step[buffer] > TRSPK_BAKE_FRAMES_IN_FLIGHT,
            "frame %d: buffer %u drawn at step %u is written at step %u", i, buffer, drawn_step[buffer],
            f.bake.frame_serial + 1u);
        drawn_step[buffer] = f.bake.frame_serial + 1u;
    }
    CHECK(f.pages_made <= (int)TRSPK_BAKE_FRAMES_IN_FLIGHT + 2, "a ring of %d page buffers", f.pages_made);
    /* Not drawn for a while: written in place again. */
    for( int i = 0; i < 5; i++ )
        frame(&f);
    {
        uint32_t const current = trspk_bake_page_buffer(&f.bake, 0u);
        CHECK(trspk_bake_page_write(&f.bake, 0u, &previous, &fresh) == current && previous == 0u,
            "an idle page was renamed");
    }
    /* The group emptied: its pages go back, then after the quiet period. */
    trspk_bake_pages_trim(&f.bake, 0u);
    CHECK(f.bake.pool.page_count == 0u, "pages left %u", f.bake.pool.page_count);
    for( uint32_t i = 0u; i < TRSPK_BAKE_POOL_QUIET_FRAMES + 16u; i++ )
        frame(&f);
    CHECK(f.bake.pool.spare_page_count == 0u, "spare pages left after the quiet period: %u",
        f.bake.pool.spare_page_count);
    CHECK(f.buffers_deleted == f.pages_made, "deleted %d of %d", f.buffers_deleted, f.pages_made);
    fake_free(&f);
}

#if !defined(_WIN32)
/* A page past the list ends the program, in a build without asserts as well: it would
 * be written over the pool. */
static void
test_no_page_past_the_list(void)
{
    int status = 0;
    pid_t child;
    printf("TEST: the static group's page list is never written past\n");
    fflush(stdout);
    child = fork();
    if( child == 0 )
    {
        struct Fake f;
        uint32_t previous;
        bool fresh;
        fake_init(&f, 0u);
        (void)trspk_bake_page_write(&f.bake, TRSPK_BAKE_POSE_PAGE_MAX - 1u, &previous, &fresh);
        if( f.bake.pool.page_count != TRSPK_BAKE_POSE_PAGE_MAX )
            _exit(3);
        (void)trspk_bake_page_write(&f.bake, TRSPK_BAKE_POSE_PAGE_MAX, &previous, &fresh);
        _exit(0);
    }
    CHECK(child > 0 && waitpid(child, &status, 0) == child, "the child ran");
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, "the page past the last aborts (status %d)", status);
}
#endif

static void
test_gpu_cap(void)
{
    printf("TEST: a lane's GPU cap: two scenes' pages, or one and sixteen in low memory mode\n");
    CHECK(trspk_bake_gpu_cap_bytes(16u, false) == 2ull * TRSPK_BAKE_SCENE_PAGE_CAP * TRSPK_PAGE_VERTICES * 16u,
        "two scenes' pages on a desktop");
    CHECK(
        trspk_bake_gpu_cap_bytes(16u, true) ==
            (TRSPK_BAKE_SCENE_PAGE_CAP + 16ull) * TRSPK_PAGE_VERTICES * 16u,
        "one scene and sixteen pages on a low-memory device");
}

int
main(void)
{
    test_whole_is_said_once();
    test_step_without_a_surface();
    test_pose_pages_never_written_in_flight();
#if !defined(_WIN32)
    test_no_page_past_the_list();
#endif
    test_gpu_cap();
#if TORIRS_BAKE_PROFILING
    /* Every report one JSON object, and the windows' captures closed whole. */
    printf("TEST: the bake profile's reports (%d, %d captures, %d whole)\n", g_reports, g_profiles, g_profiles_whole);
    CHECK(g_reports > 0 && g_reports_bad == 0, "%d of %d reports malformed", g_reports_bad, g_reports);
    CHECK(g_profiles > 0 && g_profiles_whole > 0, "no capture closed on a whole window");
    {
        char* json = trspk_bake_prof_json(1);
        CHECK(json && json[0] == '{', "the page's read");
        free(json);
    }
#endif
    if( g_failures )
    {
        printf("trspk_bake_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("trspk_bake_test: all passed\n");
    return 0;
}
