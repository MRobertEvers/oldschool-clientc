#include "engine/asset_load_task.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct ToriRS_Task*
asset_load_take_child(struct AssetLoadTask* self)
{
    struct ToriRS_Task* child = self->child;
    self->child = NULL;
    return child;
}

static enum ToriRS_TaskStep
Task_AssetLoad_Step(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct AssetLoadTask* self = (struct AssetLoadTask*)base;

    PT_BEGIN(&self->pt);
    PT_TASK_AWAITSELF(asset_load_take_child(self));
    self->ended = 1;
    /* Not here because a read it needed (or an asset it awaited) was not
     * resident and nothing was fetched: passed up as that, never as a
     * failure (ToriRS_Task::not_resident). */
    {
        bool const here = self->resident(self->data, self->key);

        if( !here && self->task.not_resident > 0 )
            Assets_NotResident(self->assets, self->key);
        else
            Assets_Finished(self->assets, self->key, here);
    }
    PT_END(&self->pt);
}

static void
Task_AssetLoad_Free(struct ToriRS_Task* base)
{
    struct AssetLoadTask* self = (struct AssetLoadTask*)base;

    /* Freed mid-read: the entry must not stay "loading" for the rest of the
     * session, which is what a flag left set did. (At shutdown the table is
     * closed and ignores it.) */
    if( !self->ended )
        Assets_Abandoned(self->assets, self->key);
    /* A child it was awaiting inline is freed by task_free (inline_child). */
    if( self->child )
        task_free(self->child);
    ToriMem_Free(ToriMem_Process(), self);
}

static struct ToriRS_TaskVTable Task_AssetLoad_VTable = {
    .step = Task_AssetLoad_Step,
    .free = Task_AssetLoad_Free,
};

struct AssetLoadTask const*
AssetLoadTask_Of(struct ToriRS_Task const* task)
{
    assert(task);
    return task->vtable == &Task_AssetLoad_VTable ? (struct AssetLoadTask const*)task : NULL;
}

struct AssetLoadTask*
AssetLoadTask_New(
    struct Assets* assets,
    struct AssetKey key,
    bool (*resident)(
        void* data,
        struct AssetKey key),
    void* data)
{
    struct AssetLoadTask* task;

    assert(assets);
    assert(resident);
    task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_AssetLoad_VTable;
    snprintf(task->task.name, sizeof(task->task.name), "AssetLoad:%s",
        Assets_Policy((enum AssetKind)key.kind)->name);
    task->assets = assets;
    task->key = key;
    task->resident = resident;
    task->data = data;
    task->args[0] = key.id;
    task->args[1] = key.variant;
    PT_INIT(&task->pt);
    return task;
}

enum AssetStart
AssetLoadTask_Start(
    struct AssetLoadTask* task,
    struct ToriRS_Task* child,
    struct ToriRS_TaskQueue* queue)
{
    assert(task);
    assert(queue);
    /* null-sentinel: no child task: the asset is resident or failed */
    if( !child )
    {
        bool const here = task->resident(task->data, task->key);
        ToriMem_Free(ToriMem_Process(), task);
        return here ? ASSET_START_HERE : ASSET_START_FAILED;
    }
    task->child = child;
    ToriRS_TaskQueue_Add(queue, &task->task);
    return ASSET_START_LOADING;
}

/* ---- needed now ----------------------------------------------------------- */

static void
needed_now_waits(
    struct AssetNeededNow* nn,
    struct ToriRS_Task const* task);

static void
needed_now_add(
    struct AssetNeededNow* nn,
    struct ToriRS_Task const* task)
{
    for( int i = 0; i < nn->count; i++ )
        if( nn->roots[i] == task )
            return;
    assert(nn->count < ASSET_NEEDED_NOW_MAX && "a wait reaches more detached tasks than a chain can");
    nn->roots[nn->count++] = task;
}

/* A table load joined on: its AssetLoadTask on the parallel queue. */
static void
needed_now_key(
    void* ud,
    struct AssetKey key)
{
    struct AssetNeededNow* nn = ud;

    for( struct ToriRS_Task const* t = nn->parallel->head; t; t = t->next )
    {
        struct AssetLoadTask const* load = AssetLoadTask_Of(t);

        if( load && load->key.kind == key.kind && load->key.id == key.id && load->key.variant == key.variant )
            needed_now_waits(nn, t);
    }
}

static void
needed_now_count(
    struct AssetNeededNow* nn,
    int const* count)
{
    struct ToriRS_TaskQueue const* const queues[2] = { nn->parallel, nn->deferred };

    for( int q = 0; q < 2; q++ )
        for( struct ToriRS_Task const* t = queues[q]->head; t; t = t->next )
            if( t->join == count )
            {
                if( q == 1 )
                    needed_now_add(nn, t);
                needed_now_waits(nn, t);
            }
    Assets_ForEachJoinedKey(nn->assets, count, needed_now_key, nn);
}

/* What the queued task `task` is parked on (an inline chain's park rides on
 * the queued task). */
static void
needed_now_waits(
    struct AssetNeededNow* nn,
    struct ToriRS_Task const* task)
{
    /* Its read is out, or what it read is being unpacked: the leaf a reads walk
     * is after. The queue resumes neither, so the walk may hand it on as
     * writable. */
    if( nn->read && task->parked &&
        (task->park.kind == TORIRS_TASK_WAIT_READ || task->park.kind == TORIRS_TASK_WAIT_WORKER) )
        nn->read(nn->read_ud, (struct ToriRS_Task*)task);
    if( !task->parked )
        return;
    if( nn->depth >= ASSET_NEEDED_NOW_DEPTH )
    {
        nn->truncated = 1;
        return;
    }
    nn->depth++;
    if( task->park.on == TORIRS_PARK_COUNT && task->park.count )
        needed_now_count(nn, task->park.count);
    else if( task->park.on == TORIRS_PARK_TRIGGER && task->park.trigger && task->park.trigger->owner &&
             task->park.trigger->owner->kind == TORIRS_OWNER_TASK && task->park.trigger->owner->task )
    {
        struct ToriRS_Task const* owner = task->park.trigger->owner->task;

        while( !owner->queue && owner->inline_parent )
            owner = owner->inline_parent;
        if( owner->queue == nn->deferred )
            needed_now_add(nn, owner);
        needed_now_waits(nn, owner);
    }
    nn->depth--;
}

int
AssetNeededNow_Collect(
    struct AssetNeededNow* nn,
    struct ToriRS_Task const* waiter,
    struct ToriRS_TaskQueue const* parallel,
    struct ToriRS_TaskQueue const* deferred,
    struct Assets const* assets)
{
    assert(nn);
    assert(waiter);
    assert(parallel);
    assert(deferred);
    assert(assets);
    memset(nn, 0, sizeof(*nn));
    nn->parallel = parallel;
    nn->deferred = deferred;
    nn->assets = assets;
    needed_now_waits(nn, waiter);
    return nn->count;
}

int
AssetNeededNow_ForEachRead(
    struct ToriRS_Task const* waiter,
    struct ToriRS_TaskQueue const* parallel,
    struct ToriRS_TaskQueue const* deferred,
    struct Assets const* assets,
    void (*read)(
        void* ud,
        struct ToriRS_Task* task),
    void* ud)
{
    struct AssetNeededNow nn;

    assert(waiter);
    assert(parallel);
    assert(deferred);
    assert(assets);
    assert(read);
    memset(&nn, 0, sizeof(nn));
    nn.parallel = parallel;
    nn.deferred = deferred;
    nn.assets = assets;
    nn.read = read;
    nn.read_ud = ud;
    needed_now_waits(&nn, waiter);
    return nn.truncated;
}

int
AssetNeededNow_Has(
    void* ud,
    struct ToriRS_Task const* task)
{
    struct AssetNeededNow const* nn = ud;

    assert(nn);
    assert(task);
    for( int hops = 0; task && hops < 256; hops++ )
    {
        for( int i = 0; i < nn->count; i++ )
            if( nn->roots[i] == task )
                return 1;
        task = task->join_parent ? task->join_parent : task->inline_parent;
    }
    return 0;
}

/* ---- reaches ------------------------------------------------------------ */

struct NeededReach
{
    struct ToriRS_TaskQueue const* parallel;
    struct ToriRS_TaskQueue const* deferred;
    struct Assets const* assets;
    struct ToriRS_Task const* target;
    struct AssetLoadTask const* target_load;
    int depth;
    int found;
};

static void reach_waits(
    struct NeededReach* r,
    struct ToriRS_Task const* task);

static void
reach_key(
    void* ud,
    struct AssetKey key)
{
    struct NeededReach* r = ud;
    struct AssetLoadTask const* load = r->target_load;

    if( load && load->key.kind == key.kind && load->key.id == key.id && load->key.variant == key.variant )
        r->found = 1;
}

static void
reach_task(
    struct NeededReach* r,
    struct ToriRS_Task const* task)
{
    if( task == r->target )
        r->found = 1;
    else
        reach_waits(r, task);
}

static void
reach_waits(
    struct NeededReach* r,
    struct ToriRS_Task const* task)
{
    if( r->found || !task->parked || r->depth >= ASSET_NEEDED_NOW_DEPTH )
        return;
    r->depth++;
    if( task->park.on == TORIRS_PARK_COUNT && task->park.count )
    {
        struct ToriRS_TaskQueue const* const queues[2] = { r->parallel, r->deferred };

        Assets_ForEachJoinedKey(r->assets, task->park.count, reach_key, r);
        for( int q = 0; q < 2 && !r->found; q++ )
            for( struct ToriRS_Task const* t = queues[q]->head; t && !r->found; t = t->next )
                if( t->join == task->park.count )
                    reach_task(r, t);
    }
    else if( task->park.on == TORIRS_PARK_TRIGGER && task->park.trigger && task->park.trigger->owner &&
             task->park.trigger->owner->kind == TORIRS_OWNER_TASK && task->park.trigger->owner->task )
    {
        struct ToriRS_Task const* owner = task->park.trigger->owner->task;

        while( !owner->queue && owner->inline_parent )
            owner = owner->inline_parent;
        reach_task(r, owner);
    }
    r->depth--;
}

int
AssetNeededNow_Reaches(
    struct ToriRS_Task const* waiter,
    struct ToriRS_Task const* target,
    struct ToriRS_TaskQueue const* parallel,
    struct ToriRS_TaskQueue const* deferred,
    struct Assets const* assets)
{
    struct NeededReach r;

    assert(waiter);
    assert(target);
    assert(parallel);
    assert(deferred);
    assert(assets);
    memset(&r, 0, sizeof(r));
    r.parallel = parallel;
    r.deferred = deferred;
    r.assets = assets;
    r.target = target;
    r.target_load = AssetLoadTask_Of(target);
    reach_task(&r, waiter);
    return r.found;
}
