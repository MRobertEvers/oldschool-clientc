#include "coop/coop_dispatch.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* `loop` of a job no loop has. */
#define LOOP_NONE (-1)

struct CoopJob
{
    int owner;
    int id;
    int kind;
    int urgent;
    int loop;
    /* Which run of it is under way, and the parts passed on so far. */
    int run;
    int parts;
    /* It runs here and nowhere else: its worker died, was taken away, or lacked
     * what this thread has. */
    int here_only;
    struct CoopParcel* in;
    struct CoopJobList* list;
    struct CoopJob* prev;
    struct CoopJob* next;
};

static uint64_t
job_id(
    int owner,
    int id)
{
    return ((uint64_t)(uint32_t)owner << 32) | (uint32_t)id;
}

void
CoopDispatch_Init(
    struct CoopDispatch* dispatch,
    struct CoopSealedKind const* kinds,
    int kind_count,
    size_t room_here)
{
    assert(dispatch);
    assert(kinds);
    assert(kind_count > 0);
    memset(dispatch, 0, sizeof(*dispatch));
    dispatch->kinds = kinds;
    dispatch->kind_count = kind_count;
    dispatch->loops[0].room_bytes = room_here;
}

void
CoopDispatch_SetRoom(
    struct CoopDispatch* dispatch,
    int loop,
    size_t room_bytes)
{
    assert(dispatch);
    assert(loop > 0);
    assert(loop < COOP_LOOPS_MAX);
    dispatch->loops[loop].room_bytes = room_bytes;
}

/* ---- lists -------------------------------------------------------------- */

static void
list_remove(struct CoopJob* job)
{
    if( job->prev )
        job->prev->next = job->next;
    else
        job->list->first = job->next;
    if( job->next )
        job->next->prev = job->prev;
    else
        job->list->last = job->prev;
    job->prev = NULL;
    job->next = NULL;
    job->list = NULL;
}

static void
list_append(
    struct CoopJobList* list,
    struct CoopJob* job)
{
    assert(!job->list);
    job->list = list;
    job->prev = list->last;
    if( list->last )
        list->last->next = job;
    else
        list->first = job;
    list->last = job;
}

/* ---- a job's loop ------------------------------------------------------- */

static size_t
peak_of(
    struct CoopDispatch const* dispatch,
    struct CoopJob const* job)
{
    return dispatch->kinds[job->kind].peak_bytes;
}

static int
feeds(
    struct CoopDispatch const* dispatch,
    struct CoopJob const* job)
{
    return dispatch->kinds[job->kind].feeds_tasks;
}

static void
give(
    struct CoopDispatch* dispatch,
    struct CoopJob* job,
    int loop)
{
    struct CoopDispatchLoop* const to = &dispatch->loops[loop];

    list_remove(job);
    list_append(&to->jobs, job);
    to->job_count++;
    to->held_bytes += peak_of(dispatch, job);
    if( feeds(dispatch, job) )
        to->feeding_bytes += peak_of(dispatch, job);
    job->loop = loop;
    job->run++;
    if( loop == 0 )
        dispatch->given_here++;
    else
        dispatch->given_worker++;
    CoopPort_Put(&dispatch->to_loop,
        (struct CoopMsg){ .type = COOP_MSG_RUN,
            .owner = job->owner,
            .id = job->id,
            .run = job->run,
            .loop = loop,
            .kind = job->kind,
            .urgent = job->urgent,
            .parcel = CoopParcel_Hold(job->in) });
}

/* Off its loop's books, onto no list. */
static void
take_back(
    struct CoopDispatch* dispatch,
    struct CoopJob* job)
{
    if( job->loop != LOOP_NONE )
    {
        struct CoopDispatchLoop* const from = &dispatch->loops[job->loop];

        from->job_count--;
        from->held_bytes -= peak_of(dispatch, job);
        if( feeds(dispatch, job) )
            from->feeding_bytes -= peak_of(dispatch, job);
        job->loop = LOOP_NONE;
    }
    list_remove(job);
}

static void
wait_for_a_loop(
    struct CoopDispatch* dispatch,
    struct CoopJob* job)
{
    enum CoopWaits const as = job->urgent            ? COOP_WAITS_URGENT
                              : feeds(dispatch, job) ? COOP_WAITS_FEEDS
                                                     : COOP_WAITS_ANY;

    list_append(&dispatch->waiting[as], job);
}

static void
end(
    struct CoopDispatch* dispatch,
    struct CoopJob* job)
{
    take_back(dispatch, job);
    CoopIdMap_Remove(&dispatch->jobs, job_id(job->owner, job->id));
    CoopParcel_Free(job->in);
    ToriMem_Free(ToriMem_Assets(), job);
}

static void
tell_loop(
    struct CoopDispatch* dispatch,
    struct CoopJob const* job,
    enum CoopMsgType type)
{
    assert(job->loop != LOOP_NONE);
    CoopPort_Put(&dispatch->to_loop,
        (struct CoopMsg){ .type = type, .owner = job->owner, .id = job->id, .loop = job->loop });
}

static void
again_here(
    struct CoopDispatch* dispatch,
    struct CoopJob* job)
{
    take_back(dispatch, job);
    job->here_only = 1;
    dispatch->run_again++;
    wait_for_a_loop(dispatch, job);
}

/* ---- messages ----------------------------------------------------------- */

void
CoopDispatch_FromOwner(
    struct CoopDispatch* dispatch,
    struct CoopMsg msg)
{
    struct CoopJob* job;

    assert(dispatch);
    if( msg.type == COOP_MSG_RUN )
    {
        assert(msg.kind >= 0);
        assert(msg.kind < dispatch->kind_count);
        assert(msg.parcel);
        job = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*job));
        assert(job);
        job->owner = msg.owner;
        job->id = msg.id;
        job->kind = msg.kind;
        job->urgent = msg.urgent;
        job->loop = LOOP_NONE;
        job->in = msg.parcel;
        /* What is lent stays on its thread. */
        job->here_only = msg.parcel->lent.free != NULL;
        CoopIdMap_Put(&dispatch->jobs, job_id(job->owner, job->id), job);
        wait_for_a_loop(dispatch, job);
        return;
    }
    assert(!msg.parcel);
    job = CoopIdMap_Get(&dispatch->jobs, job_id(msg.owner, msg.id));
    /* Its last part is on its way to the owner. */
    if( !job )
        return;
    if( msg.type == COOP_MSG_CANCEL )
    {
        if( job->loop != LOOP_NONE )
            tell_loop(dispatch, job, COOP_MSG_CANCEL);
        end(dispatch, job);
        return;
    }
    assert(msg.type == COOP_MSG_URGENT);
    if( job->urgent )
        return;
    if( job->loop == LOOP_NONE )
    {
        list_remove(job);
        job->urgent = 1;
        wait_for_a_loop(dispatch, job);
        return;
    }
    job->urgent = 1;
    if( job->loop > 0 )
        dispatch->urgent_sent++;
    tell_loop(dispatch, job, COOP_MSG_URGENT);
}

void
CoopDispatch_FromLoop(
    struct CoopDispatch* dispatch,
    int loop,
    struct CoopMsg part)
{
    struct CoopJob* job;

    assert(dispatch);
    assert(part.type == COOP_MSG_PART);
    job = CoopIdMap_Get(&dispatch->jobs, job_id(part.owner, part.id));
    /* Of a task let go, or of an earlier run of it; or a part that an earlier
     * run gave already. */
    if( !job || job->loop != loop || job->run != part.run || part.part < job->parts )
    {
        CoopParcel_Free(part.parcel);
        return;
    }
    assert(part.part == job->parts);
    if( part.last && part.status == COOP_NOT_RESIDENT && loop > 0 &&
        dispatch->kinds[job->kind].else_here )
    {
        assert(!part.parcel);
        dispatch->lacked++;
        if( part.arg != 0 )
            dispatch->lacked_what = part.arg;
        again_here(dispatch, job);
        return;
    }
    job->parts++;
    if( part.last )
        end(dispatch, job);
    CoopPort_Put(&dispatch->to_owner, part);
}

/* ---- where a job goes --------------------------------------------------- */

/* The worker for `job`: `*could` says whether any could hold it at all. */
static int
pick_worker(
    struct CoopDispatch const* dispatch,
    struct CoopJob const* job,
    int* could)
{
    size_t const peak = peak_of(dispatch, job);
    int best = LOOP_NONE;

    *could = 0;
    if( job->here_only || (dispatch->here_kinds >> job->kind & 1u) )
        return LOOP_NONE;
    for( int i = 1; i < COOP_LOOPS_MAX; i++ )
    {
        struct CoopDispatchLoop const* const at = &dispatch->loops[i];

        if( peak > at->room_bytes || dispatch->kinds[job->kind].loop_bytes > at->room_bytes ||
            at->room_bytes == 0u )
            continue;
        *could = 1;
        if( at->job_count >= COOP_WORKER_TASKS_MAX || at->held_bytes + peak > at->room_bytes )
            continue;
        if( best == LOOP_NONE || at->job_count < dispatch->loops[best].job_count )
            best = i;
    }
    return best;
}

static int
fits_here(
    struct CoopDispatch const* dispatch,
    struct CoopJob const* job)
{
    struct CoopDispatchLoop const* const here = &dispatch->loops[0];
    size_t const held = feeds(dispatch, job) ? here->feeding_bytes : here->held_bytes;

    return held == 0u || held + peak_of(dispatch, job) <= here->room_bytes;
}

/* Those that feed others, in the order they came. */
static void
assign_feeding(struct CoopDispatch* dispatch)
{
    struct CoopJob* job;

    while( (job = dispatch->waiting[COOP_WAITS_FEEDS].first) )
    {
        int could;
        int const worker = pick_worker(dispatch, job, &could);

        if( worker != LOOP_NONE )
            give(dispatch, job, worker);
        else if( fits_here(dispatch, job) )
            give(dispatch, job, 0);
        else
            return;
    }
}

void
CoopDispatch_Assign(struct CoopDispatch* dispatch)
{
    struct CoopJob* job;
    struct CoopJob* next;
    int here_full = 0;
    int workers_full = 0;

    assert(dispatch);
    /* What is waited for now is not held back. */
    while( (job = dispatch->waiting[COOP_WAITS_URGENT].first) )
        give(dispatch, job, 0);
    assign_feeding(dispatch);
    /* In the order they came; past one that must wait, only for the other
     * place, so a big one is not overtaken for ever. */
    for( job = dispatch->waiting[COOP_WAITS_ANY].first; job && !(here_full && workers_full); job = next )
    {
        int could;
        int const worker = pick_worker(dispatch, job, &could);

        next = job->next;
        if( could )
        {
            if( worker == LOOP_NONE )
                workers_full = 1;
            else if( !workers_full )
                give(dispatch, job, worker);
        }
        else if( !fits_here(dispatch, job) )
            here_full = 1;
        else if( !here_full )
            give(dispatch, job, 0);
    }
}

void
CoopDispatch_Lost(
    struct CoopDispatch* dispatch,
    int loop)
{
    assert(dispatch);
    assert(loop > 0);
    assert(loop < COOP_LOOPS_MAX);
    dispatch->loops[loop].room_bytes = 0u;
    while( dispatch->loops[loop].jobs.first )
        again_here(dispatch, dispatch->loops[loop].jobs.first);
}

void
CoopDispatch_Withdraw(
    struct CoopDispatch* dispatch,
    int loop)
{
    assert(dispatch);
    assert(loop > 0);
    assert(loop < COOP_LOOPS_MAX);
    dispatch->loops[loop].room_bytes = 0u;
    while( dispatch->loops[loop].jobs.first )
    {
        tell_loop(dispatch, dispatch->loops[loop].jobs.first, COOP_MSG_CANCEL);
        again_here(dispatch, dispatch->loops[loop].jobs.first);
    }
}

void
CoopDispatch_BringHere(
    struct CoopDispatch* dispatch,
    int owner,
    int id)
{
    struct CoopJob* job;

    assert(dispatch);
    job = CoopIdMap_Get(&dispatch->jobs, job_id(owner, id));
    if( !job || job->loop == 0 )
        return;
    if( job->loop != LOOP_NONE )
    {
        tell_loop(dispatch, job, COOP_MSG_CANCEL);
        again_here(dispatch, job);
    }
    give(dispatch, job, 0);
}

void
CoopDispatch_Clear(struct CoopDispatch* dispatch)
{
    struct CoopJob* job;
    int at = 0;

    assert(dispatch);
    while( (job = CoopIdMap_Each(&dispatch->jobs, &at)) )
    {
        CoopParcel_Free(job->in);
        ToriMem_Free(ToriMem_Assets(), job);
    }
    CoopIdMap_Clear(&dispatch->jobs);
    CoopPort_Clear(&dispatch->to_loop);
    CoopPort_Clear(&dispatch->to_owner);
    memset(dispatch, 0, sizeof(*dispatch));
}
