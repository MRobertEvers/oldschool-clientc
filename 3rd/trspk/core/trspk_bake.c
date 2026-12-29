#include "trspk_bake.h"
#include "trspk_bake_profiling.h"
#include "../trspk_alloc.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The bake of the renderer the host uses (trspk_bake_host_use), for its step and
 * core/trspk_host.c. One at a time. */
static struct TRSPK_Bake* g_trspk_bake_active;
/* How often everything on the GPU was lost, or another renderer came
 * (trspk_host_losses). */
static uint32_t g_trspk_bake_losses;

/* ---- THE POOL (trspk_bake.h) ------------------------------------------------ */

static bool
trspk_bake_spare_ready(
    struct TRSPK_Bake const* bake,
    struct TRSPK_BakeSpare const* spare)
{
    return (int32_t)(bake->frame_serial - spare->ready_frame) >= 0;
}

/* A page buffer given back: a spare, written again from `ready_frame`. A full
 * list deletes it instead. */
static void
trspk_bake_spare_push(
    struct TRSPK_Bake* bake,
    uint32_t buffer,
    uint32_t ready_frame)
{
    struct TRSPK_BakePool* pool = &bake->pool;
    assert(buffer);
    if( pool->spare_page_count == TRSPK_BAKE_SPARE_MAX )
    {
        bake->backend.buffer_delete(bake->backend.ctx, buffer);
        pool->pages_deleted++;
        trspk_bake_prof_pool(bake);
        return;
    }
    pool->spare_pages[pool->spare_page_count].buffer = buffer;
    pool->spare_pages[pool->spare_page_count].ready_frame = ready_frame;
    pool->spare_page_count++;
}

/* The oldest spare page that may be written, taken; 0 when none may. */
static uint32_t
trspk_bake_spare_take(struct TRSPK_Bake* bake)
{
    struct TRSPK_BakePool* pool = &bake->pool;
    for( uint32_t i = 0u; i < pool->spare_page_count; i++ )
    {
        uint32_t const buffer = pool->spare_pages[i].buffer;
        if( !trspk_bake_spare_ready(bake, &pool->spare_pages[i]) )
            continue;
        memmove(&pool->spare_pages[i], &pool->spare_pages[i + 1u],
            (size_t)(pool->spare_page_count - i - 1u) * sizeof(pool->spare_pages[0]));
        pool->spare_page_count--;
        return buffer;
    }
    return 0u;
}

/* A page buffer, a spare if one is free to write, else a new one (made
 * whenever asked: a pose is drawn the frame it is baked, so its page cannot
 * wait). 0: the GPU refused. */
static uint32_t
trspk_bake_page_buffer_take(struct TRSPK_Bake* bake)
{
    uint32_t buffer = trspk_bake_spare_take(bake);
    if( buffer )
        return buffer;
    buffer = bake->backend.buffer_create(bake->backend.ctx, TRSPK_PAGE_VERTICES, false);
    if( !buffer )
        return 0u;
    bake->pool.pages_made++;
    trspk_bake_prof_pool(bake);
    return buffer;
}

/* The last frame step before this one that drew `page`'s buffer. */
static uint32_t
trspk_bake_page_last_draw(
    struct TRSPK_Bake const* bake,
    uint32_t page)
{
    struct TRSPK_BakePool const* pool = &bake->pool;
    return pool->page_drawn_frame[page] == bake->frame_serial + 1u ? pool->page_prev_drawn_frame[page]
                                                                   : pool->page_drawn_frame[page];
}

uint32_t
trspk_bake_page_write(
    struct TRSPK_Bake* bake,
    uint32_t page,
    uint32_t* out_previous,
    bool* out_fresh)
{
    struct TRSPK_BakePool* pool;
    uint32_t const never = bake->frame_serial - TRSPK_BAKE_FRAMES_IN_FLIGHT;
    uint32_t last;
    uint32_t fresh;
    assert(bake);
    assert(out_previous);
    assert(out_fresh);
    /* The pose cache's cap and its arena's compaction (trspk_modelarena_gc_budget) keep
     * the static group far under this. Past it this would write over the pool, so a
     * build without asserts stops here too. */
    if( page >= TRSPK_BAKE_POSE_PAGE_MAX )
    {
        fprintf(stderr, "trspk: the static group's page %u of %u\n", page, TRSPK_BAKE_POSE_PAGE_MAX);
        abort();
    }
    pool = &bake->pool;
    *out_previous = 0u;
    *out_fresh = page >= pool->page_count;
    while( pool->page_count <= page )
    {
        uint32_t const buffer = trspk_bake_page_buffer_take(bake);
        if( !buffer )
            return 0u;
        pool->pages[pool->page_count] = buffer;
        pool->page_drawn_frame[pool->page_count] = never;
        pool->page_prev_drawn_frame[pool->page_count] = never;
        pool->page_count++;
        pool->page_active_frame = bake->frame_serial;
    }
    last = trspk_bake_page_last_draw(bake, page);
    if( (int32_t)(last + TRSPK_BAKE_FRAMES_IN_FLIGHT - bake->frame_serial) <= 0 )
        return pool->pages[page];
    /* A frame in flight may read it: the write goes to another buffer, which
     * the page's draws use from now on (this frame's too: a draw names the
     * page, not the buffer); the old one is held from its last draw. */
    fresh = trspk_bake_page_buffer_take(bake);
    if( !fresh )
        return 0u;
    *out_previous = pool->pages[page];
    trspk_bake_spare_push(bake, pool->pages[page], last + TRSPK_BAKE_FRAMES_IN_FLIGHT);
    pool->pages[page] = fresh;
    pool->page_prev_drawn_frame[page] = never;
    if( pool->page_drawn_frame[page] != bake->frame_serial + 1u )
        pool->page_drawn_frame[page] = never;
    pool->page_renames++;
    pool->page_active_frame = bake->frame_serial;
    return fresh;
}

void
trspk_bake_pages_trim(
    struct TRSPK_Bake* bake,
    uint32_t count)
{
    struct TRSPK_BakePool* pool;
    assert(bake);
    pool = &bake->pool;
    while( pool->page_count > count )
    {
        uint32_t const page = --pool->page_count;
        trspk_bake_spare_push(bake, pool->pages[page], pool->page_drawn_frame[page] + TRSPK_BAKE_FRAMES_IN_FLIGHT);
    }
}

/* THE ZONES: every buffer deleted (the renderer's GL objects go) or forgotten
 * (the context lost them). The parts of every bound zone are to be made and sent
 * again; what was held is gone. */
static void
trspk_bake_zones_lost(
    struct TRSPK_Bake* bake,
    bool delete_buffers)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    g_trspk_bake_losses++;
    /* Each zone's buffers onto the free list, and that emptied at once. */
    for( uint32_t z = table->high; z > 0u; z-- )
    {
        struct TRSPK_Zone* zone = &table->zones[z - 1u];
        if( zone->state == TRSPK_ZONE_FREE )
            continue;
        if( !zone->bound )
        {
            trspk_zone_release(bake, z - 1u);
            continue;
        }
        /* What the lane noted of its records is noted again as they are baked
         * again. */
        trspk_zone_parts_reset(bake, z - 1u);
        if( zone->state == TRSPK_ZONE_UPLOADED && zone->record_count > 0u )
            zone->state = TRSPK_ZONE_WAITING;
    }
    for( uint32_t i = 0u; i < table->free_count; i++ )
        if( delete_buffers )
            bake->backend.buffer_delete(bake->backend.ctx, table->free_buffers[i].buffer);
    table->free_count = 0u;
    table->free_vertices = 0u;
    table->buffer_vertices = 0u;
}

static void
trspk_bake_pool_clear(
    struct TRSPK_Bake* bake,
    bool delete_buffers)
{
    struct TRSPK_BakePool* pool = &bake->pool;
    trspk_bake_zones_lost(bake, delete_buffers);
    if( delete_buffers )
    {
        for( uint32_t i = 0u; i < pool->page_count; i++ )
            bake->backend.buffer_delete(bake->backend.ctx, pool->pages[i]);
        for( uint32_t i = 0u; i < pool->spare_page_count; i++ )
            bake->backend.buffer_delete(bake->backend.ctx, pool->spare_pages[i].buffer);
    }
    pool->page_count = 0u;
    pool->spare_page_count = 0u;
    trspk_bake_prof_pool(bake);
}

void
trspk_bake_pool_release(struct TRSPK_Bake* bake)
{
    assert(bake);
    trspk_bake_pool_clear(bake, true);
}

void
trspk_bake_pool_forget(struct TRSPK_Bake* bake)
{
    assert(bake);
    trspk_bake_pool_clear(bake, false);
}

uint64_t
trspk_bake_pool_bytes(struct TRSPK_Bake const* bake)
{
    struct TRSPK_BakePool const* pool;
    assert(bake);
    pool = &bake->pool;
    return (uint64_t)(pool->page_count + pool->spare_page_count) * TRSPK_PAGE_VERTICES *
               (bake->caps.page_vertex_bytes ? bake->caps.page_vertex_bytes : bake->caps.vertex_bytes) +
           trspk_zone_gpu_bytes(bake->zones, bake->caps.vertex_bytes);
}

/* After the step's work: no page made or renamed for the quiet period, the
 * spare pages go, one a step. */
static void
trspk_bake_pool_step(struct TRSPK_Bake* bake)
{
    struct TRSPK_BakePool* pool = &bake->pool;
    if( bake->frame_serial - pool->page_active_frame >= TRSPK_BAKE_POOL_QUIET_FRAMES &&
        pool->spare_page_count > 0u && trspk_bake_spare_ready(bake, &pool->spare_pages[0]) )
    {
        bake->backend.buffer_delete(bake->backend.ctx, pool->spare_pages[0].buffer);
        memmove(&pool->spare_pages[0], &pool->spare_pages[1],
            (size_t)(pool->spare_page_count - 1u) * sizeof(pool->spare_pages[0]));
        pool->spare_page_count--;
        pool->pages_deleted++;
        trspk_bake_prof_pool(bake);
    }
}

void
trspk_bake_init(
    struct TRSPK_Bake* bake,
    const struct TRSPK_BakeBackend* backend,
    struct TRSPK_BakeCaps caps)
{
    assert(bake);
    assert(backend);
    assert(backend->now_us);
    /* Every retained lane keeps its zones and its retained group in buffers
     * the module makes and deletes, and bakes and uploads its zones. */
    assert(backend->buffer_create);
    assert(backend->buffer_delete);
    assert(backend->zone_bake);
    assert(backend->zone_upload);
    assert(caps.vertex_bytes > 0u);
    memset(bake, 0, sizeof(*bake));
    bake->backend = *backend;
    bake->caps = caps;
    bake->zones = trspk_zone_table_new(caps.zone_format);
    trspk_bake_prof_attach(bake);
}

void
trspk_bake_free(struct TRSPK_Bake* bake)
{
    if( !bake )
        return;
    if( g_trspk_bake_active == bake )
        g_trspk_bake_active = NULL;
    /* Its buffers are the renderer's to delete first (trspk_bake_pool_release). */
    trspk_zone_table_free(bake->zones);
    bake->zones = NULL;
}

void
trspk_bake_note_pose_write(
    struct TRSPK_Bake* bake,
    uint64_t bytes)
{
    assert(bake);
    bake->pose_writes++;
    bake->pose_write_bytes += bytes;
}

void
trspk_bake_gpu_reset(struct TRSPK_Bake* bake)
{
    assert(bake);
    /* The buffers went with the context: forgotten, not deleted. */
    trspk_bake_pool_forget(bake);
    trspk_bake_prof_event(bake, "gpu_reset", bake->zones->live_records, 0u);
}

bool
trspk_bake_hold(
    struct TRSPK_Bake* bake,
    int element_id,
    int anim_index,
    int pose_id)
{
    struct TRSPK_Zone* zone;
    int r;
    assert(bake);
    /* A record of a presented zone is drawn once its zone is up; until then
     * it is held. */
    r = trspk_zone_find(bake->zones, element_id, anim_index, pose_id);
    if( r < 0 )
        return false;
    zone = &bake->zones->zones[bake->zones->records[r].zone];
    if( zone->state != TRSPK_ZONE_UPLOADED )
    {
        trspk_bake_prof_count(TRSPK_BAKE_PROF_HELD, 1u);
        return true;
    }
    /* Its buffer is in flight from here (a drop holds it back). */
    zone->drawn = true;
    zone->drawn_frame = bake->frame_serial + 1u; /* this frame's step */
    return false;
}

uint64_t
trspk_bake_gpu_cap_bytes(
    uint32_t vertex_bytes,
    bool low_memory)
{
    uint64_t const page_bytes = (uint64_t)TRSPK_PAGE_VERTICES * vertex_bytes;
    return (low_memory ? TRSPK_BAKE_SCENE_PAGE_CAP + 16u : 2u * TRSPK_BAKE_SCENE_PAGE_CAP) * page_bytes;
}

/* ---- a part to the GPU ----------------------------------------------------- */

void
trspk_bake_part_start(
    struct TRSPK_Bake* bake,
    uint32_t z,
    uint32_t part)
{
    struct TRSPK_ZoneTable* table;
    assert(bake);
    table = bake->zones;
    assert(table->zones[z].state == TRSPK_ZONE_WAITING);
    /* They come up in order. */
    assert(part == table->zones[z].parts_up);
    assert(part < table->zones[z].part_count);
    /* The scratch is this part's from here on. */
    if( table->baking != TRSPK_ZONE_CAP && table->baking != z )
        trspk_zone_bake_forget(bake, table->baking);
    if( table->baking != z || part == 0u )
        table->baking_frame = bake->frame_serial;
    table->baking = z;
    table->baking_part = part;
    table->baking_next = table->parts[table->zones[z].parts[part]].first_record;
    table->baking_at = 0u;
    trspk_vbo_reset(table->scratch);
}

/* The record of the part under way that is next, -1 when all are baked. */
static int
trspk_bake_record_next(struct TRSPK_ZoneTable const* table)
{
    struct TRSPK_Zone const* zone = &table->zones[table->baking];
    struct TRSPK_Part const* part = &table->parts[zone->parts[table->baking_part]];
    return table->baking_next < part->first_record + part->record_count ? zone->cut[table->baking_next] : -1;
}

/* The next record of the part under way, into the scratch after the ones
 * before it (a record never crossing a page of the scratch); a hidden record
 * is not baked (its model may have gone with the change that hid it). */
static void
trspk_bake_record(struct TRSPK_Bake* bake)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    struct TRSPK_VBO* vbo = table->scratch;
    int const r = trspk_bake_record_next(table);
    struct TRSPK_ZoneRecord* record;
    uint32_t base;
    assert(r >= 0);
    record = &table->records[r];
    table->baking_next++;
    table->baking_at += record->vertex_count;
    if( record->hidden )
    {
        record->vertex_base = UINT32_MAX;
        return;
    }
    base = trspk_vbo_place(vbo, vbo->vertex_count, record->vertex_count);
    trspk_triangles_ensure(&table->scratch_triangles, (base + record->vertex_count) / 3u + 1u);
    record->vertex_base = base;
    TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_BAKE, 1u, 0u,
        bake->backend.zone_bake(bake->backend.ctx, record->part, r, vbo, &table->scratch_triangles, base));
}

void
trspk_bake_part_records(
    struct TRSPK_Bake* bake,
    uint32_t end)
{
    struct TRSPK_ZoneTable const* table;
    assert(bake);
    table = bake->zones;
    while( table->baking_at < end && trspk_bake_record_next(table) >= 0 )
        trspk_bake_record(bake);
}

bool
trspk_bake_part_buffer(struct TRSPK_Bake* bake)
{
    struct TRSPK_ZoneTable* table;
    struct TRSPK_Zone* zone;
    struct TRSPK_Part* part;
    uint32_t vertices = 0u;
    uint32_t buffer;
    assert(bake);
    table = bake->zones;
    assert(trspk_bake_record_next(table) < 0);
    zone = &table->zones[table->baking];
    if( table->scratch->vertex_count == 0u )
        return true; /* every record hidden: nothing is sent */
    part = &table->parts[zone->parts[table->baking_part]];
    /* Baked again before it was sent: the scratch was another part's meanwhile.
     * There can only be less in it (a record hidden since). */
    if( part->buffer )
    {
        assert(table->scratch->vertex_count <= part->buffer_vertices);
        return true;
    }
    /* Making room may evict a held zone: never this one, it is bound. */
    buffer = trspk_zone_buffer_take(bake, trspk_zone_class_vertices(table->scratch->vertex_count), &vertices);
    if( !buffer )
        return false;
    part->buffer = buffer;
    part->buffer_vertices = vertices;
    zone->buffer_vertices += vertices;
    return true;
}

bool
trspk_bake_part_send(struct TRSPK_Bake* bake)
{
    struct TRSPK_ZoneTable* table;
    struct TRSPK_Zone* zone;
    struct TRSPK_Part* part;
    uint32_t vertices;
    uint32_t bytes;
    bool ok = true;
    assert(bake);
    table = bake->zones;
    zone = &table->zones[table->baking];
    part = &table->parts[zone->parts[table->baking_part]];
    vertices = table->scratch->vertex_count;
    bytes = vertices * bake->caps.vertex_bytes;
    assert(trspk_bake_record_next(table) < 0);
    assert(part->buffer || vertices == 0u);
    if( vertices > 0u )
        TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_UP_ZONE, 1u, bytes,
            ok = bake->backend.zone_upload(bake->backend.ctx, part->buffer, table->scratch, 0u, vertices));
    if( !ok )
        return false;
    part->used_vertices = vertices;
    part->up = true;
    zone->used_vertices += vertices;
    zone->parts_up++;
    table->bytes_uploaded += bytes;
    table->since_bytes += bytes;
    table->active_frame = bake->frame_serial;
    if( zone->parts_up < zone->part_count )
        return true;
    /* The last one: the zone is drawable. */
    zone->state = TRSPK_ZONE_UPLOADED;
    table->zones_baked++;
    table->since_uploads++;
    if( table->baking_frame != bake->frame_serial )
        table->zones_chunked++;
    table->baking = TRSPK_ZONE_CAP;
    return true;
}

/* ---- the frame's step ------------------------------------------------------- */

/* Every zone of the window has been up for a while, and none has come: "whole"
 * is said of it, once a present. */
static void
trspk_bake_whole(struct TRSPK_Bake* bake)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    struct TRSPK_ZoneWindowStats stats;
    uint32_t records = 0u;
    if( table->whole_said || table->window_size == 0 ||
        bake->frame_serial - table->active_frame < TRSPK_ZONE_WHOLE_FRAMES || !trspk_zone_window_whole(table) )
        return;
    table->whole_said = true;
    /* The picture is this window's from here on: what the last one took beyond it
     * goes (trspk_zone_budget_bytes). */
    table->picture_vertices = 0u;
    memset(&stats, 0, sizeof(stats));
    stats.base_x = table->window_x;
    stats.base_z = table->window_z;
    stats.size = table->window_size;
    for( uint32_t z = 0u; z < table->high; z++ )
        if( table->zones[z].presented )
        {
            stats.zones++;
            records += table->zones[z].record_count;
        }
    stats.uploaded = stats.zones;
    stats.uploads = table->since_uploads;
    stats.bytes = table->since_bytes;
    stats.frames = table->active_frame - table->present_frame;
    trspk_zone_counts_take(table, &stats);
    if( bake->backend.zone_window )
        bake->backend.zone_window(bake->backend.ctx, "whole", &stats);
    trspk_bake_prof_event(bake, "whole", records, 0u);
}

void
trspk_bake_host_use(struct TRSPK_Bake* bake)
{
    assert(bake);
    if( g_trspk_bake_active != bake )
        g_trspk_bake_losses++;
    g_trspk_bake_active = bake;
}

void
trspk_bake_drawn(
    struct TRSPK_Bake* bake,
    uint64_t render_start_us)
{
    assert(bake);
    (void)render_start_us; /* the profile's */
    trspk_bake_prof_rendered(bake, render_start_us);
}

void
trspk_bake_step(
    struct TRSPK_Bake* bake,
    struct Ledger* ledger)
{
    struct TRSPK_ZoneTable* table;
    assert(bake);
    assert(ledger);
    table = bake->zones;
    bake->frame_serial++;
    /* The dropped zones, a few a step (trspk_zone.h GPU MEMORY) -- from the step
     * after the one that dropped them (this step's increment above makes the
     * drop's own frame drop_frame + 1). */
    if( table->drop_count > 0u && bake->frame_serial - table->drop_frame > 1u )
        (void)trspk_zone_drops_release(bake, TRSPK_ZONE_DROP_RECORDS);
    /* Over the budget, as the frame has room; idle for long (no zone begun,
     * dropped or presented), what no zone in use holds, one a step (GPU
     * MEMORY). */
    while( trspk_zone_over_budget(bake) && Ledger_Ask(ledger, LEDGER_BUFFER, 1u, 0u) && trspk_zone_trim_one(bake) )
        ;
    if( bake->frame_serial - table->active_frame >= TRSPK_ZONE_IDLE_RELEASE_FRAMES )
        (void)trspk_zone_trim_one(bake);
    Ledger_Done(ledger);
    trspk_bake_whole(bake);
    trspk_bake_pool_step(bake);
    trspk_bake_prof_frame_end(bake);
}

void
trspk_bake_host_step(
    struct Ledger* ledger,
    bool can_upload)
{
    assert(ledger);
    if( g_trspk_bake_active && can_upload )
        trspk_bake_step(g_trspk_bake_active, ledger);
}

struct TRSPK_Bake*
trspk_bake_host_active(void)
{
    return g_trspk_bake_active;
}

uint32_t
trspk_bake_host_losses(void)
{
    return g_trspk_bake_losses;
}

uint64_t
trspk_bake_host_world_bytes(void)
{
    struct TRSPK_Bake const* bake = g_trspk_bake_active;
    return bake ? trspk_zone_filled_bytes(bake->zones, bake->caps.vertex_bytes) : 0u;
}

#if TORIRS_BAKE_PROFILING
#include "trspk_bake_profiling.u.c"
#endif
