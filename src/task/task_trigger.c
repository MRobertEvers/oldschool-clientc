/*
 * Triggers, counts and clocks: what a parked task waits on (task_trigger.h).
 *
 * Every list is intrusive -- a trigger's subscribers, a clock's sleepers and
 * a count's waiters all run through the task's own park_prev / park_next --
 * so parking allocates nothing. The one table here is the count waiters':
 * a count is a plain int in its owner's struct, so the tasks parked on one
 * are found by its address, hashed.
 */
#include "task/task_trigger.h"

#include "task/asyncio.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT_BUCKETS TORIRS_TRIGGER_COUNT_BUCKETS

char const*
ToriRS_TaskWaitName(int wait)
{
    if( wait == TORIRS_TASK_WAIT_ASSET )
        return "asset";
    if( wait == TORIRS_TASK_WAIT_JOIN )
        return "join";
    if( wait == TORIRS_TASK_WAIT_CYCLE )
        return "cycle";
    if( wait == TORIRS_TASK_WAIT_TRIGGER )
        return "trigger";
    if( wait == TORIRS_TASK_WAIT_WORKER )
        return "worker";
    if( wait == TORIRS_TASK_WAIT_FRAME )
        return "frame";
    if( wait == TORIRS_TASK_WAIT_READ )
        return "read";
    return "none";
}

void
ToriRS_TaskFatal(char const* line)
{
    assert(line);
    fprintf(stderr, "task_trigger: %s\n", line);
    fflush(stderr);
    abort();
}

static char const*
task_name(struct ToriRS_Task const* task)
{
    return task->name[0] ? task->name : "(unnamed)";
}

static char const*
trigger_name(struct ToriRS_Trigger const* trigger)
{
    return trigger->name ? trigger->name : "(unnamed trigger)";
}

/* ---- owners ------------------------------------------------------------- */

void
ToriRS_TriggerOwner_Init(
    struct ToriRS_TriggerOwner* owner,
    int kind,
    char const* name)
{
    assert(owner);
    assert(kind == TORIRS_OWNER_JOB || kind == TORIRS_OWNER_EXTERNAL);
    assert(name);
    /* Re-made only between lives: one that still holds a prime would lose
     * it here. */
    assert(!owner->primed);
    owner->kind = kind;
    owner->name = name;
    owner->task = NULL;
}

char const*
ToriRS_TriggerOwner_Name(struct ToriRS_TriggerOwner const* owner)
{
    assert(owner);
    if( owner->kind == TORIRS_OWNER_TASK )
        return task_name(owner->task);
    return owner->name ? owner->name : "(unnamed owner)";
}

static void
owner_unlink(struct ToriRS_Trigger* trigger)
{
    struct ToriRS_TriggerOwner* owner = trigger->owner;

    assert(owner);
    if( trigger->owner_prev )
        trigger->owner_prev->owner_next = trigger->owner_next;
    else
    {
        assert(owner->primed == trigger);
        owner->primed = trigger->owner_next;
    }
    if( trigger->owner_next )
        trigger->owner_next->owner_prev = trigger->owner_prev;
    trigger->owner_prev = NULL;
    trigger->owner_next = NULL;
    trigger->owner = NULL;
}

static void
owner_link(
    struct ToriRS_Trigger* trigger,
    struct ToriRS_TriggerOwner* owner)
{
    trigger->owner = owner;
    trigger->owner_prev = NULL;
    trigger->owner_next = owner->primed;
    if( owner->primed )
        owner->primed->owner_prev = trigger;
    owner->primed = trigger;
}

/* Unprime `trigger` with `outcome` and wake every subscriber with `why`. */
static void
trigger_end(
    struct ToriRS_Trigger* trigger,
    int outcome,
    int why)
{
    owner_unlink(trigger);
    trigger->outcome = outcome;
    trigger->ends++;
    while( trigger->subs )
        ToriRS_TaskWake(trigger->subs, why);
}

void
ToriRS_TriggerOwner_End(
    struct ToriRS_TriggerOwner* owner,
    int completed)
{
    assert(owner);
    while( owner->primed )
    {
        struct ToriRS_Trigger* trigger = owner->primed;

        if( completed )
        {
            /* A debug build stops at the owner that forgot; any other build
             * says so once and abandons, which is what its waiters need. */
            fprintf(
                stderr,
                "task_trigger: %s ran to its end with trigger '%s' still primed (it forgot to fire "
                "it); abandoned\n",
                ToriRS_TriggerOwner_Name(owner),
                trigger_name(trigger));
            fflush(stderr);
            assert(!completed && "an owner ran to its end with a trigger still primed");
        }
        trigger_end(trigger, TORIRS_TRIGGER_ABANDONED, TORIRS_WAKE_ABANDONED);
    }
}

/* ---- triggers ----------------------------------------------------------- */

void
ToriRS_Trigger_Init(
    struct ToriRS_Trigger* trigger,
    char const* name)
{
    assert(trigger);
    assert(!trigger->owner);
    assert(!trigger->subs);
    trigger->name = name;
}

void
ToriRS_Trigger_Prime(
    struct ToriRS_Trigger* trigger,
    struct ToriRS_TriggerOwner* owner)
{
    char line[256];

    assert(trigger);
    assert(owner);
    assert(owner->kind != TORIRS_OWNER_NONE);
    if( trigger->owner == owner )
    {
        snprintf(
            line,
            sizeof(line),
            "%s primed trigger '%s' twice",
            ToriRS_TriggerOwner_Name(owner),
            trigger_name(trigger));
        ToriRS_TaskFatal(line);
    }
    /* A newer prime replaces the older: what the older promised is not
     * coming, what the newer promises is. Its waiters wake, find it primed
     * again, and wait again. */
    if( trigger->owner )
        trigger_end(trigger, TORIRS_TRIGGER_ABANDONED, TORIRS_WAKE_ABANDONED);
    owner_link(trigger, owner);
}

void
ToriRS_Trigger_Pass(
    struct ToriRS_Trigger* trigger,
    struct ToriRS_TriggerOwner* owner)
{
    assert(trigger);
    assert(trigger->owner);
    assert(owner);
    assert(owner->kind != TORIRS_OWNER_NONE);
    owner_unlink(trigger);
    owner_link(trigger, owner);
    for( struct ToriRS_Task* t = trigger->subs; t; t = t->park_next )
        if( owner->kind == TORIRS_OWNER_TASK && ToriRS_TaskWaited(t) )
        {
            ToriRS_Waited_Mark(owner->task);
            break;
        }
}

int
ToriRS_Trigger_Primed(struct ToriRS_Trigger const* trigger)
{
    assert(trigger);
    return trigger->owner != NULL;
}

void
ToriRS_Trigger_Fire(struct ToriRS_Trigger* trigger)
{
    assert(trigger);
    assert(trigger->owner && "fired a trigger that is not primed");
    trigger_end(trigger, TORIRS_TRIGGER_FIRED, TORIRS_WAKE_FIRED);
}

void
ToriRS_Trigger_FireIfPrimed(struct ToriRS_Trigger* trigger)
{
    assert(trigger);
    if( trigger->owner )
        ToriRS_Trigger_Fire(trigger);
}

int
ToriRS_Trigger_Outcome(struct ToriRS_Trigger const* trigger)
{
    assert(trigger);
    return trigger->outcome;
}

void
ToriRS_Trigger_Retire(struct ToriRS_Trigger* trigger)
{
    assert(trigger);
    if( trigger->owner )
        trigger_end(trigger, TORIRS_TRIGGER_ABANDONED, TORIRS_WAKE_ABANDONED);
    assert(!trigger->subs);
}

int
ToriRS_Trigger_Subscribers(struct ToriRS_Trigger const* trigger)
{
    int n = 0;

    assert(trigger);
    for( struct ToriRS_Task const* t = trigger->subs; t; t = t->park_next )
        n++;
    return n;
}

/* ---- clocks ------------------------------------------------------------- */

void
ToriRS_Clock_Init(
    struct ToriRS_Clock* clock,
    char const* name,
    uint32_t now)
{
    assert(clock);
    assert(!clock->head);
    clock->name = name;
    clock->now = now;
}

void
ToriRS_Clock_Advance(
    struct ToriRS_Clock* clock,
    uint32_t now)
{
    assert(clock);
    clock->now = now;
    while( clock->head && ToriRS_CycleReached(now, clock->head->park.due) )
        ToriRS_TaskWake(clock->head, TORIRS_WAKE_CYCLE);
}

void
ToriRS_Clock_Retire(struct ToriRS_Clock* clock)
{
    assert(clock);
    while( clock->head )
        ToriRS_TaskWake(clock->head, TORIRS_WAKE_CYCLE);
}

int
ToriRS_Clock_Parked(struct ToriRS_Clock const* clock)
{
    int n = 0;

    assert(clock);
    for( struct ToriRS_Task const* t = clock->head; t; t = t->park_next )
        n++;
    return n;
}

/* ---- a runner's state ---------------------------------------------------- */

void
ToriRS_TriggerState_Init(struct ToriRS_TriggerState* state)
{
    assert(state);
    memset(state, 0, sizeof(*state));
}

/* ---- counts ------------------------------------------------------------- */

static unsigned
count_bucket(int const* count)
{
    uintptr_t h = (uintptr_t)count;

    h ^= h >> 17;
    h *= 0x9E3779B1u;
    h ^= h >> 13;
    return (unsigned)(h & (COUNT_BUCKETS - 1));
}

void
ToriRS_CountDropped(
    struct ToriRS_TriggerState* state,
    int* count)
{
    struct ToriRS_Task* t;
    struct ToriRS_Task* next;

    assert(state);
    assert(count);
    for( t = state->count_bucket[count_bucket(count)]; t; t = next )
    {
        next = t->park_next;
        if( t->park.count != count )
            continue;
        assert(t->park.state == state);
        if( *count <= 0 || t->park.any )
            ToriRS_TaskWake(t, TORIRS_WAKE_COUNT);
    }
}

int
ToriRS_CountParked(struct ToriRS_TriggerState const* state)
{
    assert(state);
    return state->count_parked;
}

/* ---- parking ------------------------------------------------------------ */

/* The head pointer of the list `task` is (or will be) linked in. */
static struct ToriRS_Task**
park_list(struct ToriRS_Task const* task)
{
    if( task->park.on == TORIRS_PARK_TRIGGER )
        return &task->park.trigger->subs;
    if( task->park.on == TORIRS_PARK_CYCLE )
        return &task->park.clock->head;
    assert(task->park.on == TORIRS_PARK_COUNT);
    assert(task->park.state);
    return &task->park.state->count_bucket[count_bucket(task->park.count)];
}

static void
park_link_front(
    struct ToriRS_Task** head,
    struct ToriRS_Task* task)
{
    task->park_prev = NULL;
    task->park_next = *head;
    if( *head )
        (*head)->park_prev = task;
    *head = task;
}

/* Into the clock's list in due order, after every task due no later (so
 * tasks due on one cycle wake in the order they parked). */
static void
park_link_clock(
    struct ToriRS_Clock* clock,
    struct ToriRS_Task* task)
{
    struct ToriRS_Task* prev = NULL;
    struct ToriRS_Task* at = clock->head;

    while( at && ToriRS_CycleReached(task->park.due, at->park.due) )
    {
        prev = at;
        at = at->park_next;
    }
    task->park_prev = prev;
    task->park_next = at;
    if( at )
        at->park_prev = task;
    if( prev )
        prev->park_next = task;
    else
        clock->head = task;
}

static void
park_unlink(struct ToriRS_Task* task)
{
    struct ToriRS_Task** head = park_list(task);

    if( task->park_prev )
        task->park_prev->park_next = task->park_next;
    else
    {
        assert(*head == task);
        *head = task->park_next;
    }
    if( task->park_next )
        task->park_next->park_prev = task->park_prev;
    task->park_prev = NULL;
    task->park_next = NULL;
    if( task->park.on == TORIRS_PARK_COUNT )
        task->park.state->count_parked--;
    if( task->queue && task->queue->waited_for )
        task->park.state->waited = 0;
    task->parked = 0;
    memset(&task->park, 0, sizeof(task->park));
}

/* Append to `out` (bounded) and return the new length. */
static size_t
chain_put(
    char* out,
    size_t out_size,
    size_t len,
    char const* text)
{
    int n;

    if( len >= out_size )
        return len;
    n = snprintf(out + len, out_size - len, "%s", text);
    if( n < 0 )
        return len;
    return len + (size_t)n;
}

/* The task that waits for `task`: itself, or -- for a child run inline
 * (TASK_AWAIT_TASK), which is never parked -- the queued task running it, whose
 * park is the child's. */
static struct ToriRS_Task const*
waits_as(struct ToriRS_Task const* task)
{
    while( !task->parked && task->inline_parent )
        task = task->inline_parent;
    return task;
}

/* The next link of a chain: the task that owns the trigger `task` is parked
 * on (as the task that waits for that owner, waits_as), or NULL where the
 * chain bottoms out (not parked, parked on a count or a cycle, an unprimed
 * trigger, a job or an outside owner). */
static struct ToriRS_Task const*
chain_next(struct ToriRS_Task const* task)
{
    struct ToriRS_TriggerOwner const* owner;

    task = waits_as(task);
    if( !task->parked || task->park.on != TORIRS_PARK_TRIGGER )
        return NULL;
    owner = task->park.trigger->owner;
    if( !owner || owner->kind != TORIRS_OWNER_TASK )
        return NULL;
    return waits_as(owner->task);
}

int
ToriRS_TaskChainFormat(
    struct ToriRS_Task const* task,
    char* out,
    size_t out_size)
{
    char piece[192];
    size_t len = 0;
    int hops = 0;
    /* Floyd's tortoise: one link for every two the walk takes. Meeting it
     * again is a loop; nothing else ends the walk but the chain's bottom
     * (the text is bounded by `out`, not by how far the walk looks). */
    struct ToriRS_Task const* tortoise = task;

    assert(task);
    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    for( ;; )
    {
        struct ToriRS_TriggerOwner const* owner;

        if( !task->parked )
        {
            snprintf(piece, sizeof(piece), "%s (running)", task_name(task));
            chain_put(out, out_size, len, piece);
            return hops ? TORIRS_CHAIN_RUNNING : TORIRS_CHAIN_READY;
        }
        if( task->park.kind == TORIRS_TASK_WAIT_READ )
        {
            snprintf(piece, sizeof(piece), "%s (reading)", task_name(task));
            chain_put(out, out_size, len, piece);
            return TORIRS_CHAIN_READ;
        }
        if( task->park.on == TORIRS_PARK_COUNT )
        {
            snprintf(
                piece,
                sizeof(piece),
                "%s [%s] on a count of %d",
                task_name(task),
                ToriRS_TaskWaitName(task->park.kind),
                *task->park.count);
            chain_put(out, out_size, len, piece);
            return *task->park.count > 0 ? TORIRS_CHAIN_COUNT : TORIRS_CHAIN_UNSOUND;
        }
        if( task->park.on == TORIRS_PARK_CYCLE )
        {
            snprintf(
                piece,
                sizeof(piece),
                "%s [%s] on %s until cycle %u (now %u)",
                task_name(task),
                ToriRS_TaskWaitName(task->park.kind),
                task->park.clock->name ? task->park.clock->name : "a clock",
                (unsigned)task->park.due,
                (unsigned)task->park.clock->now);
            chain_put(out, out_size, len, piece);
            return TORIRS_CHAIN_CYCLE;
        }
        assert(task->park.on == TORIRS_PARK_TRIGGER);
        owner = task->park.trigger->owner;
        snprintf(
            piece,
            sizeof(piece),
            "%s [%s] on '%s'",
            task_name(task),
            ToriRS_TaskWaitName(task->park.kind),
            trigger_name(task->park.trigger));
        len = chain_put(out, out_size, len, piece);
        if( !owner )
        {
            chain_put(out, out_size, len, ", which is not primed");
            return TORIRS_CHAIN_UNSOUND;
        }
        if( owner->kind != TORIRS_OWNER_TASK )
        {
            snprintf(
                piece,
                sizeof(piece),
                " -> %s %s",
                owner->kind == TORIRS_OWNER_JOB ? "job" : "outside owner",
                ToriRS_TriggerOwner_Name(owner));
            chain_put(out, out_size, len, piece);
            return owner->kind == TORIRS_OWNER_JOB ? TORIRS_CHAIN_JOB : TORIRS_CHAIN_EXTERNAL;
        }
        len = chain_put(out, out_size, len, " -> ");
        task = owner->task;
        /* An owner run inline waits as the task running it. */
        while( !task->parked && task->inline_parent )
        {
            snprintf(piece, sizeof(piece), "%s, run inline by ", task_name(task));
            len = chain_put(out, out_size, len, piece);
            task = task->inline_parent;
        }
        /* A loop is refused when it is made; this is the backstop. */
        if( (++hops & 1) == 0 )
            tortoise = chain_next(tortoise);
        if( task == tortoise )
        {
            chain_put(out, out_size, len, "... (a loop)");
            return TORIRS_CHAIN_UNSOUND;
        }
    }
}

/* Would parking `waiter` on `trigger` close a loop? Walk the owners: a task
 * owner parked on a trigger leads to that trigger's owner. The walk ends at
 * the waiter (a loop), at the chain's bottom (none), or -- the backstop, for
 * a loop already standing below it -- where Floyd's tortoise is met again.
 * Never at a length: a long line of turns is a chain, not a loop. */
static int
closes_loop(
    struct ToriRS_Task const* waiter,
    struct ToriRS_Trigger const* trigger,
    int* at_count)
{
    struct ToriRS_Task const* hare;
    struct ToriRS_Task const* tortoise;

    *at_count = 0;
    if( !trigger->owner || trigger->owner->kind != TORIRS_OWNER_TASK )
        return 0;
    hare = waits_as(trigger->owner->task);
    tortoise = hare;
    for( ;; )
    {
        for( int i = 0; i < 2; i++ )
        {
            struct ToriRS_Task const* next;

            if( hare == waiter )
                return 1;
            next = chain_next(hare);
            if( !next )
            {
                /* The walk cannot see past a count (who is counted on it
                 * is not linked from it): the caller looks from the other
                 * end (loop_through_counts). */
                *at_count = hare->parked && hare->park.on == TORIRS_PARK_COUNT;
                return 0;
            }
            hare = next;
        }
        tortoise = chain_next(tortoise);
        if( hare == tortoise )
            return 1;
    }
}

/*
 * A LOOP THROUGH A COUNT. A task parked on a fan-out's join waits on every
 * task counted on it (ToriRS_Task::join), and nothing links a count to those:
 * the walk above stops there. So a loop with a count in it is looked for from
 * the other end -- the tasks that wait, link by link, on the one being
 * parked -- which every list here does link: the subscribers of each trigger
 * a task has primed (its own `ended` among them), and whoever is parked on
 * the count a task is counted on. The wait being made closes a loop when one
 * of those is what it waits on.
 *
 * Counts the assets table keeps (Assets_Await) are not followed: a loader
 * waits on reads and on other loaders, never on a task that awaits it, so no
 * loop runs through one.
 */
enum
{
    /* Held on the stack: what waits on one task is usually nothing. */
    WAITER_WALK_INLINE = 32,
};

struct WaiterWalk
{
    struct ToriRS_Task const** task;
    /* The index of the task each one waits on, for printing the loop. */
    int* via;
    int len;
    int cap;
    struct ToriRS_Task const* task_inline[WAITER_WALK_INLINE];
    int via_inline[WAITER_WALK_INLINE];
};

static void
walk_push(
    struct WaiterWalk* walk,
    struct ToriRS_Task const* task,
    int via)
{
    if( !walk->task )
    {
        walk->task = walk->task_inline;
        walk->via = walk->via_inline;
        walk->cap = WAITER_WALK_INLINE;
    }
    if( walk->len == walk->cap )
    {
        int const cap = walk->cap * 2;
        struct ToriRS_Task const** task_grown =
            ToriMem_Alloc(ToriMem_Process(), (size_t)cap * sizeof(*task_grown));
        int* via_grown = ToriMem_Alloc(ToriMem_Process(), (size_t)cap * sizeof(*via_grown));

        assert(task_grown);
        assert(via_grown);
        memcpy(task_grown, walk->task, (size_t)walk->len * sizeof(*task_grown));
        memcpy(via_grown, walk->via, (size_t)walk->len * sizeof(*via_grown));
        if( walk->task != walk->task_inline )
        {
            ToriMem_Free(ToriMem_Process(), walk->task);
            ToriMem_Free(ToriMem_Process(), walk->via);
        }
        walk->task = task_grown;
        walk->via = via_grown;
        walk->cap = cap;
    }
    walk->task[walk->len] = task;
    walk->via[walk->len] = via;
    walk->len++;
}

static int
walk_has(
    struct WaiterWalk const* walk,
    struct ToriRS_Task const* task)
{
    for( int i = 0; i < walk->len; i++ )
        if( walk->task[i] == task )
            return 1;
    return 0;
}

/* Walk what waits on `from`; the index of the first task `is_target` takes,
 * or -1. A subscriber waits on one trigger, so it is reached once; a task
 * parked on a count is reached from each task counted on it, so once is
 * checked for. */
static int
walk_waiters(
    struct ToriRS_TriggerState const* state,
    struct WaiterWalk* walk,
    struct ToriRS_Task const* from,
    struct ToriRS_Task const* target,
    int const* target_join)
{
    walk_push(walk, from, -1);
    for( int i = 0; i < walk->len; i++ )
    {
        struct ToriRS_Task const* t = walk->task[i];

        if( i > 0 && (t == target || (target_join && t->join == target_join)) )
            return i;
        /* What it primed, and what every child it runs inline primed: their
         * waiters wait on it. */
        for( struct ToriRS_Task const* in = t; in; in = in->inline_child )
            for( struct ToriRS_Trigger const* trig = in->owner.primed; trig; trig = trig->owner_next )
                for( struct ToriRS_Task const* sub = trig->subs; sub; sub = sub->park_next )
                    walk_push(walk, sub, i);
        if( t->join )
            for( struct ToriRS_Task const* p = state->count_bucket[count_bucket(t->join)]; p;
                 p = p->park_next )
                if( p->park.count == t->join && !walk_has(walk, p) )
                    walk_push(walk, p, i);
    }
    return -1;
}

/* One link of a loop: what a parked task waits on. */
static size_t
loop_link(
    char* out,
    size_t out_size,
    size_t len,
    struct ToriRS_Task const* task)
{
    char piece[192];

    if( task->park.on == TORIRS_PARK_COUNT )
        snprintf(
            piece,
            sizeof(piece),
            "%s [%s] on a count of %d",
            task_name(task),
            ToriRS_TaskWaitName(task->park.kind),
            *task->park.count);
    else
    {
        assert(task->park.on == TORIRS_PARK_TRIGGER);
        snprintf(
            piece,
            sizeof(piece),
            "%s [%s] on '%s'",
            task_name(task),
            ToriRS_TaskWaitName(task->park.kind),
            trigger_name(task->park.trigger));
    }
    len = chain_put(out, out_size, len, piece);
    return chain_put(out, out_size, len, " -> ");
}

/* Would `waiter`, parked as its `park` says, close a loop through a count?
 * Dies printing the loop if so: the waiter, what it waits on, and on round
 * to the waiter. `target`: the task owning the trigger it parks on; or, for
 * a park on a count, NULL and the count. */
static void
loop_through_counts(
    struct ToriRS_TriggerState const* state,
    struct ToriRS_Task const* waiter,
    struct ToriRS_Task const* target,
    int const* target_join)
{
    struct WaiterWalk walk;
    int at;

    walk.task = NULL;
    walk.via = NULL;
    walk.len = 0;
    walk.cap = 0;
    at = walk_waiters(state, &walk, waiter, target, target_join);

    if( at >= 0 )
    {
        char line[1024];
        char chain[768];
        size_t len = 0;

        chain[0] = '\0';
        len = loop_link(chain, sizeof(chain), len, waiter);
        for( int i = at; i > 0; i = walk.via[i] )
            len = loop_link(chain, sizeof(chain), len, walk.task[i]);
        len = chain_put(chain, sizeof(chain), len, task_name(waiter));
        (void)chain_put(chain, sizeof(chain), len, " ... (a loop)");
        snprintf(line, sizeof(line), "a wait closes a loop: %s", chain);
        ToriRS_TaskFatal(line);
    }
    if( walk.task != walk.task_inline )
    {
        ToriMem_Free(ToriMem_Process(), walk.task);
        ToriMem_Free(ToriMem_Process(), walk.via);
    }
}

/* ---- waited for ---------------------------------------------------------- */

static struct ToriRS_Task const*
queued_of(struct ToriRS_Task const* task)
{
    while( !task->queue && task->inline_parent )
        task = task->inline_parent;
    return task;
}

int
ToriRS_TaskWaited(struct ToriRS_Task const* task)
{
    assert(task);
    task = queued_of(task);
    return task->queue && task->waited != 0u && task->waited == task->queue->triggers->waited;
}

/* `task`, which is parked, is waited for: and so is what it is parked on. */
static void
mark_below(struct ToriRS_Task* task)
{
    struct ToriRS_WaitedHooks const* const hooks = &task->park.state->hooks;

    if( task->park.on == TORIRS_PARK_TRIGGER && task->park.trigger->owner->kind == TORIRS_OWNER_TASK )
        ToriRS_Waited_Mark(task->park.trigger->owner->task);
    if( task->park.on == TORIRS_PARK_COUNT && hooks->counted )
        hooks->counted(hooks->user, task->park.count);
    else if( hooks->parked && (task->park.kind == TORIRS_TASK_WAIT_READ || task->park.kind == TORIRS_TASK_WAIT_WORKER) )
        hooks->parked(hooks->user, task);
}

void
ToriRS_Waited_Mark(struct ToriRS_Task* task)
{
    struct ToriRS_TriggerState const* state;

    assert(task);
    task = (struct ToriRS_Task*)queued_of(task);
    /* One that a caller runs by hand is on no queue: it has its turn anyway. */
    if( !task->queue )
        return;
    state = task->queue->triggers;
    assert(state->waited != 0u);
    if( task->waited == state->waited )
        return;
    task->waited = state->waited;
    if( task->parked )
        mark_below(task);
    else
        ToriRS_TaskQueue_Ready(task->queue, task);
}

void
ToriRS_TaskPark(
    struct ToriRS_TriggerState* state,
    struct ToriRS_Task* task)
{
    char line[1024];
    char chain[768];
    int at_count = 0;

    assert(state);
    assert(task);
    assert(!task->parked);
    assert(task->park_req.on != TORIRS_PARK_NONE);
    assert(!task->park_req.state);
    task->park = task->park_req;
    task->park.state = state;
    memset(&task->park_req, 0, sizeof(task->park_req));
    if( task->park.on == TORIRS_PARK_TRIGGER )
    {
        struct ToriRS_Trigger* trigger = task->park.trigger;

        assert(trigger);
        if( !trigger->owner )
        {
            snprintf(
                line,
                sizeof(line),
                "%s awaited trigger '%s', which is not primed: nothing is coming that would fire it",
                task_name(task),
                trigger_name(trigger));
            ToriRS_TaskFatal(line);
        }
        if( closes_loop(task, trigger, &at_count) )
        {
            /* Park it, so the chain prints through it, then die. */
            task->parked = 1;
            park_link_front(&trigger->subs, task);
            (void)ToriRS_TaskChainFormat(task, chain, sizeof(chain));
            snprintf(line, sizeof(line), "a wait closes a loop: %s", chain);
            ToriRS_TaskFatal(line);
        }
        if( at_count )
            loop_through_counts(state, task, waits_as(trigger->owner->task), NULL);
        park_link_front(&trigger->subs, task);
    }
    else if( task->park.on == TORIRS_PARK_COUNT )
    {
        assert(task->park.count);
        assert(*task->park.count > 0);
        loop_through_counts(state, task, NULL, task->park.count);
        park_link_front(&state->count_bucket[count_bucket(task->park.count)], task);
        state->count_parked++;
    }
    else
    {
        assert(task->park.on == TORIRS_PARK_CYCLE);
        assert(task->park.clock);
        park_link_clock(task->park.clock, task);
    }
    task->parked = 1;
    /* On no queue: a task run by hand. */
    if( !task->queue )
        return;
    TaskReadyList_Take(&task->queue->ready, &task->ready);
    if( task->queue->waited_for )
    {
        if( ++state->waits == 0u )
            state->waits = 1u;
        state->waited = state->waits;
        task->waited = state->waited;
    }
    if( ToriRS_TaskWaited(task) )
        mark_below(task);
}

void
ToriRS_TaskWake(
    struct ToriRS_Task* task,
    int why)
{
    struct ToriRS_TriggerState* state;

    assert(task);
    assert(task->parked);
    state = task->park.state;
    assert(state);
    task->woken_from = task->park.kind;
    park_unlink(task);
    task->woke = why;
    state->wakes++;
    if( task->wakes_as && !task->cancelled )
        task->unit = (struct ToriRS_Unit){ .kind = task->wakes_as - 1, .amount = 1 };
    if( task->queue )
        ToriRS_TaskQueue_Ready(task->queue, task);
}

void
ToriRS_TaskCancel(struct ToriRS_Task* task)
{
    assert(task);
    task->cancelled = 1;
    memset(&task->unit, 0, sizeof(task->unit));
    if( task->parked )
        ToriRS_TaskWake(task, TORIRS_WAKE_ABANDONED);
    else if( task->queue && task->ready.listed )
        ToriRS_TaskQueue_Ready(task->queue, task);
}

void
ToriRS_TaskUnparkForFree(struct ToriRS_Task* task)
{
    assert(task);
    if( task->parked )
        park_unlink(task);
}

uint32_t
ToriRS_TaskWakes(struct ToriRS_TriggerState const* state)
{
    assert(state);
    return state->wakes;
}
