#ifndef CACHE_LIBRARY_H
#define CACHE_LIBRARY_H

/*
 * A LOOP'S LIBRARY: the cache's records, decoded, for the sealed tasks that run
 * on it. Each loop has one, of its own memory:
 *
 *   the client's   is the game's provider and its asset table. What is not
 *                  resident is read, from the store or the network, as anything
 *                  the game loads is.
 *   a worker's     has a provider and an asset table of its own, and the same
 *                  loaders, over the persisted store. It fetches nothing: what
 *                  the store has not got it asks the client for, once for all
 *                  of it, and reads when the client has stored it.
 *
 * It is messages in and out (task/task_port.h): NEED and LET_GO come from the
 * loop, HAVE goes to it; a worker's sends NEED on to the client and takes its
 * HAVE. The records a task was given are not trimmed until it lets them go.
 */

#include "task/task_port.h"
#include "library/cache_library_words.h"
#include "platform/platform_io.h"

#include <stdint.h>

struct CacheLibrary;
struct CacheProvider;
struct ToriDraw_Scene;
struct ToriRS_Task;
struct ToriRS_TaskQueue;

/* `queue`: where its tasks run, one that is given time. `scene`: where the
 * client's scene is, or will be: it says which sequences are there. `px` keeps
 * the squares' keys. All borrowed. */
struct CacheLibrary*
CacheLibrary_NewClient(
    struct CacheProvider* provider,
    Platform_IO* px,
    struct ToriDraw_Scene* const* scene,
    struct ToriRS_TaskQueue* queue);

struct CacheLibrary*
CacheLibrary_NewWorker(void);

/* Accepts NULL. The client's: its queue is freed first. */
void
CacheLibrary_Free(struct CacheLibrary* library);

/* A NEED or a LET_GO of the loop; to the client's, one of a worker's library
 * too; to a worker's, the client's HAVE. Takes its parcel. `join`: a count that
 * drops when a NEED is met, for a task that waits to carry the answer on, or
 * NULL. */
void
CacheLibrary_Take(
    struct CacheLibrary* library,
    struct CoopMsg msg,
    int* join);

/* 1: `*have` answers a NEED, for `have->loop`, and `*records` is where its
 * records are (struct CacheProvider: the loop's `library`). 0: none is ready. */
int
CacheLibrary_NextHave(
    struct CacheLibrary* library,
    struct CoopMsg* have,
    void** records);

/* The client's: tasks that wait for the store to have written what a worker is to
 * read there go on when it has. Every pump. */
void
CacheLibrary_LookAtStore(struct CacheLibrary* library);

/* A worker's: 1: `*need` is for the client. */
int
CacheLibrary_NextNeed(
    struct CacheLibrary* library,
    struct CoopMsg* need);

/* A worker's: run its loads until `deadline_us` (0: until none can run). 1:
 * something can run now. */
int
CacheLibrary_Step(
    struct CacheLibrary* library,
    uint64_t deadline_us);

/* A worker's: what it has read of the store since it was opened, and not found
 * there. */
void
CacheLibrary_StoreCounts(
    struct CacheLibrary const* library,
    int* reads,
    int* not_resident);

/* Is `task` one of `library`'s? The client's: a worker's run nowhere else. */
int
CacheLibrary_Owns(
    struct CacheLibrary const* library,
    struct ToriRS_Task const* task);

/* The cache changed: what is needed from now on is read again. A worker's; the
 * client's provider is told by whoever changed it. */
void
CacheLibrary_Forget(struct CacheLibrary* library);

#endif
