#include "trspk_bake.h"
#include "trspk_bake_profiling.h"
#include "../trspk_alloc.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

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
    assert(backend->stage_adds_sent);
    assert(backend->stage_prepared);
    assert(backend->stage_release);
    assert(backend->world_whole);
    memset(bake, 0, sizeof(*bake));
    bake->build = build;
    bake->backend = *backend;
    bake->caps = caps;
    trspk_bake_prof_attach(bake);
}

void
trspk_bake_free(struct TRSPK_Bake* bake)
{
    if( !bake )
        return;
    if( bake->wanted )
        TRSPK_FREE(bake->wanted);
    bake->wanted = NULL;
    bake->wanted_count = 0u;
    bake->wanted_cap = 0u;
}

void
trspk_bake_set_caps(
    struct TRSPK_Bake* bake,
    struct TRSPK_BakeCaps caps)
{
    assert(bake);
    bake->caps = caps;
}

/* The drawn build changed: nothing it asked or sent before is its own. */
static void
trspk_bake_world_reset(struct TRSPK_Bake* bake)
{
    bake->wanted_count = 0u;
    bake->wanted_done = false;
    bake->world_upload_us = 0u;
    bake->world_pending_vertices = 0u;
    bake->world_whole_said = false;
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
        bake->stage_sent_frames = 0u;
        bake->stage_refused = false;
        trspk_bake_prof_event(bake, "stage_begin", 0u, 0u);
        return;
    }
    if( event == TRSPK_BAKE_EV_STAGE_CANCEL )
    {
        /* Everything it took, now: its records were dropped by the caller. */
        bake->stage_sent_frames = 0u;
        bake->build->stage_release_pending = true;
        bake->backend.stage_release(bake->backend.ctx);
        return;
    }
    trspk_bake_world_reset(bake);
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
    if( world->unbaked == 0u && world->uploaded_seq == world->baked_seq )
        return false;
    if( !trspk_world_slot_describes(world, element_id) )
        return false;
    r = trspk_world_record_find(world, element_id, anim_index, pose_id);
    if( r < 0 )
        return false;
    record = &world->records[r];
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
    return false;
}

/* Is the drawn build's upload due now? Only asked while it has records left
 * on a back end that coalesces, and something new was baked. */
static bool
trspk_bake_world_upload_due(
    struct TRSPK_Bake const* bake,
    uint64_t now_us)
{
    uint64_t const since_us = now_us - bake->world_upload_us;
    if( bake->world_pending_vertices * bake->caps.vertex_bytes >= TRSPK_BAKE_UPLOAD_BATCH_BYTES )
        return true;
    if( bake->world_upload_us == 0u )
        return bake->wanted_done;
    if( bake->wanted_done && since_us >= TRSPK_BAKE_UPLOAD_SEEN_US )
        return true;
    return since_us >= TRSPK_BAKE_UPLOAD_IDLE_US;
}

bool
trspk_bake_upload_world(struct TRSPK_Bake* bake)
{
    struct TRSPK_WorldSlot* world;
    uint64_t now_us = 0u;
    uint64_t bytes = 0u;
    bool complete = false;
    assert(bake);
    world = &bake->build->world;
    if( world->drawable && world->unbaked > 0u && bake->caps.drawn_upload_whole )
    {
        /* Nothing new: an empty upload would only restart the clock. */
        if( world->baked_seq == world->uploaded_seq )
            return false;
        now_us = bake->backend.now_us(bake->backend.ctx);
        if( !trspk_bake_world_upload_due(bake, now_us) )
            return false;
    }
    {
        uint32_t const sent_seq = world->baked_seq;
        TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_UP_WORLD, 1u, bytes,
            bytes = bake->backend.upload(bake->backend.ctx, TRSPK_BAKE_SIDE_WORLD, &complete));
        if( complete )
            world->uploaded_seq = sent_seq;
    }
    if( world->unbaked > 0u )
        bake->world_upload_us = now_us ? now_us : bake->backend.now_us(bake->backend.ctx);
    bake->world_pending_vertices = 0u;
    bake->wanted_done = false;
    (void)bytes;
    return true;
}

/* The records this frame's draws asked for, until `deadline_us`; the list is
 * the frame's. True: the deadline came first. A record asked twice, or baked
 * or detached since, is passed over. Every one taken: what is on screen is
 * baked (trspk_bake_world_upload_due). */
static bool
trspk_bake_wanted(
    struct TRSPK_Bake* bake,
    uint64_t deadline_us)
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
        if( bake->backend.now_us(bake->backend.ctx) >= deadline_us )
        {
            late = true;
            break;
        }
        bake->world_pending_vertices += record->vertex_count;
        TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_BAKE, 1u, 0u, bake->backend.bake(bake->backend.ctx, world, r));
    }
    bake->wanted_count = 0u;
    if( count > 0u && !late )
        bake->wanted_done = true;
    return late;
}

/* `slot`'s records in arrival order until `deadline_us`. True: the deadline
 * came first. The clock is read before each record, so the slice overruns by
 * at most the largest model's bake. */
static bool
trspk_bake_slot(
    struct TRSPK_Bake* bake,
    struct TRSPK_WorldSlot* slot,
    uint64_t deadline_us)
{
    bool const drawn = slot == &bake->build->world;
    while( trspk_world_prefill_more(slot) )
    {
        int r;
        if( bake->backend.now_us(bake->backend.ctx) >= deadline_us )
            return true;
        r = trspk_world_prefill_next(slot);
        if( r < 0 )
            continue;
        if( drawn )
            bake->world_pending_vertices += slot->records[r].vertex_count;
        TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_BAKE, 1u, 0u, bake->backend.bake(bake->backend.ctx, slot, r));
    }
    return false;
}

/* The drawn build and a stage of `stage_vertices` fit caps.stage_byte_limit:
 * each vertex once in its CPU copy and once in its GPU buffer. */
static bool
trspk_bake_stage_fits(
    struct TRSPK_Bake const* bake,
    uint64_t stage_vertices)
{
    uint64_t const world_vertices = bake->build->world.record_vertices + bake->build->world.record_vertices / 8u;
    if( bake->caps.stage_byte_limit == 0u )
        return true;
    return (world_vertices + stage_vertices) * bake->caps.vertex_bytes * 2u <= bake->caps.stage_byte_limit;
}

/* The stage may be baked: it is open, the renderer can hold it, and every add
 * of it has been here a frame (the frame the scene says "sent", its last adds
 * may still be on their way to the renderer). */
static bool
trspk_bake_stage_ready(struct TRSPK_Bake* bake)
{
    if( !trspk_world_build_stage_open(bake->build) || !bake->caps.stage_prebake || bake->stage_refused )
        return false;
    if( !bake->backend.stage_adds_sent(bake->backend.ctx) )
    {
        bake->stage_sent_frames = 0u;
        return false;
    }
    return bake->stage_sent_frames++ > 0u;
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
    trspk_bake_prof_rendered(bake, render_start_us);
    /*
     * The retired build's storage goes FIRST, before a record of the new one
     * is baked. It was dropped at the swap and nothing draws from it; keeping
     * it until nothing was left to bake held two builds -- about 120 MB each
     * -- for the whole bake of the second, and a 2 GB tablet's tab was killed
     * inside that peak (2026-11-16).
     */
    if( build->stage_release_pending )
        bake->backend.stage_release(bake->backend.ctx);
    stage_ready = trspk_bake_stage_ready(bake);
    if( trspk_world_build_has_work(build) || bake->wanted_count > 0u )
    {
        uint64_t const now_us = bake->backend.now_us(bake->backend.ctx);
        uint64_t const slice_us =
            trspk_world_build_slice_us(build, now_us > render_start_us ? now_us - render_start_us : 0u);
        uint64_t const deadline_us = now_us + slice_us;
        bool late = false;
        trspk_bake_prof_budget(slice_us);
        if( build->world.drawable )
            late = trspk_bake_wanted(bake, deadline_us) || trspk_bake_slot(bake, &build->world, deadline_us);
        if( !late && stage_ready )
        {
            /* Sized once, before its first bake, for every add plus an eighth,
             * so neither buffer grows under the bake -- unless the two builds
             * would not fit: then it is not prebaked at all, and bakes after
             * the swap as an in-place build does. */
            uint64_t const reserve = trspk_world_build_stage_reserve_wanted(build);
            if( reserve > 0u && !trspk_bake_stage_fits(bake, reserve) )
            {
                bake->stage_refused = true;
                trspk_bake_prof_event(bake, "stage_refused", build->stage.record_count, build->stage.unbaked);
            }
            if( reserve > 0u && !bake->stage_refused )
                bake->backend.stage_reserve(bake->backend.ctx, reserve);
            if( !bake->stage_refused )
                (void)trspk_bake_slot(bake, &build->stage, deadline_us);
        }
    }
    bake->wanted_count = 0u;
    /* The stage's baked span goes up every frame: nothing draws from it.
     * Baked and up whole, the job may swap it in (it waits for this,
     * app_world_job.c, up to its deadline). */
    if( stage_ready )
    {
        struct TRSPK_WorldSlot* stage = &build->stage;
        uint32_t const sent_seq = stage->baked_seq;
        uint64_t bytes = 0u;
        bool complete = false;
        TRSPK_BAKE_PROF(TRSPK_BAKE_PROF_UP_STAGE, 1u, bytes,
            bytes = bake->backend.upload(bake->backend.ctx, TRSPK_BAKE_SIDE_STAGE, &complete));
        (void)bytes;
        if( complete )
            stage->uploaded_seq = sent_seq;
        if( complete && stage->unbaked == 0u )
        {
            bake->backend.stage_prepared(bake->backend.ctx, stage->batch_id);
            trspk_bake_prof_event(bake, "prepared", stage->record_count, 0u);
        }
    }
    (void)trspk_bake_upload_world(bake);
    if( build->world.drawable && build->world.unbaked == 0u && !bake->world_whole_said )
    {
        bake->world_whole_said = true;
        bake->backend.world_whole(bake->backend.ctx);
        trspk_bake_prof_event(bake, "baked", build->world.record_count, 0u);
    }
    trspk_bake_prof_frame_end(bake);
}

#if TORIRS_BAKE_PROFILING
#include "trspk_bake_profiling.u.c"
#endif
