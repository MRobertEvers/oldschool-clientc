#ifndef TASK_FETCH_H
#define TASK_FETCH_H

/*
 * FETCH: one key of the store, read through a task's IO item. Which of the two
 * cache containers it is in, and whether its bytes are encrypted, is said by
 * the key and known here alone.
 */

#include "task/task_port.h"
#include "io/io_door.h"

#include <stdint.h>

/* What reading a key needs of the platform's key store. */
struct TaskFetchKey
{
    int known;
    int32_t words[4];
};

/* 1: ask for the key of the map square first (TaskFetch_AskKey), and take it
 * when it has come. */
int
TaskFetch_NeedsKey(uint64_t key);

void
TaskFetch_AskKey(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    uint64_t key);

/* TASK_OK also for a square nobody has a key for: some are not encrypted. */
enum TaskStatus
TaskFetch_TakeKey(
    struct ToriRS_IOAsk* ask,
    struct TaskFetchKey* square);

void
TaskFetch_Ask(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    uint64_t key);

/* The answer, the caller's, or NULL and why: what the executor read, as it is, lent.
 * A dat2 group is as it is stored, and says that it is encrypted with `square`'s key
 * when there is one. */
struct TaskParcel*
TaskFetch_Take(
    struct ToriRS_IOAsk* ask,
    uint64_t key,
    struct TaskFetchKey const* square,
    enum TaskStatus* status);

/* `square`'s key does not open what it is said to: the platform is to use another. */
void
TaskFetch_RefuseKey(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    uint64_t key,
    struct TaskFetchKey const* square);

#endif
