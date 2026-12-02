/*
 * TaskWorker_Threaded: the service's thread end (the worker's start, idle
 * stop and loss; posting and taking blocks; admission; the conversations)
 * and the client's side of a conversation with a worker thread. See
 * taskworker.h.
 */
#include "taskworker/taskworker_internal.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* ---- the service: the game thread's end ---------------------------------------------- */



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
    Platform_Worker_Post(service->worker, wire, taskworker_wire_total(wire));
}

static void service_lose_worker(struct TaskWorker_Service* service);

/* Is the worker there and alive? One that died is LOST here and now -- its
 * clients wake LOST -- not at the next pump: a send must never go to it. */
int
taskworker_threaded_worker_alive(struct TaskWorker_Service* service)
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

/* A worker to open on, starting one if there is none: NULL when the platform
 * has none to give. */
/* Would a conversation of `peak_bytes` get a thread now? Starts nothing. */
static int
service_admits(
    struct TaskWorker_Service* service,
    size_t peak_bytes)
{
    if( !service->threads_allowed || service->worker_lost )
        return 0;
    if( service->worker && !taskworker_threaded_worker_alive(service) )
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
    if( service->admitted_bytes + peak_bytes > service->budget.heap_bytes )
        return 0;
    return 1;
}

static struct Platform_Worker*
service_worker(
    struct TaskWorker_Service* service,
    size_t peak_bytes)
{
    if( !service_admits(service, peak_bytes) )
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
        config = TaskWorker_Threaded_BlockWire(TaskWorker_Threaded_BlockCopy(&service->config, (int)sizeof(service->config)));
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
                struct TaskWorker_Wire* close = TaskWorker_Threaded_BlockWire(TaskWorker_Threaded_BlockNew(0));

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
        client->reply = TaskWorker_Threaded_WireBlock(wire);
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

/* A thread conversation goes inline, the only two ways one can: its worker
 * died, or the run became frame-locked. The thread's reply, if it comes, is
 * dropped. */
static void
client_restart_inline(struct TaskWorker_Client* client)
{
    assert(client->placement == TASKWORKER_PLACE_THREAD);
    if( client->conversation )
        taskworker_threaded_let_go(client->service, client);
    /* Nothing more will fire it from the thread. */
    ToriRS_Trigger_Retire(&client->wake);
    client->lost = 0;
    client->restarts++;
    client->service->stats.restarts++;
    taskworker_serial_open(client);
}

int
TaskWorker_ClientWouldThread(
    struct ToriRS_IOBatch* io,
    int kind,
    size_t peak_bytes)
{
    struct TaskWorker_Type const* type;

    assert(io);
    assert(io->task);
    type = TaskWorker_TypeOf(kind);
    if( !io->workers || !Task_Detached(io->task) )
        return 0;
    return service_admits(io->workers, peak_bytes ? peak_bytes : type->peak_bytes);
}

void
TaskWorker_ClientOpen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    void* start)
{
    TaskWorker_ClientOpenPeak(io, client, kind, start, 0);
}

void
TaskWorker_ClientOpenPeak(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    void* start,
    size_t peak_bytes)
{
    struct TaskWorker_Service* service;
    struct TaskWorker_Type const* type;
    size_t peak;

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
    peak = peak_bytes ? peak_bytes : type->peak_bytes;
    memset(client, 0, sizeof(*client));
    client->kind = kind;
    client->service = service;
    client->task = io->task;
    client->start = start;
    ToriRS_Trigger_Init(&client->wake, "worker reply");

    /* THE PLACEMENT: a thread only for a detached client, and only when the
     * platform has one to give. */
    if( Task_Detached(io->task) && service_worker(service, peak) )
    {
        struct TaskWorker_Wire* open;

        client->placement = TASKWORKER_PLACE_THREAD;
        client->conversation = service_conversation_add(service, client, peak);
        open = TaskWorker_Threaded_BlockWire(TaskWorker_Threaded_BlockCopy(start, TaskWorker_Threaded_BlockSize(start)));
        open->what = TASKWORKER_WIRE_OPEN;
        open->conversation = client->conversation;
        open->code = kind;
        service_post(service, open);
        service->stats.opens_thread++;
        return;
    }
    service->stats.opens_inline++;
    taskworker_serial_open(client);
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
        (client->locked || !taskworker_threaded_worker_alive(client->service) || client->lost || !client->conversation) )
        client_restart_inline(client);
    TaskWorker_Threaded_BlockFree(client->reply);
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
        TaskWorker_Threaded_BlockFree(client->message);
    client->reply = NULL;
    client->replied = 0;
    client->out = 1;
    client->op = op;
    /* An empty message is still a block, so every placement reads one. */
    client->message = message ? message : TaskWorker_Threaded_BlockNew(0);
    if( TaskWorker_TypeOf(client->kind)->conversation == TASKWORKER_STATEFUL )
    {
        client->log_bytes += TaskWorker_Threaded_BlockSize(client->message);
        assert(client->log_bytes <= TASKWORKER_REPLAY_BYTES_MAX &&
               "a stateful conversation's messages outgrew what a restart can replay");
    }
    if( client->placement == TASKWORKER_PLACE_THREAD )
    {
        struct TaskWorker_Wire* send;

        /* The client keeps its copy: a restart sends it again. */
        send = TaskWorker_Threaded_BlockWire(TaskWorker_Threaded_BlockCopy(client->message, TaskWorker_Threaded_BlockSize(client->message)));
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
        taskworker_serial_fresh_half(client);
}

/* Park `task` on the client's wake, primed by `owner` if it is not. */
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
            client_restart_inline(client);
        else
        {
            taskworker_client_park(task, client, &client->service->thread_owner);
            return 0;
        }
    }
    return taskworker_serial_step(task, io, client);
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
    *size = TaskWorker_Threaded_BlockSize(client->reply);
    return *size > 0 ? client->reply : NULL;
}

void
TaskWorker_ClientClose(struct TaskWorker_Client* client)
{
    if( !client || client->placement == TASKWORKER_PLACE_NONE )
        return;
    if( client->placement == TASKWORKER_PLACE_THREAD && client->conversation )
        taskworker_threaded_let_go(client->service, client);
    if( client->half )
        taskworker_half_free(client->half, client->inbox);
    ToriRS_Trigger_Retire(&client->wake);
    TaskWorker_Threaded_BlockFree(client->start);
    TaskWorker_Threaded_BlockFree(client->message);
    TaskWorker_Threaded_BlockFree(client->reply);
    for( int i = 0; i < client->log_count; i++ )
        TaskWorker_Threaded_BlockFree(client->log_messages[i]);
    memset(client, 0, sizeof(*client));
}
