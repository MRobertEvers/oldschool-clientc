/*
 * The loc tasks both clients run (game/rs_loc_tasks.h): a loc change and a
 * loc merge, each the one shape of a continuation (game/rs_continuation.h)
 * -- it carries its own data, its step reads top to bottom, await,
 * cancelled?, still wanted?, apply, with no `switch` in it, and its free
 * makes the one release call.
 *
 * App-free: the client is reached only through struct RS_LocHost.
 */

#include "game/rs_loc_tasks.h"

#include "engine/torirs_types.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "varp/varp_manager.h"
#include "world/world.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

static void
host_changed(struct RS_LocHost const* host)
{
    if( host->ops->changed )
        host->ops->changed(host->ctx);
}


/* ---- keys ----------------------------------------------------------------- */

struct RS_PendingKey
RS_LocTasks_Key(
    struct RS_LocHost const* host,
    int view,
    int scene_x,
    int scene_z,
    int level,
    int shape)
{
    assert(host);
    return RS_PendingKey_View(
        view, scene_x, scene_z, level, World_LocShapeToLayer(shape),
        host->ops->view_gen(host->ctx, view));
}

int
RS_LocTasks_CancelKey(
    struct RS_LocHost const* host,
    struct RS_PendingKey key)
{
    int n;

    assert(host);
    n = RS_Pending_CancelKey(host->pending, RS_CONTINUATION_LOC_CHANGE, key) +
        RS_Pending_CancelKey(host->pending, RS_CONTINUATION_LOC_MERGE, key);
    if( n > 0 )
        host_changed(host);
    return n;
}

void
RS_LocChange_Fill(
    struct RS_LocChange* c,
    int scene_x,
    int scene_z,
    int level,
    int loc_id,
    int shape,
    int angle,
    int op_flags,
    const char ops[5][32])
{
    assert(c);
    assert(ops);
    memset(c, 0, sizeof(*c));
    c->x = scene_x;
    c->z = scene_z;
    c->level = level;
    c->loc_id = loc_id;
    c->shape = shape;
    c->angle = angle;
    c->op_flags = op_flags;
    memcpy(c->ops, ops, sizeof(c->ops));
}

/* ---- TASK_LOCCHANGE ------------------------------------------------------- */

static enum ToriRS_TaskStep
LocChangeContinuation_Step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass);
static void
LocChangeContinuation_Free(struct ToriRS_Task* task);

static struct RS_ContinuationDef const k_LocChangeContinuation = {
    .name = "LocChangeContinuation",
    .vtable = { .step = LocChangeContinuation_Step, .free = LocChangeContinuation_Free },
};

/* One link of the chain: the record `self->resolved_id` is here (or failed).
 * Note what the change's own record says, and step to the child the varps
 * pick. Returns false when the chain ends here. Not a protothread. */
static bool
loc_change_resolve_step(struct LocChangeContinuation* self)
{
    struct RS_LocHost const* host = &self->host;
    struct ToriRS_Location* cfg = host->ops->location(host->ctx, self->resolved_id);
    int next;

    if( !cfg )
    {
        self->resolved_id = -1;
        return false;
    }
    if( self->resolve_depth == 0 )
    {
        self->base_seq = cfg->seq_id;
        /* The record the change NAMES, not its transform child: the deob
         * reads class393.field4940 off the pending spawn's own id
         * (method6184(class69.field663)). */
        self->defers_anim = cfg->defer_anim_change;
    }
    if( cfg->transform_count <= 0 || !cfg->transforms )
        return false;
    next = VarPManager_ResolveTransform(
        host->ops->varps(host->ctx), cfg->transforms, cfg->transform_count,
        cfg->transform_varbit, cfg->transform_varp);
    if( next == self->resolved_id )
        return false;
    self->resolved_id = next;
    return true;
}

/* Every model the resolved child names and its sequence, counted on the
 * header's join TOGETHER: independent reads with one consumer, which awaited
 * one after another were a round trip each (an open-door variant is commonly
 * absent from the map build's preload). Not a protothread. */
static void
loc_change_want_models(struct LocChangeContinuation* self)
{
    struct RS_LocHost const* host = &self->host;
    struct Assets* assets = host->assets;
    struct ToriRS_Location* cfg =
        self->resolved_id >= 0 ? host->ops->location(host->ctx, self->resolved_id) : NULL;
    int entries = 0;

    assert(self->cont.join == 0);
    if( cfg && cfg->models && cfg->lengths )
        entries = cfg->shapes ? cfg->shapes_and_model_count : 1;
    for( int i = 0; i < entries; i++ )
        for( int j = 0; j < cfg->lengths[i]; j++ )
            if( cfg->models[i][j] >= 0 )
                (void)Assets_Await(
                    assets, AssetKey_Make(ASSET_KIND_MODEL, cfg->models[i][j], 0),
                    &self->cont.join);
    /* The low-detail table too: the host does not know the low-memory rule
     * the build will draw it under (ToriRS_LowMem::loc_low_detail_models). */
    if( cfg && cfg->low_detail.count > 0 )
        for( int i = 0; i < cfg->low_detail.count; i++ )
            for( int j = 0; j < cfg->low_detail.lengths[i]; j++ )
                if( cfg->low_detail.models[i][j] >= 0 )
                    (void)Assets_Await(
                        assets,
                        AssetKey_Make(ASSET_KIND_MODEL, cfg->low_detail.models[i][j], 0),
                        &self->cont.join);
    self->seq_id = cfg && cfg->seq_id >= 0 ? cfg->seq_id : self->base_seq;
    if( self->seq_id >= 0 )
        (void)Assets_Await(
            assets, AssetKey_Make(ASSET_KIND_SEQUENCE, self->seq_id, 0), &self->cont.join);
}

static enum ToriRS_TaskStep
LocChangeContinuation_Step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct LocChangeContinuation* self = RS_CONTINUATION_OF(struct LocChangeContinuation, task);
    struct RS_Continuation* const row = &self->cont;
    struct RS_LocHost const* host = &self->host;
    struct World* world;
    int carried_seq = -1;
    int carried;

    PT_BEGIN(&self->cont.pt);

    /* 1. Wait for what it places: the config chain, one record at a time
     * (each reveals the next), then the child's models and sequence. A
     * delete places nothing and waits for nothing. */
    if( self->change.loc_id >= 0 )
    {
        self->resolved_id = self->change.loc_id;
        self->base_seq = -1;
        for( self->resolve_depth = 0;
             self->resolved_id >= 0 && self->resolve_depth < RS_LOC_RESOLVE_DEPTH;
             self->resolve_depth++ )
        {
            TASK_AWAIT_ASSET(
                row, host->assets, AssetKey_Make(ASSET_KIND_CONFIG, self->resolved_id, ASSET_CONFIG_LOC));
            if( RS_Continuation_Cancelled(&self->cont) )
                PT_EXIT(&self->cont.pt);
            if( !loc_change_resolve_step(self) )
                break;
        }
        loc_change_want_models(self);
        TASK_AWAIT_ASSETS(row, row->join);
    }

    /* A delete has waited for nothing yet. */
    TASK_AWAIT_LANDING(row);

    /* 2. Replaced by a newer change for this key, or its scope went. */
    if( RS_Continuation_Cancelled(&self->cont) )
        PT_EXIT(&self->cont.pt);

    /* 3. Still wanted? Its scene mid-rebuild is not an answer yet: the
     * rebuild of its view is waited out, by name, and its finish carries
     * the change over (or drops it) by cancelling it. */
    if( host->ops->built_trigger )
        TASK_AWAIT_REBUILD(
            row,
            host->ops->built_trigger(host->ctx, self->cont.view),
            !host->ops->scene_building(host->ctx, &self->cont));
    if( RS_Continuation_Cancelled(&self->cont) )
        PT_EXIT(&self->cont.pt);
    /* The models again, after the rebuild: a build lets the source models it
     * alone read go when it ends (CacheProvider_DropBuildOnlyModels), and
     * one of them may be this child's. Resident ones answer at once. */
    if( self->change.loc_id >= 0 )
    {
        loc_change_want_models(self);
        TASK_AWAIT_ASSETS(row, row->join);
        if( RS_Continuation_Cancelled(&self->cont) )
            PT_EXIT(&self->cont.pt);
    }
    world = host->ops->world(host->ctx, &self->cont, "loc change");
    if( !world )
        PT_EXIT(&self->cont.pt);
    /* A loc whose own record the cache could not serve cannot be placed (the
     * builder resolves it from that record): the reference's gate would hold
     * it forever; it is dropped, said. */
    if( self->change.loc_id >= 0 && !host->ops->location(host->ctx, self->change.loc_id) )
    {
        TORIRS_LOG(
            "loc change: loc %d at %d,%d,l%d dropped, its config could not be loaded\n",
            self->change.loc_id, self->change.x, self->change.z, self->change.level);
        PT_EXIT(&self->cont.pt);
    }

    /* 4. Apply. */
    carried = self->change.loc_id >= 0 && RS_LocChange_Carried(self, &carried_seq);
    host->ops->place(host->ctx, self->cont.view, world, &self->change, -1, carried, carried_seq);
    RS_Continuation_ProfApplied(&self->cont, host->ops->cycle(host->ctx));
    if( host->ops->applied )
        host->ops->applied(host->ctx, self, carried, carried_seq);

    PT_END(&self->cont.pt);
}

static void
LocChangeContinuation_Free(struct ToriRS_Task* task)
{
    struct LocChangeContinuation* self = RS_CONTINUATION_OF(struct LocChangeContinuation, task);
    struct RS_LocHost const host = self->host;

    host.ops->release(host.ctx, &self->cont);
    ToriMem_Free(ToriMem_Process(), self);
    host_changed(&host);
}

struct LocChangeContinuation*
RS_LocChangeContinuation(
    struct RS_LocHost const* host,
    int view,
    struct RS_LocChange const* c,
    struct RS_LocCarry const* carry,
    unsigned tick,
    int drive_row)
{
    struct LocChangeContinuation* task;
    struct World const* world;
    struct RS_PendingKey key;

    assert(host);
    assert(host->ops);
    assert(c);
    world = host->ops->view_world(host->ctx, view);
    key = RS_LocTasks_Key(host, view, c->x, c->z, c->level, c->shape);
    (void)RS_LocTasks_CancelKey(host, key);
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->host = *host;
    task->change = *c;
    task->abs_x = (world ? world->_base_tile_x : 0) + c->x;
    task->abs_z = (world ? world->_base_tile_z : 0) + c->z;
    task->tick = tick;
    task->drive_row = drive_row;
    task->resolved_id = -1;
    task->base_seq = -1;
    task->seq_id = -1;
    if( carry )
        task->carry = *carry;
    host->ops->start(host->ctx, &task->cont, &k_LocChangeContinuation, RS_CONTINUATION_LOC_CHANGE, key, view);
    host_changed(host);
    return task;
}

static struct LocChangeContinuation*
loc_change_of(struct RS_Continuation* cont)
{
    struct LocChangeContinuation* task;

    /* null-sentinel: a pending miss is no task */
    if( !cont )
        return NULL;
    task = RS_CONTINUATION_OF(struct LocChangeContinuation, cont);
    assert(cont->def == &k_LocChangeContinuation);
    return task;
}

struct LocChangeContinuation*
RS_LocChange_Pending(
    struct RS_LocHost const* host,
    int view,
    int scene_x,
    int scene_z,
    int level,
    int layer)
{
    assert(host);
    return loc_change_of(RS_Pending_Find(
        host->pending,
        RS_CONTINUATION_LOC_CHANGE,
        RS_PendingKey_View(
            view, scene_x, scene_z, level, layer, host->ops->view_gen(host->ctx, view))));
}

bool
RS_LocMerge_Pending(
    struct RS_LocHost const* host,
    int view,
    int scene_x,
    int scene_z,
    int level,
    int layer)
{
    assert(host);
    return RS_Pending_Find(
               host->pending,
               RS_CONTINUATION_LOC_MERGE,
               RS_PendingKey_View(
                   view, scene_x, scene_z, level, layer,
                   host->ops->view_gen(host->ctx, view))) != NULL;
}

int
RS_LocChange_OfView(
    struct RS_LocHost const* host,
    int view,
    struct LocChangeContinuation** out,
    int cap)
{
    int n = 0;

    assert(host);
    for( struct RS_Continuation* row = RS_Pending_Next(host->pending, NULL); row;
         row = RS_Pending_Next(host->pending, row) )
    {
        if( row->kind != RS_CONTINUATION_LOC_CHANGE || row->view != view )
            continue;
        if( n < cap )
            out[n] = loc_change_of(row);
        n++;
    }
    return n;
}

void
RS_LocChange_Carry(
    struct LocChangeContinuation* pending,
    int seq_id,
    int stood)
{
    assert(pending);
    /* Deob, the LOC_ANIM decode: a pending spawn whose loctype defers takes
     * every sequence (class69.field666 = seq after method1508); one that does
     * not takes it only when method1508 found nothing to attach it to. */
    pending->carry.any_seq = seq_id;
    pending->carry.any_set = 1;
    if( !stood )
    {
        pending->carry.unfound_seq = seq_id;
        pending->carry.unfound_set = 1;
    }
}

void
RS_LocChange_Take(
    struct LocChangeContinuation* landed,
    int seq_id)
{
    assert(landed);
    assert(landed->change.loc_id >= 0);
    landed->carry.take_seq = seq_id;
    landed->carry.take_set = 1;
}

int
RS_LocChange_Carried(
    struct LocChangeContinuation const* task,
    int* out_seq_id)
{
    assert(task);
    assert(out_seq_id);
    if( task->carry.take_set )
    {
        *out_seq_id = task->carry.take_seq;
        return 1;
    }
    if( task->defers_anim ? !task->carry.any_set : !task->carry.unfound_set )
        return 0;
    *out_seq_id = task->defers_anim ? task->carry.any_seq : task->carry.unfound_seq;
    return 1;
}

/* ---- TASK_LOCMERGE -------------------------------------------------------- */

struct LocMergeContinuation
{
    struct RS_Continuation cont;
    struct RS_LocHost host;
    /* The tile and layer it hides (scene tile of its view, cache level). */
    int x;
    int z;
    int level;
    int shape;
    /* Client cycles the hide and the restore are due. */
    uint32_t hide_at;
    uint32_t restore_at;
};

static enum ToriRS_TaskStep
LocMergeContinuation_Step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass);
static void
LocMergeContinuation_Free(struct ToriRS_Task* task);

static struct RS_ContinuationDef const k_LocMergeContinuation = {
    .name = "LocMergeContinuation",
    .vtable = { .step = LocMergeContinuation_Step, .free = LocMergeContinuation_Free },
};

/* The record for the merge's key after its hide: what the key's FIRST change
 * replaced, which the deob's countdown puts back. Not a protothread. */
static bool
loc_merge_restore_of(
    struct World const* world,
    struct LocMergeContinuation const* self,
    struct RS_LocChange* out)
{
    static const char none[5][32] = { { 0 }, { 0 }, { 0 }, { 0 }, { 0 } };
    int const layer = World_LocShapeToLayer(self->shape);

    for( int i = 0; i < world->loc_change_count; i++ )
    {
        struct World_LocChange const* rec = &world->loc_changes[i];

        if( rec->level != self->level || rec->layer != layer || rec->x != self->x ||
            rec->z != self->z )
            continue;
        RS_LocChange_Fill(
            out, self->x, self->z, self->level, rec->old_type,
            rec->old_shape >= 0 ? rec->old_shape : self->shape, rec->old_angle, 0x1f, none);
        return true;
    }
    return false;
}

static enum ToriRS_TaskStep
LocMergeContinuation_Step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    static const char none[5][32] = { { 0 }, { 0 }, { 0 }, { 0 }, { 0 } };
    struct LocMergeContinuation* self = RS_CONTINUATION_OF(struct LocMergeContinuation, task);
    struct RS_Continuation* const row = &self->cont;
    struct RS_LocHost const* host = &self->host;
    struct World* world;
    struct RS_LocChange c;

    PT_BEGIN(&self->cont.pt);

    /* 1. Wait for the hide's time (Client-TS locChangeCreate's t1+1). */
    TASK_AWAIT_CYCLE(row, host->clock, self->hide_at);
    if( RS_Continuation_Cancelled(&self->cont) )
        PT_EXIT(&self->cont.pt);
    world = host->ops->world(host->ctx, &self->cont, "loc merge");
    if( !world )
        PT_EXIT(&self->cont.pt);
    /* The hide: a delete, which loads nothing. Its record is a merge's. */
    RS_LocChange_Fill(&c, self->x, self->z, self->level, -1, self->shape, 0, 0x1f, none);
    host->ops->place(
        host->ctx, self->cont.view, world, &c,
        (int)(self->restore_at - host->ops->cycle(host->ctx)), 0, -1);
    RS_Continuation_ProfApplied(&self->cont, host->ops->cycle(host->ctx));

    /* 2. Wait for the restore's time (t2+1). */
    TASK_AWAIT_CYCLE(row, host->clock, self->restore_at);
    if( RS_Continuation_Cancelled(&self->cont) )
        PT_EXIT(&self->cont.pt);
    world = host->ops->world(host->ctx, &self->cont, "loc merge");
    if( !world )
        PT_EXIT(&self->cont.pt);
    /* The restore is a change like any other: it waits for the old loc's
     * models, and replaces this task as its key's pending entry. */
    if( loc_merge_restore_of(world, self, &c) )
        (void)RS_LocChangeContinuation(host, self->cont.view, &c, NULL, host->ops->tick(host->ctx), 0);

    PT_END(&self->cont.pt);
}

static void
LocMergeContinuation_Free(struct ToriRS_Task* task)
{
    struct LocMergeContinuation* self = RS_CONTINUATION_OF(struct LocMergeContinuation, task);
    struct RS_LocHost const host = self->host;

    host.ops->release(host.ctx, &self->cont);
    ToriMem_Free(ToriMem_Process(), self);
    host_changed(&host);
}

void
RS_LocMergeContinuation(
    struct RS_LocHost const* host,
    int view,
    int scene_x,
    int scene_z,
    int level,
    int shape,
    int start_cycle,
    int end_cycle)
{
    struct LocMergeContinuation* task;
    struct RS_PendingKey key;
    uint32_t now;

    assert(host);
    assert(host->ops);
    now = host->ops->cycle(host->ctx);
    key = RS_LocTasks_Key(host, view, scene_x, scene_z, level, shape);
    (void)RS_LocTasks_CancelKey(host, key);
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->host = *host;
    task->x = scene_x;
    task->z = scene_z;
    task->level = level;
    task->shape = shape;
    task->hide_at = now + (uint32_t)start_cycle + 1u;
    task->restore_at = now + (uint32_t)end_cycle + 1u;
    host->ops->start(host->ctx, &task->cont, &k_LocMergeContinuation, RS_CONTINUATION_LOC_MERGE, key, view);
    host_changed(host);
}

/* ---- cancels ------------------------------------------------------------- */

int
RS_LocTasks_CancelZone(
    struct RS_LocHost const* host,
    int view,
    int base_x,
    int base_z,
    int zone_level)
{
    uint32_t gen;
    int cancelled = 0;

    assert(host);
    gen = host->ops->view_gen(host->ctx, view);
    /* By what is pending and not by the zone's 256 keys: a zone packet comes for some
     * sixty zones at a time, and few of them have anything pending. */
    for( struct RS_Continuation* t = RS_Pending_Next(host->pending, NULL); t;
         t = RS_Pending_Next(host->pending, t) )
    {
        if( t->kind != RS_CONTINUATION_LOC_CHANGE && t->kind != RS_CONTINUATION_LOC_MERGE )
            continue;
        if( t->key.id != view || t->key.gen != gen )
            continue;
        if( t->key.x < base_x || t->key.x >= base_x + 8 || t->key.z < base_z || t->key.z >= base_z + 8 )
            continue;
        /* The level a loc packet means on this tile (zone_loc_tile_at's
         * bridge climb), which is what the key was made with. */
        if( t->key.level !=
            (uint8_t)host->ops->cache_level(host->ctx, view, t->key.x, t->key.z, zone_level) )
            continue;
        cancelled += RS_Pending_CancelKey(host->pending, t->kind, t->key);
    }
    if( cancelled > 0 )
        host_changed(host);
    return cancelled;
}

int
RS_LocZone_ResetRecords(
    struct World* world,
    int base_x,
    int base_z,
    int const levels[8][8],
    bool built,
    struct RS_LocChange out[RS_LOC_ZONE_KEYS])
{
    static const char none[5][32] = { { 0 }, { 0 }, { 0 }, { 0 }, { 0 } };
    int count;
    int write = 0;
    int restores = 0;

    assert(world);
    assert(levels);
    assert(out);
    count = world->loc_change_count;
    for( int i = 0; i < count; i++ )
    {
        struct World_LocChange* rec = &world->loc_changes[i];
        int const dx = rec->x - base_x;
        int const dz = rec->z - base_z;
        int in_zone = dx >= 0 && dx < 8 && dz >= 0 && dz < 8 && rec->level == levels[dx][dz];
        int shape;

        if( in_zone && !built )
            continue; /* dropped: the rebuild is the map's */
        if( in_zone )
        {
            shape = rec->old_shape >= 0 ? rec->old_shape : rec->new_shape;
            if( !(rec->old_type < 0 && rec->new_type < 0) &&
                !(rec->old_type == rec->new_type && rec->old_angle == rec->new_angle &&
                  shape == rec->new_shape) )
            {
                assert(restores < RS_LOC_ZONE_KEYS);
                RS_LocChange_Fill(
                    &out[restores++], rec->x, rec->z, rec->level, rec->old_type, shape,
                    rec->old_angle, 0x1f, none);
            }
            rec->old_shape = shape;
            rec->new_type = rec->old_type;
            rec->new_angle = rec->old_angle;
            rec->new_shape = shape;
            rec->start_time = -1;
            rec->end_time = -1;
        }
        if( write != i )
            world->loc_changes[write] = world->loc_changes[i];
        write++;
    }
    world->loc_change_count = write;
    return restores;
}

int
RS_LocTasks_ZoneReset(
    struct RS_LocHost const* host,
    int view,
    int base_x,
    int base_z,
    int zone_level,
    unsigned tick)
{
    /* Made per reset (a zone packet), not a ~48 KB static. */
    struct RS_LocChange* restores;
    int levels[8][8];
    struct World* world;
    bool built;
    int count;

    assert(host);
    world = host->ops->view_world(host->ctx, view);
    assert(world);
    built = !host->ops->built_trigger || world->load_complete;
    for( int dx = 0; dx < 8; dx++ )
        for( int dz = 0; dz < 8; dz++ )
            levels[dx][dz] =
                host->ops->cache_level(host->ctx, view, base_x + dx, base_z + dz, zone_level);
    /* A change still pending in the zone never reached the scene or the
     * records: cancelled, so it cannot land after the reset and the state
     * behind it. */
    if( built )
        (void)RS_LocTasks_CancelZone(host, view, base_x, base_z, zone_level);
    restores = ToriMem_Alloc(ToriMem_Scene(), RS_LOC_ZONE_KEYS * sizeof(*restores));
    assert(restores);
    count = RS_LocZone_ResetRecords(world, base_x, base_z, levels, built, restores);
    for( int i = 0; i < count; i++ )
        (void)RS_LocChangeContinuation(host, view, &restores[i], NULL, tick, 1);
    ToriMem_Free(ToriMem_Scene(), restores);
    return count;
}

void
RS_LocTasks_CancelAll(struct RS_LocHost const* host)
{
    assert(host);
    if( RS_Pending_Cancel(host->pending, RS_PendingScope_Kind(RS_CONTINUATION_LOC_CHANGE)) +
            RS_Pending_Cancel(host->pending, RS_PendingScope_Kind(RS_CONTINUATION_LOC_MERGE)) >
        0 )
        host_changed(host);
}
