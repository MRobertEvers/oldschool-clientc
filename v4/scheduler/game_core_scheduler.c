#include "scheduler/game_core_scheduler.h"

#include "scheduler/scheduler_host.h"
#include "telemetry/telemetry.h"

#include <stdio.h>
#include <string.h>

enum
{
    /* The platform has its turn when no Task can go on, or when so many requests are asked for. */
    MAX_READS_PER_PUMP = 32,
    /* Or when the uploads among them are taken to last so long: else, while Tasks have work for all
     * of the frame, it would have its turn once in it. */
    MAX_UPLOAD_US_PER_PUMP = 1000,
    /* What a piece is taken to cost while its kind has not been measured twice. */
    DEFAULT_COST_US = 500,
    COST_SAMPLES = 16,
    /* The number of a slow read, in its `pending`: none of the platform's. */
    FIRST_BLOCKED_READ_NUMBER = IO_PLATFORM_NUMBERS
};

/* What a kind of piece costs: the second largest of its last readings, so that one outlier changes
 * nothing, and two dear ones in a row are believed at once. */
struct WorkCost
{
    float us_per_amount[COST_SAMPLES];
    uint32_t sample_count;
    float us_per_unit;
    /* since the start, for the telemetry */
    uint64_t sum_us;
    uint32_t longest_us;
    uint32_t over_1ms;
    char longest_name[32];
};

struct Strand
{
    struct GameCoreScheduler* scheduler;
    char const* name;
    enum StrandGuarantee guarantee;
    /* STRAND_BEFORE_FRAME: its own. Else the scheduler's, where its Tasks are among the others. */
    struct ToriRS_TaskQueue* tasks;
    /* The join (ToriRS_Task::join) of all that is on it: that says whose a Task is. */
    int count;
    struct Strand* next;
};

/* A Task that can go on, or a sealed one, and what it goes on with. */
struct Piece
{
    struct TaskReady* ready; /* NULL: there is none */
    bool sealed;
    int kind;
    uint32_t amount;
};

struct Turn
{
    struct Piece piece;
    bool first; /* the Task's, in this frame */
    uint64_t began_us;
    char name[32];
};

struct GameCoreScheduler
{
    struct SchedulerHost host;
    bool frame_locked;
    bool running;
    bool cleared; /* GameCoreScheduler_FreeTasks */
    struct ToriRS_TaskQueue* tasks;
    struct ToriRS_TriggerState triggers;
    struct ToriRS_Pass* pass;
    struct IoQueue* io; /* the main loop's; the pass's door is in it. NULL before the first frame */
    int retried_requests; /* of the queue: requests that the platform is to look at once more */
    /* What it was called for last: how much of which kind (amount 0: nothing); LEDGER_NO_KIND, of
     * several; and when that was. */
    struct ToriRS_Unit platform_work;
    uint64_t platform_called_us;
    /* Of the requests that it has not seen yet so many are weighed, and the uploads among them are
     * taken to cost so much; and those of further turns, which only fill spare time. */
    int counted_requests;
    uint64_t queued_upload_us;
    uint64_t spare_us;
    /* The turn of a sealed Task, which GameCore gives. Then the loop goes on as if it had not
     * stopped: with the kinds that did not fit. */
    struct Turn sealed_turn;
    bool sealed_turn_is_pending;
    uint32_t refused;
    struct Strand* strands;
    bool reads_are_non_blocking; /* GameCoreScheduler_SetNonBlockingReads */
    int last_blocked_read; /* the number of the last read that was slow: its item's `pending` */

    struct ToriRS_Trigger next_frame;
    struct ToriRS_TriggerOwner frames;
    uint32_t frame; /* TaskReady::turn is the last in which it had a turn; 0: it has not begun */
    /* From _VisitAll until all are visited: the age of the youngest that is visited (one that comes
     * meanwhile has its visit in the next frame). 0: it does not. */
    uint64_t guaranteed_age;
    uint32_t guaranteed_turns_us;
    uint32_t turn_count; /* since the start */
    bool had_work;
    struct SchedulerTurn longest_turn;
    char longest_name[32]; /* the Task may be gone */

    struct WorkCost costs[LEDGER_KIND_COUNT];
};

/* ---- made and freed --------------------------------------------------------------------- */

struct GameCoreScheduler*
GameCoreScheduler_New(
    struct SchedulerHost host,
    bool frame_locked)
{
    struct GameCoreScheduler* const s = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*s));

    assert(s);
    s->host = host;
    s->frame_locked = frame_locked;
    s->frame = 1;
    s->pass = ToriRS_Pass_New();
    ToriRS_TriggerState_Init(&s->triggers);
    s->tasks = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(s->tasks, &s->triggers);
    ToriRS_TriggerOwner_Init(&s->frames, TORIRS_OWNER_EXTERNAL, "the frames");
    ToriRS_Trigger_Init(&s->next_frame, "the next frame");
    ToriRS_Trigger_Prime(&s->next_frame, &s->frames);
    return s;
}

/* Joins first: a Task may be freed before those that are counted for it. */
static void
free_tasks(struct ToriRS_TaskQueue* tasks)
{
    for( struct ToriRS_Task* task = tasks->head; task; task = task->next )
    {
        task->join = NULL;
        task->join_parent = NULL;
    }
    while( tasks->head )
        ToriRS_TaskQueue_Remove(tasks, tasks->head);
}

void
GameCoreScheduler_FreeTasks(struct GameCoreScheduler* s)
{
    assert(s);
    assert(!s->running);
    for( struct Strand* strand = s->strands; strand; strand = strand->next )
    {
        free_tasks(strand->tasks);
        strand->count = 0;
    }
    free_tasks(s->tasks);
    s->tasks->sealed = NULL;
    s->sealed_turn_is_pending = false;
    s->cleared = true;
    s->had_work = false;
}

void
GameCoreScheduler_Free(struct GameCoreScheduler* s)
{
    if( !s )
        return;
    GameCoreScheduler_FreeTasks(s);
    assert(!s->strands && "strands are freed before the scheduler");
    ToriRS_Trigger_Retire(&s->next_frame);
    ToriRS_TaskQueue_Free(s->tasks);
    ToriRS_Pass_Free(s->pass);
    ToriMem_Free(ToriMem_Process(), s);
}

void
GameCoreScheduler_StartTask(
    struct GameCoreScheduler* s,
    struct ToriRS_Task* task)
{
    assert(s);
    assert(task);
    assert(!s->cleared && "nothing is posted after GameCoreScheduler_FreeTasks");
    ToriRS_TaskQueue_Add(s->tasks, task);
}

void
GameCoreScheduler_CancelTask(
    struct GameCoreScheduler* s,
    struct ToriRS_Task* task)
{
    assert(s);
    assert(task);
    assert(task->queue == s->tasks);
    assert((task->parked || task->ready.listed) && "it has its turn");
    /* Those it started go on, counted for nobody: the count goes with it. */
    for( struct ToriRS_Task* child = s->tasks->head; child; child = child->next )
    {
        struct ToriRS_Task const* parent = child->join_parent;

        while( parent && parent != task )
            parent = parent->inline_parent;
        if( !parent )
            continue;
        child->join = NULL;
        child->join_parent = NULL;
    }
    ToriRS_TaskQueue_Remove(s->tasks, task);
}

/* ---- strands ---------------------------------------------------------------------------- */

struct Strand*
Strand_New(
    struct GameCoreScheduler* s,
    char const* name,
    enum StrandGuarantee guarantee)
{
    struct Strand* const strand = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*strand));

    assert(strand);
    assert(s);
    assert(name);
    strand->scheduler = s;
    strand->name = name;
    strand->guarantee = guarantee;
    strand->tasks = s->tasks;
    if( guarantee == STRAND_BEFORE_FRAME )
    {
        strand->tasks = ToriRS_TaskQueue_New();
        ToriRS_TaskQueue_SetTriggers(strand->tasks, &s->triggers);
        ToriRS_TaskQueue_SetChildren(strand->tasks, s->tasks);
    }
    strand->next = s->strands;
    s->strands = strand;
    return strand;
}

void
Strand_Free(struct Strand* strand)
{
    struct GameCoreScheduler* s;
    struct Strand** at;
    struct ToriRS_Task* task;

    if( !strand )
        return;
    s = strand->scheduler;
    if( strand->tasks != s->tasks )
    {
        free_tasks(strand->tasks);
        ToriRS_TaskQueue_Free(strand->tasks);
    }
    else
        while( strand->count > 0 )
        {
            for( task = s->tasks->head; task->join != &strand->count; task = task->next )
                ;
            GameCoreScheduler_CancelTask(s, task);
        }
    for( at = &s->strands; *at != strand; at = &(*at)->next )
        assert(*at);
    *at = strand->next;
    ToriMem_Free(ToriMem_Process(), strand);
}

void
Strand_PostTask(
    struct Strand* strand,
    struct ToriRS_Task* task)
{
    assert(strand);
    assert(task);
    assert(!strand->scheduler->cleared && "nothing is posted after GameCoreScheduler_FreeTasks");
    ToriRS_TaskQueue_AddParallelPoolSubTask(strand->tasks, task, &strand->count);
}

static uint64_t
now_us(struct GameCoreScheduler const* s)
{
    return s->frame_locked ? 0 : s->host.now_us(s->host.user);
}

/* Tasks that post each other, one after the other, would hold the picture back for ever. A login's
 * burst is some hundreds. */
#define STRAND_MOST 100000

/* `task` waits. */
static void
abort_on_waiting_task(
    struct Strand const* strand,
    struct ToriRS_Task const* task)
{
    struct ToriRS_Task const* inner = task;
    char chain[512];
    char line[768];

    while( inner->inline_child )
        inner = inner->inline_child;
    ToriRS_TaskChainFormat(task, chain, sizeof(chain));
    snprintf(
        line,
        sizeof(line),
        "strand '%s': a Task on it may not wait, and %s does: %s",
        strand->name,
        inner->name,
        chain);
    ToriRS_TaskFatal(line);
}

static void
abort_on_endless_strand(
    struct Strand const* strand,
    struct ToriRS_Task const* next)
{
    char line[256];

    snprintf(
        line,
        sizeof(line),
        "strand '%s' does not come to an end: %d Tasks before one picture, and next is %s",
        strand->name,
        STRAND_MOST,
        next->name);
    ToriRS_TaskFatal(line);
}

bool
Strand_RunUntil(
    struct Strand* strand,
    uint64_t until_us)
{
    struct GameCoreScheduler* s;
    int ran = 0;

    assert(strand);
    assert(strand->guarantee == STRAND_BEFORE_FRAME);
    s = strand->scheduler;
    assert(!s->running && "a Task runs no strand");
    s->running = true;
    while( strand->tasks->head )
    {
        enum ToriRS_TaskStep const step =
            ToriRS_TaskQueue_RunTask(strand->tasks, s->pass, strand->tasks->head);

        if( step == TORIRS_STEP_WAIT )
            abort_on_waiting_task(strand, strand->tasks->head);
        if( ++ran == STRAND_MOST && strand->tasks->head )
            abort_on_endless_strand(strand, strand->tasks->head);
        if( until_us != UINT64_MAX && now_us(s) >= until_us )
            break;
    }
    s->running = false;
    return !strand->tasks->head;
}

void
Strand_RunAll(struct Strand* strand)
{
    (void)Strand_RunUntil(strand, UINT64_MAX);
}

int
Strand_CountTasks(struct Strand const* strand)
{
    assert(strand);
    return strand->count;
}

/* ---- what a piece costs ------------------------------------------------------------------ */

static uint64_t
estimate_cost_us(
    struct GameCoreScheduler const* s,
    struct Piece const* piece)
{
    struct WorkCost const* const price = &s->costs[piece->kind];

    if( price->sample_count < 2 )
        return DEFAULT_COST_US;
    return (uint64_t)(price->us_per_unit * (float)piece->amount + 0.5f);
}

static void
record_cost(
    struct GameCoreScheduler* s,
    struct Piece const* piece,
    uint32_t us)
{
    struct WorkCost* const price = &s->costs[piece->kind];
    float const reading = (float)us / (float)piece->amount;
    float most = 0.0f;

    price->us_per_amount[price->sample_count++ % COST_SAMPLES] = reading;
    price->us_per_unit = 0.0f;
    for( uint32_t i = 0; i < COST_SAMPLES && i < price->sample_count; i++ )
    {
        float const one = price->us_per_amount[i];

        if( one >= most )
        {
            price->us_per_unit = most;
            most = one;
        }
        else if( one > price->us_per_unit )
            price->us_per_unit = one;
    }
}

/* Which one it is, down to the Task that it waits for: before the turn, after which it may be
 * gone. */
static char const*
find_task_name(struct Piece const* piece)
{
    struct ToriRS_Task const* task;

    if( piece->sealed )
        return "sealed";
    task = TASK_READY_OF(piece->ready, struct ToriRS_Task, ready);
    while( task->inline_child )
        task = task->inline_child;
    return task->name;
}

/* What only says where the time went: behind TORI_TELEM_ON(PACER), and so not in a build without
 * telemetry (make TELEMETRY=0). */
static void
count_cost(
    struct WorkCost* price,
    char const* name,
    uint32_t us)
{
    price->sum_us += us;
    price->over_1ms += us > 1000;
    if( us <= price->longest_us )
        return;
    price->longest_us = us;
    strcpy(price->longest_name, name);
}

static void
count_turn(
    struct GameCoreScheduler* s,
    struct Piece const* piece,
    char const* name,
    uint32_t us)
{
    count_cost(&s->costs[piece->kind], name, us);
    if( us <= s->longest_turn.us )
        return;
    s->longest_turn = (struct SchedulerTurn){ NULL, piece->kind, piece->amount, us };
    strcpy(s->longest_name, name);
}

/* ---- Tasks and requests in turns ---------------------------------------------------------- */

/* ---- reads that would wait for the disk ---- */

void
GameCoreScheduler_SetNonBlockingReads(
    struct GameCoreScheduler* s,
    bool on)
{
    assert(s);
    assert(!on || !s->frame_locked);
    s->reads_are_non_blocking = on;
}

bool
GameCoreScheduler_NextBlockedRead(
    struct GameCoreScheduler* s,
    struct BlockedRead* out)
{
    assert(s);
    assert(out);
    for( struct ToriRS_IOAsk* ask = s->pass->door->first; ask; ask = ask->next )
    {
        struct ToriRS_IOItem* const item = &ask->item;

        if( item->pending != IO_WOULD_BLOCK )
            continue;
        item->pending = FIRST_BLOCKED_READ_NUMBER + ++s->last_blocked_read;
        *out = (struct BlockedRead){
            .number = item->pending,
            .table = item->u.cache.table_id,
            .first = item->u.cache.archive_id,
            .count = item->kind == TORIRS_IOK_CACHE_GATHER ? item->u.cache.count : 1,
        };
        return true;
    }
    return false;
}

void
GameCoreScheduler_RetryRead(
    struct GameCoreScheduler* s,
    int number)
{
    struct ToriRS_IOItem* item;

    assert(s);
    item = IoQueue_FindRequest(s->io, number);
    if( !item )
        return;
    item->pending = IO_REQUESTED;
    s->retried_requests++;
}

/* ---- the queue of requests ---- */

/* Tasks have pointers into it: it is the same one for as long as there are Tasks. */
static void
set_io_queue(
    struct GameCoreScheduler* s,
    struct IoQueue* io)
{
    assert(io);
    if( s->io == io )
        return;
    assert(!s->io);
    s->io = io;
    ToriRS_Pass_ShareDoor(s->pass, io->requests);
}

static bool
is_upload(struct ToriRS_IOItem const* item)
{
    return (int)item->kind == IO_UPLOAD;
}

/* An upload that a Task has just asked for is not done yet, but its time is gone: or a Task that
 * asks for several, one a turn, would ask for more than fit. True: there was one. Then the turn
 * says nothing of what that costs; the platform's turn will. */
static bool
count_upload_time(
    struct GameCoreScheduler* s,
    bool first_turn)
{
    struct ToriRS_IODoor const* const door = s->pass->door;
    bool found = false;

    for( ; s->counted_requests < door->active_count; s->counted_requests++ )
        if( is_upload(door->active[s->counted_requests]) )
        {
            struct ToriRS_Unit const unit =
                IoQueue_GetUploadCost(door->active[s->counted_requests]);
            uint64_t const cost =
                estimate_cost_us(s, &(struct Piece){ .kind = unit.kind, .amount = unit.amount });

            s->queued_upload_us += cost;
            s->spare_us += first_turn ? 0 : cost;
            found = true;
        }
    return found;
}

static void
count_platform_work(
    struct GameCoreScheduler* s,
    struct ToriRS_IOItem const* item)
{
    struct ToriRS_Unit const unit =
        is_upload(item) ? IoQueue_GetUploadCost(item) : (struct ToriRS_Unit){ LEDGER_READ, 1 };

    /* What the other requests of v4's own cost is not learned. */
    if( s->platform_work.amount == 0 )
        s->platform_work.kind = unit.kind;
    if( s->platform_work.kind != unit.kind || (IoQueue_IsV4Kind(item) && !is_upload(item)) )
        s->platform_work.kind = LEDGER_NO_KIND;
    s->platform_work.amount += unit.amount;
}

/* What Tasks have asked for since the last time stands in the queue now, and the platform is to
 * have its turn. */
static void
hand_requests_to_platform(struct GameCoreScheduler* s)
{
    struct ToriRS_IODoor* const door = s->pass->door;

    s->platform_work = (struct ToriRS_Unit){ LEDGER_READ, (uint32_t)s->retried_requests };
    for( int i = 0; i < door->active_count; i++ )
    {
        door->active[i]->pending = s->reads_are_non_blocking ? IO_REQUESTED_IF_FAST : IO_REQUESTED;
        count_platform_work(s, door->active[i]);
    }
    s->counted_requests = 0;
    s->queued_upload_us = 0;
    s->platform_called_us = now_us(s);
    s->retried_requests = 0;
    ToriRS_IO_Sent(door);
}

/* It was called for requests, and is back: that is a part of the visits of those who asked, but for
 * the uploads that only filled spare time. What a kind costs is learned when it had nothing else to
 * do. */
static void
measure_platform_turn(struct GameCoreScheduler* s)
{
    struct Piece const asked = { .kind = s->platform_work.kind, .amount = s->platform_work.amount };
    uint32_t us;

    s->platform_work.amount = 0;
    if( s->frame_locked || asked.amount == 0 )
        return;
    us = (uint32_t)(now_us(s) - s->platform_called_us);
    s->guaranteed_turns_us += us > s->spare_us ? us - (uint32_t)s->spare_us : 0;
    s->spare_us = 0;
    if( asked.kind == LEDGER_NO_KIND )
        return;
    record_cost(s, &asked, us);
    if( TORI_TELEM_ON(PACER) )
        count_cost(&s->costs[asked.kind], "the platform", us);
}

/* Who waits for what the platform has answered since can go on. */
static void
take_io_results(struct GameCoreScheduler* s)
{
    for( struct ToriRS_IOAsk* ask = s->pass->door->first; ask; ask = ask->next )
        assert(ask->item.pending != IO_WOULD_BLOCK && "GameCoreScheduler_NextBlockedRead has them");
    ToriRS_IO_Settle(s->pass->door);
}

/* ---- turns ---- */

/* From _VisitAll until all are visited, only those that had no turn in this frame. */
static int
needs_guaranteed_turn(
    void* user,
    struct TaskReady const* place)
{
    struct GameCoreScheduler const* const s = user;

    return !s->guaranteed_age || (place->turn != s->frame && place->age <= s->guaranteed_age);
}

/* And one that is on a strand and has not begun waits until no other of the strand can go on. */
static int
may_run_now(
    void* user,
    struct TaskReady const* place)
{
    struct GameCoreScheduler const* const s = user;
    struct ToriRS_Task const* const task = TASK_READY_OF(place, struct ToriRS_Task, ready);
    struct Strand const* strand = s->strands;

    if( !needs_guaranteed_turn(user, place) )
        return 0;
    if( place->turn || !task->join )
        return 1;
    while( strand && task->join != &strand->count )
        strand = strand->next;
    if( !strand )
        return 1;
    for( struct ToriRS_Task const* other = NULL;
         (other = ToriRS_TaskQueue_EachReady(s->tasks, other)); )
        if( other->join == task->join && other->ready.turn )
            return 0;
    return 1;
}

/* Of the kinds that are not in `refused`. A piece that was not announced is a LEDGER_SMALL. */
static struct Piece
find_longest_waiting_piece(
    struct GameCoreScheduler* s,
    uint32_t refused)
{
    uint64_t const skip = (uint64_t)refused << 1 | (refused >> LEDGER_SMALL & 1u);
    struct TaskReady* const task = TaskReadyList_Next(&s->tasks->ready, skip, may_run_now, s);
    struct TaskReady* const sealed =
        s->tasks->sealed ? TaskReadyList_Next(s->tasks->sealed, skip, needs_guaranteed_turn, s)
                         : NULL;
    struct Piece piece = { .ready = task, .kind = LEDGER_SMALL, .amount = 1 };

    if( sealed && (!task || sealed->age < task->age) )
        piece = (struct Piece){ .ready = sealed, .sealed = true, .amount = 1 };
    if( piece.ready && piece.ready->row > 0 )
    {
        piece.kind = piece.ready->row - 1;
        if( !piece.sealed )
            piece.amount = TASK_READY_OF(task, struct ToriRS_Task, ready)->unit.amount;
    }
    return piece;
}

/* From now on it has waited the shortest. Before the turn: a sealed one may be gone after it. */
static void
begin_turn(
    struct GameCoreScheduler* s,
    struct Turn* turn,
    struct Piece const* piece,
    uint64_t now)
{
    struct TaskReadyList* const list = piece->sealed ? s->tasks->sealed : &s->tasks->ready;

    turn->piece = *piece;
    turn->first = piece->ready->turn != s->frame;
    turn->began_us = now;
    if( TORI_TELEM_ON(PACER) )
        strcpy(turn->name, find_task_name(piece));
    s->had_work = true;
    TaskReadyList_Take(list, piece->ready);
    TaskReadyList_Give(&s->tasks->ready, piece->ready);
    TaskReadyList_Put(list, piece->ready, piece->ready->row);
    piece->ready->turn = s->frame;
}

/* One piece; frame_locked, all until it waits or ends. */
static void
run_piece(
    struct GameCoreScheduler* s,
    struct Piece const* piece)
{
    struct ToriRS_Task* const task = TASK_READY_OF(piece->ready, struct ToriRS_Task, ready);

    if( ToriRS_TaskQueue_RunTask(s->tasks, s->pass, task) == TORIRS_STEP_MORE )
        ToriRS_TaskQueue_Ready(s->tasks, task);
}

/* What it took. Returns the time. */
static uint64_t
end_turn(
    struct GameCoreScheduler* s,
    struct Turn const* turn)
{
    bool asked;
    uint64_t now;
    uint32_t us;

    s->turn_count++;
    if( s->frame_locked )
        return 0;
    asked = count_upload_time(s, turn->first);
    now = now_us(s);
    us = (uint32_t)(now - turn->began_us);
    if( !asked )
        record_cost(s, &turn->piece, us);
    if( !asked && TORI_TELEM_ON(PACER) )
        count_turn(s, &turn->piece, turn->name, us);
    if( turn->first )
        s->guaranteed_turns_us += us;
    return now;
}

void
GameCoreScheduler_BeginGuaranteedTurns(struct GameCoreScheduler* s)
{
    assert(s);
    s->guaranteed_age = s->frame_locked ? 0 : s->tasks->ready.given;
}

enum TasksStopReason
GameCoreScheduler_RunUntil(
    struct GameCoreScheduler* s,
    struct IoQueue* io,
    uint64_t until_us)
{
    uint32_t refused = 0; /* kinds: kind k is bit k */
    enum TasksStopReason why = TASKS_NEED_IO;
    uint64_t now;

    assert(s);
    assert(!s->cleared && "nothing runs after GameCoreScheduler_FreeTasks");
    assert(!s->running && "a Task runs no Tasks");
    set_io_queue(s, io);
    if( s->sealed_turn_is_pending )
    {
        s->sealed_turn_is_pending = false;
        refused = s->refused;
        now = end_turn(s, &s->sealed_turn);
    }
    else
    {
        measure_platform_turn(s);
        take_io_results(s);
        now = now_us(s);
    }
    s->running = true;
    /* v3's words for "no piece fits": so a Task comes back before each, and it is weighed here. */
    if( !s->frame_locked )
        s->pass->slice = (struct ToriRS_Slice){ .deadline_us = 1, .sliced = 1, .spent = 1 };
    for( ;; )
    {
        struct Piece const piece = find_longest_waiting_piece(s, refused);
        struct Turn turn;

        if( s->pass->door->active_count + s->retried_requests >=
                (piece.ready ? MAX_READS_PER_PUMP : 1) ||
            s->queued_upload_us >= MAX_UPLOAD_US_PER_PUMP )
        {
            hand_requests_to_platform(s);
            break;
        }
        if( !piece.ready && s->guaranteed_age )
        {
            s->guaranteed_age = 0; /* all are visited: the rest of the time */
            continue;
        }
        if( !piece.ready )
        {
            why = GameCoreScheduler_HasPendingIo(s) ? TASKS_WAIT_FOR_IO
                  : refused                         ? TASKS_OUT_OF_TIME
                                                    : TASKS_IDLE;
            break;
        }
        if( !s->guaranteed_age && !s->frame_locked &&
            now + s->queued_upload_us + estimate_cost_us(s, &piece) > until_us )
        {
            refused |= 1u << piece.kind;
            continue;
        }
        begin_turn(s, piece.sealed ? &s->sealed_turn : &turn, &piece, now);
        if( piece.sealed )
        {
            s->sealed_turn_is_pending = true;
            s->refused = refused;
            why = TASKS_HAVE_SEALED_TURN;
            break;
        }
        run_piece(s, &piece);
        now = end_turn(s, &turn);
    }
    memset(&s->pass->slice, 0, sizeof(s->pass->slice));
    s->running = false;
    return why;
}

struct TaskReady*
GameCoreScheduler_GetSealedTurn(struct GameCoreScheduler* s)
{
    assert(s);
    assert(s->sealed_turn_is_pending);
    return s->sealed_turn.piece.ready;
}

bool
GameCoreScheduler_HasPendingIo(struct GameCoreScheduler const* s)
{
    assert(s);
    return s->pass->door->first != NULL;
}

void
GameCoreScheduler_CollectIoAnswers(struct GameCoreScheduler* s)
{
    assert(s);
    assert(!s->running);
    take_io_results(s);
}

void
GameCoreScheduler_BeginFrame(
    struct GameCoreScheduler* s,
    struct IoQueue* io)
{
    assert(s);
    assert(!s->running);
    assert(!s->sealed_turn_is_pending && "it is given first");
    set_io_queue(s, io);
    s->frame++;
    s->guaranteed_age = 0;
    s->guaranteed_turns_us = 0;
    s->longest_turn = (struct SchedulerTurn){ .name = "" };
    s->longest_name[0] = '\0';
    s->had_work = false;
    take_io_results(s);
    /* v3's TASK_AWAIT_FRAME: a frame was shown. */
    ToriRS_Trigger_FireIfPrimed(&s->pass->frame.shown);
    ToriRS_Trigger_Fire(&s->next_frame);
    ToriRS_Trigger_Prime(&s->next_frame, &s->frames);
}

/* The trigger that fires when the next frame begins. */
struct ToriRS_Trigger*
GameCoreScheduler_GetNextFrameTrigger(struct GameCoreScheduler* s)
{
    assert(s);
    return &s->next_frame;
}

/* ---- asked ------------------------------------------------------------------------------- */

uint32_t
GameCoreScheduler_GetTurnCount(struct GameCoreScheduler const* s)
{
    assert(s);
    return s->turn_count;
}

uint32_t
GameCoreScheduler_GuaranteedTurnsUs(struct GameCoreScheduler const* s)
{
    assert(s);
    return s->guaranteed_turns_us;
}

struct SchedulerTurn
GameCoreScheduler_GetLongestTurn(struct GameCoreScheduler const* s)
{
    struct SchedulerTurn longest;

    assert(s);
    longest = s->longest_turn;
    longest.name = s->longest_name;
    return longest;
}

bool
GameCoreScheduler_HadWork(struct GameCoreScheduler const* s)
{
    assert(s);
    return s->had_work || s->tasks->ready.count > 0 || ToriRS_TaskQueue_SealedReady(s->tasks);
}

struct ToriRS_TaskQueue*
GameCoreScheduler_GetTaskQueue(struct GameCoreScheduler* s)
{
    assert(s);
    return s->tasks;
}

int
GameCoreScheduler_CountTasks(struct GameCoreScheduler const* s)
{
    int count;

    assert(s);
    count = s->tasks->count;
    for( struct Strand const* strand = s->strands; strand; strand = strand->next )
        if( strand->tasks != s->tasks )
            count += strand->count;
    return count;
}

static void
print_queue(
    char const* on,
    struct ToriRS_TaskQueue const* tasks)
{
    char chain[512];

    for( struct ToriRS_Task const* task = tasks->head; task; task = task->next )
    {
        ToriRS_TaskChainFormat(task, chain, sizeof(chain));
        TORI_TELEM_LINE(QUEUE_CONTRACT, "scheduler: %s: %s\n", on, chain);
    }
}

void
GameCoreScheduler_PrintWorkCosts(struct GameCoreScheduler const* s)
{
    assert(s);
    for( int kind = 0; kind < LEDGER_KIND_COUNT; kind++ )
    {
        struct WorkCost const* const price = &s->costs[kind];

        if( price->sample_count > 0 )
            TORI_TELEM_LINE(
                PACER,
                "pieces: %-8s %7u, %6.0f us on average, longest %6.2f ms (%s), %u over 1 ms\n",
                LedgerKindId_Name(kind),
                price->sample_count,
                (double)price->sum_us / price->sample_count,
                (double)price->longest_us / 1000.0,
                price->longest_name,
                price->over_1ms);
    }
}

void
GameCoreScheduler_PrintTasks(struct GameCoreScheduler const* s)
{
    assert(s);
    print_queue("tasks", s->tasks);
    for( struct Strand const* strand = s->strands; strand; strand = strand->next )
        if( strand->tasks != s->tasks )
            print_queue(strand->name, strand->tasks);
}
