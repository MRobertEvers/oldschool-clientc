/*
 * platform/io.h in a browser: nothing is answered in the call that asks. PlatformIo_PumpIO starts
 * what is new in the queue (browser_reads.h) and gives it a number; what has come since the last
 * time it takes, and writes it into the request that has that number. The page itself never touches
 * a request.
 *
 * The lists of the cache's tables come first, each tested against the server's list of them all.
 * Until all are here no group is asked for: the CRC in its list is what says whether the copy in
 * this browser is still the right one. A server of 2004 has lists of another kind (cache_dat1.h).
 */
#include "bootmanifest/bootmanifest.h"
#include "io/io_item.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/io.h"
#include "platform/web/browser_reads.h"
#include "platform/web/cache_dat1.h"
#include "scheduler/io_queue.h"

#include <assert.h>
#include <emscripten.h>
#include <rscache.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    TABLES = 256,
    LIST_TABLE = 255,          /* the table that the lists of the others are the groups of */
    MAX_GROUPS = 65536,        /* what a request to the server has room for */
    TABLE_LIST_REQUEST = 1000, /* the numbers below are those of the tables, + 1 */
    FIRST_NUMBER = 1024        /* of the queue's requests */
};

struct TableList
{
    uint32_t crc;      /* 0: the server has no such table */
    bool is_requested; /* on its way */
    int version;       /* how many lists it has had */
    bool
        is_refreshing; /* it is another one than last time: what this browser has of it is tested */
    struct RSCache_ReferenceTable* list;
};

struct PlatformIo
{
    struct CacheDat1* dat1; /* a server of 2004. NULL: it is one of Old School */
    int game;
    struct TableList lists[TABLES];
    int listed; /* how many of them there are. 0: that is not known yet */
    int next_number;
    char const* account_url;
    Platform_IO* store; /* v3's library asks for one, and calls it for the keys of old maps alone */
};

/* The page's to ask: WebClient_GetGroupChecksum. */
static struct PlatformIo* g_io;

/* ---- the lists ---- */

static void
request_table_list(struct PlatformIo* io)
{
    int const group = LIST_TABLE;
    uint32_t const crc = 0;

    io->listed = 0;
    BrowserReads_StartGroups(TABLE_LIST_REQUEST, LIST_TABLE, &group, &crc, 1, BROWSER_GROUPS_READ);
}

static void
request_list(
    struct PlatformIo* io,
    int table)
{
    BrowserReads_StartGroups(
        table + 1, LIST_TABLE, &table, &io->lists[table].crc, 1, BROWSER_GROUPS_READ);
    io->lists[table].is_requested = true;
}

/* The bytes of a container that nothing else is in. NULL: they do not unpack. It takes `packed`. */
static struct RSCache_Dat2DiskArchive*
unpack_container(
    char* packed,
    int size)
{
    struct RSCache_Dat2DiskArchive* const archive = RSCACHE_CALLOC(1, sizeof(*archive));

    assert(archive);
    archive->data = packed;
    archive->data_size = size;
    if( RSCache_ArchiveDecryptDecompress(archive, NULL) )
        return archive;
    RSCache_Dat2DiskArchiveFree(archive);
    return NULL;
}

/* Of each table a CRC and a version, big end first. Those that have changed are asked for. */
static void
store_table_list(
    struct PlatformIo* io,
    char* packed,
    int size)
{
    struct RSCache_Dat2DiskArchive* const archive = unpack_container(packed, size);
    int count = archive ? archive->data_size / 8 : 0;

    if( count > LIST_TABLE )
        count = LIST_TABLE;
    if( count == 0 )
        TORIRS_ERR("cache: the server's list of tables cannot be read\n");
    for( int table = 0; table < count; table++ )
    {
        uint8_t const* const at = (uint8_t const*)archive->data + 8 * table;
        uint32_t const crc =
            (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
        struct TableList* const list = &io->lists[table];

        if( crc == list->crc && (list->list || crc == 0) )
            continue;
        list->crc = crc;
        RSCache_ReferenceTableFree(list->list);
        list->list = NULL;
        if( crc != 0 )
            request_list(io, table);
    }
    io->listed = count;
    RSCache_Dat2DiskArchiveFree(archive);
}

/* The background thread reads the store by itself and tests nothing. */
static void
refresh_stored_groups(
    struct TableList* list,
    int table)
{
    int const count = list->list->id_count;
    uint32_t* const crcs = ToriMem_Alloc(ToriMem_Net(), ((size_t)count + 1) * sizeof(*crcs));

    assert(crcs);
    for( int i = 0; i < count; i++ )
        crcs[i] = (uint32_t)RSCache_ReferenceTableCrc(list->list, list->list->ids[i]);
    BrowserReads_StartGroups(table + 1, table, list->list->ids, crcs, count, BROWSER_GROUPS_RENEW);
    ToriMem_Free(ToriMem_Net(), crcs);
    list->is_refreshing = true;
}

static void
store_list(
    struct PlatformIo* io,
    int table,
    char* packed,
    int size,
    bool is_new)
{
    struct RSCache_Dat2DiskArchive* const archive = unpack_container(packed, size);
    struct TableList* const list = &io->lists[table];

    list->is_requested = false;
    if( !archive )
    {
        TORIRS_ERR("cache: the list of table %d cannot be read\n", table);
        return;
    }
    list->list = RSCache_ReferenceTableNewDecode(archive->data, archive->data_size);
    list->version++;
    RSCache_Dat2DiskArchiveFree(archive);
    if( is_new )
        refresh_stored_groups(list, table);
}

int
PlatformIo_GetCheckedPercent(struct PlatformIo const* io)
{
    int waited_for = 0;

    assert(io);
    if( io->dat1 )
        return 100;
    if( io->listed == 0 )
        return 0;
    for( int i = 0; i < io->listed; i++ )
        waited_for += io->lists[i].is_requested || io->lists[i].is_refreshing;
    return 100 * (io->listed - waited_for) / io->listed;
}

int
PlatformIo_ListChecksums(
    struct PlatformIo* io,
    uint32_t* out,
    int capacity)
{
    int const count = io->listed < capacity ? io->listed : capacity;

    assert(out);
    for( int i = 0; i < count; i++ )
        out[i] = io->lists[i].list ? io->lists[i].crc : 0;
    return count;
}

/* For the background thread, which has asked the page for a group and has no lists. 0: the server
 * has no such group. */
EMSCRIPTEN_KEEPALIVE uint32_t
WebClient_GetGroupChecksum(
    int table,
    int group)
{
    struct TableList const* list;

    if( !g_io || table < 0 || table >= TABLES || group < 0 || group >= MAX_GROUPS )
        return 0;
    if( table == LIST_TABLE )
        return group < g_io->listed ? g_io->lists[group].crc : 0;
    list = &g_io->lists[table];
    if( !list->list || !RSCache_ReferenceTableHasArchive(list->list, group) )
        return 0;
    return (uint32_t)RSCache_ReferenceTableCrc(list->list, group);
}

/* ---- what is asked for ---- */

static void
fail_request(struct ToriRS_IOItem* item)
{
    item->pending = IO_DONE;
    item->error_code = -1;
}

static int
assign_request_number(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item)
{
    if( ++io->next_number >= IO_PLATFORM_NUMBERS )
        io->next_number = FIRST_NUMBER;
    return item->pending = io->next_number;
}

/* NULL: this revision has no such table, or the server has not. */
static struct RSCache_ReferenceTable*
find_list(
    struct PlatformIo* io,
    int logical_table,
    int* table)
{
    *table = RSCache_Dat2DiskTableForGame(io->game, (enum RSCache_Dat2Table)logical_table);
    return *table == RSCACHE_DAT2_DISK_TABLE_ABSENT ? NULL : io->lists[*table].list;
}

/* Those of `count` groups that the list has. A group that it has not is nowhere, and the server
 * would never answer. `groups` NULL: from `first` on. */
static void
request_groups(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item,
    int const* groups,
    int first,
    int count,
    enum BrowserGroups how)
{
    int table;
    struct RSCache_ReferenceTable* const list = find_list(io, item->u.cache.table_id, &table);
    int* const wanted = ToriMem_Alloc(ToriMem_Net(), (size_t)count * sizeof(*wanted));
    uint32_t* const crcs = ToriMem_Alloc(ToriMem_Net(), (size_t)count * sizeof(*crcs));
    int kept = 0;

    assert(wanted);
    assert(crcs);
    for( int i = 0; list && i < count; i++ )
    {
        int const group = groups ? groups[i] : first + i;

        if( group >= MAX_GROUPS || !RSCache_ReferenceTableHasArchive(list, group) )
            continue;
        wanted[kept] = group;
        crcs[kept++] = (uint32_t)RSCache_ReferenceTableCrc(list, group);
    }
    if( kept == 0 && item->kind == TORIRS_IOK_CACHE )
        fail_request(item);
    else
    {
        BrowserReads_StartGroups(assign_request_number(io, item), table, wanted, crcs, kept, how);
        item->data_size = io->lists[table < 0 ? 0 : table].version; /* until it is answered */
    }
    ToriMem_Free(ToriMem_Net(), wanted);
    ToriMem_Free(ToriMem_Net(), crcs);
}

static void
answer_list(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item)
{
    int table;
    struct RSCache_ReferenceTable* const list =
        find_list(io, item->u.reference_table.table_id, &table);

    if( !list )
    {
        fail_request(item);
        return;
    }
    item->data = RSCache_ReferenceTableShare(list);
    item->data_size = sizeof(*list);
    item->error_code = 0;
    item->pending = IO_DONE;
}

static bool
is_cache_request(struct ToriRS_IOItem const* item)
{
    return item->kind == TORIRS_IOK_CACHE || item->kind == TORIRS_IOK_CACHE_PREFETCH ||
           item->kind == TORIRS_IOK_CACHE_GATHER || item->kind == TORIRS_IOK_REFERENCE_TABLE;
}

/* The files of a server of 2004 are read one at a time. */
static void
start_dat1_read(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item)
{
    enum CacheDat1Finding finding = CACHE_DAT1_MISSING;
    uint32_t sum;
    int table;
    int file;

    if( item->kind == TORIRS_IOK_CACHE )
        finding = CacheDat1_FindFile(io->dat1, item, &table, &file, &sum);
    if( finding == CACHE_DAT1_NOT_YET )
        item->pending = IO_IN_PROGRESS;
    else if( finding == CACHE_DAT1_IN_MEMORY )
    {
        CacheDat1_AnswerFromMemory(io->dat1, item);
        item->pending = IO_DONE;
    }
    else if( finding == CACHE_DAT1_MISSING )
        fail_request(item);
    else
        BrowserReads_StartGroups(
            assign_request_number(io, item), table, &file, &sum, 1, BROWSER_GROUPS_READ);
}

static void
start_cache_read(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item)
{
    if( io->dat1 )
        start_dat1_read(io, item);
    else if( PlatformIo_GetCheckedPercent(io) < 100 )
        item->pending = IO_IN_PROGRESS;
    else if( item->kind == TORIRS_IOK_REFERENCE_TABLE )
        answer_list(io, item);
    else if( item->kind == TORIRS_IOK_CACHE )
        request_groups(io, item, NULL, item->u.cache.archive_id, 1, BROWSER_GROUPS_READ);
    else if( item->kind == TORIRS_IOK_CACHE_GATHER )
        request_groups(
            io, item, NULL, item->u.cache.archive_id, item->u.cache.count, BROWSER_GROUPS_READ);
    else /* it lends the ids, and how many they are is in the place of one */
        request_groups(io, item, item->data, 0, item->u.cache.archive_id, BROWSER_GROUPS_BRING);
}

/* "auth/...": to the account server (platform/account_server.h). NULL: it has no such route. */
static char const*
account_route(char const* path)
{
    static char const* const routes[][2] = {
        { "auth/token",    "/oauth/token"     },
        { "auth/play",     "/game/play"       },
        { "auth/revoke",   "/oauth/revoke"    },
        { "auth/user",     "/account/players" },
        { "auth/link",     "/account/link"    },
        { "auth/userplay", "/account/play"    },
    };

    for( size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++ )
        if( strcmp(routes[i][0], path) == 0 )
            return routes[i][1];
    return NULL;
}

static void
post_to_account_server(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item)
{
    char const* const route = account_route(item->u.script.path);
    char url[512];

    if( !route || !io->account_url )
    {
        TORIRS_LOG("io: no account server for '%s'\n", item->u.script.path);
        fail_request(item);
        return;
    }
    snprintf(url, sizeof(url), "%s%s", io->account_url, route);
    BrowserReads_StartPost(assign_request_number(io, item), url, item->data);
    item->data = NULL; /* the form is the Task's own */
    item->data_size = 0;
}

/* "files/...": what a plugin asks about the files that it has kept. */
static void
request_screenshots(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item)
{
    BrowserReads_StartScreenshotsRequest(
        assign_request_number(io, item),
        item->u.script.path + sizeof("files/") - 1,
        item->data ? item->data : "",
        item->data_size);
    item->data = NULL; /* it is the Task's own */
    item->data_size = 0;
}

static void
start_file_request(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item)
{
    char path[TORIRS_IOITEM_MAX_PATH + 16];

    if( item->kind == TORIRS_IOK_SCRIPT && strncmp(item->u.script.path, "auth/", 5) == 0 )
        post_to_account_server(io, item);
    else if( item->kind == TORIRS_IOK_SCRIPT && strncmp(item->u.script.path, "files/", 6) == 0 )
        request_screenshots(io, item);
    else if( item->kind == TORIRS_IOK_SCRIPT || item->kind == TORIRS_IOK_CONFIG_FILE )
    {
        snprintf(
            path,
            sizeof(path),
            "%s/%s",
            item->kind == TORIRS_IOK_SCRIPT ? "script" : "config",
            item->u.script.path);
        BrowserReads_StartFile(assign_request_number(io, item), BROWSER_FILE_SERVED, path);
    }
    else if( item->kind == TORIRS_IOK_FILE_READ )
        BrowserReads_StartFile(
            assign_request_number(io, item), BROWSER_FILE_PLAYER_DATA, item->u.file.path);
    else if( item->kind == TORIRS_IOK_WORLD_FILE )
        BrowserReads_StartFile(
            assign_request_number(io, item), BROWSER_FILE_WORLD, item->u.file.path);
    else if( item->kind == TORIRS_IOK_DERIVED_READ )
        BrowserReads_StartFile(
            assign_request_number(io, item), BROWSER_FILE_DERIVED, item->u.derived.name);
    else if( item->kind == TORIRS_IOK_FILE_WRITE )
        BrowserReads_StartWrite(
            assign_request_number(io, item),
            BROWSER_FILE_PLAYER_DATA,
            item->u.file.path,
            item->data,
            item->data_size);
    else if( item->kind == TORIRS_IOK_DERIVED_WRITE )
        BrowserReads_StartWrite(
            assign_request_number(io, item),
            BROWSER_FILE_DERIVED,
            item->u.derived.name,
            item->data,
            item->data_size);
    else /* the keys of maps before revision 237: nobody here has any */
        fail_request(item);
}

static void
do_v4_request(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item)
{
    if( (int)item->kind == IO_CHECK_CACHE )
    {
        struct IoCacheCheck* const check = item->data;

        if( !io->dat1 && item->pending != IO_IN_PROGRESS && check->changed_table >= 0 )
            request_table_list(io);
        check->percent = PlatformIo_GetCheckedPercent(io);
        item->pending = check->percent < 100 ? IO_IN_PROGRESS : IO_DONE;
    }
    else if( (int)item->kind == IO_STORE_MAP_KEYS )
        item->pending = IO_DONE;
    else if( (int)item->kind == IO_STORE_SERVER_MAP )
    {
        struct IoServerMap const* const map = item->data;

        if( io->dat1 )
            CacheDat1_StoreServerMap(io->dat1, map->square, map->locs, map->bytes, map->size);
        item->pending = IO_DONE;
    }
}

/* ---- what has come ---- */

/* A group as v3's readers take it: still packed, with what its list says of its files. */
static void
answer_group(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item,
    char* bytes,
    int size)
{
    struct RSCache_Dat2DiskArchive* archive;
    uint32_t group_size;
    int table;
    struct RSCache_ReferenceTable* const list = find_list(io, item->u.cache.table_id, &table);

    assert(size >= (int)sizeof(group_size));
    memcpy(&group_size, bytes, sizeof(group_size));
    if( group_size > 0 && io->dat1 )
    {
        CacheDat1_AnswerRead(io->dat1, item, bytes + sizeof(group_size), (int)group_size);
        return;
    }
    if( group_size == 0 || !list )
    {
        fail_request(item);
        return;
    }
    archive = RSCACHE_CALLOC(1, sizeof(*archive));
    assert(archive);
    archive->data = RSCACHE_MALLOC(group_size);
    assert(archive->data);
    memcpy(archive->data, bytes + sizeof(group_size), group_size);
    archive->data_size = (int)group_size;
    archive->table_id = table;
    archive->archive_id = item->u.cache.archive_id;
    (void)RSCache_Dat2DiskArchiveInitMetadataFromTable(list, archive);
    item->data = archive;
    item->data_size = sizeof(*archive);
}

/* As v3 has it: how many, the size of each (0: there is none), and the containers. In the answer
 * are only those that the list has. */
static void
answer_groups(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item,
    char const* bytes,
    int size)
{
    uint32_t const count = (uint32_t)item->u.cache.count;
    int table;
    struct RSCache_ReferenceTable* const list = find_list(io, item->u.cache.table_id, &table);
    uint32_t* const out = ToriMem_Calloc(ToriMem_Net(), 1, (count + 1) * 4 + (size_t)size);
    uint32_t came = 0;

    assert(out);
    out[0] = count;
    for( uint32_t i = 0; list && i < count; i++ )
        if( item->u.cache.archive_id + (int)i < MAX_GROUPS &&
            RSCache_ReferenceTableHasArchive(list, item->u.cache.archive_id + (int)i) )
            memcpy(&out[i + 1], bytes + 4 * came++, 4);
    memcpy(out + count + 1, bytes + 4 * came, (size_t)size - 4 * came);
    item->data = out;
    item->data_size = (int)((count + 1) * 4 + (uint32_t)size - 4 * came);
}

/* The table has another list since it was asked for: what has come may be of the old one. */
static bool
is_out_of_date(
    struct PlatformIo* io,
    struct ToriRS_IOItem const* item)
{
    int table;

    return !io->dat1 && is_cache_request(item) && find_list(io, item->u.cache.table_id, &table) &&
           item->data_size != io->lists[table].version;
}

/* It takes `bytes`, which has a 0 behind them. NULL: it failed. */
static void
answer_item(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item,
    char* bytes,
    int size,
    int value)
{
    item->pending = IO_DONE;
    item->error_code = bytes ? 0 : -1;
    if( item->kind == TORIRS_IOK_FILE_WRITE || item->kind == TORIRS_IOK_DERIVED_WRITE )
        ToriMem_Free(ToriMem_Net(), bytes); /* what is in the item is the Task's */
    else if( item->kind == TORIRS_IOK_CACHE_PREFETCH )
    {
        item->data = NULL;
        item->data_size = value;
        ToriMem_Free(ToriMem_Net(), bytes);
    }
    else if( bytes && (item->kind == TORIRS_IOK_CACHE || item->kind == TORIRS_IOK_CACHE_GATHER) )
    {
        if( item->kind == TORIRS_IOK_CACHE )
            answer_group(io, item, bytes, size);
        else
            answer_groups(io, item, bytes, size);
        ToriMem_Free(ToriMem_Net(), bytes);
    }
    else
    {
        item->data = bytes;
        item->data_size = bytes ? size : 0;
    }
}

static void
handle_dat1_list_answer(
    struct PlatformIo* io,
    int number,
    int size)
{
    char* const all = ToriMem_Alloc(ToriMem_Net(), size > 0 ? (size_t)size : 4);
    uint32_t group_size = 0;

    assert(all);
    BrowserReads_TakeBytes(size > 0 ? all : NULL);
    if( size > 0 )
        memcpy(&group_size, all, sizeof(group_size));
    CacheDat1_HandleListAnswer(
        io->dat1, number, group_size > 0 ? all + sizeof(group_size) : NULL, (int)group_size);
    ToriMem_Free(ToriMem_Net(), all);
}

/* Of a list the one group that was asked for, or nothing. */
static void
handle_list_answer(
    struct PlatformIo* io,
    int number,
    int size,
    int value)
{
    uint32_t* all;
    char* packed;

    if( number != TABLE_LIST_REQUEST && io->lists[number - 1].is_refreshing )
    {
        io->lists[number - 1].is_refreshing = false;
        BrowserReads_TakeBytes(NULL);
        return;
    }
    all = ToriMem_Alloc(ToriMem_Net(), size > 0 ? (size_t)size : 4);
    assert(all);
    all[0] = 0;
    BrowserReads_TakeBytes(size > 0 ? all : NULL);
    packed = RSCACHE_MALLOC(all[0] + 1);
    assert(packed);
    memcpy(packed, all + 1, all[0]);
    if( number == TABLE_LIST_REQUEST )
        store_table_list(io, packed, (int)all[0]);
    else
        store_list(io, number - 1, packed, (int)all[0], value != 0);
    ToriMem_Free(ToriMem_Net(), all);
}

static void
take_browser_answers(
    struct PlatformIo* io,
    struct IoQueue* queue)
{
    int size;
    int value;
    int number;

    while( (number = BrowserReads_NextAnswer(&size, &value)) > 0 )
    {
        struct ToriRS_IOItem* item;
        char* bytes = NULL;

        if( number <= TABLE_LIST_REQUEST )
        {
            if( io->dat1 )
                handle_dat1_list_answer(io, number, size);
            else
                handle_list_answer(io, number, size, value);
            continue;
        }
        item = IoQueue_FindRequest(queue, number);
        if( item && size >= 0 )
        {
            bytes = ToriMem_Alloc(ToriMem_Net(), (size_t)size + 1);
            assert(bytes);
            bytes[size] = '\0';
        }
        BrowserReads_TakeBytes(bytes);
        if( item && is_out_of_date(io, item) )
        {
            ToriMem_Free(ToriMem_Net(), bytes);
            start_cache_read(io, item);
        }
        else if( item )
            answer_item(io, item, bytes, size, value);
    }
}

void
PlatformIo_PumpIO(
    struct PlatformIo* io,
    struct IoQueue* queue)
{
    struct ToriRS_IOItem* item = NULL;

    assert(io);
    assert(queue);
    take_browser_answers(io, queue);
    while( (item = IoQueue_NextRequest(queue, item)) )
        if( IoQueue_IsV4Kind(item) )
            do_v4_request(io, item);
        else if( is_cache_request(item) )
            start_cache_read(io, item);
        else
            start_file_request(io, item);
}

/* ---- */

/* This cache is kept by its revision and its server: v3 numbers the files of 2004 in another way,
 * and reads nothing of it. */
static bool
open_dat1(
    struct PlatformIo* io,
    struct BootManifest const* manifest,
    char const* url)
{
    char made[256];
    char name[320];

    if( !manifest->cache_on_demand )
    {
        TORIRS_ERR(
            "torirs4: a browser reads a dat1 cache only from its server ([cache:boot] "
            "source=ondemand "
            "or source=jag)\n");
        return false;
    }
    snprintf(
        made,
        sizeof(made),
        "ws://%s:%d/",
        manifest->host,
        manifest->ws_port > 0 ? manifest->ws_port : 80);
    snprintf(name, sizeof(name), "%d %s", manifest->cache_revision, url ? url : made);
    io->dat1 = CacheDat1_New(manifest->cache_jag != 0);
    BrowserReads_OpenOldCache(name, url ? url : made);
    return true;
}

struct PlatformIo*
PlatformIo_New(
    struct BootManifest const* manifest,
    bool waits)
{
    struct PlatformIo* const io = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*io));
    char const* const url = getenv("TORIRS_JS5_URL");
    char const* const host = manifest->js5_host[0] ? manifest->js5_host : manifest->host;
    int const port = manifest->js5_port > 0 ? manifest->js5_port : manifest->port;
    char made[256];
    char name[320];

    assert(io);
    snprintf(made, sizeof(made), "ws://%s:%d/", host, port);
    snprintf(name, sizeof(name), "%d %s", manifest->cache_revision, url ? url : made);
    io->game = manifest->cache_game;
    io->next_number = FIRST_NUMBER;
    io->store = Platform_IO_New();
    if( manifest->cache_epoch != RSCACHE_EPOCH_DAT2 )
    {
        if( open_dat1(io, manifest, url) )
            return io;
        PlatformIo_Free(io);
        return NULL;
    }
    BrowserReads_OpenCache(
        manifest->cache_dir[0] ? manifest->cache_dir : name,
        url ? url : made,
        manifest->js5_revision_set ? manifest->js5_revision : manifest->cache_revision);
    request_table_list(io);
    g_io = io;
    return io;
}

void
PlatformIo_SetAccountServer(
    struct PlatformIo* io,
    char const* url,
    char const* ticket) /* the browser has its own cookies */
{
    assert(io);
    io->account_url = url;
}

void
PlatformIo_Free(struct PlatformIo* io)
{
    if( !io )
        return;
    g_io = NULL;
    for( int i = 0; i < TABLES; i++ )
        RSCache_ReferenceTableFree(io->lists[i].list);
    CacheDat1_Free(io->dat1);
    Platform_IO_Free(io->store);
    ToriMem_Free(ToriMem_Process(), io);
}

Platform_IO*
PlatformIo_GetV3Io(struct PlatformIo* io)
{
    assert(io);
    return io->store;
}

/* The network has its own turns here. */
void
PlatformIo_PumpCacheDownload(
    struct PlatformIo* io,
    uint32_t us)
{
    (void)io;
    (void)us;
}
