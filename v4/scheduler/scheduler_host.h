#ifndef V4_SCHEDULER_HOST_H
#define V4_SCHEDULER_HOST_H

/* What the scheduler has of the machine: the clock, and the door to the background thread. For IO
 * it calls nobody (scheduler/io_queue.h). */

#include <stdint.h>

struct ToriPlatform_WorkerThread;

struct SchedulerHost
{
    void* user;
    uint64_t (*now_us)(void* user); /* never called in a frame-locked run */
    /* The one background thread. NULL: this run has none. */
    struct ToriPlatform_WorkerThread* worker;
};

#endif
