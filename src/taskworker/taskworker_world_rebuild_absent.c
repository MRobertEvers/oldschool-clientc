/*
 * The world rebuild's type row for a program that does not link the world
 * builder: the contract's own test and the browser's worker module until it
 * hosts the pair. Every kind keeps its number in every build (the game thread
 * and a worker module must agree on them); this row only says the half is not
 * here. Its peak is more than any worker's heap, so admission never sends it
 * a thread, and a half made here asserts.
 */
#include "taskworker/taskworker.h"

#include <assert.h>
#include <stdint.h>

static struct ToriRS_Task*
TaskWorker_WorldRebuildAbsent_Create(
    void const* start,
    int start_size,
    struct TaskWorker_Inbox** inbox_out)
{
    (void)start;
    (void)start_size;
    (void)inbox_out;
    assert(0 && "the world rebuild's worker half is not linked into this program");
    return NULL;
}

struct TaskWorker_Type const TaskWorker_Threaded_WorldRebuild_Type = {
    .name = "TaskWorker_WorldRebuild (not linked)",
    .conversation = TASKWORKER_STATEFUL,
    .peak_bytes = SIZE_MAX,
    .create = TaskWorker_WorldRebuildAbsent_Create,
    .prepare = NULL,
};

struct TaskWorker_InlineType const TaskWorker_Inline_WorldRebuild_Type = {
    .name = "TaskWorker_Inline_WorldRebuild (not linked)",
    .create = NULL,
};
