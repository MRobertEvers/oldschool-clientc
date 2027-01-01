/*
 * The static world's zones (3rd/trspk/core/trspk_zone.h) against a fake back
 * end: a clock the bakes advance, buffers that are only numbered, bakes and
 * uploads that are only counted. No GL.
 *
 *   make -C src test-trspk-zone
 */
#include "core/trspk_bake.h"
#include "core/trspk_host.h"
#include "core/trspk_modelarena.h"
#include "core/trspk_pose.h"
#include "core/trspk_zone.h"
#include "core/trspk_zone_lane.h"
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
    int unbound_callbacks;
    int poses_moved;
    bool reads_models;
    int faces_read;
};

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
    if( f->reads_models )
    {
        /* As every lane does; under ASan a model that is gone stops it here. */
        struct ToriDraw_ModelHandle const now = ToriDraw_SceneElementGet(f->scene, r->element_id)->model;
        CHECK(now.kind == r->model.kind && now.u.model.model == r->model.u.model.model,
            "element %d is baked from a model that it has no more", r->element_id);
        f->faces_read += ToriDraw_ModelRead(r->model)->face_count;
    }
    f->records_baked++;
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
fake_zone_unbound(
    void* ctx,
    uint32_t zone)
{
    (void)zone;
    ((struct Fake*)ctx)->unbound_callbacks++;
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

/* The frame's ledger: what the step may do, all of it. */
static struct Ledger g_ledger;

static void
fake_init(struct Fake* f)
{
    struct TRSPK_BakeBackend backend;
    struct TRSPK_BakeCaps caps;
    memset(f, 0, sizeof(*f));
    f->now = 1000000u;
    Ledger_Init(&g_ledger, fake_now, f);
    Ledger_SetCounted(&g_ledger, true);
    f->sixteenths_us_per_vertex = 16u; /* 1 us a vertex */
    f->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(f->scene);
    memset(&backend, 0, sizeof(backend));
    backend.ctx = f;
    backend.now_us = fake_now;
    backend.buffer_create = fake_buffer_create;
    backend.buffer_delete = fake_buffer_delete;
    backend.zone_bake = fake_zone_bake;
    backend.zone_upload = fake_zone_upload;
    backend.zone_dropped = fake_zone_dropped;
    backend.zone_unbound = fake_zone_unbound;
    backend.zone_window = fake_zone_window;
    backend.poses_moved = fake_poses_moved;
    memset(&caps, 0, sizeof(caps));
    caps.vertex_bytes = 16u;
    caps.zone_format = TRSPK_VERTEX_FORMAT_ES3_OS241TFA;
    trspk_bake_init(&f->bake, &backend, caps);
    trspk_bake_host_use(&f->bake);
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

/* The zone with a tag, as the table has it, or NULL. */
static struct TRSPK_Zone const*
zone_of(
    struct Fake const* f,
    int x,
    int z,
    uint32_t tag)
{
    uint32_t const at = trspk_zone_named(f->bake.zones, x, z, tag);
    return at < TRSPK_ZONE_CAP ? trspk_zone_get(f->bake.zones, at) : NULL;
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

/* A frame: its draws ask for every record of the window, then the step. The
 * draws held. */
static int
frame(struct Fake* f)
{
    struct TRSPK_ZoneTable const* table = f->bake.zones;
    int held = 0;
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        if( !zone->presented )
            continue;
        for( uint32_t i = 0u; i < zone->record_count; i++ )
        {
            struct TRSPK_ZoneRecord const* r = trspk_zone_record(table, zone->records[i]);
            if( !r->hidden )
                held += trspk_bake_hold(&f->bake, r->element_id, r->anim_index, r->pose_id) ? 1 : 0;
        }
    }
    f->now += 16667u;
    trspk_bake_drawn(&f->bake, f->now);
    Ledger_Open(&g_ledger, f->now, 16667u);
    trspk_bake_host_step(&g_ledger, true);
    return held;
}

static void
frames(
    struct Fake* f,
    int count)
{
    for( int i = 0; i < count; i++ )
        (void)frame(f);
}

/* What the game does for a zone: its parts, each baked, given a buffer and sent.
 * True: it is up. */
static bool
bring_up(
    struct Fake* f,
    int x,
    int z,
    uint32_t tag)
{
    struct TRSPK_ZonePart const* parts;
    int const count = trspk_host_zone_parts(x, z, tag, &parts);
    CHECK(count >= 0, "zone %d,%d is cut", x, z);
    for( int p = (int)zone_of(f, x, z, tag)->parts_up; p < count; p++ )
    {
        trspk_host_zone_bake(x, z, tag, p, 0u, parts[p].vertices);
        if( !trspk_host_zone_buffer(x, z, tag, p) || !trspk_host_zone_send(x, z, tag, p) )
            return false;
    }
    return true;
}

/* Every bound zone that waits. */
static void
all_up(struct Fake* f)
{
    struct TRSPK_ZoneTable const* table = f->bake.zones;
    for( uint32_t z = 0u; z < table->high; z++ )
        if( table->zones[z].state == TRSPK_ZONE_WAITING )
            (void)bring_up(f, table->zones[z].zone_x, table->zones[z].zone_z, table->zones[z].tag);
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
    CHECK(zones_in(&f, TRSPK_ZONE_WAITING) == 1, "an ENDed zone waits");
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
        CHECK(zone_of(&f, 101, 200, 8u)->record_vertices == 60u, "its size is the later one");
    }
    trspk_zone_drop(&f.bake, 101, 200, 8u);
    trspk_zone_drop(&f.bake, 100, 200, 7u);
    CHECK(f.bake.zones->live_records == 0u, "a dropped zone's records go");
    CHECK(f.dropped_callbacks == 2, "the lane hears each drop");
    CHECK(trspk_zone_find(f.bake.zones, element_of(100, 200, 3), 0, 0) < 0, "and are found no more");
    fake_free(&f);
}

/* A draw of a record of a zone that is not up is held; and what is sent is
 * whole, once, into a buffer a part. */
static void
test_the_game_decides(void)
{
    struct Fake f;
    struct TRSPK_ZonePart const* parts;
    uint32_t const losses = trspk_host_losses();
    int count;
    printf("TEST: the game's calls -- parts, bake, buffer, send; nothing is done unasked\n");
    fake_init(&f);
    trspk_zone_present(&f.bake, 0, 0, 4);
    frames(&f, 1);
    CHECK(trspk_host_streams() && trspk_host_losses() == losses + 1u, "a renderer drew first: another");
    CHECK(trspk_host_zone_parts(1, 1, 1u, &parts) == -1, "not there yet");
    send_zone(&f, 1, 1, 1u, 20, 300u);
    count = trspk_host_zone_parts(1, 1, 1u, &parts);
    CHECK(count == 3 && parts[0].vertices == 8100u && parts[2].bytes == 1800u * 16u, "three parts (%d)", count);
    CHECK(frame(&f) == 20, "every record held");
    frames(&f, 3);
    CHECK(f.records_baked == 0 && f.uploads == 0, "nobody bakes it unasked");
    for( int p = 0; p < count; p++ )
    {
        for( uint32_t from = 0u; from < parts[p].vertices; from += 2000u )
        {
            uint32_t const left = parts[p].vertices - from;
            uint32_t const amount = left < 2000u ? left : 2000u;
            /* A record belongs to the piece it begins in. */
            int const baked = p * 9 + (int)((from + amount + 899u) / 900u);
            trspk_host_zone_bake(1, 1, 1u, p, from, amount);
            CHECK(f.records_baked == baked, "the records that begin there (%d, %d)", f.records_baked, baked);
            CHECK(frame(&f) == 20, "held while it is under way");
        }
        /* Refused, it stays as it is. */
        f.refuse_buffers = p == 1;
        CHECK(trspk_host_zone_buffer(1, 1, 1u, p) == (p != 1), "a buffer");
        f.refuse_buffers = false;
        if( p == 1 )
            CHECK(trspk_host_zone_buffer(1, 1, 1u, p), "asked again");
        CHECK(!trspk_host_zone_held(1, 1, 1u), "not up");
        f.refuse_uploads = p == 1;
        CHECK(trspk_host_zone_send(1, 1, 1u, p) == (p != 1), "sent");
        f.refuse_uploads = false;
        if( p == 1 )
            CHECK(trspk_host_zone_send(1, 1, 1u, p), "asked again");
    }
    CHECK(f.records_baked == 20 && f.uploads == 3, "once each");
    CHECK(trspk_host_zone_held(1, 1, 1u) && frame(&f) == 0, "and drawn");
    CHECK(f.bake.zones->zones_chunked == 1u, "over more than one frame");
    {
        struct TRSPK_Zone const* zone = zone_of(&f, 1, 1, 1u);
        for( uint32_t i = 1u; i < zone->part_count; i++ )
            CHECK(buffer_of(&f, zone, i) && buffer_of(&f, zone, i) != buffer_of(&f, zone, i - 1u), "a buffer each");
        CHECK(zone->used_vertices == 18000u && trspk_bake_host_world_bytes() == 18000u * 16u, "of what was baked");
    }
    /* Given up part way, and the scratch is another's. */
    send_zone(&f, 2, 1, 1u, 20, 300u);
    trspk_host_zone_bake(2, 1, 1u, 0, 0u, 8100u);
    CHECK(trspk_host_zone_buffer(2, 1, 1u, 0) && trspk_host_zone_send(2, 1, 1u, 0), "its first part");
    trspk_host_zone_bake(2, 1, 1u, 1, 0u, 8100u);
    CHECK(trspk_host_zone_buffer(2, 1, 1u, 1), "a buffer for its second");
    /* Another's part in between: this one is baked again, into the buffer it has. */
    send_zone(&f, 2, 3, 1u, 1, 300u);
    CHECK(bring_up(&f, 2, 3, 1u), "the other");
    trspk_host_zone_bake(2, 1, 1u, 1, 0u, 8100u);
    CHECK(trspk_host_zone_buffer(2, 1, 1u, 1) && f.buffers_made == 3 + 3, "no second buffer (%d)", f.buffers_made);
    trspk_zone_unbind(&f.bake, 2, 1, 1u);
    CHECK(!zone_of(&f, 2, 1, 1u) && f.bake.zones->free_count == 2u, "nothing of it is held, its buffers are free");
    send_zone(&f, 3, 1, 1u, 1, 300u);
    CHECK(bring_up(&f, 3, 1, 1u) && f.bake.zones->scratch->vertex_count == 900u, "the next is clean");
    /* A model larger than a part is one by itself. */
    trspk_zone_begin(&f.bake, 3, 2, 5u);
    {
        struct ToriDraw_ModelHandle model;
        struct ToriDraw_Position position;
        uint32_t const faces[4] = { 100u, 20000u, 100u, 100u };
        memset(&model, 0, sizeof(model));
        memset(&position, 0, sizeof(position));
        for( int i = 0; i < 4; i++ )
            trspk_zone_add(&f.bake, 3, 2, element_of(3, 2, i), 0, 0, faces[i] * 3u, model, &position);
    }
    trspk_zone_end(&f.bake, 3, 2);
    CHECK(zone_of(&f, 3, 2, 5u)->part_count == 3u, "before it, it, after it");
    CHECK(bring_up(&f, 3, 2, 5u), "and up");
    /* Nothing in it: up as it is. */
    trspk_zone_begin(&f.bake, 0, 0, 6u);
    trspk_zone_end(&f.bake, 0, 0);
    CHECK(trspk_host_zone_held(0, 0, 6u) && trspk_host_zone_parts(0, 0, 6u, &parts) == 0, "an empty zone is up");
    fake_free(&f);
}

/* A record hidden before its zone was baked -- its loc is animated, or went -- is
 * not baked: its model may be gone. */
static void
test_hidden_records(void)
{
    struct Fake f;
    struct TRSPK_ZonePlacement placement;
    printf("TEST: a hidden record is not baked, drawn or held\n");
    fake_init(&f);
    trspk_zone_present(&f.bake, 5, 5, 1);
    send_zone(&f, 5, 5, 1u, 3, 20u);
    trspk_zone_hide(&f.bake, element_of(5, 5, 1));
    CHECK(frame(&f) == 2, "the others are held");
    CHECK(bring_up(&f, 5, 5, 1u) && f.records_baked == 2, "two baked");
    CHECK(!trspk_bake_hold(&f.bake, element_of(5, 5, 1), 0, 0), "the lane draws it elsewhere");
    CHECK(!trspk_zone_place(f.bake.zones, element_of(5, 5, 1), 0, 0, &placement), "not from the zone");
    CHECK(trspk_zone_place(f.bake.zones, element_of(5, 5, 2), 0, 0, &placement) && placement.vertex_base == 60u,
        "after the one before it");
    trspk_zone_hide(&f.bake, element_of(5, 5, 2));
    CHECK(trspk_zone_find(f.bake.zones, element_of(5, 5, 2), 0, 0) < 0, "nor one hidden since");
    /* All of them: up, with nothing on the GPU. */
    trspk_zone_drop(&f.bake, 5, 5, 1u);
    send_zone(&f, 5, 5, 2u, 2, 20u);
    trspk_zone_hide(&f.bake, element_of(5, 5, 0));
    trspk_zone_hide(&f.bake, element_of(5, 5, 1));
    CHECK(bring_up(&f, 5, 5, 2u) && zone_of(&f, 5, 5, 2u)->buffer_vertices == 0u && f.uploads == 1, "no buffer");
    fake_free(&f);
}

/* Two versions of a place: the scene draws which it likes. */
static void
test_two_versions(void)
{
    struct Fake f;
    int x;
    int z;
    printf("TEST: two bound zones of one place are both found; a present moves what is bound\n");
    fake_init(&f);
    trspk_zone_present(&f.bake, 10, 10, 3);
    send_window(&f, 10, 10, 3, 1u, 4, 100u);
    all_up(&f);
    CHECK(frame(&f) == 0, "a window");
    /* It moves: no command for the zones both have. */
    trspk_zone_present(&f.bake, 11, 10, 3);
    CHECK(trspk_zone_find(f.bake.zones, element_of(10, 11, 0), 0, 0) < 0, "left behind: not drawn");
    CHECK(zone_of(&f, 10, 11, 1u)->bound, "though bound still");
    CHECK(trspk_zone_find(f.bake.zones, element_of(12, 11, 0), 0, 0) >= 0, "gone on");
    trspk_zone_origin(f.bake.zones, trspk_zone_named(f.bake.zones, 12, 11, 1u), &x, &z);
    CHECK(x == TRSPK_ZONE_UNITS && z == TRSPK_ZONE_UNITS, "where it is now (%d, %d)", x, z);
    /* A newer version of one, under other elements. */
    trspk_zone_begin(&f.bake, 12, 11, 2u);
    {
        struct ToriDraw_ModelHandle model;
        struct ToriDraw_Position position;
        memset(&model, 0, sizeof(model));
        memset(&position, 0, sizeof(position));
        trspk_zone_add(&f.bake, 12, 11, 900, 0, 0, 30u, model, &position);
    }
    trspk_zone_end(&f.bake, 12, 11);
    CHECK(!trspk_zone_window_whole(f.bake.zones), "the window waits for it");
    CHECK(trspk_bake_hold(&f.bake, 900, 0, 0), "it is not up");
    CHECK(!trspk_bake_hold(&f.bake, element_of(12, 11, 0), 0, 0), "the one that stands in is");
    trspk_zone_present(&f.bake, 12, 10, 3);
    CHECK(!trspk_bake_hold(&f.bake, element_of(12, 11, 0), 0, 0) &&
              trspk_zone_find(f.bake.zones, element_of(12, 11, 0), 0, 0) >= 0,
        "over another present too");
    CHECK(bring_up(&f, 12, 11, 2u), "up");
    trspk_zone_drop(&f.bake, 12, 11, 1u);
    CHECK(trspk_zone_find(f.bake.zones, 900, 0, 0) >= 0 &&
              trspk_zone_find(f.bake.zones, element_of(12, 11, 0), 0, 0) < 0,
        "and alone");
    fake_free(&f);
}

/* ---- GPU MEMORY -------------------------------------------------------------- */

static void
test_frames_in_flight(void)
{
    struct Fake f;
    uint32_t buffer;
    uint32_t drawn;
    printf("TEST: a dropped zone's buffer is written again only after the frames in flight\n");
    fake_init(&f);
    trspk_zone_present(&f.bake, 5, 5, 1);
    send_zone(&f, 5, 5, 1u, 10, 100u);
    CHECK(bring_up(&f, 5, 5, 1u), "up");
    buffer = buffer_of(&f, zone_of(&f, 5, 5, 1u), 0u);
    CHECK(buffer != 0u, "the zone has a buffer");
    frames(&f, 2);
    drawn = zone_of(&f, 5, 5, 1u)->drawn_frame;
    trspk_zone_drop(&f.bake, 5, 5, 1u);
    send_zone(&f, 5, 5, 2u, 10, 100u);
    CHECK(bring_up(&f, 5, 5, 2u), "the next");
    CHECK(buffer_of(&f, zone_of(&f, 5, 5, 2u), 0u) != buffer, "into a new one: a frame may read the old");
    while( f.bake.frame_serial < drawn + TRSPK_BAKE_FRAMES_IN_FLIGHT )
        frames(&f, 1);
    send_zone(&f, 5, 5, 3u, 10, 100u);
    CHECK(bring_up(&f, 5, 5, 3u) && buffer_of(&f, zone_of(&f, 5, 5, 3u), 0u) == buffer, "after the wait, into it");
    CHECK(f.buffer_written[buffer] >= drawn + TRSPK_BAKE_FRAMES_IN_FLIGHT, "not before");
    /* Free buffers stay; idle for long, they go. */
    trspk_zone_drop(&f.bake, 5, 5, 2u);
    frames(&f, 700);
    CHECK(f.bake.zones->free_count == 1u && f.buffers_deleted == 0, "a free buffer stays");
    frames(&f, (int)TRSPK_ZONE_IDLE_RELEASE_FRAMES);
    CHECK(f.bake.zones->free_count == 0u && f.buffers_deleted == 1, "and goes when nothing came for long");
    fake_free(&f);
}

/* Dropped zones are drawn and found no more, and are released over the next frame
 * steps, TRSPK_ZONE_DROP_RECORDS records a step (one zone at least), not in the
 * command's frame. */
static void
test_drops_spread(void)
{
    struct Fake f;
    struct TRSPK_ZoneTable const* table;
    int callbacks;
    printf("TEST: drops are released over the next frames, not in their own\n");
    fake_init(&f);
    table = f.bake.zones;
    trspk_zone_present(&f.bake, 10, 10, 5);
    /* Five zones of 1,000 records: three a step (1,001 + 1,001 < 2,048 records, so
     * a third is taken, which crosses it), then two. */
    for( int x = 10; x < 15; x++ )
        send_zone(&f, x, 10, 1u, 1000, 2u);
    all_up(&f);
    frames(&f, 1);
    callbacks = f.dropped_callbacks;
    for( int x = 10; x < 15; x++ )
        trspk_zone_drop(&f.bake, x, 10, 1u);
    CHECK(table->drop_count == 5u && f.dropped_callbacks == callbacks, "five dropping (%u)", table->drop_count);
    CHECK(f.unbound_callbacks == 5, "the lane hears that their elements go, at once");
    CHECK(table->free_count == 0u, "no buffer freed");
    CHECK(trspk_zone_find(table, element_of(12, 10, 7), 0, 0) < 0, "found by no draw");
    frames(&f, 1);
    CHECK(table->drop_count == 5u, "none released in the command's own step");
    frames(&f, 1);
    CHECK(f.dropped_callbacks == callbacks + 3 && table->drop_count == 2u, "three in the next (%u left)",
        table->drop_count);
    frames(&f, 1);
    CHECK(table->drop_count == 0u && f.dropped_callbacks == callbacks + 5 && table->free_count == 5u, "then two");
    CHECK(zones_in(&f, TRSPK_ZONE_FREE) == (int)TRSPK_ZONE_CAP && table->live_records == 0u, "nothing left");
    fake_free(&f);
}

/* A zone that was unbound is found again as long as nobody needed its room. */
static void
test_held_zone_found_again(void)
{
    struct Fake f;
    struct TRSPK_ZoneTable const* table;
    struct ToriDraw_ZoneKeepEntry keep[4];
    int uploads;
    int baked;
    printf("TEST: an unbound zone keeps its buffers, and a ZONE_KEEP of its tag draws it again\n");
    fake_init(&f);
    table = f.bake.zones;
    trspk_zone_present(&f.bake, 0, 0, 2);
    send_window(&f, 0, 0, 2, 1u, 20, 300u);
    all_up(&f);
    frames(&f, 2);
    uploads = f.uploads;
    baked = f.records_baked;
    trspk_zone_unbind(&f.bake, 0, 0, 1u);
    trspk_zone_unbind(&f.bake, 0, 1, 1u);
    CHECK(trspk_zone_find(table, element_of(0, 0, 3), 0, 0) < 0, "found by no draw");
    CHECK(trspk_zone_record(table, zone_of(&f, 0, 0, 1u)->records[3])->element_id < 0, "and names no element");
    CHECK(table->free_count == 0u && zone_of(&f, 0, 0, 1u)->buffer_vertices > 0u, "its buffers are its own");
    CHECK(!trspk_host_zone_held(0, 0, 1u), "not held for a game that has no elements for it");
    frames(&f, 700);
    CHECK(!trspk_host_zone_claim(0, 0, 9u), "another version is not it");
    CHECK(trspk_host_zone_claim(0, 0, 1u), "claimed: nobody needed the room");
    keep_zone(&f, 0, 0, 1u, 20, 300u, NEXT_IDS);
    CHECK(trspk_host_zone_held(0, 0, 1u), "up at once");
    CHECK(!trspk_host_zone_claim(0, 0, 1u), "bound: there is nothing to find");
    CHECK(trspk_zone_find(table, element_of(0, 0, 3) + NEXT_IDS, 0, 0) >= 0, "by its new elements");
    CHECK(frame(&f) == 0, "nothing held");
    /* A claim that comes to nothing. */
    CHECK(trspk_host_zone_claim(0, 1, 1u), "the other");
    trspk_zone_unbind(&f.bake, 0, 1, 1u);
    CHECK(!zone_of(&f, 0, 1, 1u)->claimed, "may go again");
    CHECK(f.uploads == uploads && f.records_baked == baked, "nothing was sent or baked for any of it");
    /* Dropped, or a newer one of its place begun, it is not found. */
    trspk_zone_drop(&f.bake, 0, 1, 1u);
    CHECK(!trspk_host_zone_claim(0, 1, 1u), "dropped");
    trspk_zone_unbind(&f.bake, 0, 0, 1u);
    send_zone(&f, 0, 0, 2u, 3, 10u);
    CHECK(!trspk_host_zone_claim(0, 0, 1u), "a newer one of its place was sent");
    /* Not whole, and nothing on the GPU: not held at all. */
    trspk_zone_unbind(&f.bake, 0, 0, 2u);
    CHECK(!zone_of(&f, 0, 0, 2u), "gone");
    /* The records in order: an add that was no record is skipped, an element with a
     * track is the retained group's, one that is gone is drawn no more. */
    send_zone(&f, 0, 0, 3u, 3, 20u);
    trspk_zone_hide(&f.bake, element_of(0, 0, 1)); /* its ANIM_LOAD */
    CHECK(bring_up(&f, 0, 0, 3u), "up");
    trspk_zone_unbind(&f.bake, 0, 0, 3u);
    CHECK(trspk_host_zone_claim(0, 0, 3u), "claimed");
    memset(keep, 0, sizeof(keep));
    keep[0].element_id = 1001;
    keep[0].face_count = 20;
    keep[1].element_id = 1002; /* no faces: no record */
    keep[2].element_id = 1003;
    keep[2].face_count = 20;
    keep[2].animated = true;
    keep[3].element_id = -1;
    keep[3].face_count = 20;
    trspk_zone_keep(&f.bake, 0, 0, 3u, keep, 4);
    CHECK(trspk_zone_find(table, 1001, 0, 0) >= 0, "the first is drawn");
    CHECK(trspk_zone_find(table, 1003, 0, 0) < 0, "the animated one not from its record");
    CHECK(trspk_zone_record(table, zone_of(&f, 0, 0, 3u)->records[1])->element_id == 1003, "which is its");
    CHECK(trspk_zone_record(table, zone_of(&f, 0, 0, 3u)->records[2])->element_id < 0, "the last is nobody's");
    fake_free(&f);
}

/* Room is made by the farthest first, never by what is in use. */
static void
test_eviction_order(void)
{
    struct Fake f;
    int made;
    printf("TEST: room is made by the held zone farthest from the player; dropped ones first\n");
    fake_init(&f);
    f.bake.caps.ahead_bytes = 8192u * 16u; /* one zone of 8,100 vertices beside the picture */
    trspk_zone_present(&f.bake, 0, 0, 12);
    frames(&f, 1);
    trspk_host_player(2, 0);
    for( int x = 0; x < 7; x++ )
        send_zone(&f, x, 0, 1u, 9, 300u);
    all_up(&f);
    frames(&f, 2);
    CHECK(f.bake.zones->zones_evicted == 0u && zones_in(&f, TRSPK_ZONE_UPLOADED) == 7, "none in use goes");
    /* 0, 3, 4 and 5 are held: from the player's 2 the farthest is 5, then 4 or 0. */
    trspk_zone_unbind(&f.bake, 0, 0, 1u);
    trspk_zone_unbind(&f.bake, 3, 0, 1u);
    trspk_zone_unbind(&f.bake, 4, 0, 1u);
    trspk_zone_unbind(&f.bake, 5, 0, 1u);
    CHECK(trspk_host_zone_claim(0, 0, 1u), "0 is asked for");
    f.bake.zones->picture_vertices = 6u * 8192u; /* what 7 and one more came to */
    frames(&f, (int)TRSPK_BAKE_FRAMES_IN_FLIGHT + 1);
    made = f.buffers_made;
    send_zone(&f, 7, 0, 1u, 9, 300u);
    all_up(&f);
    CHECK(!zone_of(&f, 5, 0, 1u), "5 went");
    CHECK(zone_of(&f, 0, 0, 1u) && zone_of(&f, 3, 0, 1u) && zone_of(&f, 4, 0, 1u), "alone");
    CHECK(f.buffers_made == made && f.bake.zones->zones_evicted == 1u, "and its buffer was taken");
    trspk_zone_drop(&f.bake, 3, 0, 1u);
    send_zone(&f, 8, 0, 1u, 9, 300u);
    all_up(&f);
    CHECK(!zone_of(&f, 3, 0, 1u) && zone_of(&f, 4, 0, 1u), "the dropped one before the farther one");
    send_zone(&f, 9, 0, 1u, 9, 300u);
    send_zone(&f, 10, 0, 1u, 9, 300u);
    all_up(&f);
    CHECK(!zone_of(&f, 4, 0, 1u) && zone_of(&f, 0, 0, 1u), "and never the one asked for");
    /* Drawn this frame and held at once, it stays though room is needed. */
    f.bake.zones->picture_vertices = 0u;
    f.bake.caps.ahead_bytes = 1u;
    frames(&f, 1);
    trspk_zone_unbind(&f.bake, 10, 0, 1u);
    send_zone(&f, 11, 0, 1u, 9, 300u);
    all_up(&f);
    CHECK(zone_of(&f, 10, 0, 1u) != NULL, "a frame in flight may read it");
    frames(&f, 2 * (int)TRSPK_BAKE_FRAMES_IN_FLIGHT);
    CHECK(!zone_of(&f, 10, 0, 1u), "after them it goes: the zones are over their budget");
    CHECK(!trspk_zone_over_budget(&f.bake) || zones_in(&f, TRSPK_ZONE_UPLOADED) == 8, "as far as may be");
    fake_free(&f);
}

/* Which free buffer a part takes. */
static void
test_buffer_classes(void)
{
    struct Fake f;
    int made;
    printf("TEST: a part takes a free buffer of its class, or of the next; no other\n");
    fake_init(&f);
    trspk_zone_present(&f.bake, 0, 0, 12);
    /* 1,280 and 1,536 free. */
    send_zone(&f, 1, 1, 1u, 4, 100u);
    send_zone(&f, 2, 1, 1u, 5, 100u);
    all_up(&f);
    trspk_zone_drop(&f.bake, 1, 1, 1u);
    trspk_zone_drop(&f.bake, 2, 1, 1u);
    frames(&f, 3);
    CHECK(f.bake.zones->free_count == 2u, "two free");
    made = f.buffers_made;
    /* 999 vertices (class 1,024): the 1,280, one up, not the 1,536. */
    send_zone(&f, 3, 1, 1u, 3, 111u);
    CHECK(bring_up(&f, 3, 1, 1u) && f.buffers_made == made && zone_of(&f, 3, 1, 1u)->buffer_vertices == 1280u &&
              f.bake.zones->buffers_reused_up == 1u,
        "a class up is taken");
    send_zone(&f, 4, 1, 1u, 3, 111u);
    CHECK(bring_up(&f, 4, 1, 1u) && f.buffers_made == made + 1 && zone_of(&f, 4, 1, 1u)->buffer_vertices == 1024u,
        "two up is not");
    send_zone(&f, 5, 1, 1u, 6, 100u); /* 1,792 */
    CHECK(bring_up(&f, 5, 1, 1u) && f.buffers_made == made + 2, "nor a smaller one");
    /* Past the budget the free one that fits nothing goes for it. */
    f.bake.caps.ahead_bytes = 1u;
    send_zone(&f, 6, 1, 1u, 7, 100u);
    CHECK(bring_up(&f, 6, 1, 1u) && f.bake.zones->free_count == 0u && f.buffers_deleted == 1, "paid for by it");
    /* A lane's cap is over the picture's size too. */
    f.bake.caps.ahead_bytes = 1u << 30;
    f.bake.caps.gpu_world_cap_bytes = 4096u * 16u;
    CHECK(trspk_zone_budget_bytes(&f.bake) == 4096u * 16u, "the lane's cap");
    fake_free(&f);
}

/* Windows of uneven zones, each all new: never more than the budget but for what
 * is bound or in flight (check_room, at each buffer made). */
static void
test_buffers_bounded(void)
{
    struct Fake f;
    uint32_t seed = 12345u;
    printf("TEST: zone buffers over 12 windows keep to the budget\n");
    fake_init(&f);
    for( int window = 0; window < 12; window++ )
    {
        int const bx = window * 3;
        trspk_zone_present(&f.bake, bx, 0, 13);
        /* What the window left, or has anew: held, or dropped. */
        for( int z = 0; window > 0 && z < 13; z++ )
            for( int x = 0; x < 13; x++ )
                if( x < 3 )
                    trspk_zone_unbind(&f.bake, bx - 3 + x, z, (uint32_t)window);
                else
                    trspk_zone_drop(&f.bake, bx - 3 + x, z, (uint32_t)window);
        for( int z = 0; z < 13; z++ )
            for( int x = 0; x < 13; x++ )
            {
                seed = seed * 1103515245u + 12345u;
                send_zone(&f, bx + x, z, (uint32_t)window + 1u, 1 + (int)((seed >> 16) % 40u),
                    50u + (seed >> 8) % 550u);
                (void)bring_up(&f, bx + x, z, (uint32_t)window + 1u);
                if( x == 6 )
                    frames(&f, 1);
            }
        check_counts(&f, "a window in");
        frames(&f, 2 * (int)TRSPK_BAKE_FRAMES_IN_FLIGHT);
        check_counts(&f, "settled");
        CHECK(!trspk_zone_over_budget(&f.bake), "window %d: within the budget", window);
    }
    printf("   peak %llu MB of buffers at 16 B, %u made, %u reused, %u deleted, %u zones evicted\n",
        (unsigned long long)(f.bake.zones->buffer_vertices_high * 16u >> 20), f.bake.zones->buffers_made,
        f.bake.zones->buffers_reused, f.bake.zones->buffers_deleted, f.bake.zones->zones_evicted);
    CHECK(f.bake.zones->buffers_reused > f.bake.zones->buffers_made / 2u, "many buffers are reused");
    fake_free(&f);
}

/* From a dense window to a sparse one: what the dense one took is given back when
 * the sparse one is whole. */
static void
test_a_smaller_picture(void)
{
    struct Fake f;
    uint64_t dense;
    printf("TEST: the budget follows the picture down once the next window is whole\n");
    fake_init(&f);
    f.bake.caps.ahead_bytes = 1u << 20;
    trspk_zone_present(&f.bake, 0, 0, 5);
    send_window(&f, 0, 0, 5, 1u, 40, 400u);
    all_up(&f);
    frames(&f, 5);
    dense = f.bake.zones->buffer_vertices;
    trspk_zone_present(&f.bake, 100, 100, 5);
    for( int i = 0; i < 25; i++ )
        trspk_zone_unbind(&f.bake, i % 5, i / 5, 1u);
    send_window(&f, 100, 100, 5, 1u, 2, 100u);
    frames(&f, 3 * (int)TRSPK_ZONE_WHOLE_FRAMES);
    CHECK(f.bake.zones->buffer_vertices == dense && zone_of(&f, 0, 0, 1u), "held while the next one comes in");
    all_up(&f);
    frames(&f, (int)TRSPK_ZONE_WHOLE_FRAMES + 2);
    CHECK(!trspk_zone_over_budget(&f.bake) && trspk_zone_budget_bytes(&f.bake) < 2u << 20,
        "then a small picture and what is held beside it (%llu KB)",
        (unsigned long long)(f.bake.zones->buffer_vertices * 16u >> 10));
    fake_free(&f);
}

/* The largest window a scene sends (TORIDRAW_ZONE_WINDOW_MAX_SIDE: 64 zones, a
 * 512-tile editor or offline load) and another beside it. */
static void
test_largest_window(void)
{
    struct Fake f;
    int const side = TORIDRAW_ZONE_WINDOW_MAX_SIDE;
    printf("TEST: the largest window (%d x %d zones) and another beside it fit the table\n", side, side);
    CHECK((uint32_t)(side * side + 13 * 13) <= TRSPK_ZONE_CAP, "the cap holds both");
    fake_init(&f);
    trspk_zone_present(&f.bake, 1000, 1000, side);
    send_window(&f, 1000, 1000, side, 1u, 1, 10u);
    all_up(&f);
    CHECK(f.bake.zones->high == (uint32_t)(side * side), "the loops' bound is the slots in use (%u)",
        f.bake.zones->high);
    CHECK(trspk_zone_window_whole(f.bake.zones), "whole");
    send_window(&f, 2000, 2000, 13, 2u, 1, 10u);
    /* Held zones give up their slots when the table is full. */
    for( int z = 0; z < side; z++ )
        for( int x = 0; x < side; x++ )
            trspk_zone_unbind(&f.bake, 1000 + x, 1000 + z, 1u);
    send_window(&f, 3000, 3000, 16, 3u, 1, 10u);
    CHECK(f.bake.zones->high <= TRSPK_ZONE_CAP && zone_of(&f, 3015, 3015, 3u), "all of the third are there");
    fake_free(&f);
}

static void
test_gpu_lost(void)
{
    struct Fake f;
    uint32_t losses;
    printf("TEST: a lost GPU -- what is bound is to be sent again, what was held is gone\n");
    fake_init(&f);
    trspk_zone_present(&f.bake, 0, 0, 3);
    send_window(&f, 0, 0, 2, 1u, 3, 30u);
    all_up(&f);
    frames(&f, 1);
    trspk_zone_unbind(&f.bake, 0, 0, 1u);
    trspk_zone_drop(&f.bake, 0, 1, 1u);
    send_zone(&f, 2, 2, 1u, 12, 300u);
    trspk_host_zone_bake(2, 2, 1u, 0, 0u, 100u);
    losses = trspk_host_losses();
    trspk_bake_gpu_reset(&f.bake);
    CHECK(trspk_host_losses() == losses + 1u, "said");
    CHECK(f.buffers_deleted == 0, "lost buffers are forgotten, not deleted");
    CHECK(f.bake.zones->buffer_vertices == 0u && f.bake.zones->free_count == 0u, "none is left");
    CHECK(zones_in(&f, TRSPK_ZONE_WAITING) == 3 && !trspk_host_zone_claim(0, 0, 1u), "three to send, none held");
    CHECK(frame(&f) == 2 * 3 + 12, "nothing is drawn of them");
    all_up(&f);
    CHECK(frame(&f) == 0 && f.uploads == 4 + 2 + 2, "up again (%d)", f.uploads);
    /* The renderer goes, or the scene is reset. */
    trspk_zone_world_clear(&f.bake, true);
    CHECK(zones_in(&f, TRSPK_ZONE_FREE) == (int)TRSPK_ZONE_CAP && f.bake.zones->live_records == 0u, "all gone");
    fake_free(&f);
}

/* The records of a tile go into one part, whatever order they came in: the ground
 * of every tile, then what stands on it. */
static void
test_cut_by_tile(void)
{
    struct Fake f;
    struct TRSPK_Zone const* zone;
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    int seen[192] = { 0 };
    int parts_of_tile = 0;
    printf("TEST: a zone is cut by tile, and a part has its records in the order they came\n");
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
            /* The ground of its tiles is one run, as it came. */
            CHECK(i == part->first_record || zone->cut[i] > zone->cut[i - 1u], "and has them in the order they came");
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

/* Any order of what a game does: zones begun, brought up in steps, unbound,
 * dropped, claimed and kept, windows, losses, refusals. What is bound is there;
 * what is found again has the buffers it had; no buffer is made over the budget
 * while one could go, or written while a frame may read it. */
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
    int ids;
    uint32_t buffer; /* its first, once up */
};

static void
any_records(
    struct Fake* f,
    struct AnyZone const* zone,
    bool keep)
{
    struct ToriDraw_ZoneKeepEntry entries[64];
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    memset(entries, 0, sizeof(entries));
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    for( int i = 0; i < zone->records; i++ )
    {
        entries[i].element_id = zone->ids + i;
        entries[i].face_count = (int)zone->faces;
        position.x = 64 + 128 * (i * 5 % 8);
        position.z = 64 + 128 * (i * 3 % 8);
        if( !keep )
            trspk_zone_add(&f->bake, zone->x, zone->z, zone->ids + i, 0, 0, zone->faces * 3u, model, &position);
    }
    if( keep )
        trspk_zone_keep(&f->bake, zone->x, zone->z, zone->tag, entries, zone->records);
}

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
    f.bake.caps.ahead_bytes = (uint64_t)(1 + ANY(64)) << 16;
    trspk_zone_present(&f.bake, at, at, 5);
    frames(&f, 1);
    for( int step = 0; step < 400; step++ )
    {
        int const roll = ANY(100);
        if( roll < 8 )
        {
            at += ANY(5) - 2;
            trspk_zone_present(&f.bake, at, at, 5);
            trspk_host_player(at + 2, at + 2);
            for( int i = 0; i < count; i++ )
                if( zones[i].bound && (zones[i].x < at || zones[i].z < at || zones[i].x >= at + 5 || zones[i].z >= at + 5) )
                {
                    zones[i].bound = false;
                    zones[i].held = ANY(4) > 0;
                    if( zones[i].held )
                        trspk_zone_unbind(&f.bake, zones[i].x, zones[i].z, zones[i].tag);
                    else
                        trspk_zone_drop(&f.bake, zones[i].x, zones[i].z, zones[i].tag);
                }
        }
        else if( roll < 40 && count < ANY_ZONES )
        {
            /* One of the window, found again if it is there. */
            int const x = at + ANY(5);
            int const z = at + ANY(5);
            int found = -1;
            for( int i = 0; i < count && found < 0; i++ )
                if( zones[i].x == x && zones[i].z == z && zones[i].held &&
                    trspk_host_zone_claim(x, z, zones[i].tag) )
                    found = i;
            if( found >= 0 && ANY(6) == 0 )
                trspk_zone_unbind(&f.bake, x, z, zones[found].tag);
            else if( found >= 0 )
            {
                struct AnyZone* zone = &zones[found];
                CHECK(buffer_of(&f, zone_of(&f, x, z, zone->tag), 0u) == zone->buffer, "the buffer it had");
                zone->ids = ++next_ids * 4096;
                any_records(&f, zone, true);
                zone->bound = true;
                zone->held = false;
                CHECK(trspk_zone_find(f.bake.zones, zone->ids, 0, 0) >= 0, "drawn by its new elements");
                CHECK(trspk_host_zone_held(x, z, zone->tag), "up at once");
            }
            else
            {
                struct AnyZone* zone = &zones[count];
                int const records = ANY(40);
                int const large = ANY(12) == 0;
                uint32_t const faces = (uint32_t)(1 + ANY(large ? 9000 : 500));
                for( int i = 0; i < count; i++ )
                    if( zones[i].x == x && zones[i].z == z )
                        zones[i].held = false; /* not what is there now */
                count++;
                *zone = (struct AnyZone){ .x = x, .z = z, .tag = ++tag, .records = records, .faces = faces,
                    .bound = true, .ids = ++next_ids * 4096 };
                trspk_zone_begin(&f.bake, x, z, zone->tag);
                any_records(&f, zone, false);
                trspk_zone_end(&f.bake, x, z);
            }
        }
        else if( roll < 70 )
        {
            /* A zone that waits, a part further, or only begun. */
            for( int i = 0; i < count; i++ )
            {
                struct TRSPK_Zone const* zone =
                    zones[i].bound ? zone_of(&f, zones[i].x, zones[i].z, zones[i].tag) : NULL;
                struct TRSPK_ZonePart const* parts;
                int part;
                if( !zone || zone->state != TRSPK_ZONE_WAITING || ANY(3) )
                    continue;
                (void)trspk_host_zone_parts(zones[i].x, zones[i].z, zones[i].tag, &parts);
                part = (int)zone->parts_up;
                trspk_host_zone_bake(zones[i].x, zones[i].z, zones[i].tag, part, 0u, parts[part].vertices);
                if( ANY(5) && trspk_host_zone_buffer(zones[i].x, zones[i].z, zones[i].tag, part) && ANY(5) )
                    (void)trspk_host_zone_send(zones[i].x, zones[i].z, zones[i].tag, part);
                break;
            }
        }
        else if( roll < 71 )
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
            frames(&f, 1);
            check_counts(&f, "any order");
        }
        for( int i = 0; i < count; i++ )
        {
            struct TRSPK_Zone const* zone = zone_of(&f, zones[i].x, zones[i].z, zones[i].tag);
            CHECK(zone || !zones[i].bound, "a bound zone is there");
            CHECK(!zone || zone->bound == zones[i].bound, "and is bound");
            if( zone && zones[i].bound && zone->state == TRSPK_ZONE_UPLOADED )
                zones[i].buffer = buffer_of(&f, zone, 0u);
        }
    }
    f.refuse_uploads = false;
    f.refuse_buffers = false;
    all_up(&f);
    CHECK(zones_in(&f, TRSPK_ZONE_WAITING) == 0, "seed %llu: all up", (unsigned long long)seed);
    trspk_zone_drop_all(&f.bake);
    CHECK(f.bake.zones->live_records == 0u, "nothing left");
    for( uint32_t p = 0u; p < f.bake.zones->part_count; p++ )
        CHECK(trspk_zone_part(f.bake.zones, p)->zone == TRSPK_ZONE_CAP, "no part left");
#undef ANY
    fake_free(&f);
}

/* ---- the scene's zones (toridraw_scene_zones.h), fed as a lane takes them -------- */

struct Fed
{
    int begins;
    int keeps;
    int unbinds;
    int drops;
    int presents;
};

static void
feed(
    struct Fake* f,
    struct Fed* fed)
{
    struct ToriDraw_EventQueue* queue = ToriDraw_SceneEvents(f->scene);
    memset(fed, 0, sizeof(*fed));
    for( int i = 0; i < queue->count; i++ )
    {
        struct ToriDraw_Event const* ev = &queue->events[i];
        if( ev->kind == TORIDRAW_EVENT_ZONE_BEGIN )
        {
            fed->begins++;
            trspk_zone_begin(&f->bake, ev->zone.x, ev->zone.z, ev->zone.tag);
        }
        else if( ev->kind == TORIDRAW_EVENT_ZONE_END )
            trspk_zone_end(&f->bake, ev->zone.x, ev->zone.z);
        else if( ev->kind == TORIDRAW_EVENT_ZONE_UNBIND )
        {
            fed->unbinds++;
            trspk_zone_unbind(&f->bake, ev->zone.x, ev->zone.z, ev->zone.tag);
        }
        else if( ev->kind == TORIDRAW_EVENT_ZONE_DROP )
        {
            fed->drops++;
            trspk_zone_drop(&f->bake, ev->zone.x, ev->zone.z, ev->zone.tag);
        }
        else if( ev->kind == TORIDRAW_EVENT_ZONE_KEEP )
        {
            fed->keeps++;
            trspk_zone_keep(&f->bake, ev->zone.x, ev->zone.z, ev->zone.tag, ToriDraw_SceneZoneKeepEntries(f->scene, ev),
                ev->zone.keep_count);
        }
        else if( ev->kind == TORIDRAW_EVENT_WORLD_PRESENT )
        {
            fed->presents++;
            trspk_zone_present(&f->bake, ev->zone.x, ev->zone.z, ev->zone.size);
        }
        else if( ev->kind == TORIDRAW_EVENT_ZONE_MODEL_ADD )
        {
            struct ToriDraw_SceneElement* element = ToriDraw_SceneElementGet(f->scene, ev->element_id);
            struct ToriDraw_Position place;
            assert(element);
            /* As torirs_frame.c translates it: from the zone's corner. */
            place = element->world_position;
            place.x -= ev->zone.x * TRSPK_ZONE_UNITS;
            place.z -= ev->zone.z * TRSPK_ZONE_UNITS;
            trspk_zone_add(&f->bake, ev->zone.x, ev->zone.z, ev->element_id, 0, 0,
                (uint32_t)ToriDraw_ModelRead(element->model)->face_count * 3u, element->model, &place);
        }
        else if( ev->kind == TORIDRAW_EVENT_WORLD_CLEAR || ev->kind == TORIDRAW_EVENT_SCENE_RESET )
            trspk_zone_world_clear(&f->bake, ev->kind == TORIDRAW_EVENT_SCENE_RESET);
        else if( ev->kind == TORIDRAW_EVENT_MODEL_LOAD || ev->kind == TORIDRAW_EVENT_MODEL_UNLOAD ||
                 ev->kind == TORIDRAW_EVENT_ANIM_LOAD )
            trspk_zone_hide(&f->bake, ev->element_id);
    }
    ToriDraw_SceneFrameEnd(f->scene);
}

/* A version of zone (x, z) with `count` elements of two faces. */
static ToriDraw_ZoneId
scene_version(
    struct Fake* f,
    int x,
    int z,
    int count)
{
    ToriDraw_ZoneId const zone = ToriDraw_SceneZoneNew(f->scene, 0, x, z, count);
    for( int i = 0; i < count; i++ )
    {
        struct ToriDraw_Position const place = { .x = 64 + i * 128, .y = -200, .z = 192 };
        struct ToriDraw_ModelHandle handle;
        memset(&handle, 0, sizeof(handle));
        handle.kind = TORIDRAWMK_MODEL;
        handle.u.model.model = ToriDraw_ModelNew(3, 2, 0);
        ToriDraw_SceneElementSetModel(
            f->scene, ToriDraw_SceneZoneElementAdd(f->scene, zone, (uint32_t)i + 1u, &place), handle);
    }
    return zone;
}

/* Every element of the zone has a record that is up, and stands where the scene
 * has it. */
static bool
drawn_right(
    struct Fake* f,
    ToriDraw_ZoneId zone)
{
    for( int i = 0; i < ToriDraw_SceneZoneElementCount(f->scene, zone); i++ )
    {
        int const id = ToriDraw_SceneZoneElementAt(f->scene, zone, i);
        struct ToriDraw_Position const place =
            ToriDraw_SceneElementPlace(f->scene, ToriDraw_SceneElementGet(f->scene, id));
        struct TRSPK_ZonePlacement placement;
        struct TRSPK_ZoneRecord const* record;
        int x;
        int z;
        if( trspk_bake_hold(&f->bake, id, 0, 0) || !trspk_zone_place(f->bake.zones, id, 0, 0, &placement) )
            return false;
        record = trspk_zone_record(f->bake.zones, placement.record);
        trspk_zone_origin(f->bake.zones, record->zone, &x, &z);
        if( x + record->position.x != place.x || z + record->position.z != place.z || record->position.y != place.y )
            return false;
    }
    return true;
}

/* The game changes locs of a zone between two steps of its bake, and no picture comes in between: one
 * that is in the scratch already is taken out, one that is not is taken out, one gets another model, and a
 * new loc stands where the first was. */
static void
test_changed_while_baked(void)
{
    enum
    {
        COUNT = 20,
        FACES = 2
    };
    struct Fake f;
    struct Fed fed;
    struct TRSPK_ZonePart const* parts;
    struct TRSPK_ZonePlacement placement;
    struct ToriDraw_EventQueue const* told;
    struct ToriDraw_ModelHandle other = { .kind = TORIDRAWMK_MODEL };
    struct ToriDraw_ModelHandle another = { .kind = TORIDRAWMK_MODEL };
    ToriDraw_ZoneId zone;
    uint32_t tag;
    int ids[COUNT];
    int replacement;
    int drawn = 0;
    int loads = 0;
    printf("[a zone's locs change while it is baked]\n");
    fake_init(&f);
    f.reads_models = true;
    ToriDraw_SceneSetRendererResources(f.scene, true);
    zone = scene_version(&f, 5, 5, COUNT);
    for( int i = 0; i < COUNT; i++ )
        ids[i] = ToriDraw_SceneZoneElementAt(f.scene, zone, i);
    ToriDraw_SceneZonesPresent(f.scene, 0, 5 * 8, 5 * 8, 8);
    ToriDraw_SceneZoneLanded(f.scene, zone, 0);
    ToriDraw_SceneZoneShow(f.scene, zone, TORIDRAW_ZONE_ID_NONE);
    feed(&f, &fed);
    tag = ToriDraw_SceneZoneTag(f.scene, zone);
    CHECK(trspk_host_zone_parts(5, 5, tag, &parts) == 1, "one part");
    CHECK(parts[0].vertices == COUNT * FACES * 3u, "with all of them");
    trspk_host_hide_changed(f.scene);
    trspk_host_zone_bake(5, 5, tag, 0, 0u, parts[0].vertices / 2u);
    CHECK(f.records_baked == COUNT / 2, "half of them baked (%d)", f.records_baked);

    ToriDraw_SceneElementRemove(f.scene, ids[3]);
    ToriDraw_SceneElementRemove(f.scene, ids[15]);
    other.u.model.model = ToriDraw_ModelNew(3, 1, 0);
    ToriDraw_SceneElementSetModel(f.scene, ids[16], other);
    replacement = ToriDraw_SceneElementAdd(f.scene);
    another.u.model.model = ToriDraw_ModelNew(3, 1, 0);
    ToriDraw_SceneElementSetModel(f.scene, replacement, another);

    trspk_host_hide_changed(f.scene);
    trspk_host_zone_bake(5, 5, tag, 0, parts[0].vertices / 2u, parts[0].vertices / 2u);
    CHECK(f.records_baked == COUNT - 2 && f.faces_read == (COUNT - 2) * FACES,
        "the rest, but for the two (%d records)", f.records_baked);
    CHECK(trspk_host_zone_buffer(5, 5, tag, 0) && trspk_host_zone_send(5, 5, tag, 0), "sent");

    /* What the next picture is told: the new models come by themselves, and are drawn outside the zone. */
    told = ToriDraw_SceneEvents(f.scene);
    for( int i = 0; i < told->count; i++ )
        loads += told->events[i].kind == TORIDRAW_EVENT_MODEL_LOAD &&
                 (told->events[i].element_id == ids[16] || told->events[i].element_id == replacement);
    CHECK(loads == 2, "both new models are still told of (%d)", loads);
    feed(&f, &fed);
    for( int i = 0; i < COUNT; i++ )
        drawn += trspk_zone_place(f.bake.zones, ids[i], 0, 0, &placement);
    CHECK(drawn == COUNT - 3, "the zone draws the others (%d)", drawn);
    CHECK(!trspk_zone_place(f.bake.zones, ids[3], 0, 0, &placement), "and not the one baked before it went");
    CHECK(!trspk_zone_place(f.bake.zones, replacement, 0, 0, &placement), "the new loc is none of its");
    fake_free(&f);
}

static void
test_scene_zones(void)
{
    struct Fake f;
    struct Fed fed;
    ToriDraw_ZoneId stays;
    ToriDraw_ZoneId goes;
    ToriDraw_ZoneId next;
    uint32_t tag;
    int uploads;
    printf("TEST: the scene's zones -- landed, gone on, replaced, freed, found again\n");
    fake_init(&f);
    ToriDraw_SceneZonesPresent(f.scene, 0, 3200, 3200, 104);
    stays = scene_version(&f, 405, 402, 4);
    goes = scene_version(&f, 400, 402, 5);
    ToriDraw_SceneZoneLanded(f.scene, stays, 0u);
    ToriDraw_SceneZoneLanded(f.scene, goes, 0u);
    feed(&f, &fed);
    CHECK(fed.presents == 1 && fed.begins == 2, "sent");
    CHECK(!drawn_right(&f, stays), "not up");
    all_up(&f);
    ToriDraw_SceneZoneShow(f.scene, stays, TORIDRAW_ZONE_ID_NONE);
    ToriDraw_SceneZoneShow(f.scene, goes, TORIDRAW_ZONE_ID_NONE);
    CHECK(drawn_right(&f, stays) && drawn_right(&f, goes), "where the scene has them");
    /* The window moves east by two zones: one goes on, one is left. */
    ToriDraw_SceneZonesPresent(f.scene, 0, 3216, 3200, 104);
    feed(&f, &fed);
    CHECK(fed.presents == 1 && fed.begins == 0 && fed.keeps == 0, "no command for what goes on");
    CHECK(drawn_right(&f, stays), "it stands where the scene has it now");
    tag = ToriDraw_SceneZoneTag(f.scene, goes);
    CHECK(ToriDraw_SceneZoneFree(f.scene, goes, 100), "the one that is left is freed");
    feed(&f, &fed);
    CHECK(fed.unbinds == 1 && fed.drops == 0, "its content is good still");
    /* Back again: found. */
    uploads = f.uploads;
    ToriDraw_SceneZonesPresent(f.scene, 0, 3200, 3200, 104);
    goes = scene_version(&f, 400, 402, 5);
    CHECK(trspk_host_zone_claim(400, 402, tag), "the renderer has it");
    ToriDraw_SceneZoneLanded(f.scene, goes, tag);
    feed(&f, &fed);
    CHECK(fed.keeps == 1 && fed.begins == 0, "kept");
    CHECK(drawn_right(&f, goes) && drawn_right(&f, stays) && f.uploads == uploads, "drawn, with nothing sent");
    /* A newer version takes its place; the older stands in until it is up. */
    next = scene_version(&f, 400, 402, 5);
    ToriDraw_SceneZonePair(f.scene, next, goes);
    ToriDraw_SceneZoneStandIn(f.scene, next, goes);
    ToriDraw_SceneZoneLanded(f.scene, next, 0u);
    feed(&f, &fed);
    CHECK(drawn_right(&f, goes) && !drawn_right(&f, next), "the older is drawn");
    all_up(&f);
    ToriDraw_SceneZoneShow(f.scene, next, goes);
    ToriDraw_SceneZoneChange(f.scene, goes);
    CHECK(ToriDraw_SceneZoneFree(f.scene, goes, 100), "and freed");
    feed(&f, &fed);
    CHECK(fed.drops == 1 && fed.unbinds == 0, "the game had changed it: dropped");
    CHECK(drawn_right(&f, next), "the newer is drawn");
    CHECK(!trspk_host_zone_claim(400, 402, tag), "and the older not found again");
    /* The pool is cleared: every zone ends by its own event. */
    ToriDraw_SceneClearPool(f.scene, TORIDRAW_SCENE_POOL_STATIC);
    feed(&f, &fed);
    CHECK(fed.unbinds + fed.drops == 2, "both");
    frames(&f, 3);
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

/* ---- a lane's side (trspk_zone_lane.h) ---------------------------------------- */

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
    CHECK(bring_up(&f, 3, 4, 9u), "up");
    frames(&f, (int)TRSPK_ZONE_WHOLE_FRAMES + 2);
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
    CHECK(strstr(line, "uploads=1 kb=0 frames=0 made=1 reused=0 reused_up=0 chunked=0 evicted=0 found=0 gpu_mb=5") != NULL, "the window line (%s)", line);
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

#if !defined(_WIN32)
/* One past each table whose need follows the world: the program ends, in a build
 * without asserts as well. */
static void
ask_past(int which)
{
    struct Fake f;
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position position;
    fake_init(&f);
    memset(&model, 0, sizeof(model));
    memset(&position, 0, sizeof(position));
    if( which == 0 )
    {
        for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
        {
            trspk_zone_begin(&f.bake, (int)(z % 256u), (int)(z / 256u), 1u);
            trspk_zone_end(&f.bake, (int)(z % 256u), (int)(z / 256u));
        }
        if( f.bake.zones->high != TRSPK_ZONE_CAP )
            _exit(3);
        trspk_zone_begin(&f.bake, 0, 200, 1u);
    }
    else if( which == 1 )
    {
        trspk_zone_begin(&f.bake, 1, 1, 1u);
        trspk_zone_add(&f.bake, 1, 1, 7, 0, 0, 3u, model, &position);
        f.bake.zones->part_count = TRSPK_PART_CAP;
        trspk_zone_end(&f.bake, 1, 1);
    }
    else if( which == 2 )
    {
        trspk_zone_begin(&f.bake, 1, 1, 1u);
        trspk_zone_add(&f.bake, 1, 1, 7, 0, 0, TRSPK_POSE_MAX_VERTICES + 3u, model, &position);
    }
    else
    {
        struct TRSPK_Triangles triangles;
        struct TRSPK_VBO* const vbo = trspk_vbo_create(1024u, TRSPK_VERTEX_FORMAT_GLES2_OS1);
        memset(&triangles, 0, sizeof(triangles));
        if( which == 3 )
            (void)trspk_modelarena_load(
                trspk_modelarena_create(vbo, &triangles, TRSPK_PAGE_VERTICES, 4u), 7, 0, TRSPK_POSE_MAX_VERTICES + 3u);
        else
            (void)trspk_vbo_place(vbo, 0u, TRSPK_POSE_MAX_VERTICES + 3u);
    }
}

static void
test_nothing_past_a_table(void)
{
    static char const* const names[] = { "a zone", "a part", "a record", "a model of the arena", "a run of a VBO" };
    printf("TEST: past a table that follows the world the program ends\n");
    for( int i = 0; i < 5; i++ )
    {
        int status = 0;
        pid_t child;
        fflush(stdout);
        child = fork();
        if( child == 0 )
        {
            ask_past(i);
            _exit(0);
        }
        CHECK(child > 0 && waitpid(child, &status, 0) == child, "the child ran");
        CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, "%s too many (status %d)", names[i], status);
    }
}
#endif

int
main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
#if !defined(_WIN32)
    test_nothing_past_a_table();
#endif
    test_class_sizes();
    test_table();
    test_the_game_decides();
    test_hidden_records();
    test_two_versions();
    test_frames_in_flight();
    test_drops_spread();
    test_held_zone_found_again();
    test_eviction_order();
    test_buffer_classes();
    test_buffers_bounded();
    test_a_smaller_picture();
    test_largest_window();
    test_gpu_lost();
    test_cut_by_tile();
    printf("TEST: any order of zones begun, brought up, unbound, dropped, claimed, kept and lost\n");
    for( uint64_t seed = 1u; seed <= 500u && g_failures < 20; seed++ )
        test_any_order(seed);
    test_scene_zones();
    test_changed_while_baked();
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
