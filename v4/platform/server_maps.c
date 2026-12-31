#include "platform/server_maps.h"

#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <compression.h>
#include <rscache.h>
#include <string.h>

enum
{
    HEAD = 4 /* the size that it has unpacked */
};

static struct ServerMap*
find_map(
    struct ServerMaps const* g,
    int square,
    bool locs)
{
    for( int i = 0; i < g->count; i++ )
        if( g->maps[i].square == square && g->maps[i].locs == locs )
            return &g->maps[i];
    return NULL;
}

void
ServerMaps_StoreFile(
    struct ServerMaps* g,
    int square,
    bool locs,
    void const* bytes,
    int size)
{
    struct ServerMap* map;

    assert(g);
    assert(size >= 0);
    assert(bytes || size == 0);
    map = find_map(g, square, locs);
    if( !map && g->count == g->capacity )
    {
        g->capacity = g->capacity ? g->capacity * 2 : 32;
        g->maps = ToriMem_Realloc(ToriMem_Net(), g->maps, (size_t)g->capacity * sizeof(*g->maps));
        assert(g->maps);
    }
    if( !map )
    {
        map = &g->maps[g->count++];
        *map = (struct ServerMap){ .square = square, .locs = locs };
    }
    ToriMem_Free(ToriMem_Net(), map->bytes);
    map->bytes = NULL;
    map->size = size;
    if( size == 0 )
        return;
    map->bytes = ToriMem_Alloc(ToriMem_Net(), (size_t)size);
    assert(map->bytes);
    memcpy(map->bytes, bytes, (size_t)size);
}

/* Four bytes with its size, and then as bzip2 without its own head. */
static struct RSCache_Dat1DiskArchive*
unpack_map(struct ServerMap const* map)
{
    uint8_t const* const b = (uint8_t const*)map->bytes;
    struct RSCache_Dat1DiskArchive* archive;
    int size;
    uint8_t* bytes;

    if( map->size < HEAD )
        return NULL;
    size = b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3];
    if( size <= 0 )
        return NULL;
    bytes = RSCACHE_MALLOC((size_t)size);
    assert(bytes);
    if( (int)RSCache_CompressionBzipDecompress(
            bytes, size, (uint8_t*)map->bytes + HEAD, map->size - HEAD) != size )
    {
        TORIRS_ERR(
            "map %d,%d does not unpack to %d bytes\n", map->square >> 8, map->square & 0xff, size);
        RSCACHE_FREE(bytes);
        return NULL;
    }
    archive = RSCACHE_CALLOC(1, sizeof(*archive));
    assert(archive);
    archive->data = (char*)bytes;
    archive->data_size = size;
    archive->table_id = RSCACHE_DAT1_DISK_TABLE_MAPS;
    archive->archive_id = map->square << 1 | map->locs;
    archive->format = RSCACHE_ARCHIVE_FORMAT_DAT;
    return archive;
}

bool
ServerMaps_HasFile(
    struct ServerMaps const* g,
    int square,
    bool locs)
{
    assert(g);
    return find_map(g, square, locs) != NULL;
}

bool
ServerMaps_ReadFile(
    struct ServerMaps const* g,
    int square,
    bool locs,
    struct RSCache_Dat1DiskArchive** archive)
{
    struct ServerMap const* map;

    assert(g);
    assert(archive);
    *archive = NULL;
    map = find_map(g, square, locs);
    if( !map )
        return false;
    *archive = unpack_map(map);
    return true;
}

void
ServerMaps_Free(struct ServerMaps* g)
{
    assert(g);
    for( int i = 0; i < g->count; i++ )
        ToriMem_Free(ToriMem_Net(), g->maps[i].bytes);
    ToriMem_Free(ToriMem_Net(), g->maps);
    memset(g, 0, sizeof(*g));
}
