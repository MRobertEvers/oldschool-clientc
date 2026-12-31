#include "platform/page_cache.h"

#include "mem/torirs_mem.h"
#include <sys/mman.h>
#include <sys/stat.h>

#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#define TABLES 256
#define SECTOR 520
#define SECTOR_DATA 510 /* 512, but for a group whose number needs four bytes */
#define LOOK_PAGES 256  /* at a time */

struct FileMapping
{
    uint8_t const* data; /* NULL: there is none */
    size_t size;
};

struct PageCache
{
    struct FileMapping data;
    struct FileMapping tables[TABLES]; /* where each group is: main_file_cache.idx* */
    size_t page;
};

static struct FileMapping
map_file(
    char const* dir,
    char const* name)
{
    struct FileMapping mapped = { 0 };
    char path[1024];
    struct stat facts;
    void* data;
    int file;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    file = open(path, O_RDONLY);
    if( file < 0 )
        return mapped;
    if( fstat(file, &facts) == 0 && facts.st_size > 0 )
    {
        data = mmap(NULL, (size_t)facts.st_size, PROT_READ, MAP_SHARED, file, 0);
        if( data != MAP_FAILED )
            mapped = (struct FileMapping){ data, (size_t)facts.st_size };
    }
    close(file);
    return mapped;
}

/* The whole pages that hold the bytes [at, at + size). */
static struct FileMapping
find_pages(
    struct PageCache const* m,
    struct FileMapping const* in,
    size_t at,
    size_t size)
{
    size_t const from = at / m->page * m->page;
    size_t const end = at + size < in->size ? at + size : in->size;

    return from < end ? (struct FileMapping){ in->data + from, end - from }
                      : (struct FileMapping){ 0 };
}

static bool
are_pages_resident(
    struct PageCache const* m,
    struct FileMapping pages)
{
    unsigned char is[LOOK_PAGES];

    while( pages.size > 0 )
    {
        size_t const most = LOOK_PAGES * m->page;
        size_t const size = pages.size < most ? pages.size : most;

        /* char on a Mac, unsigned char elsewhere. It cannot say: it is read at once. */
        if( mincore((void*)pages.data, size, (void*)is) != 0 )
            return true;
        for( size_t i = 0; i < (size + m->page - 1) / m->page; i++ )
            if( !(is[i] & 1) )
                return false;
        pages.data += size;
        pages.size -= size;
    }
    return true;
}

/* A group's sectors follow one another, but for a cache that was written to in place: of
 * such a one this may say what is not so, and then it is only read at once. */
static struct FileMapping
find_group_pages(
    struct PageCache const* m,
    int table,
    int group)
{
    struct FileMapping const* const index = &m->tables[table];
    size_t const at = (size_t)group * 6;
    uint8_t const* const entry = index->data + at;
    size_t size;
    size_t sector;

    if( at + 6 > index->size )
        return (struct FileMapping){ 0 };
    size = (size_t)entry[0] << 16 | (size_t)entry[1] << 8 | entry[2];
    sector = (size_t)entry[3] << 16 | (size_t)entry[4] << 8 | entry[5];
    if( size == 0 || sector == 0 )
        return (struct FileMapping){ 0 };
    return find_pages(m, &m->data, sector * SECTOR, (size / SECTOR_DATA + 1) * SECTOR);
}

struct PageCache*
PageCache_New(char const* cache_dir)
{
    struct PageCache* const m = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*m));

    assert(m);
    assert(cache_dir);
    m->page = (size_t)sysconf(_SC_PAGESIZE);
    m->data = map_file(cache_dir, "main_file_cache.dat2");
    for( int table = 0; table < TABLES; table++ )
    {
        char name[64];

        snprintf(name, sizeof(name), "main_file_cache.idx%d", table);
        m->tables[table] = map_file(cache_dir, name);
    }
    if( m->data.data )
        return m;
    PageCache_Free(m);
    return NULL;
}

void
PageCache_Free(struct PageCache* m)
{
    if( !m )
        return;
    for( int table = 0; table < TABLES; table++ )
        if( m->tables[table].data )
            munmap((void*)m->tables[table].data, m->tables[table].size);
    if( m->data.data )
        munmap((void*)m->data.data, m->data.size);
    ToriMem_Free(ToriMem_Process(), m);
}

bool
PageCache_HasGroups(
    struct PageCache const* m,
    int table,
    int first,
    int count)
{
    bool has;

    assert(m);
    assert(table >= 0);
    assert(table < TABLES);
    assert(first >= 0);
    assert(count > 0);
    has = are_pages_resident(
        m, find_pages(m, &m->tables[table], (size_t)first * 6, (size_t)count * 6));
    for( int i = 0; has && i < count; i++ )
        has = are_pages_resident(m, find_group_pages(m, table, first + i));
    return has;
}
