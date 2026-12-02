/*
 * The serialized TEST placement (TASKWORKER_IMPL_TEST_SERIAL), reachable only
 * through a test service (TaskWorker_ServiceNewTest) and the world rebuild's
 * interim open: a worker half run on the game thread as its client's awaited
 * child, every message and reply a block, its store reads
 * through the game thread's own read-only store (the service's program). See
 * taskworker.h.
 */
#include "taskworker/taskworker_internal.h"

#include <assert.h>
#include <string.h>

/* A fresh serialized half from the kept start (the old one, if any, freed). */
void
taskworker_serial_fresh_half(struct TaskWorker_Client* client)
{
    struct TaskWorker_Program* program = TaskWorker_ServiceInlineProgram(client->service);

    if( client->half )
        taskworker_half_free(client->half, client->inbox);
    client->half = taskworker_half_new(
        program, client->kind, client->start, TaskWorker_Threaded_BlockSize(client->start), &client->inbox);
    client->feeding_replay = 0;
    client->half_answered = 0;
}

/* Serialized from here (a test service's placement, or a test or interim
 * conversation's restart), in a fresh half that is replayed every logged
 * message (STATEFUL; a STATELESS conversation logs none) before the message
 * out. The serialized step feeds them (taskworker_serial_step). */
void
taskworker_serial_open(struct TaskWorker_Client* client)
{
    client->impl = TASKWORKER_IMPL_TEST_SERIAL;
    taskworker_serial_fresh_half(client);
    client->replay_at = 0;
}

/* The serialized half has replied: take it, and end the half if it ended. */
static void
serial_take(
    struct TaskWorker_Client* client,
    int ended)
{
    client->reply = taskworker_inbox_take_reply(client->inbox, &client->reply_op);
    client->replied = 1;
    client->half_answered = 1;
    if( ended )
    {
        taskworker_half_free(client->half, client->inbox);
        client->half = NULL;
        client->inbox = NULL;
        client->ended = 1;
    }
}

/* Run the serialized half in `io`, feeding it what it should answer: the logged
 * messages a restart replays, then the message out. 1: the message out is
 * answered. 0: the client yields (parked on a store read, or its slice). */
int
taskworker_serial_step(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io,
    struct TaskWorker_Client* client)
{
    for( ;; )
    {
        struct TaskWorker_Inbox* in = client->inbox;
        int res;

        assert(client->half);
        if( in->runner_wait && *in->runner_wait > 0 )
        {
            /* The half awaits its tasks on the program's runner: stepped
             * here, in the client's slice (to the end, on a pass with
             * none). Still out (the slice, or a read the browser has not
             * answered): the client goes on at its next slice. */
            struct TaskWorker_Program* program = in->program;

            assert(program->runner);
            (void)program->runner_ops->step(
                program->runner, io->slice.sliced ? io->slice.deadline_us : 0);
            if( *in->runner_wait > 0 )
            {
                task->spent = 1;
                return 0;
            }
        }
        if( in->reads_pending > 0 )
        {
            in->read_wake = &client->wake;
            taskworker_client_park(task, client, &client->service->store_owner);
            return 0;
        }
        if( !in->has_message )
        {
            if( client->replay_at < client->log_count )
            {
                taskworker_inbox_deliver(in, client->log_ops[client->replay_at], client->log_messages[client->replay_at]);
                client->feeding_replay = 1;
            }
            else
            {
                taskworker_inbox_deliver(in, client->op, client->message);
                client->feeding_replay = 0;
            }
        }
        res = taskworker_half_run(client->half, io);
        if( in->replied && client->feeding_replay )
        {
            int op;
            void* reply = taskworker_inbox_take_reply(in, &op);

            /* The stateful rule (taskworker.h): a replayed message gets the
             * answer it got the first time, and the half lives on. */
            assert(op == client->log_reply_ops[client->replay_at] &&
                   "a replayed message got a different answer: a stateful half's state must follow from its start and "
                   "its messages");
            assert(!taskworker_half_ended(res) && "a stateful half ended while its conversation was replayed");
            (void)op;
            TaskWorker_Threaded_BlockFree(reply);
            client->replay_at++;
            client->feeding_replay = 0;
            continue;
        }
        if( in->replied )
        {
            serial_take(client, taskworker_half_ended(res));
            return 1;
        }
        /* A half ends with its last message answered. */
        assert(!taskworker_half_ended(res) && "a worker half ended without replying");
        if( in->reads_pending > 0 )
            continue;
        if( client->half->spent )
            task->spent = 1;
        return 0;
    }
}
