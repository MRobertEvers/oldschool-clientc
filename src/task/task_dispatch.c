#include "task/task_dispatch.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* `loop` of a job no loop has. */
#define LOOP_NONE (-1)

struct TaskJob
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
    struct TaskParcel* in;
    struct TaskJobList* list;
    struct TaskJob* prev;
    struct TaskJob* next;
};

static uint64_t
job_id(
    int owner,
    int id)
{
    return ((uint64_t)(uint32_t)owner << 32) | (uint32_t)id;
}

void
TaskDispatch_Init(
    struct TaskDispatch* dispatch,
    struct TaskSealedKind const* kinds,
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
TaskDispatch_SetRoom(
    struct TaskDispatch* dispatch,
    int loop,
    size_t room_bytes)
{
    assert(dispatch);
    assert(loop > 0);
    assert(loop < TASK_LOOPS_MAX);
    dispatch->loops[loop].room_bytes = room_bytes;
}

/* ---- lists -------------------------------------------------------------- */

static void
list_remove(struct TaskJob* job)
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
    struct TaskJobList* list,
    struct TaskJob* job)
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
    struct TaskDispatch const* dispatch,
    struct TaskJob const* job)
{
    return dispatch->kinds[job->kind].peak_bytes;
}

static int
feeds(
    struct TaskDispatch const* dispatch,
    struct TaskJob const* job)
{
    return dispatch->kinds[job->kind].feeds_tasks;
}

static void
give(
    struct TaskDispatch* dispatch,
    struct TaskJob* job,
    int loop)
{
    struct TaskDispatchLoop* const to = &dispatch->loops[loop];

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
    TaskPort_Put(&dispatch->to_loop,
        (struct TaskMsg){ .type = TASK_MSG_RUN,
            .owner = job->owner,
            .id = job->id,
            .run = job->run,
            .loop = loop,
            .kind = job->kind,
            .urgent = job->urgent,
            .parcel = TaskParcel_Hold(job->in) });
}

/* Off its loop's books, onto no list. */
static void
take_back(
    struct TaskDispatch* dispatch,
    struct TaskJob* job)
{
    if( job->loop != LOOP_NONE )
    {
        struct TaskDispatchLoop* const from = &dispatch->loops[job->loop];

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
    struct TaskDispatch* dispatch,
    struct TaskJob* job)
{
    enum TaskWaits const as = job->urgent            ? TASK_WAITS_URGENT
                              : feeds(dispatch, job) ? TASK_WAITS_FEEDS
                                                     : TASK_WAITS_ANY;

    list_append(&dispatch->waiting[as], job);
}

static void
end(
    struct TaskDispatch* dispatch,
    struct TaskJob* job)
{
    take_back(dispatch, job);
    TaskIdMap_Remove(&dispatch->jobs, job_id(job->owner, job->id));
    TaskParcel_Free(job->in);
    ToriMem_Free(ToriMem_Assets(), job);
}

static void
tell_loop(
    struct TaskDispatch* dispatch,
    struct TaskJob const* job,
    enum TaskMsgType type)
{
    assert(job->loop != LOOP_NONE);
    TaskPort_Put(&dispatch->to_loop,
        (struct TaskMsg){ .type = type, .owner = job->owner, .id = job->id, .loop = job->loop });
}

static void
again_here(
    struct TaskDispatch* dispatch,
    struct TaskJob* job)
{
    take_back(dispatch, job);
    job->here_only = 1;
    dispatch->run_again++;
    wait_for_a_loop(dispatch, job);
}

/* ---- messages ----------------------------------------------------------- */

void
TaskDispatch_FromOwner(
    struct TaskDispatch* dispatch,
    struct TaskMsg msg)
{
    struct TaskJob* job;

    assert(dispatch);
    if( msg.type == TASK_MSG_RUN )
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
        TaskIdMap_Put(&dispatch->jobs, job_id(job->owner, job->id), job);
        wait_for_a_loop(dispatch, job);
        return;
    }
    assert(!msg.parcel);
    job = TaskIdMap_Get(&dispatch->jobs, job_id(msg.owner, msg.id));
    /* Its last part is on its way to the owner. */
    if( !job )
        return;
    if( msg.type == TASK_MSG_CANCEL )
    {
        if( job->loop != LOOP_NONE )
            tell_loop(dispatch, job, TASK_MSG_CANCEL);
        end(dispatch, job);
        return;
    }
    assert(msg.type == TASK_MSG_URGENT);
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
    tell_loop(dispatch, job, TASK_MSG_URGENT);
}

void
TaskDispatch_FromLoop(
    struct TaskDispatch* dispatch,
    int loop,
    struct TaskMsg part)
{
    struct TaskJob* job;

    assert(dispatch);
    assert(part.type == TASK_MSG_PART);
    job = TaskIdMap_Get(&dispatch->jobs, job_id(part.owner, part.id));
    /* Of a task let go, or of an earlier run of it; or a part that an earlier
     * run gave already. */
    if( !job || job->loop != loop || job->run != part.run || part.part < job->parts )
    {
        TaskParcel_Free(part.parcel);
        return;
    }
    assert(part.part == job->parts);
    if( part.last && part.status == TASK_NOT_RESIDENT && loop > 0 &&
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
    TaskPort_Put(&dispatch->to_owner, part);
}

/* ---- where a job goes --------------------------------------------------- */

/* The worker for `job`: `*could` says whether any could hold it at all. */
static int
pick_worker(
    struct TaskDispatch const* dispatch,
    struct TaskJob const* job,
    int* could)
{
    size_t const peak = peak_of(dispatch, job);
    int best = LOOP_NONE;

    *could = 0;
    if( job->here_only || (dispatch->here_kinds >> job->kind & 1u) )
        return LOOP_NONE;
    for( int i = 1; i < TASK_LOOPS_MAX; i++ )
    {
        struct TaskDispatchLoop const* const at = &dispatch->loops[i];

        if( peak > at->room_bytes || dispatch->kinds[job->kind].loop_bytes > at->room_bytes ||
            at->room_bytes == 0u )
            continue;
        *could = 1;
        if( at->job_count >= TASK_WORKER_TASKS_MAX || at->held_bytes + peak > at->room_bytes )
            continue;
        if( best == LOOP_NONE || at->job_count < dispatch->loops[best].job_count )
            best = i;
    }
    return best;
}

static int
fits_here(
    struct TaskDispatch const* dispatch,
    struct TaskJob const* job)
{
    struct TaskDispatchLoop const* const here = &dispatch->loops[0];
    size_t const held = feeds(dispatch, job) ? here->feeding_bytes : here->held_bytes;

    return held == 0u || held + peak_of(dispatch, job) <= here->room_bytes;
}

/* Those that feed others, in the order they came. */
static void
assign_feeding(struct TaskDispatch* dispatch)
{
    struct TaskJob* job;

    while( (job = dispatch->waiting[TASK_WAITS_FEEDS].first) )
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
TaskDispatch_Assign(struct TaskDispatch* dispatch)
{
    struct TaskJob* job;
    struct TaskJob* next;
    int here_full = 0;
    int workers_full = 0;

    assert(dispatch);
    /* What is waited for now is not held back. */
    while( (job = dispatch->waiting[TASK_WAITS_URGENT].first) )
        give(dispatch, job, 0);
    assign_feeding(dispatch);
    /* In the order they came; past one that must wait, only for the other
     * place, so a big one is not overtaken for ever. */
    for( job = dispatch->waiting[TASK_WAITS_ANY].first; job && !(here_full && workers_full); job = next )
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
TaskDispatch_Lost(
    struct TaskDispatch* dispatch,
    int loop)
{
    assert(dispatch);
    assert(loop > 0);
    assert(loop < TASK_LOOPS_MAX);
    dispatch->loops[loop].room_bytes = 0u;
    while( dispatch->loops[loop].jobs.first )
        again_here(dispatch, dispatch->loops[loop].jobs.first);
}

void
TaskDispatch_Withdraw(
    struct TaskDispatch* dispatch,
    int loop)
{
    assert(dispatch);
    assert(loop > 0);
    assert(loop < TASK_LOOPS_MAX);
    dispatch->loops[loop].room_bytes = 0u;
    while( dispatch->loops[loop].jobs.first )
    {
        tell_loop(dispatch, dispatch->loops[loop].jobs.first, TASK_MSG_CANCEL);
        again_here(dispatch, dispatch->loops[loop].jobs.first);
    }
}

void
TaskDispatch_BringHere(
    struct TaskDispatch* dispatch,
    int owner,
    int id)
{
    struct TaskJob* job;

    assert(dispatch);
    job = TaskIdMap_Get(&dispatch->jobs, job_id(owner, id));
    if( !job || job->loop == 0 )
        return;
    if( job->loop != LOOP_NONE )
    {
        tell_loop(dispatch, job, TASK_MSG_CANCEL);
        again_here(dispatch, job);
    }
    give(dispatch, job, 0);
}

void
TaskDispatch_Clear(struct TaskDispatch* dispatch)
{
    struct TaskJob* job;
    int at = 0;

    assert(dispatch);
    while( (job = TaskIdMap_Each(&dispatch->jobs, &at)) )
    {
        TaskParcel_Free(job->in);
        ToriMem_Free(ToriMem_Assets(), job);
    }
    TaskIdMap_Clear(&dispatch->jobs);
    TaskPort_Clear(&dispatch->to_loop);
    TaskPort_Clear(&dispatch->to_owner);
    memset(dispatch, 0, sizeof(*dispatch));
}
