/*
 * The bake scheduler (3rd/trspk/core/trspk_bake.h) against a fake back end:
 * a clock that the bakes advance, bakes and uploads that are only counted.
 *
 *   make -C src test-trspk-bake
 */
#include "core/trspk_bake.h"
#include "core/trspk_world_build.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#if TORIRS_BAKE_PROFILING
/* The bake profile's reports, in order, every test's: what a renderer would
 * say (kind, then the JSON), checked against the golden at the end. */
static char g_reports[1u << 20];
static size_t g_reports_len;
/* The host's bake_profile bit (backend.prof_on), and what it was handed. */
static bool g_prof_off;
static uint64_t g_prof_hooks;
static uint64_t g_prof_clock_reads;

static bool
fake_prof_on(
    void* ctx,
    uint32_t hooks,
    uint32_t clock_reads)
{
    (void)ctx;
    g_prof_hooks += hooks;
    g_prof_clock_reads += clock_reads;
    return !g_prof_off;
}

static void
fake_report(
    void* ctx,
    char const* kind,
    char const* json)
{
    int n;
    (void)ctx;
    n = snprintf(g_reports + g_reports_len, sizeof(g_reports) - g_reports_len, "%s %s\n", kind, json);
    assert(n > 0 && g_reports_len + (size_t)n < sizeof(g_reports));
    g_reports_len += (size_t)n;
}
#endif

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

#define LOG_MAX 200000
/* The fake's arena: 4 pages, as the ES3 lanes declare. */
#define FAKE_ARENA_PAGES 4u
#define FAKE_ARENA_VERTICES (FAKE_ARENA_PAGES * TRSPK_PAGE_VERTICES)

/* The scene's pool the stage is sent from: an empty one, so "every add sent"
 * is one step (ToriDraw_SceneStageBatchStep). */
#define FAKE_STAGE_POOL TORIDRAW_SCENE_POOL_STATIC_VIEW(3)

struct Fake
{
    struct TRSPK_WorldBuild build;
    struct TRSPK_Bake bake;
    /* A real scene: the module asks it whether the stage's adds were all
     * sent, and tells it the stage is prepared. */
    struct ToriDraw_Scene* scene;
    uint64_t now;
    uint64_t bake_cost_us;
    bool adds_sent;
    int bakes;
    int bakes_in_draw; /* bakes while a draw is being asked about */
    bool in_draw;
    int world_uploads;
    int stage_uploads;
    /* records baked since the side's last upload, summed over its uploads */
    uint32_t world_new_sent;
    uint32_t stage_new_sent;
    int stage_reserves;
    int stage_releases;
    int prepared;
    int whole;
    int now_calls; /* the clock reads, behaviour's or not */
    /* THE GPU POOL: arenas each side's upload reached, buffers made and
     * deleted. */
    uint32_t want_arenas[2];
    uint32_t next_buffer;
    int arenas_made;
    int pages_made;
    int buffers_deleted;
    int incomplete_uploads;
    /* The upload walks its dirty span page by page, as es3_upload_build
     * does, and counts the pages it would have read that hold no bytes (a
     * transient VBO's page given back). */
    bool walk_pages;
    int released_reads;
    /* The drawn build's upload is refused (a buffer the GPU would not make),
     * as a lane reports it (trspk_bake_note_world_upload). */
    bool world_upload_refused;
    /* the plan, for determinism: 'b' side record, 'u' side */
    int log[LOG_MAX];
    int log_count;
};

static void
fake_log(
    struct Fake* f,
    int a,
    int b)
{
    if( f->log_count + 2 <= LOG_MAX )
    {
        f->log[f->log_count++] = a;
        f->log[f->log_count++] = b;
    }
}

static uint64_t
fake_now(void* ctx)
{
    ((struct Fake*)ctx)->now_calls++;
    return ((struct Fake*)ctx)->now;
}

static void
fake_bake(
    void* ctx,
    struct TRSPK_WorldSlot* slot,
    int record)
{
    struct Fake* f = (struct Fake*)ctx;
    struct TRSPK_Batch32Reservation reservation;
    trspk_world_record_take(slot, record, &reservation);
    f->bakes++;
    if( f->in_draw )
        f->bakes_in_draw++;
    f->now += f->bake_cost_us;
    fake_log(f, slot == &f->build.world ? 'w' : 's', record);
}

static uint64_t
fake_upload(
    void* ctx,
    enum TRSPK_BakeSide side,
    bool* out_complete)
{
    struct Fake* f = (struct Fake*)ctx;
    if( side == TRSPK_BAKE_SIDE_WORLD )
    {
        trspk_bake_note_world_upload(&f->bake, !f->world_upload_refused);
        f->world_uploads++;
        f->world_new_sent += f->build.world.baked_seq - f->build.world.uploaded_seq;
    }
    else
    {
        f->stage_uploads++;
        f->stage_new_sent += f->build.stage.baked_seq - f->build.stage.uploaded_seq;
    }
    fake_log(f, 'u', (int)side);
    *out_complete = true;
    if( f->walk_pages && !f->bake.pooled )
    {
        struct TRSPK_WorldSlot const* slot = side == TRSPK_BAKE_SIDE_WORLD ? &f->build.world : &f->build.stage;
        struct TRSPK_VBO* vbo = slot->batch ? trspk_batch32_vbo(slot->batch) : NULL;
        if( vbo && trspk_vbo_is_dirty(vbo) )
        {
            uint32_t const end = vbo->dirty_end < vbo->vertex_count ? vbo->dirty_end : vbo->vertex_count;
            for( uint32_t v = vbo->dirty_first; v < end; v = (v & ~TRSPK_PAGE_MASK) + TRSPK_PAGE_VERTICES )
                if( vbo->pages && !vbo->pages[v >> TRSPK_PAGE_SHIFT] )
                    f->released_reads++;
            trspk_vbo_clear_dirty(vbo);
        }
    }
    /* A pooled back end sends each arena's run to its arena's buffer: the
     * arenas the side's vertices reach. */
    if( f->bake.pooled )
    {
        struct TRSPK_WorldSlot const* slot = side == TRSPK_BAKE_SIDE_WORLD ? &f->build.world : &f->build.stage;
        struct TRSPK_VBO* vbo = slot->batch ? trspk_batch32_vbo(slot->batch) : NULL;
        uint32_t const vertices = vbo ? vbo->vertex_count : 0u;
        f->want_arenas[side] = (vertices + FAKE_ARENA_VERTICES - 1u) / FAKE_ARENA_VERTICES;
        for( uint32_t k = 0u; k < f->want_arenas[side]; k++ )
            if( !trspk_bake_arena_take(&f->bake, side, k) )
            {
                f->incomplete_uploads++;
                *out_complete = false;
                /* As es3_upload_build: what reached this arena stays dirty,
                 * what was before it went up. */
                if( trspk_vbo_is_dirty(vbo) )
                {
                    uint32_t const first = vbo->dirty_first > k * FAKE_ARENA_VERTICES ? vbo->dirty_first
                                                                                      : k * FAKE_ARENA_VERTICES;
                    uint32_t const end = vbo->dirty_end < vertices ? vbo->dirty_end : vertices;
                    trspk_vbo_clear_dirty(vbo);
                    if( end > first )
                        trspk_vbo_mark_dirty_range(vbo, first, end - first);
                }
                break;
            }
        if( vbo && *out_complete )
            trspk_vbo_clear_dirty(vbo);
    }
    return 1u;
}

static uint32_t
fake_buffer_create(
    void* ctx,
    uint32_t vertices,
    bool arena)
{
    struct Fake* f = (struct Fake*)ctx;
    assert(vertices == (arena ? FAKE_ARENA_VERTICES : TRSPK_PAGE_VERTICES));
    if( arena )
        f->arenas_made++;
    else
        f->pages_made++;
    return ++f->next_buffer;
}

static void
fake_buffer_delete(
    void* ctx,
    uint32_t buffer)
{
    (void)buffer;
    ((struct Fake*)ctx)->buffers_deleted++;
}

static void
fake_stage_reserve(
    void* ctx,
    uint64_t vertices)
{
    struct Fake* f = (struct Fake*)ctx;
    f->stage_reserves++;
    trspk_batch32_reserve_vertices(f->build.stage.batch, (uint32_t)vertices);
}

/* The scene's stage is all sent when the fake says so. */
static void
fake_scene_sync(struct Fake* f)
{
    if( f->adds_sent && ToriDraw_SceneStageBatchOpen(f->scene) )
        while( !ToriDraw_SceneStageBatchStep(f->scene, 1000) )
        {
        }
}

static void
adds_sent(
    struct Fake* f,
    bool sent)
{
    f->adds_sent = sent;
    fake_scene_sync(f);
}

static void
fake_stage_prepared(
    void* ctx,
    int batch_id)
{
    (void)batch_id;
    ((struct Fake*)ctx)->prepared++;
}

static void
fake_stage_release(void* ctx)
{
    struct Fake* f = (struct Fake*)ctx;
    f->stage_releases++;
    trspk_world_build_stage_release(&f->build);
}

static void
fake_world_whole(void* ctx)
{
    ((struct Fake*)ctx)->whole++;
}

static struct TRSPK_BakeCaps
caps_default(void)
{
    struct TRSPK_BakeCaps caps;
    memset(&caps, 0, sizeof(caps));
    caps.stage_prebake = true;
    caps.vertex_bytes = 52u;
    return caps;
}

static void
fake_init_with(
    struct Fake* f,
    struct TRSPK_BakeCaps caps,
    bool pooled)
{
    struct TRSPK_BakeBackend backend;
    memset(f, 0, sizeof(*f));
    f->now = 1000000u;
    f->bake_cost_us = 10u;
    trspk_world_build_init(&f->build, TRSPK_VERTEX_FORMAT_ES3_OS241TFA, NULL, NULL, TRSPK_PREP_TARGET_US,
        TRSPK_PREP_SLICE_US);
    f->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(f->scene);
    ToriDraw_SceneSetBatchStaging(f->scene, true);
    ToriDraw_SceneSetDeferredPool(f->scene, FAKE_STAGE_POOL);
    memset(&backend, 0, sizeof(backend));
    backend.ctx = f;
    backend.now_us = fake_now;
    backend.bake = fake_bake;
    backend.upload = fake_upload;
    backend.stage_reserve = fake_stage_reserve;
    backend.scene = &f->scene;
    backend.stage_prepared = fake_stage_prepared;
    backend.stage_release = fake_stage_release;
    backend.world_whole = fake_world_whole;
#if TORIRS_BAKE_PROFILING
    backend.report = fake_report;
    backend.prof_on = fake_prof_on;
#endif
    if( pooled )
    {
        backend.buffer_create = fake_buffer_create;
        backend.buffer_delete = fake_buffer_delete;
    }
    trspk_bake_init(&f->bake, &f->build, &backend, caps);
}

static void
fake_init(
    struct Fake* f,
    struct TRSPK_BakeCaps caps)
{
    fake_init_with(f, caps, false);
}

static void
fake_free(struct Fake* f)
{
    trspk_bake_free(&f->bake);
    trspk_world_build_free(&f->build);
    ToriDraw_SceneFree(f->scene);
    f->scene = NULL;
}

static void
add_records(
    struct TRSPK_WorldSlot* slot,
    int first_element,
    int count)
{
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    for( int i = 0; i < count; i++ )
        trspk_world_record_add(slot, first_element + i, 0, 0, 3u * (uint32_t)(10 + i % 50), model, &position);
}

/* An in-place build: BEGIN, `count` adds, END. */
static void
in_place(
    struct Fake* f,
    int batch_id,
    int count)
{
    trspk_world_slot_drop(&f->build.world);
    trspk_world_slot_begin(&f->build.world, batch_id);
    trspk_bake_event(&f->bake, TRSPK_BAKE_EV_BEGIN);
    add_records(&f->build.world, 0, count);
    CHECK(trspk_world_build_end(&f->build, batch_id), "END");
    trspk_bake_event(&f->bake, TRSPK_BAKE_EV_END);
}

static void
stage_begin(
    struct Fake* f,
    int batch_id,
    int count)
{
    /* As every lane does first (trspk_bake_release_retired). */
    trspk_bake_release_retired(&f->bake);
    (void)trspk_world_build_stage_ensure(&f->build);
    trspk_world_slot_drop(&f->build.stage);
    trspk_world_build_stage_begin(&f->build, batch_id);
    trspk_bake_event(&f->bake, TRSPK_BAKE_EV_STAGE_BEGIN);
    add_records(&f->build.stage, 0, count);
    /* The scene's side: a stage of its own, its adds sent when the fake says. */
    if( ToriDraw_SceneStageBatchOpen(f->scene) )
    {
        ToriDraw_SceneStageBatchForget(f->scene);
        ToriDraw_SceneSetBatchStaging(f->scene, true);
    }
    /* The pool the stage builds is deferred for the build, as the job sets it
     * before each staged build (app_world_job.c). fake_init sets it for the
     * first; the commit's adoption (scene_adopt_stage) clears it, so a stage
     * after an adoption sets it again. */
    if( f->scene->deferred_pool_plus1 == 0 )
        ToriDraw_SceneSetDeferredPool(f->scene, FAKE_STAGE_POOL);
    ToriDraw_SceneStageBatchBegin(f->scene, FAKE_STAGE_POOL);
    fake_scene_sync(f);
}

static void
swap(
    struct Fake* f,
    int batch_id)
{
    trspk_world_slot_drop(&f->build.world);
    trspk_world_build_swap(&f->build, batch_id);
    trspk_bake_event(&f->bake, TRSPK_BAKE_EV_SWAP);
}

/* One frame: its draws ask for `drawn` elements, then the after-frame step.
 * `frame_work_us`: what the frame cost before the step. */
static int
frame(
    struct Fake* f,
    int drawn,
    uint64_t frame_work_us)
{
    int held = 0;
    uint64_t const start = f->now;
    f->in_draw = true;
    f->build.frame_elapsed_us = 0u;
    for( int e = 0; e < drawn; e++ )
        held += trspk_bake_hold(&f->bake, e, 0, 0) ? 1 : 0;
    (void)trspk_bake_upload_world(&f->bake);
    f->in_draw = false;
    f->now += frame_work_us;
    trspk_bake_frame(&f->bake, start);
    f->now += 1000u; /* to the next frame */
    return held;
}

static void
test_budget_never_collapses(void)
{
    struct Fake f;
    printf("TEST: the budget never collapses on a heavy frame\n");
    fake_init(&f, caps_default());
    in_place(&f, 1, 100000);
    f.build.frame_elapsed_us = 50000u; /* a 50 ms frame */
    CHECK(trspk_world_build_slice_us(&f.build, 20000u) == f.build.prep_inplace_us,
        "in place: %llu", (unsigned long long)trspk_world_build_slice_us(&f.build, 20000u));
    for( int i = 0; i < 1000 && f.build.world.unbaked; i++ )
        (void)frame(&f, 0, 50000u);
    CHECK(f.build.world.unbaked == 0u, "in place finished (%u left)", f.build.world.unbaked);
    /* A stage beside a whole drawn build, on heavy frames: the floor. */
    stage_begin(&f, 2, 1000);
    f.build.frame_elapsed_us = 50000u;
    CHECK(trspk_world_build_slice_us(&f.build, 20000u) == f.build.prep_floor_us,
        "stage on a heavy frame: %llu", (unsigned long long)trspk_world_build_slice_us(&f.build, 20000u));
    CHECK(f.build.prep_floor_us >= 2000u, "floor %llu", (unsigned long long)f.build.prep_floor_us);
    /* The same stage once the swap waits on it alone (sent): a frame already
     * twice the target is a slow device's, whose floor never bakes a region
     * by the swap deadline -- it gets prep_stage_wait_us. */
    CHECK(trspk_world_build_stage_wait_slice_us(&f.build, 20000u) == f.build.prep_stage_wait_us,
        "sent stage on a heavy frame: %llu", (unsigned long long)trspk_world_build_stage_wait_slice_us(&f.build, 20000u));
    CHECK(f.build.prep_stage_wait_us > f.build.prep_inplace_us, "stage wait %llu",
        (unsigned long long)f.build.prep_stage_wait_us);
    /* A frame under twice the target (a fast device) keeps the plain slice. */
    f.build.frame_elapsed_us = 1000u;
    CHECK(trspk_world_build_stage_wait_slice_us(&f.build, 2000u) == trspk_world_build_slice_us(&f.build, 2000u),
        "sent stage on a light frame: %llu", (unsigned long long)trspk_world_build_stage_wait_slice_us(&f.build, 2000u));
    f.build.frame_elapsed_us = f.build.prep_target_us;
    CHECK(trspk_world_build_stage_wait_slice_us(&f.build, f.build.prep_target_us - 1u) ==
              trspk_world_build_slice_us(&f.build, f.build.prep_target_us - 1u),
        "just under twice the target keeps the plain slice");
    fake_free(&f);
}

static void
test_nothing_baked_in_a_draw(void)
{
    struct Fake f;
    int held;
    int frames = 0;
    printf("TEST: nothing is baked inside a draw; an in-place build is not drawn until it is whole\n");
    fake_init(&f, caps_default());
    in_place(&f, 1, 5000);
    CHECK(ToriDraw_SceneWorldPending(f.scene), "an in-place build is not on the replace path");
    held = frame(&f, 300, 0u);
    CHECK(held == 300, "held %d of 300 draws of a build that is not whole", held);
    CHECK(f.bakes_in_draw == 0, "%d bakes inside the draw", f.bakes_in_draw);
    while( ToriDraw_SceneWorldPending(f.scene) && frames < 1000 )
    {
        CHECK(frame(&f, 300, 0u) == 300, "drew part of a build that is not whole");
        frames++;
    }
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "never whole");
    CHECK(f.build.world.unbaked == 0u && f.build.world.uploaded_seq == f.build.world.baked_seq,
        "pending cleared before the build was whole and up");
    CHECK(frame(&f, 300, 0u) == 0, "held a draw of a whole build");
    fake_free(&f);
}

static void
test_stage_after_adds(void)
{
    struct Fake f;
    printf("TEST: a staged build bakes only once all its adds arrived (and a frame after)\n");
    fake_init(&f, caps_default());
    in_place(&f, 1, 100);
    for( int i = 0; i < 20; i++ )
        (void)frame(&f, 0, 0u);
    stage_begin(&f, 2, 2000);
    adds_sent(&f, false);
    for( int i = 0; i < 5; i++ )
        (void)frame(&f, 0, 0u);
    CHECK(f.build.stage.unbaked == 2000u && f.stage_reserves == 0, "baked %u before the adds were all sent",
        2000u - f.build.stage.unbaked);
    adds_sent(&f, true);
    (void)frame(&f, 0, 0u);
    CHECK(f.build.stage.unbaked == 2000u, "baked on the frame the adds were said sent");
    (void)frame(&f, 0, 0u);
    CHECK(f.stage_reserves == 1 && f.build.stage.unbaked < 2000u, "reserve %d, unbaked %u", f.stage_reserves,
        f.build.stage.unbaked);
    for( int i = 0; i < 100 && f.prepared == 0; i++ )
        (void)frame(&f, 0, 0u);
    CHECK(f.prepared > 0, "never prepared");
    CHECK(f.stage_reserves == 1, "reserved %d times", f.stage_reserves);
    fake_free(&f);
}

static void
test_no_drawn_writes(void)
{
    struct Fake f;
    uint32_t uploads_at_begin;
    printf("TEST: no upload goes into a buffer a frame in flight drew from\n");
    fake_init(&f, caps_default());
    in_place(&f, 1, 3000);
    for( int i = 0; i < 200 && ToriDraw_SceneWorldPending(f.scene); i++ )
        (void)frame(&f, 50, 0u);
    for( int i = 0; i < 5; i++ )
        CHECK(frame(&f, 50, 0u) == 0, "held a whole build");
    /* A staged build: uploads go to the stage only; the drawn build is not
     * written while it is drawn. */
    adds_sent(&f, true);
    stage_begin(&f, 2, 3000);
    for( int i = 0; i < 200 && f.prepared == 0; i++ )
        (void)frame(&f, 50, 0u);
    CHECK(f.prepared > 0 && f.stage_new_sent == 3000u, "prepared %d, stage sent %u of 3000", f.prepared,
        f.stage_new_sent);
    swap(&f, 2);
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "a prepared stage swapped in on the replace path");
    CHECK(frame(&f, 50, 0u) == 0, "held a draw of a prepared stage");
    /* In place after drawn frames: the buffer is written only once the last
     * frame that drew from it is TRSPK_BAKE_FRAMES_IN_FLIGHT steps old. */
    in_place(&f, 3, 3000);
    uploads_at_begin = (uint32_t)f.world_uploads;
    for( uint32_t i = 0u; i + 1u < TRSPK_BAKE_FRAMES_IN_FLIGHT; i++ )
        (void)frame(&f, 0, 0u);
    CHECK((uint32_t)f.world_uploads == uploads_at_begin, "wrote the drawn buffer %d frame steps after its last draw",
        (int)TRSPK_BAKE_FRAMES_IN_FLIGHT - 1);
    for( int i = 0; i < 200 && ToriDraw_SceneWorldPending(f.scene); i++ )
        (void)frame(&f, 0, 0u);
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "never whole");
    for( int c = 0; c < TRSPK_BAKE_WRITE_COUNT; c++ )
        CHECK(f.bake.drawn_writes[c] == 0u, "%llu drawn writes of cause %d", (unsigned long long)f.bake.drawn_writes[c], c);
    fake_free(&f);
}

static void
test_stage_swapped_unprepared_replaces(void)
{
    struct Fake f;
    printf("TEST: a stage swapped in before it was prepared takes the replace path\n");
    fake_init(&f, caps_default());
    in_place(&f, 1, 1000);
    for( int i = 0; i < 100 && ToriDraw_SceneWorldPending(f.scene); i++ )
        (void)frame(&f, 0, 0u);
    adds_sent(&f, true);
    stage_begin(&f, 2, 20000);
    (void)frame(&f, 0, 0u);
    (void)frame(&f, 0, 0u);
    CHECK(f.prepared == 0, "the test's stage was prepared already");
    swap(&f, 2);
    CHECK(ToriDraw_SceneWorldPending(f.scene), "an unprepared stage was drawn at the swap");
    CHECK(frame(&f, 200, 0u) == 200, "drew part of an unprepared stage");
    for( int i = 0; i < 1000 && ToriDraw_SceneWorldPending(f.scene); i++ )
        (void)frame(&f, 0, 0u);
    CHECK(!ToriDraw_SceneWorldPending(f.scene) && frame(&f, 200, 0u) == 0, "the swapped stage never became whole");
    fake_free(&f);
}

static void
test_no_staging_completes(void)
{
    struct Fake f;
    printf("TEST: a renderer without staging still completes\n");
    struct TRSPK_BakeCaps caps = caps_default();
    caps.stage_prebake = false;
    fake_init(&f, caps);
    in_place(&f, 1, 100);
    for( int i = 0; i < 10; i++ )
        (void)frame(&f, 0, 0u);
    adds_sent(&f, true);
    stage_begin(&f, 2, 3000);
    for( int i = 0; i < 10; i++ )
        (void)frame(&f, 0, 0u);
    CHECK(f.build.stage.unbaked == 3000u && f.stage_reserves == 0, "a stage was prebaked without the capability");
    swap(&f, 2);
    for( int i = 0; i < 500 && f.build.world.unbaked; i++ )
        (void)frame(&f, 100, 0u);
    CHECK(f.build.world.unbaked == 0u, "%u left after the swap", f.build.world.unbaked);
    CHECK(f.whole == 2, "whole said %d times (one per build)", f.whole);
    CHECK(frame(&f, 3000, 0u) == 0, "held a draw of a whole build");
    fake_free(&f);
}

static void
test_no_prebake_prepared_once_sent(void)
{
    struct Fake f;
    struct TRSPK_BakeCaps caps = caps_default();
    printf("TEST: a lane that does not prebake says \"prepared\" once the adds are in, unbaked\n");
    caps.stage_prebake = false;
    fake_init(&f, caps);
    in_place(&f, 1, 100);
    for( int i = 0; i < 10; i++ )
        (void)frame(&f, 0, 0u);
    adds_sent(&f, false);
    stage_begin(&f, 2, 3000);
    for( int i = 0; i < 5; i++ )
        (void)frame(&f, 0, 0u);
    /* (The fake's scene numbers its batches apart from the build's: the
     * renderer's report, stage_prepared, is what the test reads.) */
    CHECK(f.prepared == 0, "prepared before its adds were all sent");
    adds_sent(&f, true);
    (void)frame(&f, 0, 0u);
    CHECK(f.prepared == 1, "not prepared the frame its adds were all in (said %d times)", f.prepared);
    (void)frame(&f, 0, 0u);
    CHECK(f.prepared == 1, "prepared said %d times", f.prepared);
    CHECK(f.build.stage.unbaked == 3000u && f.stage_reserves == 0, "the stage was baked before the swap");
    /* The swap that follows takes the replace path and the build completes. */
    swap(&f, 2);
    CHECK(ToriDraw_SceneWorldPending(f.scene), "an unbaked swap was drawn");
    for( int i = 0; i < 500 && ToriDraw_SceneWorldPending(f.scene); i++ )
        (void)frame(&f, 0, 0u);
    CHECK(!ToriDraw_SceneWorldPending(f.scene) && f.build.world.unbaked == 0u, "never whole after the swap");
    fake_free(&f);
}

static void
run_plan(
    struct Fake* f)
{
    fake_init(f, caps_default());
    in_place(f, 1, 4000);
    for( int i = 0; i < 30; i++ )
        (void)frame(f, 200 + i, (uint64_t)(i % 7) * 900u);
    adds_sent(f, true);
    stage_begin(f, 2, 4000);
    for( int i = 0; i < 30; i++ )
        (void)frame(f, 100, (uint64_t)(i % 5) * 1100u);
    swap(f, 2);
    for( int i = 0; i < 60; i++ )
        (void)frame(f, 300, 0u);
}

static void
test_determinism(void)
{
    static struct Fake a;
    static struct Fake b;
    printf("TEST: the plan is deterministic\n");
    run_plan(&a);
    run_plan(&b);
    CHECK(a.log_count == b.log_count && memcmp(a.log, b.log, (size_t)a.log_count * sizeof(int)) == 0,
        "two runs differ (%d vs %d entries)", a.log_count, b.log_count);
    CHECK(a.log_count > 100, "plan too short (%d)", a.log_count);
    fake_free(&a);
    fake_free(&b);
}

static void
test_in_place_no_second_build(void)
{
    struct Fake f;
    printf("TEST: the in-place path makes no second build\n");
    fake_init(&f, caps_default());
    in_place(&f, 1, 3000);
    for( int i = 0; i < 100 && f.build.world.unbaked; i++ )
        (void)frame(&f, 100, 0u);
    in_place(&f, 2, 3000);
    for( int i = 0; i < 100 && f.build.world.unbaked; i++ )
        (void)frame(&f, 100, 0u);
    CHECK(f.build.stage.batch == NULL && f.build.stage.pages == NULL, "a stage's storage exists");
    CHECK(f.stage_reserves == 0 && f.stage_uploads == 0, "stage reserved %d, uploaded %d", f.stage_reserves,
        f.stage_uploads);
    fake_free(&f);
}

static void
test_cancel_releases(void)
{
    struct Fake f;
    printf("TEST: a cancelled stage releases everything at once\n");
    fake_init(&f, caps_default());
    in_place(&f, 1, 100);
    for( int i = 0; i < 10; i++ )
        (void)frame(&f, 0, 0u);
    adds_sent(&f, true);
    stage_begin(&f, 2, 3000);
    for( int i = 0; i < 4; i++ )
        (void)frame(&f, 0, 0u);
    CHECK(f.build.stage.unbaked < 3000u, "the stage was not being baked");
    trspk_world_slot_drop(&f.build.stage);
    trspk_bake_event(&f.bake, TRSPK_BAKE_EV_STAGE_CANCEL);
    CHECK(f.stage_releases == 1, "released %d times", f.stage_releases);
    CHECK(!f.build.stage_release_pending, "release still pending");
    CHECK(trspk_batch32_vbo(f.build.stage.batch)->page_count == 0u, "the stage still holds %u pages",
        trspk_batch32_vbo(f.build.stage.batch)->page_count);
    fake_free(&f);
}

static void
test_swap_releases_old(void)
{
    struct Fake f;
    printf("TEST: a swap releases the retired build on the next frame\n");
    fake_init(&f, caps_default());
    in_place(&f, 1, 2000);
    for( int i = 0; i < 100 && f.build.world.unbaked; i++ )
        (void)frame(&f, 0, 0u);
    adds_sent(&f, true);
    stage_begin(&f, 2, 2000);
    for( int i = 0; i < 100 && f.prepared == 0; i++ )
        (void)frame(&f, 0, 0u);
    swap(&f, 2);
    CHECK(f.build.stage_release_pending && f.stage_releases == 0, "released before the frame step");
    (void)frame(&f, 0, 0u);
    CHECK(f.stage_releases == 1 && !f.build.stage_release_pending, "not released one frame after the swap");
    fake_free(&f);
}

/* One frame-locked frame: the host's begin, the draws, the renderer's step,
 * the host's end. `jitter_us` moves the clock as a loaded machine would; it
 * must change nothing. */
static int
frame_locked(
    struct Fake* f,
    int drawn,
    uint64_t jitter_us)
{
    int held = 0;
    trspk_bake_host_frame_begin(true);
    f->in_draw = true;
    for( int e = 0; e < drawn; e++ )
        held += trspk_bake_hold(&f->bake, e, 0, 0) ? 1 : 0;
    (void)trspk_bake_upload_world(&f->bake);
    f->in_draw = false;
    f->now += jitter_us;
    trspk_bake_frame(&f->bake, 0u);
    trspk_bake_host_frame_end(true);
    f->now += 1000u + jitter_us;
    return held;
}

/* The frame the stage was first prepared on, and every frame's held count. */
static int
run_locked_plan(
    struct Fake* f,
    uint64_t bake_cost_us,
    int jitter_seed,
    int* held_out,
    int held_cap)
{
    int prepared_frame = -1;
    int n = 0;
    fake_init(f, caps_default());
    f->bake_cost_us = bake_cost_us;
    in_place(f, 1, 20000);
    for( int i = 0; i < 12; i++ )
    {
        int const held = frame_locked(f, 2000, (uint64_t)((i * jitter_seed) % 17) * 3000u);
        if( n < held_cap )
            held_out[n++] = held;
    }
    adds_sent(f, true);
    stage_begin(f, 2, 6000);
    for( int i = 0; i < 40; i++ )
    {
        int const held = frame_locked(f, 500, (uint64_t)((i * jitter_seed) % 13) * 5000u);
        if( n < held_cap )
            held_out[n++] = held;
        if( f->prepared && prepared_frame < 0 )
            prepared_frame = i;
    }
    trspk_bake_host_frame_begin(false);
    return prepared_frame;
}

static void
test_gpu_reset(void)
{
    struct Fake f;
    int held = 0;
    int baked_held = 0;
    printf("TEST: a GPU reset puts the drawn build on the replace path until it is up again, and un-prepares the stage\n");
    fake_init(&f, caps_default());
    /* A whole, drawn build. */
    in_place(&f, 1, 3000);
    for( int i = 0; i < 200 && ToriDraw_SceneWorldPending(f.scene); i++ )
        (void)frame(&f, 50, 0u);
    CHECK(frame(&f, 50, 0u) == 0, "held a whole build");
    trspk_bake_event(&f.bake, TRSPK_BAKE_EV_GPU_RESET);
    CHECK(ToriDraw_SceneWorldPending(f.scene), "a build the GPU lost is still drawn");
    for( int e = 0; e < 50; e++ )
    {
        baked_held += trspk_bake_hold(&f.bake, e, 0, 0) ? 1 : 0;
        held++;
    }
    CHECK(baked_held == held, "drew %d of %d poses the GPU had lost", held - baked_held, held);
    for( int i = 0; i < 20 && ToriDraw_SceneWorldPending(f.scene); i++ )
        (void)frame(&f, 0, 0u);
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "not drawn again after it went up");
    CHECK(f.build.world.uploaded_seq == f.build.world.baked_seq, "drawn before all of it was up again");
    CHECK(frame(&f, 50, 0u) == 0, "held poses after they went up again");
    /* A prepared stage: the scene's stage id is the build's. */
    f.scene->next_batch_id = 2;
    adds_sent(&f, true);
    stage_begin(&f, 2, 2000);
    for( int i = 0; i < 200 && !ToriDraw_SceneStageBatchPrepared(f.scene); i++ )
        (void)frame(&f, 0, 0u);
    CHECK(ToriDraw_SceneStageBatchPrepared(f.scene), "the stage was never prepared");
    trspk_bake_event(&f.bake, TRSPK_BAKE_EV_GPU_RESET);
    CHECK(!ToriDraw_SceneStageBatchPrepared(f.scene), "the scene still thinks a lost stage is prepared");
    (void)frame(&f, 0, 0u);
    CHECK(ToriDraw_SceneStageBatchPrepared(f.scene), "the stage was not prepared again after it went up");
    CHECK(f.prepared == 2, "said prepared %d times (once, and once after the reset)", f.prepared);
    fake_free(&f);
}

static void
test_free_after_upload(void)
{
    struct Fake f;
    struct TRSPK_BakeCaps caps = caps_default();
    struct TRSPK_VBO* vbo;
    uint32_t most = 0u;
    uint64_t in_use;
    uint64_t cap;
    printf("TEST: no CPU copy: a build's pages go once uploaded, at most two are resident\n");
    caps.free_after_upload = true;
    caps.gpu_world_cap_bytes = trspk_bake_gpu_cap_bytes(52u, false);
    fake_init(&f, caps);
    in_place(&f, 1, 20000);
    vbo = trspk_batch32_vbo(f.build.world.batch);
    CHECK(vbo->transient, "the drawn build's VBO is not transient");
    for( int i = 0; i < 400 && ToriDraw_SceneWorldPending(f.scene); i++ )
    {
        (void)frame(&f, 0, 0u);
        if( trspk_vbo_resident_pages(vbo) > most )
            most = trspk_vbo_resident_pages(vbo);
    }
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "never whole");
    CHECK(vbo->page_count >= 20u, "the test build has %u pages", vbo->page_count);
    CHECK(most <= 2u, "%u pages resident at once", most);
    CHECK(trspk_vbo_resident_pages(vbo) <= 1u, "%u pages kept after the build", trspk_vbo_resident_pages(vbo));
    CHECK(f.world_new_sent == 20000u, "uploaded %u of 20000 records", f.world_new_sent);
    /* The stage rule's inputs: GPU bytes in use and the cap, on the scene. */
    ToriDraw_SceneStageGpu(f.scene, &in_use, &cap);
    CHECK(cap == caps.gpu_world_cap_bytes, "cap %llu", (unsigned long long)cap);
    CHECK(in_use == (uint64_t)vbo->capacity * 52u, "in use %llu, buffer %llu", (unsigned long long)in_use,
        (unsigned long long)vbo->capacity * 52u);
    CHECK(vbo->capacity == trspk_world_slot_placed_vertices(&f.build.world) ||
              vbo->capacity >= trspk_world_slot_placed_vertices(&f.build.world),
        "sized below its placement");
    fake_free(&f);
}

static void
test_rebake_after_reset(void)
{
    struct Fake f;
    struct TRSPK_BakeCaps caps = caps_default();
    int bakes_before;
    printf("TEST: no CPU copy: a GPU reset re-bakes the build from its records behind the blanked viewport\n");
    caps.free_after_upload = true;
    fake_init(&f, caps);
    in_place(&f, 1, 5000);
    for( int i = 0; i < 200 && ToriDraw_SceneWorldPending(f.scene); i++ )
        (void)frame(&f, 0, 0u);
    CHECK(frame(&f, 100, 0u) == 0, "held a whole build");
    bakes_before = f.bakes;
    trspk_bake_event(&f.bake, TRSPK_BAKE_EV_GPU_RESET);
    CHECK(ToriDraw_SceneWorldPending(f.scene), "a lost build is drawn");
    CHECK(f.build.world.unbaked == 5000u, "%u of 5000 to bake again", f.build.world.unbaked);
    for( int i = 0; i < 200 && ToriDraw_SceneWorldPending(f.scene); i++ )
        CHECK(frame(&f, 100, 0u) == 100, "drew part of a build being baked again");
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "never whole again");
    CHECK(f.bakes - bakes_before == 5000, "baked %d records again", f.bakes - bakes_before);
    CHECK(f.build.world.uploaded_seq == f.build.world.baked_seq, "drawn before all of it was up");
    CHECK(trspk_vbo_resident_pages(trspk_batch32_vbo(f.build.world.batch)) <= 1u, "the re-bake kept its pages");
    fake_free(&f);
}

static void
test_frame_locked_reads_no_clock(void)
{
    static struct Fake a;
    static struct Fake b;
    int held_a[64];
    int held_b[64];
    int prepared_a;
    int prepared_b;
    printf("TEST: frame locked, the bake reads no clock: a slow, loaded machine bakes, draws and swaps the same\n");
    memset(held_a, 0, sizeof(held_a));
    memset(held_b, 0, sizeof(held_b));
    prepared_a = run_locked_plan(&a, 10u, 1, held_a, 64);
    prepared_b = run_locked_plan(&b, 900u, 7, held_b, 64);
    CHECK(a.log_count == b.log_count && memcmp(a.log, b.log, (size_t)a.log_count * sizeof(int)) == 0,
        "the plans differ (%d vs %d entries)", a.log_count, b.log_count);
    CHECK(memcmp(held_a, held_b, sizeof(held_a)) == 0, "the held draws differ");
    CHECK(prepared_a >= 0 && prepared_a == prepared_b, "prepared on frame %d vs %d", prepared_a, prepared_b);
#if !TORIRS_BAKE_PROFILING
    CHECK(a.now_calls == 0 && b.now_calls == 0, "the clock was read %d / %d times", a.now_calls, b.now_calls);
#endif
    /* The in-place build is held whole until it is whole, then drawn. */
    CHECK(held_a[0] == 2000 && held_a[11] == 0, "held %d first, %d at the end", held_a[0], held_a[11]);
    printf("   prepared on frame %d of the stage's\n", prepared_a);
    fake_free(&a);
    fake_free(&b);
}

static void
test_withheld_frame_bakes(void)
{
    struct Fake f;
    uint32_t before;
    printf("TEST: a frame the renderer did not step (skipped, held) still bakes; a surfaceless one does not\n");
    fake_init(&f, caps_default());
    in_place(&f, 1, 20000);
    (void)frame_locked(&f, 0, 0u); /* the renderer stepped once: it is the active one */
    before = f.build.world.unbaked;
    CHECK(before > 0u, "nothing left to bake");
    trspk_bake_host_frame_begin(true);
    trspk_bake_host_frame_end(false);
    CHECK(f.build.world.unbaked == before, "a frame without a surface baked");
    for( int i = 0; i < 10 && f.build.world.unbaked; i++ )
    {
        trspk_bake_host_frame_begin(true);
        trspk_bake_host_frame_end(true);
    }
    CHECK(f.build.world.unbaked == 0u, "%u left after ten undrawn frames", f.build.world.unbaked);
    CHECK(f.whole == 1, "whole said %d times", f.whole);
    trspk_bake_host_frame_begin(false);
    fake_free(&f);
    /* Freed: no scheduler is stepped. */
    trspk_bake_host_frame_begin(false);
    trspk_bake_host_frame_end(true);
}

static void
test_stage_heap_rule(void)
{
    struct Fake f;
    uint64_t const mb = 1ull << 20;
    uint64_t record_bytes;
    printf("TEST: a stage the heap reservation cannot hold is refused before it allocates\n");
    /* No reservation (native, Android): always. */
    CHECK(trspk_bake_stage_fits(4000u * mb, 0u, 4000u * mb), "refused without a reservation");
    /* 768 MB reserved: in use + need <= 768 - 64. */
    CHECK(trspk_bake_stage_fits(600u * mb, 768u * mb, 104u * mb), "704 MB of 704 refused");
    CHECK(!trspk_bake_stage_fits(600u * mb, 768u * mb, 105u * mb), "705 MB of 704 allowed");
    CHECK(!trspk_bake_stage_fits(0u, 64u * mb, 1u), "a reservation inside the margin allowed");
    CHECK(trspk_bake_stage_heap_bytes(25000u, 5200u) == 25000ull * 5200u, "no headroom: %llu",
        (unsigned long long)trspk_bake_stage_heap_bytes(25000u, 5200u));
    /* What a record cost is the scene's once a build is whole. */
    fake_init(&f, caps_default());
    CHECK(ToriDraw_SceneStageRecordBytes(f.scene) == 0u, "a record size before any build");
    in_place(&f, 1, 3000);
    for( int i = 0; i < 100 && f.build.world.unbaked; i++ )
        (void)frame(&f, 0, 0u);
    record_bytes = f.build.world.record_vertices * 52u / f.build.world.record_count;
    CHECK(ToriDraw_SceneStageRecordBytes(f.scene) == record_bytes, "record bytes %u, want %llu",
        ToriDraw_SceneStageRecordBytes(f.scene), (unsigned long long)record_bytes);
    fake_free(&f);
}

/* ---- THE GPU POOL ------------------------------------------------------------------ */

static struct TRSPK_BakeCaps
caps_pooled(void)
{
    struct TRSPK_BakeCaps caps = caps_default();
    caps.free_after_upload = true;
    caps.gpu_world_cap_bytes = trspk_bake_gpu_cap_bytes(52u, false);
    caps.arena_pages = FAKE_ARENA_PAGES;
    return caps;
}

/* Records of 32,766 vertices (a multiple of 3), two to a page and eight to an
 * arena (a record never crosses a page): `arenas` arenas' worth. */
static void
add_arena_records(
    struct TRSPK_WorldSlot* slot,
    uint32_t arenas)
{
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    for( uint32_t i = 0u; i < arenas * 8u; i++ )
        trspk_world_record_add(slot, (int)i, 0, 0, 32766u, model, &position);
}

static void
in_place_arenas(
    struct Fake* f,
    int batch_id,
    uint32_t arenas)
{
    trspk_world_slot_drop(&f->build.world);
    trspk_world_slot_begin(&f->build.world, batch_id);
    trspk_bake_event(&f->bake, TRSPK_BAKE_EV_BEGIN);
    add_arena_records(&f->build.world, arenas);
    CHECK(trspk_world_build_end(&f->build, batch_id), "END");
    trspk_bake_event(&f->bake, TRSPK_BAKE_EV_END);
}

static void
stage_arenas(
    struct Fake* f,
    int batch_id,
    uint32_t arenas)
{
    stage_begin(f, batch_id, 0);
    add_arena_records(&f->build.stage, arenas);
}

/* Frames until the drawn build is whole and up (the replace path ended). */
static int
until_whole(
    struct Fake* f,
    int drawn)
{
    int frames = 0;
    while( frames < 1000 && (f->build.world.unbaked > 0u || trspk_bake_world_pending(&f->bake)) )
    {
        (void)frame(f, drawn, 0u);
        frames++;
    }
    return frames;
}

static int
until_prepared(struct Fake* f)
{
    int frames = 0;
    while( frames < 1000 && !f->bake.stage_prepared_said )
    {
        (void)frame(f, 100, 0u);
        frames++;
    }
    return frames;
}

static void
test_pool_reuse_and_hold(void)
{
    struct Fake f;
    uint32_t drawn_at;
    int frames;
    int made;
    printf("TEST: the pool -- a rebuild reuses the retired build's arenas, held after the swap\n");
    fake_init_with(&f, caps_pooled(), true);
    in_place_arenas(&f, 1, 5u);
    /* The replace path draws no world: its upload takes all it reaches. */
    frames = until_whole(&f, 100);
    CHECK(frames < 1000, "the in-place build never became whole");
    CHECK(f.arenas_made == 5, "in place made %d arenas, want 5", f.arenas_made);
    CHECK(trspk_bake_arena_count(&f.bake, TRSPK_BAKE_SIDE_WORLD) == 5u, "world holds %u",
        trspk_bake_arena_count(&f.bake, TRSPK_BAKE_SIDE_WORLD));
    for( int i = 0; i < 5; i++ )
        (void)frame(&f, 100, 0u);
    /* A stage beside a drawn build: one arena a frame step, never more. */
    stage_arenas(&f, 2, 5u);
    adds_sent(&f, true);
    {
        int last = f.arenas_made;
        for( int i = 0; i < 40 && trspk_bake_arena_count(&f.bake, TRSPK_BAKE_SIDE_STAGE) < 5u; i++ )
        {
            (void)frame(&f, 100, 0u);
            CHECK(f.arenas_made - last <= 1, "frame %d made %d arenas", i, f.arenas_made - last);
            /* Making the stage's buffers is no GPU reset: the world stays drawn. */
            CHECK(!trspk_bake_world_pending(&f.bake), "frame %d: the drawn world went to the replace path", i);
            last = f.arenas_made;
        }
    }
    frames = until_prepared(&f);
    CHECK(frames < 1000, "the stage was never prepared");
    /* Its five, and at most one made ahead for the sixteenth of slack. */
    CHECK(f.arenas_made == 10 || f.arenas_made == 11, "a stage beside the drawn build made %d in all, want 10-11",
        f.arenas_made);
    made = f.arenas_made;
    /* The swap: the retired arenas go back the next step, held until the
     * last frame that drew them is TRSPK_BAKE_FRAMES_IN_FLIGHT steps old. */
    drawn_at = f.bake.world_drawn_frame;
    swap(&f, 2);
    (void)frame(&f, 100, 0u);
    CHECK(f.bake.pool.spare_arena_count == 5u + (uint32_t)(made - 10), "spares after the swap %u",
        f.bake.pool.spare_arena_count);
    {
        uint32_t held = 0u;
        for( uint32_t i = 0u; i < f.bake.pool.spare_arena_count; i++ )
        {
            if( f.bake.pool.spare_arenas[i].ready_frame != drawn_at + TRSPK_BAKE_FRAMES_IN_FLIGHT )
                continue;
            held++;
            CHECK((int32_t)(f.bake.frame_serial - f.bake.pool.spare_arenas[i].ready_frame) < 0,
                "a retired arena is free to write one step after the swap");
        }
        CHECK(held == 5u, "%u retired arenas held from their last draw (%u), want 5", held, drawn_at);
    }
    /* The next rebuild takes them, once held long enough: nothing is made. */
    for( int i = 0; i < 4; i++ )
        (void)frame(&f, 100, 0u);
    stage_arenas(&f, 3, 5u);
    adds_sent(&f, true);
    (void)until_prepared(&f);
    /* Its five are the retired ones; at most the sixteenth of slack is new. */
    CHECK(f.arenas_made - made <= 1, "the second rebuild made %d more arenas", f.arenas_made - made);
    CHECK(trspk_bake_arena_count(&f.bake, TRSPK_BAKE_SIDE_STAGE) == 5u, "the stage holds %u",
        trspk_bake_arena_count(&f.bake, TRSPK_BAKE_SIDE_STAGE));
    CHECK(f.buffers_deleted == 0, "deleted %d while in use", f.buffers_deleted);
    fake_free(&f);
}

/* A stage that bakes past its arenas every step (the room is checked before a
 * record, so the last one crosses into an arena not made yet): the upload is
 * never complete until the bake ends, and what did go up must still leave the
 * CPU. Released only on a complete upload, every page of the stage stayed
 * resident until then (the Mac's malloc high-water, 2026-12-01). */
static void
test_pool_partial_upload_releases_sent(void)
{
    struct Fake f;
    struct TRSPK_VBO* vbo;
    uint32_t most = 0u;
    int incomplete;
    printf("TEST: the pool -- an upload stopped at a missing arena releases the pages it sent\n");
    fake_init_with(&f, caps_pooled(), true);
    in_place_arenas(&f, 1, 2u);
    CHECK(until_whole(&f, 100) < 1000, "the in-place build never became whole");
    for( int i = 0; i < 5; i++ )
        (void)frame(&f, 100, 0u);
    stage_arenas(&f, 2, 12u);
    adds_sent(&f, true);
    vbo = trspk_batch32_vbo(f.build.stage.batch);
    CHECK(vbo->transient, "the stage's VBO is not transient");
    incomplete = f.incomplete_uploads;
    for( int i = 0; i < 1000 && !f.bake.stage_prepared_said; i++ )
    {
        (void)frame(&f, 100, 0u);
        if( trspk_vbo_resident_pages(vbo) > most )
            most = trspk_vbo_resident_pages(vbo);
    }
    CHECK(f.bake.stage_prepared_said, "the stage was never prepared");
    CHECK(f.incomplete_uploads - incomplete >= 4, "only %d incomplete uploads: the bake never outran the arenas",
        f.incomplete_uploads - incomplete);
    CHECK(vbo->page_count >= 12u * FAKE_ARENA_PAGES, "the stage has %u pages", vbo->page_count);
    /* The arena being sent, the record that crossed into the next, and the
     * page being filled. */
    CHECK(most <= FAKE_ARENA_PAGES + 2u, "%u pages of %u resident at once", most, vbo->page_count);
    fake_free(&f);
}

static void
test_pool_cancel_returns_arenas_at_once(void)
{
    struct Fake f;
    uint32_t taken;
    int made;
    printf("TEST: the pool -- a cancelled stage's arenas are spares at once, and the next stage takes them\n");
    fake_init_with(&f, caps_pooled(), true);
    in_place_arenas(&f, 1, 5u);
    CHECK(until_whole(&f, 100) < 1000, "the in-place build never became whole");
    for( int i = 0; i < 5; i++ )
        (void)frame(&f, 100, 0u);
    stage_arenas(&f, 2, 5u);
    adds_sent(&f, true);
    for( int i = 0; i < 40 && trspk_bake_arena_count(&f.bake, TRSPK_BAKE_SIDE_STAGE) < 3u; i++ )
        (void)frame(&f, 100, 0u);
    taken = trspk_bake_arena_count(&f.bake, TRSPK_BAKE_SIDE_STAGE);
    CHECK(taken >= 3u, "the stage took only %u arenas", taken);
    CHECK(f.prepared == 0, "the stage was prepared before the cancel");
    /* A new REBUILD cancels it: nothing drew its arenas, so they may be
     * written again on this very step. */
    trspk_world_slot_drop(&f.build.stage);
    trspk_bake_event(&f.bake, TRSPK_BAKE_EV_STAGE_CANCEL);
    CHECK(trspk_bake_arena_count(&f.bake, TRSPK_BAKE_SIDE_STAGE) == 0u, "the cancelled stage still holds %u",
        trspk_bake_arena_count(&f.bake, TRSPK_BAKE_SIDE_STAGE));
    {
        uint32_t ready = 0u;
        for( uint32_t i = 0u; i < f.bake.pool.spare_arena_count; i++ )
            if( (int32_t)(f.bake.frame_serial - f.bake.pool.spare_arenas[i].ready_frame) >= 0 )
                ready++;
        CHECK(ready >= taken, "%u of the cancelled stage's %u arenas are free to write now", ready, taken);
    }
    CHECK(!trspk_bake_world_pending(&f.bake), "the cancel took the drawn world off the screen");
    CHECK(f.buffers_deleted == 0, "the cancel deleted %d buffers instead of keeping them", f.buffers_deleted);
    /* The stage that replaces it takes them before making any. */
    made = f.arenas_made;
    stage_arenas(&f, 3, 5u);
    adds_sent(&f, true);
    CHECK(until_prepared(&f) < 1000, "the next stage was never prepared");
    CHECK(f.arenas_made - made <= (int)(5u - taken) + 1, "the next stage made %d arenas with %u spare",
        f.arenas_made - made, taken);
    fake_free(&f);
}

static void
test_pool_shrinks_when_quiet(void)
{
    struct Fake f;
    uint64_t const arena_bytes = (uint64_t)FAKE_ARENA_VERTICES * 52u;
    printf("TEST: the pool -- spares go after the quiet period, one a frame step\n");
    fake_init_with(&f, caps_pooled(), true);
    in_place_arenas(&f, 1, 4u);
    (void)until_whole(&f, 100);
    stage_arenas(&f, 2, 4u);
    adds_sent(&f, true);
    (void)until_prepared(&f);
    swap(&f, 2);
    (void)frame(&f, 100, 0u);
    CHECK(f.bake.pool.spare_arena_count == 4u, "spares %u", f.bake.pool.spare_arena_count);
    CHECK(trspk_bake_pool_bytes(&f.bake) == 8u * arena_bytes, "pool %llu bytes",
        (unsigned long long)trspk_bake_pool_bytes(&f.bake));
    for( uint32_t i = 0u; i + 2u < TRSPK_BAKE_POOL_QUIET_FRAMES; i++ )
        (void)frame(&f, 100, 0u);
    CHECK(f.buffers_deleted == 0, "deleted %d before the quiet period", f.buffers_deleted);
    for( int i = 0; i < 8; i++ )
    {
        int const before = f.buffers_deleted;
        (void)frame(&f, 100, 0u);
        CHECK(f.buffers_deleted - before <= 1, "%d deleted in one step", f.buffers_deleted - before);
    }
    CHECK(f.buffers_deleted == 4, "deleted %d, want the 4 spares", f.buffers_deleted);
    CHECK(trspk_bake_arena_count(&f.bake, TRSPK_BAKE_SIDE_WORLD) == 4u, "the drawn build's arenas went");
    CHECK(trspk_bake_pool_bytes(&f.bake) == 4u * arena_bytes, "pool %llu bytes after the shrink",
        (unsigned long long)trspk_bake_pool_bytes(&f.bake));
    fake_free(&f);
}

/* Records that declare `vertices` each, never baked here (their adds are
 * never sent): only what the pool sizes its pre-creation from. */
static void
add_big(
    struct TRSPK_WorldSlot* slot,
    int count,
    uint32_t vertices)
{
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    for( int i = 0; i < count; i++ )
        trspk_world_record_add(slot, 10000 + i, 0, 0, vertices, model, &position);
}

static void
test_pool_precreates_within_the_bound(void)
{
    struct Fake f;
    struct TRSPK_BakeCaps caps = caps_pooled();
    uint64_t const arena_bytes = (uint64_t)FAKE_ARENA_VERTICES * 52u;
    uint64_t in_use = 0u;
    uint64_t cap = 0u;
    printf("TEST: the pool -- an open stage's arenas made one a step ahead of need, within the cap\n");
    /* A cap of eight arenas: the drawn build's three and five more. */
    caps.gpu_world_cap_bytes = 8u * arena_bytes;
    fake_init_with(&f, caps, true);
    in_place_arenas(&f, 1, 3u);
    (void)until_whole(&f, 100);
    CHECK(f.arenas_made == 3, "in place made %d", f.arenas_made);
    /* The stage will want ceil(12 x 131,072 x 17/16 / 262,144) = 7 arenas;
     * its adds are not sent, so nothing of it is baked or uploaded. */
    stage_begin(&f, 2, 0);
    add_big(&f.build.stage, 12, 131072u);
    for( int i = 0; i < 20; i++ )
    {
        int const before = f.arenas_made;
        (void)frame(&f, 100, 0u);
        CHECK(f.arenas_made - before <= 1, "step %d made %d", i, f.arenas_made - before);
        if( i < 5 )
            CHECK(f.arenas_made - before == 1, "step %d made none ahead of need", i);
    }
    CHECK(f.bake.pool.spare_arena_count == 5u, "pre-made %u, want 5 (the cap)", f.bake.pool.spare_arena_count);
    CHECK(trspk_bake_pool_bytes(&f.bake) <= caps.gpu_world_cap_bytes, "the pool passed its cap");
    /* The job's stage decision: the builds' and the held arenas against the
     * cap less one arena; the ready spares cost a stage nothing. */
    ToriDraw_SceneStageGpu(f.scene, &in_use, &cap);
    CHECK(in_use == 3u * arena_bytes, "in use %llu, want 3 arenas", (unsigned long long)in_use);
    CHECK(cap == 7u * arena_bytes, "cap %llu, want 7 arenas", (unsigned long long)cap);
    /* Cancelled: nothing it took is in flight, the spares stay for the next. */
    trspk_world_slot_drop(&f.build.stage);
    trspk_bake_event(&f.bake, TRSPK_BAKE_EV_STAGE_CANCEL);
    CHECK(f.buffers_deleted == 0, "the cancel deleted %d", f.buffers_deleted);
    fake_free(&f);
}

/* ---- THE FLOOR (the pool kept for the next rebuild) ------------------------------ */

static void
pool_keep(
    struct Fake* f,
    uint64_t app_cap)
{
    ToriDraw_SceneSetStagePoolPolicy(f->scene, app_cap, true);
}

static void
frames(
    struct Fake* f,
    int count)
{
    for( int i = 0; i < count; i++ )
        (void)frame(f, 100, 0u);
}

/* Records of a whole arena's worth each: 5 arenas of them want ceil(5 x 8 x
 * 32,766 x 17/16 / 262,144) = 6 arenas for a stage of the same size. */
#define FLOOR_OF_5 6u

static void
test_pool_floor_keeps_a_scene(void)
{
    struct Fake f;
    uint64_t const arena_bytes = (uint64_t)FAKE_ARENA_VERTICES * 52u;
    int made;
    printf("TEST: the floor -- a second scene's arenas kept at rest; an ordinary rebuild makes none\n");
    fake_init_with(&f, caps_pooled(), true);
    pool_keep(&f, 0u);
    in_place_arenas(&f, 1, 5u);
    CHECK(until_whole(&f, 100) < 1000, "the in-place build never became whole");
    /* At rest the floor is made, within the step's budget (one 13 MiB arena
     * a step at 52 B). */
    for( int i = 0; i < 20; i++ )
    {
        int const before = f.arenas_made;
        (void)frame(&f, 100, 0u);
        CHECK(f.arenas_made - before <= 1, "step %d made %d at 52 B", i, f.arenas_made - before);
    }
    CHECK(f.bake.pool.spare_arena_count == FLOOR_OF_5, "floor %u spares, want %u", f.bake.pool.spare_arena_count,
        FLOOR_OF_5);
    CHECK(f.bake.pool.arenas_made_floor == FLOOR_OF_5, "made %u for the floor", f.bake.pool.arenas_made_floor);
    /* The floor is no stage: the job's decision is unchanged by it. */
    {
        uint64_t in_use = 0u;
        uint64_t cap = 0u;
        ToriDraw_SceneStageGpu(f.scene, &in_use, &cap);
        CHECK(in_use == 5u * arena_bytes, "in use %llu, want the drawn 5 arenas", (unsigned long long)in_use);
    }
    /* An ordinary rebuild: a stage of the same size makes nothing. */
    made = f.arenas_made;
    stage_arenas(&f, 2, 5u);
    adds_sent(&f, true);
    CHECK(until_prepared(&f) < 1000, "the stage was never prepared");
    CHECK(f.arenas_made == made, "the stage made %d arenas with the floor there", f.arenas_made - made);
    swap(&f, 2);
    frames(&f, 10);
    CHECK(f.arenas_made == made, "the swap made %d", f.arenas_made - made);
    /* The retired build's arenas ARE the next floor: nothing goes when quiet. */
    frames(&f, (int)TRSPK_BAKE_POOL_QUIET_FRAMES + 20);
    CHECK(f.buffers_deleted == 0, "deleted %d of the floor when quiet", f.buffers_deleted);
    CHECK(f.bake.pool.spare_arena_count == FLOOR_OF_5, "spares %u at rest, want %u", f.bake.pool.spare_arena_count,
        FLOOR_OF_5);
    CHECK(trspk_bake_pool_bytes(&f.bake) == (5u + FLOOR_OF_5) * arena_bytes, "pool %llu bytes at rest",
        (unsigned long long)trspk_bake_pool_bytes(&f.bake));
    fake_free(&f);
}

static void
test_pool_floor_shrinks_only_the_excess(void)
{
    struct Fake f;
    uint64_t const arena_bytes = (uint64_t)FAKE_ARENA_VERTICES * 52u;
    printf("TEST: the floor -- after a large scene only the spares above the floor go when quiet\n");
    fake_init_with(&f, caps_pooled(), true);
    pool_keep(&f, 0u);
    in_place_arenas(&f, 1, 5u);
    (void)until_whole(&f, 100);
    frames(&f, 10);
    /* A large scene (12 arenas) in, then an ordinary one (5) again. */
    stage_arenas(&f, 2, 12u);
    adds_sent(&f, true);
    CHECK(until_prepared(&f) < 1000, "the large stage was never prepared");
    swap(&f, 2);
    frames(&f, 20);
    adds_sent(&f, false);
    stage_arenas(&f, 3, 5u);
    adds_sent(&f, true);
    CHECK(until_prepared(&f) < 1000, "the ordinary stage was never prepared");
    swap(&f, 3);
    frames(&f, 10);
    CHECK(f.bake.pool.spare_arena_count > FLOOR_OF_5, "only %u spares after the large scene left",
        f.bake.pool.spare_arena_count);
    CHECK(f.buffers_deleted == 0, "deleted %d before the quiet period", f.buffers_deleted);
    frames(&f, (int)TRSPK_BAKE_POOL_QUIET_FRAMES + 40);
    CHECK(f.bake.pool.spare_arena_count == FLOOR_OF_5, "spares %u after the quiet shrink, want the floor %u",
        f.bake.pool.spare_arena_count, FLOOR_OF_5);
    CHECK(trspk_bake_arena_count(&f.bake, TRSPK_BAKE_SIDE_WORLD) == 5u, "the drawn build holds %u",
        trspk_bake_arena_count(&f.bake, TRSPK_BAKE_SIDE_WORLD));
    CHECK(trspk_bake_pool_bytes(&f.bake) == (5u + FLOOR_OF_5) * arena_bytes, "pool %llu bytes after the shrink",
        (unsigned long long)trspk_bake_pool_bytes(&f.bake));
    fake_free(&f);
}

static void
test_pool_floor_within_the_caps(void)
{
    struct Fake f;
    struct TRSPK_BakeCaps caps = caps_pooled();
    uint64_t const arena_bytes = (uint64_t)FAKE_ARENA_VERTICES * 52u;
    printf("TEST: the floor -- within the app's cap; none on a lane that does not prebake, none without the policy\n");
    /* The app's cap: seven arenas for two scenes, five drawn: a floor of 2. */
    fake_init_with(&f, caps_pooled(), true);
    pool_keep(&f, 7u * arena_bytes);
    in_place_arenas(&f, 1, 5u);
    (void)until_whole(&f, 100);
    frames(&f, 20);
    CHECK(f.bake.pool.spare_arena_count == 2u, "floor %u under the app's cap, want 2", f.bake.pool.spare_arena_count);
    fake_free(&f);
    /* No prebake (low memory): the pool as it was. */
    caps.stage_prebake = false;
    fake_init_with(&f, caps, true);
    pool_keep(&f, 0u);
    in_place_arenas(&f, 1, 5u);
    (void)until_whole(&f, 100);
    frames(&f, 20);
    CHECK(f.bake.pool.spare_arena_count == 0u, "a low-memory lane kept %u spares", f.bake.pool.spare_arena_count);
    fake_free(&f);
    /* No policy (TORIRS_REBUILD_EARLY_ARENAS=0): none either. */
    fake_init_with(&f, caps_pooled(), true);
    in_place_arenas(&f, 1, 5u);
    (void)until_whole(&f, 100);
    frames(&f, 20);
    CHECK(f.bake.pool.spare_arena_count == 0u, "without the policy %u spares", f.bake.pool.spare_arena_count);
    fake_free(&f);
}

static void
test_pool_step_budget_in_bytes(void)
{
    struct Fake f;
    struct TRSPK_BakeCaps caps = caps_pooled();
    int most = 0;
    printf("TEST: the pool -- arenas made within a byte budget a step: three 4 MiB arenas at 16 B\n");
    caps.vertex_bytes = 16u;
    caps.gpu_world_cap_bytes = trspk_bake_gpu_cap_bytes(16u, false);
    fake_init_with(&f, caps, true);
    pool_keep(&f, 0u);
    in_place_arenas(&f, 1, 9u);
    (void)until_whole(&f, 100);
    for( int i = 0; i < 10; i++ )
    {
        int const before = f.arenas_made;
        (void)frame(&f, 100, 0u);
        if( f.arenas_made - before > most )
            most = f.arenas_made - before;
    }
    CHECK(most == 3, "at most %d arenas a step at 16 B, want 3 (13 MiB)", most);
    fake_free(&f);
    /* Without the policy: one a step, as before. */
    fake_init_with(&f, caps, true);
    in_place_arenas(&f, 1, 2u);
    (void)until_whole(&f, 100);
    frames(&f, 5);
    stage_arenas(&f, 2, 9u);
    adds_sent(&f, true);
    most = 0;
    for( int i = 0; i < 30; i++ )
    {
        int const before = f.arenas_made;
        (void)frame(&f, 100, 0u);
        if( f.arenas_made - before > most )
            most = f.arenas_made - before;
    }
    CHECK(most == 1, "without the policy %d arenas a step", most);
    fake_free(&f);
}

static void
test_pool_expected_stage_made_ahead(void)
{
    struct Fake f;
    struct TRSPK_BakeCaps caps = caps_pooled();
    int made;
    printf("TEST: the pool -- a stage the job expects, larger than the floor, has its arenas made before it opens\n");
    fake_init_with(&f, caps, true);
    pool_keep(&f, 0u);
    in_place_arenas(&f, 1, 3u);
    (void)until_whole(&f, 100);
    frames(&f, 20);
    CHECK(f.bake.pool.spare_arena_count == 4u, "floor %u, want 4", f.bake.pool.spare_arena_count);
    /* The REBUILD: about three times the records (72): ceil(72 x 32,766 x
     * 17/16 / 262,144) = 10 arenas, made a step at a time before any stage. */
    ToriDraw_SceneSetStageExpected(f.scene, 72);
    frames(&f, 20);
    CHECK(f.bake.pool.spare_arena_count == 10u, "%u spares for the expected stage, want 10",
        f.bake.pool.spare_arena_count);
    CHECK(f.bake.pool.arenas_made_staged == 6u, "made %u ahead of it", f.bake.pool.arenas_made_staged);
    /* Then it opens: it makes nothing. */
    made = f.arenas_made;
    stage_arenas(&f, 2, 9u);
    adds_sent(&f, true);
    CHECK(until_prepared(&f) < 1000, "the stage was never prepared");
    CHECK(f.arenas_made == made, "the stage made %d arenas", f.arenas_made - made);
    fake_free(&f);
    /* Superseded before it opens: the word is withdrawn, the arenas stay
     * spares, and only the excess over the floor goes when quiet. */
    fake_init_with(&f, caps, true);
    pool_keep(&f, 0u);
    in_place_arenas(&f, 1, 3u);
    (void)until_whole(&f, 100);
    frames(&f, 20);
    ToriDraw_SceneSetStageExpected(f.scene, 72);
    frames(&f, 20);
    ToriDraw_SceneSetStageExpected(f.scene, 0);
    frames(&f, 10);
    CHECK(f.bake.pool.spare_arena_count == 10u, "withdrawn: %u spares", f.bake.pool.spare_arena_count);
    CHECK(f.buffers_deleted == 0, "withdrawn: %d deleted at once", f.buffers_deleted);
    frames(&f, (int)TRSPK_BAKE_POOL_QUIET_FRAMES + 20);
    CHECK(f.bake.pool.spare_arena_count == 4u, "%u spares after the quiet period, want the floor 4",
        f.bake.pool.spare_arena_count);
    fake_free(&f);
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
    fake_init_with(&f, caps_pooled(), true);
    memset(drawn_step, 0, sizeof(drawn_step));
    first = trspk_bake_page_write(&f.bake, 0u, &previous, &fresh);
    CHECK(first != 0u && fresh && previous == 0u, "a new page: buffer %u fresh %d previous %u", first, fresh, previous);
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
        (void)frame(&f, 0, 0u);
        trspk_bake_page_drawn(&f.bake, 0u);
        buffer = trspk_bake_page_write(&f.bake, 0u, &previous, &fresh);
        CHECK(buffer != 0u && buffer < 64u, "frame %d: buffer %u", i, buffer);
        if( buffer == 0u || buffer >= 64u )
            break;
        CHECK(!fresh, "frame %d: an existing page called fresh", i);
        CHECK(previous != 0u, "frame %d: a page drawn last frame written in place", i);
        /* `buffer` was last drawn at drawn_step[buffer]: that frame must be
         * out of flight now (this frame's step is frame_serial + 1). */
        CHECK(drawn_step[buffer] == 0u || f.bake.frame_serial + 1u - drawn_step[buffer] > TRSPK_BAKE_FRAMES_IN_FLIGHT,
            "frame %d: buffer %u drawn at step %u is written at step %u", i, buffer, drawn_step[buffer],
            f.bake.frame_serial + 1u);
        drawn_step[buffer] = f.bake.frame_serial + 1u;
    }
    CHECK(f.pages_made <= (int)TRSPK_BAKE_FRAMES_IN_FLIGHT + 2, "a ring of %d page buffers", f.pages_made);
    /* Not drawn for a while: written in place again. */
    for( int i = 0; i < 5; i++ )
        (void)frame(&f, 0, 0u);
    {
        uint32_t const current = trspk_bake_page_buffer(&f.bake, 0u);
        CHECK(trspk_bake_page_write(&f.bake, 0u, &previous, &fresh) == current && previous == 0u,
            "an idle page was renamed");
    }
    /* The group emptied: its pages go back, then after the quiet period. */
    trspk_bake_pages_trim(&f.bake, 0u);
    CHECK(f.bake.pool.page_count == 0u, "pages left %u", f.bake.pool.page_count);
    for( uint32_t i = 0u; i < TRSPK_BAKE_POOL_QUIET_FRAMES + 16u; i++ )
        (void)frame(&f, 0, 0u);
    CHECK(f.bake.pool.spare_page_count == 0u, "spare pages left after the quiet period: %u",
        f.bake.pool.spare_page_count);
    CHECK(f.buffers_deleted == f.pages_made, "deleted %d of %d", f.buffers_deleted, f.pages_made);
    fake_free(&f);
}

static void
test_stage_buffer_remade_keeps_world_drawn(void)
{
    struct Fake f;
    printf("TEST: a stage's buffer made anew (WebGL1/GLES2 grow) leaves the drawn world drawn\n");
    fake_init(&f, caps_default());
    in_place(&f, 1, 200);
    (void)until_whole(&f, 200);
    f.scene->next_batch_id = 2; /* the scene's stage id is the build's */
    stage_begin(&f, 2, 200);
    adds_sent(&f, true);
    (void)until_prepared(&f);
    CHECK(f.bake.stage_prepared_said, "the stage was never prepared");
    trspk_bake_event(&f.bake, TRSPK_BAKE_EV_STAGE_GPU_RESET);
    CHECK(!trspk_bake_world_pending(&f.bake), "a stage buffer re-made put the drawn world on the replace path");
    CHECK(!f.bake.stage_prepared_said, "the stage is still called prepared");
    CHECK(f.build.stage.uploaded_seq == 0u, "the stage is still believed uploaded");
    CHECK(frame(&f, 200, 0u) == 0, "a drawn record was held");
    (void)until_prepared(&f);
    CHECK(f.bake.stage_prepared_said, "the stage was never prepared again");
    fake_free(&f);
}

/* The scene's stage swapped in by the commit's adoption, as
 * app_world_job_commit does (ToriDraw_SceneAdoptPool emits the SWAP). */
static void
scene_adopt_stage(struct Fake* f)
{
    ToriDraw_SceneSetDeferredPool(f->scene, -1);
    ToriDraw_SceneAdoptPool(f->scene, FAKE_STAGE_POOL, TORIDRAW_SCENE_POOL_STATIC);
}

/*
 * logs/taskq/rebuild_bake_review3, finding 2: the app decides whether a frame
 * is blanked (ToriDraw_SceneWorldPending) BEFORE the renderer takes that
 * frame's BEGIN or SWAP. A BEGIN, or a SWAP of a stage not baked and up
 * whole, must blank the frame it is queued in, not only the next one; a
 * prepared stage's swap must not; a lane that does not say (Soft3D) never is.
 */
static void
test_world_pending_before_the_renderer_takes_it(void)
{
    struct Fake f;
    printf("TEST: a queued BEGIN or unprepared SWAP blanks its own frame\n");

    /* An in-place build: the scene's BEGIN, before the renderer sees it. */
    fake_init(&f, caps_default());
    ToriDraw_SceneBatchBegin(f.scene);
    ToriDraw_SceneBatchEnd(f.scene);
    CHECK(ToriDraw_SceneWorldPending(f.scene), "a queued BEGIN did not blank the frame it was queued in");
    in_place(&f, 1, 200); /* the renderer takes it */
    CHECK(ToriDraw_SceneWorldPending(f.scene), "the renderer's replace path is not pending");
    (void)until_whole(&f, 200);
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "still pending once the build is whole");

    /* A forced swap: a stage sent but not prepared. */
    f.scene->next_batch_id = 2; /* the scene's stage id is the build's */
    stage_begin(&f, 2, 200);
    adds_sent(&f, true);
    CHECK(!f.bake.stage_prepared_said, "the stage was prepared before a frame stepped");
    scene_adopt_stage(&f);
    CHECK(ToriDraw_SceneWorldPending(f.scene), "a queued unprepared SWAP did not blank its frame");
    swap(&f, 2);
    CHECK(ToriDraw_SceneWorldPending(f.scene), "the swapped-in unprepared stage is not pending");
    (void)until_whole(&f, 200);
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "still pending once the swapped-in build is whole");

    /* A prepared stage: its swap is drawn at once, no frame blanked. */
    f.scene->next_batch_id = 3; /* the scene's stage id is the build's */
    stage_begin(&f, 3, 200);
    adds_sent(&f, true);
    (void)until_prepared(&f);
    CHECK(ToriDraw_SceneStageBatchPrepared(f.scene), "the stage was never prepared");
    scene_adopt_stage(&f);
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "a prepared stage's SWAP blanked a frame");
    swap(&f, 3);
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "a prepared stage went on the replace path");
    fake_free(&f);

    /* A lane that does not prebake says "prepared" with nothing baked: its
     * swap is on the replace path, and the scene knows it. */
    {
        struct TRSPK_BakeCaps caps = caps_default();
        caps.stage_prebake = false;
        fake_init(&f, caps);
        in_place(&f, 1, 200);
        (void)until_whole(&f, 200);
        f.scene->next_batch_id = 2;
        stage_begin(&f, 2, 200);
        adds_sent(&f, true);
        (void)until_prepared(&f);
        CHECK(ToriDraw_SceneStageBatchPrepared(f.scene), "the unbaked stage was never said prepared");
        scene_adopt_stage(&f);
        CHECK(ToriDraw_SceneWorldPending(f.scene), "a prepared-unbaked SWAP did not blank its frame");
        swap(&f, 2);
        CHECK(ToriDraw_SceneWorldPending(f.scene), "the unbaked stage is not on the replace path");
        fake_free(&f);
    }

    /* Soft3D says nothing of staging: nothing it is sent blanks a frame. */
    fake_init(&f, caps_default());
    ToriDraw_SceneSetBatchStaging(f.scene, false);
    ToriDraw_SceneBatchBegin(f.scene);
    ToriDraw_SceneBatchEnd(f.scene);
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "a BEGIN blanked a lane that does not stage");
    fake_free(&f);
}

/*
 * logs/taskq/rebuild_bake_review3, finding 3: on a lane that keeps no CPU copy
 * a stage's pages go once uploaded. An element the commit's adoption sends to
 * the stage again (its model or position set after the stage step sent it)
 * must not be baked back into a released page: the page made resident again
 * would go up with zeros for its neighbours, and the upload's span from it to
 * the frontier crosses other released pages. It is detached instead (its
 * draws bake it on their own); one in the page still being filled is baked
 * again in place.
 */
static void
test_readd_into_released_page(void)
{
    struct Fake f;
    struct TRSPK_BakeCaps caps = caps_default();
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    struct TRSPK_VBO const* vbo;
    printf("TEST: no CPU copy: an element sent to a stage again after its page went back is not baked into it\n");
    caps.free_after_upload = true;
    fake_init(&f, caps);
    f.walk_pages = true;
    in_place(&f, 1, 200);
    (void)until_whole(&f, 200);
    f.scene->next_batch_id = 2;
    stage_begin(&f, 2, 3000);
    adds_sent(&f, true);
    (void)until_prepared(&f);
    CHECK(f.bake.stage_prepared_said, "the stage was never prepared");
    vbo = trspk_batch32_vbo(f.build.stage.batch);
    CHECK(vbo->page_count >= 3u, "the stage spans %u pages, too few to test", vbo->page_count);
    CHECK(vbo->pages && !vbo->pages[0], "the stage's first page was not released after its upload");
    CHECK(vbo->pages && vbo->pages[(vbo->vertex_count - 1u) >> TRSPK_PAGE_SHIFT], "the page being filled was released");
    /* The adoption sends element 0 (a released page) and element 2999 (the
     * last, resident page) again, each the size it had (add_records). */
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    trspk_world_record_add(&f.build.stage, 0, 0, 0, 3u * (uint32_t)(10 + 0 % 50), model, &position);
    trspk_world_record_add(&f.build.stage, 2999, 0, 0, 3u * (uint32_t)(10 + 2999 % 50), model, &position);
    swap(&f, 2);
    (void)until_whole(&f, 3000);
    CHECK(f.released_reads == 0, "an upload walked %d released page(s)", f.released_reads);
    CHECK(!trspk_world_slot_describes(&f.build.world, 0), "the element in a released page is still the build's");
    CHECK(trspk_world_slot_describes(&f.build.world, 2999), "the element in a resident page was detached");
    CHECK(f.build.world.unbaked == 0u, "the build is not whole");
    fake_free(&f);
}

/*
 * logs/taskq/rebuild_bake_review3, finding 4: a failed upload of the drawn
 * build skips the world pass. The flag is written only when an upload runs,
 * and none runs after a CLEAR (nothing baked) -- so it has to end with the
 * build it was about: at CLEAR, BEGIN, SWAP and a GPU reset; END keeps it.
 */
static void
test_world_upload_failure_ends_with_its_build(void)
{
    struct Fake f;
    printf("TEST: a failed upload of the drawn build is forgotten when that build ends\n");
    fake_init(&f, caps_default());
    in_place(&f, 1, 200);
    f.world_upload_refused = true;
    (void)frame(&f, 0, 0u);
    CHECK(trspk_bake_world_upload_failed(&f.bake), "a refused upload was not reported");
    f.world_upload_refused = false;
    trspk_world_slot_drop(&f.build.world);
    trspk_bake_event(&f.bake, TRSPK_BAKE_EV_CLEAR);
    for( int i = 0; i < 5; i++ )
        (void)frame(&f, 0, 0u);
    CHECK(!trspk_bake_world_upload_failed(&f.bake), "a CLEAR left the failed upload standing over an empty world");

    in_place(&f, 2, 200);
    f.world_upload_refused = true;
    (void)frame(&f, 0, 0u);
    f.world_upload_refused = false;
    trspk_bake_event(&f.bake, TRSPK_BAKE_EV_END);
    CHECK(trspk_bake_world_upload_failed(&f.bake), "END forgot a failure of the same build");
    trspk_bake_event(&f.bake, TRSPK_BAKE_EV_GPU_RESET);
    CHECK(!trspk_bake_world_upload_failed(&f.bake), "a GPU reset left the failure of storage it took");

    f.world_upload_refused = true;
    (void)frame(&f, 0, 0u);
    f.world_upload_refused = false;
    in_place(&f, 3, 200); /* BEGIN */
    CHECK(!trspk_bake_world_upload_failed(&f.bake), "a BEGIN left the old build's failure standing");

    f.world_upload_refused = true;
    (void)frame(&f, 0, 0u);
    f.world_upload_refused = false;
    f.scene->next_batch_id = 4;
    stage_begin(&f, 4, 200);
    adds_sent(&f, true);
    swap(&f, 4);
    CHECK(!trspk_bake_world_upload_failed(&f.bake), "a SWAP left the retired build's failure standing");
    fake_free(&f);
}

/*
 * logs/taskq/rebuild_bake_review3, finding 6: a STAGE_BEGIN that comes before
 * the first frame step after a swap must not take the retired build's storage
 * -- the buffer the last frame drew from -- on any lane: the retired build is
 * released first (trspk_bake_release_retired), as the step would have.
 */
static void
test_stage_begun_before_the_step_after_a_swap(void)
{
    struct Fake f;
    int releases;
    printf("TEST: a stage begun in the swap's frame step gets storage of its own\n");
    fake_init(&f, caps_default());
    in_place(&f, 1, 200);
    (void)until_whole(&f, 200);
    f.scene->next_batch_id = 2;
    stage_begin(&f, 2, 200);
    adds_sent(&f, true);
    (void)until_prepared(&f);
    swap(&f, 2);
    CHECK(f.build.stage_release_pending, "the swap left nothing to release");
    releases = f.stage_releases;
    f.scene->next_batch_id = 3;
    stage_begin(&f, 3, 200); /* no frame step between */
    CHECK(f.stage_releases == releases + 1, "the retired build was not released before the new stage took storage");
    CHECK(!f.build.stage_release_pending, "still pending after the stage began");
    (void)frame(&f, 200, 0u);
    CHECK(f.stage_releases == releases + 1, "the next step released the new stage");
    (void)until_prepared(&f);
    CHECK(f.bake.stage_prepared_said, "the stage begun in the swap's step was never prepared");
    fake_free(&f);
}

/*
 * logs/taskq/rebuild_bake_review3, finding 1: a phone stages a scene beside
 * the drawn one only while two scenes' world bytes fit an eighth of the
 * memory it reports (2 GB when it reports none). Scenes over every standable
 * square of the rev 242 cache at 52 B a vertex: 41 MiB median, 167 p95, 257
 * p99, 477 the largest. The drawn scene is taken to be as big as the staged.
 */
static void
test_device_cap_decides_staging(void)
{
    static uint64_t const mib = 1ull << 20;
    static uint64_t const gib = 1ull << 30;
    static uint64_t const scenes[4] = { 41, 167, 257, 477 };
    static struct
    {
        uint64_t device_gib; /* 0: the device says nothing */
        bool fits[4];
    } const rows[] = {
        { 0, { true, false, false, false } },
        { 2, { true, false, false, false } },
        { 3, { true, true, false, false } },
        { 4, { true, true, false, false } },
        { 6, { true, true, true, false } },
        { 8, { true, true, true, true } },
        { 12, { true, true, true, true } },
    };
    printf("TEST: the device's cap: a phone stages two scenes only within an eighth of its memory\n");
    CHECK(trspk_bake_device_world_cap_bytes(0u) == trspk_bake_device_world_cap_bytes(2u * gib),
        "a device that reports nothing is not taken for a 2 GB one");
    CHECK(trspk_bake_device_world_cap_bytes(2u * gib) == 256u * mib, "a 2 GB device's cap is not 256 MiB");
    for( size_t r = 0; r < sizeof(rows) / sizeof(rows[0]); r++ )
    {
        uint64_t const cap = trspk_bake_device_world_cap_bytes(rows[r].device_gib * gib);
        for( int i = 0; i < 4; i++ )
        {
            bool const fits = trspk_bake_stage_cap_fits(scenes[i] * mib, scenes[i] * mib, cap);
            CHECK(fits == rows[r].fits[i],
                "device %llu GiB (cap %llu MiB), two %llu MiB scenes: %s, want %s",
                (unsigned long long)rows[r].device_gib,
                (unsigned long long)(cap / mib),
                (unsigned long long)scenes[i],
                fits ? "staged" : "in place",
                rows[r].fits[i] ? "staged" : "in place");
        }
    }
    /* The cap's edge, and a drawn scene past the cap on its own. */
    CHECK(trspk_bake_stage_cap_fits(128u * mib, 128u * mib, 256u * mib), "exactly the cap was refused");
    CHECK(!trspk_bake_stage_cap_fits(128u * mib, 128u * mib + 1u, 256u * mib), "one byte over the cap was staged");
    CHECK(!trspk_bake_stage_cap_fits(477u * mib, 1u, 256u * mib), "a drawn scene over the cap let a stage in");
    CHECK(!trspk_bake_stage_cap_fits(0u, 477u * mib, 256u * mib), "a stage over the cap alone was staged");
    CHECK(!trspk_bake_stage_cap_fits(UINT64_MAX - 1u, 2u, 256u * mib), "the sum wrapped");
}

/* The paged build of WebGL1/GLES2 (Batch16 chunks), with no CPU copy: what the
 * module's release (trspk_bake_release_uploaded) does to it, driven directly. */
static void
test_paged_release(void)
{
    struct TRSPK_WorldBuild build;
    struct TRSPK_WorldSlot* w;
    struct TRSPK_Batch16Reservation reservation;
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    uint32_t entry_index;
    uint32_t chunks;
    uint32_t released;
    printf("TEST: no CPU copy, paged: uploaded chunks go, a re-bake makes one again, a re-add into one detaches\n");
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    trspk_world_build_init_paged(
        &build, TRSPK_VERTEX_FORMAT_GLES2_OS1, NULL, NULL, TRSPK_PREP_TARGET_US, TRSPK_PREP_SLICE_US);
    w = &build.world;
    trspk_world_slot_begin(w, 1);
    /* 400 records of 600 vertices: 240,000 vertices, four chunks. */
    for( int i = 0; i < 400; i++ )
        trspk_world_record_add(w, i, 0, 0, 600u, model, &position);
    CHECK(trspk_world_build_end(&build, 1), "END");
    for( int r = 0; r < 400; r++ )
        trspk_world_record_take_paged(w, r, &reservation, &entry_index);
    chunks = trspk_batch16_chunk_count(w->pages);
    CHECK(chunks == 4u, "%u chunks", chunks);
    /* Nothing uploaded: nothing goes. */
    CHECK(trspk_batch16_release_uploaded(w->pages, true) == 0u, "released a chunk never uploaded");
    /* All but the last uploaded (as es2_upload_static_batch_chunk clears). */
    for( uint32_t c = 0u; c < chunks; c++ )
        trspk_vbo_clear_dirty(trspk_batch16_get_chunk(w->pages, c)->vbo);
    released = trspk_batch16_release_uploaded(w->pages, false);
    CHECK(released == chunks - 1u, "released %u below the chunk being filled", released);
    CHECK(trspk_batch16_chunk_resident(w->pages, chunks - 1u), "released the chunk being filled");
    CHECK(trspk_batch16_get_chunk(w->pages, 0u)->vbo->capacity == 0u, "a released chunk kept its storage");
    CHECK(trspk_batch16_get_chunk(w->pages, 0u)->vertex_count > 0u, "a released chunk forgot its vertices");
    /* A record added again into a released chunk detaches; one in the chunk
     * being filled is baked again in place. */
    trspk_world_record_add(w, 0, 0, 0, 600u, model, &position);
    CHECK(trspk_element_mask_test(&w->detached, 0), "a re-add into a released chunk was not detached");
    trspk_world_record_add(w, 399, 0, 0, 600u, model, &position);
    CHECK(!trspk_element_mask_test(&w->detached, 399), "a re-add into the resident chunk detached");
    CHECK(w->unbaked == 1u, "%u unbaked", w->unbaked);
    /* A re-bake (after a GPU loss) makes a released chunk again, zeroed and
     * dirty whole, and a whole build's chunks all go once clean. */
    trspk_world_slot_rebake(w);
    for( int r = 1; r < 400; r++ )
        trspk_world_record_take_paged(w, r, &reservation, &entry_index);
    CHECK(trspk_batch16_chunk_count(w->pages) == chunks, "the re-bake placed anew");
    for( uint32_t c = 0u; c < chunks; c++ )
    {
        struct TRSPK_Batch16Chunk* chunk = trspk_batch16_get_chunk(w->pages, c);
        CHECK(trspk_batch16_chunk_resident(w->pages, c), "chunk %u not made again", c);
        CHECK(chunk->vbo->capacity >= chunk->vertex_count, "chunk %u made short", c);
        /* The released ones are dirty whole; the one kept is dirtied by its
         * poses' bakes (es2_bake_pose_vertices), which this test does not run. */
        CHECK(c == chunks - 1u || trspk_vbo_is_dirty(chunk->vbo), "chunk %u made again but not dirty", c);
        trspk_vbo_clear_dirty(chunk->vbo);
    }
    released = trspk_batch16_release_uploaded(w->pages, true);
    CHECK(released == chunks, "a whole build released %u of %u", released, chunks);
    trspk_world_build_free(&build);
}

/* The prefill budget is the lane's (trspk_world_build.h): a native lane keeps
 * 6/4 ms -- its frame's work is on screen as it is -- and WebGL2's
 * rAF-paced, pooled lane takes 12/10; TORIRS_PREP_TARGET_US / _SLICE_US
 * override either. */
static void
test_prep_budget_per_lane(void)
{
    struct TRSPK_WorldBuild build;
    printf("TEST: the prefill budget is the lane's: 6/4 ms natively, 12/10 ms on WebGL2, the environment over both\n");
    trspk_world_build_init(
        &build, TRSPK_VERTEX_FORMAT_ES3_OS241TFA, NULL, NULL, TRSPK_PREP_TARGET_US, TRSPK_PREP_SLICE_US);
    CHECK(build.prep_target_us == 6000u, "native target %llu", (unsigned long long)build.prep_target_us);
    CHECK(build.prep_slice_us == 4000u, "native slice %llu", (unsigned long long)build.prep_slice_us);
    trspk_world_build_free(&build);
    trspk_world_build_init_paged(
        &build, TRSPK_VERTEX_FORMAT_GLES2_OS1, "", "", TRSPK_PREP_TARGET_US, TRSPK_PREP_SLICE_US);
    CHECK(build.prep_target_us == 6000u, "paged target %llu", (unsigned long long)build.prep_target_us);
    CHECK(build.prep_slice_us == 4000u, "paged slice %llu", (unsigned long long)build.prep_slice_us);
    trspk_world_build_free(&build);
    trspk_world_build_init(&build, TRSPK_VERTEX_FORMAT_ES3_OS241TFA, NULL, NULL, TRSPK_PREP_TARGET_US_WEBGL2,
        TRSPK_PREP_SLICE_US_WEBGL2);
    CHECK(build.prep_target_us == 12000u, "WebGL2 target %llu", (unsigned long long)build.prep_target_us);
    CHECK(build.prep_slice_us == 10000u, "WebGL2 slice %llu", (unsigned long long)build.prep_slice_us);
    trspk_world_build_free(&build);
    trspk_world_build_init(&build, TRSPK_VERTEX_FORMAT_ES3_OS241TFA, "7000", "3000", TRSPK_PREP_TARGET_US_WEBGL2,
        TRSPK_PREP_SLICE_US_WEBGL2);
    CHECK(build.prep_target_us == 7000u, "environment target %llu", (unsigned long long)build.prep_target_us);
    CHECK(build.prep_slice_us == 3000u, "environment slice %llu", (unsigned long long)build.prep_slice_us);
    trspk_world_build_free(&build);
}

int
main(void)
{
    test_budget_never_collapses();
    test_nothing_baked_in_a_draw();
    test_stage_after_adds();
    test_no_drawn_writes();
    test_stage_swapped_unprepared_replaces();
    test_no_staging_completes();
    test_no_prebake_prepared_once_sent();
    test_determinism();
    test_in_place_no_second_build();
    test_cancel_releases();
    test_swap_releases_old();
    test_stage_heap_rule();
    test_frame_locked_reads_no_clock();
    test_withheld_frame_bakes();
    test_gpu_reset();
    test_free_after_upload();
    test_rebake_after_reset();
    test_pool_reuse_and_hold();
    test_pool_cancel_returns_arenas_at_once();
    test_pool_partial_upload_releases_sent();
    test_pool_shrinks_when_quiet();
    test_pool_precreates_within_the_bound();
    test_pool_floor_keeps_a_scene();
    test_pool_floor_shrinks_only_the_excess();
    test_pool_floor_within_the_caps();
    test_pool_step_budget_in_bytes();
    test_pool_expected_stage_made_ahead();
    test_pose_pages_never_written_in_flight();
    test_stage_buffer_remade_keeps_world_drawn();
    test_world_pending_before_the_renderer_takes_it();
    test_readd_into_released_page();
    test_world_upload_failure_ends_with_its_build();
    test_stage_begun_before_the_step_after_a_swap();
    test_device_cap_decides_staging();
    test_paged_release();
    test_prep_budget_per_lane();
#if TORIRS_BAKE_PROFILING
    {
        /* The reports against the ones the profile made before it was the
         * telemetry source bake_profile (render/test/trspk_bake_profile_golden.txt).
         * TRSPK_BAKE_PROFILE_GOLDEN_OUT=<path> writes them instead. */
        char const* out = getenv("TRSPK_BAKE_PROFILE_GOLDEN_OUT");
        printf("TEST: a profiling build's reports are the pre-port ones, byte for byte (%zu bytes)\n", g_reports_len);
        if( out )
        {
            FILE* f = fopen(out, "wb");
            assert(f);
            fwrite(g_reports, 1, g_reports_len, f);
            fclose(f);
        }
        else
        {
            static char golden[1u << 20];
            FILE* f = fopen("render/test/trspk_bake_profile_golden.txt", "rb");
            size_t n;
            CHECK(f != NULL, "no golden");
            n = f ? fread(golden, 1, sizeof(golden), f) : 0u;
            if( f )
                fclose(f);
            CHECK(g_reports_len > 0u, "no report was made");
            CHECK(n == g_reports_len && memcmp(golden, g_reports, n) == 0,
                "the reports differ from the golden (%zu bytes, golden %zu)", g_reports_len, n);
        }
        printf("TEST: the host's meter is handed the profile's hooks and clock reads; off, nothing is "
               "recorded or reported\n");
        CHECK(g_prof_hooks > 0u && g_prof_clock_reads > 0u, "handed %llu hooks, %llu clock reads",
            (unsigned long long)g_prof_hooks, (unsigned long long)g_prof_clock_reads);
        {
            /* A test that reports when on (the determinism run's two
             * builds), run off twice -- the first ask off still hands over
             * what the last frame on counted -- then on again. */
            size_t before = g_reports_len;
            test_determinism();
            CHECK(g_reports_len > before, "the determinism run reports when on");
            g_prof_off = true;
            before = g_reports_len;
            test_determinism();
            g_prof_hooks = 0u;
            g_prof_clock_reads = 0u;
            test_determinism();
            CHECK(g_reports_len == before, "%zu bytes reported while off", g_reports_len - before);
            CHECK(g_prof_hooks == 0u && g_prof_clock_reads == 0u, "%llu hooks, %llu clock reads while off",
                (unsigned long long)g_prof_hooks, (unsigned long long)g_prof_clock_reads);
            g_prof_off = false;
        }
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
