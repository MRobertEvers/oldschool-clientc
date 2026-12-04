/*
 * The client's front, whichever implementation it talks to: the one choice
 * (TaskWorker_ClientChoose), the await, the reply's op, the close. See
 * taskworker.h.
 */
#include "taskworker/taskworker_internal.h"

#include <assert.h>
#include <string.h>

int
TaskWorker_ClientChoose(
    struct ToriRS_IOBatch* io,
    int kind,
    size_t peak_bytes)
{
    struct TaskWorker_Type const* type;

    assert(io);
    assert(io->task);
    /* The batch's owner names its service: a client on a batch that has none
     * is on a batch nobody wired for workers. */
    assert(io->workers);
    type = TaskWorker_TypeOf(kind);
    /* THREADED: a detached client, and the service's rule (taskworker.h);
     * the worker is started here, so the open that follows has it. */
    if( Task_Detached(io->task) &&
        taskworker_threaded_worker(io->workers, peak_bytes ? peak_bytes : type->peak_bytes) )
        return TASKWORKER_IMPL_THREADED;
    return io->workers->test ? TASKWORKER_IMPL_TEST_SERIAL : TASKWORKER_IMPL_INLINE;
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
    return taskworker_threaded_admits(io->workers, peak_bytes ? peak_bytes : type->peak_bytes, 0);
}

int
TaskWorker_ClientWouldThreadDetached(
    struct TaskWorker_Service* service,
    int kind,
    size_t peak_bytes)
{
    struct TaskWorker_Type const* type;

    assert(service);
    type = TaskWorker_TypeOf(kind);
    return taskworker_threaded_admits(service, peak_bytes ? peak_bytes : type->peak_bytes, 0);
}

size_t
TaskWorker_ClientReserve(
    struct TaskWorker_Service* service,
    int kind)
{
    size_t peak_bytes;

    assert(service);
    peak_bytes = TaskWorker_TypeOf(kind)->peak_bytes;
    assert(peak_bytes > 0);
    if( !taskworker_threaded_admits(service, peak_bytes, 0) )
        return 0;
    service->reserved_bytes += peak_bytes;
    return peak_bytes;
}

void
TaskWorker_ClientReserveRelease(
    struct TaskWorker_Service* service,
    size_t reserved_bytes)
{
    assert(service);
    if( reserved_bytes == 0 )
        return;
    assert(service->reserved_bytes >= reserved_bytes);
    service->reserved_bytes -= reserved_bytes;
}

int
TaskWorker_ClientChooseReserved(
    struct ToriRS_IOBatch* io,
    int kind,
    size_t* reserved_bytes)
{
    assert(io);
    assert(io->workers);
    assert(reserved_bytes);
    TaskWorker_ClientReserveRelease(io->workers, *reserved_bytes);
    *reserved_bytes = 0;
    return TaskWorker_ClientChoose(io, kind, 0);
}

int
TaskWorker_ClientImpl(struct TaskWorker_Client const* client)
{
    assert(client);
    return client->impl;
}

int
TaskWorker_ClientThreadLost(struct TaskWorker_Client const* client)
{
    assert(client);
    return client->replied && client->reply_op == TASKWORKER_REPLY_LOST;
}

int
TaskWorker_ClientOpened(struct TaskWorker_Client const* client)
{
    assert(client);
    return client->impl != TASKWORKER_IMPL_NONE;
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
    if( client->impl == TASKWORKER_IMPL_INLINE )
        return taskworker_inline_step(task, io, client);
    return taskworker_threaded_step(task, io, client);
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
    assert(client->impl != TASKWORKER_IMPL_INLINE);
    *op = client->reply_op;
    reply = client->reply;
    client->reply = NULL;
    *size = reply ? TaskWorker_Threaded_BlockSize(reply) : 0;
    return reply;
}

void
TaskWorker_ClientClose(struct TaskWorker_Client* client)
{
    /* null-sentinel: a teardown, like free(NULL) */
    if( !client || client->impl == TASKWORKER_IMPL_NONE )
        return;
    if( client->impl == TASKWORKER_IMPL_INLINE )
        taskworker_inline_close(client);
    else
        taskworker_threaded_close(client);
    memset(client, 0, sizeof(*client));
}
