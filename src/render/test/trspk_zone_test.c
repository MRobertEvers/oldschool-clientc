/*
 * The static world's zones (3rd/trspk/core/trspk_zone.h) against a fake back
 * end: a clock the bakes advance, buffers that are only numbered, bakes and
 * uploads that are only counted. No GL.
 *
 *   make -C src test-trspk-zone
 */
#include "core/trspk_bake.h"
#include "core/trspk_host.h"
#include "core/trspk_pose.h"
#include "core/trspk_zone.h"
#include "core/trspk_zone_lane.h"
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

/* The scene's pool a window is made in before it is the drawn one's. */
#define FAKE_NEXT_POOL TORIDRAW_SCENE_POOL_STATIC_VIEW(3)
#define FAKE_BUFFERS 8192
#define LOG_MAX 100000

struct Fake
{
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
    bool refuse_uploads;
    uint64_t bytes;
    bool refuse_buffers;
    int windows_presented;
    int windows_whole;
    struct TRSPK_ZoneWindowStats last_present;
    struct TRSPK_ZoneWindowStats last_whole;
    int dropped_callbacks;
    int poses_moved;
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

/* A buffer is made within the budget; past it only when nothing could go: what
 * is left is bound, asked for again, or read by a frame in flight. */
static void
check_room(
    struct Fake const* f,
    uint32_t vertices)
{
    struct TRSPK_ZoneTable const* table = f->bake.zones;
    if( (table->buffer_vertices + vertices) * f->bake.caps.vertex_bytes <= trspk_zone_budget_bytes(&f->bake) )
        return;
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        CHECK(zone->state == TRSPK_ZONE_FREE || zone->bound || zone->claimed ||
                  (zone->drawn && f->bake.frame_serial - zone->drawn_frame < TRSPK_BAKE_FRAMES_IN_FLIGHT),
            "a buffer over the budget though zone %d,%d could go", zone->zone_x, zone->zone_z);
    }
    for( uint32_t i = 0u; i < table->free_count; i++ )
        CHECK((int32_t)(f->bake.frame_serial - table->free_buffers[i].ready_frame) < 0,
            "a buffer over the budget though one is free");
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
    check_room(f, vertices);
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
    uint32_t part,
    int record,
    struct TRSPK_VBO* vbo,
    struct TRSPK_Triangles* triangles,
    uint32_t vertex_base)
{
    struct Fake* f = (struct Fake*)ctx;
    struct TRSPK_ZoneRecord const* r = trspk_zone_record(f->bake.zones, record);
    uint32_t const zone = r->zone;
    (void)triangles;
    CHECK(r->part == part, "record %d baked for part %u, is part %u's", record, part, r->part);
    CHECK(trspk_zone_part(f->bake.zones, part)->zone == zone, "and that is of its zone");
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
    uint32_t first,
    uint32_t end)
{
    struct Fake* f = (struct Fake*)ctx;
    assert(buffer < FAKE_BUFFERS);
    CHECK(!f->buffer_deleted[buffer], "upload into a deleted buffer %u", buffer);
    CHECK(end <= f->buffer_vertices[buffer], "the zone fits its buffer");
    CHECK(first == 0u && end == vbo->vertex_count && end > 0u, "whole");
    if( f->refuse_uploads )
        return false;
    f->buffer_written[buffer] = f->bake.frame_serial;
    f->bytes += (uint64_t)(end - first) * f->bake.caps.vertex_bytes;
    f->uploads++;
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
fake_poses_moved(void* ctx)
{
    ((struct Fake*)ctx)->poses_moved++;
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

/* The frame's ledger, on the fake's clock: counted when frames are locked. */
#define PERIOD_US 16667u
static struct Ledger g_ledger;

static void
frame_locked(bool locked)
{
    Ledger_SetCounted(&g_ledger, locked);
}

static void
ledger_frame(
    struct Fake* f,
    uint64_t start_us)
{
    g_ledger.now_ud = f;
    g_ledger.holding = trspk_bake_world_pending(&f->bake);
    Ledger_Open(&g_ledger, start_us, PERIOD_US);
    Ledger_Drawn(&g_ledger, start_us + PERIOD_US);
}

static void
bake_step(
    struct Fake* f,
    uint64_t start_us)
{
    ledger_frame(f, start_us);
    trspk_bake_drawn(&f->bake, start_us);
    trspk_bake_step(&f->bake, &g_ledger);
}

static void
fake_init(struct Fake* f)
{
    struct TRSPK_BakeBackend backend;
    struct TRSPK_BakeCaps caps;
    memset(f, 0, sizeof(*f));
    f->now = 1000000u;
    Ledger_Init(&g_ledger, fake_now, f);
    f->sixteenths_us_per_vertex = 16u; /* 1 us a vertex */
    f->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(f->scene);
    ToriDraw_SceneSetRetained(f->scene, true);
    memset(&backend, 0, sizeof(backend));
    backend.ctx = f;
    backend.now_us = fake_now;
    backend.scene = &f->scene;
    backend.buffer_create = fake_buffer_create;
    backend.buffer_delete = fake_buffer_delete;
    backend.zone_bake = fake_zone_bake;
    backend.zone_upload = fake_zone_upload;
    backend.zone_dropped = fake_zone_dropped;
    backend.zone_window = fake_zone_window;
    backend.poses_moved = fake_poses_moved;
    memset(&caps, 0, sizeof(caps));
    caps.vertex_bytes = 16u;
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
    uint32_t tag,
    int records,
    uint32_t faces)
{
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    trspk_zone_begin(&f->bake, x, z, tag);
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
    uint32_t tag,
    int records,
    uint32_t faces)
{
    for( int z = 0; z < size; z++ )
        for( int x = 0; x < size; x++ )
            send_zone(f, bx + x, bz + z, tag, records, faces);
}

/* The same into a window that is presented already, as a stream's come. */
static void
join_window(
    struct Fake* f,
    int bx,
    int bz,
    int size,
    uint32_t tag,
    int records,
    uint32_t faces)
{
    for( int z = 0; z < size; z++ )
        for( int x = 0; x < size; x++ )
        {
            send_zone(f, bx + x, bz + z, tag, records, faces);
            trspk_zone_join_window(&f->bake, bx + x, bz + z, tag);
        }
}

/* Frames until nothing waits for its bake. */
static int
frame(
    struct Fake* f,
    uint64_t work_us);

static void
until_up(struct Fake* f)
{
    for( int i = 0; i < 400 && f->bake.zones->queue_count > 0u; i++ )
        (void)frame(f, 0u);
}

static void
drop_window(
    struct Fake* f,
    int bx,
    int bz,
    int size,
    uint32_t tag)
{
    for( int z = 0; z < size; z++ )
        for( int x = 0; x < size; x++ )
            trspk_zone_drop(&f->bake, bx + x, bz + z, tag);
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
    bake_step(f, start);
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

static struct TRSPK_Zone const*
joined_zone(
    struct TRSPK_ZoneTable const* table,
    int x,
    int z,
    uint32_t tag)
{
    for( uint32_t i = 0u; i < table->high; i++ )
        if( table->zones[i].state != TRSPK_ZONE_FREE && table->zones[i].zone_x == x &&
            table->zones[i].zone_z == z && table->zones[i].tag == tag )
            return &table->zones[i];
    assert(0 && "the zone is there");
    return NULL;
}

/* The buffer of part `i` of a zone, 0 none. */
static uint32_t
buffer_of(
    struct Fake const* f,
    struct TRSPK_Zone const* zone,
    uint32_t i)
{
    return i < zone->part_count ? trspk_zone_part(f->bake.zones, zone->parts[i])->buffer : 0u;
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
    fake_init(&f);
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
    printf("TEST: the queue under the budget -- arrival order, locked the last zone runs over, one zone always\n");
    fake_init(&f);
    frame_locked(true); /* frame locked: a vertex count */
    /* 16 zones of 20 x 300 faces: 18,000 vertices each, 288,000 in all. */
    send_window(&f, 10, 10, 4, 1u, 20, 300u);
    trspk_zone_present(&f.bake, 10, 10, 4);
    CHECK(trspk_bake_world_pending(&f.bake), "presented before it is up: the replace path");
    CHECK(ToriDraw_SceneWorldPending(f.scene), "the scene shows the loading box");
    held = frame(&f, 0u);
    CHECK(held == 16 * 20, "every record held on the replace path (%d)", held);
    /* In-place locked budget: 4 pages = 262,144 vertices: 14 zones fit, the
     * 15th starts with 10,144 left and runs over (frame locked, the last zone
     * a frame takes runs over, as the record path's last record did); the
     * 16th waits. */
    CHECK(zones_in(&f, TRSPK_ZONE_UPLOADED) == 15, "fifteen zones baked under the in-place count (%d)",
        zones_in(&f, TRSPK_ZONE_UPLOADED));
    CHECK(f.uploads == 15 * 3, "each zone three parts of 9, 9 and 2 records (%d)", f.uploads);
    {
        /* Arrival order: the queue still holds the last one sent. */
        struct TRSPK_Zone const* a = &f.bake.zones->zones[f.bake.zones->queue[0]];
        CHECK(f.bake.zones->queue_count == 1u && a->zone_x == 13 && a->zone_z == 13, "the queue is in arrival order");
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
    CHECK(f.bake.zones->scratch->vertex_count == 1800u, "one part's scratch, reused (%u)",
        f.bake.zones->scratch->vertex_count);
    frame_locked(false);

    /* The clock: a zone over the slice is baked a part a frame (THE CHUNKED
     * BAKE). 1 us a vertex, 18 ms a zone, against a slice. */
    drop_window(&f, 10, 10, 4, 1u);
    (void)frame(&f, 0u);
    (void)frame(&f, 0u);
    send_window(&f, 20, 20, 2, 2u, 20, 300u);
    trspk_zone_present(&f.bake, 20, 20, 2);
    {
        int frames = 1;
        uint64_t const t0 = f.now;
        (void)frame(&f, 0u);
        CHECK(zones_in(&f, TRSPK_ZONE_UPLOADED) == 0,
            "a zone over the slice is not baked whole in one frame (%d)", zones_in(&f, TRSPK_ZONE_UPLOADED));
        CHECK(f.bake.zones->baking != TRSPK_ZONE_CAP && f.bake.zones->baking_next > 0u &&
                  f.bake.zones->baking_next < 20u,
            "it is under way, a part baked (%u of 20 records)", f.bake.zones->baking_next);
        CHECK(f.now - t0 <= PERIOD_US,
            "the frame's bake kept to its frame (%llu us)",
            (unsigned long long)(f.now - t0));
        while( zones_in(&f, TRSPK_ZONE_UPLOADED) == 0 && frames < 20 )
        {
            (void)frame(&f, 0u);
            frames++;
        }
        CHECK(frames > 1 && zones_in(&f, TRSPK_ZONE_UPLOADED) >= 1, "baked over %d frames", frames);
        CHECK(f.bake.zones->zones_chunked >= 1u, "counted as chunked (%u)", f.bake.zones->zones_chunked);
    }
    f.sixteenths_us_per_vertex = 1u; /* now 1.1 ms a zone */
    (void)frame(&f, 0u);
    (void)frame(&f, 0u);
    CHECK(zones_in(&f, TRSPK_ZONE_UPLOADED) >= 3, "cheaper zones, several a frame");
    fake_free(&f);
}

/* A zone of 4 MB on a frame that may send 1 MB: its parts go up over several
 * frames, it is held until the last, and one given up part way (dropped, a
 * refused part, a lost GPU) leaves no buffer behind. */
static void
test_a_zone_goes_up_in_parts(void)
{
    struct Fake f;
    struct TRSPK_Zone const* zone;
    int frames = 0;
    int parts;
    printf("TEST: a zone is sent in parts, a buffer each, and drawn once all of them are up\n");
    fake_init(&f);
    frame_locked(false);
    f.sixteenths_us_per_vertex = 0u; /* the bake costs nothing: the bytes are what limits it */
    g_ledger.gpu_bytes_per_ms = 1024u * 1024u * 1000u / PERIOD_US;
    send_zone(&f, 0, 0, 1u, 40, 1092u); /* 131,040 vertices: two records a part */
    trspk_zone_present(&f.bake, 0, 0, 8);
    zone = &f.bake.zones->zones[0];
    CHECK(zone->part_count == 20u, "twenty parts (%u)", zone->part_count);
    for( uint32_t i = 0u; i < zone->part_count; i++ )
    {
        CHECK(zone->part_sizes[i].bytes <= TRSPK_ZONE_PART_BYTES, "no larger than a part");
        CHECK(zone->part_sizes[i].vertices == 2u * 3276u, "whole records (%u)", zone->part_sizes[i].vertices);
        CHECK(trspk_zone_part(f.bake.zones, zone->parts[i])->first_record == i * 2u, "in order");
    }
    (void)frame(&f, 0u);
    parts = f.uploads;
    CHECK(parts >= 8 && parts <= 10, "a megabyte in the first frame (%d parts)", parts);
    CHECK(zone->parts_up == (uint32_t)parts && zone->state == TRSPK_ZONE_QUEUED, "not all of it");
    while( f.uploads < 20 && frames < 20 )
    {
        CHECK(frame(&f, 0u) == 40, "held while a part of it is missing");
        frames++;
    }
    CHECK(frames >= 1 && frames <= 3, "over %d more frames", frames);
    CHECK(frame(&f, 0u) == 0, "drawn once it is in");
    for( uint32_t i = 1u; i < zone->part_count; i++ )
        CHECK(buffer_of(&f, zone, i) && buffer_of(&f, zone, i) != buffer_of(&f, zone, i - 1u), "a buffer each");
    CHECK(trspk_zone_record(f.bake.zones, zone->records[3])->vertex_base == 3276u, "its place in its part's buffer");

    /* Dropped part way: its buffers are the next zone's. */
    send_zone(&f, 5, 5, 2u, 40, 1092u);
    trspk_zone_join_window(&f.bake, 5, 5, 2u);
    (void)frame(&f, 0u);
    CHECK(f.uploads > 20 && f.uploads < 40, "a second one, part way (%d)", f.uploads);
    {
        int const made = f.buffers_made;
        int uploads;
        trspk_zone_drop(&f.bake, 5, 5, 2u);
        CHECK(f.bake.zones->free_count >= (uint32_t)(f.uploads - 20), "given up, its buffers free (%u)",
            f.bake.zones->free_count);
        uploads = f.uploads;
        send_zone(&f, 6, 6, 3u, 16, 1092u); /* eight parts */
        trspk_zone_join_window(&f.bake, 6, 6, 3u);
        /* A part refused: the scratch is kept, and sent again. */
        f.refuse_uploads = true;
        (void)frame(&f, 0u);
        CHECK(f.uploads == uploads && f.bake.zones->baking != TRSPK_ZONE_CAP, "refused: still baked");
        f.refuse_uploads = false;
        {
            int const baked = f.records_baked;
            for( int i = 0; i < 4; i++ )
                (void)frame(&f, 0u);
            CHECK(f.uploads == uploads + 8 && f.records_baked == baked + 14, "sent again, not baked again (%d %d)",
                f.uploads - uploads, f.records_baked - baked);
        }
        CHECK(f.buffers_made == made, "in the buffers the dropped one had");
    }
    /* The GPU lost part way: from the first record again. */
    send_zone(&f, 7, 7, 4u, 40, 1092u);
    trspk_zone_join_window(&f.bake, 7, 7, 4u);
    (void)frame(&f, 0u);
    CHECK(f.bake.zones->baking != TRSPK_ZONE_CAP, "a third, part way");
    trspk_bake_gpu_reset(&f.bake);
    CHECK(f.bake.zones->free_count == 0u && f.bake.zones->buffer_vertices == 0u &&
              f.bake.zones->baking == TRSPK_ZONE_CAP,
        "a lost GPU has no buffer of any");
    for( int i = 0; i < 40; i++ )
        (void)frame(&f, 0u);
    CHECK(f.bake.zones->queue_count == 0u && !trspk_bake_world_pending(&f.bake), "all up again");
    /* A model larger than a part is one by itself. */
    send_zone(&f, 3, 3, 5u, 1, 20000u);
    CHECK(joined_zone(f.bake.zones, 3, 3, 5u)->part_count == 1u, "one");
    trspk_zone_begin(&f.bake, 4, 3, 5u);
    {
        struct ToriDraw_ModelHandle model;
        struct ToriDraw_Position position;
        uint32_t const faces[4] = { 100u, 20000u, 100u, 100u };
        memset(&model, 0, sizeof(model));
        memset(&position, 0, sizeof(position));
        for( int i = 0; i < 4; i++ )
            trspk_zone_add(&f.bake, 4, 3, element_of(4, 3, i), 0, 0, faces[i] * 3u, model, &position);
    }
    trspk_zone_end(&f.bake, 4, 3);
    CHECK(joined_zone(f.bake.zones, 4, 3, 5u)->part_count == 3u, "before it, it, after it");
    fake_free(&f);
}

/* A window whose zones join it after its present: nothing blanks it for them,
 * each is drawn when it is up beside the one it replaces, and a GPU loss makes
 * holes of them all. */
static void
test_joined_zones(void)
{
    struct Fake f;
    struct TRSPK_ZoneTable const* table;
    int frames = 0;

    fake_init(&f);
    table = f.bake.zones;
    send_window(&f, 10, 10, 3, 1u, 4, 100u);
    trspk_zone_present(&f.bake, 10, 10, 3);
    while( trspk_bake_world_pending(&f.bake) && frames++ < 100 )
        (void)frame(&f, 1000u);
    CHECK(!trspk_bake_world_pending(&f.bake), "joined zones, step 1");

    /* The window moves east by one: two columns stay as they are. */
    trspk_zone_present(&f.bake, 11, 10, 3);
    for( int z = 0; z < 3; z++ )
        trspk_zone_drop(&f.bake, 10, 10 + z, 1u);
    CHECK(!trspk_bake_world_pending(&f.bake), "joined zones, step 2");
    CHECK(frame(&f, 1000u) == 0, "joined zones, step 3");
    /* A new zone in it, and a new version of one that is drawn. */
    send_zone(&f, 13, 10, 2u, 4, 100u);
    trspk_zone_join_window(&f.bake, 13, 10, 2u);
    send_zone(&f, 12, 11, 3u, 4, 100u);
    trspk_zone_join_window(&f.bake, 12, 11, 3u);
    CHECK(!trspk_bake_world_pending(&f.bake), "joined zones, step 4");
    CHECK(joined_zone(table, 13, 10, 2u)->presented, "joined zones, step 5");
    CHECK(joined_zone(table, 12, 11, 1u)->presented, "joined zones, step 6");
    CHECK(joined_zone(table, 12, 11, 1u)->state == TRSPK_ZONE_UPLOADED, "joined zones, step 7");
    for( frames = 0; frames < 100 && table->queue_count > 0u; frames++ )
    {
        (void)frame(&f, 1000u);
        CHECK(!trspk_bake_world_pending(&f.bake), "joined zones, step 8");
    }
    CHECK(joined_zone(table, 13, 10, 2u)->state == TRSPK_ZONE_UPLOADED, "joined zones, step 9");
    CHECK(joined_zone(table, 12, 11, 3u)->state == TRSPK_ZONE_UPLOADED, "joined zones, step 10");
    trspk_zone_drop(&f.bake, 12, 11, 1u);
    CHECK(frame(&f, 1000u) == 0, "joined zones, step 11");

    trspk_bake_gpu_reset(&f.bake);
    CHECK(trspk_bake_world_pending(&f.bake), "joined zones, step 12");
    for( frames = 0; frames < 100 && trspk_bake_world_pending(&f.bake); frames++ )
        (void)frame(&f, 1000u);
    CHECK(!trspk_bake_world_pending(&f.bake), "joined zones, step 13");
    CHECK(frame(&f, 1000u) == 0, "joined zones, step 14");
    fake_free(&f);
}

static void
test_drop_frames_in_flight(void)
{
    struct Fake f;
    uint32_t buffer;
    printf("TEST: a dropped zone's buffer is reused only after the frames in flight\n");
    fake_init(&f);
    frame_locked(true);
    send_zone(&f, 5, 5, 1u, 10, 100u);
    trspk_zone_present(&f.bake, 5, 5, 1);
    (void)frame(&f, 0u);
    CHECK(!trspk_bake_world_pending(&f.bake), "up");
    buffer = buffer_of(&f, &f.bake.zones->zones[0], 0u);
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
        CHECK(joined_zone(f.bake.zones, 5, 5, 2u)->state == TRSPK_ZONE_UPLOADED, "the new zone is baked");
        CHECK(buffer_of(&f, joined_zone(f.bake.zones, 5, 5, 2u), 0u) != buffer, "into a NEW buffer: the old one may be read in flight");
        CHECK(f.buffer_written[buffer] < drawn, "the drawn buffer was not written after its draw");
        /* Again, later: the old buffer is ready now. */
        while( f.bake.frame_serial < drawn + TRSPK_BAKE_FRAMES_IN_FLIGHT )
            (void)frame(&f, 0u);
        /* The zone it replaces dropped after the present, as the drops of a
         * window that left are. */
        send_zone(&f, 5, 5, 3u, 10, 100u);
        trspk_zone_present(&f.bake, 5, 5, 1);
        trspk_zone_drop(&f.bake, 5, 5, 2u);
        (void)frame(&f, 0u);
        {
            uint32_t now_buffer = 0u;
            for( uint32_t z = 0u; z < f.bake.zones->high; z++ )
                if( f.bake.zones->zones[z].presented )
                    now_buffer = buffer_of(&f, &f.bake.zones->zones[z], 0u);
            CHECK(now_buffer == buffer, "after the wait the dropped buffer is reused");
        }
        CHECK(f.bake.zones->buffers_reused >= 1u, "counted as reused");
    }
    /* The quiet period: the spare stays, for the next rebuild. Idle for
     * long: it goes. */
    {
        int deleted;
        uint32_t free_count;
        for( int i = 0; i < 8; i++ )
            (void)frame(&f, 0u);
        deleted = f.buffers_deleted;
        free_count = f.bake.zones->free_count;
        for( uint32_t i = 0u; i < TRSPK_BAKE_POOL_QUIET_FRAMES + 8u; i++ )
            (void)frame(&f, 0u);
        CHECK(free_count > 0u && f.buffers_deleted == deleted && f.bake.zones->free_count == free_count,
            "a free buffer outlasts the quiet period (%u free, %d deleted)", f.bake.zones->free_count,
            f.buffers_deleted - deleted);
        for( uint32_t i = 0u; i < TRSPK_ZONE_IDLE_RELEASE_FRAMES; i++ )
            (void)frame(&f, 0u);
        CHECK(f.buffers_deleted > deleted, "free buffers go when idle for long");
        CHECK(f.bake.zones->free_count == 0u, "none left (%u)", f.bake.zones->free_count);
    }
    fake_free(&f);
}

/* The drops after a present (trspk_zone.h GPU MEMORY): the zones are
 * DROPPING -- drawn and found no more -- and released over the next frame
 * steps, TRSPK_ZONE_DROP_RECORDS records a step (one zone at least), not in
 * the present's frame. */
static void
test_drops_spread(void)
{
    struct Fake f;
    struct TRSPK_ZoneTable const* table;
    int callbacks;
    uint32_t free_before;
    int element;
    printf("TEST: a present's drops are released over the next frames, not in its own\n");
    fake_init(&f);
    frame_locked(true);
    table = f.bake.zones;
    /* Five zones of 1,000 records: three a step (1,001 + 1,001 < 2,048
     * records, so a third is taken, which crosses it), then two. */
    send_window(&f, 10, 10, 1, 1u, 1000, 2u);
    for( int x = 11; x < 15; x++ )
        send_zone(&f, x, 10, 1u, 1000, 2u);
    trspk_zone_present(&f.bake, 10, 10, 5);
    for( int i = 0; i < 40 && trspk_bake_world_pending(&f.bake); i++ )
        (void)frame(&f, 0u);
    CHECK(!trspk_bake_world_pending(&f.bake), "the first window is up");
    element = trspk_zone_record(table, table->zones[0].records[0])->element_id;
    CHECK(trspk_zone_find(table, element, 0, 0) >= 0, "and drawn");
    /* The next window elsewhere, presented, then the old one's drops. */
    send_window(&f, 40, 40, 1, 2u, 10, 2u);
    trspk_zone_present(&f.bake, 40, 40, 1);
    callbacks = f.dropped_callbacks;
    free_before = table->free_count + (uint32_t)f.buffers_deleted;
    for( int x = 10; x < 15; x++ )
        trspk_zone_drop(&f.bake, x, 10, 1u);
    CHECK(table->drop_count == 5u, "five dropping (%u)", table->drop_count);
    CHECK(f.dropped_callbacks == callbacks, "nothing released in the present's frame");
    CHECK(table->free_count + (uint32_t)f.buffers_deleted == free_before, "no buffer freed in it either");
    CHECK(trspk_zone_find(table, element, 0, 0) < 0, "a dropping zone's record is found by no draw");
    /* The present's own frame step releases none of them. */
    (void)frame(&f, 0u);
    CHECK(f.dropped_callbacks == callbacks && table->drop_count == 5u, "none released in the present's step");
    (void)frame(&f, 0u);
    CHECK(f.dropped_callbacks == callbacks + 3 && table->drop_count == 2u,
        "three released in the next step (%d, %u left)", f.dropped_callbacks - callbacks, table->drop_count);
    (void)frame(&f, 0u);
    CHECK(table->drop_count == 0u && f.dropped_callbacks == callbacks + 5, "all gone in two steps");
    CHECK(table->free_count + (uint32_t)f.buffers_deleted == free_before + 5u,
        "their buffers freed: on the free list or deleted");
    CHECK(zones_in(&f, TRSPK_ZONE_UPLOADED) == 1, "the presented zone alone is left");
    /* One the window still draws: drawn no more from here, and gone as they. */
    callbacks = f.dropped_callbacks;
    trspk_zone_drop(&f.bake, 40, 40, 2u);
    CHECK(table->drop_count == 1u && trspk_zone_find(table, element_of(40, 40, 0), 0, 0) < 0, "found no more");
    (void)frame(&f, 0u);
    (void)frame(&f, 0u);
    CHECK(f.dropped_callbacks == callbacks + 1 && table->drop_count == 0u, "and released");
    fake_free(&f);
}

static void
test_held_record(void)
{
    struct Fake f;
    struct TRSPK_ZoneTable const* table;
    printf("TEST: a draw of a record whose zone is not up is held, and its zone baked first\n");
    fake_init(&f);
    frame_locked(true);
    /* Up and drawn. */
    send_window(&f, 0, 0, 2, 1u, 3, 30u);
    trspk_zone_present(&f.bake, 0, 0, 2);
    (void)frame(&f, 0u);
    CHECK(!trspk_bake_world_pending(&f.bake), "up");
    table = f.bake.zones;
    /* The window built again in place. */
    send_window(&f, 0, 0, 2, 2u, 3, 30u);
    drop_window(&f, 0, 0, 2, 1u);
    trspk_zone_present(&f.bake, 0, 0, 2);
    CHECK(trspk_bake_world_pending(&f.bake), "presented before it is up: the replace path");
    {
        int const r = trspk_zone_find(table, element_of(1, 1, 0), 0, 0);
        CHECK(r >= 0, "presented");
        CHECK(trspk_bake_hold(&f.bake, element_of(1, 1, 0), 0, 0), "held: not up");
        CHECK(table->zones[trspk_zone_record(table, r)->zone].wanted, "its zone is asked for");
        f.first_baked = -1;
        bake_step(&f, f.now);
        CHECK(f.first_baked == (int)trspk_zone_record(table, r)->zone,
            "the wanted zone is baked first, before the arrival order's (%d)", f.first_baked);
    }
    CHECK(!trspk_bake_world_pending(&f.bake), "up whole");
    CHECK(!trspk_bake_hold(&f.bake, element_of(1, 1, 0), 0, 0), "drawn once up");
    /* A held record is a hold, not a miss: the lane still picks it (the pick
     * is before the hold in every lane); here, only that the record is found. */
    CHECK(trspk_zone_find(table, element_of(1, 1, 0), 0, 0) >= 0, "found while held and after");
    fake_free(&f);
}

/* ZONE_KEEP of zone (x, z) under `tag`: its `records` records re-bound to the
 * elements element_of(x, z, i) + `id_offset` (the next scene's ids), each of
 * `faces` faces. */
static void
keep_zone(
    struct Fake* f,
    int x,
    int z,
    uint32_t tag,
    int records,
    uint32_t faces,
    int id_offset)
{
    struct ToriDraw_ZoneKeepEntry keep[64];
    assert(records <= 64);
    memset(keep, 0, sizeof(keep));
    for( int i = 0; i < records; i++ )
    {
        keep[i].element_id = element_of(x, z, i) + id_offset;
        keep[i].face_count = (int)faces;
    }
    trspk_zone_keep(&f->bake, x, z, tag, keep, records);
}

#define NEXT_IDS 300000

static void
test_kept_zone_and_hides(void)
{
    struct Fake f;
    struct TRSPK_ZoneTable const* table;
    int uploads;
    printf("TEST: a rebuild keeps zones: unbound at the clear, re-bound by ZONE_KEEP; hides go with the old scene\n");
    fake_init(&f);
    frame_locked(true);
    table = f.bake.zones;
    send_window(&f, 0, 0, 2, 1u, 3, 30u);
    trspk_zone_present(&f.bake, 0, 0, 2);
    (void)frame(&f, 0u);
    /* A runtime change (a door opened) hides one record of a zone the next
     * window keeps. */
    trspk_zone_hide(&f.bake, element_of(1, 0, 1));
    CHECK(trspk_zone_find(table, element_of(1, 0, 1), 0, 0) < 0, "a hidden record is not drawn from its zone");
    CHECK(!trspk_bake_hold(&f.bake, element_of(1, 0, 1), 0, 0), "and is not held: the lane draws it elsewhere");
    /* The clear: the old scene's elements are gone; their ids are found in no
     * zone (an id the next scene reuses must not draw an old record). */
    trspk_zone_world_clear(&f.bake, false);
    CHECK(trspk_zone_find(table, element_of(1, 1, 0), 0, 0) < 0, "an unbound record names no element");
    CHECK(!trspk_bake_hold(&f.bake, element_of(1, 1, 0), 0, 0), "nor holds a draw");
    /* The next window shares column 1: its zones are kept, re-bound to the
     * next scene's ids; column 2 is new; column 0 is dropped after the
     * present. */
    uploads = f.uploads;
    for( int z = 0; z < 2; z++ )
        send_zone(&f, 2, z, 2u, 3, 30u);
    for( int z = 0; z < 2; z++ )
        keep_zone(&f, 1, z, 1u, 3, 30u, NEXT_IDS);
    /* The ANIM_LOAD of a kept loc hides its record again. */
    trspk_zone_hide(&f.bake, element_of(1, 1, 2) + NEXT_IDS);
    trspk_zone_present(&f.bake, 1, 0, 2);
    for( int z = 0; z < 2; z++ )
        trspk_zone_drop(&f.bake, 0, z, 1u);
    CHECK(f.last_present.zones == 4u && f.last_present.fresh == 2u && f.last_present.kept == 2u,
        "4 zones: 2 sent for it, 2 kept (%u %u %u)", f.last_present.zones, f.last_present.fresh,
        f.last_present.kept);
    CHECK(f.last_present.kept_bytes == 2u * 3u * 90u * 16u, "the kept bytes (%llu)",
        (unsigned long long)f.last_present.kept_bytes);
    CHECK(f.last_present.uploaded == 2u, "the kept ones are up (%u)", f.last_present.uploaded);
    (void)frame(&f, 0u);
    CHECK(!trspk_bake_world_pending(&f.bake), "and the new ones the frame after");
    CHECK(f.last_whole.uploads == 2u, "the uploads for it (%u)", f.last_whole.uploads);
    CHECK(f.uploads == uploads + 2, "nothing baked for the kept zones (%d)", f.uploads - uploads);
    CHECK(trspk_zone_find(table, element_of(1, 0, 1), 0, 0) < 0, "the old id is found nowhere");
    CHECK(trspk_zone_find(table, element_of(1, 0, 1) + NEXT_IDS, 0, 0) >= 0,
        "the door the old scene opened is closed again in the new one: its hide went with the old scene");
    CHECK(trspk_zone_find(table, element_of(1, 1, 2) + NEXT_IDS, 0, 0) < 0, "a hide after the keep holds");
    CHECK(trspk_zone_find(table, element_of(2, 1, 2), 0, 0) >= 0, "a new zone is drawn");
    {
        int ox;
        int oz;
        int const r = trspk_zone_find(table, element_of(1, 1, 0) + NEXT_IDS, 0, 0);
        CHECK(r >= 0, "a kept record is found by its new element");
        trspk_zone_origin(table, trspk_zone_record(table, r)->zone, &ox, &oz);
        CHECK(ox == 0 && oz == 1024, "a kept zone moves with the base: no vertex rewritten (%d, %d)", ox, oz);
    }
    CHECK(frame(&f, 0u) == 0, "nothing held");
    CHECK(table->zones_requeued == 0u, "no kept zone baked again");
    fake_free(&f);
}

static void
test_keep_rebinds(void)
{
    struct Fake f;
    struct TRSPK_ZoneTable const* table;
    struct ToriDraw_ZoneKeepEntry keep[4];
    int baked;
    printf("TEST: ZONE_KEEP -- records in order, the face filter, gone elements, a record never baked\n");
    fake_init(&f);
    frame_locked(true);
    table = f.bake.zones;
    /* A zone whose record 1 was hidden before its bake (an ANIM_LOAD in the
     * frame it arrived): baked without it. */
    send_zone(&f, 5, 5, 7u, 3, 20u);
    trspk_zone_present(&f.bake, 5, 5, 1);
    trspk_zone_hide(&f.bake, element_of(5, 5, 1));
    (void)frame(&f, 0u);
    CHECK(trspk_zone_record(table, table->zones[0].records[1])->vertex_base == UINT32_MAX, "never baked");
    /* The next scene keeps it: the entries are what the scene sent, the
     * filtered ones too (a model too large or empty was no record). */
    trspk_zone_world_clear(&f.bake, false);
    memset(keep, 0, sizeof(keep));
    keep[0].element_id = 1001;
    keep[0].face_count = 20;
    keep[1].element_id = 1002;
    keep[1].face_count = 0; /* no record: skipped */
    keep[2].element_id = 1003;
    keep[2].face_count = 20;
    keep[3].element_id = -1; /* removed since it was keyed */
    keep[3].face_count = 20;
    trspk_zone_keep(&f.bake, 5, 5, 7u, keep, 4);
    CHECK(trspk_zone_record(table, table->zones[0].records[0])->element_id == 1001, "record 0 is entry 0's");
    CHECK(trspk_zone_record(table, table->zones[0].records[1])->element_id == 1003, "record 1 is entry 2's");
    CHECK(trspk_zone_record(table, table->zones[0].records[2])->hidden, "a record with no element stays hidden");
    baked = f.records_baked;
    trspk_zone_present(&f.bake, 5, 5, 1);
    CHECK(table->zones_requeued == 1u, "the record the new scene draws was never baked: the zone is baked again");
    CHECK(trspk_bake_world_pending(&f.bake), "on the replace path until it is up");
    (void)frame(&f, 0u);
    CHECK(f.records_baked == baked + 2, "both drawn records baked (%d)", f.records_baked - baked);
    CHECK(trspk_zone_find(table, 1003, 0, 0) >= 0 && trspk_zone_find(table, 1001, 0, 0) >= 0, "drawn");
    CHECK(!trspk_bake_world_pending(&f.bake), "whole");
    /* Kept again with its record hidden again before the present (its
     * ANIM_LOAD): nothing to bake. */
    trspk_zone_world_clear(&f.bake, false);
    keep[0].element_id = 2001;
    keep[2].element_id = 2003;
    trspk_zone_keep(&f.bake, 5, 5, 7u, keep, 4);
    trspk_zone_hide(&f.bake, 2003);
    trspk_zone_present(&f.bake, 5, 5, 1);
    CHECK(table->zones_requeued == 1u, "not baked again");
    CHECK(!trspk_bake_world_pending(&f.bake), "whole at once");
    /* Kept into the window that is drawn: it joins at its keep, before that
     * ANIM_LOAD, which the keep says is coming. */
    keep[0].element_id = 3001;
    keep[2].element_id = 3003;
    keep[2].animated = true;
    trspk_zone_keep(&f.bake, 5, 5, 7u, keep, 4);
    trspk_zone_join_window(&f.bake, 5, 5, 7u);
    trspk_zone_hide(&f.bake, 3003);
    CHECK(
        table->zones_requeued == 1u,
        "not baked again for a record its track hides (%u)",
        table->zones_requeued);
    CHECK(trspk_zone_find(table, 3001, 0, 0) >= 0, "and drawn on");
    /* A GPU loss with a kept zone: baked again from its re-bound records. */
    baked = f.records_baked;
    trspk_bake_gpu_reset(&f.bake);
    CHECK(trspk_bake_world_pending(&f.bake), "a GPU loss queues every zone");
    (void)frame(&f, 0u);
    CHECK(f.records_baked == baked + 1, "the kept zone baked again, its hidden records not (%d)",
        f.records_baked - baked);
    CHECK(trspk_zone_find(table, 3001, 0, 0) >= 0, "by the new scene's ids");
    trspk_zone_drop(&f.bake, 5, 5, 7u);
    (void)frame(&f, 0u);
    (void)frame(&f, 0u);
    CHECK(table->live_records == 0u && table->high == 0u, "nothing left in the table");
    fake_free(&f);
}

static void
test_newest_wins(void)
{
    struct Fake f;
    printf("TEST: two bound zones of one coordinate: the scene draws which it likes, the window waits for the latest\n");
    fake_init(&f);
    frame_locked(true);
    /* Two in a row, as a stream's successor of a zone that is still drawn. */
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
    CHECK(trspk_zone_find(f.bake.zones, element_of(7, 7, 0), 0, 0) >= 0, "the earlier one is found too");
    CHECK(!trspk_bake_world_pending(&f.bake), "and is no hole");
    CHECK(f.last_present.zones == 1u, "one zone in the window (%u)", f.last_present.zones);
    trspk_zone_drop(&f.bake, 7, 7, 1u);
    CHECK(trspk_zone_find(f.bake.zones, 900, 0, 0) >= 0, "dropping the other leaves the drawn one");
    fake_free(&f);
}

/* What the renderer that drew last holds of the world, for the rebuild's line:
 * the bytes its zones filled, not their buffers' size classes. */
static void
test_world_bytes(void)
{
    struct Fake f;
    uint64_t classes = 0u;
    printf("TEST: the world's bytes on the GPU are what the zones filled\n");
    fake_init(&f);
    frame_locked(true);
    send_window(&f, 0, 0, 2, 1u, 3, 30u);
    trspk_zone_present(&f.bake, 0, 0, 2);
    (void)frame(&f, 0u);
    CHECK(trspk_zone_window_whole(f.bake.zones), "the window is up");
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
        classes += (uint64_t)f.bake.zones->zones[z].buffer_vertices * 16u;
    CHECK(
        trspk_bake_host_world_bytes() == 4u * 3u * 90u * 16u,
        "four zones of three 90-vertex records");
    CHECK(classes > trspk_bake_host_world_bytes(), "the buffers are a size class each, larger");
    fake_free(&f);
}

static void
test_gpu_reset(void)
{
    struct Fake f;
    printf("TEST: a GPU loss bakes every zone again from its records, behind the replace path\n");
    fake_init(&f);
    frame_locked(true);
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
    fake_init(f);
    frame_locked(true);
    send_window(f, 3, 3, 5, 1u, 30, 400u);
    trspk_zone_present(&f->bake, 3, 3, 5);
    for( int i = 0; i < 6; i++ )
    {
        (void)frame(f, 0u);
        fake_log(f, 'f', i);
    }
    /* The window moves east by one, and a new version of it comes in. */
    trspk_zone_present(&f->bake, 4, 3, 5);
    join_window(f, 4, 3, 5, 2u, 30, 400u);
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
    CHECK(
        a.log_count == b.log_count &&
            memcmp(a.log, b.log, (size_t)a.log_count * sizeof(a.log[0])) == 0,
        "the same plan (%d vs %d entries)",
        a.log_count,
        b.log_count);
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
    int zone_keeps;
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
            trspk_zone_begin(&f->bake, ev->zone.x, ev->zone.z, ev->zone.tag);
            break;
        case TORIDRAW_EVENT_ZONE_END:
            out->zone_ends++;
            trspk_zone_end(&f->bake, ev->zone.x, ev->zone.z);
            if( ev->zone.size == 1 )
                trspk_zone_join_window(&f->bake, ev->zone.x, ev->zone.z, ev->zone.tag);
            break;
        case TORIDRAW_EVENT_ZONE_DROP:
            out->zone_drops++;
            trspk_zone_drop(&f->bake, ev->zone.x, ev->zone.z, ev->zone.tag);
            break;
        case TORIDRAW_EVENT_ZONE_KEEP:
            /* As torirs_frame.c translates it. */
            out->zone_keeps++;
            trspk_zone_keep(&f->bake, ev->zone.x, ev->zone.z, ev->zone.tag,
                ToriDraw_SceneZoneKeepEntries(f->scene, ev), ev->zone.keep_count);
            if( ev->zone.size == 1 )
                trspk_zone_join_window(&f->bake, ev->zone.x, ev->zone.z, ev->zone.tag);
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
            trspk_zone_world_clear(&f->bake, true);
            break;
        case TORIDRAW_EVENT_WORLD_CLEAR:
            out->world_clears++;
            trspk_zone_world_clear(&f->bake, false);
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
    fake_init(&f);
    frame_locked(true);
    ToriDraw_SceneSetZoneWindow(f.scene, 3200, 3304, 104);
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
    ToriDraw_SceneRendererGone(f.scene);
    trspk_zone_drop_all(&f.bake); /* the old renderer's table went with it */
    ToriDraw_SceneSetRetained(f.scene, true);
    ToriDraw_SceneReemitRendererLoads(f.scene);
    feed(&f, &fed);
    CHECK(fed.zone_begins == 169 && fed.adds == n && fed.presents == 1 && fed.zone_drops == 0,
        "a replay sends the window as zones (%d %d %d %d)", fed.zone_begins, fed.adds, fed.presents, fed.zone_drops);
    for( int i = 0; i < 20 && trspk_bake_world_pending(&f.bake); i++ )
        (void)frame(&f, 0u);
    for( int i = 0; i < n; i++ )
        CHECK(drawn_at(&f, ids[i]), "replayed element %d is drawn where the scene has it", ids[i]);
    frame_locked(false);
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
    fake_init(&f);
    (void)scene_element(&f, TORIDRAW_SCENE_POOL_DYNAMIC, 64, 64);
    feed(&f, &fed);
    ToriDraw_SceneRendererGone(f.scene);
    ToriDraw_SceneSetRetained(f.scene, true);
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
    fake_init(&f);
    ToriDraw_SceneRendererGone(f.scene); /* Soft3D keeps nothing */
    ToriDraw_SceneSetRendererResources(f.scene, false);
    ToriDraw_SceneSetZoneWindow(f.scene, 3200, 3200, 104);
    ToriDraw_SceneWorldBegin(f.scene);
    id = scene_element(&f, TORIDRAW_SCENE_POOL_STATIC, 1000, 1000);
    ToriDraw_SceneWorldEnd(f.scene);
    CHECK(
        !ToriDraw_SceneWorldPending(f.scene), "nothing blanked for a renderer that keeps nothing");
    CHECK(f.scene->zones_sent_count == 0, "no zone recorded as sent (%d)", f.scene->zones_sent_count);
    CHECK(!ToriDraw_SceneElementGet(f.scene, id)->pending_zone_add, "nothing left pending");
    feed(&f, &fed);
    CHECK(fed.zone_begins == 0 && fed.adds == 0 && fed.presents == 0, "no zone event queued (%d %d %d)", fed.zone_begins,
        fed.adds, fed.presents);
    ToriDraw_SceneSetRendererResources(f.scene, true);
    ToriDraw_SceneSetRetained(f.scene, true);
    ToriDraw_SceneReemitRendererLoads(f.scene);
    feed(&f, &fed);
    CHECK(fed.zone_begins == 169 && fed.adds == 1 && fed.presents == 1, "the retained renderer is sent the window");
    frame_locked(true);
    for( int i = 0; i < 10 && trspk_bake_world_pending(&f.bake); i++ )
        (void)frame(&f, 0u);
    frame_locked(false);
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
    fake_init(&f);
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
    ToriDraw_SceneSetZoneWindow(f.scene, 3200, 3200, 104);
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

/* ---- the reuse rules, through the scene ------------------------------------ */

#include "toridraw_alloc.h"

/* The world's content: an element every third tile east and fifth tile north,
 * its first face coloured by its world tile (and `salt`: another world, an
 * instance's other content, at the same coordinates). */
#define WORLD_STEP_X 3
#define WORLD_STEP_Z 5

static int
world_colour(
    int wx,
    int wz,
    int salt)
{
    return (wx * 7 + wz * 13 + salt * 101) & 0x7fff;
}

/* A builder's facts, as the tests' builder publishes them: its window, what
 * its content is (`salt`: the build kind and options, or an instance's
 * templates, in one number), and the zones a large or edge-bound loc or a
 * missing asset made unsafe. The rule is the world builder's in shape
 * (world_zone_facts.u.c): the same salt, off the edge ring of both windows,
 * safe in both. */
struct TestFacts
{
    int base_zone_x;
    int base_zone_z;
    int salt;
    uint8_t unsafe[13 * 13];
};

static bool
test_rule(
    const void* drawn,
    const void* next,
    int zone_x,
    int zone_z)
{
    struct TestFacts const* a = (struct TestFacts const*)drawn;
    struct TestFacts const* b = (struct TestFacts const*)next;
    int const ax = zone_x - a->base_zone_x;
    int const az = zone_z - a->base_zone_z;
    int const bx = zone_x - b->base_zone_x;
    int const bz = zone_z - b->base_zone_z;
    if( a->salt != b->salt )
        return false;
    if( ax < 1 || az < 1 || ax > 11 || az > 11 || bx < 1 || bz < 1 || bx > 11 || bz > 11 )
        return false;
    return !a->unsafe[ax + az * 13] && !b->unsafe[bx + bz * 13];
}

/* Publish a build's facts for `pool`, one zone (world zone `unsafe_x`,
 * `unsafe_z`; -1 none) unsafe. */
static void
publish_facts(
    struct Fake* f,
    int pool,
    int base_x,
    int base_z,
    int salt,
    int unsafe_x,
    int unsafe_z)
{
    struct TestFacts facts;
    memset(&facts, 0, sizeof(facts));
    facts.base_zone_x = base_x / 8;
    facts.base_zone_z = base_z / 8;
    facts.salt = salt;
    if( unsafe_x >= 0 )
        facts.unsafe[(unsafe_x - base_x / 8) + (unsafe_z - base_z / 8) * 13] = 1;
    ToriDraw_SceneSetZoneReuseRule(f->scene, test_rule);
    ToriDraw_SceneSetZoneFacts(f->scene, pool, base_x, base_z, 104, &facts, sizeof(facts));
}

/* An element of `pool` at scene position (x, z), a two-face model whose
 * faces' colours say `colour`. */
static int
scene_element_coloured(
    struct Fake* f,
    int pool,
    int x,
    int z,
    int colour)
{
    struct ToriDraw_ModelHandle handle;
    struct ToriDraw_Model* model;
    int const id = ToriDraw_SceneElementAddPool(f->scene, pool);
    assert(id >= 0);
    model = ToriDraw_ModelNew(3, 2, 0);
    model->face_colors_c = (hsl16_t*)TORIDRAW_MALLOC(2u * sizeof(hsl16_t));
    assert(model->face_colors_c);
    model->face_colors_c[0] = (hsl16_t)colour;
    model->face_colors_c[1] = (hsl16_t)(colour ^ 0x55);
    memset(&handle, 0, sizeof(handle));
    handle.kind = TORIDRAWMK_MODEL;
    handle.u.model.model = model;
    ToriDraw_SceneElementSetModel(f->scene, id, handle);
    ToriDraw_SceneElementSetPosition(f->scene, id, x, -200, z, 0);
    return id;
}

/* The world's elements inside the 104-tile window from (base_x, base_z), into
 * `pool`; `ids` (n of them) in the order made, `tiles` their world tiles.
 * `skip_tile`: a world tile (x * 65536 + z) whose element is not made (a loc
 * the build skipped), -1 none. */
static int
world_build_skip(
    struct Fake* f,
    int pool,
    int base_x,
    int base_z,
    int salt,
    int* ids,
    int* tiles,
    int cap,
    int skip_tile)
{
    int n = 0;
    for( int wx = (base_x + WORLD_STEP_X - 1) / WORLD_STEP_X * WORLD_STEP_X; wx < base_x + 104; wx += WORLD_STEP_X )
        for( int wz = (base_z + WORLD_STEP_Z - 1) / WORLD_STEP_Z * WORLD_STEP_Z; wz < base_z + 104; wz += WORLD_STEP_Z )
        {
            if( wx * 65536 + wz == skip_tile )
                continue;
            assert(n < cap);
            ids[n] = scene_element_coloured(
                f, pool, (wx - base_x) * 128 + 64, (wz - base_z) * 128 + 64, world_colour(wx, wz, salt));
            if( tiles )
                tiles[n] = wx * 65536 + wz;
            n++;
        }
    return n;
}

static int
world_build(
    struct Fake* f,
    int pool,
    int base_x,
    int base_z,
    int salt,
    int* ids,
    int* tiles,
    int cap)
{
    return world_build_skip(f, pool, base_x, base_z, salt, ids, tiles, cap, -1);
}

/* A build in place of the world at (base_x, base_z), as world_builder.c does
 * it: the pool cleared, the window set, the elements made inside the bracket,
 * the build's facts published before its End. */
static int
world_build_in_place_facts(
    struct Fake* f,
    int base_x,
    int base_z,
    int salt,
    int* ids,
    int cap,
    int unsafe_x,
    int unsafe_z,
    int skip_tile)
{
    int n;
    ToriDraw_SceneClearPool(f->scene, TORIDRAW_SCENE_POOL_STATIC);
    ToriDraw_SceneSetZoneWindow(f->scene, base_x, base_z, 104);
    ToriDraw_SceneWorldBegin(f->scene);
    n = world_build_skip(f, TORIDRAW_SCENE_POOL_STATIC, base_x, base_z, salt, ids, NULL, cap, skip_tile);
    publish_facts(f, TORIDRAW_SCENE_POOL_STATIC, base_x, base_z, salt, unsafe_x, unsafe_z);
    ToriDraw_SceneWorldEnd(f->scene);
    return n;
}

static int
world_build_in_place(
    struct Fake* f,
    int base_x,
    int base_z,
    int salt,
    int* ids,
    int cap)
{
    return world_build_in_place_facts(f, base_x, base_z, salt, ids, cap, -1, -1, -1);
}

/* The tag the renderer holds for zone (x, z) drawn, 0 none. */
static uint32_t
drawn_tag(
    struct Fake* f,
    int x,
    int z)
{
    for( int i = 0; i < f->scene->zones_sent_count; i++ )
    {
        struct ToriDraw_ZoneSent const* sent = &f->scene->zones_sent[i];
        if( sent->x == x && sent->z == z && sent->presented && !sent->retiring )
            return sent->tag;
    }
    return 0u;
}

/* The table's books balance: each live record in one zone, and every zone's
 * records counted. */
static bool
table_consistent(struct Fake* f)
{
    struct TRSPK_ZoneTable const* table = f->bake.zones;
    uint32_t records = 0u;
    uint32_t live = 0u;
    /* A dropping zone's records are still the table's until it is released
     * (THE BUFFERS), but the scene dropped it: not one of the scene's. */
    for( uint32_t z = 0u; z < table->high; z++ )
        if( table->zones[z].state != TRSPK_ZONE_FREE )
        {
            live += table->zones[z].dropping ? 0u : 1u;
            records += table->zones[z].record_count;
        }
    for( uint32_t z = table->high; z < TRSPK_ZONE_CAP; z++ )
        if( table->zones[z].state != TRSPK_ZONE_FREE )
            return false;
    /* And the scene's books are the renderer's: every zone it holds, the
     * scene sent and has not dropped. */
    return records == table->live_records && (int)live == f->scene->zones_sent_count;
}

/* Frames until the presented window is whole and the drops of its present
 * are released (THE BUFFERS: from the step after the present's). */
static void
until_whole(struct Fake* f)
{
    for( int i = 0; i < 100 && (trspk_bake_world_pending(&f->bake) || f->bake.zones->drop_count > 0u); i++ )
        (void)frame(f, 0u);
}

static void
test_scene_rules(void)
{
    struct Fake f;
    struct Feed fed;
    static int ids[4000];
    static uint32_t tags[13][13];
    int n;
    int uploads;
    int kept_overlap = 0;
    printf("TEST: scene, the reuse rules -- interior and edge, unsafe, other content, dirty, the count check\n");
    fake_init(&f);
    /* The cross-check runs throughout: every keep below is compared against
     * what would have been sent, and would abort on a difference. */
    ToriDraw_SceneSetZoneReuseCheck(f.scene, true);
    frame_locked(true);
    n = world_build_in_place(&f, 3200, 3200, 0, ids, 4000);
    feed(&f, &fed);
    CHECK(fed.zone_begins == 169 && fed.zone_keeps == 0, "a first build sends every zone (%d %d)", fed.zone_begins,
        fed.zone_keeps);
    until_whole(&f);
    for( int z = 0; z < 13; z++ )
        for( int x = 0; x < 13; x++ )
        {
            tags[x][z] = drawn_tag(&f, 400 + x, 400 + z);
            CHECK(tags[x][z] != 0u, "zone %d,%d tagged", 400 + x, 400 + z);
        }
    /* The same window built again (new elements, new ids, the same order):
     * every zone off the edge ring kept, the ring sent again. */
    uploads = f.uploads;
    n = world_build_in_place(&f, 3200, 3200, 0, ids, 4000);
    feed(&f, &fed);
    CHECK(fed.zone_keeps == 121 && fed.zone_begins == 48 && fed.zone_drops == 48,
        "the same window again: the interior kept, the edge ring sent (%d kept, %d begun, %d dropped)", fed.zone_keeps,
        fed.zone_begins, fed.zone_drops);
    CHECK(fed.world_clears == 1, "after the clear's WORLD_CLEAR");
    until_whole(&f);
    CHECK(f.uploads == uploads + 48, "only the ring baked (%d)", f.uploads - uploads);
    for( int z = 1; z < 12; z++ )
        for( int x = 1; x < 12; x++ )
            CHECK(drawn_tag(&f, 400 + x, 400 + z) == tags[x][z], "zone %d,%d: the same zone", 400 + x, 400 + z);
    CHECK(drawn_tag(&f, 400, 400) != tags[0][0], "an edge zone is sent again");
    for( int i = 0; i < n; i++ )
        CHECK(drawn_at(&f, ids[i]), "element %d of the rebuilt scene drawn", ids[i]);
    for( int z = 0; z < 13; z++ )
        for( int x = 0; x < 13; x++ )
            tags[x][z] = drawn_tag(&f, 400 + x, 400 + z);
    /* One zone east: the overlap less its edge ring (x 1..10 of the new
     * window, z 1..11) kept, the rest sent. */
    uploads = f.uploads;
    n = world_build_in_place(&f, 3208, 3200, 0, ids, 4000);
    feed(&f, &fed);
    for( int z = 1; z < 12; z++ )
        for( int x = 2; x < 12; x++ )
            if( drawn_tag(&f, 400 + x, 400 + z) == tags[x][z] )
                kept_overlap++;
    CHECK(kept_overlap == 110, "the overlap less its ring kept in the moved window (%d of 110)", kept_overlap);
    CHECK(fed.zone_keeps == 110 && fed.zone_begins == 59 && fed.zone_drops == 59,
        "110 kept, 59 sent, 59 dropped (%d %d %d)", fed.zone_keeps, fed.zone_begins, fed.zone_drops);
    until_whole(&f);
    CHECK(f.uploads == uploads + 59, "only what was sent baked (%d)", f.uploads - uploads);
    for( int i = 0; i < n; i++ )
        CHECK(drawn_at(&f, ids[i]), "element %d of the moved window drawn where the scene has it", ids[i]);
    CHECK(table_consistent(&f), "the zone table balances");
    /* A zone the build marks unsafe (a large loc, a missing asset): sent,
     * the rest of the interior kept. */
    {
        uint32_t const before = drawn_tag(&f, 407, 406);
        n = world_build_in_place_facts(&f, 3208, 3200, 0, ids, 4000, 407, 406, -1);
        feed(&f, &fed);
        CHECK(fed.zone_keeps == 120 && fed.zone_begins == 49, "the unsafe zone sent (%d kept, %d begun)",
            fed.zone_keeps, fed.zone_begins);
        CHECK(f.scene->zone_rule_refused_presented == 1 + 48, "refused by the rule: it and the ring (%d)",
            f.scene->zone_rule_refused_presented);
        CHECK(drawn_tag(&f, 407, 406) != before && drawn_tag(&f, 407, 406) != 0u, "under another tag");
        until_whole(&f);
    }
    /* The drawn window's facts say that zone unsafe: the next build, safe
     * there itself, still sends it (the rule reads both windows). */
    {
        uint32_t const before = drawn_tag(&f, 407, 406);
        n = world_build_in_place(&f, 3208, 3200, 0, ids, 4000);
        feed(&f, &fed);
        CHECK(fed.zone_keeps == 120 && drawn_tag(&f, 407, 406) != before, "unsafe in the drawn window: sent (%d)",
            fed.zone_keeps);
        until_whole(&f);
    }
    /* Dirty: a varp re-resolved a multiloc there (ToriDraw_SceneZoneMarkDirty):
     * the zone is sent, never kept. */
    {
        uint32_t const before = drawn_tag(&f, 405, 405);
        ToriDraw_SceneZoneMarkDirty(f.scene, 405, 405);
        n = world_build_in_place(&f, 3208, 3200, 0, ids, 4000);
        feed(&f, &fed);
        CHECK(fed.zone_keeps == 120 && drawn_tag(&f, 405, 405) != before, "a dirty zone is sent (%d kept)",
            fed.zone_keeps);
        CHECK(f.scene->zone_dirty_refused_presented == 1, "counted dirty (%d)", f.scene->zone_dirty_refused_presented);
        until_whole(&f);
    }
    /* The count check: an element the rules did not know went missing (a loc
     * the build skipped and no fact said so): its zone is sent, counted as a
     * fallback, and the picture is right. */
    {
        int skip_x = 0;
        int skip_z = 0;
        /* A tile of zone 405, 405 that has an element. */
        for( int w = 3240; w < 3248; w++ )
        {
            if( !skip_x && w % WORLD_STEP_X == 0 )
                skip_x = w;
            if( !skip_z && w % WORLD_STEP_Z == 0 )
                skip_z = w;
        }
        assert(skip_x);
        assert(skip_z);
        /* A mismatch the rules let through aborts the cross-check: off for
         * the rest of the test. */
        ToriDraw_SceneSetZoneReuseCheck(f.scene, false);
        n = world_build_in_place_facts(&f, 3208, 3200, 0, ids, 4000, -1, -1, skip_x * 65536 + skip_z);
        feed(&f, &fed);
        CHECK(fed.zone_keeps == 120 && f.scene->zone_keep_fallbacks_presented == 1,
            "a zone whose members do not match is sent (%d kept, %d fallbacks)", fed.zone_keeps,
            f.scene->zone_keep_fallbacks_presented);
        until_whole(&f);
        for( int i = 0; i < n; i++ )
            CHECK(drawn_at(&f, ids[i]), "element %d drawn after the fallback", ids[i]);
    }
    /* Another world at the same coordinates (an instance's other templates,
     * other build options): nothing kept. */
    n = world_build_in_place(&f, 3208, 3200, 1, ids, 4000);
    feed(&f, &fed);
    CHECK(fed.zone_keeps == 0 && fed.zone_begins == 169, "other inputs at the same coordinates are never kept (%d %d)",
        fed.zone_keeps, fed.zone_begins);
    until_whole(&f);
    for( int i = 0; i < n; i++ )
        CHECK(drawn_at(&f, ids[i]), "element %d of the other world drawn", ids[i]);
    /* No facts published (a build that records none): nothing kept. */
    ToriDraw_SceneClearPool(f.scene, TORIDRAW_SCENE_POOL_STATIC);
    ToriDraw_SceneSetZoneWindow(f.scene, 3216, 3200, 104);
    ToriDraw_SceneWorldBegin(f.scene);
    n = world_build(&f, TORIDRAW_SCENE_POOL_STATIC, 3216, 3200, 1, ids, NULL, 4000);
    ToriDraw_SceneWorldEnd(f.scene);
    feed(&f, &fed);
    CHECK(fed.zone_keeps == 0 && fed.zone_begins == 169, "no facts: nothing kept (%d %d)", fed.zone_keeps,
        fed.zone_begins);
    until_whole(&f);
    /* A renderer's replay of the drawn scene (no facts of its own): the drawn
     * window's stand; the zones went with the old renderer anyway. */
    n = world_build_in_place(&f, 3216, 3200, 1, ids, 4000);
    feed(&f, &fed);
    until_whole(&f);
    ToriDraw_SceneRendererGone(f.scene);
    trspk_zone_drop_all(&f.bake);
    ToriDraw_SceneSetRetained(f.scene, true);
    ToriDraw_SceneReemitRendererLoads(f.scene);
    feed(&f, &fed);
    CHECK(fed.zone_begins == 169 && fed.zone_keeps == 0, "a replay sends the window whole (%d %d)", fed.zone_begins,
        fed.zone_keeps);
    until_whole(&f);
    n = world_build_in_place(&f, 3216, 3200, 1, ids, 4000);
    feed(&f, &fed);
    CHECK(fed.zone_keeps == 121, "the replayed window's facts are the drawn one's: kept again (%d)", fed.zone_keeps);
    until_whole(&f);
    /* TORIRS_ZONE_REUSE=0: nothing kept. */
    ToriDraw_SceneSetZoneReuse(f.scene, false);
    n = world_build_in_place(&f, 3216, 3200, 1, ids, 4000);
    feed(&f, &fed);
    CHECK(fed.zone_keeps == 0 && fed.zone_begins == 169, "reuse off: every zone sent (%d %d)", fed.zone_keeps,
        fed.zone_begins);
    ToriDraw_SceneSetZoneReuse(f.scene, true);
    until_whole(&f);
    for( int i = 0; i < n; i++ )
        CHECK(drawn_at(&f, ids[i]), "element %d drawn", ids[i]);
    CHECK(table_consistent(&f), "the zone table balances");
    frame_locked(false);
    fake_free(&f);
}

/* The next window's elements in the deferred pool, its region swapped in and the
 * stream begun, one zone east of the drawn one (world_region_swap.u.c). Returns
 * how many elements. */
static int
stream_begin(
    struct Fake* f,
    int base_x,
    int* ids,
    int* tiles)
{
    uint8_t same[13 * 13];
    int n;
    for( int i = 0; i < 13 * 13; i++ )
        same[i] = i % 13 < 12;
    ToriDraw_SceneSetDeferredPool(f->scene, FAKE_NEXT_POOL);
    n = world_build(f, FAKE_NEXT_POOL, base_x, 3200, 0, ids, tiles, 4000);
    publish_facts(f, FAKE_NEXT_POOL, base_x, 3200, 0, -1, -1);
    ToriDraw_SceneSetZoneWindow(f->scene, base_x, 3200, 104);
    ToriDraw_SceneStreamBegin(f->scene, FAKE_NEXT_POOL, 8, 0, 13, same);
    ToriDraw_SceneSetDeferredPool(f->scene, -1);
    return n;
}

/* A rebuild whose zones arrive after its region: the window moves at once, the
 * zones the rules allow are kept as they arrive and the others sent into it,
 * and in the end everything is drawn from its zone. */
static void
test_scene_streamed(void)
{
    struct Fake f;
    struct Feed fed;
    static int ids[4000];
    static int next[4000];
    static int tiles[4000];
    int begins = 0;
    int keeps = 0;
    int drops = 0;
    int arrived = 0;
    int turns = 0;
    int n;
    printf(
        "TEST: scene, streamed -- the window moves, its zones join it, kept or sent, and the old "
        "ones go\n");
    fake_init(&f);
    ToriDraw_SceneSetZoneReuseCheck(f.scene, true);
    frame_locked(true);
    (void)world_build_in_place(&f, 3200, 3200, 0, ids, 4000);
    feed(&f, &fed);
    until_whole(&f);
    n = stream_begin(&f, 3208, next, tiles);
    feed(&f, &fed);
    CHECK(
        fed.presents == 1 && fed.present_x == 401 && fed.zone_begins == 0,
        "the window moves before any zone (%d %d)",
        fed.presents,
        fed.zone_begins);
    CHECK(fed.world_clears == 0, "nothing is cleared wholesale");
    drops = fed.zone_drops;
    while( !ToriDraw_SceneStreamTurn(f.scene, 6, 6, 4000) && turns++ < 400 )
    {
        for( int i = 0; i < 5 && arrived < 169; i++, arrived++ )
            ToriDraw_SceneStreamZoneArrived(f.scene, ToriDraw_SceneStreamNextZone(f.scene));
        feed(&f, &fed);
        begins += fed.zone_begins;
        keeps += fed.zone_keeps;
        drops += fed.zone_drops;
        CHECK(
            fed.presents == 0 && fed.model_loads == 0,
            "no other present, nothing the per-element way");
        CHECK(!trspk_bake_world_pending(&f.bake), "the world is never blanked for them");
        (void)frame(&f, 0u);
    }
    feed(&f, &fed);
    drops += fed.zone_drops;
    until_whole(&f);
    CHECK(turns < 400, "it ends");
    CHECK(
        keeps == 110 && begins == 59,
        "the overlap less its ring kept, the rest sent (%d %d)",
        keeps,
        begins);
    CHECK(drops == 59, "and as many dropped (%d)", drops);
    for( int i = 0; i < n; i++ )
        CHECK(drawn_at(&f, next[i]), "element %d drawn where the scene has it", next[i]);
    CHECK(table_consistent(&f), "the zone table balances");

    /* A changed element of a zone that has not arrived goes with it; the
     * renderer that goes meanwhile takes its zones along, and the next one is
     * sent all that is there. */
    n = stream_begin(&f, 3216, ids, tiles);
    for( int i = 0; i < 60; i++ )
        ToriDraw_SceneStreamZoneArrived(f.scene, ToriDraw_SceneStreamNextZone(f.scene));
    feed(&f, &fed);
    ToriDraw_SceneRendererGone(f.scene);
    trspk_zone_drop_all(&f.bake);
    ToriDraw_SceneSetRetained(f.scene, true);
    ToriDraw_SceneReemitRendererLoads(f.scene);
    for( int i = 60; i < 169; i++ )
        ToriDraw_SceneStreamZoneArrived(f.scene, ToriDraw_SceneStreamNextZone(f.scene));
    feed(&f, &fed);
    for( turns = 0; !ToriDraw_SceneStreamTurn(f.scene, 6, 6, 4000) && turns < 400; turns++ )
    {
        (void)frame(&f, 0u);
        feed(&f, &fed);
    }
    feed(&f, &fed);
    until_whole(&f);
    CHECK(turns < 400, "it ends");
    for( int i = 0; i < n; i++ )
        CHECK(drawn_at(&f, ids[i]), "element %d drawn by the next renderer", ids[i]);
    CHECK(table_consistent(&f), "the zone table balances");
    frame_locked(false);
    fake_free(&f);
}

/* A teleport far away, then back: nothing kept either way (the first window's
 * zones went with the teleport), nothing stale left. */
static void
test_scene_away_and_back(void)
{
    struct Fake f;
    struct Feed fed;
    static int live[4000];
    int n;
    printf("TEST: scene, away and back -- nothing kept, nothing stale\n");
    fake_init(&f);
    frame_locked(true);
    (void)world_build_in_place(&f, 3208, 3200, 0, live, 4000);
    feed(&f, &fed);
    until_whole(&f);
    (void)world_build_in_place(&f, 6400, 6400, 0, live, 4000);
    feed(&f, &fed);
    CHECK(
        fed.zone_keeps == 0 && fed.zone_begins == 169 && fed.zone_drops == 169,
        "away: no overlap (%d %d %d)",
        fed.zone_keeps,
        fed.zone_begins,
        fed.zone_drops);
    until_whole(&f);
    n = world_build_in_place(&f, 3208, 3200, 0, live, 4000);
    feed(&f, &fed);
    CHECK(
        fed.zone_keeps == 0 && fed.zone_begins == 169,
        "back: every zone sent again (%d %d)",
        fed.zone_keeps,
        fed.zone_begins);
    until_whole(&f);
    for( int i = 0; i < n; i++ )
        CHECK(drawn_at(&f, live[i]), "element %d drawn after the round trip", live[i]);
    CHECK(
        f.bake.zones->high <= 169u + 169u,
        "the table holds no stale zone (%u slots)",
        f.bake.zones->high);
    CHECK(table_consistent(&f), "the zone table balances");
    CHECK(f.bake.zones->buffer_vertices * 16u <= trspk_zone_budget_bytes(&f.bake), "within the budget");
    frame_locked(false);
    fake_free(&f);
}

/* The largest window a scene sends (TORIDRAW_ZONE_WINDOW_MAX_SIDE: 64 zones,
 * a 512-tile editor or offline load) in place, and a 13 x 13 one's zones beside
 * it: the table holds both (TRSPK_ZONE_CAP), the present picks the window's
 * cells, and its loops run to the highest slot in use. */
static void
test_largest_window(void)
{
    struct Fake f;
    int const side = TORIDRAW_ZONE_WINDOW_MAX_SIDE;
    printf(
        "TEST: the largest window (%d x %d zones) in place and another beside it fit the table\n",
        side,
        side);
    CHECK(
        (uint32_t)(side * side + 13 * 13) <= TRSPK_ZONE_CAP,
        "the cap holds the largest window and another");
    fake_init(&f);
    frame_locked(true);
    send_window(&f, 1000, 1000, side, 1u, 1, 10u);
    trspk_zone_present(&f.bake, 1000, 1000, side);
    CHECK(f.last_present.zones == (uint32_t)(side * side), "every cell presented (%u)", f.last_present.zones);
    CHECK(f.bake.zones->high == (uint32_t)(side * side), "the loops' bound is the slots in use (%u)", f.bake.zones->high);
    for( int i = 0; i < 100 && trspk_bake_world_pending(&f.bake); i++ )
        (void)frame(&f, 0u);
    CHECK(!trspk_bake_world_pending(&f.bake), "whole");
    send_window(&f, 2000, 2000, 13, 2u, 1, 10u);
    CHECK(
        f.bake.zones->high == (uint32_t)(side * side + 169),
        "the next one beside it (%u)",
        f.bake.zones->high);
    drop_window(&f, 1000, 1000, side, 1u);
    trspk_zone_present(&f.bake, 2000, 2000, 13);
    CHECK(f.last_present.zones == 169u, "the next window presented (%u)", f.last_present.zones);
    CHECK(
        f.bake.zones->high <= (uint32_t)(side * side + 169),
        "dropped slots below its own stay free");
    frame_locked(false);
    fake_free(&f);
}

/* Every buffer is somebody's. */
static void
check_counts(
    struct Fake const* f,
    char const* when)
{
    struct TRSPK_ZoneTable const* table = f->bake.zones;
    uint64_t all = 0u;
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        uint64_t vertices = 0u;
        if( zone->state == TRSPK_ZONE_FREE )
            continue;
        for( uint32_t i = 0u; i < zone->part_count; i++ )
            vertices += trspk_zone_part(table, zone->parts[i])->buffer_vertices;
        CHECK(vertices == zone->buffer_vertices, "%s: a zone's vertices are its parts'", when);
        all += vertices;
    }
    for( uint32_t i = 0u; i < table->free_count; i++ )
        all += table->free_buffers[i].vertices;
    CHECK(all == table->buffer_vertices, "%s: every buffer is counted (%llu, %llu)", when, (unsigned long long)all,
        (unsigned long long)table->buffer_vertices);
}

/* The buffers over a session of streamed rebuilds of uneven zones, each window
 * all new: never more than the budget but for what is bound or in flight. */
static void
test_buffers_bounded(void)
{
    struct Fake f;
    uint32_t seed = 12345u;
    printf("TEST: zone buffers over 12 streamed rebuilds keep to the budget\n");
    fake_init(&f);
    frame_locked(true);
    for( int rebuild = 0; rebuild < 12; rebuild++ )
    {
        int const bx = rebuild * 3;
        if( rebuild > 0 )
            trspk_zone_present(&f.bake, bx, 0, 13);
        /* The next window: zones of 1 to 40 records of 50 to 600 faces. */
        for( int z = 0; z < 13; z++ )
            for( int x = 0; x < 13; x++ )
            {
                seed = seed * 1103515245u + 12345u;
                send_zone(
                    &f,
                    bx + x,
                    z,
                    (uint32_t)rebuild + 1u,
                    1 + (int)((seed >> 16) % 40u),
                    50u + (seed >> 8) % 550u);
                if( rebuild > 0 )
                    trspk_zone_join_window(&f.bake, bx + x, z, (uint32_t)rebuild + 1u);
            }
        if( rebuild == 0 )
            trspk_zone_present(&f.bake, bx, 0, 13);
        for( int i = 0; i < 400 && f.bake.zones->queue_count > 0u; i++ )
        {
            (void)frame(&f, 0u);
            check_counts(&f, "coming in");
        }
        if( rebuild > 0 )
            drop_window(&f, bx - 3, 0, 13, (uint32_t)rebuild);
        for( int i = 0; i < 50 && trspk_bake_world_pending(&f.bake); i++ )
            (void)frame(&f, 0u);
        for( int i = 0; i < 2 * (int)TRSPK_BAKE_FRAMES_IN_FLIGHT; i++ )
        {
            (void)frame(&f, 0u);
            check_counts(&f, "settled");
        }
        CHECK(!trspk_zone_over_budget(&f.bake), "rebuild %d: within the budget", rebuild);
    }
    printf("   peak %llu MB of buffers at 16 B, %u made, %u reused, %u deleted\n",
        (unsigned long long)(f.bake.zones->buffer_vertices_high * 16u >> 20), f.bake.zones->buffers_made,
        f.bake.zones->buffers_reused, f.bake.zones->buffers_deleted);
    CHECK(f.bake.zones->buffers_reused > 0u, "buffers are reused");
    frame_locked(false);
    fake_free(&f);
}

/* ---- GPU MEMORY: held zones -------------------------------------------------- */

static struct TRSPK_Zone const*
zone_or_null(
    struct Fake const* f,
    int x,
    int z,
    uint32_t tag)
{
    uint32_t const at = trspk_zone_named(f->bake.zones, x, z, tag);
    return at < TRSPK_ZONE_CAP ? trspk_zone_get(f->bake.zones, at) : NULL;
}

static void
run_frames(
    struct Fake* f,
    int count)
{
    for( int i = 0; i < count; i++ )
        (void)frame(f, 0u);
}

/* A zone that was unbound is found again as long as nobody needed its room. */
static void
test_held_zone_found_again(void)
{
    struct Fake f;
    struct TRSPK_ZoneTable const* table;
    int uploads;
    int baked;
    printf("TEST: an unbound zone keeps its buffers, and a ZONE_KEEP of its tag draws it again\n");
    fake_init(&f);
    frame_locked(true);
    table = f.bake.zones;
    send_window(&f, 0, 0, 2, 1u, 20, 300u);
    trspk_zone_present(&f.bake, 0, 0, 2);
    run_frames(&f, 4);
    uploads = f.uploads;
    baked = f.records_baked;
    trspk_zone_present(&f.bake, 1, 0, 2);
    trspk_zone_unbind(&f.bake, 0, 0, 1u);
    trspk_zone_unbind(&f.bake, 0, 1, 1u);
    CHECK(trspk_zone_find(table, element_of(0, 0, 3), 0, 0) < 0, "found by no draw");
    CHECK(trspk_zone_record(table, zone_or_null(&f, 0, 0, 1u)->records[3])->element_id < 0, "and names no element");
    CHECK(table->free_count == 0u && zone_or_null(&f, 0, 0, 1u)->buffer_vertices > 0u, "its buffers are its own");
    CHECK(!trspk_host_zone_held(0, 0, 1u), "not held for a game that has no elements for it");
    run_frames(&f, 700);
    CHECK(zone_or_null(&f, 0, 0, 1u) != NULL, "nobody needed the room");
    CHECK(!trspk_host_zone_claim(0, 0, 9u), "another version is not it");
    CHECK(trspk_host_zone_claim(0, 0, 1u), "claimed");
    trspk_zone_present(&f.bake, 0, 0, 2);
    keep_zone(&f, 0, 0, 1u, 20, 300u, NEXT_IDS);
    trspk_zone_join_window(&f.bake, 0, 0, 1u);
    CHECK(trspk_host_zone_held(0, 0, 1u), "up at once");
    CHECK(trspk_zone_find(table, element_of(0, 0, 3) + NEXT_IDS, 0, 0) >= 0, "by its new elements");
    /* A claim that comes to nothing. */
    CHECK(trspk_host_zone_claim(0, 1, 1u), "the other");
    trspk_zone_unbind(&f.bake, 0, 1, 1u);
    CHECK(!zone_or_null(&f, 0, 1, 1u)->claimed, "may go again");
    CHECK(f.uploads == uploads && f.records_baked == baked, "nothing was sent or baked for any of it");
    /* Dropped, or replaced by a newer one of its place, it is not found. */
    trspk_zone_drop(&f.bake, 0, 1, 1u);
    CHECK(!trspk_host_zone_claim(0, 1, 1u), "dropped");
    trspk_zone_unbind(&f.bake, 0, 0, 1u);
    send_zone(&f, 0, 0, 2u, 3, 10u);
    CHECK(!trspk_host_zone_claim(0, 0, 1u), "a newer one of its place was sent");
    /* Not whole, and nothing on the GPU: not held at all. */
    trspk_zone_unbind(&f.bake, 0, 0, 2u);
    CHECK(!zone_or_null(&f, 0, 0, 2u), "gone");
    /* A lost GPU holds nothing. */
    trspk_zone_unbind(&f.bake, 1, 0, 1u);
    trspk_bake_gpu_reset(&f.bake);
    CHECK(!trspk_host_zone_claim(1, 0, 1u) && zones_in(&f, TRSPK_ZONE_QUEUED) == 1, "lost");
    fake_free(&f);
}

/* Room is made by the farthest first, never by what is in use. */
static void
test_eviction_order(void)
{
    struct Fake f;
    printf("TEST: room is made by the held zone farthest from the player; dropped ones first\n");
    fake_init(&f);
    frame_locked(true);
    f.bake.caps.ahead_bytes = 8192u * 16u; /* one zone of 8,100 vertices beside the picture */
    trspk_zone_present(&f.bake, 0, 0, 12);
    for( int x = 0; x < 6; x++ )
    {
        send_zone(&f, x, 0, 1u, 9, 300u);
        trspk_zone_join_window(&f.bake, x, 0, 1u);
    }
    until_up(&f);
    run_frames(&f, 2);
    trspk_host_player(2, 0);
    /* All six are bound: nothing may go for a seventh. */
    send_zone(&f, 6, 0, 1u, 9, 300u);
    trspk_zone_join_window(&f.bake, 6, 0, 1u);
    until_up(&f);
    CHECK(f.bake.zones->zones_evicted == 0u && zones_in(&f, TRSPK_ZONE_UPLOADED) == 7, "none in use goes");
    /* 0, 3, 4 and 5 are held: from the player's 2 the farthest is 5, then 4 or
     * 0, whose turn is not before the frames in flight are over. */
    trspk_zone_unbind(&f.bake, 0, 0, 1u);
    trspk_zone_unbind(&f.bake, 3, 0, 1u);
    trspk_zone_unbind(&f.bake, 4, 0, 1u);
    trspk_zone_unbind(&f.bake, 5, 0, 1u);
    CHECK(trspk_host_zone_claim(0, 0, 1u), "0 is asked for");
    f.bake.zones->picture_vertices = 6u * 8192u; /* what 7 and one more came to */
    {
        int const made = f.buffers_made;
        run_frames(&f, (int)TRSPK_BAKE_FRAMES_IN_FLIGHT + 1);
        send_zone(&f, 7, 0, 1u, 9, 300u);
        trspk_zone_join_window(&f.bake, 7, 0, 1u);
        until_up(&f);
        CHECK(!zone_or_null(&f, 5, 0, 1u), "5 went");
        CHECK(zone_or_null(&f, 0, 0, 1u) && zone_or_null(&f, 3, 0, 1u) && zone_or_null(&f, 4, 0, 1u), "alone");
        CHECK(f.buffers_made == made, "and its buffer was taken");
        send_zone(&f, 8, 0, 1u, 9, 300u);
        trspk_zone_join_window(&f.bake, 8, 0, 1u);
        trspk_zone_drop(&f.bake, 3, 0, 1u);
        until_up(&f);
        CHECK(!zone_or_null(&f, 3, 0, 1u) && zone_or_null(&f, 4, 0, 1u), "the dropped one before the farther one");
        send_zone(&f, 9, 0, 1u, 9, 300u);
        trspk_zone_join_window(&f.bake, 9, 0, 1u);
        send_zone(&f, 10, 0, 1u, 9, 300u);
        trspk_zone_join_window(&f.bake, 10, 0, 1u);
        until_up(&f);
        CHECK(!zone_or_null(&f, 4, 0, 1u) && zone_or_null(&f, 0, 0, 1u), "and never the one asked for");
    }
    /* In flight: drawn this frame, held at once, it stays though room is
     * needed. */
    f.bake.zones->picture_vertices = 0u;
    f.bake.caps.ahead_bytes = 1u;
    (void)frame(&f, 0u);
    trspk_zone_unbind(&f.bake, 10, 0, 1u);
    send_zone(&f, 11, 0, 1u, 9, 300u);
    trspk_zone_join_window(&f.bake, 11, 0, 1u);
    (void)frame(&f, 0u);
    CHECK(zone_or_null(&f, 10, 0, 1u) != NULL, "a frame in flight may read it");
    run_frames(&f, 2 * (int)TRSPK_BAKE_FRAMES_IN_FLIGHT);
    CHECK(!zone_or_null(&f, 10, 0, 1u), "and after them it goes: the zones are over their budget");
    fake_free(&f);
}

/* A game that decides itself: what it asks for is done, in its order, and
 * nothing else is. */
static void
test_the_game_decides(void)
{
    struct Fake f;
    struct TRSPK_ZonePart const* parts;
    uint32_t const losses = trspk_host_losses();
    int count;
    int baked = 0;
    printf("TEST: the game's own calls -- parts, bake, buffer, send; the bake's step keeps out\n");
    fake_init(&f);
    frame_locked(true);
    trspk_zone_present(&f.bake, 0, 0, 4);
    (void)frame(&f, 0u);
    CHECK(trspk_host_streams() && trspk_host_losses() == losses + 1u, "a renderer drew first: another");
    CHECK(trspk_host_zone_parts(1, 1, 1u, &parts) == -1, "not there yet");
    send_zone(&f, 1, 1, 1u, 20, 300u);
    trspk_zone_join_window(&f.bake, 1, 1, 1u);
    count = trspk_host_zone_parts(1, 1, 1u, &parts);
    CHECK(count == 3 && parts[0].vertices == 8100u && parts[2].bytes == 1800u * 16u, "three parts (%d)", count);
    run_frames(&f, 3);
    CHECK(f.records_baked == 0 && !trspk_bake_host_waits(), "nobody bakes it unasked");
    for( int p = 0; p < count; p++ )
    {
        for( uint32_t from = 0u; from < parts[p].vertices; from += 2000u )
        {
            uint32_t const left = parts[p].vertices - from;
            trspk_host_zone_bake(1, 1, 1u, p, from, left < 2000u ? left : 2000u);
            /* A record belongs to the piece it begins in. */
            baked = (int)(p * 9 + (from + (left < 2000u ? left : 2000u) + 899u) / 900u);
            CHECK(f.records_baked == baked, "the records that begin there (%d, %d)", f.records_baked, baked);
            (void)frame(&f, 0u);
        }
        f.refuse_buffers = p == 1;
        if( p == 1 )
        {
            CHECK(!trspk_host_zone_buffer(1, 1, 1u, p), "refused");
            f.refuse_buffers = false;
        }
        CHECK(trspk_host_zone_buffer(1, 1, 1u, p), "a buffer");
        CHECK(!trspk_host_zone_held(1, 1, 1u), "not up");
        f.refuse_uploads = p == 1;
        if( p == 1 )
        {
            CHECK(!trspk_host_zone_send(1, 1, 1u, p), "refused");
            f.refuse_uploads = false;
        }
        CHECK(trspk_host_zone_send(1, 1, 1u, p), "sent");
    }
    CHECK(f.records_baked == 20 && f.uploads == 3, "once each");
    CHECK(trspk_host_zone_held(1, 1, 1u) && frame(&f, 0u) == 0, "and drawn");
    /* A lost GPU: no blank window, and the same again. */
    trspk_bake_gpu_reset(&f.bake);
    CHECK(trspk_host_losses() == losses + 2u, "said");
    CHECK(!trspk_bake_world_pending(&f.bake), "the game says what is shown");
    run_frames(&f, 3);
    CHECK(f.uploads == 3 && !trspk_host_zone_held(1, 1, 1u), "nobody sends it unasked");
    count = trspk_host_zone_parts(1, 1, 1u, &parts);
    for( int p = 0; p < count; p++ )
    {
        trspk_host_zone_bake(1, 1, 1u, p, 0u, parts[p].vertices);
        CHECK(trspk_host_zone_buffer(1, 1, 1u, p) && trspk_host_zone_send(1, 1, 1u, p), "again");
    }
    CHECK(trspk_host_zone_held(1, 1, 1u), "up");
    /* Given up part way, and the scratch is another's. */
    send_zone(&f, 2, 1, 1u, 20, 300u);
    trspk_zone_join_window(&f.bake, 2, 1, 1u);
    count = trspk_host_zone_parts(2, 1, 1u, &parts);
    trspk_host_zone_bake(2, 1, 1u, 0, 0u, 3000u);
    trspk_zone_unbind(&f.bake, 2, 1, 1u);
    send_zone(&f, 3, 1, 1u, 1, 300u);
    trspk_zone_join_window(&f.bake, 3, 1, 1u);
    count = trspk_host_zone_parts(3, 1, 1u, &parts);
    trspk_host_zone_bake(3, 1, 1u, 0, 0u, parts[0].vertices);
    CHECK(count == 1 && trspk_host_zone_buffer(3, 1, 1u, 0) && trspk_host_zone_send(3, 1, 1u, 0), "clean");
    fake_free(&f);
}

/* The records of a tile go together, whatever order they came in: the ground of
 * every tile, then what stands on it. */
static void
test_cut_by_tile(void)
{
    struct Fake f;
    struct TRSPK_Zone const* zone;
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    int seen[192] = { 0 };
    int parts_of_tile = 0;
    printf("TEST: a zone is cut by tile, not in the order its records came\n");
    fake_init(&f);
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    trspk_zone_begin(&f.bake, 1, 1, 1u);
    for( int i = 0; i < 192; i++ )
    {
        position.x = 64 + 128 * (i % 8);
        position.z = 64 + 128 * (i / 8 % 8);
        /* One stands over the zone's edge, as a large loc's middle may. */
        if( i == 135 )
            position.x += 128;
        trspk_zone_add(&f.bake, 1, 1, i, 0, 0, 300u, model, &position);
    }
    trspk_zone_end(&f.bake, 1, 1);
    zone = &f.bake.zones->zones[0];
    CHECK(zone->part_count == 8u, "27 records of 300 a part (%u)", zone->part_count);
    for( uint32_t p = 0u; p < zone->part_count; p++ )
    {
        struct TRSPK_Part const* part = trspk_zone_part(f.bake.zones, zone->parts[p]);
        for( uint32_t i = part->first_record; i < part->first_record + part->record_count; i++ )
        {
            CHECK(trspk_zone_record(f.bake.zones, zone->cut[i])->part == zone->parts[p], "each knows its part");
            seen[trspk_zone_record(f.bake.zones, zone->cut[i])->element_id]++;
        }
    }
    for( int i = 0; i < 192; i++ )
        CHECK(seen[i] == 1, "each is in one part, once");
    for( int t = 0; t < 64; t++ )
    {
        uint32_t const a = trspk_zone_record(f.bake.zones, zone->records[t])->part;
        uint32_t const b = trspk_zone_record(f.bake.zones, zone->records[t + 64])->part;
        uint32_t const c = trspk_zone_record(f.bake.zones, zone->records[t + 128])->part;
        parts_of_tile += 1 + (b != a) + (c != b);
    }
    CHECK(parts_of_tile <= 64 + 7, "a tile is in two parts only where one ends (%d over 64 tiles)", parts_of_tile);
    fake_free(&f);
}

/* Any order of what a game does: zones begun, unbound, dropped, claimed and
 * kept, windows, losses. What is bound is up or on its way, never evicted; what
 * is found again has the buffers it had. */
enum
{
    ANY_ZONES = 400
};

struct AnyZone
{
    int x;
    int z;
    uint32_t tag;
    int records;
    uint32_t faces;
    bool bound;
    bool held;
    bool dropped;
    int ids;
    uint32_t buffer; /* its first, once up */
};

static void
test_any_order(uint64_t seed)
{
    static struct Fake f;
    static struct AnyZone zones[ANY_ZONES];
    int count = 0;
    int at = 50;
    uint32_t tag = 0u;
    int next_ids = 0;
    uint64_t rng = seed * 0x9e3779b97f4a7c15ull + 1u;
#define ANY(n) ((int)((rng = rng * 6364136223846793005ull + 1442695040888963407ull, rng >> 33) % (uint64_t)(n)))
    fake_init(&f);
    frame_locked(ANY(2));
    f.sixteenths_us_per_vertex = 1u;
    f.bake.caps.ahead_bytes = (uint64_t)(1 + ANY(64)) << 16;
    trspk_zone_present(&f.bake, at, at, 5);
    for( int step = 0; step < 300; step++ )
    {
        int const roll = ANY(100);
        if( roll < 10 )
        {
            at += ANY(5) - 2;
            trspk_zone_present(&f.bake, at, at, 5);
            trspk_host_player(at + 2, at + 2);
            /* What left the window is unbound or dropped. */
            for( int i = 0; i < count; i++ )
                if( zones[i].bound && (zones[i].x < at || zones[i].z < at || zones[i].x >= at + 5 || zones[i].z >= at + 5) )
                {
                    zones[i].bound = false;
                    if( ANY(4) == 0 )
                    {
                        trspk_zone_drop(&f.bake, zones[i].x, zones[i].z, zones[i].tag);
                        zones[i].dropped = true;
                    }
                    else
                    {
                        zones[i].held = true;
                        trspk_zone_unbind(&f.bake, zones[i].x, zones[i].z, zones[i].tag);
                    }
                }
        }
        else if( roll < 60 && count < ANY_ZONES )
        {
            /* One of the window, found again if it is there. */
            int const x = at + ANY(5);
            int const z = at + ANY(5);
            int found = -1;
            bool taken = false;
            for( int i = 0; i < count; i++ )
            {
                if( zones[i].x != x || zones[i].z != z )
                    continue;
                taken |= zones[i].bound;
                if( zones[i].held && trspk_host_zone_claim(x, z, zones[i].tag) )
                    found = i;
            }
            if( taken && found < 0 && ANY(3) )
                continue;
            if( found >= 0 )
            {
                struct AnyZone* zone = &zones[found];
                if( ANY(6) == 0 )
                {
                    trspk_zone_unbind(&f.bake, x, z, zone->tag);
                    continue;
                }
                CHECK(buffer_of(&f, zone_or_null(&f, x, z, zone->tag), 0u) == zone->buffer, "the buffer it had");
                zone->ids = ++next_ids * 4096;
                {
                    struct ToriDraw_ZoneKeepEntry keep[64];
                    memset(keep, 0, sizeof(keep));
                    for( int i = 0; i < zone->records; i++ )
                    {
                        keep[i].element_id = zone->ids + i;
                        keep[i].face_count = (int)zone->faces;
                    }
                    trspk_zone_keep(&f.bake, x, z, zone->tag, keep, zone->records);
                    trspk_zone_join_window(&f.bake, x, z, zone->tag);
                }
                zone->bound = true;
                zone->held = false;
                CHECK(trspk_zone_find(f.bake.zones, zone->ids, 0, 0) >= 0, "drawn by its new elements");
                CHECK(trspk_host_zone_held(x, z, zone->tag), "up at once");
            }
            else
            {
                struct AnyZone* zone = &zones[count++];
                struct ToriDraw_ModelHandle model;
                struct ToriDraw_Position position;
                memset(&model, 0, sizeof(model));
                memset(&position, 0, sizeof(position));
                int const records = ANY(40);
                int const large = ANY(12) == 0;
                uint32_t const faces = (uint32_t)(1 + ANY(large ? 9000 : 500));
                *zone = (struct AnyZone){ .x = x, .z = z, .tag = ++tag, .records = records, .faces = faces,
                    .bound = true, .ids = ++next_ids * 4096 };
                for( int i = 0; i < count - 1; i++ )
                    if( zones[i].x == x && zones[i].z == z && zones[i].held )
                        zones[i].held = false; /* not what is there now */
                trspk_zone_begin(&f.bake, x, z, zone->tag);
                for( int i = 0; i < zone->records; i++ )
                    trspk_zone_add(&f.bake, x, z, zone->ids + i, 0, 0, zone->faces * 3u, model, &position);
                trspk_zone_end(&f.bake, x, z);
                trspk_zone_join_window(&f.bake, x, z, zone->tag);
            }
        }
        else if( roll < 62 )
        {
            trspk_bake_gpu_reset(&f.bake);
            for( int i = 0; i < count; i++ )
            {
                zones[i].held = false;
                zones[i].buffer = 0u;
            }
        }
        else
        {
            f.refuse_uploads = ANY(20) == 0;
            f.refuse_buffers = ANY(20) == 0;
            (void)frame(&f, (uint64_t)ANY(9000));
            check_counts(&f, "any order");
        }
        for( int i = 0; i < count; i++ )
        {
            struct TRSPK_Zone const* zone = zone_or_null(&f, zones[i].x, zones[i].z, zones[i].tag);
            CHECK(zone || !zones[i].bound, "a bound zone is there");
            CHECK(!zone || zone->bound == zones[i].bound, "and is bound");
            if( zone && zones[i].bound && zone->state == TRSPK_ZONE_UPLOADED )
                zones[i].buffer = buffer_of(&f, zone, 0u);
        }
    }
    f.refuse_uploads = false;
    f.refuse_buffers = false;
    for( int i = 0; i < 600 && f.bake.zones->queue_count > 0u; i++ )
        (void)frame(&f, 0u);
    CHECK(f.bake.zones->queue_count == 0u, "seed %llu: all up", (unsigned long long)seed);
    trspk_zone_drop_all(&f.bake);
    CHECK(f.bake.zones->live_records == 0u, "nothing left");
    for( uint32_t p = 0u; p < f.bake.zones->part_count; p++ )
        CHECK(trspk_zone_part(f.bake.zones, p)->zone == TRSPK_ZONE_CAP, "no part left");
#undef ANY
    frame_locked(false);
    fake_free(&f);
}

/* ---- THE CHUNKED BAKE ------------------------------------------------------ */

/* One frame-locked zone of 100 records of 4,500 vertices (450,000): past the
 * in-place count and its overrun (262,144 + 65,536), so it is baked over two
 * frames. Returns the records baked in the first. */
static uint32_t
chunk_first_frame(
    struct Fake* f,
    uint64_t clock_jump)
{
    fake_init(f);
    frame_locked(true);
    send_zone(f, 9, 9, 1u, 100, 1500u);
    trspk_zone_present(&f->bake, 9, 9, 1);
    f->now += clock_jump; /* the wall clock is not the plan's */
    (void)frame(f, 0u);
    return f->bake.zones->baking_next;
}

static void
test_chunked_locked(void)
{
    static struct Fake f;
    static struct Fake g;
    struct TRSPK_ZoneTable const* table;
    uint32_t first;
    int held;
    printf("TEST: chunked bake, frame locked -- a zone past a frame's count is split by counts\n");
    first = chunk_first_frame(&f, 0u);
    table = f.bake.zones;
    /* 72 records are 324,000 < 327,680: the 73rd starts and runs over. */
    CHECK(first == 73u, "the first frame bakes 73 records: the count and its overrun, by counts (%u)", first);
    CHECK(table->baking == 0u && zones_in(&f, TRSPK_ZONE_QUEUED) == 1, "the zone is under way, still queued");
    CHECK(f.uploads == 73 && table->zones[0].parts_up == 73u, "each record a part, sent as it is baked (%d)", f.uploads);
    CHECK(f.records_baked == 73, "the lane baked each record once (%d)", f.records_baked);
    held = frame(&f, 0u);
    CHECK(held == 100, "every record still held in the frame it completes (drawn from the next)");
    CHECK(f.uploads == 100 && f.records_baked == 100, "the rest the next frame (%d, %d)", f.uploads,
        f.records_baked);
    CHECK(table->zones_chunked == 1u && table->baking == TRSPK_ZONE_CAP, "counted as chunked, none under way");
    CHECK(table->zones[0].used_vertices == 100u * 4500u, "all of it");
    CHECK(frame(&f, 0u) == 0, "drawn once up");
    /* Another run, its wall clock elsewhere: the same split. */
    CHECK(chunk_first_frame(&g, 987654321u) == first, "the split is a function of counts, not the clock");
    fake_free(&f);
    fake_free(&g);
    /* A zone that ends within the overrun is not split: 60 records (270,000)
     * from a fresh count of 262,144. */
    fake_init(&f);
    frame_locked(true);
    send_zone(&f, 9, 9, 1u, 60, 1500u);
    trspk_zone_present(&f.bake, 9, 9, 1);
    (void)frame(&f, 0u);
    CHECK(f.uploads == 60 && f.bake.zones->zones_chunked == 0u, "a zone within the overrun is baked whole, as before");
    fake_free(&f);
}

static void
test_chunked_dropped(void)
{
    struct Fake f;
    int callbacks;
    int uploads;
    printf("TEST: chunked bake -- a zone dropped part way is given up, nothing leaks, the next starts clean\n");
    (void)chunk_first_frame(&f, 0u);
    send_zone(&f, 10, 9, 2u, 4, 100u);
    trspk_zone_present(&f.bake, 9, 9, 2);
    callbacks = f.dropped_callbacks;
    uploads = f.uploads;
    trspk_zone_drop(&f.bake, 9, 9, 1u);
    CHECK(f.dropped_callbacks == callbacks + 1, "the lane hears it (what it keyed by the baked records goes)");
    CHECK(f.bake.zones->baking == TRSPK_ZONE_CAP && f.bake.zones->bakes_abandoned == 1u, "the bake is given up");
    CHECK(f.bake.zones->live_records == 4u, "its records went (%u left: the other zone's)", f.bake.zones->live_records);
    (void)frame(&f, 0u);
    (void)frame(&f, 0u);
    CHECK(f.uploads == uploads + 1, "the next zone baked and sent alone (%d uploads)", f.uploads - uploads);
    CHECK(
        f.bake.zones->scratch->vertex_count == 4u * 300u,
        "from a clean scratch (%u)",
        f.bake.zones->scratch->vertex_count);
    fake_free(&f);
}

static void
test_chunked_gpu_reset(void)
{
    struct Fake f;
    int baked;
    printf("TEST: chunked bake -- a GPU reset part way bakes the zone again from its first record\n");
    (void)chunk_first_frame(&f, 0u);
    baked = f.records_baked;
    trspk_bake_gpu_reset(&f.bake);
    CHECK(f.bake.zones->baking == TRSPK_ZONE_CAP, "the bake under way is given up");
    CHECK(zones_in(&f, TRSPK_ZONE_QUEUED) == 1, "the zone is queued");
    while( trspk_bake_world_pending(&f.bake) && f.bake.frame_serial < 20u )
        (void)frame(&f, 0u);
    CHECK(f.records_baked == baked + 100, "every record baked again (%d)", f.records_baked - baked);
    CHECK(f.uploads == 173, "and every part sent again (%d)", f.uploads);
    fake_free(&f);
}

static void
test_chunked_kept(void)
{
    struct Fake f;
    struct ToriDraw_ZoneKeepEntry keep[100];
    int callbacks;
    int baked;
    printf("TEST: chunked bake -- a zone kept part way starts again from its first record\n");
    (void)chunk_first_frame(&f, 0u);
    trspk_zone_world_clear(&f.bake, false);
    memset(keep, 0, sizeof(keep));
    for( int i = 0; i < 100; i++ )
    {
        keep[i].element_id = 500000 + i;
        keep[i].face_count = 1500;
    }
    callbacks = f.dropped_callbacks;
    baked = f.records_baked;
    trspk_zone_keep(&f.bake, 9, 9, 1u, keep, 100);
    CHECK(f.dropped_callbacks == callbacks + 1 && f.bake.zones->baking == TRSPK_ZONE_CAP,
        "given up, the lane told");
    trspk_zone_present(&f.bake, 9, 9, 1);
    while( trspk_bake_world_pending(&f.bake) && f.bake.frame_serial < 20u )
        (void)frame(&f, 0u);
    CHECK(f.records_baked == baked + 100 && f.uploads == 173, "baked whole again under the new ids (%d)",
        f.records_baked - baked);
    CHECK(trspk_zone_find(f.bake.zones, 500042, 0, 0) >= 0, "drawn by the new ids");
    fake_free(&f);
}

static void
test_chunked_refused(void)
{
    struct Fake f;
    printf("TEST: chunked bake -- a refused buffer keeps the baked zone; its upload is asked again, not its bake\n");
    fake_init(&f);
    frame_locked(true);
    send_zone(&f, 9, 9, 1u, 10, 100u);
    trspk_zone_present(&f.bake, 9, 9, 1);
    f.refuse_buffers = true;
    (void)frame(&f, 0u);
    CHECK(f.records_baked == 10 && f.uploads == 0 && f.bake.zones->baking == 0u, "baked, not sent");
    f.refuse_buffers = false;
    (void)frame(&f, 0u);
    CHECK(f.records_baked == 10 && f.uploads == 1 && !trspk_bake_world_pending(&f.bake),
        "sent the next frame, not baked again (%d)", f.records_baked);
    fake_free(&f);
}

/* ---- GPU MEMORY: the free buffers -------------------------------------------------- */

/* Up, presented, a few frames drawn. */
static void
settle(struct Fake* f)
{
    for( int i = 0; i < 40 && trspk_bake_world_pending(&f->bake); i++ )
        (void)frame(f, 0u);
    for( int i = 0; i < 2 * (int)TRSPK_BAKE_FRAMES_IN_FLIGHT; i++ )
        (void)frame(f, 0u);
}

/* The class of the buffer the presented zone holds (one zone presented). */
static uint32_t
presented_class(struct Fake const* f)
{
    for( uint32_t z = 0u; z < f->bake.zones->high; z++ )
        if( f->bake.zones->zones[z].presented && f->bake.zones->zones[z].buffer_vertices > 0u )
            return f->bake.zones->zones[z].buffer_vertices;
    return 0u;
}

/* A one-zone window at (x, z) presented, up and drawn. */
static void
present_alone(
    struct Fake* f,
    int x,
    int z)
{
    trspk_zone_present(&f->bake, x, z, 1);
    settle(f);
}

/* A zone that joins a window with nothing in it, and is up. */
static void
send_joined(
    struct Fake* f,
    int x,
    int z,
    uint32_t tag,
    int records,
    uint32_t faces)
{
    trspk_zone_present(&f->bake, x, z, 1);
    join_window(f, x, z, 1, tag, records, faces);
    until_up(f);
}

static void
test_pool_classes(void)
{
    struct Fake f;
    int made;
    printf("TEST: the pool -- a free buffer a class up is taken, two classes up is not; one in flight never\n");
    fake_init(&f);
    frame_locked(true);
    /* 1,200 vertices: class 1,280. Up, drawn, then off the window and
     * dropped: free. */
    send_zone(&f, 1, 1, 1u, 4, 100u);
    present_alone(&f, 1, 1);
    CHECK(presented_class(&f) == 1280u, "class 1,280 (%u)", presented_class(&f));
    present_alone(&f, 50, 50);
    trspk_zone_drop(&f.bake, 1, 1, 1u);
    settle(&f);
    CHECK(f.bake.zones->free_count == 1u, "on the free list");
    /* 900 vertices (class 1,024): the 1,280 one class up is taken. */
    made = f.buffers_made;
    send_joined(&f, 2, 2, 2u, 3, 100u);
    present_alone(&f, 2, 2);
    CHECK(f.buffers_made == made && f.bake.zones->buffers_reused_up == 1u && f.bake.zones->free_count == 0u,
        "a class up is reused (%u up)", f.bake.zones->buffers_reused_up);
    CHECK(presented_class(&f) == 1280u, "the zone holds the buffer's own class (%u)", presented_class(&f));
    /* 1,500 vertices (1,536): the free 1,280 is smaller, not taken. */
    present_alone(&f, 60, 60);
    trspk_zone_drop(&f.bake, 2, 2, 2u);
    settle(&f);
    send_joined(&f, 3, 3, 3u, 5, 100u);
    present_alone(&f, 3, 3);
    CHECK(f.buffers_made == made + 1 && f.bake.zones->free_count == 1u, "a smaller class is not taken");
    present_alone(&f, 70, 70);
    trspk_zone_drop(&f.bake, 3, 3, 3u);
    settle(&f);
    CHECK(f.bake.zones->free_count == 2u, "1,280 and 1,536 free (%u)", f.bake.zones->free_count);
    /* 999 vertices (1,024): the 1,280 (one up), not the 1,536 (two up). */
    made = f.buffers_made;
    send_joined(&f, 4, 4, 4u, 3, 111u);
    present_alone(&f, 4, 4);
    CHECK(f.buffers_made == made && presented_class(&f) == 1280u, "the one class up is taken (%u)",
        presented_class(&f));
    send_joined(&f, 5, 5, 5u, 3, 111u);
    present_alone(&f, 5, 5);
    CHECK(f.buffers_made == made + 1 && presented_class(&f) == 1024u,
        "two classes up is not: a new one (%d made, class %u)", f.buffers_made - made, presented_class(&f));
    /* In flight: the zone drawn this frame, dropped, is not taken by the
     * next zone baked in the frames after (its class, free otherwise). */
    {
        uint32_t buffer = 0u;
        for( uint32_t z = 0u; z < f.bake.zones->high; z++ )
            if( f.bake.zones->zones[z].presented )
                buffer = buffer_of(&f, &f.bake.zones->zones[z], 0u);
        made = f.buffers_made;
        (void)frame(&f, 0u);
        send_zone(&f, 6, 6, 6u, 3, 111u);
        trspk_zone_present(&f.bake, 6, 6, 1);
        trspk_zone_drop(&f.bake, 5, 5, 5u);
        (void)frame(&f, 0u);
        CHECK(f.buffers_made == made + 1, "a buffer a frame in flight may read is not reused");
        for( uint32_t z = 0u; z < f.bake.zones->high; z++ )
            if( f.bake.zones->zones[z].presented )
                CHECK(buffer_of(&f, &f.bake.zones->zones[z], 0u) != buffer, "a new one");
    }
    fake_free(&f);
}

/* Walk rebuilds of uneven zones, the window moving three columns: a
 * rebuild after the first takes its new zones' buffers off the free list
 * (mostly), across a quiet period between rebuilds too, within the budget. */
static uint32_t
pool_walk(
    struct Fake* f,
    bool low_memory,
    uint32_t quiet_frames,
    uint32_t* out_made_last,
    uint32_t* out_reused_last)
{
    uint32_t made_before = 0u;
    uint32_t reused_before = 0u;
    struct TRSPK_BakeBackend backend = f->bake.backend;
    struct TRSPK_BakeCaps caps = f->bake.caps;
    trspk_bake_pool_release(&f->bake);
    trspk_bake_free(&f->bake);
    caps.low_memory = low_memory;
    backend.ctx = f;
    trspk_bake_init(&f->bake, &backend, caps);
    frame_locked(true);
    for( int rebuild = 0; rebuild < 8; rebuild++ )
    {
        int const bx = rebuild * 3;
        made_before = f->bake.zones->buffers_made;
        reused_before = f->bake.zones->buffers_reused;
        if( rebuild > 0 )
            trspk_zone_present(&f->bake, bx, 0, 13);
        for( int z = 0; z < 13; z++ )
            for( int x = 0; x < 13; x++ )
            {
                /* A zone's size is its coordinate's; each coordinate is sent
                 * once (the window only moves east), under tag 1. */
                uint32_t const h = (uint32_t)((bx + x) * 7919 + z * 104729) * 2654435761u;
                int const records = 1 + (int)((h >> 16) % 40u);
                uint32_t const faces = 50u + (h >> 8) % 550u;
                if( rebuild > 0 && x < 10 )
                    keep_zone(f, bx + x, z, 1u, records, faces, 0);
                else
                    send_zone(f, bx + x, z, 1u, records, faces);
                if( rebuild > 0 )
                    trspk_zone_join_window(&f->bake, bx + x, z, 1u);
            }
        if( rebuild == 0 )
            trspk_zone_present(&f->bake, bx, 0, 13);
        until_up(f);
        if( rebuild > 0 )
        {
            /* The columns that left the window. */
            for( int x = bx - 3; x < bx; x++ )
                for( int z = 0; z < 13; z++ )
                    trspk_zone_drop(&f->bake, x, z, 1u);
        }
        settle(f);
        check_counts(f, "a walk");
        for( uint32_t i = 0u; i < quiet_frames; i++ )
            (void)frame(f, 0u);
    }
    *out_made_last = f->bake.zones->buffers_made - made_before;
    *out_reused_last = f->bake.zones->buffers_reused - reused_before;
    return f->bake.zones->free_count;
}

static void
test_pool_walk(void)
{
    static struct Fake f;
    uint32_t made;
    uint32_t reused;
    printf("TEST: the pool over walk rebuilds -- new zones take the last walk's dropped buffers, quiet or not\n");
    fake_init(&f);
    (void)pool_walk(&f, false, 0u, &made, &reused);
    printf("   back to back: last rebuild made %u, reused %u (%u up in all)\n", made, reused,
        f.bake.zones->buffers_reused_up);
    CHECK(reused > made, "most of a rebuild's buffers are reused (%u reused, %u made)", reused, made);
    (void)pool_walk(&f, false, TRSPK_BAKE_POOL_QUIET_FRAMES + 10u, &made, &reused);
    printf("   a quiet period between: last rebuild made %u, reused %u\n", made, reused);
    CHECK(reused > made, "across the quiet period too (%u reused, %u made)", reused, made);
    (void)pool_walk(&f, true, 0u, &made, &reused);
    printf("   low memory: last rebuild made %u, reused %u\n", made, reused);
    frame_locked(false);
    fake_free(&f);
}


/* A window built in place whose zones fit no free buffer is paid for out of
 * them, once the budget is reached: it does not grow on top of what is free. */
static void
test_pool_in_place(void)
{
    static struct Fake f;
    printf("TEST: the pool -- a build in place spends the free buffers, it does not grow on top of them\n");
    fake_init(&f);
    frame_locked(true);
    f.bake.caps.ahead_bytes = 9u * 1280u * 16u;
    send_window(&f, 0, 0, 3, 1u, 4, 100u); /* nine zones of 1,200 vertices: class 1,280 */
    trspk_zone_present(&f.bake, 0, 0, 3);
    settle(&f);
    /* A walk: the next window's zones join it, the first ones' dropped. */
    trspk_zone_present(&f.bake, 10, 0, 3);
    join_window(&f, 10, 0, 3, 1u, 4, 100u);
    until_up(&f);
    drop_window(&f, 0, 0, 3, 1u);
    settle(&f);
    CHECK(f.bake.zones->free_vertices == 9u * 1280u, "the walk's drops are free (%llu)",
        (unsigned long long)f.bake.zones->free_vertices);
    f.bake.zones->buffer_vertices_high = f.bake.zones->buffer_vertices;
    /* Nine zones of 1,500 vertices (class 1,536: no free buffer fits),
     * presented before they are up; the drawn window's zones dropped. */
    send_window(&f, 20, 20, 3, 2u, 5, 100u);
    trspk_zone_present(&f.bake, 20, 20, 3);
    drop_window(&f, 10, 0, 3, 1u);
    settle(&f);
    CHECK(!trspk_bake_world_pending(&f.bake), "the window is up");
    CHECK(f.bake.zones->buffer_vertices_high <= 9u * 1280u + 9u * 1536u,
        "never more than the window that was drawn and the new one (%llu)",
        (unsigned long long)f.bake.zones->buffer_vertices_high);
    frame_locked(false);
    fake_free(&f);
}

/* Past the lane's GPU cap a new buffer is paid for out of the free list. */
static void
test_pool_gpu_cap(void)
{
    struct Fake f;
    printf("TEST: the pool -- a new buffer past the lane's GPU cap deletes free buffers first\n");
    fake_init(&f);
    frame_locked(true);
    /* Two 2,048-vertex zones up, then dropped: 4,096 free. */
    send_window(&f, 0, 0, 2, 1u, 1, 682u);
    trspk_zone_present(&f.bake, 0, 0, 2);
    settle(&f);
    trspk_zone_present(&f.bake, 40, 40, 1);
    drop_window(&f, 0, 0, 2, 1u);
    settle(&f);
    CHECK(f.bake.zones->free_count == 4u, "four free (%u)", f.bake.zones->free_count);
    /* The cap: what the table holds now and one more 4,096 class. */
    f.bake.caps.gpu_world_cap_bytes = (f.bake.zones->buffer_vertices + 2048u) * 16u;
    send_zone(&f, 41, 41, 2u, 1, 1365u); /* 4,095 vertices: class 4,096, nothing free fits */
    trspk_zone_present(&f.bake, 41, 41, 1);
    settle(&f);
    CHECK(f.bake.zones->buffer_vertices * 16u <= f.bake.caps.gpu_world_cap_bytes,
        "within the cap (%llu of %llu)", (unsigned long long)(f.bake.zones->buffer_vertices * 16u),
        (unsigned long long)f.bake.caps.gpu_world_cap_bytes);
    CHECK(f.bake.zones->free_count < 4u, "paid for out of the free list (%u left)", f.bake.zones->free_count);
    fake_free(&f);
}


/* ---- THE ANCHOR -------------------------------------------------------------- */

/* A retained pose of an element at world zone (x, z), baked and then drawn: where
 * it is in the window that is presented when it is drawn. */
static int
drawn_from(
    struct Fake const* f,
    int baked_x)
{
    int x;
    int z;
    trspk_retained_origin(f->bake.zones, &x, &z);
    return baked_x + x;
}

static void
test_anchor(void)
{
    struct Fake f;
    struct TRSPK_AnimTracks tracks;
    struct TRSPK_ZoneOriginCache cache;
    struct ToriDraw_Position at;
    int const model = 0;
    int const animation = 0;
    int baked;
    int x;
    int z;
    printf("TEST: the anchor -- a present moves the retained group's origin; far away, its poses go\n");
    fake_init(&f);
    memset(&tracks, 0, sizeof(tracks));
    memset(&cache, 0, sizeof(cache));
    memset(&at, 0, sizeof(at));
    f.bake.anim_tracks = &tracks;
    /* Before the first present: relative to its base. */
    at.x = 3 * TRSPK_ZONE_UNITS + 64;
    at.y = -200;
    at.z = 64;
    baked = trspk_retained_place(f.bake.zones, &at).x;
    CHECK(baked == at.x && trspk_retained_place(f.bake.zones, &at).y == -200, "where it stands");
    trspk_anim_track_announce(&tracks, 7, 0, &model, &animation, &at);
    trspk_zone_present(&f.bake, 100, 200, 13);
    CHECK(drawn_from(&f, baked) == at.x, "in the first window");
    /* The window moves: the same place of the world is elsewhere in it. */
    trspk_zone_present(&f.bake, 102, 199, 13);
    CHECK(drawn_from(&f, baked) == at.x - 2 * TRSPK_ZONE_UNITS, "and in the next (%d)", drawn_from(&f, baked));
    CHECK(tracks.tracks[7 * TRSPK_POSE_TRACK_COUNT].world_position.x == at.x - 2 * TRSPK_ZONE_UNITS &&
              tracks.tracks[7 * TRSPK_POSE_TRACK_COUNT].world_position.z == at.z + TRSPK_ZONE_UNITS,
        "its track is of the new window");
    CHECK(trspk_retained_place(f.bake.zones, &tracks.tracks[7 * TRSPK_POSE_TRACK_COUNT].world_position).x == baked,
        "a pose baked now is beside one baked then");
    CHECK(f.poses_moved == 0, "nothing baked again");
    CHECK(trspk_zone_origin_next(&cache, f.bake.zones, TRSPK_PART_RETAINED, &x, &z) &&
              x == -2 * TRSPK_ZONE_UNITS && z == TRSPK_ZONE_UNITS,
        "a lane's draw is told so");
    /* As far as 16 bits reach, and a zone further. */
    trspk_zone_present(&f.bake, 100 + TRSPK_ANCHOR_ZONES - 13, 200, 13);
    CHECK(f.poses_moved == 0, "still in reach");
    trspk_retained_origin(f.bake.zones, &x, &z);
    CHECK(-x + 13 * TRSPK_ZONE_UNITS <= INT16_MAX, "of a 16-bit vertex");
    trspk_zone_present(&f.bake, 100 + TRSPK_ANCHOR_ZONES - 12, 200, 13);
    CHECK(f.poses_moved == 1, "out of it: the poses go");
    trspk_retained_origin(f.bake.zones, &x, &z);
    CHECK(x == 0 && z == 0, "the window is the anchor");
    CHECK(tracks.tracks[7 * TRSPK_POSE_TRACK_COUNT].world_position.x ==
              at.x - (TRSPK_ANCHOR_ZONES - 12) * TRSPK_ZONE_UNITS,
        "and the tracks are its");
    trspk_zone_present(&f.bake, 100 + TRSPK_ANCHOR_ZONES - 12 - TRSPK_ANCHOR_ZONES - 1, 200, 13);
    CHECK(f.poses_moved == 2, "the other way too");
    /* A window no anchor reaches is its own, and does not move for itself. */
    trspk_zone_present(&f.bake, 500, 500, 40);
    trspk_zone_present(&f.bake, 500, 500, 40);
    CHECK(f.poses_moved == 3, "once");
    /* After a clear, what comes is of the next window. */
    trspk_zone_world_clear(&f.bake, false);
    trspk_anim_tracks_free(&tracks);
    memset(&tracks, 0, sizeof(tracks));
    trspk_anim_track_announce(&tracks, 7, 0, &model, &animation, &at);
    baked = trspk_retained_place(f.bake.zones, &at).x;
    trspk_zone_present(&f.bake, 10, 10, 13);
    CHECK(drawn_from(&f, baked) == at.x && tracks.tracks[7 * TRSPK_POSE_TRACK_COUNT].world_position.x == at.x,
        "as it stands");
    CHECK(f.poses_moved == 3, "and there was nothing to move");
    trspk_anim_tracks_free(&tracks);
    fake_free(&f);
}

/* ---- a lane's side (trspk_zone_lane.h) -------------------------------------- */

static void
test_lane_helpers(void)
{
    struct Fake f;
    struct ToriRS_RenderCommand command;
    struct TRSPK_ZonePlacement placement;
    struct TRSPK_ZoneOriginCache cache;
    struct TRSPK_Slots slots;
    int x;
    int z;
    char line[512];
    printf("TEST: a lane's side -- commands, an add's filter, the placement, the origin cache, the slots\n");
    fake_init(&f);
    frame_locked(true);
    memset(&command, 0, sizeof(command));
    command.kind = TORIRSRC_ZONE_BEGIN;
    command.u.zone.zone_x = 3;
    command.u.zone.zone_z = 4;
    command.u.zone.tag = 9u;
    trspk_zone_command(&f.bake, &command);
    {
        struct ToriRS_RenderCommand add;
        memset(&add, 0, sizeof(add));
        add.u.batch.zone_x = 3;
        add.u.batch.zone_z = 4;
        add.u.batch.element_id = 77;
        add.u.batch.world_position.x = 100;
        trspk_zone_add_batch(&f.bake, &add.u.batch, 10);
        add.u.batch.element_id = 78;
        trspk_zone_add_batch(&f.bake, &add.u.batch, 0); /* an empty model: no record */
        add.u.batch.element_id = -1;
        trspk_zone_add_batch(&f.bake, &add.u.batch, 10); /* no element: no record */
        add.u.batch.element_id = 79;
        trspk_zone_add_batch(&f.bake, &add.u.batch, (int)(TRSPK_POSE_MAX_VERTICES / 3u) + 1); /* past a page */
    }
    command.kind = TORIRSRC_ZONE_END;
    trspk_zone_command(&f.bake, &command);
    CHECK(f.bake.zones->live_records == 1u, "one add is a record, three are not (%u)", f.bake.zones->live_records);
    CHECK(!trspk_zone_place(f.bake.zones, 77, 0, 0, &placement), "not presented: no placement");
    command.kind = TORIRSRC_WORLD_PRESENT;
    command.u.zone.zone_x = 2;
    command.u.zone.zone_z = 4;
    command.u.zone.size_zones = 2;
    trspk_zone_command(&f.bake, &command);
    (void)frame(&f, 0u);
    CHECK(trspk_zone_place(f.bake.zones, 77, 0, 0, &placement), "presented and up: placed");
    CHECK(placement.vertex_count == 30u && placement.vertex_base == 0u, "the record's first vertex and count");
    memset(&cache, 0, sizeof(cache));
    CHECK(trspk_zone_origin_next(&cache, f.bake.zones, placement.part, &x, &z) && x == 1024 && z == 0,
        "the first origin is sent (%d, %d)", x, z);
    CHECK(!trspk_zone_origin_next(&cache, f.bake.zones, placement.part, &x, &z), "the same again is not");
    CHECK(trspk_zone_origin_next(&cache, f.bake.zones, TRSPK_PART_NONE, &x, &z) && x == 0 && z == 0,
        "another binding's zero is");
    trspk_zone_origin_cache_reset(&cache);
    CHECK(trspk_zone_origin_next(&cache, f.bake.zones, TRSPK_PART_NONE, &x, &z), "after a reset, sent again");
    trspk_zone_window_text(line, sizeof(line), &f.last_whole, 5ull << 20);
    CHECK(strstr(line, "made=1 reused=0 reused_up=0 chunked=0 gpu_mb=5") != NULL, "the window line (%s)", line);
    trspk_zone_window_json(line, sizeof(line), "fake", "whole", &f.last_whole, 5ull << 20);
    CHECK(strstr(line, "\"made\":1") != NULL && strstr(line, "\"pool_mb\":5}") != NULL, "the window event (%s)", line);
    fake_free(&f);
    /* The slots: names from 1, taken zeroed, given out again once put. */
    trspk_slots_init(&slots, sizeof(uint64_t) * 3u);
    {
        uint32_t const a = trspk_slots_take(&slots);
        uint32_t const b = trspk_slots_take(&slots);
        uint64_t* item = (uint64_t*)trspk_slots_get(&slots, b);
        CHECK(a == 1u && b == 2u && item[0] == 0u && item[2] == 0u, "names 1, 2, zeroed");
        item[1] = 42u;
        trspk_slots_put(&slots, b);
        CHECK(!trspk_slots_live(&slots, b) && trspk_slots_live(&slots, a), "put: free");
        CHECK(trspk_slots_take(&slots) == b && ((uint64_t*)trspk_slots_get(&slots, b))[1] == 0u,
            "a put name is given out again, zeroed");
        for( int i = 0; i < 600; i++ )
            (void)trspk_slots_take(&slots);
        CHECK(slots.count == 602u && trspk_slots_live(&slots, 602u), "grows (%u)", slots.count);
        trspk_slots_clear(&slots);
        CHECK(slots.count == 0u && trspk_slots_take(&slots) == 1u, "cleared: names from 1 again");
    }
    trspk_slots_free(&slots);
}

int
main(void)
{
    test_class_sizes();
    test_table();
    test_budget();
    test_a_zone_goes_up_in_parts();
    test_joined_zones();
    test_drop_frames_in_flight();
    test_drops_spread();
    test_held_record();
    test_kept_zone_and_hides();
    test_keep_rebinds();
    test_newest_wins();
    test_world_bytes();
    test_gpu_reset();
    test_determinism();
    test_scene_in_place();
    test_scene_streamed();
    test_scene_replay_before_any_world();
    test_scene_no_renderer();
    test_scene_world_events_past_the_cap();
    test_scene_rules();
    test_scene_away_and_back();
    test_largest_window();
    test_buffers_bounded();
    test_held_zone_found_again();
    test_eviction_order();
    test_the_game_decides();
    test_cut_by_tile();
    printf("TEST: any order of zones begun, unbound, dropped, claimed, kept and lost\n");
    for( uint64_t seed = 1u; seed <= 300u && g_failures < 20; seed++ )
        test_any_order(seed);
    test_chunked_locked();
    test_chunked_dropped();
    test_chunked_gpu_reset();
    test_chunked_kept();
    test_chunked_refused();
    test_pool_classes();
    test_pool_walk();
    test_pool_gpu_cap();
    test_pool_in_place();
    test_anchor();
    test_lane_helpers();
    if( g_failures )
    {
        printf("trspk_zone_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("trspk_zone_test: all passed\n");
    return 0;
}
