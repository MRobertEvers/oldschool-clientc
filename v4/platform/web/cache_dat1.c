#include "platform/web/cache_dat1.h"

#include "io/io_item.h"
#include "log/torirs_log.h"
#include "mem/torimem_rscache.h"
#include "mem/torirs_mem.h"
#include "platform/web/browser_reads.h"
#include <datatypes/mapsquares.h>
#include <rscache_alloc.h>

#include <assert.h>
#include <filelist.h>
#include <rscache.h>
#include <string.h>

enum
{
    CONFIGS = RSCACHE_DAT1_DISK_TABLE_CONFIGS, /* the table of the archives */
    SUMS = 9,                                  /* its file 0, which no cache has, is their sums */
    TABLES = RSCACHE_DAT1_DISK_TABLE_MAPS + 1,
    MAX_FILES = 0x10000 /* what a request to the server has room for */
};

struct CacheDat1
{
    uint32_t sum[SUMS];
    bool sums_known;
    bool checksums_are_requested;
    bool list_is_requested;
    bool list_known;
    uint32_t list_sum;               /* the one that is known */
    struct RSCache_MapSquares* maps; /* NULL: the server has none */
    uint32_t* file_sum[TABLES];
    int file_sum_count[TABLES];
};

struct CacheDat1*
CacheDat1_New(void)
{
    struct CacheDat1* const c = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*c));

    assert(c);
    return c;
}

static void
free_version_list(struct CacheDat1* c)
{
    RSCache_MapSquaresFree(c->maps);
    c->maps = NULL;
    for( int i = 0; i < TABLES; i++ )
    {
        ToriMem_Free(ToriMem_Net(), c->file_sum[i]);
        c->file_sum[i] = NULL;
        c->file_sum_count[i] = 0;
    }
    c->list_known = false;
}

void
CacheDat1_Free(struct CacheDat1* c)
{
    if( !c )
        return;
    free_version_list(c);
    ToriMem_Free(ToriMem_Net(), c);
}

static void
request_archive(
    int number,
    int file,
    uint32_t sum)
{
    BrowserReads_StartGroups(number, CONFIGS, &file, &sum, 1, BROWSER_GROUPS_READ);
}

/* ---- the sums ---- */

static uint32_t
read_u32(uint8_t const* at)
{
    return (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

static void
store_checksums(
    struct CacheDat1* c,
    uint8_t const* bytes,
    int size)
{
    if( !bytes || size < SUMS * 4 )
    {
        TORIRS_ERR("cache: the server's list of sums cannot be read\n");
        return;
    }
    for( int i = 0; i < SUMS; i++ )
        c->sum[i] = read_u32(bytes + 4 * i);
    c->sums_known = true;
    /* It has packed its content anew. */
    if( c->list_known && c->list_sum != c->sum[RSCACHE_DAT1_CONFIG_VERSION_LIST] )
        free_version_list(c);
}

static bool
request_checksums(struct CacheDat1* c)
{
    if( !c->sums_known && !c->checksums_are_requested )
    {
        c->checksums_are_requested = true;
        request_archive(CACHE_DAT1_SUMS, 0, 0);
    }
    return c->sums_known;
}

/* ---- the version list ---- */

static void
read_file_sums(
    struct CacheDat1* c,
    struct RSCache_FileListDat* files)
{
    static char const* const k_names[TABLES] = {
        NULL, "model_crc", "anim_crc", "midi_crc", "map_crc"
    };

    for( int table = 1; table < TABLES; table++ )
    {
        int const at = RSCache_FileListDatFindFileByName(files, k_names[table]);
        int const count = at >= 0 ? files->file_sizes[at] / 4 : 0;

        if( count == 0 )
            continue;
        c->file_sum[table] =
            ToriMem_Alloc(ToriMem_Net(), (size_t)count * sizeof(*c->file_sum[table]));
        assert(c->file_sum[table]);
        c->file_sum_count[table] = count;
        for( int i = 0; i < count; i++ )
            c->file_sum[table][i] = read_u32((uint8_t const*)files->files[at] + 4 * i);
    }
}

static void
store_version_list(
    struct CacheDat1* c,
    void const* bytes,
    int size)
{
    struct RSCache_FileListDat* const files =
        bytes && size > 0 ? RSCache_FileListDatNewFromDecode((char*)bytes, size) : NULL;
    int const at = files ? RSCache_FileListDatFindFileByName(files, "map_index") : -1;

    free_version_list(c);
    c->list_known = true;
    if( at >= 0 )
        c->maps = RSCache_MapSquaresNewDecode(files->files[at], files->file_sizes[at]);
    else
        TORIRS_ERR("cache: the server's version list has no maps\n");
    if( files )
        read_file_sums(c, files);
    RSCache_FileListDatFree(files);
}

static bool
request_version_list(struct CacheDat1* c)
{
    if( !c->list_known && !c->list_is_requested && request_checksums(c) )
    {
        c->list_is_requested = true;
        c->list_sum = c->sum[RSCACHE_DAT1_CONFIG_VERSION_LIST];
        request_archive(CACHE_DAT1_VERSION_LIST, RSCACHE_DAT1_CONFIG_VERSION_LIST, c->list_sum);
    }
    return c->list_known;
}

void
CacheDat1_HandleListAnswer(
    struct CacheDat1* c,
    int number,
    void const* bytes,
    int size)
{
    assert(c);
    if( number == CACHE_DAT1_SUMS )
    {
        c->checksums_are_requested = false;
        store_checksums(c, bytes, size);
        return;
    }
    assert(number == CACHE_DAT1_VERSION_LIST);
    c->list_is_requested = false;
    store_version_list(c, bytes, size);
}

/* ---- reads ---- */

/* -1: the server has none. */
static int
find_map_file(
    struct CacheDat1 const* c,
    int square,
    bool locs)
{
    for( int i = 0; c->maps && i < c->maps->squares_count; i++ )
        if( c->maps->squares[i].map_id == square )
            return locs ? c->maps->squares[i].loc_archive_id
                        : c->maps->squares[i].terrain_archive_id;
    return -1;
}

enum CacheDat1Finding
CacheDat1_FindFile(
    struct CacheDat1* c,
    struct ToriRS_IOItem const* item,
    int* table,
    int* file,
    uint32_t* sum)
{
    int const how = item->u.cache.flags;

    assert(c);
    assert(item);
    assert(table);
    assert(file);
    assert(sum);
    *table = item->u.cache.table_id;
    *file = item->u.cache.archive_id;
    *sum = 0;
    if( *table == CONFIGS )
    {
        if( *file < 0 || *file >= SUMS )
            return CACHE_DAT1_MISSING;
        if( *file == 0 ) /* always the server's: with an old one it lets nobody in */
            return CACHE_DAT1_FILE;
        if( !request_checksums(c) )
            return CACHE_DAT1_NOT_YET;
        *sum = c->sum[*file];
        return CACHE_DAT1_FILE;
    }
    if( *table < 0 || *table >= TABLES )
        return CACHE_DAT1_MISSING;
    if( !request_version_list(c) )
        return CACHE_DAT1_NOT_YET;
    if( how == TORIRS_IO_CACHE_DAT1_MAP_TERRAIN || how == TORIRS_IO_CACHE_DAT1_MAP_SCENERY )
        *file = find_map_file(c, *file, how == TORIRS_IO_CACHE_DAT1_MAP_SCENERY);
    if( *file < 0 || *file >= MAX_FILES )
        return CACHE_DAT1_MISSING;
    if( *file < c->file_sum_count[*table] )
        *sum = c->file_sum[*table][*file];
    return CACHE_DAT1_FILE;
}

void
CacheDat1_AnswerRead(
    struct CacheDat1* c,
    struct ToriRS_IOItem* item,
    void const* bytes,
    int size)
{
    bool const is_archive = item->u.cache.table_id == CONFIGS;
    struct RSCache_Dat2DiskArchive raw = { .data_size = size };
    struct RSCache_Dat1DiskArchive* archive;
    uint32_t sum;
    int table;
    int file;

    assert(c);
    assert(bytes);
    assert(size > 0);
    (void)CacheDat1_FindFile(c, item, &table, &file, &sum);
    if( is_archive && file == 0 )
        store_checksums(c, bytes, size);
    raw.data = ToriMem_MemdupIntoRSCache(bytes, (size_t)size);
    if( !is_archive && !RSCache_ArchiveDecompressDat(&raw, RSCACHE_ARCHIVE_FORMAT_DAT) )
    {
        TORIRS_ERR("cache: file %d of table %d does not unpack\n", file, table);
        RSCACHE_FREE(raw.data);
        item->error_code = -1;
        return;
    }
    archive = RSCACHE_CALLOC(1, sizeof(*archive));
    assert(archive);
    archive->data = raw.data;
    archive->data_size = raw.data_size;
    archive->table_id = table;
    archive->archive_id = file;
    archive->format =
        is_archive ? RSCACHE_ARCHIVE_FORMAT_DAT_MULTIFILE : RSCACHE_ARCHIVE_FORMAT_DAT;
    item->data = archive;
    item->data_size = sizeof(*archive);
}
