#ifndef COOP_CARRIER_H
#define COOP_CARRIER_H

/*
 * CARRIER: how messages reach the worker loops and come back. Nothing else is
 * shared with a worker. A parcel that crosses has one holder: the carrier is
 * given it and it is the other side's from then on.
 *
 * Types only; what fills them in is the platform's (task_carrier_platform.h)
 * or a test's.
 *
 * Uses: port.
 */

#include "task/task_port.h"

struct CoopCarrier
{
    /* Its loops are 1 .. workers. */
    int workers;
    /* To `msg.loop`. Never waits; to a dead one, `msg` is dropped. Takes the
     * parcel. */
    void (*send)(
        struct CoopCarrier* self,
        struct CoopMsg msg);
    /* 1: `*msg` came from loop `*loop`, its parcel the caller's. Never waits. */
    int (*take)(
        struct CoopCarrier* self,
        int* loop,
        struct CoopMsg* msg);
    /* 0: `loop` died, and nothing more will come from it. */
    int (*alive)(
        struct CoopCarrier* self,
        int loop);
};

#endif
