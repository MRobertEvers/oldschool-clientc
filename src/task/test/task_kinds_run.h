#ifndef TASK_KINDS_RUN_H
#define TASK_KINDS_RUN_H

/*
 * A set of sealed tasks -- a kind and an input each -- with the bytes they will
 * ask for, run through the runtime on this thread or over a carrier, and a hash
 * of everything each one gave. The set can be written to a file and read in a
 * browser: the same inputs there, natively and on a worker must give the same.
 */

#include "task/task_carrier.h"
#include "task/task_parcel.h"

#include <stddef.h>
#include <stdint.h>

#define KINDS_CASES_MAX 512
#define KINDS_STORE_MAX 512

struct KindsCase
{
    int32_t kind;
    struct TaskParcel* in;
    /* What it gave where the set was made. */
    uint32_t want;
};

struct KindsSet
{
    struct KindsCase cases[KINDS_CASES_MAX];
    int case_count;
    uint64_t keys[KINDS_STORE_MAX];
    struct TaskParcel* bytes[KINDS_STORE_MAX];
    int key_count;
};

struct KindsRun;

/* Takes `in`. */
void
KindsSet_Add(
    struct KindsSet* set,
    int kind,
    struct TaskParcel* in);

void
KindsSet_Free(struct KindsSet* set);

/* As one block, allocated with malloc. */
void*
KindsSet_Save(
    struct KindsSet const* set,
    size_t* bytes);

void
KindsSet_Load(
    struct KindsSet* set,
    void const* saved,
    size_t bytes);

/* `carrier` NULL: on this thread. Both are borrowed. */
struct KindsRun*
KindsRun_New(
    struct KindsSet const* set,
    struct TaskCarrier* carrier);

/* One pass, about 2 ms of it on this thread. Returns how many have ended. */
int
KindsRun_Step(struct KindsRun* run);

/* What case `at` gave; `*parts`: in how many parts. */
uint32_t
KindsRun_Hash(
    struct KindsRun const* run,
    int at,
    int* parts);

/* Given to this thread, to the worker, and run again after a loss. */
void
KindsRun_Counts(
    struct KindsRun const* run,
    int* here,
    int* worker,
    int* again);

void
KindsRun_Free(struct KindsRun* run);

#endif
