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

/* Who a task's parts go to. A detached one lives on after the task until its
 * last part is landed. */
struct CoopWaiter
{
    struct CoopDeskTask* task;
    struct CoopWaiter* task_prev;
    struct CoopWaiter* task_next;
    struct CoopWaiter* scope_prev;
    struct CoopWaiter* scope_next;
    struct CoopAwait* await;
    int slot;
    /* Detached: what each part's landing starts as. */
    struct CoopLanding landing;
    struct CoopPending* pending;
};

/* A part that came for a detached waiter: in the heap, and in its list. */
struct CoopPending
{
    struct CoopLanding landing;
    struct CoopWaiter* waiter;
    struct CoopPending* prev;
    struct CoopPending* next;
    int heap_at;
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
    desk->scope_parent[COOP_SCOPE_ROOT] = -1;
}

void
CoopDesk_SetParent(
    struct CoopDesk* desk,
    int scope,
    int parent)
{
    assert(desk);
    assert(scope > COOP_SCOPE_ROOT);
    assert(scope < COOP_SCOPES_MAX);
    assert(parent >= COOP_SCOPE_ROOT);
    assert(parent < COOP_SCOPES_MAX);
    for( int at = parent; at >= 0; at = desk->scope_parent[at] )
        assert(at != scope);
    desk->scope_parent[scope] = parent;
}

/* ---- the heap of what is to land ---------------------------------------- */

static int
lands_before(
    struct CoopPending const* a,
    struct CoopPending const* b)
{
    if( a->landing.order != b->landing.order )
        return a->landing.order < b->landing.order;
    return a->landing.part < b->landing.part;
}

static void
heap_set(
    struct CoopDesk* desk,
    int at,
    struct CoopPending* pending)
{
    desk->pending[at] = pending;
    pending->heap_at = at;
}

static void
heap_settle(
    struct CoopDesk* desk,
    int at,
    struct CoopPending* pending)
{
    while( at > 0 && lands_before(pending, desk->pending[(at - 1) / 2]) )
    {
        heap_set(desk, at, desk->pending[(at - 1) / 2]);
        at = (at - 1) / 2;
    }
    for( ;; )
    {
        int child = at * 2 + 1;

        if( child >= desk->pending_count )
            break;
        if( child + 1 < desk->pending_count && lands_before(desk->pending[child + 1], desk->pending[child]) )
            child++;
        if( !lands_before(desk->pending[child], pending) )
            break;
        heap_set(desk, at, desk->pending[child]);
        at = child;
    }
    heap_set(desk, at, pending);
}

static void
heap_add(
    struct CoopDesk* desk,
    struct CoopPending* pending)
{
    if( desk->pending_count == desk->pending_capacity )
    {
        desk->pending_capacity = desk->pending_capacity ? desk->pending_capacity * 2 : 16;
        desk->pending = ToriMem_Realloc(
            ToriMem_Assets(), desk->pending, (size_t)desk->pending_capacity * sizeof(*desk->pending));
        assert(desk->pending);
    }
    desk->pending_count++;
    heap_settle(desk, desk->pending_count - 1, pending);
}

/* Out of the heap and its waiter's list; the struct's memory goes, its parcel
 * does not. */
static void
pending_remove(
    struct CoopDesk* desk,
    struct CoopPending* pending)
{
    int const at = pending->heap_at;
    struct CoopPending* const moved = desk->pending[--desk->pending_count];

    if( moved != pending )
        heap_settle(desk, at, moved);
    if( pending->prev )
        pending->prev->next = pending->next;
    else
        pending->waiter->pending = pending->next;
    if( pending->next )
        pending->next->prev = pending->prev;
    ToriMem_Free(ToriMem_Assets(), pending);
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
waiter_add(
    struct CoopDesk* desk,
    struct CoopDeskTask* task,
    int scope)
{
    struct CoopWaiter* waiter = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*waiter));

    assert(waiter);
    waiter->task = task;
    waiter->landing.scope = scope;
    waiter->task_prev = task->last;
    if( task->last )
        task->last->task_next = waiter;
    else
        task->first = waiter;
    task->last = waiter;
    waiter->scope_next = desk->scopes[scope];
    if( waiter->scope_next )
        waiter->scope_next->scope_prev = waiter;
    desk->scopes[scope] = waiter;
    return waiter;
}

static void
waiter_leave_task(struct CoopWaiter* waiter)
{
    struct CoopDeskTask* const task = waiter->task;

    if( waiter->task_prev )
        waiter->task_prev->task_next = waiter->task_next;
    else
        task->first = waiter->task_next;
    if( waiter->task_next )
        waiter->task_next->task_prev = waiter->task_prev;
    else
        task->last = waiter->task_prev;
    waiter->task = NULL;
}

/* It waits for nothing more and has nothing left to land. */
static void
waiter_free(
    struct CoopDesk* desk,
    struct CoopWaiter* waiter)
{
    assert(!waiter->task);
    assert(!waiter->pending);
    if( waiter->scope_prev )
        waiter->scope_prev->scope_next = waiter->scope_next;
    else
        desk->scopes[waiter->landing.scope] = waiter->scope_next;
    if( waiter->scope_next )
        waiter->scope_next->scope_prev = waiter->scope_prev;
    if( waiter->landing.target != 0u && CoopIdMap_Get(&desk->targets, waiter->landing.target) == waiter )
        CoopIdMap_Remove(&desk->targets, waiter->landing.target);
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

    while( waiter->pending )
    {
        CoopParcel_Free(waiter->pending->landing.parcel);
        pending_remove(desk, waiter->pending);
    }
    if( waiter->await )
    {
        waiter->await->slots[waiter->slot].status = COOP_CANCELLED;
        waiter->await->slots[waiter->slot].waiter = NULL;
        waiter->await->waiting--;
        wake(desk, waiter->await);
    }
    if( task )
    {
        waiter_leave_task(waiter);
        if( !task->first )
        {
            CoopPort_Put(&desk->out,
                (struct CoopMsg){ .type = COOP_MSG_CANCEL, .owner = desk->owner, .id = task->id });
            task_free(desk, task);
        }
    }
    waiter_free(desk, waiter);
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
    int scope,
    int urgent,
    struct CoopAwait* await)
{
    struct CoopWaiter* waiter;
    int slot;

    assert(desk);
    assert(in);
    assert(scope >= 0);
    assert(scope < COOP_SCOPES_MAX);
    assert(await);
    assert(await->count < COOP_AWAIT_MAX);
    waiter = waiter_add(desk, start(desk, kind, share, in, urgent ? 1 : 0), scope);
    slot = await->count++;
    waiter->await = await;
    waiter->slot = slot;
    await->slots[slot].id = waiter->task->id;
    await->slots[slot].status = COOP_OK;
    await->slots[slot].waiter = waiter;
    await->waiting++;
    return slot;
}

void
CoopDesk_Detach(
    struct CoopDesk* desk,
    int kind,
    uint64_t share,
    struct CoopParcel* in,
    int scope,
    uint64_t target,
    int what,
    int arg)
{
    struct CoopWaiter* waiter;

    assert(desk);
    assert(in);
    assert(scope >= 0);
    assert(scope < COOP_SCOPES_MAX);
    assert(target != 0u);
    /* The new one first: work the two share is not cancelled between them. */
    waiter = waiter_add(desk, start(desk, kind, share, in, 0), scope);
    {
        struct CoopWaiter* const older = CoopIdMap_Get(&desk->targets, target);

        if( older )
            waiter_let_go(desk, older);
    }
    waiter->landing.what = what;
    waiter->landing.arg = arg;
    waiter->landing.target = target;
    waiter->landing.order = desk->next_order++;
    CoopIdMap_Put(&desk->targets, target, waiter);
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
CoopDesk_Close(
    struct CoopDesk* desk,
    int scope)
{
    assert(desk);
    assert(scope >= 0);
    assert(scope < COOP_SCOPES_MAX);
    for( int i = 0; i < COOP_SCOPES_MAX; i++ )
    {
        int at = i;

        while( at != scope && at > COOP_SCOPE_ROOT )
            at = desk->scope_parent[at];
        if( at != scope )
            continue;
        while( desk->scopes[i] )
            waiter_let_go(desk, desk->scopes[i]);
    }
}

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
take_awaited(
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
        waiter_leave_task(waiter);
        waiter_free(desk, waiter);
    }
    wake(desk, await);
}

static void
take_detached(
    struct CoopDesk* desk,
    struct CoopWaiter* waiter,
    struct CoopMsg part)
{
    struct CoopPending* const pending = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*pending));

    assert(pending);
    pending->landing = waiter->landing;
    pending->landing.part = part.part;
    pending->landing.last = part.last;
    pending->landing.status = (enum CoopStatus)part.status;
    pending->landing.parcel = part.parcel;
    pending->waiter = waiter;
    pending->next = waiter->pending;
    if( pending->next )
        pending->next->prev = pending;
    waiter->pending = pending;
    heap_add(desk, pending);
    if( part.last )
        waiter_leave_task(waiter);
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

        next = waiter->task_next;
        if( mine.parcel && next )
            CoopParcel_Hold(mine.parcel);
        if( waiter->await )
            take_awaited(desk, waiter, mine);
        else
            take_detached(desk, waiter, mine);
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

static void
land(
    struct CoopDesk* desk,
    struct CoopPending* pending,
    struct CoopLanding* landing)
{
    struct CoopWaiter* const waiter = pending->waiter;

    *landing = pending->landing;
    pending_remove(desk, pending);
    if( !waiter->task && !waiter->pending )
        waiter_free(desk, waiter);
}

int
CoopDesk_Land(
    struct CoopDesk* desk,
    struct CoopLanding* landing)
{
    assert(desk);
    assert(landing);
    if( desk->pending_count == 0 )
        return 0;
    land(desk, desk->pending[0], landing);
    return 1;
}

int
CoopDesk_LandExactly(
    struct CoopDesk* desk,
    int order,
    int part,
    struct CoopLanding* landing)
{
    assert(desk);
    assert(landing);
    for( int i = 0; i < desk->pending_count; i++ )
        if( desk->pending[i]->landing.order == order && desk->pending[i]->landing.part == part )
        {
            land(desk, desk->pending[i], landing);
            return 1;
        }
    return 0;
}

int
CoopDesk_Idle(struct CoopDesk const* desk)
{
    assert(desk);
    return desk->tasks.count == 0 && desk->pending_count == 0;
}

void
CoopDesk_Clear(struct CoopDesk* desk)
{
    assert(desk);
    CoopDesk_Close(desk, COOP_SCOPE_ROOT);
    assert(CoopDesk_Idle(desk));
    CoopIdMap_Clear(&desk->tasks);
    CoopIdMap_Clear(&desk->shared);
    CoopIdMap_Clear(&desk->targets);
    ToriMem_Free(ToriMem_Assets(), desk->pending);
    desk->pending = NULL;
    desk->pending_capacity = 0;
    CoopPort_Clear(&desk->out);
}
