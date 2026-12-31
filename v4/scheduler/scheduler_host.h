#ifndef V4_SCHEDULER_HOST_H
#define V4_SCHEDULER_HOST_H

/* What the scheduler has of the machine: the clock. For IO it calls nobody (scheduler/io_queue.h).
 */

#include <stdint.h>

struct SchedulerHost
{
    void* user;
    uint64_t (*now_us)(void* user); /* never called in a frame-locked run */
};

#endif
