#include "coop/bridge/coop_fetch.h"

#include "coop/kinds/coop_archive_bytes.h"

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
    struct ToriRS_IOBatch* io,
    uint64_t key)
{
    assert(io);
    ToriRS_IO_QueueMapKey(io, 0, CoopArchiveBytes_KeyMapX(key), CoopArchiveBytes_KeyMapZ(key));
}

enum CoopStatus
CoopFetch_TakeKey(
    struct ToriRS_IOBatch* io,
    struct CoopFetchKey* square)
{
    struct ToriRS_IOItem* item;
    int error;

    assert(io);
    assert(square);
    item = ToriRS_IO_TaskSlot(io, 0);
    assert(item->kind == TORIRS_IOK_MAP_KEY);
    error = item->error_code;
    square->known = error == 0;
    memcpy(square->words, item->u.map_key.key, sizeof(square->words));
    ToriRS_IO_ClearItem(item);
    return error == TORIRS_IO_ERR_NOT_RESIDENT ? COOP_NOT_RESIDENT : COOP_OK;
}

void
CoopFetch_Ask(
    struct ToriRS_IOBatch* io,
    uint64_t key,
    struct CoopFetchKey const* square)
{
    int const table = CoopArchiveBytes_KeyTable(key);
    int const archive = CoopArchiveBytes_KeyArchive(key);

    assert(io);
    if( !CoopFetch_NeedsKey(key) )
        ToriRS_IO_QueueCache(io, 0, 0, table, archive, CoopArchiveBytes_KeySpace(key));
    else if( square->known )
        ToriRS_IO_QueueCacheKeyed(io, 0, 0, table, archive, TORIRS_IO_CACHE_DAT2, square->words);
    else
        ToriRS_IO_QueueCache(io, 0, 0, table, archive, TORIRS_IO_CACHE_DAT2);
}

struct CoopParcel*
CoopFetch_Take(
    struct ToriRS_IOBatch* io,
    uint64_t key,
    int lend,
    enum CoopStatus* status)
{
    enum CoopArchiveSpace const space = CoopArchiveBytes_KeySpace(key);
    int const dat2 = space == COOP_ARCHIVE_DAT2 || space == COOP_ARCHIVE_DAT2_KEYED;
    struct ToriRS_IOItem* item;
    struct CoopParcel* answer = NULL;
    void* archive;

    assert(io);
    assert(status);
    item = ToriRS_IO_TaskSlot(io, 0);
    assert(item->kind == TORIRS_IOK_CACHE);
    archive = item->data;
    *status = COOP_OK;
    if( item->error_code == TORIRS_IO_ERR_NOT_RESIDENT )
        *status = COOP_NOT_RESIDENT;
    else if( item->error_code == TORIRS_IO_ERR_BAD_KEY )
        *status = COOP_FAILED;
    else if( item->error_code != 0 || !archive )
        *status = COOP_ABSENT;
    item->data = NULL;
    item->data_size = 0;
    ToriRS_IO_ClearItem(item);
    if( *status == COOP_OK && lend )
        return dat2 ? CoopArchiveBytes_Lend(archive) : CoopArchiveBytes_LendDat1(archive);
    if( *status == COOP_OK )
        answer = dat2 ? CoopArchiveBytes_New(archive) : CoopArchiveBytes_NewDat1(archive);
    if( dat2 )
        RSCache_Dat2DiskArchiveFree(archive);
    else
        RSCache_Dat1DiskArchiveFree(archive);
    return answer;
}
