/*
 * TaskWorker_Threaded's worker program: the task runner without the App that
 * a worker thread runs (and the serialized test placement borrows for its
 * store and memo), and the worker half's side of the contract -- its inbox,
 * its store reads, its program memo. See taskworker.h.
 */
#include "taskworker/taskworker_internal.h"

#include "platform/platform_worker_io.h"

#include <rscache.h>

#include "reference_table.h"

#include <assert.h>
#include <string.h>

static uint64_t
slice_now_us(void* ud)
{
    (void)ud;
    return TaskWorker_NowUs();
}

/* ---- the worker program ------------------------------------------------------- */

void
taskworker_program_runner_reap(struct TaskWorker_Program* program)
{
    assert(program);
    if( !program->runner || !program->runner_stale || program->runner_users > 0 )
        return;
    if( !program->runner_ops->drained(program->runner) )
        return;
    program->runner_ops->free(program->runner);
    program->runner = NULL;
    program->runner_stale = 0;
}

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
        TaskWorker_Threaded_BlockFree(h->message);
        TaskWorker_Threaded_BlockFree(h->start);
    }
    /* After the halves: a half's task on the runner is taken off it first. */
    if( program->runner )
        program->runner_ops->free(program->runner);
    for( int i = 0; i < program->outbox_count; i++ )
        TaskWorker_Threaded_WireFree(program->outbox[i]);
    for( int i = 0; i < 256; i++ )
        if( program->ref_tables[i] )
            RSCache_ReferenceTableFree(program->ref_tables[i]);
    for( int i = 0; i < program->kept_count; i++ )
        program->kept[i].free_value(program->kept[i].value);
    for( int i = 0; i < program->retired_count; i++ )
        program->retired[i].free_value(program->retired[i].value);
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
TaskWorker_ProgramStoreBatches(struct TaskWorker_Program* program)
{
    assert(program);
    return ToriPlatform_WorkerIO_Batches(program->store);
}

int
TaskWorker_ProgramHosted(struct TaskWorker_Program const* program)
{
    assert(program);
    return program->hosted_count;
}

void
TaskWorker_ProgramStoreCounts(
    struct TaskWorker_Program const* program,
    int* out_reads,
    int* out_misses)
{
    assert(program);
    assert(out_reads);
    assert(out_misses);
    *out_reads = program->store_reads;
    *out_misses = program->store_misses;
}

static void
ref_table_free(void* table)
{
    RSCache_ReferenceTableFree(table);
}

/* A memo of an older store: freed when no half is hosted. */
static void
program_retire(
    struct TaskWorker_Program* program,
    void* value,
    void (*free_value)(void*))
{
    assert(program->retired_count < (int)(sizeof(program->retired) / sizeof(program->retired[0])));
    program->retired[program->retired_count].value = value;
    program->retired[program->retired_count].free_value = free_value;
    program->retired_count++;
}

/* Free what was retired, when no half can borrow it. */
static void
program_drop_retired(struct TaskWorker_Program* program)
{
    if( program->halves > 0 )
        return;
    for( int i = 0; i < program->retired_count; i++ )
        program->retired[i].free_value(program->retired[i].value);
    program->retired_count = 0;
}

void
TaskWorker_ProgramStoreReplaced(struct TaskWorker_Program* program)
{
    assert(program);
    program->generation++;
    /* Every memo of the old store, retired now: none is handed out again. */
    for( int t = 0; t < 256; t++ )
    {
        if( !program->ref_tables[t] )
            continue;
        program_retire(program, program->ref_tables[t], ref_table_free);
        program->ref_tables[t] = NULL;
    }
    for( int i = 0; i < program->kept_count; i++ )
        program_retire(program, program->kept[i].value, program->kept[i].free_value);
    program->kept_count = 0;
    program_drop_retired(program);
    /* Its runner's caches are the old store's: the next ask makes another,
     * and this one goes once its halves and its tasks are done with it. */
    if( program->runner )
    {
        program->runner_stale = 1;
        taskworker_program_runner_reap(program);
    }
}

uint32_t
TaskWorker_ProgramGeneration(struct TaskWorker_Program const* program)
{
    assert(program);
    return program->generation;
}

struct RSCache_ReferenceTable*
TaskWorker_ProgramRefTable(
    struct TaskWorker_Program* program,
    int table)
{
    assert(program);
    assert(table >= 0);
    assert(table < 256);
    /* One of an older store is not this store's table. */
    if( program->ref_generation[table] != program->generation )
        return NULL;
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
    if( program->ref_tables[table] && program->ref_generation[table] != program->generation )
        program_retire(program, program->ref_tables[table], ref_table_free);
    else if( program->ref_tables[table] )
        RSCache_ReferenceTableFree(program->ref_tables[table]);
    program->ref_tables[table] = decoded;
    program->ref_generation[table] = program->generation;
}

void*
TaskWorker_ProgramKept(
    struct TaskWorker_Program* program,
    uint32_t key)
{
    assert(program);
    for( int i = 0; i < program->kept_count; i++ )
        if( program->kept[i].key == key && program->kept[i].generation == program->generation )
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
    /* An older store's value under the key: retired, not handed out. */
    for( int i = 0; i < program->kept_count; i++ )
    {
        if( program->kept[i].key != key )
            continue;
        program_retire(program, program->kept[i].value, program->kept[i].free_value);
        program->kept[i] = program->kept[--program->kept_count];
        break;
    }
    assert(program->kept_count < TASKWORKER_PROGRAM_KEPT_MAX);
    program->kept[program->kept_count].generation = program->generation;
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
    struct TaskWorker_StoreRead* read;
    int slot = -1;

    assert(program);
    for( int i = 0; i < program->read_count && !inbox; i++ )
        if( program->reads[i].id == id )
        {
            inbox = program->reads[i].inbox;
            slot = program->reads[i].slot;
        }
    if( !inbox )
    {
        /* Its half has gone (a client closed while the read was out). */
        TaskWorker_Threaded_BlockFree(container);
        return;
    }
    program_read_forget(program, id);
    assert(slot >= 0);
    assert(slot < inbox->read_count);
    read = &inbox->reads[slot];
    assert(read->state == TASKWORKER_READ_PENDING);
    assert(read->id == id);
    read->bytes = container;
    read->state = TASKWORKER_READ_DONE;
    if( !container )
        program->store_misses++;
    assert(inbox->reads_pending > 0);
    inbox->reads_pending--;
    if( inbox->reads_pending > 0 )
        return;
    /* Inline: the client parked on the last of them. */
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

int
TaskWorker_StoreAsk(
    struct TaskWorker_Inbox* inbox,
    int table,
    int archive,
    int flags)
{
    struct TaskWorker_Program* program;
    struct TaskWorker_StoreRead* read;
    int slot;

    assert(inbox);
    assert(inbox->program);
    assert(table >= 0);
    assert(archive >= 0);
    program = inbox->program;
    if( inbox->read_count == inbox->read_cap )
    {
        inbox->read_cap = inbox->read_cap ? inbox->read_cap * 2 : 8;
        inbox->reads =
            ToriMem_Realloc(ToriMem_Assets(), inbox->reads, (size_t)inbox->read_cap * sizeof(*inbox->reads));
        assert(inbox->reads);
    }
    slot = inbox->read_count++;
    read = &inbox->reads[slot];
    read->state = TASKWORKER_READ_PENDING;
    read->bytes = NULL;
    read->id = ++program->next_read_id;
    if( read->id == 0 )
        read->id = ++program->next_read_id;
    inbox->reads_pending++;
    if( program->read_count == program->read_cap )
    {
        program->read_cap = program->read_cap ? program->read_cap * 2 : 8;
        program->reads = ToriMem_Realloc(
            ToriMem_Assets(), program->reads, (size_t)program->read_cap * sizeof(*program->reads));
        assert(program->reads);
    }
    program->reads[program->read_count].id = read->id;
    program->reads[program->read_count].slot = slot;
    program->reads[program->read_count].inbox = inbox;
    program->read_count++;
    program->store_reads++;
    if( program->config.epoch == 0 )
    {
        /* No store: nothing is stored. */
        TaskWorker_ProgramStoreLanded(program, read->id, NULL);
        return slot;
    }
    /* A disk answers here, before this returns; the browser's database later,
     * pooled with every read asked before the program yields
     * (TaskWorker_ProgramStoreLanded). `read` is not touched after this: the
     * answer may have grown nothing, but it is the landing's to write. */
    ToriPlatform_WorkerIO_Read(
        program, &program->store, &program->config, inbox->reads[slot].id, table, archive, flags);
    return slot;
}

void const*
TaskWorker_StoreBytesAt(
    struct TaskWorker_Inbox const* inbox,
    int slot,
    int* size)
{
    struct TaskWorker_StoreRead const* read;

    assert(inbox);
    assert(size);
    assert(slot >= 0);
    assert(slot < inbox->read_count);
    read = &inbox->reads[slot];
    assert(read->state == TASKWORKER_READ_DONE);
    if( !read->bytes )
    {
        *size = 0;
        return NULL;
    }
    *size = TaskWorker_Threaded_BlockSize(read->bytes);
    return read->bytes;
}

void const*
TaskWorker_StoreBytes(
    struct TaskWorker_Inbox const* inbox,
    int* size)
{
    assert(inbox);
    assert(inbox->read_count == 1);
    return TaskWorker_StoreBytesAt(inbox, 0, size);
}

void
TaskWorker_StoreRelease(struct TaskWorker_Inbox* inbox)
{
    assert(inbox);
    assert(inbox->reads_pending == 0);
    for( int i = 0; i < inbox->read_count; i++ )
    {
        TaskWorker_Threaded_BlockFree(inbox->reads[i].bytes);
        inbox->reads[i].bytes = NULL;
        inbox->reads[i].state = TASKWORKER_READ_NONE;
    }
    inbox->read_count = 0;
}

void*
TaskWorker_ProgramReadNow(
    struct TaskWorker_Program* program,
    int table,
    int archive,
    int* size)
{
    struct TaskWorker_Inbox inbox;
    void const* bytes;
    void* copy = NULL;
    int slot;

    assert(program);
    assert(size);
    memset(&inbox, 0, sizeof(inbox));
    inbox.program = program;
    *size = 0;
    slot = TaskWorker_StoreAsk(&inbox, table, archive, 0);
    /* A disk answers inside the ask; anything later is not now. */
    if( inbox.reads_pending == 0 )
    {
        bytes = TaskWorker_StoreBytesAt(&inbox, slot, size);
        if( bytes )
        {
            copy = ToriMem_Memdup(ToriMem_Assets(), bytes, (size_t)*size);
            assert(copy);
        }
    }
    if( !copy )
        *size = 0;
    TaskWorker_InboxRetire(&inbox);
    return copy;
}

void
TaskWorker_InboxRetire(struct TaskWorker_Inbox* inbox)
{
    assert(inbox);
    for( int i = 0; i < inbox->read_count; i++ )
    {
        if( inbox->reads[i].state != TASKWORKER_READ_PENDING )
            continue;
        assert(inbox->program);
        /* Its answer, when it lands, finds no one and is freed. */
        program_read_forget(inbox->program, inbox->reads[i].id);
        inbox->reads[i].state = TASKWORKER_READ_NONE;
    }
    inbox->reads_pending = 0;
    inbox->read_wake = NULL;
    inbox->runner_wait = NULL;
    TaskWorker_StoreRelease(inbox);
    ToriMem_Free(ToriMem_Assets(), inbox->reads);
    inbox->reads = NULL;
    inbox->read_cap = 0;
    TaskWorker_Threaded_BlockFree(inbox->reply);
    inbox->reply = NULL;
}

/* Make a worker half of `kind` from `start` (borrowed), reading `program`. */
struct ToriRS_Task*
taskworker_half_new(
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
    program->halves++;
    return half;
}

/* Free a worker half, whatever it holds. */
void
taskworker_half_free(
    struct ToriRS_Task* half,
    struct TaskWorker_Inbox* inbox)
{
    struct TaskWorker_Program* program = inbox->program;

    int const runner_user = inbox->runner_user;

    TaskWorker_InboxRetire(inbox);
    /* Its free takes its tasks off the runner (they count into it). */
    task_free(half);
    assert(program);
    assert(program->halves > 0);
    program->halves--;
    if( runner_user )
    {
        assert(program->runner_users > 0);
        program->runner_users--;
        taskworker_program_runner_reap(program);
    }
    if( program->retired_count > 0 )
        program_drop_retired(program);
}

/* Hand `message` (borrowed) to a half awaiting one. */
void
taskworker_inbox_deliver(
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
    inbox->message_size = message ? TaskWorker_Threaded_BlockSize(message) : 0;
}

/* The placement has taken the reply: the message is done with. */
void*
taskworker_inbox_take_reply(
    struct TaskWorker_Inbox* inbox,
    int* op)
{
    void* reply;

    assert(inbox->replied);
    *op = inbox->reply_op;
    reply = inbox->reply;
    inbox->reply = NULL;
    inbox->has_message = 0;
    /* Nothing in hand: a half that yields after its reply (the world
     * rebuild's serialize-ahead) awaits its next message with none. */
    inbox->in_hand = 0;
    inbox->replied = 0;
    inbox->message = NULL;
    inbox->message_size = 0;
    return reply;
}

/* One run of a worker half in `io`. The half's results the placement reads:
 * the reply (inbox), its end, a slice stop (`spent`). A worker half never
 * parks and never queues a game IO item. */
int
taskworker_half_run(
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

int
taskworker_half_ended(int res)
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

    taskworker_half_free(h->half, h->inbox);
    TaskWorker_Threaded_BlockFree(h->message);
    TaskWorker_Threaded_BlockFree(h->start);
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
        TaskWorker_ProgramConfigure(program, (struct TaskWorker_StoreConfig const*)TaskWorker_Threaded_WireBlock(wire));
        TaskWorker_Threaded_WireFree(wire);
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
        h->start = TaskWorker_Threaded_WireBlock(wire);
        h->half = taskworker_half_new(program, wire->code, h->start, wire->size, &h->inbox);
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
            taskworker_half_free(h->half, h->inbox);
            h->half = taskworker_half_new(program, h->kind, h->start, TaskWorker_Threaded_BlockSize(h->start), &h->inbox);
            h->answered = 0;
        }
        h->message = TaskWorker_Threaded_WireBlock(wire);
        taskworker_inbox_deliver(h->inbox, wire->code, h->message);
        return;
    case TASKWORKER_WIRE_CLOSE:
        h = hosted_find(program, wire->conversation);
        /* Gone already: it ended, or its message was answered and this is
         * the second CLOSE the dropped answer posted. */
        if( h )
        {
            /* Closed mid-work (its client let it go with a message out, as a
             * superseded REBUILD's does): the half goes now, between two of
             * its runs -- its free aborts a build, cancels a gather -- and the
             * message it will never answer is answered CLOSED, the one reply
             * the game thread's record of it waits for. */
            if( h->message )
            {
                struct TaskWorker_Wire* closed = TaskWorker_Threaded_BlockWire(TaskWorker_Threaded_BlockNew(0));

                closed->what = TASKWORKER_WIRE_REPLY;
                closed->conversation = h->conversation;
                closed->code = 0;
                closed->flags = TASKWORKER_REPLY_CLOSED;
                outbox_push(program, closed);
            }
            hosted_remove(program, h);
        }
        TaskWorker_Threaded_WireFree(wire);
        return;
    default:
        /* The game thread's messages are these four: a worker answers, and
         * nothing it is sent can ask it to wait. */
        assert(0 && "taskworker: unknown message to a worker");
        TaskWorker_Threaded_WireFree(wire);
        return;
    }
}

/* Could this hosted half run now? */
static int
hosted_runnable(struct TaskWorker_Hosted const* h)
{
    struct TaskWorker_Inbox const* in = h->inbox;

    if( in->reads_pending > 0 )
        return 0;
    if( in->runner_wait && *in->runner_wait > 0 )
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
    int ended = taskworker_half_ended(res);

    if( h->inbox->replied )
    {
        int op;
        void* reply = taskworker_inbox_take_reply(h->inbox, &op);
        struct TaskWorker_Wire* wire;

        if( !reply )
            reply = TaskWorker_Threaded_BlockNew(0);
        wire = TaskWorker_Threaded_BlockWire(reply);
        wire->what = TASKWORKER_WIRE_REPLY;
        wire->conversation = h->conversation;
        wire->code = op;
        wire->flags = ended ? TASKWORKER_REPLY_CLOSED : 0;
        outbox_push(program, wire);
        TaskWorker_Threaded_BlockFree(h->message);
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
    if( n == 0 && !program->runner )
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
        res = taskworker_half_run(h->half, io);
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
    /* The runner, after the halves (what they put on it this turn runs now),
     * for a slice of its own. A half waiting on it can run once its count
     * has dropped: the next turn. */
    if( program->runner )
    {
        if( program->runner_ops->step(program->runner, TaskWorker_NowUs() + slice_us) )
            any = 1;
        for( int i = 0; i < program->hosted_count; i++ )
            if( program->hosted[i].inbox->runner_wait && hosted_runnable(&program->hosted[i]) )
                any = 1;
        taskworker_program_runner_reap(program);
    }
    if( program->retired_count > 0 )
        program_drop_retired(program);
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

/* ---- the task subsystem's row on the platform's worker thread --------------- */

/*
 * THE TASK SUBSYSTEM (platform/platform_worker.h): the worker program, one of
 * the subsystems the platform's worker thread runs. The platform starts it
 * with the thread, gives it a turn of a slice per hosted half, and stops it
 * with the thread; this subsystem never starts, stops or owns the thread.
 * Its blocks are the TaskWorker service's (taskworker_threaded.c), on
 * TORIPLATFORM_WORKER_CHANNEL_TASKS.
 */
static void*
task_subsystem_start(void)
{
    return TaskWorker_ProgramNew();
}

static void
task_subsystem_stop(void* state)
{
    TaskWorker_ProgramFree(state);
}

static void
task_subsystem_message(
    void* state,
    struct TaskWorker_Wire* wire)
{
    TaskWorker_ProgramMessage(state, wire);
}

static int
task_subsystem_turn(
    void* state,
    uint64_t slice_us)
{
    return TaskWorker_ProgramTurn(state, slice_us);
}

static struct TaskWorker_Wire*
task_subsystem_take_reply(void* state)
{
    struct TaskWorker_Wire* const wire = TaskWorker_ProgramTakeReply(state);

    /* Its channel, stamped by the subsystem that made the block, as the IO
     * subsystem stamps its own. */
    if( wire )
        wire->channel = TORIPLATFORM_WORKER_CHANNEL_TASKS;
    return wire;
}

struct ToriPlatform_WorkerSubsystem const TaskWorker_Subsystem = {
    .name = "tasks",
    .channel = TORIPLATFORM_WORKER_CHANNEL_TASKS,
    .start = task_subsystem_start,
    .stop = task_subsystem_stop,
    .message = task_subsystem_message,
    .turn = task_subsystem_turn,
    .take_reply = task_subsystem_take_reply,
};
