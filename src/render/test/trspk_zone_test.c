/*
 * The static world's zones (3rd/trspk/core/trspk_zone.h) against a fake back
 * end: a clock the bakes advance, buffers that are only numbered, bakes and
 * uploads that are only counted. No GL.
 *
 *   make -C src test-trspk-zone
 */
#include "core/trspk_bake.h"
#include "core/trspk_zone.h"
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

/* The scene's pool a stage is "sent" from: an empty one, so the stage is all
 * sent in one step (the scene's own sending is test_scene_*'s, below). */
#define FAKE_STAGE_POOL TORIDRAW_SCENE_POOL_STATIC_VIEW(3)
#define FAKE_BUFFERS 8192
#define LOG_MAX 100000

struct Fake
{
    struct TRSPK_PrepBudget prep;
    struct TRSPK_Bake bake;
    struct ToriDraw_Scene* scene;
    uint64_t now;
    /* The fake's bake costs this many microseconds a vertex (x 1/16). */
    uint64_t sixteenths_us_per_vertex;
    uint32_t next_buffer;
    /* Each buffer's size, and the frame step it was last written (0 never). */
    uint32_t buffer_vertices[FAKE_BUFFERS];
    uint32_t buffer_written[FAKE_BUFFERS];
    bool buffer_deleted[FAKE_BUFFERS];
    int buffers_made;
    int buffers_deleted;
    int records_baked;
    int uploads;
    uint64_t bytes;
    bool refuse_buffers;
    int prepared;
    int windows_presented;
    int windows_whole;
    struct TRSPK_ZoneWindowStats last_present;
    struct TRSPK_ZoneWindowStats last_whole;
    int dropped_callbacks;
    /* The first zone the last frame step baked, -1 none. */
    int first_baked;
    /* The plan: 'z' zone baked, 'u' uploaded. */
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
    return ((struct Fake*)ctx)->now;
}

static void
fake_stage_prepared(
    void* ctx,
    int stage_id)
{
    (void)stage_id;
    ((struct Fake*)ctx)->prepared++;
}

static uint32_t
fake_buffer_create(
    void* ctx,
    uint32_t vertices,
    bool zone)
{
    struct Fake* f = (struct Fake*)ctx;
    uint32_t buffer;
    CHECK(zone, "a zone's buffer is made as a zone's");
    if( f->refuse_buffers )
        return 0u;
    buffer = ++f->next_buffer;
    assert(buffer < FAKE_BUFFERS);
    f->buffer_vertices[buffer] = vertices;
    f->buffers_made++;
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
    (void)triangles;
    CHECK(r->zone == zone, "record %d baked for zone %u, is zone %u's", record, zone, r->zone);
    CHECK(vertex_base + r->vertex_count <= vbo->vertex_count, "the record's place is in the scratch");
    CHECK(!r->hidden, "a hidden record is not baked");
    f->records_baked++;
    if( f->first_baked < 0 )
        f->first_baked = (int)zone;
    fake_log(f, 'z', (int)zone);
    f->now += (uint64_t)r->vertex_count * f->sixteenths_us_per_vertex / 16u;
}

static bool
fake_zone_upload(
    void* ctx,
    uint32_t buffer,
    const struct TRSPK_VBO* vbo,
    uint32_t vertices)
{
    struct Fake* f = (struct Fake*)ctx;
    assert(buffer < FAKE_BUFFERS);
    CHECK(!f->buffer_deleted[buffer], "upload into a deleted buffer %u", buffer);
    CHECK(vertices <= f->buffer_vertices[buffer], "the zone fits its buffer");
    CHECK(vertices == vbo->vertex_count, "the scratch is sent whole");
    f->buffer_written[buffer] = f->bake.frame_serial;
    f->uploads++;
    f->bytes += (uint64_t)vertices * f->bake.caps.vertex_bytes;
    fake_log(f, 'u', (int)buffer);
    return true;
}

static void
fake_zone_dropped(
    void* ctx,
    uint32_t zone)
{
    (void)zone;
    ((struct Fake*)ctx)->dropped_callbacks++;
}

static void
fake_zone_window(
    void* ctx,
    char const* what,
    const struct TRSPK_ZoneWindowStats* stats)
{
    struct Fake* f = (struct Fake*)ctx;
    if( strcmp(what, "present") == 0 )
    {
        f->windows_presented++;
        f->last_present = *stats;
    }
    else
    {
        CHECK(strcmp(what, "whole") == 0, "a window is presented or whole");
        f->windows_whole++;
        f->last_whole = *stats;
    }
}

static void
fake_init(
    struct Fake* f,
    bool stage_prebake)
{
    struct TRSPK_BakeBackend backend;
    struct TRSPK_BakeCaps caps;
    memset(f, 0, sizeof(*f));
    f->now = 1000000u;
    f->sixteenths_us_per_vertex = 16u; /* 1 us a vertex */
    trspk_prep_budget_init(&f->prep, NULL, NULL, TRSPK_PREP_TARGET_US_WEBGL2, TRSPK_PREP_SLICE_US_WEBGL2);
    f->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(f->scene);
    ToriDraw_SceneSetStageSupported(f->scene, true);
    memset(&backend, 0, sizeof(backend));
    backend.ctx = f;
    backend.now_us = fake_now;
    backend.scene = &f->scene;
    backend.stage_prepared = fake_stage_prepared;
    backend.buffer_create = fake_buffer_create;
    backend.buffer_delete = fake_buffer_delete;
    backend.zone_bake = fake_zone_bake;
    backend.zone_upload = fake_zone_upload;
    backend.zone_dropped = fake_zone_dropped;
    backend.zone_window = fake_zone_window;
    memset(&caps, 0, sizeof(caps));
    caps.stage_prebake = stage_prebake;
    caps.vertex_bytes = 16u;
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

/* The element id of record `i` of zone (x, z): distinct across zones. */
static int
element_of(
    int x,
    int z,
    int i)
{
    return ((x & 63) * 64 + (z & 63)) * 64 + i;
}

/* A zone of `records` records of `faces` faces each, sent whole. */
static void
send_zone(
    struct Fake* f,
    int x,
    int z,
    uint64_t key,
    int records,
    uint32_t faces)
{
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    trspk_zone_begin(&f->bake, x, z, key);
    for( int i = 0; i < records; i++ )
    {
        position.x = 64 + 128 * (i % 8);
        position.z = 64 + 128 * ((i / 8) % 8);
        trspk_zone_add(&f->bake, x, z, element_of(x, z, i), 0, 0, faces * 3u, model, &position);
    }
    trspk_zone_end(&f->bake, x, z);
}

/* A window of size x size zones from (bx, bz), every zone `records` x `faces`. */
static void
send_window(
    struct Fake* f,
    int bx,
    int bz,
    int size,
    uint64_t key,
    int records,
    uint32_t faces)
{
    for( int z = 0; z < size; z++ )
        for( int x = 0; x < size; x++ )
            send_zone(f, bx + x, bz + z, key, records, faces);
}

static void
drop_window(
    struct Fake* f,
    int bx,
    int bz,
    int size,
    uint64_t key)
{
    for( int z = 0; z < size; z++ )
        for( int x = 0; x < size; x++ )
            trspk_zone_drop(&f->bake, bx + x, bz + z, key);
}

/* One frame: its draws ask for every record of the presented window (held
 * ones counted), then the after-frame step, `work_us` of the frame's own work
 * before it. */
static int
frame(
    struct Fake* f,
    uint64_t work_us)
{
    struct TRSPK_ZoneTable const* table = f->bake.zones;
    uint64_t const start = f->now;
    int held = 0;
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        if( !zone->presented )
            continue;
        for( uint32_t i = 0u; i < zone->record_count; i++ )
        {
            struct TRSPK_ZoneRecord const* r = trspk_zone_record(table, zone->records[i]);
            if( r->hidden )
                continue;
            if( trspk_bake_hold(&f->bake, r->element_id, r->anim_index, r->pose_id) )
                held++;
        }
    }
    f->now += work_us;
    f->first_baked = -1;
    trspk_bake_frame(&f->bake, start);
    return held;
}

static int
zones_in(
    struct Fake const* f,
    enum TRSPK_ZoneState state)
{
    int n = 0;
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
        n += f->bake.zones->zones[z].state == state ? 1 : 0;
    return n;
}

/* A stage open in the scene, its adds "all sent" when `sent`. */
static void
stage_open(
    struct Fake* f,
    bool sent)
{
    if( f->scene->deferred_pool_plus1 == 0 )
        ToriDraw_SceneSetDeferredPool(f->scene, FAKE_STAGE_POOL);
    ToriDraw_SceneSetZoneWindow(f->scene, FAKE_STAGE_POOL, 4000, 4000, 8);
    ToriDraw_SceneStageBegin(f->scene, FAKE_STAGE_POOL);
    if( sent )
        while( !ToriDraw_SceneStageStep(f->scene, 1000) )
        {
        }
}

static void
stage_close(struct Fake* f)
{
    ToriDraw_SceneStageForget(f->scene);
    ToriDraw_SceneSetStageSupported(f->scene, true);
}

/* ---- the tests ------------------------------------------------------------ */

static void
test_class_sizes(void)
{
    printf("TEST: buffer size classes are 2^k, 1.25, 1.5 and 1.75 x 2^k, at most a fifth of one spare\n");
    CHECK(trspk_zone_class_vertices(1u) == TRSPK_ZONE_CLASS_MIN, "the smallest class");
    CHECK(trspk_zone_class_vertices(1024u) == 1024u, "exact");
    CHECK(trspk_zone_class_vertices(1025u) == 1280u, "1.25*2^10");
    CHECK(trspk_zone_class_vertices(1281u) == 1536u, "1.5*2^10");
    CHECK(trspk_zone_class_vertices(1537u) == 1792u, "1.75*2^10");
    CHECK(trspk_zone_class_vertices(1793u) == 2048u, "2^11");
    CHECK(trspk_zone_class_vertices(40000u) == 40960u, "1.25*2^15");
    for( uint32_t v = 1u; v < 300000u; v += 997u )
    {
        uint32_t const c = trspk_zone_class_vertices(v);
        CHECK(c >= v, "a class holds what it is for (%u -> %u)", v, c);
        CHECK(c <= TRSPK_ZONE_CLASS_MIN || (uint64_t)(c - v) * 5u <= (uint64_t)c,
            "at most a fifth of a buffer spare (%u -> %u)", v, c);
    }
}

static void
test_table(void)
{
    struct Fake f;
    printf("TEST: the table -- records by element, zone-local origins, a repeated add replaces\n");
    fake_init(&f, true);
    send_zone(&f, 100, 200, 7u, 5, 10u);
    CHECK(zones_in(&f, TRSPK_ZONE_QUEUED) == 1, "an ENDed zone is queued");
    CHECK(f.bake.zones->live_records == 5u, "five records");
    CHECK(trspk_zone_find(f.bake.zones, element_of(100, 200, 3), 0, 0) < 0, "a record of a zone not presented is not drawn");
    trspk_zone_present(&f.bake, 99, 199, 13);
    {
        int const r = trspk_zone_find(f.bake.zones, element_of(100, 200, 3), 0, 0);
        int ox;
        int oz;
        CHECK(r >= 0, "presented: found");
        trspk_zone_origin(f.bake.zones, trspk_zone_record(f.bake.zones, r)->zone, &ox, &oz);
        CHECK(ox == 1024 && oz == 1024, "origin less the window's base, in scene units (%d, %d)", ox, oz);
        CHECK(trspk_zone_record(f.bake.zones, r)->position.x == 64 + 128 * 3, "zone-local position kept");
    }
    /* Repeated add inside one zone: the later pose. */
    {
        struct ToriDraw_ModelHandle model;
        struct ToriDraw_Position position;
        memset(&model, 0, sizeof(model));
        memset(&position, 0, sizeof(position));
        trspk_zone_begin(&f.bake, 101, 200, 8u);
        trspk_zone_add(&f.bake, 101, 200, 77, 0, 0, 30u, model, &position);
        position.x = 500;
        trspk_zone_add(&f.bake, 101, 200, 77, 0, 0, 60u, model, &position);
        trspk_zone_end(&f.bake, 101, 200);
        CHECK(f.bake.zones->live_records == 6u, "a repeated add is one record");
        CHECK(f.bake.zones->zones[f.bake.zones->queue[1]].record_vertices == 60u, "its size is the later one");
    }
    trspk_zone_drop(&f.bake, 101, 200, 8u);
    trspk_zone_drop(&f.bake, 100, 200, 7u);
    CHECK(f.bake.zones->live_records == 0u, "a dropped zone's records go");
    CHECK(f.dropped_callbacks == 2, "the lane hears each drop");
    CHECK(trspk_zone_find(f.bake.zones, element_of(100, 200, 3), 0, 0) < 0, "and are found no more");
    fake_free(&f);
}

static void
test_budget(void)
{
    struct Fake f;
    int held;
    printf("TEST: the queue under the budget -- arrival order, the check per zone, one zone always\n");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true); /* frame locked: a vertex count */
    /* 16 zones of 20 x 300 faces: 18,000 vertices each, 288,000 in all. */
    send_window(&f, 10, 10, 4, 1u, 20, 300u);
    trspk_zone_present(&f.bake, 10, 10, 4);
    CHECK(trspk_bake_world_pending(&f.bake), "presented before it is up: the replace path");
    CHECK(ToriDraw_SceneWorldPending(f.scene), "the scene shows the loading box");
    held = frame(&f, 0u);
    CHECK(held == 16 * 20, "every record held on the replace path (%d)", held);
    /* In-place locked budget: 4 pages = 262,144 vertices: 14 zones fit, the
     * 15th (it would overrun) waits. */
    CHECK(zones_in(&f, TRSPK_ZONE_UPLOADED) == 14, "fourteen zones baked under the in-place count (%d)",
        zones_in(&f, TRSPK_ZONE_UPLOADED));
    CHECK(f.uploads == 14, "each zone one upload (%d)", f.uploads);
    {
        /* Arrival order: the queue still holds the last two sent. */
        struct TRSPK_Zone const* a = &f.bake.zones->zones[f.bake.zones->queue[0]];
        CHECK(f.bake.zones->queue_count == 2u && a->zone_x == 12 && a->zone_z == 13, "the queue is in arrival order");
    }
    held = frame(&f, 0u);
    CHECK(zones_in(&f, TRSPK_ZONE_UPLOADED) == 16, "the rest the next frame");
    CHECK(!trspk_bake_world_pending(&f.bake), "whole: the replace path ends");
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "and the scene draws the world");
    CHECK(f.windows_whole == 1 && f.last_whole.zones == 16u && f.last_whole.frames == 2u,
        "\"whole\" said once, 16 zones, 2 frames (%d %u %u)", f.windows_whole, f.last_whole.zones,
        f.last_whole.frames);
    held = frame(&f, 0u);
    CHECK(held == 0, "nothing held once up");
    CHECK(f.bake.zones->scratch->vertex_count == 18000u, "one zone's scratch, reused (%u)",
        f.bake.zones->scratch->vertex_count);
    trspk_bake_host_frame_begin(false);

    /* The clock: one zone a frame whatever its size, a second only if it
     * fits what is left. 1 us a vertex, 18 ms a zone, against a slice. */
    drop_window(&f, 10, 10, 4, 1u);
    stage_open(&f, false);
    send_window(&f, 20, 20, 2, 2u, 20, 300u);
    (void)frame(&f, 0u);
    CHECK(zones_in(&f, TRSPK_ZONE_UPLOADED) == 1, "a zone over the slice is still taken, alone (%d)",
        zones_in(&f, TRSPK_ZONE_UPLOADED));
    f.sixteenths_us_per_vertex = 1u; /* now 1.1 ms a zone */
    (void)frame(&f, 0u);
    CHECK(zones_in(&f, TRSPK_ZONE_UPLOADED) >= 2, "a cheaper zone next frame");
    stage_close(&f);
    fake_free(&f);
}

static void
test_present_partial_not_prepared(void)
{
    struct Fake f;
    printf("TEST: a pending window with a zone not up is not prepared; up whole, it is; present swaps\n");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true);
    /* The drawn window. */
    send_window(&f, 0, 0, 3, 1u, 4, 50u);
    trspk_zone_present(&f.bake, 0, 0, 3);
    while( trspk_bake_world_pending(&f.bake) )
        (void)frame(&f, 0u);
    /* The next scene's, staged: sent a zone at a time. */
    stage_open(&f, false);
    send_window(&f, 1, 0, 3, 2u, 400, 200u); /* 240,000 vertices a zone */
    (void)frame(&f, 0u);
    CHECK(f.bake.zones->queue_count > 0u, "not every pending zone baked yet");
    CHECK(!ToriDraw_SceneStagePrepared(f.scene), "not sent: not prepared");
    while( !ToriDraw_SceneStageStep(f.scene, 1000) )
    {
    }
    (void)frame(&f, 0u);
    CHECK(!trspk_zone_pending_uploaded(f.bake.zones), "a pending zone is still queued");
    CHECK(!ToriDraw_SceneStagePrepared(f.scene), "sent, a zone not up: not prepared");
    CHECK(f.prepared == 0, "not said");
    for( int i = 0; i < 20 && !ToriDraw_SceneStagePrepared(f.scene); i++ )
        (void)frame(&f, 0u);
    CHECK(ToriDraw_SceneStagePrepared(f.scene), "every pending zone up: prepared");
    CHECK(f.prepared == 1, "said once (%d)", f.prepared);
    /* The swap: the old zones of the new window's coordinates go, then the
     * present. The drawn ones outside it stay live, undrawn. */
    for( int z = 0; z < 3; z++ )
        trspk_zone_drop(&f.bake, 1, z, 1u);
    for( int z = 0; z < 3; z++ )
        trspk_zone_drop(&f.bake, 2, z, 1u);
    trspk_zone_present(&f.bake, 1, 0, 3);
    CHECK(!trspk_bake_world_pending(&f.bake), "a prepared window swaps in whole: no replace path");
    CHECK(f.last_present.zones == 9u && f.last_present.fresh == 9u && f.last_present.uploaded == 9u,
        "present: 9 zones, 9 sent for it, 9 up (%u %u %u)", f.last_present.zones, f.last_present.fresh,
        f.last_present.uploaded);
    /* 240,000 vertices a zone, and the page tails its records skipped. */
    CHECK(f.last_present.uploads == 9u && f.last_present.bytes >= 9ull * 240000u * 16u &&
              f.last_present.bytes < 9ull * 241000u * 16u,
        "present: the pending window's uploads and bytes (%u %llu)", f.last_present.uploads,
        (unsigned long long)f.last_present.bytes);
    CHECK(f.last_present.frames > 0u, "present: frames from the first ZONE_BEGIN (%u)", f.last_present.frames);
    CHECK(trspk_zone_find(f.bake.zones, element_of(0, 1, 0), 0, 0) < 0, "a zone outside the window is not drawn");
    CHECK(frame(&f, 0u) == 0, "nothing held");
    stage_close(&f);
    fake_free(&f);
}

static void
test_drop_frames_in_flight(void)
{
    struct Fake f;
    uint32_t buffer;
    printf("TEST: a dropped zone's buffer is reused only after the frames in flight\n");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true);
    send_zone(&f, 5, 5, 1u, 10, 100u);
    trspk_zone_present(&f.bake, 5, 5, 1);
    (void)frame(&f, 0u);
    CHECK(!trspk_bake_world_pending(&f.bake), "up");
    buffer = f.bake.zones->zones[0].buffer;
    CHECK(buffer != 0u, "the zone has a buffer");
    /* Drawn by this frame, then dropped and replaced at once by a zone of the
     * same size class. */
    (void)frame(&f, 0u);
    {
        uint32_t const drawn = f.bake.zones->zones[0].drawn_frame;
        trspk_zone_drop(&f.bake, 5, 5, 1u);
        send_zone(&f, 5, 5, 2u, 10, 100u);
        trspk_zone_present(&f.bake, 5, 5, 1);
        CHECK(trspk_bake_world_pending(&f.bake), "the new zone is not up yet");
        (void)frame(&f, 0u);
        CHECK(f.bake.zones->zones[0].state == TRSPK_ZONE_UPLOADED, "the new zone is baked");
        CHECK(f.bake.zones->zones[0].buffer != buffer, "into a NEW buffer: the old one may be read in flight");
        CHECK(f.buffer_written[buffer] < drawn, "the drawn buffer was not written after its draw");
        /* Again, later: the old buffer is ready now. */
        while( f.bake.frame_serial < drawn + TRSPK_BAKE_FRAMES_IN_FLIGHT )
            (void)frame(&f, 0u);
        trspk_zone_drop(&f.bake, 5, 5, 2u);
        send_zone(&f, 5, 5, 3u, 10, 100u);
        trspk_zone_present(&f.bake, 5, 5, 1);
        (void)frame(&f, 0u);
        CHECK(f.bake.zones->zones[0].buffer == buffer, "after the wait the dropped buffer is reused");
        CHECK(f.bake.zones->buffers_reused >= 1u, "counted as reused");
    }
    /* The quiet period: the spare goes. */
    {
        int const deleted = f.buffers_deleted;
        for( uint32_t i = 0u; i < TRSPK_BAKE_POOL_QUIET_FRAMES + 8u; i++ )
            (void)frame(&f, 0u);
        CHECK(f.buffers_deleted > deleted, "spare buffers go after the quiet period");
        CHECK(f.bake.zones->free_count == 0u, "none left (%u)", f.bake.zones->free_count);
    }
    fake_free(&f);
}

static void
test_held_record(void)
{
    struct Fake f;
    struct TRSPK_ZoneTable const* table;
    printf("TEST: a draw of a record whose zone is not up is held, and its zone baked first\n");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true);
    /* Up and drawn. */
    send_window(&f, 0, 0, 2, 1u, 3, 30u);
    trspk_zone_present(&f.bake, 0, 0, 2);
    (void)frame(&f, 0u);
    CHECK(!trspk_bake_world_pending(&f.bake), "up");
    table = f.bake.zones;
    /* A zone of the window lost its buffer (as a GPU loss does to all):
     * modelled by a fresh window where one zone is late. */
    stage_open(&f, true);
    send_window(&f, 0, 0, 2, 2u, 3, 30u);
    /* Not prepared, the job swaps anyway (its deadline): replace path. */
    drop_window(&f, 0, 0, 2, 1u);
    trspk_zone_present(&f.bake, 0, 0, 2);
    CHECK(trspk_bake_world_pending(&f.bake), "an unprepared present takes the replace path");
    {
        int const r = trspk_zone_find(table, element_of(1, 1, 0), 0, 0);
        CHECK(r >= 0, "presented");
        CHECK(trspk_bake_hold(&f.bake, element_of(1, 1, 0), 0, 0), "held: not up");
        CHECK(table->zones[trspk_zone_record(table, r)->zone].wanted, "its zone is asked for");
        f.first_baked = -1;
        trspk_bake_frame(&f.bake, f.now);
        CHECK(f.first_baked == (int)trspk_zone_record(table, r)->zone,
            "the wanted zone is baked first, before the arrival order's (%d)", f.first_baked);
    }
    CHECK(!trspk_bake_world_pending(&f.bake), "up whole");
    CHECK(!trspk_bake_hold(&f.bake, element_of(1, 1, 0), 0, 0), "drawn once up");
    /* A held record is a hold, not a miss: the lane still picks it (the pick
     * is before the hold in every lane); here, only that the record is found. */
    CHECK(trspk_zone_find(table, element_of(1, 1, 0), 0, 0) >= 0, "found while held and after");
    stage_close(&f);
    fake_free(&f);
}

static void
test_kept_zone_and_hides(void)
{
    struct Fake f;
    struct TRSPK_ZoneTable const* table;
    int buffers;
    printf("TEST: a present keeps a zone uploaded for an earlier window; hides, and their clearing\n");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true);
    table = f.bake.zones;
    send_window(&f, 0, 0, 2, 1u, 3, 30u);
    trspk_zone_present(&f.bake, 0, 0, 2);
    (void)frame(&f, 0u);
    /* A runtime change hides one record. */
    trspk_zone_hide(&f.bake, element_of(1, 0, 1));
    CHECK(trspk_zone_find(table, element_of(1, 0, 1), 0, 0) < 0, "a hidden record is not drawn from its zone");
    CHECK(!trspk_bake_hold(&f.bake, element_of(1, 0, 1), 0, 0), "and is not held: the lane draws it elsewhere");
    /* The next window shares column 1: its zones are kept, nothing sent for
     * them; column 2 is new; column 0 is dropped. */
    buffers = f.uploads;
    for( int z = 0; z < 2; z++ )
        send_zone(&f, 2, z, 2u, 3, 30u);
    for( int z = 0; z < 2; z++ )
        trspk_zone_drop(&f.bake, 0, z, 1u);
    (void)frame(&f, 0u);
    CHECK(f.uploads == buffers + 2, "only the new zones are baked (%d)", f.uploads - buffers);
    trspk_zone_present(&f.bake, 1, 0, 2);
    CHECK(!trspk_bake_world_pending(&f.bake), "kept zones are up: the window is whole at once");
    CHECK(f.last_present.zones == 4u && f.last_present.fresh == 2u, "4 zones, 2 sent for it (%u %u)",
        f.last_present.zones, f.last_present.fresh);
    CHECK(trspk_zone_find(table, element_of(1, 0, 1), 0, 0) >= 0, "the kept zone's hide is cleared by the present");
    CHECK(trspk_zone_find(table, element_of(2, 1, 2), 0, 0) >= 0, "a new zone is drawn");
    {
        int ox;
        int oz;
        int const r = trspk_zone_find(table, element_of(1, 1, 0), 0, 0);
        trspk_zone_origin(table, trspk_zone_record(table, r)->zone, &ox, &oz);
        CHECK(ox == 0 && oz == 1024, "a kept zone moves with the base: no vertex rewritten (%d, %d)", ox, oz);
    }
    CHECK(frame(&f, 0u) == 0, "nothing held");
    fake_free(&f);
}

static void
test_newest_wins(void)
{
    struct Fake f;
    printf("TEST: two live zones of one coordinate: the latest begun is drawn, the other stays live\n");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true);
    /* A stage's zone, then a build in place's of the same coordinate (a
     * stage the build did not cancel), presented. */
    send_zone(&f, 7, 7, 1u, 2, 10u);
    trspk_zone_begin(&f.bake, 7, 7, 2u);
    {
        struct ToriDraw_ModelHandle model;
        struct ToriDraw_Position position;
        memset(&model, 0, sizeof(model));
        memset(&position, 0, sizeof(position));
        trspk_zone_add(&f.bake, 7, 7, 900, 0, 0, 30u, model, &position);
    }
    trspk_zone_end(&f.bake, 7, 7);
    trspk_zone_present(&f.bake, 7, 7, 1);
    (void)frame(&f, 0u);
    CHECK(trspk_zone_find(f.bake.zones, 900, 0, 0) >= 0, "the latest zone is drawn");
    CHECK(trspk_zone_find(f.bake.zones, element_of(7, 7, 0), 0, 0) < 0, "the earlier one is not");
    CHECK(f.last_present.zones == 1u, "one zone in the window (%u)", f.last_present.zones);
    trspk_zone_drop(&f.bake, 7, 7, 1u);
    CHECK(trspk_zone_find(f.bake.zones, 900, 0, 0) >= 0, "dropping the other leaves the drawn one");
    fake_free(&f);
}

static void
test_stage_survives_in_place(void)
{
    struct Fake f;
    printf("TEST: a build in place's present leaves a stage's zones pending; prepared waits a frame after sent\n");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true);
    stage_open(&f, false);
    send_zone(&f, 30, 30, 1u, 2, 10u); /* the stage's, outside the window below */
    send_zone(&f, 5, 5, 2u, 2, 10u);
    trspk_zone_present(&f.bake, 5, 5, 1);
    CHECK(f.bake.zones->zones[0].pending, "the stage's zone is still pending after another window's present");
    CHECK(!f.bake.zones->zones[1].pending, "the presented one is not");
    (void)frame(&f, 0u);
    while( !ToriDraw_SceneStageStep(f.scene, 1000) )
    {
    }
    (void)frame(&f, 0u);
    CHECK(!ToriDraw_SceneStagePrepared(f.scene), "not on the frame step the scene says sent");
    (void)frame(&f, 0u);
    CHECK(ToriDraw_SceneStagePrepared(f.scene), "on the next");
    CHECK(trspk_zone_element_elsewhere(f.bake.zones, element_of(30, 30, 0), 1u) == false ||
              trspk_zone_element_elsewhere(f.bake.zones, element_of(30, 30, 0), 0u) == false,
        "an element of one zone only is nowhere else");
    stage_close(&f);
    fake_free(&f);
}

static void
test_low_memory(void)
{
    struct Fake f;
    printf("TEST: a lane that does not prebake says prepared once sent, and bakes after the present\n");
    fake_init(&f, false);
    trspk_bake_host_frame_begin(true);
    stage_open(&f, true);
    send_window(&f, 0, 0, 2, 1u, 3, 30u);
    (void)frame(&f, 0u);
    (void)frame(&f, 0u);
    CHECK(f.uploads == 0, "nothing baked before the present");
    CHECK(ToriDraw_SceneStagePrepared(f.scene), "prepared: the swap does not wait");
    trspk_zone_present(&f.bake, 0, 0, 2);
    CHECK(trspk_bake_world_pending(&f.bake), "the replace path");
    (void)frame(&f, 0u);
    CHECK(!trspk_bake_world_pending(&f.bake), "baked after the present");
    stage_close(&f);
    fake_free(&f);
}

/* The world in use the job's stage check reads is in the unit of its
 * estimate (records x the bytes a record filled): the zones' filled bytes,
 * not their buffers' size classes. */
static void
test_stage_gpu_filled(void)
{
    struct Fake f;
    uint64_t in_use = 0u;
    uint64_t cap = 0u;
    uint64_t filled = 0u;
    uint64_t classes = 0u;
    printf("TEST: the stage check's world in use is the zones' filled bytes, as its estimate counts\n");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true);
    send_window(&f, 0, 0, 2, 1u, 3, 30u);
    trspk_zone_present(&f.bake, 0, 0, 2);
    (void)frame(&f, 0u);
    CHECK(trspk_zone_window_whole(f.bake.zones), "the window is up");
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
    {
        filled += (uint64_t)f.bake.zones->zones[z].used_vertices * 16u;
        classes += (uint64_t)f.bake.zones->zones[z].buffer_vertices * 16u;
    }
    ToriDraw_SceneStageGpu(f.scene, &in_use, &cap);
    CHECK(filled == 4u * 3u * 90u * 16u, "four zones of three 90-vertex records");
    CHECK(classes > filled, "the buffers are a size class each, larger");
    CHECK(in_use == filled, "in use: the filled bytes");
    CHECK(ToriDraw_SceneStageRecordBytes(f.scene) == 90u * 16u, "a record's bytes: what it filled");
    fake_free(&f);
}

static void
test_gpu_reset(void)
{
    struct Fake f;
    printf("TEST: a GPU loss bakes every zone again from its records, behind the replace path\n");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true);
    send_window(&f, 0, 0, 2, 1u, 3, 30u);
    trspk_zone_present(&f.bake, 0, 0, 2);
    (void)frame(&f, 0u);
    CHECK(f.uploads == 4, "four zones up");
    trspk_bake_gpu_reset(&f.bake);
    CHECK(zones_in(&f, TRSPK_ZONE_QUEUED) == 4, "every zone queued again");
    CHECK(trspk_bake_world_pending(&f.bake), "the replace path");
    CHECK(f.buffers_deleted == 0, "lost buffers are forgotten, not deleted");
    (void)frame(&f, 0u);
    CHECK(f.uploads == 8 && !trspk_bake_world_pending(&f.bake), "up again");
    /* A refused buffer: the zone waits, and is baked again later. */
    trspk_bake_gpu_reset(&f.bake);
    f.refuse_buffers = true;
    (void)frame(&f, 0u);
    CHECK(zones_in(&f, TRSPK_ZONE_QUEUED) == 4 && trspk_bake_world_pending(&f.bake), "refused: still queued");
    f.refuse_buffers = false;
    (void)frame(&f, 0u);
    CHECK(zones_in(&f, TRSPK_ZONE_UPLOADED) == 4 && !trspk_bake_world_pending(&f.bake), "and up when it can");
    /* A scene reset drops everything. */
    trspk_zone_drop_all(&f.bake);
    CHECK(zones_in(&f, TRSPK_ZONE_FREE) == (int)TRSPK_ZONE_CAP && f.bake.zones->live_records == 0u, "all gone");
    fake_free(&f);
}

/* Two frame-locked runs of the same work hold, bake and upload the same
 * zones on the same frames. */
static void
run_plan(
    struct Fake* f)
{
    fake_init(f, true);
    trspk_bake_host_frame_begin(true);
    send_window(f, 3, 3, 5, 1u, 30, 400u);
    trspk_zone_present(&f->bake, 3, 3, 5);
    for( int i = 0; i < 6; i++ )
    {
        (void)frame(f, 0u);
        fake_log(f, 'f', i);
    }
    stage_open(f, true);
    send_window(f, 4, 3, 5, 2u, 30, 400u);
    for( int i = 0; i < 6; i++ )
    {
        f->now += 999u * (uint64_t)i; /* the wall clock differs; the plan may not */
        (void)frame(f, 0u);
        fake_log(f, 'f', i);
    }
}

static void
test_determinism(void)
{
    static struct Fake a;
    static struct Fake b;
    printf("TEST: frame locked, two runs bake and upload the same zones on the same frames\n");
    run_plan(&a);
    run_plan(&b);
    CHECK(a.log_count == b.log_count && memcmp(a.log, b.log, (size_t)a.log_count * sizeof(a.log[0])) == 0,
        "the same plan (%d vs %d entries)", a.log_count, b.log_count);
    stage_close(&a);
    stage_close(&b);
    fake_free(&a);
    fake_free(&b);
}

/* ---- the scene's side: what the scene sends, fed to the module ------------ */

#include "toridraw_model.h"

/* What the scene sent since the last feed, counted, and given to the module
 * as a lane would (es3_zone_* in the WebGL2 core). */
struct Feed
{
    int zone_begins;
    int zone_ends;
    int zone_drops;
    int presents;
    int adds;
    int model_loads;
    int model_unloads;
    int world_clears;
    int first_x;
    int first_z;
    int present_x;
    int present_z;
    int present_size;
};

static void
feed(
    struct Fake* f,
    struct Feed* out)
{
    struct ToriDraw_EventQueue* queue = ToriDraw_SceneEvents(f->scene);
    memset(out, 0, sizeof(*out));
    out->first_x = INT32_MIN;
    for( int i = 0; i < queue->count; i++ )
    {
        struct ToriDraw_Event const* ev = &queue->events[i];
        switch( ev->kind )
        {
        case TORIDRAW_EVENT_ZONE_BEGIN:
            if( out->first_x == INT32_MIN )
            {
                out->first_x = ev->zone.x;
                out->first_z = ev->zone.z;
            }
            out->zone_begins++;
            trspk_zone_begin(&f->bake, ev->zone.x, ev->zone.z, ev->zone.key);
            break;
        case TORIDRAW_EVENT_ZONE_END:
            out->zone_ends++;
            trspk_zone_end(&f->bake, ev->zone.x, ev->zone.z);
            break;
        case TORIDRAW_EVENT_ZONE_DROP:
            out->zone_drops++;
            trspk_zone_drop(&f->bake, ev->zone.x, ev->zone.z, ev->zone.key);
            break;
        case TORIDRAW_EVENT_WORLD_PRESENT:
            out->presents++;
            out->present_x = ev->zone.x;
            out->present_z = ev->zone.z;
            out->present_size = ev->zone.size;
            trspk_zone_present(&f->bake, ev->zone.x, ev->zone.z, ev->zone.size);
            break;
        case TORIDRAW_EVENT_ZONE_MODEL_ADD:
        {
            struct ToriDraw_SceneElement* element = ToriDraw_SceneElementGet(f->scene, ev->element_id);
            struct ToriDraw_Position position;
            if( !element )
                break;
            /* As torirs_frame.c translates it: less the zone's origin. */
            position = element->world_position;
            position.x -= ev->zone.origin_x;
            position.z -= ev->zone.origin_z;
            out->adds++;
            trspk_zone_add(&f->bake, ev->zone.x, ev->zone.z, ev->element_id, 0, 0,
                (uint32_t)ToriDraw_ModelRead(element->model)->face_count * 3u, element->model, &position);
            break;
        }
        case TORIDRAW_EVENT_MODEL_LOAD:
            /* A lane's retained bake detaches the element from the world. */
            out->model_loads++;
            trspk_zone_hide(&f->bake, ev->element_id);
            break;
        case TORIDRAW_EVENT_MODEL_UNLOAD:
            out->model_unloads++;
            trspk_zone_hide(&f->bake, ev->element_id);
            break;
        case TORIDRAW_EVENT_SCENE_RESET:
            trspk_zone_drop_all(&f->bake);
            break;
        case TORIDRAW_EVENT_WORLD_CLEAR:
            out->world_clears++;
            break;
        default:
            break;
        }
    }
    ToriDraw_SceneFrameEnd(f->scene);
}

/* An element of `pool` at scene position (x, z), a two-face model. */
static int
scene_element(
    struct Fake* f,
    int pool,
    int x,
    int z)
{
    struct ToriDraw_ModelHandle handle;
    int const id = ToriDraw_SceneElementAddPool(f->scene, pool);
    assert(id >= 0);
    memset(&handle, 0, sizeof(handle));
    handle.kind = TORIDRAWMK_MODEL;
    handle.u.model.model = ToriDraw_ModelNew(3, 2, 0);
    ToriDraw_SceneElementSetModel(f->scene, id, handle);
    ToriDraw_SceneElementSetPosition(f->scene, id, x, -200, z, 0);
    return id;
}

/* The element's record is drawn at its scene position: the zone's origin
 * less the window's base, plus the record's zone-local position. */
static bool
drawn_at(
    struct Fake* f,
    int id)
{
    struct ToriDraw_SceneElement const* element = ToriDraw_SceneElementGet(f->scene, id);
    int const r = trspk_zone_find(f->bake.zones, id, 0, 0);
    struct TRSPK_ZoneRecord const* record;
    int ox;
    int oz;
    if( r < 0 || !element )
        return false;
    record = trspk_zone_record(f->bake.zones, r);
    trspk_zone_origin(f->bake.zones, record->zone, &ox, &oz);
    return ox + record->position.x == element->world_position.x &&
           oz + record->position.z == element->world_position.z &&
           record->position.y == element->world_position.y;
}

static void
test_scene_in_place(void)
{
    struct Fake f;
    struct Feed fed;
    int ids[300];
    int n = 0;
    printf("TEST: scene, in place -- the window's zones, nearest the centre first, then the present\n");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true);
    ToriDraw_SceneSetZoneWindow(f.scene, TORIDRAW_SCENE_POOL_STATIC, 3200, 3304, 104);
    ToriDraw_SceneWorldBegin(f.scene);
    for( int x = 64; x < 104 * 128; x += 128 * 7 )
        for( int z = 64; z < 104 * 128; z += 128 * 9 )
        {
            assert(n < 300);
            ids[n++] = scene_element(&f, TORIDRAW_SCENE_POOL_STATIC, x, z);
        }
    /* An element just west of the window: clamped into its first zone. */
    ids[n++] = scene_element(&f, TORIDRAW_SCENE_POOL_STATIC, -40, 500);
    ToriDraw_SceneWorldEnd(f.scene);
    CHECK(ToriDraw_SceneWorldPending(f.scene), "a build in place blanks the world until the renderer has it");
    feed(&f, &fed);
    CHECK(fed.zone_begins == 169 && fed.zone_ends == 169, "13 x 13 zones (%d)", fed.zone_begins);
    CHECK(fed.adds == n, "every element once (%d of %d)", fed.adds, n);
    CHECK(fed.first_x == 400 + 6 && fed.first_z == 413 + 6, "the centre zone first (%d, %d)", fed.first_x,
        fed.first_z);
    CHECK(fed.presents == 1 && fed.present_x == 400 && fed.present_z == 413 && fed.present_size == 13,
        "then WORLD_PRESENT of the window (%d %d %d)", fed.present_x, fed.present_z, fed.present_size);
    for( int i = 0; i < 20 && trspk_bake_world_pending(&f.bake); i++ )
        (void)frame(&f, 0u);
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "whole: drawn");
    for( int i = 0; i < n; i++ )
        CHECK(drawn_at(&f, ids[i]), "element %d is drawn where the scene has it", ids[i]);
    /* A renderer switch: the next renderer is sent the window again. */
    ToriDraw_SceneStageForget(f.scene);
    trspk_zone_drop_all(&f.bake); /* the old renderer's table went with it */
    ToriDraw_SceneSetStageSupported(f.scene, true);
    ToriDraw_SceneReemitRendererLoads(f.scene);
    feed(&f, &fed);
    CHECK(fed.zone_begins == 169 && fed.adds == n && fed.presents == 1 && fed.zone_drops == 0,
        "a replay sends the window as zones (%d %d %d %d)", fed.zone_begins, fed.adds, fed.presents, fed.zone_drops);
    for( int i = 0; i < 20 && trspk_bake_world_pending(&f.bake); i++ )
        (void)frame(&f, 0u);
    for( int i = 0; i < n; i++ )
        CHECK(drawn_at(&f, ids[i]), "replayed element %d is drawn where the scene has it", ids[i]);
    trspk_bake_host_frame_begin(false);
    fake_free(&f);
}

static void
test_scene_staged(void)
{
    struct Fake f;
    struct Feed fed;
    int live[20];
    int staged[40];
    int changed;
    int steps = 0;
    printf("TEST: scene, staged -- zones a step, prepared, the swap's drops and present; a change hides\n");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true);
    /* The drawn scene, in place. */
    ToriDraw_SceneSetZoneWindow(f.scene, TORIDRAW_SCENE_POOL_STATIC, 3200, 3200, 104);
    ToriDraw_SceneWorldBegin(f.scene);
    for( int i = 0; i < 20; i++ )
        live[i] = scene_element(&f, TORIDRAW_SCENE_POOL_STATIC, 64 + 600 * i, 64 + 500 * i);
    ToriDraw_SceneWorldEnd(f.scene);
    feed(&f, &fed);
    while( trspk_bake_world_pending(&f.bake) )
        (void)frame(&f, 0u);
    /* The next scene, one zone east, built in the deferred pool. */
    ToriDraw_SceneSetDeferredPool(f.scene, FAKE_STAGE_POOL);
    for( int i = 0; i < 40; i++ )
        staged[i] = scene_element(&f, FAKE_STAGE_POOL, 64 + 300 * i, 64 + 250 * i);
    ToriDraw_SceneSetZoneWindow(f.scene, FAKE_STAGE_POOL, 3208, 3200, 104);
    ToriDraw_SceneStageBegin(f.scene, FAKE_STAGE_POOL);
    while( !ToriDraw_SceneStageStep(f.scene, 8) )
    {
        steps++;
        feed(&f, &fed);
        (void)frame(&f, 0u);
        CHECK(!ToriDraw_SceneStagePrepared(f.scene), "not prepared before every zone is sent");
    }
    CHECK(steps > 1, "sent over several steps (%d)", steps);
    feed(&f, &fed);
    (void)frame(&f, 0u);
    (void)frame(&f, 0u);
    CHECK(ToriDraw_SceneStagePrepared(f.scene), "sent and every zone up: prepared");
    CHECK(trspk_zone_find(f.bake.zones, staged[3], 0, 0) < 0, "the next scene is not drawn before the present");
    CHECK(drawn_at(&f, live[3]), "the drawn scene still is");
    /* Changed after its zone went: hidden at once. */
    changed = staged[5];
    {
        struct ToriDraw_ModelHandle model;
        memset(&model, 0, sizeof(model));
        model.kind = TORIDRAWMK_MODEL;
        model.u.model.model = ToriDraw_ModelNew(3, 4, 0);
        ToriDraw_SceneElementSetModel(f.scene, changed, model);
    }
    /* Moved, then given a new model: hidden too (a move alone does not
     * forget that its zone has its record). */
    ToriDraw_SceneElementSetPosition(f.scene, staged[6], 64 + 300 * 6, -100, 64 + 250 * 6, 0);
    {
        struct ToriDraw_ModelHandle model;
        memset(&model, 0, sizeof(model));
        model.kind = TORIDRAWMK_MODEL;
        model.u.model.model = ToriDraw_ModelNew(3, 4, 0);
        ToriDraw_SceneElementSetModel(f.scene, staged[6], model);
    }
    feed(&f, &fed);
    CHECK(fed.model_unloads == 2, "a stage element changed after its zone is hidden (%d)", fed.model_unloads);
    /* The swap, as WorldBuilder_HotSwap does it. */
    ToriDraw_SceneClearPoolDeferFree(f.scene, TORIDRAW_SCENE_POOL_STATIC);
    ToriDraw_SceneSetZoneWindow(f.scene, TORIDRAW_SCENE_POOL_STATIC, 3208, 3200, 104);
    ToriDraw_SceneAdoptPool(f.scene, FAKE_STAGE_POOL, TORIDRAW_SCENE_POOL_STATIC);
    ToriDraw_SceneSetDeferredPool(f.scene, -1);
    feed(&f, &fed);
    CHECK(fed.zone_drops == 169, "the drawn window's zones dropped (%d)", fed.zone_drops);
    CHECK(fed.zone_begins == 0, "nothing left to send");
    CHECK(fed.model_loads == 2, "the changed elements go the per-element way (%d)", fed.model_loads);
    CHECK(fed.presents == 1 && fed.present_x == 401 && fed.present_z == 400, "the new window presented");
    CHECK(!trspk_bake_world_pending(&f.bake), "prepared: swapped in whole");
    for( int i = 0; i < 40; i++ )
        if( staged[i] != changed && i != 6 )
            CHECK(drawn_at(&f, staged[i]), "adopted element %d drawn where the scene has it", staged[i]);
    CHECK(trspk_zone_find(f.bake.zones, changed, 0, 0) < 0, "the changed element is not drawn from its zone");
    CHECK(frame(&f, 0u) == 0, "nothing held");
    /* A stage cancelled: its zones go. */
    ToriDraw_SceneSetDeferredPool(f.scene, FAKE_STAGE_POOL);
    for( int i = 0; i < 10; i++ )
        (void)scene_element(&f, FAKE_STAGE_POOL, 64 + 900 * i, 64);
    ToriDraw_SceneSetZoneWindow(f.scene, FAKE_STAGE_POOL, 3216, 3200, 104);
    ToriDraw_SceneStageBegin(f.scene, FAKE_STAGE_POOL);
    (void)ToriDraw_SceneStageStep(f.scene, 4);
    feed(&f, &fed);
    {
        int const sent = fed.zone_begins;
        ToriDraw_SceneClearPool(f.scene, FAKE_STAGE_POOL);
        ToriDraw_SceneSetDeferredPool(f.scene, -1);
        feed(&f, &fed);
        CHECK(sent > 0 && fed.zone_drops == sent, "a cancelled stage's zones are dropped (%d of %d)", fed.zone_drops,
            sent);
    }
    CHECK(!trspk_bake_world_pending(&f.bake), "the drawn window is untouched");
    trspk_bake_host_frame_begin(false);
    fake_free(&f);
}

/* A renderer started before any world was built (the login screen, a switch
 * there): there is no window, so no zone is sent, nothing is presented, and
 * the frame is not blanked for a window that is not coming. */
static void
test_scene_replay_before_any_world(void)
{
    struct Fake f;
    struct Feed fed;
    printf("TEST: scene, a renderer's replay before any world was built sends no zone\n");
    fake_init(&f, true);
    (void)scene_element(&f, TORIDRAW_SCENE_POOL_DYNAMIC, 64, 64);
    feed(&f, &fed);
    ToriDraw_SceneStageForget(f.scene);
    ToriDraw_SceneSetStageSupported(f.scene, true);
    ToriDraw_SceneReemitRendererLoads(f.scene);
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "no window: the frame is not blanked");
    feed(&f, &fed);
    CHECK(fed.zone_begins == 0 && fed.presents == 0, "no zone, no present (%d %d)", fed.zone_begins, fed.presents);
    CHECK(fed.model_loads == 1, "the dynamic element is loaded per element (%d)", fed.model_loads);
    fake_free(&f);
}

/* No renderer reads the scene (Soft3D): nothing of the static world is
 * planned or queued; a retained renderer switched to later is sent it whole. */
static void
test_scene_no_renderer(void)
{
    struct Fake f;
    struct Feed fed;
    int id;
    printf("TEST: scene, Soft3D -- no zone planned or queued; a later retained renderer is sent the window\n");
    fake_init(&f, true);
    ToriDraw_SceneStageForget(f.scene); /* Soft3D says no stage */
    ToriDraw_SceneSetRendererResources(f.scene, false);
    ToriDraw_SceneSetZoneWindow(f.scene, TORIDRAW_SCENE_POOL_STATIC, 3200, 3200, 104);
    ToriDraw_SceneWorldBegin(f.scene);
    id = scene_element(&f, TORIDRAW_SCENE_POOL_STATIC, 1000, 1000);
    ToriDraw_SceneWorldEnd(f.scene);
    CHECK(!ToriDraw_SceneWorldPending(f.scene), "nothing blanked for a renderer that does not stage");
    CHECK(f.scene->zones_sent_count == 0, "no zone recorded as sent (%d)", f.scene->zones_sent_count);
    CHECK(!ToriDraw_SceneElementGet(f.scene, id)->pending_zone_add, "nothing left pending");
    feed(&f, &fed);
    CHECK(fed.zone_begins == 0 && fed.adds == 0 && fed.presents == 0, "no zone event queued (%d %d %d)", fed.zone_begins,
        fed.adds, fed.presents);
    ToriDraw_SceneSetRendererResources(f.scene, true);
    ToriDraw_SceneSetStageSupported(f.scene, true);
    ToriDraw_SceneReemitRendererLoads(f.scene);
    feed(&f, &fed);
    CHECK(fed.zone_begins == 169 && fed.adds == 1 && fed.presents == 1, "the retained renderer is sent the window");
    trspk_bake_host_frame_begin(true);
    for( int i = 0; i < 10 && trspk_bake_world_pending(&f.bake); i++ )
        (void)frame(&f, 0u);
    trspk_bake_host_frame_begin(false);
    CHECK(drawn_at(&f, id), "and draws it where the scene has it");
    fake_free(&f);
}

/* The event queue full of other events: the static world's are still queued
 * (a renderer that missed a ZONE_BEGIN would be told to drop a zone it never
 * had); the others past the cap are dropped as ever. */
static void
test_scene_world_events_past_the_cap(void)
{
    struct Fake f;
    struct Feed fed;
    int id;
    int loads = 0;
    printf("TEST: scene, the queue at its cap -- the static world's events are still queued\n");
    fake_init(&f, true);
    id = ToriDraw_SceneElementAddPool(f.scene, TORIDRAW_SCENE_POOL_DYNAMIC);
    while( ToriDraw_SceneEvents(f.scene)->count < TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE )
    {
        struct ToriDraw_ModelHandle handle;
        memset(&handle, 0, sizeof(handle));
        handle.kind = TORIDRAWMK_MODEL;
        handle.u.model.model = ToriDraw_ModelNew(3, 1, 0);
        ToriDraw_SceneElementSetModel(f.scene, id, handle);
        loads++;
    }
    {
        struct ToriDraw_ModelHandle handle;
        memset(&handle, 0, sizeof(handle));
        handle.kind = TORIDRAWMK_MODEL;
        handle.u.model.model = ToriDraw_ModelNew(3, 1, 0);
        ToriDraw_SceneElementSetModel(f.scene, id, handle);
    }
    CHECK(ToriDraw_SceneEvents(f.scene)->count == TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE, "a load past the cap is dropped");
    ToriDraw_SceneSetZoneWindow(f.scene, TORIDRAW_SCENE_POOL_STATIC, 3200, 3200, 104);
    ToriDraw_SceneWorldBegin(f.scene);
    (void)scene_element(&f, TORIDRAW_SCENE_POOL_STATIC, 2000, 3000);
    ToriDraw_SceneWorldEnd(f.scene);
    CHECK(ToriDraw_SceneEvents(f.scene)->count == TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE + 169 * 2 + 1 + 1,
        "every zone's BEGIN and END, the add and the present queued past the cap (%d)",
        ToriDraw_SceneEvents(f.scene)->count - TORIDRAW_SCENE_EVENT_QUEUE_MAX_SIZE);
    feed(&f, &fed);
    CHECK(fed.zone_begins == 169 && fed.zone_ends == 169 && fed.adds == 1 && fed.presents == 1,
        "and reach the renderer whole (%d %d %d %d)", fed.zone_begins, fed.zone_ends, fed.adds, fed.presents);
    (void)loads;
    fake_free(&f);
}

/* The largest window a scene sends (TORIDRAW_ZONE_WINDOW_MAX_SIDE: 64 zones,
 * a 512-tile editor or offline load) in place, and a staged 13 x 13 beside
 * it: the table holds both (TRSPK_ZONE_CAP), the present picks the window's
 * cells, and its loops run to the highest slot in use. */
static void
test_largest_window(void)
{
    struct Fake f;
    int const side = TORIDRAW_ZONE_WINDOW_MAX_SIDE;
    printf("TEST: the largest window (%d x %d zones) in place and a stage beside it fit the table\n", side, side);
    CHECK((uint32_t)(side * side + 13 * 13) <= TRSPK_ZONE_CAP, "the cap holds the largest window and a stage");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true);
    send_window(&f, 1000, 1000, side, 1u, 1, 10u);
    trspk_zone_present(&f.bake, 1000, 1000, side);
    CHECK(f.last_present.zones == (uint32_t)(side * side), "every cell presented (%u)", f.last_present.zones);
    CHECK(f.bake.zones->high == (uint32_t)(side * side), "the loops' bound is the slots in use (%u)", f.bake.zones->high);
    for( int i = 0; i < 100 && trspk_bake_world_pending(&f.bake); i++ )
        (void)frame(&f, 0u);
    CHECK(!trspk_bake_world_pending(&f.bake), "whole");
    stage_open(&f, false);
    send_window(&f, 2000, 2000, 13, 2u, 1, 10u);
    CHECK(f.bake.zones->high == (uint32_t)(side * side + 169), "the stage beside it (%u)", f.bake.zones->high);
    drop_window(&f, 1000, 1000, side, 1u);
    trspk_zone_present(&f.bake, 2000, 2000, 13);
    CHECK(f.last_present.zones == 169u, "the stage's window presented (%u)", f.last_present.zones);
    CHECK(f.bake.zones->high <= (uint32_t)(side * side + 169), "dropped slots below the stage's stay free");
    stage_close(&f);
    trspk_bake_host_frame_begin(false);
    fake_free(&f);
}

/* THE BUFFERS over a session of staged rebuilds of uneven zones: the free
 * list never holds more than one presented window's buffers once a window
 * is whole, and a rebuild holds little beyond the drawn window and the next
 * one (a miss pays for its new buffer out of the free list). */
static void
test_buffers_bounded(void)
{
    struct Fake f;
    uint32_t seed = 12345u;
    uint64_t worst_ratio_pct = 0u;
    printf("TEST: zone buffers over 12 staged rebuilds: the free list within a window, the peak near two windows\n");
    fake_init(&f, true);
    trspk_bake_host_frame_begin(true);
    for( int rebuild = 0; rebuild < 12; rebuild++ )
    {
        int const bx = rebuild * 3;
        uint64_t drawn = 0u;
        uint64_t pending = 0u;
        uint64_t high_before;
        if( rebuild > 0 )
            stage_open(&f, false);
        /* The next window: zones of 1 to 40 records of 50 to 600 faces. */
        for( int z = 0; z < 13; z++ )
            for( int x = 0; x < 13; x++ )
            {
                seed = seed * 1103515245u + 12345u;
                send_zone(&f, bx + x, z, (uint64_t)rebuild + 1u, 1 + (int)((seed >> 16) % 40u),
                    50u + (seed >> 8) % 550u);
            }
        high_before = f.bake.zones->buffer_vertices_high;
        f.bake.zones->buffer_vertices_high = f.bake.zones->buffer_vertices;
        for( int i = 0; i < 200 && !trspk_zone_pending_uploaded(f.bake.zones); i++ )
            (void)frame(&f, 0u);
        for( uint32_t zz = 0u; zz < f.bake.zones->high; zz++ )
        {
            struct TRSPK_Zone const* zone = &f.bake.zones->zones[zz];
            if( zone->presented )
                drawn += zone->buffer_vertices;
            else if( zone->pending )
                pending += zone->buffer_vertices;
        }
        if( rebuild > 0 )
        {
            uint64_t const ratio_pct = f.bake.zones->buffer_vertices_high * 100u / (drawn + pending);
            if( ratio_pct > worst_ratio_pct )
                worst_ratio_pct = ratio_pct;
            CHECK(f.bake.zones->buffer_vertices_high <= drawn + pending + drawn / 4u,
                "rebuild %d: peak %llu vertices over the drawn %llu and the next %llu", rebuild,
                (unsigned long long)f.bake.zones->buffer_vertices_high, (unsigned long long)drawn,
                (unsigned long long)pending);
            drop_window(&f, bx - 3, 0, 13, (uint64_t)rebuild);
            stage_close(&f);
        }
        trspk_zone_present(&f.bake, bx, 0, 13);
        for( int i = 0; i < 50 && trspk_bake_world_pending(&f.bake); i++ )
            (void)frame(&f, 0u);
        for( int i = 0; i < 2 * (int)TRSPK_BAKE_FRAMES_IN_FLIGHT; i++ )
            (void)frame(&f, 0u);
        CHECK(f.bake.zones->free_vertices <= f.bake.zones->free_vertices_cap,
            "rebuild %d: the free list holds %llu vertices, past one window's %llu", rebuild,
            (unsigned long long)f.bake.zones->free_vertices, (unsigned long long)f.bake.zones->free_vertices_cap);
        if( high_before > f.bake.zones->buffer_vertices_high )
            f.bake.zones->buffer_vertices_high = high_before;
    }
    printf("   peak %llu MB of buffers at 16 B, %u made, %u reused, %u deleted; worst peak %llu%% of the two windows\n",
        (unsigned long long)(f.bake.zones->buffer_vertices_high * 16u >> 20), f.bake.zones->buffers_made,
        f.bake.zones->buffers_reused, f.bake.zones->buffers_deleted, (unsigned long long)worst_ratio_pct);
    CHECK(f.bake.zones->buffers_reused > 0u, "buffers are reused");
    trspk_bake_host_frame_begin(false);
    fake_free(&f);
}

int
main(void)
{
    test_class_sizes();
    test_table();
    test_budget();
    test_present_partial_not_prepared();
    test_drop_frames_in_flight();
    test_held_record();
    test_kept_zone_and_hides();
    test_newest_wins();
    test_stage_survives_in_place();
    test_low_memory();
    test_stage_gpu_filled();
    test_gpu_reset();
    test_determinism();
    test_scene_in_place();
    test_scene_staged();
    test_scene_replay_before_any_world();
    test_scene_no_renderer();
    test_scene_world_events_past_the_cap();
    test_largest_window();
    test_buffers_bounded();
    if( g_failures )
    {
        printf("trspk_zone_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("trspk_zone_test: all passed\n");
    return 0;
}
