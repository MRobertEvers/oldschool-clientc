#include "reference_table.h"
#include "rscache_alloc.h"

#include "rsbuffer.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define FLAG_IDENTIFIERS RSCACHE_REFTABLE_FLAG_IDENTIFIERS
#define FLAG_WHIRLPOOL RSCACHE_REFTABLE_FLAG_WHIRLPOOL
#define FLAG_SIZES RSCACHE_REFTABLE_FLAG_SIZES
#define FLAG_HASH RSCACHE_REFTABLE_FLAG_HASH

/* The table decoded into the expanded form, which RSCache_ReferenceTableNewDecode
 * then packs. */
static struct RSCache_ReferenceTable*
reftable_decode_expanded(
    char* data,
    int data_size)
{
    struct RSCache_ReferenceTable* table = RSCACHE_MALLOC(sizeof(struct RSCache_ReferenceTable));
    assert(table);
    memset(table, 0, sizeof(struct RSCache_ReferenceTable));

    struct RSCache_Buffer buffer = { .data = (uint8_t*)data, .position = 0, .size = (uint32_t)data_size };

    table->format = g1(&buffer);
    if( table->format < 5 || table->format > 7 )
    {
        RSCACHE_FREE(table);
        return NULL;
    }

    if( table->format >= 6 )
        table->version = g4_1234(&buffer);

    table->flags = g1(&buffer);

    int id_count;
    if( table->format >= 7 )
        id_count = gsmart2or4_assert(&buffer);
    else
        id_count = g2_12(&buffer);

    int* ids = RSCACHE_MALLOC((id_count > 0 ? (size_t)id_count : 1u) * sizeof(int));
    assert(ids);

    table->ids = ids;
    table->id_count = id_count;

    int accumulator = 0;
    int max_id = -1;
    for( int i = 0; i < id_count; i++ )
    {
        int delta = table->format >= 7 ? gsmart2or4_assert(&buffer) : g2_12(&buffer);
        ids[i] = accumulator += delta;
        if( ids[i] > max_id )
            max_id = ids[i];
    }
    max_id++;

    table->archives = RSCACHE_CALLOC(max_id > 0 ? (size_t)max_id : 1u, sizeof(struct RSCache_ReferenceTableArchive));
    assert(table->archives);
    table->archive_count = max_id;

    /* Absent is the zero bit, so the holes need no pass of their own. */
    for( int i = 0; i < id_count; i++ )
        RSCache_ReferenceTableSetHasArchive(table, ids[i], true);

    if( (table->flags & FLAG_IDENTIFIERS) != 0 )
    {
        for( int i = 0; i < id_count; i++ )
            RSCache_ReferenceTableSetIdentifier(table, ids[i], g4_1234(&buffer));
    }

    for( int i = 0; i < id_count; i++ )
        table->archives[ids[i]].crc = g4_1234(&buffer);

    /* Whirlpool digests sit between the CRCs and the sizes. No cache in this repo
     * sets the flag (verified across all seven), so this branch was previously
     * absent — which would have silently misread every field after it for a cache
     * that did set it.
     *
     * The first slot request allocates the whole pool, indexed by archive id.
     * A sparse table pays 64 bytes for each of its holes that way, which is a
     * bad trade only for a cache that sets this flag -- and none does. */
    if( (table->flags & FLAG_WHIRLPOOL) != 0 )
    {
        for( int i = 0; i < id_count; i++ )
        {
            gdata(
                &buffer,
                (char*)RSCache_ReferenceTableWhirlpoolSlot(table, ids[i]),
                RSCACHE_REFTABLE_WHIRLPOOL_BYTES,
                RSCACHE_REFTABLE_WHIRLPOOL_BYTES);
        }
    }

    if( (table->flags & FLAG_SIZES) != 0 )
    {
        for( int i = 0; i < id_count; i++ )
        {
            int compressed = g4_1234(&buffer);
            int uncompressed = g4_1234(&buffer);
            RSCache_ReferenceTableSetSizes(table, ids[i], compressed, uncompressed);
        }
    }

    for( int i = 0; i < id_count; i++ )
        table->archives[ids[i]].version = g4_1234(&buffer);

    uint64_t total_children = 0;
    for( int i = 0; i < id_count; i++ )
    {
        int child_count = table->format >= 7 ? gsmart2or4_assert(&buffer) : g2_12(&buffer);
        table->archives[ids[i]].children.count = child_count;
        total_children += (uint64_t)child_count;
    }

    /* Every child costs at least one delta byte in the stream, so a sum past
     * the container is a malformed table — and on a 32-bit size_t the multiply
     * below could wrap and undersize the pool. */
    if( total_children > (uint64_t)buffer.size )
    {
        RSCache_ReferenceTableFree(table);
        return NULL;
    }

    /*
     * The child ids are read twice. The first pass stores nothing; it only asks,
     * per archive, whether the ids come out 0,1,2,... — 45% of the children in a
     * shipped cache are numbered exactly that way, and for those the array only
     * repeats what the index already says.
     *
     * Asking before allocating, rather than decoding and compacting after, is
     * what makes the saving real: the peak is what the memory budget is measured
     * against, and a compaction would have paid the full size first.
     */
    unsigned char* identity_bits = NULL;
    uint64_t stored_children = 0;
    uint32_t child_ids_position = buffer.position;

    if( total_children > 0 )
    {
        identity_bits = RSCACHE_CALLOC(((size_t)id_count + 7) / 8, 1);
        assert(identity_bits);

        for( int i = 0; i < id_count; i++ )
        {
            int child_count = table->archives[ids[i]].children.count;
            bool identity = true;

            accumulator = 0;
            for( int j = 0; j < child_count; j++ )
            {
                int delta = table->format >= 7 ? gsmart2or4_assert(&buffer) : g2_12(&buffer);
                accumulator += delta;
                if( accumulator != j )
                    identity = false;
            }

            if( child_count > 0 && identity )
                identity_bits[i >> 3] |= (unsigned char)(1 << (i & 7));
            else
                stored_children += (uint64_t)child_count;
        }

        buffer.position = child_ids_position;
    }

    if( stored_children > 0 )
    {
        /* Zeroed rather than malloc'd: a table that declares more children than
         * its remaining bytes can supply leaves the tail of the pool unwritten,
         * and the encoder would hand those ids straight back out. */
        table->children_pool = RSCACHE_CALLOC(
            (size_t)stored_children, sizeof(struct RSCache_ReferenceTableArchiveFile));
        assert(table->children_pool);
    }
    table->children_pool_count = (size_t)stored_children;

    /* Only a table with identifiers has anything to put here; the rest leave it
     * NULL and every reader takes that as "unnamed". Sized to every child and
     * not just the stored ones: an identity run holds no ids and still names
     * each of its files, so the two pools no longer share offsets. */
    if( total_children > 0 && (table->flags & FLAG_IDENTIFIERS) != 0 )
    {
        table->children_name_hash_pool =
            RSCACHE_CALLOC((size_t)total_children, sizeof(int));
        assert(table->children_name_hash_pool);
        table->children_name_hash_pool_count = (size_t)total_children;
    }

    size_t pool_used = 0;
    size_t hashes_used = 0;
    for( int i = 0; i < id_count; i++ )
    {
        int id = ids[i];
        int child_count = table->archives[id].children.count;

        if( child_count <= 0 )
            continue;

        if( table->children_name_hash_pool )
            table->archives[id].children.name_hashes =
                table->children_name_hash_pool + hashes_used;
        hashes_used += (size_t)child_count;

        /* An identity run is left with `files` NULL, which is what says it is
         * one; it gets no slice of the id pool, which was not sized for it. */
        if( (identity_bits[i >> 3] & (1 << (i & 7))) != 0 )
            continue;

        table->archives[id].children.files = table->children_pool + pool_used;
        pool_used += (size_t)child_count;
    }

    for( int i = 0; i < id_count; i++ )
    {
        int id = ids[i];
        struct RSCache_ReferenceTableArchiveFile* files =
            table->archives[id].children.files;

        accumulator = 0;
        for( int j = 0; j < table->archives[id].children.count; j++ )
        {
            int delta = table->format >= 7 ? gsmart2or4_assert(&buffer) : g2_12(&buffer);
            accumulator += delta;
            /* An identity run is walked again only to carry the cursor past it. */
            if( files )
                files[j].id = accumulator;
        }
    }

    RSCACHE_FREE(identity_bits);

    if( (table->flags & FLAG_IDENTIFIERS) != 0 )
    {
        for( int i = 0; i < id_count; i++ )
        {
            int id = ids[i];
            for( int j = 0; j < table->archives[id].children.count; j++ )
                table->archives[id].children.name_hashes[j] = g4_1234(&buffer);
        }
    }

    return table;
}

struct RSCache_ReferenceTable*
RSCache_ReferenceTableNewDecode(
    char* data,
    int data_size)
{
    struct RSCache_ReferenceTable* table = reftable_decode_expanded(data, data_size);

    /* null-sentinel: a malformed table decodes to nothing */
    if( !table )
        return NULL;
    RSCache_ReferenceTablePack(table);
    return table;
}

uint32_t
RSCache_ReferenceTableEncodeBound(const struct RSCache_ReferenceTable* table)
{
    assert(table);

    /* Per-archive worst case: identifier 4 + crc 4 + whirlpool 64 + sizes 8 +
     * version 4 + child count 4 (usmart) = 88, plus 8 per child (delta + name
     * hash). Plus the fixed header. */
    uint32_t total = 16;
    total += (uint32_t)table->id_count * 4u; /* id deltas */
    total += (uint32_t)table->id_count * 88u;

    for( int i = 0; i < table->id_count; i++ )
    {
        int id = table->ids[i];
        if( id >= 0 && id < table->archive_count )
            total += (uint32_t)RSCache_ReferenceTableChildCount(table, id) * 8u;
    }

    return total;
}

uint32_t
RSCache_ReferenceTableEncode(
    const struct RSCache_ReferenceTable* table,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(table);
    assert(out);
    if( table->format < 5 || table->format > 7 )
        return 0;
    if( table->id_count > 0 && !table->ids )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    /* Format 7 widened every count and delta from u16 to usmart. */
    bool smart = table->format >= 7;
#define REFTABLE_PCOUNT(value)                                                                     \
    do                                                                                             \
    {                                                                                              \
        if( smart )                                                                                \
            psmart2or4(&buffer, (value));                                                             \
        else                                                                                       \
            p2_12(&buffer, (value));                                                                  \
    } while( 0 )

    p1(&buffer, table->format);
    if( table->format >= 6 )
        p4_1234(&buffer, table->version);
    p1(&buffer, table->flags);

    REFTABLE_PCOUNT(table->id_count);

    /* Ids are stored as deltas from the previous id. */
    int previous = 0;
    for( int i = 0; i < table->id_count; i++ )
    {
        REFTABLE_PCOUNT(table->ids[i] - previous);
        previous = table->ids[i];
    }

    if( (table->flags & FLAG_IDENTIFIERS) != 0 )
    {
        for( int i = 0; i < table->id_count; i++ )
            p4_1234(&buffer, RSCache_ReferenceTableIdentifier(table, table->ids[i]));
    }

    for( int i = 0; i < table->id_count; i++ )
        p4_1234(&buffer, RSCache_ReferenceTableCrc(table, table->ids[i]));

    if( (table->flags & FLAG_WHIRLPOOL) != 0 )
    {
        for( int i = 0; i < table->id_count; i++ )
        {
            const unsigned char* digest =
                RSCache_ReferenceTableWhirlpool(table, table->ids[i]);
            /* The flag promises a digest for every listed archive. */
            assert(digest);
            pdata(&buffer, digest, RSCACHE_REFTABLE_WHIRLPOOL_BYTES);
        }
    }

    if( (table->flags & FLAG_SIZES) != 0 )
    {
        for( int i = 0; i < table->id_count; i++ )
        {
            int id = table->ids[i];
            p4_1234(&buffer, RSCache_ReferenceTableCompressed(table, id));
            p4_1234(&buffer, RSCache_ReferenceTableUncompressed(table, id));
        }
    }

    for( int i = 0; i < table->id_count; i++ )
        p4_1234(&buffer, RSCache_ReferenceTableVersion(table, table->ids[i]));

    for( int i = 0; i < table->id_count; i++ )
        REFTABLE_PCOUNT(RSCache_ReferenceTableChildCount(table, table->ids[i]));

    for( int i = 0; i < table->id_count; i++ )
    {
        int id = table->ids[i];
        int child_previous = 0;
        int child_count = RSCache_ReferenceTableChildCount(table, id);
        for( int j = 0; j < child_count; j++ )
        {
            int child_id = RSCache_ReferenceTableChildId(table, id, j);
            REFTABLE_PCOUNT(child_id - child_previous);
            child_previous = child_id;
        }
    }

    if( (table->flags & FLAG_IDENTIFIERS) != 0 )
    {
        for( int i = 0; i < table->id_count; i++ )
        {
            int id = table->ids[i];
            int child_count = RSCache_ReferenceTableChildCount(table, id);
            for( int j = 0; j < child_count; j++ )
                p4_1234(&buffer, RSCache_ReferenceTableChildNameHash(table, id, j));
        }
    }

#undef REFTABLE_PCOUNT

    return buffer.position;
}

bool
RSCache_ReferenceTableChildrenPooled(
    const struct RSCache_ReferenceTable* table,
    const struct RSCache_ReferenceTableArchiveFile* files)
{
    uintptr_t p;
    uintptr_t base;
    uintptr_t end;

    assert(table);
    /* null-sentinel: NULL is in no pool */
    if( !files || !table->children_pool )
        return false;
    p = (uintptr_t)files;
    base = (uintptr_t)table->children_pool;
    end = (uintptr_t)(table->children_pool + table->children_pool_count);
    return p >= base && p < end;
}

bool
RSCache_ReferenceTableChildNameHashesPooled(
    const struct RSCache_ReferenceTable* table,
    const int* name_hashes)
{
    uintptr_t p;
    uintptr_t base;
    uintptr_t end;

    assert(table);
    /* null-sentinel: NULL is in no pool */
    if( !name_hashes || !table->children_name_hash_pool )
        return false;
    p = (uintptr_t)name_hashes;
    base = (uintptr_t)table->children_name_hash_pool;
    end = (uintptr_t)(table->children_name_hash_pool + table->children_name_hash_pool_count);
    return p >= base && p < end;
}

const unsigned char*
RSCache_ReferenceTableWhirlpool(
    const struct RSCache_ReferenceTable* table,
    int archive_id)
{
    assert(table);
    assert(archive_id >= 0);

    if( table->packed )
    {
        if( !table->packed->whirlpools || !RSCache_ReferenceTableHasArchive(table, archive_id) )
            return NULL;
        return table->packed->whirlpools +
               (size_t)RSCache_ReferenceTableRank(table, archive_id) * RSCACHE_REFTABLE_WHIRLPOOL_BYTES;
    }
    /* "This archive has no digest" is an answer, not a bad argument: every
     * cache in this repo leaves the pool unallocated. */
    if( !table->whirlpools || archive_id >= table->whirlpool_count )
        return NULL;
    return table->whirlpools + (size_t)archive_id * RSCACHE_REFTABLE_WHIRLPOOL_BYTES;
}

unsigned char*
RSCache_ReferenceTableWhirlpoolSlot(
    struct RSCache_ReferenceTable* table,
    int archive_id)
{
    assert(table);
    assert(!table->packed);
    assert(archive_id >= 0);
    assert(archive_id < table->archive_count);

    /* Sized against archive_count on every call, so a table that grew after the
     * pool was made catches up here instead of in the growth code. */
    if( table->whirlpool_count < table->archive_count )
    {
        size_t was = (size_t)table->whirlpool_count * RSCACHE_REFTABLE_WHIRLPOOL_BYTES;
        size_t now = (size_t)table->archive_count * RSCACHE_REFTABLE_WHIRLPOOL_BYTES;
        unsigned char* grown = RSCACHE_REALLOC(table->whirlpools, now);
        assert(grown);
        memset(grown + was, 0, now - was);
        table->whirlpools = grown;
        table->whirlpool_count = table->archive_count;
    }
    return table->whirlpools + (size_t)archive_id * RSCACHE_REFTABLE_WHIRLPOOL_BYTES;
}

void
RSCache_ReferenceTableSetHasArchive(
    struct RSCache_ReferenceTable* table,
    int archive_id,
    bool present)
{
    assert(table);
    assert(!table->packed);
    assert(archive_id >= 0);
    assert(archive_id < table->archive_count);

    /* Sized against archive_count on every call, like the whirlpool pool, so a
     * table that grew after the bitmap was made catches up here. */
    if( table->present_count < table->archive_count )
    {
        size_t was = ((size_t)table->present_count + 7) / 8;
        size_t now = ((size_t)table->archive_count + 7) / 8;
        unsigned char* grown = RSCACHE_REALLOC(table->present, now ? now : 1);
        assert(grown);
        if( now > was )
            memset(grown + was, 0, now - was);
        table->present = grown;
        table->present_count = table->archive_count;
    }
    if( present )
        table->present[archive_id >> 3] |= (unsigned char)(1u << (archive_id & 7));
    else
        table->present[archive_id >> 3] &= (unsigned char)~(1u << (archive_id & 7));
}

int
RSCache_ReferenceTableIdentifier(
    const struct RSCache_ReferenceTable* table,
    int archive_id)
{
    assert(table);
    assert(archive_id >= 0);

    if( table->packed )
    {
        if( !table->packed->identifiers || !RSCache_ReferenceTableHasArchive(table, archive_id) )
            return 0;
        return table->packed->identifiers[RSCache_ReferenceTableRank(table, archive_id)];
    }
    /* Unnamed is an answer: a table without FLAG_IDENTIFIERS never had a hash
     * for any archive, and stored this zero for all of them. */
    if( !table->identifiers || archive_id >= table->identifier_count )
        return 0;
    return table->identifiers[archive_id];
}

void
RSCache_ReferenceTableSetIdentifier(
    struct RSCache_ReferenceTable* table,
    int archive_id,
    int identifier)
{
    assert(table);
    assert(!table->packed);
    assert(archive_id >= 0);
    assert(archive_id < table->archive_count);

    if( table->identifier_count < table->archive_count )
    {
        size_t was = (size_t)table->identifier_count * sizeof(int);
        size_t now = (size_t)table->archive_count * sizeof(int);
        int* grown = RSCACHE_REALLOC(table->identifiers, now);
        assert(grown);
        memset((char*)grown + was, 0, now - was);
        table->identifiers = grown;
        table->identifier_count = table->archive_count;
    }
    table->identifiers[archive_id] = identifier;
}

int
RSCache_ReferenceTableCompressed(
    const struct RSCache_ReferenceTable* table,
    int archive_id)
{
    assert(table);
    assert(archive_id >= 0);

    if( table->packed )
    {
        if( !table->packed->compressed || !RSCache_ReferenceTableHasArchive(table, archive_id) )
            return 0;
        return table->packed->compressed[RSCache_ReferenceTableRank(table, archive_id)];
    }
    if( !table->compressed_sizes || archive_id >= table->size_count )
        return 0;
    return table->compressed_sizes[archive_id];
}

int
RSCache_ReferenceTableUncompressed(
    const struct RSCache_ReferenceTable* table,
    int archive_id)
{
    assert(table);
    assert(archive_id >= 0);

    if( table->packed )
    {
        if( !table->packed->uncompressed || !RSCache_ReferenceTableHasArchive(table, archive_id) )
            return 0;
        return table->packed->uncompressed[RSCache_ReferenceTableRank(table, archive_id)];
    }
    if( !table->uncompressed_sizes || archive_id >= table->size_count )
        return 0;
    return table->uncompressed_sizes[archive_id];
}

void
RSCache_ReferenceTableSetSizes(
    struct RSCache_ReferenceTable* table,
    int archive_id,
    int compressed,
    int uncompressed)
{
    assert(table);
    assert(!table->packed);
    assert(archive_id >= 0);
    assert(archive_id < table->archive_count);

    /* Decoded, encoded and grown as a pair, so one count covers both. */
    if( table->size_count < table->archive_count )
    {
        size_t was = (size_t)table->size_count * sizeof(int);
        size_t now = (size_t)table->archive_count * sizeof(int);
        int* grown_compressed = RSCACHE_REALLOC(table->compressed_sizes, now);
        int* grown_uncompressed = RSCACHE_REALLOC(table->uncompressed_sizes, now);
        assert(grown_compressed);
        assert(grown_uncompressed);
        memset((char*)grown_compressed + was, 0, now - was);
        memset((char*)grown_uncompressed + was, 0, now - was);
        table->compressed_sizes = grown_compressed;
        table->uncompressed_sizes = grown_uncompressed;
        table->size_count = table->archive_count;
    }
    table->compressed_sizes[archive_id] = compressed;
    table->uncompressed_sizes[archive_id] = uncompressed;
}

/* Free the expanded form's arrays (not `ids`) and zero their fields. */
static void
reftable_free_expanded(struct RSCache_ReferenceTable* table)
{
    for( int i = 0; table->archives && i < table->archive_count; i++ )
    {
        /* A slice of a decode pool is not its own allocation; only an array a
         * tool replaced after decode (or a hand-built table's) is freed here.
         * Asked of each array separately, because the two no longer travel
         * together: an identity run has no `files` and still has name hashes. */
        if( !RSCache_ReferenceTableChildrenPooled(table, table->archives[i].children.files) )
            RSCACHE_FREE(table->archives[i].children.files);
        if( !RSCache_ReferenceTableChildNameHashesPooled(
                table, table->archives[i].children.name_hashes) )
            RSCACHE_FREE(table->archives[i].children.name_hashes);
    }

    RSCACHE_FREE(table->children_pool);
    RSCACHE_FREE(table->children_name_hash_pool);
    RSCACHE_FREE(table->whirlpools);
    RSCACHE_FREE(table->present);
    RSCACHE_FREE(table->identifiers);
    RSCACHE_FREE(table->compressed_sizes);
    RSCACHE_FREE(table->uncompressed_sizes);
    RSCACHE_FREE(table->archives);
    table->archives = NULL;
    table->id_capacity = 0;
    table->archive_capacity = 0;
    table->children_pool = NULL;
    table->children_pool_count = 0;
    table->children_name_hash_pool = NULL;
    table->children_name_hash_pool_count = 0;
    table->whirlpools = NULL;
    table->whirlpool_count = 0;
    table->present = NULL;
    table->present_count = 0;
    table->identifiers = NULL;
    table->identifier_count = 0;
    table->compressed_sizes = NULL;
    table->uncompressed_sizes = NULL;
    table->size_count = 0;
}

void
RSCache_ReferenceTableFree(struct RSCache_ReferenceTable* table)
{
    if( !table )
        return;
    if( table->shares > 0 )
    {
        table->shares--;
        return;
    }

    if( table->packed )
    {
        /* `ids` lives in the block. */
        RSCACHE_FREE(table->packed);
        RSCACHE_FREE(table);
        return;
    }
    RSCACHE_FREE(table->ids);
    reftable_free_expanded(table);
    RSCACHE_FREE(table);
}

/* Bytes `count` items of `size` take in the block, rounded so the next array
 * starts 8-aligned. */
static size_t
reftable_span(
    size_t count,
    size_t size)
{
    return (count * size + 7u) & ~(size_t)7u;
}

/* Whether the expanded archive's children are numbered 0,1,2,.. -- stored or
 * not: an archive a tool gave an explicit 0..n-1 list packs as a run too. */
static bool
reftable_identity_run(const struct RSCache_ReferenceTableArchive* a)
{
    if( !a->children.files )
        return true;
    for( int j = 0; j < a->children.count; j++ )
        if( a->children.files[j].id != j )
            return false;
    return true;
}

void
RSCache_ReferenceTablePack(struct RSCache_ReferenceTable* table)
{
    struct RSCache_ReferenceTablePacked* p;
    int const n = table ? table->id_count : 0;
    int const slots = table ? table->archive_count : 0;
    size_t const words = ((size_t)(slots > 0 ? slots : 0) + 63u) / 64u;
    uint64_t total = 0;
    uint64_t stored = 0;
    uint32_t max_stored_id = 0;
    bool all_single = true;
    bool names;
    bool sizes;
    bool whirl;
    size_t at;
    size_t o_present, o_rank, o_ids, o_crc, o_version, o_child_start, o_stored_start, o_child_ids,
        o_names, o_identifiers, o_compressed, o_uncompressed, o_whirl;
    unsigned char* block;
    uint64_t* present;
    uint32_t* rank;
    int* ids;
    int32_t* crc;
    int32_t* version;
    uint32_t* child_start = NULL;
    uint32_t* stored_start = NULL;
    int32_t* name_hashes = NULL;
    int32_t* identifiers = NULL;
    int32_t* compressed = NULL;
    int32_t* uncompressed = NULL;
    unsigned char* whirlpools = NULL;

    assert(table);
    if( table->packed )
        return;
    assert(n >= 0);
    assert(n == 0 || table->ids);
    assert(n == 0 || table->archives);

    names = (table->flags & FLAG_IDENTIFIERS) != 0;
    sizes = (table->flags & FLAG_SIZES) != 0;
    whirl = (table->flags & FLAG_WHIRLPOOL) != 0;

    for( int i = 0; i < n; i++ )
    {
        const struct RSCache_ReferenceTableArchive* a;
        int const id = table->ids[i];

        /* Rank order is id order: the ids must be ascending and listed. */
        assert(id >= 0);
        assert(id < slots);
        assert(i == 0 || table->ids[i - 1] < id);
        assert(RSCache_ReferenceTableHasArchive(table, id));
        a = &table->archives[id];
        assert(a->children.count >= 0);
        total += (uint64_t)a->children.count;
        if( a->children.count != 1 )
            all_single = false;
        if( a->children.count > 0 && !reftable_identity_run(a) )
        {
            stored += (uint64_t)a->children.count;
            for( int j = 0; j < a->children.count; j++ )
            {
                assert(a->children.files[j].id >= 0);
                if( (uint32_t)a->children.files[j].id > max_stored_id )
                    max_stored_id = (uint32_t)a->children.files[j].id;
            }
        }
    }
    /* Prefix sums are uint32: a table past that is far past any cache. */
    assert(total <= UINT32_MAX);

    at = reftable_span(1, sizeof(*p));
    o_present = at;
    at += reftable_span(words, sizeof(uint64_t));
    o_rank = at;
    at += reftable_span(words, sizeof(uint32_t));
    o_ids = at;
    at += reftable_span((size_t)n, sizeof(int));
    o_crc = at;
    at += reftable_span((size_t)n, sizeof(int32_t));
    o_version = at;
    at += reftable_span((size_t)n, sizeof(int32_t));
    o_child_start = at;
    if( !all_single )
        at += reftable_span((size_t)n + 1u, sizeof(uint32_t));
    o_stored_start = at;
    if( stored > 0 )
        at += reftable_span((size_t)n + 1u, sizeof(uint32_t));
    o_child_ids = at;
    at += reftable_span((size_t)stored, max_stored_id > 0xFFFFu ? sizeof(uint32_t) : sizeof(uint16_t));
    o_names = at;
    if( names )
        at += reftable_span((size_t)total, sizeof(int32_t));
    o_identifiers = at;
    if( names )
        at += reftable_span((size_t)n, sizeof(int32_t));
    o_compressed = at;
    if( sizes )
        at += reftable_span((size_t)n, sizeof(int32_t));
    o_uncompressed = at;
    if( sizes )
        at += reftable_span((size_t)n, sizeof(int32_t));
    o_whirl = at;
    if( whirl )
        at += reftable_span((size_t)n, RSCACHE_REFTABLE_WHIRLPOOL_BYTES);
    assert(at <= UINT32_MAX);

    block = RSCACHE_CALLOC(1, at);
    assert(block);
    p = (struct RSCache_ReferenceTablePacked*)block;
    present = (uint64_t*)(block + o_present);
    rank = (uint32_t*)(block + o_rank);
    ids = (int*)(block + o_ids);
    crc = (int32_t*)(block + o_crc);
    version = (int32_t*)(block + o_version);
    if( !all_single )
        child_start = (uint32_t*)(block + o_child_start);
    if( stored > 0 )
        stored_start = (uint32_t*)(block + o_stored_start);
    if( names )
    {
        name_hashes = (int32_t*)(block + o_names);
        identifiers = (int32_t*)(block + o_identifiers);
    }
    if( sizes )
    {
        compressed = (int32_t*)(block + o_compressed);
        uncompressed = (int32_t*)(block + o_uncompressed);
    }
    if( whirl )
        whirlpools = block + o_whirl;
    p->child_ids_wide = max_stored_id > 0xFFFFu;

    {
        uint32_t child_at = 0;
        uint32_t stored_at = 0;

        for( int r = 0; r < n; r++ )
        {
            int const id = table->ids[r];
            const struct RSCache_ReferenceTableArchive* a = &table->archives[id];
            int const count = a->children.count;

            ids[r] = id;
            present[(size_t)id >> 6] |= ((uint64_t)1) << (id & 63);
            crc[r] = a->crc;
            version[r] = a->version;
            if( child_start )
                child_start[r] = child_at;
            if( stored_start )
                stored_start[r] = stored_at;
            if( count > 0 && !reftable_identity_run(a) )
            {
                for( int j = 0; j < count; j++ )
                {
                    if( p->child_ids_wide )
                        ((uint32_t*)(block + o_child_ids))[stored_at + (uint32_t)j] =
                            (uint32_t)a->children.files[j].id;
                    else
                        ((uint16_t*)(block + o_child_ids))[stored_at + (uint32_t)j] =
                            (uint16_t)a->children.files[j].id;
                }
                stored_at += (uint32_t)count;
            }
            if( name_hashes && a->children.name_hashes )
                for( int j = 0; j < count; j++ )
                    name_hashes[child_at + (uint32_t)j] = a->children.name_hashes[j];
            child_at += (uint32_t)count;
            if( identifiers )
                identifiers[r] = RSCache_ReferenceTableIdentifier(table, id);
            if( sizes )
            {
                compressed[r] = RSCache_ReferenceTableCompressed(table, id);
                uncompressed[r] = RSCache_ReferenceTableUncompressed(table, id);
            }
            if( whirlpools )
            {
                const unsigned char* digest = RSCache_ReferenceTableWhirlpool(table, id);
                if( digest )
                    memcpy(whirlpools + (size_t)r * RSCACHE_REFTABLE_WHIRLPOOL_BYTES,
                        digest, RSCACHE_REFTABLE_WHIRLPOOL_BYTES);
            }
        }
        if( child_start )
            child_start[n] = child_at;
        if( stored_start )
            stored_start[n] = stored_at;
    }
    {
        uint32_t below = 0;
        for( size_t w = 0; w < words; w++ )
        {
            rank[w] = below;
            below += (uint32_t)rscache_reftable_popcount64(present[w]);
        }
        assert(below == (uint32_t)n);
    }

    p->present = present;
    p->rank = rank;
    p->crc = crc;
    p->version = version;
    p->child_start = child_start;
    p->stored_start = stored_start;
    p->child_ids = stored > 0 ? (const void*)(block + o_child_ids) : NULL;
    p->name_hashes = name_hashes;
    p->identifiers = identifiers;
    p->compressed = compressed;
    p->uncompressed = uncompressed;
    p->whirlpools = whirlpools;
    p->bytes = (uint32_t)at;

    RSCACHE_FREE(table->ids);
    reftable_free_expanded(table);
    table->ids = ids;
    table->packed = p;
}

struct RSCache_ReferenceTable*
RSCache_ReferenceTableShare(struct RSCache_ReferenceTable* table)
{
    assert(table);
    assert(table->packed);
    table->shares++;
    return table;
}

void
RSCache_ReferenceTableEdit(struct RSCache_ReferenceTable* table)
{
    struct RSCache_ReferenceTable e;
    int const n = table ? table->id_count : 0;

    assert(table);
    /* Another holder reads this table as it was decoded. */
    assert(table->shares == 0);
    if( !table->packed )
        return;

    /* Built beside the packed form, which answers every question until the
     * swap at the end. Each archive's arrays are its own allocations: the
     * writers replace and grow them one at a time. */
    memset(&e, 0, sizeof(e));
    e.flags = table->flags;
    e.archive_count = table->archive_count;
    e.archives = RSCACHE_CALLOC(e.archive_count > 0 ? (size_t)e.archive_count : 1u, sizeof(*e.archives));
    assert(e.archives);
    e.ids = RSCACHE_MALLOC((n > 0 ? (size_t)n : 1u) * sizeof(int));
    assert(e.ids);
    if( n > 0 )
        memcpy(e.ids, table->ids, (size_t)n * sizeof(int));
    if( e.archive_count > 0 )
        RSCache_ReferenceTableSetHasArchive(&e, 0, false);

    for( int r = 0; r < n; r++ )
    {
        int const id = table->ids[r];
        struct RSCache_ReferenceTableArchive* a = &e.archives[id];
        int const count = RSCache_ReferenceTableChildCount(table, id);
        bool identity = true;

        RSCache_ReferenceTableSetHasArchive(&e, id, true);
        a->crc = RSCache_ReferenceTableCrc(table, id);
        a->version = RSCache_ReferenceTableVersion(table, id);
        a->children.count = count;
        for( int j = 0; j < count && identity; j++ )
            identity = RSCache_ReferenceTableChildId(table, id, j) == j;
        if( count > 0 && !identity )
        {
            a->children.files = RSCACHE_MALLOC((size_t)count * sizeof(*a->children.files));
            assert(a->children.files);
            for( int j = 0; j < count; j++ )
                a->children.files[j].id = RSCache_ReferenceTableChildId(table, id, j);
        }
        if( count > 0 && table->packed->name_hashes )
        {
            a->children.name_hashes = RSCACHE_MALLOC((size_t)count * sizeof(int));
            assert(a->children.name_hashes);
            for( int j = 0; j < count; j++ )
                a->children.name_hashes[j] = RSCache_ReferenceTableChildNameHash(table, id, j);
        }
        if( table->packed->identifiers )
            RSCache_ReferenceTableSetIdentifier(&e, id, RSCache_ReferenceTableIdentifier(table, id));
        if( table->packed->compressed )
            RSCache_ReferenceTableSetSizes(&e, id, RSCache_ReferenceTableCompressed(table, id),
                RSCache_ReferenceTableUncompressed(table, id));
        if( table->packed->whirlpools )
            memcpy(RSCache_ReferenceTableWhirlpoolSlot(&e, id), RSCache_ReferenceTableWhirlpool(table, id),
                RSCACHE_REFTABLE_WHIRLPOOL_BYTES);
    }

    RSCACHE_FREE(table->packed);
    table->packed = NULL;
    table->ids = e.ids;
    table->archives = e.archives;
    table->id_capacity = 0;
    table->archive_capacity = 0;
    table->whirlpools = e.whirlpools;
    table->whirlpool_count = e.whirlpool_count;
    table->present = e.present;
    table->present_count = e.present_count;
    table->identifiers = e.identifiers;
    table->identifier_count = e.identifier_count;
    table->compressed_sizes = e.compressed_sizes;
    table->uncompressed_sizes = e.uncompressed_sizes;
    table->size_count = e.size_count;
}

size_t
RSCache_ReferenceTableBytes(const struct RSCache_ReferenceTable* table)
{
    size_t bytes;

    assert(table);
    bytes = sizeof(*table);
    if( table->packed )
        return bytes + table->packed->bytes;
    bytes += (size_t)table->id_count * sizeof(int);
    bytes += (size_t)table->archive_count * sizeof(struct RSCache_ReferenceTableArchive);
    bytes += table->children_pool_count * sizeof(struct RSCache_ReferenceTableArchiveFile);
    bytes += table->children_name_hash_pool_count * sizeof(int);
    bytes += (size_t)table->identifier_count * sizeof(int);
    bytes += (size_t)table->size_count * 2u * sizeof(int);
    bytes += (size_t)table->whirlpool_count * RSCACHE_REFTABLE_WHIRLPOOL_BYTES;
    bytes += ((size_t)table->present_count + 7u) / 8u;
    return bytes;
}
