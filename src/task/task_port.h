#ifndef TASK_PORT_H
#define TASK_PORT_H

/*
 * PORT: the messages between the runtime's modules, and a list of them. A
 * module never calls another across an owner boundary: it leaves a message in
 * its own port, and whoever wires the modules together carries it on.
 *
 * Uses: parcel, mem.
 */

#include "task/task_parcel.h"

#include <stdint.h>

/* A key that is not the cache's: something an owner put on its shelf
 * (TaskStore_Shelve). */
#define TASK_KEY_SHELF ((uint64_t)1 << 63)

enum TaskMsgType
{
    /* To a loop: start a task (`kind`, `parcel` its input, `urgent`). */
    TASK_MSG_RUN = 1,
    /* To a loop: somebody waits for this task now. Control only: it changes
     * the order of work, never what is done. */
    TASK_MSG_URGENT,
    /* To a loop: stop this task; nothing of it is wanted. */
    TASK_MSG_CANCEL,
    /* To a loop: the bytes of `key`, or `status` saying why there are none. */
    TASK_MSG_ANSWER,
    /* To a loop: the cache changed; the bytes it has are the old ones. With a
     * `key`: that one alone, which its owner took off the shelf. */
    TASK_MSG_FORGET,
    /* To a loop: the records its task needs are in its library (`parcel`: what
     * the library says of them besides). */
    TASK_MSG_HAVE,
    /* From a loop: the keys it lacks (`parcel`: `arg` uint64_t), and whether
     * somebody waits for them now (`urgent`). One it has asked for already is
     * named again when it becomes urgent. */
    TASK_MSG_ASK,
    /* From a loop, to its library: the records a task needs (`parcel`). And: it
     * has ended, and uses none that it was given. */
    TASK_MSG_NEED,
    TASK_MSG_LET_GO,
    /* From a loop: part `part` of a task's result. `last`: there is no more,
     * and `status` is how the task ended. */
    TASK_MSG_PART,
};

/* How a task, or a read, ended. */
enum TaskStatus
{
    TASK_OK = 0,
    /* A read: there is nothing under that key. */
    TASK_ABSENT,
    TASK_FAILED,
    /* It is in the cache and not here, and nothing fetches it: a worker reads
     * what the client has stored, and the client goes for the rest. */
    TASK_NOT_RESIDENT,
};

struct TaskMsg
{
    int32_t type;
    /* Whose task: its number and the number that owner gave it. */
    int32_t owner;
    int32_t id;
    /* Which start of it: a task run again after its worker was lost is the
     * same task, another run. */
    int32_t run;
    /* The loop it is for (0: this thread's). */
    int32_t loop;
    int32_t kind;
    int32_t part;
    int32_t last;
    int32_t status;
    int32_t arg;
    int32_t urgent;
    int32_t reserved;
    uint64_t key;
    struct TaskParcel* parcel;
};

struct TaskPort
{
    struct TaskMsg* items;
    int first;
    int count;
    int capacity;
};

/* Takes the message's parcel. */
void
TaskPort_Put(
    struct TaskPort* port,
    struct TaskMsg msg);

/* 1: `*msg` is the oldest, and its parcel the caller's. 0: empty. */
int
TaskPort_Take(
    struct TaskPort* port,
    struct TaskMsg* msg);

/* Free what it holds; it is empty and usable after. */
void
TaskPort_Clear(struct TaskPort* port);

#endif
