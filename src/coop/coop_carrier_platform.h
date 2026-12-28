#ifndef COOP_CARRIER_PLATFORM_H
#define COOP_CARRIER_PLATFORM_H

/*
 * CARRIER over the platform's worker thread (platform/platform_worker.h):
 * whatever that is -- a pthread, a Win32 thread, a Web Worker, or none -- one
 * file carries to it. Loop 1 is that thread; there is no other.
 *
 * A parcel is posted as the block it is, its message written in the headroom:
 * natively the pointer moves, in the browser the block is copied out, handed
 * over and copied in. The thread is started by the first message sent to it.
 *
 * The other end is a subsystem of the platform's worker loop
 * (platform_worker_host.c), beside the archives': a CoopLoop over the client's
 * kinds and its library.
 *
 * Uses: carrier, loop, kinds, and the platform's worker thread.
 */

#include "coop/coop_carrier.h"

struct ToriPlatform_WorkerThread;

/* `thread` is borrowed. */
struct CoopCarrier*
CoopCarrierPlatform_New(struct ToriPlatform_WorkerThread* thread);

/* Accepts NULL. */
void
CoopCarrierPlatform_Free(struct CoopCarrier* carrier);

/* For the client monitor: the tasks that end holds, and what its library read of
 * the store and did not find there. */
struct CoopWorkerCounts
{
    int tasks;
    int reads;
    int not_resident;
};

/* `state`: the subsystem's, on its thread. */
struct CoopWorkerCounts
CoopCarrierPlatform_WorkerCounts(void const* state);

#endif
