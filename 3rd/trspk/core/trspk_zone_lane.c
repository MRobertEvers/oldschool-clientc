#include "trspk_zone_lane.h"
#include "../trspk_alloc.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* A lane's side of the zones (trspk_zone_lane.h). */

void
trspk_zone_command(
    struct TRSPK_Bake* bake,
    const struct ToriRS_RenderCommand* command)
{
    struct ToriRS_RenderCommand_Zone const* zone;
    assert(bake);
    assert(command);
    zone = &command->u.zone;
    if( command->kind == TORIRSRC_ZONE_BEGIN )
        trspk_zone_begin(bake, zone->zone_x, zone->zone_z, zone->tag);
    else if( command->kind == TORIRSRC_ZONE_END )
        trspk_zone_end(bake, zone->zone_x, zone->zone_z);
    else if( command->kind == TORIRSRC_ZONE_DROP )
        trspk_zone_drop(bake, zone->zone_x, zone->zone_z, zone->tag);
    else if( command->kind == TORIRSRC_ZONE_KEEP )
        trspk_zone_keep(bake, zone->zone_x, zone->zone_z, zone->tag, zone->keep, zone->keep_count);
    else
    {
        /* A lane hands this only the zone commands. */
        assert(command->kind == TORIRSRC_WORLD_PRESENT);
        trspk_zone_present(bake, zone->zone_x, zone->zone_z, zone->size_zones);
    }
}

void
trspk_zone_add_batch(
    struct TRSPK_Bake* bake,
    const struct ToriRS_RenderCommand_Batch* command,
    int face_count)
{
    assert(bake);
    assert(command);
    /* An add of no element, or of an empty model or one past a record's page
     * (which cannot be placed whole in the scratch), is no record. */
    if( command->element_id < 0 || !trspk_zone_record_fits(face_count) )
        return;
    trspk_zone_add(bake,
        command->zone_x,
        command->zone_z,
        command->element_id,
        0,
        0,
        (uint32_t)face_count * 3u,
        command->model,
        &command->world_position);
}

bool
trspk_zone_place(
    struct TRSPK_ZoneTable const* table,
    int element_id,
    int anim_index,
    int pose_id,
    struct TRSPK_ZonePlacement* out)
{
    struct TRSPK_ZoneRecord const* record;
    int r;
    assert(table);
    assert(out);
    r = trspk_zone_find(table, element_id, anim_index, pose_id);
    if( r < 0 )
        return false;
    record = trspk_zone_record(table, r);
    /* Found and not held (trspk_bake_hold): its zone is up, and a record a
     * draw resolves to was baked (a hidden one never is, and stays hidden). */
    assert(table->zones[record->zone].state == TRSPK_ZONE_UPLOADED);
    assert(record->vertex_base != UINT32_MAX);
    out->record = r;
    out->zone = record->zone;
    out->vertex_base = record->vertex_base;
    out->vertex_count = record->vertex_count;
    return true;
}

bool
trspk_zone_origin_next(
    struct TRSPK_ZoneOriginCache* cache,
    struct TRSPK_ZoneTable const* table,
    uint32_t zone,
    int* out_x,
    int* out_z)
{
    assert(cache);
    assert(table);
    assert(out_x);
    assert(out_z);
    *out_x = 0;
    *out_z = 0;
    if( zone != TRSPK_ZONE_CAP )
        trspk_zone_origin(table, zone, out_x, out_z);
    if( cache->set && cache->x == *out_x && cache->z == *out_z )
        return false;
    cache->set = true;
    cache->x = *out_x;
    cache->z = *out_z;
    return true;
}

void
trspk_zone_stage_summary(
    struct TRSPK_Bake const* bake,
    struct TRSPK_ZoneStageSummary* out)
{
    struct TRSPK_ZoneTable const* table;
    assert(bake);
    assert(out);
    table = bake->zones;
    memset(out, 0, sizeof(*out));
    for( uint32_t z = 0u; z < table->high; z++ )
        if( table->zones[z].pending )
        {
            out->zones++;
            out->vertices += table->zones[z].used_vertices;
        }
    out->frames = table->since_begun ? bake->frame_serial - table->since_first_frame : 0u;
}

void
trspk_zone_window_json(
    char* buf,
    size_t cap,
    char const* renderer,
    char const* what,
    const struct TRSPK_ZoneWindowStats* stats,
    uint64_t pool_bytes)
{
    assert(buf);
    assert(cap > 0u);
    assert(renderer);
    assert(what);
    assert(stats);
    snprintf(buf,
        cap,
        "{\"renderer\":\"%s\",\"what\":\"%s\",\"base_x\":%d,\"base_z\":%d,\"size\":%d,\"zones\":%u,"
        "\"uploaded\":%u,\"fresh\":%u,\"kept\":%u,\"kept_bytes\":%llu,\"uploads\":%u,\"bytes\":%llu,\"frames\":%u,"
        "\"made\":%u,\"reused\":%u,\"reused_up\":%u,\"premade\":%u,\"chunked\":%u,\"pool_mb\":%llu}",
        renderer,
        what,
        stats->base_x,
        stats->base_z,
        stats->size,
        stats->zones,
        stats->uploaded,
        stats->fresh,
        stats->kept,
        (unsigned long long)stats->kept_bytes,
        stats->uploads,
        (unsigned long long)stats->bytes,
        stats->frames,
        stats->buffers_made,
        stats->buffers_reused,
        stats->buffers_reused_up,
        stats->buffers_premade,
        stats->chunked,
        (unsigned long long)(pool_bytes >> 20));
}

void
trspk_zone_window_text(
    char* buf,
    size_t cap,
    const struct TRSPK_ZoneWindowStats* stats,
    uint64_t pool_bytes)
{
    assert(buf);
    assert(cap > 0u);
    assert(stats);
    snprintf(buf,
        cap,
        "base=%d,%d size=%d zones=%u uploaded=%u fresh=%u kept=%u kept_kb=%llu uploads=%u kb=%llu frames=%u "
        "made=%u reused=%u reused_up=%u premade=%u chunked=%u gpu_mb=%llu",
        stats->base_x,
        stats->base_z,
        stats->size,
        stats->zones,
        stats->uploaded,
        stats->fresh,
        stats->kept,
        (unsigned long long)(stats->kept_bytes >> 10),
        stats->uploads,
        (unsigned long long)(stats->bytes >> 10),
        stats->frames,
        stats->buffers_made,
        stats->buffers_reused,
        stats->buffers_reused_up,
        stats->buffers_premade,
        stats->chunked,
        (unsigned long long)(pool_bytes >> 20));
}

void
trspk_zone_stage_json(
    char* buf,
    size_t cap,
    char const* renderer,
    const struct TRSPK_ZoneStageSummary* summary)
{
    assert(buf);
    assert(cap > 0u);
    assert(renderer);
    assert(summary);
    snprintf(buf,
        cap,
        "{\"renderer\":\"%s\",\"zones\":%u,\"vertices\":%llu,\"frames\":%u}",
        renderer,
        summary->zones,
        (unsigned long long)summary->vertices,
        summary->frames);
}

/* ---- the slots ------------------------------------------------------------------ */

void
trspk_slots_init(
    struct TRSPK_Slots* slots,
    size_t item_bytes)
{
    assert(slots);
    assert(item_bytes > 0u);
    memset(slots, 0, sizeof(*slots));
    slots->item_bytes = item_bytes;
}

void
trspk_slots_free(struct TRSPK_Slots* slots)
{
    if( !slots )
        return;
    TRSPK_FREE(slots->items);
    TRSPK_FREE(slots->free);
    TRSPK_FREE(slots->live);
    slots->items = NULL;
    slots->free = NULL;
    slots->live = NULL;
    slots->count = 0u;
    slots->cap = 0u;
    slots->free_count = 0u;
}

uint32_t
trspk_slots_take(struct TRSPK_Slots* slots)
{
    uint32_t index;
    assert(slots);
    assert(slots->item_bytes > 0u);
    if( slots->free_count > 0u )
        index = slots->free[--slots->free_count];
    else
    {
        if( slots->count == slots->cap )
        {
            uint32_t const cap = slots->cap ? slots->cap * 2u : 256u;
            unsigned char* items = (unsigned char*)TRSPK_REALLOC(slots->items, (size_t)cap * slots->item_bytes);
            uint32_t* free_names = (uint32_t*)TRSPK_REALLOC(slots->free, (size_t)cap * sizeof(*free_names));
            bool* live = (bool*)TRSPK_REALLOC(slots->live, (size_t)cap * sizeof(*live));
            assert(items);
            assert(free_names);
            assert(live);
            slots->items = items;
            slots->free = free_names;
            slots->live = live;
            slots->cap = cap;
        }
        index = slots->count++;
    }
    memset(slots->items + (size_t)index * slots->item_bytes, 0, slots->item_bytes);
    slots->live[index] = true;
    return index + 1u;
}

void*
trspk_slots_get(
    struct TRSPK_Slots const* slots,
    uint32_t name)
{
    assert(slots);
    /* A name the table gave out and has not taken back. */
    assert(trspk_slots_live(slots, name));
    return slots->items + (size_t)(name - 1u) * slots->item_bytes;
}

void
trspk_slots_put(
    struct TRSPK_Slots* slots,
    uint32_t name)
{
    assert(slots);
    assert(trspk_slots_live(slots, name));
    memset(slots->items + (size_t)(name - 1u) * slots->item_bytes, 0, slots->item_bytes);
    slots->live[name - 1u] = false;
    slots->free[slots->free_count++] = name - 1u;
}

void
trspk_slots_clear(struct TRSPK_Slots* slots)
{
    assert(slots);
    if( slots->count > 0u )
        memset(slots->items, 0, (size_t)slots->count * slots->item_bytes);
    slots->count = 0u;
    slots->free_count = 0u;
}
