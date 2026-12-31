#include "session/map_files.h"

#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"

#include <assert.h>
#include <string.h>

static struct IncomingMapFile*
find_incomplete_file(
    struct MapFiles* m,
    int square,
    bool locs)
{
    for( int i = 0; i < m->count; i++ )
        if( m->files[i].file.square == square && m->files[i].file.locs == locs &&
            !m->files[i].complete )
            return &m->files[i];
    return NULL;
}

static struct IncomingMapFile*
add_file(
    struct MapFiles* m,
    int square,
    bool locs,
    int total)
{
    struct IncomingMapFile* coming;

    if( m->count == m->capacity )
    {
        m->capacity = m->capacity ? m->capacity * 2 : 16;
        m->files =
            ToriMem_Realloc(ToriMem_Net(), m->files, (size_t)m->capacity * sizeof(*m->files));
        assert(m->files);
    }
    coming = &m->files[m->count++];
    *coming = (struct IncomingMapFile){
        .file = { .square = square, .locs = locs, .size = total }
    };
    coming->file.bytes = ToriMem_Calloc(ToriMem_Net(), 1, (size_t)total);
    assert(coming->file.bytes);
    return coming;
}

void
MapFiles_AddPiece(
    struct MapFiles* m,
    int square,
    bool locs,
    int offset,
    int total,
    uint8_t const* bytes,
    int size)
{
    struct IncomingMapFile* coming;

    assert(m);
    assert(bytes || size == 0);
    if( total <= 0 || offset < 0 || size < 0 || offset + size > total )
    {
        TORIRS_ERR(
            "map %d,%d: %d bytes at %d of %d, left out\n",
            square >> 8,
            square & 0xff,
            size,
            offset,
            total);
        return;
    }
    coming = find_incomplete_file(m, square, locs);
    if( !coming )
        coming = add_file(m, square, locs, total);
    if( coming->file.size != total )
        TORIRS_ERR("map %d,%d: it has two sizes\n", square >> 8, square & 0xff);
    else if( size > 0 )
        memcpy(coming->file.bytes + offset, bytes, (size_t)size);
}

void
MapFiles_MarkComplete(
    struct MapFiles* m,
    int square,
    bool locs)
{
    struct IncomingMapFile* coming;

    assert(m);
    coming = find_incomplete_file(m, square, locs);
    if( coming )
        coming->complete = true;
}

static void
remove_file(
    struct MapFiles* m,
    int at)
{
    m->files[at] = m->files[--m->count];
}

bool
MapFiles_TakeComplete(
    struct MapFiles* m,
    struct MapFile* file)
{
    assert(m);
    assert(file);
    for( int i = 0; i < m->count; i++ )
        if( m->files[i].complete )
        {
            *file = m->files[i].file;
            remove_file(m, i);
            return true;
        }
    return false;
}

void
MapFiles_Clear(struct MapFiles* m)
{
    assert(m);
    for( int i = 0; i < m->count; i++ )
        ToriMem_Free(ToriMem_Net(), m->files[i].file.bytes);
    ToriMem_Free(ToriMem_Net(), m->files);
    memset(m, 0, sizeof(*m));
}
