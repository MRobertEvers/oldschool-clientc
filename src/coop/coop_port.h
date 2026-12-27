#ifndef COOP_PORT_H
#define COOP_PORT_H

/*
 * PORT: the messages between the runtime's modules, and a list of them. A
 * module never calls another across an owner boundary: it leaves a message in
 * its own port, and whoever wires the modules together carries it on.
 *
 * Uses: parcel, mem.
 */

#include "coop/coop_parcel.h"

#include <stdint.h>

enum CoopMsgType
{
    /* To a loop: start a task (`kind`, `parcel` its input, `urgent`). */
    COOP_MSG_RUN = 1,
    /* To a loop: somebody waits for this task now. Control only: it changes
     * the order of work, never what is done. */
    COOP_MSG_URGENT,
    /* To a loop: stop this task; nothing of it is wanted. */
    COOP_MSG_CANCEL,
    /* To a loop: the bytes of `key`, or `status` saying why there are none. */
    COOP_MSG_ANSWER,
    /* To a loop: the cache changed; the bytes it has are the old ones. */
    COOP_MSG_FORGET,
    /* From a loop: the keys it lacks (`parcel`: `arg` uint64_t), and whether
     * somebody waits for them now (`urgent`). One it has asked for already is
     * named again when it becomes urgent. */
    COOP_MSG_ASK,
    /* From a loop: part `part` of a task's result. `last`: there is no more,
     * and `status` is how the task ended. */
    COOP_MSG_PART,
};

/* How a task, or a read, ended. */
enum CoopStatus
{
    COOP_OK = 0,
    /* A read: there is nothing under that key. */
    COOP_ABSENT,
    COOP_FAILED,
    /* It is in the cache and not here, and nothing fetches it: a worker reads
     * what the client has stored, and the client goes for the rest. */
    COOP_NOT_RESIDENT,
    /* What waited for it closed. */
    COOP_CANCELLED,
};

struct CoopMsg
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
    struct CoopParcel* parcel;
};

struct CoopPort
{
    struct CoopMsg* items;
    int first;
    int count;
    int capacity;
};

/* Takes the message's parcel. */
void
CoopPort_Put(
    struct CoopPort* port,
    struct CoopMsg msg);

/* 1: `*msg` is the oldest, and its parcel the caller's. 0: empty. */
int
CoopPort_Take(
    struct CoopPort* port,
    struct CoopMsg* msg);

/* Free what it holds; it is empty and usable after. */
void
CoopPort_Clear(struct CoopPort* port);

#endif
