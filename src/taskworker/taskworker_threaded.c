/*
 * TaskWorker_Threaded: the service's thread end (the task subsystem's
 * sender on the platform's worker thread: the thread's loss, posting and
 * taking blocks, admission, the conversations)
 * and the client's side of a conversation with a worker thread. See
 * taskworker.h.
 */
#include "taskworker/taskworker_internal.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the service: the game thread's end ---------------------------------------------- */

struct TaskWorker_Service*
TaskWorker_ServiceNew(struct TaskWorker_StoreConfig const* config)
{
    struct TaskWorker_Service* service;

    assert(config);
    service = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*service));
    assert(service);
    service->config = *config;
    service->config.dir[sizeof(service->config.dir) - 1] = '\0';
    ToriRS_TriggerOwner_Init(&service->thread_owner, TORIRS_OWNER_EXTERNAL, "worker thread");
    ToriRS_TriggerOwner_Init(&service->store_owner, TORIRS_OWNER_EXTERNAL, "store");
    return service;
}

struct TaskWorker_Service*
TaskWorker_ServiceNewTest(struct TaskWorker_StoreConfig const* config)
{
    struct TaskWorker_Service* service = TaskWorker_ServiceNew(config);

    service->test = 1;
    return service;
}

void
TaskWorker_ServiceUseThread(
    struct TaskWorker_Service* service,
    struct ToriPlatform_WorkerThread* thread)
{
    assert(service);
    assert(thread);
    assert(!service->thread);
    service->thread = thread;
}

/* The worker thread this service sends on: the App's, else its own. */
static struct ToriPlatform_WorkerThread*
service_thread(struct TaskWorker_Service* service)
{
    if( !service->thread )
    {
        service->thread = ToriPlatform_WorkerThread_New();
        service->owns_thread = 1;
    }
    return service->thread;
}

void
TaskWorker_ServiceFree(struct TaskWorker_Service* service)
{
    if( !service )
        return;
    for( int i = 0; i < service->conversation_count; i++ )
        assert(!service->conversations[i].client && "a client outlived its worker service");
    service->worker = NULL;
    if( service->owns_thread )
        ToriPlatform_WorkerThread_Free(service->thread);
    TaskWorker_ProgramFree(service->inline_program);
    taskworker_inline_memo_free(service);
    ToriRS_TriggerOwner_End(&service->thread_owner, 0);
    ToriRS_TriggerOwner_End(&service->store_owner, 0);
    ToriMem_Free(ToriMem_Assets(), service->conversations);
    ToriMem_Free(ToriMem_Assets(), service);
}

struct TaskWorker_Stats const*
TaskWorker_ServiceStats(struct TaskWorker_Service const* service)
{
    assert(service);
    return &service->stats;
}

void
TaskWorker_ServicePrintStats(struct TaskWorker_Service const* service)
{
    struct TaskWorker_Stats const* st;

    assert(service);
    st = &service->stats;
    fprintf(stderr,
        "taskworker: opens %d thread %d inline %d serial; asks %d thread %d inline %d serial; replies %d "
        "(dropped %d); threads lost %d (locked %d); restarts %d; refused for room %d; lost %d; workers "
        "started %d%s; blocks %llu\n",
        st->opens_thread, st->opens_inline, st->opens_serial, st->sends_thread, st->asks_inline, st->sends_serial,
        st->replies_thread, st->replies_dropped, st->threads_lost, st->locked_restarts, st->restarts,
        st->refused_room, st->lost, st->workers_started, st->no_worker ? " (none given)" : "",
        (unsigned long long)TaskWorker_Threaded_BlocksMade());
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

int
TaskWorker_ServiceInlineProgramMade(struct TaskWorker_Service const* service)
{
    assert(service);
    return service->inline_program != NULL;
}

void
TaskWorker_ServiceKillWorker(struct TaskWorker_Service* service)
{
    assert(service);
    assert(service->worker);
    ToriPlatform_WorkerThread_Kill(service->thread);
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
    ToriPlatform_WorkerThread_Post(service->thread, TORIPLATFORM_WORKER_CHANNEL_TASKS, wire);
}

static void service_lose_worker(struct TaskWorker_Service* service);

/* Is the worker there and alive? One that died is LOST here and now -- its
 * clients wake LOST -- not at the next pump: a send must never go to it. */
int
taskworker_threaded_worker_alive(struct TaskWorker_Service* service)
{
    if( !service->worker )
        return 0;
    if( ToriPlatform_WorkerThread_State(service->thread) == PLATFORM_WORKER_DEAD )
    {
        service_lose_worker(service);
        return 0;
    }
    return 1;
}

int
taskworker_threaded_admits(
    struct TaskWorker_Service* service,
    size_t peak_bytes,
    int count_refusal)
{
    if( !service->threads_allowed || service->worker_lost )
        return 0;
    if( service->worker && !taskworker_threaded_worker_alive(service) )
        return 0;
    if( !service->budget_asked )
    {
        service->budget = *ToriPlatform_WorkerThread_Budget(service_thread(service));
        service->budget_asked = 1;
        if( service->budget.workers <= 0 )
            service->stats.no_worker = 1;
    }
    if( service->budget.workers <= 0 )
        return 0;
    /* Admission, in total: a conversation that would take the halves the
     * worker already hosts past its heap is not given the thread. Nothing is
     * held for room. */
    if( service->admitted_bytes + service->reserved_bytes + peak_bytes >
        ToriPlatform_WorkerThread_Room(service_thread(service), TORIPLATFORM_WORKER_CHANNEL_TASKS) )
    {
        if( count_refusal )
            service->stats.refused_room++;
        return 0;
    }
    return 1;
}

struct Platform_Worker*
taskworker_threaded_worker(
    struct TaskWorker_Service* service,
    size_t peak_bytes)
{
    if( !taskworker_threaded_admits(service, peak_bytes, 1) )
        return NULL;
    if( !service->worker )
    {
        uint32_t generation = 0;

        /* The thread's start makes the statics ready (TaskWorker_PrepareStatics). */
        service->worker = ToriPlatform_WorkerThread_Worker(service_thread(service), &generation);
        if( !service->worker )
        {
            service->worker_lost = 1;
            return NULL;
        }
        /* A thread started since the program was configured (for this
         * subsystem or another) has a program that has not been: CONFIG
         * first. */
        if( generation != service->thread_generation )
        {
            struct TaskWorker_Wire* config;

            service->thread_generation = generation;
            service->stats.workers_started++;
            config = TaskWorker_Threaded_BlockWire(
                TaskWorker_Threaded_BlockCopy(&service->config, (int)sizeof(service->config)));
            config->what = TASKWORKER_WIRE_CONFIG;
            service_post(service, config);
        }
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

/* The client lets its thread conversation go. The worker is told to close
 * NOW either way. With a message out the record stays until that message's
 * one reply lands (dropped then): the worker's own, if it answered before it
 * read the CLOSE, or the CLOSED answer the CLOSE makes in its place
 * (TaskWorker_ProgramMessage). Its room goes at once: the worker frees the
 * half before it reads anything sent after the CLOSE, so a conversation
 * opened next -- a superseding REBUILD's -- never builds beside it, and is
 * not refused the thread for a world being thrown away (2026-12-03: refused,
 * it built inline on the game thread while the worker finished the dead one,
 * world_builder_build_begin's one-build assert). */
void
taskworker_threaded_let_go(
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
        if( taskworker_threaded_worker_alive(service) )
        {
            struct TaskWorker_Wire* close = TaskWorker_Threaded_BlockWire(TaskWorker_Threaded_BlockNew(0));

            close->what = TASKWORKER_WIRE_CLOSE;
            close->conversation = c->id;
            service_post(service, close);
            c->closing = 1;
            assert(service->admitted_bytes >= c->peak_bytes);
            service->admitted_bytes -= c->peak_bytes;
            c->peak_bytes = 0;
        }
        return;
    }
    if( !client->ended && !client->lost && taskworker_threaded_worker_alive(service) )
    {
        struct TaskWorker_Wire* close = TaskWorker_Threaded_BlockWire(TaskWorker_Threaded_BlockNew(0));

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
    while( (wire = ToriPlatform_WorkerThread_Take(service->thread, TORIPLATFORM_WORKER_CHANNEL_TASKS)) )
        TaskWorker_Threaded_WireFree(wire);
    /* The thread is lost for every subsystem: the platform's
     * (ToriPlatform_WorkerThread_Lost); this service stops using it. */
    service->worker = NULL;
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
    ToriPlatform_WorkerThread_SetHeld(
        service_thread(service), TORIPLATFORM_WORKER_CHANNEL_TASKS, service->admitted_bytes + service->reserved_bytes);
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
    if( ToriPlatform_WorkerThread_State(service->thread) == PLATFORM_WORKER_DEAD )
    {
        service_lose_worker(service);
        return;
    }
    while( (wire = ToriPlatform_WorkerThread_Take(service->thread, TORIPLATFORM_WORKER_CHANNEL_TASKS)) )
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
            if( !c->closing && !(wire->flags & TASKWORKER_REPLY_CLOSED) )
            {
                struct TaskWorker_Wire* close = TaskWorker_Threaded_BlockWire(TaskWorker_Threaded_BlockNew(0));

                close->what = TASKWORKER_WIRE_CLOSE;
                close->conversation = c->id;
                service_post(service, close);
            }
            service_conversation_remove(service, c);
            TaskWorker_Threaded_WireFree(wire);
            continue;
        }
        service->stats.replies_thread++;
        assert(client->out);
        assert(!client->replied);
        client->replied = 1;
        client->reply_op = wire->code;
        client->reply = TaskWorker_Threaded_WireBlock(wire);
        /* Its answer is in: a between-frames pump may step it now
         * (task_runner_read_landed). */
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
}

/* ---- TaskWorker_Threaded: the client's side ---------------------------------------- */

/* A THREADED conversation whose thread is gone ends here: no reply will come
 * (one on its way is dropped), and its await answers LOST. */
static void
threaded_end_lost(struct TaskWorker_Client* client)
{
    assert(client->impl == TASKWORKER_IMPL_THREADED);
    assert(!client->serial_fallback);
    if( client->conversation )
        taskworker_threaded_let_go(client->service, client);
    /* Nothing more will fire it from the thread. */
    ToriRS_Trigger_Retire(&client->wake);
    TaskWorker_Threaded_BlockFree(client->message);
    client->message = NULL;
    TaskWorker_Threaded_BlockFree(client->reply);
    client->reply = NULL;
    client->out = 1;
    client->replied = 1;
    client->reply_op = TASKWORKER_REPLY_LOST;
    client->ended = 1;
    client->thread_lost = 1;
    client->lost = 0;
    client->service->stats.threads_lost++;
}

/* A test conversation goes serialized after its thread is gone:
 * its worker died, or the run became frame-locked. The thread's reply, if it
 * comes, is dropped. */
static void
threaded_restart_serial(struct TaskWorker_Client* client)
{
    assert(client->impl == TASKWORKER_IMPL_THREADED);
    assert(client->serial_fallback);
    if( client->conversation )
        taskworker_threaded_let_go(client->service, client);
    ToriRS_Trigger_Retire(&client->wake);
    client->lost = 0;
    client->restarts++;
    client->service->stats.restarts++;
    taskworker_serial_open(client);
}

/* The thread is gone: the conversation ends LOST, or restarts serialized. */
static void
threaded_thread_gone(struct TaskWorker_Client* client)
{
    if( client->serial_fallback )
        threaded_restart_serial(client);
    else
        threaded_end_lost(client);
}

/* The open's common part: the client zeroed and named. */
static void
threaded_client_init(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    void* start)
{
    memset(client, 0, sizeof(*client));
    client->kind = kind;
    client->service = io->workers;
    client->task = io->task;
    client->start = start;
    ToriRS_Trigger_Init(&client->wake, "worker reply");
}

/* Open on the worker `worker` (just admitted): the OPEN posted. */
static void
threaded_open_on_thread(
    struct TaskWorker_Client* client,
    size_t peak)
{
    struct TaskWorker_Service* service = client->service;
    struct TaskWorker_Wire* open;

    client->impl = TASKWORKER_IMPL_THREADED;
    client->conversation = service_conversation_add(service, client, peak);
    open = TaskWorker_Threaded_BlockWire(
        TaskWorker_Threaded_BlockCopy(client->start, TaskWorker_Threaded_BlockSize(client->start)));
    open->what = TASKWORKER_WIRE_OPEN;
    open->conversation = client->conversation;
    open->code = client->kind;
    service_post(service, open);
    service->stats.opens_thread++;
}

void
TaskWorker_Threaded_Open(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    void* start,
    size_t peak_bytes)
{
    struct TaskWorker_Type const* type;
    size_t peak;

    assert(io);
    assert(io->task);
    assert(client);
    assert(start);
    /* The batch's owner names its service: an open from a batch that has none
     * is a batch nobody wired for workers. */
    assert(io->workers);
    assert(client->impl == TASKWORKER_IMPL_NONE);
    type = TaskWorker_TypeOf(kind);
    peak = peak_bytes ? peak_bytes : type->peak_bytes;
    threaded_client_init(io, client, kind, start);
    if( Task_Detached(io->task) && taskworker_threaded_worker(io->workers, peak) )
    {
        client->serial_fallback = io->workers->test;
        threaded_open_on_thread(client, peak);
        return;
    }
    /* TaskWorker_ClientChoose said THREADED just now, or this is a test
     * service's TEST_SERIAL. */
    assert(io->workers->test && "TaskWorker_Threaded_Open without TaskWorker_ClientChoose saying THREADED");
    client->serial_fallback = 1;
    io->workers->stats.opens_serial++;
    taskworker_serial_open(client);
}

int
TaskWorker_Threaded_Gone(struct TaskWorker_Client* client)
{
    assert(client);
    if( client->impl != TASKWORKER_IMPL_THREADED || client->serial_fallback )
        return 0;
    if( client->thread_lost || client->lost || client->locked )
        return 1;
    return !taskworker_threaded_worker_alive(client->service);
}

int
TaskWorker_Threaded_Readmit(
    struct TaskWorker_Client* client,
    size_t peak_bytes)
{
    struct TaskWorker_Service* service;
    struct TaskWorker_Conversation* c;

    assert(client);
    assert(peak_bytes > 0);
    if( client->impl != TASKWORKER_IMPL_THREADED || !client->conversation )
        return 1;
    service = client->service;
    c = service_conversation(service, client->conversation);
    assert(c);
    assert(service->admitted_bytes >= c->peak_bytes);
    if( service->admitted_bytes - c->peak_bytes + service->reserved_bytes + peak_bytes >
        ToriPlatform_WorkerThread_Room(service_thread(service), TORIPLATFORM_WORKER_CHANNEL_TASKS) )
    {
        service->stats.refused_room++;
        return 0;
    }
    service->admitted_bytes = service->admitted_bytes - c->peak_bytes + peak_bytes;
    c->peak_bytes = peak_bytes;
    return 1;
}

void const*
TaskWorker_Threaded_Start(
    struct TaskWorker_Client const* client,
    int* size)
{
    assert(client);
    assert(size);
    assert(client->impl == TASKWORKER_IMPL_THREADED || client->impl == TASKWORKER_IMPL_TEST_SERIAL);
    assert(client->start);
    *size = TaskWorker_Threaded_BlockSize(client->start);
    return client->start;
}

void
TaskWorker_Threaded_Send(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int op,
    void* message)
{
    int logs;

    assert(io);
    assert(client);
    assert(client->impl == TASKWORKER_IMPL_THREADED || client->impl == TASKWORKER_IMPL_TEST_SERIAL);
    /* ONE MESSAGE OUT: a client awaits each reply before it sends again. */
    assert(!client->out || client->replied);
    /* The worker half ended: the conversation is over. */
    assert(!client->ended);
    /* The placement is the open's, for the conversation's life: an attached
     * client is never on a thread. */
    assert(client->impl != TASKWORKER_IMPL_THREADED || Task_Detached(io->task));
    (void)io;
    /* A thread conversation whose worker died since the last reply (after a
     * MISSING, say), or whose run has locked, has no thread to send to. */
    if( client->impl == TASKWORKER_IMPL_THREADED &&
        (client->locked || !taskworker_threaded_worker_alive(client->service) || client->lost ||
            !client->conversation) )
    {
        if( !client->serial_fallback )
        {
            TaskWorker_Threaded_BlockFree(message);
            threaded_end_lost(client);
            return;
        }
        threaded_restart_serial(client);
    }
    TaskWorker_Threaded_BlockFree(client->reply);
    /* Only a conversation that may restart serialized keeps its messages. */
    logs = client->serial_fallback && TaskWorker_TypeOf(client->kind)->conversation == TASKWORKER_STATEFUL;
    if( client->out && logs )
    {
        /* Did the serialized half now holding the conversation answer it?
         * Then it has seen every logged message; a fresh one (a restart) has
         * not. */
        int seen = client->impl == TASKWORKER_IMPL_TEST_SERIAL && client->half_answered;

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
        TaskWorker_Threaded_BlockFree(client->message);
    client->reply = NULL;
    client->replied = 0;
    client->out = 1;
    client->op = op;
    /* An empty message is still a block, so every placement reads one. */
    client->message = message ? message : TaskWorker_Threaded_BlockNew(0);
    if( logs )
    {
        client->log_bytes += TaskWorker_Threaded_BlockSize(client->message);
        assert(client->log_bytes <= TASKWORKER_REPLAY_BYTES_MAX &&
               "a stateful conversation's messages outgrew what a restart can replay");
    }
    if( client->impl == TASKWORKER_IMPL_THREADED )
    {
        struct TaskWorker_Wire* send;

        /* The client keeps its copy until the reply lands. */
        send = TaskWorker_Threaded_BlockWire(
            TaskWorker_Threaded_BlockCopy(client->message, TaskWorker_Threaded_BlockSize(client->message)));
        send->what = TASKWORKER_WIRE_SEND;
        send->conversation = client->conversation;
        send->code = op;
        service_post(client->service, send);
        ToriRS_Trigger_Prime(&client->wake, &client->service->thread_owner);
        client->service->stats.sends_thread++;
        return;
    }
    client->service->stats.sends_serial++;
    /* STATELESS: this message gets a half of its own. The serialized step
     * hands it over (taskworker_serial_step). */
    if( TaskWorker_TypeOf(client->kind)->conversation == TASKWORKER_STATELESS && client->half_answered )
        taskworker_serial_fresh_half(client);
}

void
taskworker_client_park(
    struct ToriRS_Task* task,
    struct TaskWorker_Client* client,
    struct ToriRS_TriggerOwner* owner)
{
    if( !ToriRS_Trigger_Primed(&client->wake) )
        ToriRS_Trigger_Prime(&client->wake, owner);
    ToriRS_TaskAskTrigger(task, TORIRS_TASK_WAIT_WORKER, &client->wake);
}

int
taskworker_threaded_step(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    if( client->replied )
        return 1;
    if( client->impl == TASKWORKER_IMPL_THREADED )
    {
        assert(Task_Detached(task));
        if( !client->lost && !client->locked )
        {
            taskworker_client_park(task, client, &client->service->thread_owner);
            return 0;
        }
        /* Its worker died, or the run locked. */
        threaded_thread_gone(client);
        if( client->replied )
            return 1;
    }
    return taskworker_serial_step(task, io, client);
}

void
TaskWorker_ClientGoInline(struct TaskWorker_Client* client)
{
    assert(client);
    if( client->impl != TASKWORKER_IMPL_THREADED || client->locked )
        return;
    client->locked = 1;
    client->service->stats.locked_restarts++;
    /* Parked on the thread's reply: wake it to end (or restart). */
    if( ToriRS_Trigger_Primed(&client->wake) )
        ToriRS_Trigger_Fire(&client->wake);
}

void
taskworker_threaded_close(struct TaskWorker_Client* client)
{
    if( client->impl == TASKWORKER_IMPL_THREADED && client->conversation )
        taskworker_threaded_let_go(client->service, client);
    if( client->half )
        taskworker_half_free(client->half, client->inbox);
    ToriRS_Trigger_Retire(&client->wake);
    TaskWorker_Threaded_BlockFree(client->start);
    TaskWorker_Threaded_BlockFree(client->message);
    TaskWorker_Threaded_BlockFree(client->reply);
    for( int i = 0; i < client->log_count; i++ )
        TaskWorker_Threaded_BlockFree(client->log_messages[i]);
}
