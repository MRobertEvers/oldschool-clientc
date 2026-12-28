#ifndef COOP_LOOP_H
#define COOP_LOOP_H

/*
 * LOOP: runs sealed tasks, a unit at a time. The game thread steps one between
 * its other work; a worker is one and nothing else. What it has to say -- a
 * part of a result, keys it lacks -- it leaves in `out`.
 *
 * It decides which task is next, never how long to go on: whoever steps it
 * owns the clock.
 *
 * Uses: archive, idmap, port, sealed, mem.
 */

#include "coop/coop_archive.h"
#include "coop/coop_idmap.h"
#include "coop/coop_port.h"
#include "coop/coop_sealed.h"

#define COOP_KINDS_MAX 32

/* A task in the loop. */
struct CoopRun
{
    int owner;
    int id;
    int run;
    int kind;
    int urgent;
    int begun;
    int parts;
    int rounds;
    struct CoopParcel* in;
    struct CoopSealed sealed;
    /* What its asks pinned, and how many are not answered yet. */
    struct CoopArchiveEntry* pinned[COOP_ASKS_MAX];
    struct CoopArchiveWait waits[COOP_ASKS_MAX];
    int pinned_count;
    int unanswered;
    /* It waits for what another task makes of its first answer. */
    int wait_kept;
    /* Its library has not answered yet; and it holds what it answered. */
    int needing;
    int holding;
    struct CoopParcel* have;
    /* Ready: its place in the list of its kind and urgency. */
    int ready;
    uint32_t ready_order;
    struct CoopRun* prev;
    struct CoopRun* next;
};

struct CoopRunList
{
    struct CoopRun* first;
    struct CoopRun* last;
};

struct CoopLoop
{
    struct CoopSealedKind const* kinds;
    int kind_count;
    struct CoopIdMap runs;
    /* Ready to step: [urgent][kind]. */
    struct CoopRunList ready[2][COOP_KINDS_MAX];
    uint32_t next_order;
    /* Of a kind of which small ones go first, the oldest is next. */
    int oldest_next;
    /* 1: a worker's (CoopSealed::away). */
    int away;
    struct CoopArchive archive;
    /* Its library, borrowed: whoever owns the loop sets it, before a HAVE. */
    void* library;
    struct CoopPort out;
    /* How often it asked, and for how much. */
    int asks_sent;
    int keys_asked;
};

/* `archive_bytes`: what it may keep of the cache with no task using it. */
void
CoopLoop_Init(
    struct CoopLoop* loop,
    struct CoopSealedKind const* kinds,
    int kind_count,
    size_t archive_bytes);

/* A RUN, URGENT, CANCEL, ANSWER, FORGET or HAVE. Takes its parcel. */
void
CoopLoop_Take(
    struct CoopLoop* loop,
    struct CoopMsg msg);

/* The task to step next, or NULL: urgent ones first, then the longest ready.
 * `urgent_only`: no other. `skip_kinds`: bits of kinds not to step now. */
struct CoopRun*
CoopLoop_Next(
    struct CoopLoop const* loop,
    int urgent_only,
    uint32_t skip_kinds);

/* The task `id` of `owner`, or NULL. */
struct CoopRun*
CoopLoop_Find(
    struct CoopLoop const* loop,
    int owner,
    int id);

/* The first key that `run` waits for from its `*at`-th ask on, and `*at` past
 * it. 0: there is none. */
int
CoopLoop_NextMissing(
    struct CoopRun const* run,
    int* at,
    uint64_t* key);

/* One unit of `run`, which is ready, and what it came to. The run may be gone when
 * this returns. */
enum ToriRS_TaskStep
CoopLoop_Step(
    struct CoopLoop* loop,
    struct CoopRun* run);

/* Stop everything and free everything. */
void
CoopLoop_Clear(struct CoopLoop* loop);

#endif
