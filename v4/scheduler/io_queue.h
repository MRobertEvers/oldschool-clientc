#ifndef V4_SCHEDULER_IO_QUEUE_H
#define V4_SCHEDULER_IO_QUEUE_H

/*
 * THE QUEUE OF REQUESTS TO THE PLATFORM: files, the cache, the account server. It is the only way
 * from the game to IO, for every kind of it, and it is data: the game calls nobody for it and never
 * waits.
 *
 *     while( GameCore_Step(core, io, ...) )     a Task puts a request in (io/io_door.h) and sleeps
 *                                               until its answer is here. True: something new is in
 *                                               the queue
 *         PlatformX_PumpIO(px, io);             the platform goes through it with
 *                                               IoQueue_NextRequest, and writes at each request how
 *                                               it stands
 *
 * NOBODY COUNTS ON AN ANSWER WHEN THE PLATFORM HAS HAD ITS TURN. A disk answers at once. In a
 * browser no read is answered before everything has returned to the page's event loop; then they
 * come one by one, and in another order. So "done", "not yet" and "later" are all ordinary, and the
 * platform is never called twice for the same request: the loop above ends without an answer too.
 *
 * The platform does all that is in the queue, and knows nothing of time. How much is asked for at
 * once is the scheduler's to decide.
 *
 * What is written to one file twice is written in the order of the queue.
 */
#include "io/io_door.h"
#include "mem/torirs_mem.h"
#include "task/asyncio.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

/* Why Tasks have stopped (GameCoreScheduler_RunUntil). The first of these that is so. */
enum TasksStopReason
{
    TASKS_NEED_IO,          /* there is something new in the queue */
    TASKS_HAVE_SEALED_TURN, /* a sealed one has its turn: GameCore gives it, and calls again */
    TASKS_WAIT_FOR_IO,      /* for a read, the network or the background thread */
    TASKS_OUT_OF_TIME,      /* what they would do next is not over by then */
    TASKS_IDLE              /* until something happens, or the next frame begins */
};
/* How a request stands: ToriRS_IOItem::pending. */
enum IoState
{
    IO_DONE = 0, /* its answer is in it */
    /* ---- by the scheduler ---- */
    IO_REQUESTED = -1,         /* do it, even if the disk has to be waited for */
    IO_REQUESTED_IF_FAST = -2, /* do it, or say IO_WOULD_BLOCK */
    /* ---- by the platform ---- */
    IO_WOULD_BLOCK = -3, /* for the disk: the background thread is to have it first */
    IO_IN_PROGRESS = -4, /* its answer comes from outside: the platform looks for it again by
                          * itself, with IoQueue_NextRequest */
    /* Greater than 0: a number of whoever has it. He finds it with IoQueue_FindRequest when his
     * answer is here, and keeps no pointer to it: the Task that asked may be gone. Numbers up to
     * this one are the platform's. */
    IO_PLATFORM_NUMBERS = 1 << 20
};

/* Requests of v4's own, beside v3's (enum ToriRS_IOKind). A Task awaits one like a read. What it is
 * about lies in a struct of the Task's, ToriRS_IOItem::data, until it is answered:
 * IoQueue_PutV4Request. */
enum IoV4Kind
{
    IO_V4_KINDS = 64,
    IO_CHECK_CACHE = IO_V4_KINDS, /* struct IoCacheCheck */
    IO_STORE_MAP_KEYS,            /* struct IoMapKeys */
    IO_STORE_SERVER_MAP,          /* struct IoServerMap */
    IO_UPLOAD                     /* struct SceneUploadRequest (scene/commands.h): onto the GPU */
};

/* Whether this is one of v4's own kinds of requests (enum IoV4Kind). */
static inline bool
IoQueue_IsV4Kind(struct ToriRS_IOItem const* item)
{
    assert(item);
    return (int)item->kind >= IO_V4_KINDS;
}

/* Answered when all of the cache is known to be as the server has it. */
struct IoCacheCheck
{
    int changed_table; /* the server has made this one anew. -1: none */
    int percent;       /* so far; written by the platform */
};

/* A map that did not come from a cache: a server of 225 sends it with the game's packets. From then
 * on it is read like any other, and whoever has read it before then waits for it. */
struct IoServerMap
{
    int square; /* x << 8 | z */
    bool locs;  /* or its ground */
    void const* bytes;
    int size; /* 0: there is none */
};

/* The server's keys for the locs of map squares: to be kept for the reads of those. */
struct IoMapKeys
{
    int count;
    struct
    {
        int map_x;
        int map_z;
        int32_t key[4];
    } squares[];
};

struct IoQueue
{
    struct ToriRS_IODoor* requests; /* in the order in which they were asked for */
};

/* The main loop's: made before the game, and freed after it. */
static inline struct IoQueue*
IoQueue_New(void)
{
    struct IoQueue* const queue =
        (struct IoQueue*)ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*queue));

    assert(queue);
    queue->requests = ToriRS_IODoor_New();
    return queue;
}

static inline void
IoQueue_Free(struct IoQueue* queue)
{
    if( !queue )
        return;
    ToriRS_IODoor_Free(queue->requests);
    ToriMem_Free(ToriMem_Process(), queue);
}

/* Called in a Task, with `door` of its pass, before TASK_AWAIT_READ. `what`: the struct that
 * belongs to this kind; it has to stay valid until the answer. */
static inline void
IoQueue_PutV4Request(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    enum IoV4Kind kind,
    void* what)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(what);
    item = io_ask_to_fill(ask);
    item->kind = (enum ToriRS_IOKind)kind;
    item->data = what;
    io_door_put(door, ask);
}

/* The same of IO_UPLOAD. `unit`: what the platform does for it, by which the scheduler learns its
 * price. The Task has said TASK_YIELD_BEFORE with it. */
static inline void
IoQueue_PutUpload(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    void* what,
    struct ToriRS_Unit unit)
{
    assert(unit.amount > 0);
    IoQueue_PutV4Request(door, ask, IO_UPLOAD, what);
    /* Nobody else writes these two of one of v4's own. */
    ask->item.error_code = unit.kind;
    ask->item.data_size = (int)unit.amount;
}

/* The kind and the amount of work that IoQueue_PutUpload was given. */
static inline struct ToriRS_Unit
IoQueue_GetUploadCost(struct ToriRS_IOItem const* upload)
{
    assert((int)upload->kind == IO_UPLOAD);
    return (struct ToriRS_Unit){ upload->error_code, (uint32_t)upload->data_size };
}

/* The request after `last` (NULL: the first) that the platform is to work on now: IO_REQUESTED,
 * IO_REQUESTED_IF_FAST or IO_IN_PROGRESS. NULL: no more. */
static inline struct ToriRS_IOItem*
IoQueue_NextRequest(
    struct IoQueue const* queue,
    struct ToriRS_IOItem const* last)
{
    struct ToriRS_IOAsk* ask;

    assert(queue);
    ask = last ? ToriRS_IO_AskOf(last)->next : queue->requests->first;
    while( ask && ask->item.pending != IO_REQUESTED && ask->item.pending != IO_REQUESTED_IF_FAST &&
           ask->item.pending != IO_IN_PROGRESS )
        ask = ask->next;
    return ask ? &ask->item : NULL;
}

/* The request that is in progress under this number. NULL: nobody waits for it any more. */
static inline struct ToriRS_IOItem*
IoQueue_FindRequest(
    struct IoQueue const* queue,
    int number)
{
    struct ToriRS_IOAsk* ask;

    assert(queue);
    assert(number > 0);
    ask = queue->requests->first;
    while( ask && ask->item.pending != number )
        ask = ask->next;
    return ask ? &ask->item : NULL;
}

#endif
