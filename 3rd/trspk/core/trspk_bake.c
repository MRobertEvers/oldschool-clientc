#include "trspk_bake.h"
#include "trspk_bake_profiling.h"
#include "../trspk_alloc.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* The host's frame (trspk_bake_host_frame_begin/_end): whether it is frame
 * locked, the scheduler that baked last, and whether it has stepped in this
 * host frame. One renderer draws at a time. */
static bool g_trspk_bake_frame_locked;
static struct TRSPK_Bake* g_trspk_bake_active;
static bool g_trspk_bake_stepped;

/* The frame's budget: a deadline on the back end's clock, or -- frame locked
 * -- a count of vertices, so that nothing the scheduler decides reads a clock
 * and two runs bake, upload and draw the same records on the same frames. */
struct trspk_bake_budget
{
    bool locked;
    uint64_t deadline_us;
    uint64_t vertices_left;
};

static bool
trspk_bake_spent(
    struct TRSPK_Bake const* bake,
    struct trspk_bake_budget const* budget)
{
    if( budget->locked )
        return budget->vertices_left == 0u;
    return bake->backend.now_us(bake->backend.ctx) >= budget->deadline_us;
}

static void
trspk_bake_charge(
    struct trspk_bake_budget* budget,
    uint32_t vertices)
{
    if( budget->locked )
        budget->vertices_left = vertices >= budget->vertices_left ? 0u : budget->vertices_left - vertices;
}

static struct ToriDraw_Scene*
trspk_bake_scene(struct TRSPK_Bake const* bake)
{
    struct ToriDraw_Scene* const scene = *bake->backend.scene;
    /* A stage is open only through the scene's events. */
    assert(scene);
    return scene;
}

/* A slot's VBO, transient on a back end that keeps no CPU copy. */
static void
trspk_bake_slot_transient(
    struct TRSPK_Bake* bake,
    struct TRSPK_WorldSlot* slot)
{
    if( bake->caps.free_after_upload && slot->batch )
        trspk_vbo_set_transient(trspk_batch32_vbo(slot->batch), true);
}

/* What went up is on the GPU alone now. Up whole (`complete`): every page
 * below the one being filled. Up in part -- an upload stopped at an arena the
 * pool could not give this step, leaving [dirty_first, end) dirty and all
 * before it sent -- every page below dirty_first. */
static void
trspk_bake_release_uploaded(
    struct TRSPK_Bake* bake,
    struct TRSPK_WorldSlot* slot,
    bool complete)
{
    struct TRSPK_VBO* vbo;
    uint32_t sent_end;
    if( !bake->caps.free_after_upload )
        return;
    /* A paged build (WebGL1/GLES2): its chunks are sent whole or by their
     * own dirty spans, so every clean one below the chunk being filled is on
     * the GPU; that one too once the build is whole. */
    if( slot->pages )
    {
        bake->pages_released += trspk_batch16_release_uploaded(slot->pages, complete && slot->unbaked == 0u);
        return;
    }
    if( !slot->batch )
        return;
    vbo = trspk_batch32_vbo(slot->batch);
    if( !vbo->transient )
        return;
    if( complete )
        sent_end = vbo->vertex_count;
    else if( trspk_vbo_is_dirty(vbo) && vbo->dirty_first < vbo->vertex_count )
        sent_end = vbo->dirty_first;
    else
        return; /* not up and not dirty: nothing is known to be on the GPU */
    bake->pages_released += trspk_vbo_release_pages_below(vbo, sent_end >> TRSPK_PAGE_SHIFT);
}

/* ---- THE GPU POOL (trspk_bake.h) ------------------------------------------------ */

/* The frame step from which a buffer last drawn at `drawn_frame` (if `drawn`)
 * may be written: TRSPK_BAKE_FRAMES_IN_FLIGHT steps on, or now. */
static uint32_t
trspk_bake_pool_ready_from(
    struct TRSPK_Bake const* bake,
    bool drawn,
    uint32_t drawn_frame)
{
    return drawn ? drawn_frame + TRSPK_BAKE_FRAMES_IN_FLIGHT : bake->frame_serial;
}

static bool
trspk_bake_spare_ready(
    struct TRSPK_Bake const* bake,
    struct TRSPK_BakeSpare const* spare)
{
    return (int32_t)(bake->frame_serial - spare->ready_frame) >= 0;
}

/* A buffer given back: a spare, written again from `ready_frame`. A full
 * list deletes it instead. */
static void
trspk_bake_spare_push(
    struct TRSPK_Bake* bake,
    struct TRSPK_BakeSpare* list,
    uint32_t* count,
    uint32_t buffer,
    uint32_t ready_frame,
    bool arena)
{
    assert(buffer);
    if( *count == TRSPK_BAKE_SPARE_MAX )
    {
        bake->backend.buffer_delete(bake->backend.ctx, buffer);
        if( arena )
            bake->pool.arenas_deleted++;
        else
            bake->pool.pages_deleted++;
        trspk_bake_prof_pool(bake);
        return;
    }
    list[*count].buffer = buffer;
    list[*count].ready_frame = ready_frame;
    (*count)++;
}

/* The oldest spare that may be written, taken; 0 when none may. */
static uint32_t
trspk_bake_spare_take(
    struct TRSPK_Bake const* bake,
    struct TRSPK_BakeSpare* list,
    uint32_t* count)
{
    for( uint32_t i = 0u; i < *count; i++ )
    {
        uint32_t const buffer = list[i].buffer;
        if( !trspk_bake_spare_ready(bake, &list[i]) )
            continue;
        memmove(&list[i], &list[i + 1u], (size_t)(*count - i - 1u) * sizeof(*list));
        (*count)--;
        return buffer;
    }
    return 0u;
}

/* Buffers that are not a spare free to take now: the builds' and the held. */
static uint32_t
trspk_bake_pool_arenas_held(struct TRSPK_Bake const* bake)
{
    struct TRSPK_BakePool const* pool = &bake->pool;
    uint32_t held = pool->arena_count[0] + pool->arena_count[1];
    for( uint32_t i = 0u; i < pool->spare_arena_count; i++ )
        held += trspk_bake_spare_ready(bake, &pool->spare_arenas[i]) ? 0u : 1u;
    return held;
}

static uint32_t
trspk_bake_pool_arena_total(struct TRSPK_Bake const* bake)
{
    return bake->pool.arena_count[0] + bake->pool.arena_count[1] + bake->pool.spare_arena_count;
}

static uint64_t
trspk_bake_arena_bytes(struct TRSPK_Bake const* bake)
{
    return (uint64_t)trspk_bake_arena_vertices(bake) * bake->caps.vertex_bytes;
}

/* Arenas the pool may hold for a stage: the cap's two builds; no cap, two of
 * the largest build. */
static uint32_t
trspk_bake_pool_arena_cap(struct TRSPK_Bake const* bake)
{
    uint64_t const arena_bytes = trspk_bake_arena_bytes(bake);
    if( bake->caps.gpu_world_cap_bytes == 0u || arena_bytes == 0u )
        return 2u * trspk_bake_arena_max(bake);
    return (uint32_t)(bake->caps.gpu_world_cap_bytes / arena_bytes);
}

/* The app's policy (ToriDraw_SceneSetStagePoolPolicy): true when the pool
 * keeps a floor and makes ahead of an expected stage; *out_app_cap the app's
 * own cap on two scenes' world bytes (0: none). A lane that does not prebake
 * a stage (low memory) keeps neither: the pool as it was. */
static bool
trspk_bake_pool_keeps(
    struct TRSPK_Bake const* bake,
    uint64_t* out_app_cap)
{
    struct ToriDraw_Scene* const scene = *bake->backend.scene;
    bool keep = false;
    *out_app_cap = 0u;
    if( !scene || !bake->pooled || !bake->caps.stage_prebake )
        return false;
    ToriDraw_SceneStagePoolPolicy(scene, out_app_cap, &keep);
    return keep;
}

/* Arenas the pool may still create this frame step: within
 * TRSPK_BAKE_POOL_STEP_BYTES (at least one a step); one a step without the
 * policy, as before. */
static uint32_t
trspk_bake_pool_step_room(struct TRSPK_Bake const* bake)
{
    uint64_t const arena_bytes = trspk_bake_arena_bytes(bake);
    uint64_t const made = bake->pool.arena_bytes_this_step;
    uint64_t app_cap;
    if( !trspk_bake_pool_keeps(bake, &app_cap) || arena_bytes == 0u )
        return made > 0u ? 0u : 1u;
    if( made == 0u )
        return TRSPK_BAKE_POOL_STEP_BYTES >= arena_bytes ? (uint32_t)(TRSPK_BAKE_POOL_STEP_BYTES / arena_bytes) : 1u;
    return made >= TRSPK_BAKE_POOL_STEP_BYTES ? 0u : (uint32_t)((TRSPK_BAKE_POOL_STEP_BYTES - made) / arena_bytes);
}

/* The vertices `slot`'s GPU storage spans: its one buffer's count, or a
 * paged build's (WebGL1/GLES2) chunks as whole pages; 0 with no build. */
static uint64_t
trspk_bake_world_extent(struct TRSPK_WorldSlot const* slot)
{
    if( slot->batch )
        return trspk_batch32_vbo(slot->batch)->vertex_count;
    if( slot->pages )
        return (uint64_t)trspk_batch16_chunk_count(slot->pages) << TRSPK_PAGE_SHIFT;
    return 0u;
}

/* Arenas a build of `vertices` takes, and a sixteenth for the pages its
 * records skip to (a record never crosses a page). */
static uint32_t
trspk_bake_pool_arenas_for(
    struct TRSPK_Bake const* bake,
    uint64_t vertices)
{
    uint64_t want;
    vertices += vertices / 16u;
    want = (vertices + trspk_bake_arena_vertices(bake) - 1u) / trspk_bake_arena_vertices(bake);
    return want > trspk_bake_arena_max(bake) ? trspk_bake_arena_max(bake) : (uint32_t)want;
}

/* THE FLOOR: the spare arenas kept at rest -- a stage the size of the drawn
 * build, within the cap (the renderer's, and the app's when it has one) less
 * what the builds hold. 0 without the policy, or with nothing drawn. */
static uint32_t
trspk_bake_pool_floor(struct TRSPK_Bake const* bake)
{
    struct TRSPK_BakePool const* pool = &bake->pool;
    struct TRSPK_WorldSlot const* world = &bake->build->world;
    uint64_t app_cap;
    uint32_t cap;
    uint32_t builds;
    uint32_t floor;
    if( !trspk_bake_pool_keeps(bake, &app_cap) || !world->drawable )
        return 0u;
    floor = trspk_bake_pool_arenas_for(bake, trspk_bake_world_extent(world));
    cap = trspk_bake_pool_arena_cap(bake);
    if( app_cap > 0u && app_cap / trspk_bake_arena_bytes(bake) < cap )
        cap = (uint32_t)(app_cap / trspk_bake_arena_bytes(bake));
    builds = pool->arena_count[0] + pool->arena_count[1];
    if( builds >= cap )
        return 0u;
    if( floor > cap - builds )
        floor = cap - builds;
    return floor > TRSPK_BAKE_SPARE_MAX ? TRSPK_BAKE_SPARE_MAX : floor;
}

/* Arenas within the step's budget (trspk_bake_pool_step_room). Two exceptions:
 *   - a drawn build on the REPLACE PATH takes what its upload reaches: no
 *     world is drawn, the app shows "Loading - please wait.", and an upload
 *     held to one arena a step kept the baked pages on the CPU (the login
 *     build's malloc high-water 410 -> 550 MB, its whole 90 -> 225 ms on the
 *     Mac); an in-place build used to make its one buffer of the whole size
 *     at END, the same cost in one frame;
 *   - a page buffer (a quarter of an arena) is made whenever asked: a pose is
 *     drawn the frame it is baked, so its page cannot wait. */
static uint32_t
trspk_bake_pool_create(
    struct TRSPK_Bake* bake,
    uint32_t vertices,
    bool page)
{
    struct TRSPK_BakePool* pool = &bake->pool;
    uint32_t buffer;
    bool const arena = !page;
    if( arena && trspk_bake_pool_step_room(bake) == 0u && !bake->replacing )
        return 0u;
    buffer = bake->backend.buffer_create(bake->backend.ctx, vertices, arena);
    if( !buffer )
        return 0u;
    if( arena )
    {
        pool->arena_bytes_this_step += trspk_bake_arena_bytes(bake); /* cleared at the step's end */
        pool->arenas_made++;
    }
    else
        pool->pages_made++;
    trspk_bake_prof_pool(bake);
    return buffer;
}

static void
trspk_bake_pool_return_arenas(
    struct TRSPK_Bake* bake,
    enum TRSPK_BakeSide side,
    uint32_t from,
    bool drawn,
    uint32_t drawn_frame)
{
    struct TRSPK_BakePool* pool = &bake->pool;
    uint32_t const ready = trspk_bake_pool_ready_from(bake, drawn, drawn_frame);
    if( !bake->pooled )
        return;
    for( uint32_t k = from; k < pool->arena_count[side]; k++ )
        trspk_bake_spare_push(bake, pool->spare_arenas, &pool->spare_arena_count, pool->arenas[side][k], ready, true);
    if( pool->arena_count[side] > from )
        pool->arena_count[side] = from;
    pool->active_frame = bake->frame_serial;
}

uint32_t
trspk_bake_arena_take(
    struct TRSPK_Bake* bake,
    enum TRSPK_BakeSide side,
    uint32_t k)
{
    struct TRSPK_BakePool* pool;
    assert(bake);
    assert(bake->pooled);
    assert((unsigned)side < 2u);
    /* More than TRSPK_BAKE_BUILD_PAGE_MAX pages is a build three times the
     * densest region there is. */
    assert(k < trspk_bake_arena_max(bake));
    pool = &bake->pool;
    while( pool->arena_count[side] <= k )
    {
        uint32_t buffer = trspk_bake_spare_take(bake, pool->spare_arenas, &pool->spare_arena_count);
        if( !buffer )
            buffer = trspk_bake_pool_create(bake, trspk_bake_arena_vertices(bake), false);
        if( !buffer )
            return 0u;
        pool->arenas[side][pool->arena_count[side]++] = buffer;
        pool->active_frame = bake->frame_serial;
        if( trspk_bake_pool_arena_total(bake) > pool->arenas_high )
            pool->arenas_high = trspk_bake_pool_arena_total(bake);
    }
    return pool->arenas[side][k];
}

uint32_t
trspk_bake_arena_buffer(
    struct TRSPK_Bake const* bake,
    enum TRSPK_BakeSide side,
    uint32_t k)
{
    assert(bake);
    assert((unsigned)side < 2u);
    return k < bake->pool.arena_count[side] ? bake->pool.arenas[side][k] : 0u;
}

uint32_t
trspk_bake_arena_count(
    struct TRSPK_Bake const* bake,
    enum TRSPK_BakeSide side)
{
    assert(bake);
    assert((unsigned)side < 2u);
    return bake->pool.arena_count[side];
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
    assert(bake->pooled);
    assert(out_previous);
    assert(out_fresh);
    /* The pose cache's cap keeps the static group to about a third of this. */
    assert(page < TRSPK_BAKE_POSE_PAGE_MAX);
    pool = &bake->pool;
    *out_previous = 0u;
    *out_fresh = page >= pool->page_count;
    while( pool->page_count <= page )
    {
        uint32_t buffer = trspk_bake_spare_take(bake, pool->spare_pages, &pool->spare_page_count);
        if( !buffer )
            buffer = trspk_bake_pool_create(bake, TRSPK_PAGE_VERTICES, true);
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
    fresh = trspk_bake_spare_take(bake, pool->spare_pages, &pool->spare_page_count);
    if( !fresh )
        fresh = trspk_bake_pool_create(bake, TRSPK_PAGE_VERTICES, true);
    if( !fresh )
        return 0u;
    *out_previous = pool->pages[page];
    trspk_bake_spare_push(bake,
        pool->spare_pages,
        &pool->spare_page_count,
        pool->pages[page],
        last + TRSPK_BAKE_FRAMES_IN_FLIGHT,
        false);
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
        trspk_bake_spare_push(
            bake,
            pool->spare_pages,
            &pool->spare_page_count,
            pool->pages[page],
            pool->page_drawn_frame[page] + TRSPK_BAKE_FRAMES_IN_FLIGHT,
            false);
    }
}

/* THE ZONED WORLD: every zone's buffer, and the free list's, deleted (the
 * renderer's GL objects go) or forgotten (the context lost them). Every zone
 * with records is baked again, from its records, in arrival order. */
static void
trspk_bake_zones_lost(
    struct TRSPK_Bake* bake,
    bool delete_buffers)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    if( !table )
        return;
    for( uint32_t i = 0u; i < table->free_count; i++ )
        if( delete_buffers )
            bake->backend.buffer_delete(bake->backend.ctx, table->free_buffers[i].buffer);
    table->free_count = 0u;
    table->queue_count = 0u;
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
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
    /* The queue again, in arrival order (a zone's serial): an insertion. */
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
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
    if( delete_buffers && bake->pooled )
    {
        for( uint32_t side = 0u; side < 2u; side++ )
            for( uint32_t k = 0u; k < pool->arena_count[side]; k++ )
                bake->backend.buffer_delete(bake->backend.ctx, pool->arenas[side][k]);
        for( uint32_t i = 0u; i < pool->spare_arena_count; i++ )
            bake->backend.buffer_delete(bake->backend.ctx, pool->spare_arenas[i].buffer);
        for( uint32_t i = 0u; i < pool->page_count; i++ )
            bake->backend.buffer_delete(bake->backend.ctx, pool->pages[i]);
        for( uint32_t i = 0u; i < pool->spare_page_count; i++ )
            bake->backend.buffer_delete(bake->backend.ctx, pool->spare_pages[i].buffer);
    }
    pool->arena_count[0] = 0u;
    pool->arena_count[1] = 0u;
    pool->spare_arena_count = 0u;
    pool->page_count = 0u;
    pool->spare_page_count = 0u;
    pool->stage_drawn = false;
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
    return (uint64_t)trspk_bake_pool_arena_total(bake) * trspk_bake_arena_bytes(bake) +
           (uint64_t)(pool->page_count + pool->spare_page_count) * TRSPK_PAGE_VERTICES *
               (bake->caps.page_vertex_bytes ? bake->caps.page_vertex_bytes : bake->caps.vertex_bytes) +
           (bake->zones ? trspk_zone_gpu_bytes(bake->zones, bake->caps.vertex_bytes) : 0u);
}

/* The stage's arenas go back: the retired build's after a swap (held until
 * its last draw is in flight no more), a cancelled stage's at once. */
static void
trspk_bake_pool_release_stage(struct TRSPK_Bake* bake)
{
    struct TRSPK_BakePool* pool = &bake->pool;
    trspk_bake_pool_return_arenas(bake, TRSPK_BAKE_SIDE_STAGE, 0u, pool->stage_drawn, pool->stage_drawn_frame);
    pool->stage_drawn = false;
}

/* One arena made, a spare from this step (`for_stage`: ahead of a stage open
 * or expected; else for the floor). False: none this step. */
static bool
trspk_bake_pool_make_spare(
    struct TRSPK_Bake* bake,
    bool for_stage)
{
    struct TRSPK_BakePool* pool = &bake->pool;
    uint32_t buffer;
    if( pool->spare_arena_count >= TRSPK_BAKE_SPARE_MAX )
        return false;
    buffer = trspk_bake_pool_create(bake, trspk_bake_arena_vertices(bake), false);
    if( !buffer )
        return false;
    trspk_bake_spare_push(bake, pool->spare_arenas, &pool->spare_arena_count, buffer, bake->frame_serial, true);
    if( for_stage )
        pool->arenas_made_staged++;
    else
        pool->arenas_made_floor++;
    if( trspk_bake_pool_arena_total(bake) > pool->arenas_high )
        pool->arenas_high = trspk_bake_pool_arena_total(bake);
    return true;
}

/* After the step's work, within the step's budget: arenas made AHEAD of an
 * open stage's need (what it has placed, or the scene it replaces if more) or
 * of an expected one's (the job's estimate, or the scene it replaces), within
 * the cap; at rest, the floor kept up; after the quiet period, one spare
 * above the floor deleted. */
static void
trspk_bake_pool_step(struct TRSPK_Bake* bake)
{
    struct TRSPK_BakePool* pool = &bake->pool;
    struct TRSPK_WorldBuild const* build = bake->build;
    struct ToriDraw_Scene* const scene = *bake->backend.scene;
    bool const stage_open = trspk_world_build_stage_open(build) && bake->caps.stage_prebake;
    uint64_t app_cap;
    bool const keep = trspk_bake_pool_keeps(bake, &app_cap);
    int const expected = keep && scene && !stage_open ? ToriDraw_SceneStageExpected(scene) : 0;
    if( !bake->pooled )
        return;
    if( stage_open || expected > 0 )
    {
        uint64_t want_vertices = stage_open ? build->stage.record_vertices : 0u;
        uint32_t want;
        pool->active_frame = bake->frame_serial;
        if( expected > 0 && build->world.record_count > 0u )
            want_vertices = (uint64_t)expected * build->world.record_vertices / build->world.record_count;
        /* The drawn build's extent: its one buffer, or a paged build's
         * (WebGL1/GLES2) chunks, a page each. */
        if( trspk_bake_world_extent(&build->world) > want_vertices )
            want_vertices = trspk_bake_world_extent(&build->world);
        want = trspk_bake_pool_arenas_for(bake, want_vertices);
        while( pool->arena_count[TRSPK_BAKE_SIDE_STAGE] + pool->spare_arena_count < want &&
               trspk_bake_pool_arena_total(bake) < trspk_bake_pool_arena_cap(bake) &&
               trspk_bake_pool_make_spare(bake, true) )
        {
        }
    }
    else
    {
        uint32_t const floor = trspk_bake_pool_floor(bake);
        /* At rest, the drawn build whole and up: the floor made up. */
        if( !bake->replacing && build->world.unbaked == 0u )
            while( pool->spare_arena_count < floor && trspk_bake_pool_make_spare(bake, false) )
            {
            }
        if( bake->frame_serial - pool->active_frame >= TRSPK_BAKE_POOL_QUIET_FRAMES &&
            pool->spare_arena_count > floor && trspk_bake_spare_ready(bake, &pool->spare_arenas[0]) )
        {
            /* Quiet: the spares above the floor go, one a step. */
            bake->backend.buffer_delete(bake->backend.ctx, pool->spare_arenas[0].buffer);
            memmove(&pool->spare_arenas[0], &pool->spare_arenas[1],
                (size_t)(pool->spare_arena_count - 1u) * sizeof(pool->spare_arenas[0]));
            pool->spare_arena_count--;
            pool->arenas_deleted++;
            trspk_bake_prof_pool(bake);
        }
    }
    /* No page made or renamed for as long: the spare pages go, one a step. */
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
    pool->arena_bytes_this_step = 0u; /* the next step has its budget */
}

void
trspk_bake_init(
    struct TRSPK_Bake* bake,
    struct TRSPK_WorldBuild* build,
    const struct TRSPK_BakeBackend* backend,
    struct TRSPK_BakeCaps caps)
{
    assert(bake);
    assert(build);
    assert(backend);
    assert(backend->now_us);
    assert(backend->bake);
    assert(backend->upload);
    assert(backend->stage_reserve);
    assert(backend->scene);
    assert(backend->stage_release);
    /* The pool's two halves come together. */
    assert(!backend->buffer_create == !backend->buffer_delete);
    memset(bake, 0, sizeof(*bake));
    bake->build = build;
    bake->backend = *backend;
    bake->caps = caps;
    bake->pooled = backend->buffer_create != NULL;
    if( bake->pooled )
    {
        /* The back end's arena: whole pages, a power of two, at most 8. */
        assert(caps.arena_pages >= 1u);
        assert(caps.arena_pages <= 8u);
        assert((caps.arena_pages & (caps.arena_pages - 1u)) == 0u);
        bake->pool.arena_shift = TRSPK_PAGE_SHIFT;
        while( (1u << (bake->pool.arena_shift - TRSPK_PAGE_SHIFT)) < caps.arena_pages )
            bake->pool.arena_shift++;
    }
    else
        bake->pool.arena_shift = TRSPK_PAGE_SHIFT;
    if( caps.zoned )
    {
        /* A zone's buffer is the pool's kind of buffer, and its bake and
         * upload are the lane's (trspk_zone.h, the lane's contract). */
        assert(backend->buffer_create);
        assert(backend->zone_bake);
        assert(backend->zone_upload);
        assert(caps.vertex_bytes > 0u);
        bake->zones = trspk_zone_table_new(caps.zone_format);
    }
    trspk_bake_prof_attach(bake);
}

void
trspk_bake_free(struct TRSPK_Bake* bake)
{
    if( !bake )
        return;
    if( g_trspk_bake_active == bake )
        g_trspk_bake_active = NULL;
    if( bake->wanted )
        TRSPK_FREE(bake->wanted);
    bake->wanted = NULL;
    bake->wanted_count = 0u;
    bake->wanted_cap = 0u;
    /* Its buffers are the renderer's to delete first (trspk_bake_pool_release). */
    trspk_zone_table_free(bake->zones);
    bake->zones = NULL;
}

/* The replace path's word to the scene: the drawn build is not whole, draw
 * no world (the app shows "Loading - please wait." instead). */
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

/* The drawn build changed: nothing it asked before is its own. */
static void
trspk_bake_world_reset(struct TRSPK_Bake* bake)
{
    bake->wanted_count = 0u;
    bake->world_whole_said = false;
}

/* Whether the drawn build's buffer may still be read by the GPU: a frame
 * drew from it fewer than TRSPK_BAKE_FRAMES_IN_FLIGHT frame steps ago. */
static bool
trspk_bake_world_in_flight(struct TRSPK_Bake const* bake)
{
    return bake->world_drawn_ever && (int32_t)(bake->world_drawn_frame + TRSPK_BAKE_FRAMES_IN_FLIGHT - bake->frame_serial) > 0;
}

void
trspk_bake_note_drawn_write(
    struct TRSPK_Bake* bake,
    enum TRSPK_BakeWrite cause,
    uint64_t bytes)
{
    assert(bake);
    assert((unsigned)cause < TRSPK_BAKE_WRITE_COUNT);
    bake->drawn_writes[cause]++;
    bake->drawn_write_bytes[cause] += bytes;
}

void
trspk_bake_release_retired(struct TRSPK_Bake* bake)
{
    assert(bake);
    if( !bake->build->stage_release_pending )
        return;
    bake->backend.stage_release(bake->backend.ctx);
    trspk_bake_pool_release_stage(bake);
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
trspk_bake_note_world_upload(
    struct TRSPK_Bake* bake,
    bool ok)
{
    assert(bake);
    bake->world_upload_failed = !ok;
}

bool
trspk_bake_world_upload_failed(struct TRSPK_Bake const* bake)
{
    assert(bake);
    return bake->world_upload_failed;
}

void
trspk_bake_event(
    struct TRSPK_Bake* bake,
    enum TRSPK_BakeEvent event)
{
    struct TRSPK_WorldSlot const* world;
    assert(bake);
    world = &bake->build->world;
    if( event == TRSPK_BAKE_EV_STAGE_BEGIN )
    {
        trspk_bake_slot_transient(bake, &bake->build->stage);
        bake->stage_sent_frames = 0u;
        bake->stage_prepared_said = false;
        /* A retired build's arenas not given back yet (a stage begun before
         * the step after a swap) go now, held: the new stage writes none of
         * them. */
        trspk_bake_pool_release_stage(bake);
        trspk_bake_prof_event(bake, "stage_begin", 0u, 0u);
        return;
    }
    if( event == TRSPK_BAKE_EV_GPU_RESET )
    {
        struct TRSPK_WorldBuild* build = bake->build;
        /* The storage a failed upload was about is gone with the GPU's. */
        bake->world_upload_failed = false;
        build->world.uploaded_seq = 0u;
        build->stage.uploaded_seq = 0u;
        /* The pool's buffers went with the context: forgotten, not deleted. */
        trspk_bake_pool_forget(bake);
        /* No CPU copy to send again: baked again, from the records. */
        if( bake->caps.free_after_upload )
        {
            trspk_world_slot_rebake(&build->world);
            if( trspk_world_build_stage_open(build) )
                trspk_world_slot_rebake(&build->stage);
        }
        /* The replace path until it is all up again: nothing is drawn from
         * a buffer the GPU lost. */
        if( build->world.drawable && build->world.record_count > 0u )
            trspk_bake_set_replacing(bake, true);
        if( trspk_world_build_stage_open(build) )
        {
            ToriDraw_SceneStageBatchMarkUnprepared(trspk_bake_scene(bake), build->stage.batch_id);
            bake->stage_prepared_said = false;
        }
        /* THE ZONED WORLD: the pool's forgetting queued every zone again
         * (trspk_bake_zones_lost). A window that is not whole now is on the
         * replace path; a pending one is not prepared any more. */
        if( bake->zones )
        {
            struct ToriDraw_Scene* const scene = *bake->backend.scene;
            if( !trspk_zone_window_whole(bake->zones) )
                trspk_bake_set_replacing(bake, true);
            if( scene && ToriDraw_SceneStageBatchOpen(scene) && !trspk_zone_pending_uploaded(bake->zones) )
            {
                ToriDraw_SceneStageBatchMarkUnprepared(scene, ToriDraw_SceneStageBatchId(scene));
                bake->stage_prepared_said = false;
            }
        }
        trspk_bake_prof_event(bake, "gpu_reset", world->record_count, world->unbaked);
        return;
    }
    if( event == TRSPK_BAKE_EV_STAGE_GPU_RESET )
    {
        struct TRSPK_WorldBuild* build = bake->build;
        assert(!bake->caps.free_after_upload);
        build->stage.uploaded_seq = 0u;
        if( trspk_world_build_stage_open(build) )
        {
            ToriDraw_SceneStageBatchMarkUnprepared(trspk_bake_scene(bake), build->stage.batch_id);
            bake->stage_prepared_said = false;
        }
        trspk_bake_prof_event(bake, "stage_gpu_reset", build->stage.record_count, build->stage.unbaked);
        return;
    }
    if( event == TRSPK_BAKE_EV_STAGE_CANCEL )
    {
        /* Everything it took, now: its records were dropped by the caller. */
        bake->stage_sent_frames = 0u;
        bake->build->stage_release_pending = true;
        bake->backend.stage_release(bake->backend.ctx);
        trspk_bake_pool_release_stage(bake);
        return;
    }
    trspk_bake_world_reset(bake);
    /* BEGIN, CLEAR and SWAP end the drawn build, and with it the storage a
     * failed upload was about; END keeps it. */
    if( event != TRSPK_BAKE_EV_END )
        bake->world_upload_failed = false;
    /*
     * THE REPLACE PATH. A build begun in place (a blocking rebuild, the first
     * build after login, a stage refused at the memory bound, a lane that
     * does not stage) or a stage swapped in before it was prepared (a swap that
     * had to happen first: app_world_job_swap_now) is not drawn at all until every record is baked and
     * uploaded: no frame draws from its buffer while it is written. A
     * prepared stage swaps in whole and is drawn at once.
     */
    if( event == TRSPK_BAKE_EV_BEGIN )
    {
        trspk_bake_slot_transient(bake, &bake->build->world);
        trspk_bake_set_replacing(bake, true);
        /* The scene blanked the frames since it queued this
         * (ToriDraw_SceneWorldPending); this renderer's word from here. */
        ToriDraw_SceneWorldReplaceTaken(trspk_bake_scene(bake));
    }
    else if( event == TRSPK_BAKE_EV_CLEAR )
    {
        trspk_bake_set_replacing(bake, false);
        trspk_bake_pool_return_arenas(
            bake, TRSPK_BAKE_SIDE_WORLD, 0u, bake->world_drawn_ever, bake->world_drawn_frame);
    }
    else if( event == TRSPK_BAKE_EV_SWAP )
    {
        /* The builds' arenas go with them; the retired build's are given
         * back by the next step (stage_release), held from its last draw. */
        struct TRSPK_BakePool* pool = &bake->pool;
        for( uint32_t k = 0u; k < TRSPK_BAKE_BUILD_PAGE_MAX; k++ )
        {
            uint32_t const arena = pool->arenas[0][k];
            pool->arenas[0][k] = pool->arenas[1][k];
            pool->arenas[1][k] = arena;
        }
        {
            uint32_t const count = pool->arena_count[0];
            pool->arena_count[0] = pool->arena_count[1];
            pool->arena_count[1] = count;
        }
        pool->stage_drawn = bake->world_drawn_ever;
        pool->stage_drawn_frame = bake->world_drawn_frame;
        pool->active_frame = bake->frame_serial;
        trspk_bake_set_replacing(bake, world->unbaked > 0u || world->uploaded_seq != world->baked_seq);
        ToriDraw_SceneWorldReplaceTaken(trspk_bake_scene(bake));
    }
    if( event == TRSPK_BAKE_EV_END )
        trspk_bake_prof_event(bake, "end", world->record_count, world->unbaked);
    else if( event == TRSPK_BAKE_EV_SWAP )
        trspk_bake_prof_event(bake, "swap", world->record_count, world->unbaked);
}

static void
trspk_bake_want(
    struct TRSPK_Bake* bake,
    int record)
{
    if( bake->wanted_count == bake->wanted_cap )
    {
        uint32_t const cap = bake->wanted_cap ? bake->wanted_cap * 2u : 1024u;
        int* grown = (int*)TRSPK_REALLOC(bake->wanted, (size_t)cap * sizeof(*grown));
        assert(grown);
        bake->wanted = grown;
        bake->wanted_cap = cap;
    }
    bake->wanted[bake->wanted_count++] = record;
}

bool
trspk_bake_hold(
    struct TRSPK_Bake* bake,
    int element_id,
    int anim_index,
    int pose_id)
{
    struct TRSPK_WorldSlot const* world;
    struct TRSPK_WorldRecord const* record;
    int r;
    assert(bake);
    world = &bake->build->world;
    /* THE ZONED WORLD (trspk_zone.h): a record of a presented zone is drawn
     * once its zone is up; until then it is held, and its zone asked for
     * first. The world build of a zoned lane is empty. */
    if( bake->zones )
    {
        struct TRSPK_Zone* zone;
        r = trspk_zone_find(bake->zones, element_id, anim_index, pose_id);
        if( r < 0 )
            return false;
        zone = &bake->zones->zones[bake->zones->records[r].zone];
        if( bake->replacing || zone->state != TRSPK_ZONE_UPLOADED )
        {
            zone->wanted = zone->wanted || zone->state == TRSPK_ZONE_QUEUED;
            trspk_bake_prof_count(TRSPK_BAKE_PROF_HELD, 1u);
            return true;
        }
        /* Its buffer is in flight from here (a drop holds it back). */
        zone->drawn = true;
        zone->drawn_frame = bake->frame_serial + 1u; /* this frame's step */
        return false;
    }
    if( !bake->replacing && world->unbaked == 0u && world->uploaded_seq == world->baked_seq )
    {
        /* A whole build is drawn: its buffer is in flight from here. */
        bake->world_drawn_frame = bake->frame_serial + 1u; /* this frame's step */
        bake->world_drawn_ever = true;
        return false;
    }
    if( !trspk_world_slot_describes(world, element_id) )
        return false;
    r = trspk_world_record_find(world, element_id, anim_index, pose_id);
    if( r < 0 )
        return false;
    record = &world->records[r];
    if( bake->replacing )
    {
        /* Nothing of a build on the replace path is drawn before it is whole
         * (the app draws no world then; this is the renderer's own guard). */
        trspk_bake_prof_count(TRSPK_BAKE_PROF_HELD, 1u);
        return true;
    }
    if( !record->baked )
    {
        trspk_bake_want(bake, r);
        trspk_bake_prof_count(TRSPK_BAKE_PROF_HELD, 1u);
        return true;
    }
    if( record->bake_seq > world->uploaded_seq )
    {
        trspk_bake_prof_count(TRSPK_BAKE_PROF_HELD, 1u);
        return true;
    }
    bake->world_drawn_frame = bake->frame_serial + 1u; /* this frame's step */
    bake->world_drawn_ever = true;
    return false;
}

bool
trspk_bake_upload_world(struct TRSPK_Bake* bake)
{
    struct TRSPK_WorldSlot* world;
    uint64_t bytes = 0u;
    bool complete = false;
    bool in_flight;
    assert(bake);
    world = &bake->build->world;
    if( world->baked_seq == world->uploaded_seq )
        return false;
    in_flight = trspk_bake_world_in_flight(bake);
    /* The replace path writes a buffer only once no frame in flight drew
     * from it: the old build's last draws had TRSPK_BAKE_FRAMES_IN_FLIGHT
     * frame steps to finish. The bake goes on meanwhile. */
    if( bake->replacing && in_flight )
        return false;
    {
        uint32_t const sent_seq = world->baked_seq;
        TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_UP_WORLD, 1u, bytes,
            bytes = bake->backend.upload(bake->backend.ctx, TRSPK_BAKE_SIDE_WORLD, &complete));
        /* A re-bake begun inside the upload (a GPU loss) restarted the
         * sequence: what was sent is not this build's any more. */
        if( complete && world->baked_seq >= sent_seq )
        {
            world->uploaded_seq = sent_seq;
            if( world->unbaked == 0u || world->baked_seq == sent_seq )
                trspk_bake_release_uploaded(bake, world, true);
        }
    }
    /* What is left of writes into a buffer the GPU may be drawing from: a
     * whole, drawn build patched (a texture's scroll bytes landing late), or
     * records added to a drawn build outside a rebuild. */
    if( in_flight && bytes > 0u )
        trspk_bake_note_drawn_write(
            bake, world->unbaked == 0u ? TRSPK_BAKE_WRITE_SCROLL : TRSPK_BAKE_WRITE_WORLD, bytes);
    return true;
}

/* The records this frame's draws asked for, within `budget`; the list is
 * the frame's. True: the deadline came first. A record asked twice, or baked
 * or detached since, is passed over. Every one taken: what is on screen is
 * baked (trspk_bake_world_upload_due). */
static bool
trspk_bake_wanted(
    struct TRSPK_Bake* bake,
    struct trspk_bake_budget* budget)
{
    struct TRSPK_WorldSlot* world = &bake->build->world;
    uint32_t const count = bake->wanted_count;
    bool late = false;
    for( uint32_t i = 0u; i < count; i++ )
    {
        int const r = bake->wanted[i];
        struct TRSPK_WorldRecord const* record;
        if( (uint32_t)r >= world->record_count )
            continue;
        record = &world->records[r];
        if( record->baked || trspk_element_mask_test(&world->detached, record->element_id) )
            continue;
        if( trspk_bake_spent(bake, budget) )
        {
            late = true;
            break;
        }
        trspk_bake_charge(budget, record->vertex_count);
        TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_BAKE, 1u, 0u, bake->backend.bake(bake->backend.ctx, world, r));
    }
    bake->wanted_count = 0u;
    return late;
}

/* The vertex `slot`'s build has placed up to, in its build's vertex space:
 * its one buffer's count, or a paged build's (WebGL1/GLES2) chunks, a page
 * each, to the last one's fill. */
static uint32_t
trspk_bake_slot_vertex_end(struct TRSPK_WorldSlot const* slot)
{
    uint32_t chunks;
    if( slot->batch )
        return trspk_batch32_vbo(slot->batch)->vertex_count;
    assert(slot->pages);
    chunks = trspk_batch16_chunk_count(slot->pages);
    if( chunks == 0u )
        return 0u;
    return ((chunks - 1u) << TRSPK_PAGE_SHIFT) +
           trspk_batch16_get_chunk(slot->pages, chunks - 1u)->vertex_count;
}

/* `slot`'s records in arrival order within `budget`. True: it ran out. It is
 * checked before each record, so a slice overruns by at most the largest
 * model's bake. */
static bool
trspk_bake_slot(
    struct TRSPK_Bake* bake,
    struct TRSPK_WorldSlot* slot,
    struct trspk_bake_budget* budget,
    uint32_t vertex_room)
{
    while( trspk_world_prefill_more(slot) )
    {
        int r;
        if( trspk_bake_spent(bake, budget) )
            return true;
        if( vertex_room != UINT32_MAX && trspk_bake_slot_vertex_end(slot) >= vertex_room )
            return true;
        r = trspk_world_prefill_next(slot);
        if( r < 0 )
            continue;
        trspk_bake_charge(budget, slot->records[r].vertex_count);
        TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_BAKE, 1u, 0u, bake->backend.bake(bake->backend.ctx, slot, r));
    }
    return false;
}

/* THE GPU POOL: the vertices a stage may bake up to this step -- the arenas
 * it holds, the spares free to take and the one this step may still make.
 * A stage baked past them waits on the CPU for arenas made one a step; held
 * to them, a baked page goes up the step it is baked (all but the last
 * record's: the room is checked before each record, and what went up is
 * released even when that record's arena is not there yet). No bound without
 * a pool, nor at the arena limit. */
static uint32_t
trspk_bake_stage_room(struct TRSPK_Bake const* bake)
{
    struct TRSPK_BakePool const* pool = &bake->pool;
    uint32_t arenas;
    if( !bake->pooled )
        return UINT32_MAX;
    arenas = pool->arena_count[TRSPK_BAKE_SIDE_STAGE] + trspk_bake_pool_step_room(bake);
    for( uint32_t i = 0u; i < pool->spare_arena_count; i++ )
        arenas += trspk_bake_spare_ready(bake, &pool->spare_arenas[i]) ? 1u : 0u;
    if( arenas >= trspk_bake_arena_max(bake) )
        return UINT32_MAX;
    return arenas * trspk_bake_arena_vertices(bake);
}

uint64_t
trspk_bake_stage_heap_bytes(
    uint64_t estimate,
    uint64_t record_bytes)
{
    return estimate * record_bytes;
}

uint64_t
trspk_bake_gpu_cap_bytes(
    uint32_t vertex_bytes,
    bool low_memory)
{
    uint64_t const page_bytes = (uint64_t)TRSPK_PAGE_VERTICES * vertex_bytes;
    return (low_memory ? TRSPK_BAKE_SCENE_PAGE_CAP + 16u : 2u * TRSPK_BAKE_SCENE_PAGE_CAP) * page_bytes;
}

/* A build's vertex storage as sized: its one buffer, or its pages (a paged
 * build, WebGL1/GLES2's). */
static uint64_t
trspk_bake_slot_bytes(
    struct TRSPK_Bake const* bake,
    struct TRSPK_WorldSlot const* slot)
{
    uint64_t vertices = 0u;
    if( slot->batch )
        vertices = trspk_batch32_vbo(slot->batch)->capacity;
    else if( slot->pages )
        /* Whole pages on the GPU, a chunk to a page, whether or not its CPU
         * copy was given back (trspk_batch16_release_uploaded). */
        vertices = (uint64_t)trspk_batch16_chunk_count(slot->pages) << TRSPK_PAGE_SHIFT;
    return vertices * bake->caps.vertex_bytes;
}

/* The world bytes in use: the two builds' storage as sized (what the GPU
 * holds of them, and on a lane that keeps it, the CPU copy as much again). A
 * paged build counted too: it was 0 for WebGL1/GLES2, and the device's cap
 * (trspk_bake_device_world_cap_bytes) read it as "nothing drawn". */
static uint64_t
trspk_bake_gpu_in_use(struct TRSPK_Bake const* bake)
{
    struct TRSPK_WorldBuild const* build = bake->build;
    return trspk_bake_slot_bytes(bake, &build->world) + trspk_bake_slot_bytes(bake, &build->stage);
}

bool
trspk_bake_stage_cap_fits(
    uint64_t in_use,
    uint64_t need,
    uint64_t cap)
{
    assert(cap > 0u);
    return need <= cap && in_use <= cap - need;
}

uint64_t
trspk_bake_device_world_cap_bytes(uint64_t device_bytes)
{
    if( device_bytes == 0u )
        device_bytes = TRSPK_BAKE_DEVICE_DEFAULT_BYTES;
    return device_bytes / TRSPK_BAKE_DEVICE_WORLD_SHARE;
}

bool
trspk_bake_stage_fits(
    uint64_t heap_in_use,
    uint64_t reservation,
    uint64_t stage_heap_bytes)
{
    if( reservation == 0u )
        return true;
    if( reservation <= TRSPK_BAKE_STAGE_HEAP_MARGIN_BYTES )
        return false;
    return heap_in_use + stage_heap_bytes <= reservation - TRSPK_BAKE_STAGE_HEAP_MARGIN_BYTES;
}


/* The stage may be baked: it is open, the renderer can hold it, and every add
 * of it has been here a frame (the frame the scene says "sent", its last adds
 * may still be on their way to the renderer). */
static bool
trspk_bake_stage_ready(struct TRSPK_Bake* bake)
{
    if( !trspk_world_build_stage_open(bake->build) || !bake->caps.stage_prebake )
        return false;
    if( !ToriDraw_SceneStageBatchSent(trspk_bake_scene(bake)) )
    {
        bake->stage_sent_frames = 0u;
        return false;
    }
    return bake->stage_sent_frames++ > 0u;
}

/* ---- THE ZONED WORLD's after-frame step (trspk_zone.h) ---------------------- */

/* Zone `z` may be baked now: queued, and drawn or to be drawn -- presented, or
 * (on a lane that prebakes) waiting for a window. */
static bool
trspk_bake_zone_bakeable(
    struct TRSPK_Bake const* bake,
    struct TRSPK_Zone const* zone)
{
    return zone->state == TRSPK_ZONE_QUEUED && (zone->presented || bake->caps.stage_prebake);
}

/* The next zone to bake: one a draw was held on, then the presented window's
 * in arrival order, then the rest in arrival order. TRSPK_ZONE_CAP: none. */
static uint32_t
trspk_bake_zone_next(struct TRSPK_Bake const* bake)
{
    struct TRSPK_ZoneTable const* table = bake->zones;
    for( uint32_t pass = 0u; pass < 3u; pass++ )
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

/* Whether zone `zone` fits what is left of the budget: the first of a frame
 * whenever any is left (a zone larger than a whole frame's budget is baked
 * anyway), the next only when its vertices fit -- counted when frame locked,
 * estimated from the measured rate otherwise. Asked before the bake starts. */
static bool
trspk_bake_zone_affordable(
    struct TRSPK_Bake const* bake,
    struct trspk_bake_budget const* budget,
    struct TRSPK_Zone const* zone,
    bool first)
{
    if( trspk_bake_spent(bake, budget) )
        return false;
    if( first )
        return true;
    if( budget->locked )
        return zone->record_vertices <= budget->vertices_left;
    return bake->backend.now_us(bake->backend.ctx) + bake->zones->us_per_kvertex * zone->record_vertices / 1024u <=
           budget->deadline_us;
}

/* A buffer for `vertices` (a size class): a dropped one of the class no frame
 * in flight reads, or a new one. 0: the GPU refused. */
static uint32_t
trspk_bake_zone_buffer_take(
    struct TRSPK_Bake* bake,
    uint32_t vertices)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    uint32_t buffer;
    for( uint32_t i = 0u; i < table->free_count; i++ )
    {
        struct TRSPK_ZoneBuffer const* spare = &table->free_buffers[i];
        if( spare->vertices != vertices || (int32_t)(bake->frame_serial - spare->ready_frame) < 0 )
            continue;
        buffer = spare->buffer;
        memmove(&table->free_buffers[i], &table->free_buffers[i + 1u],
            (size_t)(table->free_count - i - 1u) * sizeof(table->free_buffers[0]));
        table->free_count--;
        table->buffers_reused++;
        return buffer;
    }
    buffer = bake->backend.buffer_create(bake->backend.ctx, vertices, true);
    if( buffer )
        table->buffers_made++;
    return buffer;
}

/* Bake zone `z` whole into the scratch and send it into a buffer of its own.
 * False: the GPU refused a buffer or the upload (the zone stays queued and is
 * baked again on a later frame). Its records are placed one after another, a
 * record never crossing a page of the scratch; a hidden record is not baked
 * (its model may have gone with the change that hid it). */
static bool
trspk_bake_zone_bake(
    struct TRSPK_Bake* bake,
    uint32_t z)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    struct TRSPK_Zone* zone = &table->zones[z];
    struct TRSPK_VBO* vbo = table->scratch;
    uint32_t vertices;
    uint32_t class_vertices;
    uint32_t buffer;
    assert(zone->state == TRSPK_ZONE_QUEUED);
    trspk_vbo_reset(vbo);
    for( uint32_t i = 0u; i < zone->record_count; i++ )
    {
        int const r = zone->records[i];
        struct TRSPK_ZoneRecord* record = &table->records[r];
        uint32_t base;
        if( record->hidden )
        {
            record->vertex_base = UINT32_MAX;
            continue;
        }
        base = trspk_vbo_place(vbo, vbo->vertex_count, record->vertex_count);
        trspk_triangles_ensure(&table->scratch_triangles, (base + record->vertex_count) / 3u + 1u);
        record->vertex_base = base;
        TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_BAKE, 1u, 0u,
            bake->backend.zone_bake(bake->backend.ctx, z, r, vbo, &table->scratch_triangles, base));
    }
    vertices = vbo->vertex_count;
    table->zones_baked++;
    zone->wanted = false;
    if( vertices == 0u )
    {
        /* Every record hidden: drawable, with nothing in it. */
        zone->state = TRSPK_ZONE_UPLOADED;
        trspk_zone_queue_remove(table, z);
        return true;
    }
    class_vertices = trspk_zone_class_vertices(vertices);
    buffer = trspk_bake_zone_buffer_take(bake, class_vertices);
    if( !buffer )
        return false;
    {
        bool ok;
        TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_UP_WORLD, 1u, (uint64_t)vertices * bake->caps.vertex_bytes,
            ok = bake->backend.zone_upload(bake->backend.ctx, buffer, vbo, vertices));
        if( !ok )
        {
            trspk_zone_buffer_release(bake, buffer, class_vertices, bake->frame_serial);
            return false;
        }
    }
    zone->buffer = buffer;
    zone->buffer_vertices = class_vertices;
    zone->used_vertices = vertices;
    zone->state = TRSPK_ZONE_UPLOADED;
    trspk_zone_queue_remove(table, z);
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
    return true;
}

/* The zones' share of the frame step: their bake and upload within the
 * frame's budget, the pending window's "prepared", the presented window's
 * end of the replace path, and the free list's shrink. */
static void
trspk_bake_zone_frame(
    struct TRSPK_Bake* bake,
    uint64_t render_start_us)
{
    struct TRSPK_ZoneTable* table = bake->zones;
    struct ToriDraw_Scene* const scene = *bake->backend.scene;
    bool const stage_open = scene && ToriDraw_SceneStageBatchOpen(scene);
    bool const sent = stage_open && ToriDraw_SceneStageBatchSent(scene);
    /* Sent as of a frame step BEFORE this one: the frame the scene says
     * "sent", its last zones may still be on their way to this renderer (the
     * world build's stage waits the same frame, trspk_bake_stage_ready). */
    bool const sent_here = sent && bake->stage_sent_frames++ > 0u;
    if( !sent )
        bake->stage_sent_frames = 0u;
    uint32_t next = trspk_bake_zone_next(bake);
    if( next != TRSPK_ZONE_CAP )
    {
        struct trspk_bake_budget budget;
        bool const window_whole = trspk_zone_window_whole(table);
        bool first = true;
        memset(&budget, 0, sizeof(budget));
        budget.locked = g_trspk_bake_frame_locked;
        if( budget.locked )
        {
            /* A count of vertices, the in-place one while the drawn window
             * has holes: no clock is read. */
            budget.vertices_left = !window_whole || bake->replacing ? TRSPK_BAKE_LOCKED_INPLACE_VERTICES
                                                                    : TRSPK_BAKE_LOCKED_VERTICES;
            trspk_bake_prof_budget(0u);
        }
        else
        {
            uint64_t const now_us = bake->backend.now_us(bake->backend.ctx);
            uint64_t const render_us = now_us > render_start_us ? now_us - render_start_us : 0u;
            uint64_t slice_us = sent ? trspk_world_build_stage_wait_slice_us(bake->build, render_us)
                                     : trspk_world_build_slice_us(bake->build, render_us);
            /* The drawn window has holes: what it lacks is missing from the
             * screen, as an in-place build's records are. */
            if( (!window_whole || bake->replacing) && slice_us < bake->build->prep_inplace_us )
                slice_us = bake->build->prep_inplace_us;
            budget.deadline_us = now_us + slice_us;
            trspk_bake_prof_budget(slice_us);
        }
        while( next != TRSPK_ZONE_CAP &&
               trspk_bake_zone_affordable(bake, &budget, &table->zones[next], first) )
        {
            uint64_t const cost = table->zones[next].record_vertices;
            uint64_t const t0 = budget.locked ? 0u : bake->backend.now_us(bake->backend.ctx);
            if( !trspk_bake_zone_bake(bake, next) )
                break;
            trspk_bake_charge(&budget, (uint32_t)(cost > UINT32_MAX ? UINT32_MAX : cost));
            if( !budget.locked && cost > 0u )
            {
                /* The rate the next zone's estimate is made from: a running
                 * average over the last few zones. */
                uint64_t const sample = (bake->backend.now_us(bake->backend.ctx) - t0) * 1024u / cost;
                table->us_per_kvertex = table->us_per_kvertex ? (table->us_per_kvertex * 3u + sample) / 4u : sample;
            }
            first = false;
            next = trspk_bake_zone_next(bake);
        }
    }
    /* What a draw asked for and did not get this frame is asked again by
     * the next frame's draws. */
    for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
        table->zones[z].wanted = false;
    /* The pending window, to the job's swap: prepared once every zone of it
     * is up -- or, on a lane that does not prebake (low memory), as soon as
     * the scene has sent it all: it is baked after the present instead. */
    if( sent_here )
    {
        int const batch_id = ToriDraw_SceneStageBatchId(scene);
        bool const whole = bake->caps.stage_prebake && trspk_zone_pending_uploaded(table);
        if( whole || !bake->caps.stage_prebake )
        {
            ToriDraw_SceneStageBatchMarkPrepared(scene, batch_id, whole);
            if( !bake->stage_prepared_said )
            {
                bake->stage_prepared_said = true;
                if( bake->backend.stage_prepared )
                    bake->backend.stage_prepared(bake->backend.ctx, batch_id);
            }
        }
    }
    else if( !sent )
        bake->stage_prepared_said = false;
    /* The replace path ends on the frame the window is whole and up. */
    if( !table->window_whole && trspk_zone_window_whole(table) )
    {
        struct TRSPK_ZoneWindowStats stats = table->presented_stats;
        table->window_whole = true;
        stats.uploaded = stats.zones;
        stats.uploads = table->after_uploads;
        stats.bytes = table->after_bytes;
        stats.frames = bake->frame_serial - table->present_frame;
        if( bake->backend.zone_window && table->window_size > 0 )
            bake->backend.zone_window(bake->backend.ctx, "whole", &stats);
        /* What a record of this window cost: the job's estimate of the next
         * scene's (trspk_bake_stage_fits), as a whole world build says it. */
        if( scene )
        {
            uint64_t vertices = 0u;
            uint64_t records = 0u;
            for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
                if( table->zones[z].presented )
                {
                    vertices += table->zones[z].record_vertices;
                    records += table->zones[z].record_count;
                }
            if( records > 0u )
                ToriDraw_SceneSetStageRecordBytes(scene, (uint32_t)(vertices * bake->caps.vertex_bytes / records));
        }
    }
    if( bake->replacing && table->window_whole )
        trspk_bake_set_replacing(bake, false);
    /* Quiet (no zone begun, dropped or presented for as long): the spare
     * buffers go, one a step. */
    if( table->free_count > 0u && bake->frame_serial - table->active_frame >= TRSPK_BAKE_POOL_QUIET_FRAMES &&
        (int32_t)(bake->frame_serial - table->free_buffers[0].ready_frame) >= 0 )
    {
        bake->backend.buffer_delete(bake->backend.ctx, table->free_buffers[0].buffer);
        table->buffers_deleted++;
        memmove(&table->free_buffers[0], &table->free_buffers[1],
            (size_t)(table->free_count - 1u) * sizeof(table->free_buffers[0]));
        table->free_count--;
    }
}

void
trspk_bake_frame(
    struct TRSPK_Bake* bake,
    uint64_t render_start_us)
{
    struct TRSPK_WorldBuild* build;
    bool stage_ready;
    assert(bake);
    build = bake->build;
    g_trspk_bake_active = bake;
    g_trspk_bake_stepped = true;
    bake->frame_serial++;
    trspk_bake_prof_rendered(bake, render_start_us);
    if( bake->zones )
        trspk_bake_zone_frame(bake, render_start_us);
    /*
     * The retired build's storage goes FIRST, before a record of the new one
     * is baked. It was dropped at the swap and nothing draws from it; keeping
     * it until nothing was left to bake held two builds -- about 120 MB each
     * -- for the whole bake of the second, and a 2 GB tablet's tab was killed
     * inside that peak (2026-11-16).
     */
    trspk_bake_release_retired(bake);
    stage_ready = trspk_bake_stage_ready(bake);
    /*
     * A lane that does not prebake a stage (caps.stage_prebake false: WebGL2
     * in low memory, WebGL1, GLES2) has nothing to do for it before the swap
     * once every add has arrived, so it says "prepared" then: the swap must
     * not wait for a bake that is never coming (its deadline, then the
     * loading box after it). The new scene is baked after the swap, on the
     * replace path. Chosen over not staging at all on such a lane: the
     * staging BUILD (the job's slices) still runs while the old world is
     * drawn, so the player's blank time is the bake and upload only, where a
     * build in place at the commit would blank the build too.
     */
    if( trspk_world_build_stage_open(build) && !bake->caps.stage_prebake && !bake->stage_prepared_said &&
        ToriDraw_SceneStageBatchSent(trspk_bake_scene(bake)) )
    {
        ToriDraw_SceneStageBatchMarkPrepared(trspk_bake_scene(bake), build->stage.batch_id, false);
        bake->stage_prepared_said = true;
        if( bake->backend.stage_prepared )
            bake->backend.stage_prepared(bake->backend.ctx, build->stage.batch_id);
        trspk_bake_prof_event(bake, "prepared_unbaked", build->stage.record_count, build->stage.unbaked);
    }
    if( trspk_world_build_has_work(build) || bake->wanted_count > 0u )
    {
        struct trspk_bake_budget budget;
        bool late = false;
        memset(&budget, 0, sizeof(budget));
        budget.locked = g_trspk_bake_frame_locked;
        if( budget.locked )
        {
            /* A count of vertices, the in-place one while the drawn build
             * has holes: no clock is read. */
            budget.vertices_left = build->world.drawable && build->world.unbaked > 0u
                                       ? TRSPK_BAKE_LOCKED_INPLACE_VERTICES
                                       : TRSPK_BAKE_LOCKED_VERTICES;
            trspk_bake_prof_budget(0u);
        }
        else
        {
            uint64_t const now_us = bake->backend.now_us(bake->backend.ctx);
            uint64_t const render_us = now_us > render_start_us ? now_us - render_start_us : 0u;
            /* A sent stage is all the swap waits for: on a slow device's
             * frame it gets prep_stage_wait_us, not the floor
             * (trspk_world_build_stage_wait_slice_us). */
            uint64_t const slice_us = stage_ready ? trspk_world_build_stage_wait_slice_us(build, render_us)
                                                  : trspk_world_build_slice_us(build, render_us);
            budget.deadline_us = now_us + slice_us;
            trspk_bake_prof_budget(slice_us);
        }
        if( build->world.drawable )
            late = trspk_bake_wanted(bake, &budget) || trspk_bake_slot(bake, &build->world, &budget, UINT32_MAX);
        if( !late && stage_ready )
        {
            /* Sized once, before its first bake, for every add exactly as placed,
             * so neither buffer grows under the bake. (A stage the heap could
             * not hold was never begun: trspk_bake_stage_fits.) */
            uint64_t const reserve = trspk_world_build_stage_reserve_wanted(build);
            if( reserve > 0u )
                bake->backend.stage_reserve(bake->backend.ctx, reserve);
            (void)trspk_bake_slot(bake, &build->stage, &budget, trspk_bake_stage_room(bake));
        }
    }
    bake->wanted_count = 0u;
    /* The stage's baked span goes up every frame: nothing draws from it.
     * Baked and up whole, the job may swap it in (the swap waits for this,
     * holding no packet, unless it must happen now: app_world_job_swap_now). */
    if( stage_ready )
    {
        struct TRSPK_WorldSlot* stage = &build->stage;
        uint32_t const sent_seq = stage->baked_seq;
        uint64_t bytes = 0u;
        bool complete = false;
        TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_UP_STAGE, 1u, bytes,
            bytes = bake->backend.upload(bake->backend.ctx, TRSPK_BAKE_SIDE_STAGE, &complete));
        (void)bytes;
        if( complete && stage->baked_seq >= sent_seq )
            stage->uploaded_seq = sent_seq;
        /*
         * What went up goes from the CPU whether or not all of it did. The
         * stage's bake is held to the arenas it can have this step
         * (trspk_bake_stage_room), but that is checked before each record, so
         * on a machine that bakes more than an arena a step the last record
         * crosses into the next arena every step, the upload stops there, and
         * is never complete until the bake ends: released only on a complete
         * upload, every baked page of the stage stayed resident -- 44 pages,
         * 146 MB at 52 B on the Mac (M4, WebGL2), which ToriMem's page pool
         * then kept for good (malloc high-water 417-424 -> 537-579 MB; the
         * NUC, whose bake is time-bound under an arena a step, never hit it).
         * Not after a re-bake begun inside the upload (a GPU loss): its pages
         * are the new bake's.
         */
        if( stage->baked_seq >= sent_seq )
            trspk_bake_release_uploaded(bake, stage, complete);
        if( complete && stage->unbaked == 0u )
        {
            ToriDraw_SceneStageBatchMarkPrepared(trspk_bake_scene(bake), stage->batch_id, true);
            if( !bake->stage_prepared_said )
            {
                bake->stage_prepared_said = true;
                if( bake->backend.stage_prepared )
                    bake->backend.stage_prepared(bake->backend.ctx, stage->batch_id);
                trspk_bake_prof_event(bake, "prepared", stage->record_count, 0u);
            }
        }
    }
    (void)trspk_bake_upload_world(bake);
    {
        struct ToriDraw_Scene* const scene = *bake->backend.scene;
        if( scene && bake->pooled && bake->caps.free_after_upload )
        {
            /* The pool against the cap: the builds' arenas and the held ones,
             * and an arena less of room for the stage's last, part-filled
             * one. A spare free to take costs the stage nothing new. */
            uint64_t const arena_bytes = trspk_bake_arena_bytes(bake);
            uint64_t const cap = bake->caps.gpu_world_cap_bytes;
            /* A zoned lane's world is its zones' baked vertices (the free
             * list's buffers are reused, not new room). Counted as FILLED,
             * not as the buffers' size classes: the job adds the next
             * scene's estimate in the same unit (records x the bytes a
             * record filled, ToriDraw_SceneSetStageRecordBytes), and the
             * cap is two scenes of vertices. Counting the classes (a sixth
             * more, up to a third) on one side only refused every dense
             * window's stage -- 87 MB of buffers for Varrock's 74 MB plus
             * its next 71 MB over the 156 MB cap -- and built it in place
             * behind the loading box, which the world build staged. */
            uint64_t zone_bytes = 0u;
            if( bake->zones )
                for( uint32_t z = 0u; z < TRSPK_ZONE_CAP; z++ )
                    if( bake->zones->zones[z].buffer )
                        zone_bytes += (uint64_t)bake->zones->zones[z].used_vertices * bake->caps.vertex_bytes;
            ToriDraw_SceneSetStageGpu(scene,
                (uint64_t)trspk_bake_pool_arenas_held(bake) * arena_bytes + zone_bytes,
                cap > arena_bytes ? cap - arena_bytes : 1u);
        }
        else if( scene )
            ToriDraw_SceneSetStageGpu(
                scene, trspk_bake_gpu_in_use(bake), bake->caps.free_after_upload ? bake->caps.gpu_world_cap_bytes : 0u);
    }
    /* The replace path ends on the frame the build is whole and up: the next
     * frame draws all of it. */
    if( bake->replacing && build->world.drawable && build->world.unbaked == 0u &&
        build->world.uploaded_seq == build->world.baked_seq )
        trspk_bake_set_replacing(bake, false);
    if( build->world.drawable && build->world.unbaked == 0u && !bake->world_whole_said )
    {
        struct ToriDraw_Scene* const scene = *bake->backend.scene;
        bake->world_whole_said = true;
        /* What a record of this build cost its CPU copy: the job's estimate
         * of the next stage (trspk_bake_stage_fits). */
        if( scene && build->world.record_count > 0u )
            ToriDraw_SceneSetStageRecordBytes(
                scene,
                (uint32_t)(build->world.record_vertices * bake->caps.vertex_bytes / build->world.record_count));
        /* Arenas a larger build left past this one's end go back. */
        if( bake->pooled && (build->world.batch || build->world.pages) )
        {
            uint32_t const vertices = build->world.batch
                ? trspk_batch32_vbo(build->world.batch)->vertex_count
                : trspk_batch16_chunk_count(build->world.pages) << TRSPK_PAGE_SHIFT;
            trspk_bake_pool_return_arenas(bake,
                TRSPK_BAKE_SIDE_WORLD,
                (vertices + trspk_bake_arena_vertices(bake) - 1u) / trspk_bake_arena_vertices(bake),
                bake->world_drawn_ever,
                bake->world_drawn_frame);
        }
        if( bake->backend.world_whole )
            bake->backend.world_whole(bake->backend.ctx);
        trspk_bake_prof_event(bake, "baked", build->world.record_count, 0u);
    }
    trspk_bake_pool_step(bake);
    trspk_bake_prof_frame_end(bake);
}

void
trspk_bake_host_frame_begin(bool frame_locked)
{
    g_trspk_bake_frame_locked = frame_locked;
    g_trspk_bake_stepped = false;
}

void
trspk_bake_host_frame_end(bool can_upload)
{
    struct TRSPK_Bake* bake = g_trspk_bake_active;
    if( g_trspk_bake_stepped || !bake || !can_upload )
        return;
    /* A frame that drew nothing (render skip, a held or hidden frame) still
     * bakes: the bake is the frame step's, not the draw's. Its budget starts
     * now: no render was paid for. */
    trspk_bake_frame(bake, g_trspk_bake_frame_locked ? 0u : bake->backend.now_us(bake->backend.ctx));
}

#if TORIRS_BAKE_PROFILING
#include "trspk_bake_profiling.u.c"
#endif
