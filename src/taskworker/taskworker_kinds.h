#ifndef TASKWORKER_KINDS_H
#define TASKWORKER_KINDS_H

/*
 * Every Task_X / TaskWorker_X pair, one line each: what adding a pair touches
 * outside its own files.
 *
 *   TASKWORKER_KIND(UPPER, Camel)
 *
 * names `TASKWORKER_KIND_UPPER` (enum TaskWorker_Kind) and the pair's row,
 * `TaskWorker_Threaded_Camel_Type` (struct TaskWorker_Type).
 * A test build may append rows of its own with -DTASKWORKER_TEST_KINDS=...
 * The client has none: what ran as one is a sealed task (coop/coop_sealed.h).
 */
#define TASKWORKER_KINDS_REAL

#if defined(TASKWORKER_TEST_KINDS)
#define TASKWORKER_KINDS TASKWORKER_KINDS_REAL TASKWORKER_TEST_KINDS
#else
#define TASKWORKER_KINDS TASKWORKER_KINDS_REAL
#endif

#endif
