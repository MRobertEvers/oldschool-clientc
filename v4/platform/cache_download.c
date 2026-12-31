#include "platform/cache_download.h"

#include "io/io_item.h"
#include "js5/js5.h"
#include "js5/js5_rscache.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/platform_window.h"
#include "platform/sockstream.h"
#include "telemetry/telemetry.h"
#include <arpa/inet.h>

#include <assert.h>
#include <netdb.h>
#include <rscache.h>
#include <stdio.h>
#include <string.h>

enum
{
    TABLES = RSCACHE_DAT2_DISK_TABLE_CAPACITY,
    LIST_TABLE = 255, /* the table of the lists */
    RETRY_MS = 1000,
    CONNECT_TIMEOUT_MS = 5000,
    /* A phone that has changed its network is never told so by the old connection. */
    RECEIVE_TIMEOUT_MS = 10000
};

struct CacheDownload
{
    struct Js5RscacheStorage storage;
    struct Js5StorageOps disk; /* v3's, for it */
    struct Js5TransportOps net;
    struct Js5Client* client; /* NULL: it gave up, and there is a new one at `retry_ms` */
    uint64_t retry_ms;
    char host[128];
    bool is_address; /* so its name is never looked up again, which can take seconds */
    struct Js5Config config;
    int requested_lists; /* the tables whose list was asked for: some a pump, for each is decoded */
    int checked_lists;   /* those that have come, or that the server has not */
    int max_checked_lists; /* the most that `tested` has been */
    bool has_all;          /* lists */
    bool is_ticking;       /* v3's client looks through the whole cache; see read_raw */
    uint64_t deadline_us;  /* no byte is read after it */
    uint64_t received;     /* bytes */
    bool logged_high_group;
    enum Js5Error last_error; /* the last reason for giving up */
};

/* ---- the disk ---- */

/* v3's client reads and tests every group of the cache once, a few in each tick. Here a group is
 * tested when it is first asked for: so while it ticks, nothing but the lists is there. */
static int
read_raw(
    void* user,
    int table,
    int group,
    uint8_t** data,
    size_t* size)
{
    struct CacheDownload* const f = user;

    *data = NULL;
    *size = 0;
    if( f->is_ticking && table != LIST_TABLE )
        return JS5_STORAGE_MISSING;
    /* v3 gives up on what cannot be read. It comes anew. */
    return f->disk.read_raw(&f->storage, table, group, data, size) == JS5_STORAGE_OK
               ? JS5_STORAGE_OK
               : JS5_STORAGE_MISSING;
}

static void
release_raw(
    void* user,
    uint8_t* data)
{
    struct CacheDownload* const f = user;

    f->disk.release_raw(&f->storage, data);
}

/* NULL: none is stored, or none that can be read. */
static struct RSCache_ReferenceTable*
read_stored_list(
    struct CacheDownload* f,
    int table)
{
    struct RSCache_Dat2DiskArchive* const packed =
        RSCache_Dat2DiskArchiveNewLoadRaw(f->storage.disk, LIST_TABLE, table);
    struct RSCache_ReferenceTable* list = NULL;

    if( packed && RSCache_ArchiveDecryptDecompress(packed, NULL) )
        list = RSCache_ReferenceTableNewDecode(packed->data, packed->data_size);
    RSCache_Dat2DiskArchiveFree(packed);
    return list;
}

static bool
is_same_version(
    struct RSCache_ReferenceTable const* was,
    struct RSCache_ReferenceTable const* is,
    int group)
{
    return was && RSCache_ReferenceTableHasArchive(was, group) &&
           RSCache_ReferenceTableHasArchive(is, group) &&
           RSCache_ReferenceTableCrc(was, group) == RSCache_ReferenceTableCrc(is, group) &&
           RSCache_ReferenceTableVersion(was, group) == RSCache_ReferenceTableVersion(is, group);
}

/* Off the disk with the groups that the new list has otherwise: their places in the index are
 * emptied. */
static void
remove_changed_groups(
    struct CacheDownload* f,
    int table,
    struct RSCache_ReferenceTable const* is)
{
    static uint8_t const nowhere[6] = { 0 };
    struct RSCache_ReferenceTable* const was = read_stored_list(f, table);
    char path[1024];
    uint8_t place[6];
    FILE* index;
    int dropped = 0;

    snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", f->storage.directory, table);
    index = fopen(path, "r+b");
    for( int group = 0; index && fread(place, sizeof(place), 1, index) == 1; group++ )
    {
        if( memcmp(place, nowhere, sizeof(place)) == 0 || is_same_version(was, is, group) ||
            group > UINT16_MAX )
            continue; /* the last: it could not come again, see request_group */
        (void)fseek(index, -(long)sizeof(place), SEEK_CUR);
        (void)fwrite(nowhere, sizeof(nowhere), 1, index);
        (void)fseek(index, 0, SEEK_CUR);
        dropped++;
    }
    if( index )
        fclose(index);
    if( dropped > 0 )
        TORIRS_LOG(
            "fetch: table %d has another version: %d groups are out of date\n", table, dropped);
    RSCache_ReferenceTableFree(was);
}

static int
install_list(
    void* user,
    int table,
    uint8_t const* container,
    size_t size)
{
    struct CacheDownload* const f = user;
    struct RSCache_Dat2DiskArchive packed = { .data_size = (int)size };
    struct RSCache_ReferenceTable* is = NULL;

    packed.data = RSCACHE_MALLOC(size);
    assert(packed.data);
    memcpy(packed.data, container, size);
    if( RSCache_ArchiveDecryptDecompress(&packed, NULL) )
        is = RSCache_ReferenceTableNewDecode(packed.data, packed.data_size);
    RSCACHE_FREE(packed.data);
    if( !is )
        return JS5_STORAGE_ERROR;
    /* Before the list itself, whose installation has the disk look at the index again. */
    remove_changed_groups(f, table, is);
    RSCache_ReferenceTableFree(is);
    return f->disk.install_reference(&f->storage, table, container, size);
}

static int
activate_list(
    void* user,
    int table,
    uint8_t const* container,
    size_t size)
{
    struct CacheDownload* const f = user;

    return f->disk.activate_reference(&f->storage, table, container, size);
}

static int
install_group(
    void* user,
    int table,
    int group,
    uint8_t const* container,
    size_t size,
    uint32_t version)
{
    struct CacheDownload* const f = user;

    return f->disk.install_group(&f->storage, table, group, container, size, version);
}

static struct Js5StorageOps const k_storage = {
    .read_raw = read_raw,
    .release_raw = release_raw,
    .install_reference = install_list,
    .activate_reference = activate_list,
    .install_group = install_group,
};

/* ---- the network ---- */

static void
resolve_host(struct CacheDownload* f)
{
    struct addrinfo const hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM };
    struct addrinfo* found = NULL;

    if( f->is_address )
        return;
    if( getaddrinfo(f->host, NULL, &hints, &found) == 0 && found )
        f->is_address = inet_ntop(
                            AF_INET,
                            &((struct sockaddr_in*)found->ai_addr)->sin_addr,
                            f->host,
                            sizeof(f->host)) != NULL;
    if( found )
        freeaddrinfo(found);
}

static void*
open_connection(
    void* user,
    char const* host,
    int port,
    int timeout_ms)
{
    struct CacheDownload* const f = user;
    struct SockStream* const stream = sockstream_new();

    resolve_host(f);
    sockstream_connect(stream, f->host, port, timeout_ms / 1000);
    return stream;
}

static int
poll_connection(
    void* user,
    void* stream)
{
    int const is = sockstream_poll_connect(stream);

    return is == SOCKSTREAM_CONNECT_SUCCESS ? 1 : is == SOCKSTREAM_CONNECT_INFLIGHT ? 0 : -1;
}

static int
read_connection(
    void* user,
    void* stream,
    uint8_t* data,
    size_t size)
{
    struct CacheDownload* const f = user;
    int count;

    if( PlatformWindow_TicksUs() >= f->deadline_us )
        return 0;
    count = sockstream_recv(stream, data, (int)size);
    if( count > 0 )
    {
        f->received += (uint64_t)count;
        return count;
    }
    return count == SOCKSTREAM_ERROR_NODATA && sockstream_is_connected(stream) ? 0 : -1;
}

static int
write_connection(
    void* user,
    void* stream,
    uint8_t const* data,
    size_t size)
{
    int const count = sockstream_send(stream, data, (int)size);

    if( count >= 0 )
        return count;
    return sockstream_lasterror(stream) == SOCKSTREAM_ERROR_WOULDBLOCK ? 0 : -1;
}

static void
close_connection(
    void* user,
    void* stream)
{
    sockstream_free(stream);
}

static struct Js5TransportOps const k_net = {
    .open = open_connection,
    .poll_connect = poll_connection,
    .read = read_connection,
    .write = write_connection,
    .close = close_connection,
};

/* ---- the link ---- */

static void
start_client(struct CacheDownload* f)
{
    f->client = Js5ClientNew(&f->config, &k_net, f, &k_storage, f);
    assert(f->client);
    f->requested_lists = 0;
    f->checked_lists = 0;
    f->has_all = false;
}

struct CacheDownload*
CacheDownload_New(
    struct RSCache_Dat2Disk* disk,
    struct CacheDownloadSource const* from)
{
    struct CacheDownload* const f = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(*f));
    int failed;

    assert(f);
    assert(disk);
    assert(from);
    assert(strlen(from->host) < sizeof(f->host));
    failed = sockstream_init();
    assert(!failed);
    (void)failed;
    snprintf(f->host, sizeof(f->host), "%s", from->host);
    (void)Js5RscacheStorageInit(&f->storage, disk, disk->directory);
    f->disk = Js5RscacheStorageOperations();
    Js5ConfigInit(&f->config);
    f->config.host = f->host;
    f->config.primary_port = (uint16_t)from->port;
    f->config.fallback_port = (uint16_t)from->fallback_port;
    f->config.revision = (uint32_t)from->revision;
    f->config.connect_timeout_ms = CONNECT_TIMEOUT_MS;
    f->config.inactivity_timeout_ms = RECEIVE_TIMEOUT_MS;
    f->config.reconnect_delay_ms = RETRY_MS;
    f->config.local_scan_budget = UINT32_MAX; /* read_raw: it finds nothing, and is over at once */
    f->config.max_response_bytes = 16u * 1024 * 1024; /* a group that is not packed */
    f->config.background_fill = false;
    start_client(f);
    return f;
}

void
CacheDownload_Free(struct CacheDownload* f)
{
    if( !f )
        return;
    if( ToriTelemetry_Level(TORI_TELEM_SRC_MEM) > 0 )
        TORI_TELEM_LINE(
            MEM, "fetch: %.0f KB came over the network\n", (double)f->received / 1024.0);
    Js5ClientFree(f->client);
    Js5RscacheStorageClear(&f->storage);
    ToriMem_Free(ToriMem_Net(), f);
}

/* v3's client is over after four wrong answers in a row, or bytes that are no answer. */
static void
stop_client(
    struct CacheDownload* f,
    uint64_t now_ms)
{
    struct Js5Progress is;

    Js5ClientGetProgress(f->client, &is);
    if( is.last_error != f->last_error )
        TORIRS_ERR(
            "fetch: the cache's server at port %d: %s; trying again every %d s\n",
            is.current_port,
            is.last_error == JS5_ERROR_OUT_OF_DATE   ? "it has another revision"
            : is.last_error == JS5_ERROR_STORAGE     ? "what came cannot be written to the disk"
            : is.last_error == JS5_ERROR_CONNECT     ? "it does not answer"
            : is.last_error == JS5_ERROR_TIMEOUT     ? "it does not answer"
            : is.last_error == JS5_ERROR_IO          ? "the connection was lost"
            : is.last_error == JS5_ERROR_SERVER_FULL ? "it is full"
                                                     : "what came is wrong",
            RETRY_MS / 1000);
    f->last_error = is.last_error;
    Js5ClientFree(f->client);
    f->client = NULL;
    f->retry_ms = now_ms + RETRY_MS;
}

/* The next table's list: from the disk if it is as the server's, else asked for. */
static void
request_next_list(struct CacheDownload* f)
{
    bool const good = Js5ClientRegisterArchive(f->client, f->requested_lists++, false, true);

    assert(good || Js5ClientState(f->client) == JS5_STATE_FAILED);
    (void)good;
}

void
CacheDownload_PumpNetwork(
    struct CacheDownload* f,
    uint32_t us)
{
    uint64_t const now_ms = PlatformWindow_Ticks64();
    struct Js5Completion came;

    assert(f);
    if( !f->client && now_ms < f->retry_ms )
        return;
    if( !f->client )
        start_client(f);
    f->deadline_us = PlatformWindow_TicksUs() + us;
    /* The first asks for the list of lists: the others when that has come. */
    while( f->requested_lists == 0 || (f->requested_lists < TABLES && f->checked_lists > 0 &&
                                       PlatformWindow_TicksUs() < f->deadline_us) )
        request_next_list(f);
    f->is_ticking = true;
    if( Js5ClientTick(f->client, now_ms) < 0 )
    {
        f->is_ticking = false;
        stop_client(f, now_ms);
        return;
    }
    f->is_ticking = false;
    while( Js5ClientNextCompletion(f->client, &came) )
        f->checked_lists += came.kind == JS5_COMPLETION_REFERENCE_READY ||
                            came.kind == JS5_COMPLETION_ARCHIVE_EMPTY;
    f->max_checked_lists =
        f->checked_lists > f->max_checked_lists ? f->checked_lists : f->max_checked_lists;
    f->has_all = f->requested_lists == TABLES && Js5ClientMetadataReady(f->client);
}

int
CacheDownload_GetCheckedPercent(struct CacheDownload const* f)
{
    assert(f);
    return f->has_all ? 100 : f->max_checked_lists * 99 / TABLES;
}

void
CacheDownload_HandleTableChanged(
    struct CacheDownload* f,
    int table)
{
    assert(f);
    assert(table >= 0);
    assert(table < TABLES);
    f->has_all = false;
    if( f->client )
        (void)Js5ClientInvalidateArchive(f->client, table);
}

/* ---- the reads ---- */

/* On the disk, or nowhere. A group past 65535, as worlds of ours have them, cannot be asked for:
 * the request has 16 bits for it. What the disk has of those is used as it is, and nothing else. */
static bool
request_group(
    struct CacheDownload* f,
    int table,
    int group,
    enum Js5Priority priority)
{
    enum Js5RequestResult const is = Js5ClientRequestGroup(f->client, table, group, priority);

    if( group > UINT16_MAX && !f->logged_high_group )
        TORIRS_LOG(
            "fetch: group %d of table %d: past 65535 none can be asked for over a network\n",
            group,
            table);
    f->logged_high_group |= group > UINT16_MAX;
    return is != JS5_REQUEST_QUEUED && is != JS5_REQUEST_DEFERRED;
}

bool
CacheDownload_IsReady(
    struct CacheDownload* f,
    struct ToriRS_IOItem const* item)
{
    bool const is_list = item->kind == TORIRS_IOK_REFERENCE_TABLE;
    bool const ahead = item->kind == TORIRS_IOK_CACHE_PREFETCH;
    int const* const ids = item->data;
    int count = 1;
    int table;
    bool has = true;

    assert(f);
    if( !is_list && !ahead && item->kind != TORIRS_IOK_CACHE &&
        item->kind != TORIRS_IOK_CACHE_GATHER )
        return true;
    if( !f->client || !f->has_all )
        return false;
    table = RSCache_Dat2DiskTableId(
        f->storage.disk,
        (enum RSCache_Dat2Table)(
            is_list ? item->u.reference_table.table_id : item->u.cache.table_id));
    if( table == RSCACHE_DAT2_DISK_TABLE_ABSENT )
        return true;
    if( is_list )
        return true;
    if( ahead )
        count = item->u.cache.archive_id;
    else if( item->kind == TORIRS_IOK_CACHE_GATHER )
        count = item->u.cache.count;
    for( int i = 0; i < count; i++ )
        has &= request_group(
            f,
            table,
            ahead ? ids[i] : item->u.cache.archive_id + i,
            ahead ? JS5_PRIORITY_NORMAL : JS5_PRIORITY_URGENT);
    return has && Js5ClientState(f->client) != JS5_STATE_FAILED;
}
