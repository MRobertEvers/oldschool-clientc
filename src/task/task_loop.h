#ifndef TASK_LOOP_H
#define TASK_LOOP_H

/*
 * LOOP: runs sealed tasks, a unit at a time. The game thread steps one between
 * its other work; a worker is one and nothing else. What it has to say -- a
 * part of a result, keys it lacks -- it leaves in `out`.
 *
 * It decides which task is next, never how long to go on: whoever steps it
 * owns the clock.
 *
 * Uses: archive, idmap, port, sealed, mem; task_ready.
 */

#include "task/task_archive.h"
#include "task/task_idmap.h"
#include "task/task_port.h"
#include "task/task_sealed.h"
#include "task/task_ready.h"

#define TASK_KINDS_MAX 32

/* A task in the loop. */
struct TaskRun
{
    int owner;
    int id;
    int run;
    int kind;
    int urgent;
    int begun;
    int parts;
    int rounds;
    struct TaskParcel* in;
    struct TaskSealed sealed;
    /* What its asks pinned, and how many are not answered yet. */
    struct TaskArchiveEntry* pinned[TASK_ASKS_MAX];
    struct TaskArchiveWait waits[TASK_ASKS_MAX];
    int pinned_count;
    int unanswered;
    /* It waits for what another task makes of its first answer. */
    int wait_kept;
    /* Its library has not answered yet; and it holds what it answered. */
    int needing;
    int holding;
    struct TaskParcel* have;
    /* Its place among the ready of its urgency, in the row of its kind. */
    struct TaskReady ready;
};

struct TaskLoop
{
    struct TaskSealedKind const* kinds;
    int kind_count;
    struct TaskIdMap runs;
    /* Ready to step: [urgent]. What counts their ages, and the row of each kind; NULL, a
     * kind's row is its number (TaskLoop_RunBeside). */
    struct TaskReadyList ready[2];
    struct TaskReadyList* ages;
    int const* rows;
    /* 1: a worker's (TaskSealed::away). */
    int away;
    struct TaskArchive archive;
    /* Its library, borrowed: whoever owns the loop sets it, before a HAVE. */
    void* library;
    struct TaskPort out;
    /* How often it asked, and for how much. */
    int asks_sent;
    int keys_asked;
};

/* `archive_bytes`: what it may keep of the cache with no task using it. */
void
TaskLoop_Init(
    struct TaskLoop* loop,
    struct TaskSealedKind const* kinds,
    int kind_count,
    size_t archive_bytes);

/* Before it is given anything: a runner has other tasks too and chooses among all of them,
 * from this loop's `ready[0]` and its own list. Their ages are counted in `ages`, and a
 * task of kind k is in row rows[k]. Both are lent. Whoever steps such a loop says whose
 * turn it is (TaskReadyList_Turn). */
void
TaskLoop_RunBeside(
    struct TaskLoop* loop,
    struct TaskReadyList* ages,
    int const* rows);

/* A RUN, URGENT, CANCEL, ANSWER, FORGET or HAVE. Takes its parcel. */
void
TaskLoop_Take(
    struct TaskLoop* loop,
    struct TaskMsg msg);

/* The task to step next, or NULL: urgent ones first, then the oldest that is ready.
 * `urgent_only`: no other. `skip_kinds`: bits of kinds not to step now. */
struct TaskRun*
TaskLoop_Next(
    struct TaskLoop const* loop,
    int urgent_only,
    uint32_t skip_kinds);

/* The task `id` of `owner`, or NULL. */
struct TaskRun*
TaskLoop_Find(
    struct TaskLoop const* loop,
    int owner,
    int id);

/* The first key that `run` waits for from its `*at`-th ask on, and `*at` past
 * it. 0: there is none. */
int
TaskLoop_NextMissing(
    struct TaskRun const* run,
    int* at,
    uint64_t* key);

/* One unit of `run`, which is ready, and what it came to. The run may be gone when
 * this returns. */
enum ToriRS_TaskStep
TaskLoop_Step(
    struct TaskLoop* loop,
    struct TaskRun* run);

/* Stop everything and free everything. */
void
TaskLoop_Clear(struct TaskLoop* loop);

#endif
