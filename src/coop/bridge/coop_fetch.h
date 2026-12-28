#ifndef COOP_FETCH_H
#define COOP_FETCH_H

/*
 * FETCH: one key of the store, read through a task's IO item. Which of the two
 * cache containers it is in, and whether its bytes are encrypted, is said by
 * the key and known here alone.
 */

#include "asyncio.h"
#include "coop/coop_port.h"

#include <stdint.h>

/* What reading a key needs of the platform's key store. */
struct CoopFetchKey
{
    int known;
    int32_t words[4];
};

/* 1: ask for the key of the map square first (CoopFetch_AskKey), and take it
 * when it has come. */
int
CoopFetch_NeedsKey(uint64_t key);

void
CoopFetch_AskKey(
    struct ToriRS_IOBatch* io,
    uint64_t key);

/* COOP_OK also for a square nobody has a key for: some are not encrypted. */
enum CoopStatus
CoopFetch_TakeKey(
    struct ToriRS_IOBatch* io,
    struct CoopFetchKey* square);

/* `square` is read only for a key that needs one. */
void
CoopFetch_Ask(
    struct ToriRS_IOBatch* io,
    uint64_t key,
    struct CoopFetchKey const* square);

/* 1: a stored group that was not on this machine (CoopFetch_Take said COOP_ABSENT):
 * bring it here (CoopFetch_AskStored, `*group` staying until that is done), then ask
 * once more. */
int
CoopFetch_MayBring(uint64_t key);

void
CoopFetch_AskStored(
    struct ToriRS_IOBatch* io,
    uint64_t key,
    int* group);

void
CoopFetch_TakeStored(struct ToriRS_IOBatch* io);

/* The answer, the caller's, or NULL and why. `lend`: it stays on this thread,
 * and may hold what the executor read as it is. */
struct CoopParcel*
CoopFetch_Take(
    struct ToriRS_IOBatch* io,
    uint64_t key,
    int lend,
    enum CoopStatus* status);

#endif
