#include "coop/coop_loop.h"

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
CoopLoop_Init(
    struct CoopLoop* loop,
    struct CoopSealedKind const* kinds,
    int kind_count,
    size_t archive_bytes)
{
    assert(loop);
    assert(kinds);
    assert(kind_count > 0);
    assert(kind_count <= COOP_KINDS_MAX);
    memset(loop, 0, sizeof(*loop));
    loop->kinds = kinds;
    loop->kind_count = kind_count;
    CoopArchive_Init(&loop->archive, archive_bytes);
}

/* ---- ready -------------------------------------------------------------- */

static struct CoopRunList*
ready_list(
    struct CoopLoop* loop,
    struct CoopRun const* run)
{
    return &loop->ready[run->urgent ? 1 : 0][run->kind];
}

static void
make_ready(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    struct CoopRunList* const list = ready_list(loop, run);

    assert(!run->ready);
    run->ready = 1;
    run->ready_order = loop->next_order++;
    run->prev = list->last;
    run->next = NULL;
    if( list->last )
        list->last->next = run;
    else
        list->first = run;
    list->last = run;
}

static void
make_unready(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    struct CoopRunList* const list = ready_list(loop, run);

    if( !run->ready )
        return;
    run->ready = 0;
    if( run->prev )
        run->prev->next = run->next;
    else
        list->first = run->next;
    if( run->next )
        run->next->prev = run->prev;
    else
        list->last = run->prev;
}

/* ---- the bytes a run asked for ------------------------------------------ */

static void
let_go(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    for( int i = 0; i < run->pinned_count; i++ )
    {
        if( run->unanswered > 0 )
            CoopArchive_WaitDrop(run->pinned[i], &run->waits[i]);
        CoopArchive_Unpin(&loop->archive, run->pinned[i]);
    }
    run->pinned_count = 0;
    run->unanswered = 0;
    run->sealed.answer_count = 0;
}

static void
show_answers(struct CoopRun* run)
{
    for( int i = 0; i < run->pinned_count; i++ )
    {
        run->sealed.answers[i].status = (enum CoopStatus)run->pinned[i]->status;
        run->sealed.answers[i].parcel = run->pinned[i]->parcel;
        run->sealed.answers[i].kept = &run->pinned[i]->kept;
    }
    run->sealed.answer_count = run->pinned_count;
}

/* Everything the step named: pinned, and what nobody asked for yet sent for in
 * one message. The answers it had are let go after, so a key asked twice in a
 * row is not fetched twice. */
static void
ask(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    struct CoopSealed* const sealed = &run->sealed;
    struct CoopArchiveEntry* pinned[COOP_ASKS_MAX];
    uint64_t missing[COOP_ASKS_MAX];
    int missing_count = 0;
    int const count = sealed->ask_count;

    assert(count > 0);
    for( int i = 0; i < count; i++ )
    {
        int fetch;

        pinned[i] = CoopArchive_Pin(&loop->archive, sealed->asks[i], &fetch);
        if( fetch )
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
        CoopArchive_Wait(pinned[i], &run->waits[i]);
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
        struct CoopLayout layout = { 0 };
        CoopOffset const at = CoopLayout_Add(&layout, (size_t)missing_count * sizeof(missing[0]));
        struct CoopParcel* const keys = CoopParcel_New(&layout);

        CoopParcel_Write(keys, at, missing, (size_t)missing_count * sizeof(missing[0]));
        loop->asks_sent++;
        loop->keys_asked += missing_count;
        CoopPort_Put(&loop->out, (struct CoopMsg){ .type = COOP_MSG_ASK, .arg = missing_count, .parcel = keys });
    }
}

/* ---- a run's life ------------------------------------------------------- */

static void
start(
    struct CoopLoop* loop,
    struct CoopMsg const* msg)
{
    struct CoopRun* run;

    assert(msg->kind >= 0);
    assert(msg->kind < loop->kind_count);
    run = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*run));
    assert(run);
    run->owner = msg->owner;
    run->id = msg->id;
    run->run = msg->run;
    run->kind = msg->kind;
    run->urgent = msg->arg ? 1 : 0;
    run->in = msg->parcel;
    run->sealed.in = msg->parcel;
    if( loop->kinds[run->kind].state_bytes > 0u )
    {
        run->sealed.state = ToriMem_Calloc(ToriMem_Assets(), 1, loop->kinds[run->kind].state_bytes);
        assert(run->sealed.state);
    }
    CoopIdMap_Put(&loop->runs, run_id(run->owner, run->id), run);
    make_ready(loop, run);
}

static void
free_run(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    struct CoopSealedKind const* const kind = &loop->kinds[run->kind];

    make_unready(loop, run);
    /* The state may borrow from the answers. */
    if( kind->drop && run->sealed.state )
        kind->drop(run->sealed.state);
    ToriMem_Free(ToriMem_Assets(), run->sealed.state);
    let_go(loop, run);
    CoopParcel_Free(run->in);
    ToriMem_Free(ToriMem_Assets(), run);
}

static void
end(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    CoopIdMap_Remove(&loop->runs, run_id(run->owner, run->id));
    free_run(loop, run);
}

void
CoopLoop_Take(
    struct CoopLoop* loop,
    struct CoopMsg msg)
{
    struct CoopRun* run;

    assert(loop);
    if( msg.type == COOP_MSG_RUN )
    {
        start(loop, &msg);
        return;
    }
    if( msg.type == COOP_MSG_ANSWER )
    {
        struct CoopArchiveWait* wait =
            CoopArchive_Land(&loop->archive, msg.key, (enum CoopStatus)msg.status, msg.parcel);

        while( wait )
        {
            struct CoopArchiveWait* const next = wait->next;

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
    assert(!msg.parcel);
    if( msg.type == COOP_MSG_FORGET )
    {
        CoopArchive_Forget(&loop->archive);
        return;
    }
    run = CoopLoop_Find(loop, msg.owner, msg.id);
    /* It ended before this was read. */
    if( !run )
        return;
    if( msg.type == COOP_MSG_CANCEL )
    {
        end(loop, run);
        return;
    }
    assert(msg.type == COOP_MSG_URGENT);
    if( !run->urgent )
    {
        int const ready = run->ready;

        make_unready(loop, run);
        run->urgent = 1;
        if( ready )
            make_ready(loop, run);
    }
}

struct CoopRun*
CoopLoop_Next(
    struct CoopLoop const* loop,
    int urgent_only,
    uint32_t skip_kinds)
{
    assert(loop);
    for( int urgent = 1; urgent >= (urgent_only ? 1 : 0); urgent-- )
    {
        struct CoopRun* best = NULL;

        for( int kind = 0; kind < loop->kind_count; kind++ )
        {
            struct CoopRun* const first = loop->ready[urgent][kind].first;

            if( !first || (skip_kinds >> kind & 1u) )
                continue;
            if( !best || (int32_t)(first->ready_order - best->ready_order) < 0 )
                best = first;
        }
        if( best )
            return best;
    }
    return NULL;
}

struct CoopRun*
CoopLoop_Find(
    struct CoopLoop const* loop,
    int owner,
    int id)
{
    assert(loop);
    return CoopIdMap_Get(&loop->runs, run_id(owner, id));
}

void
CoopLoop_Step(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    struct CoopSealed* sealed;
    struct CoopMsg part;
    enum CoopStep step;

    assert(loop);
    assert(run);
    assert(run->ready);
    sealed = &run->sealed;
    step = loop->kinds[run->kind].step(sealed);
    assert(step >= COOP_STEP_MORE);
    assert(step <= COOP_STEP_FAIL);
    /* It asks, or it does not wait. */
    assert((step == COOP_STEP_WAIT) == (sealed->ask_count > 0));
    part = (struct CoopMsg){ .type = COOP_MSG_PART,
        .owner = run->owner,
        .id = run->id,
        .run = run->run,
        .kind = run->kind,
        .part = run->parts,
        .last = step == COOP_STEP_DONE || step == COOP_STEP_FAIL,
        .status = step == COOP_STEP_FAIL ? COOP_FAILED : COOP_OK,
        .parcel = sealed->emit };
    sealed->emit = NULL;
    if( part.last || part.parcel )
    {
        run->parts++;
        CoopPort_Put(&loop->out, part);
    }
    if( part.last )
        end(loop, run);
    else if( step == COOP_STEP_WAIT )
        ask(loop, run);
}

void
CoopLoop_Clear(struct CoopLoop* loop)
{
    struct CoopRun* run;
    int at = 0;

    assert(loop);
    while( (run = CoopIdMap_Each(&loop->runs, &at)) )
        free_run(loop, run);
    CoopIdMap_Clear(&loop->runs);
    CoopArchive_Clear(&loop->archive);
    CoopPort_Clear(&loop->out);
}
