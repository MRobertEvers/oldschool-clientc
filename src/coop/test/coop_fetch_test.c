/*
 * What the store is given for a key is what the executor reads: every space of
 * keys, over real caches, beside the read a loader's own task makes.
 *
 *   coop_fetch_test <directory of the caches>
 */
#include "coop/bridge/coop_fetch.h"

#include "coop/kinds/coop_archive_bytes.h"
#include "coop/test/coop_test.h"
#include "platform/platform_x_io.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct Lane
{
    struct PlatformX_IO* px;
    struct ToriRS_IOBatch* io;
    struct ToriRS_Task task;
};

static void
process(struct Lane* lane)
{
    PlatformX_IO_Process(lane->px, lane->io);
    assert(!lane->task.io.pending);
}

/* 1: read, and the same either way. 0: there is none, either way. */
static int
same(
    struct Lane* lane,
    uint64_t key)
{
    struct CoopFetchKey square = { 0 };
    enum CoopArchiveSpace const space = CoopArchiveBytes_KeySpace(key);
    int const dat2 = space == COOP_ARCHIVE_DAT2 || space == COOP_ARCHIVE_DAT2_KEYED;
    struct CoopArchiveBytes const* head;
    struct CoopParcel* parcel;
    enum CoopStatus status = COOP_OK;
    struct ToriRS_IOItem* const item = &lane->task.io;
    void* archive;

    lane->io->task = &lane->task;
    if( CoopFetch_NeedsKey(key) )
    {
        CoopFetch_AskKey(lane->io, key);
        process(lane);
        CHECK(CoopFetch_TakeKey(lane->io, &square) == COOP_OK, "the client's own store answers for a key");
    }
    CoopFetch_Ask(lane->io, key, &square);
    process(lane);
    /* Every other one is lent, not copied. */
    parcel = CoopFetch_Take(lane->io, key, (int)(key & 1u), &status);
    if( CoopFetch_NeedsKey(key) && square.known )
        ToriRS_IO_QueueCacheKeyed(lane->io, 0, 0, CoopArchiveBytes_KeyTable(key), CoopArchiveBytes_KeyArchive(key),
            TORIRS_IO_CACHE_DAT2, square.words);
    else
        ToriRS_IO_QueueCache(lane->io, 0, 0, CoopArchiveBytes_KeyTable(key), CoopArchiveBytes_KeyArchive(key),
            dat2 ? TORIRS_IO_CACHE_DAT2 : (int)space);
    process(lane);
    archive = item->data;
    item->data = NULL;
    ToriRS_IO_ClearItem(item);
    CHECK((archive != NULL) == (status == COOP_OK), "there or not, either way");
    if( !archive )
        return 0;
    head = COOP_PARCEL_READ_ROOT(parcel, struct CoopArchiveBytes);
    if( dat2 )
    {
        struct RSCache_Dat2DiskArchive* const want = archive;
        struct RSCache_Dat2DiskArchive const got = CoopArchiveBytes_Archive(parcel, key);

        CHECK(got.data_size == want->data_size && memcmp(got.data, want->data, (size_t)got.data_size) == 0, "the bytes");
        CHECK(got.file_count == want->file_count && got.archive_id == want->archive_id, "its files");
        CHECK(!want->file_ids || memcmp(got.file_ids, want->file_ids, (size_t)got.file_count * sizeof(int)) == 0,
            "their ids");
        RSCache_Dat2DiskArchiveFree(want);
    }
    else
    {
        struct RSCache_Dat1DiskArchive* const want = archive;

        CHECK(head->size == want->data_size && memcmp(CoopArchiveBytes_Data(parcel), want->data, (size_t)head->size) == 0,
            "the bytes");
        CHECK(head->format == (int32_t)want->format && head->file_count == want->file_count, "how they are packed");
        RSCache_Dat1DiskArchiveFree(want);
    }
    CoopParcel_Free(parcel);
    return 1;
}

/* What a table lists: the disk's own table, held once more. */
static void
listing(
    struct Lane* lane,
    struct RSCache_Dat2Disk* disk,
    int table)
{
    struct RSCache_ReferenceTable const* const want =
        RSCache_Dat2DiskReferenceTable(disk, RSCache_Dat2DiskTableId(disk, table));
    uint64_t const key = CoopArchiveBytes_ListingKey(table);
    enum CoopStatus status;
    struct CoopParcel* parcel;

    lane->io->task = &lane->task;
    CoopFetch_Ask(lane->io, key, NULL);
    process(lane);
    parcel = CoopFetch_Take(lane->io, key, 1, &status);
    CHECK(status == COOP_OK && parcel->lent.memory == want, "what a table lists");
    CoopParcel_Free(parcel);
    CHECK(RSCache_ReferenceTableHasArchive(want, 0), "the disk's table outlives the answer");
}

static void
lane_open(struct Lane* lane)
{
    memset(lane, 0, sizeof(*lane));
    lane->px = PlatformX_IO_New();
    lane->io = ToriRS_IOBatch_New();
}

static void
lane_close(struct Lane* lane)
{
    ToriRS_IOBatch_Free(lane->io);
    PlatformX_IO_Free(lane->px);
}

static void
test_dat2(char const* root)
{
    static int const tables[] = { RSCACHE_DAT2_TABLE_ANIMATIONS, RSCACHE_DAT2_TABLE_SKELETONS,
        RSCACHE_DAT2_TABLE_CONFIGS, RSCACHE_DAT2_TABLE_MODELS, RSCACHE_DAT2_TABLE_SPRITES };
    struct Lane lane;
    struct RSCache profile;
    struct RSCache_Dat2Disk* disk;
    char path[1024];
    int read = 0;

    snprintf(path, sizeof(path), "%s/cache.osrs242", root);
    disk = RSCache_Dat2DiskNewFromDirectory(path);
    assert(disk);
    if( !RSCache_ProfileByName("osrs242", &profile) )
        abort();
    RSCache_Dat2DiskSetProfile(disk, &profile);
    lane_open(&lane);
    PlatformX_IO_InitDat2Disk(lane.px, disk);
    for( size_t i = 0; i < sizeof(tables) / sizeof(tables[0]); i++ )
        for( int archive = 0; archive < 60; archive++ )
            read += same(&lane, CoopArchiveBytes_Key(tables[i], archive));
    CHECK(read > 200, "archives of dat2 tables");
    CHECK(!same(&lane, CoopArchiveBytes_Key(RSCACHE_DAT2_TABLE_MODELS, 900000)), "one that is not there");
    listing(&lane, disk, RSCACHE_DAT2_TABLE_MODELS);
    lane_close(&lane);
    RSCache_Dat2DiskFree(disk);
}

static void
test_dat1(char const* root)
{
    struct Lane lane;
    struct RSCache_Dat1Disk* disk;
    char path[1024];
    int const square = RSCache_MapSquareId(50, 50);
    int read = 0;

    snprintf(path, sizeof(path), "%s/cache.rs254_zuk", root);
    disk = RSCache_Dat1DiskNewFromDirectory(path);
    assert(disk);
    lane_open(&lane);
    PlatformX_IO_InitDat1Disk(lane.px, disk);
    for( int table = RSCACHE_DAT1_DISK_TABLE_CONFIGS; table <= RSCACHE_DAT1_DISK_TABLE_ANIMATIONS; table++ )
        for( int archive = 1; archive < 4000; archive++ )
            read += same(&lane, CoopArchiveBytes_SpaceKey(COOP_ARCHIVE_DAT1, table, archive));
    CHECK(read > 4000, "every file of the dat1 tables");
    CHECK(same(&lane, CoopArchiveBytes_SpaceKey(COOP_ARCHIVE_DAT1_TERRAIN, RSCACHE_DAT1_DISK_TABLE_MAPS, square)) == 1,
        "a square's terrain");
    CHECK(same(&lane, CoopArchiveBytes_SpaceKey(COOP_ARCHIVE_DAT1_SCENERY, RSCACHE_DAT1_DISK_TABLE_MAPS, square)) == 1,
        "a square's scenery");
    lane_close(&lane);
    RSCache_Dat1DiskFree(disk);
}

static void
test_keyed(char const* root)
{
    struct Lane lane;
    struct RSCache profile;
    struct RSCache_Dat2Disk* disk;
    struct RSCache_ReferenceTable* table;
    char path[1024];
    int read = 0;

    snprintf(path, sizeof(path), "%s/cache.osrs184", root);
    disk = RSCache_Dat2DiskNewFromDirectory(path);
    assert(disk);
    if( !RSCache_ProfileByName("osrs184", &profile) )
        abort();
    RSCache_Dat2DiskSetProfile(disk, &profile);
    lane_open(&lane);
    PlatformX_IO_InitDat2Disk(lane.px, disk);
    PlatformX_IO_InitCacheId(lane.px, profile.epoch, profile.game, profile.revision, profile.quirks, path);
    table = RSCache_Dat2DiskReferenceTable(disk, RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_MAPS));
    assert(table);
    for( int x = 48; x < 52; x++ )
    {
        char name[16];
        int hash;

        snprintf(name, sizeof(name), "l%d_50", x);
        hash = RSCache_ArchiveNameHashDat2(name);
        for( int archive = 0; archive < table->archive_count; archive++ )
            if( RSCache_ReferenceTableIdentifier(table, archive) == hash )
                read += same(&lane, CoopArchiveBytes_KeyedKey(RSCACHE_DAT2_TABLE_MAPS, archive, x, 50));
    }
    CHECK(read == 4, "locs encrypted with their squares' keys");
    lane_close(&lane);
    RSCache_Dat2DiskFree(disk);
}

int
main(
    int argc,
    char** argv)
{
    char const* const root = argc > 1 ? argv[1] : "..";
    char scratch[] = "/tmp/coop_fetch_XXXXXX";
    uint64_t const key = CoopArchiveBytes_KeyedKey(5, 0x7fffffff, 255, 3);

    CHECK(CoopArchiveBytes_KeyMapX(key) == 255 && CoopArchiveBytes_KeyMapZ(key) == 3 &&
              CoopArchiveBytes_KeyTable(key) == 5 && CoopArchiveBytes_KeyArchive(key) == 0x7fffffff,
        "a key says where it is");
    /* The key store persists what it learns beside the cache: not here. */
    if( !mkdtemp(scratch) )
        abort();
    setenv("TORIRS_DERIVED_DIR", scratch, 1);
    test_dat2(root);
    test_dat1(root);
    test_keyed(root);
    return test_end("coop_fetch");
}
