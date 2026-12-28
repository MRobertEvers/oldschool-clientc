#include "task/task_archive.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

void
TaskArchive_Init(
    struct TaskArchive* archive,
    size_t budget_bytes)
{
    assert(archive);
    memset(archive, 0, sizeof(*archive));
    archive->budget_bytes = budget_bytes;
}

static size_t
entry_bytes(struct TaskArchiveEntry const* entry)
{
    if( !entry->parcel )
        return 0u;
    return entry->parcel->size + (size_t)entry->parcel->lent.bytes + entry->kept.bytes;
}

static void
free_entry(struct TaskArchiveEntry* entry)
{
    if( entry->kept.value )
        entry->kept.free(entry->kept.value);
    TaskParcel_Free(entry->parcel);
    ToriMem_Free(ToriMem_Assets(), entry);
}

/* Leave the unpinned. */
static void
unlink_unpinned(
    struct TaskArchive* archive,
    struct TaskArchiveEntry* entry)
{
    if( entry->prev )
        entry->prev->next = entry->next;
    else
        archive->oldest = entry->next;
    if( entry->next )
        entry->next->prev = entry->prev;
    else
        archive->newest = entry->prev;
    entry->prev = NULL;
    entry->next = NULL;
    archive->unpinned_bytes -= entry_bytes(entry);
}

static int
shelved(struct TaskArchiveEntry const* entry)
{
    return (entry->key & TASK_KEY_SHELF) != 0u;
}

static void
drop(
    struct TaskArchive* archive,
    struct TaskArchiveEntry* entry)
{
    TaskIdMap_Remove(&archive->entries, entry->key);
    free_entry(entry);
}

struct TaskArchiveEntry*
TaskArchive_Pin(
    struct TaskArchive* archive,
    uint64_t key,
    int* fetch)
{
    struct TaskArchiveEntry* entry;

    assert(archive);
    assert(fetch);
    entry = TaskIdMap_Get(&archive->entries, key);
    *fetch = !entry;
    if( !entry )
    {
        entry = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*entry));
        assert(entry);
        entry->key = key;
        TaskIdMap_Put(&archive->entries, key, entry);
    }
    else if( entry->pins == 0 && entry->here && !shelved(entry) )
        unlink_unpinned(archive, entry);
    entry->pins++;
    return entry;
}

void
TaskArchive_Wait(
    struct TaskArchiveEntry* entry,
    struct TaskArchiveWait* wait)
{
    assert(entry);
    assert(wait);
    assert(!entry->here || entry->making);
    wait->next = entry->waiting;
    entry->waiting = wait;
}

void
TaskArchive_WaitDrop(
    struct TaskArchiveEntry* entry,
    struct TaskArchiveWait* wait)
{
    struct TaskArchiveWait** at;

    assert(entry);
    assert(wait);
    for( at = &entry->waiting; *at; at = &(*at)->next )
        if( *at == wait )
        {
            *at = wait->next;
            return;
        }
}

struct TaskArchiveWait*
TaskArchive_Made(struct TaskArchiveEntry* entry)
{
    struct TaskArchiveWait* waiting;

    assert(entry);
    assert(entry->here);
    assert(entry->making);
    waiting = entry->waiting;
    entry->waiting = NULL;
    entry->making = NULL;
    return waiting;
}

/* Nobody holds `entry`: it stays among the unpinned if there is room. A read
 * that failed is told to whoever asked, and not remembered. */
static void
retire(
    struct TaskArchive* archive,
    struct TaskArchiveEntry* entry)
{
    if( entry->forgotten )
    {
        free_entry(entry);
        return;
    }
    if( entry->status == TASK_OK && shelved(entry) )
        return;
    if( entry->status != TASK_OK || entry_bytes(entry) > archive->budget_bytes )
    {
        drop(archive, entry);
        return;
    }
    entry->prev = archive->newest;
    if( archive->newest )
        archive->newest->next = entry;
    else
        archive->oldest = entry;
    archive->newest = entry;
    archive->unpinned_bytes += entry_bytes(entry);
    while( archive->unpinned_bytes > archive->budget_bytes )
    {
        struct TaskArchiveEntry* const oldest = archive->oldest;

        unlink_unpinned(archive, oldest);
        drop(archive, oldest);
    }
}

struct TaskArchiveWait*
TaskArchive_Land(
    struct TaskArchive* archive,
    uint64_t key,
    enum TaskStatus status,
    struct TaskParcel* parcel)
{
    struct TaskArchiveEntry* entry;
    struct TaskArchiveWait* waiting;

    assert(archive);
    /* Bytes, or the reason there are none. */
    assert((status == TASK_OK) == (parcel != NULL));
    entry = TaskIdMap_Get(&archive->entries, key);
    if( !entry || entry->here )
    {
        TaskParcel_Free(parcel);
        return NULL;
    }
    entry->here = 1;
    entry->status = status;
    entry->parcel = parcel;
    waiting = entry->waiting;
    entry->waiting = NULL;
    /* Whoever asked is gone: kept only as any unpinned one is. */
    if( entry->pins == 0 )
        retire(archive, entry);
    return waiting;
}

void
TaskArchive_Unpin(
    struct TaskArchive* archive,
    struct TaskArchiveEntry* entry)
{
    assert(archive);
    assert(entry);
    assert(entry->pins > 0);
    /* One still on its way stays: its answer will come. */
    if( --entry->pins == 0 && entry->here )
        retire(archive, entry);
}

void
TaskArchive_Forget(struct TaskArchive* archive)
{
    struct TaskArchiveEntry* pinned = NULL;
    struct TaskArchiveEntry* entry;
    int at = 0;

    assert(archive);
    while( archive->oldest )
    {
        entry = archive->oldest;
        unlink_unpinned(archive, entry);
        drop(archive, entry);
    }
    /* A pinned one's links are free: they join the ones to take out. One still
     * on its way will be the new bytes. */
    while( (entry = TaskIdMap_Each(&archive->entries, &at)) )
    {
        if( !entry->here || shelved(entry) )
            continue;
        entry->next = pinned;
        pinned = entry;
    }
    while( (entry = pinned) )
    {
        pinned = entry->next;
        entry->next = NULL;
        entry->forgotten = 1;
        TaskIdMap_Remove(&archive->entries, entry->key);
    }
}

void
TaskArchive_ForgetKey(
    struct TaskArchive* archive,
    uint64_t key)
{
    struct TaskArchiveEntry* entry;

    assert(archive);
    assert(key & TASK_KEY_SHELF);
    entry = TaskIdMap_Get(&archive->entries, key);
    /* It never asked for it, or its answer is still to come: then it is
     * absent. */
    if( !entry || !entry->here )
        return;
    TaskIdMap_Remove(&archive->entries, key);
    if( entry->pins == 0 )
        free_entry(entry);
    else
        entry->forgotten = 1;
}

void
TaskArchive_Clear(struct TaskArchive* archive)
{
    struct TaskArchiveEntry* entry;
    int at = 0;

    assert(archive);
    while( (entry = TaskIdMap_Each(&archive->entries, &at)) )
        free_entry(entry);
    TaskIdMap_Clear(&archive->entries);
    archive->oldest = NULL;
    archive->newest = NULL;
    archive->unpinned_bytes = 0u;
}
