/*
 * The worker contract: blocks, the worker half's inbox, the worker program
 * (the task runner without the App), the client's end of a conversation and
 * the game thread's service. See taskworker.h for the rules.
 */
#include "taskworker/taskworker.h"

#include "platform/platform_worker.h"
#include "platform/platform_worker_io.h"

#include <rscache.h>

#include "reference_table.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

/* ---- the pairs ------------------------------------------------------------ */

#define TASKWORKER_KIND(upper, camel) extern struct TaskWorker_Type const TaskWorker_##camel##_Type;
TASKWORKER_KINDS
#undef TASKWORKER_KIND

static struct TaskWorker_Type const* const k_taskworker_types[TASKWORKER_KIND_COUNT] = {
    NULL,
#define TASKWORKER_KIND(upper, camel) &TaskWorker_##camel##_Type,
    TASKWORKER_KINDS
#undef TASKWORKER_KIND
};

struct TaskWorker_Type const*
TaskWorker_TypeOf(int kind)
{
    assert(kind > TASKWORKER_KIND_NONE);
    assert(kind < TASKWORKER_KIND_COUNT);
    assert(k_taskworker_types[kind]);
    /* A pair says what a restart replays; there is no default. */
    assert(k_taskworker_types[kind]->conversation == TASKWORKER_STATELESS ||
           k_taskworker_types[kind]->conversation == TASKWORKER_STATEFUL);
    return k_taskworker_types[kind];
}

void
TaskWorker_PrepareStatics(void)
{
    for( int kind = TASKWORKER_KIND_NONE + 1; kind < TASKWORKER_KIND_COUNT; kind++ )
        if( k_taskworker_types[kind]->prepare )
            k_taskworker_types[kind]->prepare();
}

/* ---- blocks --------------------------------------------------------------- */

/* Blocks made in this process (any thread), for TaskWorker_BlocksMade. */
static _Atomic uint64_t g_taskworker_blocks_made;

uint64_t
TaskWorker_BlocksMade(void)
{
    return g_taskworker_blocks_made;
}

struct TaskWorker_Wire*
TaskWorker_WireNew(int size)
{
    struct TaskWorker_Wire* wire;

    g_taskworker_blocks_made++;

    assert(size >= (int)sizeof(struct TaskWorker_Wire));
    /* NET: a block is an IO payload, a heap group's, so either thread may free
     * the one it was handed. */
    wire = ToriMem_Calloc(ToriMem_Net(), 1, (size_t)size);
    assert(wire);
    wire->size = size - (int)sizeof(struct TaskWorker_Wire);
    return wire;
}

void*
TaskWorker_BlockNew(int size)
{
    assert(size >= 0);
    return TaskWorker_WireBlock(TaskWorker_WireNew((int)sizeof(struct TaskWorker_Wire) + size));
}

void*
TaskWorker_BlockCopy(
    void const* bytes,
    int size)
{
    void* block;

    assert(bytes || size == 0);
    block = TaskWorker_BlockNew(size);
    if( size > 0 )
        memcpy(block, bytes, (size_t)size);
    return block;
}

void
TaskWorker_BlockFree(void* block)
{
    if( !block )
        return;
    ToriMem_Free(ToriMem_Net(), TaskWorker_BlockWire(block));
}

int
TaskWorker_BlockSize(void const* block)
{
    assert(block);
    return ((struct TaskWorker_Wire const*)block - 1)->size;
}

struct TaskWorker_Wire*
TaskWorker_BlockWire(void* block)
{
    assert(block);
    return (struct TaskWorker_Wire*)block - 1;
}

void*
TaskWorker_WireBlock(struct TaskWorker_Wire* wire)
{
    assert(wire);
    return wire + 1;
}

/* The whole of a wire block, header included: what a platform posts. */
static int
wire_total(struct TaskWorker_Wire const* wire)
{
    return (int)sizeof(struct TaskWorker_Wire) + wire->size;
}

/* ---- the clock ---------------------------------------------------------------- */

uint64_t
TaskWorker_NowUs(void)
{
#if defined(__EMSCRIPTEN__)
    return (uint64_t)(emscripten_get_now() * 1000.0);
#elif defined(_WIN32)
    /* QueryPerformanceCounter: on XP too, where mingw's clock_gettime would
     * come from winpthreads. */
    LARGE_INTEGER now;
    LARGE_INTEGER freq;

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)((now.QuadPart / freq.QuadPart) * 1000000 +
                      (now.QuadPart % freq.QuadPart) * 1000000 / freq.QuadPart);
#else
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#endif
}

static uint64_t
slice_now_us(void* ud)
{
    (void)ud;
    return TaskWorker_NowUs();
}

/* ---- the worker program ------------------------------------------------------- */

/* A store read out, by id: the half it is for. */
struct TaskWorker_ReadEntry
{
    uint32_t id;
    struct TaskWorker_Inbox* inbox;
};

/* A worker half a worker thread hosts. */
struct TaskWorker_Hosted
{
    uint32_t conversation;
    int kind;
    struct ToriRS_Task* half;
    struct TaskWorker_Inbox* inbox;
    /* The SEND block it is answering (its inbox borrows the payload). */
    void* message;
    /* The OPEN's start bytes: a STATELESS pair's half is made fresh from
     * them before each SEND it has not answered yet. */
    void* start;
    /* Its half has answered a message. */
    int answered;
};

struct TaskWorker_Program
{
    struct TaskWorker_StoreConfig config;
    /* The platform's backing (platform_worker_io.h), made on the first read. */
    struct ToriPlatform_WorkerIO* store;
    uint32_t next_read_id;
    struct TaskWorker_ReadEntry* reads;
    int read_count;
    int read_cap;
    /* Decoded reference tables, by on-disk table. */
    struct RSCache_ReferenceTable* ref_tables[256];
    /* What pairs keep besides (TaskWorker_ProgramKeep). */
    struct
    {
        uint32_t key;
        void* value;
        void (*free_value)(void*);
    } kept[TASKWORKER_PROGRAM_KEPT_MAX];
    int kept_count;
    /* A worker thread's: the halves it hosts, and the batch they run in. */
    struct TaskWorker_Hosted* hosted;
    int hosted_count;
    int hosted_cap;
    struct ToriRS_IOBatch* io;
    /* Replies waiting to be posted. */
    struct TaskWorker_Wire** outbox;
    int outbox_count;
    int outbox_cap;
    /* Where the next turn starts (round the halves). */
    int turn_at;
    /* Counters. */
    int store_reads;
    int store_misses;
};

struct TaskWorker_Program*
TaskWorker_ProgramNew(void)
{
    struct TaskWorker_Program* program = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*program));

    assert(program);
    return program;
}

void
TaskWorker_ProgramFree(struct TaskWorker_Program* program)
{
    if( !program )
        return;
    for( int i = 0; i < program->hosted_count; i++ )
    {
        struct TaskWorker_Hosted* h = &program->hosted[i];

        TaskWorker_InboxRetire(h->inbox);
        task_free(h->half);
        TaskWorker_BlockFree(h->message);
        TaskWorker_BlockFree(h->start);
    }
    for( int i = 0; i < program->outbox_count; i++ )
        ToriMem_Free(ToriMem_Net(), program->outbox[i]);
    for( int i = 0; i < 256; i++ )
        if( program->ref_tables[i] )
            RSCache_ReferenceTableFree(program->ref_tables[i]);
    for( int i = 0; i < program->kept_count; i++ )
        program->kept[i].free_value(program->kept[i].value);
    ToriPlatform_WorkerIO_Free(program->store);
    if( program->io )
        ToriRS_IOBatch_Free(program->io);
    ToriMem_Free(ToriMem_Assets(), program->hosted);
    ToriMem_Free(ToriMem_Assets(), program->outbox);
    ToriMem_Free(ToriMem_Assets(), program->reads);
    ToriMem_Free(ToriMem_Assets(), program);
}

void
TaskWorker_ProgramConfigure(
    struct TaskWorker_Program* program,
    struct TaskWorker_StoreConfig const* config)
{
    assert(program);
    assert(config);
    ToriPlatform_WorkerIO_Free(program->store);
    program->store = NULL;
    program->config = *config;
    program->config.dir[sizeof(program->config.dir) - 1] = '\0';
}

int
TaskWorker_ProgramHosted(struct TaskWorker_Program const* program)
{
    assert(program);
    return program->hosted_count;
}

struct RSCache_ReferenceTable*
TaskWorker_ProgramRefTable(
    struct TaskWorker_Program* program,
    int table)
{
    assert(program);
    assert(table >= 0);
    assert(table < 256);
    return program->ref_tables[table];
}

void
TaskWorker_ProgramKeepRefTable(
    struct TaskWorker_Program* program,
    int table,
    struct RSCache_ReferenceTable* decoded)
{
    assert(program);
    assert(table >= 0);
    assert(table < 256);
    assert(decoded);
    if( program->ref_tables[table] )
        RSCache_ReferenceTableFree(program->ref_tables[table]);
    program->ref_tables[table] = decoded;
}

void*
TaskWorker_ProgramKept(
    struct TaskWorker_Program* program,
    uint32_t key)
{
    assert(program);
    for( int i = 0; i < program->kept_count; i++ )
        if( program->kept[i].key == key )
            return program->kept[i].value;
    return NULL;
}

void
TaskWorker_ProgramKeep(
    struct TaskWorker_Program* program,
    uint32_t key,
    void* value,
    void (*free_value)(void*))
{
    assert(program);
    assert(value);
    assert(free_value);
    assert(!TaskWorker_ProgramKept(program, key));
    assert(program->kept_count < TASKWORKER_PROGRAM_KEPT_MAX);
    program->kept[program->kept_count].key = key;
    program->kept[program->kept_count].value = value;
    program->kept[program->kept_count].free_value = free_value;
    program->kept_count++;
}

static void
program_read_forget(
    struct TaskWorker_Program* program,
    uint32_t id)
{
    for( int i = 0; i < program->read_count; i++ )
    {
        if( program->reads[i].id != id )
            continue;
        program->reads[i] = program->reads[--program->read_count];
        return;
    }
}

void
TaskWorker_ProgramStoreLanded(
    struct TaskWorker_Program* program,
    uint32_t id,
    void* container)
{
    struct TaskWorker_Inbox* inbox = NULL;

    assert(program);
    for( int i = 0; i < program->read_count && !inbox; i++ )
        if( program->reads[i].id == id )
            inbox = program->reads[i].inbox;
    if( !inbox )
    {
        /* Its half has gone (a client closed while the read was out). */
        TaskWorker_BlockFree(container);
        return;
    }
    program_read_forget(program, id);
    assert(inbox->read.state == TASKWORKER_READ_PENDING);
    assert(inbox->read.id == id);
    inbox->read.bytes = container;
    inbox->read.state = TASKWORKER_READ_DONE;
    if( !container )
        program->store_misses++;
    /* Inline: the client parked on it. */
    if( inbox->read_wake && ToriRS_Trigger_Primed(inbox->read_wake) )
        ToriRS_Trigger_Fire(inbox->read_wake);
    inbox->read_wake = NULL;
}

/* ---- the worker half's side ------------------------------------------------------- */

int
TaskWorker_MessageOp(struct TaskWorker_Inbox const* inbox)
{
    assert(inbox);
    assert(inbox->has_message);
    return inbox->op;
}

void const*
TaskWorker_Message(
    struct TaskWorker_Inbox const* inbox,
    int* size)
{
    assert(inbox);
    assert(size);
    assert(inbox->has_message);
    *size = inbox->message_size;
    return inbox->message;
}

void
TaskWorker_Reply(
    struct TaskWorker_Inbox* inbox,
    int op,
    void* block)
{
    assert(inbox);
    /* Once per message: a worker speaks only when spoken to. */
    assert(inbox->has_message);
    assert(inbox->in_hand);
    assert(!inbox->replied);
    inbox->replied = 1;
    inbox->reply_op = op;
    inbox->reply = block;
}

void
TaskWorker_StoreBegin(
    struct TaskWorker_Inbox* inbox,
    int table,
    int archive,
    int flags)
{
    struct TaskWorker_Program* program;

    assert(inbox);
    assert(inbox->program);
    assert(inbox->read.state != TASKWORKER_READ_PENDING);
    assert(table >= 0);
    assert(archive >= 0);
    program = inbox->program;
    TaskWorker_StoreRelease(inbox);
    inbox->read.state = TASKWORKER_READ_PENDING;
    inbox->read.id = ++program->next_read_id;
    if( inbox->read.id == 0 )
        inbox->read.id = ++program->next_read_id;
    if( program->read_count == program->read_cap )
    {
        program->read_cap = program->read_cap ? program->read_cap * 2 : 8;
        program->reads = ToriMem_Realloc(
            ToriMem_Assets(), program->reads, (size_t)program->read_cap * sizeof(*program->reads));
        assert(program->reads);
    }
    program->reads[program->read_count].id = inbox->read.id;
    program->reads[program->read_count].inbox = inbox;
    program->read_count++;
    program->store_reads++;
    if( program->config.epoch == 0 )
    {
        /* No store: nothing is stored. */
        TaskWorker_ProgramStoreLanded(program, inbox->read.id, NULL);
        return;
    }
    /* A disk answers here, before this returns; the browser's database later
     * (TaskWorker_ProgramStoreLanded). */
    ToriPlatform_WorkerIO_Read(program, &program->store, &program->config, inbox->read.id, table, archive, flags);
}

void const*
TaskWorker_StoreBytes(
    struct TaskWorker_Inbox const* inbox,
    int* size)
{
    assert(inbox);
    assert(size);
    assert(inbox->read.state == TASKWORKER_READ_DONE);
    if( !inbox->read.bytes )
    {
        *size = 0;
        return NULL;
    }
    *size = TaskWorker_BlockSize(inbox->read.bytes);
    return inbox->read.bytes;
}

void
TaskWorker_StoreRelease(struct TaskWorker_Inbox* inbox)
{
    assert(inbox);
    assert(inbox->read.state != TASKWORKER_READ_PENDING);
    TaskWorker_BlockFree(inbox->read.bytes);
    inbox->read.bytes = NULL;
    inbox->read.state = TASKWORKER_READ_NONE;
}

void
TaskWorker_InboxRetire(struct TaskWorker_Inbox* inbox)
{
    assert(inbox);
    if( inbox->read.state == TASKWORKER_READ_PENDING )
    {
        assert(inbox->program);
        /* Its answer, when it lands, finds no one and is freed. */
        program_read_forget(inbox->program, inbox->read.id);
        inbox->read.state = TASKWORKER_READ_NONE;
        inbox->read_wake = NULL;
    }
    TaskWorker_StoreRelease(inbox);
    TaskWorker_BlockFree(inbox->reply);
    inbox->reply = NULL;
}

/* Make a worker half of `kind` from `start` (borrowed), reading `program`. */
static struct ToriRS_Task*
half_new(
    struct TaskWorker_Program* program,
    int kind,
    void const* start,
    int start_size,
    struct TaskWorker_Inbox** inbox_out)
{
    struct TaskWorker_Type const* type = TaskWorker_TypeOf(kind);
    struct ToriRS_Task* half;

    half = type->create(start, start_size, inbox_out);
    assert(half);
    assert(*inbox_out);
    (*inbox_out)->program = program;
    return half;
}

/* Free a worker half, whatever it holds. */
static void
half_free(
    struct ToriRS_Task* half,
    struct TaskWorker_Inbox* inbox)
{
    TaskWorker_InboxRetire(inbox);
    task_free(half);
}

/* Hand `message` (borrowed) to a half awaiting one. */
static void
inbox_deliver(
    struct TaskWorker_Inbox* inbox,
    int op,
    void const* message)
{
    assert(inbox);
    assert(!inbox->has_message || inbox->replied);
    assert(!inbox->reply);
    inbox->has_message = 1;
    inbox->in_hand = 0;
    inbox->replied = 0;
    inbox->op = op;
    inbox->message = message;
    inbox->message_size = message ? TaskWorker_BlockSize(message) : 0;
}

/* The placement has taken the reply: the message is done with. */
static void*
inbox_take_reply(
    struct TaskWorker_Inbox* inbox,
    int* op)
{
    void* reply;

    assert(inbox->replied);
    *op = inbox->reply_op;
    reply = inbox->reply;
    inbox->reply = NULL;
    inbox->has_message = 0;
    inbox->replied = 0;
    inbox->message = NULL;
    inbox->message_size = 0;
    return reply;
}

/* One run of a worker half in `io`. The half's results the placement reads:
 * the reply (inbox), its end, a slice stop (`spent`). A worker half never
 * parks and never queues a game IO item. */
static int
half_run(
    struct ToriRS_Task* half,
    struct ToriRS_IOBatch* io)
{
    int active_before = io->active_count;
    int res = task_run(half, io);

    /* A park needs the trigger layer, which is the game thread's. */
    assert(half->park_req.on == TORIRS_PARK_NONE);
    assert(!half->wants_render);
    assert(io->active_count == active_before);
    (void)active_before;
    return res;
}

static int
half_ended(int res)
{
    return res == PT_ENDED || res == PT_EXITED;
}

static struct TaskWorker_Hosted*
hosted_find(
    struct TaskWorker_Program* program,
    uint32_t conversation)
{
    for( int i = 0; i < program->hosted_count; i++ )
        if( program->hosted[i].conversation == conversation )
            return &program->hosted[i];
    return NULL;
}

static void
hosted_remove(
    struct TaskWorker_Program* program,
    struct TaskWorker_Hosted* h)
{
    int at = (int)(h - program->hosted);

    half_free(h->half, h->inbox);
    TaskWorker_BlockFree(h->message);
    TaskWorker_BlockFree(h->start);
    program->hosted[at] = program->hosted[--program->hosted_count];
}

static void
outbox_push(
    struct TaskWorker_Program* program,
    struct TaskWorker_Wire* wire)
{
    if( program->outbox_count == program->outbox_cap )
    {
        program->outbox_cap = program->outbox_cap ? program->outbox_cap * 2 : 8;
        program->outbox = ToriMem_Realloc(
            ToriMem_Assets(), program->outbox, (size_t)program->outbox_cap * sizeof(*program->outbox));
        assert(program->outbox);
    }
    program->outbox[program->outbox_count++] = wire;
}

void
TaskWorker_ProgramMessage(
    struct TaskWorker_Program* program,
    struct TaskWorker_Wire* wire)
{
    struct TaskWorker_Hosted* h;

    assert(program);
    assert(wire);
    switch( wire->what )
    {
    case TASKWORKER_WIRE_CONFIG:
        assert(wire->size == (int)sizeof(struct TaskWorker_StoreConfig));
        TaskWorker_ProgramConfigure(program, (struct TaskWorker_StoreConfig const*)TaskWorker_WireBlock(wire));
        ToriMem_Free(ToriMem_Net(), wire);
        return;
    case TASKWORKER_WIRE_OPEN:
        assert(!hosted_find(program, wire->conversation));
        if( program->hosted_count == program->hosted_cap )
        {
            program->hosted_cap = program->hosted_cap ? program->hosted_cap * 2 : 4;
            program->hosted = ToriMem_Realloc(
                ToriMem_Assets(), program->hosted, (size_t)program->hosted_cap * sizeof(*program->hosted));
            assert(program->hosted);
        }
        h = &program->hosted[program->hosted_count++];
        memset(h, 0, sizeof(*h));
        h->conversation = wire->conversation;
        h->kind = wire->code;
        h->start = TaskWorker_WireBlock(wire);
        h->half = half_new(program, wire->code, h->start, wire->size, &h->inbox);
        return;
    case TASKWORKER_WIRE_SEND:
        h = hosted_find(program, wire->conversation);
        /* The game thread sends only to a conversation it opened and that
         * has not ended. */
        assert(h);
        assert(!h->message);
        if( h->answered && TaskWorker_TypeOf(h->kind)->conversation == TASKWORKER_STATELESS )
        {
            /* A stateless pair never answers two messages with one half. */
            half_free(h->half, h->inbox);
            h->half = half_new(program, h->kind, h->start, TaskWorker_BlockSize(h->start), &h->inbox);
            h->answered = 0;
        }
        h->message = TaskWorker_WireBlock(wire);
        inbox_deliver(h->inbox, wire->code, h->message);
        return;
    case TASKWORKER_WIRE_CLOSE:
        h = hosted_find(program, wire->conversation);
        /* Closed only with no message out: never mid-work. */
        if( h )
        {
            assert(!h->message);
            hosted_remove(program, h);
        }
        ToriMem_Free(ToriMem_Net(), wire);
        return;
    default:
        /* The game thread's messages are these four: a worker answers, and
         * nothing it is sent can ask it to wait. */
        assert(0 && "taskworker: unknown message to a worker");
        ToriMem_Free(ToriMem_Net(), wire);
        return;
    }
}

/* Could this hosted half run now? */
static int
hosted_runnable(struct TaskWorker_Hosted const* h)
{
    struct TaskWorker_Inbox const* in = h->inbox;

    if( in->read.state == TASKWORKER_READ_PENDING )
        return 0;
    if( in->awaiting && (!in->has_message || in->replied) )
        return 0;
    return 1;
}

/* After a run: send what it replied, end what ended. Returns 1 if `h` was
 * removed. */
static int
hosted_settle(
    struct TaskWorker_Program* program,
    struct TaskWorker_Hosted* h,
    int res)
{
    int ended = half_ended(res);

    if( h->inbox->replied )
    {
        int op;
        void* reply = inbox_take_reply(h->inbox, &op);
        struct TaskWorker_Wire* wire;

        if( !reply )
            reply = TaskWorker_BlockNew(0);
        wire = TaskWorker_BlockWire(reply);
        wire->what = TASKWORKER_WIRE_REPLY;
        wire->conversation = h->conversation;
        wire->code = op;
        wire->flags = ended ? TASKWORKER_REPLY_CLOSED : 0;
        outbox_push(program, wire);
        TaskWorker_BlockFree(h->message);
        h->message = NULL;
        h->answered = 1;
    }
    if( ended )
    {
        /* A half ends with its last message answered. */
        assert(!h->message);
        hosted_remove(program, h);
        return 1;
    }
    return 0;
}

int
TaskWorker_ProgramTurn(
    struct TaskWorker_Program* program,
    uint64_t slice_us)
{
    int any = 0;
    int n;

    assert(program);
    if( !program->io )
        program->io = ToriRS_IOBatch_New();
    n = program->hosted_count;
    if( n == 0 )
        return 0;
    /* Round the halves, starting past the one the last turn started at, so
     * each gets the head in turn. */
    for( int k = 0; k < n && program->hosted_count > 0; k++ )
    {
        int at = (program->turn_at + k) % program->hosted_count;
        struct TaskWorker_Hosted* h = &program->hosted[at];
        struct ToriRS_IOBatch* io = program->io;
        int res;

        if( !hosted_runnable(h) )
            continue;
        io->task = h->half;
        io->slice.now_us = slice_now_us;
        io->slice.now_ud = NULL;
        io->slice.deadline_us = TaskWorker_NowUs() + slice_us;
        io->slice.spent = 0;
        io->slice.sliced = 1;
        io->slice.grace = 1;
        res = half_run(h->half, io);
        io->task = NULL;
        io->slice.deadline_us = 0;
        io->slice.grace = 0;
        if( !hosted_settle(program, h, res) && hosted_runnable(h) )
            any = 1;
    }
    if( program->hosted_count > 0 )
        program->turn_at = (program->turn_at + 1) % program->hosted_count;
    else
        program->turn_at = 0;
    return any;
}

struct TaskWorker_Wire*
TaskWorker_ProgramTakeReply(struct TaskWorker_Program* program)
{
    struct TaskWorker_Wire* wire;

    assert(program);
    if( program->outbox_count == 0 )
        return NULL;
    wire = program->outbox[0];
    memmove(program->outbox, program->outbox + 1, (size_t)(program->outbox_count - 1) * sizeof(*program->outbox));
    program->outbox_count--;
    return wire;
}

/* ---- the service: the game thread's end ---------------------------------------------- */

struct TaskWorker_Conversation
{
    uint32_t id;
    /* NULL once its client let it go: its reply is dropped. */
    struct TaskWorker_Client* client;
    /* Its pair's peak_bytes, admitted against the worker's heap. */
    size_t peak_bytes;
};

struct TaskWorker_Service
{
    struct TaskWorker_StoreConfig config;
    /* The inline placement's store and memo. */
    struct TaskWorker_Program* inline_program;
    struct Platform_Worker* worker;
    int budget_asked;
    struct Platform_WorkerBudget budget;
    /* A worker died: no thread again this session. */
    int worker_lost;
    int threads_allowed;
    uint64_t now_ms;
    uint64_t idle_since_ms;
    uint64_t idle_ms;
    uint32_t next_conversation;
    struct TaskWorker_Conversation* conversations;
    int conversation_count;
    int conversation_cap;
    /* The sum of the open conversations' peak_bytes: what the worker's heap
     * must hold at once. */
    size_t admitted_bytes;
    /* Who fires a client's wake: the thread's reply, or a store read. */
    struct ToriRS_TriggerOwner thread_owner;
    struct ToriRS_TriggerOwner store_owner;
    struct TaskWorker_Stats stats;
};

struct TaskWorker_Service*
TaskWorker_ServiceNew(struct TaskWorker_StoreConfig const* config)
{
    struct TaskWorker_Service* service;
    char const* idle;

    assert(config);
    service = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*service));
    assert(service);
    service->config = *config;
    service->config.dir[sizeof(service->config.dir) - 1] = '\0';
    service->idle_ms = TASKWORKER_IDLE_MS;
    idle = getenv("TORIRS_WORKER_IDLE_MS");
    if( idle && idle[0] )
        service->idle_ms = (uint64_t)strtoull(idle, NULL, 10);
    ToriRS_TriggerOwner_Init(&service->thread_owner, TORIRS_OWNER_EXTERNAL, "worker thread");
    ToriRS_TriggerOwner_Init(&service->store_owner, TORIRS_OWNER_EXTERNAL, "store");
    return service;
}

static void
service_stop_worker(struct TaskWorker_Service* service)
{
    if( !service->worker )
        return;
    Platform_Worker_Stop(service->worker);
    service->worker = NULL;
    service->stats.workers_stopped++;
}

void
TaskWorker_ServiceFree(struct TaskWorker_Service* service)
{
    if( !service )
        return;
    for( int i = 0; i < service->conversation_count; i++ )
        assert(!service->conversations[i].client && "a client outlived its worker service");
    service_stop_worker(service);
    TaskWorker_ProgramFree(service->inline_program);
    ToriRS_TriggerOwner_End(&service->thread_owner, 0);
    ToriRS_TriggerOwner_End(&service->store_owner, 0);
    ToriMem_Free(ToriMem_Assets(), service->conversations);
    ToriMem_Free(ToriMem_Assets(), service);
}

void
TaskWorker_ServiceSetIdleMs(
    struct TaskWorker_Service* service,
    uint64_t idle_ms)
{
    assert(service);
    service->idle_ms = idle_ms;
}

struct TaskWorker_Stats const*
TaskWorker_ServiceStats(struct TaskWorker_Service const* service)
{
    assert(service);
    return &service->stats;
}

int
TaskWorker_ServiceHasWorker(struct TaskWorker_Service const* service)
{
    assert(service);
    return service->worker != NULL;
}

struct TaskWorker_Program*
TaskWorker_ServiceInlineProgram(struct TaskWorker_Service* service)
{
    assert(service);
    if( !service->inline_program )
    {
        service->inline_program = TaskWorker_ProgramNew();
        TaskWorker_ProgramConfigure(service->inline_program, &service->config);
    }
    return service->inline_program;
}

void
TaskWorker_ServiceKillWorker(struct TaskWorker_Service* service)
{
    assert(service);
    assert(service->worker);
    Platform_Worker_Kill(service->worker);
}

/* Post one wire block to the worker. MOVES it. Callers post only to a worker
 * they have just seen alive (service_worker_alive); the platform drops a
 * block posted to one that died since. */
static void
service_post(
    struct TaskWorker_Service* service,
    struct TaskWorker_Wire* wire)
{
    assert(service->worker);
    Platform_Worker_Post(service->worker, wire, wire_total(wire));
}

static void service_lose_worker(struct TaskWorker_Service* service);

/* Is the worker there and alive? One that died is LOST here and now -- its
 * clients wake LOST -- not at the next pump: a send must never go to it. */
static int
service_worker_alive(struct TaskWorker_Service* service)
{
    if( !service->worker )
        return 0;
    if( Platform_Worker_State(service->worker) == PLATFORM_WORKER_DEAD )
    {
        service_lose_worker(service);
        return 0;
    }
    return 1;
}

/* Would an open now be given a thread (the first half of service_worker)? */
static int
service_would_thread(
    struct TaskWorker_Service* service,
    struct TaskWorker_Type const* type)
{
    if( !service->threads_allowed || service->worker_lost )
        return 0;
    if( !service->budget_asked )
    {
        Platform_Worker_Budget(&service->budget);
        service->budget_asked = 1;
    }
    if( service->budget.workers <= 0 )
        return 0;
    /* Admission, in total: a half that would take the halves the worker
     * already hosts past its heap runs inline. Nothing is held for room. */
    if( service->admitted_bytes + type->peak_bytes > service->budget.heap_bytes )
        return 0;
    return 1;
}

int
TaskWorker_ServiceWouldThread(
    struct TaskWorker_Service* service,
    int kind)
{
    assert(service);
    if( service->worker && Platform_Worker_State(service->worker) == PLATFORM_WORKER_DEAD )
        return 0;
    return service_would_thread(service, TaskWorker_TypeOf(kind));
}

/* A worker to open on, starting one if there is none: NULL when the platform
 * has none to give. */
static struct Platform_Worker*
service_worker(
    struct TaskWorker_Service* service,
    struct TaskWorker_Type const* type)
{
    if( !service_would_thread(service, type) )
        return NULL;
    if( !service->worker )
    {
        struct TaskWorker_Wire* config;

        TaskWorker_PrepareStatics();
        service->worker = Platform_Worker_Start(service->budget.heap_bytes);
        if( !service->worker )
        {
            service->worker_lost = 1;
            return NULL;
        }
        service->stats.workers_started++;
        config = TaskWorker_BlockWire(TaskWorker_BlockCopy(&service->config, (int)sizeof(service->config)));
        config->what = TASKWORKER_WIRE_CONFIG;
        service_post(service, config);
    }
    return service->worker;
}

static struct TaskWorker_Conversation*
service_conversation(
    struct TaskWorker_Service* service,
    uint32_t id)
{
    for( int i = 0; i < service->conversation_count; i++ )
        if( service->conversations[i].id == id )
            return &service->conversations[i];
    return NULL;
}

static void
service_conversation_remove(
    struct TaskWorker_Service* service,
    struct TaskWorker_Conversation* conversation)
{
    int at = (int)(conversation - service->conversations);

    assert(service->admitted_bytes >= conversation->peak_bytes);
    service->admitted_bytes -= conversation->peak_bytes;
    service->conversations[at] = service->conversations[--service->conversation_count];
    if( service->conversation_count == 0 )
        service->idle_since_ms = service->now_ms;
}

static uint32_t
service_conversation_add(
    struct TaskWorker_Service* service,
    struct TaskWorker_Client* client,
    size_t peak_bytes)
{
    struct TaskWorker_Conversation* c;

    if( service->conversation_count == service->conversation_cap )
    {
        service->conversation_cap = service->conversation_cap ? service->conversation_cap * 2 : 16;
        service->conversations = ToriMem_Realloc(
            ToriMem_Assets(),
            service->conversations,
            (size_t)service->conversation_cap * sizeof(*service->conversations));
        assert(service->conversations);
    }
    c = &service->conversations[service->conversation_count++];
    c->id = ++service->next_conversation;
    if( c->id == 0 )
        c->id = ++service->next_conversation;
    c->client = client;
    c->peak_bytes = peak_bytes;
    service->admitted_bytes += peak_bytes;
    return c->id;
}

/* The client lets its thread conversation go. With a message out, its
 * reply is dropped when it lands and the worker told to close then; with
 * none, the worker is told now. */
static void
service_let_go(
    struct TaskWorker_Service* service,
    struct TaskWorker_Client* client)
{
    struct TaskWorker_Conversation* c = service_conversation(service, client->conversation);

    client->conversation = 0;
    if( !c )
        return;
    if( client->out && !client->replied && !client->lost )
    {
        c->client = NULL;
        return;
    }
    if( !client->ended && !client->lost && service_worker_alive(service) )
    {
        struct TaskWorker_Wire* close = TaskWorker_BlockWire(TaskWorker_BlockNew(0));

        close->what = TASKWORKER_WIRE_CLOSE;
        close->conversation = c->id;
        service_post(service, close);
    }
    service_conversation_remove(service, c);
}

/* The worker died: every client on it wakes LOST (and goes inline). */
static void
service_lose_worker(struct TaskWorker_Service* service)
{
    struct TaskWorker_Wire* wire;

    service->stats.lost++;
    service->worker_lost = 1;
    /* What it had sent and was not taken goes with it. */
    while( (wire = Platform_Worker_Take(service->worker)) )
        ToriMem_Free(ToriMem_Net(), wire);
    service_stop_worker(service);
    while( service->conversation_count > 0 )
    {
        struct TaskWorker_Conversation* c = &service->conversations[0];
        struct TaskWorker_Client* client = c->client;

        service_conversation_remove(service, c);
        if( !client )
            continue;
        client->lost = 1;
        client->conversation = 0;
        if( ToriRS_Trigger_Primed(&client->wake) )
            ToriRS_Trigger_Fire(&client->wake);
    }
}

void
TaskWorker_ServicePump(
    struct TaskWorker_Service* service,
    int threads_allowed,
    uint64_t now_ms)
{
    struct TaskWorker_Wire* wire;

    assert(service);
    service->threads_allowed = threads_allowed;
    service->now_ms = now_ms;
    if( !service->worker )
        return;
    /* The run became frame-locked (a party host locking): every client still
     * on the thread starts again inline at its next step or send, so a locked
     * run never waits on thread timing. */
    if( !threads_allowed )
    {
        for( int i = 0; i < service->conversation_count; i++ )
        {
            struct TaskWorker_Client* client = service->conversations[i].client;

            if( !client || client->locked )
                continue;
            client->locked = 1;
            service->stats.locked_restarts++;
            if( ToriRS_Trigger_Primed(&client->wake) )
                ToriRS_Trigger_Fire(&client->wake);
        }
    }
    if( Platform_Worker_State(service->worker) == PLATFORM_WORKER_DEAD )
    {
        service_lose_worker(service);
        return;
    }
    while( (wire = Platform_Worker_Take(service->worker)) )
    {
        struct TaskWorker_Conversation* c;
        struct TaskWorker_Client* client;

        /* The only thing a worker sends. */
        assert(wire->what == TASKWORKER_WIRE_REPLY);
        c = service_conversation(service, wire->conversation);
        assert(c && "a reply for a conversation that was never opened");
        client = c->client;
        if( !client )
        {
            /* Let go while it worked: dropped. The worker is told to close
             * the conversation now that it has nothing out. */
            service->stats.replies_dropped++;
            if( !(wire->flags & TASKWORKER_REPLY_CLOSED) )
            {
                struct TaskWorker_Wire* close = TaskWorker_BlockWire(TaskWorker_BlockNew(0));

                close->what = TASKWORKER_WIRE_CLOSE;
                close->conversation = c->id;
                service_post(service, close);
            }
            service_conversation_remove(service, c);
            ToriMem_Free(ToriMem_Net(), wire);
            continue;
        }
        service->stats.replies_thread++;
        assert(client->out);
        assert(!client->replied);
        client->replied = 1;
        client->reply_op = wire->code;
        client->reply = TaskWorker_WireBlock(wire);
        /* Its answer is in: a between-frames pump may step it now. */
        if( client->task )
            client->task->answer_landed = 1;
        if( wire->flags & TASKWORKER_REPLY_CLOSED )
        {
            client->ended = 1;
            client->conversation = 0;
            service_conversation_remove(service, c);
        }
        if( ToriRS_Trigger_Primed(&client->wake) )
            ToriRS_Trigger_Fire(&client->wake);
    }
    if( service->conversation_count == 0 && service->idle_ms != UINT64_MAX &&
        now_ms - service->idle_since_ms >= service->idle_ms )
        service_stop_worker(service);
}

/* ---- the client --------------------------------------------------------------------- */

int
TaskWorker_ClientOpened(struct TaskWorker_Client const* client)
{
    assert(client);
    return client->placement != TASKWORKER_PLACE_NONE;
}

/* A fresh inline half from the kept start (the old one, if any, freed). */
static void
client_fresh_half(struct TaskWorker_Client* client)
{
    struct TaskWorker_Program* program = TaskWorker_ServiceInlineProgram(client->service);

    if( client->half )
        half_free(client->half, client->inbox);
    client->half = half_new(
        program, client->kind, client->start, TaskWorker_BlockSize(client->start), &client->inbox);
    client->feeding_replay = 0;
    client->half_answered = 0;
}

/* Inline from here, in a fresh half that is replayed every logged message
 * (STATEFUL; a STATELESS conversation logs none) before the message out. The
 * inline step feeds them (client_run_inline). */
static void
client_open_inline(struct TaskWorker_Client* client)
{
    client->placement = TASKWORKER_PLACE_INLINE;
    client_fresh_half(client);
    client->replay_at = 0;
}

/* A thread conversation goes inline, the only two ways one can: its worker
 * died, or the run became frame-locked. The thread's reply, if it comes, is
 * dropped. */
static void
client_restart_inline(struct TaskWorker_Client* client)
{
    assert(client->placement == TASKWORKER_PLACE_THREAD);
    if( client->conversation )
        service_let_go(client->service, client);
    /* Nothing more will fire it from the thread. */
    ToriRS_Trigger_Retire(&client->wake);
    if( client->thread_only )
    {
        /* No inline half: the conversation is over, with no reply. */
        TaskWorker_BlockFree(client->reply);
        client->reply = NULL;
        client->reply_op = 0;
        client->replied = 1;
        client->ended = 1;
        client->thread_lost = 1;
        client->lost = 0;
        client->restarts++;
        client->service->stats.restarts++;
        return;
    }
    client->lost = 0;
    client->restarts++;
    client->service->stats.restarts++;
    client_open_inline(client);
}

void
TaskWorker_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    void* start)
{
    struct TaskWorker_Service* service;
    struct TaskWorker_Type const* type;

    assert(io);
    assert(io->task);
    assert(client);
    assert(start);
    /* The batch's owner names its service: an open from a batch that has none
     * is a batch nobody wired for workers. */
    assert(io->workers);
    assert(client->placement == TASKWORKER_PLACE_NONE);
    service = io->workers;
    type = TaskWorker_TypeOf(kind);
    memset(client, 0, sizeof(*client));
    client->kind = kind;
    client->service = service;
    client->task = io->task;
    client->start = start;
    ToriRS_Trigger_Init(&client->wake, "worker reply");

    /* THE PLACEMENT: a thread only for a detached client, and only when the
     * platform has one to give. */
    if( Task_Detached(io->task) && service_worker(service, type) )
    {
        struct TaskWorker_Wire* open;

        client->placement = TASKWORKER_PLACE_THREAD;
        client->conversation = service_conversation_add(service, client, type->peak_bytes);
        open = TaskWorker_BlockWire(TaskWorker_BlockCopy(start, TaskWorker_BlockSize(start)));
        open->what = TASKWORKER_WIRE_OPEN;
        open->conversation = client->conversation;
        open->code = kind;
        service_post(service, open);
        service->stats.opens_thread++;
        return;
    }
    service->stats.opens_inline++;
    client_open_inline(client);
}

int
TaskWorker_ClientOpenThread(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    void* start)
{
    assert(io);
    assert(io->task);
    assert(client);
    assert(start);
    assert(io->workers);
    if( !Task_Detached(io->task) || !service_worker(io->workers, TaskWorker_TypeOf(kind)) )
    {
        TaskWorker_BlockFree(start);
        memset(client, 0, sizeof(*client));
        return 0;
    }
    TaskWorker_ClientOpen(io, client, kind, start);
    assert(client->placement == TASKWORKER_PLACE_THREAD);
    client->thread_only = 1;
    return 1;
}

int
TaskWorker_ClientThreadLost(struct TaskWorker_Client const* client)
{
    assert(client);
    return client->thread_lost;
}

void
TaskWorker_ClientSend(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int op,
    void* message)
{
    assert(io);
    assert(client);
    assert(client->placement != TASKWORKER_PLACE_NONE);
    if( client->thread_lost )
    {
        TaskWorker_BlockFree(message);
        return;
    }
    /* ONE MESSAGE OUT: a client awaits each reply before it sends again. */
    assert(!client->out || client->replied);
    /* The worker half ended: the conversation is over. */
    assert(!client->ended);
    /* The placement is the open's, for the conversation's life: an attached
     * client is inline from open to close and never posts to the thread. */
    assert(client->placement != TASKWORKER_PLACE_THREAD || Task_Detached(io->task));
    (void)io;
    /* A thread conversation whose worker died since the last reply (after a
     * MISSING, say), or whose run has locked, goes inline before this message
     * is sent anywhere. */
    if( client->placement == TASKWORKER_PLACE_THREAD &&
        (client->locked || !service_worker_alive(client->service) || client->lost || !client->conversation) )
        client_restart_inline(client);
    if( client->thread_lost )
    {
        TaskWorker_BlockFree(message);
        client->out = 1;
        return;
    }
    TaskWorker_BlockFree(client->reply);
    if( client->out && TaskWorker_TypeOf(client->kind)->conversation == TASKWORKER_STATEFUL )
    {
        /* Did the inline half now holding the conversation answer it? Then
         * it has seen every logged message; a fresh one (a restart) has not. */
        int seen = client->placement == TASKWORKER_PLACE_INLINE && client->half_answered;

        /* Kept for a restart to replay, with the op it was answered with. */
        assert(client->log_count < TASKWORKER_REPLAY_MESSAGES_MAX &&
               "a stateful conversation sent more messages than a restart can replay");
        client->log_ops[client->log_count] = client->op;
        client->log_reply_ops[client->log_count] = client->reply_op;
        client->log_messages[client->log_count] = client->message;
        client->log_count++;
        if( seen )
            client->replay_at = client->log_count;
    }
    else
        TaskWorker_BlockFree(client->message);
    client->reply = NULL;
    client->replied = 0;
    client->out = 1;
    client->op = op;
    /* An empty message is still a block, so every placement reads one. */
    client->message = message ? message : TaskWorker_BlockNew(0);
    if( TaskWorker_TypeOf(client->kind)->conversation == TASKWORKER_STATEFUL )
    {
        client->log_bytes += TaskWorker_BlockSize(client->message);
        assert(client->log_bytes <= TASKWORKER_REPLAY_BYTES_MAX &&
               "a stateful conversation's messages outgrew what a restart can replay");
    }
    if( client->placement == TASKWORKER_PLACE_THREAD )
    {
        struct TaskWorker_Wire* send;

        /* The client keeps its copy: a restart sends it again. */
        send = TaskWorker_BlockWire(TaskWorker_BlockCopy(client->message, TaskWorker_BlockSize(client->message)));
        send->what = TASKWORKER_WIRE_SEND;
        send->conversation = client->conversation;
        send->code = op;
        service_post(client->service, send);
        ToriRS_Trigger_Prime(&client->wake, &client->service->thread_owner);
        client->service->stats.sends_thread++;
        return;
    }
    client->service->stats.sends_inline++;
    /* STATELESS: this message gets a half of its own. The inline step hands
     * it over (client_run_inline). */
    if( TaskWorker_TypeOf(client->kind)->conversation == TASKWORKER_STATELESS && client->half_answered )
        client_fresh_half(client);
}

/* Park `task` on the client's wake, primed by `owner` if it is not. */
static void
client_park(
    struct ToriRS_Task* task,
    struct TaskWorker_Client* client,
    struct ToriRS_TriggerOwner* owner)
{
    if( !ToriRS_Trigger_Primed(&client->wake) )
        ToriRS_Trigger_Prime(&client->wake, owner);
    ToriRS_TaskAskTrigger(task, TORIRS_TASK_WAIT_WORKER, &client->wake);
}

/* The inline half has replied: take it, and end the half if it ended. */
static void
client_take_inline(
    struct TaskWorker_Client* client,
    int ended)
{
    client->reply = inbox_take_reply(client->inbox, &client->reply_op);
    client->replied = 1;
    client->half_answered = 1;
    if( ended )
    {
        half_free(client->half, client->inbox);
        client->half = NULL;
        client->inbox = NULL;
        client->ended = 1;
    }
}

/* Run the inline half in `io`, feeding it what it should answer: the logged
 * messages a restart replays, then the message out. 1: the message out is
 * answered. 0: the client yields (parked on a store read, or its slice). */
static int
client_run_inline(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    for( ;; )
    {
        struct TaskWorker_Inbox* in = client->inbox;
        int res;

        assert(client->half);
        if( in->read.state == TASKWORKER_READ_PENDING )
        {
            in->read_wake = &client->wake;
            client_park(task, client, &client->service->store_owner);
            return 0;
        }
        if( !in->has_message )
        {
            if( client->replay_at < client->log_count )
            {
                inbox_deliver(in, client->log_ops[client->replay_at], client->log_messages[client->replay_at]);
                client->feeding_replay = 1;
            }
            else
            {
                inbox_deliver(in, client->op, client->message);
                client->feeding_replay = 0;
            }
        }
        res = half_run(client->half, io);
        if( in->replied && client->feeding_replay )
        {
            int op;
            void* reply = inbox_take_reply(in, &op);

            /* The stateful rule (taskworker.h): a replayed message gets the
             * answer it got the first time, and the half lives on. */
            assert(op == client->log_reply_ops[client->replay_at] &&
                   "a replayed message got a different answer: a stateful half's state must follow from its start and "
                   "its messages");
            assert(!half_ended(res) && "a stateful half ended while its conversation was replayed");
            (void)op;
            TaskWorker_BlockFree(reply);
            client->replay_at++;
            client->feeding_replay = 0;
            continue;
        }
        if( in->replied )
        {
            client_take_inline(client, half_ended(res));
            return 1;
        }
        /* A half ends with its last message answered. */
        assert(!half_ended(res) && "a worker half ended without replying");
        if( in->read.state == TASKWORKER_READ_PENDING )
            continue;
        if( client->half->spent )
            task->spent = 1;
        return 0;
    }
}

int
TaskWorker_ClientStep(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    assert(task);
    assert(io);
    assert(client);
    assert(client->out);
    if( client->replied )
        return 1;
    if( client->placement == TASKWORKER_PLACE_THREAD )
    {
        /* Its worker died, or the run locked: the work starts again here. */
        assert(Task_Detached(task));
        if( client->lost || client->locked )
        {
            client_restart_inline(client);
            if( client->thread_lost )
                return 1;
        }
        else
        {
            client_park(task, client, &client->service->thread_owner);
            return 0;
        }
    }
    return client_run_inline(task, io, client);
}

void
TaskWorker_ClientGoInline(struct TaskWorker_Client* client)
{
    assert(client);
    if( client->placement != TASKWORKER_PLACE_THREAD || client->locked )
        return;
    client->locked = 1;
    client->service->stats.locked_restarts++;
    /* Parked on the thread's reply: wake it to restart. */
    if( ToriRS_Trigger_Primed(&client->wake) )
        ToriRS_Trigger_Fire(&client->wake);
}

void const*
TaskWorker_ClientReply(
    struct TaskWorker_Client const* client,
    int* op,
    int* size)
{
    assert(client);
    assert(op);
    assert(size);
    assert(client->replied);
    *op = client->reply_op;
    if( !client->reply )
    {
        *size = 0;
        return NULL;
    }
    *size = TaskWorker_BlockSize(client->reply);
    return *size > 0 ? client->reply : NULL;
}

void*
TaskWorker_ClientTakeReply(
    struct TaskWorker_Client* client,
    int* op,
    int* size)
{
    void* reply;
    assert(client);
    assert(op);
    assert(size);
    assert(client->replied);
    *op = client->reply_op;
    reply = client->reply;
    client->reply = NULL;
    *size = reply ? TaskWorker_BlockSize(reply) : 0;
    return reply;
}

void
TaskWorker_ClientClose(struct TaskWorker_Client* client)
{
    if( !client || client->placement == TASKWORKER_PLACE_NONE )
        return;
    if( client->placement == TASKWORKER_PLACE_THREAD && client->conversation )
        service_let_go(client->service, client);
    if( client->half )
        half_free(client->half, client->inbox);
    ToriRS_Trigger_Retire(&client->wake);
    TaskWorker_BlockFree(client->start);
    TaskWorker_BlockFree(client->message);
    TaskWorker_BlockFree(client->reply);
    for( int i = 0; i < client->log_count; i++ )
        TaskWorker_BlockFree(client->log_messages[i]);
    memset(client, 0, sizeof(*client));
}
