/*
 * The platform's C API for the browser's JavaScript IO executor.
 *
 * The executor (platform/platform_web_io.js) does the IO: it awaits IndexedDB
 * and fetch with the language's own async facilities, because that is what a
 * browser is good at and what the queue's outstanding-item contract already
 * accommodates. What it does NOT do is re-implement the cache format.
 *
 * DECODE IS NOT IO. Container framing, bzip2, gzip, XTEA and the reference
 * table are the cache's format, and the format has exactly one implementation
 * in this tree -- 3rd/rscache, the same code the desktop, the servers and the
 * packers all read caches with. Porting it to JavaScript for one platform would
 * make two, and the second would be wrong in ways nothing else could catch: a
 * bad decode does not throw, it yields a plausible archive that surfaces as a
 * wrong model somewhere far away.
 *
 * So this file is the seam. JS supplies bytes it fetched and gets back the
 * pointer the queue expects, with every format decision made by rscache.
 *
 * ## Ownership
 *
 * Everything returned here is a plain malloc'd object the CLIENT owns, exactly
 * as if platform_x_io.c had produced it: the queue hands it to the task that
 * asked, and that task frees it. JS never frees one of these -- it stores the
 * pointer in the item's `data` field and forgets it, which is the whole of its
 * responsibility.
 */

#include "telemetry/telemetry.h"
#include "mem/torirs_mem.h"
#include "mem/torimem_rscache.h"
#include "platform/platform_web_io.h"
#include "platform/platform_map_keys.h"
#include "platform/platform_worker_decode.h"
#include "platform/platform_worker_thread.h"
#include "asyncio.h"
#include "perf/long_frame.h"
#include "platform/platform_web_telemetry.h"
#include "engine/cs2_jit_cache.h"
#include <rscache.h>

#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#else
#define EMSCRIPTEN_KEEPALIVE
#endif

#if defined(__EMSCRIPTEN__)

/**
 * Decode one raw dat2 container into the archive the queue expects.
 *
 * `container`/`size` are the exact bytes an idx record addresses -- the
 * compression byte, the lengths, and the payload -- which is precisely what
 * the record store holds and what the boot route serves. `xtea_key` is four
 * uint32 for a keyed map archive, or NULL; the caller decides, because whether
 * a table is encrypted is a property of the cache profile and not of these
 * bytes.
 *
 * Returns NULL when the container does not decode. That is a read failure and
 * not a crash: a hand-patched cache, a truncated download and a wrong key all
 * land here, and the client recovers from each by failing the one item.
 */
static struct RSCache_Dat2DiskArchive*
web_api_archive_decode(
    uint8_t* container,
    int size,
    int table_id,
    int archive_id,
    uint32_t* xtea_key)
{
    struct RSCache_Dat2DiskArchive* archive;

    /* An empty container is a failed read (the item fails); a NULL one with
     * bytes behind it is the caller's bug. */
    if( size <= 0 )
        return NULL;
    assert(container);

    /* lib:rscache: the archive and its data are freed by RSCache_Dat2DiskArchiveFree. */
    archive = RSCACHE_CALLOC(1, sizeof(*archive));
    assert(archive);

    /*
     * The decode works in place and replaces `data` with the decompressed
     * buffer, so it is handed a copy it may own. Borrowing the JS-side buffer
     * would hand rscache a pointer it is entitled to free.
     */
    archive->data = RSCACHE_MALLOC((size_t)size);
    assert(archive->data);
    memcpy(archive->data, container, (size_t)size);
    archive->data_size = size;
    archive->table_id = table_id;
    archive->archive_id = archive_id;

    if( !RSCache_ArchiveDecryptDecompress(archive, xtea_key) )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }
    return archive;
}

/* The decode the page asks for (platform_web_io.js decodeArchive), counted
 * for long_frame; a reference table's own decompression is its decode's. */
EMSCRIPTEN_KEEPALIVE struct RSCache_Dat2DiskArchive*
ToriRS_WebApi_ArchiveDecode(
    uint8_t* container,
    int size,
    int table_id,
    int archive_id,
    uint32_t* xtea_key)
{
    uint64_t const lf_t0 = LongFrame_Now();
    struct RSCache_Dat2DiskArchive* archive = web_api_archive_decode(container, size, table_id, archive_id, xtea_key);

    if( archive )
        LongFrame_Archive((uint64_t)archive->data_size, lf_t0);
    return archive;
}

/*
 * THE PAGE'S MAP KEY STORE (platform/platform_map_keys.h): the C half of the
 * browser executor's key store, one per page module (the executor that owns it
 * is platform_web_io.js; there is one per module). Made by InitCacheId for a
 * cache whose map locs are encrypted, with the lane's xteas.json when the page
 * staged one at `<dir>/xteas.json`. NULL for every other cache.
 */
static struct ToriPlatform_MapKeys* s_web_map_keys;
/* The identity InitCacheId named (ToriRS_WebApi_MapKeysInit). */
static struct RSCache s_web_profile;

EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_MapKeysInit(
    int epoch,
    int game,
    int revision,
    unsigned int quirks,
    const char* dir)
{
    struct RSCache probe = RSCache_ProfileForIdentity(game, epoch, revision, quirks);
    char path[1024];
    int loaded;

    /* The cache this page reads, for the worker thread's IO channel
     * (PlatformWeb_IO_SetWorkerThread). */
    s_web_profile = probe;
    ToriPlatform_MapKeys_Free(s_web_map_keys);
    s_web_map_keys = NULL;
    if( !RSCache_MapLocsEncrypted(&probe) )
        return 0;
    s_web_map_keys = ToriPlatform_MapKeys_New();
    snprintf(path, sizeof(path), "%s/xteas.json", dir ? dir : ".");
    loaded = ToriPlatform_MapKeys_LoadFile(s_web_map_keys, path);
    if( loaded < 0 )
        printf("io: no map keys at %s (only a server's REBUILD keys will open map locs)\n", path);
    else
        printf("io: %d map keys loaded from %s\n", loaded, path);
    return 1;
}

/* The square's effective key into `out`: 1, or 0 (none, or no store). */
EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_MapKeyGet(
    int map_x,
    int map_z,
    int32_t* out)
{
    assert(out);
    if( !s_web_map_keys )
        return 0;
    return ToriPlatform_MapKeys_Get(s_web_map_keys, map_x, map_z, out, NULL);
}

/* An earlier session's persisted key, read by the executor: into the store as
 * SENT (it was sent, or warmed, then), not persisted again. */
EMSCRIPTEN_KEEPALIVE void
ToriRS_WebApi_MapKeyLearned(
    int map_x,
    int map_z,
    const int32_t* key)
{
    assert(key);
    /* The executor asks only for a cache that encrypts (asyncio.h). */
    assert(s_web_map_keys);
    ToriPlatform_MapKeys_Put(s_web_map_keys, map_x, map_z, key, TORIPLATFORM_MAP_KEY_SENT);
}

/* A keyed read of maps group `archive_id` (whose table is `table`) would not
 * decrypt with `key`: refuse it. The square whose effective key changed (for
 * the executor to persist), or -1. */
EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_MapKeyRefuse(
    struct RSCache_ReferenceTable* table,
    int archive_id,
    const int32_t* key)
{
    int identifier;

    assert(table);
    assert(key);
    if( !s_web_map_keys || !RSCache_ReferenceTableHasArchive(table, archive_id) )
        return -1;
    identifier = RSCache_ReferenceTableIdentifier(table, archive_id);
    for( int x = 0; x < 256; x++ )
        for( int z = 0; z < 256; z++ )
        {
            char name[16];

            snprintf(name, sizeof(name), "l%d_%d", x, z);
            if( RSCache_ArchiveNameHashDat2(name) != identifier )
                continue;
            return ToriPlatform_MapKeys_Refuse(s_web_map_keys, x, z, key)
                       ? ToriPlatform_MapKeys_Square(x, z)
                       : -1;
        }
    return -1;
}

/* platform_web_io.js: persist square `square`'s effective key (or none). 1
 * when the page has a store to write to. */
extern int
PlatformWeb_MapKeyStore(
    struct PlatformWeb_IO* px,
    int square);

int
PlatformWeb_IO_MapKeyPut(
    struct PlatformWeb_IO* px,
    int map_x,
    int map_z,
    int32_t const key[4])
{
    assert(key);
    if( !s_web_map_keys )
        return 0;
    if( !ToriPlatform_MapKeys_Put(s_web_map_keys, map_x, map_z, key, TORIPLATFORM_MAP_KEY_SENT) )
        return 0;
    PlatformWeb_MapKeyStore(px, ToriPlatform_MapKeys_Square(map_x, map_z));
    return 1;
}

int
PlatformWeb_IO_MapKeyPersist(
    struct PlatformWeb_IO* px,
    int map_x,
    int map_z)
{
    int32_t key[4];

    if( !s_web_map_keys || !ToriPlatform_MapKeys_Get(s_web_map_keys, map_x, map_z, key, NULL) )
        return 0;
    return PlatformWeb_MapKeyStore(px, ToriPlatform_MapKeys_Square(map_x, map_z));
}

/**
 * The disk table id this cache's branch keeps a logical table at.
 *
 * The client addresses tables by ROLE (`enum RSCache_Dat2Table`) and the cache
 * addresses them by idx number, and the two agree only for 0..15 — OldSchool
 * ships client defaults at 17 where the role's own ordinal is 31, and its
 * world map tables sit where RS2 keeps npc/obj/seq. The desktop executor
 * resolves this against the open disk before it reads anything
 * (platform_x_io.c, dat2_resolve_table); a browser has no disk, so it asks
 * here and gets the same answer from the same table.
 *
 * `game` is what the boot manifest named, handed over by InitCacheId.
 * Returns RSCACHE_DAT2_DISK_TABLE_ABSENT (-1) for a role this branch has no
 * table for, which is a read that must not be attempted rather than an error.
 */
EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_Dat2TableDiskId(
    int game,
    int logical_table)
{
    return RSCache_Dat2DiskTableForGame(game, (enum RSCache_Dat2Table)logical_table);
}

/**
 * Attach the reference table's metadata (file count and ids) to a decoded
 * archive.
 *
 * Separate from the decode because it needs a DIFFERENT container -- the
 * table's -- which the executor may still be fetching when the group arrives.
 * Splitting it lets JS order those two reads however it likes.
 *
 * An archive with no entry in the table is left as it is rather than reported:
 * a hand-patched cache has idx records the table never described, and the
 * client already treats that as a missing archive rather than a fatal one.
 */
EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_ArchiveApplyMetadata(
    struct RSCache_Dat2DiskArchive* archive,
    struct RSCache_ReferenceTable* table)
{
    assert(archive);
    assert(table);
    return RSCache_Dat2DiskArchiveInitMetadataFromTable(table, archive) ? 1 : 0;
}

/**
 * Whether `table` lists the group at all.
 *
 * Asked before a group is fetched, because over JS5 a missing group is not a
 * failed read: the server answers it by closing the connection, the page
 * reconnects and re-sends it, and the read never ends. A disk read of the same
 * group just fails, and this makes the browser's do the same.
 */
EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_ReferenceTableHasArchive(
    struct RSCache_ReferenceTable const* table,
    int archive_id)
{
    assert(table);
    return RSCache_ReferenceTableHasArchive(table, archive_id) ? 1 : 0;
}

/**
 * Decode a reference table straight out of its raw container.
 *
 * Both steps in one call on purpose. A reference table arrives as an ordinary
 * container and has to be decompressed exactly like any other, but the
 * intermediate archive is rscache's business: exposing it would mean the
 * executor reading `data` and `data_size` out of a struct, and then the archive
 * layout would be part of this seam for no reason other than to hand it
 * straight back.
 */
EMSCRIPTEN_KEEPALIVE struct RSCache_ReferenceTable*
ToriRS_WebApi_ReferenceTableFromContainer(
    uint8_t* container,
    int size,
    int table_id)
{
    /* How many times each table has been decoded this session: the client's
     * copy and the executor's metadata copy are two (platform_web_io.js
     * refTableDecode), and any more is a decode somebody did not share. */
    static int decodes[256];
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_ReferenceTable* table;
    double t0, t1, t2;
    int compression;
    int unpacked;

    assert(container);
    assert(table_id >= 0);
    assert(table_id < 256);
    compression = size > 0 ? container[0] : -1;
    t0 = emscripten_get_now();
    /* Never keyed: the master index and the reference tables are plain, and a
     * key applied to plain data corrupts rather than fails. */
    archive = web_api_archive_decode(container, size, table_id, 255, NULL);
    t1 = emscripten_get_now();
    if( !archive )
    {
        TORI_TELEM_EVENT(WEB_EVENTS, 
            "ref_table_decode",
            "{\"table\":%d,\"ok\":0,\"comp\":%d,\"packed\":%d,\"decompress_ms\":%.1f}",
            table_id,
            compression,
            size,
            t1 - t0);
        return NULL;
    }

    unpacked = archive->data_size;
    table = RSCache_ReferenceTableNewDecode(archive->data, archive->data_size);
    LongFrame_RefTable((uint64_t)(t0 * 1000.0));
    RSCache_Dat2DiskArchiveFree(archive);
    t2 = emscripten_get_now();

    /*
     * Where a reference table's time goes, per table: decompressing the
     * container (bzip2 or gzip) and parsing its entries. On a browser
     * without a JIT both run interpreted and the boot's "Checking for
     * updates" is mostly these (2026-11-23, the Kindle); the page's
     * ref_table_read says what the read before them cost.
     */
    decodes[table_id]++;
    TORI_TELEM_EVENT(WEB_EVENTS, 
        "ref_table_decode",
        "{\"table\":%d,\"ok\":%d,\"n\":%d,\"comp\":%d,\"packed\":%d,\"raw\":%d,"
        "\"groups\":%d,\"decompress_ms\":%.1f,\"parse_ms\":%.1f}",
        table_id,
        table ? 1 : 0,
        decodes[table_id],
        compression,
        size,
        unpacked,
        table ? table->id_count : 0,
        t1 - t0,
        t2 - t1);
    return table;
}

/*
 * A decoded table's per-group CRC and version, for the live reload's re-prime
 * (platform_web_io.js `referenceListing`, src/web/torirs_js5.js
 * `invalidateArchive`): the stored copy of a group is valid while the CRC of
 * its container matches the table's, which is the test the native JS5 client
 * makes of its sparse copy (js5.c). The decode stays here; JS only reads the
 * three numbers per listed group.
 *
 * ArchiveCount is the id span (one past the largest id); an id inside it may
 * still be a hole, which ReferenceTableHasArchive answers.
 */
EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_ReferenceTableArchiveCount(struct RSCache_ReferenceTable const* table)
{
    assert(table);
    return table->archive_count;
}

EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_ReferenceTableArchiveCrc(
    struct RSCache_ReferenceTable const* table,
    int archive_id)
{
    assert(table);
    assert(RSCache_ReferenceTableHasArchive(table, archive_id));
    return RSCache_ReferenceTableCrc(table, archive_id);
}

EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_ReferenceTableArchiveVersion(
    struct RSCache_ReferenceTable const* table,
    int archive_id)
{
    assert(table);
    assert(RSCache_ReferenceTableHasArchive(table, archive_id));
    return RSCache_ReferenceTableVersion(table, archive_id);
}

/* A table decoded only to be read (the re-prime's listing) and never handed to
 * the queue: the executor frees it itself. */
EMSCRIPTEN_KEEPALIVE void
ToriRS_WebApi_ReferenceTableFree(struct RSCache_ReferenceTable* table)
{
    RSCache_ReferenceTableFree(table);
}

/**
 * The CRC-32 a master index (255/255) lists for this reference-table
 * container: over the framed container, never a revision trailer -- the span
 * RSCache_MasterIndexBuild and the server's JS5 store hash. What the login
 * block states for the table (platform_web_io.js archiveCrcsGather; the
 * desktop's PlatformX_IO_ArchiveCrcs). 1 with `*out_crc`, or 0 when the
 * bytes are not a container.
 */
EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_ReferenceContainerCrc(
    const uint8_t* container,
    int size,
    uint32_t* out_crc)
{
    size_t length = 0;

    assert(container);
    assert(size > 0);
    assert(out_crc);
    if( !RSCache_ArchiveRawContainerLength(container, (size_t)size, &length) )
        return 0;
    *out_crc = RSCache_Crc32Buffer(container, length);
    return 1;
}

/*
 * Sizes the queue reports in `data_size` for these two kinds.
 *
 * The client's readers cast `data` and never walk it by length, so these are
 * what platform_x_io.c has always written there rather than a measurement JS
 * could take. Asked of C rather than hard-coded in JS for the reason every
 * other offset in this seam is: a struct that gains a field must not need a
 * second edit somewhere that cannot see it.
 */
EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_ArchiveStructSize(void)
{
    return (int)sizeof(struct RSCache_Dat2DiskArchive);
}

EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_ReferenceTableStructSize(void)
{
    return (int)sizeof(struct RSCache_ReferenceTable);
}

/**
 * Decode one raw dat1 container into the archive the queue expects.
 *
 * The dat1 counterpart of ToriRS_WebApi_ArchiveDecode, and a separate entry
 * point rather than a branch inside it because the two produce DIFFERENT
 * TYPES: a dat2 read fills the item with a Dat2DiskArchive and a dat1 read
 * with a Dat1DiskArchive, and the item's data_size says which. One function
 * returning "whichever" would leave the caller to guess the size, which is
 * exactly the thing the executor must not do.
 *
 * `container`/`size` are the bytes the server serves for (table, archive):
 * the jag file for the config table, and the STORED -- still compressed --
 * file for every other. The format is derived here rather than sent, because
 * it is a function of the table and a wire field would be a second statement
 * of the same fact, free to disagree with the first.
 *
 * Returns NULL when the container does not decode. A read failure, not a
 * crash: a truncated download and a mis-addressed archive both land here, and
 * the client recovers by failing the one item.
 */
EMSCRIPTEN_KEEPALIVE struct RSCache_Dat1DiskArchive*
ToriRS_WebApi_Dat1ArchiveDecode(
    uint8_t* container,
    int size,
    int table_id,
    int archive_id)
{
    struct RSCache_Dat1DiskArchive* archive;
    struct RSCache_Dat2DiskArchive raw = { 0 };
    enum RSCache_ArchiveFormat format;

    if( size <= 0 )
        return NULL;
    assert(container);

    format = table_id == RSCACHE_DAT1_DISK_TABLE_CONFIGS ? RSCACHE_ARCHIVE_FORMAT_DAT_MULTIFILE
                                                         : RSCACHE_ARCHIVE_FORMAT_DAT;

    /* Decompression works in place and replaces `data`, so it is handed a copy
     * it may own -- borrowing the JS-side buffer would hand rscache a pointer
     * it is entitled to free. */
    raw.data = RSCACHE_MALLOC((size_t)size);
    assert(raw.data);
    memcpy(raw.data, container, (size_t)size);
    raw.data_size = size;
    raw.table_id = table_id;
    raw.archive_id = archive_id;

    /* A jag archive is not compressed at this layer -- its files are, and the
     * jag reader above unpacks them. Everything else arrives gzipped. */
    uint64_t const lf_t0 = LongFrame_Now();
    if( format != RSCACHE_ARCHIVE_FORMAT_DAT_MULTIFILE &&
        !RSCache_ArchiveDecompressDat(&raw, format) )
    {
        RSCACHE_FREE(raw.data);
        return NULL;
    }

    /* lib:rscache: freed by RSCache_Dat1DiskArchiveFree. */
    archive = RSCACHE_CALLOC(1, sizeof(*archive));
    assert(archive);
    LongFrame_Archive((uint64_t)raw.data_size, lf_t0);
    archive->data = raw.data;
    archive->data_size = raw.data_size;
    archive->archive_id = archive_id;
    archive->table_id = table_id;
    archive->format = format;
    return archive;
}

EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_Dat1ArchiveStructSize(void)
{
    return (int)sizeof(struct RSCache_Dat1DiskArchive);
}

/**
 * Free a decoded archive.
 *
 * For the executor's own error paths only -- an archive that reached the queue
 * belongs to the task that asked for it. This exists because JS can produce an
 * archive and then fail to place it (a heap that could not grow), and dropping
 * the pointer would leak the decompressed group.
 */
EMSCRIPTEN_KEEPALIVE void
ToriRS_WebApi_ArchiveFree(struct RSCache_Dat2DiskArchive* archive)
{
    RSCache_Dat2DiskArchiveFree(archive);
}

/*
 * The executor's decoded-archive LRU (platform_web_io.js) holds one reference
 * to each archive it keeps and hands the consumer another: the consumer's
 * Free is then a release, and the archive lives until both are gone -- the
 * same arrangement the desktop executor's LRU has with its consumers.
 */
EMSCRIPTEN_KEEPALIVE void
ToriRS_WebApi_ArchiveRetain(struct RSCache_Dat2DiskArchive* archive)
{
    assert(archive);
    RSCache_Dat2DiskArchiveRetain(archive);
}

/* What the LRU's byte budget counts: the decoded payload. */
EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_ArchiveDataSize(struct RSCache_Dat2DiskArchive const* archive)
{
    assert(archive);
    return archive->data_size;
}

/*
 * CacheProvider_SetArchiveInvalidateHook's shape around the JS library's
 * PlatformWeb_IO_InvalidateArchive (platform_web_io.js), registered in main.c
 * after App_Init: a C function, so the provider holds a plain table entry and
 * not the address of a JS import. `user` is the IO handle.
 */
/**
 * Print the CS2 jit cache's `cs2jit:` line now (docs/archive/2026-11/CS2_JIT.md section 5):
 * the page or tools/web/browser_probe.py --log asks for it, since a tab has
 * no shutdown to print one at. Returns 0 when there is no cache (the jit or
 * its cache is off).
 */
EMSCRIPTEN_KEEPALIVE int
torirs_cs2jit_report(void)
{
    return CS2JitCache_ReportActive("request") ? 1 : 0;
}

void
PlatformWeb_IO_ArchiveInvalidateHook(
    void* user,
    int index,
    int archive)
{
    assert(user);
    PlatformWeb_IO_InvalidateArchive((struct PlatformWeb_IO*)user, index, archive);
}

/*
 * THE WORKER THREAD'S IO CHANNEL, the page's executor's side
 * (platform/platform_worker_decode.h). platform_web_io.js asks Could before
 * it decodes a large group, sends it, and takes the answers in its pump;
 * this keeps the channel and builds the archive from the decoded bytes, as
 * web_api_archive_decode would have (the page applies the metadata).
 */
static struct ToriPlatform_WorkerDecode* s_web_decode;

struct WebDecodeRow
{
    uint32_t token;
    int table;
    int archive;
};
static struct WebDecodeRow* s_web_decode_rows;
static int s_web_decode_row_count;
static int s_web_decode_row_cap;

void
PlatformWeb_IO_SetWorkerThread(
    struct PlatformWeb_IO* px,
    struct ToriPlatform_WorkerThread* thread)
{
    (void)px;
    assert(thread);
    assert(!s_web_decode);
    /* dat2 only: InitCacheId named the cache before the App's workers. */
    if( s_web_profile.epoch != RSCACHE_EPOCH_DAT2 || !RSCache_ProfileIsIdentified(&s_web_profile) )
        return;
    s_web_decode = ToriPlatform_WorkerDecode_New(thread, &s_web_profile, "idb");
}

bool
PlatformWeb_IO_WorkerDecodeStats(
    struct PlatformWeb_IO const* px,
    struct ToriPlatform_WorkerDecodeStats* out)
{
    (void)px;
    assert(out);
    if( !s_web_decode )
        return false;
    *out = ToriPlatform_WorkerDecode_Stats(s_web_decode);
    return true;
}

/* Could the read of `item` (of batch `io`) go to the worker thread? The size
 * is the page's to check (TORIPLATFORM_WORKER_DECODE_MIN_BYTES). */
EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_WorkerDecodeCould(
    struct ToriRS_IOBatch const* io,
    struct ToriRS_IOItem const* item)
{
    assert(io);
    assert(item);
    /* No channel yet (before the page starts the worker): served inline. */
    if( !s_web_decode )
        return 0;
    return ToriPlatform_WorkerDecode_Could(s_web_decode, io, item);
}

/* The channel's counters on the console (a driver's eval, a session's end). */
EMSCRIPTEN_KEEPALIVE void
ToriRS_WebApi_WorkerDecodeReport(void)
{
    if( s_web_decode )
        ToriPlatform_WorkerDecode_Report(s_web_decode, "page");
}

EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_WorkerDecodeMinBytes(void)
{
    return TORIPLATFORM_WORKER_DECODE_MIN_BYTES;
}

/* Send `item`'s group (on-disk `table`, `archive`): a token, or 0 (decode
 * on the page). */
EMSCRIPTEN_KEEPALIVE uint32_t
ToriRS_WebApi_WorkerDecodeSend(
    struct ToriRS_IOItem const* item,
    int table,
    int archive)
{
    uint32_t token;

    assert(item);
    assert(s_web_decode);
    token = ToriPlatform_WorkerDecode_Send(s_web_decode, item->u.cache.table_id, archive);
    if( !token )
        return 0;
    if( s_web_decode_row_count == s_web_decode_row_cap )
    {
        s_web_decode_row_cap = s_web_decode_row_cap ? s_web_decode_row_cap * 2 : 8;
        s_web_decode_rows = ToriMem_Realloc(
            ToriMem_Net(), s_web_decode_rows, (size_t)s_web_decode_row_cap * sizeof(*s_web_decode_rows));
        assert(s_web_decode_rows);
    }
    s_web_decode_rows[s_web_decode_row_count].token = token;
    s_web_decode_rows[s_web_decode_row_count].table = table;
    s_web_decode_rows[s_web_decode_row_count].archive = archive;
    s_web_decode_row_count++;
    return token;
}

/* One answer: out[0] its token, out[1] the archive (decoded on the thread),
 * or 0 when the page must decode it itself (not resident, failed, the
 * thread lost). 0 when none has come. */
EMSCRIPTEN_KEEPALIVE int
ToriRS_WebApi_WorkerDecodeTake(int32_t* out)
{
    struct ToriPlatform_WorkerDecodeResult result;
    struct RSCache_Dat2DiskArchive* archive = NULL;
    int at;

    assert(out);
    if( !s_web_decode || !ToriPlatform_WorkerDecode_Take(s_web_decode, &result) )
        return 0;
    for( at = 0; at < s_web_decode_row_count; at++ )
        if( s_web_decode_rows[at].token == result.token )
            break;
    assert(at < s_web_decode_row_count && "an answer for a group the page did not send");
    if( result.status == TORIPLATFORM_WORKER_DECODE_OK )
    {
        /* lib:rscache: freed by RSCache_Dat2DiskArchiveFree, as a decode's. */
        archive = RSCACHE_CALLOC(1, sizeof(*archive));
        assert(archive);
        archive->data = result.bytes;
        archive->data_size = result.size;
        archive->table_id = s_web_decode_rows[at].table;
        archive->archive_id = s_web_decode_rows[at].archive;
    }
    s_web_decode_rows[at] = s_web_decode_rows[--s_web_decode_row_count];
    out[0] = (int32_t)result.token;
    out[1] = (int32_t)(intptr_t)archive;
    return 1;
}

#endif /* __EMSCRIPTEN__ */
