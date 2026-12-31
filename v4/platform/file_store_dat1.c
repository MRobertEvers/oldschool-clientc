#include "platform/file_store_dat1.h"

#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "rscache_alloc.h"
#include <sys/stat.h>

#include <assert.h>
#include <dat2disk.h>
#include <rscache.h>
#include <stdio.h>
#include <string.h>

enum
{
    TABLES = RSCACHE_DAT1_DISK_TABLE_MAPS + 1,
    SECTOR = 520,
    SUMS = 9,
    /* A file that is another one now is written behind the rest, and its old bytes stay. With this
     * many it begins anew; a whole cache of 2004 has a tenth. */
    BYTES_MOST = 256 * 1024 * 1024
};

struct FileStoreDat1
{
    char dir[1024];
    FILE* data;
    FILE* index[TABLES];
};

static void
make_directories(char const* dir)
{
    char path[1024];

    snprintf(path, sizeof(path), "%s", dir);
    for( char* at = path + 1; *at; at++ )
        if( *at == '/' )
        {
            *at = '\0';
            (void)mkdir(path, 0755); /* it may be there */
            *at = '/';
        }
    (void)mkdir(path, 0755);
}

static FILE*
open_file(
    struct FileStoreDat1 const* k,
    char const* name,
    bool empty)
{
    char path[1200];
    FILE* file;

    snprintf(path, sizeof(path), "%s/main_file_cache.%s", k->dir, name);
    file = empty ? NULL : fopen(path, "r+b");
    return file ? file : fopen(path, "w+b");
}

static void
close_files(struct FileStoreDat1* k)
{
    if( k->data )
        fclose(k->data);
    for( int i = 0; i < TABLES; i++ )
        if( k->index[i] )
            fclose(k->index[i]);
    k->data = NULL;
    memset(k->index, 0, sizeof(k->index));
}

static bool
open_files(
    struct FileStoreDat1* k,
    bool empty)
{
    static uint8_t const nothing[SECTOR];
    char name[8];
    bool good;

    k->data = open_file(k, "dat", empty);
    good = k->data != NULL;
    for( int i = 0; i < TABLES; i++ )
    {
        snprintf(name, sizeof(name), "idx%d", i);
        k->index[i] = open_file(k, name, empty);
        good = good && k->index[i];
    }
    if( !good || fseek(k->data, 0, SEEK_END) != 0 )
        return false;
    /* An index that says sector 0 means that there is no such file: so nothing lies there. */
    return ftell(k->data) > 0 || fwrite(nothing, sizeof(nothing), 1, k->data) == 1;
}

struct FileStoreDat1*
FileStoreDat1_Open(char const* dir)
{
    struct FileStoreDat1* const k = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*k));

    assert(k);
    assert(dir);
    snprintf(k->dir, sizeof(k->dir), "%s", dir);
    make_directories(dir);
    if( open_files(k, false) && ftell(k->data) <= BYTES_MOST )
        return k;
    close_files(k);
    if( open_files(k, true) )
        return k;
    TORIRS_ERR("torirs4: %s cannot be written in: the server's files are not kept\n", dir);
    FileStoreDat1_Close(k);
    return NULL;
}

void
FileStoreDat1_Close(struct FileStoreDat1* k)
{
    if( !k )
        return;
    close_files(k);
    ToriMem_Free(ToriMem_Net(), k);
}

void
FileStoreDat1_CheckChecksums(
    struct FileStoreDat1* k,
    int32_t const* sums)
{
    int32_t was[SUMS];
    char path[1200];
    FILE* file;
    bool same;

    assert(k);
    assert(sums);
    snprintf(path, sizeof(path), "%s/ondemand.stamp", k->dir); /* v3's */
    file = fopen(path, "rb");
    if( !file )
        return;
    same = fread(was, sizeof(was), 1, file) == 1 && memcmp(was, sums, sizeof(was)) == 0;
    fclose(file);
    if( !same )
        (void)remove(path);
}

char*
FileStoreDat1_ReadFile(
    struct FileStoreDat1* k,
    int table,
    int file,
    struct ToriMem_Group* group,
    int* size)
{
    struct RSCache_Dat2DiskIndexRecord at = { 0 };
    struct RSCache_Dat2DiskArchive raw = { 0 };
    char* bytes = NULL;

    assert(k);
    assert(table >= 0);
    assert(table < TABLES);
    assert(size);
    if( RSCache_Dat2DiskIndexFileReadRecord(k->index[table], file, &at) != 0 || at.length <= 0 )
        return NULL;
    if( RSCache_Dat2DiskDatFileReadArchive(k->data, table, file, at.sector, at.length, &raw) == 0 )
    {
        bytes = ToriMem_Alloc(group, (size_t)raw.data_size);
        assert(bytes);
        memcpy(bytes, raw.data, (size_t)raw.data_size);
        *size = raw.data_size;
    }
    if( raw.data )
        RSCACHE_FREE(raw.data);
    return bytes;
}

void
FileStoreDat1_WriteFile(
    struct FileStoreDat1* k,
    int table,
    int file,
    void const* bytes,
    int size)
{
    struct RSCache_Dat2DiskIndexRecord at = { .idx_file_id = table,
                                              .archive_idx = file,
                                              .length = size };

    assert(k);
    assert(table >= 0);
    assert(table < TABLES);
    assert(bytes);
    assert(size > 0);
    /* The sectors count the tables from 1 on. The index last: a file that was not written to its
     * end is not there. */
    at.sector =
        RSCache_Dat2DiskDat2FileAppendArchive(k->data, table + 1, file, (uint8_t*)bytes, size);
    if( at.sector <= 0 || fflush(k->data) != 0 ||
        RSCache_Dat2DiskIndexFileWriteRecord(k->index[table], file, &at) != 0 ||
        fflush(k->index[table]) != 0 )
        TORIRS_ERR("torirs4: file %d of table %d could not be kept in %s\n", file, table, k->dir);
}
