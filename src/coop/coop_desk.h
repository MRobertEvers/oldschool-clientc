#ifndef COOP_DESK_H
#define COOP_DESK_H

/*
 * DESK: how one owner of state starts sealed tasks and gets their results. The game
 * has one. It leaves RUN, URGENT and CANCEL in `out`, takes PARTs, and knows no loop,
 * no thread and no store.
 *
 * Who starts one waits for it: the parts go to its CoopAwait as they come. One task may
 * serve several: the same `share` (not 0) of the same kind is one run. When the last of
 * them lets go, it is cancelled.
 *
 * What a result is written to, in what order, and what a newer one replaces is its
 * owner's.
 *
 * Uses: idmap, port, parcel, mem.
 */

#include "coop/coop_idmap.h"
#include "coop/coop_port.h"

#include <stdint.h>

#define COOP_AWAIT_MAX 8

struct CoopWaiter;

/* What one waiter awaits: up to COOP_AWAIT_MAX tasks. Zeroed storage is one
 * that awaits nothing. */
struct CoopAwait
{
    /* Tasks that have not ended. */
    int waiting;
    int count;
    struct
    {
        /* The task. */
        int id;
        enum CoopStatus status;
        /* Its parts so far, in order. */
        struct CoopPort parts;
        struct CoopWaiter* waiter;
    } slots[COOP_AWAIT_MAX];
    /* Something came since CoopDesk_NextWoken last said so. */
    int woken;
    struct CoopAwait* next_woken;
};

struct CoopDesk
{
    int owner;
    int next_id;
    struct CoopIdMap tasks;
    /* By kind and share. */
    struct CoopIdMap shared;
    struct CoopAwait* first_woken;
    struct CoopPort out;
};

void
CoopDesk_Init(
    struct CoopDesk* desk,
    int owner);

/* Takes `in`. Returns the slot of `await`. */
int
CoopDesk_Await(
    struct CoopDesk* desk,
    int kind,
    uint64_t share,
    struct CoopParcel* in,
    int urgent,
    struct CoopAwait* await);

/* The task of `kind` with `share` that is under way, or 0. */
int
CoopDesk_Find(
    struct CoopDesk const* desk,
    int kind,
    uint64_t share);

/* Task `id` is waited for now. */
void
CoopDesk_Urgent(
    struct CoopDesk* desk,
    int id);

/* `await` goes away: what it still waits for is let go, what came is freed. */
void
CoopDesk_LetGo(
    struct CoopDesk* desk,
    struct CoopAwait* await);

/* A PART. Takes its parcel. One for a task that was let go is dropped. */
void
CoopDesk_Take(
    struct CoopDesk* desk,
    struct CoopMsg part);

/* An await that something came for since the last call, or NULL. */
struct CoopAwait*
CoopDesk_NextWoken(struct CoopDesk* desk);

/* The next part of `slot` that has come, the caller's, or NULL. */
struct CoopParcel*
CoopAwait_TakePart(
    struct CoopAwait* await,
    int slot);

/* Nothing is under way. */
int
CoopDesk_Idle(struct CoopDesk const* desk);

/* Free everything. Nobody waits for anything any more. */
void
CoopDesk_Clear(struct CoopDesk* desk);

#endif
