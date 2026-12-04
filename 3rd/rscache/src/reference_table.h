#ifndef RSCACHE_REFERENCE_TABLE_H
#define RSCACHE_REFERENCE_TABLE_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The file id, and nothing else. The name hash that used to sit beside it is
 * now an array parallel to the ids on the archive, because only tables that
 * set FLAG_IDENTIFIERS ever had one: 97.4% of the 733k children in a shipped
 * cache are in tables that do not, and for those this second word was a zero
 * the resident tables paid megabytes to carry.
 * RSCache_ReferenceTableChildNameHash reads it back. */
struct RSCache_ReferenceTableArchiveFile
{
    int id;
};

/* One digest per archive, kept on the table now rather than here -- see
 * `whirlpools`. Inlining the 64 bytes made this struct 100 bytes; the pointer
 * that replaced them was still a word on every archive for a field no shipped
 * cache sets, which came to 10% of the resident archive bytes and every one of
 * them NULL. RSCache_ReferenceTableWhirlpool reads a digest back. */
#define RSCACHE_REFTABLE_WHIRLPOOL_BYTES 64

/*
 * Four of this struct's six ints have moved to id-indexed arrays on the table,
 * for the same reason the whirlpool did: they are answers about an archive that
 * most archives do not have, and a resident table pays for them on every slot
 * including its holes.
 *
 * `index` was a presence flag written as an int -- it held either the archive's
 * own id or -1, and every reader either tested the sign or used it as the id it
 * already had. It is a bit in `present` now. `identifier` is meaningful only
 * under FLAG_IDENTIFIERS and `compressed`/`uncompressed` only under FLAG_SIZES,
 * so each gets an array that stays NULL for a table whose flags do not ask for
 * it. Reaching them through the accessors is also the faster way to scan for a
 * name hash, which several loaders do over the whole table: a packed int array
 * walks one cache line per sixteen archives instead of one per two.
 */
struct RSCache_ReferenceTableArchive
{
    int crc;
    int version;
    struct
    {
        /* NULL with a positive `count` is an identity run -- child j has id j.
         * 45% of the children in a shipped cache are numbered that way and
         * store nothing at all; RSCache_ReferenceTableChildId answers for both
         * shapes, and is the only thing that may index this. */
        struct RSCache_ReferenceTableArchiveFile* files;
        /* One name hash per child, parallel to the ids. NULL unless the table
         * sets FLAG_IDENTIFIERS, and a NULL reads as all-zero -- which is what
         * the pool used to hold for those tables anyway.
         *
         * Owned independently of `files`, which it used to track: an identity
         * run has no `files` at all and still has these. Each array answers to
         * its own pooled test, and the free paths ask separately. */
        int* name_hashes;
        int count;
    } children;
};

/*
 * The resident form: what a decoded table is, and the only form the client
 * holds.
 *
 * Every per-archive answer is kept by RANK -- the archive's position among
 * the listed ids -- not by archive id, so a hole costs one bit in `present`
 * and a quarter of a rank word, not a record. Nothing in it is a pointer per
 * archive: counts and child lists are offsets into pools, and a table whose
 * archives all have one child, or no stored child ids, carries no array for
 * them at all. It is one allocation, this header and every array after it.
 *
 * On OSRS 243 (24 tables, 182,550 archive slots, 121,669 listed, 778,617
 * children of which 402,445 are numbered 0,1,2,..): the expanded form below
 * was 32 bytes a slot on a 64-bit build (20 on 32-bit) plus 4 a stored child,
 * the sizes and the ids, 9.5 MB a copy (7.3 MB 32-bit); this is 4+4 (crc,
 * version) + 8 (sizes) + 4 (id) a listed archive, 4 a listed archive with
 * other than one child, 4 more if any of its ids are stored, 2 a stored child
 * id (4 if any id is past 65535), 4 a name hash where the table has them, and
 * 1.5 bits a slot: 3.6 MB, the same on either word size.
 *
 * Read it only through the accessors below.
 */
struct RSCache_ReferenceTablePacked
{
    /* One bit per archive id, 64 to a word: set when the table lists it. */
    const uint64_t* present;
    /* Per present word: the listed archives below it, so an id's rank is
     * rank[id >> 6] plus a popcount. */
    const uint32_t* rank;
    const int32_t* crc;     /* by rank */
    const int32_t* version; /* by rank */
    /* id_count + 1 prefix sums of the child counts, by rank. NULL when every
     * listed archive has exactly one child (models, maps, sprites ...), and
     * then archive r's children start at r. */
    const uint32_t* child_start;
    /* id_count + 1 prefix sums of the STORED child ids, by rank. An archive
     * that stores none while it has children is an identity run, child j
     * being id j. NULL when no archive stores any. */
    const uint32_t* stored_start;
    /* The stored child ids: uint16_t, or uint32_t when `child_ids_wide`. */
    const void* child_ids;
    /* Child name hashes, one per child in child_start order. NULL unless
     * FLAG_IDENTIFIERS. */
    const int32_t* name_hashes;
    const int32_t* identifiers;  /* by rank; NULL unless FLAG_IDENTIFIERS */
    const int32_t* compressed;   /* by rank; NULL unless FLAG_SIZES */
    const int32_t* uncompressed; /* by rank; NULL unless FLAG_SIZES */
    const unsigned char* whirlpools; /* by rank, 64 each; NULL unless FLAG_WHIRLPOOL */
    uint32_t bytes; /* the block's size, this header included */
    int child_ids_wide;
};

/*
 * A reference table. Two forms share this header:
 *
 *  - PACKED (`packed` non-NULL): what RSCache_ReferenceTableNewDecode makes,
 *    read-only, and the form every reader holds. `ids` points into the
 *    packed block; every field from `archives` down is NULL/0.
 *  - EXPANDED (`packed` NULL): the growable form the writers (cachepack, the
 *    cache editor, a table built by hand) mutate field by field --
 *    `archives` indexed by id and the side arrays below it.
 *    RSCache_ReferenceTableEdit turns a packed table into this, in place;
 *    RSCache_ReferenceTablePack turns it back.
 *
 * The accessors answer for either form, and are the only way a reader may
 * look at an archive. `format`, `version`, `flags`, `id_count`, `ids` and
 * `archive_count` (one past the highest listed id) mean the same in both.
 */
struct RSCache_ReferenceTable
{
    int format;
    int version;
    int flags;
    int id_count;
    int* ids;
    struct RSCache_ReferenceTablePacked* packed;
    /* Holders beyond the first (RSCache_ReferenceTableShare): 0 for a table
     * with one owner, which every constructor makes. Not atomic: a shared
     * table's holders are all on one thread. */
    int shares;
    struct RSCache_ReferenceTableArchive* archives;
    int archive_count;

    /*
     * Allocation bookkeeping. Not part of the encoded form — the encoder walks
     * id_count/archive_count and never sees these.
     *
     * They exist because growing a table one archive at a time reallocated both
     * arrays to exactly count+1 on every insert. Packing a tree with no base
     * cache adds every archive that way, and `models` alone is tens of
     * thousands, so the copying was quadratic in bytes. A decoded table leaves
     * these at 0, which the growth code reads as "capacity is whatever count
     * says" and takes over from there.
     */
    int id_capacity;
    int archive_capacity;

    /*
     * Decode pools every archive's stored children into this one block —
     * `archives[].children.files` are slices of it. Identity runs are not in
     * here: they get no slice, and no bytes. One allocation instead of
     * one per archive: the resident tables carry ~139k child arrays averaging a
     * few dozen bytes, so per-array headers rivalled the payload. A tool that
     * replaces an archive's children mallocs a fresh array and leaves the dead
     * slice in the pool; RSCache_ReferenceTableChildrenPooled tells the two
     * ownerships apart, and the free paths consult it. NULL for a table built
     * by hand (those allocate per archive, as ever).
     */
    struct RSCache_ReferenceTableArchiveFile* children_pool;
    size_t children_pool_count;

    /* Name hashes, one per child, allocated only for a table that sets
     * FLAG_IDENTIFIERS. NULL otherwise, which every reader takes as "no child
     * here is named".
     *
     * Sized to every child and offset independently of children_pool, which the
     * two no longer share: an identity run stores no ids but still names each
     * of its files, so the id pool skips it and this one does not. */
    int* children_name_hash_pool;
    size_t children_name_hash_pool_count;

    /*
     * Whirlpool digests, RSCACHE_REFTABLE_WHIRLPOOL_BYTES each, indexed by
     * archive id -- not by position in `ids`, so a writer that holds an archive
     * id can reach its slot without searching. NULL until something asks for a
     * slot, which nothing does unless the table sets FLAG_WHIRLPOOL.
     *
     * `whirlpool_count` is the pool's own length, tracked apart from
     * archive_count so that growing the table does not have to remember this
     * array exists: the next RSCache_ReferenceTableWhirlpoolSlot notices it is
     * short and extends it.
     */
    unsigned char* whirlpools;
    int whirlpool_count;

    /*
     * One bit per archive id: set when the table lists that archive, clear for
     * a hole. Replaces the per-archive `index` int, which cost 4 bytes to carry
     * the same one bit. Sized like the whirlpool pool -- lazily, against
     * archive_count -- so table growth needs no bookkeeping here.
     */
    unsigned char* present;
    int present_count;

    /*
     * Archive name hashes, indexed by archive id. NULL unless the table sets
     * FLAG_IDENTIFIERS, and a NULL reads as "nothing here is named", which is
     * the zero those tables stored before.
     */
    int* identifiers;
    int identifier_count;

    /*
     * Compressed and uncompressed container lengths, indexed by archive id.
     * Both NULL unless the table sets FLAG_SIZES; they are decoded, encoded and
     * grown as a pair, so one count covers them.
     */
    int* compressed_sizes;
    int* uncompressed_sizes;
    int size_count;
};

#define RSCACHE_REFTABLE_FLAG_IDENTIFIERS 0x1
#define RSCACHE_REFTABLE_FLAG_WHIRLPOOL 0x2
#define RSCACHE_REFTABLE_FLAG_SIZES 0x4
#define RSCACHE_REFTABLE_FLAG_HASH 0x8

/* ---- reading: either form ------------------------------------------------ */

static inline int
rscache_reftable_popcount64(uint64_t x)
{
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_popcountll(x);
#else
    int n = 0;
    while( x )
    {
        x &= x - 1;
        n++;
    }
    return n;
#endif
}

/** Whether the table lists `archive_id`. Out-of-range ids read as absent. */
static inline bool
RSCache_ReferenceTableHasArchive(
    const struct RSCache_ReferenceTable* table,
    int archive_id)
{
    assert(table);
    if( archive_id < 0 || archive_id >= table->archive_count )
        return false;
    if( table->packed )
        return ((table->packed->present[archive_id >> 6] >> (archive_id & 63)) & 1u) != 0;
    if( !table->present || archive_id >= table->present_count )
        return false;
    return (table->present[archive_id >> 3] & (1u << (archive_id & 7))) != 0;
}

/** A listed archive's rank in a packed table: its index among `ids`. */
static inline int
RSCache_ReferenceTableRank(
    const struct RSCache_ReferenceTable* table,
    int archive_id)
{
    const struct RSCache_ReferenceTablePacked* p;
    uint64_t below;

    assert(table);
    assert(table->packed);
    assert(RSCache_ReferenceTableHasArchive(table, archive_id));
    p = table->packed;
    below = p->present[archive_id >> 6] & ((((uint64_t)1) << (archive_id & 63)) - 1u);
    return (int)p->rank[archive_id >> 6] + rscache_reftable_popcount64(below);
}

/** The archive's CRC; 0 for an id the table does not list. */
static inline int
RSCache_ReferenceTableCrc(
    const struct RSCache_ReferenceTable* table,
    int archive_id)
{
    assert(table);
    assert(archive_id >= 0);
    assert(archive_id < table->archive_count);
    if( !table->packed )
        return table->archives[archive_id].crc;
    if( !RSCache_ReferenceTableHasArchive(table, archive_id) )
        return 0;
    return table->packed->crc[RSCache_ReferenceTableRank(table, archive_id)];
}

/** The archive's version; 0 for an id the table does not list. */
static inline int
RSCache_ReferenceTableVersion(
    const struct RSCache_ReferenceTable* table,
    int archive_id)
{
    assert(table);
    assert(archive_id >= 0);
    assert(archive_id < table->archive_count);
    if( !table->packed )
        return table->archives[archive_id].version;
    if( !RSCache_ReferenceTableHasArchive(table, archive_id) )
        return 0;
    return table->packed->version[RSCache_ReferenceTableRank(table, archive_id)];
}

/* Archive `rank`'s first child's index in the child order. */
static inline uint32_t
rscache_reftable_child_base(
    const struct RSCache_ReferenceTablePacked* p,
    int rank)
{
    return p->child_start ? p->child_start[rank] : (uint32_t)rank;
}

/** The archive's child count; 0 for an id the table does not list. */
static inline int
RSCache_ReferenceTableChildCount(
    const struct RSCache_ReferenceTable* table,
    int archive_id)
{
    const struct RSCache_ReferenceTablePacked* p;
    int r;

    assert(table);
    assert(archive_id >= 0);
    assert(archive_id < table->archive_count);
    if( !table->packed )
        return table->archives[archive_id].children.count;
    if( !RSCache_ReferenceTableHasArchive(table, archive_id) )
        return 0;
    p = table->packed;
    r = RSCache_ReferenceTableRank(table, archive_id);
    return p->child_start ? (int)(p->child_start[r + 1] - p->child_start[r]) : 1;
}

/** The id of the archive's child `child_index`. An identity run stores no
 *  ids and answers `child_index`. */
static inline int
RSCache_ReferenceTableChildId(
    const struct RSCache_ReferenceTable* table,
    int archive_id,
    int child_index)
{
    const struct RSCache_ReferenceTablePacked* p;
    uint32_t stored;
    int r;

    assert(table);
    assert(child_index >= 0);
    assert(child_index < RSCache_ReferenceTableChildCount(table, archive_id));
    if( !table->packed )
    {
        const struct RSCache_ReferenceTableArchive* a = &table->archives[archive_id];
        /* No array means an identity run, where the id is the index. */
        if( !a->children.files )
            return child_index;
        return a->children.files[child_index].id;
    }
    p = table->packed;
    if( !p->stored_start )
        return child_index;
    r = RSCache_ReferenceTableRank(table, archive_id);
    stored = p->stored_start[r];
    if( p->stored_start[r + 1] == stored )
        return child_index;
    stored += (uint32_t)child_index;
    if( p->child_ids_wide )
        return (int)((const uint32_t*)p->child_ids)[stored];
    return (int)((const uint16_t*)p->child_ids)[stored];
}

/** The name hash of the archive's child `child_index`, or 0 when the table
 *  carries none (no FLAG_IDENTIFIERS). */
static inline int
RSCache_ReferenceTableChildNameHash(
    const struct RSCache_ReferenceTable* table,
    int archive_id,
    int child_index)
{
    const struct RSCache_ReferenceTablePacked* p;

    assert(table);
    assert(child_index >= 0);
    assert(child_index < RSCache_ReferenceTableChildCount(table, archive_id));
    if( !table->packed )
    {
        const struct RSCache_ReferenceTableArchive* a = &table->archives[archive_id];
        /* Absent means unnamed. */
        if( !a->children.name_hashes )
            return 0;
        return a->children.name_hashes[child_index];
    }
    p = table->packed;
    if( !p->name_hashes )
        return 0;
    return p->name_hashes
        [rscache_reftable_child_base(p, RSCache_ReferenceTableRank(table, archive_id)) +
         (uint32_t)child_index];
}

/** Archive name hash, or 0 when the table carries none (no FLAG_IDENTIFIERS)
 *  or does not list the archive. */
int
RSCache_ReferenceTableIdentifier(
    const struct RSCache_ReferenceTable* table,
    int archive_id);

/** Container lengths, 0 when the table carries none (no FLAG_SIZES). */
int
RSCache_ReferenceTableCompressed(
    const struct RSCache_ReferenceTable* table,
    int archive_id);

int
RSCache_ReferenceTableUncompressed(
    const struct RSCache_ReferenceTable* table,
    int archive_id);

/** `archive_id`'s whirlpool digest, RSCACHE_REFTABLE_WHIRLPOOL_BYTES bytes, or
 *  NULL when the table carries none for it -- which is every archive of every
 *  cache in this repo, none of which set FLAG_WHIRLPOOL. */
const unsigned char*
RSCache_ReferenceTableWhirlpool(
    const struct RSCache_ReferenceTable* table,
    int archive_id);

/** Bytes the table holds: the header, and the packed block or the expanded
 *  arrays. */
size_t
RSCache_ReferenceTableBytes(const struct RSCache_ReferenceTable* table);

/* ---- decoding, encoding, freeing ------------------------------------------ */

/** Decode a table into the packed form. NULL for a malformed one. */
struct RSCache_ReferenceTable*
RSCache_ReferenceTableNewDecode(
    char* data,
    int data_size);

/**
 * Encode a reference table (either form) back to its on-disk bytes.
 *
 * Exact inverse of the decoder, including the field *order*, which is not the
 * order the struct declares: identifiers, crcs, whirlpools, sizes, versions,
 * child counts, child ids, child identifiers. Only the ids listed in
 * `table->ids` are written, in that order, since that is what the decoder walks.
 *
 * Formats 5, 6 and 7 are all supported — the local caches use all three (modern
 * OSRS is 7, cache.643 is 6, kronos mixes 5 and 6). Format 7 replaces every
 * count and delta with a usmart.
 *
 * Returns bytes written to `out`, or 0 on failure (bad format, or `out` too
 * small). Ask RSCache_ReferenceTableEncodeBound for a safe size.
 */
uint32_t
RSCache_ReferenceTableEncode(
    const struct RSCache_ReferenceTable* table,
    uint8_t* out,
    uint32_t out_capacity);

/** Safe `out_capacity` for RSCache_ReferenceTableEncode. */
uint32_t
RSCache_ReferenceTableEncodeBound(const struct RSCache_ReferenceTable* table);

/** Releases one holder of `table` (NULL is a no-op); the last frees it. */
void
RSCache_ReferenceTableFree(struct RSCache_ReferenceTable* table);

/**
 * One more holder of a packed `table`, which each holder releases with
 * RSCache_ReferenceTableFree. For a reader that wants the table another
 * owner (a dat2 disk) already decoded, rather than a second copy of it. A
 * shared table is read-only: RSCache_ReferenceTableEdit asserts it has one
 * holder. Returns `table`.
 */
struct RSCache_ReferenceTable*
RSCache_ReferenceTableShare(struct RSCache_ReferenceTable* table);

/* ---- the writers' path: the expanded form ---------------------------------- */

/**
 * Make `table` the expanded, growable form, in place (a no-op on one that
 * already is). Every writer calls this before it touches `archives`, the
 * pools or the Set functions below: they exist only in that form. The
 * answers every accessor gives are unchanged by it.
 */
void
RSCache_ReferenceTableEdit(struct RSCache_ReferenceTable* table);

/** Make `table` the packed form, in place (a no-op on one that already is).
 *  `ids` must be ascending. The answers every accessor gives are unchanged. */
void
RSCache_ReferenceTablePack(struct RSCache_ReferenceTable* table);

/** Mark `archive_id` present or absent. Expanded form only; allocates the
 *  bitmap on first use. */
void
RSCache_ReferenceTableSetHasArchive(
    struct RSCache_ReferenceTable* table,
    int archive_id,
    bool present);

/** Set the archive name hash. Expanded form only. */
void
RSCache_ReferenceTableSetIdentifier(
    struct RSCache_ReferenceTable* table,
    int archive_id,
    int identifier);

/** Set both container lengths. Expanded form only. */
void
RSCache_ReferenceTableSetSizes(
    struct RSCache_ReferenceTable* table,
    int archive_id,
    int compressed,
    int uncompressed);

/** True when `files` is a slice of `table`'s pooled children block (expanded
 *  form). A pooled slice must never be freed or realloc'd — replace it and let
 *  the table free the pool. `files` NULL answers false. */
bool
RSCache_ReferenceTableChildrenPooled(
    const struct RSCache_ReferenceTable* table,
    const struct RSCache_ReferenceTableArchiveFile* files);

/** True when `name_hashes` is a slice of `table`'s pooled name-hash block. */
bool
RSCache_ReferenceTableChildNameHashesPooled(
    const struct RSCache_ReferenceTable* table,
    const int* name_hashes);

/** `archive_id`'s whirlpool slot, writable, allocating or extending the
 *  table's pool to fit. Expanded form only. RSCACHE_REFTABLE_WHIRLPOOL_BYTES
 *  bytes, zeroed when first created. */
unsigned char*
RSCache_ReferenceTableWhirlpoolSlot(
    struct RSCache_ReferenceTable* table,
    int archive_id);

#endif
