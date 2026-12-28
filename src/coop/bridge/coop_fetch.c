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
    if( CoopArchiveBytes_KeySpace(key) == COOP_ARCHIVE_DAT2_PACKED )
        ToriRS_IO_QueueCacheGather(io, 0, 0, table, TORIRS_IO_CACHE_DAT2, archive, 1);
    else if( CoopArchiveBytes_KeySpace(key) == COOP_ARCHIVE_DAT2_LISTING )
        ToriRS_IO_QueueReferenceTable(io, 0, table);
    else if( !CoopFetch_NeedsKey(key) )
        ToriRS_IO_QueueCache(io, 0, 0, table, archive, CoopArchiveBytes_KeySpace(key));
    else if( square->known )
        ToriRS_IO_QueueCacheKeyed(io, 0, 0, table, archive, TORIRS_IO_CACHE_DAT2, square->words);
    else
        ToriRS_IO_QueueCache(io, 0, 0, table, archive, TORIRS_IO_CACHE_DAT2);
}

int
CoopFetch_MayBring(uint64_t key)
{
    return CoopArchiveBytes_KeySpace(key) == COOP_ARCHIVE_DAT2_PACKED;
}

void
CoopFetch_AskStored(
    struct ToriRS_IOBatch* io,
    uint64_t key,
    int* group)
{
    assert(io);
    assert(group);
    *group = CoopArchiveBytes_KeyArchive(key);
    ToriRS_IO_QueueCachePrefetch(io, 0, 0, CoopArchiveBytes_KeyTable(key), TORIRS_IO_CACHE_DAT2, group, 1);
}

void
CoopFetch_TakeStored(struct ToriRS_IOBatch* io)
{
    struct ToriRS_IOItem* item;

    assert(io);
    item = ToriRS_IO_TaskSlot(io, 0);
    assert(item->kind == TORIRS_IOK_CACHE_PREFETCH);
    /* The number of the group is the asker's. */
    item->data = NULL;
    item->data_size = 0;
    ToriRS_IO_ClearItem(item);
}

/* A gather of one group (TORIRS_IOK_CACHE_GATHER): how many, their sizes, their
 * bytes. */
static struct CoopParcel*
take_packed(
    struct ToriRS_IOItem* item,
    enum CoopStatus* status)
{
    struct CoopParcel* answer = NULL;
    uint32_t head[2] = { 0 };

    assert(item->kind == TORIRS_IOK_CACHE_GATHER);
    if( item->error_code == 0 && item->data )
    {
        assert(item->data_size >= (int)sizeof(head));
        memcpy(head, item->data, sizeof(head));
        assert(head[0] == 1u);
        assert((size_t)item->data_size == sizeof(head) + head[1]);
    }
    *status = head[1] > 0u ? COOP_OK : COOP_ABSENT;
    if( head[1] > 0u )
        answer = CoopArchiveBytes_NewPacked((char const*)item->data + sizeof(head), (int)head[1]);
    ToriRS_IO_ClearItem(item);
    return answer;
}

static enum CoopStatus
status_of(struct ToriRS_IOItem const* item)
{
    if( item->error_code == TORIRS_IO_ERR_NOT_RESIDENT )
        return COOP_NOT_RESIDENT;
    if( item->error_code == TORIRS_IO_ERR_BAD_KEY )
        return COOP_FAILED;
    return item->error_code == 0 && item->data ? COOP_OK : COOP_ABSENT;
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
    if( space == COOP_ARCHIVE_DAT2_PACKED )
        return take_packed(item, status);
    assert(item->kind == (space == COOP_ARCHIVE_DAT2_LISTING ? TORIRS_IOK_REFERENCE_TABLE : TORIRS_IOK_CACHE));
    archive = item->data;
    *status = status_of(item);
    item->data = NULL;
    item->data_size = 0;
    ToriRS_IO_ClearItem(item);
    if( space == COOP_ARCHIVE_DAT2_LISTING )
    {
        /* No worker's task asks for one. */
        assert(lend);
        return *status == COOP_OK ? CoopArchiveBytes_LendListing(archive) : NULL;
    }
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
