#ifndef COOP_BRIDGE_H
#define COOP_BRIDGE_H

/*
 * BRIDGE between the coop runtime and the client's task queues, for as long as
 * the client's own work is asyncio tasks. It is the one place the two meet:
 *
 *   - a task on a queue awaits a sealed task as it does any other
 *     (CreateTask_Sealed), or takes what it makes part by part (struct CoopJob,
 *     TASK_AWAIT_PART);
 *   - those that are ready on this thread have their turns among the sliced queue's
 *     tasks, by age (ToriRS_TaskQueue::sealed), but one that is waited for now is run
 *     at once;
 *   - what the store lacks is read by a task a key: of the drained queue where
 *     somebody waits for it now, else of the sliced one;
 *   - and a dat2 group, which is read as it is stored, unpacked by a sealed task
 *     that this one awaits: at once, in steps, or on the worker, as the client says
 *     (CoopBridge_SetPatience).
 *
 * Game thread only.
 */

#include "asyncio.h"
#include "coop/coop_desk.h"
#include "coop/kinds/coop_kinds.h"

struct CacheLibrary;
struct TaskOrder;
struct CoopBridge;
struct ToriPlatform_WorkerThread;

/* `sliced`: the queue that is given time (the client's later queue).
 * `drained`: the one that is pumped until nothing on it can run; like the first,
 * a task on it can wait for work done in slices. They may be the same. `thread`:
 * the platform's worker, or NULL: all the work is done here, and nothing has to
 * be pumped. All borrowed; the queues are freed before the bridge, and
 * the thread after it. */
struct CoopBridge*
CoopBridge_New(
    struct ToriRS_TaskQueue* sliced,
    struct ToriRS_TaskQueue* drained,
    struct ToriPlatform_WorkerThread* thread);

/* The records this thread's tasks need, and what a worker's have not got, are
 * `library`'s (borrowed, freed after the bridge). Before the first task that
 * needs any. */
void
CoopBridge_SetLibrary(
    struct CoopBridge* bridge,
    struct CacheLibrary* library);

/* Tasks of `kind` run here and never on a worker: this client's cache is one
 * that no worker reads. */
void
CoopBridge_KeepHere(
    struct CoopBridge* bridge,
    enum CoopKind kind);

/* Accepts NULL. */
/* Where a line for each unit of a sealed task on this thread is written
 * (task_order.h), in a TASK_PROFILING build. Borrowed. */
void
CoopBridge_SetOrder(
    struct CoopBridge* bridge,
    struct TaskOrder const* order);

void
CoopBridge_Free(struct CoopBridge* bridge);

/* Take what the worker sent. Every pump; `worker_allowed` 0 (a frame-locked
 * run) stops what the worker has and runs it here. */
void
CoopBridge_Pump(
    struct CoopBridge* bridge,
    int worker_allowed);

/* Has the worker work of ours: something may come from it before the next frame. */
int
CoopBridge_WorkerBusy(struct CoopBridge const* bridge);

/* Is `task` one of the bridge's own, or of its library's: what sealed work on
 * this thread moves on by? For an owner that runs those and no others. */
int
CoopBridge_Owns(
    struct CoopBridge const* bridge,
    struct ToriRS_Task const* task);

/* The cache changed under the client: bytes read before this are not used for
 * work started after it. */
void
CoopBridge_CacheChanged(struct CoopBridge* bridge);

/* ---- one that answers once ------------------------------------------------- */

/* What it came to. `part` is the asker's to free; NULL: there is none, and
 * `status` says why. */
struct SealedAnswer
{
    struct CoopParcel* part;
    enum CoopStatus status;
};

/*
 * A sealed task as a task like any other: awaited with TASK_AWAIT_TASK, or
 * started beside others with Task_Spawn. `kind` is done from `in` (taken).
 * `share`, not 0, names the work: the same work under way is joined. `answer`
 * is storage of the one that awaits it, written as it ends. Waited for by the
 * main queue, or by hand on no queue, it runs here unsliced; from any other queue
 * it is sliced, or the worker's.
 */
struct ToriRS_Task*
CreateTask_Sealed(
    struct CoopBridge* bridge,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in,
    struct SealedAnswer* answer);

/* The same, for work too small to be worth a slice, that whoever is loading
 * something waits for: it runs at once whatever the queue, and its reads are
 * the drained queue's. */
struct ToriRS_Task*
CreateTask_SealedNow(
    struct CoopBridge* bridge,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in,
    struct SealedAnswer* answer);

/* ---- one that answers in parts --------------------------------------------- */

/* Each part is taken as it comes (TASK_AWAIT_PART): storage of the awaiting task,
 * zeroed before its start. */
struct CoopJob
{
    struct CoopBridge* bridge;
    struct ToriRS_Task* task;
    enum CoopKind kind;
    uint64_t share;
    struct CoopAwait await;
    struct ToriRS_Trigger wake;
    struct CoopJob* prev;
    struct CoopJob* next;
};

/* Start `kind` from `in` (taken) for `task`, the one running. `share`, not 0,
 * names the work: the same work under way is joined. On the main queue, or by
 * hand on no queue, it is needed now and runs here unsliced; from any other
 * queue it is sliced, or the worker's. */
void
CoopJob_Start(
    struct CoopBridge* bridge,
    struct ToriRS_Task* task,
    struct CoopJob* job,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in);

/* 1: a part has come, or the end. 0: the task is to wait (TASK_AWAIT_PART). */
int
CoopJob_Ready(struct CoopJob* job);

/* The next part, the caller's; NULL: that was the last. */
struct CoopParcel*
CoopJob_TakePart(struct CoopJob* job);

/* How it ended, once its last part was taken. */
enum CoopStatus
CoopJob_Status(struct CoopJob const* job);

/* The awaiting task's free: what is still running is let go. Accepts a job
 * never started. */
void
CoopJob_End(struct CoopJob* job);

/* Park the protothread until `job` has a part or has ended. */
#define TASK_AWAIT_PART(self, job)                                                                 \
    do                                                                                             \
    {                                                                                              \
        while( !CoopJob_Ready(job) )                                                               \
            PT_WAIT(&(self)->pt);                                                                  \
    } while( 0 )

/* A deadline: the work `share` of `kind` to its end now, on this thread, and
 * the tasks that await it run. 0: no such work is under way, or it waits for
 * bytes. */
int
CoopBridge_FinishNow(
    struct CoopBridge* bridge,
    enum CoopKind kind,
    uint64_t share);

enum CoopPatience
{
    /* It is unpacked at once, on this thread. */
    COOP_NOW = 0,
    /* On the worker, if there is one to give it to and it is worth the way; else at
     * once. */
    COOP_NOW_OR_AWAY,
    /* On the worker likewise; else here, in slices. */
    COOP_WHEN_THERE_IS_TIME,
};

/*
 * When a group that was read is to be unpacked: `when` is asked with the task that has
 * read it (CoopBridge_IsRead) and answers one of enum CoopPatience. With none it is
 * always COOP_NOW.
 */
void
CoopBridge_SetPatience(
    struct CoopBridge* bridge,
    int (*when)(
        void* user,
        struct ToriRS_Task const* task),
    void* user);

/* How many are being unpacked in slices or on the worker. */
int
CoopBridge_Unpacking(struct CoopBridge const* bridge);

/* The main queue waits for `task`, which is parked on a sealed task's work
 * (task_trigger.h, WAITED FOR): it is urgent from now on, here or on the worker, and a
 * group that is being unpacked is brought here. */
void
CoopBridge_WaitedFor(
    struct CoopBridge* bridge,
    struct ToriRS_Task* task);

/* Is `task` one that reads for sealed tasks? The tasks that wait for it are
 * parked on the triggers it has primed. */
int
CoopBridge_IsRead(struct ToriRS_Task const* task);

/* ---- polling -------------------------------------------------------------- */

/* As CoopJob_Start, for an owner that looks each frame and waits for nothing:
 * no task is woken. */
void
CoopJob_Open(
    struct CoopBridge* bridge,
    struct CoopJob* job,
    enum CoopKind kind,
    uint64_t share,
    struct CoopParcel* in);

/* 1: CoopJob_TakePart has one. */
int
CoopJob_HasPart(struct CoopJob const* job);

/* The next part's size, one at least; it has one. */
uint32_t
CoopJob_PartKb(struct CoopJob const* job);

/* 1: it has ended (CoopJob_Status), whatever parts are left to take. */
int
CoopJob_Ended(struct CoopJob const* job);

/* ---- the shelf ------------------------------------------------------------ */

/* CoopStore_Shelve: `key`, one of COOP_KEY_SHELF, answers `parcel` (taken). */
void
CoopBridge_Shelve(
    struct CoopBridge* bridge,
    uint64_t key,
    struct CoopParcel* parcel);

/* Taken down, here and on every worker, with what tasks made of it. */
void
CoopBridge_Unshelve(
    struct CoopBridge* bridge,
    uint64_t key);

/* What the session did, for its exit report. */
struct CoopBridgeStats
{
    int here;
    int worker;
    int run_again;
    /* Of them, those the worker had not the records for, and the kind of one that
     * was lacking last (enum AssetKind, and 1): the store does not keep what it is
     * given. */
    int lacked;
    int lacked_what;
    int urgent_sent;
    int asks;
    int keys;
    /* The archives read for them all, the worker's tasks' too. */
    int reads;
    /* The groups given to a worker to unpack, and those it has answered. */
    int unpacks_sent;
    int unpacks_answered;
};

struct CoopBridgeStats
CoopBridge_Stats(struct CoopBridge const* bridge);

#endif
