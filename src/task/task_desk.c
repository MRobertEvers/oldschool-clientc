#include "task/task_desk.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct TaskOnDesk
{
    int id;
    int kind;
    int urgent;
    uint64_t share;
    struct TaskWaiter* first;
    struct TaskWaiter* last;
};

/* Who a task's parts go to. */
struct TaskWaiter
{
    struct TaskOnDesk* task;
    struct TaskWaiter* prev;
    struct TaskWaiter* next;
    struct TaskAwait* await;
    int slot;
};

void
TaskDesk_Init(
    struct TaskDesk* desk,
    int owner)
{
    assert(desk);
    memset(desk, 0, sizeof(*desk));
    desk->owner = owner;
    desk->next_id = 1;
}

/* ---- waiters ------------------------------------------------------------ */

static uint64_t
share_id(
    int kind,
    uint64_t share)
{
    assert(share != 0u);
    assert(share < (uint64_t)1 << 56);
    return (uint64_t)(unsigned)kind << 56 | share;
}

static struct TaskWaiter*
waiter_add(struct TaskOnDesk* task)
{
    struct TaskWaiter* waiter = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*waiter));

    assert(waiter);
    waiter->task = task;
    waiter->prev = task->last;
    if( task->last )
        task->last->next = waiter;
    else
        task->first = waiter;
    task->last = waiter;
    return waiter;
}

static void
waiter_free(struct TaskWaiter* waiter)
{
    struct TaskOnDesk* const task = waiter->task;

    if( waiter->prev )
        waiter->prev->next = waiter->next;
    else
        task->first = waiter->next;
    if( waiter->next )
        waiter->next->prev = waiter->prev;
    else
        task->last = waiter->prev;
    ToriMem_Free(ToriMem_Assets(), waiter);
}

static void
task_free(
    struct TaskDesk* desk,
    struct TaskOnDesk* task)
{
    assert(!task->first);
    TaskIdMap_Remove(&desk->tasks, (uint64_t)(unsigned)task->id);
    if( task->share != 0u )
        TaskIdMap_Remove(&desk->shared, share_id(task->kind, task->share));
    ToriMem_Free(ToriMem_Assets(), task);
}

static void
wake(
    struct TaskDesk* desk,
    struct TaskAwait* await)
{
    if( await->woken )
        return;
    await->woken = 1;
    await->next_woken = desk->first_woken;
    desk->first_woken = await;
}

/* `waiter` no longer wants its result. */
static void
waiter_let_go(
    struct TaskDesk* desk,
    struct TaskWaiter* waiter)
{
    struct TaskOnDesk* const task = waiter->task;

    waiter_free(waiter);
    if( task->first )
        return;
    TaskPort_Put(&desk->out, (struct TaskMsg){ .type = TASK_MSG_CANCEL, .owner = desk->owner, .id = task->id });
    task_free(desk, task);
}

/* ---- starting ----------------------------------------------------------- */

static struct TaskOnDesk*
start(
    struct TaskDesk* desk,
    int kind,
    uint64_t share,
    struct TaskParcel* in,
    int urgent)
{
    struct TaskOnDesk* task = share != 0u ? TaskIdMap_Get(&desk->shared, share_id(kind, share)) : NULL;

    if( task )
    {
        /* The same work is under way: this one joins it. */
        TaskParcel_Free(in);
        if( urgent )
            TaskDesk_Urgent(desk, task->id);
        return task;
    }
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->id = desk->next_id++;
    task->kind = kind;
    task->share = share;
    task->urgent = urgent;
    TaskIdMap_Put(&desk->tasks, (uint64_t)(unsigned)task->id, task);
    if( share != 0u )
        TaskIdMap_Put(&desk->shared, share_id(kind, share), task);
    TaskPort_Put(
        &desk->out,
        (struct TaskMsg){ .type = TASK_MSG_RUN,
                          .owner = desk->owner,
                          .id = task->id,
                          .kind = kind,
                          .urgent = urgent,
                          .parcel = in });
    return task;
}

int
TaskDesk_Await(
    struct TaskDesk* desk,
    int kind,
    uint64_t share,
    struct TaskParcel* in,
    int urgent,
    struct TaskAwait* await)
{
    struct TaskWaiter* waiter;
    int slot;

    assert(desk);
    assert(in);
    assert(await);
    assert(await->count < TASK_AWAIT_MAX);
    waiter = waiter_add(start(desk, kind, share, in, urgent ? 1 : 0));
    slot = await->count++;
    waiter->await = await;
    waiter->slot = slot;
    await->slots[slot].id = waiter->task->id;
    await->slots[slot].status = TASK_OK;
    await->slots[slot].waiter = waiter;
    await->waiting++;
    return slot;
}

int
TaskDesk_Find(
    struct TaskDesk const* desk,
    int kind,
    uint64_t share)
{
    struct TaskOnDesk const* task;

    assert(desk);
    task = TaskIdMap_Get(&desk->shared, share_id(kind, share));
    return task ? task->id : 0;
}

void
TaskDesk_Urgent(
    struct TaskDesk* desk,
    int id)
{
    struct TaskOnDesk* task;

    assert(desk);
    task = TaskIdMap_Get(&desk->tasks, (uint64_t)(unsigned)id);
    assert(task);
    /* Said once a task. */
    if( task->urgent )
        return;
    task->urgent = 1;
    TaskPort_Put(&desk->out, (struct TaskMsg){ .type = TASK_MSG_URGENT, .owner = desk->owner, .id = id });
}

/* ---- letting go --------------------------------------------------------- */

void
TaskDesk_LetGo(
    struct TaskDesk* desk,
    struct TaskAwait* await)
{
    assert(desk);
    assert(await);
    for( int i = 0; i < await->count; i++ )
    {
        if( await->slots[i].waiter )
            waiter_let_go(desk, await->slots[i].waiter);
        TaskPort_Clear(&await->slots[i].parts);
    }
    for( struct TaskAwait** at = &desk->first_woken; await->woken; at = &(*at)->next_woken )
        if( *at == await )
        {
            *at = await->next_woken;
            await->woken = 0;
            break;
        }
    memset(await, 0, sizeof(*await));
}

/* ---- results ------------------------------------------------------------ */

static void
take(
    struct TaskDesk* desk,
    struct TaskWaiter* waiter,
    struct TaskMsg part)
{
    struct TaskAwait* const await = waiter->await;

    if( part.parcel )
        TaskPort_Put(&await->slots[waiter->slot].parts, part);
    if( part.last )
    {
        await->slots[waiter->slot].status = (enum TaskStatus)part.status;
        await->slots[waiter->slot].waiter = NULL;
        await->waiting--;
        waiter_free(waiter);
    }
    wake(desk, await);
}

void
TaskDesk_Take(
    struct TaskDesk* desk,
    struct TaskMsg part)
{
    struct TaskOnDesk* task;
    struct TaskWaiter* next;

    assert(desk);
    assert(part.type == TASK_MSG_PART);
    task = TaskIdMap_Get(&desk->tasks, (uint64_t)(unsigned)part.id);
    if( !task )
    {
        TaskParcel_Free(part.parcel);
        return;
    }
    for( struct TaskWaiter* waiter = task->first; waiter; waiter = next )
    {
        struct TaskMsg mine = part;

        next = waiter->next;
        if( mine.parcel && next )
            TaskParcel_Hold(mine.parcel);
        take(desk, waiter, mine);
    }
    if( part.last )
        task_free(desk, task);
}

struct TaskAwait*
TaskDesk_NextWoken(struct TaskDesk* desk)
{
    struct TaskAwait* await;

    assert(desk);
    await = desk->first_woken;
    if( !await )
        return NULL;
    desk->first_woken = await->next_woken;
    await->next_woken = NULL;
    await->woken = 0;
    return await;
}

struct TaskParcel*
TaskAwait_TakePart(
    struct TaskAwait* await,
    int slot)
{
    struct TaskMsg part;

    assert(await);
    assert(slot >= 0);
    assert(slot < await->count);
    if( !TaskPort_Take(&await->slots[slot].parts, &part) )
        return NULL;
    return part.parcel;
}

int
TaskDesk_Idle(struct TaskDesk const* desk)
{
    assert(desk);
    return desk->tasks.count == 0;
}

void
TaskDesk_Clear(struct TaskDesk* desk)
{
    assert(desk);
    assert(TaskDesk_Idle(desk));
    TaskIdMap_Clear(&desk->tasks);
    TaskIdMap_Clear(&desk->shared);
    TaskPort_Clear(&desk->out);
}
