#ifndef TASK_DESK_H
#define TASK_DESK_H

/*
 * DESK: how one owner of state starts sealed tasks and gets their results. The game
 * has one. It leaves RUN, URGENT and CANCEL in `out`, takes PARTs, and knows no loop,
 * no thread and no store.
 *
 * Who starts one waits for it: the parts go to its TaskAwait as they come. One task may
 * serve several: the same `share` (not 0) of the same kind is one run. When the last of
 * them lets go, it is cancelled.
 *
 * What a result is written to, in what order, and what a newer one replaces is its
 * owner's.
 *
 * Uses: idmap, port, parcel, mem.
 */

#include "task/task_idmap.h"
#include "task/task_port.h"

#include <stdint.h>

#define TASK_AWAIT_MAX 8

struct TaskWaiter;

/* What one waiter awaits: up to TASK_AWAIT_MAX tasks. Zeroed storage is one
 * that awaits nothing. */
struct TaskAwait
{
    /* Tasks that have not ended. */
    int waiting;
    int count;
    struct
    {
        /* The task. */
        int id;
        enum TaskStatus status;
        /* Its parts so far, in order. */
        struct TaskPort parts;
        struct TaskWaiter* waiter;
    } slots[TASK_AWAIT_MAX];
    /* Something came since TaskDesk_NextWoken last said so. */
    int woken;
    struct TaskAwait* next_woken;
};

struct TaskDesk
{
    int owner;
    int next_id;
    struct TaskIdMap tasks;
    /* By kind and share. */
    struct TaskIdMap shared;
    struct TaskAwait* first_woken;
    struct TaskPort out;
};

void
TaskDesk_Init(
    struct TaskDesk* desk,
    int owner);

/* Takes `in`. Returns the slot of `await`. */
int
TaskDesk_Await(
    struct TaskDesk* desk,
    int kind,
    uint64_t share,
    struct TaskParcel* in,
    int urgent,
    struct TaskAwait* await);

/* The task of `kind` with `share` that is under way, or 0. */
int
TaskDesk_Find(
    struct TaskDesk const* desk,
    int kind,
    uint64_t share);

/* Task `id` is waited for now. */
void
TaskDesk_Urgent(
    struct TaskDesk* desk,
    int id);

/* `await` goes away: what it still waits for is let go, what came is freed. */
void
TaskDesk_LetGo(
    struct TaskDesk* desk,
    struct TaskAwait* await);

/* A PART. Takes its parcel. One for a task that was let go is dropped. */
void
TaskDesk_Take(
    struct TaskDesk* desk,
    struct TaskMsg part);

/* An await that something came for since the last call, or NULL. */
struct TaskAwait*
TaskDesk_NextWoken(struct TaskDesk* desk);

/* The next part of `slot` that has come, the caller's, or NULL. */
struct TaskParcel*
TaskAwait_TakePart(
    struct TaskAwait* await,
    int slot);

/* Nothing is under way. */
int
TaskDesk_Idle(struct TaskDesk const* desk);

/* Free everything. Nobody waits for anything any more. */
void
TaskDesk_Clear(struct TaskDesk* desk);

#endif
