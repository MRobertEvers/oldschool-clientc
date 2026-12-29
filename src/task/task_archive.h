#ifndef TASK_ARCHIVE_H
#define TASK_ARCHIVE_H

/*
 * ARCHIVE: what one loop holds of the cache, by key. A key is asked for once
 * however many tasks want it, stays while a task has it pinned, and after that
 * stays while everything unpinned fits a budget of bytes: past it the one
 * unused longest goes first. What came off an owner's SHELF is no cache: it
 * stays, with what was made of it, until its owner takes it down.
 *
 * Uses: idmap, port, parcel, mem.
 */

#include "task/task_idmap.h"
#include "task/task_port.h"

#include <stddef.h>

/* Something waiting for a key's answer: storage of whoever waits. */
struct TaskArchiveWait
{
    void* who;
    struct TaskArchiveWait* next;
};

struct TaskArchiveEntry
{
    uint64_t key;
    int pins;
    /* Its answer has come. */
    int here;
    /* No longer in the archive, only pinned (TaskArchive_Forget). */
    int forgotten;
    int status;
    struct TaskParcel* parcel;
    /* What a task that had it pinned made of it. */
    struct TaskKept kept;
    /* The task that is making it, or NULL. */
    void* making;
    struct TaskArchiveWait* waiting;
    /* Unpinned: among the unpinned, longest unused first. */
    struct TaskArchiveEntry* prev;
    struct TaskArchiveEntry* next;
};

struct TaskArchive
{
    struct TaskIdMap entries;
    struct TaskArchiveEntry* oldest;
    struct TaskArchiveEntry* newest;
    size_t unpinned_bytes;
    size_t budget_bytes;
};

/* `budget_bytes`: what may stay with nobody using it. 0: nothing does. */
void
TaskArchive_Init(
    struct TaskArchive* archive,
    size_t budget_bytes);

/* Pin `key`. `*fetch` is 1 when nobody had asked for it: somebody must now.
 * Returns the entry, which stays until it is unpinned. */
struct TaskArchiveEntry*
TaskArchive_Pin(
    struct TaskArchive* archive,
    uint64_t key,
    int* fetch);

/* Tell `wait` when `entry`, whose answer has not come, is answered. Of one that
 * is here: when what is made of it is there (TaskArchive_Made). */
void
TaskArchive_Wait(
    struct TaskArchiveEntry* entry,
    struct TaskArchiveWait* wait);

/* `wait` no longer waits; it may already have been told. */
void
TaskArchive_WaitDrop(
    struct TaskArchiveEntry* entry,
    struct TaskArchiveWait* wait);

/* An answer: takes `parcel`. Returns who was waiting. A key nobody asked for,
 * or one already here, is dropped. */
struct TaskArchiveWait*
TaskArchive_Land(
    struct TaskArchive* archive,
    uint64_t key,
    enum TaskStatus status,
    struct TaskParcel* parcel);

/* What `entry->making` made is there, or will not be. Returns who waited. */
struct TaskArchiveWait*
TaskArchive_Made(struct TaskArchiveEntry* entry);

void
TaskArchive_Unpin(
    struct TaskArchive* archive,
    struct TaskArchiveEntry* entry);

/* The cache changed: nothing of it that is here is handed out again. What a
 * task has pinned stays for it. */
void
TaskArchive_Forget(struct TaskArchive* archive);

/* The same of `key`, one of a shelf. */
void
TaskArchive_ForgetKey(
    struct TaskArchive* archive,
    uint64_t key);

/* Everything. No task has anything pinned. */
void
TaskArchive_Clear(struct TaskArchive* archive);

#endif
