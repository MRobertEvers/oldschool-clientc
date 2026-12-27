#ifndef COOP_ARCHIVE_H
#define COOP_ARCHIVE_H

/*
 * ARCHIVE: what one loop holds of the cache, by key. A key is asked for once
 * however many tasks want it, stays while a task has it pinned, and after that
 * stays while everything unpinned fits a budget of bytes: past it the one
 * unused longest goes first.
 *
 * Uses: idmap, port, parcel, mem.
 */

#include "coop/coop_idmap.h"
#include "coop/coop_port.h"

#include <stddef.h>

/* Something waiting for a key's answer: storage of whoever waits. */
struct CoopArchiveWait
{
    void* who;
    struct CoopArchiveWait* next;
};

struct CoopArchiveEntry
{
    uint64_t key;
    int pins;
    /* Its answer has come. */
    int here;
    int status;
    struct CoopParcel* parcel;
    struct CoopArchiveWait* waiting;
    /* Unpinned: among the unpinned, longest unused first. */
    struct CoopArchiveEntry* prev;
    struct CoopArchiveEntry* next;
};

struct CoopArchive
{
    struct CoopIdMap entries;
    struct CoopArchiveEntry* oldest;
    struct CoopArchiveEntry* newest;
    size_t unpinned_bytes;
    size_t budget_bytes;
};

/* `budget_bytes`: what may stay with nobody using it. 0: nothing does. */
void
CoopArchive_Init(
    struct CoopArchive* archive,
    size_t budget_bytes);

/* Pin `key`. `*fetch` is 1 when nobody had asked for it: somebody must now.
 * Returns the entry, which stays until it is unpinned. */
struct CoopArchiveEntry*
CoopArchive_Pin(
    struct CoopArchive* archive,
    uint64_t key,
    int* fetch);

/* Tell `wait` when `entry`, whose answer has not come, is answered. */
void
CoopArchive_Wait(
    struct CoopArchiveEntry* entry,
    struct CoopArchiveWait* wait);

/* `wait` no longer waits; it may already have been told. */
void
CoopArchive_WaitDrop(
    struct CoopArchiveEntry* entry,
    struct CoopArchiveWait* wait);

/* An answer: takes `parcel`. Returns who was waiting. A key nobody asked for,
 * or one already here, is dropped. */
struct CoopArchiveWait*
CoopArchive_Land(
    struct CoopArchive* archive,
    uint64_t key,
    enum CoopStatus status,
    struct CoopParcel* parcel);

void
CoopArchive_Unpin(
    struct CoopArchive* archive,
    struct CoopArchiveEntry* entry);

/* Everything, pinned or not. */
void
CoopArchive_Clear(struct CoopArchive* archive);

#endif
