/*
 * The cache over the network: `TORIRS_WINDOW_HIDDEN=1 SDL_AUDIODRIVER=dummy make -C v4 test-fetch`.
 * A server in here gives revision 243's cache to a client that has nothing. It is slow, it cuts the
 * connection and stays away, it says wrong bytes, and it has another version of the cache. First to
 * Fetch alone, then to the whole game under a recording, whose end has to be as from the disk.
 * $V4_FETCH_PART: 1 or 2, that one only.
 */
#include "bootmanifest/bootmanifest.h"
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/world_part.h"
#include "io/io_item.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "net/torirs_control.h"
#include "platform/config.h"
#include "platform/fetch.h"
#include "platform/io.h"
#include "platform/platform_window.h"
#include "platform/wire.h"
#include "scheduler/game_core_scheduler.h"
#include <arpa/inet.h>
#include <sys/socket.h>

#include <errno.h>
#include <fcntl.h>
#include <rscache.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define CACHE "cache.osrs243"
#define RECORDING ".rsprox-index-cache/bin/idx4683.bin" /* a short walk over 7 maps */
#define SPRITES 8
#define MAPS 5
#define LISTS 255

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

/* ---- the server ---- */

struct Bytes
{
    uint8_t* data;
    size_t size;
};

struct Other /* what it says in place of the disk's */
{
    int table;
    int group;
    struct Bytes is;
};

static struct
{
    struct RSCache_Dat2Disk* disk;
    struct Other others[4];
    int other_count;
    int listens;
    int port;
    int client; /* -1: none */
    bool greeted;
    uint8_t in[8192];
    size_t in_count;
    uint8_t xor;
    struct Bytes out;
    size_t sent;

    size_t most; /* bytes a turn */
    int asked;   /* groups, lists too */
    size_t said; /* bytes, all in all */

    /* What goes wrong. 0: nothing. */
    size_t cut_after; /* so many bytes of a connection, about */
    int away_turns;   /* after a cut nobody can connect for so long */
    int wrong;        /* so many of the next answers have a wrong byte */
    bool wrong_head;  /* in what says whose they are */
    bool no_maps;     /* they are asked for in vain, until it is false again */
    int kept[1024];   /* who asked */
    int kept_count;
    /* now */
    size_t cut_at;
    int away;
    int cuts;
    uint32_t dice;
} g_s;

static uint32_t
dice(uint32_t below)
{
    g_s.dice = g_s.dice * 1664525u + 1013904223u;
    return (g_s.dice >> 12) % below;
}

static void
be32(
    uint8_t* to,
    uint32_t is)
{
    to[0] = (uint8_t)(is >> 24);
    to[1] = (uint8_t)(is >> 16);
    to[2] = (uint8_t)(is >> 8);
    to[3] = (uint8_t)is;
}

static struct Bytes
new_bytes(size_t size)
{
    struct Bytes b = { ToriMem_Alloc(ToriMem_Process(), size), size };

    CHECK(b.data);
    return b;
}

/* A container as it is sent. `data` NULL: there is none. */
static struct Bytes
stored(
    struct RSCache_Dat2Disk* disk,
    int table,
    int group)
{
    struct RSCache_Dat2DiskArchive* const raw =
        RSCache_Dat2DiskArchiveNewLoadRaw(disk, table, group);
    struct Bytes b = { 0 };
    size_t size;

    if( raw )
    {
        CHECK(RSCache_ArchiveRawContainerLength(
            (uint8_t const*)raw->data, (size_t)raw->data_size, &size));
        b = new_bytes(size);
        memcpy(b.data, raw->data, size);
    }
    RSCache_Dat2DiskArchiveFree(raw);
    return b;
}

static struct RSCache_ReferenceTable*
list_in(struct Bytes b)
{
    struct RSCache_Dat2DiskArchive a = { .data_size = (int)b.size };
    struct RSCache_ReferenceTable* list;

    a.data = RSCACHE_MALLOC(b.size);
    memcpy(a.data, b.data, b.size);
    CHECK(RSCache_ArchiveDecryptDecompress(&a, NULL));
    list = RSCache_ReferenceTableNewDecode(a.data, a.data_size);
    RSCACHE_FREE(a.data);
    CHECK(list);
    return list;
}

static struct Bytes
served(
    int table,
    int group)
{
    for( int i = 0; i < g_s.other_count; i++ )
        if( g_s.others[i].table == table && g_s.others[i].group == group )
        {
            struct Bytes const b = new_bytes(g_s.others[i].is.size);

            memcpy(b.data, g_s.others[i].is.data, b.size);
            return b;
        }
    return stored(g_s.disk, table, group);
}

static struct Bytes
list_of_lists(void)
{
    enum
    {
        COUNT = 25
    };
    struct Bytes const b = new_bytes(5 + COUNT * 8);

    memset(b.data, 0, b.size);
    be32(b.data + 1, COUNT * 8);
    for( int table = 0; table < COUNT; table++ )
    {
        struct Bytes const list = served(LISTS, table);
        struct RSCache_ReferenceTable* decoded;

        if( !list.data )
            continue;
        decoded = list_in(list);
        be32(b.data + 5 + table * 8, (uint32_t)RSCache_Crc32Buffer(list.data, list.size));
        be32(b.data + 9 + table * 8, (uint32_t)decoded->version);
        RSCache_ReferenceTableFree(decoded);
        ToriMem_Free(ToriMem_Process(), list.data);
    }
    return b;
}

static void
say(uint8_t is)
{
    g_s.out.data[g_s.out.size++] = is ^ g_s.xor;
}

static void
answer(
    int table,
    int group)
{
    struct Bytes b = table == LISTS && group == LISTS ? list_of_lists() : served(table, group);
    size_t place = 3; /* of the blocks of 512, each of which begins with 0xff but the first */

    if( g_s.no_maps && table == MAPS )
    {
        CHECK(g_s.kept_count < 1024);
        g_s.kept[g_s.kept_count++] = group;
        ToriMem_Free(ToriMem_Process(), b.data);
        return;
    }
    CHECK(b.data); /* it asks for nothing that is in no list */
    g_s.asked++;
    if( g_s.wrong > 0 && !(table == LISTS && group == LISTS) )
    {
        if( g_s.wrong_head )
            group ^= 0x55;
        else
            b.data[b.size - 1] ^= 1;
        g_s.wrong--;
    }
    g_s.out.data = ToriMem_Realloc(
        ToriMem_Process(), g_s.out.data, g_s.out.size + 3 + b.size + b.size / 511 + 1);
    say((uint8_t)table);
    say((uint8_t)(group >> 8));
    say((uint8_t)group);
    for( size_t i = 0; i < b.size; i++, place++ )
    {
        if( place == 512 )
        {
            say(0xff);
            place = 1;
        }
        say(b.data[i]);
    }
    ToriMem_Free(ToriMem_Process(), b.data);
}

static void
hang_up(void)
{
    if( g_s.client >= 0 )
        close(g_s.client);
    g_s.client = -1;
    ToriMem_Free(ToriMem_Process(), g_s.out.data);
    g_s.out = (struct Bytes){ 0 };
    g_s.sent = 0;
    g_s.in_count = 0;
    g_s.greeted = false;
    g_s.xor = 0;
}

static void
listen_again(void)
{
    struct sockaddr_in at = { .sin_family = AF_INET,
                              .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
                              .sin_port = htons((uint16_t)g_s.port) };
    socklen_t size = sizeof(at);
    int const yes = 1;

    g_s.listens = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(g_s.listens >= 0);
    (void)setsockopt(g_s.listens, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    CHECK(bind(g_s.listens, (struct sockaddr*)&at, sizeof(at)) == 0);
    CHECK(listen(g_s.listens, 4) == 0);
    CHECK(getsockname(g_s.listens, (struct sockaddr*)&at, &size) == 0);
    g_s.port = ntohs(at.sin_port);
    (void)fcntl(g_s.listens, F_SETFL, O_NONBLOCK);
}

static void
take_client(void)
{
    if( g_s.client >= 0 )
        return;
    g_s.client = accept(g_s.listens, NULL, NULL);
    if( g_s.client < 0 )
        return;
    (void)fcntl(g_s.client, F_SETFL, O_NONBLOCK);
    g_s.cut_at = g_s.cut_after ? g_s.cut_after / 2 + dice((uint32_t)g_s.cut_after) : 0;
}

/* Requests of four bytes, behind a greeting of 21. */
static void
hear(void)
{
    size_t at = 0;
    ssize_t const count = read(g_s.client, g_s.in + g_s.in_count, sizeof(g_s.in) - g_s.in_count);

    if( count == 0 || (count < 0 && errno != EAGAIN) )
    {
        hang_up();
        return;
    }
    g_s.in_count += count > 0 ? (size_t)count : 0;
    if( !g_s.greeted )
    {
        if( g_s.in_count < 21 )
            return;
        CHECK(g_s.in[0] == 15);
        g_s.out.data = ToriMem_Realloc(ToriMem_Process(), g_s.out.data, 1);
        g_s.out.data[g_s.out.size++] = 0;
        g_s.greeted = true;
        at = 21;
    }
    for( ; at + 4 <= g_s.in_count; at += 4 )
        if( g_s.in[at] <= 1 )
            answer(g_s.in[at + 1], g_s.in[at + 2] << 8 | g_s.in[at + 3]);
        else if( g_s.in[at] == 4 )
            g_s.xor = g_s.in[at + 1];
    memmove(g_s.in, g_s.in + at, g_s.in_count - at);
    g_s.in_count -= at;
}

/* What it does in a turn. */
static void
serve(void)
{
    size_t count;
    ssize_t went;

    if( g_s.away > 0 )
    {
        if( --g_s.away == 0 )
            listen_again();
        return;
    }
    take_client();
    if( g_s.client < 0 )
        return;
    hear();
    if( g_s.client < 0 )
        return;
    count = g_s.out.size - g_s.sent;
    count = g_s.most && count > g_s.most ? g_s.most : count;
    went = count > 0 ? write(g_s.client, g_s.out.data + g_s.sent, count) : 0;
    if( went < 0 && errno != EAGAIN )
    {
        hang_up();
        return;
    }
    g_s.sent += went > 0 ? (size_t)went : 0;
    g_s.said += went > 0 ? (size_t)went : 0;
    if( g_s.cut_at == 0 || g_s.sent < g_s.cut_at )
        return;
    hang_up();
    g_s.cuts++;
    if( g_s.away_turns > 0 )
    {
        close(g_s.listens);
        g_s.away = g_s.away_turns;
    }
}

static void
no_more_trouble(void)
{
    if( g_s.away > 0 )
        listen_again();
    g_s.away = 0;
    g_s.most = g_s.cut_after = g_s.cut_at = 0;
    g_s.wrong = 0;
    g_s.asked = 0;
    g_s.said = 0;
    g_s.cuts = 0;
}

/* ---- a client ---- */

static char g_dir[256];

static void
empty_dir(void)
{
    char command[512];

    RSCache_Dat2DiskWriteFlush(); /* rscache keeps the files open that it wrote to last */
    snprintf(command, sizeof(command), "rm -rf '%s' && mkdir '%s'", g_dir, g_dir);
    CHECK(system(command) == 0);
}

struct Client
{
    struct RSCache_Dat2Disk* disk;
    struct Fetch* fetch;
};

static struct Client
client_new(void)
{
    struct RSCache const profile =
        RSCache_ProfileForIdentity(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 243, 0);
    struct Client c;

    c.disk = RSCache_Dat2DiskNewSparseFromDirectory(g_dir);
    RSCache_Dat2DiskFree(c.disk);
    c.disk = RSCache_Dat2DiskNewFromDirectoryLazyTables(g_dir);
    CHECK(c.disk);
    RSCache_Dat2DiskSetProfile(c.disk, &profile);
    c.fetch = Fetch_New(
        c.disk, &(struct FetchFrom){ .host = "localhost", .port = g_s.port, .revision = 243 });
    return c;
}

static void
client_free(struct Client* c)
{
    Fetch_Free(c->fetch);
    RSCache_Dat2DiskFree(c->disk);
}

static void
turn(struct Client* c)
{
    serve();
    Fetch_PumpDownload(c->fetch, 1000);
}

static void
wait_for_lists(struct Client* c)
{
    uint64_t const until = PlatformWindow_Ticks64() + 40000;
    int percent = 0;

    while( Fetch_CheckedPercent(c->fetch) < 100 )
    {
        turn(c);
        CHECK(Fetch_CheckedPercent(c->fetch) >= percent);
        percent = Fetch_CheckedPercent(c->fetch);
        CHECK(PlatformWindow_Ticks64() < until);
    }
}

static struct ToriRS_IOItem
read_of(
    enum RSCache_Dat2Table table,
    int group)
{
    struct ToriRS_IOItem item = { .kind = TORIRS_IOK_CACHE };

    item.u.cache.table_id = (int)table;
    item.u.cache.archive_id = group;
    return item;
}

/* It comes, and it is what the server has. */
static void
wait_for(
    struct Client* c,
    enum RSCache_Dat2Table table,
    int group)
{
    struct ToriRS_IOItem const item = read_of(table, group);
    int const at = RSCache_Dat2DiskTableId(c->disk, table);
    uint64_t const until = PlatformWindow_Ticks64() + 40000;
    struct Bytes should;
    struct Bytes is;

    while( !Fetch_Has(c->fetch, &item) )
    {
        turn(c);
        CHECK(PlatformWindow_Ticks64() < until);
    }
    should = served(at, group);
    is = stored(c->disk, at, group);
    CHECK(should.data && is.data);
    CHECK(should.size == is.size && memcmp(should.data, is.data, is.size) == 0);
    ToriMem_Free(ToriMem_Process(), should.data);
    ToriMem_Free(ToriMem_Process(), is.data);
}

/* ---- Fetch ---- */

enum
{
    FIRST = 300,
    SOME = 150
};

static void
some_groups(struct Client* c)
{
    /* All together, as the Tasks of a map ask. */
    for( int i = 0; i < SOME; i++ )
    {
        struct ToriRS_IOItem const item = read_of(RSCACHE_DAT2_TABLE_SPRITES, FIRST + i);

        (void)Fetch_Has(c->fetch, &item);
    }
    for( int i = 0; i < SOME; i++ )
        wait_for(c, RSCACHE_DAT2_TABLE_SPRITES, FIRST + i);
}

static void
test_empty_and_again(void)
{
    struct ToriRS_IOItem const nowhere = read_of(RSCACHE_DAT2_TABLE_SPRITES, 60000);
    struct ToriRS_IOItem const too_high = read_of(RSCACHE_DAT2_TABLE_MODELS, 130000);
    struct Client c;
    size_t first;

    empty_dir();
    no_more_trouble();
    c = client_new();
    CHECK(!Fetch_Has(c.fetch, &nowhere)); /* nobody knows yet */
    wait_for_lists(&c);
    CHECK(Fetch_Has(c.fetch, &nowhere));
    CHECK(Fetch_Has(c.fetch, &too_high));
    some_groups(&c);
    client_free(&c);
    first = g_s.said;

    no_more_trouble();
    c = client_new();
    wait_for_lists(&c);
    some_groups(&c);
    client_free(&c);
    CHECK(g_s.asked == 1); /* the list of lists */
    CHECK(g_s.said < 300);
    printf(
        "ok   an empty disk: %zu KB, and every byte right; the second start: %zu bytes\n",
        first / 1024,
        g_s.said);
}

static void
test_cuts(void)
{
    struct Client c;

    empty_dir();
    no_more_trouble();
    g_s.most = 20000;
    g_s.cut_after = 600000;
    g_s.away_turns = 300;
    c = client_new();
    wait_for_lists(&c);
    CHECK(g_s.cuts >= 2); /* among the lists */
    some_groups(&c);
    g_s.cut_after = 60000;
    for( int i = 0; i < 40; i++ )
        wait_for(&c, RSCACHE_DAT2_TABLE_SPRITES, 1000 + i);
    CHECK(g_s.cuts >= 3);
    printf("ok   cut %d times and away for a while: all came\n", g_s.cuts);
    client_free(&c);
}

static void
test_wrong(void)
{
    struct Client c;

    empty_dir();
    no_more_trouble();
    c = client_new();
    wait_for_lists(&c);
    g_s.wrong = 2;
    wait_for(&c, RSCACHE_DAT2_TABLE_SPRITES, FIRST);
    CHECK(g_s.wrong == 0);
    /* After four in a row v3's client is over. */
    g_s.wrong = 5;
    wait_for(&c, RSCACHE_DAT2_TABLE_SPRITES, FIRST + 1);
    CHECK(g_s.wrong == 0);
    /* An answer to what nobody asked. */
    g_s.wrong_head = true;
    g_s.wrong = 1;
    wait_for(&c, RSCACHE_DAT2_TABLE_SPRITES, FIRST + 2);
    CHECK(g_s.wrong == 0);
    g_s.wrong_head = false;
    client_free(&c);
    printf("ok   wrong bytes: 8 answers, asked again until they were right\n");
}

/* Without the server's knowledge. */
static void
spoil(
    int table,
    int group)
{
    static uint8_t const rubbish[64] = { 0, 0, 0, 0, 59, 1, 2, 3 };

    CHECK(RSCache_Dat2DiskWriteArchive(g_dir, table, group, rubbish, sizeof(rubbish)) == 0);
}

static void
put_other(
    int table,
    int group,
    struct Bytes is)
{
    g_s.others[g_s.other_count++] = (struct Other){ table, group, is };
}

/* In the server's next version `group` is this. */
static void
next_version(
    int table,
    int group,
    struct Bytes is)
{
    struct Bytes const list = served(LISTS, table);
    struct RSCache_ReferenceTable* const decoded = list_in(list);
    struct Bytes b;
    uint32_t size;

    RSCache_ReferenceTableEdit(decoded);
    decoded->version++;
    decoded->archives[group].crc = (int)RSCache_Crc32Buffer(is.data, is.size);
    decoded->archives[group].version++;
    b = new_bytes(5 + RSCache_ReferenceTableEncodeBound(decoded));
    size = RSCache_ReferenceTableEncode(decoded, b.data + 5, (uint32_t)b.size - 5);
    CHECK(size > 0);
    b.data[0] = 0;
    be32(b.data + 1, size);
    b.size = 5 + size;
    RSCache_ReferenceTableFree(decoded);
    ToriMem_Free(ToriMem_Process(), list.data);
    /* The first in the row is found. */
    for( int i = 0; i < g_s.other_count; i++ )
        if( g_s.others[i].table == LISTS && g_s.others[i].group == table )
        {
            ToriMem_Free(ToriMem_Process(), g_s.others[i].is.data);
            g_s.others[i] = g_s.others[--g_s.other_count];
        }
    put_other(LISTS, table, b);
    put_other(table, group, is);
}

static bool
is_on_disk(
    struct Client const* c,
    int group)
{
    struct Bytes const is = stored(c->disk, SPRITES, group);

    ToriMem_Free(ToriMem_Process(), is.data);
    return is.data != NULL;
}

static void
test_versions(void)
{
    struct ToriRS_IOItem const item = read_of(RSCACHE_DAT2_TABLE_SPRITES, FIRST);
    struct Client c;

    empty_dir();
    no_more_trouble();
    c = client_new();
    wait_for_lists(&c);
    some_groups(&c);
    client_free(&c);

    /* A file that was spoilt, and another version: the changed one alone comes anew. */
    spoil(SPRITES, FIRST + 3);
    next_version(SPRITES, FIRST, stored(g_s.disk, SPRITES, FIRST + 7));
    no_more_trouble();
    c = client_new();
    wait_for_lists(&c);
    CHECK(!is_on_disk(&c, FIRST)); /* so the background thread cannot read the old one */
    CHECK(is_on_disk(&c, FIRST + 1));
    some_groups(&c);
    CHECK(g_s.asked == 4); /* both lists, the changed one, the spoilt one */

    /* While it runs. */
    next_version(SPRITES, FIRST + 20, stored(g_s.disk, SPRITES, FIRST + 27));
    Fetch_TableChanged(c.fetch, SPRITES);
    CHECK(!Fetch_Has(c.fetch, &item));
    wait_for(&c, RSCACHE_DAT2_TABLE_SPRITES, FIRST + 20);
    wait_for(&c, RSCACHE_DAT2_TABLE_SPRITES, FIRST);
    some_groups(&c);
    client_free(&c);
    while( g_s.other_count > 0 )
        ToriMem_Free(ToriMem_Process(), g_s.others[--g_s.other_count].is.data);
    printf("ok   another version: what it changed came anew, and nothing else\n");
}

/* ---- the game ---- */

struct Run
{
    size_t dump_size;
    char* dump;
    int late_reads; /* most that waited at once */
    int ticks;
    int cuts;
    uint64_t longest_us; /* a frame, once it plays */
};

static int
waiting(struct GameCore const* core)
{
    return GameCoreScheduler_HasOutsideWork(core->scheduler);
}

static void
service_io(
    void* io,
    struct ToriRS_IODoor* requests)
{
    PlatformIo_ServeRequests(io, requests);
}

static int
cache_percent(void* io)
{
    return PlatformIo_CheckedPercent(io);
}

static void
cache_changed(
    void* io,
    int table)
{
    PlatformIo_InvalidateCache(io, table);
}

static uint64_t
no_clock(void* user)
{
    CHECK(!"a frame-locked run reads no clock");
    return 0;
}

/* Before its player leaves. */
#define LAST_TICK 270

/* ---- the server makes groups anew, and says so ---- */

/* `group` with `is` in place of each `was`, as long. */
static struct Bytes
with_text(
    int table,
    int group,
    char const* was,
    char const* is)
{
    struct Bytes const from = stored(g_s.disk, table, group);
    struct RSCache_Dat2DiskArchive a = { .data_size = (int)from.size };
    struct Bytes b;
    int count = 0;
    int const length = (int)strlen(was);

    CHECK(strlen(is) == strlen(was));
    a.data = RSCACHE_MALLOC(from.size);
    memcpy(a.data, from.data, from.size);
    CHECK(RSCache_ArchiveDecryptDecompress(&a, NULL));
    for( int at = 0; at + length < a.data_size; at++ )
        if( memcmp(a.data + at, was, (size_t)length + 1) == 0 )
        {
            memcpy(a.data + at, is, (size_t)length);
            count++;
        }
    CHECK(count > 0);
    b = new_bytes(5 + (size_t)a.data_size);
    b.data[0] = 0; /* not compressed */
    be32(b.data + 1, (uint32_t)a.data_size);
    memcpy(b.data + 5, a.data, (size_t)a.data_size);
    RSCACHE_FREE(a.data);
    ToriMem_Free(ToriMem_Process(), from.data);
    return b;
}

static void
tell_of_change(
    struct GameCore* core,
    int table,
    int group)
{
    static uint8_t payload[64];
    struct TorirsControlFrame frame = { .type = TORIRS_CONTROL_CACHE_INVALIDATE,
                                        .payload = payload };

    frame.length = torirs_control_invalidate_encode(table, &group, 1, payload);
    GameCore_HandleCacheChange(core, &frame);
}

/* The frame after which nothing is on its way. True: the map was made again meanwhile. */
static bool
until_quiet(
    struct GameCore* core,
    void* io)
{
    static int frame = 200000;
    bool made = false;
    int quiet = 0;

    for( int i = 0; quiet < 20; i++, frame++ )
    {
        uint64_t const at = 1 + (uint64_t)frame * 20000;

        CHECK(i < 20000);
        serve();
        PlatformIo_PumpCacheDownload(io, 1000);
        GameCore_Step(core, at, at + 20000);
        GameCore_EndFrame(core, at + 20000);
        made |= core->world_windows[0] != NULL;
        quiet = waiting(core) || cache_percent(io) < 100 || core->world_windows[0] ? 0 : quiet + 1;
        PlatformWindow_SleepUntil(PlatformWindow_Ticks64() + 1);
    }
    return made;
}

static void
change_cache(
    struct GameCore* core,
    void* io)
{
    enum
    {
        CONFIGS = 2,
        OBJS = 10,
        COINS = 995,
        SQUARE = 10
    };
    struct ToriRS_Objtype const* const old = Configs_Obj(core->configs, COINS);

    no_more_trouble();
    CHECK(strcmp(old->name, "Coins") == 0);
    next_version(CONFIGS, OBJS, with_text(CONFIGS, OBJS, "Coins", "Shell"));
    tell_of_change(core, CONFIGS, OBJS);
    CHECK(!until_quiet(core, io)); /* no map is made of them */
    CHECK(strcmp(Configs_Obj(core->configs, COINS)->name, "Shell") == 0);
    CHECK(strcmp(old->name, "Coins") == 0); /* whoever still has it reads no rubbish */

    next_version(MAPS, SQUARE, stored(g_s.disk, MAPS, SQUARE + 1));
    tell_of_change(core, MAPS, SQUARE);
    CHECK(until_quiet(core, io));
    CHECK(cache_percent(io) == 100);
    printf("ok   the server made groups anew: the new ones are used, and the map was made again\n");
}

struct Game
{
    struct PlatformConfig config;
    struct GameHost host;
    struct GameCore* core;
    struct NetTransport* wire;
};

static void
open_game(
    struct Game* g,
    bool from_network)
{
    char recording[512];
    char* argv[] = { "test", "--manifest", MANIFEST, "--digest", "--replay", recording };
    struct BootManifest* manifest;

    snprintf(recording, sizeof(recording), "%s/%s", getenv("HOME"), RECORDING);
    CHECK(PlatformConfig_Read(&g->config, 6, argv));
    manifest = g->config.manifest;
    if( from_network )
    {
        snprintf(manifest->cache_dir, sizeof(manifest->cache_dir), "%s", g_dir);
        snprintf(manifest->js5_host, sizeof(manifest->js5_host), "127.0.0.1");
        manifest->js5_port = g_s.port;
        manifest->js5_enabled = 1;
    }
    g->host = (struct GameHost){ .service_io = service_io,
                                 .cache_percent = cache_percent,
                                 .cache_changed = cache_changed,
                                 .now_us = no_clock };
    g->host.user = PlatformIo_New(manifest, false);
    CHECK(g->host.user);
    g->host.store = PlatformIo_Store(g->host.user);
    g->wire = Wire_New(&g->config);
    g->core = GameCore_New(&g->config.game, &g->host);
}

static void
close_game(struct Game* g)
{
    GameCore_Free(g->core);
    NetTransport_Free(g->wire);
    PlatformIo_Free(g->host.user);
    PlatformConfig_Free(&g->config);
}

/* The recording, a frame a cycle, and on until nothing is missing. */
static struct Run
play(bool from_network)
{
    struct Run run = { 0 };
    struct Game game;
    struct GameCore* core;
    FILE* dump;
    int after = 0;

    open_game(&game, from_network);
    core = game.core;
    for( int frame = 0; after < 100; frame++ )
    {
        uint64_t const began_us = PlatformWindow_TicksUs();
        uint64_t const at = 1 + (uint64_t)frame * 20000;
        uint64_t took_us;

        CHECK(frame < 100000);
        if( core->server_ticks < LAST_TICK )
            Wire_Poll(
                game.wire, GameCore_Network(core), GameCore_CommandBus(core), GameCore_Cycle(core));
        if( from_network )
            serve();
        PlatformIo_PumpCacheDownload(game.host.user, 1000);
        GameCore_Step(core, at, at + 20000);
        GameCore_EndFrame(core, at + 20000);
        took_us = PlatformWindow_TicksUs() - began_us;
        if( !core->starting && took_us > run.longest_us )
            run.longest_us = took_us;
        run.late_reads += waiting(core);
        after = core->server_ticks >= LAST_TICK && !waiting(core) ? after + 1 : 0;
        /* v3's client waits a second by the real clock. */
        if( core->starting || (core->server_ticks >= LAST_TICK && waiting(core)) )
            PlatformWindow_SleepUntil(PlatformWindow_Ticks64() + 1);
    }
    run.ticks = core->server_ticks;
    run.cuts = g_s.cuts;
    dump = open_memstream(&run.dump, &run.dump_size);
    CHECK(dump);
    GameCore_PrintDigest(core, dump);
    fclose(dump);
    if( from_network )
        change_cache(core, game.host.user);
    close_game(&game);
    return run;
}

static int
by_text(
    void const* a,
    void const* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/* The items of a dump: in what order it has them is no state. */
static char**
lines_of(
    char* dump,
    int* count)
{
    char** const lines = ToriMem_Calloc(ToriMem_Process(), strlen(dump) / 2 + 2, sizeof(*lines));

    CHECK(lines);
    *count = 0;
    for( char* line = strtok(dump, "\n"); line; line = strtok(NULL, "\n") )
        lines[(*count)++] = line;
    qsort(lines, (size_t)*count, sizeof(*lines), by_text);
    return lines;
}

static int
differences(
    struct Run const* a,
    struct Run const* b)
{
    int na;
    int nb;
    char** const la = lines_of(a->dump, &na);
    char** const lb = lines_of(b->dump, &nb);
    int count = na != nb;

    for( int i = 0; i < na && i < nb; i++ )
        if( strcmp(la[i], lb[i]) != 0 && count++ < 5 )
            printf("     %s\n   | %s\n", la[i], lb[i]);
    ToriMem_Free(ToriMem_Process(), la);
    ToriMem_Free(ToriMem_Process(), lb);
    return count;
}

static void
test_game(void)
{
    struct Run const disk = play(false);
    struct Run net;

    CHECK(disk.dump_size > 10000);
    empty_dir();
    no_more_trouble();
    g_s.most = 20000; /* of a frame's 20 ms: 1 MB a second */
    g_s.cut_after = 1500000;
    g_s.away_turns = 200;
    net = play(true);
    CHECK(net.ticks == disk.ticks);
    CHECK(net.cuts >= 3);
    CHECK(net.late_reads > 100);
    printf(
        "     %d ticks; the network cut %d times, something was on its way in %d frames\n",
        net.ticks,
        net.cuts,
        net.late_reads);
    CHECK(differences(&disk, &net) == 0);
    printf("ok   the game from an empty disk is as from a full one (%zu bytes)\n", net.dump_size);
    free(disk.dump);
    free(net.dump);
}

/* A map whose files do not come: after a second the box, after ten a line that says what is waited
 * for, and no crash; and when they come, the map (game/world_window.c). */
static void
test_late_maps(void)
{
    static char said[4096];
    FILE* const log = tmpfile();
    int const usual = dup(STDERR_FILENO);
    struct Game g;
    int wanted = -1; /* steps */
    int box = -1;
    int over = -1;
    int i;

    CHECK(log);
    empty_dir();
    no_more_trouble();
    g_s.most = 1 << 20;
    g_s.no_maps = true;
    open_game(&g, true);
    for( i = 0; over < 0; i++ )
    {
        uint64_t const at = 1 + (uint64_t)i * 20000;
        int const steps = (int)g.core->steps;

        CHECK(i < 100000);
        Wire_Poll(
            g.wire, GameCore_Network(g.core), GameCore_CommandBus(g.core), GameCore_Cycle(g.core));
        serve();
        PlatformIo_PumpCacheDownload(g.host.user, 1000);
        GameCore_Step(g.core, at, at + 20000);
        GameCore_EndFrame(g.core, at + 20000);
        if( g.core->starting || (!g_s.no_maps && waiting(g.core)) )
            PlatformWindow_SleepUntil(PlatformWindow_Ticks64() + 1);
        if( wanted < 0 && g.core->world_windows[0] )
        {
            wanted = steps;
            fflush(stderr);
            dup2(fileno(log), STDERR_FILENO);
        }
        if( box < 0 && g.core->loading_box.shown )
            box = steps;
        if( g_s.no_maps && wanted >= 0 && steps == wanted + 600 )
        {
            fflush(stderr);
            dup2(usual, STDERR_FILENO);
            CHECK(g.core->loading_box.shown);
            CHECK(!g.core->painted || !g.core->picture.world);
            CHECK(g_s.kept_count > 0);
            g_s.no_maps = false;
            while( g_s.kept_count > 0 )
                answer(MAPS, g_s.kept[--g_s.kept_count]);
        }
        if( box >= 0 && !g.core->loading_box.shown )
            over = steps;
    }
    CHECK(box - wanted >= 50 && box - wanted < 60);
    CHECK(GameWorld_HasMap(g.core->world, 0));
    rewind(log);
    CHECK(fread(said, 1, sizeof(said) - 1, log) > 0);
    CHECK(strstr(said, "is wanted for 10 s and has not come; it waits for its region: "));
    printf("     %.200s", strstr(said, "the map of view 0"));
    printf(
        "ok   a map that does not come: the box after %d steps; it goes with the map\n",
        box - wanted);
    close_game(&g);
    fclose(log);
    close(usual);
}

int
main(void)
{
    char const* const part = getenv("V4_FETCH_PART");
    struct RSCache const profile =
        RSCache_ProfileForIdentity(RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, 243, 0);

    setenv("TORIRS_PREFS", "", 1);
    setenv("TORIRS_PLUGINS", "0", 1);
    signal(SIGPIPE, SIG_IGN); /* as main.c */
    setvbuf(stdout, NULL, _IONBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    snprintf(g_dir, sizeof(g_dir), "%s/v4_fetch_%d", getenv("TMPDIR"), (int)getpid());
    g_s.disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(CACHE);
    CHECK(g_s.disk);
    RSCache_Dat2DiskSetProfile(g_s.disk, &profile);
    g_s.client = -1;
    g_s.dice = 7;
    listen_again();
    if( !part || part[0] == '1' )
    {
        test_empty_and_again();
        test_cuts();
        test_wrong();
        test_versions();
    }
    if( !part || part[0] == '2' )
        test_game();
    if( !part || part[0] == '3' )
        test_late_maps();
    empty_dir();
    rmdir(g_dir);
    RSCache_Dat2DiskFree(g_s.disk);
    printf("fetch_test: PASS\n");
    return 0;
}
