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

/* What `run` was making of its first answer is there, or will not be. */
static void
made(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    struct CoopArchiveWait* wait = CoopArchive_Made(run->pinned[0]);

    run->sealed.making = 0;
    while( wait )
    {
        struct CoopArchiveWait* const next = wait->next;
        struct CoopRun* const waiting = wait->who;

        waiting->wait_kept = 0;
        make_ready(loop, waiting);
        wait = next;
    }
}

static void
wait_kept(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    assert(run->pinned_count > 0);
    assert(run->pinned[0]->making);
    assert(run->pinned[0]->making != run);
    run->wait_kept = 1;
    run->waits[0].who = run;
    CoopArchive_Wait(run->pinned[0], &run->waits[0]);
    make_unready(loop, run);
}

static void
let_go(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    if( run->pinned_count > 0 && run->pinned[0]->making == run )
        made(loop, run);
    if( run->wait_kept )
        CoopArchive_WaitDrop(run->pinned[0], &run->waits[0]);
    run->wait_kept = 0;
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

/* It ends: the records it was given are used no longer. */
static void
let_records_go(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    CoopParcel_Free(run->have);
    run->have = NULL;
    run->sealed.have = NULL;
    run->sealed.library = NULL;
    if( run->holding )
        CoopPort_Put(
            &loop->out,
            (struct CoopMsg){
                .type = COOP_MSG_LET_GO, .owner = run->owner, .id = run->id, .run = run->run });
    run->holding = 0;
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

static void
send_for(
    struct CoopLoop* loop,
    uint64_t const* keys,
    int count,
    int urgent)
{
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, (size_t)count * sizeof(keys[0]));
    struct CoopParcel* const parcel = CoopParcel_New(&layout);

    CoopParcel_Write(parcel, at, keys, (size_t)count * sizeof(keys[0]));
    CoopPort_Put(&loop->out,
        (struct CoopMsg){ .type = COOP_MSG_ASK, .arg = count, .urgent = urgent, .parcel = parcel });
}

/* `run` is urgent now, and so is what it still waits for. */
static void
hurry(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    uint64_t keys[COOP_ASKS_MAX];
    int count = 0;
    int at = 0;

    while( CoopLoop_NextMissing(run, &at, &keys[count]) )
        count++;
    if( count > 0 )
        send_for(loop, keys, count, 1);
}

/* Everything the step named: pinned, and what nobody asked for yet sent for in
 * one message; an urgent run names what others asked for too. The answers it had are let go after, so a key asked twice in a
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
        loop->asks_sent++;
        loop->keys_asked += missing_count;
        send_for(loop, missing, missing_count, run->urgent);
    }
}

/* It waits for one thing at a time. */
static void
need(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    struct CoopParcel* const parcel = run->sealed.need;

    run->sealed.need = NULL;
    CoopParcel_Free(run->have);
    run->have = NULL;
    run->sealed.have = NULL;
    run->needing = 1;
    run->rounds++;
    assert(run->rounds <= loop->kinds[run->kind].rounds_max);
    make_unready(loop, run);
    CoopPort_Put(
        &loop->out,
        (struct CoopMsg){ .type = COOP_MSG_NEED,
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
    run->urgent = msg->urgent;
    run->in = msg->parcel;
    run->sealed.in = msg->parcel;
    run->sealed.away = loop->away;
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
    if( kind->free && run->sealed.state )
        kind->free(run->sealed.state);
    ToriMem_Free(ToriMem_Assets(), run->sealed.state);
    let_go(loop, run);
    let_records_go(loop, run);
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
    run = CoopLoop_Find(loop, msg.owner, msg.id);
    if( msg.type == COOP_MSG_HAVE )
    {
        /* It ended while they were fetched: nobody uses them. */
        if( !run || run->run != msg.run )
        {
            CoopParcel_Free(msg.parcel);
            CoopPort_Put(
                &loop->out,
                (struct CoopMsg){
                    .type = COOP_MSG_LET_GO, .owner = msg.owner, .id = msg.id, .run = msg.run });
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
    if( msg.type == COOP_MSG_FORGET )
    {
        if( msg.key )
            CoopArchive_ForgetKey(&loop->archive, msg.key);
        else
            CoopArchive_Forget(&loop->archive);
        return;
    }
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
        hurry(loop, run);
        /* Its library reads for it with the rest: an urgent one is told so when
         * it needs again. */
    }
}

/* Which of a kind is next (CoopSealedKind::small_first). */
static struct CoopRun*
next_of_kind(
    struct CoopLoop const* loop,
    int urgent,
    int kind)
{
    struct CoopRun* next = loop->ready[urgent][kind].first;

    if( !next || urgent || !loop->kinds[kind].small_first || loop->oldest_next )
        return next;
    for( struct CoopRun* run = next->next; run; run = run->next )
        if( run->sealed.left < next->sealed.left )
            next = run;
    return next;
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
            struct CoopRun* const next = next_of_kind(loop, urgent, kind);

            if( !next || (skip_kinds >> kind & 1u) )
                continue;
            if( !best || (int32_t)(next->ready_order - best->ready_order) < 0 )
                best = next;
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

int
CoopLoop_NextMissing(
    struct CoopRun const* run,
    int* at,
    uint64_t* key)
{
    assert(run);
    assert(at);
    assert(key);
    while( run->unanswered > 0 && *at < run->pinned_count )
    {
        struct CoopArchiveEntry const* const entry = run->pinned[(*at)++];

        if( entry->here )
            continue;
        *key = entry->key;
        return 1;
    }
    return 0;
}

/* A task that could not go on without bytes that are not here has not failed. */
static enum CoopStatus
how_it_ended(struct CoopSealed const* sealed)
{
    if( sealed->ended != COOP_FAILED )
        return sealed->ended;
    for( int i = 0; i < sealed->answer_count; i++ )
        if( sealed->answers[i].status == COOP_NOT_RESIDENT )
            return COOP_NOT_RESIDENT;
    return COOP_FAILED;
}

enum ToriRS_TaskStep
CoopLoop_Step(
    struct CoopLoop* loop,
    struct CoopRun* run)
{
    struct CoopSealed* sealed;
    struct CoopMsg part;
    enum ToriRS_TaskStep (*call)(struct CoopSealed* self);
    enum ToriRS_TaskStep step;

    assert(loop);
    assert(run);
    assert(run->ready);
    sealed = &run->sealed;
    if( sealed->answer_count > 0 )
        sealed->answers[0].making = run->pinned[0]->making && run->pinned[0]->making != run;
    if( sealed->work == 0u )
        sealed->work = loop->kinds[run->kind].work_most;
    call = run->begun ? loop->kinds[run->kind].step : loop->kinds[run->kind].begin;
    assert(call);
    run->begun = 1;
    if( loop->kinds[run->kind].small_first && !run->urgent )
        loop->oldest_next = !loop->oldest_next;
    sealed->waits_for_kept = 0;
    step = call(sealed);
    sealed->work = 0u;
    if( sealed->making && !run->pinned[0]->making )
        run->pinned[0]->making = run;
    if( sealed->making && run->pinned[0]->kept.value )
        made(loop, run);
    assert(step == TORIRS_STEP_DONE || sealed->ended == COOP_OK);
    /* It asks, or it does not wait; for bytes, for records or for another's work, one
     * of them. */
    assert((step == TORIRS_STEP_WAIT) == (sealed->ask_count > 0 || sealed->need != NULL || sealed->waits_for_kept));
    assert(!sealed->waits_for_kept || (sealed->ask_count == 0 && !sealed->need));
    assert(sealed->ask_count == 0 || !sealed->need);
    part = (struct CoopMsg){ .type = COOP_MSG_PART,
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
        CoopPort_Put(&loop->out, part);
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
