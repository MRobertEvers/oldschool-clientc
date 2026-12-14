#include "trspk_zone.h"
#include "trspk_bake.h"
#include "../trspk_alloc.h"
#include "toridraw_element_id.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* The zoned static world (trspk_zone.h): the table, its records and the
 * commands. The scheduling -- the hold, the after-frame bake and upload, the
 * prepared and whole reports -- is trspk_bake.c's, beside the world build's. */

struct TRSPK_ZoneTable*
trspk_zone_table_new(enum TRSPK_VertexFormat format)
{
    struct TRSPK_ZoneTable* table = (struct TRSPK_ZoneTable*)TRSPK_MALLOC(sizeof(*table));
    assert(table);
    memset(table, 0, sizeof(*table));
    table->open = TRSPK_ZONE_CAP;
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
    /* 2^k, then 3 * 2^(k-1) between it and 2^(k+1): at most a third spare. */
    while( size < vertices )
    {
        uint32_t const between = size + size / 2u;
        if( vertices <= between )
            return between;
        size *= 2u;
    }
    return size;
}

static struct TRSPK_ZoneTable*
trspk_zone_table(struct TRSPK_Bake* bake)
{
    assert(bake);
    /* Only a zoned lane is sent zone commands (ToriDraw_SceneSetZoneCommands). */
    assert(bake->zones);
    return bake->zones;
}

/* The live zone at (zone_x, zone_z) with `key`, TRSPK_ZONE_CAP none. */
static uint32_t
trspk_zone_lookup(
    struct TRSPK_ZoneTable const* table,
    int zone_x,
    int zone_z,
    uint64_t key)
{
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        if( zone->state != TRSPK_ZONE_FREE && zone->zone_x == zone_x && zone->zone_z == zone_z && zone->key == key )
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

/* A buffer no zone holds any more, written again from `ready_frame`: kept for
 * a zone of its class, or deleted when the list is full. */
void
trspk_zone_buffer_release(
    struct TRSPK_Bake* bake,
    uint32_t buffer,
    uint32_t vertices,
    uint32_t ready_frame)
{
    struct TRSPK_ZoneTable* table = trspk_zone_table(bake);
    assert(buffer);
    if( table->free_count == TRSPK_ZONE_FREE_MAX )
    {
        /* The oldest goes: it is the one least likely to fit what comes. */
        bake->backend.buffer_delete(bake->backend.ctx, table->free_buffers[0].buffer);
        table->buffers_deleted++;
        memmove(&table->free_buffers[0], &table->free_buffers[1],
            (size_t)(table->free_count - 1u) * sizeof(table->free_buffers[0]));
        table->free_count--;
    }
    table->free_buffers[table->free_count].buffer = buffer;
    table->free_buffers[table->free_count].vertices = vertices;
    table->free_buffers[table->free_count].ready_frame = ready_frame;
    table->free_count++;
}

/* Zone `z`'s records and buffer go; the slot is free. */
static void
trspk_zone_release(
    struct TRSPK_Bake* bake,
    uint32_t z)
{
    struct TRSPK_ZoneTable* table = trspk_zone_table(bake);
    struct TRSPK_Zone* zone = &table->zones[z];
    assert(zone->state != TRSPK_ZONE_FREE);
    if( bake->backend.zone_dropped )
        bake->backend.zone_dropped(bake->backend.ctx, z);
    for( uint32_t i = 0u; i < zone->record_count; i++ )
    {
        int const r = zone->records[i];
        struct TRSPK_ZoneRecord* record = &table->records[r];
        int* link = &table->element_head[record->element_id];
        /* Unlinked from its element's chain (a few records long at most). */
        while( *link != r )
        {
            assert(*link >= 0);
            link = &table->records[*link].next;
        }
        *link = record->next;
        record->next = table->free_record;
        record->element_id = -1;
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
    zone->wanted = false;
    zone->drawn = false;
    table->active_frame = bake->frame_serial;
}

void
trspk_zone_begin(
    struct TRSPK_Bake* bake,
    int zone_x,
    int zone_z,
    uint64_t key)
{
    struct TRSPK_ZoneTable* table = trspk_zone_table(bake);
    struct TRSPK_Zone* zone;
    uint32_t z;
    /* One zone at a time: its END comes before the next BEGIN. */
    assert(table->open == TRSPK_ZONE_CAP);
    /* A coordinate and key the renderer holds is kept, not sent again. */
    assert(trspk_zone_lookup(table, zone_x, zone_z, key) == TRSPK_ZONE_CAP);
    for( z = 0u; z < TRSPK_ZONE_CAP; z++ )
        if( table->zones[z].state == TRSPK_ZONE_FREE )
            break;
    /* Two windows and more: the scene drops what it no longer presents. */
    assert(z < TRSPK_ZONE_CAP);
    zone = &table->zones[z];
    zone->state = TRSPK_ZONE_RECEIVING;
    zone->zone_x = zone_x;
    zone->zone_z = zone_z;
    zone->key = key;
    zone->pending = true;
    zone->presented = false;
    zone->wanted = false;
    zone->drawn = false;
    zone->serial = table->serial++;
    zone->record_count = 0u;
    zone->record_vertices = 0u;
    table->open = z;
    if( !table->since_begun )
    {
        table->since_begun = true;
        table->since_first_frame = bake->frame_serial;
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
    struct TRSPK_ZoneTable* table = trspk_zone_table(bake);
    int const index = ToriDraw_ElementIndexOfRaw(element_id);
    struct TRSPK_Zone* zone;
    struct TRSPK_ZoneRecord* record;
    int r;
    assert(position);
    assert(index >= 0);
    assert(vertex_count > 0u);
    /* A record is placed whole in one page of the scratch. */
    assert(vertex_count <= TRSPK_POSE_MAX_VERTICES);
    /* An add belongs to the zone its BEGIN opened. */
    assert(table->open < TRSPK_ZONE_CAP);
    zone = &table->zones[table->open];
    assert(zone->zone_x == zone_x);
    assert(zone->zone_z == zone_z);
    (void)zone_x; /* read by the asserts alone under NDEBUG */
    (void)zone_z;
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
        record->element_id = index;
        record->anim_index = anim_index;
        record->pose_id = pose_id;
        record->zone = table->open;
        record->hidden = false;
        record->next = table->element_head[index];
        table->element_head[index] = r;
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
    struct TRSPK_ZoneTable* table = trspk_zone_table(bake);
    struct TRSPK_Zone* zone;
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
    uint64_t key)
{
    struct TRSPK_ZoneTable* table = trspk_zone_table(bake);
    uint32_t const z = trspk_zone_lookup(table, zone_x, zone_z, key);
    /* The scene drops only what it sent this renderer. */
    assert(z < TRSPK_ZONE_CAP);
    trspk_zone_release(bake, z);
}

void
trspk_zone_drop_all(struct TRSPK_Bake* bake)
{
    struct TRSPK_ZoneTable* table = trspk_zone_table(bake);
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
        if( table->zones[z].state != TRSPK_ZONE_FREE )
            trspk_zone_release(bake, z);
    table->window_size = 0;
    table->window_whole = true;
    table->since_begun = false;
    table->since_uploads = 0u;
    table->since_bytes = 0u;
    /* Nothing is presented: nothing is being replaced. */
    trspk_bake_set_world_pending(bake, false);
}

bool
trspk_zone_window_whole(struct TRSPK_ZoneTable const* table)
{
    assert(table);
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
        if( table->zones[z].presented && table->zones[z].state != TRSPK_ZONE_UPLOADED )
            return false;
    return true;
}

bool
trspk_zone_pending_uploaded(struct TRSPK_ZoneTable const* table)
{
    assert(table);
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
        if( table->zones[z].pending && table->zones[z].state != TRSPK_ZONE_UPLOADED )
            return false;
    return true;
}

void
trspk_zone_present(
    struct TRSPK_Bake* bake,
    int base_zone_x,
    int base_zone_z,
    int size_zones)
{
    struct TRSPK_ZoneTable* table = trspk_zone_table(bake);
    struct TRSPK_ZoneWindowStats stats;
    struct ToriDraw_Scene* const scene = *bake->backend.scene;
    assert(size_zones > 0);
    /* Every zone of the window is ENDed before it is presented. */
    assert(table->open == TRSPK_ZONE_CAP);
    memset(&stats, 0, sizeof(stats));
    stats.base_x = base_zone_x;
    stats.base_z = base_zone_z;
    stats.size = size_zones;
    table->window_x = base_zone_x;
    table->window_z = base_zone_z;
    table->window_size = size_zones;
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
    {
        struct TRSPK_Zone* zone = &table->zones[z];
        bool const kept = zone->presented && !zone->pending;
        if( zone->state == TRSPK_ZONE_FREE )
            continue;
        zone->presented = trspk_zone_in_window(table, zone);
        /* One zone a coordinate is drawn: the latest begun. The scene drops
         * the one a window replaces before it presents; a zone still live at
         * the coordinate (sent for another window: a stage the build in
         * place presenting now did not cancel) stays live, undrawn. */
        for( uint32_t o = 0u; o < TRSPK_ZONE_CAP && zone->presented; o++ )
        {
            struct TRSPK_Zone const* other = &table->zones[o];
            if( o != z && other->state != TRSPK_ZONE_FREE && other->zone_x == zone->zone_x &&
                other->zone_z == zone->zone_z && (int32_t)(other->serial - zone->serial) > 0 )
                zone->presented = false;
        }
        if( zone->presented )
        {
            stats.zones++;
            stats.uploaded += zone->state == TRSPK_ZONE_UPLOADED ? 1u : 0u;
            stats.fresh += zone->pending ? 1u : 0u;
            /* Kept from the window before: its runtime hides were that
             * scene's, and the scene presenting it sends its own again. A
             * record hidden before its zone was baked was never baked (its
             * model may have gone with the change that hid it): it stays. */
            if( kept )
                for( uint32_t i = 0u; i < zone->record_count; i++ )
                    if( table->records[zone->records[i]].vertex_base != UINT32_MAX )
                        table->records[zone->records[i]].hidden = false;
        }
        /* Sent for this window: part of it now. A zone sent for another
         * (a stage the build in place presenting now did not cancel) is
         * still that window's. */
        zone->pending = zone->pending && !zone->presented;
    }
    stats.uploads = table->since_uploads;
    stats.bytes = table->since_bytes;
    stats.frames = table->since_begun ? bake->frame_serial - table->since_first_frame : 0u;
    table->since_begun = false;
    table->since_uploads = 0u;
    table->since_bytes = 0u;
    table->presented_stats = stats;
    table->present_frame = bake->frame_serial;
    table->after_uploads = 0u;
    table->after_bytes = 0u;
    table->active_frame = bake->frame_serial;
    table->window_whole = trspk_zone_window_whole(table);
    /* Not all up: the replace path until it is (trspk_bake_frame ends it). */
    trspk_bake_set_world_pending(bake, !table->window_whole);
    if( scene )
        ToriDraw_SceneWorldReplaceTaken(scene);
    if( bake->backend.zone_window )
        bake->backend.zone_window(bake->backend.ctx, "present", &stats);
}

void
trspk_zone_hide(
    struct TRSPK_Bake* bake,
    int element_id)
{
    struct TRSPK_ZoneTable* table = trspk_zone_table(bake);
    int index;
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

bool
trspk_zone_element_elsewhere(
    struct TRSPK_ZoneTable const* table,
    int element_id,
    uint32_t zone)
{
    int index;
    assert(table);
    index = ToriDraw_ElementIndexOfRaw(element_id);
    if( index < 0 || (uint32_t)index >= table->element_cap )
        return false;
    for( int r = table->element_head[index]; r >= 0; r = table->records[r].next )
        if( table->records[r].zone != zone )
            return true;
    return false;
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
    uint64_t vertices = 0u;
    assert(table);
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
        vertices += table->zones[z].buffer_vertices;
    for( uint32_t i = 0u; i < table->free_count; i++ )
        vertices += table->free_buffers[i].vertices;
    return vertices * vertex_bytes;
}
