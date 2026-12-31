#include "task/task_loop.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

static uint64_t
run_id(
    int owner,
    int id)
{
    return ((uint64_t)(uint32_t)owner << 32) | (uint32_t)id;
}

void
TaskLoop_Init(
    struct TaskLoop* loop,
    struct TaskSealedKind const* kinds,
    int kind_count,
    size_t archive_bytes)
{
    assert(loop);
    assert(kinds);
    assert(kind_count > 0);
    assert(kind_count <= TASK_KINDS_MAX);
    memset(loop, 0, sizeof(*loop));
    loop->kinds = kinds;
    loop->kind_count = kind_count;
    loop->ages = &loop->ready[0];
    for( int kind = 0; kind < kind_count; kind++ )
        if( kinds[kind].small_first )
            loop->ready[0].small_first |= (uint64_t)1 << kind;
    TaskArchive_Init(&loop->archive, archive_bytes);
}

void
TaskLoop_RunBeside(
    struct TaskLoop* loop,
    struct TaskReadyList* ages,
    int const* rows)
{
    assert(loop);
    assert(ages);
    assert(rows);
    assert(loop->ready[0].given == 0u);
    loop->ages = ages;
    loop->rows = rows;
    loop->ready[0].small_first = 0u;
    for( int kind = 0; kind < loop->kind_count; kind++ )
        if( loop->kinds[kind].small_first )
            loop->ready[0].small_first |= (uint64_t)1 << rows[kind];
}

/* ---- ready -------------------------------------------------------------- */

static struct TaskReadyList*
ready_list(
    struct TaskLoop* loop,
    struct TaskRun const* run)
{
    return &loop->ready[run->urgent ? 1 : 0];
}

static void
make_ready(
    struct TaskLoop* loop,
    struct TaskRun* run)
{
    run->ready.left = run->sealed.left;
    TaskReadyList_Put(ready_list(loop, run), &run->ready, loop->rows ? loop->rows[run->kind] : run->kind);
}

static void
make_unready(
    struct TaskLoop* loop,
    struct TaskRun* run)
{
    if( run->ready.listed )
        TaskReadyList_Take(ready_list(loop, run), &run->ready);
}

/* ---- the bytes a run asked for ------------------------------------------ */

/* What `run` was making of its first answer is there, or will not be. */
static void
made(
    struct TaskLoop* loop,
    struct TaskRun* run)
{
    struct TaskArchiveWait* wait = TaskArchive_Made(run->pinned[0]);

    run->sealed.making = 0;
    while( wait )
    {
        struct TaskArchiveWait* const next = wait->next;
        struct TaskRun* const waiting = wait->who;

        waiting->wait_kept = 0;
        make_ready(loop, waiting);
        wait = next;
    }
}

static void
wait_kept(
    struct TaskLoop* loop,
    struct TaskRun* run)
{
    assert(run->pinned_count > 0);
    assert(run->pinned[0]->making);
    assert(run->pinned[0]->making != run);
    run->wait_kept = 1;
    run->waits[0].who = run;
    TaskArchive_Wait(run->pinned[0], &run->waits[0]);
    make_unready(loop, run);
}

static void
let_go(
    struct TaskLoop* loop,
    struct TaskRun* run)
{
    if( run->pinned_count > 0 && run->pinned[0]->making == run )
        made(loop, run);
    if( run->wait_kept )
        TaskArchive_WaitDrop(run->pinned[0], &run->waits[0]);
    run->wait_kept = 0;
    for( int i = 0; i < run->pinned_count; i++ )
    {
        if( run->unanswered > 0 )
            TaskArchive_WaitDrop(run->pinned[i], &run->waits[i]);
        TaskArchive_Unpin(&loop->archive, run->pinned[i]);
    }
    run->pinned_count = 0;
    run->unanswered = 0;
    run->sealed.answer_count = 0;
}

/* It ends: the records it was given are used no longer. */
static void
let_records_go(
    struct TaskLoop* loop,
    struct TaskRun* run)
{
    TaskParcel_Free(run->have);
    run->have = NULL;
    run->sealed.have = NULL;
    run->sealed.library = NULL;
    if( run->holding )
        TaskPort_Put(
            &loop->out,
            (struct TaskMsg){
                .type = TASK_MSG_LET_GO, .owner = run->owner, .id = run->id, .run = run->run });
    run->holding = 0;
}

static void
show_answers(struct TaskRun* run)
{
    for( int i = 0; i < run->pinned_count; i++ )
    {
        run->sealed.answers[i].status = (enum TaskStatus)run->pinned[i]->status;
        run->sealed.answers[i].parcel = run->pinned[i]->parcel;
        run->sealed.answers[i].kept = &run->pinned[i]->kept;
    }
    run->sealed.answer_count = run->pinned_count;
}

static void
send_for(
    struct TaskLoop* loop,
    uint64_t const* keys,
    int count,
    int urgent)
{
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, (size_t)count * sizeof(keys[0]));
    struct TaskParcel* const parcel = TaskParcel_New(&layout);

    TaskParcel_Write(parcel, at, keys, (size_t)count * sizeof(keys[0]));
    TaskPort_Put(&loop->out,
        (struct TaskMsg){ .type = TASK_MSG_ASK, .arg = count, .urgent = urgent, .parcel = parcel });
}

/* `run` is urgent now, and so is what it still waits for. */
static void
hurry(
    struct TaskLoop* loop,
    struct TaskRun* run)
{
    uint64_t keys[TASK_ASKS_MAX];
    int count = 0;
    int at = 0;

    while( TaskLoop_NextMissing(run, &at, &keys[count]) )
        count++;
    if( count > 0 )
        send_for(loop, keys, count, 1);
}

/* Everything the step named: pinned, and what nobody asked for yet sent for in
 * one message; an urgent run names what others asked for too. The answers it had are let go after, so a key asked twice in a
 * row is not fetched twice. */
static void
ask(
    struct TaskLoop* loop,
    struct TaskRun* run)
{
    struct TaskSealed* const sealed = &run->sealed;
    struct TaskArchiveEntry* pinned[TASK_ASKS_MAX];
    uint64_t missing[TASK_ASKS_MAX];
    int missing_count = 0;
    int const count = sealed->ask_count;

    assert(count > 0);
    for( int i = 0; i < count; i++ )
    {
        int fetch;

        pinned[i] = TaskArchive_Pin(&loop->archive, sealed->asks[i], &fetch);
        if( fetch || (run->urgent && !pinned[i]->here) )
            missing[missing_count++] = sealed->asks[i];
    }
    let_go(loop, run);
    memcpy(run->pinned, pinned, (size_t)count * sizeof(pinned[0]));
    run->pinned_count = count;
    sealed->ask_count = 0;
    for( int i = 0; i < count; i++ )
    {
        if( pinned[i]->here )
            continue;
        run->waits[i].who = run;
        TaskArchive_Wait(pinned[i], &run->waits[i]);
        run->unanswered++;
    }
    if( run->unanswered == 0 )
    {
        show_answers(run);
        return;
    }
    run->rounds++;
    assert(run->rounds <= loop->kinds[run->kind].rounds_max);
    make_unready(loop, run);
    if( missing_count > 0 )
    {
        loop->asks_sent++;
        loop->keys_asked += missing_count;
        send_for(loop, missing, missing_count, run->urgent);
    }
}

/* It waits for one thing at a time. */
static void
need(
    struct TaskLoop* loop,
    struct TaskRun* run)
{
    struct TaskParcel* const parcel = run->sealed.need;

    run->sealed.need = NULL;
    TaskParcel_Free(run->have);
    run->have = NULL;
    run->sealed.have = NULL;
    run->needing = 1;
    run->rounds++;
    assert(run->rounds <= loop->kinds[run->kind].rounds_max);
    make_unready(loop, run);
    TaskPort_Put(
        &loop->out,
        (struct TaskMsg){ .type = TASK_MSG_NEED,
                          .owner = run->owner,
                          .id = run->id,
                          .run = run->run,
                          .kind = run->kind,
                          .urgent = run->urgent,
                          .parcel = parcel });
}

/* ---- a run's life ------------------------------------------------------- */

static void
start(
    struct TaskLoop* loop,
    struct TaskMsg const* msg)
{
    struct TaskRun* run;

    assert(msg->kind >= 0);
    assert(msg->kind < loop->kind_count);
    run = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*run));
    assert(run);
    run->owner = msg->owner;
    run->id = msg->id;
    run->run = msg->run;
    run->kind = msg->kind;
    run->urgent = msg->urgent;
    run->in = msg->parcel;
    run->sealed.in = msg->parcel;
    run->sealed.away = loop->away;
    if( loop->kinds[run->kind].state_bytes > 0u )
    {
        run->sealed.state = ToriMem_Calloc(ToriMem_Assets(), 1, loop->kinds[run->kind].state_bytes);
        assert(run->sealed.state);
    }
    TaskIdMap_Put(&loop->runs, run_id(run->owner, run->id), run);
    TaskReadyList_Give(loop->ages, &run->ready);
    make_ready(loop, run);
}

static void
free_run(
    struct TaskLoop* loop,
    struct TaskRun* run)
{
    struct TaskSealedKind const* const kind = &loop->kinds[run->kind];

    make_unready(loop, run);
    /* The state may borrow from the answers. */
    if( kind->free && run->sealed.state )
        kind->free(run->sealed.state);
    ToriMem_Free(ToriMem_Assets(), run->sealed.state);
    let_go(loop, run);
    let_records_go(loop, run);
    TaskParcel_Free(run->in);
    ToriMem_Free(ToriMem_Assets(), run);
}

static void
end(
    struct TaskLoop* loop,
    struct TaskRun* run)
{
    TaskIdMap_Remove(&loop->runs, run_id(run->owner, run->id));
    free_run(loop, run);
}

void
TaskLoop_Take(
    struct TaskLoop* loop,
    struct TaskMsg msg)
{
    struct TaskRun* run;

    assert(loop);
    if( msg.type == TASK_MSG_RUN )
    {
        start(loop, &msg);
        return;
    }
    if( msg.type == TASK_MSG_ANSWER )
    {
        struct TaskArchiveWait* wait =
            TaskArchive_Land(&loop->archive, msg.key, (enum TaskStatus)msg.status, msg.parcel);

        while( wait )
        {
            struct TaskArchiveWait* const next = wait->next;

            run = wait->who;
            if( --run->unanswered == 0 )
            {
                show_answers(run);
                make_ready(loop, run);
            }
            wait = next;
        }
        return;
    }
    run = TaskLoop_Find(loop, msg.owner, msg.id);
    if( msg.type == TASK_MSG_HAVE )
    {
        /* It ended while they were fetched: nobody uses them. */
        if( !run || run->run != msg.run )
        {
            TaskParcel_Free(msg.parcel);
            TaskPort_Put(
                &loop->out,
                (struct TaskMsg){
                    .type = TASK_MSG_LET_GO, .owner = msg.owner, .id = msg.id, .run = msg.run });
            return;
        }
        assert(run->needing);
        assert(loop->library);
        run->needing = 0;
        run->holding = 1;
        run->have = msg.parcel;
        run->sealed.have = msg.parcel;
        run->sealed.library = loop->library;
        make_ready(loop, run);
        return;
    }
    assert(!msg.parcel);
    if( msg.type == TASK_MSG_FORGET )
    {
        if( msg.key )
            TaskArchive_ForgetKey(&loop->archive, msg.key);
        else
            TaskArchive_Forget(&loop->archive);
        return;
    }
    /* It ended before this was read. */
    if( !run )
        return;
    if( msg.type == TASK_MSG_CANCEL )
    {
        end(loop, run);
        return;
    }
    assert(msg.type == TASK_MSG_URGENT);
    if( !run->urgent )
    {
        int const ready = run->ready.listed;

        make_unready(loop, run);
        run->urgent = 1;
        if( ready )
            make_ready(loop, run);
        hurry(loop, run);
        /* Its library reads for it with the rest: an urgent one is told so when
         * it needs again. */
    }
}

struct TaskRun*
TaskLoop_Next(
    struct TaskLoop const* loop,
    int urgent_only,
    uint32_t skip_kinds)
{
    struct TaskReady* place;

    assert(loop);
    assert(skip_kinds == 0u || !loop->rows);
    place = TaskReadyList_Next(&loop->ready[1], skip_kinds, NULL, NULL);
    if( !place && !urgent_only )
        place = TaskReadyList_Next(&loop->ready[0], skip_kinds, NULL, NULL);
    return place ? TASK_READY_OF(place, struct TaskRun, ready) : NULL;
}

struct TaskRun*
TaskLoop_Find(
    struct TaskLoop const* loop,
    int owner,
    int id)
{
    assert(loop);
    return TaskIdMap_Get(&loop->runs, run_id(owner, id));
}

int
TaskLoop_NextMissing(
    struct TaskRun const* run,
    int* at,
    uint64_t* key)
{
    assert(run);
    assert(at);
    assert(key);
    while( run->unanswered > 0 && *at < run->pinned_count )
    {
        struct TaskArchiveEntry const* const entry = run->pinned[(*at)++];

        if( entry->here )
            continue;
        *key = entry->key;
        return 1;
    }
    return 0;
}

/* A task that could not go on without bytes that are not here has not failed. */
static enum TaskStatus
how_it_ended(struct TaskSealed const* sealed)
{
    if( sealed->ended != TASK_FAILED )
        return sealed->ended;
    for( int i = 0; i < sealed->answer_count; i++ )
        if( sealed->answers[i].status == TASK_NOT_RESIDENT )
            return TASK_NOT_RESIDENT;
    return TASK_FAILED;
}

enum ToriRS_TaskStep
TaskLoop_Step(
    struct TaskLoop* loop,
    struct TaskRun* run)
{
    struct TaskSealed* sealed;
    struct TaskMsg part;
    enum ToriRS_TaskStep (*call)(struct TaskSealed* self);
    enum ToriRS_TaskStep step;

    assert(loop);
    assert(run);
    assert(run->ready.listed);
    sealed = &run->sealed;
    if( sealed->answer_count > 0 )
        sealed->answers[0].making = run->pinned[0]->making && run->pinned[0]->making != run;
    if( sealed->work == 0u )
        sealed->work = loop->kinds[run->kind].work_most;
    call = run->begun ? loop->kinds[run->kind].step : loop->kinds[run->kind].begin;
    assert(call);
    run->begun = 1;
    if( !run->urgent && !loop->rows )
        TaskReadyList_Turn(&loop->ready[0], &run->ready);
    sealed->waits_for_kept = 0;
    step = call(sealed);
    sealed->work = 0u;
    run->ready.left = sealed->left;
    if( sealed->making && !run->pinned[0]->making )
        run->pinned[0]->making = run;
    if( sealed->making && run->pinned[0]->kept.value )
        made(loop, run);
    assert(step == TORIRS_STEP_DONE || sealed->ended == TASK_OK);
    /* It asks, or it does not wait; for bytes, for records or for another's work, one
     * of them. */
    assert((step == TORIRS_STEP_WAIT) == (sealed->ask_count > 0 || sealed->need != NULL || sealed->waits_for_kept));
    assert(!sealed->waits_for_kept || (sealed->ask_count == 0 && !sealed->need));
    assert(sealed->ask_count == 0 || !sealed->need);
    part = (struct TaskMsg){ .type = TASK_MSG_PART,
        .owner = run->owner,
        .id = run->id,
        .run = run->run,
        .kind = run->kind,
        .part = run->parts,
        .last = step == TORIRS_STEP_DONE,
        .status = how_it_ended(sealed),
        .arg = sealed->lacks,
        .parcel = sealed->emit };
    sealed->emit = NULL;
    if( part.last || part.parcel )
    {
        run->parts++;
        TaskPort_Put(&loop->out, part);
    }
    if( part.last )
        end(loop, run);
    else if( step == TORIRS_STEP_WAIT && sealed->need )
        need(loop, run);
    else if( sealed->waits_for_kept )
        wait_kept(loop, run);
    else if( step == TORIRS_STEP_WAIT )
        ask(loop, run);
    return step;
}

void
TaskLoop_Clear(struct TaskLoop* loop)
{
    struct TaskRun* run;
    int at = 0;

    assert(loop);
    while( (run = TaskIdMap_Each(&loop->runs, &at)) )
        free_run(loop, run);
    TaskIdMap_Clear(&loop->runs);
    TaskArchive_Clear(&loop->archive);
    TaskPort_Clear(&loop->out);
}
