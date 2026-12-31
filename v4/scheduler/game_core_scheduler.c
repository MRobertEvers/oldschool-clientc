#include "scheduler/game_core_scheduler.h"

#include "platform/platform_worker_thread.h"
#include "scheduler/scheduler_host.h"
#include "task/workers/task_workers.h"
#include "telemetry/telemetry.h"
#include "worker/kinds.h"

#include <stdio.h>
#include <string.h>

enum
{
    /* The platform has its turn when no Task can go on, or when so many requests are asked for. */
    READS_TOGETHER = 32,
    /* Or when the uploads among them are taken to last so long: else, while Tasks have work for all
     * of the frame, it would have its turn once in it. */
    UPLOADS_TOGETHER_US = 1000,
    /* What a piece is taken to cost while its kind has not been measured twice. */
    FIRST_US = 500,
    PRICE_READINGS = 16,
    /* The number of a read that has gone away, in its `pending`: none of the platform's. */
    READS_AWAY_FROM = IO_PLATFORM_NUMBERS
};

/* What a kind of piece costs: the second largest of its last readings, so that one outlier changes
 * nothing, and two dear ones in a row are believed at once. */
struct Price
{
    float us_per_amount[PRICE_READINGS];
    uint32_t readings;
    float price;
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

struct GameCoreScheduler
{
    struct SchedulerHost host;
    bool frame_locked;
    bool running;
    struct ToriRS_TaskQueue* tasks;
    struct ToriRS_TriggerState triggers;
    struct ToriRS_Pass* pass;
    struct IoQueue* io; /* the main loop's; the pass's door is in it. NULL before the first frame */
    int asked_again;    /* of the queue: requests that the platform is to look at once more */
    /* What it was called for last: how much of which kind (amount 0: nothing); LEDGER_NO_KIND, of
     * several; and when that was. */
    struct ToriRS_Unit asked;
    uint64_t asked_us;
    /* Of the requests that it has not seen yet so many are weighed, and the uploads among them are
     * taken to cost so much; and those of further turns, which only fill spare time. */
    int weighed;
    uint64_t submitted_us;
    uint64_t spare_us;
    struct TaskWorkers* workers; /* NULL after GameCoreScheduler_Clear */
    struct Strand* strands;
    bool may_use_worker; /* GameCoreScheduler_AllowWorker */
    bool reads_away;     /* what would wait for the disk is read by the background thread first */
    int last_away;       /* the number of the last such read, which is in its item's `pending` */

    struct ToriRS_Trigger next_frame;
    struct ToriRS_TriggerOwner frames;
    uint32_t frame; /* TaskReady::turn is the last in which it had a turn; 0: it has not begun */
    /* From _VisitAll until all are visited: the age of the youngest that is visited (one that comes
     * meanwhile has its visit in the next frame). 0: it does not. */
    uint64_t visit_to;
    uint32_t visits_us;
    uint32_t turns; /* since the start */
    bool busy;
    struct SchedulerTurn longest;
    char longest_name[32]; /* the Task may be gone */

    struct Price prices[LEDGER_KIND_COUNT];
};

/* A Task that can go on, or a sealed one, and what it goes on with. */
struct Piece
{
    struct TaskReady* place; /* NULL: there is none */
    bool sealed;
    int kind;
    uint32_t amount;
};

/* ---- made and freed --------------------------------------------------------------------- */

/* An archive that was read is unpacked in pieces. */
static int
unpack_when(
    void* user,
    struct ToriRS_Task const* read)
{
    return TASK_WHEN_THERE_IS_TIME;
}

struct GameCoreScheduler*
GameCoreScheduler_New(
    struct SchedulerHost host,
    bool frame_locked)
{
    struct GameCoreScheduler* const s = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*s));

    assert(s);
    s->host = host;
    s->frame_locked = frame_locked;
    s->may_use_worker = true;
    s->frame = 1;
    s->pass = ToriRS_Pass_New();
    ToriRS_TriggerState_Init(&s->triggers);
    s->tasks = ToriRS_TaskQueue_New();
    ToriRS_TaskQueue_SetTriggers(s->tasks, &s->triggers);
    s->workers = TaskWorkers_New(s->tasks, s->tasks, frame_locked ? NULL : host.worker);
    TaskWorkers_SetPatience(s->workers, unpack_when, NULL);
    /* The one that waits longest goes first, among the sealed ones too. */
    s->tasks->sealed->small_first = 0;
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
GameCoreScheduler_Clear(struct GameCoreScheduler* s)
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
    TaskWorkers_Free(s->workers);
    s->workers = NULL;
    s->busy = false;
}

void
GameCoreScheduler_Free(struct GameCoreScheduler* s)
{
    if( !s )
        return;
    GameCoreScheduler_Clear(s);
    assert(!s->strands && "strands are freed before the scheduler");
    ToriRS_Trigger_Retire(&s->next_frame);
    ToriRS_TaskQueue_Free(s->tasks);
    ToriRS_Pass_Free(s->pass);
    ToriMem_Free(ToriMem_Process(), s);
}

void
GameCoreScheduler_Start(
    struct GameCoreScheduler* s,
    struct ToriRS_Task* task)
{
    assert(s);
    assert(task);
    assert(s->workers && "nothing is posted after GameCoreScheduler_Clear");
    ToriRS_TaskQueue_Add(s->tasks, task);
}

void
GameCoreScheduler_Cancel(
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
            GameCoreScheduler_Cancel(s, task);
        }
    for( at = &s->strands; *at != strand; at = &(*at)->next )
        assert(*at);
    *at = strand->next;
    ToriMem_Free(ToriMem_Process(), strand);
}

void
Strand_Post(
    struct Strand* strand,
    struct ToriRS_Task* task)
{
    assert(strand);
    assert(task);
    assert(strand->scheduler->workers && "nothing is posted after GameCoreScheduler_Clear");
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
stop_client(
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
stop_flood(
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
            stop_client(strand, strand->tasks->head);
        if( ++ran == STRAND_MOST && strand->tasks->head )
            stop_flood(strand, strand->tasks->head);
        if( until_us != UINT64_MAX && now_us(s) >= until_us )
            break;
    }
    s->running = false;
    return !strand->tasks->head;
}

void
Strand_Run(struct Strand* strand)
{
    (void)Strand_RunUntil(strand, UINT64_MAX);
}

int
Strand_Count(struct Strand const* strand)
{
    assert(strand);
    return strand->count;
}

/* ---- what a piece costs ------------------------------------------------------------------ */

static uint64_t
cost_us(
    struct GameCoreScheduler const* s,
    struct Piece const* piece)
{
    struct Price const* const price = &s->prices[piece->kind];

    if( price->readings < 2 )
        return FIRST_US;
    return (uint64_t)(price->price * (float)piece->amount + 0.5f);
}

static void
learn(
    struct GameCoreScheduler* s,
    struct Piece const* piece,
    uint32_t us)
{
    struct Price* const price = &s->prices[piece->kind];
    float const reading = (float)us / (float)piece->amount;
    float most = 0.0f;

    price->us_per_amount[price->readings++ % PRICE_READINGS] = reading;
    price->price = 0.0f;
    for( uint32_t i = 0; i < PRICE_READINGS && i < price->readings; i++ )
    {
        float const one = price->us_per_amount[i];

        if( one >= most )
        {
            price->price = most;
            most = one;
        }
        else if( one > price->price )
            price->price = one;
    }
}

/* Which one it is, down to the Task that it waits for: before the turn, after which it may be
 * gone. */
static char const*
name_of(struct Piece const* piece)
{
    struct ToriRS_Task const* task;

    if( piece->sealed )
        return "sealed";
    task = TASK_READY_OF(piece->place, struct ToriRS_Task, ready);
    while( task->inline_child )
        task = task->inline_child;
    return task->name;
}

/* What only says where the time went: behind TORI_TELEM_ON(PACER), and so not in a build without
 * telemetry (make TELEMETRY=0). */
static void
tally(
    struct Price* price,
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
tally_turn(
    struct GameCoreScheduler* s,
    struct Piece const* piece,
    char const* name,
    uint32_t us)
{
    tally(&s->prices[piece->kind], name, us);
    if( us <= s->longest.us )
        return;
    s->longest = (struct SchedulerTurn){ NULL, piece->kind, piece->amount, us };
    strcpy(s->longest_name, name);
}

/* ---- Tasks and requests in turns ---------------------------------------------------------- */

/* ---- reads that would wait for the disk ---- */

/* One of them: the background thread has the system bring it into its memory, and then the platform
 * is asked for it again. Who asked notices nothing: its answer comes later. */
struct Task_ReadAway
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCoreScheduler* s;
    int number;
    struct ReadKindIn what;
    struct SealedAnswer answer;
};

static struct TaskParcel*
read_parcel(struct ReadKindIn const* what)
{
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(*what));
    struct TaskParcel* const parcel = TaskParcel_New(&layout);

    TaskParcel_Write(parcel, at, what, sizeof(*what));
    return parcel;
}

/* The background thread has had it: it is asked for again, and now waits for nothing. */
static void
ask_again(
    struct GameCoreScheduler* s,
    int number)
{
    struct ToriRS_IOItem* const item = IoQueue_Find(s->io, number);

    if( !item )
        return;
    item->pending = IO_DO;
    s->asked_again++;
}

static enum ToriRS_TaskStep
read_away_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_ReadAway* const self = (struct Task_ReadAway*)task;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(
        self,
        CreateTask_Sealed(self->s->workers, KIND_READ, 0, read_parcel(&self->what), &self->answer));
    ask_again(self->s, self->number);
    PT_END(&self->pt);
}

static void
read_away_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable const k_read_away = { .step = read_away_step,
                                                      .free = read_away_free };

static void
send_away(
    struct GameCoreScheduler* s,
    struct ToriRS_IOItem* item)
{
    struct Task_ReadAway* const self = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_read_away;
    strcpy(self->task.name, "ReadAway");
    self->s = s;
    self->number = item->pending = READS_AWAY_FROM + ++s->last_away;
    self->what = (struct ReadKindIn){
        .table = item->u.cache.table_id,
        .first = item->u.cache.archive_id,
        .count = item->kind == TORIRS_IOK_CACHE_GATHER ? item->u.cache.count : 1,
    };
    PT_INIT(&self->pt);
    ToriRS_TaskQueue_Add(s->tasks, &self->task);
}

void
GameCoreScheduler_ReadOnWorker(struct GameCoreScheduler* s)
{
    assert(s);
    s->reads_away = !s->frame_locked && s->host.worker;
}

void
GameCoreScheduler_AllowWorker(
    struct GameCoreScheduler* s,
    bool allowed)
{
    assert(s);
    if( s->may_use_worker == allowed || !s->host.worker )
        return;
    s->may_use_worker = allowed;
    ToriPlatform_WorkerThread_SetAllowed(s->host.worker, allowed); /* for who draws with it */
}

/* ---- the queue of requests ---- */

/* Tasks have pointers into it: it is the same one for as long as there are Tasks. */
static void
use_queue(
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
weigh_uploads(
    struct GameCoreScheduler* s,
    bool first_turn)
{
    struct ToriRS_IODoor const* const door = s->pass->door;
    bool found = false;

    for( ; s->weighed < door->active_count; s->weighed++ )
        if( is_upload(door->active[s->weighed]) )
        {
            struct ToriRS_Unit const unit = IoQueue_UnitOf(door->active[s->weighed]);
            uint64_t const cost =
                cost_us(s, &(struct Piece){ .kind = unit.kind, .amount = unit.amount });

            s->submitted_us += cost;
            s->spare_us += first_turn ? 0 : cost;
            found = true;
        }
    return found;
}

static void
add_asked(
    struct GameCoreScheduler* s,
    struct ToriRS_IOItem const* item)
{
    struct ToriRS_Unit const unit =
        is_upload(item) ? IoQueue_UnitOf(item) : (struct ToriRS_Unit){ LEDGER_READ, 1 };

    /* What the other requests of v4's own cost is not learned. */
    if( s->asked.amount == 0 )
        s->asked.kind = unit.kind;
    if( s->asked.kind != unit.kind || (IoQueue_IsOwn(item) && !is_upload(item)) )
        s->asked.kind = LEDGER_NO_KIND;
    s->asked.amount += unit.amount;
}

/* What Tasks have asked for since the last time stands in the queue now, and the platform is to
 * have its turn. */
static void
ask_platform(struct GameCoreScheduler* s)
{
    struct ToriRS_IODoor* const door = s->pass->door;
    bool const away = s->reads_away && s->may_use_worker;

    s->asked = (struct ToriRS_Unit){ LEDGER_READ, (uint32_t)s->asked_again };
    for( int i = 0; i < door->active_count; i++ )
    {
        door->active[i]->pending = away ? IO_DO_IF_FAST : IO_DO;
        add_asked(s, door->active[i]);
    }
    s->weighed = 0;
    s->submitted_us = 0;
    s->asked_us = now_us(s);
    s->asked_again = 0;
    ToriRS_IO_Sent(door);
}

/* It was called for requests, and is back: that is a part of the visits of those who asked, but for
 * the uploads that only filled spare time. What a kind costs is learned when it had nothing else to
 * do. */
static void
measure_platform(struct GameCoreScheduler* s)
{
    struct Piece const asked = { .kind = s->asked.kind, .amount = s->asked.amount };
    uint32_t us;

    s->asked.amount = 0;
    if( s->frame_locked || asked.amount == 0 )
        return;
    us = (uint32_t)(now_us(s) - s->asked_us);
    s->visits_us += us > s->spare_us ? us - (uint32_t)s->spare_us : 0;
    s->spare_us = 0;
    if( asked.kind == LEDGER_NO_KIND )
        return;
    learn(s, &asked, us);
    if( TORI_TELEM_ON(PACER) )
        tally(&s->prices[asked.kind], "the platform", us);
}

/* Who waits for what the platform has answered since can go on. */
static void
take_answers(struct GameCoreScheduler* s)
{
    for( struct ToriRS_IOAsk* ask = s->pass->door->first; ask; ask = ask->next )
        if( ask->item.pending == IO_WOULD_BLOCK )
            send_away(s, &ask->item);
    ToriRS_IO_Settle(s->pass->door);
}

/* ---- turns ---- */

/* From _VisitAll until all are visited, only those that had no turn in this frame. */
static int
to_visit(
    void* user,
    struct TaskReady const* place)
{
    struct GameCoreScheduler const* const s = user;

    return !s->visit_to || (place->turn != s->frame && place->age <= s->visit_to);
}

/* And one that is on a strand and has not begun waits until no other of the strand can go on. */
static int
may_go(
    void* user,
    struct TaskReady const* place)
{
    struct GameCoreScheduler const* const s = user;
    struct ToriRS_Task const* const task = TASK_READY_OF(place, struct ToriRS_Task, ready);
    struct Strand const* strand = s->strands;

    if( !to_visit(user, place) )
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
waits_longest(
    struct GameCoreScheduler* s,
    uint32_t refused)
{
    uint64_t const skip = (uint64_t)refused << 1 | (refused >> LEDGER_SMALL & 1u);
    struct TaskReady* const task = TaskReadyList_Next(&s->tasks->ready, skip, may_go, s);
    struct TaskReady* const sealed = TaskReadyList_Next(s->tasks->sealed, skip, to_visit, s);
    struct Piece piece = { .place = task, .kind = LEDGER_SMALL, .amount = 1 };

    if( sealed && (!task || sealed->age < task->age) )
        piece = (struct Piece){ .place = sealed, .sealed = true, .amount = 1 };
    if( piece.place && piece.place->row > 0 )
    {
        piece.kind = piece.place->row - 1;
        if( !piece.sealed )
            piece.amount = TASK_READY_OF(task, struct ToriRS_Task, ready)->unit.amount;
    }
    return piece;
}

/* A turn: one piece; frame_locked, all until it waits or ends. */
static void
give_turn(
    struct GameCoreScheduler* s,
    struct Piece const* piece)
{
    struct ToriRS_TaskQueue* const tasks = s->tasks;
    struct TaskReadyList* const list = piece->sealed ? tasks->sealed : &tasks->ready;
    struct TaskReady* const place = piece->place;
    int refused;

    /* From now on it has waited the shortest. Before the turn: a sealed one may be gone after
     * it. */
    TaskReadyList_Take(list, place);
    TaskReadyList_Give(&tasks->ready, place);
    TaskReadyList_Put(list, place, place->row);
    place->turn = s->frame;
    if( piece->sealed )
        tasks->sealed_turn(tasks->sealed_user, place, &s->pass->slice, 1, &refused);
    else
    {
        struct ToriRS_Task* const task = TASK_READY_OF(place, struct ToriRS_Task, ready);

        if( ToriRS_TaskQueue_RunTask(tasks, s->pass, task) == TORIRS_STEP_MORE )
            ToriRS_TaskQueue_Ready(tasks, task);
    }
}

void
GameCoreScheduler_VisitAll(struct GameCoreScheduler* s)
{
    assert(s);
    s->visit_to = s->frame_locked ? 0 : s->tasks->ready.given;
}

enum TasksReturn
GameCoreScheduler_RunUntil(
    struct GameCoreScheduler* s,
    struct IoQueue* io,
    uint64_t until_us)
{
    uint32_t refused = 0; /* kinds: kind k is bit k */
    enum TasksReturn why = TASKS_ASK_FOR_IO;
    uint64_t now;

    assert(s);
    assert(s->workers && "nothing runs after GameCoreScheduler_Clear");
    assert(!s->running && "a Task runs no Tasks");
    use_queue(s, io);
    measure_platform(s);
    take_answers(s);
    s->running = true;
    /* v3's words for "no piece fits": so a Task comes back before each, and it is weighed here. */
    if( !s->frame_locked )
        s->pass->slice = (struct ToriRS_Slice){ .deadline_us = 1, .sliced = 1, .spent = 1 };
    now = now_us(s);
    for( ;; )
    {
        struct Piece piece = waits_longest(s, refused);
        char name[sizeof(s->longest_name)];
        bool first;

        if( s->pass->door->active_count + s->asked_again >= (piece.place ? READS_TOGETHER : 1) ||
            s->submitted_us >= UPLOADS_TOGETHER_US )
        {
            ask_platform(s);
            break;
        }
        if( !piece.place && s->visit_to )
        {
            s->visit_to = 0; /* all are visited: the rest of the time */
            continue;
        }
        if( !piece.place )
        {
            why = GameCoreScheduler_HasOutsideWork(s) ? TASKS_WAIT_OUTSIDE
                  : refused                           ? TASKS_HAVE_NO_TIME
                                                      : TASKS_HAVE_NOTHING_TO_DO;
            break;
        }
        if( !s->visit_to && !s->frame_locked &&
            now + s->submitted_us + cost_us(s, &piece) > until_us )
        {
            refused |= 1u << piece.kind;
            continue;
        }
        first = piece.place->turn != s->frame;
        if( TORI_TELEM_ON(PACER) )
            strcpy(name, name_of(&piece));
        s->busy = true;
        give_turn(s, &piece);
        s->turns++;
        if( !s->frame_locked )
        {
            uint64_t const began = now;
            bool const asked = weigh_uploads(s, first);

            now = now_us(s);
            if( !asked )
                learn(s, &piece, (uint32_t)(now - began));
            if( !asked && TORI_TELEM_ON(PACER) )
                tally_turn(s, &piece, name, (uint32_t)(now - began));
            if( first )
                s->visits_us += (uint32_t)(now - began);
        }
    }
    memset(&s->pass->slice, 0, sizeof(s->pass->slice));
    s->running = false;
    return why;
}

bool
GameCoreScheduler_HasOutsideWork(struct GameCoreScheduler const* s)
{
    assert(s);
    return s->pass->door->first ||
           (!s->frame_locked && s->host.worker && TaskWorkers_Busy(s->workers));
}

void
GameCoreScheduler_TakeResults(struct GameCoreScheduler* s)
{
    assert(s);
    assert(!s->running);
    take_answers(s);
    if( !s->frame_locked && s->host.worker )
        TaskWorkers_Pump(s->workers, s->may_use_worker);
}

void
GameCoreScheduler_BeginFrame(
    struct GameCoreScheduler* s,
    struct IoQueue* io)
{
    assert(s);
    assert(!s->running);
    use_queue(s, io);
    s->frame++;
    s->visit_to = 0;
    s->visits_us = 0;
    s->longest = (struct SchedulerTurn){ .name = "" };
    s->longest_name[0] = '\0';
    s->busy = false;
    GameCoreScheduler_TakeResults(s);
    /* v3's TASK_AWAIT_FRAME: a frame was shown. */
    ToriRS_Trigger_FireIfPrimed(&s->pass->frame.shown);
    ToriRS_Trigger_Fire(&s->next_frame);
    ToriRS_Trigger_Prime(&s->next_frame, &s->frames);
}

struct ToriRS_Trigger*
GameCoreScheduler_NextFrame(struct GameCoreScheduler* s)
{
    assert(s);
    return &s->next_frame;
}

/* ---- asked ------------------------------------------------------------------------------- */

uint32_t
GameCoreScheduler_TurnCount(struct GameCoreScheduler const* s)
{
    assert(s);
    return s->turns;
}

uint32_t
GameCoreScheduler_FirstTurnsUs(struct GameCoreScheduler const* s)
{
    assert(s);
    return s->visits_us;
}

struct SchedulerTurn
GameCoreScheduler_LongestTurn(struct GameCoreScheduler const* s)
{
    struct SchedulerTurn longest;

    assert(s);
    longest = s->longest;
    longest.name = s->longest_name;
    return longest;
}

bool
GameCoreScheduler_HadWork(struct GameCoreScheduler const* s)
{
    assert(s);
    return s->busy || s->tasks->ready.count > 0 || ToriRS_TaskQueue_SealedReady(s->tasks);
}

struct ToriRS_TaskQueue*
GameCoreScheduler_Queue(struct GameCoreScheduler* s)
{
    assert(s);
    return s->tasks;
}

struct TaskWorkers*
GameCoreScheduler_Workers(struct GameCoreScheduler* s)
{
    assert(s);
    return s->workers;
}

int
GameCoreScheduler_Count(struct GameCoreScheduler const* s)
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
print_tasks(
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
GameCoreScheduler_PrintPieces(struct GameCoreScheduler const* s)
{
    assert(s);
    for( int kind = 0; kind < LEDGER_KIND_COUNT; kind++ )
    {
        struct Price const* const price = &s->prices[kind];

        if( price->readings > 0 )
            TORI_TELEM_LINE(
                PACER,
                "pieces: %-8s %7u, %6.0f us on average, longest %6.2f ms (%s), %u over 1 ms\n",
                LedgerKindId_Name(kind),
                price->readings,
                (double)price->sum_us / price->readings,
                (double)price->longest_us / 1000.0,
                price->longest_name,
                price->over_1ms);
    }
    if( s->host.worker )
    {
        struct TaskWorkersStats const stats = TaskWorkers_Stats(s->workers);

        TORI_TELEM_LINE(
            PACER,
            "background thread: %d sealed tasks, %d of them reads for the system's memory; %d were "
            "done here, %d again\n",
            stats.worker,
            s->last_away,
            stats.here,
            stats.run_again);
    }
}

void
GameCoreScheduler_Print(struct GameCoreScheduler const* s)
{
    assert(s);
    print_tasks("tasks", s->tasks);
    for( struct Strand const* strand = s->strands; strand; strand = strand->next )
        if( strand->tasks != s->tasks )
            print_tasks(strand->name, strand->tasks);
}
