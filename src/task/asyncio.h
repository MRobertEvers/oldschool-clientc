#ifndef ASYNCIO_H
#define ASYNCIO_H

#define MINIPT_ENABLE_USER_PTR 1
#include "io/io_door.h"
#include "ledger/ledger.h"
#include "ledger/ledger_kinds.h"
#include "mem/torirs_mem.h"
#include "task/task_ready.h"
#include "task/task_step.h"
#include <3rd/minipt.h>

#include "task/task_profiling.h"
#include "task/task_trigger.h"

#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 * Tasks and the reads they make.
 *
 * A task is a protothread on a queue. When it needs bytes it asks for them at the
 * door (io/io_door.h), in an ask it owns, and waits. Whatever it waits for, the
 * answer to a read, a trigger of another task's, a count, a cycle, it PARKS on
 * (`ToriRS_Task::parked`, task_trigger.h), and is not stepped until that wakes it.
 * Nothing is polled.
 *
 * Everything else -- a child run inline, a fan-out of siblings, a request to
 * have the screen drawn -- is composition over that.
 */


/*
 * A step (struct ToriRS_TaskVTable, `step`; task/task_step.h) of a queue's task:
 *
 *   MORE   `ToriRS_Task::unit` names its next unit of work, and whoever steps the
 *          task asks whether that fits before it does (TASK_YIELD_BEFORE); if it
 *          names none, it is stepped again in the next pass.
 *   WAIT   for what it asked to be parked on (`park_req`; task_trigger.h). A frame
 *          to be shown first is one of the things to wait for (TASK_AWAIT_FRAME).
 *   DONE   by PT_END or by PT_EXIT.
 */
_Static_assert(TORIRS_STEP_WAIT == PT_WAITING, "a body between PT_BEGIN and PT_END is a step");
_Static_assert(TORIRS_STEP_MORE == PT_YIELDED, "a body between PT_BEGIN and PT_END is a step");
_Static_assert(TORIRS_STEP_DONE == PT_ENDED, "a body between PT_BEGIN and PT_END is a step");

/*
 * A FRAME ASKED FOR, and what is to be on it (TASK_AWAIT_FRAME).
 *
 * The render step cannot guess: during boot there is no tree to draw, and
 * once there is one, drawing it is wrong until the assets behind it have
 * landed. So the task that knows what stage it is at says what to draw and
 * what to say, and the frame loop obeys rather than deciding.
 *
 * One per pass, so one per runner. The task waits on `shown`, primed while a
 * frame is owed and fired once one was shown (TaskRunner_RenderShown). What
 * was asked for stays until the next request replaces it: the boot bar is drawn
 * from it in every frame, long after the task that asked has gone on or ended,
 * which is why the words are a copy.
 */
enum ToriRS_RenderIntent
{
    /** Nothing asked for; the frame loop draws whatever it would anyway. */
    TORIRS_RENDER_NONE = 0,
    /** The startup bar, for work that runs before any asset exists. */
    TORIRS_RENDER_BOOT_BAR,
    /** The title tree, for work that runs behind an already-built screen. */
    TORIRS_RENDER_TITLE
};

struct ToriRS_FrameAsk
{
    int intent;
    /** 0..100, or -1 for a screen that carries no bar. */
    int percent;
    char caption[128];
    struct ToriRS_Trigger shown;
    /* Who fires it: the frame loop, which no task is. */
    struct ToriRS_TriggerOwner owner;
};

/* A unit of work: what it is and how large (ledger/ledger_kinds.h). */
struct ToriRS_Unit
{
    int kind;
    /* 0: no unit. */
    uint32_t amount;
};

struct ToriRS_TaskVTable;

struct ToriRS_Task
{
    struct ToriRS_TaskVTable const* vtable;
    char name[32];

    /* The task's own lifetime group: an arena under the TASKS pool, made on
     * the first ToriRS_TaskMem() and ended by task_free after the vtable's
     * free has run. NULL for a task that never allocated from it. Lives
     * outside the task struct so the vtable may free the struct itself. */
    struct ToriMem_Group* mem;

    /* The wait the yield that just happened asked for (task_trigger.h): set
     * by the park macros below, cleared on every resume, and carried up from
     * an awaited child (TASK_AWAIT_TASK): the runner never sees a child, so the
     * task the runner sees is the one parked. The queue makes the wait
     * (ToriRS_TaskQueue_RunTask -> ToriRS_TaskPark). */
    struct ToriRS_ParkRequest park_req;
    /* Parked: on `park`, linked through park_prev / park_next into the list
     * of what it waits on. The runner never comes to a parked task: a queued
     * one is in its queue's list of the ready exactly while it is not parked. */
    int parked;
    struct TaskReady ready;
    /* The main queue's wait for which it is waited for (task_trigger.h), or an old one. */
    uint32_t waited;
    struct ToriRS_ParkRequest park;
    struct ToriRS_Task* park_prev;
    struct ToriRS_Task* park_next;
    /* How its last wait ended (enum ToriRS_TaskWake). Not cleared on resume:
     * the macro that parked reads it after the yield, and an awaiting parent
     * hands it down to the child that asked (TASK_AWAIT_TASK). */
    int woke;
    /* What its last wait was for (enum ToriRS_TaskWait), from the wake to its next
     * step: a task woken by the answer to a read is one TaskRunner_StepLanded runs. */
    int woken_from;
    /* This task as an owner of triggers (ToriRS_TaskOwner), and the trigger
     * that says it has ENDED: primed when the task is queued
     * (ToriRS_TaskQueue_Add), fired when it is freed (task_free), however it
     * ends. A join on it, or the turn behind it, is a wait on this. */
    struct ToriRS_TriggerOwner owner;
    struct ToriRS_Trigger ended;
    /* It ran to its end (PT_END or PT_EXIT), as opposed to being dropped by
     * a cancel or a queue freed whole: an owner that completed with a
     * trigger still primed forgot to fire it. */
    int completed;

    /* What it goes on with, for a step that answered MORE before a unit of work
     * (TASK_YIELD_BEFORE): asked for by whoever steps the task, in this pass or
     * in a later one, before the step that does it. Cleared on every step and
     * carried up from an awaited child, exactly like `park_req`. */
    struct ToriRS_Unit unit;

    /*
     * How many of its reads, and of those of every child it awaited, came back NOT
     * RESIDENT (TORIRS_IO_ERR_NOT_RESIDENT), or were learned to be so from an
     * awaited asset (ToriRS_TaskNotResident). For its whole life: the task that
     * stands for a load (AssetLoadTask) reads it when its child has ended, and
     * passes the outcome up unchanged (Assets_NotResident). 0 wherever the executor
     * fetches.
     */
    int not_resident;

    /*
     * The fan-out this task belongs to, or NULL.
     *
     * A task queued as a SIBLING on another task's behalf (Task_Spawn)
     * carries a pointer to that task's outstanding count, and the queue
     * decrements it when this task ends -- however it ends. That is what lets
     * the parent wait for "every load I queued has finished" (TASK_AWAIT_TASKS)
     * rather than for "every record I asked for is resident", which a record
     * the cache cannot serve never satisfies.
     *
     * The count lives in the parent, and the parent must outlive its siblings.
     * It does by construction: it is parked on the count reaching zero, and a
     * queue freed whole (ToriRS_TaskQueue_Free) frees without decrementing. A
     * parent cancelled early detaches them first (Task_DropSpawned).
     */
    int* join;
    /*
     * The task that awaits this one through `join` (Task_Spawn, Task_SpawnOn),
     * or NULL: a sibling counted on no task
     * (ToriRS_TaskQueue_AddParallelPoolSubTask), or one whose parent let it go
     * (ToriRS_TaskQueue_DetachJoin clears both). With `inline_parent` it is
     * the whole of "who awaits whom": TaskRunner_PrintTree walks the two.
     */
    struct ToriRS_Task* join_parent;

    /*
     * The queue this task was added to (ToriRS_TaskQueue_Add), for as long as
     * it lives: unlinking it frees it, so the pointer is never stale while
     * the task can be read. NULL for a child run inline (TASK_AWAIT_TASK), which
     * is on no queue: its queue is its inline parent's (Task_QueueOf).
     */
    struct ToriRS_TaskQueue* queue;

    /* Telemetry only (task_runner_telemetry.h): reads issued back to back by
     * this task, each resumed on the previous one landing; and its row in a
     * runner's table, resolved by name once per runner (0: not yet, -1: the
     * table was full). A task is made zeroed, so a new one resolves afresh. */
    int read_chain;
    void const* telem_rows;
    int telem_row;

    /* Its number among the tasks posted on its queue (TaskRunner_Post); 0 for
     * one added another way. */
    uint64_t number;

    /* ToriRS_TaskCancel: every wait of it has ended, and the body, which looks after
     * each, goes no further. */
    uint8_t cancelled;
    /* What it goes on with when it is woken (ToriRS_ReadyRow of the kind), so that the
     * unit is asked for before its turn: a landing's. 0: it says so itself. */
    uint8_t wakes_as;

    /* A later SAVE (App_WorkLaterSave): its owner finishes it at exit
     * (App_WorkLaterSavesFinish) rather than dropping it with the queue. */
    uint8_t finish_at_exit;
    /* Its owner is no task, looks whether it is done, and is asked itself: the world
     * stream for its zones (App_WorldSettled). So it is not what "is the client still
     * loading?" means (app/work/app_work_left.c). */
    uint8_t owner_answers;

    struct ToriRS_Task* next;
    struct ToriRS_Task* prev;

    /* The child this task is running inline (TASK_AWAIT_TASK: the one in its
     * pt's `user`), from the await that made it to the step it ends in. No
     * queue holds such a child, so a task freed mid-await -- a queue freed
     * whole at client exit, the task parked on the child's behalf -- frees it
     * here (task_free), with whatever it holds. */
    struct ToriRS_Task* inline_child;
    /* The reverse link: the task running this one inline, while it does. A
     * child run inline is never parked itself -- its parent is parked on its
     * behalf -- so a wait chain that reaches a trigger this child owns goes
     * on through the parent (task_trigger.c), or a loop through it would
     * hang unseen. */
    struct ToriRS_Task* inline_parent;
};

/*
 * How long the pass a task is running in may last.
 *
 * Most queues have no such limit: they are drained to a fixed point, and a
 * task on them never sees one (`deadline_us` 0). A queue that nothing in the
 * frame waits on is instead given time -- a slice -- and a long task on it says
 * what it would do next (TASK_YIELD_BEFORE), which is done if it fits here.
 *
 * The clock is the queue's, not the platform's, so a test can drive it.
 * Times are microseconds on that clock.
 */
struct ToriRS_Slice
{
    uint64_t (*now_us)(void* ud);
    void* now_ud;
    /** 0: this pass has no limit. */
    uint64_t deadline_us;
    /** CLOSED: a pass in which tasks only begin (TaskRunner_RunNew). No unit fits, and
     *  every wait waits, also for what is here: for this, which fires when a pass may
     *  land something again. NULL: it is open. */
    struct ToriRS_Trigger* closed;
    /** The deadline has been seen to pass; sticky for the rest of the pass. */
    int spent;
    /**
     * This pass's queue is the one that is time-sliced: the later
     * queue (or a runner with no role, a test's). Set by the runner for the
     * pass it gives a deadline (TaskRunner_StepUntil), and by nothing else.
     *
     * Only the later queue is given a slice (the frame contract, app_work.h).
     * On any other every unit fits.
     */
    int sliced;
    /**
     * While set, the slice is the frame ledger's (ledger/ledger.h): "may the
     * next unit start" is asked of it, unit by unit, with what the unit is,
     * and the deadline above does not decide. The owner's, for a pass
     * (TaskRunner::ledger).
     */
    struct Ledger* ledger;
    /** The kinds the ledger refused in this pump of the queue (kind k is bit k): a
     *  refusal is the kind's, so no other task's unit of it is asked for. */
    uint32_t refused;
    /**
     * The unit meter of a sliced pass (TaskRunnerProf::unit_limit_us): a
     * slice can be overrun by as much work as a task does between two asks
     * of "is the slice over?". Measurement only (task_profiling.h).
     */
    struct TaskSliceProf prof;
};

/** Is this pass one in which a unit may not fit? Not one without a limit, nor
 *  one of a queue that is not time-sliced (`sliced`): there no unit is asked
 *  for and no clock is read. */
static inline int
ToriRS_SliceLimited(struct ToriRS_Slice const* slice)
{
    assert(slice != NULL);
    return slice->closed || (slice->deadline_us != 0 && slice->sliced);
}

/** Is there no time left for anything? */
static inline int
ToriRS_SliceOver(struct ToriRS_Slice* slice)
{
    if( !ToriRS_SliceLimited(slice) )
        return 0;
    if( slice->closed )
        return 1;
    if( slice->ledger )
        return Ledger_Over(slice->ledger);
    if( !slice->spent )
    {
        assert(slice->now_us);
        slice->spent = slice->now_us(slice->now_ud) >= slice->deadline_us;
    }
    return slice->spent;
}

/** May `amount` of `kind` (ledger/ledger_kinds.h) start now? A ledger's no is the
 *  kind's, for the rest of the pump: were a smaller one let through after it, a large one
 *  would starve behind them. Without a ledger the slice's deadline says, for all alike. */
static inline int
ToriRS_SliceFits(
    struct ToriRS_Slice* slice,
    int kind,
    uint32_t amount)
{
    if( !ToriRS_SliceLimited(slice) )
        return 1;
    TaskProf_SliceAsk(&slice->prof);
    if( !slice->ledger )
        return !ToriRS_SliceOver(slice);
    assert(kind >= 0);
    assert(kind < 32);
    if( !(slice->refused >> kind & 1u) && Ledger_Ask(slice->ledger, kind, amount, 0) )
        return 1;
    slice->refused |= 1u << kind;
    return 0;
}

/** The same for a unit that can be cut (Ledger_AskUpTo): how much of `least` to
 *  `most` may be done, 0 for none. Without a ledger it is all or nothing. */
static inline uint32_t
ToriRS_SliceAllows(
    struct ToriRS_Slice* slice,
    int kind,
    uint32_t least,
    uint32_t most)
{
    uint32_t allowed = 0u;

    if( !ToriRS_SliceLimited(slice) )
        return most;
    TaskProf_SliceAsk(&slice->prof);
    if( !slice->ledger )
        return ToriRS_SliceOver(slice) ? 0u : most;
    assert(kind >= 0);
    assert(kind < 32);
    if( !(slice->refused >> kind & 1u) )
        allowed = Ledger_AskUpTo(slice->ledger, kind, least, most, 0);
    if( allowed == 0u )
        slice->refused |= 1u << kind;
    return allowed;
}

/*
 * What a step is given: how long its pass may last, where a frame is asked for, and
 * the door. The queue's, not a pass's.
 */
struct ToriRS_Pass
{
    /** The queue's time limit for the pass in progress (none on most). */
    struct ToriRS_Slice slice;
    /** The frame a task of this queue asked for. The main queue's alone. */
    struct ToriRS_FrameAsk frame;
    /** Where reads are asked for: its own, or one that the queues of one executor
     *  share (ToriRS_Pass_ShareDoor). */
    struct ToriRS_IODoor* door;
    int door_shared;
};

struct ToriRS_TaskVTable
{
    enum ToriRS_TaskStep (*step)(
        struct ToriRS_Task* task,
        struct ToriRS_Pass* pass);
    void (*free)(struct ToriRS_Task* task);
};

struct ToriRS_TaskQueue
{
    struct ToriRS_Task* head;
    struct ToriRS_Task* tail;
    int count;
    /* Those of them that are not parked, in rows by the unit they go on with. */
    struct TaskReadyList ready;
    /* The sealed tasks that are ready on this thread (task/task_loop.h), in the same rows
     * and of the same count of ages: they are on no queue, and have their turns among the
     * tasks of this one. NULL: it has none. */
    struct TaskReadyList* sealed;
    /* One turn of `place`, which is in it: units for as long as they fit. MORE: it is there
     * still, and `*refused` is 1 when that is for want of time. */
    enum ToriRS_TaskStep (*sealed_turn)(
        void* user,
        struct TaskReady* place,
        struct ToriRS_Slice* slice,
        int owed,
        int* refused);
    void* sealed_user;
    /*
     * Where the children a task on this queue AWAITS go (Task_Spawn): set
     * once by the queue's owner (ToriRS_TaskQueue_SetChildren), NULL for "on
     * this queue itself". The client's main queue names the load queue,
     * because its head runs alone and its children must run beside it; the
     * load and later queues keep theirs (app/work/app_work_init.c).
     */
    struct ToriRS_TaskQueue* children;
    /*
     * The LATER queue: nothing on the main
     * queue awaits a task on it, and it is given time rather than drained. Set once by
     * the queue's owner (ToriRS_TaskQueue_SetLater; the client's
     * later queue, App_Init). A main-queue task never waits for a
     * trigger one owns (Task_OnLaterQueue, task_runner.h).
     */
    int later;
    /* Nobody may keep the head of it waiting: what it waits for is marked
     * (task_trigger.h, WAITED FOR). The main queue. */
    int waited_for;
    /*
     * The RUNNER'S trigger state (task_trigger.h, struct ToriRS_TriggerState)
     * a task this queue runs parks in, and the one a sibling's end on this
     * queue drops its join in. Never NULL. A queue made alone points at its
     * own (`own_triggers`: a test's queue is its own runner); the queues of
     * one runner -- the App's three -- are pointed at one state by their
     * owner (ToriRS_TaskQueue_SetTriggers), because a task on one waits on
     * counts the others drop.
     */
    struct ToriRS_TriggerState* triggers;
    struct ToriRS_TriggerState own_triggers;
};

_Static_assert(LEDGER_KIND_COUNT < TASK_READY_WAITED, "a row for each kind, for none and for the waited");

/* The row of those that go on with a unit of `kind`. */
static inline int
ToriRS_ReadyRow(int kind)
{
    assert(kind >= 0);
    assert(kind < LEDGER_KIND_COUNT);
    return kind + 1;
}

/* `task`, which is on `queue` and not parked, is where it is to be among the ready: in
 * the row of the unit that it named, or, on a queue that is sliced, in that of those
 * that are waited for. */
static inline void
ToriRS_TaskQueue_Ready(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Task* task)
{
    int row;

    assert(queue);
    assert(task);
    assert(!task->parked);
    row = task->unit.amount > 0 && task->unit.kind != LEDGER_NO_KIND ? ToriRS_ReadyRow(task->unit.kind) : 0;
    if( queue->later && ToriRS_TaskWaited(task) )
        row = TASK_READY_WAITED;
    if( task->ready.listed && task->ready.row == row )
        return;
    if( task->ready.listed )
        TaskReadyList_Take(&queue->ready, &task->ready);
    TaskReadyList_Put(&queue->ready, &task->ready, row);
}

/* Could a sealed task have a turn on it at once? Whoever asks whether there is work left
 * by going through the queue asks this beside it: such a task is on no queue. */
static inline int
ToriRS_TaskQueue_SealedReady(struct ToriRS_TaskQueue const* queue)
{
    assert(queue);
    return queue->sealed && queue->sealed->count > 0;
}

/* Has it nothing to run, now or later? */
static inline int
ToriRS_TaskQueue_Empty(struct ToriRS_TaskQueue const* queue)
{
    assert(queue);
    return !queue->head && !ToriRS_TaskQueue_SealedReady(queue);
}

/* Every ready task of the queue's own: the one after `task` (NULL: the first), or NULL. */
static inline struct ToriRS_Task*
ToriRS_TaskQueue_EachReady(
    struct ToriRS_TaskQueue const* queue,
    struct ToriRS_Task const* task)
{
    struct TaskReady* place;

    assert(queue);
    place = TaskReadyList_Each(&queue->ready, task ? &task->ready : NULL);
    return place ? TASK_READY_OF(place, struct ToriRS_Task, ready) : NULL;
}

static inline void
task_free(struct ToriRS_Task* task)
{
    assert(task != NULL);
    /*
     * THE ONE PLACE A TASK ENDS, for the trigger layer: a parked task leaves
     * what it waits on; its `ended` trigger fires (it was primed when the
     * task was queued, and every waiter on it -- a join, the turn behind it
     * -- is made ready); and every other trigger it still has primed is
     * abandoned (task_trigger.h, ToriRS_TriggerOwner_End: one it ran to its
     * end without firing is a bug). Before the vtable's free, which frees the
     * struct these live in.
     */
    ToriRS_TaskUnparkForFree(task);
    /* Inside it, so first: a child it was running inline, never queued. */
    if( task->inline_child )
    {
        struct ToriRS_Task* child = task->inline_child;

        task->inline_child = NULL;
        task_free(child);
    }
    if( ToriRS_Trigger_Primed(&task->ended) )
        ToriRS_Trigger_Fire(&task->ended);
    ToriRS_TriggerOwner_End(&task->owner, task->completed);
    /* The group outlives the struct by one step: the vtable frees what the
     * task owns and the struct; then the group's end checks that everything
     * the task took from ToriRS_TaskMem() was freed (src/mem/torirs_mem.h). */
    struct ToriMem_Group* mem = task->mem;
    /* Every task frees itself: only its creator knows which group its shell
     * came from. (A libc fallback here was how a shell from a group got
     * handed to free().) */
    assert(task->vtable->free);
    task->vtable->free(task);
    ToriMem_GroupDelete(mem);
}

/** The task's own arena, made on first use. Scratch a task holds across a
 *  PT_YIELD / PT_WAIT / TASK_AWAIT belongs here, not in FRAME: the frame
 *  resets while the task waits. Free every block before the task ends. */
static inline struct ToriMem_Group*
ToriRS_TaskMem(struct ToriRS_Task* task)
{
    assert(task);
    if( !task->mem )
        task->mem = ToriMem_ArenaNew(task->name[0] ? task->name : "task", ToriMem_Tasks(), 0);
    return task->mem;
}

/** Step `task` once with what its queue gives (`pass`); a child awaited inline is
 *  given its parent's. */
static inline enum ToriRS_TaskStep
task_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    assert(task != NULL);
    assert(pass != NULL);
    assert(!task->parked);
    memset(&task->park_req, 0, sizeof(task->park_req));
    memset(&task->unit, 0, sizeof(task->unit));
    assert(task->vtable->step);
    return task->vtable->step(task, pass);
}

/* This task as an owner of triggers (task_trigger.h), made one on first use. */
static inline struct ToriRS_TriggerOwner*
ToriRS_TaskOwner(struct ToriRS_Task* task)
{
    assert(task);
    if( task->owner.kind == TORIRS_OWNER_NONE )
    {
        task->owner.kind = TORIRS_OWNER_TASK;
        task->owner.task = task;
    }
    assert(task->owner.kind == TORIRS_OWNER_TASK);
    assert(task->owner.task == task);
    return &task->owner;
}

/* The trigger that fires when `task` is freed (primed while it is queued). */
static inline struct ToriRS_Trigger*
ToriRS_TaskEnded(struct ToriRS_Task* task)
{
    assert(task);
    return &task->ended;
}

/*
 * ASK TO PARK for the wait that follows (task_trigger.h has what a park is).
 * These only fill in the request; the macros below suspend straight after, and
 * the queue that stepped the task parks it. A trigger must be primed: awaiting
 * one nothing will fire is a crash, named, never a wait.
 */
static inline void
ToriRS_TaskAskTrigger(
    struct ToriRS_Task* task,
    int kind,
    struct ToriRS_Trigger* trigger)
{
    assert(task);
    assert(trigger);
    if( !ToriRS_Trigger_Primed(trigger) )
    {
        char line[192];
        snprintf(
            line,
            sizeof(line),
            "%s awaited trigger '%s', which is not primed: nothing is coming that would fire it",
            task->name[0] ? task->name : "(unnamed)",
            trigger->name ? trigger->name : "(unnamed trigger)");
        ToriRS_TaskFatal(line);
    }
    task->park_req.on = TORIRS_PARK_TRIGGER;
    task->park_req.kind = kind;
    task->park_req.trigger = trigger;
}

/* `task` learned, from its own read or an awaited asset, that what it loads is not
 * resident and was not fetched (ToriRS_Task::not_resident). */
static inline void
ToriRS_TaskNotResident(struct ToriRS_Task* task)
{
    assert(task);
    task->not_resident++;
}

static inline void
ToriRS_TaskAskCount(
    struct ToriRS_Task* task,
    int kind,
    int* count,
    int any)
{
    assert(task);
    assert(count);
    assert(*count > 0);
    task->park_req.on = TORIRS_PARK_COUNT;
    task->park_req.kind = kind;
    task->park_req.count = count;
    task->park_req.any = any;
}

static inline void
ToriRS_TaskAskCycle(
    struct ToriRS_Task* task,
    int kind,
    struct ToriRS_Clock* clock,
    uint32_t due)
{
    assert(task);
    assert(clock);
    task->park_req.on = TORIRS_PARK_CYCLE;
    task->park_req.kind = kind;
    task->park_req.clock = clock;
    task->park_req.due = due;
}

/* `intent` at `percent` saying `caption` is to be on a frame that is shown before
 * the task goes on. */
static inline void
ToriRS_TaskAskFrame(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass,
    int intent,
    int percent,
    char const* caption)
{
    struct ToriRS_FrameAsk* frame;

    assert(pass);
    frame = &pass->frame;
    if( !ToriRS_Trigger_Primed(&frame->shown) )
        ToriRS_Trigger_Prime(&frame->shown, &frame->owner);
    frame->intent = intent;
    frame->percent = percent;
    snprintf(frame->caption, sizeof(frame->caption), "%s", caption ? caption : "");
    ToriRS_TaskAskTrigger(task, TORIRS_TASK_WAIT_FRAME, &frame->shown);
}

/*
 * Must the task wait still? Asks for what it waits for, if so. A cancelled one waits for
 * nothing, and in a closed pass each waits, also for what is here.
 */
static inline int
task_waits_closed(
    struct ToriRS_Task* task,
    struct ToriRS_Pass const* pass)
{
    if( !pass->slice.closed )
        return 0;
    ToriRS_TaskAskTrigger(task, TORIRS_TASK_WAIT_TRIGGER, pass->slice.closed);
    return 1;
}

static inline int
ToriRS_TaskWaitsCount(
    struct ToriRS_Task* task,
    struct ToriRS_Pass const* pass,
    int kind,
    int* count)
{
    if( task->cancelled )
        return 0;
    if( *count == 0 )
        return task_waits_closed(task, pass);
    ToriRS_TaskAskCount(task, kind, count, 0);
    return 1;
}

static inline int
ToriRS_TaskWaitsCycle(
    struct ToriRS_Task* task,
    struct ToriRS_Pass const* pass,
    struct ToriRS_Clock* clock,
    uint32_t due)
{
    if( task->cancelled )
        return 0;
    if( ToriRS_CycleReached(clock->now, due) )
        return task_waits_closed(task, pass);
    ToriRS_TaskAskCycle(task, TORIRS_TASK_WAIT_CYCLE, clock, due);
    return 1;
}

/*
 * THE WORDS FOR WAITING. A task waits with TASK_AWAIT_<what>(self, ...), where
 * `self` is its own struct, whose members `task` and `pt` they use:
 *
 *   TASK_AWAIT_READ         the answer to a read it asked for
 *   TASK_AWAIT_STORE        an archive (engine/store_read.h); _GROUP, a dat2 config
 *                           group (engine/dat2/dat2_group_await.h)
 *   TASK_AWAIT_TASK         a task it starts now; _IF, one that may be nothing (NULL).
 *                           Sealed work is one (task/workers/task_workers.h)
 *   TASK_AWAIT_TASKS        those it started with Task_Spawn, all of them
 *   TASK_AWAIT_ASSETS       the loads the assets table counts for it
 *   TASK_AWAIT_TRIGGER      something another has promised
 *   TASK_AWAIT_CYCLE        a client cycle
 *   TASK_AWAIT_FRAME        a frame that is shown
 *   TASK_YIELD_BEFORE       room for its next unit of work
 *
 *   TASK_AWAIT_LANDING      a pass that may land something: what a continuation begins
 *                           with that may have nothing to wait for
 *                           (game/rs_continuation.h has TASK_AWAIT_ASSET beside it)
 *
 * A task that is cancelled (ToriRS_TaskCancel) waits no more: the body looks at
 * `task.cancelled` after a wait, where it can be.
 *
 * EACH IS A SUSPENSION POINT: control leaves the function there and comes back
 * later, and "later" is an unbounded amount of client activity: entities spawn
 * and despawn, and both world-pool indices and scene element ids are RECYCLED
 * across it. Anything DERIVED from those before the await -- a resolved pool
 * index, an element id, a pointer into a pool -- may name a different entity
 * afterwards while still looking perfectly valid, because the task struct
 * faithfully preserved the integer. That is the trap: hoisting state into
 * `self->` is what makes a protothread work, and it is also what makes a stale
 * index indistinguishable from a fresh one.
 *
 * Hold the STABLE identity across an await (a server slot or pid) and re-derive
 * after it; never the derived index. That exact mistake shipped: an npc retype
 * cached its target's pool index and element id before three of these and
 * applied them after, so calling a slow-loading familiar re-placed whatever
 * creature had inherited those indices in the meantime.
 *
 * They use `pass` too, the step's own argument.
 */

/* Wait for what was just asked for (ToriRS_TaskAsk*): what every one is made of,
 * and what a wait that is on one thing or another is written with. */
#define TASK_AWAIT_ASKED(self)                                                                     \
    do                                                                                             \
    {                                                                                              \
        assert((self)->task.park_req.on != TORIRS_PARK_NONE);                                      \
        PT_WAIT(&(self)->pt);                                                                      \
    } while( 0 )

/*
 * Wait for the answer to `ask`, just asked for at the door (ToriRS_IO_Queue*). The
 * answer is in `(ask)->item` afterwards. A suspension point.
 */
#define TASK_AWAIT_READ(self, ask)                                                                 \
    do                                                                                             \
    {                                                                                              \
        ToriRS_TaskAskTrigger(&(self)->task, TORIRS_TASK_WAIT_READ, &(ask)->landed);               \
        TASK_AWAIT_ASKED(self);                                                                    \
    } while( 0 )

/*
 * Wait on `trigger` (primed: see ToriRS_TaskAskTrigger) until it fires or is
 * abandoned. Once: afterwards `(task)->woke` says how it ended, and the body
 * re-checks what it was waiting for -- a trigger "wait if one is coming" is
 *
 *     while( !done() && ToriRS_Trigger_Primed(t) )
 *         TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, t);
 *
 * A suspension point.
 */
#define TASK_AWAIT_TRIGGER(self, kind, trigger)                                                    \
    do                                                                                             \
    {                                                                                              \
        ToriRS_TaskAskTrigger(&(self)->task, (kind), (trigger));                                   \
        TASK_AWAIT_ASKED(self);                                                                    \
    } while( 0 )

/*
 * Wait until the count `*count_ptr` (a join: the siblings or the loads
 * counted on it) is 0. The decrement that takes it there makes the task
 * ready (ToriRS_CountDropped); nothing re-tests it in between. `kind` is
 * TORIRS_TASK_WAIT_JOIN or _ASSET. A suspension point.
 */
#define TASK_AWAIT_COUNT(self, kind, count_ptr)                                                    \
    do                                                                                             \
    {                                                                                              \
        while( ToriRS_TaskWaitsCount(&(self)->task, pass, (kind), (count_ptr)) )                   \
            TASK_AWAIT_ASKED(self);                                                                \
    } while( 0 )

/*
 * Wait until the count drops at all (one of its loads ended), not only to 0:
 * for a task that shows progress as each one lands. Returns at once on 0. A
 * suspension point.
 */
#define TASK_AWAIT_COUNT_DROP(self, kind, count_ptr)                                               \
    do                                                                                             \
    {                                                                                              \
        if( *(count_ptr) > 0 )                                                                     \
        {                                                                                          \
            ToriRS_TaskAskCount(&(self)->task, (kind), (count_ptr), 1);                            \
            TASK_AWAIT_ASKED(self);                                                                \
        }                                                                                          \
    } while( 0 )

/*
 * Wait for cycle `due` on `clock` ("not before cycle N"): the clock's owner
 * advancing it to `due` makes the task ready. Returns at once when the clock
 * is there already. A suspension point.
 */
#define TASK_AWAIT_CYCLE(self, clock, due)                                                         \
    do                                                                                             \
    {                                                                                              \
        while( ToriRS_TaskWaitsCycle(&(self)->task, pass, (clock), (due)) )                        \
            TASK_AWAIT_ASKED(self);                                                                \
    } while( 0 )

/*
 * Wait for a pass that may land something (ToriRS_Slice::closed): at once in any but a
 * closed one. A suspension point.
 */
#define TASK_AWAIT_LANDING(self)                                                                   \
    do                                                                                             \
    {                                                                                              \
        while( !(self)->task.cancelled && task_waits_closed(&(self)->task, pass) )                 \
            TASK_AWAIT_ASKED(self);                                                                \
    } while( 0 )

/*
 * Wait until every task counted on `count` (an int of the waiting task, filled by
 * Task_Spawn) has ended.
 *
 * They run on the queue Task_Spawn chose -- for a task on the main or
 * the load queue, the load queue, where the runner puts all their
 * reads on the wire together -- and the parent PARKS on
 * the count (TASK_AWAIT_COUNT): it is not stepped until the last one's
 * end takes the count to zero. Unlike a residency wait it needs no budget: a
 * task always ends, so the count always reaches zero.
 */
#define TASK_AWAIT_TASKS(self, count) TASK_AWAIT_COUNT(self, TORIRS_TASK_WAIT_JOIN, &(count))

/* Wait until `count` (a join the assets table counts loads on, Assets_Await)
 * is 0: an ASSET wait. */
#define TASK_AWAIT_ASSETS(self, count) TASK_AWAIT_COUNT(self, TORIRS_TASK_WAIT_ASSET, &(count))

/*
 * Wait until a frame was shown, and say what is to be on it.
 *
 * Opt-in on purpose. The default remains that a task yields as often as it
 * likes and the runner settles all of it before publishing anything, which
 * is what keeps an ordinary frame from being torn into pieces by whatever
 * incidental IO a task happens to do. A task that wants the screen updated
 * mid-work has to say so here, and has to say what goes on it. It is the only
 * way a long load can show its own progress, and it is the MAIN queue's alone:
 * the boot (app_boot.c) runs there for exactly this reason. A suspension
 * point.
 */
#define TASK_AWAIT_FRAME(self, intent_, percent_, caption_)                                        \
    do                                                                                             \
    {                                                                                              \
        ToriRS_TaskAskFrame(&(self)->task, pass, (intent_), (percent_), (caption_));               \
        TASK_AWAIT_ASKED(self);                                                                    \
    } while( 0 )

/*
 * SAY WHAT COMES NEXT: a unit of `kind_`, `amount_` large
 * (ledger/ledger_kinds.h), and go on once whoever steps the task has found that
 * it fits. The task asks nobody and reads no clock.
 *
 * Placed BEFORE every unit that costs something, the first one too: a step that
 * begins with a unit it did not name runs it in every frame, whatever the frame
 * has left. Where no unit is ever refused (ToriRS_SliceLimited) this goes
 * straight on, so the same task awaited inline on a drained queue runs through.
 * A suspension point.
 */
#define TASK_YIELD_BEFORE(self, kind_, amount_)                                                    \
    do                                                                                             \
    {                                                                                              \
        if( ToriRS_SliceLimited(&pass->slice) )                                                    \
        {                                                                                          \
            (self)->task.unit.kind = (kind_);                                                      \
            (self)->task.unit.amount = (amount_);                                                  \
            assert((self)->task.unit.amount > 0);                                                  \
            PT_YIELD(&(self)->pt);                                                                 \
        }                                                                                          \
    } while( 0 )

/* The same before a small unit of no kind of its own. */
#define TASK_YIELD_IF_SPENT(self) TASK_YIELD_BEFORE(self, LEDGER_SMALL, 1)

/*
 * Give way until the next pump: the task has asked for its units itself, each of
 * its own kind, and none that it has fits. What comes next is not asked for. A
 * suspension point.
 */
#define TASK_YIELD_PUMP(self)                                                                      \
    do                                                                                             \
    {                                                                                              \
        (self)->task.unit.kind = LEDGER_NO_KIND;                                                   \
        (self)->task.unit.amount = 1;                                                              \
        PT_YIELD(&(self)->pt);                                                                     \
    } while( 0 )

static inline struct ToriRS_Pass*
ToriRS_Pass_New(void)
{
    struct ToriRS_Pass* pass = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(struct ToriRS_Pass));
    assert(pass != NULL);
    pass->door = ToriRS_IODoor_New();
    ToriRS_Trigger_Init(&pass->frame.shown, "a frame was shown");
    ToriRS_TriggerOwner_Init(&pass->frame.owner, TORIRS_OWNER_EXTERNAL, "the frame loop");
    return pass;
}

/* From here on `pass`'s tasks ask at `door`, which another owns and frees after it. */
static inline void
ToriRS_Pass_ShareDoor(
    struct ToriRS_Pass* pass,
    struct ToriRS_IODoor* door)
{
    assert(pass);
    assert(door);
    assert(!pass->door_shared);
    ToriRS_IODoor_Free(pass->door);
    pass->door = door;
    pass->door_shared = 1;
}

/* After its queue. */
static inline void
ToriRS_Pass_Free(struct ToriRS_Pass* pass)
{
    assert(pass != NULL);
    ToriRS_Trigger_Retire(&pass->frame.shown);
    if( !pass->door_shared )
        ToriRS_IODoor_Free(pass->door);
    ToriMem_Free(ToriMem_Process(), pass);
}

/** A queue that is its own runner: it owns its trigger state
 *  (ToriRS_TaskQueue::triggers) until its owner points it at a runner's. */
static inline struct ToriRS_TaskQueue*
ToriRS_TaskQueue_New(void)
{
    struct ToriRS_TaskQueue* queue = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(struct ToriRS_TaskQueue));
    assert(queue != NULL);
    ToriRS_TriggerState_Init(&queue->own_triggers);
    queue->triggers = &queue->own_triggers;
    return queue;
}

/** The runner's trigger state `queue`'s tasks park in. */
static inline struct ToriRS_TriggerState*
ToriRS_TaskQueue_Triggers(struct ToriRS_TaskQueue const* queue)
{
    assert(queue != NULL);
    assert(queue->triggers != NULL);
    return queue->triggers;
}

/**
 * Make `queue` one of the runner whose trigger state is `state` (owned by
 * the runner's owner, outliving the queue). Set once by the queue's owner,
 * before anything is queued on it: a task parked in the queue's own state
 * would never be found by a drop made in the runner's.
 */
static inline void
ToriRS_TaskQueue_SetTriggers(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_TriggerState* state)
{
    assert(queue != NULL);
    assert(state != NULL);
    assert(queue->head == NULL);
    assert(queue->own_triggers.count_parked == 0);
    queue->triggers = state;
}

static inline int
ToriRS_TaskQueue_Add(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Task* task)
{
    assert(queue != NULL);
    assert(task != NULL);
    /* Queued: from here to its free, something waiting for this task to end
     * may wait on that (ToriRS_Task::ended). */
    if( !task->ended.name )
        ToriRS_Trigger_Init(&task->ended, "ended");
    ToriRS_Trigger_Prime(&task->ended, ToriRS_TaskOwner(task));
    task->queue = queue;
    if( queue->head == NULL )
    {
        queue->head = task;
        queue->tail = task;
    }
    else
    {
        queue->tail->next = task;
        task->prev = queue->tail;
        queue->tail = task;
    }
    queue->count++;
    assert(!task->parked);
    TaskReadyList_Give(&queue->ready, &task->ready);
    ToriRS_TaskQueue_Ready(queue, task);

    return 0;
}

/** Name the queue the children a task on `queue` awaits go to (see
 *  ToriRS_TaskQueue::children). Set once, by the queue's owner. */
static inline void
ToriRS_TaskQueue_SetChildren(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_TaskQueue* children)
{
    assert(queue != NULL);
    assert(children != NULL);
    /* A task here waits on counts its children's ends drop there: one
     * runner (ToriRS_TaskQueue_SetTriggers first). */
    assert(queue->triggers == children->triggers);
    queue->children = children;
}

/** The queue the children a task on `queue` awaits go to. */
static inline struct ToriRS_TaskQueue*
ToriRS_TaskQueue_Children(struct ToriRS_TaskQueue* queue)
{
    assert(queue != NULL);
    return queue->children ? queue->children : queue;
}

/**
 * The queue `task` runs on: its own (ToriRS_Task::queue), or for a child run
 * inline (TASK_AWAIT_TASK) the queue of the queued task at the top of its
 * inline chain. NULL for a task that is on no queue and run inline by none
 * (one a caller runs by hand).
 */
static inline struct ToriRS_TaskQueue*
Task_QueueOf(struct ToriRS_Task const* task)
{
    assert(task != NULL);
    while( !task->queue && task->inline_parent )
        task = task->inline_parent;
    return task->queue;
}

/** Mark `queue` as the later queue (ToriRS_TaskQueue::later). Set
 *  once, by the queue's owner. */
static inline void
ToriRS_TaskQueue_SetLater(struct ToriRS_TaskQueue* queue)
{
    assert(queue != NULL);
    queue->later = 1;
}

/** Mark `queue` as the one that nobody may keep waiting (ToriRS_TaskQueue::waited_for):
 *  the only one of its runner. Set once, by the queue's owner. */
static inline void
ToriRS_TaskQueue_SetWaitedFor(struct ToriRS_TaskQueue* queue)
{
    assert(queue != NULL);
    queue->waited_for = 1;
}

/**
 * Is `task` running on the later queue, or run inline by a task
 * that is? A task on no queue (run by hand) is not.
 */
static inline int
Task_OnLaterQueue(struct ToriRS_Task const* task)
{
    struct ToriRS_TaskQueue const* queue;

    assert(task != NULL);
    queue = Task_QueueOf(task);
    return queue && queue->later;
}

/** Where a child `parent` awaits goes: the children queue of the queue
 *  `parent` runs on (Task_QueueOf, ToriRS_TaskQueue_Children). */
static inline struct ToriRS_TaskQueue*
Task_ChildQueue(struct ToriRS_Task const* parent)
{
    struct ToriRS_TaskQueue* queue = Task_QueueOf(parent);

    assert(queue && "a task that spawns is on a queue, or run inline by one that is");
    return ToriRS_TaskQueue_Children(queue);
}

/* The one body of the counted adds below. */
static inline int
task_queue_add_counted(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Task* parent,
    struct ToriRS_Task* task,
    int* join)
{
    assert(queue != NULL);
    assert(join != NULL);
    assert(task);
    /* The parent parks on `join` in its queue's runner; this child's end
     * drops it in `queue`'s. They must be one. */
    assert(!parent || !Task_QueueOf(parent) || Task_QueueOf(parent)->triggers == queue->triggers);
    task->join = join;
    task->join_parent = parent;
    (*join)++;
    ToriRS_TaskQueue_Add(queue, task);
    return 1;
}

/**
 * AWAIT SEVERAL: start `child` beside `parent`, counted on `join` (an int in
 * `parent`), for a TASK_AWAIT_TASKS on it. The child goes where the children of
 * the parent's queue go (Task_ChildQueue): a task on the main queue puts it
 * on the load queue, one on the load queue on the load queue, one
 * on the later queue on the later queue. No call site names a
 * queue. `child` records `parent` (ToriRS_Task::join_parent).
 *
 * `child` may be NULL: every CreateTask_*Load returns NULL for a record that
 * is already resident (a sentinel, not a fault), and a fan-out over a list
 * of ids has no reason to test each one first. A NULL is not counted.
 *
 * The queue decrements `*join` as each child ends, however it ends. Returns
 * how many tasks were queued (0 or 1), so a caller can tally a fan-out.
 */
static inline int
Task_Spawn(
    struct ToriRS_Task* parent,
    struct ToriRS_Task* child,
    int* join)
{
    assert(parent != NULL);
    assert(join != NULL);
    /* null-sentinel: a load with nothing to do returns NULL, and is not counted */
    if( !child )
        return 0;
    return task_queue_add_counted(Task_ChildQueue(parent), parent, child, join);
}

/**
 * Task_Spawn onto a queue the CALLER names: a HEAVY HALF on the
 * later queue, time-sliced, of a task on the load queue, which is pumped
 * without a clock and joins it. A main-queue task waiting on such a load has the half
 * run at once (task_trigger.h, WAITED FOR). Anything else spawns with
 * Task_Spawn, where its parent is.
 */
static inline int
Task_SpawnOn(
    struct ToriRS_Task* parent,
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Task* child,
    int* join)
{
    assert(parent != NULL);
    assert(queue != NULL);
    assert(join != NULL);
    return task_queue_add_counted(queue, parent, child, join);
}

/**
 * Queue `task` as one of a fan-out that `join` counts, on `queue`, with no
 * parent task: what a non-task owner of a count uses,
 * and the tests of the queue itself. A task awaiting
 * its own children uses Task_Spawn. `task` is one: a load that may have
 * nothing to do is the caller's to test, or Task_Spawn's. Returns 1.
 */
static inline int
ToriRS_TaskQueue_AddParallelPoolSubTask(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Task* task,
    int* join)
{
    return task_queue_add_counted(queue, NULL, task, join);
}

/**
 * Stop every task on `queue` counting itself on `join`.
 *
 * For a parent that is about to be freed before its fan-out has ended -- a
 * cancelled job. The siblings keep running to their own end (a load that
 * lands is still a record the cache holds) but no longer decrement a count
 * that is about to be gone. The count is zeroed, since nothing will move it.
 */
static inline void
ToriRS_TaskQueue_DetachJoin(
    struct ToriRS_TaskQueue* queue,
    int* join)
{
    assert(queue != NULL);
    assert(join != NULL);
    for( struct ToriRS_Task* task = queue->head; task; task = task->next )
        if( task->join == join )
        {
            task->join = NULL;
            task->join_parent = NULL;
        }
    *join = 0;
    ToriRS_CountDropped(ToriRS_TaskQueue_Triggers(queue), join);
}

/**
 * ToriRS_TaskQueue_DetachJoin for the children `parent` started with
 * Task_Spawn on `join`: they run on to their own end, counted by nothing and
 * awaited by no one. For a parent freed or cancelled before its children
 * ended. The queue searched is the one Task_Spawn put them on.
 */
static inline void
Task_DropSpawned(
    struct ToriRS_Task* parent,
    int* join)
{
    assert(parent != NULL);
    assert(join != NULL);
    ToriRS_TaskQueue_DetachJoin(Task_ChildQueue(parent), join);
}

static inline void
ToriRS_TaskQueue_Remove(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Task* task)
{
    assert(queue != NULL);
    assert(task != NULL);
    if( task->prev != NULL )
        task->prev->next = task->next;
    if( task->next != NULL )
        task->next->prev = task->prev;

    if( queue->head == task )
        queue->head = task->next;
    if( queue->tail == task )
        queue->tail = task->prev;
    queue->count--;
    if( task->ready.listed )
        TaskReadyList_Take(&queue->ready, &task->ready);

    /* One fewer sibling outstanding, whichever way this one ended -- a load
     * that exited early on a bad record counts exactly like one that landed,
     * because what the parent is waiting for is the END, not the record. */
    if( task->join )
    {
        assert(*task->join > 0);
        (*task->join)--;
        /* The decrement that takes it to 0 makes its parent ready. */
        ToriRS_CountDropped(ToriRS_TaskQueue_Triggers(queue), task->join);
    }

    task_free(task);
}

/* Task tracing is a boot-time decision, and the queue drains many tasks per
 * frame -- resolve the env once instead of walking environ per completion. */
static inline int
torirs_task_log_enabled(void)
{
    static int enabled = -1;
    if( enabled < 0 )
        enabled = getenv("TORIRS_TASK_LOG") != NULL;
    return enabled;
}

/*
 * Step ONE task, once, and reap it if it finished.
 *
 * WHICH task to step is the runner's decision (TaskRunner_Step). This is the part
 * that is genuinely the queue's: step it, park it if it asked for that, and unlink
 * it when it ends.
 *
 * On DONE the task has been freed and the caller must not touch it again.
 */
static inline enum ToriRS_TaskStep
ToriRS_TaskQueue_RunTask(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Pass* pass,
    struct ToriRS_Task* task)
{
    enum ToriRS_TaskStep step;

    assert(queue != NULL);
    assert(pass != NULL);
    assert(task != NULL);

    /* A parked task is not stepped: only what it parked on makes it ready. */
    assert(!task->parked);
    task->woken_from = TORIRS_TASK_WAIT_NONE;
    step = task_step(task, pass);

    if( step == TORIRS_STEP_DONE )
    {
        if( torirs_task_log_enabled() )
            fprintf(stderr, "Task %s completed\n", task->name);
        task->completed = 1;
        ToriRS_TaskQueue_Remove(queue, task);
        return step;
    }
    if( step == TORIRS_STEP_MORE )
    {
        assert(task->park_req.on == TORIRS_PARK_NONE);
        return step;
    }
    assert(step == TORIRS_STEP_WAIT);
    /* Parked here, on behalf of whichever child asked. */
    ToriRS_TaskPark(ToriRS_TaskQueue_Triggers(queue), task);
    return step;
}

/*
 * ONE TURN of a task: steps, for as long as it goes on and the unit it names
 * fits. `owed`: a unit is given it whatever the clock says, the first it names,
 * so that a turn is never empty.
 *
 * MORE with `unit` set: that unit was refused, and is asked for before the
 * task's next turn (or not at all: TASK_YIELD_PUMP). MORE without: it gave way.
 */
static inline enum ToriRS_TaskStep
ToriRS_TaskQueue_RunTurn(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Pass* pass,
    struct ToriRS_Task* task,
    int owed)
{
    for( ;; )
    {
        enum ToriRS_TaskStep const step = ToriRS_TaskQueue_RunTask(queue, pass, task);

        if( step != TORIRS_STEP_MORE || task->unit.amount == 0 || task->unit.kind == LEDGER_NO_KIND )
            return step;
        if( owed )
            TaskProf_SliceAsk(&pass->slice.prof);
        else if( !ToriRS_SliceFits(&pass->slice, task->unit.kind, task->unit.amount) )
            return step;
        owed = 0;
    }
}

/*
 * Drain the head, and only the head: strict FIFO, with no platform in the
 * loop. Tests drive a queue with this; the client drives its queues through
 * TaskRunner_Step, whose `parallel` flag is where the FIFO/overlap choice
 * lives. Returns when the head yields for any reason, is parked, or when the
 * queue empties.
 */
static inline enum ToriRS_TaskStep
ToriRS_TaskQueue_Run(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Pass* pass)
{
    assert(queue != NULL);
    while( queue->head != NULL )
    {
        enum ToriRS_TaskStep step;
        /* A parked head waits for what it parked on, and nothing behind it
         * may overtake it. */
        if( queue->head->parked )
            return TORIRS_STEP_WAIT;
        step = ToriRS_TaskQueue_RunTask(queue, pass, queue->head);
        if( step != TORIRS_STEP_DONE )
            return step;
    }
    return TORIRS_STEP_DONE;
}

static inline void
ToriRS_TaskQueue_Free(struct ToriRS_TaskQueue* queue)
{
    assert(queue != NULL);
    while( queue->head != NULL )
    {
        struct ToriRS_Task* task = queue->head;
        queue->head = task->next;
        if( task->ready.listed )
            TaskReadyList_Take(&queue->ready, &task->ready);
        /* Freed without decrementing any join: the parent that counted it is
         * in this same queue, ahead of or behind it, and is going the same
         * way. The frame queues legitimately leave tasks behind at
         * shutdown. */
        task_free(task);
    }
    ToriMem_Free(ToriMem_Process(), queue);
}

/**
 * Drive a heap-allocated child Task to completion from a parent protothread.
 * child_expr is evaluated once and stored in the parent's pt.user across yields.
 *
 * The runner sees the parent alone: what the child waits on, the unit it names and
 * its answer are carried up below and are the parent's; and so, when it has ended,
 * is what it found not resident.
 */
#define TASK_AWAIT_TASK(self, child_expr)                                                          \
    do                                                                                             \
    {                                                                                              \
        (self)->pt.lc = __LINE__;                                                                  \
        if( !(self)->pt.user )                                                                     \
            (self)->pt.user = (child_expr);                                                        \
        (self)->task.inline_child = (self)->pt.user;                                               \
        (self)->task.inline_child->inline_parent = &(self)->task;                                  \
        __attribute__((fallthrough));                                                              \
    case __LINE__:                                                                                 \
    {                                                                                              \
        struct ToriRS_Task* _child = (self)->pt.user;                                              \
        enum ToriRS_TaskStep _child_step;                                                          \
        _child->woke = (self)->task.woke;                                                          \
        _child_step = task_step(_child, pass);                                                     \
        if( _child_step != TORIRS_STEP_DONE )                                                      \
        {                                                                                          \
            (self)->task.park_req = _child->park_req;                                              \
            (self)->task.unit = _child->unit;                                                      \
            return _child_step;                                                                    \
        }                                                                                          \
        _child->completed = 1;                                                                     \
        (self)->task.not_resident += _child->not_resident;                                         \
        (self)->task.inline_child = NULL;                                                          \
        task_free(_child);                                                                         \
        (self)->pt.user = NULL;                                                                    \
    }                                                                                              \
    } while( 0 )

/**
 * Like TASK_AWAIT_TASK, but skip when child_expr evaluates to NULL
 * (CreateTask_*Load returns NULL when already cached).
 */
#define TASK_AWAIT_TASK_IF(self, expr)                                                             \
    do                                                                                             \
    {                                                                                              \
        (self)->pt.lc = __LINE__;                                                                  \
        if( !(self)->pt.user )                                                                     \
            (self)->pt.user = (expr);                                                              \
        (self)->task.inline_child = (self)->pt.user;                                               \
        if( (self)->task.inline_child )                                                            \
            (self)->task.inline_child->inline_parent = &(self)->task;                              \
        __attribute__((fallthrough));                                                              \
    case __LINE__:                                                                                 \
    {                                                                                              \
        struct ToriRS_Task* _child = (self)->pt.user;                                              \
        if( _child )                                                                               \
        {                                                                                          \
            enum ToriRS_TaskStep _child_step;                                                      \
            _child->woke = (self)->task.woke;                                                      \
            _child_step = task_step(_child, pass);                                                 \
            if( _child_step != TORIRS_STEP_DONE )                                                  \
            {                                                                                      \
                (self)->task.park_req = _child->park_req;                                          \
                (self)->task.unit = _child->unit;                                                  \
                return _child_step;                                                                \
            }                                                                                      \
            _child->completed = 1;                                                                 \
            (self)->task.not_resident += _child->not_resident;                                     \
            (self)->task.inline_child = NULL;                                                      \
            task_free(_child);                                                                     \
        }                                                                                          \
        (self)->pt.user = NULL;                                                                    \
    }                                                                                              \
    } while( 0 )

#endif
