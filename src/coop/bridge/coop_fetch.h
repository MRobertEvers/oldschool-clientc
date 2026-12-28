#ifndef COOP_FETCH_H
#define COOP_FETCH_H

/*
 * FETCH: one key of the store, read through a task's IO item. Which of the two
 * cache containers it is in, and whether its bytes are encrypted, is said by
 * the key and known here alone.
 */

#include "coop/coop_port.h"
#include "io/io_door.h"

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
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    uint64_t key);

/* COOP_OK also for a square nobody has a key for: some are not encrypted. */
enum CoopStatus
CoopFetch_TakeKey(
    struct ToriRS_IOAsk* ask,
    struct CoopFetchKey* square);

void
CoopFetch_Ask(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    uint64_t key);

/* The answer, the caller's, or NULL and why: what the executor read, as it is, lent.
 * A dat2 group is as it is stored, and says that it is encrypted with `square`'s key
 * when there is one. */
struct CoopParcel*
CoopFetch_Take(
    struct ToriRS_IOAsk* ask,
    uint64_t key,
    struct CoopFetchKey const* square,
    enum CoopStatus* status);

/* `square`'s key does not open what it is said to: the platform is to use another. */
void
CoopFetch_RefuseKey(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    uint64_t key,
    struct CoopFetchKey const* square);

#endif
