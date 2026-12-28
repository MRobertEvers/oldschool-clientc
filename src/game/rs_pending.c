#include "game/rs_pending.h"

#include "asyncio.h"
#include "game/rs_continuation.h"
#include "ledger/ledger.h"
#include "mem/torirs_mem.h"
#include "task_order.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

/*
 * Two intrusive lists through the headers themselves: every listed header in
 * listing order (what a scope walks), and one chain per key bucket (what a
 * find walks). Nothing is allocated per task; the index is the two heads.
 */

#define RS_PENDING_BUCKETS 256

struct RS_Pending
{
    struct RS_Continuation* head;
    struct RS_Continuation* tail;
    struct RS_Continuation* bucket[RS_PENDING_BUCKETS];
    int listed;
    uint32_t next_order;
    /* A step is running: rows are freed by the pass alone. */
    int stepping;
    struct RS_PendingStats stats;
    struct TaskOrder const* prof_order;
};

static uint32_t
bucket_of(
    int kind,
    struct RS_PendingKey key)
{
    uint32_t h = (uint32_t)kind * 0x9E3779B1u;
    h ^= (uint32_t)key.shape * 0x85EBCA77u;
    h ^= (uint32_t)key.sub * 0xC2B2AE3Du;
    h ^= (uint32_t)key.id * 0x27D4EB2Fu;
    h ^= (uint32_t)key.x * 0x165667B1u;
    h ^= (uint32_t)key.z * 0xD3A2646Cu;
    h ^= ((uint32_t)key.level << 8 | key.layer) * 0xFD7046C5u;
    h ^= key.gen * 0xB55A4F09u;
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    return h & (RS_PENDING_BUCKETS - 1);
}

/* Is `a` listed before `b`? Orders are compared as a signed difference. */
static bool
order_before(
    uint32_t a,
    uint32_t b)
{
    return (int32_t)(a - b) < 0;
}

static bool
is_task_for(
    struct RS_Continuation const* task,
    int kind,
    struct RS_PendingKey key)
{
    return task->kind == (uint16_t)kind && RS_PendingKey_Equal(task->key, key);
}

static void
cancel_one(
    struct RS_Continuation* t,
    int prof_cause)
{
    t->cancelled = 1;
    if( TASK_PROFILING )
        t->prof_cancel_cause = (uint8_t)prof_cause;
}

static void
check_kind(int kind)
{
    (void)kind;
    assert(kind > 0);
    assert(kind < RS_PENDING_KIND_MAX);
}

struct RS_Pending*
RS_Pending_New(void)
{
    struct RS_Pending* index = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*index));

    assert(index);
    index->next_order = 1;
    return index;
}

void
RS_Pending_Free(struct RS_Pending* index)
{
    if( !index )
        return;
    assert(index->listed == 0 && "a continuation outlived its table");
    ToriMem_Free(ToriMem_Process(), index);
}

void
RS_Pending_ProfSetOrder(
    struct RS_Pending* index,
    struct TaskOrder const* order)
{
    assert(index);
    index->prof_order = order;
}

void
RS_Pending_List(
    struct RS_Pending* index,
    struct RS_Continuation* task,
    int kind,
    struct RS_PendingKey key,
    int view,
    uint32_t scene_serial,
    uint32_t arrived_cycle)
{
    uint32_t b;

    assert(index);
    assert(task);
    assert(!task->listed);
    check_kind(kind);
    memset(task, 0, sizeof(*task));
    task->kind = (uint16_t)kind;
    task->key = key;
    task->view = view;
    task->scene_serial = scene_serial;
    task->arrived_cycle = arrived_cycle;
    task->order = index->next_order++;
    task->outcome = ASSET_OUTCOME_DROPPED;
    task->listed = 1;

    task->prev = index->tail;
    if( index->tail )
        index->tail->next = task;
    else
        index->head = task;
    index->tail = task;

    b = bucket_of(kind, key);
    task->bucket_next = index->bucket[b];
    if( index->bucket[b] )
        index->bucket[b]->bucket_prev = task;
    index->bucket[b] = task;
    index->listed++;
}

void
RS_Pending_Unlist(
    struct RS_Pending* index,
    struct RS_Continuation* task)
{
    uint32_t b;

    assert(index);
    assert(task);
    assert(task->listed);
    assert(index->listed > 0);

    if( task->prev )
        task->prev->next = task->next;
    else
        index->head = task->next;
    if( task->next )
        task->next->prev = task->prev;
    else
        index->tail = task->prev;

    b = bucket_of(task->kind, task->key);
    if( task->bucket_prev )
        task->bucket_prev->bucket_next = task->bucket_next;
    else
    {
        assert(index->bucket[b] == task);
        index->bucket[b] = task->bucket_next;
    }
    if( task->bucket_next )
        task->bucket_next->bucket_prev = task->bucket_prev;

    task->prev = NULL;
    task->next = NULL;
    task->bucket_prev = NULL;
    task->bucket_next = NULL;
    task->listed = 0;
    index->listed--;
    if( task->cancelled )
        index->stats.cancelled_exited++;
}

struct RS_Continuation*
RS_Pending_Find(
    struct RS_Pending const* index,
    int kind,
    struct RS_PendingKey key)
{
    struct RS_Continuation* newest = NULL;

    assert(index);
    check_kind(kind);
    for( struct RS_Continuation* t = index->bucket[bucket_of(kind, key)]; t; t = t->bucket_next )
    {
        if( t->cancelled || !is_task_for(t, kind, key) )
            continue;
        if( !newest || order_before(newest->order, t->order) )
            newest = t;
    }
    return newest;
}

int
RS_Pending_CancelKey(
    struct RS_Pending* index,
    int kind,
    struct RS_PendingKey key)
{
    int cancelled = 0;

    assert(index);
    check_kind(kind);
    for( struct RS_Continuation* t = index->bucket[bucket_of(kind, key)]; t; t = t->bucket_next )
    {
        if( t->cancelled || !is_task_for(t, kind, key) )
            continue;
        cancel_one(t, RS_PENDING_PROF_CANCEL_KEY);
        cancelled++;
    }
    index->stats.cancelled_by_key += (uint32_t)cancelled;
    return cancelled;
}

bool
RS_Pending_EarlierPending(
    struct RS_Pending const* index,
    struct RS_Continuation const* task)
{
    assert(index);
    assert(task);
    assert(task->listed);
    for( struct RS_Continuation const* t = index->bucket[bucket_of(task->kind, task->key)]; t;
         t = t->bucket_next )
    {
        if( t == task || t->cancelled || !is_task_for(t, task->kind, task->key) )
            continue;
        if( order_before(t->order, task->order) )
            return true;
    }
    return false;
}

static bool
in_scope(
    struct RS_Continuation const* t,
    struct RS_PendingScope const* scope)
{
    if( scope->kind == RS_PENDING_SCOPE_ALL )
        return true;
    if( scope->kind == RS_PENDING_SCOPE_SCENE )
        return t->view == scope->view && t->scene_serial == scope->serial;
    if( scope->kind == RS_PENDING_SCOPE_VIEW )
        return t->view == scope->view;
    if( scope->kind == RS_PENDING_SCOPE_ENTITY )
        return t->key.shape == RS_PENDING_KEY_ENTITY && t->key.sub == scope->sub &&
               t->key.id == scope->id;
    if( scope->kind == RS_PENDING_SCOPE_GROUP )
        return t->key.shape == RS_PENDING_KEY_COMPONENT &&
               (int32_t)((uint32_t)t->key.id >> 16) == scope->id;
    assert(scope->kind == RS_PENDING_SCOPE_KIND);
    return t->kind == (uint16_t)scope->id;
}

int
RS_Pending_Cancel(
    struct RS_Pending* index,
    struct RS_PendingScope scope)
{
    int cancelled = 0;

    assert(index);
    assert(scope.kind <= RS_PENDING_SCOPE_KIND);
    if( scope.kind == RS_PENDING_SCOPE_KIND )
        check_kind(scope.id);
    for( struct RS_Continuation* t = index->head; t; t = t->next )
    {
        if( t->cancelled || !in_scope(t, &scope) )
            continue;
        cancel_one(t, RS_PENDING_PROF_CANCEL_SCOPE + (int)scope.kind);
        cancelled++;
    }
    index->stats.cancelled_by_scope[scope.kind] += (uint32_t)cancelled;
    return cancelled;
}

/* ---- the steps ------------------------------------------------------------- */

static bool
is_over(struct RS_Continuation const* row)
{
    if( row->cancelled )
        return true;
    if( row->join > 0 )
        return false;
    return !row->timed || ToriRS_CycleReached(row->clock->now, row->due);
}

/* -1: it ended; 1: it waits for something else than it did; 0: for its turn or
 * its view's rebuild. */
static int
step_one(
    struct RS_Pending* index,
    struct RS_Continuation* row,
    int asking)
{
    int ended;

    row->fresh = 0;
    row->asking = (uint8_t)asking;
    row->blocked = 0;
    row->timed = 0;
    index->stepping++;
    ended = row->def->step(row) == PT_ENDED;
    index->stepping--;
    row->asking = 0;
    /* A look that found the row still waiting for its turn or its rebuild is
     * no line: how often the landings look says nothing of the order. */
    if( TASK_PROFILING && (ended || asking || !row->blocked) )
        TaskOrder_Step(
            index->prof_order, "wants", !ended ? "wait" : row->cancelled ? "dropped" : "done", row->def->name);
    return ended ? -1 : !row->blocked;
}

int
RS_Pending_Ask(struct RS_Pending* index)
{
    struct RS_Continuation* next;
    int asked = 0;

    assert(index);
    assert(!index->stepping);
    for( struct RS_Continuation* row = index->head; row; row = next )
    {
        int moved;

        next = row->next;
        if( !row->def || !row->fresh )
            continue;
        moved = step_one(index, row, 1);
        next = row->next;
        if( moved < 0 )
            row->def->free(row);
        asked++;
    }
    return asked;
}

static int
land(
    struct RS_Pending* index,
    struct Ledger* ledger,
    int kind,
    int view)
{
    struct RS_Continuation* next;
    /* The kinds that the ledger refused (kind k is bit k): no other row asks. */
    uint32_t refused = 0u;
    int moved = 0;

    assert(index);
    assert(!index->stepping);
    for( struct RS_Continuation* row = index->head; row; row = next )
    {
        int step;

        next = row->next;
        if( !row->def || !is_over(row) || (kind != 0 && (row->kind != (uint16_t)kind || row->view != view)) )
            continue;
        if( ledger && !row->fresh && !row->cancelled &&
            ((refused >> row->def->unit & 1u) || !Ledger_Ask(ledger, row->def->unit, 1, 0)) )
        {
            refused |= 1u << row->def->unit;
            continue;
        }
        step = step_one(index, row, 0);
        next = row->next;
        if( step < 0 )
            row->def->free(row);
        moved += step != 0;
    }
    if( ledger )
        Ledger_Done(ledger);
    return moved;
}

int
RS_Pending_Land(
    struct RS_Pending* index,
    struct Ledger* ledger)
{
    return land(index, ledger, 0, 0);
}

int
RS_Pending_LandKind(
    struct RS_Pending* index,
    int kind,
    int view)
{
    check_kind(kind);
    return land(index, NULL, kind, view);
}

bool
RS_Pending_Working(struct RS_Pending const* index)
{
    assert(index);
    for( struct RS_Continuation const* row = index->head; row; row = row->next )
        if( row->def && row->blocked != RS_CONTINUATION_BLOCKED_OUTSIDE && (row->join > 0 || is_over(row)) )
            return true;
    return false;
}

void
RS_Pending_FreeAll(struct RS_Pending* index)
{
    struct RS_Continuation* next;

    assert(index);
    assert(!index->stepping);
    for( struct RS_Continuation* row = index->head; row; row = next )
    {
        next = row->next;
        if( row->def )
            row->def->free(row);
    }
}

struct RS_Continuation*
RS_Pending_Next(
    struct RS_Pending const* index,
    struct RS_Continuation const* row)
{
    struct RS_Continuation* next;

    assert(index);
    /* null-sentinel: no row: the first */
    next = row ? row->next : index->head;
    while( next && (!next->def || next->cancelled) )
        next = next->next;
    return next;
}

int
RS_Pending_Count(
    struct RS_Pending const* index,
    int kind)
{
    int count = 0;

    assert(index);
    if( kind != 0 )
        check_kind(kind);
    for( struct RS_Continuation const* t = index->head; t; t = t->next )
        if( !t->cancelled && (kind == 0 || t->kind == (uint16_t)kind) )
            count++;
    return count;
}

int
RS_Pending_CountScope(
    struct RS_Pending const* index,
    int kind,
    struct RS_PendingScope scope)
{
    int count = 0;

    assert(index);
    check_kind(kind);
    assert(scope.kind <= RS_PENDING_SCOPE_KIND);
    for( struct RS_Continuation const* t = index->head; t; t = t->next )
        if( !t->cancelled && t->kind == (uint16_t)kind && in_scope(t, &scope) )
            count++;
    return count;
}

int
RS_Pending_Listed(struct RS_Pending const* index)
{
    assert(index);
    return index->listed;
}

struct RS_PendingStats
RS_Pending_Stats(struct RS_Pending const* index)
{
    assert(index);
    return index->stats;
}

void
RS_Pending_NoteTurnWait(struct RS_Pending* index)
{
    assert(index);
    index->stats.turn_waits++;
}
