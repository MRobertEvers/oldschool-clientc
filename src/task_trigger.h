#ifndef SRC_TASK_TRIGGER_H
#define SRC_TASK_TRIGGER_H

/*
 * WHAT A TASK WAITS ON.
 *
 * A task that cannot go on parks. A parked task is not stepped: its queue
 * passes over it the way it passes over a task whose read is on the wire, and
 * it costs nothing per pump. It is made ready again by exactly one thing,
 * named when it parked:
 *
 *   a TRIGGER  a small named object a task parks on (it is then one of the
 *              trigger's SUBSCRIBERS). Waiting is legal only while the trigger
 *              is PRIMED: some OWNER -- a task, a job, or an outside party the
 *              client is waiting for -- has committed to firing it. FIRE
 *              moves every subscriber to ready and never runs one inline.
 *              An owner that ENDS with a trigger still primed has it fired
 *              for it, with the outcome ABANDONED (the one place a task is
 *              freed, task_free; a job's, ToriRS_TriggerOwner_End),
 *              so a primed trigger always fires. Every task carries one
 *              (ToriRS_Task::ended): primed when it is queued, fired when it is
 *              freed, however it ends.
 *   a COUNT    an int a fan-out or the assets table counts on (the join a
 *              task's siblings, or its awaited loads, decrement as they end):
 *              the decrement that takes it to zero makes the task ready
 *              (ToriRS_CountDropped). Not primed: something is counted on it,
 *              and every counted thing ends.
 *   a CYCLE    a clock (struct ToriRS_Clock): "not before cycle N". Not
 *              primed either: the clock is always impending. The owner of the
 *              clock advances it in one place, and that wakes every task that
 *              is due, in due order.
 *
 * There is no condition a parked task re-tests and no timeout: a wait ends
 * because something fired it. A wait that never ends is a bug upstream -- an
 * owner that never ends -- and "tasks never hang - that is just a game
 * crash" (the owner): every parked task names what it waits on and every
 * trigger its owner, so the chain can be printed down to the read, the cycle
 * or the running owner it bottoms out in (ToriRS_TaskChainFormat), and a wait
 * that would close a loop is caught when it is made, with the chain.
 *
 * A wait is ASKED FOR by the task (the macros in asyncio.h set its
 * `park_req`, then yield) and MADE by the queue that ran it
 * (ToriRS_TaskQueue_RunTask -> ToriRS_TaskPark): a child run inline by
 * TASK_AWAIT_TASK asks, its parent carries the request up, and the task the
 * queue sees is the one parked. That is the same route a render request and
 * a slice stop take.
 *
 * App-free, and no queue: a trigger knows its owner and its subscribers, a
 * subscriber knows its trigger, and that is all. The test is
 * game/test/task_trigger_test.c.
 *
 * NO PROCESS STATE. What is not a trigger's or a clock's own -- the tasks
 * parked on counts (found by the count's address), how many there are, and
 * how many wakes there have been -- is a RUNNER'S (struct
 * ToriRS_TriggerState): the game thread's queues share the App's, a worker
 * program will own its own, and a queue made alone (a test's) owns one. A
 * task parks in the state of the queue that ran it (ToriRS_TaskPark) and
 * remembers it there (ToriRS_ParkRequest::state) until it wakes; whoever
 * drops a count names the state its waiters parked in. Natively a worker is
 * a thread of the same process, so nothing here may be a global.
 */

#include <stddef.h>
#include <stdint.h>

struct ToriRS_Task;
struct ToriRS_Trigger;
struct ToriRS_TriggerState;

/* How a trigger last ended (ToriRS_Trigger::outcome). */
enum ToriRS_TriggerOutcome
{
    TORIRS_TRIGGER_NEVER = 0,
    /* Its owner fired it: what was coming has come. */
    TORIRS_TRIGGER_FIRED,
    /* Its owner ended without firing it, or a newer prime replaced this one,
     * or its storage is going away: what was coming will not come. */
    TORIRS_TRIGGER_ABANDONED,
};

/* Why a parked task was made ready (ToriRS_Task::woke): how its last wait
 * ended. The waiter re-checks what it waits for either way. */
enum ToriRS_TaskWake
{
    TORIRS_WAKE_NONE = 0,
    TORIRS_WAKE_FIRED,
    TORIRS_WAKE_ABANDONED,
    /* The count it waited on reached zero (or dropped, for an "any" wait). */
    TORIRS_WAKE_COUNT,
    /* Its cycle came. */
    TORIRS_WAKE_CYCLE,
};

/* What a parked task is parked on (ToriRS_ParkRequest::on). */
enum ToriRS_ParkOn
{
    TORIRS_PARK_NONE = 0,
    TORIRS_PARK_TRIGGER,
    TORIRS_PARK_COUNT,
    TORIRS_PARK_CYCLE,
};

/*
 * WHAT A PARKED TASK WAITS FOR, named for the trace (ToriRS_ParkRequest::
 * kind). Labels only -- what wakes it is `on` -- and a closed set:
 *
 *   ASSET    an asset load counted on the task's join (Assets_Await;
 *            TASK_AWAIT_ASSETS).
 *   JOIN     tasks it fanned out (Task_Spawn, TASK_AWAIT_TASKS).
 *   CYCLE    a client cycle (TASK_AWAIT_CYCLE).
 *   TRIGGER  any other trigger (TASK_AWAIT_TRIGGER): the trigger's name
 *            says which.
 *   WORKER   a part of a sealed task (CreateTask_Sealed,
 *            task/workers/task_workers.h). The trigger's owner is the outside
 *            party ("sealed task").
 *   FRAME    a frame it asked for (TASK_AWAIT_FRAME): the main queue's alone.
 *   READ     the answer to an ask at the door (TASK_AWAIT_READ, io/io_door.h).
 */
enum ToriRS_TaskWait
{
    TORIRS_TASK_WAIT_NONE = 0,
    TORIRS_TASK_WAIT_ASSET,
    TORIRS_TASK_WAIT_JOIN,
    TORIRS_TASK_WAIT_CYCLE,
    TORIRS_TASK_WAIT_TRIGGER,
    TORIRS_TASK_WAIT_WORKER,
    TORIRS_TASK_WAIT_FRAME,
    TORIRS_TASK_WAIT_READ,
};

char const*
ToriRS_TaskWaitName(int wait);

/* ---- owners ------------------------------------------------------------- */

enum ToriRS_OwnerKind
{
    TORIRS_OWNER_NONE = 0,
    /* A task (ToriRS_Task::owner): it ends when it is freed. */
    TORIRS_OWNER_TASK,
    /* A job (a view's rebuild, app_world_stream.h): it ends when its maker says. */
    TORIRS_OWNER_JOB,
    /* Something outside the client the client is waiting on -- the server's
     * next packet, the network -- standing as an owner with one end of its
     * own (a view that awaits its first scene ends when the view is
     * released). The bottom of a chain, like a read. */
    TORIRS_OWNER_EXTERNAL,
};

/*
 * Something with one end that commits to firing the triggers it primes. Zero
 * is "not yet an owner"; every field is the trigger layer's.
 */
struct ToriRS_TriggerOwner
{
    int kind;
    /* A job's or an outside owner's name; a task's is the task's. */
    char const* name;
    /* TORIRS_OWNER_TASK: the task. */
    struct ToriRS_Task* task;
    /* The triggers it has primed and not fired, through
     * ToriRS_Trigger::owner_next. */
    struct ToriRS_Trigger* primed;
};

/* A job or an outside party as an owner (a task is made one by
 * ToriRS_TaskOwner, asyncio.h). `name` is borrowed for the owner's life. */
void
ToriRS_TriggerOwner_Init(
    struct ToriRS_TriggerOwner* owner,
    int kind,
    char const* name);

/* The owner's name: its task's, or the one it was given. */
char const*
ToriRS_TriggerOwner_Name(struct ToriRS_TriggerOwner const* owner);

/*
 * THE OWNER ENDS. Every trigger it still has primed fires with the outcome
 * ABANDONED. `completed`: the owner ran to its end (a task that reached
 * PT_END or PT_EXIT, a job that committed) rather than being cancelled or
 * dropped -- a completed owner with a trigger still primed forgot to fire
 * it, which asserts in a debug build and prints one line naming the trigger
 * and the owner otherwise. An owner that was cancelled or dropped abandoning
 * is normal. Accepts an owner that never primed anything.
 */
void
ToriRS_TriggerOwner_End(
    struct ToriRS_TriggerOwner* owner,
    int completed);

/* ---- triggers ----------------------------------------------------------- */

struct ToriRS_Trigger
{
    /* What it is, for the chain (a literal or storage that outlives it). */
    char const* name;
    /* While primed: who will fire it. NULL: not primed. */
    struct ToriRS_TriggerOwner* owner;
    struct ToriRS_Trigger* owner_prev;
    struct ToriRS_Trigger* owner_next;
    /* The tasks parked on it, through ToriRS_Task::park_next. */
    struct ToriRS_Task* subs;
    /* How it last ended, and how many times it has. */
    int outcome;
    uint32_t ends;
};

/* An unprimed trigger named `name` (borrowed). Zeroed storage is an unprimed
 * trigger too; this only names it. */
void
ToriRS_Trigger_Init(
    struct ToriRS_Trigger* trigger,
    char const* name);

/*
 * PRIME: `owner` commits to firing `trigger`. Both required. A trigger primed
 * by a DIFFERENT owner is abandoned first (its subscribers wake ABANDONED,
 * find it primed again, and wait again: a second rebuild started while the
 * first was pending). The same owner priming it twice is a bug and aborts.
 */
void
ToriRS_Trigger_Prime(
    struct ToriRS_Trigger* trigger,
    struct ToriRS_TriggerOwner* owner);

/* Is it primed: is something coming that will fire it? */
int
ToriRS_Trigger_Primed(struct ToriRS_Trigger const* trigger);

/*
 * PASS IT ON: `owner` commits to firing the primed `trigger` in the place of
 * whoever had. Nobody is woken: what its subscribers wait for is still coming.
 */
void
ToriRS_Trigger_Pass(
    struct ToriRS_Trigger* trigger,
    struct ToriRS_TriggerOwner* owner);

/*
 * FIRE: requires primed. Records FIRED, unprimes, and moves every subscriber
 * to ready (ToriRS_TaskWakes counts each). Never runs a subscriber: its own
 * queue runs it at that queue's next pass.
 */
void
ToriRS_Trigger_Fire(struct ToriRS_Trigger* trigger);

/* Fire it if it is primed, whoever primed it: for a trigger that mirrors a
 * state (the boot's "built" mirrors the client phase). */
void
ToriRS_Trigger_FireIfPrimed(struct ToriRS_Trigger* trigger);

/* How its last end went (enum ToriRS_TriggerOutcome). */
int
ToriRS_Trigger_Outcome(struct ToriRS_Trigger const* trigger);

/*
 * Its storage is going away: if primed, abandon it (its subscribers wake
 * ABANDONED). The deallocator's half: accepts a trigger never primed. The
 * trigger is always storage embedded in its owner, so it is never NULL.
 */
void
ToriRS_Trigger_Retire(struct ToriRS_Trigger* trigger);

/* How many tasks are parked on it. Diagnostics and tests. */
int
ToriRS_Trigger_Subscribers(struct ToriRS_Trigger const* trigger);

/* ---- clocks ------------------------------------------------------------- */

/*
 * A clock tasks park on until a due cycle: a list ordered by due cycle, woken
 * by its owner advancing it in one place. `now` is the last cycle it was
 * advanced to. Zeroed storage is a clock at cycle 0 named nothing.
 */
struct ToriRS_Clock
{
    char const* name;
    uint32_t now;
    /* Parked tasks, earliest due first, through ToriRS_Task::park_next. */
    struct ToriRS_Task* head;
};

void
ToriRS_Clock_Init(
    struct ToriRS_Clock* clock,
    char const* name,
    uint32_t now);

/* Has `now` reached `due`? A signed difference, so it holds across the wrap
 * of a 32-bit cycle count. */
static inline int
ToriRS_CycleReached(
    uint32_t now,
    uint32_t due)
{
    return (int32_t)(now - due) >= 0;
}

/* The clock reads `now`: every task due by then is made ready, earliest due
 * first. The one call that moves a clock. */
void
ToriRS_Clock_Advance(
    struct ToriRS_Clock* clock,
    uint32_t now);

/* The clock's storage is going away: every task parked on it is made ready
 * (it re-checks, and finds the clock gone, or its cycle come). */
void
ToriRS_Clock_Retire(struct ToriRS_Clock* clock);

/* How many tasks are parked on it. */
int
ToriRS_Clock_Parked(struct ToriRS_Clock const* clock);

/* ---- a runner's state ---------------------------------------------------- */

#define TORIRS_TRIGGER_COUNT_BUCKETS 256

/*
 * WAITED FOR: what the head of the main queue (ToriRS_TaskQueue_SetWaitedFor) waits for,
 * and what that waits for, down to a read or a sealed task. While it waits, each of them
 * has the mark: it goes before the rest of its queue and no unit of it is asked for.
 *
 * The mark is put down the chain when the head parks, and further when a task that has
 * it parks. It is the number of the head's wait, so when the head goes on nobody has it any
 * more, and nothing is walked to take it off.
 *
 * It is for control, what the main queue does next, and not an order of importance.
 */
struct ToriRS_WaitedHooks
{
    /* A task that is waited for is parked on `count`: ToriRS_Waited_Mark for each that
     * lowers it. Only the owner of the queues, and of tables that count, knows them. */
    void (*counted)(
        void* user,
        int const* count);
    /* `task`, which is waited for, is parked on a read or on another thread's work. */
    void (*parked)(
        void* user,
        struct ToriRS_Task* task);
    void* user;
};

/*
 * What the trigger layer keeps for ONE RUNNER: the queues that run on one
 * thread and wait on each other's counts (the App's main, load and
 * later queues; a worker's library's; a test's queue). Owned by whoever
 * owns those queues, in its own storage; zeroed storage is an empty state.
 * A task on one runner never waits on a count, trigger or clock of another.
 */
struct ToriRS_TriggerState
{
    /* The tasks parked on counts, by the count's address, hashed, through
     * ToriRS_Task::park_next. */
    struct ToriRS_Task* count_bucket[TORIRS_TRIGGER_COUNT_BUCKETS];
    int count_parked;
    /* How many tasks have been made ready since the state was made
     * (ToriRS_TaskWakes). */
    uint32_t wakes;
    /* The wait under way of the queue that nobody may keep waiting, a number of its own;
     * 0: its head does not wait. And the last such number. */
    uint32_t waited;
    uint32_t waits;
    struct ToriRS_WaitedHooks hooks;
};

/* An empty state. */
void
ToriRS_TriggerState_Init(struct ToriRS_TriggerState* state);

/* ---- counts ------------------------------------------------------------- */

/*
 * `*count` (a join) was just decremented, or zeroed: a task parked on it
 * until zero is made ready if it now is, and one parked on any drop is made
 * ready either way. The one call every place that lowers a join makes (the
 * queue's end of a sibling, the assets table's end of a load, a detach).
 * `state` is the runner's the count's waiters parked in (the queue's,
 * ToriRS_TaskQueue_Triggers; the assets table's, Assets_New).
 */
void
ToriRS_CountDropped(
    struct ToriRS_TriggerState* state,
    int* count);

/* How many tasks are parked on counts in `state`. Diagnostics and tests. */
int
ToriRS_CountParked(struct ToriRS_TriggerState const* state);

/* ---- parking (the queue's half; the macros are in asyncio.h) ------------- */

/* One wait: what a task asks to be parked on (ToriRS_Task::park_req, for the
 * step that just ended) and, once parked, what it is parked on
 * (ToriRS_Task::park). */
struct ToriRS_ParkRequest
{
    /* enum ToriRS_ParkOn; NONE: no wait asked for. */
    int on;
    /* enum ToriRS_TaskWait: what it is for, in the trace. */
    int kind;
    struct ToriRS_Trigger* trigger;
    int* count;
    /* A count wait made ready by any drop, not only by zero (a boot bar
     * that moves as each load lands). */
    int any;
    struct ToriRS_Clock* clock;
    uint32_t due;
    /* Once parked: the runner's state it is parked in (ToriRS_TaskPark's
     * `state`), where its wake is counted and a count wait is linked. Never
     * set by the request. */
    struct ToriRS_TriggerState* state;
};

/* Park `task` on what its `park_req` names, in `state` (the runner of the
 * queue that ran it: ToriRS_TaskQueue_RunTask, after a run that asked). A
 * trigger must be primed (or this aborts, naming the trigger and the task),
 * and the wait must not close a loop (or this aborts with the chain). */
void
ToriRS_TaskPark(
    struct ToriRS_TriggerState* state,
    struct ToriRS_Task* task);

/* Make a parked `task` ready: unlink it from what it waits on and record
 * why. Counted in the state it parked in. */
void
ToriRS_TaskWake(
    struct ToriRS_Task* task,
    int why);

/* `task` is wanted no more: a wait it is in ends now, none begins, and its body, which
 * looks at `cancelled`, ends at its next turn. No unit of it is asked for. */
void
ToriRS_TaskCancel(struct ToriRS_Task* task);

/* A parked task is being freed: unlink it, waking nothing. */
void
ToriRS_TaskUnparkForFree(struct ToriRS_Task* task);

/* Is `task`, or the queued one it runs inline in, waited for? */
int
ToriRS_TaskWaited(struct ToriRS_Task const* task);

/* `task` is waited for, and so is all that it waits for. */
void
ToriRS_Waited_Mark(struct ToriRS_Task* task);

/* How many tasks parked in `state` have been made ready since it was made. A
 * runner's owner compares it across a pump to know a wake left ready work
 * behind (App_AsyncRunnable): a fire never runs its subscribers, so something
 * must say they are ready. */
uint32_t
ToriRS_TaskWakes(struct ToriRS_TriggerState const* state);

/*
 * The chain below a parked task: what it is parked on, that trigger's owner,
 * what THAT is parked on, and so on, down to what it bottoms out in -- a
 * read, a count, a cycle, a running owner, a job, an outside owner.
 * Writes one line into `out`; returns how it bottoms out (enum
 * ToriRS_ChainEnd).
 */
enum ToriRS_ChainEnd
{
    /* Not parked. */
    TORIRS_CHAIN_READY = 0,
    TORIRS_CHAIN_READ,
    TORIRS_CHAIN_COUNT,
    TORIRS_CHAIN_CYCLE,
    /* A task owner that is neither parked nor reading: it is running, or
     * ready to. */
    TORIRS_CHAIN_RUNNING,
    TORIRS_CHAIN_JOB,
    TORIRS_CHAIN_EXTERNAL,
    /* Cannot happen by construction; the strict audit aborts on it. */
    TORIRS_CHAIN_UNSOUND,
};

int
ToriRS_TaskChainFormat(
    struct ToriRS_Task const* task,
    char* out,
    size_t out_size);

/* Print a fatal line and abort, in every build: a wait that could only hang
 * (an unprimed trigger, a loop) is a crash, not a state to carry on in. */
void
ToriRS_TaskFatal(char const* line);

#endif /* SRC_TASK_TRIGGER_H */
