#ifndef TASK_WIRE_H
#define TASK_WIRE_H

/*
 * WIRE: a block that crosses to the platform's worker thread and back, on
 * whatever channel (platform/platform_worker_thread.h): a header and, behind
 * it, its payload, one allocation. It is moved, never shared: whoever holds it
 * frees it. A native thread is handed the pointer; a browser's worker has a
 * memory of its own, so its scripts copy the block whole and make it again
 * with TaskWire_NewUninit. Plain integers: both sides are one build.
 *
 * Uses: mem.
 */

#include <stdint.h>

struct TaskWire
{
    /* The channel's own words. */
    int32_t what;
    int32_t code;
    /* The payload's bytes. */
    int32_t size;
    /* enum ToriPlatform_WorkerChannel. The payload is 8-aligned. */
    int32_t channel;
};

/* With `payload_size` bytes behind it, all zero. */
struct TaskWire*
TaskWire_New(int payload_size);

/* With a copy of `bytes` behind it. */
struct TaskWire*
TaskWire_NewCopy(
    void const* bytes,
    int size);

/* `total_size` bytes, the header among them, of which only the header is set:
 * a script writes the rest. */
struct TaskWire*
TaskWire_NewUninit(int total_size);

/* Accepts NULL. */
void
TaskWire_Free(struct TaskWire* wire);

static inline void*
TaskWire_Payload(struct TaskWire* wire)
{
    return wire + 1;
}

/* The bytes of all of it. */
static inline int
TaskWire_TotalSize(struct TaskWire const* wire)
{
    return (int)sizeof(*wire) + wire->size;
}

#endif
