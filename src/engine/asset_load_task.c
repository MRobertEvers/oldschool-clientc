#include "engine/asset_load_task.h"

#include "engine/cache_provider.h"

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
    struct ToriRS_Pass* pass)
{
    struct AssetLoadTask* self = (struct AssetLoadTask*)base;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self, asset_load_take_child(self));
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
    struct CacheProvider* provider)
{
    assert(task);
    assert(provider);
    /* null-sentinel: no child task: the asset is resident or failed */
    if( !child )
    {
        bool const here = task->resident(task->data, task->key);
        ToriMem_Free(ToriMem_Process(), task);
        return here ? ASSET_START_HERE : ASSET_START_FAILED;
    }
    task->child = child;
    CacheProvider_StartLoad(provider, &task->task);
    return ASSET_START_LOADING;
}

/* ---- waited for ----------------------------------------------------------- */

void
AssetLoadTask_MarkCounted(
    struct Assets const* assets,
    int const* count,
    struct ToriRS_TaskQueue* parallel,
    struct ToriRS_TaskQueue* deferred)
{
    assert(assets);
    assert(count);
    assert(parallel);
    assert(deferred);
    for( struct ToriRS_Task* t = deferred->head; t; t = t->next )
        if( t->join == count )
            ToriRS_Waited_Mark(t);
    for( struct ToriRS_Task* t = parallel->head; t; t = t->next )
    {
        struct AssetLoadTask const* const load = AssetLoadTask_Of(t);

        if( t->join == count || (load && Assets_Counts(assets, load->key, count)) )
            ToriRS_Waited_Mark(t);
    }
}
