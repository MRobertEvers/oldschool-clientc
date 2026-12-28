#include "task/workers/task_fetch.h"

#include "task/kinds/task_archive_bytes.h"

#include <assert.h>
#include <string.h>

_Static_assert(TASK_ARCHIVE_DAT2 == TORIRS_IO_CACHE_DAT2, "a space is the executor's flag");
_Static_assert(TASK_ARCHIVE_DAT1 == TORIRS_IO_CACHE_DAT1, "a space is the executor's flag");
_Static_assert(TASK_ARCHIVE_DAT1_TERRAIN == TORIRS_IO_CACHE_DAT1_MAP_TERRAIN, "a space is the executor's flag");
_Static_assert(TASK_ARCHIVE_DAT1_SCENERY == TORIRS_IO_CACHE_DAT1_MAP_SCENERY, "a space is the executor's flag");

int
TaskFetch_NeedsKey(uint64_t key)
{
    return TaskArchiveBytes_KeySpace(key) == TASK_ARCHIVE_DAT2_KEYED;
}

void
TaskFetch_AskKey(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    uint64_t key)
{
    assert(door);
    assert(ask);
    ToriRS_IO_QueueMapKey(door, ask, TaskArchiveBytes_KeyMapX(key), TaskArchiveBytes_KeyMapZ(key));
}

enum TaskStatus
TaskFetch_TakeKey(
    struct ToriRS_IOAsk* ask,
    struct TaskFetchKey* square)
{
    struct ToriRS_IOItem* item;
    int error;

    assert(ask);
    assert(square);
    item = &ask->item;
    assert(item->kind == TORIRS_IOK_MAP_KEY);
    error = item->error_code;
    square->known = error == 0;
    memcpy(square->words, item->u.map_key.key, sizeof(square->words));
    ToriRS_IO_ClearItem(item);
    return error == TORIRS_IO_ERR_NOT_RESIDENT ? TASK_NOT_RESIDENT : TASK_OK;
}

void
TaskFetch_Ask(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    uint64_t key)
{
    enum TaskArchiveSpace const space = TaskArchiveBytes_KeySpace(key);
    int const table = TaskArchiveBytes_KeyTable(key);
    int const dat2 = space == TASK_ARCHIVE_DAT2_STORED || TaskArchiveBytes_KeyUnpacks(key);

    assert(door);
    assert(ask);
    if( space == TASK_ARCHIVE_DAT2_LISTING )
        ToriRS_IO_QueueReferenceTable(door, ask, table);
    else
        ToriRS_IO_QueueCache(
            door, ask, 0, table, TaskArchiveBytes_KeyArchive(key), dat2 ? TORIRS_IO_CACHE_DAT2 : (int)space);
}

static enum TaskStatus
status_of(struct ToriRS_IOItem const* item)
{
    if( item->error_code == TORIRS_IO_ERR_NOT_RESIDENT )
        return TASK_NOT_RESIDENT;
    return item->error_code == 0 && item->data ? TASK_OK : TASK_ABSENT;
}

struct TaskParcel*
TaskFetch_Take(
    struct ToriRS_IOAsk* ask,
    uint64_t key,
    struct TaskFetchKey const* square,
    enum TaskStatus* status)
{
    enum TaskArchiveSpace const space = TaskArchiveBytes_KeySpace(key);
    int const is_listing = space == TASK_ARCHIVE_DAT2_LISTING;
    struct ToriRS_IOItem* item;
    void* read;

    assert(ask);
    assert(square);
    assert(status);
    item = &ask->item;
    assert(item->kind == (is_listing ? TORIRS_IOK_REFERENCE_TABLE : TORIRS_IOK_CACHE));
    read = item->data;
    *status = status_of(item);
    item->data = NULL;
    item->data_size = 0;
    ToriRS_IO_ClearItem(item);
    if( *status != TASK_OK )
        return NULL;
    if( is_listing )
        return TaskArchiveBytes_LendListing(read);
    if( space == TASK_ARCHIVE_DAT2_STORED || TaskArchiveBytes_KeyUnpacks(key) )
        return TaskArchiveBytes_LendStored(read, square->known ? square->words : NULL);
    return TaskArchiveBytes_LendDat1(read);
}

void
TaskFetch_RefuseKey(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    uint64_t key,
    struct TaskFetchKey const* square)
{
    assert(door);
    assert(ask);
    assert(square);
    assert(square->known);
    ToriRS_IO_QueueMapKeyRefuse(
        door, ask, TaskArchiveBytes_KeyMapX(key), TaskArchiveBytes_KeyMapZ(key), square->words);
}
