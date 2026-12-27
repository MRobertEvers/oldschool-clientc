#ifndef COOP_STORE_H
#define COOP_STORE_H

/*
 * STORE: the book of who asked for what. One FETCH a key, however many loops
 * ask for it; its answer goes to each of them. The platform fetches; this does
 * not know how.
 *
 * Uses: idmap, port, parcel, mem.
 */

#include "coop/coop_idmap.h"
#include "coop/coop_port.h"

struct CoopStore
{
    /* The keys being fetched. */
    struct CoopIdMap asked;
    /* ANSWERs. */
    struct CoopPort to_loop;
    /* FETCHes. */
    struct CoopPort to_platform;
};

void
CoopStore_Init(struct CoopStore* store);

/* An ASK from `loop`. Takes its parcel. */
void
CoopStore_Ask(
    struct CoopStore* store,
    int loop,
    struct CoopMsg ask);

/* What a FETCH got: from a disk, the network, or a game packet. Takes
 * `parcel`. */
void
CoopStore_Arrive(
    struct CoopStore* store,
    uint64_t key,
    enum CoopStatus status,
    struct CoopParcel* parcel);

/* `loop` is gone: nothing it asked for is sent to it. */
void
CoopStore_LoopLost(
    struct CoopStore* store,
    int loop);

void
CoopStore_Clear(struct CoopStore* store);

#endif
