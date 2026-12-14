#include "trspk_zone.h"
#include "trspk_bake.h"
#include "trspk_bake_profiling.h"
#include "../trspk_alloc.h"
#include "toridraw_element_id.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* The static world's zones (trspk_zone.h): the table, its records, its
 * buffers and the commands. The scheduling -- the hold, the after-frame bake
 * and upload, the prepared and whole reports -- is trspk_bake.c's. */

struct TRSPK_ZoneTable*
trspk_zone_table_new(enum TRSPK_VertexFormat format)
{
    struct TRSPK_ZoneTable* table = (struct TRSPK_ZoneTable*)TRSPK_MALLOC(sizeof(*table));
    assert(table);
    memset(table, 0, sizeof(*table));
    table->open = TRSPK_ZONE_CAP;
    table->baking = TRSPK_ZONE_CAP;
    /* Nothing measured yet: the keep vertices (trspk_zone_free_cap_update). */
    table->need_vertices[0] = UINT64_MAX;
    table->need_vertices[1] = UINT64_MAX;
    table->free_record = -1;
    table->scratch = trspk_vbo_create(0u, format);
    assert(table->scratch);
    trspk_vbo_set_label(table->scratch, "zone scratch");
    return table;
}

void
trspk_zone_table_free(struct TRSPK_ZoneTable* table)
{
    if( !table )
        return;
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
        TRSPK_FREE(table->zones[z].records);
    TRSPK_FREE(table->records);
    TRSPK_FREE(table->element_head);
    trspk_vbo_free(table->scratch);
    trspk_triangles_free(&table->scratch_triangles);
    TRSPK_FREE(table);
}

uint32_t
trspk_zone_class_vertices(uint32_t vertices)
{
    uint32_t size = TRSPK_ZONE_CLASS_MIN;
    assert(vertices <= (1u << 30));
    /* 2^k, then 1.25, 1.5 and 1.75 x 2^k: at most a quarter spare. */
    while( size < vertices )
    {
        for( uint32_t quarter = 5u; quarter <= 7u; quarter++ )
        {
            uint32_t const between = size / 4u * quarter;
            if( vertices <= between )
                return between;
        }
        size *= 2u;
    }
    return size;
}

/* The live zone at (zone_x, zone_z) with `tag`, TRSPK_ZONE_CAP none. */
static uint32_t
trspk_zone_lookup(
    struct TRSPK_ZoneTable const* table,
    int zone_x,
    int zone_z,
    uint32_t tag)
{
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        if( zone->state != TRSPK_ZONE_FREE && zone->zone_x == zone_x && zone->zone_z == zone_z && zone->tag == tag )
            return z;
    }
    return TRSPK_ZONE_CAP;
}

static bool
trspk_zone_in_window(
    struct TRSPK_ZoneTable const* table,
    struct TRSPK_Zone const* zone)
{
    return table->window_size > 0 && zone->zone_x >= table->window_x &&
           zone->zone_x < table->window_x + table->window_size && zone->zone_z >= table->window_z &&
           zone->zone_z < table->window_z + table->window_size;
}

void
trspk_zone_queue_remove(
    struct TRSPK_ZoneTable* table,
    uint32_t zone)
{
    for( uint32_t i = 0u; i < table->queue_count; i++ )
    {
        if( table->queue[i] != zone )
            continue;
        memmove(&table->queue[i], &table->queue[i + 1u], (size_t)(table->queue_count - i - 1u) * sizeof(table->queue[0]));
        table->queue_count--;
        return;
    }
}

/* Record `r` off its element's chain (a few records long at most): it names
 * no element. */
static void
trspk_zone_record_unlink(
    struct TRSPK_ZoneTable* table,
    int r)
{
    struct TRSPK_ZoneRecord* record = &table->records[r];
    int* link;
    if( record->element_id < 0 )
        return;
    link = &table->element_head[record->element_id];
    while( *link != r )
    {
        assert(*link >= 0);
        link = &table->records[*link].next;
    }
    *link = record->next;
    record->next = -1;
    record->element_id = -1;
}

/* Record `r` names element index `index` (it names none). */
static void
trspk_zone_record_link(
    struct TRSPK_ZoneTable* table,
    int r,
    int index)
{
    struct TRSPK_ZoneRecord* record = &table->records[r];
    assert(index >= 0);
    assert(record->element_id < 0);
    if( (uint32_t)index >= table->element_cap )
    {
        uint32_t cap = table->element_cap ? table->element_cap : 4096u;
        int* grown;
        while( cap <= (uint32_t)index )
            cap *= 2u;
        grown = (int*)TRSPK_REALLOC(table->element_head, (size_t)cap * sizeof(*grown));
        assert(grown);
        for( uint32_t i = table->element_cap; i < cap; i++ )
            grown[i] = -1;
        table->element_head = grown;
        table->element_cap = cap;
    }
    record->element_id = index;
    record->next = table->element_head[index];
    table->element_head[index] = r;
}

/* ---- the buffers ---------------------------------------------------------- */

static bool
trspk_zone_free_ready(
    struct TRSPK_Bake const* bake,
    struct TRSPK_ZoneBuffer const* spare)
{
    return (int32_t)(bake->frame_serial - spare->ready_frame) >= 0;
}

/* Free buffer `i` deleted. */
static void
trspk_zone_free_delete(
    struct TRSPK_Bake* bake,
    uint32_t i)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    assert(i < table->free_count);
    bake->backend.buffer_delete(bake->backend.ctx, table->free_buffers[i].buffer);
    table->buffers_deleted++;
    table->free_vertices -= table->free_buffers[i].vertices;
    table->buffer_vertices -= table->free_buffers[i].vertices;
    memmove(&table->free_buffers[i], &table->free_buffers[i + 1u],
        (size_t)(table->free_count - i - 1u) * sizeof(table->free_buffers[0]));
    table->free_count--;
    trspk_bake_prof_pool(bake);
}

/* Free buffer `i` taken off the list (for a zone). */
static uint32_t
trspk_zone_free_take(
    struct TRSPK_ZoneTable* table,
    uint32_t i)
{
    uint32_t const buffer = table->free_buffers[i].buffer;
    assert(i < table->free_count);
    table->free_vertices -= table->free_buffers[i].vertices;
    memmove(&table->free_buffers[i], &table->free_buffers[i + 1u],
        (size_t)(table->free_count - i - 1u) * sizeof(table->free_buffers[0]));
    table->free_count--;
    return buffer;
}

/* The class `steps` classes above `class_vertices` (a class itself). */
static uint32_t
trspk_zone_class_up(
    uint32_t class_vertices,
    uint32_t steps)
{
    for( uint32_t i = 0u; i < steps; i++ )
        class_vertices = trspk_zone_class_vertices(class_vertices + 1u);
    return class_vertices;
}

uint32_t
trspk_zone_buffer_take(
    struct TRSPK_Bake* bake,
    uint32_t vertices,
    uint32_t* out_vertices)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    uint64_t const cap_bytes = bake->caps.gpu_world_cap_bytes;
    uint32_t buffer;
    assert(out_vertices);
    assert(trspk_zone_class_vertices(vertices) == vertices);
    /* A free buffer no frame in flight reads: of its class, oldest first;
     * failing that, of the next classes up, the smallest first
     * (TRSPK_ZONE_CLASS_UP: the spare a reuse may carry is bounded). */
    for( uint32_t step = 0u; step <= TRSPK_ZONE_CLASS_UP; step++ )
    {
        uint32_t const want = trspk_zone_class_up(vertices, step);
        for( uint32_t i = 0u; i < table->free_count; i++ )
        {
            struct TRSPK_ZoneBuffer const* spare = &table->free_buffers[i];
            if( spare->vertices != want || !trspk_zone_free_ready(bake, spare) )
                continue;
            *out_vertices = spare->vertices;
            buffer = trspk_zone_free_take(table, i);
            table->buffers_reused++;
            if( step > 0u )
                table->buffers_reused_up++;
            table->taken_vertices += *out_vertices;
            return buffer;
        }
    }
    /* None fits: a new one. While the presented window has holes (a build
     * in place, a window presented before it was up: the replace path) free
     * buffers no frame reads, of as many vertices, go first, oldest first --
     * the window being built is paid for out of the free list, not on top of
     * it, so the list neither survives nor grows across a build in place (a
     * lane with no GPU cap, D3D9 and GL3, has nothing else that bounds it).
     * Otherwise the free list stays (what it holds is the next zones' to
     * take) unless the lane's GPU cap would be passed: then free buffers no
     * frame reads go first, oldest first, until it is not. */
    if( bake->replacing || !table->window_whole )
    {
        uint64_t freed = 0u;
        for( uint32_t i = 0u; i < table->free_count && freed < vertices; )
        {
            if( !trspk_zone_free_ready(bake, &table->free_buffers[i]) )
            {
                i++;
                continue;
            }
            freed += table->free_buffers[i].vertices;
            trspk_zone_free_delete(bake, i);
        }
    }
    if( cap_bytes > 0u )
        for( uint32_t i = 0u;
             i < table->free_count && (table->buffer_vertices + vertices) * bake->caps.vertex_bytes > cap_bytes; )
        {
            if( !trspk_zone_free_ready(bake, &table->free_buffers[i]) )
            {
                i++;
                continue;
            }
            trspk_zone_free_delete(bake, i);
        }
    buffer = bake->backend.buffer_create(bake->backend.ctx, vertices, true);
    if( !buffer )
        return 0u;
    *out_vertices = vertices;
    table->buffers_made++;
    table->buffer_vertices += vertices;
    table->taken_vertices += vertices;
    if( table->buffer_vertices > table->buffer_vertices_high )
        table->buffer_vertices_high = table->buffer_vertices;
    trspk_bake_prof_pool(bake);
    return buffer;
}

void
trspk_zone_free_trim(
    struct TRSPK_Bake* bake,
    bool idle)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    /* Past its count or its bytes: the oldest go first (the least likely to
     * fit what comes), in flight or not -- deleting is not writing. */
    while( table->free_count > TRSPK_ZONE_FREE_MAX ||
           (table->free_count > 0u && table->free_vertices > table->free_vertices_cap) )
        trspk_zone_free_delete(bake, 0u);
    if( idle && table->free_count > 0u && trspk_zone_free_ready(bake, &table->free_buffers[0]) )
        trspk_zone_free_delete(bake, 0u);
}

void
trspk_zone_free_cap_update(struct TRSPK_Bake* bake)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    uint64_t const keep =
        bake->caps.low_memory ? TRSPK_ZONE_FREE_KEEP_VERTICES_LOW : TRSPK_ZONE_FREE_KEEP_VERTICES;
    uint64_t need;
    /* What the window just presented took, and the one before it: a rebuild
     * needs about what the last ones did (a walk sends a few columns of
     * zones; a teleport or a first build, a whole window: the keep vertices
     * bound it). */
    if( table->taken_vertices > 0u )
    {
        /* A present that took nothing (every zone kept) says nothing of
         * what the next rebuild needs. */
        table->need_vertices[1] = table->need_vertices[0];
        table->need_vertices[0] = table->taken_vertices;
        table->taken_vertices = 0u;
    }
    need = table->need_vertices[0] > table->need_vertices[1] ? table->need_vertices[0] : table->need_vertices[1];
    table->free_vertices_cap = need < keep ? need : keep;
    trspk_zone_free_trim(bake, false);
}

void
trspk_zone_buffer_release(
    struct TRSPK_Bake* bake,
    uint32_t buffer,
    uint32_t vertices,
    uint32_t ready_frame)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    assert(buffer);
    if( table->free_count == TRSPK_ZONE_FREE_MAX )
        trspk_zone_free_delete(bake, 0u);
    table->free_buffers[table->free_count].buffer = buffer;
    table->free_buffers[table->free_count].vertices = vertices;
    table->free_buffers[table->free_count].ready_frame = ready_frame;
    table->free_count++;
    table->free_vertices += vertices;
    trspk_zone_free_trim(bake, false);
}

bool
trspk_zone_premade_step(struct TRSPK_Bake* bake)
{
    struct TRSPK_ZoneTable* table;
    uint32_t const quiet = bake->frame_serial - bake->zones->active_frame;
    uint32_t class_vertices = 0u;
    uint32_t buffer;
    assert(bake);
    table = bake->zones;
    /* Idle: a window up and whole, nothing to bake, drop or show, the zones
     * quiet a while -- and not idle so long the free list went
     * (TRSPK_ZONE_IDLE_RELEASE_FRAMES: that memory is given back, not made
     * again). */
    if( table->window_size == 0 || !table->window_whole || table->queue_count > 0u ||
        table->baking != TRSPK_ZONE_CAP || table->drop_count > 0u || quiet < TRSPK_ZONE_PREMADE_QUIET_FRAMES ||
        quiet >= TRSPK_ZONE_IDLE_RELEASE_FRAMES || table->free_count >= TRSPK_ZONE_FREE_MAX )
        return false;
    /* The class of the next presented zone with a buffer, in slot order: the
     * window's own mix of sizes is the best guess of the next one's. */
    for( uint32_t n = 0u; n < table->high && class_vertices == 0u; n++ )
    {
        struct TRSPK_Zone const* zone;
        table->premade_cursor = table->premade_cursor + 1u < table->high ? table->premade_cursor + 1u : 0u;
        zone = &table->zones[table->premade_cursor];
        if( zone->presented && zone->buffer )
            class_vertices = zone->buffer_vertices;
    }
    if( class_vertices == 0u || table->free_vertices + class_vertices > table->free_vertices_cap )
        return false;
    if( bake->caps.gpu_world_cap_bytes > 0u &&
        (table->buffer_vertices + class_vertices) * bake->caps.vertex_bytes > bake->caps.gpu_world_cap_bytes )
        return false;
    buffer = bake->backend.buffer_create(bake->backend.ctx, class_vertices, true);
    if( !buffer )
        return false;
    table->buffers_premade++;
    table->buffer_vertices += class_vertices;
    if( table->buffer_vertices > table->buffer_vertices_high )
        table->buffer_vertices_high = table->buffer_vertices;
    /* Never drawn: written from now. Not a zone event (the idle clock runs
     * on). */
    trspk_zone_buffer_release(bake, buffer, class_vertices, bake->frame_serial);
    trspk_bake_prof_pool(bake);
    return true;
}

void
trspk_zone_bake_forget(
    struct TRSPK_ZoneTable* table,
    uint32_t zone)
{
    assert(table);
    if( table->baking != zone )
        return;
    table->baking = TRSPK_ZONE_CAP;
    table->baking_next = 0u;
    table->bakes_abandoned++;
}

/* ---- the table ------------------------------------------------------------ */

/* Zone `z`'s records and buffer go; the slot is free. */
static void
trspk_zone_release(
    struct TRSPK_Bake* bake,
    uint32_t z)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    struct TRSPK_Zone* zone = &table->zones[z];
    assert(zone->state != TRSPK_ZONE_FREE);
    if( bake->backend.zone_dropped )
        bake->backend.zone_dropped(bake->backend.ctx, z);
    /* A bake under way of it is given up: the scratch is the next zone's. */
    trspk_zone_bake_forget(table, z);
    for( uint32_t i = 0u; i < zone->record_count; i++ )
    {
        int const r = zone->records[i];
        struct TRSPK_ZoneRecord* record = &table->records[r];
        trspk_zone_record_unlink(table, r);
        record->next = table->free_record;
        table->free_record = r;
        assert(table->live_records > 0u);
        table->live_records--;
    }
    if( zone->buffer )
        trspk_zone_buffer_release(bake,
            zone->buffer,
            zone->buffer_vertices,
            zone->drawn ? zone->drawn_frame + TRSPK_BAKE_FRAMES_IN_FLIGHT : bake->frame_serial);
    if( zone->state == TRSPK_ZONE_QUEUED )
        trspk_zone_queue_remove(table, z);
    if( zone->dropping )
    {
        for( uint32_t i = 0u; i < table->drop_count; i++ )
        {
            if( table->drops[i] != z )
                continue;
            memmove(&table->drops[i], &table->drops[i + 1u], (size_t)(table->drop_count - i - 1u) * sizeof(table->drops[0]));
            table->drop_count--;
            break;
        }
        zone->dropping = false;
    }
    if( table->open == z )
        table->open = TRSPK_ZONE_CAP;
    zone->state = TRSPK_ZONE_FREE;
    zone->record_count = 0u;
    zone->record_vertices = 0u;
    zone->buffer = 0u;
    zone->buffer_vertices = 0u;
    zone->used_vertices = 0u;
    zone->pending = false;
    zone->presented = false;
    zone->kept = false;
    zone->wanted = false;
    zone->drawn = false;
    while( table->high > 0u && table->zones[table->high - 1u].state == TRSPK_ZONE_FREE )
        table->high--;
    table->active_frame = bake->frame_serial;
}

void
trspk_zone_begin(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint32_t tag)
{
    struct TRSPK_ZoneTable* table;
    struct TRSPK_Zone* zone;
    uint32_t z;
    assert(bake);
    table = bake->zones;
    /* One zone at a time: its END comes before the next BEGIN. */
    assert(table->open == TRSPK_ZONE_CAP);
    /* A coordinate and tag the renderer holds is kept, not sent again. */
    assert(trspk_zone_lookup(table, zone_x, zone_z, tag) == TRSPK_ZONE_CAP);
    for( z = 0u; z < table->high; z++ )
        if( table->zones[z].state == TRSPK_ZONE_FREE )
            break;
    /* The largest window and a stage beside it: the scene drops what it no
     * longer presents, and holds a window to TORIDRAW_ZONE_WINDOW_MAX_SIDE. */
    assert(z < TRSPK_ZONE_CAP);
    if( z == table->high )
        table->high++;
    zone = &table->zones[z];
    zone->state = TRSPK_ZONE_RECEIVING;
    zone->zone_x = zone_x;
    zone->zone_z = zone_z;
    zone->tag = tag;
    zone->pending = true;
    zone->presented = false;
    zone->kept = false;
    zone->wanted = false;
    zone->dropping = false;
    zone->drawn = false;
    zone->serial = table->serial++;
    zone->record_count = 0u;
    zone->record_vertices = 0u;
    table->open = z;
    if( !table->since_begun )
    {
        table->since_begun = true;
        table->since_first_frame = bake->frame_serial;
        trspk_bake_prof_event(bake, "begin", 0u, 0u);
    }
    table->active_frame = bake->frame_serial;
}

/* The record of (element index, track, pose) in zone `z`, -1. */
static int
trspk_zone_record_in(
    struct TRSPK_ZoneTable const* table,
    uint32_t z,
    int index,
    int anim_index,
    int pose_id)
{
    if( (uint32_t)index >= table->element_cap )
        return -1;
    for( int r = table->element_head[index]; r >= 0; r = table->records[r].next )
    {
        struct TRSPK_ZoneRecord const* record = &table->records[r];
        if( record->zone == z && record->anim_index == anim_index && record->pose_id == pose_id )
            return r;
    }
    return -1;
}

void
trspk_zone_add(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    int element_id,
    int anim_index,
    int pose_id,
    uint32_t vertex_count,
    struct ToriDraw_ModelHandle model,
    const struct ToriDraw_Position* position)
{
    struct TRSPK_ZoneTable* table;
    int const index = ToriDraw_ElementIndexOfRaw(element_id);
    struct TRSPK_Zone* zone;
    struct TRSPK_ZoneRecord* record;
    int r;
    assert(bake);
    assert(position);
    assert(index >= 0);
    assert(vertex_count > 0u);
    /* A record is placed whole in one page of the scratch. */
    assert(vertex_count <= TRSPK_POSE_MAX_VERTICES);
    table = bake->zones;
    /* An add belongs to the zone its BEGIN opened. */
    assert(table->open < TRSPK_ZONE_CAP);
    zone = &table->zones[table->open];
    assert(zone->zone_x == zone_x);
    assert(zone->zone_z == zone_z);
    (void)zone_x; /* read by the asserts alone under NDEBUG */
    (void)zone_z;
    r = trspk_zone_record_in(table, table->open, index, anim_index, pose_id);
    if( r >= 0 )
    {
        /* Sent again before the END: the pose is the later one. */
        record = &table->records[r];
        zone->record_vertices -= record->vertex_count;
    }
    else
    {
        if( table->free_record >= 0 )
        {
            r = table->free_record;
            table->free_record = table->records[r].next;
        }
        else
        {
            if( table->record_count == table->record_cap )
            {
                uint32_t const cap = table->record_cap ? table->record_cap * 2u : 4096u;
                struct TRSPK_ZoneRecord* grown =
                    (struct TRSPK_ZoneRecord*)TRSPK_REALLOC(table->records, (size_t)cap * sizeof(*grown));
                assert(grown);
                table->records = grown;
                table->record_cap = cap;
            }
            r = (int)table->record_count++;
        }
        if( zone->record_count == zone->record_cap )
        {
            uint32_t const cap = zone->record_cap ? zone->record_cap * 2u : 64u;
            int* grown = (int*)TRSPK_REALLOC(zone->records, (size_t)cap * sizeof(*grown));
            assert(grown);
            zone->records = grown;
            zone->record_cap = cap;
        }
        zone->records[zone->record_count++] = r;
        record = &table->records[r];
        record->element_id = -1;
        record->anim_index = anim_index;
        record->pose_id = pose_id;
        record->zone = table->open;
        record->hidden = false;
        trspk_zone_record_link(table, r, index);
        table->live_records++;
    }
    record->vertex_count = vertex_count;
    record->vertex_base = UINT32_MAX;
    record->model = model;
    record->position = *position;
    zone->record_vertices += vertex_count;
    table->active_frame = bake->frame_serial;
}

void
trspk_zone_end(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z)
{
    struct TRSPK_ZoneTable* table;
    struct TRSPK_Zone* zone;
    assert(bake);
    table = bake->zones;
    assert(table->open < TRSPK_ZONE_CAP);
    zone = &table->zones[table->open];
    assert(zone->zone_x == zone_x);
    assert(zone->zone_z == zone_z);
    (void)zone_x;
    (void)zone_z;
    assert(zone->state == TRSPK_ZONE_RECEIVING);
    table->open = TRSPK_ZONE_CAP;
    if( zone->record_count == 0u )
    {
        /* Nothing to draw (open water, the edge of the map): drawable as it
         * is, with no buffer. */
        zone->state = TRSPK_ZONE_UPLOADED;
        return;
    }
    zone->state = TRSPK_ZONE_QUEUED;
    assert(table->queue_count < TRSPK_ZONE_CAP);
    table->queue[table->queue_count++] = (uint32_t)(zone - table->zones);
}

void
trspk_zone_drop(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint32_t tag)
{
    struct TRSPK_Zone* zone;
    uint32_t z;
    assert(bake);
    z = trspk_zone_lookup(bake->zones, zone_x, zone_z, tag);
    /* The scene drops only what it sent this renderer, once. */
    assert(z < TRSPK_ZONE_CAP);
    zone = &bake->zones->zones[z];
    assert(!zone->dropping);
    /* Up and out of every window (the drops after a present): nothing draws
     * it, so it goes over the next frames (THE BUFFERS). Anything else -- a
     * stage's zone, one still to be baked -- goes now. */
    if( zone->state == TRSPK_ZONE_UPLOADED && !zone->pending && !zone->presented )
    {
        struct TRSPK_ZoneTable* table = bake->zones;
        zone->dropping = true;
        zone->wanted = false;
        assert(table->drop_count < TRSPK_ZONE_CAP);
        table->drops[table->drop_count++] = z;
        table->drop_frame = bake->frame_serial;
        table->active_frame = bake->frame_serial;
        return;
    }
    trspk_zone_release(bake, z);
}

uint32_t
trspk_zone_drops_release(
    struct TRSPK_Bake* bake,
    uint32_t record_budget)
{
    struct TRSPK_ZoneTable* table;
    uint32_t records = 0u;
    assert(bake);
    table = bake->zones;
    while( table->drop_count > 0u && (records == 0u || records < record_budget) )
    {
        uint32_t const z = table->drops[0];
        records += table->zones[z].record_count + 1u;
        /* Off the front of the list (trspk_zone_release finds it there). */
        trspk_zone_release(bake, z);
    }
    /* Their buffers joined the free list, each held to its cap as it came
     * (trspk_zone_buffer_release). */
    return table->drop_count;
}

void
trspk_zone_drop_all(struct TRSPK_Bake* bake)
{
    struct TRSPK_ZoneTable* table;
    assert(bake);
    table = bake->zones;
    for( uint32_t z = table->high; z > 0u; z-- )
        if( table->zones[z - 1u].state != TRSPK_ZONE_FREE )
            trspk_zone_release(bake, z - 1u);
    assert(table->high == 0u);
    assert(table->drop_count == 0u);
    table->window_size = 0;
    table->window_whole = true;
    table->since_begun = false;
    table->since_uploads = 0u;
    table->since_bytes = 0u;
    /* Nothing is presented: nothing is being replaced. */
    trspk_bake_set_world_pending(bake, false);
}

/* A kept zone the present draws holds a record the new scene draws that was
 * never baked (hidden before its zone's bake, and not hidden again by the
 * hides that came with the keep: the adoption's ANIM_LOADs). */
static bool
trspk_zone_kept_unbaked(
    struct TRSPK_ZoneTable const* table,
    struct TRSPK_Zone const* zone)
{
    if( zone->state != TRSPK_ZONE_UPLOADED )
        return false;
    for( uint32_t i = 0u; i < zone->record_count; i++ )
    {
        struct TRSPK_ZoneRecord const* record = &table->records[zone->records[i]];
        if( !record->hidden && record->vertex_base == UINT32_MAX )
            return true;
    }
    return false;
}

/* Zone `z`, kept, baked again (trspk_zone_kept_unbaked). Its buffer goes as
 * a dropped zone's does, and what the lane keyed by its records with it. */
static void
trspk_zone_requeue(
    struct TRSPK_Bake* bake,
    uint32_t z)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    struct TRSPK_Zone* zone = &table->zones[z];
    assert(zone->state == TRSPK_ZONE_UPLOADED);
    if( bake->backend.zone_dropped )
        bake->backend.zone_dropped(bake->backend.ctx, z);
    if( zone->buffer )
        trspk_zone_buffer_release(bake,
            zone->buffer,
            zone->buffer_vertices,
            zone->drawn ? zone->drawn_frame + TRSPK_BAKE_FRAMES_IN_FLIGHT : bake->frame_serial);
    zone->buffer = 0u;
    zone->buffer_vertices = 0u;
    zone->used_vertices = 0u;
    zone->drawn = false;
    for( uint32_t i = 0u; i < zone->record_count; i++ )
        table->records[zone->records[i]].vertex_base = UINT32_MAX;
    zone->state = TRSPK_ZONE_QUEUED;
    assert(table->queue_count < TRSPK_ZONE_CAP);
    table->queue[table->queue_count++] = z;
    table->zones_requeued++;
}

void
trspk_zone_keep(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint32_t tag,
    const struct ToriDraw_ZoneKeepEntry* keep,
    int keep_count)
{
    struct TRSPK_ZoneTable* table;
    struct TRSPK_Zone* zone;
    uint32_t z;
    uint32_t i = 0u;
    assert(bake);
    assert(keep_count >= 0);
    assert(keep || keep_count == 0);
    table = bake->zones;
    assert(table->open == TRSPK_ZONE_CAP);
    z = trspk_zone_lookup(table, zone_x, zone_z, tag);
    /* The scene keeps only a zone it sent this renderer, ended. */
    assert(z < TRSPK_ZONE_CAP);
    zone = &table->zones[z];
    assert(zone->state == TRSPK_ZONE_QUEUED || zone->state == TRSPK_ZONE_UPLOADED);
    if( table->baking == z )
    {
        /* Part baked: what is in the scratch was baked from the records as
         * they were (a hide since, the old scene's models). It starts again
         * from its first record, and what the lane keyed by its records goes. */
        if( bake->backend.zone_dropped )
            bake->backend.zone_dropped(bake->backend.ctx, z);
        trspk_zone_bake_forget(table, z);
        for( uint32_t r = 0u; r < zone->record_count; r++ )
            table->records[zone->records[r]].vertex_base = UINT32_MAX;
    }
    for( int n = 0; n < keep_count; n++ )
    {
        struct ToriDraw_ZoneKeepEntry const* entry = &keep[n];
        struct TRSPK_ZoneRecord* record;
        int r;
        /* Not an add a lane takes as a record (trspk_zone_record_fits): it
         * was not one when the zone was sent either. */
        if( !trspk_zone_record_fits(entry->face_count) )
            continue;
        /* The scene keeps a zone only when its members are the records,
         * one for one, in order. */
        assert(i < zone->record_count);
        r = zone->records[i++];
        record = &table->records[r];
        assert(record->vertex_count == (uint32_t)entry->face_count * 3u);
        trspk_zone_record_unlink(table, r);
        if( entry->element_id < 0 )
        {
            /* No element is this record now: drawn no more, and never baked
             * again (its model went with its element). */
            record->hidden = true;
            continue;
        }
        trspk_zone_record_link(table, r, ToriDraw_ElementIndexOfRaw(entry->element_id));
        record->model = entry->model;
        /* The new scene's element is as built: the old one's hides go (the
         * present bakes the zone again if it draws one never baked). */
        record->hidden = false;
    }
    assert(i == zone->record_count);
    /* The window to come's, begun last at its coordinate. */
    zone->serial = table->serial++;
    zone->pending = true;
    zone->kept = true;
    zone->wanted = false;
    table->active_frame = bake->frame_serial;
}

void
trspk_zone_world_clear(
    struct TRSPK_Bake* bake,
    bool scene_reset)
{
    struct TRSPK_ZoneTable* table;
    assert(bake);
    if( scene_reset )
    {
        trspk_zone_drop_all(bake);
        return;
    }
    table = bake->zones;
    /* The drawn window's elements are gone (a pending window's are the next
     * scene's): its records name none, are found by no draw and baked no
     * more, until a ZONE_KEEP names the new ones or a ZONE_DROP takes them. */
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        if( zone->state == TRSPK_ZONE_FREE || zone->pending )
            continue;
        for( uint32_t i = 0u; i < zone->record_count; i++ )
        {
            trspk_zone_record_unlink(table, zone->records[i]);
            table->records[zone->records[i]].hidden = true;
        }
    }
}

bool
trspk_zone_window_whole(struct TRSPK_ZoneTable const* table)
{
    assert(table);
    for( uint32_t z = 0u; z < table->high; z++ )
        if( table->zones[z].presented && table->zones[z].state != TRSPK_ZONE_UPLOADED )
            return false;
    return true;
}

bool
trspk_zone_pending_uploaded(struct TRSPK_ZoneTable const* table)
{
    assert(table);
    for( uint32_t z = 0u; z < table->high; z++ )
        if( table->zones[z].pending && table->zones[z].state != TRSPK_ZONE_UPLOADED )
            return false;
    return true;
}

bool
trspk_zone_any_presented(struct TRSPK_ZoneTable const* table)
{
    assert(table);
    for( uint32_t z = 0u; z < table->high; z++ )
        if( table->zones[z].presented )
            return true;
    return false;
}

void
trspk_zone_counts_take(
    struct TRSPK_ZoneTable* table,
    struct TRSPK_ZoneWindowStats* stats)
{
    assert(table);
    assert(stats);
    stats->buffers_made = table->buffers_made - table->counts_mark.buffers_made;
    stats->buffers_reused = table->buffers_reused - table->counts_mark.buffers_reused;
    stats->buffers_reused_up = table->buffers_reused_up - table->counts_mark.buffers_reused_up;
    stats->buffers_premade = table->buffers_premade - table->counts_mark.buffers_premade;
    stats->chunked = table->zones_chunked - table->counts_mark.chunked;
    table->counts_mark.buffers_made = table->buffers_made;
    table->counts_mark.buffers_reused = table->buffers_reused;
    table->counts_mark.buffers_reused_up = table->buffers_reused_up;
    table->counts_mark.buffers_premade = table->buffers_premade;
    table->counts_mark.chunked = table->zones_chunked;
}

void
trspk_zone_present(
    struct TRSPK_Bake* bake,
    int base_zone_x,
    int base_zone_z,
    int size_zones)
{
    struct TRSPK_ZoneTable* table;
    struct TRSPK_ZoneWindowStats stats;
    struct ToriDraw_Scene* scene;
    uint32_t* latest;
    assert(bake);
    assert(size_zones > 0);
    assert(size_zones <= TORIDRAW_ZONE_WINDOW_MAX_SIDE);
    table = bake->zones;
    scene = *bake->backend.scene;
    /* Every zone of the window is ENDed before it is presented. */
    assert(table->open == TRSPK_ZONE_CAP);
    memset(&stats, 0, sizeof(stats));
    stats.base_x = base_zone_x;
    stats.base_z = base_zone_z;
    stats.size = size_zones;
    table->window_x = base_zone_x;
    table->window_z = base_zone_z;
    table->window_size = size_zones;
    /* One zone a coordinate is drawn: the latest begun. The scene drops the
     * one a window replaces before it presents; a zone still live at the
     * coordinate (sent for another window: a stage the build in place
     * presenting now did not cancel) stays live, undrawn. By the window's
     * cells, the slot of each one's latest zone (TRSPK_ZONE_CAP none). */
    latest = (uint32_t*)TRSPK_MALLOC((size_t)size_zones * (size_t)size_zones * sizeof(*latest));
    assert(latest);
    for( int i = 0; i < size_zones * size_zones; i++ )
        latest[i] = TRSPK_ZONE_CAP;
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        int cell;
        if( zone->state == TRSPK_ZONE_FREE || zone->dropping || !trspk_zone_in_window(table, zone) )
            continue;
        cell = (zone->zone_x - base_zone_x) + (zone->zone_z - base_zone_z) * size_zones;
        if( latest[cell] == TRSPK_ZONE_CAP || (int32_t)(zone->serial - table->zones[latest[cell]].serial) > 0 )
            latest[cell] = z;
    }
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone* zone = &table->zones[z];
        if( zone->state == TRSPK_ZONE_FREE || zone->dropping )
            continue;
        zone->presented = trspk_zone_in_window(table, zone) &&
                          latest[(zone->zone_x - base_zone_x) + (zone->zone_z - base_zone_z) * size_zones] == z;
        if( zone->presented && zone->kept && trspk_zone_kept_unbaked(table, zone) )
            trspk_zone_requeue(bake, z);
        if( zone->presented )
        {
            stats.zones++;
            stats.uploaded += zone->state == TRSPK_ZONE_UPLOADED ? 1u : 0u;
            /* Kept (ZONE_KEEP: its hides went there), or sent for it. */
            if( zone->kept )
            {
                stats.kept++;
                stats.kept_bytes += (uint64_t)zone->used_vertices * bake->caps.vertex_bytes;
            }
            else
                stats.fresh += zone->pending ? 1u : 0u;
        }
        /* Sent or kept for this window: part of it now. A zone sent for
         * another (a stage the build in place presenting now did not cancel)
         * is still that window's. */
        zone->pending = zone->pending && !zone->presented;
        zone->kept = false;
    }
    TRSPK_FREE(latest);
    stats.uploads = table->since_uploads;
    stats.bytes = table->since_bytes;
    stats.frames = table->since_begun ? bake->frame_serial - table->since_first_frame : 0u;
    trspk_zone_counts_take(table, &stats);
    table->present_serial++;
    table->since_begun = false;
    table->since_uploads = 0u;
    table->since_bytes = 0u;
    table->presented_stats = stats;
    table->present_frame = bake->frame_serial;
    table->after_uploads = 0u;
    table->after_bytes = 0u;
    table->active_frame = bake->frame_serial;
    table->window_whole = trspk_zone_window_whole(table);
    /* The free list's cap from what this window and the last took: the
     * drops that follow are kept to it (THE BUFFERS). */
    trspk_zone_free_cap_update(bake);
    /* Not all up: the replace path until it is (trspk_bake_frame ends it). */
    trspk_bake_set_world_pending(bake, !table->window_whole);
    if( scene )
        ToriDraw_SceneWorldReplaceTaken(scene);
    trspk_bake_prof_event(bake, "present", stats.zones, stats.zones - stats.uploaded);
    if( bake->backend.zone_window )
        bake->backend.zone_window(bake->backend.ctx, "present", &stats);
}

void
trspk_zone_hide(
    struct TRSPK_Bake* bake,
    int element_id)
{
    struct TRSPK_ZoneTable* table;
    int index;
    assert(bake);
    table = bake->zones;
    if( element_id < 0 )
        return;
    index = ToriDraw_ElementIndexOfRaw(element_id);
    if( (uint32_t)index >= table->element_cap )
        return;
    for( int r = table->element_head[index]; r >= 0; r = table->records[r].next )
        table->records[r].hidden = true;
}

int
trspk_zone_find(
    struct TRSPK_ZoneTable const* table,
    int element_id,
    int anim_index,
    int pose_id)
{
    int index;
    assert(table);
    if( element_id < 0 )
        return -1;
    index = ToriDraw_ElementIndexOfRaw(element_id);
    if( (uint32_t)index >= table->element_cap )
        return -1;
    for( int r = table->element_head[index]; r >= 0; r = table->records[r].next )
    {
        struct TRSPK_ZoneRecord const* record = &table->records[r];
        if( record->anim_index != anim_index || record->pose_id != pose_id || record->hidden ||
            !table->zones[record->zone].presented )
            continue;
        return r;
    }
    return -1;
}

void
trspk_zone_origin(
    struct TRSPK_ZoneTable const* table,
    uint32_t zone,
    int* out_x,
    int* out_z)
{
    assert(table);
    assert(zone < TRSPK_ZONE_CAP);
    assert(out_x);
    assert(out_z);
    *out_x = (table->zones[zone].zone_x - table->window_x) * TRSPK_ZONE_UNITS;
    *out_z = (table->zones[zone].zone_z - table->window_z) * TRSPK_ZONE_UNITS;
}

uint64_t
trspk_zone_gpu_bytes(
    struct TRSPK_ZoneTable const* table,
    uint32_t vertex_bytes)
{
    assert(table);
    return table->buffer_vertices * vertex_bytes;
}

uint64_t
trspk_zone_filled_bytes(
    struct TRSPK_ZoneTable const* table,
    uint32_t vertex_bytes)
{
    uint64_t vertices = 0u;
    assert(table);
    for( uint32_t z = 0u; z < table->high; z++ )
        if( table->zones[z].buffer )
            vertices += table->zones[z].used_vertices;
    return vertices * vertex_bytes;
}
