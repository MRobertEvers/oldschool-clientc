#ifndef TASK_WORKERS_H
#define TASK_WORKERS_H

/*
 * WORKERS: sealed tasks on the client's queues. A sealed task (task/task_sealed.h) sees the
 * bytes it is given and nothing of the client, so it may run on the worker thread. To
 * everything else it is a task:
 *
 *   - a task on a queue starts one and waits for it as for any other
 *     (CreateTask_Sealed);
 *   - those that are ready on this thread have their turns among the later queue's
 *     tasks, by age (ToriRS_TaskQueue::sealed), but one that is waited for now is run
 *     at once;
 *   - what they ask of the cache is read by a task a key: of the load queue where
 *     somebody waits for it now, else of the later one;
 *   - and a dat2 group, which is read as it is stored, is unpacked by a sealed task
 *     that this one awaits: at once, in steps, or on the worker, as the client says
 *     (TaskWorkers_SetPatience).
 *
 * The client has one (App::task_workers). Game thread only.
 */

#include "task/asyncio.h"
#include "task/task_desk.h"
#include "task/kinds/task_kinds.h"

struct CacheLibrary;
struct TaskOrder;
struct TaskWorkers;
struct ToriPlatform_WorkerThread;

/* `sliced`: the queue that is given time (the client's later queue).
 * `drained`: the one that is pumped until nothing on it can run; like the first,
 * a task on it can wait for work done in slices. They may be the same. `thread`:
 * the platform's worker, or NULL: all the work is done here, and nothing has to
 * be pumped. All borrowed; the queues are freed before the workers, and
 * the thread after it. */
struct TaskWorkers*
TaskWorkers_New(
    struct ToriRS_TaskQueue* sliced,
    struct ToriRS_TaskQueue* drained,
    struct ToriPlatform_WorkerThread* thread);

/* The records this thread's tasks need, and what a worker's have not got, are
 * `library`'s (borrowed, freed after the workers). Before the first task that
 * needs any. */
void
TaskWorkers_SetLibrary(
    struct TaskWorkers* workers,
    struct CacheLibrary* library);

/* Tasks of `kind` run here and never on a worker: this client's cache is one
 * that no worker reads. */
void
TaskWorkers_KeepHere(
    struct TaskWorkers* workers,
    enum TaskKind kind);

/* Accepts NULL. */
/* Where a line for each unit of a sealed task on this thread is written
 * (task_order.h), in a TASK_PROFILING build. Borrowed. */
void
TaskWorkers_SetOrder(
    struct TaskWorkers* workers,
    struct TaskOrder const* order);

void
TaskWorkers_Free(struct TaskWorkers* workers);

/* Take what the worker sent. Every pump; `worker_allowed` 0 (a frame-locked
 * run) stops what the worker has and runs it here. */
void
TaskWorkers_Pump(
    struct TaskWorkers* workers,
    int worker_allowed);

/* Has the worker work of ours: something may come from it before the next frame. */
int
TaskWorkers_Busy(struct TaskWorkers const* workers);

/* Is `task` one of its own, or of its library's: what sealed work on
 * this thread moves on by? For an owner that runs those and no others. */
int
TaskWorkers_Owns(
    struct TaskWorkers const* workers,
    struct ToriRS_Task const* task);

/* The cache changed under the client: bytes read before this are not used for
 * work started after it. */
void
TaskWorkers_CacheChanged(struct TaskWorkers* workers);

/* ---- a sealed task is a task ----------------------------------------------- */

/* What it came to. `part` is the asker's to free; NULL: there is none, and
 * `status` says why. `ended` is for one that looks and does not wait. */
struct SealedAnswer
{
    struct TaskParcel* part;
    enum TaskStatus status;
    int ended;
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
    struct TaskWorkers* workers,
    enum TaskKind kind,
    uint64_t share,
    struct TaskParcel* in,
    struct SealedAnswer* answer);

/* The same, for work too small to be worth a slice, that whoever is loading
 * something waits for: it runs at once whatever the queue, and its reads are
 * the drained queue's. */
struct ToriRS_Task*
CreateTask_SealedNow(
    struct TaskWorkers* workers,
    enum TaskKind kind,
    uint64_t share,
    struct TaskParcel* in,
    struct SealedAnswer* answer);

/* The same as CreateTask_Sealed, for work that answers in parts: each is given to
 * `take`, which owns it, as it comes, and the task ends when the work has. `answer`
 * says how, and has no part. */
struct ToriRS_Task*
CreateTask_SealedParts(
    struct TaskWorkers* workers,
    enum TaskKind kind,
    uint64_t share,
    struct TaskParcel* in,
    void (*take)(
        void* user,
        struct TaskParcel* part),
    void* user,
    struct SealedAnswer* answer);

/* The same as CreateTask_Sealed, for an owner that is no task and looks each frame
 * whether it has ended (the world stream's zones): begun here, not at the task's
 * first turn, and always sliced or the worker's. The owner answers for it: nothing that
 * asks whether the client is still loading counts it. To let go of it, take the task off
 * its queue (ToriRS_TaskQueue_Remove). */
struct ToriRS_Task*
CreateTask_SealedBegun(
    struct TaskWorkers* workers,
    enum TaskKind kind,
    uint64_t share,
    struct TaskParcel* in,
    struct SealedAnswer* answer);

/* A deadline: the work `share` of `kind` to its end now, on this thread, and
 * the tasks that await it run. 0: no such work is under way, or it waits for
 * bytes. */
int
TaskWorkers_FinishNow(
    struct TaskWorkers* workers,
    enum TaskKind kind,
    uint64_t share);

enum TaskPatience
{
    /* It is unpacked at once, on this thread. */
    TASK_NOW = 0,
    /* On the worker, if there is one to give it to and it is worth the way; else at
     * once. */
    TASK_NOW_OR_AWAY,
    /* On the worker likewise; else here, in slices. */
    TASK_WHEN_THERE_IS_TIME,
};

/*
 * When a group that was read is to be unpacked: `when` is asked with the task that has
 * read it (TaskWorkers_IsRead) and answers one of enum TaskPatience. With none it is
 * always TASK_NOW.
 */
void
TaskWorkers_SetPatience(
    struct TaskWorkers* workers,
    int (*when)(
        void* user,
        struct ToriRS_Task const* task),
    void* user);

/* How many are being unpacked in slices or on the worker. */
int
TaskWorkers_Unpacking(struct TaskWorkers const* workers);

/* The main queue waits for `task`, which is parked on a sealed task's work
 * (task_trigger.h, WAITED FOR): it is urgent from now on, here or on the worker, and a
 * group that is being unpacked is brought here. */
void
TaskWorkers_WaitedFor(
    struct TaskWorkers* workers,
    struct ToriRS_Task* task);

/* Is `task` one that reads for sealed tasks? The tasks that wait for it are
 * parked on the triggers it has primed. */
int
TaskWorkers_IsRead(struct ToriRS_Task const* task);

/* ---- the shelf ------------------------------------------------------------ */

/* TaskStore_Shelve: `key`, one of TASK_KEY_SHELF, answers `parcel` (taken). */
void
TaskWorkers_Shelve(
    struct TaskWorkers* workers,
    uint64_t key,
    struct TaskParcel* parcel);

/* Taken down, here and on every worker, with what tasks made of it. */
void
TaskWorkers_Unshelve(
    struct TaskWorkers* workers,
    uint64_t key);

/* What the session did, for its exit report. */
struct TaskWorkersStats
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

struct TaskWorkersStats
TaskWorkers_Stats(struct TaskWorkers const* workers);

#endif
