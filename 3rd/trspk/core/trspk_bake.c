#include "trspk_bake.h"
#include "trspk_bake_profiling.h"
#include "../trspk_alloc.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* The scheduler of the renderer that drew last (trspk_bake_drawn), for the
 * host's step. One renderer draws at a time. */
static struct TRSPK_Bake* g_trspk_bake_active;

static struct ToriDraw_Scene*
trspk_bake_scene(struct TRSPK_Bake const* bake)
{
    struct ToriDraw_Scene* const scene = *bake->backend.scene;
    /* A window is presented only through the scene's events. */
    assert(scene);
    return scene;
}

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
    /* The pose cache's cap keeps the static group to about a third of this. */
    assert(page < TRSPK_BAKE_POSE_PAGE_MAX);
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

/* THE ZONES: every zone's buffer, and the free list's, deleted (the
 * renderer's GL objects go) or forgotten (the context lost them). Every zone
 * with records is baked again, from its records, in arrival order. */
static void
trspk_bake_zones_lost(
    struct TRSPK_Bake* bake,
    bool delete_buffers)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    /* Dropping zones are not baked again: they go now. */
    (void)trspk_zone_drops_release(bake, UINT32_MAX);
    /* A bake under way starts again from its zone's first record, with the
     * rest (what the lane noted of its records is noted again as they are
     * baked again, as for every zone here). */
    if( table->baking != TRSPK_ZONE_CAP )
        trspk_zone_bake_forget(bake, table->baking);
    for( uint32_t i = 0u; i < table->free_count; i++ )
        if( delete_buffers )
            bake->backend.buffer_delete(bake->backend.ctx, table->free_buffers[i].buffer);
    table->free_count = 0u;
    table->free_vertices = 0u;
    table->queue_count = 0u;
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone* zone = &table->zones[z];
        if( zone->buffer && delete_buffers )
            bake->backend.buffer_delete(bake->backend.ctx, zone->buffer);
        zone->buffer = 0u;
        zone->buffer_vertices = 0u;
        zone->used_vertices = 0u;
        zone->drawn = false;
        if( (zone->state == TRSPK_ZONE_UPLOADED || zone->state == TRSPK_ZONE_QUEUED) && zone->record_count > 0u )
            zone->state = TRSPK_ZONE_QUEUED;
    }
    table->buffer_vertices = 0u;
    /* The queue again, in arrival order (a zone's serial): an insertion. */
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        uint32_t i;
        if( table->zones[z].state != TRSPK_ZONE_QUEUED )
            continue;
        for( i = table->queue_count; i > 0u && (int32_t)(table->zones[table->queue[i - 1u]].serial -
                                                          table->zones[z].serial) > 0;
             i-- )
            table->queue[i] = table->queue[i - 1u];
        table->queue[i] = z;
        table->queue_count++;
    }
    table->window_whole = trspk_zone_window_whole(table);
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
    assert(backend->scene);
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
    /* the free list's cap before any window was measured: the keep vertices. */
    trspk_zone_free_cap_update(bake);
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

/* The replace path's word to the scene: the presented window is not whole,
 * draw no world (the app shows "Loading - please wait." instead). */
static void
trspk_bake_set_replacing(
    struct TRSPK_Bake* bake,
    bool replacing)
{
    if( bake->replacing == replacing )
        return;
    bake->replacing = replacing;
    ToriDraw_SceneSetWorldPending(trspk_bake_scene(bake), replacing);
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

bool
trspk_bake_world_pending(struct TRSPK_Bake const* bake)
{
    assert(bake);
    return bake->replacing;
}

void
trspk_bake_set_world_pending(
    struct TRSPK_Bake* bake,
    bool pending)
{
    assert(bake);
    trspk_bake_set_replacing(bake, pending);
}

void
trspk_bake_gpu_reset(struct TRSPK_Bake* bake)
{
    struct ToriDraw_Scene* scene;
    assert(bake);
    scene = *bake->backend.scene;
    /* The buffers went with the context: forgotten, not deleted. Every zone
     * is queued again (trspk_bake_zones_lost). */
    trspk_bake_pool_forget(bake);
    /* A window that is not whole now is on the replace path; a pending one
     * is not prepared any more. */
    if( !trspk_zone_window_whole(bake->zones) )
        trspk_bake_set_replacing(bake, true);
    if( scene && ToriDraw_SceneStageOpen(scene) && !trspk_zone_pending_uploaded(bake->zones) )
    {
        ToriDraw_SceneStageMarkUnprepared(scene, ToriDraw_SceneStageId(scene));
        bake->stage_prepared_said = false;
    }
    trspk_bake_prof_event(bake, "gpu_reset", bake->zones->queue_count, 0u);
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
     * it is held, and its zone asked for first. */
    r = trspk_zone_find(bake->zones, element_id, anim_index, pose_id);
    if( r < 0 )
        return false;
    zone = &bake->zones->zones[bake->zones->records[r].zone];
    if( bake->replacing || zone->state != TRSPK_ZONE_UPLOADED )
    {
        if( zone->state == TRSPK_ZONE_QUEUED )
        {
            zone->wanted = true;
            bake->zones->any_wanted = true;
        }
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

uint64_t
trspk_bake_device_world_cap_bytes(uint64_t device_bytes)
{
    if( device_bytes == 0u )
        device_bytes = TRSPK_BAKE_DEVICE_DEFAULT_BYTES;
    return device_bytes / TRSPK_BAKE_DEVICE_WORLD_SHARE;
}

/* ---- the after-frame step ------------------------------------------------- */

/* Zone `z` may be baked now: queued, and drawn or to be drawn -- presented, or
 * (on a lane that prebakes) waiting for a window. */
/* A pending (not yet presented) zone's prebake keeps the zones' buffers
 * within caps.gpu_world_cap_bytes: the buffers the table's zones hold (not
 * its free list's: a new buffer past the cap deletes free ones first,
 * trspk_zone_buffer_take) and this zone's size class. A kept zone is never
 * baked and costs nothing. 0: no cap. */
static bool
trspk_bake_zone_prebake_fits(
    struct TRSPK_Bake const* bake,
    struct TRSPK_Zone const* zone)
{
    struct TRSPK_ZoneTable const* table = bake->zones;
    uint64_t held;
    uint64_t need;
    if( bake->caps.gpu_world_cap_bytes == 0u )
        return true;
    held = (table->buffer_vertices - table->free_vertices) * bake->caps.vertex_bytes;
    need = (uint64_t)trspk_zone_class_vertices(
               (uint32_t)(zone->record_vertices > UINT32_MAX ? UINT32_MAX : zone->record_vertices)) *
           bake->caps.vertex_bytes;
    return held + need <= bake->caps.gpu_world_cap_bytes;
}

static bool
trspk_bake_zone_bakeable(
    struct TRSPK_Bake const* bake,
    struct TRSPK_Zone const* zone)
{
    if( zone->state != TRSPK_ZONE_QUEUED )
        return false;
    if( zone->presented )
        return true;
    return bake->caps.stage_prebake && trspk_bake_zone_prebake_fits(bake, zone);
}

/* The stage's prebake has stopped at the GPU cap: a pending zone is still
 * queued and none of them fits (trspk_bake_zone_prebake_fits). The rest is
 * baked after the present, on the replace path. */
static bool
trspk_bake_stage_capped(struct TRSPK_Bake const* bake)
{
    struct TRSPK_ZoneTable const* table = bake->zones;
    bool any = false;
    for( uint32_t z = 0u; z < table->high; z++ )
    {
        struct TRSPK_Zone const* zone = &table->zones[z];
        if( !zone->pending || zone->presented || zone->state != TRSPK_ZONE_QUEUED )
            continue;
        /* The one under way has its room: it may have its buffer already. */
        if( z == table->baking || trspk_bake_zone_prebake_fits(bake, zone) )
            return false;
        any = true;
    }
    return any;
}

/* The next zone to bake: one a draw was held on, then the presented window's
 * in arrival order, then the rest in arrival order. TRSPK_ZONE_CAP: none. A
 * pass stops at its first match, and the held pass is skipped when no draw was
 * held: an editor's 4,096-zone window costs a scan from the queue's front a
 * zone, not the whole queue three times. */
static uint32_t
trspk_bake_zone_next(struct TRSPK_Bake const* bake)
{
    struct TRSPK_ZoneTable const* table = bake->zones;
    for( uint32_t pass = table->any_wanted ? 0u : 1u; pass < 3u; pass++ )
        for( uint32_t i = 0u; i < table->queue_count; i++ )
        {
            struct TRSPK_Zone const* zone = &table->zones[table->queue[i]];
            if( !trspk_bake_zone_bakeable(bake, zone) )
                continue;
            if( (pass == 0u && zone->wanted) || (pass == 1u && zone->presented) || pass == 2u )
                return table->queue[i];
        }
    return TRSPK_ZONE_CAP;
}

/* Zone `z`'s bake begins: the scratch is its. */
static void
trspk_bake_zone_start(
    struct TRSPK_Bake* bake,
    uint32_t z)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    assert(table->baking == TRSPK_ZONE_CAP);
    assert(table->zones[z].state == TRSPK_ZONE_QUEUED);
    table->baking = z;
    table->baking_next = 0u;
    table->baking_frame = bake->frame_serial;
    trspk_vbo_reset(table->scratch);
}

/* What a step of the zone under way came to. */
enum trspk_bake_result
{
    TRSPK_BAKE_DONE,
    TRSPK_BAKE_NOT_NOW, /* the ledger's no: the next frame goes on from here */
    TRSPK_BAKE_REFUSED, /* the GPU's */
};

/* The next record of the zone under way, into the scratch after the ones
 * before it (a record never crossing a page of the scratch); a hidden record
 * is not baked (its model may have gone with the change that hid it). */
static void
trspk_bake_zone_record(struct TRSPK_Bake* bake)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    uint32_t const z = table->baking;
    struct TRSPK_Zone* zone = &table->zones[z];
    struct TRSPK_VBO* vbo = table->scratch;
    int const r = zone->records[table->baking_next];
    struct TRSPK_ZoneRecord* record = &table->records[r];
    uint32_t base;
    table->baking_next++;
    if( record->hidden )
    {
        record->vertex_base = UINT32_MAX;
        return;
    }
    base = trspk_vbo_place(vbo, vbo->vertex_count, record->vertex_count);
    trspk_triangles_ensure(&table->scratch_triangles, (base + record->vertex_count) / 3u + 1u);
    record->vertex_base = base;
    TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_BAKE, 1u, 0u,
        bake->backend.zone_bake(bake->backend.ctx, z, r, vbo, &table->scratch_triangles, base));
}

/* A buffer for the zone under way, every record of it baked. Making one is
 * asked for; taking a free one costs nothing. */
static enum trspk_bake_result
trspk_bake_zone_buffer(
    struct TRSPK_Bake* bake,
    struct Ledger* ledger)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    uint32_t const vertices = trspk_zone_class_vertices(table->scratch->vertex_count);
    uint32_t const kb = (uint32_t)((uint64_t)vertices * bake->caps.vertex_bytes / 1024u) + 1u;
    if( !trspk_zone_buffer_free(bake, vertices) && !Ledger_Ask(ledger, LEDGER_BUFFER, kb, 0u) )
        return TRSPK_BAKE_NOT_NOW;
    table->sending = trspk_zone_buffer_take(bake, vertices, &table->sending_vertices);
    table->sent_vertices = 0u;
    return table->sending ? TRSPK_BAKE_DONE : TRSPK_BAKE_REFUSED;
}

/* The scratch of the zone under way into its buffer, TRSPK_BAKE_PIECE_BYTES
 * at a time. Nobody draws the zone before its last piece is in, so a frame
 * between two pieces reads nothing that is written. */
static enum trspk_bake_result
trspk_bake_zone_send(
    struct TRSPK_Bake* bake,
    struct Ledger* ledger)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    struct TRSPK_VBO const* vbo = table->scratch;
    uint32_t const vertices = vbo->vertex_count;
    uint32_t const piece = TRSPK_BAKE_PIECE_BYTES / bake->caps.vertex_bytes;
    while( table->sent_vertices < vertices )
    {
        uint32_t const first = table->sent_vertices;
        uint32_t const end = vertices - first > piece ? first + piece : vertices;
        uint32_t const bytes = (end - first) * bake->caps.vertex_bytes;
        bool ok;
        if( !Ledger_Ask(ledger, LEDGER_UPLOAD, bytes / 1024u + 1u, bytes) )
            return TRSPK_BAKE_NOT_NOW;
        TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_UP_ZONE, end == vertices ? 1u : 0u, bytes,
            ok = bake->backend.zone_upload(bake->backend.ctx, table->sending, vbo, first, end));
        if( !ok )
        {
            trspk_zone_sending_forget(bake);
            return TRSPK_BAKE_REFUSED;
        }
        table->sent_vertices = end;
    }
    return TRSPK_BAKE_DONE;
}

/* The zone under way is in its buffer, whole: drawable. */
static void
trspk_bake_zone_up(struct TRSPK_Bake* bake)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    uint32_t const z = table->baking;
    struct TRSPK_Zone* zone = &table->zones[z];
    uint32_t const vertices = table->scratch->vertex_count;
    assert(zone->state == TRSPK_ZONE_QUEUED);
    /* With every record hidden there is nothing in it: drawable, with no
     * buffer. */
    zone->buffer = table->sending;
    zone->buffer_vertices = table->sending_vertices;
    zone->used_vertices = vertices;
    zone->state = TRSPK_ZONE_UPLOADED;
    table->sending = 0u;
    table->sending_vertices = 0u;
    table->sent_vertices = 0u;
    trspk_zone_queue_remove(table, z);
    table->zones_baked++;
    if( table->baking_frame != bake->frame_serial )
        table->zones_chunked++;
    table->baking = TRSPK_ZONE_CAP;
    table->baking_next = 0u;
    if( vertices > 0u )
    {
        /* Counted for the window it is up for: the pending one (the next
         * present's "uploads"), or the presented one (its "whole"). */
        uint64_t const bytes = (uint64_t)vertices * bake->caps.vertex_bytes;
        if( zone->pending )
        {
            table->since_uploads++;
            table->since_bytes += bytes;
        }
        else if( zone->presented )
        {
            table->after_uploads++;
            table->after_bytes += bytes;
        }
        table->bytes_uploaded += bytes;
    }
}

/* The zone under way's records into the scratch, one at a time. */
static enum trspk_bake_result
trspk_bake_zone_records(
    struct TRSPK_Bake* bake,
    struct Ledger* ledger)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    struct TRSPK_Zone const* zone = &table->zones[table->baking];
    while( table->baking_next < zone->record_count )
    {
        uint32_t const vertices = table->records[zone->records[table->baking_next]].vertex_count;
        /* Its first record starts the zone; the rest are of a zone begun. */
        bool const may = table->baking_next == 0u ? Ledger_Ask(ledger, LEDGER_BAKE, vertices, 0u)
                                                  : Ledger_AskOn(ledger, LEDGER_BAKE, vertices, 0u);
        if( !may )
            return TRSPK_BAKE_NOT_NOW;
        trspk_bake_zone_record(bake);
    }
    return TRSPK_BAKE_DONE;
}

/* THE CHUNKED BAKE: the zone under way, then the next ones: a record at a
 * time into the scratch, a buffer, the scratch sent in pieces. Each step is
 * asked of the frame's ledger, and one it refuses is where the next frame
 * goes on. A buffer or an upload the GPU refused is asked again then: the
 * zone stays baked. */
static void
trspk_bake_zones(
    struct TRSPK_Bake* bake,
    struct Ledger* ledger)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    enum trspk_bake_result result = TRSPK_BAKE_DONE;
    while( result == TRSPK_BAKE_DONE )
    {
        if( table->baking == TRSPK_ZONE_CAP )
        {
            uint32_t const next = trspk_bake_zone_next(bake);
            if( next == TRSPK_ZONE_CAP )
                break;
            trspk_bake_zone_start(bake, next);
        }
        result = trspk_bake_zone_records(bake, ledger);
        if( result == TRSPK_BAKE_DONE )
            table->zones[table->baking].wanted = false;
        if( result == TRSPK_BAKE_DONE && table->scratch->vertex_count > 0u )
        {
            if( !table->sending )
                result = trspk_bake_zone_buffer(bake, ledger);
            if( result == TRSPK_BAKE_DONE )
                result = trspk_bake_zone_send(bake, ledger);
        }
        if( result == TRSPK_BAKE_DONE )
            trspk_bake_zone_up(bake);
    }
    Ledger_Done(ledger);
}

/* The pending window, to the job's swap: prepared once every zone of it is
 * up -- or once the prebake has stopped at the GPU cap with zones left
 * (trspk_bake_stage_capped), or on a lane that does not prebake, as soon as
 * the scene has sent it all: what is left is baked after the present. "Sent" is
 * taken as of a frame step BEFORE this one: the frame the scene says "sent",
 * its last zones may still be on their way to this renderer. */
static void
trspk_bake_stage_report(
    struct TRSPK_Bake* bake,
    struct ToriDraw_Scene* scene,
    bool sent,
    bool sent_here)
{
    if( sent_here )
    {
        int const stage_id = ToriDraw_SceneStageId(scene);
        bool const whole = bake->caps.stage_prebake && trspk_zone_pending_uploaded(bake->zones);
        bool const capped = bake->caps.stage_prebake && !whole && trspk_bake_stage_capped(bake);
        if( whole || capped || !bake->caps.stage_prebake )
        {
            int received = 0;
            for( uint32_t z = 0u; z < bake->zones->high; z++ )
                received += bake->zones->zones[z].pending ? 1 : 0;
            ToriDraw_SceneStageMarkPrepared(scene, stage_id, whole, received);
            if( !ToriDraw_SceneStagePrepared(scene) )
                return;
            if( !bake->stage_prepared_said )
            {
                bake->stage_prepared_said = true;
                if( bake->backend.stage_prepared )
                    bake->backend.stage_prepared(bake->backend.ctx, stage_id);
                trspk_bake_prof_event(
                    bake, whole ? "prepared" : capped ? "prepared_capped" : "prepared_unbaked", 0u, 0u);
            }
        }
    }
    else if( !sent )
        bake->stage_prepared_said = false;
}

/* The presented window became whole: the replace path's end (the next frame
 * draws all of it), the "whole" line, what a record of it filled (the job's
 * estimate of the next stage), and the free list's cap. */
static void
trspk_bake_window_whole(
    struct TRSPK_Bake* bake,
    struct ToriDraw_Scene* scene)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    struct TRSPK_ZoneWindowStats stats = table->presented_stats;
    uint64_t vertices = 0u;
    uint64_t records = 0u;
    table->window_whole = true;
    stats.uploaded = stats.zones;
    stats.uploads = table->after_uploads;
    stats.bytes = table->after_bytes;
    stats.frames = bake->frame_serial - table->present_frame;
    trspk_zone_counts_take(table, &stats);
    if( bake->backend.zone_window && table->window_size > 0 )
        bake->backend.zone_window(bake->backend.ctx, "whole", &stats);
    for( uint32_t z = 0u; z < table->high; z++ )
        if( table->zones[z].presented )
        {
            vertices += table->zones[z].record_vertices;
            records += table->zones[z].record_count;
        }
    if( scene && records > 0u )
        ToriDraw_SceneSetStageRecordBytes(scene, (uint32_t)(vertices * bake->caps.vertex_bytes / records));
    trspk_bake_prof_event(bake, "whole", (uint32_t)records, 0u);
}

void
trspk_bake_drawn(
    struct TRSPK_Bake* bake,
    uint64_t render_start_us)
{
    assert(bake);
    g_trspk_bake_active = bake;
    trspk_bake_prof_rendered(bake, render_start_us);
}

void
trspk_bake_step(
    struct TRSPK_Bake* bake,
    struct Ledger* ledger)
{
    struct TRSPK_ZoneTable* table;
    struct ToriDraw_Scene* scene;
    bool stage_open;
    bool sent;
    bool sent_here;
    assert(bake);
    assert(ledger);
    table = bake->zones;
    scene = *bake->backend.scene;
    bake->frame_serial++;
    stage_open = scene && ToriDraw_SceneStageOpen(scene);
    sent = stage_open && ToriDraw_SceneStageSent(scene);
    sent_here = sent && bake->stage_sent_frames++ > 0u;
    if( !sent )
        bake->stage_sent_frames = 0u;
    /* The zones the last presents dropped, a few a step (trspk_zone.h THE
     * BUFFERS): before the bake, whose buffers they may free -- from the step
     * after the one that dropped them (this step's increment above makes
     * the present's own frame drop_frame + 1). */
    if( table->drop_count > 0u && bake->frame_serial - table->drop_frame > 1u )
        (void)trspk_zone_drops_release(bake, TRSPK_ZONE_DROP_RECORDS);
    if( table->baking != TRSPK_ZONE_CAP || trspk_bake_zone_next(bake) != TRSPK_ZONE_CAP )
    {
        /* Counted, a frame takes a page more while the presented window has
         * holes. */
        struct LedgerKind* kind = &ledger->kind[LEDGER_BAKE];
        kind->counted_amount = !trspk_zone_window_whole(table) || bake->replacing
                                   ? TRSPK_BAKE_LOCKED_INPLACE_VERTICES
                                   : TRSPK_BAKE_LOCKED_VERTICES;
        kind->counted_over = TRSPK_BAKE_LOCKED_OVERRUN_VERTICES;
        trspk_bake_prof_budget(Ledger_LeftUs(ledger));
        trspk_bake_zones(bake, ledger);
    }
    /* What a draw asked for and did not get this frame is asked again by the
     * next frame's draws. */
    if( table->any_wanted )
        for( uint32_t z = 0u; z < table->high; z++ )
            table->zones[z].wanted = false;
    table->any_wanted = false;
    if( stage_open )
        trspk_bake_stage_report(bake, scene, sent, sent_here);
    else
        bake->stage_prepared_said = false;
    if( !table->window_whole && trspk_zone_window_whole(table) )
        trspk_bake_window_whole(bake, scene);
    if( bake->replacing && table->window_whole )
        trspk_bake_set_replacing(bake, false);
    /* The job's stage decision, in the unit of its estimate: the bytes the
     * zones' bakes FILLED, not their buffers' size classes (the job adds the
     * next window's estimate as records x the bytes a record filled,
     * ToriDraw_SceneSetStageRecordBytes, and the cap is two windows of
     * vertices; counting the classes on one side only refused every dense
     * window's stage -- 87 MB of buffers for Varrock's 74 MB plus its next
     * 71 MB over the 156 MB cap). No GPU cap (GL3, D3D9): the heap decides. */
    if( scene )
        ToriDraw_SceneSetStageGpu(
            scene, trspk_zone_filled_bytes(table, bake->caps.vertex_bytes), bake->caps.gpu_world_cap_bytes);
    /* Idle for long (no zone begun, dropped or presented): the free buffers
     * go, one a step (THE BUFFERS). */
    if( bake->frame_serial - table->active_frame >= TRSPK_ZONE_IDLE_RELEASE_FRAMES )
        trspk_zone_free_trim(bake, true);
    trspk_bake_pool_step(bake);
    trspk_bake_prof_frame_end(bake);
}

void
trspk_bake_host_step(
    struct Ledger* ledger,
    bool can_upload)
{
    assert(ledger);
    /* A frame that drew nothing (render skip, a held or hidden frame) still
     * bakes: the bake is the host's step, not the draw's. */
    if( g_trspk_bake_active && can_upload )
        trspk_bake_step(g_trspk_bake_active, ledger);
}

bool
trspk_bake_host_waits(void)
{
    struct TRSPK_Bake const* bake = g_trspk_bake_active;
    return bake && (bake->zones->baking != TRSPK_ZONE_CAP || trspk_bake_zone_next(bake) != TRSPK_ZONE_CAP);
}

#if TORIRS_BAKE_PROFILING
#include "trspk_bake_profiling.u.c"
#endif
