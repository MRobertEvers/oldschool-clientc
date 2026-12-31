#include "platform/web/cache_dat1.h"

#include "io/io_item.h"
#include "log/torirs_log.h"
#include "mem/torimem_rscache.h"
#include "mem/torirs_mem.h"
#include "platform/platform_x_io_jag.h"
#include "platform/server_maps.h"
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
    MAX_FILES = 0x10000,  /* what a request to the server has room for */
    MODELS_ARCHIVE = SUMS /* 225's "models": it stands behind the others in old_server.js */
};

struct CacheDat1
{
    bool has_models_archive;       /* the server is one of 225 */
    struct PlatformXIOJag* models; /* that archive. NULL: it is not here yet, or cannot be read */
    struct ServerMaps server_maps;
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
CacheDat1_New(bool has_models_archive)
{
    struct CacheDat1* const c = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*c));

    assert(c);
    c->has_models_archive = has_models_archive;
    return c;
}

static void
free_version_list(struct CacheDat1* c)
{
    RSCache_MapSquaresFree(c->maps);
    c->maps = NULL;
    PlatformXIOJag_Free(c->models);
    c->models = NULL;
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
    ServerMaps_Free(&c->server_maps);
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
store_models_archive(
    struct CacheDat1* c,
    void const* bytes,
    int size)
{
    free_version_list(c);
    c->list_known = true;
    if( bytes && size > 0 )
        c->models = PlatformXIOJag_New((char*)bytes, size);
    if( !c->models )
        TORIRS_ERR("cache: the server's archive of models cannot be read\n");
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
        request_archive(
            CACHE_DAT1_VERSION_LIST,
            c->has_models_archive ? MODELS_ARCHIVE : RSCACHE_DAT1_CONFIG_VERSION_LIST,
            c->list_sum);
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
    if( c->has_models_archive )
        store_models_archive(c, bytes, size);
    else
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

static bool
is_scenery_read(struct ToriRS_IOItem const* item)
{
    return item->u.cache.flags == TORIRS_IO_CACHE_DAT1_MAP_SCENERY;
}

/* Of 225: all but its other archives. */
static enum CacheDat1Finding
find_in_memory(
    struct CacheDat1* c,
    struct ToriRS_IOItem const* item)
{
    if( item->u.cache.table_id == RSCACHE_DAT1_DISK_TABLE_MAPS )
        return ServerMaps_HasFile(&c->server_maps, item->u.cache.archive_id, is_scenery_read(item))
                   ? CACHE_DAT1_IN_MEMORY
                   : CACHE_DAT1_NOT_YET;
    if( !request_version_list(c) )
        return CACHE_DAT1_NOT_YET;
    return c->models ? CACHE_DAT1_IN_MEMORY : CACHE_DAT1_MISSING;
}

void
CacheDat1_AnswerFromMemory(
    struct CacheDat1* c,
    struct ToriRS_IOItem* item)
{
    int const file = item->u.cache.archive_id;
    struct RSCache_Dat1DiskArchive* archive = NULL;

    assert(c);
    assert(item);
    switch( item->u.cache.table_id )
    {
    case CONFIGS:
        archive = PlatformXIOJag_VersionList(c->models);
        break;
    case RSCACHE_DAT1_DISK_TABLE_MODELS:
        archive = PlatformXIOJag_Model(c->models, file);
        break;
    case RSCACHE_DAT1_DISK_TABLE_ANIMATIONS:
        archive = PlatformXIOJag_AnimBase(c->models, file);
        break;
    case RSCACHE_DAT1_DISK_TABLE_MAPS:
        (void)ServerMaps_ReadFile(&c->server_maps, file, is_scenery_read(item), &archive);
        break;
    default: /* its songs are files of the web server */
        break;
    }
    item->data = archive;
    item->data_size = archive ? (int)sizeof(*archive) : 0;
    item->error_code = archive ? 0 : -1;
}

void
CacheDat1_StoreServerMap(
    struct CacheDat1* c,
    int square,
    bool locs,
    void const* bytes,
    int size)
{
    assert(c);
    if( c->has_models_archive )
        ServerMaps_StoreFile(&c->server_maps, square, locs, bytes, size);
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
    if( c->has_models_archive && (*table != CONFIGS || *file == RSCACHE_DAT1_CONFIG_VERSION_LIST) )
        return find_in_memory(c, item);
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
