#include "task/task_archive.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

void
CoopArchive_Init(
    struct CoopArchive* archive,
    size_t budget_bytes)
{
    assert(archive);
    memset(archive, 0, sizeof(*archive));
    archive->budget_bytes = budget_bytes;
}

static size_t
entry_bytes(struct CoopArchiveEntry const* entry)
{
    if( !entry->parcel )
        return 0u;
    return entry->parcel->size + (size_t)entry->parcel->lent.bytes + entry->kept.bytes;
}

static void
free_entry(struct CoopArchiveEntry* entry)
{
    if( entry->kept.value )
        entry->kept.free(entry->kept.value);
    CoopParcel_Free(entry->parcel);
    ToriMem_Free(ToriMem_Assets(), entry);
}

/* Leave the unpinned. */
static void
unlink_unpinned(
    struct CoopArchive* archive,
    struct CoopArchiveEntry* entry)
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
shelved(struct CoopArchiveEntry const* entry)
{
    return (entry->key & COOP_KEY_SHELF) != 0u;
}

static void
drop(
    struct CoopArchive* archive,
    struct CoopArchiveEntry* entry)
{
    CoopIdMap_Remove(&archive->entries, entry->key);
    free_entry(entry);
}

struct CoopArchiveEntry*
CoopArchive_Pin(
    struct CoopArchive* archive,
    uint64_t key,
    int* fetch)
{
    struct CoopArchiveEntry* entry;

    assert(archive);
    assert(fetch);
    entry = CoopIdMap_Get(&archive->entries, key);
    *fetch = !entry;
    if( !entry )
    {
        entry = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*entry));
        assert(entry);
        entry->key = key;
        CoopIdMap_Put(&archive->entries, key, entry);
    }
    else if( entry->pins == 0 && entry->here && !shelved(entry) )
        unlink_unpinned(archive, entry);
    entry->pins++;
    return entry;
}

void
CoopArchive_Wait(
    struct CoopArchiveEntry* entry,
    struct CoopArchiveWait* wait)
{
    assert(entry);
    assert(wait);
    assert(!entry->here || entry->making);
    wait->next = entry->waiting;
    entry->waiting = wait;
}

void
CoopArchive_WaitDrop(
    struct CoopArchiveEntry* entry,
    struct CoopArchiveWait* wait)
{
    struct CoopArchiveWait** at;

    assert(entry);
    assert(wait);
    for( at = &entry->waiting; *at; at = &(*at)->next )
        if( *at == wait )
        {
            *at = wait->next;
            return;
        }
}

struct CoopArchiveWait*
CoopArchive_Made(struct CoopArchiveEntry* entry)
{
    struct CoopArchiveWait* waiting;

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
    struct CoopArchive* archive,
    struct CoopArchiveEntry* entry)
{
    if( entry->forgotten )
    {
        free_entry(entry);
        return;
    }
    if( entry->status == COOP_OK && shelved(entry) )
        return;
    if( entry->status != COOP_OK || entry_bytes(entry) > archive->budget_bytes )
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
        struct CoopArchiveEntry* const oldest = archive->oldest;

        unlink_unpinned(archive, oldest);
        drop(archive, oldest);
    }
}

struct CoopArchiveWait*
CoopArchive_Land(
    struct CoopArchive* archive,
    uint64_t key,
    enum CoopStatus status,
    struct CoopParcel* parcel)
{
    struct CoopArchiveEntry* entry;
    struct CoopArchiveWait* waiting;

    assert(archive);
    /* Bytes, or the reason there are none. */
    assert((status == COOP_OK) == (parcel != NULL));
    entry = CoopIdMap_Get(&archive->entries, key);
    if( !entry || entry->here )
    {
        CoopParcel_Free(parcel);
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
CoopArchive_Unpin(
    struct CoopArchive* archive,
    struct CoopArchiveEntry* entry)
{
    assert(archive);
    assert(entry);
    assert(entry->pins > 0);
    /* One still on its way stays: its answer will come. */
    if( --entry->pins == 0 && entry->here )
        retire(archive, entry);
}

void
CoopArchive_Forget(struct CoopArchive* archive)
{
    struct CoopArchiveEntry* pinned = NULL;
    struct CoopArchiveEntry* entry;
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
    while( (entry = CoopIdMap_Each(&archive->entries, &at)) )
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
        CoopIdMap_Remove(&archive->entries, entry->key);
    }
}

void
CoopArchive_ForgetKey(
    struct CoopArchive* archive,
    uint64_t key)
{
    struct CoopArchiveEntry* entry;

    assert(archive);
    assert(key & COOP_KEY_SHELF);
    entry = CoopIdMap_Get(&archive->entries, key);
    /* It never asked for it, or its answer is still to come: then it is
     * absent. */
    if( !entry || !entry->here )
        return;
    CoopIdMap_Remove(&archive->entries, key);
    if( entry->pins == 0 )
        free_entry(entry);
    else
        entry->forgotten = 1;
}

void
CoopArchive_Clear(struct CoopArchive* archive)
{
    struct CoopArchiveEntry* entry;
    int at = 0;

    assert(archive);
    while( (entry = CoopIdMap_Each(&archive->entries, &at)) )
        free_entry(entry);
    CoopIdMap_Clear(&archive->entries);
    archive->oldest = NULL;
    archive->newest = NULL;
    archive->unpinned_bytes = 0u;
}
