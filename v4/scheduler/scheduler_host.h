#ifndef V4_SCHEDULER_HOST_H
#define V4_SCHEDULER_HOST_H

/* What the scheduler calls of the machine: the clock, and who does its reads. */

#include <stdbool.h>
#include <stdint.h>

struct ToriPlatform_WorkerThread;
struct ToriRS_IODoor;
struct ToriRS_IOItem;

/* ToriRS_IOItem::pending of a read that has to come over the network first. It is offered again to
 * service_io before each GameCore_Step and in every nap, until it is answered. The platform keeps
 * no pointer to it: the Task that asked may go. */
#define IO_NOT_YET (-1)

struct SchedulerHost
{
    void* user;
    /* Do the queued IO requests now. What can be answered at once is in its item on return; the
     * rest is IO_NOT_YET. It calls nothing in the game. */
    void (*service_io)(
        void* user,
        struct ToriRS_IODoor* requests);
    /* Would this one wait for the disk? NULL: it is not known, and each is done at once. */
    bool (*read_waits)(
        void* user,
        struct ToriRS_IOItem const* item);
    uint64_t (*now_us)(void* user); /* never called in a frame-locked run */
    /* The one background thread. NULL: this run has none. */
    struct ToriPlatform_WorkerThread* worker;
};

#endif
