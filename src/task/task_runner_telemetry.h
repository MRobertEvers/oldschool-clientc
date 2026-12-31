#ifndef SRC_TASK_RUNNER_TELEMETRY_H
#define SRC_TASK_RUNNER_TELEMETRY_H

#include "task/asyncio.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

/*
 * What the runner can say about how a queue is being driven: telemetry's
 * task_runner source (src/telemetry/telemetry.h, docs/TELEMETRY.md).
 *
 * Counted, never sampled, so the numbers answer a question exactly: how many
 * passes ran nothing because every answer was still on the wire (the frame
 * had to end), how many reads each KIND of task issued and how many of those
 * were issued one after another by a task that had just been resumed on the
 * previous one landing. That last number is the serialized-request count --
 * a CS2 script resolving sprites one per yield, a map load asking for a
 * reference table then a square then a loc -- and it is what says whether
 * the platform is slow or the client is asking one thing at a time.
 *
 * Read by boot_telemetry.c (the report and the JSON the browser page pulls)
 * and by nothing else; it changes no decision. The two counts that DO decide
 * something -- a queue's passes and the tasks it ran, which the frame's pumps
 * read to tell whether a pump moved anything -- are TaskRunner::passes and
 * ::tasks_run, kept by the runner whatever telemetry says.
 *
 * With the source off every call below is one load and a branch. On, a task's
 * row is found ONCE per task and runner -- a hash and a name compare on its
 * first step there, cached in the task (ToriRS_Task::telem_rows/_row) -- and
 * every later step is a counter.
 */
#define TASK_RUNNER_TELEMETRY_TASKS 48

struct TaskRunnerTaskTelemetry
{
    char name[32];
    /** TaskRunnerTelemetry_NameHash of `name`: the row lookup compares this
     *  first, and a name only where it matches. */
    uint32_t name_hash;
    long runs;
    long reads;
    /** Reads issued by a task resumed on its previous read landing. */
    long chained_reads;
    int max_chain;
};

struct TaskRunnerTelemetry
{
    long reads_issued;
    /** Process calls that were handed at least one item. */
    long batches;
    int max_batch;
    /** Passes that stepped nothing while reads were still out. */
    long passes_waiting;
    /** Passes driven by the platform's landed hook rather than the frame. */
    long pump_passes;
    /** Set by the host around a pump-driven step; see App_PumpAsync. */
    int in_pump;
    struct TaskRunnerTaskTelemetry by_task[TASK_RUNNER_TELEMETRY_TASKS];
    int by_task_count;
    int by_task_overflow;
};

/* FNV-1a over a row name as the row stores it: at most 31 bytes, the
 * strncpy below's cut, so a task name too long for the row hashes as the row
 * that holds it does. */
static inline uint32_t
TaskRunnerTelemetry_NameHash(char const* name)
{
    uint32_t hash = 2166136261u;
    assert(name);
    for( int i = 0; i < 31 && name[i]; i++ )
        hash = (hash ^ (uint8_t)name[i]) * 16777619u;
    return hash;
}

/* The row for a task's NAME, made on first sight; NULL once the table is
 * full, which is counted rather than asserted because a name is not a bug.
 * Resolved once per task on this runner and cached in the task. */
static inline struct TaskRunnerTaskTelemetry*
task_runner_telemetry_resolve(
    struct TaskRunnerTelemetry* telemetry,
    struct ToriRS_Task* task)
{
    struct TaskRunnerTaskTelemetry* row;
    uint32_t hash;

    hash = TaskRunnerTelemetry_NameHash(task->name);
    task->telem_rows = telemetry;
    for( int i = 0; i < telemetry->by_task_count; i++ )
    {
        if( telemetry->by_task[i].name_hash == hash && strcmp(telemetry->by_task[i].name, task->name) == 0 )
        {
            task->telem_row = i + 1;
            return &telemetry->by_task[i];
        }
    }
    if( telemetry->by_task_count == TASK_RUNNER_TELEMETRY_TASKS )
    {
        telemetry->by_task_overflow++;
        task->telem_row = -1;
        return NULL;
    }
    row = &telemetry->by_task[telemetry->by_task_count++];
    memset(row, 0, sizeof(*row));
    strncpy(row->name, task->name, sizeof(row->name) - 1);
    row->name_hash = TaskRunnerTelemetry_NameHash(row->name);
    task->telem_row = telemetry->by_task_count;
    return row;
}

/* A task is about to run: its row's run counted. Returns the row (NULL: the
 * source is off, or the table was full when the task was first seen). Taken
 * BEFORE the run: a task that ends is freed, and its name with it. */
static inline struct TaskRunnerTaskTelemetry*
TaskRunnerTelemetry_Run(
    struct TaskRunnerTelemetry* telemetry,
    struct ToriRS_Task* task)
{
    struct TaskRunnerTaskTelemetry* row;

    assert(telemetry);
    assert(task);
    if( !TORI_TELEM_ON(TASK_RUNNER) )
        return NULL;
    ToriTelemetry_Hook(TORI_TELEM_SRC_TASK_RUNNER);
    if( task->telem_rows == telemetry && task->telem_row != 0 )
        row = task->telem_row > 0 ? &telemetry->by_task[task->telem_row - 1] : NULL;
    else
        row = task_runner_telemetry_resolve(telemetry, task);
    if( row )
        row->runs++;
    return row;
}

static inline void
TaskRunnerTelemetry_Pass(struct TaskRunnerTelemetry* telemetry)
{
    assert(telemetry);
    if( !TORI_TELEM_ON(TASK_RUNNER) )
        return;
    ToriTelemetry_Hook(TORI_TELEM_SRC_TASK_RUNNER);
    if( telemetry->in_pump )
        telemetry->pump_passes++;
}

/** A task yielded and is still queued: did it queue a read? Counted per task
 *  name, and as a chain when the task was resumed on its previous read
 *  landing and immediately asked for the next. `row` is what Run returned. */
static inline void
TaskRunnerTelemetry_Yielded(
    struct TaskRunnerTaskTelemetry* row,
    struct ToriRS_Task* task)
{
    assert(task);
    if( !TORI_TELEM_ON(TASK_RUNNER) )
        return;
    if( !task->parked || task->park.kind != TORIRS_TASK_WAIT_READ )
    {
        task->read_chain = 0;
        return;
    }
    task->read_chain++;
    assert(row);
    row->reads++;
    if( task->read_chain >= 2 )
        row->chained_reads++;
    if( task->read_chain > row->max_chain )
        row->max_chain = task->read_chain;
}

/** The pass is over: `batch` reads go to the platform together, and the pass
 *  either advanced something or sat waiting on the wire. */
static inline void
TaskRunnerTelemetry_PassEnd(
    struct TaskRunnerTelemetry* telemetry,
    int batch,
    int ran,
    int waiting)
{
    assert(telemetry);
    if( !TORI_TELEM_ON(TASK_RUNNER) )
        return;
    if( batch > 0 )
    {
        telemetry->batches++;
        telemetry->reads_issued += batch;
        if( batch > telemetry->max_batch )
            telemetry->max_batch = batch;
    }
    if( !ran && waiting )
        telemetry->passes_waiting++;
}

#endif
