#ifndef COOP_SIM_CARRIERS_H
#define COOP_SIM_CARRIERS_H

/*
 * Two carriers for the simulation. Both give the worker its own copy of every
 * parcel and overwrite the original, so anything kept across the crossing is
 * read as garbage.
 *
 *   shuffled  loops on this thread, stepped and delivered in an order drawn
 *             from a seed: every schedule a seed names can be run again.
 *   threads   one thread a loop, a mailbox each way.
 */

#include "task/task_carrier.h"
#include "task/task_loop.h"

struct CoopCarrier*
SimShuffled_New(
    int workers,
    struct CoopSealedKind const* kinds,
    int kind_count,
    uint32_t seed);

/* A few units of the loops, and a few deliveries. */
void
SimShuffled_Go(struct CoopCarrier* carrier);

void
SimShuffled_Kill(
    struct CoopCarrier* carrier,
    int loop);

void
SimShuffled_Free(struct CoopCarrier* carrier);

struct CoopCarrier*
SimThreads_New(
    int workers,
    struct CoopSealedKind const* kinds,
    int kind_count);

void
SimThreads_Kill(
    struct CoopCarrier* carrier,
    int loop);

void
SimThreads_Free(struct CoopCarrier* carrier);

#endif
