#include "coop/coop_desk.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct CoopDeskTask
{
    int id;
    int kind;
    int urgent;
    uint64_t share;
    struct CoopWaiter* first;
    struct CoopWaiter* last;
};

/* Who a task's parts go to. */
struct CoopWaiter
{
    struct CoopDeskTask* task;
    struct CoopWaiter* prev;
    struct CoopWaiter* next;
    struct CoopAwait* await;
    int slot;
};

void
CoopDesk_Init(
    struct CoopDesk* desk,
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

static struct CoopWaiter*
waiter_add(struct CoopDeskTask* task)
{
    struct CoopWaiter* waiter = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*waiter));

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
waiter_free(struct CoopWaiter* waiter)
{
    struct CoopDeskTask* const task = waiter->task;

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
    struct CoopDesk* desk,
    struct CoopDeskTask* task)
{
    assert(!task->first);
    CoopIdMap_Remove(&desk->tasks, (uint64_t)(unsigned)task->id);
    if( task->share != 0u )
        CoopIdMap_Remove(&desk->shared, share_id(task->kind, task->share));
    ToriMem_Free(ToriMem_Assets(), task);
}

static void
wake(
    struct CoopDesk* desk,
    struct CoopAwait* await)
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
    struct CoopDesk* desk,
    struct CoopWaiter* waiter)
{
    struct CoopDeskTask* const task = waiter->task;

    waiter_free(waiter);
    if( task->first )
        return;
    CoopPort_Put(&desk->out, (struct CoopMsg){ .type = COOP_MSG_CANCEL, .owner = desk->owner, .id = task->id });
    task_free(desk, task);
}

/* ---- starting ----------------------------------------------------------- */

static struct CoopDeskTask*
start(
    struct CoopDesk* desk,
    int kind,
    uint64_t share,
    struct CoopParcel* in,
    int urgent)
{
    struct CoopDeskTask* task = share != 0u ? CoopIdMap_Get(&desk->shared, share_id(kind, share)) : NULL;

    if( task )
    {
        /* The same work is under way: this one joins it. */
        CoopParcel_Free(in);
        if( urgent )
            CoopDesk_Urgent(desk, task->id);
        return task;
    }
    task = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*task));
    assert(task);
    task->id = desk->next_id++;
    task->kind = kind;
    task->share = share;
    task->urgent = urgent;
    CoopIdMap_Put(&desk->tasks, (uint64_t)(unsigned)task->id, task);
    if( share != 0u )
        CoopIdMap_Put(&desk->shared, share_id(kind, share), task);
    CoopPort_Put(
        &desk->out,
        (struct CoopMsg){ .type = COOP_MSG_RUN,
                          .owner = desk->owner,
                          .id = task->id,
                          .kind = kind,
                          .urgent = urgent,
                          .parcel = in });
    return task;
}

int
CoopDesk_Await(
    struct CoopDesk* desk,
    int kind,
    uint64_t share,
    struct CoopParcel* in,
    int urgent,
    struct CoopAwait* await)
{
    struct CoopWaiter* waiter;
    int slot;

    assert(desk);
    assert(in);
    assert(await);
    assert(await->count < COOP_AWAIT_MAX);
    waiter = waiter_add(start(desk, kind, share, in, urgent ? 1 : 0));
    slot = await->count++;
    waiter->await = await;
    waiter->slot = slot;
    await->slots[slot].id = waiter->task->id;
    await->slots[slot].status = COOP_OK;
    await->slots[slot].waiter = waiter;
    await->waiting++;
    return slot;
}

int
CoopDesk_Find(
    struct CoopDesk const* desk,
    int kind,
    uint64_t share)
{
    struct CoopDeskTask const* task;

    assert(desk);
    task = CoopIdMap_Get(&desk->shared, share_id(kind, share));
    return task ? task->id : 0;
}

void
CoopDesk_Urgent(
    struct CoopDesk* desk,
    int id)
{
    struct CoopDeskTask* task;

    assert(desk);
    task = CoopIdMap_Get(&desk->tasks, (uint64_t)(unsigned)id);
    assert(task);
    /* Said once a task. */
    if( task->urgent )
        return;
    task->urgent = 1;
    CoopPort_Put(&desk->out, (struct CoopMsg){ .type = COOP_MSG_URGENT, .owner = desk->owner, .id = id });
}

/* ---- letting go --------------------------------------------------------- */

void
CoopDesk_LetGo(
    struct CoopDesk* desk,
    struct CoopAwait* await)
{
    assert(desk);
    assert(await);
    for( int i = 0; i < await->count; i++ )
    {
        if( await->slots[i].waiter )
            waiter_let_go(desk, await->slots[i].waiter);
        CoopPort_Clear(&await->slots[i].parts);
    }
    for( struct CoopAwait** at = &desk->first_woken; await->woken; at = &(*at)->next_woken )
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
    struct CoopDesk* desk,
    struct CoopWaiter* waiter,
    struct CoopMsg part)
{
    struct CoopAwait* const await = waiter->await;

    if( part.parcel )
        CoopPort_Put(&await->slots[waiter->slot].parts, part);
    if( part.last )
    {
        await->slots[waiter->slot].status = (enum CoopStatus)part.status;
        await->slots[waiter->slot].waiter = NULL;
        await->waiting--;
        waiter_free(waiter);
    }
    wake(desk, await);
}

void
CoopDesk_Take(
    struct CoopDesk* desk,
    struct CoopMsg part)
{
    struct CoopDeskTask* task;
    struct CoopWaiter* next;

    assert(desk);
    assert(part.type == COOP_MSG_PART);
    task = CoopIdMap_Get(&desk->tasks, (uint64_t)(unsigned)part.id);
    if( !task )
    {
        CoopParcel_Free(part.parcel);
        return;
    }
    for( struct CoopWaiter* waiter = task->first; waiter; waiter = next )
    {
        struct CoopMsg mine = part;

        next = waiter->next;
        if( mine.parcel && next )
            CoopParcel_Hold(mine.parcel);
        take(desk, waiter, mine);
    }
    if( part.last )
        task_free(desk, task);
}

struct CoopAwait*
CoopDesk_NextWoken(struct CoopDesk* desk)
{
    struct CoopAwait* await;

    assert(desk);
    await = desk->first_woken;
    if( !await )
        return NULL;
    desk->first_woken = await->next_woken;
    await->next_woken = NULL;
    await->woken = 0;
    return await;
}

struct CoopParcel*
CoopAwait_TakePart(
    struct CoopAwait* await,
    int slot)
{
    struct CoopMsg part;

    assert(await);
    assert(slot >= 0);
    assert(slot < await->count);
    if( !CoopPort_Take(&await->slots[slot].parts, &part) )
        return NULL;
    return part.parcel;
}

int
CoopDesk_Idle(struct CoopDesk const* desk)
{
    assert(desk);
    return desk->tasks.count == 0;
}

void
CoopDesk_Clear(struct CoopDesk* desk)
{
    assert(desk);
    assert(CoopDesk_Idle(desk));
    CoopIdMap_Clear(&desk->tasks);
    CoopIdMap_Clear(&desk->shared);
    CoopPort_Clear(&desk->out);
}
