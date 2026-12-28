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
    table->free_record = -1;
    table->free_part = TRSPK_PART_NONE;
    table->anchor_next = true;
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
    {
        TRSPK_FREE(table->zones[z].records);
        TRSPK_FREE(table->zones[z].cut);
        TRSPK_FREE(table->zones[z].parts);
        TRSPK_FREE(table->zones[z].part_sizes);
    }
    TRSPK_FREE(table->records);
    TRSPK_FREE(table->parts);
    TRSPK_FREE(table->free_buffers);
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

uint32_t
trspk_zone_named(
    struct TRSPK_ZoneTable const* table,
    int zone_x,
    int zone_z,
    uint32_t tag)
{
    assert(table);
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

#define TRSPK_ZONE_FREE_NONE UINT32_MAX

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

/* Free buffer `i` taken off the list (for a part). */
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

/* A free buffer for `vertices` that no frame in flight reads: of its class,
 * oldest first; failing that, of the next classes up, the smallest first
 * (TRSPK_ZONE_CLASS_UP: the spare a reuse may carry is bounded). Its place on
 * the list, or TRSPK_ZONE_FREE_NONE. */
static uint32_t
trspk_zone_free_find(
    struct TRSPK_Bake const* bake,
    uint32_t vertices)
{
    struct TRSPK_ZoneTable const* table = bake->zones;
    assert(trspk_zone_class_vertices(vertices) == vertices);
    for( uint32_t step = 0u; step <= TRSPK_ZONE_CLASS_UP; step++ )
    {
        uint32_t const want = trspk_zone_class_up(vertices, step);
        for( uint32_t i = 0u; i < table->free_count; i++ )
            if( table->free_buffers[i].vertices == want && trspk_zone_free_ready(bake, &table->free_buffers[i]) )
                return i;
    }
    return TRSPK_ZONE_FREE_NONE;
}

bool
trspk_zone_buffer_free(
    struct TRSPK_Bake const* bake,
    uint32_t vertices)
{
    assert(bake);
    return trspk_zone_free_find(bake, vertices) != TRSPK_ZONE_FREE_NONE;
}

/* Zone `z` holds no bound zone's content, and nothing may still read it. */
static bool
trspk_zone_may_go(
    struct TRSPK_Bake const* bake,
    struct TRSPK_Zone const* zone)
{
    if( zone->state == TRSPK_ZONE_FREE || zone->bound || zone->claimed )
        return false;
    return !zone->drawn || (int32_t)(bake->frame_serial - (zone->drawn_frame + TRSPK_BAKE_FRAMES_IN_FLIGHT)) >= 0;
}

/* The held zone to go first: one that was dropped, then the farthest from the
 * player. TRSPK_ZONE_CAP: none may. */
static uint32_t
trspk_zone_farthest(struct TRSPK_Bake const* bake)
{
    struct TRSPK_ZoneTable const* table = bake->zones;
    int64_t const at_x = table->player_said ? table->player_x : table->window_x + table->window_size / 2;
    int64_t const at_z = table->player_said ? table->player_z : table->window_z + table->window_size / 2;
    uint32_t farthest = TRSPK_ZONE_CAP;
    int64_t most = -1;
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        int64_t const dx = zone->zone_x - at_x;
        int64_t const dz = zone->zone_z - at_z;
        int64_t const far = zone->dropping ? INT64_MAX : dx * dx + dz * dz;
        if( far <= most || !trspk_zone_may_go(bake, zone) )
            continue;
        most = far;
        farthest = z;
    }
    return farthest;
}

/* The farthest held zone's buffers onto the free list. False: none may go. */
static bool
trspk_zone_evict(struct TRSPK_Bake* bake)
{
    uint32_t const z = trspk_zone_farthest(bake);
    if( z == TRSPK_ZONE_CAP )
        return false;
    bake->zones->zones_evicted += bake->zones->zones[z].dropping ? 0u : 1u;
    trspk_zone_release(bake, z);
    return true;
}

/* The oldest free buffer no frame in flight reads deleted. False: none. */
static bool
trspk_zone_free_delete_one(struct TRSPK_Bake* bake)
{
    struct TRSPK_ZoneTable const* table = bake->zones;
    for( uint32_t i = 0u; i < table->free_count; i++ )
        if( trspk_zone_free_ready(bake, &table->free_buffers[i]) )
        {
            trspk_zone_free_delete(bake, i);
            return true;
        }
    return false;
}

/* The vertices in buffers of the zones drawn. */
static uint64_t
trspk_zone_drawn_vertices(struct TRSPK_ZoneTable const* table)
{
    uint64_t vertices = 0u;
    for( uint32_t z = 0u; z < table->high; z++ )
        if( table->zones[z].presented )
            vertices += table->zones[z].buffer_vertices;
    return vertices;
}

uint64_t
trspk_zone_budget_bytes(struct TRSPK_Bake const* bake)
{
    struct TRSPK_ZoneTable const* table;
    uint64_t picture;
    uint64_t bytes;
    assert(bake);
    table = bake->zones;
    picture = trspk_zone_drawn_vertices(table);
    if( table->picture_vertices > picture )
        picture = table->picture_vertices;
    bytes = picture * bake->caps.vertex_bytes;
    if( bake->caps.ahead_bytes > 0u )
        bytes += bake->caps.ahead_bytes;
    else
        bytes += bake->caps.low_memory ? TRSPK_ZONE_AHEAD_BYTES_LOW : TRSPK_ZONE_AHEAD_BYTES;
    if( bake->caps.gpu_world_cap_bytes > 0u && bytes > bake->caps.gpu_world_cap_bytes )
        bytes = bake->caps.gpu_world_cap_bytes;
    return bytes;
}

uint32_t
trspk_zone_buffer_take(
    struct TRSPK_Bake* bake,
    uint32_t vertices,
    uint32_t* out_vertices)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    uint64_t const budget = trspk_zone_budget_bytes(bake);
    uint32_t found;
    uint32_t buffer;
    assert(out_vertices);
    /* An evicted zone's buffers may fit: looked for again each time. */
    while( (found = trspk_zone_free_find(bake, vertices)) == TRSPK_ZONE_FREE_NONE &&
           (table->buffer_vertices + vertices) * bake->caps.vertex_bytes > budget )
        if( !trspk_zone_free_delete_one(bake) && !trspk_zone_evict(bake) )
            break;
    if( found != TRSPK_ZONE_FREE_NONE )
    {
        *out_vertices = table->free_buffers[found].vertices;
        table->buffers_reused++;
        if( *out_vertices > vertices )
            table->buffers_reused_up++;
        return trspk_zone_free_take(table, found);
    }
    buffer = bake->backend.buffer_create(bake->backend.ctx, vertices, true);
    if( !buffer )
        return 0u;
    *out_vertices = vertices;
    table->buffers_made++;
    table->buffer_vertices += vertices;
    if( table->buffer_vertices > table->buffer_vertices_high )
        table->buffer_vertices_high = table->buffer_vertices;
    trspk_bake_prof_pool(bake);
    return buffer;
}

bool
trspk_zone_over_budget(struct TRSPK_Bake const* bake)
{
    assert(bake);
    return bake->zones->buffer_vertices * bake->caps.vertex_bytes > trspk_zone_budget_bytes(bake);
}

bool
trspk_zone_trim_one(struct TRSPK_Bake* bake)
{
    assert(bake);
    return trspk_zone_free_delete_one(bake) || trspk_zone_evict(bake);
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
    if( table->free_count == table->free_cap )
    {
        uint32_t const cap = table->free_cap ? table->free_cap * 2u : 256u;
        struct TRSPK_ZoneBuffer* grown =
            (struct TRSPK_ZoneBuffer*)TRSPK_REALLOC(table->free_buffers, (size_t)cap * sizeof(*grown));
        assert(grown);
        table->free_buffers = grown;
        table->free_cap = cap;
    }
    table->free_buffers[table->free_count].buffer = buffer;
    table->free_buffers[table->free_count].vertices = vertices;
    table->free_buffers[table->free_count].ready_frame = ready_frame;
    table->free_count++;
    table->free_vertices += vertices;
}

void
trspk_zone_bake_forget(
    struct TRSPK_Bake* bake,
    uint32_t zone)
{
    struct TRSPK_ZoneTable* table;
    assert(bake);
    table = bake->zones;
    if( table->baking != zone )
        return;
    table->baking = TRSPK_ZONE_CAP;
    table->bakes_abandoned++;
}

/* ---- the parts ------------------------------------------------------------- */

static uint32_t
trspk_zone_part_new(
    struct TRSPK_ZoneTable* table,
    uint32_t z,
    uint32_t first_record)
{
    struct TRSPK_Part* part;
    uint32_t p = table->free_part;
    if( p != TRSPK_PART_NONE )
        table->free_part = table->parts[p].next_free;
    else
    {
        /* Four a zone of the largest window: a zone of the busiest city has
         * three (Varrock, 741 over 229). */
        assert(table->part_count < TRSPK_PART_CAP);
        if( table->part_count == table->part_cap )
        {
            uint32_t const cap = table->part_cap ? table->part_cap * 2u : 1024u;
            struct TRSPK_Part* grown = (struct TRSPK_Part*)TRSPK_REALLOC(table->parts, (size_t)cap * sizeof(*grown));
            assert(grown);
            table->parts = grown;
            table->part_cap = cap;
        }
        p = table->part_count++;
    }
    part = &table->parts[p];
    memset(part, 0, sizeof(*part));
    part->zone = z;
    part->first_record = first_record;
    return p;
}

/* The zone's tile a record stands on, in the order of the cut: squares of tiles
 * in squares (the bits of x and z in turn), so that a part is a patch of ground
 * from wherever it is seen. */
static uint32_t
trspk_zone_record_tile(struct TRSPK_ZoneRecord const* record)
{
    int const last = TRSPK_ZONE_TILES - 1;
    int const tile = TRSPK_ZONE_UNITS / TRSPK_ZONE_TILES;
    int x = record->position.x / tile;
    int z = record->position.z / tile;
    x = x < 0 ? 0 : x > last ? last : x;
    z = z < 0 ? 0 : z > last ? last : z;
    return (uint32_t)((x & 1) | (z & 1) << 1 | (x & 2) << 1 | (z & 2) << 2 | (x & 4) << 2 | (z & 4) << 3);
}

/* Its records by tile, those of one in arrival order. A painter draws a tile at
 * a time, and each change of part is a draw; and of a part that is a patch of
 * ground, fewer are in view. In arrival order (the zone's ground, then its walls,
 * then its locs) a frame in Varrock made 446 opaque draws in the painter and 468
 * in the depth pass, by tile 291 and 271; with a buffer a zone 197 and 228 (GL3,
 * 2026-12-27). */
static void
trspk_zone_cut_order(
    struct TRSPK_ZoneTable const* table,
    struct TRSPK_Zone* zone)
{
    uint32_t first[TRSPK_ZONE_TILES * TRSPK_ZONE_TILES + 1] = { 0u };
    if( zone->record_count > zone->cut_cap )
    {
        zone->cut = (int*)TRSPK_REALLOC(zone->cut, (size_t)zone->record_cap * sizeof(*zone->cut));
        assert(zone->cut);
        zone->cut_cap = zone->record_cap;
    }
    for( uint32_t i = 0u; i < zone->record_count; i++ )
        first[trspk_zone_record_tile(&table->records[zone->records[i]]) + 1u]++;
    for( uint32_t t = 0u; t < TRSPK_ZONE_TILES * TRSPK_ZONE_TILES; t++ )
        first[t + 1u] += first[t];
    for( uint32_t i = 0u; i < zone->record_count; i++ )
        zone->cut[first[trspk_zone_record_tile(&table->records[zone->records[i]])]++] = zone->records[i];
}

/* Zone `z`, ENDed, into parts: whole records by tile, as many as
 * TRSPK_ZONE_PART_BYTES holds, by the vertices they announce. (A Post-TFA
 * record's projector run comes on top, and hidden records and faces come off:
 * over 800 zones the bake was 0.99 of what was announced.) */
static void
trspk_zone_cut(
    struct TRSPK_Bake* bake,
    uint32_t z)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    struct TRSPK_Zone* zone = &table->zones[z];
    uint32_t const most = TRSPK_ZONE_PART_BYTES / bake->caps.vertex_bytes;
    uint32_t vertices = 0u;
    assert(zone->part_count == 0u);
    trspk_zone_cut_order(table, zone);
    for( uint32_t i = 0u; i < zone->record_count; i++ )
    {
        struct TRSPK_ZoneRecord* record = &table->records[zone->cut[i]];
        if( zone->part_count == 0u || vertices + record->vertex_count > most )
        {
            if( zone->part_count == zone->part_cap )
            {
                uint32_t const cap = zone->part_cap ? zone->part_cap * 2u : 4u;
                zone->parts = (uint32_t*)TRSPK_REALLOC(zone->parts, (size_t)cap * sizeof(*zone->parts));
                assert(zone->parts);
                zone->part_sizes =
                    (struct TRSPK_ZonePart*)TRSPK_REALLOC(zone->part_sizes, (size_t)cap * sizeof(*zone->part_sizes));
                assert(zone->part_sizes);
                zone->part_cap = cap;
            }
            zone->parts[zone->part_count++] = trspk_zone_part_new(table, z, i);
            vertices = 0u;
        }
        vertices += record->vertex_count;
        record->part = zone->parts[zone->part_count - 1u];
        table->parts[record->part].record_count++;
        zone->part_sizes[zone->part_count - 1u].vertices = vertices;
        zone->part_sizes[zone->part_count - 1u].bytes = vertices * bake->caps.vertex_bytes;
    }
}

void
trspk_zone_parts_reset(
    struct TRSPK_Bake* bake,
    uint32_t zone_slot)
{
    struct TRSPK_ZoneTable* table;
    struct TRSPK_Zone* zone;
    assert(bake);
    table = bake->zones;
    zone = &table->zones[zone_slot];
    trspk_zone_bake_forget(bake, zone_slot);
    for( uint32_t i = 0u; i < zone->part_count; i++ )
    {
        struct TRSPK_Part* part = &table->parts[zone->parts[i]];
        if( part->buffer )
            trspk_zone_buffer_release(bake,
                part->buffer,
                part->buffer_vertices,
                zone->drawn ? zone->drawn_frame + TRSPK_BAKE_FRAMES_IN_FLIGHT : bake->frame_serial);
        part->buffer = 0u;
        part->buffer_vertices = 0u;
        part->used_vertices = 0u;
        part->up = false;
    }
    for( uint32_t i = 0u; i < zone->record_count; i++ )
        table->records[zone->records[i]].vertex_base = UINT32_MAX;
    zone->parts_up = 0u;
    zone->buffer_vertices = 0u;
    zone->used_vertices = 0u;
    zone->drawn = false;
}

/* ---- the table ------------------------------------------------------------ */

void
trspk_zone_release(
    struct TRSPK_Bake* bake,
    uint32_t z)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    struct TRSPK_Zone* zone = &table->zones[z];
    assert(zone->state != TRSPK_ZONE_FREE);
    if( bake->backend.zone_dropped )
        bake->backend.zone_dropped(bake->backend.ctx, z);
    /* A bake under way of it is given up: the scratch is the next part's. */
    trspk_zone_parts_reset(bake, z);
    for( uint32_t i = 0u; i < zone->part_count; i++ )
    {
        table->parts[zone->parts[i]].zone = TRSPK_ZONE_CAP;
        table->parts[zone->parts[i]].next_free = table->free_part;
        table->free_part = zone->parts[i];
    }
    zone->part_count = 0u;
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
    zone->bound = false;
    zone->claimed = false;
    zone->pending = false;
    zone->presented = false;
    zone->kept = false;
    zone->wanted = false;
    while( table->high > 0u && table->zones[table->high - 1u].state == TRSPK_ZONE_FREE )
        table->high--;
    table->active_frame = bake->frame_serial;
}

/* Zone `z`, not bound, will not be found again: released over the next frame
 * steps. */
static void
trspk_zone_drop_later(
    struct TRSPK_Bake* bake,
    uint32_t z)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    table->zones[z].dropping = true;
    assert(table->drop_count < TRSPK_ZONE_CAP);
    table->drops[table->drop_count++] = z;
    table->drop_frame = bake->frame_serial;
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
    assert(trspk_zone_named(table, zone_x, zone_z, tag) == TRSPK_ZONE_CAP);
    /* What was held of this place and not asked for is not what is there now. */
    for( z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone const* old = &table->zones[z];
        if( old->state != TRSPK_ZONE_FREE && old->zone_x == zone_x && old->zone_z == zone_z && !old->bound &&
            !old->claimed && !old->dropping )
            trspk_zone_drop_later(bake, z);
    }
    for( z = 0u; z < table->high; z++ )
        if( table->zones[z].state == TRSPK_ZONE_FREE )
            break;
    if( z == TRSPK_ZONE_CAP )
    {
        /* Zones without a buffer take no room on the GPU but a slot here. */
        bool const evicted = trspk_zone_evict(bake);
        /* The largest window and what is drawn of the one before: the scene drops what it no
         * longer presents, and holds a window to TORIDRAW_ZONE_WINDOW_MAX_SIDE. */
        assert(evicted);
        (void)evicted;
        for( z = 0u; table->zones[z].state != TRSPK_ZONE_FREE; z++ )
            ;
    }
    if( z == table->high )
        table->high++;
    zone = &table->zones[z];
    zone->state = TRSPK_ZONE_RECEIVING;
    zone->zone_x = zone_x;
    zone->zone_z = zone_z;
    zone->tag = tag;
    zone->bound = true;
    zone->claimed = false;
    zone->cleared = false;
    zone->hosted = false;
    zone->parts_up = 0u;
    zone->pending = true;
    zone->presented = false;
    zone->kept = false;
    zone->wanted = false;
    zone->dropping = false;
    zone->drawn = false;
    zone->joined = false;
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
        record->part = TRSPK_PART_NONE;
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
    trspk_zone_cut(bake, (uint32_t)(zone - table->zones));
    zone->state = TRSPK_ZONE_QUEUED;
    assert(table->queue_count < TRSPK_ZONE_CAP);
    table->queue[table->queue_count++] = (uint32_t)(zone - table->zones);
}

/* Zone `z`'s elements go: no draw finds its records, and nothing keeps it. */
static void
trspk_zone_records_unbind(
    struct TRSPK_Bake* bake,
    uint32_t z)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    struct TRSPK_Zone* zone = &table->zones[z];
    if( bake->backend.zone_unbound )
        bake->backend.zone_unbound(bake->backend.ctx, z);
    for( uint32_t i = 0u; i < zone->record_count; i++ )
    {
        trspk_zone_record_unlink(table, zone->records[i]);
        table->records[zone->records[i]].hidden = true;
    }
    zone->bound = false;
    zone->presented = false;
    zone->pending = false;
    zone->kept = false;
    zone->wanted = false;
    zone->joined = false;
}

void
trspk_zone_unbind(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint32_t tag)
{
    struct TRSPK_Zone* zone;
    uint32_t z;
    assert(bake);
    z = trspk_zone_named(bake->zones, zone_x, zone_z, tag);
    /* The scene names only what it sent this renderer. */
    assert(z < TRSPK_ZONE_CAP);
    zone = &bake->zones->zones[z];
    assert(!zone->dropping);
    /* Bound, or claimed and not kept after all: not twice. */
    assert(zone->bound || zone->claimed);
    zone->claimed = false;
    bake->zones->active_frame = bake->frame_serial;
    /* Not all of it is up: what there is of it is no zone. And one with nothing
     * on the GPU is nothing to hold. */
    if( zone->state != TRSPK_ZONE_UPLOADED || zone->buffer_vertices == 0u )
    {
        trspk_zone_release(bake, z);
        return;
    }
    trspk_zone_records_unbind(bake, z);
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
    z = trspk_zone_named(bake->zones, zone_x, zone_z, tag);
    /* The scene drops only what it sent this renderer, once. */
    assert(z < TRSPK_ZONE_CAP);
    zone = &bake->zones->zones[z];
    assert(!zone->dropping);
    zone->claimed = false;
    bake->zones->active_frame = bake->frame_serial;
    /* Up, it goes over the next frames (GPU MEMORY). Anything else (one still to
     * be baked) goes now. */
    if( zone->state != TRSPK_ZONE_UPLOADED )
    {
        trspk_zone_release(bake, z);
        return;
    }
    trspk_zone_records_unbind(bake, z);
    trspk_zone_drop_later(bake, z);
}

bool
trspk_zone_claim(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint32_t tag)
{
    struct TRSPK_Zone* zone;
    uint32_t z;
    assert(bake);
    z = trspk_zone_named(bake->zones, zone_x, zone_z, tag);
    if( z == TRSPK_ZONE_CAP )
        return false;
    zone = &bake->zones->zones[z];
    /* Its ZONE_UNBIND comes before it is asked for again. */
    assert(!zone->bound);
    if( zone->dropping )
        return false;
    assert(zone->state == TRSPK_ZONE_UPLOADED);
    zone->claimed = true;
    bake->zones->zones_found++;
    return true;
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
    table->picture_vertices = 0u;
    table->anchor_next = true;
    table->window_whole = true;
    table->since_begun = false;
    /* Nothing is presented: nothing is being replaced. */
    trspk_bake_set_world_pending(bake, false);
}

/* A kept zone the present draws holds a record the new scene draws that was
 * never baked (hidden before its zone's bake, and not hidden again by the
 * hides that came with the keep: its ANIM_LOADs). */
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

/* Zone `z`, kept, baked again (trspk_zone_kept_unbaked). Its buffers go as
 * a dropped zone's do, and what the lane keyed by its records with it. */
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
    trspk_zone_parts_reset(bake, z);
    zone->state = TRSPK_ZONE_QUEUED;
    assert(table->queue_count < TRSPK_ZONE_CAP);
    table->queue[table->queue_count++] = z;
    table->zones_requeued++;
}

/* Zone `z` can be drawn: said to the scene, which waits for it if it is one of a
 * window that is coming in. */
void
trspk_zone_say_up(
    struct TRSPK_Bake* bake,
    uint32_t z)
{
    struct TRSPK_Zone const* zone = &bake->zones->zones[z];
    struct ToriDraw_Scene* scene = *bake->backend.scene;

    assert(zone->state == TRSPK_ZONE_UPLOADED);
    if( scene )
        ToriDraw_SceneStreamZoneUp(scene, zone->zone_x, zone->zone_z, zone->tag);
}

void
trspk_zone_join_window(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint32_t tag)
{
    struct TRSPK_Zone* zone;
    uint32_t z;
    assert(bake);
    z = trspk_zone_named(bake->zones, zone_x, zone_z, tag);
    /* Just ended or kept. */
    assert(z < TRSPK_ZONE_CAP);
    zone = &bake->zones->zones[z];
    assert(trspk_zone_in_window(bake->zones, zone));
    zone->joined = true;
    zone->presented = true;
    zone->pending = false;
    if( zone->kept && trspk_zone_kept_unbaked(bake->zones, zone) )
        trspk_zone_requeue(bake, z);
    zone->kept = false;
    if( zone->state == TRSPK_ZONE_UPLOADED )
        trspk_zone_say_up(bake, z);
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
    z = trspk_zone_named(table, zone_x, zone_z, tag);
    /* The scene keeps only a zone it sent this renderer, ended. */
    assert(z < TRSPK_ZONE_CAP);
    zone = &table->zones[z];
    assert(zone->state == TRSPK_ZONE_QUEUED || zone->state == TRSPK_ZONE_UPLOADED);
    /* Held, it was claimed: else it could have been evicted meanwhile. */
    assert(zone->bound || zone->claimed);
    if( table->baking == z || (zone->state == TRSPK_ZONE_QUEUED && zone->parts_up > 0u) )
    {
        /* Part baked: what there is was baked from the records as they were (a
         * hide since, the old scene's models). It starts again from its first
         * record, and what the lane keyed by its records goes. */
        if( bake->backend.zone_dropped )
            bake->backend.zone_dropped(bake->backend.ctx, z);
        trspk_zone_parts_reset(bake, z);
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
        /* The new scene's element is as built: the old one's hides go. One
         * with a track is hidden again by its ANIM_LOAD, and is from here on,
         * so a zone that joins at its keep is not baked again for it. */
        record->hidden = entry->animated;
    }
    assert(i == zone->record_count);
    /* The window to come's, begun last at its coordinate. */
    zone->serial = table->serial++;
    zone->bound = true;
    zone->claimed = false;
    zone->cleared = false;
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
    /* The lane's retained group went with them: what comes into it now is the
     * next window's. */
    table->anchor_next = true;
    /* The drawn window's elements are gone (a pending window's are the next
     * scene's): its records name none, are found by no draw and baked no
     * more, until a ZONE_KEEP names the new ones or a ZONE_DROP takes them. */
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone* zone = &table->zones[z];
        if( zone->state == TRSPK_ZONE_FREE || !zone->bound || zone->pending )
            continue;
        zone->cleared = true;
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
    /* One that joined after the present is no hole: the scene goes on drawing
     * what it replaces, or leaves its place black. */
    for( uint32_t z = 0u; z < table->high; z++ )
        if( table->zones[z].presented && !table->zones[z].joined &&
            table->zones[z].state != TRSPK_ZONE_UPLOADED )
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
    stats->chunked = table->zones_chunked - table->counts_mark.chunked;
    table->counts_mark.buffers_made = table->buffers_made;
    table->counts_mark.buffers_reused = table->buffers_reused;
    table->counts_mark.buffers_reused_up = table->buffers_reused_up;
    table->counts_mark.chunked = table->zones_chunked;
}

/* The window's base becomes another (THE ANCHOR): the tracks' positions are of
 * the new one from here on. */
static void
trspk_anchor_window(
    struct TRSPK_Bake* bake,
    int base_x,
    int base_z,
    int size)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    int const dx = base_x - table->anchor_x;
    int const dz = base_z - table->anchor_z;
    if( table->anchor_next )
    {
        table->anchor_x = base_x;
        table->anchor_z = base_z;
        table->anchor_next = false;
        return;
    }
    if( bake->anim_tracks && (base_x != table->window_x || base_z != table->window_z) )
        trspk_anim_tracks_shift(bake->anim_tracks, (table->window_x - base_x) * TRSPK_ZONE_UNITS,
            (table->window_z - base_z) * TRSPK_ZONE_UNITS);
    if( dx >= -TRSPK_ANCHOR_ZONES && dz >= -TRSPK_ANCHOR_ZONES && dx + size <= TRSPK_ANCHOR_ZONES &&
        dz + size <= TRSPK_ANCHOR_ZONES )
        return;
    /* A window larger than that is out of a 16-bit vertex's reach from any
     * anchor: from its own base, as it always was. */
    if( dx == 0 && dz == 0 )
        return;
    if( bake->backend.poses_moved )
        bake->backend.poses_moved(bake->backend.ctx);
    table->anchor_x = base_x;
    table->anchor_z = base_z;
}

struct ToriDraw_Position
trspk_retained_place(
    struct TRSPK_ZoneTable const* table,
    struct ToriDraw_Position const* position)
{
    struct ToriDraw_Position placed;
    int x;
    int z;
    assert(position);
    placed = *position;
    trspk_retained_origin(table, &x, &z);
    placed.x -= x;
    placed.z -= z;
    return placed;
}

void
trspk_retained_origin(
    struct TRSPK_ZoneTable const* table,
    int* out_x,
    int* out_z)
{
    assert(table);
    assert(out_x);
    assert(out_z);
    *out_x = table->anchor_next ? 0 : (table->anchor_x - table->window_x) * TRSPK_ZONE_UNITS;
    *out_z = table->anchor_next ? 0 : (table->anchor_z - table->window_z) * TRSPK_ZONE_UNITS;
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
    trspk_anchor_window(bake, base_zone_x, base_zone_z, size_zones);
    table->window_x = base_zone_x;
    table->window_z = base_zone_z;
    table->window_size = size_zones;
    table->picture_vertices = trspk_zone_drawn_vertices(table);
    /* Which of a coordinate's zones is drawn is the scene's to say, by the
     * elements it draws: an older one stands in until the newer is up. The
     * latest begun is the one the window waits for. By the window's
     * cells, its slot (TRSPK_ZONE_CAP none). */
    latest = (uint32_t*)TRSPK_MALLOC((size_t)size_zones * (size_t)size_zones * sizeof(*latest));
    assert(latest);
    for( int i = 0; i < size_zones * size_zones; i++ )
        latest[i] = TRSPK_ZONE_CAP;
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        int cell;
        if( zone->state == TRSPK_ZONE_FREE || !zone->bound || !trspk_zone_in_window(table, zone) )
            continue;
        cell = (zone->zone_x - base_zone_x) + (zone->zone_z - base_zone_z) * size_zones;
        if( latest[cell] == TRSPK_ZONE_CAP || (int32_t)(zone->serial - table->zones[latest[cell]].serial) > 0 )
            latest[cell] = z;
    }
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone* zone = &table->zones[z];
        bool latest_here;
        if( zone->state == TRSPK_ZONE_FREE || !zone->bound )
            continue;
        zone->presented = trspk_zone_in_window(table, zone) && !zone->cleared;
        latest_here = zone->presented &&
                      latest[(zone->zone_x - base_zone_x) + (zone->zone_z - base_zone_z) * size_zones] == z;
        if( zone->presented && !latest_here )
            zone->joined = true; /* no hole: the later one is waited for */
        if( zone->presented && zone->kept && trspk_zone_kept_unbaked(table, zone) )
            trspk_zone_requeue(bake, z);
        if( latest_here )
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
        /* Sent or kept for this window: part of it now. */
        zone->pending = zone->pending && !zone->presented;
        zone->kept = false;
    }
    TRSPK_FREE(latest);
    stats.frames = table->since_begun ? bake->frame_serial - table->since_first_frame : 0u;
    trspk_zone_counts_take(table, &stats);
    table->present_serial++;
    table->since_begun = false;
    table->presented_stats = stats;
    table->present_frame = bake->frame_serial;
    table->after_uploads = 0u;
    table->after_bytes = 0u;
    table->active_frame = bake->frame_serial;
    table->window_whole = trspk_zone_window_whole(table);
    /* Not all up: the replace path until it is (the bake's step ends it). */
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
        if( table->zones[z].bound )
            vertices += table->zones[z].used_vertices;
    return vertices * vertex_bytes;
}
