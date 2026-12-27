#ifndef COOP_DESK_H
#define COOP_DESK_H

/*
 * DESK: how one owner of state starts sealed tasks and gets results back. The
 * game has one. It leaves RUN, URGENT and CANCEL in `out`, takes PARTs, and
 * knows no loop, no thread and no store.
 *
 * Two ways to start one:
 *
 *   await    somebody waits: the parts go to its CoopAwait as they come.
 *   detach   nobody waits: each part becomes a LANDING, which the owner takes
 *            when it is ready to change its state, in the order the tasks
 *            were started, whatever order they finished in.
 *
 * One task may serve several waiters: the same `share` (not 0) of the same
 * kind is one run. A waiter belongs to a SCOPE; closing the scope lets its
 * waiters go, awaiters with COOP_CANCELLED, and a task whose last waiter went
 * is cancelled. A detached start names its TARGET (not 0), what its result
 * will be written to: a newer one for the same target replaces the older.
 *
 * Uses: idmap, port, parcel, mem.
 */

#include "coop/coop_idmap.h"
#include "coop/coop_port.h"

#include <stdint.h>

#define COOP_SCOPES_MAX 16
#define COOP_AWAIT_MAX 8
#define COOP_SCOPE_ROOT 0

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

struct CoopLanding
{
    /* The owner's own words for what this is and what it goes to. */
    int what;
    int arg;
    uint64_t target;
    int scope;
    /* Its start's place in the order of starts, and its place in the result. */
    int order;
    int part;
    int last;
    enum CoopStatus status;
    struct CoopParcel* parcel;
};

struct CoopPending;
struct CoopDeskTask;

struct CoopDesk
{
    int owner;
    int scope_parent[COOP_SCOPES_MAX];
    int next_id;
    int next_order;
    struct CoopIdMap tasks;
    /* By kind and share. */
    struct CoopIdMap shared;
    /* Detached waiters by target. */
    struct CoopIdMap targets;
    struct CoopWaiter* scopes[COOP_SCOPES_MAX];
    /* A heap of what has come and is not landed: the next to land first. */
    struct CoopPending** pending;
    int pending_count;
    int pending_capacity;
    struct CoopAwait* first_woken;
    struct CoopPort out;
};

void
CoopDesk_Init(
    struct CoopDesk* desk,
    int owner);

/* `scope` closes when `parent` does. */
void
CoopDesk_SetParent(
    struct CoopDesk* desk,
    int scope,
    int parent);

/* Takes `in`. Returns the slot of `await`. */
int
CoopDesk_Await(
    struct CoopDesk* desk,
    int kind,
    uint64_t share,
    struct CoopParcel* in,
    int scope,
    int urgent,
    struct CoopAwait* await);

/* Takes `in`. */
void
CoopDesk_Detach(
    struct CoopDesk* desk,
    int kind,
    uint64_t share,
    struct CoopParcel* in,
    int scope,
    uint64_t target,
    int what,
    int arg);

/* The task of `kind` with `share` that is under way, or 0. */
int
CoopDesk_Find(
    struct CoopDesk const* desk,
    int kind,
    uint64_t share);

/* Somebody waits for task `id` now. */
void
CoopDesk_Urgent(
    struct CoopDesk* desk,
    int id);

/* Close `scope` and every scope under it. */
void
CoopDesk_Close(
    struct CoopDesk* desk,
    int scope);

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

/* 1: `*landing` is the next to land, its parcel the caller's. 0: none. */
int
CoopDesk_Land(
    struct CoopDesk* desk,
    struct CoopLanding* landing);

/* The landing of `order` and `part`, if it has come: a replay's. */
int
CoopDesk_LandExactly(
    struct CoopDesk* desk,
    int order,
    int part,
    struct CoopLanding* landing);

/* Nothing under way and nothing to land. */
int
CoopDesk_Idle(struct CoopDesk const* desk);

/* Let everything go and free everything. */
void
CoopDesk_Clear(struct CoopDesk* desk);

#endif
