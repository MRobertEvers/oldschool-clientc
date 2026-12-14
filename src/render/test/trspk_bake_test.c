/*
 * The bake scheduler (3rd/trspk/core/trspk_bake.h) beside its zones (those
 * are test-trspk-zone's): the after-frame budget, the frame-locked rule, a
 * frame the renderer did not step, the retained group's page pool, and the
 * stage decision's pure rules. A fake back end: a clock the bakes advance,
 * buffers that are only numbered. No GL.
 *
 *   make -C src test-trspk-bake            (and, BAKE_PROFILING,
 *   make -C src test-trspk-bake-profile     its reports well-formed)
 */
#include "core/trspk_bake.h"
#include "core/trspk_bake_profiling.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    struct TRSPK_PrepBudget prep;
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
    /* The plan: 'z' a zone's record baked, 'f' a frame. */
    int log[20000];
    int log_count;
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
    if( f->log_count < (int)(sizeof(f->log) / sizeof(f->log[0])) - 1 )
    {
        f->log[f->log_count++] = 'z';
        f->log[f->log_count++] = record;
    }
    /* Read directly, not through the back end's clock: the fake's cost. */
    f->now += (uint64_t)r->vertex_count * f->us_per_vertex;
}

static bool
fake_zone_upload(
    void* ctx,
    uint32_t buffer,
    const struct TRSPK_VBO* vbo,
    uint32_t vertices)
{
    (void)ctx;
    (void)buffer;
    (void)vbo;
    (void)vertices;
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

static void
fake_init(
    struct Fake* f,
    uint64_t gpu_world_cap_bytes)
{
    struct TRSPK_BakeBackend backend;
    struct TRSPK_BakeCaps caps;
    memset(f, 0, sizeof(*f));
    f->now = 1000000u;
    f->us_per_vertex = 1u;
    trspk_prep_budget_init(&f->prep, NULL, NULL, TRSPK_PREP_TARGET_US, TRSPK_PREP_SLICE_US);
    f->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(f->scene);
    ToriDraw_SceneSetStageSupported(f->scene, true);
    memset(&backend, 0, sizeof(backend));
    backend.ctx = f;
    backend.now_us = fake_now;
    backend.scene = &f->scene;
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
    caps.stage_prebake = true;
    caps.vertex_bytes = 52u;
    caps.layout = "fake";
    caps.gpu_world_cap_bytes = gpu_world_cap_bytes;
    caps.zone_format = TRSPK_VERTEX_FORMAT_ES3_OS241TFA;
    trspk_bake_init(&f->bake, &f->prep, &backend, caps);
}

static void
fake_free(struct Fake* f)
{
    trspk_bake_pool_release(&f->bake);
    trspk_bake_free(&f->bake);
    ToriDraw_SceneFree(f->scene);
    f->scene = NULL;
}

/* A size x size window from (bx, bz) of zones of `records` records of
 * `faces` faces, sent and presented as a build in place. */
static void
window_in_place(
    struct Fake* f,
    int bx,
    int bz,
    int size,
    uint64_t key,
    int records,
    uint32_t faces)
{
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    for( int z = 0; z < size; z++ )
        for( int x = 0; x < size; x++ )
        {
            trspk_zone_begin(&f->bake, bx + x, bz + z, key);
            for( int i = 0; i < records; i++ )
                trspk_zone_add(&f->bake, bx + x, bz + z, ((x * 64 + z) * 64) + i + (int)key * 100000, 0, 0,
                    faces * 3u, model, &position);
            trspk_zone_end(&f->bake, bx + x, bz + z);
        }
    trspk_zone_present(&f->bake, bx, bz, size);
}

/* One frame: its draws ask for every record of the presented window, then the
 * after-frame step after `work_us` of the frame's own work. Returns the draws
 * held. */
static int
frame(
    struct Fake* f,
    uint64_t work_us)
{
    struct TRSPK_ZoneTable const* table = f->bake.zones;
    uint64_t const start = f->now;
    int held = 0;
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        if( !zone->presented )
            continue;
        for( uint32_t i = 0u; i < zone->record_count; i++ )
        {
            struct TRSPK_ZoneRecord const* r = trspk_zone_record(table, zone->records[i]);
            held += trspk_bake_hold(&f->bake, r->element_id, r->anim_index, r->pose_id) ? 1 : 0;
        }
    }
    f->now += work_us;
    trspk_bake_frame(&f->bake, start);
    f->now += 1000u; /* to the next frame */
    if( f->log_count < (int)(sizeof(f->log) / sizeof(f->log[0])) - 1 )
    {
        f->log[f->log_count++] = 'f';
        f->log[f->log_count++] = held;
    }
    return held;
}

/* ---- the tests ------------------------------------------------------------ */

/* The after-frame budget is the lane's (trspk_prep.h): a native lane keeps
 * 6/4 ms -- its frame's work is on screen as it is -- and WebGL2's rAF-paced
 * lane takes 12/10; TORIRS_PREP_TARGET_US / _SLICE_US override either. */
static void
test_prep_budget_per_lane(void)
{
    struct TRSPK_PrepBudget prep;
    printf("TEST: the after-frame budget is the lane's: 6/4 ms natively, 12/10 ms on WebGL2, the environment over both\n");
    trspk_prep_budget_init(&prep, NULL, NULL, TRSPK_PREP_TARGET_US, TRSPK_PREP_SLICE_US);
    CHECK(prep.prep_target_us == 6000u && prep.prep_slice_us == 4000u, "native %llu/%llu",
        (unsigned long long)prep.prep_target_us, (unsigned long long)prep.prep_slice_us);
    trspk_prep_budget_init(&prep, "", "", TRSPK_PREP_TARGET_US, TRSPK_PREP_SLICE_US);
    CHECK(prep.prep_target_us == 6000u && prep.prep_slice_us == 4000u, "empty strings are the defaults");
    trspk_prep_budget_init(&prep, NULL, NULL, TRSPK_PREP_TARGET_US_WEBGL2, TRSPK_PREP_SLICE_US_WEBGL2);
    CHECK(prep.prep_target_us == 12000u && prep.prep_slice_us == 10000u, "WebGL2 %llu/%llu",
        (unsigned long long)prep.prep_target_us, (unsigned long long)prep.prep_slice_us);
    trspk_prep_budget_init(&prep, "7000", "3000", TRSPK_PREP_TARGET_US_WEBGL2, TRSPK_PREP_SLICE_US_WEBGL2);
    CHECK(prep.prep_target_us == 7000u && prep.prep_slice_us == 3000u, "the environment %llu/%llu",
        (unsigned long long)prep.prep_target_us, (unsigned long long)prep.prep_slice_us);
}

static void
test_budget_never_collapses(void)
{
    struct TRSPK_PrepBudget prep;
    struct Fake f;
    int frames = 0;
    printf("TEST: the budget never collapses on a heavy frame; a window with holes gets the in-place slice\n");
    trspk_prep_budget_init(&prep, NULL, NULL, TRSPK_PREP_TARGET_US, TRSPK_PREP_SLICE_US);
    prep.frame_elapsed_us = 50000u; /* a 50 ms frame */
    CHECK(trspk_prep_slice_us(&prep, 20000u) == prep.prep_floor_us, "a heavy frame gets the floor: %llu",
        (unsigned long long)trspk_prep_slice_us(&prep, 20000u));
    CHECK(prep.prep_floor_us >= 2000u, "floor %llu", (unsigned long long)prep.prep_floor_us);
    /* A sent stage on a frame twice the target (a slow device's, whose floor
     * never bakes a region by the swap deadline): prep_stage_wait_us. */
    CHECK(trspk_prep_stage_wait_slice_us(&prep, 20000u) == prep.prep_stage_wait_us, "sent stage on a heavy frame: %llu",
        (unsigned long long)trspk_prep_stage_wait_slice_us(&prep, 20000u));
    CHECK(prep.prep_stage_wait_us > prep.prep_inplace_us, "stage wait %llu", (unsigned long long)prep.prep_stage_wait_us);
    /* A frame under twice the target (a fast device) keeps the plain slice. */
    prep.frame_elapsed_us = 1000u;
    CHECK(trspk_prep_stage_wait_slice_us(&prep, 2000u) == trspk_prep_slice_us(&prep, 2000u), "a light frame");
    CHECK(trspk_prep_slice_us(&prep, 0u) == prep.prep_slice_us, "a light frame's slice is capped");
    prep.frame_elapsed_us = prep.prep_target_us;
    CHECK(trspk_prep_stage_wait_slice_us(&prep, prep.prep_target_us - 1u) ==
              trspk_prep_slice_us(&prep, prep.prep_target_us - 1u),
        "just under twice the target keeps the plain slice");
    /* A window presented before it is up, on 50 ms frames: each frame bakes
     * prep_inplace_us of it (1 us a vertex), not the floor. 16 zones of 900
     * vertices: whole in 2 frames at 10 ms, 8 at the 2 ms floor. */
    fake_init(&f, 0u);
    trspk_bake_host_frame_begin(false);
    f.prep.frame_elapsed_us = 50000u;
    window_in_place(&f, 0, 0, 4, 1u, 10, 30u);
    while( trspk_bake_world_pending(&f.bake) && frames < 100 )
    {
        (void)frame(&f, 20000u);
        frames++;
    }
    CHECK(frames <= 2, "a window with holes was whole in %d frames", frames);
    fake_free(&f);
}

/* Two runs of the same work, frame locked, at very different speeds. */
static int
run_locked_plan(
    struct Fake* f,
    uint64_t us_per_vertex,
    int frames_out[16])
{
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    int prepared = -1;
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    fake_init(f, 0u);
    f->us_per_vertex = us_per_vertex;
    trspk_bake_host_frame_begin(true);
    window_in_place(f, 0, 0, 3, 1u, 40, 800u);
    for( int i = 0; i < 8; i++ )
        frames_out[i] = frame(f, 0u);
    /* A stage beside it: all sent at once (the scene's stage over an empty
     * pool), its zones sent to the module directly. */
    ToriDraw_SceneSetDeferredPool(f->scene, TORIDRAW_SCENE_POOL_STATIC_VIEW(3));
    ToriDraw_SceneSetZoneWindow(f->scene, TORIDRAW_SCENE_POOL_STATIC_VIEW(3), 80, 80, 8);
    ToriDraw_SceneStageBegin(f->scene, TORIDRAW_SCENE_POOL_STATIC_VIEW(3));
    while( !ToriDraw_SceneStageStep(f->scene, 1000) )
    {
    }
    for( int z = 0; z < 9; z++ )
    {
        trspk_zone_begin(&f->bake, 10 + z, 10, 2u);
        for( int i = 0; i < 40; i++ )
            trspk_zone_add(&f->bake, 10 + z, 10, 50000 + z * 64 + i, 0, 0, 2400u, model, &position);
        trspk_zone_end(&f->bake, 10 + z, 10);
    }
    for( int i = 8; i < 16; i++ )
    {
        frames_out[i] = frame(f, 0u);
        if( prepared < 0 && ToriDraw_SceneStagePrepared(f->scene) )
            prepared = i;
    }
    trspk_bake_host_frame_begin(false);
    return prepared;
}

static void
test_frame_locked_reads_no_clock(void)
{
    static struct Fake a;
    static struct Fake b;
    int held_a[16];
    int held_b[16];
    int prepared_a;
    int prepared_b;
    printf("TEST: frame locked, the bake reads no clock: a slow machine bakes, draws and prepares the same\n");
    prepared_a = run_locked_plan(&a, 1u, held_a);
    prepared_b = run_locked_plan(&b, 900u, held_b);
    CHECK(a.log_count == b.log_count && memcmp(a.log, b.log, (size_t)a.log_count * sizeof(int)) == 0,
        "the plans differ (%d vs %d entries)", a.log_count, b.log_count);
    CHECK(memcmp(held_a, held_b, sizeof(held_a)) == 0, "the held draws differ");
    CHECK(prepared_a >= 0 && prepared_a == prepared_b, "prepared on frame %d vs %d", prepared_a, prepared_b);
#if !TORIRS_BAKE_PROFILING
    CHECK(a.now_calls == 0 && b.now_calls == 0, "the clock was read %d / %d times", a.now_calls, b.now_calls);
#endif
    CHECK(held_a[0] == 9 * 40 && held_a[7] == 0, "held %d first, %d once whole", held_a[0], held_a[7]);
    fake_free(&a);
    fake_free(&b);
}

static void
test_withheld_frame_bakes(void)
{
    struct Fake f;
    uint32_t before;
    printf("TEST: a frame the renderer did not step (skipped, held) still bakes; a surfaceless one does not\n");
    fake_init(&f, 0u);
    trspk_bake_host_frame_begin(true);
    window_in_place(&f, 0, 0, 4, 1u, 40, 800u);
    (void)frame(&f, 0u); /* the renderer stepped once: it is the active one */
    before = f.bake.zones->queue_count;
    CHECK(before > 0u, "nothing left to bake");
    trspk_bake_host_frame_begin(true);
    trspk_bake_host_frame_end(false);
    CHECK(f.bake.zones->queue_count == before, "a frame without a surface baked");
    for( int i = 0; i < 20 && f.bake.zones->queue_count > 0u; i++ )
    {
        trspk_bake_host_frame_begin(true);
        trspk_bake_host_frame_end(true);
    }
    CHECK(f.bake.zones->queue_count == 0u, "%u left after twenty undrawn frames", f.bake.zones->queue_count);
    CHECK(f.wholes == 1, "whole said %d times", f.wholes);
    trspk_bake_host_frame_begin(false);
    fake_free(&f);
    /* Freed: no scheduler is stepped. */
    trspk_bake_host_frame_begin(false);
    trspk_bake_host_frame_end(true);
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
        (void)frame(&f, 0u);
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
        (void)frame(&f, 0u);
    {
        uint32_t const current = trspk_bake_page_buffer(&f.bake, 0u);
        CHECK(trspk_bake_page_write(&f.bake, 0u, &previous, &fresh) == current && previous == 0u,
            "an idle page was renamed");
    }
    /* The group emptied: its pages go back, then after the quiet period. */
    trspk_bake_pages_trim(&f.bake, 0u);
    CHECK(f.bake.pool.page_count == 0u, "pages left %u", f.bake.pool.page_count);
    for( uint32_t i = 0u; i < TRSPK_BAKE_POOL_QUIET_FRAMES + 16u; i++ )
        (void)frame(&f, 0u);
    CHECK(f.bake.pool.spare_page_count == 0u, "spare pages left after the quiet period: %u",
        f.bake.pool.spare_page_count);
    CHECK(f.buffers_deleted == f.pages_made, "deleted %d of %d", f.buffers_deleted, f.pages_made);
    fake_free(&f);
}

/* The pending (not presented) zones uploaded, and still queued. */
static void
count_pending(
    struct Fake const* f,
    int* out_up,
    int* out_queued)
{
    struct TRSPK_ZoneTable const* table = f->bake.zones;
    *out_up = 0;
    *out_queued = 0;
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        if( !zone->pending || zone->presented )
            continue;
        *out_up += zone->state == TRSPK_ZONE_UPLOADED ? 1 : 0;
        *out_queued += zone->state == TRSPK_ZONE_QUEUED ? 1 : 0;
    }
}

/* The stage's prebake stays within the lane's GPU cap, zone by zone: the
 * zones' buffers (the drawn window's and the stage's so far, not the free
 * list's) and the next zone's size class. What does not fit waits for the
 * present, when the drawn zones the new window does not keep give their room. */
static void
test_prebake_within_gpu_cap(void)
{
    struct Fake f;
    uint64_t const zone_bytes = (uint64_t)trspk_zone_class_vertices(3u * 90u) * 52u;
    int up;
    int queued;
    printf("TEST: a stage's prebake keeps the zones' buffers within the GPU cap; the rest bakes after the present\n");
    /* Room for the drawn 2x2 window and two more zones. */
    fake_init(&f, 6u * zone_bytes);
    trspk_bake_host_frame_begin(true);
    window_in_place(&f, 0, 0, 2, 1u, 3, 30u);
    for( int i = 0; i < 4; i++ )
        (void)frame(&f, 0u);
    CHECK(f.bake.zones->buffer_vertices * 52u == 4u * zone_bytes, "the drawn window holds four zones' buffers");
    /* The next window, one column over: four new zones, none presented. */
    {
        struct ToriDraw_ModelHandle model;
        struct ToriDraw_Position position;
        memset(&model, 0, sizeof(model));
        memset(&position, 0, sizeof(position));
        for( int z = 0; z < 2; z++ )
            for( int x = 2; x < 4; x++ )
            {
                trspk_zone_begin(&f.bake, x, z, 2u);
                for( int i = 0; i < 3; i++ )
                    trspk_zone_add(&f.bake, x, z, 900000 + (x * 64 + z) * 64 + i, 0, 0, 90u, model, &position);
                trspk_zone_end(&f.bake, x, z);
            }
    }
    for( int i = 0; i < 8; i++ )
        (void)frame(&f, 0u);
    count_pending(&f, &up, &queued);
    CHECK(up == 2 && queued == 2, "two of the four prebaked within the cap (up %d, queued %d)", up, queued);
    CHECK(f.bake.zones->buffer_vertices * 52u - f.bake.zones->free_vertices * 52u <= 6u * zone_bytes,
        "the zones' buffers past the cap");
    /* Presented: the old window's zones go, and the rest is baked. */
    trspk_zone_present(&f.bake, 2, 0, 2);
    for( int i = 0; i < 8; i++ )
        (void)frame(&f, 0u);
    {
        struct TRSPK_ZoneTable const* table = f.bake.zones;
        int presented_up = 0;
        for( uint32_t z = 0u; z < table->high; z++ )
            presented_up += table->zones[z].presented && table->zones[z].state == TRSPK_ZONE_UPLOADED ? 1 : 0;
        CHECK(presented_up == 4, "the window was not made whole after its present (%d up)", presented_up);
    }
    trspk_bake_host_frame_begin(false);
    fake_free(&f);

    /* No cap (GL3, D3D9): the stage prebakes whole. */
    fake_init(&f, 0u);
    trspk_bake_host_frame_begin(true);
    window_in_place(&f, 0, 0, 2, 1u, 3, 30u);
    {
        struct ToriDraw_ModelHandle model;
        struct ToriDraw_Position position;
        memset(&model, 0, sizeof(model));
        memset(&position, 0, sizeof(position));
        for( int x = 2; x < 4; x++ )
        {
            trspk_zone_begin(&f.bake, x, 0, 2u);
            trspk_zone_add(&f.bake, x, 0, 950000 + x, 0, 0, 90u, model, &position);
            trspk_zone_end(&f.bake, x, 0);
        }
    }
    for( int i = 0; i < 8; i++ )
        (void)frame(&f, 0u);
    count_pending(&f, &up, &queued);
    CHECK(up == 2 && queued == 0, "without a cap the stage was not prebaked whole (up %d, queued %d)", up, queued);
    trspk_bake_host_frame_begin(false);
    fake_free(&f);
}

static void
test_device_cap(void)
{
    static uint64_t const mib = 1ull << 20;
    static uint64_t const gib = 1ull << 30;
    printf("TEST: the device's cap: an eighth of what the device reports, a 2 GB device's when it reports nothing\n");
    CHECK(trspk_bake_device_world_cap_bytes(0u) == trspk_bake_device_world_cap_bytes(2u * gib),
        "a device that reports nothing is not taken for a 2 GB one");
    CHECK(trspk_bake_device_world_cap_bytes(2u * gib) == 256u * mib, "a 2 GB device's cap is not 256 MiB");
    CHECK(trspk_bake_device_world_cap_bytes(8u * gib) == 1024u * mib, "an 8 GB device's cap is not 1 GiB");
}

/* The job's GPU figures: the zones' filled bytes, against the lane's cap -- or
 * no cap at all (GL3, D3D9: the heap decides). */
static void
test_stage_gpu_cap(void)
{
    struct Fake f;
    uint64_t in_use;
    uint64_t cap;
    printf("TEST: the stage's GPU figures: filled bytes against the lane's cap, none without one\n");
    CHECK(trspk_bake_gpu_cap_bytes(16u, false) == 2ull * TRSPK_BAKE_SCENE_PAGE_CAP * TRSPK_PAGE_VERTICES * 16u,
        "two scenes' pages on a desktop");
    CHECK(trspk_bake_gpu_cap_bytes(16u, true) == (TRSPK_BAKE_SCENE_PAGE_CAP + 16ull) * TRSPK_PAGE_VERTICES * 16u,
        "one scene and sixteen pages on a low-memory device");
    fake_init(&f, 0u);
    trspk_bake_host_frame_begin(true);
    window_in_place(&f, 0, 0, 2, 1u, 3, 30u);
    (void)frame(&f, 0u);
    ToriDraw_SceneStageGpu(f.scene, &in_use, &cap);
    CHECK(cap == 0u, "no GPU cap said: %llu", (unsigned long long)cap);
    CHECK(in_use == 4ull * 3u * 90u * 52u, "in use: the filled bytes (%llu)", (unsigned long long)in_use);
    fake_free(&f);
    fake_init(&f, 156ull << 20);
    window_in_place(&f, 0, 0, 2, 1u, 3, 30u);
    (void)frame(&f, 0u);
    ToriDraw_SceneStageGpu(f.scene, &in_use, &cap);
    CHECK(cap == 156ull << 20, "the lane's cap, whole: %llu", (unsigned long long)cap);
    trspk_bake_host_frame_begin(false);
    fake_free(&f);
}

int
main(void)
{
    test_prep_budget_per_lane();
    test_budget_never_collapses();
    test_frame_locked_reads_no_clock();
    test_withheld_frame_bakes();
    test_pose_pages_never_written_in_flight();
    test_prebake_within_gpu_cap();
    test_device_cap();
    test_stage_gpu_cap();
#if TORIRS_BAKE_PROFILING
    /* Every report one JSON object, and the in-place windows' captures closed
     * whole. */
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
