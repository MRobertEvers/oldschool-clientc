#ifndef PLATFORM_IO_BUDGET_H
#define PLATFORM_IO_BUDGET_H

/*
 * THE EXECUTOR'S SHARE OF A FRAME: which of the cache reads nothing on the
 * main queue is waiting for the game thread answers now, and which it holds.
 *
 * A region's gather asks for every record it needs in one step (400-1,100
 * of them), and the loads it starts all put their reads in ONE pass of the
 * parallel queue. Answered as asked, that pass is one executor call that
 * reads and decompresses every one of them on the game thread: 10-40 ms in
 * the REBUILD's own frame (logs/taskq/frame1_io/NOTES.md). So those answers are
 * asked of the frame's ledger one by one (ledger/ledger.h), in the order the
 * reads were asked, and every read something on the main queue is
 * waiting on is left alone.
 *
 * Platform_IO_BudgetWindow hands the executor the ledger, at the top of each
 * frame and for each pump between frames, and starts its counts over. A SCOPE
 * says who is asking (Platform_IO_BudgetScope):
 *
 *   PLAIN     the default: the main queue's and the deferred queue's own
 *             passes. A read is answered as it is asked, exactly as without a
 *             ledger. What is held is left held (only an expedite, below,
 *             answers one of those here).
 *   BUDGETED  the parallel queue's pumps (app_pump_parallel: the top of the
 *             frame, between frames, after the picture) and the main
 *             queue's drain's passes of it: a cache read joins the tail of
 *             the held list, and the held list is answered from its head
 *             while the ledger lets the next one start.
 *
 * READ, THEN UNPACK: a held dat2 read is let in as a read (LEDGER_READ: the disk's
 * part), and what it read is unpacked in steps, each let in by its size
 * (LEDGER_UNPACK). A few are read ahead of their unpacking, and the steps go in turn
 * to the oldest and to the one with the least left: a group of megabytes takes its
 * frames, the small ones behind it do not wait for it, nor can they hold it up.
 *
 * WHAT A READ IS CHARGED: the executor's own time answering, and the walk of
 * the queue to its next call in one pump -- the steps of the tasks whose reads
 * it just answered (a record parsed, a model decoded), which cost as much
 * again as the reads. No task is stopped for it: the parallel queue is still
 * pumped to a standstill; fewer reads are answered into it.
 *   FLUSH     an owner finishing work in place with no limit (a promoted
 *             world job, a main head waiting on detached work: app_deferred_
 *             finish): everything held is answered, and every read as asked.
 *
 * WHAT IS NEVER HELD: a read its owner says may not wait
 * (Platform_IO_SetHoldFilter). The App's (app_io_may_hold) refuses a
 * SEQUENCE load's reads: a sequence is the world's clock for an actor's
 * animation, and one that landed frames late ended a player's or an npc's
 * animation a tick early (rig replay241_long, logs/taskq/frame1_io/NOTES.md).
 *
 * A read held is pending (its item's `pending` count), as a read on a wire
 * is, so its task waits and the queue's contract is kept: the parallel queue
 * stands still with its task "waiting on a read".
 *
 * EXPEDITE: the main queue's drain, its head parked, answers at once every
 * held read the chain under the head reaches (Platform_IO_Expedite), wherever
 * it is in the list, before each of its passes of the parallel queue; a chain
 * it cannot follow to the end, or a head that still cannot move with reads
 * held, answers everything held (FLUSH). Work the main queue waits for never
 * waits for the ledger.
 *
 * STARVATION: the list is FIFO and the ledger never refuses a kind for more
 * than LEDGER_STARVE_FRAMES frames, so its head moves.
 *
 * No ledger: nothing is ever held (before the gameframe, in a frame-locked
 * run, and with TORIRS_IO_BUDGET=0).
 */

#include "ledger/ledger.h"
#include "ledger/ledger_kinds.h"

#include <stdint.h>

enum Platform_IO_Scope
{
    PLATFORM_IO_SCOPE_PLAIN = 0,
    PLATFORM_IO_SCOPE_BUDGETED,
    PLATFORM_IO_SCOPE_FLUSH,
};

/* What the executor did, since it was made and in its current window. */
struct PlatformIOBudgetStats
{
    /* Since the executor was made. */
    uint64_t windows;
    uint64_t held_total;  /* reads that were held at least once */
    uint64_t expedited;   /* held reads the main queue's drain answered */
    uint64_t flushed;     /* held reads a FLUSH answered */
    uint64_t wait_us_max; /* the longest any one read was held */
    uint32_t wait_windows_max;
    /* The current window (zeroed when one opens): calls that answered at
     * least one read, the reads they answered, the executor's time in them,
     * and the longest single call. */
    int calls;
    int items;
    uint64_t us;
    uint64_t call_us_max;
    int call_items_max;
    /* Of `items` and `us`: answered as asked, in the PLAIN scope -- the main
     * queue's drain and every other pass with no budget, expedites included. */
    int plain_items;
    uint64_t plain_us;
    /* The parallel queue's walks between two BUDGETED calls of one pump: the
     * steps of the tasks whose reads were answered. */
    uint64_t walk_us;
    /* Held right now. */
    int held_now;
};

#endif
