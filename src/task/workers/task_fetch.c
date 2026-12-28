#include "task/workers/task_fetch.h"

#include "task/kinds/task_archive_bytes.h"

#include <assert.h>
#include <string.h>

_Static_assert(COOP_ARCHIVE_DAT2 == TORIRS_IO_CACHE_DAT2, "a space is the executor's flag");
_Static_assert(COOP_ARCHIVE_DAT1 == TORIRS_IO_CACHE_DAT1, "a space is the executor's flag");
_Static_assert(COOP_ARCHIVE_DAT1_TERRAIN == TORIRS_IO_CACHE_DAT1_MAP_TERRAIN, "a space is the executor's flag");
_Static_assert(COOP_ARCHIVE_DAT1_SCENERY == TORIRS_IO_CACHE_DAT1_MAP_SCENERY, "a space is the executor's flag");

int
CoopFetch_NeedsKey(uint64_t key)
{
    return CoopArchiveBytes_KeySpace(key) == COOP_ARCHIVE_DAT2_KEYED;
}

void
CoopFetch_AskKey(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    uint64_t key)
{
    assert(door);
    assert(ask);
    ToriRS_IO_QueueMapKey(door, ask, CoopArchiveBytes_KeyMapX(key), CoopArchiveBytes_KeyMapZ(key));
}

enum CoopStatus
CoopFetch_TakeKey(
    struct ToriRS_IOAsk* ask,
    struct CoopFetchKey* square)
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
    return error == TORIRS_IO_ERR_NOT_RESIDENT ? COOP_NOT_RESIDENT : COOP_OK;
}

void
CoopFetch_Ask(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    uint64_t key)
{
    enum CoopArchiveSpace const space = CoopArchiveBytes_KeySpace(key);
    int const table = CoopArchiveBytes_KeyTable(key);
    int const dat2 = space == COOP_ARCHIVE_DAT2_STORED || CoopArchiveBytes_KeyUnpacks(key);

    assert(door);
    assert(ask);
    if( space == COOP_ARCHIVE_DAT2_LISTING )
        ToriRS_IO_QueueReferenceTable(door, ask, table);
    else
        ToriRS_IO_QueueCache(
            door, ask, 0, table, CoopArchiveBytes_KeyArchive(key), dat2 ? TORIRS_IO_CACHE_DAT2 : (int)space);
}

static enum CoopStatus
status_of(struct ToriRS_IOItem const* item)
{
    if( item->error_code == TORIRS_IO_ERR_NOT_RESIDENT )
        return COOP_NOT_RESIDENT;
    return item->error_code == 0 && item->data ? COOP_OK : COOP_ABSENT;
}

struct CoopParcel*
CoopFetch_Take(
    struct ToriRS_IOAsk* ask,
    uint64_t key,
    struct CoopFetchKey const* square,
    enum CoopStatus* status)
{
    enum CoopArchiveSpace const space = CoopArchiveBytes_KeySpace(key);
    int const is_listing = space == COOP_ARCHIVE_DAT2_LISTING;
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
    if( *status != COOP_OK )
        return NULL;
    if( is_listing )
        return CoopArchiveBytes_LendListing(read);
    if( space == COOP_ARCHIVE_DAT2_STORED || CoopArchiveBytes_KeyUnpacks(key) )
        return CoopArchiveBytes_LendStored(read, square->known ? square->words : NULL);
    return CoopArchiveBytes_LendDat1(read);
}

void
CoopFetch_RefuseKey(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    uint64_t key,
    struct CoopFetchKey const* square)
{
    assert(door);
    assert(ask);
    assert(square);
    assert(square->known);
    ToriRS_IO_QueueMapKeyRefuse(
        door, ask, CoopArchiveBytes_KeyMapX(key), CoopArchiveBytes_KeyMapZ(key), square->words);
}
