/* A cache table held in memory as raw containers: see dat2_resident.h. */
#include "engine/dat2/dat2_resident.h"
#include "perf/long_frame.h"

#include "mem/torimem_rscache.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

struct Dat2ResidentTable*
Dat2Resident_New(
    int table_id,
    int id_count)
{
    struct Dat2ResidentTable* table;

    assert(table_id >= 0);
    assert(id_count >= 0);
    table = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*table));
    assert(table);
    table->table_id = table_id;
    table->id_count = id_count;
    if( id_count > 0 )
    {
        table->bytes = ToriMem_Calloc(ToriMem_Assets(), (size_t)id_count, sizeof(*table->bytes));
        assert(table->bytes);
        table->sizes = ToriMem_Calloc(ToriMem_Assets(), (size_t)id_count, sizeof(*table->sizes));
        assert(table->sizes);
    }
    return table;
}

void
Dat2Resident_Free(struct Dat2ResidentTable* table)
{
    if( !table )
        return;
    for( int i = 0; i < table->block_count; i++ )
        ToriMem_Free(ToriMem_Assets(), table->blocks[i]);
    ToriMem_Free(ToriMem_Assets(), table->blocks);
    ToriMem_Free(ToriMem_Assets(), table->bytes);
    ToriMem_Free(ToriMem_Assets(), table->sizes);
    ToriMem_Free(ToriMem_Assets(), table);
}

int
Dat2Resident_AddGather(
    struct Dat2ResidentTable* table,
    int first_id,
    void const* answer,
    int answer_size)
{
    uint8_t const* in = answer;
    uint32_t count;
    size_t header;
    size_t body = 0;
    size_t at;
    uint8_t* block;
    int held = 0;

    assert(table);
    assert(answer);
    assert(first_id >= 0);
    assert(answer_size >= 4);
    memcpy(&count, in, 4);
    header = 4u + 4u * (size_t)count;
    assert((size_t)answer_size >= header);
    for( uint32_t i = 0; i < count; i++ )
    {
        uint32_t size;
        memcpy(&size, in + 4 + 4 * i, 4);
        body += size;
    }
    assert(header + body == (size_t)answer_size);
    (void)answer_size;
    if( body == 0 )
        return 0;

    block = ToriMem_Alloc(ToriMem_Assets(), body);
    assert(block);
    memcpy(block, in + header, body);
    if( table->block_count == table->block_cap )
    {
        table->block_cap = table->block_cap ? table->block_cap * 2 : 16;
        table->blocks = ToriMem_Realloc(
            ToriMem_Assets(), table->blocks, (size_t)table->block_cap * sizeof(*table->blocks));
        assert(table->blocks);
    }
    table->blocks[table->block_count++] = block;

    at = 0;
    for( uint32_t i = 0; i < count; i++ )
    {
        uint32_t size;
        int const id = first_id + (int)i;
        memcpy(&size, in + 4 + 4 * i, 4);
        if( size > 0 && id < table->id_count && !table->bytes[id] )
        {
            table->bytes[id] = block + at;
            table->sizes[id] = size;
            table->held_bytes += size;
            table->held_groups++;
            held++;
        }
        at += size;
    }
    return held;
}

void
Dat2Resident_Forget(
    struct Dat2ResidentTable* table,
    int id)
{
    assert(table);
    if( id < 0 || id >= table->id_count || !table->bytes[id] )
        return;
    table->held_bytes -= table->sizes[id];
    table->held_groups--;
    table->bytes[id] = NULL;
    table->sizes[id] = 0;
}

bool
Dat2Resident_Has(
    struct Dat2ResidentTable const* table,
    int id)
{
    assert(table);
    return id >= 0 && id < table->id_count && table->bytes[id] != NULL;
}

struct RSCache_Dat2DiskArchive*
Dat2Resident_Decode(
    struct Dat2ResidentTable const* table,
    int id,
    struct RSCache_ReferenceTable* listing)
{
    struct RSCache_Dat2DiskArchive* archive;

    assert(table);
    assert(listing);
    if( !Dat2Resident_Has(table, id) )
        return NULL;

    /* The decode works in place and replaces `data` with the decompressed
     * buffer, so it gets a copy it owns (as ToriRS_WebApi_ArchiveDecode). */
    archive = RSCACHE_CALLOC(1, sizeof(*archive));
    assert(archive);
    archive->data = RSCACHE_MALLOC((size_t)table->sizes[id]);
    assert(archive->data);
    memcpy(archive->data, table->bytes[id], table->sizes[id]);
    archive->data_size = (int)table->sizes[id];
    archive->table_id = table->table_id;
    archive->archive_id = id;
    uint64_t const lf_t0 = LongFrame_Now();
    if( !RSCache_ArchiveDecryptDecompress(archive, NULL) ||
        !RSCache_Dat2DiskArchiveInitMetadataFromTable(listing, archive) )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }
    LongFrame_ArchiveResident((uint64_t)archive->data_size, lf_t0);
    return archive;
}

size_t
Dat2Resident_Bytes(struct Dat2ResidentTable const* table)
{
    size_t bytes;

    assert(table);
    bytes = sizeof(*table) + table->held_bytes;
    bytes += (size_t)table->id_count * (sizeof(*table->bytes) + sizeof(*table->sizes));
    bytes += (size_t)table->block_cap * sizeof(*table->blocks);
    return bytes;
}
