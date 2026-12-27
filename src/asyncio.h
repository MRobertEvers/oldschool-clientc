#ifndef ASYNCIO_H
#define ASYNCIO_H

#define MINIPT_ENABLE_USER_PTR 1
#include "ledger/ledger.h"
#include "ledger/ledger_kinds.h"
#include "mem/torirs_mem.h"
#include <3rd/minipt.h>

#include "task_profiling.h"
#include "task_trigger.h"

#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 * Tasks and the reads they make.
 *
 * A task is a protothread on a queue. When it needs bytes it fills in ITS OWN
 * item (every task owns exactly one, `ToriRS_Task::io`), yields, and is not
 * resumed until the platform has answered that item. That is the whole model;
 * the two seams where it touches something outside itself are named where
 * they occur:
 *
 *   - the PLATFORM seam: `ToriRS_IOItem::pending`, written only by the
 *     executor (platform/platform_io.h). A task whose item is pending is
 *     skipped by the runner.
 *   - the WAIT seam: `ToriRS_Task::parked` (task_trigger.h). A task that
 *     waits on anything but its own read PARKS on a trigger, a count or a
 *     cycle, and is not stepped until that wakes it. Nothing is polled: a
 *     parked task is passed over exactly like one whose read is pending.
 *
 * Everything else -- a child run inline, a fan-out of siblings, a request to
 * have the screen drawn -- is composition over those two.
 */

#define TORIRS_IOITEM_MAX_PATH 256
/* The active list's opening size; it grows on demand. */
#define TORIRS_IO_MAX_ITEMS 32

#define TORIRS_ASYNCIO_STAT_ERROR -1
#define TORIRS_ASYNCIO_STAT_YIELD 0
#define TORIRS_ASYNCIO_STAT_DONE 1
/*
 * Which queue may return which result is the frame contract's (app.h, beside
 * the three runners; task_runner.h enforces it by the runner's role):
 *
 *   YIELD, DONE   any queue. A task that parked (on a trigger, a count or
 *                 a cycle: task_trigger.h) yielded; it is not stepped again
 *                 until what it parked on wakes it.
 *   RENDER        the MAIN queue only: it is pumped until a task asks for a
 *                 frame, its head waits, or it is empty. Anywhere else the
 *                 runner reports a contract violation naming the task.
 *   SPENT         the BACKGROUND queue only (it is the one given a slice).
 */
/* The task asked for a frame to be drawn before it is resumed, and said what
 * should be on it. Distinct from YIELD because a yield is not a frame
 * boundary -- the runner settles as many of those as it likes -- and distinct
 * from a park because this task is not waiting on anything. It is the only
 * way a long load can show its own progress, and it is the MAIN queue's
 * alone: the boot (app_boot.c) runs there for exactly this reason. */
#define TORIRS_ASYNCIO_STAT_RENDER 3
/* The task stopped because its queue's slice is over (TASK_YIELD_IF_SPENT).
 * Not waiting on anything: it is ready the moment the queue is given time
 * again, which must not be within this slice. The BACKGROUND queue's alone:
 * no other queue's passes carry a slice. */
#define TORIRS_ASYNCIO_STAT_SPENT 4
#define TORIRS_IO_CACHE_DAT2 0
#define TORIRS_IO_CACHE_DAT1 1
/*
 * Dat1 map chunks. A dat1 cache addresses map archives through the versionlist
 * "map_index" (region -> terrain/loc archive id), which only the disk layer
 * holds, so these two flags carry a map square id in archive_id and let the
 * platform resolve the real archive. Dat2 needs no equivalent: its map archive
 * ids come from the maps reference table, which tasks can read themselves.
 */
#define TORIRS_IO_CACHE_DAT1_MAP_TERRAIN 2
#define TORIRS_IO_CACHE_DAT1_MAP_SCENERY 3

enum ToriRS_IOKind
{
    TORIRS_IOK_NONE = 0,
    TORIRS_IOK_CACHE,
    TORIRS_IOK_CONFIG_FILE,
    TORIRS_IOK_SCRIPT,
    TORIRS_IOK_REFERENCE_TABLE,
    /*
     * A file the *client* owns, at a path the client names: its saved
     * settings. Unlike CONFIG_FILE and SCRIPT the path is used verbatim rather
     * than under a base directory, because it is the player's (TORIRS_PREFS may
     * name anywhere) and not part of the cache install.
     *
     * FILE_WRITE is the first item that carries data *into* the platform:
     * `data`/`data_size` are the bytes to write, borrowed for the duration of
     * the request, and the platform must neither free nor replace them. Every
     * other kind fills those two fields in on the way back.
     */
    TORIRS_IOK_FILE_READ,
    TORIRS_IOK_FILE_WRITE,
    /*
     * Make a set of cache groups RESIDENT without decoding any of them.
     *
     * The loading screen's `groups=all` fill wants exactly this: every group
     * of a table pulled through the producer and into the local store, so
     * that the reads which come after login are local. Asking for each group
     * as an ordinary CACHE read did that too, and paid for it three times
     * over -- one task, one item and one executor round trip per group, plus
     * a decode whose result was freed on the spot. On the browser lane that
     * was 24,000 tasks and 24,000 bzip2 passes for bytes nobody looked at.
     *
     * Addressed like a CACHE item (the same union member: epoch, table,
     * flags) with `archive_id` holding the COUNT and `data` LENDING an array
     * of that many group ids, exactly as FILE_WRITE lends its bytes: the
     * executor reads the ids before it does anything asynchronous and never
     * frees them. It answers with error_code 0 once every group has either
     * landed or been refused, and `data_size` says how many landed. A group
     * the cache does not hold is not a failure -- the reference table listed
     * it, the producer has nothing to say -- so only a dead transport
     * answers -1.
     */
    TORIRS_IOK_CACHE_PREFETCH,
    /*
     * A record DERIVED from the cache this executor serves -- something the
     * client computed from cache content and keeps so a later run can skip
     * the work (today: the CS2 jit pack, docs/archive/2026-11/CS2_JIT.md section 4). The
     * executor scopes every name to the cache it was given in InitCacheId:
     * two caches never share a record, and a record never lands inside the
     * cache directory or the repository's tracked tree. `u.derived.name` is a
     * bare file name, [A-Za-z0-9._-], 1..63 bytes, no leading dot
     * (ToriRS_IO_DerivedNameValid); an executor refuses any other.
     *
     * DERIVED_READ answers `data`/`data_size` (a NET buffer, freed by
     * ClearItem like FILE_READ's), or error_code -1 when there is no such
     * record -- the ordinary first-run state, not a failure.
     *
     * DERIVED_WRITE LENDS `data`/`data_size` for the duration of the request,
     * exactly as FILE_WRITE does, and replaces the record atomically: a reader
     * sees the old bytes or the new ones, never a mix. error_code 0 is
     * written; -1 is not (the old record, if any, stands).
     *
     * A derived record is an optimisation. Either executor may answer any
     * read "absent" and any write "failed", and the consumer must run
     * correctly either way.
     */
    TORIRS_IOK_DERIVED_READ,  /* 8 */
    TORIRS_IOK_DERIVED_WRITE, /* 9 */
    /*
     * The RAW containers of a range of groups, handed to the client to keep.
     *
     * What a table the client holds resident from boot is filled with
     * (engine/dat2/dat2_resident.h: the clientscripts and the interfaces, the
     * two archives a client script may reach into synchronously). Unlike
     * PREFETCH, which makes groups resident in the EXECUTOR's store, this
     * hands the bytes over: a decode from them is then a plain function call
     * on the main thread, which no read through the executor can be.
     *
     * Addressed like a CACHE item: `archive_id` is the FIRST group id and
     * `count` how many consecutive ids follow. The executor answers a NET
     * buffer (freed by ClearItem like FILE_READ's, or taken by the consumer):
     * a uint32 count, `count` uint32 container sizes (0 for an id the table's
     * reference table does not list, or the producer had no bytes for), then
     * the containers back to back, exactly as an idx record addresses them --
     * compressed, never decoded. error_code -1 only for a dead transport.
     */
    TORIRS_IOK_CACHE_GATHER, /* 10 */
    /*
     * A map square's loc key (the XTEA key its lX_Z archive is encrypted with,
     * OldSchool below 237), from the PLATFORM'S KEY STORE
     * (platform/platform_map_keys.h): `u.map_key.map_x/map_z` in, the four
     * words in `u.map_key.key` out (nothing in `data`). error_code 0: the key;
     * -1: the platform knows no key for the square (no key file holds one and
     * no server sent one); TORIRS_IO_ERR_NOT_RESIDENT: a worker's executor,
     * whose store holds no PERSISTED key for it (the client persists the key
     * it has and asks again). Asked only for a cache whose profile encrypts
     * its map locs (RSCache_MapLocsEncrypted).
     */
    TORIRS_IOK_MAP_KEY, /* 11 */
};

/* The size of IOItem_Derived::name, terminator included. */
#define TORIRS_IOITEM_DERIVED_NAME_MAX 64

struct IOItem_Cache
{
    int epoch;
    int table_id;
    int archive_id;
    int flags;
    /* TORIRS_IOK_CACHE_GATHER: how many group ids from archive_id. */
    int count;
    /* TORIRS_IOK_CACHE_GATHER: 1 when the executor keeps its own copy of
     * what it hands over (a store of raw containers it serves later reads
     * from: the browser's), because the client will still read the same
     * groups through it; 0 when the client keeps the only copy from here on. */
    int keep;
    /* TORIRS_IOK_CACHE: 1 when the archive is decrypted with `key` (a map
     * square's loc archive; the key from a TORIRS_IOK_MAP_KEY read,
     * ToriRS_IO_QueueCacheKeyed), 0 for every plain read. A keyed read whose
     * bytes will not decrypt with it answers TORIRS_IO_ERR_BAD_KEY. */
    int keyed;
    int32_t key[4];
    /* TORIRS_IOK_CACHE: 1 when the task that reads it accepts the worker
     * thread's latency even with the main queue waiting on it -- the boot's
     * config warm-up behind the loading bar (task_dat2_config_warm.c): the
     * executor may decompress it on the platform's worker thread
     * (platform/platform_worker_decode.h). Set after queueing; 0 for every
     * other read. */
    int off_thread_ok;
};

/* TORIRS_IOK_MAP_KEY: the square in, its loc key out. */
struct IOItem_MapKey
{
    int map_x;
    int map_z;
    int32_t key[4];
};

struct IOItem_ConfigFile
{
    char path[TORIRS_IOITEM_MAX_PATH];
};

struct IOItem_Script
{
    char path[TORIRS_IOITEM_MAX_PATH];
};

struct IOItem_ReferenceTable
{
    int table_id;
};

struct IOItem_File
{
    char path[TORIRS_IOITEM_MAX_PATH];
};

/* TORIRS_IOK_DERIVED_READ / _WRITE: a bare record name, never a path. */
struct IOItem_Derived
{
    char name[TORIRS_IOITEM_DERIVED_NAME_MAX];
};

/*
 * Is `name` a legal derived-record name: 1..63 bytes of [A-Za-z0-9._-], not
 * starting with '.'? The queue asserts it; each executor checks it again,
 * because the name becomes part of a file path on the desktop and of a
 * database key in the browser.
 */
static inline int
ToriRS_IO_DerivedNameValid(char const* name)
{
    size_t n = 0;

    assert(name);
    if( name[0] == '\0' || name[0] == '.' )
        return 0;
    for( ; name[n]; n++ )
    {
        char const c = name[n];
        int const ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                       c == '.' || c == '_' || c == '-';
        if( !ok || n + 1 >= TORIRS_IOITEM_DERIVED_NAME_MAX )
            return 0;
    }
    return 1;
}

/*
 * One platform request and its answer.
 *
 * Filled by a ToriRS_IO_Queue* call, handed to the executor by the runner,
 * answered in place (`error_code`, `data`, `data_size`), read by the task, and
 * released with ToriRS_IO_ClearItem. Its layout is published to the browser
 * executor by asyncio_abi.c, so a field added here is a field added there.
 */
/*
 * The executor CANNOT FULFIL this read: what it names is not in the
 * persistent cache, and no fetch was attempted (a worker program's executor,
 * platform/platform_worker_io.h, which never goes to the network). Distinct
 * from -1 (the read was tried and failed): the answer is "not here yet", for
 * the owner to warm the cache and ask again, never a failure to remember or
 * back off from. No executor on the game thread answers it.
 */
#define TORIRS_IO_ERR_NOT_RESIDENT (-404)

/*
 * A KEYED read (IOItem_Cache::keyed) whose bytes will not decrypt with the key
 * it carried: the key is not this archive's (a server's key older or newer
 * than the cache, or a key file for another cache). Distinct from -1 so the
 * loss is never read as "this square has no locs": the load fails naming the
 * key, and an executor that owns a key store refuses that key in it
 * (platform/platform_map_keys.h), so the next one the square is given is used.
 */
#define TORIRS_IO_ERR_BAD_KEY (-403)

struct ToriRS_IOItem
{
    enum ToriRS_IOKind kind;
    union
    {
        struct IOItem_Cache cache;
        struct IOItem_ConfigFile config_file;
        struct IOItem_Script script;
        struct IOItem_ReferenceTable reference_table;
        struct IOItem_File file;
        struct IOItem_Derived derived;
        struct IOItem_MapKey map_key;
    } u;

    int error_code;
    void* data;
    int data_size;

    /*
     * THE PLATFORM SEAM. How many requests the executor still has on a wire
     * for this item: one for an ordinary read it could not answer inside
     * Process, one per group for a PREFETCH, zero once every answer is in.
     * Written only by the executor; read by the runner, which will not resume
     * a task while its item is pending. A synchronous answer never sets it.
     */
    int pending;

    /*
     * How many reads through this item -- the queued task's, and every child
     * it runs inline -- came back NOT RESIDENT (TORIRS_IO_ERR_NOT_RESIDENT),
     * counted as each answer is cleared (ToriRS_IO_ClearItem), or recorded by
     * a task that learned it from an awaited asset (ToriRS_IO_NotResident).
     * Kept for the task's life, across every read: the task that stands for
     * the load (AssetLoadTask) reads it when its child ends and passes the
     * outcome up unchanged (Assets_NotResident). 0 wherever the executor
     * fetches.
     */
    int not_resident;
};

#define IOITEM_DATA(item) (item->data)
#define IOITEM_DATA_SIZE(item) (item->data_size)
#define IOITEM_ERROR_CODE(item) (item->error_code)

#define IOITEM_FREE_DATA(item)                                                                     \
    do                                                                                             \
    {                                                                                              \
        ToriMem_Free(ToriMem_Net(), IOITEM_DATA(item));                                           \
        IOITEM_DATA(item) = NULL;                                                                  \
        IOITEM_DATA_SIZE(item) = 0;                                                                \
    } while( 0 )

/*
 * Release a served item.
 *
 * `data` is freed for every kind that FILLED it -- a read's payload belongs to
 * the item and this is where it dies. FILE_WRITE is the one kind that carries
 * data the other way: the bytes are the caller's, borrowed for the duration of
 * the request, and QueueFileWrite says in as many words that freeing them is
 * still the caller's job. PREFETCH lends its id array the same way.
 */
static inline void
ToriRS_IO_ClearItem(struct ToriRS_IOItem* item)
{
    assert(item != NULL);
    switch( item->kind )
    {
    case TORIRS_IOK_CONFIG_FILE:
    case TORIRS_IOK_SCRIPT:
    case TORIRS_IOK_FILE_READ:
    case TORIRS_IOK_DERIVED_READ:
    case TORIRS_IOK_CACHE_GATHER:
        /* A plain buffer the executor allocated for this item, in NET: an IO
         * payload is the net group's until a consumer takes it (and frees it
         * from NET, or moves it into its own group). */
        ToriMem_Free(ToriMem_Net(), item->data);
        break;
    case TORIRS_IOK_CACHE:
    case TORIRS_IOK_REFERENCE_TABLE:
        /*
         * An executor-typed object -- a holder-counted archive the executor's
         * LRU may still share, a decoded reference table -- with its own
         * deallocator in the cache library. The consumer takes it out of the
         * item (data = NULL) before clearing, so a payload still here is a
         * consumer that ended without consuming: plain free() on a shared
         * archive leaves the LRU holding freed memory (ASan double-free,
         * 2026-09-18), which is why this asserts instead.
         */
        assert(item->data == NULL);
        break;
    case TORIRS_IOK_NONE:
    case TORIRS_IOK_FILE_WRITE:
    case TORIRS_IOK_CACHE_PREFETCH:
    case TORIRS_IOK_DERIVED_WRITE:
    case TORIRS_IOK_MAP_KEY:
        /* Nothing owned: FILE_WRITE, PREFETCH and DERIVED_WRITE lend the
         * caller's bytes; a MAP_KEY answers inside the item. */
        break;
    }
    /* "Not here, not fetched" outlives the answer: the load it was for is
     * reported so (ToriRS_IOItem::not_resident). */
    if( item->error_code == TORIRS_IO_ERR_NOT_RESIDENT )
        item->not_resident++;
    item->kind = TORIRS_IOK_NONE;
    item->error_code = 0;
    item->data = NULL;
    item->data_size = 0;
}

/*
 * What a task wants on screen while it works.
 *
 * The render step cannot guess: during boot there is no tree to draw, and
 * once there is one, drawing it is wrong until the assets behind it have
 * landed. So the task that knows what stage it is at says what to draw and
 * what to say, and the frame loop obeys rather than deciding.
 *
 * `caption` is borrowed. It has to outlive the frame it is drawn on, which
 * in practice means a string table's storage or a literal -- never a task
 * local, which is gone the moment the protothread suspends.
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

struct ToriRS_RenderRequest
{
    int intent;
    /** 0..100, or -1 for a screen that carries no bar. */
    int percent;
    char const* caption;
};

struct ToriRS_TaskVTable;

struct ToriRS_Task
{
    struct ToriRS_TaskVTable* vtable;
    char name[32];

    /* The task's own lifetime group: an arena under the TASKS pool, made on
     * the first ToriRS_TaskMem() and ended by task_free after the vtable's
     * free has run. NULL for a task that never allocated from it. Lives
     * outside the task struct so the vtable may free the struct itself. */
    struct ToriMem_Group* mem;

    /* The wait the yield that just happened asked for (task_trigger.h): set
     * by the park macros below, cleared on every resume, and carried up from
     * an awaited child (TASK_AWAITEX), exactly like `wants_render` and for
     * the same reason -- the runner never sees a child, so the task the
     * runner sees is the one parked. The queue makes the wait
     * (ToriRS_TaskQueue_RunTask -> ToriRS_TaskPark). */
    struct ToriRS_ParkRequest park_req;
    /* Parked: on `park`, linked through park_prev / park_next into the list
     * of what it waits on. The runner passes over a parked task. */
    int parked;
    struct ToriRS_ParkRequest park;
    struct ToriRS_Task* park_prev;
    struct ToriRS_Task* park_next;
    /* How its last wait ended (enum ToriRS_TaskWake). Not cleared on resume:
     * the macro that parked reads it after the yield, and an awaiting parent
     * hands it down to the child that asked (TASK_AWAITEX). */
    int woke;
    /* A worker's reply to a conversation this task is the client of landed
     * since it last ran (TaskWorker_ServicePump): its answer is in, as a
     * landed read's is, and the web's between-frames pump may step it then
     * (TaskRunner_StepLanded) instead of on the next frame. Cleared when it
     * runs. */
    int answer_landed;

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

    /* Set by PT_TASK_YIELD_TO_RENDER for the duration of one yield: this
     * task wants a frame published before it is resumed, and `render` says
     * what should be on it. Cleared on every resume, exactly like
     * `park_req` -- a request describes one yield, never a standing mode. */
    int wants_render;
    struct ToriRS_RenderRequest render;

    /* Set by TASK_YIELD_IF_SPENT for the duration of one yield: this task
     * stopped because its queue's slice is over, not because it waits on
     * anything. Cleared on every resume and carried up from an awaited child,
     * exactly like `park_req`. */
    int spent;

    /*
     * The one read this task may have out.
     *
     * A task names its item as "slot 0" (ToriRS_IO_TaskSlot) -- the hundred
     * call sites in the engine say `0`, and that has always meant "mine". A
     * child run inline by PT_TASK_AWAITSELF reads through its parent's item,
     * because the parent is the task the runner sees.
     *
     * Owned by the task, so it never moves and needs no table: a region
     * rebuild with four hundred loads out has four hundred tasks, each with
     * its item where it always was.
     */
    struct ToriRS_IOItem io;

    /*
     * The fan-out this task belongs to, or NULL.
     *
     * A task queued as a SIBLING on another task's behalf (Task_Spawn)
     * carries a pointer to that task's outstanding count, and the queue
     * decrements it when this task ends -- however it ends. That is what lets
     * the parent wait for "every load I queued has finished" (PT_TASK_JOIN)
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
     * or NULL: a sibling counted on no task (a job's root,
     * ToriRS_TaskJob_Start), or one whose parent let it go
     * (ToriRS_TaskQueue_DetachJoin clears both). With `inline_parent` it is
     * the whole of "who awaits whom": TaskRunner_PrintTree walks the two.
     */
    struct ToriRS_Task* join_parent;

    /*
     * The queue this task was added to (ToriRS_TaskQueue_Add), for as long as
     * it lives: unlinking it frees it, so the pointer is never stale while
     * the task can be read. NULL for a child run inline (TASK_AWAITEX), which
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

    /* The pump (TaskRunner::pump) in which this task last had a turn. The
     * runner stamps it before each run, so "every task gets a turn each
     * pump" can be kept -- a timed walk passes over only the tasks that
     * already had one -- and checked when the pump returns
     * (TaskRunner_PumpEnd). 0: never run. */
    uint32_t turn;
    /* The pump in which it stopped for its slice (returned SPENT). It is not
     * run again in that pump; the other tasks are, while the slice lasts
     * (TaskRunner_Step: a task that stops OF ITS OWN ACCORD -- the world
     * stage's "wait a frame" -- does not end the round for the rest). */
    uint32_t spent_pump;
    /* On a queue whose pass is the frame ledger's (TaskRunner::ledger): its
     * whole step is a unit of `turn_kind` (ledger/ledger_kinds.h), asked for
     * before the task is run. For a task that does one thing once what it
     * waited for is here (a continuation); a task that works in units asks for
     * them itself. */
    uint8_t turn_asked;
    uint8_t turn_kind;
    /* A detached SAVE (App_TaskDetachSave): its owner finishes it at exit
     * (App_TaskDetachedFinish) rather than dropping it with the queue. */
    uint8_t finish_at_exit;

    struct ToriRS_Task* next;
    struct ToriRS_Task* prev;

    /* The child this task is running inline (TASK_AWAITEX: the one in its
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
 * frame waits on is instead given time -- a slice -- and a long task on it
 * asks this whether the slice is over (TASK_YIELD_IF_SPENT).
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
    /** The deadline has been seen to pass; sticky for the rest of the pass. */
    int spent;
    /**
     * The task now running is having its guaranteed turn of this pump (the
     * pump guarantee: every task gets a turn whatever the clock says), so
     * the first time it asks, the answer is "not over" and it does one unit
     * of work. Set by the runner around that one run; the first ask clears
     * it. Without it a task whose loop asks before its first unit would be
     * "stepped" every pump and never move once the slice was short.
     */
    int grace;
    /**
     * This pass's queue is the one that is time-sliced: the background
     * queue (or a runner with no role, a test's). Set by the runner for the
     * pass it gives a deadline (TaskRunner_StepUntil), and by nothing else.
     *
     * Only the background queue is given a slice (the frame contract, app.h).
     * On any other the answer a task gets to "is the slice over?" is always
     * no: a blocking REBUILD's inline gather, which asks, runs on.
     */
    int sliced;
    /**
     * While set, the slice is the frame ledger's (ledger/ledger.h): "may the
     * next unit start" is asked of it, unit by unit, with what the unit is
     * (ToriRS_SliceRefuses), and neither the deadline above nor `grace`
     * decides. The owner's, for a pass (TaskRunner::ledger).
     */
    struct Ledger* ledger;
    /** The ledger refused the task now running its next unit: it stops, and
     *  the tasks behind it, whose units may be smaller, still run. */
    int refused;
    /**
     * The unit meter of a sliced pass (TaskRunnerProf::unit_limit_us): a
     * slice can be overrun by as much work as a task does between two asks
     * of "is the slice over?". Measurement only (task_profiling.h).
     */
    struct TaskSliceProf prof;
};

/** Must the task stop before its next unit: `amount` of `kind`
 *  (ledger/ledger_kinds.h)? Always no for a pass with no limit, without
 *  reading a clock; always no on a queue that is not time-sliced (`sliced`).
 *  Without a ledger it is the slice's deadline that says, and the first ask of
 *  a task's guaranteed turn is always a no. Once it is yes it stays yes until
 *  the task has stopped. */
static inline int
ToriRS_SliceRefuses(
    struct ToriRS_Slice* slice,
    int kind,
    uint32_t amount)
{
    assert(slice != NULL);
    if( slice->deadline_us == 0 )
        return 0;
    if( !slice->sliced )
        return 0;
    TaskProf_SliceAsk(&slice->prof);
    if( slice->ledger )
    {
        if( !slice->refused )
            slice->refused = !Ledger_Ask(slice->ledger, kind, amount, 0);
        return slice->refused;
    }
    if( slice->grace )
    {
        slice->grace = 0;
        return 0;
    }
    if( !slice->spent )
    {
        assert(slice->now_us);
        if( slice->now_us(slice->now_ud) >= slice->deadline_us )
            slice->spent = 1;
    }
    return slice->spent;
}

/** The same for a task that has units of several kinds ready and goes on to
 *  the next when one is refused: with a ledger, a no is that kind's alone and
 *  is not kept. */
static inline int
ToriRS_SliceRefusesKind(
    struct ToriRS_Slice* slice,
    int kind,
    uint32_t amount)
{
    int const refused = ToriRS_SliceRefuses(slice, kind, amount);
    if( slice->ledger )
        slice->refused = 0;
    return refused;
}

/** ToriRS_SliceRefuses for a small unit of no kind of its own. */
static inline int
ToriRS_SliceSpent(struct ToriRS_Slice* slice)
{
    return ToriRS_SliceRefuses(slice, LEDGER_SMALL, 1);
}

/*
 * The reads a pass has produced, and whose item "slot 0" names right now.
 *
 * Handed to Platform_IO_Process once per pass: every item queued since the
 * last hand-over goes out together, which is the whole of what makes a boot
 * stream instead of dribble. Nothing here outlives a pass except `task`,
 * which the queue sets around each run, and `slice`, which is the queue's.
 */
struct ToriRS_IOBatch
{
    /** The task whose item ToriRS_IO_TaskSlot answers with. Set by
     *  ToriRS_TaskQueue_RunTask around each run; a caller running a task by
     *  hand (task_run) sets it itself. */
    struct ToriRS_Task* task;
    /** Items queued since the last Process, in queue order. */
    struct ToriRS_IOItem** active;
    int active_count;
    int active_capacity;
    /** The queue's time limit for the pass in progress (none on most). */
    struct ToriRS_Slice slice;
    /** Where a task on this batch's queue opens a worker conversation
     *  (taskworker/taskworker.h): the service that decides its placement and
     *  carries its messages. Set once by the batch's owner (App_Init, a
     *  test); NULL on a batch nothing opens a worker from. */
    struct TaskWorker_Service* workers;
    /** Is the MAIN queue draining on `item` now -- does a parked main-queue
     *  task's wait reach the item's task? The executor asks before it sends
     *  a decompression to the worker thread (platform_worker_decode.h): what
     *  the main queue waits on is decompressed here and now. Set once by the
     *  batch's owner on the queues whose reads may be served off the game
     *  thread (App_Init: the parallel and deferred queues); NULL: always --
     *  every read of this batch is decompressed inline. */
    int (*needed_now)(
        void* ud,
        struct ToriRS_IOItem const* item);
    void* needed_now_ud;
};

struct ToriRS_TaskVTable
{
    int (*run)(
        struct ToriRS_Task* task,
        struct ToriRS_IOBatch* io);
    void (*free)(struct ToriRS_Task* task);
};

struct ToriRS_TaskQueue
{
    struct ToriRS_Task* head;
    struct ToriRS_Task* tail;
    /*
     * Where the children a task on this queue AWAITS go (Task_Spawn): set
     * once by the queue's owner (ToriRS_TaskQueue_SetChildren), NULL for "on
     * this queue itself". The client's main queue names the parallel queue,
     * because its head runs alone and its children must run beside it; the
     * parallel and background queues keep theirs (app.c, App_Init).
     */
    struct ToriRS_TaskQueue* children;
    /*
     * The DEFERRED queue: a task on it is DETACHED -- nothing on the main
     * queue awaits it, and it is given time rather than drained. Set once by
     * the queue's owner (ToriRS_TaskQueue_SetDeferred; the client's
     * background queue, App_Init). The one thing it decides today is where a
     * worker conversation runs (Task_Detached, taskworker/taskworker.h): only
     * a detached task may send work to a worker thread.
     */
    int deferred;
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

/**
 * The item a task means by `slot_id`.
 *
 * One item per task, so the only slot a task may name is 0. A task that
 * parked a read at 1 was once judged idle, given a different base next pass,
 * and took its answer off another task's slot; the sequence loader did
 * exactly that and it read as scattered "failed to decode".
 */
static inline struct ToriRS_IOItem*
ToriRS_IO_TaskSlot(
    struct ToriRS_IOBatch* io,
    int slot_id)
{
    assert(io != NULL);
    assert(slot_id == 0);
    assert(io->task != NULL);
    (void)slot_id;
    return &io->task->io;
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
    /*
     * A task freed with an answer it never consumed. The queue's Remove has
     * already asserted that a task which ENDED consumed its item; what reaches
     * here with one is a queue freed whole at shutdown, parked tasks and all.
     * A plain buffer is released below; an executor-typed object (archive,
     * reference table) has no deallocator this header can name and is leaked
     * deliberately -- freeing it with free() corrupts the executor's LRU.
     */
    if( task->io.kind == TORIRS_IOK_CACHE || task->io.kind == TORIRS_IOK_REFERENCE_TABLE )
    {
        task->io.data = NULL;
        task->io.data_size = 0;
    }
    ToriRS_IO_ClearItem(&task->io);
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

/** Run `task` once in the io context `io` names. The caller has set
 *  `io->task`: the queue does so around every run, and a child run inline by
 *  TASK_AWAITEX runs in its parent's context on purpose. */
static inline int
task_run(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io)
{
    assert(task != NULL);
    assert(io != NULL);
    assert(io->task != NULL);
    assert(task->vtable->run);

    assert(!task->parked);
    memset(&task->park_req, 0, sizeof(task->park_req));
    task->wants_render = 0;
    task->spent = 0;
    return task->vtable->run(task, io);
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
 * ASK TO PARK for the yield that follows (task_trigger.h has what a park is).
 * These only fill in the request; the macros below yield straight after, and
 * the queue that ran the task parks it. A trigger must be primed: awaiting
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

/*
 * Wait on `trigger` (primed: see ToriRS_TaskAskTrigger) until it fires or is
 * abandoned. Once: afterwards `(task)->woke` says how it ended, and the body
 * re-checks what it was waiting for -- a trigger "wait if one is coming" is
 *
 *     while( !done() && ToriRS_Trigger_Primed(t) )
 *         TASK_AWAIT_TRIGGER(task, pt, TORIRS_TASK_WAIT_TRIGGER, t);
 *
 * A suspension point.
 */
#define TASK_AWAIT_TRIGGER(task, pt, kind, trigger)                                                \
    do                                                                                             \
    {                                                                                              \
        ToriRS_TaskAskTrigger((task), (kind), (trigger));                                          \
        PT_YIELD(pt);                                                                              \
    } while( 0 )

/*
 * Wait until the count `*count_ptr` (a join: the siblings or the loads
 * counted on it) is 0. The decrement that takes it there makes the task
 * ready (ToriRS_CountDropped); nothing re-tests it in between. `kind` is
 * TORIRS_TASK_WAIT_JOIN or _ASSET. A suspension point.
 */
#define TASK_AWAIT_COUNT(task, pt, kind, count_ptr)                                                \
    do                                                                                             \
    {                                                                                              \
        while( *(count_ptr) > 0 )                                                                  \
        {                                                                                          \
            ToriRS_TaskAskCount((task), (kind), (count_ptr), 0);                                   \
            PT_YIELD(pt);                                                                          \
        }                                                                                          \
    } while( 0 )

/*
 * Wait until the count drops at all (one of its loads ended), not only to 0:
 * for a task that shows progress as each one lands. Returns at once on 0. A
 * suspension point.
 */
#define TASK_AWAIT_COUNT_DROP(task, pt, kind, count_ptr)                                           \
    do                                                                                             \
    {                                                                                              \
        if( *(count_ptr) > 0 )                                                                     \
        {                                                                                          \
            ToriRS_TaskAskCount((task), (kind), (count_ptr), 1);                                   \
            PT_YIELD(pt);                                                                          \
        }                                                                                          \
    } while( 0 )

/*
 * Wait for cycle `due` on `clock` ("not before cycle N"): the clock's owner
 * advancing it to `due` makes the task ready. Returns at once when the clock
 * is there already. A suspension point.
 */
#define TASK_AWAIT_CYCLE(task, pt, clock, due)                                                     \
    do                                                                                             \
    {                                                                                              \
        while( !ToriRS_CycleReached((clock)->now, (due)) )                                         \
        {                                                                                          \
            ToriRS_TaskAskCycle((task), TORIRS_TASK_WAIT_CYCLE, (clock), (due));                    \
            PT_YIELD(pt);                                                                          \
        }                                                                                          \
    } while( 0 )

/* Wait until `count` (the int a fan-out counts its siblings on) is 0: a JOIN.
 * PT_TASK_JOIN's shape for a task whose struct is not named `self`. */
#define TASK_AWAIT_JOIN(task, pt, count) TASK_AWAIT_COUNT(task, pt, TORIRS_TASK_WAIT_JOIN, &(count))

/* Wait until `count` (a join the assets table counts loads on, Assets_Await)
 * is 0: an ASSET wait. */
#define TASK_AWAIT_ASSETS(task, pt, count) TASK_AWAIT_COUNT(task, pt, TORIRS_TASK_WAIT_ASSET, &(count))

/*
 * Suspend so the frame loop can draw, and say what it should draw.
 *
 * Opt-in on purpose. The default remains that a task yields as often as it
 * likes and the runner settles all of it before publishing anything, which
 * is what keeps an ordinary frame from being torn into pieces by whatever
 * incidental IO a task happens to do. A task that wants the screen updated
 * mid-work has to say so here, and has to say what goes on it.
 *
 * PT_ prefix for the reason every other one has it: control leaves here and
 * comes back an unbounded amount of client activity later. See
 * PT_TASK_AWAITSELF for what that costs you.
 */
#define TASK_YIELD_TO_RENDER(task, pt, intent_, percent_, caption_)                            \
    do                                                                                         \
    {                                                                                          \
        (task)->wants_render = 1;                                                              \
        (task)->render.intent = (intent_);                                                     \
        (task)->render.percent = (percent_);                                                   \
        (task)->render.caption = (caption_);                                                   \
        PT_YIELD(pt);                                                                          \
    } while( 0 )

/*
 * Stop here if this queue's slice is over; carry straight on if it is not.
 *
 * For a long task on a queue that is given time rather than drained (the
 * background queue, task_runner.h): the runner checks its clock between
 * tasks, but a task that runs long inside one resume can only be stopped by
 * itself. On a queue with no slice this never yields and never reads a clock,
 * so the same task runs straight through when it is awaited inline on a
 * drained queue.
 *
 * The runner reports the stop as TASK_RUNNER_SPENT, not as progress, so
 * nobody steps the queue again within the same slice.
 */
#define TASK_YIELD_IF_SPENT(task, pt, io_)                                                     \
    TASK_YIELD_BEFORE(task, pt, io_, LEDGER_SMALL, 1)

/*
 * The same, saying what comes next: a unit of `kind_`, `amount_` large
 * (ledger/ledger_kinds.h). Placed BEFORE every unit that costs something, the
 * first one too: a step that begins with unasked work runs it in every frame,
 * whatever the frame has left.
 */
#define TASK_YIELD_BEFORE(task, pt, io_, kind_, amount_)                                       \
    do                                                                                         \
    {                                                                                          \
        if( ToriRS_SliceRefuses(&(io_)->slice, (kind_), (amount_)) )                           \
        {                                                                                      \
            (task)->spent = 1;                                                                 \
            PT_YIELD(pt);                                                                      \
        }                                                                                      \
    } while( 0 )

/* Append an item to this pass's batch; the list grows rather than refusing,
 * because a refusal here would be a bound on how much of the client's work
 * may be in flight, and no number is right for every scene. */
static inline void
push_active(
    struct ToriRS_IOBatch* io,
    struct ToriRS_IOItem* item)
{
    assert(io != NULL);
    assert(item != NULL);
    if( io->active_count == io->active_capacity )
    {
        io->active_capacity = io->active_capacity ? io->active_capacity * 2 : TORIRS_IO_MAX_ITEMS;
        io->active = ToriMem_Realloc(
            ToriMem_Process(), io->active, (size_t)io->active_capacity * sizeof(*io->active));
        assert(io->active);
    }
    io->active[io->active_count++] = item;
}

static inline struct ToriRS_IOBatch*
ToriRS_IOBatch_New(void)
{
    struct ToriRS_IOBatch* io = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(struct ToriRS_IOBatch));
    assert(io != NULL);
    return io;
}

static inline void
ToriRS_IOBatch_Free(struct ToriRS_IOBatch* io)
{
    assert(io != NULL);
    ToriMem_Free(ToriMem_Process(), io->active);
    ToriMem_Free(ToriMem_Process(), io);
}

/* The item a Queue* call fills: the task's own, which must be free -- a task
 * queuing over an answer it has not cleared would leak the payload, and one
 * queuing over a read still on the wire would have two answers land in one
 * place. */
static inline struct ToriRS_IOItem*
io_item_to_fill(
    struct ToriRS_IOBatch* io,
    int slot_id)
{
    struct ToriRS_IOItem* item = ToriRS_IO_TaskSlot(io, slot_id);
    int not_resident;

    assert(item->kind == TORIRS_IOK_NONE);
    assert(item->pending == 0);
    not_resident = item->not_resident;
    memset(item, 0, sizeof(*item));
    item->not_resident = not_resident;
    return item;
}

/* The task running now (or the child it runs inline) learned from an awaited
 * asset that what it loads cannot be had: not resident, nothing fetched
 * (ASSET_OUTCOME_NOT_RESIDENT). Recorded where its load reports its end
 * (ToriRS_IOItem::not_resident), so the outcome is passed up unchanged. */
static inline void
ToriRS_IO_NotResident(struct ToriRS_IOBatch* io)
{
    assert(io != NULL);
    ToriRS_IO_TaskSlot(io, 0)->not_resident++;
}

static inline void
ToriRS_IO_QueueCache(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int epoch,
    int table_id,
    int archive_id,
    int flags)
{
    struct ToriRS_IOItem* item;

    assert(io != NULL);
    assert(table_id >= 0);
    assert(archive_id >= 0);
    assert(flags >= 0);
    item = io_item_to_fill(io, slot_id);
    item->kind = TORIRS_IOK_CACHE;
    item->u.cache.epoch = epoch;
    item->u.cache.table_id = table_id;
    item->u.cache.archive_id = archive_id;
    item->u.cache.flags = flags;
    item->u.cache.keyed = 0;
    memset(item->u.cache.key, 0, sizeof(item->u.cache.key));
    push_active(io, item);
}

/* A dat2 CACHE read decrypted with `key` (a map square's loc archive; the
 * key a TORIRS_IOK_MAP_KEY read answered). */
static inline void
ToriRS_IO_QueueCacheKeyed(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int epoch,
    int table_id,
    int archive_id,
    int flags,
    int32_t const key[4])
{
    struct ToriRS_IOItem* item;

    assert(key);
    ToriRS_IO_QueueCache(io, slot_id, epoch, table_id, archive_id, flags);
    item = ToriRS_IO_TaskSlot(io, slot_id);
    item->u.cache.keyed = 1;
    memcpy(item->u.cache.key, key, sizeof(item->u.cache.key));
}

/* The platform's key for map square (map_x, map_z) (TORIRS_IOK_MAP_KEY). */
static inline void
ToriRS_IO_QueueMapKey(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int map_x,
    int map_z)
{
    struct ToriRS_IOItem* item;

    assert(io != NULL);
    assert(map_x >= 0);
    assert(map_x < 256);
    assert(map_z >= 0);
    assert(map_z < 256);
    item = io_item_to_fill(io, slot_id);
    item->kind = TORIRS_IOK_MAP_KEY;
    item->u.map_key.map_x = map_x;
    item->u.map_key.map_z = map_z;
    memset(item->u.map_key.key, 0, sizeof(item->u.map_key.key));
    push_active(io, item);
}

static inline void
ToriRS_IO_QueueConfigFile(
    struct ToriRS_IOBatch* io,
    int slot_id,
    const char* path)
{
    struct ToriRS_IOItem* item;

    assert(io != NULL);
    assert(path != NULL);
    item = io_item_to_fill(io, slot_id);
    item->kind = TORIRS_IOK_CONFIG_FILE;
    strcpy(item->u.config_file.path, path);
    push_active(io, item);
}

static inline void
ToriRS_IO_QueueScript(
    struct ToriRS_IOBatch* io,
    int slot_id,
    const char* path)
{
    struct ToriRS_IOItem* item;

    assert(io != NULL);
    assert(path != NULL);
    item = io_item_to_fill(io, slot_id);
    item->kind = TORIRS_IOK_SCRIPT;
    strcpy(item->u.script.path, path);
    push_active(io, item);
}

/** Read a client-owned file whole. `path` is used as given. */
static inline void
ToriRS_IO_QueueFileRead(
    struct ToriRS_IOBatch* io,
    int slot_id,
    const char* path)
{
    struct ToriRS_IOItem* item;

    assert(io != NULL);
    assert(path != NULL);
    item = io_item_to_fill(io, slot_id);
    item->kind = TORIRS_IOK_FILE_READ;
    snprintf(item->u.file.path, sizeof(item->u.file.path), "%s", path);
    push_active(io, item);
}

/**
 * Write `data` to `path`.
 *
 * The buffer is borrowed, not handed over: it must outlive the yield that waits
 * for this item, and freeing it is still the caller's job. The platform reads
 * it and reports only `error_code`.
 */
static inline void
ToriRS_IO_QueueFileWrite(
    struct ToriRS_IOBatch* io,
    int slot_id,
    const char* path,
    void* data,
    int data_size)
{
    struct ToriRS_IOItem* item;

    assert(io != NULL);
    assert(path != NULL);
    assert(data != NULL || data_size == 0);
    item = io_item_to_fill(io, slot_id);
    item->kind = TORIRS_IOK_FILE_WRITE;
    snprintf(item->u.file.path, sizeof(item->u.file.path), "%s", path);
    item->data = data;
    item->data_size = data_size;
    push_active(io, item);
}

/**
 * Make `count` groups of `table_id` resident, without decoding them.
 *
 * `ids` is borrowed for the duration of the request, as FILE_WRITE's bytes
 * are: it must outlive the yield that waits for this item, and freeing it is
 * still the caller's job. See TORIRS_IOK_CACHE_PREFETCH.
 */
static inline void
ToriRS_IO_QueueCachePrefetch(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int epoch,
    int table_id,
    int flags,
    int* ids,
    int count)
{
    struct ToriRS_IOItem* item;

    assert(io != NULL);
    assert(table_id >= 0);
    assert(flags >= 0);
    assert(count > 0);
    assert(ids != NULL);
    item = io_item_to_fill(io, slot_id);
    item->kind = TORIRS_IOK_CACHE_PREFETCH;
    item->u.cache.epoch = epoch;
    item->u.cache.table_id = table_id;
    item->u.cache.archive_id = count;
    item->u.cache.flags = flags;
    item->data = ids;
    item->data_size = count * (int)sizeof(int);
    push_active(io, item);
}

/**
 * Read the derived record `name` of the cache this executor serves (see
 * TORIRS_IOK_DERIVED_READ). Absent is error_code -1, an ordinary answer.
 */
static inline void
ToriRS_IO_QueueDerivedRead(
    struct ToriRS_IOBatch* io,
    int slot_id,
    char const* name)
{
    struct ToriRS_IOItem* item;

    assert(io != NULL);
    assert(name != NULL);
    assert(ToriRS_IO_DerivedNameValid(name));
    item = io_item_to_fill(io, slot_id);
    item->kind = TORIRS_IOK_DERIVED_READ;
    snprintf(item->u.derived.name, sizeof(item->u.derived.name), "%s", name);
    push_active(io, item);
}

/**
 * Replace the derived record `name` with `data_size` bytes of `data`.
 *
 * Borrowed, as FILE_WRITE's bytes are: they must outlive the yield that waits
 * for this item, and freeing them is still the caller's job.
 */
static inline void
ToriRS_IO_QueueDerivedWrite(
    struct ToriRS_IOBatch* io,
    int slot_id,
    char const* name,
    void* data,
    int data_size)
{
    struct ToriRS_IOItem* item;

    assert(io != NULL);
    assert(name != NULL);
    assert(ToriRS_IO_DerivedNameValid(name));
    assert(data != NULL || data_size == 0);
    assert(data_size >= 0);
    item = io_item_to_fill(io, slot_id);
    item->kind = TORIRS_IOK_DERIVED_WRITE;
    snprintf(item->u.derived.name, sizeof(item->u.derived.name), "%s", name);
    item->data = data;
    item->data_size = data_size;
    push_active(io, item);
}

static inline void
io_queue_cache_gather(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int epoch,
    int table_id,
    int flags,
    int first_id,
    int count,
    int keep)
{
    struct ToriRS_IOItem* item;

    assert(io != NULL);
    assert(table_id >= 0);
    assert(flags >= 0);
    assert(first_id >= 0);
    assert(count > 0);
    item = io_item_to_fill(io, slot_id);
    item->kind = TORIRS_IOK_CACHE_GATHER;
    item->u.cache.epoch = epoch;
    item->u.cache.table_id = table_id;
    item->u.cache.archive_id = first_id;
    item->u.cache.flags = flags;
    item->u.cache.count = count;
    item->u.cache.keep = keep;
    push_active(io, item);
}

/**
 * The raw containers of groups [first_id, first_id + count) of `table_id`
 * (see TORIRS_IOK_CACHE_GATHER). The answer is a NET buffer in `data`. The
 * client keeps the only copy from here on (IOItem_Cache::keep 0).
 */
static inline void
ToriRS_IO_QueueCacheGather(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int epoch,
    int table_id,
    int flags,
    int first_id,
    int count)
{
    io_queue_cache_gather(io, slot_id, epoch, table_id, flags, first_id, count, 0);
}

/**
 * As ToriRS_IO_QueueCacheGather, but the executor keeps its own copy of the
 * groups (IOItem_Cache::keep 1): for groups the client builds a resident
 * store from AND still reads through the executor afterwards (the config
 * groups the CS2 config store is built from, which the decoded config tables
 * read too).
 */
static inline void
ToriRS_IO_QueueCacheGatherKeep(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int epoch,
    int table_id,
    int flags,
    int first_id,
    int count)
{
    io_queue_cache_gather(io, slot_id, epoch, table_id, flags, first_id, count, 1);
}

/** How many of a prefetch's groups landed, once the item has been answered. */
static inline int
ToriRS_IO_PrefetchLanded(
    struct ToriRS_IOBatch* io,
    int slot_id)
{
    struct ToriRS_IOItem* item;

    assert(io != NULL);
    item = ToriRS_IO_TaskSlot(io, slot_id);
    assert(item->kind == TORIRS_IOK_CACHE_PREFETCH);
    return item->error_code == 0 ? item->data_size : 0;
}

static inline void
ToriRS_IO_QueueReferenceTable(
    struct ToriRS_IOBatch* io,
    int slot_id,
    int table_id)
{
    struct ToriRS_IOItem* item;

    assert(io != NULL);
    assert(table_id >= 0);
    item = io_item_to_fill(io, slot_id);
    item->kind = TORIRS_IOK_REFERENCE_TABLE;
    item->u.reference_table.table_id = table_id;
    push_active(io, item);
}

/** The executor has taken this pass's batch. The items stay wherever they
 *  are -- what is outstanding is on them, not here. */
static inline void
ToriRS_IOBatch_Reset(struct ToriRS_IOBatch* io)
{
    assert(io != NULL);
    io->active_count = 0;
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
 * inline (TASK_AWAITEX) the queue of the queued task at the top of its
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

/** Mark `queue` as the deferred queue (ToriRS_TaskQueue::deferred). Set
 *  once, by the queue's owner. */
static inline void
ToriRS_TaskQueue_SetDeferred(struct ToriRS_TaskQueue* queue)
{
    assert(queue != NULL);
    queue->deferred = 1;
}

/**
 * Is `task` running DETACHED: on the deferred queue, or run inline by a task
 * that is? A task on no queue (run by hand) is not.
 */
static inline int
Task_Detached(struct ToriRS_Task const* task)
{
    struct ToriRS_TaskQueue const* queue;

    assert(task != NULL);
    queue = Task_QueueOf(task);
    return queue && queue->deferred;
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
 * `parent`), for a PT_TASK_JOIN on it. The child goes where the children of
 * the parent's queue go (Task_ChildQueue): a task on the main queue puts it
 * on the parallel queue, one on the parallel queue on the parallel queue, one
 * on the background queue on the background queue. No call site names a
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
 * Task_Spawn onto a queue the CALLER names: a loader's DETACHED HEAVY HALF.
 * A table load runs on the parallel queue, pumped without a clock; the work
 * it has to compute once its reads are in -- a music unpack or decode, a
 * rev-727 sample decode, the world map's decode, a sound render's client --
 * goes to the deferred queue (CacheProvider::compute_queue), time-sliced, and
 * the loader joins it. A main-queue task waiting on such a load has the half
 * finished in place (App_TaskNeededNowFinish). Anything else spawns with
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
 * parent task: what a non-task owner of a count uses (a job's root,
 * ToriRS_TaskJob_Start), and the tests of the queue itself. A task awaiting
 * its own children uses Task_Spawn. `task` may be NULL (not counted), as
 * there. Returns how many tasks were queued (0 or 1).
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

    /*
     * A task ends with its item consumed and nothing on the wire. One that
     * ends holding a landed answer never stepped the child that asked for it
     * (a protothread resumed into the wrong switch does exactly this), and
     * one that ends with a read still pending leaves the executor an item to
     * fill that is about to be freed. Both are the task's bug; stop here.
     */
    assert(task->io.kind == TORIRS_IOK_NONE);
    assert(task->io.pending == 0);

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
 * Run ONE task, once, and reap it if it finished.
 *
 * WHICH task to run is the runner's decision (TaskRunner_Step), because that
 * is where a task's item can be seen to be answered or not. This is the part
 * that is genuinely the queue's: run it in its own io context, translate the
 * protothread's answer, and unlink it when it ends.
 *
 * Returns one of TORIRS_ASYNCIO_STAT_*. On DONE the task has been freed and
 * the caller must not touch it again.
 */
static inline int
ToriRS_TaskQueue_RunTask(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_IOBatch* io,
    struct ToriRS_Task* task)
{
    int res;

    assert(queue != NULL);
    assert(io != NULL);
    assert(task != NULL);

    /* A parked task is not run: only what it parked on makes it ready. */
    assert(!task->parked);
    io->task = task;
    task->answer_landed = 0;
    res = task_run(task, io);
    io->task = NULL;

    switch( res )
    {
    case PT_YIELDED:
        /* It asked to wait (on a trigger, a count, a cycle): park it, here,
         * on behalf of whichever child asked. It made progress getting
         * there; from now on the runner passes over it. */
        if( task->park_req.on != TORIRS_PARK_NONE )
        {
            ToriRS_TaskPark(ToriRS_TaskQueue_Triggers(queue), task);
            return TORIRS_ASYNCIO_STAT_YIELD;
        }
        /* Asked for a frame before it is resumed. Still queued, still parked,
         * so its request is intact for the caller to read. */
        if( task->wants_render )
            return TORIRS_ASYNCIO_STAT_RENDER;
        /* Stopped for its queue's slice (TASK_YIELD_IF_SPENT): ready, but not
         * to be run again until the queue is given time again. */
        if( task->spent )
            return TORIRS_ASYNCIO_STAT_SPENT;
        /* Parked on IO, or simply slicing. Either way it made progress. */
        return TORIRS_ASYNCIO_STAT_YIELD;
    case PT_ENDED:
        /* Clean completion (reached PT_END). Logged only under
         * TORIRS_TASK_LOG; a task that failed prints its own diagnostic
         * before exiting. */
        if( torirs_task_log_enabled() )
            fprintf(stderr, "Task %s completed\n", task->name);
        task->completed = 1;
        ToriRS_TaskQueue_Remove(queue, task);
        return TORIRS_ASYNCIO_STAT_DONE;
    case PT_EXITED:
        /* Early return via PT_EXIT. Some are benign guard clauses; others
         * follow an error the task already logged. */
        if( torirs_task_log_enabled() )
            fprintf(stderr, "Task %s exited early (PT_EXIT)\n", task->name);
        task->completed = 1;
        ToriRS_TaskQueue_Remove(queue, task);
        return TORIRS_ASYNCIO_STAT_DONE;
    default:
        fprintf(stderr, "Task %s exited with unknown result\n", task->name);
        assert(0);
        return TORIRS_ASYNCIO_STAT_ERROR;
    }
}

/*
 * Drain the head, and only the head: strict FIFO, with no platform in the
 * loop. Tests drive a queue with this; the client drives its queues through
 * TaskRunner_Step, whose `parallel` flag is where the FIFO/overlap choice
 * lives. Returns when the head yields for any reason, is parked, or when the
 * queue empties.
 */
static inline int
ToriRS_TaskQueue_Run(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_IOBatch* io)
{
    assert(queue != NULL);
    while( queue->head != NULL )
    {
        int stat;
        /* A parked head waits for what it parked on, and nothing behind it
         * may overtake it. */
        if( queue->head->parked )
            return TORIRS_ASYNCIO_STAT_YIELD;
        stat = ToriRS_TaskQueue_RunTask(queue, io, queue->head);
        if( stat != TORIRS_ASYNCIO_STAT_DONE )
            return stat;
    }
    return TORIRS_ASYNCIO_STAT_DONE;
}

static inline void
ToriRS_TaskQueue_Free(struct ToriRS_TaskQueue* queue)
{
    assert(queue != NULL);
    while( queue->head != NULL )
    {
        struct ToriRS_Task* task = queue->head;
        queue->head = task->next;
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
 * child_expr is evaluated once and stored in (pt)->user across yields.
 *
 * The child runs in the PARENT's io context: its reads are the parent's
 * reads, in the parent's item, because the parent is the task the runner
 * sees. So too its block and its render request, carried up below.
 */
#define TASK_AWAITEX(task, pt, ctx, child_expr)                                                    \
    do                                                                                             \
    {                                                                                              \
        (pt)->lc = __LINE__;                                                                       \
        if( !(pt)->user )                                                                          \
            (pt)->user = (child_expr);                                                             \
        (task)->inline_child = (pt)->user;                                                         \
        (task)->inline_child->inline_parent = (task);                                              \
        __attribute__((fallthrough));                                                              \
    case __LINE__:                                                                                 \
    {                                                                                              \
        struct ToriRS_Task* _child = (pt)->user;                                                   \
        int _await_res;                                                                            \
        _child->woke = (task)->woke;                                                               \
        _await_res = task_run(_child, ctx);                                                        \
        if( _await_res != PT_ENDED && _await_res != PT_EXITED )                                    \
        {                                                                                          \
            if( _child->wants_render )                                                             \
            {                                                                                      \
                (task)->wants_render = 1;                                                          \
                (task)->render = _child->render;                                                   \
            }                                                                                      \
            if( _child->park_req.on )                                                              \
                (task)->park_req = _child->park_req;                                               \
            if( _child->spent )                                                                    \
                (task)->spent = 1;                                                                 \
            return _await_res;                                                                     \
        }                                                                                          \
        _child->completed = 1;                                                                     \
        (task)->inline_child = NULL;                                                               \
        task_free(_child);                                                                         \
        (pt)->user = NULL;                                                                         \
    }                                                                                              \
    } while( 0 )

/**
 * Like TASK_AWAITEX, but skip when child_expr evaluates to NULL
 * (CreateTask_*Load returns NULL when already cached).
 */
#define TASK_AWAITEX_IF(task, pt, ctx, expr)                                                       \
    do                                                                                             \
    {                                                                                              \
        (pt)->lc = __LINE__;                                                                       \
        if( !(pt)->user )                                                                          \
            (pt)->user = (expr);                                                                   \
        (task)->inline_child = (pt)->user;                                                         \
        if( (task)->inline_child )                                                                 \
            (task)->inline_child->inline_parent = (task);                                          \
        __attribute__((fallthrough));                                                              \
    case __LINE__:                                                                                 \
    {                                                                                              \
        struct ToriRS_Task* _child = (pt)->user;                                                   \
        if( _child )                                                                               \
        {                                                                                          \
            int _await_res;                                                                        \
            _child->woke = (task)->woke;                                                           \
            _await_res = task_run(_child, ctx);                                                    \
            if( _await_res != PT_ENDED && _await_res != PT_EXITED )                                \
            {                                                                                      \
                if( _child->wants_render )                                                         \
                {                                                                                  \
                    (task)->wants_render = 1;                                                      \
                    (task)->render = _child->render;                                               \
                }                                                                                  \
                if( _child->park_req.on )                                                          \
                    (task)->park_req = _child->park_req;                                           \
                if( _child->spent )                                                                \
                    (task)->spent = 1;                                                             \
                return _await_res;                                                                 \
            }                                                                                      \
            _child->completed = 1;                                                                 \
            (task)->inline_child = NULL;                                                           \
            task_free(_child);                                                                     \
        }                                                                                          \
        (pt)->user = NULL;                                                                         \
    }                                                                                              \
    } while( 0 )

/**
 * PT_ prefix, matching PT_BEGIN/PT_INIT/PT_END: these SUSPEND the protothread.
 *
 * The prefix is the point. Control leaves this function here and comes back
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
 */
#define PT_TASK_AWAITSELF(expr) TASK_AWAITEX(&(self->task), &(self->pt), io, expr)

/**
 * Publish a frame showing `intent` at `percent` saying `caption`, then
 * carry on. @see TASK_YIELD_TO_RENDER.
 */
#define PT_TASK_YIELD_TO_RENDER(intent_, percent_, caption_)                                   \
    TASK_YIELD_TO_RENDER(&(self->task), &(self->pt), (intent_), (percent_), (caption_))

/**
 * Stop here if the queue's slice is over. @see TASK_YIELD_IF_SPENT. A
 * suspension point when it yields -- see PT_TASK_AWAITSELF.
 */
#define PT_TASK_YIELD_IF_SPENT() TASK_YIELD_IF_SPENT(&(self->task), &(self->pt), io)
#define PT_TASK_YIELD_BEFORE(kind_, amount_)                                                   \
    TASK_YIELD_BEFORE(&(self->task), &(self->pt), io, kind_, amount_)

/**
 * Like PT_TASK_AWAITSELF, but skip when child_expr evaluates to NULL
 * (CreateTask_*Load returns NULL when already cached). Still a suspension
 * point whenever the expression is non-NULL -- see above.
 */
#define PT_TASK_AWAITSELF_IF(expr) TASK_AWAITEX_IF(&(self->task), &(self->pt), io, expr)

/**
 * Wait until every sibling counted by `join_field` (an int on `self`, filled
 * by Task_Spawn) has ended.
 *
 * The siblings run on the queue Task_Spawn chose -- for a task on the main or
 * the parallel queue, the parallel queue, where the runner puts all their
 * reads on the wire together -- and the parent PARKS on
 * the count (TASK_AWAIT_COUNT): it is not stepped until the last sibling's
 * end takes the count to zero. Unlike a residency wait it needs no budget: a
 * task always ends, so the count always reaches zero.
 *
 * A PT_ suspension point; see PT_TASK_AWAITSELF for what that costs you.
 */
#define PT_TASK_JOIN(join_field) TASK_AWAIT_JOIN(&(self)->task, &(self)->pt, (self)->join_field)

/** Wait on `trigger` once (TASK_AWAIT_TRIGGER, kind TRIGGER). A suspension
 *  point. */
#define PT_TASK_AWAIT_TRIGGER(trigger)                                                             \
    TASK_AWAIT_TRIGGER(&(self)->task, &(self)->pt, TORIRS_TASK_WAIT_TRIGGER, (trigger))

#endif
