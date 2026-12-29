/*
 * What the store is given for a key is what the executor reads: every space of
 * keys, over real caches, beside the read a loader's own task makes.
 *
 *   task_fetch_test <directory of the caches>
 */
#include "task/workers/task_fetch.h"

#include "task/kinds/task_archive_bytes.h"
#include "task/kinds/task_archive_unpack.h"
#include "task/test/task_test.h"
#include "platform/platform_x_io.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct Lane
{
    struct RSCache_Dat2Disk* disk;
    struct PlatformX_IO* px;
    struct ToriRS_Pass* pass;
    struct ToriRS_IOAsk ask;
};

static void
process(struct Lane* lane)
{
    PlatformX_IO_Process(lane->px, lane->pass->door);
    ToriRS_IO_Sent(lane->pass->door);
    assert(!lane->ask.item.pending);
}

/* What the store's reader makes of a stored group, all of it at once. */
static struct TaskParcel*
unpack(struct TaskParcel* stored)
{
    struct TaskArchiveUnpackState state = { 0 };
    struct TaskSealed sealed = { .in = stored, .state = &state, .work = RSCACHE_UNPACK_ALL };
    enum ToriRS_TaskStep const step = TaskArchiveUnpack_Begin(&sealed);

    CHECK((step == TORIRS_STEP_DONE) == (sealed.emit != NULL), "an archive, or none");
    TaskArchiveUnpack_Free(&state);
    TaskParcel_Free(stored);
    return sealed.emit;
}

/* 1: read, and what the library itself loads. 0: there is none, either way. */
static int
same_dat2(
    struct Lane* lane,
    uint64_t key)
{
    struct TaskFetchKey square = { 0 };
    int const table = RSCache_Dat2DiskTableId(lane->disk, TaskArchiveBytes_KeyTable(key));
    struct RSCache_Dat2DiskArchive* want;
    struct RSCache_Dat2DiskArchive got;
    struct TaskParcel* parcel;
    enum TaskStatus status = TASK_OK;

    if( TaskFetch_NeedsKey(key) )
    {
        TaskFetch_AskKey(lane->pass->door, &lane->ask, key);
        process(lane);
        CHECK(TaskFetch_TakeKey(&lane->ask, &square) == TASK_OK, "the client's own store answers for a key");
    }
    TaskFetch_Ask(lane->pass->door, &lane->ask, key);
    process(lane);
    parcel = TaskFetch_Take(&lane->ask, key, &square, &status);
    want = RSCache_Dat2DiskArchiveNewLoadDecrypted(
        lane->disk, table, TaskArchiveBytes_KeyArchive(key), square.known ? (uint32_t*)square.words : NULL);
    CHECK((want != NULL) == (status == TASK_OK), "there or not, either way");
    if( !want )
        return 0;
    if( !RSCache_Dat2DiskArchiveInitMetadata(lane->disk, want) )
        abort();
    /* Every other one crosses to another thread. */
    if( key & 1u )
        parcel = TaskArchiveBytes_Crossing(parcel);
    parcel = unpack(parcel);
    if( key & 2u )
        parcel = TaskArchiveBytes_Crossing(parcel);
    got = TaskArchiveBytes_Archive(parcel, key);
    CHECK(got.data_size == want->data_size && memcmp(got.data, want->data, (size_t)got.data_size) == 0, "the bytes");
    CHECK(got.file_count == want->file_count && got.revision == want->revision, "its files");
    CHECK(!want->file_ids || memcmp(got.file_ids, want->file_ids, (size_t)got.file_count * sizeof(int)) == 0,
        "their ids");
    RSCache_Dat2DiskArchiveFree(want);
    TaskParcel_Free(parcel);
    return 1;
}

static int
same_dat1(
    struct Lane* lane,
    uint64_t key)
{
    struct TaskFetchKey const none = { 0 };
    struct ToriRS_IOItem* const item = &lane->ask.item;
    struct RSCache_Dat1DiskArchive* want;
    struct TaskArchiveBytes const* head;
    struct TaskParcel* parcel;
    enum TaskStatus status = TASK_OK;

    TaskFetch_Ask(lane->pass->door, &lane->ask, key);
    process(lane);
    parcel = TaskFetch_Take(&lane->ask, key, &none, &status);
    ToriRS_IO_QueueCache(lane->pass->door, &lane->ask, 0, TaskArchiveBytes_KeyTable(key), TaskArchiveBytes_KeyArchive(key),
        (int)TaskArchiveBytes_KeySpace(key));
    process(lane);
    want = item->data;
    item->data = NULL;
    ToriRS_IO_ClearItem(item);
    CHECK((want != NULL) == (status == TASK_OK), "there or not, either way");
    if( !want )
        return 0;
    if( key & 1u )
        parcel = TaskArchiveBytes_Crossing(parcel);
    head = TASK_PARCEL_READ_ROOT(parcel, struct TaskArchiveBytes);
    CHECK(head->size == want->data_size && memcmp(TaskArchiveBytes_Data(parcel), want->data, (size_t)head->size) == 0,
        "the bytes");
    CHECK(head->format == (int32_t)want->format && head->file_count == want->file_count, "how they are packed");
    RSCache_Dat1DiskArchiveFree(want);
    TaskParcel_Free(parcel);
    return 1;
}

static int
same(
    struct Lane* lane,
    uint64_t key)
{
    return TaskArchiveBytes_KeyUnpacks(key) ? same_dat2(lane, key) : same_dat1(lane, key);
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
    uint64_t const key = TaskArchiveBytes_ListingKey(table);
    enum TaskStatus status;
    struct TaskParcel* parcel;

    TaskFetch_Ask(lane->pass->door, &lane->ask, key);
    process(lane);
    parcel = TaskFetch_Take(&lane->ask, key, &(struct TaskFetchKey){ 0 }, &status);
    CHECK(status == TASK_OK && parcel->lent.memory == want, "what a table lists");
    TaskParcel_Free(parcel);
    CHECK(RSCache_ReferenceTableHasArchive(want, 0), "the disk's table outlives the answer");
}

static void
lane_open(struct Lane* lane)
{
    memset(lane, 0, sizeof(*lane));
    lane->px = PlatformX_IO_New();
    lane->pass = ToriRS_Pass_New();
}

static void
lane_close(struct Lane* lane)
{
    ToriRS_Pass_Free(lane->pass);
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
    lane.disk = disk;
    for( size_t i = 0; i < sizeof(tables) / sizeof(tables[0]); i++ )
        for( int archive = 0; archive < 60; archive++ )
            read += same(&lane, TaskArchiveBytes_Key(tables[i], archive));
    CHECK(read > 200, "archives of dat2 tables");
    CHECK(!same(&lane, TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_MODELS, 900000)), "one that is not there");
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
            read += same(&lane, TaskArchiveBytes_SpaceKey(TASK_ARCHIVE_DAT1, table, archive));
    CHECK(read > 4000, "every file of the dat1 tables");
    CHECK(same(&lane, TaskArchiveBytes_SpaceKey(TASK_ARCHIVE_DAT1_TERRAIN, RSCACHE_DAT1_DISK_TABLE_MAPS, square)) == 1,
        "a square's terrain");
    CHECK(same(&lane, TaskArchiveBytes_SpaceKey(TASK_ARCHIVE_DAT1_SCENERY, RSCACHE_DAT1_DISK_TABLE_MAPS, square)) == 1,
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
    lane.disk = disk;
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
                read += same(&lane, TaskArchiveBytes_KeyedKey(RSCACHE_DAT2_TABLE_MAPS, archive, x, 50));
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
    char scratch[] = "/tmp/task_fetch_XXXXXX";
    uint64_t const key = TaskArchiveBytes_KeyedKey(5, 0x7fffffff, 255, 3);

    CHECK(TaskArchiveBytes_KeyMapX(key) == 255 && TaskArchiveBytes_KeyMapZ(key) == 3 &&
              TaskArchiveBytes_KeyTable(key) == 5 && TaskArchiveBytes_KeyArchive(key) == 0x7fffffff,
        "a key says where it is");
    /* The key store persists what it learns beside the cache: not here. */
    if( !mkdtemp(scratch) )
        abort();
    setenv("TORIRS_DERIVED_DIR", scratch, 1);
    test_dat2(root);
    test_dat1(root);
    test_keyed(root);
    return test_end("task_fetch");
}
