/*
 * TaskWorker_Inline: the table of the pairs' inline rows, the runner of a
 * pair's direct task (the client's await runs it as its child, in the
 * client's batch: sliced as the client is), and the game thread's memo. No
 * block, no serialization, no worker half. See taskworker.h.
 */
#include "taskworker/taskworker_internal.h"

#include <assert.h>
#include <string.h>

/* ---- the rows --------------------------------------------------------------- */

#define TASKWORKER_KIND(upper, camel) extern struct TaskWorker_InlineType const TaskWorker_Inline_##camel##_Type;
TASKWORKER_KINDS
#undef TASKWORKER_KIND

/* Every kind's inline row: a pair without one does not link. */
static struct TaskWorker_InlineType const* const k_taskworker_inline_types[TASKWORKER_KIND_COUNT] = {
    NULL,
#define TASKWORKER_KIND(upper, camel) &TaskWorker_Inline_##camel##_Type,
    TASKWORKER_KINDS
#undef TASKWORKER_KIND
};

struct TaskWorker_InlineType const*
TaskWorker_Inline_TypeOf(int kind)
{
    assert(kind > TASKWORKER_KIND_NONE);
    assert(kind < TASKWORKER_KIND_COUNT);
    assert(k_taskworker_inline_types[kind]);
    return k_taskworker_inline_types[kind];
}

/* ---- the client's side -------------------------------------------------------- */

void
TaskWorker_Inline_Open(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    int kind,
    void const* start)
{
    struct TaskWorker_InlineType const* type;

    assert(io);
    assert(io->task);
    assert(io->workers);
    assert(client);
    assert(start);
    assert(client->impl == TASKWORKER_IMPL_NONE);
    type = TaskWorker_Inline_TypeOf(kind);
    /* A pair whose client runs its own direct code never opens one here. */
    assert(type->create);
    memset(client, 0, sizeof(*client));
    client->kind = kind;
    client->impl = TASKWORKER_IMPL_INLINE;
    client->service = io->workers;
    client->task = io->task;
    client->inline_task = type->create(start);
    assert(client->inline_task);
    client->inline_task->service = io->workers;
    io->workers->stats.opens_inline++;
}

void
TaskWorker_Inline_Reopen(
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client,
    void const* start)
{
    int kind;

    assert(client);
    kind = client->kind;
    TaskWorker_ClientClose(client);
    TaskWorker_Inline_Open(io, client, kind, start);
}

struct TaskWorker_InlineTask*
TaskWorker_Inline_Task(struct TaskWorker_Client const* client)
{
    assert(client);
    assert(client->impl == TASKWORKER_IMPL_INLINE);
    assert(client->inline_task);
    return client->inline_task;
}

void
TaskWorker_Inline_Ask(
    struct TaskWorker_Client* client,
    int op)
{
    struct TaskWorker_InlineTask* head = TaskWorker_Inline_Task(client);

    /* ONE ASK OUT, and none after the task ended. */
    assert(!client->out || client->replied);
    assert(!client->ended);
    assert(!head->asked);
    head->asked = 1;
    head->op = op;
    head->answered = 0;
    client->out = 1;
    client->replied = 0;
    client->service->stats.asks_inline++;
}

void
TaskWorker_Inline_Answer(
    struct TaskWorker_InlineTask* head,
    int status)
{
    assert(head);
    /* Once per ask: the task answers only what it was asked. */
    assert(head->asked);
    assert(!head->answered);
    head->asked = 0;
    head->answered = 1;
    head->status = status;
}

int
taskworker_inline_step(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    struct TaskWorker_InlineTask* head = client->inline_task;
    int active_before;
    int res;

    if( client->replied )
        return 1;
    assert(head);
    assert(head->asked || head->answered);
    if( !head->answered )
    {
        active_before = io->active_count;
        res = task_run(&head->task, io);
        /* The direct code computes; the client parks and reads. */
        assert(head->task.park_req.on == TORIRS_PARK_NONE);
        assert(!head->task.wants_render);
        assert(io->active_count == active_before);
        (void)active_before;
        if( res == PT_ENDED || res == PT_EXITED )
        {
            /* A direct task ends with its last ask answered. */
            assert(head->answered && "an inline task ended without answering");
            client->ended = 1;
        }
    }
    if( head->answered )
    {
        client->replied = 1;
        client->reply_op = head->status;
        return 1;
    }
    /* Its slice is spent: so is the client's. */
    if( head->task.spent )
        task->spent = 1;
    return 0;
}

void
taskworker_inline_close(struct TaskWorker_Client* client)
{
    if( client->inline_task )
        task_free(&client->inline_task->task);
    client->inline_task = NULL;
}

/* ---- the memo ------------------------------------------------------------------ */

void*
TaskWorker_Inline_Kept(
    struct TaskWorker_Service* service,
    uint32_t key)
{
    assert(service);
    for( int i = 0; i < service->inline_kept_count; i++ )
        if( service->inline_kept[i].key == key )
            return service->inline_kept[i].value;
    return NULL;
}

void
TaskWorker_Inline_Keep(
    struct TaskWorker_Service* service,
    uint32_t key,
    void* value,
    void (*free_value)(void*))
{
    assert(service);
    assert(value);
    assert(free_value);
    assert(!TaskWorker_Inline_Kept(service, key));
    assert(service->inline_kept_count < TASKWORKER_PROGRAM_KEPT_MAX);
    service->inline_kept[service->inline_kept_count].key = key;
    service->inline_kept[service->inline_kept_count].value = value;
    service->inline_kept[service->inline_kept_count].free_value = free_value;
    service->inline_kept_count++;
}

void
taskworker_inline_memo_free(struct TaskWorker_Service* service)
{
    for( int i = 0; i < service->inline_kept_count; i++ )
        service->inline_kept[i].free_value(service->inline_kept[i].value);
    service->inline_kept_count = 0;
}
